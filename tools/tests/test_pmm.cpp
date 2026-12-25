#include <cassert>
#include <iostream>

#include "QKMemPMM.h"
#include "QCLogger.h"

namespace QC
{
    Logger::Logger() = default;
    Logger& Logger::instance()
    {
        static Logger logger;
        return logger;
    }
    void Logger::info(const char*, const char*, ...) {}
    void Logger::error(const char*, const char*, ...) {}
}

int main()
{
    using namespace QK::Memory;
    constexpr QC::PhysAddr oneMiB = 0x100000;
    const MemoryRegion regions[] = {
        {1, oneMiB + 4 * PAGE_SIZE - 1, MemoryRegion::Type::Available},
        {oneMiB + 4 * PAGE_SIZE, 4 * PAGE_SIZE, MemoryRegion::Type::Reserved},
        {oneMiB + 8 * PAGE_SIZE, 4 * PAGE_SIZE, MemoryRegion::Type::Available},
    };
    const QC::usize bitmapBytes = PMM::bitmapBytesRequired(regions, 3);
    assert(bitmapBytes == 34);
    assert(PMM::bitmapBytesRequired(regions, PMM::MaxMemoryRegions + 1) == 0);

    MemoryRegion overflow[] = {
        {~QC::PhysAddr{0} - PAGE_SIZE, 2 * PAGE_SIZE, MemoryRegion::Type::Available}
    };
    assert(PMM::bitmapBytesRequired(overflow, 1) == 0);

    QC::u8 bitmap[64] = {};
    PMM& pmm = PMM::instance();
    assert(pmm.initialize(regions, 3, bitmap, bitmapBytes - 1) == QC::Status::InvalidParam);
    assert(!pmm.isInitialized());
    const MemoryRegion lowMemoryOnly[] = {
        {0, oneMiB, MemoryRegion::Type::Available}
    };
    const QC::usize lowBitmapBytes = PMM::bitmapBytesRequired(lowMemoryOnly, 1);
    assert(pmm.initialize(lowMemoryOnly, 1, bitmap, lowBitmapBytes) == QC::Status::NotFound);
    assert(!pmm.isInitialized());
    assert(pmm.initialize(regions, 3, bitmap, bitmapBytes) == QC::Status::Success);
    assert(pmm.isInitialized());
    assert(pmm.freePages() == 8);
    assert(pmm.freeMemory() == 8 * PAGE_SIZE);

    assert(pmm.allocatePages(5) == 0);
    const QC::PhysAddr firstRun = pmm.allocatePages(4);
    const QC::PhysAddr secondRun = pmm.allocatePages(4);
    assert(firstRun == oneMiB);
    assert(secondRun == oneMiB + 8 * PAGE_SIZE);
    assert(pmm.allocatePage() == 0);
    assert(pmm.freePages() == 0);

    pmm.freePage(0);
    pmm.freePage(firstRun + 1);
    pmm.freePage(oneMiB + 4 * PAGE_SIZE);
    assert(pmm.freePages() == 0);

    pmm.freePage(firstRun);
    assert(pmm.freePages() == 1);
    pmm.freePage(firstRun);
    assert(pmm.freePages() == 1);
    assert(pmm.allocatePage() == firstRun);
    assert(pmm.freePages() == 0);

    pmm.freePages(secondRun, 4);
    assert(pmm.freePages() == 4);
    pmm.freePages(firstRun, 4);
    assert(pmm.freePages() == 8);
    assert(pmm.freeMemory() == 8 * PAGE_SIZE);

    std::cout << "PMM allocation tests passed" << std::endl;
    return 0;
}
