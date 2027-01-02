// QNetwork TCP - Transmission Control Protocol implementation
// Namespace: QNet

#include "QNetTCP.h"
#include "QNetStack.h"
#include "QNetIP.h"
#include "QCMemUtil.h"
#include "QCString.h"
#include "QKMemHeap.h"
#include "QKRuntimeRegistries.h"

namespace QNet
{

    namespace
    {
        static bool appendPortScope(char *scope, QC::usize cap, QC::u16 port)
        {
            if (!scope || cap < 12)
                return false;

            QC::String::memset(scope, 0, cap);
            QC::String::strncpy(scope, "TCP:", cap - 1);
            char digits[6];
            QC::String::memset(digits, 0, sizeof(digits));
            QC::usize used = 0;
            do
            {
                digits[used++] = static_cast<char>('0' + (port % 10));
                port /= 10;
            } while (port != 0 && used < sizeof(digits));

            QC::usize at = 4;
            while (used != 0 && at + 1 < cap)
                scope[at++] = digits[--used];
            scope[at] = '\0';
            return at > 4;
        }

        static bool validateOpenToken(QC::u16 port, QC::u32 ownerPid)
        {
            if (port == 0 || ownerPid == 0)
                return false;
            char scope[16];
            return appendPortScope(scope, sizeof(scope), port);
        }

        static bool ensureInternalNetworkOwner(QK::Runtime::Registries &regs)
        {
            static constexpr QC::u32 kInternalNetworkOwnerPid = 1;
            if (regs.findProcess(kInternalNetworkOwnerPid))
                return true;

            QK::Runtime::ProcessRecord proc{};
            proc.pid = kInternalNetworkOwnerPid;
            proc.parentPid = 0;
            proc.state = QK::Runtime::ProcessState::Running;
            return regs.createProcess(proc) == kInternalNetworkOwnerPid;
        }
    }

    static inline QC::u32 mix32(QC::u32 x)
    {
        // Xorshift32 (non-crypto) for best-effort sequence number mixing.
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    }

    // Byte swap utilities
    static inline QC::u16 htons(QC::u16 val)
    {
        return (val >> 8) | (val << 8);
    }

    static inline QC::u16 ntohs(QC::u16 val)
    {
        return htons(val);
    }

    static inline QC::u32 htonl(QC::u32 val)
    {
        return ((val >> 24) & 0x000000FF) |
               ((val >> 8) & 0x0000FF00) |
               ((val << 8) & 0x00FF0000) |
               ((val << 24) & 0xFF000000);
    }

    static inline QC::u32 ntohl(QC::u32 val)
    {
        return htonl(val);
    }

    static inline void checksumAddBytes(QC::u32 &sum, const void *data, QC::usize length)
    {
        const auto *bytes = static_cast<const QC::u8 *>(data);
        while (length >= 2)
        {
            const QC::u16 word = static_cast<QC::u16>((static_cast<QC::u16>(bytes[0]) << 8) | bytes[1]);
            sum += word;
            bytes += 2;
            length -= 2;
        }

        if (length == 1)
        {
            const QC::u16 word = static_cast<QC::u16>(static_cast<QC::u16>(bytes[0]) << 8);
            sum += word;
        }
    }

    // Buffer sizes
    static constexpr QC::usize DEFAULT_SEND_BUFFER = 8192;
    static constexpr QC::usize DEFAULT_RECV_BUFFER = 8192;
    static constexpr QC::usize DEFAULT_WINDOW = 65535;
    static constexpr QC::usize DEFAULT_RECV_WINDOW = 8192;

    static void clearInFlightTx(TCPConnection *conn)
    {
        if (!conn)
            return;
        if (conn->txInFlightData)
        {
            QK::Memory::Heap::instance().free(conn->txInFlightData);
            conn->txInFlightData = nullptr;
        }
        conn->txInFlightSeq = 0;
        conn->txInFlightLen = 0;
        conn->txInFlightFlags = 0;
        conn->txInFlightLastTxMs = 0;
        conn->txInFlightRtoMs = 0;
        conn->txInFlightRetries = 0;
    }

    static void onAckAdvance(TCPConnection *conn, QC::u32 ackNum)
    {
        if (!conn)
            return;
        if (conn->txInFlightLen == 0)
            return;

        const QC::u32 end = conn->txInFlightSeq + static_cast<QC::u32>(conn->txInFlightLen);
        if (ackNum >= end)
        {
            clearInFlightTx(conn);
        }
    }

    static bool ackInSendWindow(const TCPConnection *conn, QC::u32 ackNum)
    {
        if (!conn)
            return false;
        const QC::u32 sentWidth = conn->sendNext - conn->sendUnacked;
        if (sentWidth == 0)
            return ackNum == conn->sendNext;
        const QC::u32 ackOffset = ackNum - conn->sendUnacked;
        return ackOffset <= sentWidth;
    }

    static bool seqInReceiveWindow(const TCPConnection *conn, QC::u32 seqNum)
    {
        if (!conn)
            return false;
        const QC::u32 offset = seqNum - conn->recvNext;
        return offset < conn->recvWindow;
    }

    static QC::usize ringWrite(QC::u8 *buf, QC::usize bufSize, QC::usize &tail, QC::usize &count, const QC::u8 *src, QC::usize len)
    {
        if (!buf || bufSize == 0)
            return 0;
        const QC::usize freeSpace = (bufSize > count) ? (bufSize - count) : 0;
        QC::usize toWrite = len;
        if (toWrite > freeSpace)
            toWrite = freeSpace;
        for (QC::usize i = 0; i < toWrite; ++i)
        {
            buf[tail] = src[i];
            tail = (tail + 1) % bufSize;
        }
        count += toWrite;
        return toWrite;
    }

    static QC::usize ringRead(QC::u8 *buf, QC::usize bufSize, QC::usize &head, QC::usize &count, QC::u8 *dst, QC::usize len)
    {
        if (!buf || bufSize == 0)
            return 0;
        QC::usize toRead = len;
        if (toRead > count)
            toRead = count;
        for (QC::usize i = 0; i < toRead; ++i)
        {
            dst[i] = buf[head];
            head = (head + 1) % bufSize;
        }
        count -= toRead;
        return toRead;
    }

    TCP::TCP()
        : m_nextPort(49152) // Start of ephemeral port range
    {
        memset(m_connections, 0, sizeof(m_connections));
        m_isnSeed = 0x12345678u;

        m_eventHead = 0;
        m_eventCount = 0;
        m_nowMs = 0;
    }

    TCP::~TCP()
    {
        for (QC::usize i = 0; i < MAX_CONNECTIONS; i++)
        {
            if (m_connections[i])
                destroy(i);
        }
    }

    void TCP::initialize()
    {
        m_nextPort = 49152;
        // Non-crypto seed for initial sequence numbers.
        m_isnSeed = 0x12345678u;

        m_eventHead = 0;
        m_eventCount = 0;
        m_nowMs = 0;
    }

    void TCP::poll(QC::u64 nowMs)
    {
        m_nowMs = nowMs;

        // SYN and SYN|ACK retransmits.
        // This significantly improves reachability to hosts that drop the first SYN.
        constexpr QC::u8 kMaxSynRetries = 6;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;
            const bool synSent = conn->state == TCPState::SynSent;
            if (!synSent && conn->state != TCPState::SynReceived)
                continue;

            if (conn->synLastTxMs == 0)
            {
                // First observation after connect(): establish baseline.
                conn->synLastTxMs = nowMs;
                continue;
            }

            const QC::u64 elapsed = nowMs - conn->synLastTxMs;
            const QC::u32 rto = (conn->synRtoMs != 0) ? conn->synRtoMs : 250;
            if (elapsed < static_cast<QC::u64>(rto))
                continue;

            if (conn->synRetries >= kMaxSynRetries)
            {
                conn->state = TCPState::Closed;
                continue;
            }

            // Retransmit using the original ISS.
            if (synSent)
                sendSegment(conn, TCPFlags::SYN, nullptr, 0, conn->iss, 0);
            else
                sendSegment(conn, TCPFlags::SYN | TCPFlags::ACK, nullptr, 0, conn->iss, conn->recvNext);
            conn->synRetries++;
            conn->synLastTxMs = nowMs;
            conn->synRtoMs = (rto < 4000) ? (rto * 2) : 4000;
        }

        // FIN retransmits for FinWait1, Closing and LastAck.
        constexpr QC::u8 kMaxFinRetries = 5;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;
            if (conn->state != TCPState::FinWait1 &&
                conn->state != TCPState::Closing &&
                conn->state != TCPState::LastAck)
                continue;

            if (conn->finLastTxMs == 0)
            {
                conn->finLastTxMs = nowMs;
                continue;
            }

            const QC::u64 elapsed = nowMs - conn->finLastTxMs;
            const QC::u32 rto = (conn->finRtoMs != 0) ? conn->finRtoMs : 500;
            if (elapsed < static_cast<QC::u64>(rto))
                continue;

            if (conn->finRetries >= kMaxFinRetries)
            {
                conn->state = TCPState::Closed;
                continue;
            }

            const QC::u32 finSeq = conn->sendNext - 1;
            sendSegment(conn, TCPFlags::FIN | TCPFlags::ACK,
                        nullptr, 0, finSeq, conn->recvNext);
            conn->finRetries++;
            conn->finLastTxMs = nowMs;
            conn->finRtoMs = (rto < 4000) ? (rto * 2) : 4000;
        }

        // Minimal data retransmit logic for one in-flight small segment.
        constexpr QC::u8 kMaxDataRetries = 5;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;
            if (conn->txInFlightLen == 0 || !conn->txInFlightData)
                continue;
            if (conn->state != TCPState::Established && conn->state != TCPState::CloseWait && conn->state != TCPState::FinWait1 && conn->state != TCPState::FinWait2 && conn->state != TCPState::Closing && conn->state != TCPState::LastAck)
                continue;

            if (conn->txInFlightLastTxMs == 0)
            {
                conn->txInFlightLastTxMs = nowMs;
                continue;
            }

            const QC::u64 elapsed = nowMs - conn->txInFlightLastTxMs;
            const QC::u32 rto = (conn->txInFlightRtoMs != 0) ? conn->txInFlightRtoMs : 500;
            if (elapsed < static_cast<QC::u64>(rto))
                continue;

            if (conn->txInFlightRetries >= kMaxDataRetries)
            {
                // Give up: mark closed so callers can observe failure.
                clearInFlightTx(conn);
                conn->state = TCPState::Closed;
                continue;
            }

            // Retransmit with the original sequence.
            sendSegment(conn, conn->txInFlightFlags,
                        conn->txInFlightData,
                        conn->txInFlightLen,
                        conn->txInFlightSeq,
                        conn->recvNext);
            conn->txInFlightRetries++;
            conn->txInFlightLastTxMs = nowMs;
            conn->txInFlightRtoMs = (rto < 4000) ? (rto * 2) : 4000;
        }

        // Free connections nobody can reach any more.
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;
            if (conn->released && conn->releasedAtMs == 0)
                conn->releasedAtMs = nowMs;

            const bool closed = conn->state == TCPState::Closed;
            if ((conn->pendingAccept && closed) ||
                (conn->released && (closed || nowMs - conn->releasedAtMs >= ReleaseTimeoutMs)))
                destroy(i);
        }
    }

    void TCP::pushEvent(TCPEvent::Dir dir, IPv4Address addr,
                        QC::u16 srcPort, QC::u16 dstPort,
                        QC::u8 flags, QC::u32 seq, QC::u32 ack,
                        QC::u16 payloadLen)
    {
        TCPEvent &e = m_events[m_eventHead];
        e.t_ms = m_nowMs;
        e.dir = dir;
        e.addr = addr;
        e.srcPort = srcPort;
        e.dstPort = dstPort;
        e.flags = flags;
        e.seq = seq;
        e.ack = ack;
        e.payloadLen = payloadLen;

        m_eventHead = (m_eventHead + 1) % EVENT_LOG_SIZE;
        if (m_eventCount < EVENT_LOG_SIZE)
            m_eventCount++;
    }

    QC::usize TCP::copyEventLog(TCPEvent *out, QC::usize max) const
    {
        if (!out || max == 0)
            return 0;

        const QC::usize n = (m_eventCount < max) ? m_eventCount : max;
        if (n == 0)
            return 0;

        // Oldest entry is at (head - count).
        QC::usize start = (m_eventHead + EVENT_LOG_SIZE - m_eventCount) % EVENT_LOG_SIZE;
        for (QC::usize i = 0; i < n; ++i)
        {
            out[i] = m_events[(start + i) % EVENT_LOG_SIZE];
        }
        return n;
    }

    QC::usize TCP::copyConnections(TCPConnectionView *out, QC::usize max) const
    {
        if (!out || max == 0)
            return 0;

        QC::usize n = 0;
        for (QC::usize i = 0; i < MAX_CONNECTIONS && n < max; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;

            TCPConnectionView &v = out[n++];
            memset(&v, 0, sizeof(v));

            v.localAddr = conn->localAddr;
            v.localPort = conn->localPort;
            v.remoteAddr = conn->remoteAddr;
            v.remotePort = conn->remotePort;
            v.state = conn->state;

            v.sendUnacked = conn->sendUnacked;
            v.sendNext = conn->sendNext;
            v.recvNext = conn->recvNext;

            v.synLastTxMs = conn->synLastTxMs;
            v.synRtoMs = conn->synRtoMs;
            v.synRetries = conn->synRetries;

            v.txInFlightSeq = conn->txInFlightSeq;
            v.txInFlightLen = conn->txInFlightLen;
            v.txInFlightRetries = conn->txInFlightRetries;
            v.txInFlightLastTxMs = conn->txInFlightLastTxMs;
            v.txInFlightRtoMs = conn->txInFlightRtoMs;
            v.finLastTxMs = conn->finLastTxMs;
            v.finRtoMs = conn->finRtoMs;
            v.finRetries = conn->finRetries;
        }

        return n;
    }

    bool TCP::dropByLocalPort(QC::u16 localPort)
    {
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;
            if (conn->localPort != localPort)
                continue;
            drop(conn);
            return true;
        }
        return false;
    }

    QC::usize TCP::dropUnusedConnections()
    {
        QC::usize dropped = 0;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (!conn)
                continue;

            if (conn->state == TCPState::Established || conn->state == TCPState::CloseWait)
                continue;

            drop(conn);
            ++dropped;
        }
        return dropped;
    }

    QC::usize TCP::indexOf(const TCPConnection *conn) const
    {
        // Compares pointers only, so a stale `conn` is never dereferenced.
        for (QC::usize i = 0; conn && i < MAX_CONNECTIONS; ++i)
        {
            if (m_connections[i] == conn)
                return i;
        }
        return MAX_CONNECTIONS;
    }

    TCPConnection *TCP::createConnection(QC::u16 localPort)
    {
        static constexpr QC::u32 kInternalNetworkOwnerPid = 1;
        auto &regs = QK::Runtime::Registries::instance();
        if (localPort == 0 || !ensureInternalNetworkOwner(regs))
            return nullptr;
        if (!validateOpenToken(localPort, kInternalNetworkOwnerPid))
            return nullptr;

        QC::usize slot = 0;
        while (slot < MAX_CONNECTIONS && m_connections[slot])
            ++slot;
        if (slot == MAX_CONNECTIONS)
            return nullptr;

        auto &heap = QK::Memory::Heap::instance();
        auto *conn = static_cast<TCPConnection *>(heap.allocate(sizeof(TCPConnection)));
        if (!conn)
            return nullptr;
        memset(conn, 0, sizeof(TCPConnection));

        conn->sendBuffer = static_cast<QC::u8 *>(heap.allocate(DEFAULT_SEND_BUFFER));
        conn->sendBufferSize = DEFAULT_SEND_BUFFER;
        conn->sendHead = 0;
        conn->sendTail = 0;
        conn->sendCount = 0;
        conn->recvBuffer = static_cast<QC::u8 *>(heap.allocate(DEFAULT_RECV_BUFFER));
        conn->recvBufferSize = DEFAULT_RECV_BUFFER;

        // A port is shared by a listener and the connections it spawned.
        if (!conn->sendBuffer || !conn->recvBuffer ||
            (!Stack::instance().isManagedPortOpen(Protocol::TCP, localPort) &&
             !Stack::instance().openManagedPort(Protocol::TCP, localPort, kInternalNetworkOwnerPid)))
        {
            if (conn->sendBuffer)
                heap.free(conn->sendBuffer);
            if (conn->recvBuffer)
                heap.free(conn->recvBuffer);
            heap.free(conn);
            return nullptr;
        }

        conn->localAddr = Stack::instance().ip()->address();
        conn->localPort = localPort;
        conn->sendWindow = DEFAULT_WINDOW;
        conn->recvWindow = static_cast<QC::u32>(DEFAULT_RECV_WINDOW);
        conn->synRtoMs = 250;

        m_connections[slot] = conn;
        return conn;
    }

    void TCP::destroy(QC::usize index)
    {
        TCPConnection *conn = m_connections[index];
        m_connections[index] = nullptr;

        bool portShared = false;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            if (m_connections[i] && m_connections[i]->localPort == conn->localPort)
                portShared = true;
        }
        if (!portShared)
            (void)Stack::instance().closeManagedPort(Protocol::TCP, conn->localPort);

        clearInFlightTx(conn);
        if (conn->sendBuffer)
            QK::Memory::Heap::instance().free(conn->sendBuffer);
        if (conn->recvBuffer)
            QK::Memory::Heap::instance().free(conn->recvBuffer);
        QK::Memory::Heap::instance().free(conn);
    }

    QC::u32 TCP::makeIsn(const TCPConnection &conn)
    {
        // Best-effort non-crypto ISN.
        // Note: commands often call Stack::initialize(), so avoid a fixed first ISN.
        QC::u32 isn = m_isnSeed;
        isn ^= static_cast<QC::u32>(m_nowMs);
        isn ^= static_cast<QC::u32>(m_nowMs >> 32);
        isn ^= conn.remoteAddr.value;
        isn ^= (static_cast<QC::u32>(conn.localPort) << 16) ^ static_cast<QC::u32>(conn.remotePort);
        isn = mix32(isn);
        if (isn == 0)
            isn = 1;
        m_isnSeed = isn + 0x01000001u;
        return isn;
    }

    TCPConnection *TCP::connect(IPv4Address remoteAddr, QC::u16 remotePort)
    {
        // Skip ports still held by a listener or a closing connection.
        QC::u16 localPort = 0;
        for (QC::usize tries = 0; tries < MAX_CONNECTIONS + 1 && localPort == 0; ++tries)
        {
            const QC::u16 candidate = allocatePort();
            if (!Stack::instance().isManagedPortOpen(Protocol::TCP, candidate))
                localPort = candidate;
        }

        TCPConnection *conn = createConnection(localPort);
        if (!conn)
            return nullptr;

        conn->remoteAddr = remoteAddr;
        conn->remotePort = remotePort;
        conn->state = TCPState::SynSent;
        conn->iss = makeIsn(*conn);
        conn->sendUnacked = conn->iss;
        conn->sendNext = conn->iss;

        // Send SYN
        sendSegment(conn, TCPFlags::SYN, nullptr, 0);
        conn->sendNext++;

        return conn;
    }

    TCPConnection *TCP::findListener(QC::u16 localPort)
    {
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            if (m_connections[i] && m_connections[i]->state == TCPState::Listen &&
                m_connections[i]->localPort == localPort)
                return m_connections[i];
        }
        return nullptr;
    }

    TCPConnection *TCP::listen(QC::u16 port)
    {
        if (findListener(port))
            return nullptr;

        TCPConnection *conn = createConnection(port);
        if (conn)
            conn->state = TCPState::Listen;
        return conn;
    }

    void TCP::acceptSyn(IPv4Address source, const TCPHeader *header)
    {
        const QC::u8 control = header->flags & (TCPFlags::SYN | TCPFlags::ACK | TCPFlags::RST | TCPFlags::FIN);
        const QC::u16 localPort = ntohs(header->destPort);
        if (control != TCPFlags::SYN || !findListener(localPort))
            return;

        QC::usize pending = 0;
        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            if (m_connections[i] && m_connections[i]->pendingAccept && m_connections[i]->localPort == localPort)
                ++pending;
        }
        if (pending >= MaxPendingPerListener)
            return;

        TCPConnection *conn = createConnection(localPort);
        if (!conn)
            return;

        conn->remoteAddr = source;
        conn->remotePort = ntohs(header->sourcePort);
        conn->state = TCPState::SynReceived;
        conn->pendingAccept = true;
        conn->recvNext = ntohl(header->seqNumber) + 1;
        conn->iss = makeIsn(*conn);
        conn->sendUnacked = conn->iss;
        conn->sendNext = conn->iss;

        sendSegment(conn, TCPFlags::SYN | TCPFlags::ACK, nullptr, 0);
        conn->sendNext++;
    }

    TCPConnection *TCP::accept(TCPConnection *listener)
    {
        if (indexOf(listener) == MAX_CONNECTIONS || listener->state != TCPState::Listen)
            return nullptr;

        for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
        {
            TCPConnection *conn = m_connections[i];
            if (conn && conn->pendingAccept && conn->localPort == listener->localPort &&
                (conn->state == TCPState::Established || conn->state == TCPState::CloseWait))
            {
                conn->pendingAccept = false;
                return conn;
            }
        }
        return nullptr;
    }

    void TCP::drop(TCPConnection *conn)
    {
        const QC::usize index = indexOf(conn);
        if (index == MAX_CONNECTIONS)
            return;

        if (conn->state == TCPState::Listen)
        {
            for (QC::usize i = 0; i < MAX_CONNECTIONS; ++i)
            {
                TCPConnection *child = m_connections[i];
                if (child && child->pendingAccept && child->localPort == conn->localPort)
                    drop(child);
            }
        }

        const bool havePeer = (conn->remoteAddr.value != 0 && conn->remotePort != 0);
        if (havePeer)
        {
            // Best-effort abort behavior:
            // - SynSent: we may never have received anything from the peer; prefer silent drop.
            // - Established/SynReceived: send RST (ACK only if we have a valid recvNext).
            if (conn->state == TCPState::Established || conn->state == TCPState::SynReceived)
            {
                QC::u8 flags = TCPFlags::RST;
                if (conn->recvNext != 0)
                    flags |= TCPFlags::ACK;
                sendSegment(conn, flags, nullptr, 0, conn->sendNext, conn->recvNext);
            }
        }

        destroy(index);
    }

    void TCP::close(TCPConnection *conn)
    {
        const QC::usize index = indexOf(conn);
        if (index == MAX_CONNECTIONS || conn->released)
            return;

        conn->released = true;

        switch (conn->state)
        {
        case TCPState::Listen:
            drop(conn);
            break;

        case TCPState::SynSent:
        case TCPState::Closed:
            destroy(index);
            break;

        case TCPState::SynReceived:
        case TCPState::Established:
            sendSegment(conn, TCPFlags::FIN | TCPFlags::ACK, nullptr, 0);
            conn->sendNext++;
            conn->state = TCPState::FinWait1;
            conn->finLastTxMs = m_nowMs;
            conn->finRtoMs = 500;
            conn->finRetries = 0;
            break;

        case TCPState::CloseWait:
            sendSegment(conn, TCPFlags::FIN | TCPFlags::ACK, nullptr, 0);
            conn->sendNext++;
            conn->state = TCPState::LastAck;
            conn->finLastTxMs = m_nowMs;
            conn->finRtoMs = 500;
            conn->finRetries = 0;
            break;

        default:
            break;
        }
    }

    QC::isize TCP::send(TCPConnection *conn, const void *data, QC::usize length)
    {
        if (!conn || conn->state != TCPState::Established)
            return -1;

        if (!data || length == 0)
            return 0;
        if (!conn->sendBuffer || conn->sendBufferSize == 0)
            return 0;

        const QC::usize freeSpace = conn->sendBufferSize - conn->sendCount;
        const QC::usize accepted = ringWrite(conn->sendBuffer, conn->sendBufferSize,
                                             conn->sendTail, conn->sendCount,
                                             static_cast<const QC::u8 *>(data),
                                             (length < freeSpace) ? length : freeSpace);
        flushSendQueue(conn);
        return static_cast<QC::isize>(accepted);
    }

    void TCP::flushSendQueue(TCPConnection *conn)
    {
        if (!conn || conn->state != TCPState::Established ||
            conn->txInFlightLen != 0 || conn->sendCount == 0)
            return;

        QC::usize toSend = conn->sendCount;
        if (toSend > 1460)
            toSend = 1460;
        if (toSend > conn->sendWindow)
            toSend = conn->sendWindow;
        if (toSend == 0)
            return;

        QC::u8 segment[1460];
        const QC::usize n = ringRead(conn->sendBuffer, conn->sendBufferSize,
                                     conn->sendHead, conn->sendCount,
                                     segment, toSend);
        if (n == 0)
            return;

        const QC::u32 seq = conn->sendNext;
        const QC::u8 flags = TCPFlags::PSH | TCPFlags::ACK;
        sendSegment(conn, flags, segment, n);
        conn->txInFlightData = static_cast<QC::u8 *>(QK::Memory::Heap::instance().allocate(n));
        if (conn->txInFlightData)
        {
            memcpy(conn->txInFlightData, segment, n);
            conn->txInFlightSeq = seq;
            conn->txInFlightLen = static_cast<QC::u16>(n);
            conn->txInFlightFlags = flags;
            conn->txInFlightLastTxMs = m_nowMs;
            conn->txInFlightRtoMs = 500;
            conn->txInFlightRetries = 0;
        }
        conn->sendNext += static_cast<QC::u32>(n);
    }

    QC::isize TCP::receive(TCPConnection *conn, void *buffer, QC::usize length)
    {
        if (!buffer || length == 0)
            return 0;
        if (!conn)
            return -1;
        if (conn->state == TCPState::Closed)
        {
            if (!conn->recvBuffer || conn->recvCount == 0)
                return -2;
            const QC::usize n = ringRead(conn->recvBuffer, conn->recvBufferSize,
                                         conn->recvHead, conn->recvCount,
                                         static_cast<QC::u8 *>(buffer), length);
            conn->recvWindow = static_cast<QC::u32>(conn->recvBufferSize - conn->recvCount);
            return static_cast<QC::isize>(n);
        }
        if (conn->state != TCPState::Established && conn->state != TCPState::CloseWait)
            return -1;
        if (!conn->recvBuffer || conn->recvBufferSize == 0)
            return 0;

        const QC::usize n = ringRead(conn->recvBuffer, conn->recvBufferSize,
                                     conn->recvHead, conn->recvCount,
                                     static_cast<QC::u8 *>(buffer), length);
        conn->recvWindow = static_cast<QC::u32>(conn->recvBufferSize - conn->recvCount);
        return static_cast<QC::isize>(n);
    }

    void TCP::receivePacket(IPv4Address source, IPv4Address destination, const void *data, QC::usize length)
    {
        if (length < sizeof(TCPHeader))
            return;

        // Summing a segment together with its own checksum yields zero.
        if (calculateChecksum(source, destination, data, length) != 0)
            return;

        const auto *header = static_cast<const TCPHeader *>(data);

        QC::u16 destPort = ntohs(header->destPort);
        QC::u16 srcPort = ntohs(header->sourcePort);
        const QC::u32 seqNum = ntohl(header->seqNumber);
        const QC::u32 ackNum = ntohl(header->ackNumber);

        // Get data offset
        QC::u8 dataOffset = (header->dataOffset >> 4) & 0x0F;
        QC::usize headerLen = dataOffset * 4;
        if (dataOffset < 5)
            return;
        if (headerLen > length)
            return;
        const void *payload = static_cast<const QC::u8 *>(data) + headerLen;
        QC::usize payloadLen = length - headerLen;

        // Find matching connection
        TCPConnection *conn = findConnection(source, srcPort, destPort);

        // Port Manager stage 2 session gate: inbound packets must belong to a
        // known session, or be a SYN for a port Citadel is listening on.
        if (!conn && !findListener(destPort))
            return;

        pushEvent(TCPEvent::Dir::Rx, source, srcPort, destPort, header->flags, seqNum, ackNum,
                  static_cast<QC::u16>(payloadLen));

        if (conn)
            processSegment(conn, source, header, payload, payloadLen);
        else
            acceptSyn(source, header);
    }

    void TCP::sendSegment(TCPConnection *conn, QC::u8 flags,
                          const void *data, QC::usize length)
    {
        sendSegment(conn, flags, data, length, conn->sendNext, conn->recvNext);
    }

    void TCP::sendSegment(TCPConnection *conn, QC::u8 flags,
                          const void *data, QC::usize length,
                          QC::u32 seqNumber, QC::u32 ackNumber)
    {
        // Add a minimal MSS option on SYN to improve compatibility.
        QC::usize optLen = 0;
        if (flags & TCPFlags::SYN)
            optLen = 4;

        const QC::usize headerBytes = sizeof(TCPHeader) + optLen;
        QC::usize segmentLen = headerBytes + length;
        QC::u8 *segment = static_cast<QC::u8 *>(QK::Memory::Heap::instance().allocate(segmentLen));
        if (!segment)
            return;

        auto *header = reinterpret_cast<TCPHeader *>(segment);
        header->sourcePort = htons(conn->localPort);
        header->destPort = htons(conn->remotePort);
        header->seqNumber = htonl(seqNumber);
        header->ackNumber = htonl(ackNumber);
        header->dataOffset = static_cast<QC::u8>(((headerBytes / 4) & 0x0F) << 4);
        header->flags = flags;
        header->window = htons(static_cast<QC::u16>(conn->recvWindow));
        header->checksum = 0;
        header->urgentPointer = 0;

        if (optLen)
        {
            // MSS option: kind=2 len=4 value=1460
            const QC::u16 mss = 1460;
            QC::u8 *opt = segment + sizeof(TCPHeader);
            opt[0] = 2;
            opt[1] = 4;
            opt[2] = static_cast<QC::u8>((mss >> 8) & 0xFF);
            opt[3] = static_cast<QC::u8>((mss >> 0) & 0xFF);
        }

        if (length > 0)
        {
            memcpy(segment + headerBytes, data, length);
        }

        // Calculate checksum with pseudo-header
        header->checksum = calculateChecksum(conn->localAddr, conn->remoteAddr,
                                             segment, segmentLen);

        pushEvent(TCPEvent::Dir::Tx, conn->remoteAddr, conn->localPort, conn->remotePort,
              flags, seqNumber, ackNumber, static_cast<QC::u16>(length));

        Stack::instance().ip()->sendPacket(conn->remoteAddr,
                                           static_cast<QC::u8>(Protocol::TCP),
                                           segment, segmentLen);

        QK::Memory::Heap::instance().free(segment);
    }

    void TCP::processSegment(TCPConnection *conn, IPv4Address sourceAddr, const TCPHeader *header,
                             const void *data, QC::usize length)
    {
        QC::u8 flags = header->flags;
        QC::u32 seqNum = ntohl(header->seqNumber);
        QC::u32 ackNum = ntohl(header->ackNumber);
        const bool validAck = (flags & TCPFlags::ACK) && ackInSendWindow(conn, ackNum);
        const bool validSeq = seqInReceiveWindow(conn, seqNum);

        if (flags & TCPFlags::RST)
        {
            // A reset must prove its sender has seen this connection (RFC 5961).
            const bool exact = conn->state == TCPState::SynSent
                                   ? (flags & TCPFlags::ACK) && ackNum == conn->sendNext
                                   : seqNum == conn->recvNext;
            if (exact)
                conn->state = TCPState::Closed;
            else if (conn->state != TCPState::SynSent && seqNum - conn->recvNext < conn->recvWindow)
                sendSegment(conn, TCPFlags::ACK, nullptr, 0); // a real peer replies with an exact reset
            return;
        }

        // Only a segment acknowledging everything sent covers our FIN.
        const bool allAcked = (flags & TCPFlags::ACK) && ackNum == conn->sendNext;
        const QC::u32 afterFin = seqNum + static_cast<QC::u32>(length) + 1;

        switch (conn->state)
        {
        case TCPState::SynSent:
            if ((flags & TCPFlags::SYN) && allAcked && validAck)
            {
                conn->recvNext = seqNum + 1;
                conn->sendUnacked = ackNum;
                conn->sendWindow = ntohs(header->window);
                onAckAdvance(conn, ackNum);

                conn->synRetries = 0;
                conn->synLastTxMs = 0;
                conn->synRtoMs = 250;

                sendSegment(conn, TCPFlags::ACK, nullptr, 0);
                conn->state = TCPState::Established;
            }
            break;

        case TCPState::SynReceived:
            if (flags & TCPFlags::SYN)
            {
                // The peer retransmitted its SYN, so our reply was lost.
                sendSegment(conn, TCPFlags::SYN | TCPFlags::ACK, nullptr, 0, conn->iss, conn->recvNext);
            }
            else if (allAcked && validAck)
            {
                conn->sendUnacked = ackNum;
                conn->state = TCPState::Established;
                // The same segment may already carry data or FIN.
                processSegment(conn, sourceAddr, header, data, length);
            }
            break;

        case TCPState::Established:
        {
            if (validAck)
            {
                conn->sendUnacked = ackNum;
                conn->sendWindow = ntohs(header->window);
                onAckAdvance(conn, ackNum);
                flushSendQueue(conn);
            }

            bool shouldAck = false;

            // Process data (may be present alongside FIN).
            QC::usize written = 0;
            if (length > 0)
            {
                // Only accept in-order data for now.
                if (validSeq && seqNum == conn->recvNext && conn->recvBuffer &&
                    conn->recvBufferSize &&
                    length <= conn->recvBufferSize - conn->recvCount)
                {
                    written = ringWrite(conn->recvBuffer, conn->recvBufferSize,
                                        conn->recvTail, conn->recvCount,
                                        static_cast<const QC::u8 *>(data), length);
                    conn->recvNext += static_cast<QC::u32>(written);
                    conn->recvWindow = static_cast<QC::u32>(conn->recvBufferSize - conn->recvCount);
                    shouldAck = true;
                }
                else
                {
                    // Out-of-order: ACK current recvNext.
                    shouldAck = true;
                }
            }

            // FIN consumes one sequence number after any payload.
            if (flags & TCPFlags::FIN)
            {
                const QC::u32 finSeq = seqNum + static_cast<QC::u32>(length);
                // Accept FIN only if we've accepted all payload up to FIN.
                if ((length == 0 && seqNum == conn->recvNext) ||
                    (length > 0 && written == length && finSeq == conn->recvNext))
                {
                    conn->recvNext += 1;
                    conn->state = TCPState::CloseWait;
                    shouldAck = true;
                }
                else
                {
                    // FIN out of order; ACK current recvNext.
                    shouldAck = true;
                }
            }

            if (shouldAck)
                sendSegment(conn, TCPFlags::ACK, nullptr, 0);
        }
            break;

        case TCPState::CloseWait:
            if (validAck)
            {
                conn->sendUnacked = ackNum;
                onAckAdvance(conn, ackNum);
            }
            if ((flags & TCPFlags::FIN) && validSeq && seqNum == conn->recvNext)
                sendSegment(conn, TCPFlags::ACK, nullptr, 0);
            break;

        case TCPState::FinWait1:
        case TCPState::FinWait2:
        case TCPState::Closing:
        case TCPState::LastAck:
        case TCPState::TimeWait:
        {
            if (validAck)
            {
                conn->sendUnacked = ackNum;
                onAckAdvance(conn, ackNum);
            }

            const bool fin = (flags & TCPFlags::FIN) != 0;
            if (fin)
            {
                // Also re-acknowledges a retransmitted FIN.
                if (conn->state == TCPState::FinWait1 || conn->state == TCPState::FinWait2)
                    conn->recvNext = afterFin;
                sendSegment(conn, TCPFlags::ACK, nullptr, 0);
            }

            if (conn->state == TCPState::FinWait1)
            {
                if (fin)
                    conn->state = allAcked ? TCPState::TimeWait : TCPState::Closing;
                else if (allAcked)
                {
                    conn->state = TCPState::FinWait2;
                    conn->finRetries = 0;
                    conn->finLastTxMs = 0;
                }
            }
            else if (conn->state == TCPState::FinWait2 && fin)
                conn->state = TCPState::TimeWait;
            else if (conn->state == TCPState::Closing && allAcked)
                conn->state = TCPState::TimeWait;
            else if (conn->state == TCPState::LastAck && allAcked)
                conn->state = TCPState::Closed;
        }
            break;

        default:
            break;
        }
    }

    QC::u16 TCP::allocatePort()
    {
        QC::u16 port = m_nextPort++;
        if (m_nextPort >= 65535)
            m_nextPort = 49152;
        return port;
    }

    TCPConnection *TCP::findConnection(IPv4Address remoteAddr, QC::u16 remotePort,
                                       QC::u16 localPort)
    {
        for (QC::usize i = 0; i < MAX_CONNECTIONS; i++)
        {
            if (m_connections[i] &&
                m_connections[i]->remoteAddr == remoteAddr &&
                m_connections[i]->remotePort == remotePort &&
                m_connections[i]->localPort == localPort &&
                m_connections[i]->state != TCPState::Listen)
            {
                return m_connections[i];
            }
        }
        return nullptr;
    }

    QC::u16 TCP::calculateChecksum(IPv4Address srcAddr, IPv4Address destAddr,
                                   const void *segment, QC::usize length)
    {
        QC::u32 sum = 0;

        // Pseudo-header (RFC 793): src IP, dst IP, zero, protocol, TCP length.
        QC::u8 pseudo[12];
        pseudo[0] = srcAddr.octets[0];
        pseudo[1] = srcAddr.octets[1];
        pseudo[2] = srcAddr.octets[2];
        pseudo[3] = srcAddr.octets[3];
        pseudo[4] = destAddr.octets[0];
        pseudo[5] = destAddr.octets[1];
        pseudo[6] = destAddr.octets[2];
        pseudo[7] = destAddr.octets[3];
        pseudo[8] = 0;
        pseudo[9] = static_cast<QC::u8>(Protocol::TCP);
        // TCP length in network byte order (big-endian).
        pseudo[10] = static_cast<QC::u8>((length >> 8) & 0xFF);
        pseudo[11] = static_cast<QC::u8>((length >> 0) & 0xFF);

        checksumAddBytes(sum, pseudo, sizeof(pseudo));
        checksumAddBytes(sum, segment, length);

        // Fold
        while (sum >> 16)
        {
            sum = (sum & 0xFFFF) + (sum >> 16);
        }

        const QC::u16 result = static_cast<QC::u16>(~sum);
        return htons(result);
    }

} // namespace QNet
