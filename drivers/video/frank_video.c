/*
 * frank-sdk — the common 320x240 8-bit HDMI mode over either back-end, and
 * 640x480 8-bit (frank_video_set_mode) on HDMI; on HSTX and the PIO LUT also
 * the catalogue of modes, the window and lines in the firmware's own format
 * (HSTX: the line builder in its IRQ; the LUT: lines composed on the video
 * core, frank_video_pump; VGA through vga_scan: its line IRQ; the catalogue
 * itself in the shared block near the end).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
/* FRANK_VIDEO_OUT=auto: this copy's names prefixed (fvh_ here, fvv_ in
 * frank_video_vga.c); frank_video_auto.c is the API */
#if FRANK_VIDEO_AUTO
#ifndef FRANK_VIDEO_SIDE
#define FRANK_VIDEO_SIDE fvh_
#endif
#include "frank_video_rename.h"
#endif
#include "frank/video.h"

#include <stdio.h>
#include <string.h>

#include "pico.h"
#include "pico/time.h"
#include "hardware/clocks.h"
#include "hardware/structs/timer.h"
#include "hardware/sync.h"

#ifndef FRANK_VIDEO_DVI
#define FRANK_VIDEO_DVI 0   /* cmake -DFRANK_HDMI_DVI=ON: the HDMI driver, DVI for good */
#endif

/* frank_video_force_dvi: DVI for the rest of this boot */
static bool dvi_forced;
/* frank_video_set_clock_drive: the HDMI back-ends call this once their pins are
 * theirs (in frank_video_start); defined near the end */
static void clock_drive_started(void);

/* ---- the audio ring: one writer (the firmware), one reader (the line IRQ) ---- */
/* not with murm (DVI only): no frank_hdmi_audio_*, so frank_audio has no HDMI;
 * not in auto's VGA copy (the HDMI copy's ring is the image's) */
#if !FRANK_VIDEO_HDMI_MURM && !FRANK_VIDEO_AUTO_VGA

/* frank_audio's ring storage when it is linked (one output plays at a time),
 * else this one */
uint32_t frank_audio_ring_mem[FRANK_HDMI_AUDIO_RING] __attribute__((weak));
#define ring frank_audio_ring_mem
static volatile uint32_t ring_w, ring_r, ring_dry;

/* in SRAM: a firmware's mixer calls them from its loop on the video core */
uint32_t __not_in_flash_func(frank_hdmi_audio_consumed)(void) { return ring_r; }
uint32_t __not_in_flash_func(frank_hdmi_audio_starved)(void) { return ring_dry; }

unsigned __not_in_flash_func(frank_hdmi_audio_free)(void) {
    return FRANK_HDMI_AUDIO_RING - (ring_w - ring_r);
}

unsigned __not_in_flash_func(frank_hdmi_audio_write)(const uint32_t *frames, unsigned n) {
    unsigned room = frank_hdmi_audio_free();
    if (n > room) n = room;
    uint32_t w = ring_w;
    for (unsigned i = 0; i < n; i++) ring[(w + i) & (FRANK_HDMI_AUDIO_RING - 1)] = frames[i];
    __dmb();
    ring_w = w + n;
    return n;
}

/* the next frame, silence when the ring ran dry */
static inline uint32_t __not_in_flash_func(ring_take)(void) {
    uint32_t r = ring_r;
    if (r == ring_w) {
        ring_dry++;
        return 0;
    }
    uint32_t f = ring[r & (FRANK_HDMI_AUDIO_RING - 1)];
    ring_r = r + 1;
    return f;
}
#endif

static frank_video_row_fn row_fn;
static const uint8_t *fb_ptr;
static int mode_w = FRANK_VIDEO_W, mode_h = FRANK_VIDEO_H;
static bool hires;   /* 640x480: a source pixel per output pixel */
static bool pairs;   /* 320x480: an index per two output pixels (frank_video_set_pairs) */
/* FRANK_VIDEO_PAIRS=1 (frank-dos): the pairs mode on the HDMI back-ends; off,
 * a firmware keeps its SRAM (2 KB on HSTX, 4 KB on PIO) and the mode is refused */
#ifndef FRANK_VIDEO_PAIRS
#define FRANK_VIDEO_PAIRS 0
#endif

static const uint8_t *__not_in_flash_func(fb_row)(uint32_t y) { return fb_ptr + y * mode_w; }

/* ---- the catalogue's state, every back-end: the running row, its id, the window ---- */
static frank_timing_t cur_timing;   /* the running mode, fitted (frank_video_fit_frame) */
static int cur_mode_id = FRANK_MODE_640x480_60;
static frank_window_t window;       /* in output pixels and lines */
static uint32_t fit_ns;

static void window_whole(frank_window_t *w) {
    memset(w, 0, sizeof *w);
    w->w = (int16_t)cur_timing.h_active;
    w->h = (int16_t)cur_timing.v_active;
    w->yscale = (uint8_t)(w->h > 240 ? 2 : 1);   /* 240 lines (TV, TFT): a row each */
}

/* the single-mode back-ends: their one row from the catalogue, so that
 * frank_video_cur_timing() and frame_lines() answer there too */
static void __attribute__((unused)) catalogue_init(int vb) {   /* not on HSTX */
    if (!frank_video_timing(FRANK_MODE_640x480_60, vb, FRANK_CPU_MHZ, &cur_timing))
        frank_video_timing(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 252, &cur_timing);   /* the VESA row */
    window_whole(&window);
}

static unsigned __attribute__((unused)) sys_mhz(void) { return (clock_get_hz(clk_sys) + 500000u) / 1000000u; }

/* the back-ends that take the catalogue, the window and lines in the
 * firmware's own format: HSTX (the line builder in its IRQ), the PIO LUT
 * (the lines built by frank_video_pump on the video core) and VGA's
 * vga_scan (its line IRQ) */
#define FRANK_VIDEO_HDMI_LINES                                                                    \
    (!FRANK_VIDEO_HDMI_MURM &&                                                                    \
     ((FRANK_VIDEO_HDMI_BACKEND_HSTX && !FRANK_VIDEO_USE_PIO && !FRANK_VIDEO_HDMI_LUT) || FRANK_VIDEO_HDMI_LUT))
#define FRANK_VIDEO_LINES                                                                         \
    ((FRANK_VIDEO_OUT_VGA && FRANK_VIDEO_VGA_SCAN) || FRANK_VIDEO_OUT_TFT ||                      \
     (!FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_OUT_COMPOSITE && !FRANK_VIDEO_OUT_TV && FRANK_VIDEO_HDMI_LINES))
/* hdmi_pio is this build's output (a board's HDMI back-end is in its header
 * whatever FRANK_VIDEO_OUT or FRANK_HDMI_BACKEND is: murm is not hdmi_pio) */
#define FRANK_VIDEO_HDMI_PIO_OUT                                                                  \
    ((FRANK_VIDEO_HDMI_BACKEND_PIO || FRANK_VIDEO_USE_PIO) && !FRANK_VIDEO_HDMI_MURM &&           \
     !FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_OUT_COMPOSITE && !FRANK_VIDEO_OUT_TV && !FRANK_VIDEO_OUT_TFT)
#if FRANK_VIDEO_LINES
/* ---- the line path's state, shared by those back-ends ---- */
static frank_video_line_fn line_fn;
static bool started;
#if FRANK_VIDEO_AUTO && FRANK_VIDEO_HDMI_LINES
/* auto: one side runs a boot, so the two copies share the frame palette
 * (the HDMI copy defines it; 1 KB of SRAM) */
#if FRANK_VIDEO_AUTO_VGA
extern uint16_t frank_video_pal12[256], frank_video_pal12_next[256];
#else
uint16_t frank_video_pal12[256], frank_video_pal12_next[256];
#endif
#define pal12      frank_video_pal12
#define pal12_next frank_video_pal12_next
#else
static uint16_t pal12[256], pal12_next[256];   /* the frame palette as 0x0RGB */
#endif
static volatile bool pal_pending;
static frank_window_t window_next;
static volatile bool win_pending;
static frank_timing_t base_timing;   /* the row as asked for, before the fit */
static void set_window_now(const frank_window_t *w);

/* the common mode's rows as lines: PAL8 on the frame palette, doubled or
 * (the hi-res mode) 1:1 */
static void __not_in_flash_func(rows_as_lines)(uint32_t row, uint32_t sub, frank_line_t *out) {
    (void)sub;
    /* the mode shown, not the one asked for: on HSTX a change waits for the
     * vertical blank (FRANK_VIDEO_DEFERRED_MODE) */
    const uint32_t h = pairs ? FRANK_VIDEO_PAIRS_H : hires ? FRANK_VIDEO_HIRES_H : FRANK_VIDEO_H;
    out->px = row_fn && row < h ? row_fn(row) : NULL;
    out->w = (uint16_t)(pairs ? FRANK_VIDEO_PAIRS_W : hires ? FRANK_VIDEO_HIRES_W : FRANK_VIDEO_W);
    out->fmt = FRANK_PX_PAL8;
    out->xscale = hires ? 1 : 2;
}
#endif

#if FRANK_VIDEO_OUT_COMPOSITE || FRANK_VIDEO_OUT_TV
/* the TV outputs take lines too, PAL8 on the frame palette and 320 wide only
 * (a palette per line or 12-bit colour would cost the encoder more than a
 * line's time): the line callback's line is the row; any other is black */
static frank_video_line_fn tv_line_fn;
static const uint8_t *__not_in_flash_func(tv_row)(uint32_t row) {
    if (tv_line_fn) {
        frank_line_t l;
        l.px = NULL;
        l.pal = l.pal_odd = NULL;
        l.w = 0;
        l.fmt = FRANK_PX_PAL8;
        l.xscale = 1;
        l.flags = l.pal_n = 0;
        tv_line_fn(row, 0, &l);
        return l.fmt == FRANK_PX_PAL8 && l.w >= FRANK_VIDEO_W ? (const uint8_t *)l.px : NULL;
    }
    /* composite: rows up to 480 whatever the mode, as 640x480 is interlaced
     * and taken at the field's start (tv-software.c tv_hires) */
#if FRANK_VIDEO_OUT_COMPOSITE
    const uint32_t h = FRANK_VIDEO_HIRES_H;
#else
    const uint32_t h = (uint32_t)mode_h;
#endif
    return row_fn && row < h ? row_fn(row) : NULL;
}
#endif

#if FRANK_VIDEO_OUT_VGA && FRANK_VIDEO_VGA_SCAN
/* ================= VGA: vga_scan (drivers/video/vga), PIO or HSTX's PWM ================= */
/* The catalogue's VGA rows, the window and lines like HSTX: the line IRQ
 * (vga_scan's, on the core that called frank_video_start) builds the line
 * after next from the line callback. What the firmware asks for while it
 * runs (a palette, a window) is taken on the first blanking line. */
#include "vga_scan.h"
#include "hardware/pio.h"
#ifndef FRANK_VIDEO_VGA_HSTX_PWM
#define FRANK_VIDEO_VGA_HSTX_PWM 0
#endif
#define BE_VB (FRANK_VIDEO_VGA_HSTX_PWM ? FRANK_VB_VGA_HSTX : FRANK_VB_VGA_PIO)
static void (*vsync_fn)(void);

static void __not_in_flash_func(get_line)(uint32_t row, uint32_t sub, frank_line_t *out) {
    if (line_fn) line_fn(row, sub, out);
    else rows_as_lines(row, sub, out);
}

/* the first blanking line, in the line IRQ */
static void __not_in_flash_func(on_blank)(void) {
    if (pal_pending) {
        uint32_t *d = (uint32_t *)pal12;
        const uint32_t *s = (const uint32_t *)pal12_next;
        for (int i = 0; i < 128; i++) d[i] = s[i];
        pal_pending = false;
    }
    if (win_pending) {
        window = window_next;
        vga_scan_set_window(&window);
        win_pending = false;
    }
    if (vsync_fn) vsync_fn();
}

static void cmd_video(const char *args) {
    (void)args;
    static const char *const colour_name[] = {"solid", "checker", "dither", "dither4", "pwm"};
    const frank_timing_t *t = &cur_timing;
    const int c = vga_scan_colour();
    printf("video: vga %s %s (%ux%u, %u lines, %lu.%03lu Hz), colour %s", vga_scan_transport() == VGA_SCAN_HSTX ? "hstx" : "pio",
           frank_mode_name(cur_mode_id), t->h_active, t->v_active, frank_timing_v_total(t),
           (unsigned long)frank_timing_refresh_mhz(t) / 1000, (unsigned long)frank_timing_refresh_mhz(t) % 1000,
           c >= 0 && c <= FRANK_VGA_PWM ? colour_name[c] : "?");
    if (vga_scan_pwm_k()) printf(" (k %d)", vga_scan_pwm_k());
    printf(", frame %lu, late %lu, stalls %lu, line IRQ %lu us at most, %lu bytes\n", (unsigned long)vga_scan_frames,
           (unsigned long)vga_scan_late, (unsigned long)vga_scan_stalls, (unsigned long)vga_scan_irq_max_us,
           (unsigned long)vga_scan_mem_bytes());
    vga_scan_irq_max_us = 0;
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the VGA counters: frames, late lines, stalls, the line IRQ's time");
    catalogue_init(BE_VB);
    if (!vga_scan_init(FRANK_VIDEO_VGA_HSTX_PWM ? VGA_SCAN_HSTX : VGA_SCAN_PIO, PIO_INSTANCE(FRANK_PIO_VIDEO),
                       FRANK_VIDEO_VGA_BASE))
        panic("MURR video: no VGA on GPIO %d here", FRANK_VIDEO_VGA_BASE);
    vga_scan_set_source(get_line, pal12);
    vga_scan_set_blank_hook(on_blank);
    if (!vga_scan_configure(&cur_timing)) panic("MURR video: VGA cannot make %s here", frank_mode_name(cur_mode_id));
    vga_scan_set_window(&window);
}

void frank_video_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }

void frank_video_set_palette(const uint8_t *rgb, int stride) {
    const absolute_time_t until = make_timeout_time_ms(100);   /* a stopped output must not hang the caller */
    while (pal_pending && !time_reached(until)) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal12_next[i] = (uint16_t)((c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4));   /* 0x0RGB */
    }
    if (!started) {
        memcpy(pal12, pal12_next, sizeof pal12);
        return;
    }
    pal_pending = true;
}

void frank_video_set_dvi(bool dvi) { (void)dvi; }
void frank_video_start(void) {
    started = true;
    vga_scan_start();
}
uint32_t frank_video_frame_count(void) { return vga_scan_frames; }
const char *frank_video_backend(void) { return "vga"; }
static bool backend_mode(int w, int h) {
    if (!((w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) || (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H)))
        return false;
    frank_window_t ww;   /* the common mode's window: 640x480 at x1 or 320x240 at x2 */
    window_whole(&ww);
    ww.yscale = (uint8_t)(w == FRANK_VIDEO_HIRES_W ? 1 : 2);
    set_window_now(&ww);
    return true;
}

bool frank_video_set_vga_colour(int mode) { return vga_scan_set_colour(mode); }
int frank_video_vga_colour(void) { return vga_scan_colour(); }
void frank_video_set_vga_pwm_phase(int n) { vga_scan_set_pwm_phase(n); }

/* ---- the catalogue on VGA: the hooks of the shared block below ---- */
/* another row: the scanout stops, takes it, and restarts from line 0 */
static bool be_set_timing(const frank_timing_t *m) {
    if (!vga_scan_can(m)) return false;
    frank_window_t w = window;   /* a fitted row keeps the window; another size starts whole */
    if (m->h_active != cur_timing.h_active || m->v_active != cur_timing.v_active) {
        memset(&w, 0, sizeof w);
        w.w = (int16_t)m->h_active;
        w.h = (int16_t)m->v_active;
        w.yscale = 2;
    }
    if (!vga_scan_configure(m)) return false;
    vga_scan_set_window(&w);
    if (started) vga_scan_start();
    return true;
}
static bool be_builder(void) { return true; }
static void be_engage(void) {}
/* the window into the scanout: now while it is stopped, else on the blank */
static void be_window_applied(void) {
    if (!started) {
        vga_scan_set_window(&window);
        return;
    }
    window_next = window;
    win_pending = true;
}
static void be_set_aspect(bool wide) { (void)wide; }
static bool be_audio_rate(uint32_t hz) {
    (void)hz;
    return false;   /* no sound over VGA */
}
static uint32_t __not_in_flash_func(be_lines)(void) { return vga_scan_lines(); }
static uint32_t be_late(void) { return vga_scan_late; }
static uint32_t be_stalls(void) { return vga_scan_stalls; }
static uint32_t be_build_us(void) { return 0; }   /* the line IRQ builds: not counted */
static uint32_t be_formats(void) { return vga_scan_formats(); }
static bool be_pump(void) { return false; }
static bool be_snap(bool on) { return !on; }
static void *be_spare(uint32_t size) {
    (void)size;
    return NULL;
}

#elif FRANK_VIDEO_OUT_VGA
/* ================= VGA over HSTX: DispHSTX (Miroslav Nemecek), time-dithered ================= */
/* DispHSTX renders each line on core 1 from a pattern that repeats every
 * VGA_RING rows (DISPHSTX_FORMAT_PAT_8_PAL): the ring below. Its line
 * interrupt fills the row it is about to render (and the next) from the row
 * callback, as the HDMI output does: refilled from the loop between the
 * interrupts, the ring fell behind whenever core 1 was busy for more than
 * a few lines (frank-carma's rasteriser: the bottom of the picture built of
 * stale rows, the dial repeated, the digits smeared), as row_fn in the
 * interrupt it never does. So row_fn runs in the interrupt, as on HDMI:
 * keep it short (a pointer into SRAM; a PSRAM row costs a few microseconds
 * of the 31.7 of a line). clk_sys stays the firmware's; clk_hstx is 252 MHz
 * (DispHSTX's "fast" 640x480 timing) or 126 MHz from it, whichever divides.
 * The slot is 640 pixels and one line a row: 320x240 is doubled here, both
 * ways, as each line is filled; 640x480 (frank_video_set_mode) is copied as
 * it is. The two change at the vertical blank. */
#include "disphstx.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/structs/bus_ctrl.h"
#define VGA_RING 8
static uint8_t vga_ring[VGA_RING][FRANK_VIDEO_HIRES_W] __attribute__((aligned(4)));
static int32_t ring_row[VGA_RING];   /* the scan line each slot holds */
static volatile bool vga_hires, vga_hires_want;
static u16 pal565[256];
static u32 palvga[2 * 256];
static uint16_t pal_next[256];
static volatile bool pal_pending;
#define vmode DispHstxVMode   /* DispHSTX's own descriptor: no second copy */
static void (*vsync_fn)(void);
static void (*user_idle)(void);
static volatile uint32_t frames;

/* "~C video~": the frames, and the line interrupts DispHSTX served late
 * (its HSTX FIFO had run empty: a broken line, a sink may lose its lock) */
static void cmd_video(const char *args) {
    (void)args;
    printf("video: vga (hstx), frame %lu, line %d, late IRQs %lu\n", (unsigned long)frames, vmode.line,
           (unsigned long)DispHstxVgaLate);
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the VGA counters: frames, late line IRQs");
    catalogue_init(FRANK_VB_VGA_HSTX);
    dma_channel_claim(DISPHSTX_DMA_DATA);   /* DispHSTX's fixed channels: no one else's */
    dma_channel_claim(DISPHSTX_DMA_CMD);
    const uint32_t sys = clock_get_hz(clk_sys);
    const bool fast = sys % 252000000u == 0;
    const sDispHstxVModeTime *t = &DispHstxVModeTimeList[fast ? vmodetime_640x480_fast : vmodetime_640x480];
    clock_configure(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, sys, t->sysclk * 1000u);
    for (int i = 0; i < VGA_RING; i++) ring_row[i] = -1;
    DispHstxVModeInitTime(&vmode, t);
    DispHstxVModeAddStrip(&vmode, -1);
    DispHstxVModeAddSlot(&vmode, 1, 1, FRANK_VIDEO_HIRES_W, DISPHSTX_FORMAT_PAT_8_PAL, vga_ring, FRANK_VIDEO_HIRES_W,
                         pal565, palvga, NULL, VGA_RING, 0, 0);
}
void frank_video_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }
void frank_video_set_palette(const uint8_t *rgb, int stride) {
    while (pal_pending) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal_next[i] = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3));   /* RGB565 */
    }
    pal_pending = true;
}
void frank_video_set_dvi(bool dvi) { (void)dvi; }

/* core 1, in DispHSTX's line interrupt, before it renders VGA line `line`
 * from the ring: that line and the one after it into their slots, a 320x240
 * row doubled across, a 640x480 row as it is. At the first blank line the
 * ring is emptied for the next frame and a mode asked for is taken. */
static void __not_in_flash_func(vga_line)(int line) {
    if (line >= 480) {
        if (line == 480) {
            for (int i = 0; i < VGA_RING; i++) ring_row[i] = -1;
            vga_hires = vga_hires_want;
        }
        return;
    }
    const bool hi = vga_hires;
    for (int k = 0; k < 2; k++) {
        const int l = line + k;
        if (l >= 480) break;
        const int s = l % VGA_RING;
        if (ring_row[s] == l) continue;
        const uint8_t *src = row_fn ? row_fn((uint32_t)(hi ? l : l >> 1)) : NULL;
        uint32_t *d = (uint32_t *)vga_ring[s];
        if (!src) {
            for (int i = 0; i < FRANK_VIDEO_HIRES_W / 4; i++) d[i] = 0;
        } else if (hi) {
            const uint32_t *w = (const uint32_t *)src;
            for (int i = 0; i < FRANK_VIDEO_HIRES_W / 4; i++) d[i] = w[i];
        } else {   /* each pixel twice: a word of four, two words */
            const uint32_t *w = (const uint32_t *)src;
            for (int i = 0; i < FRANK_VIDEO_W / 4; i++) {
                const uint32_t p = w[i];
                const uint32_t lo = (p & 0xFFu) | (p & 0xFFu) << 8 | (p & 0xFF00u) << 8 | (p & 0xFF00u) << 16;
                const uint32_t up = (p >> 16 & 0xFFu) | (p >> 16 & 0xFFu) << 8 | (p >> 16 & 0xFF00u) << 8 |
                                    (p >> 16 & 0xFF00u) << 16;
                d[2 * i] = lo, d[2 * i + 1] = up;
            }
        }
        ring_row[s] = l;
    }
}

/* core 1, between DispHSTX's interrupts: the palette and the vsync
 * callback once the picture's last line is out, and the firmware's idle */
static void __not_in_flash_func(vga_idle)(void) {
    static int last_line = -1;
    const int line = vmode.line;                 /* the scan line being shown */
    if (line >= 480 && last_line < 480) {        /* the picture is out: vertical blank */
        frames++;
        if (pal_pending) {
            for (int i = 0; i < 256; i++) pal565[i] = pal_next[i];
            /* both halves: DispHSTX takes the odd one on every other line,
             * swapped each frame (its time dithering); left at zero they were
             * black lines that moved a line down every other frame: the
             * picture dim, striped and shaking (frank-blood, M2) */
            DispHstxVgaPal2(palvga, pal565, 256);
            pal_pending = false;
        }
        if (vsync_fn) vsync_fn();
    }
    last_line = line;
    if (user_idle) user_idle();
}
static void vga_start(void (*idle)(void)) {
    user_idle = idle;
    /* the scan-out's DMA first on the bus, as on HDMI (psx_video.c), not
     * behind the cores' PSRAM traffic */
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
    /* no swap of the palette halves between frames: every row is two
     * lines, one of each half, so the colour is as true without it, and the
     * swap shimmered at 30 Hz (striped and "unstable" on a capture device,
     * frank-carma) */
    DispHstxVgaFrameDither = false;
    DispHstxVgaLineHook = vga_line;
    DispHstxVgaIdle = vga_idle;
    DispHstxVgaRunHere(&vmode);   /* never returns */
}
void frank_video_start(void) { vga_start(NULL); }
uint32_t frank_video_frame_count(void) { return frames; }
const char *frank_video_backend(void) { return "vga"; }
static bool backend_mode(int w, int h) {
    if (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) return vga_hires_want = false, true;
    if (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) return vga_hires_want = true, true;
    return false;
}

#elif FRANK_VIDEO_OUT_COMPOSITE
/* ================= composite PAL/NTSC: frank-test's tv-software, PIO ================= */
#if !PICO_RP2040 && FRANK_CPU_MHZ < 504
#error "frank-sdk composite: clk_sys 504 MHz only (docs/gotchas/composite-504-only.md)"
#endif
#include "tv_rename.h"   /* the driver's graphics_* are tv_graphics_* */
#include "graphics.h"
static uint8_t pal_rgb[256 * 3];
static bool pal_set, tv_pal, started;
static void apply_palette(void) {
    for (int i = 0; i < 256; i++)
        graphics_set_palette((uint8_t)i, (uint32_t)pal_rgb[i * 3] << 16 | (uint32_t)pal_rgb[i * 3 + 1] << 8 | pal_rgb[i * 3 + 2]);
}
/* the catalogue's TV row: 320x240 in a 312 (PAL) or 262 (NTSC) line field
 * at the TV's rate, so that frame_lines() paces by the field */
static void tv_timing(void) {
    cur_mode_id = tv_pal ? FRANK_MODE_TV_PAL : FRANK_MODE_TV_NTSC;
    frank_video_timing(cur_mode_id, FRANK_VB_SOFTTV, sys_mhz(), &cur_timing);
    window_whole(&window);
}
#if PICO_RP2040
static void cmd_video(const char *args) {
    (void)args;
    printf("video: composite %s, %lu fields, %lu FIFO stalls, timer IRQ %lu us max, %lu overruns\n",
           tv_pal ? "PAL" : "NTSC", (unsigned long)tv_fields,
           (unsigned long)tv_fifo_stalls, (unsigned long)tv_irq_max_us, (unsigned long)tv_irq_overruns);
}
void frank_video_init(void) {
    tv_timing();
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "composite fields, FIFO stalls and timer IRQ time");
}
#else
void frank_video_init(void) { tv_timing(); }   /* the output starts with frank_video_start(), on its core */
#endif
void frank_video_set_vsync_callback(void (*fn)(void)) { graphics_set_vsync_callback(fn); }
void frank_video_set_palette(const uint8_t *rgb, int stride) {
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal_rgb[i * 3] = c[0];
        pal_rgb[i * 3 + 1] = c[1];
        pal_rgb[i * 3 + 2] = c[2];
    }
    pal_set = true;
    if (started) apply_palette();
}
void frank_video_set_dvi(bool dvi) { (void)dvi; }
void frank_video_set_composite_pal(bool pal) {
    tv_pal = pal;
    tv_timing();
}
void frank_video_start(void) {
    /* the timer IRQ that makes the lines is bound to this core */
    graphics_set_tv_pal(tv_pal);
    graphics_init();
    graphics_set_mode(GRAPHICSMODE_DEFAULT);
    started = true;
    if (pal_set) apply_palette();   /* graphics_init() wrote its own colours 200-215 */
#if PICO_RP2040
    tv_start_scanout();
#endif
}
uint32_t frank_video_frame_count(void) { return tv_fields; }
const char *frank_video_backend(void) { return "composite"; }
static bool backend_mode(int w, int h) {
    if (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) return tv_hires_want = false, true;
    if (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) return tv_hires_want = true, true;
    return false;
}

#elif FRANK_VIDEO_OUT_TV
/* ================= TV: 15 kHz RGB, composite sync, on the VGA ladder (drivers/video/tv) ================= */
/* pico-speccy's TV output: the frame palette (240 colours), 320x240 rows from
 * the row callback, PAL or NTSC lines (frank_video_set_composite_pal before
 * start). The catalogue's TV row of the standard, so that frame_lines() paces
 * by the field. */
#include "tv_rgb.h"
#include "hardware/pio.h"
static bool tv_pal = true, started;
static void tv_timing(void) {
    cur_mode_id = tv_pal ? FRANK_MODE_TV_PAL : FRANK_MODE_TV_NTSC;
    frank_video_timing(cur_mode_id, FRANK_VB_TV, sys_mhz(), &cur_timing);
    window_whole(&window);
}
static void cmd_video(const char *args) {
    (void)args;
    printf("video: tv %s, %lu fields, timer IRQ %lu us at most\n", tv_pal ? "PAL" : "NTSC",
           (unsigned long)tv_rgb_fields, (unsigned long)tv_rgb_irq_max_us);
    tv_rgb_irq_max_us = 0;
}
void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the TV counters: fields, the timer IRQ's time");
    for (int i = 0; i < 240; i++) tv_rgb_set_palette((uint8_t)i, (uint8_t)i, (uint8_t)i, (uint8_t)i);
    tv_rgb_set_row_source(tv_row);
    tv_timing();
}
void frank_video_set_vsync_callback(void (*fn)(void)) { tv_rgb_set_vsync(fn); }
void frank_video_set_palette(const uint8_t *rgb, int stride) {
    for (int i = 0; i < 240; i++) {
        const uint8_t *c = rgb + i * stride;
        tv_rgb_set_palette((uint8_t)i, c[0], c[1], c[2]);
    }
}
void frank_video_set_dvi(bool dvi) { (void)dvi; }
void frank_video_set_composite_pal(bool pal) {
    if (started) return;   /* the line count is the DMA ring's: fixed once running */
    tv_pal = pal;
    tv_timing();
}
void frank_video_start(void) {
    /* the timer IRQ that fills the lines is bound to this core */
    if (!tv_rgb_init(PIO_INSTANCE(FRANK_PIO_VIDEO), FRANK_VIDEO_VGA_BASE, tv_pal))
        panic("MURR video: no TV on GPIO %d here", FRANK_VIDEO_VGA_BASE);
    started = true;
    tv_rgb_start();
}
uint32_t frank_video_frame_count(void) { return tv_rgb_fields; }
const char *frank_video_backend(void) { return "tv"; }
static bool backend_mode(int w, int h) { return w == FRANK_VIDEO_W && h == FRANK_VIDEO_H; }

#elif FRANK_VIDEO_OUT_TFT
/* ================= TFT: ST7789 / ILI9341 over PIO SPI (drivers/video/tft) ================= */
/* A panel takes a frame pushed, not scanned: frank_video_pump (the video
 * core's loop, frank_video_run) opens the panel's window at the frame top,
 * then builds each row (the window, the line callback, any of its formats,
 * into 565) while the DMA sends the previous one. A frame of 320x240 at
 * 16 bits is ~40 ms of SPI at 31 Mbit/s: ~25 frames a second, whatever the
 * firmware runs at; frank_video_lines() counts the rows sent (and 8 for the
 * frame's end: the catalogue row's 248). */
#include "tft_spi.h"
#include "hardware/pio.h"
#define BE_VB FRANK_VB_TFT
#ifndef FRANK_TFT_ILI9341
#define FRANK_TFT_ILI9341 0
#endif
#ifndef FRANK_TFT_INVERT
#define FRANK_TFT_INVERT 0
#endif
#define TFT_TAIL 8   /* lines a frame's end counts for */
static void (*vsync_fn)(void);
static uint8_t tft_madctl = FRANK_TFT_MADCTL_MV | FRANK_TFT_MADCTL_BGR;   /* pico-speccy's TFT_FLAGS */
static bool tft_invert = FRANK_TFT_INVERT;
static bool pal_dirty = true;
static uint16_t pal565[256];
static uint16_t row_buf[2][TFT_W];
static uint16_t src565[TFT_W];
static volatile uint32_t tft_lines, tft_frames;
static uint32_t tft_y, tft_cur, tft_build_max;
static bool tft_in_frame, tft_built;

static void __not_in_flash_func(get_line)(uint32_t row, uint32_t sub, frank_line_t *out) {
    if (line_fn) {
        line_fn(row, sub, out);
        return;
    }
    rows_as_lines(row, sub, out);
    out->xscale = 1;   /* the panel is the common mode's 320 */
}

/* the frame top, on the video core: what the firmware asked for, the vsync */
static void __not_in_flash_func(frame_top)(void) {
    if (pal_pending) {
        memcpy(pal12, pal12_next, sizeof pal12);
        pal_pending = false;
        pal_dirty = true;
    }
    if (pal_dirty) {
        for (int i = 0; i < 256; i++) pal565[i] = tft_spi_565_444(pal12[i]);
        pal_dirty = false;
    }
    if (win_pending) {
        window = window_next;
        win_pending = false;
    }
    if (vsync_fn) vsync_fn();
}

/* the source pixels [i0, i1) of a line into 565 */
static void __not_in_flash_func(decode)(const frank_line_t *l, uint32_t i0, uint32_t i1, uint16_t *d) {
    const uint16_t *lp = (const uint16_t *)l->pal;
    switch (l->fmt) {
    case FRANK_PX_PAL8: {
        const uint8_t *s = (const uint8_t *)l->px;
        if (lp)
            for (uint32_t i = i0; i < i1; i++) *d++ = tft_spi_565_444(lp[s[i]]);
        else
            for (uint32_t i = i0; i < i1; i++) *d++ = pal565[s[i]];
        break;
    }
    case FRANK_PX_PAL4: {
        const uint8_t *s = (const uint8_t *)l->px;
        for (uint32_t i = i0; i < i1; i++) {
            const uint32_t n = i & 1 ? s[i >> 1] & 15 : s[i >> 1] >> 4;
            *d++ = lp ? tft_spi_565_444(lp[n]) : pal565[n];
        }
        break;
    }
    case FRANK_PX_RGB444: {
        const uint16_t *s = (const uint16_t *)l->px;
        for (uint32_t i = i0; i < i1; i++) *d++ = tft_spi_565_444(s[i]);
        break;
    }
    case FRANK_PX_RGB555: {   /* BGR555: R in bits 4:0 */
        const uint16_t *s = (const uint16_t *)l->px;
        for (uint32_t i = i0; i < i1; i++) {
            const uint32_t v = s[i], r = v & 31, g = v >> 5 & 31, b = v >> 10 & 31;
            *d++ = tft_spi_565_888(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2);
        }
        break;
    }
    case FRANK_PX_XRGB8888: {
        const uint32_t *s = (const uint32_t *)l->px;
        for (uint32_t i = i0; i < i1; i++) *d++ = tft_spi_565_888(s[i] >> 16 & 255, s[i] >> 8 & 255, s[i] & 255);
        break;
    }
    default:
        for (uint32_t i = i0; i < i1; i++) *d++ = 0;
        break;
    }
}

/* output line y of the frame into d: the border, the window's picture */
static void __not_in_flash_func(build_row)(uint32_t y, uint16_t *d) {
    const frank_window_t *w = &window;
    const uint16_t border = tft_spi_565_444(w->border);
    const int32_t r = (int32_t)y - w->y;
    const uint32_t ys = w->yscale ? w->yscale : 1;
    int32_t x0 = w->x < 0 ? 0 : w->x, x1 = w->x + w->w;
    if (x1 > TFT_W) x1 = TFT_W;
    frank_line_t l = {0};
    if (r >= 0 && r < w->h && x1 > x0) get_line((uint32_t)(w->src_y + r / (int32_t)ys), (uint32_t)r % ys, &l);
    if (!l.px || !l.w) {
        for (uint32_t x = 0; x < TFT_W; x++) d[x] = border;
        return;
    }
    for (int32_t x = 0; x < x0; x++) d[x] = border;
    for (int32_t x = x1; x < TFT_W; x++) d[x] = border;
    /* output column p (from src_x) shows source pixel p * num / den */
    const uint32_t num = l.xscale == FRANK_XSCALE_3_2 ? 2 : 1;
    const uint32_t den = l.xscale == FRANK_XSCALE_3_2 ? 3 : l.xscale ? l.xscale : 1;
    const uint32_t p0 = (uint32_t)(w->src_x + (x0 - w->x)), n = (uint32_t)(x1 - x0);
    const uint32_t i0 = p0 * num / den;
    uint32_t i1 = (p0 + n - 1) * num / den + 1;
    if (i0 >= l.w) {
        for (int32_t x = x0; x < x1; x++) d[x] = border;
        return;
    }
    if (i1 > l.w) i1 = l.w;
    decode(&l, i0, i1, src565);
    const uint32_t last = i1 - i0 - 1;
    uint32_t i = 0, acc = p0 * num % den;
    for (uint32_t k = 0; k < n; k++) {
        d[x0 + k] = i <= last ? src565[i] : border;
        acc += num;
        while (acc >= den) {
            acc -= den;
            i++;
        }
    }
}

/* the video core's loop: one step of the push, true when it did work */
static bool __not_in_flash_func(tft_pump)(void) {
    if (!started) return false;
    if (!tft_in_frame) {
        frame_top();
        tft_spi_frame_begin();
        tft_in_frame = true;
        tft_y = 0;
        tft_built = false;
    }
    if (tft_y < TFT_H && !tft_built) {
        const uint32_t t0 = timer_hw->timerawl;
        build_row(tft_y, row_buf[tft_cur]);
        const uint32_t dt = timer_hw->timerawl - t0;
        if (dt > tft_build_max) tft_build_max = dt;
        tft_built = true;
        return true;
    }
    if (tft_spi_busy()) return false;
    if (tft_y == TFT_H) {   /* the last row sent */
        tft_spi_frame_end();
        tft_in_frame = false;
        tft_frames++;
        tft_lines += TFT_TAIL;
        return true;
    }
    tft_spi_row(row_buf[tft_cur], TFT_W);
    tft_cur ^= 1;
    tft_built = false;
    tft_y++;
    tft_lines++;
    return true;
}

static void cmd_video(const char *args) {
    (void)args;
    printf("video: tft %s%s, %lu frames, a row built in %lu us at most\n", FRANK_TFT_ILI9341 ? "ili9341" : "st7789",
           tft_invert ? " inverted" : "", (unsigned long)tft_frames, (unsigned long)tft_build_max);
    tft_build_max = 0;
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the TFT counters: frames, the row builder's time");
    cur_mode_id = FRANK_MODE_TFT_320x240;
    frank_video_timing(cur_mode_id, BE_VB, sys_mhz(), &cur_timing);
    base_timing = cur_timing;
    window_whole(&window);
    static const tft_pins_t pins = {FRANK_VIDEO_TFT_CS, FRANK_VIDEO_TFT_RST, FRANK_VIDEO_TFT_LED,
                                    FRANK_VIDEO_TFT_DC, FRANK_VIDEO_TFT_DATA, FRANK_VIDEO_TFT_CLK};
    if (!tft_spi_init(PIO_INSTANCE(FRANK_PIO_VIDEO), &pins, FRANK_TFT_ILI9341, tft_madctl, tft_invert))
        panic("MURR video: no TFT here");
}

void frank_video_tft_brightness(int level) { tft_spi_brightness(level); }
void frank_video_tft_panel(uint8_t madctl, bool invert) {
    tft_madctl = madctl;
    tft_invert = invert;
}

void frank_video_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }

void frank_video_set_palette(const uint8_t *rgb, int stride) {
    const absolute_time_t until = make_timeout_time_ms(100);   /* a stopped output must not hang the caller */
    while (pal_pending && !time_reached(until)) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal12_next[i] = (uint16_t)((c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4));   /* 0x0RGB */
    }
    if (!started) {
        memcpy(pal12, pal12_next, sizeof pal12);
        pal_dirty = true;
        return;
    }
    pal_pending = true;
}

void frank_video_set_dvi(bool dvi) { (void)dvi; }
void frank_video_start(void) { started = true; }   /* the push runs in frank_video_pump */
uint32_t frank_video_frame_count(void) { return tft_frames; }
const char *frank_video_backend(void) { return "tft"; }
static bool backend_mode(int w, int h) { return w == FRANK_VIDEO_W && h == FRANK_VIDEO_H; }

/* ---- the catalogue on the TFT: its one row ---- */
static bool be_set_timing(const frank_timing_t *m) { return m->h_active == TFT_W && m->v_active == TFT_H; }
static bool be_builder(void) { return true; }
static void be_engage(void) {}
static void be_window_applied(void) {}   /* the builder reads the window each row */
static void be_set_aspect(bool wide) { (void)wide; }
static bool be_audio_rate(uint32_t hz) {
    (void)hz;
    return false;
}
static uint32_t __not_in_flash_func(be_lines)(void) { return tft_lines; }
static uint32_t be_late(void) { return 0; }
static uint32_t be_stalls(void) { return 0; }
static uint32_t be_build_us(void) { return tft_build_max; }
static uint32_t be_formats(void) {
    return 1u << FRANK_PX_PAL8 | 1u << FRANK_PX_PAL4 | 1u << FRANK_PX_RGB444 | 1u << FRANK_PX_RGB555 |
           1u << FRANK_PX_XRGB8888;
}
static bool __not_in_flash_func(be_pump)(void) { return tft_pump(); }
static bool be_snap(bool on) { return !on; }
static void *be_spare(uint32_t size) {
    (void)size;
    return NULL;
}

#elif FRANK_VIDEO_HDMI_MURM
/* ================= murm: plain DVI over PIO (murm386's), any board's pins ================= */
/* cmake -DFRANK_HDMI_BACKEND=murm: for the older DVI monitors that refuse the
 * other back-ends. 320x240 only, no sound over HDMI. */
#include "hdmi_murm.h"

static const uint8_t *__not_in_flash_func(on_row)(uint32_t row) {
    return row_fn ? row_fn(row) : NULL;
}
#if PICO_RP2040
static void cmd_video(const char *args) {
    (void)args;
    printf("video: murm, %lu frames, %lu FIFO stalls, line IRQ %lu us at most\n",
           (unsigned long)hdmi_murm_frame_count, (unsigned long)hdmi_murm_fifo_stalls,
           (unsigned long)hdmi_murm_irq_max_us);
}
#endif
void frank_video_init(void) {
    catalogue_init(FRANK_VB_PIO);
    hdmi_murm_init();
    hdmi_murm_set_row_callback(on_row);
#if PICO_RP2040
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the DVI counters: frames, FIFO stalls, line IRQ time");
#endif
}
void frank_video_set_vsync_callback(void (*fn)(void)) { hdmi_murm_set_vsync_callback(fn); }
void frank_video_set_palette(const uint8_t *rgb, int stride) { hdmi_murm_set_palette(rgb, stride); }
void frank_video_set_dvi(bool dvi) { (void)dvi; }   /* DVI only */
void frank_video_start(void) {
    hdmi_murm_start();
    clock_drive_started();
}
uint32_t frank_video_frame_count(void) { return hdmi_murm_frame_count; }
const char *frank_video_backend(void) { return "murm"; }
static bool backend_mode(int w, int h) { return w == FRANK_VIDEO_W && h == FRANK_VIDEO_H; }

/* the back-end: the board's (boards/<id>.yaml video.hdmi.backend), or PIO on an
 * HSTX board when the build asks (cmake -DFRANK_HDMI_BACKEND=pio) */
#elif FRANK_VIDEO_HDMI_BACKEND_HSTX && !FRANK_VIDEO_USE_PIO && !FRANK_VIDEO_HDMI_LUT
/* ================= HSTX: psx_video, 320 BGR555 pixels doubled ================= */
#define FRANK_VIDEO_IS_HSTX 1
#include "hstx_data_island_queue.h"
#include "psx_video.h"
#include "hardware/clocks.h"

static uint16_t pal16[256];
static uint16_t pal16_next[256];
#if FRANK_VIDEO_PAIRS
#define FRANK_VIDEO_HAS_PAIRS 1
/* the pairs mode: an entry's two pixels in one word (first in the low half) */
static uint32_t pair32[256];
static uint32_t pair32_next[256];
static volatile bool pair_pending;
#endif
/* the HSTX DMA reads a line one to two lines after its callback: four slots,
 * wide enough for the hi-res mode's native lines */
/* FRANK_VIDEO_NO_HIRES=1: a firmware that never asks for 640x480 keeps the
 * line buffers at 320 pixels (3.2 KB of SRAM back: frank-carmageddon); the
 * line builder then takes no mode wider than 640 and no hires lines */
#ifndef FRANK_VIDEO_NO_HIRES
#define FRANK_VIDEO_NO_HIRES 0   /* backend_mode() tests it in C, not only in #if */
#endif
#if FRANK_VIDEO_NO_HIRES
#define LINE_W FRANK_VIDEO_W
#else
#define LINE_W FRANK_VIDEO_MAX_W   /* 800 unless the firmware says (frank/video.h): the big modes need more */
#endif
static uint16_t lines[4][LINE_W] __attribute__((aligned(4)));
static uint16_t black[LINE_W] __attribute__((aligned(4)));
static void (*vsync_fn)(void);

/* 640x480: the row's own line, its 640 pixels sent 1:1 (PSXV_LINE_NATIVE) */
#if !FRANK_VIDEO_NO_HIRES
static void __not_in_flash_func(on_line_hires)(uint32_t out_line, psxv_line_t *line) {
    const uint8_t *src = row_fn && out_line < FRANK_VIDEO_HIRES_H ? row_fn(out_line) : NULL;
    line->mode = PSXV_LINE_NATIVE;
    if (!src) {
        line->pixels = black;
        return;
    }
    uint16_t *dst = lines[out_line & 3];
    for (int x = 0; x < FRANK_VIDEO_HIRES_W; x += 4) {
        dst[x] = pal16[src[x]];
        dst[x + 1] = pal16[src[x + 1]];
        dst[x + 2] = pal16[src[x + 2]];
        dst[x + 3] = pal16[src[x + 3]];
    }
    line->pixels = dst;
}
#endif

#if !FRANK_VIDEO_NO_HIRES && FRANK_VIDEO_PAIRS
/* 320x480 pairs: a row of indices, two output pixels each */
static void __not_in_flash_func(on_line_pairs)(uint32_t out_line, psxv_line_t *line) {
    const uint8_t *src = row_fn && out_line < FRANK_VIDEO_PAIRS_H ? row_fn(out_line) : NULL;
    line->mode = PSXV_LINE_NATIVE;
    if (!src) {
        line->pixels = black;
        return;
    }
    uint32_t *dst = (uint32_t *)lines[out_line & 3];
    const uint32_t *s = (const uint32_t *)src;      /* (rows are word-aligned) */
    for (int i = 0; i < FRANK_VIDEO_PAIRS_W / 4; i++) {
        const uint32_t p = s[i];
        dst[4 * i] = pair32[p & 0xff];
        dst[4 * i + 1] = pair32[(p >> 8) & 0xff];
        dst[4 * i + 2] = pair32[(p >> 16) & 0xff];
        dst[4 * i + 3] = pair32[p >> 24];
    }
    line->pixels = (uint16_t *)dst;
}
#endif

#if FRANK_VIDEO_CRT && !FRANK_VIDEO_NO_HIRES
/* The CRT look (frank_video_set_crt): each row's two lines made apart, the
 * first from the lit colours and the second from the dark ones; with the
 * grille, 640 pixels a line, each output column through the tint of its
 * column % 3 (red, green, blue). The tables are BGR555, made from the
 * palette's colours on the core that sets the palette; two sets, the one
 * not shown made anew, taken at the vertical blank. */
#define FRANK_VIDEO_HAS_CRT 1
typedef struct {
    uint16_t lit[3][256];    /* by tint; scanlines use [0], untinted */
    uint16_t dark[3][256];
} crt_tab_t;
static crt_tab_t crt_tabs[2];
static const crt_tab_t *volatile crt_shown, *volatile crt_pending;
static volatile int crt_mode, crt_mode_next;
static int crt_strength = 5;
static uint8_t crt_rgb[256][3];   /* the palette's colours as set */
static bool crt_row_black[4];

static void __not_in_flash_func(on_line_crt)(uint32_t out_line, psxv_line_t *line) {
    const uint32_t row = out_line >> 1;
    const bool grille = crt_mode == FRANK_CRT_GRILLE;
    uint16_t *dst = lines[out_line & 3];
    line->mode = grille ? PSXV_LINE_NATIVE : PSXV_LINE_DOUBLE;
    if (row >= FRANK_VIDEO_H) {
        line->pixels = black;
        return;
    }
    if (out_line & 1) {   /* made with the first line */
        line->pixels = crt_row_black[row & 3] ? black : dst;
        return;
    }
    const uint8_t *src = row_fn ? row_fn(row) : NULL;
    const crt_tab_t *T = crt_shown;
    crt_row_black[row & 3] = !src || !T;
    if (!src || !T) {
        line->pixels = black;
        return;
    }
    /* the second line's slot: the DMA has read it (it reads a line one to
     * two lines after its callback, the slot's last line was three back) */
    uint16_t *dst2 = lines[(out_line + 1) & 3];
    if (!grille) {
        const uint16_t *L = T->lit[0], *D = T->dark[0];
        for (int x = 0; x < FRANK_VIDEO_W; x += 2) {
            const uint8_t a = src[x], b = src[x + 1];
            ((uint32_t *)dst)[x >> 1] = L[a] | (uint32_t)L[b] << 16;
            ((uint32_t *)dst2)[x >> 1] = D[a] | (uint32_t)D[b] << 16;
        }
    } else {
        /* source pixel x is output columns 2x and 2x + 1: tints (2x) % 3 and
         * (2x + 1) % 3, so by x % 3: (0, 1), (2, 0), (1, 2) */
        const uint16_t *L0 = T->lit[0], *L1 = T->lit[1], *L2 = T->lit[2];
        const uint16_t *D0 = T->dark[0], *D1 = T->dark[1], *D2 = T->dark[2];
        uint32_t *d = (uint32_t *)dst, *e = (uint32_t *)dst2;
        int x = 0;
        for (; x + 3 <= FRANK_VIDEO_W; x += 3, d += 3, e += 3) {
            const uint8_t a = src[x], b = src[x + 1], c = src[x + 2];
            d[0] = L0[a] | (uint32_t)L1[a] << 16;
            d[1] = L2[b] | (uint32_t)L0[b] << 16;
            d[2] = L1[c] | (uint32_t)L2[c] << 16;
            e[0] = D0[a] | (uint32_t)D1[a] << 16;
            e[1] = D2[b] | (uint32_t)D0[b] << 16;
            e[2] = D1[c] | (uint32_t)D2[c] << 16;
        }
        for (int p = 0; x < FRANK_VIDEO_W; x++, p++, d++, e++) {   /* the last two: phases 0 and 1 */
            const uint8_t a = src[x];
            *d = p ? L2[a] | (uint32_t)L0[a] << 16 : L0[a] | (uint32_t)L1[a] << 16;
            *e = p ? D2[a] | (uint32_t)D0[a] << 16 : D0[a] | (uint32_t)D1[a] << 16;
        }
    }
    line->pixels = dst;
}

#endif

static void __not_in_flash_func(on_line)(uint32_t out_line, psxv_line_t *line) {
#if !FRANK_VIDEO_NO_HIRES
#if FRANK_VIDEO_PAIRS
    if (pairs) {
        on_line_pairs(out_line, line);
        return;
    }
#endif
    if (hires) {
        on_line_hires(out_line, line);
        return;
    }
#endif
#if FRANK_VIDEO_HAS_CRT
    if (crt_mode) {
        on_line_crt(out_line, line);
        return;
    }
#endif
    /* A row's two lines: it is turned into pixels once, on its first line;
     * the second sends the same buffer (four of them, by row: the DMA reads
     * a line one to two lines after its callback). Half the work on the
     * core that runs the output (frank-carmageddon: its rasteriser too). */
    const uint32_t row = out_line >> 1;
    static bool row_black[4];
    uint16_t *dst = lines[row & 3];
    line->mode = PSXV_LINE_DOUBLE;
    if (row >= FRANK_VIDEO_H) {
        line->pixels = black;
        return;
    }
    if (out_line & 1) {
        line->pixels = row_black[row & 3] ? black : dst;
        return;
    }
    const uint8_t *src = row_fn && row < FRANK_VIDEO_H ? row_fn(row) : NULL;
    row_black[row & 3] = !src;
    if (!src) {
        line->pixels = black;
        return;
    }
    if (((uintptr_t)src & 3) == 0) {
        /* four pixels a load, two a store */
        const uint32_t *s = (const uint32_t *)src;
        uint32_t *d = (uint32_t *)dst;
        for (int i = 0; i < FRANK_VIDEO_W / 4; i++) {
            const uint32_t p = s[i];
            d[2 * i] = pal16[p & 0xff] | (uint32_t)pal16[(p >> 8) & 0xff] << 16;
            d[2 * i + 1] = pal16[(p >> 16) & 0xff] | (uint32_t)pal16[p >> 24] << 16;
        }
    } else {
        for (int x = 0; x < FRANK_VIDEO_W; x += 4) {
            dst[x] = pal16[src[x]];
            dst[x + 1] = pal16[src[x + 1]];
            dst[x + 2] = pal16[src[x + 2]];
            dst[x + 3] = pal16[src[x + 3]];
        }
    }
    line->pixels = dst;
}

/* a mode change, taken at the vertical blank so that no frame is half one
 * mode and half the other (frank_video_set_mode waits for it) */
#define FRANK_VIDEO_DEFERRED_MODE 1
static volatile int mode_want = -1;   /* 0 320x240, 1 hi-res, 2 pairs */
static volatile bool video_running;
static void video_mode_apply(bool hi, bool pr) {
    if (!video_running) {
        hires = hi;
        pairs = pr;
        return;
    }
    mode_want = pr ? 2 : hi ? 1 : 0;
    while (mode_want >= 0) tight_loop_contents();   /* (a frame at most) */
}

#if FRANK_VIDEO_HAS_CRT
/* the tables from crt_rgb into the set not shown; taken at the next vblank */
static void crt_build(void) {
    if (video_running)
        while (crt_pending) tight_loop_contents();
    crt_tab_t *T = &crt_tabs[crt_shown == &crt_tabs[0]];
    const int st = crt_strength;
    const int lift = 256 + st * 5, dark = 256 - st * 18;   /* /256: the dark line, the lit one beside it */
    const bool grille = crt_mode_next == FRANK_CRT_GRILLE;
    for (int i = 0; i < 256; i++) {
        for (int t = 0; t < 3; t++) {
            int l[3], k[3];
            for (int ch = 0; ch < 3; ch++) {
                int v = crt_rgb[i][ch];
                if (grille && ch != t) v = v * 180 >> 8;   /* the tint keeps its primary */
                l[ch] = v * lift >> 8;
                k[ch] = v * dark >> 8;
                if (l[ch] > 255) l[ch] = 255;
            }
            T->lit[t][i] = (uint16_t)((l[0] >> 3) | (l[1] >> 3) << 5 | (l[2] >> 3) << 10);   /* BGR555 */
            T->dark[t][i] = (uint16_t)((k[0] >> 3) | (k[1] >> 3) << 5 | (k[2] >> 3) << 10);
            if (!grille) {   /* scanlines: [0] only */
                for (int u = 1; u < 3; u++) T->lit[u][i] = T->lit[0][i], T->dark[u][i] = T->dark[0][i];
                break;
            }
        }
    }
    __dmb();
    if (video_running) crt_pending = T;
    else crt_shown = T, crt_mode = crt_mode_next;
}

static bool builder;   /* the line builder in (below) */

bool frank_video_set_crt(int mode, int strength) {
    if (mode < FRANK_CRT_OFF || mode > FRANK_CRT_GRILLE) return false;
    if (builder && mode != FRANK_CRT_OFF) return false;   /* the builder's own: FRANK_VIDEO_GRILLE */
    crt_strength = strength < 0 ? 0 : strength > 10 ? 10 : strength;
    crt_mode_next = mode;
    if (mode != FRANK_CRT_OFF) crt_build();
    else if (!video_running) crt_mode = FRANK_CRT_OFF;
    else crt_pending = crt_shown ? crt_shown : &crt_tabs[0];   /* (the vblank takes the mode) */
    return true;
}
#endif

/* ---- the line builder: the window, lines in the firmware's own format ----
 * In once a line callback, a window or another mode is asked for (the common
 * mode's path above stays as it was). The HSTX then takes 12-bit pixels
 * (0x0RGB nibbles straight into the lanes): the frame palette, the border and
 * every line format end up in that. A row's output lines (yscale of them)
 * are built once where the callback hands back the same line for each. */
static bool builder;
static volatile uint32_t build_max_us;   /* the longest line build (~C video~) */
static uint16_t border_line[LINE_W] __attribute__((aligned(4)));

static void fill_border(void) {
    const uint32_t b = window.border & 0x0fff, bb = b | b << 16;
    uint32_t *d = (uint32_t *)border_line;
    for (int i = 0; i < LINE_W / 2; i++) d[i] = bb;
}

/* pixels [from, to) of the word-aligned line d set to v, a word at a time */
static inline void __not_in_flash_func(fill_words)(uint16_t *d, uint32_t from, uint32_t to, uint32_t v) {
    if (from >= to) return;
    if (from & 1) d[from++] = (uint16_t)v;
    uint32_t *q = (uint32_t *)(d + from);
    const uint32_t vv = v | v << 16;
    for (; from + 2 <= to; from += 2) *q++ = vv;
    if (from < to) d[from] = (uint16_t)v;
}


static void __not_in_flash_func(on_line_built)(uint32_t out_line, psxv_line_t *line) {
    static frank_line_t last;
    static uint32_t last_line = ~0u, last_row;
    static const uint16_t *last_px;
    static uint8_t last_mode;
    const frank_window_t *w = &window;
    line->mode = PSXV_LINE_NATIVE;
    if ((int)out_line < w->y || (int)out_line >= w->y + w->h || w->yscale == 0) {
        line->pixels = border_line;
        return;
    }
    const uint32_t rel = out_line - (uint32_t)w->y;
    const uint32_t row = (uint32_t)w->src_y + rel / w->yscale, sub = rel % w->yscale;
    const uint32_t t0 = timer_hw->timerawl;   /* ~C video~: the longest build */
    frank_line_t ln;
    ln.px = NULL;
    ln.pal = ln.pal_odd = NULL;
    ln.w = 0;
    ln.fmt = FRANK_PX_PAL8;
    ln.xscale = 2;
    ln.flags = 0;
    if (line_fn) line_fn(row, sub, &ln);
    else rows_as_lines(row, sub, &ln);
    if (!ln.px || !ln.w || !ln.xscale) {
        line->pixels = border_line;
        return;
    }
    /* the line just built, again (a row's next output line): the same buffer */
    if (out_line == last_line + 1 && row == last_row && ln.px == last.px && ln.pal == last.pal &&
        ln.pal_odd == last.pal_odd && ln.w == last.w && ln.fmt == last.fmt && ln.xscale == last.xscale &&
        ln.flags == last.flags) {
        line->pixels = last_px;
        line->mode = last_mode;
        last_line = out_line;
        return;
    }
    const uint32_t h_active = cur_timing.h_active;
    /* doubled lines in an even window go out as 16-bit DMA (half the pixels
     * to build, as the common mode); anything else pixel by pixel */
    const bool grille = FRANK_VIDEO_GRILLE && ln.pal_odd && (ln.fmt == FRANK_PX_PAL8 || ln.fmt == FRANK_PX_PAL4);
    const bool dbl = !grille && ln.xscale == 2 && !((w->x | w->w | w->src_x) & 1);
    const uint32_t sh = dbl ? 1 : 0;   /* output pixels per built pixel, as a shift */
    if (!dbl && h_active > LINE_W) {   /* FRANK_VIDEO_MAX_W: no native lines that wide */
        line->pixels = border_line;
        return;
    }
    uint16_t *dst = lines[out_line & 3];
    const uint32_t total = h_active >> sh;
    uint32_t left = (uint32_t)(w->x < 0 ? 0 : w->x) >> sh;
    if (left > total) left = total;
    uint32_t n = (uint32_t)w->w >> sh;
    if (left + n > total) n = total - left;
    /* the scale across: xs output pixels a source pixel, or 3 for 2 (x1.5) */
    const bool x3_2 = ln.xscale == FRANK_XSCALE_3_2;
    const uint32_t xs = x3_2 ? 1 : ln.xscale;
    /* what the line has past src_x, in output pixels */
    const int32_t have = (x3_2 ? (int32_t)ln.w * 3 / 2 : (int32_t)ln.w * (int32_t)xs) - w->src_x;
    if (have <= 0) n = 0;
    else if ((uint32_t)have >> sh < n) n = (uint32_t)have >> sh;
    /* Every store is a word, two pixels (a 16-bit store costs the same bus
     * cycle as a 32-bit one, and a 1024-pixel line at x3 must build in well
     * under its 21 us at 54 MHz): the border runs, the pixels and the
     * dimming below. dst is word-aligned; left may be odd. */
    const uint32_t border = window.border & 0x0fff;
    fill_words(dst, 0, left, border);
    fill_words(dst, left + n, total, border);
    uint16_t *p = dst + left;
    /* The source is walked a pixel at a time and each pixel written reps
     * times (no division per output pixel). k is the first source pixel,
     * reps how many output pixels of it are still to come (the window may
     * start inside one), nxt the next pixel's. x1.5 is the pattern a, a, b
     * per two source pixels: reps alternates 2, 1. The doubled path (and x1)
     * writes one pixel per source pixel. The walk may fetch one pixel past
     * the line's last (never shown). */
    const uint32_t s0 = (uint32_t)w->src_x;
    uint32_t k, reps, nxt;
    if (x3_2) {
        k = s0 * 2 / 3;
        const uint32_t ph = s0 % 3;   /* 0: a, a | 1: a | 2: b */
        reps = ph == 0 ? 2 : 1;
        nxt = ph == 2 ? 2 : 1;
    } else if (dbl || xs == 1) {   /* dbl: one built pixel per source pixel, the DMA doubles */
        k = dbl ? s0 / 2 : s0;
        reps = nxt = 1;
    } else {                /* xs 3 or 4 (2 in an odd window) */
        k = s0 / xs;
        reps = xs - s0 % xs;
        nxt = xs;
    }
    const uint32_t step = x3_2 ? 3 : dbl ? 1 : xs;   /* output pixels per pattern (x1.5: per two source pixels) */
    /* scanlines: the colour dimmed as it is fetched (a pass over the built
     * line would cost as much again): half is c >> 1, 3/4 is that + c >> 2 */
    const bool dimmed = (ln.flags & (FRANK_LINE_DIM | FRANK_LINE_DIM2)) != 0;
    const uint32_t dim_q = ln.flags & FRANK_LINE_DIM2 ? 0 : 0x333;
#define DIMMED(c) (dimmed ? (((c) >> 1) & 0x777u) + (((c) >> 2) & dim_q) : (c))
    /* the next source pixel, once the current one's reps are out */
#define ADVANCE(c, FETCH)                                        \
    do {                                                         \
        if (--reps == 0) {                                       \
            k++;                                                 \
            c = FETCH(k);                                        \
            reps = nxt;                                          \
            if (x3_2) nxt = 3 - nxt;                             \
        }                                                        \
    } while (0)
    /* one output pixel, the slow way (the head and tail of a line) */
#define PUT1(c, FETCH) do { p[i++] = (uint16_t)c; ADVANCE(c, FETCH); } while (0)
    /* n output pixels at p from FETCH(k). Pixel by pixel up to a word
     * boundary that is also a source pixel's start (a pair's, at x3 and
     * x1.5), then the bulk with one fetch per source pixel and a word per
     * two output pixels (the Cortex-M33 spends most of a naive loop on its
     * branches), then pixel by pixel to the end. */
#define BUILD(FETCH)                                                        \
    do {                                                                    \
        uint32_t i = 0;                                                     \
        uint32_t c = FETCH(k);                                              \
        const bool pair = step == 3 || x3_2;                                \
        while (i < n && (reps != (x3_2 ? ((k & 1) ? 1u : 2u) : step) ||    \
                         ((uintptr_t)(p + i) & 2) || (pair && (k & 1))))   \
            PUT1(c, FETCH);                                                 \
        uint32_t *q = (uint32_t *)(p + i);                                  \
        if (step == 1) {                                                    \
            for (; i + 2 <= n; i += 2, k += 2) {                            \
                const uint32_t a = FETCH(k), b = FETCH(k + 1);              \
                *q++ = a | b << 16;                                         \
            }                                                               \
            c = FETCH(k);                                                   \
        } else if (step == 4) {                                             \
            for (; i + 4 <= n; i += 4, k++, q += 2) {                       \
                const uint32_t a = FETCH(k), aa = a | a << 16;              \
                q[0] = aa;                                                  \
                q[1] = aa;                                                  \
            }                                                               \
            c = FETCH(k);                                                   \
        } else if (step == 3 && !x3_2) {                                    \
            for (; i + 6 <= n; i += 6, k += 2, q += 3) {                    \
                const uint32_t a = FETCH(k), b = FETCH(k + 1);              \
                q[0] = a | a << 16;                                         \
                q[1] = a | b << 16;                                         \
                q[2] = b | b << 16;                                         \
            }                                                               \
            c = FETCH(k);                                                   \
        } else if (x3_2) {                                                  \
            for (; i + 6 <= n; i += 6, k += 4, q += 3) {                    \
                const uint32_t a = FETCH(k), b = FETCH(k + 1);              \
                const uint32_t e = FETCH(k + 2), d = FETCH(k + 3);          \
                q[0] = a | a << 16;                                         \
                q[1] = b | e << 16;                                         \
                q[2] = e | d << 16;                                         \
            }                                                               \
            c = FETCH(k);                                                   \
            reps = 2;                                                       \
            nxt = 1;                                                        \
        } else {   /* step 2 in an odd window */                            \
            for (; i + 2 <= n; i += 2, k++) {                               \
                const uint32_t a = FETCH(k);                                \
                *q++ = a | a << 16;                                         \
            }                                                               \
            c = FETCH(k);                                                   \
        }                                                                   \
        while (i < n) PUT1(c, FETCH);                                       \
    } while (0)
    /* The CRT grille (pal_odd): every output pixel from the palette of its
     * column mod 4 (from the active area's left edge), so no DMA doubling.
     * x2 from an even column and source pixel: a word a pixel; else pixel
     * by pixel. */
#define GRILLE(IDX)                                                                      \
    do {                                                                                 \
        const uint16_t *pal = ln.pal ? ln.pal : pal12, *odd = ln.pal_odd;                \
        const uint32_t np = ln.fmt == FRANK_PX_PAL4 ? 16 : 256;                          \
        const bool g4 = (ln.flags & FRANK_LINE_GRILLE4) != 0;                            \
        const uint16_t *tp[4] = {pal, odd, g4 ? odd + np : pal, g4 ? odd + 2 * np : odd}; \
        const uint16_t *tq[4] = {tp[left & 3], tp[(left + 1) & 3], tp[(left + 2) & 3],   \
                                 tp[(left + 3) & 3]};                                    \
        uint32_t i = 0;                                                                  \
        if (xs == 2 && !x3_2 && reps == 2 && !(left & 1)) {                              \
            uint32_t *q = (uint32_t *)p;                                                 \
            for (; i + 4 <= n; i += 4, k += 2, q += 2) {                                 \
                const uint32_t a = IDX(k), b = IDX(k + 1);                               \
                q[0] = DIMMED((uint32_t)tq[0][a]) | DIMMED((uint32_t)tq[1][a]) << 16;    \
                q[1] = DIMMED((uint32_t)tq[2][b]) | DIMMED((uint32_t)tq[3][b]) << 16;    \
            }                                                                            \
        }                                                                                \
        uint32_t ix = IDX(k);                                                            \
        for (; i < n; i++) {                                                             \
            p[i] = (uint16_t)DIMMED((uint32_t)tq[i & 3][ix]);                            \
            if (--reps == 0) {                                                           \
                k++;                                                                     \
                ix = IDX(k);                                                             \
                reps = nxt;                                                              \
                if (x3_2) nxt = 3 - nxt;                                                 \
            }                                                                            \
        }                                                                                \
    } while (0)
    switch (ln.fmt) {
    case FRANK_PX_PAL8: {
        const uint8_t *src = ln.px;
#define IDX_PAL8(k) ((uint32_t)src[k])
        if (grille) {
            GRILLE(IDX_PAL8);
            break;
        }
        const uint16_t *pal = ln.pal ? ln.pal : pal12;
#define FETCH_PAL8(k) DIMMED((uint32_t)pal[src[k]])
        BUILD(FETCH_PAL8);
        break;
    }
    case FRANK_PX_PAL4: {
        const uint8_t *src = ln.px;
#define IDX_PAL4(k) ((uint32_t)(src[(k) >> 1] >> (((k) & 1) ? 0 : 4)) & 15u)
        if (grille) {
            GRILLE(IDX_PAL4);
            break;
        }
        const uint16_t *pal = ln.pal ? ln.pal : pal12;
#define FETCH_PAL4(k) DIMMED((uint32_t)pal[IDX_PAL4(k)])
        BUILD(FETCH_PAL4);
        break;
    }
    case FRANK_PX_RGB444: {
        const uint16_t *src = ln.px;
#define FETCH_444(k) DIMMED((uint32_t)src[k])
        BUILD(FETCH_444);
        break;
    }
    case FRANK_PX_RGB555: {   /* BGR555 (R in bits 4:0) to 0x0RGB */
        const uint16_t *src = ln.px;
#define FETCH_555(k) DIMMED(((src[k] >> 1) & 0xfu) << 8 | ((src[k] >> 6) & 0xfu) << 4 | ((src[k] >> 11) & 0xfu))
        BUILD(FETCH_555);
        break;
    }
    default:
        fill_words(dst, left, left + n, border);
        break;
    }
#undef BUILD
#undef GRILLE
#undef PUT1
#undef ADVANCE
#undef DIMMED
    line->pixels = dst;
    line->mode = dbl ? PSXV_LINE_DOUBLE : PSXV_LINE_NATIVE;
    last = ln;
    last_line = out_line;
    last_row = row;
    last_px = dst;
    last_mode = line->mode;
    const uint32_t dt = timer_hw->timerawl - t0;
    if (dt > build_max_us) build_max_us = dt;
}

/* the builder in (and the HSTX in 12-bit colour) for good */
static void engage_builder(void) {
    if (builder) return;
    builder = true;
    fill_border();
    psxv_set_pixel_format(PSXV_FMT_RGB444);
    psxv_set_line_callback(on_line_built);
}

static void __not_in_flash_func(on_vsync)(void) {
    if (mode_want >= 0) {
        hires = mode_want == 1;
        pairs = mode_want == 2;
        mode_want = -1;
    }
#if FRANK_VIDEO_HAS_CRT
    if (crt_pending) {   /* new tables, or the mode: the whole frame one way */
        crt_shown = crt_pending;
        crt_mode = crt_mode_next;
        crt_pending = NULL;
    }
#endif
    /* (volatile: a plain loop becomes a call to memcpy, which is in flash) */
    if (pal_pending) {
        for (int i = 0; i < 256; i++) {
            ((volatile uint16_t *)pal16)[i] = pal16_next[i];
            ((volatile uint16_t *)pal12)[i] = pal12_next[i];
        }
        pal_pending = false;
    }
#if FRANK_VIDEO_PAIRS
    if (pair_pending) {
        for (int i = 0; i < 256; i++) ((volatile uint32_t *)pair32)[i] = pair32_next[i];
        pair_pending = false;
    }
#endif
    if (win_pending) {
        const uint16_t old = window.border;
        window = window_next;
        if (window.border != old) fill_border();
        win_pending = false;
    }
    if (vsync_fn) vsync_fn();
}

static void __not_in_flash_func(audio_src)(uint32_t frames[4]) {
    for (int i = 0; i < 4; i++) frames[i] = ring_take();
}

extern volatile uint32_t psxv_late, psxv_fifo_low, psxv_resyncs;
/* "~C video~": a dropout on the sink is a resync here (a line IRQ serviced
 * too late broke the ping-pong; rebuilt from the next frame) */
static void cmd_video(const char *args) {
    (void)args;
    const frank_timing_t *t = &cur_timing;
    extern volatile uint32_t psxv_irq_max_us;
    printf("video: hstx %s (%ux%u, %u lines, %lu.%03lu Hz), frame %lu, late IRQs %lu, FIFO found empty %lu, resyncs %lu, line IRQ %lu us at most (the build %lu)\n",
           frank_mode_name(cur_mode_id), t->h_active, t->v_active, frank_timing_v_total(t),
           (unsigned long)frank_timing_refresh_mhz(t) / 1000, (unsigned long)frank_timing_refresh_mhz(t) % 1000,
           (unsigned long)psxv_frame_count, (unsigned long)psxv_late, (unsigned long)psxv_fifo_low,
           (unsigned long)psxv_resyncs, (unsigned long)psxv_irq_max_us, (unsigned long)build_max_us);
    psxv_irq_max_us = 0;
    build_max_us = 0;
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the HDMI counters: frames, late line IRQs, empty FIFO, resyncs");
    psxv_init();
    psxv_set_mode(640, 480);
    cur_timing = *psxv_timing();
    window_whole(&window);
    psxv_set_line_callback(on_line);
    psxv_set_vsync_callback(on_vsync);
    psxv_set_audio_sample_rate(44100);
    hstx_di_queue_set_audio_source(audio_src);
    psxv_set_dvi_mode(true);   /* DVI until the sound goes to HDMI (frank_audio_init) */
}

void frank_video_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }

void frank_video_set_palette(const uint8_t *rgb, int stride) {
    while (pal_pending) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal16_next[i] = (uint16_t)((c[0] >> 3) | (c[1] >> 3) << 5 | (c[2] >> 3) << 10);   /* BGR555 */
#if FRANK_VIDEO_HAS_CRT
        crt_rgb[i][0] = c[0], crt_rgb[i][1] = c[1], crt_rgb[i][2] = c[2];
#endif
        pal12_next[i] = (uint16_t)((c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4));    /* 0x0RGB */
    }
    pal_pending = true;
#if FRANK_VIDEO_HAS_CRT
    if (crt_mode_next != FRANK_CRT_OFF) crt_build();   /* the same vblank takes both */
#endif
}

#if FRANK_VIDEO_PAIRS
void frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride) {
    /* never waits (it may be called in an interrupt on the video core, where
     * the vblank that takes a pending table cannot run): a newer table
     * replaces one not taken yet */
    pair_pending = false;
    for (int i = 0; i < 256; i++) {
        const uint8_t *a = rgb_a + i * stride, *b = rgb_b + i * stride;
        pair32_next[i] = (uint32_t)((a[0] >> 3) | (a[1] >> 3) << 5 | (a[2] >> 3) << 10) |
                         (uint32_t)((b[0] >> 3) | (b[1] >> 3) << 5 | (b[2] >> 3) << 10) << 16;   /* BGR555 */
    }
    pair_pending = true;
}
#endif

void frank_video_set_dvi(bool dvi) { psxv_set_dvi_mode(dvi || FRANK_VIDEO_DVI || dvi_forced); }
void frank_video_start(void) {
    started = true;
    psxv_start();
    video_running = true;
    clock_drive_started();
}
uint32_t frank_video_frame_count(void) { return psxv_frame_count; }
const char *frank_video_backend(void) { return "hstx"; }
static bool backend_mode(int w, int h) {
    return (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) ||
           (!FRANK_VIDEO_NO_HIRES && w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) ||
           (!FRANK_VIDEO_NO_HIRES && FRANK_VIDEO_PAIRS && w == FRANK_VIDEO_PAIRS_W && h == FRANK_VIDEO_PAIRS_H);
}

/* ---- the catalogue on HSTX: the hooks of the shared block below ---- */
#define BE_VB FRANK_VB_HSTX
static bool be_set_timing(const frank_timing_t *m) {
    if (m->h_active > 2 * LINE_W) return false;
    return psxv_set_timing(m);
}
static bool be_builder(void) { return builder; }
static void be_engage(void) { engage_builder(); }
static void be_window_applied(void) { fill_border(); }
static void be_set_aspect(bool wide) { psxv_set_aspect(wide ? 2 : 1); }
static bool be_audio_rate(uint32_t hz) {
    if (hz != 32000 && hz != 44100 && hz != 48000) return false;
    psxv_set_audio_sample_rate(hz);
    return true;
}
static uint32_t __not_in_flash_func(be_lines)(void) { return psxv_lines(); }
static uint32_t be_late(void) { return psxv_late; }
static uint32_t be_stalls(void) { return 0; }
static uint32_t be_build_us(void) { return 0; }   /* the line IRQ builds: not counted */
static uint32_t be_formats(void) {
    return 1u << FRANK_PX_PAL8 | 1u << FRANK_PX_PAL4 | 1u << FRANK_PX_RGB444 | 1u << FRANK_PX_RGB555;
}
static bool be_pump(void) { return false; }
static bool be_snap(bool on) {
    (void)on;
    return false;   /* the expander makes the characters: nothing to snap */
}
static void *be_spare(uint32_t size) {
    (void)size;
    return NULL;
}

#elif FRANK_VIDEO_HDMI_LUT
/* ================= PIO by lookup: hdmi_lut, lines of entry numbers ================= */
/* The lines are composed here, on the video core, LEAD ahead of the DMA
 * (hdmi_lut_pump from frank_video_pump): the blanking from the row, the
 * island's packet (the fixed ones in the back porch, the audio ones as the
 * samples come due, null else), then the picture through the line callback
 * and tmds_lut.h's encoder. What the firmware asks for while the output runs
 * (a palette, a window, the aspect, DVI, the rate, the snap) is taken at the
 * top of the next frame, by the builder; another row stops and restarts the
 * output from the pump. */
#define FRANK_VIDEO_IS_LUT 1
#define TL_FN static __attribute__((noinline, section(".time_critical.tmds_lut")))   /* the kernels in SRAM */
#include "hdmi_lut.h"
#include "hstx_packet.h"

extern uint16_t hstx_ter_c4[16];
extern uint8_t hstx_bch_table[256];

static tl_t tl;
static uint32_t tab_r[16][4], tab_gb[256][4];
#if TL_PAIRS
static uint32_t tab_mix[3][16][16][4];
#define TAB_MIX tab_mix
#else
#define TAB_MIX NULL
#endif
static uint32_t v_total, v_fp, v_sync_end, v_blank;   /* the row's lines */
static bool dvi_now, dvi_req, snap_on;
static volatile bool snap_pending, pk_pending;
static int avi_aspect;                                /* 0 none, 1 4:3, 2 16:9 */
static uint32_t audio_hz = 44100, spl_fp, audio_acc;  /* samples a line, 16.16 */
static uint32_t rate_code;   /* IEC 60958 bits 24-27 of audio_hz (build_packets: the line path stays in RAM) */
static uint32_t iec_frame;                            /* the IEC 60958 block: 0..191 */
static uint8_t audio_nib[32][3];
static uint32_t video_core = ~0u;
static frank_timing_t reconf_t;                       /* another row, for the pump */
static volatile bool reconf_pending;

static void build_tables(void) {
    tmds_build_tables(tab_r, tab_gb, snap_on);
#if TL_PAIRS
    tmds_build_mixed(tab_mix, snap_on);
#endif
}

/* ---- the packets that never change: NULL, ACR, AVI, VSI, AIF ---- */
static uint8_t bch(const uint8_t *p, int n) {
    uint8_t v = hstx_bch_table[p[0]];
    for (int i = 1; i < n; i++) v = hstx_bch_table[p[i] ^ v];
    return v;
}

static void packet_fixed(int id, const hstx_packet_t *p) {
    uint8_t nib[32][3];
    for (int vs = 0; vs < 2; vs++) {
        tl_packet_nibbles(nib, p->header, p->subpacket, tl_sync(&tl, vs != 0));
        tl_packet_fixed(&tl, id, vs != 0, nib);
    }
}

static void build_packets(const frank_timing_t *tm) {
    hstx_packet_t p;
    hstx_packet_set_null(&p);
    packet_fixed(TL_PK_NULL, &p);
    /* ACR: CTS = f_TMDS x N / (128 fs), whole (frank_hdmi_acr moves N) */
    uint32_t n, cts;
    frank_hdmi_acr(tm->pixel_hz, audio_hz, &n, &cts);
    hstx_packet_set_acr(&p, n, cts);
    packet_fixed(TL_PK_ACR, &p);
    /* AVI: the row's VIC; 576p's 17 is 18 at 16:9 */
    uint8_t vic = tm->vic;
    if (vic == 17 && avi_aspect == 2) vic = 18;
    hstx_packet_set_avi_infoframe_aspect(&p, vic, 0, (uint8_t)avi_aspect);
    packet_fixed(TL_PK_AVI, &p);
    /* the HDMI vendor-specific InfoFrame: IEEE OUI 0x000C03, no 3D, no 4K */
    hstx_packet_init(&p);
    p.header[0] = 0x81;
    p.header[1] = 0x01;
    p.header[2] = 0x05;
    p.header[3] = bch(p.header, 3);
    p.subpacket[0][1] = 0x03;
    p.subpacket[0][2] = 0x0C;
    p.subpacket[0][0] = (uint8_t)(256u - ((0x81u + 0x01u + 0x05u + 0x03u + 0x0Cu) & 0xffu));
    for (int j = 0; j < 4; j++) p.subpacket[j][7] = bch(p.subpacket[j], 7);
    packet_fixed(TL_PK_VSI, &p);
    hstx_packet_set_audio_infoframe(&p, audio_hz, 2, 16);
    packet_fixed(TL_PK_AIF, &p);
    rate_code = frank_iec_rate_code(audio_hz);
    spl_fp = (uint32_t)((uint64_t)audio_hz * frank_timing_h_total(tm) * 65536u / tm->pixel_hz);
    audio_acc = 0;   /* a new rate or row: the credit of the old one is void */
}

/* an audio sample packet: four frames from the ring, 16 bits in 24, IEC
 * 60958 channel status (consumer, copy permitted, the rate, 16-bit words) */
static void __not_in_flash_func(audio_packet)(uint8_t nib[32][3], bool vsync) {
    uint8_t hdr[4], sp[4][8];
    uint32_t f = iec_frame;
    hdr[0] = 0x02;
    hdr[1] = 0x0F;   /* layout 0, four samples */
    uint32_t b = 0;
    for (int s = 0; s < 4; s++) {
        const uint32_t fr = ring_take();
        const uint32_t l = fr & 0xffffu, r = fr >> 16;
        if (f == 0) b |= 1u << s;
        const bool cs = f == 2 || (f >= 24 && f < 32 && ((rate_code >> (f - 24)) & 1)) || f == 33;
        uint8_t *d = sp[s];
        d[0] = 0;
        d[1] = (uint8_t)l;
        d[2] = (uint8_t)(l >> 8);
        d[3] = 0;
        d[4] = (uint8_t)r;
        d[5] = (uint8_t)(r >> 8);
        uint32_t pl = l ^ l >> 8, pr = r ^ r >> 8;   /* the 16-bit parities (no libgcc call from flash) */
        pl ^= pl >> 4; pl ^= pl >> 2; pl = (pl ^ pl >> 1) & 1;
        pr ^= pr >> 4; pr ^= pr >> 2; pr = (pr ^ pr >> 1) & 1;
        d[6] = (uint8_t)((pl << 3 | pr << 7) ^ (cs ? 0xCCu : 0u));
        d[7] = bch(d, 7);
        if (++f == 192) f = 0;
    }
    iec_frame = f;
    hdr[2] = (uint8_t)(b << 4);
    hdr[3] = bch(hdr, 3);
    tl_packet_nibbles(nib, hdr, sp, tl_sync(&tl, vsync));
}

/* ---- the builder ---- */
static void apply_window(const frank_window_t *w) {
    window = *w;
    tl_window(&tl, &window);
    tl_set_border(&tl, window.border);
}

/* the row into the hardware and the layout; the output stopped if it ran */
static bool apply_timing(const frank_timing_t *t) {
    if (!hdmi_lut_configure(t)) return false;
    v_total = frank_timing_v_total(t);
    v_fp = t->v_fp;
    v_sync_end = (uint32_t)t->v_fp + t->v_sync;
    v_blank = v_total - t->v_active;
    tl_layout(&tl, t);
    tl_fixed(&tl, t->hsync_neg != 0, t->vsync_neg != 0, hstx_ter_c4);
    return true;
}

/* line LEAD of a frame: the DMA is on line 0, the front porch, nothing of
 * the picture or the border on the wire */
static void __attribute__((noinline)) frame_top(void) {   /* once a frame: flash */
    if (pal_pending) {
        memcpy(pal12, pal12_next, sizeof pal12);
        pal_pending = false;
#if !TL_PER_LINE
        tl_reset(&tl);   /* the keys are indices into it */
#endif
    }
    if (win_pending) {
        apply_window(&window_next);
        win_pending = false;
    }
    if (snap_pending) {
        build_tables();
        tl_reset(&tl);
        tl_set_border(&tl, window.border);
        snap_pending = false;
    }
    if (pk_pending) {
        build_packets(&cur_timing);
        pk_pending = false;
    }
    dvi_now = dvi_req;
}

static void __not_in_flash_func(island)(uint16_t *it, uint32_t v, bool vsync, uint32_t slot) {
    int id = -1;
    if (v >= v_sync_end && v < v_blank) {   /* the back porch: the fixed packets */
        const uint32_t i = v - v_sync_end;
        if (i < 4) id = (int)i + 1;        /* ACR, AVI, VSI, AIF */
        else if ((i & 3) == 0) id = TL_PK_ACR;
    }
    audio_acc += spl_fp;
    if (id < 0 && audio_acc >= 4u << 16) {
        audio_acc -= 4u << 16;
        audio_packet(audio_nib, vsync);
        if (!dvi_now) tl_island_audio(&tl, it, (int)slot, audio_nib);
        return;
    }
    if (!dvi_now) tl_island_fixed(&tl, it, id < 0 ? TL_PK_NULL : id, vsync);
}

static void __not_in_flash_func(picture)(uint32_t l, uint32_t y, uint16_t *it, uint32_t slot) {
    static frank_line_t last;
    static uint32_t last_line = ~0u, last_row;
    const frank_window_t *w = &window;
    if (l == 0) last_line = ~0u;
    if ((int)y < w->y || (int)y >= w->y + w->h || !w->yscale) {
        tl_active_border(&tl, it, false);
        last_line = ~0u;
        return;
    }
    const uint32_t rel = y - (uint32_t)w->y;
    const uint32_t row = (uint32_t)w->src_y + rel / w->yscale, sub = rel % w->yscale;
    frank_line_t ln;
    ln.px = NULL;
    ln.pal = ln.pal_odd = NULL;
    ln.w = 0;
    ln.fmt = FRANK_PX_PAL8;
    ln.xscale = 2;
    ln.flags = 0;
    if (line_fn) line_fn(row, sub, &ln);
    else rows_as_lines(row, sub, &ln);
    if (!ln.px || !ln.w || !ln.xscale) {
        tl_active_border(&tl, it, false);
        last_line = ~0u;
        return;
    }
    /* a row's next output line, the same: the numbers of the line before
     * (its page outlives this line with four pages and more: HDMI_LUT_LEAD) */
    if (TL_PAGES >= 4 && l == last_line + 1 && row == last_row && ln.px == last.px && ln.pal == last.pal &&
        ln.pal_odd == last.pal_odd && ln.w == last.w && ln.fmt == last.fmt && ln.xscale == last.xscale &&
        ln.flags == last.flags) {
        const uint16_t *prev = hdmi_lut_items((slot + 3) & 3);
        memcpy(it + tl.L.blank, prev + tl.L.blank, (size_t)(tl.L.line - tl.L.blank) * 2);
        last_line = l;
        return;
    }
    tl_active_border(&tl, it, true);
    if (!tl_active(&tl, it, (int)(l % TL_PAGES), &ln, pal12)) tl_active_border(&tl, it, false);
    last = ln;
    last_line = l;
    last_row = row;
}

static void __not_in_flash_func(build_line)(uint32_t l, uint32_t v, uint16_t *it, uint32_t slot) {
    /* audio_acc runs across frames: a reset at line 0 threw away what it held
     * (up to four frames a frame: 956 of 960 at 50 Hz, 0.4 % under the ACR's
     * rate; the sink's FIFO ran dry every so often: a rare dropout) */
    if (v == HDMI_LUT_LEAD) frame_top();
    const bool vsync = v >= v_fp && v < v_sync_end;
    const bool active = v >= v_blank;
    tl_blank(&tl, it, vsync, active, dvi_now);
    island(it, v, vsync, slot);
    if (!active) tl_active_blank(&tl, it, vsync);
    else picture(l, v - v_blank, it, slot);
}

/* another row while the output runs: from the pump, on the video core */
static void do_reconf(void) {
    apply_timing(&reconf_t);
    frank_window_t whole;
    memset(&whole, 0, sizeof whole);
    whole.w = (int16_t)reconf_t.h_active;
    whole.h = (int16_t)reconf_t.v_active;
    whole.yscale = 2;
    apply_window(&whole);
    build_packets(&reconf_t);
    reconf_pending = false;
    if (started) hdmi_lut_start();
}

static void cmd_video(const char *args) {
    (void)args;
    const frank_timing_t *t = &cur_timing;
    /* the builds since the last print (the counters themselves run on: frank_video_build_us) */
    static uint32_t builds_seen, build_us_seen;
    const uint32_t builds = hdmi_lut_builds - builds_seen, build_us = hdmi_lut_build_us - build_us_seen;
    builds_seen += builds;
    build_us_seen += build_us;
    printf("video: lut %s (%ux%u, %u lines, %lu.%03lu Hz), frame %lu, late %lu, stalls %lu, line IRQ %lu us at most, the build %lu (%lu.%lu on average over %lu), pages %d%s%s\n",
           frank_mode_name(cur_mode_id), t->h_active, t->v_active, frank_timing_v_total(t),
           (unsigned long)frank_timing_refresh_mhz(t) / 1000, (unsigned long)frank_timing_refresh_mhz(t) % 1000,
           (unsigned long)hdmi_lut_frames, (unsigned long)hdmi_lut_late, (unsigned long)hdmi_lut_stalls,
           (unsigned long)hdmi_lut_irq_max_us, (unsigned long)hdmi_lut_build_max_us,
           (unsigned long)(builds ? build_us / builds : 0), (unsigned long)(builds ? build_us * 10 / builds % 10 : 0),
           (unsigned long)builds, TL_PAGES, TL_DIRECT ? ", direct" : "", TL_PAIRS ? ", pairs" : "");
    hdmi_lut_irq_max_us = 0;
    hdmi_lut_build_max_us = 0;
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the HDMI counters: frames, late lines, stalls, the line IRQ's and the build's time");
    catalogue_init(FRANK_VB_PIO_LUT);
    build_tables();
    tl_init(&tl, hdmi_lut_window, tab_r, tab_gb, TAB_MIX, hstx_ter_c4);
    hdmi_lut_init(build_line);
    if (!apply_timing(&cur_timing)) panic("frank-sdk video: the LUT cannot make %s here", frank_mode_name(cur_mode_id));
    apply_window(&window);
    build_packets(&cur_timing);
    dvi_req = dvi_now = FRANK_VIDEO_DVI;
}

void frank_video_set_vsync_callback(void (*fn)(void)) { hdmi_lut_set_vsync_callback(fn); }

void frank_video_set_palette(const uint8_t *rgb, int stride) {
    while (pal_pending) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        pal12_next[i] = (uint16_t)((c[0] >> 4) << 8 | (c[1] >> 4) << 4 | (c[2] >> 4));   /* 0x0RGB */
    }
    if (!started) {
        memcpy(pal12, pal12_next, sizeof pal12);
#if !TL_PER_LINE
        tl_reset(&tl);
#endif
        return;
    }
    pal_pending = true;
}

void frank_video_set_dvi(bool dvi) {
    dvi_req = dvi || FRANK_VIDEO_DVI || dvi_forced;
    if (!started) dvi_now = dvi_req;
}
void frank_video_start(void) {
    started = true;
    video_core = get_core_num();
    hdmi_lut_start();
    clock_drive_started();
}
uint32_t frank_video_frame_count(void) { return hdmi_lut_frames; }
const char *frank_video_backend(void) { return "lut"; }
static bool backend_mode(int w, int h) {
    if (!((w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) || (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H)))
        return false;
    frank_window_t ww;   /* the common mode's window: 640x480 at x1 or 320x240 at x2 */
    window_whole(&ww);
    ww.yscale = (uint8_t)(w == FRANK_VIDEO_HIRES_W ? 1 : 2);
    set_window_now(&ww);
    return true;
}

/* ---- the catalogue on the LUT: the hooks of the shared block below ---- */
#define BE_VB FRANK_VB_PIO_LUT
static bool be_set_timing(const frank_timing_t *m) {
    if (!hdmi_lut_can(m)) return false;
    if (!started) {
        if (!apply_timing(m)) return false;
        build_packets(m);
        return true;
    }
    reconf_t = *m;
    if (video_core == get_core_num()) {
        do_reconf();
        return true;
    }
    reconf_pending = true;
    const absolute_time_t until = make_timeout_time_ms(100);
    while (reconf_pending && !time_reached(until)) tight_loop_contents();
    return true;   /* the pump takes it; a stopped video core cannot be helped here */
}
static bool be_builder(void) { return true; }
static void be_engage(void) {}
static void be_window_applied(void) {
    tl_window(&tl, &window);
    tl_set_border(&tl, window.border);
}
static void be_set_aspect(bool wide) {
    avi_aspect = wide ? 2 : 1;
    if (started) pk_pending = true;
    else build_packets(&cur_timing);
}
static bool be_audio_rate(uint32_t hz) {
    if (hz != 32000 && hz != 44100 && hz != 48000) return false;
    audio_hz = hz;
    if (started) pk_pending = true;
    else build_packets(&cur_timing);
    return true;
}
static uint32_t __not_in_flash_func(be_lines)(void) { return hdmi_lut_lines() + cur_timing.v_active; }
static uint32_t be_late(void) { return hdmi_lut_late; }
static uint32_t be_stalls(void) { return hdmi_lut_stalls; }
static uint32_t be_build_us(void) { return hdmi_lut_build_us; }
static uint32_t be_formats(void) { return TL_FORMATS; }
static bool __not_in_flash_func(be_pump)(void) {
    if (reconf_pending) do_reconf();
    return hdmi_lut_pump();
}
static bool be_snap(bool on) {
    if (on == snap_on) return true;
    snap_on = on;
    if (started) snap_pending = true;
    else {
        build_tables();
        tl_reset(&tl);
        tl_set_border(&tl, window.border);
    }
    return true;
}
static void *be_spare(uint32_t size) { return hdmi_lut_spare(size); }

#elif FRANK_VIDEO_HDMI_BACKEND_PIO || FRANK_VIDEO_USE_PIO
/* ================= PIO: hdmi_pio, 320 8-bit pixels doubled ================= */
#include "hdmi_pio.h"

static const uint8_t *__not_in_flash_func(on_row)(uint32_t row) {
    return row_fn && row < (uint32_t)mode_h ? row_fn(row) : NULL;
}

/* hdmi_pio takes one frame a packet (a quarter of the rate) and interpolates
 * up to four: the mean of four of the ring's */
static uint32_t __not_in_flash_func(audio_src)(void) {
    int32_t l = 0, r = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t f = ring_take();
        l += (int16_t)(f & 0xFFFF);
        r += (int16_t)(f >> 16);
    }
    return (uint16_t)(l / 4) | (uint32_t)(uint16_t)(r / 4) << 16;
}

static void cmd_video(const char *args) {
    (void)args;
#if PICO_RP2040
    printf("video: pio %dx%d, %lu frames, %lu FIFO stalls, line IRQ %lu us at most (%lu us all told)\n", mode_w, mode_h,
           (unsigned long)psxv_frame_count, (unsigned long)psxv_fifo_stalls,
           (unsigned long)psxv_irq_max_us, (unsigned long)psxv_irq_us);
#else
    printf("video: pio %dx%d, %lu frames, line IRQ %lu us at most (%lu us all told)\n", mode_w, mode_h,
           (unsigned long)psxv_frame_count, (unsigned long)psxv_irq_max_us, (unsigned long)psxv_irq_us);
#endif
}

void frank_video_init(void) {
    catalogue_init(FRANK_VB_PIO);
    psxv_init();
    hdmi_pio_set_row_callback(on_row);
    hdmi_pio_set_audio_source(audio_src);
    hdmi_pio_set_dvi(true);    /* DVI until the sound goes to HDMI (frank_audio_init) */
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the HDMI counters: frames, the line IRQ's time");
}

void frank_video_set_vsync_callback(void (*fn)(void)) { psxv_set_vsync_callback(fn); }

void frank_video_set_palette(const uint8_t *rgb, int stride) {
    hdmi_pio_load_palette(rgb, stride);
    hdmi_pio_show_palette();
}

#if FRANK_VIDEO_PAIRS
#define FRANK_VIDEO_HAS_PAIRS 1
void frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride) {
    hdmi_pio_load_pairs(rgb_a, rgb_b, stride);   /* (never waits) */
    hdmi_pio_show_palette();
}
#endif

void frank_video_set_dvi(bool dvi) { hdmi_pio_set_dvi(dvi || FRANK_VIDEO_DVI || dvi_forced); }
void frank_video_start(void) {
    psxv_start();
    clock_drive_started();
}
uint32_t frank_video_frame_count(void) { return psxv_frame_count; }
const char *frank_video_backend(void) { return "pio"; }
static bool backend_mode(int w, int h) {
    if (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) return hdmi_pio_set_hires(false), true;
    if (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) return hdmi_pio_set_hires(true);
#if FRANK_VIDEO_PAIRS
    if (w == FRANK_VIDEO_PAIRS_W && h == FRANK_VIDEO_PAIRS_H) return hdmi_pio_set_pairs(true), true;
#endif
    return false;
}

#else
#error "frank-sdk video: the board has no HDMI back-end (boards/*.yaml video.hdmi.backend)"
#endif

#ifndef FRANK_VIDEO_HAS_CRT
/* the CRT look is HSTX's, in a FRANK_VIDEO_CRT=1 build */
bool frank_video_set_crt(int mode, int strength) {
    (void)strength;
    return mode == FRANK_CRT_OFF;
}
#endif

#ifndef FRANK_VIDEO_HAS_PAIRS
/* VGA, composite, murm, or FRANK_VIDEO_PAIRS off: no pairs mode
 * (frank_video_set_mode refuses it) */
void frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride) {
    (void)rgb_a, (void)rgb_b, (void)stride;
}
#endif

extern void frank_audio_dvi_forced(void) __attribute__((weak));   /* frank_audio, when linked */

void frank_video_force_dvi(void) {
    dvi_forced = true;
    frank_video_set_dvi(true);
    if (frank_audio_dvi_forced) frank_audio_dvi_forced();   /* the sound off HDMI */
}
bool frank_video_dvi_forced(void) { return dvi_forced || FRANK_VIDEO_DVI; }

#if FRANK_VIDEO_LINES
/* ---- the catalogue on the back-ends that take lines: HSTX and the LUT,
 * through their be_* hooks above ---- */
static void set_window_now(const frank_window_t *w) {
    window_next = *w;
    if (window_next.yscale == 0) window_next.yscale = 1;
    if (!started) {
        window = window_next;
        be_window_applied();
        return;
    }
    win_pending = true;
    /* taken at the next vertical blank; an output that has stopped (a mode
     * the line IRQ cannot keep up with) must not hang the caller */
    const absolute_time_t until = make_timeout_time_ms(100);
    while (win_pending && !time_reached(until)) tight_loop_contents();
    if (win_pending) {
        window = window_next;
        be_window_applied();
        win_pending = false;
    }
}

static bool set_timing(const frank_timing_t *t, int id) {
    frank_timing_t m = *t;
    if (fit_ns) frank_timing_fit(&m, fit_ns);   /* the 50 and 75 Hz rows; the rest unchanged */
    if (!be_set_timing(&m)) return false;
    base_timing = *t;
    cur_timing = m;
    cur_mode_id = id;
    frank_window_t whole;
    window_whole(&whole);
    if (id != FRANK_MODE_640x480_60 || be_builder()) {
        be_engage();
        /* straight in: the output restarts from a blank frame top */
        window = window_next = whole;
        win_pending = false;
        be_window_applied();
    } else {
        window = window_next = whole;
    }
    return true;
}

bool frank_video_select_mode(int m) {
    frank_timing_t t;
    if (!frank_video_timing(m, BE_VB, sys_mhz(), &t)) return false;
    return set_timing(&t, m);
}
bool frank_video_set_timing(const frank_timing_t *t) { return t && set_timing(t, FRANK_MODE_NONE); }
void frank_video_fit_frame(uint32_t frame_ns) {
    fit_ns = frame_ns;
    if ((cur_timing.hz == 50 || cur_timing.hz == 75) && cur_timing.v_active) {
        frank_timing_t m = base_timing;
        if (frame_ns) frank_timing_fit(&m, frame_ns);
        if (memcmp(&m, &cur_timing, sizeof m) != 0 && be_set_timing(&m)) cur_timing = m;
    }
}
void frank_video_set_aspect_16_9(bool wide) { be_set_aspect(wide); }
void frank_video_set_window(const frank_window_t *w) {
    frank_window_t whole;
    if (!w) {
        window_whole(&whole);
        w = &whole;
    }
    be_engage();
    set_window_now(w);
}
uint32_t frank_video_formats(void) { return be_formats(); }
bool frank_video_set_line_callback(frank_video_line_fn fn) {
    line_fn = fn;
    be_engage();
    return true;
}
uint32_t __not_in_flash_func(frank_video_lines)(void) { return be_lines() - (uint32_t)window.y; }
uint32_t frank_video_late_lines(void) { return be_late(); }
uint32_t frank_video_stalled_lines(void) { return be_stalls(); }
uint32_t frank_video_build_us(void) { return be_build_us(); }
bool frank_hdmi_audio_rate(uint32_t hz) { return be_audio_rate(hz); }
bool __not_in_flash_func(frank_video_pump)(void) { return be_pump(); }
bool frank_video_set_colour_snap(bool on) { return be_snap(on); }
void *frank_video_spare(uint32_t size) { return be_spare(size); }
int frank_video_vb(void) { return BE_VB; }

#else
/* ---- the catalogue on the fixed-timing back-ends: their rows, no lines ----
 * (640x480 60 Hz, or the TV outputs' PAL / NTSC: 320x240 and 640x480 from
 * frank_video_set_mode are pictures on that timing, not rows of their own) */
int frank_video_vb(void) {
#if FRANK_VIDEO_HDMI_PIO_OUT
    return FRANK_VB_PIO;
#elif FRANK_VIDEO_OUT_COMPOSITE
    return FRANK_VB_SOFTTV;
#elif FRANK_VIDEO_OUT_TV
    return FRANK_VB_TV;
#elif FRANK_VIDEO_OUT_VGA
    return FRANK_VB_VGA_HSTX;   /* DispHSTX: 640x480 60 Hz only, 320x240 or 640x480 on it */
#else
    return FRANK_VB_PIO;   /* murm: hdmi_pio's scheme, DVI only */
#endif
}
#if FRANK_VIDEO_OUT_COMPOSITE || FRANK_VIDEO_OUT_TV
/* their two rows: the standard, before start */
bool frank_video_select_mode(int m) {
    if (m != FRANK_MODE_TV_PAL && m != FRANK_MODE_TV_NTSC) return false;
    if (m != cur_mode_id) frank_video_set_composite_pal(m == FRANK_MODE_TV_PAL);
    return m == cur_mode_id;
}
uint32_t frank_video_formats(void) { return 1u << FRANK_PX_PAL8; }
bool frank_video_set_line_callback(frank_video_line_fn fn) {
    tv_line_fn = fn;
#if FRANK_VIDEO_OUT_COMPOSITE
    graphics_set_row_callback(fn || row_fn ? tv_row : NULL);
#endif
    return true;
}
#else
bool frank_video_select_mode(int m) { return m == FRANK_MODE_640x480_60; }
uint32_t frank_video_formats(void) { return 0; }
bool frank_video_set_line_callback(frank_video_line_fn fn) {
    (void)fn;
    return false;
}
#endif
bool frank_video_set_timing(const frank_timing_t *t) {
    (void)t;
    return false;
}
void frank_video_fit_frame(uint32_t frame_ns) { fit_ns = frame_ns; }
void frank_video_set_aspect_16_9(bool wide) { (void)wide; }
void frank_video_set_window(const frank_window_t *w) { (void)w; }
uint32_t frank_video_lines(void) { return frank_video_frame_count() * frank_video_frame_lines(); }
uint32_t frank_video_late_lines(void) { return 0; }
uint32_t frank_video_stalled_lines(void) { return 0; }
uint32_t frank_video_build_us(void) { return 0; }
bool frank_hdmi_audio_rate(uint32_t hz) {
#if FRANK_VIDEO_HDMI_PIO_OUT
    return hdmi_pio_set_audio_rate(hz);
#else
    (void)hz;
    return false;   /* no sound over this output */
#endif
}
bool frank_video_pump(void) { return false; }   /* the line IRQ builds */
bool frank_video_set_colour_snap(bool on) {
    (void)on;
    return false;
}
void *frank_video_spare(uint32_t size) {
    (void)size;
    return NULL;
}
#endif

int frank_video_mode(void) { return cur_mode_id; }
const frank_timing_t *frank_video_cur_timing(void) { return &cur_timing; }
const frank_window_t *frank_video_cur_window(void) { return &window; }
uint32_t __not_in_flash_func(frank_video_frame_lines)(void) {
    const frank_timing_t *t = &cur_timing;
    const uint32_t vt = frank_timing_v_total(t), ht = frank_timing_h_total(t);
    if (t->hz == 50 || !t->pixel_hz || !ht) return vt ? vt : 1;
    return t->pixel_hz / (ht * 50u);   /* the 20 ms of a PAL frame, in this mode's lines */
}

bool frank_video_set_mode(int w, int h) {
    if (!backend_mode(w, h)) return false;
    mode_w = w;
    mode_h = h;
#if FRANK_VIDEO_DEFERRED_MODE
    video_mode_apply(w == FRANK_VIDEO_HIRES_W, w == FRANK_VIDEO_PAIRS_W && h == FRANK_VIDEO_PAIRS_H);
#else
    hires = w == FRANK_VIDEO_HIRES_W;
    pairs = w == FRANK_VIDEO_PAIRS_W && h == FRANK_VIDEO_PAIRS_H;
#endif
    return true;
}

int frank_video_width(void) { return mode_w; }
int frank_video_height(void) { return mode_h; }

void frank_video_set_row_callback(frank_video_row_fn fn) {
    row_fn = fn;
#if FRANK_VIDEO_OUT_COMPOSITE
    graphics_set_row_callback(fn || tv_line_fn ? tv_row : NULL);
#endif
}

void frank_video_set_framebuffer(const uint8_t *fb) {
    fb_ptr = fb;
#if FRANK_VIDEO_OUT_COMPOSITE
    graphics_set_row_callback(NULL);
    graphics_set_buffer((uint8_t *)fb, FRANK_VIDEO_W, FRANK_VIDEO_H);
#else
    row_fn = fb_row;
#endif
}

#if !FRANK_VIDEO_OUT_COMPOSITE && !FRANK_VIDEO_OUT_TV
void frank_video_set_composite_pal(bool pal) { (void)pal; }
#endif
#if !FRANK_VIDEO_OUT_TFT
void frank_video_tft_brightness(int level) { (void)level; }
void frank_video_tft_panel(uint8_t madctl, bool invert) { (void)madctl, (void)invert; }
#endif

#if !(FRANK_VIDEO_OUT_VGA && FRANK_VIDEO_VGA_SCAN)
bool frank_video_set_vga_colour(int mode) {
    (void)mode;
    return false;
}
int frank_video_vga_colour(void) { return -1; }
void frank_video_set_vga_pwm_phase(int n) { (void)n; }
#endif

/* the output of a fixed build (FRANK_VIDEO_OUT=auto: frank_video_auto.c's) */
int frank_video_output(void) {
#if FRANK_VIDEO_OUT_VGA
    return FRANK_VIDEO_OUTPUT_VGA;
#elif FRANK_VIDEO_OUT_COMPOSITE
    return FRANK_VIDEO_OUTPUT_COMPOSITE;
#elif FRANK_VIDEO_OUT_TV
    return FRANK_VIDEO_OUTPUT_TV;
#elif FRANK_VIDEO_OUT_TFT
    return FRANK_VIDEO_OUTPUT_TFT;
#else
    return FRANK_VIDEO_OUTPUT_HDMI;
#endif
}
int frank_video_probe(void) { return frank_video_output(); }
bool frank_video_select_output(int output) { return output == frank_video_output(); }

/* ---- the HDMI clock pair's drive (pico-speccy's hdmi_set_clock_drive) ---- */
#ifndef FRANK_HDMI_SOFT_CLK
#define FRANK_HDMI_SOFT_CLK 0
#endif
#if defined(FRANK_VIDEO_HDMI_CLK) && !FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_OUT_COMPOSITE && !FRANK_VIDEO_OUT_TV && \
    !FRANK_VIDEO_OUT_TFT
#define FRANK_VIDEO_HDMI_OUT 1
#include "hardware/gpio.h"
#else
#define FRANK_VIDEO_HDMI_OUT 0
#endif
static bool clk_soft = FRANK_HDMI_SOFT_CLK, clk_set = FRANK_HDMI_SOFT_CLK, clk_pins;
static void __attribute__((unused)) clock_drive_apply(void) {
#if FRANK_VIDEO_HDMI_OUT
    for (unsigned i = 0; i < 2; i++) {
        gpio_set_drive_strength(FRANK_VIDEO_HDMI_CLK + i, clk_soft ? GPIO_DRIVE_STRENGTH_8MA : GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(FRANK_VIDEO_HDMI_CLK + i, clk_soft ? GPIO_SLEW_RATE_SLOW : GPIO_SLEW_RATE_FAST);
    }
#endif
}
static void __attribute__((unused)) clock_drive_started(void) {
    clk_pins = true;
    if (clk_set) clock_drive_apply();   /* else the back-end's own pads stand */
}
void frank_video_set_clock_drive(bool soft) {
    clk_soft = soft;
    clk_set = true;
    if (clk_pins) clock_drive_apply();
}

void __attribute__((noreturn)) __not_in_flash_func(frank_video_run)(void (*idle)(void)) {
#if FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_VGA_SCAN
    vga_start(idle);   /* DispHSTX on this core, idle between its interrupts */
#else
    frank_video_start();
#endif
    for (;;) {
        if (frank_video_pump()) continue;   /* the LUT: a line built, ahead of the beam */
        if (idle) idle();
        else tight_loop_contents();
    }
}
