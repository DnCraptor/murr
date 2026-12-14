/*
 * MURR — drivers/input/vkeys.c checked on the host: the ranges the UIs count
 * on, the HID table against the usage numbers, the characters, the queue.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include "frank/vkeys.h"

static int failures = 0;
#define FAIL(...) do { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } while (0)
#define CHECK(c, ...) do { if (!(c)) FAIL(__VA_ARGS__); } while (0)

static int polls;
static void poll(void) { polls++; }

int main(void) {
    /* ---- 1. the contiguous ranges and the pads after the keys ---- */
    CHECK(VK_9 - VK_0 == 9 && VK_KP_9 - VK_KP_0 == 9, "digit ranges");
    CHECK(VK_z - VK_a == 25 && VK_Z - VK_A == 25, "letter ranges");
    CHECK(VK_F12 - VK_F1 == 11, "F-key range");
    CHECK(VK_LAST < 256, "VK_LAST %d: a VK must fit a byte", VK_LAST);
    for (int v = VK_NONE + 1; v < VK_JOY_RIGHT; v++) {
        /* every keyboard key sits below VK_JOY_RIGHT: a menu's "is this a pad's
         * or the menu's own key" test is one comparison */
        CHECK(v != VK_MENU_UP && v != VK_DPAD_FIRE, "pad keys below VK_JOY_RIGHT");
    }
    CHECK(VK_DPAD_RIGHT > VK_JOY_RIGHT && VK_MENU_UP > VK_JOY_RIGHT && VK_VOLUMEUP > VK_JOY_RIGHT,
          "the pads', the menu's and the volume keys after VK_JOY_RIGHT");

    /* ---- 2. the HID table: the usage numbers of page 7 ---- */
    static const struct { uint8_t usage; VirtualKey vk; } hid[] = {
        { 0x04, VK_A }, { 0x1D, VK_Z }, { 0x1E, VK_1 }, { 0x26, VK_9 }, { 0x27, VK_0 },
        { 0x28, VK_RETURN }, { 0x29, VK_ESCAPE }, { 0x2A, VK_BACKSPACE }, { 0x2B, VK_TAB },
        { 0x2C, VK_SPACE }, { 0x2D, VK_MINUS }, { 0x2E, VK_EQUALS }, { 0x2F, VK_LEFTBRACKET },
        { 0x30, VK_RIGHTBRACKET }, { 0x31, VK_BACKSLASH }, { 0x32, VK_BACKSLASH },
        { 0x33, VK_SEMICOLON }, { 0x34, VK_QUOTE }, { 0x35, VK_TILDE }, { 0x36, VK_COMMA },
        { 0x37, VK_PERIOD }, { 0x38, VK_SLASH }, { 0x39, VK_CAPSLOCK }, { 0x3A, VK_F1 },
        { 0x45, VK_F12 }, { 0x46, VK_PRINTSCREEN }, { 0x47, VK_SCROLLLOCK }, { 0x48, VK_PAUSE },
        { 0x49, VK_INSERT }, { 0x4A, VK_HOME }, { 0x4B, VK_PAGEUP }, { 0x4C, VK_DELETE },
        { 0x4D, VK_END }, { 0x4E, VK_PAGEDOWN }, { 0x4F, VK_RIGHT }, { 0x50, VK_LEFT },
        { 0x51, VK_DOWN }, { 0x52, VK_UP }, { 0x53, VK_NUMLOCK }, { 0x54, VK_KP_DIVIDE },
        { 0x55, VK_KP_MULTIPLY }, { 0x56, VK_KP_MINUS }, { 0x57, VK_KP_PLUS },
        { 0x58, VK_KP_ENTER }, { 0x59, VK_KP_1 }, { 0x61, VK_KP_9 }, { 0x62, VK_KP_0 },
        { 0x63, VK_KP_PERIOD }, { 0x64, VK_LESS }, { 0x65, VK_APPLICATION },
        { 0x7F, VK_VOLUMEMUTE }, { 0x80, VK_VOLUMEUP }, { 0x81, VK_VOLUMEDOWN },
        { 0xE0, VK_LCTRL }, { 0xE1, VK_LSHIFT }, { 0xE2, VK_LALT }, { 0xE3, VK_LGUI },
        { 0xE4, VK_RCTRL }, { 0xE5, VK_RSHIFT }, { 0xE6, VK_RALT }, { 0xE7, VK_RGUI },
        { 0x00, VK_NONE }, { 0x03, VK_NONE }, { 0x82, VK_NONE }, { 0xFF, VK_NONE },
    };
    for (unsigned i = 0; i < sizeof hid / sizeof hid[0]; i++)
        CHECK(frank_vk_from_hid(hid[i].usage) == hid[i].vk, "usage 0x%02X -> %d, want %d",
              hid[i].usage, frank_vk_from_hid(hid[i].usage), hid[i].vk);
    for (int u = 0x04; u <= 0x1D; u++)
        CHECK((int)frank_vk_from_hid((uint8_t)u) == (int)VK_A + (u - 0x04), "letter usage 0x%02X", u);

    /* ---- 3. the characters ---- */
    CHECK(frank_vk_ascii(VK_A) == 'A' && frank_vk_ascii(VK_z) == 'z' && frank_vk_ascii(VK_7) == '7'
          && frank_vk_ascii(VK_KP_3) == '3' && frank_vk_ascii(VK_SPACE) == ' ', "letters, digits, space");
    CHECK(frank_vk_ascii(VK_RETURN) == 13 && frank_vk_ascii(VK_KP_ENTER) == 13
          && frank_vk_ascii(VK_BACKSPACE) == 8 && frank_vk_ascii(VK_TAB) == 9
          && frank_vk_ascii(VK_ESCAPE) == 27, "control characters");
    CHECK(frank_vk_ascii(VK_LEFTBRACKET) == '[' && frank_vk_ascii(VK_TILDE) == '~'
          && frank_vk_ascii(VK_KP_DIVIDE) == '/', "symbols");
    CHECK(frank_vk_ascii(VK_F1) == 0 && frank_vk_ascii(VK_LSHIFT) == 0 && frank_vk_ascii(VK_MENU_ENTER) == 0
          && frank_vk_ascii(VK_NONE) == 0 && frank_vk_ascii(VK_LAST) == 0, "keys without a character");
    for (int v = VK_NONE; v < VK_LAST; v++) {
        const uint8_t c = frank_vk_ascii((VirtualKey)v);
        CHECK(c == 0 || c == 8 || c == 9 || c == 13 || c == 27 || (c >= 32 && c < 127),
              "VK %d gives 0x%02X: a menu takes 32..126 as text", v, c);
    }

    /* ---- 4. the queue and the key state ---- */
    VirtualKeyItem it;
    CHECK(frank_vk_available() == 0 && !frank_vk_next(&it), "empty at start");
    frank_vk_set_poll(poll);
    frank_vk_inject(VK_A, true);
    frank_vk_inject(VK_LSHIFT, true);
    CHECK(frank_vk_down(VK_A) && frank_vk_down(VK_LSHIFT) && !frank_vk_down(VK_B), "state after presses");
    CHECK(frank_vk_available() == 2 && polls == 1, "two queued, the poll hook run once");
    CHECK(frank_vk_next(&it) && it.vk == VK_A && it.down && it.ascii == 'A', "the first event");
    frank_vk_inject(VK_A, false);
    CHECK(!frank_vk_down(VK_A) && frank_vk_down(VK_LSHIFT), "state after a release");
    CHECK(frank_vk_next(&it) && it.vk == VK_LSHIFT && it.down && it.ascii == 0, "the second event");
    CHECK(frank_vk_next(&it) && it.vk == VK_A && !it.down, "the release");
    CHECK(!frank_vk_next(&it), "drained");
    /* overflow: the 33rd event is dropped, its state kept */
    for (int i = 0; i < 40; i++) frank_vk_inject(VK_MENU_DOWN, (i & 1) == 0);
    CHECK(frank_vk_available() == 32, "the queue holds 32 (%d)", frank_vk_available());
    CHECK(!frank_vk_down(VK_MENU_DOWN), "the state follows the last event even when it was dropped");
    frank_vk_flush();
    CHECK(frank_vk_available() == 0 && frank_vk_down(VK_LSHIFT), "flush empties the queue, keeps the state");
    frank_vk_inject(VK_LAST, true);
    frank_vk_inject((VirtualKey)-1, true);
    CHECK(frank_vk_available() == 0 && !frank_vk_down(VK_LAST), "a key outside the vocabulary is ignored");
    /* the ring wraps */
    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 20; i++) frank_vk_inject(VK_RIGHT, true);
        for (int i = 0; i < 20; i++)
            CHECK(frank_vk_next(&it) && it.vk == VK_RIGHT, "round %d event %d", round, i);
    }
    CHECK(!frank_vk_next(&it), "drained after the rounds");

    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("vkeys: OK\n");
    return 0;
}
