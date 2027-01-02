#include "QArchCPU.h"
#include "QArchGDT.h"
#include "QArchIDT.h"
#include "QKAppABI.h"
#include "QKAppImage.h"
#include "QKAppProcessManager.h"
#include "QKAppProcess.h"
#include "QCLogger.h"
#include "QCString.h"
#include "QKDrvManager.h"
#include "QKInterrupts.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"
#include "QKSyscallABI.h"
#include "QNetIP.h"
#include "QNetStack.h"

extern "C"
{
    extern const QC::u8 QKCapSmokePackage[];
    extern const QC::u8 QKCapSmokePackageEnd[];
    QC::i32 QKCapSmokeEnter(QC::VirtAddr entry, QC::VirtAddr stack, QC::VirtAddr context);
    QC::i32 QKCapSmokeEnterWithInterrupts(QC::VirtAddr entry, QC::VirtAddr stack,
                                          QC::VirtAddr context);
    void QKCapSmokeSyscall();
    void QKCapSmokeExit();
    extern const QC::u8 QKCapSmokeTrampoline[];
    extern const QC::u8 QKCapSmokeTrampolineEnd[];
}

namespace
{
    constexpr QC::VirtAddr kBias = 0x400000;
    constexpr QC::VirtAddr kCode = kBias + 0x1000;
    constexpr QC::VirtAddr kData = kBias + 0x3000;
    constexpr QC::VirtAddr kTrampoline = 0x405000;
    constexpr QC::VirtAddr kContext = 0x406000;
    constexpr QC::VirtAddr kStack = 0x408000;
    constexpr QC::VirtAddr kStackTop = 0x408ff0;
    constexpr QC::VirtAddr kGuardFault = kStack - 1;
    constexpr QC::u8 kExitVector = 129;
    constexpr QC::u8 kExpectedCode[] = {0x48, 0x89, 0xe0, 0x83, 0xe0, 0x0f};
    constexpr QC::u8 kExpectedData[] = {0x12, 0x34, 0x56, 0x78};
    alignas(16) QC::u8 g_entryStack[16384];
    volatile bool g_expectGuardFault = false;
    volatile QC::u32 g_guardFaultCount = 0;
    volatile bool g_pollNetworkDuringSmoke = false;
    constexpr QC::u8 kSyscallVector = 128;

    static_assert(QArch::GDT::USER_CODE == 0x1b);
    static_assert(QArch::GDT::USER_DATA == 0x23);

    [[noreturn]] void stop()
    {
        for (;;)
            asm volatile("cli; hlt" ::: "memory");
    }

    bool bytesMatch(const volatile QC::u8* actual, const QC::u8* expected, QC::usize size)
    {
        for (QC::usize i = 0; i < size; ++i)
        {
            if (actual[i] != expected[i])
                return false;
        }
        return true;
    }

    void badExitHandler(QK::InterruptFrame*)
    {
        QC_LOG_FATAL("CapSmoke", "Invalid diagnostic completion frame");
        stop();
    }

    void syscallHandler(QK::InterruptFrame* frame)
    {
        if (g_pollNetworkDuringSmoke)
            QKDrv::Manager::instance().poll();
        frame->rax = static_cast<QC::u64>(QK::Syscall::dispatch(
            static_cast<QC::u16>(frame->rax), frame->rdi, frame->rsi,
            frame->rdx, frame->rcx, frame->r8, frame->r9));
    }

    void guardFaultHandler(QK::InterruptFrame* frame)
    {
        const QC::VirtAddr frameAddress = reinterpret_cast<QC::VirtAddr>(frame);
        const QC::VirtAddr stackBegin = reinterpret_cast<QC::VirtAddr>(g_entryStack);
        const QC::VirtAddr stackEnd = stackBegin + sizeof(g_entryStack);
        const bool valid = g_expectGuardFault && g_guardFaultCount == 0 &&
            frameAddress >= stackBegin && frameAddress <= stackEnd - sizeof(*frame) &&
            frame->vector == QK::INT_PAGE_FAULT && frame->errorCode == 6 &&
            frame->cs == QArch::GDT::USER_CODE && frame->ss == QArch::GDT::USER_DATA &&
            frame->rip >= kCode && frame->rip < kCode + QK::Memory::PAGE_SIZE &&
            frame->rip == frame->r10 && (frame->rflags & 0x200) == 0 &&
            frame->rsp == kStackTop - sizeof(QC::u64) && frame->rdi == kContext &&
            frame->rax == kGuardFault && QArch::CPU::instance().readCR2() == kGuardFault;
        if (!valid)
        {
            QC_LOG_FATAL("CapSmoke", "Unexpected page-fault frame");
            stop();
        }
        g_expectGuardFault = false;
        g_guardFaultCount = 1;
        frame->rip = kTrampoline;
        frame->rsp = kStackTop;
        frame->rax = static_cast<QC::u64>(static_cast<QC::i64>(-2));
    }

    // The trampoline frame remains caller-owned until the image is destroyed.
    bool mapTrampoline(QC::PhysAddr addressSpace, QC::PhysAddr& trampolineFrame)
    {
        using namespace QK::Memory;
        auto& pmm = PMM::instance();
        auto& vmm = VMM::instance();
        trampolineFrame = pmm.allocatePage();
        if (!trampolineFrame)
            return false;
        QC::String::memset(phys_to_virt<void>(trampolineFrame), 0, PAGE_SIZE);
        if (vmm.mapInAddressSpace(addressSpace, kTrampoline, trampolineFrame,
                                  PageFlags::Present | PageFlags::User) != QC::Status::Success)
            return false;

        const QC::usize trampolineSize = reinterpret_cast<QC::VirtAddr>(QKCapSmokeTrampolineEnd) -
                                        reinterpret_cast<QC::VirtAddr>(QKCapSmokeTrampoline);
        if (trampolineSize > PAGE_SIZE)
            return false;
        QC::String::memcpy(phys_to_virt<void>(trampolineFrame), QKCapSmokeTrampoline, trampolineSize);
        return true;
    }

    bool runEntry(const QK::App::PreparedImage& image)
    {
        using namespace QK::Memory;
        auto& vmm = VMM::instance();
        auto& idt = QArch::IDT::instance();
        auto& interrupts = QK::InterruptManager::instance();
        if (!QK::App::hasExecutableEntryAndReturn(image) || !QK::App::hasUnmappedStackGuard(image))
        {
            QC_LOG_ERROR("CapSmoke", "Diagnostic entry, return address, or stack guard is invalid");
            return false;
        }
        QK::App::AppContext copiedContext{};
        const QC::u64 stackMarker = 0x12345678;
        QC::u64 copiedMarker = 0;
        if (vmm.copyFromUser(image.addressSpace(), &copiedContext, kContext, sizeof(copiedContext)) !=
                QC::Status::Success || copiedContext.argc != 1 ||
            vmm.copyToUser(image.addressSpace(), kStack, &stackMarker, sizeof(stackMarker)) !=
                QC::Status::Success ||
            vmm.copyFromUser(image.addressSpace(), &copiedMarker, kStack, sizeof(copiedMarker)) !=
                QC::Status::Success || copiedMarker != stackMarker ||
            vmm.copyToUser(image.addressSpace(), kContext, &stackMarker, sizeof(stackMarker)) !=
                QC::Status::InvalidParam)
            return false;
        auto* context = phys_to_virt<QK::App::AppContext>(
            vmm.translateInAddressSpace(image.addressSpace(), image.context()));

        if (!QArch::GDT::instance().setKernelStack(
                reinterpret_cast<QC::VirtAddr>(g_entryStack + sizeof(g_entryStack)), 0))
            return false;
        interrupts.registerHandler(QK::INT_PAGE_FAULT, guardFaultHandler);
        interrupts.registerHandler(kExitVector, badExitHandler);
        if (!idt.setEntry(kExitVector, reinterpret_cast<QC::u64>(QKCapSmokeExit),
                          QArch::GDT::KERNEL_CODE, QArch::IDT_USER_INTERRUPT))
        {
            QC_LOG_FATAL("CapSmoke", "Could not install diagnostic gate");
            stop();
        }
        bool ok = false;
        const QC::PhysAddr original = vmm.currentAddressSpace();
        if (vmm.switchAddressSpace(image.addressSpace()) == QC::Status::Success)
        {
            const QC::i32 result = QKCapSmokeEnter(image.entry(), image.initialStack(), image.context());
            context->argc = 0;
            const QC::i32 rejected = QKCapSmokeEnter(image.entry(), image.initialStack(), image.context());
            context->argc = 2;
            g_guardFaultCount = 0;
            g_expectGuardFault = true;
            const QC::i32 faulted = QKCapSmokeEnter(image.entry(), image.initialStack(), image.context());
            g_expectGuardFault = false;
            context->argc = 1;
            const QC::i32 recovered = QKCapSmokeEnter(image.entry(), image.initialStack(), image.context());
            if (vmm.switchAddressSpace(original) != QC::Status::Success)
            {
                QC_LOG_FATAL("CapSmoke", "Could not restore kernel address space");
                stop();
            }
            ok = result == 42 && rejected == -1 && faulted == -2 && recovered == 42 &&
                 g_guardFaultCount == 1 && QK::App::hasUnmappedStackGuard(image);
        }
        if (!idt.setEntry(kExitVector, 0, 0, 0))
        {
            QC_LOG_FATAL("CapSmoke", "Could not remove diagnostic gate");
            stop();
        }
        interrupts.unregisterHandler(kExitVector);
        interrupts.unregisterHandler(QK::INT_PAGE_FAULT);
        if (!QArch::GDT::instance().setKernelStack(0, 0))
            ok = false;
        return ok;
    }
}

bool g_QKBootCapNetSmokeRequested = false;

bool QKBootInstallCapSmokeGates()
{
    auto& idt = QArch::IDT::instance();
    if (!idt.setEntry(kSyscallVector, reinterpret_cast<QC::u64>(QKCapSmokeSyscall),
                      QArch::GDT::KERNEL_CODE, QArch::IDT_USER_INTERRUPT))
        return false;
    if (!idt.setEntry(kExitVector, reinterpret_cast<QC::u64>(QKCapSmokeExit),
                      QArch::GDT::KERNEL_CODE, QArch::IDT_USER_INTERRUPT))
    {
        (void)idt.setEntry(kSyscallVector, 0, 0, 0);
        return false;
    }
    QK::InterruptManager::instance().registerHandler(kSyscallVector, syscallHandler);
    QK::InterruptManager::instance().registerHandler(kExitVector, badExitHandler);
    return true;
}

bool QKBootRunCapSmoke()
{
    using namespace QK::Memory;
    auto& pmm = PMM::instance();
    auto& vmm = VMM::instance();
    const QC::usize before = pmm.freePages();
    const QC::PhysAddr original = vmm.currentAddressSpace();
    const QC::usize packageSize = reinterpret_cast<QC::VirtAddr>(QKCapSmokePackageEnd) -
                                  reinterpret_cast<QC::VirtAddr>(QKCapSmokePackage);
    QC::PhysAddr trampolineFrame = 0;
    QK::App::ProcessImage<8> process;
    const char* argv[] = {"cap-smoke"};
    const char* envv[] = {"MODE=test"};
    const QK::App::ContextInput input{1, argv, 1, envv, "/"};
    const QK::App::ImageLayout layout{kBias, kContext, kStack, kStackTop, kTrampoline};
    const QC::Status status =
        process.prepare(QKCapSmokePackage, packageSize, layout, input);
    if (status != QC::Status::Success)
    {
        QC_LOG_ERROR("CapSmoke", "Could not map diagnostic package, status=%d",
                     static_cast<int>(status));
        if (process.state() == QK::App::ProcessImageState::CleanupRequired &&
            process.release() != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not clean up incomplete diagnostic image");
            stop();
        }
        return false;
    }

    const auto& image = process.image();
    if (process.beginExecution() != QC::Status::Error)
    {
        QC_LOG_FATAL("CapSmoke", "Unmapped return address was accepted for execution");
        stop();
    }
    if (QK::App::hasExecutableEntryAndReturn(image))
    {
        QC_LOG_FATAL("CapSmoke", "Unmapped diagnostic return address was accepted");
        stop();
    }
    if (!mapTrampoline(image.addressSpace(), trampolineFrame))
    {
        QC_LOG_ERROR("CapSmoke", "Could not map diagnostic return trampoline");
        if (process.release() != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not clean up diagnostic image");
            stop();
        }
        if (trampolineFrame)
            pmm.freePage(trampolineFrame);
        return false;
    }
    const QC::PhysAddr contextFrame =
        vmm.translateInAddressSpace(image.addressSpace(), image.context());
    const auto contextFlags = PageFlags::Present | PageFlags::User | PageFlags::NoExecute;
    if (!contextFrame ||
        vmm.unmapInAddressSpace(image.addressSpace(), image.context()) != QC::Status::Success ||
        vmm.mapInAddressSpace(image.addressSpace(), image.context(), contextFrame,
                              contextFlags | PageFlags::Writable) != QC::Status::Success ||
        process.beginExecution() != QC::Status::Error ||
        vmm.unmapInAddressSpace(image.addressSpace(), image.context()) != QC::Status::Success ||
        vmm.mapInAddressSpace(image.addressSpace(), image.context(), contextFrame, contextFlags) !=
            QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Invalid context mapping was accepted or could not be restored");
        stop();
    }
    if (process.beginExecution() != QC::Status::Success ||
        process.release() != QC::Status::Busy)
    {
        QC_LOG_FATAL("CapSmoke", "Could not protect the active diagnostic image");
        stop();
    }

    const auto codeFlags = PageFlags::Present | PageFlags::User;
    const auto dataFlags = PageFlags::Present | PageFlags::User |
                           PageFlags::Writable | PageFlags::NoExecute;
    bool ok = image.entry() == kCode && image.imageFrameCount() == 2 &&
              vmm.getFlagsInAddressSpace(image.addressSpace(), kCode) == codeFlags &&
              vmm.getFlagsInAddressSpace(image.addressSpace(), kData) == dataFlags &&
              !vmm.isMappedInAddressSpace(image.addressSpace(), kBias + 0x2000);

    QC::u64 cr4 = 0;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    if ((cr4 & (1ull << 21)) != 0)
    {
        QC_LOG_ERROR("CapSmoke", "Diagnostic cannot read user mappings with SMAP enabled");
        ok = false;
    }
    if (ok && vmm.switchAddressSpace(image.addressSpace()) == QC::Status::Success)
    {
        if (process.release() != QC::Status::Busy)
        {
            QC_LOG_FATAL("CapSmoke", "Active address space was not protected");
            stop();
        }
        const auto* code = reinterpret_cast<const volatile QC::u8*>(kCode);
        const auto* data = reinterpret_cast<const volatile QC::u8*>(kData);
        ok = bytesMatch(code, kExpectedCode, sizeof(kExpectedCode)) &&
             bytesMatch(data, kExpectedData, sizeof(kExpectedData));
        for (QC::usize i = sizeof(kExpectedData); i < sizeof(kExpectedData) + 64; ++i)
            ok = ok && data[i] == 0;
        if (vmm.switchAddressSpace(original) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not restore kernel address space");
            stop();
        }
    }
    else
    {
        ok = false;
    }

    if (ok)
        ok = runEntry(image);

    if (process.finishExecution() != QC::Status::Success ||
        process.release() != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not clean up diagnostic image");
        stop();
    }
    if (trampolineFrame)
        pmm.freePage(trampolineFrame);
    if (pmm.freePages() != before)
    {
        QC_LOG_ERROR("CapSmoke", "Diagnostic leaked physical pages");
        ok = false;
    }
    if (!ok)
        QC_LOG_ERROR("CapSmoke", "Mapping or user entry diagnostic failed");
    return ok;
}

bool QKBootRunCapIdentitySmoke()
{
    using namespace QK::Memory;
    auto& pmm = PMM::instance();
    auto& vmm = VMM::instance();
    auto& processes = QK::App::ProcessManager::instance();
    const QC::usize before = pmm.freePages();
    const QC::PhysAddr original = vmm.currentAddressSpace();
    const QC::usize packageSize = reinterpret_cast<QC::VirtAddr>(QKCapSmokePackageEnd) -
                                  reinterpret_cast<QC::VirtAddr>(QKCapSmokePackage);
    const char* argv[] = {"cap-smoke"};
    const char* envv[] = {"MODE=identity"};
    const QK::App::ContextInput input{1, argv, 1, envv, "/"};
    const QK::App::ImageLayout layout{kBias, kContext, kStack, kStackTop, kTrampoline};
    QC::u32 pids[2]{};
    QC::PhysAddr spaces[2]{};
    QC::PhysAddr trampolines[2]{};
    for (QC::usize i = 0; i < 2; ++i)
    {
        pids[i] = processes.spawn("cap-identity", 0, QKCapSmokePackage,
                                   packageSize, layout, input);
        QK::App::ProcessSlotView slot{};
        if (!pids[i] || !processes.copySlot(pids[i], slot) ||
            !mapTrampoline(slot.addressSpace, trampolines[i]) ||
            processes.activate(pids[i]) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not prepare identity diagnostic");
            stop();
        }
        spaces[i] = slot.addressSpace;
    }
    if (pids[0] == pids[1] || spaces[0] == spaces[1] || processes.currentPid() != 0 ||
        !QArch::GDT::instance().setKernelStack(
            reinterpret_cast<QC::VirtAddr>(g_entryStack + sizeof(g_entryStack)), 0) ||
        vmm.switchAddressSpace(spaces[0]) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not enter identity diagnostic");
        stop();
    }
    const QC::i32 result = QKCapSmokeEnter(kCode, kStackTop - sizeof(QC::u64), kContext);
    if (vmm.switchAddressSpace(original) != QC::Status::Success ||
        !QArch::GDT::instance().setKernelStack(0, 0))
    {
        QC_LOG_FATAL("CapSmoke", "Could not restore identity diagnostic state");
        stop();
    }
    bool ok = result == static_cast<QC::i32>(pids[0]) && processes.currentPid() == 0;
    for (QC::usize i = 0; i < 2; ++i)
    {
        QC::i32 exitCode = 0;
        if (processes.terminate(pids[i], 0) != QC::Status::Success ||
            processes.reap(pids[i], exitCode) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not clean up identity diagnostic");
            stop();
        }
        pmm.freePage(trampolines[i]);
    }
    return ok && pmm.freePages() == before;
}

bool QKBootRunCapNetSmoke()
{
    using namespace QK::Memory;
    auto* networkStack = QNet::Stack::instance().ip();
    if (!networkStack)
    {
        QC_LOG_ERROR("CapSmoke", "Network stack is unavailable");
        return false;
    }
    QNet::IPv4Address address{};
    address.octets[0] = 10;
    address.octets[1] = 0;
    address.octets[2] = 2;
    address.octets[3] = 15;
    QNet::IPv4Address mask{};
    mask.octets[0] = 255;
    mask.octets[1] = 255;
    mask.octets[2] = 255;
    mask.octets[3] = 0;
    QNet::IPv4Address gateway{};
    gateway.octets[0] = 10;
    gateway.octets[1] = 0;
    gateway.octets[2] = 2;
    gateway.octets[3] = 2;
    networkStack->setAddress(address);
    networkStack->setSubnetMask(mask);
    networkStack->setGateway(gateway);

    auto& pmm = PMM::instance();
    auto& vmm = VMM::instance();
    auto& processes = QK::App::ProcessManager::instance();
    const QC::usize before = pmm.freePages();
    const QC::PhysAddr original = vmm.currentAddressSpace();
    const QC::usize packageSize = reinterpret_cast<QC::VirtAddr>(QKCapSmokePackageEnd) -
                                  reinterpret_cast<QC::VirtAddr>(QKCapSmokePackage);
    const char* argv[] = {"cap-smoke"};
    const char* envv[] = {"MODE=netrecv"};
    const QK::App::ContextInput input{1, argv, 1, envv, "/"};
    const QK::App::ImageLayout layout{kBias, kContext, kStack, kStackTop, kTrampoline};
    const QC::u32 pid = processes.spawn("cap-netrecv", 0, QKCapSmokePackage,
                                        packageSize, layout, input);
    if (pid == 0)
    {
        QC_LOG_ERROR("CapSmoke", "Could not spawn network CAP diagnostic");
        return false;
    }

    QK::App::ProcessSlotView slot{};
    if (!processes.copySlot(pid, slot) ||
        (slot.permissions & QK::Cap::PermissionNetClient) == 0 ||
        vmm.isMappedInAddressSpace(slot.addressSpace, kTrampoline))
    {
        QC_LOG_ERROR("CapSmoke", "Network CAP permissions or return mapping are invalid");
        if (processes.cancel(pid) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not cancel invalid network CAP");
            stop();
        }
        return false;
    }

    QC::PhysAddr trampolineFrame = 0;
    if (!mapTrampoline(slot.addressSpace, trampolineFrame))
    {
        QC_LOG_ERROR("CapSmoke", "Could not map network CAP return trampoline");
        if (processes.cancel(pid) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not cancel network CAP after mapping failure");
            stop();
        }
        if (trampolineFrame)
            pmm.freePage(trampolineFrame);
        return false;
    }

    if (!QArch::GDT::instance().setKernelStack(
            reinterpret_cast<QC::VirtAddr>(g_entryStack + sizeof(g_entryStack)), 0))
    {
        QC_LOG_FATAL("CapSmoke", "Could not prepare network CAP entry gates");
        stop();
    }

    if (processes.activate(pid) != QC::Status::Success)
    {
        QC_LOG_ERROR("CapSmoke", "Could not activate network CAP diagnostic");
        if (!QArch::GDT::instance().setKernelStack(0, 0) ||
            processes.cancel(pid) != QC::Status::Success)
            stop();
        pmm.freePage(trampolineFrame);
        return false;
    }

    if (vmm.switchAddressSpace(slot.addressSpace) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not enter network CAP address space");
        stop();
    }
    g_pollNetworkDuringSmoke = true;
    const QC::i32 result =
        QKCapSmokeEnterWithInterrupts(kCode, kStackTop - sizeof(QC::u64), kContext);
    g_pollNetworkDuringSmoke = false;
    if (vmm.switchAddressSpace(original) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not restore kernel address space after NetRecv");
        stop();
    }

    if (!QArch::GDT::instance().setKernelStack(0, 0) ||
        processes.terminate(pid, result) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not finish network CAP process");
        stop();
    }
    QC::i32 exitCode = 0;
    if (processes.reap(pid, exitCode) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not reap network CAP process");
        stop();
    }
    pmm.freePage(trampolineFrame);

    const bool ok = result == 43 && exitCode == 43 && pmm.freePages() == before;
    if (!ok)
        QC_LOG_ERROR("CapSmoke", "Authorized UDP NetRecv or process cleanup failed");
    return ok;
}
