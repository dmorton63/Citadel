#include "QKAppIpc.h"

namespace QK::App
{
    IpcManager& IpcManager::instance()
    {
        static IpcManager manager;
        return manager;
    }

    IpcManager::IpcManager()
        : m_nextHandle(1)
    {
    }

    IpcManager::~IpcManager()
    {
    }

    QC::Status IpcManager::create(QC::u32 ownerPid, QC::u32 peerPid,
                                  QC::u64& rxHandle, QC::u64& txHandle)
    {
        rxHandle = 0;
        txHandle = 0;
        if (ownerPid == 0)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            Channel& channel = m_channels[i];
            if (channel.used)
                continue;
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            QC::u64 rx = m_nextHandle++;
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            QC::u64 tx = m_nextHandle++;
            if (m_nextHandle == 0)
                m_nextHandle = 1;
            channel = Channel{};
            channel.used = true;
            channel.rxHandle = rx;
            channel.txHandle = tx;
            channel.ownerPid = ownerPid;
            channel.peerPid = peerPid;
            rxHandle = rx;
            txHandle = tx;
            return QC::Status::Success;
        }
        return QC::Status::OutOfMemory;
    }

    QC::Status IpcManager::close(QC::u64 handle)
    {
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            Channel& channel = m_channels[i];
            if (!channel.used)
                continue;
            if (handle == channel.rxHandle)
            {
                channel.closedRx = 1;
                if (channel.closedTx)
                    channel.used = false;
                return QC::Status::Success;
            }
            if (handle == channel.txHandle)
            {
                channel.closedTx = 1;
                if (channel.closedRx)
                    channel.used = false;
                return QC::Status::Success;
            }
        }
        return QC::Status::NotFound;
    }

    QC::Status IpcManager::send(QC::u64 handle, const QC::u8* bytes,
                                QC::usize length, QC::usize& sent)
    {
        sent = 0;
        if (!bytes && length != 0)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            Channel& channel = m_channels[i];
            if (!channel.used || channel.txHandle != handle)
                continue;
            if (channel.closedTx || channel.closedRx)
                return QC::Status::InvalidParam;
            const QC::usize available = kQueueBytes - channel.queued;
            const QC::usize count = length < available ? length : available;
            for (QC::usize j = 0; j < count; ++j)
            {
                channel.queue[channel.writeOffset] = bytes[j];
                channel.writeOffset = (channel.writeOffset + 1) % kQueueBytes;
            }
            channel.queued += count;
            sent = count;
            return count == length ? QC::Status::Success : QC::Status::Busy;
        }
        return QC::Status::NotFound;
    }

    QC::Status IpcManager::recv(QC::u64 handle, QC::u8* bytes,
                                QC::usize capacity, QC::usize& received)
    {
        received = 0;
        if (!bytes && capacity != 0)
            return QC::Status::InvalidParam;
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            Channel& channel = m_channels[i];
            if (!channel.used || channel.rxHandle != handle)
                continue;
            if (channel.closedRx)
                return QC::Status::InvalidParam;
            if (channel.queued == 0)
                return channel.closedTx ? QC::Status::Success : QC::Status::Busy;
            const QC::usize count = capacity < channel.queued ? capacity : channel.queued;
            for (QC::usize j = 0; j < count; ++j)
            {
                bytes[j] = channel.queue[channel.readOffset];
                channel.readOffset = (channel.readOffset + 1) % kQueueBytes;
            }
            channel.queued -= count;
            received = count;
            return QC::Status::Success;
        }
        return QC::Status::NotFound;
    }

    QC::usize IpcManager::closeForOwner(QC::u32 ownerPid)
    {
        QC::usize closed = 0;
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            Channel& channel = m_channels[i];
            if (!channel.used || channel.ownerPid != ownerPid)
                continue;
            channel.used = false;
            ++closed;
        }
        return closed;
    }

    bool IpcManager::copyView(QC::u64 handle, IpcChannelView& out) const
    {
        for (QC::usize i = 0; i < kMaxChannels; ++i)
        {
            const Channel& channel = m_channels[i];
            if (!channel.used)
                continue;
            if (handle == channel.rxHandle || handle == channel.txHandle)
            {
                out = {handle, channel.ownerPid, channel.peerPid, true};
                return true;
            }
        }
        return false;
    }
}
