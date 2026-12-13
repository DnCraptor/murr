/*
 * MURR — VGA through a resistor ladder (eight pins: B0 B1 G0 G1 R0 R1 HS VS),
 * from the catalogue's rows, the window and lines in the firmware's own format
 * (frank/video.h), for frank_video.c. One scanout, two transports:
 *   PIO   any pin base: one state machine, `out pins, 8`, a byte a pixel, or
 *         four (the PWM sub-samples) with the state machine at four times
 *         the pixel clock;
 *   HSTX  GPIO 12-19 only: the serializer, a 32-bit word a pixel (four phase
 *         bytes, k clk_hstx cycles a pixel: pico-speccy's vga_hstx.c).
 * Every line is a whole template with its syncs (blank, vsync, two picture
 * lines in turn); a control DMA channel loads the next template's address
 * into the data channel; its interrupt, one a line, builds the line after
 * next into the template that is not on the wire (vga-nextgen's design).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "frank/video.h"
#include "hardware/pio.h"

enum { VGA_SCAN_PIO, VGA_SCAN_HSTX };

/* the line source: frank_video.c's line callback, or the common mode's rows */
typedef void (*vga_scan_line_fn)(uint32_t row, uint32_t sub, frank_line_t *out);

extern volatile uint32_t vga_scan_frames;      /* frames begun */
extern volatile uint32_t vga_scan_late;        /* interrupts that ended after the next line began */
extern volatile uint32_t vga_scan_stalls;      /* PIO: the FIFO ran dry (a line late on the wire) */
extern volatile uint32_t vga_scan_irq_max_us;  /* the longest interrupt since the last read */

/* The pins and the transport: claims a state machine (PIO) and two DMA
 * channels. Nothing runs before vga_scan_start(). */
bool vga_scan_init(int transport, PIO pio, unsigned base_pin);
int vga_scan_transport(void);

/* FRANK_VGA_* (frank/video.h). Before vga_scan_configure: any. After: the
 * dithers and Solid live (the tables rebuilt, a frame of mixed colours), PWM
 * in or out only where the width stays (HSTX: every pixel is a word); on PIO
 * PWM widens the templates (four bytes a pixel): reboot-class, false. */
bool vga_scan_set_colour(int mode);
int vga_scan_colour(void);
/* the four sub-samples rotated by n (0..3): live */
void vga_scan_set_pwm_phase(int n);

/* Whether the transport makes the row at this clk_sys and the line fits the
 * templates (a narrow line a multiple of 4 bytes). */
bool vga_scan_can(const frank_timing_t *t);
/* The row into the templates and the clock; stops a running output (restart
 * it with vga_scan_start). false: not this row, or no memory for its line. */
bool vga_scan_configure(const frank_timing_t *t);

/* the picture: where it sits and what feeds it */
void vga_scan_set_window(const frank_window_t *w);   /* now: in the blank hook or before start (flash) */
void vga_scan_set_source(vga_scan_line_fn fn, const uint16_t *frame_pal12);
/* called in the interrupt on the first blanking line of each frame (palette,
 * window and vsync callback: frank_video.c's), and must be in SRAM */
void vga_scan_set_blank_hook(void (*fn)(void));

/* The interrupt on the calling core (the first start), the DMA going. */
void vga_scan_start(void);
void vga_scan_stop(void);

/* lines begun since the first start, line 0 the first active line */
uint32_t vga_scan_lines(void);
/* bytes of SRAM the scanout holds (the tables, the line palette, the templates) */
uint32_t vga_scan_mem_bytes(void);
/* the line formats the renderer was built for (bit n = FRANK_PX_n: FRANK_VGA_FORMATS) */
uint32_t vga_scan_formats(void);
/* the PWM weights in force: k (cycles a pixel; PIO 2), 0 when the pixels are narrow */
int vga_scan_pwm_k(void);
