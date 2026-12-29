// WindowsConsolePalette.h — Windows-only semantic colour table for the
// notcurses TUI.
//
// This file is the single place that hard-codes readable RGB values for the
// TUI's semantic roles on Windows. NotcursesCompat.cpp's generic palette path
// stays platform-neutral: it only asks TryWindowsSemanticRgb() first, and on
// non-Windows builds that helper compiles to a constant false.
//
// Why Windows needs an override
// -----------------------------
// Curses colour numbers 0..15 are palette slots, not colours; the host decides
// what each slot looks like, and Windows hosts disagree:
//   * Classic conhost started from Windows PowerShell keeps its legacy
//     16-colour table, whose entries are very dark and stored in BGR order.
//     That turned slot 12 (bright blue, pair 6: detail-chart accents and usage
//     bars) purple, and slot 3 (yellow, pair 3: warnings/temperatures) into a
//     dark navy blue.
//   * Windows Terminal paints the slots with the user's chosen colour scheme.
//   * When the host does not advertise truecolor, notcurses may quantise RGB
//     back to a palette slot, so emitting an index alone can still land on the
//     wrong colour.
// Emitting explicit RGB for the roles TuiApp actually uses keeps their meaning
// stable on both hosts: no purple detail charts, no dark-blue temperature
// warnings. The accent blue is deliberately a light blue so it stays readable
// on the classic PowerShell dark-blue background.
//
// Role table (curses slot -> TuiApp semantic role -> RGB)
//   slot 0  (COLOR_BLACK)   background fills                #000000
//   slot 1  (COLOR_RED)     pair 4: critical                #FF6B6B
//   slot 2  (COLOR_GREEN)   pair 2: OK / normal-as-good     #5FD75F
//   slot 3  (COLOR_YELLOW)  pair 3: warning / temperatures  #FFD75F  (amber)
//   slot 4  (COLOR_BLUE)    plain blue accent               #7CB8FF  (light blue)
//   slot 5  (COLOR_MAGENTA) magenta                         #D79BFF
//   slot 6  (COLOR_CYAN)    pair 1: header                  #5FD7FF
//   slot 7  (COLOR_WHITE)   pair 5: labels / titles         #E6EDF3
//   slot 12 (bright blue)   pair 6: usage bars / detail
//                           chart accents                   #7CB8FF  (light blue)
//
// Slots 8..11 and 13..15 (other bright variants) plus 16..255 keep the normal
// index/RGB path in NotcursesCompat.cpp; they are not semantic roles there.

#pragma once

#include <cstdint>

namespace tcmt::tui {

#ifdef _WIN32

// Returns true (and writes 0xRRGGBB into *rgb) for the palette slots the TUI
// uses as semantic roles on Windows. Returns false for everything else so the
// caller's normal index/RGB path stays in charge.
inline bool TryWindowsSemanticRgb(int idx, uint32_t* rgb) {
    if (rgb == nullptr) return false;
    switch (idx) {
        case 0:  *rgb = 0x000000u; return true;  // black
        case 1:  *rgb = 0xff6b6bu; return true;  // red     — critical
        case 2:  *rgb = 0x5fd75fu; return true;  // green   — OK
        case 3:  *rgb = 0xffd75fu; return true;  // yellow  — warning (amber)
        case 4:  *rgb = 0x7cb8ffu; return true;  // blue    — accent (light blue)
        case 5:  *rgb = 0xd79bffu; return true;  // magenta
        case 6:  *rgb = 0x5fd7ffu; return true;  // cyan    — header
        case 7:  *rgb = 0xe6edf3u; return true;  // white   — labels
        case 12: *rgb = 0x7cb8ffu; return true;  // bright blue -> light blue accent
        default: return false;
    }
}

#else

// Non-Windows builds never take the Windows palette override.
inline bool TryWindowsSemanticRgb(int, uint32_t*) { return false; }

#endif

}  // namespace tcmt::tui
