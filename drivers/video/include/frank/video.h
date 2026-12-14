/*
 * frank-sdk — HDMI out on every board, whichever back-end it needs.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * The common mode is 640x480@60 from a 320x240 8-bit picture: each source
 * pixel is shown 2x2, through a 256-entry palette. It works on the HSTX
 * boards (M2, NA, NB, FZ: drivers/video/hstx, pico_hdmi's psx_video) and the
 * PIO boards (Z0, M1: drivers/video/pio, frank-quake2's hdmi_pio) alike, each
 * with sound (HDMI data islands) or without (DVI). An HSTX board can take the
 * PIO back-end too: cmake -DFRANK_HDMI_BACKEND=pio. HSTX boards also have
 * 16-bit lines and 800x600 through psx_video.h itself. Any HDMI board can
 * take murm (cmake -DFRANK_HDMI_BACKEND=murm, drivers/video/murm): plain DVI
 * over PIO for older DVI monitors, 320x240 only, no HDMI sound (no
 * frank_hdmi_audio_*: frank_audio has no HDMI output then).
 *
 * The output is chosen per build, as the pins are shared (cmake
 * -DFRANK_VIDEO_OUT=hdmi|vga|composite; hdmi is the default): VGA through the
 * HSTX on the GPIO12-19 ladder (M2, PC: DispHSTX, time-dithered colour) or
 * through PIO on any pins (M1 too: FRANK_VGA_BACKEND=pio, a 2-pixel dither),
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
 * VGA through PIO switches at once). The row callback is asked for the new
 * mode's rows from that vblank; the vsync callback runs in it after the
 * change. The 640x480 mode has a full palette on HSTX (BGR555); on PIO all
 * 256 colours on RP2350 (24 KB from the SRAM heap at the first switch: false
 * when there is none) and the first 16 on RP2040, each channel at the
 * nearest DC-balanced TMDS level (52 of 256, 16..239: a pixel next to any
 * other pixel has no pair to balance it, as a doubled pixel has), so close
 * to the asked colour, not exact; on VGA through PIO (vga_pio) all 256, each
 * the nearest of the ladder's 64 colours. false: a mode the output does not
 * have (DispHSTX's VGA and composite: 320x240 only). */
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
 * (frank_video_set_palette). false: not on this output, or not built in. */
enum { FRANK_CRT_OFF, FRANK_CRT_SCANLINES, FRANK_CRT_GRILLE };
bool frank_video_set_crt(int mode, int strength);
/* Starts the output, its IRQ bound to the calling core (core 1). */
void frank_video_start(void);
/* Starts the output on the calling core (core 1) and never returns: idle (in
 * SRAM) runs over and over between the output's interrupts. The one way that
 * works for VGA too, whose start never returns. */
void __attribute__((noreturn)) frank_video_run(void (*idle)(void));
/* Composite: PAL (625 lines) instead of NTSC (525, the default). Before the start. */
void frank_video_set_composite_pal(bool pal);
uint32_t frank_video_frame_count(void);
const char *frank_video_backend(void);   /* "hstx", "pio", "vga" or "composite" */

/* ---- HDMI audio: 16-bit stereo at 44.1 kHz ---- */

/* Queue frames (left in the low half, right in the high half). Returns how
 * many fitted; the ring holds FRANK_HDMI_AUDIO_RING frames (1024 = 23 ms). */
unsigned frank_hdmi_audio_write(const uint32_t *frames, unsigned n);
unsigned frank_hdmi_audio_free(void);
/* frames the HDMI output has taken so far (its real rate: 44100 a second) */
uint32_t frank_hdmi_audio_consumed(void);

#ifdef __cplusplus
}
#endif
