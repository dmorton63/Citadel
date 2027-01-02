#include "QKAppProcessManager.h"
#include "QCString.h"
#include "QCSha256.h"
#include "QKMemHeap.h"
#include "QKMemVMM.h"
#include "QKCapLoader.h"
#include "QKAppIpc.h"
#include "QKAppPortGrants.h"
#include "QKAppLifecycleGuard.h"
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
#include "QKAppNet.h"
#endif

#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
extern QC::PhysAddr appTestCurrentAddressSpace();
#endif

namespace QK::App
{
    namespace
    {
        QC::PhysAddr currentAddressSpace()
        {
#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
            return appTestCurrentAddressSpace();
#else
            return Memory::VMM::instance().currentAddressSpace();
#endif
        }

        struct PackageSnapshot
        {
            QC::u8* bytes = nullptr;

            PackageSnapshot() = default;
            PackageSnapshot(const PackageSnapshot&) = delete;
            PackageSnapshot& operator=(const PackageSnapshot&) = delete;

            ~PackageSnapshot()
            {
                if (bytes)
                    Memory::Heap::instance().free(bytes);
            }
        };
    }

    ProcessManager& ProcessManager::instance()
    {
        static ProcessManager manager;
        return manager;
    }

    ProcessManager::ProcessManager()
        : m_nextPid(1)
    {
    }

    ProcessManager::~ProcessManager()
    {
    }

    QC::u32 ProcessManager::spawn(const char* name, QC::u32 parentPid,
                                  const QC::u8* bytes, QC::usize size,
                                  const ImageLayout& layout, const ContextInput& context)
    {
        if (!bytes || size == 0 || size > ~QC::usize{0} - 15)
            return 0;
        PackageSnapshot snapshot;
        snapshot.bytes = static_cast<QC::u8*>(Memory::Heap::instance().allocate(size));
        if (!snapshot.bytes)
            return 0;
        QC::String::memcpy(snapshot.bytes, bytes, size);
        Cap::Package packageInfo;
        if (Cap::validate(snapshot.bytes, size, packageInfo) != Cap::ValidationError::None)
            return 0;
        QC::u8 packageDigest[32];
        QC::Sha256(snapshot.bytes, size, packageDigest);
        Detail::LifecycleGuard guard;
        if (!guard)
            return 0;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (slot.used)
                continue;

            const QC::u32 pid = Detail::allocateProcessId(m_nextPid);
            if (pid == 0)
                return 0;
            slot.used = true;
            slot.pid = pid;
            slot.parentPid = parentPid;
            slot.exitCode = 0;
            slot.state = ProcessSlotState::Prepared;
            slot.permissions = packageInfo.permissions;
            slot.approvedNetworkPermissions = 0;
            QC::String::memcpy(slot.packageDigest, packageDigest, sizeof(slot.packageDigest));
            QC::String::strncpy(slot.name, name ? name : "process", sizeof(slot.name) - 1);

            const QC::Status status = slot.image.prepare(snapshot.bytes, size, layout, context);
            if (status != QC::Status::Success)
            {
                if (slot.image.state() == ProcessImageState::CleanupRequired)
                {
                    if (slot.image.release() == QC::Status::Success)
                    {
                        slot.used = false;
                        slot.pid = 0;
                        slot.parentPid = 0;
                        slot.permissions = 0;
                        slot.approvedNetworkPermissions = 0;
                        QC::String::memset(slot.packageDigest, 0, sizeof(slot.packageDigest));
                        slot.state = ProcessSlotState::Empty;
                    }
                    else
                    {
                        slot.state = ProcessSlotState::CleanupRequired;
                    }
                }
                else
                {
                    slot.used = false;
                    slot.pid = 0;
                    slot.parentPid = 0;
                    slot.permissions = 0;
                    slot.approvedNetworkPermissions = 0;
                    QC::String::memset(slot.packageDigest, 0, sizeof(slot.packageDigest));
                    slot.state = ProcessSlotState::Empty;
                }
                return 0;
            }
            return slot.pid;
        }
        return 0;
    }

    QC::Status ProcessManager::activate(QC::u32 pid)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            const QC::Status status = slot.image.beginExecution();
            if (status == QC::Status::Success)
            {
                slot.state = ProcessSlotState::Running;
                return QC::Status::Success;
            }
            return status;
        }
        return QC::Status::NotFound;
    }

    QC::Status ProcessManager::terminate(QC::u32 pid, QC::i32 exitCode)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Running)
                return QC::Status::InvalidParam;
            if (slot.image.image().addressSpace() == currentAddressSpace())
                return QC::Status::Busy;
            const QC::Status status = slot.image.finishExecution();
            if (status != QC::Status::Success)
                return status;
            slot.exitCode = exitCode;
            slot.state = ProcessSlotState::Exited;
            slot.approvedNetworkPermissions = 0;
            (void)PortGrants::instance().revokeForOwnerLocked(pid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(pid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status ProcessManager::cancel(QC::u32 pid)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Prepared)
                return QC::Status::InvalidParam;
            if (slot.image.image().addressSpace() == currentAddressSpace())
                return QC::Status::Busy;
            const QC::Status status = slot.image.release();
            if (status != QC::Status::Success)
                return status;
            const QC::u32 ownerPid = slot.pid;
            slot.used = false;
            slot.pid = 0;
            slot.parentPid = 0;
            slot.exitCode = 0;
            slot.permissions = 0;
            slot.approvedNetworkPermissions = 0;
            QC::String::memset(slot.packageDigest, 0, sizeof(slot.packageDigest));
            slot.state = ProcessSlotState::Empty;
            (void)IpcManager::instance().closeForOwner(ownerPid);
            (void)PortGrants::instance().revokeForOwnerLocked(ownerPid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(ownerPid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status ProcessManager::reap(QC::u32 pid, QC::i32& exitCode)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Exited)
                return QC::Status::Busy;
            if (slot.image.image().addressSpace() == currentAddressSpace())
                return QC::Status::Busy;
            const QC::Status status = slot.image.release();
            if (status != QC::Status::Success)
                return status;
            const QC::u32 ownerPid = slot.pid;
            exitCode = slot.exitCode;
            slot.used = false;
            slot.pid = 0;
            slot.parentPid = 0;
            slot.exitCode = 0;
            slot.permissions = 0;
            slot.approvedNetworkPermissions = 0;
            QC::String::memset(slot.packageDigest, 0, sizeof(slot.packageDigest));
            slot.state = ProcessSlotState::Empty;
            (void)IpcManager::instance().closeForOwner(ownerPid);
            (void)PortGrants::instance().revokeForOwnerLocked(ownerPid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(ownerPid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::u32 ProcessManager::currentPid() const
    {
        Detail::LifecycleGuard guard;
        return guard ? currentPidLocked() : 0;
    }

    QC::u32 ProcessManager::currentPidLocked() const
    {
        const QC::PhysAddr addressSpace = currentAddressSpace();
        if (!addressSpace)
            return 0;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used && slot.state == ProcessSlotState::Running &&
                slot.image.image().addressSpace() == addressSpace)
                return slot.pid;
        }
        return 0;
    }

    bool ProcessManager::findByAddressSpace(QC::PhysAddr addressSpace, QC::u32& pid) const
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return false;
        if (!addressSpace)
            return false;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used &&
                slot.image.image().addressSpace() == addressSpace)
            {
                pid = slot.pid;
                return true;
            }
        }
        return false;
    }

    bool ProcessManager::copySlot(QC::u32 pid, ProcessSlotView& out) const
    {
        Detail::LifecycleGuard guard;
        return guard && copySlotLocked(pid, out);
    }

    bool ProcessManager::copySlotLocked(QC::u32 pid, ProcessSlotView& out) const
    {
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used && slot.pid == pid)
            {
                out = {slot.pid, slot.parentPid, slot.exitCode,
                       slot.image.image().addressSpace(), slot.permissions, slot.state,
                       slot.approvedNetworkPermissions};
                QC::String::memcpy(out.packageDigest, slot.packageDigest, sizeof(out.packageDigest));
                return true;
            }
        }
        return false;
    }

    QC::Status ProcessManager::copySlots(ProcessSlotView* out, QC::usize capacity,
                                         QC::usize& count) const
    {
        count = 0;
        if (!out || capacity == 0)
            return QC::Status::InvalidParam;
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        for (QC::u32 i = 0; i < kMaxProcesses && count < capacity; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used)
            {
                ProcessSlotView& view = out[count++];
                view = {slot.pid, slot.parentPid, slot.exitCode,
                        slot.image.image().addressSpace(), slot.permissions, slot.state,
                        slot.approvedNetworkPermissions};
                QC::String::memcpy(view.packageDigest, slot.packageDigest, sizeof(view.packageDigest));
            }
        }
        return QC::Status::Success;
    }

#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
    QC::Status ProcessManager::setNetworkApprovalForTest(QC::u32 pid, QC::u64 permissions)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        const QC::u64 networkPermissions = Cap::PermissionNetClient | Cap::PermissionNetServer;
        for (Slot& slot : m_slots)
        {
            if (slot.used && slot.pid == pid)
            {
                if ((permissions & ~networkPermissions) != 0 ||
                    (permissions & slot.permissions) != permissions)
                    return QC::Status::InvalidParam;
                if ((slot.approvedNetworkPermissions & ~permissions) != 0)
                    (void)PortGrants::instance().revokeForOwnerLocked(pid);
                slot.approvedNetworkPermissions = permissions;
                return QC::Status::Success;
            }
        }
        return QC::Status::NotFound;
    }
#endif
}
