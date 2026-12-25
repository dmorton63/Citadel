#pragma once

#include "QCTypes.h"

namespace QK::App
{
    using Handle = QC::u64;
    struct AppContext;
    using EntryPoint = QC::i32 (*)(AppContext*);

    struct AppContext
    {
        QC::i32 argc;
        const char* const* argv;
        QC::i32 envc;
        const char* const* envv;
        const char* cwd;
        Handle capsHandle;
        Handle stdIn;
        Handle stdOut;
        Handle stdErr;
    };

    static_assert(sizeof(void*) == 8, "Citadel App ABI v0.1 requires x86-64 pointers");
    static_assert(sizeof(AppContext) == 72, "Unexpected Citadel AppContext ABI size");
    static_assert(offsetof(AppContext, argc) == 0);
    static_assert(offsetof(AppContext, argv) == 8);
    static_assert(offsetof(AppContext, envc) == 16);
    static_assert(offsetof(AppContext, envv) == 24);
    static_assert(offsetof(AppContext, cwd) == 32);
    static_assert(offsetof(AppContext, capsHandle) == 40);
    static_assert(offsetof(AppContext, stdIn) == 48);
    static_assert(offsetof(AppContext, stdOut) == 56);
    static_assert(offsetof(AppContext, stdErr) == 64);
}
