// QKMemory Virtual Memory Manager - Implementation
// Namespace: QK::Memory

#include "QKMemVMM.h"
#include "QKMemPMM.h"
#include "QKMemPaging.h"
#include "QKMemTranslator.h"
#include "QCLogger.h"
#include "QCString.h"

namespace QK::Memory
{
    namespace
    {
        constexpr QC::u64 kPresent = 1ull << 0;
        constexpr QC::u64 kWritable = 1ull << 1;
        constexpr QC::u64 kUser = 1ull << 2;
        constexpr QC::u64 kLarge = 1ull << 7;
        constexpr QC::u64 kNoExecute = 1ull << 63;
        constexpr QC::u64 kPhysicalAddressMask = 0x000FFFFFFFFFF000ull;
        constexpr QC::u64 kOneGiBAddressMask = 0x000FFFFFC0000000ull;
        constexpr QC::u64 kTwoMiBAddressMask = 0x000FFFFFFFE00000ull;
        constexpr QC::u64 kUserAddressLimit = 0x0000800000000000ull;
        constexpr QC::u64 kAllowedPageFlags =
            static_cast<QC::u64>(PageFlags::Present) |
            static_cast<QC::u64>(PageFlags::Writable) |
            static_cast<QC::u64>(PageFlags::User) |
            static_cast<QC::u64>(PageFlags::WriteThrough) |
            static_cast<QC::u64>(PageFlags::NoCache) |
            static_cast<QC::u64>(PageFlags::Global) |
            static_cast<QC::u64>(PageFlags::NoExecute);

        bool isCanonical(QC::VirtAddr address)
        {
            const QC::u64 upper = address >> 48;
            const bool sign = ((address >> 47) & 1) != 0;
            return sign ? upper == 0xFFFF : upper == 0;
        }

        bool pageCountForSize(QC::usize size, QC::usize& outPages)
        {
            if (size == 0 || size > static_cast<QC::usize>(~QC::usize{0}) - (PAGE_SIZE - 1))
                return false;
            outPages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
            return outPages != 0;
        }

        bool rangeFits(QC::u64 base, QC::usize pages)
        {
            return pages != 0 &&
                   static_cast<QC::u64>(pages - 1) <=
                       (~QC::u64{0} - base) / PAGE_SIZE;
        }

        bool canonicalRange(QC::VirtAddr base, QC::usize pages)
        {
            if (!rangeFits(base, pages))
                return false;
            const QC::VirtAddr last = base + (pages - 1) * PAGE_SIZE;
            return isCanonical(base) && isCanonical(last) &&
                   ((base >> 47) & 1) == ((last >> 47) & 1);
        }

        void releaseUserTable(QC::PhysAddr tablePhysical, QC::u32 level)
        {
            QC::u64* table = phys_to_virt<QC::u64>(tablePhysical);
            if (level > 1)
            {
                for (QC::usize index = 0; index < 512; ++index)
                {
                    const QC::u64 entry = table[index];
                    if ((entry & kPresent) != 0 && (entry & kLarge) == 0)
                        releaseUserTable(entry & kPhysicalAddressMask, level - 1);
                }
            }
            PMM::instance().freePage(tablePhysical);
        }
    }

    VMM& VMM::instance()
    {
        static VMM s_instance;
        return s_instance;
    }

    VMM::VMM()
        : m_kernelPML4(0), m_nextVirtualAddress(0xFFFF900000000000ULL),
          m_initialized(false)
    {
    }

    VMM::~VMM()
    {
    }

    QC::Status VMM::initialize(QC::PhysAddr kernelPML4)
    {
        if (!PMM::instance().isInitialized() || kernelPML4 == 0 ||
            (kernelPML4 & (PAGE_SIZE - 1)) != 0 ||
            (kernelPML4 & ~kPhysicalAddressMask) != 0)
            return QC::Status::InvalidParam;
        if (m_initialized)
            return m_kernelPML4 == kernelPML4 ? QC::Status::Success : QC::Status::Busy;

        m_kernelPML4 = kernelPML4;
        m_initialized = true;
        QC_LOG_INFO("QKMemVMM", "Using active kernel PML4 at 0x%lx", m_kernelPML4);
        return QC::Status::Success;
    }

    QC::PhysAddr VMM::createAddressSpace()
    {
        if (!m_initialized)
            return 0;

        const QC::PhysAddr pml4Physical = PMM::instance().allocatePage();
        if (pml4Physical == 0)
            return 0;

        QC::u64* kernelTable = phys_to_virt<QC::u64>(m_kernelPML4);
        QC::u64* newTable = phys_to_virt<QC::u64>(pml4Physical);
        QC::String::memset(newTable, 0, PAGE_SIZE);
        for (QC::usize index = 256; index < 512; ++index)
            newTable[index] = kernelTable[index] & ~kUser;

        return pml4Physical;
    }

    QC::Status VMM::destroyAddressSpace(QC::PhysAddr pml4)
    {
        if (!m_initialized || pml4 == 0 || (pml4 & (PAGE_SIZE - 1)) != 0)
            return QC::Status::InvalidParam;
        if (pml4 == m_kernelPML4)
            return QC::Status::InvalidParam;

        QC::u64* root = phys_to_virt<QC::u64>(pml4);
        for (QC::usize index = 0; index < 256; ++index)
        {
            const QC::u64 entry = root[index];
            if ((entry & kPresent) != 0 && (entry & kLarge) == 0)
                releaseUserTable(entry & kPhysicalAddressMask, 3);
        }
        PMM::instance().freePage(pml4);
        return QC::Status::Success;
    }

    QC::Status VMM::switchAddressSpace(QC::PhysAddr pml4)
    {
        if (!m_initialized || pml4 == 0 || (pml4 & (PAGE_SIZE - 1)) != 0 ||
            (pml4 & ~kPhysicalAddressMask) != 0)
            return QC::Status::InvalidParam;

        asm volatile("mov %0, %%cr3" : : "r"(pml4) : "memory");
        return QC::Status::Success;
    }

    QC::PhysAddr VMM::currentAddressSpace() const
    {
        QC::PhysAddr cr3;
        asm volatile("mov %%cr3, %0" : "=r"(cr3));
        return cr3 & kPhysicalAddressMask;
    }

    QC::Status VMM::map(QC::VirtAddr virt, QC::PhysAddr phys, PageFlags flags)
    {
        const QC::PhysAddr pml4 = currentAddressSpace();
        const QC::Status status = mapInAddressSpace(pml4, virt, phys, flags);
        if (status == QC::Status::Success)
            invalidatePage(virt);
        return status;
    }

    QC::Status VMM::mapRange(QC::VirtAddr virt, QC::PhysAddr phys,
                             QC::usize size, PageFlags flags)
    {
        const QC::PhysAddr pml4 = currentAddressSpace();
        const QC::Status status = mapRangeInAddressSpace(pml4, virt, phys, size, flags);
        if (status == QC::Status::Success)
        {
            QC::usize pages = 0;
            if (pageCountForSize(size, pages))
            {
                for (QC::usize i = 0; i < pages; ++i)
                    invalidatePage(virt + i * PAGE_SIZE);
            }
        }
        return status;
    }

    QC::Status VMM::unmap(QC::VirtAddr virt)
    {
        const QC::PhysAddr pml4 = currentAddressSpace();
        const QC::Status status = unmapInAddressSpace(pml4, virt);
        if (status == QC::Status::Success)
            invalidatePage(virt);
        return status;
    }

    QC::Status VMM::unmapRange(QC::VirtAddr virt, QC::usize size)
    {
        const QC::PhysAddr pml4 = currentAddressSpace();
        QC::usize pages = 0;
        if (!pageCountForSize(size, pages) || (virt & (PAGE_SIZE - 1)) != 0 ||
            !canonicalRange(virt, pages))
            return QC::Status::InvalidParam;

        for (QC::usize i = 0; i < pages; ++i)
        {
            const QC::VirtAddr address = virt + i * PAGE_SIZE;
            const QC::Status status = unmapInAddressSpace(pml4, address);
            if (status != QC::Status::Success)
                return status;
            invalidatePage(address);
        }
        return QC::Status::Success;
    }

    QC::Status VMM::mapInAddressSpace(QC::PhysAddr pml4Physical,
                                      QC::VirtAddr virt, QC::PhysAddr phys,
                                      PageFlags flags)
    {
        if (!m_initialized || pml4Physical == 0 ||
            (pml4Physical & (PAGE_SIZE - 1)) != 0 ||
            (virt & (PAGE_SIZE - 1)) != 0 ||
            (phys & (PAGE_SIZE - 1)) != 0 || phys == 0 ||
            (phys & ~kPhysicalAddressMask) != 0 || !isCanonical(virt))
            return QC::Status::InvalidParam;

        const QC::u64 rawFlags = static_cast<QC::u64>(flags);
        const bool user = (rawFlags & kUser) != 0;
        const bool writable = (rawFlags & kWritable) != 0;
        if ((rawFlags & ~kAllowedPageFlags) != 0 ||
            (rawFlags & kPresent) == 0 ||
            (user && (virt < PAGE_SIZE || virt >= kUserAddressLimit ||
                      pml4Physical == m_kernelPML4 ||
                      (rawFlags & static_cast<QC::u64>(PageFlags::Global)) != 0 ||
                      (writable && (rawFlags & kNoExecute) == 0))))
            return QC::Status::InvalidParam;

        QC::u64* table = phys_to_virt<QC::u64>(pml4Physical);
        QC::Status status = QC::Status::Success;
        table = getOrCreateTable(table, pml4Index(virt), user, writable, status);
        if (!table)
            return status;
        table = getOrCreateTable(table, pdptIndex(virt), user, writable, status);
        if (!table)
            return status;
        table = getOrCreateTable(table, pdIndex(virt), user, writable, status);
        if (!table)
            return status;

        QC::u64& pageEntry = table[ptIndex(virt)];
        if ((pageEntry & kPresent) != 0)
            return QC::Status::Busy;
        pageEntry = phys | rawFlags;
        return QC::Status::Success;
    }

    QC::Status VMM::mapRangeInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                           QC::PhysAddr phys, QC::usize size,
                                           PageFlags flags)
    {
        QC::usize pages = 0;
        if (!pageCountForSize(size, pages) ||
            (virt & (PAGE_SIZE - 1)) != 0 ||
            (phys & (PAGE_SIZE - 1)) != 0 ||
            !canonicalRange(virt, pages) || !rangeFits(phys, pages))
            return QC::Status::InvalidParam;
        const bool user = (static_cast<QC::u64>(flags) & kUser) != 0;
        if (user && (virt < PAGE_SIZE ||
                     virt + (pages - 1) * PAGE_SIZE >= kUserAddressLimit))
            return QC::Status::InvalidParam;

        for (QC::usize i = 0; i < pages; ++i)
        {
            const QC::VirtAddr virtualPage = virt + i * PAGE_SIZE;
            const QC::PhysAddr physicalPage = phys + i * PAGE_SIZE;
            const QC::Status status =
                mapInAddressSpace(pml4, virtualPage, physicalPage, flags);
            if (status != QC::Status::Success)
            {
                for (QC::usize rollback = 0; rollback < i; ++rollback)
                {
                    (void)unmapInAddressSpace(pml4, virt + rollback * PAGE_SIZE);
                }
                return status;
            }
        }
        return QC::Status::Success;
    }

    QC::Status VMM::unmapInAddressSpace(QC::PhysAddr pml4Physical, QC::VirtAddr virt)
    {
        if (!m_initialized || pml4Physical == 0 ||
            (pml4Physical & (PAGE_SIZE - 1)) != 0 ||
            (virt & (PAGE_SIZE - 1)) != 0 || !isCanonical(virt))
            return QC::Status::InvalidParam;

        QC::Status status = QC::Status::Success;
        QC::u64* table = phys_to_virt<QC::u64>(pml4Physical);
        table = getExistingTable(table, pml4Index(virt), status);
        if (!table)
            return status;
        table = getExistingTable(table, pdptIndex(virt), status);
        if (!table)
            return status;
        table = getExistingTable(table, pdIndex(virt), status);
        if (!table)
            return status;

        QC::u64& pageEntry = table[ptIndex(virt)];
        if ((pageEntry & kPresent) == 0)
            return QC::Status::NotFound;
        pageEntry = 0;
        return QC::Status::Success;
    }

    QC::Status VMM::unmapRangeInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                             QC::usize size)
    {
        QC::usize pages = 0;
        if (!pageCountForSize(size, pages) ||
            (virt & (PAGE_SIZE - 1)) != 0 || !canonicalRange(virt, pages))
            return QC::Status::InvalidParam;

        for (QC::usize i = 0; i < pages; ++i)
        {
            const QC::Status status =
                unmapInAddressSpace(pml4, virt + i * PAGE_SIZE);
            if (status != QC::Status::Success)
                return status;
        }
        return QC::Status::Success;
    }

    QC::PhysAddr VMM::translate(QC::VirtAddr virt) const
    {
        return translateInAddressSpace(currentAddressSpace(), virt);
    }

    QC::PhysAddr VMM::translateInAddressSpace(QC::PhysAddr pml4Physical,
                                              QC::VirtAddr virt) const
    {
        if (!m_initialized || pml4Physical == 0 ||
            (pml4Physical & (PAGE_SIZE - 1)) != 0 || !isCanonical(virt))
            return 0;

        QC::u64* pml4 = phys_to_virt<QC::u64>(pml4Physical);
        const QC::u64 pml4Entry = pml4[pml4Index(virt)];
        if ((pml4Entry & kPresent) == 0 || (pml4Entry & kLarge) != 0)
            return 0;

        QC::u64* pdpt = phys_to_virt<QC::u64>(pml4Entry & kPhysicalAddressMask);
        const QC::u64 pdptEntry = pdpt[pdptIndex(virt)];
        if ((pdptEntry & kPresent) == 0)
            return 0;
        if ((pdptEntry & kLarge) != 0)
            return (pdptEntry & kOneGiBAddressMask) | (virt & ((1ull << 30) - 1));

        QC::u64* pd = phys_to_virt<QC::u64>(pdptEntry & kPhysicalAddressMask);
        const QC::u64 pdEntry = pd[pdIndex(virt)];
        if ((pdEntry & kPresent) == 0)
            return 0;
        if ((pdEntry & kLarge) != 0)
            return (pdEntry & kTwoMiBAddressMask) | (virt & ((1ull << 21) - 1));

        QC::u64* pt = phys_to_virt<QC::u64>(pdEntry & kPhysicalAddressMask);
        const QC::u64 pageEntry = pt[ptIndex(virt)];
        if ((pageEntry & kPresent) == 0)
            return 0;
        return (pageEntry & kPhysicalAddressMask) | pageOffset(virt);
    }

    PageFlags VMM::getFlags(QC::VirtAddr virt) const
    {
        return getFlagsInAddressSpace(currentAddressSpace(), virt);
    }

    PageFlags VMM::getFlagsInAddressSpace(QC::PhysAddr pml4Physical,
                                          QC::VirtAddr virt) const
    {
        if (!m_initialized || pml4Physical == 0 ||
            (pml4Physical & (PAGE_SIZE - 1)) != 0 || !isCanonical(virt))
            return PageFlags::None;

        QC::u64* pml4 = phys_to_virt<QC::u64>(pml4Physical);
        const QC::u64 pml4Entry = pml4[pml4Index(virt)];
        if ((pml4Entry & kPresent) == 0 || (pml4Entry & kLarge) != 0)
            return PageFlags::None;
        QC::u64* pdpt = phys_to_virt<QC::u64>(pml4Entry & kPhysicalAddressMask);
        const QC::u64 pdptEntry = pdpt[pdptIndex(virt)];
        if ((pdptEntry & kPresent) == 0)
            return PageFlags::None;
        if ((pdptEntry & kLarge) != 0)
            return static_cast<PageFlags>(pdptEntry & ~kOneGiBAddressMask);
        QC::u64* pd = phys_to_virt<QC::u64>(pdptEntry & kPhysicalAddressMask);
        const QC::u64 pdEntry = pd[pdIndex(virt)];
        if ((pdEntry & kPresent) == 0)
            return PageFlags::None;
        if ((pdEntry & kLarge) != 0)
            return static_cast<PageFlags>(pdEntry & ~kTwoMiBAddressMask);
        QC::u64* pt = phys_to_virt<QC::u64>(pdEntry & kPhysicalAddressMask);
        const QC::u64 pageEntry = pt[ptIndex(virt)];
        if ((pageEntry & kPresent) == 0)
            return PageFlags::None;
        return static_cast<PageFlags>(pageEntry & ~kPhysicalAddressMask);
    }

    bool VMM::isMapped(QC::VirtAddr virt) const
    {
        return isMappedInAddressSpace(currentAddressSpace(), virt);
    }

    bool VMM::isMappedInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const
    {
        return getFlagsInAddressSpace(pml4, virt) != PageFlags::None;
    }

    bool VMM::isUserExecutableInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const
    {
        if (!m_initialized || !pml4 || (pml4 & (PAGE_SIZE - 1)) != 0 ||
            (pml4 & ~kPhysicalAddressMask) != 0 ||
            virt < PAGE_SIZE || virt >= kUserAddressLimit)
            return false;
        return translateUserPage(pml4, virt, UserAccess::Execute) != 0;
    }

    bool VMM::queryUserPageInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                          UserPageInfo& info) const
    {
        if (!m_initialized || !pml4 || (pml4 & (PAGE_SIZE - 1)) != 0 ||
            (pml4 & ~kPhysicalAddressMask) != 0 ||
            virt < PAGE_SIZE || virt >= kUserAddressLimit)
            return false;
        return translateUserPage(pml4, virt, UserAccess::Read, &info) != 0;
    }

    QC::PhysAddr VMM::translateUserPage(QC::PhysAddr pml4, QC::VirtAddr address,
                                       UserAccess access, UserPageInfo* info) const
    {
        const QC::u64 required = kPresent | kUser | (access == UserAccess::Write ? kWritable : 0);
        const QC::usize indices[] = {
            pml4Index(address), pdptIndex(address), pdIndex(address), ptIndex(address)
        };
        QC::u64* table = phys_to_virt<QC::u64>(pml4);
        bool writable = true;
        bool executable = true;
        for (QC::usize level = 0; level < 4; ++level)
        {
            const QC::u64 entry = table[indices[level]];
            if ((entry & required) != required ||
                (access == UserAccess::Execute && (entry & kNoExecute) != 0) ||
                (level < 3 && (entry & kLarge) != 0))
                return 0;
            const QC::PhysAddr physical = entry & kPhysicalAddressMask;
            if (!physical)
                return 0;
            if (info)
            {
                writable = writable && (entry & kWritable) != 0;
                executable = executable && (entry & kNoExecute) == 0;
            }
            if (level == 3)
            {
                if (info)
                    *info = {physical, writable, executable};
                return physical;
            }
            table = phys_to_virt<QC::u64>(physical);
        }
        return 0;
    }

    QC::Status VMM::copyUserMemory(QC::PhysAddr pml4, QC::VirtAddr userAddress,
                                   void* destination, const void* source,
                                   QC::usize size, bool toUser) const
    {
        if (!m_initialized || !pml4 || (pml4 & (PAGE_SIZE - 1)) != 0 ||
            (pml4 & ~kPhysicalAddressMask) != 0)
            return QC::Status::InvalidParam;
        if (!size)
            return QC::Status::Success;
        if ((!toUser && !destination) || (toUser && !source) ||
            userAddress < PAGE_SIZE || userAddress >= kUserAddressLimit ||
            size > kUserAddressLimit - userAddress)
            return QC::Status::InvalidParam;

        QC::usize checked = 0;
        const UserAccess access = toUser ? UserAccess::Write : UserAccess::Read;
        while (checked < size)
        {
            const QC::VirtAddr address = userAddress + checked;
            if (!translateUserPage(pml4, address, access))
                return QC::Status::InvalidParam;
            const QC::usize remaining = size - checked;
            const QC::usize pageRemaining = PAGE_SIZE - pageOffset(address);
            checked += remaining < pageRemaining ? remaining : pageRemaining;
        }

        QC::usize copied = 0;
        while (copied < size)
        {
            const QC::VirtAddr address = userAddress + copied;
            const QC::usize remaining = size - copied;
            const QC::usize pageRemaining = PAGE_SIZE - pageOffset(address);
            const QC::usize count = remaining < pageRemaining ? remaining : pageRemaining;
            auto* user = phys_to_virt<QC::u8>(translateUserPage(pml4, address, access)) +
                         pageOffset(address);
            if (toUser)
                QC::String::memcpy(user, static_cast<const QC::u8*>(source) + copied, count);
            else
                QC::String::memcpy(static_cast<QC::u8*>(destination) + copied, user, count);
            copied += count;
        }
        return QC::Status::Success;
    }

    QC::Status VMM::copyFromUser(QC::PhysAddr pml4, void* destination,
                                 QC::VirtAddr source, QC::usize size) const
    {
        return copyUserMemory(pml4, source, destination, nullptr, size, false);
    }

    QC::Status VMM::copyToUser(QC::PhysAddr pml4, QC::VirtAddr destination,
                               const void* source, QC::usize size) const
    {
        return copyUserMemory(pml4, destination, nullptr, source, size, true);
    }

    QC::VirtAddr VMM::allocate(QC::usize size, PageFlags flags)
    {
        QC::usize pages = 0;
        if (!pageCountForSize(size, pages) ||
            !canonicalRange(m_nextVirtualAddress, pages))
            return 0;

        const QC::VirtAddr address = m_nextVirtualAddress;
        const QC::PhysAddr pml4 = currentAddressSpace();
        QC::usize allocatedPages = 0;
        for (; allocatedPages < pages; ++allocatedPages)
        {
            const QC::PhysAddr physical = PMM::instance().allocatePage();
            if (physical == 0)
                break;

            const QC::VirtAddr virtualPage = address + allocatedPages * PAGE_SIZE;
            const QC::Status status = mapInAddressSpace(pml4, virtualPage, physical, flags);
            if (status != QC::Status::Success)
            {
                PMM::instance().freePage(physical);
                break;
            }
        }

        if (allocatedPages != pages)
        {
            for (QC::usize i = 0; i < allocatedPages; ++i)
            {
                const QC::VirtAddr virtualPage = address + i * PAGE_SIZE;
                const QC::PhysAddr physical = translateInAddressSpace(pml4, virtualPage);
                (void)unmapInAddressSpace(pml4, virtualPage);
                PMM::instance().freePage(physical);
            }
            return 0;
        }

        for (QC::usize i = 0; i < pages; ++i)
            invalidatePage(address + i * PAGE_SIZE);
        m_nextVirtualAddress += pages * PAGE_SIZE;
        return address;
    }

    void VMM::free(QC::VirtAddr addr, QC::usize size)
    {
        QC::usize pages = 0;
        if (!pageCountForSize(size, pages) ||
            (addr & (PAGE_SIZE - 1)) != 0 || !canonicalRange(addr, pages))
            return;

        const QC::PhysAddr pml4 = currentAddressSpace();
        for (QC::usize i = 0; i < pages; ++i)
        {
            const QC::VirtAddr virtualPage = addr + i * PAGE_SIZE;
            const QC::PhysAddr physical = translateInAddressSpace(pml4, virtualPage);
            if (physical != 0 && unmapInAddressSpace(pml4, virtualPage) == QC::Status::Success)
            {
                invalidatePage(virtualPage);
                PMM::instance().freePage(physical & kPhysicalAddressMask);
            }
        }
    }

    QC::u64* VMM::getOrCreateTable(QC::u64* parent, QC::usize index,
                                    bool user, bool writable, QC::Status& status)
    {
        QC::u64 entry = parent[index];
        if ((entry & kPresent) != 0)
        {
            if ((entry & kLarge) != 0)
            {
                status = QC::Status::NotSupported;
                return nullptr;
            }
            if (user)
                entry |= kUser;
            if (writable)
                entry |= kWritable;
            parent[index] = entry;
            status = QC::Status::Success;
            return phys_to_virt<QC::u64>(entry & kPhysicalAddressMask);
        }

        const QC::PhysAddr newTablePhysical = PMM::instance().allocatePage();
        if (newTablePhysical == 0)
        {
            status = QC::Status::OutOfMemory;
            return nullptr;
        }

        QC::u64* newTable = phys_to_virt<QC::u64>(newTablePhysical);
        QC::String::memset(newTable, 0, PAGE_SIZE);
        parent[index] = newTablePhysical | kPresent | kWritable |
                        (user ? kUser : 0);
        status = QC::Status::Success;
        return newTable;
    }

    QC::u64* VMM::getExistingTable(QC::u64* parent, QC::usize index,
                                    QC::Status& status) const
    {
        const QC::u64 entry = parent[index];
        if ((entry & kPresent) == 0)
        {
            status = QC::Status::NotFound;
            return nullptr;
        }
        if ((entry & kLarge) != 0)
        {
            status = QC::Status::NotSupported;
            return nullptr;
        }
        status = QC::Status::Success;
        return phys_to_virt<QC::u64>(entry & kPhysicalAddressMask);
    }

    void VMM::invalidatePage(QC::VirtAddr addr)
    {
        asm volatile("invlpg (%0)" : : "r"(addr) : "memory");
    }

} // namespace QK::Memory
