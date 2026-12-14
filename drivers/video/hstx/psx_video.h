/*
 * frank-castle — Castlevania: Symphony of the Night port for RP2350
 *
 * HSTX DVI/HDMI output for PS1-format (BGR555) scanlines.
 * Derived from pico_hdmi by fliperama86 (public domain / Unlicense).
 *
 * frank-react: output is 800x600@72 (50.4 MHz), see psx_video.c. Each output
 * line is fed straight from a caller-owned buffer by DMA:
 *   - PSXV_LINE_DOUBLE: 320 PS1 pixels (u16), written to the HSTX FIFO as
 *     16-bit DMA transfers. The bus replicates the halfword into both halves
 *     of the FIFO word, so every pixel is emitted twice -> 640 pixels.
 *   - PSXV_LINE_NATIVE: 640 PS1 pixels (u16), 32-bit DMA, 1:1.
 *   - PSXV_LINE_DOUBLE_LM: like DOUBLE, but the HSTX itself sends the first
 *     PSXV_LM_OUT black pixels (a TMDS repeat command): the buffer holds the
 *     remaining 320 - PSXV_LM_OUT / 2 pixels. Frame buffers then need no
 *     left margin in memory.
 *
 * frank-sdk: the mode is any row of frank/video.h's catalogue or the
 * caller's own (psxv_set_timing), the pixels BGR555 or RGB444
 * (psxv_set_pixel_format), the syncs of either polarity per axis, the audio
 * at 32 / 44.1 / 48 kHz, a line counter for pacing (psxv_lines).
 *
 * The line callback runs in the DMA IRQ during h-blank. It must only hand
 * back a pointer to an already prepared buffer.
 */

#ifndef PSX_VIDEO_H
#define PSX_VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include "frank/video.h"   /* frank_timing_t */

#define PSXV_OUT_W 800   /* frank-react: the largest mode, VESA 800x600@72 */
#define PSXV_OUT_H 600

typedef enum {
    PSXV_LINE_DOUBLE = 0, /* 320 source pixels, each shown twice */
    PSXV_LINE_NATIVE = 1, /* 640 source pixels */
    PSXV_LINE_DOUBLE_LM = 2, /* black left margin from the HSTX, then 288 doubled */
} psxv_line_mode_t;
#define PSXV_LM_OUT 64 /* output pixels of left margin in PSXV_LINE_DOUBLE_LM */

/* the 16-bit pixel the TMDS expander takes (psxv_set_pixel_format, before start) */
enum { PSXV_FMT_BGR555 = 0, /* PS1 VRAM: R 4:0, G 9:5, B 14:10 (the default) */
       PSXV_FMT_RGB444 = 1  /* 0x0RGB nibbles, straight into the lanes (240/255 peak) */ };

/* Shared between code built with and without -fno-short-enums: no enum
 * fields, every member has an explicit width. */
typedef struct {
    const uint16_t *pixels; /* BGR555 (PS1 VRAM format), bit 15 ignored; or RGB444 */
    uint8_t mode;           /* psxv_line_mode_t */
} psxv_line_t;

/* out_line: 0..psxv_out_h()-1 */
typedef void (*psxv_line_cb_t)(uint32_t out_line, psxv_line_t *line);
typedef void (*psxv_vsync_cb_t)(void);
typedef void (*psxv_task_fn)(void);

/* Call after the final sys clock is set. sys clock must be a multiple of
 * 126 MHz (252/378/504), or 540. Claims DMA channels 0 and 1 and DMA_IRQ_0. */
void psxv_init(void);

void psxv_set_line_callback(psxv_line_cb_t cb);
void psxv_set_vsync_callback(psxv_vsync_cb_t cb);

/* The output mode: 800x600@72 (the default) or 640x480@60 (the catalogue's
 * rows at the running clk_sys); any time, from any core (the output stops
 * for a frame). false: no such mode. */
bool psxv_set_mode(int w, int h);
/* frank-sdk: any row (checked with frank_timing_check for HSTX at the
 * running clk_sys); the same stop and restart when running. The line
 * buffers the caller hands over must be as wide as its h_active. */
bool psxv_set_timing(const frank_timing_t *t);
const frank_timing_t *psxv_timing(void);
int psxv_out_w(void);
int psxv_out_h(void);
void psxv_set_pixel_format(int fmt);   /* PSXV_FMT_*; takes effect at the (re)start */
/* AVI InfoFrame picture aspect: 0 none (the default), 1 4:3, 2 16:9 */
void psxv_set_aspect(int aspect);

/* Pure DVI (no data islands). Default false = HDMI with null/audio islands.
 * Any time: taken at the top of the next frame. */
void psxv_set_dvi_mode(bool enabled);
bool psxv_get_dvi_mode(void);

/* HDMI audio over data islands. Samples are pushed with psxv_audio_push(). */
void psxv_set_audio_sample_rate(uint32_t sample_rate);

/* Starts HSTX + DMA with the IRQ bound to the calling core. Returns. */
void psxv_start(void);

/* Incremented once per frame at the start of vsync. */
extern volatile uint32_t psxv_frame_count;
/* the line being prepared: 0..psxv_out_h()-1 active, then the vertical blank */
uint32_t psxv_beam_line(void);
/* frank-sdk: output lines begun since the start, a multiple of the frame's
 * total at the first active line (the vertical blank is counted before it) */
uint32_t psxv_lines(void);

#endif /* PSX_VIDEO_H */
