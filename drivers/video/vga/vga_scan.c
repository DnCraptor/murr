/*
 * MURR — VGA through a resistor ladder (vga_scan.h): the catalogue's rows, the
 * window, every 12-bit line format, the colour modes, on PIO or HSTX.
 *
 * From three scanouts of one design (vga-nextgen's): MURR's vga_pio.c (the
 * DMA chain, the counters), pico-amiga's src/pico/video_vga.c (the rows from
 * a timing table, the window, the dithers in linear light, the line palette
 * through the tables once a line, the late-line count, the whole-line clock
 * divider) and pico-speccy's drivers/vga-nextgen (PWM: vga_pwm.h, the HSTX
 * transport of vga_hstx.c, PWM on the PIO at four times the pixel clock).
 *
 * The pin byte: B in bits 1:0, G 3:2, R 5:4, HSYNC 6, VSYNC 7 (their idle
 * level from the row's polarity). A narrow pixel is that byte; a wide one
 * four of them, the PWM sub-samples (or the same byte four times: PWM off on
 * HSTX, where every pixel is a word).
 *
 * The colour of a narrow pixel, from 0x0RGB (vga_scan_set_colour):
 *   Solid      the nearest of the four codes a channel: 64 colours, no pattern
 *   Checker    the 2x2 block's checkerboard: 7 levels
 *   Dither     Bayer 2x2 by screen column and line: 13 levels (the default on PIO)
 *   Dither4    Bayer 4x4: 49 levels, a coarser pattern
 * mixed in linear light (gamma 2.2: a 50/50 mix of codes 0 and 1 is 0.24 of
 * the way up in signal, not 0.17; mixed by the signal the dark shades came out
 * too light, pico-amiga). PWM: 13 levels on PIO (four equal phases), 13 to 37
 * on HSTX (k cycles a pixel, vga_pwm_weights), inside each pixel, mixed by the
 * signal (the ladder integrates volts), no pattern; the default on HSTX.
 *
 * Memory (vga_scan_mem_bytes), from frank_video_vga_alloc (malloc, or the
 * PIO LUT HDMI's entry window in a build with both outputs):
 *   the colour tables 16 KB: [line parity][0x0RGB] -> two pin bytes (2x2), or
 *   [line mod 4][column pair parity] by 0xGB and by R (4x4), or the PWM word
 *   by 0x0RGB; the line palette 1 KB; four templates of the longest line
 *   (1108 bytes narrow, x4 wide).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "vga_scan.h"

#include "frank/platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"
#if !PICO_RP2040
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/regs/dreq.h"
#endif
#include "../pio_video_compat.h"
#include "vga_pwm.h"

/* What the line IRQ's renderer is built for (compile definitions, the LUT's
 * scheme: each costs SRAM): FRANK_VGA_FORMATS, bit n = FRANK_PX_n (PAL8,
 * PAL4, RGB444, RGB555); FRANK_VGA_SCALES, 1 x1, 2 x2, 4 x3, 8 x4, 16 x1.5;
 * FRANK_VGA_SCAN_PWM 0: no PWM (wide pixels only on HSTX, where they are the
 * dithers' bytes four times). A line in another shows as border
 * (frank_video_formats names the formats). */
#ifndef FRANK_VGA_FORMATS
#define FRANK_VGA_FORMATS 0xf
#endif
#ifndef FRANK_VGA_SCALES
#define FRANK_VGA_SCALES 0x1f
#endif
#ifndef FRANK_VGA_SCAN_PWM
#define FRANK_VGA_SCAN_PWM 1
#endif
#define FMT(f) (FRANK_VGA_FORMATS & (1u << (f)))
#define SC1    (FRANK_VGA_SCALES & 1)
#define SC2    (FRANK_VGA_SCALES & 2)
#define SC_GEN (FRANK_VGA_SCALES & 0x1c)   /* x3, x4, x1.5: the generic loop */

uint32_t vga_scan_formats(void) { return FRANK_VGA_FORMATS & 0xf; }

#define BIT_HS 0x40u
#define BIT_VS 0x80u
#define LINE_STD 1108u   /* the longest standard line: 800x600 @60 at 42 MHz */

/* Where the scanout's memory comes from: SRAM from the heap here (the DMA
 * reads it every line: malloc would put a block this size in PSRAM);
 * frank_video_auto.c (HDMI and VGA in one image) hands out the PIO LUT's
 * entry window first, which lies idle while VGA has the pins. */
void *__attribute__((weak)) frank_video_vga_alloc(uint32_t size) { return frank_sram_malloc(size); }

typedef struct {
    union {
        uint16_t pair[2][4096];          /* 2x2 modes: [line parity][0x0RGB] -> even | odd column << 8 */
        struct {
            uint16_t gb[4][2][256];      /* 4x4: [line mod 4][column pair parity][0xGB] */
            uint16_t r[4][2][16];        /*      [line mod 4][column pair parity][R] */
        } q;
        uint32_t pwm[4096];              /* PWM: [0x0RGB] -> the four sub-samples */
    } t;
    union {
        uint8_t  lut[4][256];            /* a palette line: pin byte by screen column mod 4 */
        uint32_t lutw[256];              /* the same in PWM words */
    } l;
    uint8_t tmpl[];                      /* 4 x cap pixels: blank, vsync, picture A, B */
} mem_t;

static mem_t *m;
static uint32_t cap;                     /* pixels a template holds */
static bool wide;                        /* four bytes a pixel (fixed once the memory is taken) */
static int transport = VGA_SCAN_PIO;
static PIO pio;
static int sm = -1, dma_data = -1, dma_ctrl = -1;
static unsigned base;
static bool claimed, running, irq_set;
static int colour = FRANK_VGA_DITHER;
static int pwm_phase;
static int pwm_k;                        /* PWM weights: PIO 2, HSTX the row's k; 0 not built */
static uint8_t idle;                     /* both syncs at rest, by the row's polarity */

/* the row */
static uint32_t h_total, pic_at, h_act;  /* pixels; pic_at: the active area's first pixel */
static uint32_t v_active, v_total, vs_first, vs_last;

static uint8_t *tmpl_ptr[4];             /* what the control channel reads: template addresses */
static uint32_t line;                    /* the line the control channel just started */
static volatile uint32_t lines;          /* line advances since the first start */
volatile uint32_t vga_scan_frames, vga_scan_late, vga_scan_stalls, vga_scan_irq_max_us;

static frank_window_t win;
static uint8_t border8;                  /* the border colour's pin byte */
static uint32_t borderw;                 /* and word */
static vga_scan_line_fn line_fn;
static const uint16_t *frame_pal;
static void (*blank_hook)(void);

static inline uint32_t px_bytes(void) { return wide ? 4u : 1u; }

/* ---- colour tables ---- */
static const uint8_t M2[2][2] = {{0, 2}, {3, 1}};
static const uint8_t M4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
/* a 4-bit channel as the code below it and how many of the matrix's positions
 * take the code above (of 4 in 2x2, of 16 in 4x4), the mix's light nearest */
static uint8_t lv_lo[16], lv_n[16];

static void channel_levels(int mode) {
    const int steps = mode == FRANK_VGA_DITHER4 ? 16 : mode == FRANK_VGA_CHECKER ? 2 : 4;
    for (int v = 0; v < 16; v++) {
        int lo = v / 5, n = 0;
        if (mode == FRANK_VGA_SOLID) {
            lo = (v * 3 + 7) / 15;   /* the nearest code by the signal */
        } else if (lo < 3) {
            const float t = powf(v / 15.0f, 2.2f);
            const float l0 = powf(lo / 3.0f, 2.2f), l1 = powf((lo + 1) / 3.0f, 2.2f);
            n = (int)((t - l0) / (l1 - l0) * steps + 0.5f);
            if (n >= steps) {
                lo++;
                n = 0;
            }
            if (mode == FRANK_VGA_CHECKER) n *= 2;   /* 0 or 2 of M2's 4 */
        }
        lv_lo[v] = (uint8_t)lo;
        lv_n[v] = (uint8_t)n;
    }
}
static inline uint8_t chan(int v, int th) { return (uint8_t)(lv_lo[v] + (lv_n[v] > th)); }
static inline uint8_t solid8(uint32_t c) {   /* the nearest code of each channel, with the idle syncs */
    const uint32_t r = c >> 8 & 15, g = c >> 4 & 15, b = c & 15;
    return (uint8_t)(idle | ((r * 3 + 7) / 15) << 4 | ((g * 3 + 7) / 15) << 2 | (b * 3 + 7) / 15);
}

static void build_pwm(void) {
    vga_pwm_tab_t *tab = malloc(sizeof *tab);   /* 1 KB while it builds */
    if (!tab) return;
    vga_pwm_build(tab, pwm_k);
    uint32_t ch[3][16];   /* a 4-bit channel's four sub-samples in place (R 5:4, G 3:2, B 1:0) */
    for (int v = 0; v < 16; v++) {
        const uint8_t *p = tab->ph[v * 17];
        for (int s = 0; s < 3; s++) {
            uint32_t w = 0;
            for (int i = 0; i < 4; i++) w |= (uint32_t)p[i] << (8 * i + 2 * (2 - s));
            ch[s][v] = w;
        }
    }
    free(tab);
    const uint32_t sync = idle * 0x01010101u;
    const unsigned rot = 8u * (unsigned)pwm_phase;
    for (uint32_t c = 0; c < 4096; c++) {
        uint32_t w = ch[0][c >> 8] | ch[1][c >> 4 & 15] | ch[2][c & 15];
        if (rot) w = w >> rot | w << (32 - rot);
        m->t.pwm[c] = w | sync;
    }
}

static void build_tables(void) {
    if (colour == FRANK_VGA_PWM) {
        build_pwm();
        return;
    }
    channel_levels(colour);
    if (colour == FRANK_VGA_DITHER4) {
        for (int y = 0; y < 4; y++)
            for (int cp = 0; cp < 2; cp++) {
                const uint8_t *th = M4[y] + 2 * cp;   /* screen columns 2cp, 2cp + 1 */
                for (int gb = 0; gb < 256; gb++) {
                    const int g = gb >> 4, b = gb & 15;
                    const uint8_t p0 = (uint8_t)(idle | chan(g, th[0]) << 2 | chan(b, th[0]));
                    const uint8_t p1 = (uint8_t)(idle | chan(g, th[1]) << 2 | chan(b, th[1]));
                    m->t.q.gb[y][cp][gb] = (uint16_t)(p0 | p1 << 8);
                }
                for (int r = 0; r < 16; r++)
                    m->t.q.r[y][cp][r] = (uint16_t)(chan(r, th[0]) << 4 | chan(r, th[1]) << 12);
            }
        return;
    }
    for (int y = 0; y < 2; y++)
        for (int c = 0; c < 4096; c++) {
            const int r = c >> 8, g = (c >> 4) & 15, b = c & 15;
            const int t0 = M2[y][0], t1 = M2[y][1];
            const uint8_t p0 = (uint8_t)(idle | chan(r, t0) << 4 | chan(g, t0) << 2 | chan(b, t0));
            const uint8_t p1 = (uint8_t)(idle | chan(r, t1) << 4 | chan(g, t1) << 2 | chan(b, t1));
            m->t.pair[y][c] = (uint16_t)(p0 | p1 << 8);
        }
}

/* ---- the colour of one pixel, the slow way (the generic loop, the border) ---- */
/* 0x0RGB at screen column x, active line y: the pin byte (narrow) */
static inline uint32_t __not_in_flash_func(pin8)(uint32_t c, uint32_t x, uint32_t y) {
    if (colour == FRANK_VGA_DITHER4) {
        const uint32_t cp = x >> 1 & 1, yy = y & 3;
        const uint32_t v = m->t.q.gb[yy][cp][c & 0xff] | m->t.q.r[yy][cp][c >> 8 & 15];
        return x & 1 ? v >> 8 : v & 0xff;
    }
    const uint32_t v = m->t.pair[y & 1][c & 0xfff];
    return x & 1 ? v >> 8 : v & 0xff;
}
static inline uint32_t __not_in_flash_func(pinw)(uint32_t c, uint32_t x, uint32_t y) {
    if (colour == FRANK_VGA_PWM) return m->t.pwm[c & 0xfff];
    return pin8(c, x, y) * 0x01010101u;
}

/* ---- the templates ---- */
static inline uint8_t *__not_in_flash_func(tpl)(int t) { return m->tmpl + (size_t)t * cap * px_bytes(); }

/* in SRAM: the line interrupt's border */
static void __not_in_flash_func(fill_px)(uint8_t *d, uint32_t from, uint32_t n, uint8_t b8, uint32_t w) {
    if (wide) {
        uint32_t *d32 = (uint32_t *)d + from;
        for (uint32_t i = 0; i < n; i++) d32[i] = w;
        return;
    }
    uint8_t *p = d + from;
    for (; n && ((uintptr_t)p & 3); n--) *p++ = b8;
    uint32_t *p32 = (uint32_t *)p;
    const uint32_t w8 = b8 * 0x01010101u;
    for (; n >= 4; n -= 4) *p32++ = w8;
    for (p = (uint8_t *)p32; n; n--) *p++ = b8;
}

/* the border colour round the window, on the picture templates */
static void border_colour(void) {
    const uint32_t c = win.border & 0xfff;
    border8 = c ? solid8(c) : idle;
    borderw = colour == FRANK_VGA_PWM && c ? m->t.pwm[c] : border8 * 0x01010101u;
}

/* the syncs: hsync first in each line ([0, h_sync) the pulse, then the back
 * porch, the active area, the front porch), vsync all through its lines */
static void build_templates(uint32_t h_sync) {
    for (int t = 0; t < 4; t++) {
        uint8_t *d = tpl(t);
        const uint8_t b8 = t == 1 ? (uint8_t)(idle ^ BIT_VS) : idle;
        const uint8_t hs = (uint8_t)(b8 ^ BIT_HS);
        fill_px(d, 0, h_total, b8, b8 * 0x01010101u);
        fill_px(d, 0, h_sync, hs, hs * 0x01010101u);
        tmpl_ptr[t] = d;
    }
}

/* the window's frame on the picture templates: border inside the active
 * area, black outside it (never touched again by a line) */
static void frame_templates(void) {
    border_colour();
    for (int t = 2; t < 4; t++) {
        uint8_t *d = tpl(t);
        fill_px(d, pic_at, h_act, border8, borderw);
    }
}

/* ---- a line into a template ---- */
static const uint8_t dim34[16] = {0, 1, 2, 2, 3, 4, 5, 5, 6, 7, 8, 8, 9, 10, 11, 11};
static inline uint32_t __not_in_flash_func(dim)(uint32_t c, uint32_t flags) {
    if (!(flags & (FRANK_LINE_DIM | FRANK_LINE_DIM2))) return c;
    const uint32_t r = c >> 8 & 15, g = c >> 4 & 15, b = c & 15;
    if (flags & FRANK_LINE_DIM2) return (r >> 1) << 8 | (g >> 1) << 4 | b >> 1;
    return (uint32_t)dim34[r] << 8 | (uint32_t)dim34[g] << 4 | dim34[b];
}
static inline uint32_t __not_in_flash_func(c555)(uint32_t v) {   /* BGR555 -> 0x0RGB */
    return ((v & 31) >> 1) << 8 | ((v >> 5 & 31) >> 1) << 4 | (v >> 10 & 31) >> 1;
}

/* the line palette: pin bytes by screen column mod 4 (narrow), or words */
/* the renderer at -O2 whatever the firmware's level: -O3 unrolls it to 1.6
 * times the SRAM (pico-amiga's PICO_DV heap) for nothing a line needs */
#define VGA_O2 __attribute__((optimize("O2")))

static void VGA_O2 __not_in_flash_func(line_palette)(const frank_line_t *ln, uint32_t y, uint32_t n) {
    const uint16_t *pal = ln->pal ? (const uint16_t *)ln->pal : frame_pal;
    if (!pal) return;
    const uint32_t f = ln->flags;
#if FRANK_VGA_SCAN_PWM
    if (colour == FRANK_VGA_PWM) {
        for (uint32_t i = 0; i < n; i++) m->l.lutw[i] = m->t.pwm[dim(pal[i], f) & 0xfff];
        return;
    }
#endif
#if FRANK_VIDEO_GRILLE
    if (ln->pal_odd) {   /* a CRT grille: each column mod 4 its own palette */
        const uint16_t *odd = (const uint16_t *)ln->pal_odd;
        const uint32_t np = ln->fmt == FRANK_PX_PAL4 ? 16 : 256;
        const bool g4 = (f & FRANK_LINE_GRILLE4) != 0;
        const uint16_t *tp[4] = {pal, odd, g4 ? odd + np : pal, g4 ? odd + 2 * np : odd};
        for (uint32_t c = 0; c < 4; c++) {
            const uint16_t *tc = tp[c];
            uint8_t *lc = m->l.lut[c];
            const uint32_t sh = c & 1 ? 8 : 0;
            if (colour == FRANK_VGA_DITHER4) {
                const uint16_t *g = m->t.q.gb[y & 3][c >> 1 & 1], *r = m->t.q.r[y & 3][c >> 1 & 1];
                for (uint32_t i = 0; i < n; i++) {
                    const uint32_t v = dim(tc[i], f);
                    lc[i] = (uint8_t)((g[v & 0xff] | r[v >> 8 & 15]) >> sh);
                }
            } else {
                const uint16_t *pp = m->t.pair[y & 1];
                if (!g4) {   /* pitch 2: columns 2 and 3 are 0 and 1 again */
                    uint8_t *l2 = m->l.lut[c + 2];
                    for (uint32_t i = 0; i < n; i++) lc[i] = l2[i] = (uint8_t)(pp[dim(tc[i], f) & 0xfff] >> sh);
                    if (c == 1) break;
                    continue;
                }
                for (uint32_t i = 0; i < n; i++) lc[i] = (uint8_t)(pp[dim(tc[i], f) & 0xfff] >> sh);
            }
        }
        return;
    }
#endif
    if (colour == FRANK_VGA_DITHER4) {
        const uint32_t yy = y & 3;
        const uint16_t *g0 = m->t.q.gb[yy][0], *g1 = m->t.q.gb[yy][1];
        const uint16_t *r0 = m->t.q.r[yy][0], *r1 = m->t.q.r[yy][1];
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t c = dim(pal[i], f);
            const uint32_t a = g0[c & 0xff] | r0[c >> 8 & 15], b = g1[c & 0xff] | r1[c >> 8 & 15];
            m->l.lut[0][i] = (uint8_t)a;
            m->l.lut[1][i] = (uint8_t)(a >> 8);
            m->l.lut[2][i] = (uint8_t)b;
            m->l.lut[3][i] = (uint8_t)(b >> 8);
        }
        return;
    }
    const uint16_t *pp = m->t.pair[y & 1];
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t v = pp[dim(pal[i], f) & 0xfff];
        m->l.lut[0][i] = m->l.lut[2][i] = (uint8_t)v;
        m->l.lut[1][i] = m->l.lut[3][i] = (uint8_t)(v >> 8);
    }
}

/* source pixel s of the line: a colour (direct) or an index (palette) */
static inline uint32_t __not_in_flash_func(src_px)(const frank_line_t *ln, uint32_t s) {
    switch (ln->fmt) {
#if FRANK_VGA_FORMATS & 1
    case FRANK_PX_PAL8: return ((const uint8_t *)ln->px)[s];
#endif
#if FRANK_VGA_FORMATS & 2
    case FRANK_PX_PAL4: {
        const uint8_t b = ((const uint8_t *)ln->px)[s >> 1];
        return s & 1 ? b & 15u : b >> 4;
    }
#endif
#if FRANK_VGA_FORMATS & 4
    case FRANK_PX_RGB444: return ((const uint16_t *)ln->px)[s] & 0xfff;
#endif
#if FRANK_VGA_FORMATS & 8
    case FRANK_PX_RGB555: return c555(((const uint16_t *)ln->px)[s]);
#endif
    default: return 0;
    }
}

/* the window's part of active line y into template d (its x: the window's
 * first pixel); n output pixels */
static void VGA_O2 __not_in_flash_func(render)(uint8_t *d, uint32_t y) {
    const frank_window_t *w = &win;
    const uint32_t n = (uint32_t)w->w;
    const uint32_t x0 = pic_at + (uint32_t)w->x;   /* in the template */
    const uint32_t sx = (uint32_t)w->x;             /* screen column of the first pixel */
    if ((int)y < w->y || (int)y >= w->y + w->h || !w->yscale || !line_fn) {
        fill_px(d, x0, n, border8, borderw);
        return;
    }
    const uint32_t rel = y - (uint32_t)w->y;
    frank_line_t ln;
    ln.px = NULL;
    ln.pal = ln.pal_odd = NULL;
    ln.w = 0;
    ln.fmt = FRANK_PX_PAL8;
    ln.xscale = 2;
    ln.flags = 0;
    ln.pal_n = 0;
    line_fn((uint32_t)w->src_y + rel / w->yscale, rel % w->yscale, &ln);
    const bool scale_ok = ln.xscale == 1 ? SC1 : ln.xscale == 2 ? SC2 : ln.xscale == 3 ? FRANK_VGA_SCALES & 4
                        : ln.xscale == 4 ? FRANK_VGA_SCALES & 8 : ln.xscale == FRANK_XSCALE_3_2 ? FRANK_VGA_SCALES & 16 : 0;
    if (!ln.px || !ln.w || !scale_ok || ln.fmt > FRANK_PX_RGB555 || !FMT(ln.fmt)) {
        fill_px(d, x0, n, border8, borderw);
        return;
    }
    const bool palette = ln.fmt == FRANK_PX_PAL8 || ln.fmt == FRANK_PX_PAL4;
    if (palette) line_palette(&ln, y, ln.fmt == FRANK_PX_PAL4 ? 16 : ln.pal_n ? ln.pal_n : 256);
    const uint32_t f = ln.flags;
    const uint32_t xs = ln.xscale;
    /* the source pixel under output pixel 0, and how many output pixels it lasts */
    uint32_t s, run, k;
    const uint32_t src_x = (uint32_t)w->src_x;
    if (xs == FRANK_XSCALE_3_2) {   /* a, a, b: three output pixels for two */
        const uint32_t p = src_x % 3;
        s = src_x / 3 * 2 + (p == 2);
        k = p;
        run = p == 0 ? 2 : 1;
    } else {
        s = src_x / xs;
        k = src_x % xs;
        run = xs - k;
    }
    uint32_t avail = ln.w > s ? ln.w - s : 0;   /* source pixels left */

    /* ---- the fast loops: x2 and x1, word-aligned where they store words ---- */
    if (SC2 && !wide && xs == 2 && k == 0 && !((x0 | sx) & 1)) {
        uint16_t *d16 = (uint16_t *)(d + x0);
        uint32_t cnt = n / 2;
        if (cnt > avail) cnt = avail;
        if (palette) {
            const uint8_t *l0, *l1, *l2, *l3;
            l0 = m->l.lut[(sx + 0) & 3]; l1 = m->l.lut[(sx + 1) & 3];
            l2 = m->l.lut[(sx + 2) & 3]; l3 = m->l.lut[(sx + 3) & 3];
            for (uint32_t i = 0; i < cnt; i++) {
                const uint32_t ix = src_px(&ln, s + i);
                d16[i] = (uint16_t)(i & 1 ? l2[ix] | l3[ix] << 8 : l0[ix] | l1[ix] << 8);
            }
        } else if (!(FRANK_VGA_FORMATS & 0xc)) {
            /* no direct formats built */
        } else if (colour == FRANK_VGA_DITHER4) {
            const uint32_t yy = y & 3, cp0 = sx >> 1 & 1;
            const uint16_t *ga = m->t.q.gb[yy][cp0], *gb = m->t.q.gb[yy][cp0 ^ 1];
            const uint16_t *ra = m->t.q.r[yy][cp0], *rb = m->t.q.r[yy][cp0 ^ 1];
            for (uint32_t i = 0; i < cnt; i++) {
                const uint32_t c = dim(src_px(&ln, s + i), f);
                d16[i] = (uint16_t)(i & 1 ? gb[c & 0xff] | rb[c >> 8 & 15] : ga[c & 0xff] | ra[c >> 8 & 15]);
            }
        } else if (FMT(FRANK_PX_RGB444) && ln.fmt == FRANK_PX_RGB444 && !(f & (FRANK_LINE_DIM | FRANK_LINE_DIM2))) {
            const uint16_t *pp = m->t.pair[y & 1];
            const uint16_t *src = (const uint16_t *)ln.px + s;
            for (uint32_t i = 0; i < cnt; i++) d16[i] = pp[src[i] & 0xfff];
        } else {
            const uint16_t *pp = m->t.pair[y & 1];
            for (uint32_t i = 0; i < cnt; i++) d16[i] = pp[dim(src_px(&ln, s + i), f) & 0xfff];
        }
        if (cnt * 2 < n) fill_px(d, x0 + cnt * 2, n - cnt * 2, border8, borderw);
        return;
    }
    if (SC1 && !wide && xs == 1 && palette && !((x0 | sx | n) & 3)) {
        uint32_t *d32 = (uint32_t *)(d + x0);
        uint32_t cnt = n > avail ? avail & ~3u : n;
        const uint8_t *l0 = m->l.lut[0], *l1 = m->l.lut[1], *l2 = m->l.lut[2], *l3 = m->l.lut[3];
        if (FMT(FRANK_PX_PAL8) && ln.fmt == FRANK_PX_PAL8) {
            const uint8_t *src = (const uint8_t *)ln.px + s;
            for (uint32_t i = 0; i < cnt; i += 4)
                d32[i >> 2] = (uint32_t)l0[src[i]] | (uint32_t)l1[src[i + 1]] << 8 | (uint32_t)l2[src[i + 2]] << 16 |
                              (uint32_t)l3[src[i + 3]] << 24;
        } else if (FMT(FRANK_PX_PAL4)) {
            for (uint32_t i = 0; i < cnt; i += 4)
                d32[i >> 2] = (uint32_t)l0[src_px(&ln, s + i)] | (uint32_t)l1[src_px(&ln, s + i + 1)] << 8 |
                              (uint32_t)l2[src_px(&ln, s + i + 2)] << 16 | (uint32_t)l3[src_px(&ln, s + i + 3)] << 24;
        }
        if (cnt < n) fill_px(d, x0 + cnt, n - cnt, border8, borderw);
        return;
    }
    if (FRANK_VGA_SCAN_PWM && wide && colour == FRANK_VGA_PWM && (xs == 1 || xs == 2) && k == 0) {
        /* PWM: a word a pixel, no pattern (the column does not matter) */
        uint32_t *d32 = (uint32_t *)(d + x0 * 4);
        uint32_t cnt = (n + xs - 1) / xs;
        if (cnt > avail) cnt = avail;
        uint32_t o = 0;
        for (uint32_t i = 0; i < cnt; i++) {
            const uint32_t v = src_px(&ln, s + i);
            const uint32_t wv = palette ? m->l.lutw[v] : m->t.pwm[dim(v, f) & 0xfff];
            d32[o++] = wv;
            if (xs == 2 && o < n) d32[o++] = wv;
        }
        if (o < n) fill_px(d, x0 + o, n - o, border8, borderw);
        return;
    }

    /* ---- the generic loop: x3, x4, x1.5, odd alignments, wide pixels
     * without PWM (a pico-amiga build has none of them: SC_GEN 0, HSTX off) ---- */
    uint32_t o = 0, len = run;
#if !SC_GEN && !FRANK_VGA_SCAN_PWM && !FRANK_VIDEO_VGA_HSTX_PWM && !FRANK_VIDEO_AUTO_VGA_HSTX_PWM
    if (!wide) {   /* only an odd window lands here: border, not a slow loop in SRAM */
        fill_px(d, x0, n, border8, borderw);
        return;
    }
#endif
    while (o < n && avail) {
        const uint32_t v = src_px(&ln, s);
        for (uint32_t j = 0; j < len && o < n; j++, o++) {
            const uint32_t x = sx + o;
            if (wide) {
                uint32_t *d32 = (uint32_t *)(d + (x0 + o) * 4);
                *d32 = palette ? (colour == FRANK_VGA_PWM ? m->l.lutw[v] : m->l.lut[x & 3][v] * 0x01010101u)
                               : pinw(dim(v, f), x, y);
            } else {
                d[x0 + o] = (uint8_t)(palette ? m->l.lut[x & 3][v] : pin8(dim(v, f), x, y));
            }
        }
        s++;
        avail--;
        len = xs == FRANK_XSCALE_3_2 ? (s & 1 ? 1u : 2u) : xs;   /* the first of a pair lasts two */
    }
    if (o < n) fill_px(d, x0 + o, n - o, border8, borderw);
}

/* ---- the interrupt: one a line ---- */
static void __not_in_flash_func(irq_body)(void) {
    dma_hw->ints0 = 1u << dma_ctrl;
    lines++;
    if (++line == v_total) line = 0;
    if (line == v_active) {   /* the blanking: the frame's end, the next frame's settings */
        vga_scan_frames++;
        if (blank_hook) blank_hook();
    }
    const uint32_t next = line + 1 == v_total ? 0 : line + 1;
    int t;
    if (next < v_active) {
        t = 2 + (int)(next & 1);
        render(tpl(t), next);
    } else {
        t = next >= vs_first && next <= vs_last ? 1 : 0;
    }
    dma_channel_set_read_addr((uint)dma_ctrl, &tmpl_ptr[t], false);
    /* the next line has begun already: one more and an interrupt is lost, the
     * line count slips and the sync with it */
    if (dma_hw->intr & (1u << dma_ctrl)) vga_scan_late++;
}

static void __not_in_flash_func(dma_irq)(void) {
    if (!(dma_hw->ints0 & (1u << dma_ctrl))) return;
    const uint32_t t0 = timer_hw->timerawl;
    irq_body();
    const uint32_t dt = timer_hw->timerawl - t0;
    if (dt > vga_scan_irq_max_us) vga_scan_irq_max_us = dt;
    if (transport == VGA_SCAN_PIO) {
        const uint32_t stall = 1u << (PIO_FDEBUG_TXSTALL_LSB + (uint)sm);
        if (pio->fdebug & stall) {
            pio->fdebug = stall;
            vga_scan_stalls++;
        }
    }
}

/* ---- the transports ---- */
static const uint16_t prog_instr[] = {0x6008};   /* out pins, 8 */
static const struct pio_program prog = {.instructions = prog_instr, .length = 1, .origin = -1};
static uint prog_offset;

/* PIO: the divider in 1/256 steps rounded to one that makes a line a whole
 * number of clk_sys cycles: a fractional divider stretches some pixels by a
 * cycle, and unless the pattern starts every line at the same place it
 * wanders down the screen in waves (pico-amiga; 27 MHz at 252: 9.33 -> 9.3125) */
static bool pio_clock(uint32_t pixel_hz) {
    const uint64_t sys = clock_get_hz(clk_sys);
    const uint64_t rate = (uint64_t)pixel_hz * px_bytes();
    const uint32_t line_bytes = h_total * px_bytes();
    const unsigned tz = (unsigned)__builtin_ctz(line_bytes);
    const uint32_t step = 256u >> (tz < 8 ? tz : 8);
    const uint64_t d256 = (sys * 256u + rate / 2) / rate;
    const uint32_t q = (uint32_t)((d256 + step / 2) / step * step);
    if (q < 256) return false;   /* below a divider of 1 */
    pio_sm_set_clkdiv_int_frac8(pio, (uint)sm, q >> 8, (uint8_t)(q & 0xff));
    return true;
}

#if !PICO_RP2040
static bool hstx_clock(uint32_t pixel_hz) {
    int div, k;
    if (!frank_vga_hstx_div((uint32_t)clock_get_hz(clk_sys), pixel_hz, &div, &k)) return false;
    hstx_ctrl_hw->csr = 0;
    clock_configure_int_divider(clk_hstx, 0, CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS, clock_get_hz(clk_sys),
                                (uint32_t)div);
    /* SHIFT 16, N_SHIFTS k: one word a pixel held k cycles, the register
     * rotating by its halves (vga_pwm.h); no pin is a clock */
    hstx_ctrl_hw->csr = (1u << HSTX_CTRL_CSR_CLKDIV_LSB) | ((uint32_t)(k & 0x1f) << HSTX_CTRL_CSR_N_SHIFTS_LSB) |
                        ((uint32_t)VGA_PWM_HSTX_SHIFT << HSTX_CTRL_CSR_SHIFT_LSB) | HSTX_CTRL_CSR_EN_BITS;
    pwm_k = k;   /* the PWM weights follow (the tables are built after the clock) */
    return true;
}
#endif

bool vga_scan_init(int tr, PIO p, unsigned base_pin) {
    if (claimed) return true;
    transport = tr;
    pio = p;
    base = base_pin;
#if PICO_RP2040
    if (tr == VGA_SCAN_HSTX) return false;
#else
    if (tr == VGA_SCAN_HSTX && base_pin != 12) return false;   /* the serializer's bits are GPIO 12-19 */
#endif
    if (tr == VGA_SCAN_HSTX) colour = FRANK_VGA_SCAN_PWM ? FRANK_VGA_PWM : FRANK_VGA_DITHER;
    dma_ctrl = dma_claim_unused_channel(true);
    dma_data = dma_claim_unused_channel(true);
    claimed = true;
    return true;
}

int vga_scan_transport(void) { return transport; }

bool vga_scan_set_colour(int mode) {
    if (mode < FRANK_VGA_SOLID || mode > FRANK_VGA_PWM) return false;
    if (mode == FRANK_VGA_PWM && !FRANK_VGA_SCAN_PWM) return false;   /* not built */
    if (mode == colour) return true;
    const bool want_wide = transport == VGA_SCAN_HSTX || mode == FRANK_VGA_PWM;
    if (m && want_wide != wide) return false;   /* the templates' width is taken */
    colour = mode;
    if (!m) return true;
    build_tables();   /* live: a frame of mixed colours at most */
    border_colour();
    frame_templates();
    return true;
}
int vga_scan_colour(void) { return colour; }

void vga_scan_set_pwm_phase(int n) {
    n &= 3;
    if (n == pwm_phase) return;
    pwm_phase = n;
    if (m && colour == FRANK_VGA_PWM) {
        build_pwm();
        border_colour();
        frame_templates();
    }
}
int vga_scan_pwm_k(void) { return colour == FRANK_VGA_PWM ? pwm_k : 0; }

bool vga_scan_can(const frank_timing_t *t) {
    if (!t || !t->h_active || !t->v_active) return false;
    const uint32_t ht = frank_timing_h_total(t);
    const uint32_t vt = frank_timing_v_total(t);
    if (vt <= t->v_active || !t->v_sync || !t->h_sync) return false;   /* a frame needs blanking */
    if (ht % 4 || (t->h_sync + t->h_bp) % 4) return false;              /* words, and the x1 stores */
    const unsigned mhz = (unsigned)((clock_get_hz(clk_sys) + 500000u) / 1000000u);
    return frank_timing_check(t, transport == VGA_SCAN_HSTX ? FRANK_VB_VGA_HSTX : FRANK_VB_VGA_PIO, mhz);
}

static bool take_memory(uint32_t ht) {
    if (m && ht <= cap) return true;
    /* none yet, or a longer line than the boot row's: a new block (the old
     * one is left: it may be another driver's window); refused when none */
    const bool w = transport == VGA_SCAN_HSTX || colour == FRANK_VGA_PWM;
    const uint32_t c = ht > LINE_STD ? ht : LINE_STD;
    const uint32_t size = (uint32_t)sizeof(mem_t) + 4u * c * (w ? 4u : 1u);
    mem_t *nm = frank_video_vga_alloc(size);
    if (!nm && !m && w && transport == VGA_SCAN_PIO) {
        /* PWM on the PIO wants four times the templates: no room, the dither
         * keeps the picture (pico-speccy drops the width, not the picture) */
        colour = FRANK_VGA_DITHER;
        return take_memory(ht);
    }
    if (!nm) return false;
    m = nm;
    cap = c;
    wide = w;
    return true;
}

bool vga_scan_configure(const frank_timing_t *t) {
    if (!claimed || !vga_scan_can(t)) return false;
    vga_scan_stop();
    if (!take_memory(frank_timing_h_total(t))) return false;
    h_total = frank_timing_h_total(t);
    h_act = t->h_active;
    pic_at = (uint32_t)t->h_sync + t->h_bp;
    v_active = t->v_active;
    v_total = frank_timing_v_total(t);
    vs_first = v_active + t->v_fp;
    vs_last = vs_first + t->v_sync - 1;
    idle = (uint8_t)((t->hsync_neg ? BIT_HS : 0) | (t->vsync_neg ? BIT_VS : 0));
    if (transport == VGA_SCAN_PIO) pwm_k = 2;   /* four equal phases: the state machine at 4x */
    /* the clock first: on HSTX it sets k, which the PWM table follows */
    bool ok = true;
    if (transport == VGA_SCAN_PIO) {
        if (sm < 0) {
#if !PICO_RP2040
            if (base + 7 >= 32) pio_set_gpio_base(pio, 16);   /* 0 or 16 only: GPIO 16..47 */
#endif
            prog_offset = pio_add_program(pio, &prog);
            sm = pio_claim_unused_sm(pio, true);
            for (unsigned i = 0; i < 8; i++) {
                pio_gpio_init(pio, base + i);
                gpio_set_slew_rate(base + i, GPIO_SLEW_RATE_FAST);
            }
            pio_sm_set_consecutive_pindirs(pio, (uint)sm, base, 8, true);
            pio_sm_config c = pio_get_default_sm_config();
            sm_config_set_wrap(&c, prog_offset, prog_offset);
            sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
            sm_config_set_out_shift(&c, true, true, 32);
            sm_config_set_out_pins(&c, base, 8);
            pio_sm_init(pio, (uint)sm, prog_offset, &c);
        }
        ok = pio_clock(t->pixel_hz);
    } else {
#if !PICO_RP2040
        for (int i = 0; i < 8; i++)
            hstx_ctrl_hw->bit[i] = ((uint32_t)i << HSTX_CTRL_BIT0_SEL_P_LSB) | ((uint32_t)(i + 8) << HSTX_CTRL_BIT0_SEL_N_LSB);
        for (unsigned i = 0; i < 8; i++) {
            gpio_set_function(base + i, GPIO_FUNC_HSTX);
            gpio_set_drive_strength(base + i, GPIO_DRIVE_STRENGTH_4MA);   /* the ladder's resistors assume it */
            gpio_set_slew_rate(base + i, GPIO_SLEW_RATE_FAST);           /* a phase is a few ns */
        }
        ok = hstx_clock(t->pixel_hz);
        hstx_ctrl_hw->csr &= ~HSTX_CTRL_CSR_EN_BITS;   /* on again at start */
#endif
    }
    if (!ok) return false;
    build_tables();
    build_templates(t->h_sync);
    memset(&win, 0, sizeof win);
    win.w = (int16_t)h_act;
    win.h = (int16_t)v_active;
    win.yscale = 2;
    frame_templates();
    return true;
}

/* in flash, with frame_templates and border_colour: the blank hook takes it
 * once, on the first blanking line, with a line's time to spare (the LUT's
 * frame_top is flash too); a firmware writing flash locks the video core out */
void vga_scan_set_window(const frank_window_t *w) {
    if (!m) return;
    frank_window_t n = *w;
    if (n.x < 0) n.x = 0;
    if (n.y < 0) n.y = 0;
    if ((uint32_t)n.x > h_act) n.x = (int16_t)h_act;
    if ((uint32_t)(n.x + n.w) > h_act) n.w = (int16_t)(h_act - (uint32_t)n.x);
    if (n.w < 0) n.w = 0;
    if (!n.yscale) n.yscale = 1;
    win = n;
    frame_templates();
}

void vga_scan_set_source(vga_scan_line_fn fn, const uint16_t *pal12) {
    line_fn = fn;
    frame_pal = pal12;
}
void vga_scan_set_blank_hook(void (*fn)(void)) { blank_hook = fn; }

void vga_scan_stop(void) {
    if (!running) return;
    dma_channel_set_irq0_enabled((uint)dma_ctrl, false);
    dma_channel_abort((uint)dma_ctrl);
    dma_channel_abort((uint)dma_data);
    dma_hw->ints0 = 1u << dma_ctrl;
    if (transport == VGA_SCAN_PIO) {
        pio_sm_set_enabled(pio, (uint)sm, false);
        pio_sm_clear_fifos(pio, (uint)sm);
        pio_sm_restart(pio, (uint)sm);
    }
#if !PICO_RP2040
    else hstx_ctrl_hw->csr &= ~HSTX_CTRL_CSR_EN_BITS;
#endif
    running = false;
}

void vga_scan_start(void) {
    if (!m || running) return;
    /* DMA first on the bus: a line's words late behind the cores' PSRAM
     * traffic shift the line (a picture that shakes) */
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
    volatile void *fifo;
    uint dreq;
    if (transport == VGA_SCAN_PIO) {
        fifo = &pio->txf[sm];
        dreq = pio_get_dreq(pio, (uint)sm, true);
    } else {
#if !PICO_RP2040
        fifo = &hstx_fifo_hw->fifo;
        dreq = DREQ_HSTX;
#else
        return;
#endif
    }
    /* line 0 and line 1 ready before the first word goes out; the count
     * resumes at a frame's top (frank_video_lines: a multiple of the frame
     * is the picture's first line) */
    line = 0;
    lines = (lines + v_total - 1) / v_total * v_total;
    render(tpl(2), 0);
    render(tpl(3), 1);
    dma_channel_config d = dma_channel_get_default_config((uint)dma_data);
    frank_pio_video_dma_priority(&d);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, dreq);
    channel_config_set_chain_to(&d, (uint)dma_ctrl);
    dma_channel_configure((uint)dma_data, &d, fifo, tpl(2), h_total * px_bytes() / 4, false);
    dma_channel_config k = dma_channel_get_default_config((uint)dma_ctrl);
    frank_pio_video_dma_priority(&k);
    channel_config_set_transfer_data_size(&k, DMA_SIZE_32);
    channel_config_set_read_increment(&k, false);
    channel_config_set_write_increment(&k, false);
    channel_config_set_chain_to(&k, (uint)dma_data);
    dma_channel_configure((uint)dma_ctrl, &k, &dma_hw->ch[dma_data].read_addr, &tmpl_ptr[3], 1, false);
    if (!irq_set) {   /* on the calling core, once; shared: a firmware's other DMA may use DMA_IRQ_0 */
        irq_add_shared_handler(DMA_IRQ_0, dma_irq, PICO_SHARED_IRQ_HANDLER_HIGHEST_ORDER_PRIORITY);
        irq_set = true;
    }
    irq_set_priority(DMA_IRQ_0, 0);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_hw->ints0 = 1u << dma_ctrl;
    dma_channel_set_irq0_enabled((uint)dma_ctrl, true);
    if (transport == VGA_SCAN_PIO) pio_sm_set_enabled(pio, (uint)sm, true);
#if !PICO_RP2040
    else hstx_ctrl_hw->csr |= HSTX_CTRL_CSR_EN_BITS;
#endif
    running = true;
    dma_start_channel_mask(1u << dma_data);
}

uint32_t __not_in_flash_func(vga_scan_lines)(void) { return lines; }
uint32_t vga_scan_mem_bytes(void) { return m ? (uint32_t)sizeof(mem_t) + 4u * cap * px_bytes() : 0; }
