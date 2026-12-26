#!/usr/bin/env python3
from __future__ import annotations

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PACKER = ROOT / "tools" / "cap_pack.py"
VALIDATOR = Path(os.environ.get("CITADEL_CAP_VALIDATOR", ROOT / "build" / "test_cap_loader"))
MAPPER = Path(os.environ.get("CITADEL_CAP_MAPPER", ROOT / "build" / "test_cap_image"))
HEADER = struct.Struct("<4sHHIIIQQQQQII32s28s")
ELF_PROGRAM_HEADER = struct.Struct("<IIQQQQQQ")
MANIFEST = {
    "appId": "test.hello",
    "version": "1.0.0",
    "entry": "_citadel_app_entry",
    "minPlatformVersion": "0.1",
    "permissions": [],
}


def valid_elf() -> bytes:
    image = bytearray(121)
    ident = b"\x7fELF\x02\x01\x01" + bytes(9)
    struct.pack_into(
        "<16sHHIQQQIHHHHHH",
        image,
        0,
        ident,
        3,
        62,
        1,
        120,
        64,
        0,
        0,
        64,
        56,
        1,
        64,
        0,
        0,
    )
    ELF_PROGRAM_HEADER.pack_into(image, 64, 1, 5, 0, 0, 0, len(image), len(image), 4096)
    image[-1] = 0xC3
    return bytes(image)


class CapPackTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.directory = Path(self.temp.name)
        self.elf = self.directory / "app.elf"
        self.manifest = self.directory / "app.manifest.json"
        self.output = self.directory / "app.cap"
        self.elf.write_bytes(valid_elf())
        self.write_manifest(MANIFEST)

    def tearDown(self) -> None:
        self.temp.cleanup()

    def write_manifest(self, value: object) -> None:
        self.manifest.write_text(json.dumps(value), encoding="utf-8")

    def run_packer(self) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(PACKER),
                "--elf", str(self.elf),
                "--manifest", str(self.manifest),
                "--output", str(self.output),
            ],
            check=False,
            capture_output=True,
            text=True,
        )

    def test_writes_container_manifest_elf_and_digest(self) -> None:
        result = self.run_packer()
        self.assertEqual(result.returncode, 0, result.stderr)
        image = self.output.read_bytes()
        fields = HEADER.unpack_from(image)
        self.assertEqual(fields[:13], (
            b"CAP0", 2, 1, 128, 0, 1, 128, len(self.manifest.read_bytes()),
            fields[8], len(valid_elf()), 0, 0, 0,
        ))
        self.assertEqual(fields[8], (128 + len(self.manifest.read_bytes()) + 15) & ~15)
        self.assertEqual(image[fields[6]:fields[6] + fields[7]], self.manifest.read_bytes())
        self.assertEqual(image[fields[8]:], valid_elf())
        self.assertEqual(fields[14], bytes(28))
        expected = hashlib.sha256(
            image[:68]
            + hashlib.sha256(self.manifest.read_bytes()).digest()
            + hashlib.sha256(valid_elf()).digest()
        ).digest()
        self.assertEqual(fields[13], expected)

    def test_generated_package_passes_kernel_validator(self) -> None:
        if not VALIDATOR.is_file():
            self.skipTest(f"CAP validator executable not found: {VALIDATOR}")
        result = self.run_packer()
        self.assertEqual(result.returncode, 0, result.stderr)
        validation = subprocess.run(
            [str(VALIDATOR), "--validate", str(self.output)],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(validation.returncode, 0, validation.stderr)

    def test_compiler_elf_maps_from_generated_package(self) -> None:
        compiler = shutil.which("cc")
        if not MAPPER.is_file() or not compiler:
            self.skipTest("CAP mapper or C compiler not found")
        compiled = subprocess.run(
            [compiler, "-fPIC", "-nostdlib", "-shared", "-Wl,-e,_citadel_app_entry",
             "-Wl,-z,max-page-size=4096", "-x", "c", "-", "-o", str(self.elf)],
            input="int _citadel_app_entry(void *ctx) { (void)ctx; return 0; }\n",
            check=False, capture_output=True, text=True,
        )
        self.assertEqual(compiled.returncode, 0, compiled.stderr)
        result = self.run_packer()
        self.assertEqual(result.returncode, 0, result.stderr)
        mapped = subprocess.run(
            [str(MAPPER), "--map", str(self.output)],
            check=False, capture_output=True, text=True,
        )
        self.assertEqual(mapped.returncode, 0, mapped.stderr)

    def test_rejects_invalid_manifest_without_replacing_output(self) -> None:
        self.output.write_bytes(b"keep")
        self.write_manifest({**MANIFEST, "permissions": "fs.read"})
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("permissions", result.stderr)
        self.assertEqual(self.output.read_bytes(), b"keep")

    def test_rejects_duplicate_manifest_properties(self) -> None:
        self.manifest.write_text(
            '{"appId":"first","appId":"second","version":"1","entry":"_citadel_app_entry",'
            '"minPlatformVersion":"0.1","permissions":[]}',
            encoding="utf-8",
        )
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("duplicate property", result.stderr)

    def test_rejects_null_signing_metadata(self) -> None:
        self.write_manifest({**MANIFEST, "signing": None})
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("signing", result.stderr)

    def test_rejects_non_pie_elf(self) -> None:
        elf = bytearray(valid_elf())
        struct.pack_into("<H", elf, 16, 2)
        self.elf.write_bytes(elf)
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("ET_DYN", result.stderr)
        self.assertFalse(self.output.exists())

    def test_rejects_writable_executable_segment(self) -> None:
        elf = bytearray(valid_elf())
        struct.pack_into("<I", elf, 68, 7)
        self.elf.write_bytes(elf)
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("writable-executable", result.stderr)

    def test_rejects_interpreter_dependent_elf(self) -> None:
        elf = bytearray(valid_elf())
        struct.pack_into("<I", elf, 64, 3)
        self.elf.write_bytes(elf)
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("PT_INTERP", result.stderr)

    def test_rejects_output_equal_to_input(self) -> None:
        result = subprocess.run(
            [
                sys.executable,
                str(PACKER),
                "--elf", str(self.elf),
                "--manifest", str(self.manifest),
                "--output", str(self.elf),
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.elf.read_bytes(), valid_elf())


if __name__ == "__main__":
    unittest.main()
