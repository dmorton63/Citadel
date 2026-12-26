#pragma once

#include "QCTypes.h"

namespace QK::Cap::Detail
{
    inline QC::u16 readU16(const QC::u8* bytes)
    {
        return static_cast<QC::u16>(bytes[0]) |
               static_cast<QC::u16>(static_cast<QC::u16>(bytes[1]) << 8);
    }

    inline QC::u32 readU32(const QC::u8* bytes)
    {
        return static_cast<QC::u32>(bytes[0]) |
               (static_cast<QC::u32>(bytes[1]) << 8) |
               (static_cast<QC::u32>(bytes[2]) << 16) |
               (static_cast<QC::u32>(bytes[3]) << 24);
    }

    inline QC::u64 readU64(const QC::u8* bytes)
    {
        return static_cast<QC::u64>(readU32(bytes)) |
               (static_cast<QC::u64>(readU32(bytes + 4)) << 32);
    }
}
