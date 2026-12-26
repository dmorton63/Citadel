#!/usr/bin/env python3
"""Verify that reformatting an existing system volume requires explicit force."""

import socket
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import installer_qemu_smoke as installer
import smp_qemu_smoke as smoke


class ExistingSystemVolumeTest(unittest.TestCase):
    def run_format(self, root, disk, shared, force):
        serial = root / ("force.log" if force else "preserve.log")
        qmp = root / "qmp.sock"
        command = smoke.qemu_arguments(
            smoke.qemu_binary("qemu-system-x86_64"),
            installer.DEFAULT_ISO,
            2,
            qmp,
            serial,
            False,
            system_volume=True,
        )
        system_arg = f"file={smoke.SYSTEM_DISK},if=ide,index=0,media=disk,format=qcow2"
        shared_arg = f"file=fat:rw:{smoke.SHARED_DIR},format=raw,if=ide,index=1"
        command[command.index(system_arg)] = f"file={disk},if=ide,index=0,media=disk,format=qcow2"
        command[command.index(shared_arg)] = f"file=fat:rw:{shared},format=raw,if=ide,index=1"

        process = subprocess.Popen(command)
        client = None
        try:
            client = smoke.connect_qmp(qmp, process, timeout=30)
            smoke.select_startup_entry(client, "diagnostic")
            installer.wait_for_log(serial, ("Entering console-only startup path",), 45)
            time.sleep(5)
            installer.type_slow(client, "sysdisks")
            installer.wait_for_log(serial, ("binding=QFS_SYSTEM",), 30)
            installer.type_slow(client, "admin enable")
            time.sleep(2)
            installer.type_slow(client, "admin enable")
            time.sleep(2)
            installer.type_slow(client, "sysformat disk0 confirm" + (" force" if force else ""))
            installer.wait_for_log(serial, ("installer: stage=complete status=",), 240)
            return serial.read_text(encoding="utf-8", errors="replace")
        finally:
            if client is not None:
                try:
                    client.execute("quit")
                except (OSError, RuntimeError, socket.timeout):
                    pass
                finally:
                    client.reader.close()
                    client.sock.close()
            if process.poll() is None:
                try:
                    process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    process.terminate()
                    try:
                        process.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()

    def test_existing_volume_requires_force(self):
        with tempfile.TemporaryDirectory(prefix="citadel-installer-existing-") as temp_dir:
            root = Path(temp_dir)
            shared = root / "shared"
            shared.mkdir()
            raw = root / "initial.raw"
            disk = root / "system.qcow2"
            sentinel = root / "KEEP.TXT"
            sentinel.write_text("preserve this data\n", encoding="ascii")
            with raw.open("wb") as image:
                image.truncate(256 * 1024 * 1024)
            subprocess.run(["mkfs.fat", "-F", "32", "-s", "1", str(raw)],
                           check=True, stdout=subprocess.DEVNULL)
            subprocess.run(["mcopy", "-i", str(raw), str(sentinel), "::KEEP.TXT"], check=True)
            subprocess.run(["qemu-img", "convert", "-f", "raw", "-O", "qcow2", str(raw), str(disk)],
                           check=True)

            log = self.run_format(root, disk, shared, False)
            self.assertTrue("sysformat: existing filesystem detected; preflight verifying payload" in log,
                            "existing filesystem was not verified")
            self.assertTrue("installer: stage=complete status=failure failed_stage=verify_payload" in log,
                            "incomplete payload did not produce the expected failure")
            self.assertTrue("sysformat: existing filesystem not reformatted; force will erase disk data" in log,
                            "destructive force warning was not reported")
            self.assertFalse("installer: stage=format status=retry mode=force" in log,
                             "existing filesystem was force-formatted without authorization")
            preserved = root / "preserved.raw"
            subprocess.run(["qemu-img", "convert", "-f", "qcow2", "-O", "raw", str(disk), str(preserved)],
                           check=True)
            result = subprocess.run(["mtype", "-i", str(preserved), "::KEEP.TXT"],
                                    check=True, capture_output=True, text=True)
            self.assertEqual(result.stdout, "preserve this data\n")

            log = self.run_format(root, disk, shared, True)
            self.assertTrue("sysformat: formatting disk0 as FAT32 (forced)" in log,
                            "explicit forced format did not start")
            self.assertTrue("installer: stage=complete status=success" in log,
                            "explicit forced format did not complete successfully")
            formatted = root / "formatted.raw"
            subprocess.run(["qemu-img", "convert", "-f", "qcow2", "-O", "raw", str(disk), str(formatted)],
                           check=True)
            with formatted.open("rb") as image:
                image.seek(454)
                partition_offset = int.from_bytes(image.read(4), "little") * 512
            volume = f"{formatted}@@{partition_offset}"
            subprocess.run(["mdir", "-i", volume, "::"], check=True, capture_output=True)
            result = subprocess.run(["mtype", "-i", volume, "::KEEP.TXT"], capture_output=True)
            self.assertNotEqual(result.returncode, 0, "explicit force did not replace the existing filesystem")

            log = self.run_format(root, disk, shared, False)
            self.assertTrue("sysformat: existing filesystem detected; preflight verifying payload" in log,
                            "existing installation was not verified")
            self.assertTrue("installer: stage=complete status=success" in log,
                            "complete existing installation was not accepted")
            self.assertFalse("installer: stage=format status=success" in log,
                             "complete existing installation was reformatted")


if __name__ == "__main__":
    unittest.main()
