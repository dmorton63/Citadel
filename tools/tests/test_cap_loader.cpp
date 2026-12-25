#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

#include "QKAppABI.h"
#include "QKCapLoader.h"
#include "QCSha256.h"

namespace
{
    constexpr std::size_t kHeaderSize = 96;
    constexpr std::size_t kSegmentEntrySize = 48;
    constexpr std::size_t kSegmentTableOffset = kHeaderSize;
    constexpr std::size_t kTextOffset = kSegmentTableOffset + 2 * kSegmentEntrySize;
    constexpr std::size_t kMetadataOffset = kTextOffset + 8;
    constexpr std::size_t kImageSize = kMetadataOffset + 8;
    using TestImage = std::array<QC::u8, kImageSize>;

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

    void writeSegment(QC::u8* out, QK::Cap::SegmentType type, QC::u32 flags,
                      QC::u64 fileOffset, QC::u64 virtualAddress,
                      QC::u64 fileSize, QC::u64 memorySize, QC::u64 alignment)
    {
        writeU32(out, static_cast<QC::u32>(type));
        writeU32(out + 4, flags);
        writeU64(out + 8, fileOffset);
        writeU64(out + 16, virtualAddress);
        writeU64(out + 24, fileSize);
        writeU64(out + 32, memorySize);
        writeU64(out + 40, alignment);
    }

    void sealTestImage(TestImage& image)
    {
        QC::u8 material[64 + 2 * kSegmentEntrySize + 2 * 32] = {};
        std::memcpy(material, image.data(), 64);
        std::memcpy(material + 64, image.data() + kSegmentTableOffset,
                    2 * kSegmentEntrySize);

        QC::u8 digest[32];
        QC::Sha256(image.data() + kTextOffset, 8, digest);
        std::memcpy(material + 64 + 2 * kSegmentEntrySize, digest, sizeof(digest));
        QC::Sha256(image.data() + kMetadataOffset, 8, digest);
        std::memcpy(material + 64 + 2 * kSegmentEntrySize + 32, digest, sizeof(digest));
        QC::Sha256(material, sizeof(material), image.data() + 64);
    }

    TestImage makeValidImage()
    {
        TestImage image = {};
        image[0] = 'C';
        image[1] = 'A';
        image[2] = 'P';
        image[3] = '0';
        writeU16(image.data() + 4, 1);
        writeU16(image.data() + 6, 1);
        writeU32(image.data() + 8, kHeaderSize);
        writeU32(image.data() + 12, 1); // PIE
        writeU32(image.data() + 16, 2);
        writeU32(image.data() + 20, kSegmentEntrySize);
        writeU64(image.data() + 24, kSegmentTableOffset);
        writeU64(image.data() + 32, 0x1000);
        writeU64(image.data() + 40, kImageSize);
        writeSegment(image.data() + kSegmentTableOffset,
                     QK::Cap::SegmentType::Text, QK::Cap::SegmentRead | QK::Cap::SegmentExecute,
                     kTextOffset, 0x1000, 8, 8, 8);
        writeSegment(image.data() + kSegmentTableOffset + kSegmentEntrySize,
                     QK::Cap::SegmentType::Metadata, QK::Cap::SegmentRead,
                     kMetadataOffset, 0x2000, 8, 8, 8);
        image[kTextOffset] = 0x90;
        image[kMetadataOffset] = 0x01;
        sealTestImage(image);
        return image;
    }
}

int main(int argc, char** argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--validate") == 0)
    {
        std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
        if (!input)
        {
            std::cerr << "could not open CAP image\n";
            return 2;
        }
        const std::streamoff length = input.tellg();
        if (length <= 0)
        {
            std::cerr << "CAP image is empty or unreadable\n";
            return 2;
        }
        std::vector<QC::u8> bytes(static_cast<std::size_t>(length));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes.data()), length);
        if (!input)
        {
            std::cerr << "could not read CAP image\n";
            return 2;
        }
        QK::Cap::Image parsed;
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
        std::cerr << "usage: test_cap_loader [--validate image.cap]\n";
        return 2;
    }

    using QK::Cap::Image;
    using QK::Cap::ValidationError;

    static_assert(sizeof(QK::App::EntryPoint) == sizeof(void*));
    static_assert(sizeof(QK::App::AppContext) == 72);

    Image parsed;
    TestImage image = makeValidImage();
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::None);
    assert(parsed.formatVersion == 1);
    assert(parsed.abiVersion == 1);
    assert(parsed.entryRva == 0x1000);
    assert(parsed.segmentCount == 2);
    assert(parsed.segments[0].type == QK::Cap::SegmentType::Text);

    image = makeValidImage();
    image[kTextOffset] ^= 1;
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::BadDigest);

    image = makeValidImage();
    assert(QK::Cap::validate(image.data(), image.size() - 1, parsed) == ValidationError::InvalidHeader);

    image = makeValidImage();
    writeU64(image.data() + kSegmentTableOffset + kSegmentEntrySize + 16, 0x1000);
    sealTestImage(image);
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::OverlappingSegments);
    assert(parsed.segmentCount == 0);

    image = makeValidImage();
    writeU64(image.data() + 32, 0x3000);
    sealTestImage(image);
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::InvalidEntryPoint);

    image = makeValidImage();
    writeU32(image.data() + kSegmentTableOffset + 4,
             QK::Cap::SegmentRead | QK::Cap::SegmentWrite | QK::Cap::SegmentExecute);
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::InvalidSegment);

    image = makeValidImage();
    writeU64(image.data() + kSegmentTableOffset + 8, image.size());
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::InvalidSegment);

    image = makeValidImage();
    writeU64(image.data() + kSegmentTableOffset + 16, 0xFFFFFFFFFFFFF000ull);
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::InvalidSegment);

    image = makeValidImage();
    writeU32(image.data() + 12, 1u << 1);
    assert(QK::Cap::validate(image.data(), image.size(), parsed) == ValidationError::UnsupportedSignature);

    assert(QK::Cap::validate(nullptr, image.size(), parsed) == ValidationError::InvalidArgument);
    assert(QK::Cap::validate(image.data(), kHeaderSize - 1, parsed) == ValidationError::Truncated);

    std::cout << "CAP loader validation tests passed" << std::endl;
    return 0;
}
