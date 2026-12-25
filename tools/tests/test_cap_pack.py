#!/usr/bin/env python3
from __future__ import annotations

import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
PACKER = ROOT / "tools" / "cap_pack.py"
VALIDATOR = Path(os.environ.get("CITADEL_CAP_VALIDATOR", ROOT / "build" / "test_cap_loader"))
HEADER = struct.Struct("<4sHHIIIIQQQQII32s")
SEGMENT = struct.Struct("<IIQQQQQ")


class CapPackTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.directory = Path(self.temp.name)
        self.text = self.directory / "text.bin"
        self.metadata = self.directory / "metadata.bin"
        self.text.write_bytes(b"\x90\x90\xc3")
        self.metadata.write_bytes(b"\x01\x02")
        self.output = self.directory / "app.cap"

    def tearDown(self) -> None:
        self.temp.cleanup()

    def run_packer(self, *extra: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(PACKER),
                "--text", str(self.text),
                "--metadata", str(self.metadata),
                "--output", str(self.output),
                *extra,
            ],
            check=False,
            capture_output=True,
            text=True,
        )

    def test_writes_valid_minimal_header_segments_and_digest(self) -> None:
        result = self.run_packer("--entry-offset", "1")
        self.assertEqual(result.returncode, 0, result.stderr)
        image = self.output.read_bytes()
        fields = HEADER.unpack_from(image)
        self.assertEqual(fields[:8], (b"CAP0", 1, 1, 96, 1, 2, 48, 96))
        self.assertEqual(fields[8], 0x1001)
        self.assertEqual(fields[9], len(image))
        self.assertEqual(fields[10:13], (0, 0, 0))

        text = SEGMENT.unpack_from(image, 96)
        metadata = SEGMENT.unpack_from(image, 144)
        self.assertEqual(text[:2], (1, 5))
        self.assertEqual(metadata[:2], (5, 1))
        self.assertEqual(image[text[2]:text[2] + text[4]], self.text.read_bytes())
        self.assertEqual(image[metadata[2]:metadata[2] + metadata[4]], self.metadata.read_bytes())
        expected = hashlib.sha256(
            image[:64]
            + image[96:192]
            + hashlib.sha256(self.text.read_bytes()).digest()
            + hashlib.sha256(self.metadata.read_bytes()).digest()
        ).digest()
        self.assertEqual(fields[-1], expected)

    def test_includes_optional_sections_and_zero_fill_bss(self) -> None:
        rodata = self.directory / "rodata.bin"
        data = self.directory / "data.bin"
        rodata.write_bytes(b"read-only")
        data.write_bytes(b"initialized")
        result = self.run_packer(
            "--rodata", str(rodata),
            "--data", str(data),
            "--bss-size", "8192",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        image = self.output.read_bytes()
        fields = HEADER.unpack_from(image)
        self.assertEqual(fields[5], 5)
        segments = [
            SEGMENT.unpack_from(image, 96 + index * 48)
            for index in range(fields[5])
        ]
        self.assertEqual([segment[0] for segment in segments], [1, 2, 3, 4, 5])
        bss = segments[3]
        self.assertEqual(bss[2], 0)
        self.assertEqual(bss[4], 0)
        self.assertEqual(bss[5], 8192)

    def test_generated_image_passes_kernel_validator(self) -> None:
        if not VALIDATOR.is_file():
            self.skipTest(f"CAP validator executable not found: {VALIDATOR}")
        result = self.run_packer("--bss-size", "1024")
        self.assertEqual(result.returncode, 0, result.stderr)
        validation = subprocess.run(
            [str(VALIDATOR), "--validate", str(self.output)],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertEqual(validation.returncode, 0, validation.stderr)

    def test_rejects_entry_outside_text_without_overwriting_output(self) -> None:
        self.output.write_bytes(b"keep")
        result = self.run_packer("--entry-offset", "3")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_bytes(), b"keep")

    def test_rejects_empty_required_section(self) -> None:
        self.text.write_bytes(b"")
        result = self.run_packer()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(".text", result.stderr)

    def test_rejects_output_equal_to_input(self) -> None:
        result = subprocess.run(
            [
                sys.executable,
                str(PACKER),
                "--text", str(self.text),
                "--metadata", str(self.metadata),
                "--output", str(self.text),
            ],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.text.read_bytes(), b"\x90\x90\xc3")

    def test_rejects_bss_outside_user_address_range(self) -> None:
        result = self.run_packer("--bss-size", "0x800000000000")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("user RVA", result.stderr)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
