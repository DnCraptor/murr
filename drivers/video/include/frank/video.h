/*
 * frank-sdk — HDMI out on every board, whichever back-end it needs.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * The common mode is 640x480@60 from a 320x240 8-bit picture: each source
 * pixel is shown 2x2, through a 256-entry palette. It works on the HSTX
 * boards (M2, NA, NB, FZ: drivers/video/hstx, pico_hdmi's psx_video) and the
 * PIO boards (Z0, M1, DV: drivers/video/pio, frank-quake2's hdmi_pio) alike,
 * each with sound (HDMI data islands) or without (DVI). An HSTX board can
 * take the PIO back-end too: cmake -DFRANK_HDMI_BACKEND=pio. Any HDMI board
 * can take murm (cmake -DFRANK_HDMI_BACKEND=murm, drivers/video/murm): plain
 * DVI over PIO for older DVI monitors, 320x240 only, no HDMI sound (no
 * frank_hdmi_audio_*: frank_audio has no HDMI output then).
 *
 * Beyond the common mode (the second half of this header, for the PAL
 * emulators: pico-amiga, pico-speccy): a catalogue of output modes (720x576@50,
 * 800x600, the 540 MHz twins: frank_video_select_mode), a window of the source
 * in the output with a border round it, lines in the firmware's own format
 * with their own palette (frank_video_set_line_callback: 12-bit colour, a
 * palette per line, 4-bit interlace pairs), a line counter to pace an
 * emulation by (frank_video_lines) and the HDMI audio rate. On HSTX, the PIO
 * LUT and VGA through vga_scan (pio, hstx_pwm); the
 * other back-ends answer false to what they cannot do and keep the common
 * mode. The existing calls are the same scan-out's simplest use: set_mode(320,
 * 240) is select_mode(FRANK_MODE_640x480_60) with a 320x240 window doubled.
 *
 * The output is chosen per build, as the pins are shared (cmake
 * -DFRANK_VIDEO_OUT=hdmi|vga|composite; hdmi is the default), or per boot
 * (auto: HDMI and VGA in one image, the pins probed: frank_video_probe):
 * VGA through the HSTX on the GPIO12-19 ladder (M2, PC: DispHSTX, time-
 * dithered colour, the common mode only; or FRANK_VGA_BACKEND=hstx_pwm,
 * vga_scan's PWM) or through PIO on any pins (M1 too: FRANK_VGA_BACKEND=pio,
 * vga_scan, Bayer 2x2: frank_video_set_vga_colour),
 * composite PAL/NTSC through PIO (frank-test's tv-software: M2 family; clk_sys
 * 504 MHz only, see docs/gotchas/composite-504-only.md). Neither
 * carries sound; frank/audio.h's analog outputs do.
 *
 * Rules (each cost hours on some port):
 *   - frank_video_start() binds the line IRQ to the calling core: start it
 *     on core 1, and never mask interrupts on that core (the ping-pong DMA
 *     cannot miss an IRQ; one missed and the sink loses the signal for good);
 *   - the row callback runs in that IRQ: it, and the rows it returns, must
 *     be in SRAM, and it must not call into flash (no newlib memcpy there);
 *   - no DMA to or from PSRAM while the picture runs: all channels share one
 *     bus master, a stalled PSRAM access starves the video channel (frank-castle);
 *   - tight core-0 PSRAM loops starve the scan-out too: keep frame buffers in SRAM.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FRANK_VIDEO_W 320
#define FRANK_VIDEO_H 240
/* the hi-res mode (frank_video_set_mode): a source pixel per output pixel */
#define FRANK_VIDEO_HIRES_W 640
#define FRANK_VIDEO_HIRES_H 480
/* colours the PIO back-end shows in the hi-res mode: all 256 on RP2350 (each
 * channel at the nearest DC-balanced level), the first 16 on RP2040 (indices
 * are taken & 15) */
#if PICO_RP2040
#define FRANK_VIDEO_HIRES_PIO_COLOURS 16
#else
#define FRANK_VIDEO_HIRES_PIO_COLOURS 256
#endif
/* the pairs mode (frank_video_set_mode(320, 480)): 640x480, each row 320
 * indices, each index two output pixels: the two colours its entry has
 * (frank_video_set_pairs). Every colour on both HDMI back-ends (on PIO each
 * entry's pair is sent DC-balanced, its values moved a step or two where
 * they must). frank-dos's VGA renderers: text cells, EGA's 640 pixels and
 * doubled 320-pixel modes in one table. HDMI only, and only in a firmware
 * built with FRANK_VIDEO_PAIRS=1 (its target's compile definitions): it costs
 * 2 KB of SRAM on HSTX, 4 KB on PIO. */
#define FRANK_VIDEO_PAIRS_W 320
#define FRANK_VIDEO_PAIRS_H 480

/* Source row 0..239 (each shown on two output lines), or NULL for black; in
 * the hi-res mode row 0..479 of 640 pixels, each on one line.
 * In the line IRQ: it and what it returns must be in SRAM. */
typedef const uint8_t *(*frank_video_row_fn)(uint32_t row);

/* After frank_init() (the final clk_sys). Claims DMA channels 0-1 (HSTX) or
 * 0-3 (PIO) and DMA_IRQ_0; PIO also takes all of SCRATCH_X and part of
 * SCRATCH_Y. */
void frank_video_init(void);
void frank_video_set_row_callback(frank_video_row_fn fn);
/* 320x240 (the default) or 640x480, before frank_video_start() or while the
 * output runs: then from the next vertical blank, which it waits for (HDMI;
 * VGA through vga_scan switches at once). The row callback is asked for the
 * new mode's rows from that vblank; the vsync callback runs in it after the
 * change. The 640x480 mode has a full palette on HSTX (BGR555); on PIO all
 * 256 colours on RP2350 (24 KB from the SRAM heap at the first switch: false
 * when there is none) and the first 16 on RP2040, each channel at the
 * nearest DC-balanced TMDS level (52 of 256, 16..239: a pixel next to any
 * other pixel has no pair to balance it, as a doubled pixel has), so close
 * to the asked colour, not exact; on VGA through vga_scan all 256, in the
 * colour mode set (frank_video_set_vga_colour). false: a mode the output
 * does not have (DispHSTX's VGA and composite: 320x240 only). */
bool frank_video_set_mode(int w, int h);
int frank_video_width(void);
int frank_video_height(void);
/* Or a whole frame buffer (in SRAM) of the mode's size, shown as it is: the
 * only way for composite, which scans out of the buffer itself. */
void frank_video_set_framebuffer(const uint8_t *fb);
void frank_video_set_vsync_callback(void (*fn)(void));
/* 256 RGB triplets, `stride` bytes apart; shown from the next vertical blank */
void frank_video_set_palette(const uint8_t *rgb, int stride);
/* The pairs mode's 256 entries: entry i shows rgb_a[i] then rgb_b[i] (RGB
 * triplets, `stride` bytes apart); shown from the next vertical blank. Never
 * waits (callable from an interrupt on the video core): a newer table
 * replaces one not shown yet. A no-op where there is no pairs mode. */
void frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride);
/* DVI: no HDMI data islands, preambles or guard bands, so no sound over HDMI
 * (for sinks that refuse the packets); the timing unchanged. Default true:
 * the picture starts as DVI, which every monitor shows; false is HDMI with
 * audio and info frames. Any time: taken from the next frame.
 * frank_audio_init sets it: HDMI only while the sound goes to HDMI. A
 * firmware that feeds HDMI sound without frank_audio_init asks for HDMI
 * itself. A FRANK_HDMI_DVI build is DVI whatever is asked. */
void frank_video_set_dvi(bool dvi);
/* DVI for the rest of this boot, whatever frank_video_set_dvi asks, and no
 * HDMI sound (frank_audio_available(FRANK_AUDIO_HDMI) false): for a key held
 * at power-on when the sink shows nothing. Any time. frank_input_poll calls
 * it for DEL held in the first seconds after boot (frank/input.h). The sound
 * playing on HDMI moves to the board's own output (FRANK_AUDIO_AUTO) at
 * once, and frank_audio_init(FRANK_AUDIO_HDMI) gives AUTO for the rest of
 * the boot. The standard, every firmware: the sound's default is
 * FRANK_AUDIO_AUTO (the board's DAC, HAT or PWM; HDMI only on a board with
 * none), so the picture starts as DVI; a firmware with an HDMI sound
 * setting puts it back to that default and saves it when it finds
 * frank_video_dvi_forced(), so the next boots start in DVI too. */
void frank_video_force_dvi(void);
/* forced (or a FRANK_HDMI_DVI build) */
bool frank_video_dvi_forced(void);
/* The PIO back-end's 640x480 mode needs about 27 KB of SRAM (a line's
 * symbols for every colour), taken when the mode is first turned on: from the
 * SRAM heap, unless the firmware defines this and lends a region of its own,
 * at least n bytes. A lent region is the firmware's again while the mode is
 * off (the back-end sets it up anew each time the mode is turned on). */
#include <stddef.h>
void *frank_video_hires_memory(size_t n);
/* A CRT's look for the 320x240 mode, on HSTX HDMI only, in a build with
 * FRANK_VIDEO_CRT=1 (7 KB of tables): FRANK_CRT_SCANLINES makes each row's
 * second line a darker copy of its first (the first a little brighter, so
 * the picture keeps its brightness); FRANK_CRT_GRILLE also tints the output
 * columns red, green and blue in turn (an aperture grille). Every colour of
 * the palette keeps its own value: the lines are made from the 16-bit
 * colours, not from the indices. strength 0..10: how dark the second line
 * is. From the next line; the palette's colours from its next change
 * (frank_video_set_palette). The common path's only: false once the line
 * builder is in (a line callback, a window or a catalogue mode), whose own
 * grille is FRANK_VIDEO_GRILLE. false: not on this output, or not built in. */
enum { FRANK_CRT_OFF, FRANK_CRT_SCANLINES, FRANK_CRT_GRILLE };
bool frank_video_set_crt(int mode, int strength);
/* Starts the output, its IRQ bound to the calling core (core 1). */
void frank_video_start(void);
/* Starts the output on the calling core (core 1) and never returns: idle (in
 * SRAM) runs over and over between the output's interrupts. The one way that
 * works for VGA too, whose start never returns. */
void __attribute__((noreturn)) frank_video_run(void (*idle)(void));
/* Composite (SOFTTV) and TV: PAL (625 lines) instead of NTSC (525, the
 * default); select_mode(FRANK_MODE_TV_PAL / _NTSC) is the same. Before the start. */
void frank_video_set_composite_pal(bool pal);
/* TFT: the backlight 0..10 (PWM, live; 0 is the dimmest step, never off), and
 * the panel's MADCTL flags and inversion (before frank_video_init: its command
 * list; FRANK_TFT_MADCTL_*). No-ops elsewhere. */
void frank_video_tft_brightness(int level);
void frank_video_tft_panel(uint8_t madctl, bool invert);
#define FRANK_TFT_MADCTL_BGR (1u << 3)   /* BGR pixel order */
#define FRANK_TFT_MADCTL_MV  (1u << 5)   /* row / column exchange: landscape, as these boards wire it */
#define FRANK_TFT_MADCTL_MX  (1u << 6)   /* X flip */
#define FRANK_TFT_MADCTL_MY  (1u << 7)   /* Y flip */
uint32_t frank_video_frame_count(void);
const char *frank_video_backend(void);   /* "hstx", "lut", "pio", "murm", "vga", "composite", "tv" or "tft" */
int frank_video_vb(void);                /* the same as a FRANK_VB_* (frank_video_timing's vb) */

/* ---- HDMI audio: 16-bit stereo at 44.1 kHz (or frank_hdmi_audio_rate's) ---- */

/* the ring's size in frames, a power of two (a firmware may set its own) */
#ifndef FRANK_HDMI_AUDIO_RING
#define FRANK_HDMI_AUDIO_RING 1024   /* 23 ms at 44.1 kHz, 21 at 48 */
#endif
/* Queue frames (left in the low half, right in the high half). Returns how
 * many fitted; the ring holds FRANK_HDMI_AUDIO_RING frames. A firmware that
 * feeds it from its own clock steers its rate by frank_hdmi_audio_free()
 * (pico-amiga: +-1 % about the middle), as the ring plays on the pixel clock. */
unsigned frank_hdmi_audio_write(const uint32_t *frames, unsigned n);
unsigned frank_hdmi_audio_free(void);
/* frames the HDMI output has taken so far (its real rate: 44100 a second) */
uint32_t frank_hdmi_audio_consumed(void);
/* frames the output wanted and the ring did not hold (silence went out):
 * the firmware's feed fell behind by more than the ring (a PERF counter) */
uint32_t frank_hdmi_audio_starved(void);
/* 32000, 44100 (the default) or 48000: the rate the islands announce (ACR,
 * the audio InfoFrame, the IEC 60958 channel status) and the ring plays at.
 * Any time: taken from the next frame. HSTX, the LUT and hdmi_pio; false
 * for another rate or where there is no sound (murm, VGA, composite).
 * frank_audio_init(FRANK_AUDIO_HDMI, rate) calls it. */
bool frank_hdmi_audio_rate(uint32_t hz);
/* the ACR's N and CTS for a pixel clock and a rate (pure C, the back-ends'
 * and the host test's): the recommended N, or the nearest one that makes
 * CTS whole (a fixed CTS rounded off would play the ring fast or slow);
 * false for a rate other than 32000 / 44100 / 48000 */
bool frank_hdmi_acr(uint32_t pixel_hz, uint32_t fs, uint32_t *n, uint32_t *cts);
/* IEC 60958-3 channel status bits 24-27 for the rate (44.1: 0, 48: 2, 32: 3) */
uint32_t frank_iec_rate_code(uint32_t fs);

/* ======================================================================
 * The catalogue of modes, the window, lines in the firmware's own format.
 * frank_video_modes.c is pure C (no SDK headers: the host tests build it);
 * the rest is the back-end's, HSTX today.
 * ====================================================================== */

/* ---- modes ---- */
typedef struct {
    uint32_t pixel_hz;
    uint16_t h_active, h_fp, h_sync, h_bp;   /* output pixels */
    uint16_t v_active, v_fp, v_sync, v_bp;   /* lines: the total is the sum, never "the last line" */
    uint8_t  hsync_neg, vsync_neg;           /* 1: the pulse is low (VESA 640x480, CEA); 0: high (VESA 800x600) */
    uint8_t  hz;                             /* nominal refresh; 50: frank_video_fit_frame() may refit the lines */
    uint8_t  vic;                            /* CEA VIC for the AVI InfoFrame; 0: none */
} frank_timing_t;

/* the back-ends a mode is asked for (frank_video_timing) */
enum { FRANK_VB_HSTX, FRANK_VB_PIO_LUT, FRANK_VB_PIO, FRANK_VB_VGA_PIO, FRANK_VB_VGA_HSTX,
       FRANK_VB_SOFTTV, FRANK_VB_TV, FRANK_VB_TFT };

/* The SDK's own mode ids: append only, never renumber (a firmware maps its
 * own saved byte onto them: pico-speccy's VM_*, pico-amiga's video_modes.h).
 * A mode is an output timing; what it shows is the window's (set_window: the
 * scale across is the line's xscale, down the window's yscale). Of a source
 * doubled: 640x480 shows 320x240, 720x576 360x288, 720x480 360x240; 800x600
 * frames 360x288 (720x576) in black, or shows the middle 264x200 at x3. The
 * big ones: 1024x768 the whole 320x240 at x3 (960x720, centred) or its middle
 * 256x192 at x4; 1280x720 320x240 at x3 (160-px bars); 1440x576 and 1440x480
 * the 360-wide source at x3 across and x2 down (180-px bars); 720x576 at x1.5
 * across (540 px) with the InfoFrame at 16:9 (set_aspect_16_9: VIC 18 at 540)
 * keeps a 4:3 picture's shape on a wide screen. */
enum {
    FRANK_MODE_640x480_60,     /* every display takes it; set_mode(w, h)'s mode */
    FRANK_MODE_640x480_50,     /* per machine: fit_frame() (Pentagon 48.83, 48K 50.08, 128K 50.02 Hz) */
    FRANK_MODE_720x480_60,
    FRANK_MODE_720x576_50,     /* per machine; CEA 576p (VIC 17) at 540 MHz */
    FRANK_MODE_800x600_50,     /* pico-speccy's VM 11 (x2, framed) and VM 10 (x3) */
    FRANK_MODE_800x600_60,     /* pico-amiga's VM 17: framed, 60 Hz */
    FRANK_MODE_800x600_72,     /* frank-react's (HSTX at 252 / 504) */
    /* the 75 / 90 Hz set: 37.8 MHz, clk_sys 378 only; the display's refresh,
     * not the machine's (V-Sync off). The 75 Hz rows are 1.5x the 50 Hz ones:
     * fit_frame() refits them too (Pentagon 73.3 Hz) */
    FRANK_MODE_640x480_90,
    FRANK_MODE_640x480_75,
    FRANK_MODE_720x480_90,
    FRANK_MODE_720x576_75,
    /* the big modes (a line callback, FRANK_VIDEO_MAX_W wide enough) */
    FRANK_MODE_1024x768,       /* per machine at 252 / 378 / 504 (hz 50); 59.04 Hz fixed at 540 (hz 59) */
    FRANK_MODE_1280x720_50,    /* per machine; 16:9 */
    FRANK_MODE_1280x720_60,    /* 60.00 Hz, clk_sys 378 only */
    FRANK_MODE_1440x576_50,    /* per machine; CEA 1440x576p50 (VIC 30) at 540 */
    FRANK_MODE_1440x480_60,    /* CEA 1440x480p60 (VIC 15) at 540 */
    /* the single-output displays: their one picture, 320 x 240 (a field of the
     * TV's lines; the TFT's panel, its numbers nominal: a push, not a scan) */
    FRANK_MODE_TV_PAL,         /* SOFTTV, TV: 312-line fields at 50 Hz */
    FRANK_MODE_TV_NTSC,        /* SOFTTV, TV: 262-line fields at 60 Hz */
    FRANK_MODE_TFT_320x240,    /* TFT: ST7789 / ILI9341 */
    FRANK_MODE_COUNT
};
#define FRANK_MODE_NONE (-1)

/* The widest output line this firmware builds (a compile definition): the
 * HSTX line buffers are this wide (4 lines, 2 bytes a pixel, plus a black and
 * a border line: 12 bytes a pixel in all). 800 takes every standard row and
 * 800x600; the big modes need 1024, 1280, 1440 or 1980 (1280x720 at 378).
 * A row wider than this is refused by select_mode / set_timing. */
#ifndef FRANK_VIDEO_MAX_W
#define FRANK_VIDEO_MAX_W 800
#endif
/* FRANK_VIDEO_GRILLE=1 (a compile definition): the lines' CRT grille
 * (frank_line_t.pal_odd) is taken; 0, the default, ignores pal_odd and keeps
 * the SRAM it costs (about 1.5 KB on HSTX, 1.6 KB on VGA, 1.2 KB on the LUT). */
#ifndef FRANK_VIDEO_GRILLE
#define FRANK_VIDEO_GRILLE 0
#endif

/* The timing of mode m on back-end vb at clk_sys mhz (252, 378, 504, 540, 630);
 * false when that back-end cannot make it at that clock. HSTX: the pixel
 * clock is clk_sys / 5, 10, 15 or 20 (clk_hstx = clk_sys / 1..4, five of
 * its cycles a pixel); PIO HDMI: clk_sys / 10, 15, 20... (a divider of a
 * whole or half number); VGA PIO: any divider of 2 or more (in 1/16 steps:
 * a fractional one runs a little off the row's nominal pixel clock). */
bool frank_video_timing(int m, int vb, unsigned mhz, frank_timing_t *t);
/* A row of the firmware's own against the same rules: false where vb cannot
 * make its pixel clock at mhz, or a field is out of range (HSTX: a line's
 * h_active a multiple of 4, hsync at least 44 pixels for the data island,
 * back porch at least 10 for the video preamble). */
bool frank_timing_check(const frank_timing_t *t, int vb, unsigned mhz);
/* A 50 Hz row's line count fitted to the emulated frame (period in ns, e.g.
 * Pentagon 71680 T at 3.5 MHz = 20480000 ns): v_bp changes so that the
 * display runs at the machine's rate, never fewer than 6 lines of back porch
 * (pico-speccy's graphics_big_mode_fit). A 75 Hz row is fitted to 1.5x the
 * machine's rate. false (and t unchanged): any other row, or frame_ns 0. */
bool frank_timing_fit(frank_timing_t *t, uint32_t frame_ns);
/* the line rate and refresh of a row, in Hz x 1000 */
uint32_t frank_timing_line_mhz(const frank_timing_t *t);
uint32_t frank_timing_refresh_mhz(const frank_timing_t *t);
uint16_t frank_timing_h_total(const frank_timing_t *t);
uint16_t frank_timing_v_total(const frank_timing_t *t);
const char *frank_mode_name(int m);   /* "720x576@50" */

/* A mode from the catalogue, at the running clk_sys: before start, or while
 * running (a black frame in between; from any core). false: this back-end
 * cannot make it here (nothing changes). The window is reset to the whole
 * active area at x2 (frank_video_set_window after it). */
bool frank_video_select_mode(int m);
/* A row of the firmware's own, outside the catalogue (the same checks) */
bool frank_video_set_timing(const frank_timing_t *t);
int  frank_video_mode(void);                      /* FRANK_MODE_*, or FRANK_MODE_NONE for a firmware's row */
const frank_timing_t *frank_video_cur_timing(void);
/* The emulated frame period for the 50 Hz modes (above); 0: the table's own.
 * Applied at the next select_mode / set_timing, and at once to a running
 * 50 Hz mode. */
void frank_video_fit_frame(uint32_t frame_ns);
/* AVI InfoFrame: the picture aspect, 16:9 or 4:3. The VIC follows the mode
 * where it is CEA, and 16:9 turns 576p's 17 into 18 (the other CEA rows,
 * 1440x576p and 1440x480p, are 16:9 frames already: VIC 30, 15). Not
 * called: no aspect is sent (as before). */
void frank_video_set_aspect_16_9(bool wide);

/* ---- the window: where the picture sits in the output ---- */
typedef struct {
    int16_t  x, y;        /* the picture's top left: output pixels, output lines */
    int16_t  w, h;        /* the picture: output pixels, output lines (h = rows x yscale) */
    int16_t  src_x;       /* the first source column shown, in output pixels (a line of
                             xscale 2 starts at its pixel src_x / 2): a cut, e.g. a
                             720-wide picture's middle 640 */
    int16_t  src_y;       /* the first source row shown */
    uint8_t  yscale;      /* output lines a source row covers: 1..4 */
    uint8_t  pad;
    uint16_t border;      /* RGB444 (0x0RGB) round the picture */
} frank_window_t;
void frank_video_set_window(const frank_window_t *w);   /* from the next frame */
const frank_window_t *frank_video_cur_window(void);

/* ---- lines ---- */
/* Pixel formats of a line. The 12-bit ones every back-end that takes lines
 * takes; the 24-bit ones (XRGB8888 pixels, PAL8 through an XRGB8888 palette)
 * are for HSTX and the TFT, later. frank_video_formats() says which this
 * back-end takes (bit n = FRANK_PX_n); 0: no line callback here. */
enum { FRANK_PX_PAL8, FRANK_PX_PAL4, FRANK_PX_RGB444, FRANK_PX_RGB555,
       FRANK_PX_XRGB8888, FRANK_PX_PAL8_XRGB };
enum { FRANK_LINE_DIM = 1, FRANK_LINE_DIM2 = 2,     /* the line's colours to 3/4, to 1/2 (scanlines) */
       FRANK_LINE_GRILLE4 = 4 };                    /* pal_odd is three palettes: a grille of pitch 4 */
uint32_t frank_video_formats(void);

/* A line, as the callback fills it in (explicit widths: shared with
 * -fno-short-enums code). RGB444 is 0x0RGB in a uint16_t; RGB555 is BGR555
 * (R in bits 4:0, as the common mode's HSTX palette); PAL4 is two pixels a
 * byte, the high nibble first. */
typedef struct {
    const void     *px;      /* in SRAM; NULL: the line in the border colour */
    const void     *pal;     /* PAL8 / PAL4: this line's palette, uint16_t RGB444
                                entries (256 / 16); NULL: the frame palette (set_palette) */
    const void     *pal_odd; /* NULL, or a CRT grille on a PAL8 / PAL4 line: the palette
                                (pal's entries, as many) of the odd output columns,
                                the even ones taking pal; with FRANK_LINE_GRILLE4
                                three such palettes one after the other, for the
                                columns 1, 2 and 3 of each four. Columns count from
                                the active area's left edge, so the mask stays put
                                whatever the window. The DIM flags dim these too.
                                Taken by VGA (not PWM), the LUT (a page a line; x2
                                and x4 lines) and HSTX's line builder, in a firmware
                                built with FRANK_VIDEO_GRILLE=1; elsewhere the line
                                shows pal alone */
    uint16_t w;              /* pixels in this line */
    uint8_t  fmt;            /* FRANK_PX_* */
    uint8_t  xscale;         /* output pixels a pixel covers: 2 (a lores line, doubled),
                                1 (a hires line: w pixels across w output pixels), 3 or
                                4 (the big modes), or FRANK_XSCALE_3_2 (three output
                                pixels for two: 720x576 at 16:9, 1440 from 960) */
    uint8_t  flags;          /* FRANK_LINE_* */
    uint8_t  pal_n;          /* PAL8: the palette entries the line uses, 1..255 (0: all
                                256); VGA turns only these into pin bytes each line */
} frank_line_t;
#define FRANK_XSCALE_3_2 15   /* x1.5: the pattern a, a, b per two source pixels */

/* Source row `row` (src_y + the line's row), `sub` = which of its yscale
 * output lines. In the line IRQ on the video core, one to two lines before
 * the beam: it and all it points at must be in SRAM, and it must point at a
 * finished row. frank_video_set_row_callback(fn) is the built-in one: fn(row)
 * as PAL8 on the frame palette. false: this back-end takes no lines
 * (frank_video_formats() == 0). Setting a line callback switches HSTX to
 * 12-bit colour (0x0RGB nibbles straight into the TMDS lanes, at a 240/255
 * peak); the common mode keeps its BGR555 palette. */
typedef void (*frank_video_line_fn)(uint32_t row, uint32_t sub, frank_line_t *out);
bool frank_video_set_line_callback(frank_video_line_fn fn);

/* ---- VGA: the colour of the 2-bit-a-channel ladder ---- */
/* Solid: the nearest of 64 colours; Checker: a 2x2 checkerboard, 7 levels a
 * channel; Dither: Bayer 2x2, 13 levels (PIO's default); Dither4: Bayer 4x4,
 * 49 levels, a coarser pattern (the dithers mix in linear light); PWM: four
 * sub-samples inside each pixel, 13 levels on PIO and 13..37 on HSTX, no
 * pattern (HSTX's default; on PIO four bytes a pixel, the state machine at four
 * times the pixel clock, a monitor that takes one sample a pixel shows stripes:
 * the phase knob). Before frank_video_start any; after it the dithers and
 * Solid live, PWM in or out of a PIO scanout not (false: its line width is
 * fixed at the first mode). false on a back-end that is not VGA. */
enum { FRANK_VGA_SOLID, FRANK_VGA_CHECKER, FRANK_VGA_DITHER, FRANK_VGA_DITHER4, FRANK_VGA_PWM };
bool frank_video_set_vga_colour(int mode);
int frank_video_vga_colour(void);              /* -1: not VGA */
/* PWM's four sub-samples rotated by n (0..3), live: for a monitor whose
 * sample point lands on the bright phase (vertical stripes at 576p) */
void frank_video_set_vga_pwm_phase(int n);
/* The VGA serializer's clock (pure C): clk_hstx = sys_hz / div (1..4, an even
 * divider first, clk_hstx at most 180 MHz), k = clk_hstx / pixel_hz cycles a
 * pixel (1..32), both whole; false where no pair makes the pixel clock. */
bool frank_vga_hstx_div(uint32_t sys_hz, uint32_t pixel_hz, int *div, int *k);

/* ---- the output ---- */
/* What this image drives. FRANK_VIDEO_OUT=auto (HDMI and VGA on the same eight
 * pins, one image for both): frank_video_init() probes the pins first (a VGA
 * ladder ties the first two together through the monitor's load, an HDMI
 * connector does not: pico-speccy's graphics_init), or the firmware decides
 * with frank_video_select_output() before it; a fixed build answers its own. */
enum { FRANK_VIDEO_OUTPUT_HDMI, FRANK_VIDEO_OUTPUT_VGA, FRANK_VIDEO_OUTPUT_COMPOSITE, FRANK_VIDEO_OUTPUT_TV,
       FRANK_VIDEO_OUTPUT_TFT };
int frank_video_output(void);
int frank_video_probe(void);                   /* the pins' verdict (auto), else the build's output */
bool frank_video_select_output(int output);    /* auto, before frank_video_init: false if not built */

/* ---- timing for the firmware ---- */
/* Output lines begun since the start, counted so that a multiple of
 * frank_video_frame_lines() is the picture's first line (the window's row
 * src_y): pico-amiga starts an emulated frame when the scan is 70 % into
 * the picture (one frame buffer, never a cut). A 50 Hz mode paces by its
 * frame; a 60 Hz one by the 20 ms of a PAL frame counted in lines (a moving
 * cut, pico-speccy's V-Sync off). Back-ends without a line count (PIO,
 * murm, DispHSTX's VGA, composite) count frames x frame_lines. */
uint32_t frank_video_lines(void);
uint32_t frank_video_frame_lines(void);
uint32_t frank_video_late_lines(void);   /* lines the IRQ served after their DMA had started */
/* PIO LUT: lines in which the serializer ran dry (the picture tore), and the
 * microseconds its line builds have taken in all (a firmware's PERF line:
 * the scanout's share of the video core). 0 on the other back-ends. */
uint32_t frank_video_stalled_lines(void);
uint32_t frank_video_build_us(void);

/* ---- the back-ends that build lines on the CPU (PIO LUT) ---- */
/* On the video core, between the firmware's own steps: one output line
 * built, if the DMA was within two lines of the last (true), else nothing
 * (false: the firmware's turn). frank_video_run(idle) does it before every
 * call of idle; a firmware with its own loop on the video core calls it in
 * every step, each step shorter than a line. A no-op (false) on the other
 * back-ends, whose line IRQ builds. */
bool frank_video_pump(void);
/* PIO LUT: palette colours snapped to the levels whose doubled TMDS pair is
 * one character twice (pico-speccy's Capture card mode): an MS2130 capture
 * card's pixel-phase stage turns an ordinary pair into two colours. Any
 * time (the tables are remade: a frame may flicker). false where the
 * hardware makes the characters (HSTX) and there is nothing to snap. */
bool frank_video_set_colour_snap(bool on);
/* HDMI: the clock pair's pads. soft: 8 mA and a slow slew (the clock is the
 * board's strongest aggressor, next to a data pair: pico-speccy's Video >
 * HDMI > Clock drive, from m1p1 + Samsung S27AG300N); else 12 mA and a fast
 * slew, as the data pairs (the Waveshare RP2350B-Plus-W at 378 MHz needs it).
 * Any time, from any core: pad registers only. The build's default is
 * FRANK_HDMI_SOFT_CLK; until this is called (or with that default off) a
 * back-end keeps its own pad setting. A no-op off HDMI. */
void frank_video_set_clock_drive(bool soft);
/* PIO LUT: its entry window (34 KB and more, by the knobs) for a firmware's
 * other scanout while this one is not running (pico-amiga's VGA borrows it:
 * one scanout runs per boot). NULL: running, too small, or another back-end. */
void *frank_video_spare(uint32_t size);

#ifdef __cplusplus
}
#endif
