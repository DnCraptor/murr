/*
 * MURR — TFT: an ST7789 or ILI9341 panel (320 x 240, 16-bit colour) over a
 * PIO SPI (data and clock on two pins, CS / DC / RST as GPIOs, the backlight
 * on PWM), from pico-speccy's drivers/st7789. A frame is pushed, not
 * scanned: frank_video.c opens the panel's window, then sends rows of 565
 * pixels by DMA, one while the next is built (frank_video_pump).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hardware/pio.h"

#define TFT_W 320
#define TFT_H 240

typedef struct {
    uint8_t cs, rst, led, dc, data, clk;
} tft_pins_t;

/* The panel up (its command list: reset, 16-bit colour, inversion, MADCTL,
 * the whole screen black) and the backlight on; blocks ~200 ms. ili9341:
 * RGB565, else (ST7789) BGR565 with MADCTL's X order set as pico-speccy does. */
bool tft_spi_init(PIO pio, const tft_pins_t *pins, bool ili9341, uint8_t madctl, bool invert);
void tft_spi_brightness(int level);   /* 0..10 */
/* a pixel of 0x0RGB / of 8-bit R, G, B in the panel's 565 */
uint16_t tft_spi_565_444(uint32_t c);
uint16_t tft_spi_565_888(uint32_t r, uint32_t g, uint32_t b);

/* the frame: the window and RAMWR (a few us of commands), the rows, the end */
void tft_spi_frame_begin(void);
void tft_spi_row(const uint16_t *px, uint32_t n);   /* by DMA: returns at once */
bool tft_spi_busy(void);                             /* the last row still going */
void tft_spi_frame_end(void);                        /* waits for the last bits */
