#pragma once

// QNetwork DHCP - Dynamic Host Configuration Protocol (IPv4)
// Namespace: QNet

#include "QCTypes.h"
#include "QNetIP.h"

namespace QNet
{

    struct UDPBinding;

    struct DHCPv4Lease
    {
        IPv4Address address{};
        IPv4Address subnetMask{};
        IPv4Address gateway{};
        IPv4Address dnsServer{};
        IPv4Address serverId{};
        QC::u32 leaseTimeSec = 0;
    };

    class DHCPv4Client
    {
    public:
        DHCPv4Client();
        ~DHCPv4Client();

        // Starts the DHCP process (sends DISCOVER and binds UDP/68).
        QC::Status begin();

        // Extends an existing lease: asks its server, or any server when rebinding.
        QC::Status beginRenew(const DHCPv4Lease &lease, bool rebind);

        // True after the server refused the request (DHCPNAK).
        bool rejected() const { return m_state == State::Failed; }

        // Polls for incoming DHCP packets; returns true once a lease is acquired.
        // Callers are expected to pump the NIC/driver stack externally.
        bool poll(DHCPv4Lease *outLease);

        void reset();

    private:
        enum class State : QC::u8
        {
            Idle = 0,
            DiscoverSent,
            OfferReceived,
            RequestSent,
            Bound,
            Failed,
        };

        State m_state;
        UDPBinding *m_binding;
        QC::u32 m_xid;

        IPv4Address m_offeredAddr;
        IPv4Address m_subnetMask;
        IPv4Address m_gateway;
        IPv4Address m_dnsServer;
        IPv4Address m_serverId;
        QC::u32 m_leaseTimeSec;
        QC::u32 m_pollCount;
        QC::u32 m_discoverRetries;
        QC::u32 m_requestRetries;
        bool m_renewing = false;
        bool m_rebinding = false;

        QC::Status bindPort();
        QC::Status sendDiscover();
        QC::Status sendRequest();

        bool handleDhcpPacket(const void *data, QC::usize length, DHCPv4Lease *outLease);
        bool parseOptions(const QC::u8 *options, QC::usize length, QC::u8 *outMsgType);
        bool macLooksValid() const;

        static bool macMatches(const QC::u8 *chaddr16, const QC::u8 mac6[6]);
    };

    // Keeps an applied lease alive: renews at 1/2 of the lease time, rebinds at
    // 7/8, and on expiry or refusal drops the address and requests a new one.
    // Port 68 is held only while an exchange is in progress.
    class DHCPv4LeaseKeeper
    {
    public:
        enum class Event : QC::u8
        {
            None,
            Renewed,
            Lost,
        };

        static DHCPv4LeaseKeeper &instance();

        // Call after applying `lease` to the IP layer.
        void adopt(const DHCPv4Lease &lease);
        // Releases port 68 for another client without forgetting the lease.
        void suspend();
        void stop();
        // Stops tracking if the address was changed by hand.
        Event poll(QC::u64 nowMs);

        struct Status
        {
            IPv4Address server{};
            QC::u32 remainingSec = 0;
            bool lost = false; // expired or refused; a new lease is being requested
        };
        // False when no expiring lease is tracked. Time is as of the last poll.
        bool status(Status &out) const;

    private:
        DHCPv4Client m_client;
        DHCPv4Lease m_lease{};
        bool m_active = false;
        bool m_lost = false;
        bool m_attempting = false;
        bool m_stampPending = false;
        QC::u64 m_obtainedMs = 0;
        QC::u64 m_nextAttemptMs = 0;
        QC::u64 m_attemptEndMs = 0;
        QC::u64 m_nextPollMs = 0;
        QC::u64 m_nowMs = 0;

        void lose(QC::u64 nowMs);
    };

} // namespace QNet
