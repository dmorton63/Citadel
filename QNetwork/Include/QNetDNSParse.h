#pragma once

// DNS response parsing, kept free of the network stack so it can be host tested.
// Namespace: QNet

#include "QNetIP.h"

namespace QNet
{

    // Advances past an RFC 1035 name, which may end in a compression pointer.
    inline bool skipDnsName(const QC::u8 *msg, QC::usize msgLen, QC::usize &offset)
    {
        if (!msg)
            return false;

        QC::usize steps = 0;
        while (offset < msgLen && steps++ < 64)
        {
            const QC::u8 len = msg[offset];
            if (len == 0)
            {
                offset += 1;
                return true;
            }

            // compression pointer: 11xxxxxx xxxxxxxx
            if ((len & 0xC0) == 0xC0)
            {
                if (offset + 2 > msgLen)
                    return false;
                offset += 2;
                return true;
            }

            if (len & 0xC0)
                return false;

            if (offset + 1 + len > msgLen)
                return false;
            offset += 1 + len;
        }

        return false;
    }

    // Returns true with the first IPv4 A record of a successful response to `txid`.
    inline bool parseDnsResponse(const QC::u8 *msg, QC::usize len, QC::u16 txid, IPv4Address *outAddress)
    {
        constexpr QC::usize HeaderSize = 12;
        if (!msg || len < HeaderSize)
            return false;

        auto read16 = [msg](QC::usize at)
        { return static_cast<QC::u16>((msg[at] << 8) | msg[at + 1]); };

        if (read16(0) != txid)
            return false;

        // Must be a response without an error code.
        const QC::u16 flags = read16(2);
        if ((flags & 0x8000) == 0 || (flags & 0x000F) != 0)
            return false;

        const QC::u16 qd = read16(4);
        const QC::u16 an = read16(6);
        QC::usize off = HeaderSize;

        for (QC::u16 i = 0; i < qd; ++i)
        {
            if (!skipDnsName(msg, len, off))
                return false;
            if (off + 4 > len)
                return false;
            off += 4; // type+class
        }

        for (QC::u16 i = 0; i < an; ++i)
        {
            if (!skipDnsName(msg, len, off))
                return false;
            if (off + 10 > len)
                return false;

            const QC::u16 type = read16(off);
            const QC::u16 cls = read16(off + 2);
            const QC::u16 rdlen = read16(off + 8);
            off += 10;

            if (off + rdlen > len)
                return false;

            if (type == 1 && cls == 1 && rdlen == 4)
            {
                if (outAddress)
                {
                    for (int b = 0; b < 4; ++b)
                        outAddress->octets[b] = msg[off + b];
                }
                return true;
            }

            off += rdlen;
        }

        return false;
    }

} // namespace QNet
