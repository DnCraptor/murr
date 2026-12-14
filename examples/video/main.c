/*
 * frank-sdk example: video — HDMI picture and sound on every board, and the
 * bench's test card for the catalogue of modes (docs/migrations/video-v2.md).
 *
 * 320x240 8-bit frame buffer in SRAM, shown 2x2 at 640x480@60 by core 1;
 * colour bars, a grey ramp and a box moving one pixel a frame (a frozen
 * capture shows at once), and a 1 kHz tone over HDMI audio.
 * ~C tone HZ~ changes the tone (0: silence), ~C rate R~ the HDMI audio rate
 * (32000, 44100, 48000: video-v2 phase 4), ~C stat~ prints the frame count,
 * ~C mode N~ switches to a mode of the catalogue (HSTX: 720x576@50, 800x600...).
 * On HSTX, for the bench:
 *   ~C mode~            the catalogue, marked with what this clock allows
 *   ~C scale S~         the picture at x1, x1.5, x2, x3 or x4 across (and x1 / x2 / x3 / x4
 *                       down, S rounded), centred, cut where it is bigger than the mode;
 *                       ~C mode N~ picks each mode's own (video-v2.md's "The modes")
 *   ~C fmt F~           the same picture as pal8, pal4, rgb444 or rgb555 lines
 *   ~C dim N~           scanlines: the second line of each row dimmed to 3/4 (1) or 1/2 (2)
 *   ~C fit NS~          a 50 Hz mode fitted to an emulated frame of NS ns (Pentagon:
 *                       20480000 -> 48.83 Hz; 0: the table's own count)
 *   ~C aspect N~        the AVI InfoFrame says 4:3 (0) or 16:9 (1)
 *   ~C hz [S]~          lines and frames a second, measured over S s (2) from frank_video_lines(),
 *                       and the audio frames a second against the rate announced, starved frames
 *   ~C cycle S~         every S seconds the next mode the clock allows (0: stop)
 * On VGA (vga_scan: FRANK_VGA_BACKEND=pio or hstx_pwm):
 *   ~C vga N~           the colour: solid (0), checker (1), dither (2), dither4 (3), pwm (4)
 *   ~C phase N~         PWM's four sub-samples rotated by N (0..3)
 * On the PIO LUT:
 *   ~C snap N~          colours snapped to one TMDS character twice (an MS2130 capture card)
 * On HDMI:
 *   ~C clk N~           the clock pair: 12 mA fast (0) or 8 mA slow (1)
 * On the TFT (FRANK_VIDEO_OUT=tft):
 *   ~C bl N~            the backlight, 0..10
 * A strip at the bottom of the picture names the mode and the settings, so
 * that the monitor says what it shows.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/platform.h"
#include "frank/video.h"
#include "hardware/clocks.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

static uint8_t fb[FRANK_VIDEO_H][FRANK_VIDEO_W] __attribute__((aligned(4)));
static uint8_t rgb[256][3];

static const uint8_t *__not_in_flash_func(row)(uint32_t y) {
    return fb[y];
}

/* palette: 0-7 the bars, 16-79 a grey ramp, 255 the box */
static void make_palette(void) {
    static const uint8_t bars[8][3] = {
        {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
        {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0},
    };
    for (int i = 0; i < 8; i++)
        for (int c = 0; c < 3; c++) rgb[i][c] = bars[i][c];
    for (int i = 0; i < 64; i++) rgb[16 + i][0] = rgb[16 + i][1] = rgb[16 + i][2] = (uint8_t)(i * 4);
    rgb[255][0] = 255;
    rgb[255][1] = 128;
    rgb[255][2] = 0;
    frank_video_set_palette(&rgb[0][0], 3);
}

static void draw_background(void) {
    for (int y = 0; y < FRANK_VIDEO_H; y++)
        for (int x = 0; x < FRANK_VIDEO_W; x++)
            fb[y][x] = y < 160 ? (uint8_t)(x / 40) : (uint8_t)(16 + x / 5);
}

static void box(int bx, int by, bool on) {
    for (int y = by; y < by + 24; y++)
        for (int x = bx; x < bx + 24; x++)
            fb[y][x] = on ? 255 : (y < 160 ? (uint8_t)(x / 40) : (uint8_t)(16 + x / 5));
}

/* ---- the status strip: the mode and the settings, written into the picture
 * (a 5x7 font, two lines at the bottom), so that the monitor says what it
 * shows. The box does not go there. ---- */
#define STRIP_H 22
#define STRIP_Y (FRANK_VIDEO_H - STRIP_H)
static const uint8_t font5x7[][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},   /* 0 1 */
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},   /* 2 3 */
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},   /* 4 5 */
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},   /* 6 7 */
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},   /* 8 9 */
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},   /* A B */
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},   /* C D */
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},   /* E F */
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},   /* G H */
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}, {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},   /* I J */
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}, {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},   /* K L */
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}, {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11},   /* M N */
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},   /* O P */
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}, {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},   /* Q R */
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}, {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},   /* S T */
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}, {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},   /* U V */
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}, {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},   /* W X */
    {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},   /* Y Z */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}, {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00},   /* . : */
    {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}, {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E},   /* / @ */
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},   /* - space */
};

static int glyph(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return 10 + c - 'A';
    switch (c) {
    case '.': return 36;
    case ':': return 37;
    case '/': return 38;
    case '@': return 39;
    case '-': return 40;
    default: return 41;
    }
}

static void text(int x, int y, const char *s) {
    for (; *s && x + 5 <= FRANK_VIDEO_W; s++, x += 6) {
        const uint8_t *g = font5x7[glyph(*s)];
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (g[r] & (0x10 >> c)) fb[y + r][x + c] = 0;   /* white */
    }
}

static volatile uint8_t xs, ys;
static volatile int fmt, dim;
static volatile unsigned audio_rate = 44100;   /* what the islands announce (~C rate~) */
static uint32_t fit_ns_now;
static bool wide_now;
static unsigned sys_mhz(void) { return (clock_get_hz(clk_sys) + 500000u) / 1000000u; }
static const char *xs_name(void);

/* the strip redrawn: black band, two lines of white text */
static void draw_status(void) {
    static const char *const fmt_names[] = {"rows", "pal8", "pal4", "rgb444", "rgb555"};
    const frank_timing_t *t = frank_video_cur_timing();
    const frank_window_t *w = frank_video_cur_window();
    char l1[64], l2[64];
    for (int y = STRIP_Y; y < FRANK_VIDEO_H; y++)
        for (int x = 0; x < FRANK_VIDEO_W; x++) fb[y][x] = 7;   /* black */
    const int m = frank_video_mode();
    snprintf(l1, sizeof l1, "%d %s %ux%u %u.%02uHz VIC%u %s %u.%uK", m, m >= 0 ? frank_mode_name(m) : "own", frank_timing_h_total(t),
             frank_timing_v_total(t), (unsigned)(frank_timing_refresh_mhz(t) / 1000),
             (unsigned)(frank_timing_refresh_mhz(t) % 1000 / 10), t->vic, wide_now ? "16:9" : "4:3", audio_rate / 1000,
             audio_rate % 1000 / 100);
    snprintf(l2, sizeof l2, "X%s Y%u %s DIM%d FIT%lu %uMHZ W%dX%d", xs_name(), w->yscale, fmt_names[fmt], dim,
             (unsigned long)fit_ns_now, sys_mhz(), w->w, w->h);
    text(2, STRIP_Y + 3, l1);
    text(2, STRIP_Y + 12, l2);
}

static void core1_main(void) {
    frank_video_run(NULL);   /* the line IRQ on this core; the LUT's lines built here too */
}

/* the HDMI test tone only where the back-end carries HDMI sound: never murm
 * (DVI only, no frank_hdmi_audio_*), and on RP2040 HDMI with data islands only */
#if !FRANK_VIDEO_HDMI_MURM && \
    (!PICO_RP2040 || (!FRANK_VIDEO_OUT_VGA && !FRANK_VIDEO_OUT_COMPOSITE && !FRANK_VIDEO_DVI))
#define VIDEO_TEST_AUDIO 1
/* ---- the tone: a triangle wave, written ahead into the HDMI audio ring ---- */
static volatile unsigned tone_hz = 1000;
static uint32_t phase;

static void feed_audio(void) {
    uint32_t buf[64];
    while (frank_hdmi_audio_free() >= 64) {
        const uint32_t step = (uint32_t)(((uint64_t)tone_hz << 32) / audio_rate);
        for (int i = 0; i < 64; i++) {
            int32_t tri = (int32_t)(phase >> 16);            /* 0..65535 */
            int16_t s = (int16_t)((tri < 32768 ? tri : 65535 - tri) - 16384);
            if (!tone_hz) s = 0;
            buf[i] = (uint16_t)s | (uint32_t)(uint16_t)s << 16;
            phase += step;
        }
        frank_hdmi_audio_write(buf, 64);
    }
}

static void cmd_tone(const char *a) {
    tone_hz = (unsigned)strtoul(a, NULL, 0);
    printf("tone %u Hz\n", tone_hz);
}

/* the HDMI audio rate: the ACR's N / CTS, the audio InfoFrame, the channel
 * status, the packets a line; the tone follows (its pitch stays) */
static void cmd_rate(const char *a) {
    const unsigned r = (unsigned)strtoul(a, NULL, 0);
    if (!*a) {
        printf("rate %u Hz\n", audio_rate);
        return;
    }
    if (!frank_hdmi_audio_rate(r)) {
        printf("rate %u: not on %s (32000, 44100, 48000)\n", r, frank_video_backend());
        return;
    }
    audio_rate = r;
    uint32_t n = 0, cts = 0;
    frank_hdmi_acr(frank_video_cur_timing()->pixel_hz, r, &n, &cts);
    printf("rate %u Hz: ACR N %lu CTS %lu at %lu Hz\n", r, (unsigned long)n, (unsigned long)cts,
           (unsigned long)frank_video_cur_timing()->pixel_hz);
    draw_status();
}
#else
#define VIDEO_TEST_AUDIO 0
#endif

static void cmd_stat(const char *a) {
    (void)a;
    static const char *const out_name[] = {"hdmi", "vga", "composite", "tv", "tft"};
    const int o = frank_video_output();
    printf("video: %s on %s (pins say %s), %s, %lu lines a frame, line formats 0x%lx%s\n", frank_video_backend(),
           o >= 0 && o <= FRANK_VIDEO_OUTPUT_TFT ? out_name[o] : "?", out_name[frank_video_probe()],
           frank_video_mode() >= 0 ? frank_mode_name(frank_video_mode()) : "own timing", (unsigned long)frank_video_frame_lines(),
           (unsigned long)frank_video_formats(), frank_video_dvi_forced() ? ", DVI forced" : "");
#if VIDEO_TEST_AUDIO
    printf("video: frame %lu, audio frames taken %lu, at %lu us\n",
           (unsigned long)frank_video_frame_count(), (unsigned long)frank_hdmi_audio_consumed(),
           (unsigned long)time_us_32());
#else
    printf("video: frame %lu, at %lu us (no HDMI audio)\n",
           (unsigned long)frank_video_frame_count(), (unsigned long)time_us_32());
#endif
}

static void cmd_clk(const char *a) {
    const bool soft = strtol(a, NULL, 0) != 0;
    frank_video_set_clock_drive(soft);
    printf("hdmi clock drive %s\n", soft ? "soft (8 mA, slow)" : "normal (12 mA, fast)");
}

static void cmd_snap(const char *a) {
    const bool on = strtol(a, NULL, 0) != 0;
    printf("colour snap %s%s\n", on ? "on" : "off",
           frank_video_set_colour_snap(on) ? "" : " (nothing to snap on this back-end)");
}

/* ---- the catalogue (HSTX; elsewhere only mode 0 works) ---- */
/* the scale: xs is the line's xscale (1, 2, 3, 4 or FRANK_XSCALE_3_2), ys
 * the window's yscale (declared above the strip) */
static const char *xs_name(void) {
    return xs == FRANK_XSCALE_3_2 ? "1.5" : xs == 1 ? "1" : xs == 3 ? "3" : xs == 4 ? "4" : "2";
}

static void print_timing(const char *what) {
    const frank_timing_t *t = frank_video_cur_timing();
    const frank_window_t *w = frank_video_cur_window();
    printf("%s: %u x %u of %u x %u at %lu Hz, %lu.%03lu Hz, %s%s, VIC %u; window %d,%d %dx%d from %d,%d x%s y%u\n",
           what, t->h_active, t->v_active, frank_timing_h_total(t), frank_timing_v_total(t), (unsigned long)t->pixel_hz,
           (unsigned long)frank_timing_refresh_mhz(t) / 1000, (unsigned long)frank_timing_refresh_mhz(t) % 1000,
           t->hsync_neg ? "-H" : "+H", t->vsync_neg ? "-V" : "+V", t->vic, w->x, w->y, w->w, w->h, w->src_x, w->src_y,
           xs_name(), w->yscale);
}

static void __not_in_flash_func(line_cb)(uint32_t r, uint32_t sub, frank_line_t *o);
enum { FMT_ROWS = 0, FMT_PAL8, FMT_PAL4, FMT_RGB444, FMT_RGB555 };

/* the 320x240 picture at the scale, centred in the mode, cut where it is
 * bigger (x4 in 1024x768: its middle 256x192; x3 in 800x600: 266x200) */
static void apply_window(void) {
    const frank_timing_t *t = frank_video_cur_timing();
    const int out_w = xs == FRANK_XSCALE_3_2 ? FRANK_VIDEO_W * 3 / 2 : FRANK_VIDEO_W * xs;
    const int out_h = FRANK_VIDEO_H * ys;
    frank_window_t w;
    memset(&w, 0, sizeof w);
    w.yscale = ys;
    w.border = 0x0444;
    if (out_w <= t->h_active) {
        w.x = (int16_t)(((t->h_active - out_w) / 2) & ~1);   /* even: the doubled path */
        w.w = (int16_t)out_w;
    } else {
        w.w = (int16_t)t->h_active;
        w.src_x = (int16_t)(((out_w - t->h_active) / 2) & ~1);
    }
    if (out_h <= t->v_active) {
        w.y = (int16_t)((t->v_active - out_h) / 2);
        w.h = (int16_t)out_h;
    } else {
        w.h = (int16_t)t->v_active;
        w.src_y = (int16_t)((out_h - t->v_active) / 2 / ys);
    }
    /* the common mode's rows are x2 only: any other scale takes the line callback */
    if (xs != 2 && fmt == FMT_ROWS) {
        fmt = FMT_PAL8;
        frank_video_set_line_callback(line_cb);
    }
    frank_video_set_window(&w);
}

/* each mode's own scale (video-v2.md, "The modes") */
static void mode_scale(int m) {
    switch (m) {
    case FRANK_MODE_1024x768:
    case FRANK_MODE_1280x720_50:
    case FRANK_MODE_1280x720_60: xs = 3; ys = 3; break;
    case FRANK_MODE_1440x576_50:
    case FRANK_MODE_1440x480_60: xs = 3; ys = 2; break;
    default: xs = 2; ys = 2; break;
    }
}

/* ~C mode N~: a mode of the catalogue (frank/video.h's FRANK_MODE_*), the
 * same 320x240 picture in it at the mode's own scale (the border grey); no
 * number: the list, with what this clock allows marked. */
static bool select_mode(int m) {
    if (!frank_video_select_mode(m)) {
        printf("mode %d (%s): not on this back-end at %u MHz\n", m, frank_mode_name(m), sys_mhz());
        return false;
    }
    mode_scale(m);
    if (m != FRANK_MODE_640x480_60 || frank_video_formats()) apply_window();
    print_timing(frank_mode_name(m));
    draw_status();
    return true;
}

static void cmd_mode(const char *a) {
    if (!a || !*a) {
        frank_timing_t t;
        for (int m = 0; m < FRANK_MODE_COUNT; m++) {
            const bool ok = frank_video_timing(m, frank_video_vb(), sys_mhz(), &t);
            printf("  %2d: %-11s %s", m, frank_mode_name(m), ok ? "" : "(not on this back-end at this clock)");
            if (ok) printf("%u x %u, %lu.%03lu Hz, %lu MHz%s", frank_timing_h_total(&t), frank_timing_v_total(&t),
                           (unsigned long)frank_timing_refresh_mhz(&t) / 1000,
                           (unsigned long)frank_timing_refresh_mhz(&t) % 1000, (unsigned long)(t.pixel_hz / 1000000),
                           t.h_active > FRANK_VIDEO_MAX_W ? " (wider than this build's lines)" : "");
            printf("\n");
        }
        printf("now: %s at clk_sys %u MHz\n", frank_mode_name(frank_video_mode()), sys_mhz());
        return;
    }
    select_mode((int)strtol(a, NULL, 0));
}

static void cmd_scale(const char *a) {
    if (!frank_video_formats()) {
        printf("scale: this back-end takes no lines\n");
        return;
    }
    if (a && strcmp(a, "1.5") == 0) { xs = FRANK_XSCALE_3_2; ys = 2; }
    else {
        const int s = (int)strtol(a, NULL, 0);
        if (s < 1 || s > 4) {
            printf("scale: 1, 1.5, 2, 3 or 4 (now x%s, y%u)\n", xs_name(), ys);
            return;
        }
        xs = ys = (uint8_t)s;
    }
    apply_window();
    print_timing("now");
    draw_status();
}

/* ---- the line formats: the same picture through the line callback ----
 * fb stays the 8-bit source; for the other formats it is converted once a
 * frame (the main loop) into fb4 (two pixels a byte) or fb16 (RGB444 or
 * BGR555), and the callback hands those lines out. */
/* RP2040: no back-end takes lines (frank_video_formats() is 0, fmt refuses),
 * and the two buffers (187 KB) would not fit beside fb: a row each */
#if PICO_RP2040
#define FMT_H 1
#else
#define FMT_H FRANK_VIDEO_H
#endif
static uint8_t fb4[FMT_H][FRANK_VIDEO_W / 2] __attribute__((aligned(4)));
static uint16_t fb16[FMT_H][FRANK_VIDEO_W] __attribute__((aligned(4)));
static uint16_t pal4_12[16];   /* PAL4: the bars and 8 greys */

static uint16_t rgb444_of(int i) {
    return (uint16_t)((rgb[i][0] >> 4) << 8 | (rgb[i][1] >> 4) << 4 | rgb[i][2] >> 4);
}
static uint16_t bgr555_of(int i) {   /* R in bits 4:0 */
    return (uint16_t)((rgb[i][0] >> 3) | (rgb[i][1] >> 3) << 5 | (rgb[i][2] >> 3) << 10);
}
/* the 8-bit index as a PAL4 one: the bars as they are, the ramp in 8 steps,
 * the box as 15 */
static uint8_t pal4_index(uint8_t i) {
    if (i < 8) return i;
    if (i == 255) return 15;
    return (uint8_t)(8 + (i - 16) / 9);   /* 16..79 -> 8..14 */
}

static void convert_frame(void) {
    if (FMT_H < FRANK_VIDEO_H) return;   /* (RP2040: never asked for) */
    switch (fmt) {
    case FMT_PAL4:
        for (int y = 0; y < FRANK_VIDEO_H; y++)
            for (int x = 0; x < FRANK_VIDEO_W; x += 2)
                fb4[y][x / 2] = (uint8_t)(pal4_index(fb[y][x]) << 4 | pal4_index(fb[y][x + 1]));
        break;
    case FMT_RGB444:
        for (int y = 0; y < FRANK_VIDEO_H; y++)
            for (int x = 0; x < FRANK_VIDEO_W; x++) fb16[y][x] = rgb444_of(fb[y][x]);
        break;
    case FMT_RGB555:
        for (int y = 0; y < FRANK_VIDEO_H; y++)
            for (int x = 0; x < FRANK_VIDEO_W; x++) fb16[y][x] = bgr555_of(fb[y][x]);
        break;
    default:
        break;
    }
}

/* the CRT grille (pal_odd): pico-speccy's profiles, /256 for the columns
 * 1, 2, 3 of each four; 1..3 pitch 4, 4..6 pitch 2 (column 3 = column 1) */
static const uint16_t grille_mask[7][3] = {{256, 256, 256}, {228, 200, 228}, {207, 159, 207}, {186, 115, 186},
                                           {171, 256, 171}, {148, 256, 148}, {128, 256, 128}};
static volatile int grille;
static uint16_t grille8[3][256], grille4[3][16];   /* the palettes of the columns 1, 2, 3 */

static void __not_in_flash_func(line_cb)(uint32_t r, uint32_t sub, frank_line_t *o) {
    if (r >= FMT_H) {
        o->px = NULL;
        return;
    }
    o->w = FRANK_VIDEO_W;
    o->xscale = xs;
    switch (fmt) {
    case FMT_PAL4:
        o->px = fb4[r];
        o->pal = pal4_12;
        o->fmt = FRANK_PX_PAL4;
        break;
    case FMT_RGB444:
        o->px = fb16[r];
        o->fmt = FRANK_PX_RGB444;
        break;
    case FMT_RGB555:
        o->px = fb16[r];
        o->fmt = FRANK_PX_RGB555;
        break;
    default:
        o->px = fb[r];   /* PAL8 on the frame palette */
        o->fmt = FRANK_PX_PAL8;
        break;
    }
    if (sub) o->flags = dim == 2 ? FRANK_LINE_DIM2 : dim == 1 ? FRANK_LINE_DIM : 0;
    if (grille && (o->fmt == FRANK_PX_PAL8 || o->fmt == FRANK_PX_PAL4)) {
        o->pal_odd = o->fmt == FRANK_PX_PAL4 ? (const void *)grille4[0] : (const void *)grille8[0];
        if (grille <= 3) o->flags |= FRANK_LINE_GRILLE4;
    }
}

static void cmd_fmt(const char *a) {
    static const char *const names[] = {"rows", "pal8", "pal4", "rgb444", "rgb555"};
    if (!frank_video_formats()) {
        printf("fmt: this back-end takes no lines\n");
        return;
    }
    int f = -1;
    for (int i = 0; i < 5; i++)
        if (a && strcmp(a, names[i]) == 0) f = i;
    if (f < 0) {
        printf("fmt: pal8, pal4, rgb444 or rgb555 (now %s)\n", names[fmt]);
        return;
    }
    if (f == FMT_PAL4) {
        for (int i = 0; i < 8; i++) pal4_12[i] = rgb444_of(i);
        for (int i = 0; i < 7; i++) pal4_12[8 + i] = rgb444_of(16 + i * 9 + 4);
        pal4_12[15] = rgb444_of(255);
    }
    if (f == FMT_ROWS && xs != 2) {
        printf("fmt rows: the common mode's rows are x2 (scale 2 first)\n");
        return;
    }
    fmt = f;
    draw_status();
    convert_frame();
    frank_video_set_line_callback(f == FMT_ROWS ? NULL : line_cb);
    printf("fmt %s\n", names[f]);
}

static void cmd_dim(const char *a) {
    dim = (int)strtol(a, NULL, 0);
    if (fmt == FMT_ROWS) fmt = FMT_PAL8;
    frank_video_set_line_callback(line_cb);
    printf("dim %d (%s)\n", dim, dim == 2 ? "half" : dim == 1 ? "3/4" : "off");
    draw_status();
}

static uint16_t grille_col(const uint8_t *c, uint32_t m) {
    return (uint16_t)((c[0] * m >> 12) << 8 | (c[1] * m >> 12) << 4 | c[2] * m >> 12);
}

static void cmd_grille(const char *a) {
    const int g = (int)strtol(a, NULL, 0);
    if (g < 0 || g > 6) {
        printf("grille: 0 off, 1..3 pitch 4 (soft .. strong), 4..6 pitch 2 (now %d)\n", grille);
        return;
    }
    grille = 0;   /* (the line callback sees the palettes whole) */
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < 256; i++) grille8[k][i] = grille_col(rgb[i], grille_mask[g][k]);
        for (int i = 0; i < 16; i++) {   /* PAL4: pal4_12's colours, from rgb as cmd_fmt picks them */
            const int s = i < 8 ? i : i == 15 ? 255 : 16 + (i - 8) * 9 + 4;
            grille4[k][i] = grille_col(rgb[s], grille_mask[g][k]);
        }
    }
    grille = g;
    if (fmt == FMT_ROWS) fmt = FMT_PAL8;
    frank_video_set_line_callback(line_cb);
    printf("grille %d (%s)\n", g, !g ? "off" : g <= 3 ? "pitch 4" : "pitch 2");
}

static void cmd_fit(const char *a) {
    const uint32_t ns = (uint32_t)strtoul(a, NULL, 0);
    frank_video_fit_frame(ns);
    fit_ns_now = ns;
    printf("fit %lu ns\n", (unsigned long)ns);
    print_timing("now");
    draw_status();
}

static void cmd_aspect(const char *a) {
    const bool wide = strtol(a, NULL, 0) != 0;
    frank_video_set_aspect_16_9(wide);
    wide_now = wide;
    printf("aspect %s\n", wide ? "16:9" : "4:3");
    draw_status();
}

static void cmd_vga(const char *a) {
    static const char *const names[] = {"solid", "checker", "dither", "dither4", "pwm"};
    if (a && *a) {
        const int n = (int)strtol(a, NULL, 0);
        if (!frank_video_set_vga_colour(n)) printf("vga: colour %d refused (not VGA, or PWM in or out of a PIO scanout)\n", n);
    }
    const int c = frank_video_vga_colour();
    printf("vga colour %s\n", c >= 0 && c <= FRANK_VGA_PWM ? names[c] : "none (not VGA)");
}

static void cmd_phase(const char *a) {
    const int n = (int)strtol(a, NULL, 0) & 3;
    frank_video_set_vga_pwm_phase(n);
    printf("vga pwm phase %d\n", n);
}

static void cmd_bl(const char *a) {
    const int n = (int)strtol(a, NULL, 0);
    frank_video_tft_brightness(n);
    printf("tft backlight %d%s\n", n, strcmp(frank_video_backend(), "tft") == 0 ? "" : " (not a TFT: nothing)");
}

/* lines and frames a second over 2 s: the refresh as the sink sees it */
static void cmd_hz(const char *a) {
    unsigned secs = (unsigned)strtoul(a, NULL, 0);
    if (!secs) secs = 2;
#if VIDEO_TEST_AUDIO
    const uint32_t s0 = frank_hdmi_audio_starved(), a0 = frank_hdmi_audio_consumed();
#endif
    const uint32_t l0 = frank_video_lines(), f0 = frank_video_frame_count(), t0 = time_us_32();
    while (time_us_32() - t0 < secs * 1000000u) {
        frank_watchdog_feed();
#if VIDEO_TEST_AUDIO
        feed_audio();
#endif
    }
    const uint32_t t = time_us_32() - t0;
    const uint64_t lines = (uint64_t)(frank_video_lines() - l0) * 1000000u;
    const uint64_t frames = (uint64_t)(frank_video_frame_count() - f0) * 1000000u;
    const uint32_t vt = frank_timing_v_total(frank_video_cur_timing());
    const uint32_t lps = (uint32_t)(lines / t);                       /* lines/s */
    const uint32_t hz1000 = vt ? (uint32_t)(lines * 1000u / t / vt) : 0;
    printf("hz: %lu lines/s, %lu.%03lu Hz by lines (%u a frame), %lu.%02lu frames/s, late %lu\n", (unsigned long)lps,
           (unsigned long)hz1000 / 1000, (unsigned long)hz1000 % 1000, vt, (unsigned long)(frames / t),
           (unsigned long)(frames * 100 / t % 100), (unsigned long)frank_video_late_lines());
#if VIDEO_TEST_AUDIO
    /* the sink plays at the rate the ACR announces: fewer frames a second
     * than that drain its FIFO (a dropout every so often) */
    const uint64_t audio = (uint64_t)(frank_hdmi_audio_consumed() - a0) * 1000000u;
    printf("audio: %lu.%02lu frames/s to the sink (%u announced), starved %lu over %u s\n",
           (unsigned long)(audio / t), (unsigned long)(audio * 100 / t % 100), audio_rate,
           (unsigned long)(frank_hdmi_audio_starved() - s0), secs);
#endif
}

static volatile unsigned cycle_s;
static void cmd_cycle(const char *a) {
    cycle_s = (unsigned)strtoul(a, NULL, 0);
    printf("cycle: %s\n", cycle_s ? "every mode the clock allows" : "off");
}

int main(void) {
    frank_init("video", FRANK_SDK_VERSION);
#if VIDEO_TEST_AUDIO
    frank_console_add("tone", cmd_tone, "HZ: the HDMI test tone (0: silence)");
    frank_console_add("rate", cmd_rate, "[32000|44100|48000]: the HDMI audio rate");
#endif
    frank_console_add("stat", cmd_stat, "video back-end, output, mode, formats, frame count");
    frank_console_add("mode", cmd_mode, "[N]: an output mode of the catalogue (no N: the list)");
    frank_console_add("scale", cmd_scale, "1|1.5|2|3|4: the picture at that scale, centred, cut if bigger");
    frank_console_add("fmt", cmd_fmt, "pal8|pal4|rgb444|rgb555: the picture as lines of that format");
    frank_console_add("dim", cmd_dim, "0|1|2: scanlines (the second line of a row at 3/4, 1/2)");
    frank_console_add("grille", cmd_grille, "0..6: the CRT grille (pal_odd): 1..3 pitch 4, 4..6 pitch 2");
    frank_console_add("fit", cmd_fit, "NS: a 50 / 75 Hz mode fitted to an emulated frame of NS ns (0: off)");
    frank_console_add("aspect", cmd_aspect, "0|1: the AVI InfoFrame's aspect, 4:3 or 16:9");
    frank_console_add("hz", cmd_hz, "[S]: lines, frames and audio frames a second, measured over S s (2)");
    frank_console_add("cycle", cmd_cycle, "S: the next mode every S seconds (0: stop)");
    frank_console_add("vga", cmd_vga, "[0..4]: VGA's colour: solid, checker, dither, dither4, pwm");
    frank_console_add("phase", cmd_phase, "0..3: VGA PWM's sub-samples rotated");
    frank_console_add("bl", cmd_bl, "0..10: the TFT's backlight");
    frank_console_add("clk", cmd_clk, "0|1: the HDMI clock pair at 12 mA fast or 8 mA slow");
    frank_console_add("snap", cmd_snap, "0|1: PIO LUT colours snapped for a capture card");

    draw_background();
    frank_video_init();
#if VIDEO_TEST_AUDIO
    /* The example feeds the HDMI ring directly, without frank_audio_init(). */
    frank_video_set_dvi(false);
#endif
    xs = ys = 2;
    draw_status();
    make_palette();
    frank_video_set_row_callback(row);
#if FRANK_TEST_COMPOSITE_PAL
    frank_video_set_composite_pal(true);
#endif
    frank_launch_core1(core1_main);
    printf("video: %s back-end, 320x240 at 640x480@60, clk_sys %u MHz\n", frank_video_backend(), sys_mhz());

    frank_watchdog_start(2000);
    frank_boot_ok();

    int x = 0, dx = 1, y = 100, dy = 1;
    uint32_t seen = frank_video_frame_count(), cycle_at = time_us_32();
    int cycle_mode = frank_video_mode();
    for (;;) {
        frank_crumb(1, seen);
        frank_crumb_tick();
        frank_watchdog_feed();
        frank_console_poll(NULL, NULL);
#if VIDEO_TEST_AUDIO
        feed_audio();
#endif
        if (cycle_s && time_us_32() - cycle_at >= cycle_s * 1000000u) {
            cycle_at = time_us_32();
            for (int i = 0; i < FRANK_MODE_COUNT; i++) {
                cycle_mode = (cycle_mode + 1) % FRANK_MODE_COUNT;
                if (select_mode(cycle_mode)) break;
            }
        }
        uint32_t f = frank_video_frame_count();
        if (f == seen) continue;
        seen = f;
        box(x, y, false);
        x += dx;
        y += dy;
        if (x <= 0 || x >= FRANK_VIDEO_W - 24) dx = -dx;
        if (y <= 0 || y >= STRIP_Y - 24) dy = -dy;
        box(x, y, true);
        if (fmt > FMT_PAL8) convert_frame();
    }
}
