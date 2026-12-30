#pragma once

// DNS response parsing, kept free of the network stack so it can be host tested.
// Namespace: QNet

#include "QNetIP.h"

namespace QNet
{

    // Longest dotted name that fits the 255-octet wire limit, without a trailing dot.
    constexpr QC::usize DnsMaxNameLength = 253;

    enum class DnsResult : QC::u8
    {
        Ignored, // not a well-formed reply to this query; keep waiting
        Address,
        NameNotFound,
        ServerError,
        Truncated,
        NoAddress
    };

    // Reads an RFC 1035 name as dotted text and advances `offset` past it.
    // Compression pointers must point strictly backwards, so they cannot loop.
    inline bool readDnsName(const QC::u8 *msg, QC::usize msgLen, QC::usize &offset,
                            char (&out)[DnsMaxNameLength + 1])
    {
        QC::usize at = offset;
        QC::usize limit = offset;
        QC::usize used = 0;
        bool jumped = false;

        while (at < msgLen)
        {
            const QC::u8 len = msg[at];
            if (len == 0)
            {
                out[used] = '\0';
                if (!jumped)
                    offset = at + 1;
                return true;
            }

            if ((len & 0xC0) == 0xC0)
            {
                if (at + 2 > msgLen)
                    return false;
                const QC::usize target = (static_cast<QC::usize>(len & 0x3F) << 8) | msg[at + 1];
                if (target >= limit)
                    return false;
                if (!jumped)
                    offset = at + 2;
                jumped = true;
                at = target;
                limit = target;
                continue;
            }

            if ((len & 0xC0) || at + 1 + len > msgLen)
                return false;
            if (used + (used ? 1 : 0) + len > DnsMaxNameLength)
                return false;
            if (used)
                out[used++] = '.';
            for (QC::usize i = 0; i < len; ++i)
            {
                const char c = static_cast<char>(msg[at + 1 + i]);
                if (c == '.' || c == '\0')
                    return false;
                out[used++] = c;
            }
            at += 1 + len;
        }

        return false;
    }

    // Case-insensitive; `expected` may carry a trailing dot.
    inline bool dnsNamesEqual(const char *name, const char *expected)
    {
        auto lower = [](char c)
        { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };

        while (*name && lower(*name) == lower(*expected))
        {
            ++name;
            ++expected;
        }
        return *name == '\0' && (*expected == '\0' || (expected[0] == '.' && expected[1] == '\0'));
    }

    // Parses the reply to an A query for `name` sent with `txid`.
    inline DnsResult parseDnsResponse(const QC::u8 *msg, QC::usize len, QC::u16 txid,
                                      const char *name, IPv4Address *outAddress)
    {
        constexpr QC::usize HeaderSize = 12;
        constexpr int MaxCnameChain = 8;
        if (!msg || !name || len < HeaderSize)
            return DnsResult::Ignored;

        auto read16 = [msg](QC::usize at)
        { return static_cast<QC::u16>((msg[at] << 8) | msg[at + 1]); };

        // Must be a standard-query response carrying exactly our question.
        const QC::u16 flags = read16(2);
        if (read16(0) != txid || (flags & 0x8000) == 0 || (flags & 0x7800) != 0 || read16(4) != 1)
            return DnsResult::Ignored;

        char target[DnsMaxNameLength + 1];
        QC::usize off = HeaderSize;
        if (!readDnsName(msg, len, off, target) || !dnsNamesEqual(target, name))
            return DnsResult::Ignored;
        if (off + 4 > len || read16(off) != 1 || read16(off + 2) != 1)
            return DnsResult::Ignored;
        const QC::usize answers = off + 4;

        const QC::u16 rcode = flags & 0x000F;
        if (rcode == 3)
            return DnsResult::NameNotFound;
        if (rcode != 0)
            return DnsResult::ServerError;
        if (flags & 0x0200)
            return DnsResult::Truncated;

        const QC::u16 count = read16(6);
        for (int hop = 0; hop <= MaxCnameChain; ++hop)
        {
            char alias[DnsMaxNameLength + 1];
            bool haveAlias = false;
            off = answers;

            for (QC::u16 i = 0; i < count; ++i)
            {
                char owner[DnsMaxNameLength + 1];
                if (!readDnsName(msg, len, off, owner) || off + 10 > len)
                    return DnsResult::Ignored;

                const QC::u16 type = read16(off);
                const QC::u16 cls = read16(off + 2);
                const QC::u16 rdlen = read16(off + 8);
                off += 10;
                if (off + rdlen > len)
                    return DnsResult::Ignored;

                if (cls == 1 && dnsNamesEqual(owner, target))
                {
                    if (type == 1 && rdlen == 4)
                    {
                        if (outAddress)
                        {
                            for (int b = 0; b < 4; ++b)
                                outAddress->octets[b] = msg[off + b];
                        }
                        return DnsResult::Address;
                    }
                    if (type == 5)
                    {
                        QC::usize rdata = off;
                        if (!readDnsName(msg, len, rdata, alias) || rdata != off + rdlen)
                            return DnsResult::Ignored;
                        haveAlias = true;
                    }
                }

                off += rdlen;
            }

            if (!haveAlias)
                break;
            for (QC::usize i = 0; i <= DnsMaxNameLength; ++i)
                target[i] = alias[i];
        }

        return DnsResult::NoAddress;
    }

} // namespace QNet
