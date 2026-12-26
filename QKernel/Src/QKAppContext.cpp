#include "QKAppContext.h"
#include "QKAppABI.h"
#include "QKMemPMM.h"
#include "QCString.h"

namespace QK::App
{
    namespace
    {
        constexpr QC::VirtAddr kUserLimit = 0x0000800000000000ull;

        QC::Status measureString(const char* value, QC::usize& used)
        {
            if (!value)
                return QC::Status::InvalidParam;
            while (used < Memory::PAGE_SIZE)
            {
                ++used;
                if (*value++ == '\0')
                    return QC::Status::Success;
            }
            return QC::Status::OutOfMemory;
        }

        void copyString(QC::u8* destination, QC::usize& offset, const char* value)
        {
            while (true)
            {
                const char byte = *value++;
                destination[offset++] = static_cast<QC::u8>(byte);
                if (byte == '\0')
                    return;
            }
        }
    }

    QC::Status buildContextPage(void* destination, QC::usize destinationSize, QC::VirtAddr userAddress,
                                const ContextInput& input)
    {
        constexpr QC::usize maxPointers = (Memory::PAGE_SIZE - sizeof(AppContext)) / sizeof(QC::u64);
        if (!destination || destinationSize < Memory::PAGE_SIZE || userAddress < Memory::PAGE_SIZE ||
            (userAddress & (Memory::PAGE_SIZE - 1)) != 0 ||
            userAddress > kUserLimit - Memory::PAGE_SIZE ||
            (input.argc && !input.argv) || (input.envc && !input.envv) || !input.cwd)
            return QC::Status::InvalidParam;
        if (input.argc > maxPointers - 2 || input.envc > maxPointers - 2 - input.argc)
            return QC::Status::OutOfMemory;

        const QC::usize argvOffset = sizeof(AppContext);
        const QC::usize envvOffset = argvOffset + (input.argc + 1) * sizeof(QC::u64);
        QC::usize used = envvOffset + (input.envc + 1) * sizeof(QC::u64);
        for (QC::usize i = 0; i < input.argc; ++i)
        {
            const QC::Status status = measureString(input.argv[i], used);
            if (status != QC::Status::Success)
                return status;
        }
        for (QC::usize i = 0; i < input.envc; ++i)
        {
            const QC::Status status = measureString(input.envv[i], used);
            if (status != QC::Status::Success)
                return status;
        }
        const QC::Status status = measureString(input.cwd, used);
        if (status != QC::Status::Success)
            return status;

        auto* page = static_cast<QC::u8*>(destination);
        QC::String::memset(page, 0, Memory::PAGE_SIZE);
        const QC::i32 argc = static_cast<QC::i32>(input.argc);
        const QC::i32 envc = static_cast<QC::i32>(input.envc);
        const QC::u64 argv = userAddress + argvOffset;
        const QC::u64 envv = userAddress + envvOffset;
        QC::String::memcpy(page + offsetof(AppContext, argc), &argc, sizeof(argc));
        QC::String::memcpy(page + offsetof(AppContext, argv), &argv, sizeof(argv));
        QC::String::memcpy(page + offsetof(AppContext, envc), &envc, sizeof(envc));
        QC::String::memcpy(page + offsetof(AppContext, envv), &envv, sizeof(envv));
        QC::usize offset = envvOffset + (input.envc + 1) * sizeof(QC::u64);
        for (QC::usize i = 0; i < input.argc; ++i)
        {
            const QC::u64 pointer = userAddress + offset;
            QC::String::memcpy(page + argvOffset + i * sizeof(pointer), &pointer, sizeof(pointer));
            copyString(page, offset, input.argv[i]);
        }
        for (QC::usize i = 0; i < input.envc; ++i)
        {
            const QC::u64 pointer = userAddress + offset;
            QC::String::memcpy(page + envvOffset + i * sizeof(pointer), &pointer, sizeof(pointer));
            copyString(page, offset, input.envv[i]);
        }
        const QC::u64 cwd = userAddress + offset;
        QC::String::memcpy(page + offsetof(AppContext, cwd), &cwd, sizeof(cwd));
        copyString(page, offset, input.cwd);
        return QC::Status::Success;
    }

    QC::Status buildInitialStackPage(void* destination, QC::usize destinationSize,
                                     QC::VirtAddr userAddress, QC::VirtAddr stackTop,
                                     QC::VirtAddr returnAddress, QC::VirtAddr& initialStack)
    {
        constexpr QC::usize redZoneSize = 128;
        if (!destination || destinationSize < Memory::PAGE_SIZE ||
            userAddress < Memory::PAGE_SIZE ||
            (userAddress & (Memory::PAGE_SIZE - 1)) != 0 ||
            userAddress > kUserLimit - Memory::PAGE_SIZE ||
            stackTop < userAddress + redZoneSize + sizeof(QC::u64) ||
            stackTop > userAddress + Memory::PAGE_SIZE || stackTop >= kUserLimit ||
            (stackTop & 15) != 0 ||
            returnAddress < Memory::PAGE_SIZE || returnAddress >= kUserLimit)
            return QC::Status::InvalidParam;

        auto* page = static_cast<QC::u8*>(destination);
        const QC::VirtAddr stack = stackTop - sizeof(QC::u64);
        QC::String::memset(page, 0, Memory::PAGE_SIZE);
        QC::String::memcpy(page + (stack - userAddress), &returnAddress, sizeof(returnAddress));
        initialStack = stack;
        return QC::Status::Success;
    }
}
