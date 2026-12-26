#include "QKCapImage.h"
#include "QKCapElfInternal.h"
#include "QKCapLoader.h"
#include "QCLogger.h"
#include "QCString.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"

namespace QK::Cap
{
    namespace
    {
        constexpr QC::u64 kUserLimit = 0x0000800000000000ull;
        constexpr QC::u32 kLoad = 1;
        constexpr QC::u32 kDynamic = 2;
        constexpr QC::u32 kShlib = 5;
        constexpr QC::u32 kTls = 7;
        constexpr QC::u32 kGnuStack = 0x6474e551;
        constexpr QC::u32 kExecute = 1;
        constexpr QC::u32 kWrite = 2;
        constexpr QC::u32 kRead = 4;
        constexpr QC::u16 kMaxProgramHeaders = 256;
        constexpr QC::u64 kProgramHeaderSize = 56;

        struct Segment
        {
            QC::u32 type;
            QC::u32 flags;
            QC::u64 fileOffset;
            QC::u64 virtualAddress;
            QC::u64 fileSize;
            QC::u64 memorySize;
            QC::u64 alignment;
        };

        Segment readSegment(const QC::u8* elf, QC::u64 table, QC::u16 index)
        {
            const QC::u8* header = elf + table + index * kProgramHeaderSize;
            return {Detail::readU32(header), Detail::readU32(header + 4),
                    Detail::readU64(header + 8), Detail::readU64(header + 16),
                    Detail::readU64(header + 32), Detail::readU64(header + 40),
                    Detail::readU64(header + 48)};
        }

        QC::u64 pageStart(QC::u64 address)
        {
            return address & ~(static_cast<QC::u64>(Memory::PAGE_SIZE) - 1);
        }

        QC::u64 pageEnd(QC::u64 end)
        {
            return (end + Memory::PAGE_SIZE - 1) &
                   ~(static_cast<QC::u64>(Memory::PAGE_SIZE) - 1);
        }
    }

    QC::Status mapImage(const QC::u8* bytes, QC::usize size, QC::VirtAddr loadBias,
                        ImageFrame* frames, QC::usize frameCapacity, Image& out)
    {
        if (out.m_addressSpace != 0)
            return QC::Status::Busy;
        if (!frames || frameCapacity == 0 ||
            (loadBias & (Memory::PAGE_SIZE - 1)) != 0 || loadBias >= kUserLimit)
            return QC::Status::InvalidParam;

        Package package;
        if (validate(bytes, size, package) != ValidationError::None)
            return QC::Status::InvalidParam;
        const QC::u8* elf = bytes + package.payloadOffset;
        const QC::u64 table = Detail::readU64(elf + 32);
        const QC::u16 count = Detail::readU16(elf + 56);
        if (count > kMaxProgramHeaders)
            return QC::Status::NotSupported;

        QC::usize totalPages = 0;
        bool unsupportedRuntimeHeaders = false;
        for (QC::u16 i = 0; i < count; ++i)
        {
            const Segment segment = readSegment(elf, table, i);
            if (segment.type == kDynamic || segment.type == kShlib || segment.type == kTls ||
                (segment.type == kGnuStack && (segment.flags & kExecute) != 0))
                unsupportedRuntimeHeaders = true;
            if (segment.type != kLoad || segment.memorySize == 0)
                continue;
            if ((segment.flags & kRead) == 0 ||
                (segment.alignment > 1 && (loadBias & (segment.alignment - 1)) != 0))
                return QC::Status::NotSupported;
            if (segment.virtualAddress >= kUserLimit - loadBias ||
                segment.memorySize > kUserLimit - loadBias - segment.virtualAddress)
                return QC::Status::InvalidParam;
            const QC::u64 start = pageStart(loadBias + segment.virtualAddress);
            const QC::u64 end = pageEnd(loadBias + segment.virtualAddress + segment.memorySize);
            if (start < Memory::PAGE_SIZE)
                return QC::Status::InvalidParam;
            const QC::u64 pages = (end - start) / Memory::PAGE_SIZE;
            if (pages > frameCapacity - totalPages)
                return QC::Status::OutOfMemory;
            totalPages += static_cast<QC::usize>(pages);
            for (QC::u16 j = 0; j < i; ++j)
            {
                const Segment previous = readSegment(elf, table, j);
                if (previous.type != kLoad || previous.memorySize == 0)
                    continue;
                const QC::u64 prevStart = pageStart(loadBias + previous.virtualAddress);
                const QC::u64 prevEnd =
                    pageEnd(loadBias + previous.virtualAddress + previous.memorySize);
                if (start < prevEnd && prevStart < end)
                    return QC::Status::NotSupported;
            }
        }

        auto& vmm = Memory::VMM::instance();
        auto& pmm = Memory::PMM::instance();
        out.m_addressSpace = vmm.createAddressSpace();
        if (!out.m_addressSpace)
            return QC::Status::OutOfMemory;
        out.m_frames = frames;
        out.m_frameCount = 0;
        out.m_hasUnsupportedRuntimeHeaders = unsupportedRuntimeHeaders;
        QC::Status failure = QC::Status::Success;
        for (QC::u16 i = 0; i < count && failure == QC::Status::Success; ++i)
        {
            const Segment segment = readSegment(elf, table, i);
            if (segment.type != kLoad || segment.memorySize == 0)
                continue;
            const QC::u64 segmentStart = loadBias + segment.virtualAddress;
            const QC::u64 fileEnd = segmentStart + segment.fileSize;
            const QC::u64 end = pageEnd(segmentStart + segment.memorySize);
            auto flags = Memory::PageFlags::Present | Memory::PageFlags::User;
            if (segment.flags & kWrite)
                flags = flags | Memory::PageFlags::Writable;
            if ((segment.flags & kExecute) == 0)
                flags = flags | Memory::PageFlags::NoExecute;
            for (QC::u64 address = pageStart(segmentStart); address < end;
                 address += Memory::PAGE_SIZE)
            {
                const QC::PhysAddr physical = pmm.allocatePage();
                if (!physical)
                {
                    failure = QC::Status::OutOfMemory;
                    break;
                }
                QC::u8* destination = Memory::phys_to_virt<QC::u8>(physical);
                QC::String::memset(destination, 0, Memory::PAGE_SIZE);
                const QC::u64 copyStart = address > segmentStart ? address : segmentStart;
                const QC::u64 pageLimit = address + Memory::PAGE_SIZE;
                const QC::u64 copyEnd = pageLimit < fileEnd ? pageLimit : fileEnd;
                if (copyStart < copyEnd)
                    QC::String::memcpy(destination + (copyStart - address),
                                       elf + segment.fileOffset + (copyStart - segmentStart),
                                       static_cast<QC::usize>(copyEnd - copyStart));
                failure = vmm.mapInAddressSpace(out.m_addressSpace, address, physical, flags);
                if (failure != QC::Status::Success)
                {
                    pmm.freePage(physical);
                    break;
                }
                frames[out.m_frameCount++].physical = physical;
            }
        }
        if (failure != QC::Status::Success)
        {
            const QC::Status cleanup = unmapImage(out);
            if (cleanup != QC::Status::Success)
            {
                QC_LOG_ERROR("QKCapImage", "Failed to clean up incomplete image");
                return cleanup;
            }
            return failure;
        }
        out.m_entry = loadBias + package.elfEntry;
        return QC::Status::Success;
    }

    QC::Status unmapImage(Image& image)
    {
        if (!image.m_addressSpace)
            return QC::Status::InvalidParam;
        const QC::Status status = Memory::VMM::instance().destroyAddressSpace(image.m_addressSpace);
        if (status != QC::Status::Success)
            return status;
        for (QC::usize i = 0; i < image.m_frameCount; ++i)
        {
            Memory::PMM::instance().freePage(image.m_frames[i].physical);
            image.m_frames[i].physical = 0;
        }
        image.m_addressSpace = 0;
        image.m_entry = 0;
        image.m_frames = nullptr;
        image.m_frameCount = 0;
        image.m_hasUnsupportedRuntimeHeaders = false;
        return QC::Status::Success;
    }
}
