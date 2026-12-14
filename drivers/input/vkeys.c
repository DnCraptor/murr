/*
 * frank-sdk — virtual keys (frank/vkeys.h): the queue, the key state, a HID
 * usage's key, a key's character. Pure C: tests/vkeys_test.c runs it on the host.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/vkeys.h"

#include <string.h>

/* 32 events: a menu drains the queue every frame, so it never fills under a
 * person's hands; when it does, the newest event is dropped (its key state is
 * recorded all the same) */
#define VK_QUEUE 32

static VirtualKeyItem ring[VK_QUEUE];
static uint16_t head, count;
static uint8_t  state[(VK_LAST + 7) / 8];
static void (*poll_hook)(void);

/* ---- a HID usage's key (the USB HID usage table, page 7; the modifiers
 * E0..E7 as keys of their own, as frank_input reports them) ---- */
static const uint8_t hid_vk[0x100] = {
    [0x04] = VK_A, VK_B, VK_C, VK_D, VK_E, VK_F, VK_G, VK_H, VK_I, VK_J, VK_K, VK_L, VK_M,
             VK_N, VK_O, VK_P, VK_Q, VK_R, VK_S, VK_T, VK_U, VK_V, VK_W, VK_X, VK_Y, VK_Z,
    [0x1E] = VK_1, VK_2, VK_3, VK_4, VK_5, VK_6, VK_7, VK_8, VK_9, VK_0,
    [0x28] = VK_RETURN, VK_ESCAPE, VK_BACKSPACE, VK_TAB, VK_SPACE,
    [0x2D] = VK_MINUS, VK_EQUALS, VK_LEFTBRACKET, VK_RIGHTBRACKET, VK_BACKSLASH,
    [0x32] = VK_BACKSLASH,          /* Europe 1: the ISO keyboard's # key */
    [0x33] = VK_SEMICOLON, VK_QUOTE, VK_TILDE, VK_COMMA, VK_PERIOD, VK_SLASH, VK_CAPSLOCK,
    [0x3A] = VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12,
    [0x46] = VK_PRINTSCREEN, VK_SCROLLLOCK, VK_PAUSE, VK_INSERT, VK_HOME, VK_PAGEUP,
             VK_DELETE, VK_END, VK_PAGEDOWN, VK_RIGHT, VK_LEFT, VK_DOWN, VK_UP,
    [0x53] = VK_NUMLOCK, VK_KP_DIVIDE, VK_KP_MULTIPLY, VK_KP_MINUS, VK_KP_PLUS, VK_KP_ENTER,
    [0x59] = VK_KP_1, VK_KP_2, VK_KP_3, VK_KP_4, VK_KP_5, VK_KP_6, VK_KP_7, VK_KP_8, VK_KP_9,
             VK_KP_0, VK_KP_PERIOD,
    [0x64] = VK_LESS,               /* Europe 2: the ISO keyboard's < > key */
    [0x65] = VK_APPLICATION,
    [0x7F] = VK_VOLUMEMUTE, VK_VOLUMEUP, VK_VOLUMEDOWN,
    [0xE0] = VK_LCTRL, VK_LSHIFT, VK_LALT, VK_LGUI, VK_RCTRL, VK_RSHIFT, VK_RALT, VK_RGUI,
};

VirtualKey frank_vk_from_hid(uint8_t usage) { return (VirtualKey)hid_vk[usage]; }

/* ---- a key's character ---- */
uint8_t frank_vk_ascii(VirtualKey vk) {
    if (vk >= VK_0 && vk <= VK_9) return (uint8_t)('0' + (vk - VK_0));
    if (vk >= VK_KP_0 && vk <= VK_KP_9) return (uint8_t)('0' + (vk - VK_KP_0));
    if (vk >= VK_a && vk <= VK_z) return (uint8_t)('a' + (vk - VK_a));
    if (vk >= VK_A && vk <= VK_Z) return (uint8_t)('A' + (vk - VK_A));
    switch (vk) {
    case VK_SPACE:        return ' ';
    case VK_GRAVEACCENT:  return '`';
    case VK_QUOTE:        return '\'';
    case VK_QUOTEDBL:     return '"';
    case VK_EQUALS:       return '=';
    case VK_MINUS: case VK_KP_MINUS:      return '-';
    case VK_PLUS: case VK_KP_PLUS:        return '+';
    case VK_KP_MULTIPLY: case VK_ASTERISK: return '*';
    case VK_BACKSLASH:    return '\\';
    case VK_KP_DIVIDE: case VK_SLASH:     return '/';
    case VK_KP_PERIOD: case VK_PERIOD:    return '.';
    case VK_COLON:        return ':';
    case VK_COMMA:        return ',';
    case VK_SEMICOLON:    return ';';
    case VK_AMPERSAND:    return '&';
    case VK_VERTICALBAR:  return '|';
    case VK_HASH:         return '#';
    case VK_AT:           return '@';
    case VK_CARET:        return '^';
    case VK_DOLLAR:       return '$';
    case VK_PERCENT:      return '%';
    case VK_EXCLAIM:      return '!';
    case VK_QUESTION:     return '?';
    case VK_LEFTBRACE:    return '{';
    case VK_RIGHTBRACE:   return '}';
    case VK_LEFTBRACKET:  return '[';
    case VK_RIGHTBRACKET: return ']';
    case VK_LEFTPAREN:    return '(';
    case VK_RIGHTPAREN:   return ')';
    case VK_LESS:         return '<';
    case VK_GREATER:      return '>';
    case VK_UNDERSCORE:   return '_';
    case VK_TILDE:        return '~';
    case VK_BACKSPACE:    return 8;
    case VK_TAB:          return 9;
    case VK_RETURN: case VK_KP_ENTER:     return 13;
    case VK_ESCAPE:       return 27;
    default:              return 0;
    }
}

/* ---- the queue ---- */
void frank_vk_inject(VirtualKey vk, bool down) {
    if ((unsigned)vk >= VK_LAST) return;
    if (down) state[vk >> 3] |= (uint8_t)(1u << (vk & 7));
    else      state[vk >> 3] &= (uint8_t)~(1u << (vk & 7));
    if (count >= VK_QUEUE) return;
    VirtualKeyItem *it = &ring[(head + count) % VK_QUEUE];
    it->vk    = vk;
    it->down  = down;
    it->ascii = frank_vk_ascii(vk);
    count++;
}

int frank_vk_available(void) {
    if (poll_hook) poll_hook();
    return count;
}

bool frank_vk_next(VirtualKeyItem *item) {
    if (!item || !count) return false;
    *item = ring[head];
    head = (uint16_t)((head + 1) % VK_QUEUE);
    count--;
    return true;
}

bool frank_vk_down(VirtualKey vk) {
    if ((unsigned)vk >= VK_LAST) return false;
    return (state[vk >> 3] >> (vk & 7)) & 1u;
}

void frank_vk_flush(void) { head = count = 0; }

void frank_vk_set_poll(void (*poll)(void)) { poll_hook = poll; }
