#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

#include "QCSha256.h"
#include "QCLogger.h"
#include "QKCapImage.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"

namespace
{
    constexpr QC::PhysAddr kPhysicalBase = 0x100000;
    constexpr QC::usize kPhysicalPages = 128;
    constexpr QC::usize kPayload = 144;
    constexpr QC::usize kElfSize = 0x1700;
    constexpr QC::usize kCodeOffset = 0x203;
    constexpr QC::usize kCodeSize = 5000;
    constexpr QC::usize kDataOffset = 0x1600;
    constexpr QC::usize kHeader1 = kPayload + 64;
    constexpr QC::usize kHeader2 = kHeader1 + 56;
    constexpr QC::VirtAddr kBias = 0x400000;
    alignas(4096) QC::u8 g_memory[kPhysicalPages * 4096] = {};

    void write(QC::u8* dest, QC::u64 value, QC::usize size)
    {
        for (QC::usize i = 0; i < size; ++i)
            dest[i] = static_cast<QC::u8>(value >> (i * 8));
    }

    void seal(std::vector<QC::u8>& package)
    {
        QC::u8 material[132] = {};
        std::memcpy(material, package.data(), 68);
        QC::Sha256(package.data() + 128, 2, material + 68);
        QC::Sha256(package.data() + kPayload, kElfSize, material + 100);
        QC::Sha256(material, sizeof(material), package.data() + 68);
    }

    std::vector<QC::u8> makePackage()
    {
        std::vector<QC::u8> bytes(kPayload + kElfSize, 0);
        std::memcpy(bytes.data(), "CAP0", 4);
        write(bytes.data() + 4, 2, 2);
        write(bytes.data() + 6, 1, 2);
        write(bytes.data() + 8, 128, 4);
        write(bytes.data() + 16, 1, 4);
        write(bytes.data() + 20, 128, 8);
        write(bytes.data() + 28, 2, 8);
        write(bytes.data() + 36, kPayload, 8);
        write(bytes.data() + 44, kElfSize, 8);
        bytes[128] = '{';
        bytes[129] = '}';
        QC::u8* elf = bytes.data() + kPayload;
        std::memcpy(elf, "\x7f" "ELF", 4);
        elf[4] = 2;
        elf[5] = 1;
        elf[6] = 1;
        write(elf + 16, 3, 2);
        write(elf + 18, 62, 2);
        write(elf + 20, 1, 4);
        write(elf + 24, 0x1003, 8);
        write(elf + 32, 64, 8);
        write(elf + 52, 64, 2);
        write(elf + 54, 56, 2);
        write(elf + 56, 2, 2);
        write(bytes.data() + kHeader1, 1, 4);
        write(bytes.data() + kHeader1 + 4, 5, 4);
        write(bytes.data() + kHeader1 + 8, kCodeOffset, 8);
        write(bytes.data() + kHeader1 + 16, 0x1003, 8);
        write(bytes.data() + kHeader1 + 32, kCodeSize, 8);
        write(bytes.data() + kHeader1 + 40, 6000, 8);
        write(bytes.data() + kHeader1 + 48, 1, 8);
        write(bytes.data() + kHeader2, 1, 4);
        write(bytes.data() + kHeader2 + 4, 6, 4);
        write(bytes.data() + kHeader2 + 8, kDataOffset, 8);
        write(bytes.data() + kHeader2 + 16, 0x4000, 8);
        write(bytes.data() + kHeader2 + 32, 3, 8);
        write(bytes.data() + kHeader2 + 40, 16, 8);
        write(bytes.data() + kHeader2 + 48, 1, 8);
        for (QC::usize i = 0; i < kCodeSize; ++i)
            elf[kCodeOffset + i] = static_cast<QC::u8>(i % 251 + 1);
        elf[kDataOffset] = 0xaa;
        elf[kDataOffset + 1] = 0xbb;
        elf[kDataOffset + 2] = 0xcc;
        seal(bytes);
        return bytes;
    }
}

QC::u64 getHHDMOffset()
{
    return reinterpret_cast<QC::VirtAddr>(g_memory) - kPhysicalBase;
}

namespace QC
{
    Logger::Logger() = default;
    Logger& Logger::instance()
    {
        static Logger logger;
        return logger;
    }
    void Logger::debug(const char*, const char*, ...) {}
    void Logger::info(const char*, const char*, ...) {}
    void Logger::error(const char*, const char*, ...) {}
    void Logger::fatal(const char*, const char*, ...) {}
}

int main(int argc, char** argv)
{
    using namespace QK::Memory;
    using QK::Cap::Image;
    using QK::Cap::ImageFrame;
    auto& pmm = PMM::instance();
    const MemoryRegion region{kPhysicalBase, kPhysicalPages * PAGE_SIZE,
                              MemoryRegion::Type::Available};
    QC::u8 bitmap[64] = {};
    if (pmm.initialize(&region, 1, bitmap, sizeof(bitmap)) != QC::Status::Success)
    {
        std::cerr << "could not initialize test PMM\n";
        return 2;
    }
    const QC::PhysAddr kernelRoot = pmm.allocatePage();
    if (!kernelRoot)
    {
        std::cerr << "could not allocate test kernel root\n";
        return 2;
    }
    std::memset(phys_to_virt<void>(kernelRoot), 0, PAGE_SIZE);
    auto& vmm = VMM::instance();
    if (vmm.initialize(kernelRoot) != QC::Status::Success)
    {
        std::cerr << "could not initialize test VMM\n";
        return 2;
    }
    const QC::usize baseline = pmm.freePages();
    if (argc == 3 && std::strcmp(argv[1], "--map") == 0)
    {
        std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
        if (!input || input.tellg() <= 0)
        {
            std::cerr << "could not read CAP package\n";
            return 2;
        }
        std::vector<QC::u8> bytes(static_cast<std::size_t>(input.tellg()));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
        ImageFrame storage[64]{};
        Image loaded;
        if (!input || QK::Cap::mapImage(bytes.data(), bytes.size(), kBias, storage, 64, loaded) !=
                          QC::Status::Success)
        {
            std::cerr << "CAP image mapping failed\n";
            return 1;
        }
        if (QK::Cap::unmapImage(loaded) != QC::Status::Success || pmm.freePages() != baseline)
        {
            std::cerr << "CAP image cleanup failed\n";
            return 1;
        }
        return 0;
    }
    if (argc != 1)
    {
        std::cerr << "usage: test_cap_image [--map package.cap]\n";
        return 2;
    }
    std::vector<QC::u8> package = makePackage();
    ImageFrame frames[3]{};
    Image image;

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Success);
    assert(image.addressSpace() != 0 && image.entry() == kBias + 0x1003);
    assert(image.frameCount() == 3);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Busy);
    const auto codeFlags = PageFlags::Present | PageFlags::User;
    const auto dataFlags = PageFlags::Present | PageFlags::User |
                           PageFlags::Writable | PageFlags::NoExecute;
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x1000) == codeFlags);
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x2000) == codeFlags);
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x4000) == dataFlags);
    assert(!vmm.isMappedInAddressSpace(image.addressSpace(), kBias + 0x3000));
    assert(!vmm.isMappedInAddressSpace(kernelRoot, kBias + 0x1000));
    auto byteAt = [&](QC::VirtAddr address) {
        return *phys_to_virt<QC::u8>(vmm.translateInAddressSpace(image.addressSpace(), address));
    };
    assert(byteAt(kBias + 0x1000) == 0);
    for (QC::usize i = 0; i < kCodeSize; ++i)
        assert(byteAt(kBias + 0x1003 + i) == static_cast<QC::u8>(i % 251 + 1));
    for (QC::usize i = kCodeSize; i < 6000; ++i)
        assert(byteAt(kBias + 0x1003 + i) == 0);
    assert(byteAt(kBias + 0x4000) == 0xaa && byteAt(kBias + 0x4002) == 0xcc);
    assert(byteAt(kBias + 0x4003) == 0 && byteAt(kBias + 0x400f) == 0);
    assert(QK::Cap::unmapImage(image) == QC::Status::Success);
    assert(image.addressSpace() == 0 && image.frameCount() == 0 && pmm.freePages() == baseline);
    assert(QK::Cap::unmapImage(image) == QC::Status::InvalidParam);

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Success);
    QC::PhysAddr imageFrames[3]{};
    QC::PhysAddr extraFrames[3]{};
    const QC::VirtAddr extraAddresses[] = {0x405000, 0x406000, 0x408000};
    for (QC::usize i = 0; i < 3; ++i)
    {
        imageFrames[i] = frames[i].physical;
        extraFrames[i] = pmm.allocatePage();
        assert(extraFrames[i] != 0);
        phys_to_virt<QC::u8>(extraFrames[i])[0] = static_cast<QC::u8>(i + 1);
        assert(vmm.mapInAddressSpace(image.addressSpace(), extraAddresses[i], extraFrames[i],
                                     dataFlags) == QC::Status::Success);
        assert(vmm.translateInAddressSpace(image.addressSpace(), extraAddresses[i]) ==
               extraFrames[i]);
    }
    assert(QK::Cap::unmapImage(image) == QC::Status::Success);
    assert(image.addressSpace() == 0 && image.frameCount() == 0);
    assert(pmm.freePages() == baseline - 3);
    bool imageFrameReused[3]{};
    std::vector<QC::PhysAddr> availableFrames;
    while (pmm.freePages() > 0)
    {
        const QC::PhysAddr page = pmm.allocatePage();
        assert(page != 0);
        for (QC::usize i = 0; i < 3; ++i)
        {
            assert(page != extraFrames[i]);
            if (page == imageFrames[i])
                imageFrameReused[i] = true;
        }
        availableFrames.push_back(page);
    }
    for (QC::usize i = 0; i < 3; ++i)
    {
        assert(imageFrameReused[i] && frames[i].physical == 0);
        assert(phys_to_virt<QC::u8>(extraFrames[i])[0] == i + 1);
    }
    for (QC::PhysAddr page : availableFrames)
        pmm.freePage(page);
    for (QC::PhysAddr page : extraFrames)
    {
        const QC::usize beforeFree = pmm.freePages();
        pmm.freePage(page);
        assert(pmm.freePages() == beforeFree + 1);
    }
    assert(pmm.freePages() == baseline);

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 2, image) ==
           QC::Status::OutOfMemory);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias + 1, frames, 3, image) ==
           QC::Status::InvalidParam);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, nullptr, 3, image) ==
           QC::Status::InvalidParam);
    assert(pmm.freePages() == baseline);
    auto bad = package;
    bad[kPayload + kCodeOffset] ^= 1;
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::InvalidParam);
    bad = package;
    write(bad.data() + kHeader2 + 16, 0x2000, 8);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::NotSupported);
    bad = package;
    write(bad.data() + kPayload + 24, kCodeOffset, 8);
    write(bad.data() + kHeader1 + 16, kCodeOffset, 8);
    write(bad.data() + kHeader1 + 48, 0x200000, 8);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias + PAGE_SIZE, frames, 3, image) ==
           QC::Status::NotSupported);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), 0, frames, 3, image) ==
           QC::Status::InvalidParam);
    bad = package;
    write(bad.data() + kHeader2 + 4, 2, 4);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::NotSupported);
    assert(QK::Cap::mapImage(package.data(), package.size(), 0x00007FFFFFFFF000ull,
                             frames, 3, image) == QC::Status::InvalidParam);
    assert(pmm.freePages() == baseline);

    for (QC::usize available = 1; available <= 6; ++available)
    {
        std::vector<QC::PhysAddr> held;
        while (pmm.freePages() > available)
            held.push_back(pmm.allocatePage());
        assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
               QC::Status::OutOfMemory);
        assert(image.addressSpace() == 0 && pmm.freePages() == available);
        for (QC::PhysAddr page : held)
            pmm.freePage(page);
        assert(pmm.freePages() == baseline);
    }
    std::cout << "CAP image mapping tests passed\n";
}
