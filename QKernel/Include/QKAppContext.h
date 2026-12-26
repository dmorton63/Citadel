#pragma once

#include "QCTypes.h"

namespace QK::App
{
    struct ContextInput
    {
        QC::usize argc;
        const char* const* argv;
        QC::usize envc;
        const char* const* envv;
        const char* cwd;
    };

    // Writes one 4 KiB page for the aligned user address. Inputs must be
    // trusted, stable kernel memory and must not overlap the destination.
    // On failure the destination is unchanged. No handles are granted.
    QC::Status buildContextPage(void* destination, QC::usize destinationSize, QC::VirtAddr userAddress,
                                const ContextInput& input);

    // Builds a zeroed 4 KiB stack page and a SysV entry stack pointer. The
    // return address must later be mapped as executable by the caller.
    // initialStack must not overlap destination. On failure neither changes.
    QC::Status buildInitialStackPage(void* destination, QC::usize destinationSize,
                                     QC::VirtAddr userAddress, QC::VirtAddr stackTop,
                                     QC::VirtAddr returnAddress, QC::VirtAddr& initialStack);
}
