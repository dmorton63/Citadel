#pragma once

#include "QCTypes.h"

namespace QK::Cap
{
    enum class SegmentType : QC::u32
    {
        Text = 1,
        ReadOnly = 2,
        Data = 3,
        Bss = 4,
        Metadata = 5,
    };

    enum SegmentFlags : QC::u32
    {
        SegmentRead = 1u << 0,
        SegmentWrite = 1u << 1,
        SegmentExecute = 1u << 2,
    };

    enum class ValidationError : QC::u8
    {
        None,
        InvalidArgument,
        Truncated,
        BadMagic,
        UnsupportedVersion,
        UnsupportedFlags,
        UnsupportedSignature,
        InvalidHeader,
        InvalidSegmentTable,
        InvalidSegment,
        OverlappingSegments,
        InvalidEntryPoint,
        BadDigest,
    };

    struct Segment
    {
        SegmentType type = SegmentType::Text;
        QC::u32 flags = 0;
        QC::u64 fileOffset = 0;
        QC::u64 virtualAddress = 0;
        QC::u64 fileSize = 0;
        QC::u64 memorySize = 0;
        QC::u64 alignment = 0;
    };

    struct Image
    {
        static constexpr QC::u32 MaxSegments = 16;

        QC::u16 formatVersion = 0;
        QC::u16 abiVersion = 0;
        QC::u32 flags = 0;
        QC::u32 segmentCount = 0;
        QC::u64 entryRva = 0;
        QC::u64 imageSize = 0;
        Segment segments[MaxSegments] = {};
    };

    ValidationError validate(const QC::u8* bytes, QC::usize size, Image& outImage);
}
