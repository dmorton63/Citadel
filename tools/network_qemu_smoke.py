#!/usr/bin/env python3
"""Run the live DHCP and ping smoke with an e1000 NIC and a USB-only keyboard."""

from __future__ import annotations

import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import smp_qemu_smoke as smoke


PROJECT_DIR = Path(__file__).resolve().parent.parent
BUILD_DIR = PROJECT_DIR / "build"
DEFAULT_ISO = BUILD_DIR / "citadel-limine.iso"


def wait_for_text(
    serial_path: Path,
    needles: tuple[str, ...],
    timeout: float,
    start_offset: int = 0,
) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if serial_path.is_file():
            text = serial_path.read_text(encoding="utf-8", errors="replace")[start_offset:]
            for needle in needles:
                if needle in text:
                    return needle
        time.sleep(0.1)
    raise TimeoutError(f"timed out waiting for network markers: {needles}")


def type_slow(client: smoke.QmpClient, command: str) -> None:
    for character in command:
        client.press(character)
        time.sleep(0.25)
    client.press_enter()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", type=Path, default=DEFAULT_ISO)
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()

    if not args.iso.is_file():
        print(f"FAIL: ISO not found: {args.iso}", file=sys.stderr)
        return 2
    if not smoke.SHARED_DIR.is_dir():
        print(f"FAIL: shared directory not found: {smoke.SHARED_DIR}", file=sys.stderr)
        return 2

    serial_path = BUILD_DIR / "network-qemu.serial.log"
    serial_path.unlink(missing_ok=True)

    with tempfile.TemporaryDirectory(prefix="citadel-network-qmp-") as temp_dir:
        qmp_path = Path(temp_dir) / "qmp.sock"
        process: subprocess.Popen | None = None
        client: smoke.QmpClient | None = None
        try:
            command = smoke.qemu_arguments(
                smoke.qemu_binary("qemu-system-x86_64"),
                args.iso.resolve(),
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
            command.extend(
                [
                    "-object",
                    f"filter-dump,id=networkdump,netdev=net0,file={BUILD_DIR / 'network.pcap'}",
                ]
            )
            process = subprocess.Popen(command)
            client = smoke.connect_qmp(qmp_path, process, timeout=30)
            smoke.select_startup_entry(client, "terminal")
            wait_for_text(
                serial_path,
                ("Entering console-only startup path", "=== TERMINAL MODE ==="),
                args.timeout,
            )
            time.sleep(5)

            type_slow(client, "ip dhcp 5000")
            wait_for_text(
                serial_path,
                ("ip: dhcp: lease applied", "ip: dhcp: timeout"),
                args.timeout,
            )
            serial_text = serial_path.read_text(encoding="utf-8", errors="replace")
            if "ip: dhcp: lease applied" not in serial_text:
                raise RuntimeError("DHCP lease was not applied")

            print("PASS: DHCP lease")

            # A second command also proves the USB keyboard survived a command
            # that pumps input while it runs.
            offset = len(serial_text)
            time.sleep(1)
            type_slow(client, "ping 10.0.2.2 3000")
            result = wait_for_text(
                serial_path,
                ("ping: reply from 10.0.2.2", "ping: timeout"),
                args.timeout,
                offset,
            )
            if result == "ping: timeout":
                raise RuntimeError("gateway ping timed out")

            print("PASS: gateway ping")
            return 0
        except (OSError, RuntimeError, TimeoutError, ValueError) as error:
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


if __name__ == "__main__":
    raise SystemExit(main())
