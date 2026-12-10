# Technical Debt (Reviewed 2026-10-15)

## P0 — Duplicate IPC Data Structures — DONE (2026-06-27)

ADR-0001 established the retirement of `SharedMemoryBlock` and the migration to the schema-driven `IPCDataBlock`.

| Legacy | Replacement | Status |
|---|---|---|
| `DataStruct.h` (305 lines) — `SharedMemoryBlock` | `IPCData.h` (214 lines) — `IPCDataBlock` | Migrated |

**Completed changes:**

- Windows `SharedMemoryManager` now uses `IPCDataBlock*` for shared-memory initialization, `MapViewOfFile`, and `WriteToSharedMemory`.
- `BuildWindowsIpcSchema` now derives field offsets from `IPCDataBlock` rather than `SharedMemoryBlock`.
- Data types were unified: `WCHAR` to `char`/`String`, `Float64` to `Float32`, and `Int32` to `UInt8`.
- macOS and Linux `WriteToSharedMemory` implementations were changed to stubs; these platforms use the direct `IPCServer` path where integrated.
- Redundant Wi-Fi and Bluetooth direct writes were removed from `main.cpp`.
- `IPCDataBlock` was extended with Wi-Fi band/generation, TPM, and swap-used/total fields.

**Legacy cleanup — verified 2026-10-14:**

`SharedMemoryBlock` has zero remaining references across the repository's `src` and `AvaloniaUI` trees. Its struct definition has been removed. This cleanup is complete and is no longer an outstanding task.

## P1 — `main.cpp` Layering — DONE (2026-08-08)

`main()` was reduced from approximately 1,080 lines to approximately 120 lines. It now primarily coordinates startup and shutdown, while individual stages are implemented as top-level static functions:

- `EnsureElevated()` — UAC elevation and restart.
- `InitCom()` — COM initialization, with fallback from multithreaded to single-threaded mode.
- `InitSharedMemoryAndIpc()` — shared-memory initialization and IPC server startup.
- `InitWmiManager()` — WMI manager creation and failure handling.
- `InitTemperatureBridge()` — temperature bridge initialization; failure is non-fatal.
- `InitHistoryLogger()` — SQLite history database path setup and initialization.
- `RunMonitoringLoop()` — the one-second monitoring loop, including collection, TUI updates, shared-memory writes, and history recording.

**Current `main()` flow:**

Bootstrap (SEH, console, and signal handling) → `--json` / `--mcp` dispatch → elevation → initialization sequence → TUI / USB / history setup → `RunMonitoringLoop()` → shutdown cleanup.

## P2 — Duplicated Logic Across Platform Entry Points

| File | Lines | Platform |
|---|---:|---|
| `main.cpp` | 2,139 (after layering work) | Windows |
| `main_mac.cpp` | 1,461 | macOS |
| `main_linux.cpp` | 735 | Linux |

Each platform entry point contains its own schema builder, formatting helpers, and signal handling. Some of this logic is duplicated across the three files.

### Schema Builder Audit

**Verified on 2026-10-14 by comparing fields individually:** there are only two schema builders. `main_linux.cpp` currently has none. The two implementations are:

- `main_mac.cpp:79` — `BuildIPCDataBlockSchema` (169-line function body).
- `main.cpp:636` — `BuildWindowsIpcSchema` (180-line function body).

**Platform-specific field differences:**

- Windows has eight additional `tpm/*` fields, plus the `letter` / `letterCount` fields inside a loop. macOS has no corresponding fields.
- Field ordering differs. The divergence begins at the fourth common field. This does not affect correctness because the consumer looks up offsets by field name (`IPCMemoryReader.FindField` → `field.Offset`), as established by ADR-0001.
- There are 26 differences in field-size declarations. macOS uses hard-coded numeric sizes, while Windows uses `sizeof(B::field)`. Eight entries were sampled and their current values matched. The remaining risk is on macOS: if the struct changes while a hard-coded size remains unchanged, the reader may silently truncate data using the old size.
- The APIs differ. macOS uses a set of typed lambdas (`addS`, `addU8`, `addF`, etc.); Windows uses a single `addField(name, offsetof, size, type)` helper, with `Float32` as the default type.

**Shared implementation details:**

- Both implementations use slots (`B::DiskSlot` / `B::NetSlot`) for dynamic sections, with `base + offsetof(...)` offset calculations.
- There were no differences in the `offsetof` expressions checked.
- Loop bounds are identical: `4 / 4 / 8 / 6 / 16`.

### Schema Field Count and Capacity

The field count is a compile-time constant determined by the hard-coded loop bounds, but it differs between platforms.

**Verified on 2026-10-15:**

- macOS: 211 fields.
- Windows: 295 fields after the per-core fields were grouped into `cpu/cores/json`.
- Before that grouping, Windows produced 326 fields, exceeding the 300-field limit by 26.
- The Avalonia client silently discarded the overflow fields. The discarded tail included `core/*` fields and the entire `system/*` section, including `core/count`. Consequently, the per-core section was not rendered at all.

The measurement method was to run `--debug` and inspect the log entry:

`IPC: schema published, N fields`

An earlier statement in this document claimed that both platforms were comfortably below 300 fields and that silent truncation was not currently possible. That statement was incorrect and has been superseded by the measurements above.

### Proposed Consolidation

The intended consolidation follows the precedent established by ADR-0005: merge `NamedPipeServer` and `IPCServer` into a single `IPCServer.cpp`, using file-level `#ifdef _WIN32` sections for platform-specific implementations while sharing common logic.

The same approach is proposed for the schema builders: one source file with platform-specific sections guarded at the file level.

**Important consolidation risk:**

`IPCDataBlock` is the same struct on both Windows and macOS. The `TpmSlot tpm` member also exists on macOS, although macOS does not populate it.

If the schema builders are merged without retaining platform guards, macOS may publish zero-valued `tpm/*` fields. The frontend could then display a false "TPM not present" reading. This is the same category of silent false reading that has caused problems in this project before.

Therefore:

- Platform guards must remain around `tpm/*` and `letter` / `letterCount` fields.
- Guards must be placed inside the relevant loops where necessary, not only around the entire loop.
- Replacing hard-coded sizes with `sizeof` is a behavior change because the C# reader uses the advertised size to determine string lengths.
- Of the 26 size differences, 18 have not yet been individually verified.

Do not combine the schema builders until these conditions have been addressed and the resulting field counts and values have been checked on both platforms.

## P3 — Two `SharedMemoryManager` Implementations

| File | Lines |
|---|---:|
| `SharedMemoryManager_Windows.cpp` | 477 |
| `SharedMemoryManager_macOS.cpp` | 350 |

The same shared-memory management concept has two platform-specific implementations: Windows API and POSIX shared memory.

This is not necessarily a candidate for immediate consolidation. The operating-system APIs differ substantially, and any shared abstraction should preserve the platform-specific lifecycle and error-handling behavior.

## P4 — Other Large Source Files

- `TemperatureWrapper.cpp` — approximately 1,464 lines; a potential candidate for splitting by sensor backend or platform.
- `IPCServer.cpp` — approximately 583 lines; contains two platform implementation blocks and multiple `#ifdef` sections, following the unified design in ADR-0005.

These are maintainability concerns, not evidence of functional defects. Refactoring should be driven by clear ownership boundaries and testability rather than line count alone.
