#include "QJFRuntimeAdapters.h"

namespace QC::JFunc::Runtime
{
    namespace
    {
        constexpr QC::u32 kOpenRead = 0x0001;
        constexpr QC::u32 kOpenWrite = 0x0002;
        constexpr QC::u32 kOpenCreate = 0x0004;
        constexpr QC::u32 kOpenTruncate = 0x0008;

        AdapterResult platformResult(QC::i64 result)
        {
            if (result == -2)
                return {AdapterError::NotImplemented, result};
            if (result < 0)
                return {AdapterError::PlatformError, result};
            return {AdapterError::Success, result};
        }
    }

    AdapterResult fsExists(const char* path, bool& outExists)
    {
        outExists = false;
        if (!path || path[0] == '\0')
            return {AdapterError::InvalidArgument, 0};
        Sys::Handle handle = 0;
        QC::i64 result = Sys::fileOpen(path, kOpenRead, 0, &handle);
        if (result < 0)
        {
            if (result == -6)
                return {AdapterError::Success, result};
            return platformResult(result);
        }
        outExists = true;
        return platformResult(Sys::fileClose(handle));
    }

    AdapterResult fsReadText(const char* path, char* outBuffer,
                             QC::usize bufferCapacity, QC::usize& outLength)
    {
        outLength = 0;
        if (!path || path[0] == '\0' || !outBuffer || bufferCapacity == 0)
            return {AdapterError::InvalidArgument, 0};
        Sys::Handle handle = 0;
        QC::i64 result = Sys::fileOpen(path, kOpenRead, 0, &handle);
        if (result < 0)
            return platformResult(result);
        const QC::usize capacity = bufferCapacity - 1;
        QC::u64 readLength = 0;
        result = Sys::fileRead(handle, outBuffer, capacity, &readLength);
        if (result < 0)
        {
            (void)Sys::fileClose(handle);
            return platformResult(result);
        }
        if (readLength > capacity)
        {
            (void)Sys::fileClose(handle);
            return {AdapterError::PlatformError, -13};
        }
        outBuffer[readLength] = '\0';
        outLength = static_cast<QC::usize>(readLength);
        return platformResult(Sys::fileClose(handle));
    }

    AdapterResult fsWriteText(const char* path, const char* text,
                              QC::usize length, QC::usize& outLength)
    {
        outLength = 0;
        if (!path || path[0] == '\0' || (!text && length != 0))
            return {AdapterError::InvalidArgument, 0};
        Sys::Handle handle = 0;
        QC::i64 result = Sys::fileOpen(path,
                                       kOpenWrite | kOpenCreate | kOpenTruncate,
                                       0, &handle);
        if (result < 0)
            return platformResult(result);
        QC::u64 written = 0;
        result = Sys::fileWrite(handle, text, length, &written);
        if (result < 0)
        {
            (void)Sys::fileClose(handle);
            return platformResult(result);
        }
        outLength = static_cast<QC::usize>(written);
        return platformResult(Sys::fileClose(handle));
    }

    AdapterResult timeMonotonicNs(QC::u64& outNs)
    {
        outNs = 0;
        return platformResult(Sys::timeMonotonicNs(&outNs));
    }
}
