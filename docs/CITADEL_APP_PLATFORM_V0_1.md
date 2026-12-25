# Citadel App Platform v0.1

## 1. Purpose

This document defines the minimum application platform contract required to run CiteLang programs as native Citadel applications using a custom executable format.

Goals:
- Stable app launch contract for custom Citadel binaries.
- Stable syscall/API surface for file, process, UI, network, and time.
- Clear separation between language runtime APIs and kernel-facing ABI.
- Security model based on manifest capabilities.

## 2. Artifact Types

Citadel defines three primary app artifacts:
- Program image: `.cap` (Citadel Application Package)
- Manifest: `app.manifest.json`
- Optional symbol file: `.capsym`

CAP0 v0.1 is a single unsigned image container with a sibling `app.manifest.json`.
Signed packages, embedded resources, and import/export tables are reserved for a
later format revision; v0.1 validation rejects signed images rather than treating
an unverified signature as trusted.

## 3. CAP Binary Layout (MVP)

Byte order: little-endian. Pointer width: 64-bit. All offsets and sizes are
unsigned. The fixed 96-byte header is:

| Offset | Size | Field | v0.1 rule |
|---:|---:|---|---|
| 0 | 4 | Magic | ASCII `CAP0` |
| 4 | 2 | Format version | `1` |
| 6 | 2 | ABI version | `1` |
| 8 | 4 | Header size | `96` |
| 12 | 4 | Flags | bit 0 PIE; bit 1 signed (rejected); bit 2 debug; other bits rejected |
| 16 | 4 | Segment count | 2 through 16 |
| 20 | 4 | Segment entry size | `48` |
| 24 | 8 | Segment table offset | 8-byte aligned |
| 32 | 8 | Entry RVA | Must lie inside `.text` |
| 40 | 8 | Image size | Must equal the exact file length |
| 48 | 8 | Signature offset | Must be zero |
| 56 | 4 | Signature size | Must be zero |
| 60 | 4 | Reserved | Must be zero |
| 64 | 32 | Image digest | Digest described below |

Each 48-byte segment entry contains seven little-endian fields: `type:u32`,
`flags:u32`, `fileOffset:u64`, `virtualAddress:u64`, `fileSize:u64`,
`memorySize:u64`, and `alignment:u64`. Types are 1 `.text`, 2 `.rodata`,
3 `.data`, 4 `.bss`, and 5 `.capmeta`. Exactly one `.text` and one `.capmeta`
are required; each other type may appear at most once. Segments must have
non-overlapping file and virtual ranges, power-of-two alignment no greater than
2 MiB, and RVAs in the lower canonical user-address range. `.text` is read/execute,
`.rodata` and `.capmeta` are read-only, and `.data` and `.bss` are read/write;
writable-executable segments are invalid. `.bss` has no file payload. Other
segments have non-empty payloads, and only `.data` may have a memory size larger
than its file size.

The digest is SHA-256 over, in order: header bytes 0–63, the raw segment table,
then one SHA-256 digest for each segment's file payload in table order. This
binds all header fields and segment metadata without including the digest field
itself. Padding bytes not referenced by the header or segments are ignored.
This digest detects corruption; it does not authenticate the publisher.

CAP0 v0.1 defines no import, export, resource, relocation, or signature table.
The PIE flag means that segment RVAs are base-relative and code is position
independent; there are no relocation records in this version.

The host-side packer accepts prebuilt sections and emits this format:

```sh
python3 tools/cap_pack.py \
  --text build/app.text \
  --metadata build/app.capmeta \
  --rodata build/app.rodata \
  --data build/app.data \
  --bss-size 4096 \
  --output build/app.cap
```

`.text` and `.capmeta` are required; `.rodata`, `.data`, and `.bss` are optional.
The entry defaults to the first byte of `.text`; `--entry-offset` selects another
byte within that section. The tool packages sections only; it does not compile,
relocate, sign, or authenticate the application.

## 4. Loader Contract

The current validation-only loader checks the CAP0 header, supported flags,
segment-table bounds, segment kinds and permissions, range overlap, entry RVA,
and image digest before any mapping is attempted. It rejects signed images
because v0.1 does not define a signature format or trust policy. This validation
does not authenticate packages and does not map or execute them.

Later loader stages must map validated segments with correct page permissions,
resolve imports, build process context, enforce manifest capabilities, and
transfer control to the entry stub. They must not treat a valid digest as a
publisher signature.

Exit behavior:
- App returns `Int32` status code.
- Loader reports termination reason: normal, signal, fault, policy-denied.

## 5. Process and Thread ABI

Calling convention for v0.1:
- Architecture: x86_64
- Integer/pointer args: SysV register order
- Return: `rax`
- Stack alignment: 16 bytes before call

Runtime entry ABI:
- Entry symbol: `_citadel_app_entry`
- Signature:
  `Int32 _citadel_app_entry(AppContext* ctx)`

AppContext includes:
- `argc: Int32`
- `argv: Ptr<Ptr<Char>>`
- `envc: Int32`
- `envv: Ptr<Ptr<Char>>`
- `cwd: Ptr<Char>`
- `caps_handle: UInt64`
- `std_in`, `std_out`, `std_err` handles

The kernel representation is `QK::App::AppContext` in
`QKernel/Include/QKAppABI.h`; field order and offsets are fixed for the x86-64
ABI (72 bytes total). `argv` and `envv` point to arrays of pointers to
NUL-terminated strings. `cwd` points to a NUL-terminated string. The capability
and standard-stream fields are 64-bit handles. This type does not imply that
these pointers or handles are currently populated by a launcher; process
creation and app launch remain unimplemented.

## 6. System Call Surface (Kernel ABI)

Apps should call stdlib APIs first. Syscalls are for runtime and advanced native apps.

Normative syscall catalog:
- `docs/CITADEL_SYSCALL_ABI_V0_1.md` defines stable syscall IDs, signatures, and error contracts for v0.1.
- `QKernel/Include/QKSyscallABI.h` provides kernel-side C++ constants and request structs aligned to the syscall catalog.
- `QJFunctions/Include/QJFCitadelSyscalls.h` provides runtime wrapper declarations aligned to the syscall catalog.

Syscall families (MVP):
- `0x01` Process: spawn, exit, wait, sleep
- `0x02` Thread: create, join, yield
- `0x03` Memory: map, unmap, protect, shared map
- `0x04` FileSystem: open, close, read, write, seek, stat, list
- `0x05` Time: monotonic, realtime, timer create
- `0x06` IPC: channel create, send, recv
- `0x07` Net: socket, connect, bind, send, recv
- `0x08` UI: window create, destroy, show, event poll
- `0x09` Graphics: surface create, present, upload buffer
- `0x0A` Security: capability query, token introspection

Syscall return convention:
- Success: non-negative result
- Failure: negative error code (mapped to language/runtime diagnostics)

## 7. Capability and Security Model

Every app must declare permissions in `app.manifest.json`.

Manifest core fields:
- `appId`
- `version`
- `entry`
- `minPlatformVersion`
- `permissions`
- `signing`

Permission examples:
- `fs.read`
- `fs.write`
- `net.client`
- `net.server`
- `ui.window`
- `device.input`
- `process.spawn`

Policy rules:
- Deny-by-default for undeclared permissions.
- Loader grants runtime capability token from manifest + signature trust.
- Runtime and kernel enforce token on each protected operation.

Permission enforcement matrix:
- `docs/CITADEL_PERMISSION_ENFORCEMENT_MATRIX_V0_1.md` defines required permission checks by syscall and validation checklist coverage.

## 8. Language Runtime API Mapping

CiteLang standard library maps to kernel ABI through runtime adapters:

- `core.fs.*` -> FileSystem family
- `core.time.*` -> Time family
- `core.net.*` -> Net family
- `core.process.*` -> Process/Thread families
- `core.ui.*` -> UI/Graphics families
- `core.security.*` -> Security family
- `core.registry.*` -> planned Registry family (see Registry v0.1 spec)

Registry service specification:
- `docs/CITADEL_REGISTRY_V0_1.md` defines DB-backed registry model, key hierarchy, permissions, and SecureStore boundary.

Rule:
- CiteLang source does not use raw syscall IDs in normal application code.
- Raw syscalls may be allowed under an explicit unsafe FFI mode.

## 9. FFI Contract (MVP)

Purpose:
- Call native Citadel shared modules and low-level kernel shims.

Draft syntax:

```citelang
ffi mod citadel.kernel {
    public func cap_open(path: String, mode: Int32) -> Int32;
}
```

FFI constraints:
- FFI signatures must use ABI-stable primitive and pointer-compatible types.
- Nullable and collection types are not passed directly across FFI boundary in v0.1.
- Runtime performs signature validation at load time.

## 10. Error and Fault Model

Platform-level error classes:
- `PLT_LOAD_*` for loader failures
- `PLT_ABI_*` for ABI mismatch failures
- `PLT_CAP_*` for permission denials
- `PLT_IO_*` for filesystem/device errors

Critical faults:
- Invalid memory access: process terminated with fault status.
- Illegal syscall family/id: `PLT_ABI_BAD_SYSCALL`.
- Signature policy violation: launch denied.

## 11. Toolchain Contract

Compiler pipeline for CiteLang target `citadel-x64`:
1. Parse + type check `.cl`
2. Lower to IR
3. Generate object code
4. Link against Citadel runtime import library
5. Emit `.cap` + `app.manifest.json`
6. Sign package (optional in dev, required in secure mode)

Suggested CLI shape:
- `citlc build app.cl --target citadel-x64`
- `citlc run app.cl`
- `citlc package app.cl --manifest app.manifest.json`

## 12. MVP Compatibility Policy

- Platform v0.1 ABI is frozen for patch releases.
- New syscalls may be added in minor versions, never renumbered.
- CAP header major change requires new magic or incompatible version bump.

## 13. MVP Implementation Order

1. CAP0 v0.1 validation and section packaging (implemented); per-process address spaces and segment mapping remain pending.
2. Process start ABI and `AppContext` handoff.
3. FileSystem and Time syscall families.
4. Runtime adapters for `core.fs` and `core.time`.
5. Manifest permission checks.
6. UI family bring-up for windowed applications.
7. Network and IPC families.

## 14. Open Questions

- Should `.cap` be a raw mapped image or a compressed signed container by default?
- Should UI be a separate permission from graphics surface access?
- Should FFI require explicit per-symbol capability annotations?
- Do we need a wasm-like sandbox target in parallel with native ABI?
