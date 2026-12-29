#!/usr/bin/env python3
"""Package a Citadel manifest and ELF64 x86-64 PIE as CAP0 v0.2."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
import tempfile
from pathlib import Path
from typing import BinaryIO


HEADER_SIZE = 128
HEADER = struct.Struct("<4sHHIIIQQQQQII32s28s")
ELF_HEADER = struct.Struct("<16sHHIQQQIHHHHHH")
ELF_PROGRAM_HEADER = struct.Struct("<IIQQQQQQ")
MAX_ALIGNMENT = 2 * 1024 * 1024
MAX_USER_ADDRESS = 0x0000800000000000


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", required=True, type=Path, help="input ELF64 x86-64 PIE")
    parser.add_argument("--manifest", required=True, type=Path, help="input app.manifest.json")
    parser.add_argument("--output", required=True, type=Path, help="output CAP0 package")
    return parser.parse_args()


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def reject_constant(value: str) -> None:
    raise ValueError(f"manifest contains invalid JSON constant: {value}")


def unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"manifest contains duplicate property: {key}")
        result[key] = value
    return result


def validate_manifest(raw: bytes) -> None:
    try:
        text = raw.decode("utf-8")
        manifest = json.loads(
            text,
            object_pairs_hook=unique_object,
            parse_constant=reject_constant,
        )
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError(f"manifest must be valid UTF-8 JSON: {error}") from error

    if not isinstance(manifest, dict):
        raise ValueError("manifest must be a JSON object")
    required_strings = ("appId", "version", "entry", "minPlatformVersion")
    for field in required_strings:
        value = manifest.get(field)
        if not isinstance(value, str) or not value.strip():
            raise ValueError(f"manifest field {field!r} must be a non-empty string")
    if manifest["entry"] != "_citadel_app_entry":
        raise ValueError("manifest entry must be '_citadel_app_entry'")

    permissions = manifest.get("permissions")
    if not isinstance(permissions, list) or any(
        not isinstance(permission, str) or not permission.strip()
        for permission in permissions
    ):
        raise ValueError("manifest field 'permissions' must be an array of non-empty strings")
    known_permissions = {
        "fs.read", "fs.write", "process.spawn", "net.client", "net.server",
        "ui.window", "device.input", "security.inspect", "security.attest",
    }
    for permission in permissions:
        if permission not in known_permissions:
            raise ValueError(f"manifest contains unknown permission: {permission}")
    if len(set(permissions)) != len(permissions):
        raise ValueError("manifest contains duplicate permission")

    if "signing" in manifest:
        signing = manifest["signing"]
        if not isinstance(signing, dict) or any(
            not isinstance(signing.get(field), str) or not signing[field].strip()
            for field in ("algorithm", "keyId")
        ):
            raise ValueError("manifest field 'signing' must contain non-empty algorithm and keyId strings")


def read_at(stream: BinaryIO, offset: int, size: int) -> bytes:
    stream.seek(offset)
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("ELF is truncated")
    return data


def validate_elf(stream: BinaryIO, base: int, size: int) -> int:
    if size < ELF_HEADER.size:
        raise ValueError("ELF payload is shorter than its header")
    header = read_at(stream, base, ELF_HEADER.size)
    (
        ident,
        elf_type,
        machine,
        version,
        entry,
        program_header_offset,
        _section_header_offset,
        elf_flags,
        header_size,
        program_header_size,
        program_header_count,
        _section_header_size,
        _section_header_count,
        _section_name_index,
    ) = ELF_HEADER.unpack(header)

    if (
        ident[:7] != b"\x7fELF\x02\x01\x01"
        or elf_type != 3
        or machine != 62
        or version != 1
        or elf_flags != 0
        or header_size != ELF_HEADER.size
        or program_header_size != ELF_PROGRAM_HEADER.size
        or program_header_count in (0, 0xFFFF)
        or program_header_offset < ELF_HEADER.size
        or program_header_offset + program_header_size * program_header_count > size
    ):
        raise ValueError("ELF must be a well-formed ELF64 little-endian x86-64 ET_DYN image")

    found_load = False
    entry_executable = False
    for index in range(program_header_count):
        offset = base + program_header_offset + index * program_header_size
        (
            segment_type,
            flags,
            file_offset,
            virtual_address,
            _physical_address,
            file_size,
            memory_size,
            alignment,
        ) = ELF_PROGRAM_HEADER.unpack(read_at(stream, offset, program_header_size))

        if segment_type == 3:
            raise ValueError("ELF PT_INTERP is unsupported")
        if segment_type != 1:
            continue
        if (
            flags & ~7
            or flags & 3 == 3
            or file_size > memory_size
            or file_offset + file_size > size
            or virtual_address >= MAX_USER_ADDRESS
            or memory_size > MAX_USER_ADDRESS - virtual_address
        ):
            raise ValueError("ELF contains an invalid or writable-executable PT_LOAD segment")
        if alignment > 1 and (
            alignment > MAX_ALIGNMENT
            or alignment & (alignment - 1)
            or file_offset % alignment != virtual_address % alignment
        ):
            raise ValueError("ELF PT_LOAD alignment is invalid")

        found_load = True
        if flags & 1 and virtual_address <= entry < virtual_address + memory_size:
            entry_executable = True

    if not found_load:
        raise ValueError("ELF must contain at least one PT_LOAD segment")
    if not entry_executable:
        raise ValueError("ELF entry point must lie inside an executable PT_LOAD segment")
    return entry


def hash_range(stream: BinaryIO, offset: int, size: int) -> bytes:
    digest = hashlib.sha256()
    stream.seek(offset)
    remaining = size
    while remaining:
        chunk = stream.read(min(1024 * 1024, remaining))
        if not chunk:
            raise ValueError("could not read completed CAP payload while hashing")
        digest.update(chunk)
        remaining -= len(chunk)
    return digest.digest()


def write_package(elf_path: Path, manifest_path: Path, output_path: Path) -> tuple[int, int]:
    elf_path = elf_path.resolve()
    manifest_path = manifest_path.resolve()
    output_path = output_path.resolve()
    if output_path in (elf_path, manifest_path):
        raise ValueError("output path must not replace the ELF or manifest input")
    if not output_path.parent.is_dir():
        raise ValueError(f"output directory does not exist: {output_path.parent}")
    if not elf_path.is_file():
        raise ValueError(f"ELF input is not a regular file: {elf_path}")
    if not manifest_path.is_file():
        raise ValueError(f"manifest input is not a regular file: {manifest_path}")

    manifest_bytes = manifest_path.read_bytes()
    validate_manifest(manifest_bytes)
    elf_size = elf_path.stat().st_size
    with elf_path.open("rb") as source:
        elf_entry = validate_elf(source, 0, elf_size)

    manifest_offset = HEADER_SIZE
    payload_offset = align_up(manifest_offset + len(manifest_bytes), 16)
    header = HEADER.pack(
        b"CAP0",
        2,
        1,
        HEADER_SIZE,
        0,
        1,
        manifest_offset,
        len(manifest_bytes),
        payload_offset,
        elf_size,
        0,
        0,
        0,
        bytes(32),
        bytes(28),
    )

    temporary_path: str | None = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w+b", dir=output_path.parent, prefix=output_path.name + ".", delete=False
        ) as target:
            temporary_path = target.name
            target.write(header)
            target.write(manifest_bytes)
            target.write(bytes(payload_offset - manifest_offset - len(manifest_bytes)))
            with elf_path.open("rb") as source:
                remaining = elf_size
                while remaining:
                    chunk = source.read(min(1024 * 1024, remaining))
                    if not chunk:
                        raise ValueError("ELF changed or became unreadable while packaging")
                    target.write(chunk)
                    remaining -= len(chunk)
            if target.tell() != payload_offset + elf_size:
                raise ValueError("internal package size mismatch")

            target.flush()
            validate_elf(target, payload_offset, elf_size)
            manifest_digest = hashlib.sha256(manifest_bytes).digest()
            payload_digest = hash_range(target, payload_offset, elf_size)
            package_digest = hashlib.sha256(
                header[:68] + manifest_digest + payload_digest
            ).digest()
            target.seek(68)
            target.write(package_digest)
            target.flush()
            os.fsync(target.fileno())

        os.replace(temporary_path, output_path)
        temporary_path = None
    finally:
        if temporary_path is not None:
            Path(temporary_path).unlink(missing_ok=True)

    return payload_offset + elf_size, elf_entry


def main() -> int:
    args = parse_args()
    try:
        image_size, elf_entry = write_package(args.elf, args.manifest, args.output)
    except (OSError, ValueError, struct.error) as error:
        print(f"cap_pack: {error}", file=sys.stderr)
        return 1

    print(
        f"CAP0 v2 package={args.output} bytes={image_size} "
        f"elf_entry=0x{elf_entry:x} signed=no"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
