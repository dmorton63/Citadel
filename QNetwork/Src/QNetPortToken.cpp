#include "QKSecurityCenter.h"

namespace QK
{
    bool SecurityCenter::parseNetworkOpenPortScope(const char *scope,
                                                    NetworkPortProtocol &outProtocol,
                                                    QC::u16 &outPort)
    {
        outProtocol = NetworkPortProtocol::Unknown;
        outPort = 0;
        if (!scope)
            return false;

        NetworkPortProtocol protocol = NetworkPortProtocol::Unknown;
        if (scope[0] == 'T' && scope[1] == 'C' && scope[2] == 'P' && scope[3] == ':')
            protocol = NetworkPortProtocol::TCP;
        else if (scope[0] == 'U' && scope[1] == 'D' && scope[2] == 'P' && scope[3] == ':')
            protocol = NetworkPortProtocol::UDP;
        else
            return false;

        const char *portText = scope + 4;
        if (*portText < '0' || *portText > '9')
            return false;
        QC::u32 port = 0;
        for (const char *p = portText; *p; ++p)
        {
            if (*p < '0' || *p > '9')
                return false;
            port = port * 10u + static_cast<QC::u32>(*p - '0');
            if (port > 65535u)
                return false;
        }
        if (port == 0)
            return false;
        outProtocol = protocol;
        outPort = static_cast<QC::u16>(port);
        return true;
    }

    bool SecurityCenter::validateNetworkOpenPortToken(const NetworkCapabilityToken &token,
                                                       NetworkPortProtocol requestedProtocol,
                                                       QC::u16 requestedPort,
                                                       QC::u32 requesterPid,
                                                       QC::u64 nowMs)
    {
        if (requestedProtocol == NetworkPortProtocol::Unknown || requestedPort == 0 || requesterPid == 0)
            return false;
        constexpr char type[] = "Network.OpenPort";
        for (QC::usize i = 0; i < sizeof(type); ++i)
        {
            if (token.type[i] != type[i])
                return false;
        }
        bool scopeTerminated = false;
        for (QC::usize i = 0; i < sizeof(token.scope); ++i)
        {
            if (token.scope[i] == '\0')
            {
                scopeTerminated = true;
                break;
            }
        }
        if (!scopeTerminated || token.issuedToPid != requesterPid)
            return false;
        bool idHasValue = false;
        for (QC::usize i = 0; i < sizeof(token.id); ++i)
            idHasValue = idHasValue || token.id[i] != 0;
        if (!idHasValue)
            return false;
        if (token.hasExpiration && (token.expiresAtMs == 0 || nowMs >= token.expiresAtMs))
            return false;
        NetworkPortProtocol scopeProtocol = NetworkPortProtocol::Unknown;
        QC::u16 scopePort = 0;
        return parseNetworkOpenPortScope(token.scope, scopeProtocol, scopePort) &&
               scopeProtocol == requestedProtocol && scopePort == requestedPort;
    }
}
