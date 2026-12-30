#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "QNetDNSParse.h"

using QNet::DnsResult;

namespace
{
    void put16(std::vector<QC::u8> &out, QC::u16 value)
    {
        out.push_back(static_cast<QC::u8>(value >> 8));
        out.push_back(static_cast<QC::u8>(value & 0xFF));
    }

    // Uncompressed wire name for dotted text.
    std::vector<QC::u8> wireName(const std::string &name)
    {
        std::vector<QC::u8> out;
        std::size_t start = 0;
        while (start < name.size())
        {
            std::size_t dot = name.find('.', start);
            if (dot == std::string::npos)
                dot = name.size();
            out.push_back(static_cast<QC::u8>(dot - start));
            out.insert(out.end(), name.begin() + start, name.begin() + dot);
            start = dot + 1;
        }
        out.push_back(0);
        return out;
    }

    struct Record
    {
        std::vector<QC::u8> owner;
        QC::u16 type;
        std::vector<QC::u8> data;
    };

    std::vector<QC::u8> reply(const std::vector<Record> &records, QC::u16 flags = 0x8180,
                              const std::string &question = "example.com")
    {
        std::vector<QC::u8> out;
        for (QC::u16 value : {QC::u16(0x1234), flags, QC::u16(1),
                              static_cast<QC::u16>(records.size()), QC::u16(0), QC::u16(0)})
            put16(out, value);
        const auto name = wireName(question);
        out.insert(out.end(), name.begin(), name.end());
        put16(out, 1);
        put16(out, 1);
        for (const Record &record : records)
        {
            out.insert(out.end(), record.owner.begin(), record.owner.end());
            put16(out, record.type);
            put16(out, 1);
            put16(out, 0);
            put16(out, 60);
            put16(out, static_cast<QC::u16>(record.data.size()));
            out.insert(out.end(), record.data.begin(), record.data.end());
        }
        return out;
    }

    DnsResult parse(const std::vector<QC::u8> &message, QNet::IPv4Address *address = nullptr,
                    const char *name = "example.com", QC::u16 txid = 0x1234)
    {
        return QNet::parseDnsResponse(message.data(), message.size(), txid, name, address);
    }
}

int main()
{
    const std::vector<QC::u8> toQuestion = {0xC0, 0x0C}; // pointer to the question name
    const std::vector<QC::u8> ip = {93, 184, 216, 34};

    const auto direct = reply({{toQuestion, 1, ip}});
    QNet::IPv4Address address{};
    assert(parse(direct, &address) == DnsResult::Address);
    assert(address.octets[0] == 93 && address.octets[3] == 34);
    assert(parse(direct, nullptr, "EXAMPLE.Com.") == DnsResult::Address);
    assert(parse(direct, nullptr, "example.org") == DnsResult::Ignored);
    assert(parse(direct, nullptr, "example.com", 0x4321) == DnsResult::Ignored);
    assert(parse(reply({{toQuestion, 1, ip}}, 0x0100)) == DnsResult::Ignored); // a query

    for (std::size_t len = 0; len < direct.size(); ++len)
        assert(QNet::parseDnsResponse(direct.data(), len, 0x1234, "example.com", nullptr) ==
               DnsResult::Ignored);

    // An A record for some other name must not be accepted.
    assert(parse(reply({{wireName("evil.test"), 1, ip}})) == DnsResult::NoAddress);

    // CNAME chain, listed out of order, ending at the A record's owner.
    assert(parse(reply({{wireName("b.test"), 1, ip},
                        {wireName("a.test"), 5, wireName("b.test")},
                        {toQuestion, 5, wireName("a.test")}})) == DnsResult::Address);
    assert(parse(reply({{toQuestion, 5, toQuestion}})) == DnsResult::NoAddress); // CNAME loop

    assert(parse(reply({}, 0x8183)) == DnsResult::NameNotFound);
    assert(parse(reply({}, 0x8182)) == DnsResult::ServerError);
    assert(parse(reply({{toQuestion, 1, ip}}, 0x8380)) == DnsResult::Truncated);

    // A compression pointer to itself must terminate.
    auto selfPointer = direct;
    const std::size_t owner = direct.size() - 16;
    selfPointer[owner + 1] = static_cast<QC::u8>(owner);
    assert(parse(selfPointer) == DnsResult::Ignored);

    std::cout << "DNS response parser tests passed\n";
    return 0;
}
