#include "QKAppImage.h"
#include "QCLogger.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"

namespace QK::App
{
    QC::Status releaseImage(PreparedImage& image)
    {
        if (!image.m_image.addressSpace())
            return QC::Status::InvalidParam;
        const QC::Status status = Cap::unmapImage(image.m_image);
        if (status != QC::Status::Success)
            return status;

        auto& pmm = Memory::PMM::instance();
        if (image.m_contextFrame)
            pmm.freePage(image.m_contextFrame);
        if (image.m_stackFrame)
            pmm.freePage(image.m_stackFrame);
        image.m_contextFrame = 0;
        image.m_stackFrame = 0;
        image.m_context = 0;
        image.m_initialStack = 0;
        return QC::Status::Success;
    }

    QC::Status prepareImage(const QC::u8* bytes, QC::usize size, const ImageLayout& layout,
                            const ContextInput& context, Cap::ImageFrame* frames,
                            QC::usize frameCapacity, PreparedImage& out)
    {
        if (out.m_image.addressSpace())
            return QC::Status::Busy;
        QC::Status status = Cap::mapImage(bytes, size, layout.loadBias, frames, frameCapacity,
                                          out.m_image);
        if (status != QC::Status::Success)
            return status;

        auto& pmm = Memory::PMM::instance();
        auto& vmm = Memory::VMM::instance();
        out.m_contextFrame = pmm.allocatePage();
        if (!out.m_contextFrame)
            status = QC::Status::OutOfMemory;
        if (status == QC::Status::Success)
            status = buildContextPage(Memory::phys_to_virt<void>(out.m_contextFrame),
                                      Memory::PAGE_SIZE, layout.context, context);
        if (status == QC::Status::Success)
            status = vmm.mapInAddressSpace(out.addressSpace(), layout.context, out.m_contextFrame,
                                           Memory::PageFlags::Present | Memory::PageFlags::User |
                                               Memory::PageFlags::NoExecute);
        if (status == QC::Status::Success)
        {
            out.m_stackFrame = pmm.allocatePage();
            if (!out.m_stackFrame)
                status = QC::Status::OutOfMemory;
        }
        QC::VirtAddr initialStack = 0;
        if (status == QC::Status::Success)
            status = buildInitialStackPage(Memory::phys_to_virt<void>(out.m_stackFrame),
                                           Memory::PAGE_SIZE, layout.stackPage, layout.stackTop,
                                           layout.returnAddress, initialStack);
        if (status == QC::Status::Success)
            status = vmm.mapInAddressSpace(out.addressSpace(), layout.stackPage, out.m_stackFrame,
                                           Memory::PageFlags::Present | Memory::PageFlags::User |
                                               Memory::PageFlags::Writable |
                                               Memory::PageFlags::NoExecute);
        if (status != QC::Status::Success)
        {
            const QC::Status cleanup = releaseImage(out);
            if (cleanup != QC::Status::Success)
            {
                QC_LOG_ERROR("QKAppImage", "Failed to clean up incomplete prepared image");
                return cleanup;
            }
            return status;
        }
        out.m_context = layout.context;
        out.m_initialStack = initialStack;
        return QC::Status::Success;
    }
}
