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
        image.m_returnAddress = 0;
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
        if (out.m_image.hasUnsupportedRuntimeHeaders())
            status = QC::Status::NotSupported;

        auto& pmm = Memory::PMM::instance();
        auto& vmm = Memory::VMM::instance();
        if (status == QC::Status::Success)
        {
            out.m_contextFrame = pmm.allocatePage();
            if (!out.m_contextFrame)
                status = QC::Status::OutOfMemory;
        }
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
        if (status == QC::Status::Success)
        {
            const QC::VirtAddr guard = layout.stackPage - Memory::PAGE_SIZE;
            if (vmm.isMappedInAddressSpace(out.addressSpace(), guard) ||
                (layout.returnAddress >= guard && layout.returnAddress < layout.stackPage))
                status = QC::Status::InvalidParam;
        }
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
        out.m_returnAddress = layout.returnAddress;
        return QC::Status::Success;
    }

    bool hasExecutableEntryAndReturn(const PreparedImage& image)
    {
        if (!image.addressSpace() || !image.m_initialStack || !image.m_returnAddress)
            return false;
        auto& vmm = Memory::VMM::instance();
        QC::VirtAddr returnAddress = 0;
        return vmm.copyFromUser(image.addressSpace(), &returnAddress, image.m_initialStack,
                                sizeof(returnAddress)) == QC::Status::Success &&
               returnAddress == image.m_returnAddress &&
               vmm.isUserExecutableInAddressSpace(image.addressSpace(), image.entry()) &&
               vmm.isUserExecutableInAddressSpace(image.addressSpace(), returnAddress);
    }

    bool hasExpectedContextAndStack(const PreparedImage& image)
    {
        if (!image.addressSpace() || !image.m_context || !image.m_initialStack ||
            !image.m_contextFrame || !image.m_stackFrame)
            return false;
        auto& vmm = Memory::VMM::instance();
        Memory::UserPageInfo context{};
        Memory::UserPageInfo stack{};
        return vmm.queryUserPageInAddressSpace(image.addressSpace(), image.m_context, context) &&
               vmm.queryUserPageInAddressSpace(image.addressSpace(), image.m_initialStack, stack) &&
               context.physical == image.m_contextFrame && !context.writable && !context.executable &&
               stack.physical == image.m_stackFrame && stack.writable && !stack.executable;
    }

    bool hasUnmappedStackGuard(const PreparedImage& image)
    {
        if (!image.addressSpace() || !image.initialStack())
            return false;
        const QC::VirtAddr stackPage =
            image.initialStack() & ~(static_cast<QC::VirtAddr>(Memory::PAGE_SIZE) - 1);
        if (stackPage < Memory::PAGE_SIZE)
            return false;
        return !Memory::VMM::instance().isMappedInAddressSpace(
            image.addressSpace(), stackPage - Memory::PAGE_SIZE);
    }
}
