#pragma once

// Recent outbound UDP flows, used to decide which inbound datagrams are replies.
// Namespace: QNet

#include "QNetIP.h"

namespace QNet
{

    class UdpSessionTable
    {
    public:
        static constexpr QC::usize Capacity = 256;
        static constexpr QC::u64 TimeoutMs = 30000;

        void reset()
        {
            for (auto &session : m_sessions)
                session = Session{};
        }

        void note(IPv4Address remote, QC::u16 remotePort, QC::u16 localPort, QC::u64 nowMs)
        {
            if (remote.value == 0 || remotePort == 0 || localPort == 0)
                return;

            prune(nowMs);

            // Refresh a matching flow, else take a free slot, else evict the oldest.
            Session *free = nullptr;
            Session *oldest = &m_sessions[0];
            for (auto &session : m_sessions)
            {
                if (!session.used)
                {
                    if (!free)
                        free = &session;
                    continue;
                }
                if (matches(session, remote, remotePort, localPort))
                {
                    session.lastMs = nowMs;
                    return;
                }
                if (session.lastMs < oldest->lastMs)
                    oldest = &session;
            }

            Session &slot = free ? *free : *oldest;
            slot.used = true;
            slot.remote = remote;
            slot.remotePort = remotePort;
            slot.localPort = localPort;
            slot.lastMs = nowMs;
        }

        // A match also refreshes the flow so it stays open while replies arrive.
        bool accept(IPv4Address remote, QC::u16 remotePort, QC::u16 localPort, QC::u64 nowMs)
        {
            prune(nowMs);
            for (auto &session : m_sessions)
            {
                if (session.used && matches(session, remote, remotePort, localPort))
                {
                    session.lastMs = nowMs;
                    return true;
                }
            }
            return false;
        }

    private:
        struct Session
        {
            bool used = false;
            IPv4Address remote{};
            QC::u16 remotePort = 0;
            QC::u16 localPort = 0;
            QC::u64 lastMs = 0;
        };

        static bool matches(const Session &session, IPv4Address remote, QC::u16 remotePort, QC::u16 localPort)
        {
            return session.remote.value == remote.value && session.remotePort == remotePort &&
                   session.localPort == localPort;
        }

        void prune(QC::u64 nowMs)
        {
            for (auto &session : m_sessions)
            {
                if (session.used && nowMs > session.lastMs && nowMs - session.lastMs > TimeoutMs)
                    session = Session{};
            }
        }

        Session m_sessions[Capacity];
    };

} // namespace QNet
