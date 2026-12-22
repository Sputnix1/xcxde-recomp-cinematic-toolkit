// The parts of the freecam's Windows input that need no Win32 calls, so cinematic/tests/freecam_win_check.c runs them
// on any system: the wheel's notches (runtime/input_win.c) and typed text for the panels (runtime/ui/menu_win.cpp).
#pragma once

#include <stdint.h>

// One WM_MOUSEWHEEL delta (120 a notch; finer wheels send less) added to *rest: the whole hundredths of a notch it makes,
// the remainder kept in *rest for the next one, so a fine-grained wheel loses nothing.
static inline int fc_win_wheel(int32_t *rest, int delta) {
    int32_t v = *rest + delta * 100;
    int out = v / 120;
    *rest = v - out * 120;
    return out;
}

// One UTF-16 unit from WM_CHAR to UTF-8 in out (NUL-terminated): the bytes written, or 0 for a control character (the
// key itself reaches the panels as a key), for the first half of a surrogate pair (kept in *high until its second half
// comes), and for a half without its partner (dropped).
static inline int fc_win_text(uint32_t *high, uint16_t unit, char out[5]) {
    uint32_t c = unit;
    out[0] = 0;
    if (c >= 0xd800 && c < 0xdc00) {
        *high = c;
        return 0;
    }
    if (c >= 0xdc00 && c < 0xe000) {
        if (!*high) return 0;
        c = 0x10000 + ((*high - 0xd800) << 10) + (c - 0xdc00);
    }
    *high = 0;
    if (c < 0x20 || c == 0x7f) return 0;
    int n;
    if (c < 0x80) out[0] = (char)c, n = 1;
    else if (c < 0x800) out[0] = (char)(0xc0 | c >> 6), out[1] = (char)(0x80 | (c & 0x3f)), n = 2;
    else if (c < 0x10000)
        out[0] = (char)(0xe0 | c >> 12), out[1] = (char)(0x80 | (c >> 6 & 0x3f)), out[2] = (char)(0x80 | (c & 0x3f)), n = 3;
    else
        out[0] = (char)(0xf0 | c >> 18), out[1] = (char)(0x80 | (c >> 12 & 0x3f)), out[2] = (char)(0x80 | (c >> 6 & 0x3f)),
        out[3] = (char)(0x80 | (c & 0x3f)), n = 4;
    out[n] = 0;
    return n;
}
