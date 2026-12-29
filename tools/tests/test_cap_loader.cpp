#include <cassert>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "QKAppABI.h"
#include "QKCapLoader.h"
#include "QCSha256.h"

namespace
{
    constexpr std::size_t kHeaderSize = 128;
    constexpr std::size_t kElfHeaderSize = 64;
    constexpr std::size_t kElfProgramHeaderSize = 56;
    constexpr std::size_t kElfSize = kElfHeaderSize + kElfProgramHeaderSize + 1;
    constexpr std::size_t kManifestOffset = kHeaderSize;
    constexpr char kManifest[] =
        "{\"appId\":\"test.hello\",\"version\":\"1.0.0\","
        "\"entry\":\"_citadel_app_entry\",\"minPlatformVersion\":\"0.1\","
        "\"permissions\":[]}";
    constexpr std::size_t kManifestSize = sizeof(kManifest) - 1;
    constexpr std::size_t kPayloadOffset =
        (kManifestOffset + kManifestSize + 15) & ~static_cast<std::size_t>(15);
    constexpr std::size_t kImageSize = kPayloadOffset + kElfSize;

    void writeU16(QC::u8* out, QC::u16 value)
    {
        out[0] = static_cast<QC::u8>(value);
        out[1] = static_cast<QC::u8>(value >> 8);
    }

    void writeU32(QC::u8* out, QC::u32 value)
    {
        for (QC::u32 i = 0; i < 4; ++i)
            out[i] = static_cast<QC::u8>(value >> (i * 8));
    }

    void writeU64(QC::u8* out, QC::u64 value)
    {
        for (QC::u32 i = 0; i < 8; ++i)
            out[i] = static_cast<QC::u8>(value >> (i * 8));
    }

    std::vector<QC::u8> makeElf()
    {
        std::vector<QC::u8> elf(kElfSize, 0);
        elf[0] = 0x7F;
        elf[1] = 'E';
        elf[2] = 'L';
        elf[3] = 'F';
        elf[4] = 2;
        elf[5] = 1;
        elf[6] = 1;
        writeU16(elf.data() + 16, 3);
        writeU16(elf.data() + 18, 62);
        writeU32(elf.data() + 20, 1);
        writeU64(elf.data() + 24, kElfHeaderSize + kElfProgramHeaderSize);
        writeU64(elf.data() + 32, kElfHeaderSize);
        writeU16(elf.data() + 52, kElfHeaderSize);
        writeU16(elf.data() + 54, kElfProgramHeaderSize);
        writeU16(elf.data() + 56, 1);

        QC::u8* programHeader = elf.data() + kElfHeaderSize;
        writeU32(programHeader, 1);
        writeU32(programHeader + 4, 5);
        writeU64(programHeader + 8, 0);
        writeU64(programHeader + 16, 0);
        writeU64(programHeader + 24, 0);
        writeU64(programHeader + 32, kElfSize);
        writeU64(programHeader + 40, kElfSize);
        writeU64(programHeader + 48, 4096);
        elf[kElfSize - 1] = 0xC3;
        return elf;
    }

    void sealTestPackage(std::vector<QC::u8>& package)
    {
        QC::u8 manifestDigest[32];
        QC::u8 payloadDigest[32];
        QC::u8 material[68 + 32 + 32] = {};
        QC::Sha256(package.data() + kManifestOffset, kManifestSize, manifestDigest);
        QC::Sha256(package.data() + kPayloadOffset, kElfSize, payloadDigest);
        std::memcpy(material, package.data(), 68);
        std::memcpy(material + 68, manifestDigest, sizeof(manifestDigest));
        std::memcpy(material + 100, payloadDigest, sizeof(payloadDigest));
        QC::Sha256(material, sizeof(material), package.data() + 68);
    }

    std::vector<QC::u8> makeValidPackage()
    {
        std::vector<QC::u8> package(kImageSize, 0);
        package[0] = 'C';
        package[1] = 'A';
        package[2] = 'P';
        package[3] = '0';
        writeU16(package.data() + 4, 2);
        writeU16(package.data() + 6, 1);
        writeU32(package.data() + 8, kHeaderSize);
        writeU32(package.data() + 16, 1);
        writeU64(package.data() + 20, kManifestOffset);
        writeU64(package.data() + 28, kManifestSize);
        writeU64(package.data() + 36, kPayloadOffset);
        writeU64(package.data() + 44, kElfSize);
        std::memcpy(package.data() + kManifestOffset, kManifest, kManifestSize);
        const std::vector<QC::u8> elf = makeElf();
        std::memcpy(package.data() + kPayloadOffset, elf.data(), elf.size());
        sealTestPackage(package);
        return package;
    }

    std::vector<QC::u8> makePackageWithManifest(const char* manifest)
    {
        const std::size_t manifestSize = std::strlen(manifest);
        const std::size_t payloadOffset =
            (kHeaderSize + manifestSize + 15) & ~static_cast<std::size_t>(15);
        std::vector<QC::u8> elf = makeElf();
        std::vector<QC::u8> package(payloadOffset + elf.size(), 0);
        package[0] = 'C';
        package[1] = 'A';
        package[2] = 'P';
        package[3] = '0';
        writeU16(package.data() + 4, 2);
        writeU16(package.data() + 6, 1);
        writeU32(package.data() + 8, kHeaderSize);
        writeU32(package.data() + 16, 1);
        writeU64(package.data() + 20, kHeaderSize);
        writeU64(package.data() + 28, manifestSize);
        writeU64(package.data() + 36, payloadOffset);
        writeU64(package.data() + 44, elf.size());
        std::memcpy(package.data() + kHeaderSize, manifest, manifestSize);
        std::memcpy(package.data() + payloadOffset, elf.data(), elf.size());
        QC::u8 manifestDigest[32];
        QC::u8 payloadDigest[32];
        QC::u8 material[68 + 32 + 32] = {};
        QC::Sha256(package.data() + kHeaderSize, manifestSize, manifestDigest);
        QC::Sha256(package.data() + payloadOffset, elf.size(), payloadDigest);
        std::memcpy(material, package.data(), 68);
        std::memcpy(material + 68, manifestDigest, sizeof(manifestDigest));
        std::memcpy(material + 100, payloadDigest, sizeof(payloadDigest));
        QC::Sha256(material, sizeof(material), package.data() + 68);
        return package;
    }
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--validate") == 0)
    {
        std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
        if (!input)
        {
            std::cerr << "could not open CAP package\n";
            return 2;
        }
        const std::streamoff length = input.tellg();
        if (length <= 0)
        {
            std::cerr << "CAP package is empty or unreadable\n";
            return 2;
        }
        std::vector<QC::u8> bytes(static_cast<std::size_t>(length));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes.data()), length);
        if (!input)
        {
            std::cerr << "could not read CAP package\n";
            return 2;
        }
        QK::Cap::Package parsed;
        const QK::Cap::ValidationError error =
            QK::Cap::validate(bytes.data(), bytes.size(), parsed);
        if (error != QK::Cap::ValidationError::None)
        {
            std::cerr << "CAP validation failed: "
                      << static_cast<unsigned>(error) << '\n';
            return 1;
        }
        return 0;
    }

    if (argc != 1)
    {
        std::cerr << "usage: test_cap_loader [--validate package.cap]\n";
        return 2;
    }

    using QK::Cap::Package;
    using QK::Cap::ValidationError;

    static_assert(sizeof(QK::App::EntryPoint) == sizeof(void*));
    static_assert(sizeof(QK::App::AppContext) == 72);

    Package parsed;
    std::vector<QC::u8> package = makeValidPackage();
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::None);
    assert(parsed.formatVersion == 2);
    assert(parsed.abiVersion == 1);
    assert(parsed.payloadType == 1);
    assert(parsed.permissions == 0);
    assert(parsed.manifestOffset == kManifestOffset);
    assert(parsed.manifestSize == kManifestSize);
    assert(parsed.payloadOffset == kPayloadOffset);
    assert(parsed.payloadSize == kElfSize);
    assert(parsed.elfEntry == kElfHeaderSize + kElfProgramHeaderSize);
    assert(parsed.permissions == 0);

    package = makePackageWithManifest(
        "{\"appId\":\"test.hello\",\"version\":\"1.0.0\","
        "\"entry\":\"_citadel_app_entry\",\"minPlatformVersion\":\"0.1\","
        "\"permissions\":[\"fs.read\",\"fs.write\",\"process.spawn\"]}");
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::None);
    assert(parsed.permissions ==
           (QK::Cap::PermissionFsRead | QK::Cap::PermissionFsWrite |
            QK::Cap::PermissionProcessSpawn));

    package = makePackageWithManifest(
        "{\"appId\":\"test.hello\",\"version\":\"1.0.0\","
        "\"entry\":\"_citadel_app_entry\",\"minPlatformVersion\":\"0.1\","
        "\"permissions\":[\"fs.read\",\"fs.read\"]}");
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidManifest);

    package = makePackageWithManifest(
        "{\"appId\":\"test.hello\",\"version\":\"1.0.0\","
        "\"entry\":\"_citadel_app_entry\",\"minPlatformVersion\":\"0.1\","
        "\"permissions\":[\"unknown.permission\"]}");
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidManifest);

    package = makePackageWithManifest(
        "{\"appId\":\"test.hello\",\"version\":\"1.0.0\","
        "\"entry\":\"_citadel_app_entry\",\"minPlatformVersion\":\"0.1\","
        "\"permissions\":\"fs.read\"}");
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidManifest);

    package = makeValidPackage();
    package[kPayloadOffset + kElfSize - 1] ^= 1;
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::BadDigest);

    package = makeValidPackage();
    package.push_back(0);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidPayload);

    package = makeValidPackage();
    writeU64(package.data() + kPayloadOffset + 24, 0x10000);
    sealTestPackage(package);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidEntryPoint);

    package = makeValidPackage();
    writeU32(package.data() + kPayloadOffset + kElfHeaderSize + 4, 7);
    sealTestPackage(package);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidProgramHeader);

    package = makeValidPackage();
    writeU16(package.data() + kPayloadOffset + 18, 3);
    sealTestPackage(package);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidElf);

    package = makeValidPackage();
    writeU32(package.data() + kPayloadOffset + kElfHeaderSize, 3);
    sealTestPackage(package);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidProgramHeader);

    package = makeValidPackage();
    writeU64(package.data() + kPayloadOffset + 32, 0xFFFFFFFFFFFFFFF0ull);
    sealTestPackage(package);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidElf);

    package = makeValidPackage();
    package[kManifestOffset + kManifestSize] = 1;
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidHeader);

    package = makeValidPackage();
    writeU32(package.data() + 12, 1);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::UnsupportedSignature);

    package = makeValidPackage();
    writeU32(package.data() + 64, 1);
    assert(QK::Cap::validate(package.data(), package.size(), parsed) == ValidationError::InvalidHeader);

    package = makeValidPackage();
    assert(QK::Cap::validate(package.data(), package.size() - 1, parsed) == ValidationError::InvalidPayload);
    assert(parsed.imageSize == 0);
    assert(QK::Cap::validate(nullptr, package.size(), parsed) == ValidationError::InvalidArgument);
    assert(QK::Cap::validate(package.data(), kHeaderSize - 1, parsed) == ValidationError::Truncated);

    std::cout << "CAP0 v0.2 package validation tests passed" << std::endl;
    return 0;
}
