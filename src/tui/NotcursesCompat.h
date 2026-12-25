// NotcursesCompat.h — a small curses-compatible API on top of notcurses.
//
// TuiApp.cpp is written against the subset of ncurses it actually uses
// (mvwprintw, wattron/wattroff, COLOR_PAIR, mvhline, getch/getmouse, ...).
// Building it with TCMT_TUI_NOTCURSES replaces <curses.h> with this header so
// the same rendering code can run on notcurses without a rewrite.
#pragma once

#include <cstdarg>
#include <cstdint>
#include <cstdio>

struct _win_st { int unused; };
typedef struct _win_st WINDOW;
typedef uint64_t chtype;
typedef uint64_t mmask_t;

// Prefixed so the bundled ncurses/terminfo static library can be linked for
// notcurses' terminfo calls without colliding with its global symbols.
extern WINDOW* tcmt_stdscr;
extern int tcmt_LINES;
extern int tcmt_COLS;
extern int tcmt_COLORS;
#define stdscr tcmt_stdscr
#define LINES tcmt_LINES
#define COLS tcmt_COLS
#define COLORS tcmt_COLORS
extern int ESCDELAY;

#ifndef OK
#define OK 0
#endif
#ifndef ERR
#define ERR (-1)
#endif

// Attribute bits sit above the 8-bit character and the colour-pair field.
#define A_CHARTEXT  0x00000000000000FFULL
#define A_UNDERLINE 0x0000000001000000ULL
#define A_REVERSE   0x0000000002000000ULL
#define A_BLINK     0x0000000004000000ULL
#define A_DIM       0x0000000008000000ULL
#define A_BOLD      0x0000000010000000ULL
#define COLOR_PAIR(n) (static_cast<chtype>(n) << 16)
#define PAIR_NUMBER(a) (static_cast<int>(((a) >> 16) & 0xFF))
#define A_ATTRIBUTES (~A_CHARTEXT)

// Colour numbers match ncurses/palette slots 0..7; bright variants are 8..15.
#define COLOR_BLACK   0
#define COLOR_RED     1
#define COLOR_GREEN   2
#define COLOR_YELLOW  3
#define COLOR_BLUE    4
#define COLOR_MAGENTA 5
#define COLOR_CYAN    6
#define COLOR_WHITE   7

#ifdef _WIN32
// True when the TUI is hosted by Windows Terminal rather than the classic
// console host. Checks the WT environment variables, the process ancestry and
// the console window class, because elevated shells can lose WT_SESSION.
bool tcmt_IsWindowsTerminalHost();
#endif

// ACS box-drawing codes, deliberately outside the 8-bit char range and below
// the colour-pair shift.
#define ACS_ULCORNER 0x0100
#define ACS_LLCORNER 0x0101
#define ACS_URCORNER 0x0102
#define ACS_LRCORNER 0x0103
#define ACS_LTEE     0x0104
#define ACS_RTEE     0x0105
#define ACS_HLINE    0x0106
#define ACS_VLINE    0x0107

// ncurses key codes, distinct from Unicode code points. Match the real
// ncurses values: KEY_BREAK is 0x101, so KEY_DOWN must not share it (TuiApp
// treats KEY_BREAK as Ctrl+C/quit).
#define KEY_BREAK    0x101
#define KEY_DOWN     0x102
#define KEY_UP       0x103
#define KEY_LEFT     0x104
#define KEY_RIGHT    0x105
#define KEY_HOME     0x106
#define KEY_BACKSPACE 0x107
#define KEY_F0       0x108
#define KEY_NPAGE    0x152
#define KEY_PPAGE    0x153
#define KEY_ENTER    0x157
#define KEY_BTAB     0x161
#define KEY_END      0x166
#define KEY_MOUSE    0x199

// Mouse event bits.
#define BUTTON1_RELEASED       0x0001
#define BUTTON1_PRESSED        0x0002
#define BUTTON1_CLICKED        0x0004
#define BUTTON1_DOUBLE_CLICKED 0x0008
#define BUTTON2_PRESSED        0x0100
#define BUTTON2_CLICKED        0x0200
#define BUTTON3_PRESSED        0x0400
#define BUTTON3_CLICKED        0x0800
#define BUTTON4_PRESSED        0x1000
#define BUTTON5_PRESSED        0x2000
#define REPORT_MOUSE_POSITION  0x40000000
#define ALL_MOUSE_EVENTS       0x0FFFFFFF
#define MOUSE_MASK_ALL         ALL_MOUSE_EVENTS

typedef struct {
    short x;
    short y;
    short z;
    mmask_t bstate;
} MEVENT;

// Initialisation / setup
WINDOW* initscr();
int endwin();
int start_color();
int use_default_colors();
bool has_colors();
int move(int y, int x);
int init_pair(short pair, short f, short b);
int cbreak();
int noecho();
int keypad(WINDOW* win, bool bf);
int curs_set(int visibility);
void nodelay(WINDOW* win, bool bf);
void timeout(int delay);
int raw();
int flushinp();
int clearok(WINDOW* win, bool bf);
int is_termresized();
int resize_term(int lines, int columns);
int resizeterm(int lines, int columns);
int touchwin(WINDOW* win);

// Drawing
int erase();
int clear();
int refresh();
int wrefresh(WINDOW* win);
int attron(chtype attr);
int attroff(chtype attr);
int wattron(WINDOW* win, chtype attr);
int wattroff(WINDOW* win, chtype attr);
int mvwprintw(WINDOW* win, int y, int x, const char* fmt, ...);
int mvprintw(int y, int x, const char* fmt, ...);
int mvwaddstr(WINDOW* win, int y, int x, const char* str);
int mvwaddch(WINDOW* win, int y, int x, chtype ch);
int mvwhline(WINDOW* win, int y, int x, chtype ch, int n);
int mvhline(int y, int x, chtype ch, int n);
int mvwvline(WINDOW* win, int y, int x, chtype ch, int n);
int mvwaddnstr(WINDOW* win, int y, int x, const char* str, int n);

// Restrict subsequent text/glyph output to the half-open cell rectangle
// [y, y + h) x [x, x + w), intersected with the plane. Used while an overlay's
// entrance animation is still smaller than the terminal so content laid out
// for the frame size cannot spill (coloured) cells outside the growing frame.
void tcmt_SetClipRect(int y, int x, int h, int w);
void tcmt_ClearClipRect();

// Input
int getch();
int ungetch(int ch);
int getmouse(MEVENT* ev);
int ungetmouse(MEVENT* ev);
mmask_t mousemask(mmask_t newmask, mmask_t* oldmask);

#define getmaxyx(win, y, x) do { (void)(win); (y) = LINES; (x) = COLS; } while (0)

// Expose functions to global scope even when called from inside namespace tcmt.
using ::mvwprintw;
using ::mvprintw;
using ::mvwaddstr;
using ::mvwaddch;
using ::mvwhline;
using ::mvhline;
using ::mvwvline;
using ::mvwaddnstr;
using ::wattron;
using ::wattroff;
using ::attron;
using ::attroff;
using ::refresh;
using ::wrefresh;
using ::erase;
using ::clear;
using ::getch;
using ::ungetch;
using ::getmouse;
using ::ungetmouse;
using ::mousemask;
using ::initscr;
using ::endwin;
using ::start_color;
using ::use_default_colors;
using ::has_colors;
using ::move;
using ::init_pair;
using ::cbreak;
using ::noecho;
using ::keypad;
using ::curs_set;
using ::nodelay;
using ::timeout;
using ::raw;
using ::flushinp;
using ::clearok;
using ::is_termresized;
using ::resize_term;
using ::resizeterm;
using ::touchwin;
using ::tcmt_SetClipRect;
using ::tcmt_ClearClipRect;
