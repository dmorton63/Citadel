#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstddef>
#include <cstring>
#include <deque>
#include <iostream>
#include <vector>

#include "QKAppNet.h"
#include "QKMemHeap.h"
#include "QKSyscallABI.h"
#include "QNetSocket.h"
#include "QNetStack.h"
#include "QNetUDP.h"
#include "QKRuntimeRegistries.h"

namespace
{
    struct Datagram
    {
        QC::u32 source;
        QC::u16 port;
        std::vector<QC::u8> payload;
    };
    std::deque<Datagram> g_inbound;
    QNet::UDPBinding g_binding{};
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
    bool Stack::openManagedPort(Protocol, QC::u16, QC::u32) { return true; }
    bool Stack::closeManagedPort(Protocol, QC::u16) { return true; }
    bool Stack::isManagedPortOpen(Protocol, QC::u16) const { return true; }
    void Stack::initialize() {}

    UDP::UDP() : m_bindings{} {}
    UDP::~UDP() = default;
    UDPBinding *UDP::bind(QC::u16 port)
    {
        g_binding.port = port;
        g_binding.active = true;
        g_binding.recvQueue = nullptr;
        g_binding.queued = 0;
        return &g_binding;
    }
    void UDP::unbind(UDPBinding *binding)
    {
        binding->active = false;
        g_inbound.clear();
    }
    QC::Status UDP::send(IPv4Address, QC::u16, QC::u16, const void *, QC::usize)
    {
        return QC::Status::Success;
    }
    QC::isize UDP::receive(UDPBinding *, void *buffer, QC::usize length,
                           IPv4Address *source, QC::u16 *sourcePort, bool *truncated)
    {
        if (truncated)
            *truncated = false;
        if (g_inbound.empty())
            return 0;
        const Datagram next = g_inbound.front();
        g_inbound.pop_front();
        if (truncated)
            *truncated = next.payload.size() > length;
        const QC::usize count = next.payload.size() < length
                                    ? next.payload.size()
                                    : length;
        if (buffer)
            std::memcpy(buffer, next.payload.data(), count);
        source->value = next.source;
        *sourcePort = next.port;
        return static_cast<QC::isize>(count);
    }

    TCPConnection *TCP::connect(IPv4Address, QC::u16) { return nullptr; }
    TCPConnection *TCP::listen(QC::u16) { return nullptr; }
    TCPConnection *TCP::accept(TCPConnection *) { return nullptr; }
    QC::isize TCP::send(TCPConnection *, const void *, QC::usize) { return -1; }
    QC::isize TCP::receive(TCPConnection *, void *, QC::usize) { return -1; }
    void TCP::close(TCPConnection *) {}
}

namespace QK::Memory
{
    Heap &Heap::instance()
    {
        alignas(Heap) static unsigned char storage[sizeof(Heap)];
        return *reinterpret_cast<Heap *>(storage);
    }
    void *Heap::allocate(QC::usize size) { return std::malloc(size); }
    void Heap::free(void *ptr) { std::free(ptr); }
}

int main()
{
    static_assert(sizeof(QK::Syscall::NetRecvMetadata) == 16);
    static_assert(offsetof(QK::Syscall::NetRecvMetadata, sourceIp) == 8);
    static_assert(offsetof(QK::Syscall::NetRecvMetadata, sourcePort) == 12);
    static_assert(offsetof(QK::Syscall::NetRecvMetadata, truncated) == 14);
    const QK::Syscall::NetRecvMetadata metadata =
        QK::Syscall::makeNetRecvMetadata(3, 0x0202000A, 53, true);
    assert(metadata.received == 3);
    assert(metadata.sourceIp == 0x0202000A);
    assert(metadata.sourcePort == 53);
    assert(metadata.truncated == 1);

    auto &net = QK::App::NetManager::instance();
    QC::u64 handle = 0;
    assert(net.create(42, QNet::SocketType::Datagram, handle) == QC::Status::Success);

    QNet::SocketAddress bind{};
    bind.port = 7001;
    assert(net.bind(42, handle, bind) == QC::Status::Success);

    g_inbound.push_back({0x0202000A, 53, {1, 2, 3, 4}});
    QC::u8 buf[3] = {};
    QC::usize received = 0;
    QNet::SocketAddress source{};
    bool truncated = false;
    assert(net.recv(42, handle, buf, sizeof(buf), received, source, truncated) ==
           QC::Status::Success);
    assert(received == 3);
    assert(buf[0] == 1 && buf[1] == 2 && buf[2] == 3);
    assert(source.address.value == 0x0202000A);
    assert(source.port == 53);
    assert(truncated);

    assert(net.close(42, handle) == QC::Status::Success);
    assert(net.close(42, handle) == QC::Status::NotFound);
    assert(net.closeForOwner(42) == QC::Status::NotFound);

    std::cout << "Application UDP receive metadata tests passed\n";
    return 0;
}
