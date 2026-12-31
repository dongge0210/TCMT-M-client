// MSVC deprecation noise suppression (must come before any includes)
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "NotcursesCompat.h"
#include "TuiApp.h"
#include "core/DataStruct/DataStruct.h"
#include "core/I18n.h"
#include "core/temperature/TemperatureValidation.h"
#include "core/Utils/Logger.h"   // log page header shows the active level
#include "core/Utils/ThreadName.h"
#if defined(_MSC_VER) && !defined(TCMT_GIT_SHA) && __has_include("TCMTBuildInfo.generated.h")
#include "TCMTBuildInfo.generated.h"
#endif
#ifndef TCMT_GIT_SHA
#define TCMT_GIT_SHA "nogit"
#endif
#ifndef TCMT_VERSION_LABEL
#define TCMT_VERSION_LABEL TCMT_VERSION_STR
#endif
#include <csignal>
#include <ctime>
#include <cstring>
#include <cstdio>
#include <limits>
#include <cmath>
#ifndef _WIN32
#include <unistd.h>
#else
#include <io.h>
#include <process.h>
#endif
#ifdef __APPLE__
#include <sys/types.h>
#include <sys/sysctl.h>
#endif
#include <algorithm>
#include <map>
#include <iomanip>
#include <sstream>
#include <chrono>
#include <wchar.h>
#include <clocale>
#include <cstdlib>

// Extended colour names: the compat header stops at COLOR_BLUE. Palette slots
// 0-7 are normal colours and 8-15 their bright variants.
constexpr short COLOR_BLUE_DARK  = COLOR_BLUE;       // 4
constexpr short COLOR_BLUE_LIGHT = 12;               // 8 + COLOR_BLUE

// ── Portable wcwidth/wcswidth (for platforms/locales lacking a wide one) ──
#ifndef wcswidth
static int portable_wcwidth(wchar_t wc) {
    // Zero-width characters
    if (wc == 0x200B || wc == 0x200C || wc == 0x200D || wc == 0xFEFF) return 0;
    // CJK / wide characters
    if ((wc >= 0x1100 && wc <= 0x115F) ||  // Hangul Jamo
        (wc >= 0x2E80 && wc <= 0x9FFF) ||  // CJK Radicals .. CJK Unified
        (wc >= 0xA000 && wc <= 0xA4FF) ||  // Yi
        (wc >= 0xAC00 && wc <= 0xD7AF) ||  // Hangul Syllables
        (wc >= 0xF900 && wc <= 0xFAFF) ||  // CJK Compatibility
        (wc >= 0xFE10 && wc <= 0xFE19) ||  // Vertical forms
        (wc >= 0xFE30 && wc <= 0xFE6F) ||  // CJK Compatibility Forms
        (wc >= 0xFF01 && wc <= 0xFF60) ||  // Fullwidth Forms
        (wc >= 0xFFE0 && wc <= 0xFFE6) ||  // Fullwidth Signs
        (wc >= 0x20000 && wc <= 0x2FFFF))  // CJK Extension B+
        return 2;
    // Control characters
    if (wc < 0x20 || (wc >= 0x7F && wc < 0xA0)) return -1;
    return 1;
}

static int portable_wcswidth(const wchar_t* wcs, size_t n) {
    int w = 0;
    for (size_t i = 0; i < n && wcs[i]; i++) {
        int cw = portable_wcwidth(wcs[i]);
        if (cw < 0) return -1;
        w += cw;
    }
    return w;
}

#ifndef wcwidth
#define wcwidth portable_wcwidth
#endif
#ifndef wcswidth
#define wcswidth portable_wcswidth
#endif
#endif
// ─────────────────────────────────────────────────────────────────────

namespace tcmt {

// A snapshot this old means the monitor loop has stopped feeding the TUI;
// the dashboard then shows a "stale Ns" chip on the status row.
static constexpr int64_t kStaleAfterUs = 3000000;  // 3 s

// ── Severity color policy (#5) ─────────────────────────────────────────────
// One table of thresholds, one pair of helpers — no more scattered integer
// literals (temps 60/80 in three places, battery, health…). Curses pair
// roles are fixed in InitColors: 3 = warning (yellow), 4 = critical (red).
// Normal values render in the DEFAULT foreground: painting every normal row
// green made the whole dashboard a colored field, so no value was actually
// highlighted (the log page got the same fix earlier).
static int HighIsWorsePair(double value, double warnAt, double critAt) {
    return (value >= critAt) ? 4 : (value >= warnAt) ? 3 : -1;  // -1 = leave default fg
}
static int LowIsWorsePair(double value, double warnBelow, double critBelow) {
    return (value <= critBelow) ? 4 : (value <= warnBelow) ? 3 : -1;
}
// Thresholds by metric (values unchanged from the pre-#5 rules; only the
// "paint everything" policy changed).
static constexpr double kTempWarn = 60.0, kTempCrit = 80.0;      // sensor temps, °C
static constexpr double kProcCpuWarn = 20.0, kProcCpuCrit = 50.0; // per-process cpu %
static constexpr double kUsageWarn = 70.0, kUsageCrit = 90.0;    // cpu/ram/gpu usage % (bar rows)
static constexpr double kHealthWarn = 80.0, kHealthCrit = 60.0;  // battery health % (low is worse)
static constexpr double kBattWarn = 50.0, kBattCrit = 20.0;      // battery charge % (low is worse)
static constexpr double kDiskFullWarn = 85.0, kDiskFullCrit = 95.0;  // volume used %

// ── Layout: full vs compact ───────────────────────────────────────────────
// Below kCompactRows the two columns are too short for the full stack: on an
// 80x24 terminal the right column's Temps and Power panels used to fall off
// the bottom, and Top Processes got one row or none. At 100x30 the Temps title
// still landed on the last row with no cells under it. Compact mode keeps every
// panel but anchors the two that carry the thermal/power verdict and reserves
// kCompactProcRows rows for the process list (see Run()).
static constexpr int kCompactRows = 34;
static constexpr int kCompactProcRows = 3;    // process rows guaranteed at 80x24
static constexpr int kCompactTempRows = 3;    // temp grid rows; paging still rotates
static constexpr int kDiskPanelRows = 5;      // volume rows shown before scrolling
static constexpr int kCompactDiskRows = 3;    // ...on compact terminals
// title + column header + the guaranteed rows; the panel is anchored so that
// exactly these fit above the status band.
static constexpr int kCompactProcReserve = 1 + 1 + kCompactProcRows;

// Declared ahead of their first use: panel rows truncate by display columns,
// not bytes, and the definitions sit with the other string helpers below.
static int utf8_display_width(const std::string& s);
static std::string utf8_truncate(const std::string& s, int maxW);

// Highest sample in a history window, never zero: it is the chart's scale.
static uint64_t PeakOf(const uint64_t* hist, int pos, int len) {
    uint64_t peak = 1;
    for (int i = 0; i < len; ++i) {
        const int idx = (pos - 1 - i + TuiData::NET_HISTORY_MAX) % TuiData::NET_HISTORY_MAX;
        if (hist[idx] > peak) peak = hist[idx];
    }
    return peak;
}

// Every detail overlay draws the same box: W columns wide counting both
// corner cells, H rows tall, side borders at x0 and x0 + W - 1. The inline
// version this replaces printed W + 2 dashes between the corners, so the top
// and bottom rows ran two columns past the side borders and wrapped.
static void DrawOverlayFrame(int y0, int x0, int W, int H) {
    const int innerW = W > 2 ? W - 2 : 0;
    mvwaddch(stdscr, y0, x0, ACS_ULCORNER);
    mvwhline(stdscr, y0, x0 + 1, ACS_HLINE, innerW);
    mvwaddch(stdscr, y0, x0 + W - 1, ACS_URCORNER);
    for (int r = y0 + 1; r < y0 + H - 1; r++) {
        mvwaddch(stdscr, r, x0, ACS_VLINE);
        mvwaddch(stdscr, r, x0 + W - 1, ACS_VLINE);
    }
    mvwaddch(stdscr, y0 + H - 1, x0, ACS_LLCORNER);
    mvwhline(stdscr, y0 + H - 1, x0 + 1, ACS_HLINE, innerW);
    mvwaddch(stdscr, y0 + H - 1, x0 + W - 1, ACS_LRCORNER);
}

// ============================================================================
// TuiApp
// ============================================================================

// Platform capability probe — the ONLY #ifdef switch point in this file for
// "which UI pieces exist here". Everything below (key bindings, page state,
// hints, guidance text) reads caps_ at runtime, so the three platforms no
// longer drift apart in behavior by accident.
static PlatformCaps DetectPlatformCaps() {
    PlatformCaps c;
    // Every platform has the in-TUI log page (L), fed by Logger's in-process
    // log buffer. The native log windows on Windows/macOS remain optional.
    c.inlineLogPage = true;
#ifdef TCMT_WINDOWS
    c.nativeLogWindow = true;
#endif
    c.resizableTerminal = true;   // notcurses reports live resizes on every platform
#ifdef TCMT_MACOS
    c.nativeLogWindow = true;     // AppKit MacLogWindow
    c.wifiLocationServices = true; // macOS 15+ Location Services SSID flow
#endif
    return c;
}

TuiApp::TuiApp() : caps_(DetectPlatformCaps()) {
    logBuf_ = &defaultBuffer_;
}

TuiApp::~TuiApp() {
    Stop();
}

void TuiApp::Start() {
    if (running_.load()) return;
    running_ = true;
    thread_ = std::thread([this]() {
        // A terminal or rendering error must not take the whole process down
        // with std::terminate: log it, restore the terminal, end the TUI thread.
        try {
            Run();
        } catch (const std::exception& e) {
            running_ = false;
            SafeEndwin();
            Logger::Error(std::string("TUI: aborted after exception: ") + e.what());
        } catch (...) {
            running_ = false;
            SafeEndwin();
            Logger::Error("TUI: aborted after an unknown exception");
        }
    });
}

void TuiApp::Stop() {
    // Always join if a thread exists. The TUI thread sets running_ = false
    // itself when quitting via 'q', so an early return here would leave
    // thread_ joinable and std::terminate() in ~thread at scope exit.
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
    SafeEndwin();
    std::fflush(stdout);
}

bool TuiApp::IsRunning() const {
    return running_.load();
}

void TuiApp::UpdateData(const TuiData& data) {
    std::lock_guard<std::mutex> lock(dataMutex_);
    // Producers send a fresh snapshot with empty rings every tick; the TUI
    // owns these histories, so carry them across the assignment.
    const TuiData::UsageHistory cpuHist = data_.cpuUsageHistory;
    const TuiData::UsageHistory memHist = data_.memUsageHistory;
    const std::vector<TuiData::UsageHistory> gpuHist = data_.gpuUsageHistory;
    const std::vector<TuiData::DiskInfo> oldDisks = data_.disks;
    const std::vector<TuiData::UsageHistory> diskHist = data_.diskUsageHistory;
    data_ = data;
    data_.cpuUsageHistory = cpuHist;
    data_.memUsageHistory = memHist;
    data_.gpuUsageHistory = gpuHist;

    // One usage sample per snapshot, not per frame: the detail charts must
    // move at the sampling cadence even though the TUI repaints faster.
    auto tenths = [](double pct) -> uint64_t {
        if (!(pct > 0.0)) return 0;
        if (pct > 100.0) pct = 100.0;
        return static_cast<uint64_t>(pct * 10.0 + 0.5);
    };
    auto push = [](TuiData::UsageHistory& h, uint64_t v) {
        h.v[h.pos] = v;
        h.pos = (h.pos + 1) % TuiData::NET_HISTORY_MAX;
        if (h.len < TuiData::NET_HISTORY_MAX) ++h.len;
    };
    push(data_.cpuUsageHistory, tenths(data_.cpuUsage));
    const double memPct = (data_.totalMemory > 0)
        ? 100.0 * static_cast<double>(data_.usedMemory) / static_cast<double>(data_.totalMemory)
        : 0.0;
    push(data_.memUsageHistory, tenths(memPct));
    data_.gpuUsageHistory.resize(data_.gpus.size());
    for (size_t i = 0; i < data_.gpus.size(); ++i) {
        push(data_.gpuUsageHistory[i], tenths(data_.gpus[i].usage));
    }

    // Volumes come and go (a mount appears in one snapshot and not the next),
    // so carry each ring across by mount point instead of by index.
    auto diskKey = [](const TuiData::DiskInfo& d) {
        return !d.mountPoint.empty() ? d.mountPoint : d.label;
    };
    data_.diskUsageHistory.assign(data_.disks.size(), TuiData::UsageHistory{});
    for (size_t i = 0; i < data_.disks.size(); ++i) {
        for (size_t j = 0; j < oldDisks.size() && j < diskHist.size(); ++j) {
            if (diskKey(oldDisks[j]) == diskKey(data_.disks[i])) {
                data_.diskUsageHistory[i] = diskHist[j];
                break;
            }
        }
        const double pct = data_.disks[i].totalSize > 0
            ? 100.0 * static_cast<double>(data_.disks[i].usedSpace) /
                  static_cast<double>(data_.disks[i].totalSize)
            : 0.0;
        push(data_.diskUsageHistory[i], tenths(pct));
    }

    lastUpdateUs_.store(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void TuiApp::SetLogBuffer(LogBuffer* buf) {
    logBuf_ = buf ? buf : &defaultBuffer_;
}

unsigned long TuiApp::SeverityAttr(int pair) const {
    chtype attr = COLOR_PAIR(pair);
    if (!colorActive_) {
        if (pair == 3) attr |= A_BOLD;
        else if (pair == 4) attr |= A_BOLD | A_REVERSE;
        else if (pair == 6) attr |= A_DIM;
    }
    return attr;
}

void TuiApp::InitColors() {
    // NO_COLOR: never start colors. With color support uninitialized curses
    // treats every COLOR_PAIR() as inert, so the UI renders purely in the
    // terminal's default foreground — no palette probing, no color codes.
    colorActive_ = has_colors() && !noColor_;
    if (!colorActive_) return;
    start_color();
    use_default_colors();

    // Pair roles (semantic; severity helpers above map to 3/4):
    //   1 header cyan · 2 ok green (upload sparkline, update done) ·
    //   3 warning yellow · 4 critical red · 5 labels white · 6 bright blue (bars)
    // The 8-colour palette has no bright slot; fall back to plain blue.
    const short brightBlue = (COLORS >= 16) ? COLOR_BLUE_LIGHT : COLOR_BLUE_DARK;
    init_pair(1, COLOR_CYAN, -1);      // Header
    init_pair(2, COLOR_GREEN, -1);     // OK / normal-as-good (sparkline U:, update done)
    init_pair(3, COLOR_YELLOW, -1);    // Warning
    init_pair(4, COLOR_RED, -1);       // Critical
    init_pair(5, COLOR_WHITE, -1);     // Label / titles
    init_pair(6, brightBlue, -1);      // Usage bars, traffic download
}

std::string TuiApp::FormatSize(uint64_t bytes) {
    const double GB = 1024.0 * 1024.0 * 1024.0;
    const double MB = 1024.0 * 1024.0;
    const double KB = 1024.0;

    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1);
    if (bytes >= (uint64_t)(10 * GB)) ss << (bytes / GB) << " GB";
    else if (bytes >= (uint64_t)GB) ss << (bytes / GB) << " GB";
    else if (bytes >= (uint64_t)MB) ss << (bytes / MB) << " MB";
    else if (bytes >= (uint64_t)KB) ss << (bytes / KB) << " KB";
    else ss << bytes << " B";
    return ss.str();
}

std::string TuiApp::FormatSpeed(uint64_t bps) {
    const double GB = 1000.0 * 1000.0 * 1000.0;
    const double MB = 1000.0 * 1000.0;
    const double KB = 1000.0;

    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1);
    if (bps >= (uint64_t)GB) ss << (bps / GB) << " Gbps";
    else if (bps >= (uint64_t)MB) ss << (bps / MB) << " Mbps";
    else if (bps >= (uint64_t)KB) ss << (bps / KB) << " Kbps";
    else ss << bps << " bps";
    return ss.str();
}

// Throughput in bytes/second, decimal (1000) — the same base as FormatSpeed
// so "MB/s" on this screen never silently means MiB/s. Mixing the binary
// FormatSize (used for storage capacities above) into rate lines made one
// "MB" glyph carry two bases on the same screen.
std::string TuiApp::FormatRate(uint64_t bytesPerSec) {
    const double GB = 1000.0 * 1000.0 * 1000.0;
    const double MB = 1000.0 * 1000.0;
    const double KB = 1000.0;

    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1);
    if (bytesPerSec >= (uint64_t)GB) ss << (bytesPerSec / GB) << " GB/s";
    else if (bytesPerSec >= (uint64_t)MB) ss << (bytesPerSec / MB) << " MB/s";
    else if (bytesPerSec >= (uint64_t)KB) ss << (bytesPerSec / KB) << " KB/s";
    else ss << bytesPerSec << " B/s";
    return ss.str();
}

// Pointer position from the last motion report (screen cells, -1 = none yet).
// Only touched by the TUI thread, like the rest of the draw state. It drives
// the hover cue on every panel title, data row and the Connections row.
namespace {
int g_hoverX = -1;
int g_hoverY = -1;
bool g_hoverEnabled = true;
// Set when a mouse click/wheel changed something the dashboard draws (focus,
// selection, scroll). Motion reports only move g_hoverX/Y and are handled by
// comparing the hover cell with the last drawn one.
bool g_frameDirty = false;
bool HoverIn(int y, int x0, int w) {
    return g_hoverEnabled && g_hoverY == y && g_hoverX >= x0 && g_hoverX < x0 + w;
}
// Terminals do not report the pointer leaving the window, so the last motion
// position would keep a row bold indefinitely. Keyboard input and page
// switches drop it; the next motion report brings it back.
void ClearHover() {
    g_hoverX = -1;
    g_hoverY = -1;
}

// Page frame: the full content area to the right of the sidebar. Pages open
// at their final size with no scaling transition, so the sidebar, its border
// and the main frame stay completely static.
struct EntranceFrame {
    int W;
    int H;
    int x0;
    int y0;
    bool animating;
};
EntranceFrame NextEntranceFrame(int& frame, int rows, int cols, bool enabled = true,
                                int leftReserve = 0) {
    (void)frame;
    (void)enabled;
    const int areaW = cols - leftReserve;
    return {areaW, rows, leftReserve, 0, false};
}
// While an overlay page (detail, settings, help, connections) is being drawn,
// clip curses output to its frame rectangle. The overlay layouts target the
// frame size, but a few grids (disk capacity columns, SMART cells, network
// chart axes) assume a minimum width; without this clip their cells land
// outside the frame.
struct ScopedClip {
    ScopedClip(int y, int x, int h, int w) { tcmt_SetClipRect(y, x, h, w); }
    ~ScopedClip() { tcmt_ClearClipRect(); }
    ScopedClip(const ScopedClip&) = delete;
    ScopedClip& operator=(const ScopedClip&) = delete;
};

// Left navigation sidebar on the dashboard. It only appears when the terminal
// has enough room to keep both dashboard columns usable next to it.
constexpr int kSidebarMinCols = 100;
constexpr int kSidebarWidth = 14;
constexpr int kSidebarX = 1;
constexpr int kSidebarTop = 1;
constexpr int kSidebarItemCount = 11;
constexpr int kSidebarReserve = kSidebarWidth + 1;   // sidebar + separator column
const char* const kSidebarKeys[kSidebarItemCount] = {
    "nav.dashboard", "nav.cpu", "nav.gpu", "nav.memory", "nav.disk",
    "nav.network", "nav.process", "nav.power", "nav.logs", "nav.settings",
    "nav.help",
};

bool SidebarVisible(int cols) {
    return cols >= kSidebarMinCols;
}

int SidebarReserveFor(int cols) {
    return SidebarVisible(cols) ? kSidebarReserve : 0;
}

int SidebarItemsVisible(int rows) {
    return (std::max)(0, (std::min)(kSidebarItemCount, rows - 2));
}

// Page transitions are immediate. The frame, sidebar and body all repaint in
// one notcurses diff; progressive masking looked like a flash on terminals
// that repaint slowly, so nothing is masked here anymore.
void ApplyPageRevealMask(int& frame, int rows, int cols, bool enabled) {
    (void)frame;
    (void)rows;
    (void)cols;
    (void)enabled;
}

long long SteadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

// Draw one "label + usage bar + right-aligned value" row. The fill is
// colored — blue while the value is normal, warning/critical when it
// crosses the usage thresholds (#5 table) — and the empty track renders
// dim in the terminal's default foreground, so the bar reads as a
// skeleton rather than a second colored field. All value lines on the
// panel share the same right edge (value column), which is what makes
// the dashboard scannable.
void TuiApp::DrawUsageBarRow(WINDOW* win, int y, int x0, int maxW,
                             const char* label, double pct,
                             const std::string& value) {
    const int valueX = x0 + maxW - 2;                       // shared right edge
    // Widths are display columns: labels are translated and a CJK label is
    // two columns per glyph but three bytes.
    const int vw = std::min(utf8_display_width(value),
                            (std::max)(4, maxW - 8));       // truncation guard
    const int valueStart = valueX - vw + 1;
    const int barEnd = valueStart - 2;                      // 1-col gap before value
    int barStart = x0 + 2 + utf8_display_width(label) + 1;
    if (barEnd - barStart + 1 < 4) barStart = barEnd - 3;   // keep a minimal bar
    if (barStart < x0 + 2) barStart = x0 + 2;

    const bool hovered = HoverIn(y, x0, maxW);
    if (hovered) wattron(win, A_BOLD);
    mvwprintw(win, y, x0 + 2, "%s", label);

    double p = pct;
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    const int barW = barEnd - barStart + 1;
    const int nFill = static_cast<int>(p * barW / 100.0);

    // B · neutral usage bar: solid ▰ fill in the DEFAULT foreground (theme-
    // aware, no dedicated bar color) over a dim ▱ track; crossing the usage
    // thresholds moves the fill to the warning/critical pair. The green
    // accent is reserved for focus/ok segments, per the B direction.
    const int sev = HighIsWorsePair(pct, kUsageWarn, kUsageCrit);
    int x = barStart;
    const chtype sevAttr = sev >= 0 ? SeverityAttr(sev) : 0;
    if (sev >= 0) wattron(win, sevAttr);
    for (int i = 0; i < nFill && x <= barEnd; ++i) mvwaddstr(win, y, x++, barFill_.c_str());
    if (sev >= 0) wattroff(win, sevAttr);
    if (x <= barEnd) {
        wattron(win, A_DIM);
        while (x <= barEnd) mvwaddstr(win, y, x++, barTrack_.c_str());
        wattroff(win, A_DIM);
    }
    if (sev >= 0) wattron(win, sevAttr);
    mvwprintw(win, y, valueStart, "%s", utf8_truncate(value, vw).c_str());
    if (sev >= 0) wattroff(win, sevAttr);
    if (hovered) wattroff(win, A_BOLD);
}

// Panel title strip — B (powerline) segmented form: a reverse "chip" with
// the title, followed by a dim textured remainder to the panel edge. The
// seam between chip and remainder is the segment edge — no border needed.
// Reverse adapts to any terminal theme and survives NO_COLOR; the focused
// chip switches to green bold text (pair 2), falling back to bold under
// NO_COLOR where the pair is inert. Zero row-budget cost, as before.
void TuiApp::DrawPanelTitle(WINDOW* win, int y, int x0, int maxW,
                            const char* title, bool focused) {
    if (maxW < 5) return;
    // Measure and truncate in columns: a translated title is CJK and three
    // bytes wide per glyph, so a byte count both cuts it and shifts the shade
    // that follows. "%-*s" pads by bytes too, hence the chip is built here.
    const std::string titleStr = utf8_truncate(title, maxW - 2);
    const int tw = utf8_display_width(titleStr);
    const std::string chip = " " + titleStr + " ";

    // Chip: ' title ' — reversed by default. Focused turns the WHOLE strip
    // into a solid green reverse bar: coloring only the chip was too quiet
    // to spot with a dozen panels on screen (the green text sat on the
    // default background, while the unfocused chip was already reversed).
    if (focused) {
        wattron(win, COLOR_PAIR(2) | A_REVERSE | A_BOLD);
        mvwaddstr(win, y, x0, chip.c_str());
        for (int x = x0 + tw + 2; x < x0 + maxW; ++x) {
            mvwaddstr(win, y, x, segShade_.c_str());
        }
        wattroff(win, COLOR_PAIR(2) | A_REVERSE | A_BOLD);
        return;
    }
    {
        // Hovered title: same reverse chip, bold. No color, so it stays
        // legible under NO_COLOR and does not compete with the green focus bar.
        // The cue lights up while the pointer is anywhere inside the panel.
        bool panelHovered = HoverIn(y, x0, maxW);
        if (!panelHovered && g_hoverEnabled) {
            for (const auto& p : panelHits_) {
                if (p.y == y && p.x == x0 &&
                    g_hoverY >= p.y && g_hoverY < p.y + p.h &&
                    g_hoverX >= p.x && g_hoverX < p.x + p.w) {
                    panelHovered = true;
                    break;
                }
            }
        }
        const chtype hov = panelHovered ? A_BOLD : 0;
        wattron(win, A_REVERSE | hov);
        mvwaddstr(win, y, x0, chip.c_str());
        wattroff(win, A_REVERSE | hov);
    }

    // Remainder: dim shade texture up to the panel edge.
    const int rest = maxW - (tw + 2);
    if (rest > 0) {
        wattron(win, A_DIM);
        for (int x = x0 + tw + 2; x < x0 + maxW; ++x) {
            mvwaddstr(win, y, x, segShade_.c_str());
        }
        wattroff(win, A_DIM);
    }
}

// "label left, value right-aligned at the panel edge" — the plain-data
// variant of DrawUsageBarRow. Optional pair colors the value (severity).
void TuiApp::DrawLabeledValue(WINDOW* win, int y, int x0, int maxW,
                              const char* label, const std::string& value, int pair) {
    const int valueX = x0 + maxW - 2;
    // Budget and measure in columns: vw sets where the label stops, and a CJK
    // value occupies two columns per three bytes.
    const std::string valueStr = utf8_truncate(value, (std::max)(4, maxW - 6));
    const int vw = utf8_display_width(valueStr);
    const int valueStart = valueX - vw + 1;
    const int labelMax = valueStart - (x0 + 2) - 1;   // 1-col gap before value
    const chtype attr = pair >= 0 ? SeverityAttr(pair) : 0;
    const bool hovered = HoverIn(y, x0, maxW);
    if (labelMax < 3) {   // too tight for a label: value alone, right-aligned
        if (hovered) wattron(win, A_BOLD);
        if (pair >= 0) wattron(win, attr);
        mvwprintw(win, y, valueStart, "%s", valueStr.c_str());
        if (pair >= 0) wattroff(win, attr);
        if (hovered) wattroff(win, A_BOLD);
        return;
    }
    if (hovered) wattron(win, A_BOLD);
    mvwprintw(win, y, x0 + 2, "%s", utf8_truncate(label, labelMax).c_str());
    if (pair >= 0) wattron(win, attr);
    mvwprintw(win, y, valueStart, "%s", valueStr.c_str());
    if (pair >= 0) wattroff(win, attr);
    if (hovered) wattroff(win, A_BOLD);
}

// ── UTF-8 display width helpers (CJK-aware) ──────────────────────────
// Decode one code point from UTF-8 without going through the C locale:
// mbstowcs decodes with whatever locale the CRT happens to have, and on a
// GBK-locale Windows box it rejects UTF-8 outright and the width silently
// falls back to the byte count — which is what pushed CJK rows two columns
// out of line.
static uint32_t Utf8Next(const std::string& s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) return c;
    int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
    uint32_t cp = c & (extra == 3 ? 0x07u : extra == 2 ? 0x0Fu : extra == 1 ? 0x1Fu : 0x3Fu);
    while (extra-- > 0 && i < s.size())
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    return cp;
}

static int Utf8CodepointWidth(uint32_t cp) {
    const int w = portable_wcwidth(static_cast<wchar_t>(cp));
    return w < 0 ? 1 : w;
}

// Returns column display width of a UTF-8 string (2 for CJK chars).
static int utf8_display_width(const std::string& s) {
    int w = 0;
    size_t i = 0;
    while (i < s.size()) w += Utf8CodepointWidth(Utf8Next(s, i));
    return w;
}

// Truncate a UTF-8 string so its display width ≤ maxW, appending "~" if cut.
// Slices on code point boundaries only.
static std::string utf8_truncate(const std::string& s, int maxW) {
    if (maxW < 1) return std::string();
    if (utf8_display_width(s) <= maxW) return s;

    const int targetW = maxW - 1;  // leave room for "~"
    int curW = 0;
    size_t i = 0, cut = 0;
    while (i < s.size()) {
        const size_t start = i;
        const int cw = Utf8CodepointWidth(Utf8Next(s, i));
        if (curW + cw > targetW) break;
        curW += cw;
        cut = i;
    }
    return s.substr(0, cut) + "~";
}

// ─────────────────────────────────────────────────────────────────────

// Same result as a byte prefix for ASCII, which is every numeric row — but a
// name, a disk label or an adapter can be CJK, and cutting one mid-sequence is
// what renders wide text as garbage. The budget is display columns, and a cut
// is marked with "~" like every other truncation in this file.
std::string TuiApp::TrimRight(const std::string& s, int maxLen) {
    // int, not size_t: callers derive the budget from panel geometry, and a
    // negative width used to wrap to a huge size_t — which made the comparison
    // below fail and truncated the string away entirely.
    if (maxLen <= 0) return std::string();
    if (utf8_display_width(s) <= maxLen) return s;
    return utf8_truncate(s, maxLen);
}

int TuiApp::DrawHeader(WINDOW* win, const TuiData& data, int row) {
    // Title and live sampling cadence, drawn on the bottom status band so the
    // top row stays an unbroken border line. Key hints and transient notices
    // are laid out beside it in Run(). Returns the last column used.
    int rows, cols;
    getmaxyx(win, rows, cols);
    (void)rows;
    wattron(win, COLOR_PAIR(5) | A_BOLD);
    const std::string title = " TCMT Monitor  " + data.timestamp;
    mvwprintw(win, row, 1, "%s", title.c_str());
    wattroff(win, COLOR_PAIR(5) | A_BOLD);
    int end = 1 + utf8_display_width(title);

    // Sampling cadence is rendered only when the platform reports one and
    // there is still room for it on the band.
    if (data.sampleIntervalMs <= 0) return end;
    char sample[64];
    const int n = std::snprintf(sample, sizeof(sample), "%s: %dms",
                                Tr("hint.sample"), data.sampleIntervalMs);
    if (n <= 0 || n >= static_cast<int>(sizeof(sample))) return end;
    const int w = utf8_display_width(sample);
    if (end + 2 + w > cols - 2) return end;
    wattron(win, COLOR_PAIR(5));
    mvwprintw(win, row, end + 2, "%s", sample);
    wattroff(win, COLOR_PAIR(5));
    return end + 2 + w;
}

// Whole-machine verdict shown on the status row. It answers "is anything
// wrong with this machine?" in one phrase, computed from the snapshot the
// dashboard is already displaying — no extra sampling, no new thresholds:
// firmware thermal state, sensor temperatures, battery health/charge and
// volume fill, all judged against the severity table above. A machine where
// none of those reads exist says not enough data available instead of claiming "all good".
struct TuiVerdict {
    std::string text;
    int pair = 5;   // 5 = unknown (dim), 2 = ok, 3 = warn, 4 = crit
};

// The scalar CPU/GPU temperature fields default to 0.0 when no sensor
// answered. 0 C is physically implausible for a running die, so treat it as
// "no reading" rather than a healthy value. Disk readings have their own
// missing sentinels: 0 on Linux/macOS and -1 on Windows.
static bool HasScalarTemperature(double celsius) {
    return tcmt::IsPlausibleTemperature(celsius) && celsius != 0.0;
}

static bool HasDiskTemperature(double celsius) {
    return tcmt::IsPlausibleDiskTemperature(celsius);
}

static TuiVerdict ComputeVerdict(const TuiData& data, bool tempNaWarn) {
    int worst = 0;         // 0 = ok, 1 = warning, 2 = critical
    int issues = 0;
    const char* worstId = "verdict.ok";
    bool haveReading = false;
    std::vector<std::pair<std::string, int>> issueKinds;

    // HighIsWorsePair/LowIsWorsePair return a curses pair (4/3/-1); these
    // fold it to the local severity scale (2/1/0) noteSev() records.
    auto hi = [](double v, double warnAt, double critAt) {
        const int p = HighIsWorsePair(v, warnAt, critAt);
        return p < 0 ? 0 : (p >= 4 ? 2 : 1);
    };
    auto lo = [](double v, double warnBelow, double critBelow) {
        const int p = LowIsWorsePair(v, warnBelow, critBelow);
        return p < 0 ? 0 : (p >= 4 ? 2 : 1);
    };
    auto noteSev = [&](int sev, const char* id) {
        haveReading = true;
        if (sev <= 0) return;
        ++issues;
        bool found = false;
        for (auto& kind : issueKinds) {
            if (kind.first == id) {
                ++kind.second;
                found = true;
                break;
            }
        }
        if (!found) issueKinds.push_back({id, 1});
        if (sev > worst) {
            worst = sev;
            worstId = id;
        }
    };

    // Firmware thermal state is the platform's own verdict; per-sensor
    // temperatures are the fallback (and the only source on non-Apple hosts).
    if (data.thermalState > 0)
        noteSev(data.thermalState >= 2 ? 2 : 1, "verdict.issue_thermal");
    if (HasScalarTemperature(data.cpuTemp))
        noteSev(hi(data.cpuTemp, kTempWarn, kTempCrit), "verdict.issue_temp");
    if (HasScalarTemperature(data.gpuTemp))
        noteSev(hi(data.gpuTemp, kTempWarn, kTempCrit), "verdict.issue_temp");
    for (const auto& reading : data.temperatures) {
        // A sensor that stops answering keeps its slot as N/A; count it as a
        // warning instead of letting it drop out of the verdict unnoticed.
        if (!std::isfinite(reading.second)) {
            if (tempNaWarn) noteSev(1, "verdict.issue_temp");
            continue;
        }
        if (!HasScalarTemperature(reading.second)) continue;
        noteSev(hi(reading.second, kTempWarn, kTempCrit), "verdict.issue_temp");
    }

    // Battery: health is always meaningful; charge only while running on it
    // (a machine charging at 30% is not in trouble).
    const bool hasBattery = (data.batteryPercent >= 0 ||
                             data.batteryCycleCount > 0 ||
                             data.batteryHealthPercent > 0);
    if (hasBattery) {
        if (data.batteryHealthPercent > 0)
            noteSev(lo(data.batteryHealthPercent, kHealthWarn, kHealthCrit),
                    "verdict.issue_battery");
        if (!data.batteryIsCharging && !data.acOnline &&
            data.batteryPercent >= 0)
            noteSev(lo(data.batteryPercent, kBattWarn, kBattCrit),
                    "verdict.issue_charge");
    }

    // Volume fill: a full disk is the one storage fault that is still
    // actionable from here.
    for (const auto& d : data.disks) {
        if (d.totalSize == 0) continue;
        const double pct = 100.0 * static_cast<double>(d.usedSpace) /
                           static_cast<double>(d.totalSize);
        noteSev(hi(pct, kDiskFullWarn, kDiskFullCrit), "verdict.issue_disk");
    }

    if (!haveReading) return {Tr("verdict.unknown"), 5};
    if (issues == 0) return {Tr("verdict.ok"), 2};
    if (issues == 1) return {Tr(worstId), worst >= 2 ? 4 : 3};

    char buf[512];
    std::string detail;
    for (size_t i = 0; i < issueKinds.size(); ++i) {
        if (i > 0) detail += ", ";
        detail += Tr(issueKinds[i].first.c_str());
        if (issueKinds[i].second > 1) {
            char suffix[24];
            snprintf(suffix, sizeof(suffix), " x%d", issueKinds[i].second);
            detail += suffix;
        }
    }
    snprintf(buf, sizeof(buf), Tr("verdict.count_detail"), issues, detail.c_str());
    return {buf, worst >= 2 ? 4 : 3};
}

// Draws the verdict at (y, x) and returns the display columns it occupies, so
// the caller can place the rest of the line after it.
int TuiApp::DrawVerdict(WINDOW* win, const TuiData& data, int y, int x) {
    const TuiVerdict v = ComputeVerdict(data, uiOptions_.tempNaWarn);
    if (v.text.empty()) return 0;
    int rows, cols;
    getmaxyx(win, rows, cols);
    (void)rows;
    const std::string text = utf8_truncate(v.text, (std::max)(0, cols - x - 2));
    if (text.empty()) return 0;
    wattron(win, COLOR_PAIR(v.pair) | A_BOLD);
    mvwprintw(win, y, x, "%s", text.c_str());
    wattroff(win, COLOR_PAIR(v.pair) | A_BOLD);
    return utf8_display_width(text);
}

int TuiApp::DrawCpuPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    int lines = 0;

    DrawPanelTitle(win, y + lines, x0, maxW, "CPU", IsPanelFocused(PanelId::Cpu));
    lines++;

    auto name = TrimRight(data.cpuName, maxW - 4);
    {
        const bool nameHov = HoverIn(y + lines, x0, maxW);
        if (nameHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 2, name.c_str());
        if (nameHov) wattroff(win, A_BOLD);
    }
    lines++;

    {
        char val[32];
        snprintf(val, sizeof(val), "%.1f%%", data.cpuUsage);
        DrawUsageBarRow(win, y + lines, x0, maxW, Tr("common.use"), data.cpuUsage, val);
    }
    lines++;

    if (data.performanceCores > 0 || data.efficiencyCores > 0) {
        std::ostringstream ss;
        ss << "P:" << data.performanceCores;
        if (data.pCoreFreq > 0) {
            ss << "(" << static_cast<int>(data.pCoreFreq);
            if (data.pCoreMaxFreq > 0 && static_cast<int>(data.pCoreMaxFreq) != static_cast<int>(data.pCoreFreq))
                ss << "/" << static_cast<int>(data.pCoreMaxFreq);
            ss << "M)";
        }
        ss << "  E:" << data.efficiencyCores;
        if (data.eCoreFreq > 0) {
            ss << "(" << static_cast<int>(data.eCoreFreq);
            if (data.eCoreMaxFreq > 0 && static_cast<int>(data.eCoreMaxFreq) != static_cast<int>(data.eCoreFreq))
                ss << "/" << static_cast<int>(data.eCoreMaxFreq);
            ss << "M)";
        }
        // Composite P:/E: line stays left-aligned — it carries two values.
        const bool peHov = HoverIn(y + lines, x0, maxW);
        if (peHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 2, ss.str().c_str());
        if (peHov) wattroff(win, A_BOLD);
    } else if (data.physicalCores > 0) {
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("cpu.cores"),
                         std::to_string(data.physicalCores));
    }
    lines++;

    return lines;
}

int TuiApp::DrawMemoryPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    int lines = 0;

    DrawPanelTitle(win, y + lines, x0, maxW, Tr("panel.ram"), IsPanelFocused(PanelId::Memory));
    lines++;

    double upct = (data.totalMemory > 0) ? 100.0 * data.usedMemory / data.totalMemory : 0;
    {
        auto usedStr = FormatSize(data.usedMemory);
        auto totalStr = FormatSize(data.totalMemory);
        DrawUsageBarRow(win, y + lines, x0, maxW, Tr("mem.used"), upct,
                        usedStr + " / " + totalStr);
    }
    lines++;

    DrawLabeledValue(win, y + lines, x0, maxW, Tr("mem.avail"), FormatSize(data.availableMemory));
    lines++;

    if (data.compressedMemory > 0) {
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("mem.compressed"),
                         FormatSize(data.compressedMemory));
        lines++;
    }
    if (data.swapTotal > 0) {
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("mem.swap"),
                         FormatSize(data.swapUsed) + " / " + FormatSize(data.swapTotal));
        lines++;
    }
    // Kernel-reported pressure (macOS today). It is not the used percentage:
    // the kernel starts compressing and swapping long before RAM is full.
    if (data.memoryPressure >= 0) {
        static const char* const kPressureKey[] = {
            "mem.pressure.normal", "mem.pressure.warning", "mem.pressure.critical"};
        const int level = data.memoryPressure > 2 ? 2 : data.memoryPressure;
        const int pair = level == 2 ? 2 : (level == 1 ? 1 : -1);
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("mem.pressure"),
                         Tr(kPressureKey[level]), pair);
        lines++;
    }
    if (data.ramSpeed > 0) {
        std::string ramStr = std::string(data.ramType) + "-" + std::to_string(data.ramSpeed);
        if (data.ramSlotsTotal > 0) {
            ramStr += "   " + std::to_string(data.ramSlotsUsed) + "/" +
                      std::to_string(data.ramSlotsTotal) + " slots";
        }
        const bool ramHov = HoverIn(y + lines, x0, maxW);
        if (ramHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 4, ramStr.c_str());
        if (ramHov) wattroff(win, A_BOLD);
        lines++;
    } else if (data.ramSlotsTotal > 0) {
        // Frequency unknown but the slot count is still worth a line.
        std::string slots = std::to_string(data.ramSlotsUsed) + "/" +
                            std::to_string(data.ramSlotsTotal) + " slots";
        const bool ramHov = HoverIn(y + lines, x0, maxW);
        if (ramHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 4, slots.c_str());
        if (ramHov) wattroff(win, A_BOLD);
        lines++;
    }

    return lines;
}

const TuiData::GpuEntry* TuiApp::CurrentGpu(const TuiData& data) const {
    if (data.gpus.empty()) return nullptr;
    return &data.gpus[GpuIndexFor(data)];
}

int TuiApp::GpuIndexFor(const TuiData& data) const {
    if (data.gpus.empty()) return 0;
    int idx = gpuIndex_;
    if (idx < 0) idx = 0;
    if (idx >= static_cast<int>(data.gpus.size())) idx = static_cast<int>(data.gpus.size()) - 1;
    return idx;
}

int TuiApp::DrawGpuPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    int lines = 0;

    const TuiData::GpuEntry* g = CurrentGpu(data);
    const bool multi = data.gpus.size() > 1;
    char title[32];
    if (multi) {
        snprintf(title, sizeof(title), "GPU %d/%d",
                 GpuIndexFor(data) + 1, static_cast<int>(data.gpus.size()));
    } else {
        snprintf(title, sizeof(title), "GPU");
    }
    DrawPanelTitle(win, y + lines, x0, maxW, title, IsPanelFocused(PanelId::Gpu));
    lines++;

#ifdef TCMT_MACOS
    // A single Apple GPU needs no name line: the title already says GPU.
    const bool showName = multi;
#else
    const bool showName = true;
#endif
    const std::string name = g ? g->name : data.gpuName;
    if (showName && !name.empty()) {
        auto n = TrimRight(name, maxW - 4);
        const bool nameHov = HoverIn(y + lines, x0, maxW);
        if (nameHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 2, n.c_str());
        if (nameHov) wattroff(win, A_BOLD);
        lines++;
    }

    const double usage = g ? g->usage : data.gpuUsage;
    {
        char val[32];
        snprintf(val, sizeof(val), "%.1f%%", usage);
        DrawUsageBarRow(win, y + lines, x0, maxW, Tr("common.use"), usage, val);
    }
    lines++;

    // VRAM only for dedicated memory: under unified memory the figure is a
    // slice of system RAM, so the row is omitted (see the detail overlay).
    const bool unified = g ? g->unified : data.gpuUnified;
    const uint64_t mem = g ? g->memory : data.gpuMemory;
    const double memPct = g ? g->memoryPercent : data.gpuMemoryPercent;
    if (!unified && mem > 0 && memPct > 1) {
        uint64_t used = (uint64_t)(mem * memPct / 100.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "VRAM:",
                         FormatSize(used) + " / " + FormatSize(mem));
        lines++;
    }

    if (data.gpuFreq > 0) {
        std::string freqStr;
        if (data.gpuMaxFreq > 0 && static_cast<int>(data.gpuMaxFreq) != static_cast<int>(data.gpuFreq)) {
            char buf[48];
            snprintf(buf, sizeof(buf), "%d/%d MHz", static_cast<int>(data.gpuFreq), static_cast<int>(data.gpuMaxFreq));
            freqStr = buf;
        } else {
            freqStr = std::to_string(static_cast<int>(data.gpuFreq)) + " MHz";
        }
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("gpu.freq"), freqStr);
        lines++;
    }
    for (const auto& gf : data.gpuFans) {
        char val[32];
        if (gf.isRpm)
            snprintf(val, sizeof(val), "%d RPM", gf.speedRpm);
        else
            snprintf(val, sizeof(val), "%d%%", gf.speedRpm);
        char label[32];
        snprintf(label, sizeof(label), "Fan#%u:", gf.index);
        DrawLabeledValue(win, y + lines, x0, maxW, label, val);
        lines++;
    }
    return lines;
}

int TuiApp::DrawAnePanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    DrawPanelTitle(win, y, x0, maxW, Tr("panel.ane"), false);
    char val[32];
    snprintf(val, sizeof(val), "%.1f%%", data.aneUsage);
    DrawUsageBarRow(win, y + 1, x0, maxW, Tr("common.use"), data.aneUsage, val);
    return 2;
}

int TuiApp::DrawDiskPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;

    const int n = static_cast<int>(data.disks.size());
    const int maxVisible = (LINES < kCompactRows) ? kCompactDiskRows : kDiskPanelRows;
    const int visible = (std::min)(n, maxVisible);
    diskVisibleRows_ = visible;
    diskScrollMax_ = (std::max)(0, n - visible);
    if (diskScroll_ > diskScrollMax_) diskScroll_ = diskScrollMax_;
    if (diskScroll_ < 0) diskScroll_ = 0;

    std::string title = Tr("panel.disks");
    if (n > visible) {
        title += " (" + std::to_string(diskScroll_ + 1) + "-" +
                 std::to_string(diskScroll_ + visible) + "/" + std::to_string(n) + ")";
    }
    DrawPanelTitle(win, y, x0, maxW, title.c_str(), IsPanelFocused(PanelId::Disk));
    int lines = 1;

    const int last = (std::min)(n, diskScroll_ + visible);
    for (int i = diskScroll_; i < last; ++i) {
        const auto& d = data.disks[static_cast<size_t>(i)];
        // Compact single-line format: [C:] Label  92% 210G/228G
        char headBuf[128] = {};
        if (d.letter >= 'A' && d.letter <= 'Z')
            snprintf(headBuf, sizeof(headBuf), "[%c:] ", d.letter);
        auto label = d.label.empty() ? "?" : d.label;
        if (utf8_display_width(label) > 10) label = utf8_truncate(label, 10);
        const double upct = (d.totalSize > 0) ? 100.0 * d.usedSpace / d.totalSize : 0;
        const std::string usedStr = FormatSize(d.usedSpace);
        const std::string totalStr = FormatSize(d.totalSize);
        const int budget = maxW - 4;
        // The percentage gets the space first; only the label is clipped.
        std::string head = std::string(headBuf) + label;
        head = utf8_truncate(head, (std::max)(0, budget - 6));
        const int headW = utf8_display_width(head);
        const bool diskHov = HoverIn(y + lines, x0, maxW);
        if (diskHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%s", head.c_str());

        char pctBuf[16];
        snprintf(pctBuf, sizeof(pctBuf), "  %d%%", static_cast<int>(upct));
        const int sev = HighIsWorsePair(upct, kDiskFullWarn, kDiskFullCrit);
        if (sev >= 0) wattron(win, SeverityAttr(sev));
        mvwprintw(win, y + lines, x0 + 2 + headW, "%s", pctBuf);
        if (sev >= 0) wattroff(win, SeverityAttr(sev));

        const std::string tail = " " + usedStr + "/" + totalStr;
        const int tailRoom = budget - headW - static_cast<int>(std::strlen(pctBuf));
        if (tailRoom > 0) {
            mvwprintw(win, y + lines, x0 + 2 + headW + static_cast<int>(std::strlen(pctBuf)),
                      "%s", utf8_truncate(tail, tailRoom).c_str());
        }
        if (diskHov) wattroff(win, A_BOLD);
        lines++;
    }
    return lines;
}

int TuiApp::DrawNetworkPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    DrawPanelTitle(win, y, x0, maxW, Tr("panel.network"), IsPanelFocused(PanelId::Network));
    int lines = 1;

    auto printRow = [&](int col, const std::string& text) {
        const bool hov = HoverIn(y + lines, x0, maxW);
        if (hov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + col, "%.*s", (std::max)(0, maxW - col), text.c_str());
        if (hov) wattroff(win, A_BOLD);
        lines++;
    };

    for (const auto& n : data.adapters) {
        if (n.ip.empty()) continue;
        auto name = TrimRight(n.name, maxW - 4);
        printRow(2, name);
        printRow(4, n.ip);
        if (!n.type.empty()) {
            printRow(4, TrimRight(n.type, maxW - 6));
        }
        if (!n.mac.empty() && n.mac != "00:00:00:00:00:00") {
            // 加了 hw 前缀：下面可能还有一行当前地址，两条裸 MAC 分不清谁是谁
            printRow(4, "hw  " + TrimRight(n.mac, maxW - 10));
        }
        // 只在与硬件地址不同时才单列 —— macOS 的私有 Wi-Fi 地址按 SSID 轮换；
        // Windows / Linux 上两者相同，再列一行是噪音。
        if (!n.currentMac.empty() && n.currentMac != n.mac) {
            printRow(4, "cur " + TrimRight(n.currentMac, maxW - 10));
        }
        if (n.speed > 0) {
            printRow(4, "L: " + TrimRight(FormatSpeed(n.speed), maxW - 8));
        }
        if (!n.ip.empty()) {
            // Rates are decimal bytes/s (FormatRate), not binary storage
            // sizes — see FormatRate for why the bases must not mix.
            printRow(4, "D: " + TrimRight(FormatRate(n.downloadSpeed), maxW - 8));
            printRow(4, "U: " + TrimRight(FormatRate(n.uploadSpeed), maxW - 8));
        }
    }
    return lines;
}

// Pack space-separated fields into lines no wider than `width`, wrapping to
// the next line when a field does not fit. A single field wider than the line
// is truncated (with ~) so the packing loop always terminates.
static std::vector<std::string> WrapFields(const std::vector<std::string>& fields, int width) {
    std::vector<std::string> out;
    if (width < 4) width = 4;
    std::string cur;
    for (const std::string& f : fields) {
        if (f.empty()) continue;
        std::string field = (utf8_display_width(f) > width) ? utf8_truncate(f, width) : f;
        if (cur.empty()) {
            cur = field;
        } else if (utf8_display_width(cur) + 2 + utf8_display_width(field) <= width) {
            cur += "  " + field;
        } else {
            out.push_back(cur);
            cur = field;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    if (out.empty()) out.push_back(std::string());
    return out;
}

std::string TuiApp::BlockGlyph(int level) const {
    if (level <= 0) return " ";
    if (level >= 8) return asciiMode_ ? "#" : "\xe2\x96\x88";   // █
    return SparkGlyph(level);
}

std::string TuiApp::SparkGlyph(int level) const {
    if (level < 0) level = 0;
    if (level > 7) level = 7;
    if (asciiMode_) {
        if (level >= static_cast<int>(sparkChars_.size())) return "#";
        return sparkChars_.substr(static_cast<size_t>(level), 1);
    }
    if (level == 0) return sparkChars_.substr(0, 1);
    const size_t off = 1 + static_cast<size_t>(level - 1) * 3;
    if (off + 3 > sparkChars_.size()) return " ";
    return sparkChars_.substr(off, 3);
}

// RSSI → percentage, using the mapping most Bluetooth stacks ship: quality =
// 2 * (dBm + 100), clamped to 0..100. So -50 dBm is 100%, -70 is 60%, -100
// is 0%. There is no standardized conversion; this one is at least readable
// without a legend. Returns -1 when the device reports no RSSI.
static int BtSignalPercent(int rssi) {
    if (rssi >= 0) return -1;
    int pct = 2 * (rssi + 100);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    return pct;
}

int TuiApp::DrawWifiBluetoothPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    int lines = 0;

    // Three explicit states: n/a (no adapter present) / Disconnected
    // (adapter on, no association) / Connected (SSID + details).
    if (!data.hasWiFi) {
        wattron(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 2, "%s", Tr("panel.wifi"));
        wattroff(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 8, "%.*s", maxW - 10, "n/a");
        lines++;
    } else if (!data.wifiPowerOn) {
        // Card present, radio switched off: say so instead of "Disconnected",
        // which would suggest an association problem.
        wattron(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 2, "%s", Tr("panel.wifi"));
        wattroff(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 8, "%.*s", maxW - 10, Tr("wifi.off"));
        lines++;
    } else if (!data.wifiConnected) {
        wattron(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 2, "%s", Tr("panel.wifi"));
        wattroff(win, COLOR_PAIR(5));
        // macOS 15+: without a granted Location Services permission the
        // system hides BOTH the SSID and the association state — so
        // "Disconnected" would be a guess, not a reading. Say what is
        // actually true and give the next step instead; "Disconnected" is
        // only reported when Location is not standing in the way.
        const bool locBlocked = caps_.wifiLocationServices &&
            (data.wifiLocationRoot || data.wifiLocationStatus == 0 ||
             data.wifiLocationStatus == 1 || data.wifiLocationDenied);
        if (locBlocked) {
            const bool denied = (data.wifiLocationStatus == 1 || data.wifiLocationDenied);
            // Name the cause and the way out; Location Services is handled at
            // startup, so there is no key to press here.
            const char* headKey = data.wifiLocationRoot ? "wifi.loc_root"
                                : denied              ? "wifi.loc_denied"
                                                      : "wifi.loc_off";
            const char* hintKey = data.wifiLocationRoot ? "wifi.g_root"
                                : denied              ? "wifi.grant"
                                                      : "wifi.press_r";
            wattron(win, COLOR_PAIR(6));
            mvwprintw(win, y + lines, x0 + 8, "%s",
                      utf8_truncate(Tr(headKey), maxW - 10).c_str());
            wattroff(win, COLOR_PAIR(6));
            lines++;
            wattron(win, COLOR_PAIR(6));
            mvwprintw(win, y + lines, x0 + 8, "%s",
                      utf8_truncate(Tr(hintKey), maxW - 10).c_str());
            wattroff(win, COLOR_PAIR(6));
            lines++;
        } else {
            wattron(win, COLOR_PAIR(3));
            mvwprintw(win, y + lines, x0 + 8, "%s",
                      utf8_truncate(Tr("wifi.disconnected"), maxW - 10).c_str());
            wattroff(win, COLOR_PAIR(3));
            lines++;
        }
    } else {
        std::vector<std::string> fields;
        fields.push_back(Tr("wifi.connected"));
        if (data.wifiLocationRoot) {
            fields.push_back(Tr("wifi.ssid_root"));
        } else if (data.wifiLocationStatus == 1 || data.wifiLocationDenied) {
            fields.push_back(Tr("wifi.ssid_denied"));
        } else {
            if (!data.wifiSSID.empty()) fields.push_back("SSID: " + data.wifiSSID);
            if (!data.wifiBSSID.empty()) fields.push_back("BSSID: " + data.wifiBSSID);
        }
        // Radio-level facts are not TCC-gated: keep showing them when the
        // SSID is hidden. They are all a root/sudo process can read, and
        // dropping them made the panel look empty rather than partial.
        if (data.wifiChannel > 0) fields.push_back("Ch: " + std::to_string(data.wifiChannel));
        if (data.wifiRSSI < 0) fields.push_back("RSSI: " + std::to_string(data.wifiRSSI) + " dBm");
        if (!data.wifiSecurity.empty()) fields.push_back(data.wifiSecurity);
        if (!data.wifiBand.empty()) fields.push_back(data.wifiBand);
        if (!data.wifiGen.empty()) fields.push_back(data.wifiGen);
        if (data.wifiTxRate > 0) fields.push_back("Tx: " + std::to_string(static_cast<int>(data.wifiTxRate)) + "Mbps");
        // Wrap instead of truncating: a long SSID/BSSID must not push the
        // rest of the detail (Ch/RSSI/Tx) off the panel.
        const std::vector<std::string> wl = WrapFields(fields, maxW - 10);
        wattron(win, COLOR_PAIR(5));
        mvwprintw(win, y + lines, x0 + 2, "%s", Tr("panel.wifi"));
        wattroff(win, COLOR_PAIR(5));
        wattron(win, COLOR_PAIR(2));
        for (size_t i = 0; i < wl.size(); ++i) {
            mvwprintw(win, y + lines + static_cast<int>(i), x0 + 8,
                      "%s", utf8_truncate(wl[i], maxW - 10).c_str());
        }
        wattroff(win, COLOR_PAIR(2));
        lines += static_cast<int>(wl.size());

        // Location Services guidance: the prompt is raised at startup through
        // the app bundle helper, so these lines report the state and the
        // System Settings path when a previous denial blocks SSID access.
        // A platform capability: only macOS fills wifiLocationStatus, so
        // Windows (WLAN API) and Linux must never see this macOS flow.
        if (caps_.wifiLocationServices &&
            (data.wifiLocationRoot || data.wifiLocationStatus == 0 ||
             data.wifiLocationStatus == 1 || data.wifiLocationDenied)) {
            wattron(win, COLOR_PAIR(6));
            if (data.wifiLocationRoot) {
                // Root can never be granted Location Services, so neither
                // the R key nor the System Settings path applies.
                mvwprintw(win, y + lines, x0 + 2, "%s",
                          utf8_truncate(Tr("wifi.g1_root"), maxW - 4).c_str());
                lines++;
            } else {
                const bool denied = (data.wifiLocationStatus == 1 || data.wifiLocationDenied);
                mvwprintw(win, y + lines, x0 + 2, "%s",
                          utf8_truncate(Tr(denied ? "wifi.g1_denied" : "wifi.g1_open"),
                                        maxW - 4).c_str());
                lines++;
                // Once denied, the system will not prompt again for this
                // bundle; the System Settings path is the only way back, so
                // only show it in that state.
                if (!denied) {
                    mvwprintw(win, y + lines, x0 + 2, "%s",
                              utf8_truncate(Tr("wifi.g2"), maxW - 4).c_str());
                    lines++;
                }
                mvwprintw(win, y + lines, x0 + 2, "%s",
                          utf8_truncate(Tr("wifi.path1"), maxW - 4).c_str());
                lines++;
                if (denied) {
                    mvwprintw(win, y + lines, x0 + 2, "%s",
                              utf8_truncate(Tr("wifi.path2"), maxW - 4).c_str());
                    lines++;
                }
            }
            wattroff(win, COLOR_PAIR(6));
        }
    }

    if (data.hasBluetooth) {
        char btBuf[64];
        if (data.btPowerOn) snprintf(btBuf, sizeof(btBuf), Tr("bt.on"), data.btDeviceCount);
        else snprintf(btBuf, sizeof(btBuf), "%s", Tr("bt.off"));
        std::string btStr = btBuf;
        lines++;  // blank line between WiFi and BT
        mvwprintw(win, y + lines, x0 + 2, "BT: %.*s", maxW - 8, btStr.c_str());
        lines++;

        // Connected devices, one per line: name, type, battery, signal.
        // Paired-but-idle devices fold into a single count line.
        int pairedIdle = 0;
        for (const auto& d : data.btDevices) {
            if (!d.connected) { ++pairedIdle; continue; }
            if (y + lines >= LINES - 5) break;
            std::string line = d.name;
            if (!d.type.empty()) line += "  " + d.type;
            if (!d.battery.empty()) line += "  " + d.battery;
            if (d.rssi < 0) {
                const int pct = BtSignalPercent(d.rssi);
                // "Signal" keeps it distinct from the battery percentages
                // that sit right before it on the same line; the raw dBm
                // stays next to it for anyone who wants the measurement.
                if (pct >= 0) {
                    line += "  Signal " + std::to_string(pct) + "% (" +
                            std::to_string(d.rssi) + "dBm)";
                }
            }
            mvwprintw(win, y + lines, x0 + 4, "%s",
                      utf8_truncate(line, maxW - 6).c_str());
            lines++;
        }
        if (pairedIdle > 0 && y + lines < LINES - 5) {
            char buf[64];
            snprintf(buf, sizeof(buf), Tr("bt.paired"), pairedIdle);
            wattron(win, A_DIM);
            mvwprintw(win, y + lines, x0 + 4, "%s",
                      utf8_truncate(buf, maxW - 6).c_str());
            wattroff(win, A_DIM);
            lines++;
        }
    }

    return lines;
}

int TuiApp::DrawDisplayPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    if (data.displays.empty()) return 0;
    int lines = 0;

    DrawPanelTitle(win, y + lines, x0, maxW, Tr("panel.displays"), IsPanelFocused(PanelId::Display));
    lines++;

    for (const auto& d : data.displays) {
        std::string line = d.name;
        line += " " + std::to_string(d.width) + "x" + std::to_string(d.height);
        if (d.refreshRate > 0)
            line += " @" + std::to_string(d.refreshRate) + "Hz";
        if (d.isHDR)
            line += " HDR";
        if (d.isBuiltin)
            line += " (built-in)";
        else
            line += " scale=" + std::to_string(d.backingScale).substr(0, 3);
        // No %.*s precision: that counts BYTES while TrimRight budgets display
        // columns, so a CJK name would be re-cut mid-sequence here.
        mvwprintw(win, y + lines, x0 + 2, "%s", TrimRight(line, maxW - 4).c_str());
        lines++;
    }

    return lines;
}

int TuiApp::DrawTpmPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    if (data.tpmInfo.empty() || data.tpmInfo == "No TPM") return 0;
    DrawPanelTitle(win, y, x0, maxW, "TPM", IsPanelFocused(PanelId::Tpm));
    const bool tpmHov = HoverIn(y + 1, x0, maxW);
    if (tpmHov) wattron(win, A_BOLD);
    mvwprintw(win, y + 1, x0 + 2, "%s", utf8_truncate(data.tpmInfo, maxW - 2).c_str());
    if (tpmHov) wattroff(win, A_BOLD);
    return 2;
}

int TuiApp::DrawPhysicalDiskPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10 || data.physicalDisks.empty()) return 0;
    int lines = 0;

    for (const auto& pd : data.physicalDisks) {
        if (y + lines >= LINES - 5) break;
        // Show model + type, then whatever health data is available.
        // Pool disks may have health% from WMI but no direct SMART access,
        // so we display partial data instead of a blank line.
        std::string prefix = pd.model;
        if (!pd.diskType.empty()) prefix += " " + pd.diskType;
        char healthBuf[32];
        if (pd.smartSupported && pd.healthPct > 0)
            snprintf(healthBuf, sizeof(healthBuf), " %d%%", pd.healthPct);
        else
            snprintf(healthBuf, sizeof(healthBuf), " N/A");
        std::string rest;
        {
            char buf[128];
            int off = 0;
            if (HasDiskTemperature(pd.temperature))
                off += snprintf(buf + off, sizeof(buf) - off, " %.0fC", pd.temperature);
            if (pd.smartSupported && pd.powerOnHours > 0)
                off += snprintf(buf + off, sizeof(buf) - off, " %lluh",
                                static_cast<unsigned long long>(pd.powerOnHours));
            if (pd.smartSupported && pd.wearLeveling > 0 && pd.wearLeveling <= 1.0)
                off += snprintf(buf + off, sizeof(buf) - off, " WL%.0f%%", pd.wearLeveling * 100.0);
            rest.assign(buf, off);
        }
        // Same two-column indent as the Disks rows above; drawing from x0
        // put this line flush against the column divider. Health is colored
        // on its own so a failing disk stands out without painting the row.
        const int budget = maxW - 4;
        prefix = TrimRight(prefix, budget);
        int used = utf8_display_width(prefix);
        const bool pdHov = HoverIn(y + lines, x0, maxW);
        if (pdHov) wattron(win, A_BOLD);
        mvwprintw(win, y + lines, x0 + 2, "%s", prefix.c_str());
        if (used < budget) {
            const std::string health = utf8_truncate(healthBuf, budget - used);
            const int sev = (pd.smartSupported && pd.healthPct > 0)
                ? LowIsWorsePair(pd.healthPct, kHealthWarn, kHealthCrit) : -1;
            if (sev >= 0) wattron(win, SeverityAttr(sev));
            mvwprintw(win, y + lines, x0 + 2 + used, "%s", health.c_str());
            if (sev >= 0) wattroff(win, SeverityAttr(sev));
            used += utf8_display_width(health);
        }
        if (used < budget && !rest.empty()) {
            mvwprintw(win, y + lines, x0 + 2 + used, "%s",
                      utf8_truncate(rest, budget - used).c_str());
        }
        if (pdHov) wattroff(win, A_BOLD);
        lines++;
    }
    return lines;
}

int TuiApp::DrawTempPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    // The count is part of the title so "the extra sensors disappeared" can be
    // told apart from "the panel shows fewer rows": 15 that do not fit page,
    // 8 means the list itself shrank.
    const std::string title = data.temperatures.empty()
        ? std::string(Tr("panel.temps"))
        : std::string(Tr("panel.temps")) + " (" + std::to_string(data.temperatures.size()) + ")";
    DrawPanelTitle(win, y, x0, maxW, title.c_str(), IsPanelFocused(PanelId::Temp));
    int lines = 1;
    if (data.temperatures.empty()) {
        mvwprintw(win, y + lines, x0 + 2, "%s",
                  utf8_truncate(Tr("temp.none"), maxW - 4).c_str());
        return lines + 1;
    }

    // Grow the grid with the space actually available below the title
    // (content may run down to row LINES-5, see Run), capped at 8 rows:
    // with room, every sensor is visible at once and no paging happens;
    // the 3-second auto-rotate only kicks in when the panel truly overflows.
    // The bound is the real last row of the dashboard, not a fixed offset:
    // the right column above this panel varies in height, so a fixed base let
    // the grid run past the panel's slot and paint over the rows below.
    const int maxContentRows = (std::max)(1, (LINES - 5) - y - 1);
    // Compact terminals get a short summary instead of a grid that grows to
    // fill the column: the panel is anchored at the top of the right column
    // there (see Run) and must leave room for Power and Disks below it.
    const int rowCap = (LINES < kCompactRows) ? kCompactTempRows : 8;
    int contentRows = (std::max)(1, (std::min)(maxContentRows, rowCap));

    // All sensors are pre-filtered upstream; display everything
    std::vector<std::pair<std::string, double>> displayTemps;
    for (const auto& [name, temp] : data.temperatures)
        displayTemps.push_back({name, temp});

    // Two columns normally. When the list overflows the rows the panel has,
    // add columns (up to four, each at least 20 wide) so every sensor stays
    // on one page; rotating pages made the extra sensors look like they
    // flashed and vanished every three seconds. The grid keeps a two-column
    // indent on the left and a two-column gap before the border.
    const int nTemps = static_cast<int>(displayTemps.size());
    const int usableW = (std::max)(8, maxW - 4);
    const int maxCols = (std::max)(2, (std::min)(4, usableW / 20));
    int cols = 2;
    while (cols < maxCols && nTemps > contentRows * cols) ++cols;
    const int colW = usableW / cols;

    int perPage = contentRows * cols;
    int totalPages = (std::max)(1, (static_cast<int>(displayTemps.size()) + perPage - 1) / perPage);
    bool needPaging = totalPages > 1;
    if (needPaging) {
        // The page indicator owns a row of its own: take it from the grid so
        // the panel keeps the height it reported to the layout.
        contentRows = (std::max)(1, contentRows - 1);
        perPage = contentRows * cols;
        totalPages = (std::max)(1, (static_cast<int>(displayTemps.size()) + perPage - 1) / perPage);
    }

    static int currentPage = 0;
    static auto lastPageFlip = std::chrono::steady_clock::now();
    if (needPaging) {
        auto tNow = std::chrono::steady_clock::now();
        if (currentPage >= totalPages) currentPage = 0;  // shrink guard
        if (std::chrono::duration_cast<std::chrono::seconds>(tNow - lastPageFlip).count() >= 3) {
            currentPage = (currentPage + 1) % totalPages;
            lastPageFlip = tNow;
        }
    } else {
        currentPage = 0;
    }

    int actualRows = 0;
    const int startIdx = currentPage * perPage;
    const int total = static_cast<int>(displayTemps.size());
    // Clamp the label field: colW shrinks with the panel and a negative
    // width would wrap to size_t and blank the name out entirely. 9 = the
    // space, up to "100.0 C" (7), and one column between neighbours.
    const int labelW = (std::max)(1, colW - 9);
    for (int r = 0; r < contentRows; ++r) {
        bool drew = false;
        for (int c = 0; c < cols; ++c) {
            const int idx = startIdx + r * cols + c;
            if (idx >= total) break;

            auto& [nameS, tempS] = displayTemps[idx];
            auto label = TrimRight(nameS, labelW);
            const bool available = std::isfinite(tempS);
            // A channel that stops answering is kept in the list as N/A and
            // counts as a warning, so a sensor cannot vanish unnoticed.
            const int tc = available ? HighIsWorsePair(tempS, kTempWarn, kTempCrit) : 3;
            const int cellX = x0 + 2 + c * colW;
            const bool cellHov = HoverIn(y + lines, cellX, colW);
            if (tc >= 0) wattron(win, SeverityAttr(tc));
            if (cellHov) wattron(win, A_BOLD);
            // Labels pad into a fixed field so every temperature value in the
            // column shares one left edge (#6); sensor names are ASCII.
            if (available) {
                mvwprintw(win, y + lines, cellX, "%-*s %.1f C",
                          labelW, label.c_str(), tempS);
            } else {
                mvwprintw(win, y + lines, cellX, "%-*s %7s",
                          labelW, label.c_str(), "N/A");
            }
            if (cellHov) wattroff(win, A_BOLD);
            if (tc >= 0) wattroff(win, SeverityAttr(tc));
            drew = true;
        }
        if (!drew) break;
        lines++;
        actualRows = r + 1;
    }

    if (needPaging) {
        // Fill remaining content rows
        while (lines < 1 + contentRows)
            lines++;
        // Page indicator
        mvwprintw(win, y + lines++, x0 + 2, "%.*s", maxW - 2,
                  ("[" + std::to_string(currentPage + 1) + "/" + std::to_string(totalPages) + "]").c_str());
        return 1 + contentRows + 1; // header + content rows + 1 page row
    } else {
        return 1 + actualRows; // header + actual sensor rows only
    }
}

// Why the energy readings are missing, per platform. Shared by the Power
// panel and the power detail page so the two never disagree.
static const char* PowerUnavailableHint() {
#ifdef TCMT_WINDOWS
    return "Power unavailable — CPU needs PawnIO, GPU needs NVML";
#elif defined(TCMT_LINUX)
    return "Power unavailable — needs power_supply or RAPL (root-only)";
#else
    return "Power unavailable — run tools/install-powerd.sh (sudo)";
#endif
}

int TuiApp::DrawPowerPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
#if defined(TCMT_LINUX)
    // Linux has no IOReport, so there is no CPU/GPU/ANE split. What the
    // platform actually reports is the battery/AC state from power_supply and,
    // when readable, RAPL package power for the CPU.
    const bool hasBattery = data.batteryPercent >= 0;
    const bool hasRapl = data.cpuPower > 0.0;

    DrawPanelTitle(win, y, x0, maxW, Tr("panel.power"), IsPanelFocused(PanelId::Power));
    int lines = 1;

    if (data.thermalState > 0) {
        static const char* labels[] = {"", "Fairly Serious", "Critical"};
        const char* label = (data.thermalState < 3) ? labels[data.thermalState] : "Unknown";
        const int pair = (data.thermalState >= 2) ? 4 : 3;
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.thermal"), label, pair);
        lines++;
    }

    char val[32];
    if (hasBattery) {
        snprintf(val, sizeof(val), "%d%%", data.batteryPercent);
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.battery"), val);
        lines++;

        const char* state = data.batteryIsCharging
                                ? "Charging"
                                : (data.batteryAmperage < 0 ? "Discharging" : "Idle");
        DrawLabeledValue(win, y + lines, x0, maxW, "State:", state);
        lines++;

        if (data.batteryAmperage != 0 && data.batteryVoltage > 0) {
            const int64_t powerMw =
                static_cast<int64_t>(std::abs(data.batteryAmperage)) *
                static_cast<int64_t>(data.batteryVoltage) / 1000;
            if (powerMw > 0) {
                const char* dir = (data.batteryAmperage > 0) ? "Chg" : "Dchg";
                char watts[32];
                snprintf(watts, sizeof(watts), "%.2f W", powerMw / 1000.0);
                const std::string text = std::string(dir) + " " + watts;
                DrawLabeledValue(win, y + lines, x0, maxW, "Power:", text);
                lines++;
            }
        }
    }

    // Only laptops report an AC supply; a desktop without power_supply would
    // otherwise be labelled "offline".
    if (hasBattery) {
        DrawLabeledValue(win, y + lines, x0, maxW, "AC:",
                         data.acOnline ? "online" : "offline");
        lines++;
    }

    if (hasRapl) {
        snprintf(val, sizeof(val), "%.2f W", data.cpuPower / 1000.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "CPU:", val);
        lines++;
    }
    if (data.gpuPower > 0.0) {
        snprintf(val, sizeof(val), "%.2f W", data.gpuPower / 1000.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "GPU:", val);
        lines++;
    }

    if (!hasBattery && !hasRapl) {
        // Covers both cases: no powercap device at all (VMs, many desktops)
        // and a device that exists but is root-only. Do not promise sudo here.
        const std::string hint = "No battery; RAPL not readable";
        wattron(win, A_DIM);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 4,
                  TrimRight(hint, (maxW - 4) > 0 ? maxW - 4 : 0).c_str());
        wattroff(win, A_DIM);
        lines++;
    }

    return lines;
#else
    bool hasPower = (data.cpuPower > 0 || data.gpuPower > 0 || data.anePower > 0);
    bool hasBattery = (data.batteryCycleCount > 0 || data.batteryHealthPercent > 0);
    // When power is unavailable there is still a status worth showing: the
    // panel renders N/A rows plus an install hint instead of vanishing.
    const bool powerUnavailable = !data.powerAvailable;
    if (!powerUnavailable && !hasPower && !hasBattery && data.thermalState == 0) return 0;

    DrawPanelTitle(win, y, x0, maxW, Tr("panel.power"), IsPanelFocused(PanelId::Power));
    int lines = 1;

    // Thermal state — value carries the severity pair.
    if (data.thermalState > 0) {
        static const char* labels[] = {"", "Fairly Serious", "Critical"};
        const char* label = (data.thermalState < 3) ? labels[data.thermalState] : "Unknown";
        const int pair = (data.thermalState >= 2) ? 4 : 3;
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.thermal"), label, pair);
        lines++;
    }

    // Power consumption. Available: always render all rows — 0 means no
    // data yet, hiding rows made the panel look broken. Unavailable:
    // IOReport energy cannot be read (macOS 27 unprivileged, or the
    // tcmt-powerd helper is not installed) — report N/A instead of a
    // misleading "0.00 W" idle reading.
    if (powerUnavailable) {
        DrawLabeledValue(win, y + lines, x0, maxW, "CPU:", "N/A");
        lines++;
        DrawLabeledValue(win, y + lines, x0, maxW, "GPU:", "N/A");
        lines++;
        DrawLabeledValue(win, y + lines, x0, maxW, "ANE:", "N/A");
        lines++;
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.total"), "N/A");
        lines++;
        const std::string hint = PowerUnavailableHint();
        wattron(win, A_DIM);
        mvwprintw(win, y + lines, x0 + 2, "%.*s", maxW - 4,
                  TrimRight(hint, (maxW - 4) > 0 ? maxW - 4 : 0).c_str());
        wattroff(win, A_DIM);
        lines++;
    } else {
        char val[32];
#ifdef TCMT_WINDOWS
        // Windows has no ANE, and 0 mW means "source unavailable" rather than
        // an idle 0 W reading. Keep the row but say N/A instead of 0.00 W.
        auto formatWatts = [&val](double milliwatts) -> std::string {
            if (milliwatts <= 0.0) return "N/A";
            snprintf(val, sizeof(val), "%.2f W", milliwatts / 1000.0);
            return val;
        };
        DrawLabeledValue(win, y + lines, x0, maxW, "CPU:",
                         formatWatts(data.cpuPower));
        lines++;
        DrawLabeledValue(win, y + lines, x0, maxW, "GPU:",
                         formatWatts(data.gpuPower));
        lines++;
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.total"),
                         formatWatts(data.cpuPower + data.gpuPower));
        lines++;
#else
        double totalPower = (data.cpuPower + data.gpuPower + data.anePower) / 1000.0;
        snprintf(val, sizeof(val), "%.2f W", data.cpuPower / 1000.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "CPU:", val);
        lines++;
        snprintf(val, sizeof(val), "%.2f W", data.gpuPower / 1000.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "GPU:", val);
        lines++;
        snprintf(val, sizeof(val), "%.2f W", data.anePower / 1000.0);
        DrawLabeledValue(win, y + lines, x0, maxW, "ANE:", val);
        lines++;
        snprintf(val, sizeof(val), "%.2f W", totalPower);
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.total"), val);
        lines++;
#endif
    }

    // Battery health
    if (hasBattery) {
        if (lines > 1) lines++;  // blank line separator
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.cycles"),
                         std::to_string(data.batteryCycleCount));
        lines++;
        // Health % (low is worse): normal health no longer painted green
        // — only a drop below the warning band gets a color.
        int hp = (int)(data.batteryHealthPercent + 0.5);
        const int hpColor = LowIsWorsePair(hp, kHealthWarn, kHealthCrit);
        DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.health"),
                         std::to_string(hp) + "%", hpColor);
        lines++;
        // Charge/discharge power
        if (data.batteryAmperage != 0 && data.batteryVoltage > 0) {
            int64_t powerMw = (int64_t)std::abs(data.batteryAmperage) * (int64_t)data.batteryVoltage / 1000;
            if (powerMw > 0) {
                const char* dir = (data.batteryAmperage > 0) ? Tr("power.chg") : Tr("power.dchg");
                char val[48];
                snprintf(val, sizeof(val), "%s %.2f W", dir, powerMw / 1000.0);
                DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.power"), val);
                lines++;
            }
        }
        // Charger: the adapter reports its marketing name, rated wattage and
        // the voltage/current it negotiated with the Mac.
        if (data.chargerWatts > 0 || !data.chargerName.empty()) {
            std::string name = data.chargerName;
            if (name.empty()) {
                char w[32];
                snprintf(w, sizeof(w), "%.0f W", data.chargerWatts);
                name = w;
            }
            DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.charger"), name);
            lines++;
            if (data.chargerVoltageMv > 0 || data.chargerCurrentMa > 0) {
                char val[64];
                snprintf(val, sizeof(val), "%.0f W   %.1f V / %.2f A",
                         data.chargerWatts,
                         data.chargerVoltageMv / 1000.0,
                         data.chargerCurrentMa / 1000.0);
                DrawLabeledValue(win, y + lines, x0, maxW, Tr("power.output"), val);
                lines++;
            }
        }
        // Battery temp — shown in Temperature panel (from TemperatureWrapper/iokit_battery_temp)
    }

    return lines;
#endif
}

int TuiApp::DrawAccelPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    if (maxW < 10) return 0;
    bool hasSensor = data.alsValid || data.accel.hasDevice || data.gyro.valid ||
                     data.lidAngle.valid ||
                     data.motionHb.valid || data.deviceMotion.valid;
    if (!hasSensor) return 0;

    DrawPanelTitle(win, y, x0, maxW, Tr("panel.sensors"), IsPanelFocused(PanelId::Accel));
    int lines = 1;

    // ALS (ambient light sensor) — lux + raw RGBC channels
    if (data.alsValid) {
        if (data.alsChannels.valid) {
            uint32_t alsMax = std::max({data.alsChannels.r, data.alsChannels.g, data.alsChannels.b});
            if (alsMax == 0) alsMax = 1;
            uint8_t alsR = (uint8_t)(data.alsChannels.r * 255 / alsMax);
            uint8_t alsG = (uint8_t)(data.alsChannels.g * 255 / alsMax);
            uint8_t alsB = (uint8_t)(data.alsChannels.b * 255 / alsMax);
            mvwprintw(win, y + lines, x0 + 2, "ALS:     %.0f lux  R:%-3u G:%-3u B:%-3u",
                      data.alsLux, alsR, alsG, alsB);
            lines++;
        } else {
            mvwprintw(win, y + lines++, x0 + 2, "ALS:     %.0f lux", data.alsLux);
        }
    }

    // Accelerometer — gravity/orientation vector (0xFF00/3)
    if (data.accel.hasDevice && data.accel.valid) {
        mvwprintw(win, y + lines++, x0 + 2, "Gravity: %.2f %.2f %.2f g",
                  data.accel.x, data.accel.y, data.accel.z);
    } else if (data.accel.hasDevice) {
        mvwprintw(win, y + lines++, x0 + 2, "Gravity: waiting...");
    }

    // Gyroscope — angular velocity (0xFF00/9)
    if (data.gyro.valid) {
        mvwprintw(win, y + lines++, x0 + 2, "Gyro:    %.2f %.2f %.2f deg/s",
                  data.gyro.x, data.gyro.y, data.gyro.z);
    }

    // Lid angle (0x0020/138)
    if (data.lidAngle.valid) {
        mvwprintw(win, y + lines++, x0 + 2, "Lid:     %.0f%s", data.lidAngle.angle, degSuffixAngle_.c_str());
    }

    // Motion heartbeat (0xFF0C/1 — SPU fusion liveliness indicator)
    if (data.motionHb.valid) {
        mvwprintw(win, y + lines++, x0 + 2, "Heart:   cnt=%u type=0x%02x",
                  (unsigned)data.motionHb.counter, (unsigned)data.motionHb.eventFlag);
    }

    // DeviceMotion fusion (0xFF0C/5 — CMDeviceMotion, only when CoreMotion active)
    if (data.deviceMotion.valid) {
        mvwprintw(win, y + lines++, x0 + 2, "Fusion:  raw=%.0f", data.deviceMotion.raw);
    }

    return lines;
}

// "12:04" under an hour, "1:12:04" above it — the CPU-time column's shape.
static std::string CpuTimeShort(uint64_t ms) {
    const uint64_t s = ms / 1000;
    char buf[24];
    if (s >= 3600)
        snprintf(buf, sizeof(buf), "%llu:%02llu:%02llu",
                 (unsigned long long)(s / 3600), (unsigned long long)((s / 60) % 60),
                 (unsigned long long)(s % 60));
    else
        snprintf(buf, sizeof(buf), "%llu:%02llu",
                 (unsigned long long)(s / 60), (unsigned long long)(s % 60));
    return std::string(buf);
}

// Fixed-width cell: pad by display columns (CJK-safe), cut with ~ when it does
// not fit — the row's columns stay aligned without counting bytes.
static std::string PadCell(const std::string& s, int w) {
    const int dw = utf8_display_width(s);
    if (dw > w) return utf8_truncate(s, w);
    return (dw < w) ? s + std::string(w - dw, ' ') : s;
}

// Compact byte/s for the narrow process columns: 1.2M, 560K, 999.9G.
// The full FormatRate text is kept for the detail pages.
static std::string CompactRate(uint64_t bytesPerSec) {
    char buf[24];
    const double GB = 1000.0 * 1000.0 * 1000.0;
    const double MB = 1000.0 * 1000.0;
    const double KB = 1000.0;
    if (bytesPerSec >= static_cast<uint64_t>(GB))
        snprintf(buf, sizeof(buf), "%.1fG", bytesPerSec / GB);
    else if (bytesPerSec >= static_cast<uint64_t>(MB))
        snprintf(buf, sizeof(buf), "%.1fM", bytesPerSec / MB);
    else if (bytesPerSec >= static_cast<uint64_t>(KB))
        snprintf(buf, sizeof(buf), "%.0fK", bytesPerSec / KB);
    else
        snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(bytesPerSec));
    return buf;
}

static std::string PadLeftCell(const std::string& s, int w) {
    const int dw = utf8_display_width(s);
    if (dw >= w) return utf8_truncate(s, w);
    return std::string(w - dw, ' ') + s;
}

namespace {
char AsciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}
bool ContainsFolded(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return true;
    if (hay.size() < needle.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        size_t k = 0;
        while (k < needle.size() && AsciiLower(hay[i + k]) == needle[k]) ++k;
        if (k == needle.size()) return true;
    }
    return false;
}
}  // namespace

std::vector<int> TuiApp::FilteredProcessIndices(const TuiData& data) const {
    std::vector<int> out;
    out.reserve(data.topProcesses.size());
    std::string needle;
    needle.reserve(procFilter_.size());
    for (char c : procFilter_) needle.push_back(AsciiLower(c));
    for (size_t i = 0; i < data.topProcesses.size(); ++i) {
        const auto& p = data.topProcesses[i];
        if (needle.empty() || ContainsFolded(p.name, needle) ||
            ContainsFolded(p.user, needle) || ContainsFolded(p.path, needle) ||
            ContainsFolded(std::to_string(p.pid), needle)) {
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

void TuiApp::DrawProcessFilterChip(WINDOW* win, int y, int x0, int maxW) {
    std::string text;
    if (procFilterEdit_ || !procFilter_.empty()) {
        text = std::string(Tr("proc.filter")) + ": " + procFilter_;
        if (procFilterEdit_) text += "_";
    } else {
        text = Tr("proc.filter.hint");
    }
    const int room = maxW - 14;
    if (room <= 0) return;
    if (utf8_display_width(text) > room) text = utf8_truncate(text, room);
    const int w = utf8_display_width(text);
    const int x = x0 + maxW - w - 1;
    if (x <= x0 + 2) return;
    if (procFilterEdit_) wattron(win, A_REVERSE);
    else wattron(win, A_DIM);
    mvwprintw(win, y, x, "%s", text.c_str());
    if (procFilterEdit_) wattroff(win, A_REVERSE);
    else wattroff(win, A_DIM);
}

int TuiApp::DrawProcessPanel(WINDOW* win, const TuiData& data, int y, int x0, int maxW) {
    // 29 = name(6 minimum) + pid(6) + mem(4) + cpu(6) + the gutter and
    // separators. Below that the fixed cells alone overflow the panel, so
    // hide the list instead of writing past its right edge.
    if (maxW < 29) {
        procListY_ = -1;   // no list this frame — mouse hits nothing
        procListCount_ = 0;
        procBarX_ = -1;
        return 0;
    }

    // Focused strip (bold) while a process selection exists — the panel is
    // then the active surface; reverse keeps it theme- and NO_COLOR-proof.
    DrawPanelTitle(win, y, x0, maxW, Tr("panel.processes"), IsPanelFocused(PanelId::Process));
    DrawProcessFilterChip(win, y, x0, maxW);
    // Leave a column between the scrollbar (x0+1) and the text so a row never
    // touches the track, and shift the whole list with it.
    const int contentX = x0 + 3;
    int lines = 1;
    const std::vector<int> view = FilteredProcessIndices(data);
    if (view.empty()) {
        procListY_ = -1;
        procListCount_ = 0;
        procBarX_ = -1;
        const char* msg = data.topProcesses.empty() ? "process.none" : "proc.filter.none";
        mvwprintw(win, y + lines, contentX, "%s",
                  utf8_truncate(Tr(msg), maxW - 5).c_str());
        return lines + 1;
    }

    // Cache the list geometry for the mouse shim (MapMouseEvent). The header
    // row is not clickable, so rows start one line below it.
    procListY_ = y + 1;
    procListX0_ = x0;
    procListW_ = maxW;

    // Optional columns after CPU%: GPU%, disk read/write, network down/up,
    // then the older context block (state, threads, CPU time). Each one is
    // only added while the name still keeps kNameMin columns, and the user
    // can switch whole groups off in Settings. Linux/Windows omit GPU%/state
    // where the platform has no reliable per-process source. 23 = fixed
    // pid/mem cells + padding + the gutter.
    const int kNameMin = 10;
#ifdef TCMT_LINUX
    const bool wantGpu = false;
#else
    const bool wantGpu = uiOptions_.procDashGpu;
#endif
#ifdef TCMT_WINDOWS
    const bool wantState = false;
#else
    const bool wantState = uiOptions_.procDashContext;
#endif
    const bool wantThr = uiOptions_.procDashContext;
    const bool wantCpuT = uiOptions_.procDashContext;
    const bool wantDisk = uiOptions_.procDashIo;
    const bool wantNet = uiOptions_.procDashNet;

    int budget = maxW - 23 - kNameMin;
    int used = 0;
    bool showGpu = false;
    if (wantGpu && budget >= 7) { showGpu = true; used = 7; }
    int tailUsed = 0, tailCols = 0;
    auto addOptional = [&](bool wanted, int w) {
        if (!wanted) return false;
        const int extra = w + (tailCols > 0 ? 1 : 0);
        if (used + extra > budget) return false;
        used += extra;
        tailUsed += extra;
        ++tailCols;
        return true;
    };
    const bool showDiskR = addOptional(wantDisk, 6);
    const bool showDiskW = addOptional(wantDisk, 6);
    const bool showNetDn = addOptional(wantNet, 6);
    const bool showNetUp = addOptional(wantNet, 6);
    const bool showState = addOptional(wantState, 7);
    const bool showThr   = addOptional(wantThr, 7);
    const bool showCpuT  = addOptional(wantCpuT, 8);
    const int optW = tailUsed;

    // GPU% is a fixed column between CPU% and the tail, so the name pays for
    // its cell and gap here; optW counts the trailing columns including the
    // single-column gaps between them.
    int nameW = maxW - 23 - optW - (showGpu ? 7 : 0);
    if (nameW < 6) nameW = 6;
    const int cpuCol = contentX + nameW + 13;
    const int gpuCol = cpuCol + 7;
    const int tailCol = cpuCol + 7 + (showGpu ? 7 : 0);

    // Build the optional tail for the header (entry == nullptr) or a row.
    // Every column has its own width; columns after the first are separated
    // by one column so the dim gaps stay inside the selected reverse run.
    auto makeTail = [&](const TuiData::ProcessTopEntry* p) {
        std::string out;
        bool first = true;
        auto add = [&](const std::string& hdr, const std::string& val, int w, bool right) {
            const std::string cell = p
                ? (right ? PadLeftCell(val, w) : PadCell(val, w))
                : PadCell(hdr, w);
            if (!first) out += " ";
            out += cell;
            first = false;
        };
        if (showDiskR)
            add(Tr("proc.hdr_disk_r"), p ? CompactRate(p->readBps) : "", 6, true);
        if (showDiskW)
            add(Tr("proc.hdr_disk_w"), p ? CompactRate(p->writeBps) : "", 6, true);
        if (showNetDn)
            add(Tr("proc.hdr_net_dn"), p ? (p->netValid ? CompactRate(p->netInBps) : std::string("N/A")) : "", 6, true);
        if (showNetUp)
            add(Tr("proc.hdr_net_up"), p ? (p->netValid ? CompactRate(p->netOutBps) : std::string("N/A")) : "", 6, true);
        if (showState)
            add(Tr("proc.hdr_state"), p ? (p->state.empty() ? "N/A" : p->state) : "", 7, false);
        if (showThr)
            add(Tr("proc.hdr_threads"), p ? (p->threads >= 0 ? std::to_string(p->threads) : std::string("N/A")) : "", 7, true);
        if (showCpuT) {
            std::string ct = p && p->cpuTimeMs > 0 ? CpuTimeShort(p->cpuTimeMs) : std::string("N/A");
            if (ct.size() > 8) ct = ct.substr(0, ct.size() - 3);
            add(Tr("proc.hdr_cpu_time"), p ? ct : "", 8, true);
        }
        return out;
    };

    // Column header. Without it the PID, memory, CPU% and context numbers are
    // unlabeled. Dim label styling, same widths as the data rows.
    {
        const std::string nameHdr = PadCell(Tr("proc.hdr_name"), nameW);
        const std::string pidHdr = PadCell(Tr("proc.hdr_pid"), 6);
        const std::string memHdr = PadCell(Tr("proc.hdr_mem"), 4);
        char headBuf[512];
        snprintf(headBuf, sizeof(headBuf), "%s %s %s ",
                 nameHdr.c_str(), pidHdr.c_str(), memHdr.c_str());
        const std::string tail = makeTail(nullptr);

        wattron(win, A_DIM);
        mvwprintw(win, y + lines, contentX, "%s", headBuf);
        mvwprintw(win, y + lines, cpuCol, "%5s%%", "CPU");
        if (showGpu)
            mvwprintw(win, y + lines, gpuCol, "%5s%%", "GPU");
        if (!tail.empty())
            mvwprintw(win, y + lines, tailCol, "%s", tail.c_str());
        wattroff(win, A_DIM);
        lines++;
    }

    // Keep the selected row on screen: the list scrolls instead of pinning
    // the selection to the few rows that fit. The last usable row is LINES-6
    // (LINES-5 is the separator rule above the status band).
    const int listTop = y + 2;
    const int visibleRows = (LINES - 6) - listTop + 1;
    if (visibleRows <= 0) {
        procListCount_ = 0;
        return lines + 1;
    }
    int selIdx = -1;
    for (size_t i = 0; i < view.size(); ++i) {
        if (data.topProcesses[view[i]].pid == selPid_) {
            selIdx = static_cast<int>(i);
            break;
        }
    }
    if (selIdx >= 0) {
        if (selIdx < procScroll_) procScroll_ = selIdx;
        else if (selIdx >= procScroll_ + visibleRows)
            procScroll_ = selIdx - visibleRows + 1;
    }
    const int total = static_cast<int>(view.size());
    const int maxScroll = (std::max)(0, total - visibleRows);
    if (procScroll_ > maxScroll) procScroll_ = maxScroll;
    if (procScroll_ < 0) procScroll_ = 0;

    // Vertical scrollbar in the blank column left of the Name header. The
    // track is dim, the thumb is a reversed block whose size and position
    // follow the visible fraction. Only drawn when the list overflows.
    procBarX_ = -1;
    if (total > visibleRows) {
        const int trackH = visibleRows;
        int thumbH = trackH * visibleRows / total;
        if (thumbH < 1) thumbH = 1;
        if (thumbH > trackH) thumbH = trackH;
        const int maxThumbTop = trackH - thumbH;
        const int thumbTop = maxScroll > 0 ? (procScroll_ * maxThumbTop) / maxScroll : 0;
        for (int r = 0; r < trackH; ++r) {
            if (r >= thumbTop && r < thumbTop + thumbH) {
                mvwaddch(win, listTop + r, x0 + 1, ' ' | A_REVERSE);
            } else {
                wattron(win, A_DIM);
                mvwaddch(win, listTop + r, x0 + 1, ACS_VLINE);
                wattroff(win, A_DIM);
            }
        }
        procBarX_ = x0 + 1;
        procBarTop_ = listTop;
        procBarH_ = trackH;
        procBarThumbTop_ = thumbTop;
        procBarThumbH_ = thumbH;
        procBarMaxScroll_ = maxScroll;
        procBarPage_ = visibleRows;
    }

    for (int i = procScroll_; i < static_cast<int>(view.size()); ++i) {
        const auto& p = data.topProcesses[view[i]];
        // Clip to the dashboard: LINES-5 is the separator rule, so the last
        // row this panel may paint is LINES-6.
        if (y + lines >= LINES - 5) break;

        // Pad/truncate name to exact display width (CJK-safe)
        std::string name = p.name;
        int dw = utf8_display_width(name);
        if (dw > nameW) {
            name = utf8_truncate(name, nameW);
            dw = utf8_display_width(name);
        }
        if (dw < nameW) name.append(nameW - dw, ' ');

        // Format PID
        std::string pidStr = std::to_string(p.pid);

        // Format memory
        // The cell is 4 wide. Switch to G at 1000M so "1023M" never spills
        // into the gap column, and keep one decimal below 10G (1.9G, not 1G).
        std::string memStr;
        if (p.memoryBytes >= (uint64_t)1000 * 1024 * 1024) {
            const double gib = static_cast<double>(p.memoryBytes) / (1024.0 * 1024.0 * 1024.0);
            char gbuf[16];
            // 9.95, not 10: %.1f rounds 9.955 up to "10.0", five characters
            // in a four-wide cell (the gap fill would then eat the G).
            if (gib < 9.95) snprintf(gbuf, sizeof(gbuf), "%.1fG", gib);
            else            snprintf(gbuf, sizeof(gbuf), "%.0fG", gib);
            memStr = gbuf;
        } else {
            memStr = std::to_string(p.memoryBytes / (1024 * 1024)) + "M";
        }

        // Name / pid / memory stay in the default foreground; only the CPU
        // cell carries the severity color — coloring the whole row turns
        // every row into a colored field and the signal disappears.
        const bool selected = (p.pid == selPid_) && focusedPanel_ == PanelId::Process;
        if (selected) wattron(win, A_REVERSE);
        // Hovered row (not the selected one, which already stands out): bold.
        const bool hovered = !selected && HoverIn(y + lines, x0, maxW);
        if (hovered) wattron(win, A_BOLD);

        // The wincon backend re-positions the cursor absolutely at every
        // attribute run, but a single run that carries UTF-8 bytes drifts from
        // the console's own column count (one extra column per CJK character).
        // Drawing the name and the numbers as separate runs, split by an
        // invisible dim space, makes every field land where it belongs and
        // leaves nothing behind when the row is erased.
        mvwprintw(win, y + lines, contentX, "%s", name.c_str());
        wattron(win, A_DIM);
        mvwaddch(win, y + lines, contentX + nameW, ' ');
        wattroff(win, A_DIM);
        mvwprintw(win, y + lines, contentX + nameW + 1, "%6s", pidStr.c_str());
        mvwprintw(win, y + lines, contentX + nameW + 8, "%4s", memStr.c_str());

        // Column of "%5.1f%%": name (padded to nameW) + " %6s %4s " above.
        // Only out-of-range CPU% gets a color (severity table, #5); the
        // selected row flips to plain reverse (no per-cell color) so the
        // highlight stays unambiguous.
        const int cpuColor = HighIsWorsePair(p.cpuPercent, kProcCpuWarn, kProcCpuCrit);
        if (cpuColor >= 0 && !selected) wattron(win, SeverityAttr(cpuColor));
        mvwprintw(win, y + lines, cpuCol, "%5.1f%%", p.cpuPercent);
        if (cpuColor >= 0 && !selected) wattroff(win, SeverityAttr(cpuColor));

        // GPU share is informational, not a severity: a busy GPU is normal.
        // No source (or no helper installed) prints N/A rather than 0%.
        if (showGpu) {
            if (p.gpuPercent >= 0)
                mvwprintw(win, y + lines, gpuCol, "%5.1f%%", p.gpuPercent);
            else
                mvwprintw(win, y + lines, gpuCol, "%5s", "N/A");
        }

        // Fill the one-column gaps between PID, Mem, CPU%, GPU% and the context
        // columns. Unwritten cells sit outside the reverse run, which cut holes
        // into the selected row's highlight.
        mvwaddch(win, y + lines, contentX + nameW + 7, ' ');
        mvwaddch(win, y + lines, contentX + nameW + 12, ' ');
        if (showGpu) mvwaddch(win, y + lines, gpuCol - 1, ' ');
        if (optW > 0) mvwaddch(win, y + lines, tailCol - 1, ' ');

        // Optional tail columns — dim, because they describe the process
        // rather than signal anything. They are drawn inside the row's reverse
        // highlight (A_DIM is skipped there) so a selected row stays one block.
        if (optW > 0) {
            const std::string tail = makeTail(&p);
            if (!selected) wattron(win, A_DIM);
            mvwprintw(win, y + lines, tailCol, "%s", tail.c_str());
            if (!selected) wattroff(win, A_DIM);
        }

        if (hovered) wattroff(win, A_BOLD);
        if (selected) wattroff(win, A_REVERSE);
        lines++;
    }

    procListCount_ = lines - 2;   // rows below the title + header
    return lines + 1;  // +1 bottom padding
}

// ────────────────────────────────────────────────────────────────────────────
// Settings page — framed interactive form for the server push settings.
// Up/Down (or Tab) moves focus; Space toggles ON/OFF fields; typing edits
// the URL field (Left/Right/Home/End/Backspace); Enter saves + applies via
// the settings handler; Esc cancels without applying.
// Persistent left navigation sidebar shared by every full-screen page. The
// page itself draws from column kSidebarReserve to cols-1; this helper fills
// the sidebar area, its outer border and the separator column, and lights the
// item for the active page. On the dashboard the active item follows keyboard
// focus instead (activeIndex < 0).
void TuiApp::DrawSidebarChrome(int rows, int cols, int activeIndex) {
    if (!SidebarVisible(cols)) return;
    const int sepCol = kSidebarReserve;
    mvhline(0, 0, ACS_HLINE, sepCol);
    mvhline(rows - 1, 0, ACS_HLINE, sepCol);
    for (int r = 1; r < rows - 1; ++r) {
        mvwaddch(stdscr, r, 0, ACS_VLINE);
        mvwaddch(stdscr, r, sepCol, ACS_VLINE);
    }
    mvwaddch(stdscr, 0, 0, ACS_ULCORNER);
    mvwaddch(stdscr, rows - 1, 0, ACS_LLCORNER);
    // The page frame's top-left/bottom-left corners sit on the separator;
    // turn them into plain horizontal rules so the border reads as one piece.
    mvwaddch(stdscr, 0, sepCol, ACS_HLINE);
    mvwaddch(stdscr, rows - 1, sepCol, ACS_HLINE);

    const int labelW = kSidebarWidth - 2;
    const int itemsVisible = SidebarItemsVisible(rows);
    for (int i = 0; i < itemsVisible; ++i) {
        std::string label = Tr(kSidebarKeys[i]);
        if (utf8_display_width(label) > labelW) label = utf8_truncate(label, labelW);
        const int pad = (std::max)(0, labelW - utf8_display_width(label));
        label.append(static_cast<size_t>(pad), ' ');
        const std::string line = " " + label + " ";
        const bool active = (activeIndex >= 0)
            ? (i == activeIndex)
            : (focusedPanel_ == PanelId::Sidebar && sidebarIndex_ == i);
        const bool hovered = g_hoverEnabled &&
            g_hoverY == kSidebarTop + i &&
            g_hoverX >= kSidebarX && g_hoverX < kSidebarX + kSidebarWidth;
        const chtype lit = (active || hovered) ? (A_REVERSE | A_BOLD) : 0;
        if (lit) attron(lit);
        mvwprintw(stdscr, kSidebarTop + i, kSidebarX, "%s", line.c_str());
        if (lit) attroff(lit);
    }
}

void TuiApp::RenderSettingsPage(int rows, int cols, int ch) {
    const int FIELD_COUNT = 17;
    auto insertUrlChar = [&](char c) {
        draftSettings_.url.insert(draftSettings_.url.begin() + urlCursor_, c);
        urlCursor_ += 1;
    };
    auto deleteUrlChar = [&]() {
        if (urlCursor_ > 0) {
            draftSettings_.url.erase(draftSettings_.url.begin() + urlCursor_ - 1);
            urlCursor_ -= 1;
        }
    };
    auto insertEnrollChar = [&](char c) {
        draftSettings_.enroll.insert(draftSettings_.enroll.begin() + enrollCursor_, c);
        enrollCursor_ += 1;
    };
    auto deleteEnrollChar = [&]() {
        if (enrollCursor_ > 0) {
            draftSettings_.enroll.erase(draftSettings_.enroll.begin() + enrollCursor_ - 1);
            enrollCursor_ -= 1;
        }
    };

    // ---- key handling ----
    switch (ch) {
        case 27: // Esc — cancel without saving
            g_lang = langOnOpen_;   // revert a live language preview
            settingsPage_ = false;
            curs_set(0);
            clear();
            return;
        case '\t':
        case KEY_DOWN:
            settingsFocus_ = (settingsFocus_ + 1) % FIELD_COUNT;
            urlCursor_ = (int)draftSettings_.url.size();
            enrollCursor_ = (int)draftSettings_.enroll.size();
            break;
        case KEY_UP:
            settingsFocus_ = (settingsFocus_ + FIELD_COUNT - 1) % FIELD_COUNT;
            urlCursor_ = (int)draftSettings_.url.size();
            enrollCursor_ = (int)draftSettings_.enroll.size();
            break;
        case ' ':
            if (settingsFocus_ == 0) draftSettings_.enabled = !draftSettings_.enabled;
            else if (settingsFocus_ == 2) draftSettings_.insecure = !draftSettings_.insecure;
            else if (settingsFocus_ == 1) insertUrlChar(' ');
            else if (settingsFocus_ == 5) insertEnrollChar(' ');
            else if (settingsFocus_ == 6) {
                draftLang_ = (draftLang_ == Lang::En) ? Lang::ZhHans : Lang::En;
                g_lang = draftLang_;   // live preview; Esc restores, Enter keeps
            }
            else if (settingsFocus_ == 7) draftUiOptions_.hover = !draftUiOptions_.hover;
            else if (settingsFocus_ == 8) draftUiOptions_.charts = !draftUiOptions_.charts;
            else if (settingsFocus_ == 9) draftUiOptions_.tempNaWarn = !draftUiOptions_.tempNaWarn;
            else if (settingsFocus_ == 10) draftUiOptions_.animations = !draftUiOptions_.animations;
            else if (settingsFocus_ == 11) draftUiOptions_.procDashGpu = !draftUiOptions_.procDashGpu;
            else if (settingsFocus_ == 12) draftUiOptions_.procDashContext = !draftUiOptions_.procDashContext;
            else if (settingsFocus_ == 13) draftUiOptions_.procDashIo = !draftUiOptions_.procDashIo;
            else if (settingsFocus_ == 14) draftUiOptions_.procDashNet = !draftUiOptions_.procDashNet;
            else if (settingsFocus_ == 15) draftUiOptions_.procDetailIo = !draftUiOptions_.procDetailIo;
            else if (settingsFocus_ == 16) draftUiOptions_.procDetailNet = !draftUiOptions_.procDetailNet;
            break;
        case '\n':
        case '\r':
#ifdef KEY_ENTER
        case KEY_ENTER:
#endif
            // Hard bounds for the upload interval (1..60 s).
            if (draftSettings_.intervalSec < 1) draftSettings_.intervalSec = 1;
            if (draftSettings_.intervalSec > 60) draftSettings_.intervalSec = 60;
            // Hard bounds for the sampling interval (same rule ConfigManager
            // enforces on sampling.intervalMs).
            if (draftSettings_.sampleIntervalMs < kSampleIntervalMinMs)
                draftSettings_.sampleIntervalMs = kSampleIntervalMinMs;
            if (draftSettings_.sampleIntervalMs > kSampleIntervalMaxMs)
                draftSettings_.sampleIntervalMs = kSampleIntervalMaxMs;
            if (sampleIntervalHandler_) sampleIntervalHandler_(draftSettings_.sampleIntervalMs);
            if (settingsHandler_) settingsHandler_(draftSettings_);
            uiOptions_ = draftUiOptions_;
            if (uiOptionsHandler_) uiOptionsHandler_(draftUiOptions_);
            {
                std::unique_lock<std::mutex> settingsLock(dataMutex_);
                serverSettings_ = draftSettings_;
                settingsLock.unlock();
            }
            g_lang = draftLang_;   // keep the language chosen in this form
            if (languageHandler_) languageHandler_(draftLang_);   // let main persist it
            settingsPage_ = false;
            curs_set(0);
            clear();
            return;
        default:
            if (settingsFocus_ == 1 && ch >= 32 && ch < 127) {
                insertUrlChar((char)ch);
            } else if (settingsFocus_ == 1 && (ch == KEY_BACKSPACE || ch == 127 || ch == 8)) {
                deleteUrlChar();
            } else if (settingsFocus_ == 1 && ch == KEY_LEFT && urlCursor_ > 0) {
                urlCursor_ -= 1;
            } else if (settingsFocus_ == 1 && ch == KEY_RIGHT &&
                       urlCursor_ < (int)draftSettings_.url.size()) {
                urlCursor_ += 1;
            } else if (settingsFocus_ == 1 && ch == KEY_HOME) {
                urlCursor_ = 0;
            } else if (settingsFocus_ == 1 && ch == KEY_END) {
                urlCursor_ = (int)draftSettings_.url.size();
            } else if (settingsFocus_ == 5 && ch >= 32 && ch < 127) {
                insertEnrollChar((char)ch);
            } else if (settingsFocus_ == 5 && (ch == KEY_BACKSPACE || ch == 127 || ch == 8)) {
                deleteEnrollChar();
            } else if (settingsFocus_ == 5 && ch == KEY_LEFT && enrollCursor_ > 0) {
                enrollCursor_ -= 1;
            } else if (settingsFocus_ == 5 && ch == KEY_RIGHT &&
                       enrollCursor_ < (int)draftSettings_.enroll.size()) {
                enrollCursor_ += 1;
            } else if (settingsFocus_ == 5 && ch == KEY_HOME) {
                enrollCursor_ = 0;
            } else if (settingsFocus_ == 5 && ch == KEY_END) {
                enrollCursor_ = (int)draftSettings_.enroll.size();
            } else if (settingsFocus_ == 3 && ch >= '0' && ch <= '9') {
                const int next = draftSettings_.intervalSec * 10 + (ch - '0');
                draftSettings_.intervalSec = (next > 60) ? 60 : next;
            } else if (settingsFocus_ == 3 && (ch == KEY_BACKSPACE || ch == 127 || ch == 8)) {
                draftSettings_.intervalSec /= 10;
            } else if (settingsFocus_ == 4 && ch >= '0' && ch <= '9') {
                const int next = draftSettings_.sampleIntervalMs * 10 + (ch - '0');
                draftSettings_.sampleIntervalMs =
                    (next > kSampleIntervalMaxMs) ? kSampleIntervalMaxMs : next;
            } else if (settingsFocus_ == 4 && (ch == KEY_BACKSPACE || ch == 127 || ch == 8)) {
                draftSettings_.sampleIntervalMs /= 10;
            }
            break;
    }

    // ---- draw full-screen page (no scaling entrance) ----
    // The settings page fills the content area immediately; the sidebar and
    // main frame never resize while opening a page.
    const EntranceFrame entrance = NextEntranceFrame(settingsAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const bool animating = entrance.animating;
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    const int textX = x0 + 3;
    const int textW = (std::max)(1, W - 6);
    const auto rowVisible = [&](int row) {
        return row > y0 && row < y0 + H - 1;
    };
    if (rowVisible(y0 + 1)) {
        wattron(stdscr, A_BOLD);
        mvwprintw(stdscr, y0 + 1, textX, "%s",
                  utf8_truncate(Tr("settings.title"), textW).c_str());
        wattroff(stdscr, A_BOLD);
    }

    // Field rows: [n] label : [ value ] — focused row renders reversed.
    // The label column is padded by display width so CJK labels stay aligned
    // (printf's %-16s counts bytes, which breaks on multi-byte text).
    auto drawField = [&](int idx, int row, const std::string& label, const std::string& value) {
        if (!rowVisible(row)) return;
        const int lx = textX;
        const bool focused = (settingsFocus_ == idx);
        std::string lab = label;
        const int lw = utf8_display_width(lab);
        if (lw < 16) lab.append(16 - lw, ' ');
        else lab = utf8_truncate(lab, 16);
        char buf[256];
        snprintf(buf, sizeof(buf), "[%2d] %s : [ %s ]", idx + 1, lab.c_str(), value.c_str());
        const std::string line = utf8_truncate(buf, textW);
        if (focused) attron(A_REVERSE);
        mvprintw(row, lx, "%s", line.c_str());
        if (focused) attroff(A_REVERSE);
    };

    const bool on = draftSettings_.enabled;
    drawField(0, y0 + 2, Tr("settings.data_upload"), on ? " ON " : " OFF ");

    // URL field: fixed-width window that follows the cursor.
    const int URL_BOX = 40;
    std::string shown = draftSettings_.url;
    int winStart = 0;
    if ((int)shown.size() > URL_BOX) {
        winStart = std::max(0, std::min(urlCursor_ - URL_BOX / 2,
                                       (int)shown.size() - URL_BOX));
    }
    std::string window = shown.substr(winStart, URL_BOX);
    window.resize(URL_BOX, ' ');
    drawField(1, y0 + 3, Tr("settings.server_url"), window);

    drawField(2, y0 + 4, Tr("settings.skip_tls"), draftSettings_.insecure ? " ON " : " OFF ");
    drawField(3, y0 + 5, Tr("settings.interval"),
              std::to_string(draftSettings_.intervalSec) + Tr("settings.bounds"));
    drawField(4, y0 + 6, Tr("settings.sample_interval"),
              std::to_string(draftSettings_.sampleIntervalMs) + Tr("settings.sample_bounds"));
    // Enrollment code: masked in the form. It is a shared secret for the
    // server's first-registration gate, not something to leave on screen.
    {
        std::string masked = draftSettings_.enroll;
        for (char& c : masked) c = '*';
        masked.resize(URL_BOX, ' ');
        drawField(5, y0 + 7, Tr("settings.enroll"), masked);
    }
    drawField(6, y0 + 8, Tr("settings.language"),
              draftLang_ == Lang::ZhHans ? Tr("lang.name.zh") : Tr("lang.name.en"));
    // Saved as ui.language via SetLanguageHandler (main persists it) and read back
    // at startup; TCMT_LANG still takes priority.
    drawField(7, y0 + 9, Tr("settings.hover"),
              draftUiOptions_.hover ? " ON " : " OFF ");
    drawField(8, y0 + 10, Tr("settings.charts"),
              draftUiOptions_.charts ? " ON " : " OFF ");
    drawField(9, y0 + 11, Tr("settings.temp_na_warn"),
              draftUiOptions_.tempNaWarn ? " ON " : " OFF ");
    drawField(10, y0 + 12, Tr("settings.animations"),
              draftUiOptions_.animations ? " ON " : " OFF ");
    drawField(11, y0 + 13, Tr("settings.proc_dash_gpu"),
              draftUiOptions_.procDashGpu ? " ON " : " OFF ");
    drawField(12, y0 + 14, Tr("settings.proc_dash_context"),
              draftUiOptions_.procDashContext ? " ON " : " OFF ");
    drawField(13, y0 + 15, Tr("settings.proc_dash_io"),
              draftUiOptions_.procDashIo ? " ON " : " OFF ");
    drawField(14, y0 + 16, Tr("settings.proc_dash_net"),
              draftUiOptions_.procDashNet ? " ON " : " OFF ");
    drawField(15, y0 + 17, Tr("settings.proc_detail_io"),
              draftUiOptions_.procDetailIo ? " ON " : " OFF ");
    drawField(16, y0 + 18, Tr("settings.proc_detail_net"),
              draftUiOptions_.procDetailNet ? " ON " : " OFF ");

    // Status + hints
    std::string status;
    {
        std::unique_lock<std::mutex> statusLock(dataMutex_);
        // Prefer the live status from the monitor loop (data_ is refreshed
        // every frame); fall back to the last-saved settings value.
        status = !data_.serverStatus.empty() ? data_.serverStatus
            : (serverSettings_.status.empty()
                ? (serverSettings_.enabled ? "starting..." : "disabled")
                : serverSettings_.status);
        statusLock.unlock();
    }
    const std::string statusLine = std::string(" ") + Tr("settings.status") + status;
    if (rowVisible(y0 + 19)) {
        mvwprintw(stdscr, y0 + 19, x0 + 2, "%s",
                  utf8_truncate(statusLine, (std::max)(1, W - 4)).c_str());
    }
    if (rowVisible(y0 + 20)) {
        mvwprintw(stdscr, y0 + 20, x0 + 2, " %s",
                  utf8_truncate(Tr("settings.hint1"), (std::max)(1, W - 4)).c_str());
    }
    if (rowVisible(y0 + 21)) {
        mvwprintw(stdscr, y0 + 21, x0 + 2, " %s",
                  utf8_truncate(Tr("settings.hint2"), (std::max)(1, W - 4)).c_str());
    }
    if (rowVisible(y0 + H - 2)) {
        mvwprintw(stdscr, y0 + H - 2, x0 + 2, " %s",
                  utf8_truncate(Tr("settings.persist"), (std::max)(1, W - 4)).c_str());
    }

    // Place the cursor inside the URL box when it is focused. Never move the
    // cursor to the screen corners — curses treats the bottom-right cell as
    // a wrap trigger and can loop forever trying to reposition (classic
    // freeze: wrefresh -> TransformLine -> _nc_mvcur_sp).
    if (animating) {
        curs_set(0);
    } else if (settingsFocus_ == 1 || settingsFocus_ == 5) {
        curs_set(1);
        const int labelW = 3 + 2 + 16 + 3;   // "[1] " + label + " : "
        const int valuePad = 2;              // "[ "
        const int cursorInBox = std::max(0, std::min(
            settingsFocus_ == 1 ? urlCursor_ - winStart : enrollCursor_, URL_BOX - 1));
        move(y0 + (settingsFocus_ == 1 ? 3 : 7),
             textX + labelW + valuePad + cursorInBox);
    }
}

// Log page — full-screen scrolling log view inside the main TUI on every
// platform (caps_.inlineLogPage). Data comes from the in-process Logger log
// buffer (no IPC, no files); the native log windows are an optional extra.
// ────────────────────────────────────────────────────────────────────────────
// The level the page is showing, spelled out in the header. Without it an
// empty page cannot be told apart from a page whose level gates everything out
// before it ever reaches the buffer (WriteLog returns above the TUI push) —
// which is exactly how this page stayed "mysteriously empty".
static const char* LogLevelName(LogLevel level) {
    switch (level) {
        case LOG_TRACE:    return "trace";
        case LOG_DEBUG:    return "debug";
        case LOG_INFO:     return "info";
        case LOG_WARNING:  return "warning";
        case LOG_ERROR:    return "error";
        case LOG_CRITICAL: return "critical";
        case LOG_FATAL:    return "fatal";
    }
    return "info";
}

void TuiApp::RenderLogPage(int rows, int cols, int ch) {
    if (ch == KEY_UP) { logScrollOffset_++; logFollow_ = false; }
    else if (ch == KEY_DOWN) {
        if (logScrollOffset_ > 0) logScrollOffset_--;
        else logFollow_ = true;
    }
    else if (ch == KEY_PPAGE) { logScrollOffset_ += 10; logFollow_ = false; }
    else if (ch == KEY_NPAGE) {
        logScrollOffset_ = (std::max)(0, logScrollOffset_ - 10);
        if (logScrollOffset_ == 0) logFollow_ = true;
    }
    // Home = oldest entry (top of the buffer); End = newest (follow).
    // Home is deferred until the buffer size is known below.
    else if (ch == KEY_HOME) { logFollow_ = false; logHomePending_ = true; }
    else if (ch == KEY_END)  { logFollow_ = true; logScrollOffset_ = 0; }
    else if (ch == 'f' || ch == 'F') {
        logFollow_ = !logFollow_;
        if (logFollow_) logScrollOffset_ = 0;
    }

    std::vector<std::string> lines;
    if (logBuf_)
        lines = logBuf_->GetRecent(LogBuffer::MAX_LINES);

    erase();

    const int contentX = SidebarReserveFor(cols);
    const int contentW = cols - contentX;
    mvhline(0, contentX, ACS_HLINE, contentW);
    mvhline(rows - 1, contentX, ACS_HLINE, contentW);

    std::string header = std::string(" ") + Tr("log.title") + "    " + Tr("log.lines")
                       + std::to_string(lines.size())
                       + "    " + (logFollow_ ? "[FOLLOW]" : "[SCROLL]")
                       + "    " + Tr("log.level") + " " + LogLevelName(Logger::GetLogLevel())
                       + "    " + upArrow_ + "/" + downArrow_ + " " + Tr("log.hint");
    // (Esc/l back to dashboard and q=quit are listed in the ? help page;
    // they are deliberately not repeated on every log line of the header.)
    wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
    mvwprintw(stdscr, 1, contentX + 1, "%s",
              utf8_truncate(header, contentW - 2).c_str());
    wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);

    int contentRows = rows - 3;
    int total = static_cast<int>(lines.size());

    // HOME parks at the oldest line once the buffer size is known.
    if (logHomePending_) {
        logHomePending_ = false;
        logScrollOffset_ = (std::max)(0, total - contentRows);
    }

    int start = 0;
    if (logFollow_) {
        start = (std::max)(0, total - contentRows);
    } else {
        start = (std::max)(0, total - logScrollOffset_ - contentRows);
    }

    if (total == 0) {
        mvwprintw(stdscr, 2, contentX + 2, "%s",
                  utf8_truncate(Tr("log.empty"), contentW - 4).c_str());
    }

    for (int r = 0; r < contentRows; ++r) {
        int idx = start + r;
        if (idx >= total) break;
        const std::string& entry = lines[idx];

        // Severity comes from the level tag parsed at its fixed position
        // ("[ts][LEVEL] msg"), never from substring search over the whole
        // line: CRITICAL/FATAL must read as errors, INFO stays in the
        // default foreground, and message text quoting a level word cannot
        // recolor an entry.
        std::string lvl;
        size_t c1 = entry.find(']');
        size_t o2 = (c1 != std::string::npos) ? entry.find('[', c1 + 1) : std::string::npos;
        size_t c2 = (o2 != std::string::npos) ? entry.find(']', o2 + 1) : std::string::npos;
        if (c2 != std::string::npos) lvl = entry.substr(o2 + 1, c2 - o2 - 1);

        int color = -1;
        if (lvl == "ERROR" || lvl == "CRITICAL" || lvl == "FATAL") color = 4;
        else if (lvl == "WARN" || lvl == "WARNING") color = 3;
        else if (lvl == "DEBUG" || lvl == "TRACE") color = 6;

        std::string disp = utf8_truncate(entry, contentW - 3);
        if (color >= 0) wattron(stdscr, SeverityAttr(color));
        mvwprintw(stdscr, 2 + r, contentX + 1, "%s", disp.c_str());
        if (color >= 0) wattroff(stdscr, SeverityAttr(color));
    }
}

// Help page — full-screen key reference (press ?). Every key listed here is
// gated exactly like the header hints (caps_ + wired handlers), so the page
// never advertises a dead key. It is a modal like Settings: Esc, q or ?
// close it — q inside help does NOT quit the app.
void TuiApp::RenderHelpPage(int rows, int cols, int ch) {
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == '?' || ch == ' ') {
        helpPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    const int contentX = SidebarReserveFor(cols);
    const int contentW = cols - contentX;
    const int W = std::min(74, contentW - 6);
    const int H = rows - 4;
    const int x0 = contentX + std::max(1, (contentW - W) / 2);
    const int y0 = 2;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    mvwprintw(stdscr, y0, x0 + 3, " Key Bindings ");

    int y = y0 + 1;
    auto group = [&](const std::string& heading,
                     const std::vector<std::pair<std::string, std::string>>& items) {
        if (y >= y0 + H - 2) return;
        wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(heading, W - 4).c_str());
        wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
        for (const auto& item : items) {
            if (y >= y0 + H - 2) return;
            char line[160];
            snprintf(line, sizeof(line), "%-17s %s", item.first.c_str(), item.second.c_str());
            mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(line, W - 4).c_str());
        }
    };

    // Same gating as the header hints: only list what this build supports.
    std::vector<std::pair<std::string, std::string>> common, dash, logpage;
    common.push_back({"S", Tr("help.server_push")});
    if (caps_.inlineLogPage)
        common.push_back({"L", Tr("help.switch_log")});
    if (updateRequestHandler_)
        common.push_back({"U", Tr("help.check_update")});
    common.push_back({"Esc / Space", Tr("help.back")});
    common.push_back({"?", Tr("help.close")});
    common.push_back({"q", Tr("help.quit")});

    dash.push_back({"Tab / Shift+Tab", Tr("help.panel_focus")});
    dash.push_back({"Space / Enter", Tr("help.cpu_details")});
    dash.push_back({upArrow_ + " / " + downArrow_, Tr("help.select_row")});
    dash.push_back({"c", Tr("help.conn_list")});
    dash.push_back({"/", Tr("help.process_filter")});
    dash.push_back({"Mouse", Tr("help.mouse")});

    if (caps_.inlineLogPage) {
        logpage.push_back({upArrow_ + " / " + downArrow_, Tr("help.scroll_line")});
        logpage.push_back({"PgUp / PgDn", Tr("help.scroll_page")});
        logpage.push_back({"Home", Tr("help.oldest")});
        logpage.push_back({"End", Tr("help.newest")});
        logpage.push_back({"f", Tr("help.follow")});
        logpage.push_back({"Esc / L", Tr("help.back_dash")});
    }

    group(Tr("help.group.common"), common);
    group(Tr("help.group.dashboard"), dash);
    if (!logpage.empty()) group(Tr("help.group.log"), logpage);

    // Settings keys are hinted inline on that page; one summary line here.
    // Over budget it folds onto another line instead of being chopped: the
    // English hint is longer than this box on narrow terminals, and a cut
    // mid-word — or mid-CJK — is exactly the mess this page should not have.
    {
        std::vector<std::string> words;
        std::istringstream iss(Tr("help.settings_hint"));
        std::string word;
        while (iss >> word) words.push_back(word);
        for (const std::string& ln : WrapFields(words, W - 4)) {
            if (y >= y0 + H - 2) break;
            mvwprintw(stdscr, y++, x0 + 2, "%s", ln.c_str());
        }
    }
}

// Connections list overlay — 'c' on the dashboard. The compact bottom chip
// shows the aggregate; this expands into one row per live client. Client
// rows come from the per-connection type vector the monitor loop fills;
// per-client connect times are not collected yet (see docs/session.md).
void TuiApp::RenderConnectionsList(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || isEnter) {
        connListPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    const int contentX = SidebarReserveFor(cols);
    const int contentW = cols - contentX;
    const int W = std::min(64, contentW - 8);
    const int H = 16;
    const int x0 = contentX + std::max(1, (contentW - W) / 2);
    const int y0 = std::max(1, (rows - H) / 2);

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    mvwprintw(stdscr, y0, x0 + 3, " %s ",
              utf8_truncate(Tr("conn.title"), W - 6).c_str());

    char line[192];
    int y = y0 + 2;
    if (data.connectionCount <= 0) {
        mvwprintw(stdscr, y++, x0 + 2, "  %s",
                  utf8_truncate(Tr("conn.empty"), W - 6).c_str());
    } else {
        snprintf(line, sizeof(line), Tr("conn.count"),
                 data.connectionCount, data.connectionCount == 1 ? "" : "s");
        mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(line, W - 4).c_str());
        int n = 1;
        for (uint8_t t : data.clientTypes) {
            const char* name = (t == 1) ? "Avalonia" : (t == 2) ? "MCP" : "unknown";
            snprintf(line, sizeof(line), "  #%-3d %s", n++, name);
            mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(line, W - 4).c_str());
            if (y >= y0 + H - 4) break;   // keep room for the push line
        }
        if (data.httpClientCount > 0) {
            snprintf(line, sizeof(line), "  #%-3d Web (local HTTP) x%d", n, data.httpClientCount);
            mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(line, W - 4).c_str());
        }
        if (!data.connectionSince.empty()) {
            snprintf(line, sizeof(line), "%s%s", Tr("conn.since"), data.connectionSince.c_str());
            mvwprintw(stdscr, y++, x0 + 2, "%s", utf8_truncate(line, W - 4).c_str());
        }
        if (y < y0 + H - 3) y++;
    }

    // Server push line — same severity coloring as the bottom status row.
    std::string pushStr;
    int color = -1;
    if (!data.serverPushEnabled) {
        pushStr = Tr("push.disabled");
    } else if (data.serverStatus.rfind("blocked", 0) == 0) {
        // Server refused registration (revoked device / bad enrollment code).
        // No "last upload" suffix: there is nothing to report.
        color = 4;
        pushStr = Tr("push.blocked");
    } else {
        std::string age = Tr("push.never");
        if (data.lastPushMs > 0) {
            int64_t sec = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()
                - data.lastPushMs / 1000;
            age = std::to_string((std::max)(int64_t(0), sec)) + Tr("push.ago");
        }
        const bool err = data.serverStatus.rfind("error", 0) == 0;
        const bool connecting = data.serverStatus.rfind("connecting", 0) == 0;
        color = err ? 4 : (connecting ? 3 : 2);
        pushStr = Tr("push.prefix") + data.serverStatus + Tr("push.last") + age + Tr("push.last_close");
    }
    const chtype statusAttr = color >= 0
        ? (color == 4 ? SeverityAttr(color) : COLOR_PAIR(color)) : 0;
    if (color >= 0) wattron(stdscr, statusAttr);
    mvwprintw(stdscr, y, x0 + 2, "%s", utf8_truncate(pushStr, W - 4).c_str());
    if (color >= 0) wattroff(stdscr, statusAttr);

    mvwprintw(stdscr, y0 + H - 2, x0 + 2, " %s ",
              utf8_truncate(Tr("conn.close"), W - 6).c_str());
}

// CPU detail overlay — Space while the CPU panel holds focus, or a
// double-click on that panel. Carries the numbers the dashboard panel has no
// room for (cluster frequencies, base clock, per-cluster temperatures) plus a
// per-core table where the platform collects one. macOS reports cluster
// frequencies only, so the table there says so instead of showing zeros.
void TuiApp::RenderCpuDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        cpuPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    // Cores covered by any of the three samples: usage (macOS), frequency
    // (macOS IOReport), and temp/freq (Linux/Windows).
    const int count = (std::min)(
        (std::max)({(std::max)(static_cast<int>(data.perCoreCount),
                               static_cast<int>(data.perCoreUsageCount)),
                    static_cast<int>(data.perCoreFreqCount)}),
        16);
    // Edge to edge like the other overlays. The per-core bars below take the
    // width left after the label and the value column, so extra columns turn
    // into a longer bar rather than blank space.
    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " CPU Details ");
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    auto emit = [&](const std::string& s) {
        if (y >= y0 + H - 2) return;
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
    };
    char buf[192];

    if (!data.cpuName.empty()) emit("Name: " + data.cpuName);

    if (data.performanceCores > 0 || data.efficiencyCores > 0) {
        snprintf(buf, sizeof(buf), "Cores: %d (P %d / E %d)",
                 data.physicalCores, data.performanceCores, data.efficiencyCores);
    } else {
        snprintf(buf, sizeof(buf), "Cores: %d", data.physicalCores);
    }
    emit(buf);

    snprintf(buf, sizeof(buf), "Usage: %.1f%%", data.cpuUsage);
    emit(buf);

    if (uiOptions_.charts) {
        const double colSec = (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0;
        y = DrawPercentChart(x0 + 3, y, W - 6, H >= 30 ? 6 : 4, y0 + H - 2,
                             data.cpuUsageHistory, 6, colSec);
        if (y < y0 + H - 2) y++;
    }

    if (data.pCoreFreq > 0 || data.eCoreFreq > 0) {
        std::string f = "Freq:";
        if (data.pCoreFreq > 0) {
            snprintf(buf, sizeof(buf), " P %.0f", data.pCoreFreq);
            f += buf;
            if (data.pCoreMaxFreq > 0) {
                snprintf(buf, sizeof(buf), "/%.0f", data.pCoreMaxFreq);
                f += buf;
            }
            f += " MHz";
        }
        if (data.eCoreFreq > 0) {
            snprintf(buf, sizeof(buf), "   E %.0f", data.eCoreFreq);
            f += buf;
            if (data.eCoreMaxFreq > 0) {
                snprintf(buf, sizeof(buf), "/%.0f", data.eCoreMaxFreq);
                f += buf;
            }
            f += " MHz";
        }
        emit(f);
    }
    if (data.cpuBaseFreq > 0) {
        snprintf(buf, sizeof(buf), "Base: %.0f MHz", data.cpuBaseFreq);
        emit(buf);
    }
#if !defined(TCMT_MACOS)
    // macOS cluster "temperatures" come from SMC sensor names that do not map
    // reliably to CPU clusters, so this overlay keeps them out on that
    // platform instead of printing a number that invites the wrong reading.
    {
        std::string t = "Temp:";
        if (HasScalarTemperature(data.cpuTemp)) {
            snprintf(buf, sizeof(buf), " CPU %.1f C", data.cpuTemp);
            t += buf;
        }
        if (HasScalarTemperature(data.cpuPcoreTemp)) {
            snprintf(buf, sizeof(buf), "   P %.1f C", data.cpuPcoreTemp);
            t += buf;
        }
        if (HasScalarTemperature(data.cpuEcoreTemp)) {
            snprintf(buf, sizeof(buf), "   E %.1f C", data.cpuEcoreTemp);
            t += buf;
        }
        if (t != "Temp:") emit(t);
    }
#endif

    // Motherboard fans from the Super I/O (Windows). Each line is one
    // tachometer input; the board decides what is plugged into it.
    for (const auto& f : data.fans) {
        if (f.second <= 0) continue;
        snprintf(buf, sizeof(buf), "%s: %d RPM", f.first.c_str(), f.second);
        emit(buf);
    }

    if (count <= 0) {
        emit("");
        emit(Tr("cpu.no_percore"));
    } else {
        y++;   // blank line between the summary and the chart
        const int tableY = y;
        // Core label (P0.. / E0.. when the platform's numbering is known),
        // a usage bar, then the percentage and the core's frequency.
        // Per-core die temperature, when the platform exposes it (Windows MSR,
        // Linux hwmon). Reserved only if there is something to show.
        bool anyPerCoreTemp = false;
        for (int i = 0; i < count; ++i) {
            if (data.perCoreTemp[i] > 0) { anyPerCoreTemp = true; break; }
        }
        const int barX = x0 + 8;
        const int barW = (std::max)(10, W - 24 - (anyPerCoreTemp ? 6 : 0));
        // Windows reports the type of each physical core, and hybrid parts
        // interleave them; macOS only guarantees P cores first, so that case
        // still numbers by index.
        bool anyECore = false;
        for (int i = 0; i < count; ++i) {
            if (data.perCoreIsE[i]) { anyECore = true; break; }
        }
        std::vector<std::string> coreLabels(static_cast<size_t>(count));
        {
            int p = 0, e = 0;
            for (int i = 0; i < count; ++i) {
                char lb[8];
                if (data.perCorePEKnown && anyECore) {
                    if (data.perCoreIsE[i]) snprintf(lb, sizeof(lb), "E%d", e++);
                    else snprintf(lb, sizeof(lb), "P%d", p++);
                } else if (data.perCorePEKnown && data.performanceCores > 0) {
                    if (i < data.performanceCores) snprintf(lb, sizeof(lb), "P%d", i);
                    else snprintf(lb, sizeof(lb), "E%d", i - data.performanceCores);
                } else {
                    snprintf(lb, sizeof(lb), "C%02d", i);
                }
                coreLabels[i] = lb;
            }
        }

        mvwprintw(stdscr, tableY, x0 + 3, "%s", "Core   Usage");
        for (int i = 0; i < count; ++i) {
            const int ty = tableY + 1 + i;
            if (ty >= y0 + H - 2) break;

            mvwprintw(stdscr, ty, x0 + 3, "%-4s", coreLabels[i].c_str());

            const double rawPct = static_cast<double>(data.perCoreUsage[i]);
            const bool usageKnown = rawPct >= 0.0;
            double pct = usageKnown ? rawPct : 0.0;
            if (pct > 100) pct = 100;
            const int nFill = static_cast<int>(pct * barW / 100.0);
            const int sev = HighIsWorsePair(pct, kUsageWarn, kUsageCrit);
            int bx = barX;
            if (sev >= 0) wattron(stdscr, SeverityAttr(sev));
            for (int k = 0; k < nFill; ++k) mvwaddstr(stdscr, ty, bx++, barFill_.c_str());
            if (sev >= 0) wattroff(stdscr, SeverityAttr(sev));
            wattron(stdscr, A_DIM);
            for (; bx < barX + barW; ++bx) mvwaddstr(stdscr, ty, bx, barTrack_.c_str());
            wattroff(stdscr, A_DIM);

            char val[48];
            if (!usageKnown) {
                if (data.perCoreFreq[i] > 0)
                    snprintf(val, sizeof(val), "    --  %5.0fM",
                             static_cast<double>(data.perCoreFreq[i]));
                else
                    snprintf(val, sizeof(val), "    --      -");
            } else if (data.perCoreFreq[i] > 0) {
                snprintf(val, sizeof(val), " %5.1f%% %5.0fM", pct,
                         static_cast<double>(data.perCoreFreq[i]));
            } else {
                snprintf(val, sizeof(val), " %5.1f%%     -", pct);
            }
            if (anyPerCoreTemp) {
                char tb[12];
                if (data.perCoreTemp[i] > 0)
                    snprintf(tb, sizeof(tb), " %3.0fC", static_cast<double>(data.perCoreTemp[i]));
                else
                    snprintf(tb, sizeof(tb), "    -");
                strncat(val, tb, sizeof(val) - strlen(val) - 1);
            }
            mvwprintw(stdscr, ty, barX + barW, "%s", val);
        }
    }

    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(Tr("details.close"), W - 6).c_str());
}

// GPU detail overlay — the same gestures as the CPU one. macOS adds the GPU
// core count and has no VRAM reading at all: on Apple Silicon the memory
// figure would be a slice of system RAM, so it stays off the screen instead
// of being labelled "VRAM".
void TuiApp::RenderGpuDetails(int rows, int cols, int ch) {
    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    // Left / Right walk the GPU list. The index lives on the TUI side because
    // TuiData is rebuilt by the producer every frame.
    if (ch == KEY_LEFT || ch == KEY_RIGHT) {
        const int n = static_cast<int>(data.gpus.size());
        if (n > 1) {
            gpuIndex_ = (GpuIndexFor(data) + ((ch == KEY_RIGHT) ? 1 : -1) + n) % n;
        }
    }

    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        gpuPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " GPU Details ");
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    auto emit = [&](const std::string& s) {
        if (y >= y0 + H - 2) return;
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
    };
    char buf[128];

    const TuiData::GpuEntry* g = CurrentGpu(data);
    const bool multi = data.gpus.size() > 1;
    if (multi) {
        snprintf(buf, sizeof(buf), "GPU %d/%d", GpuIndexFor(data) + 1,
                 static_cast<int>(data.gpus.size()));
        emit(buf);
    }

    const std::string name = g ? g->name : data.gpuName;
    const bool isNvidia = name.find("NVIDIA") != std::string::npos;
    if (!name.empty()) emit("Name: " + name);
    if (g && !g->driver.empty()) {
        // nvidia-smi calls this number KMD Version; same string, and only
        // spelled out for NVIDIA cards.
        emit((isNvidia && !g->cudaVersion.empty() ? "Driver (KMD): " : "Driver: ")
             + g->driver);
    }
    if (g && !g->cudaVersion.empty()) emit("CUDA UMD: " + g->cudaVersion);
    const int coreCount = g ? g->coreCount : data.gpuCoreCount;
    if (coreCount > 0) {
        // NVIDIA calls them CUDA cores; "GPU cores" is only right for the
        // Apple/AMD/Intel side.
        snprintf(buf, sizeof(buf), "%s: %d",
                 isNvidia ? "CUDA cores" : "GPU cores", coreCount);
        emit(buf);
    }

    const double usage = g ? g->usage : data.gpuUsage;
    {
        char val[32];
        snprintf(val, sizeof(val), "%.1f%%", usage);
        DrawUsageBarRow(stdscr, y, x0 + 1, W - 2, "Use:", usage, val);
        y++;
    }

    if (uiOptions_.charts) {
        TuiData::UsageHistory empty;
        const int gi = GpuIndexFor(data);
        const auto& uh = (gi >= 0 && gi < static_cast<int>(data.gpuUsageHistory.size()))
            ? data.gpuUsageHistory[static_cast<size_t>(gi)] : empty;
        const double colSec = (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0;
        y = DrawPercentChart(x0 + 3, y, W - 6, H >= 30 ? 6 : 4, y0 + H - 2,
                             uh, 6, colSec);
        if (y < y0 + H - 2) y++;
    }

    // Per-card readings first; the aggregate scalars are the fallback so a
    // single-GPU machine still shows temperature/power even when the backend
    // only has the system-level value.
    const bool perCardValid = g && HasScalarTemperature(g->temperature);
    const double aggregateTemp = HasScalarTemperature(data.gpuTemp)
        ? data.gpuTemp : std::numeric_limits<double>::quiet_NaN();
    const double tempC = perCardValid ? g->temperature
                        : (multi ? std::numeric_limits<double>::quiet_NaN() : aggregateTemp);
    if (HasScalarTemperature(tempC)) {
        snprintf(buf, sizeof(buf), "Temp: %.0f C", tempC);
        emit(buf);
    }

    const double curClock = (g && g->clockMhz > 0) ? g->clockMhz : data.gpuFreq;
    const int maxClock = (g && g->maxClock > 0)
        ? g->maxClock : static_cast<int>(data.gpuMaxFreq);
    if (curClock > 0) {
        if (maxClock > 0 && maxClock != static_cast<int>(curClock)) {
            snprintf(buf, sizeof(buf), "Freq: %d/%d MHz",
                     static_cast<int>(curClock), maxClock);
        } else {
            snprintf(buf, sizeof(buf), "Freq: %d MHz", static_cast<int>(curClock));
        }
        emit(buf);
    }
    if (g && g->memClockMhz > 0) {
        snprintf(buf, sizeof(buf), "Mem clk: %d MHz", g->memClockMhz);
        emit(buf);
    }

    // A card that reports 0 W while power-gated is a valid reading; only a
    // failed query keeps -1 and falls back to the system-level value.
    double powerMw = (g && g->powerMw >= 0) ? g->powerMw : -1.0;
    if (powerMw < 0 && !multi && data.gpuPower > 0) powerMw = data.gpuPower;
    const bool haveLimit = g && g->powerLimitMw > 0.0;
    if (powerMw >= 0) {
        if (haveLimit) {
            snprintf(buf, sizeof(buf), "Power: %.1f / %.0f W",
                     powerMw / 1000.0, g->powerLimitMw / 1000.0);
        } else {
            snprintf(buf, sizeof(buf), "Power: %.1f W", powerMw / 1000.0);
        }
        emit(buf);
    } else if (haveLimit) {
        // The card exposes a limit but no draw sensor (common on laptop
        // dGPUs); nvidia-smi prints N/A for the same reason.
        snprintf(buf, sizeof(buf), "Power: N/A / %.0f W", g->powerLimitMw / 1000.0);
        emit(buf);
    }

    // Per-fan readings when the driver gives them: NVML's RPM query and NVAPI
    // both report each fan, so two-fan cards are not collapsed into one %.
    if (!data.gpuFans.empty()) {
        std::string fans;
        for (const auto& gf : data.gpuFans) {
            if (!fans.empty()) fans += "   ";
            char one[40];
            snprintf(one, sizeof(one), "Fan#%u %d %s", gf.index, gf.speedRpm,
                     gf.isRpm ? "RPM" : "%");
            fans += one;
        }
        emit(fans);
    } else if (g && g->fanPercent >= 0) {
        if (g->fanCount > 1) {
            snprintf(buf, sizeof(buf), "Fan: %d%%  (%d fans)", g->fanPercent, g->fanCount);
        } else {
            snprintf(buf, sizeof(buf), "Fan: %d%%", g->fanPercent);
        }
        emit(buf);
    }

    // Discrete GPUs only. Under unified memory this figure is system RAM and
    // reads as VRAM, so it is not shown at all.
    const bool unified = g ? g->unified : data.gpuUnified;
    const uint64_t mem = g ? g->memory : data.gpuMemory;
    const double memPct = g ? g->memoryPercent : data.gpuMemoryPercent;
    if (!unified && mem > 0 && memPct > 1) {
        const uint64_t used = static_cast<uint64_t>(mem * memPct / 100.0);
        emit("VRAM: " + FormatSize(used) + " / " + FormatSize(mem));
    }

    if (g && g->pcieGen > 0 && g->pcieWidth > 0) {
        // The negotiated link drops to x1/x2 while the card idles, so the
        // capability is shown next to it; "Gen4 x2" alone reads like a fault.
        if (g->maxPcieWidth > g->pcieWidth || g->maxPcieGen > g->pcieGen) {
            snprintf(buf, sizeof(buf), "PCIe: Gen%u x%u  (max Gen%u x%u)",
                     g->pcieGen, g->pcieWidth,
                     g->maxPcieGen > 0 ? g->maxPcieGen : g->pcieGen,
                     g->maxPcieWidth);
        } else {
            snprintf(buf, sizeof(buf), "PCIe: Gen%u x%u", g->pcieGen, g->pcieWidth);
        }
        emit(buf);
    }
    if (g && !g->serial.empty()) emit("Serial: " + g->serial);
    if (g && !g->vbios.empty()) emit("VBIOS: " + g->vbios);

    {
        std::string hint = Tr("details.close");
        if (multi) { hint += "   "; hint += Tr("details.gpu_switch"); }
        mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
                  utf8_truncate(hint, W - 6).c_str());
    }
}

// RAM detail overlay — the Memory panel had no page of its own, so the usage
// curve and the memory breakdown were only visible as four dashboard rows.
void TuiApp::RenderMemoryDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        memoryPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, "%s", Tr("details.ram"));
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    auto emit = [&](const std::string& s) {
        if (y >= y0 + H - 2) return;
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
    };

    const double memPct = (data.totalMemory > 0)
        ? 100.0 * static_cast<double>(data.usedMemory) / static_cast<double>(data.totalMemory)
        : 0.0;
    const std::string usedStr = FormatSize(data.usedMemory);
    const std::string totalStr = FormatSize(data.totalMemory);
    DrawUsageBarRow(stdscr, y, x0 + 1, W - 2, Tr("mem.used"), memPct,
                    usedStr + " / " + totalStr);
    y++;

    if (uiOptions_.charts) {
        const double colSec = (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0;
        y = DrawPercentChart(x0 + 3, y, W - 6, H >= 30 ? 6 : 4, y0 + H - 2,
                             data.memUsageHistory, 6, colSec);
        if (y < y0 + H - 2) y++;
    }

    DrawLabeledValue(stdscr, y, x0 + 1, W - 2, Tr("mem.total"), totalStr);
    y++;
    if (y < y0 + H - 2) {
        DrawLabeledValue(stdscr, y, x0 + 1, W - 2, Tr("mem.avail"),
                         FormatSize(data.availableMemory));
        y++;
    }
    if (data.compressedMemory > 0 && y < y0 + H - 2) {
        DrawLabeledValue(stdscr, y, x0 + 1, W - 2, Tr("mem.compressed"),
                         FormatSize(data.compressedMemory));
        y++;
    }
    if (data.swapTotal > 0 && y < y0 + H - 2) {
        DrawLabeledValue(stdscr, y, x0 + 1, W - 2, Tr("mem.swap"),
                         FormatSize(data.swapUsed) + " / " + FormatSize(data.swapTotal));
        y++;
    }

    if (data.ramSpeed > 0) {
        std::string ramStr = std::string(data.ramType) + "-" + std::to_string(data.ramSpeed);
        if (data.ramSlotsTotal > 0) {
            ramStr += "   " + std::to_string(data.ramSlotsUsed) + "/" +
                      std::to_string(data.ramSlotsTotal) + " slots";
        }
        emit(ramStr);
    } else if (data.ramSlotsTotal > 0) {
        emit(std::to_string(data.ramSlotsUsed) + "/" +
             std::to_string(data.ramSlotsTotal) + " slots");
    }

    // Keep one empty row above the footer even when the content ran long;
    // a process row touching "Esc / 空格关闭" reads as a single block.
    mvwhline(stdscr, y0 + H - 3, x0 + 1, ' ', W - 2);
    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(Tr("details.close"), W - 6).c_str());
}

// Disk detail overlay — Space on the Disks panel, or a double-click on it.
// Volumes get a usage bar, free space and mount point; physical devices add
// health/thermal numbers and their SMART attributes where the platform
// exposes them. Content is clipped to the frame, so a machine with many
// volumes shows the first ones rather than overflowing.
void TuiApp::RenderDiskDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        diskPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    const int nPhys = static_cast<int>(data.physicalDisks.size());
    if (nPhys > 0) {
        if (diskDetailIndex_ < 0) diskDetailIndex_ = 0;
        if (diskDetailIndex_ >= nPhys) diskDetailIndex_ = nPhys - 1;
        if (ch == KEY_UP || ch == KEY_PPAGE) {
            if (diskDetailIndex_ > 0) --diskDetailIndex_;
        } else if (ch == KEY_DOWN || ch == KEY_NPAGE) {
            if (diskDetailIndex_ + 1 < nPhys) ++diskDetailIndex_;
        }
    }

    // Edge to edge, like the main frame: model names and the SMART grid are
    // the content, and any margin here just hides columns that already fit.
    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " Disk Details ");
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    const int bottom = y0 + H - 3;   // last usable content row (hint below it)

    // Reserve a bottom band for the selected disk's throughput chart before
    // anything else is laid out: volume rows, volume charts and the SMART grid
    // must never push it off the page.
    bool showThroughput = false;
    int throughputTop = bottom;
    if (nPhys > 0 && diskDetailIndex_ < static_cast<int>(data.diskHistory.size()) &&
        data.diskHistory[static_cast<size_t>(diskDetailIndex_)].len >= 2) {
        constexpr int kThroughRows = 2;
        constexpr int kThroughBlockH = 1 + 1 + 2 * (kThroughRows + 2);
        if (bottom - y >= kThroughBlockH + 6) {
            showThroughput = true;
            throughputTop = bottom - kThroughBlockH;
        }
    }
    const int contentBottom = showThroughput ? throughputTop : bottom;

    auto section = [&](const char* title) {
        if (y >= contentBottom) return;
        wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, y++, x0 + 3, "%s", title);
        wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
    };

    // Which physical disk each drive letter lives on, so a volume row is not a
    // free-floating letter. Windows fills this with the disk scan.
    std::map<char, int> letterDisk;
    for (const auto& pd : data.physicalDisks)
        for (char l : pd.driveLetters) letterDisk[l] = pd.index;

    // Capacity history: one chart per volume. On a wide terminal it becomes a
    // right-hand column beside the volume list so the page does not spend its
    // width on two short stacks; on a narrow one it falls back under the list.
    const int nVol = (std::min)(3, static_cast<int>(data.disks.size()));
    // One chart column needs at least 20 cells (9-cell value axis + 4-cell
    // minimum plot + gaps). Below that the columns would run past the frame
    // edge, so drop the capacity band until the frame is wide enough.
    bool capReady = !data.disks.empty() && uiOptions_.charts &&
                    data.diskUsageHistory.size() >= data.disks.size() &&
                    W - 6 >= 20 * nVol;
    if (capReady) {
        bool anyHistory = false;
        for (int k = 0; k < nVol; ++k) {
            if (data.diskUsageHistory[static_cast<size_t>(k)].len >= 2) {
                anyHistory = true;
                break;
            }
        }
        capReady = anyHistory;
    }
    // Reserve the whole ring so the column edge does not move while the
    // history fills up.
    const int capPerCol = (std::max)(20, (std::min)(
        (W - 6) / (std::max)(1, nVol), TuiData::NET_HISTORY_MAX + 6));
    const int capW = capPerCol * nVol;
    // Keep the two columns together: pinning the chart to the right edge
    // leaves a dead gap on very wide terminals. Measure the widest volume row
    // and start the chart three columns after it, so the blank between the
    // columns is a gutter instead of a canyon.
    int naturalVolW = 0;
    for (const auto& d : data.disks) {
        const double upct =
            d.totalSize > 0 ? 100.0 * d.usedSpace / d.totalSize : 0.0;
        const std::string label = d.label.empty() ? d.mountPoint : d.label;
        char head[256];
        snprintf(head, sizeof(head), "%s   %s   %.0f%%   %s / %s   free %s",
                 label.c_str(), d.fileSystem.c_str(), upct,
                 FormatSize(d.usedSpace).c_str(), FormatSize(d.totalSize).c_str(),
                 FormatSize(d.totalSize > d.usedSpace ? d.totalSize - d.usedSpace : 0).c_str());
        std::string headStr = head;
        if (d.letter) {
            const auto it = letterDisk.find(d.letter);
            if (it != letterDisk.end())
                headStr += "   [Disk " + std::to_string(it->second) + "]";
        }
        naturalVolW = (std::max)(naturalVolW, utf8_display_width(headStr));
        naturalVolW = (std::max)(naturalVolW, 26 + utf8_display_width(d.mountPoint));
    }
    naturalVolW = (std::min)(72, (std::max)(54, naturalVolW));
    const int sideVolW = (std::min)(naturalVolW, W - 6 - capW - 3);
    const bool capSide = capReady && sideVolW >= 54;
    const int capX = capSide ? x0 + 3 + sideVolW + 3 : x0 + 3;
    const int volW = capSide ? sideVolW : W - 6;

    const double colSec =
        (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0;
    auto drawCapacity = [&](int top) {
        if (top + 3 >= contentBottom) return top;
        wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, top, capX, "%s", Tr("disk.usage"));
        wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
        const int labelY = top + 1;
        const int chartY = top + 2;
        const int chartRows = (std::min)(4, contentBottom - chartY - 1);
        if (chartRows < 2) return labelY;
        int chartEnd = chartY;
        for (int k = 0; k < nVol; ++k) {
            const auto& d = data.disks[static_cast<size_t>(k)];
            const auto& h = data.diskUsageHistory[static_cast<size_t>(k)];
            const int cx = capX + k * capPerCol;
            const double pct = d.totalSize > 0
                ? 100.0 * static_cast<double>(d.usedSpace) /
                      static_cast<double>(d.totalSize)
                : 0.0;
            char label[160];
            snprintf(label, sizeof(label), "%s%s  %.0f%%",
                     d.letter ? (std::string(1, d.letter) + ": ").c_str() : "",
                     (d.label.empty() ? d.mountPoint : d.label).c_str(), pct);
            mvwprintw(stdscr, labelY, cx, "%s",
                      utf8_truncate(label, capPerCol - 2).c_str());
            if (h.len >= 2) {
                chartEnd = (std::max)(chartEnd,
                    DrawPercentChart(cx, chartY, capPerCol - 1, chartRows, contentBottom, h, 6, colSec));
            }
        }
        return chartEnd;
    };

    int capTop = -1;
    if (!data.disks.empty()) {
        const int volTop = y;
        section(Tr("panel.volumes"));
        for (const auto& d : data.disks) {
            if (y + 1 >= contentBottom) break;
            const double upct =
                d.totalSize > 0 ? 100.0 * d.usedSpace / d.totalSize : 0.0;
            const std::string used = FormatSize(d.usedSpace);
            const std::string total = FormatSize(d.totalSize);
            const std::string free =
                FormatSize(d.totalSize > d.usedSpace ? d.totalSize - d.usedSpace : 0);
            const std::string label = d.label.empty() ? d.mountPoint : d.label;
            char head[256];
            snprintf(head, sizeof(head), "%s   %s   %.0f%%   %s / %s   free %s",
                     label.c_str(), d.fileSystem.c_str(), upct,
                     used.c_str(), total.c_str(), free.c_str());
            std::string headStr = head;
            if (d.letter) {
                const auto it = letterDisk.find(d.letter);
                if (it != letterDisk.end())
                    headStr += "   [Disk " + std::to_string(it->second) + "]";
            }
            mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(headStr, volW).c_str());

            const int barW = 24;
            double p = upct < 0 ? 0 : (upct > 100 ? 100 : upct);
            const int nFill = static_cast<int>(p * barW / 100.0);
            const int sev = HighIsWorsePair(p, kUsageWarn, kUsageCrit);
            int bx = x0 + 3;
            if (sev >= 0) wattron(stdscr, SeverityAttr(sev));
            for (int k = 0; k < nFill; ++k) mvwaddstr(stdscr, y, bx++, barFill_.c_str());
            if (sev >= 0) wattroff(stdscr, SeverityAttr(sev));
            wattron(stdscr, A_DIM);
            for (; bx < x0 + 3 + barW; ++bx) mvwaddstr(stdscr, y, bx, barTrack_.c_str());
            mvwprintw(stdscr, y, x0 + 3 + barW + 2, "%s",
                      utf8_truncate(d.mountPoint, (std::max)(0, volW - barW - 2)).c_str());
            wattroff(stdscr, A_DIM);
            y++;
        }
        if (y < contentBottom) y++;
        if (capSide) capTop = volTop;
    }

    // Draw the volume charts only when they leave enough rows for the selected
    // disk block below (section, model, stats, meta, rates, grid header). A
    // side column costs no rows and is always allowed.
    const int minDiskBlock = data.physicalDisks.empty() ? 0 : 6;
    if (capReady && (capSide || contentBottom - y >= 5 + minDiskBlock)) {
        const int end = drawCapacity(capSide ? capTop : y);
        y = (std::max)(y, end + 1);
    }

    const int diskBottom = contentBottom;
    if (!data.physicalDisks.empty()) {
        std::string physTitle = Tr("panel.physical_disks");
        if (nPhys > 1) {
            physTitle += " (" + std::to_string(diskDetailIndex_ + 1) + "/" +
                         std::to_string(nPhys) + ")";
        }
        section(physTitle.c_str());
        const size_t di = static_cast<size_t>(diskDetailIndex_);
        for (size_t once = 0; once < 1 && di < data.physicalDisks.size(); ++once) {
            const auto& pd = data.physicalDisks[di];
            if (y + 1 >= diskBottom) break;
            std::string head = pd.model;
            if (!pd.diskType.empty()) head += "  " + pd.diskType;
            if (pd.capacity > 0) head += "  " + FormatSize(pd.capacity);
            // The volumes on this disk, the other half of the binding shown
            // on each volume row.
            for (size_t li = 0; li < pd.driveLetters.size(); ++li)
                head += (li == 0 ? "   " : ", ") + std::string(1, pd.driveLetters[li]) + ":";
            mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(head, W - 6).c_str());

            std::string stats;
            char buf[128];
            if (pd.smartSupported && pd.healthPct > 0) {
                snprintf(buf, sizeof(buf), "Health %d%%", static_cast<int>(pd.healthPct));
                stats += buf;
            } else {
                stats += "Health N/A";
            }
            if (HasDiskTemperature(pd.temperature)) {
                snprintf(buf, sizeof(buf), "   Temp %.0f C", pd.temperature);
                stats += buf;
            }
            if (pd.powerOnHours > 0) {
                snprintf(buf, sizeof(buf), "   Power-on %lluh",
                         static_cast<unsigned long long>(pd.powerOnHours));
                stats += buf;
            }
            if (pd.wearLeveling > 0 && pd.wearLeveling <= 1.0) {
                snprintf(buf, sizeof(buf), "   Wear %.0f%%", pd.wearLeveling * 100.0);
                stats += buf;
            }
            const int hc = pd.smartSupported
                ? LowIsWorsePair(static_cast<int>(pd.healthPct), kHealthWarn, kHealthCrit)
                : -1;
            if (hc >= 0) wattron(stdscr, SeverityAttr(hc));
            mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(stats, W - 6).c_str());
            if (hc >= 0) wattroff(stdscr, SeverityAttr(hc));

            std::string meta;
            if (!pd.serial.empty()) meta += "Serial " + pd.serial;
            if (!pd.interfaceType.empty()) {
                if (!meta.empty()) meta += "   ";
                meta += pd.interfaceType;
            }
            if (!meta.empty() && y < diskBottom) {
                wattron(stdscr, A_DIM);
                mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(meta, W - 6).c_str());
                wattroff(stdscr, A_DIM);
            }

            // Live throughput, one line. The graph for the selected disk is
            // drawn in the reserved band at the bottom of the page.
            if (y < diskBottom) {
                char rateLine[96];
                snprintf(rateLine, sizeof(rateLine), "Read %s   Write %s",
                         FormatRate(pd.readBps).c_str(), FormatRate(pd.writeBps).c_str());
                mvwprintw(stdscr, y++, x0 + 3, "%s", rateLine);
            }

            wattron(stdscr, A_DIM);
            // Attribute grid: as many columns as the width allows. Real drives
            // report 20-30 attributes, so a full-width terminal fits three or
            // four and the grid stops being the thing that clips.
            const int nameW = 24;
            const int attrW = nameW + 2 + 7 + 2 + 8;   // name, cur/wor, raw
            const int gridCols = (std::max)(1, (std::min)(4, (W - 6 + 2) / (attrW + 2)));
            const int cellW = gridCols > 1
                ? (W - 6 - 2 * (gridCols - 1)) / gridCols
                : (W - 6);

            // Every field goes to an absolute column. Attribute names are
            // Chinese on most drives: one glyph is two cells but three bytes,
            // so a single composed string drifts and every value after the
            // name lands off its column.
            const int rightEdge = x0 + W - 3;   // last usable content column
            auto cellX = [&](int c) { return x0 + 3 + c * (cellW + 2); };

            if (y < diskBottom) {
                for (int c = 0; c < gridCols; ++c) {
                    const int cx = cellX(c);
                    if (cx + cellW > rightEdge) break;
                    mvwprintw(stdscr, y, cx, "%s", "Attribute");
                    snprintf(buf, sizeof(buf), "  %3s/%3s  %8s", "Cur", "Wor", "Raw");
                    mvwprintw(stdscr, y, cx + nameW, "%s", buf);
                }
                y++;
            }
            const int n = static_cast<int>(pd.attributes.size());
            const int perCol = (n + gridCols - 1) / gridCols;
            for (int i = 0; i < perCol; ++i) {
                if (y >= diskBottom) break;
                for (int c = 0; c < gridCols; ++c) {
                    const int idx = i + c * perCol;
                    if (idx >= n) break;
                    const int cx = cellX(c);
                    if (cx + cellW > rightEdge) break;
                    const auto& a = pd.attributes[static_cast<size_t>(idx)];
                    mvwprintw(stdscr, y, cx, "%s",
                              utf8_truncate(a.name, nameW).c_str());
                    snprintf(buf, sizeof(buf), "  %3u/%3u  %8llu",
                             a.current, a.worst,
                             static_cast<unsigned long long>(a.rawValue));
                    mvwprintw(stdscr, y, cx + nameW, "%s", buf);
                }
                y++;
            }
            wattroff(stdscr, A_DIM);
            if (y < diskBottom) y++;
        }
    }

    // Throughput chart for the selected disk, drawn in the reserved bottom
    // band so it stays on screen regardless of how many SMART rows exist.
    if (showThroughput) {
        const size_t di = static_cast<size_t>(diskDetailIndex_);
        const auto& h = data.diskHistory[di];
        y = throughputTop;
        wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, y++, x0 + 3, "%s", Tr("panel.throughput"));
        wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, y++, x0 + 3, "%s",
                  utf8_truncate(data.physicalDisks[di].model, W - 6).c_str());
        const int chartRows = (std::max)(2, (bottom - y - 4) / 2);
        // kThroughBlockH guarantees exactly two rows per chart: header + rows + axis.
        const int last = (h.pos - 1 + TuiData::NET_HISTORY_MAX) % TuiData::NET_HISTORY_MAX;
        const double colSec =
            (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0;
        int cy = DrawRateChart(x0 + 3, y, W - 6, chartRows, bottom, "Read",
                               h.rd, h.pos, h.len, h.rd[last],
                               PeakOf(h.rd, h.pos, h.len), 5000000ull, 6, colSec);
        DrawRateChart(x0 + 3, cy, W - 6, chartRows, bottom, "Write",
                      h.wr, h.pos, h.len, h.wr[last],
                      PeakOf(h.wr, h.pos, h.len), 5000000ull, 2, colSec);
    }

    if (data.disks.empty() && data.physicalDisks.empty()) {
        mvwprintw(stdscr, y0 + 2, x0 + 3, "%s",
                  utf8_truncate(Tr("disk.none"), W - 6).c_str());
    }

    std::string hint = Tr("details.close");
    if (nPhys > 1) {
        hint += "   " + std::string(upArrow_) + "/" + downArrow_ + " " +
                Tr("panel.physical_disks");
    }
    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(hint, W - 6).c_str());
}

// Battery detail overlay — Space on the Power panel (the panel that owns the
// battery rows), or a double-click on it. Everything shown comes from
// AppleSmartBattery / IOPS and needs no privileges. The charger block only
// appears while an adapter is connected.
void TuiApp::RenderBatteryDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        batteryPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " %s ", Tr("power.details_title"));
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    const int bottom = y0 + H - 3;   // last usable content row (hint below it)
    auto emit = [&](const std::string& s) {
        if (y >= bottom) return;
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
    };
    char buf[160];

    // This is the power/energy detail page (Space on the Power panel), not a
    // battery-only page: a desktop with no battery still gets the power split,
    // the thermal state and the reason a reading is missing.
    const bool hasBattery = (data.batteryPercent >= 0 ||
                             data.batteryCycleCount > 0 ||
                             data.batteryHealthPercent > 0);

    if (data.thermalState > 0) {
        static const char* thLabels[] = {"", "Fairly Serious", "Critical"};
        const char* thLabel = (data.thermalState < 3) ? thLabels[data.thermalState]
                                                      : "Unknown";
        const int thPair = (data.thermalState >= 2) ? 4 : 3;
        wattron(stdscr, SeverityAttr(thPair));
        emit(std::string("Thermal: ") + thLabel);
        wattroff(stdscr, SeverityAttr(thPair));
    }

#if defined(TCMT_LINUX)
    // Linux has no IOReport flag: RAPL is readable exactly when it reports.
    const bool powerKnown = (data.cpuPower > 0 || data.gpuPower > 0);
#else
    const bool powerKnown = data.powerAvailable;
#endif
    if (!powerKnown) {
        emit("Power: N/A");
        wattron(stdscr, A_DIM);
        emit(PowerUnavailableHint());
        wattroff(stdscr, A_DIM);
    } else {
#ifdef TCMT_WINDOWS
        snprintf(buf, sizeof(buf), "CPU %.2f W   GPU %.2f W   Total %.2f W",
                 data.cpuPower / 1000.0, data.gpuPower / 1000.0,
                 (data.cpuPower + data.gpuPower) / 1000.0);
#else
        snprintf(buf, sizeof(buf),
                 "CPU %.2f W   GPU %.2f W   ANE %.2f W   Total %.2f W",
                 data.cpuPower / 1000.0, data.gpuPower / 1000.0,
                 data.anePower / 1000.0,
                 (data.cpuPower + data.gpuPower + data.anePower) / 1000.0);
#endif
        emit(buf);
    }

    if (!hasBattery) {
        if (y < bottom) y++;
        wattron(stdscr, A_DIM);
        emit(Tr("battery.none"));
        wattroff(stdscr, A_DIM);
    } else {
        if (y < bottom) y++;
        std::string state = data.batteryIsCharging ? "Charging"
                          : (data.batteryAmperage < 0 ? "Discharging" : "Idle");
        if (data.batteryFullyCharged) state = "Fully charged";
        emit("State: " + state + (data.acOnline ? "   (AC connected)" : "   (on battery)"));

        // Charge bar: unlike the usage bars, a low charge is the bad end, so
        // the severity colors come from kBattWarn / kBattCrit. Drawn only when
        // the platform reports a percentage — "0%" for an unknown charge read
        // as an empty battery.
        {
            if (data.batteryPercent >= 0 && y < bottom) {
                mvwprintw(stdscr, y, x0 + 3, "%s", "Charge:");
                const int barX = x0 + 12;
                const int barW = (std::max)(8, (std::min)(30, W - 26));
                int pct = data.batteryPercent;
                if (pct > 100) pct = 100;
                const int nFill = pct * barW / 100;
                const int col = LowIsWorsePair(pct, kBattWarn, kBattCrit);
                int bx = barX;
                if (col >= 0) wattron(stdscr, SeverityAttr(col));
                for (int k = 0; k < nFill; ++k) mvwaddstr(stdscr, y, bx++, barFill_.c_str());
                if (col >= 0) wattroff(stdscr, SeverityAttr(col));
                wattron(stdscr, A_DIM);
                for (; bx < barX + barW; ++bx) mvwaddstr(stdscr, y, bx, barTrack_.c_str());
                wattroff(stdscr, A_DIM);
                snprintf(buf, sizeof(buf), "  %d%%", pct);
                mvwprintw(stdscr, y, barX + barW, "%s", buf);
                y++;
            }
        }

        if (data.batteryAmperage != 0 && data.batteryVoltage > 0) {
            const double watts = std::abs(data.batteryAmperage) *
                                 static_cast<double>(data.batteryVoltage) / 1e6;
            snprintf(buf, sizeof(buf), "Power: %s %.2f W   (%.2f V / %.2f A)",
                     data.batteryAmperage > 0 ? "Chg" : "Dchg", watts,
                     data.batteryVoltage / 1000.0,
                     std::abs(data.batteryAmperage) / 1000.0);
            emit(buf);
        }

        if (data.batteryTimeRemainingMin > 0) {
            snprintf(buf, sizeof(buf), "Time: %d:%02d %s",
                     data.batteryTimeRemainingMin / 60,
                     data.batteryTimeRemainingMin % 60,
                     data.batteryIsCharging ? "to full" : "remaining");
            emit(buf);
        }

        {
            const int hp = static_cast<int>(data.batteryHealthPercent + 0.5);
            snprintf(buf, sizeof(buf), "Health: %d%%   Cycles: %d",
                     hp, data.batteryCycleCount);
            const int hc = LowIsWorsePair(hp, kHealthWarn, kHealthCrit);
            if (hc >= 0) wattron(stdscr, SeverityAttr(hc));
            emit(buf);
            if (hc >= 0) wattroff(stdscr, SeverityAttr(hc));
        }

        if (data.batteryDesignCapacity > 0 || data.batteryMaxCapacity > 0) {
            snprintf(buf, sizeof(buf), "Capacity: %d / %d mAh",
                     data.batteryMaxCapacity, data.batteryDesignCapacity);
            emit(buf);
        }
        if (data.batteryTemp > 0) {
            snprintf(buf, sizeof(buf), "Temp: %.1f C", data.batteryTemp);
            emit(buf);
        }

        if (!data.chargerName.empty() || data.chargerWatts > 0) {
            if (y < bottom) y++;
            if (y < bottom) {
                wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
                mvwprintw(stdscr, y++, x0 + 3, "%s", "Charger");
                wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
            }
            if (!data.chargerName.empty()) {
                emit("Name: " + data.chargerName +
                     (data.chargerWireless ? "   (wireless)" : ""));
            }
            if (data.chargerWatts > 0 || data.chargerVoltageMv > 0 ||
                data.chargerCurrentMa > 0) {
                snprintf(buf, sizeof(buf), "Output: %.0f W   %.1f V / %.2f A",
                         data.chargerWatts, data.chargerVoltageMv / 1000.0,
                         data.chargerCurrentMa / 1000.0);
                emit(buf);
            }
            std::string make;
            if (!data.chargerManufacturer.empty()) make = data.chargerManufacturer;
            if (!data.chargerModel.empty()) {
                if (!make.empty()) make += "   ";
                make += "Model " + data.chargerModel;
            }
            if (!make.empty()) emit("Adapter: " + make);
            if (!data.chargerSerial.empty()) emit("Serial: " + data.chargerSerial);
        }
    }

    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(Tr("details.close"), W - 6).c_str());
}

// Read-only process detail: Space or Enter on a Top Processes row. Every field
// here arrived with the row that opened the overlay — it does not sample, does
// not re-sort, and offers no action on the process (the top list carries no
// handles to act with, and killing a process from a monitor is not a monitor's
// job). Values the platform did not report print as N/A, never as zero.
void TuiApp::RenderProcessDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        procPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " %s ", Tr("process.details_title"));
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    const int bottom = y0 + H - 3;   // last usable content row (hint below it)
    auto emit = [&](const std::string& s) {
        if (y >= bottom) return;
        const std::string line = utf8_truncate(s, W - 6);
        // Match the temperature grid: hover bolds only the cell's own text
        // width, not the empty space to the right of the line.
        const int textW = (std::max)(1, utf8_display_width(line));
        const bool hovered = HoverIn(y, x0 + 3, textW);
        if (hovered) wattron(stdscr, A_BOLD);
        mvwprintw(stdscr, y++, x0 + 3, "%s", line.c_str());
        if (hovered) wattroff(stdscr, A_BOLD);
    };
    auto valueOrNA = [](const std::string& s) {
        return s.empty() ? std::string("N/A") : s;
    };

    const TuiData::ProcessTopEntry& p = procPageEntry_;
    char buf[192];

    // The name gets its own row and is not truncated to a column width: it is
    // the field that identifies which row was opened.
    emit(p.name.empty() ? std::string("N/A") : p.name);

    snprintf(buf, sizeof(buf), "%s: %d", Tr("process.pid"),
             static_cast<int>(p.pid));
    emit(buf);

    emit(std::string(Tr("process.path")) + ": "
         + (p.path.empty() ? std::string("N/A") : p.path));

    // Parent identity: name and pid on one line, executable path below. Both
    // may be unavailable (the parent exited, or the system refuses the query),
    // and the page says N/A instead of inventing a name.
    if (p.ppid > 0) {
        snprintf(buf, sizeof(buf), "%s: %s (%d)", Tr("process.parent"),
                 p.parentName.empty() ? "N/A" : p.parentName.c_str(), p.ppid);
        emit(buf);
        emit(std::string(Tr("process.parent_path")) + ": "
             + (p.parentPath.empty() ? std::string("N/A") : p.parentPath));
    } else {
        emit(std::string(Tr("process.parent")) + ": N/A");
    }

    {
        snprintf(buf, sizeof(buf), "%s: %.1f%%", Tr("process.cpu"), p.cpuPercent);
        const int pair = HighIsWorsePair(p.cpuPercent, kProcCpuWarn, kProcCpuCrit);
        if (pair >= 0) wattron(stdscr, SeverityAttr(pair));
        emit(buf);
        if (pair >= 0) wattroff(stdscr, SeverityAttr(pair));
    }

    if (p.gpuPercent >= 0) {
        snprintf(buf, sizeof(buf), "%s: %.1f%%", Tr("process.gpu"), p.gpuPercent);
        emit(buf);
    } else {
        emit(std::string(Tr("process.gpu")) + ": N/A");
    }

    emit(std::string(Tr("process.memory")) + ": " + FormatSize(p.memoryBytes));

    if (p.threads >= 0) {
        snprintf(buf, sizeof(buf), "%s: %d", Tr("process.threads"), p.threads);
        emit(buf);
    } else {
        emit(std::string(Tr("process.threads")) + ": N/A");
    }

    if (p.cpuTimeMs > 0)
        emit(std::string(Tr("process.cpu_time")) + ": " + CpuTimeShort(p.cpuTimeMs));
    else
        emit(std::string(Tr("process.cpu_time")) + ": N/A");

    // Disk I/O and power come from the same per-process sample. Zero bytes
    // per second is a real value (an idle process), while a negative power
    // means the platform has no energy counter — that row is dropped rather
    // than printed as N/A, so it does not read as "measurement failed".
    if (uiOptions_.procDetailIo) {
        emit(std::string(Tr("process.io")) + ": " + FormatRate(p.readBps)
             + " read, " + FormatRate(p.writeBps) + " write");
    }
    if (uiOptions_.procDetailNet) {
        if (p.netValid) {
            emit(std::string(Tr("process.network")) + ": " + FormatRate(p.netInBps)
                 + " down, " + FormatRate(p.netOutBps) + " up");
        } else {
            emit(std::string(Tr("process.network")) + ": N/A");
        }
    }
    if (p.energyWatts >= 0.0) {
        snprintf(buf, sizeof(buf), "%s: %.2f W", Tr("process.power"), p.energyWatts);
        emit(buf);
    }

    emit(std::string(Tr("process.state")) + ": " + valueOrNA(p.state));
    emit(std::string(Tr("process.user")) + ": " + valueOrNA(p.user));

    if (y < bottom) y++;
    wattron(stdscr, A_DIM);
    emit(Tr("process.read_only"));
    wattroff(stdscr, A_DIM);

    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(Tr("details.close"), W - 6).c_str());
}

// Enlarged full-screen process table. The dashboard panel stays compact;
// Space on it opens this page, where every configured column fits. Enter on
// a row opens the single-process details page (procPage_), Esc returns.
void TuiApp::RenderProcessList(int rows, int cols, int ch) {
    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );

    const int contentX = SidebarReserveFor(cols);
    const int W = cols - contentX;
    const int x0 = contentX;
    const int nameX = x0 + 3;
    const int innerW = W - 6;
    const int listTop = 4;
    // Keep one blank row between the last process row and the footer hint.
    const int listBottom = rows - 4;
    const int visibleRows = (std::max)(1, listBottom - listTop + 1);

    if (procFilterEdit_) {
        if (ch == 27) {
            procFilter_.clear();
            procFilterEdit_ = false;
        } else if (isEnter) {
            procFilterEdit_ = false;
        } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            while (!procFilter_.empty() &&
                   (static_cast<unsigned char>(procFilter_.back()) & 0xC0) == 0x80) {
                procFilter_.pop_back();
            }
            if (!procFilter_.empty()) procFilter_.pop_back();
        } else if (ch >= 32 && ch != 127 && ch < 256 && procFilter_.size() < 64) {
            procFilter_.push_back(static_cast<char>(ch));
        }
        selPid_ = -1;
        procListScroll_ = 0;
        ch = ERR;
    } else if (ch == '/') {
        procFilterEdit_ = true;
        selPid_ = -1;
        procListScroll_ = 0;
        ch = ERR;
    } else if (ch == 27 || ch == 'q' || ch == 'Q') {
        if (ch == 27 && !procFilter_.empty()) {
            procFilter_.clear();
            selPid_ = -1;
            procListScroll_ = 0;
            return;
        }
        procListPage_ = false;
        return;
    }

    std::vector<int> view = FilteredProcessIndices(data);
    auto currentIndex = [&]() {
        for (size_t i = 0; i < view.size(); ++i) {
            if (data.topProcesses[view[i]].pid == selPid_) return static_cast<int>(i);
        }
        return -1;
    };
    int idx = currentIndex();
    if (!procFilterEdit_) {
        if (ch == KEY_UP || ch == KEY_DOWN || ch == KEY_PPAGE || ch == KEY_NPAGE) {
            if (!view.empty()) {
                if (idx < 0) idx = 0;
                const int step = (ch == KEY_PPAGE || ch == KEY_NPAGE) ? visibleRows : 1;
                if (ch == KEY_UP || ch == KEY_PPAGE) idx -= step;
                else idx += step;
                idx = (std::max)(0, (std::min)(static_cast<int>(view.size()) - 1, idx));
                selPid_ = data.topProcesses[view[idx]].pid;
            }
        } else if (ch == ' ' || isEnter) {
            if (idx < 0 && !view.empty()) idx = 0;
            if (idx >= 0) {
                selPid_ = data.topProcesses[view[idx]].pid;
                procPageEntry_ = data.topProcesses[view[idx]];
                procPage_ = true;
                return;
            }
        }
    }

    erase();
    DrawOverlayFrame(0, x0, W, rows);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, 1, nameX, " %s ", Tr("process.list_title"));
    wattroff(stdscr, A_BOLD);

    // Column layout. Optional groups follow the Settings switches so the
    // enlarged view and the single-process detail agree on disk/net fields.
    const int kNameMin = 12;
#ifdef TCMT_LINUX
    const bool wantGpu = false;
#else
    const bool wantGpu = true;
#endif
#ifdef TCMT_WINDOWS
    const bool wantState = false;
#else
    const bool wantState = true;
#endif
    const int fixedOther = (1 + 6) + (1 + 5) + (1 + 6);
    int budget = innerW - kNameMin - fixedOther;
    int used = 0;
    auto addOpt = [&](bool wanted, int w) {
        if (!wanted) return false;
        const int extra = 1 + w;
        if (used + extra > budget) return false;
        used += extra;
        return true;
    };
    const bool showGpu = addOpt(wantGpu, 6);
    const bool showDiskR = addOpt(uiOptions_.procDetailIo, 6);
    const bool showDiskW = addOpt(uiOptions_.procDetailIo, 6);
    const bool showNetDn = addOpt(uiOptions_.procDetailNet, 6);
    const bool showNetUp = addOpt(uiOptions_.procDetailNet, 6);
    const bool showThr = addOpt(true, 6);
    const bool showCpuT = addOpt(true, 8);
    const bool showState = addOpt(wantState, 7);
    int nameW = innerW - fixedOther - used;
    if (nameW < 6) nameW = 6;
    const int cpuX = nameX + nameW + 1 + 6 + 1 + 5 + 1;

    auto memText = [](uint64_t bytes) {
        if (bytes >= static_cast<uint64_t>(1000) * 1024 * 1024) {
            const double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
            char b[16];
            if (gib < 9.95) snprintf(b, sizeof(b), "%.1fG", gib);
            else snprintf(b, sizeof(b), "%.0fG", gib);
            return std::string(b);
        }
        return std::to_string(bytes / (1024 * 1024)) + "M";
    };

    // Column header (dim).
    {
        std::string line = PadCell(Tr("proc.hdr_name"), nameW);
        line += " " + PadLeftCell(Tr("proc.hdr_pid"), 6);
        line += " " + PadLeftCell(Tr("proc.hdr_mem"), 5);
        line += " " + PadLeftCell(Tr("proc.hdr_cpu"), 6);
        if (showGpu) line += " " + PadCell(Tr("proc.hdr_gpu"), 6);
        if (showDiskR) line += " " + PadLeftCell(Tr("proc.hdr_disk_r"), 6);
        if (showDiskW) line += " " + PadLeftCell(Tr("proc.hdr_disk_w"), 6);
        if (showNetDn) line += " " + PadLeftCell(Tr("proc.hdr_net_dn"), 6);
        if (showNetUp) line += " " + PadLeftCell(Tr("proc.hdr_net_up"), 6);
        if (showThr) line += " " + PadCell(Tr("proc.hdr_threads"), 6);
        if (showCpuT) line += " " + PadCell(Tr("proc.hdr_cpu_time"), 8);
        if (showState) line += " " + PadCell(Tr("proc.hdr_state"), 7);
        wattron(stdscr, A_DIM);
        mvprintw(3, nameX, "%s", utf8_truncate(line, innerW).c_str());
        wattroff(stdscr, A_DIM);
    }

    // Filter line.
    {
        std::string filter = std::string(Tr("proc.filter")) + ": " + procFilter_;
        if (procFilterEdit_) filter += "_";
        else if (procFilter_.empty()) filter += " " + std::string(Tr("proc.filter.hint"));
        wattron(stdscr, A_DIM);
        mvprintw(2, nameX, "%s", utf8_truncate(filter, innerW).c_str());
        wattroff(stdscr, A_DIM);
    }

    if (view.empty()) {
        const char* msg = data.topProcesses.empty() ? "process.none" : "proc.filter.none";
        wattron(stdscr, A_DIM);
        mvprintw(listTop, nameX, "%s", utf8_truncate(Tr(msg), innerW).c_str());
        wattroff(stdscr, A_DIM);
    } else {
        if (idx >= 0) {
            if (idx < procListScroll_) procListScroll_ = idx;
            else if (idx >= procListScroll_ + visibleRows)
                procListScroll_ = idx - visibleRows + 1;
        }
        const int maxScroll = (std::max)(0, static_cast<int>(view.size()) - visibleRows);
        procListScroll_ = (std::max)(0, (std::min)(maxScroll, procListScroll_));
        int y = listTop;
        for (int i = procListScroll_; i < static_cast<int>(view.size()) && y <= listBottom; ++i, ++y) {
            const auto& p = data.topProcesses[view[i]];
            const bool selected = (p.pid == selPid_);
            const bool hovered = !selected && HoverIn(y, nameX, innerW);
            if (selected) wattron(stdscr, A_REVERSE);
            if (hovered) wattron(stdscr, A_BOLD);

            std::string line = PadCell(p.name.empty() ? "N/A" : p.name, nameW);
            line += " " + PadLeftCell(std::to_string(p.pid), 6);
            line += " " + PadLeftCell(memText(p.memoryBytes), 5);
            char cpuBuf[24];
            snprintf(cpuBuf, sizeof(cpuBuf), "%.1f%%", p.cpuPercent);
            const std::string cpuText = PadLeftCell(cpuBuf, 6);
            line += " " + cpuText;
            if (showGpu) {
                char g[24];
                if (p.gpuPercent >= 0) snprintf(g, sizeof(g), "%.1f%%", p.gpuPercent);
                else snprintf(g, sizeof(g), "N/A");
                line += " " + PadLeftCell(g, 6);
            }
            if (showDiskR) line += " " + PadLeftCell(CompactRate(p.readBps), 6);
            if (showDiskW) line += " " + PadLeftCell(CompactRate(p.writeBps), 6);
            if (showNetDn) line += " " + PadLeftCell(p.netValid ? CompactRate(p.netInBps) : std::string("N/A"), 6);
            if (showNetUp) line += " " + PadLeftCell(p.netValid ? CompactRate(p.netOutBps) : std::string("N/A"), 6);
            if (showThr) line += " " + PadLeftCell(p.threads >= 0 ? std::to_string(p.threads) : std::string("N/A"), 6);
            if (showCpuT) {
                std::string ct = p.cpuTimeMs > 0 ? CpuTimeShort(p.cpuTimeMs) : std::string("N/A");
                if (ct.size() > 8) ct = ct.substr(0, ct.size() - 3);
                line += " " + PadCell(ct, 8);
            }
            if (showState) line += " " + PadCell(p.state.empty() ? "N/A" : p.state, 7);

            mvprintw(y, nameX, "%s", utf8_truncate(line, innerW).c_str());
            const int pair = HighIsWorsePair(p.cpuPercent, kProcCpuWarn, kProcCpuCrit);
            if (pair >= 0 && !selected) {
                wattron(stdscr, SeverityAttr(pair));
                mvprintw(y, cpuX, "%s", cpuText.c_str());
                wattroff(stdscr, SeverityAttr(pair));
            }
            if (hovered) wattroff(stdscr, A_BOLD);
            if (selected) wattroff(stdscr, A_REVERSE);
        }
    }

    wattron(stdscr, A_DIM);
    mvprintw(rows - 2, nameX, "%s",
             utf8_truncate("Up/Down select  PgUp/PgDn page  / filter  Enter details  Esc close",
                           innerW).c_str());
    wattroff(stdscr, A_DIM);
}

// One direction's rate chart: a coloured header carrying the current value, a
// value axis, block columns (8 levels per cell) and a time axis. The network
// and disk pages both call this, so the two read the same; the disk charts are
// simply given fewer rows. Returns the row after the time axis.
int TuiApp::DrawRateChart(int cx, int cy, int colW, int rows, int bottom,
                          const char* label, const uint64_t* hist, int pos, int len,
                          uint64_t now, uint64_t scale, uint64_t minScale,
                          int pair, double colSec) {
    if (cy >= bottom) return cy;
    // Floor the auto-scale: idle traffic is a few KB/s, and without this the
    // chart magnifies that noise into a full-height sawtooth.
    if (scale < minScale) scale = minScale;
    char head[96];
    snprintf(head, sizeof(head), "%s  %s", label, FormatRate(now).c_str());
    wattron(stdscr, COLOR_PAIR(pair));
    mvwprintw(stdscr, cy, cx, "%s", head);
    cy++;

    // Value axis: the scale's top value on the first row and the unit on the
    // last, so the bars read without the header line. The column has to fit
    // the widest label: a fixed nine columns clipped "560.3 KB/s".
    const char* unit = (scale >= 1000ull * 1000) ? "MB/s"
                     : (scale >= 1000ull ? "KB/s" : "B/s");
    const std::string topLabel = FormatRate(scale);
    const std::string zeroLabel = std::string("0 ") + unit;
    const int axisW = (std::max)(9, (std::max)(static_cast<int>(topLabel.size()),
                                               static_cast<int>(zeroLabel.size())));
    const int barX = cx + axisW + 1;
    // Never wider than the history it holds. The ring is read modulo its
    // length, so a wider graph wraps around and draws the older samples a
    // second time — seen as "the left half repeats the right half".
    int graphW = (std::max)(4, colW - axisW - 1);
    if (len > 0 && graphW > len) graphW = len;

    const int levelsPerRow = 8;
    for (int r = 0; r < rows && cy < bottom; ++r, ++cy) {
        if (r == 0) {
            wattron(stdscr, A_DIM);
            mvwprintw(stdscr, cy, cx, "%*s", axisW, topLabel.c_str());
            wattroff(stdscr, A_DIM);
        } else if (r == rows - 1) {
            wattron(stdscr, A_DIM);
            mvwprintw(stdscr, cy, cx, "%*s", axisW, zeroLabel.c_str());
            wattroff(stdscr, A_DIM);
        }

        // Left boundary: one column of '|' from the peak down to zero, so the
        // bar area reads as a chart and not as floating blocks.
        wattron(stdscr, A_DIM);
        mvwaddch(stdscr, cy, barX - 1, ACS_VLINE);
        wattroff(stdscr, A_DIM);

        // Each cell holds 8 sublevels; the row's band from the bottom is
        // (rows-1-r).
        const uint64_t band = static_cast<uint64_t>(rows - 1 - r) * levelsPerRow;
        std::string row;
        row.reserve(static_cast<size_t>(graphW) * 3);
        for (int c = 0; c < graphW; ++c) {
            const int idx = (pos - graphW + c
                             + TuiData::NET_HISTORY_MAX * 2) % TuiData::NET_HISTORY_MAX;
            // Total fill in sublevels (0 .. rows*8).
            const int total = static_cast<int>(hist[idx] * rows * levelsPerRow / scale);
            int cell = total - static_cast<int>(band);
            if (cell > levelsPerRow) cell = levelsPerRow;
            if (cell < 0) cell = 0;
            row += BlockGlyph(cell);
        }
        mvwprintw(stdscr, cy, barX, "%s", row.c_str());
    }
    wattroff(stdscr, COLOR_PAIR(pair));

    // Time axis: one column is one history sample, appended once per heavy
    // frame (~the sample interval). Rightmost column is "now".
    if (cy < bottom) {
        const int ticks = graphW >= 30 ? 4 : 2;
        wattron(stdscr, A_DIM);
        for (int t = 0; t < ticks; ++t) {
            const int c = (graphW - 1) - t * (graphW - 1) / (ticks - 1);
            const int secs = static_cast<int>((graphW - 1 - c) * colSec + 0.5);
            char lb[16];
            if (secs == 0) snprintf(lb, sizeof(lb), "now");
            else snprintf(lb, sizeof(lb), "-%ds", secs);
            int lx = barX + c;
            const int maxX = barX + graphW - static_cast<int>(std::strlen(lb));
            if (lx > maxX) lx = maxX;
            if (lx < barX) lx = barX;
            mvwprintw(stdscr, cy, lx, "%s", lb);
        }
        wattroff(stdscr, A_DIM);
        cy++;
    }
    return cy;
}

// CPU / GPU / RAM usage chart. Same geometry as DrawRateChart, fixed 0..100 %
// scale: all three series answer "how loaded is it", and a shared axis makes
// them comparable across pages. History values are tenths of a percent.
int TuiApp::DrawPercentChart(int cx, int cy, int colW, int rows, int bottom,
                             const TuiData::UsageHistory& hist,
                             int pair, double colSec) {
    if (cy >= bottom || hist.len <= 0) return cy;
    wattron(stdscr, COLOR_PAIR(pair));

    const char* topLabel = "100%";
    const char* zeroLabel = "0%";
    const int axisW = 4;
    const int barX = cx + axisW + 1;
    int graphW = (std::max)(4, colW - axisW - 1);
    if (graphW > hist.len) graphW = hist.len;
    if (graphW < 2) {
        wattroff(stdscr, COLOR_PAIR(pair));
        return cy;
    }

    const int levelsPerRow = 8;
    for (int r = 0; r < rows && cy < bottom; ++r, ++cy) {
        if (r == 0) {
            wattron(stdscr, A_DIM);
            mvwprintw(stdscr, cy, cx, "%*s", axisW, topLabel);
            wattroff(stdscr, A_DIM);
        } else if (r == rows - 1) {
            wattron(stdscr, A_DIM);
            mvwprintw(stdscr, cy, cx, "%*s", axisW, zeroLabel);
            wattroff(stdscr, A_DIM);
        }

        wattron(stdscr, A_DIM);
        mvwaddch(stdscr, cy, barX - 1, ACS_VLINE);
        wattroff(stdscr, A_DIM);

        const uint64_t band = static_cast<uint64_t>(rows - 1 - r) * levelsPerRow;
        std::string row;
        row.reserve(static_cast<size_t>(graphW) * 3);
        for (int c = 0; c < graphW; ++c) {
            const int idx = (hist.pos - graphW + c
                             + TuiData::NET_HISTORY_MAX * 2) % TuiData::NET_HISTORY_MAX;
            const int total = static_cast<int>(
                hist.v[idx] * static_cast<uint64_t>(rows) * levelsPerRow / 1000);
            int cell = total - static_cast<int>(band);
            if (cell > levelsPerRow) cell = levelsPerRow;
            if (cell < 0) cell = 0;
            row += BlockGlyph(cell);
        }
        mvwprintw(stdscr, cy, barX, "%s", row.c_str());
    }
    wattroff(stdscr, COLOR_PAIR(pair));

    if (cy < bottom) {
        const int ticks = graphW >= 30 ? 4 : 2;
        wattron(stdscr, A_DIM);
        for (int t = 0; t < ticks; ++t) {
            const int c = (graphW - 1) - t * (graphW - 1) / (ticks - 1);
            const int secs = static_cast<int>((graphW - 1 - c) * colSec + 0.5);
            char lb[16];
            if (secs == 0) snprintf(lb, sizeof(lb), "now");
            else snprintf(lb, sizeof(lb), "-%ds", secs);
            int lx = barX + c;
            const int maxX = barX + graphW - static_cast<int>(std::strlen(lb));
            if (lx > maxX) lx = maxX;
            if (lx < barX) lx = barX;
            mvwprintw(stdscr, cy, lx, "%s", lb);
        }
        wattroff(stdscr, A_DIM);
        cy++;
    }
    return cy;
}

// Network detail overlay — Space on the Network panel, or a double-click on
// it. Holds what the dashboard panels have no room for: every adapter with
// its addresses and rates, the traffic history as a wide sparkline, the WiFi
// state including the wireless chip, and the Bluetooth controller with its
// device list. The same facts used to be spread across the Network, Traffic
// and WiFi/BT panels.
void TuiApp::RenderNetworkDetails(int rows, int cols, int ch) {
    const bool isEnter = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
        || ch == KEY_ENTER
#endif
    );
    if (ch == 27 || ch == 'q' || ch == 'Q' || ch == ' ' || isEnter) {
        networkPage_ = false;
        clear();
        touchwin(stdscr);
        return;
    }

    TuiData data;
    {
        std::lock_guard<std::mutex> lock(dataMutex_);
        data = data_;
    }

    // More than one connected interface gets one chart column each, so the
    // box widens with the column count instead of squeezing every plot into
    // 82 columns. It used to plot adapter 0 only, which on a wired + wireless
    // machine meant the other NIC never had a chart at all.
    // Which adapter the Wi-Fi radio belongs to. Windows reports the radio's
    // driver description as the chipset while the adapter's friendly name is
    // just "Wi-Fi", so the description is matched first and the name second.
    // macOS describes the chip instead ("BCM4387"), so fall back to the
    // adapter typed wireless — there is normally only one.
    int wifiAdapter = -1;
    if (data.hasWiFi) {
        for (size_t i = 0; i < data.adapters.size(); ++i) {
            const auto& a = data.adapters[i];
            if (data.wifiChipset.empty()) continue;
            if (a.description == data.wifiChipset || a.name == data.wifiChipset ||
                (!a.description.empty() &&
                 a.description.find(data.wifiChipset) != std::string::npos)) {
                wifiAdapter = static_cast<int>(i);
                break;
            }
        }
        if (wifiAdapter < 0) {
            for (size_t i = 0; i < data.adapters.size(); ++i) {
                const std::string& t = data.adapters[i].type;
                if (t.find("Wireless") != std::string::npos ||
                    t.find("Wi-Fi") != std::string::npos) {
                    wifiAdapter = static_cast<int>(i);
                    break;
                }
            }
        }
    }
    // A radio that is off or unassociated carries no traffic; its chart is
    // drawn inside the WiFi section instead of the generic Traffic section.
    const bool wifiOffline = data.hasWiFi && (!data.wifiPowerOn || !data.wifiConnected);
    auto hasTrafficColumn = [&](size_t i) {
        if (static_cast<int>(i) == wifiAdapter) return false;
        const auto& a = data.adapters[i];
        if (a.ip.empty() && a.speed == 0) return false;
        return true;
    };

    const bool havePerAdapterHistory = data.adapterHistory.size() == data.adapters.size();
    std::vector<int> wiredCols;
    if (havePerAdapterHistory) {
        for (size_t i = 0; i < data.adapters.size(); ++i) {
            if (hasTrafficColumn(i)) {
                wiredCols.push_back(static_cast<int>(i));
                if (wiredCols.size() >= 3) break;
            }
        }
    }
    const bool wifiHasChart = havePerAdapterHistory && wifiAdapter >= 0 &&
                              !wifiOffline &&
                              data.adapterHistory[static_cast<size_t>(wifiAdapter)].len >= 2;
    // Edge to edge: the per-interface charts divide W - 6 between them, so a
    // wider terminal widens every chart instead of leaving a margin.
    const EntranceFrame entrance = NextEntranceFrame(detailAnimFrame_, rows, cols,
                                                     uiOptions_.animations, SidebarReserveFor(cols));
    const int W = entrance.W;
    const int H = entrance.H;
    const int x0 = entrance.x0;
    const int y0 = entrance.y0;

    ScopedClip clip(y0, x0, H, W);
    erase();
    DrawOverlayFrame(y0, x0, W, H);
    wattron(stdscr, A_BOLD);
    mvwprintw(stdscr, y0 + 1, x0 + 3, " Network Details ");
    wattroff(stdscr, A_BOLD);

    int y = y0 + 2;
    const int bottom = y0 + H - 3;
    auto emit = [&](const std::string& s) {
        if (y >= bottom) return;
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
    };
    auto emitDim = [&](const std::string& s) {
        if (y >= bottom) return;
        wattron(stdscr, A_DIM);
        mvwprintw(stdscr, y++, x0 + 3, "%s", utf8_truncate(s, W - 6).c_str());
        wattroff(stdscr, A_DIM);
    };
    auto section = [&](const char* title) {
        if (y >= bottom) return;
        wattron(stdscr, COLOR_PAIR(5) | A_BOLD);
        mvwprintw(stdscr, y++, x0 + 3, "%s", title);
        wattroff(stdscr, COLOR_PAIR(5) | A_BOLD);
    };
    char buf[192];

    if (data.adapters.empty()) {
        emitDim(Tr("net.none"));
    } else {
        std::vector<int> listedAdapters;
        for (size_t ai = 0; ai < data.adapters.size(); ++ai) {
            if (static_cast<int>(ai) == wifiAdapter) continue;
            listedAdapters.push_back(static_cast<int>(ai));
        }
        if (!listedAdapters.empty()) {
            section(Tr("panel.adapters"));
            for (int ai : listedAdapters) {
                const auto& a = data.adapters[static_cast<size_t>(ai)];
                if (y + 1 >= bottom) break;
                std::string head = a.name;
                if (!a.type.empty()) head += "  " + a.type;
                if (a.speed > 0) head += "  " + FormatSpeed(a.speed);
                if (!a.ip.empty()) head += "  " + a.ip;
                emit(head);
                std::string meta;
                if (!a.mac.empty()) meta += "hw " + a.mac;
                if (!meta.empty()) meta += "   ";
                meta += "D " + FormatRate(a.downloadSpeed) + "   U " + FormatRate(a.uploadSpeed);
                emitDim(meta);
            }
            if (y < bottom) y++;
        }
    }

    const int btReserve = data.hasBluetooth ? 5 : 0;
    const int wifiReserve = data.hasWiFi ? 7 : 0;
    const bool wiredHasChart = havePerAdapterHistory ? !wiredCols.empty()
                                                     : (data.dlHistoryLen >= 2);
    const int chartPairs = (wiredHasChart ? 1 : 0) + (wifiHasChart ? 1 : 0);
    int chartRows = 2;
    if (chartPairs > 0) {
        const int fixed = wifiReserve + btReserve + (wiredHasChart ? 1 : 0) +
                          (wiredHasChart ? (havePerAdapterHistory ? 2 : 0) : 0) +
                          6 * chartPairs;
        const int rowsLeft = (bottom - y) - fixed;
        chartRows = rowsLeft > 0 ? rowsLeft / (2 * chartPairs) : 0;
        if (chartRows < 2) chartRows = 2;
    }

    // One D/U pair. cx/colW place it, so the same code draws the wired and
    // wireless charts. Returns the row after the pair's time axis.
    auto drawChart = [&](int cx, int cy, int colW, const char* label,
                         const uint64_t* hist, int pos, int len,
                         uint64_t now, uint64_t scale, int pair) -> int {
        return DrawRateChart(cx, cy, colW, chartRows, bottom, label, hist, pos, len,
                             now, scale, 1000000ull, pair,
                             (data.sampleIntervalMs > 0 ? data.sampleIntervalMs : 500) / 1000.0);
    };
    auto peakOf = [](const uint64_t* hist, int pos, int len) {
        return PeakOf(hist, pos, len);
    };

    if (wiredHasChart) {
        section(Tr("panel.traffic"));
        if (havePerAdapterHistory) {
            // One column per wired interface. Each keeps its own history and
            // scale, so a busy link cannot flatten the plot beside it.
            const int perCol = (W - 6) / static_cast<int>(wiredCols.size());
            int endY = y;
            for (size_t j = 0; j < wiredCols.size(); ++j) {
                const auto& h = data.adapterHistory[static_cast<size_t>(wiredCols[j])];
                if (h.len < 2) continue;
                const int cx = x0 + 3 + static_cast<int>(j) * perCol;
                mvwprintw(stdscr, y, cx, "%s",
                          utf8_truncate(data.adapters[static_cast<size_t>(wiredCols[j])].name,
                                        perCol - 2).c_str());
                const int last = (h.pos - 1 + TuiData::NET_HISTORY_MAX) % TuiData::NET_HISTORY_MAX;
                int cy = drawChart(cx, y + 1, perCol - 1, "D", h.dl, h.pos, h.len,
                                   h.dl[last], peakOf(h.dl, h.pos, h.len), 6);
                cy = drawChart(cx, cy, perCol - 1, "U", h.ul, h.pos, h.len,
                               h.ul[last], peakOf(h.ul, h.pos, h.len), 2);
                if (cy > endY) endY = cy;
            }
            y = endY;
        } else {
            // 3-col left margin + 9-col value axis + 1-col gap + right margin.
            const int colW = (std::min)(W - 6, data.dlHistoryLen + 10);
            if (colW - 10 >= 4) {
                const uint64_t dlMax = peakOf(data.dlHistory, data.dlHistoryPos, data.dlHistoryLen);
                const uint64_t ulMax = peakOf(data.ulHistory, data.dlHistoryPos, data.dlHistoryLen);
                const int last = (data.dlHistoryPos - 1 + TuiData::NET_HISTORY_MAX)
                               % TuiData::NET_HISTORY_MAX;
                int cy = drawChart(x0 + 3, y, colW, "D", data.dlHistory, data.dlHistoryPos,
                                   data.dlHistoryLen, data.dlHistory[last], dlMax, 6);
                cy = drawChart(x0 + 3, cy, colW, "U", data.ulHistory, data.dlHistoryPos,
                               data.dlHistoryLen, data.ulHistory[last], ulMax, 2);
                y = cy;

                snprintf(buf, sizeof(buf), "now %s down / %s up   peak D %s   U %s",
                         FormatRate(data.dlHistory[last]).c_str(),
                         FormatRate(data.ulHistory[last]).c_str(),
                         FormatRate(dlMax).c_str(), FormatRate(ulMax).c_str());
                emitDim(buf);
            }
        }
        if (y < bottom) y++;
    }

    if (data.hasWiFi) {
        // Name the adapter this radio belongs to, so the WiFi block is not a
        // free-floating reading.
        std::string wifiTitle = "WiFi";
        if (wifiAdapter >= 0) {
            const auto& a = data.adapters[static_cast<size_t>(wifiAdapter)];
            wifiTitle += "  [" + a.name;
            if (!a.mac.empty()) wifiTitle += "  " + a.mac;
            wifiTitle += "]";
        }
        section(wifiTitle.c_str());
        if (wifiAdapter >= 0) {
            const auto& a = data.adapters[static_cast<size_t>(wifiAdapter)];
            std::string link;
            if (!a.type.empty()) link += a.type;
            if (a.speed > 0) {
                if (!link.empty()) link += "   ";
                link += FormatSpeed(a.speed);
            }
            if (!a.ip.empty()) {
                if (!link.empty()) link += "   ";
                link += a.ip;
            }
            if (!link.empty()) emit(link);
        }
        emit(std::string("State: ") +
             (!data.wifiPowerOn ? Tr("wifi.off")
              : data.wifiConnected ? Tr("wifi.connected") : Tr("wifi.disconnected")));

        std::string ids;
        if (!data.wifiSSID.empty()) ids = "SSID: " + data.wifiSSID;
        if (!data.wifiBSSID.empty()) {
            if (!ids.empty()) ids += "   ";
            ids += "BSSID: " + data.wifiBSSID;
        }
        if (!ids.empty()) {
            emit(ids);
        } else if (caps_.wifiLocationServices) {
            // Only macOS hides the SSID behind Location Services. On Windows
            // an empty SSID just means "not associated", and the State line
            // already says that — the old code printed the Location hint
            // there too, which read as a macOS leftover.
            if (data.wifiLocationRoot) emit(Tr("wifi.ssid_root"));
            else if (data.wifiLocationStatus == 1 || data.wifiLocationDenied) emit(Tr("wifi.ssid_denied"));
            else emit(Tr("wifi.loc_off"));
        }

        std::string radio;
        if (data.wifiChannel > 0) radio += "Ch " + std::to_string(data.wifiChannel);
        if (data.wifiRSSI < 0) {
            if (!radio.empty()) radio += "   ";
            radio += "RSSI " + std::to_string(data.wifiRSSI) + " dBm";
        }
        if (!data.wifiSecurity.empty()) {
            if (!radio.empty()) radio += "   ";
            radio += data.wifiSecurity;
        }
        if (!data.wifiBand.empty()) {
            if (!radio.empty()) radio += "   ";
            radio += data.wifiBand;
        }
        if (!data.wifiGen.empty()) {
            if (!radio.empty()) radio += "   ";
            radio += data.wifiGen;
        }
        if (data.wifiTxRate > 0) {
            if (!radio.empty()) radio += "   ";
            radio += "Tx " + std::to_string(static_cast<int>(data.wifiTxRate)) + " Mbps";
        }
        if (!radio.empty()) emit(radio);
        if (!data.wifiChipset.empty()) emit("Chip: " + data.wifiChipset);
        if (wifiHasChart && y < bottom) {
            const auto& h = data.adapterHistory[static_cast<size_t>(wifiAdapter)];
            const int last = (h.pos - 1 + TuiData::NET_HISTORY_MAX) % TuiData::NET_HISTORY_MAX;
            const uint64_t dlMax = peakOf(h.dl, h.pos, h.len);
            const uint64_t ulMax = peakOf(h.ul, h.pos, h.len);
            int cy = drawChart(x0 + 3, y, W - 6, "D", h.dl, h.pos, h.len,
                               h.dl[last], dlMax, 6);
            cy = drawChart(x0 + 3, cy, W - 6, "U", h.ul, h.pos, h.len,
                           h.ul[last], ulMax, 2);
            y = cy;
            if (y < bottom) {
                snprintf(buf, sizeof(buf), "now %s down / %s up   peak D %s   U %s",
                         FormatRate(h.dl[last]).c_str(),
                         FormatRate(h.ul[last]).c_str(),
                         FormatRate(dlMax).c_str(), FormatRate(ulMax).c_str());
                emitDim(buf);
            }
        }
        if (y < bottom) y++;
    }

    if (data.hasBluetooth) {
        section(Tr("panel.bluetooth"));
        char btBuf[64];
        if (data.btPowerOn) snprintf(btBuf, sizeof(btBuf), Tr("bt.on"), data.btDeviceCount);
        else snprintf(btBuf, sizeof(btBuf), "%s", Tr("bt.off"));
        std::string head = btBuf;
        if (!data.btChipset.empty()) head += "   Chip " + data.btChipset;
        if (!data.btFirmware.empty()) head += "   FW " + data.btFirmware;
        emit(head);

        int pairedIdle = 0;
        for (const auto& d : data.btDevices) {
            if (!d.connected) { ++pairedIdle; continue; }
            std::string line = d.name;
            if (!d.type.empty()) line += "  " + d.type;
            if (!d.battery.empty()) line += "  " + d.battery;
            if (d.rssi < 0) {
                const int pct = BtSignalPercent(d.rssi);
                if (pct >= 0) {
                    line += "  Signal " + std::to_string(pct) + "% (" +
                            std::to_string(d.rssi) + "dBm)";
                }
            }
            emit(line);
        }
        if (pairedIdle > 0) {
            snprintf(buf, sizeof(buf), Tr("bt.paired"), pairedIdle);
            emitDim(buf);
        }
    }

    mvwprintw(stdscr, y0 + H - 2, x0 + 3, "%s",
              utf8_truncate(Tr("details.close"), W - 6).c_str());
}

// Full-screen splash for the first collection round. Deliberately minimal:
// title, percentage, progress bar, quit hint. The dashboard only appears once
// every collector has reported, so nobody sees a frame full of empty panels.
void TuiApp::RenderLoadingScreen(int rows, int cols, int done, int total) {
    erase();
    const long long nowMs = SteadyNowMs();
    if (splashStartMs_ == 0) splashStartMs_ = nowMs;
    const int pct = total > 0 ? done * 100 / total : 100;

    char label[64];
    snprintf(label, sizeof(label), "LOADING %d%%", pct);

    // Place the loading block around three quarters of the way down the
    // terminal, clear of the center where the dashboard will unfold.
    int y = (rows * 3) / 4;
    if (y > rows - 4) y = (std::max)(1, rows - 4);
    if (y < 1) y = 1;

    mvwprintw(stdscr, y, (std::max)(1, (cols - utf8_display_width(label)) / 2),
              "%s", label);

    const int barW = (std::max)(10, (std::min)(40, cols - 10));
    const int nFill = pct * barW / 100;
    const int barX = (std::max)(1, (cols - barW) / 2);
    int bx = barX;
    for (int i = 0; i < nFill; ++i) mvwaddstr(stdscr, y + 1, bx++, barFill_.c_str());
    wattron(stdscr, A_DIM);
    for (; bx < barX + barW; ++bx) mvwaddstr(stdscr, y + 1, bx, barTrack_.c_str());
    wattroff(stdscr, A_DIM);

    // The percentage only moves when a sampler completes, which happens on
    // the sampling cadence. A marker sweeping the track shows that the
    // process is alive between those steps; it is an animation, so it is
    // suppressed while interface animations are disabled.
    if (uiOptions_.animations) {
        const long long elapsedMs = (nowMs > splashStartMs_) ? (nowMs - splashStartMs_) : 0;
        const int marker = barX + static_cast<int>((elapsedMs / 120) % barW);
        wattron(stdscr, A_REVERSE);
        mvwaddch(stdscr, y + 1, marker, ' ');
        wattroff(stdscr, A_REVERSE);
    }

    const std::string hint = Tr("hint.quit");
    if (y + 3 < rows) {
        wattron(stdscr, A_DIM);
        mvwprintw(stdscr, y + 3,
                  (std::max)(1, (cols - utf8_display_width(hint)) / 2), "%s", hint.c_str());
        wattroff(stdscr, A_DIM);
    }

    // Never park the cursor on the bottom-right corner (see the dashboard
    // note about the curses wrap loop).
    move(0, 0);
}

// Focus order is draw order: the left column top-down, then the right
// column. Only panels that actually rendered are registered, so Tab skips
// the ones a short terminal or missing hardware dropped this frame.
void TuiApp::RegisterPanel(PanelId id, int y, int x, int w, int h) {
    if (h <= 0 || w <= 0) return;
    panelHits_.push_back({id, y, x, w, h});
}

bool TuiApp::IsActionablePanel(PanelId id) const {
    switch (id) {
    case PanelId::Sidebar:
    case PanelId::Cpu:
    case PanelId::Gpu:
    case PanelId::Memory:
    case PanelId::Process:
    case PanelId::Power:
    case PanelId::Disk:
    case PanelId::Network:
        return true;
    default:
        return false;
    }
}

bool TuiApp::OpenSidebarTarget(int item) {
    detailAnimFrame_ = 0;
    switch (item) {
    case 0:   // Dashboard: already the active view
        return false;
    case 1:
        cpuPage_ = true;
        break;
    case 2:
        gpuPage_ = true;
        break;
    case 3:
        memoryPage_ = true;
        break;
    case 4:
        diskDetailIndex_ = 0;
        diskPage_ = true;
        break;
    case 5:
        networkPage_ = true;
        break;
    case 6: {
        std::lock_guard<std::mutex> lock(dataMutex_);
        const std::vector<int> rows = FilteredProcessIndices(data_);
        if (!rows.empty()) {
            bool selected = false;
            for (int r : rows) {
                if (data_.topProcesses[r].pid == selPid_) { selected = true; break; }
            }
            if (!selected) selPid_ = data_.topProcesses[rows[0]].pid;
        }
        procListPage_ = true;
        procListScroll_ = 0;
        procFilterEdit_ = false;
        break;
    }
    case 7:
        batteryPage_ = true;
        break;
    case 8:
        if (!caps_.inlineLogPage) return false;
        logPage_ = true;
        if (mouseIsTty_ && mouseMask_ != 0) {
            mousemask(static_cast<mmask_t>(mouseMask_), nullptr);
        }
        lastLogRows_ = 0;
        break;
    case 9: {
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            draftSettings_ = serverSettings_;
        }
        settingsFocus_ = 0;
        urlCursor_ = static_cast<int>(draftSettings_.url.size());
        enrollCursor_ = static_cast<int>(draftSettings_.enroll.size());
        langOnOpen_ = g_lang;
        draftLang_ = g_lang;
        draftUiOptions_ = uiOptions_;
        settingsPage_ = true;
        settingsAnimFrame_ = 0;
        logPage_ = false;
        curs_set(1);
        break;
    }
    case 10:
        helpPage_ = true;
        break;
    default:
        return false;
    }
    clear();
    touchwin(stdscr);
    return true;
}

void TuiApp::CyclePanelFocus(int dir) {
    if (panelHits_.empty()) return;
    const int n = static_cast<int>(panelHits_.size());
    int cur = -1;
    for (int i = 0; i < n; ++i) {
        if (panelHits_[i].id == focusedPanel_) { cur = i; break; }
    }
    if (cur < 0) {
        // Focus sits on a panel that is not on screen: enter at the near end,
        // skipping read-only panels that have no detail view.
        for (int step = 0; step < n; ++step) {
            const int idx = (dir >= 0) ? step : (n - 1 - step);
            if (IsActionablePanel(panelHits_[idx].id)) {
                focusedPanel_ = panelHits_[idx].id;
                return;
            }
        }
        return;
    }
    for (int step = 1; step <= n; ++step) {
        const int idx = ((cur + dir * step) % n + n) % n;
        if (IsActionablePanel(panelHits_[idx].id)) {
            focusedPanel_ = panelHits_[idx].id;
            return;
        }
    }
}

// Minimal mouse (B direction): translate one mouse event into the keyboard
// action a user would have typed. Every existing handler stays the source
// of truth — mouse is only an input shim:
//   click a panel             -> focus it (dashboard only)
//   click a process row       -> focus the list and select that row
//   click the Connections row -> 'c' (client list)
//   wheel                     -> move the process selection / scroll the log
// Clicking is gated on the dashboard being the visible surface: on any page the
// list geometry below is left over from the last dashboard frame, and acting on
// it moved the dashboard selection from behind the page the user was reading.
int TuiApp::MapMouseEvent(int rows, int cols) {
#ifdef KEY_MOUSE
    auto readMouse = [](MEVENT* ev) {
        return getmouse(ev);
    };
    MEVENT mev;
    if (readMouse(&mev) != OK) return ERR;
    (void)cols;

#ifdef REPORT_MOUSE_POSITION
    // Pointer-motion report: remember where the pointer is and fold any
    // further queued motion reports into it. A fast
    // sweep sends hundreds, and the main loop reads one event per frame, so
    // keys would otherwise queue up behind them. A report that carries a button,
    // or a real key, is put back for the next frame.
    if (!(mev.bstate & ALL_MOUSE_EVENTS)) {
        g_hoverX = mev.x;
        g_hoverY = mev.y;
        for (;;) {
            const int nx = getch();
            if (nx == ERR) break;
            if (nx == KEY_MOUSE) {
                MEVENT m2;
                if (readMouse(&m2) == OK) {
                    // Any report carries a position; accept it even when a
                    // button is held, so a drag keeps the cue under the
                    // pointer instead of freezing it at the press point.
                    g_hoverX = m2.x;
                    g_hoverY = m2.y;
                    if (!(m2.bstate & ALL_MOUSE_EVENTS)) continue;
                    ungetmouse(&m2);   // queues KEY_MOUSE itself
                    break;
                }
            }
            ungetch(nx);
            break;
        }
        return ERR;
    }
#endif

    // Any button or wheel report can move focus, selection or scroll. The
    // pure-motion branch above already returned, so mark the next frame dirty.
    g_frameDirty = true;

    const bool detailPage = cpuPage_ || gpuPage_ || memoryPage_ || diskPage_ ||
                            batteryPage_ || networkPage_ || procPage_ || procListPage_;
    const bool dashboardActive = !logPage_ && !settingsPage_ && !helpPage_ &&
                                 !connListPage_ && !detailPage;

    // Sidebar clicks are live on every page, not just the dashboard: the
    // sidebar is persistent chrome drawn beside the open page. Close the
    // current page first, then hand ' ' to the dashboard handler so the
    // clicked item opens exactly as a keyboard activation would.
    if (SidebarVisible(cols) &&
        (mev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED)) &&
        mev.x >= kSidebarX && mev.x < kSidebarX + kSidebarWidth) {
        const int item = mev.y - kSidebarTop;
        if (item >= 0 && item < SidebarItemsVisible(rows)) {
            if (settingsPage_) {
                g_lang = langOnOpen_;
                settingsPage_ = false;
                curs_set(0);
            }
            if (logPage_) {
                if (mouseIsTty_) mousemask(static_cast<mmask_t>(mouseMask_), nullptr);
                logPage_ = false;
            }
            helpPage_ = false;
            connListPage_ = false;
            cpuPage_ = false;
            gpuPage_ = false;
            memoryPage_ = false;
            diskPage_ = false;
            batteryPage_ = false;
            procPage_ = false;
            procListPage_ = false;
            procFilterEdit_ = false;
            networkPage_ = false;
            focusedPanel_ = PanelId::Sidebar;
            sidebarIndex_ = item;
            clear();
            touchwin(stdscr);
            // Open the target directly in this frame so no dashboard frame
            // flashes between the old page and the new one.
            OpenSidebarTarget(item);
            return ERR;
        }
        return ERR;
    }

    // Enlarged process table: click selects a row, double-click opens that
    // row's details (same as Enter on the keyboard).
    if (procListPage_ &&
        (mev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED))) {
        const int contentX = SidebarReserveFor(cols);
        const int nameX = contentX + 3;
        const int innerW = cols - contentX - 6;
        const int listTop = 4;
        const int listBottom = rows - 4;
        if (mev.y >= listTop && mev.y <= listBottom &&
            mev.x >= nameX && mev.x < nameX + innerW) {
            std::lock_guard<std::mutex> lock(dataMutex_);
            const std::vector<int> rowsView = FilteredProcessIndices(data_);
            const int idx = procListScroll_ + (mev.y - listTop);
            if (idx >= 0 && idx < static_cast<int>(rowsView.size())) {
                const auto& picked = data_.topProcesses[rowsView[idx]];
                selPid_ = picked.pid;
                if (mev.bstate & BUTTON1_DOUBLE_CLICKED) {
                    procPageEntry_ = picked;
                    procPage_ = true;
                }
            }
        }
        return ERR;
    }

#if defined(BUTTON4_PRESSED) && defined(BUTTON5_PRESSED)
    // Wheel. Coalesce every queued notch into one move first: a fast gesture
    // can queue dozens of reports, and replaying them one per frame made the
    // list chase the scroll for seconds after the user stopped.
    if (mev.bstate & (BUTTON4_PRESSED | BUTTON5_PRESSED)) {
        int steps = (mev.bstate & BUTTON4_PRESSED) ? -1 : 1;
        for (;;) {
            const int nx = getch();
            if (nx == ERR) break;
            if (nx == KEY_MOUSE) {
                MEVENT m2;
                if (readMouse(&m2) == OK &&
                    (m2.bstate & (BUTTON4_PRESSED | BUTTON5_PRESSED))) {
                    steps += (m2.bstate & BUTTON4_PRESSED) ? -1 : 1;
                    continue;
                }
                ungetmouse(&m2);
                break;
            }
            ungetch(nx);
            break;
        }
        // The wheel acts on the panel under the pointer, not on whatever the
        // pointer happens to be over: scrolling the process list from the
        // temperature panel is a surprise, not a shortcut.
        bool overProcessPanel = false;
        bool overDiskPanel = false;
        for (const auto& p : panelHits_) {
            if (p.id == PanelId::Process &&
                mev.y >= p.y && mev.y < p.y + p.h &&
                mev.x >= p.x && mev.x < p.x + p.w) {
                overProcessPanel = true;
                break;
            }
            if (p.id == PanelId::Disk &&
                mev.y >= p.y && mev.y < p.y + p.h &&
                mev.x >= p.x && mev.x < p.x + p.w) {
                overDiskPanel = true;
                break;
            }
        }
        if (procListPage_) {
            std::lock_guard<std::mutex> lock(dataMutex_);
            const std::vector<int> rows = FilteredProcessIndices(data_);
            const int n = static_cast<int>(rows.size());
            if (n > 0) {
                int idx = -1;
                for (int i = 0; i < n; ++i) {
                    if (data_.topProcesses[rows[i]].pid == selPid_) { idx = i; break; }
                }
                if (idx < 0) idx = (steps > 0) ? 0 : n - 1;
                else idx = (std::max)(0, (std::min)(n - 1, idx + steps));
                selPid_ = data_.topProcesses[rows[idx]].pid;
            }
        } else if (dashboardActive && overProcessPanel && procListY_ >= 0) {
            focusedPanel_ = PanelId::Process;
            std::lock_guard<std::mutex> lock(dataMutex_);
            const std::vector<int> rows = FilteredProcessIndices(data_);
            const int n = static_cast<int>(rows.size());
            if (n > 0) {
                int idx = -1;
                for (int i = 0; i < n; ++i) {
                    if (data_.topProcesses[rows[i]].pid == selPid_) { idx = i; break; }
                }
                if (idx < 0) idx = (steps > 0) ? 0 : n - 1;
                else idx = (std::max)(0, (std::min)(n - 1, idx + steps));
                selPid_ = data_.topProcesses[rows[idx]].pid;
            }
        } else if (dashboardActive && overDiskPanel && diskVisibleRows_ > 0) {
            focusedPanel_ = PanelId::Disk;
            diskScroll_ += steps;
            if (diskScroll_ < 0) diskScroll_ = 0;
            if (diskScroll_ > diskScrollMax_) diskScroll_ = diskScrollMax_;
        } else if (logPage_) {
            logScrollOffset_ -= steps;
            if (logScrollOffset_ < 0) logScrollOffset_ = 0;
            logFollow_ = (logScrollOffset_ == 0);
        }
        return ERR;
    }
#endif

    if (dashboardActive &&
        (mev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED))) {
        // Any click inside a panel drawn last frame focuses it. The list
        // check below runs afterwards: it also moves the row selection, and
        // its rectangle lies inside the registered process panel.
        for (const auto& p : panelHits_) {
            if (mev.y >= p.y && mev.y < p.y + p.h &&
                mev.x >= p.x && mev.x < p.x + p.w) {
                if (IsActionablePanel(p.id)) focusedPanel_ = p.id;
                if (p.id == PanelId::Sidebar) {
                    const int item = mev.y - kSidebarTop;
                    if (item < 0 || item >= kSidebarItemCount) return ERR;
                    sidebarIndex_ = item;
                    return ' ';   // single click activates the nav item
                }
                break;
            }
        }
        // Double-click on a panel with a detail view opens it: hand the
        // keyboard handler the same synthetic key the keyboard would send.
        if ((mev.bstate & BUTTON1_DOUBLE_CLICKED) &&
            (focusedPanel_ == PanelId::Cpu || focusedPanel_ == PanelId::Gpu ||
             focusedPanel_ == PanelId::Memory || focusedPanel_ == PanelId::Disk ||
             focusedPanel_ == PanelId::Power || focusedPanel_ == PanelId::Network)) {
            return ' ';
        }
        // Scrollbar clicks: clicking the track above/below the thumb pages the
        // list. The selection is dropped so the next DrawProcessPanel does not
        // pull the view straight back to the previously selected row.
        if (procBarX_ >= 0 && mev.x == procBarX_ && mev.y >= procBarTop_ &&
            mev.y < procBarTop_ + procBarH_) {
            const int rel = mev.y - procBarTop_;
            if (rel < procBarThumbTop_) {
                procScroll_ -= procBarPage_;
                selPid_ = 0;
            } else if (rel >= procBarThumbTop_ + procBarThumbH_) {
                procScroll_ += procBarPage_;
                selPid_ = 0;
            }
            if (procScroll_ < 0) procScroll_ = 0;
            if (procScroll_ > procBarMaxScroll_) procScroll_ = procBarMaxScroll_;
            return ERR;
        }
        // Click inside the Top Processes list region (geometry cached by
        // DrawProcessPanel every frame).
        if (procListY_ >= 0 && mev.y > procListY_ &&
            mev.y <= procListY_ + procListCount_ &&
            mev.x >= procListX0_ && mev.x < procListX0_ + procListW_) {
            const int idx = procScroll_ + (mev.y - procListY_ - 1);
            {
                std::lock_guard<std::mutex> lock(dataMutex_);
                const std::vector<int> rows = FilteredProcessIndices(data_);
                if (idx >= 0 && idx < static_cast<int>(rows.size())) {
                    selPid_ = data_.topProcesses[rows[idx]].pid;
                }
            }
            return ERR;   // handled — the next frame paints the selection
        }
        // Click on the bottom Connections status row -> client list ('c').
        if (mev.y == rows - 4 && mev.x >= 1 && mev.x < cols - 1) {
            connListPage_ = true;
            clear();
            return ERR;
        }
        return ERR;
    }
#else
    (void)rows;
    (void)cols;
#endif
    return ERR;
}

namespace {
// A debugger stops the process with SIGSTOP and resumes it with SIGCONT. The
// screen may have been painted over by anything else meanwhile, and keys typed
// at the debugger prompt are queued for us; both are cleared on resume so the
// TUI repaints from scratch instead of drawing onto a stale screen.
volatile std::sig_atomic_t g_tuiResumed = 0;
extern "C" void TuiResumeHandler(int) { g_tuiResumed = 1; }

bool RunningUnderDebugger() {
#if defined(__APPLE__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    struct kinfo_proc info{};
    size_t size = sizeof(info);
    if (sysctl(mib, 4, &info, &size, nullptr, 0) != 0) return false;
    return (info.kp_proc.p_flag & P_TRACED) != 0;
#elif defined(__linux__)
    std::FILE* f = std::fopen("/proc/self/status", "r");
    if (!f) return false;
    char line[256];
    bool traced = false;
    while (std::fgets(line, sizeof(line), f)) {
        if (std::strncmp(line, "TracerPid:", 10) == 0) {
            traced = std::atoi(line + 10) != 0;
            break;
        }
    }
    std::fclose(f);
    return traced;
#else
    return false;
#endif
}
}  // namespace

void TuiApp::Run() {
    tcmt::SetCurrentThreadName("tui");
#ifdef _WIN32
    // UCRT's UTF-8 locale is ".UTF-8"; the glibc-style name fails on MSVC.
    // notcurses handles UTF-8 output itself, but keeping the CRT locale UTF-8
    // avoids narrow-string conversions falling back to the ANSI code page.
    if (!std::setlocale(LC_ALL, ".UTF-8")) std::setlocale(LC_ALL, "en_US.UTF-8");
#else
    setlocale(LC_ALL, "");
#endif

    // Downgrade switches (#11), read once at startup:
    //   NO_COLOR      — any non-empty value disables color output.
    //   TCMT_ASCII=1  — ASCII glyphs (sparkline levels, degree signs). Also
    //                   forced when the active locale is not UTF-8, where
    //                   multibyte glyphs cannot be trusted to render.
    const char* noColorEnv = std::getenv("NO_COLOR");
    noColor_ = (noColorEnv != nullptr) && (*noColorEnv != '\0');
    const char* asciiEnv = std::getenv("TCMT_ASCII");
    // Copy immediately: setlocale() returns a pointer into the CRT's internal
    // buffer, which a later setlocale() call (initscr, another thread) rewrites.
    const char* curLocaleRaw = std::setlocale(LC_ALL, nullptr);
    const std::string curLocaleCopy(curLocaleRaw ? curLocaleRaw : "");
    const char* curLocale = curLocaleCopy.empty() ? nullptr : curLocaleCopy.c_str();
    // UCRT may report the locale as "...65001" instead of "...UTF-8", so the
    // code page number counts as well.
#ifdef _WIN32
    // What decodes our output is the console code page (main_windows.cpp sets it to
    // UTF-8). The CRT locale can still be the ANSI one, which used to force
    // the whole UI into ASCII fallback even though every glyph rendered.
    const bool utf8Console = GetConsoleOutputCP() == 65001;
#else
    const bool utf8Console = false;
#endif
    // notcurses forces the console to UTF-8 (SetConsoleOutputCP/SetConsoleCP)
    // and verifies it before the first frame, so the locale/code-page probe
    // must not gate glyphs here: render UTF-8 unconditionally.
    (void)utf8Console;
    const bool utf8Locale = true;
    // i18n: TCMT_LANG > ui.language from config > en; non-UTF-8 forces en.
    // The locale is not a fallback, so an install with no saved choice is
    // English even on a Chinese system.
    I18nSelect(std::getenv("TCMT_LANG"), configuredLang_.c_str(), utf8Locale);
    asciiMode_ = (asciiEnv != nullptr && std::strcmp(asciiEnv, "0") != 0) || !utf8Locale;
    Logger::Debug(std::string("TUI: locale=") + (curLocale ? curLocale : "(null)") +
                  " ascii=" + (asciiMode_ ? "1" : "0") +
                  " TCMT_ASCII=" + (asciiEnv ? asciiEnv : "(unset)"));
    if (asciiMode_) {
        sparkChars_ = " .:-=+*#";    // 8 ink-ascending levels, index 0 = empty
        degSuffixTemp_ = "C";
        degSuffixAngle_ = "deg";
        upArrow_ = "^";
        downArrow_ = "v";
        segShade_ = "-";
        barFill_ = "=";
        barTrack_ = "-";
    }
#if defined(_WIN32)
    // The legacy console host draws the shade glyph (U+2591) as a dotted
    // matrix, and ClearType turns a whole bar of them into coloured moire.
    // Windows Terminal gets the glyphs; anything else (conhost, including the
    // VS debug console) gets crisp ASCII bars. A self-hosted ConPTY still
    // renders on the outer classic console, so TCMT_CONPTY keeps ASCII there.
    if (!tcmt_IsWindowsTerminalHost()) {
        asciiMode_ = true;
        sparkChars_ = " .:-=+*#";
        degSuffixTemp_ = "C";
        degSuffixAngle_ = "deg";
        upArrow_ = "^";
        downArrow_ = "v";
        segShade_ = "-";
        barFill_ = "=";
        barTrack_ = "-";
    }
#endif

#ifndef _WIN32
    // A debugger launched from an IDE often has no usable TERM (VS Code's
    // integrated console reports "unknown"), and the backend then aborts
    // before the first frame. Treat it like a plain xterm instead of exiting.
    const char* termEnv = std::getenv("TERM");
    if (!termEnv || !*termEnv || std::strcmp(termEnv, "unknown") == 0 ||
        std::strcmp(termEnv, "dumb") == 0) {
        Logger::Warn(std::string("TUI: TERM=") + (termEnv ? termEnv : "(unset)") +
                     ", falling back to xterm-256color");
        setenv("TERM", "xterm-256color", 1);
    }

    // Resume (SIGCONT) is what a debugger sends on continue; repaint then.
    struct sigaction resumeAction{};
    resumeAction.sa_handler = TuiResumeHandler;
    sigemptyset(&resumeAction.sa_mask);
    resumeAction.sa_flags = SA_RESTART;
    sigaction(SIGCONT, &resumeAction, nullptr);
#endif
    if (RunningUnderDebugger()) {
        Logger::Info("TUI: running under a debugger; the screen repaints after each continue");
    }

    if (!initscr()) {
        Logger::Error("TUI: initscr() failed; no usable terminal");
        running_ = false;
        return;
    }
    cursesActive_ = true;
    ESCDELAY = 25;   // 25ms Esc timeout (default 1000ms) — fix "half-exit" feel

    consoleMode_ = asciiMode_ ? "ASCII" : "UTF-8";
#ifdef _WIN32
    // Show the locale that triggered the downgrade; without it the status row
    // only says "ASCII" and the cause has to be guessed.
    if (asciiMode_ && curLocale)
        consoleMode_ += std::string(" (locale=") + curLocale + ")";
#endif
#ifdef _WIN32
    // notcurses draws into the console directly, so detect the host from the
    // environment, process ancestry and console window class; a self-hosted
    // ConPTY (TCMT_CONPTY) always renders on the outer classic console.
    consoleMode_ += std::string(" / ") +
        (tcmt_IsWindowsTerminalHost() ? "Windows Terminal" : "console");
#endif

    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    nodelay(stdscr, TRUE);

    // Minimal mouse: terminals that report (iTerm2, Kitty, Alacritty, tmux,
    // Windows Terminal) get clicks and wheel; terminals that do not simply
    // stay keyboard-only. Enable always — no downside where the terminal does
    // not report.
    // Pointer-position reports drive the hover cue on panel titles, process
    // rows and the Connections row. Terminals that do not send them simply
    // never show the cue.
    // Xcode's debug console and other captured stdout are not a terminal: the
    // mouse-tracking escapes would be printed as text and pile up there, so
    // only turn mouse reporting on for a real tty.
#ifdef _WIN32
    const bool stdoutIsTty = _isatty(_fileno(stdout)) != 0;
#else
    const bool stdoutIsTty = isatty(STDOUT_FILENO) != 0;
#endif
    mouseIsTty_ = stdoutIsTty;
    mmask_t mouseMask = stdoutIsTty ? ALL_MOUSE_EVENTS : 0;
    if (stdoutIsTty) mouseMask |= REPORT_MOUSE_POSITION;
    mouseMask_ = mouseMask;
    if (stdoutIsTty) mousemask(mouseMask, nullptr);
    // Keep mouse reporting on the log page as well: the persistent sidebar
    // and the wheel are mouse-driven there. (Ctrl/Cmd+Shift-drag still
    // selects text in most terminals in mouse-reporting mode.)
    auto syncLogMouse = [&](bool) {
        if (stdoutIsTty && mouseMask != 0) mousemask(mouseMask, nullptr);
    };

    InitColors();

    getmaxyx(stdscr, termRows_, termCols_);

    // Dashboard dirty-frame tracking: the loop polls input every 30 ms, but
    // only rebuilds and renders the dashboard when its inputs changed.
    bool lastFrameWasDashboard = false;
    int64_t lastDrawnUpdateUs = -1;
    int lastDrawnHoverX = -1;
    int lastDrawnHoverY = -1;
    int lastDrawnRows = 0;
    int lastDrawnCols = 0;
    int64_t lastDrawnStaleSec = -1;

    while (running_.load()) {
        g_hoverEnabled = uiOptions_.hover;
        if (!g_hoverEnabled) ClearHover();
        int rows = termRows_, cols = termCols_;
        bool forceRepaint = false;

        // Detect terminal resize: notcurses delivers the resize as an
        // NCKEY_RESIZE input event, which NotcursesCompat records for
        // is_termresized().
        if (is_termresized()) {
            resizeterm(0, 0);
            getmaxyx(stdscr, rows, cols);
            termRows_ = rows;
            termCols_ = cols;
            clearok(stdscr, TRUE);
            forceRepaint = true;
        }
        getmaxyx(stdscr, rows, cols);

        // Back from a debugger stop: drop keys typed at its prompt and force a
        // full repaint, since the terminal contents are no longer ours.
        if (g_tuiResumed) {
            g_tuiResumed = 0;
            flushinp();
            clearok(stdscr, TRUE);
            forceRepaint = true;
        }

        int ch = getch();
        bool inputEvent = (ch != ERR);

#ifdef KEY_MOUSE
        // Minimal mouse shim: translate the event into the keyboard action
        // before any handler sees it (see MapMouseEvent for the mapping).
        if (ch == KEY_MOUSE) {
            ch = MapMouseEvent(rows, cols);
            inputEvent = inputEvent || g_frameDirty;
            g_frameDirty = false;
        }
#endif

#ifdef REPORT_MOUSE_POSITION
        // Any key means the keyboard has the floor: drop the hover cue rather
        // than leave a row bold at a position the pointer may have left.
        if (ch != ERR) ClearHover();
#endif

        // Ctrl+C quits from any screen, including detail pages, settings,
        // help and the process filter. Modal pages otherwise keep the key for
        // their own input handling, so an impatient Ctrl+C looked like a hang.
        if (ch == 3
#ifdef KEY_BREAK
            || ch == KEY_BREAK
#endif
        ) {
            ctrlCQuit_ = true;
            running_ = false;
            break;
        }

        // Process filter, handled before every other key: while the field is
        // open it owns the keyboard (so 'q' types q, it does not quit). Enter
        // keeps the text and closes the field, Esc closes and clears it; with
        // the field closed Esc clears a set filter before it means "back".
        // ch is then blanked so no handler downstream acts on the same key.
        const bool onDashboard = !logPage_ && !settingsPage_ && !helpPage_ &&
            !connListPage_ && !cpuPage_ && !gpuPage_ && !memoryPage_ && !diskPage_ &&
            !batteryPage_ && !networkPage_ && !procPage_ && !procListPage_;
        if (procFilterEdit_ && !procListPage_) {
            const bool enterKey = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
                || ch == KEY_ENTER
#endif
            );
            if (ch == 27) {
                // Esc closes the field and drops the filter in one press; the
                // help page promises "Esc clears", so requiring a second Esc
                // to see the full list again was a lie.
                procFilter_.clear();
                procFilterEdit_ = false;
            } else if (enterKey) {
                procFilterEdit_ = false;
            } else if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
                // Drop one UTF-8 code point, continuation bytes first.
                while (!procFilter_.empty() &&
                       (static_cast<unsigned char>(procFilter_.back()) & 0xC0) == 0x80) {
                    procFilter_.pop_back();
                }
                if (!procFilter_.empty()) procFilter_.pop_back();
            } else if (ch >= 32 && ch != 127 && ch < 256 && procFilter_.size() < 64) {
                // Raw bytes, not code points: UTF-8 input arrives one byte at
                // a time here, and backspace above drops the whole code point.
                procFilter_.push_back(static_cast<char>(ch));
            }
            selPid_ = -1;
            procScroll_ = 0;
            ch = ERR;
        } else if (onDashboard && ch == '/' && focusedPanel_ == PanelId::Process) {
            procFilterEdit_ = true;
            selPid_ = -1;
            procScroll_ = 0;
            ch = ERR;
        } else if (onDashboard && ch == 27 && !procFilter_.empty()) {
            procFilter_.clear();
            selPid_ = -1;
            procScroll_ = 0;
            ch = ERR;
        }

        // While a page owns the screen the dashboard is not drawn, so its
        // cached list geometry is stale: drop it, and no mouse event can
        // address a rectangle that is not on screen. The pointer hover
        // position itself stays valid: pages and the persistent sidebar
        // highlight the row under it.
        if (settingsPage_ || helpPage_ || connListPage_ || logPage_ || cpuPage_ ||
            gpuPage_ || memoryPage_ || diskPage_ || batteryPage_ || networkPage_ || procPage_ ||
            procListPage_) {
            procListY_ = -1;
            procBarX_ = -1;
            lastFrameWasDashboard = false;
        }

        // Settings page is modal: Esc cancels, Enter saves — never quits.
        // 30 ms ≈ 33 fps is plenty for a form; the old 10 ms burned CPU
        // repainting the same dialog.
        if (settingsPage_) {
            RenderSettingsPage(rows, cols, ch);
            if (settingsPage_) {
                ApplyPageRevealMask(settingsAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 9);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        // Help page is a modal overlay like Settings. Checked before the
        // global quit handler so q inside help closes the page, not the app.
        if (helpPage_) {
            RenderHelpPage(rows, cols, ch);
            if (helpPage_) DrawSidebarChrome(rows, cols, 10);
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        // Connections list overlay ('c') — the compact bottom chip expands
        // into one row per live client. Same modal semantics.
        if (connListPage_) {
            RenderConnectionsList(rows, cols, ch);
            if (connListPage_) DrawSidebarChrome(rows, cols, 0);
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        // CPU details overlay — Space on the focused CPU panel, or a
        // double-click on it. Same modal semantics as the other pages.
        if (cpuPage_) {
            RenderCpuDetails(rows, cols, ch);
            if (cpuPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 1);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (gpuPage_) {
            RenderGpuDetails(rows, cols, ch);
            if (gpuPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 2);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (memoryPage_) {
            RenderMemoryDetails(rows, cols, ch);
            if (memoryPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 3);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (diskPage_) {
            RenderDiskDetails(rows, cols, ch);
            if (diskPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 4);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (batteryPage_) {
            RenderBatteryDetails(rows, cols, ch);
            if (batteryPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 7);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        // Process detail overlay — Space or Enter on a Top Processes row.
        // Read-only: it shows what the row already carried and offers no
        // action on the process itself.
        if (procPage_) {
            // Keep the open page live: the list refreshes every few seconds,
            // so follow the same pid and let the numbers move. If the process
            // dropped out of the top list (exited or stopped sampling) the
            // last snapshot stays on screen.
            {
                std::lock_guard<std::mutex> lock(dataMutex_);
                for (const auto& e : data_.topProcesses) {
                    if (e.pid == procPageEntry_.pid) {
                        procPageEntry_ = e;
                        break;
                    }
                }
            }
            RenderProcessDetails(rows, cols, ch);
            if (procPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 6);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (procListPage_) {
            RenderProcessList(rows, cols, ch);
            if (procListPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 6);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        if (networkPage_) {
            RenderNetworkDetails(rows, cols, ch);
            if (networkPage_) {
                ApplyPageRevealMask(detailAnimFrame_, rows, cols, uiOptions_.animations);
                DrawSidebarChrome(rows, cols, 5);
            }
            refresh();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }

        // Esc is "back": from the log page it returns to the dashboard; on
        // the dashboard it is inert. q is the only quit key.
        // Ctrl+C may arrive as a key (0x03) instead of firing CTRL_C_EVENT —
        // treat it as quit so the TUI exits cleanly.
        if (ch == 'q' || ch == 'Q' || ch == 3
#ifdef KEY_BREAK
            || ch == KEY_BREAK
#endif
        ) {
            if (ch == 3
#ifdef KEY_BREAK
                || ch == KEY_BREAK
#endif
            )
                ctrlCQuit_ = true;
            running_ = false;
            break;
        }
        if (ch == 's' || ch == 'S') {
            // Open the settings page with a fresh draft of the current values.
            {
                std::lock_guard<std::mutex> lock(dataMutex_);
                draftSettings_ = serverSettings_;
            }
            settingsFocus_ = 0;
            urlCursor_ = (int)draftSettings_.url.size();
            enrollCursor_ = (int)draftSettings_.enroll.size();
            langOnOpen_ = g_lang;
            draftLang_ = g_lang;
            draftUiOptions_ = uiOptions_;
            settingsPage_ = true;
            settingsAnimFrame_ = 0;
            logPage_ = false;   // settings overlays whatever page was shown
            curs_set(1);
            clear();
        }
        if ((ch == 'u' || ch == 'U') && updateRequestHandler_) {
            updateRequestHandler_();
        }
        // The in-TUI log page is available on every platform. Tab used to
        // toggle it too; on the dashboard it now cycles panel focus, so it
        // only acts as "back" while the page is already open.
        if (caps_.inlineLogPage && (ch == 'l' || ch == 'L' || (ch == '\t' && logPage_))) {
            logPage_ = !logPage_;
            syncLogMouse(logPage_);
            clear();
            // clear() wiped the screen, so the cached paint key must not make
            // the first log frame look up to date and skip the redraw.
            if (logPage_) lastLogRows_ = 0;
            ch = ERR;   // consume: Tab must not also advance panel focus
        }
        if (ch == 27 && caps_.inlineLogPage && logPage_) {  // Esc = back to dashboard (not quit)
            logPage_ = false;
            syncLogMouse(false);
            clear();
        }
        if (ch == '?') {   // key reference — reachable from dashboard and log page
            helpPage_ = true;
            clear();
        }
        if (ch == 'c' || ch == 'C') {   // expand the Connections chip into a client list
            connListPage_ = true;
            clear();
        }
        if (rows < 24 || cols < 80) {
            erase();
            mvprintw(0, 0, Tr("sys.toosmall"), cols, rows);
            refresh();
            lastFrameWasDashboard = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        // Log page — in-process full-screen log view (L to switch back).
        // Skip the repaint when nothing changed: no key, same buffer version
        // (LogBuffer::Version()) and same terminal size. New lines repaint
        // immediately because the version counter moves; an idle scrolled
        // view stops burning CPU on erase + full redraw every frame.
        if (logPage_) {
            const bool needRedraw = (ch != ERR) || rows != lastLogRows_ || cols != lastLogCols_ ||
                                    (logBuf_ && logBuf_->Version() != lastLogVer_);
            if (needRedraw) {
                RenderLogPage(rows, cols, ch);
                DrawSidebarChrome(rows, cols, 8);
                lastLogVer_ = logBuf_ ? logBuf_->Version() : 0;
                lastLogRows_ = rows;
                lastLogCols_ = cols;
                refresh();
            }
            for (int i = 0; i < 3 && running_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            continue;
        }

        TuiData data;
        int64_t frameUpdateUs = 0;
        {
            std::lock_guard<std::mutex> lock(dataMutex_);
            data = data_;
            // lastUpdateUs_ is stored under the same lock as data_.
            frameUpdateUs = lastUpdateUs_.load();
        }

        // Splash from the very first frame: LOADING at ~3/4 height. With
        // animations enabled it stays for at least 3 seconds, then the
        // dashboard appears directly. With animations disabled there is no
        // forced hold. There is no white flash transition.
        {
            const bool animations = uiOptions_.animations;
            const bool noData = lastUpdateUs_.load() == 0;
            const bool loading = noData ||
                (data.loadTotal > 0 && data.loadDone < data.loadTotal);
            const long long nowMs = SteadyNowMs();
            if (splashStartMs_ == 0) splashStartMs_ = nowMs;
            if (loading) {
                int done = 1;
                int total = 1;
                if (noData) {
                    done = 0;
                    total = 1;
                } else if (data.loadTotal > 0) {
                    done = data.loadDone;
                    total = data.loadTotal;
                }
                splashLoadedMs_ = 0;
                RenderLoadingScreen(rows, cols, done, total);
                refresh();
                lastFrameWasDashboard = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                continue;
            }
            if (splashLoadedMs_ == 0) splashLoadedMs_ = nowMs;
            const long long holdUntil = animations
                ? (std::max)(splashStartMs_ + 3000, splashLoadedMs_)
                : splashLoadedMs_;
            if (nowMs < holdUntil) {
                int done = 1;
                int total = 1;
                if (data.loadTotal > 0) {
                    done = data.loadDone;
                    total = data.loadTotal;
                }
                RenderLoadingScreen(rows, cols, done, total);
                refresh();
                lastFrameWasDashboard = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                continue;
            }
        }

        // Tab / Shift+Tab walk the panel focus ring. The ring is the set of
        // panels drawn last frame, in draw order, so hidden panels are never
        // a stop. Mouse clicks focus a panel the same way (MapMouseEvent).
        if (ch == '\t') {
            CyclePanelFocus(1);
        }
#ifdef KEY_BTAB
        else if (ch == KEY_BTAB) {
            CyclePanelFocus(-1);
        }
#endif

        // Space and Enter both "activate" the focused panel. The panels with
        // a detail view open it; the process list opens the selected row's
        // read-only detail. Temp / Display / Accel / TPM have no
        // detail view, so the key is a deliberate no-op there — the help page
        // lists exactly the panels that have one, which is how "Space does
        // nothing" stays visible instead of looking like a swallowed key.
        // A double-click on a panel with a detail view arrives here as a
        // synthetic space (MapMouseEvent).
        const bool isEnterKey = (ch == '\n' || ch == '\r'
#ifdef KEY_ENTER
            || ch == KEY_ENTER
#endif
        );
        if (ch == ' ' || isEnterKey) {
            bool pageOpened = false;
            detailAnimFrame_ = 0;
            if (focusedPanel_ == PanelId::Process) {
                // Open the enlarged process table; Enter on one of its rows
                // opens the single-process details page.
                const std::vector<int> rows = FilteredProcessIndices(data);
                if (!rows.empty()) {
                    bool selected = false;
                    for (int r : rows) {
                        if (data.topProcesses[r].pid == selPid_) { selected = true; break; }
                    }
                    if (!selected) selPid_ = data.topProcesses[rows[0]].pid;
                }
                procListPage_ = true;
                procListScroll_ = 0;
                procFilterEdit_ = false;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Cpu) {
                cpuPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Gpu) {
                gpuPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Memory) {
                memoryPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Disk) {
                diskDetailIndex_ = 0;
                diskPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Power) {
                batteryPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Network) {
                networkPage_ = true;
                clear();
                pageOpened = true;
            } else if (focusedPanel_ == PanelId::Sidebar) {
                pageOpened = OpenSidebarTarget(sidebarIndex_);
            }
            // Mark the window dirty so the first frame of a newly opened page
            // repaints every cell.
            if (pageOpened) touchwin(stdscr);
        }

        // Dashboard-local keys need the current snapshot, so they are
        // handled here: ↑/↓ move the process selection while Top Processes
        // is the focused panel. The top list re-sorts every refresh, so the
        // selection tracks the pid — if the process leaves the list the
        // highlight clears.
        // Arrows move within what is on screen: the filter removes rows, and
        // a hidden row must not be reachable by walking off the visible end.
        const std::vector<int> view = FilteredProcessIndices(data);
        int selIdx = -1;
        if (selPid_ >= 0) {
            for (size_t i = 0; i < view.size(); ++i) {
                if (data.topProcesses[view[i]].pid == selPid_) { selIdx = static_cast<int>(i); break; }
            }
            if (selIdx < 0) selPid_ = -1;   // selected process left the top list
        }
        if (focusedPanel_ == PanelId::Sidebar) {
            if (ch == KEY_UP) {
                sidebarIndex_ = (sidebarIndex_ + kSidebarItemCount - 1) % kSidebarItemCount;
            } else if (ch == KEY_DOWN) {
                sidebarIndex_ = (sidebarIndex_ + 1) % kSidebarItemCount;
            }
        } else if (focusedPanel_ == PanelId::Process && !view.empty()) {
            // Every row is reachable now: DrawProcessPanel scrolls the list
            // to keep the selection visible.
            int last = static_cast<int>(view.size()) - 1;
            int nextIdx = selIdx;
            if (ch == KEY_UP) {
                if (selIdx > 0) nextIdx = selIdx - 1;
                else if (selIdx < 0) nextIdx = last;   // arrows enter the list from the bottom
            } else if (ch == KEY_DOWN) {
                if (selIdx >= 0 && selIdx < last) nextIdx = selIdx + 1;
                else if (selIdx < 0) nextIdx = 0;
            }
            if (nextIdx != selIdx) {
                selPid_ = data.topProcesses[view[nextIdx]].pid;
                selIdx = nextIdx;
            }
        } else if (focusedPanel_ == PanelId::Disk) {
            const int page = diskVisibleRows_ > 0 ? diskVisibleRows_ : 1;
            if (ch == KEY_UP) diskScroll_--;
            else if (ch == KEY_DOWN) diskScroll_++;
            else if (ch == KEY_PPAGE) diskScroll_ -= page;
            else if (ch == KEY_NPAGE) diskScroll_ += page;
            if (diskScroll_ < 0) diskScroll_ = 0;
            if (diskScroll_ > diskScrollMax_) diskScroll_ = diskScrollMax_;
        }

        // Idle frames: the loop polls input every 30 ms, but rebuilding the
        // whole dashboard (and rendering it through notcurses) only pays off
        // when something the dashboard shows actually changed. Skip the
        // redraw when the data snapshot, pointer hover cell, terminal size,
        // stale-second counter and dashboard state are all unchanged.
        int64_t frameStaleSec = 0;
        {
            const int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            const int64_t ageUs = (frameUpdateUs == 0) ? 0 : nowUs - frameUpdateUs;
            const int64_t staleSec = (frameUpdateUs != 0 && ageUs > kStaleAfterUs)
                ? ageUs / 1000000 : 0;
            frameStaleSec = staleSec;
            const bool unchanged =
                lastFrameWasDashboard && !inputEvent && !forceRepaint &&
                frameUpdateUs == lastDrawnUpdateUs &&
                g_hoverX == lastDrawnHoverX && g_hoverY == lastDrawnHoverY &&
                rows == lastDrawnRows && cols == lastDrawnCols &&
                staleSec == lastDrawnStaleSec;
            if (unchanged) {
                for (int i = 0; i < 3 && running_.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                continue;
            }
        }

        erase();

        // Column split. The right column holds Temps (up to four label + value
        // pairs per row), the network charts and the disk list; at 100 columns
        // an even split gave it 48 cells and temperatures paged early. Give
        // the right column a little more room until the terminal is wide
        // enough that both columns stop competing, then hand the extra width
        // back to the process names on the left.
        const bool showSidebar = cols >= kSidebarMinCols;
        const int sidebarReserve = showSidebar ? (kSidebarWidth + 1) : 0;
        const int sidebarSepCol = showSidebar ? (kSidebarX + kSidebarWidth) : -1;
        int lx = 1 + sidebarReserve;
        int innerW = cols - 3 - sidebarReserve;   // borders plus divider columns
        int leftW, rightW;
        if (cols < 100) {
            rightW = (innerW + 1) / 2;
        } else if (cols < 140) {
            rightW = innerW * 52 / 100;
        } else {
            rightW = innerW * 45 / 100;
        }
        leftW = innerW - rightW;
        int divCol = lx + leftW;
        int rx = divCol + 1;

        // === Draw structural lines FIRST ===
        // Top border
        mvhline(0, 0, ACS_HLINE, cols);
        mvhline(rows - 1, 0, ACS_HLINE, cols);

        // Side borders
        for (int r = 1; r < rows - 1; r++) {
            mvwaddch(stdscr, r, 0, ACS_VLINE);
            mvwaddch(stdscr, r, cols - 1, ACS_VLINE);
        }
        mvwaddch(stdscr, 0, 0, ACS_ULCORNER);
        mvwaddch(stdscr, 0, cols - 1, ACS_URCORNER);
        mvwaddch(stdscr, rows - 1, 0, ACS_LLCORNER);
        mvwaddch(stdscr, rows - 1, cols - 1, ACS_LRCORNER);

        // (No separator under the header: the title row + one blank row
        // separate header from content; a second full-width rule stacked
        // under the top border just doubled the chrome.)

        // Vertical divider — confined to the panel content area; the rows
        // below (status bands and bottom border) are reserved.
        // Keep the divider above the expanded status footer.
        int maxContentRow = rows - 8;
        for (int r = 1; r <= maxContentRow; r++) {
            mvwaddch(stdscr, r, divCol, ACS_VLINE);
        }
        if (showSidebar) {
            for (int r = 1; r <= maxContentRow; r++) {
                mvwaddch(stdscr, r, sidebarSepCol, ACS_VLINE);
            }
            const int labelW = kSidebarWidth - 2;
            const int itemsVisible = (std::min)(kSidebarItemCount,
                                                (std::max)(0, maxContentRow - kSidebarTop + 1));
            for (int i = 0; i < itemsVisible; ++i) {
                std::string label = Tr(kSidebarKeys[i]);
                if (utf8_display_width(label) > labelW) label = utf8_truncate(label, labelW);
                const int pad = (std::max)(0, labelW - utf8_display_width(label));
                label.append(static_cast<size_t>(pad), ' ');
                const std::string line = " " + label + " ";
                const bool active = (focusedPanel_ == PanelId::Sidebar && sidebarIndex_ == i);
                const bool hovered = g_hoverEnabled &&
                    g_hoverY == kSidebarTop + i &&
                    g_hoverX >= kSidebarX && g_hoverX < kSidebarX + kSidebarWidth;
                const chtype lit = (active || hovered) ? (A_REVERSE | A_BOLD) : 0;
                if (lit) attron(lit);
                mvwprintw(stdscr, kSidebarTop + i, kSidebarX, "%s", line.c_str());
                if (lit) attroff(lit);
            }
        }

        // === Left panels (CPU + GPU + Memory + processes) ===
        // The bottom band is rows-6..rows-2, with a separator rule on rows-7;
        // content may reach rows-8 and anything below is wiped. Row 0 is the
        // border only, so panels start at row 1.
        //
        // Layout rule (compact mode). Below kCompactRows rows the full stack
        // does not fit: on an 80x24 terminal the process list lost every
        // row and the right column lost its Temps and Power panels. Compact
        // mode keeps the same panels but changes the anchoring:
        //   - Processes is pinned so that its title, column header and
        //     kCompactProcRows rows always end above the status band. The
        //     panels above it are drawn only while they still fit in what is
        //     left, and the pinned region is wiped first so a panel that
        //     overran cannot leave fragments under the list.
        //   - The two blank spacer rows before the list are dropped.
        int maxY = rows - 7;
        const bool compact = (rows < kCompactRows);
        panelHits_.clear();   // rebuilt below: only panels drawn this frame are focusable
        if (showSidebar) {
            const int itemsVisible = (std::min)(kSidebarItemCount,
                                                (std::max)(0, maxContentRow - kSidebarTop + 1));
            if (itemsVisible > 0) {
                RegisterPanel(PanelId::Sidebar, kSidebarTop, kSidebarX,
                              kSidebarWidth, itemsVisible);
            }
        }
        int ly = 1;
        const int procTop = (std::max)(ly, maxY - kCompactProcReserve);
        // Last row the panels above the list may start on in compact mode.
        const int stackEnd = compact ? procTop : maxY;
        if (ly < stackEnd) {
            int cpuLines = DrawCpuPanel(stdscr, data, ly, lx, leftW);
            RegisterPanel(PanelId::Cpu, ly, lx, leftW, cpuLines);
            ly += cpuLines + 1;
            if (ly < stackEnd) {
                int h = DrawGpuPanel(stdscr, data, ly, lx, leftW);
                RegisterPanel(PanelId::Gpu, ly, lx, leftW, h);
                ly += h + 1;
            }
            if (ly < stackEnd) {
                int h = DrawMemoryPanel(stdscr, data, ly, lx, leftW);
                RegisterPanel(PanelId::Memory, ly, lx, leftW, h);
                ly += h;
            }
            if (!compact && ly < maxY) {
                ly += 2;  // blank rows before processes
            }
        }
        if (compact) {
            // Clear the pinned region: a panel above may have overrun it by a
            // row or two (its height is only known after it draws), and those
            // leftovers would show through the process rows, which do not
            // repaint the whole panel width.
            for (int r = procTop; r < maxY; ++r) {
                mvwhline(stdscr, r, lx, ' ', leftW);
            }
            ly = procTop;
        }
        if (ly < maxY) {
            int h = DrawProcessPanel(stdscr, data, ly, lx, leftW);
            RegisterPanel(PanelId::Process, ly, lx, leftW, h);
            ly += h;
        }
        // Per-core temps/frequencies are a detail-view thing (Space on the
        // CPU panel), not a dashboard panel: a row of C00..C15 numbers on
        // the main screen says nothing a user can act on.
        if (ly > maxY) ly = maxY;

        // === Right panels (storage / network / thermal) ===
        // A 120x40 terminal is tall enough for the full left column (and a
        // long process list) but not for ANE + Disks + Network + WiFi/BT
        // before Temps and Power. Treat the right column as short there too:
        // thermal and power rank first, ANE (a usage duplicate) is dropped,
        // and the informational panels fill whatever rows remain.
        const bool shortRight = (rows < 46);
        int ry = 1;
#if defined(TCMT_MACOS) && defined(__aarch64__)
        // ANE sits at the top of the right column in full mode, mirroring the
        // CPU/GPU usage bars on the left. No detail view, so it is not
        // focusable. Compact mode drops it: it is a usage duplicate, and the
        // two rows it takes are the rows Temps and Power need.
        if (!compact && !shortRight && ry < maxY) {
            const int h = DrawAnePanel(stdscr, data, ry, rx, rightW);
            if (h > 0) ry += h + 1;
        }
#endif
        // Compact mode leads with Temps and Power. They carry the thermal and
        // power verdict and used to be the first panels to fall off an 80x24
        // screen, because they came after Disks/Network/WiFi.
        if (compact || shortRight) {
            if (ry < maxY) {
                int h = DrawTempPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Temp, ry, rx, rightW, h);
                ry += h;
            }
            if (ry < maxY) {
                int h = DrawPowerPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Power, ry, rx, rightW, h);
                ry += h;
            }
        }
        if (ry < maxY) {
            int h = DrawDiskPanel(stdscr, data, ry, rx, rightW);
            RegisterPanel(PanelId::Disk, ry, rx, rightW, h);
            ry += h;
            if (ry < maxY) {
                ry += DrawPhysicalDiskPanel(stdscr, data, ry, rx, rightW);
            }
            if (ry < maxY) {
                h = DrawNetworkPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Network, ry, rx, rightW, h);
                ry += h;
            }
            // WiFi & Bluetooth supplementary info after Network
            if (ry < maxY) {
                ry += DrawWifiBluetoothPanel(stdscr, data, ry, rx, rightW);
            }
            // Full mode: Temps and Power rank above the informational extras,
            // so on a short terminal it is Displays/Accel/TPM that drop.
            if (!compact && !shortRight && ry < maxY) {
                h = DrawTempPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Temp, ry, rx, rightW, h);
                ry += h;
            }
            if (!compact && !shortRight && ry < maxY) {
                h = DrawPowerPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Power, ry, rx, rightW, h);
                ry += h;
            }
            if (ry < maxY) {
                h = DrawDisplayPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Display, ry, rx, rightW, h);
                ry += h;
            }
            if (ry < maxY) {
                h = DrawAccelPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Accel, ry, rx, rightW, h);
                ry += h;
            }
            if (ry < maxY) {
                h = DrawTpmPanel(stdscr, data, ry, rx, rightW);
                RegisterPanel(PanelId::Tpm, ry, rx, rightW, h);
                ry += h;
            }
        }
        if (ry > maxY) ry = maxY;

        // === Bottom status rows (GUI tier-1) ===
        // The old framed Connections + System bands (6 rows incl. two
        // separators) collapse into five compact rows, giving the panels
        // the same usable height after the header moved down:
        //   rows-7  separator rule
        //   rows-6  title · sampling cadence · key hints · stale/update notice
        //   rows-5  verdict | uptime | load | procs (plain)
        //   rows-4  [Connections] clients · push (single severity color)
        //   rows-3  [System] OS ······ battery   (battery keeps its color)
        //   rows-2  [Version] app version | Git commit
        // Content may run down to rows-8; anything below is wiped and
        // these rows repaint on top, so panel overrun can never corrupt them.
        int contentEnd = ly > ry ? ly : ry;
        if (contentEnd >= rows - 7) contentEnd = rows - 8;
        for (int r = rows - 7; r <= rows - 2; ++r) {
            mvhline(r, 0, ' ', cols);
            // The wipe also erased the side borders on these rows; put them
            // back so the frame stays closed down to the bottom rule.
            mvwaddch(stdscr, r, 0, ACS_VLINE);
            mvwaddch(stdscr, r, cols - 1, ACS_VLINE);
        }
        // Rule between the panels and the status band, drawn after the wipe
        // so a panel that overran cannot leave fragments on it.
        mvhline(rows - 7, 1, ACS_HLINE, cols - 2);
        mvwaddch(stdscr, rows - 7, 0, ACS_LTEE);
        mvwaddch(stdscr, rows - 7, cols - 1, ACS_RTEE);

        // Row rows-6: title, sampling cadence, key hints and transient notices.
        // They live on the bottom band so the top border row stays an unbroken
        // rule; on narrow terminals the hint is clipped to the space left.
        const int headerEnd = DrawHeader(stdscr, data, rows - 6);
        std::string hint = Tr("hint.settings");
        hint += " "; hint += Tr("hint.panel");
        if (caps_.inlineLogPage) { hint += " "; hint += Tr("hint.log"); }
        if (updateRequestHandler_) { hint += " "; hint += Tr("hint.update"); }
        hint += " "; hint += Tr("hint.help");
        hint += " "; hint += Tr("hint.quit");
        const int hintW = utf8_display_width(hint);
        const int rowLeft = headerEnd + 1;
        const int usableRight = cols - 2;
        const int64_t lastUs = lastUpdateUs_.load();
        const int64_t staleUs = (lastUs == 0) ? 0
            : std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count() - lastUs;
        std::string staleChip;
        if (staleUs > kStaleAfterUs) {
            staleChip = " stale " + std::to_string(staleUs / 1000000) + "s ";
        }
        const int staleChipW = utf8_display_width(staleChip);
        const std::string banner = data.updateStatus.empty()
            ? std::string() : (" " + data.updateStatus + " ");
        const int bannerW = utf8_display_width(banner);
        const int color = data.updateState == 6 ? 4
            : (data.updateState == 5 ? 2 : 3);
        const chtype bannerAttr = color == 4 ? SeverityAttr(color)
                                             : (COLOR_PAIR(color) | A_BOLD);

        int hintStart = cols;
        const int fullX = cols - hintW - 1;
        if (fullX > rowLeft) {
            // Wide layout: hint stays flush right and notices center in the
            // gap between the header and the hint.
            hintStart = fullX;
            wattron(stdscr, COLOR_PAIR(5));
            mvwprintw(stdscr, rows - 6, fullX, "%s", hint.c_str());
            wattroff(stdscr, COLOR_PAIR(5));
            int nextCol = rowLeft;
            if (!staleChip.empty() && nextCol + staleChipW < hintStart - 1) {
                wattron(stdscr, COLOR_PAIR(3));
                mvwprintw(stdscr, rows - 6, nextCol, "%s", staleChip.c_str());
                wattroff(stdscr, COLOR_PAIR(3));
                nextCol += staleChipW;
            }
            if (!banner.empty()) {
                const int zoneL = nextCol + 1;
                const int zoneR = hintStart - 2;
                if (zoneR >= zoneL) {
                    const int zoneW = zoneR - zoneL + 1;
                    int bx = zoneL + (zoneW - bannerW) / 2;
                    bx = (std::max)(zoneL, bx);
                    wattron(stdscr, bannerAttr);
                    mvwprintw(stdscr, rows - 6, bx, "%s",
                              utf8_truncate(banner, zoneR - bx + 1).c_str());
                    wattroff(stdscr, bannerAttr);
                }
            }
        } else {
            // Narrow layout: reserve the notice span first, then give the key
            // hint only the columns that remain. Truncating the hint to the
            // full free span used to leave no room at all for stale/update
            // notices at 80-100 columns.
            int nextCol = rowLeft;
            if (!staleChip.empty() && nextCol + staleChipW - 1 <= usableRight) {
                wattron(stdscr, COLOR_PAIR(3));
                mvwprintw(stdscr, rows - 6, nextCol, "%s", staleChip.c_str());
                wattroff(stdscr, COLOR_PAIR(3));
                nextCol += staleChipW;
            }
            if (!banner.empty()) {
                const int bstart = nextCol + (nextCol > rowLeft ? 1 : 0);
                const int availW = usableRight - bstart + 1;
                if (availW > 0) {
                    const int hintReserve = hint.empty() ? 0 : (std::min)(hintW, 10) + 1;
                    int showW = (std::min)(bannerW, availW);
                    if (availW - showW < hintReserve) {
                        const int capped = availW - hintReserve;
                        if (capped >= 4)
                            showW = (std::min)(showW, capped);
                    }
                    if (showW > 0) {
                        wattron(stdscr, bannerAttr);
                        mvwprintw(stdscr, rows - 6, bstart, "%s",
                                  utf8_truncate(banner, showW).c_str());
                        wattroff(stdscr, bannerAttr);
                        nextCol = bstart + showW;
                    }
                }
            }
            const int hstart = nextCol + 1;
            const int havail = usableRight - hstart + 1;
            if (havail > 0) {
                hintStart = hstart;
                wattron(stdscr, COLOR_PAIR(5));
                mvwprintw(stdscr, rows - 6, hstart, "%s",
                          utf8_truncate(hint, havail).c_str());
                wattroff(stdscr, COLOR_PAIR(5));
            }
        }

        // Row rows-5: uptime | load | processes | login user (was System line 2).
        // The user is last so a narrow terminal truncates it before the
        // machine-wide numbers; under sudo it is the only place the login
        // account is visible without leaving the dashboard.
        if (data.uptimeSeconds > 0 || data.loadAvg1 > 0 || data.processCount > 0 ||
            !data.loginUser.empty() || !consoleMode_.empty()) {
            std::string sysStr;
            if (data.uptimeSeconds > 0) {
                uint64_t days = data.uptimeSeconds / 86400;
                uint64_t hours = (data.uptimeSeconds % 86400) / 3600;
                uint64_t mins = (data.uptimeSeconds % 3600) / 60;
                sysStr += Tr("band.uptime");
                if (days > 0) sysStr += std::to_string(days) + "d ";
                sysStr += std::to_string(hours) + "h " + std::to_string(mins) + "m";
            }
            if (data.loadAvg1 > 0) {
                char buf[64];
                snprintf(buf, sizeof(buf), "%s%.2f %.2f %.2f",
                         Tr("band.load"), data.loadAvg1, data.loadAvg5, data.loadAvg15);
                sysStr += buf;
            }
            if (data.processCount > 0) {
                sysStr += Tr("band.procs") + std::to_string(data.processCount);
            }
            if (!data.loginUser.empty()) {
                sysStr += Tr("band.user") + data.loginUser;
                if (data.elevatedViaSudo) sysStr += " (sudo)";
            }
            if (!consoleMode_.empty()) {
                sysStr += Tr("band.mode") + consoleMode_;
            }
            const int verdictW = DrawVerdict(stdscr, data, rows - 5, 2);
            const int statusX = (verdictW > 0) ? (2 + verdictW + 3) : 2;
            if (verdictW > 0) {
                // Keep the verdict visually separate from the system line.
                mvwaddch(stdscr, rows - 5, 2 + verdictW + 1, ACS_VLINE);
            }
            mvwprintw(stdscr, rows - 5, statusX, "%s",
                      TrimRight(sysStr, cols - statusX - 2).c_str());
        }

        // Row rows-4: Connections + server push on one line. One severity
        // color for the whole row: red on push error, yellow while
        // connecting, green when clients are attached or uploading.
        if (data.connectionCount >= 0) {
            std::string line;
            if (data.connectionCount > 0) {
                int avaloniaCount = 0, mcpCount = 0, unknownCount = 0;
                for (auto t : data.clientTypes) {
                    if (t == 1) avaloniaCount++;
                    else if (t == 2) mcpCount++;
                    else unknownCount++;
                }
                if (avaloniaCount > 0) line += "Avalonia x" + std::to_string(avaloniaCount) + " ";
                if (mcpCount > 0) line += "MCP x" + std::to_string(mcpCount) + " ";
                if (unknownCount > 0) line += "? x" + std::to_string(unknownCount) + " ";
                if (data.httpClientCount > 0)
                    line += "Web x" + std::to_string(data.httpClientCount) + " ";
                if (!data.connectionSince.empty())
                    line += Tr("status.since") + data.connectionSince;
            } else {
                line = Tr("status.noclients");
            }
            std::string pushStr;
            int color = (data.connectionCount > 0) ? 2 : -1;
            if (!data.serverPushEnabled) {
                pushStr = Tr("push.disabled");
            } else if (data.serverStatus.rfind("blocked", 0) == 0) {
                color = 4;
                pushStr = Tr("push.blocked");
            } else {
                // The band only needs the state and how fresh it is. Device id
                // and confirmation counts live in the Connections detail page.
                std::string age = Tr("push.never");
                if (data.lastPushMs > 0) {
                    int64_t sec = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count()
                        - data.lastPushMs / 1000;
                    age = std::to_string((std::max)(int64_t(0), sec)) + Tr("push.ago");
                }
                const bool err = data.serverStatus.rfind("error", 0) == 0;
                const bool connecting = data.serverStatus.rfind("connecting", 0) == 0;
                color = err ? 4 : (connecting ? 3 : 2);
                pushStr = std::string(Tr("push.prefix")) +
                          Tr(err ? "push.error" : (connecting ? "push.connecting" : "push.ok")) +
                          Tr("push.last") + age + Tr("push.last_close");
            }
            if (!pushStr.empty()) line += "   " + pushStr;
            line += Tr("band.list");   // 'c' expands this chip into the client list
            // The whole row is clickable (opens the client list), so any
            // pointer position on it bolds the chip.
            const chtype connHov = (g_hoverEnabled && g_hoverY == rows - 4) ? A_BOLD : 0;
            const std::string connChip = Tr("band.connections");
            wattron(stdscr, A_REVERSE | connHov);
            mvwprintw(stdscr, rows - 4, 1, "%s", connChip.c_str());
            wattroff(stdscr, A_REVERSE | connHov);
            const int chipEnd = 1 + utf8_display_width(connChip);
            // One blank column outside the reversed chip: its trailing space
            // is part of the highlighted cell and reads as chip padding, not
            // as separation from the text that follows.
            const int textX = chipEnd + 1;
            const int availW = (cols > textX + 1) ? (cols - textX - 1) : 1;
            if (color >= 0) wattron(stdscr, SeverityAttr(color));
            mvwprintw(stdscr, rows - 4, textX, "%s",
                      TrimRight(line, availW).c_str());
            if (color >= 0) wattroff(stdscr, SeverityAttr(color));
        }

        // Row rows-3: [System] OS · battery (battery keeps its severity color).
        const std::string sysChip = Tr("band.system");
        const int sysEnd = 1 + utf8_display_width(sysChip);
        const int sysX = sysEnd + 1;   // one blank column outside the reversed chip
        wattron(stdscr, A_REVERSE);
        mvwprintw(stdscr, rows - 3, 1, "%s", sysChip.c_str());
        wattroff(stdscr, A_REVERSE);
        if (!data.osVersion.empty()) {
            const std::string os = TrimRight(data.osVersion, (cols > sysX + 30) ? cols - sysX - 26 : 12);
            mvwprintw(stdscr, rows - 3, sysX, "%s", os.c_str());
        } else {
            mvwprintw(stdscr, rows - 3, sysX, "%s",
                      utf8_truncate(Tr("sys.unknown_os"), cols - sysX - 2).c_str());
        }
        if (data.batteryPercent >= 0 && data.batteryPercent <= 100) {
            auto batStr = (data.acOnline ? "AC" : "BAT") + std::string(" ") + std::to_string(data.batteryPercent) + "%";
            const int color = LowIsWorsePair(data.batteryPercent, kBattWarn, kBattCrit);
            if (color >= 0) wattron(stdscr, SeverityAttr(color));
            mvwprintw(stdscr, rows - 3, cols - static_cast<int>(batStr.size()) - 2, "%s", batStr.c_str());
            if (color >= 0) wattroff(stdscr, SeverityAttr(color));
        }

        // Row rows-2: version and the first seven characters of the Git hash.
        const std::string versionLabel = TCMT_VERSION_LABEL;
        const std::string gitSha = TCMT_GIT_SHA;
        const std::string shortSha = gitSha.substr(0, 7);
        const std::string versionChip = Tr("band.version");
        const int versionEnd = 1 + utf8_display_width(versionChip);
        const int versionX = versionEnd + 1;   // one blank column outside the reversed chip
        wattron(stdscr, A_REVERSE);
        mvwprintw(stdscr, rows - 2, 1, "%s", versionChip.c_str());
        wattroff(stdscr, A_REVERSE);
        const std::string buildInfo =
            versionLabel + " | Git " + shortSha + " | PID " +
#ifdef _WIN32
            std::to_string(static_cast<long>(_getpid()));
#else
            std::to_string(static_cast<long>(getpid()));
#endif
        mvwprintw(stdscr, rows - 2, versionX, "%s",
                  TrimRight(buildInfo, cols - versionX - 2).c_str());

        // Bottom border — repainted last so panel overflow can never leave
        // stray cells on it after the band wipe above.
        mvhline(rows - 1, 0, ACS_HLINE, cols);
        mvwaddch(stdscr, rows - 1, 0, ACS_LLCORNER);
        mvwaddch(stdscr, rows - 1, cols - 1, ACS_LRCORNER);

        // Never park the cursor on the bottom-right corner: the bottom
        // border writes there every frame, terminals treat that cell as a
        // wrap trigger, and curses can loop forever re-positioning the
        // cursor (_nc_mvcur_sp) — a probabilistic UI freeze. Move away
        // from the corner before refresh.
        move(rows - 2, 0);

        refresh();
        lastFrameWasDashboard = true;
        lastDrawnUpdateUs = frameUpdateUs;
        lastDrawnHoverX = g_hoverX;
        lastDrawnHoverY = g_hoverY;
        lastDrawnRows = rows;
        lastDrawnCols = cols;
        lastDrawnStaleSec = frameStaleSec;

        // Check resize more frequently during sleep
        for (int i = 0; i < 3 && running_.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    SafeEndwin();
}

void TuiApp::SafeEndwin() {
    bool expected = true;
    if (cursesActive_.compare_exchange_strong(expected, false)) {
        endwin();
    }
}

} // namespace tcmt
