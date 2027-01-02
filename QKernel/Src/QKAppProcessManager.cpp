#include "QKAppProcessManager.h"
#include "QCString.h"
#include "QKMemVMM.h"
#include "QKCapLoader.h"
#include "QKAppIpc.h"
#include "QKAppPortGrants.h"
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
#include "QKAppNet.h"
#endif

#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
extern QC::PhysAddr appTestCurrentAddressSpace();
#endif

namespace QK::App
{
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
        Cap::Package packageInfo;
        if (Cap::validate(bytes, size, packageInfo) != Cap::ValidationError::None)
            return 0;
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (slot.used)
                continue;

            slot.used = true;
            slot.pid = m_nextPid++;
            if (m_nextPid == 0)
                m_nextPid = 1;
            slot.parentPid = parentPid;
            slot.exitCode = 0;
            slot.state = ProcessSlotState::Prepared;
            slot.permissions = packageInfo.permissions;
            QC::String::strncpy(slot.name, name ? name : "process", sizeof(slot.name) - 1);

            const QC::Status status = slot.image.prepare(bytes, size, layout, context);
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
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Running)
                return QC::Status::InvalidParam;
            const QC::Status status = slot.image.finishExecution();
            if (status != QC::Status::Success)
                return status;
            slot.exitCode = exitCode;
            slot.state = ProcessSlotState::Exited;
            (void)PortGrants::instance().revokeForOwner(pid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(pid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status ProcessManager::cancel(QC::u32 pid)
    {
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Prepared)
                return QC::Status::InvalidParam;
            const QC::Status status = slot.image.release();
            if (status != QC::Status::Success)
                return status;
            const QC::u32 ownerPid = slot.pid;
            slot.used = false;
            slot.pid = 0;
            slot.parentPid = 0;
            slot.exitCode = 0;
            slot.permissions = 0;
            slot.state = ProcessSlotState::Empty;
            (void)IpcManager::instance().closeForOwner(ownerPid);
            (void)PortGrants::instance().revokeForOwner(ownerPid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(ownerPid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status ProcessManager::reap(QC::u32 pid, QC::i32& exitCode)
    {
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            Slot& slot = m_slots[i];
            if (!slot.used || slot.pid != pid)
                continue;
            if (slot.state != ProcessSlotState::Exited)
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
            slot.state = ProcessSlotState::Empty;
            (void)IpcManager::instance().closeForOwner(ownerPid);
            (void)PortGrants::instance().revokeForOwner(ownerPid);
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
            (void)NetManager::instance().closeForOwner(ownerPid);
#endif
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::u32 ProcessManager::currentPid() const
    {
#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
        const QC::PhysAddr addressSpace = appTestCurrentAddressSpace();
#else
        const QC::PhysAddr addressSpace = Memory::VMM::instance().currentAddressSpace();
#endif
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
        for (QC::u32 i = 0; i < kMaxProcesses; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used && slot.pid == pid)
            {
                out = {slot.pid, slot.parentPid, slot.exitCode,
                       slot.image.image().addressSpace(), slot.permissions, slot.state};
                return true;
            }
        }
        return false;
    }

    QC::usize ProcessManager::copySlots(ProcessSlotView* out, QC::usize capacity) const
    {
        if (!out || capacity == 0)
            return 0;
        QC::usize count = 0;
        for (QC::u32 i = 0; i < kMaxProcesses && count < capacity; ++i)
        {
            const Slot& slot = m_slots[i];
            if (slot.used)
                out[count++] = {slot.pid, slot.parentPid, slot.exitCode,
                                slot.image.image().addressSpace(), slot.permissions, slot.state};
        }
        return count;
    }
}
