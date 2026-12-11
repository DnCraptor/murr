/*
 * frank-sdk — the common 320x240 8-bit HDMI mode over either back-end, and
 * 640x480 8-bit (frank_video_set_mode) on HDMI; on HSTX also the catalogue
 * of modes, the window and lines in the firmware's own format (the line
 * builder, below the HSTX section).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/video.h"

#include <stdio.h>
#include <string.h>

#include "pico.h"
#include "pico/time.h"
#include "hardware/structs/timer.h"
#include "hardware/sync.h"

#ifndef FRANK_VIDEO_DVI
#define FRANK_VIDEO_DVI 0   /* cmake -DFRANK_HDMI_DVI=ON: the HDMI driver, DVI for good */
#endif

/* frank_video_force_dvi: DVI for the rest of this boot */
static bool dvi_forced;

/* ---- the audio ring: one writer (the firmware), one reader (the line IRQ) ---- */
/* not with murm (DVI only): no frank_hdmi_audio_*, so frank_audio has no HDMI */
#if !FRANK_VIDEO_HDMI_MURM

/* frank_audio's ring storage when it is linked (one output plays at a time),
 * else this one */
uint32_t frank_audio_ring_mem[FRANK_HDMI_AUDIO_RING] __attribute__((weak));
#define ring frank_audio_ring_mem
static volatile uint32_t ring_w, ring_r;

/* in SRAM: a firmware's mixer calls them from its loop on the video core */
uint32_t __not_in_flash_func(frank_hdmi_audio_consumed)(void) { return ring_r; }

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
    if (r == ring_w) return 0;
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
    w->yscale = 2;
}

/* the single-mode back-ends: their one row from the catalogue, so that
 * frank_video_cur_timing() and frame_lines() answer there too */
static void __attribute__((unused)) catalogue_init(int vb) {   /* not on HSTX */
    if (!frank_video_timing(FRANK_MODE_640x480_60, vb, FRANK_CPU_MHZ, &cur_timing))
        frank_video_timing(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 252, &cur_timing);   /* the VESA row */
    window_whole(&window);
}

#if FRANK_VIDEO_OUT_VGA && FRANK_VIDEO_VGA_PIO
/* ================= VGA through PIO: drivers/video/vga_pio, any pin base ================= */
#include "vga_pio.h"
#include "hardware/pio.h"
static void (*vsync_fn)(void);
static const uint8_t *__not_in_flash_func(on_row)(uint32_t row) {
    return row_fn && row < (uint32_t)mode_h ? row_fn(row) : NULL;
}
static void __not_in_flash_func(on_vsync)(void) {
    if (vsync_fn) vsync_fn();
}
static void cmd_video(const char *args) {
    (void)args;
    printf("video: vga (pio) %dx%d, %lu frames, %lu FIFO stalls, line IRQ %lu us at most\n", mode_w, mode_h,
           (unsigned long)vga_pio_frame_count, (unsigned long)vga_pio_stalls, (unsigned long)vga_pio_irq_max_us);
    vga_pio_irq_max_us = 0;
}
void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the VGA counters: frames");
    catalogue_init(FRANK_VB_VGA_PIO);
    vga_pio_init(PIO_INSTANCE(FRANK_PIO_VIDEO), FRANK_VIDEO_VGA_BASE);
    vga_pio_set_row_callback(on_row);
    vga_pio_set_vsync_callback(on_vsync);
}
void frank_video_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }
void frank_video_set_palette(const uint8_t *rgb, int stride) { vga_pio_set_palette(rgb, stride); }
void frank_video_set_dvi(bool dvi) { (void)dvi; }
void frank_video_start(void) { vga_pio_start(); }
uint32_t frank_video_frame_count(void) { return vga_pio_frame_count; }
const char *frank_video_backend(void) { return "vga"; }
static bool backend_mode(int w, int h) {
    if (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) return vga_pio_set_hires(false), true;
    if (w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) return vga_pio_set_hires(true), true;
    return false;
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
/* rows up to 480: 640x480 is interlaced, each field the half of them
 * (tv-software.c tv_hires) */
static const uint8_t *__not_in_flash_func(on_row)(uint32_t row) {
    return row_fn && row < FRANK_VIDEO_HIRES_H ? row_fn(row) : NULL;
}
static void apply_palette(void) {
    for (int i = 0; i < 256; i++)
        graphics_set_palette((uint8_t)i, (uint32_t)pal_rgb[i * 3] << 16 | (uint32_t)pal_rgb[i * 3 + 1] << 8 | pal_rgb[i * 3 + 2]);
}
/* the catalogue has no composite row: 320x240 in a 312 (PAL) or 262 (NTSC)
 * line field at the TV's rate, so that frame_lines() paces by the field */
static void tv_timing(void) {
    memset(&cur_timing, 0, sizeof cur_timing);
    cur_timing.h_active = FRANK_VIDEO_W;
    cur_timing.v_active = FRANK_VIDEO_H;
    cur_timing.v_bp = (uint16_t)((tv_pal ? 312 : 262) - FRANK_VIDEO_H);
    cur_timing.hz = tv_pal ? 50 : 60;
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
void frank_video_start(void) { hdmi_murm_start(); }
uint32_t frank_video_frame_count(void) { return hdmi_murm_frame_count; }
const char *frank_video_backend(void) { return "murm"; }
static bool backend_mode(int w, int h) { return w == FRANK_VIDEO_W && h == FRANK_VIDEO_H; }

/* the back-end: the board's (boards/<id>.yaml video.hdmi.backend), or PIO on an
 * HSTX board when the build asks (cmake -DFRANK_HDMI_BACKEND=pio) */
#elif FRANK_VIDEO_HDMI_BACKEND_HSTX && !FRANK_VIDEO_USE_PIO
/* ================= HSTX: psx_video, 320 BGR555 pixels doubled ================= */
#define FRANK_VIDEO_IS_HSTX 1
#include "hstx_data_island_queue.h"
#include "psx_video.h"
#include "hardware/clocks.h"

static uint16_t pal16[256];
static uint16_t pal16_next[256];
static volatile bool pal_pending;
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

bool frank_video_set_crt(int mode, int strength) {
    if (mode < FRANK_CRT_OFF || mode > FRANK_CRT_GRILLE) return false;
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
static frank_video_line_fn line_fn;
static bool builder, started;
static volatile uint32_t build_max_us;   /* the longest line build (~C video~) */
static uint16_t pal12[256], pal12_next[256];
static uint16_t border_line[LINE_W] __attribute__((aligned(4)));
static frank_window_t window_next;
static volatile bool win_pending;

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


/* the common mode's rows as lines: PAL8 on the frame palette, doubled or
 * (the hi-res mode) 1:1 */
static void __not_in_flash_func(rows_as_lines)(uint32_t row, uint32_t sub, frank_line_t *out) {
    (void)sub;
    out->px = row_fn && row < (uint32_t)mode_h ? row_fn(row) : NULL;
    out->w = (uint16_t)mode_w;
    out->fmt = FRANK_PX_PAL8;
    out->xscale = hires ? 1 : 2;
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
    if (out_line == last_line + 1 && row == last_row && ln.px == last.px && ln.pal == last.pal && ln.w == last.w &&
        ln.fmt == last.fmt && ln.xscale == last.xscale && ln.flags == last.flags) {
        line->pixels = last_px;
        line->mode = last_mode;
        last_line = out_line;
        return;
    }
    const uint32_t h_active = cur_timing.h_active;
    /* doubled lines in an even window go out as 16-bit DMA (half the pixels
     * to build, as the common mode); anything else pixel by pixel */
    const bool dbl = ln.xscale == 2 && !((w->x | w->w | w->src_x) & 1);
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
    switch (ln.fmt) {
    case FRANK_PX_PAL8: {
        const uint8_t *src = ln.px;
        const uint16_t *pal = ln.pal ? ln.pal : pal12;
#define FETCH_PAL8(k) DIMMED((uint32_t)pal[src[k]])
        BUILD(FETCH_PAL8);
        break;
    }
    case FRANK_PX_PAL4: {
        const uint8_t *src = ln.px;
        const uint16_t *pal = ln.pal ? ln.pal : pal12;
#define FETCH_PAL4(k) DIMMED((uint32_t)pal[(src[(k) >> 1] >> (((k) & 1) ? 0 : 4)) & 15])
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
}
uint32_t frank_video_frame_count(void) { return psxv_frame_count; }
const char *frank_video_backend(void) { return "hstx"; }
static bool backend_mode(int w, int h) {
    return (w == FRANK_VIDEO_W && h == FRANK_VIDEO_H) ||
           (!FRANK_VIDEO_NO_HIRES && w == FRANK_VIDEO_HIRES_W && h == FRANK_VIDEO_HIRES_H) ||
           (!FRANK_VIDEO_NO_HIRES && FRANK_VIDEO_PAIRS && w == FRANK_VIDEO_PAIRS_W && h == FRANK_VIDEO_PAIRS_H);
}

/* ---- the catalogue on HSTX ---- */
static frank_timing_t base_timing;   /* the row as asked for, before the fit */

static void set_window_now(const frank_window_t *w) {
    window_next = *w;
    if (window_next.yscale == 0) window_next.yscale = 1;
    if (!started) {
        window = window_next;
        fill_border();
        return;
    }
    win_pending = true;
    /* taken at the next vertical blank; an output that has stopped (a mode
     * the line IRQ cannot keep up with) must not hang the caller */
    const absolute_time_t until = make_timeout_time_ms(100);
    while (win_pending && !time_reached(until)) tight_loop_contents();
    if (win_pending) {
        window = window_next;
        fill_border();
        win_pending = false;
    }
}

static bool set_timing(const frank_timing_t *t, int id) {
    frank_timing_t m = *t;
    if (fit_ns) frank_timing_fit(&m, fit_ns);   /* the 50 and 75 Hz rows; the rest unchanged */
    if (m.h_active > 2 * LINE_W) return false;
    if (!psxv_set_timing(&m)) return false;
    base_timing = *t;
    cur_timing = m;
    cur_mode_id = id;
    frank_window_t whole;
    window_whole(&whole);
    if (id != FRANK_MODE_640x480_60 || builder) {
        engage_builder();
        /* straight in: the output restarts from a blank frame top */
        window = window_next = whole;
        win_pending = false;
        fill_border();
    } else {
        window = window_next = whole;
    }
    return true;
}

static unsigned sys_mhz(void) { return (clock_get_hz(clk_sys) + 500000u) / 1000000u; }

bool frank_video_select_mode(int m) {
    frank_timing_t t;
    if (!frank_video_timing(m, FRANK_VB_HSTX, sys_mhz(), &t)) return false;
    return set_timing(&t, m);
}
bool frank_video_set_timing(const frank_timing_t *t) { return t && set_timing(t, FRANK_MODE_NONE); }
void frank_video_fit_frame(uint32_t frame_ns) {
    fit_ns = frame_ns;
    if ((cur_timing.hz == 50 || cur_timing.hz == 75) && cur_timing.v_active) {
        frank_timing_t m = base_timing;
        if (frame_ns) frank_timing_fit(&m, frame_ns);
        if (memcmp(&m, &cur_timing, sizeof m) != 0 && psxv_set_timing(&m)) cur_timing = m;
    }
}
void frank_video_set_aspect_16_9(bool wide) { psxv_set_aspect(wide ? 2 : 1); }
void frank_video_set_window(const frank_window_t *w) {
    frank_window_t whole;
    if (!w) {
        window_whole(&whole);
        w = &whole;
    }
    engage_builder();
    set_window_now(w);
}
uint32_t frank_video_formats(void) {
    return 1u << FRANK_PX_PAL8 | 1u << FRANK_PX_PAL4 | 1u << FRANK_PX_RGB444 | 1u << FRANK_PX_RGB555;
}
bool frank_video_set_line_callback(frank_video_line_fn fn) {
    line_fn = fn;
    engage_builder();
    return true;
}
uint32_t __not_in_flash_func(frank_video_lines)(void) { return psxv_lines() - (uint32_t)window.y; }
uint32_t frank_video_late_lines(void) { return psxv_late; }
bool frank_hdmi_audio_rate(uint32_t hz) {
    if (hz != 32000 && hz != 44100 && hz != 48000) return false;
    psxv_set_audio_sample_rate(hz);
    return true;
}

#elif FRANK_VIDEO_HDMI_BACKEND_PIO || FRANK_VIDEO_USE_PIO
/* ================= PIO: hdmi_pio, 320 8-bit pixels doubled ================= */
#include "hdmi_pio.h"

static const uint8_t *__not_in_flash_func(on_row)(uint32_t row) {
    return row_fn && row < (uint32_t)mode_h ? row_fn(row) : NULL;
}

/* hdmi_pio takes one frame at 11025 Hz and interpolates up to 44.1 kHz:
 * the mean of four of the ring's */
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
void frank_video_start(void) { psxv_start(); }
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

#ifndef FRANK_VIDEO_IS_HSTX
/* ---- the catalogue on the single-mode back-ends: their one mode, no lines ---- */
bool frank_video_select_mode(int m) { return m == FRANK_MODE_640x480_60; }
bool frank_video_set_timing(const frank_timing_t *t) {
    (void)t;
    return false;
}
void frank_video_fit_frame(uint32_t frame_ns) { fit_ns = frame_ns; }
void frank_video_set_aspect_16_9(bool wide) { (void)wide; }
void frank_video_set_window(const frank_window_t *w) { (void)w; }
uint32_t frank_video_formats(void) { return 0; }
bool frank_video_set_line_callback(frank_video_line_fn fn) {
    (void)fn;
    return false;
}
uint32_t frank_video_lines(void) { return frank_video_frame_count() * frank_video_frame_lines(); }
uint32_t frank_video_late_lines(void) { return 0; }
bool frank_hdmi_audio_rate(uint32_t hz) {
#if FRANK_VIDEO_HDMI_BACKEND_PIO || FRANK_VIDEO_USE_PIO
    return hz == 44100;   /* hdmi_pio's one rate */
#else
    (void)hz;
    return false;   /* no sound over this output */
#endif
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
    graphics_set_row_callback(fn ? on_row : NULL);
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

#if !FRANK_VIDEO_OUT_COMPOSITE
void frank_video_set_composite_pal(bool pal) { (void)pal; }
#endif

void __attribute__((noreturn)) __not_in_flash_func(frank_video_run)(void (*idle)(void)) {
#if FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_VGA_PIO
    vga_start(idle);   /* DispHSTX on this core, idle between its interrupts */
#else
    frank_video_start();
#endif
    for (;;) {
        if (idle) idle();
        else tight_loop_contents();
    }
}
