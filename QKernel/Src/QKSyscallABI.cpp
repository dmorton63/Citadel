#include "QKSyscallABI.h"
#include "QKAppProcessManager.h"
#include "QKAppIpc.h"
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
#include "QKAppNet.h"
#endif
#include "QKCapLoader.h"
#include "QKMemVMM.h"
#include "QKTime.h"
#ifndef CITADEL_TEST_NO_QFS_SYSCALLS
#include "QFSDirectory.h"
#include "QFSFile.h"
#include "QFSVFS.h"
#endif

namespace QK::Syscall
{

    namespace
    {
        constexpr QC::i64 kErrNotImplemented = static_cast<QC::i64>(Error::NotImplemented);

#ifndef CITADEL_TEST_NO_QFS_SYSCALLS
        struct HandleSlot
        {
            bool used = false;
            bool directory = false;
            QFS::File* file = nullptr;
            QFS::Directory* dir = nullptr;
        };

        HandleSlot g_handles[64]{};

        bool copyUserPath(QC::u64 address, char* out, QC::usize capacity)
        {
            if (!address || !out || capacity == 0)
                return false;
            if (Memory::VMM::instance().copyFromUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    out, static_cast<QC::VirtAddr>(address), capacity) != QC::Status::Success)
                return false;
            for (QC::usize i = 0; i < capacity; ++i)
            {
                if (out[i] == '\0')
                    return i != 0;
            }
            return false;
        }

        QC::u64 allocateHandle(QFS::File* file)
        {
            for (QC::usize i = 0; i < 64; ++i)
            {
                if (!g_handles[i].used)
                {
                    g_handles[i] = {true, false, file, nullptr};
                    return i + 1;
                }
            }
            return 0;
        }

        QC::u64 allocateDirHandle(QFS::Directory* dir)
        {
            for (QC::usize i = 0; i < 64; ++i)
            {
                if (!g_handles[i].used)
                {
                    g_handles[i] = {true, true, nullptr, dir};
                    return i + 1;
                }
            }
            return 0;
        }

        HandleSlot* findHandle(QC::u64 handle)
        {
            if (handle == 0 || handle > 64)
                return nullptr;
            HandleSlot& slot = g_handles[handle - 1];
            return slot.used ? &slot : nullptr;
        }

#endif
        bool permissionForCurrentProcess(QC::u64 required)
        {
            const QC::u32 pid = QK::App::ProcessManager::instance().currentPid();
            if (pid == 0)
                return false;
            QK::App::ProcessSlotView slot{};
            if (!QK::App::ProcessManager::instance().copySlot(pid, slot))
                return false;
            return (slot.permissions & required) != 0;
        }
        bool permissionsForCurrentProcess(QC::u64 required)
        {
            const QC::u32 pid = QK::App::ProcessManager::instance().currentPid();
            if (pid == 0)
                return false;
            QK::App::ProcessSlotView slot{};
            if (!QK::App::ProcessManager::instance().copySlot(pid, slot))
                return false;
            return (slot.permissions & required) == required;
        }
    }

    QC::i64 dispatch(QC::u16 sysId,
                     QC::u64 a0,
                     QC::u64 a1,
                     QC::u64 a2,
                     QC::u64 a3,
                     QC::u64 a4,
                     QC::u64 a5)
    {
        (void)a0;
        (void)a1;
        (void)a2;
        (void)a3;
        (void)a4;
        (void)a5;

        switch (sysId)
        {
        case Id::ProcessSelf:
        {
            const QC::u32 pid = QK::App::ProcessManager::instance().currentPid();
            return pid != 0 ? static_cast<QC::i64>(pid)
                            : static_cast<QC::i64>(Error::NotFound);
        }
        case Id::ProcessWait:
        {
            const QC::u32 pid = static_cast<QC::u32>(a0);
            if (pid == 0 || a2 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QK::App::ProcessSlotView slot{};
            if (!QK::App::ProcessManager::instance().copySlot(pid, slot))
                return static_cast<QC::i64>(Error::NotFound);
            if (slot.state != QK::App::ProcessSlotState::Exited)
                return static_cast<QC::i64>(Error::WouldBlock);
            QC::i32 exitCode = 0;
            const QC::Status copyStatus = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a2), &slot.exitCode, sizeof(slot.exitCode));
            if (copyStatus != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status status =
                QK::App::ProcessManager::instance().reap(pid, exitCode);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
#ifndef CITADEL_TEST_NO_QFS_SYSCALLS
        case Id::ProcessSpawn:
        {
            if (!permissionForCurrentProcess(Cap::PermissionProcessSpawn))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            return static_cast<QC::i64>(Error::NotImplemented);
        }
#else
        case Id::ProcessSpawn:
            return static_cast<QC::i64>(Error::NotImplemented);
#endif
        case Id::ProcessSleep:
        {
            if (!QK::Time::available())
                return static_cast<QC::i64>(Error::NotImplemented);
            const QC::u64 durationNs = a0;
            QC::u64 durationMs = durationNs / 1000000ULL;
            if (durationNs != 0 && durationMs == 0)
                durationMs = 1;
            QK::Time::sleep(durationMs);
            return 0;
        }
        case Id::TimeMonotonicNs:
        {
            if (!QK::Time::available())
                return static_cast<QC::i64>(Error::NotImplemented);
            const QC::u64 ms = QK::Time::milliseconds();
            if (ms > (~static_cast<QC::u64>(0) / 1000000ULL))
                return static_cast<QC::i64>(Error::Unknown);
            return static_cast<QC::i64>(ms * 1000000ULL);
        }
        case Id::TimeRealtimeNs:
            return static_cast<QC::i64>(Error::NotImplemented);
        case Id::TimeTimerCreate:
        case Id::TimeTimerWait:
            return static_cast<QC::i64>(Error::NotImplemented);
#ifndef CITADEL_TEST_NO_QFS_SYSCALLS
        case Id::FileOpen:
        {
            char path[256]{};
            auto* outHandle = reinterpret_cast<QC::u64*>(a3);
            if (!copyUserPath(a0, path, sizeof(path)) || !a3)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::u32 flags = static_cast<QC::u32>(a1);
            const QC::u64 required =
                (flags & (0x0002 | 0x0004 | 0x0008 | 0x0010)) != 0
                    ? Cap::PermissionFsWrite
                    : Cap::PermissionFsRead;
            if (!permissionForCurrentProcess(required))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            QFS::OpenMode mode = QFS::OpenMode::Read;
            if ((flags & 0x0002) != 0)
                mode = mode | QFS::OpenMode::Write;
            if ((flags & 0x0004) != 0)
                mode = mode | QFS::OpenMode::Create;
            if ((flags & 0x0008) != 0)
                mode = mode | QFS::OpenMode::Truncate;
            if ((flags & 0x0010) != 0)
                mode = mode | QFS::OpenMode::Append;
            QFS::File* file = QFS::VFS::instance().open(path, mode);
            if (!file)
                return static_cast<QC::i64>(Error::NotFound);
            const QC::u64 handle = allocateHandle(file);
            if (!handle)
            {
                (void)QFS::VFS::instance().close(file);
                return static_cast<QC::i64>(Error::NoMemory);
            }
            const QC::Status st = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a3), &handle, sizeof(handle));
            if (st != QC::Status::Success)
            {
                HandleSlot* slot = findHandle(handle);
                if (slot)
                {
                    (void)QFS::VFS::instance().close(slot->file);
                    slot->used = false;
                }
                return static_cast<QC::i64>(Error::InvalidArg);
            }
            return 0;
        }
        case Id::FileClose:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsRead | Cap::PermissionFsWrite))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            HandleSlot* slot = findHandle(a0);
            if (!slot)
                return static_cast<QC::i64>(Error::BadHandle);
            QC::Status st = QC::Status::Success;
            if (slot->directory)
                st = QFS::VFS::instance().closeDir(slot->dir);
            else
                st = QFS::VFS::instance().close(slot->file);
            slot->used = false;
            return st == QC::Status::Success ? 0
                                             : static_cast<QC::i64>(Error::Unknown);
        }
        case Id::FileRead:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsRead))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            HandleSlot* slot = findHandle(a0);
            if (!slot || slot->directory)
                return static_cast<QC::i64>(Error::BadHandle);
            const QC::usize len = static_cast<QC::usize>(a2);
            if (len == 0 || len > 64 * 1024 || a1 == 0 || a3 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u8 buffer[4096];
            QC::usize copied = 0;
            while (copied < len)
            {
                const QC::usize chunk = len - copied > sizeof(buffer) ? sizeof(buffer) : len - copied;
                const QC::isize n = slot->file->read(buffer, chunk);
                if (n < 0)
                    return static_cast<QC::i64>(Error::Io);
                if (n == 0)
                    break;
                if (Memory::VMM::instance().copyToUser(
                        Memory::VMM::instance().currentAddressSpace(),
                        static_cast<QC::VirtAddr>(a1 + copied), buffer,
                        static_cast<QC::usize>(n)) != QC::Status::Success)
                    return static_cast<QC::i64>(Error::InvalidArg);
                copied += static_cast<QC::usize>(n);
                if (static_cast<QC::usize>(n) < chunk)
                    break;
            }
            const QC::u64 outCount = copied;
            const QC::Status st = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a3), &outCount, sizeof(outCount));
            return st == QC::Status::Success ? 0
                                             : static_cast<QC::i64>(Error::InvalidArg);
        }
        case Id::FileWrite:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsWrite))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            HandleSlot* slot = findHandle(a0);
            if (!slot || slot->directory)
                return static_cast<QC::i64>(Error::BadHandle);
            const QC::usize len = static_cast<QC::usize>(a2);
            if (len == 0 || len > 64 * 1024 || a1 == 0 || a3 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u8 buffer[4096];
            QC::usize copied = 0;
            while (copied < len)
            {
                const QC::usize chunk = len - copied > sizeof(buffer) ? sizeof(buffer) : len - copied;
                if (Memory::VMM::instance().copyFromUser(
                        Memory::VMM::instance().currentAddressSpace(), buffer,
                        static_cast<QC::VirtAddr>(a1 + copied), chunk) != QC::Status::Success)
                    return static_cast<QC::i64>(Error::InvalidArg);
                const QC::isize n = slot->file->write(buffer, chunk);
                if (n < 0)
                    return static_cast<QC::i64>(Error::Io);
                copied += static_cast<QC::usize>(n);
                if (static_cast<QC::usize>(n) < chunk)
                    break;
            }
            const QC::u64 outCount = copied;
            const QC::Status st = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a3), &outCount, sizeof(outCount));
            return st == QC::Status::Success ? 0
                                             : static_cast<QC::i64>(Error::InvalidArg);
        }
        case Id::FileSeek:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsWrite))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            HandleSlot* slot = findHandle(a0);
            if (!slot || slot->directory)
                return static_cast<QC::i64>(Error::BadHandle);
            const QC::u32 whence = static_cast<QC::u32>(a2);
            QFS::SeekOrigin origin;
            if (whence == 0)
                origin = QFS::SeekOrigin::Begin;
            else if (whence == 1)
                origin = QFS::SeekOrigin::Current;
            else if (whence == 2)
                origin = QFS::SeekOrigin::End;
            else
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::i64 position = slot->file->seek(static_cast<QC::i64>(a1), origin);
            if (position < 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::u64 outPosition = static_cast<QC::u64>(position);
            if (!a3)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status st = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a3), &outPosition, sizeof(outPosition));
            return st == QC::Status::Success ? 0
                                             : static_cast<QC::i64>(Error::InvalidArg);
        }
        case Id::FileStat:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsRead))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            char path[256]{};
            if (!copyUserPath(a0, path, sizeof(path)) || a1 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QFS::FileInfo info{};
            const QC::Status st = QFS::VFS::instance().stat(path, &info);
            if (st == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::NotFound);
            if (st != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            FileStat out{};
            out.size = info.size;
            out.mtimeNs = info.modifiedTime;
            out.mode = info.permissions;
            out.type = static_cast<QC::u32>(info.type);
            const QC::Status copySt = Memory::VMM::instance().copyToUser(
                Memory::VMM::instance().currentAddressSpace(),
                static_cast<QC::VirtAddr>(a1), &out, sizeof(out));
            return copySt == QC::Status::Success ? 0
                                                 : static_cast<QC::i64>(Error::InvalidArg);
        }
        case Id::FileRemove:
        {
            if (!permissionForCurrentProcess(Cap::PermissionFsWrite))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            char path[256]{};
            if (!copyUserPath(a0, path, sizeof(path)))
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status st = QFS::VFS::instance().remove(path);
            if (st == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::NotFound);
            if (st != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
        case Id::FileRename:
            return static_cast<QC::i64>(Error::NotImplemented);
        case Id::FileList:
        {
            char path[256]{};
            if (!copyUserPath(a0, path, sizeof(path)))
                return static_cast<QC::i64>(Error::InvalidArg);
            QFS::Directory* dir = QFS::VFS::instance().openDir(path);
            if (!dir)
                return static_cast<QC::i64>(Error::NotFound);
            const QC::u64 handle = allocateDirHandle(dir);
            if (!handle)
            {
                (void)QFS::VFS::instance().closeDir(dir);
                return static_cast<QC::i64>(Error::NoMemory);
            }
            (void)QFS::VFS::instance().closeDir(dir);
            g_handles[handle - 1].used = false;
            return static_cast<QC::i64>(Error::NotImplemented);
        }
#else
        case Id::FileOpen:
        case Id::FileClose:
        case Id::FileRead:
        case Id::FileWrite:
        case Id::FileSeek:
        case Id::FileStat:
        case Id::FileList:
        case Id::FileRemove:
        case Id::FileRename:
            return static_cast<QC::i64>(Error::NotImplemented);
#endif
        case Id::ProcessExit:
            return kErrNotImplemented;
        case Id::ThreadSelf:
        case Id::ThreadCreate:
        case Id::ThreadJoin:
        case Id::ThreadYield:
        case Id::MemoryMap:
        case Id::MemoryUnmap:
        case Id::MemoryProtect:
        case Id::MemoryMapShared:
        case Id::IpcChannelCreate:
        {
            const QC::u32 pid = App::ProcessManager::instance().currentPid();
            if (pid == 0)
                return static_cast<QC::i64>(Error::NotFound);
            if (a1 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u64 rx = 0;
            QC::u64 tx = 0;
            const QC::Status status = App::IpcManager::instance().create(
                pid, static_cast<QC::u32>(a0), rx, tx);
            if (status == QC::Status::OutOfMemory)
                return static_cast<QC::i64>(Error::NoMemory);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            QC::u64 handles[2] = {rx, tx};
            if (Memory::VMM::instance().copyToUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    static_cast<QC::VirtAddr>(a1), handles,
                    sizeof(handles)) != QC::Status::Success)
            {
                (void)App::IpcManager::instance().close(rx);
                (void)App::IpcManager::instance().close(tx);
                return static_cast<QC::i64>(Error::InvalidArg);
            }
            return 0;
        }
        case Id::IpcSend:
        {
            QC::u8 buffer[4096];
            const QC::u64 len = a2;
            if (len == 0 || len > sizeof(buffer) || a1 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            if (Memory::VMM::instance().copyFromUser(
                    Memory::VMM::instance().currentAddressSpace(), buffer,
                    static_cast<QC::VirtAddr>(a1),
                    static_cast<QC::usize>(len)) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::usize sent = 0;
            const QC::Status status = App::IpcManager::instance().send(
                static_cast<QC::u64>(a0), buffer,
                static_cast<QC::usize>(len), sent);
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadState);
            if (status == QC::Status::Busy)
                return static_cast<QC::i64>(Error::WouldBlock);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return static_cast<QC::i64>(sent);
        }
        case Id::IpcRecv:
        {
            const QC::u64 cap = a2;
            if (cap == 0 || cap > 4096 || a1 == 0 || a3 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u8 buffer[4096];
            QC::usize received = 0;
            const QC::Status status = App::IpcManager::instance().recv(
                static_cast<QC::u64>(a0), buffer,
                static_cast<QC::usize>(cap), received);
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadState);
            if (status == QC::Status::Busy)
                return static_cast<QC::i64>(Error::WouldBlock);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            if (Memory::VMM::instance().copyToUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    static_cast<QC::VirtAddr>(a1), buffer,
                    received) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::u64 outCount = received;
            if (Memory::VMM::instance().copyToUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    static_cast<QC::VirtAddr>(a3), &outCount,
                    sizeof(outCount)) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            return static_cast<QC::i64>(received);
        }
            return kErrNotImplemented;
        case Id::NetSocket:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetClient |
                                             Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a3 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::u32 socketType = static_cast<QC::u32>(a1);
            QNet::SocketType type;
            if (socketType == 1)
                type = QNet::SocketType::Stream;
            else if (socketType == 2)
                type = QNet::SocketType::Datagram;
            else
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::u32 pid = App::ProcessManager::instance().currentPid();
            if (pid == 0)
                return static_cast<QC::i64>(Error::NotFound);
            QC::u64 handle = 0;
            const QC::Status status = App::NetManager::instance().create(pid, type, handle);
            if (status == QC::Status::NotSupported)
                return static_cast<QC::i64>(Error::NotImplemented);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::NoMemory);
            if (Memory::VMM::instance().copyToUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    static_cast<QC::VirtAddr>(a3), &handle,
                    sizeof(handle)) != QC::Status::Success)
            {
                (void)App::NetManager::instance().close(pid, handle);
                return static_cast<QC::i64>(Error::InvalidArg);
            }
            return 0;
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetConnect:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetClient))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0 || a1 == 0 || a2 != 6)
                return static_cast<QC::i64>(Error::InvalidArg);
            QNet::SocketAddress address{};
            if (Memory::VMM::instance().copyFromUser(
                    Memory::VMM::instance().currentAddressSpace(), &address.address,
                    static_cast<QC::VirtAddr>(a1), 4) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u16 port = 0;
            if (Memory::VMM::instance().copyFromUser(
                    Memory::VMM::instance().currentAddressSpace(), &port,
                    static_cast<QC::VirtAddr>(a1 + 4), 2) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            address.port = port;
            const QC::Status status =
                App::NetManager::instance().connect(
                    App::ProcessManager::instance().currentPid(),
                    static_cast<QC::u64>(a0), address);
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetBind:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0 || a1 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            QNet::SocketAddress address{};
            if (Memory::VMM::instance().copyFromUser(
                    Memory::VMM::instance().currentAddressSpace(), &address,
                    static_cast<QC::VirtAddr>(a1), sizeof(address)) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status status =
                App::NetManager::instance().bind(
                    App::ProcessManager::instance().currentPid(),
                    static_cast<QC::u64>(a0), address);
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetListen:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status status =
                App::NetManager::instance().listen(
                    App::ProcessManager::instance().currentPid(),
                    static_cast<QC::u64>(a0),
                                                   static_cast<QC::i32>(a1));
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetAccept:
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            (void)a0;
            (void)a1;
            (void)a2;
            return static_cast<QC::i64>(Error::NotImplemented);
        }
        case Id::NetSend:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetClient |
                                             Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0 || a1 == 0 || a2 == 0 || a2 > 64 * 1024)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u8 buffer[4096];
            QC::usize sent = 0;
            QC::u64 remaining = a2;
            QC::u64 source = a1;
            while (remaining != 0)
            {
                const QC::u64 chunk = remaining > sizeof(buffer) ? sizeof(buffer) : remaining;
                if (Memory::VMM::instance().copyFromUser(
                        Memory::VMM::instance().currentAddressSpace(), buffer,
                        static_cast<QC::VirtAddr>(source),
                        static_cast<QC::usize>(chunk)) != QC::Status::Success)
                    return static_cast<QC::i64>(Error::InvalidArg);
                QC::usize chunkSent = 0;
                const QC::Status status = App::NetManager::instance().send(
                    App::ProcessManager::instance().currentPid(),
                    static_cast<QC::u64>(a0), buffer,
                    static_cast<QC::usize>(chunk), chunkSent);
                if (status == QC::Status::NotFound)
                    return static_cast<QC::i64>(Error::BadHandle);
                if (status == QC::Status::InvalidParam)
                    return static_cast<QC::i64>(Error::BadHandle);
                if (status != QC::Status::Success)
                    return status == QC::Status::Busy
                               ? static_cast<QC::i64>(Error::WouldBlock)
                               : static_cast<QC::i64>(Error::Unknown);
                sent += chunkSent;
                if (chunkSent != chunk)
                    break;
                source += chunk;
                remaining -= chunk;
            }
            if (a4 != 0)
            {
                const QC::u64 outWritten = sent;
                if (Memory::VMM::instance().copyToUser(
                        Memory::VMM::instance().currentAddressSpace(),
                        static_cast<QC::VirtAddr>(a4), &outWritten,
                        sizeof(outWritten)) != QC::Status::Success)
                    return static_cast<QC::i64>(Error::InvalidArg);
            }
            return static_cast<QC::i64>(sent);
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetRecv:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetClient |
                                             Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0 || a1 == 0 || a2 == 0 || a2 > 64 * 1024)
                return static_cast<QC::i64>(Error::InvalidArg);
            QC::u8 buffer[4096];
            QC::usize received = 0;
            QNet::SocketAddress source{};
            bool truncated = false;
            const QC::u64 cap = a2 > sizeof(buffer) ? sizeof(buffer) : a2;
            const QC::Status status = App::NetManager::instance().recv(
                App::ProcessManager::instance().currentPid(),
                static_cast<QC::u64>(a0), buffer,
                static_cast<QC::usize>(cap), received, source, truncated);
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::Busy)
                return static_cast<QC::i64>(Error::WouldBlock);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            if (Memory::VMM::instance().copyToUser(
                    Memory::VMM::instance().currentAddressSpace(),
                    static_cast<QC::VirtAddr>(a1), buffer,
                    received) != QC::Status::Success)
                return static_cast<QC::i64>(Error::InvalidArg);
            if (a4 != 0)
            {
                if ((a3 & 1u) != 0)
                {
                    NetRecvMetadata metadata = makeNetRecvMetadata(
                        received, source.address.value, source.port, truncated);
                    if (Memory::VMM::instance().copyToUser(
                            Memory::VMM::instance().currentAddressSpace(),
                            static_cast<QC::VirtAddr>(a4), &metadata,
                            sizeof(metadata)) != QC::Status::Success)
                        return static_cast<QC::i64>(Error::InvalidArg);
                }
                else
                {
                    const QC::u64 outRead = received;
                    if (Memory::VMM::instance().copyToUser(
                            Memory::VMM::instance().currentAddressSpace(),
                            static_cast<QC::VirtAddr>(a4), &outRead,
                            sizeof(outRead)) != QC::Status::Success)
                        return static_cast<QC::i64>(Error::InvalidArg);
                }
            }
            return static_cast<QC::i64>(received);
        }
#else
            return kErrNotImplemented;
#endif
        case Id::NetClose:
#ifndef CITADEL_TEST_NO_NET_SYSCALLS
        {
            if (!permissionForCurrentProcess(Cap::PermissionNetClient |
                                             Cap::PermissionNetServer))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            if (a0 == 0)
                return static_cast<QC::i64>(Error::InvalidArg);
            const QC::Status status =
                App::NetManager::instance().close(
                    App::ProcessManager::instance().currentPid(),
                    static_cast<QC::u64>(a0));
            if (status == QC::Status::NotFound)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status == QC::Status::InvalidParam)
                return static_cast<QC::i64>(Error::BadHandle);
            if (status != QC::Status::Success)
                return static_cast<QC::i64>(Error::Unknown);
            return 0;
        }
#else
            return kErrNotImplemented;
#endif
        case Id::UiWindowCreate:
        case Id::UiWindowDestroy:
        case Id::UiWindowShow:
        case Id::UiWindowSetTitle:
        case Id::GfxSurfaceCreate:
        case Id::GfxSurfacePresent:
        case Id::GfxUploadBuffer:
        case Id::GfxResize:
        {
            if (!permissionForCurrentProcess(Cap::PermissionUiWindow))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            return kErrNotImplemented;
        }
        case Id::UiEventPoll:
        {
            if (!permissionsForCurrentProcess(Cap::PermissionUiWindow |
                                              Cap::PermissionDeviceInput))
                return static_cast<QC::i64>(Error::CapabilityDenied);
            return kErrNotImplemented;
        }
        case Id::SecCapQuery:
        case Id::SecTokenInfo:
        case Id::SecAttestSelf:
            return kErrNotImplemented;
        default:
            return static_cast<QC::i64>(Error::InvalidArg);
        }
    }

} // namespace QK::Syscall