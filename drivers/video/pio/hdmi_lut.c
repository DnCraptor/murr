/*
 * frank-sdk — the LUT HDMI back-end's hardware (hdmi_lut.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * pico-amiga's src/pico/video_pio.c with the pins, lane order and PIO
 * instance from the board (boards/<id>.yaml video.hdmi, pio.video), the
 * row from the catalogue, the channels claimed free, and the lines asked of
 * frank_video.c instead of composed here.
 */
#include "hdmi_lut.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/timer.h"
#include "pico.h"

#define PIO_VIDEO PIO_INSTANCE(FRANK_PIO_VIDEO)
#define PIN_CLK FRANK_VIDEO_HDMI_CLK
#define PIN_DATA FRANK_VIDEO_HDMI_DATA

/* the entry window: first in RAM, 64 KB-aligned (ld/frank_ram_first.ld), not
 * zeroed by crt0 */
tl_entry_t hdmi_lut_window[TL_ENTRIES] __attribute__((section(".bss.frank_video_lut"), aligned(16)));

static uint16_t items[4][TL_LINE_MAX] __attribute__((aligned(4)));
static const uint16_t *line_ring[4] __attribute__((aligned(16)));   /* line_ctrl reads it round */
static volatile uint32_t built[4];                                   /* the line in items[i] */

static hdmi_lut_build_fn build_fn;
static void (*vsync_fn)(void);
static PIO pio;
static uint sm_video, sm_conv;
static int ch_line_ctrl, ch_line, ch_lut_ctrl, ch_lut;
static uint off_video, off_conv;
static uint32_t line_slots, v_total, v_fp;
static bool running, irq_added;

static volatile uint32_t started;    /* lines the DMA has begun */
static uint32_t v_isr;               /* vertical position of the line begun */
static uint32_t next_build;          /* the line to build next */
static uint32_t v_build;             /* ...and its vertical position */
volatile uint32_t hdmi_lut_frames, hdmi_lut_late, hdmi_lut_stalls;
volatile uint32_t hdmi_lut_irq_max_us, hdmi_lut_build_max_us;
volatile uint32_t hdmi_lut_build_us, hdmi_lut_builds;   /* the builds' time in all, and their count */

static void __not_in_flash_func(line_irq)(void) {
    const uint32_t t0 = timer_hw->timerawl;
    if (!(dma_hw->ints0 & (1u << ch_line_ctrl))) return;   /* another channel's, on the shared IRQ */
    dma_hw->ints0 = 1u << ch_line_ctrl;
    const uint32_t l = started;
    if (built[l & 3] != l) hdmi_lut_late++;
    /* The serializer waited on an empty FIFO since the last line: the picture
     * tore, and so did the island if it was in it (the sink mutes on a torn
     * packet). The flag is sticky, write 1 clears it. */
    const uint32_t txstall = 1u << (PIO_FDEBUG_TXSTALL_LSB + sm_video);
    if (pio->fdebug & txstall) {
        pio->fdebug = txstall;
        hdmi_lut_stalls++;
    }
    started = l + 1;
    if (v_isr == v_fp && vsync_fn) vsync_fn();
    if (++v_isr == v_total) {
        v_isr = 0;
        hdmi_lut_frames++;
    }
    const uint32_t dt = timer_hw->timerawl - t0;
    if (dt > hdmi_lut_irq_max_us) hdmi_lut_irq_max_us = dt;
}

static void __not_in_flash_func(build_one)(void) {
    const uint32_t t0 = timer_hw->timerawl;
    const uint32_t l = next_build, slot = l & 3;
    build_fn(l, v_build, items[slot], slot);
    built[slot] = l;
    next_build = l + 1;
    if (++v_build == v_total) v_build = 0;
    const uint32_t dt = timer_hw->timerawl - t0;
    if (dt > hdmi_lut_build_max_us) hdmi_lut_build_max_us = dt;
    hdmi_lut_build_us += dt;
    hdmi_lut_builds++;
}

bool __not_in_flash_func(hdmi_lut_pump)(void) {
    if (!running || (int32_t)(next_build - started) >= HDMI_LUT_LEAD) return false;
    build_one();
    return true;
}

static void set_x(uint sm, uint32_t v) {
    pio_sm_put_blocking(pio, sm, v);
    pio_sm_exec(pio, sm, pio_encode_pull(false, true));
    pio_sm_exec(pio, sm, pio_encode_mov(pio_x, pio_osr));
}

void hdmi_lut_init(hdmi_lut_build_fn build) {
    build_fn = build;
    pio = PIO_VIDEO;
    /* the converter adds number << 4 to the window's top 16 bits: one 64 KB block */
    const uintptr_t w = (uintptr_t)hdmi_lut_window;
    if ((w & 0xffffu) + sizeof hdmi_lut_window > 0x10000u)
        panic("frank-sdk hdmi_lut: the entry window is not inside one 64 KB block (ld/frank_ram_first.ld)");

#if FRANK_PIO_VIDEO == 0 && FRANK_PIO0_GPIO_BASE || FRANK_PIO_VIDEO == 1 && FRANK_PIO1_GPIO_BASE || \
    FRANK_PIO_VIDEO == 2 && FRANK_PIO2_GPIO_BASE
    pio_set_gpio_base(pio, 16); /* 0 or 16 only: GPIO 16..47 */
#endif
    sm_video = pio_claim_unused_sm(pio, true);
    sm_conv = pio_claim_unused_sm(pio, true);
    /* the serializer: a pixel in 10 steps on the 3 data pairs, the clock by
     * side-set (hdmi_pio's words, on Z0 and DV alike) */
    static const uint16_t video_instr[] = {
        0x7006, 0x7006, 0x7006, 0x7006, 0x7006, /* out pins, 6  side 2 */
        0x6806, 0x6806, 0x6806, 0x6806, 0x6806, /* out pins, 6  side 1 */
    };
    static const struct pio_program video_program = {.instructions = video_instr, .length = 10, .origin = -1};
    /* the converter: an entry number in (a 16-bit DMA write: both halves), the
     * entry's address out, X << 16 | number << 4 (the ISR shifts right) */
    static uint16_t conv_instr[5];
    conv_instr[0] = (uint16_t)pio_encode_pull(false, true);
    conv_instr[1] = (uint16_t)pio_encode_in(pio_null, 4);
    conv_instr[2] = (uint16_t)pio_encode_in(pio_osr, 12);
    conv_instr[3] = (uint16_t)pio_encode_in(pio_x, 16);
    conv_instr[4] = (uint16_t)pio_encode_push(false, true);
    static const struct pio_program conv_program = {.instructions = conv_instr, .length = 5, .origin = -1};
    off_video = pio_add_program(pio, &video_program);
    off_conv = pio_add_program(pio, &conv_program);

    for (int i = 0; i < 2; i++) {
        pio_gpio_init(pio, PIN_CLK + i);
        gpio_set_drive_strength(PIN_CLK + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(PIN_CLK + i, GPIO_SLEW_RATE_FAST);
    }
    for (int i = 0; i < 6; i++) {
        pio_gpio_init(pio, PIN_DATA + i);
        gpio_set_drive_strength(PIN_DATA + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(PIN_DATA + i, GPIO_SLEW_RATE_FAST);
    }
    const uint64_t clk_mask = (uint64_t)3u << PIN_CLK;
    pio_sm_set_pins_with_mask64(pio, sm_video, clk_mask, clk_mask);
    pio_sm_set_pindirs_with_mask64(pio, sm_video, clk_mask, clk_mask);
    pio_sm_set_consecutive_pindirs(pio, sm_video, PIN_DATA, 6, true);

    ch_line_ctrl = dma_claim_unused_channel(true);
    ch_line = dma_claim_unused_channel(true);
    ch_lut_ctrl = dma_claim_unused_channel(true);
    ch_lut = dma_claim_unused_channel(true);
    for (int i = 0; i < 4; i++) line_ring[i] = items[i];
}

/* 10 PIO cycles a pixel at a divider of a whole or half number: that
 * divider in halves, 0 where the clock cannot be made */
static uint32_t half_divider(const frank_timing_t *t) {
    if (!t->pixel_hz) return 0;
    const uint64_t sys = clock_get_hz(clk_sys), per = 10u * (uint64_t)t->pixel_hz;
    const uint64_t half = sys * 2u / per;
    return half < 2 || half > 0xFFFFu * 2u || (sys * 2u) % per ? 0 : (uint32_t)half;
}

bool hdmi_lut_can(const frank_timing_t *t) { return t && tl_timing_ok(t) && half_divider(t) != 0; }

bool hdmi_lut_configure(const frank_timing_t *t) {
    if (!hdmi_lut_can(t)) return false;
    const uint32_t half = half_divider(t);
    if (running) hdmi_lut_stop();
    line_slots = (uint32_t)(t->h_active + t->h_fp + t->h_sync + t->h_bp) / 2;
    v_total = (uint32_t)t->v_active + t->v_fp + t->v_sync + t->v_bp;
    v_fp = t->v_fp;

    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, off_video, off_video + 9);
    sm_config_set_sideset_pins(&c, PIN_CLK);
    sm_config_set_sideset(&c, 2, false, false);
    sm_config_set_out_pins(&c, PIN_DATA, 6);
    sm_config_set_out_shift(&c, true, true, 30);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv_int_frac(&c, (uint16_t)(half / 2), (uint8_t)((half & 1) ? 128 : 0));
    pio_sm_init(pio, sm_video, off_video, &c);

    pio_sm_config k = pio_get_default_sm_config();
    sm_config_set_wrap(&k, off_conv, off_conv + 4);
    sm_config_set_in_shift(&k, true, false, 32);
    sm_config_set_out_shift(&k, true, false, 32);
    pio_sm_init(pio, sm_conv, off_conv, &k);
    set_x(sm_conv, (uint32_t)(uintptr_t)hdmi_lut_window >> 16);

    dma_channel_config d = dma_channel_get_default_config((uint)ch_line_ctrl);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_ring(&d, false, 4);   /* the four ring pointers */
    channel_config_set_high_priority(&d, true);
    dma_channel_configure((uint)ch_line_ctrl, &d, &dma_hw->ch[ch_line].al3_read_addr_trig, line_ring, 1, false);

    d = dma_channel_get_default_config((uint)ch_line);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_16);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm_conv, true));
    channel_config_set_chain_to(&d, (uint)ch_line_ctrl);
    channel_config_set_high_priority(&d, true);
    dma_channel_configure((uint)ch_line, &d, &pio->txf[sm_conv], items[0], line_slots, false);

    d = dma_channel_get_default_config((uint)ch_lut_ctrl);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm_conv, false));
    channel_config_set_high_priority(&d, true);
    dma_channel_configure((uint)ch_lut_ctrl, &d, &dma_hw->ch[ch_lut].al3_read_addr_trig, &pio->rxf[sm_conv], 1, false);

    d = dma_channel_get_default_config((uint)ch_lut);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm_video, true));
    channel_config_set_chain_to(&d, (uint)ch_lut_ctrl);
    channel_config_set_high_priority(&d, true);
    dma_channel_configure((uint)ch_lut, &d, &pio->txf[sm_video], hdmi_lut_window, 4, false);
    return true;
}

void hdmi_lut_start(void) {
    if (running || !line_slots) return;
    for (int i = 0; i < 4; i++) built[i] = 0xFFFFFFFFu;
    next_build = 0;
    v_build = 0;
    started = 0;
    v_isr = 0;
    running = true;
    while (next_build < HDMI_LUT_LEAD) build_one();
    /* the line channel's ring pointer: line 0 first */
    dma_channel_set_read_addr((uint)ch_line_ctrl, line_ring, false);

    dma_hw->ints0 = 1u << ch_line_ctrl;
    hw_set_bits(&dma_hw->inte0, 1u << ch_line_ctrl);
    if (!irq_added) {   /* shared: a firmware's other DMA may sit on DMA_IRQ_0 too */
        irq_add_shared_handler(DMA_IRQ_0, line_irq, PICO_SHARED_IRQ_HANDLER_HIGHEST_ORDER_PRIORITY);
        irq_added = true;
    }
    irq_set_priority(DMA_IRQ_0, 0);
    irq_set_enabled(DMA_IRQ_0, true);
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    /* the chain fills the serializer's FIFO before the serializer runs: no
     * stall at the start */
    pio_sm_set_enabled(pio, sm_conv, true);
    dma_channel_start((uint)ch_lut_ctrl);   /* waits for the converter */
    dma_channel_start((uint)ch_line_ctrl);
    while (!pio_sm_is_tx_fifo_full(pio, sm_video)) tight_loop_contents();
    pio_sm_set_enabled(pio, sm_video, true);
    pio->fdebug = 1u << (PIO_FDEBUG_TXSTALL_LSB + sm_video);
}

void hdmi_lut_stop(void) {
    if (!running) return;
    hw_clear_bits(&dma_hw->inte0, 1u << ch_line_ctrl);
    dma_channel_abort((uint)ch_line_ctrl);
    dma_channel_abort((uint)ch_line);
    dma_channel_abort((uint)ch_lut_ctrl);
    dma_channel_abort((uint)ch_lut);
    pio_set_sm_mask_enabled(pio, (1u << sm_video) | (1u << sm_conv), false);
    pio_sm_clear_fifos(pio, sm_video);
    pio_sm_clear_fifos(pio, sm_conv);
    dma_hw->ints0 = 1u << ch_line_ctrl;
    running = false;
}

bool hdmi_lut_running(void) { return running; }
uint32_t __not_in_flash_func(hdmi_lut_lines)(void) { return started; }
const uint16_t *__not_in_flash_func(hdmi_lut_items)(uint32_t slot) { return items[slot & 3]; }
void hdmi_lut_set_vsync_callback(void (*fn)(void)) { vsync_fn = fn; }
void *hdmi_lut_spare(uint32_t size) { return !running && size <= sizeof hdmi_lut_window ? (void *)hdmi_lut_window : NULL; }
