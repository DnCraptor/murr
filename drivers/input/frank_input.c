/*
 * frank-sdk — keyboard, mouse and gamepads (frank/input.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/input.h"

#include <stdio.h>

#include "frank/platform.h"
#include "hardware/clocks.h"
#include "pico/stdlib.h"

#if FRANK_USB_HOST
#include "usbhid.h"
#endif
#if FRANK_NO_PS2   /* PIO-USB has PS/2's PIO (cmake/board.cmake) */
#undef FRANK_HAS_PS2
#endif
#ifdef FRANK_HAS_PS2
#include "ps2.h"
extern bool ps2_set2_decode(uint8_t b, uint8_t *hid, bool *down);
/* No PS/2 mouse: a firmware that needs none (FRANK_INPUT_NO_MOUSE), or a UART
 * console on the mouse's pins (M2: GPIO 0/1, board.yaml `shared`) */
#if defined(FRANK_PS2_MOUSE_CLK) && (defined(FRANK_INPUT_NO_MOUSE) || (defined(LIB_PICO_STDIO_UART) && \
    (FRANK_PS2_MOUSE_CLK == PICO_DEFAULT_UART_TX_PIN || FRANK_PS2_MOUSE_CLK == PICO_DEFAULT_UART_RX_PIN || \
     FRANK_PS2_MOUSE_DAT == PICO_DEFAULT_UART_TX_PIN || FRANK_PS2_MOUSE_DAT == PICO_DEFAULT_UART_RX_PIN)))
#undef FRANK_PS2_MOUSE_CLK
#undef FRANK_PS2_MOUSE_DAT
#endif
#ifndef FRANK_PS2_MOUSE_CLK
#define FRANK_PS2_NO_MOUSE 1
#define FRANK_PS2_MOUSE_CLK FRANK_PS2_KBD_CLK   /* (not initialised) */
#define FRANK_PS2_MOUSE_DAT FRANK_PS2_KBD_DAT
#endif
#if FRANK_PS2_KBD_DAT != FRANK_PS2_KBD_CLK + 1 || FRANK_PS2_MOUSE_DAT != FRANK_PS2_MOUSE_CLK + 1
#error "frank-sdk PS/2: data must be clock + 1 (the PIO program's layout)"
#endif
#endif
#if FRANK_NO_NESPAD
#undef FRANK_HAS_NESPAD
#endif
#ifdef FRANK_HAS_NESPAD
#include "nespad.h"
#endif

/* ---- PS/2 keyboard events, queued with their modifiers ---- */
#define KQ 32
static frank_key_t kq[KQ];
static unsigned kq_head, kq_tail;
#ifdef FRANK_HAS_PS2
static uint8_t ps2_mods;
#endif
static frank_key_t last_key;
static uint32_t key_count;

#ifdef FRANK_HAS_PS2
static void kq_put(uint8_t key, bool down, uint8_t mods) {
    if (kq_head - kq_tail >= KQ) return;
    kq[kq_head++ % KQ] = (frank_key_t){key, down, mods};
}

#endif
#if FRANK_USB_HOST || defined(FRANK_HAS_PS2)
static uint8_t mod_bit(uint8_t hid) {
    return hid >= 0xE0 && hid <= 0xE7 ? (uint8_t)(1u << (hid - 0xE0)) : 0;
}

#endif

/* ---- flash writes beside PIO-USB ----
 * The firmware's own flash erases and programs (an asset cache, saves) wrap
 * their flash call in these instead of save_and_disable_interrupts(). With
 * RP2350 PIO-USB, interrupts below priority 0x20 stay off as before (BASEPRI), and
 * TIMER1 alarm 3, at priority 0, sends the USB SOFs every millisecond from
 * SRAM (pio_usb_host_keepalive_frame): the keyboard and mouse stay awake
 * through an erase. Everything on that path runs from SRAM and leaves the
 * XIP and the PSRAM alone. RP2040 has no BASEPRI or TIMER1: use the normal
 * interrupt mask there, even with PIO-USB (USB can pause through flash writes). */
#if !PICO_RP2040 && (FRANK_USB_HOST == 2 || FRANK_USB_HOST == 3)
#include "hardware/irq.h"
#include "hardware/structs/timer.h"
#include "pio_usb.h"
#define KEEPALIVE_ALARM 3
#define KEEPALIVE_IRQ TIMER1_IRQ_3
#define KEEPALIVE_BASEPRI 0x20u

static void __not_in_flash_func(keepalive_isr)(void) {
    timer1_hw->intr = 1u << KEEPALIVE_ALARM;
    timer1_hw->alarm[KEEPALIVE_ALARM] = timer1_hw->timerawl + 1000u;
    pio_usb_host_keepalive_frame();
}

uint32_t __not_in_flash_func(frank_input_flash_begin)(void) {
    static bool set_up;
    if (!set_up) {
        set_up = true;
        irq_set_exclusive_handler(KEEPALIVE_IRQ, keepalive_isr);
        irq_set_priority(KEEPALIVE_IRQ, 0);
    }
    uint32_t old;
    __asm volatile("mrs %0, basepri" : "=r"(old));
    const uint32_t pri = KEEPALIVE_BASEPRI;
    __asm volatile("msr basepri, %0" ::"r"(pri) : "memory");
    timer1_hw->intr = 1u << KEEPALIVE_ALARM;
    timer1_hw->alarm[KEEPALIVE_ALARM] = timer1_hw->timerawl + 1000u;
    hw_set_bits(&timer1_hw->inte, 1u << KEEPALIVE_ALARM);
    irq_set_enabled(KEEPALIVE_IRQ, true);
    return old;
}

void __not_in_flash_func(frank_input_flash_end)(uint32_t state) {
    hw_clear_bits(&timer1_hw->inte, 1u << KEEPALIVE_ALARM);
    timer1_hw->armed = 1u << KEEPALIVE_ALARM;   /* disarm */
    timer1_hw->intr = 1u << KEEPALIVE_ALARM;
    irq_set_enabled(KEEPALIVE_IRQ, false);
    __asm volatile("msr basepri, %0" ::"r"(state) : "memory");
}
#else
#include "hardware/sync.h"
uint32_t __not_in_flash_func(frank_input_flash_begin)(void) { return save_and_disable_interrupts(); }
void __not_in_flash_func(frank_input_flash_end)(uint32_t state) { restore_interrupts(state); }
#endif

static void cmd_keys(const char *args);
#if FRANK_USB_HOST
static void cmd_padlog(const char *args);
#endif

static int ps2_kbd_clk = -1;
static bool nespad_on = true;
void frank_input_set_ps2_kbd_pin(int clk) { ps2_kbd_clk = clk; }
void frank_input_set_nespad(bool on) { nespad_on = on; }
static int nes_clk = -1, nes_data, nes_latch, nes_pads;
void frank_input_set_nespad_pins(int clk, int data, int latch, int pads) {
    nes_clk = clk;
    nes_data = data;
    nes_latch = latch;
    nes_pads = pads;
}

void frank_input_init(void) {
    frank_console_add("keys", cmd_keys, "keyboards, mice, pads: what is connected, the keys held now");
#if FRANK_USB_HOST
    frank_console_add("padlog", cmd_padlog, "on|off: every changed pad report printed as it comes (a pad's layout)");
#endif
#if FRANK_USB_HOST
    usbhid_init();
#endif
#ifdef FRANK_HAS_PS2
    const uint kclk = ps2_kbd_clk >= 0 ? (uint)ps2_kbd_clk : FRANK_PS2_KBD_CLK;
#if FRANK_PS2_NO_MOUSE
    const uint mclk = kclk;   /* keyboard only: ps2_init is told by the same pin */
#else
    const uint mclk = FRANK_PS2_MOUSE_CLK;
#endif
    if (ps2_init(PIO_INSTANCE(FRANK_PIO_PS2), kclk, mclk)) {
#if !FRANK_PS2_NO_MOUSE
        ps2_mouse_init_device();
#endif
    } else {
        printf("input: PS/2 init failed\n");
    }
#endif
#ifdef FRANK_HAS_NESPAD
    if (nespad_on && !(nes_clk >= 0 ? nespad_begin2(clock_get_hz(clk_sys) / 1000, (uint8_t)nes_clk, (uint8_t)nes_data,
                                                    (uint8_t)nes_latch, (uint8_t)nes_pads)
                                     : nespad_begin(clock_get_hz(clk_sys) / 1000, FRANK_NESPAD_CLK, FRANK_NESPAD_DATA,
                                                    FRANK_NESPAD_LATCH)))
        printf("input: NES init failed\n");
#endif
    printf("input:%s%s%s\n",
#if FRANK_USB_HOST
           FRANK_USB_HOST == 3   ? " USB host (native and PIO-USB)"
           : FRANK_USB_HOST == 2 ? " USB host (PIO-USB)"
                                 : " USB host",
#else
           "",
#endif
#ifdef FRANK_HAS_PS2
           " PS/2",
#else
           "",
#endif
#ifdef FRANK_HAS_NESPAD
           " NES pad"
#else
           ""
#endif
    );
}

#ifdef FRANK_HAS_PS2
static bool ps2_kbd_seen;
static uint32_t ps2_held[8];   /* the keys down now, by HID usage */
#endif

#ifndef FRANK_INPUT_DEL_DVI_MS
#define FRANK_INPUT_DEL_DVI_MS 6000
#endif
extern void frank_video_force_dvi(void) __attribute__((weak));
extern bool frank_video_dvi_forced(void) __attribute__((weak));

/* DEL held in the first seconds after boot: plain DVI (frank/video.h). A USB
 * keyboard behind a hub enumerates late; its first report counts. */
static void del_dvi_watch(void) {
#if FRANK_INPUT_DEL_DVI_MS
    static bool done;
    if (done || !frank_video_force_dvi) return;
    if (to_ms_since_boot(get_absolute_time()) > FRANK_INPUT_DEL_DVI_MS) {
        done = true;
        return;
    }
    if (!frank_input_key_held(0x4C) && !frank_input_key_held(0x63)) return;   /* Delete, keypad Delete */
    done = true;
    if (frank_video_dvi_forced && frank_video_dvi_forced()) return;
    frank_video_force_dvi();
    printf("input: DEL held at power-on: DVI this boot\n");
#endif
}

void frank_input_poll(void) {
#if FRANK_USB_HOST
    frank_usb_poll(usbhid_task);
#endif
#ifdef FRANK_HAS_PS2
    for (int b; (b = ps2_kbd_get_byte()) >= 0;) {
        ps2_kbd_seen = true;
        uint8_t hid;
        bool down;
        if (!ps2_set2_decode((uint8_t)b, &hid, &down)) continue;
        uint8_t m = mod_bit(hid);
        ps2_mods = down ? (ps2_mods | m) : (ps2_mods & ~m);
        if (down) ps2_held[hid >> 5] |= 1u << (hid & 31);
        else ps2_held[hid >> 5] &= ~(1u << (hid & 31));
        kq_put(hid, down, ps2_mods);
        if (hid == 0x48) kq_put(hid, false, ps2_mods);   /* Pause has no release */
    }
    ps2_mouse_poll();
#endif
#ifdef FRANK_HAS_NESPAD
    /* Never wait for the pads (a read takes ~100 us, 500 us to time out with
     * none plugged in, and this runs every pass of a main loop): a read is
     * started, and taken on a later pass once the PIO has it; one every 4 ms
     * at most, a read lost after 2 ms (frank-amiga: 14% of core 0 before). */
    if (nespad_on) {
        static bool nes_pending;
        static uint32_t nes_t;
        const uint32_t now = time_us_32();
        if (nes_pending) {
            if (nespad_read_ready()) { nespad_read_finish(); nes_pending = false; }
            else if (now - nes_t > 2000) nes_pending = false;
        }
        if (!nes_pending && now - nes_t >= 4000) { nespad_read_start(); nes_t = now; nes_pending = true; }
    }
#endif
    del_dvi_watch();
}

bool frank_input_key(frank_key_t *ev) {
#if FRANK_USB_HOST
    uint8_t code;
    int down;
    if (usbhid_get_key_action(&code, &down)) {
        static uint8_t usb_mods;
        uint8_t m = mod_bit(code);
        usb_mods = down ? (usb_mods | m) : (usb_mods & ~m);
        *ev = (frank_key_t){code, down != 0, usb_mods};
        last_key = *ev;
        key_count++;
        return true;
    }
#endif
    if (kq_tail == kq_head) return false;
    *ev = kq[kq_tail++ % KQ];
    last_key = *ev;
    key_count++;
    return true;
}

bool frank_input_key_held(uint8_t key) {
#if FRANK_USB_HOST
    if (usbhid_key_held(key)) return true;
#endif
#ifdef FRANK_HAS_PS2
    if (ps2_held[key >> 5] & (1u << (key & 31))) return true;
#endif
    (void)key;
    return false;
}

bool frank_input_mouse(int *dx, int *dy, int *wheel, uint8_t *buttons) {
    bool any = false;
    int x = 0, y = 0, w = 0;
    uint8_t b = 0;
#if FRANK_USB_HOST
    usbhid_mouse_state_t m;
    usbhid_get_mouse_state(&m);
    if (m.has_motion) {
        x += m.dx;
        y += m.dy;
        any = true;
    }
    w += m.wheel;
    b |= m.buttons;   /* held: a click without motion, a drag held still */
#endif
#ifdef FRANK_HAS_PS2
    int16_t px, py;
    int8_t pw;
    uint8_t pb = 0;
    if (ps2_mouse_get_state(&px, &py, &pw, &pb)) {
        x += px;
        y += py;
        w -= pw;   /* PS/2 counts towards the user as +, USB and SDL away from them */
        any = true;
    }
    b |= pb;
#endif
    static uint8_t last_b;
    if (w || b != last_b) any = true;
    last_b = b;
    *dx = x;
    *dy = y;
    *wheel = w;
    *buttons = b;
    return any;
}

#ifdef FRANK_HAS_NESPAD
/* nespad bits -> FRANK_PAD_* (B = south, A = east on the NES/SNES layout) */
static uint32_t from_nes(uint32_t s) {
    uint32_t p = 0;
    if (s & DPAD_UP) p |= FRANK_PAD_UP;
    if (s & DPAD_DOWN) p |= FRANK_PAD_DOWN;
    if (s & DPAD_LEFT) p |= FRANK_PAD_LEFT;
    if (s & DPAD_RIGHT) p |= FRANK_PAD_RIGHT;
    if (s & DPAD_A) p |= FRANK_PAD_EAST;
    if (s & DPAD_B) p |= FRANK_PAD_SOUTH;
    if (s & DPAD_X) p |= FRANK_PAD_NORTH;
    if (s & DPAD_Y) p |= FRANK_PAD_WEST;
    if (s & DPAD_LT) p |= FRANK_PAD_L1;
    if (s & DPAD_RT) p |= FRANK_PAD_R1;
    if (s & DPAD_START) p |= FRANK_PAD_START;
    if (s & DPAD_SELECT) p |= FRANK_PAD_SELECT;
    return p;
}
#endif

uint32_t frank_input_pad(int n) {
    uint32_t p = 0;
#if FRANK_USB_HOST
    if (n == 0) p |= usbhid_gamepad_buttons();   /* GP_* == FRANK_PAD_* */
#endif
#ifdef FRANK_HAS_NESPAD
    p |= from_nes(n == 0 ? nespad_state : nespad_state2);
#endif
    (void)n;
    return p;
}

void frank_input_pad_axes(int n, int8_t axes[4]) {
    for (int i = 0; i < 4; i++) axes[i] = 0;
#if FRANK_USB_HOST
    if (n == 0) usbhid_gamepad_axes(axes);
#endif
    (void)n;
}

uint32_t frank_input_pad_usb(void) {
#if FRANK_USB_HOST
    return usbhid_gamepad_buttons();
#else
    return 0;
#endif
}

int frank_input_pad_usb_count(void) {
#if FRANK_USB_HOST
    return usbhid_gamepad_slots();
#else
    return 0;
#endif
}

uint32_t frank_input_pad_usb_n(int n) {
#if FRANK_USB_HOST
    return usbhid_gamepad_buttons_n(n);
#else
    (void)n;
    return 0;
#endif
}

uint32_t frank_input_pad_usb_id(int n) {
#if FRANK_USB_HOST
    return usbhid_gamepad_id_n(n);
#else
    (void)n;
    return 0;
#endif
}

uint32_t frank_input_pad_nes(int n) {
#ifdef FRANK_HAS_NESPAD
    return from_nes(n == 0 ? nespad_state : nespad_state2);
#else
    (void)n;
    return 0;
#endif
}

bool frank_input_pad_connected(void) {
#if FRANK_USB_HOST
    return usbhid_gamepad_connected() != 0;
#else
    return false;
#endif
}

int frank_input_keyboard(void) {
#if FRANK_USB_HOST
    if (usbhid_keyboard_connected()) return FRANK_KBD_USB;
#endif
#ifdef FRANK_HAS_PS2
    if (ps2_kbd_seen) return FRANK_KBD_PS2;
#endif
    return FRANK_KBD_NONE;
}

void frank_input_report(void) {
#if FRANK_USB_HOST
    printf("USB: keyboard %s, mouse %s, gamepad %s\n", usbhid_keyboard_connected() ? "yes" : "no",
           usbhid_mouse_connected() ? "yes" : "no", usbhid_gamepad_connected() ? "yes" : "no");
    usbhid_report();
#endif
#ifdef FRANK_HAS_PS2
    printf("PS/2: mouse %s\n", ps2_mouse_is_initialized() ? "yes" : "no");
#endif
    printf("keys seen %lu, last: 0x%02x %s (mods 0x%02x); pads 0x%05lx 0x%05lx\n", (unsigned long)key_count,
           last_key.key, last_key.down ? "down" : "up", last_key.modifiers,
           (unsigned long)frank_input_pad(0), (unsigned long)frank_input_pad(1));
    printf("held:");
    for (int k = 1; k < 256; k++)
        if (frank_input_key_held((uint8_t)k)) printf(" 0x%02x", k);
    printf("\n");
}

static void cmd_keys(const char *args) {
    (void)args;
    frank_input_report();
}

#if FRANK_USB_HOST
/* "padlog on|off": each pad report that changed, printed as it comes */
static void cmd_padlog(const char *args) {
    while (*args == ' ') args++;
    usbhid_log_reports = args[0] == 'o' && args[1] == 'n';
    printf("padlog %s\n", usbhid_log_reports ? "on" : "off");
}
#endif


