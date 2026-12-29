#pragma once

#include "QCTypes.h"

namespace QK::App
{
    enum class IpcError : QC::u8
    {
        Success,
        InvalidArgument,
        NoMemory,
        WouldBlock,
        BadHandle,
        Closed,
    };

    struct IpcChannelView
    {
        QC::u64 handle = 0;
        QC::u32 ownerPid = 0;
        QC::u32 peerPid = 0;
        bool used = false;
    };

    class IpcManager
    {
    public:
        static IpcManager& instance();

        QC::Status create(QC::u32 ownerPid, QC::u32 peerPid,
                          QC::u64& rxHandle, QC::u64& txHandle);
        QC::Status close(QC::u64 handle);
        QC::usize closeForOwner(QC::u32 ownerPid);
        QC::Status send(QC::u64 handle, const QC::u8* bytes,
                        QC::usize length, QC::usize& sent);
        QC::Status recv(QC::u64 handle, QC::u8* bytes,
                        QC::usize capacity, QC::usize& received);
        bool copyView(QC::u64 handle, IpcChannelView& out) const;

    private:
        static constexpr QC::usize kMaxChannels = 32;
        static constexpr QC::usize kQueueBytes = 4096;

        struct Channel
        {
            bool used = false;
            QC::u64 rxHandle = 0;
            QC::u64 txHandle = 0;
            QC::u32 ownerPid = 0;
            QC::u32 peerPid = 0;
            QC::u8 closedRx = 0;
            QC::u8 closedTx = 0;
            QC::u8 queue[kQueueBytes]{};
            QC::usize readOffset = 0;
            QC::usize writeOffset = 0;
            QC::usize queued = 0;
        };

        IpcManager();
        ~IpcManager();
        IpcManager(const IpcManager&) = delete;
        IpcManager& operator=(const IpcManager&) = delete;

        QC::u64 m_nextHandle = 1;
        Channel m_channels[kMaxChannels];
    };
}
