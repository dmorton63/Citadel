// QNetwork DNS - minimal DNS client implementation
// Namespace: QNet

#include "QNetDNS.h"

#include "QNetStack.h"
#include "QNetUDP.h"

#include "QCString.h"
#include "QKEntropy.h"
#include "QKTime.h"

namespace QNet
{

    static inline QC::u16 htons(QC::u16 v)
    {
        return static_cast<QC::u16>((v >> 8) | (v << 8));
    }

    struct DNSHeader
    {
        QC::u16 id;
        QC::u16 flags;
        QC::u16 qdcount;
        QC::u16 ancount;
        QC::u16 nscount;
        QC::u16 arcount;
    } __attribute__((packed));

    DNSClient::DNSClient()
        : m_binding(nullptr), m_server{}, m_txid(0), m_active(false),
          m_result(DnsResult::Ignored), m_attempts(0), m_retryMs(0), m_nextRetryMs(0), m_name{}
    {
    }

    DNSClient::~DNSClient()
    {
        reset();
    }

    void DNSClient::releaseBinding()
    {
        if (m_binding)
        {
            Stack::instance().udp()->unbind(m_binding);
            m_binding = nullptr;
        }
    }

    void DNSClient::reset()
    {
        releaseBinding();
        m_active = false;
        m_server.value = 0;
        m_txid = 0;
        m_result = DnsResult::Ignored;
        m_name[0] = '\0';
    }

    const char *DNSClient::failureReason() const
    {
        switch (m_result)
        {
        case DnsResult::NameNotFound:
            return "name not found";
        case DnsResult::ServerError:
            return "server error";
        case DnsResult::Truncated:
            return "reply truncated";
        case DnsResult::NoAddress:
            return "no IPv4 address";
        default:
            return nullptr;
        }
    }

    QC::Status DNSClient::begin(IPv4Address server, const char *name)
    {
        reset();

        if (!name || *name == '\0')
            return QC::Status::InvalidParam;
        if (server.value == 0)
            return QC::Status::InvalidParam;

        const QC::usize nameLen = QC::String::strlen(name);
        if (nameLen > DnsMaxNameLength + (name[nameLen - 1] == '.' ? 1 : 0))
            return QC::Status::InvalidParam;

        m_server = server;
        // Output is filled even before the pool is seeded (Status::Busy).
        (void)QK::Entropy::fillRandom(&m_txid, sizeof(m_txid));
        QC::String::strncpy(m_name, name, sizeof(m_name) - 1);
        m_name[sizeof(m_name) - 1] = '\0';

        m_binding = Stack::instance().udp()->bind(0);
        if (!m_binding)
            return QC::Status::OutOfMemory;

        const QC::Status st = sendQuery(name);
        if (st != QC::Status::Success)
        {
            reset();
            return st;
        }

        m_active = true;
        m_attempts = 1;
        m_retryMs = FirstRetryMs;
        m_nextRetryMs = QK::Time::milliseconds() + m_retryMs;
        return QC::Status::Success;
    }

    QC::Status DNSClient::sendQuery(const char *name)
    {
        // RFC 1035 UDP payload is typically 512 bytes without EDNS.
        QC::u8 buf[512];
        QC::String::memset(buf, 0, sizeof(buf));

        if (sizeof(DNSHeader) + 5 > sizeof(buf))
            return QC::Status::OutOfMemory;

        auto *hdr = reinterpret_cast<DNSHeader *>(buf);
        hdr->id = htons(m_txid);
        // flags: QR=0, RD=1
        hdr->flags = htons(0x0100);
        hdr->qdcount = htons(1);
        hdr->ancount = 0;
        hdr->nscount = 0;
        hdr->arcount = 0;

        QC::usize off = sizeof(DNSHeader);

        // Encode QNAME.
        const char *p = name;
        while (*p)
        {
            // label length
            const char *dot = p;
            while (*dot && *dot != '.')
                ++dot;

            const QC::usize labelLen = static_cast<QC::usize>(dot - p);
            if (labelLen == 0 || labelLen > 63)
                return QC::Status::InvalidParam;
            if (off + 1 + labelLen >= sizeof(buf))
                return QC::Status::OutOfMemory;

            buf[off++] = static_cast<QC::u8>(labelLen);
            for (QC::usize i = 0; i < labelLen; ++i)
                buf[off++] = static_cast<QC::u8>(p[i]);

            p = dot;
            if (*p == '.')
                ++p;
        }

        if (off + 1 + 4 > sizeof(buf))
            return QC::Status::OutOfMemory;

        buf[off++] = 0; // end name

        // QTYPE=A (1), QCLASS=IN (1)
        buf[off++] = 0;
        buf[off++] = 1;
        buf[off++] = 0;
        buf[off++] = 1;

        return Stack::instance().udp()->send(m_server, 53, m_binding->port, buf, off);
    }

    bool DNSClient::poll(IPv4Address *outAddress)
    {
        if (!m_active || !m_binding)
            return false;

        if (m_attempts < MaxAttempts && QK::Time::milliseconds() >= m_nextRetryMs)
        {
            (void)sendQuery(m_name);
            ++m_attempts;
            m_retryMs *= 2;
            m_nextRetryMs = QK::Time::milliseconds() + m_retryMs;
        }

        QC::u8 buf[512];
        IPv4Address src{};
        QC::u16 srcPort = 0;
        bool truncated = false;
        const QC::isize n = Stack::instance().udp()->receive(m_binding, buf, sizeof(buf), &src, &srcPort, &truncated);
        if (n <= 0)
            return false;
        if (src.value != m_server.value || srcPort != 53)
            return false;

        // Treat a datagram too big for the buffer like a server-truncated reply.
        if (truncated)
            buf[2] |= 0x02;

        const DnsResult result = parseDnsResponse(buf, static_cast<QC::usize>(n), m_txid, m_name, outAddress);
        if (result == DnsResult::Ignored)
            return false;

        m_result = result;
        m_active = false;
        releaseBinding();
        return result == DnsResult::Address;
    }

} // namespace QNet
