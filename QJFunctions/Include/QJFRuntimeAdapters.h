#pragma once

#include "QCTypes.h"
#include "QJFCitadelSyscalls.h"

namespace QC::JFunc::Runtime
{
    enum class AdapterError : QC::u8
    {
        Success,
        InvalidArgument,
        NotImplemented,
        PlatformError,
    };

    struct AdapterResult
    {
        AdapterError error = AdapterError::Success;
        QC::i64 rawPlatformCode = 0;
    };

    AdapterResult fsExists(const char* path, bool& outExists);
    AdapterResult fsReadText(const char* path, char* outBuffer,
                             QC::usize bufferCapacity, QC::usize& outLength);
    AdapterResult fsWriteText(const char* path, const char* text,
                              QC::usize length, QC::usize& outLength);
    AdapterResult timeMonotonicNs(QC::u64& outNs);
}
