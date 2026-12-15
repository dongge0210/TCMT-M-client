# TCMT-M

**跨平台遥测与系统监控工具包（Cross-platform Telemetry and Monitoring Toolkit）**

TCMT-M 是一个使用 C++20 编写的跨平台系统遥测与硬件监控工具包。它通过终端用户界面（TUI）、结构化 JSON 输出以及模型上下文协议（MCP）接口提供系统监控能力。

项目致力于通过各平台专属的实现方式收集和呈现系统及硬件信息，并采用共享的数据处理架构支持多种数据使用方式。

**项目状态：** ALPHA — `0.0.80`

---

## 项目概述

TCMT-M 旨在利用不同操作系统提供的原生接口，实现跨平台的系统级遥测功能。

项目不会强制所有平台采用完全相同的实现方式，而是在必要时使用平台专属的数据采集模块和系统接口。

目前项目主要关注以下方面：

- 系统与硬件监控。
- 交互式终端监控界面。
- 结构化 JSON 数据输出。
- 模型上下文协议（MCP）集成。
- 进程间通信（IPC）。
- 远程服务器遥测。
- 实验性的桌面前端。

Windows 和 macOS 是当前的主要开发目标。Linux 支持仍处于较早期阶段。

## 功能特性

### 系统与硬件监控

TCMT-M 使用操作系统原生接口及平台专属实现，收集系统和硬件信息。

监控内容包括：

- CPU 信息与使用率。
- 内存使用情况及系统内存信息。
- GPU 信息与使用率。
- 存储设备及磁盘健康信息。
- 网络信息。
- 温度传感器信息。
- 电池与电源信息。
- 其他平台专属硬件遥测数据。

具体指标的可用性和完整程度取决于操作系统、硬件、驱动程序、权限以及数据采集接口。

并非所有平台都支持全部监控指标。

### 终端用户界面（TUI）

终端用户界面（Terminal User Interface，TUI）是 TCMT-M 的主要交互界面。

用户可以通过终端查看系统信息和硬件运行状态。

TUI 在保持整体监控体验一致的同时，允许底层使用不同平台的数据采集实现。

### 结构化 JSON 输出

TCMT-M 支持通过 `--json` 命令行参数输出 JSON 数据。

```bash
TCMT-M --json
```

该模式会生成一次性的系统信息快照。

它主要用于脚本、自动化任务及外部数据处理，而不是持续数据流输出。

不同平台提供的 JSON 字段可能有所差异。

### 模型上下文协议（MCP）

TCMT-M 提供基于标准输入和标准输出（stdio）的 MCP 接口，使用 JSON-RPC 2.0 进行通信。

兼容的 AI 应用程序和 MCP 客户端可以通过该接口调用工具并获取系统遥测数据。

不同平台提供的工具可能有所不同。

**Windows：**

- `get_cpu_status`
- `get_memory`
- `get_gpu_status`
- `get_system_info`

**macOS 和 Linux：**

- `get_cpu_status`
- `get_memory`
- `get_gpu_status`
- `get_disk_health`
- `get_battery_info`
- `get_network_info`
- `get_temperatures`
- `get_system_info`

实际可用的数据及其完整程度取决于当前使用的数据采集路径和平台实现。

### 进程间通信（IPC）

TCMT-M 包含一套基于 Schema 的 IPC 架构，用于在不同进程之间共享监控数据。

IPC 设计通过元数据描述数据字段、类型、大小及偏移量，使客户端能够解析共享遥测数据，而不必完全依赖硬编码的内存布局。

当前平台实现情况：

| 平台 | IPC 传输方式 | 共享内存 |
|---|---|---|
| Windows | Named Pipe | Windows Shared Memory |
| macOS | Unix Domain Socket | POSIX Shared Memory |
| Linux | 部分实现 | POSIX 实现已存在，应用层集成尚未完成 |

IPC 的可用性和集成程度取决于具体平台。

### 服务器遥测（Server Telemetry）

TCMT-M 包含一个用于与远程服务通信的 Server Telemetry 组件。

该组件支持基于 HTTP 的遥测数据上传，以及基于 WebSocket 的设备通信。

当前集成状态：

- macOS：已集成到主应用程序。
- Linux：实现和构建集成仍在验证中。
- Windows：当前主构建配置尚未集成相同的 ServerProbe 功能。

Server Telemetry 与 MCP 接口相互独立。

### 桌面前端（实验性）

TCMT-M 还包含一个基于 Avalonia 的实验性桌面前端。

该前端目前不是项目的主要开发重点，其可用性和集成状态可能随着项目发展而变化。

---

## 架构设计

TCMT-M 将平台专属的数据采集、共享数据处理以及外部接口分离。

### 系统架构概览

```mermaid
flowchart TB
    subgraph Platform["平台专属实现"]
        WIN["Windows"]
        MAC["macOS"]
        LINUX["Linux"]
    end

    subgraph Core["TCMT Core"]
        COLLECT["数据采集器"]
        NORMALIZE["数据处理"]
        SCHEMA["数据 Schema"]
    end

    subgraph IPC["进程间通信"]
        SERVER["IPC Server"]
        SHARED["共享内存"]
    end

    subgraph Consumers["数据使用端"]
        TUI["终端界面"]
        JSON["JSON 输出"]
        MCP["MCP 接口"]
        DESKTOP["实验性桌面界面"]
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

*该图展示的是高层架构。实际数据路径及组件可用性可能因平台而异。*

### 数据采集

数据采集通过平台专属模块实现。

各平台使用自身提供的原生接口、系统 API 以及硬件相关库。

这种设计使 TCMT-M 能够适配不同的硬件和操作系统环境，而不必假设所有平台都能提供完全相同的信息。

### 共享内存 IPC

IPC 子系统提供了一种发布和读取遥测数据快照的机制。

基于 Schema 的设计会描述已发布数据的结构，帮助客户端正确解析共享内存中的数据布局。

目前 Windows 和 macOS 已实现应用层 IPC 集成。Linux 的应用层 IPC 集成仍待完成。

### 数据使用端

TCMT-M 提供多种访问监控数据的方式：

| 数据使用端 | 用途 |
|---|---|
| TUI | 交互式终端监控 |
| JSON | 一次性结构化数据输出 |
| MCP | 为兼容的 AI 应用提供遥测数据访问 |
| IPC | 进程间遥测数据共享 |
| Desktop Frontend | 实验性图形界面 |

不同平台上的数据使用端不一定采用相同的数据访问路径。

---

## 平台支持

TCMT-M 包含针对 Windows、macOS 和 Linux 的平台专属实现。

Windows 和 macOS 是当前的主要开发目标。

### Windows

Windows 是项目的主要开发目标之一。

当前实现包括：

- 原生系统与硬件监控。
- 终端用户界面（TUI）。
- Named Pipe IPC 与共享内存数据发布。
- MCP 和 JSON 输出模式。
- 平台专属硬件监控模块。

Windows 项目目前使用 MSVC v145，目标架构为 x64。

### macOS

macOS 是项目的主要开发目标之一。

当前构建配置：

- 架构：Apple Silicon（`arm64`）。
- 最低部署版本：macOS 15.0。
- 编译器：Apple Clang。
- 语言标准：C++20。
- 构建系统：CMake。

当前构建配置尚未面向 Intel Mac（`x86_64`）。

### Linux

Linux 拥有独立的应用程序入口和基础平台专属监控实现。

Linux 是当前优先级较低的开发目标。由于真实设备验证和功能覆盖仍然有限，后续将在具备合适硬件及开发条件时逐步完善。

### 平台差异

不同平台的实现可能提供不同的监控指标、接口和功能。

| 组件 | Windows | macOS | Linux |
|---|---|---|---|
| 系统监控 | 已实现 | 已实现 | 部分实现 |
| TUI | 可用 | 可用 | 可用 |
| JSON 输出 | 可用 | 可用 | 可用 |
| MCP | 可用 | 可用 | 可用 |
| IPC 应用层集成 | 可用 | 可用 | 待完成 |
| Server Telemetry 集成 | 未集成到主构建 | 已集成 | 验证中 |
| 桌面前端 | 实验性 | 实验性 | 实验性 |

该表描述的是当前实现范围，并不保证所有硬件设备都能提供全部监控指标。

---

## 开始使用

### 环境要求

项目使用 C++20，需要兼容的原生编译工具链。

#### 通用要求

- Git。
- 支持 C++20 的编译器。
- CMake 3.20 或更高版本。
- 已初始化的 Git 子模块。

### Windows — MSVC / MSBuild

Windows 版本使用以下工具链进行开发和构建：

| 组件 | 要求 |
|---|---|
| IDE / Build Tools | Visual Studio 2026 |
| MSVC Platform Toolset | **v145** |
| 架构 | x64 |
| C++ 标准 | C++20 |
| Windows SDK | Windows SDK 10.0.19041.0 或更高版本 |
| CMake | 3.20 或更高版本 |
| Git | 必需 |

安装 Visual Studio 时，需要选择 **使用 C++ 的桌面开发（Desktop development with C++）** 工作负载。

确保以下组件已安装：

- MSVC v145 x64/x86 Build Tools。
- 兼容的 Windows SDK。
- CMake。
- Git。

MSBuild 的预生成步骤也需要使用 CMake，以配置和编译项目中包含的第三方依赖。

项目目前以 MSVC v145 为目标工具集，其他 MSVC 工具集暂不属于官方支持范围。

#### 克隆仓库

```powershell
git clone --recurse-submodules https://github.com/dongge0210/TCMT-M-client.git
cd TCMT-M-client
```

如果克隆时没有初始化子模块，可以执行：

```powershell
git submodule update --init --recursive
```

#### 构建

使用 MSBuild：

```powershell
msbuild TCMT.sln /m /p:Configuration=Release /p:Platform=x64
```

也可以使用 Visual Studio 打开 `TCMT.sln`，选择 `Release | x64` 配置进行构建。

### macOS — CMake

环境要求：

- Apple Silicon Mac。
- macOS 15.0 或更高版本。
- Xcode Command Line Tools。
- 支持 C++20 的 Apple Clang。
- CMake 3.20 或更高版本。
- Homebrew ncurses。
- Perl 和 make。
- Git。

安装主要构建依赖：

```bash
brew install cmake ncurses
```

#### 克隆仓库

```bash
git clone --recurse-submodules https://github.com/dongge0210/TCMT-M-client.git
cd TCMT-M-client
```

#### 构建

配置项目：

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64
```

编译：

```bash
cmake --build build --parallel
```

macOS 构建会生成 `TCMT-M.app` 应用程序包。

### Linux — CMake

Linux 构建使用 CMake 和支持 C++20 的 GCC 或 Clang 工具链。

基本构建依赖包括：

- 支持 C++20 的 GCC 或 Clang。
- CMake 3.20 或更高版本。
- make。
- ncurses 开发头文件。
- pkg-config。
- Perl。
- Git。

其他依赖可能因 Linux 发行版而有所不同。

Linux 支持仍在开发中，真实设备验证范围有限。

---

## 运行程序

默认执行模式会启动终端用户界面（TUI）。

### Windows

从对应的构建输出目录运行生成的 `TCMT-M.exe`。

### macOS

启动应用程序包：

```bash
open build/src/TCMT-M.app
```

### Linux

运行生成的可执行文件：

```bash
./build/src/TCMT-M
```

### 命令行模式

TCMT-M 还支持其他执行模式。

**JSON 快照：**

```bash
TCMT-M --json
```

**MCP Server：**

```bash
TCMT-M --mcp
```

MCP 模式通过标准输入和标准输出进行通信。

---

## MCP 集成

### 概述

TCMT-M 可以作为 MCP Server，供兼容的应用程序使用。

MCP 实现使用基于 stdio 的 JSON-RPC 2.0 通信方式。

使用以下参数启动程序：

```bash
TCMT-M --mcp
```

MCP 进程不会启动常规监控采集器，也不会创建 IPC Server。

程序启动时会尝试连接现有 IPC 端点一次。

- 如果存在可用的 IPC 端点，MCP 会从共享内存快照中读取遥测数据。
- 如果 IPC 连接不可用，MCP 会回退到对应平台的直接硬件读取实现。

在进程运行期间，所选择的数据路径不会自动重新建立连接或切换。

两种数据路径可能提供不同的数据字段及数据覆盖范围。

### 配置示例

MCP 客户端可以将 TCMT-M 配置为 stdio Server。

示例配置：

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

请将 `command` 替换为目标设备上的实际可执行文件路径。

在 Windows 上，请填写 `TCMT-M.exe` 的完整路径。

### 运行行为

MCP 接口独立于常规 TUI 工作流程。

由于 IPC 不可用时可以使用直接硬件读取实现，因此 MCP 不严格依赖一个正在运行的 TUI 或监控进程。

但是，具体返回的数据可能因所选数据路径和平台而异。

可用的 MCP 工具也取决于平台。

---

## 项目结构

仓库按照平台专属实现、共享核心模块、构建配置及文档进行组织。

```text
TCMT-M-client/
├── AvaloniaUI/             # 实验性桌面前端
├── cmake/                  # CMake 模块及构建配置
│   ├── libpsl/
│   └── ...
├── docs/                   # 项目文档
│   ├── adr/                # 架构决策记录
│   ├── specs/              # 技术规范
│   └── ...
├── src/
│   ├── core/               # 共享核心功能
│   │   ├── DataStruct/
│   │   ├── MCP/
│   │   ├── IPC/
│   │   └── ...
│   ├── third_party/        # 第三方依赖
│   ├── main_windows.cpp    # Windows 入口
│   ├── main.cpp            # 三个入口共用的部分
│   ├── main_mac.cpp        # macOS 入口
│   └── main_linux.cpp      # Linux 入口
├── tests/                  # 测试
├── TCMT.sln                # Visual Studio 解决方案
├── TCMT.vcxproj            # Windows Visual Studio 项目
├── CMakeLists.txt          # 根 CMake 配置
├── LICENSE
└── README.md
```

实际源码目录可能包含其他模块和平台专属文件。

---

## 项目文档

其他技术文档统一维护在 `docs/` 目录中。

| 文档 | 说明 |
|---|---|
| [API Documentation](docs/API.md) | 源代码级 API 清单 |
| [Repository Directory](docs/repo-directory.md) | 仓库目录结构参考 |
| [Linux Support Scope](docs/linux-support-scope.md) | Linux 实现范围 |
| [Linux Gap Analysis](docs/linux-gap-analysis.md) | 已知 Linux 实现差距 |
| [Technical Debt](docs/tech-debt.md) | 已知技术债务 |
| [ADR Directory](docs/adr/) | 架构决策记录 |
| [Specifications](docs/specs/) | 技术规范 |

架构决策记录涉及以下设计：

- 基于 Schema 的 IPC。
- 作为纯客户端的 MCP。
- 动态加载 NVML。
- IPC Server 架构。

文档用于说明当前实现状态和设计决策，不应被视为真实硬件验证已经完成的证明。

---

## 开发说明

### 构建系统

TCMT-M 为不同开发平台维护独立的构建配置。

| 平台 | 构建系统 | 项目配置 |
|---|---|---|
| Windows | MSBuild | `TCMT.sln` / `TCMT.vcxproj` |
| macOS | CMake | `CMakeLists.txt` |
| Linux | CMake | `CMakeLists.txt` |

Windows 项目使用 MSVC v145。CMake 构建则使用对应平台的原生 C/C++ 编译器。

### 验证原则

TCMT-M 区分功能实现状态、构建验证状态和真实设备验证状态。

源码存在或成功编译，并不意味着某项功能已经在真实硬件上得到验证。

验证时应考虑：

- 对应实现是否存在。
- 相关构建配置是否包含该实现。
- 应用程序是否成功构建。
- 功能是否能够在真实硬件上运行。
- 采集的数据是否正确且一致。

依赖硬件的功能可能需要在不同设备和硬件配置上进行测试，才能认为已经得到充分验证。

### 参与贡献

欢迎提交代码贡献、问题报告和技术讨论。

提交问题时，建议尽可能提供以下信息：

- 操作系统及版本。
- CPU 和 GPU 型号。
- 构建工具链及编译器版本。
- 构建配置。
- 相关日志或错误信息。
- 问题复现步骤。

平台相关问题应注明受影响的平台，以及涉及的硬件或系统接口。

---

## 许可证

TCMT-M 项目本身采用
[GNU General Public License v3.0 only](LICENSE)。

项目使用的第三方组件仍遵循各自的许可证。
有关依赖组件、版权声明和许可证信息，请参阅
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
