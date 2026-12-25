// QKMemory Physical Memory Manager - Implementation
// Namespace: QK::Memory

#include "QKMemPMM.h"
#include "QCLogger.h"
#include "QCString.h"

namespace QK::Memory
{
    namespace
    {
        constexpr QC::PhysAddr kMinimumAllocatableAddress = 0x100000;
    }

    PMM &PMM::instance()
    {
        static PMM instance;
        return instance;
    }

    PMM::PMM()
        : m_bitmap(nullptr), m_bitmapSize(0), m_totalMemory(0), m_freeMemory(0),
          m_totalPages(0), m_freePages(0), m_usableRegions{}, m_usableRegionCount(0)
    {
    }

    PMM::~PMM()
    {
    }

    QC::usize PMM::bitmapBytesRequired(const MemoryRegion *regions, QC::usize count)
    {
        if (!regions || count == 0 || count > MaxMemoryRegions)
            return 0;

        QC::PhysAddr highestAddr = 0;
        for (QC::usize i = 0; i < count; ++i)
        {
            if (regions[i].type != MemoryRegion::Type::Available)
                continue;
            if (regions[i].size > static_cast<QC::usize>(~QC::PhysAddr{0} - regions[i].base))
                return 0;
            const QC::PhysAddr end = regions[i].base + regions[i].size;
            if (end > highestAddr)
                highestAddr = end;
        }

        const QC::u64 totalPages = highestAddr / PAGE_SIZE + (highestAddr % PAGE_SIZE != 0);
        if (totalPages == 0 || totalPages > static_cast<QC::u64>(~QC::usize{0}) - 7)
            return 0;
        return static_cast<QC::usize>((totalPages + 7) / 8);
    }

    QC::Status PMM::initialize(const MemoryRegion *regions, QC::usize count,
                               void *bitmapStorage, QC::usize bitmapStorageSize)
    {
        if (m_bitmap)
            return QC::Status::Busy;
        if (!regions || count == 0 || count > MaxMemoryRegions || !bitmapStorage)
            return QC::Status::InvalidParam;

        const QC::usize requiredBytes = bitmapBytesRequired(regions, count);
        if (requiredBytes == 0 || bitmapStorageSize < requiredBytes)
            return QC::Status::InvalidParam;

        QC::PhysAddr highestAddr = 0;
        for (QC::usize i = 0; i < count; ++i)
        {
            if (regions[i].type != MemoryRegion::Type::Available)
                continue;
            const QC::PhysAddr end = regions[i].base + regions[i].size;
            if (end > highestAddr)
                highestAddr = end;
        }

        m_totalPages = highestAddr / PAGE_SIZE + (highestAddr % PAGE_SIZE != 0);
        m_bitmapSize = requiredBytes;
        m_bitmap = static_cast<QC::u8 *>(bitmapStorage);
        QC::String::memset(m_bitmap, 0xFF, m_bitmapSize);

        QC::usize sourceRegionCount = 0;
        for (QC::usize i = 0; i < count; ++i)
        {
            if (regions[i].type != MemoryRegion::Type::Available || regions[i].size == 0)
                continue;

            const QC::PhysAddr rawEnd = regions[i].base + regions[i].size;
            QC::PhysAddr begin = regions[i].base;
            if (begin < kMinimumAllocatableAddress)
                begin = kMinimumAllocatableAddress;
            const QC::PhysAddr firstPage =
                begin / PAGE_SIZE + (begin % PAGE_SIZE != 0);
            const QC::PhysAddr endPage = rawEnd / PAGE_SIZE;
            if (firstPage >= endPage)
                continue;

            const QC::PhysAddr alignedBegin = firstPage * PAGE_SIZE;
            const QC::usize firstPageIndex = static_cast<QC::usize>(firstPage);
            const QC::usize endPageIndex = static_cast<QC::usize>(endPage);
            m_usableRegions[sourceRegionCount] = {
                alignedBegin, static_cast<QC::usize>((endPage - firstPage) * PAGE_SIZE),
                MemoryRegion::Type::Available
            };
            ++sourceRegionCount;

            for (QC::usize page = firstPageIndex; page < endPageIndex; ++page)
            {
                const QC::usize byteIndex = page / 8;
                const QC::u8 mask = static_cast<QC::u8>(1u << (page % 8));
                if (m_bitmap[byteIndex] & mask)
                {
                    m_bitmap[byteIndex] &= static_cast<QC::u8>(~mask);
                    ++m_freePages;
                }
            }
        }

        if (m_freePages == 0)
        {
            m_bitmap = nullptr;
            m_bitmapSize = 0;
            m_totalPages = 0;
            return QC::Status::NotFound;
        }

        m_usableRegionCount = sourceRegionCount;
        m_totalMemory = m_freePages * PAGE_SIZE;
        m_freeMemory = m_totalMemory;

        QC_LOG_INFO("QKMemPMM", "Initialized: usable=%lu MB, free=%lu pages, bitmap=%lu bytes",
                    m_totalMemory / (1024 * 1024), m_freePages, m_bitmapSize);
        return QC::Status::Success;
    }

    bool PMM::isAllocatablePage(QC::usize page) const
    {
        const QC::PhysAddr address = static_cast<QC::PhysAddr>(page) * PAGE_SIZE;
        for (QC::usize i = 0; i < m_usableRegionCount; ++i)
        {
            const QC::PhysAddr begin = m_usableRegions[i].base;
            const QC::PhysAddr end = begin + m_usableRegions[i].size;
            if (address >= begin && address < end)
                return true;
        }
        return false;
    }

    QC::PhysAddr PMM::allocatePage()
    {
        if (!m_bitmap)
            return 0;

        for (QC::usize i = 0; i < m_bitmapSize; ++i)
        {
            if (m_bitmap[i] != 0xFF)
            {
                for (QC::u8 bit = 0; bit < 8; ++bit)
                {
                    if ((m_bitmap[i] & (1 << bit)) == 0)
                    {
                        m_bitmap[i] |= (1 << bit);
                        --m_freePages;
                        m_freeMemory = m_freePages * PAGE_SIZE;
                        return (i * 8 + bit) * PAGE_SIZE;
                    }
                }
            }
        }

        QC_LOG_ERROR("QKMemPMM", "Out of physical memory!");
        return 0;
    }

    void PMM::freePage(QC::PhysAddr addr)
    {
        if (!m_bitmap || (addr & (PAGE_SIZE - 1)) != 0)
            return;

        QC::usize page = addr / PAGE_SIZE;
        QC::usize byteIndex = page / 8;
        const QC::u8 mask = static_cast<QC::u8>(1u << (page % 8));

        if (page < m_totalPages && byteIndex < m_bitmapSize &&
            isAllocatablePage(page) && (m_bitmap[byteIndex] & mask))
        {
            m_bitmap[byteIndex] &= static_cast<QC::u8>(~mask);
            ++m_freePages;
            m_freeMemory = m_freePages * PAGE_SIZE;
        }
    }

    QC::PhysAddr PMM::allocatePages(QC::usize count)
    {
        if (!m_bitmap || count == 0 || count > m_freePages)
            return 0;
        if (count == 1)
            return allocatePage();

        // Find contiguous free pages
        QC::usize consecutive = 0;
        QC::usize startPage = 0;

        for (QC::usize page = 0; page < m_totalPages; ++page)
        {
            QC::usize byteIndex = page / 8;
            QC::u8 bitIndex = page % 8;

            if ((m_bitmap[byteIndex] & (1 << bitIndex)) == 0)
            {
                if (consecutive == 0)
                {
                    startPage = page;
                }
                ++consecutive;
                if (consecutive >= count)
                {
                    // Found enough pages, mark them as used
                    for (QC::usize i = 0; i < count; ++i)
                    {
                        QC::usize p = startPage + i;
                        m_bitmap[p / 8] |= (1 << (p % 8));
                    }
                    m_freePages -= count;
                    m_freeMemory = m_freePages * PAGE_SIZE;
                    return startPage * PAGE_SIZE;
                }
            }
            else
            {
                consecutive = 0;
            }
        }

        QC_LOG_ERROR("QKMemPMM", "Failed to allocate %lu contiguous pages", count);
        return 0;
    }

    void PMM::freePages(QC::PhysAddr addr, QC::usize count)
    {
        if (count > (static_cast<QC::usize>(~QC::PhysAddr{0}) - addr) / PAGE_SIZE)
            return;
        for (QC::usize i = 0; i < count; ++i)
        {
            freePage(addr + i * PAGE_SIZE);
        }
    }

} // namespace QK::Memory
