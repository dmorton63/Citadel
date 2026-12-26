#include "QKBootArchInit.h"

#include "QArchCPU.h"
#include "QArchGDT.h"
#include "QArchIDT.h"
#include "QKInterrupts.h"
#include "QCBuiltins.h"

namespace QK::Boot::Arch
{
    void InitCpuGdtIdtAndInterrupts(FLogFn Log)
    {
        if (Log)
        {
            Log("About to call CPU init\r\n");
        }

        QArch::CPU::instance().initialize();
        if (Log)
        {
            Log("CPU initialized\r\n");
        }

        if (!QArch::GDT::instance().initialize() || !QArch::GDT::instance().load())
        {
            if (Log)
                Log("GDT initialization/load failed\r\n");
            QC::halt();
        }
        if (Log)
        {
            Log("GDT initialized and loaded\r\n");
        }

        auto &idt = QArch::IDT::instance();
#ifdef CITADEL_RING3_SMOKE
        if (idt.seal() || idt.isSealed())
        {
            if (Log)
                Log("IDT sealed smoke: FAIL\r\n");
            for (;;)
                asm volatile("cli; hlt" ::: "memory");
        }
#endif
        if (!idt.initialize())
        {
            if (Log)
                Log("IDT initialization failed\r\n");
            for (;;)
                asm volatile("cli; hlt" ::: "memory");
        }
        if (Log)
        {
            Log("IDT initialized\r\n");
        }

        QK::InterruptManager::instance().initialize();
        if (Log)
        {
            Log("InterruptManager initialized\r\n");
        }
    }
}
