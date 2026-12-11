/*
 * frank-sdk — the catalogue of output modes (frank/video.h): pure C, no SDK
 * headers, so the host tests (tests/video_modes_test.c) build it as it is.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * The rows are pico-amiga's (src/pico/video_modes.c, 16629c5: the numbers
 * pico-speccy proved on its sinks, with 720x480's line count taken from
 * pico-speccy where the two differed by one) and frank-react's 800x600@72.
 * Line counts are totals. A mode has a row per pixel clock the back-ends can
 * make: 25.2 MHz at the 126 MHz multiples (252 / 378 / 504), 27 MHz at 540
 * (pico-speccy's twins), 36 / 37.8 / 50.4 / 33.6 for 800x600. First match
 * wins, so the clock-specific rows come first.
 *
 * What was learnt on the hardware (pico-speccy video_mode_table.h):
 *   - some sinks refuse certain line lengths: at 25.2 MHz an 800-pixel line
 *     with 576 lines is silent on one TV while 816 / 832 / 848 play, and
 *     632 / 633 lines (48.8 Hz) drop on another: the 720-wide rows are 832
 *     pixels, the island inside the 64-pixel hsync;
 *   - 800x600 at 540 MHz on HSTX runs clk_hstx = 540 / 3, an odd divider
 *     with an uneven duty (no DC50 bit on that generator): clean on m2p2
 *     2026-12-11, as is 25.2 MHz at 378 (also / 3), in every line format
 *     (docs/migrations/video-v2.md, open decision 2).
 */
#include "frank/video.h"

#include <stddef.h>

typedef struct {
    uint8_t  mode;
    uint8_t  vbs;     /* 1 << FRANK_VB_* */
    uint16_t mhz;     /* the clk_sys it is for; 0: any the rule allows */
    frank_timing_t t;
} row_t;

#define H  (1u << FRANK_VB_HSTX)
#define P  (1u << FRANK_VB_PIO_LUT | 1u << FRANK_VB_PIO)
#define V  (1u << FRANK_VB_VGA_PIO)
#define VH (1u << FRANK_VB_VGA_HSTX)

static const row_t rows[] = {
    /* ---- clk_sys 540: 25.2 MHz would be 540 / 21.4, so the standard modes run at
     * 27 MHz (540 / 20) on the CEA 576p / 480p lines, 800x600 at 36 (540 / 15) ---- */
    /* 720x576 @50: CEA 576p, 864 x 625, 50.00 Hz, VIC 17 */
    {FRANK_MODE_720x576_50, H | P | V, 540, {27000000, 720, 12, 64, 68, 576, 5, 5, 39, 1, 1, 50, 17}},
    /* 640x480 @60: pico-speccy's [17], 856 x 525, 60.08 Hz */
    {FRANK_MODE_640x480_60, H | P | V, 540, {27000000, 640, 24, 96, 96, 480, 10, 2, 33, 1, 1, 60, 0}},
    /* 640x480 @50: [18], 856 x 646 (Pentagon; fit_frame refits) */
    {FRANK_MODE_640x480_50, H | P, 540, {27000000, 640, 24, 96, 96, 480, 10, 2, 154, 1, 1, 50, 0}},
    /* 720x480 @60: 576p's line, 521 lines ([24]; pico-amiga ran 520), 59.98 Hz */
    {FRANK_MODE_720x480_60, H | P | V, 540, {27000000, 720, 12, 64, 68, 480, 10, 2, 29, 1, 1, 60, 0}},
    /* 800x600 @50 at 36 MHz: 1056 x 682, 49.99 Hz; @60 framed: 960 x 625, 60.00 Hz
     * (a reduced blanking of 160, the island inside its 48 of hsync). clk_hstx 540 / 3. */
    {FRANK_MODE_800x600_50, H | P, 540, {36000000, 800, 40, 128, 88, 600, 1, 4, 77, 1, 1, 50, 0}},
    {FRANK_MODE_800x600_60, H | P, 540, {36000000, 800, 8, 48, 104, 600, 1, 4, 20, 1, 1, 60, 0}},
    /* VGA 800x600 at 36 MHz: VESA 800x600 @56 (1024 x 625), the one monitors know */
    {FRANK_MODE_800x600_50, V, 540, {36000000, 800, 24, 72, 128, 600, 1, 2, 22, 0, 0, 56, 0}},
    {FRANK_MODE_800x600_60, V, 540, {36000000, 800, 24, 72, 128, 600, 1, 2, 22, 0, 0, 56, 0}},

    /* ---- 25.2 MHz: 252 / 10, 378 / 15, 504 / 20 ---- */
    /* 832 x 605, 50.06 Hz: pico-speccy's [5] (hw-proven) */
    {FRANK_MODE_720x576_50, H | P, 0, {25200000, 720, 12, 64, 36, 576, 5, 5, 19, 1, 1, 50, 0}},
    /* VGA: pico-amiga's 880 x 614 at 27 MHz, 49.97 Hz (pico-speccy's PIO row; the
     * re-timed 824 x 626 / 611 at 25.2 MHz is phase 5's: video-v2.md, open decision 1) */
    {FRANK_MODE_720x576_50, V, 0, {27000000, 720, 16, 48, 96, 576, 4, 7, 27, 1, 1, 50, 0}},
    /* VESA 640x480 @60 at 25.2: 800 x 525, 60.0 Hz, VIC 1 */
    {FRANK_MODE_640x480_60, H | P | V | VH, 0, {25200000, 640, 16, 96, 48, 480, 10, 2, 33, 1, 1, 60, 1}},
    /* 640x480 @50: [1], 800 x 645 (Pentagon 48.84 Hz; fit_frame: 48K 629, 128K 630) */
    {FRANK_MODE_640x480_50, H | P, 0, {25200000, 640, 16, 96, 48, 480, 10, 2, 153, 1, 1, 50, 0}},
    /* 832 x 505, 59.98 Hz: 720x576's line, 480 of its lines ([7]; pico-amiga ran 504) */
    {FRANK_MODE_720x480_60, H | P, 0, {25200000, 720, 12, 64, 36, 480, 10, 2, 13, 1, 1, 60, 0}},
    /* VGA: 824 x 510, 59.97 Hz ([7]'s VGA half) */
    {FRANK_MODE_720x480_60, V, 0, {25200000, 720, 16, 48, 40, 480, 20, 2, 8, 1, 1, 60, 0}},

    /* ---- 800x600 ---- */
    /* 1008 x 750, 50.0 Hz ([31], 37.8 MHz = 378 / 10; Pentagon-fitted: 768) */
    {FRANK_MODE_800x600_50, H | P, 378, {37800000, 800, 44, 72, 92, 600, 1, 4, 145, 1, 1, 50, 0}},
    /* 1600 x 630, 50.0 Hz ([39], 50.4 MHz = 252 / 5, 504 / 10; Pentagon-fitted: 645) */
    {FRANK_MODE_800x600_50, H, 0, {50400000, 800, 32, 128, 640, 600, 1, 4, 25, 1, 1, 50, 0}},
    /* PIO at 504: 1056 x 636, 50.03 Hz ([37], 33.6 MHz = 504 / 15; Pentagon-fitted: 652) */
    {FRANK_MODE_800x600_50, P, 504, {33600000, 800, 40, 128, 88, 600, 1, 4, 31, 1, 1, 50, 0}},
    /* VGA: VESA 800x600 @60's line count and rates at 42 MHz (1108 x 628, 60.36 Hz),
     * 252 / 6, 378 / 9, 504 / 12: a monitor knows it, where 800x600 @50 is nobody's
     * mode. On VGA both 800x600 ids are this row. */
    {FRANK_MODE_800x600_50, V, 0, {42000000, 800, 48, 154, 106, 600, 1, 4, 23, 0, 0, 60, 0}},
    {FRANK_MODE_800x600_60, V, 0, {42000000, 800, 48, 154, 106, 600, 1, 4, 23, 0, 0, 60, 0}},
    /* 800x600 @60, framed: 625 lines (VESA's 628 less 3 of back porch) at 37.5 kHz,
     * 60.0 Hz on every row. 378: 1008 px, 800x600 @50's line (37.8 MHz). */
    {FRANK_MODE_800x600_60, H | P, 378, {37800000, 800, 44, 72, 92, 600, 1, 4, 20, 1, 1, 60, 0}},
    /* HSTX at 252 / 504: 1344 px (50.4 MHz) */
    {FRANK_MODE_800x600_60, H, 0, {50400000, 800, 32, 128, 384, 600, 1, 4, 20, 1, 1, 60, 0}},
    /* PIO at 504: 896 px (33.6 MHz), a reduced blanking of 96, the island's 44
     * pixels just inside its 48 of hsync */
    {FRANK_MODE_800x600_60, P, 504, {33600000, 800, 8, 48, 40, 600, 1, 4, 20, 1, 1, 60, 0}},
    /* VESA 800x600 @72 (DMT 0x0A): 50.0 MHz nominal, here 50.4 (1040 x 666 ->
     * 48.46 kHz, 72.8 Hz), +H +V; frank-react's, HSTX at 252 / 504 (clk_hstx 252) */
    {FRANK_MODE_800x600_72, H, 0, {50400000, 800, 56, 120, 64, 600, 37, 6, 23, 0, 0, 72, 0}},
};

static const char *const names[FRANK_MODE_COUNT] = {
    "640x480@60", "640x480@50", "720x480@60", "720x576@50", "800x600@50", "800x600@60", "800x600@72",
};

const char *frank_mode_name(int m) { return m >= 0 && m < FRANK_MODE_COUNT ? names[m] : "?"; }

uint16_t frank_timing_h_total(const frank_timing_t *t) { return (uint16_t)(t->h_active + t->h_fp + t->h_sync + t->h_bp); }
uint16_t frank_timing_v_total(const frank_timing_t *t) { return (uint16_t)(t->v_active + t->v_fp + t->v_sync + t->v_bp); }

uint32_t frank_timing_line_mhz(const frank_timing_t *t) {
    const uint32_t ht = frank_timing_h_total(t);
    return ht ? (uint32_t)(((uint64_t)t->pixel_hz * 1000u + ht / 2) / ht) : 0;
}

uint32_t frank_timing_refresh_mhz(const frank_timing_t *t) {
    const uint32_t ht = frank_timing_h_total(t), vt = frank_timing_v_total(t);
    return ht && vt ? (uint32_t)(((uint64_t)t->pixel_hz * 1000u + (uint64_t)ht * vt / 2) / ((uint64_t)ht * vt)) : 0;
}

/* can back-end vb make this pixel clock from clk_sys mhz? */
static bool clock_ok(int vb, unsigned mhz, uint32_t pixel_hz) {
    const uint64_t sys = (uint64_t)mhz * 1000000u;
    if (!mhz || !pixel_hz) return false;
    switch (vb) {
    case FRANK_VB_HSTX:
    case FRANK_VB_VGA_HSTX: {
        /* clk_hstx = clk_sys / 1..4 (an integer field), five of its cycles a pixel */
        if (sys % pixel_hz) return false;
        const uint64_t k = sys / pixel_hz;
        return k % 5 == 0 && k / 5 >= 1 && k / 5 <= 4;
    }
    case FRANK_VB_PIO_LUT:
    case FRANK_VB_PIO: {
        /* 10 PIO cycles a pixel at a divider of a whole or half number >= 1 */
        if ((sys * 2) % pixel_hz) return false;
        const uint64_t k2 = sys * 2 / pixel_hz;
        return k2 % 10 == 0 && k2 >= 20;
    }
    case FRANK_VB_VGA_PIO:
        /* the PIO's 16.8 divider, quantised to 1/16 (pico-speccy vga.c): any
         * divider of 2 or more; a fractional one (27 MHz at 252: 9.33 ->
         * 9.3125) runs the row a little off its nominal pixel clock, rounded
         * to a step that keeps a line a whole number of clk_sys cycles, else
         * the stretched pixels wander down the screen (pico-amiga) */
        return sys >= 2 * (uint64_t)pixel_hz;
    default:
        return false;
    }
}

bool frank_timing_check(const frank_timing_t *t, int vb, unsigned mhz) {
    if (!t || !t->h_active || !t->v_active || !t->h_sync || !t->v_sync) return false;
    if (t->h_active % 4 || frank_timing_h_total(t) % 2) return false;   /* the DMA moves words */
    if (t->h_active > 2048 || frank_timing_v_total(t) > 2048) return false;
    return clock_ok(vb, mhz, t->pixel_hz);
}

bool frank_video_timing(int m, int vb, unsigned mhz, frank_timing_t *t) {
    if (m < 0 || m >= FRANK_MODE_COUNT || vb < 0 || vb > 7) return false;
    /* the existing single-mode back-ends: their one mode only */
    if ((vb == FRANK_VB_PIO || vb == FRANK_VB_VGA_HSTX) && m != FRANK_MODE_640x480_60) return false;
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        const row_t *r = &rows[i];
        if (r->mode != m || !(r->vbs & (1u << vb)) || (r->mhz && r->mhz != mhz)) continue;
        if (!clock_ok(vb, mhz, r->t.pixel_hz)) continue;
        if (t) *t = r->t;
        return true;
    }
    return false;
}

bool frank_timing_fit(frank_timing_t *t, uint32_t frame_ns) {
    if (!t || !frame_ns || t->hz != 50) return false;
    const uint64_t ht = frank_timing_h_total(t);
    /* lines = pixel_hz x frame / line, rounded */
    const uint64_t num = (uint64_t)t->pixel_hz * frame_ns;
    const uint64_t den = ht * 1000000000ull;
    uint32_t lines = (uint32_t)((num + den / 2) / den);
    /* a machine whose frame is shorter than the picture can hold gets the
     * fewest lines that still carry vertical blanking: slightly slow, not broken */
    const uint32_t least = (uint32_t)t->v_active + t->v_fp + t->v_sync + 6;
    if (lines < least) lines = least;
    if (lines > 2048) lines = 2048;
    t->v_bp = (uint16_t)(lines - t->v_active - t->v_fp - t->v_sync);
    return true;
}
