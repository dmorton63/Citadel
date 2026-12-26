#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <string>

#include "QKAppABI.h"
#include "QKAppContext.h"
#include "QKMemPMM.h"

int main()
{
    using namespace QK::App;
    constexpr QC::VirtAddr base = 0x406000;
    constexpr QC::usize size = QK::Memory::PAGE_SIZE;
    QC::u8 storage[size + 2];
    QC::u8* page = storage + 1;
    std::memset(storage, 0xa5, sizeof(storage));

    const char* argv[] = {"first", "", "third"};
    const char* envv[] = {"A=1", "B=two"};
    ContextInput input{3, argv, 2, envv, "/home"};
    assert(buildContextPage(page, size, base, input) == QC::Status::Success);
    assert(storage[0] == 0xa5 && storage[size + 1] == 0xa5);

    AppContext context;
    std::memcpy(&context, page, sizeof(context));
    assert(context.argc == 3 && context.envc == 2);
    assert(context.capsHandle == 0 && context.stdIn == 0 &&
           context.stdOut == 0 && context.stdErr == 0);
    for (QC::usize i = 4; i < 8; ++i)
        assert(page[i] == 0 && page[i + 16] == 0);
    auto stringAt = [&](QC::u64 address) -> const char* {
        assert(address >= base && address < base + size);
        return reinterpret_cast<const char*>(page + address - base);
    };
    auto pointerAt = [&](QC::u64 array, QC::usize index) {
        assert(array >= base && array + (index + 1) * sizeof(QC::u64) <= base + size);
        QC::u64 pointer;
        std::memcpy(&pointer, page + array - base + index * sizeof(pointer), sizeof(pointer));
        return pointer;
    };
    const auto argArray = reinterpret_cast<QC::u64>(context.argv);
    const auto envArray = reinterpret_cast<QC::u64>(context.envv);
    for (QC::usize i = 0; i < 3; ++i)
        assert(std::strcmp(stringAt(pointerAt(argArray, i)), argv[i]) == 0);
    for (QC::usize i = 0; i < 2; ++i)
        assert(std::strcmp(stringAt(pointerAt(envArray, i)), envv[i]) == 0);
    assert(pointerAt(argArray, 3) == 0 && pointerAt(envArray, 2) == 0);
    assert(std::strcmp(stringAt(reinterpret_cast<QC::u64>(context.cwd)), "/home") == 0);

    ContextInput empty{0, nullptr, 0, nullptr, "/"};
    assert(buildContextPage(page, size, base, empty) == QC::Status::Success);
    std::memcpy(&context, page, sizeof(context));
    assert(context.argc == 0 && context.envc == 0);
    assert(pointerAt(reinterpret_cast<QC::u64>(context.argv), 0) == 0);
    assert(pointerAt(reinterpret_cast<QC::u64>(context.envv), 0) == 0);
    assert(buildContextPage(page, size, 0x00007ffffffff000ull, empty) == QC::Status::Success);

    const QC::usize exactLength = size - sizeof(AppContext) - 3 * sizeof(QC::u64) - 3;
    std::string exact(exactLength, 'x');
    const char* largeArg[] = {exact.c_str()};
    ContextInput large{1, largeArg, 0, nullptr, "/"};
    assert(buildContextPage(page, size, base, large) == QC::Status::Success);
    assert(page[size - 1] == 0);
    exact += 'x';
    largeArg[0] = exact.c_str();

    QC::u8 before[size];
    std::memcpy(before, page, size);
    auto unchanged = [&] { assert(std::memcmp(before, page, size) == 0); };
    assert(buildContextPage(page, size, base, large) == QC::Status::OutOfMemory);
    unchanged();
    assert(buildContextPage(page, size - 1, base, empty) == QC::Status::InvalidParam);
    assert(buildContextPage(page, size, base + 1, empty) == QC::Status::InvalidParam);
    assert(buildContextPage(page, size, 0, empty) == QC::Status::InvalidParam);
    assert(buildContextPage(page, size, 0x0000800000000000ull, empty) == QC::Status::InvalidParam);
    assert(buildContextPage(nullptr, size, base, empty) == QC::Status::InvalidParam);
    ContextInput invalid{1, nullptr, 0, nullptr, "/"};
    assert(buildContextPage(page, size, base, invalid) == QC::Status::InvalidParam);
    const char* nullArg[] = {nullptr};
    invalid.argv = nullArg;
    assert(buildContextPage(page, size, base, invalid) == QC::Status::InvalidParam);
    invalid = {0, nullptr, 0, nullptr, nullptr};
    assert(buildContextPage(page, size, base, invalid) == QC::Status::InvalidParam);
    invalid = {~QC::usize{0}, argv, 0, nullptr, "/"};
    assert(buildContextPage(page, size, base, invalid) == QC::Status::OutOfMemory);
    unchanged();
    assert(storage[0] == 0xa5 && storage[size + 1] == 0xa5);

    constexpr QC::VirtAddr returnAddress = 0x405000;
    constexpr QC::VirtAddr top = base + size - 16;
    QC::VirtAddr initialStack = 0;
    std::memset(storage, 0xa5, sizeof(storage));
    assert(buildInitialStackPage(page, size, base, top, returnAddress, initialStack) ==
           QC::Status::Success);
    assert(initialStack == top - sizeof(QC::u64) && initialStack % 16 == 8);
    QC::VirtAddr actualReturn = 0;
    std::memcpy(&actualReturn, page + initialStack - base, sizeof(actualReturn));
    assert(actualReturn == returnAddress);
    for (QC::usize i = 0; i < size; ++i)
    {
        if (i < initialStack - base || i >= initialStack - base + sizeof(actualReturn))
            assert(page[i] == 0);
    }
    assert(storage[0] == 0xa5 && storage[size + 1] == 0xa5);
    assert(buildInitialStackPage(page, size, base, base + 144, returnAddress, initialStack) ==
           QC::Status::Success);
    assert(initialStack == base + 136);
    assert(buildInitialStackPage(page, size, base, base + size, returnAddress, initialStack) ==
           QC::Status::Success);
    constexpr QC::VirtAddr lastPage = 0x00007FFFFFFFF000ull;
    constexpr QC::VirtAddr userLimit = 0x0000800000000000ull;
    assert(buildInitialStackPage(page, size, lastPage, userLimit - 16, returnAddress, initialStack) ==
           QC::Status::Success);
    assert(initialStack == userLimit - 24);

    std::memcpy(before, page, size);
    initialStack = 0x1234;
    auto stackUnchanged = [&] {
        unchanged();
        assert(initialStack == 0x1234);
    };
    assert(buildInitialStackPage(nullptr, size, base, top, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size - 1, base, top, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base + 1, top, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, 0, top, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, userLimit, userLimit, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base, base + 128, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base, top + 1, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base, base + size + 16, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, lastPage, userLimit, returnAddress, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base, top, 0, initialStack) ==
           QC::Status::InvalidParam);
    assert(buildInitialStackPage(page, size, base, top, userLimit, initialStack) ==
           QC::Status::InvalidParam);
    stackUnchanged();
    assert(storage[0] == 0xa5 && storage[size + 1] == 0xa5);
}
