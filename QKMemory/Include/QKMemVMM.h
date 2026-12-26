#pragma once

// QKMemory Virtual Memory Manager
// Namespace: QK::Memory

#include "QCTypes.h"

namespace QK::Memory
{

    // Memory protection flags
    enum class PageFlags : QC::u64
    {
        None = 0,
        Present = 1 << 0,
        Writable = 1 << 1,
        User = 1 << 2,
        WriteThrough = 1 << 3,
        NoCache = 1 << 4,
        Accessed = 1 << 5,
        Dirty = 1 << 6,
        Large = 1 << 7,
        Global = 1 << 8,
        NoExecute = 1ULL << 63
    };

    inline PageFlags operator|(PageFlags a, PageFlags b)
    {
        return static_cast<PageFlags>(static_cast<QC::u64>(a) | static_cast<QC::u64>(b));
    }

    inline PageFlags operator&(PageFlags a, PageFlags b)
    {
        return static_cast<PageFlags>(static_cast<QC::u64>(a) & static_cast<QC::u64>(b));
    }

    struct VirtualMemoryRegion
    {
        QC::VirtAddr base;
        QC::usize size;
        PageFlags flags;
    };

    struct UserPageInfo
    {
        QC::PhysAddr physical = 0;
        bool writable = false;
        bool executable = false;
    };

    class VMM
    {
    public:
        static VMM &instance();

        QC::Status initialize(QC::PhysAddr kernelPML4);

        // Page table management
        QC::PhysAddr createAddressSpace();
        // Requires an inactive root; mapped leaf frames remain caller-owned.
        QC::Status destroyAddressSpace(QC::PhysAddr pml4);
        QC::Status switchAddressSpace(QC::PhysAddr pml4);
        QC::PhysAddr currentAddressSpace() const;

        // Mapping operations
        QC::Status map(QC::VirtAddr virt, QC::PhysAddr phys, PageFlags flags);
        QC::Status mapRange(QC::VirtAddr virt, QC::PhysAddr phys, QC::usize size, PageFlags flags);
        QC::Status unmap(QC::VirtAddr virt);
        QC::Status unmapRange(QC::VirtAddr virt, QC::usize size);
        // Explicit-root mutations target inactive spaces; active wrappers flush the local TLB.
        QC::Status mapInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                     QC::PhysAddr phys, PageFlags flags);
        QC::Status mapRangeInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                          QC::PhysAddr phys, QC::usize size,
                                          PageFlags flags);
        QC::Status unmapInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt);
        QC::Status unmapRangeInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                            QC::usize size);

        // Query operations
        QC::PhysAddr translate(QC::VirtAddr virt) const;
        PageFlags getFlags(QC::VirtAddr virt) const;
        bool isMapped(QC::VirtAddr virt) const;
        QC::PhysAddr translateInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const;
        PageFlags getFlagsInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const;
        bool isMappedInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const;
        // Checks one user address through all page-table levels, including NX.
        // The root and page tables must be trusted, direct-mapped and stable.
        // Supports 4 KiB mappings only; the caller must ensure NX is enabled.
        bool isUserExecutableInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt) const;
        // Reports the page-aligned 4 KiB frame and effective user permissions.
        // Requires trusted, stable page tables and NX enabled. It does not
        // verify that the frame is RAM. On failure, info is unchanged.
        bool queryUserPageInAddressSpace(QC::PhysAddr pml4, QC::VirtAddr virt,
                                         UserPageInfo& info) const;

        // The root and page tables are kernel-trusted and direct-mapped; user
        // frames must be direct-mapped RAM. Mappings and frames must remain
        // stable throughout the copy, and the kernel buffer must not overlap
        // those frames. Only 4 KiB user mappings are supported.
        // Callers must bound size. Invalid ranges leave the destination
        // unchanged; zero bytes with a valid root access neither buffer.
        QC::Status copyFromUser(QC::PhysAddr pml4, void* destination,
                                QC::VirtAddr source, QC::usize size) const;
        QC::Status copyToUser(QC::PhysAddr pml4, QC::VirtAddr destination,
                              const void* source, QC::usize size) const;

        // Virtual address allocation
        QC::VirtAddr allocate(QC::usize size, PageFlags flags);
        void free(QC::VirtAddr addr, QC::usize size);

    private:
        enum class UserAccess { Read, Write, Execute };

        VMM();
        ~VMM();
        VMM(const VMM &) = delete;
        VMM &operator=(const VMM &) = delete;

        QC::u64 *getOrCreateTable(QC::u64 *parent, QC::usize index,
                                  bool user, bool writable, QC::Status &status);
        QC::u64 *getExistingTable(QC::u64 *parent, QC::usize index,
                                  QC::Status &status) const;
        QC::PhysAddr translateUserPage(QC::PhysAddr pml4, QC::VirtAddr address,
                                       UserAccess access, UserPageInfo* info = nullptr) const;
        QC::Status copyUserMemory(QC::PhysAddr pml4, QC::VirtAddr userAddress,
                                  void* destination, const void* source,
                                  QC::usize size, bool toUser) const;
        void invalidatePage(QC::VirtAddr addr);

        QC::PhysAddr m_kernelPML4;
        QC::VirtAddr m_nextVirtualAddress;
        bool m_initialized;
    };

} // namespace QK::Memory
