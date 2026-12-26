#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>

#include "QKMemPMM.h"
#include "QKMemPaging.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"
#include "QCLogger.h"

namespace
{
    constexpr QC::PhysAddr kPhysicalBase = 0x100000;
    constexpr QC::usize kPhysicalPages = 512;
    alignas(4096) QC::u8 g_physicalMemory[kPhysicalPages * 4096] = {};
}

QC::u64 getHHDMOffset()
{
    return reinterpret_cast<QC::VirtAddr>(g_physicalMemory) - kPhysicalBase;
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

int main()
{
    using namespace QK::Memory;
    PMM& pmm = PMM::instance();
    const MemoryRegion region = {
        kPhysicalBase,
        kPhysicalPages * PAGE_SIZE,
        MemoryRegion::Type::Available
    };
    QC::u8 bitmap[128] = {};
    const QC::usize bitmapSize = PMM::bitmapBytesRequired(&region, 1);
    assert(bitmapSize <= sizeof(bitmap));
    assert(pmm.initialize(&region, 1, bitmap, sizeof(bitmap)) == QC::Status::Success);

    const QC::PhysAddr kernelPML4 = pmm.allocatePage();
    assert(kernelPML4 != 0);
    QC::u64* kernelRoot = phys_to_virt<QC::u64>(kernelPML4);
    std::memset(kernelRoot, 0, PAGE_SIZE);

    const QC::PhysAddr kernelPDPT = pmm.allocatePage();
    assert(kernelPDPT != 0);
    std::memset(phys_to_virt<void>(kernelPDPT), 0, PAGE_SIZE);
    kernelRoot[256] = kernelPDPT | 7;
    QC::u64* pdpt = phys_to_virt<QC::u64>(kernelPDPT);
    pdpt[0] = 0x80000000ull | 0x83;
    pdpt[1] = 0x40000000ull | 0x83;
    kernelRoot[511] = 0x12345003ull;

    VMM& vmm = VMM::instance();
    assert(vmm.initialize(kernelPML4) == QC::Status::Success);
    assert(vmm.initialize(kernelPML4) == QC::Status::Success);
    assert(vmm.translateInAddressSpace(kernelPML4, 0xFFFF800012345678ull) ==
           0x92345678ull);
    assert(vmm.translateInAddressSpace(kernelPML4, 0xFFFF800040012345ull) ==
           0x40012345ull);

    const QC::PhysAddr firstSpace = vmm.createAddressSpace();
    const QC::PhysAddr secondSpace = vmm.createAddressSpace();
    assert(firstSpace != 0 && secondSpace != 0 && firstSpace != secondSpace);
    QC::u64* firstRoot = phys_to_virt<QC::u64>(firstSpace);
    QC::u64* secondRoot = phys_to_virt<QC::u64>(secondSpace);
    assert(firstRoot[256] == (kernelRoot[256] & ~4ull));
    assert(firstRoot[511] == (kernelRoot[511] & ~4ull));
    assert(secondRoot[256] == (kernelRoot[256] & ~4ull));
    assert(firstRoot[0] == 0 && secondRoot[0] == 0);
    assert(vmm.destroyAddressSpace(kernelPML4) == QC::Status::InvalidParam);

    const QC::PhysAddr userFrame = pmm.allocatePage();
    assert(userFrame != 0);
    constexpr QC::VirtAddr userAddress = 0x400000;
    const PageFlags userDataFlags =
        PageFlags::Present | PageFlags::Writable | PageFlags::User | PageFlags::NoExecute;
    assert(vmm.mapInAddressSpace(firstSpace, userAddress, userFrame, userDataFlags) ==
           QC::Status::Success);
    assert(vmm.translateInAddressSpace(firstSpace, userAddress + 0x123) ==
           userFrame + 0x123);
    assert(vmm.translateInAddressSpace(secondSpace, userAddress) == 0);
    assert(vmm.getFlagsInAddressSpace(firstSpace, userAddress) == userDataFlags);
    UserPageInfo userInfo{};
    assert(vmm.queryUserPageInAddressSpace(firstSpace, userAddress + 0x123, userInfo));
    assert(userInfo.physical == userFrame && userInfo.writable && !userInfo.executable);
    UserPageInfo unchanged{0x123000, true, true};
    assert(!vmm.queryUserPageInAddressSpace(0, userAddress, unchanged));
    assert(!vmm.queryUserPageInAddressSpace(firstSpace + 1, userAddress, unchanged));
    assert(!vmm.queryUserPageInAddressSpace(secondSpace, userAddress, unchanged));
    assert(!vmm.queryUserPageInAddressSpace(firstSpace, 0, unchanged));
    assert(!vmm.queryUserPageInAddressSpace(firstSpace, 0xFFFF800000000000ull, unchanged));
    assert(unchanged.physical == 0x123000 && unchanged.writable && unchanged.executable);

    const QC::u64 firstPML4Entry = firstRoot[pml4Index(userAddress)];
    assert((firstPML4Entry & 7) == 7);
    QC::u64* userPDPT = phys_to_virt<QC::u64>(firstPML4Entry & 0x000FFFFFFFFFF000ull);
    const QC::u64 firstPDPTEntry = userPDPT[pdptIndex(userAddress)];
    assert((firstPDPTEntry & 7) == 7);
    QC::u64* userPD = phys_to_virt<QC::u64>(firstPDPTEntry & 0x000FFFFFFFFFF000ull);
    const QC::u64 firstPDEntry = userPD[pdIndex(userAddress)];
    assert((firstPDEntry & 7) == 7);
    QC::u64* userPT = phys_to_virt<QC::u64>(firstPDEntry & 0x000FFFFFFFFFF000ull);

    const QC::PhysAddr nextFrame = pmm.allocatePage();
    assert(nextFrame != 0);
    assert(vmm.mapInAddressSpace(firstSpace, userAddress + PAGE_SIZE, nextFrame, userDataFlags) ==
           QC::Status::Success);
    const QC::u8 bytes[] = {1, 2, 3, 4};
    QC::u8 copied[sizeof(bytes)]{};
    const QC::VirtAddr crossing = userAddress + PAGE_SIZE - 2;
    assert(vmm.copyToUser(firstSpace, crossing, bytes, sizeof(bytes)) == QC::Status::Success);
    assert(phys_to_virt<QC::u8>(userFrame)[PAGE_SIZE - 2] == 1);
    assert(phys_to_virt<QC::u8>(nextFrame)[1] == 4);
    assert(vmm.copyFromUser(firstSpace, copied, crossing, sizeof(copied)) == QC::Status::Success);
    assert(std::memcmp(copied, bytes, sizeof(bytes)) == 0);

    QC::u64* path[] = {
        &firstRoot[pml4Index(userAddress)], &userPDPT[pdptIndex(userAddress)],
        &userPD[pdIndex(userAddress)], &userPT[ptIndex(userAddress)]
    };
    for (QC::u64* entry : path)
    {
        const QC::u64 saved = *entry;
        *entry = saved & ~1ull;
        assert(vmm.copyFromUser(firstSpace, copied, userAddress, 1) == QC::Status::InvalidParam);
        assert(!vmm.queryUserPageInAddressSpace(firstSpace, userAddress, unchanged));
        *entry = saved & ~4ull;
        assert(vmm.copyFromUser(firstSpace, copied, userAddress, 1) == QC::Status::InvalidParam);
        assert(!vmm.queryUserPageInAddressSpace(firstSpace, userAddress, unchanged));
        *entry = saved & ~0x000FFFFFFFFFF000ull;
        assert(!vmm.queryUserPageInAddressSpace(firstSpace, userAddress, unchanged));
        *entry = saved & ~2ull;
        assert(vmm.copyFromUser(firstSpace, copied, userAddress, 1) == QC::Status::Success);
        assert(vmm.copyToUser(firstSpace, userAddress, bytes, 1) == QC::Status::InvalidParam);
        assert(vmm.queryUserPageInAddressSpace(firstSpace, userAddress, userInfo));
        assert(userInfo.physical == userFrame && !userInfo.writable && !userInfo.executable);
        *entry = saved;
    }
    assert(unchanged.physical == 0x123000 && unchanged.writable && unchanged.executable);
    for (QC::usize i = 0; i < 3; ++i)
    {
        const QC::u64 saved = *path[i];
        *path[i] = saved | 0x80;
        assert(vmm.copyFromUser(firstSpace, copied, userAddress, 1) == QC::Status::InvalidParam);
        assert(!vmm.queryUserPageInAddressSpace(firstSpace, userAddress, userInfo));
        *path[i] = saved;
    }

    assert(vmm.unmapInAddressSpace(firstSpace, userAddress + PAGE_SIZE) == QC::Status::Success);
    std::memset(copied, 0xCC, sizeof(copied));
    assert(vmm.copyFromUser(firstSpace, copied, crossing, sizeof(copied)) ==
           QC::Status::InvalidParam);
    for (QC::u8 byte : copied)
        assert(byte == 0xCC);
    assert(vmm.copyToUser(firstSpace, crossing, "xxxx", sizeof(bytes)) == QC::Status::InvalidParam);
    assert(phys_to_virt<QC::u8>(userFrame)[PAGE_SIZE - 2] == 1);
    assert(phys_to_virt<QC::u8>(userFrame)[PAGE_SIZE - 1] == 2);
    assert(vmm.mapInAddressSpace(firstSpace, userAddress + PAGE_SIZE, nextFrame,
                                 PageFlags::Present | PageFlags::User) == QC::Status::Success);
    assert(vmm.copyFromUser(firstSpace, copied, crossing, sizeof(copied)) == QC::Status::Success);
    assert(vmm.copyToUser(firstSpace, crossing, "xxxx", sizeof(bytes)) == QC::Status::InvalidParam);
    assert(phys_to_virt<QC::u8>(userFrame)[PAGE_SIZE - 2] == 1);
    assert(vmm.copyFromUser(firstSpace, nullptr, userAddress, 1) == QC::Status::InvalidParam);
    assert(vmm.copyToUser(firstSpace, userAddress, nullptr, 1) == QC::Status::InvalidParam);
    assert(vmm.copyFromUser(firstSpace, copied, 0, 1) == QC::Status::InvalidParam);
    assert(vmm.copyFromUser(secondSpace, copied, userAddress, 1) == QC::Status::InvalidParam);
    assert(vmm.copyFromUser(firstSpace, copied, 0x00007FFFFFFFFFFFull, 2) ==
           QC::Status::InvalidParam);
    assert(vmm.copyFromUser(firstSpace, copied, 0xFFFF800000000000ull, 1) ==
           QC::Status::InvalidParam);
    assert(vmm.copyFromUser(firstSpace, copied, userAddress, ~QC::usize{0}) ==
           QC::Status::InvalidParam);
    assert(vmm.copyFromUser(firstSpace, nullptr, 0, 0) == QC::Status::Success);
    assert(vmm.copyToUser(firstSpace, 0, nullptr, 0) == QC::Status::Success);
    assert(vmm.copyFromUser(0, nullptr, 0, 0) == QC::Status::InvalidParam);
    assert(vmm.unmapInAddressSpace(firstSpace, userAddress + PAGE_SIZE) == QC::Status::Success);
    pmm.freePage(nextFrame);
    constexpr QC::VirtAddr lastPage = 0x00007FFFFFFFF000ull;
    const QC::PhysAddr lastFrame = pmm.allocatePage();
    assert(lastFrame != 0);
    assert(vmm.mapInAddressSpace(firstSpace, lastPage, lastFrame, userDataFlags) ==
           QC::Status::Success);
    assert(vmm.copyToUser(firstSpace, lastPage + PAGE_SIZE - 1, bytes, 1) == QC::Status::Success);
    assert(vmm.copyFromUser(firstSpace, copied, lastPage + PAGE_SIZE - 1, 1) == QC::Status::Success);
    assert(copied[0] == bytes[0]);
    assert(vmm.copyToUser(firstSpace, lastPage + PAGE_SIZE - 1, bytes, 2) ==
           QC::Status::InvalidParam);
    assert(vmm.unmapInAddressSpace(firstSpace, lastPage) == QC::Status::Success);
    pmm.freePage(lastFrame);

    assert(vmm.mapInAddressSpace(firstSpace, userAddress, userFrame,
                                 PageFlags::Present | PageFlags::User |
                                     PageFlags::Writable | PageFlags::NoExecute) ==
           QC::Status::Busy);
    assert(vmm.mapInAddressSpace(firstSpace, 0xFFFF800000000000ull, userFrame,
                                 userDataFlags) == QC::Status::InvalidParam);
    assert(vmm.mapInAddressSpace(firstSpace, 0, userFrame, userDataFlags) ==
           QC::Status::InvalidParam);
    assert(vmm.mapInAddressSpace(firstSpace, 0x500000, userFrame,
                                 PageFlags::Present | PageFlags::User |
                                     PageFlags::Writable) == QC::Status::InvalidParam);
    assert(vmm.mapInAddressSpace(firstSpace, 0x500000, 0, userDataFlags) ==
           QC::Status::InvalidParam);
    assert(vmm.mapRangeInAddressSpace(firstSpace, 0x00007FFFFFFFF000ull,
                                      userFrame, 2 * PAGE_SIZE, userDataFlags) ==
           QC::Status::InvalidParam);
    assert(!vmm.isMappedInAddressSpace(firstSpace, 0x00007FFFFFFFF000ull));

    const QC::PhysAddr codeFrame = pmm.allocatePage();
    assert(codeFrame != 0);
    const PageFlags userCodeFlags = PageFlags::Present | PageFlags::User;
    assert(vmm.mapInAddressSpace(firstSpace, 0x500000, codeFrame, userCodeFlags) ==
           QC::Status::Success);
    assert(vmm.getFlagsInAddressSpace(firstSpace, 0x500000) == userCodeFlags);
    constexpr QC::VirtAddr codeAddress = 0x500000;
    assert(vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));
    assert(vmm.queryUserPageInAddressSpace(firstSpace, codeAddress, userInfo));
    assert(userInfo.physical == codeFrame && !userInfo.writable && userInfo.executable);
    assert(vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress + PAGE_SIZE - 1));
    assert(!vmm.isUserExecutableInAddressSpace(firstSpace, userAddress));
    assert(!vmm.isUserExecutableInAddressSpace(secondSpace, codeAddress));
    assert(!vmm.isUserExecutableInAddressSpace(0, codeAddress));
    assert(!vmm.isUserExecutableInAddressSpace(firstSpace, 0));
    assert(!vmm.isUserExecutableInAddressSpace(firstSpace, 0xFFFF800000000000ull));
    QC::u64* codePath[] = {
        &firstRoot[pml4Index(codeAddress)], &userPDPT[pdptIndex(codeAddress)],
        &userPD[pdIndex(codeAddress)], &userPT[ptIndex(codeAddress)]
    };
    for (QC::u64* entry : codePath)
    {
        const QC::u64 saved = *entry;
        *entry = saved | (1ull << 63);
        assert(!vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));
        assert(vmm.queryUserPageInAddressSpace(firstSpace, codeAddress, userInfo));
        assert(!userInfo.executable);
        *entry = saved & ~4ull;
        assert(!vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));
        *entry = saved & ~1ull;
        assert(!vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));
        *entry = saved;
    }
    for (QC::usize i = 0; i < 3; ++i)
    {
        const QC::u64 saved = *codePath[i];
        *codePath[i] = saved | 0x80;
        assert(!vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));
        *codePath[i] = saved;
    }
    assert(vmm.unmapInAddressSpace(firstSpace, 0x500000) == QC::Status::Success);
    assert(!vmm.isUserExecutableInAddressSpace(firstSpace, codeAddress));

    const QC::PhysAddr rangeFrames = pmm.allocatePages(2);
    const QC::PhysAddr occupiedFrame = pmm.allocatePage();
    assert(rangeFrames != 0 && occupiedFrame != 0);
    constexpr QC::VirtAddr rangeAddress = 0x800000;
    assert(vmm.mapInAddressSpace(secondSpace, rangeAddress + PAGE_SIZE,
                                 occupiedFrame, userDataFlags) == QC::Status::Success);
    assert(vmm.mapRangeInAddressSpace(secondSpace, rangeAddress, rangeFrames,
                                      2 * PAGE_SIZE, userDataFlags) == QC::Status::Busy);
    assert(!vmm.isMappedInAddressSpace(secondSpace, rangeAddress));
    assert(vmm.translateInAddressSpace(secondSpace, rangeAddress + PAGE_SIZE) ==
           occupiedFrame);
    assert(vmm.unmapInAddressSpace(secondSpace, rangeAddress + PAGE_SIZE) ==
           QC::Status::Success);
    const QC::usize beforeRangeFramesFree = pmm.freePages();
    pmm.freePages(rangeFrames, 2);
    assert(pmm.freePages() == beforeRangeFramesFree + 2);
    pmm.freePage(occupiedFrame);

    assert(vmm.unmapInAddressSpace(firstSpace, userAddress) == QC::Status::Success);
    assert(!vmm.isMappedInAddressSpace(firstSpace, userAddress));
    assert(vmm.destroyAddressSpace(firstSpace) == QC::Status::Success);
    assert(vmm.destroyAddressSpace(secondSpace) == QC::Status::Success);

    const QC::usize beforeFrameFree = pmm.freePages();
    pmm.freePage(userFrame);
    pmm.freePage(codeFrame);
    assert(pmm.freePages() == beforeFrameFree + 2);

    const QC::usize baseline = pmm.freePages();
    const QC::PhysAddr ownedSpace = vmm.createAddressSpace();
    assert(ownedSpace != 0);
    const QC::VirtAddr addresses[] = {0x400000, 0x402000, 0x8000000000ull};
    QC::PhysAddr ownedFrames[3]{};
    for (QC::usize i = 0; i < 3; ++i)
    {
        ownedFrames[i] = pmm.allocatePage();
        assert(ownedFrames[i] != 0);
        phys_to_virt<QC::u8>(ownedFrames[i])[0] = static_cast<QC::u8>(i + 1);
        assert(vmm.mapInAddressSpace(ownedSpace, addresses[i], ownedFrames[i], userDataFlags) ==
               QC::Status::Success);
        assert(vmm.translateInAddressSpace(ownedSpace, addresses[i]) == ownedFrames[i]);
    }
    assert(vmm.destroyAddressSpace(ownedSpace) == QC::Status::Success);
    assert(pmm.freePages() == baseline - 3);

    std::vector<QC::PhysAddr> availableFrames;
    while (pmm.freePages() > 0)
    {
        const QC::PhysAddr page = pmm.allocatePage();
        assert(page != 0);
        for (QC::PhysAddr owned : ownedFrames)
            assert(page != owned);
        availableFrames.push_back(page);
    }
    for (QC::usize i = 0; i < 3; ++i)
        assert(phys_to_virt<QC::u8>(ownedFrames[i])[0] == i + 1);
    for (QC::PhysAddr page : availableFrames)
        pmm.freePage(page);
    for (QC::PhysAddr owned : ownedFrames)
    {
        const QC::usize beforeFree = pmm.freePages();
        pmm.freePage(owned);
        assert(pmm.freePages() == beforeFree + 1);
    }
    assert(pmm.freePages() == baseline);

    pmm.freePage(kernelPDPT);
    pmm.freePage(kernelPML4);

    std::cout << "VMM address-space tests passed" << std::endl;
    return 0;
}
