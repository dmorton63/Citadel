#include "QKAppNet.h"

namespace QK::App
{
    NetManager& NetManager::instance()
    {
        static NetManager manager;
        return manager;
    }

    NetManager::NetManager()
        : m_nextHandle(1)
    {
    }

    NetManager::~NetManager()
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            if (m_slots[i].used)
            {
#ifndef CITADEL_TEST_NO_QNET
                delete m_slots[i].socket;
#endif
                m_slots[i] = SocketSlot{};
            }
        }
    }

    QC::Status NetManager::create(QC::u32 ownerPid, QNet::SocketType type, QC::u64& handle)
    {
        handle = 0;
        if (ownerPid == 0 || type == QNet::SocketType::Raw)
            return QC::Status::InvalidParam;
        if (!kApplicationPortManagerReady)
            return QC::Status::NotSupported;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used)
                continue;
#ifdef CITADEL_TEST_NO_QNET
            slot.used = true;
            slot.handle = m_nextHandle++;
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            slot.ownerPid = ownerPid;
            slot.type = type;
            handle = slot.handle;
            return QC::Status::Success;
#else
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            QNet::Socket* socket = new QNet::Socket(type);
            if (!socket)
                return QC::Status::OutOfMemory;
            slot.used = true;
            slot.handle = m_nextHandle++;
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            slot.ownerPid = ownerPid;
            slot.type = type;
            slot.socket = socket;
            handle = slot.handle;
            return QC::Status::Success;
#endif
        }
        return QC::Status::OutOfMemory;
    }

    QC::Status NetManager::close(QC::u32 ownerPid, QC::u64 handle)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            if (slot.ownerPid != ownerPid)
                return QC::Status::InvalidParam;
#ifndef CITADEL_TEST_NO_QNET
            delete slot.socket;
#endif
            slot = SocketSlot{};
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::closeForOwner(QC::u32 ownerPid)
    {
        QC::usize closed = 0;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.ownerPid != ownerPid)
                continue;
#ifndef CITADEL_TEST_NO_QNET
            delete slot.socket;
#endif
            slot = SocketSlot{};
            ++closed;
        }
        return closed != 0 ? QC::Status::Success : QC::Status::NotFound;
    }

    QC::Status NetManager::bind(QC::u32 ownerPid, QC::u64 handle, const QNet::SocketAddress& address)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
            {
                if (slot.ownerPid != ownerPid)
                    return QC::Status::InvalidParam;
#ifdef CITADEL_TEST_NO_QNET
                return QC::Status::Success;
#else
                return slot.socket->bind(address);
#endif
            }
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::connect(QC::u32 ownerPid, QC::u64 handle, const QNet::SocketAddress& address)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
            {
                if (slot.ownerPid != ownerPid)
                    return QC::Status::InvalidParam;
#ifdef CITADEL_TEST_NO_QNET
                return QC::Status::Success;
#else
                return slot.socket->connect(address);
#endif
            }
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::listen(QC::u32 ownerPid, QC::u64 handle, QC::i32 backlog)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
            {
                if (slot.ownerPid != ownerPid)
                    return QC::Status::InvalidParam;
#ifdef CITADEL_TEST_NO_QNET
                return QC::Status::Success;
#else
                return slot.socket->listen(backlog);
#endif
            }
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::send(QC::u32 ownerPid, QC::u64 handle, const void* bytes, QC::usize length,
                                QC::usize& sent)
    {
        sent = 0;
        if (!bytes && length != 0)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            if (slot.ownerPid != ownerPid)
                return QC::Status::InvalidParam;
#ifdef CITADEL_TEST_NO_QNET
            sent = length;
            return QC::Status::Success;
#else
            const QC::isize count = slot.socket->send(bytes, length);
            if (count < 0)
                return QC::Status::Error;
            sent = static_cast<QC::usize>(count);
            return QC::Status::Success;
#endif
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::recv(QC::u32 ownerPid, QC::u64 handle, void* bytes, QC::usize length,
                                QC::usize& received)
    {
        received = 0;
        if (!bytes && length != 0)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            if (slot.ownerPid != ownerPid)
                return QC::Status::InvalidParam;
#ifdef CITADEL_TEST_NO_QNET
            received = 0;
            return QC::Status::Success;
#else
            const QC::isize count = slot.socket->recv(bytes, length);
            if (count == -2)
                return QC::Status::Success;
            if (count < 0)
                return QC::Status::Busy;
            received = static_cast<QC::usize>(count);
            return QC::Status::Success;
#endif
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::recv(QC::u32 ownerPid, QC::u64 handle, void* bytes, QC::usize length,
                                QC::usize& received, QNet::SocketAddress& source, bool& truncated)
    {
        source.address.value = 0;
        source.port = 0;
        truncated = false;
        const QC::Status status = recv(ownerPid, handle, bytes, length, received);
        if (status != QC::Status::Success)
            return status;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            const SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle || slot.ownerPid != ownerPid)
                continue;
#ifndef CITADEL_TEST_NO_QNET
            source = slot.socket->receivedSource();
            truncated = slot.socket->receiveTruncated();
#endif
            break;
        }
        return QC::Status::Success;
    }

    bool NetManager::copyView(QC::u64 handle, NetSocketView& out) const
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            const SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            out.handle = handle;
            out.ownerPid = slot.ownerPid;
            out.type = slot.type != QNet::SocketType::Raw ? slot.type : QNet::SocketType::Raw;
            out.used = true;
            out.receiveTruncated = slot.socket ? slot.socket->receiveTruncated() : false;
            out.receivedSource = slot.socket ? slot.socket->receivedSource() : QNet::SocketAddress{};
            return true;
        }
        return false;
    }
}
