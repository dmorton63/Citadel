#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>

#include "QJFCitadelSyscalls.h"
#include "QJFRuntimeAdapters.h"

namespace
{
    constexpr QC::u16 kFileOpen = 0x0401;
    constexpr QC::u16 kFileClose = 0x0402;
    constexpr QC::u16 kFileRead = 0x0403;
    constexpr QC::u16 kFileWrite = 0x0404;
    constexpr QC::u16 kTimeMonotonic = 0x0501;

    QC::i64 invoker(QC::u16 sysId, QC::u64 a0, QC::u64 a1,
                    QC::u64 a2, QC::u64 a3, QC::u64, QC::u64)
    {
        switch (sysId)
        {
        case kFileOpen:
        {
            auto* outHandle = reinterpret_cast<QC::u64*>(a3);
            *outHandle = 7;
            return 0;
        }
        case kFileClose:
            return 0;
        case kFileRead:
        {
            static const char text[] = "hello";
            auto* outRead = reinterpret_cast<QC::u64*>(a3);
            std::memcpy(reinterpret_cast<void*>(a1), text, sizeof(text) - 1);
            *outRead = sizeof(text) - 1;
            return 0;
        }
        case kFileWrite:
        {
            auto* outWritten = reinterpret_cast<QC::u64*>(a3);
            *outWritten = static_cast<QC::u64>(a2);
            return 0;
        }
        case kTimeMonotonic:
        {
            auto* outNs = reinterpret_cast<QC::u64*>(a0);
            *outNs = 123456789ULL;
            return 0;
        }
        default:
            return -2;
        }
    }

    QC::i64 missingInvoker(QC::u16 sysId, QC::u64, QC::u64,
                           QC::u64, QC::u64, QC::u64, QC::u64)
    {
        if (sysId == kFileOpen)
            return -6;
        return -2;
    }
}

int main()
{
    QC::JFunc::Sys::setInvoker(invoker);

    bool exists = false;
    auto result = QC::JFunc::Runtime::fsExists("/test.txt", exists);
    assert(result.error == QC::JFunc::Runtime::AdapterError::Success);
    assert(exists);

    char buffer[16] = {};
    QC::usize length = 0;
    result = QC::JFunc::Runtime::fsReadText("/test.txt", buffer, sizeof(buffer), length);
    assert(result.error == QC::JFunc::Runtime::AdapterError::Success);
    assert(length == 5 && std::strcmp(buffer, "hello") == 0);

    QC::usize written = 0;
    result = QC::JFunc::Runtime::fsWriteText("/test.txt", "world", 5, written);
    assert(result.error == QC::JFunc::Runtime::AdapterError::Success);
    assert(written == 5);

    QC::u64 monotonic = 0;
    result = QC::JFunc::Runtime::timeMonotonicNs(monotonic);
    assert(result.error == QC::JFunc::Runtime::AdapterError::Success);
    assert(monotonic == 123456789ULL);

    result = QC::JFunc::Runtime::fsExists("", exists);
    assert(result.error == QC::JFunc::Runtime::AdapterError::InvalidArgument);

    QC::JFunc::Sys::setInvoker(missingInvoker);
    result = QC::JFunc::Runtime::fsExists("/missing.txt", exists);
    assert(result.error == QC::JFunc::Runtime::AdapterError::Success);
    assert(!exists);

    QC::JFunc::Sys::setInvoker(nullptr);
    result = QC::JFunc::Runtime::timeMonotonicNs(monotonic);
    assert(result.error == QC::JFunc::Runtime::AdapterError::NotImplemented);

    return 0;
}
