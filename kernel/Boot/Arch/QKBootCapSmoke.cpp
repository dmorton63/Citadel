#include "QArchCPU.h"
#include "QArchGDT.h"
#include "QArchIDT.h"
#include "QKAppABI.h"
#include "QKAppImage.h"
#include "QKAppProcess.h"
#include "QCLogger.h"
#include "QCString.h"
#include "QKInterrupts.h"
#include "QKMemPMM.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"

extern "C"
{
    extern const QC::u8 QKCapSmokePackage[];
    extern const QC::u8 QKCapSmokePackageEnd[];
    QC::i32 QKCapSmokeEnter(QC::VirtAddr entry, QC::VirtAddr stack, QC::VirtAddr context);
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
    bool mapTrampoline(const QK::App::PreparedImage& image, QC::PhysAddr& trampolineFrame)
    {
        using namespace QK::Memory;
        auto& pmm = PMM::instance();
        auto& vmm = VMM::instance();
        if (QK::App::hasExecutableEntryAndReturn(image))
        {
            QC_LOG_ERROR("CapSmoke", "Unmapped diagnostic return address was accepted");
            return false;
        }
        trampolineFrame = pmm.allocatePage();
        if (!trampolineFrame)
            return false;
        QC::String::memset(phys_to_virt<void>(trampolineFrame), 0, PAGE_SIZE);
        if (vmm.mapInAddressSpace(image.addressSpace(), kTrampoline, trampolineFrame,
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
    if (!mapTrampoline(image, trampolineFrame))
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
