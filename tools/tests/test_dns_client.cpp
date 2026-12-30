#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <deque>
#include <iostream>
#include <vector>

#include "QKEntropy.h"
#include "QKTime.h"
#include "QNetDNS.h"
#include "QNetStack.h"
#include "QNetUDP.h"

// Stand-ins for the clock, random source and UDP layer under DNSClient.
namespace
{
    constexpr QC::u16 Txid = 0xBEEF;

    struct Datagram
    {
        QC::u32 source;
        QC::u16 port;
        std::vector<QC::u8> data;
    };

    QC::u64 g_now = 1000;
    int g_sent = 0;
    int g_bound = 0;
    std::deque<Datagram> g_inbound;
    QNet::UDPBinding g_binding{};
}

namespace QK
{
    QC::u64 Time::milliseconds() { return g_now; }

    QC::Status Entropy::fillRandom(void *out, QC::usize size)
    {
        assert(size == sizeof(Txid));
        std::memcpy(out, &Txid, size);
        return QC::Status::Success;
    }
}

namespace QNet
{
    Stack::Stack() : m_ethernet(nullptr), m_ip(nullptr), m_tcp(nullptr), m_udp(nullptr)
    {
        static UDP udp;
        m_udp = &udp;
    }
    Stack::~Stack() = default;
    Stack &Stack::instance()
    {
        static Stack stack;
        return stack;
    }

    UDP::UDP() : m_bindings{} {}
    UDP::~UDP() = default;
    UDPBinding *UDP::bind(QC::u16)
    {
        ++g_bound;
        return &g_binding;
    }
    void UDP::unbind(UDPBinding *) { --g_bound; }
    QC::Status UDP::send(IPv4Address, QC::u16, QC::u16, const void *data, QC::usize)
    {
        const auto *bytes = static_cast<const QC::u8 *>(data);
        assert(bytes[0] == (Txid >> 8) && bytes[1] == (Txid & 0xFF));
        ++g_sent;
        return QC::Status::Success;
    }
    QC::isize UDP::receive(UDPBinding *, void *buffer, QC::usize length,
                           IPv4Address *source, QC::u16 *sourcePort, bool *truncated)
    {
        *truncated = false;
        if (g_inbound.empty())
            return 0;
        const Datagram next = g_inbound.front();
        g_inbound.pop_front();
        assert(next.data.size() <= length);
        std::memcpy(buffer, next.data.data(), next.data.size());
        source->value = next.source;
        *sourcePort = next.port;
        return static_cast<QC::isize>(next.data.size());
    }
}

int main()
{
    QNet::IPv4Address server{};
    server.value = 0x0302000A;

    // "a.io" -> 1.2.3.4
    const std::vector<QC::u8> answer = {
        0xBE, 0xEF, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0,
        1, 'a', 2, 'i', 'o', 0, 0, 1, 0, 1,
        0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 1, 2, 3, 4};

    {
        QNet::DNSClient client;
        QNet::IPv4Address out{};
        assert(client.begin(server, "a.io") == QC::Status::Success && g_sent == 1);

        // Only the queried server, on port 53, may answer.
        g_inbound = {{server.value + 1, 53, answer}, {server.value, 54, answer}};
        assert(!client.poll(&out));
        assert(!client.poll(&out));
        assert(g_inbound.empty() && out.value == 0 && !client.failureReason());

        g_inbound = {{server.value, 53, answer}};
        assert(client.poll(&out) && out.octets[0] == 1 && out.octets[3] == 4);
        assert(g_bound == 0); // released as soon as the answer arrives
    }
    assert(g_bound == 0);

    // Unanswered queries are sent three times: at 0, 1 and 3 seconds.
    g_sent = 0;
    QNet::DNSClient client;
    QNet::IPv4Address out{};
    const QC::u64 start = g_now;
    assert(client.begin(server, "a.io") == QC::Status::Success);
    const QC::u64 times[] = {999, 1000, 2999, 3000, 60000};
    const int sent[] = {1, 2, 2, 3, 3};
    for (int i = 0; i < 5; ++i)
    {
        g_now = start + times[i];
        assert(!client.poll(&out));
        assert(g_sent == sent[i]);
    }

    std::cout << "DNS client tests passed\n";
    return 0;
}
