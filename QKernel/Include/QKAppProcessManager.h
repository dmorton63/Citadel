#pragma once

#include "QKAppProcess.h"
#include "QKCapLoader.h"

namespace QK::App
{
    enum class ProcessSlotState
    {
        Empty,
        Prepared,
        Running,
        Exited,
        CleanupRequired
    };

    struct ProcessSlotView
    {
        QC::u32 pid = 0;
        QC::u32 parentPid = 0;
        QC::i32 exitCode = 0;
        QC::PhysAddr addressSpace = 0;
        QC::u64 permissions = 0;
        ProcessSlotState state = ProcessSlotState::Empty;
        QC::u64 approvedNetworkPermissions = 0;
        QC::u8 packageDigest[32] = {}; // SHA-256 of the complete validated package snapshot.
    };

    // Inputs must remain readable and stable while spawn runs. Callers must keep
    // address spaces active until execution has stopped on every CPU.
    // Contended lifecycle operations fail rather than wait.
    class ProcessManager
    {
    public:
        static constexpr QC::u32 kMaxProcesses = 32;

        static ProcessManager& instance();

        QC::u32 spawn(const char* name, QC::u32 parentPid,
                      const QC::u8* bytes, QC::usize size,
                      const ImageLayout& layout, const ContextInput& context);
        QC::Status activate(QC::u32 pid);
        QC::Status cancel(QC::u32 pid);
        QC::Status terminate(QC::u32 pid, QC::i32 exitCode);
        QC::Status reap(QC::u32 pid, QC::i32& exitCode);
        QC::u32 currentPid() const;
        bool findByAddressSpace(QC::PhysAddr addressSpace, QC::u32& pid) const;
        bool copySlot(QC::u32 pid, ProcessSlotView& out) const;
        QC::Status copySlots(ProcessSlotView* out, QC::usize capacity, QC::usize& count) const;
#ifdef CITADEL_TEST_APP_ADDRESS_SPACE
        QC::Status setNetworkApprovalForTest(QC::u32 pid, QC::u64 permissions);
#endif

    private:
        friend class PortGrants;

        struct Slot
        {
            bool used = false;
            QC::u32 pid = 0;
            QC::u32 parentPid = 0;
            QC::i32 exitCode = 0;
            ProcessSlotState state = ProcessSlotState::Empty;
            QC::u64 permissions = 0;
            // Production approval remains unavailable until package-bound policy exists.
            QC::u64 approvedNetworkPermissions = 0;
            QC::u8 packageDigest[32] = {};
            char name[32] = {};
            ProcessImage<256> image;
        };

        ProcessManager();
        ~ProcessManager();
        ProcessManager(const ProcessManager&) = delete;
        ProcessManager& operator=(const ProcessManager&) = delete;

        QC::u32 currentPidLocked() const;
        bool copySlotLocked(QC::u32 pid, ProcessSlotView& out) const;

        Slot m_slots[kMaxProcesses];
        QC::u32 m_nextPid = 1;
    };
}
