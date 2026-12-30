#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <iostream>

#include "QNetDNSParse.h"

int main()
{
    // Response for example.com: a CNAME followed by an A record, both using
    // compression pointers.
    const QC::u8 response[] = {
        0x12, 0x34, 0x81, 0x80, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00,
        0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0x03, 'c', 'o', 'm', 0x00,
        0x00, 0x01, 0x00, 0x01,
        0xC0, 0x0C, 0x00, 0x05, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x02,
        0xC0, 0x0C,
        0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x04,
        93, 184, 216, 34};

    QNet::IPv4Address address{};
    assert(QNet::parseDnsResponse(response, sizeof(response), 0x1234, &address));
    assert(address.octets[0] == 93 && address.octets[1] == 184 &&
           address.octets[2] == 216 && address.octets[3] == 34);

    assert(!QNet::parseDnsResponse(response, sizeof(response), 0x4321, &address));

    for (QC::usize len = 0; len < sizeof(response); ++len)
        assert(!QNet::parseDnsResponse(response, len, 0x1234, &address));

    QC::u8 altered[sizeof(response)];
    std::memcpy(altered, response, sizeof(response));
    altered[3] = 0x83; // NXDOMAIN
    assert(!QNet::parseDnsResponse(altered, sizeof(altered), 0x1234, &address));

    std::memcpy(altered, response, sizeof(response));
    altered[2] = 0x01; // query, not a response
    assert(!QNet::parseDnsResponse(altered, sizeof(altered), 0x1234, &address));

    std::cout << "DNS response parser tests passed\n";
    return 0;
}
