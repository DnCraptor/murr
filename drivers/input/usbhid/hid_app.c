/*
 * USB HID Host Application Callbacks
 * Implements TinyUSB Host callbacks for keyboard, mouse and gamepads
 *
 * Based on TinyUSB HID host example. The gamepad decoders (vendor layouts,
 * the RIP descriptor parser fallback, XInput) come from pico-speccy.
 * SPDX-License-Identifier: MIT
 */

#include "hid_pad_layout.h"
#include "hid_mouse.h"
#include "hardware/structs/usb_dpram.h"
#include "hardware/address_mapped.h"
#include "pico/time.h"
#include "hardware/regs/usb.h"
#include "hardware/irq.h"
#include "hardware/structs/usb.h"
#include "frank/platform.h"
#include "tusb.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#if CFG_TUH_RPI_PIO_USB
#include "pio_usb.h"
#if CFG_TUH_RPI_PIO_USB && !PICO_RP2040
#include "pio_usb_ll.h"   /* PIO_USB_ROOT_PORT */
#include "hardware/irq.h"
#include "hardware/timer.h"
#include "hardware/structs/timer.h"
/* The PIO-USB frame (the SOF and the frame's transactions) from a timer alarm
 * of its own, the handler in SRAM, above the other timers' priority - not from
 * the SDK's alarm pool. That dispatcher is flash code behind interrupts of its
 * own priority: in a firmware whose XIP cache is kept busy (pico-amiga: the
 * guest's RAM is PSRAM on the same cache, and a 1 kHz audio alarm beside it)
 * the SOF came tens of microseconds early or late from one frame to the next.
 * A device on the port itself does not mind; a hub times the end of the frame
 * from the SOFs, saw the device behind it answer across that point and
 * disabled its port about a second after the device was configured (Z0, a
 * 214b:7250 hub: port status 0x0101, C_PORT_ENABLE). TIMER1: alarm 0 is the
 * stall watch, 1 the profiler, 3 the flash keep-alive (frank_input.c), whose
 * BASEPRI 0x20 holds this one off while the flash is written.
 *
 * With a device on the port the alarm comes USB_FRAME_LEAD_US before the frame
 * and the handler waits for the timer's tick: the interrupt's own latency (an
 * instruction held by a PSRAM or flash read, a section with interrupts off)
 * stays out of the SOF's time. 1% of the core, and only then. */
#define USB_FRAME_ALARM 2
#define USB_FRAME_IRQ TIMER1_IRQ_2
#define USB_FRAME_LEAD_US 10u
static uint32_t usb_frame_target;   /* the next frame's time */

static void __not_in_flash_func(usb_frame_isr)(void) {
    timer1_hw->intr = 1u << USB_FRAME_ALARM;
    const uint32_t t = usb_frame_target;
    const uint32_t lead = PIO_USB_ROOT_PORT(0)->connected ? USB_FRAME_LEAD_US : 0u;
    usb_frame_target += 1000u;
    if ((int32_t)(usb_frame_target - lead - timer1_hw->timerawl) <= 100) usb_frame_target = timer1_hw->timerawl + 1000u;
    timer1_hw->alarm[USB_FRAME_ALARM] = usb_frame_target - lead;
    while ((int32_t)(timer1_hw->timerawl - t) < 0) continue;   /* at most the lead */
    pio_usb_host_frame();
}

static void usb_frame_start(void) {
    irq_set_exclusive_handler(USB_FRAME_IRQ, usb_frame_isr);
    irq_set_priority(USB_FRAME_IRQ, 0x40);
    usb_frame_target = timer1_hw->timerawl + 1000u;
    timer1_hw->intr = 1u << USB_FRAME_ALARM;
    hw_set_bits(&timer1_hw->inte, 1u << USB_FRAME_ALARM);
    timer1_hw->alarm[USB_FRAME_ALARM] = usb_frame_target;
    irq_set_enabled(USB_FRAME_IRQ, true);
}
#endif
#endif
#include "usbhid.h"
#include "hid_rip.h"
#include "xinput_host.h"
#include <stdio.h>
#include <string.h>

// Only compile if USB Host is enabled
#if CFG_TUH_ENABLED

//--------------------------------------------------------------------
// Internal state
//--------------------------------------------------------------------

#define MAX_REPORT 4

// Per-device, per-instance HID info for generic report parsing
// Index by dev_addr * CFG_TUH_HID + instance (simplified indexing)
static struct {
    uint8_t report_count;
    tuh_hid_report_info_t report_info[MAX_REPORT];
    uint16_t vid, pid;
} hid_info[CFG_TUH_HID];

// Generic pads decoded by their descriptor (hid_pad_layout.h; parsed at mount
// for itf_protocol NONE interfaces, used by process_generic_report)
static hid_pad_layout_t pad_layout[CFG_TUH_HID];

// Gamepad buttons (GP_*) by HID instance and by XInput device
static volatile uint32_t gp_hid[CFG_TUH_HID];
static volatile uint32_t gp_xinput[CFG_TUH_DEVICE_MAX + 1];
static volatile uint8_t gp_is_pad[CFG_TUH_HID], gp_xinput_on[CFG_TUH_DEVICE_MAX + 1];
// Their sticks (LX LY RX RY, -127..127, +y down), the same slots
static volatile int8_t gp_hid_axes[CFG_TUH_HID][4];
static volatile int8_t gp_xinput_axes[CFG_TUH_DEVICE_MAX + 1][4];

/* the last report of each interface, for the "keys" command (usbhid_report) */
static uint8_t hid_daddr[CFG_TUH_HID];     /* its device; 0: none */
static uint8_t rx_armed[CFG_TUH_HID];      /* the mount's receive request was taken */
static uint32_t rx_rearm[CFG_TUH_HID];     /* requests made again (usbhid_task) */
bool usbhid_log_reports;                   /* every new report of a non-boot interface printed */
static uint32_t rx_count[CFG_TUH_HID];
static uint8_t rx_last[CFG_TUH_HID][12];
static uint8_t rx_len[CFG_TUH_HID];


// Previous keyboard report for detecting key changes
static hid_keyboard_report_t prev_kbd_report = { 0, 0, {0} };

// Previous mouse report for detecting button changes
static hid_mouse_report_t prev_mouse_report = { 0 };

// Accumulated mouse movement
static volatile int16_t cumulative_dx = 0;
static volatile int16_t cumulative_dy = 0;
static volatile int8_t cumulative_wheel = 0;
static volatile uint8_t current_buttons = 0;
static volatile int mouse_has_motion = 0;

// Device connection state
static volatile int keyboard_connected = 0;
static volatile int mouse_connected = 0;

// Key action queue (for detecting press/release)
#define KEY_ACTION_QUEUE_SIZE 32
typedef struct {
    uint8_t keycode;
    int down;
} key_action_t;

static key_action_t key_action_queue[KEY_ACTION_QUEUE_SIZE];
static volatile int key_action_head = 0;
static volatile int key_action_tail = 0;

//--------------------------------------------------------------------
// Internal functions
//--------------------------------------------------------------------

static void queue_key_action(uint8_t keycode, int down) {
    int next_head = (key_action_head + 1) % KEY_ACTION_QUEUE_SIZE;
    if (next_head != key_action_tail) {
        key_action_queue[key_action_head].keycode = keycode;
        key_action_queue[key_action_head].down = down;
        key_action_head = next_head;
    }
}

static int find_keycode_in_report(hid_keyboard_report_t const *report, uint8_t keycode) {
    for (int i = 0; i < 6; i++) {
        if (report->keycode[i] == keycode) return 1;
    }
    return 0;
}

// Forward declarations
static void process_kbd_report(hid_keyboard_report_t const *report, hid_keyboard_report_t const *prev_report);
static void process_mouse_report(hid_mouse_report_t const *report);
static void process_generic_report(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len);

//--------------------------------------------------------------------
// Process keyboard report
//--------------------------------------------------------------------

static void process_kbd_report(hid_keyboard_report_t const *report, hid_keyboard_report_t const *prev_report) {
    // Handle modifier changes
    uint8_t released_mods = prev_report->modifier & ~(report->modifier);
    uint8_t pressed_mods = report->modifier & ~(prev_report->modifier);

    /* Each modifier bit is its own key, HID usage 0xE0 + bit (Left Ctrl, Shift,
     * Alt, GUI, then Right Ctrl, Shift, Alt, GUI), as PS/2 reports them: the
     * left and right ones merged, Right Ctrl and Right Alt (frank-amiga's
     * joystick fire buttons) and the right GUI never came. */
    for (int b = 0; b < 8; b++) {
        if (released_mods & (1u << b)) queue_key_action((uint8_t)(0xE0 + b), 0);
        if (pressed_mods & (1u << b)) queue_key_action((uint8_t)(0xE0 + b), 1);
    }

    // Check for released keys
    for (int i = 0; i < 6; i++) {
        uint8_t keycode = prev_report->keycode[i];
        if (keycode && !find_keycode_in_report(report, keycode)) {
            queue_key_action(keycode, 0); // Key released
        }
    }

    // Check for pressed keys
    for (int i = 0; i < 6; i++) {
        uint8_t keycode = report->keycode[i];
        if (keycode && !find_keycode_in_report(prev_report, keycode)) {
            queue_key_action(keycode, 1); // Key pressed
        }
    }
}

/* Each keyboard interface's previous report is its own: with one shared, two
 * keyboards (or a keyboard's two keyboard interfaces) took each other's
 * reports for releases, and keys stuck or repeated. prev_kbd_report stays
 * the last report of any of them (usbhid_get_keyboard_state). */
static hid_keyboard_report_t kbd_prev[CFG_TUH_HID];

/* A keyboard sends a report when its keys change, so a key held down while it
 * enumerated (DEL at power-on: frank_video_force_dvi) never came at all. Once
 * mounted it is asked for its state (GET_REPORT, input): kbd_state_daddr[i]
 * the keyboard still to ask, from usbhid_task (the control pipe can be busy
 * with the device's other interfaces at mount). */
static uint8_t kbd_state_daddr[CFG_TUH_HID];
static uint8_t kbd_state_buf[CFG_TUH_HID][1 + sizeof(hid_keyboard_report_t)];
static uint8_t kbd_report_id[CFG_TUH_HID];

static bool kbd_state_pending[CFG_TUH_HID];   /* that GET_REPORT is in flight */

/* TinyUSB's TU_ASSERT (tusb_config.h CFG_TUSB_DEBUG_BREAKPOINT): counted, never a
 * halt under a debugger; the count is printed by the status line. */
volatile uint32_t usbhid_tusb_asserts;
void usbhid_tusb_assert_hook(void) { usbhid_tusb_asserts++; }

/* A 32-bit millisecond clock from the 64-bit timer: time_us_32() / 1000 wraps at
 * 4294967, and the wrap-safe (now - then) comparisons below would break there
 * (pico-speccy: a long session's auto-repeat bug came back every 71.6 min). */
static inline uint32_t kbd_now_ms(void) { return (uint32_t)(time_us_64() / 1000u); }

/* ---- stuck-key recovery for boot keyboards (pico-speccy's, hw-tuned 2026-07..09) ----
 * A keyboard reports its state only when it changes: lose the report carrying a
 * release and the key stays down. GET_REPORT returns the current state, so while
 * we believe a key is held and the interrupt pipe has been silent for
 * KBD_RESYNC_SILENCE_MS, the keyboard is asked, and only the keys it no longer
 * reports are released; a resync never presses one. Trust is earned and lost:
 *  - a probe while idle must answer the all-idle boot report, or the resync is off
 *    for the device (a Rapoo answered junk that typed a phantom '7' for ever);
 *  - a release is acted on only once a reply has confirmed a key we believe held
 *    (a device answering idle from a cache released every hold after 400 ms),
 *    the verdict expiring after KBD_LIVE_TTL_MS without a new confirmation;
 *  - a release needs KBD_IDLE_STREAK_MIN such replies in a row; an unproven device
 *    only releases a hold silent for KBD_RESYNC_UNPROVEN_MS;
 *  - a released key back on the interrupt pipe within KBD_RELEASE_RECHECK_MS
 *    revokes the verdict; a reply overtaken by an interrupt report is dropped.
 * One keyboard interface is followed: the last one that reported. */
#define KBD_RESYNC_SILENCE_MS 400
#define KBD_PROBE_SILENCE_MS 1000
#define KBD_RESYNC_UNPROVEN_MS 5000
#define KBD_LIVE_TTL_MS 60000
#define KBD_IDLE_STREAK_MIN 2
#define KBD_RELEASE_RECHECK_MS 1000
static uint8_t kbd_rs_daddr, kbd_rs_inst = 0xFF;
static uint8_t kbd_rs_buf[8];
static bool kbd_rs_busy, kbd_rs_probing, kbd_rs_verified, kbd_rs_off, kbd_rs_live;
static uint8_t kbd_rs_fails, kbd_rs_streak;
static uint32_t kbd_rs_last_ms, kbd_rs_live_ms, kbd_rs_hold_ms;
static uint32_t kbd_rs_seq, kbd_rs_seq_asked;
static bool kbd_rs_rel_armed;
static uint32_t kbd_rs_rel_ms;
static uint8_t kbd_rs_rel_mod, kbd_rs_rel_keys[6];
static uint32_t kbd_rs_fixes, kbd_rs_stale, kbd_rs_unproven, kbd_rs_demoted;

static hid_keyboard_report_t *kbd_rs_prev(void) {
    return kbd_rs_inst < CFG_TUH_HID ? &kbd_prev[kbd_rs_inst] : &prev_kbd_report;
}
static bool kbd_has_key(hid_keyboard_report_t const *r) {
    if (r->modifier) return true;
    for (int i = 0; i < 6; i++)
        if (r->keycode[i]) return true;
    return false;
}
static bool kbd_rs_live_ok(void) {
    return kbd_rs_live && (uint32_t)(kbd_now_ms() - kbd_rs_live_ms) < KBD_LIVE_TTL_MS;
}
static void kbd_rs_reset(void) {
    kbd_rs_busy = kbd_rs_probing = kbd_rs_verified = kbd_rs_off = kbd_rs_live = false;
    kbd_rs_fails = kbd_rs_streak = 0;
    kbd_rs_rel_armed = false;
}

/* Every keyboard report goes through here: the previous report of its interface,
 * and the resync's bookkeeping when it is the followed one. */
static void kbd_report(uint8_t daddr, uint8_t instance, hid_keyboard_report_t const *report) {
    hid_keyboard_report_t *prev = instance < CFG_TUH_HID ? &kbd_prev[instance] : &prev_kbd_report;
    if (daddr && instance < CFG_TUH_HID) {
        if (kbd_rs_daddr != daddr || kbd_rs_inst != instance) kbd_rs_reset();   /* another device: unproven */
        kbd_rs_daddr = daddr;
        kbd_rs_inst = instance;
        if (kbd_rs_rel_armed) {   /* a key released on a reply coming back: the reply was wrong */
            if ((uint32_t)(kbd_now_ms() - kbd_rs_rel_ms) >= KBD_RELEASE_RECHECK_MS) {
                kbd_rs_rel_armed = false;
            } else {
                bool back = (report->modifier & kbd_rs_rel_mod) != 0;
                for (int i = 0; i < 6 && !back; i++)
                    for (int k = 0; k < 6; k++)
                        if (report->keycode[i] && report->keycode[i] == kbd_rs_rel_keys[k]) { back = true; break; }
                if (back) {
                    kbd_rs_rel_armed = false;
                    if (kbd_rs_live) {
                        kbd_rs_live = false;
                        kbd_rs_demoted++;
                        printf("USB keyboard: a released key came back, GET_REPORT no longer trusted (%lu)\n",
                               (unsigned long)kbd_rs_demoted);
                    }
                }
            }
        }
        kbd_rs_last_ms = kbd_now_ms();
        kbd_rs_seq++;
        kbd_rs_streak = 0;
    }
    const bool was_held = kbd_has_key(prev);
    process_kbd_report(report, prev);
    *prev = *report;
    prev_kbd_report = *report;
    if (daddr && instance == kbd_rs_inst && !was_held && kbd_has_key(prev)) kbd_rs_hold_ms = kbd_now_ms();
}

static void kbd_rs_tick(void) {
    if (kbd_rs_off || kbd_rs_busy || kbd_rs_inst >= CFG_TUH_HID) return;
    if (kbd_state_daddr[kbd_rs_inst] || kbd_state_pending[kbd_rs_inst]) return;   /* the mount's ask first */
    const bool held = kbd_has_key(kbd_rs_prev());
    const uint32_t silent = (uint32_t)(kbd_now_ms() - kbd_rs_last_ms);
    if (!kbd_rs_verified) {   /* the trust probe: only while nothing is held */
        if (held || silent < KBD_PROBE_SILENCE_MS) return;
    } else if (!held || silent < KBD_RESYNC_SILENCE_MS) {
        return;
    }
    memset(kbd_rs_buf, 0, sizeof(kbd_rs_buf));
    kbd_rs_seq_asked = kbd_rs_seq;
    if (tuh_hid_get_report(kbd_rs_daddr, kbd_rs_inst, 0, HID_REPORT_TYPE_INPUT, kbd_rs_buf, sizeof(kbd_rs_buf))) {
        kbd_rs_busy = true;
        kbd_rs_probing = !kbd_rs_verified;
    } else if (++kbd_rs_fails >= 5) {
        kbd_rs_off = true;
        printf("USB keyboard: GET_REPORT unavailable, stuck-key resync off\n");
        if (kbd_rs_verified) {   /* at least kick the interrupt endpoint */
            tuh_hid_receive_abort(kbd_rs_daddr, kbd_rs_inst);
            tuh_hid_receive_report(kbd_rs_daddr, kbd_rs_inst);
        }
    }
}

static void kbd_rs_reply(uint16_t len) {
    const bool probing = kbd_rs_probing;
    kbd_rs_busy = kbd_rs_probing = false;
    if (len < sizeof(hid_keyboard_report_t)) {   /* stalled or failed */
        if (++kbd_rs_fails >= 5) {
            kbd_rs_off = true;
            printf("USB keyboard: GET_REPORT refused, stuck-key resync off\n");
        }
        return;
    }
    kbd_rs_fails = 0;
    hid_keyboard_report_t *prev = kbd_rs_prev();
    hid_keyboard_report_t const *now = (hid_keyboard_report_t const *)kbd_rs_buf;
    if (probing) {
        if (kbd_has_key(prev)) return;   /* a key came meanwhile: inconclusive */
        if (!kbd_has_key(now)) {
            kbd_rs_verified = true;
            printf("USB keyboard: GET_REPORT probe clean, stuck-key resync on\n");
        } else {
            kbd_rs_off = true;
            printf("USB keyboard: GET_REPORT junk while idle (%02X %02X %02X %02X %02X %02X %02X %02X), resync off\n",
                   kbd_rs_buf[0], kbd_rs_buf[1], kbd_rs_buf[2], kbd_rs_buf[3], kbd_rs_buf[4], kbd_rs_buf[5],
                   kbd_rs_buf[6], kbd_rs_buf[7]);
        }
        return;
    }
    if (kbd_rs_seq != kbd_rs_seq_asked) {   /* overtaken by an interrupt report */
        kbd_rs_stale++;
        kbd_rs_last_ms = kbd_now_ms();
        return;
    }
    /* release only: what we believe held AND the device still reports */
    hid_keyboard_report_t merged;
    memset(&merged, 0, sizeof(merged));
    merged.modifier = prev->modifier & now->modifier;
    bool confirms = merged.modifier != 0;
    for (int i = 0, n = 0; i < 6; i++) {
        if (!prev->keycode[i]) continue;
        for (int k = 0; k < 6; k++)
            if (now->keycode[k] == prev->keycode[i]) {
                merged.keycode[n++] = prev->keycode[i];
                confirms = true;
                break;
            }
    }
    if (confirms) {
        if (!kbd_rs_live_ok()) printf("USB keyboard: GET_REPORT reports live state, releases trusted\n");
        kbd_rs_live = true;
        kbd_rs_live_ms = kbd_now_ms();
        kbd_rs_streak = 0;
    }
    if (memcmp(&merged, prev, sizeof(merged)) != 0) {
        if (kbd_rs_streak < 0xFF) kbd_rs_streak++;
        if (kbd_rs_streak < KBD_IDLE_STREAK_MIN ||
            (!kbd_rs_live_ok() && (uint32_t)(kbd_now_ms() - kbd_rs_hold_ms) < KBD_RESYNC_UNPROVEN_MS)) {
            kbd_rs_unproven++;
            kbd_rs_last_ms = kbd_now_ms();   /* ask again after the normal interval */
            return;
        }
        kbd_rs_rel_mod = (uint8_t)(prev->modifier & ~merged.modifier);
        memset(kbd_rs_rel_keys, 0, sizeof(kbd_rs_rel_keys));
        for (int i = 0, n = 0; i < 6; i++) {
            uint8_t kc = prev->keycode[i];
            if (!kc) continue;
            bool still = false;
            for (int k = 0; k < 6; k++)
                if (merged.keycode[k] == kc) still = true;
            if (!still) kbd_rs_rel_keys[n++] = kc;
        }
        kbd_rs_rel_ms = kbd_now_ms();
        kbd_rs_rel_armed = true;
        kbd_rs_streak = 0;
        kbd_rs_fixes++;
        printf("USB keyboard: keys resynced by GET_REPORT (%lu, stale %lu)\n", (unsigned long)kbd_rs_fixes,
               (unsigned long)kbd_rs_stale);
        process_kbd_report(&merged, prev);
        *prev = merged;
        prev_kbd_report = merged;
    }
    kbd_rs_last_ms = kbd_now_ms();
}

//--------------------------------------------------------------------
// Process mouse report
//--------------------------------------------------------------------

// Each mouse's report as its descriptor lays it out (hid_mouse.c): read by
// it once the mouse is in the report protocol; invalid: the boot report
static hid_mouse_layout_t mouse_layout[CFG_TUH_HID];
// a keyboard's report ID in the report protocol (0: none): its reports
// start with it, and the interface's other reports (media keys) are skipped
// (kbd_report_id, above)
static uint8_t mouse_daddr[CFG_TUH_HID];
static uint32_t usbhid_task_calls;
static uint32_t enum_stuck_since, host_resets; /* the enumeration watchdog (usbhid_task) */
static uint8_t hid_dev_addr(int i) { return mouse_daddr[i]; }

static int16_t clamp16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }

static void mouse_motion(int dx, int dy, int wheel, uint8_t buttons) {
    // Note: Y axis inverted for Duke3D (positive Y = forward in game)
    cumulative_dx = clamp16(cumulative_dx + dx);
    cumulative_dy = clamp16(cumulative_dy - dy);  // Invert Y for correct forward/back
    int32_t w = cumulative_wheel + wheel;
    cumulative_wheel = (int8_t)(w > 127 ? 127 : w < -128 ? -128 : w);
    current_buttons = buttons & 0x07;
    if (dx != 0 || dy != 0) {
        mouse_has_motion = 1;
    }
}

static void process_mouse_report(hid_mouse_report_t const *report) {
    // Standard boot protocol mouse report
    mouse_motion(report->x, report->y, report->wheel, report->buttons);
    prev_mouse_report = *report;
}

// A mouse's report, decoded as the protocol it is in and its length say
// (hid_mouse.c). The report protocol is never asked for: the decoding needs
// it not (each kind of report is told by its length and report ID), and a
// 2.4 GHz receiver (3151:3020) sent nothing more once asked for it.
static uint16_t mouse_reports[CFG_TUH_HID];
static uint32_t mouse_total[CFG_TUH_HID], mouse_decoded[CFG_TUH_HID];
static int mouse_last[CFG_TUH_HID][4];

static void process_mouse(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len) {
    if (instance >= CFG_TUH_HID || !mouse_layout[instance].valid) {
        if (len >= 3)
            process_mouse_report((hid_mouse_report_t const *)report);
        return;
    }
    bool rp = tuh_hid_get_protocol(dev_addr, instance) == HID_PROTOCOL_REPORT;
    uint16_t nrep = ++mouse_reports[instance];
    if (nrep <= 5)
        printf("USB mouse report %u: %u bytes, %s protocol: %02X %02X %02X %02X %02X %02X\n", nrep, len,
               rp ? "report" : "boot", report[0], len > 1 ? report[1] : 0, len > 2 ? report[2] : 0,
               len > 3 ? report[3] : 0, len > 4 ? report[4] : 0, len > 5 ? report[5] : 0);
    int dx, dy, wheel;
    uint8_t buttons;
    mouse_total[instance]++;
    if (hid_mouse_decode_report(&mouse_layout[instance], rp, report, len, &dx, &dy, &wheel, &buttons)) {
        mouse_decoded[instance]++;
        mouse_last[instance][0] = dx;
        mouse_last[instance][1] = dy;
        mouse_last[instance][2] = wheel;
        mouse_last[instance][3] = buttons;
        mouse_motion(dx, dy, wheel, buttons);
    }
}

/* the mice's reports so far, for a console command */
void usbhid_mouse_report(void) {
    for (int i = 0; i < CFG_TUH_HID; i++)
        if (mouse_layout[i].valid)
            printf("USB mouse %d: %lu reports, %lu decoded, last dx %d dy %d wheel %d buttons %d\n", i,
                   (unsigned long)mouse_total[i], (unsigned long)mouse_decoded[i], mouse_last[i][0], mouse_last[i][1],
                   mouse_last[i][2], mouse_last[i][3]);
    printf("USB mouse pending: dx %d dy %d buttons %d motion %d; host %s\n", cumulative_dx, cumulative_dy,
           current_buttons, mouse_has_motion, frank_usb_dead() ? "OFF (the guard)" : "on");
    printf("USB host: restarted %lu times (hung enumerations)\n", (unsigned long)host_resets);
    printf("USB HID: TU_ASSERTs %lu; keyboard resync %s%s, fixed %lu, "
           "unproven %lu, stale %lu, demoted %lu\n", (unsigned long)usbhid_tusb_asserts, kbd_rs_off ? "off" : kbd_rs_verified ? "on" : "unverified",
           kbd_rs_live_ok() ? " (live)" : "", (unsigned long)kbd_rs_fixes, (unsigned long)kbd_rs_unproven,
           (unsigned long)kbd_rs_stale, (unsigned long)kbd_rs_demoted);
    printf("USB host: task ran %lu times, USBCTRL_IRQ %s, INTS 0x%08lx INTE 0x%08lx SIE_STATUS 0x%08lx\n",
           (unsigned long)usbhid_task_calls, irq_is_enabled(USBCTRL_IRQ) ? "enabled" : "DISABLED",
           (unsigned long)usb_hw->ints, (unsigned long)usb_hw->inte, (unsigned long)usb_hw->sie_status);
    for (uint8_t a = 1; a <= 4; a++)
        if (tuh_mounted(a))
            printf("USB device %u: mounted\n", a);
    for (int i = 0; i < CFG_TUH_HID; i++)
        if (mouse_layout[i].valid)
            printf("USB mouse %d: endpoint %s\n", i, tuh_hid_receive_ready(hid_dev_addr(i), (uint8_t)i) ? "idle (not armed!)" : "armed");
}

void tuh_hid_set_protocol_complete_cb(uint8_t dev_addr, uint8_t idx, uint8_t protocol) {
    (void)dev_addr;
    printf("USB HID %u: protocol %s\n", idx, protocol == HID_PROTOCOL_REPORT ? "report" : "boot");
}


//--------------------------------------------------------------------
// Gamepads (layouts from pico-speccy's hid_app.cpp)
//--------------------------------------------------------------------

static inline int is_dualshock4(uint16_t vid, uint16_t pid) { return vid == 0x054C && (pid == 0x05C4 || pid == 0x09CC); }
static inline int is_dualsense(uint16_t vid, uint16_t pid) { return vid == 0x054C && pid == 0x0CE6; }
static inline int is_f710_dinput(uint16_t vid, uint16_t pid) { return vid == 0x046D && pid == 0xC219; }
static inline int is_gp_2563_0575(uint16_t vid, uint16_t pid) { return vid == 0x2563 && pid == 0x0575; }
static inline int is_gp_feed_2320(uint16_t vid, uint16_t pid) { return vid == 0xFEED && pid == 0x2320; }
// HORIPAD for Switch (and its SNES-style clones): the 2563:0575 order, no report id
static inline int is_gp_0f0d_00c1(uint16_t vid, uint16_t pid) { return vid == 0x0F0D && pid == 0x00C1; }
// DragonRise "Game Stick Lite": announces boot keyboard/mouse, sends joystick reports
static inline int is_gp_0810_0001(uint16_t vid, uint16_t pid) { return vid == 0x0810 && pid == 0x0001; }

// Left stick (8-bit, 0x80 centre) and hat (0 = up, clockwise, 8+ = neutral)
static uint32_t gp_dirs(uint8_t lx, uint8_t ly, int hat) {
    uint32_t b = 0;
    if (lx < 0x40) b |= GP_LEFT;
    if (lx > 0xC0) b |= GP_RIGHT;
    if (ly < 0x40) b |= GP_UP;
    if (ly > 0xC0) b |= GP_DOWN;
    if (hat >= 0 && hat < 8) {
        if (hat == 7 || hat == 0 || hat == 1) b |= GP_UP;
        if (hat >= 1 && hat <= 3) b |= GP_RIGHT;
        if (hat >= 3 && hat <= 5) b |= GP_DOWN;
        if (hat >= 5 && hat <= 7) b |= GP_LEFT;
    }
    return b;
}

#define BIT(v, m, gp) (((v) & (m)) ? (gp) : 0u)

// 8-bit axis, 0x80 centre -> -127..127
static int8_t axis8(uint8_t v) {
    const int a = (int)v - 128;
    return (int8_t)(a < -127 ? -127 : a);
}

static void set_axes(uint8_t instance, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry) {
    if (instance >= CFG_TUH_HID) return;
    gp_hid_axes[instance][0] = axis8(lx);
    gp_hid_axes[instance][1] = axis8(ly);
    gp_hid_axes[instance][2] = axis8(rx);
    gp_hid_axes[instance][3] = axis8(ry);
}

// of two axis bytes, the one further from centre
static uint8_t pick_axis(uint8_t a, uint8_t b) {
    const int da = a > 0x80 ? a - 0x80 : 0x7F - a, db = b > 0x80 ? b - 0x80 : 0x7F - b;
    return db > da ? b : a;
}

// DualShock 4, report id 1 stripped: LX LY RX RY, hat|face, buttons, PS
static uint32_t decode_ds4(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return gp_dirs(r[0], r[1], r[4] & 15) | BIT(r[4], 0x10, GP_WEST) | BIT(r[4], 0x20, GP_SOUTH) |
           BIT(r[4], 0x40, GP_EAST) | BIT(r[4], 0x80, GP_NORTH) | BIT(r[5], 0x01, GP_L1) |
           BIT(r[5], 0x02, GP_R1) | BIT(r[5], 0x04, GP_L2) | BIT(r[5], 0x08, GP_R2) |
           BIT(r[5], 0x10, GP_SELECT) | BIT(r[5], 0x20, GP_START) | BIT(r[5], 0x40, GP_L3) |
           BIT(r[5], 0x80, GP_R3) | BIT(r[6], 0x01, GP_HOME);
}

// DualSense, report id 1 stripped: face and hat in byte 7, buttons in 8, PS in 9
static uint32_t decode_ds5(uint8_t const *r, uint16_t len) {
    if (len < 10) return 0;
    return gp_dirs(r[0], r[1], r[7] & 15) | BIT(r[7], 0x10, GP_WEST) | BIT(r[7], 0x20, GP_SOUTH) |
           BIT(r[7], 0x40, GP_EAST) | BIT(r[7], 0x80, GP_NORTH) | BIT(r[8], 0x01, GP_L1) |
           BIT(r[8], 0x02, GP_R1) | BIT(r[8], 0x04, GP_L2) | BIT(r[8], 0x08, GP_R2) |
           BIT(r[8], 0x10, GP_SELECT) | BIT(r[8], 0x20, GP_START) | BIT(r[8], 0x40, GP_L3) |
           BIT(r[8], 0x80, GP_R3) | BIT(r[9], 0x01, GP_HOME);
}

// Logitech F710 in D mode (and the DragonRise layout of generic pads):
// LX LY RX RY, hat | X A B Y, LB RB LT RT BACK START L3 R3
static uint32_t decode_dinput(uint8_t const *r, uint16_t len, int hat) {
    if (len < 7) return 0;
    return gp_dirs(r[0], r[1], hat) | BIT(r[4], 0x10, GP_WEST) | BIT(r[4], 0x20, GP_SOUTH) |
           BIT(r[4], 0x40, GP_EAST) | BIT(r[4], 0x80, GP_NORTH) | BIT(r[5], 0x01, GP_L1) |
           BIT(r[5], 0x02, GP_R1) | BIT(r[5], 0x04, GP_L2) | BIT(r[5], 0x08, GP_R2) |
           BIT(r[5], 0x10, GP_SELECT) | BIT(r[5], 0x20, GP_START) | BIT(r[5], 0x40, GP_L3) |
           BIT(r[5], 0x80, GP_R3);
}

// Generic HID gamepad (pico-speccy's process_hid_gamepad: DragonRise family,
// buttons one byte later than the F710's, no hat)
static uint32_t decode_generic(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return gp_dirs(r[0], r[1], -1) | BIT(r[5], 0x10, GP_WEST) | BIT(r[5], 0x20, GP_SOUTH) |
           BIT(r[5], 0x40, GP_EAST) | BIT(r[5], 0x80, GP_NORTH) | BIT(r[6], 0x01, GP_L1) |
           BIT(r[6], 0x02, GP_R1) | BIT(r[6], 0x04, GP_L2) | BIT(r[6], 0x08, GP_R2) |
           BIT(r[6], 0x10, GP_SELECT) | BIT(r[6], 0x20, GP_START);
}

// 2563:0575 clones, no report id: Y B A X L R, SELECT START, hat, LX LY
static uint32_t decode_2563_0575(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return gp_dirs(r[3], r[4], r[2] & 15) | BIT(r[0], 0x01, GP_WEST) | BIT(r[0], 0x02, GP_SOUTH) |
           BIT(r[0], 0x04, GP_EAST) | BIT(r[0], 0x08, GP_NORTH) | BIT(r[0], 0x10, GP_L1) |
           BIT(r[0], 0x20, GP_R1) | BIT(r[1], 0x01, GP_SELECT) | BIT(r[1], 0x02, GP_START);
}

// 0F0D:00C1: the same, plus ZL ZR in byte 0 and L3 R3 HOME in byte 1
static uint32_t decode_0f0d_00c1(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return decode_2563_0575(r, len) | BIT(r[0], 0x40, GP_L2) | BIT(r[0], 0x80, GP_R2) |
           BIT(r[1], 0x04, GP_L3) | BIT(r[1], 0x08, GP_R3) | BIT(r[1], 0x10, GP_HOME);
}

// FEED:2320, report id 7 stripped: LX LY RX RY, hat, A B Y X L R, SELECT START
static uint32_t decode_feed_2320(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return gp_dirs(r[0], r[1], r[4] & 15) | BIT(r[5], 0x01, GP_SOUTH) | BIT(r[5], 0x02, GP_EAST) |
           BIT(r[5], 0x04, GP_NORTH) | BIT(r[5], 0x08, GP_WEST) | BIT(r[5], 0x10, GP_L1) |
           BIT(r[5], 0x20, GP_R1) | BIT(r[6], 0x04, GP_SELECT) | BIT(r[6], 0x08, GP_START);
}

// 0810:0001, report id stripped: -, -, LX, LY, Y B A X, LB RB LT RT SELECT START
static uint32_t decode_0810_0001(uint8_t const *r, uint16_t len) {
    if (len < 7) return 0;
    return gp_dirs(r[2], r[3], -1) | BIT(r[4], 0x10, GP_NORTH) | BIT(r[4], 0x20, GP_EAST) |
           BIT(r[4], 0x40, GP_SOUTH) | BIT(r[4], 0x80, GP_WEST) | BIT(r[5], 0x01, GP_L1) |
           BIT(r[5], 0x02, GP_R1) | BIT(r[5], 0x04, GP_L2) | BIT(r[5], 0x08, GP_R2) |
           BIT(r[5], 0x10, GP_SELECT) | BIT(r[5], 0x20, GP_START);
}

// Vendor layouts the descriptor parser cannot be trusted with. Returns 1 if
// the report was one of them.
static int process_vendor_gamepad(uint8_t instance, uint8_t const *report, uint16_t len) {
    const uint16_t vid = hid_info[instance].vid, pid = hid_info[instance].pid;
    uint8_t const *r = report + 1;   // the report without its id
    if (is_dualshock4(vid, pid)) {
        if (len >= 10 && report[0] == 0x01) {
            gp_hid[instance] = decode_ds4(r, len - 1);
            set_axes(instance, r[0], r[1], r[2], r[3]);
        }
    } else if (is_dualsense(vid, pid)) {
        if (len >= 11 && report[0] == 0x01) {
            gp_hid[instance] = decode_ds5(r, len - 1);
            set_axes(instance, r[0], r[1], r[2], r[3]);
        }
    } else if (is_f710_dinput(vid, pid)) {
        if (len >= 8 && report[0] == 0x01) {
            gp_hid[instance] = decode_dinput(r, len - 1, report[5] & 15);
            set_axes(instance, r[0], r[1], r[2], r[3]);
        }
    } else if (is_gp_2563_0575(vid, pid)) {
        gp_hid[instance] = decode_2563_0575(report, len);
        if (len >= 7) set_axes(instance, report[3], report[4], report[5], report[6]);
    } else if (is_gp_0f0d_00c1(vid, pid)) {
        gp_hid[instance] = decode_0f0d_00c1(report, len);
        if (len >= 7) set_axes(instance, report[3], report[4], report[5], report[6]);
    } else if (is_gp_feed_2320(vid, pid)) {
        if (len >= 8 && report[0] == 0x07) {
            gp_hid[instance] = decode_feed_2320(r, len - 1);
            set_axes(instance, r[0], r[1], r[2], r[3]);
        }
    } else if (is_gp_0810_0001(vid, pid)) {
        if (len >= 8 && (report[0] == 0x01 || report[0] == 0x02)) {
            gp_hid[instance] = decode_0810_0001(r, len - 1);
            set_axes(instance, r[2], r[3], 0x80, 0x80);
        }
    } else {
        return 0;
    }
    gp_is_pad[instance] = 1;
    return 1;
}

// A generic pad through its parsed descriptor (pico-speccy, 2026-11-04).
// False: no layout or not its report (the caller keeps the fixed-layout
// decoder). The DragonRise / SNES-style families keep that decoder: their
// button choice is proven on hardware, the descriptor numbering would move
// it. Buttons by the HID Button page: 1 south, 2 east, 3 west, 4 north,
// 5/6 L1/R1, 7/8 L2/R2, 9 select, 10 start, 11/12 L3/R3, 13 home.
static int pad_layout_feed(uint8_t instance, uint8_t const *report, uint16_t len) {
    if (instance >= CFG_TUH_HID || !pad_layout[instance].use) return 0;
    const uint16_t vid = hid_info[instance].vid;
    if (vid == 0x081F || vid == 0x0079) return 0;
    hid_pad_report_t r;
    if (!hid_pad_decode(&pad_layout[instance], report, len, &r)) return 0;
    // Android-order pads (SDL gamecontrollerdb, every 20BC:5500 entry: Betop
    // BFM, ShanWan, GameSir G3w): A b0, B b1, X b3, Y b4, LB b6, RB b7, LT b8,
    // RT b9, Back b10, Start b11 (b2/b5 unused)
    if (vid == 0x20BC && hid_info[instance].pid == 0x5500) {
        static const uint8_t src[10] = {0, 1, 3, 4, 6, 7, 8, 9, 10, 11};
        uint32_t m = 0;
        for (uint8_t i = 0; i < 10; i++) m |= ((r.buttons >> src[i]) & 1u) << i;
        r.buttons = m;
    }
    static const uint32_t gp_of[13] = {GP_SOUTH, GP_EAST,   GP_WEST,  GP_NORTH, GP_L1, GP_R1, GP_L2,
                                       GP_R2,    GP_SELECT, GP_START, GP_L3,    GP_R3, GP_HOME};
    uint32_t b = (r.up ? GP_UP : 0) | (r.down ? GP_DOWN : 0) | (r.left ? GP_LEFT : 0) | (r.right ? GP_RIGHT : 0);
    for (int i = 0; i < 13; i++)
        if (r.buttons & (1u << i)) b |= gp_of[i];
    gp_hid[instance] = b;
    gp_is_pad[instance] = 1;
    gp_hid_axes[instance][0] = r.x;
    gp_hid_axes[instance][1] = r.y;
    gp_hid_axes[instance][2] = gp_hid_axes[instance][3] = 0;
    return 1;
}

//--------------------------------------------------------------------
// XInput (Xbox 360 / One / original; driver from pico-speccy)
//--------------------------------------------------------------------

usbh_class_driver_t const *usbh_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = 1;
    return &usbh_xinput_driver;
}

void tuh_xinput_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len) {
    (void)len;
    xinputh_interface_t const *itf = (xinputh_interface_t const *)report;
    const xinput_gamepad_t *p = &itf->pad;
    const uint16_t w = p->wButtons;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev_addr, &vid, &pid);
    // the F710 in X mode (046D:C21F) reports garbage in the trigger bytes
    const int triggers = !(vid == 0x046D && pid == 0xC21F);
    uint32_t b = BIT(w, XINPUT_GAMEPAD_DPAD_UP, GP_UP) | BIT(w, XINPUT_GAMEPAD_DPAD_DOWN, GP_DOWN) |
                 BIT(w, XINPUT_GAMEPAD_DPAD_LEFT, GP_LEFT) | BIT(w, XINPUT_GAMEPAD_DPAD_RIGHT, GP_RIGHT) |
                 BIT(w, XINPUT_GAMEPAD_A, GP_SOUTH) | BIT(w, XINPUT_GAMEPAD_B, GP_EAST) |
                 BIT(w, XINPUT_GAMEPAD_X, GP_WEST) | BIT(w, XINPUT_GAMEPAD_Y, GP_NORTH) |
                 BIT(w, XINPUT_GAMEPAD_LEFT_SHOULDER, GP_L1) | BIT(w, XINPUT_GAMEPAD_RIGHT_SHOULDER, GP_R1) |
                 BIT(w, XINPUT_GAMEPAD_START, GP_START) | BIT(w, XINPUT_GAMEPAD_BACK, GP_SELECT) |
                 BIT(w, XINPUT_GAMEPAD_LEFT_THUMB, GP_L3) | BIT(w, XINPUT_GAMEPAD_RIGHT_THUMB, GP_R3) |
                 BIT(w, XINPUT_GAMEPAD_GUIDE, GP_HOME);
    if (triggers && p->bLeftTrigger > 0x40) b |= GP_L2;
    if (triggers && p->bRightTrigger > 0x40) b |= GP_R2;
    // left stick, ~25% deflection
    if (p->sThumbLY > 8000) b |= GP_UP;
    if (p->sThumbLY < -8000) b |= GP_DOWN;
    if (p->sThumbLX < -8000) b |= GP_LEFT;
    if (p->sThumbLX > 8000) b |= GP_RIGHT;
    (void)instance;
    if (dev_addr <= CFG_TUH_DEVICE_MAX) {
        gp_xinput[dev_addr] = itf->connected ? b : 0;
        // XInput's sticks are 16-bit with up positive
        const int16_t v[4] = {p->sThumbLX, (int16_t)(-p->sThumbLY - 1), p->sThumbRX, (int16_t)(-p->sThumbRY - 1)};
        for (int i = 0; i < 4; i++) {
            const int a = itf->connected ? v[i] / 256 : 0;
            gp_xinput_axes[dev_addr][i] = (int8_t)(a < -127 ? -127 : a > 127 ? 127 : a);
        }
    }
    tuh_xinput_receive_report(dev_addr, instance);
}

void tuh_xinput_mount_cb(uint8_t dev_addr, uint8_t instance, const xinputh_interface_t *itf) {
    printf("USB XInput gamepad connected (type %d)\n", (int)itf->type);
    if (dev_addr <= CFG_TUH_DEVICE_MAX) gp_xinput_on[dev_addr] = 1;
    // a wireless 360 receiver: wait for its pad to connect
    if (itf->type == XBOX360_WIRELESS && !itf->connected) {
        tuh_xinput_receive_report(dev_addr, instance);
        return;
    }
    tuh_xinput_set_led(dev_addr, instance, 0, true);
    tuh_xinput_set_led(dev_addr, instance, 1, true);
    tuh_xinput_set_rumble(dev_addr, instance, 0, 0, true);
    tuh_xinput_receive_report(dev_addr, instance);
}

void tuh_xinput_umount_cb(uint8_t dev_addr, uint8_t instance) {
    (void)instance;
    printf("USB XInput gamepad disconnected\n");
    if (dev_addr <= CFG_TUH_DEVICE_MAX) {
        gp_xinput[dev_addr] = gp_xinput_on[dev_addr] = 0;
        memset((void *)gp_xinput_axes[dev_addr], 0, 4);
    }
}

//--------------------------------------------------------------------
// Process generic HID report
//--------------------------------------------------------------------

static void process_generic_report(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len) {
    (void)dev_addr;
    if (process_vendor_gamepad(instance, report, len)) return;

    uint8_t const rpt_count = hid_info[instance].report_count;
    tuh_hid_report_info_t *rpt_info_arr = hid_info[instance].report_info;
    tuh_hid_report_info_t *rpt_info = NULL;

    if (rpt_count == 1 && rpt_info_arr[0].report_id == 0) {
        // Simple report without report ID
        rpt_info = &rpt_info_arr[0];
    } else {
        // Composite report, first byte is report ID
        uint8_t const rpt_id = report[0];
        for (uint8_t i = 0; i < rpt_count; i++) {
            if (rpt_id == rpt_info_arr[i].report_id) {
                rpt_info = &rpt_info_arr[i];
                break;
            }
        }
        report++;
        len--;
    }

    if (!rpt_info) {
        return;
    }

    if (rpt_info->usage_page == HID_USAGE_PAGE_DESKTOP) {
        switch (rpt_info->usage) {
            case HID_USAGE_DESKTOP_KEYBOARD:
                kbd_report(dev_addr, instance, (hid_keyboard_report_t const *)report);
                break;
            case HID_USAGE_DESKTOP_MOUSE:
                // the layout wants the report id back (the composite branch above stripped it)
                if (instance < CFG_TUH_HID && mouse_layout[instance].valid)
                    process_mouse(dev_addr, instance, rpt_info->report_id ? report - 1 : report,
                                  rpt_info->report_id ? (uint16_t)(len + 1) : len);
                else
                    process_mouse_report((hid_mouse_report_t const *)report);
                break;
            case HID_USAGE_DESKTOP_GAMEPAD:
            case HID_USAGE_DESKTOP_JOYSTICK:
                // the composite branch above stripped the report id; the layout wants it back
                if (rpt_info->report_id ? pad_layout_feed(instance, report - 1, (uint16_t)(len + 1))
                                        : pad_layout_feed(instance, report, len))
                    break;
                gp_hid[instance] = decode_generic(report, len);
                gp_is_pad[instance] = 1;
                // the stick is in [0] [1] on some (pico-speccy) and in [3] [4]
                // on others (murmgenesis): whichever pair is off centre
                if (len >= 7) set_axes(instance, pick_axis(report[0], report[3]), pick_axis(report[1], report[4]), 0x80, 0x80);
                break;
            default:
                break;
        }
    }
}

//--------------------------------------------------------------------
// TinyUSB Callbacks
//--------------------------------------------------------------------

// Invoked when HID device is mounted
void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *desc_report, uint16_t desc_len) {
    uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);

    if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD) {
        keyboard_connected = 1;
        printf("USB keyboard connected\n");
        if (instance < CFG_TUH_HID) {
            tuh_hid_report_info_t ri[MAX_REPORT];
            uint8_t n = desc_report ? tuh_hid_parse_report_descriptor(ri, MAX_REPORT, desc_report, desc_len) : 0;
            kbd_report_id[instance] = 0;
            for (uint8_t i = 0; i < n; i++)
                if (ri[i].usage_page == HID_USAGE_PAGE_DESKTOP && ri[i].usage == HID_USAGE_DESKTOP_KEYBOARD)
                    kbd_report_id[instance] = ri[i].report_id;
            if (kbd_report_id[instance])
                printf("USB keyboard: report %u\n", kbd_report_id[instance]);
            kbd_state_daddr[instance] = dev_addr;   /* its keys held now: usbhid_task asks */
        }
    } else if (itf_protocol == HID_ITF_PROTOCOL_MOUSE) {
        mouse_connected = 1;
        printf("USB mouse connected\n");
    }

    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev_addr, &vid, &pid);
    hid_info[instance].vid = vid;
    hid_info[instance].pid = pid;
    gp_hid[instance] = 0;
    gp_is_pad[instance] = is_dualshock4(vid, pid) || is_dualsense(vid, pid) || is_f710_dinput(vid, pid) ||
                          is_gp_2563_0575(vid, pid) || is_gp_feed_2320(vid, pid) || is_gp_0810_0001(vid, pid) ||
                          is_gp_0f0d_00c1(vid, pid);

    // Generic pads: the layout from the descriptor
    if (instance < CFG_TUH_HID) {
        if (itf_protocol == HID_ITF_PROTOCOL_NONE)
            hid_pad_parse(&pad_layout[instance], desc_report, desc_len, 64);
        else
            memset(&pad_layout[instance], 0, sizeof(pad_layout[instance]));
    }

    // Parse generic report descriptor
    if (itf_protocol == HID_ITF_PROTOCOL_NONE) {
        hid_info[instance].report_count = tuh_hid_parse_report_descriptor(
            hid_info[instance].report_info, MAX_REPORT, desc_report, desc_len);
        // long composite descriptors (DS4/DS5) trip the stock parser: retry
        // with the RIP parser
        if (hid_info[instance].report_count == 0 && desc_report && desc_len) {
            tuh_hid_report_info_plus_t rip[MAX_REPORT];
            uint8_t n = tuh_hid_parse_report_descriptor_plus(rip, MAX_REPORT, desc_report, desc_len);
            if (n > MAX_REPORT) n = MAX_REPORT;
            for (uint8_t i = 0; i < n; i++) {
                hid_info[instance].report_info[i].report_id = rip[i].report_id;
                hid_info[instance].report_info[i].usage = (uint8_t)rip[i].usage;
                hid_info[instance].report_info[i].usage_page = rip[i].usage_page;
            }
            hid_info[instance].report_count = n;
        }
        printf("USB HID device %04X:%04X (%u reports)\n", vid, pid, hid_info[instance].report_count);
    }

    // Mice: the report's layout from the descriptor, and the report protocol
    // to read it by (many mice never send the boot report they are asked
    // for: a report ID first, 12- or 16-bit X and Y). An interface of no
    // boot protocol is a mouse when one of its reports is.
    if (instance < CFG_TUH_HID) {
        bool mouse = itf_protocol == HID_ITF_PROTOCOL_MOUSE;
        if (itf_protocol == HID_ITF_PROTOCOL_NONE && !gp_is_pad[instance])
            for (uint8_t i = 0; i < hid_info[instance].report_count; i++)
                if (hid_info[instance].report_info[i].usage_page == HID_USAGE_PAGE_DESKTOP &&
                    hid_info[instance].report_info[i].usage == HID_USAGE_DESKTOP_MOUSE)
                    mouse = true;
        memset(&mouse_layout[instance], 0, sizeof(mouse_layout[instance]));
        if (mouse && hid_mouse_parse(&mouse_layout[instance], desc_report, desc_len)) {
            hid_mouse_layout_t const *m = &mouse_layout[instance];
            printf("USB mouse %04X:%04X: report %u, X %u+%u, Y %u+%u, wheel %u+%u, %u buttons at %u\n", vid, pid,
                   m->report_id, m->x.bit, m->x.size, m->y.bit, m->y.size, m->wheel.bit, m->wheel.size, m->buttons,
                   m->buttons_bit);
            mouse_connected = 1;
            mouse_reports[instance] = 0;
            mouse_daddr[instance] = dev_addr;
        }
    }

    // the 0810:0001 dongle goes silent in boot protocol
    if (is_gp_0810_0001(vid, pid) && itf_protocol != HID_ITF_PROTOCOL_NONE)
        tuh_hid_set_protocol(dev_addr, instance, HID_PROTOCOL_REPORT);

    // Request to receive reports (usbhid_task asks again if it was not taken)
    bool armed = tuh_hid_receive_report(dev_addr, instance);
    if (instance < CFG_TUH_HID) {
        hid_daddr[instance] = dev_addr;
        rx_armed[instance] = armed;
        rx_rearm[instance] = 0;
        rx_count[instance] = 0;
    }
}

// Invoked when HID device is unmounted
void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance) {
    uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);
    if (instance < CFG_TUH_HID) {
        hid_daddr[instance] = 0;
        gp_hid[instance] = gp_is_pad[instance] = 0;
        memset((void *)gp_hid_axes[instance], 0, 4);
        memset(&pad_layout[instance], 0, sizeof(pad_layout[instance])); // the slot is reused
    }

    static const hid_keyboard_report_t none;
    if (instance < CFG_TUH_HID && memcmp(&kbd_prev[instance], &none, sizeof(none)))
        kbd_report(0, instance, &none);   /* a keyboard unplugged with keys down: released */
    if (instance < CFG_TUH_HID) kbd_state_pending[instance] = false;
    if (instance == kbd_rs_inst && dev_addr == kbd_rs_daddr) {   /* nothing to ask until a keyboard reports */
        kbd_rs_inst = 0xFF;
        kbd_rs_reset();
    }
    if (itf_protocol == HID_ITF_PROTOCOL_KEYBOARD) {
        keyboard_connected = 0;
        printf("USB keyboard disconnected\n");
    } else if (itf_protocol == HID_ITF_PROTOCOL_MOUSE) {
        mouse_connected = 0;
        printf("USB mouse disconnected\n");
    }
}

// Invoked when report is received
void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len) {
    uint8_t const itf_protocol = tuh_hid_interface_protocol(dev_addr, instance);
    if (instance < CFG_TUH_HID && report) {
        if (usbhid_log_reports && itf_protocol == HID_ITF_PROTOCOL_NONE &&
            (len != rx_len[instance] || memcmp(rx_last[instance], report, rx_len[instance]))) {
            printf("hid %u %04X:%04X:", instance, hid_info[instance].vid, hid_info[instance].pid);
            for (int b = 0; b < len && b < 16; b++) printf(" %02X", report[b]);
            printf("\n");
        }
        rx_count[instance]++;
        rx_len[instance] = (uint8_t)(len < sizeof rx_last[0] ? len : sizeof rx_last[0]);
        memcpy(rx_last[instance], report, rx_len[instance]);
    }

    // zero-length reports are legal idle traffic on some receivers
    if (!report || !len) {
        tuh_hid_receive_report(dev_addr, instance);
        return;
    }
    // 0810:0001 claims boot keyboard/mouse but sends joystick reports
    if (is_gp_0810_0001(hid_info[instance].vid, hid_info[instance].pid)) {
        process_vendor_gamepad(instance, report, len);
        tuh_hid_receive_report(dev_addr, instance);
        return;
    }

    switch (itf_protocol) {
        case HID_ITF_PROTOCOL_KEYBOARD: {
            uint8_t id = instance < CFG_TUH_HID ? kbd_report_id[instance] : 0;
            if (id && tuh_hid_get_protocol(dev_addr, instance) == HID_PROTOCOL_REPORT) {
                if (report[0] != id)
                    break; /* the interface's other reports (media keys) */
                report++;
                len--;
            }
            if (len < sizeof(hid_keyboard_report_t))
                break;
            kbd_report(dev_addr, instance, (hid_keyboard_report_t const *)report);
            break;
        }

        case HID_ITF_PROTOCOL_MOUSE:
            process_mouse(dev_addr, instance, report, len);
            break;

        default:
            process_generic_report(dev_addr, instance, report, len);
            break;
    }

    // Continue receiving reports
    if (!tuh_hid_receive_report(dev_addr, instance)) {
        // Failed to request next report
    }
}

//--------------------------------------------------------------------
// Public API (defined in usbhid.h)
//--------------------------------------------------------------------

/* TinyUSB's host stack on one port, full speed */
static bool host_init(uint8_t rhport) {
    const tusb_rhport_init_t init = {.role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_FULL};
    return tusb_init(rhport, &init);
}

void usbhid_init(void) {
#if CFG_TUH_RPI_PIO_USB
    /* frank-dos: Pico-PIO-USB's dividers come from clk_sys, once: the clock
     * must be final and a multiple of 12 MHz (504 is, 378 is not). It claims
     * its DMA channel itself and panics if taken: hand it a free one unclaimed. */
    if (clock_get_hz(clk_sys) % 12000000u)
        printf("WARNING: PIO-USB needs clk_sys a multiple of 12 MHz, have %lu Hz\n",
               (unsigned long)clock_get_hz(clk_sys));
#ifdef FRANK_USB_PIO_USB_5V_EN
    /* the host port's 5 V is switched (Fruit Jam: GPIO11): on, or no device
     * on it is powered to answer */
    gpio_init(FRANK_USB_PIO_USB_5V_EN);
    gpio_set_dir(FRANK_USB_PIO_USB_5V_EN, GPIO_OUT);
    gpio_put(FRANK_USB_PIO_USB_5V_EN, 1);
    sleep_ms(10);
#endif
    pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
    pio_cfg.pin_dp = PIO_USB_DP_PIN;
    pio_cfg.pio_tx_num = PIO_USB_PIO;
    pio_cfg.pio_rx_num = PIO_USB_PIO;
    int ch = dma_claim_unused_channel(true);
    dma_channel_unclaim(ch);
    pio_cfg.tx_ch = (uint8_t)ch;
#if !PICO_RP2040
    pio_cfg.skip_alarm_pool = true;   /* usb_frame_start() below */
#endif
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
    printf("USB host on PIO-USB: D+ GPIO%d, D- GPIO%d, PIO%d\n", PIO_USB_DP_PIN, PIO_USB_DP_PIN + 1, PIO_USB_PIO);
#endif
#if FRANK_USB_HOST == 3
    /* and the native port, rhport 0 (usb_hcd_router.c) */
    host_init(0);
    printf("USB host on the native port\n");
#endif
    // Initialize TinyUSB Host
    host_init(BOARD_TUH_RHPORT);
#if CFG_TUH_RPI_PIO_USB && !PICO_RP2040
    usb_frame_start();
#endif

    // Clear state
    memset(&prev_kbd_report, 0, sizeof(prev_kbd_report));
    memset(kbd_prev, 0, sizeof(kbd_prev));
    memset(&prev_mouse_report, 0, sizeof(prev_mouse_report));
    cumulative_dx = 0;
    cumulative_dy = 0;
    cumulative_wheel = 0;
    current_buttons = 0;
    mouse_has_motion = 0;
    key_action_head = 0;
    key_action_tail = 0;

    printf("USB HID Host initialized\n");
}

// A hung enumeration: TinyUSB gives a request to a new device (address 0)
// no timeout, and a device that never answers it (a 2.4 GHz receiver that
// re-announced itself on its hub port while still at its old address) held
// the control pipe for good, the other devices' endpoints no longer polled:
// the mouse dead until reboot. Seen from the controller (the EPX endpoint on
// address 0, its buffer waiting) for more than 1.5 s: the host is restarted,
// every device enumerated again.
static void enum_watchdog(void) {
#if !CFG_TUH_RPI_PIO_USB
    uint32_t addr = usb_hw->dev_addr_ctrl & 0x7Fu;
    uint32_t epx_buf = *(volatile uint32_t *)(USBCTRL_DPRAM_BASE + 0x80);
    if (addr != 0 || !(epx_buf & USB_BUF_CTRL_AVAIL)) {
        enum_stuck_since = 0;
        return;
    }
    uint32_t now = time_us_32();
    if (!enum_stuck_since) {
        enum_stuck_since = now | 1;
        return;
    }
    if (now - enum_stuck_since < 1500000u)
        return;
    enum_stuck_since = 0;
    host_resets++;
    printf("USB host: an enumeration hung (a device not answering at address 0): host restarted (%lu)\n",
           (unsigned long)host_resets);
    tuh_deinit(BOARD_TUH_RHPORT);
    host_init(BOARD_TUH_RHPORT);
#endif
}

static void kbd_state_ask(void) {
    for (int i = 0; i < CFG_TUH_HID; i++) {
        uint8_t a = kbd_state_daddr[i];
        if (!a) continue;
        if (!tuh_hid_mounted(a, (uint8_t)i)) {
            kbd_state_daddr[i] = 0;
            continue;
        }
        bool rp = tuh_hid_get_protocol(a, (uint8_t)i) == HID_PROTOCOL_REPORT;
        uint8_t id = rp ? kbd_report_id[i] : 0;
        if (kbd_rs_busy && kbd_rs_inst == i) continue;   /* the control pipe is the resync's now */
        if (tuh_hid_get_report(a, (uint8_t)i, id, HID_REPORT_TYPE_INPUT, kbd_state_buf[i],
                               (uint16_t)(sizeof(hid_keyboard_report_t) + (id ? 1 : 0)))) {
            kbd_state_daddr[i] = 0;
            kbd_state_pending[i] = true;
        }
    }
}

void tuh_hid_get_report_complete_cb(uint8_t dev_addr, uint8_t idx, uint8_t report_id, uint8_t report_type,
                                    uint16_t len) {
    (void)report_type;
    if (idx >= CFG_TUH_HID) return;
    if (!kbd_state_pending[idx]) {   /* not the mount's ask: the stuck-key resync's */
        if (kbd_rs_busy && dev_addr == kbd_rs_daddr && idx == kbd_rs_inst) kbd_rs_reply(len);
        return;
    }
    kbd_state_pending[idx] = false;
    const uint8_t *r = kbd_state_buf[idx];
    if (report_id) {   /* the reply starts with the ID */
        if (!len || r[0] != report_id) return;
        r++;
        len--;
    }
    if (len < sizeof(hid_keyboard_report_t)) return;   /* stalled, or short: nothing known */
    kbd_report(dev_addr, idx, (hid_keyboard_report_t const *)r);
}

/* An interface with no receive request in flight (the one at mount not
 * taken, or one lost) is asked again: its reports never came otherwise. */
/* A silent endpoint also listens on the other data toggle (hcd_rp2040.c):
 * one lost ACK, or a pad starting on DATA1, kept a device mute for good. */
extern void hcd_rp2040_in_listen(void) __attribute__((weak));

static void rx_rearm_idle(void) {
    if (hcd_rp2040_in_listen) hcd_rp2040_in_listen();
    for (int i = 0; i < CFG_TUH_HID; i++) {
        uint8_t d = hid_daddr[i];
        if (d && tuh_hid_mounted(d, (uint8_t)i) && tuh_hid_receive_ready(d, (uint8_t)i) &&
            tuh_hid_receive_report(d, (uint8_t)i))
            rx_rearm[i]++;
    }
}

void usbhid_task(void) {
    // Process USB events
    usbhid_task_calls++;
    tuh_task();
    rx_rearm_idle();
    kbd_state_ask();
    enum_watchdog();
    static uint32_t tick_ms;   /* the keyboard resync: every 150 ms */
    const uint32_t now = kbd_now_ms();
    if ((uint32_t)(now - tick_ms) >= 150) {
        tick_ms = now;
        kbd_rs_tick();
    }
}

int usbhid_keyboard_connected(void) {
    return keyboard_connected;
}

int usbhid_mouse_connected(void) {
    return mouse_connected;
}

void usbhid_get_keyboard_state(usbhid_keyboard_state_t *state) {
    if (state) {
        memcpy(state->keycode, prev_kbd_report.keycode, 6);
        state->modifier = prev_kbd_report.modifier;
        state->has_key = (key_action_head != key_action_tail);
    }
}

int usbhid_key_held(uint8_t keycode) {
    for (int i = 0; i < CFG_TUH_HID; i++) {
        if (keycode >= 0xE0 && keycode <= 0xE7) {   /* a modifier: its bit */
            if (kbd_prev[i].modifier & (1u << (keycode - 0xE0))) return 1;
        } else if (find_keycode_in_report(&kbd_prev[i], keycode)) {
            return 1;
        }
    }
    return 0;
}

void usbhid_get_mouse_state(usbhid_mouse_state_t *state) {
    if (state) {
        state->dx = cumulative_dx;
        state->dy = cumulative_dy;
        state->wheel = cumulative_wheel;
        state->buttons = current_buttons;
        state->has_motion = mouse_has_motion;

        // Reset accumulated values
        cumulative_dx = 0;
        cumulative_dy = 0;
        cumulative_wheel = 0;
        mouse_has_motion = 0;
    }
}

/* The connected pads in the order they appeared, for firmware that gives
 * each its own player: a slot holds a source (HID instance i: i; XInput
 * device d: 0x100 | d) or -1. A pad keeps its slot while others come and
 * go; a new one takes the first free slot. Kept up to date by the calls
 * below (main loop, the same core as tuh_task). */
static int16_t pad_slot[USBHID_PAD_SLOTS] = {-1, -1, -1, -1};

static bool pad_present(int s) { return s & 0x100 ? gp_xinput_on[s & 0xff] != 0 : gp_is_pad[s] != 0; }

static void pad_slots_update(void) {
    for (int k = 0; k < USBHID_PAD_SLOTS; k++)
        if (pad_slot[k] >= 0 && !pad_present(pad_slot[k])) pad_slot[k] = -1;
    for (int s = 0; s < CFG_TUH_HID + CFG_TUH_DEVICE_MAX + 1; s++) {
        int src = s < CFG_TUH_HID ? s : 0x100 | (s - CFG_TUH_HID);
        if (!pad_present(src)) continue;
        int k, free_k = -1;
        for (k = 0; k < USBHID_PAD_SLOTS && pad_slot[k] != src; k++)
            if (pad_slot[k] < 0 && free_k < 0) free_k = k;
        if (k == USBHID_PAD_SLOTS && free_k >= 0) pad_slot[free_k] = (int16_t)src;
    }
}

int usbhid_gamepad_slots(void) {
    pad_slots_update();
    int n = 0;
    for (int k = 0; k < USBHID_PAD_SLOTS; k++)
        if (pad_slot[k] >= 0) n = k + 1;
    return n;
}

uint32_t usbhid_gamepad_buttons_n(int n) {
    if (n < 0 || n >= USBHID_PAD_SLOTS) return 0;
    pad_slots_update();
    int s = pad_slot[n];
    if (s < 0) return 0;
    return s & 0x100 ? gp_xinput[s & 0xff] : gp_hid[s];
}

uint32_t usbhid_gamepad_id_n(int n) {
    if (n < 0 || n >= USBHID_PAD_SLOTS) return 0;
    pad_slots_update();
    int s = pad_slot[n];
    if (s < 0) return 0;
    if (s & 0x100) {
        uint16_t vid = 0, pid = 0;
        tuh_vid_pid_get((uint8_t)(s & 0xff), &vid, &pid);
        return (uint32_t)vid << 16 | pid;
    }
    return (uint32_t)hid_info[s].vid << 16 | hid_info[s].pid;
}

#if !FRANK_USB_PIO_ONLY
extern void hcd_rp2040_dump(void) __attribute__((weak));
#endif

void usbhid_report(void) {
#if !FRANK_USB_PIO_ONLY
    if (hcd_rp2040_dump) hcd_rp2040_dump();
#endif
    for (int i = 0; i < CFG_TUH_HID; i++) {
        if (!hid_info[i].vid && !rx_count[i]) continue;
        printf("hid %d: %04X:%04X, %u reports in the descriptor:", i, hid_info[i].vid, hid_info[i].pid,
               hid_info[i].report_count);
        for (int r = 0; r < hid_info[i].report_count && r < MAX_REPORT; r++)
            printf(" [id %u page %u usage %u]", hid_info[i].report_info[r].report_id,
                   hid_info[i].report_info[r].usage_page, hid_info[i].report_info[r].usage);
        uint8_t d = hid_daddr[i];
        printf("; dev %u, protocol %u, ep 0x%02X, armed at mount %u, asked again %lu, in flight %u",
               d, d ? tuh_hid_interface_protocol(d, (uint8_t)i) : 0, d ? tuh_hid_ep_in(d, (uint8_t)i) : 0,
               rx_armed[i], (unsigned long)rx_rearm[i], d ? !tuh_hid_receive_ready(d, (uint8_t)i) : 0);
        printf("; layout %s; pad %u; %lu received, last:", pad_layout[i].use ? "yes" : "no", gp_is_pad[i],
               (unsigned long)rx_count[i]);
        for (int b = 0; b < rx_len[i]; b++) printf(" %02X", rx_last[i][b]);
        printf("\n");
    }
}

uint32_t usbhid_gamepad_buttons(void) {
    uint32_t b = 0;
    for (int i = 0; i < CFG_TUH_HID; i++) b |= gp_hid[i];
    for (int i = 0; i <= CFG_TUH_DEVICE_MAX; i++) b |= gp_xinput[i];
    return b;
}

void usbhid_gamepad_axes(int8_t axes[4]) {
    // the first pad that has a stick off centre, else centred
    for (int i = 0; i < 4; i++) axes[i] = 0;
    for (int i = 0; i < CFG_TUH_HID; i++)
        if (gp_is_pad[i] && (gp_hid_axes[i][0] | gp_hid_axes[i][1] | gp_hid_axes[i][2] | gp_hid_axes[i][3])) {
            for (int k = 0; k < 4; k++) axes[k] = gp_hid_axes[i][k];
            return;
        }
    for (int i = 0; i <= CFG_TUH_DEVICE_MAX; i++)
        if (gp_xinput_on[i] && (gp_xinput_axes[i][0] | gp_xinput_axes[i][1] | gp_xinput_axes[i][2] | gp_xinput_axes[i][3])) {
            for (int k = 0; k < 4; k++) axes[k] = gp_xinput_axes[i][k];
            return;
        }
}

int usbhid_gamepad_connected(void) {
    for (int i = 0; i < CFG_TUH_HID; i++)
        if (gp_is_pad[i]) return 1;
    for (int i = 0; i <= CFG_TUH_DEVICE_MAX; i++)
        if (gp_xinput_on[i]) return 1;
    return 0;
}

int usbhid_get_key_action(uint8_t *keycode, int *down) {
    if (key_action_head == key_action_tail) {
        return 0; // No actions queued
    }

    *keycode = key_action_queue[key_action_tail].keycode;
    *down = key_action_queue[key_action_tail].down;
    key_action_tail = (key_action_tail + 1) % KEY_ACTION_QUEUE_SIZE;
    return 1;
}

#endif // CFG_TUH_ENABLED
