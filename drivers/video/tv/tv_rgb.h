/*
 * MURR — TV: 15 kHz RGB with composite sync on the VGA ladder's eight pins
 * (two bits a gun, the sync on bit 6), PAL or NTSC line timing, for a TV's
 * RGB (SCART) input. pico-speccy's drivers/tv/tv.c: a PIO state machine
 * turns each byte of a line (a palette index) into the address of its entry
 * in a 16-bit table, a DMA channel moves the entry (two pin bytes: the
 * colour as two samples, 7 levels a gun) into the output state machine at
 * twice the sample clock; the CPU only copies indices, ahead of the beam,
 * from a timer IRQ. The frame palette only: 240 colours (indices 240..255
 * are the sync templates; a picture's 240..255 show black).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hardware/pio.h"

extern volatile uint32_t tv_rgb_fields;      /* fields begun (two a frame) */
extern volatile uint32_t tv_rgb_irq_max_us;  /* the longest timer IRQ since the last read */

/* The pins, the state machines (two) and four DMA channels; nothing runs yet. */
bool tv_rgb_init(PIO pio, unsigned base_pin, bool pal);
/* row y (0..239) of the picture, 320 indices in SRAM, or NULL (black); in the IRQ */
void tv_rgb_set_row_source(const uint8_t *(*fn)(uint32_t y));
void tv_rgb_set_vsync(void (*fn)(void));      /* each field, after its row 239; in the IRQ */
/* i < 240; any time, before init too (an entry never set is 0: the sync
 * level, so set all 240 first) */
void tv_rgb_set_palette(uint8_t i, uint8_t r, uint8_t g, uint8_t b);
/* The DMA going and the line timer's IRQ on the calling core. */
void tv_rgb_start(void);
