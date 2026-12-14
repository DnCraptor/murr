/*
 * MURR — TV: 15 kHz RGB with composite sync on the VGA ladder (tv_rgb.h).
 * From pico-speccy's drivers/tv/tv.c (the PIO programs, the DMA chain, the
 * line templates, the timing) with its line loop rewritten around one
 * pulse-shape table, the rows from a callback, a vsync per field and the
 * timer's IRQ taken directly (composite/tv-software.c's reason: the SDK's
 * alarm-pool dispatcher is in flash, and at 50 kHz it thrashes the XIP
 * cache the other core runs from).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "tv_rgb.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/timer.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"

/* ---- the PIO programs ---- */
/* the address converter: index -> conv_color's base | index << 1 */
static const uint16_t conv_instr[] = {
    0x80a0,   /* pull  block */
    0x40e8,   /* in    osr, 8 */
    0x4037,   /* in    x, 23 */
    0x8020,   /* push  block */
};
static const struct pio_program conv_prog = {.instructions = conv_instr, .length = 4, .origin = -1};
/* the output: a byte a sample */
static const uint16_t out_instr[] = {0x6008};   /* out pins, 8 */
static const struct pio_program out_prog = {.instructions = out_instr, .length = 1, .origin = -1};

/* ---- the timing (pico-speccy's tv_init) ---- */
#define SYNC_TMPL    241u   /* the conversion table's sync entry */
#define NOSYNC_TMPL  240u   /* and its blank */
#define LINE_MAX     512u
#define N_BUF_LOG2   2
#define N_BUF        (1u << N_BUF_LOG2)

static bool pal;
static uint32_t h_len, sync_sz, img_at, n_lines;
static double clk_spd;

/* the conversion table: 240 colours and the two templates, two pin bytes each */
static __aligned(512) __scratch_x("tv_rgb_conv") uint32_t conv_color[128];

static uint32_t rd_addr[N_BUF * 2] __attribute__((aligned(4 * N_BUF)));
static uint32_t lines_buf[N_BUF][LINE_MAX / 4];

static PIO pio;
static unsigned base;
static int sm_out = -1, sm_conv = -1;
static int ch_ctrl = -1, ch_data = -1, ch_pal_ctrl = -1, ch_pal = -1;
static bool claimed;

static const uint8_t *(*row_fn)(uint32_t y);
static void (*vsync_fn)(void);
volatile uint32_t tv_rgb_fields, tv_rgb_irq_max_us;

/* ---- the palette: 7 levels a gun from two 2-bit samples ---- */
void tv_rgb_set_palette(uint8_t i, uint8_t r8, uint8_t g8, uint8_t b8) {
    if (i >= 240) return;
    static const uint8_t conv0[] = {0, 0, 1, 2, 2, 2, 3, 3};
    static const uint8_t conv1[] = {0, 1, 1, 1, 2, 3, 3, 3};
    const uint8_t b = b8 / 42, g = g8 / 42, r = r8 / 42;   /* 0..6 */
    const uint8_t hi = (uint8_t)(conv0[r] << 4 | conv0[g] << 2 | conv0[b]);
    const uint8_t lo = (uint8_t)(conv1[r] << 4 | conv1[g] << 2 | conv1[b]);
    ((uint16_t *)conv_color)[i] = (uint16_t)(((hi << 8 | lo) & 0x3f3f) | 0xc0c0);
}

/* ---- the lines ---- */
/* the vertical-blanking shapes, by half line: E an equalising pulse (sync / 2),
 * B a broad pulse (half a line less a sync), S a line sync, N nothing */
enum { SH_E, SH_B, SH_S, SH_N };
/* memset's SRAM twin (newlib's is in flash) */
static inline void __not_in_flash_func(set8)(uint8_t *d, uint8_t v, uint32_t n) {
    while (n--) *d++ = v;
}
static inline void __not_in_flash_func(half)(uint8_t *d, int shape, uint32_t hl) {
    uint32_t s = shape == SH_E ? sync_sz / 2 : shape == SH_B ? hl - sync_sz : shape == SH_S ? sync_sz : 0;
    set8(d, SYNC_TMPL, s);
    set8(d + s, NOSYNC_TMPL, hl - s);
}
static void __not_in_flash_func(vline)(uint8_t *d, int a, int b) {
    const uint32_t hl = h_len / 2;
    half(d, a, hl);
    half(d + hl, b, h_len - hl);
}

/* the line's shape (-1: a picture line), pico-speccy's tables */
static int __not_in_flash_func(shape)(uint32_t l, int *b) {
    if (pal) {
        switch (l) {
        case 0: case 1: case 313: case 314: *b = SH_B; return SH_B;
        case 2: *b = SH_E; return SH_B;
        case 3: case 4: case 310: case 311: case 315: case 316: *b = SH_E; return SH_E;
        case 312: *b = SH_B; return SH_E;
        case 317: *b = SH_N; return SH_E;
        case 622: *b = SH_E; return SH_S;
        default: return -1;
        }
    }
    switch (l) {
    case 0: case 1: case 2: case 6: case 7: case 8: case 263: case 264: case 269: case 270: *b = SH_E; return SH_E;
    case 3: case 4: case 5: case 266: case 267: *b = SH_B; return SH_B;
    case 262: *b = SH_E; return SH_S;
    case 265: *b = SH_B; return SH_E;
    case 268: *b = SH_E; return SH_B;
    case 271: *b = SH_N; return SH_E;
    default: return -1;
    }
}

/* the picture row of line l, -1 none; the fields' last rows end at 'vs' */
static inline int __not_in_flash_func(row_of)(uint32_t l) {
    if (pal) {
        if (l > 4 && l < 310) return (int)l - 47;
        if (l > 317 && l < 622) return (int)l - 359;
        return -1;
    }
    if (l > 8 && l < 262) return (int)l - 20;
    if (l > 271) return (int)l - 282;
    return -1;
}

static void __not_in_flash_func(fill)(uint8_t *d, uint32_t l) {
    int b, a = shape(l, &b);
    if (a >= 0) {
        vline(d, a, b);
        return;
    }
    set8(d, SYNC_TMPL, sync_sz);
    set8(d + sync_sz, NOSYNC_TMPL, h_len - sync_sz);
    const int y = row_of(l);
    const uint8_t *src = y >= 0 && y < 240 && row_fn ? row_fn((uint32_t)y) : NULL;
    if (!src) return;
    uint8_t *o = d + img_at;
    uint32_t n = 320;
    if (img_at + n > h_len - 8) n = h_len - 8 - img_at;
    for (uint32_t x = 0; x < n; x++) {
        const uint8_t c = src[x];
        o[x] = c < 240 ? c : 0;   /* 240..255 are the sync templates */
    }
}

static void __not_in_flash_func(lines_ahead)(void) {
    static uint32_t out_i, buf_i, line;
    const uint32_t mask = N_BUF - 1;
    uint32_t inx = (N_BUF - 2 + (dma_hw->ch[ch_ctrl].read_addr - (uint32_t)rd_addr) / 4) & mask;
    while (out_i != inx) {
        if (++line == n_lines) line = 0;
        const int y = row_of(line);
        if (y == 240) {   /* a field's picture done */
            tv_rgb_fields++;
            if (vsync_fn) vsync_fn();
        }
        buf_i = (buf_i + 1) & mask;
        fill((uint8_t *)lines_buf[buf_i], line);
        rd_addr[out_i] = (uint32_t)lines_buf[buf_i];
        out_i = (out_i + 1) & mask;
        inx = (N_BUF - 2 + (dma_hw->ch[ch_ctrl].read_addr - (uint32_t)rd_addr) / 4) & mask;
    }
}

/* ---- the timer: its alarm's IRQ directly (all in SRAM) ---- */
#ifndef TV_RGB_HW_ALARM
#define TV_RGB_HW_ALARM 2   /* alarm 0 is the SDK's default pool's */
#endif
#define INTERVAL_US 20u      /* pico-speccy's 50 kHz */

static void __not_in_flash_func(alarm_irq)(void) {
    const uint32_t t0 = timer_hw->timerawl;
    timer_hw->intr = 1u << TV_RGB_HW_ALARM;
    timer_hw->alarm[TV_RGB_HW_ALARM] = t0 + INTERVAL_US;
    lines_ahead();
    const uint32_t dt = timer_hw->timerawl - t0;
    if (dt > tv_rgb_irq_max_us) tv_rgb_irq_max_us = dt;
}

/* ---- setup ---- */
static void pio_set_x(int sm, uint32_t v) {
    const uint instr_shift = pio_encode_in(pio_x, 4);
    const uint instr_mov = pio_encode_mov(pio_x, pio_isr);
    for (int i = 0; i < 8; i++) {
        pio_sm_exec(pio, (uint)sm, pio_encode_set(pio_x, v >> i * 4 & 0xf));
        pio_sm_exec(pio, (uint)sm, instr_shift);
    }
    pio_sm_exec(pio, (uint)sm, instr_mov);
}

void tv_rgb_set_row_source(const uint8_t *(*fn)(uint32_t y)) { row_fn = fn; }
void tv_rgb_set_vsync(void (*fn)(void)) { vsync_fn = fn; }

bool tv_rgb_init(PIO p, unsigned base_pin, bool is_pal) {
    if (claimed) return true;
    pio = p;
    base = base_pin;
    pal = is_pal;
    clk_spd = pal ? 2 * 3.733333333e6 : 2 * 3.1e6;
    n_lines = pal ? 625 : 525;
    h_len = (uint32_t)(clk_spd / 1e6 * 63.9) & ~3u;
    sync_sz = (uint32_t)(4.7 * h_len / 64);
    img_at = (uint32_t)(10.5 * h_len / 64) + (pal ? 33u : 0u);

    ((uint16_t *)conv_color)[NOSYNC_TMPL] = 0xc0c0;
    ((uint16_t *)conv_color)[SYNC_TMPL] = 0x8080;
    for (uint32_t i = 0; i < N_BUF; i++) {
        vline((uint8_t *)lines_buf[i], SH_N, SH_N);
        rd_addr[i] = (uint32_t)lines_buf[i];
    }

#if PICO_RP2350
    if (base + 7 >= 32) pio_set_gpio_base(pio, 16);   /* 0 or 16 only: GPIO 16..47 */
#endif
    sm_out = pio_claim_unused_sm(pio, true);
    sm_conv = pio_claim_unused_sm(pio, true);
    ch_ctrl = dma_claim_unused_channel(true);
    ch_data = dma_claim_unused_channel(true);
    ch_pal_ctrl = dma_claim_unused_channel(true);
    ch_pal = dma_claim_unused_channel(true);

    const uint off_conv = pio_add_program(pio, &conv_prog);
    const uint off_out = pio_add_program(pio, &out_prog);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, off_conv, off_conv + conv_prog.length - 1);
    sm_config_set_in_shift(&c, true, false, 32);
    pio_sm_init(pio, (uint)sm_conv, off_conv, &c);
    pio_set_x(sm_conv, (uint32_t)conv_color >> 9);

    c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, off_out, off_out);
    for (unsigned i = 0; i < 8; i++) {
        pio_gpio_init(pio, base + i);
        gpio_set_drive_strength(base + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(base + i, GPIO_SLEW_RATE_FAST);
    }
    pio_sm_set_consecutive_pindirs(pio, (uint)sm_out, base, 8, true);
    sm_config_set_out_pins(&c, base, 8);
    sm_config_set_out_shift(&c, true, true, 16);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&c, (float)(clock_get_hz(clk_sys) / (2 * clk_spd)));
    pio_sm_init(pio, (uint)sm_out, off_out, &c);

    /* the line: bytes into the converter */
    dma_channel_config d = dma_channel_get_default_config((uint)ch_data);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_8);
    channel_config_set_chain_to(&d, (uint)ch_ctrl);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, (uint)sm_conv, true));
    dma_channel_configure((uint)ch_data, &d, &pio->txf[sm_conv], lines_buf[0], h_len, false);
    /* the next line's address, round the ring */
    d = dma_channel_get_default_config((uint)ch_ctrl);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_chain_to(&d, (uint)ch_data);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_ring(&d, false, 2 + N_BUF_LOG2);
    dma_channel_configure((uint)ch_ctrl, &d, &dma_hw->ch[ch_data].read_addr, rd_addr, 1, false);
    /* the entry: 16 bits into the output */
    d = dma_channel_get_default_config((uint)ch_pal);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_16);
    channel_config_set_chain_to(&d, (uint)ch_pal_ctrl);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, (uint)sm_out, true));
    dma_channel_configure((uint)ch_pal, &d, &pio->txf[sm_out], &conv_color[0], 1, false);
    /* the converter's address into the entry's read address */
    d = dma_channel_get_default_config((uint)ch_pal_ctrl);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_chain_to(&d, (uint)ch_pal);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, (uint)sm_conv, false));
    dma_channel_configure((uint)ch_pal_ctrl, &d, &dma_hw->ch[ch_pal].read_addr, &pio->rxf[sm_conv], 1, false);
    claimed = true;
    return true;
}

void tv_rgb_start(void) {
    if (!claimed) return;
    pio_sm_set_enabled(pio, (uint)sm_conv, true);
    pio_sm_set_enabled(pio, (uint)sm_out, true);
    dma_channel_start((uint)ch_pal_ctrl);
    dma_start_channel_mask(1u << ch_ctrl);
#if PICO_RP2040
    const uint irq = TIMER_IRQ_0 + TV_RGB_HW_ALARM;
#else
    const uint irq = TIMER0_IRQ_0 + TV_RGB_HW_ALARM;   /* timer_hw is timer 0 */
#endif
    hw_set_bits(&timer_hw->inte, 1u << TV_RGB_HW_ALARM);
    irq_set_exclusive_handler(irq, alarm_irq);
    irq_set_enabled(irq, true);
    timer_hw->alarm[TV_RGB_HW_ALARM] = timer_hw->timerawl + INTERVAL_US;
}
