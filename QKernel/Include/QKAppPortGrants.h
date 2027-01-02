#pragma once

#include "QCTypes.h"
#include "QKSecurityCenter.h"

namespace QK::App
{
    enum class PortGrantIntent : QC::u8
    {
        Client,
        Server,
    };

    // Kernel-only grants share a fail-closed guard with ProcessManager.
    // Grant IDs are not bearer secrets: every use checks the current process.
    class PortGrants
    {
    public:
        static PortGrants& instance();

        QC::Status issue(SecurityCenter::NetworkPortProtocol protocol, QC::u16 port,
                         PortGrantIntent intent, QC::u64 expiresAtMs, QC::u64& grant);
        bool allows(QC::u64 grant, SecurityCenter::NetworkPortProtocol protocol,
                    QC::u16 port, PortGrantIntent intent) const;
        bool revoke(QC::u64 grant);
        QC::Status revokeForOwner(QC::u32 ownerPid, QC::usize& revoked);

    private:
        friend class ProcessManager;

        struct Entry
        {
            QC::u64 id = 0;
            QC::u64 expiresAtMs = 0;
            QC::u32 ownerPid = 0;
            QC::u16 port = 0;
            SecurityCenter::NetworkPortProtocol protocol = SecurityCenter::NetworkPortProtocol::Unknown;
            PortGrantIntent intent = PortGrantIntent::Client;
        };

        static constexpr QC::usize kMaxGrants = 64;
        PortGrants() = default;
        PortGrants(const PortGrants&) = delete;
        PortGrants& operator=(const PortGrants&) = delete;

        QC::usize revokeForOwnerLocked(QC::u32 ownerPid);

        QC::u64 m_nextId = 1;
        Entry m_entries[kMaxGrants]{};
    };
}
