#pragma once

#include "QCTypes.h"
#include "QNetSocket.h"

namespace QK::App
{
    struct NetSocketView
    {
        QC::u64 handle = 0;
        QC::u32 ownerPid = 0;
        QNet::SocketType type = QNet::SocketType::Raw;
        bool used = false;
        bool receiveTruncated = false;
        QNet::SocketAddress receivedSource{};
    };

    class NetManager
    {
    public:
        static NetManager& instance();

        QC::Status create(QC::u32 ownerPid, QNet::SocketType type, QC::u64& handle);
        QC::Status close(QC::u32 ownerPid, QC::u64 handle);
        QC::Status closeForOwner(QC::u32 ownerPid);
        QC::Status bind(QC::u32 ownerPid, QC::u64 handle, const QNet::SocketAddress& address);
        QC::Status connect(QC::u32 ownerPid, QC::u64 handle, const QNet::SocketAddress& address);
        QC::Status listen(QC::u32 ownerPid, QC::u64 handle, QC::i32 backlog);
        QC::Status send(QC::u32 ownerPid, QC::u64 handle, const void* bytes, QC::usize length,
                        QC::usize& sent);
        QC::Status recv(QC::u32 ownerPid, QC::u64 handle, void* bytes, QC::usize length,
                        QC::usize& received);
        QC::Status recv(QC::u32 ownerPid, QC::u64 handle, void* bytes, QC::usize length,
                        QC::usize& received, QNet::SocketAddress& source, bool& truncated);
        bool copyView(QC::u64 handle, NetSocketView& out) const;

    private:
        static constexpr QC::usize kMaxSockets = 64;
        // Disabled until Port Manager enforces issued capabilities and ownership.
        static constexpr bool kApplicationPortManagerReady = false;

        struct SocketSlot
        {
            bool used = false;
            QC::u64 handle = 0;
            QC::u32 ownerPid = 0;
            QNet::SocketType type = QNet::SocketType::Raw;
            QNet::Socket* socket = nullptr;
        };

        NetManager();
        ~NetManager();
        NetManager(const NetManager&) = delete;
        NetManager& operator=(const NetManager&) = delete;

        QC::u64 m_nextHandle = 1;
        SocketSlot m_slots[kMaxSockets];
    };
}
