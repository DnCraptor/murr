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
 * (pico-speccy's twins), 31.5 / 26.25 MHz on HSTX at 630, 36 / 37.8 / 50.4 / 33.6 for 800x600. First match
 * wins, so the clock-specific rows come first.
 *
 * The 75 / 90 Hz set and the big modes are pico-speccy's video_mode_table.h
 * rows [9]..[16], [26]..[29], [32]..[37], [42], [43] and the 1440x480 pair
 * (its h_* are bytes of two pixels, its v_total the last line): the 50 Hz
 * ones carry the Pentagon line count, fit_frame() refits them per machine.
 * HSTX rules the porches: the data island (36 px) and its preamble (8) sit
 * in the hsync, so hsync >= 44; the video preamble and guard band (10) in the
 * back porch, so h_bp >= 10 (1280x720 at 50.4 MHz: pico-speccy's 2 / 48 / 14
 * is 4 / 48 / 12 here, 64 px of blanking as there).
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
#define TV (1u << FRANK_VB_SOFTTV | 1u << FRANK_VB_TV)
#define TF (1u << FRANK_VB_TFT)

static const row_t rows[] = {
    /* ---- clk_sys 630 (pico-speccy's 630 MHz, video_mode_table.h's twins): PIO
     * HDMI runs the 25.2 MHz rows below at divider 2.5, VGA PIO at 25 / 30, so
     * only HSTX needs rows of its own. clk_hstx is clk_sys / 1..4: 630 / 4 =
     * 157.5 MHz. HDMI: 31.5 MHz (five cycles a pixel), every line 1.25x the
     * 25.2 MHz one's (1000 / 1040 px), the same line rate and count, the
     * blanking grown. VGA: 26.25 MHz (k 6), the line chosen for the 25.2 MHz
     * rows' line rate (832 / 1048 / 856 px). The big modes and 75 / 90 Hz are
     * not offered at 630. ---- */
    {FRANK_MODE_640x480_60, H, 630, {31500000, 640, 80, 120, 160, 480, 10, 2, 33, 1, 1, 60, 0}},
    {FRANK_MODE_640x480_50, H, 630, {31500000, 640, 80, 120, 160, 480, 10, 2, 153, 1, 1, 50, 0}},
    {FRANK_MODE_720x576_50, H, 630, {31500000, 720, 32, 128, 160, 576, 5, 5, 19, 1, 1, 50, 0}},
    {FRANK_MODE_720x480_60, H, 630, {31500000, 720, 32, 128, 160, 480, 10, 2, 13, 1, 1, 60, 0}},
    {FRANK_MODE_640x480_60, VH, 630, {26250000, 640, 16, 96, 80, 480, 10, 2, 34, 1, 1, 60, 0}},
    {FRANK_MODE_640x480_50, VH, 630, {26250000, 640, 92, 120, 196, 480, 10, 2, 21, 1, 1, 50, 0}},
    {FRANK_MODE_720x576_50, VH, 630, {26250000, 720, 20, 52, 64, 576, 4, 6, 26, 1, 1, 50, 0}},
    {FRANK_MODE_720x480_60, VH, 630, {26250000, 720, 20, 52, 64, 480, 20, 2, 9, 1, 1, 60, 0}},
    /* ---- clk_sys 540: 25.2 MHz would be 540 / 21.4, so the standard modes run at
     * 27 MHz (540 / 20) on the CEA 576p / 480p lines, 800x600 at 36 (540 / 15) ---- */
    /* 720x576 @50: CEA 576p, 864 x 625, 50.00 Hz, VIC 17 */
    {FRANK_MODE_720x576_50, H | P | V | VH, 540, {27000000, 720, 12, 64, 68, 576, 5, 5, 39, 1, 1, 50, 17}},
    /* 640x480 @60: pico-speccy's [17], 856 x 525, 60.08 Hz */
    {FRANK_MODE_640x480_60, H | P | V | VH, 540, {27000000, 640, 24, 96, 96, 480, 10, 2, 33, 1, 1, 60, 0}},
    /* 640x480 @50: [18], 856 x 646 (Pentagon; fit_frame refits) */
    {FRANK_MODE_640x480_50, H | P, 540, {27000000, 640, 24, 96, 96, 480, 10, 2, 154, 1, 1, 50, 0}},
    /* VGA: the 21 MHz row's 25.0 kHz line at 27 MHz (x 9 / 7: 1080 x 512, Pentagon
     * 48.828 Hz exactly); the picture 640 of 1080, so narrower on the monitor */
    {FRANK_MODE_640x480_50, V | VH, 540, {27000000, 640, 140, 124, 176, 480, 10, 2, 20, 1, 1, 50, 0}},
    /* 720x480 @60: 576p's line, 521 lines ([24]; pico-amiga ran 520), 59.98 Hz */
    {FRANK_MODE_720x480_60, H | P | V | VH, 540, {27000000, 720, 12, 64, 68, 480, 10, 2, 29, 1, 1, 60, 0}},
    /* 800x600 @50 at 36 MHz: 1056 x 682, 49.99 Hz; @60 framed: 960 x 625, 60.00 Hz
     * (a reduced blanking of 160, the island inside its 48 of hsync). clk_hstx 540 / 3. */
    {FRANK_MODE_800x600_50, H | P, 540, {36000000, 800, 40, 128, 88, 600, 1, 4, 77, 1, 1, 50, 0}},
    {FRANK_MODE_800x600_60, H | P, 540, {36000000, 800, 8, 48, 104, 600, 1, 4, 20, 1, 1, 60, 0}},
    /* VGA 800x600 at 36 MHz: VESA 800x600 @56 (1024 x 625), the one monitors know */
    {FRANK_MODE_800x600_50, V | VH, 540, {36000000, 800, 24, 72, 128, 600, 1, 2, 22, 0, 0, 56, 0}},
    {FRANK_MODE_800x600_60, V | VH, 540, {36000000, 800, 24, 72, 128, 600, 1, 2, 22, 0, 0, 56, 0}},
    /* the big modes at 540: 54 MHz (540 / 10, clk_hstx 270) */
    /* 1024x768: [26] / [27], 1152 x 794, 59.04 Hz fixed (no 50 Hz count fits) */
    {FRANK_MODE_1024x768, H | P, 540, {54000000, 1024, 16, 64, 48, 768, 3, 6, 17, 1, 1, 59, 0}},
    /* 1280x720: [33], 1440 x 768 (Pentagon), +H +V as CEA 720p */
    {FRANK_MODE_1280x720_50, H | P, 540, {54000000, 1280, 64, 66, 30, 720, 5, 5, 38, 0, 0, 50, 0}},
    /* 1440x576: [35], CEA 1440x576p50's line (1728 px), VIC 30; 640 lines (Pentagon; 625 for the 128K) */
    {FRANK_MODE_1440x576_50, H | P, 540, {54000000, 1440, 24, 126, 138, 576, 5, 5, 54, 1, 1, 50, 30}},
    /* 1440x480 @60: CEA 1440x480p60 (1716 x 525, 59.94 Hz), VIC 15 */
    {FRANK_MODE_1440x480_60, H | P, 540, {54000000, 1440, 36, 126, 114, 480, 9, 6, 30, 1, 1, 60, 15}},

    /* ---- clk_sys 378: the 75 / 90 Hz set at 37.8 MHz (378 / 10) and the modes
     * only clk_hstx = 378 / 1 (75.6 MHz) can make ---- */
    /* [9] 640x480 @90: 800 x 525, 90.00 Hz; [10] @75: 800 x 645 (Pentagon 73.3 Hz; fit_frame) */
    {FRANK_MODE_640x480_90, H | P, 378, {37800000, 640, 16, 96, 48, 480, 10, 2, 33, 1, 1, 90, 0}},
    {FRANK_MODE_640x480_75, H | P, 378, {37800000, 640, 16, 96, 48, 480, 10, 2, 153, 1, 1, 75, 0}},
    /* [16] 720x480 @90: 832 x 505, 89.97 Hz; [13] 720x576 @75: 832 x 620 (Pentagon 73.3 Hz) */
    {FRANK_MODE_720x480_90, H | P, 378, {37800000, 720, 12, 64, 36, 480, 10, 2, 13, 1, 1, 90, 0}},
    {FRANK_MODE_720x576_75, H | P, 378, {37800000, 720, 12, 64, 36, 576, 5, 5, 34, 1, 1, 75, 0}},
    /* [36] / [37] 1024x768 at 75.6 MHz: 1920 x 806 (Pentagon), the blanking in the back porch */
    {FRANK_MODE_1024x768, H, 378, {75600000, 1024, 32, 128, 736, 768, 3, 6, 29, 1, 1, 50, 0}},
    /* [42] 1280x720 at 75.6 MHz: CEA 720p50's 1980-px line, 782 lines (Pentagon) */
    {FRANK_MODE_1280x720_50, H, 378, {75600000, 1280, 32, 64, 604, 720, 5, 5, 52, 0, 0, 50, 0}},
    /* [43] 1280x720 @60 at 75.6 MHz: 1680 x 750, 60.00 Hz */
    {FRANK_MODE_1280x720_60, H, 378, {75600000, 1280, 32, 64, 304, 720, 5, 5, 20, 0, 0, 60, 0}},

    /* ---- the big modes at 50.4 MHz: 252 / 5 (HSTX), 504 / 10 (HSTX, PIO) ---- */
    /* [28] 1024x768: 1280 x 806 (Pentagon), -H -V as VESA XGA */
    {FRANK_MODE_1024x768, H | P, 0, {50400000, 1024, 16, 96, 144, 768, 3, 6, 29, 1, 1, 50, 0}},
    /* [32] 1280x720: 1344 x 768 (Pentagon), 64 px of blanking */
    {FRANK_MODE_1280x720_50, H | P, 0, {50400000, 1280, 4, 48, 12, 720, 5, 5, 38, 0, 0, 50, 0}},
    /* [34] 1440x576: 1614 x 640 (Pentagon) */
    {FRANK_MODE_1440x576_50, H | P, 0, {50400000, 1440, 42, 72, 60, 576, 5, 5, 54, 1, 1, 50, 0}},
    /* 1440x480 @60: 1602 x 525, 59.93 Hz */
    {FRANK_MODE_1440x480_60, H | P, 0, {50400000, 1440, 30, 72, 60, 480, 9, 6, 30, 1, 1, 60, 0}},

    /* ---- 25.2 MHz: 252 / 10, 378 / 15, 504 / 20 ---- */
    /* 832 x 605, 50.06 Hz: pico-speccy's [5] (hw-proven) */
    {FRANK_MODE_720x576_50, H | P, 0, {25200000, 720, 12, 64, 36, 576, 5, 5, 19, 1, 1, 50, 0}},
    /* VGA: pico-speccy's re-timed 720-wide line ([4]..[6] on HSTX), 824 x 611 at
     * 25.2 MHz (126 / 5, a whole divider at 252 / 378 / 504), 50.05 Hz, 30.58 kHz
     * (the 27 MHz 880-px line's within 0.3 %): fit_frame gives the Pentagon 626,
     * the 48K and 128K 611. The 27 MHz / 880 row retired (the owner, 2026-12-13:
     * video-v2.md open decision 1): its refresh was 0.3 % off on PIO and fit_frame
     * could not derive its line counts. */
    {FRANK_MODE_720x576_50, V | VH, 0, {25200000, 720, 16, 48, 40, 576, 4, 6, 25, 1, 1, 50, 0}},
    /* VESA 640x480 @60 at 25.2: 800 x 525, 60.0 Hz, VIC 1 */
    {FRANK_MODE_640x480_60, H | P | V | VH, 0, {25200000, 640, 16, 96, 48, 480, 10, 2, 33, 1, 1, 60, 1}},
    /* 640x480 @50: [1], 800 x 645 (Pentagon 48.84 Hz; fit_frame: 48K 629, 128K 630) */
    {FRANK_MODE_640x480_50, H | P, 0, {25200000, 640, 16, 96, 48, 480, 10, 2, 153, 1, 1, 50, 0}},
    /* VGA: pico-speccy's re-timed [1]..[3], 840 x 512 at 21 MHz (126 / 6), the 25.0 kHz
     * line of the 19.89 MHz row it replaces (retired with it, 2026-12-13), so the
     * vertical geometry stays: Pentagon 48.828 Hz exactly, fit_frame 48K 499, 128K 500 */
    {FRANK_MODE_640x480_50, V | VH, 0, {21000000, 640, 36, 96, 68, 480, 10, 2, 20, 1, 1, 50, 0}},
    /* 832 x 505, 59.98 Hz: 720x576's line, 480 of its lines ([7]; pico-amiga ran 504) */
    {FRANK_MODE_720x480_60, H | P, 0, {25200000, 720, 12, 64, 36, 480, 10, 2, 13, 1, 1, 60, 0}},
    /* VGA: 824 x 510, 59.97 Hz ([7]'s VGA half) */
    {FRANK_MODE_720x480_60, V | VH, 0, {25200000, 720, 16, 48, 40, 480, 20, 2, 8, 1, 1, 60, 0}},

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
    {FRANK_MODE_800x600_50, V | VH, 0, {42000000, 800, 48, 154, 106, 600, 1, 4, 23, 0, 0, 60, 0}},
    {FRANK_MODE_800x600_60, V | VH, 0, {42000000, 800, 48, 154, 106, 600, 1, 4, 23, 0, 0, 60, 0}},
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

    /* ---- the single-output displays: 320 x 240, nominal rows (the drivers
     * keep their own line counts and clocks; these say the picture and the
     * field, so that frame_lines() and frank_video_lines() pace by it) ---- */
    /* PAL: 64 us lines (480 at 7.5 MHz), a 312-line field, 50.08 Hz */
    {FRANK_MODE_TV_PAL, TV, 0, {7500000, 320, 24, 36, 100, 240, 30, 3, 39, 1, 1, 50, 0}},
    /* NTSC: 63.6 us lines, a 262-line field, 60.05 Hz */
    {FRANK_MODE_TV_NTSC, TV, 0, {7552000, 320, 24, 36, 100, 240, 6, 3, 13, 1, 1, 60, 0}},
    /* the TFT: 320 x 240 pushed, about 50 a second at 62.5 MHz SPI */
    {FRANK_MODE_TFT_320x240, TF, 0, {4216000, 320, 4, 4, 12, 240, 1, 1, 6, 0, 0, 50, 0}},
};

static const char *const names[FRANK_MODE_COUNT] = {
    "640x480@60", "640x480@50", "720x480@60", "720x576@50", "800x600@50", "800x600@60", "800x600@72",
    "640x480@90", "640x480@75", "720x480@90", "720x576@75",
    "1024x768", "1280x720@50", "1280x720@60", "1440x576@50", "1440x480@60",
    "TV PAL", "TV NTSC", "TFT 320x240",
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

static uint64_t gcd64(uint64_t a, uint64_t b) {
    while (b) {
        const uint64_t r = a % b;
        a = b;
        b = r;
    }
    return a;
}

/* HDMI 1.4 7.2: 128 fs = f_TMDS x N / CTS. The sink rebuilds the rate from
 * the two numbers, so a CTS rounded off plays the ring that much fast or slow
 * against the credit the source keeps from the pixel clock (33.6 MHz at
 * 44.1 kHz: 37333.33, 9 ppm, a sample every 2.5 s gone from the sink's FIFO).
 * A real source measures CTS and lets it wander; ours is fixed, so N moves
 * instead: the recommended N when CTS comes out whole, else the multiple of
 * 128 fs / gcd(f, 128 fs) nearest to it within 128 fs / 1500 .. / 300. None
 * there (no row of the catalogue): the recommended N, CTS rounded. */
bool frank_hdmi_acr(uint32_t pixel_hz, uint32_t fs, uint32_t *n_out, uint32_t *cts_out) {
    uint32_t n;
    switch (fs) {
    case 32000: n = 4096; break;
    case 44100: n = 6272; break;
    case 48000: n = 6144; break;
    default: return false;
    }
    const uint64_t d = 128u * (uint64_t)fs;
    if (pixel_hz && (uint64_t)pixel_hz * n % d) {
        const uint64_t step = d / gcd64(pixel_hz, d);
        const uint64_t lo = (d + 1499u) / 1500u, hi = d / 300u;
        const uint64_t below = (uint64_t)n / step * step, above = below + step;
        uint64_t best = 0;
        if (below >= lo && below) best = below;
        if (above <= hi && (!best || above - n < n - best)) best = above;
        if (best) n = (uint32_t)best;
    }
    if (n_out) *n_out = n;
    if (cts_out) *cts_out = (uint32_t)(((uint64_t)pixel_hz * n + d / 2) / d);
    return true;
}

/* IEC 60958-3 channel status bits 24-27, the sampling frequency */
uint32_t frank_iec_rate_code(uint32_t fs) { return fs == 48000 ? 0x2u : fs == 32000 ? 0x3u : 0x0u; }

/* VGA on HSTX (vga_scan.c, pico-speccy's vga_hstx.c): a word a pixel held k
 * clk_hstx cycles, the four PWM phases k / 2 cycles each. clk_hstx is clk_sys
 * / 1..4 (a two-bit field, no fraction); an even divider first (the generator
 * has no DC50 bit: an odd one skews the phase weights), the fastest clock at
 * most 180 MHz (more levels a channel: 21 MHz at 504 is 126 / 6, not 168 / 8). */
bool frank_vga_hstx_div(uint32_t sys_hz, uint32_t pixel_hz, int *div, int *k) {
    static const int order[] = {2, 4, 1, 3};
    if (!sys_hz || !pixel_hz) return false;
    for (int i = 0; i < 4; i++) {
        const uint32_t d = (uint32_t)order[i];
        if (sys_hz % d) continue;
        const uint32_t c = sys_hz / d;
        if (c > 180000000u || c % pixel_hz) continue;
        const uint32_t kk = c / pixel_hz;
        if (kk < 1 || kk > 32) continue;
        if (div) *div = (int)d;
        if (k) *k = (int)kk;
        return true;
    }
    return false;
}

/* can back-end vb make this pixel clock from clk_sys mhz? */
static bool clock_ok(int vb, unsigned mhz, uint32_t pixel_hz) {
    const uint64_t sys = (uint64_t)mhz * 1000000u;
    if (!mhz || !pixel_hz) return false;
    switch (vb) {
    case FRANK_VB_VGA_HSTX: {
        int div, k;
        return frank_vga_hstx_div((uint32_t)sys, pixel_hz, &div, &k);
    }
    case FRANK_VB_HSTX: {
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
    case FRANK_VB_SOFTTV:   /* the encoder's own clock (frank_video.c: 504 MHz on the RP2350) */
    case FRANK_VB_TV:       /* a fractional divider: the TV takes it */
    case FRANK_VB_TFT:      /* the SPI's clock, not a pixel clock */
        return true;
    default:
        return false;
    }
}

bool frank_timing_check(const frank_timing_t *t, int vb, unsigned mhz) {
    if (!t || !t->h_active || !t->v_active || !t->h_sync || !t->v_sync) return false;
    if (t->h_active % 4 || frank_timing_h_total(t) % 2) return false;   /* the DMA moves words */
    if (t->h_active > 2048 || frank_timing_v_total(t) > 2048) return false;
    /* HSTX: the data island and its preamble in the hsync, the video preamble
     * and guard band in the back porch; a run is a 12-bit count */
    if (vb == FRANK_VB_HSTX && (t->h_sync < 44 || t->h_bp < 10 || t->h_bp + t->h_active > 4095)) return false;
    /* PIO LUT: the same island and lead, in slots of two pixels (every field even) */
    if (vb == FRANK_VB_PIO_LUT && (t->h_sync < 44 || t->h_bp < 10 || ((t->h_fp | t->h_sync | t->h_bp) & 1)))
        return false;
    return clock_ok(vb, mhz, t->pixel_hz);
}

bool frank_video_timing(int m, int vb, unsigned mhz, frank_timing_t *t) {
    if (m < 0 || m >= FRANK_MODE_COUNT || vb < 0 || vb > 7) return false;
    /* the existing single-mode back-ends: their one mode only */
    if (vb == FRANK_VB_PIO && m != FRANK_MODE_640x480_60) return false;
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
    if (!t || !frame_ns || (t->hz != 50 && t->hz != 75)) return false;
    const uint64_t ht = frank_timing_h_total(t);
    /* lines = pixel_hz x frame / line, rounded; a 75 Hz row runs 1.5 frames
     * in the machine's one */
    const uint64_t num = (uint64_t)t->pixel_hz * frame_ns * (t->hz == 75 ? 2u : 1u);
    const uint64_t den = ht * 1000000000ull * (t->hz == 75 ? 3u : 1u);
    uint32_t lines = (uint32_t)((num + den / 2) / den);
    /* a machine whose frame is shorter than the picture can hold gets the
     * fewest lines that still carry vertical blanking: slightly slow, not broken */
    const uint32_t least = (uint32_t)t->v_active + t->v_fp + t->v_sync + 6;
    if (lines < least) lines = least;
    if (lines > 2048) lines = 2048;
    t->v_bp = (uint16_t)(lines - t->v_active - t->v_fp - t->v_sync);
    return true;
}
