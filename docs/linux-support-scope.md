# Linux Support Scope — Phase 1

## Purpose

This document defines the intended scope and verification criteria for Linux support. It is a development plan, not a claim that every item below has been completed or validated.

Linux is a low-priority development target. Windows and macOS remain the primary development platforms. Linux changes should preserve graceful degradation when a device, driver, system service, optional library, or permission is unavailable.

## Phase 1 Goals

1. Make Linux a buildable and launchable TUI target.
2. Provide useful basic readings where the operating system exposes them:
   - CPU utilization and available frequency information.
   - Memory and swap.
   - Temperature and fan readings exposed through hwmon or thermal zones.
   - Disk capacity and I/O counters.
   - Network interfaces, throughput, and link speed.
   - Battery and AC power-supply state.
   - GPU information where DRM, hwmon, or vendor interfaces expose it.
   - Process information available through procfs.
3. Treat privileged or hardware-specific data as optional. CPU package power, SMART health, DMI properties, and some device details may be unavailable to an ordinary user.
4. Use NetworkManager and BlueZ through D-Bus when the relevant system services are available. Missing services must not prevent the main application from starting.
5. Establish repeatable build verification through Ubuntu CI. CI success and physical-device verification must be reported separately.

## Current Implementation Snapshot

The following describes source-level implementation observed in the repository. It does not certify a successful Linux build or physical-device validation.

| Area | Current source-level status | Important limitation |
|---|---|---|
| CPU | procfs and sysfs paths are implemented | Frequency and sensor availability depend on the kernel and hardware |
| Memory | procfs implementation is present | Some hardware details, such as DIMM type and speed, may be unavailable |
| Temperature and fans | thermal-zone and hwmon paths are present | Depends on exposed sensor drivers and permissions |
| GPU | DRM/sysfs, hwmon, and optional NVML paths are present | Metrics vary by vendor and driver |
| Storage | disk statistics, mount information, and capacity paths are present | SMART and temperature data are device- and permission-dependent |
| Network | interface and throughput paths are present | Link-speed support depends on the driver |
| Wi-Fi | NetworkManager D-Bus path with procfs fallback is present | D-Bus support is optional; fallback data is incomplete |
| Bluetooth | BlueZ D-Bus path with sysfs adapter fallback is present | The sysfs fallback cannot enumerate a complete device list |
| USB | sysfs enumeration is present | Exposed properties vary by device |
| Battery and AC | power-supply sysfs path is present | Battery health details are not equivalent to the macOS-specific implementation |
| Processes | procfs-based process collection is present | Access to other users' process details may be restricted |
| Display | No equivalent Linux display collector is currently documented | Display information remains outside the current implementation scope |
| System event notifications | Linux event-monitor startup is unsupported | Do not assume parity with Windows or macOS notifications |
| IPC server integration | Application-level Linux integration remains pending | POSIX implementation code does not establish application integration |
| Server telemetry | Not integrated into the primary Linux build | Related source files are not included in the Linux source list |

## Optional Dependencies and Permissions

- libdbus-1 is optional. When available at build time, it enables the NetworkManager and BlueZ D-Bus paths.
- NVML is loaded at runtime when available; it is not a mandatory compile-time dependency.
- RAPL energy nodes under `/sys/class/powercap` may require elevated permissions.
- SMART access may require root privileges or suitable capabilities.
- DMI and some device properties may be restricted by distribution-specific permissions or kernel configuration.
- Missing readings must be represented as unavailable. Do not substitute fabricated zero values for failed reads.

## Non-Goals for Phase 1

- Linux shared-memory publication and Avalonia UI integration.
- A privileged helper, systemd service, or udev-rule installer.
- Complete parity with macOS-specific AppleSMC, IOReport, or Apple battery interfaces.
- Intel integrated-GPU power telemetry beyond what standard interfaces expose.
- Cross-user process details when permissions deny access.
- Active Wi-Fi scanning.
- Support guarantees for non-systemd distributions or unusual container permission models.

## Build and Verification

The intended build environment is a current Ubuntu LTS release with a C++20-capable GCC or Clang toolchain.

Basic dependencies include:

- CMake 3.20 or newer.
- GCC or Clang with C++20 support.
- make.
- pkg-config.
- ncurses development headers.
- Perl.
- Git.
- libdbus-1-dev for testing the optional D-Bus-enabled path.

A Linux build should be verified with the repository's current CMake options and source list. Do not treat a successful configure step as a successful compile or link.

Suggested verification sequence:

1. Configure the Linux target using the supported Linux CMake option.
2. Build the complete TCMT-M target.
3. Launch the TUI.
4. Run `--json` and validate the snapshot.
5. Run `--mcp` and verify the stdio protocol.
6. Test with optional services absent, including NetworkManager and BlueZ.
7. Test on systems without a battery, discrete GPU, or hwmon sensors.
8. Confirm that unavailable readings remain unavailable rather than appearing as zero.

CI results, local build results, and physical-device results should be recorded independently.

## Implementation Constraints

- Use C++20 and follow the existing naming and logging conventions.
- Keep D-Bus and NVML optional.
- Do not change Windows or macOS behavior while implementing Linux-specific paths.
- Collection functions must have failure paths and return unavailable/false values rather than propagating exceptions into the main loop.
- Avoid high-frequency INFO logging for repeated sensor failures.
- Keep platform-specific code in the owning module's Linux branch or dedicated Linux source file.
- Shared read-only sysfs/procfs helpers belong in `src/core/Utils/Sysfs.h`.

## Related Documentation

- [API Reference](./API.md)
- [Linux Gap Analysis](./linux-gap-analysis.md)
- [Technical Debt](./tech-debt.md)
