#ifdef NDEBUG
#undef NDEBUG
#endif

#include "QKSecurityCenter.h"
#include <cassert>
#include <cstring>

int main()
{
    using SC = QK::SecurityCenter;
    using Protocol = SC::NetworkPortProtocol;
    SC::NetworkCapabilityToken token{};
    token.id[0] = 1;
    std::strcpy(token.type, "Network.OpenPort");
    std::strcpy(token.scope, "TCP:443");
    token.issuedToPid = 7;
    assert(SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::UDP, 443, 7, 10));
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 444, 7, 10));
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 8, 10));

    token.hasExpiration = true;
    token.expiresAtMs = 10;
    assert(SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 9));
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    token.hasExpiration = false;

    std::memset(token.scope, '0', sizeof(token.scope));
    std::memcpy(token.scope, "TCP:", 4);
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    std::strcpy(token.scope, "TCP:65536");
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    std::strcpy(token.scope, "TCP:0");
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    std::strcpy(token.scope, "TCP:443x");
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
    std::strcpy(token.scope, "TCP:443");
    std::memset(token.type, 'x', sizeof(token.type));
    assert(!SC::validateNetworkOpenPortToken(token, Protocol::TCP, 443, 7, 10));
}
