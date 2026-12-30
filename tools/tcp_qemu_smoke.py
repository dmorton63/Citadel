#!/usr/bin/env python3
"""End-to-end inbound TCP smoke against `tcplisten` in the guest.

The scripted peer from the DNS smoke plays two clients on raw Ethernet frames,
so every segment the guest sends can be checked. No root or internet needed.
"""

from __future__ import annotations

import queue
import struct
import time
from pathlib import Path

from dns_qemu_smoke import GUEST_IP, PEER_MAC, SERVER_IP, Peer, checksum, run_smoke
from network_qemu_smoke import type_slow, wait_for_text


PORT = 7000
FIN, SYN, RST, PSH, ACK = 0x01, 0x02, 0x04, 0x08, 0x10


def tcp_checksum(source_ip: bytes, dest_ip: bytes, segment: bytes) -> int:
    pseudo = source_ip + dest_ip + struct.pack(">BBH", 0, 6, len(segment))
    return checksum(pseudo + segment + bytes(len(segment) % 2))


class TcpPeer(Peer):
    def __init__(self) -> None:
        super().__init__()
        self.guest_mac = b""
        self.inbox: dict[int, queue.Queue] = {}

    def handle(self, frame: bytes) -> None:
        self.guest_mac = frame[6:12]
        if frame[12:14] != b"\x08\x00" or frame[23] != 6:
            super().handle(frame)
            return

        start = 14 + (frame[14] & 0x0F) * 4
        segment = frame[start:14 + struct.unpack(">H", frame[16:18])[0]]
        if tcp_checksum(frame[26:30], frame[30:34], segment) != 0:
            raise ValueError("guest sent a bad TCP checksum")
        source_port, dest_port, seq, ack = struct.unpack(">HHII", segment[:12])
        if source_port == PORT:
            self.port_queue(dest_port).put(
                (segment[13], seq, ack, segment[(segment[12] >> 4) * 4:]))

    def port_queue(self, port: int) -> queue.Queue:
        return self.inbox.setdefault(port, queue.Queue())


class Client:
    def __init__(self, peer: TcpPeer, port: int) -> None:
        self.peer = peer
        self.port = port
        self.seq = port * 1000
        self.ack = 0

    def send(self, flags: int, data: bytes = b"", corrupt: bool = False) -> None:
        header = struct.pack(">HHIIBBHHH", self.port, PORT, self.seq, self.ack,
                             5 << 4, flags, 8192, 0, 0)
        value = tcp_checksum(SERVER_IP, GUEST_IP, header + data) ^ corrupt
        segment = header[:16] + struct.pack(">H", value) + header[18:] + data
        ip = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(segment), 0, 0, 64, 6, 0,
                         SERVER_IP, GUEST_IP)
        ip = ip[:10] + struct.pack(">H", checksum(ip)) + ip[12:]
        self.peer.send(self.peer.guest_mac + PEER_MAC + b"\x08\x00" + ip + segment)
        self.seq += len(data) + bool(flags & (SYN | FIN))

    def expect(self, flags: int, data: bytes = b"", timeout: float = 5) -> int:
        """Wait for the next segment that is not a bare ACK; return its sequence."""
        deadline = time.monotonic() + timeout
        while True:
            try:
                got, seq, ack, payload = self.peer.port_queue(self.port).get(
                    timeout=max(0, deadline - time.monotonic()))
            except queue.Empty:
                raise RuntimeError(f"port {self.port}: no segment with flags {flags:#x}")
            if got == ACK and not payload and flags != ACK:
                continue
            if (got, payload) != (flags, data) or ack != self.seq:
                raise RuntimeError(f"port {self.port}: got flags {got:#x} ack {ack} "
                                   f"{payload!r}, expected {flags:#x} ack {self.seq} {data!r}")
            return seq

    def silent(self, seconds: float = 1.5) -> None:
        self.send(SYN)
        try:
            reply = self.peer.port_queue(self.port).get(timeout=seconds)
        except queue.Empty:
            return
        raise RuntimeError(f"port {self.port}: closed port answered with flags {reply[0]:#x}")

    def connect(self) -> None:
        self.send(SYN)
        iss = self.expect(SYN | ACK)
        self.seq -= 1
        self.send(SYN)  # a repeated SYN must not open a second connection
        if self.expect(SYN | ACK) != iss:
            raise RuntimeError(f"port {self.port}: repeated SYN changed the sequence")
        self.ack = iss + 1
        self.send(ACK)

    def corrupt_and_forged(self) -> None:
        """Neither a corrupted segment nor a blind reset may affect the connection."""
        start = self.seq
        self.send(PSH | ACK, b"junk", corrupt=True)
        self.seq = start + 100000
        self.send(RST)
        self.seq = start + 1
        self.send(RST)  # in the window, so the guest asks for an exact one
        self.seq = start
        self.expect(ACK)
        try:
            extra = self.peer.port_queue(self.port).get(timeout=1)
        except queue.Empty:
            return
        raise RuntimeError(f"port {self.port}: unexpected reply with flags {extra[0]:#x}")

    def exchange(self, data: bytes) -> None:
        """Send `data`, check the echo, then complete the close the guest starts."""
        self.send(PSH | ACK, data)
        seq = self.expect(PSH | ACK, data)
        self.ack = seq + len(data)
        if self.expect(FIN | ACK) != self.ack:
            raise RuntimeError(f"port {self.port}: FIN out of sequence")
        self.ack += 1
        self.send(ACK)
        self.send(FIN | ACK)
        self.expect(ACK)


def main() -> int:
    peer = TcpPeer()

    def body(client, serial_path: Path, timeout: float) -> int:
        def read(offset: int = 0) -> str:
            return serial_path.read_text(encoding="utf-8", errors="replace")[offset:]

        def command(line: str, marker: str) -> int:
            time.sleep(1)
            offset = len(read())
            type_slow(client, line)
            wait_for_text(serial_path, (marker,), timeout, offset)
            return offset

        offset = command(f"tcplisten {PORT} 20000 2", "tcplisten: listening")
        first, second = Client(peer, 40001), Client(peer, 40002)
        first.connect()
        second.connect()
        print("PASS: one listener completes two handshakes")
        first.corrupt_and_forged()
        print("PASS: corrupted data and forged resets are refused")
        second.exchange(b"second")
        first.exchange(b"first")
        print("PASS: each connection echoes its own data and closes")
        wait_for_text(serial_path, ("tcplisten: done", "tcplisten: timeout"), timeout, offset)
        time.sleep(1)
        output = read(offset)
        for line in ("tcplisten: received second", "tcplisten: received first",
                     "tcplisten: done"):
            if line not in output:
                raise RuntimeError(f"guest did not print {line!r}")

        Client(peer, 40003).silent()
        print("PASS: port is closed after the listener")

        offset = command(f"tcplisten {PORT} 2000", "tcplisten: listening")
        wait_for_text(serial_path, ("tcplisten: timeout",), timeout, offset)
        print("PASS: listener times out without clients")

        time.sleep(11)  # TIME_WAIT connections are freed after 10 seconds
        offset = command("tcpstate", "tcpstate: count=")
        time.sleep(0.5)
        count = read(offset).split("tcpstate: count=", 1)[1].split()[0]
        if count != "0":
            raise RuntimeError(f"{count} connections left over")
        print("PASS: no connections left over")
        return 0

    return run_smoke(peer, "tcp", __doc__, body)


if __name__ == "__main__":
    raise SystemExit(main())
