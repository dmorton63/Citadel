#include "QKCapLoader.h"

#include "QCSha256.h"

namespace QK::Cap
{
    namespace
    {
        constexpr QC::u64 kHeaderSize = 96;
        constexpr QC::u64 kDigestOffset = 64;
        constexpr QC::u64 kSegmentSize = 48;
        constexpr QC::u64 kMaxAlignment = 2 * 1024 * 1024;
        constexpr QC::u64 kMaxUserRva = 0x0000800000000000ull;

        constexpr QC::u32 kFlagPie = 1u << 0;
        constexpr QC::u32 kFlagSigned = 1u << 1;
        constexpr QC::u32 kFlagDebug = 1u << 2;
        constexpr QC::u32 kKnownFlags = kFlagPie | kFlagSigned | kFlagDebug;

        constexpr QC::u32 kRead = SegmentRead;
        constexpr QC::u32 kWrite = SegmentWrite;
        constexpr QC::u32 kExecute = SegmentExecute;

        QC::u16 readU16(const QC::u8* bytes)
        {
            return static_cast<QC::u16>(bytes[0]) |
                   static_cast<QC::u16>(static_cast<QC::u16>(bytes[1]) << 8);
        }

        QC::u32 readU32(const QC::u8* bytes)
        {
            return static_cast<QC::u32>(bytes[0]) |
                   (static_cast<QC::u32>(bytes[1]) << 8) |
                   (static_cast<QC::u32>(bytes[2]) << 16) |
                   (static_cast<QC::u32>(bytes[3]) << 24);
        }

        QC::u64 readU64(const QC::u8* bytes)
        {
            return static_cast<QC::u64>(readU32(bytes)) |
                   (static_cast<QC::u64>(readU32(bytes + 4)) << 32);
        }

        bool rangeWithin(QC::u64 offset, QC::u64 length, QC::u64 total)
        {
            return offset <= total && length <= total - offset;
        }

        bool rangesOverlap(QC::u64 firstOffset, QC::u64 firstSize,
                           QC::u64 secondOffset, QC::u64 secondSize)
        {
            return firstSize != 0 && secondSize != 0 &&
                   firstOffset < secondOffset + secondSize &&
                   secondOffset < firstOffset + firstSize;
        }

        bool isPowerOfTwo(QC::u64 value)
        {
            return value != 0 && (value & (value - 1)) == 0;
        }

        void clearImage(Image& image)
        {
            image.formatVersion = 0;
            image.abiVersion = 0;
            image.flags = 0;
            image.segmentCount = 0;
            image.entryRva = 0;
            image.imageSize = 0;
            for (QC::u32 i = 0; i < Image::MaxSegments; ++i)
            {
                image.segments[i].type = SegmentType::Text;
                image.segments[i].flags = 0;
                image.segments[i].fileOffset = 0;
                image.segments[i].virtualAddress = 0;
                image.segments[i].fileSize = 0;
                image.segments[i].memorySize = 0;
                image.segments[i].alignment = 0;
            }
        }

        bool expectedPermissions(const Segment& segment)
        {
            switch (segment.type)
            {
            case SegmentType::Text:
                return segment.flags == (kRead | kExecute) &&
                       segment.fileSize != 0 &&
                       segment.fileSize == segment.memorySize;
            case SegmentType::ReadOnly:
            case SegmentType::Metadata:
                return segment.flags == kRead &&
                       segment.fileSize != 0 &&
                       segment.fileSize == segment.memorySize;
            case SegmentType::Data:
                return segment.flags == (kRead | kWrite) &&
                       segment.fileSize != 0 &&
                       segment.fileSize <= segment.memorySize;
            case SegmentType::Bss:
                return segment.flags == (kRead | kWrite) &&
                       segment.fileSize == 0;
            }
            return false;
        }

        void computeImageDigest(const QC::u8* bytes,
                                QC::u64 segmentTableOffset,
                                QC::u32 segmentCount,
                                const Segment* segments,
                                QC::u8 outDigest[32])
        {
            constexpr QC::usize kDigestBufferSize =
                static_cast<QC::usize>(kDigestOffset) +
                Image::MaxSegments * static_cast<QC::usize>(kSegmentSize + 32);
            QC::u8 material[kDigestBufferSize] = {};
            QC::usize used = 0;

            for (QC::usize i = 0; i < kDigestOffset; ++i)
                material[used++] = bytes[i];

            const QC::usize tableBytes =
                static_cast<QC::usize>(segmentCount * kSegmentSize);
            for (QC::usize i = 0; i < tableBytes; ++i)
                material[used++] = bytes[segmentTableOffset + i];

            for (QC::u32 i = 0; i < segmentCount; ++i)
            {
                QC::u8 segmentDigest[32];
                const QC::u8* payload = segments[i].fileSize == 0
                    ? nullptr
                    : bytes + segments[i].fileOffset;
                QC::Sha256(payload,
                           static_cast<QC::usize>(segments[i].fileSize),
                           segmentDigest);
                for (QC::usize j = 0; j < sizeof(segmentDigest); ++j)
                    material[used++] = segmentDigest[j];
            }

            QC::Sha256(material, used, outDigest);
        }
    }

    namespace
    {
        ValidationError validateImage(const QC::u8* bytes, QC::usize size, Image& outImage)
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
            const QC::u32 segmentCount = readU32(bytes + 16);
            const QC::u32 segmentEntrySize = readU32(bytes + 20);
            const QC::u64 segmentTableOffset = readU64(bytes + 24);
            const QC::u64 entryRva = readU64(bytes + 32);
            const QC::u64 imageSize = readU64(bytes + 40);
            const QC::u64 signatureOffset = readU64(bytes + 48);
            const QC::u32 signatureSize = readU32(bytes + 56);
            const QC::u32 reserved = readU32(bytes + 60);

            if (formatVersion != 1 || abiVersion != 1)
                return ValidationError::UnsupportedVersion;
            if ((flags & ~kKnownFlags) != 0)
                return ValidationError::UnsupportedFlags;
            if ((flags & kFlagSigned) != 0)
                return ValidationError::UnsupportedSignature;
            if (headerSize != kHeaderSize || reserved != 0 ||
                signatureOffset != 0 || signatureSize != 0)
                return ValidationError::InvalidHeader;
            if (segmentCount < 2 || segmentCount > Image::MaxSegments ||
                segmentEntrySize != kSegmentSize || (segmentTableOffset & 7) != 0)
                return ValidationError::InvalidSegmentTable;
            if (imageSize != size)
                return ValidationError::InvalidHeader;

            const QC::u64 tableBytes =
                static_cast<QC::u64>(segmentCount) * segmentEntrySize;
            if (segmentTableOffset < kHeaderSize ||
                !rangeWithin(segmentTableOffset, tableBytes, imageSize))
                return ValidationError::InvalidSegmentTable;

            bool foundText = false;
            bool foundMetadata = false;
            bool foundTypes[6] = {};

            outImage.formatVersion = formatVersion;
            outImage.abiVersion = abiVersion;
            outImage.flags = flags;
            outImage.segmentCount = segmentCount;
            outImage.entryRva = entryRva;
            outImage.imageSize = imageSize;

            for (QC::u32 i = 0; i < segmentCount; ++i)
            {
                const QC::u8* entry = bytes + segmentTableOffset + i * segmentEntrySize;
                Segment& segment = outImage.segments[i];
                const QC::u32 rawType = readU32(entry);
                if (rawType < static_cast<QC::u32>(SegmentType::Text) ||
                    rawType > static_cast<QC::u32>(SegmentType::Metadata) ||
                    foundTypes[rawType])
                    return ValidationError::InvalidSegment;

                segment.type = static_cast<SegmentType>(rawType);
                segment.flags = readU32(entry + 4);
                segment.fileOffset = readU64(entry + 8);
                segment.virtualAddress = readU64(entry + 16);
                segment.fileSize = readU64(entry + 24);
                segment.memorySize = readU64(entry + 32);
                segment.alignment = readU64(entry + 40);
                foundTypes[rawType] = true;

                if (!expectedPermissions(segment) ||
                    segment.memorySize == 0 ||
                    !isPowerOfTwo(segment.alignment) ||
                    segment.alignment > kMaxAlignment ||
                    segment.virtualAddress < 0x1000 ||
                    segment.virtualAddress >= kMaxUserRva ||
                    (segment.virtualAddress & (segment.alignment - 1)) != 0 ||
                    (segment.fileSize != 0 &&
                     (segment.fileOffset & (segment.alignment - 1)) != 0) ||
                    segment.memorySize > kMaxUserRva - segment.virtualAddress ||
                    !rangeWithin(segment.fileOffset, segment.fileSize, imageSize))
                    return ValidationError::InvalidSegment;

                if (segment.type == SegmentType::Bss && segment.fileOffset != 0)
                    return ValidationError::InvalidSegment;

                if (segment.type == SegmentType::Text)
                    foundText = true;
                if (segment.type == SegmentType::Metadata)
                    foundMetadata = true;

                if (segment.fileSize != 0 &&
                    (rangesOverlap(segment.fileOffset, segment.fileSize, 0, kHeaderSize) ||
                     rangesOverlap(segment.fileOffset, segment.fileSize,
                                   segmentTableOffset, tableBytes)))
                    return ValidationError::OverlappingSegments;

                for (QC::u32 j = 0; j < i; ++j)
                {
                    const Segment& previous = outImage.segments[j];
                    if (rangesOverlap(segment.fileOffset, segment.fileSize,
                                      previous.fileOffset, previous.fileSize) ||
                        rangesOverlap(segment.virtualAddress, segment.memorySize,
                                      previous.virtualAddress, previous.memorySize))
                        return ValidationError::OverlappingSegments;
                }
            }

            if (!foundText || !foundMetadata)
                return ValidationError::InvalidSegment;

            bool entryInText = false;
            for (QC::u32 i = 0; i < segmentCount; ++i)
            {
                const Segment& segment = outImage.segments[i];
                if (segment.type == SegmentType::Text &&
                    entryRva >= segment.virtualAddress &&
                    entryRva - segment.virtualAddress < segment.memorySize)
                {
                    entryInText = true;
                    break;
                }
            }
            if (!entryInText)
                return ValidationError::InvalidEntryPoint;

            QC::u8 calculatedDigest[32];
            computeImageDigest(bytes, segmentTableOffset, segmentCount,
                               outImage.segments, calculatedDigest);
            QC::u8 digestDifference = 0;
            for (QC::usize i = 0; i < sizeof(calculatedDigest); ++i)
                digestDifference |= calculatedDigest[i] ^ bytes[kDigestOffset + i];
            if (digestDifference != 0)
                return ValidationError::BadDigest;

            return ValidationError::None;
        }
    }

    ValidationError validate(const QC::u8* bytes, QC::usize size, Image& outImage)
    {
        clearImage(outImage);
        const ValidationError error = validateImage(bytes, size, outImage);
        if (error != ValidationError::None)
            clearImage(outImage);
        return error;
    }
}
