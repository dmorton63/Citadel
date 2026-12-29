#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <iostream>

#include "QKAppIpc.h"

int main()
{
    auto& ipc = QK::App::IpcManager::instance();
    QC::u64 rx = 0;
    QC::u64 tx = 0;
    assert(ipc.create(7, 0, rx, tx) == QC::Status::Success);
    assert(rx != 0 && tx != 0 && rx != tx);

    QK::App::IpcChannelView view{};
    assert(ipc.copyView(rx, view));
    assert(view.ownerPid == 7 && view.peerPid == 0);

    QC::u8 data[5000]{};
    QC::usize sent = 0;
    assert(ipc.send(tx, data, sizeof(data), sent) == QC::Status::Busy);
    assert(sent == 4096);

    QC::u8 output[4096]{};
    QC::usize received = 0;
    assert(ipc.recv(rx, output, sizeof(output), received) == QC::Status::Success);
    assert(received == 4096);

    QC::usize remaining = 0;
    const QC::Status emptyStatus = ipc.recv(rx, output, sizeof(output), remaining);
    assert((emptyStatus == QC::Status::Success || emptyStatus == QC::Status::Busy));
    assert(remaining == 0);

    const QC::u8 byte = 0xAA;
    sent = 0;
    assert(ipc.send(tx, &byte, 1, sent) == QC::Status::Success);
    received = 0;
    assert(ipc.recv(rx, output, 1, received) == QC::Status::Success);
    assert(received == 1 && output[0] == 0xAA);

    assert(ipc.close(rx) == QC::Status::Success);
    assert(ipc.send(tx, &byte, 1, sent) == QC::Status::InvalidParam);
    assert(ipc.close(tx) == QC::Status::Success);
    assert(ipc.copyView(rx, view) == false);
    assert(ipc.close(rx) == QC::Status::NotFound);

    QC::u64 ownerRx = 0;
    QC::u64 ownerTx = 0;
    assert(ipc.create(99, 7, ownerRx, ownerTx) == QC::Status::Success);
    assert(ipc.closeForOwner(99) == 1);
    assert(ipc.copyView(ownerRx, view) == false);

    assert(ipc.create(0, 0, rx, tx) == QC::Status::InvalidParam);
    assert(rx == 0 && tx == 0);

    std::cout << "Application IPC channel tests passed\n";
    return 0;
}
