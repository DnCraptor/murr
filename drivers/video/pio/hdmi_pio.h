/*
 * frank-quake2 — Quake II for RP2350
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * PIO HDMI (DVI) output for boards whose HDMI pins are not the HSTX ones
 * (Z0: Waveshare RP2350-PiZero, GPIO 32..39). From the frank-msx / pico-nes
 * driver: DMA turns each 8-bit pixel into its TMDS words through a 4 KB
 * table, a PIO shifts them out. 640x480@60, a 320x240 8-bit source doubled
 * both ways, as HDMI: a data island in every line (audio, or a null packet).
 *
 * The same entry points as the HSTX driver (psx_video.h) where they apply.
 */

#ifndef HDMI_PIO_H
#define HDMI_PIO_H

#include <stdbool.h>
#include <stdint.h>

/* source row 0..239 for the next pair of output lines, NULL: black. Runs in
 * the DMA IRQ: it and what it returns must be in SRAM. */
typedef const uint8_t *(*hdmi_pio_row_cb_t)(uint32_t row);
typedef void (*psxv_vsync_cb_t)(void);

/* after the final sys clock is set (252 MHz multiple); claims DMA channels
 * 0..3, two state machines of pio0, DMA_IRQ_0 (taken by psxv_start), all of
 * SCRATCH_X and SCRATCH_Y */
void psxv_init(void);
void hdmi_pio_set_row_callback(hdmi_pio_row_cb_t cb);
void psxv_set_vsync_callback(psxv_vsync_cb_t cb);

/* starts the output, the IRQ bound to the calling core */
void psxv_start(void);

/* 256 RGB triplets, stride bytes apart, into the staging table; shown from
 * the next vblank after hdmi_pio_show_palette(). Waits for a pending one. */
void hdmi_pio_load_palette(const uint8_t *rgb, int stride);
/* frank-sdk: 640x480, a source pixel per output pixel, rows 0..479 of 640
 * bytes, each channel at the nearest DC-balanced TMDS level (52 of 256,
 * 16..239): all 256 colours on RP2350 (24 KB from the SRAM heap at the first
 * switch: false when there is none), the first 16 (indices & 15) on RP2040.
 * Before psxv_start(), or while the output runs: then from the next vblank
 * (it waits for it, a frame at most), the palette table remade for the mode. */
bool hdmi_pio_set_hires(bool on);
/* frank-sdk: 640x480 as 320 indices a line, rows 0..479, each index two
 * output pixels of the two colours hdmi_pio_load_pairs gave it (frank-dos) */
void hdmi_pio_set_pairs(bool on);
/* the pairs mode's 256 entries: entry i shows rgb_a[i] then rgb_b[i] (RGB
 * triplets, stride bytes apart); from the next vblank after
 * hdmi_pio_show_palette() */
void hdmi_pio_load_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride);
void hdmi_pio_show_palette(void);
int hdmi_pio_palette_pending(void);

/* HDMI audio: the source returns the next stereo frame (left | right << 16)
 * at a quarter of the rate (11025 Hz at 44.1 kHz); each audio packet carries
 * 4 samples interpolated up to it. Called from the IRQ: it and what it reads
 * must be in SRAM. */
typedef uint32_t (*hdmi_pio_audio_source_t)(void);
void hdmi_pio_set_audio_source(hdmi_pio_audio_source_t source);
/* 32000, 44100 (the default) or 48000: the ACR, the audio InfoFrame, the
 * channel status and the packets a line, from the next blanking on; false
 * for another rate */
#include <stdbool.h>
bool hdmi_pio_set_audio_rate(uint32_t hz);

/* frank-sdk: DVI (true) or HDMI with data islands (false, the default) */
#include <stdbool.h>
void hdmi_pio_set_dvi(bool on);
extern volatile uint32_t psxv_frame_count;
extern volatile uint32_t psxv_irq_us, psxv_irq_max_us, psxv_resyncs;
#if PICO_RP2040
extern volatile uint32_t psxv_fifo_stalls;
#endif

#endif /* HDMI_PIO_H */
