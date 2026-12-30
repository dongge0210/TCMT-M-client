// NotcursesCompat.cpp — curses subset implemented with notcurses planes.
#include "NotcursesCompat.h"
#include "WindowsConsolePalette.h"

#include <notcurses/notcurses.h>

#include "core/Utils/Logger.h"

#ifdef _WIN32
#include <tlhelp32.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

WINDOW* tcmt_stdscr = nullptr;
int tcmt_LINES = 0;
int tcmt_COLS = 0;
int tcmt_COLORS = 256;
int ESCDELAY = 25;

namespace {

struct notcurses* g_nc = nullptr;
struct ncplane* g_plane = nullptr;
chtype g_attr = 0;
short g_pair_fg[256];
short g_pair_bg[256];
bool g_nodelay = true;
int g_timeout_ms = 0;
static bool g_resized = false;        // an NCKEY_RESIZE arrived since the last poll
static bool g_force_refresh = false;  // next refresh() must repaint the whole screen
mmask_t g_mouse_mask = 0;
uint32_t g_defFg = 0;
uint32_t g_defBg = 0;
bool g_haveDefFg = false;
bool g_haveDefBg = false;

// Optional output clip (half-open cell rectangle). Detail and settings
// overlays turn this on while their entrance frame is still growing and turn
// it off once the frame fills the terminal; see tcmt_SetClipRect().
bool g_clipActive = false;
int g_clipY0 = 0, g_clipX0 = 0, g_clipY1 = 0, g_clipX1 = 0;

std::deque<int> g_input;
std::deque<MEVENT> g_mice;

unsigned StyleOf(chtype attr) {
    unsigned st = 0;
    if (attr & A_BOLD) st |= NCSTYLE_BOLD;
    if (attr & A_UNDERLINE) st |= NCSTYLE_UNDERLINE;
    // notcurses has no dim/reverse style; dim is left plain and reverse is
    // handled by swapping the foreground and background palettes.
    return st;
}

void SetRgbFg(uint32_t rgb) {
    ncplane_set_fg_rgb8(g_plane, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
void SetRgbBg(uint32_t rgb) {
    ncplane_set_bg_rgb8(g_plane, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

#ifdef _WIN32
static bool EnvIsSet(const char* name) {
    char* value = nullptr;
    size_t length = 0;
    const errno_t rc = _dupenv_s(&value, &length, name);
    const bool set = (rc == 0 && value != nullptr && *value != '\0');
    std::free(value);
    return set;
}

// Walk the parent chain looking for the Windows Terminal host. This still
// works when an elevated shell drops WT_SESSION/WT_PROFILE_ID; a classic
// conhost session has conhost.exe/csrss.exe ancestors and never reaches it.
static bool HasWindowsTerminalAncestor() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    std::vector<PROCESSENTRY32W> entries;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snapshot, &pe)) {
        do { entries.push_back(pe); } while (Process32NextW(snapshot, &pe));
    }
    CloseHandle(snapshot);

    DWORD pid = GetCurrentProcessId();
    for (int depth = 0; depth < 16; ++depth) {
        const PROCESSENTRY32W* self = nullptr;
        for (const auto& e : entries) {
            if (e.th32ProcessID == pid) { self = &e; break; }
        }
        if (!self) return false;
        const DWORD parent = self->th32ParentProcessID;
        if (parent == 0 || parent == pid) return false;
        const PROCESSENTRY32W* p = nullptr;
        for (const auto& e : entries) {
            if (e.th32ProcessID == parent) { p = &e; break; }
        }
        if (!p) return false;
        if (_wcsicmp(p->szExeFile, L"WindowsTerminal.exe") == 0 ||
            _wcsicmp(p->szExeFile, L"wt.exe") == 0) {
            return true;
        }
        pid = parent;
    }
    return false;
}

static bool ConsoleWindowIsWindowsTerminal() {
    const HWND hwnd = GetConsoleWindow();
    if (!hwnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    return _wcsicmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") == 0;
}
#endif

}  // namespace

#ifdef _WIN32
bool tcmt_IsWindowsTerminalHost() {
    // The host cannot change during the process lifetime; cache the probe so
    // per-cell palette decisions never enumerate processes again.
    static const bool isTerminalHost = [] {
        // A self-hosted ConPTY renders onto the outer classic console.
        if (EnvIsSet("TCMT_CONPTY")) return false;
        if (EnvIsSet("WT_SESSION") || EnvIsSet("WT_PROFILE_ID")) return true;
        return HasWindowsTerminalAncestor() || ConsoleWindowIsWindowsTerminal();
    }();
    return isTerminalHost;
}
#endif

namespace {

// A classic conhost window maps the low palette entries to very dark colours;
// brightness is lost even when RGB is emitted and downgraded. Callers use this
// to pick a lighter shade there.
static bool LegacyConsolePalette() {
#ifdef _WIN32
    return !tcmt_IsWindowsTerminalHost();
#else
    return false;
#endif
}

// Legacy conhost interprets the 16 palette indices with its own (dark) palette,
// so the same index renders as a different colour than on xterm/Windows
// Terminal. Emit explicit xterm RGB instead and let notcurses downgrade if the
// terminal cannot do truecolor.
static bool PalIndexToRgb(int idx, uint32_t* rgb) {
    static const uint32_t base16[16] = {
        0x000000u, 0x800000u, 0x008000u, 0x808000u,
        0x000080u, 0x800080u, 0x008080u, 0xc0c0c0u,
        0x808080u, 0xff0000u, 0x00ff00u, 0xffff00u,
        0x0000ffu, 0xff00ffu, 0x00ffffu, 0xffffffu,
    };
    if (idx < 0 || idx > 255 || rgb == nullptr) return false;
    if (idx == COLOR_RED && LegacyConsolePalette()) {
        *rgb = 0xff5f5fu;   // critical red is too dark in conhost; use light red
        return true;
    }
    if (idx < 16) {
        *rgb = base16[idx];
        return true;
    }
    if (idx < 232) {
        const int i = idx - 16;
        const int r = (i / 36) % 6, g = (i / 6) % 6, b = i % 6;
        const auto level = [](int v) -> uint32_t { return v == 0 ? 0u : static_cast<uint32_t>(55 + v * 40); };
        *rgb = (level(r) << 16) | (level(g) << 8) | level(b);
        return true;
    }
    const uint32_t gray = static_cast<uint32_t>(8 + (idx - 232) * 10);
    *rgb = (gray << 16) | (gray << 8) | gray;
    return true;
}

// On real terminals the ANSI palette belongs to the user's colour scheme;
// forcing our fixed xterm RGB values turned yellow into muddy olive and red
// into maroon. Use palette indices there, and only spell out RGB for the
// legacy conhost palette (which maps them too dark). Red is the exception:
// pair 4 is the critical colour and needs to stay readable, so use a light
// red explicitly everywhere. Windows is the other exception: its semantic
// roles are pinned to explicit RGB in WindowsConsolePalette.h (light blue
// accents, amber warnings) so conhost and PowerShell cannot recolour them.
static constexpr uint32_t kLightRed = 0xff5f5fu;

// Windows semantic palette override lives in WindowsConsolePalette.h so the
// rest of this file stays platform-neutral. It returns false on other hosts
// and for slots without a semantic role, leaving the normal path below.
static void SetFgIndex(int idx) {
    uint32_t rgb;
    if (idx >= 0 && tcmt::tui::TryWindowsSemanticRgb(idx, &rgb)) {
        SetRgbFg(rgb);
        return;
    }
    if (idx < 0) ncplane_set_fg_default(g_plane);
    else if (LegacyConsolePalette()) {
        if (PalIndexToRgb(idx, &rgb)) SetRgbFg(rgb);
        else ncplane_set_fg_palindex(g_plane, static_cast<unsigned>(idx));
    } else if (idx == COLOR_RED) {
        SetRgbFg(kLightRed);
    } else {
        ncplane_set_fg_palindex(g_plane, static_cast<unsigned>(idx));
    }
}

static void SetBgIndex(int idx) {
    uint32_t rgb;
    if (idx >= 0 && tcmt::tui::TryWindowsSemanticRgb(idx, &rgb)) {
        SetRgbBg(rgb);
        return;
    }
    if (idx < 0) ncplane_set_bg_default(g_plane);
    else if (LegacyConsolePalette()) {
        if (PalIndexToRgb(idx, &rgb)) SetRgbBg(rgb);
        else ncplane_set_bg_palindex(g_plane, static_cast<unsigned>(idx));
    } else {
        ncplane_set_bg_palindex(g_plane, static_cast<unsigned>(idx));
    }
}

void ApplyAttr(chtype attr) {
    if (!g_plane) return;
    const int pair = PAIR_NUMBER(attr);
    short fg = -1, bg = -1;
    if (pair > 0 && pair < 256) {
        fg = g_pair_fg[pair];
        bg = g_pair_bg[pair];
    }
    if (attr & A_REVERSE) {
        // Reverse exchanges the foreground and background colors. A default
        // color has to become the terminal's opposite default RGB; setting
        // fg_default/bg_default would leave the cell unchanged (the scrollbar
        // thumb is a reversed space with both colors default).
        const short rfg = bg, rbg = fg;
        if (rfg >= 0) {
            SetFgIndex(rfg);
        } else if (g_haveDefBg) {
            SetRgbFg(g_defBg);
        } else {
            SetFgIndex(COLOR_BLACK);
        }
        if (rbg >= 0) {
            SetBgIndex(rbg);
        } else if (g_haveDefFg) {
            SetRgbBg(g_defFg);
        } else {
            SetBgIndex(COLOR_WHITE);
        }
    } else {
        // Bold on default-coloured text: terminals such as Terminal.app map
        // bold text to the bright palette colour, which can look paler than
        // the normal foreground. Pin the captured default RGB so the hover
        // cue changes weight without changing colour.
        if ((attr & A_BOLD) && fg < 0 && g_haveDefFg) {
            SetRgbFg(g_defFg);
        } else {
            SetFgIndex(fg);
        }
        SetBgIndex(bg);
    }
    ncplane_set_styles(g_plane, StyleOf(attr));
}

// Minimal display width used only for clipping: exactness matters at the cut
// edge, where a wide glyph must never be split across the clip boundary.
static int ClipCodepointWidth(uint32_t cp) {
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;   // control
    // Combining marks (common blocks; zero width).
    if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
        (cp >= 0xFE20 && cp <= 0xFE2F)) return 0;
    // East Asian wide / fullwidth blocks and emoji.
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE19) || (cp >= 0xFE30 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD)) return 2;
    return 1;
}

static size_t DecodeUtf8(const std::string& s, size_t i, uint32_t* cp) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { *cp = c; return 1; }
    int extra = 0;
    uint32_t v = 0;
    if ((c & 0xE0) == 0xC0) { v = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { v = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { v = c & 0x07; extra = 3; }
    else { *cp = 0xFFFDu; return 1; }
    if (i + static_cast<size_t>(extra) >= s.size()) { *cp = 0xFFFDu; return 1; }
    for (int k = 1; k <= extra; ++k) {
        const unsigned char cc = static_cast<unsigned char>(s[i + static_cast<size_t>(k)]);
        if ((cc & 0xC0) != 0x80) { *cp = 0xFFFDu; return 1; }
        v = (v << 6) | (cc & 0x3F);
    }
    *cp = v;
    return static_cast<size_t>(extra + 1);
}

// Keep the longest prefix of s that fits in maxCols display cells without
// splitting a UTF-8 code point or a wide glyph.
static std::string ClipTextToColumns(const std::string& s, int maxCols) {
    if (maxCols <= 0) return std::string();
    int cols = 0;
    size_t i = 0;
    while (i < s.size()) {
        uint32_t cp = 0;
        const size_t len = DecodeUtf8(s, i, &cp);
        const int w = ClipCodepointWidth(cp);
        if (cols + w > maxCols) break;
        cols += w;
        i += len;
    }
    return s.substr(0, i);
}

void PutAt(int y, int x, const std::string& text, chtype attr) {
    if (!g_plane) return;
    if (g_clipActive) {
        // Overlay entrance clips: drop cells outside the frame and truncate
        // text on the right edge instead of letting it bleed across the screen.
        if (y < g_clipY0 || y >= g_clipY1 || x < g_clipX0 || x >= g_clipX1) return;
        const std::string clipped = ClipTextToColumns(text, g_clipX1 - x);
        if (clipped.empty()) return;
        ApplyAttr(attr);
        ncplane_putstr_yx(g_plane, y, x, clipped.c_str());
        return;
    }
    ApplyAttr(attr);
    ncplane_putstr_yx(g_plane, y, x, text.c_str());
}

const char* AcsGlyph(chtype ch) {
    switch (static_cast<unsigned>(ch & 0xFFFFu)) {
    case ACS_ULCORNER: return "\xE2\x94\x8C";
    case ACS_LLCORNER: return "\xE2\x94\x94";
    case ACS_URCORNER: return "\xE2\x94\x90";
    case ACS_LRCORNER: return "\xE2\x94\x98";
    case ACS_LTEE: return "\xE2\x94\x9C";
    case ACS_RTEE: return "\xE2\x94\xA4";
    case ACS_HLINE: return "\xE2\x94\x80";
    case ACS_VLINE: return "\xE2\x94\x82";
    default: return nullptr;
    }
}

std::string Utf8Of(uint32_t cp) {
    std::string s;
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

// Translate one notcurses input event. Returns 0 when the event should be
// dropped (key releases, mouse releases); otherwise the value getch() yields.
int TranslateInput(const ncinput& ni) {
    if (ni.id == 0) return 0;
    if (ni.id == NCKEY_RESIZE) {
        // Just flag it. TuiApp calls resizeterm() on its next pass, which
        // adopts the new geometry; repainting here as well made every resize
        // step run two or three full refreshes and let stale resize events
        // pile up in the input queue while dragging a window.
        g_resized = true;
        return 0;
    }
    if (nckey_mouse_p(ni.id)) {
        MEVENT ev{};
        ev.x = static_cast<short>(ni.x);
        ev.y = static_cast<short>(ni.y);
        if (ni.id == NCKEY_MOTION) {
            // notcurses tags pure motion as NCTYPE_RELEASE; it is still the
            // pointer-position report the hover cue relies on.
            ev.bstate = REPORT_MOUSE_POSITION;
            g_mice.push_back(ev);
            return KEY_MOUSE;
        }
        if (ni.evtype == NCTYPE_RELEASE) return 0;   // button releases are ignored
        switch (ni.id) {
        case NCKEY_BUTTON1: ev.bstate = BUTTON1_PRESSED; break;
        case NCKEY_BUTTON2: ev.bstate = BUTTON2_PRESSED; break;
        case NCKEY_BUTTON3: ev.bstate = BUTTON3_PRESSED; break;
        case NCKEY_BUTTON4: ev.bstate = BUTTON4_PRESSED; break;
        case NCKEY_BUTTON5: ev.bstate = BUTTON5_PRESSED; break;
        default: return 0;
        }
        g_mice.push_back(ev);
        return KEY_MOUSE;
    }
    if (ni.evtype == NCTYPE_RELEASE) return 0;
    switch (ni.id) {
    case NCKEY_UP: return KEY_UP;
    case NCKEY_DOWN: return KEY_DOWN;
    case NCKEY_LEFT: return KEY_LEFT;
    case NCKEY_RIGHT: return KEY_RIGHT;
    case NCKEY_HOME: return KEY_HOME;
    case NCKEY_END: return KEY_END;
    case NCKEY_PGUP: return KEY_PPAGE;
    case NCKEY_PGDOWN: return KEY_NPAGE;
    case NCKEY_INS: return 0x14B;   // KEY_IC
    case NCKEY_DEL: return 0x14A;   // KEY_DC
    case NCKEY_BACKSPACE: return KEY_BACKSPACE;
    case NCKEY_ENTER: return '\r';
    default: break;
    }
    if (ni.id >= NCKEY_F01 && ni.id <= NCKEY_F12) {
        return KEY_F0 + static_cast<int>(ni.id - NCKEY_F00);
    }
    if (ni.id >= PRETERUNICODEBASE) return 0;   // unhandled synthetic key
    // notcurses reports Ctrl+letter as the uppercase letter with the CONTROL
    // modifier set. Fold it back to the ASCII control code so TuiApp sees
    // Ctrl+C as 0x03 instead of the plain 'C' shortcut.
    if ((ni.modifiers & NCKEY_MOD_CTRL) != 0 &&
        ni.id >= 'A' && ni.id <= 'Z') {
        return static_cast<int>(ni.id - 'A' + 1);
    }
    if (ni.id < 0x80) return static_cast<int>(ni.id);
    // Multi-byte input: ncurses' narrow getch yields the UTF-8 bytes one at a
    // time. Queue every byte in order and let getch() pop the first one; the
    // caller drains this FIFO and must not append the first byte behind its
    // own tail (that rotated the sequence by one byte per event). getch()
    // treats 0 as "nothing to append" and serves g_input on the next call or
    // at the end of the current drain, so the queue order is preserved.
    std::string bytes;
    if (ni.utf8[0] != '\0') bytes = ni.utf8;
    else bytes = Utf8Of(ni.id);
    for (unsigned char b : bytes) {
        g_input.push_back(static_cast<int>(b));
    }
    return 0;
}

}  // namespace

void tcmt_SetClipRect(int y, int x, int h, int w) {
    if (!g_plane || h <= 0 || w <= 0) {
        // Empty clip: drop all output until the next reset.
        g_clipActive = true;
        g_clipY0 = g_clipY1 = 0;
        g_clipX0 = g_clipX1 = 0;
        return;
    }
    unsigned py = 0, px = 0;
    ncplane_dim_yx(g_plane, &py, &px);
    const int y0 = std::max(0, y);
    const int x0 = std::max(0, x);
    const int y1 = std::min(static_cast<int>(py), y + h);
    const int x1 = std::min(static_cast<int>(px), x + w);
    if (y0 >= y1 || x0 >= x1) {
        g_clipActive = true;
        g_clipY0 = g_clipY1 = y0;
        g_clipX0 = g_clipX1 = x0;
        return;
    }
    if (y0 == 0 && x0 == 0 && y1 == static_cast<int>(py) && x1 == static_cast<int>(px)) {
        // Full-screen frame: clipping adds nothing, keep the fast path.
        g_clipActive = false;
        return;
    }
    g_clipActive = true;
    g_clipY0 = y0; g_clipX0 = x0;
    g_clipY1 = y1; g_clipX1 = x1;
}

void tcmt_ClearClipRect() { g_clipActive = false; }

WINDOW* initscr() {
    notcurses_options opts{};
    opts.termtype = nullptr;
    opts.loglevel = NCLOGLEVEL_SILENT;
    // The application installs its own SIGINT/SIGTERM handlers. Without
    // NO_QUIT_SIGHANDLERS notcurses wraps them and re-raises the signal after
    // calling them, which kills the process before its orderly shutdown runs
    // and makes the exit watchdog report an unclean exit on Ctrl+C.
    opts.flags = NCOPTION_SUPPRESS_BANNERS | NCOPTION_NO_FONT_CHANGES |
                 NCOPTION_NO_QUIT_SIGHANDLERS;
    // Keep one spare row at the bottom. Writing the terminal's very last cell
    // leaves the cursor in the pending-wrap state; on conhost and some macOS
    // terminals the next output then scrolls the screen by one row, which
    // pushes the top border (and the focused panel title) out of view while
    // notcurses still believes that row is intact.
    opts.margin_b = 1;
    g_nc = notcurses_core_init(&opts, stdout);
    if (!g_nc) return nullptr;
    g_plane = notcurses_stdplane(g_nc);
    if (!g_plane) {
        notcurses_stop(g_nc);
        g_nc = nullptr;
        return nullptr;
    }
    unsigned y = 0, x = 0;
    ncplane_dim_yx(g_plane, &y, &x);
    LINES = static_cast<int>(y);
    COLS = static_cast<int>(x);
    notcurses_cursor_disable(g_nc);
    {
        uint32_t dfg = 0, dbg = 0;
        g_haveDefFg = notcurses_default_foreground(g_nc, &dfg) == 0;
        g_haveDefBg = notcurses_default_background(g_nc, &dbg) == 0;
        g_defFg = dfg;
        g_defBg = dbg;
    }
    // Terminal query responses (colors, keyboard protocols) can arrive just
    // after notcurses finishes its interrogation; let the parser drain them
    // instead of leaking their printable bytes into getch() as typed keys.
    {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(150);
        while (std::chrono::steady_clock::now() < deadline) {
            struct timespec ts{};
            ts.tv_sec = 0;
            ts.tv_nsec = 20 * 1000 * 1000L;
            ncinput ni{};
            (void)notcurses_get(g_nc, &ts, &ni);
        }
    }
    for (int i = 0; i < 256; ++i) {
        g_pair_fg[i] = -1;
        g_pair_bg[i] = -1;
    }
    g_attr = 0;
    return stdscr = reinterpret_cast<WINDOW*>(g_plane);
}

int endwin() {
    if (g_nc) {
        notcurses_stop(g_nc);
        g_nc = nullptr;
        g_plane = nullptr;
    }
    return OK;
}

int start_color() { return OK; }
int use_default_colors() { return OK; }
bool has_colors() { return true; }
int move(int, int) { return OK; }

int init_pair(short pair, short fg, short bg) {
    if (pair > 0 && pair < 256) {
        g_pair_fg[pair] = fg;
        g_pair_bg[pair] = bg;
    }
    return OK;
}

int cbreak() { return OK; }
int noecho() { return OK; }
int keypad(WINDOW*, bool) { return OK; }
int curs_set(int) { return OK; }
void nodelay(WINDOW*, bool bf) { g_nodelay = bf; }
void timeout(int delay) { g_timeout_ms = delay; g_nodelay = (delay >= 0); }
int raw() { return OK; }
int flushinp() {
    g_input.clear();
    g_mice.clear();
    return OK;
}
int clearok(WINDOW*, bool bf) {
    if (bf) g_force_refresh = true;
    return OK;
}
int is_termresized() {
    const bool seen = g_resized;
    g_resized = false;
    return seen ? 1 : 0;
}
int resize_term(int, int) { return OK; }
int resizeterm(int lines, int columns) {
    if (g_nc && g_plane) {
        // ncpile_render() calls notcurses_resize_internal(), which adopts the
        // terminal's new geometry and resizes the standard plane. It does not
        // rasterize or touch the terminal, so TuiApp can lay out the next
        // frame immediately and pay for one repaint in refresh().
        (void)ncpile_render(g_plane);
        unsigned y = 0, x = 0;
        ncplane_dim_yx(g_plane, &y, &x);
        if (y > 0) LINES = static_cast<int>(y);
        if (x > 0) COLS = static_cast<int>(x);
        return OK;
    }
    if (lines > 0) LINES = lines;
    if (columns > 0) COLS = columns;
    return OK;
}
int touchwin(WINDOW*) { return OK; }

int erase() {
    if (g_plane) ncplane_erase(g_plane);
    return OK;
}

// Page transitions redraw the full plane with erase() and let
// notcurses_render() emit only the diff. Erasing the plane here made the
// closing frame refresh an empty screen (a visible blank flash) before the
// dashboard repainted, so clear() is intentionally a no-op. Full-terminal
// recovery belongs to clearok() after resize or a debugger resume.
int clear() {
    return OK;
}

namespace {

// Frame timing instrumentation for diagnosing slow refreshes on
// Windows/ConPTY. Always on; every two seconds a summary of our call cost
// and notcurses' own render/raster/writeout counters is logged.
struct RenderStats {
    bool started = false;
    std::chrono::steady_clock::time_point windowStart{};
    uint64_t calls = 0;
    uint64_t forcedCalls = 0;
    double totalMs = 0.0;
    double maxMs = 0.0;
    ncstats previous{};
    bool havePrevious = false;
};

RenderStats g_renderStats;

void StartRenderStats() {
    if (g_renderStats.started) return;
    g_renderStats.started = true;
    g_renderStats.windowStart = std::chrono::steady_clock::now();
    Logger::Trace("notcurses: render timing enabled");
}

void RecordRender(double elapsedMs, bool forced, bool ok) {
    if (!g_nc) return;
    g_renderStats.calls += 1;
    if (forced) g_renderStats.forcedCalls += 1;
    g_renderStats.totalMs += elapsedMs;
    if (elapsedMs > g_renderStats.maxMs) g_renderStats.maxMs = elapsedMs;
    if (!ok) return;

    const auto now = std::chrono::steady_clock::now();
    const double windowSeconds = std::chrono::duration<double>(now - g_renderStats.windowStart).count();
    if (windowSeconds < 2.0) return;

    ncstats current{};
    notcurses_stats(g_nc, &current);
    const uint64_t renders = g_renderStats.havePrevious ? current.renders - g_renderStats.previous.renders : current.renders;
    const uint64_t writeouts = g_renderStats.havePrevious ? current.writeouts - g_renderStats.previous.writeouts : current.writeouts;
    const uint64_t renderNs = g_renderStats.havePrevious ? current.render_ns - g_renderStats.previous.render_ns : current.render_ns;
    const uint64_t rasterNs = g_renderStats.havePrevious ? current.raster_ns - g_renderStats.previous.raster_ns : current.raster_ns;
    const uint64_t writeoutNs = g_renderStats.havePrevious ? current.writeout_ns - g_renderStats.previous.writeout_ns : current.writeout_ns;
    const uint64_t bytes = g_renderStats.havePrevious ? current.raster_bytes - g_renderStats.previous.raster_bytes : current.raster_bytes;

    const double avgCall = g_renderStats.calls > 0 ? g_renderStats.totalMs / static_cast<double>(g_renderStats.calls) : 0.0;
    const double avgRender = renders > 0 ? static_cast<double>(renderNs) / static_cast<double>(renders) / 1e6 : 0.0;
    const double avgRaster = renders > 0 ? static_cast<double>(rasterNs) / static_cast<double>(renders) / 1e6 : 0.0;
    const double avgWriteout = writeouts > 0 ? static_cast<double>(writeoutNs) / static_cast<double>(writeouts) / 1e6 : 0.0;
    const double bytesPerRender = renders > 0 ? static_cast<double>(bytes) / static_cast<double>(renders) : 0.0;

    char line[384];
    std::snprintf(line, sizeof(line),
                  "notcurses: %.1fs frames=%llu forced=%llu call avg=%.2fms max=%.2fms; "
                  "renders=%llu render avg=%.2fms raster avg=%.2fms writeout avg=%.2fms "
                  "bytes=%llu (%.0f B/frame)",
                  windowSeconds,
                  static_cast<unsigned long long>(g_renderStats.calls),
                  static_cast<unsigned long long>(g_renderStats.forcedCalls),
                  avgCall, g_renderStats.maxMs,
                  static_cast<unsigned long long>(renders), avgRender, avgRaster, avgWriteout,
                  static_cast<unsigned long long>(bytes), bytesPerRender);
    Logger::Trace(line);

    g_renderStats.windowStart = now;
    g_renderStats.calls = 0;
    g_renderStats.forcedCalls = 0;
    g_renderStats.totalMs = 0.0;
    g_renderStats.maxMs = 0.0;
    g_renderStats.previous = current;
    g_renderStats.havePrevious = true;
}

}  // namespace

int refresh() {
    if (!g_nc || !g_plane) return ERR;
    unsigned y = 0, x = 0;
    ncplane_dim_yx(g_plane, &y, &x);
    LINES = static_cast<int>(y);
    COLS = static_cast<int>(x);
    StartRenderStats();
    const bool forced = g_force_refresh;
    if (forced) g_force_refresh = false;
    const auto started = std::chrono::steady_clock::now();
    int rc;
    if (forced) {
        // notcurses_refresh() only re-emits the *last rendered* frame, not the
        // plane's current contents. TuiApp calls clearok() after resizing or
        // regaining the terminal and then draws a new frame before refresh(),
        // so replaying the old frame alone left the screen one frame behind
        // (very noticeable on ConPTY). Replay it to clear the terminal, then
        // render the current plane so the new layout lands immediately.
        const int cleared = notcurses_refresh(g_nc, &y, &x);
        const int rendered = cleared == 0 ? notcurses_render(g_nc) : -1;
        rc = (cleared == 0 && rendered == 0) ? OK : ERR;
    } else {
        rc = notcurses_render(g_nc) == 0 ? OK : ERR;
    }
    const double elapsedMs = std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - started).count();
    RecordRender(elapsedMs, forced, rc == OK);
    return rc;
}
int wrefresh(WINDOW*) { return refresh(); }

int attron(chtype attr) {
    if (attr & COLOR_PAIR(0xFF)) {
        g_attr = (g_attr & ~static_cast<chtype>(0xFF0000ULL)) | (attr & 0xFF0000ULL);
    }
    g_attr |= attr & ~static_cast<chtype>(0xFF0000ULL);
    return OK;
}
int attroff(chtype attr) {
    if (attr & 0xFF0000ULL) g_attr &= ~static_cast<chtype>(0xFF0000ULL);
    g_attr &= ~(attr & ~static_cast<chtype>(0xFF0000ULL));
    return OK;
}
int wattron(WINDOW*, chtype attr) { return attron(attr); }
int wattroff(WINDOW*, chtype attr) { return attroff(attr); }

static int PrintAt(int y, int x, const char* fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    const int n = vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    if (n < 0) return ERR;
    std::vector<char> buf(static_cast<size_t>(n) + 1);
    vsnprintf(buf.data(), buf.size(), fmt, ap);
    PutAt(y, x, std::string(buf.data(), static_cast<size_t>(n)), g_attr);
    return OK;
}

int mvwprintw(WINDOW*, int y, int x, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int rc = PrintAt(y, x, fmt, ap);
    va_end(ap);
    return rc;
}
int mvprintw(int y, int x, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int rc = PrintAt(y, x, fmt, ap);
    va_end(ap);
    return rc;
}
int mvwaddstr(WINDOW*, int y, int x, const char* str) {
    if (!str) return ERR;
    PutAt(y, x, str, g_attr);
    return OK;
}
int mvwaddnstr(WINDOW*, int y, int x, const char* str, int n) {
    if (!str) return ERR;
    const size_t len = std::strlen(str);
    PutAt(y, x, std::string(str, n < 0 ? len : std::min(len, static_cast<size_t>(n))), g_attr);
    return OK;
}
int mvwaddch(WINDOW*, int y, int x, chtype ch) {
    chtype attr = g_attr;
    const chtype chPair = ch & 0x00FF0000ULL;
    if (chPair) attr = (attr & ~0x00FF0000ULL) | chPair;
    attr |= ch & (A_UNDERLINE | A_REVERSE | A_BLINK | A_DIM | A_BOLD);
    const char* acs = AcsGlyph(ch);
    if (acs) {
        PutAt(y, x, acs, attr);
    } else {
        const unsigned char c = static_cast<unsigned char>(ch & A_CHARTEXT);
        PutAt(y, x, std::string(1, static_cast<char>(c)), attr);
    }
    return OK;
}
int mvwhline(WINDOW*, int y, int x, chtype ch, int n) {
    for (int i = 0; i < n; ++i) mvwaddch(nullptr, y, x + i, ch);
    return OK;
}
int mvhline(int y, int x, chtype ch, int n) { return mvwhline(nullptr, y, x, ch, n); }
int mvwvline(WINDOW*, int y, int x, chtype ch, int n) {
    for (int i = 0; i < n; ++i) mvwaddch(nullptr, y + i, x, ch);
    return OK;
}

int getch() {
    if (!g_input.empty()) {
        const int c = g_input.front();
        g_input.pop_front();
        return c;
    }
    if (!g_nc) return ERR;
    // Drain everything notcurses has queued into our own FIFO, coalescing all
    // pending resize events into the single g_resized flag. Without this a
    // drag-resize left dozens of stale NCKEY_RESIZE events in notcurses' queue
    // and TuiApp, which consumes one getch() per frame, kept replaying them
    // long after the window had settled.
    bool first = true;
    for (;;) {
        ncinput ni{};
        uint32_t id = 0;
        if (!first || g_nodelay || g_timeout_ms == 0) {
            id = notcurses_get_nblock(g_nc, &ni);
        } else if (g_timeout_ms < 0) {
            id = notcurses_get_blocking(g_nc, &ni);
        } else {
            struct timespec ts{};
            ts.tv_sec = g_timeout_ms / 1000;
            ts.tv_nsec = (g_timeout_ms % 1000) * 1000000L;
            id = notcurses_get(g_nc, &ts, &ni);
        }
        first = false;
        if (id == 0) break;
        // NCKEY_EOF stays sticky once stdin reaches EOF; retrying would spin.
        if (id == NCKEY_EOF || id == static_cast<uint32_t>(-1)) break;
        const int mapped = TranslateInput(ni);
        if (mapped != 0) g_input.push_back(mapped);
    }
    if (g_input.empty()) return ERR;
    const int c = g_input.front();
    g_input.pop_front();
    return c;
}

int ungetch(int ch) {
    g_input.push_front(ch);
    return OK;
}

int getmouse(MEVENT* ev) {
    if (!ev || g_mice.empty()) return ERR;
    *ev = g_mice.front();
    g_mice.pop_front();
    return OK;
}

int ungetmouse(MEVENT* ev) {
    if (!ev) return ERR;
    g_mice.push_front(*ev);
    g_input.push_front(KEY_MOUSE);
    return OK;
}

mmask_t mousemask(mmask_t newmask, mmask_t* oldmask) {
    if (oldmask) *oldmask = g_mouse_mask;
    const mmask_t old = g_mouse_mask;
    g_mouse_mask = newmask;
    if (g_nc) {
        if (newmask == 0) {
            notcurses_mice_disable(g_nc);
        } else {
            notcurses_mice_enable(g_nc, NCMICE_MOVE_EVENT | NCMICE_BUTTON_EVENT | NCMICE_DRAG_EVENT);
        }
    }
    return old;
}
