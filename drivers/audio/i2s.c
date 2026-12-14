/*
 * I2S Audio Driver (PIO1 + DMA ping-pong)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * https://github.com/rh1tech/frank-fodder
 *
 * Licensed under the GNU General Public License v3.0 or later.
 * See LICENSE for the full license text.
 *
 * Uses two DMA channels in ping-pong configuration:
 * - Channel A plays buffer 0, then triggers channel B
 * - Channel B plays buffer 1, then triggers channel A
 *
 * Each channel completion raises DMA_IRQ_0; the IRQ handler re-arms the
 * completed channel (reset read addr + transfer count) and marks its buffer
 * free for the CPU to refill.
 *
 * SPDX-License-Identifier: MIT
 */

#include "i2s.h"
#include "audio_i2s.pio.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "hardware/irq.h"

/*==========================================================================
 * Constants -- the audio IRQ is DMA_IRQ_1 (the video's is DMA_IRQ_0, and
 * DispHSTX's DMA_IRQ_2); the two channels are whichever are free
 * (dma_claim_unused_channel: they were 10 and 11 by number, which a firmware
 * with channels of its own had to know to keep clear of)
 *==========================================================================*/

#define AUDIO_DMA_IRQ     DMA_IRQ_1

#define DMA_BUFFER_COUNT  2

/* Maximum DMA transfer size in 32-bit words (stereo frames). frank-castle
 * transfers 441 (10 ms at 44.1 kHz, src/psyz_rp2350/audio.c); was 1536 for
 * Heretic's OPL rate, 8 KB of SRAM this port needs elsewhere. */
/* frank-quake2: 256-frame transfers. FRANK_AUDIO_DMA_FRAMES (64..512, a power
 * of two) sets it: half the SRAM and the latency at 128 (pico-amiga) */
#ifndef FRANK_AUDIO_DMA_FRAMES
#define FRANK_AUDIO_DMA_FRAMES 256
#endif
#define DMA_BUFFER_MAX_SAMPLES FRANK_AUDIO_DMA_FRAMES

/* Each buffer aligned to its size, and each channel's reads wrapped at it
 * (channel_config_set_ring below): the IRQ puts a channel back at its
 * buffer's start, and when the IRQ is late (a firmware writing its flash
 * with interrupts off: frank-diablo's asset cache, 45 ms an erase) the chain
 * restarted the channel where it ended, and it played on past its buffer into
 * whatever followed it: crackles. Wrapped, it plays its own buffer again.
 * FRANK_I2S_BUFFER_SECTION puts them in a section of the firmware's (the
 * alignment's padding is SRAM it may not have). */
#define DMA_BUFFER_BYTES (DMA_BUFFER_MAX_SAMPLES * 4)
#if FRANK_AUDIO_DMA_FRAMES == 64
#define DMA_BUFFER_RING_BITS 8
#elif FRANK_AUDIO_DMA_FRAMES == 128
#define DMA_BUFFER_RING_BITS 9
#elif FRANK_AUDIO_DMA_FRAMES == 256
#define DMA_BUFFER_RING_BITS 10
#elif FRANK_AUDIO_DMA_FRAMES == 512
#define DMA_BUFFER_RING_BITS 11
#else
#error "frank-sdk: FRANK_AUDIO_DMA_FRAMES is 64, 128, 256 or 512"
#endif
_Static_assert((1u << DMA_BUFFER_RING_BITS) == DMA_BUFFER_BYTES, "frank-sdk: the DMA ring is one buffer");
#ifdef FRANK_I2S_BUFFER_SECTION
#define DMA_BUFFER_PLACE __attribute__((section(FRANK_I2S_BUFFER_SECTION)))
#else
#define DMA_BUFFER_PLACE
#endif
static uint32_t __attribute__((aligned(DMA_BUFFER_BYTES))) DMA_BUFFER_PLACE
    dma_buffers[DMA_BUFFER_COUNT][DMA_BUFFER_MAX_SAMPLES];

/* Bitmask of buffers the CPU is allowed to write (1 = free) */
static volatile uint32_t dma_buffers_free_mask = 0;

/* Pre-roll: fill both buffers before starting playback */
#define PREROLL_BUFFERS 2
static volatile int preroll_count = 0;

static int  dma_channel_a = -1;
static int  dma_channel_b = -1;
static PIO  audio_pio;
static uint audio_sm;
static uint pio_program_offset;
static uint32_t dma_transfer_count;

static volatile bool audio_running = false;

static i2s_fill_cb_t fill_callback = NULL;

static void audio_dma_irq_handler(void);

/*==========================================================================
 * i2s_init -- PIO1 + DMA ping-pong setup
 *==========================================================================*/
void i2s_init(i2s_config_t *config) {
    audio_pio = config->pio;
    dma_transfer_count = config->dma_trans_count;

    /* Configure GPIO pins for the selected PIO */
#if PICO_RP2040
    uint pio_func = (audio_pio == pio0) ? GPIO_FUNC_PIO0 : GPIO_FUNC_PIO1;
#else
    uint pio_func = (audio_pio == pio0) ? GPIO_FUNC_PIO0 : (audio_pio == pio1) ? GPIO_FUNC_PIO1 : GPIO_FUNC_PIO2;   /* frank-sdk: PIO2 too */
#endif
    gpio_set_function(config->data_pin, pio_func);
    gpio_set_function(config->clock_pin_base, pio_func);
    gpio_set_function(config->clock_pin_base + 1, pio_func);

    gpio_set_drive_strength(config->data_pin, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_drive_strength(config->clock_pin_base, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_drive_strength(config->clock_pin_base + 1, GPIO_DRIVE_STRENGTH_12MA);

#if !PICO_RP2040
    /* pins above GPIO 31 (the RP2350B's 40-42 on a WS module): the PIO's
     * window moves to 16, which its other programs must share */
    if ((config->data_pin >= 32 || config->clock_pin_base + 1 >= 32) && pio_get_gpio_base(audio_pio) != 16 &&
        pio_set_gpio_base(audio_pio, 16) != PICO_OK)
        printf("I2S: pins above 31, and the PIO's window cannot move to 16\n");
#endif

    /* Claim a state machine on PIO1 */
    audio_sm = pio_claim_unused_sm(audio_pio, true);
    config->sm = audio_sm;

    /* Load PIO program */
    if (config->clk_swapped) {
        pio_program_offset = pio_add_program(audio_pio, &audio_i2s_clk_swapped_program);
        audio_i2s_clk_swapped_program_init(audio_pio, audio_sm, pio_program_offset,
                                           config->data_pin, config->clock_pin_base);
    } else {
        pio_program_offset = pio_add_program(audio_pio, &audio_i2s_program);
        audio_i2s_program_init(audio_pio, audio_sm, pio_program_offset,
                               config->data_pin, config->clock_pin_base);
    }

    /* Drain the TX FIFO */
    pio_sm_clear_fifos(audio_pio, audio_sm);

    /* Set clock divider for the requested sample rate.
     * PIO I2S outputs 1 bit per 2 PIO cycles, 32 bits per frame = 64 cycles.
     * divider (8.8 fixed point) = sys_clk * 256 / (sample_rate * 64)
     *                            = sys_clk * 4 / sample_rate */
    uint32_t sys_clk = clock_get_hz(clk_sys);
    uint32_t divider = config->clkdiv ? config->clkdiv : sys_clk * 4 / config->sample_freq;
    uint32_t actual_rate = sys_clk * 4 / divider;  /* back-calculate for debug */
    printf("I2S clock: sys=%lu Hz, div=%lu.%lu, target=%lu Hz, actual~=%lu Hz\n",
           (unsigned long)sys_clk,
           (unsigned long)(divider >> 8), (unsigned long)(divider & 0xff),
           (unsigned long)config->sample_freq,
           (unsigned long)actual_rate);
    fflush(stdout); sleep_ms(50);
    pio_sm_set_clkdiv_int_frac(audio_pio, audio_sm,
                                divider >> 8u, divider & 0xffu);

    /* Clamp transfer count to static buffer size */
    dma_transfer_count = config->dma_trans_count;
    if (dma_transfer_count == 0) dma_transfer_count = 1;
    if (dma_transfer_count > DMA_BUFFER_MAX_SAMPLES)
        dma_transfer_count = DMA_BUFFER_MAX_SAMPLES;
    config->dma_trans_count = (uint16_t)dma_transfer_count;

    /* Silence the DMA buffers */
    memset(dma_buffers, 0, sizeof(dma_buffers));
    config->dma_buf = (uint16_t *)(void *)dma_buffers[0];

    /* Two free DMA channels (a second init without a deinit keeps its own,
     * stopped first in case of leftover state) */
    if (dma_channel_a < 0) dma_channel_a = dma_claim_unused_channel(true);
    if (dma_channel_b < 0) dma_channel_b = dma_claim_unused_channel(true);
    dma_channel_abort(dma_channel_a);
    dma_channel_abort(dma_channel_b);
    while (dma_channel_is_busy(dma_channel_a) ||
           dma_channel_is_busy(dma_channel_b)) {
        tight_loop_contents();
    }
    config->dma_channel = (uint8_t)dma_channel_a;

    /* Clear audio DMA IRQ flags */
    dma_hw->ints1 = (1u << dma_channel_a) | (1u << dma_channel_b);

    /* Configure DMA channels in ping-pong chain */
    dma_channel_config cfg_a = dma_channel_get_default_config(dma_channel_a);
    channel_config_set_read_increment(&cfg_a, true);
    channel_config_set_write_increment(&cfg_a, false);
    channel_config_set_transfer_data_size(&cfg_a, DMA_SIZE_32);
    channel_config_set_dreq(&cfg_a, pio_get_dreq(audio_pio, audio_sm, true));
    channel_config_set_chain_to(&cfg_a, dma_channel_b);
    channel_config_set_ring(&cfg_a, false, DMA_BUFFER_RING_BITS);

    dma_channel_config cfg_b = dma_channel_get_default_config(dma_channel_b);
    channel_config_set_read_increment(&cfg_b, true);
    channel_config_set_write_increment(&cfg_b, false);
    channel_config_set_transfer_data_size(&cfg_b, DMA_SIZE_32);
    channel_config_set_dreq(&cfg_b, pio_get_dreq(audio_pio, audio_sm, true));
    channel_config_set_chain_to(&cfg_b, dma_channel_a);
    channel_config_set_ring(&cfg_b, false, DMA_BUFFER_RING_BITS);

    dma_channel_configure(dma_channel_a, &cfg_a,
                          &audio_pio->txf[audio_sm],
                          dma_buffers[0], dma_transfer_count, false);

    dma_channel_configure(dma_channel_b, &cfg_b,
                          &audio_pio->txf[audio_sm],
                          dma_buffers[1], dma_transfer_count, false);

    /* Set up DMA_IRQ_0 handler (DispHSTX uses DMA_IRQ_1 on Core 1) */
    irq_set_exclusive_handler(AUDIO_DMA_IRQ, audio_dma_irq_handler);
    irq_set_priority(AUDIO_DMA_IRQ, 0x80);
    irq_set_enabled(AUDIO_DMA_IRQ, true);

    dma_hw->ints1 = (1u << dma_channel_a) | (1u << dma_channel_b);
    dma_channel_set_irq1_enabled(dma_channel_a, true);
    dma_channel_set_irq1_enabled(dma_channel_b, true);

    /* Enable the PIO state machine */
    pio_sm_set_enabled(audio_pio, audio_sm, true);

    /* Initialize playback state */
    preroll_count = 0;
    dma_buffers_free_mask = (1u << DMA_BUFFER_COUNT) - 1u;  /* both free */
    audio_running = false;
}

/*==========================================================================
 * i2s_deinit -- clean teardown of PIO + DMA resources
 *==========================================================================*/
void i2s_deinit(i2s_config_t *config) {
    (void)config;

    /* 1. Stop producing new audio */
    audio_running = false;

    /* 2. Stop PIO state machine */
    pio_sm_set_enabled(audio_pio, audio_sm, false);

    /* 3. Disable DMA IRQ, and give its handler back: i2s_init installs it as
     * the exclusive one, which asserts if it is still there (frank_audio_switch) */
    irq_set_enabled(AUDIO_DMA_IRQ, false);
    irq_remove_handler(AUDIO_DMA_IRQ, audio_dma_irq_handler);

    /* 4. Abort and unclaim both DMA channels, clear IRQ flags */
    if (dma_channel_a >= 0) {
        dma_channel_set_irq1_enabled(dma_channel_a, false);
        dma_channel_abort(dma_channel_a);
        dma_hw->ints1 = (1u << dma_channel_a);
        dma_channel_unclaim(dma_channel_a);
        dma_channel_a = -1;
    }

    if (dma_channel_b >= 0) {
        dma_channel_set_irq1_enabled(dma_channel_b, false);
        dma_channel_abort(dma_channel_b);
        dma_hw->ints1 = (1u << dma_channel_b);
        dma_channel_unclaim(dma_channel_b);
        dma_channel_b = -1;
    }

    /* 5. Release PIO resources so subsequent i2s_init() can reclaim them */
    pio_sm_unclaim(audio_pio, audio_sm);
    pio_remove_program(audio_pio, config->clk_swapped ? &audio_i2s_clk_swapped_program : &audio_i2s_program,
                       pio_program_offset);

    /* 6. Reset state variables */
    dma_buffers_free_mask = (1u << DMA_BUFFER_COUNT) - 1u;
    preroll_count = 0;
}

/*==========================================================================
 * i2s_dma_write -- fill a free buffer and kick off DMA when pre-roll is done
 *==========================================================================*/
void i2s_dma_write(i2s_config_t *config, const int16_t *samples) {
    uint32_t sample_count = dma_transfer_count;

    /* Wait for a free buffer, then claim it (atomically vs audio DMA IRQ).
     * Only mask the audio IRQ — leave HDMI DMA_IRQ_0 running. */
    uint8_t buf_index = 0;
    while (true) {
        irq_set_enabled(AUDIO_DMA_IRQ, false);
        uint32_t free_mask = dma_buffers_free_mask;

        if (!audio_running) {
            /* Pre-roll fills buffer 0 then buffer 1 */
            buf_index = (uint8_t)preroll_count;
            if (buf_index < DMA_BUFFER_COUNT &&
                (free_mask & (1u << buf_index))) {
                dma_buffers_free_mask &= ~(1u << buf_index);
                irq_set_enabled(AUDIO_DMA_IRQ, true);
                break;
            }
        } else {
            if (free_mask) {
                buf_index = (free_mask & 1u) ? 0 : 1;
                dma_buffers_free_mask &= ~(1u << buf_index);
                irq_set_enabled(AUDIO_DMA_IRQ, true);
                break;
            }
        }

        irq_set_enabled(AUDIO_DMA_IRQ, true);
        tight_loop_contents();
    }

    uint32_t *write_ptr = dma_buffers[buf_index];
    int16_t  *write_ptr16 = (int16_t *)(void *)write_ptr;

    if (config->volume == 0) {
        memcpy(write_ptr, samples, sample_count * sizeof(uint32_t));
    } else {
        /* Volume adjustment: right-shift each 16-bit sample */
        for (uint32_t i = 0; i < sample_count * 2; i++) {
            write_ptr16[i] = samples[i] >> config->volume;
        }
    }

    /* Pad remainder with silence */
    if (sample_count < dma_transfer_count) {
        memset(&write_ptr[sample_count], 0,
               (dma_transfer_count - sample_count) * sizeof(uint32_t));
    }

    /* Memory barrier -- ensure writes are visible before DMA reads */
    __dmb();

    if (!audio_running) {
        preroll_count++;
        if (preroll_count >= PREROLL_BUFFERS) {
            dma_channel_start(dma_channel_a);
            audio_running = true;
        }
    }
}

/*==========================================================================
 * i2s_dma_write_nb -- non-blocking variant (safe to call from ISR context)
 *
 * Returns true if data was written, false if no DMA buffer is free.
 *==========================================================================*/
bool i2s_dma_write_nb(i2s_config_t *config, const int16_t *samples) {
    uint32_t sample_count = dma_transfer_count;
    uint8_t buf_index = 0;

    irq_set_enabled(AUDIO_DMA_IRQ, false);
    uint32_t free_mask = dma_buffers_free_mask;

    if (!audio_running) {
        buf_index = (uint8_t)preroll_count;
        if (buf_index >= DMA_BUFFER_COUNT ||
            !(free_mask & (1u << buf_index))) {
            irq_set_enabled(AUDIO_DMA_IRQ, true);
            return false;
        }
        dma_buffers_free_mask &= ~(1u << buf_index);
    } else {
        if (!free_mask) {
            irq_set_enabled(AUDIO_DMA_IRQ, true);
            return false;
        }
        buf_index = (free_mask & 1u) ? 0 : 1;
        dma_buffers_free_mask &= ~(1u << buf_index);
    }
    irq_set_enabled(AUDIO_DMA_IRQ, true);

    uint32_t *write_ptr = dma_buffers[buf_index];
    int16_t  *write_ptr16 = (int16_t *)(void *)write_ptr;

    if (config->volume == 0) {
        memcpy(write_ptr, samples, sample_count * sizeof(uint32_t));
    } else {
        for (uint32_t i = 0; i < sample_count * 2; i++)
            write_ptr16[i] = samples[i] >> config->volume;
    }

    if (sample_count < dma_transfer_count) {
        memset(&write_ptr[sample_count], 0,
               (dma_transfer_count - sample_count) * sizeof(uint32_t));
    }

    __dmb();

    if (!audio_running) {
        preroll_count++;
        if (preroll_count >= PREROLL_BUFFERS) {
            dma_channel_start(dma_channel_a);
            audio_running = true;
        }
    }

    return true;
}

/*==========================================================================
 * i2s_is_buffer_free -- check if a DMA buffer can accept data (ISR-safe)
 *==========================================================================*/
bool i2s_is_buffer_free(void) {
    if (!audio_running)
        return preroll_count < DMA_BUFFER_COUNT;
    return dma_buffers_free_mask != 0;
}

/*==========================================================================
 * Volume helpers
 *==========================================================================*/
void i2s_volume(i2s_config_t *config, uint8_t volume) {
    if (volume > 16) volume = 16;
    config->volume = volume;
}

void i2s_increase_volume(i2s_config_t *config) {
    if (config->volume > 0) config->volume--;
}

void i2s_decrease_volume(i2s_config_t *config) {
    if (config->volume < 16) config->volume++;
}

/*==========================================================================
 * DMA IRQ handler -- re-arms the completed channel for ping-pong
 *==========================================================================*/
/* in RAM: it runs every block (2 ms at 64 frames and 31.3 kHz), beside a busy XIP cache */
static void __not_in_flash_func(audio_dma_irq_handler)(void) {
    uint32_t ints = dma_hw->ints1;
    uint32_t mask = 0;
    if (dma_channel_a >= 0) mask |= (1u << dma_channel_a);
    if (dma_channel_b >= 0) mask |= (1u << dma_channel_b);
    ints &= mask;
    if (!ints) return;

    if ((dma_channel_a >= 0) && (ints & (1u << dma_channel_a))) {
        dma_hw->ints1 = (1u << dma_channel_a);
        if (fill_callback) {
            fill_callback(0, dma_buffers[0], dma_transfer_count);
            __dmb();
        } else {
            dma_buffers_free_mask |= 1u;
        }
        dma_channel_set_read_addr(dma_channel_a, dma_buffers[0], false);
        dma_channel_set_trans_count(dma_channel_a, dma_transfer_count, false);
    }

    if ((dma_channel_b >= 0) && (ints & (1u << dma_channel_b))) {
        dma_hw->ints1 = (1u << dma_channel_b);
        if (fill_callback) {
            fill_callback(1, dma_buffers[1], dma_transfer_count);
            __dmb();
        } else {
            dma_buffers_free_mask |= 2u;
        }
        dma_channel_set_read_addr(dma_channel_b, dma_buffers[1], false);
        dma_channel_set_trans_count(dma_channel_b, dma_transfer_count, false);
    }
}

/*==========================================================================
 * i2s_set_fill_callback -- register a callback to fill DMA buffers from IRQ
 *==========================================================================*/
void i2s_set_fill_callback(i2s_fill_cb_t cb) {
    fill_callback = cb;
}

/*==========================================================================
 * i2s_start -- fill both ping-pong buffers via callback and start DMA
 *==========================================================================*/
void i2s_start(void) {
    if (fill_callback) {
        fill_callback(0, dma_buffers[0], dma_transfer_count);
        fill_callback(1, dma_buffers[1], dma_transfer_count);
        __dmb();
    }
    audio_running = true;
    dma_channel_start(dma_channel_a);
}

/* Both DMA buffers silent now: what plays until the IRQ fills them again
 * (frank-diablo: before its flash writes, which hold the IRQ off) */
void i2s_silence(void) { memset(dma_buffers, 0, sizeof(dma_buffers)); }
