#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cstring>

#include "QKRuntimeRegistries.h"

int main()
{
    auto &regs = QK::Runtime::Registries::instance();
    regs.reset();

    QC::u8 token[16] = {};
    token[0] = 0xA5;

    assert(regs.registerPortRequest(
        QK::Runtime::PortProtocol::TCP,
        8080,
        42,
        token,
        100,
        1000));
    assert(regs.portCount() == 1);

    const QK::Runtime::PortRecord *record =
        regs.findPort(QK::Runtime::PortProtocol::TCP, 8080);
    assert(record);
    assert(record->ownerPid == 42);
    assert(record->state == QK::Runtime::PortState::Open);
    assert(record->expiresAtMs == 1000);
    assert(record->capabilityToken[0] == 0xA5);

    assert(!regs.registerPortRequest(
        QK::Runtime::PortProtocol::TCP,
        8080,
        43,
        token,
        101,
        1001));
    assert(!regs.isValidPortStateTransition(
        QK::Runtime::PortState::Closed,
        QK::Runtime::PortState::Open));
    assert(regs.isValidPortStateTransition(
        QK::Runtime::PortState::Open,
        QK::Runtime::PortState::Closing));
    assert(regs.transitionPortState(
        QK::Runtime::PortProtocol::TCP,
        8080,
        QK::Runtime::PortState::Closing));
    assert(regs.transitionPortState(
        QK::Runtime::PortProtocol::TCP,
        8080,
        QK::Runtime::PortState::Closed));
    assert(regs.unregisterPort(
        QK::Runtime::PortProtocol::TCP,
        8080));
    assert(regs.portCount() == 0);
    return 0;
}
