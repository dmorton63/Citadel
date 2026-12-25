// QArch GDT - Implementation
// Namespace: QArch

#include "QArchGDT.h"
#include "QCLogger.h"
#include "QCString.h"

namespace QArch
{

    GDT &GDT::instance()
    {
        static GDT instance;
        return instance;
    }

    GDT::GDT()
    {
        QC::String::memset(m_cpus, 0, sizeof(m_cpus));
    }

    GDT::~GDT()
    {
    }

    bool GDT::initialize(QC::u32 cpuIndex)
    {
        if (cpuIndex >= MAX_CPUS)
        {
            QC_LOG_ERROR("QArchGDT", "Invalid CPU index %u", cpuIndex);
            return false;
        }

        CpuState &cpu = m_cpus[cpuIndex];
        QC_LOG_INFO("QArchGDT", "Initializing GDT");

        // Null descriptor
        setEntry(cpu.entries, 0, 0, 0, 0, 0);

        // Kernel code segment (64-bit)
        setEntry(cpu.entries, 1, 0, 0xFFFFF, 0x9A, 0xA0);

        // Kernel data segment
        setEntry(cpu.entries, 2, 0, 0xFFFFF, 0x92, 0xC0);

        // User code segment (64-bit)
        setEntry(cpu.entries, 3, 0, 0xFFFFF, 0xFA, 0xA0);

        // User data segment
        setEntry(cpu.entries, 4, 0, 0xFFFFF, 0xF2, 0xC0);

        // TSS
        cpu.tss.iopbOffset = sizeof(TSS);
        setTSSEntry(cpu.entries, 5, reinterpret_cast<QC::u64>(&cpu.tss), sizeof(TSS) - 1);

        cpu.pointer.limit = sizeof(cpu.entries) - 1;
        cpu.pointer.base = reinterpret_cast<QC::u64>(cpu.entries);
        cpu.initialized = true;

        QC_LOG_INFO("QArchGDT", "GDT initialized with %lu entries", GDT_ENTRIES);
        return true;
    }

    bool GDT::load(QC::u32 cpuIndex)
    {
        if (cpuIndex >= MAX_CPUS || !m_cpus[cpuIndex].initialized)
        {
            QC_LOG_ERROR("QArchGDT", "Cannot load uninitialized GDT for CPU %u", cpuIndex);
            return false;
        }

        CpuState &cpu = m_cpus[cpuIndex];
        asm volatile("lgdt %0" : : "m"(cpu.pointer));

        // Reload segment registers
        asm volatile(
            "pushq $0x08\n"
            "leaq 1f(%%rip), %%rax\n"
            "pushq %%rax\n"
            "lretq\n"
            "1:\n"
            "mov $0x10, %%ax\n"
            "mov %%ax, %%ds\n"
            "mov %%ax, %%es\n"
            "mov %%ax, %%fs\n"
            "mov %%ax, %%gs\n"
            "mov %%ax, %%ss\n"
            : : : "rax", "memory");

        // Load TSS
        asm volatile("ltr %0" : : "r"(static_cast<QC::u16>(TSS_SELECTOR)));

        QC_LOG_INFO("QArchGDT", "GDT loaded");
        return true;
    }

    bool GDT::setKernelStack(QC::VirtAddr stack, QC::u32 cpuIndex)
    {
        if (cpuIndex >= MAX_CPUS || !m_cpus[cpuIndex].initialized || stack == 0)
        {
            QC_LOG_ERROR("QArchGDT", "Cannot set kernel stack for CPU %u", cpuIndex);
            return false;
        }
        m_cpus[cpuIndex].tss.rsp0 = stack;
        return true;
    }

    void GDT::setEntry(GDTEntry *entries, QC::usize index, QC::u32 base, QC::u32 limit,
                       QC::u8 access, QC::u8 granularity)
    {
        entries[index].baseLow = base & 0xFFFF;
        entries[index].baseMiddle = (base >> 16) & 0xFF;
        entries[index].baseHigh = (base >> 24) & 0xFF;
        entries[index].limitLow = limit & 0xFFFF;
        entries[index].granularity = ((limit >> 16) & 0x0F) | (granularity & 0xF0);
        entries[index].access = access;
    }

    void GDT::setTSSEntry(GDTEntry *entries, QC::usize index, QC::u64 base, QC::u32 limit)
    {
        GDTEntry64 *entry = reinterpret_cast<GDTEntry64 *>(&entries[index]);

        entry->limitLow = limit & 0xFFFF;
        entry->baseLow = base & 0xFFFF;
        entry->baseMiddle = (base >> 16) & 0xFF;
        entry->access = 0x89; // Present, 64-bit TSS
        entry->granularity = ((limit >> 16) & 0x0F);
        entry->baseHigh = (base >> 24) & 0xFF;
        entry->baseUpper = (base >> 32) & 0xFFFFFFFF;
        entry->reserved = 0;
    }

} // namespace QArch
