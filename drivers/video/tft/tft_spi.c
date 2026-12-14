/*
 * MURR — TFT over PIO SPI (tft_spi.h). From pico-speccy's drivers/st7789/
 * st7789.c (the command list, the PIO SPI, the 20 kHz backlight PWM, the
 * pixel orders: ILI9341 RGB565, ST7789 BGR565); the frame push split into
 * rows for frank_video_pump instead of one blocking refresh_lcd().
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "tft_spi.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "pico/stdlib.h"
#include "tft_spi.pio.h"

#ifndef FRANK_TFT_SPI_MHZ
#define FRANK_TFT_SPI_MHZ 62.5f   /* the state machine's clock: two cycles a bit (pico-speccy's) */
#endif
#define MADCTL_MX (1u << 6)

static PIO pio;
static uint sm;
static int ch = -1;
static tft_pins_t pin;
static bool rgb;   /* ILI9341: RGB565; ST7789: BGR565 */

static inline void dc_cs(bool dc, bool cs) {
    sleep_us(5);
    gpio_put_masked(1u << pin.dc | 1u << pin.cs, (uint32_t)dc << pin.dc | (uint32_t)cs << pin.cs);
    sleep_us(5);
}

static void write_cmd(const uint8_t *cmd, uint32_t count) {
    tft_spi_wait_idle(pio, sm);
    dc_cs(0, 0);
    tft_spi_put(pio, sm, *cmd++);
    if (count >= 2) {
        tft_spi_wait_idle(pio, sm);
        dc_cs(1, 0);
        for (uint32_t i = 0; i < count - 1; ++i) tft_spi_put(pio, sm, *cmd++);
    }
    tft_spi_wait_idle(pio, sm);
    dc_cs(1, 1);
}

uint16_t __not_in_flash_func(tft_spi_565_888)(uint32_t r, uint32_t g, uint32_t b) {
    return rgb ? (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3) : (uint16_t)((b >> 3) << 11 | (g >> 2) << 5 | r >> 3);
}

uint16_t __not_in_flash_func(tft_spi_565_444)(uint32_t c) {
    const uint32_t r = c >> 8 & 15, g = c >> 4 & 15, b = c & 15;
    const uint32_t r5 = r << 1 | r >> 3, g6 = g << 2 | g >> 2, b5 = b << 1 | b >> 3;
    return rgb ? (uint16_t)(r5 << 11 | g6 << 5 | b5) : (uint16_t)(b5 << 11 | g6 << 5 | r5);
}

void tft_spi_brightness(int lvl) {
    if (lvl < 0) lvl = 0;
    if (lvl > 10) lvl = 10;
    pwm_set_gpio_level(pin.led, (uint16_t)(16 + lvl * 24));   /* 0..10 -> 16..256: never dark, on at the top */
}

static void backlight_init(void) {
    gpio_set_function(pin.led, GPIO_FUNC_PWM);
    pwm_config c = pwm_get_default_config();
    float div = (float)clock_get_hz(clk_sys) / (256.0f * 20000.0f);   /* ~20 kHz: out of the audible band */
    if (div < 1.0f) div = 1.0f;
    if (div > 255.0f) div = 255.0f;
    pwm_config_set_clkdiv(&c, div);
    pwm_config_set_wrap(&c, 255);
    pwm_init(pwm_gpio_to_slice_num(pin.led), &c, true);
    tft_spi_brightness(10);
}

bool tft_spi_init(PIO p, const tft_pins_t *pins, bool ili9341, uint8_t madctl, bool invert) {
    pio = p;
    pin = *pins;
    rgb = ili9341;
#if PICO_RP2350
    if (pin.data >= 32 || pin.clk >= 32) pio_set_gpio_base(pio, 16);
#endif
    const uint offset = pio_add_program(pio, &tft_spi_program);
    sm = (uint)pio_claim_unused_sm(pio, true);
    float div = (float)clock_get_hz(clk_sys) / (FRANK_TFT_SPI_MHZ * 1e6f);
    if (div < 1.0f) div = 1.0f;
    tft_spi_program_init(pio, sm, offset, pin.data, pin.clk, div);

    gpio_init(pin.cs);
    gpio_init(pin.dc);
    gpio_init(pin.rst);
    gpio_set_dir(pin.cs, GPIO_OUT);
    gpio_set_dir(pin.dc, GPIO_OUT);
    gpio_set_dir(pin.rst, GPIO_OUT);
    gpio_put(pin.cs, 1);
    gpio_put(pin.rst, 1);

    const uint8_t md = (uint8_t)(ili9341 ? madctl : (madctl | MADCTL_MX));
    /* length (with the command), delay in 5 ms, the command and its data */
    const uint8_t seq[] = {
        1, 20, 0x01,                                    /* software reset */
        1, 10, 0x11,                                    /* sleep out */
        2, 2, 0x3A, 0x55,                               /* 16-bit colour */
        1, 2, (uint8_t)(0x20 | (invert ? 1 : 0)),       /* inversion off / on */
        2, 0, 0x36, md,                                 /* MADCTL */
        5, 0, 0x2a, 0x00, 0x00, TFT_W >> 8, TFT_W & 0xff,   /* CASET */
        5, 0, 0x2b, 0x00, 0x00, TFT_H >> 8, TFT_H & 0xff,   /* RASET */
        1, 2, 0x13,                                     /* normal display */
        1, 2, 0x29,                                     /* display on */
        0,
    };
    for (const uint8_t *c = seq; *c; c += *c + 2) {
        write_cmd(c + 2, *c);
        sleep_ms((uint32_t)c[1] * 5);
    }
    backlight_init();

    ch = dma_claim_unused_channel(true);
    dma_channel_config d = dma_channel_get_default_config((uint)ch);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_16);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm, true));
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    dma_channel_configure((uint)ch, &d, &pio->txf[sm], NULL, 0, false);

    /* black: one frame of a single pixel */
    static const uint16_t black = 0;
    tft_spi_frame_begin();
    for (uint32_t i = 0; i < TFT_W * TFT_H; i++) tft_spi_put_pixel(pio, sm, black);
    tft_spi_frame_end();
    return true;
}

void tft_spi_frame_begin(void) {
    static const uint8_t caset[] = {0x2a, 0x00, 0x00, (TFT_W - 1) >> 8, (TFT_W - 1) & 0xff};
    static const uint8_t raset[] = {0x2b, 0x00, 0x00, (TFT_H - 1) >> 8, (TFT_H - 1) & 0xff};
    static const uint8_t ramwr = 0x2c;
    write_cmd(caset, 5);
    write_cmd(raset, 5);
    tft_spi_wait_idle(pio, sm);
    tft_spi_set_pixel_mode(pio, sm, false);
    write_cmd(&ramwr, 1);
    tft_spi_set_pixel_mode(pio, sm, true);
    dc_cs(1, 0);
}

void __not_in_flash_func(tft_spi_row)(const uint16_t *px, uint32_t n) {
    dma_hw->ch[ch].read_addr = (uintptr_t)px;
    dma_hw->ch[ch].al1_transfer_count_trig = n;
}

bool __not_in_flash_func(tft_spi_busy)(void) { return dma_channel_is_busy((uint)ch); }

void tft_spi_frame_end(void) {
    while (dma_channel_is_busy((uint)ch)) tight_loop_contents();
    tft_spi_wait_idle(pio, sm);
    dc_cs(1, 1);
    tft_spi_set_pixel_mode(pio, sm, false);
}
