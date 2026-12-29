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
                delete m_slots[i].socket;
                m_slots[i] = SocketSlot{};
            }
        }
    }

    QC::Status NetManager::create(QC::u32 ownerPid, QNet::SocketType type, QC::u64& handle)
    {
        handle = 0;
        if (ownerPid == 0 || type == QNet::SocketType::Raw)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used)
                continue;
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
            slot.socket = socket;
            handle = slot.handle;
            return QC::Status::Success;
        }
        return QC::Status::OutOfMemory;
    }

    QC::Status NetManager::close(QC::u64 handle)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            delete slot.socket;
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
            delete slot.socket;
            slot = SocketSlot{};
            ++closed;
        }
        return closed != 0 ? QC::Status::Success : QC::Status::NotFound;
    }

    QC::Status NetManager::bind(QC::u64 handle, const QNet::SocketAddress& address)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
                return slot.socket->bind(address);
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::connect(QC::u64 handle, const QNet::SocketAddress& address)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
                return slot.socket->connect(address);
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::listen(QC::u64 handle, QC::i32 backlog)
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            SocketSlot& slot = m_slots[i];
            if (slot.used && slot.handle == handle)
                return slot.socket->listen(backlog);
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::send(QC::u64 handle, const void* bytes, QC::usize length,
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
            const QC::isize count = slot.socket->send(bytes, length);
            if (count < 0)
                return QC::Status::Error;
            sent = static_cast<QC::usize>(count);
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::Status NetManager::recv(QC::u64 handle, void* bytes, QC::usize length,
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
            const QC::isize count = slot.socket->recv(bytes, length);
            if (count < 0)
                return QC::Status::Busy;
            received = static_cast<QC::usize>(count);
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    bool NetManager::copyView(QC::u64 handle, NetSocketView& out) const
    {
        for (QC::usize i = 0; i < kMaxSockets; ++i)
        {
            const SocketSlot& slot = m_slots[i];
            if (!slot.used || slot.handle != handle)
                continue;
            out = {handle, slot.ownerPid, slot.socket->type(), true};
            return true;
        }
        return false;
    }
}
