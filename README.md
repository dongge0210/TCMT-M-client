# TCMT-M

[简体中文](README.zh-CN.md)

**Cross-platform Telemetry and Monitoring Toolkit**

TCMT-M is a cross-platform system telemetry and hardware monitoring toolkit written in C++20. It provides system monitoring capabilities through a Terminal User Interface (TUI), structured JSON output, and a Model Context Protocol (MCP) interface.

The project focuses on collecting and presenting system and hardware information through platform-specific implementations, with a shared architecture for data handling and multiple data consumers.

**Project Status:** ALPHA — `0.0.80`

---

## Overview

TCMT-M is designed to provide system-level telemetry across different operating systems while taking advantage of their respective native interfaces.

Rather than forcing every platform into an identical implementation, TCMT-M uses platform-specific collectors and interfaces where necessary.

The project currently focuses on:

- System and hardware monitoring.
- Interactive terminal-based monitoring.
- Structured JSON data output.
- Model Context Protocol (MCP) integration.
- Inter-process communication (IPC).
- Remote server telemetry.
- Experimental desktop frontend development.

Windows and macOS are the primary development targets. Linux support is at an earlier stage.

## Features

### System & Hardware Monitoring

TCMT-M collects system and hardware information using native operating system interfaces and platform-specific implementations.

Monitoring capabilities include:

- CPU information and utilization.
- Memory usage and system memory information.
- GPU information and utilization.
- Storage and disk health information.
- Network information.
- Temperature sensors.
- Battery and power information.
- Additional platform-specific hardware telemetry.

The availability and depth of individual metrics depend on the operating system, hardware, drivers, permissions, and data collection interfaces.

Not every metric is available on every platform.

### Terminal User Interface

The Terminal User Interface (TUI) is the primary interactive interface of TCMT-M.

It provides a terminal-based environment for viewing system information and monitoring hardware activity.

The TUI is designed around platform-specific data collection while maintaining a consistent overall monitoring experience.

### Structured JSON Output

TCMT-M supports JSON output through the `--json` command-line option.

```bash
TCMT-M --json
```

This mode produces a one-time system information snapshot.

It is intended for scripting, automation, and external data processing rather than continuous streaming.

The available fields may differ between platforms.

### Model Context Protocol (MCP)

TCMT-M provides an MCP interface using JSON-RPC 2.0 over standard input and standard output (stdio).

It allows compatible AI applications and MCP clients to retrieve system telemetry through exposed tools.

All builds expose the same tools; only the data behind them differs by platform.

- `get_cpu_status` - CPU model, core topology, usage percent, frequency, temperature
- `get_memory` - total, available and used memory in bytes
- `get_gpu_status` - GPU name, usage percent, memory and temperature
- `get_disk_health` - logical volumes plus physical disks and SMART health
- `get_battery_info` - charge, AC state, capacity, health, temperature, wattage
- `get_network_info` - adapters, link speed and throughput in bytes per second
- `get_temperatures` - every readable temperature sensor in degrees Celsius
- `get_system_info` - OS version, CPU model, core count, total memory
- `get_processes` - top processes by CPU or memory (`limit`, `sort`)
- `get_fans` - fan count, names and current RPM
- `get_system_overview` - one-call summary of CPU, memory, GPU, network, uptime and load

Every tool is read-only and annotated as such. Tools that need the running collector
report an error instead of returning zeroed data when the collector is not running.

The completeness of returned data depends on the active data collection path and platform implementation.

### Inter-Process Communication

TCMT-M includes a schema-driven IPC architecture for sharing monitoring data between processes.

The IPC design uses metadata describing data fields, types, sizes, and offsets, allowing clients to interpret shared telemetry without relying entirely on hard-coded memory layouts.

Current platform implementations:

| Platform | IPC Transport | Shared Memory |
|---|---|---|
| Windows | Named Pipe | Windows Shared Memory |
| macOS | Unix Domain Socket | POSIX Shared Memory |
| Linux | Partial implementation | POSIX implementation present; application-level integration pending |

IPC availability and integration depend on the platform.

### Server Telemetry

TCMT-M includes a Server Telemetry component designed to communicate with a remote service.

The component supports HTTP-based telemetry uploads and WebSocket-based device communication.

Current integration status:

- macOS: integrated into the primary application.
- Linux: implementation and build integration are still being verified.
- Windows: the same ServerProbe integration is not currently included in the primary build configuration.

Server Telemetry is independent of the MCP interface.

### Desktop Frontend (Experimental)

TCMT-M also contains an experimental Avalonia-based desktop frontend.

This frontend is not currently the primary development focus. Its availability and integration status may change as the project evolves.

---

## Architecture

TCMT-M separates platform-specific data collection from shared data handling and external interfaces.

### System Overview

```mermaid
flowchart TB
    subgraph Platform["Platform-Specific Implementations"]
        WIN["Windows"]
        MAC["macOS"]
        LINUX["Linux"]
    end

    subgraph Core["TCMT Core"]
        COLLECT["Data Collectors"]
        NORMALIZE["Data Processing"]
        SCHEMA["Data Schema"]
    end

    subgraph IPC["Inter-Process Communication"]
        SERVER["IPC Server"]
        SHARED["Shared Memory"]
    end

    subgraph Consumers["Data Consumers"]
        TUI["Terminal UI"]
        JSON["JSON Output"]
        MCP["MCP Interface"]
        DESKTOP["Experimental Desktop UI"]
    end

    WIN --> COLLECT
    MAC --> COLLECT
    LINUX --> COLLECT

    COLLECT --> NORMALIZE
    NORMALIZE --> SCHEMA

    SCHEMA --> TUI
    SCHEMA --> JSON
    SCHEMA --> MCP
    SCHEMA --> SERVER

    SERVER --> SHARED
    SHARED --> MCP
    SHARED --> DESKTOP
```

*This diagram illustrates the high-level architecture. Actual data paths and component availability vary by platform.*

### Data Collection

Data collection is implemented through platform-specific modules.

Each platform uses its available native interfaces, system APIs, and hardware-specific libraries.

This approach allows TCMT-M to support different hardware and operating system environments without assuming that every platform exposes identical information.

### Shared Memory IPC

The IPC subsystem provides a mechanism for publishing and consuming telemetry snapshots.

The schema-driven design describes the structure of published data and helps clients interpret the shared memory layout.

Windows and macOS currently have application-level IPC implementations. Linux application-level IPC integration remains pending.

### Data Consumers

TCMT-M provides several ways to access collected information:

| Consumer | Purpose |
|---|---|
| TUI | Interactive terminal monitoring |
| JSON | One-time structured data output |
| MCP | Telemetry access for compatible AI applications |
| IPC | Inter-process telemetry sharing |
| Desktop Frontend | Experimental graphical interface |

Not every consumer uses the same data path on every platform.

---

## Platform Support

TCMT-M includes platform-specific implementations for Windows, macOS, and Linux.

Windows and macOS are the primary development targets.

### Windows

Windows is a primary development target.

The implementation includes:

- Native system and hardware monitoring.
- Terminal User Interface.
- Named Pipe IPC and shared-memory publication.
- MCP and JSON output modes.
- Platform-specific hardware monitoring modules.

The Windows project currently uses MSVC v145 and targets x64.

### macOS

macOS is a primary development target.

Current build configuration:

- Architecture: Apple Silicon (`arm64`).
- Minimum deployment target: macOS 15.0.
- Compiler: Apple Clang.
- Language standard: C++20.
- Build system: CMake.

The current build configuration does not target Intel macOS (`x86_64`).

### Linux

Linux has a dedicated application entry point and basic platform-specific monitoring implementations.

It is a lower-priority development target. Feature coverage and real-machine verification remain limited and will be expanded when suitable hardware and development resources are available.

### Platform Differences

Platform-specific implementations may expose different metrics, interfaces, and capabilities.

| Component | Windows | macOS | Linux |
|---|---|---|---|
| System Monitoring | Implemented | Implemented | Partial |
| TUI | Available | Available | Available |
| JSON Output | Available | Available | Available |
| MCP | Available | Available | Available |
| IPC Application Integration | Available | Available | Pending |
| Server Telemetry Integration | Not in primary build | Integrated | Under verification |
| Desktop Frontend | Experimental | Experimental | Experimental |

The table describes the current implementation scope, not a guarantee that every metric is available on every machine.

---

## Getting Started

### Requirements

The project uses C++20 and requires a compatible native compiler toolchain.

#### Common Requirements

- Git.
- C++20-compatible compiler.
- CMake 3.20 or newer.
- Repository submodules initialized.

### Windows — MSVC / MSBuild

The Windows version is developed and built using the following toolchain:

| Component | Requirement |
|---|---|
| IDE / Build Tools | Visual Studio 2026 |
| MSVC Platform Toolset | **v145** |
| Architecture | x64 |
| C++ Standard | C++20 |
| Windows SDK | Windows SDK 10.0.19041.0 or newer |
| CMake | 3.20 or newer |
| Git | Required |

Install the **Desktop development with C++** workload.

Ensure that the following components are available:

- MSVC v145 x64/x86 Build Tools.
- A compatible Windows SDK.
- CMake.
- Git.

CMake is also required by the MSBuild pre-build steps, which configure and compile bundled third-party dependencies.

The project currently targets MSVC v145. Other MSVC toolsets are not officially supported.

#### Clone Repository

```powershell
git clone --recurse-submodules https://github.com/dongge0210/TCMT-M-client.git
cd TCMT-M-client
```

If the repository was cloned without submodules:

```powershell
git submodule update --init --recursive
```

#### Build

Using MSBuild:

```powershell
msbuild TCMT.sln /m /p:Configuration=Release /p:Platform=x64
```

Alternatively, open `TCMT.sln` in Visual Studio and build the `Release | x64` configuration.

### macOS — CMake

Requirements:

- Apple Silicon Mac.
- macOS 15.0 or newer.
- Xcode Command Line Tools.
- Apple Clang with C++20 support.
- CMake 3.20 or newer.
- Homebrew ncurses.
- Perl and make.
- Git.

Install the main build dependency:

```bash
brew install cmake ncurses
```

#### Clone Repository

```bash
git clone --recurse-submodules https://github.com/dongge0210/TCMT-M-client.git
cd TCMT-M-client
```

#### Build

Configure the project:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64
```

Compile:

```bash
cmake --build build --parallel
```

The macOS build generates the `TCMT-M.app` application bundle.

### Linux — CMake

Linux builds use CMake and a C++20-compatible GCC or Clang toolchain.

Basic build dependencies include:

- GCC or Clang with C++20 support.
- CMake 3.20 or newer.
- make.
- ncurses development headers.
- pkg-config.
- Perl.
- Git.

Additional dependencies may vary by distribution.

Linux support is still under development and has limited real-machine verification.

---

## Running

The default execution mode launches the Terminal User Interface.

### Windows

Run the generated `TCMT-M.exe` from the corresponding build output directory.

### macOS

Launch the application bundle:

```bash
open build/src/TCMT-M.app
```

### Linux

Run the generated executable:

```bash
./build/src/TCMT-M
```

### Command-Line Modes

TCMT-M supports additional execution modes:

**JSON snapshot:**

```bash
TCMT-M --json
```

**MCP server:**

```bash
TCMT-M --mcp
```

The MCP mode communicates through standard input and standard output.

---

## MCP Integration

### Overview

TCMT-M can be used as an MCP server by compatible applications.

The MCP implementation uses JSON-RPC 2.0 over stdio.

Start the application with:

```bash
TCMT-M --mcp
```

The MCP process does not start the normal monitoring collector or create an IPC server.

At startup, it attempts to connect to an existing IPC endpoint once.

- If a compatible IPC endpoint is available, MCP reads telemetry from the shared-memory snapshot.
- If the connection is unavailable, MCP falls back to the platform's direct hardware-reading implementation.

The selected data path is not automatically re-established or switched during the process lifetime.

The two data paths may expose different fields or levels of data coverage.

### Configuration Example

An MCP client can configure TCMT-M as a stdio server.

Example configuration:

```json
{
  "mcpServers": {
    "tcmt": {
      "command": "/absolute/path/to/TCMT-M",
      "args": [
        "--mcp"
      ]
    }
  }
}
```

Replace the command path with the actual executable location on the target machine.

On Windows, use the full path to `TCMT-M.exe`.

### Runtime Behaviour

The MCP interface is independent of the normal TUI workflow.

A running TUI or monitoring process is not strictly required because MCP can use direct hardware-reading implementations when IPC is unavailable.

However, the returned data may differ depending on the selected data path and platform.

### Tools

| Tool | Returns |
|---|---|
| `get_cpu_status` | CPU name, usage, core counts, per-cluster frequency, temperature |
| `get_memory` | Total, used and available physical memory |
| `get_gpu_status` | GPU name, utilisation and memory |
| `get_disk_health` | Logical volumes plus physical disks and their SMART support |
| `get_battery_info` | Charge percentage and AC state |
| `get_network_info` | Adapters with address, link type, speed and throughput |
| `get_temperatures` | Every temperature sensor the platform exposes |
| `get_system_info` | OS version, CPU name, core count, memory total |

All eight are registered on every platform. What each one can fill in still depends on the platform and on which data path was selected at startup — for example, per-cluster frequencies and battery data are empty on desktops without them, and the temperature list on Windows only contains what the hardware bridge exposes.

---

## Project Structure

The repository is organized around platform-specific implementations, shared core modules, build configuration, and documentation.

```text
TCMT-M-client/
├── AvaloniaUI/             # Experimental desktop frontend
├── cmake/                  # CMake modules and build configuration
│   ├── libpsl/
│   └── ...
├── docs/                   # Project documentation
│   ├── adr/                # Architecture Decision Records
│   ├── specs/              # Technical specifications
│   └── ...
├── src/
│   ├── core/               # Shared core functionality
│   │   ├── DataStruct/
│   │   ├── MCP/
│   │   ├── IPC/
│   │   └── ...
│   ├── third_party/        # Third-party dependencies
│   ├── main_windows.cpp    # Windows entry point
│   ├── main.cpp            # Pieces shared by the three entry points
│   ├── main_mac.cpp        # macOS entry point
│   └── main_linux.cpp      # Linux entry point
├── tests/                  # Tests
├── TCMT.sln                # Visual Studio solution
├── TCMT.vcxproj            # Windows Visual Studio project
├── CMakeLists.txt          # Root CMake configuration
├── LICENSE
└── README.md
```

The actual source tree may contain additional modules and platform-specific files.

---

## Documentation

Additional technical documentation is maintained in the `docs/` directory.

| Document | Description |
|---|---|
| [API Documentation](docs/API.md) | Source-level API inventory |
| [Repository Directory](docs/repo-directory.md) | Repository structure reference |
| [Linux Support Scope](docs/linux-support-scope.md) | Linux implementation scope |
| [Linux Gap Analysis](docs/linux-gap-analysis.md) | Known Linux implementation gaps |
| [Technical Debt](docs/tech-debt.md) | Known technical debt |
| [ADR Directory](docs/adr/) | Architecture Decision Records |
| [Specifications](docs/specs/) | Technical specifications |

Architecture Decision Records include design decisions concerning:

- Schema-driven IPC.
- MCP as a pure client.
- Dynamic NVML loading.
- IPC server architecture.

Documentation describes the current implementation and design decisions; it should not be interpreted as proof of real-machine verification.

---

## Development

### Build Systems

TCMT-M maintains separate build configurations for its supported development platforms.

| Platform | Build System | Project Configuration |
|---|---|---|
| Windows | MSBuild | `TCMT.sln` / `TCMT.vcxproj` |
| macOS | CMake | `CMakeLists.txt` |
| Linux | CMake | `CMakeLists.txt` |

The Windows project uses MSVC v145. The CMake build uses the platform's native C/C++ compiler.

### Verification Principles

TCMT-M distinguishes between implementation status, build verification, and real-machine verification.

The existence of source code or a successful compilation does not automatically mean that a feature has been verified on actual hardware.

Verification should consider:

- Whether the implementation is present.
- Whether the relevant build configuration includes it.
- Whether the application builds successfully.
- Whether the functionality runs on real hardware.
- Whether the collected data is correct and consistent.

Hardware-dependent functionality may require testing on different machines and hardware configurations before being considered fully verified.

### Contributing

Contributions, bug reports, and technical discussions are welcome.

When reporting an issue, include relevant information where possible:

- Operating system and version.
- CPU and GPU models.
- Build toolchain and compiler version.
- Build configuration.
- Relevant logs or error messages.
- Steps to reproduce the issue.

Platform-specific issues should include the affected platform and the relevant hardware or system interface.

---

TCMT-M is licensed under the
[GNU General Public License v3.0 only](LICENSE).

Third-party dependencies are distributed under their respective licenses.
See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
for details and attribution information.
