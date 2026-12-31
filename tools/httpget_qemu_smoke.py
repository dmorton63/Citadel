#!/usr/bin/env python3
"""Exercise httpget argument parsing and downloads against a local HTTP server."""

import http.server
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import smp_qemu_smoke as smoke
from network_qemu_smoke import BUILD_DIR, DEFAULT_ISO, type_slow, wait_for_text


BODY = b"Citadel HTTP download test\n" * 40


def type_http_command(client, command):
    for character in command:
        if character == "/":
            client.press_qcode("slash")
        else:
            client.press(character)
        time.sleep(0.25)
    client.press_enter()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/payload.txt":
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(BODY)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(BODY)

    def log_message(self, fmt, *args):
        pass


def main():
    if not DEFAULT_ISO.is_file():
        raise RuntimeError(f"ISO not found: {DEFAULT_ISO}")
    serial = BUILD_DIR / "httpget-qemu.serial.log"
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with tempfile.TemporaryDirectory(prefix="citadel-httpget-") as temp:
            root = Path(temp)
            shared = root / "shared"
            shared.mkdir()
            for suffix, name in (("", "get1.txt"), (" keep", "get2.txt")):
                serial.unlink(missing_ok=True)
                qmp = root / "qmp.sock"
                qmp.unlink(missing_ok=True)
                command = smoke.qemu_arguments(
                    smoke.qemu_binary("qemu-system-x86_64"), DEFAULT_ISO.resolve(), 1,
                    qmp, serial, False, None, False, True, "tpm-crb",
                    "bios", None, True,
                )
                command[command.index("user,id=net0")] = (
                    "user,id=net0,guestfwd=tcp:10.0.2.100:80-"
                    f"tcp:127.0.0.1:{server.server_port}"
                )
                drive = f"id=shareddisk,if=none,file=fat:rw:{smoke.SHARED_DIR},format=raw"
                command[command.index(drive)] = f"id=shareddisk,if=none,file=fat:rw:{shared},format=raw"
                process = subprocess.Popen(command)
                client = None
                try:
                    client = smoke.connect_qmp(qmp, process, timeout=30)
                    smoke.select_startup_entry(client, "terminal")
                    wait_for_text(serial, ("Entering console-only startup path", "=== TERMINAL MODE ==="), 90)
                    time.sleep(5)
                    type_slow(client, "ip dhcp 5000")
                    if wait_for_text(serial, ("ip: dhcp: lease applied", "ip: dhcp: timeout"), 30) != "ip: dhcp: lease applied":
                        raise RuntimeError("DHCP failed")
                    time.sleep(1)
                    offset = len(serial.read_text(encoding="utf-8", errors="replace"))
                    type_http_command(client, f"httpget 10.0.2.100 /payload.txt 30000{suffix} save /shared/{name}")
                    result = wait_for_text(serial, ("httpget: saved ", "httpget: usage:", "httpget: timeout", "httpget: cannot open", "httpget: no data"), 60, offset)
                    if result != "httpget: saved ":
                        raise RuntimeError(f"{name}: {result}")
                    print(f"PASS: httpget{suffix} save")

                    if not suffix:
                        time.sleep(1)
                        offset = len(serial.read_text(encoding="utf-8", errors="replace"))
                        type_http_command(client, "httpget 10.0.2.100 /payload.txt 999999999999999 save /shared/bad.txt")
                        wait_for_text(serial, ("httpget: usage:",), 30, offset)
                        print("PASS: oversized timeout rejected")
                finally:
                    if client is not None:
                        client.execute("quit")
                    try:
                        process.wait(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
            for name in ("GET1.TXT", "GET2.TXT"):
                matches = [path for path in shared.iterdir() if path.name.lower() == name.lower()]
                if len(matches) != 1:
                    raise RuntimeError(f"{name}: file missing from shared volume: {[p.name for p in shared.iterdir()]}")
                actual = matches[0].read_bytes()
                if actual != BODY:
                    raise RuntimeError(f"{name}: downloaded bytes differ ({len(actual)})")
            print("PASS: both saved files match the HTTP body")
    finally:
        server.shutdown()
        server.server_close()
        thread.join()
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, TimeoutError, ValueError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
