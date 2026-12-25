# notcurses MSVC 兼容（2026-12-17）

让 TCMT 的 TUI notcurses 后端在 **Windows + MSVC cl.exe**（非 MinGW）下编译、链接并正确运行。

## 交付物

| 仓库 | 分支 | 最新提交 |
|---|---|---|
| `dongge0210/notcurses` | master | `5502d52` |
| `TCMT-M-client` | `fix/notcurses-msvc-compat` | `c16ecddf` |

## notcurses fork 侧

### 编译期

- 公开/内部头的 GNU `__attribute__` 对 MSVC 定义为空宏；`__MINGW32__` 全部统一为 `_WIN32`（68 处）。
- 新增 `src/compat/msvc/` 垫片：
  - `pthread.h` — Win32 临界区 / 条件变量 / 线程 / once
  - `unistd.h` — POSIX 名称到 UCRT 下划线入口的映射、O_* 宏
  - `term.h` / `curses.h` — terminfo 子集 + `tiparm` 参数展开 + `A_*` 属性位
  - `stdatomic.h` — Interlocked 实现
  - `unictype.h` / `unigbrk.h` / `unistr.h` / `uniwbrk.h` — libunistring 最小实现
  - `msvc_time.h` — 时钟/时间声明
- `compat.c` 的 MSVC 分支实现 `clock_gettime` / `nanosleep` / `clock_nanosleep` / `gettimeofday` / terminfo 查询 / unistring 子集。
- 去掉 MSVC 不认的构造：C99 `[static N]` 形参、`typeof`、`\e` 转义、`small` 撞 Windows SDK 宏、
  `secext.h` + `GetUserNameExA`（改 `GetUserNameA`，去掉 secur32 依赖）、banner 的编译器宏 `#error`、
  日志宏 `##__VA_ARGS__`、`_Atomic` 宏冲突。
- 补齐 `curses_version`、`A_BOLD` / `A_UNDERLINE` / `A_ITALIC`、`nc_strerror()`（`strerror_s`）、
  `nc_sscanf`、`nc_wcrtomb()` / `nc_wcsrtombs()`（`_s` 变体不支持"先查长度"的调用约定，改直接 UTF-16→UTF-8）。
- CMake MSVC 分支：默认只构建 C 核心（关闭 C++ wrappers / demos / tests / FFI / 多媒体）、compat include 前置到所有目标、
  跳过 libunistring 探测、无 zlib 时 kitty 图形非压缩降级、安装规则（PKGCONFIG_DIR、空 man 列表、RUNTIME/ARCHIVE）。

### 运行期

| 问题 | 根因 | 修复 |
|---|---|---|
| 启动时终端查询应答被回显、输入行缓冲 | `cbreak_mode()` 被 `#ifndef _WIN32` 包住，Windows 从不调用，而 `windows.c` 注释称由它处理 ECHO/LINE_INPUT | `prepare_windows_terminal()` 后立即 `cbreak_mode()`，并保存/恢复控制台输入模式 |
| 取消线程时持锁不放、CRT 损坏 | `pthread_cancel` 用 `TerminateThread`，`pthread_cleanup_push/pop` 是空宏 | 协作式取消（置标志 + 唤醒条件变量）+ 真实线程局部 cleanup 栈；`TerminateThread` 仅作最后兜底 |
| 非 BMP 输入被拒 | `mbrtowc` 的 `wchar_t` 在 MSVC 是 16 位 | Windows 分支直接解码 UTF-8 到 `ncinput.id`（uint32_t），拒绝超长编码/代理项/越界 |
| 边框与字形降级为 ASCII | `caps.utf8` 取自 locale，MSVC 的 `setlocale(".UTF8")` 在旧运行库上不可用 | Windows 下信任 `SetConsoleOutputCP(CP_UTF8)`，强制 `caps.utf8 = true` |
| 拉伸窗口后布局错乱 | Windows 无 SIGWINCH，CRT 读不到 `WINDOW_BUFFER_SIZE_EVENT` | 输入线程轮询控制台窗口矩形（100ms 唤醒），变化时合成 `SIGWINCH` 语义 |
| media wrapper 链接失败 | `notcurses-core-static` 的 `OUTPUT_NAME` 与 DLL 导入库同名、互相覆盖 | MSVC 下静态库改名 `notcurses-core-static` |

## 父仓集成

- Windows 默认启用 notcurses：CMake 与 MSBuild 均默认 `TCMT_TUI_NOTCURSES`，
  `TCMT.vcxproj` 默认编译 `NotcursesCompat.cpp` 并链接 `notcurses-core.lib`（`/p:TCMT_TUI_NOTCURSES=0` 回退 PDCurses）。
- `cmake/Notcurses.vcxproj`：跟随 `$(DefaultPlatformToolset)`、兜底 v143（原来钉死 v145，本机无该工具集时 MSBuild 跳过构建、
  不产出库 → `LNK1181`）；补 `Debug|Win32` / `Release|Win32`；`TCMT.sln` 接入并把 x86 组合映射到 Win32。
- TUI 适配层（`src/tui/`）：
  - `is_termresized()` 原恒返回 0，且 notcurses 构建下 `__PDCURSES__` 未定义、resize 块落到 `ioctl(TIOCGWINSZ)`（Windows 没有）
    → 改为消费 `NCKEY_RESIZE`，`TuiApp.cpp` 增加 notcurses 分支。
  - `clear()` / `clearok(TRUE)` 触发全量 `notcurses_refresh()`（curses `clear()` 的语义），避免终端丢输出时残留旧 cell。
  - 调色板索引转 xterm RGB 后输出（legacy conhost 用自己的深色调色板解释 16 色索引）。
  - **Windows 控制台语义色隔离**在 `src/tui/WindowsConsolePalette.h`（仅 `_WIN32` 编译，其他平台是返回 `false` 的内联桩）：
    固定 TUI 语义角色的显式 RGB —— 强调蓝/详情图与使用率条（pair 6、bright blue 槽 12）用浅蓝 `#7CB8FF`，
    警告/温度（pair 3、yellow 槽 3）用琥珀 `#FFD75F`，关键红 `#FF6B6B`，绿 `#5FD75F`、青 `#5FD7FF`、白 `#E6EDF3`。
    原因：经典 PowerShell conhost 的旧 16 色表偏暗且按 BGR 顺序，槽 12 会渲染成紫色、槽 3 会压成深蓝；
    Windows Terminal 则跟随用户配色，且无 truecolor 时 notcurses 会把 RGB 再量化回槽位。
    `NotcursesCompat.cpp` 的通用路径保持平台无关，只先询问这张表。
  - notcurses 后端下强制 UTF-8，仅 `TCMT_ASCII` 可显式降级。
- CI：常规 `.github/workflows/build.yml` 的 Windows job 直接构建 `TCMT.sln`（已含 `cmake/Notcurses.vcxproj`），
  不再维护单独的 notcurses 工作流（开发期的 `notcurses-msvc.yml` 已验证后移除）。

## CI 证据

真实 cl.exe、**严格编译**（已移除 `_CRT_SECURE_NO_WARNINGS` / `_CRT_NONSTDC_NO_WARNINGS` /
`_CRT_DECLARE_NONSTDC_NAMES` / `DisableSpecificWarnings`，无任何 `#pragma warning(disable)`）：

- run `49995553575`（父仓 `5b47fe73` / fork `5502d52`）13 步全绿
- run 覆盖 `1e8b3d51`（TUI 适配层修复）同样 13 步全绿
- run `49998966966`（`ef4be80d`）与 run `49999614923`（`c16ecddf`）同样 13 步全绿
- run `50039557385`（`5e5beab4`）14 步全绿，含新增的 `Build TCMT.exe against notcurses (full link)`
  （从子模块现编 zstd / libpsl / curl 后完整链接 TCMT.exe）

覆盖范围：notcurses `notcurses-core-static` / `notcurses-core`(DLL) / media wrapper、
`Notcurses.vcxproj`(MSBuild)、「Link against notcurses-core.lib the way TCMT does」、
「Compile TCMT's TUI sources against notcurses」、「Compile all of TCMT against notcurses (no link)」。

## 未闭合

1. **刷新率过慢** — 需要帧耗时数据定位（TCMT 主循环 `refresh()` + 30ms sleep，每次 `notcurses_render` 全屏 diff）。
   `NotcursesCompat.cpp` 已加 `TCMT_RENDER_STATS=1` 计时开关：每 2 秒往日志写一行
   `notcurses: ... frames=... call avg=...ms ... renders=... render avg=...ms raster avg=...ms writeout avg=...ms bytes=...`，
   Windows 上带该环境变量启动一次即可把结果贴回来定位。
2. **非 debug 下 Windows Terminal / PS 判断** — `main_windows.cpp` 的 relaunch（读 `WT_SESSION`）与
   ConPTY 自托管路径（管理员时）需具体现象才能定位。
3. **TCMT 完整 exe 链接** — 已闭合：开发期临时工作流的完整链接步骤在 `5e5beab4` 上通过（run `50039557385`），
   由 `TCMT.vcxproj` 的 PreBuildEvent 从子模块现编 zstd / libpsl / curl 后完整链接；该临时工作流已移除，常规 `build.yml` 的 Windows 构建走 `TCMT.sln`。

## 关键教训

- MSBuild 工程**不能省略** `<PlatformToolset>`（会回退 v100 报 MSB8020），也**不能钉死版本**（本机缺该工具集时静默跳过构建）。
  用 `$(DefaultPlatformToolset)` + 兜底。
- MSVC 对**数据**符号要求消费端 `__declspec(dllimport)`；静态库与导入库同名会静默链接到导入库。
- 伪 MSVC（clang + fake SDK）语法检查抓不到 Windows SDK 宏冲突（`small`）、C99 `[static N]` 形参等，真实 cl.exe 才会暴露。
