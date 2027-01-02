#pragma once

// QNetwork UDP - User Datagram Protocol
// Namespace: QNet

#include "QCTypes.h"
#include "QNetIP.h"
#include "QNetUDPSessions.h"

namespace QNet
{

    // UDP header
    struct UDPHeader
    {
        QC::u16 sourcePort;
        QC::u16 destPort;
        QC::u16 length;
        QC::u16 checksum;
    } __attribute__((packed));

    // DHCP replies use source port 67 and destination port 68. These replies
    // legitimately arrive from the server IP rather than the broadcast session
    // address recorded for the outbound DISCOVER.
    inline bool isDhcpReplyDatagram(QC::u16 sourcePort, QC::u16 destinationPort)
    {
        return sourcePort == 67 && destinationPort == 68;
    }

    // UDP binding
    struct UDPBinding
    {
        QC::u16 port;
        bool active;

        // Receive queue
        struct Datagram
        {
            IPv4Address source;
            QC::u16 sourcePort;
            QC::u8 *data;
            QC::usize length;
            Datagram *next;
        };
        Datagram *recvQueue;
        QC::usize queued;
    };

    // Bounds the memory an unread binding can hold.
    constexpr QC::usize UdpMaxQueuedDatagrams = 32;

    // Returns false, leaving the caller to free `datagram`, when the queue is full.
    inline bool enqueueDatagram(UDPBinding &binding, UDPBinding::Datagram *datagram)
    {
        if (binding.queued >= UdpMaxQueuedDatagrams)
            return false;
        datagram->next = nullptr;
        auto **link = &binding.recvQueue;
        while (*link)
            link = &(*link)->next;
        *link = datagram;
        ++binding.queued;
        return true;
    }

    inline UDPBinding::Datagram *dequeueDatagram(UDPBinding &binding)
    {
        auto *datagram = binding.recvQueue;
        if (datagram)
        {
            binding.recvQueue = datagram->next;
            --binding.queued;
        }
        return datagram;
    }

    // Copies what fits; `truncated` reports whether the rest was discarded.
    inline QC::usize copyDatagram(const UDPBinding::Datagram &datagram, void *buffer,
                                  QC::usize length, bool *truncated)
    {
        const QC::usize count = datagram.length < length ? datagram.length : length;
        auto *out = static_cast<QC::u8 *>(buffer);
        for (QC::usize i = 0; i < count; ++i)
            out[i] = datagram.data[i];
        if (truncated)
            *truncated = count < datagram.length;
        return count;
    }

    class UDP
    {
    public:
        UDP();
        ~UDP();

        void initialize();

        // Port management
        UDPBinding *bind(QC::u16 port);
        void unbind(UDPBinding *binding);
        bool unbindByPort(QC::u16 port);

        // Data transfer
        QC::Status send(IPv4Address dest, QC::u16 destPort, QC::u16 sourcePort,
                        const void *data, QC::usize length);
        // Returns the bytes copied; an oversized datagram is cut and flagged.
        QC::isize receive(UDPBinding *binding, void *buffer, QC::usize length,
                          IPv4Address *source, QC::u16 *sourcePort, bool *truncated = nullptr);

        // Packet handling
        void receivePacket(IPv4Address source, const void *data, QC::usize length);

        // Best-effort cleanup: unbind ephemeral ports.
        QC::usize dropEphemeralBindings();

    private:
        UDPBinding *findBinding(QC::u16 port);
        QC::u16 allocatePort();
        QC::u16 calculateChecksum(IPv4Address srcAddr, IPv4Address destAddr,
                                  const void *packet, QC::usize length);

        static constexpr QC::usize MAX_BINDINGS = 256;
        UDPBinding *m_bindings[MAX_BINDINGS];
        UdpSessionTable m_sessions;
    };

} // namespace QNet
