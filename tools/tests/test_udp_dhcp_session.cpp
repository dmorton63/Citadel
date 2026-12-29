#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

#include "QNetUDP.h"

int main()
{
    assert(QNet::isDhcpReplyDatagram(67, 68));
    assert(!QNet::isDhcpReplyDatagram(68, 67));
    assert(!QNet::isDhcpReplyDatagram(53, 49152));
    assert(!QNet::isDhcpReplyDatagram(67, 67));
    std::cout << "UDP DHCP reply session tests passed\n";
    return 0;
}
