/*
 * frank-sdk — the common 320x240 8-bit HDMI mode over either back-end, and
 * 640x480 8-bit (frank_video_set_mode) on HDMI.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/video.h"

#include <stdio.h>
#include <string.h>

#include "pico.h"
#include "hardware/sync.h"

#ifndef FRANK_VIDEO_DVI
#define FRANK_VIDEO_DVI 0   /* cmake -DFRANK_HDMI_DVI=ON: the HDMI driver, DVI for good */
#endif

/* frank_video_force_dvi: DVI for the rest of this boot */
static bool dvi_forced;

#ifndef FRANK_HDMI_AUDIO_RING
#define FRANK_HDMI_AUDIO_RING 1024   /* frames, a power of two */
#endif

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
#if PICO_RP2040
static void cmd_video(const char *args) {
    (void)args;
    printf("video: composite %s, %lu fields, %lu FIFO stalls, timer IRQ %lu us max, %lu overruns\n",
           tv_pal ? "PAL" : "NTSC", (unsigned long)tv_fields,
           (unsigned long)tv_fifo_stalls, (unsigned long)tv_irq_max_us, (unsigned long)tv_irq_overruns);
}
void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "composite fields, FIFO stalls and timer IRQ time");
}
#else
void frank_video_init(void) {}   /* the output starts with frank_video_start(), on its core */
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
void frank_video_set_composite_pal(bool pal) { tv_pal = pal; }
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
#include "hstx_data_island_queue.h"
#include "psx_video.h"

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
 * line buffers at 320 pixels (3.2 KB of SRAM back: frank-carmageddon) */
#ifndef FRANK_VIDEO_NO_HIRES
#define FRANK_VIDEO_NO_HIRES 0   /* backend_mode() tests it in C, not only in #if */
#endif
#if FRANK_VIDEO_NO_HIRES
#define LINE_W FRANK_VIDEO_W
#else
#define LINE_W FRANK_VIDEO_HIRES_W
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
        for (int i = 0; i < 256; i++) ((volatile uint16_t *)pal16)[i] = pal16_next[i];
        pal_pending = false;
    }
#if FRANK_VIDEO_PAIRS
    if (pair_pending) {
        for (int i = 0; i < 256; i++) ((volatile uint32_t *)pair32)[i] = pair32_next[i];
        pair_pending = false;
    }
#endif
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
    printf("video: hstx, frame %lu, late IRQs %lu, FIFO found empty %lu, resyncs %lu\n",
           (unsigned long)psxv_frame_count, (unsigned long)psxv_late, (unsigned long)psxv_fifo_low,
           (unsigned long)psxv_resyncs);
}

void frank_video_init(void) {
    extern void frank_console_add(const char *name, void (*fn)(const char *), const char *help);
    frank_console_add("video", cmd_video, "the HDMI counters: frames, late line IRQs, empty FIFO, resyncs");
    psxv_init();
    psxv_set_mode(640, 480);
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
