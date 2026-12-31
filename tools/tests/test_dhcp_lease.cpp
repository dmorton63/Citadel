#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <deque>
#include <iostream>
#include <vector>

#include "QNetDHCP.h"
#include "QNetEthernet.h"
#include "QNetStack.h"
#include "QNetUDP.h"

namespace
{
    struct Sent
    {
        QC::u32 destination;
        std::vector<QC::u8> payload;
    };
    std::vector<Sent> g_sent;
    std::deque<std::vector<QC::u8>> g_inbound;
    QNet::UDPBinding g_binding{};
}

namespace QNet
{
    Stack::Stack() : m_ethernet(nullptr), m_ip(nullptr), m_tcp(nullptr), m_udp(nullptr)
    {
        static Ethernet ethernet;
        static IP ip;
        static UDP udp;
        m_ethernet = &ethernet;
        m_ip = &ip;
        m_udp = &udp;
    }
    Stack::~Stack() = default;
    Stack &Stack::instance()
    {
        static Stack stack;
        return stack;
    }

    Ethernet::Ethernet() : m_mac{{0x52, 0x54, 0, 0x12, 0x34, 0x56}} {}
    Ethernet::~Ethernet() = default;
    IP::IP() : m_address{}, m_subnetMask{}, m_gateway{}, m_dnsServer{} {}
    IP::~IP() = default;

    UDP::UDP() : m_bindings{} {}
    UDP::~UDP() = default;
    UDPBinding *UDP::bind(QC::u16 port)
    {
        if (g_binding.active)
            return nullptr;
        g_binding.port = port;
        g_binding.active = true;
        return &g_binding;
    }
    void UDP::unbind(UDPBinding *binding)
    {
        binding->active = false;
        g_inbound.clear();
    }
    QC::Status UDP::send(IPv4Address destination, QC::u16, QC::u16, const void *data, QC::usize length)
    {
        const auto *bytes = static_cast<const QC::u8 *>(data);
        g_sent.push_back({destination.value, std::vector<QC::u8>(bytes, bytes + length)});
        return QC::Status::Success;
    }
    QC::isize UDP::receive(UDPBinding *, void *buffer, QC::usize length,
                           IPv4Address *, QC::u16 *, bool *)
    {
        if (g_inbound.empty())
            return 0;
        const std::vector<QC::u8> next = g_inbound.front();
        g_inbound.pop_front();
        assert(next.size() <= length);
        std::memcpy(buffer, next.data(), next.size());
        return static_cast<QC::isize>(next.size());
    }
}

namespace
{
    using Event = QNet::DHCPv4LeaseKeeper::Event;

    constexpr QC::u8 kOffer = 2, kRequest = 3, kAck = 5, kNak = 6;
    constexpr QC::u32 kServer = 0x0202000Au;
    constexpr QC::u32 kAddress = 0x0F02000Au;
    constexpr QC::u64 kLeaseMs = 1000 * 1000;

    QC::u64 g_now = 0;

    QNet::IPv4Address address(QC::u32 value)
    {
        QNet::IPv4Address result{};
        result.value = value;
        return result;
    }

    QNet::DHCPv4LeaseKeeper &keeper() { return QNet::DHCPv4LeaseKeeper::instance(); }
    QC::u32 currentAddress() { return QNet::Stack::instance().ip()->address().value; }

    Event pollAt(QC::u64 nowMs)
    {
        g_now = nowMs;
        return keeper().poll(g_now);
    }

    // Applies a 1000 s lease and returns the time it was stamped.
    QC::u64 adopt()
    {
        keeper().stop();
        g_sent.clear();
        QNet::DHCPv4Lease lease{};
        lease.address = address(kAddress);
        lease.serverId = address(kServer);
        lease.leaseTimeSec = 1000;
        QNet::Stack::instance().ip()->setAddress(lease.address);
        keeper().adopt(lease);
        g_now += kLeaseMs * 2;
        assert(pollAt(g_now) == Event::None);
        return g_now;
    }

    bool hasOption(const std::vector<QC::u8> &packet, QC::u8 code)
    {
        for (size_t i = 240; i + 1 < packet.size() && packet[i] != 255; i += 2 + packet[i + 1])
        {
            if (packet[i] == code)
                return true;
        }
        return false;
    }

    void reply(QC::u8 type)
    {
        std::vector<QC::u8> packet(240, 0);
        packet[0] = 2;
        packet[1] = 1;
        packet[2] = 6;
        std::memcpy(&packet[4], &g_sent.back().payload[4], 4);   // xid
        std::memcpy(&packet[28], &g_sent.back().payload[28], 6); // chaddr
        if (type != kNak)
            std::memcpy(&packet[16], &kAddress, 4);
        const QC::u8 cookie[] = {99, 130, 83, 99};
        std::memcpy(&packet[236], cookie, 4);
        const QC::u8 options[] = {53, 1, type, 54, 4, 10, 0, 2, 2, 51, 4, 0, 0, 0x03, 0xE8, 255};
        packet.insert(packet.end(), options, options + sizeof(options));
        g_inbound.push_back(packet);
    }

    void renewsByUnicastAtHalfLease()
    {
        const QC::u64 start = adopt();
        pollAt(start + kLeaseMs / 2 - 100);
        assert(g_sent.empty() && !g_binding.active);

        pollAt(start + kLeaseMs / 2);
        assert(g_sent.size() == 1 && g_sent[0].destination == kServer);
        QC::u32 ciaddr = 0;
        std::memcpy(&ciaddr, &g_sent[0].payload[12], 4);
        assert(ciaddr == kAddress && g_sent[0].payload[242] == kRequest);
        assert(!hasOption(g_sent[0].payload, 50) && !hasOption(g_sent[0].payload, 54));

        reply(kOffer); // only an ACK or NAK answers a renewal
        assert(pollAt(g_now + 10) == Event::None);
        reply(kAck);
        assert(pollAt(g_now + 10) == Event::Renewed);
        assert(!g_binding.active && currentAddress() == kAddress);

        const QC::u64 renewed = pollAt(g_now + 10) == Event::None ? g_now : 0;
        g_sent.clear();
        pollAt(renewed + kLeaseMs / 2 - 100);
        assert(g_sent.empty());
        pollAt(renewed + kLeaseMs / 2);
        assert(g_sent.size() == 1);
    }

    void rebindsThenExpiresAndRediscovers()
    {
        const QC::u64 start = adopt();
        pollAt(start + kLeaseMs / 8 * 7);
        assert(g_sent.size() == 1 && g_sent[0].destination == 0xFFFFFFFFu);
        pollAt(g_now + 5000);
        assert(!g_binding.active);

        assert(pollAt(start + kLeaseMs) == Event::Lost);
        assert(currentAddress() == 0);
        g_sent.clear();
        pollAt(g_now + 1000);
        assert(g_sent.size() == 1 && g_sent[0].payload[242] == 1); // DISCOVER

        reply(kOffer);
        pollAt(g_now + 10);
        reply(kAck);
        assert(pollAt(g_now + 10) == Event::Renewed);
        assert(currentAddress() == kAddress);
    }

    void nakDropsAddress()
    {
        const QC::u64 start = adopt();
        pollAt(start + kLeaseMs / 2);
        reply(kNak);
        assert(pollAt(g_now + 10) == Event::Lost);
        assert(currentAddress() == 0 && !g_binding.active);
    }

    void manualAddressStopsRenewal()
    {
        const QC::u64 start = adopt();
        QNet::Stack::instance().ip()->setAddress(address(0x6302000Au));
        pollAt(start + kLeaseMs / 2);
        pollAt(start + kLeaseMs);
        assert(g_sent.empty() && currentAddress() == 0x6302000Au);
    }

    void reportsTimeLeft()
    {
        const QC::u64 start = adopt();
        pollAt(start + 400 * 1000);
        QNet::DHCPv4LeaseKeeper::Status status{};
        assert(keeper().status(status));
        assert(status.server.value == kServer && status.remainingSec == 600 && !status.lost);

        pollAt(start + kLeaseMs);
        assert(keeper().status(status) && status.lost && status.remainingSec == 0);
        keeper().stop();
        assert(!keeper().status(status));
    }
}

int main()
{
    renewsByUnicastAtHalfLease();
    rebindsThenExpiresAndRediscovers();
    nakDropsAddress();
    manualAddressStopsRenewal();
    reportsTimeLeft();
    std::cout << "dhcp lease tests passed\n";
    return 0;
}
