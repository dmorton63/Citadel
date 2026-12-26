#pragma once

#include "QKAppContext.h"
#include "QKCapImage.h"

namespace QK::App
{
    struct ImageLayout
    {
        QC::VirtAddr loadBias;
        QC::VirtAddr context;
        QC::VirtAddr stackPage;
        QC::VirtAddr stackTop;
        QC::VirtAddr returnAddress;
    };

    class PreparedImage
    {
    public:
        PreparedImage() = default;
        PreparedImage(const PreparedImage&) = delete;
        PreparedImage& operator=(const PreparedImage&) = delete;

        QC::PhysAddr addressSpace() const { return m_image.addressSpace(); }
        QC::VirtAddr entry() const { return m_image.entry(); }
        QC::usize imageFrameCount() const { return m_image.frameCount(); }
        QC::VirtAddr context() const { return m_context; }
        QC::VirtAddr initialStack() const { return m_initialStack; }

    private:
        friend QC::Status prepareImage(const QC::u8*, QC::usize, const ImageLayout&,
                                       const ContextInput&, Cap::ImageFrame*, QC::usize,
                                       PreparedImage&);
        friend QC::Status releaseImage(PreparedImage&);
        friend bool hasExecutableEntryAndReturn(const PreparedImage&);
        friend bool hasExpectedContextAndStack(const PreparedImage&);

        Cap::Image m_image;
        QC::PhysAddr m_contextFrame = 0;
        QC::PhysAddr m_stackFrame = 0;
        QC::VirtAddr m_context = 0;
        QC::VirtAddr m_initialStack = 0;
        QC::VirtAddr m_returnAddress = 0;
    };

    // Stages an inactive image, context and stack with an unmapped page below
    // the stack; this does not launch a process or supply the return trampoline.
    // Known unsupported dynamic, TLS, shared-library and executable-stack
    // program headers are rejected; other runtime requirements may remain.
    // The caller must keep the guard page unmapped, ensure the return address
    // is executable, and enable NX before entry.
    // Inputs and frame storage have the same lifetime requirements as the
    // underlying builders and Cap::mapImage. The caller must not modify the
    // owned mappings and must release the image before discarding this object.
    // If cleanup fails, out retains ownership for releaseImage to retry.
    QC::Status prepareImage(const QC::u8* bytes, QC::usize size, const ImageLayout& layout,
                            const ContextInput& context, Cap::ImageFrame* frames,
                            QC::usize frameCapacity, PreparedImage& out);

    // Checks the entry byte and saved return target with NX enabled. The
    // address space must be inactive on every CPU; mappings and the saved
    // stack word must remain stable through transfer. This does not verify
    // complete instructions or establish launch safety.
    bool hasExecutableEntryAndReturn(const PreparedImage& image);

    // Checks the owned context and stack frames and their effective user
    // permissions. Requires inactive, stable page tables and NX enabled.
    bool hasExpectedContextAndStack(const PreparedImage& image);

    // Requires an inactive address space and stable page tables. This is a
    // point-in-time check, not a reservation against future mappings.
    bool hasUnmappedStackGuard(const PreparedImage& image);

    // The address space must be inactive on every CPU.
    QC::Status releaseImage(PreparedImage& image);
}
