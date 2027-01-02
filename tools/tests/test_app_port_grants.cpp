#ifdef NDEBUG
#undef NDEBUG
#endif

#include "QKAppPortGrants.h"
#include "QKAppProcessManager.h"
#include "QKTime.h"

#include <cassert>

namespace
{
    QC::u32 currentPid = 0;
    QC::u64 permissions = 0;
    QC::u64 approvedPermissions = 0;
    QK::App::ProcessSlotState state = QK::App::ProcessSlotState::Running;
    bool clockAvailable = true;
    QC::u64 nowMs = 10;
}

namespace QK::App
{
    ProcessManager::ProcessManager() = default;
    ProcessManager::~ProcessManager() = default;
    ProcessManager& ProcessManager::instance()
    {
        static ProcessManager manager;
        return manager;
    }
    QC::u32 ProcessManager::currentPidLocked() const { return ::currentPid; }
    bool ProcessManager::copySlotLocked(QC::u32 pid, ProcessSlotView& out) const
    {
        if (pid == 0 || pid != ::currentPid)
            return false;
        out.pid = pid;
        out.permissions = permissions;
        out.approvedNetworkPermissions = approvedPermissions;
        out.state = state;
        return true;
    }
}

namespace QK::Time
{
    bool available() { return clockAvailable; }
    QC::u64 milliseconds() { return nowMs; }
}

namespace QC
{
    Logger::Logger() = default;
    Logger& Logger::instance()
    {
        static Logger logger;
        return logger;
    }
    void Logger::fatal(const char*, const char*, ...) {}
}

int main()
{
    using Protocol = QK::SecurityCenter::NetworkPortProtocol;
    using Intent = QK::App::PortGrantIntent;
    auto& grants = QK::App::PortGrants::instance();
    QC::u64 grant = 99;
    assert(grants.issue(Protocol::TCP, 443, Intent::Client, 0, grant) == QC::Status::NotSupported);
    assert(grant == 0);

    currentPid = 7;
    permissions = QK::Cap::PermissionNetClient;
    assert(grants.issue(Protocol::TCP, 443, Intent::Client, 0, grant) == QC::Status::NotSupported);
    approvedPermissions = permissions;
    assert(grants.issue(Protocol::TCP, 443, Intent::Server, 0, grant) == QC::Status::NotSupported);
    assert(grants.issue(Protocol::Unknown, 443, Intent::Client, 0, grant) == QC::Status::InvalidParam);
    assert(grants.issue(Protocol::TCP, 0, Intent::Client, 0, grant) == QC::Status::InvalidParam);
    assert(grants.issue(Protocol::TCP, 443, Intent::Client, 0, grant) == QC::Status::Success);
    assert(grant != 0);
    assert(grants.allows(grant, Protocol::TCP, 443, Intent::Client));
    assert(!grants.allows(grant + 1, Protocol::TCP, 443, Intent::Client));
    assert(!grants.allows(grant, Protocol::UDP, 443, Intent::Client));
    assert(!grants.allows(grant, Protocol::TCP, 444, Intent::Client));
    assert(!grants.allows(grant, Protocol::TCP, 443, Intent::Server));

    currentPid = 8;
    assert(!grants.allows(grant, Protocol::TCP, 443, Intent::Client));
    assert(!grants.revoke(grant));
    currentPid = 7;
    permissions = 0;
    assert(!grants.allows(grant, Protocol::TCP, 443, Intent::Client));
    permissions = QK::Cap::PermissionNetClient;
    state = QK::App::ProcessSlotState::Exited;
    assert(!grants.allows(grant, Protocol::TCP, 443, Intent::Client));
    state = QK::App::ProcessSlotState::Running;
    assert(grants.revoke(grant));
    assert(!grants.allows(grant, Protocol::TCP, 443, Intent::Client));
    const QC::u64 stale = grant;

    clockAvailable = false;
    assert(grants.issue(Protocol::UDP, 53, Intent::Client, 20, grant) == QC::Status::NotSupported);
    clockAvailable = true;
    assert(grants.issue(Protocol::UDP, 53, Intent::Client, 20, grant) == QC::Status::Success);
    assert(grant != stale);
    assert(grants.allows(grant, Protocol::UDP, 53, Intent::Client));
    clockAvailable = false;
    assert(!grants.allows(grant, Protocol::UDP, 53, Intent::Client));
    clockAvailable = true;
    nowMs = 20;
    assert(!grants.allows(grant, Protocol::UDP, 53, Intent::Client));
    QC::u64 replacement = 0;
    assert(grants.issue(Protocol::UDP, 53, Intent::Client, 0, replacement) == QC::Status::Success);
    assert(replacement != grant);
    QC::usize revoked = 0;
    assert(grants.revokeForOwner(7, revoked) == QC::Status::Success);
    assert(revoked == 1);
    assert(!grants.allows(replacement, Protocol::UDP, 53, Intent::Client));

    permissions = QK::Cap::PermissionNetServer;
    approvedPermissions = permissions;
    QC::u64 ids[64]{};
    for (QC::u64& id : ids)
        assert(grants.issue(Protocol::TCP, 8080, Intent::Server, 0, id) == QC::Status::Success);
    assert(grants.allows(ids[0], Protocol::TCP, 8080, Intent::Server));
    QC::u64 overflow = 123;
    assert(grants.issue(Protocol::TCP, 8080, Intent::Server, 0, overflow) == QC::Status::OutOfMemory);
    assert(overflow == 0);
    assert(grants.revokeForOwner(7, revoked) == QC::Status::Success);
    assert(revoked == 64);
}
