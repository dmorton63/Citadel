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
        if self.path not in ("/payload.txt", "/short", "/chunk", "/bad", "/cut", "/stall", "/empty"):
            self.send_error(404)
            return
        self.send_response(200)
        if self.path in ("/chunk", "/bad", "/cut"):
            self.send_header("Transfer-Encoding", "chunked")
        else:
            length = 0 if self.path == "/empty" else len(BODY) + (10 if self.path == "/short" else 0)
            self.send_header("Content-Length", str(length))
        self.send_header("Connection", "close")
        self.end_headers()
        if self.path == "/chunk":
            self.wfile.write(b"5\r\nhello\r\n6\r\n world\r\n0\r\nX-Test: yes\r\n\r\n")
        elif self.path == "/bad":
            self.wfile.write(b"z\r\ninvalid\r\n0\r\n\r\n")
        elif self.path == "/cut":
            self.wfile.write(b"5\r\nhello\r\n0\r\n")
        elif self.path == "/stall":
            self.wfile.write(BODY[:20])
            self.wfile.flush()
            time.sleep(8)
        elif self.path != "/empty":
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
            cases = (
                ("/empty", "", "empty.txt", "httpget: empty output may not appear", None),
                ("/payload.txt", "", "get1.txt", "httpget: saved ", BODY),
                ("/payload.txt", " keep", "get2.txt", "httpget: saved ", BODY),
                ("/short", "", "short.txt", "httpget: incomplete response", None),
                ("/chunk", "", "chunk.txt", "httpget: saved ", b"hello world"),
                ("/bad", "", "bad.txt", "httpget: invalid chunk size", None),
                ("/cut", "", "cut.txt", "httpget: incomplete response", None),
                ("/stall", "", "stall.txt", "httpget: incomplete response", None),
                ("/payload.txt", "", "missing/file.txt", "httpget: cannot open save path", None),
            )
            for path, suffix, name, expected, body in cases:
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
                    type_http_command(client, f"httpget 10.0.2.100 {path} 5000{suffix} save /shared/{name}")
                    wait_for_text(serial, (expected,), 30, offset)
                    wait_for_text(serial, ("CITADEL>",), 30, offset)
                    output = serial.read_text(encoding="utf-8", errors="replace")[offset:]
                    if body is None and "httpget: saved " in output:
                        raise RuntimeError(f"{name}: incomplete download reported as saved")
                    print(f"PASS: {path}{suffix}")

                    if name == "get1.txt":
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
                if body is not None:
                    matches = [entry for entry in shared.iterdir() if entry.name.lower() == name]
                    if len(matches) != 1:
                        raise RuntimeError(f"{name}: missing; shared contains {[entry.name for entry in shared.iterdir()]}")
                    if matches[0].read_bytes() != body:
                        raise RuntimeError(f"{name}: saved bytes differ ({len(matches[0].read_bytes())} bytes)")
            print("PASS: saved files match their HTTP bodies")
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
