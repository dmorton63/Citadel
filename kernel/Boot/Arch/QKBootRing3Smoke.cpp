#include "QArchGDT.h"
#include "QArchIDT.h"
#include "QCLogger.h"
#include "QCString.h"
#include "QKInterrupts.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"
#include "QKSyscallABI.h"

extern "C"
{
    QC::u64 QKRing3SmokeEnter();
    void QKRing3SmokeSyscall();
    void QKRing3SmokeExit();
    extern const QC::u8 QKRing3SmokeCode[];
    extern const QC::u8 QKRing3SmokeAfterFirst[];
    extern const QC::u8 QKRing3SmokeAfterSecond[];
    extern const QC::u8 QKRing3SmokeAfterThird[];
    extern const QC::u8 QKRing3SmokeCodeEnd[];
}

namespace
{
    constexpr QC::VirtAddr kCode = 0x400000;
    constexpr QC::VirtAddr kStack = 0x402000;
    constexpr QC::VirtAddr kStackTop = 0x402ff0;
    constexpr QC::u8 kSyscallVector = 128;
    constexpr QC::u8 kExitVector = 129;
    alignas(16) QC::u8 g_entryStack[16384];
    QC::u32 g_calls = 0;
    bool g_frameValid = false;

    static_assert(QArch::GDT::USER_CODE == 0x1b);
    static_assert(QArch::GDT::USER_DATA == 0x23);

    [[noreturn]] void stop()
    {
        for (;;)
            asm volatile("cli; hlt" ::: "memory");
    }

    QC::VirtAddr userRip(const QC::u8 *label)
    {
        return kCode + reinterpret_cast<QC::VirtAddr>(label) -
               reinterpret_cast<QC::VirtAddr>(QKRing3SmokeCode);
    }

    void syscallHandler(QK::InterruptFrame *frame)
    {
        const QC::VirtAddr frameAddress = reinterpret_cast<QC::VirtAddr>(frame);
        const QC::VirtAddr stackBegin = reinterpret_cast<QC::VirtAddr>(g_entryStack);
        const QC::VirtAddr stackEnd = stackBegin + sizeof(g_entryStack);
        const bool first = g_calls == 0;
        const bool second = g_calls == 1;
        const bool third = g_calls == 2;
        const bool valid = (first || second || third) &&
            frameAddress >= stackBegin && frameAddress <= stackEnd - sizeof(*frame) &&
            frame->vector == kSyscallVector && frame->errorCode == 0 &&
            frame->cs == QArch::GDT::USER_CODE && frame->ss == QArch::GDT::USER_DATA &&
            frame->rsp == kStackTop && frame->rbx == 0x1234 && frame->rbp == 0x5678 &&
            ((third) ? (frame->rdi == 0 && frame->rsi == 0 && frame->rdx == 0 && frame->rcx == 1)
                     : (frame->rdi == 0x1111 && frame->rsi == 0x2222)) &&
            frame->rip == userRip(first ? QKRing3SmokeAfterFirst :
                                         second ? QKRing3SmokeAfterSecond :
                                         QKRing3SmokeAfterThird) &&
            frame->rax == (first ? QK::Syscall::Id::ProcessSelf :
                           second ? 0xffff :
                           QK::Syscall::Id::NetRecv) &&
            ((frame->rflags & 0x400) != 0) == first;
        g_frameValid = g_frameValid && valid;
        ++g_calls;
        frame->rax = static_cast<QC::u64>(QK::Syscall::dispatch(
            static_cast<QC::u16>(frame->rax), frame->rdi, frame->rsi,
            frame->rdx, frame->rcx, frame->r8, frame->r9));
    }

    void badExitHandler(QK::InterruptFrame *)
    {
        QC_LOG_FATAL("Ring3Smoke", "Invalid diagnostic completion frame");
        stop();
    }
}

bool QKBootRunRing3Smoke()
{
    using namespace QK::Memory;
    QC::u32 eferLow = 0;
    QC::u32 eferHigh = 0;
    asm volatile("rdmsr" : "=a"(eferLow), "=d"(eferHigh) : "c"(0xC0000080u));
    (void)eferHigh;
    if ((eferLow & (1u << 11)) == 0)
    {
        QC_LOG_ERROR("Ring3Smoke", "NX is not enabled");
        return false;
    }

    auto &vmm = VMM::instance();
    auto &pmm = PMM::instance();
    auto &idt = QArch::IDT::instance();
    auto &interrupts = QK::InterruptManager::instance();
    const QC::usize initialFree = pmm.freePages();
    const QC::PhysAddr original = vmm.currentAddressSpace();
    const QC::PhysAddr space = vmm.createAddressSpace();
    QC::PhysAddr code = 0;
    QC::PhysAddr stack = 0;
    bool ok = false;

    const QC::usize codeSize = reinterpret_cast<QC::VirtAddr>(QKRing3SmokeCodeEnd) -
                               reinterpret_cast<QC::VirtAddr>(QKRing3SmokeCode);
    if (space != 0 && codeSize <= PAGE_SIZE)
    {
        code = pmm.allocatePage();
        stack = pmm.allocatePage();
    }
    if (space && code && stack)
    {
        QC::String::memset(phys_to_virt<void>(code), 0, PAGE_SIZE);
        QC::String::memcpy(phys_to_virt<void>(code), QKRing3SmokeCode, codeSize);
        QC::String::memset(phys_to_virt<void>(stack), 0, PAGE_SIZE);
        const auto codeFlags = PageFlags::Present | PageFlags::User;
        const auto stackFlags = PageFlags::Present | PageFlags::User |
                                PageFlags::Writable | PageFlags::NoExecute;
        if (vmm.mapInAddressSpace(space, kCode, code, codeFlags) == QC::Status::Success &&
            vmm.mapInAddressSpace(space, kStack, stack, stackFlags) == QC::Status::Success &&
            QArch::GDT::instance().setKernelStack(
                reinterpret_cast<QC::VirtAddr>(g_entryStack + sizeof(g_entryStack)), 0))
        {
            interrupts.registerHandler(kSyscallVector, syscallHandler);
            interrupts.registerHandler(kExitVector, badExitHandler);
            if (!idt.setEntry(kSyscallVector, reinterpret_cast<QC::u64>(QKRing3SmokeSyscall),
                              QArch::GDT::KERNEL_CODE, QArch::IDT_USER_INTERRUPT) ||
                !idt.setEntry(kExitVector, reinterpret_cast<QC::u64>(QKRing3SmokeExit),
                              QArch::GDT::KERNEL_CODE, QArch::IDT_USER_INTERRUPT))
            {
                QC_LOG_FATAL("Ring3Smoke", "Could not install diagnostic gates");
                stop();
            }
            if (vmm.switchAddressSpace(space) == QC::Status::Success)
            {
                g_calls = 0;
                g_frameValid = true;
                const QC::u64 result = QKRing3SmokeEnter();
                if (vmm.switchAddressSpace(original) != QC::Status::Success)
                {
                    QC_LOG_FATAL("Ring3Smoke", "Could not restore kernel address space");
                    stop();
                }
                ok = result == 0 && g_calls == 3 && g_frameValid;
            }
            if (!idt.setEntry(kSyscallVector, 0, 0, 0) ||
                !idt.setEntry(kExitVector, 0, 0, 0))
            {
                QC_LOG_FATAL("Ring3Smoke", "Could not remove diagnostic gates");
                stop();
            }
            interrupts.unregisterHandler(kSyscallVector);
            interrupts.unregisterHandler(kExitVector);
            if (!QArch::GDT::instance().setKernelStack(0, 0))
                ok = false;
        }
    }

    if (space && vmm.destroyAddressSpace(space) != QC::Status::Success)
    {
        QC_LOG_ERROR("Ring3Smoke", "Could not destroy diagnostic address space");
        return false;
    }
    if (code)
        pmm.freePage(code);
    if (stack)
        pmm.freePage(stack);
    if (pmm.freePages() != initialFree)
    {
        QC_LOG_ERROR("Ring3Smoke", "Diagnostic leaked physical pages");
        ok = false;
    }
    if (!ok)
        QC_LOG_ERROR("Ring3Smoke", "Transition, syscall, or interrupt-frame check failed");
    return ok;
}
