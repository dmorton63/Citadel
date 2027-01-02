#pragma once

#include "QCTypes.h"

namespace QK::App::Detail
{
    inline QC::u32 lifecycleBusy = 0;

    inline QC::u32 allocateProcessId(QC::u32& next)
    {
        if (next == 0)
            return 0;
        return next++;
    }

    // Never wait: an interrupt may have interrupted a holder on this CPU.
    class LifecycleGuard
    {
    public:
        LifecycleGuard()
        {
            QC::u32 expected = 0;
            m_held = __atomic_compare_exchange_n(&lifecycleBusy, &expected, 1, false,
                                                 __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
        }
        ~LifecycleGuard()
        {
            if (m_held)
                __atomic_store_n(&lifecycleBusy, 0, __ATOMIC_RELEASE);
        }
        LifecycleGuard(const LifecycleGuard&) = delete;
        LifecycleGuard& operator=(const LifecycleGuard&) = delete;
        explicit operator bool() const { return m_held; }

    private:
        bool m_held = false;
    };
}
