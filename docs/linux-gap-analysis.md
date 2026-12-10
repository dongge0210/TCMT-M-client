# Linux Implementation Gap Analysis

> Review basis: source tree and CMake configuration on the `dev` branch.
> This document distinguishes source-level implementation from build integration and runtime verification. It does not claim that the Linux target has passed a complete build or hardware test.

## P0 — Build and Integration Verification

| Area | Current observation | Required follow-up |
|---|---|---|
| Linux application build | Linux has a dedicated `main_linux.cpp` entry point and a CMake executable target | Run a clean Linux configure, compile, and link; record the actual result |
| ServerProbe linkage | `main_linux.cpp` includes `ServerProbe.h`; the Linux source list does not currently include the macOS-only `ServerProbe.cpp`, `HttpClient.cpp`, and `DeviceWebSocket.cpp` sources | Check whether Linux references these symbols and resolve any resulting link failure without implying server telemetry is integrated |
| Optional D-Bus | Linux Wi-Fi and Bluetooth sources use D-Bus conditionally | Verify both D-Bus-enabled and D-Bus-disabled builds |
| Wi-Fi source selection | Linux uses `WiFiInfo_linux.cpp`; `WiFiInfo_wlan.c` is the Windows WLAN implementation and `WiFiInfo.mm` is the macOS implementation | Keep platform source selection explicit in CMake |
| Bluetooth source selection | Linux uses `BluetoothInfo_linux.cpp` | Verify BlueZ-present and BlueZ-absent runtime behavior |

## P1 — Missing or Incomplete Platform Features

| Feature | Current status | Gap |
|---|---|---|
| IPC server | Linux POSIX-related implementation code exists, but Linux application-level server integration is pending | Add and verify Linux server lifecycle, shared-memory publication, and client interoperability before claiming IPC server support |
| Display information | No Linux display collector equivalent to macOS `DisplayInfo.mm` is currently present | Decide whether DRM/sysfs or another native interface is worth implementing |
| Battery health | Basic battery and AC information is available through `PowerInfo.cpp` and `/sys/class/power_supply` | A dedicated health/cycle-count feature is not equivalent to the macOS `BatteryHealth.mm` implementation |
| System event notifications | `SystemEventMonitor::Start()` reports Linux as unsupported | Consider an event-driven implementation only if it becomes a practical requirement |
| Server telemetry | Related server source files are currently included in the macOS CMake source list, not the Linux source list | Treat Linux Server Telemetry as not integrated until dependencies, source inclusion, and runtime behavior are verified |

## P2 — Lower-Priority Enhancements

| Feature | Possible interface | Notes |
|---|---|---|
| Ambient light and brightness | `/sys/class/backlight`, `/sys/bus/iio` | Hardware coverage varies substantially |
| Unified thermal pressure | `/sys/class/thermal/thermal_zone*` | Linux does not expose a universal equivalent of macOS thermal-state levels |
| Device-change events | udev or netlink | The current Linux event-monitor path is unsupported; polling or notifications must not be described as implemented parity |
| More complete CPU power | Intel/AMD powercap RAPL energy nodes | Access may require elevated privileges and is hardware-dependent |

## Current Capability Comparison

| Capability | Linux source implementation | Important limitation |
|---|---|---|
| CPU utilization | Present | Depends on procfs and supported kernel interfaces |
| CPU frequency | Present where cpufreq nodes exist | Not all systems expose the same nodes |
| Memory and swap | Present | Hardware inventory details may be unavailable |
| GPU | Present | Vendor/driver-dependent metric coverage |
| Disk capacity and I/O | Present | SMART health is conditional |
| Network RX/TX | Present | Depends on available interfaces |
| Wi-Fi | Present | NetworkManager D-Bus is preferred; procfs fallback is incomplete |
| Bluetooth | Present | BlueZ D-Bus is preferred; sysfs fallback provides adapter-level information |
| USB | Present | Depends on sysfs properties |
| Battery and AC | Present | Detailed battery health is limited |
| Temperature and fan | Present | Depends on hwmon and thermal-zone exposure |
| Process information | Present | Cross-user visibility may be restricted |
| Display information | Not implemented | No Linux display collector currently documented |
| System event notifications | Unsupported | Linux `SystemEventMonitor::Start()` returns unsupported |
| Application-level IPC server | Pending | Source-level POSIX code is not equivalent to integrated support |
| Server Telemetry | Not integrated | Not included in the Linux primary build source list |

## Verification Checklist

Before changing a feature's status to fully supported, verify all relevant layers:

1. The implementation exists in the source tree.
2. The relevant source file is included in the Linux CMake target.
3. A clean Linux build completes successfully.
4. The feature works on a physical Linux machine.
5. Missing drivers, services, optional libraries, and permissions produce graceful unavailable states.
6. The returned values are checked for correctness.

For the broader target scope, see [Linux Support Scope](./linux-support-scope.md). For the detailed collector interfaces, see [API Reference](./API.md).
