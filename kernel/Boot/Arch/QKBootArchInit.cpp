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

        QArch::IDT::instance().initialize();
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
