#pragma once

#include "QCLogger.h"
#include "QKAppImage.h"

namespace QK::App
{
    enum class ProcessImageState
    {
        Empty,
        Prepared,
        Active,
        Finished,
        CleanupRequired
    };

    // Owns the prepared image and its frame records. Operations must be
    // serialized by the caller; this is not a scheduler or SMP synchronization.
    template <QC::usize FrameCapacity>
    class ProcessImage
    {
        static_assert(FrameCapacity > 0, "Process image needs frame storage");

    public:
        ProcessImage() = default;
        ProcessImage(const ProcessImage&) = delete;
        ProcessImage& operator=(const ProcessImage&) = delete;

        ~ProcessImage()
        {
            if (m_state != ProcessImageState::Empty)
            {
                QC_LOG_FATAL("QKAppProcess", "Process image destroyed before release");
                __builtin_trap();
            }
        }

        ProcessImageState state() const { return m_state; }
        const PreparedImage& image() const { return m_image; }

        QC::Status prepare(const QC::u8* bytes, QC::usize size, const ImageLayout& layout,
                           const ContextInput& context)
        {
            if (m_state != ProcessImageState::Empty)
                return QC::Status::Busy;
            const QC::Status status =
                prepareImage(bytes, size, layout, context, m_frames, FrameCapacity, m_image);
            if (status == QC::Status::Success)
                m_state = ProcessImageState::Prepared;
            else if (m_image.addressSpace())
                m_state = ProcessImageState::CleanupRequired;
            return status;
        }

        // Call while inactive on every CPU and before activation. Entry, return,
        // context, stack, and guard mappings are checked; the caller must enable
        // NX, prevent untracked activation, and keep the mappings and stack stable.
        QC::Status beginExecution()
        {
            if (m_state != ProcessImageState::Prepared)
                return QC::Status::InvalidParam;
            if (!hasExpectedContextAndStack(m_image) ||
                !hasUnmappedStackGuard(m_image) || !hasExecutableEntryAndReturn(m_image))
                return QC::Status::Error;
            m_state = ProcessImageState::Active;
            return QC::Status::Success;
        }

        // Call only after execution has stopped and the address space is
        // inactive on every CPU. This method cannot verify that condition.
        QC::Status finishExecution()
        {
            if (m_state != ProcessImageState::Active)
                return QC::Status::InvalidParam;
            m_state = ProcessImageState::Finished;
            return QC::Status::Success;
        }

        // The address space must be inactive on every CPU. On failure,
        // ownership is retained so cleanup can be retried.
        QC::Status release()
        {
            if (m_state == ProcessImageState::Empty)
                return QC::Status::InvalidParam;
            if (m_state == ProcessImageState::Active)
                return QC::Status::Busy;
            const QC::Status status = releaseImage(m_image);
            if (status == QC::Status::Success)
                m_state = ProcessImageState::Empty;
            return status;
        }

    private:
        PreparedImage m_image;
        Cap::ImageFrame m_frames[FrameCapacity]{};
        ProcessImageState m_state = ProcessImageState::Empty;
    };
}
