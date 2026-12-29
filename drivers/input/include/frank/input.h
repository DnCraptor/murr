/*
 * frank-sdk — keyboard, mouse and gamepads, whatever the board has.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * Sources, merged:
 *   USB host   TinyUSB on the native port (FRANK_USB_HOST=native) or on PIO-USB
 *              (=pio: Z0's second socket, FZ's J7, M1/M2 with an adapter),
 *              or both at once (=both, Z0), through a hub: keyboards, mice, HID and XInput gamepads
 *              (frank-war2/castle's driver: vendor layouts, a report parser);
 *   PS/2       keyboard and mouse on one PIO (frank-dos); the keyboard's set-2
 *              codes come out as HID usage codes, like a USB keyboard's;
 *   NES/SNES   up to two pads on the shared latch/clock (frank-dos), the SNES
 *              pad's 12 buttons (pico-speccy).
 * Keys are HID usage codes (class/hid/hid.h HID_KEY_*). Gamepad buttons are the
 * FRANK_PAD_* bits below, the same for every kind of pad. A menu that wants one
 * named-key stream from all of them: frank/vkeys.h.
 *
 * USB host on the native port leaves no USB console: build with the UART
 * console (-uart), or put the host on PIO-USB and keep the CDC console
 * (frank-dos's dual-role usb_console). Call frank_input_poll() from the main
 * loop on core 0: TinyUSB must never be entered from core 1 (it toggles the USB
 * interrupt on the calling core and took the HDMI IRQ down once).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FRANK_PAD_UP     0x00001u
#define FRANK_PAD_DOWN   0x00002u
#define FRANK_PAD_LEFT   0x00004u
#define FRANK_PAD_RIGHT  0x00008u
#define FRANK_PAD_SOUTH  0x00010u   /* A on Xbox, B on Nintendo, cross */
#define FRANK_PAD_EAST   0x00020u
#define FRANK_PAD_WEST   0x00040u
#define FRANK_PAD_NORTH  0x00080u
#define FRANK_PAD_L1     0x00100u
#define FRANK_PAD_R1     0x00200u
#define FRANK_PAD_L2     0x00400u
#define FRANK_PAD_R2     0x00800u
#define FRANK_PAD_START  0x01000u
#define FRANK_PAD_SELECT 0x02000u
#define FRANK_PAD_L3     0x04000u
#define FRANK_PAD_R3     0x08000u
#define FRANK_PAD_HOME   0x10000u

typedef struct {
    uint8_t key;        /* HID usage code */
    bool down;
    uint8_t modifiers;  /* HID modifier bits after this event */
} frank_key_t;

/* Before frank_input_init(), for a firmware that moves a device at run time (a
 * UART log on the keyboard's pins, a DAC board's I2C on them): the PS/2
 * keyboard's clock pin (data = clock + 1; -1 = the board's), and whether the
 * NES pads are read at all (false: their pins have another use this boot). */
void frank_input_set_ps2_kbd_pin(int clk);
void frank_input_set_nespad(bool on);
/* Before frank_input_init(): the NES/SNES pads' pins when the firmware's wiring
 * is not the board file's (pads: 1, or 2 with the second pad's data on data + 1;
 * pins above GPIO31 move the block's gpio_base to 16). */
void frank_input_set_nespad_pins(int clk, int data, int latch, int pads);
void frank_input_init(void);
/* From the main loop (core 0), every pass or frame. In the first
 * FRANK_INPUT_DEL_DVI_MS after boot (6 s; 0: off), DEL or keypad DEL held
 * on any keyboard calls frank_video_force_dvi(): the picture back to plain
 * DVI for a monitor that shows nothing since the sound was set to HDMI. */
void frank_input_poll(void);

/* The next key event; false when none is queued. */
bool frank_input_key(frank_key_t *ev);
/* The key (HID usage) held down now on any keyboard, USB (its latest report:
 * a key held while the keyboard enumerated counts) or PS/2. After
 * frank_input_poll(). */
bool frank_input_key_held(uint8_t key);
/* Mouse motion since the last call (dy: up is +, unlike USB and SDL), the wheel
 * (away from the user is +, from every mouse), the buttons held now (bit 0
 * left, 1 right, 2 middle; also when the mouse did not move: a click, a drag
 * held still). False when nothing moved and no button changed. */
bool frank_input_mouse(int *dx, int *dy, int *wheel, uint8_t *buttons);
/* Pad 0: the first USB pad or the first NES pad, merged; pad 1: the second. */
uint32_t frank_input_pad(int n);
/* Pad 0's analog sticks: LX LY RX RY, -127..127, +x right, +y down (0 when
 * centred, or the pad has none: NES pads, D-pad-only USB pads). Pad 1: 0. */
void frank_input_pad_axes(int n, int8_t axes[4]);
/* A USB gamepad is connected (a NES port cannot tell). */
bool frank_input_pad_connected(void);
/* The keyboard as far as it is known: FRANK_KBD_USB while a USB keyboard is
 * enumerated, FRANK_KBD_PS2 once the PS/2 keyboard sent anything (its 0xAA at
 * power-on, or a key; the driver only listens, so an idle PS/2 keyboard
 * plugged in after power-on is not seen until a key), else FRANK_KBD_NONE. */
enum { FRANK_KBD_NONE, FRANK_KBD_USB, FRANK_KBD_PS2 };
int frank_input_keyboard(void);
/* The same buttons by source, for firmware that maps them differently: USB
 * pads only, or NES/SNES port n only (B = SOUTH, A = EAST, Y = WEST, X = NORTH). */
uint32_t frank_input_pad_usb(void);
uint32_t frank_input_pad_nes(int n);
/* USB pads one by one (two players, each with a pad of their own): numbered
 * 0.. in the order they were connected, a pad keeping its number while
 * others come and go (up to FRANK_INPUT_USB_PADS). The count is the highest
 * number in use + 1; a pad's buttons; its VID << 16 | PID, 0 when there is
 * no pad at that number. */
#define FRANK_INPUT_USB_PADS 4
int frank_input_pad_usb_count(void);
uint32_t frank_input_pad_usb_n(int n);
uint32_t frank_input_pad_usb_id(int n);

/* "keys" console command: what is connected, the last events */
void frank_input_report(void);

/* Around the firmware's own flash erase/program, in place of
 * save_and_disable_interrupts()/restore_interrupts(): with RP2350 PIO-USB
 * the USB SOFs go on meanwhile (from SRAM). RP2040 uses plain interrupt
 * masking, so SOFs pause during flash operations. Both calls and the code
 * between them in SRAM. */
uint32_t frank_input_flash_begin(void);
void frank_input_flash_end(uint32_t state);

#ifdef __cplusplus
}
#endif
