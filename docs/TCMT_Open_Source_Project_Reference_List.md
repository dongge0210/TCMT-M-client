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
| ProcMon-Linux | Linux | Linux 进程、文件和系统活动监控 | [GitHub](https://github.com/microsoft/ProcMon-Linux) | MIT | 开源代码 | C / C++ |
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
| OpenHardwareMonitor | Windows | 硬件传感器监控 | [GitHub](https://github.com/openhardwaremonitor/openhardwaremonitor) | 未确认（GitHub 未检测到 LICENSE 文件；上游长期停更） | 开源代码 | C# |
| lshw | Linux | 硬件层级、总线、设备信息 | [GitHub](https://github.com/lyonel/lshw) | GPL-2.0 | 开源代码 | C++ |
| hwinfo | Linux | 硬件探测和报告 | [GitHub](https://github.com/openSUSE/hwinfo) | GPL-2.0 | 开源代码 | C |
| dmidecode | Linux / BSD | SMBIOS、BIOS、内存槽和主板信息 | [GitHub](https://github.com/mirror/dmidecode) | GPL-2.0 | 开源代码 | C |
| fwupd | Linux | 固件版本、固件更新和安全属性 | [GitHub](https://github.com/fwupd/fwupd) | LGPL-2.1 | 开源代码 | C |
| USBGuard | Linux | USB 设备授权、设备访问策略 | [GitHub](https://github.com/USBGuard/usbguard) | GPL-2.0 | 开源代码 | C++ |
| usbutils | Linux | USB 设备枚举、描述符和拓扑 | [GitHub](https://github.com/gregkh/usbutils) | GPL-2.0 | 开源代码 | C |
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
| Remotely | Windows / Linux | 远程设备管理和支持 | [GitHub](https://github.com/immense/Remotely) | GPL-3.0 | 开源代码 | C# / .NET |
| Prometheus | 多平台 / 服务器 | 指标采集、查询和监控 | [GitHub](https://github.com/prometheus/prometheus) | Apache-2.0 | 开源代码 | Go（主体），TypeScript 少量 |
| Grafana | 多平台 / 服务器 | 可视化仪表盘、历史指标和告警 | [GitHub](https://github.com/grafana/grafana) | AGPL-3.0 | 开源代码 | Go（后端），TypeScript（前端） |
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

## 14. 逐项实现摘记

记录已经实际翻过源码的项目，只写能落到 TCMT 上的东西。

### Wisp（macOS，Swift，MIT）

数据源都在 `Sources/WispCore`，UI 在 `WispApp`，代码是 Swift，不能直接搬，但每个 API 都是 C 接口，可以在 `ProcessTop.mm` / `PowerMonitor` 里照做。

- `Processes/ProcessScanner.swift`：一轮扫描 = `proc_listpids` 加每个进程一次 `proc_pid_rusage(pid, RUSAGE_INFO_V6, ...)`。`rusage_info_v6` 里的 `ri_energy_nj` 是进程累计能耗（纳焦），前后两次相减除以时间就是每个进程的瓦数；`ri_proc_start_abstime` 是进程启动时刻，可以当进程身份，避免 PID 复用后把新旧进程接成同一条曲线。TCMT 现在只有 CPU% 和 GPU%，没有进程级能耗，也没有这个身份字段。
- `Processes/ProcessDetails.swift`：按需读取 argv（`sysctl` 的 `KERN_PROCARGS2`）、工作目录、代码签名（Security 框架，给出 authority、sandboxed、hardened runtime、valid）。注释明确说这些只在选中时读，扫描阶段不碰，单次签名校验几十毫秒。
- `Processes/AppGrouping.swift`：按 responsible process 的可执行路径归组，最外层 `.app` 作为一个应用行；`/System/`、`/usr/`、`/bin/`、`/Library/Apple/` 等前缀归到共享的 macOS 行；WindowServer 单独成行；`Contents/Applications` 和 `Contents/Developer/Applications` 下的 app 允许单独成行（Xcode 的 Simulator、Instruments）。Chrome 几十个进程合成一行靠这个。
- `System/PowerCollector.swift`：`dlopen("/usr/lib/libIOReport.dylib")`，`IOReportCopyChannelsInGroup` + `IOReportCreateSubscription` + `IOReportCreateSamplesDelta` 读 CPU/GPU/ANE 能耗，不需要 root。注释写明 macOS 26 之前这些计数器在 Energy Model 组，macOS 27 换了位置，和我们 PowerMonitor 直连失败后回退 tcmt-powerd 的情况一致，可以对照它的组名和 channel 处理。
- `System/GPUCollector.swift`：`IOServiceMatching("IOAccelerator")` 拿服务，再沿 `kIOServicePlane` 找父节点取型号信息，是我们 AGXDeviceUserClient 之外的另一条回退路径。
- README 给了开销基准：菜单栏常驻 0.42% CPU、19MB 内存，同类 Vitals 是 0.83% / 238MB，可以作为轮询预算的参照。

可以采纳的顺序：进程级能耗（`ri_energy_nj`）和 `pid + ri_proc_start_abstime` 身份，改动小；应用归组放进程页下一步；按需签名/argv 放详情页。

### osquery（Windows / macOS / Linux，C++，Apache-2.0 或 GPL-2.0 双许可）

macOS 的表实现集中在 `osquery/tables/system/darwin/`，是现成的 C++ 系统 API 目录，按 Apache-2.0 用即可。按主题看：

- 设备与 IORegistry：`iokit_registry.cpp` 是通用的 IORegistry 遍历，`acpi_tables.cpp`、`pci_devices.cpp`、`usb_devices.cpp`、`block_devices.cpp`、`ibridge.cpp` 都建立在它上面。做硬件拓扑页可以直接参考这个分层。
- 传感器：`smc_keys.cpp` 自己实现 AppleSMC 用户客户端，`#define KERNEL_INDEX_SMC 2`，用 `IOConnectCallStructMethod` 打包 `SMCKeyData_t` 读写键值。Intel Mac 的转速和温度走这里，Apple Silicon 上多数键不存在，和我们在风扇页遇到的情况一致。
- 启动项：`launchd.cpp` 直接读 launchd 的 plist 和 override 状态。对应我们后续要做的登录项/后台项视图。
- 安全姿态：`sip_config.cpp`（从 NVRAM 读 CSR 配置）、`gatekeeper.cpp`、`xprotect.cpp`、`keychain_items.cpp`、`sandboxes.cpp`、`managed_policies.cpp`、`certificate_trust_settings.cpp`。这一组是 TCMT 目前完全没有的维度，且都是只读查询。
- 系统信息：`system_info.cpp`、`nvram.cpp`、`kernel_extensions.cpp`、`kernel_panics.cpp`、`crashes.cpp`、`time_machine.cpp`、`virtual_memory_info.cpp`。

注意它的表都通过 SQL 层暴露，接口是 `QueryData genXxx(QueryContext&)`，不需要引入 SQL 也能单独看每个表的实现。

### btop（Linux / macOS / Windows，C++，Apache-2.0）

`src/osx/` 下只有四个文件，是 C++ 直接可用的 Apple Silicon 采集实现，比 Swift 项目更适合抄结构。

- `src/osx/btop_collect.cpp`：IOReport 用 rtld 动态解析（文件头把 `IOReportSubscriptionRef`、`IOReportCopyChannelsInGroup`、`IOReportCreateSamples`、`IOReportStateGetResidency` 等函数指针声明了一遍），订阅两个组：`"GPU Stats"` 的子组 `"GPU Performance States"`（channel `GPUPH` 的 residency 算利用率，加权得平均频率）和 `"Energy Model"`（channel `GPU Energy` 算 GPU 功耗）。CPU 频率走 IORegistry 里 `pmgr` 节点的 `voltage-states9` 属性，那是 (freq, voltage) 对的数组。
- 同文件进程采集用 `proc_pid_rusage(pid, RUSAGE_INFO_CURRENT, ...)`，除了能耗还能取 `ri_diskio_bytesread` / `ri_diskio_byteswritten`，即每个进程的累计磁盘读写字节，差值就是进程级磁盘 I/O。TCMT 的进程页目前没有这一列。
- `src/osx/sensors.cpp`：温度走私有 API `IOHIDEventSystemClientCreate` + `IOHIDEventSystemClientSetMatching`（匹配 `PrimaryUsagePage 0xff00`、`PrimaryUsage 0x5`）+ `IOHIDServiceClientCopyEvent(kIOHIDEventTypeTemperature)`，按 `Product` 属性区分 SoC、CPU 核、GPU 传感器。不读风扇转速。
- `src/osx/smc.cpp` 是 Intel Mac 的 AppleSMC 实现，和 osquery 的 `smc_keys.cpp` 同一套协议。

### System Informer（Windows，C，MIT）

- `plugins/ExtendedTools/gpumon.c`：逐进程 GPU 用 `D3DKMT_QUERYSTATISTICS`，`Type` 取 `D3DKMT_QUERYSTATISTICS_ADAPTER` / `PROCESS`；引擎名用 `D3DKMT_NODEMETADATA` 的 `NodeOrdinal` 查；上限用 `D3DKMT_ADAPTER_PERFDATACAPS`；显存分段用 `D3DKMT_SEGMENTSIZEINFO`。这是我们 `NtQuerySystemInformation` 路线之外唯一不依赖厂商 SDK 的逐进程 GPU 统计方式。
- `plugins/HardwareDevices/power.c`、`powergraph.c`：电源与电池曲线单独成页，可以对照我们的电池页布局。

### ActivityWatch aw-watcher-window（macOS / Windows / Linux，Swift + Python，MPL-2.0）

`aw_watcher_window/macos.swift` 是 macOS 前台窗口采集的完整实现，走辅助功能（Accessibility）而不是录屏：

- `NSWorkspace.shared.notificationCenter.addObserver(... didActivateApplicationNotification ...)` 拿前台应用，`NSWorkspace.shared.frontmostApplication` 取 bundle id 与 pid。
- `AXUIElementCreateApplication(pid)` 加 `AXUIElementCopyAttributeValue(kAXFocusedWindowAttribute)` 取窗口元素，再读 `kAXTitleAttribute`。浏览器标签页 URL 是沿 `kAXChildrenAttribute` 找 `kAXURLAttribute`（代码里的 `geckoURL`）。
- 需要「辅助功能」授权，未授权时 `AXIsProcessTrusted()` 为假，它会弹系统授权引导；`macos_permissions.py` 单独处理这条路径。
- 附带 `macos_applescript.py`、`macos_jxa.py`、`macos_cli.py` 三种降级实现，可以对照它们各自能拿到什么字段。

如果 TCMT 要做「当前前台应用 / 窗口标题」，这是唯一不用录屏权限的路子，代价是辅助功能授权。

### SysWatch（macOS / Linux，Rust，MIT）

重点在留存与落盘，不在采集。

- `src/recording.rs`：每 tick 一条记录，写入前把 `name`/`cmd`/`user` 三个字符串按块去重（同一压缩块内只存一次，后续用索引引用），整块 zstd 压缩后按 `u32 长度 + 压缩数据` 追加写入；读到坏记录或坏块就停在那里并保留之前的内容，被中断的文件仍可读。TCMT 现在按数组下标存历史，进程进出会让下标错位串线，这个「身份 + 去重 + 块压缩」的格式正好解决。
- `src/collect/ring.rs`：固定容量 `VecDeque`，`new(cap)` 只预分配 `PREALLOC` 条，满了才逐步扩容，避免大容量直接占内存。
- `src/owner_only.rs`：新建文件 `FILE_MODE = 0o600`、目录 `DIR_MODE = 0o700`，`atomic_file.rs` 用临时文件 + rename 落盘，崩溃不留半个文件。
- `src/collect/proc_gpu.rs`：macOS 逐进程 GPU 用 Metal 的 `Device::process_utilization_stats(0)`，返回一个时间窗内的样本；这是我们 IOAccelerator 路线之外的另一条。
- `src/collect/proc_bandwidth.rs`：逐进程网络带宽。

### Stats（macOS，Swift，MIT）

macOS 上模块最全的同类工具，40k 星，模块就是 Battery、Bluetooth、CPU、Disk、GPU、Net、RAM、Sensors、Clock、Remote。

- `Modules/Sensors/reader.m`：用私有 `IOHIDEventSystemClientCreate` 加 `IOHIDEventSystemClientSetMatching`（PrimaryUsagePage / PrimaryUsage）读温度，配 `IOHIDServiceClientCopyEvent(kIOHIDEventTypeTemperature)`；服务拓扑每 60 秒重发现，缺事件时 5 秒重试。和 btop 的 `sensors.cpp` 同一路子，但它是 Objective-C，可以直接对照我们的 `TemperatureWrapper`。
- `SMC/smc.swift`：完整的用户态 SMC 客户端，`SMCKeyData_t`、`keyInfoCache`、`getValue`/`getStringValue`/`getAllKeys`（用 `#KEY` 枚举全部键），对 `FS! `、`F0Md`、`F1Md` 这类风扇模式键做了特殊处理（四个字节全零也当有效值返回）。我们的 SMC 读取可以拿它当参照。
- `SMC/Helper/main.swift`：LaunchDaemon 加 NSXPC 的特权助手，提供 `setFanMode(id:mode:)`、`setFanSpeed(id:value:)`、`resetFanControl`，通过 `fan <id> -m/-v` 调用外部 smc 工具。风扇控制要 root，这就是它的实现方式。
- `Modules/GPU/reader.swift`：`kIOAcceleratorClassName` 的 `PerformanceStatistics` 字典加 IOReport 订阅（`IOReportCopyChannelsInGroup`、`IOReportCreateSubscription`、`IOReportCreateSamples`），ANE 与帧率各自独立订阅，可对照我们的 `GpuInfo`。
- 结论：它是 macOS 侧最好的对照物，尤其是 SMC 键处理和 HID 温度两条线。

### macmon（macOS Apple Silicon，Rust，MIT）

无需 sudo 的实时监控，带 TUI、JSON 和 Prometheus 输出，2.2k 星。

- `src/sources.rs`：把 IOReport、IOHID、CoreFoundation、SMC 的符号声明整理在一起（`IOReportChannelGetGroup`、`IOReportChannelGetSubGroup`、`IORegistryEntryCreateCFProperty` 等），是「dlsym 方式用私有框架」的干净写法。
- `src/clpc.rs`：能量通道名直接是 `"CPU Energy"`、`"GPU Energy"`、`"ANE"`、`"DRAM"`、`"DCS"`、`"Package Energy"`，并带 27 系列芯片的索引差异映射；这正是我们 `PowerMonitor_mac.mm` 里 `"Energy Model"` 分组下要找的通道。
- `src/fallback.rs`、`src/diagnostics.rs`：指标拿不到时的降级与自检输出，值得借鉴它的错误处理粒度。
- 结论：如果要做「Energy Model 分域直读」，这是最短的参考路径。本项目此前的采集实现已经参考过它。

### smctemp（macOS，C++，GPL-2.0）

按芯片型号选温度传感器键的最小实现，112 星，2026-04 更新。许可证是 GPL-2.0，不能抄代码，但键名与机型对应关系是可以直接用的公开知识。

- `getCPUModel()` 读 `machdep.cpu.brand_string`，再按 `m1`…`m5` 分支给出各自的传感器集合：Apple Silicon 的 CPU die 键是 `Tp01`、`Tp05`、`Tp09`、`Tp0D`、`Tp0f`、`Tp0j`、`Tp0r` 等，Intel 用 `TC0D`/`TC0E`/`TC0F`/`TC0P`（依次为 die、核心、核内、proximity）。
- GPU 温度按代际分：M4 是 `Tg0D`、`Tg0P`、`Tg0X`、`Tg0j`，M3 再加 `Tg0b`、`Tg0v`，M2 与 M1 各自不同；M5 换到 `Tg0U`、`Tg0X`、`Tg0d`、`Tg0g`、`Tg0j`、`Tg1Y`、`Tg1c`、`Tg1g`。
- 取值策略：逐个读，`IsValidTemperature` 用合理区间过滤（避免未接入的键返回 0 或 255），再把有效值求平均；单一键读失败不影响整体。`GetCpuTemp()` 先用 `TC0D`/`TC0E`/`TC0F`/`TC0P` 逐个尝试，再退回逐代列表。
- 对 TCMT 的意义：我们的温度读取如果写死了键名，换机型就会缺项；这份按代际列键的做法可以直接照搬「先试主键、再按型号列表平均」的策略。

### smcutil 与 SMCKit

- `glexey/smcutil`（C，2015）与 `hack-different/smcutil`（Ruby，MIT，2022 停更）都只是命令行读键工具，信息量不如 smctemp。
- `beltex/SMCKit`（Swift，MIT，498 星）是干净的 SMC 读写库，但 2020 年后没再更新，Apple Silicon 支持不完整，只适合看 API 设计。

### mactop（macOS Apple Silicon，Go，MIT）

1.7k 星，2026-11-30 更新，无 sudo 采集、带 TUI 与 Prometheus 输出，覆盖面比 macmon 商用化一些。

- `internal/app/metrics.go`：`SocMetrics` 把功耗拆成 `CPUPower`、`GPUPower`、`ANEPower`、`DRAMPower`、`GPUSRAMPower`、`SystemPower`、`TotalPower`，并对每项做 0 到 1000W 的合理性过滤，最后用「总分量与系统功耗」倒推 `SystemPower`；这就是我们 `PowerMonitor_mac.mm` 想做的分域拆分。
- GPU 频率直接出 MHz，DRAM 带宽按方向分开，另有 `internal/app/history_charts.go` 的滚动图。
- `internal/app/memory_pressure.go`：读 XNU 的 `memorystatus_vm_pressure_level`，映射成活动监视器那套 normal/warning/critical 标签，还用 used、swap、compressed 估一个百分比用于曲线平滑。我们目前只有内存占用，没有「内存压力」这一维。
- `internal/app/ports.go` 与 `netfilter.go`：逐进程监听端口与连接，属于我们没有的进程网络归属。
- `internal/app/fan_cli.go`：`--fan-set` / `--fan-auto` 直接写 SMC 风扇键，必须 root；写用 fpe2 定点数，写完回读校验，容忍量化误差。这是风扇控制的可复刻实现。

### SiliconScope（macOS，Swift，MIT）

1k 星，2026-12 更新，单体机监控之外还做了机队。

- `FleetMonitor.swift`：机队走 HTTP 拉取 agent 暴露的 `MachineMetrics`，注释里写明传输层以后可以换成 agent 推送；并发用 task-group，避免卡 UI。
- 配对模型值得直接抄：每台机器一个 pairing token，首次连接做 TOFU 证书固定（pin 与 token 一起按 pairing key 存），agent 返回 401 就进入 `needsPairing` 状态要求输入 token；`FleetPairingStore` 负责持久化。
- `LinuxServerView.swift` 说明它把 Linux 服务器当同一类节点接入，和我们的「采集端 + 服务端」方向一致。

### 其余 macOS 项目（价值较低）

- MenuMeters（yujitach/MenuMeters，Objective-C，GPL-2.0，3k 星，2026-10 还在更新）：老牌菜单栏监控，实现思路与 Stats 重合，GPL 只能看。
- asitop（tlkh/asitop，Python，MIT，4.6k 星）：`powermetrics` 的封装，要 sudo，2024 年后未更新，只适合看指标口径。

### LibreHardwareMonitor（Windows，C#，MPL-2.0）

本项目早先参考过它，驱动层现在已经和它走到同一条路：它从 WinRing0 换成了 PawnIO，我们也是 PawnIO（`src/core/memory/PawnIOWrapper.cpp`）。所以它剩下的价值在传感器表，不在驱动。

- `Hardware/Motherboard/Lpc/`：Nuvoton `Nct677X.cs`、ITE `IT87XX.cs`、Winbond `W836XX.cs`、Fintek `F718XX.cs`，覆盖台式机主板上风扇转速、电压、温度；`EC/` 下有 `WindowsEmbeddedController.cs` 与 `IT879xEcioPort.cs` 处理笔记本 EC；`Ipmi.cs` 走 BMC。
- `Hardware/Cpu/Amd17Cpu.cs`、`Amd10Cpu.cs`、`Amd0FCpu.cs`：按家族分文件，读 `MSR_PWR_UNIT`、`MSR_PKG_ENERGY_STATUS` 出包功耗，用 SMN 读 Tctl/Tdie，还给出 Core (Tctl)、Core (Tdie)、Core (Tctl/Tdie)、Core (SVI2 TFN) 电压与平均有效频率这些传感器命名。
- `Hardware/Psu/`、`Hardware/Cooler/`：Corsair 电源、Aquacomputer、Arctic 风扇控制器的串口/厂商协议实现，属于我们没有的整类。
- 对 TCMT 的意义：Windows 侧的风扇与电压目前只有 NVML 和零散的 PawnIO 读取，缺的是 Super I/O 与 EC 的芯片表；这份代码就是那张表，但要注意 Super I/O 需要端口 I/O，必须走 PawnIO 模块，不能直接用 WinRing0。

### PresentMon（Windows，C++，MIT）

Intel 的呈现与帧时间采集，2.7k 星，2026-12-08 还在更新，是我们 ETW 方向最完整的参考。

- `PresentData/ETW/`：手工声明了 `Microsoft_Windows_DXGI.h`、`Microsoft_Windows_D3D9.h`、`Microsoft_Windows_Direct3D12.h`、`Microsoft_Windows_DxgKrnl.h`、`Microsoft_Windows_Dwm_Core.h`、`Microsoft_Windows_Win32k.h`、`Microsoft_Windows_Kernel_Process.h`、`NT_Process.h`，还有厂商侧的 `NV_DD.h`、`Nvidia_PCL.h`、`Intel_PresentMon.h`。这是「哪些 provider 能拿到帧与 GPU 信息」最直接的清单。
- 采集口径：每个 present 事件带进程、交换链、呈现模式（Composed、Hardware、DXGI flip 等）、帧时间、GPU busy 时间、显示延迟；`GpuTrace.cpp`、`NvidiaTraceConsumer.cpp` 分别处理 D3D 与 NVIDIA 两套跟踪。
- 对 TCMT 的意义：我们的 `src/core/etw/EtwMonitor.cpp` 只有 233 行，`Start()` 在非 Windows 分支直接 `lastError_ = "ETW not available"`，基本是占位；要做逐进程 GPU 或帧时间，PresentMon 的 provider 清单与解析方式可以直接照搬。

### ETW 的库与工具（Windows）

- `microsoft/krabsetw`（C#，MIT，820 星，2026-12-08 更新）：Microsoft 官方的 ETW 消费库，`krabs::trace`、`krabs::provider`、`krabs::parser` 三层封装，事件 schema 解析写得很完整，适合对照我们自己手写 `EVENT_TRACE_LOGFILE` 的解析。
- `google/UIforETW`（C++，Apache-2.0，1.6k 星）：trace 会话管理与图形化浏览，属于工具而非采集实现，价值在「会话怎么配、事件怎么呈现」。
- `NtApiDotNet`（Apache-2.0，James Forshaw）：NT 原生 API 封装，进程、句柄、令牌、对象目录都能枚举；如果要做 System Informer 那种句柄视图，这是最短路径。

### 本轮 Windows 侧结论

- 已有：PawnIO 驱动的 MSR/SMBus 读取、Ryzen SMU、Intel MCHBAR/OOBMSM、NVML、D3DKMT 逐进程 GPU。
- 缺：Super I/O 与 EC 的传感器表（风扇、电压、笔电温度）、ETW 的实时消费（现在是占位）、逐进程帧时间与呈现模式、句柄视图、服务与启动项清单。

---

## 15. 官方文档摘记

这一节只记厂商文档里能直接定性的事实，来源用 docs_Decomposer 的 CLI 取（`npm run process -- <url>`）。

### Windows：D3DKMT_QUERYSTATISTICS

- 文档页现在只写一句「D3DKMT_QUERYSTATISTICS is reserved for system use. Do not use.」，成员表也被撤掉；能查到的只有结构签名与类型枚举。
- 类型枚举仍然完整：`D3DKMT_QUERYSTATISTICS_ADAPTER`、`_PROCESS`、`_PROCESS_ADAPTER`、`_SEGMENT`、`_PROCESS_SEGMENT`、`_NODE`、`_PROCESS_NODE`、`_VIDPNSOURCE`、`_PROCESS_VIDPNSOURCE`、`_PROCESS_SEGMENT_GROUP`，以及 2 系列（`_ADAPTER2`、`_SEGMENT2`、`_PROCESS_ADAPTER2`、`_PROCESS_SEGMENT2`、`_PROCESS_SEGMENT_GROUP2`）和 `_SEGMENT_USAGE`、`_SEGMENT_GROUP_USAGE`、`_NODE2`、`_PROCESS_NODE2`。
- 结论：逐进程 GPU 走 D3DKMT 就必须自己维护头文件里的结构定义，文档本身不再保证兼容。

### Windows：GPU Engine 性能计数器

- 官方参考页没有单列 `GPU Engine` 计数器集的文档，实际用法只散在问答与第三方实现里：路径是 `\GPU Engine(<instance>)\Utilization Percentage`，实例名形如 `pid_1234_engtype_3D_0`，全名还带 `luid_0x..._phys_..._engtype_...`。
- 实例名由系统与驱动决定，必须用 `PdhEnumObjectItemsW` 枚举后再 `PdhAddCounterW`，不能自己拼；逐进程用量就是筛出含 `pid_<pid>` 的实例求和。
- 任务管理器显示的是「最忙引擎」而不是所有引擎平均，这一点与我们的口径要对齐。
- WMI 侧对应 `Win32_PerfFormattedData_GPUPerformanceCounters_GPUEngine`，另有 `GPU Adapter Memory`、`GPU Process Memory` 两个计数器集；需要 WDDM 2.0 以上，本地化系统要用 `PdhAddEnglishCounterW`。

### Apple：Endpoint Security

- C API，客户端可以向系统「授权待处理事件」或「接收已发生事件通知」，事件包括进程执行、挂载文件系统、fork、发送信号。
- **当前状态：不可用。** 本项目使用非付费开发者账号，`com.apple.developer.endpoint-security.client` 是受限权限，需要付费账号单独申请并按案例审批；没有该权限时 `es_new_client` 直接返回 `ES_NEW_CLIENT_RESULT_ERR_NOT_ENTITLED`（返回码 3），本地构建拿不到任何事件。仅在 SIP 关闭的虚拟机里可以 ad-hoc 签名加该 entitlement 做研究验证，不能作为发布路径。
- 需要 `com.apple.developer.endpoint-security.client` 权限，属于要向 Apple 申请的那一类，不能自行开启。
- 我们的 macOS 采集目前全是轮询，这条是唯一的事件驱动替代路径，但门槛在授权。
- 实际可见的数据（按 `es_message_t` 与 `es_process_t` 文档）：每条消息带事件类型、时间、版本；进程侧有 `audit_token`、`executable`、`is_platform_binary`、`start_time`、`ppid`、`original_ppid`、`group_id`、`session_id`、`tty`、`codesigning_flags`、`cdhash`/`cdhash_full`、`signing_id`、`team_id`、`responsible_audit_token`、`parent_audit_token`、`coalition`、`cs_validation_category`；EXEC 事件额外给 `target`、`script`、`cwd`、`image_cputype`/`image_cpusubtype`、`last_fd`，以及 macOS 11 起的 `es_exec_arg`/`es_exec_env`/`es_exec_fd` 逐个访问器（argv、环境变量、打开的文件描述符）；OPEN 给文件路径与打开标志、CREATE 给模式与属主、WRITE 给目标文件（不含内容）、SIGNAL 给信号编号、MOUNT 给挂载点与选项。看不到的是 TCP/UDP 连接（只有 UDS）、屏幕与键盘、文件内容本身。
- 补充工程细节（来自一篇中文实践文章，2024-02）：框架从 Catalina 起替代 Kauth KPI，用户态用 `es_new_client` 连接，`es_subscribe` 订阅事件集；事件分 AUTH（可拦截放行）与 NOTIFY（事后告警）两大类，已有上百种，进程、文件系统、内存映射、时钟、内核、套接字都有覆盖。没订阅的事件等于隐式放行；早期启动的客户端必须在截止期前发就绪信号，过期后第三方程序自动放行。网络连接事件不在这里，只有 Unix 域套接字（`UIPC_BIND`/`UIPC_CONNECT`），网络要走 Network Extension。除 entitlement 外还需要用户授予「完全磁盘访问」，托管设备上要靠 MDM 下发配置描述文件。

### Linux：/proc/<pid>/io

- `rchar` / `wchar`：进程通过 `read()`/`pread()`、`write()`/`pwrite()` 传输的字节数，包含 tty IO，且不管是否真的落盘（可能命中 pagecache）。
- `syscr` / `syscw`：读、写系统调用次数。
- `read_bytes` / `write_bytes`：真正到达存储层的字节数，`read_bytes` 在 `submit_bio()` 层统计，`write_bytes` 在脏页产生时统计。
- `cancelled_write_bytes`：因截断而没有发生的写入量，可能让统计出现「负 IO」；32 位机器上读这些 64 位计数器存在竞态。
- 结论：进程面板要分「逻辑 IO」和「物理 IO」两栏，直接映射 `rchar/wchar` 与 `read_bytes/write_bytes`，不要混用。

### docs_Decomposer 的使用边界

- `npm run process -- <url>` 对 Microsoft Learn 的参考页、Kernel 文档的 `proc.html`、Apple 的 DocC 页面都能解析出完整章节树。
- JS 渲染的页面（例如 Learn 的 Q&A 讨论页）只会返回标题，得到 `browser-rendered` 级别的空文档；man7.org 的 HTML 会把正文压在预格式块里，解析质量差。
- MCP 侧只接受文件系统路径，不抓远程 URL；远程要先用 CLI 落到本地再分析。

---

**注意：**
这份清单是项目探索入口，不是逐个项目的源码审计。真正考虑集成前，应检查项目当前维护状态、许可证、平台支持、权限要求和具体 API。标注“未确认”的许可证、性质或语言，尤其需要到仓库 LICENSE、Release 和构建文件中复核。