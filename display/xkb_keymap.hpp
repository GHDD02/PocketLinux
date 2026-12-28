#pragma once

#include <stddef.h>
#include <stdint.h>

#include <linux/input-event-codes.h>

namespace plx_disp {

#include "xkb_keymap_data.inc"

struct KeyAction {
    int evdev;
    bool shift;
    int group;
};

inline int vk_to_evdev(int vk) {
    switch (vk) {
        // Letters (explicit evdev layout mapping)
        case 'A': return KEY_A;
        case 'B': return KEY_B;
        case 'C': return KEY_C;
        case 'D': return KEY_D;
        case 'E': return KEY_E;
        case 'F': return KEY_F;
        case 'G': return KEY_G;
        case 'H': return KEY_H;
        case 'I': return KEY_I;
        case 'J': return KEY_J;
        case 'K': return KEY_K;
        case 'L': return KEY_L;
        case 'M': return KEY_M;
        case 'N': return KEY_N;
        case 'O': return KEY_O;
        case 'P': return KEY_P;
        case 'Q': return KEY_Q;
        case 'R': return KEY_R;
        case 'S': return KEY_S;
        case 'T': return KEY_T;
        case 'U': return KEY_U;
        case 'V': return KEY_V;
        case 'W': return KEY_W;
        case 'X': return KEY_X;
        case 'Y': return KEY_Y;
        case 'Z': return KEY_Z;

        // Digits
        case '0': return KEY_0;
        case '1': return KEY_1;
        case '2': return KEY_2;
        case '3': return KEY_3;
        case '4': return KEY_4;
        case '5': return KEY_5;
        case '6': return KEY_6;
        case '7': return KEY_7;
        case '8': return KEY_8;
        case '9': return KEY_9;

        // Function keys
        case 0x70: return KEY_F1;
        case 0x71: return KEY_F2;
        case 0x72: return KEY_F3;
        case 0x73: return KEY_F4;
        case 0x74: return KEY_F5;
        case 0x75: return KEY_F6;
        case 0x76: return KEY_F7;
        case 0x77: return KEY_F8;
        case 0x78: return KEY_F9;
        case 0x79: return KEY_F10;
        case 0x7A: return KEY_F11;
        case 0x7B: return KEY_F12;

        // Numpad
        case 0x60: return KEY_KP0;
        case 0x61: return KEY_KP1;
        case 0x62: return KEY_KP2;
        case 0x63: return KEY_KP3;
        case 0x64: return KEY_KP4;
        case 0x65: return KEY_KP5;
        case 0x66: return KEY_KP6;
        case 0x67: return KEY_KP7;
        case 0x68: return KEY_KP8;
        case 0x69: return KEY_KP9;
        case 0x6A: return KEY_KPASTERISK;
        case 0x6B: return KEY_KPPLUS;
        case 0x6D: return KEY_KPMINUS;
        case 0x6E: return KEY_KPDOT;
        case 0x6F: return KEY_KPSLASH;

        // Control / navigation / modifiers
        case 0x08: return KEY_BACKSPACE;
        case 0x09: return KEY_TAB;
        case 0x0D: return KEY_ENTER;
        case 0x10: return KEY_LEFTSHIFT;
        case 0x11: return KEY_LEFTCTRL;
        case 0x12: return KEY_LEFTALT;
        case 0x13: return KEY_PAUSE;
        case 0x14: return KEY_CAPSLOCK;
        case 0x1B: return KEY_ESC;
        case 0x20: return KEY_SPACE;
        case 0x21: return KEY_PAGEUP;
        case 0x22: return KEY_PAGEDOWN;
        case 0x23: return KEY_END;
        case 0x24: return KEY_HOME;
        case 0x25: return KEY_LEFT;
        case 0x26: return KEY_UP;
        case 0x27: return KEY_RIGHT;
        case 0x28: return KEY_DOWN;
        case 0x2C: return KEY_SYSRQ;
        case 0x2D: return KEY_INSERT;
        case 0x2E: return KEY_DELETE;
        case 0x5B: return KEY_LEFTMETA;
        case 0x5C: return KEY_RIGHTMETA;
        case 0x5D: return KEY_COMPOSE;
        case 0x91: return KEY_SCROLLLOCK;

        // OEM punctuation (PanelView.MARK_KEYS)
        case 0xBC: return KEY_COMMA;
        case 0xBE: return KEY_DOT;
        case 0xBF: return KEY_SLASH;
        case 0xBA: return KEY_SEMICOLON;
        case 0xDE: return KEY_APOSTROPHE;
        case 0xDB: return KEY_LEFTBRACE;
        case 0xDD: return KEY_RIGHTBRACE;
        case 0xDC: return KEY_BACKSLASH;
        case 0xBD: return KEY_MINUS;
        case 0xBB: return KEY_EQUAL;
        case 0xC0: return KEY_GRAVE;
        default: return 0;
    }
}

inline bool codepoint_to_key_action(uint32_t cp, KeyAction& out) {
    size_t lo = 0, hi = kCpMapSize;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (kCpMap[mid].cp < cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo < kCpMapSize && kCpMap[lo].cp == cp) {
        out.evdev = kCpMap[lo].evdev;
        out.shift = kCpMap[lo].shift != 0;
        out.group = kCpMap[lo].group;
        return true;
    }
    return false;
}

inline uint32_t decode_utf8(const char*& p, const char* end) {
    if (p >= end) return 0;
    unsigned char c = static_cast<unsigned char>(*p++);
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0 && p < end) {
        uint32_t cp = (c & 0x1Fu) << 6;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu);
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && p + 1 < end) {
        uint32_t cp = (c & 0x0Fu) << 12;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu) << 6;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu);
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && p + 2 < end) {
        uint32_t cp = (c & 0x07u) << 18;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu) << 12;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu) << 6;
        cp |= (static_cast<unsigned char>(*p++) & 0x3Fu);
        return cp;
    }
    return 0xFFFDu;
}

}  // namespace plx_disp
