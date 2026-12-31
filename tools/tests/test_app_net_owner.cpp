#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

#include "QKAppNet.h"

namespace
{
    bool findOwnedByTest(const QK::App::NetManager&, QC::u32, QC::u64)
    {
        return false;
    }
}

int main()
{
    auto& net = QK::App::NetManager::instance();
    QC::u64 streamHandle = 0;
    QC::u64 wrongOwnerHandle = 0;
    assert(net.create(7, QNet::SocketType::Stream, streamHandle) == QC::Status::Success);
    assert(net.create(8, QNet::SocketType::Datagram, wrongOwnerHandle) == QC::Status::Success);

    QNet::SocketAddress address{};
    address.address.value = 0;
    address.port = 8080;

    assert(net.bind(8, streamHandle, address) == QC::Status::InvalidParam);
    assert(net.bind(7, streamHandle, address) == QC::Status::Success);
    QC::u8 byte = 0xAA;
    QC::usize sent = 0;
    assert(net.send(8, streamHandle, &byte, 1, sent) == QC::Status::InvalidParam);
    QC::u8 receivedByte = 0;
    QC::usize received = 0;
    assert(net.recv(8, streamHandle, &receivedByte, 1, received) == QC::Status::InvalidParam);
    assert(net.send(7, streamHandle, &byte, 1, sent) == QC::Status::Success);
    assert(sent == 1);
    QNet::SocketAddress source{};
    bool truncated = false;
    received = 99;
    assert(net.recv(7, streamHandle, &receivedByte, 1, received, source, truncated) ==
           QC::Status::Success);
    assert(received == 0);
    assert(source.address.value == 0);
    assert(source.port == 0);
    assert(!truncated);
    assert(net.close(8, streamHandle) == QC::Status::InvalidParam);
    assert(net.close(7, streamHandle) == QC::Status::Success);
    assert(net.close(7, streamHandle) == QC::Status::NotFound);

    assert(net.closeForOwner(8) == QC::Status::Success);
    assert(net.closeForOwner(8) == QC::Status::NotFound);

    std::cout << "Application network owner tests passed\n";
    return 0;
}
