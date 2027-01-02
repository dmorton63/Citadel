# Citadel App Platform v0.2

## 1. Purpose

This document defines the native application contract and CAP0 v0.2 package format. CAP0 wraps a standard ELF64 x86-64 PIE with Citadel manifest metadata; it does not replace ELF.

Goals:
- Stable container contract for ELF-based Citadel applications.
- Stable syscall/API surface for file, process, UI, network, and time.
- Clear separation between language runtime APIs and kernel-facing ABI.
- Security model based on manifest capabilities.

## 2. Artifact Types

Citadel defines three primary app artifacts:
- Program image: `.cap` (Citadel Application Package)
- Manifest: `app.manifest.json`
- Optional symbol file: `.capsym`

CAP0 v0.2 embeds the UTF-8 JSON manifest and ELF payload in one unsigned package.
The manifest source file is used by the packer and is not required beside the
package at runtime. Signatures, embedded resources, and package-level import/export
tables are not implemented; the validator rejects signed packages.

## 3. CAP0 v0.2 Binary Layout

Byte order: little-endian. Pointer width: 64-bit. All offsets and sizes are
unsigned. The fixed 128-byte header is:

| Offset | Size | Field | v0.2 rule |
|---:|---:|---|---|
| 0 | 4 | Magic | ASCII `CAP0` |
| 4 | 2 | Format version | `2` |
| 6 | 2 | ABI version | `1` |
| 8 | 4 | Header size | `128` |
| 12 | 4 | Flags | `0`; bit 0 means signed and is rejected; other bits are rejected |
| 16 | 4 | Payload type | `1` (ELF64 little-endian x86-64) |
| 20 | 8 | Manifest offset | `128` |
| 28 | 8 | Manifest size | Non-zero; exact byte length |
| 36 | 8 | Payload offset | `align_up(manifest_offset + manifest_size, 16)` |
| 44 | 8 | Payload size | Exact ELF byte length; at least 64 |
| 52 | 8 | Signature offset | `0` |
| 60 | 4 | Signature size | `0` |
| 64 | 4 | Reserved | `0` |
| 68 | 32 | Package digest | Digest described below |
| 100 | 28 | Reserved | All zero |

All fields are little-endian. The file ends exactly at
`payload_offset + payload_size`. Bytes between the manifest end and payload
offset are zero padding. No bytes may follow the ELF payload.

### Manifest

The manifest is a UTF-8 JSON object with unique property names. Required fields:

- `appId`, `version`, `entry`, and `minPlatformVersion`: non-empty strings.
- `entry`: exactly `_citadel_app_entry`.
- `permissions`: an array of non-empty strings.

If present, the `signing` object must contain non-empty `algorithm` and `keyId`
strings, but these values are informational only. They are not authenticated and
do not make the package signed. Unknown manifest properties are allowed.
Permission authorization is not part of package validation.

### ELF payload

The payload must be an ELF64, little-endian, current-version x86-64 `ET_DYN`
image with a 64-byte ELF header, 56-byte program headers, and a non-empty,
in-bounds program-header table. Extended program-header numbering is not
supported, `e_flags` must be zero, it must contain at least one `PT_LOAD`, and
it must not contain `PT_INTERP`.

For each `PT_LOAD`, `p_filesz` must not exceed `p_memsz`; the file range and
virtual range must be in bounds; virtual addresses must be below
`0x0000800000000000`; flags may only contain `PF_R`, `PF_W`, and `PF_X`; and
writable-executable segments are rejected. `p_align` may be 0 or 1, or a power
of two no greater than 2 MiB; for alignments greater than 1, `p_offset` and
`p_vaddr` must be congruent modulo `p_align`. The ELF entry point must lie in an
executable `PT_LOAD`. Section headers are not required. This structural contract
does not resolve relocations or dependencies and does not promise that the ELF
can yet be launched.
The ELF `e_entry` is the process entry point and must implement the
`_citadel_app_entry(AppContext*)` ABI. The validator only verifies that `e_entry`
is inside an executable load segment; it does not resolve ELF symbols or verify
the entry function signature.

### Integrity and signing

The package digest is:

`SHA256(header[0:68] || SHA256(manifest bytes) || SHA256(ELF payload bytes))`

It binds all defined header fields except the digest itself, and binds both
contents. Zero padding and reserved bytes are separately required to be zero.
The digest detects accidental or malicious modification but does not authenticate
the publisher. CAP0 v0.2 is unsigned-only: flags and signature fields must be
zero. Secure mode must not treat a valid digest or manifest `signing` metadata as
publisher authentication.

The host-side packer accepts an ELF and manifest and emits this format:

```sh
python3 tools/cap_pack.py \
  --elf build/app.elf \
  --manifest build/app.manifest.json \
  --output build/app.cap
```

The packer validates required manifest fields and supported ELF structure. It
does not compile, relocate, sign, authenticate, or execute the application.

## 4. Loader Contract

The validation-only kernel parser checks the CAP0 header and container layout,
ELF identity/program-header bounds, load-segment constraints, entry point, and
package digest before any mapping is attempted. It treats manifest contents as
opaque bytes; manifest parsing and permission enforcement are separate pending
work. It rejects signed images because v0.2 defines no signature format or trust
policy. Validation does not authenticate packages and does not map or execute
them.

The VMM now attaches to the active kernel page tables and can create address
spaces with shared higher-half kernel mappings and isolated lower-half user
pages. User mappings require U/S permissions at every page-table level; writable
executable user pages are rejected. General process switching and application
user-mode entry remain pending.

The VMM provides bounded copies between kernel buffers and 4 KiB user mappings.
It checks user and write permissions at every page-table level and validates
the whole range before copying. The root and page tables must be kernel-trusted
and direct-mapped, and user frames must be direct-mapped RAM. Mappings and
frames must remain stable for the entire operation; kernel buffers must not
overlap those frames. User contents can still change concurrently, and callers
must impose their own size limits. These helpers do not provide mapping
synchronization or make syscalls safe for production use.

`QK::Cap::mapImage` validates a package again and maps its ELF load segments
into a new inactive address space at a caller-selected load bias. It copies file
bytes, zeroes the rest of each page, applies user W^X permissions, and records
owned physical frames in caller-provided storage. `unmapImage` releases the
page tables and frames; the caller must keep the storage valid and ensure the
address space is inactive on every CPU. The initial mapper supports at most
256 program headers, readable load segments, page-disjoint segment ranges, and
a bias respecting each segment's alignment. Valid CAP packages outside this
subset can validate but will not map. NX must be enabled before activation.
Mapping does not parse the manifest, authorize capabilities, apply relocations,
resolve dependencies, build an app context, or make the image ready to execute.

`QK::App::prepareImage` combines that mapper with the context and stack page
builders in a caller-owned staging object. It rejects `PT_DYNAMIC`, `PT_TLS`,
`PT_SHLIB`, and executable `PT_GNU_STACK` headers because their runtime
requirements are not supported. The lower-level mapper still accepts these
headers for mapping only. Absence of these headers does not prove that an image
needs no relocation or other unsupported runtime services. It maps the context
read-only and non-executable, and the stack writable and non-executable. The
page below the stack is unmapped as a guard. Layouts that occupy the guard or
put the return address inside it are rejected. `hasUnmappedStackGuard` checks
this condition at a point in time; the caller must keep the guard unmapped. A
user stack fault is not yet isolated to a process, and a single guard page does
not catch stack jumps over it. On failure staging releases the image and its
frames; if cleanup fails, the object retains ownership for a retry. The caller
must keep image-frame storage valid and unmodified and release the image only
after its address space is inactive on every CPU. This stage does not map an exit
trampoline, perform relocations or authorization, schedule a process, or make
arbitrary packages safe to launch.
Before entry, the caller must provide an executable mapping at the chosen
return address. `hasExecutableEntryAndReturn` checks the entry byte and the
saved return target against user and NX permissions at every page-table level.
The address space must be inactive on every CPU, and mappings and the saved
stack word must remain stable through transfer. The check does not verify
complete instructions, enable NX, or establish that a process is safe to launch.

`QK::App::ProcessImage<N>` owns a prepared image and storage for up to `N`
image-frame records.
Its serialized lifecycle permits preparation, an active execution interval,
completion, and explicit release; release is refused during that interval.
The transition to active checks the executable entry and return mappings, the
saved return address, the context and stack frame identities and effective user
permissions, and the unmapped stack guard. The context must be read-only and
non-executable; the stack must be writable and non-executable. A failed check
leaves the image prepared. The caller must bracket every activation, ensure the
address space is inactive on all CPUs before completion and release, and retain the
object until release succeeds. The caller must enable NX and keep mappings and
the saved stack word stable through transfer. Destruction with an unreleased
image fails closed.
These checks do not validate context contents, inspect CPU state, provide
synchronization, or establish that a package is safe to launch; no scheduler
is implemented.

The process syscall surface is intentionally partial. `Process.Self` reports
the process owning the active address space. `Process.Wait` reports only
already-exited processes and otherwise returns `WouldBlock`; it does not wait
by polling or implement a queue. `Process.Sleep` uses the kernel time provider
and remains unavailable before that provider is installed. `Process.Exit` and
`Process.Spawn` remain `NotImplemented` until user-addressed exit/trampoline
and task/address-space integration exist.

The Time syscall family is partially implemented. `Time.MonotonicNs` uses the
kernel monotonic millisecond provider and converts to nanoseconds. It returns
`Unknown` on overflow and `NotImplemented` before a provider is installed.
`Time.RealtimeNs` has no provider and remains `NotImplemented`.
`Time.TimerCreate` and `Time.TimerWait` are reserved and not implemented.

The filesystem syscall family is implemented for open, close, read, write,
seek, stat, and remove operations. It uses bounded 256-byte kernel path copies,
64 kernel-owned file/handle slots, and bounded 64 KiB I/O buffers. Read/write
results are copied back to user memory only after VMM permission checks.
`File.Rename` remains `NotImplemented` because VFS rename is not implemented;
`File.List` is reserved until its request/output ABI is exercised end-to-end.

The UI and graphics syscall families now perform capability checks before
dispatch. Window creation, destruction, show/title operations, event polling,
and graphics surface operations remain `NotImplemented` until kernel window
and graphics object handles are bridged to application processes.

Application socket creation is temporarily disabled (`NotImplemented`) until
Port Manager capability issuance and ownership enforcement are complete.
Kernel-held grants are not yet connected to sockets. Process identity uses the
executing address space. A nonblocking guard serializes process and grant table
operations, but does not stop execution on other CPUs or hold authorization
across socket operations. Unsigned manifest permissions are not an independent
authorization policy. Network permissions will require explicit local approval
of the exact app package; that approval workflow is not implemented yet.
Grant issuance therefore denies real processes, including those that request
network permissions in their manifest.
The process manager validates and maps a private package snapshot and records
the SHA-256 digest of its complete bytes. This digest identifies the snapshot;
it is not a signature or an approval, and grants are not yet bound to it.
Callers must keep the source readable and stable while `spawn` runs.
Kernel networking remains available. When enabled, network operations require
`net.client` or `net.server` according to the permission matrix. The opt-in
`tools/cap_netrecv_qemu_smoke.py` previously ran a `net.client` CAP through the
process manager, sent a UDP request to a scripted peer, and validated `NetRecv`
payload copyout, source metadata, and truncation. It cannot pass while socket
creation is disabled.
The kernel runs it only when built with `CITADEL_RING3_SMOKE=ON` and booted with
`citadel.smoke=netrecv`; the script adds that token to a temporary copy of the
ISO (requires `xorriso`), so normal boots are unaffected.

Live network smoke is available through `tools/network_qemu_smoke.py`. It boots
the BIOS/QEMU e1000 path with a USB-only keyboard, acquires a DHCP lease, pings
the gateway, and writes `build/network.pcap` for packet verification. The second
command also checks that input survives a command that pumps the xHCI
controller.

`python3 tools/dns_qemu_smoke.py` checks DNS end to end without root or host
networking. It connects the guest NIC to a scripted peer that answers ARP, DHCP
and DNS, then covers success, retransmission, forged replies, NXDOMAIN,
malformed and oversized replies, and timeout.

The DNS client accepts only a reply echoing its question, and only an A record
owned by that name or its CNAME chain. Server errors, truncated replies and
names without an IPv4 address fail immediately. Replies must come from the
queried server on port 53. An unanswered query is retransmitted after 1 and 3
seconds; there is no TCP fallback. Transaction IDs and UDP ephemeral ports come
from the kernel generator, which has only timestamp jitter without a TPM.

Each UDP binding queues at most 32 unread datagrams and drops later arrivals.
`UDP::receive` flags a datagram cut to fit the caller's buffer, and inbound
traffic is accepted only within 30 seconds of activity on an outbound flow.
`UDP::receive` and `QNet::Socket::recvFrom` report truncation through an optional
boolean flag. Process socket views expose the same flag after a datagram read.
`QNet::Socket::recv` also records the latest UDP source address for process
socket views. Closing a socket unbinds UDP or closes TCP, and owner cleanup
removes every remaining handle for that PID.

A TCP listener stays in Listen and creates one connection per SYN, holding at
most 8 that have not yet been accepted. `TCP::close` hands the connection back
to TCP, which frees it when the FIN exchange ends or after 10 seconds; callers
must not use the pointer afterwards. FinWait1, Closing and LastAck retry a FIN
five times with exponential backoff, starting at 500 ms.

Received segments with a bad checksum are dropped. A reset closes a connection
only if it carries the expected sequence number (in SynSent, if it acknowledges
the SYN); another in-window reset is answered with an ACK.
ACKs outside the unacknowledged send window are ignored, and payload or FIN
segments outside receive sequence order are not accepted.
The receive window equals free space in the 8192-byte receive ring. Full-window
payload is acknowledged but not accepted until ring space becomes available.
Outbound TCP data is sent in 1460-byte MSS segments; only one retransmit-tracked
segment may be in flight, and the peer-advertised receive window is honored.
Writes beyond the in-flight segment are retained in an 8192-byte send ring;
calls return zero when that ring is full and continue after ACK.
TCP reads return a positive byte count for partial data, zero when no data is
currently available, and `-2` at end-of-stream after the peer closes. Process
socket receive maps end-of-stream to success with zero bytes and Busy errors to
temporarily unavailable reads.

`httpget <host> [path] [timeout_ms] [keep] [save <path>]` performs a minimal
HTTP/1.1 GET and optionally streams the response body to a VFS file. The save
path follows the active terminal session and is subject to the normal
`/system`, `/PROD`, `/shared`, and mounted-volume write permissions.
Successful saves require a complete HTTP response and successful file sync and
close. A failed transfer can leave a partial file, and saving over an existing
file truncates it before the download completes. Close-delimited HTTP bodies
have no length against which to check for truncation. An empty response saved
to `/shared` is reported as uncertain because QEMU's shared FAT volume may not
create a corresponding empty host file.
Run `python3 tools/httpget_qemu_smoke.py` after building the ISO to test both
save forms and interrupted responses against an isolated local HTTP server.

`tcplisten <port> [timeout_ms] [count]` echoes the first data from up to `count`
clients, then stops listening. `python3 tools/tcp_qemu_smoke.py` drives it with
the scripted peer and checks two concurrent handshakes, a repeated SYN, echo and
close, FIN retransmission, the closed port afterwards, timeout, and that no
connections remain.

Process-owned network socket handles are owner-bound: bind, connect, listen,
send, recv, and close resolve the active PID together with the handle and reject
cross-process use. Socket cleanup is included in process cancellation and reap.

`QK::App::NetManager` provides a 64-slot process-owned socket table over
`QNet::Socket`. It supports TCP/UDP socket creation, binding, connecting,
listening, send/receive, and close/owner cleanup. Raw sockets and accept
queues remain unsupported. The syscall bridge validates pointer lengths and
currently reports transport operations as `NotImplemented` until direct
process-owned stack calls are enabled.

DHCPv4 replies from UDP source port 67 to destination port 68 bypass the
ordinary outbound UDP session match. The client has bounded poll-count
DISCOVER/REQUEST retransmits and converts BOOTP `yiaddr` from network byte
order to the IPv4 address representation. At boot, the desktop loop keeps polling
for a lease for up to 8 seconds after the 750 ms boot wait, so a slow link does
not delay startup. An applied lease (from boot or `ip dhcp`) is renewed by
unicast at half its lease time, rebound by broadcast at seven eighths, and on
expiry or DHCPNAK the address is cleared and a new one requested; `ip set` with
a different address ends this. `ip` shows the DHCP server and the seconds left
on the lease. In terminal mode, time and therefore renewal
advance only between commands. DHCP relay support remains pending.

IPC channels are kernel-owned bounded byte queues. `IpcChannelCreate` creates
receive/transmit handles for an active process, `IpcSend` copies a bounded
buffer into the queue, and `IpcRecv` copies queued bytes back to user memory.
Channel handles close independently; the queue is removed after both handles
are closed. Permission enforcement for IPC remains reserved until an IPC
permission is added to the normative matrix.

`QC::JFunc::Runtime` provides host/runtime adapters for `core.fs.exists`,
`core.fs.readText`, `core.fs.writeText`, and `core.time.monotonicNs`. It converts
negative platform codes into typed adapter errors while preserving the raw code.
The adapter intentionally has no fallback behavior for `-2` or missing mounts;
callers receive `NotImplemented`, `PlatformError`, or `InvalidArgument`.

`QK::App::ProcessManager` provides a 32-slot kernel-owned process table. It
can stage an image, activate it through the readiness gate, terminate the
address-space session, and reap the owned image. It allocates stable,
monotonic PIDs and refuses invalid lifecycle transitions; it does not switch
address spaces, enter user mode, schedule threads, or implement wait queues.

A non-production, opt-in Ring 3 diagnostic can be enabled with CMake option
`CITADEL_RING3_SMOKE=ON`. Before AP startup it enters an isolated user address
space, makes two test-only `int 0x80` calls to the existing stub dispatcher,
and verifies the user interrupt frame, register restoration, and page cleanup.
It also stages a packer-generated, relocation-free CAP fixture in a process
image, checks segment permissions and contents, and enters its ELF entry point
in Ring 3 with a test-only `AppContext` and stack. The fixture checks its
arguments, stack alignment, and data, returns a status through a test-only
trampoline, and rejects an invalid context. The diagnostic also exercises user-memory copies
and verifies cleanup. A test-only page-fault handler checks a Ring 3 write to
the stack guard, validates the fault frame, and redirects to the diagnostic
exit trampoline; a subsequent valid entry is tested in the same address space.
It runs only on the BSP before AP startup with interrupts disabled and is
removed afterward; it is not general user-fault handling. Each diagnostic runs
twice and the test gates are removed afterward. This is not a process launcher,
general fault handling, or a production process syscall entry point. The
Ring 3 probe verifies `Process.Self` returns `NotFound` when no process owns
the active address space.
The BSP seals the shared IDT after the diagnostics and before AP startup;
subsequent descriptor updates through the IDT API are rejected. The opt-in
test checks that both diagnostic gates are absent and sealed updates fail.
This is an API restriction, not hardware write protection. The handler
registry is separate and is not made immutable or SMP-safe by this seal. The
diagnostic state remains BSP-only and is not a concurrent process-entry path.
The BSP uses logical CPU index 0 and APs use distinct indices starting at 1,
independent of firmware processor IDs. Invalid topology or more than 255 APs
disables AP startup. The kernel-task scheduler updates each CPU's TSS entry
stack to the selected task's kernel stack and clears it when switching to idle.
The SMP self-test checks the loaded TSS before and after task resumption and
verifies that it was cleared on return to idle.
User-process scheduling and SMP-safe user-mode entry remain pending.
To run it, configure the build with `cmake -S . -B build -DCITADEL_RING3_SMOKE=ON`,
run `./build.sh`, then `python3 tools/ring3_qemu_smoke.py`. Disable the flag and
rebuild afterward for a normal image.

Later loader stages must resolve imports and relocations, build process context,
enforce manifest capabilities, and transfer control to the entry stub. They
must not treat a valid digest as a publisher signature.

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

`QK::App::buildContextPage` builds a bounded, single-page context from trusted
kernel-owned arguments, environment strings, and working directory. It emits
user-addressed, null-terminated pointer arrays and zero handles; it neither
maps the page nor grants capabilities. The caller supplies an aligned user
address and a separate writable 4 KiB buffer, and must keep inputs stable and
disjoint from that buffer. Oversized or invalid input leaves the buffer
unchanged. This initial one-page implementation is not an ABI size limit.

`QK::App::buildInitialStackPage` prepares a zeroed stack page with a return
address and an entry stack pointer aligned for the SysV calling convention,
including room for the 128-byte red zone. The caller chooses an aligned stack
top and must map the page writable and non-executable and the return address
executable. The builder does not map memory or provide an exit trampoline.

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

Required manifest fields:
- `appId`
- `version`
- `entry`
- `minPlatformVersion`
- `permissions`

Optional `signing` metadata is informational only and does not authenticate a
package. Since CAP0 v0.2 accepts only unsigned packages, a future launcher must
not grant signature-dependent trust or permissions based on this metadata.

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
- CAP0 v0.2 package validation does not grant capabilities; manifest
  authorization and runtime capability tokens are pending.
- A future runtime and kernel must enforce granted tokens on protected operations.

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
4. Link an ELF64 x86-64 PIE that satisfies the CAP0 v0.2 payload contract
5. Package the ELF with `app.manifest.json` using `tools/cap_pack.py`
6. Signing is deferred; v0.2 packages are unsigned and must not be trusted by signature policy

Suggested CLI shape:
- `citlc build app.cl --target citadel-x64`
- `citlc run app.cl`
- `citlc package app.cl --manifest app.manifest.json`

## 12. MVP Compatibility Policy

- Platform v0.1 ABI is frozen for patch releases.
- New syscalls may be added in minor versions, never renumbered.
- Incompatible CAP format changes increment the format version.

## 13. MVP Implementation Order

1. CAP0 v0.2 ELF-container validation/packaging and restricted isolated ELF mapping (implemented); general process switching remains pending.
2. Process start ABI and `AppContext` handoff (tested with a diagnostic fixture; production launch remains pending).
3. FileSystem and Time syscall families.
4. Runtime adapters for `core.fs` and `core.time`.
5. Manifest permission checks (loader tokens and protected fs/process syscall checks implemented; signature trust remains pending).
6. UI family bring-up for windowed applications (capability-gated syscall scaffold implemented; object bridge pending).
7. Network and IPC families.

## 14. Open Questions

- Which signature format and trust policy should be defined before signed packages are accepted?
- Should UI be a separate permission from graphics surface access?
- Should FFI require explicit per-symbol capability annotations?
- Do we need a wasm-like sandbox target in parallel with native ABI?
