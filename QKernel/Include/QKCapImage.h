#pragma once

#include "QCTypes.h"

namespace QK::Cap
{
    struct ImageFrame
    {
        QC::PhysAddr physical = 0;
    };

    class Image
    {
    public:
        Image() = default;
        Image(const Image&) = delete;
        Image& operator=(const Image&) = delete;

        QC::PhysAddr addressSpace() const { return m_addressSpace; }
        QC::VirtAddr entry() const { return m_entry; }
        QC::usize frameCount() const { return m_frameCount; }
        bool hasUnsupportedRuntimeHeaders() const { return m_hasUnsupportedRuntimeHeaders; }

    private:
        friend QC::Status mapImage(const QC::u8*, QC::usize, QC::VirtAddr,
                                   ImageFrame*, QC::usize, Image&);
        friend QC::Status unmapImage(Image&);

        QC::PhysAddr m_addressSpace = 0;
        QC::VirtAddr m_entry = 0;
        ImageFrame* m_frames = nullptr;
        QC::usize m_frameCount = 0;
        bool m_hasUnsupportedRuntimeHeaders = false;
    };

    // bytes and frame storage must remain stable for the duration of this call.
    // Frame storage must be exclusively owned, valid and unmodified until
    // unmapImage succeeds; the caller must not modify the image mappings.
    // On cleanup failure, out retains the image to retry.
    // This only maps segments: no relocations, authorization, or execution.
    // The runtime-header flag reports known unsupported requirements, not
    // whether an image is otherwise safe or ready to execute.
    // NX must be enabled before activating the resulting address space.
    QC::Status mapImage(const QC::u8* bytes, QC::usize size, QC::VirtAddr loadBias,
                        ImageFrame* frames, QC::usize frameCapacity, Image& out);

    // The address space must be inactive on every CPU.
    QC::Status unmapImage(Image& image);
}
