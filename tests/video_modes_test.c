/*
 * frank-sdk — the mode catalogue checked on the host (drivers/video/frank_video_modes.c).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * Every row at every clock: the back-end's clock rule, the totals, the
 * refresh against the nominal; the numbers both projects proved on their
 * sinks (pico-speccy video_mode_table.h, pico-amiga video_modes.c); the
 * per-machine fit against pico-speccy's hand-chosen line counts.
 */
#include "frank/video.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const unsigned clocks[] = {252, 378, 504, 540, 630};
#define N_CLOCKS (sizeof clocks / sizeof clocks[0])
static const char *const vb_name[] = {"hstx", "pio_lut", "pio", "vga_pio", "vga_hstx", "softtv", "tv", "tft"};

/* a row (mode m, back-end vb, clock mhz) exists and has these totals */
static void expect(int m, int vb, unsigned mhz, unsigned ht, unsigned vt, uint32_t pixel_hz) {
    frank_timing_t t;
    const bool ok = frank_video_timing(m, vb, mhz, &t);
    CHECK(ok, "%s on %s at %u: no row", frank_mode_name(m), vb_name[vb], mhz);
    if (!ok) return;
    CHECK(frank_timing_h_total(&t) == ht && frank_timing_v_total(&t) == vt && t.pixel_hz == pixel_hz,
          "%s on %s at %u: %u x %u at %lu Hz, wanted %u x %u at %lu", frank_mode_name(m), vb_name[vb], mhz,
          frank_timing_h_total(&t), frank_timing_v_total(&t), (unsigned long)t.pixel_hz, ht, vt, (unsigned long)pixel_hz);
}

static void expect_none(int m, int vb, unsigned mhz) {
    CHECK(!frank_video_timing(m, vb, mhz, NULL), "%s on %s at %u: a row where none should be", frank_mode_name(m), vb_name[vb], mhz);
}

/* the fitted line count of mode m on vb at mhz for a frame of frame_ns */
static void expect_fit(int m, int vb, unsigned mhz, uint32_t frame_ns, unsigned lines) {
    frank_timing_t t;
    if (!frank_video_timing(m, vb, mhz, &t)) { CHECK(0, "%s on %s at %u: no row to fit", frank_mode_name(m), vb_name[vb], mhz); return; }
    CHECK(frank_timing_fit(&t, frame_ns), "fit refused");
    CHECK(frank_timing_v_total(&t) == lines, "%s on %s at %u fitted to %lu ns: %u lines, wanted %u (%u.%03u Hz)",
          frank_mode_name(m), vb_name[vb], mhz, (unsigned long)frame_ns, frank_timing_v_total(&t), lines,
          frank_timing_refresh_mhz(&t) / 1000, frank_timing_refresh_mhz(&t) % 1000);
}

/* the emulated frames, in ns: Pentagon 71680 T at 3.5 MHz, 48K 69888 T, 128K 70908 T at 3.5469 MHz */
#define PENTAGON_NS 20480000u
#define ZX48_NS     19968000u
#define ZX128_NS    19991543u
#define PAL_NS      20000000u

int main(void) {
    /* every row answered at every clock passes its own rule and is sane */
    int answered = 0;
    for (int m = 0; m < FRANK_MODE_COUNT; m++)
        for (int vb = 0; vb < 8; vb++)
            for (unsigned c = 0; c < N_CLOCKS; c++) {
                frank_timing_t t;
                if (!frank_video_timing(m, vb, clocks[c], &t)) continue;
                answered++;
                CHECK(frank_timing_check(&t, vb, clocks[c]), "%s on %s at %u fails its own check", frank_mode_name(m), vb_name[vb], clocks[c]);
                const uint32_t hz = frank_timing_refresh_mhz(&t);
                /* a 50 Hz row ships at the Pentagon's 48.8 or at 50, a 75 Hz one at 1.5x
                 * that (73.2) or 75; 60 / 56 / 59 / 72 / 90 within 1.5 % */
                const uint32_t lo = t.hz == 50 ? 48700 : t.hz == 75 ? 73000 : t.hz * 1000 - t.hz * 15, hi = t.hz * 1000 + t.hz * 15;
                CHECK(hz >= lo && hz <= hi, "%s on %s at %u: %u.%03u Hz for a %u Hz row", frank_mode_name(m), vb_name[vb],
                      clocks[c], hz / 1000, hz % 1000, t.hz);
                CHECK(t.v_bp >= 6 && t.h_bp >= 10 && t.h_fp >= 4, "%s on %s at %u: porches", frank_mode_name(m), vb_name[vb], clocks[c]);
                if (vb == FRANK_VB_HSTX) {
                    const uint32_t div = clocks[c] * 1000000u / (5u * t.pixel_hz);
                    CHECK(div >= 1 && div <= 4, "clk_hstx divider %u", div);
                }
            }
    CHECK(answered > 40, "only %d rows answered", answered);
    /* the single-mode back-end answers 640x480@60 only */
    for (int m = 1; m < FRANK_MODE_COUNT; m++) expect_none(m, FRANK_VB_PIO, 504);
    expect(FRANK_MODE_640x480_60, FRANK_VB_PIO, 504, 800, 525, 25200000);
    for (int vb = FRANK_VB_SOFTTV; vb <= FRANK_VB_TFT; vb++) expect_none(FRANK_MODE_640x480_60, vb, 504);
    /* the single-output displays: their own rows, no one else's */
    for (unsigned c = 0; c < N_CLOCKS; c++) {
        expect(FRANK_MODE_TV_PAL, FRANK_VB_SOFTTV, clocks[c], 480, 312, 7500000);
        expect(FRANK_MODE_TV_PAL, FRANK_VB_TV, clocks[c], 480, 312, 7500000);
        expect(FRANK_MODE_TV_NTSC, FRANK_VB_TV, clocks[c], 480, 262, 7552000);
        expect(FRANK_MODE_TFT_320x240, FRANK_VB_TFT, clocks[c], 340, 248, 4216000);
        expect_none(FRANK_MODE_TFT_320x240, FRANK_VB_TV, clocks[c]);
        for (int vb = FRANK_VB_HSTX; vb <= FRANK_VB_VGA_HSTX; vb++) {
            expect_none(FRANK_MODE_TV_PAL, vb, clocks[c]);
            expect_none(FRANK_MODE_TFT_320x240, vb, clocks[c]);
        }
    }

    /* the standard set (video-v2.md, "The timings") */
    for (unsigned c = 0; c < 3; c++) {
        expect(FRANK_MODE_640x480_60, FRANK_VB_HSTX, clocks[c], 800, 525, 25200000);
        expect(FRANK_MODE_640x480_60, FRANK_VB_PIO_LUT, clocks[c], 800, 525, 25200000);
        expect(FRANK_MODE_640x480_60, FRANK_VB_VGA_PIO, clocks[c], 800, 525, 25200000);
        expect(FRANK_MODE_640x480_50, FRANK_VB_HSTX, clocks[c], 800, 645, 25200000);
        expect(FRANK_MODE_720x480_60, FRANK_VB_HSTX, clocks[c], 832, 505, 25200000);
        expect(FRANK_MODE_720x480_60, FRANK_VB_VGA_PIO, clocks[c], 824, 510, 25200000);
        expect(FRANK_MODE_720x576_50, FRANK_VB_HSTX, clocks[c], 832, 605, 25200000);
        expect(FRANK_MODE_720x576_50, FRANK_VB_PIO_LUT, clocks[c], 832, 605, 25200000);
        expect(FRANK_MODE_720x576_50, FRANK_VB_VGA_PIO, clocks[c], 824, 611, 25200000);
        expect(FRANK_MODE_640x480_50, FRANK_VB_VGA_PIO, clocks[c], 840, 512, 21000000);
        expect(FRANK_MODE_800x600_50, FRANK_VB_VGA_PIO, clocks[c], 1108, 628, 42000000);
    }
    /* VGA on HSTX (vga_scan's PWM): the same rows, at every clock but 630 (its own
     * 26.25 MHz rows, below) */
    for (unsigned c = 0; c < 4; c++) {
        static const int vga_modes[] = {FRANK_MODE_640x480_60, FRANK_MODE_640x480_50, FRANK_MODE_720x480_60,
                                        FRANK_MODE_720x576_50, FRANK_MODE_800x600_50, FRANK_MODE_800x600_60};
        for (unsigned i = 0; i < sizeof vga_modes / sizeof vga_modes[0]; i++) {
            frank_timing_t a, b;
            const bool pa = frank_video_timing(vga_modes[i], FRANK_VB_VGA_PIO, clocks[c], &a);
            const bool hb = frank_video_timing(vga_modes[i], FRANK_VB_VGA_HSTX, clocks[c], &b);
            CHECK(pa && hb && a.pixel_hz == b.pixel_hz && frank_timing_h_total(&a) == frank_timing_h_total(&b),
                  "%s at %u: VGA PIO and HSTX rows differ", frank_mode_name(vga_modes[i]), clocks[c]);
            if (!pa) continue;
            /* vga_scan: a line in words of four pixels, hsync first, the picture word-aligned */
            CHECK(frank_timing_h_total(&a) % 4 == 0 && (a.h_sync + a.h_bp) % 4 == 0,
                  "%s at %u: the line is not in words", frank_mode_name(vga_modes[i]), clocks[c]);
            /* the PIO: a whole divider at the standard clocks (540's 27 / 36 MHz rows too) */
            CHECK((clocks[c] * 1000000u) % a.pixel_hz == 0, "%s at %u: a fractional PIO divider",
                  frank_mode_name(vga_modes[i]), clocks[c]);
        }
    }
    {
        int d = 0, k = 0;
        CHECK(frank_vga_hstx_div(504000000, 21000000, &d, &k) && d == 4 && k == 6, "21 MHz at 504: %d / %d", d, k);
        CHECK(frank_vga_hstx_div(252000000, 21000000, &d, &k) && d == 2 && k == 6, "21 MHz at 252: %d / %d", d, k);
        CHECK(frank_vga_hstx_div(252000000, 25200000, &d, &k) && d == 2 && k == 5, "25.2 MHz at 252: %d / %d", d, k);
        CHECK(frank_vga_hstx_div(378000000, 25200000, &d, &k) && d == 3 && k == 5, "25.2 MHz at 378: %d / %d", d, k);
        CHECK(frank_vga_hstx_div(504000000, 42000000, &d, &k) && d == 4 && k == 3, "42 MHz at 504: %d / %d", d, k);
        CHECK(frank_vga_hstx_div(540000000, 36000000, &d, &k) && d == 3 && k == 5, "36 MHz at 540: %d / %d", d, k);
        CHECK(!frank_vga_hstx_div(504000000, 19890000, &d, &k), "19.89 MHz has no HSTX divider");
    }
    expect(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 540, 856, 525, 27000000);
    /* 630 (pico-speccy's): PIO at divider 2.5 / 25 / 30, HSTX's own twins, no big
     * modes and no 75 / 90 Hz */
    expect(FRANK_MODE_640x480_60, FRANK_VB_PIO_LUT, 630, 800, 525, 25200000);
    expect(FRANK_MODE_720x576_50, FRANK_VB_PIO_LUT, 630, 832, 605, 25200000);
    expect(FRANK_MODE_640x480_50, FRANK_VB_VGA_PIO, 630, 840, 512, 21000000);
    expect(FRANK_MODE_720x576_50, FRANK_VB_VGA_PIO, 630, 824, 611, 25200000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_VGA_PIO, 630, 1108, 628, 42000000);
    expect(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 630, 1000, 525, 31500000);
    expect(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 630, 1000, 645, 31500000);
    expect(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 630, 1040, 605, 31500000);
    expect(FRANK_MODE_720x480_60, FRANK_VB_HSTX, 630, 1040, 505, 31500000);
    expect(FRANK_MODE_640x480_60, FRANK_VB_VGA_HSTX, 630, 832, 526, 26250000);
    expect(FRANK_MODE_640x480_50, FRANK_VB_VGA_HSTX, 630, 1048, 513, 26250000);
    expect(FRANK_MODE_720x576_50, FRANK_VB_VGA_HSTX, 630, 856, 612, 26250000);
    expect(FRANK_MODE_720x480_60, FRANK_VB_VGA_HSTX, 630, 856, 511, 26250000);
    {
        static const int none630[] = {FRANK_MODE_800x600_50, FRANK_MODE_800x600_60, FRANK_MODE_800x600_72, FRANK_MODE_640x480_90,
                                      FRANK_MODE_640x480_75, FRANK_MODE_720x480_90, FRANK_MODE_720x576_75, FRANK_MODE_1024x768,
                                      FRANK_MODE_1280x720_50, FRANK_MODE_1280x720_60, FRANK_MODE_1440x576_50, FRANK_MODE_1440x480_60};
        for (unsigned i = 0; i < sizeof none630 / sizeof none630[0]; i++) {
            expect_none(none630[i], FRANK_VB_HSTX, 630);
            expect_none(none630[i], FRANK_VB_PIO_LUT, 630);
        }
        int d = 0, k = 0;
        CHECK(frank_vga_hstx_div(630000000, 26250000, &d, &k) && d == 4 && k == 6, "26.25 MHz at 630: %d / %d", d, k);
    }
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 630, PENTAGON_NS, 645);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 630, ZX48_NS, 629);
    expect(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 540, 856, 646, 27000000);
    expect(FRANK_MODE_720x480_60, FRANK_VB_HSTX, 540, 864, 521, 27000000);
    expect(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, 864, 625, 27000000);
    {
        frank_timing_t t;
        frank_video_timing(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, &t);
        CHECK(t.vic == 17 && frank_timing_refresh_mhz(&t) == 50000, "576p50 at 540: VIC %u, %u mHz", t.vic, frank_timing_refresh_mhz(&t));
        frank_video_timing(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 504, &t);
        CHECK(t.vic == 1 && t.hsync_neg && t.vsync_neg && frank_timing_refresh_mhz(&t) == 60000, "640x480@60: VIC %u", t.vic);
        frank_video_timing(FRANK_MODE_800x600_72, FRANK_VB_HSTX, 504, &t);
        CHECK(!t.hsync_neg && !t.vsync_neg, "800x600@72 has positive syncs");
    }
    /* 800x600 */
    expect(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 378, 1008, 750, 37800000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 252, 1600, 630, 50400000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 504, 1600, 630, 50400000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 540, 1056, 682, 36000000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_PIO_LUT, 504, 1056, 636, 33600000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_PIO_LUT, 378, 1008, 750, 37800000);
    expect_none(FRANK_MODE_800x600_50, FRANK_VB_PIO_LUT, 252);
    expect(FRANK_MODE_800x600_60, FRANK_VB_HSTX, 378, 1008, 625, 37800000);
    expect(FRANK_MODE_800x600_60, FRANK_VB_HSTX, 504, 1344, 625, 50400000);
    expect(FRANK_MODE_800x600_60, FRANK_VB_HSTX, 540, 960, 625, 36000000);
    expect(FRANK_MODE_800x600_60, FRANK_VB_PIO_LUT, 504, 896, 625, 33600000);
    expect(FRANK_MODE_800x600_60, FRANK_VB_VGA_PIO, 504, 1108, 628, 42000000);
    expect(FRANK_MODE_800x600_50, FRANK_VB_VGA_PIO, 540, 1024, 625, 36000000);
    expect(FRANK_MODE_800x600_72, FRANK_VB_HSTX, 252, 1040, 666, 50400000);
    expect(FRANK_MODE_800x600_72, FRANK_VB_HSTX, 504, 1040, 666, 50400000);
    expect_none(FRANK_MODE_800x600_72, FRANK_VB_HSTX, 378);
    expect_none(FRANK_MODE_800x600_72, FRANK_VB_PIO_LUT, 504);

    /* the 75 / 90 Hz set: 37.8 MHz at 378 only (pico-speccy [9]..[16]) */
    expect(FRANK_MODE_640x480_90, FRANK_VB_HSTX, 378, 800, 525, 37800000);
    expect(FRANK_MODE_640x480_75, FRANK_VB_HSTX, 378, 800, 645, 37800000);
    expect(FRANK_MODE_720x480_90, FRANK_VB_PIO_LUT, 378, 832, 505, 37800000);
    expect(FRANK_MODE_720x576_75, FRANK_VB_HSTX, 378, 832, 620, 37800000);
    for (unsigned c = 0; c < 4; c++)
        if (clocks[c] != 378)
            for (int m = FRANK_MODE_640x480_90; m <= FRANK_MODE_720x576_75; m++) {
                expect_none(m, FRANK_VB_HSTX, clocks[c]);
                expect_none(m, FRANK_VB_PIO_LUT, clocks[c]);
            }
    /* the big modes (video-v2.md, "Big modes"): 50.4 MHz at 252 (HSTX) and 504,
     * 54 at 540, 75.6 at 378 (HSTX only: clk_hstx 378 / 1) */
    expect(FRANK_MODE_1024x768, FRANK_VB_HSTX, 252, 1280, 806, 50400000);
    expect(FRANK_MODE_1024x768, FRANK_VB_HSTX, 504, 1280, 806, 50400000);
    expect(FRANK_MODE_1024x768, FRANK_VB_PIO_LUT, 504, 1280, 806, 50400000);
    expect_none(FRANK_MODE_1024x768, FRANK_VB_PIO_LUT, 252);
    expect(FRANK_MODE_1024x768, FRANK_VB_HSTX, 378, 1920, 806, 75600000);
    expect_none(FRANK_MODE_1024x768, FRANK_VB_PIO_LUT, 378);
    expect(FRANK_MODE_1024x768, FRANK_VB_HSTX, 540, 1152, 794, 54000000);
    expect(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 252, 1344, 768, 50400000);
    expect(FRANK_MODE_1280x720_50, FRANK_VB_PIO_LUT, 504, 1344, 768, 50400000);
    expect(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 378, 1980, 782, 75600000);
    expect(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 540, 1440, 768, 54000000);
    expect(FRANK_MODE_1280x720_60, FRANK_VB_HSTX, 378, 1680, 750, 75600000);
    expect_none(FRANK_MODE_1280x720_60, FRANK_VB_HSTX, 504);
    expect_none(FRANK_MODE_1280x720_60, FRANK_VB_HSTX, 540);
    expect(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 504, 1614, 640, 50400000);
    expect(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 540, 1728, 640, 54000000);
    expect_none(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 378);
    expect(FRANK_MODE_1440x480_60, FRANK_VB_HSTX, 504, 1602, 525, 50400000);
    expect(FRANK_MODE_1440x480_60, FRANK_VB_PIO_LUT, 540, 1716, 525, 54000000);
    expect_none(FRANK_MODE_1440x480_60, FRANK_VB_HSTX, 378);
    for (int m = FRANK_MODE_1024x768; m < FRANK_MODE_COUNT; m++) expect_none(m, FRANK_VB_VGA_PIO, 504);
    {
        frank_timing_t t;
        frank_video_timing(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 540, &t);
        CHECK(t.vic == 30 && t.hsync_neg && t.vsync_neg, "1440x576p50 at 540: VIC %u", t.vic);
        frank_video_timing(FRANK_MODE_1440x480_60, FRANK_VB_HSTX, 540, &t);
        CHECK(t.vic == 15 && frank_timing_refresh_mhz(&t) == 59940, "1440x480p60 at 540: VIC %u, %u mHz", t.vic, frank_timing_refresh_mhz(&t));
        frank_video_timing(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 540, &t);
        CHECK(!t.hsync_neg && !t.vsync_neg && t.vic == 0, "1280x720 has positive syncs and no VIC");
        frank_video_timing(FRANK_MODE_1024x768, FRANK_VB_HSTX, 540, &t);
        CHECK(t.hz == 59 && frank_timing_refresh_mhz(&t) == 59037, "1024x768 at 540: %u mHz, hz %u", frank_timing_refresh_mhz(&t), t.hz);
        frank_video_timing(FRANK_MODE_1280x720_60, FRANK_VB_HSTX, 378, &t);
        CHECK(frank_timing_refresh_mhz(&t) == 60000, "1280x720@60 at 378: %u mHz", frank_timing_refresh_mhz(&t));
        frank_video_timing(FRANK_MODE_640x480_90, FRANK_VB_HSTX, 378, &t);
        CHECK(frank_timing_refresh_mhz(&t) == 90000, "640x480@90: %u mHz", frank_timing_refresh_mhz(&t));
        /* every HSTX row's line fits the 12-bit run count and holds the island */
        for (int m = 0; m < FRANK_MODE_COUNT; m++)
            for (unsigned c = 0; c < 4; c++)
                if (frank_video_timing(m, FRANK_VB_HSTX, clocks[c], &t))
                    CHECK(t.h_sync >= 44 && t.h_bp >= 10 && t.h_bp + t.h_active <= 4095, "%s at %u: the HSTX porches", frank_mode_name(m), clocks[c]);
    }
    /* the big modes' per-machine fit against pico-speccy's Pentagon counts
     * (1024x768 805 + 1, 1280x720 767 + 1 and 781 + 1 at 378, 1440x576 639 + 1) */
    expect_fit(FRANK_MODE_1024x768, FRANK_VB_HSTX, 504, PENTAGON_NS, 806);
    expect_fit(FRANK_MODE_1024x768, FRANK_VB_HSTX, 378, PENTAGON_NS, 806);
    expect_fit(FRANK_MODE_1024x768, FRANK_VB_HSTX, 504, ZX48_NS, 786);
    expect_fit(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 504, PENTAGON_NS, 768);
    expect_fit(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 378, PENTAGON_NS, 782);
    expect_fit(FRANK_MODE_1280x720_50, FRANK_VB_HSTX, 540, PENTAGON_NS, 768);
    expect_fit(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 504, PENTAGON_NS, 640);
    expect_fit(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 540, PENTAGON_NS, 640);
    expect_fit(FRANK_MODE_1440x576_50, FRANK_VB_HSTX, 540, ZX128_NS, 625);   /* CEA's count: VIC 30 holds */
    /* the 75 Hz rows: 1.5 display frames in the machine's one ([10]..[15]: 645 /
     * 629 / 630, 620 / 605; the 128K 720x576 is 605.5 lines: 606 here, 605 by hand) */
    expect_fit(FRANK_MODE_640x480_75, FRANK_VB_HSTX, 378, PENTAGON_NS, 645);
    expect_fit(FRANK_MODE_640x480_75, FRANK_VB_HSTX, 378, ZX48_NS, 629);
    expect_fit(FRANK_MODE_640x480_75, FRANK_VB_HSTX, 378, ZX128_NS, 630);
    expect_fit(FRANK_MODE_720x576_75, FRANK_VB_HSTX, 378, PENTAGON_NS, 620);
    expect_fit(FRANK_MODE_720x576_75, FRANK_VB_HSTX, 378, ZX48_NS, 605);
    expect_fit(FRANK_MODE_720x576_75, FRANK_VB_HSTX, 378, ZX128_NS, 606);
    {
        frank_timing_t t;
        frank_video_timing(FRANK_MODE_1024x768, FRANK_VB_HSTX, 540, &t);
        CHECK(!frank_timing_fit(&t, PENTAGON_NS), "the 59 Hz 1024x768 row must not fit");
        frank_video_timing(FRANK_MODE_640x480_90, FRANK_VB_HSTX, 378, &t);
        CHECK(!frank_timing_fit(&t, PENTAGON_NS), "a 90 Hz row must not fit");
    }

    /* the per-machine fit reproduces pico-speccy's HSTX-era counts (645 / 629 / 630,
     * 620 / 605 / 605, 646 / 630 / 631, 640 / 624 / 625) from the real 25.2 MHz, but for
     * 720x576 128K, where 25.2 MHz gives 605.5 lines: 606 here, 605 by hand from the
     * nominal 25.175 (both within 0.1 % of the machine) */
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 504, PENTAGON_NS, 645);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 504, ZX48_NS, 629);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 504, ZX128_NS, 630);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 504, PENTAGON_NS, 620);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 504, ZX48_NS, 605);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 504, ZX128_NS, 606);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 540, PENTAGON_NS, 646);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 540, ZX48_NS, 630);
    expect_fit(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 540, ZX128_NS, 631);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, PENTAGON_NS, 640);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, ZX48_NS, 624);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, ZX128_NS, 625);
    /* pico-amiga's 50.0 Hz rows are the Pentagon rows fitted to 20 ms */
    expect_fit(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 378, PAL_NS, 750);
    expect_fit(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 378, PENTAGON_NS, 768);
    expect_fit(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 504, PAL_NS, 630);
    expect_fit(FRANK_MODE_800x600_50, FRANK_VB_HSTX, 504, PENTAGON_NS, 645);
    expect_fit(FRANK_MODE_800x600_50, FRANK_VB_PIO_LUT, 504, PENTAGON_NS, 652);
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 504, PAL_NS, 606);
    /* the Amiga's PAL frame: 313 lines x 227 colour clocks at 3.546895 MHz = 20.0319 ms */
    expect_fit(FRANK_MODE_720x576_50, FRANK_VB_HSTX, 540, 20031900u, 626);
    {
        frank_timing_t t;
        frank_video_timing(FRANK_MODE_640x480_60, FRANK_VB_HSTX, 504, &t);
        CHECK(!frank_timing_fit(&t, PENTAGON_NS), "a 60 Hz row must not fit");
        frank_video_timing(FRANK_MODE_640x480_50, FRANK_VB_HSTX, 504, &t);
        CHECK(frank_timing_fit(&t, 1000000u) && frank_timing_v_total(&t) == 480 + 10 + 2 + 6, "a short frame keeps 6 lines of back porch");
    }
    /* a firmware's own row against the rules */
    {
        frank_timing_t t = {25200000, 640, 16, 96, 48, 480, 10, 2, 33, 1, 1, 60, 1};
        CHECK(frank_timing_check(&t, FRANK_VB_HSTX, 504), "VESA 640x480 passes");
        CHECK(!frank_timing_check(&t, FRANK_VB_HSTX, 540), "25.2 MHz at 540 is not clk_sys / 5..20");
        t.h_active = 642;
        CHECK(!frank_timing_check(&t, FRANK_VB_HSTX, 504), "h_active must be a multiple of 4");
        t.h_active = 640; t.pixel_hz = 31500000;
        CHECK(frank_timing_check(&t, FRANK_VB_VGA_PIO, 504) && !frank_timing_check(&t, FRANK_VB_HSTX, 504), "31.5 MHz: VGA 504 / 16, not HSTX");
        t.pixel_hz = 25200000; t.h_sync = 40;
        CHECK(!frank_timing_check(&t, FRANK_VB_HSTX, 504) && !frank_timing_check(&t, FRANK_VB_PIO_LUT, 504) &&
              frank_timing_check(&t, FRANK_VB_VGA_PIO, 504), "an hsync under 44 holds no island on HSTX or the LUT; VGA sends none");
        t.h_sync = 45; t.h_bp = 49;
        CHECK(!frank_timing_check(&t, FRANK_VB_PIO_LUT, 504) && frank_timing_check(&t, FRANK_VB_HSTX, 504), "the LUT's slots are two pixels: every field even");
        t.h_sync = 96; t.h_bp = 8;
        CHECK(!frank_timing_check(&t, FRANK_VB_HSTX, 504), "a back porch under 10 holds no video preamble on HSTX");
    }
    /* HDMI audio: every HDMI row at every clock and rate gets an ACR whose CTS
     * is whole (the sink's rate is the pixel clock's, to the sample) and an N
     * within HDMI 1.4 7.2's 128 fs / 1500 .. / 300 */
    int acr_rows = 0, acr_moved = 0;
    {
        static const uint32_t rates[] = {32000, 44100, 48000};
        for (int m = 0; m < FRANK_MODE_COUNT; m++)
            for (int vb = FRANK_VB_HSTX; vb <= FRANK_VB_PIO; vb++)
                for (unsigned c = 0; c < 4; c++) {
                    frank_timing_t t;
                    if (!frank_video_timing(m, vb, clocks[c], &t)) continue;
                    for (int r = 0; r < 3; r++) {
                        uint32_t n = 0, cts = 0;
                        const uint64_t d = 128u * (uint64_t)rates[r];
                        CHECK(frank_hdmi_acr(t.pixel_hz, rates[r], &n, &cts), "acr refused %lu", (unsigned long)rates[r]);
                        CHECK((uint64_t)cts * d == (uint64_t)t.pixel_hz * n, "%s on %s at %u, %lu Hz: N %lu CTS %lu not exact",
                              frank_mode_name(m), vb_name[vb], clocks[c], (unsigned long)rates[r], (unsigned long)n, (unsigned long)cts);
                        CHECK(n * 1500u >= d && n * 300u <= d, "%s at %lu Hz: N %lu out of range", frank_mode_name(m),
                              (unsigned long)rates[r], (unsigned long)n);
                        acr_rows++;
                        acr_moved += n != (rates[r] == 32000 ? 4096u : rates[r] == 44100 ? 6272u : 6144u);
                    }
                }
        uint32_t n, cts;
        CHECK(frank_hdmi_acr(25200000, 44100, &n, &cts) && n == 6272 && cts == 28000, "25.2 MHz 44.1: the table's 6272 / 28000");
        CHECK(frank_hdmi_acr(25200000, 48000, &n, &cts) && n == 6144 && cts == 25200, "25.2 MHz 48: 6144 / 25200");
        CHECK(frank_hdmi_acr(27000000, 32000, &n, &cts) && n == 4096 && cts == 27000, "27 MHz 32: 4096 / 27000");
        CHECK(frank_hdmi_acr(33600000, 44100, &n, &cts) && n == 6279 && cts == 37375, "33.6 MHz 44.1: N moved to 6279 (got %lu / %lu)",
              (unsigned long)n, (unsigned long)cts);
        CHECK(!frank_hdmi_acr(25200000, 22050, &n, &cts), "22.05 kHz refused");
        CHECK(frank_iec_rate_code(44100) == 0 && frank_iec_rate_code(48000) == 2 && frank_iec_rate_code(32000) == 3, "IEC codes");
    }
    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("video_modes_test: %d rows at the five clocks, %d HDMI row-rates (%d with N moved off the table's), all checks passed\n",
           answered, acr_rows, acr_moved);
    return 0;
}
