#include "QKCapImage.h"
#include "QCLogger.h"
#include "QKMemPMM.h"
#include "QKMemVMM.h"

extern "C"
{
    extern const QC::u8 QKCapSmokePackage[];
    extern const QC::u8 QKCapSmokePackageEnd[];
}

namespace
{
    constexpr QC::VirtAddr kBias = 0x400000;
    constexpr QC::VirtAddr kCode = kBias + 0x1000;
    constexpr QC::VirtAddr kData = kBias + 0x3000;
    constexpr QC::u8 kExpectedCode[] = {0xb8, 42, 0, 0, 0, 0xc3};
    constexpr QC::u8 kExpectedData[] = {0x12, 0x34, 0x56, 0x78};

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

    if (QK::Cap::unmapImage(image) != QC::Status::Success)
    {
        QC_LOG_FATAL("CapSmoke", "Could not clean up diagnostic image");
        stop();
    }
    if (pmm.freePages() != before)
    {
        QC_LOG_ERROR("CapSmoke", "Diagnostic leaked physical pages");
        ok = false;
    }
    if (!ok)
        QC_LOG_ERROR("CapSmoke", "Mapped content, permissions, or address space mismatch");
    return ok;
}
