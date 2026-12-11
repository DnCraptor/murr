/*
 * frank-sdk — the LUT HDMI back-end's hardware: a PIO TMDS serializer fed by
 * a DMA chain that turns entry numbers into entries (tmds_lut.h), the line
 * IRQ, and the pump that keeps the lines built ahead of the beam.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * From pico-amiga's src/pico/video_pio.c (pico-speccy's PIO HDMI scheme).
 * The chain:
 *   line_ctrl  writes the next line's address (a ring of four buffers) into
 *              line's trigger alias; its completion IRQ counts the lines
 *   line       the line's numbers -> the converter SM (16-bit transfers)
 *   converter  number -> window | number << 4 (the window's base in X)
 *   lut_ctrl   that address -> lut's trigger alias
 *   lut        the entry's four words -> the TMDS SM, then back to lut_ctrl
 * It runs by itself; nothing has to happen within a line's blanking. The
 * lines are built by hdmi_lut_pump() on the video core, LEAD lines ahead of
 * the one the DMA has begun: frank_video.c composes them (the window, the
 * line callback, the islands), this file only asks for them.
 */
#ifndef HDMI_LUT_H
#define HDMI_LUT_H

#include <stdbool.h>
#include <stdint.h>
#include "frank/video.h"
#include "tmds_lut.h"

/* lines built ahead of the one the DMA has begun: the slack a build has is
 * LEAD lines. 3 with four pages and more (a page is reused LEAD + 2 lines
 * after its own, and the line that copied it has gone out); 2 with three. */
/* lines built ahead of the one the DMA begins: three where the pages allow
 * (a page is rewritten LEAD + 1 lines after its own; a row's second line
 * copies its first's numbers, so that page must outlive one more: 5 pages),
 * two with 4 (copying still) or 3 (no copying) */
#define HDMI_LUT_LEAD (TL_PAGES >= 5 || TL_PAGES == 1 ? 3 : 2)

/* line `l` (a running count from the start), at vertical position `v`, into
 * `items` (TL_LINE_MAX slots): ring slot `slot` = l & 3. Runs on the video
 * core outside the IRQ, with LEAD lines of time. l == 0: the output (re)started. */
typedef void (*hdmi_lut_build_fn)(uint32_t l, uint32_t v, uint16_t *items, uint32_t slot);

/* the entry window: first in RAM, 64 KB-aligned (ld/frank_ram_first.ld) */
extern tl_entry_t hdmi_lut_window[TL_ENTRIES];

/* claims two state machines of the board's video PIO and four DMA channels;
 * panics if the window is not inside one 64 KB block */
void hdmi_lut_init(hdmi_lut_build_fn build);
/* false: a row this back-end cannot lay out (tl_timing_ok) or clock here */
bool hdmi_lut_can(const frank_timing_t *t);
/* the row: the serializer's clock divider and the line's length. On the
 * video core; stops a running output first (hdmi_lut_start again). false:
 * hdmi_lut_can is false. */
bool hdmi_lut_configure(const frank_timing_t *t);
/* builds the first LEAD lines, starts the chain; DMA_IRQ_0 on this core */
void hdmi_lut_start(void);
void hdmi_lut_stop(void);   /* on the video core */
bool hdmi_lut_running(void);
/* one line built if the DMA was within LEAD of the last; false: nothing to do */
bool hdmi_lut_pump(void);
uint32_t hdmi_lut_lines(void);   /* lines the DMA has begun since the start */
const uint16_t *hdmi_lut_items(uint32_t slot);   /* ring slot `slot`: its numbers (a line built) */
void hdmi_lut_set_vsync_callback(void (*fn)(void));   /* in the IRQ, at the first vsync line */
/* the window, for another scanout while this one is not running (NULL: running, or too small) */
void *hdmi_lut_spare(uint32_t size);

extern volatile uint32_t hdmi_lut_frames, hdmi_lut_late, hdmi_lut_stalls;
extern volatile uint32_t hdmi_lut_irq_max_us, hdmi_lut_build_max_us;
extern volatile uint32_t hdmi_lut_build_us, hdmi_lut_builds;   /* the builds' time in all, their count */

#endif /* HDMI_LUT_H */
