#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

#include "QNetUDP.h"

using QNet::UdpSessionTable;

static void testSessionExpiry()
{
    static UdpSessionTable sessions;
    QNet::IPv4Address server{};
    server.value = 0x0100000A;

    sessions.note(server, 53, 49152, 0);
    assert(sessions.accept(server, 53, 49152, UdpSessionTable::TimeoutMs));
    assert(!sessions.accept(server, 54, 49152, UdpSessionTable::TimeoutMs));
    assert(!sessions.accept(server, 53, 49153, UdpSessionTable::TimeoutMs));

    // The accepted reply above refreshed the flow.
    assert(sessions.accept(server, 53, 49152, 2 * UdpSessionTable::TimeoutMs));
    assert(!sessions.accept(server, 53, 49152, 3 * UdpSessionTable::TimeoutMs + 1));

    // A full table evicts the least recently used flow.
    sessions.reset();
    for (QC::u16 port = 0; port <= UdpSessionTable::Capacity; ++port)
        sessions.note(server, 53, static_cast<QC::u16>(1000 + port), port);
    assert(!sessions.accept(server, 53, 1000, 300));
    assert(sessions.accept(server, 53, 1001, 300));
}

static void testQueueLimitAndTruncation()
{
    QNet::UDPBinding binding{};
    QNet::UDPBinding::Datagram datagrams[QNet::UdpMaxQueuedDatagrams + 1]{};
    for (QC::usize i = 0; i < QNet::UdpMaxQueuedDatagrams; ++i)
        assert(QNet::enqueueDatagram(binding, &datagrams[i]));
    assert(!QNet::enqueueDatagram(binding, &datagrams[QNet::UdpMaxQueuedDatagrams]));

    // Arrival order is kept, and reading makes room again.
    assert(QNet::dequeueDatagram(binding) == &datagrams[0]);
    assert(QNet::enqueueDatagram(binding, &datagrams[0]));
    for (QC::usize i = 1; i < QNet::UdpMaxQueuedDatagrams; ++i)
        assert(QNet::dequeueDatagram(binding) == &datagrams[i]);
    assert(QNet::dequeueDatagram(binding) == &datagrams[0]);
    assert(!QNet::dequeueDatagram(binding) && binding.queued == 0);

    QC::u8 payload[4] = {1, 2, 3, 4};
    QNet::UDPBinding::Datagram datagram{};
    datagram.data = payload;
    datagram.length = sizeof(payload);
    QC::u8 out[4] = {};
    bool truncated = false;
    datagram.source.value = 0x0202000A;
    datagram.sourcePort = 53;
    assert(datagram.source.value == 0x0202000A);
    assert(datagram.sourcePort == 53);
    assert(QNet::copyDatagram(datagram, out, 3, &truncated) == 3 && truncated && out[3] == 0);
    assert(QNet::copyDatagram(datagram, out, 4, &truncated) == 4 && !truncated && out[3] == 4);
}

int main()
{
    assert(QNet::isDhcpReplyDatagram(67, 68));
    assert(!QNet::isDhcpReplyDatagram(68, 67));
    assert(!QNet::isDhcpReplyDatagram(53, 49152));
    assert(!QNet::isDhcpReplyDatagram(67, 67));
    testSessionExpiry();
    testQueueLimitAndTruncation();
    std::cout << "UDP session and receive queue tests passed\n";
    return 0;
}
