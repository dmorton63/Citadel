#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>
#if defined(__unix__)
#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "QCSha256.h"
#include "QCLogger.h"
#include "QKAppABI.h"
#include "QKAppImage.h"
#include "QKAppProcess.h"
#include "QKAppProcessManager.h"
#include "QKAppPortGrants.h"
#include "QKAppLifecycleGuard.h"
#include "QKCapImage.h"
#include "QKSyscallABI.h"
#include "QKTime.h"
#include "QKMemPMM.h"
#include "QKMemHeap.h"
#include "QKMemPaging.h"
#include "QKMemTranslator.h"
#include "QKMemVMM.h"

namespace
{
static_assert(sizeof(QK::Syscall::NetRecvMetadata) == 16);
static_assert(offsetof(QK::Syscall::NetRecvMetadata, received) == 0);
static_assert(offsetof(QK::Syscall::NetRecvMetadata, sourceIp) == 8);
static_assert(offsetof(QK::Syscall::NetRecvMetadata, sourcePort) == 12);
static_assert(offsetof(QK::Syscall::NetRecvMetadata, truncated) == 14);
    constexpr QC::PhysAddr kPhysicalBase = 0x100000;
    constexpr QC::usize kPhysicalPages = 128;
    constexpr QC::usize kPayload = 160;
    constexpr char kManifest[] = "{\"permissions\":[]}";
    constexpr QC::usize kManifestSize = sizeof(kManifest) - 1;
    constexpr QC::usize kElfSize = 0x1700;
    constexpr QC::usize kCodeOffset = 0x203;
    constexpr QC::usize kCodeSize = 5000;
    constexpr QC::usize kDataOffset = 0x1600;
    constexpr QC::usize kHeader1 = kPayload + 64;
    constexpr QC::usize kHeader2 = kHeader1 + 56;
    constexpr QC::usize kHeader3 = kHeader2 + 56;
    constexpr QC::VirtAddr kBias = 0x400000;
    alignas(4096) QC::u8 g_memory[kPhysicalPages * 4096] = {};
    QC::u64 g_testNowMs = 0;
    QC::u64 g_testSleepMs = 0;
    QC::PhysAddr g_testCurrentAddressSpace = 0;
    bool g_failSnapshotAllocation = false;
    QC::usize g_snapshotAllocations = 0;
    QC::u64 testNowMs() { return g_testNowMs; }
    void testSleepMs(QC::u64 ms) { g_testSleepMs = ms; g_testNowMs += ms; }

    void write(QC::u8* dest, QC::u64 value, QC::usize size)
    {
        for (QC::usize i = 0; i < size; ++i)
            dest[i] = static_cast<QC::u8>(value >> (i * 8));
    }

    void seal(std::vector<QC::u8>& package, QC::usize manifestSize = kManifestSize)
    {
        QC::u8 material[132] = {};
        std::memcpy(material, package.data(), 68);
        QC::Sha256(package.data() + 128, manifestSize, material + 68);
        QC::Sha256(package.data() + kPayload, kElfSize, material + 100);
        QC::Sha256(material, sizeof(material), package.data() + 68);
    }

    std::vector<QC::u8> makePackage()
    {
        std::vector<QC::u8> bytes(kPayload + kElfSize, 0);
        std::memcpy(bytes.data(), "CAP0", 4);
        write(bytes.data() + 4, 2, 2);
        write(bytes.data() + 6, 1, 2);
        write(bytes.data() + 8, 128, 4);
        write(bytes.data() + 16, 1, 4);
        write(bytes.data() + 20, 128, 8);
        write(bytes.data() + 28, kManifestSize, 8);
        write(bytes.data() + 36, kPayload, 8);
        write(bytes.data() + 44, kElfSize, 8);
        std::memcpy(bytes.data() + 128, kManifest, kManifestSize);
        QC::u8* elf = bytes.data() + kPayload;
        std::memcpy(elf, "\x7f" "ELF", 4);
        elf[4] = 2;
        elf[5] = 1;
        elf[6] = 1;
        write(elf + 16, 3, 2);
        write(elf + 18, 62, 2);
        write(elf + 20, 1, 4);
        write(elf + 24, 0x1003, 8);
        write(elf + 32, 64, 8);
        write(elf + 52, 64, 2);
        write(elf + 54, 56, 2);
        write(elf + 56, 2, 2);
        write(bytes.data() + kHeader1, 1, 4);
        write(bytes.data() + kHeader1 + 4, 5, 4);
        write(bytes.data() + kHeader1 + 8, kCodeOffset, 8);
        write(bytes.data() + kHeader1 + 16, 0x1003, 8);
        write(bytes.data() + kHeader1 + 32, kCodeSize, 8);
        write(bytes.data() + kHeader1 + 40, 6000, 8);
        write(bytes.data() + kHeader1 + 48, 1, 8);
        write(bytes.data() + kHeader2, 1, 4);
        write(bytes.data() + kHeader2 + 4, 6, 4);
        write(bytes.data() + kHeader2 + 8, kDataOffset, 8);
        write(bytes.data() + kHeader2 + 16, 0x4000, 8);
        write(bytes.data() + kHeader2 + 32, 3, 8);
        write(bytes.data() + kHeader2 + 40, 16, 8);
        write(bytes.data() + kHeader2 + 48, 1, 8);
        for (QC::usize i = 0; i < kCodeSize; ++i)
            elf[kCodeOffset + i] = static_cast<QC::u8>(i % 251 + 1);
        elf[kDataOffset] = 0xaa;
        elf[kDataOffset + 1] = 0xbb;
        elf[kDataOffset + 2] = 0xcc;
        seal(bytes);
        return bytes;
    }
}

QC::PhysAddr appTestCurrentAddressSpace()
{
    return g_testCurrentAddressSpace;
}

QC::u64 getHHDMOffset()
{
    return reinterpret_cast<QC::VirtAddr>(g_memory) - kPhysicalBase;
}

namespace QC
{
    Logger::Logger() = default;
    Logger& Logger::instance()
    {
        static Logger logger;
        return logger;
    }
    void Logger::debug(const char*, const char*, ...) {}
    void Logger::info(const char*, const char*, ...) {}
    void Logger::error(const char*, const char*, ...) {}
    void Logger::fatal(const char*, const char*, ...) {}
}

namespace QK::Memory
{
    Heap::Heap() = default;
    Heap::~Heap() = default;
    Heap& Heap::instance()
    {
        static Heap heap;
        return heap;
    }
    void* Heap::allocate(QC::usize size)
    {
        if (g_failSnapshotAllocation)
            return nullptr;
        void* result = std::malloc(size);
        if (result)
            ++g_snapshotAllocations;
        return result;
    }
    void Heap::free(void* ptr)
    {
        if (ptr)
        {
            assert(g_snapshotAllocations != 0);
            --g_snapshotAllocations;
            std::free(ptr);
        }
    }
}

int main(int argc, char** argv)
{
    using namespace QK::Memory;
    using QK::Cap::Image;
    using QK::Cap::ImageFrame;
    auto& pmm = PMM::instance();
    const MemoryRegion region{kPhysicalBase, kPhysicalPages * PAGE_SIZE,
                              MemoryRegion::Type::Available};
    QC::u8 bitmap[64] = {};
    if (pmm.initialize(&region, 1, bitmap, sizeof(bitmap)) != QC::Status::Success)
    {
        std::cerr << "could not initialize test PMM\n";
        return 2;
    }
    const QC::PhysAddr kernelRoot = pmm.allocatePage();
    if (!kernelRoot)
    {
        std::cerr << "could not allocate test kernel root\n";
        return 2;
    }
    std::memset(phys_to_virt<void>(kernelRoot), 0, PAGE_SIZE);
    auto& vmm = VMM::instance();
    if (vmm.initialize(kernelRoot) != QC::Status::Success)
    {
        std::cerr << "could not initialize test VMM\n";
        return 2;
    }
    const QC::usize baseline = pmm.freePages();
    if (argc == 3 && std::strcmp(argv[1], "--map") == 0)
    {
        std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
        if (!input || input.tellg() <= 0)
        {
            std::cerr << "could not read CAP package\n";
            return 2;
        }
        std::vector<QC::u8> bytes(static_cast<std::size_t>(input.tellg()));
        input.seekg(0);
        input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
        ImageFrame storage[64]{};
        Image loaded;
        if (!input || QK::Cap::mapImage(bytes.data(), bytes.size(), kBias, storage, 64, loaded) !=
                          QC::Status::Success)
        {
            std::cerr << "CAP image mapping failed\n";
            return 1;
        }
        if (QK::Cap::unmapImage(loaded) != QC::Status::Success || pmm.freePages() != baseline)
        {
            std::cerr << "CAP image cleanup failed\n";
            return 1;
        }
        return 0;
    }
    if (argc != 1)
    {
        std::cerr << "usage: test_cap_image [--map package.cap]\n";
        return 2;
    }
    std::vector<QC::u8> package = makePackage();
    ImageFrame frames[3]{};
    Image image;

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Success);
    assert(image.addressSpace() != 0 && image.entry() == kBias + 0x1003);
    assert(image.frameCount() == 3);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Busy);
    const auto codeFlags = PageFlags::Present | PageFlags::User;
    const auto dataFlags = PageFlags::Present | PageFlags::User |
                           PageFlags::Writable | PageFlags::NoExecute;
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x1000) == codeFlags);
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x2000) == codeFlags);
    assert(vmm.getFlagsInAddressSpace(image.addressSpace(), kBias + 0x4000) == dataFlags);
    assert(!vmm.isMappedInAddressSpace(image.addressSpace(), kBias + 0x3000));
    assert(!vmm.isMappedInAddressSpace(kernelRoot, kBias + 0x1000));
    auto byteAt = [&](QC::VirtAddr address) {
        return *phys_to_virt<QC::u8>(vmm.translateInAddressSpace(image.addressSpace(), address));
    };
    assert(byteAt(kBias + 0x1000) == 0);
    for (QC::usize i = 0; i < kCodeSize; ++i)
        assert(byteAt(kBias + 0x1003 + i) == static_cast<QC::u8>(i % 251 + 1));
    for (QC::usize i = kCodeSize; i < 6000; ++i)
        assert(byteAt(kBias + 0x1003 + i) == 0);
    assert(byteAt(kBias + 0x4000) == 0xaa && byteAt(kBias + 0x4002) == 0xcc);
    assert(byteAt(kBias + 0x4003) == 0 && byteAt(kBias + 0x400f) == 0);
    assert(QK::Cap::unmapImage(image) == QC::Status::Success);
    assert(image.addressSpace() == 0 && image.frameCount() == 0 && pmm.freePages() == baseline);
    assert(QK::Cap::unmapImage(image) == QC::Status::InvalidParam);

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
           QC::Status::Success);
    QC::PhysAddr imageFrames[3]{};
    QC::PhysAddr extraFrames[3]{};
    const QC::VirtAddr extraAddresses[] = {0x405000, 0x406000, 0x408000};
    for (QC::usize i = 0; i < 3; ++i)
    {
        imageFrames[i] = frames[i].physical;
        extraFrames[i] = pmm.allocatePage();
        assert(extraFrames[i] != 0);
        phys_to_virt<QC::u8>(extraFrames[i])[0] = static_cast<QC::u8>(i + 1);
        assert(vmm.mapInAddressSpace(image.addressSpace(), extraAddresses[i], extraFrames[i],
                                     dataFlags) == QC::Status::Success);
        assert(vmm.translateInAddressSpace(image.addressSpace(), extraAddresses[i]) ==
               extraFrames[i]);
    }
    assert(QK::Cap::unmapImage(image) == QC::Status::Success);
    assert(image.addressSpace() == 0 && image.frameCount() == 0);
    assert(pmm.freePages() == baseline - 3);
    bool imageFrameReused[3]{};
    std::vector<QC::PhysAddr> availableFrames;
    while (pmm.freePages() > 0)
    {
        const QC::PhysAddr page = pmm.allocatePage();
        assert(page != 0);
        for (QC::usize i = 0; i < 3; ++i)
        {
            assert(page != extraFrames[i]);
            if (page == imageFrames[i])
                imageFrameReused[i] = true;
        }
        availableFrames.push_back(page);
    }
    for (QC::usize i = 0; i < 3; ++i)
    {
        assert(imageFrameReused[i] && frames[i].physical == 0);
        assert(phys_to_virt<QC::u8>(extraFrames[i])[0] == i + 1);
    }
    for (QC::PhysAddr page : availableFrames)
        pmm.freePage(page);
    for (QC::PhysAddr page : extraFrames)
    {
        const QC::usize beforeFree = pmm.freePages();
        pmm.freePage(page);
        assert(pmm.freePages() == beforeFree + 1);
    }
    assert(pmm.freePages() == baseline);

    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 2, image) ==
           QC::Status::OutOfMemory);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias + 1, frames, 3, image) ==
           QC::Status::InvalidParam);
    assert(QK::Cap::mapImage(package.data(), package.size(), kBias, nullptr, 3, image) ==
           QC::Status::InvalidParam);
    assert(pmm.freePages() == baseline);
    auto bad = package;
    bad[kPayload + kCodeOffset] ^= 1;
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::InvalidParam);
    bad = package;
    write(bad.data() + kHeader2 + 16, 0x2000, 8);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::NotSupported);
    bad = package;
    write(bad.data() + kPayload + 24, kCodeOffset, 8);
    write(bad.data() + kHeader1 + 16, kCodeOffset, 8);
    write(bad.data() + kHeader1 + 48, 0x200000, 8);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias + PAGE_SIZE, frames, 3, image) ==
           QC::Status::NotSupported);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), 0, frames, 3, image) ==
           QC::Status::InvalidParam);
    bad = package;
    write(bad.data() + kHeader2 + 4, 2, 4);
    seal(bad);
    assert(QK::Cap::mapImage(bad.data(), bad.size(), kBias, frames, 3, image) ==
           QC::Status::NotSupported);
    assert(QK::Cap::mapImage(package.data(), package.size(), 0x00007FFFFFFFF000ull,
                             frames, 3, image) == QC::Status::InvalidParam);
    assert(pmm.freePages() == baseline);

    const char* args[] = {"test-app"};
    const char* environment[] = {"MODE=test"};
    const QK::App::ContextInput input{1, args, 1, environment, "/"};
    const QK::App::ImageLayout layout{kBias, 0x406000, 0x408000, 0x408ff0, 0x405000};
    QK::App::PreparedImage prepared;
    assert(!QK::App::hasUnmappedStackGuard(prepared));
    assert(QK::App::prepareImage(package.data(), package.size(), layout, input,
                                 frames, 3, prepared) == QC::Status::Success);
    assert(prepared.addressSpace() != 0 && prepared.entry() == kBias + 0x1003);
    assert(prepared.imageFrameCount() == 3 && prepared.context() == layout.context);
    assert(prepared.initialStack() == layout.stackTop - sizeof(QC::u64));
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(QK::App::hasUnmappedStackGuard(prepared));
    assert(vmm.getFlagsInAddressSpace(prepared.addressSpace(), layout.context) ==
           (PageFlags::Present | PageFlags::User | PageFlags::NoExecute));
    assert(vmm.getFlagsInAddressSpace(prepared.addressSpace(), layout.stackPage) == dataFlags);
    assert(!vmm.isMappedInAddressSpace(prepared.addressSpace(), layout.returnAddress));
    QK::App::AppContext appContext{};
    assert(vmm.copyFromUser(prepared.addressSpace(), &appContext, layout.context, sizeof(appContext)) ==
           QC::Status::Success);
    assert(appContext.argc == 1 && appContext.envc == 1);
    QC::VirtAddr argumentAddress = 0;
    assert(vmm.copyFromUser(prepared.addressSpace(), &argumentAddress,
                            reinterpret_cast<QC::VirtAddr>(appContext.argv), sizeof(argumentAddress)) ==
           QC::Status::Success);
    char argument[sizeof("test-app")]{};
    assert(vmm.copyFromUser(prepared.addressSpace(), argument, argumentAddress, sizeof(argument)) ==
           QC::Status::Success);
    assert(std::strcmp(argument, args[0]) == 0);
    QC::VirtAddr returnAddress = 0;
    assert(vmm.copyFromUser(prepared.addressSpace(), &returnAddress, prepared.initialStack(),
                            sizeof(returnAddress)) == QC::Status::Success);
    assert(returnAddress == layout.returnAddress);
    const QC::PhysAddr trampolineFrame = pmm.allocatePage();
    assert(trampolineFrame != 0);
    const QC::VirtAddr guardPage = layout.stackPage - PAGE_SIZE;
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), guardPage, trampolineFrame, dataFlags) ==
           QC::Status::Success);
    assert(!QK::App::hasUnmappedStackGuard(prepared));
    assert(vmm.unmapInAddressSpace(prepared.addressSpace(), guardPage) == QC::Status::Success);
    assert(QK::App::hasUnmappedStackGuard(prepared));
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), guardPage, trampolineFrame,
                                 PageFlags::Present | PageFlags::NoExecute) == QC::Status::Success);
    assert(!QK::App::hasUnmappedStackGuard(prepared));
    assert(vmm.unmapInAddressSpace(prepared.addressSpace(), guardPage) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), layout.returnAddress, trampolineFrame,
                                 PageFlags::Present | PageFlags::User | PageFlags::NoExecute) ==
           QC::Status::Success);
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(vmm.unmapInAddressSpace(prepared.addressSpace(), layout.returnAddress) ==
           QC::Status::Success);
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), layout.returnAddress, trampolineFrame,
                                 PageFlags::Present | PageFlags::User) == QC::Status::Success);
    assert(QK::App::hasExecutableEntryAndReturn(prepared));
    const QC::VirtAddr alteredReturn = prepared.entry();
    assert(vmm.copyToUser(prepared.addressSpace(), prepared.initialStack(), &alteredReturn,
                          sizeof(alteredReturn)) == QC::Status::Success);
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(vmm.copyToUser(prepared.addressSpace(), prepared.initialStack(), &returnAddress,
                          sizeof(returnAddress)) == QC::Status::Success);
    assert(QK::App::hasExecutableEntryAndReturn(prepared));
    const QC::VirtAddr entryPage = prepared.entry() & ~(PAGE_SIZE - 1);
    const QC::PhysAddr entryFrame = vmm.translateInAddressSpace(prepared.addressSpace(), entryPage);
    assert(entryFrame != 0);
    assert(vmm.unmapInAddressSpace(prepared.addressSpace(), entryPage) == QC::Status::Success);
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), entryPage, entryFrame,
                                 PageFlags::Present | PageFlags::User | PageFlags::NoExecute) ==
           QC::Status::Success);
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(vmm.unmapInAddressSpace(prepared.addressSpace(), entryPage) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(prepared.addressSpace(), entryPage, entryFrame,
                                 PageFlags::Present | PageFlags::User) == QC::Status::Success);
    assert(QK::App::hasExecutableEntryAndReturn(prepared));
    assert(QK::App::prepareImage(package.data(), package.size(), layout, input,
                                 frames, 3, prepared) == QC::Status::Busy);
    assert(QK::App::releaseImage(prepared) == QC::Status::Success);
    assert(prepared.addressSpace() == 0 && prepared.context() == 0 && prepared.initialStack() == 0);
    assert(!QK::App::hasExecutableEntryAndReturn(prepared));
    assert(!QK::App::hasUnmappedStackGuard(prepared));
    pmm.freePage(trampolineFrame);
    for (const ImageFrame& frame : frames)
        assert(frame.physical == 0);
    assert(pmm.freePages() == baseline);
    assert(QK::App::releaseImage(prepared) == QC::Status::InvalidParam);

    QK::App::ProcessImage<3> process;
    using ProcessState = QK::App::ProcessImageState;
    assert(process.state() == ProcessState::Empty);
    assert(process.beginExecution() == QC::Status::InvalidParam);
    assert(process.finishExecution() == QC::Status::InvalidParam);
    assert(process.release() == QC::Status::InvalidParam);
    assert(process.prepare(nullptr, 0, layout, input) == QC::Status::InvalidParam);
    assert(process.state() == ProcessState::Empty && pmm.freePages() == baseline);
    assert(process.prepare(package.data(), package.size(), layout, input) == QC::Status::Success);
    assert(process.state() == ProcessState::Prepared && process.image().imageFrameCount() == 3);
    assert(process.prepare(package.data(), package.size(), layout, input) == QC::Status::Busy);
    assert(process.beginExecution() == QC::Status::Error);
    assert(process.state() == ProcessState::Prepared);
    const QC::PhysAddr processTrampoline = pmm.allocatePage();
    assert(processTrampoline != 0);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.returnAddress,
                                 processTrampoline, PageFlags::Present | PageFlags::User |
                                                        PageFlags::NoExecute) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.returnAddress) ==
           QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.returnAddress,
                                 processTrampoline, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    const QC::VirtAddr processEntryPage = process.image().entry() & ~(PAGE_SIZE - 1);
    const QC::PhysAddr processEntryFrame =
        vmm.translateInAddressSpace(process.image().addressSpace(), processEntryPage);
    assert(processEntryFrame != 0);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), processEntryPage) ==
           QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), processEntryPage,
                                 processEntryFrame, PageFlags::Present | PageFlags::User |
                                                        PageFlags::NoExecute) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), processEntryPage) ==
           QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), processEntryPage,
                                 processEntryFrame, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    const QC::PhysAddr processGuard = pmm.allocatePage();
    assert(processGuard != 0);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), guardPage, processGuard, dataFlags) ==
           QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), guardPage) == QC::Status::Success);
    pmm.freePage(processGuard);
    const QC::VirtAddr wrongReturn = process.image().entry();
    assert(vmm.copyToUser(process.image().addressSpace(), process.image().initialStack(), &wrongReturn,
                          sizeof(wrongReturn)) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.copyToUser(process.image().addressSpace(), process.image().initialStack(), &returnAddress,
                          sizeof(returnAddress)) == QC::Status::Success);
    const QC::PhysAddr contextFrame =
        vmm.translateInAddressSpace(process.image().addressSpace(), layout.context);
    const QC::PhysAddr stackFrame =
        vmm.translateInAddressSpace(process.image().addressSpace(), layout.stackPage);
    assert(contextFrame != 0 && stackFrame != 0);
    const PageFlags contextFlags = PageFlags::Present | PageFlags::User | PageFlags::NoExecute;
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.context) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.context, contextFrame,
                                 contextFlags | PageFlags::Writable) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.context) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.context, contextFrame,
                                 PageFlags::Present | PageFlags::User) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.context) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.context, contextFrame,
                                 PageFlags::Present | PageFlags::NoExecute) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.context) == QC::Status::Success);
    const QC::PhysAddr replacementFrame = pmm.allocatePage();
    assert(replacementFrame != 0);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.context, replacementFrame,
                                 contextFlags) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.context) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.context, contextFrame,
                                 contextFlags) == QC::Status::Success);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.stackPage) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.stackPage, stackFrame,
                                 contextFlags) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.stackPage) == QC::Status::Success);
    constexpr QC::PhysAddr unmappedPhysical = 0x8000000000ull;
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.stackPage, unmappedPhysical,
                                 dataFlags) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.stackPage) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.stackPage, stackFrame,
                                 PageFlags::Present | PageFlags::User) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.stackPage) == QC::Status::Success);
    std::memcpy(phys_to_virt<QC::u8>(replacementFrame) +
                    (process.image().initialStack() - layout.stackPage),
                &returnAddress, sizeof(returnAddress));
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.stackPage, replacementFrame,
                                 dataFlags) == QC::Status::Success);
    assert(process.beginExecution() == QC::Status::Error);
    assert(vmm.unmapInAddressSpace(process.image().addressSpace(), layout.stackPage) == QC::Status::Success);
    assert(vmm.mapInAddressSpace(process.image().addressSpace(), layout.stackPage, stackFrame,
                                 dataFlags) == QC::Status::Success);
    pmm.freePage(replacementFrame);
    constexpr QC::u64 addressMask = 0x000FFFFFFFFFF000ull;
    QC::u64* stackRoot = phys_to_virt<QC::u64>(process.image().addressSpace());
    QC::u64* stackPdpt = phys_to_virt<QC::u64>(stackRoot[pml4Index(layout.stackPage)] & addressMask);
    QC::u64* stackPd = phys_to_virt<QC::u64>(stackPdpt[pdptIndex(layout.stackPage)] & addressMask);
    QC::u64* stackPt = phys_to_virt<QC::u64>(stackPd[pdIndex(layout.stackPage)] & addressMask);
    QC::u64& stackLeaf = stackPt[ptIndex(layout.stackPage)];
    const QC::u64 savedStackLeaf = stackLeaf;
    stackLeaf &= ~(1ull << 63);
    assert(process.beginExecution() == QC::Status::Error);
    stackLeaf = savedStackLeaf;
    assert(process.beginExecution() == QC::Status::Success);
    const QC::usize activeFreePages = pmm.freePages();
    assert(process.beginExecution() == QC::Status::InvalidParam);
    assert(process.release() == QC::Status::Busy);
    assert(process.state() == ProcessState::Active && pmm.freePages() == activeFreePages);
    QK::App::AppContext activeContext{};
    assert(vmm.copyFromUser(process.image().addressSpace(), &activeContext, layout.context,
                            sizeof(activeContext)) == QC::Status::Success);
    assert(activeContext.argc == 1);
    assert(process.finishExecution() == QC::Status::Success);
    assert(process.finishExecution() == QC::Status::InvalidParam);
    assert(process.beginExecution() == QC::Status::InvalidParam);
    assert(process.release() == QC::Status::Success);
    pmm.freePage(processTrampoline);
    assert(process.state() == ProcessState::Empty && pmm.freePages() == baseline);
    assert(process.prepare(package.data(), package.size(), layout, input) == QC::Status::Success);
    assert(process.release() == QC::Status::Success && pmm.freePages() == baseline);
    QK::App::ProcessImage<2> tooSmall;
    assert(tooSmall.prepare(package.data(), package.size(), layout, input) == QC::Status::OutOfMemory);
    assert(tooSmall.state() == ProcessState::Empty && pmm.freePages() == baseline);

    auto& processManager = QK::App::ProcessManager::instance();
    QK::App::ProcessSlotView slotView{};
    assert(processManager.spawn("invalid", 0, nullptr, 0, layout, input) == 0);
    assert(processManager.spawn("oversized", 0, package.data(), ~QC::usize{0},
                                layout, input) == 0);
    g_failSnapshotAllocation = true;
    assert(processManager.spawn("no-snapshot", 0, package.data(), package.size(), layout, input) == 0);
    g_failSnapshotAllocation = false;
    assert(g_snapshotAllocations == 0);
    auto corruptSnapshot = package;
    corruptSnapshot[kPayload + kCodeOffset] ^= 1;
    assert(processManager.spawn("corrupt-snapshot", 0, corruptSnapshot.data(),
                                corruptSnapshot.size(), layout, input) == 0);
    assert(g_snapshotAllocations == 0);
    assert(processManager.copySlot(1, slotView) == false);
    const QC::u32 pid = processManager.spawn("test-process", 7, package.data(),
                                             package.size(), layout, input);
    assert(pid != 0);
    assert(processManager.copySlot(pid, slotView));
    assert(slotView.pid == pid && slotView.parentPid == 7 &&
           slotView.state == QK::App::ProcessSlotState::Prepared);
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.currentPid() == 0);
    assert(processManager.activate(pid) == QC::Status::Error);
    const QC::PhysAddr managerTrampoline = pmm.allocatePage();
    assert(managerTrampoline != 0);
    assert(vmm.mapInAddressSpace(slotView.addressSpace, layout.returnAddress,
                                 managerTrampoline, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    assert(processManager.activate(pid) == QC::Status::Success);
    assert(processManager.copySlot(pid, slotView));
    assert(slotView.state == QK::App::ProcessSlotState::Running);
    assert(processManager.currentPid() == pid);
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.currentPid() == 0);
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.activate(pid) == QC::Status::InvalidParam);
    assert(processManager.terminate(pid, 42) == QC::Status::Busy);
    assert(processManager.currentPid() == pid);
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.terminate(pid, 42) == QC::Status::Success);
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.currentPid() == 0);
    assert(processManager.terminate(pid, 99) == QC::Status::InvalidParam);
    QC::i32 managerExitCode = -1;
    assert(processManager.reap(pid, managerExitCode) == QC::Status::Busy);
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.reap(pid, managerExitCode) == QC::Status::Success);
    assert(managerExitCode == 42);
    pmm.freePage(managerTrampoline);
    assert(processManager.activate(0xFFFFFFFFu) == QC::Status::NotFound);
    assert(processManager.reap(0xFFFFFFFFu, managerExitCode) == QC::Status::NotFound);
    const QC::u32 cancelPid = processManager.spawn("cancel-process", pid,
                                                   package.data(), package.size(),
                                                   layout, input);
    assert(cancelPid != 0 && cancelPid != pid);
    assert(processManager.copySlot(cancelPid, slotView));
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.cancel(cancelPid) == QC::Status::Busy);
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.cancel(cancelPid) == QC::Status::Success);
    assert(processManager.cancel(cancelPid) == QC::Status::NotFound);

    auto networkPackage = makePackage();
    constexpr char networkManifest[] = "{\"permissions\":[\"net.client\"]}";
    static_assert(sizeof(networkManifest) - 1 <= kPayload - 128);
    std::memcpy(networkPackage.data() + 128, networkManifest, sizeof(networkManifest) - 1);
    write(networkPackage.data() + 28, sizeof(networkManifest) - 1, 8);
    seal(networkPackage, sizeof(networkManifest) - 1);
    const QC::u32 networkPid = processManager.spawn("network-process", 0, networkPackage.data(),
                                                     networkPackage.size(), layout, input);
    assert(networkPid != 0 && processManager.copySlot(networkPid, slotView));
    QC::u8 networkDigest[32]{};
    QC::Sha256(networkPackage.data(), networkPackage.size(), networkDigest);
    assert(std::memcmp(slotView.packageDigest, networkDigest, sizeof(networkDigest)) == 0);
    const QC::u8 originalCode = networkPackage[kPayload + kCodeOffset];
    networkPackage[kPayload + kCodeOffset] ^= 1;
    QC::u8 mappedCode = 0;
    assert(vmm.copyFromUser(slotView.addressSpace, &mappedCode, kBias + 0x1003, 1) ==
           QC::Status::Success);
    assert(mappedCode == originalCode);
    networkPackage[kPayload + kCodeOffset] = originalCode;
    assert(g_snapshotAllocations == 0);
    const QC::PhysAddr networkTrampoline = pmm.allocatePage();
    assert(networkTrampoline != 0);
    assert(vmm.mapInAddressSpace(slotView.addressSpace, layout.returnAddress,
                                 networkTrampoline, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    assert(processManager.activate(networkPid) == QC::Status::Success);
    g_testCurrentAddressSpace = slotView.addressSpace;
    auto& portGrants = QK::App::PortGrants::instance();
    QC::u64 portGrant = 0;
    assert(portGrants.issue(QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                            QK::App::PortGrantIntent::Client, 0, portGrant) == QC::Status::NotSupported);
    assert(processManager.setNetworkApprovalForTest(networkPid, QK::Cap::PermissionNetClient) ==
           QC::Status::Success);
    assert(portGrants.issue(QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                            QK::App::PortGrantIntent::Client, 0, portGrant) == QC::Status::Success);
    assert(portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                             QK::App::PortGrantIntent::Client));
    {
        std::atomic<bool> held{false};
        std::atomic<bool> release{false};
        std::thread holder([&] {
            QK::App::Detail::LifecycleGuard guard;
            assert(guard);
            held.store(true);
            held.notify_one();
            release.wait(false);
        });
        held.wait(false);
        QC::u64 blockedGrant = 1;
        QC::usize revoked = 1;
        QK::App::ProcessSlotView snapshot[2]{};
        QC::usize snapshotCount = 1;
        assert(processManager.copySlots(snapshot, 2, snapshotCount) == QC::Status::Busy &&
               snapshotCount == 0);
        assert(portGrants.issue(QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                                QK::App::PortGrantIntent::Client, 0, blockedGrant) ==
               QC::Status::Busy);
        assert(blockedGrant == 0);
        assert(!portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                                  QK::App::PortGrantIntent::Client));
        assert(portGrants.revokeForOwner(networkPid, revoked) == QC::Status::Busy && revoked == 0);
        assert(processManager.terminate(networkPid, 0) == QC::Status::Busy);
        release.store(true);
        release.notify_one();
        holder.join();
    }
    QK::App::ProcessSlotView snapshot[2]{};
    QC::usize snapshotCount = 0;
    assert(processManager.copySlots(snapshot, 2, snapshotCount) == QC::Status::Success);
    assert(snapshotCount == 1 && snapshot[0].pid == networkPid);
    assert(std::memcmp(snapshot[0].packageDigest, networkDigest, sizeof(networkDigest)) == 0);
    assert(processManager.setNetworkApprovalForTest(networkPid, 0) == QC::Status::Success);
    assert(!portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                              QK::App::PortGrantIntent::Client));
    assert(processManager.setNetworkApprovalForTest(networkPid, QK::Cap::PermissionNetClient) ==
           QC::Status::Success);
    assert(!portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                              QK::App::PortGrantIntent::Client));
    assert(portGrants.issue(QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                            QK::App::PortGrantIntent::Client, 0, portGrant) == QC::Status::Success);
    const QC::PhysAddr networkAddressSpace = slotView.addressSpace;
    auto otherPackage = networkPackage;
    otherPackage[kPayload + kCodeOffset] ^= 1;
    seal(otherPackage, sizeof(networkManifest) - 1);
    const QC::u32 otherPid = processManager.spawn("other-network-process", 0,
                                                   otherPackage.data(), otherPackage.size(),
                                                   layout, input);
    assert(otherPid != 0 && processManager.copySlot(otherPid, slotView));
    assert(std::memcmp(slotView.packageDigest, networkDigest, sizeof(networkDigest)) != 0);
    const QC::PhysAddr otherTrampoline = pmm.allocatePage();
    assert(otherTrampoline != 0);
    assert(vmm.mapInAddressSpace(slotView.addressSpace, layout.returnAddress,
                                 otherTrampoline, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    assert(processManager.activate(otherPid) == QC::Status::Success);
    assert(processManager.setNetworkApprovalForTest(otherPid, QK::Cap::PermissionNetClient) ==
           QC::Status::Success);
    assert(processManager.currentPid() == networkPid);
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.currentPid() == otherPid);
    assert(!portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                              QK::App::PortGrantIntent::Client));
    g_testCurrentAddressSpace = networkAddressSpace;
    assert(portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                             QK::App::PortGrantIntent::Client));
    assert(processManager.terminate(otherPid, 0) == QC::Status::Success);
    assert(processManager.currentPid() == networkPid);
    assert(processManager.reap(otherPid, managerExitCode) == QC::Status::Success);
    pmm.freePage(otherTrampoline);
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.terminate(networkPid, 0) == QC::Status::Success);
    assert(processManager.copySlot(networkPid, slotView));
    assert(slotView.approvedNetworkPermissions == 0);
    QC::usize revoked = 1;
    assert(portGrants.revokeForOwner(networkPid, revoked) == QC::Status::Success && revoked == 0);
    assert(processManager.reap(networkPid, managerExitCode) == QC::Status::Success);
    pmm.freePage(networkTrampoline);
    g_testCurrentAddressSpace = kernelRoot;
    const QC::u32 replacementPid = processManager.spawn("replacement-process", 0,
                                                         networkPackage.data(), networkPackage.size(),
                                                         layout, input);
    assert(replacementPid != 0 && replacementPid != networkPid);
    assert(processManager.copySlot(replacementPid, slotView));
    assert(slotView.addressSpace == networkAddressSpace);
    assert(std::memcmp(slotView.packageDigest, networkDigest, sizeof(networkDigest)) == 0);
    assert((slotView.permissions & QK::Cap::PermissionNetClient) != 0);
    assert(slotView.approvedNetworkPermissions == 0);
    const QC::PhysAddr replacementTrampoline = pmm.allocatePage();
    assert(replacementTrampoline != 0);
    assert(vmm.mapInAddressSpace(slotView.addressSpace, layout.returnAddress,
                                 replacementTrampoline, PageFlags::Present | PageFlags::User) ==
           QC::Status::Success);
    assert(processManager.activate(replacementPid) == QC::Status::Success);
    g_testCurrentAddressSpace = slotView.addressSpace;
    assert(processManager.currentPid() == replacementPid);
    assert(processManager.setNetworkApprovalForTest(replacementPid, QK::Cap::PermissionNetClient) ==
           QC::Status::Success);
    assert(!portGrants.allows(portGrant, QK::SecurityCenter::NetworkPortProtocol::UDP, 53,
                              QK::App::PortGrantIntent::Client));
    g_testCurrentAddressSpace = kernelRoot;
    assert(processManager.terminate(replacementPid, 0) == QC::Status::Success);
    assert(processManager.reap(replacementPid, managerExitCode) == QC::Status::Success);
    pmm.freePage(replacementTrampoline);
    g_testCurrentAddressSpace = kernelRoot;
    QC::u32 lastPid = ~QC::u32{0};
    assert(QK::App::Detail::allocateProcessId(lastPid) == ~QC::u32{0});
    assert(QK::App::Detail::allocateProcessId(lastPid) == 0);
    assert(QK::App::Detail::allocateProcessId(lastPid) == 0);

    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessExit, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessSpawn, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessWait, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::InvalidArg));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessSleep, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    QK::Time::setProvider(testNowMs, testSleepMs);
    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessSleep, 1500000) == 0);
    assert(g_testSleepMs == 1 && g_testNowMs == 1);
    assert(QK::Syscall::dispatch(QK::Syscall::Id::ProcessSleep, 0) ==
           0);
    g_testNowMs = 7;
    assert(QK::Syscall::dispatch(QK::Syscall::Id::TimeMonotonicNs) == 7000000);
    g_testNowMs = ~QC::u64{0} / 1000000ULL + 1;
    assert(QK::Syscall::dispatch(QK::Syscall::Id::TimeMonotonicNs) ==
           static_cast<QC::i64>(QK::Syscall::Error::Unknown));
    g_testNowMs = 0;
    assert(QK::Syscall::dispatch(QK::Syscall::Id::TimeRealtimeNs) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::TimeTimerCreate) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::TimeTimerWait) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileStat, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileOpen, 0, 0, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileClose, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileRead, 0, 0, 1, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileWrite, 0, 0, 1, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileSeek, 0, 0, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileRemove, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileRename, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::FileList, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::UiWindowCreate, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::CapabilityDenied));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::UiWindowDestroy, 1) ==
           static_cast<QC::i64>(QK::Syscall::Error::CapabilityDenied));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::UiWindowShow, 1, 1) ==
           static_cast<QC::i64>(QK::Syscall::Error::CapabilityDenied));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::UiEventPoll, 1, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::CapabilityDenied));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::GfxSurfaceCreate, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::CapabilityDenied));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::IpcChannelCreate, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotFound));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::NetSocket, 0, 0, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::NetConnect, 0, 0, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));
    assert(QK::Syscall::dispatch(QK::Syscall::Id::NetClose, 0) ==
           static_cast<QC::i64>(QK::Syscall::Error::NotImplemented));

#if defined(__unix__)
    const pid_t child = fork();
    assert(child >= 0);
    if (child == 0)
    {
        const rlimit noCore{0, 0};
        if (setrlimit(RLIMIT_CORE, &noCore) != 0)
            _exit(2);
        {
            QK::App::ProcessImage<3> abandoned;
            if (abandoned.prepare(package.data(), package.size(), layout, input) != QC::Status::Success)
                _exit(3);
        }
        _exit(4);
    }
    int childStatus = 0;
    assert(waitpid(child, &childStatus, 0) == child);
    assert(WIFSIGNALED(childStatus) && WTERMSIG(childStatus) == SIGILL);
#endif

    struct RuntimeHeader
    {
        QC::u32 type;
        QC::u32 flags;
    };
    const RuntimeHeader unsupported[] = {
        {2, 0}, {5, 0}, {7, 0}, {0x6474e551, 7}
    };
    for (const RuntimeHeader header : unsupported)
    {
        auto withHeader = package;
        write(withHeader.data() + kPayload + 56, 3, 2);
        write(withHeader.data() + kHeader3, header.type, 4);
        write(withHeader.data() + kHeader3 + 4, header.flags, 4);
        seal(withHeader);
        assert(QK::Cap::mapImage(withHeader.data(), withHeader.size(), kBias, frames, 3, image) ==
               QC::Status::Success);
        assert(image.hasUnsupportedRuntimeHeaders());
        assert(QK::Cap::unmapImage(image) == QC::Status::Success);
        assert(!image.hasUnsupportedRuntimeHeaders());
        assert(QK::App::prepareImage(withHeader.data(), withHeader.size(), layout, input,
                                     frames, 3, prepared) == QC::Status::NotSupported);
        assert(prepared.addressSpace() == 0 && prepared.context() == 0 &&
               prepared.initialStack() == 0 && pmm.freePages() == baseline);
        for (const ImageFrame& frame : frames)
            assert(frame.physical == 0);
    }
    auto nonExecutableStack = package;
    write(nonExecutableStack.data() + kPayload + 56, 3, 2);
    write(nonExecutableStack.data() + kHeader3, 0x6474e551, 4);
    write(nonExecutableStack.data() + kHeader3 + 4, 6, 4);
    seal(nonExecutableStack);
    assert(QK::App::prepareImage(nonExecutableStack.data(), nonExecutableStack.size(), layout, input,
                                 frames, 3, prepared) == QC::Status::Success);
    assert(QK::App::releaseImage(prepared) == QC::Status::Success);
    assert(pmm.freePages() == baseline);

    auto invalidLayout = layout;
    invalidLayout.context = kBias + 0x1000;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::Busy);
    invalidLayout = layout;
    invalidLayout.stackPage = layout.context;
    invalidLayout.stackTop = layout.context + PAGE_SIZE - 16;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::Busy);
    invalidLayout = layout;
    invalidLayout.stackTop = layout.stackPage + 128;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::InvalidParam);
    invalidLayout = layout;
    invalidLayout.stackPage = kBias + 0x3000;
    invalidLayout.stackTop = invalidLayout.stackPage + PAGE_SIZE - 16;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::InvalidParam);
    invalidLayout = layout;
    invalidLayout.stackPage = layout.context + PAGE_SIZE;
    invalidLayout.stackTop = invalidLayout.stackPage + PAGE_SIZE - 16;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::InvalidParam);
    invalidLayout = layout;
    invalidLayout.returnAddress = guardPage + 8;
    assert(QK::App::prepareImage(package.data(), package.size(), invalidLayout, input,
                                 frames, 3, prepared) == QC::Status::InvalidParam);
    const QK::App::ContextInput invalidInput{1, nullptr, 0, nullptr, "/"};
    assert(QK::App::prepareImage(package.data(), package.size(), layout, invalidInput,
                                 frames, 3, prepared) == QC::Status::InvalidParam);
    assert(prepared.addressSpace() == 0 && prepared.context() == 0 && prepared.initialStack() == 0);
    assert(pmm.freePages() == baseline);

    auto lowStackLayout = layout;
    lowStackLayout.stackPage = PAGE_SIZE;
    lowStackLayout.stackTop = 2 * PAGE_SIZE - 16;
    assert(QK::App::prepareImage(package.data(), package.size(), lowStackLayout, input,
                                 frames, 3, prepared) == QC::Status::Success);
    assert(QK::App::hasUnmappedStackGuard(prepared));
    assert(QK::App::releaseImage(prepared) == QC::Status::Success);
    assert(pmm.freePages() == baseline);

    const QK::App::ImageLayout sparseLayout{kBias, 0x800000, 0x40000000, 0x40000ff0, 0x405000};
    for (QC::usize available = 0; available < 12; ++available)
    {
        std::vector<QC::PhysAddr> held;
        while (pmm.freePages() > available)
            held.push_back(pmm.allocatePage());
        assert(QK::App::prepareImage(package.data(), package.size(), sparseLayout, input,
                                     frames, 3, prepared) == QC::Status::OutOfMemory);
        assert(prepared.addressSpace() == 0 && pmm.freePages() == available);
        for (QC::PhysAddr page : held)
            pmm.freePage(page);
        assert(pmm.freePages() == baseline);
    }
    {
        std::vector<QC::PhysAddr> held;
        while (pmm.freePages() > 12)
            held.push_back(pmm.allocatePage());
        assert(QK::App::prepareImage(package.data(), package.size(), sparseLayout, input,
                                     frames, 3, prepared) == QC::Status::Success);
        assert(pmm.freePages() == 0);
        assert(QK::App::releaseImage(prepared) == QC::Status::Success);
        assert(pmm.freePages() == 12);
        for (QC::PhysAddr page : held)
            pmm.freePage(page);
        assert(pmm.freePages() == baseline);
    }

    for (QC::usize available = 1; available <= 6; ++available)
    {
        std::vector<QC::PhysAddr> held;
        while (pmm.freePages() > available)
            held.push_back(pmm.allocatePage());
        assert(QK::Cap::mapImage(package.data(), package.size(), kBias, frames, 3, image) ==
               QC::Status::OutOfMemory);
        assert(image.addressSpace() == 0 && pmm.freePages() == available);
        for (QC::PhysAddr page : held)
            pmm.freePage(page);
        assert(pmm.freePages() == baseline);
    }
    std::cout << "CAP image mapping tests passed\n";
}
