#!/usr/bin/env python3
"""Package CAP0 v0.1 images from already-built native sections."""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path


HEADER_SIZE = 96
SEGMENT_ENTRY_SIZE = 48
SEGMENT_TABLE_OFFSET = HEADER_SIZE
PAGE_ALIGNMENT = 4096
MAX_SEGMENTS = 16
MAX_USER_RVA = 0x0000800000000000
MAX_U64 = 0xFFFFFFFFFFFFFFFF
HEADER = struct.Struct("<4sHHIIIIQQQQII32s")
SEGMENT = struct.Struct("<IIQQQQQ")

READ = 1 << 0
WRITE = 1 << 1
EXECUTE = 1 << 2
FLAG_PIE = 1 << 0


@dataclass(frozen=True)
class InputSegment:
    kind: int
    flags: int
    path: Path | None
    file_size: int
    memory_size: int
    file_offset: int
    virtual_address: int


def parse_integer(value: str) -> int:
    try:
        parsed = int(value, 0)
    except ValueError as error:
        raise argparse.ArgumentTypeError(f"invalid integer: {value}") from error
    if parsed < 0:
        raise argparse.ArgumentTypeError("value must be non-negative")
    return parsed


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--text", required=True, type=Path, help="input .text section")
    parser.add_argument("--metadata", required=True, type=Path, help="input .capmeta section")
    parser.add_argument("--rodata", type=Path, help="optional input .rodata section")
    parser.add_argument("--data", type=Path, help="optional input .data section")
    parser.add_argument("--bss-size", type=parse_integer, default=0, help="optional zero-fill byte count")
    parser.add_argument("--entry-offset", type=parse_integer, default=0, help="entry offset within .text")
    parser.add_argument("--output", required=True, type=Path, help="output CAP0 image")
    return parser.parse_args()


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def build_segments(args: argparse.Namespace) -> tuple[list[InputSegment], int, int]:
    inputs = [
        (1, READ | EXECUTE, args.text),
        (2, READ, args.rodata),
        (3, READ | WRITE, args.data),
    ]
    raw: list[tuple[int, int, Path | None, int, int]] = []
    for kind, permissions, path in inputs:
        if path is None:
            continue
        try:
            size = path.stat().st_size
        except OSError as error:
            raise ValueError(f"cannot read section {path}: {error}") from error
        if not path.is_file():
            raise ValueError(f"section is not a regular file: {path}")
        if size == 0:
            section_name = {1: ".text", 2: ".rodata", 3: ".data"}[kind]
            raise ValueError(f"{section_name} section must not be empty: {path}")
        raw.append((kind, permissions, path, size, size))

    text_size = raw[0][3]
    if args.entry_offset >= text_size:
        raise ValueError("--entry-offset must point inside the .text section")

    if args.bss_size:
        raw.append((4, READ | WRITE, None, 0, args.bss_size))

    try:
        metadata_size = args.metadata.stat().st_size
    except OSError as error:
        raise ValueError(f"cannot read section {args.metadata}: {error}") from error
    if not args.metadata.is_file() or metadata_size == 0:
        raise ValueError(f".capmeta must be a non-empty regular file: {args.metadata}")
    raw.append((5, READ, args.metadata, metadata_size, metadata_size))

    if len(raw) < 2 or len(raw) > MAX_SEGMENTS:
        raise ValueError(f"segment count must be between 2 and {MAX_SEGMENTS}")

    file_cursor = align_up(SEGMENT_TABLE_OFFSET + len(raw) * SEGMENT_ENTRY_SIZE, PAGE_ALIGNMENT)
    virtual_cursor = 0x1000
    segments: list[InputSegment] = []
    entry_rva = 0

    for kind, permissions, path, file_size, memory_size in raw:
        virtual_cursor = align_up(virtual_cursor, PAGE_ALIGNMENT)
        if virtual_cursor >= MAX_USER_RVA or memory_size > MAX_USER_RVA - virtual_cursor:
            raise ValueError("combined segment memory exceeds the supported user RVA range")
        if kind == 1:
            entry_rva = virtual_cursor + args.entry_offset
        file_offset = 0
        if file_size:
            file_cursor = align_up(file_cursor, PAGE_ALIGNMENT)
            file_offset = file_cursor
            file_cursor += file_size
        segments.append(
            InputSegment(
                kind=kind,
                flags=permissions,
                path=path,
                file_size=file_size,
                memory_size=memory_size,
                file_offset=file_offset,
                virtual_address=virtual_cursor,
            )
        )
        virtual_cursor += memory_size

    if file_cursor > MAX_U64:
        raise ValueError("CAP image exceeds the v0.1 64-bit image-size limit")
    return segments, entry_rva, file_cursor


def build_image(args: argparse.Namespace) -> tuple[bytes, bytes, list[InputSegment], int]:
    segments, entry_rva, image_size = build_segments(args)
    table = b"".join(
        SEGMENT.pack(
            segment.kind,
            segment.flags,
            segment.file_offset,
            segment.virtual_address,
            segment.file_size,
            segment.memory_size,
            PAGE_ALIGNMENT,
        )
        for segment in segments
    )
    header = HEADER.pack(
        b"CAP0",
        1,
        1,
        HEADER_SIZE,
        FLAG_PIE,
        len(segments),
        SEGMENT_ENTRY_SIZE,
        SEGMENT_TABLE_OFFSET,
        entry_rva,
        image_size,
        0,
        0,
        0,
        bytes(32),
    )
    return header, table, segments, image_size


def write_image(
    output: Path, header: bytes, table: bytes, segments: list[InputSegment], image_size: int
) -> None:
    output = output.resolve()
    source_paths = {segment.path.resolve() for segment in segments if segment.path is not None}
    if output in source_paths:
        raise ValueError("output path must not replace an input section")
    if not output.parent.is_dir():
        raise ValueError(f"output directory does not exist: {output.parent}")

    temp_path: str | None = None
    try:
        with tempfile.NamedTemporaryFile(dir=output.parent, prefix=output.name + ".", delete=False) as target:
            temp_path = target.name
            target.write(header)
            target.write(table)
            position = HEADER_SIZE + len(table)
            for segment in segments:
                if segment.file_size == 0:
                    continue
                if segment.file_offset < position:
                    raise ValueError("internal segment layout overlaps the CAP header or table")
                target.write(bytes(segment.file_offset - position))
                position = segment.file_offset
                with segment.path.open("rb") as source:
                    while chunk := source.read(1024 * 1024):
                        target.write(chunk)
                        position += len(chunk)
            if position != image_size:
                raise ValueError(f"internal image size mismatch: expected {image_size}, wrote {position}")
            target.flush()

            digest = hashlib.sha256()
            digest.update(header[:64])
            digest.update(table)
            for segment in segments:
                segment_digest = hashlib.sha256()
                remaining = segment.file_size
                target.seek(segment.file_offset)
                while remaining:
                    chunk = target.read(min(1024 * 1024, remaining))
                    if not chunk:
                        raise ValueError("could not read completed segment while hashing")
                    segment_digest.update(chunk)
                    remaining -= len(chunk)
                digest.update(segment_digest.digest())
            target.seek(64)
            target.write(digest.digest())
            target.seek(0, os.SEEK_END)
            os.fsync(target.fileno())
        os.replace(temp_path, output)
        temp_path = None
    finally:
        if temp_path is not None:
            Path(temp_path).unlink(missing_ok=True)


def main() -> int:
    args = parse_args()
    try:
        header, table, segments, image_size = build_image(args)
        write_image(args.output, header, table, segments, image_size)
    except (OSError, ValueError) as error:
        print(f"cap_pack: {error}", file=sys.stderr)
        return 1

    print(
        f"CAP0 v1 image={args.output} bytes={image_size} "
        f"segments={len(segments)} entry_rva=0x{int.from_bytes(header[32:40], 'little'):x}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
