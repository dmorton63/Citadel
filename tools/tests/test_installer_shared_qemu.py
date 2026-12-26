#!/usr/bin/env python3
"""Verify that the installer refuses to format a QEMU shared volume."""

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


class SharedVolumeFormatTest(unittest.TestCase):
    def test_shared_volume_is_never_formatted(self):
        with tempfile.TemporaryDirectory(prefix="citadel-installer-shared-") as temp_dir:
            root = Path(temp_dir)
            shared = root / "shared"
            shared.mkdir()
            sentinel = shared / "KEEP.TXT"
            sentinel.write_text("shared data\n", encoding="ascii")
            serial = root / "serial.log"
            qmp = root / "qmp.sock"
            command = smoke.qemu_arguments(
                smoke.qemu_binary("qemu-system-x86_64"),
                installer.DEFAULT_ISO,
                2,
                qmp,
                serial,
                False,
            )
            shared_arg = f"file=fat:rw:{smoke.SHARED_DIR},format=raw,if=ide,index=1"
            command[command.index(shared_arg)] = f"file=fat:rw:{shared},format=raw,if=ide,index=1"

            process = subprocess.Popen(command)
            client = None
            try:
                client = smoke.connect_qmp(qmp, process, timeout=30)
                smoke.select_startup_entry(client, "diagnostic")
                installer.wait_for_log(serial, ("Entering console-only startup path",), 45)
                time.sleep(5)
                installer.type_slow(client, "sysdisks")
                installer.wait_for_log(serial, ("binding=QFS_SHARED",), 30)
                installer.type_slow(client, "admin enable")
                time.sleep(2)
                installer.type_slow(client, "admin enable")
                time.sleep(2)

                marker = "installer: status=failure stage=select operation=shared-volume"
                for command_text in ("sysformat disk0", "sysformat disk0 confirm",
                                     "sysformat disk0 confirm force"):
                    previous = serial.read_text(encoding="utf-8", errors="replace").count(marker)
                    installer.type_slow(client, command_text)
                    installer.wait_for_occurrences(serial, marker, previous + 1, 30)

                self.assertNotIn("installer: stage=format status=begin",
                                 serial.read_text(encoding="utf-8", errors="replace"))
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

            self.assertEqual(sentinel.read_text(encoding="ascii"), "shared data\n")


if __name__ == "__main__":
    unittest.main()
