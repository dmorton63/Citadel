#!/usr/bin/env python3
"""End-to-end DNS smoke against a scripted network peer.

QEMU's NIC is wired to this process as raw Ethernet frames, so ARP, DHCP and
DNS are all answered here: no root, host resolver or internet access needed.
"""

from __future__ import annotations

import argparse
import contextlib
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import smp_qemu_smoke as smoke
from network_qemu_smoke import BUILD_DIR, DEFAULT_ISO, type_slow, wait_for_text


PEER_MAC = bytes.fromhex("020000000002")
GUEST_IP = socket.inet_aton("10.0.2.15")
SERVER_IP = socket.inet_aton("10.0.2.2")
DNS_IP = socket.inet_aton("10.0.2.3")
ROGUE_IP = socket.inet_aton("10.0.2.66")
FORGED = "6.6.6.6"

# name, nslookup timeout, expected result, expected number of queries
CASES = (
    ("ok.test", 3000, "ok.test -> 10.1.2.3", 1),
    ("retry.test", 4000, "retry.test -> 10.1.2.4", 2),
    ("spoof.test", 3000, "spoof.test -> 10.1.2.5", 1),
    ("missing.test", 3000, "name not found", 1),
    ("bad.test", 2000, "timeout", 2),
    ("big.test", 3000, "reply truncated", 1),
    ("silent.test", 5000, "timeout", 3),
)


def checksum(data: bytes) -> int:
    total = sum(struct.unpack(f">{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


def udp_frame(guest_mac, source_ip, dest_ip, source_port, dest_port, payload) -> bytes:
    udp = struct.pack(">HHHH", source_port, dest_port, 8 + len(payload), 0) + payload
    header = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(udp), 0, 0, 64, 17, 0,
                         source_ip, dest_ip)
    header = header[:10] + struct.pack(">H", checksum(header)) + header[12:]
    return guest_mac + PEER_MAC + b"\x08\x00" + header + udp


def dhcp_reply(request: bytes) -> bytes:
    options = request[240:]
    kind = 0
    index = 0
    while index + 1 < len(options) and options[index] != 255:
        if options[index] == 0:
            index += 1
            continue
        if options[index] == 53:
            kind = options[index + 2]
        index += 2 + options[index + 1]

    reply = bytearray(request[:236])
    reply[0] = 2
    reply[16:20] = GUEST_IP
    reply += request[236:240]
    for code, value in (
        (53, bytes([2 if kind == 1 else 5])),
        (54, SERVER_IP),
        (1, socket.inet_aton("255.255.255.0")),
        (3, SERVER_IP),
        (6, DNS_IP),
        (51, struct.pack(">I", 3600)),
    ):
        reply += bytes([code, len(value)]) + value
    return bytes(reply) + b"\xff"


def dns_message(query: bytes, address: str | None, flags: int = 0x8180) -> bytes:
    question_end = query.index(0, 12) + 5
    answer = b""
    if address:
        answer = struct.pack(">HHHIH", 0xC00C, 1, 1, 60, 4) + socket.inet_aton(address)
    header = query[:2] + struct.pack(">HHHHH", flags, 1, 1 if address else 0, 0, 0)
    return header + query[12:question_end] + answer


class Peer(threading.Thread):
    def __init__(self) -> None:
        super().__init__(daemon=True)
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        self.qemu_address = None
        self.queries: dict[str, int] = {}
        self.error: Exception | None = None

    def run(self) -> None:
        try:
            while True:
                frame, self.qemu_address = self.socket.recvfrom(65536)
                self.handle(frame)
        except OSError:
            pass  # socket closed
        except Exception as error:  # reported by the main thread
            self.error = error

    def send(self, frame: bytes) -> None:
        self.socket.sendto(frame, self.qemu_address)

    def handle(self, frame: bytes) -> None:
        guest_mac = frame[6:12]
        if frame[12:14] == b"\x08\x06":
            operation = struct.unpack(">H", frame[20:22])[0]
            sender_ip, target_ip = frame[28:32], frame[38:42]
            if operation == 1 and target_ip in (SERVER_IP, DNS_IP):
                self.send(guest_mac + PEER_MAC + b"\x08\x06"
                          + struct.pack(">HHBBH", 1, 0x0800, 6, 4, 2)
                          + PEER_MAC + target_ip + guest_mac + sender_ip)
            return
        if frame[12:14] != b"\x08\x00" or frame[23] != 17:
            return

        start = 14 + (frame[14] & 0x0F) * 4
        source_port, dest_port, length = struct.unpack(">HHH", frame[start:start + 6])
        payload = frame[start + 8:start + length]
        if dest_port == 67:
            self.send(udp_frame(guest_mac, SERVER_IP, b"\xff" * 4, 67, 68,
                                dhcp_reply(payload)))
        elif dest_port == 53 and frame[30:34] == DNS_IP:
            self.answer(guest_mac, source_port, payload)

    def answer(self, guest_mac: bytes, port: int, query: bytes) -> None:
        labels = []
        index = 12
        while query[index]:
            labels.append(query[index + 1:index + 1 + query[index]].decode())
            index += 1 + query[index]
        name = ".".join(labels)
        count = self.queries[name] = self.queries.get(name, 0) + 1

        def reply(payload, source_ip=DNS_IP, source_port=53):
            self.send(udp_frame(guest_mac, source_ip, GUEST_IP, source_port, port, payload))

        if name == "ok.test":
            reply(dns_message(query, "10.1.2.3"))
        elif name == "retry.test" and count == 2:
            reply(dns_message(query, "10.1.2.4"))
        elif name == "spoof.test":
            forged = dns_message(query, FORGED)
            reply(forged, source_ip=ROGUE_IP)
            reply(forged, source_port=5353)
            reply(bytes([forged[0] ^ 0xFF]) + forged[1:])  # wrong transaction ID
            reply(dns_message(query, "10.1.2.5"))
        elif name == "missing.test":
            reply(dns_message(query, None, 0x8183))
        elif name == "bad.test":
            reply(dns_message(query, FORGED)[:-6])  # answer record cut short
        elif name == "big.test":
            reply(dns_message(query, FORGED) + bytes(600))


def free_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


@contextlib.contextmanager
def guest(peer: Peer, iso: Path, serial_path: Path, timeout: float):
    """Boot the terminal with its NIC wired to `peer` and take a DHCP lease."""
    serial_path.unlink(missing_ok=True)
    peer.start()
    with tempfile.TemporaryDirectory(prefix="citadel-peer-qmp-") as temp_dir:
        qmp_path = Path(temp_dir) / "qmp.sock"
        process: subprocess.Popen | None = None
        client: smoke.QmpClient | None = None
        try:
            command = smoke.qemu_arguments(
                smoke.qemu_binary("qemu-system-x86_64"), iso.resolve(), 1,
                qmp_path, serial_path, False, None, False, True, "tpm-crb",
                "bios", None, True,
            )
            command[command.index("user,id=net0")] = (
                f"socket,id=net0,udp=127.0.0.1:{peer.socket.getsockname()[1]},"
                f"localaddr=127.0.0.1:{free_udp_port()}"
            )
            process = subprocess.Popen(command)
            client = smoke.connect_qmp(qmp_path, process, timeout=30)
            smoke.select_startup_entry(client, "terminal")
            wait_for_text(
                serial_path,
                ("Entering console-only startup path", "=== TERMINAL MODE ==="),
                timeout,
            )
            time.sleep(5)

            type_slow(client, "ip dhcp 5000")
            result = wait_for_text(
                serial_path,
                ("ip: dhcp: lease applied", "ip: dhcp: timeout"),
                timeout,
            )
            if result == "ip: dhcp: timeout":
                raise RuntimeError("DHCP lease was not applied")
            yield client
        finally:
            if client is not None:
                try:
                    client.execute("quit")
                except (OSError, RuntimeError, socket.timeout):
                    pass
            if process is not None and process.poll() is None:
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            peer.socket.close()


def run_smoke(peer: Peer, name: str, description: str, body) -> int:
    """Run `body(client, serial_path, timeout)` in a guest; it returns failures."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--iso", type=Path, default=DEFAULT_ISO)
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()

    if not args.iso.is_file():
        print(f"FAIL: ISO not found: {args.iso}", file=sys.stderr)
        return 2
    if not smoke.SHARED_DIR.is_dir():
        print(f"FAIL: shared directory not found: {smoke.SHARED_DIR}", file=sys.stderr)
        return 2

    serial_path = BUILD_DIR / f"{name}-qemu.serial.log"
    try:
        with guest(peer, args.iso, serial_path, args.timeout) as client:
            failures = body(client, serial_path, args.timeout)
            if peer.error:
                raise RuntimeError(f"network peer failed: {peer.error!r}")
        return 1 if failures else 0
    except (OSError, RuntimeError, TimeoutError, ValueError) as error:
        detail = ""
        if serial_path.is_file():
            text = serial_path.read_text(encoding="utf-8", errors="replace")
            detail = "\n" + "\n".join(text.splitlines()[-80:])
        print(f"FAIL: {error} (peer error: {peer.error!r}){detail}", file=sys.stderr)
        return 1


def main() -> int:
    peer = Peer()

    def body(client, serial_path: Path, timeout: float) -> int:
        failures = 0
        for name, timeout_ms, expected, queries in CASES:
            time.sleep(1)
            offset = len(serial_path.read_text(encoding="utf-8", errors="replace"))
            type_slow(client, f"nslookup {name} {timeout_ms}")
            wait_for_text(serial_path, ("nslookup: ",), timeout, offset)
            time.sleep(0.5)
            output = serial_path.read_text(encoding="utf-8", errors="replace")[offset:]
            actual = output.split("nslookup: ", 1)[1].splitlines()[0].strip()
            sent = peer.queries.get(name, 0)
            passed = actual == expected and sent == queries
            failures += not passed
            print(f"{'PASS' if passed else 'FAIL'}: {name}: {actual!r}, {sent} queries"
                  + ("" if passed else f" (expected {expected!r}, {queries})"))
        return failures

    return run_smoke(peer, "dns", __doc__, body)


if __name__ == "__main__":
    raise SystemExit(main())
