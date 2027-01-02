// QNetwork Stack - Network stack manager implementation
// Namespace: QNet

#include "QNetStack.h"
#include "QNetDHCP.h"
#include "QNetEthernet.h"
#include "QNetIP.h"
#include "QNetTCP.h"
#include "QNetUDP.h"
#include "QCString.h"
#include "QCLogger.h"
#include "QKRuntimeRegistries.h"
#include "QKMsgBus.h"
#include "QKSecurityCenter.h"

namespace QNet
{

    namespace
    {
        static constexpr QC::u64 kPortAuditOpen = 0x504F504EULL;     // POPN
        static constexpr QC::u64 kPortAuditClose = 0x504F434CULL;    // POCL
        static constexpr QC::u64 kPortAuditReject = 0x504F524AULL;   // PORJ
        static constexpr QC::u64 kPortAuditAutoclose = 0x504F4155ULL; // POAU

        static QK::Runtime::PortProtocol toRuntimePortProtocol(Protocol protocol)
        {
            switch (protocol)
            {
            case Protocol::TCP:
                return QK::Runtime::PortProtocol::TCP;
            case Protocol::UDP:
                return QK::Runtime::PortProtocol::UDP;
            default:
                return QK::Runtime::PortProtocol::Unknown;
            }
        }

        static QC::u64 nextPortAuditTick()
        {
            static QC::u64 s_tick = 0;
            return ++s_tick;
        }

        static void publishPortAuditEvent(QC::u64 code, Protocol protocol, QC::u16 port, QC::u32 ownerPid)
        {
            QK::Msg::Envelope *env = QK::Msg::makeEnvelope(QK::Msg::Topic::ScAudit);
            if (!env)
                return;

            env->senderId = ownerPid;
            env->targetId = 0;
            env->param1 = code;
            env->param2 = (static_cast<QC::u64>(static_cast<QC::u8>(protocol)) << 56) |
                          (static_cast<QC::u64>(port) << 32) |
                          static_cast<QC::u64>(ownerPid);

            if (!QK::Msg::Bus::instance().publish(env))
                QK::Msg::release(env);
            else
                QK::Msg::release(env);
        }

        static void publishPortAutoCloseSummary(QC::usize closedCount)
        {
            if (closedCount == 0)
                return;

            QK::Msg::Envelope *env = QK::Msg::makeEnvelope(QK::Msg::Topic::ScAudit);
            if (!env)
                return;

            env->senderId = 0;
            env->targetId = 0;
            env->param1 = kPortAuditAutoclose;
            env->param2 = static_cast<QC::u64>(closedCount);

            if (!QK::Msg::Bus::instance().publish(env))
                QK::Msg::release(env);
            else
                QK::Msg::release(env);
        }
    }

    // Static instance for singleton
    static Stack *s_instance = nullptr;

    Stack &Stack::instance()
    {
        if (!s_instance)
        {
            s_instance = new Stack();
        }
        return *s_instance;
    }

    Stack::Stack()
        : m_ethernet(nullptr), m_ip(nullptr), m_tcp(nullptr), m_udp(nullptr)
    {
        m_portAuditHead = 0;
        m_portAuditCount = 0;
    }

    Stack::~Stack()
    {
        if (m_udp)
            delete m_udp;
        if (m_tcp)
            delete m_tcp;
        if (m_ip)
            delete m_ip;
        if (m_ethernet)
            delete m_ethernet;
    }

    void Stack::initialize()
    {
        // Idempotent init (drivers may call this during probing).
        if (m_ethernet || m_ip || m_tcp || m_udp)
        {
            return;
        }

        // Create protocol layers
        m_ethernet = new Ethernet();
        m_ip = new IP();
        m_tcp = new TCP();
        m_udp = new UDP();

        // Initialize each layer
        m_ethernet->initialize();
        m_ip->initialize();
        m_tcp->initialize();
        m_udp->initialize();
    }

    void Stack::poll(QC::u64 nowMs)
    {
        if (m_ethernet)
        {
            m_ethernet->poll(nowMs);
        }

        if (m_tcp)
        {
            m_tcp->poll(nowMs);
        }

        switch (DHCPv4LeaseKeeper::instance().poll(nowMs))
        {
        case DHCPv4LeaseKeeper::Event::Renewed:
            QC_LOG_INFO("QNetDHCP", "lease renewed");
            break;
        case DHCPv4LeaseKeeper::Event::Lost:
            QC_LOG_WARN("QNetDHCP", "lease lost; requesting a new one");
            break;
        default:
            break;
        }

        (void)Monitor(nowMs);
    }

    void Stack::receivePacket(const void *data, QC::usize length)
    {
        // Entry point for incoming packets from NIC driver
        // Goes to Ethernet layer first
        if (m_ethernet)
        {
            m_ethernet->receiveFrame(data, length);
        }
    }

    void Stack::transmitPacket(const void *data, QC::usize length)
    {
        // Exit point for outgoing packets to NIC driver
        // This should be called by Ethernet layer after framing

        // Forward to NIC callback if registered.
        transmitToNIC(data, length);
    }

    QC::usize Stack::closeUnusedPorts()
    {
        QC::usize closed = 0;
        if (m_tcp)
            closed += m_tcp->dropUnusedConnections();
        if (m_udp)
            closed += m_udp->dropEphemeralBindings();
        if (closed != 0)
            pushPortAudit(kPortAuditAutoclose, Protocol::ICMP, 0, static_cast<QC::u32>(closed));
        publishPortAutoCloseSummary(closed);
        return closed;
    }

    bool Stack::openManagedPort(Protocol protocol, QC::u16 port, QC::u32 ownerPid)
    {
        const QK::Runtime::PortProtocol runtimeProto = toRuntimePortProtocol(protocol);
        if (runtimeProto == QK::Runtime::PortProtocol::Unknown || port == 0 || ownerPid == 0)
        {
            pushPortAudit(kPortAuditReject, protocol, port, ownerPid);
            publishPortAuditEvent(kPortAuditReject, protocol, port, ownerPid);
            return false;
        }

        PortRequest request{};
        request.protocol = protocol;
        request.port = port;
        request.ownerPid = ownerPid;
        request.nowMs = nextPortAuditTick();
        request.capability.id[0] = 1;
        QC::String::strncpy(request.capability.type,
                            "Network.OpenPort",
                            sizeof(request.capability.type) - 1);
        char scope[16];
        QC::String::memset(scope, 0, sizeof(scope));
        QC::String::strncpy(scope,
                            protocol == Protocol::TCP ? "TCP:" : "UDP:",
                            sizeof(scope) - 1);
        char digits[6];
        QC::String::memset(digits, 0, sizeof(digits));
        QC::usize used = 0;
        QC::u32 value = port;
        do
        {
            digits[used++] = static_cast<char>('0' + (value % 10));
            value /= 10;
        } while (value != 0 && used < sizeof(digits));
        QC::usize prefix = protocol == Protocol::TCP ? 4 : 4;
        while (used != 0 && prefix + 1 < sizeof(scope))
            scope[prefix++] = digits[--used];
        scope[prefix] = '\0';
        QC::String::strncpy(request.capability.scope,
                            scope,
                            sizeof(request.capability.scope) - 1);
        request.capability.issuedToPid = ownerPid;
        return RequestPort(request);
    }

    bool Stack::closeManagedPort(Protocol protocol, QC::u16 port)
    {
        const QK::Runtime::PortProtocol runtimeProto = toRuntimePortProtocol(protocol);
        if (runtimeProto == QK::Runtime::PortProtocol::Unknown || port == 0)
            return false;

        auto &regs = QK::Runtime::Registries::instance();
        const QK::Runtime::PortRecord *rec = regs.findPort(runtimeProto, port);
        const QC::u32 ownerPid = rec ? rec->ownerPid : 0;
        (void)regs.transitionPortState(runtimeProto, port, QK::Runtime::PortState::Closing);
        const bool ok = regs.unregisterPort(runtimeProto, port);
        if (ok)
        {
            pushPortAudit(kPortAuditClose, protocol, port, ownerPid);
            publishPortAuditEvent(kPortAuditClose, protocol, port, ownerPid);
        }
        return ok;
    }

    bool Stack::RequestPort(const PortRequest &request)
    {
        if (request.port == 0 || request.ownerPid == 0)
        {
            pushPortAudit(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            publishPortAuditEvent(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            return false;
        }

        const QK::Runtime::PortProtocol runtimeProto = toRuntimePortProtocol(request.protocol);
        QK::SecurityCenter::NetworkPortProtocol tokenProto =
            request.protocol == Protocol::TCP
                ? QK::SecurityCenter::NetworkPortProtocol::TCP
                : request.protocol == Protocol::UDP
                    ? QK::SecurityCenter::NetworkPortProtocol::UDP
                    : QK::SecurityCenter::NetworkPortProtocol::Unknown;
        if (!QK::SecurityCenter::instance().validateNetworkOpenPortToken(
                request.capability,
                tokenProto,
                request.port,
                request.ownerPid,
                request.nowMs))
        {
            pushPortAudit(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            publishPortAuditEvent(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            return false;
        }

        auto &regs = QK::Runtime::Registries::instance();
        const QC::u64 expiresAtMs = request.capability.hasExpiration
                                         ? request.capability.expiresAtMs
                                         : 0;
        if (!regs.registerPortRequest(runtimeProto,
                                      request.port,
                                      request.ownerPid,
                                      request.capability.id,
                                      request.nowMs,
                                      expiresAtMs))
        {
            pushPortAudit(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            publishPortAuditEvent(kPortAuditReject, request.protocol, request.port, request.ownerPid);
            return false;
        }

        pushPortAudit(kPortAuditOpen, request.protocol, request.port, request.ownerPid);
        publishPortAuditEvent(kPortAuditOpen, request.protocol, request.port, request.ownerPid);
        return true;
    }

    bool Stack::ReleasePort(Protocol protocol,
                            QC::u16 port,
                            QC::u32 ownerPid,
                            const QK::SecurityCenter::NetworkCapabilityToken &capability)
    {
        const QK::Runtime::PortProtocol runtimeProto = toRuntimePortProtocol(protocol);
        if (runtimeProto == QK::Runtime::PortProtocol::Unknown || port == 0 || ownerPid == 0)
            return false;

        auto &regs = QK::Runtime::Registries::instance();
        const QK::Runtime::PortRecord *rec = regs.findPort(runtimeProto, port);
        if (!rec || rec->ownerPid != ownerPid)
            return false;
        for (QC::usize i = 0; i < sizeof(rec->capabilityToken); ++i)
        {
            if (rec->capabilityToken[i] != capability.id[i])
                return false;
        }

        return closeManagedPort(protocol, port);
    }

    QC::usize Stack::GetOpenPorts(QK::Runtime::PortRecord *out, QC::usize cap) const
    {
        return QK::Runtime::Registries::instance().copyPortRecords(out, cap);
    }

    QC::usize Stack::Monitor(QC::u64 nowMs)
    {
        QK::Runtime::PortRecord records[QK::Runtime::Registries::MaxPorts];
        const QC::usize count = GetOpenPorts(records, QK::Runtime::Registries::MaxPorts);
        QC::usize closed = 0;

        auto &regs = QK::Runtime::Registries::instance();
        for (QC::usize i = 0; i < count; ++i)
        {
            const QK::Runtime::PortRecord &rec = records[i];
            bool orphaned = rec.ownerPid != 0 &&
                            rec.ownerPid != 1 &&
                            regs.findProcess(rec.ownerPid) == nullptr;
            bool expired = rec.expiresAtMs != 0 && nowMs != 0 && nowMs >= rec.expiresAtMs;
            if (!orphaned && !expired)
                continue;

            Protocol protocol = rec.protocol == QK::Runtime::PortProtocol::TCP
                                    ? Protocol::TCP
                                    : rec.protocol == QK::Runtime::PortProtocol::UDP
                                        ? Protocol::UDP
                                        : Protocol::ICMP;
            if (protocol == Protocol::TCP && m_tcp)
                (void)m_tcp->dropByLocalPort(rec.port);
            if (protocol == Protocol::UDP && m_udp)
                (void)m_udp->unbindByPort(rec.port);
            (void)closeManagedPort(protocol, rec.port);
            ++closed;
            pushPortAudit(kPortAuditAutoclose, protocol, rec.port, rec.ownerPid);
        }

        if (closed != 0)
            publishPortAutoCloseSummary(closed);
        return closed;
    }

    bool Stack::isManagedPortOpen(Protocol protocol, QC::u16 port) const
    {
        const QK::Runtime::PortProtocol runtimeProto = toRuntimePortProtocol(protocol);
        if (runtimeProto == QK::Runtime::PortProtocol::Unknown || port == 0)
            return false;

        const auto *rec = QK::Runtime::Registries::instance().findPort(runtimeProto, port);
        return rec != nullptr;
    }

    void Stack::pushPortAudit(QC::u64 code, Protocol protocol, QC::u16 port, QC::u32 ownerPid)
    {
        const QC::u64 nowMs = nextPortAuditTick();
        const QC::usize idx = (m_portAuditHead + m_portAuditCount) % PortAuditLogSize;
        m_portAudit[idx].t_ms = nowMs;
        m_portAudit[idx].code = code;
        m_portAudit[idx].protocol = protocol;
        m_portAudit[idx].port = port;
        m_portAudit[idx].ownerPid = ownerPid;

        if (m_portAuditCount < PortAuditLogSize)
        {
            ++m_portAuditCount;
        }
        else
        {
            m_portAuditHead = (m_portAuditHead + 1) % PortAuditLogSize;
        }
    }

    QC::usize Stack::copyPortAuditEvents(PortAuditEvent *out, QC::usize max) const
    {
        if (!out || max == 0)
            return 0;

        QC::usize n = m_portAuditCount;
        if (n > max)
            n = max;

        for (QC::usize i = 0; i < n; ++i)
        {
            const QC::usize src = (m_portAuditHead + i) % PortAuditLogSize;
            out[i] = m_portAudit[src];
        }
        return n;
    }

    // NIC driver callback registration
    static void (*s_nicTransmitCallback)(const void *, QC::usize) = nullptr;

    void Stack::setTransmitCallback(void (*callback)(const void *, QC::usize))
    {
        s_nicTransmitCallback = callback;
    }

    void Stack::transmitToNIC(const void *data, QC::usize length)
    {
        if (s_nicTransmitCallback)
        {
            s_nicTransmitCallback(data, length);
        }
    }

} // namespace QNet
