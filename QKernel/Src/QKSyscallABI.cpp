#include "QKSyscallABI.h"
#include "QKAppProcessManager.h"
#include "QKMemVMM.h"
#include "QKTime.h"

namespace QK::Syscall
{

    namespace
    {
        constexpr QC::i64 kErrNotImplemented = static_cast<QC::i64>(Error::NotImplemented);
    }

    QC::i64 dispatch(QC::u16 sysId,
                     QC::u64 a0,
                     QC::u64 a1,
                     QC::u64 a2,
                     QC::u64 a3,
                     QC::u64 a4,
                     QC::u64 a5)
    {
        (void)a0;
        (void)a1;
        (void)a2;
        (void)a3;
        (void)a4;
        (void)a5;

        switch (sysId)
        {
        case Id::ProcessSelf:
        {
            const QC::u32 pid = QK::App::ProcessManager::instance().currentPid();
            return pid != 0 ? static_cast<QC::i64>(pid)
                            : static_cast<QC::i64>(Error::NotFound);
        }
        case Id::ProcessWait:
        {
            const QC::u32 pid = static_cast<QC::u32>(a0);
            if (pid == 0 || a2 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QK::App::ProcessSlotView slot{};
            if (!QK::App::ProcessManager::instance().copySlot(pid, slot))
                return static_cast<QC::i64>(Error::NotFound);
            if (slot.state != QK::App::ProcessSlotState::Exited)
                return static_cast<QC::i64>(Error::WouldBlock);
            QC::i32 exitCode = 0;
            const QC::Status copyStatus = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a2), &slot.exitCode, sizeof(slot.exitCode));
            if (copyStatus != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status status =
                QK::App::ProcessManager::instance().reap(pid, exitCode);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
        case Id::ProcessSleep:
        {
            if (!QK::Time::available())
                return static_cast<QC::i64>(Error::NotImplemented);
            const QC::u64 durationNs = a0;
            QC::u64 durationMs = durationNs / 1000000ULL;
            if (durationNs != 0 && durationMs == 0)
                durationMs = 1;
            QK::Time::sleep(durationMs);
            return 0;
        }
        case Id::TimeMonotonicNs:
        {
            if (!QK::Time::available())
                return static_cast<QC::i64>(Error::NotImplemented);
            const QC::u64 ms = QK::Time::milliseconds();
            if (ms > (~static_cast<QC::u64>(0) / 1000000ULL))
                return static_cast<QC::i64>(Error::Unknown);
            return static_cast<QC::i64>(ms * 1000000ULL);
        }
        case Id::TimeRealtimeNs:
            return static_cast<QC::i64>(Error::NotImplemented);
        case Id::TimeTimerCreate:
        case Id::TimeTimerWait:
            return static_cast<QC::i64>(Error::NotImplemented);
        case Id::ProcessExit:
        case Id::ProcessSpawn:
        case Id::ThreadSelf:
        case Id::ThreadCreate:
        case Id::ThreadJoin:
        case Id::ThreadYield:
        case Id::MemoryMap:
        case Id::MemoryUnmap:
        case Id::MemoryProtect:
        case Id::MemoryMapShared:
        case Id::FileOpen:
        case Id::FileClose:
        case Id::FileRead:
        case Id::FileWrite:
        case Id::FileSeek:
        case Id::FileStat:
        case Id::FileList:
        case Id::FileRemove:
        case Id::FileRename:
        case Id::IpcChannelCreate:
        case Id::IpcSend:
        case Id::IpcRecv:
        case Id::NetSocket:
        case Id::NetConnect:
        case Id::NetBind:
        case Id::NetListen:
        case Id::NetAccept:
        case Id::NetSend:
        case Id::NetRecv:
        case Id::NetClose:
        case Id::UiWindowCreate:
        case Id::UiWindowDestroy:
        case Id::UiWindowShow:
        case Id::UiEventPoll:
        case Id::UiWindowSetTitle:
        case Id::GfxSurfaceCreate:
        case Id::GfxSurfacePresent:
        case Id::GfxUploadBuffer:
        case Id::GfxResize:
        case Id::SecCapQuery:
        case Id::SecTokenInfo:
        case Id::SecAttestSelf:
            return kErrNotImplemented;
        default:
            return static_cast<QC::i64>(Error::InvalidArg);
        }
    }

} // namespace QK::Syscall