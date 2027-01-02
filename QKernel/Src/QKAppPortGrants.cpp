#include "QKAppPortGrants.h"

#include "QKAppProcessManager.h"
#include "QKAppLifecycleGuard.h"
#include "QKTime.h"

namespace QK::App
{
    namespace
    {
        bool permitted(const ProcessSlotView& process, PortGrantIntent intent)
        {
            if (process.pid == 0 ||
                (intent != PortGrantIntent::Client && intent != PortGrantIntent::Server))
                return false;
            if (process.state != ProcessSlotState::Running)
                return false;
            const QC::u64 permission = intent == PortGrantIntent::Client
                                           ? Cap::PermissionNetClient
                                           : Cap::PermissionNetServer;
            return (process.permissions & process.approvedNetworkPermissions & permission) != 0;
        }

        bool validProtocol(SecurityCenter::NetworkPortProtocol protocol)
        {
            return protocol == SecurityCenter::NetworkPortProtocol::TCP ||
                   protocol == SecurityCenter::NetworkPortProtocol::UDP;
        }
    }

    PortGrants& PortGrants::instance()
    {
        static PortGrants grants;
        return grants;
    }

    QC::Status PortGrants::issue(SecurityCenter::NetworkPortProtocol protocol, QC::u16 port,
                                 PortGrantIntent intent, QC::u64 expiresAtMs, QC::u64& grant)
    {
        grant = 0;
        if (!validProtocol(protocol) || port == 0 ||
            (intent != PortGrantIntent::Client && intent != PortGrantIntent::Server))
            return QC::Status::InvalidParam;
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        auto& processes = ProcessManager::instance();
        const QC::u32 ownerPid = processes.currentPidLocked();
        ProcessSlotView process{};
        if (!processes.copySlotLocked(ownerPid, process) || !permitted(process, intent))
            return QC::Status::NotSupported;
        const bool timeAvailable = QK::Time::available();
        const QC::u64 nowMs = timeAvailable ? QK::Time::milliseconds() : 0;
        if (expiresAtMs != 0)
        {
            if (!timeAvailable)
                return QC::Status::NotSupported;
            if (nowMs >= expiresAtMs)
                return QC::Status::InvalidParam;
        }
        if (m_nextId == 0)
            return QC::Status::OutOfMemory;
        for (Entry& entry : m_entries)
        {
            if (entry.id != 0 && entry.expiresAtMs != 0 &&
                timeAvailable && nowMs >= entry.expiresAtMs)
                entry = Entry{};
            if (entry.id != 0)
                continue;
            entry = {m_nextId, expiresAtMs, ownerPid, port, protocol, intent};
            grant = m_nextId++;
            return QC::Status::Success;
        }
        return QC::Status::OutOfMemory;
    }

    bool PortGrants::allows(QC::u64 grant, SecurityCenter::NetworkPortProtocol protocol,
                            QC::u16 port, PortGrantIntent intent) const
    {
        if (grant == 0 || !validProtocol(protocol) || port == 0)
            return false;
        Detail::LifecycleGuard guard;
        if (!guard)
            return false;
        auto& processes = ProcessManager::instance();
        const QC::u32 ownerPid = processes.currentPidLocked();
        ProcessSlotView process{};
        if (!processes.copySlotLocked(ownerPid, process) || !permitted(process, intent))
            return false;
        for (const Entry& entry : m_entries)
        {
            if (entry.id != grant)
                continue;
            if (entry.ownerPid != ownerPid || entry.protocol != protocol ||
                entry.port != port || entry.intent != intent)
                return false;
            if (entry.expiresAtMs != 0 &&
                (!QK::Time::available() || QK::Time::milliseconds() >= entry.expiresAtMs))
                return false;
            return true;
        }
        return false;
    }

    bool PortGrants::revoke(QC::u64 grant)
    {
        Detail::LifecycleGuard guard;
        if (!guard)
            return false;
        auto& processes = ProcessManager::instance();
        const QC::u32 ownerPid = processes.currentPidLocked();
        ProcessSlotView process{};
        if (grant == 0 || ownerPid == 0 ||
            !processes.copySlotLocked(ownerPid, process) ||
            process.state != ProcessSlotState::Running)
            return false;
        for (Entry& entry : m_entries)
        {
            if (entry.id == grant && entry.ownerPid == ownerPid)
            {
                entry = Entry{};
                return true;
            }
        }
        return false;
    }

    QC::Status PortGrants::revokeForOwner(QC::u32 ownerPid, QC::usize& revoked)
    {
        revoked = 0;
        if (!ownerPid)
            return QC::Status::InvalidParam;
        Detail::LifecycleGuard guard;
        if (!guard)
            return QC::Status::Busy;
        revoked = revokeForOwnerLocked(ownerPid);
        return QC::Status::Success;
    }

    QC::usize PortGrants::revokeForOwnerLocked(QC::u32 ownerPid)
    {
        if (ownerPid == 0)
            return 0;
        QC::usize count = 0;
        for (Entry& entry : m_entries)
        {
            if (entry.id != 0 && entry.ownerPid == ownerPid)
            {
                entry = Entry{};
                ++count;
            }
        }
        return count;
    }
}
