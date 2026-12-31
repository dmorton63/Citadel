#!/usr/bin/env python3
"""Verify an authorized CAP app receives a scripted UDP reply through NetRecv."""

from __future__ import annotations

import argparse
import socket
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dns_qemu_smoke as dns
import smp_qemu_smoke as smoke
from network_qemu_smoke import BUILD_DIR, DEFAULT_ISO


class CapNetPeer(dns.Peer):
    def __init__(self) -> None:
        super().__init__()
        self.requests = 0

    def handle(self, frame: bytes) -> None:
        super().handle(frame)
        if len(frame) < 42 or frame[12:14] != b"\x08\x00" or frame[23] != 17:
            return

        start = 14 + (frame[14] & 0x0F) * 4
        source_port, dest_port, length = struct.unpack(">HHH", frame[start:start + 6])
        if dest_port != 7000 or length < 8 or start + length > len(frame):
            return
        payload = frame[start + 8:start + length]
        if payload != b"Q":
            raise RuntimeError(f"unexpected CAP UDP request: {payload!r}")

        self.requests += 1
        self.send(dns.udp_frame(
            frame[6:12], dns.SERVER_IP, dns.GUEST_IP, 7000, source_port, b"HELLO"
        ))


def build_smoke_iso(source: Path, directory: Path) -> Path:
    """Copy the ISO with citadel.smoke=netrecv added to every boot entry."""
    config = (Path(__file__).resolve().parents[1] / "iso" / "limine.conf").read_text()
    patched = config.replace("cmdline: citadel", "cmdline: citadel citadel.smoke=netrecv")
    config_path = directory / "limine.conf"
    config_path.write_text(patched)
    output = directory / "cap-netrecv.iso"
    command = ["xorriso", "-indev", str(source), "-outdev", str(output),
               "-boot_image", "any", "replay"]
    for target in ("/limine.conf", "/boot/limine/limine.conf"):
        command += ["-map", str(config_path), target]
    subprocess.run(command, check=True, capture_output=True)
    return output


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", type=Path, default=DEFAULT_ISO)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    if not args.iso.is_file():
        print(f"FAIL: ISO not found: {args.iso}", file=sys.stderr)
        return 2

    serial_path = BUILD_DIR / "cap-netrecv-qemu.serial.log"
    serial_path.unlink(missing_ok=True)
    peer = CapNetPeer()
    peer.start()
    process: subprocess.Popen | None = None
    client: smoke.QmpClient | None = None
    try:
        with tempfile.TemporaryDirectory(prefix="citadel-cap-netrecv-qmp-") as temp_dir:
            qmp_path = Path(temp_dir) / "qmp.sock"
            iso_path = build_smoke_iso(args.iso.resolve(), Path(temp_dir))
            command = smoke.qemu_arguments(
                smoke.qemu_binary(args.qemu),
                iso_path,
                1,
                qmp_path,
                serial_path,
                False,
                None,
                False,
                True,
                "tpm-crb",
                "bios",
                None,
                True,
            )
            command[command.index("user,id=net0")] = (
                f"socket,id=net0,udp=127.0.0.1:{peer.socket.getsockname()[1]},"
                f"localaddr=127.0.0.1:{dns.free_udp_port()}"
            )
            process = subprocess.Popen(command)
            client = smoke.connect_qmp(qmp_path, process, timeout=30)
            smoke.select_startup_entry(client, "desktop")

            deadline = time.monotonic() + args.timeout
            output = bytearray()
            while time.monotonic() < deadline:
                if serial_path.is_file():
                    output = bytearray(serial_path.read_bytes())
                if (b"CAP UDP NetRecv smoke: FAIL" in output or b"[FATAL]" in output or
                        peer.error is not None):
                    raise RuntimeError(f"guest or peer reported failure: {peer.error!r}")
                if b"CAP UDP NetRecv smoke: PASS" in output:
                    if peer.requests != 1:
                        raise RuntimeError(
                            f"peer observed {peer.requests} UDP requests; expected exactly one"
                        )
                    print("PASS: CAP NetSocket, UDP send/receive, user copyout, source metadata, and truncation")
                    return 0
                time.sleep(0.1)

            raise TimeoutError("timed out waiting for the CAP UDP NetRecv smoke")
    except (OSError, RuntimeError, TimeoutError, ValueError, subprocess.CalledProcessError) as error:
        detail = ""
        if serial_path.is_file():
            text = serial_path.read_text(encoding="utf-8", errors="replace")
            detail = "\n" + "\n".join(text.splitlines()[-80:])
        print(f"FAIL: {error}{detail}", file=sys.stderr)
        return 1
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
                process.terminate()
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        peer.socket.close()


if __name__ == "__main__":
    raise SystemExit(main())
