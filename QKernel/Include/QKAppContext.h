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
}
