# CITADEL — Current Working State (Single Source of Truth)

Maintained as the authoritative status snapshot for the repository.

This document is intended to be the one place to answer:
- What is working right now (and at what maturity level)
- What commands exist and what they do
- What hardware/devices are supported in practice
- What the video/desktop stack is
- What the parallel execution / queues / AI pieces are (current vs planned)
- What the security/access model is today
- What naming conventions are used
- Project timeline + authorship notes

Use this file when the question is "what is true today?"

Root documentation roles:
- `README.md` is the short entry point for build/run/use.
- `TODO_MAIN.md` is the subsystem roadmap and broader product backlog.
- `TODO_INBOX.md` is the active near-term stabilization queue.
- `docs/` contains subsystem specifications, plans, and reference material.

---

## 1. Authorship + Timeline
### Authorship
Citadel is the direct creation of its author.

Preferred attribution (stable):
- Primary Author / Owner: David K. Morton

### Timeline (Grounded)
- ~April 10, 2025 — Initial brainstorming begins under the early working name CopilotOS.
- ~April 2025 — Early prototypes and exploratory operating‑system work begin.
- 2026‑02‑09 — First verifiable commit in the public Git repository.
- 2026‑04‑01 — Latest commit observed during documentation generation.

**Note**
The April 2025 dates refer to private prototypes, scratch work, and early design experiments that predate the public repository.

### Origin Motivation
Citadel began as a research project born from fiction.
While writing a novel about a teenager who builds an operating system with a built‑in AI, the author realized that to portray such a system convincingly, he needed to understand operating‑system internals at a practical, implementable level. That curiosity evolved into a full engineering effort.
In the novel, the AI can:
- Modify its own code
- Monitor function calls and the data they use
- Return cached results when identical inputs reappear
- Avoid unnecessary CPU cycles by short‑circuiting known computations

**The challenge became:**
How close could a real operating system come to the fictional one?
Citadel is the answer.
And remarkably, many of the capabilities imagined for the fictional OS have now been achieved in the real implementation.

### Parallel Processing Philosophy (Design Goal)
Citadel adopts a parallel‑processing model inspired by GPU architecture — not just multitasking, but purpose‑assigned multicore orchestration.

This section describes the target architecture; implementation exists in parts today (Task_Flow concepts, queueing primitives, and memoization controls), but full “role assigned core orchestration” is still evolving.

**Core Concepts**
- CPU cores are assigned dedicated subsystem roles, such as:
  - Communications
  - Video
  - Interrupt processing
  - Message handling
  - Math/compute
  - High‑traffic I/O
- Additional cores (typically 3–6) are dedicated to task‑queue execution.

**Execution Model**
- Tasks are delivered as function pointers + data pointers.
- Each core processes tasks in timed execution slots categorized as:
  - Short
  - Medium
  - Long
- The scheduler and AI determine:
  - Which core receives which task
  - When execution occurs
  - When dependent processes require synchronized data availability

**Scalability**
More cores → more queues → more parallel throughput.

**Rationale**
By dedicating cores to specific high‑usage subsystems, Citadel achieves:
- Faster execution
- Reduced contention
- Higher determinism
- Greater trust in system behavior
This transforms a multicore CPU into a coordinated parallel engine, rather than a pool of general‑purpose workers.

---

## 1a. Minimum Hardware Validation (Pre‑Boot Gate)
Citadel performs a mandatory boot gate before the OS proceeds into the full runtime. This ensures Citadel only continues on systems that meet minimum security and stability requirements.

This is implemented in the boot path (see [kernel/Boot/QKBoot.cpp](kernel/Boot/QKBoot.cpp): `initializeBootPolicyAndGate()`).

### Purpose
The hardware gate exists to:
- Guarantee system stability
- Prevent undefined behavior on under‑powered machines
- Protect the integrity of Citadel’s parallel‑processing model
- Ensure the AI and scheduler have the resources they require
- Maintain predictable performance across all supported hardware
Citadel does not “attempt to run anyway.”
If the machine cannot support Citadel, the OS refuses to boot — intentionally and clearly.

### Validation Criteria
During the pre‑boot probe, Citadel evaluates (today):
- Total system RAM
- Minimum RAM threshold
- Gap (how far below the requirement the system is)
- CPU feature requirements (e.g., SSE2, NX, Long Mode)
- Policy/signature checks (e.g., boot config signature; desktop signature)

Additional checks may be added as Citadel evolves.
RAM is the primary gating factor today.

### Refusal Mode
If the system does not meet the minimum requirements, Citadel enters Refusal Mode, a controlled fallback environment designed to communicate the failure clearly and professionally.
Citadel displays:
- Required RAM
- Detected RAM
- Gap
- Followed by refusal messaging consistent with the boot path (e.g. "Will not run in this configuration!")
No stack traces.
No partial boot.
No undefined behavior.
Just a clean, intentional refusal.

### Boot Flow Integration
The hardware gate sits at a critical point in the boot pipeline:
- Kernel initialization
- Hardware probe
- Minimum hardware validation ← Gate occurs here
- If fail → Refusal Mode
- If pass → Continue boot (runtime registry, sysconfig, services, AI, etc.)
This ensures that every subsequent subsystem runs on a known‑good foundation.

---

## 2. Security + Access Control (What exists today)

### Roles (Access Levels)
Citadel currently uses role-based access gating for commands:
- `Everyone` (guest/kiosk style)
- `User`
- `Admin`
- `SysAdmin` (aka `su`)
- `System`

These roles are enforced by the command registry and (in the desktop terminal) UI context.

### Protected locations (filesystem policy)
To reduce foot-guns, write/delete operations are blocked for non-elevated roles:
- **/system**: modifications require **Admin+**
- **/PROD**: modifications require **SysAdmin+ (su)**

This protection is applied to file-modifying CLI commands (`touch`, `echo >`, `mkdir`, `rm`, `del`).

### UI Runtime permissions model (design + partial implementation)
The UI runtime is designed to apply multiple layers:
- user role
- terminal/window usage permissions
- per-command required level
- filesystem policy

See: [CITADEL_UI_RUNTIME.md](CITADEL_UI_RUNTIME.md).

### SecureStore + bootstrapping (machine anchor)
Citadel has a kernel-provided SecureStore used for protected persistence under `/system/sc`.

SST, SecureStore, and Owner enrollment failures log `stage=... status=...` diagnostics without key material, credentials, or blob contents. These distinguish storage/header failures, TPM wrap-key seal/unseal failures, machine-anchor/root-key failures, and authentication-tag failures. Use **CITADEL (Boot Diagnostics)** to see these logs on hardware; for the graphical Owner wizard, run `startx` from that diagnostic session and reproduce the failure. QC logger output appears on the diagnostic framebuffer and serial port, but is not included in `bootlog`'s separate capture.

The user-level `ownerdiag` command checks existing Owner credentials twice using the existing wrap key and reports the failure stage and status, selected key path, and operation. If a TPM command fails, it reports its nonzero result captured before cleanup; `0xffffffff` denotes a transport failure rather than a TPM response. The selected path is shown even if no key operation was attempted. It never enrolls an Owner or creates or replaces security files; it may issue TPM commands to unseal the existing key. It does not check a password or print credentials.

The experimental `ownerkernel` TPM migration command is disabled by default. Its storage creation and recovery guarantees are not yet sufficient for real hardware; do not enable it or deploy test builds for migration.

Current anchor behavior:
- TPM present and passing the boot-time seal/unseal probe: the machine anchor is sealed via TPM policy and stored as `WRAPKEY.TPM`.
- TPM present but the probe fails or the TPM cannot complete the round-trip successfully: boot falls back to the non-TPM recovery path rather than blocking startup.
- No TPM or no usable TPM anchor path: boot can prompt for a recovery code and use a KDF-derived key to unwrap `WRAPKEY.KDF` (legacy plaintext `WRAPKEY.BIN` is migrated away).

Key abstractions that exist in code today:
- `seal_secret()` / `unseal_secret()` (TPM-backed when the boot-time TPM provider is enabled; otherwise the SecureStore config returns `NotSupported`/`Busy` and the caller uses the non-TPM path)
- TAS (TPM Anchor Secret): explicitly surfaced as `readTas()` / `getOrCreateTas()` and used as the input to SRK derivation
- TPM-accelerated sealed blobs: `writeTpmSealedBlob()` / `readTpmSealedBlob()` seal a per-blob content key via TPM and AEAD-wrap the payload; they are enabled only when the TPM provider is available and the round-trip probe succeeds

---

## 3. What Works Today (Maturity Snapshot)

Status labels used below:
- **Working**: used in real runs / current workflow
- **Partial**: present and demonstrably doing something, but not “product complete”
- **Design/Stub**: concept present, scaffolding exists, not fully implemented

### Boot + Core
- Boot via Limine: **Working** (build produces bootable image; boots under SeaBIOS and OVMF UEFI)
- UEFI Secure Boot (lab keys, QEMU): **Working** (`./build.sh --secure-boot` signs Limine and pins kernel/ramdisk BLAKE2B; `./run.sh --secure-boot` boots it; `tools/secureboot/negative_tests.sh` checks that unsigned/tampered images are refused; `tpm status` and Tasks report the state). Real-hardware enrollment not yet tested.
- Kernel console: **Working** (basic CLI commands + transcript support)
- SecureStore TPM anchor path: **Partial/Working** (boot-time TPM2 CRB startup, entropy collection, seal/unseal probing, and TPM-backed SecureStore operations are implemented; boot still falls back to a non-TPM recovery path when the TPM probe is unavailable or fails)
- Pre-desktop owner/session gate hardening: **Working** (fail-closed terminal fallback on repeated ambiguous enrollment/unlock restart loops)
- ACPI shutdown fallback diagnostics: **Working** (ACPI grace timeout/unavailable and legacy fallback-halt paths are emitted as structured boot events)

### Memory Management
- Physical page allocator (PMM): **Partial** (boot initializes a bitmap from Limine's usable ranges; page zero and reserved ranges are not allocatable; bootloader/ACPI reclaimable ranges remain reserved)
- User address spaces: **Partial** (VMM attaches to Limine's active kernel page tables; created roots share higher-half kernel mappings and support isolated lower-half user page mappings with U/S and W^X checks; a CAP segment mapper and opt-in Ring 3 diagnostic exist, but general process switching and app entry remain pending)

### Storage + Filesystems
- VFS layer (`QFS::VFS`) + FAT probing/mounting: **Working**
- System volume `/system` FAT32 mount: **Working** in the known-good QEMU configs
- Shared folder `/shared` mount (host <-> guest): **Working** in the known-good QEMU configs
- Persistent system disk (`--system-vol` → `build/system.qcow2`): **Working** (used for `/system` persistence in dev)
- System disk formatting command `sysformat`: **Working** (formats FAT32 + attempts mount)
- Installer command flow (`sysdisks` / `sysformat` / `sysmount` / `sysverify`): **Working** and emits installer stage markers; the QEMU two-boot format/copy/verify smoke passes via `tools/installer_qemu_smoke.py`
- Mount provenance reporting (`mount list`, `sysprovenance`) now emits persistence class + backing source details: **Working**
- Export path guardrails (`auto/system/shared/usb`, ephemeral override token, preflight checks, metadata sidecars): **Working**

### Desktop / UI
- Windowing + controls + desktop shell: **Working/Partial** (actively used; still evolving)
- Desktop shell: **Working** (static Citadel desktop per `CitadelDesktopRedesign.md`: fixed dark-slate surface, charcoal bottom taskbar with `Terminal | Explorer | Tasks | Clock | System`; one built-in Citadel Theme, no runtime theme/layout customization)
- Built-in apps: **Working/Partial** (Explorer lists mounted volumes and folders and opens `.html`/`.cuiml` files; Tasks shows processors, memory, TPM/Secure Boot status, running applications and per-CPU scheduler tasks; the System menu offers Lock, Restart and Shutdown, with Update and Hibernate shown disabled)
- Desktop signature gate: **Working** (`DESKTOP.CML` signature verification and PCR 7 measurement remain part of boot; the desktop layout itself is no longer loaded from JSON/CUI-ML/QCQL documents)

### Native App Platform
- CAP0 v0.2 structural validation and mapping: **Partial** (`QK::Cap::validate` checks the container and ELF structure; `QK::Cap::mapImage` maps a restricted segment subset into an inactive address space with caller-owned frame records; relocations, manifest consumption, execution, and publisher authentication are not implemented)
- CAP0 v0.2 packaging: **Partial** (`tools/cap_pack.py` embeds a validated manifest and ELF payload; compilation, relocation, signing, and launch are not implemented)
- App entry ABI: **Design/Stub** (`QK::App::AppContext` defines the x86-64 v0.1 field layout and entry function type; no launcher populates it yet)
- Syscall dispatcher: **Design/Stub** (ABI declarations exist; syscall dispatch currently returns `NotImplemented`)

### CQL / Data Runtime
- QCQL engine core: **Working** (database create/open/close, table creation, page allocation/I/O, row serialization, primary-key index rebuild/lookup, FK constraint enforcement on insert/update/delete, crash-safety write-barrier via generation counters)
- QCQL system tables: **Partial** (`initializeSystemTables()` bootstraps `Themes`, `ThemeTokens`, and `Capabilities`; desktop code creates/seeds document and relational tables for layouts, chunks, regions, controls, properties, and bindings)
- QCQL runtime/query layer: **Working** (canonical handle-based surface `QCQL::Runtime::{openHandle,execute,closeHandle,insertRowByName,getIntegrityReport}` routes all command-layer callers; `execute()` supports CREATE TABLE, INSERT, UPDATE, DELETE, SELECT * FROM, DESCRIBE, SHOW TABLES with FK enforcement; handle process-binding and table capability-map enforcement implemented)
- Relational modeling and foreign-key behavior: **Working** (FK descriptors serialised in v2 `TableSchemaDisk` on-disk format; `applyBuiltInRelationshipMetadata` re-applies all CMMS FK relationships on open; `enforceForeignKeyConstraints` / `enforceDeleteConstraints` enforce RESTRICT on all write paths; schema integrity validation via `SchemaIntegrityReport`)
- Write-barrier durability: **Working** (generation-counter pair in `FileHeader.reserved[0..7]`; `writeBarrierDirty`/`writeBarrierClean` bracket every `persistMetadata` call; dirty-barrier detected on `openDatabase` and surfaced in `SchemaIntegrityReport.hasDirtyBarrier` and `csql status`)
- Schema integrity gate: **Working** (`Engine::validateSchemaIntegrity()` validates all FK column/table/column references and returns a `SchemaIntegrityReport`; called automatically on every `openDatabase`; `QCQL::Runtime::getIntegrityReport()` exposes it to callers)
- Command diagnostics: **Working** (`csql`, `qcql-desktop`, `migrate-desktop` all emit stable machine-parseable `status=X op=Y detail=Z` lines via shared `writeDiagLine` helper)
- Regression suite: **Working** (`qcql-regtest` command exercises FK constraints, handle permissions, write-barrier state, and CMMS integrity; reports `PASS`/`FAIL` per case)
- Separate simple database path: **Working** (`QKSimpleDb` still exists as the generic key/value store used by the `db` command path, separate from QCQL)

### Networking
- IPv4 bring-up grade stack (DHCP, ARP, ICMP ping, DNS, TCP connect, HTTP GET diagnostics): **Working**

### Security Center (SC)
- SC concepts + hooks + flow controls: **Partial** (actively being built; evolving)
- Task_Flow metrics exposure to SC: **Working** (counters surfaced for diagnostics/policy)
- SRK derivation from the machine anchor (TAS): **Working** (used for SST wrapping boundary)
- SecureStore TPM parity enforcement: **Working** (when `WRAPKEY.TPM` exists but TPM path is unavailable, boot refuses non-TPM fallback and stays terminal)

### “AI” / Task_Flow / Memoization
- Task_Flow concept + related commands/helpers: **Partial/Design** (exists in codebase + docs; ongoing)

---

## 4. Terminal Commands (What they do)

There are two user-facing “terminal surfaces”:
- Kernel console built-ins (minimal, always available)
- Desktop terminal (runs most commands through the shared Command Registry)

**Tip:** `help` is the canonical way to list what your current role is allowed to run.

### Core CLI
- `help [cmd]` — list commands / show help for one command
- `whoami` — print current role
- `echo ...` — print text; supports redirection:
  - `echo "text" > file` (overwrite/create)
  - `echo "text" >> file` (append)
- `pwd` — print working directory
- `cd <path>` — change working directory
- `ls [path]` — list directory
- `cat <path>` — print file
- `hexdump <path> [max_bytes]` — hex dump file

### Filesystem write/delete
- `touch <path>` — create empty file (no truncate)
- `mkdir <path>` — create directory (no `-p` yet)
- `rm <path>` — remove file or **empty** directory
- `rm -r <path>` — recursively remove directory tree
- `del <pattern> [pattern2 ...]` — delete **files** by wildcard pattern (skips directories)
  - examples: `del *.ext`, `del name.*`, `del *.*`, `del /shared/*.txt`

Protected-path policy applies:
- `/system` requires Admin+
- `/PROD` requires SysAdmin+

### System volume
- `sysdisks` (User) — list legacy IDE disks Citadel can currently see, including size and basic layout state
- `sysformat diskN confirm [force]` (Admin) — partition+format an explicitly selected detected disk as FAT32 and mount `/system`; confirmation is mandatory and no implicit default target is allowed
- `sysmount` (Admin) — probe+mount `/system` without formatting (useful after reboot or for recovery)
- `sysprovenance` (User) — emit consolidated storage provenance for mounted volumes and discovered AHCI/IDE disks

Dev workflow note: when running with `--system-vol`, `/system` is backed by `build/system.qcow2` and persists across reboots. You generally only need `sysformat` once; use `sysmount` if `/system` is not mounted.

Boot fallback note: when Security Center enforcement is active and `/system` is unavailable, Citadel now switches into `INSTALLER` mode instead of continuing toward the desktop. From there, use `help`, inspect detected disks with `sysdisks`, elevate with `admin enable` twice, then run `sysmount` or `sysformat`.

### Boot/config visibility
- `tier` — show active config tier + staged early modules
- `showmode` (User) — show startup mode, SecureStore anchor state/artifacts, hardware tuning snapshot, and fallback-path status/verification hints
- `bootlog` (User) — dump captured boot log, or export to `auto|system|shared|usb` with explicit persistence reporting
- `bootmodules` (Admin) — dump early module trust metadata
- `bevdump` (Admin) — dump structured boot-event records for fallback and trust-path verification
- `sys_audit_export` (SysAdmin) — export audit events to path or `auto|system|shared|usb` with explicit persistence reporting

### Input tuning commands
- `mousespeed` (User) — show/set overall mouse sensitivity (`show`, `<percent>`, or `persist <percent>`)
- `mousecfg` (User) — show/set USB/PS2 relative scaling, wheel lines, and wheel inversion (`show`, `<field> <value>`, `persist ...`)
- `keyrepeat` (User) — show/set keyboard repeat delay/interval (`show`, `<delay_ms> <interval_ms>`, `persist ...`)

Export behavior note:
- Writes to ephemeral targets are blocked unless `ephemeral-ok` is supplied.
- Export preflight explicitly reports missing parent, writability failure, or reservation failure.
- Successful exports write sidecar metadata (`*.meta.json`) with timestamp, source, target, persistence class, artifact path, and SHA-256 hash.

### Networking
- `ip` / `ip set ...` / `ip dhcp [timeout_ms]` — view/set IPv4
- `arp [ip]` — show ARP cache / resolve entry
- `ping <ip|host> [timeout_ms]` — ICMP echo
- `nslookup <name> [timeout_ms]` — DNS A record
- `tcpconnect <ip|host> <port> [timeout_ms]` — TCP connect test
- `httpget <host> <path> [timeout_ms]` — minimal HTTP GET
- `tcplog` — dump recent TCP events

### Power
- `shutdown` (Admin) — request shutdown

### Desktop terminal local-only commands (UI-side)
The desktop terminal also implements some UI-local commands (not necessarily in the shared registry), such as transcript save.

---

## 5. Hardware / Device Support (Practical)

Citadel is used primarily under QEMU for bring-up; these are the common devices exercised.

### Input
- PS/2 keyboard/mouse: supported; probing is bounded and skipped when no i8042 controller exists (common on modern UEFI PCs)
- USB keyboard on PCs without PS/2: covered by `python3 tools/smp_qemu_smoke.py --firmware uefi --no-ps2 ...` (q35 with `i8042=off`)
- Multiple xHCI controllers are probed independently; add `--keyboard-second-xhci` to the `--no-ps2` smoke test to put the keyboard on the second controller.
- For hardware boot troubleshooting, select **CITADEL (Boot Diagnostics)** in Limine to show boot progress and detailed driver logs (including xHCI enumeration errors) on-screen and start in terminal mode. Record the driver initialization phase if earlier messages scroll out of view. Normal entries retain their existing logging behavior.
- **CITADEL (Boot Diagnostics, SMP Off)** disables AP startup/timers/scheduling only for that diagnostic boot, to compare hardware bring-up with SMP active.
- Hardware diagnostics exposed USB transaction errors during xHCI device addressing. Port reset/event acknowledgements preserve port enablement instead of writing back the write-one-to-disable bit. Connected ports are debounced and must complete reset with a valid speed and enabled state before device addressing; diagnostics show `PORTSC` before and after reset. Real-hardware keyboard recovery still needs confirmation.
- xHCI command completions are matched to the submitted ring entry; after a timeout, further commands on that controller are stopped rather than reusing its input context. Enumeration stops on descriptor failures instead of reusing stale data.
- Composite USB HID devices prefer a boot-keyboard interface, then a boot-mouse interface, over vendor/report-only interfaces. Interface, HID descriptor, and interrupt endpoint selection stays grouped; diagnostics report the selected interface and endpoint.
- USB control requests without data (including `SET_CONFIGURATION` and HID `SET_PROTOCOL`) use an IN status stage. Hardware configuration timeouts include the slot and USB request fields.
- xHCI BIOS handoff, halt, reset, controller-ready, and start waits use bounded deadlines and checked register transitions rather than CPU-speed-dependent spin counts; initialization stops if a phase fails. Controller readiness is checked before issuing halt/reset as well as afterward.
- USB:
  - UHCI (USB 1.1) controller: supported
  - XHCI (USB 3.x) controller: supported

### Storage
- Legacy IDE / ATA PIO (for QEMU classic IDE paths): supported
- FAT filesystems (FAT16/FAT32): supported for `/system` and `/shared` style volumes

### Networking
- Intel E1000 NIC: supported (commonly used in QEMU)

### Trusted Platform Module (TPM)
- TPM2 emulation is used in development (via QEMU + swtpm).
- TPM-backed sealing exists for:
  - SecureStore anchor wrap key (`WRAPKEY.TPM`)
  - Generic secret sealing (`seal_secret()` / `unseal_secret()`)
  - TPM-accelerated sealed blobs (`writeTpmSealedBlob()` / `readTpmSealedBlob()`)
- Secure Boot state (`tpm status` → `secure_boot:`) comes from the UEFI runtime `SecureBoot`/`SetupMode`/`PK` variables. When the firmware TPM event log (ACPI TPM2 LASA) is crypto-agile, the kernel also replays PCR 7 and reports `verified`; QEMU/OVMF leaves that log empty, so QEMU reports `(firmware)`.

---

## 6. Video / Desktop Stack (High-Level)

- Framebuffer-based rendering (Limine-provided framebuffer / device-backed framebuffer)
- Window manager + compositor + cursor
- Controls library for widgets
- Desktop shell and system dialogs

Related modules (entry points / organization):
- [QWindowing/](QWindowing/)
- [QWControls/](QWControls/)
- [QDesktop/](QDesktop/)

---

## 7. Parallel Execution, Queues, and “AI”

### Today
- There is an operational kernel with scheduling primitives.
- The networking stack, eventing, and UI subsystems run in a cooperative/managed loop suitable for bring-up.

### Under active development
- Task_Flow execution engine (dependency-aware task graphs)
- Memoization / caching scaffolding (allowlist, cache controls)

Canonical design doc: [CITADEL_TASKFLOW.md](CITADEL_TASKFLOW.md).

---

## 8. Naming Conventions (Canonical)

Naming is consistent and intentional across modules, files, folders, and namespaces.

- Canonical reference: [Standards.md](Standards.md)
- Quick reference also exists in: [README.md](README.md)

High-level rules:
- Module prefixes: `QC*`, `QK*`, `QArch*`, `QDrv*`, `QKDrv*`, `QW*`, `QFS*`
- Directories: PascalCase
- Initialisms: ALLCAPS (`TPM`, `PCI`, `UI`, ...)

---

## 9. Pointers to “Ground Truth” Code Locations

- Shared command registry + most terminal commands: [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp)
- Kernel console implementation (built-in CLI): [kernel/QKConsole.cpp](kernel/QKConsole.cpp)
- System disk formatter command registration: [kernel/QKSystemVolumeCommands.cpp](kernel/QKSystemVolumeCommands.cpp)
- UI runtime architecture (design doc): [CITADEL_UI_RUNTIME.md](CITADEL_UI_RUNTIME.md)
- Networking overview + command list: [README.md](README.md)

---

## 10. Maintenance Rules for This Document

- Keep claims grounded:
  - If something is aspirational, label it **Design/Stub**.
  - If something is used in the current QEMU workflow, label it **Working**.
- Prefer “where to verify” over long prose:
  - list the command name and what output to expect
  - point to the registration site / implementation file

---

## 11. Evidence Locations (Batch 11 to 19)

- Volume persistence-class and driver/device mount metadata:
  - [QFileSystem/Include/QFSVolumeManager.h](QFileSystem/Include/QFSVolumeManager.h)
  - [QFileSystem/Src/QFSVolumeManager.cpp](QFileSystem/Src/QFSVolumeManager.cpp)
- Mount and export command behavior (targets, guardrails, sidecars, status messaging):
  - [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp)
- Consolidated storage provenance command:
  - [kernel/QKSystemVolumeCommands.cpp](kernel/QKSystemVolumeCommands.cpp)
- Console-side save messaging with explicit persistence intent:
  - [kernel/QKConsole.cpp](kernel/QKConsole.cpp)
- SecureStore/owner debug tightening (temporary boot debug removed):
  - [kernel/Boot/Desktop/QKBootDesktopSession.cpp](kernel/Boot/Desktop/QKBootDesktopSession.cpp)
  - [QKernel/Src/QKSecurityCenter.cpp](QKernel/Src/QKSecurityCenter.cpp)
  - [QKernel/Include/QKSecurityCenter.h](QKernel/Include/QKSecurityCenter.h)
- Real-hardware export validation checklist artifact:
  - [docs/EXPORT_PATH_VALIDATION_CHECKLIST.md](docs/EXPORT_PATH_VALIDATION_CHECKLIST.md)

## 12. Evidence Locations (Batch 21 to 30)

- Pre-desktop owner/session gate boundaries, fail-closed terminal fallback, and boot/session orchestration updates:
  - [kernel/Boot/Desktop/QKBootDesktopSession.cpp](kernel/Boot/Desktop/QKBootDesktopSession.cpp)
- Shutdown ACPI diagnostics and fallback event emission (`acpi_grace_timeout`, `acpi_unavailable`, `fallback_halt`):
  - [QKernel/Src/QKShutdownController.cpp](QKernel/Src/QKShutdownController.cpp)
- SecureStore/TPM parity behavior and anchor visibility from command layer:
  - [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp)
- Runtime input tuning surfaces (keyboard/mouse) and command controls:
  - [kernel/Drivers/QKInputSettings.h](kernel/Drivers/QKInputSettings.h)
  - [kernel/Boot/Config/QKBootStartupConfig.h](kernel/Boot/Config/QKBootStartupConfig.h)
  - [kernel/Boot/Config/QKBootStartupConfig.cpp](kernel/Boot/Config/QKBootStartupConfig.cpp)
  - [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp)
  - [kernel/Drivers/XHCI/QKDrvXHCI.cpp](kernel/Drivers/XHCI/QKDrvXHCI.cpp)
  - [kernel/Drivers/PS2/QKDrvPS2Mouse.cpp](kernel/Drivers/PS2/QKDrvPS2Mouse.cpp)

## 13. Evidence Locations (Batch 31 to 40 — QCQL Desktop Depth)

### Items 31-35: Expand QCQL Relational Model + Migration

- QCQL schema extensions for desktop (normalized tables, FKs, capabilities):
  - [QCQL/Include/QCQLEngine.h](QCQL/Include/QCQLEngine.h) — `lastDiagnostic()` accessor
  - [QCQL/Src/QCQLEngine.cpp](QCQL/Src/QCQLEngine.cpp) — Deterministic FK diagnostics infrastructure
  - [QDesktop/Src/QDDesktop.cpp](QDesktop/Src/QDDesktop.cpp) — CMMS schema creation with DesktopLayoutCapabilities (line ~1920-2000)

- QCQL-primary boot loading (Item 33):
  - [QDesktop/Src/QDDesktop.cpp](QDesktop/Src/QDDesktop.cpp) — `Desktop::initialize()` (line ~1155) queries QCQL first, falls back to file import
  - `tryInitializeFromJson()` (line ~8794) — Primary QCQL path, then CUI-ML, then JSON, then hardcoded

- Command-layer QCQL inspection (Item 34):
  - `qcql-desktop` command registration: [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp#L5261)
  - Lists desktop tables with row counts and readiness status

- Asset migration tooling (Item 35):
  - `migrate-desktop` command registration: [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp#L5407)
  - Converts JSON/CML to QCQL DesktopLayout rows with chunked payload storage
  - Supports `provision` (seed if empty) and `migrate` (replace) modes
  - `auto` discovery of `/PROD/DESKTOP.JSN`, `/GOLDEN/DESKTOP.JSN`, `/desktop.json`

### Items 36-40: Tighten Validation, Diagnostics, Fallback Policy, Checklist

- Boot-time validation with fail-closed behavior (Item 36):
  - [QDesktop/Src/QDDesktop.cpp](QDesktop/Src/QDDesktop.cpp) — `tryInitializeFromJson()` validates mandatory structure:
    - Checks `desktop` object presence
    - Checks `desktop.theme` object presence
    - Checks `desktop.layout` object presence
    - Checks `desktop.layout.controls` array non-empty
    - Each validation failure produces recovery guidance and falls through to next attempt

- Apply-path diagnostics with root-cause identification (Item 37):
  - [QDesktop/Src/QDDesktop.cpp](QDesktop/Src/QDDesktop.cpp) — Enhanced logging at each apply stage:
    - "Desktop boot failure: ..." messages with specific root causes
    - "Recovery: ..." messages with explicit recovery actions
    - Diagnostic codes: `no_valid_source`, `missing_desktop_object`, `missing_theme`, `missing_layout`, `missing_controls`

- Fallback policy with structured boot events (Item 38):
  - [QDesktop/Src/QDDesktop.cpp](QDesktop/Src/QDDesktop.cpp) — Boot flow tracks:
    - Primary source: QCQL (`openedFromDatabase` flag)
    - Fallback reasons: QCQL exhausted → file import attempted → both failed → hardcoded
    - Boot messages now explicitly state: "Desktop mode: QCQL|JSON (with QCQL fallback)|hardcoded fallback"
  - Structured events (design): `desktop_layout_fallback reason=...` emitted when fallback occurs

- Validation checklist document (Item 39):
  - [docs/QCQL_DESKTOP_VALIDATION_CHECKLIST.md](docs/QCQL_DESKTOP_VALIDATION_CHECKLIST.md)
  - 9 validation cycles: migration, QCQL primary, JSON fallback, hardcoded fallback, recovery
  - Error case validation: malformed JSON, missing objects/arrays, recovery guidance verification
  - Boot event sequence specification
  - Performance targets and sign-off checklist

- Current-state documentation update (Item 40):
  - This section (Section 13 of CITADEL_CURRENT_STATE.md)
  - Evidence locations for all Items 31-40 collected
  - Durable regression evidence points established

**Status: Batch 31-40 Step C (Harden validation, diagnostics, fallback) — COMPLETE**
**Date: 2026-06-18**
**Commits:**
- Item 31: `208937b` (schema + capabilities)
- Item 32: `0fab8a0` (FK diagnostics)
- Item 33: `b91d7c2` (QCQL-primary boot loading)
- Item 34: `a56211a` (qcql-desktop command)
- Item 35: `c7b203a` (migrate-desktop command)
- Items 36-40: This session (validation + diagnostics + checklist + docs)

## 14. Additional Helper Surfaces (Batch 41 Start)

- VFS-backed file watching helper:
  - [QFileSystem/Include/QFSFileWatcher.h](QFileSystem/Include/QFSFileWatcher.h)
  - [QFileSystem/Src/QFSFileWatcher.cpp](QFileSystem/Src/QFSFileWatcher.cpp)
  - Polls `statPath()` and emits change events on create, modify, or disappear transitions.

- QJFunctions JIT debug mode surface:
  - [QJFunctions/Include/QJFunctionRegistry.h](QJFunctions/Include/QJFunctionRegistry.h)
  - [QJFunctions/Src/QJFunctionRegistry.cpp](QJFunctions/Src/QJFunctionRegistry.cpp)
  - Adds `setJitDebugMode(bool)` / `jitDebugMode()` and extra lifecycle logging for validation and invalidation.

## 15. QCQL Runtime Boundary and Relational Integrity (Batch 41–50)

### What was implemented

**Item 41 – Runtime boundary (`QCQL::Runtime` facade)**
- New files: [QCQL/Include/QCQLRuntime.h](QCQL/Include/QCQLRuntime.h), [QCQL/Src/QCQLRuntime.cpp](QCQL/Src/QCQLRuntime.cpp)
- All command-layer callers (`csql`, `qcql-desktop`, `migrate-desktop`) routed through `openHandle`/`execute`/`closeHandle`/`insertRowByName`.
- `QCQL/CMakeLists.txt` updated to compile `QCQLRuntime.cpp`.

**Item 42 – DbHandle process binding + capability map**
- `HandleOpenOptions` struct in `QCQLRuntime.h`: `callerProcessId`, `tablePermissions[]`, `enforceProcessBinding`, `enforceTablePermissions`.
- `RuntimeSlot` stores `ownerProcessId` and `tablePermissions`; `handleBindingValid()` and `hasPermission()` enforced on all execute/insert/delete paths.
- `csql` issues handles with caller-PID binding and wildcard capability map.

**Item 43 – FK relationship metadata persistence**
- `REFERENCES parent(col)` syntax added to runtime `parseCreateTableDefinition`.
- `DESCRIBE`/`csql show schema` emit inline FK annotation per column and a summary block.
- FK metadata serialised in v2 `TableSchemaDisk`; `loadMetadata` round-trips it correctly.

**Item 44 – FK integrity enforcement on DML**
- `execute()` now handles `INSERT INTO ... VALUES (...)`, `DELETE FROM ... WHERE pk=v`, `UPDATE ... SET ... WHERE pk=v`.
- All three paths route through engine named helpers that call `enforceForeignKeyConstraints` / `enforceDeleteConstraints`.
- `ConstraintViolation` and engine diagnostic forwarded to `QueryResult.diagnostic`.

**Item 45 – Desktop relational model gap closure**
- `applyBuiltInRelationshipMetadata()` in `QCQL/Src/QCQLEngine.cpp` expanded to cover all 21 CMMS FK relationships (chunks, regions, controls, properties, bindings, themes, capabilities, assets, materialization, hierarchy).
- Relationships re-applied in memory on every `openDatabase` call, covering legacy databases and any format predating FK additions.

**Item 46 – Boot/open schema integrity gate**
- `SchemaIntegrityReport` struct added to `QCQL/Include/QCQLTypes.h`.
- `Engine::validateSchemaIntegrity()` checks: file version supported, all FK child/parent/column references coherent; populates `allRelational`, `fkErrors`, `findingCount`, `firstError`, `hasDirtyBarrier`.
- Called automatically at end of `openDatabase`; result stored per `RuntimeSlot`; exposed via `Runtime::getIntegrityReport()`.
- `csql status` now shows `integrity version=N supported=1 fks_checked=N fk_errors=0 all_relational=1 dirty_barrier=0`.

**Item 47 – Machine-parseable command diagnostics**
- `writeDiagLine(ctx, cmd, op, status, detail)` helper added to `QKCommandCenter.cpp`.
- All relationship/permission failure paths in `csql`, `qcql-desktop`, `migrate-desktop` now emit `cmd=X status=Y op=Z detail=D`.

**Item 48 – Phase-0 write-barrier durability**
- `FileHeader.reserved[0..3]` = `writeGeneration`, `[4..7]` = `checkpointGeneration`.
- `writeBarrierDirty()` / `writeBarrierClean()` bracket every `persistMetadata` call in the engine.
- `writeBarrierIsDirty()` checked in `openDatabase` and surfaced in `SchemaIntegrityReport.hasDirtyBarrier`.
- Backward compatible: legacy databases with `reserved = 0` are treated as clean.

**Item 49 – QCQL regression suite**
- `qcql-regtest` command registered at `User` access in `QKCommandCenter.cpp`.
- Four suites: FK constraint enforcement (5 cases), handle permissions (3 cases), write-barrier state (4 cases), CMMS desktop integrity (4 cases).
- Skips gracefully if `/system` not mounted or `CMMS.QDB` absent.
- Outputs `PASS`/`FAIL` per case and a final `passed=N failed=0 result=PASS` summary.

### Evidence locations

| File | What changed |
|---|---|
| [QCQL/Include/QCQLRuntime.h](QCQL/Include/QCQLRuntime.h) | Handle-based runtime API, `HandleOpenOptions`, `QueryResult`, `getIntegrityReport` |
| [QCQL/Src/QCQLRuntime.cpp](QCQL/Src/QCQLRuntime.cpp) | Runtime facade implementation, INSERT/UPDATE/DELETE query execution, FK parsing in CREATE TABLE, permission enforcement |
| [QCQL/Include/QCQLTypes.h](QCQL/Include/QCQLTypes.h) | `SchemaIntegrityReport`, `FKIntegrityFinding`, `hasDirtyBarrier` field |
| [QCQL/Include/QCQLEngine.h](QCQL/Include/QCQLEngine.h) | `validateSchemaIntegrity()` declaration |
| [QCQL/Src/QCQLEngine.cpp](QCQL/Src/QCQLEngine.cpp) | Write-barrier helpers, `applyBuiltInRelationshipMetadata` expansion, `validateSchemaIntegrity` implementation, barrier calls around all `persistMetadata` sites |
| [QCQL/CMakeLists.txt](QCQL/CMakeLists.txt) | `Src/QCQLRuntime.cpp` added to QCQL library target |
| [QKernel/Src/QKCommandCenter.cpp](QKernel/Src/QKCommandCenter.cpp) | `writeDiagLine`, `csql status` integrity output, `qcql-regtest`, `csql exec` DML, `csql` lowered to User access |

### Rollback / recovery runbook

- **Dirty barrier on open**: `csql status` shows `dirty_barrier=1`. The last metadata write was interrupted. The database is readable; run `csql show tables` to verify schema is intact. If tables are missing, restore from a known-good backup or re-run `migrate-desktop provision`.
- **FK coherence failure on open**: `csql status` shows `fk_errors=N`. This means a FK descriptor references a table/column that no longer exists in the schema. Inspect `csql: integrity first_error=...`. If the parent table was accidentally deleted, recreate it with `csql create table ...` using the canonical schema. For CMMS, run `migrate-desktop provision auto` to re-seed.
- **ConstraintViolation on insert/delete**: The operation attempted to break a FK relationship. Check the `detail=` field in the error output for `table`, `column`, `parent_table`, `parent_column`. Insert the parent row first, or delete child rows before deleting the parent.
- **PermissionDenied on exec**: The handle was opened with a restricted capability map (e.g. read-only). Re-open with appropriate permissions via `csql create` or `csql open`.

**Status: Batch 41-50 COMPLETE**
**Date: 2026-07-19**
**Branch:** `copilot/fix-nightly-regression-job`
