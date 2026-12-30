#pragma unmanaged

#pragma comment(linker, "/STACK:8388608")  // Set stack size

/*
If you see warning MSB8077: Some files are set to C++/CLI but "Enable CLR Support for Single File" property is not defined.
Please ignore this warning - the project structure doesn't support this scenario
*/
// Do NOT include winsock2.h here - it breaks other headers that include windows.h first
// Network headers are included in the platform-specific source files instead
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

// Manual GUID definition — bypasses LNK2001 for GUID_DEVINTERFACE_USB_HUB
const GUID GUID_DEVINTERFACE_USB_HUB = {
    0xf18a0e88, 0xc30c, 0x11d0, { 0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8 }
};
#include <sddl.h>
#include <Aclapi.h>
#include <conio.h>
#include <eh.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <utility>
#include <thread>
#include <io.h>
#include <fcntl.h>
#include <algorithm>
#include <vector>
#include <mutex>
#include <atomic>
#include <locale>
#include <new>
#include <memory>
#include <stdexcept>

#include "core/cpu/CpuInfo.h"
#include "core/gpu/GpuInfo.h"
#include "core/memory/MemoryInfo.h"
#include "core/network/NetworkAdapter.h"
#include "core/os/OSInfo.h"
#include "core/process/ProcessMonitor.h"
#include "core/Utils/Logger.h"
#include "core/Utils/UserIdentity.h"
#include "core/Utils/TimeUtils.h"
#include "core/Utils/ThreadName.h"
#include "core/Utils/WinUtils.h"
#include "core/Utils/WmiManager.h"
#include "core/disk/DiskInfo.h"
#include "core/disk/SmartReader.h"
#include "core/Utils/TpmBridge.h"
#include "core/DataStruct/DataStruct.h"
#include "core/DataStruct/SharedMemoryManager.h"
#include "core/IPC/IPCServer.h"
#include "core/history/HistoryLogger.h"
#include "core/usb/UsbInfo.h"
#include "core/wifi/WiFiInfo.h"
#include <USBMonitor.h>
#include "core/bluetooth/BluetoothInfo.h"
#include "core/notifications/DeviceChangeNotifier.h"
#include "core/MCP/MCPServer.h"
#include "core/MCP/StandardTools.h"
#include "core/IPC/IPCClient.h"
#include "core/temperature/TemperatureWrapper.h"
#include "core/power/PowerInfo.h"
#include "core/cpu/CpuTempReader.h"
#include "core/coordinator/ModuleCoordinator.h"
#include "tui/TuiApp.h"
#include "tui/LogWindow.h"
#include "core/Config/ConfigManager.h"
#include "core/ServerProbe.h"
#include <fstream>
#include <cstdio>

#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "user32.lib")

std::atomic<bool> g_shouldExit{false};

// Why the process is going down. First cause wins.
// 0 normal / TUI quit, 1 Ctrl+C, 2 Ctrl+Break, 3 console close, 4 logoff,
// 5 system shutdown, 6 build request, 7 unhandled exception.
std::atomic<int> g_exitCause{0};

static const char* ExitCauseText(int cause) {
    switch (cause) {
    case 1: return "interrupted by Ctrl+C";
    case 2: return "interrupted by Ctrl+Break";
    case 3: return "console window closed";
    case 4: return "user logged off";
    case 5: return "system shutting down";
    case 6: return "build requested by the build script, the binary is being relinked";
    case 7: return "unhandled exception, see the FATAL line above";
    default: return "normal shutdown (quit from the TUI)";
    }
}

// ── Server push (tcmt-server) — settings edited in the TUI (press S), ──
// ── persisted to <exe-dir>\system_monitor.json (server.*).              ──
static ConfigManager& GetServerCfg() {
    static ConfigManager cfg(WinUtils::GetExecutableDirectory() + "\\system_monitor.json");
    static const bool loaded = cfg.Load();
    (void)loaded;
    return cfg;
}

struct ServerPushState {
    ServerProbe probe;
    bool enabled = false;
    std::string url = "http://127.0.0.1:8080";
    bool insecure = false;
    int intervalSec = 2;        // hard bounds 1..60
    int64_t intervalMs = 2000;
    bool active = false;
    std::string status = "disabled";
    std::string enroll = "";    // enrollment code sent at registration
    int64_t lastPushMs = 0;
    std::mutex mutex;
    tcmt::ServerSettings pending;
    bool pendingReady = false;
};
static ServerPushState g_push;

// ── Server-pushed config ────────────────────────────────────────────
// Collect table, reporting interval and snapshot filtering live in
// tcmt::app::PushedConfig (main.cpp).
static tcmt::app::PushedConfig g_pushed;

using tcmt::app::JsonSafe;
// 采样间隔，默认沿用 Windows 原来的 1 秒（macOS 默认 500ms，统一间隔另说）。
// RunMonitoringLoop 每轮按这个值做自适应休眠，设置页改动会更新它。
static std::atomic<int> g_sampleIntervalMs{1000};

// ── IPC ConfigSet：Avalonia 设置页改配置的唯一入口 ──
// 服务端只负责搬 JSON；认键、校验、落盘、生效在这里。没有白名单的话，
// 客户端一个请求就能把 os.version / cpu.name 这类运行时快照写进配置文件。
namespace {

// Avalonia settings page → ConfigSet. Whitelist, type checks and saving live
// in tcmt::app::ApplyClientConfigSet; applying to the probe stays here because
// only main owns g_push.
void ApplyClientConfigSet(const std::string& payload, tcmt::ipc::IPCServer& ipcServer) {
    auto& cfg = GetServerCfg();
    const auto res = tcmt::app::ApplyClientConfigSet(payload, cfg);
    if (res.applied == 0) return;

    // The monitoring loop reads the atomic, not the config file.
    const int ms = cfg.GetInt("sampling.intervalMs", g_sampleIntervalMs.load());
    g_sampleIntervalMs.store(tcmt::app::ClampSampleIntervalMs(ms));

    tcmt::ServerSettings s;
    s.enabled     = cfg.GetBool("server.enabled", false);
    s.url         = cfg.GetString("server.url", "");
    s.insecure    = cfg.GetBool("server.insecure", false);
    s.intervalSec = cfg.GetInt("server.intervalSec", 2);
    // Only when the client sent it: an unrelated change must not look like an
    // enrollment change and wipe the cached token.
    if (res.enrollProvided) {
        s.enroll = cfg.GetString("server.enroll", "");
    } else {
        std::lock_guard<std::mutex> lock(g_push.mutex);
        s.enroll = g_push.enroll;
    }
    {
        std::lock_guard<std::mutex> lock(g_push.mutex);
        g_push.pending = s;
        g_push.pendingReady = true;
    }

    Logger::Info("IPC: client change " + std::to_string(res.applied) +
                 " config(s), saved and applied");
    ipcServer.BroadcastConfigSnapshot();
}

}  // namespace

static std::atomic<bool> g_monitoringStarted{false};
static std::atomic<bool> g_comInitialized{false};

static std::mutex g_consoleMutex;

bool CheckForKeyPress();
char GetKeyPress();
void SafeExit(int exitCode);

void SEHTranslator(unsigned int u, EXCEPTION_POINTERS* pExp);
std::string GetSEHExceptionName(DWORD exceptionCode);

void SafeConsoleOutput(const std::string& message);
void SafeConsoleOutput(const std::string& message, int color);
static void StopExitWatchdogCleanly();
BOOL WINAPI ConsoleCtrlHandler(DWORD dwCtrlType) {
    switch (dwCtrlType) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
    {
        // Ctrl+C can be delivered multiple times — only act once, otherwise the
        // exit path gets spammed with "Received shutdown signal" log lines.
        static std::atomic<bool> handled{false};
        if (handled.exchange(true)) return TRUE;
        const int cause = dwCtrlType == CTRL_C_EVENT          ? 1
                        : dwCtrlType == CTRL_BREAK_EVENT      ? 2
                        : dwCtrlType == CTRL_CLOSE_EVENT      ? 3
                        : dwCtrlType == CTRL_LOGOFF_EVENT     ? 4
                                                              : 5;
        int expected = 0;
        g_exitCause.compare_exchange_strong(expected, cause);
        // Ctrl+C / console close are orderly exits requested by the user or
        // the console host. Silence the crash watchdog immediately: cleanup
        // below may take longer than the 5s hard-exit timer, and that forced
        // termination must not be reported as an abnormal exit.
        StopExitWatchdogCleanly();
        // Start the hard-exit timer first: logging and console output can block
        // (console host gone, log mutex held), and the timer must still fire.
        try {
            std::thread([] {
                tcmt::SetCurrentThreadName("exit-timer");
                std::this_thread::sleep_for(std::chrono::seconds(5));
                TerminateProcess(GetCurrentProcess(), 0);
            }).detach();
        } catch (...) {
        }
        Logger::Info(std::string("Received shutdown signal: ") +
                     ExitCauseText(cause) + ", exiting safely...");
        g_shouldExit = true;
        SafeConsoleOutput("Exiting program...\n", 14);
        return TRUE;
    }
    }
    return FALSE;
}

// ── Exit watchdog (Windows) ────────────────────────────────────────────────
// A child process of this exe waits on the parent. A named manual-reset event
// is set on every orderly exit; if the parent disappears without it, the child
// shows a message box and appends a line to system_monitor.log, because the
// parent's own log window is gone by then.
static std::atomic<HANDLE> g_watchdogEvent{nullptr};

static std::wstring Utf8ToWideText(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

static std::string WideToUtf8Text(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

static std::wstring WatchdogEventName(DWORD pid) {
    wchar_t name[64];
    swprintf_s(name, L"Local\\TCMT-M-watchdog-%lu", static_cast<unsigned long>(pid));
    return name;
}

static std::wstring LastLogLine(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string buf;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0) {
        const LONGLONG keep = 16384;
        LARGE_INTEGER pos{};
        pos.QuadPart = size.QuadPart > keep ? size.QuadPart - keep : 0;
        SetFilePointerEx(f, pos, nullptr, FILE_BEGIN);
        buf.resize(static_cast<size_t>(size.QuadPart - pos.QuadPart), '\0');
        DWORD read = 0;
        if (ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &read, nullptr))
            buf.resize(read);
        else
            buf.clear();
    }
    CloseHandle(f);
    const size_t end = buf.find_last_not_of("\r\n");
    if (end == std::string::npos) return {};
    size_t start = buf.rfind('\n', end);
    start = (start == std::string::npos) ? 0 : start + 1;
    return Utf8ToWideText(buf.substr(start, end - start + 1));
}

static void AppendWatchdogLog(const std::wstring& path, const std::wstring& line) {
    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const std::string utf8 = WideToUtf8Text(line);
    DWORD written = 0;
    WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(f);
}

static std::wstring DescribeExitCode(DWORD code) {
    wchar_t buf[128];
    switch (code) {
        case 0xC000013AUL: return L"Ctrl+C, Ctrl+Break, or the console was closed";
        case 0UL:          return L"the process vanished without reporting a reason (Task Manager or an external kill)";
        case 1UL:          return L"terminated by another process (Task Manager, taskkill, or a debugger)";
        case 0xC0000005UL: return L"access violation (0xC0000005)";
        case 0xC0000409UL: return L"stack buffer overrun / fast fail (0xC0000409)";
        case 0xC0000374UL: return L"heap corruption (0xC0000374)";
        case 0xFFFFFFFFUL: return L"terminated with exit code -1 (0xFFFFFFFF) by another process or the debugger";
        default:
            swprintf_s(buf, L"exit code 0x%08lX", static_cast<unsigned long>(code));
            return buf;
    }
}

static int RunExitWatchdog(DWORD ppid, const std::wstring& logPath) {
    // Ctrl+C in a shared console must not take the watchdog down with the app.
    SetConsoleCtrlHandler(nullptr, TRUE);
    HANDLE proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ppid);
    if (!proc) return 0;
    HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, WatchdogEventName(ppid).c_str());
    if (!ev) { CloseHandle(proc); return 0; }   // cannot tell, stay quiet
    HANDLE waits[2] = {proc, ev};
    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    if (w == WAIT_OBJECT_0 + 1) { CloseHandle(ev); CloseHandle(proc); return 0; }
    if (w != WAIT_OBJECT_0) { CloseHandle(ev); CloseHandle(proc); return 0; }
    // The process handle can win the race with the parent setting the event.
    if (WaitForSingleObject(ev, 500) == WAIT_OBJECT_0) {
        CloseHandle(ev);
        CloseHandle(proc);
        return 0;
    }
    DWORD code = 0;
    GetExitCodeProcess(proc, &code);
    CloseHandle(ev);
    CloseHandle(proc);

    const std::wstring reason = DescribeExitCode(code);
    std::wstring last = LastLogLine(logPath);
    // The body buffer is fixed; a long log line (a JSON dump, a path list)
    // must not make swprintf_s hit the invalid-parameter handler.
    if (last.size() > 512) {
        last.resize(512);
        last += L"...";
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[2048];
    swprintf_s(line,
               L"[%04d-%02d-%02d %02d:%02d:%02d][FATAL] watchdog: TCMT-M (PID %lu) ended "
               L"without a clean shutdown: %s\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               static_cast<unsigned long>(ppid), reason.c_str());
    if (!logPath.empty()) AppendWatchdogLog(logPath, line);

    wchar_t body[4096];
    if (last.empty())
        swprintf_s(body,
                   L"TCMT-M (PID %lu) ended without a clean shutdown.\n\n"
                   L"Reason: %s\n\nLog file: %s",
                   static_cast<unsigned long>(ppid), reason.c_str(), logPath.c_str());
    else
        swprintf_s(body,
                   L"TCMT-M (PID %lu) ended without a clean shutdown.\n\n"
                   L"Reason: %s\n\nLast log line:\n%s\n\nLog file: %s",
                   static_cast<unsigned long>(ppid), reason.c_str(), last.c_str(), logPath.c_str());
    MessageBoxW(nullptr, body, L"TCMT-M exit watchdog",
                MB_OK | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
    return 0;
}

static void StartExitWatchdog(const std::wstring& logPath) {
    // The debugger owns the process lifetime: stopping a debugging session
    // terminates the process (usually with 0xFFFFFFFF) and any child process,
    // so a watchdog here would fire on every normal Stop Debugging.
    if (IsDebuggerPresent()) {
        Logger::Info("Exit watchdog disabled while a debugger is attached");
        return;
    }
    const DWORD pid = GetCurrentProcessId();
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, WatchdogEventName(pid).c_str());
    if (!ev) return;
    g_watchdogEvent = ev;
    std::wstring exe(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(),
                                      static_cast<DWORD>(exe.size()));
    if (n == 0 || n >= exe.size()) return;
    exe.resize(n);
    std::wstring cmd(exe.size() + 512, L'\0');
    swprintf_s(cmd.data(), cmd.size(), L"\"%s\" --watchdog %lu \"%s\"",
               exe.c_str(), static_cast<unsigned long>(pid), logPath.c_str());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static void StopExitWatchdogCleanly() {
    if (HANDLE ev = g_watchdogEvent.exchange(nullptr)) {
        SetEvent(ev);
        CloseHandle(ev);
    }
}

// Thread-safe console output function implementation
void SafeConsoleOutput(const std::string& message) {
    std::lock_guard<std::mutex> lock(g_consoleMutex);
    try {
        // Use UTF-8 encoding for output
        HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hConsole != INVALID_HANDLE_VALUE) {
            // Ensure input string is not empty
            if (message.empty()) {
                return;
            }
            
            // Convert UTF-8 string to UTF-16 (Wide Character)
            int wideLength = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, nullptr, 0);
            if (wideLength > 0) {
                std::vector<wchar_t> wideMessage(wideLength);
                if (MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wideMessage.data(), wideLength)) {
                    // Use WriteConsoleW to output Unicode text directly
                    DWORD written;
                    WriteConsoleW(hConsole, wideMessage.data(), static_cast<DWORD>(wideLength - 1), &written, NULL);
                    return;
                }
            }
            
            // If UTF-8 conversion fails, fall back to ASCII output
            DWORD written;
            WriteConsoleA(hConsole, message.c_str(), static_cast<DWORD>(message.length()), &written, NULL);
        }
    }
    catch (...) {

    }
}

void SafeConsoleOutput(const std::string& message, int color) {
    std::lock_guard<std::mutex> lock(g_consoleMutex);
    try {
        HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hConsole != INVALID_HANDLE_VALUE) {
            // Save original color
            CONSOLE_SCREEN_BUFFER_INFO csbi;
            GetConsoleScreenBufferInfo(hConsole, &csbi);
            WORD originalColor = csbi.wAttributes;
            
            SetConsoleTextAttribute(hConsole, color);
            
            // Ensure input string is not empty
            if (!message.empty()) {
                // Convert UTF-8 string to UTF-16 (Wide Character)
                int wideLength = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, nullptr, 0);
                if (wideLength > 0) {
                    std::vector<wchar_t> wideMessage(wideLength);
                    if (MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wideMessage.data(), wideLength)) {
                        // Use WriteConsoleW to output Unicode text directly
                        DWORD written;
                        WriteConsoleW(hConsole, wideMessage.data(), static_cast<DWORD>(wideLength - 1), &written, NULL);
                    } else {
                        // If conversion fails, fall back to ASCII output
                        DWORD written;
                        WriteConsoleA(hConsole, message.c_str(), static_cast<DWORD>(message.length()), &written, NULL);
                    }
                }
            }
            
            // Restore original color
            SetConsoleTextAttribute(hConsole, originalColor);
        }
    }
    catch (...) {
        // Ignore console output errors to avoid recursive exceptions
    }
}

// Structured exception handling implementation
std::string GetSEHExceptionName(DWORD exceptionCode) {
    switch (exceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION: return "Access Violation";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "Array Bounds Exceeded";
        case EXCEPTION_BREAKPOINT: return "Breakpoint";
        case EXCEPTION_DATATYPE_MISALIGNMENT: return "Data Type Misalignment";
        case EXCEPTION_FLT_DENORMAL_OPERAND: return "Float Denormal Operand";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "Float Divide By Zero";
        case EXCEPTION_FLT_INEXACT_RESULT: return "Float Inexact Result";
        case EXCEPTION_FLT_INVALID_OPERATION: return "Float Invalid Operation";
        case EXCEPTION_FLT_OVERFLOW: return "Float Overflow";
        case EXCEPTION_FLT_STACK_CHECK: return "Float Stack Check";
        case EXCEPTION_FLT_UNDERFLOW: return "Float Underflow";
        case EXCEPTION_ILLEGAL_INSTRUCTION: return "Illegal Instruction";
        case EXCEPTION_IN_PAGE_ERROR: return "In Page Error";
        case EXCEPTION_INT_DIVIDE_BY_ZERO: return "Integer Divide By Zero";
        case EXCEPTION_INT_OVERFLOW: return "Integer Overflow";
        case EXCEPTION_INVALID_DISPOSITION: return "Invalid Disposition";
        case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "Noncontinuable Exception";
        case EXCEPTION_PRIV_INSTRUCTION: return "Privilege Instruction";
        case EXCEPTION_SINGLE_STEP: return "Single Step";
        case EXCEPTION_STACK_OVERFLOW: return "Stack Overflow";
        default: return "Unknown System Exception (0x" + std::to_string(exceptionCode) + ")";
    }
}

void SEHTranslator(unsigned int u, EXCEPTION_POINTERS* pExp) {
    std::string exceptionName = GetSEHExceptionName(u);
    std::stringstream ss;
    ss << "System Exception: " << exceptionName << " (0x" << std::hex << u << ")";
    if (pExp && pExp->ExceptionRecord) {
        ss << " Address: 0x" << std::hex << pExp->ExceptionRecord->ExceptionAddress;
    }
    
    // Try to safely log
    try {
        if (Logger::IsInitialized()) {
            int expected = 0;
            g_exitCause.compare_exchange_strong(expected, 7);
            Logger::Fatal(ss.str());
            Logger::Flush();  // the process may not survive the rethrow
        } else {
            // If logging system not initialized, output directly to console
            SafeConsoleOutput("FATAL: " + ss.str() + "\n");
        }
    } catch (...) {
        // Last resort, direct output
        SafeConsoleOutput("FATAL: " + ss.str() + "\n");
    }
    
    throw std::runtime_error(ss.str());
}

// Safe exit function
void SafeExit(int exitCode) {
    try {
        Logger::Info(std::string("Exit reason: ") + ExitCauseText(g_exitCause.load()));
        Logger::Info("Starting cleanup process");
        
        // Set exit flag
        g_shouldExit = true;
        
        // Cleanup hardware monitoring bridge
        try {
            TemperatureWrapper::Cleanup();
            Logger::Debug("Hardware monitoring bridge cleanup complete");
        }
        catch (const std::exception& e) {
            Logger::Error("Error cleaning up hardware monitoring bridge: " + std::string(e.what()));
        }
        
        // Cleanup shared memory
        try {
            SharedMemoryManager::CleanupSharedMemory();
            Logger::Debug("Shared memory cleanup complete");
        }
        catch (const std::exception& e) {
            Logger::Error("Error cleaning up shared memory: " + std::string(e.what()));
        }
        
        // Cleanup COM
        if (g_comInitialized.load()) {
            try {
                CoUninitialize();
                g_comInitialized = false;
                Logger::Debug("COM cleanup complete");
            }
            catch (...) {
                Logger::Error("Unknown error cleaning up COM");
            }
        }
        
        Logger::Info("Cleanup complete, exit code: " + std::to_string(exitCode));
        
        // Give logging system time to complete writes
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    catch (...) {
        // Last exception handling to avoid crashing during cleanup
    }

    StopExitWatchdogCleanly();
    exit(exitCode);
}

// Helper functions
// Hardware name translation
std::string TranslateHardwareName(const std::string& name) {
    if (name.find("CPU Package") != std::string::npos) return "CPU Temperature";
    if (name.find("GPU Core") != std::string::npos) return "GPU Temperature";
    return name;
}

// Brand detection
std::string GetGpuBrand(const std::wstring& name) {
    if (name.find(L"NVIDIA") != std::wstring::npos) return "NVIDIA";
    if (name.find(L"AMD") != std::wstring::npos) return "AMD";
    if (name.find(L"Intel") != std::wstring::npos) return "Intel";
    return "Unknown";
}

// Network speed unit
std::string FormatNetworkSpeed(double speedBps) {
    std::stringstream ss;
    ss << std::fixed << std::setprecision(1);

    if (speedBps >= 1000000000) {
        ss << (speedBps / 1000000000) << " Gbps";
    }
    else if (speedBps >= 1000000) {
        ss << (speedBps / 1000000) << " Mbps";
    }
    else if (speedBps >= 1000) {
        ss << (speedBps / 1000) << " Kbps";
    }
    else {
        ss << speedBps << " bps";
    }
    return ss.str();
}

// Time formatting - enhanced exception handling
std::string FormatDateTime(const std::chrono::system_clock::time_point& tp) {
    try {
        auto time = std::chrono::system_clock::to_time_t(tp);
        struct tm timeinfo;
        if (localtime_s(&timeinfo, &time) == 0) {  // Check return value
            std::stringstream ss;
            ss << std::put_time(&timeinfo, "%Y-%m-%d %H:%M:%S");
            std::string result = ss.str();
            
            // Verify result reasonableness
            if (result.length() >= 19 && result.length() <= 25) {  // Basic length check
                return result;
            } else {
                Logger::Debug("Time format result length abnormal: " + std::to_string(result.length()));
            }
        } else {
            Logger::Debug("localtime_s call failed");
        }
    }
    catch (const std::exception& e) {
        Logger::Debug("Exception during time formatting: " + std::string(e.what()));
    }
    catch (...) {
        Logger::Debug("Exception during time formatting - unknown exception");
    }
    return "Time Formatting Failed";
}

std::string FormatFrequency(double value) {
    try {
        // Parameter validation
        if (std::isnan(value) || std::isinf(value)) {
            Logger::Debug("Invalid frequency value: " + std::to_string(value));
            return "N/A";
        }

        if (value < 0) {
            Logger::Debug("Frequency value is negative: " + std::to_string(value));
            return "N/A";
        }

        // Reasonableness check - frequency typically not exceeding 10GHz
        if (value > 10000) {
            Logger::Debug("Frequency value abnormal: " + std::to_string(value) + "MHz");
            return "Abnormal Value";
        }
        
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1);

        if (value >= 1000) {
            ss << (value / 1000.0) << " GHz";
        }
        else {
            ss << value << " MHz";
        }
        return ss.str();
    }
    catch (const std::exception& e) {
        Logger::Debug("Exception during frequency formatting: " + std::string(e.what()));
        return "Formatting Failed";
    }
    catch (...) {
        Logger::Debug("Exception during frequency formatting - unknown exception");
        return "Formatting Failed";
    }
}

std::string FormatPercentage(double value) {
    try {
        // Parameter validation
        if (std::isnan(value) || std::isinf(value)) {
            Logger::Debug("Percentage value invalid: " + std::to_string(value));
            return "N/A";
        }

        // Reasonableness check - percentage typically between 0-100
        if (value < -1.0 || value > 105.0) {
            Logger::Debug("Percentage value abnormal: " + std::to_string(value));
        }
        
        // Limit to reasonable range
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        
        std::stringstream ss;
        ss << std::fixed << std::setprecision(1) << value << "%";
        return ss.str();
    }
    catch (const std::exception& e) {
        Logger::Debug("Exception during percentage formatting: " + std::string(e.what()));
        return "Formatting Failed";
    }
    catch (...) {
        Logger::Debug("Exception during percentage formatting - unknown exception");
        return "Formatting Failed";
    }
}

std::string FormatTemperature(double value) {
    try {
        // Parameter validation
        if (std::isnan(value) || std::isinf(value)) {
            Logger::Debug("Temperature value invalid: " + std::to_string(value));
            return "N/A";
        }

        // Reasonableness check - temperature typically between -50C to 150C
        if (value < -50.0 || value > 150.0) {
            Logger::Debug("Temperature value abnormal: " + std::to_string(value) + "°C");
            if (value < -50.0) return "Too Low";
            if (value > 150.0) return "Too High";
        }
        
        std::stringstream ss;
        ss << static_cast<int>(value) << "°C";  // Display integer temperature
        return ss.str();
    }
    catch (const std::exception& e) {
        Logger::Debug("Exception during temperature formatting: " + std::string(e.what()));
        return "Formatting Failed";
    }
    catch (...) {
        Logger::Debug("Exception during temperature formatting - unknown exception");
        return "Formatting Failed";
    }
}

std::string FormatSize(uint64_t bytes, bool useBinary = true) {
    try {
        const double kb = useBinary ? 1024.0 : 1000.0;
        const double mb = kb * kb;
        const double gb = mb * kb;
        const double tb = gb * kb;

        // Parameter validation - check if at maximum value (usually indicates error)
        if (bytes == UINT64_MAX) {
            Logger::Debug("Bytes at maximum value, may indicate error");
            return "N/A";
        }

        std::stringstream ss;
        ss << std::fixed << std::setprecision(1);

        if (bytes >= tb) ss << (bytes / tb) << " TB";
        else if (bytes >= gb) ss << (bytes / gb) << " GB";
        else if (bytes >= mb) ss << (bytes / mb) << " MB";
        else if (bytes >= kb) ss << (bytes / kb) << " KB";
        else ss << bytes << " B";

        return ss.str();
    }
    catch (const std::exception& e) {
        Logger::Debug("Exception during size formatting: " + std::string(e.what()));
        return "Formatting Failed";
    }
    catch (...) {
        Logger::Debug("Exception during size formatting - unknown exception");
        return "Formatting Failed";
    }
}

std::string FormatDiskUsage(uint64_t used, uint64_t total) {
    if (total == 0) return "0%";
    double percentage = (static_cast<double>(used) / total) * 100.0;
    std::stringstream ss;
    ss << std::fixed << std::setprecision(1) << percentage << "%";
    return ss.str();
}

static void PrintSectionHeader(const std::string& title) {
    SafeConsoleOutput("\n=== " + title + " ===\n", 14); // Yellow
}

static void PrintInfoItem(const std::string& label, const std::string& value, int indent = 2) {
    std::string line = std::string(indent, ' ') + label;
    // Format to fixed width
    if (line.length() < 27) {
        line += std::string(27 - line.length(), ' ');
    }
    line += ": " + value + "\n";
    SafeConsoleOutput(line);
}

// GpuInfo::GpuData → SystemInfo::GpuSpec。muti-card machines need to process each GPU through this function.
static GpuSpec MakeGpuSpec(const GpuInfo::GpuData& gpu) {
    GpuSpec spec;
    spec.name = WinUtils::WstringToString(gpu.name);
    spec.brand = GetGpuBrand(gpu.name);
    spec.driver = gpu.driver;
    spec.memory = gpu.dedicatedMemory;
    spec.memoryPercent = gpu.memoryPercent;
    spec.coreClock = gpu.coreClock;
    spec.temperature = static_cast<double>(gpu.temperature);
    spec.isVirtual = gpu.isVirtual;
    spec.isUnified = gpu.isUnified;
    spec.usage = gpu.usage;
    spec.nvmlIndex = gpu.nvmlIndex;
    spec.coreCount = gpu.coreCount;
    spec.maxClock = gpu.maxCoreClock;
    spec.memClock = gpu.memClock;
    spec.powerMw = static_cast<double>(gpu.powerMw);
    spec.powerLimitMw = static_cast<double>(gpu.powerLimitMw);
    spec.fanPercent = gpu.fanPercent;
    spec.serial = gpu.serial;
    spec.vbios = gpu.vbios;
    spec.cudaVersion = gpu.cudaVersion;
    spec.pcieGen = gpu.pcieGen;
    spec.pcieWidth = gpu.pcieWidth;
    spec.maxPcieGen = gpu.maxPcieGen;
    spec.maxPcieWidth = gpu.maxPcieWidth;
    return spec;
}

// Thread-safe GPU info cache class
class ThreadSafeGpuCache {
private:
    mutable std::mutex mtx_;
    bool initialized_ = false;
    std::string cachedGpuName_ = "No GPU detected";
    std::string cachedGpuBrand_ = "Unknown";
    uint64_t cachedGpuMemory_ = 0;
    uint32_t cachedGpuCoreFreq_ = 0;
    bool cachedGpuIsVirtual_ = false;
    double cachedGpuUsage_ = 0.0;
    // In multi-card machines, the other GPUs previously had no outlet — now the whole set goes into IPC's gpu/json.
    std::vector<GpuSpec> cachedGpus_;

public:
    void Initialize(WmiManager& wmiManager) {
        std::lock_guard<std::mutex> lock(mtx_);
        if (initialized_) return;
        
        try {
            Logger::Info("Initializing GPU info");
            
            GpuInfo gpuInfo(wmiManager);
            const auto& gpus = gpuInfo.GetGpuData();

            // GpuInfo::DetectGpusViaWmi() already logs each GPU — no need to duplicate here
            Logger::Debug("GPU cache: found " + std::to_string(gpus.size()) + " GPU(s) from WMI");
            
            const GpuInfo::GpuData* selectedGpu = nullptr;
            for (const auto& gpu : gpus) {
                if (!gpu.isVirtual) {
                    selectedGpu = &gpu;
                    break;
                }
            }
            
            if (!selectedGpu && !gpus.empty()) {
                selectedGpu = &gpus[0];
            }
            
            if (selectedGpu) {
                cachedGpuName_ = WinUtils::WstringToString(selectedGpu->name);
                cachedGpuBrand_ = GetGpuBrand(selectedGpu->name);
                cachedGpuMemory_ = selectedGpu->dedicatedMemory;
                cachedGpuCoreFreq_ = static_cast<uint32_t>(selectedGpu->coreClock);
                cachedGpuIsVirtual_ = selectedGpu->isVirtual;
                cachedGpuUsage_ = selectedGpu->usage;  // Save GPU usage

                Logger::Info("Selected primary GPU: " + cachedGpuName_ +
                           " (Virtual: " + (cachedGpuIsVirtual_ ? "Yes" : "No") + ")");

                // main graphic card arranged first, the rest follow in original order — consistent with the convention that gpu/0/* in the schema is the primary card.
                cachedGpus_.clear();
                cachedGpus_.push_back(MakeGpuSpec(*selectedGpu));
                for (const auto& gpu : gpus) {
                    if (&gpu == selectedGpu) continue;
                    cachedGpus_.push_back(MakeGpuSpec(gpu));
                }
                if (cachedGpus_.size() > 1) {
                    Logger::Info("GPU cache: carrying " + std::to_string(cachedGpus_.size()) +
                                 " GPUs (primary first)");
                }
            } else {
                Logger::Warn("No GPU detected");
            }
            
            initialized_ = true;
            // Logger::Info("GPU info initialization complete, subsequent loops will use cached info");
        }
        catch (const std::exception& e) {
            Logger::Error("GPU info initialization failed: " + std::string(e.what()));
            initialized_ = true;
        }
    }
    
    void GetCachedInfo(std::string& name, std::string& brand, uint64_t& memory, 
                       uint32_t& coreFreq, bool& isVirtual, double& usage) const {
        std::lock_guard<std::mutex> lock(mtx_);
        name = cachedGpuName_;
        brand = cachedGpuBrand_;
        memory = cachedGpuMemory_;
        coreFreq = cachedGpuCoreFreq_;
        isVirtual = cachedGpuIsVirtual_;
        usage = cachedGpuUsage_;
    }

    // Whole GPU list (the 0th item is the primary card). Returns a copy: giving out a reference while holding the lock is meaningless.
    std::vector<GpuSpec> GetCachedGpus() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return cachedGpus_;
    }
    
    bool IsInitialized() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return initialized_;
    }
};

// ======================== MCP Helpers ========================

// Build schema describing IPCDataBlock fields (for IPCServer + ConnectDirect)
static void BuildWindowsIpcSchema(tcmt::ipc::SchemaHeader& schemaHdr,
                                   std::vector<tcmt::ipc::FieldDef>& fields) {
    schemaHdr.totalSize = sizeof(tcmt::ipc::IPCDataBlock);
    auto addField = [&](const char* name, uint32_t offset, uint16_t size,
                        uint8_t type = (uint8_t)tcmt::ipc::FieldType::Float32,
                        uint32_t count = 0) {
        tcmt::ipc::FieldDef f{};
        f.offset = offset; f.size = size; f.type = type; f.count = count;
        std::strncpy(f.name, name, tcmt::ipc::IPC_FIELD_NAME_LEN - 1);
        fields.push_back(f);
    };
    using FT = tcmt::ipc::FieldType;
    using B = tcmt::ipc::IPCDataBlock;

    // CPU
    addField("cpu/name", offsetof(B, cpuName), sizeof(B::cpuName), (uint8_t)FT::String);
    addField("cpu/cores/physical", offsetof(B, physicalCores), 1, (uint8_t)FT::UInt8);
    addField("cpu/cores/logical", offsetof(B, logicalCores), 1, (uint8_t)FT::UInt8);
    addField("cpu/usage", offsetof(B, cpuUsage), 4);
    addField("cpu/cores/performance", offsetof(B, performanceCores), 1, (uint8_t)FT::UInt8);
    addField("cpu/cores/efficiency", offsetof(B, efficiencyCores), 1, (uint8_t)FT::UInt8);
    addField("cpu/freq/pCore", offsetof(B, pCoreFreq), 4);
    addField("cpu/freq/eCore", offsetof(B, eCoreFreq), 4);
    addField("cpu/freq/base", offsetof(B, cpuBaseFreq), 4);
    addField("cpu/hyperThreading", offsetof(B, hyperThreading), 1, (uint8_t)FT::Bool);
    addField("cpu/virtualization", offsetof(B, virtualization), 1, (uint8_t)FT::Bool);
    addField("cpu/temperature", offsetof(B, cpuTemp), 4);
    addField("cpu/pcore/temperature", offsetof(B, cpuPcoreTemp), 4);
    addField("cpu/ecore/temperature", offsetof(B, cpuEcoreTemp), 4);
    addField("cpu/sampleIntervalMs", offsetof(B, cpuSampleIntervalMs), 4);

    // Memory
    addField("memory/total", offsetof(B, totalMemory), 8, (uint8_t)FT::UInt64);
    addField("memory/used", offsetof(B, usedMemory), 8, (uint8_t)FT::UInt64);
    addField("memory/available", offsetof(B, availableMemory), 8, (uint8_t)FT::UInt64);
    addField("memory/compressed", offsetof(B, compressedMemory), 8, (uint8_t)FT::UInt64);
    addField("memory/swapUsed", offsetof(B, swapUsed), 8, (uint8_t)FT::UInt64);
    addField("memory/swapTotal", offsetof(B, swapTotal), 8, (uint8_t)FT::UInt64);
    addField("memory/ramSpeed", offsetof(B, ramSpeed), 4, (uint8_t)FT::UInt32);
    addField("memory/ramType", offsetof(B, ramType), sizeof(B::ramType), (uint8_t)FT::String);

    // Battery/Power
    addField("battery/percent", offsetof(B, batteryPercent), 4, (uint8_t)FT::Int32);
    addField("battery/acOnline", offsetof(B, acOnline), 1, (uint8_t)FT::Bool);
    addField("power/cpu", offsetof(B, cpuPower), 4);
    addField("power/gpu", offsetof(B, gpuPower), 4);
    addField("power/ane", offsetof(B, anePower), 4);
    addField("power/ane_usage", offsetof(B, aneUsage), 4);

    // OS
    addField("os/version", offsetof(B, osVersion), sizeof(B::osVersion), (uint8_t)FT::String);
    addField("os/model", offsetof(B, hardwareModel), sizeof(B::hardwareModel), (uint8_t)FT::String);

    // GPU (single slot, mapped as gpu/0/ for C# compat)
    addField("gpu/0/name", offsetof(B, gpuName), sizeof(B::gpuName), (uint8_t)FT::String);
    addField("gpu/0/brand", offsetof(B, gpuBrand), sizeof(B::gpuBrand), (uint8_t)FT::String);
    addField("gpu/0/memory", offsetof(B, gpuMemory), 8, (uint8_t)FT::UInt64);
    addField("gpu/0/usage", offsetof(B, gpuUsage), 4);
    addField("gpu/0/memoryPercent", offsetof(B, gpuMemoryPercent), 4);
    addField("gpu/0/isVirtual", offsetof(B, gpuIsVirtual), 1, (uint8_t)FT::Bool);
    // Windows 上是独立显存，永远 false；这一项在 macOS 上才有意义（统一内存）
    addField("gpu/0/unified", offsetof(B, gpuUnified), 1, (uint8_t)FT::Bool);
    addField("gpu/0/temperature", offsetof(B, gpuTemp), 4);
    addField("gpu/freq", offsetof(B, gpuFreq), 4);
    // 整份 GPU 列表：gpu/0/* 只有主卡，多卡机器上其余的卡走这里
    addField("gpu/json", offsetof(B, gpuJson), sizeof(B::gpuJson), (uint8_t)FT::String);

    // Network adapters (up to 4)
    for (int i = 0; i < 4; i++) {
        char pfx[32]; snprintf(pfx, sizeof(pfx), "net/%d/", i);
        uint32_t base = offsetof(B, adapters) + i * sizeof(B::NetSlot);
        addField((std::string(pfx)+"name").c_str(), base + offsetof(B::NetSlot, name), sizeof(B::NetSlot::name), (uint8_t)FT::String);
        addField((std::string(pfx)+"macCurrent").c_str(), base + offsetof(B::NetSlot, macCurrent), sizeof(B::NetSlot::macCurrent), (uint8_t)FT::String);
        addField((std::string(pfx)+"ip").c_str(),   base + offsetof(B::NetSlot, ip), sizeof(B::NetSlot::ip), (uint8_t)FT::String);
        addField((std::string(pfx)+"mac").c_str(),  base + offsetof(B::NetSlot, mac), sizeof(B::NetSlot::mac), (uint8_t)FT::String);
        addField((std::string(pfx)+"type").c_str(), base + offsetof(B::NetSlot, type), sizeof(B::NetSlot::type), (uint8_t)FT::String);
        addField((std::string(pfx)+"speed").c_str(),  base + offsetof(B::NetSlot, speed), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"downloadSpeed").c_str(), base + offsetof(B::NetSlot, downloadSpeed), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"uploadSpeed").c_str(),   base + offsetof(B::NetSlot, uploadSpeed), 8, (uint8_t)FT::UInt64);
    }

    // Disks (up to 4)
    for (int i = 0; i < 4; i++) {
        char pfx[32]; snprintf(pfx, sizeof(pfx), "disk/%d/", i);
        uint32_t base = offsetof(B, disks) + i * sizeof(B::DiskSlot);
        addField((std::string(pfx)+"letter").c_str(), base + offsetof(B::DiskSlot, letter), 1, (uint8_t)FT::UInt8);
        addField((std::string(pfx)+"mountPoint").c_str(), base + offsetof(B::DiskSlot, mountPoint), sizeof(B::DiskSlot::mountPoint), (uint8_t)FT::String);
        addField((std::string(pfx)+"label").c_str(), base + offsetof(B::DiskSlot, label), sizeof(B::DiskSlot::label), (uint8_t)FT::String);
        addField((std::string(pfx)+"total").c_str(), base + offsetof(B::DiskSlot, totalSize), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"used").c_str(),  base + offsetof(B::DiskSlot, usedSpace), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"free").c_str(),  base + offsetof(B::DiskSlot, freeSpace), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"fs").c_str(),    base + offsetof(B::DiskSlot, fs), sizeof(B::DiskSlot::fs), (uint8_t)FT::String);
    }

    // 温度传感器：一个字段装完整份，形状见 IPCData.h 的 sensorsJson
    addField("sensors/json", offsetof(B, sensorsJson), sizeof(B::sensorsJson), (uint8_t)FT::String);

    // Physical disks (SMART) (up to 8)
    for (int i = 0; i < 8; i++) {
        char pfx[32]; snprintf(pfx, sizeof(pfx), "phys/%d/", i);
        uint32_t base = offsetof(B, physicalDisks) + i * sizeof(B::PhysDiskSlot);
        addField((std::string(pfx)+"model").c_str(),       base + offsetof(B::PhysDiskSlot, model), sizeof(B::PhysDiskSlot::model), (uint8_t)FT::String);
        addField((std::string(pfx)+"serial").c_str(),      base + offsetof(B::PhysDiskSlot, serial), sizeof(B::PhysDiskSlot::serial), (uint8_t)FT::String);
        addField((std::string(pfx)+"capacity").c_str(),    base + offsetof(B::PhysDiskSlot, capacity), 8, (uint8_t)FT::UInt64);
        addField((std::string(pfx)+"interface").c_str(),   base + offsetof(B::PhysDiskSlot, interfaceType), sizeof(B::PhysDiskSlot::interfaceType), (uint8_t)FT::String);
        addField((std::string(pfx)+"temperature").c_str(), base + offsetof(B::PhysDiskSlot, temperature), 4);
        addField((std::string(pfx)+"health").c_str(),      base + offsetof(B::PhysDiskSlot, healthPercent), 4);
        addField((std::string(pfx)+"smartSupported").c_str(), base + offsetof(B::PhysDiskSlot, smartSupported), 1, (uint8_t)FT::Bool);
        addField((std::string(pfx)+"attrCount").c_str(),    base + offsetof(B::PhysDiskSlot, attrCount), 4, (uint8_t)FT::Int32);
        addField((std::string(pfx)+"attrsJson").c_str(),     base + offsetof(B::PhysDiskSlot, attrsJson), sizeof(B::PhysDiskSlot::attrsJson), (uint8_t)FT::String);
        for (int j = 0; j < 8; j++) {
            char fn[64]; snprintf(fn, sizeof(fn), "%sletter%d", pfx, j);
            addField(fn, base + offsetof(B::PhysDiskSlot, logicalDriveLetters) + j, 1, (uint8_t)FT::UInt8);
        }
        addField((std::string(pfx)+"letterCount").c_str(), base + offsetof(B::PhysDiskSlot, logicalDriveCount), 4, (uint8_t)FT::Int32);
    }

    // WiFi
    addField("wifi/ssid",     offsetof(B, wifi.ssid), sizeof(B::WifiSlot::ssid), (uint8_t)FT::String);
    addField("wifi/rssi",     offsetof(B, wifi.rssi), 4, (uint8_t)FT::Int32);
    addField("wifi/channel",  offsetof(B, wifi.channel), 4, (uint8_t)FT::Int32);
    addField("wifi/security", offsetof(B, wifi.security), sizeof(B::WifiSlot::security), (uint8_t)FT::String);
    addField("wifi/band",     offsetof(B, wifi.band), sizeof(B::WifiSlot::band), (uint8_t)FT::String);
    addField("wifi/gen",      offsetof(B, wifi.wifiGen), sizeof(B::WifiSlot::wifiGen), (uint8_t)FT::String);
    addField("wifi/powerOn",  offsetof(B, wifi.powerOn), 1, (uint8_t)FT::Bool);
    addField("wifi/isConnected", offsetof(B, wifi.isConnected), 1, (uint8_t)FT::Bool);

    // Bluetooth
    addField("bluetooth/powerOn",     offsetof(B, bluetooth.powerOn), 1, (uint8_t)FT::Bool);
    addField("bluetooth/deviceCount", offsetof(B, bluetooth.deviceCount), 4, (uint8_t)FT::Int32);
    addField("bluetooth/name",        offsetof(B, bluetooth.name), sizeof(B::BtSlot::name), (uint8_t)FT::String);

    // TPM
    addField("tpm/manufacturer",    offsetof(B, tpm.manufacturer), sizeof(B::TpmSlot::manufacturer), (uint8_t)FT::String);
    addField("tpm/firmwareVersion", offsetof(B, tpm.firmwareVersion), sizeof(B::TpmSlot::firmwareVersion), (uint8_t)FT::String);
    addField("tpm/isPresent",       offsetof(B, tpm.isPresent), 1, (uint8_t)FT::Bool);
    addField("tpm/isEnabled",       offsetof(B, tpm.isEnabled), 1, (uint8_t)FT::Bool);
    addField("tpm/isActive",        offsetof(B, tpm.isActive), 1, (uint8_t)FT::Bool);
    addField("tpm/selfTestStatus",  offsetof(B, tpm.selfTestStatus), 1, (uint8_t)FT::UInt8);
    addField("tpm/status",          offsetof(B, tpm.status), 1, (uint8_t)FT::UInt8);
    addField("tpm/count",           offsetof(B, tpmCount), 1, (uint8_t)FT::UInt8);

    // App version
    addField("app/version", offsetof(B, appVersion), sizeof(B::appVersion), (uint8_t)FT::String);

    // ─── 4. Fan speeds (up to 6) ───
    for (int i = 0; i < 6; i++) {
        char pfx[32]; snprintf(pfx, sizeof(pfx), "fan/%d/", i);
        uint32_t base = offsetof(B, fanSpeeds) + i * sizeof(B::FanSlot);
        addField((std::string(pfx)+"name").c_str(), base + offsetof(B::FanSlot, name), sizeof(B::FanSlot::name), (uint8_t)FT::String);
        addField((std::string(pfx)+"rpm").c_str(),  base + offsetof(B::FanSlot, rpm), sizeof(float), (uint8_t)FT::Float32);
    }
    addField("fan/count", offsetof(B, fanCount), 1, (uint8_t)FT::UInt8);

    // ─── 5. process list: one field holds the complete set, see IPCData.h's processesJson ───
    addField("proc/json", offsetof(B, processesJson), sizeof(B::processesJson), (uint8_t)FT::String);

    // ─── 6. Battery detail ───
    addField("battery/cycleCount",     offsetof(B, batteryCycleCount), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("battery/designCapacity", offsetof(B, batteryDesignCapacity), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("battery/maxCapacity",    offsetof(B, batteryMaxCapacity), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("battery/healthPercent",  offsetof(B, batteryHealthPercent), sizeof(float), (uint8_t)FT::Float32);
    addField("battery/temperature",    offsetof(B, batteryTemp), sizeof(float), (uint8_t)FT::Float32);
    addField("battery/amperage",       offsetof(B, batteryAmperage), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("battery/voltage",        offsetof(B, batteryVoltage), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("battery/chargerWatts",   offsetof(B, batteryChargerWatts), sizeof(float), (uint8_t)FT::Float32);
    addField("battery/isCharging",     offsetof(B, batteryIsCharging), 1, (uint8_t)FT::Bool);
    addField("battery/isPresent",      offsetof(B, batteryIsPresent), 1, (uint8_t)FT::Bool);

    // ─── 7. Per-core sensors: one field holds the complete set, see IPCData.h's cpuCoresJson ───
    addField("cpu/cores/json", offsetof(B, cpuCoresJson), sizeof(B::cpuCoresJson), (uint8_t)FT::String);

    // ─── System info ───
    addField("system/loadAvg1",    offsetof(B, loadAvg1), sizeof(float), (uint8_t)FT::Float32);
    addField("system/loadAvg5",    offsetof(B, loadAvg5), sizeof(float), (uint8_t)FT::Float32);
    addField("system/loadAvg15",   offsetof(B, loadAvg15), sizeof(float), (uint8_t)FT::Float32);
    addField("system/processCount", offsetof(B, processCount), sizeof(int32_t), (uint8_t)FT::Int32);
    addField("system/uptime",      offsetof(B, uptimeSeconds), sizeof(uint64_t), (uint8_t)FT::UInt64);
}

// ======================== Mode Handlers ========================

// --json: one-shot JSON snapshot to stdout (for scripting / CI)
static int RunJsonMode() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        Logger::Error("COM init failed for --json mode");
        return 1;
    }

    auto wmiManager = std::make_unique<WmiManager>();
    if (!wmiManager || !wmiManager->IsInitialized()) {
        Logger::Error("WMI init failed for --json mode");
        CoUninitialize();
        return 1;
    }

    char tmpBuf[MAX_PATH];
    GetTempPathA(MAX_PATH, tmpBuf);
    std::string tmpPath = std::string(tmpBuf) + "tcmt_export.json";
    std::remove(tmpPath.c_str());
    ConfigManager cfg(tmpPath);
    cfg.Load();

    try { OSInfo os; cfg.SetString("os.version", os.GetVersion()); } catch (...) {}
    try {
        auto cpu = std::make_unique<CpuInfo>();
        cfg.SetString("cpu.name", cpu->GetName());
        cfg.SetInt("cpu.cores.physical", cpu->GetLargeCores() + cpu->GetSmallCores());
        cfg.SetInt("cpu.cores.logical", cpu->GetTotalCores());
        cfg.SetDouble("cpu.usage", cpu->GetUsage());
    } catch (...) {}
    try {
        MemoryInfo mem;
        cfg.SetUint64("memory.total", mem.GetTotalPhysical());
        cfg.SetUint64("memory.available", mem.GetAvailablePhysical());
        cfg.SetUint64("memory.used", mem.GetTotalPhysical() - mem.GetAvailablePhysical());
    } catch (...) {}
    try {
        GpuInfo gpuInfo(*wmiManager);
        const auto& gpus = gpuInfo.GetGpuData();
        if (!gpus.empty()) {
            cfg.SetString("gpu.name", WinUtils::WstringToString(gpus[0].name));
            cfg.SetUint64("gpu.dedicatedMemory", gpus[0].dedicatedMemory);
            cfg.SetDouble("gpu.usage", gpus[0].usage);
        }
    } catch (...) {}
    try {
        NetworkAdapter netAdapter(*wmiManager);
        const auto& adapters = netAdapter.GetAdapters();
        for (const auto& a : adapters) {
            nlohmann::json na;
            na["name"] = a.name;
            na["ip"] = a.ip;
            na["mac"] = a.mac;
            na["type"] = a.adapterType;
            na["speed"] = a.speed;
            cfg.AppendToArray("network.adapters", std::move(na));
        }
    } catch (...) {}
    try {
        DiskInfo disk;
        auto volumes = disk.GetDisks();
        for (const auto& v : volumes) {
            nlohmann::json dj;
            dj["label"] = v.label;
            dj["fileSystem"] = v.fileSystem;
            dj["total"] = v.totalSize;
            dj["used"] = v.usedSpace;
            cfg.AppendToArray("disks", std::move(dj));
        }
    } catch (...) {}
    try {
        auto temps = TemperatureWrapper::GetTemperatures();
        nlohmann::json tempObj = nlohmann::json::object();
        for (const auto& t : temps) {
            if (!std::isfinite(t.second)) continue;
            tempObj[t.first] = t.second;
        }
        cfg.SetJson("temperatures", std::move(tempObj));
    } catch (...) {}

    if (cfg.Save()) {
        std::ifstream in(tmpPath);
        if (in) std::cout << in.rdbuf();
    }
    std::cout << std::endl;
    std::remove(tmpPath.c_str());
    TemperatureWrapper::Cleanup();
    // Release WMI COM interfaces BEFORE CoUninitialize — otherwise the
    // WmiManager destructor (on scope exit) releases pointers after the
    // COM apartment is torn down → access violation at process exit.
    wmiManager.reset();
    CoUninitialize();
    return 0;
}

// --mcp: JSON-RPC 2.0 MCP server over stdio (for AI agent integration)
static int RunMcpMode() {
#ifdef _WIN32
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stdin), _O_BINARY);
#endif
    tcmt::mcp::MCPServer server;

    tcmt::ipc::IPCClient ipc;
    bool useIpc = ipc.Connect();
    if (useIpc) {
        Logger::Info("MCP: connected to running TCMT via IPC");
        ipc.ClosePipe();
    } else {
        Logger::Debug("MCP: IPC unavailable, using direct hardware reads");
    }

    tcmt::mcp::InitializeStandardReaders();
    tcmt::mcp::RegisterStandardTools(server, ipc, useIpc);

    server.Run();
    tcmt::mcp::ShutdownStandardReaders();
    return 0;
}

// ======================== Startup Helpers ========================

// Initialize COM for the monitoring process (retries single-threaded mode
// when the apartment model conflicts with an earlier initializer).
static bool InitCom() {
    try {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(hr)) {
            if (hr == RPC_E_CHANGED_MODE) {
                Logger::Warn("COM initialization mode conflict: thread already initialized in different mode, trying single-threaded mode");
                hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                if (FAILED(hr)) {
                    Logger::Error("COM initialization failed: 0x" + std::to_string(hr));
                    return false;
                }
            }
            else {
                Logger::Error("COM initialization failed: 0x" + std::to_string(hr));
                return false;
            }
        }
        g_comInitialized = true;
        Logger::Debug("COM initialized successfully");
        return true;
    }
    catch (const std::exception& e) {
        Logger::Error("Exception during COM initialization: " + std::string(e.what()));
        return false;
    }
}

// Create the shared memory block and start the IPC server (schema broadcast
// to C# Avalonia via Named Pipe on Windows, UDS on macOS).
static bool InitSharedMemoryAndIpc(std::unique_ptr<tcmt::ipc::IPCServer>& ipcServer) {
    try {
        if (!SharedMemoryManager::InitSharedMemory()) {
            std::string error = SharedMemoryManager::GetLastError();
            Logger::Error("Shared memory initialization failed: " + error);

            Logger::Info("Attempting to reinitialize shared memory...");
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));

            if (!SharedMemoryManager::InitSharedMemory()) {
                Logger::Critical("Shared memory reinitialization failed, program cannot continue");
                return false;
            }
        }
        Logger::Info("Shared memory initialized successfully");

        ipcServer = std::make_unique<tcmt::ipc::IPCServer>();
        {
            tcmt::ipc::SchemaHeader schemaHdr;
            std::vector<tcmt::ipc::FieldDef> fields;
            BuildWindowsIpcSchema(schemaHdr, fields);
            ipcServer->UpdateSchema(schemaHdr, fields);
        }
        if (ipcServer->Start()) {
            Logger::Info("IPC server started (named pipe)");
        } else {
            Logger::Warn("IPC server failed: " + ipcServer->GetLastError());
        }

        // Avalonia settings page's ConfigSet entry. macOS's main_mac.cpp has always had this,
        // Windows didn't connect it before — server.* / sampling.intervalMs written by the settings page
        // were all discarded, and the UI would be reverted by the snapshot pushed back.
        ipcServer->SetConfigBridge(
            [] { return tcmt::app::BuildConfigSnapshotJson(GetServerCfg(), g_sampleIntervalMs.load()); },
            [srv = ipcServer.get()](const std::string& payload) {
                ApplyClientConfigSet(payload, *srv);
            });
        return true;
    }
    catch (const std::exception& e) {
        Logger::Error("Exception during shared memory initialization: " + std::string(e.what()));
        return false;
    }
}

// Create the WMI manager; returns nullptr on fatal failure.
static std::shared_ptr<WmiManager> InitWmiManager() {
    std::shared_ptr<WmiManager> wmiManager;
    try {
        wmiManager = std::make_shared<WmiManager>();
        if (!wmiManager) {
            Logger::Fatal("WMI manager object creation failed - memory allocation returned null");
            return nullptr;
        }
        if (!wmiManager->IsInitialized()) {
            Logger::Error("WMI initialization failed");
            MessageBoxA(NULL, "WMI initialization failed, cannot retrieve system information.", "Error", MB_OK | MB_ICONERROR);
            return nullptr;
        }
        Logger::Debug("WMI manager initialized successfully");
    }
    catch (const std::bad_alloc& e) {
        Logger::Fatal("WMI manager creation failed - memory allocation failed: " + std::string(e.what()));
        return nullptr;
    }
    catch (const std::exception& e) {
        Logger::Error("WMI manager creation failed: " + std::string(e.what()));
        return nullptr;
    }
    catch (...) {
        Logger::Fatal("WMI manager creation failed - unknown exception");
        return nullptr;
    }
    return wmiManager;
}

// Initialize temperature monitoring (PawnIO + NVML on Windows, SMC on macOS,
// sysfs on Linux). Failures are non-fatal: the program continues without temps.
static void InitTemperatureBridge() {
    try {
        TemperatureWrapper::Initialize();
        Logger::Info("Temperature monitoring initialized");
    }
    catch (const std::exception& e) {
        Logger::Error("Hardware monitoring bridge initialization failed: " + std::string(e.what()));
        // Do not exit program, continue running but temperature data may not be available
    }
}

// Open the SQLite sensor history database next to %APPDATA%\TCMT (Windows) or
// ~/.tcmt (POSIX). Returns true when the database is ready for writes.
static bool InitHistoryLogger(HistoryLogger& historyLogger) {
    historyLogger.SetRetentionDays(30);
    std::string dbPath;
#ifdef _WIN32
    char envBuf[MAX_PATH];
    DWORD envLen = GetEnvironmentVariableA("APPDATA", envBuf, sizeof(envBuf));
    if (envLen > 0 && envLen < sizeof(envBuf))
        dbPath = std::string(envBuf) + "\\TCMT\\history.db";
    else
        dbPath = std::string(getenv("TEMP") ? getenv("TEMP") : "C:\\TEMP") + "\\tcmt_history.db";
    // Create directory tree
    std::string dir = dbPath.substr(0, dbPath.find_last_of('\\'));
    for (size_t i = 0; i < dir.size(); i++)
        if (dir[i] == '\\' || dir[i] == '/') {
            dir[i] = '\0';
            CreateDirectoryA(dir.c_str(), nullptr);
            dir[i] = '\\';
        }
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    dbPath = getenv("HOME") ? std::string(getenv("HOME")) + "/.tcmt/history.db" : "/tmp/tcmt_history.db";
    {
        std::string dir = dbPath.substr(0, dbPath.find_last_of('/'));
        mkdir(dir.c_str(), 0755);
    }
#endif
    if (historyLogger.Initialize(dbPath)) {
        Logger::Info("HistoryLogger: " + dbPath);
        return true;
    }
    Logger::Warn("HistoryLogger failed to initialize");
    return false;
}

// ======================== Monitoring Main Loop ========================
// Collects CPU/GPU/memory/disk/temperature snapshots once per second,
// publishes them to the TUI and shared memory, and stores sensor history.
// Returns when the global exit flag is set.
static void RunMonitoringLoop(std::shared_ptr<WmiManager>& wmiManager,
                              std::unique_ptr<tcmt::ipc::IPCServer>& ipcServer,
                              tcmt::TuiApp& tuiApp,
                              HistoryLogger& historyLogger) {
    tcmt::SetCurrentThreadName("monitor");
    int loopCounter = 1;
    bool isFirstRun = true;
    
    // Cache static system info (only on first fetch)
    static std::atomic<bool> systemInfoCached{false};
    static std::string cachedOsVersion;
    static std::string cachedCpuName;
    static uint32_t cachedPhysicalCores = 0;
    static uint32_t cachedLogicalCores = 0;
    static uint32_t cachedPerformanceCores = 0;
    static uint32_t cachedEfficiencyCores = 0;
    static bool cachedHyperThreading = false;
    static bool cachedVirtualization = false;
    static double cachedBaseFreq = 0.0;
    // WMI: Win32_Processor.MaxClockSpeed (MHz) — read once
    if (cachedBaseFreq == 0.0 && wmiManager && wmiManager->IsInitialized()) {
        IEnumWbemClassObject* pEnumCpu = nullptr;
        HRESULT hr = wmiManager->GetWmiService()->ExecQuery(
            _bstr_t("WQL"), _bstr_t("SELECT MaxClockSpeed FROM Win32_Processor"),
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &pEnumCpu);
        if (SUCCEEDED(hr) && pEnumCpu) {
            IWbemClassObject* pObj = nullptr;
            ULONG ret = 0;
            while (pEnumCpu->Next(WBEM_INFINITE, 1, &pObj, &ret) == S_OK) {
                VARIANT vt; VariantInit(&vt);
                if (SUCCEEDED(pObj->Get(L"MaxClockSpeed", 0, &vt, 0, 0)) && vt.vt == VT_I4)
                    cachedBaseFreq = (double)vt.intVal;
                VariantClear(&vt);
                pObj->Release();
            }
            pEnumCpu->Release();
        }
    }
    
    std::unique_ptr<CpuInfo> cpuInfo;
    try {
        cpuInfo = std::make_unique<CpuInfo>();
        if (!cpuInfo) {
            Logger::Fatal("CPU info object creation failed - memory allocation returned null");
            SafeExit(1);
        }
        Logger::Debug("CPU info object created successfully");
    }
    catch (const std::bad_alloc& e) {
        Logger::Fatal("CPU info object creation failed - memory allocation failed: " + std::string(e.what()));
        SafeExit(1);
    }
    catch (const std::exception& e) {
        Logger::Error("CPU info object creation failed: " + std::string(e.what()));
        SafeExit(1);
    }
    catch (...) {
        Logger::Fatal("CPU info object creation failed - unknown exception");
        SafeExit(1);
    }
    
    ThreadSafeGpuCache gpuCache;

    // Start ModuleCoordinator background collection threads
    ModuleCoordinator coordinator;
    coordinator.Start();
    coordinator.SetSampleIntervalMs(g_sampleIntervalMs.load());

    // The sampling interval handler must live in the scope where coordinator is still alive.
    // It used to be registered in main()'s settings block, but coordinator is a local of
    // RunMonitoringLoop (MSVC reported C2065 / C3481). The initial value is applied above;
    // here only runtime changes are handled.
    tuiApp.SetSampleIntervalHandler([&coordinator](int ms) {
        if (ms < tcmt::kSampleIntervalMinMs) ms = tcmt::kSampleIntervalMinMs;
        if (ms > tcmt::kSampleIntervalMaxMs) ms = tcmt::kSampleIntervalMaxMs;
        g_sampleIntervalMs.store(ms);
        // The collection loop must follow the same interval, otherwise only the UI
        // refreshes faster when the setting changes.
        coordinator.SetSampleIntervalMs(ms);
        auto& cfg = GetServerCfg();
        cfg.SetInt("sampling.intervalMs", ms);
        cfg.Save();
        Logger::Info("Sampling interval set to " + std::to_string(ms) + " ms");
    });

    // Exit when Ctrl+C is received OR the TUI itself quit ('q' / Esc): on
    // Windows the TUI runs in-process, so its shutdown must stop the loop.
    int appliedSampleMs = g_sampleIntervalMs.load();
    while (!g_shouldExit.load() && tuiApp.IsRunning()) {
        // TUI settings page directly calls the setter; Avalonia changes only the global atomic via IPC.
        // Both paths ultimately end up at g_sampleIntervalMs, here we detect changes and feed them to the collection thread.
        {
            const int wantedMs = g_sampleIntervalMs.load();
            if (wantedMs != appliedSampleMs) {
                coordinator.SetSampleIntervalMs(wantedMs);
                appliedSampleMs = wantedMs;
            }
        }

        // Apply server settings saved from the TUI settings page.
        {
            tcmt::ServerSettings pending;
            bool havePending = false;
            {
                std::lock_guard<std::mutex> lock(g_push.mutex);
                if (g_push.pendingReady) {
                    pending = g_push.pending;
                    g_push.pendingReady = false;
                    havePending = true;
                }
            }
            if (havePending) {
                g_push.probe.Stop();
                g_push.url = pending.url;
                g_push.intervalSec = (std::max)(1, (std::min)(pending.intervalSec, 60));
                g_push.intervalMs = (int64_t)g_push.intervalSec * 1000;
                // Report the new cadence at the next registration; Start()
                // clears a cached token when the interval changed, so the
                // server sees the new value right away.
                g_push.probe.SetUploadIntervalSec(g_push.intervalSec);
                // A changed enrollment code is a different identity: the old
                // token was issued against the old code, so drop it and let
                // the next registration use the new one. Probe is stopped
                // above, so the old thread cannot resurrect the token.
                {
                    std::lock_guard<std::mutex> lock(g_push.mutex);
                    if (pending.enroll != g_push.enroll) {
                        g_push.enroll = pending.enroll;
                        g_push.probe.SetEnrollCode(pending.enroll);
                        g_push.probe.ClearIdentity();
                    }
                }
                g_push.enabled = pending.enabled;
                g_push.insecure = pending.insecure;
                if (pending.enabled) {
                    g_push.probe.SetInsecure(pending.insecure);
                    g_push.active = g_push.probe.Start(pending.url);
                    g_push.status = g_push.active ? "connecting..." : "error: cannot start";
                    if (g_push.active) Logger::Info("ServerProbe restarted: " + pending.url);
                    else Logger::Warn("ServerProbe restart failed: " + pending.url);
                } else {
                    g_push.active = false;
                    g_push.status = "disabled";
                    Logger::Info("ServerProbe stopped (disabled in settings)");
                }
                // Pass all seven members; if one is missing, the aggregate initialization will misalign the subsequent values.
                tuiApp.SetServerSettings(
                    {g_push.enabled, g_push.url, g_push.insecure, g_push.intervalSec,
                     g_sampleIntervalMs.load(), g_push.status, g_push.enroll});
            }
        }
        static DeviceChangeNotifier s_usbNotify(DeviceChangeNotifier::USB);
        static DeviceChangeNotifier s_hubNotify(DeviceChangeNotifier::USB_Hub);
        static DeviceChangeNotifier s_btNotify(DeviceChangeNotifier::Bluetooth);
        try {
            auto loopStart = std::chrono::high_resolution_clock::now();
            
            bool isDetailedLogging = (loopCounter % 5 == 1);
            
            if (isDetailedLogging) {
                Logger::Debug("Starting main monitoring loop iteration #" + std::to_string(loopCounter));
            }
            
            if (loopCounter == 5) {
                g_monitoringStarted = true;
                Logger::Info("Program is running stable");
            }
            
            std::unique_ptr<SystemInfo> sysInfoStorage;
            try {
                sysInfoStorage = std::make_unique<SystemInfo>();
            }
            catch (const std::exception& e) {
                Logger::Error("SystemInfo allocation failed: " + std::string(e.what()));
                continue;
            }
            catch (...) {
                Logger::Error("SystemInfo allocation failed - unknown exception");
                continue;
            }
            SystemInfo& sysInfo = *sysInfoStorage;
            // compressedMemory populated by ModuleCoordinator (PDH \Memory\Modified Page List Bytes)

            try {
                sysInfo.cpuUsage = 0.0;
                sysInfo.performanceCoreFreq = 0.0;
                sysInfo.efficiencyCoreFreq = 0.0;
                sysInfo.totalMemory = 0;
                sysInfo.usedMemory = 0;
                sysInfo.availableMemory = 0;
                sysInfo.gpuMemory = 0;
                sysInfo.gpuCoreFreq = 0.0;
                sysInfo.gpuIsVirtual = false;
                sysInfo.networkAdapterSpeed = 0;
                sysInfo.lastUpdate = Platform::SystemTime::Now();
                
                if (sysInfo.lastUpdate.year < 2020 || sysInfo.lastUpdate.year > 2050) {
                    Logger::Warn("Abnormal system time: " + std::to_string(sysInfo.lastUpdate.year));
                }
            }
            catch (const std::exception& e) {
                Logger::Error("SystemInfo initialization failed: " + std::string(e.what()));
                continue;
            }
            catch (...) {
                Logger::Error("SystemInfo initialization failed - unknown exception");
                continue;
            }

            if (!systemInfoCached.load()) {
                try {
                    Logger::Info("Initializing system information");
                    
                    OSInfo os;
                    cachedOsVersion = os.GetVersion();

                    if (cpuInfo) {
                        cachedCpuName = cpuInfo->GetName();
                        cachedPhysicalCores = cpuInfo->GetLargeCores() + cpuInfo->GetSmallCores();
                        cachedLogicalCores = cpuInfo->GetTotalCores();
                        cachedPerformanceCores = cpuInfo->GetLargeCores();
                        cachedEfficiencyCores = cpuInfo->GetSmallCores();
                        cachedHyperThreading = cpuInfo->IsHyperThreadingEnabled();
                        cachedVirtualization = cpuInfo->IsVirtualizationEnabled();
                    }
                    
                    systemInfoCached = true;
                    Logger::Info("System information initialized");
                }
                catch (const std::exception& e) {
                    Logger::Error("System info initialization failed: " + std::string(e.what()));
                    cachedOsVersion = "Unknown";
                    cachedCpuName = "Unknown";
                    systemInfoCached = true;
                }
            }
            
            sysInfo.osVersion = cachedOsVersion;
            sysInfo.cpuName = cachedCpuName;
            sysInfo.physicalCores = cachedPhysicalCores;
            sysInfo.logicalCores = cachedLogicalCores;
            sysInfo.performanceCores = cachedPerformanceCores;
            sysInfo.efficiencyCores = cachedEfficiencyCores;
            sysInfo.hyperThreading = cachedHyperThreading;
            sysInfo.virtualization = cachedVirtualization;
            sysInfo.cpuBaseFreq = cachedBaseFreq;

            // Coordinator snapshot fills CPU, Memory, Temperature, Power, Disk
            {
                auto tempTui = std::make_unique<tcmt::TuiData>();
                coordinator.Snapshot(sysInfo, *tempTui);
            }

            if (!gpuCache.IsInitialized()) {
                try {
                    gpuCache.Initialize(*wmiManager);
                }
                catch (const std::exception& e) {
                    Logger::Error("GPU cache initialization failed: " + std::string(e.what()));
                }
            }
            
            try {
                std::string cachedGpuName, cachedGpuBrand;
                uint64_t cachedGpuMemory;
                uint32_t cachedGpuCoreFreq;
                bool cachedGpuIsVirtual;
                double cachedGpuUsage;
                
                gpuCache.GetCachedInfo(cachedGpuName, cachedGpuBrand, cachedGpuMemory, 
                                      cachedGpuCoreFreq, cachedGpuIsVirtual, cachedGpuUsage);
                
                sysInfo.gpuName = cachedGpuName;
                sysInfo.gpuBrand = cachedGpuBrand;
                sysInfo.gpuMemory = cachedGpuMemory;
                sysInfo.gpuCoreFreq = cachedGpuCoreFreq;
                sysInfo.gpuFreq = cachedGpuCoreFreq;  // NVML real-time clock → TUI
                sysInfo.gpuIsVirtual = cachedGpuIsVirtual;
                sysInfo.gpuUsage = cachedGpuUsage;

                // NVML current data (only available for NVIDIA). Sample at a fixed 1-second interval, not following the main loop:
                // NVML's utilization reports the "usage within the previous sampling window", which is maintained by the driver (about 1 second).
                // The main loop runs as fast as 100ms per round, reading along with it chops the window into pieces, and a short GPU burst will be reported as
                // nearly full load. Sampling at a fixed 1-second interval gives the complete one-second average.
                static double nvmlUsageCached = -1.0;
                static double nvmlTempCached  = -1.0;
                static double nvmlVramCached  = -1.0;
                static double nvmlPowerCached = -1.0;
                static std::chrono::steady_clock::time_point nvmlLastSample{};
                {
                    const auto now = std::chrono::steady_clock::now();
                    const bool first = (nvmlLastSample.time_since_epoch().count() == 0);
                    const bool due = first ||
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - nvmlLastSample).count() >= 1000;
                    if (due) {
                        nvmlLastSample = now;
                        const double u = GpuInfo::GetGpuUsage();
                        const double t = GpuInfo::GetGpuTemperature();
                        const double v = GpuInfo::GetVramUsagePercent();
                        const double p = GpuInfo::GetGpuPower();
                        if (u >= 0) nvmlUsageCached = u;
                        if (t >= 0) nvmlTempCached  = t;
                        if (v >= 0) nvmlVramCached  = v;
                        if (p >= 0) nvmlPowerCached = p;
                    }
                }
                double nvmlUsage  = nvmlUsageCached;
                double nvmlTemp   = nvmlTempCached;
                double nvmlVramPct = nvmlVramCached;
                if (nvmlUsage  >= 0) sysInfo.gpuUsage = nvmlUsage;
                if (nvmlTemp   >= 0) sysInfo.gpuTemperature = nvmlTemp;
                // GPU power consumption (milliwatts). Only available for NVIDIA cards on Windows — there is no other power outlet in user mode,
                // Leave 0 for AMD cards / integrated graphics, do not estimate.
                if (nvmlPowerCached >= 0) sysInfo.gpuPower = nvmlPowerCached;
                if (nvmlVramPct >= 0) {
                    sysInfo.gpuMemoryPercent = nvmlVramPct;
                }

                // GPU list: copy the entire list from the cache (the 0th item is the primary card), then overwrite the primary card's real-time values.
                sysInfo.gpus = gpuCache.GetCachedGpus();
                if (!sysInfo.gpus.empty()) {
                    // The primary card's clock is only accepted within a reasonable range, abnormal values revert to 0 — have seen readings over 10000
                    if (!(cachedGpuCoreFreq > 0 && cachedGpuCoreFreq < 10000)) {
                        if (isFirstRun && cachedGpuCoreFreq > 10000) {
                            Logger::Warn("GPU core clock abnormal: " + std::to_string(cachedGpuCoreFreq) + "MHz, reset to 0");
                        }
                        sysInfo.gpus[0].coreClock = 0;
                    }
                    // Real-time usage/temperature/VRAM percentage is only available for the primary card (NVML only opens a handle for one card)
                    sysInfo.gpus[0].usage = sysInfo.gpuUsage;
                    sysInfo.gpus[0].temperature = sysInfo.gpuTemperature;
                    if (nvmlVramPct >= 0) sysInfo.gpus[0].memoryPercent = nvmlVramPct;
                    sysInfo.gpus[0].isVirtual = sysInfo.gpuIsVirtual;

                    // Per-GPU live readings, applied after the primary-card
                    // assignments above so each NVIDIA card shows its own
                    // numbers. The cache is the startup snapshot; without this
                    // refresh every card kept reporting its first-second value.
                    static std::chrono::steady_clock::time_point nvmlLiveAt{};
                    static std::vector<GpuInfo::NvidiaLive> nvmlLive;
                    const auto liveNow = std::chrono::steady_clock::now();
                    const bool liveDue = nvmlLiveAt.time_since_epoch().count() == 0 ||
                        std::chrono::duration_cast<std::chrono::milliseconds>(liveNow - nvmlLiveAt).count() >= 1000;
                    if (liveDue) {
                        nvmlLiveAt = liveNow;
                        nvmlLive.clear();
                        nvmlLive.reserve(sysInfo.gpus.size());
                        for (const auto& g : sysInfo.gpus) {
                            nvmlLive.push_back(g.nvmlIndex >= 0
                                ? GpuInfo::GetNvidiaLive(g.nvmlIndex)
                                : GpuInfo::NvidiaLive{});
                        }
                    }
                    for (size_t gi = 0; gi < sysInfo.gpus.size() && gi < nvmlLive.size(); ++gi) {
                        const auto& live = nvmlLive[gi];
                        if (!live.valid) continue;
                        sysInfo.gpus[gi].usage = live.usage;
                        sysInfo.gpus[gi].temperature = live.temperature;
                        sysInfo.gpus[gi].memoryPercent = live.memoryPercent;
                        sysInfo.gpus[gi].coreClock = live.clockMhz;
                        sysInfo.gpus[gi].memClock = static_cast<int>(live.memClockMhz);
                        if (live.powerMw >= 0) sysInfo.gpus[gi].powerMw = live.powerMw;
                        // The PCIe link re-negotiates as the card idles and
                        // wakes, so the width has to be sampled live too.
                        if (live.pcieGen > 0) sysInfo.gpus[gi].pcieGen = live.pcieGen;
                        if (live.pcieWidth > 0) sysInfo.gpus[gi].pcieWidth = live.pcieWidth;
                    }

                    if (isFirstRun) {
                        Logger::Debug("Added " + std::to_string(sysInfo.gpus.size()) +
                                     " GPU(s), primary: " + cachedGpuName +
                                     " (Memory: " + FormatSize(cachedGpuMemory) + ")");
                    }
                } else {
                    if (isFirstRun) {
                        Logger::Debug("No valid GPU detected, skipping GPU data population");
                    }
                }
            }
            catch (const std::bad_alloc& e) {
                Logger::Error("GPU cache info processing failed - Out of memory: " + std::string(e.what()));
                sysInfo.gpus.clear();
                sysInfo.gpuName = "Out of memory";
                sysInfo.gpuBrand = "Unknown";
                sysInfo.gpuMemory = 0;
                sysInfo.gpuCoreFreq = 0;
                sysInfo.gpuIsVirtual = false;
            }
            catch (const std::exception& e) {
                Logger::Error("Failed to get GPU cache info: " + std::string(e.what()));
                sysInfo.gpus.clear();
                sysInfo.gpuName = "Failed to get GPU info";
                sysInfo.gpuBrand = "Unknown";
                sysInfo.gpuMemory = 0;
                sysInfo.gpuCoreFreq = 0;
                sysInfo.gpuIsVirtual = false;
            }
            catch (...) {
                Logger::Error("Failed to get GPU cache info - Unknown exception");
                sysInfo.gpus.clear();
                sysInfo.gpuName = "Unknown exception";
                sysInfo.gpuBrand = "Unknown";
                sysInfo.gpuMemory = 0;
                sysInfo.gpuCoreFreq = 0;
                sysInfo.gpuIsVirtual = false;
            }

            // Initialize network adapter info (avoid crash due to invalid data)
            sysInfo.networkAdapterName = "No network adapter detected";
            sysInfo.networkAdapterMac = "00-00-00-00-00-00";
            sysInfo.networkAdapterSpeed = 0;
            sysInfo.networkAdapterIp = "N/A";
            sysInfo.networkAdapterType = "Unknown";

            // Network adapter info now populated by ModuleCoordinator::Snapshot()
            // (was duplicated here — removed to avoid redundant WMI queries)

            // Temperature data handled by coordinator (TemperatureLoop via TemperatureWrapper)

            // Physical disk (SMART) and TPM collection (coordinator handles logical disks)
            try {
                // Collect physical disks on a background thread. DeviceIoControl SMART
                // reads can block indefinitely on unresponsive drives/controllers (no
                // timeout), so the main loop must never wait on them. Results are cached.
                // The cache is intentionally heap-allocated for the process lifetime so a
                // detached worker can touch it safely even while the program is exiting.
                static auto* physDiskMutex = new std::mutex();
                static auto* cachedPhysDisks = new std::vector<PhysicalDiskSmartData>();
                static std::atomic<bool> physScanInFlight{false};
                static auto lastPhysScanStart = std::chrono::steady_clock::now() - std::chrono::seconds(61);
                auto now = std::chrono::steady_clock::now();
                // A scan that has been running too long is considered stuck (hung drive) —
                // clear the flag so the next refresh window can retry.
                if (physScanInFlight.load() &&
                    std::chrono::duration_cast<std::chrono::seconds>(now - lastPhysScanStart).count() > 120) {
                    physScanInFlight.store(false);
                }
                if (std::chrono::duration_cast<std::chrono::seconds>(now - lastPhysScanStart).count() >= 60 &&
                    wmiManager && !physScanInFlight.exchange(true)) {
                    lastPhysScanStart = now; // throttle only when a scan actually starts
                    auto wmi = wmiManager;   // shared_ptr keeps WmiManager alive for the worker
                    std::thread([wmi]() {
                        tcmt::SetCurrentThreadName("disk-refresh");
                        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        bool comInit = SUCCEEDED(hr);
                        std::unique_ptr<SystemInfo> tmpStorage;
                        try {
                            tmpStorage = std::make_unique<SystemInfo>();
                            SystemInfo& tmp = *tmpStorage;
                            // Phase 1: fast single-query WMI disk list — publish immediately
                            // so the TUI shows physical disks even if a SMART read hangs.
                            DiskInfo::CollectPhysicalDiskInfo(*wmi, tmp);
                            if (!tmp.physicalDisks.empty()) {
                                std::vector<std::unique_ptr<PhysicalDiskSmartData>> smartReads;
                                smartReads.reserve(tmp.physicalDisks.size());
                                for (const auto& disk : tmp.physicalDisks) {
                                    if (disk.physicalIndex >= 0) {
                                        smartReads.push_back(
                                            std::make_unique<PhysicalDiskSmartData>(disk));
                                    }
                                }
                                {
                                    std::lock_guard<std::mutex> lock(*physDiskMutex);
                                    cachedPhysDisks->swap(tmp.physicalDisks);
                                }
                                // Phase 2: SMART per disk on its own thread — a hung drive
                                // never blocks the list or the other disks.
                                for (auto& out : smartReads) {
                                    std::thread([out = std::move(out)]() {
                                        tcmt::SetCurrentThreadName("smart-read");
                                        bool ok = false;
                                        try {
                                            ok = SmartReader::Read(out->physicalIndex, *out);
                                        } catch (...) {}
                                        if (ok) {
                                            std::lock_guard<std::mutex> lock(*physDiskMutex);
                                            for (auto& e : *cachedPhysDisks) {
                                                if (e.physicalIndex == out->physicalIndex) {
                                                    e = *out;
                                                    break;
                                                }
                                            }
                                        }
                                    }).detach();
                                }
                            }
                        } catch (...) {}
                        physScanInFlight.store(false);
                        if (comInit) CoUninitialize();
                    }).detach();
                }
                {
                    std::lock_guard<std::mutex> lock(*physDiskMutex);
                    sysInfo.physicalDisks = *cachedPhysDisks;
                }

                // Serialize SMART attributes to JSON for each physical disk
                for (auto& pd : sysInfo.physicalDisks) {
                    if (pd.attributeCount > 0 && pd.attributeCount <= 32) {
                        std::string json = "[";
                        for (int ai = 0; ai < pd.attributeCount; ai++) {
                            if (ai > 0) json += ",";
                            auto& a = pd.attributes[ai];
                            // Convert WCHAR name to UTF-8
                            char nameUtf8[256] = {};
                            WideCharToMultiByte(CP_UTF8, 0, a.name, -1,
                                nameUtf8, (int)sizeof(nameUtf8) - 1, nullptr, nullptr);
                            // JSON-escape name
                            std::string nameEscaped;
                            for (const char* p = nameUtf8; *p; p++) {
                                if (*p == '"') nameEscaped += "\\\"";
                                else if (*p == '\\') nameEscaped += "\\\\";
                                else nameEscaped += *p;
                            }
                            // Convert WCHAR desc to UTF-8 and escape
                            char descUtf8[512] = {};
                            WideCharToMultiByte(CP_UTF8, 0, a.description, -1,
                                descUtf8, (int)sizeof(descUtf8) - 1, nullptr, nullptr);
                            std::string descEscaped;
                            for (const char* p = descUtf8; *p; p++) {
                                if (*p == '"') descEscaped += "\\\"";
                                else if (*p == '\\') descEscaped += "\\\\";
                                else descEscaped += *p;
                            }
                            char buf[768];
                            snprintf(buf, sizeof(buf),
                                "{\"id\":%u,\"cur\":%u,\"worst\":%u,\"raw\":%llu,\"name\":\"%s\",\"desc\":\"%s\"}",
                                a.id, a.current, a.worst, a.rawValue, nameEscaped.c_str(), descEscaped.c_str());
                            json += buf;
                        }
                        json += "]";
                        strncpy_s(pd.attrsJson, json.c_str(), sizeof(pd.attrsJson) - 1);
                        pd.attrsJson[sizeof(pd.attrsJson) - 1] = '\0';
                    }
                }

                // Collect TPM data
                {
                    TpmInfo tpmInfo = {};
                    if (TpmBridge::GetTpmInfo(tpmInfo)) {
                        sysInfo.tpms.clear();
                        sysInfo.tpms.push_back(tpmInfo);
                        Logger::Debug("TPM data collected, isPresent=" + std::to_string(tpmInfo.isPresent));
                    }
                }
            }
            catch (const std::bad_alloc& e) {
                Logger::Error("Failed to get physical disk / TPM data - Out of memory: " + std::string(e.what()));
                sysInfo.physicalDisks.clear();
            }
            catch (const std::exception& e) {
                Logger::Error("Failed to get physical disk / TPM data: " + std::string(e.what()));
                sysInfo.physicalDisks.clear();
            }
            catch (...) {
                Logger::Error("Failed to get physical disk / TPM data - Unknown exception");
                sysInfo.physicalDisks.clear();
            }

            // Validate data before writing to shared memory - enhanced data validation
            try {
                // CPU usage validation
                if (sysInfo.cpuUsage < 0.0 || sysInfo.cpuUsage > 100.0) {
                    Logger::Warn("CPU usage data abnormal: " + std::to_string(sysInfo.cpuUsage) + "%, resetting to 0");
                    sysInfo.cpuUsage = 0.0;
                }
                
                if (sysInfo.totalMemory > 0) {
                    if (sysInfo.usedMemory > sysInfo.totalMemory) {
                        Logger::Warn("Used memory exceeds total memory, data abnormal");
                        sysInfo.usedMemory = sysInfo.totalMemory;
                    }
                    if (sysInfo.availableMemory > sysInfo.totalMemory) {
                        Logger::Warn("Available memory exceeds total memory, data abnormal");
                        sysInfo.availableMemory = sysInfo.totalMemory;
                    }
                }
                
                // Frequency data validation
                if (std::isnan(sysInfo.performanceCoreFreq) || std::isinf(sysInfo.performanceCoreFreq)) {
                    sysInfo.performanceCoreFreq = 0.0;
                }
                if (std::isnan(sysInfo.efficiencyCoreFreq) || std::isinf(sysInfo.efficiencyCoreFreq)) {
                    sysInfo.efficiencyCoreFreq = 0.0;
                }
                if (std::isnan(sysInfo.gpuCoreFreq) || std::isinf(sysInfo.gpuCoreFreq)) {
                    sysInfo.gpuCoreFreq = 0.0;
                }
                
                // Temperature data validation
                if (std::isnan(sysInfo.cpuTemperature) || std::isinf(sysInfo.cpuTemperature)) {
                    sysInfo.cpuTemperature = 0.0;
                }
                if (std::isnan(sysInfo.gpuTemperature) || std::isinf(sysInfo.gpuTemperature)) {
                    sysInfo.gpuTemperature = 0.0;
                }
                
                // Network speed validation
                if (sysInfo.networkAdapterSpeed > 1000000000000ULL) {
                    Logger::Warn("Network adapter speed abnormal: " + std::to_string(sysInfo.networkAdapterSpeed));
                    sysInfo.networkAdapterSpeed = 0;
                }
            }
            catch (const std::exception& e) {
                Logger::Error("Exception during data validation: " + std::string(e.what()));
            }
            catch (...) {
                Logger::Error("Unknown exception during data validation");
            }

            // Write to shared memory (moved to TUI block after WiFi/BT populated)
            try {
                // SharedMemory write now handled in TUI update section below
            }
            catch (const std::bad_alloc& e) {
                Logger::Error("Out of memory while processing system info: " + std::string(e.what()));
            }
            catch (const std::exception& e) {
                Logger::Error("Exception while processing system info: " + std::string(e.what()));
            }
            catch (...) {
                Logger::Error("Unknown exception while processing system info");
            }
            
            // Update TUI with current data
            try {
                auto tuiDataStorage = std::make_unique<tcmt::TuiData>();
                tcmt::TuiData& tuiData = *tuiDataStorage;
                // Login identity is fixed for the process lifetime.
                static const tcmt::UserIdentity identity = tcmt::GetUserIdentity();
                tuiData.loginUser = identity.user;
                // Windows: "elevated" means the UAC token check; POSIX: euid 0.
                tuiData.processElevated = WinUtils::IsRunAsAdmin();
                tuiData.elevatedViaSudo = identity.viaSudo;
                tuiData.cpuName = sysInfo.cpuName;
                tuiData.cpuUsage = sysInfo.cpuUsage;
                tuiData.physicalCores = sysInfo.physicalCores;
                tuiData.performanceCores = sysInfo.performanceCores;
                tuiData.efficiencyCores = sysInfo.efficiencyCores;
                tuiData.pCoreFreq = sysInfo.performanceCoreFreq;
                tuiData.eCoreFreq = sysInfo.efficiencyCoreFreq;
                tuiData.cpuBaseFreq = sysInfo.cpuBaseFreq;
                tuiData.cpuTemp = sysInfo.cpuTemperature;
                tuiData.cpuPcoreTemp = sysInfo.cpuPcoreTemperature;
                tuiData.cpuEcoreTemp = sysInfo.cpuEcoreTemperature;
                tuiData.totalMemory = sysInfo.totalMemory;
                tuiData.usedMemory = sysInfo.usedMemory;
                tuiData.availableMemory = sysInfo.availableMemory;
                tuiData.compressedMemory = sysInfo.compressedMemory;
                tuiData.ramSpeed = sysInfo.ramSpeed;
                snprintf(tuiData.ramType, sizeof(tuiData.ramType), "%s", sysInfo.ramType);

                if (!sysInfo.gpus.empty()) {
                    tuiData.gpuName = sysInfo.gpuName;
                    tuiData.gpuMemory = sysInfo.gpuMemory;
                    tuiData.gpuUsage = sysInfo.gpuUsage;
                    tuiData.gpuMemoryPercent = sysInfo.gpuMemoryPercent;
                    // Full list for the panel/details; the scalars above keep
                    // describing the primary GPU for IPC and JSON.
                    tuiData.gpus.clear();
                    for (const auto& g : sysInfo.gpus) {
                        // Virtual display adapters (RDP, Parsec, VMware...) are
                        // not GPUs; listing them made the panel show a software
                        // adapter as if it were the real card.
                        if (g.isVirtual) continue;
                        tcmt::TuiData::GpuEntry e;
                        e.name = g.name;
                        e.driver = g.driver;
                        e.usage = g.usage;
                        e.memory = g.memory;
                        e.memoryPercent = g.memoryPercent;
                        e.unified = g.isUnified;
                        e.isVirtual = g.isVirtual;
                        e.coreCount = g.coreCount;
                        e.temperature = g.temperature;
                        e.clockMhz = g.coreClock;
                        e.maxClock = g.maxClock;
                        e.memClockMhz = g.memClock;
                        e.powerMw = g.powerMw;
                        e.powerLimitMw = g.powerLimitMw;
                        e.fanPercent = g.fanPercent;
                        e.serial = g.serial;
                        e.vbios = g.vbios;
                        e.cudaVersion = g.cudaVersion;
                        e.pcieGen = g.pcieGen;
                        e.pcieWidth = g.pcieWidth;
                        e.maxPcieGen = g.maxPcieGen;
                        e.maxPcieWidth = g.maxPcieWidth;
                        tuiData.gpus.push_back(e);
                    }
                }
                tuiData.gpuTemp = sysInfo.gpuTemperature;
                tuiData.cpuPower = sysInfo.cpuPower;
                tuiData.gpuPower = sysInfo.gpuPower;
                tuiData.anePower = sysInfo.anePower;
                tuiData.aneUsage = sysInfo.aneUsage;
                // PowerMonitor is the macOS energy-model implementation; on
                // Windows IsPowerAvailable() is a stub that always returns
                // false, so the panel said "unavailable" even when NVML had
                // GPU power. Any live source means the panel has data.
                sysInfo.powerAvailable =
                    (sysInfo.cpuPower > 0 || sysInfo.gpuPower > 0 || sysInfo.anePower > 0);
                tuiData.powerAvailable = sysInfo.powerAvailable;
                tuiData.gpuFreq = sysInfo.gpuFreq;
                // GPU fans (NVAPI RPM + NVML fallback)
                tuiData.gpuFans.clear();
                for (const auto& gf : GpuInfo::GetGpuFans()) {
                    tcmt::TuiData::GpuFanInfo fi;
                    fi.index = gf.index;
                    fi.speedRpm = gf.speedRpm;
                    fi.isRpm = gf.isRpm;
                    tuiData.gpuFans.push_back(fi);
                }
                // Keep legacy field for backward compat
                tuiData.gpuFanSpeed = tuiData.gpuFans.empty() ? -1 : tuiData.gpuFans[0].speedRpm;
                // PID monitor — top processes by memory (refresh every ~3s)
                { static int procCtr = 0;
                  static ProcessMonitor s_procMon;
                  if (++procCtr >= 3) {
                      procCtr = 0;
                      try { s_procMon.Refresh(); } catch (...) {}
                  }
                  tuiData.topProcesses.clear();
                  // IPC 写出去的是 sysInfo.topProcesses，不是 tuiData 这一份。
                  // 以前只填了 TUI，Avalonia 的进程页因此恒空（proc/json 一直是 []）。
                  sysInfo.topProcesses.clear();
                  for (const auto& e : s_procMon.GetTop()) {
                      tcmt::TuiData::ProcessTopEntry pe;
                      pe.pid = e.pid;
                      pe.name = e.name;
                      pe.path = e.path;
                      pe.memoryBytes = e.memoryBytes;
                      pe.cpuPercent = e.cpuPercent;
                      pe.gpuPercent = e.gpuPercent;
                      // Row context — see the macOS bridge in main_mac.cpp.
                      pe.threads = e.threads;
                      pe.cpuTimeMs = e.cpuTimeMs;
                      pe.state = e.state;
                      pe.user = e.user;
                      pe.ppid = e.ppid;
                      pe.parentName = e.parentName;
                      pe.parentPath = e.parentPath;
                      pe.readBps = e.readBps;
                      pe.writeBps = e.writeBps;
                      pe.netInBps = e.netInBps;
                      pe.netOutBps = e.netOutBps;
                      pe.netValid = e.netValid;
                      // energyWatts stays -1: Windows has no user-mode energy
                      // counter, and the details page hides the row for it.
                      tuiData.topProcesses.push_back(pe);

                      SystemInfo::ProcData sd;
                      sd.pid = e.pid;
                      sd.name = e.name;
                      sd.memoryBytes = e.memoryBytes;
                      sd.cpuPercent = e.cpuPercent;
                      sysInfo.topProcesses.push_back(std::move(sd));
                  }
                }

                // Disks
                for (const auto& disk : sysInfo.disks) {
                    tcmt::TuiData::DiskInfo di;
                    di.letter = disk.letter;
                    di.mountPoint = disk.mountPoint;
                    di.label = disk.label;
                    di.totalSize = disk.totalSize;
                    di.usedSpace = disk.usedSpace;
                    di.fileSystem = disk.fileSystem;
                    tuiData.disks.push_back(di);
                }

                // Physical disks (SMART)
                // Throughput comes from the PDH PhysicalDisk counters and is
                // sampled every tick, unlike the 60 s SMART scan above.
                DiskInfo::SampleIoRates(sysInfo.physicalDisks);
                for (const auto& pd : sysInfo.physicalDisks) {
                    tcmt::TuiData::PhysicalDiskInfo pi;
                    pi.model = WinUtils::WstringToString(pd.model);
                    pi.serial = WinUtils::WstringToString(pd.serialNumber);
                    pi.interfaceType = WinUtils::WstringToString(pd.interfaceType);
                    pi.diskType = WinUtils::WstringToString(pd.diskType);
                    pi.capacity = pd.capacity;
                    pi.temperature = pd.temperature;
                    pi.healthPct = pd.healthPercentage;
                    pi.smartSupported = pd.smartSupported;
                    pi.powerOnHours = pd.powerOnHours;
                    pi.wearLeveling = pd.wearLeveling;
                    pi.index = pd.physicalIndex;
                    pi.readBps = pd.readBytesPerSec;
                    pi.writeBps = pd.writeBytesPerSec;
                    for (int li = 0; li < pd.logicalDriveCount && li < 8; ++li)
                        pi.driveLetters.push_back(pd.logicalDriveLetters[li]);
                    for (int ai = 0; ai < pd.attributeCount && ai < 32; ai++) {
                        const auto& sa = pd.attributes[ai];
                        tcmt::TuiData::SmAttributeInfo ai2;
                        ai2.id = sa.id;
                        ai2.current = sa.current;
                        ai2.worst = sa.worst;
                        ai2.rawValue = sa.rawValue;
                        ai2.name = WinUtils::WstringToString(sa.name);
                        pi.attributes.push_back(ai2);
                    }
                    tuiData.physicalDisks.push_back(pi);
                }
                
                // Network adapters
                for (const auto& adapter : sysInfo.adapters) {
                    tcmt::TuiData::NetInfo ni;
                    // Convert wchar_t[] arrays to std::string
                    ni.name = WinUtils::WstringToString(adapter.name);
                    ni.description = WinUtils::WstringToString(adapter.description);
                    ni.ip = WinUtils::WstringToString(adapter.ipAddress);
                    ni.mac = WinUtils::WstringToString(adapter.mac);
                    ni.type = WinUtils::WstringToString(adapter.adapterType);
                    ni.speed = adapter.speed;
                    ni.downloadSpeed = adapter.downloadSpeed;
                    ni.uploadSpeed = adapter.uploadSpeed;
                    tuiData.adapters.push_back(ni);
                }
                
                tuiData.osVersion = sysInfo.osVersion;

                // ─── Per-core die temperatures and live per-core state ───
                // MSR and PDH reads need one call per core, so they run on the
                // 1 s cadence instead of every UI frame. SamplePerCore walks
                // the same topology as ReadPerCore, so index i is the same
                // physical core in both arrays.
                {
                    static std::chrono::steady_clock::time_point coreTempAt{};
                    static std::vector<float> coreTemps;
                    static std::vector<CpuInfo::CoreSample> coreSamples;
                    const auto nowT = std::chrono::steady_clock::now();
                    const bool due = coreTempAt.time_since_epoch().count() == 0 ||
                        std::chrono::duration_cast<std::chrono::milliseconds>(nowT - coreTempAt).count() >= 1000;
                    if (due) {
                        coreTempAt = nowT;
                        const auto temps = CpuTempReader::ReadPerCore();
                        coreTemps.assign(temps.begin(), temps.end());
                        if (cpuInfo) coreSamples = cpuInfo->SamplePerCore();
                    }
                    const int n = std::min(static_cast<int>((std::max)(
                        coreTemps.size(), coreSamples.size())), 16);
                    bool hybrid = false;
                    sysInfo.perCoreCount = n;
                    for (int ci = 0; ci < n; ++ci) {
                        sysInfo.perCoreTemp[ci] = ci < static_cast<int>(coreTemps.size())
                            ? coreTemps[ci] : 0.0f;
                        if (ci < static_cast<int>(coreSamples.size())) {
                            sysInfo.perCoreFreq[ci] = static_cast<float>(coreSamples[ci].freqMHz);
                            sysInfo.perCoreUsage[ci] = static_cast<float>(coreSamples[ci].usage);
                            sysInfo.perCoreIsE[ci] = coreSamples[ci].type;
                            if (coreSamples[ci].type == 1) hybrid = true;
                        } else {
                            sysInfo.perCoreFreq[ci] = 0.0f;
                            sysInfo.perCoreUsage[ci] = -1.0f;
                            sysInfo.perCoreIsE[ci] = 0;
                        }
                    }
                    sysInfo.perCorePEKnown = hybrid;
                }

                // ─── Per-core sensors ───
                tuiData.perCoreCount = std::min((int)sysInfo.perCoreCount, 16);
                tuiData.perCoreUsageCount = tuiData.perCoreCount;
                tuiData.perCoreFreqCount = tuiData.perCoreCount;
                tuiData.perCorePEKnown = sysInfo.perCorePEKnown;
                for (int ci = 0; ci < tuiData.perCoreCount; ci++) {
                    tuiData.perCoreTemp[ci] = sysInfo.perCoreTemp[ci];
                    tuiData.perCoreFreq[ci] = sysInfo.perCoreFreq[ci];
                    tuiData.perCoreUsage[ci] = sysInfo.perCoreUsage[ci];
                    tuiData.perCoreIsE[ci] = sysInfo.perCoreIsE[ci];
                }

                // ─── Network traffic history (sparkline) ───
                // Statics: tuiData is rebuilt each pass, so a ring kept inside
                // the struct reset to one sample and never drew a sparkline.
                static uint64_t s_dlHist[tcmt::TuiData::NET_HISTORY_MAX] = {};
                static uint64_t s_ulHist[tcmt::TuiData::NET_HISTORY_MAX] = {};
                static int s_histPos = 0;
                static int s_histLen = 0;
                // Per-adapter rings: a machine with two Wi-Fi interfaces gets
                // one chart column each instead of a single series that only
                // ever carried adapter 0.
                static constexpr int kMaxAdapterHist = 8;
                static uint64_t s_adl[kMaxAdapterHist][tcmt::TuiData::NET_HISTORY_MAX] = {};
                static uint64_t s_aul[kMaxAdapterHist][tcmt::TuiData::NET_HISTORY_MAX] = {};
                static int s_apos[kMaxAdapterHist] = {};
                static int s_alen[kMaxAdapterHist] = {};
                if (!tuiData.adapters.empty()) {
                    s_dlHist[s_histPos] = tuiData.adapters[0].downloadSpeed;
                    s_ulHist[s_histPos] = tuiData.adapters[0].uploadSpeed;
                    s_histPos = (s_histPos + 1) % tcmt::TuiData::NET_HISTORY_MAX;
                    if (s_histLen < tcmt::TuiData::NET_HISTORY_MAX) ++s_histLen;
                }
                const int nAdapt = (std::min)(static_cast<int>(tuiData.adapters.size()),
                                              kMaxAdapterHist);
                for (int ai = 0; ai < nAdapt; ++ai) {
                    s_adl[ai][s_apos[ai]] = tuiData.adapters[ai].downloadSpeed;
                    s_aul[ai][s_apos[ai]] = tuiData.adapters[ai].uploadSpeed;
                    s_apos[ai] = (s_apos[ai] + 1) % tcmt::TuiData::NET_HISTORY_MAX;
                    if (s_alen[ai] < tcmt::TuiData::NET_HISTORY_MAX) ++s_alen[ai];
                }
                std::memcpy(tuiData.dlHistory, s_dlHist, sizeof(s_dlHist));
                std::memcpy(tuiData.ulHistory, s_ulHist, sizeof(s_ulHist));
                tuiData.dlHistoryPos = s_histPos;
                tuiData.dlHistoryLen = s_histLen;
                tuiData.adapterHistory.resize(static_cast<size_t>(nAdapt));
                for (int ai = 0; ai < nAdapt; ++ai) {
                    auto& h = tuiData.adapterHistory[ai];
                    std::memcpy(h.dl, s_adl[ai], sizeof(h.dl));
                    std::memcpy(h.ul, s_aul[ai], sizeof(h.ul));
                    h.pos = s_apos[ai];
                    h.len = s_alen[ai];
                }

                // ─── Disk throughput history ───
                // Same static-ring pattern as the adapters: one series per
                // physical disk, index-aligned with tuiData.physicalDisks.
                static constexpr int kMaxDiskHist = 8;
                static uint64_t s_drd[kMaxDiskHist][tcmt::TuiData::NET_HISTORY_MAX] = {};
                static uint64_t s_dwr[kMaxDiskHist][tcmt::TuiData::NET_HISTORY_MAX] = {};
                static int s_dpos[kMaxDiskHist] = {};
                static int s_dlen[kMaxDiskHist] = {};
                const int nDiskHist = (std::min)(
                    static_cast<int>(tuiData.physicalDisks.size()), kMaxDiskHist);
                for (int k = 0; k < nDiskHist; ++k) {
                    s_drd[k][s_dpos[k]] = tuiData.physicalDisks[k].readBps;
                    s_dwr[k][s_dpos[k]] = tuiData.physicalDisks[k].writeBps;
                    s_dpos[k] = (s_dpos[k] + 1) % tcmt::TuiData::NET_HISTORY_MAX;
                    if (s_dlen[k] < tcmt::TuiData::NET_HISTORY_MAX) ++s_dlen[k];
                }
                tuiData.diskHistory.resize(static_cast<size_t>(nDiskHist));
                for (int k = 0; k < nDiskHist; ++k) {
                    auto& h = tuiData.diskHistory[k];
                    std::memcpy(h.rd, s_drd[k], sizeof(h.rd));
                    std::memcpy(h.wr, s_dwr[k], sizeof(h.wr));
                    h.pos = s_dpos[k];
                    h.len = s_dlen[k];
                }
                tuiData.connectionCount = ipcServer ? ipcServer->GetClientCount() : 0;
                if (ipcServer) {
                    auto ct = ipcServer->GetClientTypes();
                    tuiData.clientTypes.clear();
                    for (auto t : ct) tuiData.clientTypes.push_back(static_cast<uint8_t>(t));
                }
                // DIsk's temperature is merged into the unified temperature table. It should also be merged into sysInfo — IPC writes to
                // systemInfo.temperatures (see SharedMemoryManager_Windows),
                // Previously it was only appended to tuiData, so it was visible in the TUI but not on the interface.
                for (const auto& pd : tuiData.physicalDisks) {
                    if (pd.temperature > 0) {
                        std::string label = pd.model;
                        if (label.empty()) label = "Disk";
                        sysInfo.temperatures.push_back({label, pd.temperature});
                    }
                }
                // GPU temperature lives in its own field (NVML); the Temps panel
                // draws systemInfo.temperatures. Add it once if the temperature
                // collector did not already provide a GPU entry.
                if (sysInfo.gpuTemperature > 0) {
                    const bool hasGpuTemp = std::any_of(
                        sysInfo.temperatures.begin(), sysInfo.temperatures.end(),
                        [](const auto& t) { return t.first.find("GPU") != std::string::npos; });
                    if (!hasGpuTemp)
                        sysInfo.temperatures.push_back({"GPU Core", sysInfo.gpuTemperature});
                }
                tuiData.temperatures = sysInfo.temperatures;
                // Motherboard fans: Super I/O's tachometer, refreshed together with the temperature reading, here we only take the cache.
                tuiData.fans = TemperatureWrapper::GetFans();
                if (!sysInfo.tpms.empty() && sysInfo.tpms[0].isPresent) {
                    auto& tpm = sysInfo.tpms[0];
                    tuiData.tpmInfo = WinUtils::WstringToString(tpm.manufacturer)
                                    + " v" + WinUtils::WstringToString(tpm.firmwareVersion);
                    if (!tpm.isEnabled) tuiData.tpmInfo += " (Disabled)";
                    else if (!tpm.isActive) tuiData.tpmInfo += " (Inactive)";
                } else {
                    tuiData.tpmInfo = "No TPM";
                }

                // WiFi & Bluetooth (every ~3s, or immediate on ETW event)
                { static int wbCtr = 0;
                  static WiFiInfo s_wifi;
                  static BluetoothInfo s_bt;
                  bool forcePoll = coordinator.IsWifiDirty() || coordinator.IsBtDirty();
                  if (++wbCtr >= 3 || forcePoll) { wbCtr = 0;
                      try { s_wifi.Detect(); } catch (...) {}
                      if (s_btNotify.Poll() || forcePoll) { try { s_bt.Detect(); } catch (...) {} }
                  }
                  const auto& wd = s_wifi.GetData();
                  // hasWiFi express "This machine has a wireless network card", and whether the radio is on or off is a different matter:
                  // When the radio is turned off, the interface is still enumerated, and the interface should be able to say Off rather than disappearing entirely.
                  tuiData.hasWiFi = wd.hasAdapter;
                  tuiData.wifiPowerOn = wd.powerOn;
                  tuiData.wifiConnected = wd.isConnected;
                  tuiData.wifiSSID = wd.ssid;
                  tuiData.wifiBSSID = wd.bssid;
                  tuiData.wifiRSSI = wd.rssi;
                  tuiData.wifiChannel = wd.channel;
                  tuiData.wifiSecurity = wd.security;
                  tuiData.wifiBand = wd.band;
                  tuiData.wifiGen = wd.wifiGen;
                  tuiData.wifiTxRate = wd.txRate;
                  tuiData.wifiChipset = wd.chipset;
                  sysInfo.wifiPowerOn = wd.powerOn;
                  sysInfo.wifiIsConnected = wd.isConnected;
                  sysInfo.wifiSSID = wd.ssid;
                  sysInfo.wifiRSSI = wd.rssi;
                  sysInfo.wifiChannel = wd.channel;
                  sysInfo.wifiSecurity = wd.security;
                  sysInfo.wifiBand = wd.band;
                  sysInfo.wifiGen = wd.wifiGen;
                  const auto& bd = s_bt.GetData();
                  tuiData.hasBluetooth = bd.adapter.powerOn || !bd.devices.empty();
                  tuiData.btPowerOn = bd.adapter.powerOn;
                  tuiData.btChipset = bd.adapter.chipset;
                  tuiData.btDevices.clear();
                  int btConnected = 0;
                  for (const auto& dev : bd.devices) {
                      tcmt::TuiData::BtDeviceInfo d;
                      d.name = dev.name;
                      d.type = dev.type;
                      d.battery = CompactBatteryText(dev);
                      d.rssi = dev.rssi;
                      d.connected = dev.connected;
                      if (dev.connected) ++btConnected;
                      tuiData.btDevices.push_back(std::move(d));
                  }
                  tuiData.btDeviceCount = btConnected;
                  sysInfo.btPowerOn = bd.adapter.powerOn;
                  sysInfo.btDeviceCount = btConnected;
                  sysInfo.btDeviceName = JoinConnectedDeviceNames(bd, 63);

                  // Write WiFi & Bluetooth to shared memory block (via WriteToSharedMemory below)
                  sysInfo.wifiPowerOn = wd.powerOn;
                  sysInfo.wifiIsConnected = wd.isConnected;
                }

                tuiData.timestamp = FormatDateTime(std::chrono::system_clock::now());
                // The "Sample: Nms" in the top left corner of the dashboard header. macOS always has it,
                // Windows never fills this path, so it never shows there.
                tuiData.sampleIntervalMs = g_sampleIntervalMs.load();

                tuiApp.UpdateData(tuiData);

                // Live push status for the TUI (handshake visibility).
                if (g_push.active) {
                    if (g_push.probe.IsBlocked())
                        g_push.status = "blocked";
                    else if (g_push.probe.Token().empty()) {
                        g_push.status = "connecting...";
                    } else {
                        // Two-way: the id says the server accepted us, the ack
                        // age says it is still receiving what we send.
                        g_push.status = "uploading (" + g_push.probe.DeviceId() + ")";
                        const int64_t ackAge = g_push.probe.LastAckAgeSec();
                        if (ackAge >= 0)
                            g_push.status += " | confirmed "
                                           + std::to_string(g_push.probe.LastAckCount())
                                           + " " + std::to_string(ackAge) + "s ago";
                        if (g_push.probe.DeviceChannelConnected()) g_push.status += " | live";
                    }
                }

                // Upload gate (configurable 1..60 s via TUI). Every collection
                // tick is queued; the probe batches the queue when due.
                {
                    // A cadence the server pushed. The upload thread already
                    // follows it; the collection tick has to as well, or the
                    // queue keeps filling at the old rhythm. Written back to
                    // the config so a restart does not undo it.
                    const int pushed = g_pushed.TakeIntervalSec();
                    if (pushed >= 1) {
                        const int cadence = (std::max)(1, (std::min)(pushed, 60));
                        if (cadence != g_push.intervalSec) {
                            g_push.intervalSec = cadence;
                            g_push.intervalMs = static_cast<int64_t>(cadence) * 1000;
                            g_push.probe.SetUploadIntervalSec(cadence);
                            auto& cfg = GetServerCfg();
                            cfg.SetInt("server.intervalSec", cadence);
                            cfg.Save();
                            Logger::Info("server pushed interval " + std::to_string(cadence) + "s");
                        }
                    }
                    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    const bool due = g_push.lastPushMs == 0 ||
                        nowMs - g_push.lastPushMs >= g_push.intervalMs;
                    // Queue even before registration so the backfill replays
                    // the history collected while the server is unreachable.
                    if (g_push.active) {
                        std::string body = "{";
                        char buf[512];
                        snprintf(buf, sizeof(buf),
                            "\"cpu_usage\":%.1f,\"cpu_temp\":%.1f,"
                            "\"memory_used\":%llu,\"memory_total\":%llu,"
                            "\"gpu_usage\":%.1f,\"gpu_temp\":%.1f,"
                            "\"cpu_name\":\"%s\",\"gpu_name\":\"%s\","
                            "\"os_version\":\"%s\",\"uptime\":%llu",
                            tuiData.cpuUsage, tuiData.cpuTemp,
                            (unsigned long long)tuiData.usedMemory,
                            (unsigned long long)tuiData.totalMemory,
                            tuiData.gpuUsage, tuiData.gpuTemp,
                            JsonSafe(tuiData.cpuName).c_str(),
                            JsonSafe(tuiData.gpuName).c_str(),
                            JsonSafe(tuiData.osVersion).c_str(),
                            (unsigned long long)tuiData.uptimeSeconds);
                        body += buf;
                        // Disks (volumes): name + used/total bytes. Health is a
                        // property of the physical disk, so map it back by drive
                        // letter; unknown/SMART-less disks omit the field rather
                        // than reporting 0 (which reads as "0% healthy").
                        body += ",\"disks\":[";
                        for (size_t di = 0; di < tuiData.disks.size(); ++di) {
                            if (di) body += ",";
                            const auto& dsk = tuiData.disks[di];
                            std::string dname = !dsk.label.empty() ? dsk.label
                                : (dsk.letter ? std::string(1, dsk.letter) : std::string("?"));
                            int health = -1;
                            if (dsk.letter) {
                                const char vol = (dsk.letter >= 'a' && dsk.letter <= 'z')
                                    ? static_cast<char>(dsk.letter - 'a' + 'A') : dsk.letter;
                                for (const auto& pd : tuiData.physicalDisks) {
                                    if (!pd.smartSupported) continue;
                                    bool owns = false;
                                    for (char dl : pd.driveLetters) {
                                        const char up = (dl >= 'a' && dl <= 'z')
                                            ? static_cast<char>(dl - 'a' + 'A') : dl;
                                        if (up == vol) { owns = true; break; }
                                    }
                                    if (owns) { health = static_cast<int>(pd.healthPct); break; }
                                }
                            }
                            std::string dobj = "{\"name\":\"" + JsonSafe(dname) + "\"";
                            char db[96];
                            if (health >= 0) {
                                snprintf(db, sizeof(db), ",\"health\":%d", health);
                                dobj += db;
                            }
                            snprintf(db, sizeof(db), ",\"used\":%llu,\"total\":%llu}",
                                     (unsigned long long)dsk.usedSpace,
                                     (unsigned long long)dsk.totalSize);
                            dobj += db;
                            body += dobj;
                        }
                        body += "]";
                        // Network adapters: name + down/up speeds (bytes/s).
                        body += ",\"net\":[";
                        for (size_t ni = 0; ni < tuiData.adapters.size(); ++ni) {
                            if (ni) body += ",";
                            char nb[256];
                            snprintf(nb, sizeof(nb), "{\"name\":\"%s\",\"down\":%llu,\"up\":%llu}",
                                     JsonSafe(tuiData.adapters[ni].name).c_str(),
                                     (unsigned long long)tuiData.adapters[ni].downloadSpeed,
                                     (unsigned long long)tuiData.adapters[ni].uploadSpeed);
                            body += nb;
                        }
                        body += "]";
                        // Battery (optional — -1 means no battery).
                        if (tuiData.batteryPercent >= 0) {
                            char bb[96];
                            snprintf(bb, sizeof(bb),
                                     ",\"battery\":{\"percent\":%d,\"charging\":%s,\"health\":%.1f}",
                                     tuiData.batteryPercent,
                                     tuiData.acOnline ? "true" : "false",
                                     tuiData.batteryHealthPercent);
                            body += bb;
                        }
                        auto temps = TemperatureWrapper::GetTemperatures();
                        body += ",\"temperatures\":[";
                        bool firstTemp = true;
                        for (const auto& [name, value] : temps) {
                            if (!std::isfinite(value)) continue;
                            if (!firstTemp) body += ",";
                            firstTemp = false;
                            char tb[192];
                            snprintf(tb, sizeof(tb),
                                     "{\"name\":\"%s\",\"value\":%.1f,\"unit\":\"C\"}",
                                     JsonSafe(name).c_str(), value);
                            body += tb;
                        }
                        body += "]";
                        // Motherboard fans (Super I/O tach). Absent sensor means
                        // no key at all — same as battery above.
                        if (!tuiData.fans.empty()) {
                            body += ",\"fans\":[";
                            for (size_t fi = 0; fi < tuiData.fans.size(); ++fi) {
                                if (fi) body += ",";
                                char fb[192];
                                snprintf(fb, sizeof(fb), "{\"name\":\"%s\",\"rpm\":%d}",
                                         JsonSafe(tuiData.fans[fi].first).c_str(),
                                         tuiData.fans[fi].second);
                                body += fb;
                            }
                            body += "]";
                        }
                        // Per-core die temperatures; "core" is the array index.
                        if (tuiData.perCoreCount > 0) {
                            body += ",\"perCore\":[";
                            for (uint8_t ci = 0; ci < tuiData.perCoreCount; ++ci) {
                                if (ci) body += ",";
                                char cb[64];
                                snprintf(cb, sizeof(cb), "{\"core\":%d,\"temp\":%.1f}",
                                         static_cast<int>(ci),
                                         static_cast<double>(tuiData.perCoreTemp[ci]));
                                body += cb;
                            }
                            body += "]";
                        }
                        body += "}";
                        g_push.probe.PostSnapshot(g_pushed.ApplySectionFilter(std::move(body)));
                        if (due) {
                            g_push.probe.RequestFlush();
                            g_push.lastPushMs = nowMs;
                        }
                    }
                }

                // Write to shared memory (after WiFi/BT data populated)
                try {
                    if (SharedMemoryManager::GetBuffer()) {
                        SharedMemoryManager::WriteToSharedMemory(sysInfo);
                    }
                } catch (...) {}
            }
            catch (const std::exception& e) {
                Logger::Warn("TUI data update failed: " + std::string(e.what()));
            }

            // Calculate loop execution time and adaptive sleep - optimize refresh speed, enhanced exception handling
            try {
                auto loopEnd = std::chrono::high_resolution_clock::now();
                auto loopDuration = std::chrono::duration_cast<std::chrono::milliseconds>(loopEnd - loopStart);
                
                // 采样间隔由设置页控制，值来自 g_sampleIntervalMs。
                int targetCycleTime = g_sampleIntervalMs.load();
                int sleepTime = (std::max)(targetCycleTime - static_cast<int>(loopDuration.count()), 100); // Min sleep 100ms
                
                if (isDetailedLogging) {
                    double loopTimeSeconds = loopDuration.count() / 1000.0;
                    double sleepTimeSeconds = sleepTime / 1000.0;
                    
                    if (loopTimeSeconds < 0 || loopTimeSeconds > 60) {
                        Logger::Warn("Loop time calculation abnormal: " + std::to_string(loopTimeSeconds) + " seconds");
                    }
                    
                    std::stringstream ss;
                    ss << std::fixed << std::setprecision(2);
                    ss << "Main monitoring loop #" << loopCounter << " executed in " 
                       << loopTimeSeconds << "s, will sleep for " << sleepTimeSeconds << "s";
                    
                    Logger::Debug(ss.str());
                }
                
                // Check exit flag during sleep - use shorter check interval for better responsiveness
                auto sleepStart = std::chrono::high_resolution_clock::now();
                while (!g_shouldExit.load()) {
                    try {
                        auto now = std::chrono::high_resolution_clock::now();
                        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - sleepStart);
                        if (elapsed.count() >= sleepTime) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    }
                    catch (const std::exception& e) {
                        Logger::Warn("Exception during sleep: " + std::string(e.what()));
                        break;
                    }
                    catch (...) {
                        Logger::Warn("Unknown exception during sleep");
                        break;
                    }
                }
            }
            catch (const std::exception& e) {
                Logger::Error("Exception while calculating loop time: " + std::string(e.what()));
                try {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                } catch (...) {
                    Logger::Fatal("System sleep function abnormal");
                }
            }
            catch (...) {
                Logger::Error("Unknown exception while calculating loop time");
                try {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                } catch (...) {
                    Logger::Fatal("System sleep function abnormal");
                }
            }
            
            // Safely increment loop counter
            try {
                // Push sensor history
                if (historyLogger.IsRunning()) {
                    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    std::vector<SensorSnapshot> snapshots;
                    snapshots.push_back({"cpu/usage", sysInfo.cpuUsage, "%", (uint64_t)nowMs});
                    snapshots.push_back({"cpu/temperature", sysInfo.cpuTemperature, "C", (uint64_t)nowMs});
                    snapshots.push_back({"gpu/usage", sysInfo.gpuUsage, "%", (uint64_t)nowMs});
                    snapshots.push_back({"gpu/temperature", sysInfo.gpuTemperature, "C", (uint64_t)nowMs});
                    if (sysInfo.totalMemory > 0) {
                        double memPct = 100.0 * sysInfo.usedMemory / sysInfo.totalMemory;
                        snapshots.push_back({"memory/percent", memPct, "%", (uint64_t)nowMs});
                    }
                    if (sysInfo.batteryPercent >= 0)
                        snapshots.push_back({"battery/percent", (double)sysInfo.batteryPercent, "%", (uint64_t)nowMs});
                    // USB detection (every ~10 seconds)
                    static int usbCheckCounter = 0;
                    static size_t prevUsbCount = 0;
                    if (s_usbNotify.Poll() || s_hubNotify.Poll()) usbCheckCounter = 20;
                    if (++usbCheckCounter >= 20) {
                        usbCheckCounter = 0;
                        try {
                            UsbInfo usb;
                            usb.Detect();
                            const auto& devs = usb.GetDevices();
                            if (devs.size() != prevUsbCount) {
                                if (devs.empty())
                                    Logger::Info("USB: all devices removed");
                                else {
                                    Logger::Info("USB: " + std::to_string(devs.size()) + " device(s)");
                                    for (size_t di = 0; di < std::min(devs.size(), size_t(8)); ++di)
                                        Logger::Debug("  " + devs[di].name + " VID:" + std::to_string(devs[di].vid)
                                                    + " PID:" + std::to_string(devs[di].pid));
                                }
                                prevUsbCount = devs.size();
                            }
                        } catch (...) {}
                    }

                    historyLogger.WriteBatch(snapshots);
                    }

                loopCounter++;
                
                if (loopCounter < 0 || loopCounter > 2000000000) {
                    Logger::Warn("Loop counter abnormal, resetting to 1");
                    loopCounter = 1;
                }
            }
            catch (...) {
                Logger::Error("Failed to update loop counter");
                loopCounter = 1;
            }
            
            // Set flag after first run
            if (isFirstRun) {
                isFirstRun = false;
            }
        }
        catch (const std::bad_alloc& e) {
            Logger::Critical("Memory allocation exception in main loop: " + std::string(e.what()));
            try {
                std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            } catch (...) {
                Logger::Fatal("Cannot execute sleep, system severe exception");
            }
            continue;
        }
        catch (const std::exception& e) {
            Logger::Critical("Exception in main loop: " + std::string(e.what()));
            try {
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            } catch (...) {
                Logger::Fatal("Cannot execute sleep, system severe exception");
            }
            continue;
        }
        catch (...) {
            Logger::Fatal("Unknown exception in main loop");
            try {
                std::this_thread::sleep_for(std::chrono::milliseconds(1000));
            } catch (...) {
                SafeExit(1);
            }
            continue;
        }
    }

    // Staged on purpose: if Ctrl+C ever stops short, the log shows which
    // thread join never returned.
    Logger::Info("Monitoring loop finished, stopping collection threads");
    coordinator.Stop();
    Logger::Info("Collection threads stopped");
}

// Windows Terminal, when installed, renders the TUI far better than conhost:
// it has a real font fallback chain, so the box-drawing and CJK glyphs the TUI
// relies on stop turning into blanks, and resizing does not leave half cells
// behind. A console app cannot switch its host from the inside, but it can
// hand itself to `wt.exe` and exit — the new tab starts in the same directory
// with the same arguments. Opt out with TCMT_NO_WT=1 or run --in-wt yourself.
static bool TryRelaunchInWindowsTerminal(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--mcp" || arg == "--json" || arg == "--watchdog" || arg == "--in-wt" ||
            arg == "--in-conpty-child") {
            return false;   // non-interactive modes must not change hosts
        }
    }
    // A debugger owns this process: handing off to wt.exe would exit the
    // debuggee and leave the new copy in another window unattached.
    if (IsDebuggerPresent()) return false;
#if defined(_DEBUG)
    // Debug builds run as administrator keep the current console and use the
    // in-process ConPTY self-host path instead of replacing the terminal.
    if (WinUtils::IsRunAsAdmin()) return false;
#endif
    wchar_t probe[8] = {};
    if (GetEnvironmentVariableW(L"WT_SESSION", probe, 8) > 0) return false;   // already there
    if (GetEnvironmentVariableW(L"TCMT_NO_WT", probe, 8) > 0) return false;
    if (GetConsoleWindow() == nullptr) return false;                          // output redirected

    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) return false;

    // The alias lives in WindowsApps and is not always on PATH for a service
    // context, so prefer the absolute path and fall back to the bare name.
    std::wstring wt;
    wchar_t localAppData[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
        const std::wstring candidate =
            std::wstring(localAppData) + L"\\Microsoft\\WindowsApps\\wt.exe";
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            wt = candidate;
        }
    }
    if (wt.empty()) wt = L"wt.exe";

    std::wstring cmd = L"\"" + wt + L"\" -w 0 nt --title \"TCMT-M\" -- \"" + exe + L"\"";
    for (int i = 1; i < argc; ++i) {
        cmd += L" \"" + Utf8ToWideText(argv[i]) + L"\"";
    }
    // Last, so the child sees the caller's arguments in their original
    // positions; this one only marks the process as already re-launched.
    cmd += L" --in-wt";
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &si, &pi)) {
        return false;   // no Terminal: stay in this console
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

#if defined(_DEBUG)
// ---------------------------------------------------------------- ConPTY self-host
// In a Debug build run as administrator, keep the current console window instead
// of handing off to Windows Terminal. The console is conhost, which does not
// put the process inside a pseudo console, so the relay below creates a ConPTY
// with CreatePseudoConsole and relaunches this executable attached to it as a
// child. Input and output of the pseudo console are forwarded to the console
// this process already owns. Release builds are unchanged.
namespace {

typedef HRESULT(WINAPI* CreatePseudoConsoleFn)(COORD, HANDLE, HANDLE, DWORD, HANDLE*);
typedef HRESULT(WINAPI* ResizePseudoConsoleFn)(HANDLE, COORD);
typedef void(WINAPI* ClosePseudoConsoleFn)(HANDLE);

struct ConptyApi {
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ClosePseudoConsoleFn close = nullptr;
};

bool LoadConptyApi(ConptyApi& api) {
    HMODULE mod = GetModuleHandleW(L"kernelbase.dll");
    if (!mod) mod = LoadLibraryW(L"kernelbase.dll");
    if (!mod) return false;
    api.create = reinterpret_cast<CreatePseudoConsoleFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "CreatePseudoConsole")));
    api.resize = reinterpret_cast<ResizePseudoConsoleFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "ResizePseudoConsole")));
    api.close = reinterpret_cast<ClosePseudoConsoleFn>(
        reinterpret_cast<void*>(GetProcAddress(mod, "ClosePseudoConsole")));
    return api.create && api.resize && api.close;
}

bool HasArgW(int argc, char* argv[], const char* flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], flag) == 0) return true;
    }
    return false;
}

std::string EncodeUtf8(char16_t ch) {
    std::string out;
    const unsigned cp = ch;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

std::string VtArrow(const char* final, DWORD state) {
    const bool shift = (state & SHIFT_PRESSED) != 0;
    const bool ctrl = (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
    const bool alt = (state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;
    if (!shift && !ctrl && !alt) return std::string("\x1b[") + final;
    const int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    return std::string("\x1b[1;") + std::to_string(mod) + final;
}

std::string VtKeyEvent(const KEY_EVENT_RECORD& k) {
    const DWORD state = k.dwControlKeyState;
    const bool ctrl = (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
    switch (k.wVirtualKeyCode) {
    case VK_UP: return VtArrow("A", state);
    case VK_DOWN: return VtArrow("B", state);
    case VK_RIGHT: return VtArrow("C", state);
    case VK_LEFT: return VtArrow("D", state);
    case VK_HOME: return VtArrow("H", state);
    case VK_END: return VtArrow("F", state);
    case VK_INSERT: return (state & SHIFT_PRESSED) ? "\x1b[2;2~" : "\x1b[2~";
    case VK_DELETE: return (state & SHIFT_PRESSED) ? "\x1b[3;2~" : "\x1b[3~";
    case VK_PRIOR: return (state & SHIFT_PRESSED) ? "\x1b[5;2~" : "\x1b[5~";
    case VK_NEXT: return (state & SHIFT_PRESSED) ? "\x1b[6;2~" : "\x1b[6~";
    case VK_F1: return (state & SHIFT_PRESSED) ? "\x1b[1;2P" : (ctrl ? "\x1b[1;5P" : "\x1bOP");
    case VK_F2: return (state & SHIFT_PRESSED) ? "\x1b[1;2Q" : (ctrl ? "\x1b[1;5Q" : "\x1bOQ");
    case VK_F3: return (state & SHIFT_PRESSED) ? "\x1b[1;2R" : (ctrl ? "\x1b[1;5R" : "\x1bOR");
    case VK_F4: return (state & SHIFT_PRESSED) ? "\x1b[1;2S" : (ctrl ? "\x1b[1;5S" : "\x1bOS");
    case VK_F5: return (state & SHIFT_PRESSED) ? "\x1b[15;2~" : "\x1b[15~";
    case VK_F6: return (state & SHIFT_PRESSED) ? "\x1b[17;2~" : "\x1b[17~";
    case VK_F7: return (state & SHIFT_PRESSED) ? "\x1b[18;2~" : "\x1b[18~";
    case VK_F8: return (state & SHIFT_PRESSED) ? "\x1b[19;2~" : "\x1b[19~";
    case VK_F9: return (state & SHIFT_PRESSED) ? "\x1b[20;2~" : "\x1b[20~";
    case VK_F10: return (state & SHIFT_PRESSED) ? "\x1b[21;2~" : "\x1b[21~";
    case VK_F11: return (state & SHIFT_PRESSED) ? "\x1b[23;2~" : "\x1b[23~";
    case VK_F12: return (state & SHIFT_PRESSED) ? "\x1b[24;2~" : "\x1b[24~";
    default: break;
    }
    wchar_t ch = k.uChar.UnicodeChar;
    if (ch == 0) return {};
    if (ch == L'\r') return "\r";
    if (ch == L'\t') return "\t";
    if (ch == L'\b' || ch == 0x7F) return std::string(1, '\x7f');
    if (ch < 0x20) return std::string(1, static_cast<char>(ch));
    if (ch == 0x7F) return std::string(1, '\x7f');
    if (ctrl && ch == L' ') return std::string(1, '\0');
    // Surrogate pair (emoji etc.): let WideCharToMultiByte handle it when possible.
    if (ch >= 0xD800 && ch <= 0xDBFF) return {};
    return EncodeUtf8(static_cast<char16_t>(ch));
}

std::string VtMouseEvent(const MOUSE_EVENT_RECORD& m, int& lastButton) {
    const short x = static_cast<short>(m.dwMousePosition.X + 1);
    const short y = static_cast<short>(m.dwMousePosition.Y + 1);
    int button = lastButton;
    int flags = 0;
    if (m.dwEventFlags == MOUSE_WHEELED) {
        const SHORT delta = static_cast<SHORT>(HIWORD(m.dwButtonState));
        button = delta > 0 ? 64 : 65;
        flags = 0;
    } else if (m.dwEventFlags == MOUSE_HWHEELED) {
        const SHORT delta = static_cast<SHORT>(HIWORD(m.dwButtonState));
        button = delta > 0 ? 66 : 67;
        flags = 0;
    } else {
        if (m.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED) button = 0;
        else if (m.dwButtonState & RIGHTMOST_BUTTON_PRESSED) button = 2;
        else if (m.dwButtonState & FROM_LEFT_2ND_BUTTON_PRESSED) button = 1;
        else if (m.dwButtonState == 0 && m.dwEventFlags == 0) {
            // Button release: report the last held button.
            std::string seq = "\x1b[<" + std::to_string(button) + ";" + std::to_string(x) + ";" + std::to_string(y) + "m";
            return seq;
        }
        if (m.dwEventFlags & MOUSE_MOVED) flags |= 32;
        lastButton = button;
    }
    if (m.dwControlKeyState & SHIFT_PRESSED) flags |= 4;
    if (m.dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) flags |= 8;
    if (m.dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) flags |= 16;
    return "\x1b[<" + std::to_string(button + flags) + ";" + std::to_string(x) + ";" + std::to_string(y) + "M";
}

COORD ConsoleWindowSize(HANDLE hOut) {
    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    if (GetConsoleScreenBufferInfo(hOut, &csbi)) {
        COORD size;
        size.X = static_cast<SHORT>(csbi.srWindow.Right - csbi.srWindow.Left + 1);
        size.Y = static_cast<SHORT>(csbi.srWindow.Bottom - csbi.srWindow.Top + 1);
        if (size.X > 0 && size.Y > 0) return size;
    }
    return COORD{80, 24};
}

bool WriteAll(HANDLE h, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        DWORD chunk = static_cast<DWORD>((std::min)(len - off, static_cast<size_t>(4096)));
        DWORD written = 0;
        if (!WriteFile(h, data + off, chunk, &written, nullptr) || written == 0) return false;
        off += written;
    }
    return true;
}

// Returns true when a child was hosted and its exit code was stored.
bool TrySelfHostConpty(int argc, char* argv[], int& exitCode) {
    if (HasArgW(argc, argv, "--mcp") || HasArgW(argc, argv, "--json") ||
        HasArgW(argc, argv, "--watchdog") || HasArgW(argc, argv, "--in-wt") ||
        HasArgW(argc, argv, "--in-conpty-child")) {
        return false;
    }
    if (!WinUtils::IsRunAsAdmin()) return false;
    // A debugger is attached: stay in this process so breakpoints work.
    if (IsDebuggerPresent()) return false;
    wchar_t probe[8] = {};
    if (GetEnvironmentVariableW(L"WT_SESSION", probe, 8) > 0) return false;   // already in a ConPTY host
    if (GetEnvironmentVariableW(L"TCMT_NO_CONPTY", probe, 8) > 0) return false;

    ConptyApi api;
    if (!LoadConptyApi(api)) return false;

    const HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    const HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD inMode = 0, outMode = 0;
    if (!GetConsoleMode(hIn, &inMode) || !GetConsoleMode(hOut, &outMode)) return false;
    if (!(outMode & ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        // ConPTY emits VT sequences; without VT processing on this console the
        // screen would fill with escape text. Enable it if the console supports it.
        DWORD probeMode = outMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_PROCESSED_OUTPUT;
        if (!SetConsoleMode(hOut, probeMode)) return false;
        SetConsoleMode(hOut, outMode);
    }

    HANDLE inputRead = nullptr, inputWrite = nullptr;
    HANDLE outputRead = nullptr, outputWrite = nullptr;
    if (!CreatePipe(&inputRead, &inputWrite, nullptr, 0)) return false;
    // A 64 KiB buffer lets a full notcurses frame arrive in one or two reads
    // instead of many 4 KiB ones, which the relay below can coalesce.
    if (!CreatePipe(&outputRead, &outputWrite, nullptr, 64 * 1024)) {
        CloseHandle(inputRead); CloseHandle(inputWrite);
        return false;
    }

    const COORD size = ConsoleWindowSize(hOut);
    HANDLE hPC = nullptr;
    HRESULT hr = api.create(size, inputRead, outputWrite, 0, &hPC);
    if (FAILED(hr) || !hPC) {
        CloseHandle(inputRead); CloseHandle(inputWrite);
        CloseHandle(outputRead); CloseHandle(outputWrite);
        return false;
    }

    wchar_t exe[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe, MAX_PATH) == 0) {
        api.close(hPC);
        CloseHandle(inputRead); CloseHandle(inputWrite);
        CloseHandle(outputRead); CloseHandle(outputWrite);
        return false;
    }
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\"";
    for (int i = 1; i < argc; ++i) cmd += L" \"" + Utf8ToWideText(argv[i]) + L"\"";
    cmd += L" --in-conpty-child";
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOEXW siex{};
    siex.StartupInfo.cb = sizeof(siex);
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    PPROC_THREAD_ATTRIBUTE_LIST attr =
        static_cast<PPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, attrSize));
    if (!attr || !InitializeProcThreadAttributeList(attr, 1, 0, &attrSize)) {
        if (attr) HeapFree(GetProcessHeap(), 0, attr);
        api.close(hPC);
        CloseHandle(inputRead); CloseHandle(inputWrite);
        CloseHandle(outputRead); CloseHandle(outputWrite);
        return false;
    }
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
    UpdateProcThreadAttribute(attr, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, hPC,
                              sizeof(hPC), nullptr, nullptr);
    siex.lpAttributeList = attr;

    // Tell the child it is already inside a ConPTY so it keeps Unicode glyphs
    // instead of falling back to ASCII for lack of WT_SESSION.
    wchar_t oldConpty[8] = {};
    const DWORD oldConptyLen = GetEnvironmentVariableW(L"TCMT_CONPTY", oldConpty, 8);
    SetEnvironmentVariableW(L"TCMT_CONPTY", L"1");

    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE,
                                        EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                        &siex.StartupInfo, &pi);
    if (oldConptyLen > 0) SetEnvironmentVariableW(L"TCMT_CONPTY", oldConpty);
    else if (oldConptyLen == 0) SetEnvironmentVariableW(L"TCMT_CONPTY", nullptr);

    DeleteProcThreadAttributeList(attr);
    HeapFree(GetProcessHeap(), 0, attr);
    // The pseudo console has its copies of the two channel ends now.
    CloseHandle(inputRead);
    CloseHandle(outputWrite);
    if (!created) {
        api.close(hPC);
        CloseHandle(inputWrite);
        CloseHandle(outputRead);
        return false;
    }
    CloseHandle(pi.hThread);

    // Put this console into raw VT output / character input. Ctrl+C is passed
    // through as a key to the child TUI; the parent must not consume it.
    const DWORD newIn = (inMode & ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                                           ENABLE_PROCESSED_INPUT | ENABLE_QUICK_EDIT_MODE |
                                           ENABLE_VIRTUAL_TERMINAL_INPUT)) |
                        ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS | ENABLE_MOUSE_INPUT;
    SetConsoleMode(hIn, newIn);
    SetConsoleMode(hOut, outMode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    // The pseudo console sends UTF-8; WriteConsoleA decodes with this console's
    // output code page, so switch both code pages to UTF-8 while relaying.
    const UINT oldOutCp = GetConsoleOutputCP();
    const UINT oldInCp = GetConsoleCP();
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    std::atomic<bool> stop{false};
    std::thread outThread([&]() {
        std::vector<char> buf(64 * 1024);
        std::string pending;
        for (;;) {
            DWORD n = 0;
            if (!ReadFile(outputRead, buf.data(), static_cast<DWORD>(buf.size()), &n, nullptr) || n == 0) {
                break;
            }
            pending.append(buf.data(), n);
            // ConPTY hands a repaint over in several pipe-sized pieces. Drain
            // whatever is already queued and hand the outer console a single
            // WriteConsoleA per burst: classic conhost paints each call as it
            // arrives, which showed up as a top-to-bottom sweep when opening a
            // detail page.
            for (;;) {
                DWORD avail = 0;
                if (!PeekNamedPipe(outputRead, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) {
                    break;
                }
                const DWORD want = (std::min)(avail, static_cast<DWORD>(buf.size()));
                DWORD got = 0;
                if (!ReadFile(outputRead, buf.data(), want, &got, nullptr) || got == 0) break;
                pending.append(buf.data(), got);
                if (pending.size() >= (1u << 20)) break;
            }
            size_t off = 0;
            while (off < pending.size()) {
                const DWORD want = static_cast<DWORD>(
                    (std::min)(pending.size() - off, static_cast<size_t>(1u << 20)));
                DWORD written = 0;
                if (!WriteConsoleA(hOut, pending.data() + off, want, &written, nullptr) ||
                    written == 0) {
                    if (!WriteAll(hOut, pending.data() + off, want)) {
                        pending.clear();
                        return;
                    }
                    written = want;
                }
                off += written;
            }
            pending.clear();
        }
    });

    std::thread inThread([&]() {
        int lastButton = 0;
        INPUT_RECORD rec{};
        DWORD n = 0;
        while (!stop.load()) {
            const DWORD w = WaitForSingleObject(hIn, 20);
            if (w != WAIT_OBJECT_0) continue;
            while (PeekConsoleInputW(hIn, &rec, 1, &n) && n > 0) {
                DWORD got = 0;
                if (!ReadConsoleInputW(hIn, &rec, 1, &got) || got == 0) break;
                std::string seq;
                if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) {
                    seq = VtKeyEvent(rec.Event.KeyEvent);
                } else if (rec.EventType == MOUSE_EVENT) {
                    seq = VtMouseEvent(rec.Event.MouseEvent, lastButton);
                }
                if (!seq.empty()) {
                    if (!WriteAll(inputWrite, seq.data(), seq.size())) break;
                }
            }
        }
    });

    COORD lastSize = size;
    bool exited = false;
    DWORD childExit = 0;
    while (!exited) {
        if (WaitForSingleObject(pi.hProcess, 16) == WAIT_OBJECT_0) {
            exited = true;
            break;
        }
        const COORD now = ConsoleWindowSize(hOut);
        if (now.X != lastSize.X || now.Y != lastSize.Y) {
            lastSize = now;
            api.resize(hPC, now);
        }
    }
    GetExitCodeProcess(pi.hProcess, &childExit);
    stop = true;
    api.close(hPC);      // ends the output stream so outThread can finish
    inThread.join();
    outThread.join();
    SetConsoleMode(hIn, inMode);
    SetConsoleMode(hOut, outMode);
    SetConsoleOutputCP(oldOutCp);
    SetConsoleCP(oldInCp);
    CloseHandle(inputWrite);
    CloseHandle(outputRead);
    CloseHandle(pi.hProcess);
    exitCode = static_cast<int>(childExit);
    return true;
}

}  // namespace
#endif  // _DEBUG

int main(int argc, char* argv[]) {
    tcmt::SetCurrentThreadName("main");
    // Watchdog child: no logger, no TUI, no shared memory — just wait for the
    // parent and report if it vanishes without a clean exit.
    if (argc >= 3 && std::string(argv[1]) == "--watchdog") {
        const DWORD ppid = static_cast<DWORD>(std::strtoul(argv[2], nullptr, 10));
        std::wstring logPath;
        if (argc >= 4) logPath = Utf8ToWideText(argv[3]);
        return RunExitWatchdog(ppid, logPath);
    }

#if defined(_DEBUG)
    {
        int conptyExit = 0;
        if (TrySelfHostConpty(argc, argv, conptyExit)) return conptyExit;
    }
#endif
    if (TryRelaunchInWindowsTerminal(argc, argv)) return 0;

    _set_se_translator(SEHTranslator);
    
    std::set_new_handler([]() {
        Logger::Fatal("Memory allocation failed - system out of memory");
        throw std::bad_alloc();
    });
    
    SetConsoleCP(65001);
    SetConsoleOutputCP(65001);
    
    // UCRT's UTF-8 locale is ".UTF-8"; the glibc-style name fails on MSVC and
    // silently leaves the "C" locale. Keep the CRT locale UTF-8 so narrow
    // string conversions do not fall back to the ANSI code page.
    if (!setlocale(LC_ALL, ".UTF-8"))
        setlocale(LC_ALL, "en_US.UTF-8");
    
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    const bool earlyMcp = argc > 1 && std::string(argv[1]) == "--mcp";
    const bool earlyJson = argc > 1 && std::string(argv[1]) == "--json";
    const std::string logName = earlyMcp ? "system_monitor-mcp.log"
                              : earlyJson ? "system_monitor-json.log"
                                          : "system_monitor.log";

    try {
        try {
            Logger::EnableConsoleOutput(true);
            // Absolute path next to the exe — the process may be auto-elevated
            // (ShellExecuteEx runas) which changes the working directory, so a
            // relative "system_monitor.log" would land in System32 or elsewhere.
            Logger::Initialize(WinUtils::GetExecutableDirectory() + "\\" + logName);
            Logger::SetLogLevel(LOG_INFO);      // default: INFO+ (matches main_mac/main_linux); --debug lowers it
            Logger::Info("Program started");
        }
        catch (const std::exception& e) {
            printf("Logging system initialization failed: %s\n", e.what());
            return 1;
        }

        // Apply logging.level from the config file (mirrors macOS/Linux).
        try {
            const std::string logLevel = GetServerCfg().GetString("logging.level", "info");
            if (logLevel == "trace") Logger::SetLogLevel(LOG_TRACE);
            else if (logLevel == "debug") Logger::SetLogLevel(LOG_DEBUG);
            else if (logLevel == "warning") Logger::SetLogLevel(LOG_WARNING);
            else if (logLevel == "error") Logger::SetLogLevel(LOG_ERROR);
            else Logger::SetLogLevel(LOG_INFO);
        } catch (...) {
        }

        // --debug / --verbose: lower the log threshold below the WARNING default
        // (scan any argv position; --json/--mcp keep their argv[1] matching below).
        for (int i = 1; i < argc; ++i) {
            if (std::string(argv[i]) == "--trace") Logger::SetLogLevel(LOG_TRACE);
            else if (std::string(argv[i]) == "--debug") Logger::SetLogLevel(LOG_DEBUG);
            else if (std::string(argv[i]) == "--verbose") Logger::SetLogLevel(LOG_INFO);
        }

        // ======================== --json Mode ========================
        bool jsonMode = (argc > 1 && std::string(argv[1]) == "--json");
        if (jsonMode) return RunJsonMode();

        // ======================== --mcp Mode ========================
        bool mcpMode = (argc > 1 && std::string(argv[1]) == "--mcp");
        if (mcpMode) return RunMcpMode();

        // Start the watchdog before the remaining initialization so a failed
        // startup (for example an unclean return from InitCom) is still
        // reported instead of disappearing silently.
        StartExitWatchdog(Utf8ToWideText(WinUtils::GetExecutableDirectory() +
                                         "\\system_monitor.log"));
        if (!InitCom()) return -1;

        std::unique_ptr<tcmt::ipc::IPCServer> ipcServer;
        if (!InitSharedMemoryAndIpc(ipcServer)) SafeExit(1);

        auto wmiManager = InitWmiManager();
        if (!wmiManager) SafeExit(1);

        InitTemperatureBridge();

        Logger::Info("Program startup complete");

        // The TUI owns the console from here. The Windows logger writes INFO
        // in light green and then resets the console attribute, which would
        // bleed into the full-screen TUI and leave it tinted green. macOS/Linux
        // already disable console output for their TUI; do the same here and
        // keep the in-app log page fed through g_tuiLogBuffer.
        Logger::EnableConsoleOutput(false);

        // Start TUI (Windows version)
        tcmt::TuiApp tuiApp;
        tuiApp.SetLogBuffer(&Logger::GetTuiBuffer());
        // A build started in this tree asks the running instance to leave
        // before the link step replaces the binary.
        if (ipcServer) ipcServer->SetQuitHandler([&tuiApp] {
            int expected = 0;
            g_exitCause.compare_exchange_strong(expected, 6);
            tuiApp.RequestQuit();
        });

        // Server push settings (TUI settings page, press S).
        {
            auto& cfg = GetServerCfg();
            g_push.enabled = cfg.GetBool("server.enabled", false);
            g_push.url = cfg.GetString("server.url", "http://127.0.0.1:8080");
            g_push.insecure = cfg.GetBool("server.insecure", false);
            g_push.intervalSec = (std::max)(1, (std::min)(cfg.GetInt("server.intervalSec", 2), 60));
            g_push.intervalMs = (int64_t)g_push.intervalSec * 1000;
            g_push.active = g_push.enabled;
            // Optional enrollment code: TCMT_ENROLL wins over the config
            // file. server.enroll is the namespace the rest of the push
            // settings use; push.enroll is accepted too.
            {
                const char* env = std::getenv("TCMT_ENROLL");
                std::string enroll = (env && env[0] != '\0') ? env : "";
                if (enroll.empty())
                    enroll = cfg.GetString("server.enroll",
                                           cfg.GetString("push.enroll", ""));
                g_push.enroll = enroll;
                g_push.probe.SetEnrollCode(enroll);
            }
            g_push.probe.SetUploadIntervalSec(g_push.intervalSec);
            // What this build can read. The server uses it to tell "this
            // machine has no battery" from "the battery reading went missing".
            g_push.probe.SetSections({"cpu", "memory", "gpu", "thermal",
                                      "storage", "network", "power"});
            g_push.probe.SetOnServerSettings([](const ServerProbe::ServerSettings& pushed) {
                g_pushed.SetCollect(pushed.collect);
                g_pushed.SetIntervalSec(pushed.intervalSec);
                std::string off;
                for (const auto& entry : pushed.collect) {
                    if (!entry.second) off += (off.empty() ? "" : ",") + entry.first;
                }
                Logger::Info("server config rev=" + pushed.rev
                             + " interval=" + std::to_string(pushed.intervalSec) + "s"
                             + " backfill=" + (pushed.backfill ? "on" : "off")
                             + (off.empty() ? " all sections" : " off:" + off));
            });
            if (g_push.enabled) {
                g_push.probe.SetInsecure(g_push.insecure);
                if (g_push.probe.Start(g_push.url)) {
                    g_push.status = "connecting...";
                } else {
                    g_push.status = "error: cannot start";
                    g_push.active = false;
                }
            }
        }
        // 采样间隔从配置读（跟 macOS 那边一样），夹到允许区间内。
        // 这是启动时的一次性读取，主循环每次迭代读的是上面那个原子量。
        {
            const int ms = GetServerCfg().GetInt("sampling.intervalMs",
                                                 g_sampleIntervalMs.load());
            g_sampleIntervalMs.store(
                (std::max)(tcmt::kSampleIntervalMinMs,
                           (std::min)(tcmt::kSampleIntervalMaxMs, ms)));
            // The initial sampling interval is applied to the coordinator in RunMonitoringLoop.
            Logger::Info("Sampling interval: " + std::to_string(g_sampleIntervalMs.load()) +
                         " ms");
        }

        tuiApp.SetServerSettings(
            {g_push.enabled, g_push.url, g_push.insecure, g_push.intervalSec,
             g_sampleIntervalMs.load(), g_push.status, g_push.enroll});
        tuiApp.SetServerSettingsHandler([](const tcmt::ServerSettings& s) {
            auto& cfg = GetServerCfg();
            cfg.SetBool("server.enabled", s.enabled);
            cfg.SetString("server.url", s.url);
            cfg.SetBool("server.insecure", s.insecure);
            cfg.SetInt("server.intervalSec", s.intervalSec);
            cfg.SetString("server.enroll", s.enroll);
            cfg.Save();
            std::lock_guard<std::mutex> lock(g_push.mutex);
            g_push.pending = s;
            g_push.pendingReady = true;
            Logger::Info("Server settings saved: enabled=" +
                         std::string(s.enabled ? "true" : "false") + " url=" + s.url);
        });
        // Sampling interval handler is registered in RunMonitoringLoop (coordinator is local there).
        // Language has its own handler: a language picked on the settings page used to live
        // only for the session; it is persisted as ui.language. Restore the saved value here
        // (TCMT_LANG still takes precedence).
        {
            auto& cfg = GetServerCfg();
            tuiApp.SetConfiguredLanguage(cfg.GetString("ui.language", ""));
        }
        tuiApp.SetLanguageHandler([](tcmt::Lang lang) {
            auto& cfg = GetServerCfg();
            cfg.SetString("ui.language", lang == tcmt::Lang::ZhHans ? "zh-Hans" : "en");
            cfg.Save();
            Logger::Info(std::string("UI language set to ")
                         + (lang == tcmt::Lang::ZhHans ? "zh-Hans" : "en"));
        });
        {
            auto& cfg = GetServerCfg();
            tcmt::UiOptions uiOptions;
            uiOptions.hover = cfg.GetBool("ui.hover", true);
            uiOptions.charts = cfg.GetBool("ui.charts", true);
            uiOptions.tempNaWarn = cfg.GetBool("ui.temp_na_warn", true);
            uiOptions.animations = cfg.GetBool("ui.animations", false);
            uiOptions.procDashGpu = cfg.GetBool("ui.proc_dash_gpu", true);
            uiOptions.procDashContext = cfg.GetBool("ui.proc_dash_context", true);
            uiOptions.procDashIo = cfg.GetBool("ui.proc_dash_io", true);
            uiOptions.procDashNet = cfg.GetBool("ui.proc_dash_net", true);
            uiOptions.procDetailIo = cfg.GetBool("ui.proc_detail_io", true);
            uiOptions.procDetailNet = cfg.GetBool("ui.proc_detail_net", true);
            tuiApp.SetUiOptions(uiOptions);
        }
        tuiApp.SetUiOptionsHandler([](const tcmt::UiOptions& o) {
            auto& cfg = GetServerCfg();
            cfg.SetBool("ui.hover", o.hover);
            cfg.SetBool("ui.charts", o.charts);
            cfg.SetBool("ui.temp_na_warn", o.tempNaWarn);
            cfg.SetBool("ui.animations", o.animations);
            cfg.SetBool("ui.proc_dash_gpu", o.procDashGpu);
            cfg.SetBool("ui.proc_dash_context", o.procDashContext);
            cfg.SetBool("ui.proc_dash_io", o.procDashIo);
            cfg.SetBool("ui.proc_dash_net", o.procDashNet);
            cfg.SetBool("ui.proc_detail_io", o.procDetailIo);
            cfg.SetBool("ui.proc_detail_net", o.procDetailNet);
            cfg.Save();
        });
        // Start only after every setter has run: the TUI thread reads these
        // fields, and starting it earlier raced the configuration below.
        tuiApp.Start();
        Logger::Info("TUI started");

        //Same as Mac log window: optional, requires TCMT_LOG_WINDOW=1 to open
        tcmt::LogWindow logWindow;
        if (std::getenv("TCMT_LOG_WINDOW") != nullptr) {
            if (logWindow.Create(&Logger::GetTuiBuffer())) {
                Logger::Info("Log window opened (in-process Win32)");
            } else {
                Logger::Warn("TCMT_LOG_WINDOW=1 but window creation failed — using in-TUI log page (L)");
            }
        } else {
            Logger::Info("Single-window log: in-TUI log page (press L)");
        }

        // Initial USB detection (startup scan)
        try {
            UsbInfo usb;
            usb.Detect();
            const auto& devs = usb.GetDevices();
            Logger::Info("USB: initial scan — " + std::to_string(devs.size()) + " device(s) found");
            for (size_t di = 0; di < std::min(devs.size(), size_t(5)); ++di)
                Logger::Debug("  " + devs[di].name + " VID:" + std::to_string(devs[di].vid)
                            + " PID:" + std::to_string(devs[di].pid));
        } catch (...) { Logger::Debug("USB: initial scan failed"); }

        // USB flash drive hotplug monitor (USBMonitor-cpp)
        USBMonitor usbFlashMonitor(
            [](UsbState state, std::string path) {
                switch (state) {
                    case UsbState::Inserted:
                        Logger::Info("USB flash drive inserted: " + path);
                        break;
                    case UsbState::Removed:
                        Logger::Info("USB flash drive removed: " + path);
                        break;
                    case UsbState::UpdateReady:
                        Logger::Info("USB update drive detected: " + path);
                        break;
                }
            }
        );
        usbFlashMonitor.startMonitoring();

        // History logger (SQLite)
        HistoryLogger historyLogger;
        InitHistoryLogger(historyLogger);

        RunMonitoringLoop(wmiManager, ipcServer, tuiApp, historyLogger);
        // Ctrl+C can be read as a key by the TUI instead of raising
        // CTRL_C_EVENT; record it as the exit cause so the shutdown line says
        // so rather than "normal exit". It is still a clean shutdown, so the
        // watchdog stays quiet and no dialog is shown.
        if (tuiApp.QuitWasInterrupt()) {
            int expected = 0;
            g_exitCause.compare_exchange_strong(expected, 1);
        }
        Logger::Info("Program received exit signal, starting cleanup");

        // Close the log window before tearing down the TUI/logger.
        logWindow.Shutdown();
        Logger::Info("Log window closed");

        // Stop TUI before cleanup
        try {
            tuiApp.Stop();
            Logger::Info("TUI stopped");
            std::fprintf(stderr, "\nTCMT-M exiting: %s\n", ExitCauseText(g_exitCause.load()));
            std::fflush(stderr);
        }
        catch (const std::exception& e) {
            Logger::Error("Error stopping TUI: " + std::string(e.what()));
        }
        
        // The probe is a file-scope static; let its thread leave the object
        // before static destruction, instead of detaching it into exit().
        g_push.probe.StopAndJoin();

        historyLogger.Shutdown();
        Logger::Info("HistoryLogger stopped");

        SafeExit(0);
    }
    catch (const std::exception& e) {
        Logger::Fatal("Program fatal error: " + std::string(e.what()));
        SafeExit(1);
    }
    catch (...) {
        Logger::Fatal("Program unknown fatal error");
        SafeExit(1);
    }
}

// Check for key press (non-blocking) - enhanced exception handling
bool CheckForKeyPress() {
    try {
        return _kbhit() != 0;
    }
    catch (const std::exception& e) {
        Logger::Warn("Exception while checking key press: " + std::string(e.what()));
        return false;
    }
    catch (...) {
        Logger::Warn("Unknown exception while checking key press");
        return false;
    }
}

char GetKeyPress() {
    try {
        if (_kbhit()) {
            char key = _getch();
            if (key >= 0 && key <= 127) {
                return key;
            } else {
                Logger::Warn("Detected abnormal key value: " + std::to_string(static_cast<int>(key)));
                return 0;
            }
        }
    }
    catch (const std::exception& e) {
        Logger::Warn("Exception while getting key press: " + std::string(e.what()));
    }
    catch (...) {
        Logger::Warn("Unknown exception while getting key press");
    }
    return 0;
}


