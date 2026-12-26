#!/usr/bin/env python3
"""Verify the opt-in Ring 3 and CAP entry diagnostics and subsequent SMP startup."""

import argparse
import selectors
import subprocess
import sys
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", type=Path, default=Path("build/citadel-limine.iso"))
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    command = [
        args.qemu, "-cdrom", str(args.iso), "-machine", "q35", "-cpu", "max",
        "-m", "3G", "-smp", "4", "-display", "none", "-monitor", "none",
        "-no-reboot", "-serial", "stdio",
    ]
    output = bytearray()
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
    selector = selectors.DefaultSelector()
    selector.register(process.stdout, selectors.EVENT_READ)
    deadline = time.monotonic() + args.timeout
    try:
        while True:
            if (b"Ring3 smoke: FAIL" in output or b"CAP image and entry smoke: FAIL" in output or
                    b"IDT sealed smoke: FAIL" in output or
                    b"[FATAL]" in output or
                    b"Refusal Mode:" in output):
                raise RuntimeError("guest reported a diagnostic failure")
            if (output.count(b"Ring3 smoke: PASS") == 2 and
                    output.count(b"CAP image and entry smoke: PASS") == 2 and
                    output.count(b"CAP guard fault smoke: PASS") == 2 and
                    output.count(b"IDT sealed smoke: PASS") == 1 and
                    b"SMP: AP online = 3/3" in output and
                    b"Initializing kernel timer" in output):
                print("PASS: Ring 3, CAP entry, guard fault, and sealed IDT diagnostics; all APs started")
                return 0
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not selector.select(remaining):
                raise RuntimeError("timed out waiting for Ring 3 and SMP completion")
            chunk = process.stdout.read1(65536)
            if not chunk:
                raise RuntimeError("QEMU exited before diagnostic completion")
            output.extend(chunk)
    except RuntimeError as error:
        print(f"FAIL: {error}", file=sys.stderr)
        print(output.decode(errors="replace")[-12000:], file=sys.stderr)
        return 1
    finally:
        selector.close()
        if process.poll() is None:
            process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
        process.stdout.close()


if __name__ == "__main__":
    sys.exit(main())
