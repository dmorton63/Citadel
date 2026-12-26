#include "QArchGDT.h"
#include "QArchIDT.h"
#include "QKAppABI.h"
#include "QKAppContext.h"
#include "QKCapImage.h"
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
    constexpr QC::u8 kExitVector = 129;
    constexpr QC::u8 kExpectedCode[] = {0x48, 0x89, 0xe0, 0x83, 0xe0, 0x0f};
    constexpr QC::u8 kExpectedData[] = {0x12, 0x34, 0x56, 0x78};
    alignas(16) QC::u8 g_entryStack[16384];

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

    // Extra frames remain owned by the caller until the image is destroyed.
    bool runEntry(const QK::Cap::Image& image, QC::PhysAddr (&pages)[3])
    {
        using namespace QK::Memory;
        auto& pmm = PMM::instance();
        auto& vmm = VMM::instance();
        auto& idt = QArch::IDT::instance();
        auto& interrupts = QK::InterruptManager::instance();
        const QC::VirtAddr addresses[] = {kTrampoline, kContext, kStack};
        const PageFlags flags[] = {
            PageFlags::Present | PageFlags::User,
            PageFlags::Present | PageFlags::User | PageFlags::NoExecute,
            PageFlags::Present | PageFlags::User | PageFlags::Writable | PageFlags::NoExecute
        };
        for (QC::usize i = 0; i < 3; ++i)
        {
            pages[i] = pmm.allocatePage();
            if (!pages[i])
                return false;
            QC::String::memset(phys_to_virt<void>(pages[i]), 0, PAGE_SIZE);
            if (vmm.mapInAddressSpace(image.addressSpace(), addresses[i], pages[i], flags[i]) !=
                QC::Status::Success)
                return false;
        }

        const QC::usize trampolineSize = reinterpret_cast<QC::VirtAddr>(QKCapSmokeTrampolineEnd) -
                                        reinterpret_cast<QC::VirtAddr>(QKCapSmokeTrampoline);
        if (trampolineSize > PAGE_SIZE)
            return false;
        QC::String::memcpy(phys_to_virt<void>(pages[0]), QKCapSmokeTrampoline, trampolineSize);
        auto* contextPage = phys_to_virt<QC::u8>(pages[1]);
        const char* argv[] = {"cap-smoke"};
        const char* envv[] = {"MODE=test"};
        const QK::App::ContextInput input{1, argv, 1, envv, "/"};
        if (QK::App::buildContextPage(contextPage, PAGE_SIZE, kContext, input) != QC::Status::Success)
            return false;
        QC::VirtAddr initialStack = 0;
        if (QK::App::buildInitialStackPage(phys_to_virt<void>(pages[2]), PAGE_SIZE, kStack,
                                           kStackTop, kTrampoline, initialStack) != QC::Status::Success)
            return false;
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
        auto* context = reinterpret_cast<QK::App::AppContext*>(contextPage);

        if (!QArch::GDT::instance().setKernelStack(
                reinterpret_cast<QC::VirtAddr>(g_entryStack + sizeof(g_entryStack)), 0))
            return false;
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
            const QC::i32 result = QKCapSmokeEnter(image.entry(), initialStack, kContext);
            context->argc = 0;
            const QC::i32 rejected = QKCapSmokeEnter(image.entry(), initialStack, kContext);
            if (vmm.switchAddressSpace(original) != QC::Status::Success)
            {
                QC_LOG_FATAL("CapSmoke", "Could not restore kernel address space");
                stop();
            }
            ok = result == 42 && rejected == -1;
        }
        if (!idt.setEntry(kExitVector, 0, 0, 0))
        {
            QC_LOG_FATAL("CapSmoke", "Could not remove diagnostic gate");
            stop();
        }
        interrupts.unregisterHandler(kExitVector);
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
    QK::Cap::ImageFrame frames[8]{};
    QC::PhysAddr entryPages[3]{};
    QK::Cap::Image image;
    const QC::Status status =
        QK::Cap::mapImage(QKCapSmokePackage, packageSize, kBias, frames, 8, image);
    if (status != QC::Status::Success)
    {
        QC_LOG_ERROR("CapSmoke", "Could not map diagnostic package, status=%d",
                     static_cast<int>(status));
        if (image.addressSpace() && QK::Cap::unmapImage(image) != QC::Status::Success)
        {
            QC_LOG_FATAL("CapSmoke", "Could not clean up incomplete diagnostic image");
            stop();
        }
        return false;
    }

    const auto codeFlags = PageFlags::Present | PageFlags::User;
    const auto dataFlags = PageFlags::Present | PageFlags::User |
                           PageFlags::Writable | PageFlags::NoExecute;
    bool ok = image.entry() == kCode && image.frameCount() == 2 &&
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
        ok = runEntry(image, entryPages);

    if (QK::Cap::unmapImage(image) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not clean up diagnostic image");
        stop();
    }
    for (QC::PhysAddr page : entryPages)
    {
        if (page)
            pmm.freePage(page);
    }
    if (pmm.freePages() != before)
    {
        QC_LOG_ERROR("CapSmoke", "Diagnostic leaked physical pages");
        ok = false;
    }
    if (!ok)
        QC_LOG_ERROR("CapSmoke", "Mapping or user entry diagnostic failed");
    return ok;
}
