#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "QKMemHeap.h"
#include "QKRuntimeRegistries.h"
#include "QNetStack.h"
#include "QNetTCP.h"

// Stand-ins for the heap, port registry and IP layer under TCP.
namespace
{
    struct Segment
    {
        QC::u8 flags;
        QC::u32 seq;
        QC::u32 ack;
        std::string data;
    };

    std::vector<Segment> g_sent;
    std::set<QC::u16> g_ports;
    int g_allocations = 0;

    QC::u32 swap32(QC::u32 v) { return __builtin_bswap32(v); }
    QC::u16 swap16(QC::u16 v) { return __builtin_bswap16(v); }

    template <typename T>
    T &dummy()
    {
        alignas(T) static unsigned char storage[sizeof(T)];
        return *reinterpret_cast<T *>(storage);
    }
}

namespace QK
{
    namespace Memory
    {
        Heap &Heap::instance() { return dummy<Heap>(); }
        void *Heap::allocate(QC::usize size)
        {
            ++g_allocations;
            return std::malloc(size);
        }
        void Heap::free(void *ptr)
        {
            --g_allocations;
            std::free(ptr);
        }
    }

    namespace Runtime
    {
        Registries &Registries::instance() { return dummy<Registries>(); }
        const ProcessRecord *Registries::findProcess(QC::u32) const { return nullptr; }
        QC::u32 Registries::createProcess(const ProcessRecord &seed) { return seed.pid; }
    }
}

namespace QNet
{
    Stack::Stack() : m_ethernet(nullptr), m_ip(&dummy<IP>()), m_tcp(nullptr), m_udp(nullptr) {}
    Stack::~Stack() = default;
    Stack &Stack::instance()
    {
        static Stack stack;
        return stack;
    }
    bool Stack::openManagedPort(Protocol, QC::u16 port, QC::u32) { return g_ports.insert(port).second; }
    bool Stack::closeManagedPort(Protocol, QC::u16 port) { return g_ports.erase(port) != 0; }
    bool Stack::isManagedPortOpen(Protocol, QC::u16 port) const { return g_ports.count(port) != 0; }

    void IP::sendPacket(IPv4Address, QC::u8, const void *payload, QC::usize length)
    {
        const auto *header = static_cast<const TCPHeader *>(payload);
        const QC::usize headerLen = (header->dataOffset >> 4) * 4;
        g_sent.push_back({header->flags, swap32(header->seqNumber), swap32(header->ackNumber),
                          std::string(static_cast<const char *>(payload) + headerLen, length - headerLen)});
    }
}

using namespace QNet;
using namespace QNet::TCPFlags;

static TCP g_tcp;

static IPv4Address peerAddress()
{
    IPv4Address address{};
    address.value = 0x0202000A;
    return address;
}

static QC::u16 checksumOf(const std::vector<QC::u8> &packet, IPv4Address source, IPv4Address destination)
{
    std::vector<QC::u8> bytes(12);
    std::memcpy(bytes.data(), source.octets, 4);
    std::memcpy(bytes.data() + 4, destination.octets, 4);
    bytes[9] = 6;
    bytes[10] = static_cast<QC::u8>(packet.size() >> 8);
    bytes[11] = static_cast<QC::u8>(packet.size());
    bytes.insert(bytes.end(), packet.begin(), packet.end());
    bytes.resize((bytes.size() + 1) & ~std::size_t{1});

    QC::u32 sum = 0;
    for (std::size_t i = 0; i < bytes.size(); i += 2)
        sum += (bytes[i] << 8) | bytes[i + 1];
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<QC::u16>(~sum);
}

static void deliver(QC::u16 peerPort, QC::u16 localPort, QC::u8 flags, QC::u32 seq, QC::u32 ack,
                    const std::string &data = "", bool corrupt = false)
{
    std::vector<QC::u8> packet(sizeof(TCPHeader) + data.size());
    auto *header = reinterpret_cast<TCPHeader *>(packet.data());
    header->sourcePort = swap16(peerPort);
    header->destPort = swap16(localPort);
    header->seqNumber = swap32(seq);
    header->ackNumber = swap32(ack);
    header->dataOffset = 5 << 4;
    header->flags = flags;
    header->window = swap16(8192);
    std::memcpy(packet.data() + sizeof(TCPHeader), data.data(), data.size());
    header->checksum = swap16(checksumOf(packet, peerAddress(), IPv4Address{}));
    if (corrupt)
        packet.back() ^= 1;
    g_tcp.receivePacket(peerAddress(), IPv4Address{}, packet.data(), packet.size());
}

static QC::usize connectionCount()
{
    static TCPConnectionView views[256];
    return g_tcp.copyConnections(views, 256);
}

// Completes a handshake from `peerPort`; returns the server's next sequence.
static QC::u32 handshake(QC::u16 peerPort)
{
    g_sent.clear();
    deliver(peerPort, 80, SYN, 100, 0);
    assert(g_sent.size() == 1 && g_sent[0].flags == (SYN | ACK) && g_sent[0].ack == 101);
    const QC::u32 next = g_sent[0].seq + 1;
    deliver(peerPort, 80, ACK, 101, next);
    return next;
}

static void testListenAndAccept()
{
    TCPConnection *listener = g_tcp.listen(80);
    assert(listener && !g_tcp.listen(80) && g_ports.count(80));

    // Only a bare SYN opens a connection.
    deliver(5000, 80, ACK, 101, 1);
    deliver(5000, 81, SYN, 100, 0);
    assert(connectionCount() == 1);

    // Half-open: a wrong ACK number does not complete it, a repeated SYN is answered.
    g_sent.clear();
    deliver(5000, 80, SYN, 100, 0);
    const QC::u32 iss = g_sent.at(0).seq;
    deliver(5000, 80, ACK, 101, iss + 7);
    deliver(5000, 80, SYN, 100, 0);
    assert(!g_tcp.accept(listener));
    assert(g_sent.size() == 2 && g_sent[1].flags == (SYN | ACK) && g_sent[1].seq == iss);

    // The final ACK may carry data.
    deliver(5000, 80, ACK | PSH, 101, iss + 1, "ping");
    TCPConnection *first = g_tcp.accept(listener);
    assert(first && !g_tcp.accept(listener) && first->remotePort == 5000);
    char buffer[8] = {};
    assert(g_tcp.receive(first, buffer, sizeof(buffer)) == 4 && std::string(buffer, 4) == "ping");

    // A second client is served without re-listening.
    const QC::u32 secondNext = handshake(5001);
    TCPConnection *second = g_tcp.accept(listener);
    assert(second && second != first && second->sendNext == secondNext);

    // Closing the listener aborts unaccepted connections but not accepted ones.
    handshake(5002);
    g_sent.clear();
    g_tcp.close(listener);
    assert(g_sent.size() == 1 && (g_sent[0].flags & RST));
    assert(connectionCount() == 2 && g_ports.count(80));

    g_tcp.drop(first);
    g_tcp.drop(second);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testBacklogAndReset()
{
    TCPConnection *listener = g_tcp.listen(80);
    g_sent.clear();
    for (QC::u16 port = 6000; port < 6000 + TCP::MaxPendingPerListener + 3; ++port)
        deliver(port, 80, SYN, 100, 0);
    assert(g_sent.size() == TCP::MaxPendingPerListener);

    // A reset before accept() frees the slot.
    deliver(6000, 80, RST, 101, 0);
    g_tcp.poll(1000);
    assert(connectionCount() == TCP::MaxPendingPerListener);

    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testActiveCloseIsReaped()
{
    TCPConnection *conn = g_tcp.connect(peerAddress(), 80);
    const QC::u16 port = conn->localPort;
    const QC::u32 next = conn->sendNext;
    deliver(80, port, SYN | ACK, 500, next + 1); // does not acknowledge our SYN
    assert(conn->state == TCPState::SynSent);
    deliver(80, port, SYN | ACK, 500, next);
    assert(conn->state == TCPState::Established);

    assert(g_tcp.send(conn, "data", 4) == 4);
    g_tcp.close(conn);
    g_sent.clear();
    g_tcp.poll(1500);
    g_tcp.poll(2000);
    assert(g_sent.size() >= 1);
    bool sawFin = false;
    for (const Segment &segment : g_sent)
        sawFin |= (segment.flags & FIN) != 0;
    assert(sawFin);

    g_sent.clear();
    g_tcp.poll(3500);
    assert(g_sent.size() >= 1);
    sawFin = false;
    for (const Segment &segment : g_sent)
        sawFin |= (segment.flags & FIN) != 0;
    assert(sawFin);

    // An ACK for the data alone does not acknowledge the FIN.
    deliver(80, port, ACK, 501, next + 4);
    assert(conn->state == TCPState::FinWait1);
    deliver(80, port, ACK, 501, next + 5);
    assert(conn->state == TCPState::FinWait2);

    g_sent.clear();
    deliver(80, port, FIN | ACK, 501, next + 5);
    assert(conn->state == TCPState::TimeWait && g_sent.back().ack == 502);
    deliver(80, port, FIN | ACK, 501, next + 5); // our ACK was lost
    assert(g_sent.size() == 2 && g_sent.back().ack == 502);

    g_tcp.poll(3500);
    assert(connectionCount() == 1);
    g_tcp.poll(3500 + TCP::ReleaseTimeoutMs);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testPassiveCloseIsReaped()
{
    TCPConnection *listener = g_tcp.listen(80);
    const QC::u32 next = handshake(5000);
    TCPConnection *conn = g_tcp.accept(listener);
    deliver(5000, 80, FIN | ACK, 101, next);
    assert(conn->state == TCPState::CloseWait);

    g_tcp.close(conn);
    g_tcp.close(conn); // a repeated close is ignored
    deliver(5000, 80, ACK, 102, next);
    assert(conn->state == TCPState::LastAck);
    deliver(5000, 80, ACK, 102, next + 1);
    g_tcp.poll(2000);
    assert(connectionCount() == 1);
    g_tcp.close(conn); // stale pointer: ignored

    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testSegmentation()
{
    TCPConnection *listener = g_tcp.listen(80);
    TCPConnection *conn = g_tcp.connect(peerAddress(), 80);
    const QC::u16 port = conn->localPort;
    const QC::u32 initial = conn->sendNext;

    deliver(80, port, SYN | ACK, 500, initial);
    assert(conn->state == TCPState::Established);

    std::string data(3000, 'x');
    g_sent.clear();
    assert(g_tcp.send(conn, data.data(), data.size()) == 3000);
    assert(g_sent.size() == 1 && g_sent.back().data.size() == 1460);
    assert(g_tcp.send(conn, data.data(), data.size()) == 3000);
    assert(conn->sendCount == 4540);

    deliver(80, port, ACK, 501, initial + 1460);
    assert(g_sent.size() >= 2);
    assert(g_sent.back().data.size() == 1460);

    g_tcp.drop(conn);
    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testSendQueue()
{
    TCPConnection *listener = g_tcp.listen(80);
    TCPConnection *conn = g_tcp.connect(peerAddress(), 80);
    const QC::u16 port = conn->localPort;
    const QC::u32 initial = conn->sendNext;

    deliver(80, port, SYN | ACK, 500, initial);
    assert(conn->state == TCPState::Established);

    std::string fill(8192, 'q');
    assert(g_tcp.send(conn, fill.data(), fill.size()) == 8192);
    assert(conn->txInFlightLen == 1460);
    assert(conn->sendCount == 6732);
    assert(g_tcp.send(conn, fill.data(), fill.size()) == 1460);
    assert(conn->sendCount == 8192);
    char extra = 'z';
    assert(g_tcp.send(conn, &extra, 1) == 0);

    g_tcp.drop(conn);
    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testReceiveWindow()
{
    TCPConnection *listener = g_tcp.listen(80);
    const QC::u32 next = handshake(5000);
    TCPConnection *conn = g_tcp.accept(listener);

    std::string fill(8192, 'a');
    g_sent.clear();
    deliver(5000, 80, ACK | PSH, 101, next, fill);
    assert(conn->recvCount == 8192);
    assert(conn->recvWindow == 0);
    const QC::u32 fullNext = conn->recvNext;

    deliver(5000, 80, ACK | PSH, fullNext, next, "x");
    assert(conn->recvCount == 8192);
    assert(conn->recvNext == fullNext);
    assert(g_sent.back().flags == ACK);

    char drained[8192] = {};
    assert(g_tcp.receive(conn, drained, sizeof(drained)) == 8192);
    assert(conn->recvWindow == 8192);
    deliver(5000, 80, ACK | PSH, fullNext, next, "ok");
    assert(conn->recvNext == fullNext + 2);
    char tail[8] = {};
    assert(g_tcp.receive(conn, tail, sizeof(tail)) == 2);
    assert(std::string(tail, 2) == "ok");
    char eof[8] = {};
    deliver(5000, 80, FIN | ACK, fullNext + 2, next);
    assert(g_tcp.receive(conn, eof, sizeof(eof)) == 0);
    conn->state = TCPState::Closed;
    assert(g_tcp.receive(conn, eof, sizeof(eof)) == -2);

    g_tcp.drop(conn);
    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

static void testCorruptAndForgedSegments()
{
    TCPConnection *listener = g_tcp.listen(80);
    g_sent.clear();
    deliver(5000, 80, SYN, 100, 0, "", true);
    assert(g_sent.empty() && connectionCount() == 1);

    const QC::u32 next = handshake(5000);
    TCPConnection *conn = g_tcp.accept(listener);
    g_sent.clear();
    deliver(5000, 80, ACK | PSH, 101, next, "odd", true);
    char byte;
    assert(g_sent.empty() && g_tcp.receive(conn, &byte, 1) == 0);

    const QC::u32 sendUnacked = conn->sendUnacked;
    deliver(5000, 80, ACK | PSH, 102, next + 10000, "bad");
    assert(g_tcp.receive(conn, &byte, 1) == 0);
    deliver(5000, 80, ACK, 101, next + 10000);
    assert(conn->sendUnacked == sendUnacked);
    deliver(5000, 80, ACK | PSH, 101, next, "good");
    char good[8] = {};
    assert(g_tcp.receive(conn, good, sizeof(good)) == 4);
    assert(std::string(good, 4) == "good");

    // Far outside the window: ignored. Inside it but inexact: challenged.
    g_sent.clear();
    const QC::u32 recvNext = conn->recvNext;
    deliver(5000, 80, RST, recvNext + conn->recvWindow, 0);
    deliver(5000, 80, RST, recvNext - 1, 0);
    assert(g_sent.empty() && conn->state == TCPState::Established);
    deliver(5000, 80, RST, recvNext + 1, 0);
    assert(g_sent.size() == 1 && g_sent[0].flags == ACK && g_sent[0].ack == recvNext);
    assert(conn->state == TCPState::Established);
    deliver(5000, 80, RST, recvNext, 0);
    assert(conn->state == TCPState::Closed);

    // Before the handshake completes, only the acknowledgement proves the sender.
    TCPConnection *out = g_tcp.connect(peerAddress(), 80);
    deliver(80, out->localPort, RST, 0, 0);
    deliver(80, out->localPort, RST | ACK, 0, out->sendNext + 1);
    assert(out->state == TCPState::SynSent);
    deliver(80, out->localPort, RST | ACK, 0, out->sendNext);
    assert(out->state == TCPState::Closed);

    g_tcp.drop(out);
    g_tcp.drop(conn);
    g_tcp.close(listener);
    assert(connectionCount() == 0 && g_ports.empty() && g_allocations == 0);
}

int main()
{
    testSendQueue();
    testSegmentation();
    testReceiveWindow();
    testCorruptAndForgedSegments();
    testListenAndAccept();
    testBacklogAndReset();
    testActiveCloseIsReaped();
    testPassiveCloseIsReaped();
    std::cout << "TCP listener and close lifecycle tests passed\n";
    return 0;
}
