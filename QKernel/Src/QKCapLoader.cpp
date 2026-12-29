#include "QKCapLoader.h"
#include "QKCapElfInternal.h"

#include "QCSha256.h"
#include "QCJson.h"
#include "QCString.h"

namespace QK::Cap
{
    namespace
    {
        constexpr QC::u64 kHeaderSize = 128;
        constexpr QC::u64 kDigestOffset = 68;
        constexpr QC::u64 kDigestMaterialSize = kDigestOffset + 64;
        constexpr QC::u64 kElfHeaderSize = 64;
        constexpr QC::u64 kElfProgramHeaderSize = 56;
        constexpr QC::u64 kMaxAlignment = 2 * 1024 * 1024;
        constexpr QC::u64 kMaxUserAddress = 0x0000800000000000ull;
        constexpr QC::u32 kPayloadElf64X86_64 = 1;
        constexpr QC::u32 kFlagSigned = 1u << 0;
        constexpr QC::u32 kPtLoad = 1;
        constexpr QC::u32 kPtInterp = 3;
        constexpr QC::u32 kPfExecute = 1u << 0;
        constexpr QC::u32 kPfWrite = 1u << 1;
        constexpr QC::u32 kPfRead = 1u << 2;
        constexpr QC::u32 kKnownProgramFlags = kPfRead | kPfWrite | kPfExecute;

        using Detail::readU16;
        using Detail::readU32;
        using Detail::readU64;

        bool rangeWithin(QC::u64 offset, QC::u64 length, QC::u64 total)
        {
            return offset <= total && length <= total - offset;
        }

        bool isPowerOfTwo(QC::u64 value)
        {
            return value != 0 && (value & (value - 1)) == 0;
        }

        void clearPackage(Package& package)
        {
            package.formatVersion = 0;
            package.abiVersion = 0;
            package.flags = 0;
            package.payloadType = 0;
            package.manifestOffset = 0;
            package.manifestSize = 0;
            package.payloadOffset = 0;
            package.payloadSize = 0;
            package.signatureOffset = 0;
            package.signatureSize = 0;
            package.imageSize = 0;
            package.elfEntry = 0;
            package.permissions = 0;
        }

        bool parsePermissions(const QC::u8* manifest, QC::u64 manifestSize,
                              QC::u64& outPermissions)
        {
            outPermissions = 0;
            QC::JSON::Value root;
            if (!QC::JSON::parseEx(reinterpret_cast<const char*>(manifest),
                                   static_cast<QC::usize>(manifestSize), root,
                                   QC::JSON::Parser::Options{}))
                return false;
            if (!root.isObject())
                return false;
            const QC::JSON::Value* permissions = root.find("permissions");
            if (!permissions || !permissions->isArray())
                return false;
            const QC::JSON::Array* entries = permissions->asArray();
            if (!entries)
                return false;
            for (QC::usize i = 0; i < entries->size(); ++i)
            {
                const QC::JSON::Value* entry = (*entries)[i];
                if (!entry || !entry->isString())
                    return false;
                const char* permission = entry->asString();
                QC::u64 bit = 0;
                if (QC::String::strcmp(permission, "fs.read") == 0)
                    bit = PermissionFsRead;
                else if (QC::String::strcmp(permission, "fs.write") == 0)
                    bit = PermissionFsWrite;
                else if (QC::String::strcmp(permission, "process.spawn") == 0)
                    bit = PermissionProcessSpawn;
                else if (QC::String::strcmp(permission, "net.client") == 0)
                    bit = PermissionNetClient;
                else if (QC::String::strcmp(permission, "net.server") == 0)
                    bit = PermissionNetServer;
                else if (QC::String::strcmp(permission, "ui.window") == 0)
                    bit = PermissionUiWindow;
                else if (QC::String::strcmp(permission, "device.input") == 0)
                    bit = PermissionDeviceInput;
                else if (QC::String::strcmp(permission, "security.inspect") == 0)
                    bit = PermissionSecurityInspect;
                else if (QC::String::strcmp(permission, "security.attest") == 0)
                    bit = PermissionSecurityAttest;
                else
                    return false;
                if ((outPermissions & bit) != 0)
                    return false;
                outPermissions |= bit;
            }
            return true;
        }

        ValidationError validateElf(const QC::u8* bytes, QC::u64 size, QC::u64& outEntry)
        {
            if (size < kElfHeaderSize)
                return ValidationError::InvalidElf;
            if (bytes[0] != 0x7F || bytes[1] != 'E' ||
                bytes[2] != 'L' || bytes[3] != 'F' ||
                bytes[4] != 2 || bytes[5] != 1 || bytes[6] != 1)
                return ValidationError::InvalidElf;

            const QC::u16 type = readU16(bytes + 16);
            const QC::u16 machine = readU16(bytes + 18);
            const QC::u32 version = readU32(bytes + 20);
            const QC::u64 entry = readU64(bytes + 24);
            const QC::u64 programHeaderOffset = readU64(bytes + 32);
            const QC::u32 elfFlags = readU32(bytes + 48);
            const QC::u16 headerSize = readU16(bytes + 52);
            const QC::u16 programHeaderSize = readU16(bytes + 54);
            const QC::u16 programHeaderCount = readU16(bytes + 56);

            if (type != 3 || machine != 62 || version != 1 || elfFlags != 0 ||
                headerSize != kElfHeaderSize ||
                programHeaderSize != kElfProgramHeaderSize ||
                programHeaderCount == 0 || programHeaderCount == 0xFFFF ||
                programHeaderOffset < kElfHeaderSize)
                return ValidationError::InvalidElf;

            const QC::u64 tableSize =
                static_cast<QC::u64>(programHeaderCount) * kElfProgramHeaderSize;
            if (!rangeWithin(programHeaderOffset, tableSize, size))
                return ValidationError::InvalidElf;

            bool foundLoadSegment = false;
            bool entryInExecutableSegment = false;
            for (QC::u32 i = 0; i < programHeaderCount; ++i)
            {
                const QC::u8* header =
                    bytes + programHeaderOffset + i * kElfProgramHeaderSize;
                const QC::u32 segmentType = readU32(header);
                if (segmentType == kPtInterp)
                    return ValidationError::InvalidProgramHeader;
                if (segmentType != kPtLoad)
                    continue;

                const QC::u32 flags = readU32(header + 4);
                const QC::u64 fileOffset = readU64(header + 8);
                const QC::u64 virtualAddress = readU64(header + 16);
                const QC::u64 fileSize = readU64(header + 32);
                const QC::u64 memorySize = readU64(header + 40);
                const QC::u64 alignment = readU64(header + 48);

                if ((flags & ~kKnownProgramFlags) != 0 ||
                    ((flags & (kPfWrite | kPfExecute)) == (kPfWrite | kPfExecute)) ||
                    fileSize > memorySize ||
                    !rangeWithin(fileOffset, fileSize, size) ||
                    virtualAddress >= kMaxUserAddress ||
                    memorySize > kMaxUserAddress - virtualAddress ||
                    (alignment > 1 &&
                     (!isPowerOfTwo(alignment) || alignment > kMaxAlignment ||
                      (fileOffset & (alignment - 1)) !=
                          (virtualAddress & (alignment - 1)))))
                    return ValidationError::InvalidProgramHeader;

                foundLoadSegment = true;
                if ((flags & kPfExecute) != 0 &&
                    entry >= virtualAddress &&
                    entry - virtualAddress < memorySize)
                    entryInExecutableSegment = true;
            }

            if (!foundLoadSegment)
                return ValidationError::InvalidProgramHeader;
            if (!entryInExecutableSegment)
                return ValidationError::InvalidEntryPoint;

            outEntry = entry;
            return ValidationError::None;
        }

        void computePackageDigest(const QC::u8* bytes, const Package& package,
                                  QC::u8 outDigest[32])
        {
            QC::u8 manifestDigest[32];
            QC::u8 payloadDigest[32];
            QC::u8 material[kDigestMaterialSize];
            QC::Sha256(bytes + package.manifestOffset,
                       static_cast<QC::usize>(package.manifestSize), manifestDigest);
            QC::Sha256(bytes + package.payloadOffset,
                       static_cast<QC::usize>(package.payloadSize), payloadDigest);

            for (QC::usize i = 0; i < kDigestOffset; ++i)
                material[i] = bytes[i];
            for (QC::usize i = 0; i < sizeof(manifestDigest); ++i)
                material[kDigestOffset + i] = manifestDigest[i];
            for (QC::usize i = 0; i < sizeof(payloadDigest); ++i)
                material[kDigestOffset + sizeof(manifestDigest) + i] = payloadDigest[i];
            QC::Sha256(material, sizeof(material), outDigest);
        }

        ValidationError validatePackage(const QC::u8* bytes, QC::usize size,
                                        Package& outPackage)
        {
            if (!bytes)
                return ValidationError::InvalidArgument;
            if (size < kHeaderSize)
                return ValidationError::Truncated;
            if (bytes[0] != 'C' || bytes[1] != 'A' ||
                bytes[2] != 'P' || bytes[3] != '0')
                return ValidationError::BadMagic;

            const QC::u16 formatVersion = readU16(bytes + 4);
            const QC::u16 abiVersion = readU16(bytes + 6);
            const QC::u32 headerSize = readU32(bytes + 8);
            const QC::u32 flags = readU32(bytes + 12);
            const QC::u32 payloadType = readU32(bytes + 16);
            const QC::u64 manifestOffset = readU64(bytes + 20);
            const QC::u64 manifestSize = readU64(bytes + 28);
            const QC::u64 payloadOffset = readU64(bytes + 36);
            const QC::u64 payloadSize = readU64(bytes + 44);
            const QC::u64 signatureOffset = readU64(bytes + 52);
            const QC::u32 signatureSize = readU32(bytes + 60);
            const QC::u32 reserved = readU32(bytes + 64);

            if (formatVersion != 2 || abiVersion != 1)
                return ValidationError::UnsupportedVersion;
            if ((flags & kFlagSigned) != 0)
                return ValidationError::UnsupportedSignature;
            if (flags != 0)
                return ValidationError::UnsupportedFlags;
            if (headerSize != kHeaderSize || payloadType != kPayloadElf64X86_64 ||
                manifestOffset != kHeaderSize || manifestSize == 0 ||
                signatureOffset != 0 || signatureSize != 0 || reserved != 0)
                return ValidationError::InvalidHeader;
            for (QC::u64 i = 100; i < kHeaderSize; ++i)
            {
                if (bytes[i] != 0)
                    return ValidationError::InvalidHeader;
            }

            if (!rangeWithin(manifestOffset, manifestSize, size))
                return ValidationError::InvalidManifest;
            const QC::u64 manifestEnd = manifestOffset + manifestSize;
            if (manifestEnd > static_cast<QC::u64>(-1) - 15)
                return ValidationError::InvalidHeader;
            const QC::u64 expectedPayloadOffset = (manifestEnd + 15) & ~static_cast<QC::u64>(15);
            if (payloadOffset != expectedPayloadOffset ||
                payloadSize < kElfHeaderSize ||
                !rangeWithin(payloadOffset, payloadSize, size) ||
                payloadOffset + payloadSize != size)
                return ValidationError::InvalidPayload;
            for (QC::u64 i = manifestEnd; i < payloadOffset; ++i)
            {
                if (bytes[i] != 0)
                    return ValidationError::InvalidHeader;
            }

            outPackage.formatVersion = formatVersion;
            outPackage.abiVersion = abiVersion;
            outPackage.flags = flags;
            outPackage.payloadType = payloadType;
            outPackage.manifestOffset = manifestOffset;
            outPackage.manifestSize = manifestSize;
            outPackage.payloadOffset = payloadOffset;
            outPackage.payloadSize = payloadSize;
            outPackage.signatureOffset = signatureOffset;
            outPackage.signatureSize = signatureSize;
            outPackage.imageSize = size;

            const ValidationError elfError =
                validateElf(bytes + payloadOffset, payloadSize, outPackage.elfEntry);
            if (elfError != ValidationError::None)
                return elfError;

            QC::u8 calculatedDigest[32];
            computePackageDigest(bytes, outPackage, calculatedDigest);
            QC::u8 digestDifference = 0;
            for (QC::usize i = 0; i < sizeof(calculatedDigest); ++i)
                digestDifference |= calculatedDigest[i] ^ bytes[kDigestOffset + i];
            if (digestDifference != 0)
                return ValidationError::BadDigest;

            if (!parsePermissions(bytes + outPackage.manifestOffset,
                                  outPackage.manifestSize, outPackage.permissions))
                return ValidationError::InvalidManifest;

            return ValidationError::None;
        }
    }

    ValidationError validate(const QC::u8* bytes, QC::usize size, Package& outPackage)
    {
        clearPackage(outPackage);
        const ValidationError error = validatePackage(bytes, size, outPackage);
        if (error != ValidationError::None)
            clearPackage(outPackage);
        return error;
    }
}
