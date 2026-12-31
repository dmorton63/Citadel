#!/usr/bin/env python3
"""Verify the opt-in Ring 3 and CAP entry diagnostics and subsequent SMP startup."""

import argparse
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import smp_qemu_smoke as smoke


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", type=Path, default=Path("build/citadel-limine.iso"))
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    serial_path = Path("build/ring3-qemu.serial.log")
    serial_path.unlink(missing_ok=True)
    process = None
    client = None
    with tempfile.TemporaryDirectory(prefix="citadel-ring3-qmp-") as temp_dir:
        qmp_path = Path(temp_dir) / "qmp.sock"
        command = smoke.qemu_arguments(
            smoke.qemu_binary(args.qemu),
            args.iso.resolve(),
            4,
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
        process = subprocess.Popen(command)
        client = smoke.connect_qmp(qmp_path, process, timeout=30)
        smoke.select_startup_entry(client, "diagnostic")
        deadline = time.monotonic() + args.timeout
        output = bytearray()
        try:
            while True:
                if serial_path.is_file():
                    output = bytearray(serial_path.read_bytes())
                if (b"Ring3 smoke: FAIL" in output or b"CAP image and entry smoke: FAIL" in output or
                        b"IDT sealed smoke: FAIL" in output or b"[FATAL]" in output or
                        b"Refusal Mode:" in output):
                    raise RuntimeError("guest reported a diagnostic failure")
                if (output.count(b"Ring3 smoke: PASS") == 2 and
                        output.count(b"CAP image and entry smoke: PASS") == 2 and
                        output.count(b"CAP guard fault smoke: PASS") == 2 and
                        output.count(b"IDT sealed smoke: PASS") == 1 and
                        b"SMP: AP online = 3/3" in output):
                    print("PASS: Ring 3, NetRecv dispatch, CAP entry, guard fault, and sealed IDT; all APs started")
                    return 0
                if time.monotonic() >= deadline:
                    raise RuntimeError("timed out waiting for Ring 3 and SMP completion")
                time.sleep(0.1)
        except RuntimeError as error:
            print(f"FAIL: {error}", file=sys.stderr)
            print(output.decode(errors="replace")[-12000:], file=sys.stderr)
            return 1
        finally:
            if client is not None:
                try:
                    client.execute("quit")
                except Exception:
                    pass
            if process is not None and process.poll() is None:
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.terminate()
                    process.wait(timeout=5)


if __name__ == "__main__":
    sys.exit(main())
