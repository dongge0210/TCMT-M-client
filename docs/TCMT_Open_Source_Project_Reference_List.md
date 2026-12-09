# TCMT 开源项目参考目录

> 首轮整理：2026-12  
> 补充整理：2026-12（补齐开源类型 / 许可证、项目性质、主要语言）  
> 目标：为 `TCMT-M-client` 寻找具有特色的系统功能、交互设计、数据模型和底层实现参考。  
> 范围：Windows、macOS、Linux 及平台专属项目。
>
> **说明：**
> 本文是探索清单，不代表所有项目都适合直接集成，也不代表已逐一验证其最新维护状态。部分项目是商业软件、Freeware 或系统自带工具，仍然值得作为功能与交互参考。
>
> **补充列说明：**
> - **开源类型 / 许可证**：尽量标注 SPDX 风格许可证；无法确认时写“未确认”，不代表一定不开源。
> - **性质**：区分“开源代码”“Freeware（免费但闭源）”“专有”“文档 / 系统 API”“部分开源 + 专有”。
> - **主要语言**：依据仓库语言统计、发行版打包信息或项目公开资料；推测项标注“推测”。

## 1. 进程管理与系统内部检查

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| System Informer | Windows | 进程树、线程、Handles、DLL、内存区域、服务、驱动、进程行为检查 | [GitHub](https://github.com/winsiderss/systeminformer) | MIT | 开源代码 | C（主体），C++ / C# 少量 |
| Process Explorer | Windows | 进程树、DLL、Handles、进程所属用户、对象占用情况 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/process-explorer) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| Process Monitor | Windows | 文件系统、注册表、进程和线程活动实时捕获、过滤、回看 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/procmon) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| ProcMon-Linux | Linux | Linux 进程、文件和系统活动监控 | [GitHub](https://github.com/microsoft/ProcMon-Linux) | MIT | 开源代码（ | C / C++ |
| btop | Linux / macOS / BSD | TUI 交互、进程管理、资源图表、进程筛选 | [GitHub](https://github.com/aristocratos/btop) | Apache-2.0 | 开源代码 | C++ |
| bottom | Linux / macOS / Windows | 交互式进程表、可调整图表、历史数据、组件布局 | [GitHub](https://github.com/ClementTsang/bottom) | MIT | 开源代码 | Rust |
| htop | Linux / macOS / BSD | 进程树、排序、过滤、信号发送、CPU 核心展示 | [GitHub](https://github.com/htop-dev/htop) | GPL-2.0-or-later | 开源代码 | C |
| Glances | Windows / macOS / Linux / BSD | 远程监控、Web UI、REST API、插件、容器和虚拟机信息 | [GitHub](https://github.com/nicolargo/glances) | LGPL-3.0 | 开源代码 | Python |

## 2. 系统活动、事件追踪与行为分析

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| Sysmon for Linux | Linux（另有 Windows Sysmon） | 进程创建、网络连接、文件变化和系统事件记录 | [GitHub](https://github.com/microsoft/SysmonForLinux) | MIT（eBPF 部分 GPL-2.0） | 开源代码 | C |
| osquery | Windows / macOS / Linux | 将进程、网络、硬件、系统配置转换成 SQL 查询表 | [GitHub](https://github.com/osquery/osquery) | Apache-2.0 或 GPL-2.0（双许可） | 开源代码 | C++（主体），C |
| Wazuh | 多平台端点 / 服务器 | 主机安全监控、日志分析、文件完整性监控 | [GitHub](https://github.com/wazuh/wazuh) | GPL-2.0/GPL-3.0 | 开源代码 | C / C++ / Python / Go 等多语言 |
| Tetragon | Linux | eBPF 进程、文件、网络和系统调用行为追踪 | [GitHub](https://github.com/cilium/tetragon) | Apache-2.0（eBPF 部分 GPL-2.0 / BSD-2-Clause） | 开源代码 | C / Go |
| Tracee | Linux | 内核事件追踪、运行时安全检测 | [GitHub](https://github.com/aquasecurity/tracee) | Apache-2.0 | 开源代码 | Go |
| Falco | Linux / 云原生 | 基于规则的异常系统行为检测 | [GitHub](https://github.com/falcosecurity/falco) | Apache-2.0 | 开源代码 | C++ |
| OpenTelemetry Collector | 多平台 | 采集、处理和转发遥测数据 | [GitHub](https://github.com/open-telemetry/opentelemetry-collector) | Apache-2.0 | 开源代码 | Go |
| bpftrace | Linux | 使用脚本追踪内核与用户态事件 | [GitHub](https://github.com/bpftrace/bpftrace) | Apache-2.0 | 开源代码 | C++（LLVM/eBPF 生态） |
| DTrace | 多平台，具体支持因实现而异 | 动态跟踪、内核和应用程序性能分析 | [GitHub](https://github.com/opendtrace/opendtrace) | CDDL-1.0/BSD 2-Clause | 开源代码 | C |
| Apple Endpoint Security | macOS | 进程执行、文件访问和安全事件订阅 API | [Apple 文档](https://developer.apple.com/documentation/endpointsecurity) | 不适用（Apple 专有 API / 文档） | 文档 / 系统 API | —（非独立项目代码） |

## 3. 磁盘、文件系统与存储检查

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| WizTree | Windows | 磁盘空间扫描、文件占用可视化 | [官网](https://diskanalyzer.com/) | 不适用（闭源商业，个人免费） | Freeware / 专有 | 未公开 |
| WinDirStat | Windows | 文件夹占用统计、Treemap | [GitHub](https://github.com/windirstat/windirstat) | GPL-3.0 | 开源代码 | C++ / PS |
| QDirStat | Linux | 磁盘占用分析、目录树和矩形图 | [GitHub](https://github.com/shundhammer/qdirstat) | GPL-2.0 | 开源代码 | C++ |
| Baobab | Linux | 图形化磁盘使用分析 | [GitLab](https://gitlab.gnome.org/GNOME/baobab) | GPL-2.0-or-later | 开源代码 | C / Vala |
| ncdu | Linux / macOS | 交互式磁盘空间分析 TUI | [GitHub](https://github.com/rofl0r/ncdu) | MIT | 开源代码 | C （ncdu 1.15.1） |
| smartmontools | Windows / macOS / Linux | SMART、硬盘健康、设备诊断 | [GitHub](https://github.com/smartmontools/smartmontools) | GPL-2.0-or-later | 开源代码 | C++ |
| CrystalDiskInfo | Windows | 硬盘健康、温度、SMART 状态 | [GitHub](https://github.com/hiyohiyo/CrystalDiskInfo) | MIT | 开源代码 | C++ |
| GSmartControl | Windows / macOS / Linux | SMART 检查、硬盘自检 | [GitHub](https://github.com/ashaduri/gsmartcontrol) | GPL-3.0 | 开源代码 | C++ |
| nvme-cli | Linux | NVMe 控制器、日志、健康状态、诊断 | [GitHub](https://github.com/linux-nvme/nvme-cli) | GPL-2.0-or-later（libnvme 为 LGPL-2.1-or-later） | 开源代码 | C |
| GParted | Linux | 分区检查、创建、调整与管理 | [GitHub](https://github.com/GNOME/gparted) | GPL-2.0 | 开源代码 | C++ |
| KDiskMark | Linux | 磁盘性能测试 | [GitHub](https://github.com/JonMagon/KDiskMark) | GPL-3.0 | 开源代码 | C++ |
| fio | Windows / macOS / Linux | 可配置的存储 I/O 基准测试 | [GitHub](https://github.com/axboe/fio) | GPL-2.0 | 开源代码 | C |
| DiskSpd | Windows | 存储性能测试和负载模拟 | [GitHub](https://github.com/microsoft/diskspd) | MIT | 开源代码 | C / C++ |

## 4. 网络分析与连接检查

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| Wireshark | Windows / macOS / Linux | 网络协议解析、Packet Capture | [GitHub](https://github.com/wireshark/wireshark) | GPL-2.0 | 开源代码 | C（主体），C++（Qt UI） |
| Nmap | Windows / macOS / Linux | 网络扫描、端口识别、服务发现 | [GitHub](https://github.com/nmap/nmap) | GPL-2.0 with exceptions / NPSL，或商业许可 | 开源代码 | C++（主体），C 部分 |
| ntopng | 多平台 | 网络流量分析、连接统计、流量分类 | [GitHub](https://github.com/ntop/ntopng) | GPL-3.0（社区版） | 开源代码（社区版） | C++（引擎），Lua（Web） |
| Netdata | 多平台 | 实时系统和网络监控、告警 | [GitHub](https://github.com/netdata/netdata) | GPL-3.0-or-later（部分 MIT / BSD） | 开源代码 | C（主体），Node.js / JavaScript |
| OpenSpeedTest | 多平台 | 网络吞吐性能测试 | [GitHub](https://github.com/openspeedtest/Speed-Test) | MIT | 开源代码 | JavaScript / HTML |
| SmokePing | Unix / Linux | 网络延迟和丢包历史记录 | [GitHub](https://github.com/oetiker/SmokePing) | GPL-2.0 | 开源代码 | Perl |
| iperf3 | Windows / macOS / Linux | 网络带宽测试 | [GitHub](https://github.com/esnet/iperf) | BSD-3-Clause | 开源代码 | C |
| mtr | 多平台 | 路由追踪与网络质量分析 | [GitHub](https://github.com/traviscross/mtr) | GPL-2.0 | 开源代码 | C |
| bandwhich | Linux / macOS | 按进程显示网络流量 | [GitHub](https://github.com/imsnif/bandwhich) | MIT | 开源代码 | Rust |
| iftop | Linux / Unix | 网络接口实时流量统计 | [GitHub](https://github.com/soarpenguin/iftop) | GPL-2.0-or-later | 开源代码 out-of-date | Shell / C |
| OpenSnitch | Linux | 应用网络访问监控与防火墙规则 | [GitHub](https://github.com/evilsocket/opensnitch) | GPL-3.0（UI 部分 LGPL-2.1+） | 开源代码 | Python（UI），Go（daemon） |
| Little Snitch | macOS | 应用级网络连接管理与监控 | [官网](https://www.obdev.at/products/littlesnitch/index.html) | 部分开源：eBPF + Web UI 为 GPL-2.0；daemon 专有 | 部分开源 + 专有 | Rust（Linux 版），macOS 版未公开 |

## 5. 硬件、设备与固件管理

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| HWiNFO | Windows | 深度硬件信息、传感器、设备拓扑 | [官网](https://www.hwinfo.com/) | 不适用（闭源 Freeware，商用需 Pro） | Freeware / 专有 | 未公开 |
| LibreHardwareMonitor | Windows | 温度、电压、风扇、频率、负载 | [GitHub](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor) | MPL-2.0 | 开源代码 | C# |
| OpenHardwareMonitor | Windows | 硬件传感器监控 | [GitHub](https://github.com/openhardwaremonitor/openhardwaremonitor) | Unknown out-of-date | 开源代码 | C# |
| lshw | Linux | 硬件层级、总线、设备信息 | [GitHub](https://github.com/lyonel/lshw) | GPL-2.0 | 开源代码 | C++ |
| hwinfo | Linux | 硬件探测和报告 | [GitHub](https://github.com/openSUSE/hwinfo) | GPL-2.0 | 开源代码 | C |
| dmidecode | Linux / BSD | SMBIOS、BIOS、内存槽和主板信息 | [GitHub](https://github.com/dgibson/dmidecode) | Unknown Page 404 | Unknown | Unknown |
| fwupd | Linux | 固件版本、固件更新和安全属性 | [GitHub](https://github.com/fwupd/fwupd) | LGPL-2.1 | 开源代码 | C |
| USBGuard | Linux | USB 设备授权、设备访问策略 | [GitHub](https://github.com/USBGuard/usbguard) | GPL-2.0 | 开源代码 | C++ |
| usbutils | Linux | USB 设备枚举、描述符和拓扑 | [GitHub](https://github.com/gregkh/usbutils) | Unknown | 开源代码 | C |
| CHIPSEC | Windows / Linux / UEFI | BIOS、UEFI、平台安全检查 | [GitHub](https://github.com/chipsec/chipsec) | GPL-2.0 | 开源代码 | Python / C |
| OpenRGB | Windows / Linux / macOS | RGB 设备发现与控制 | [GitLab](https://gitlab.com/CalcProgrammer1/OpenRGB) | GPL-2.0-or-later | 开源代码 | C++ |
| CoolerControl | Linux | 风扇、温度、散热设备控制 | [GitHub](https://github.com/codifryed/coolercontrol) | GPL-3.0 | 开源代码 | Rust / TypeScript / Vue |
| NVTOP | Linux 等 | GPU、GPU 进程和加速器监控 | [GitHub](https://github.com/Syllo/nvtop) | GPL-3.0 | 开源代码 | C / C++ |
| nvitop | NVIDIA 设备 | GPU 进程和资源管理 | [GitHub](https://github.com/XuehaiPan/nvitop) | Apache-2.0 | 开源代码 | Python |

## 6. 电源、温度和性能诊断

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| PowerTOP | Linux | 唤醒次数、功耗来源、设备省电状态 | [GitHub](https://github.com/fenrus75/powertop) | GPL-2.0 | 开源代码 | C / C++ |
| auto-cpufreq | Linux | CPU 频率和功耗策略管理 | [GitHub](https://github.com/AdnanHodzic/auto-cpufreq) | GPL-3.0 | 开源代码 | Python |
| TLP | Linux | 电池和电源管理策略 | [GitHub](https://github.com/linrunner/TLP) | GPL-2.0 | 开源代码 | Shell / Perl / Python |
| powermetrics | macOS | CPU / GPU / ANE 功耗、性能状态分析 | macOS 系统工具 | 不适用（Apple 专有系统工具） | 专有工具 / 文档 | —（系统内置） |
| Intel PCM | Windows / Linux | CPU 性能计数器、内存带宽和缓存指标 | [GitHub](https://github.com/intel/pcm) | BSD-3-Clause | 开源代码 | C++ |
| AMD uProf | Windows / Linux | AMD CPU / GPU 性能分析 | [官网](https://www.amd.com/en/developer/uprof.html) | 不适用（AMD 官方 Freeware） | Freeware / 专有 | 未公开 |
| PresentMon | Windows | 帧时间、FPS、显示延迟和应用图形性能 | [GitHub](https://github.com/GameTechDev/PresentMon) | MIT | 开源代码 | C++ |
| MangoHud | Linux | 游戏性能叠加层、帧时间和硬件指标 | [GitHub](https://github.com/flightlessmango/MangoHud) | MIT | 开源代码 | C / C++ |
| CapFrameX | Windows | 帧时间捕获、性能对比与分析 | [GitHub](https://github.com/CXWorld/CapFrameX) | MIT / MPL-2.0 | 开源代码 | C# / C++ |
| OCCT | Windows | CPU、GPU、内存、电源稳定性测试 | [官网](https://www.ocbase.com/) | 不适用（闭源 Freeware，商用付费） | Freeware / 专有 | 未公开 |
| stress-ng | Linux | CPU、内存、磁盘、系统压力测试 | [GitHub](https://github.com/ColinIanKing/stress-ng) | GPL-2.0-or-later | 开源代码 | C |
| Geekbench | Windows / macOS / Linux | CPU / GPU 基准测试 | [官网](https://www.geekbench.com/) | 不适用（免费版 + 付费 Pro） | Freeware / 专有 | 未公开 |

## 7. 应用使用、启动项和后台服务

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| ActivityWatch | Windows / macOS / Linux | 应用使用时间、活动窗口、空闲时间记录 | [GitHub](https://github.com/ActivityWatch/activitywatch) | MPL-2.0 | 开源代码 | Python（核心），Rust（Tauri 发行版部分） |
| Autoruns | Windows | 全面的开机启动项和自动运行位置检查 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/autoruns) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| Stacer | Linux | 启动项、服务、缓存和系统管理 | [GitHub](https://github.com/oguzhaninan/Stacer) | GPL-3.0 | 开源代码 | C++（Qt） |
| systemd | Linux | 服务、后台进程、启动任务和日志管理 | [GitHub](https://github.com/systemd/systemd) | LGPL-2.1-or-later（部分 GPL-2.0 / MIT / Public Domain） | 开源代码 | C（主体），Python 少量 |
| Cockpit | Linux | Web 化服务、存储、网络和系统管理 | [GitHub](https://github.com/cockpit-project/cockpit) | LGPL-2.1-or-later（部分 GPL-3.0+ / MIT / BSD） | 开源代码 | C / C++，JavaScript 辅助 |
| AppCleaner | macOS | 应用卸载和残留文件检查 | [官网](https://freemacsoft.net/appcleaner/) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| PsTools | Windows | 远程进程、服务、登录会话和系统操作 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/pstools) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| macOS Service Management | macOS | Login Items、LaunchAgents、LaunchDaemons 管理 API | [Apple 文档](https://developer.apple.com/documentation/servicemanagement) | 不适用（Apple 专有 API / 文档） | 文档 / 系统 API | —（非独立项目代码） |

## 8. 远程管理、监控和多设备

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| Netdata | 多平台 | 多机器监控、实时数据、告警 | [GitHub](https://github.com/netdata/netdata) | GPL-3.0-or-later（部分 MIT / BSD） | 开源代码 | C（主体），Node.js / JavaScript |
| Glances | 多平台 | 客户端 / 服务器模式、Web 远程查看 | [GitHub](https://github.com/nicolargo/glances) | LGPL-3.0 | 开源代码 | Python |
| NetBird | Windows / macOS / Linux | WireGuard 网络和设备管理 | [GitHub](https://github.com/netbirdio/netbird) | BSD-3-Clause（客户端 / 部分模块），AGPL-3.0（management / signal / relay） | 开源代码 | Go |
| MeshCentral | 多平台 | 远程设备管理、终端、文件和远程桌面 | [GitHub](https://github.com/Ylianst/MeshCentral) | Apache-2.0 | 开源代码 | JavaScript（Node.js 服务端），C（MeshAgent） |
| RustDesk | Windows / macOS / Linux | 远程桌面和远程设备访问 | [GitHub](https://github.com/rustdesk/rustdesk) | AGPL-3.0 | 开源代码 | Rust（主体），Dart（UI） |
| Remotely | Windows / Linux | 远程设备管理和支持 | [GitHub](https://github.com/immense/Remotely) | MIT（建议核实） | 开源代码 | C# / .NET（推测） |
| Prometheus | 多平台 / 服务器 | 指标采集、查询和监控 | [GitHub](https://github.com/prometheus/prometheus) | Apache-2.0 | 开源代码 | Go（主体），TypeScript 少量 |
| Grafana | 多平台 / 服务器 | 可视化仪表盘、历史指标和告警 | [GitHub](https://github.com/grafana/grafana) | AGPL-3.0（具体版本建议核实） | 开源代码 | Go（后端），TypeScript（前端） |
| Zabbix | 多平台 / 服务器 | 设备监控、告警和资产管理 | [GitHub](https://github.com/zabbix/zabbix) | AGPL-3.0（7.0+；早期 GPL-2.0） | 开源代码 | C（server/agent），Go（agent2），PHP（前端） |
| Uptime Kuma | 多平台 / 服务器 | 服务可用性、延迟和状态检查 | [GitHub](https://github.com/louislam/uptime-kuma) | MIT | 开源代码 | JavaScript / Node.js（主体），Vue.js |

## 9. 系统诊断、综合工具和其他特色项目

| 项目 | 平台 | 主要功能 | 入口 | 开源类型 / 许可证 | 性质 | 主要语言 |
| --- | --- | --- | --- | --- | --- | --- |
| Sysinternals Suite | Windows | 进程、文件、注册表、驱动和系统调试工具集 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/sysinternals-suite) | 不适用（各工具 Freeware，源代码不公开） | Freeware / 专有 | 未公开（多为 C/C++） |
| Culprit | Linux | 分析系统卡顿、发热和负载原因 | [GitHub](https://github.com/ProjectHax/culprit) | GPL-3.0 | 开源代码 | C++ |
| TMOP — Task Manager OverPowered | 跨平台方向 | 服务、启动项、应用列表、网络连接、磁盘 Treemap、Benchmark、Flight Recorder、Docker 页面 | [GitHub](https://github.com/tekikaito/tmop) | GPL-3.0 | 开源代码 | Rust |
| HWall | Linux | 硬件拓扑、传感器历史、告警和设备清单 | [GitHub](https://github.com/pulpul-s/HWall) | MIT | 开源代码 | Rust |
| PowerToys | Windows | 系统级快捷工具、窗口管理、键盘映射、文件工具 | [GitHub](https://github.com/microsoft/PowerToys) | MIT | 开源代码 | C / C# |
| WinObj | Windows | Windows Object Manager 命名空间查看 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/winobj) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| RAMMap | Windows | 物理内存使用结构分析 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/rammap) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| VMMap | Windows | 进程虚拟内存区域分析 | [官方页面](https://learn.microsoft.com/en-us/sysinternals/downloads/vmmap) | 不适用（闭源 Freeware） | Freeware / 专有 | 未公开 |
| Wisp | macOS | 应用、Helper 进程、GPU 进程、窗口、网络连接和磁盘占用分析 | [GitHub](https://github.com/current/wisp) | MIT | 开源代码 | Swift |
| SysWatch | Linux/MacOS | 系统诊断、时间线、会话记录、异常提示 | [GitHub](https://github.com/matthart1983/syswatch) | MIT | 开源代码 | Rust |
| SysScope | Windows/Linux/MacOS | 系统信息、安全评分和报告对比 | [GitHub](https://github.com/AndForge/SysScope) | MIT | 开源代码 | Go |
| SysDoc | 跨平台 | 系统诊断、网络检查和报告生成 | [GitHub](https://github.com/Santosxbk/SysDoc) | MIT | 开源代码 | Python |

## 10. 额外项目目录

- [Awesome Sysadmin](https://github.com/awesome-foss/awesome-sysadmin)：系统管理、网络、监控和服务器工具集合。
- [Awesome macOS Open Source](https://github.com/serhii-londar/open-source-mac-os-apps)：macOS 开源应用集合。

## 11. 建议优先实际体验的项目

以下项目比较适合先下载或运行，直接观察界面、功能和操作方式：

1. [System Informer](https://github.com/winsiderss/systeminformer) --- 深度进程管理。
2. [osquery](https://github.com/osquery/osquery) --- SQL 系统查询。
3. [TMOP](https://github.com/tekikaito/tmop) --- 综合系统管理和 Flight Recorder。
4. [Wisp](https://github.com/current/wisp) --- macOS 应用与进程关系。
5. [Culprit](https://github.com/ProjectHax/culprit) --- 系统异常原因分析。
6. [SysWatch](https://github.com/matthart1983/syswatch) --- 时间线与历史回放。
7. [ActivityWatch](https://github.com/ActivityWatch/activitywatch) --- 应用活动记录。
8. [Wireshark](https://github.com/wireshark/wireshark) --- 网络协议分析。
9. [PowerTOP](https://github.com/fenrus75/powertop) --- 功耗诊断。
10. [fwupd](https://github.com/fwupd/fwupd) --- 固件管理。
11. [HWall](https://github.com/pulpul-s/HWall) --- 硬件拓扑和传感器历史。

## 12. 浏览项目时可以记录什么

| 观察维度 | 需要关注的问题 |
| --- | --- |
| 功能 | 它能做什么？有没有 TCMT 尚未覆盖的能力？ |
| UI / UX | 页面如何组织？信息密度如何？交互是否直观？ |
| 数据来源 | 使用什么系统 API、驱动、内核接口或服务？ |
| 权限 | 是否需要管理员、root、特殊 entitlement 或驱动？ |
| 架构 | 采集、数据模型、IPC、存储和 UI 如何分层？ |
| 平台差异 | 哪些功能只能在特定 OS 或硬件上实现？ |
| 集成方式 | 能否复用库、命令行接口、协议，还是只能参考设计？ |
| 维护状态 | 最近提交、Release、Issue、兼容性和许可证如何？ |

## 13. TCMT 的数据组织提醒

TCMT 可以考虑把新功能的数据大致区分为三类：

1. **Snapshot**：CPU、GPU、内存等当前状态。
2. **Event**：进程启动、设备接入、文件访问等离散事件。
3. **Diagnostic**：基于 Snapshot 和 Event 生成的分析结果。

这样可以避免把所有新能力都塞进现有传感器 IPC Schema，也为事件时间线、历史回放和诊断报告留下空间。

---

**注意：**
这份清单是项目探索入口，不是逐个项目的源码审计。真正考虑集成前，应检查项目当前维护状态、许可证、平台支持、权限要求和具体 API。标注“未确认”的许可证、性质或语言，尤其需要到仓库 LICENSE、Release 和构建文件中复核。