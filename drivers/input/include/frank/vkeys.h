/*
 * frank-sdk — virtual keys: the key vocabulary a firmware's menu is written in.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * frank/input.h hands out what the hardware said: HID usages for keys, button
 * bits for the pads. A menu wants one stream of named keys whatever sent them:
 * a keyboard's Enter, a pad's A and a menu's own "enter" are three sources of
 * VK_MENU_ENTER. This is that stream: a queue of (key, down) events with the
 * state of every key, as pico-speccy's and pico-amiga's menus read it; the
 * names are FabGL's VK_* vocabulary (Fabrizio Di Vittorio's library, which
 * those menus were written against), the code is frank-sdk's.
 *
 *   VK_*            keys: a US keyboard's, the keypad's, then the pads' own
 *                   (VK_JOY_*, raw buttons), the emulated joystick's
 *                   (VK_DPAD_*) and the menu's (VK_MENU_*). The ranges
 *                   VK_0..VK_9, VK_KP_0..VK_KP_9, VK_a..VK_z, VK_A..VK_Z and
 *                   VK_F1..VK_F12 are contiguous; everything from VK_JOY_RIGHT
 *                   on is a pad's or the menu's, never a keyboard's.
 *   frank_vk_from_hid(usage)   a keyboard's HID usage as a VK (VK_NONE: none)
 *   frank_vk_inject(vk, down)  a key event, from any source: recorded in the
 *                   key state, queued with its ASCII (frank_vk_ascii)
 *   frank_vk_available()       events queued; runs the poll hook first
 *                   (frank_vk_set_poll: the devices' poll, so a menu waiting
 *                   on the queue keeps them alive)
 *   frank_vk_next(&item)       the oldest event, false when none
 *   frank_vk_down(vk)          the key's state now
 *   frank_vk_flush()           the queue emptied; the key state stays
 *
 * One queue, one core: call it where frank_input_poll() is called. In C++ the
 * whole header sits in namespace vk (vk::VK_F12, vk::VirtualKeyItem): the
 * names are short on purpose, this is the vocabulary the UI code is written
 * in, and a C firmware that does not want them simply does not include it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
namespace vk {
extern "C" {
#endif

typedef enum VirtualKey {
    VK_NONE = 0,
    VK_SPACE,
    VK_0, VK_1, VK_2, VK_3, VK_4, VK_5, VK_6, VK_7, VK_8, VK_9,
    VK_KP_0, VK_KP_1, VK_KP_2, VK_KP_3, VK_KP_4, VK_KP_5, VK_KP_6, VK_KP_7, VK_KP_8, VK_KP_9,
    VK_a, VK_b, VK_c, VK_d, VK_e, VK_f, VK_g, VK_h, VK_i, VK_j, VK_k, VK_l, VK_m,
    VK_n, VK_o, VK_p, VK_q, VK_r, VK_s, VK_t, VK_u, VK_v, VK_w, VK_x, VK_y, VK_z,
    VK_A, VK_B, VK_C, VK_D, VK_E, VK_F, VK_G, VK_H, VK_I, VK_J, VK_K, VK_L, VK_M,
    VK_N, VK_O, VK_P, VK_Q, VK_R, VK_S, VK_T, VK_U, VK_V, VK_W, VK_X, VK_Y, VK_Z,
    /* the symbols, unshifted and shifted: a keyboard gives the unshifted ones
     * (frank_vk_from_hid), a layout-aware source may give either */
    VK_GRAVEACCENT, VK_QUOTE, VK_QUOTEDBL, VK_EQUALS, VK_MINUS, VK_KP_MINUS, VK_PLUS,
    VK_KP_PLUS, VK_KP_MULTIPLY, VK_ASTERISK, VK_BACKSLASH, VK_KP_DIVIDE, VK_SLASH,
    VK_KP_PERIOD, VK_PERIOD, VK_COLON, VK_COMMA, VK_SEMICOLON, VK_AMPERSAND,
    VK_VERTICALBAR, VK_HASH, VK_AT, VK_CARET, VK_DOLLAR, VK_PERCENT, VK_EXCLAIM,
    VK_QUESTION, VK_LEFTBRACE, VK_RIGHTBRACE, VK_LEFTBRACKET, VK_RIGHTBRACKET,
    VK_LEFTPAREN, VK_RIGHTPAREN, VK_LESS, VK_GREATER, VK_UNDERSCORE, VK_TILDE,
    /* modifiers */
    VK_LSHIFT, VK_RSHIFT, VK_LALT, VK_RALT, VK_LCTRL, VK_RCTRL, VK_LGUI, VK_RGUI,
    /* control and navigation */
    VK_ESCAPE, VK_PRINTSCREEN, VK_SYSREQ, VK_INSERT, VK_KP_INSERT, VK_DELETE,
    VK_KP_DELETE, VK_BACKSPACE, VK_HOME, VK_KP_HOME, VK_END, VK_KP_END, VK_PAUSE,
    VK_BREAK, VK_SCROLLLOCK, VK_NUMLOCK, VK_CAPSLOCK, VK_TAB, VK_RETURN, VK_KP_ENTER,
    VK_APPLICATION, VK_PAGEUP, VK_KP_PAGEUP, VK_PAGEDOWN, VK_KP_PAGEDOWN,
    VK_UP, VK_KP_UP, VK_DOWN, VK_KP_DOWN, VK_LEFT, VK_KP_LEFT, VK_RIGHT, VK_KP_RIGHT,
    VK_KP_CENTER,
    VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12,
    /* a pad's own buttons, as they are */
    VK_JOY_RIGHT, VK_JOY_LEFT, VK_JOY_DOWN, VK_JOY_UP, VK_JOY_A, VK_JOY_B, VK_JOY_START,
    VK_JOY_MODE, VK_JOY_C, VK_JOY_X, VK_JOY_Y, VK_JOY_Z, VK_JOY_L2, VK_JOY_R2,
    /* the emulated joystick (a pad, or the keyboard standing in for one) */
    VK_DPAD_RIGHT, VK_DPAD_LEFT, VK_DPAD_DOWN, VK_DPAD_UP, VK_DPAD_FIRE, VK_DPAD_ALTFIRE,
    VK_DPAD_START, VK_DPAD_SELECT,
    /* the menu's: from the cursor keys, Enter, Backspace, Home and the pads */
    VK_MENU_UP, VK_MENU_DOWN, VK_MENU_LEFT, VK_MENU_RIGHT, VK_MENU_ENTER, VK_MENU_HOME,
    VK_MENU_BS, VK_MENU_BACK,
    VK_VOLUMEUP, VK_VOLUMEDOWN, VK_VOLUMEMUTE,
    VK_LAST
} VirtualKey;

typedef struct VirtualKeyItem {
    VirtualKey vk;
    uint8_t    down;    /* 1: pressed, 0: released */
    uint8_t    ascii;   /* frank_vk_ascii(vk) at the time: 0 when the key has none */
} VirtualKeyItem;

VirtualKey frank_vk_from_hid(uint8_t usage);
/* The key's character on a US keyboard, unshifted (letters as their case says,
 * digits, the symbols, space; Backspace 8, Tab 9, Enter 13, Escape 27); 0 if none. */
uint8_t frank_vk_ascii(VirtualKey vk);

void frank_vk_inject(VirtualKey vk, bool down);
int  frank_vk_available(void);
bool frank_vk_next(VirtualKeyItem *item);
bool frank_vk_down(VirtualKey vk);
void frank_vk_flush(void);
void frank_vk_set_poll(void (*poll)(void));

#ifdef __cplusplus
}  /* extern "C" */
}  /* namespace vk */
#endif
