#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

#include "QKAppNet.h"

int main()
{
    auto& net = QK::App::NetManager::instance();
    QC::u64 handle = 123;
    assert(net.create(7, QNet::SocketType::Stream, handle) == QC::Status::NotSupported);
    assert(handle == 0);
    handle = 123;
    assert(net.create(8, QNet::SocketType::Datagram, handle) == QC::Status::NotSupported);
    assert(handle == 0);
    assert(net.create(0, QNet::SocketType::Stream, handle) == QC::Status::InvalidParam);
    assert(net.create(7, QNet::SocketType::Raw, handle) == QC::Status::InvalidParam);
    QNet::SocketAddress address{};
    address.port = 8080;
    assert(net.bind(7, 1, address) == QC::Status::NotFound);
    assert(net.connect(7, 1, address) == QC::Status::NotFound);
    assert(net.listen(7, 1, 1) == QC::Status::NotFound);
    assert(net.close(7, 1) == QC::Status::NotFound);
    assert(net.closeForOwner(7) == QC::Status::NotFound);
    std::cout << "Application network fail-closed tests passed\n";
    return 0;
}
