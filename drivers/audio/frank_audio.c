/*
 * frank-sdk — sound out over I2S, PWM or HDMI (frank/audio.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * I2S: frank-quake2/frank-diablo's ping-pong DMA driver (i2s.c) and frank-dos's
 * TLV320DAC3100 set-up (tlv320.c). PWM: new, DMA into the slice's compare
 * register paced by its wrap (frank-dos drove it from a timer IRQ per sample).
 * The I2S/PWM choice on a shared mux: frank-dos's pin probe.
 */
#include "frank/audio.h"
#include "frank/platform.h"

#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

#if FRANK_NO_I2S   /* RP2040: the opt-in PIO-USB host owns the I2S PIO */
#undef FRANK_HAS_AUDIO_I2S
#undef FRANK_HAS_AUDIO_HAT
#endif
#include "i2s.h"
/* a PCM5122 DAC HAT (boards/z0.yaml audio.hat): its I2C shares GPIO2/3 with
 * PS/2's keyboard, so it is probed only in a build without PS/2, or in one
 * that moves the keyboard off them when a HAT answers
 * (FRANK_AUDIO_HAT_WITH_PS2: pico-amiga asks frank_audio_available(HAT) before
 * frank_input_init and gives PS/2 other pins). It is probed once a boot: the
 * answer is kept, the pins are PS/2's after it. */
#if defined(FRANK_HAS_AUDIO_HAT) && FRANK_AUDIO_HAT_DAC_PCM5122 && \
    (!defined(FRANK_HAS_PS2) || FRANK_NO_PS2 || FRANK_AUDIO_HAT_WITH_PS2)
#define USE_HAT 1
#include "pcm5122.h"
static bool on_hat;
static int8_t hat_seen = -1;
static bool hat_present(void) {
    if (hat_seen < 0) hat_seen = pcm5122_detect(FRANK_AUDIO_HAT_SDA, FRANK_AUDIO_HAT_SCL);
    return hat_seen;
}
#else
#define USE_HAT 0
#endif
#if FRANK_AUDIO_I2S_DAC_ES8311
#include "es8311.h"
#include "hardware/clocks.h"
#endif
#if FRANK_AUDIO_I2S_DAC_TLV320DAC3100
#include "tlv320.h"
#endif

#ifndef FRANK_AUDIO_RING
#define FRANK_AUDIO_RING 2048   /* frames, a power of two */
#endif
#ifndef FRANK_AUDIO_DMA_FRAMES
#define FRANK_AUDIO_DMA_FRAMES 256   /* the I2S and PWM DMA blocks, frames (i2s.c) */
#endif

/* The pins, the board file's unless frank_audio_set_pins moved them */
#ifdef FRANK_HAS_AUDIO_I2S
static int pin_i2s_data = FRANK_AUDIO_I2S_DATA, pin_i2s_bclk = FRANK_AUDIO_I2S_BCLK,
           pin_i2s_lrck = FRANK_AUDIO_I2S_LRCK;
#endif
#ifdef FRANK_HAS_AUDIO_PWM
static int pin_pwm_l = FRANK_AUDIO_PWM_LEFT, pin_pwm_r = FRANK_AUDIO_PWM_RIGHT;
#endif

void frank_audio_set_pins(int i2s_data, int i2s_bclk, int i2s_lrck, int pwm_left, int pwm_right) {
#ifdef FRANK_HAS_AUDIO_I2S
    if (i2s_data >= 0) pin_i2s_data = i2s_data;
    if (i2s_bclk >= 0) pin_i2s_bclk = i2s_bclk;
    if (i2s_lrck >= 0) pin_i2s_lrck = i2s_lrck;
#else
    (void)i2s_data; (void)i2s_bclk; (void)i2s_lrck;
#endif
#ifdef FRANK_HAS_AUDIO_PWM
    if (pwm_left >= 0) pin_pwm_l = pwm_left;
    if (pwm_right >= 0) pin_pwm_r = pwm_right;
#else
    (void)pwm_left; (void)pwm_right;
#endif
}

/* The ring's storage is also the HDMI audio ring's (frank_video.c takes it
 * through this symbol instead of its own): a firmware plays through one
 * output, so linking frank_audio costs one ring, not two. */
#ifndef FRANK_HDMI_AUDIO_RING
#define FRANK_HDMI_AUDIO_RING 1024
#endif
_Static_assert(FRANK_HDMI_AUDIO_RING <= FRANK_AUDIO_RING, "frank-sdk: FRANK_HDMI_AUDIO_RING lives in the FRANK_AUDIO_RING storage");
uint32_t frank_audio_ring_mem[FRANK_AUDIO_RING];
#define ring frank_audio_ring_mem
static volatile uint32_t ring_w, ring_r;
static volatile unsigned vol_shift;

/* HDMI keeps its own ring (frank/video.h): free space and the count follow the
 * output in use, or a writer waiting for room spins for ever (found on the Next) */
extern unsigned frank_hdmi_audio_free(void) __attribute__((weak));
extern uint32_t frank_hdmi_audio_consumed(void) __attribute__((weak));
static int out_kind = -1;

/* frank_audio_free/consumed/write in SRAM: a firmware's mixer calls them
 * from its loop on the video core (frank-carmageddon: between its
 * rasteriser's primitives) */
unsigned __not_in_flash_func(frank_audio_free)(void) {
    if (out_kind == FRANK_AUDIO_HDMI) return frank_hdmi_audio_free ? frank_hdmi_audio_free() : 0;
    return out_kind < 0 ? 0 : FRANK_AUDIO_RING - (ring_w - ring_r);
}
uint32_t __not_in_flash_func(frank_audio_consumed)(void) {
    if (out_kind == FRANK_AUDIO_HDMI) return frank_hdmi_audio_consumed ? frank_hdmi_audio_consumed() : 0;
    return ring_r;
}
void frank_audio_set_volume(unsigned shift) { vol_shift = shift > 16 ? 16 : shift; }

static unsigned __not_in_flash_func(ring_write)(const uint32_t *frames, unsigned n) {
    unsigned room = frank_audio_free();
    if (n > room) n = room;
    uint32_t w = ring_w;
    for (unsigned i = 0; i < n; i++) ring[(w + i) & (FRANK_AUDIO_RING - 1)] = frames[i];
    __dmb();
    ring_w = w + n;
    return n;
}

static inline uint32_t __not_in_flash_func(ring_take)(void) {
    uint32_t r = ring_r;
    if (r == ring_w) return 0;
    uint32_t f = ring[r & (FRANK_AUDIO_RING - 1)];
    ring_r = r + 1;
    if (vol_shift) {
        int16_t l = (int16_t)(f & 0xFFFF), rr = (int16_t)(f >> 16);
        f = (uint16_t)(l >> vol_shift) | (uint32_t)(uint16_t)(rr >> vol_shift) << 16;
    }
    return f;
}

/* ---------------- I2S ---------------- */
#ifdef FRANK_HAS_AUDIO_I2S
static i2s_config_t i2s_cfg;
#if FRANK_AUDIO_I2S_DAC_TLV320DAC3100
static unsigned codec_route = TLV320_HEADPHONES | TLV320_SPEAKER;   /* FRANK_AUDIO_SPEAKER/_HEADPHONES pick one */
#endif

static void __not_in_flash_func(i2s_fill)(int idx, uint32_t *buf, uint32_t frames) {
    (void)idx;
    for (uint32_t i = 0; i < frames; i++) buf[i] = ring_take();
}

static bool start_i2s(uint32_t rate) {
    memset(&i2s_cfg, 0, sizeof(i2s_cfg));
    i2s_cfg.sample_freq = rate;
    i2s_cfg.channel_count = 2;
    i2s_cfg.data_pin = (uint)pin_i2s_data;
#if USE_HAT
    if (on_hat) {   /* the HAT's own I2S pins, LRCK = BCLK + 1 */
        i2s_cfg.data_pin = FRANK_AUDIO_HAT_DATA;
        i2s_cfg.clock_pin_base = FRANK_AUDIO_HAT_BCLK;
        i2s_cfg.pio = PIO_INSTANCE(FRANK_PIO_I2S);
        i2s_cfg.dma_trans_count = FRANK_AUDIO_DMA_FRAMES;
        i2s_init(&i2s_cfg);
        i2s_set_fill_callback(i2s_fill);
        i2s_start();
        sleep_ms(20);   /* the DAC's PLL locks to BCK: set it up once BCK runs */
        return pcm5122_init(FRANK_AUDIO_HAT_SDA, FRANK_AUDIO_HAT_SCL);
    }
#endif
    if (pin_i2s_lrck + 1 == pin_i2s_bclk) {
        i2s_cfg.clock_pin_base = (uint)pin_i2s_lrck;   /* LRCK below BCLK (the RP2350pc) */
        i2s_cfg.clk_swapped = true;
    } else {
        i2s_cfg.clock_pin_base = (uint)pin_i2s_bclk;   /* LRCK = BCLK + 1 */
    }
#if FRANK_AUDIO_I2S_DAC_ES8311
    /* MCLK at 256 fs from clk_sys on its GPOUT pin, and the I2S clock the same
     * divider times four: the two cannot drift. The rate is clk_sys / 256 /
     * that whole divider: 49.2 kHz for 49716 at 504 MHz */
    const uint32_t sys = clock_get_hz(clk_sys);
    const uint32_t mdiv = (sys + 128u * rate) / (256u * rate);
    clock_gpio_init(FRANK_AUDIO_I2S_MCLK, CLOCKS_CLK_GPOUT0_CTRL_AUXSRC_VALUE_CLK_SYS, (float)mdiv);
    i2s_cfg.clkdiv = (mdiv * 4u) << 8;
#endif
    i2s_cfg.pio = PIO_INSTANCE(FRANK_PIO_I2S);
    i2s_cfg.dma_trans_count = FRANK_AUDIO_DMA_FRAMES;
    i2s_init(&i2s_cfg);
    i2s_set_fill_callback(i2s_fill);
    i2s_start();
#if FRANK_AUDIO_I2S_DAC_TLV320DAC3100
#ifdef FRANK_AUDIO_I2S_RESET
    /* the codec's reset line (Fruit Jam: GPIO22, the ESP32-C6's too): high
     * to run; it holds the codec silent and deaf to I2C until then */
    gpio_init(FRANK_AUDIO_I2S_RESET);
    gpio_set_dir(FRANK_AUDIO_I2S_RESET, GPIO_OUT);
    gpio_put(FRANK_AUDIO_I2S_RESET, 1);
#endif
    sleep_ms(20);   /* the codec's PLL locks to BCLK: set it up once the clocks run */
    if (!tlv320_init_route(FRANK_I2C_SDA, FRANK_I2C_SCL, codec_route)) return false;
#endif
#if FRANK_AUDIO_I2S_DAC_ES8311
    sleep_ms(5);    /* the clocks running before the codec is told what it gets */
    if (!es8311_init(FRANK_I2C_SDA, FRANK_I2C_SCL)) return false;
#endif
    return true;
}
#endif

/* ---------------- PWM ----------------
 * Left and right on one slice (M2, M1, Z0): one DMA ping-pong writes the
 * slice's compare register, both channels at once. On two slices (PICO-PC:
 * GPIO27/28): a ping-pong per slice, each word carrying its channel's level in
 * both halves (the other channel of each slice is not an audio pin). Paced by
 * the PWM wrap; the refill IRQ runs every PWM_BUF samples. */
#ifdef FRANK_HAS_AUDIO_PWM
#define PWM_BUF FRANK_AUDIO_DMA_FRAMES
/* [slice][half]: from the SRAM heap when PWM is started (frank-carmageddon:
 * 4 KB of SRAM a firmware playing to HDMI or I2S does not give up) */
static uint32_t (*pwm_buf)[2][PWM_BUF];
static int pwm_dma[2][2];
static uint32_t pwm_wrap;
static uint pwm_slice[2];
static int pwm_nslices;

static inline uint32_t __not_in_flash_func(level)(int16_t s) {
    return ((uint32_t)((int32_t)s + 32768) * pwm_wrap) >> 16;
}

/* the words for frame f: [0] for slice 0, [1] for slice 1 */
static inline void __not_in_flash_func(pwm_words)(uint32_t f, uint32_t *w0, uint32_t *w1) {
    const uint32_t l = level((int16_t)(f & 0xFFFF)), r = level((int16_t)(f >> 16));
    if (pwm_nslices == 1) {
        *w0 = (pin_pwm_l & 1) ? (r | l << 16) : (l | r << 16);   /* A = even GPIO */
    } else {
        *w0 = l | l << 16;
        *w1 = r | r << 16;
    }
}

static void __not_in_flash_func(pwm_fill)(int half) {
    uint32_t *a = pwm_buf[0][half], *b = pwm_buf[1][half], dummy;
    for (int i = 0; i < PWM_BUF; i++) pwm_words(ring_take(), &a[i], pwm_nslices > 1 ? &b[i] : &dummy);
}

static void __not_in_flash_func(pwm_dma_irq)(void) {
    for (int h = 0; h < 2; h++) {
        if (!(dma_hw->ints1 & (1u << pwm_dma[0][h]))) continue;
        for (int s = 0; s < pwm_nslices; s++) dma_hw->ints1 = 1u << pwm_dma[s][h];
        pwm_fill(h);
        for (int s = 0; s < pwm_nslices; s++) dma_channel_set_read_addr(pwm_dma[s][h], pwm_buf[s][h], false);
    }
}

static bool start_pwm(uint32_t rate) {
    if (!pwm_buf) pwm_buf = frank_sram_malloc(sizeof(uint32_t) * 2 * 2 * PWM_BUF);
    if (!pwm_buf) return false;
    pwm_slice[0] = pwm_gpio_to_slice_num((uint)pin_pwm_l);
    pwm_slice[1] = pwm_gpio_to_slice_num((uint)pin_pwm_r);
    pwm_nslices = pwm_slice[0] == pwm_slice[1] ? 1 : 2;
    const uint32_t sys = clock_get_hz(clk_sys);
    pwm_wrap = sys / rate - 1;           /* 504 MHz / 44.1 kHz: 11428 steps, ~13.5 bits */
    pwm_config c = pwm_get_default_config();
    pwm_config_set_clkdiv_int(&c, 1);
    pwm_config_set_wrap(&c, (uint16_t)pwm_wrap);
    gpio_set_function((uint)pin_pwm_l, GPIO_FUNC_PWM);
    gpio_set_function((uint)pin_pwm_r, GPIO_FUNC_PWM);
    for (int s = 0; s < pwm_nslices; s++) {
        pwm_init(pwm_slice[s], &c, false);
        pwm_set_both_levels(pwm_slice[s], pwm_wrap / 2, pwm_wrap / 2);
    }
    pwm_fill(0);
    pwm_fill(1);
    for (int s = 0; s < pwm_nslices; s++)
        for (int h = 0; h < 2; h++) pwm_dma[s][h] = dma_claim_unused_channel(true);
    for (int s = 0; s < pwm_nslices; s++)
        for (int h = 0; h < 2; h++) {
            dma_channel_config d = dma_channel_get_default_config(pwm_dma[s][h]);
            channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
            channel_config_set_read_increment(&d, true);
            channel_config_set_write_increment(&d, false);
            channel_config_set_dreq(&d, pwm_get_dreq(pwm_slice[s]));
            channel_config_set_chain_to(&d, pwm_dma[s][h ^ 1]);
            dma_channel_configure(pwm_dma[s][h], &d, &pwm_hw->slice[pwm_slice[s]].cc, pwm_buf[s][h], PWM_BUF, false);
            if (s == 0) dma_channel_set_irq1_enabled(pwm_dma[s][h], true);
        }
    /* DMA_IRQ_1 on this core; i2s.c's own handler is not installed in a PWM run */
    irq_add_shared_handler(DMA_IRQ_1, pwm_dma_irq, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(DMA_IRQ_1, true);
    /* the slices start together, so their wraps (and DREQs) stay in step */
    uint32_t mask = 0;
    for (int s = 0; s < pwm_nslices; s++) mask |= 1u << pwm_slice[s];
    for (int s = 0; s < pwm_nslices; s++) dma_channel_start(pwm_dma[s][0]);
    hw_set_bits(&pwm_hw->en, mask);   /* only ours: pwm_set_mask_enabled would stop other slices */
    return true;
}

static void stop_pwm(void) {
    uint32_t mask = 0;
    for (int s = 0; s < pwm_nslices; s++) mask |= 1u << pwm_slice[s];
    hw_clear_bits(&pwm_hw->en, mask);
    for (int s = 0; s < pwm_nslices; s++)
        for (int h = 0; h < 2; h++) {
            dma_channel_set_irq1_enabled(pwm_dma[s][h], false);
            dma_channel_abort(pwm_dma[s][h]);
            dma_hw->ints1 = 1u << pwm_dma[s][h];
            dma_channel_unclaim(pwm_dma[s][h]);
        }
    irq_remove_handler(DMA_IRQ_1, pwm_dma_irq);
    gpio_deinit((uint)pin_pwm_l);
    gpio_deinit((uint)pin_pwm_r);
}
#endif

/* ---------------- HDMI ---------------- */
extern unsigned frank_hdmi_audio_write(const uint32_t *frames, unsigned n) __attribute__((weak));
extern void frank_video_set_dvi(bool dvi) __attribute__((weak));
extern bool frank_hdmi_audio_rate(uint32_t hz) __attribute__((weak));
extern bool frank_video_dvi_forced(void) __attribute__((weak));
/* HDMI sound needs the HDMI picture: frank_video keeps its audio ring (the
 * frank_hdmi_audio_* functions) in VGA and composite builds too, and with
 * them taken as the test, a VGA build offered HDMI as its sound and played
 * into nothing (frank-apple 2.00 on M2 VGA). */
extern int frank_video_output(void) __attribute__((weak));
static bool hdmi_audio_out(void) {
#if FRANK_VIDEO_OUT_VGA || FRANK_VIDEO_OUT_COMPOSITE || FRANK_VIDEO_DVI
    return false;   /* FRANK_HDMI_DVI: the picture is DVI for good */
#else
    /* FRANK_VIDEO_OUT=auto: the image has HDMI, the pins may have found VGA */
    if (frank_video_output && frank_video_output() != 0 /* FRANK_VIDEO_OUTPUT_HDMI */) return false;
    if (frank_video_dvi_forced && frank_video_dvi_forced()) return false;   /* DEL held at power-on */
    return frank_hdmi_audio_write != 0;
#endif
}

unsigned __not_in_flash_func(frank_audio_write)(const uint32_t *frames, unsigned n) {
    if (out_kind == FRANK_AUDIO_HDMI) return frank_hdmi_audio_write ? frank_hdmi_audio_write(frames, n) : 0;
    return ring_write(frames, n);
}

static int asked_kind = -1;   /* what frank_audio_init returned: SPEAKER, HAT... */
static uint32_t out_rate;     /* the rate it was started at */

bool frank_audio_available(frank_audio_out_t out) {
    switch (out) {
    case FRANK_AUDIO_AUTO: return true;
#ifdef FRANK_HAS_AUDIO_I2S
    case FRANK_AUDIO_I2S: return true;
#endif
#ifdef FRANK_HAS_AUDIO_PWM
    case FRANK_AUDIO_PWM: return true;
#endif
    case FRANK_AUDIO_HDMI: return hdmi_audio_out();
#if defined(FRANK_HAS_AUDIO_I2S) && FRANK_AUDIO_I2S_DAC_TLV320DAC3100
    case FRANK_AUDIO_SPEAKER:
    case FRANK_AUDIO_HEADPHONES: return true;
#endif
#if USE_HAT
    case FRANK_AUDIO_HAT: return hat_present();
#endif
    default: return false;
    }
}

int frank_audio_switch(frank_audio_out_t out, uint32_t rate) {
    switch (out_kind) {
#ifdef FRANK_HAS_AUDIO_I2S
    case FRANK_AUDIO_I2S: i2s_deinit(&i2s_cfg); break;
#endif
#ifdef FRANK_HAS_AUDIO_PWM
    case FRANK_AUDIO_PWM: stop_pwm(); break;
#endif
    default: break;   /* HDMI: the video keeps its ring; nothing feeds it now */
    }
#if USE_HAT
    on_hat = false;
#endif
#if defined(FRANK_HAS_AUDIO_I2S) && FRANK_AUDIO_I2S_DAC_TLV320DAC3100
    codec_route = TLV320_HEADPHONES | TLV320_SPEAKER;
#endif
    out_kind = asked_kind = -1;
    ring_r = ring_w;   /* what the old output had left */
    return frank_audio_init(out, rate);
}

/* frank_video_force_dvi (DEL held at power-on): the sound off HDMI, to the
 * board's own output, at once */
void frank_audio_dvi_forced(void) {
    if (out_kind == FRANK_AUDIO_HDMI) frank_audio_switch(FRANK_AUDIO_AUTO, out_rate);
}

const char *frank_audio_name(void) {
    static const char *names[] = {"none", "i2s", "pwm", "hdmi"};
    if (out_kind >= 0 && asked_kind == FRANK_AUDIO_SPEAKER) return "speaker";
    if (out_kind >= 0 && asked_kind == FRANK_AUDIO_HEADPHONES) return "headphones";
#if USE_HAT
    if (on_hat && out_kind == FRANK_AUDIO_I2S) return "pcm5122";
#endif
    return out_kind < 0 ? names[0] : names[out_kind];
}

/* The M2/Z0 audio mux: a DAC's inputs read differently from the RC filter's
 * (frank-dos audio_init; "HIGH under pull-down" is a back-feed, not a DAC) */
extern int testPins(uint32_t pin0, uint32_t pin1);

int frank_audio_init(frank_audio_out_t out, uint32_t rate) {
#if !(FRANK_VIDEO_OUT_VGA || FRANK_VIDEO_OUT_COMPOSITE || FRANK_VIDEO_DVI)
    /* DEL held at power-on: no HDMI sound this boot, the board's own output
     * instead of none (a firmware's saved choice of HDMI) */
    if (out == FRANK_AUDIO_HDMI && frank_video_dvi_forced && frank_video_dvi_forced()) {
        printf("audio: DVI forced: the board's own output instead of HDMI\n");
        out = FRANK_AUDIO_AUTO;
    }
#endif
    out_rate = rate;
    const frank_audio_out_t asked = out;
    /* the codec to one output, or the HAT: all I2S underneath */
    if (out == FRANK_AUDIO_SPEAKER || out == FRANK_AUDIO_HEADPHONES) {
#if defined(FRANK_HAS_AUDIO_I2S) && FRANK_AUDIO_I2S_DAC_TLV320DAC3100
        codec_route = out == FRANK_AUDIO_SPEAKER ? TLV320_SPEAKER : TLV320_HEADPHONES;
        out = FRANK_AUDIO_I2S;
#else
        printf("audio: no codec with a speaker/headphone choice on this board\n");
        return -1;
#endif
    }
    if (out == FRANK_AUDIO_HAT) {
#if USE_HAT
        if (!hat_present()) {
            printf("audio: no PCM5122 HAT answers\n");
            return -1;
        }
        on_hat = true;
        out = FRANK_AUDIO_I2S;
#else
        printf("audio: no HAT on this board (or PS/2 holds its I2C pins)\n");
        return -1;
#endif
    }
#if USE_HAT
    /* the HAT first: it is a choice someone made by plugging it in */
    if (out == FRANK_AUDIO_AUTO && hat_present()) {
        on_hat = true;
        out = FRANK_AUDIO_I2S;
    }
#endif
    /* the board's DAC or its RC filter, found once: the probe reads the I2S
     * pins, which a running I2S output drives (a second AUTO read PWM) */
    static int auto_found = -1;
    if (out == FRANK_AUDIO_AUTO && auto_found >= 0) out = (frank_audio_out_t)auto_found;
    if (out == FRANK_AUDIO_AUTO) {
#if defined(FRANK_HAS_AUDIO_I2S) && defined(FRANK_HAS_AUDIO_PWM)
        gpio_init((uint)pin_i2s_data);
        gpio_set_dir((uint)pin_i2s_data, GPIO_OUT);
        gpio_put((uint)pin_i2s_data, 0);
        gpio_init((uint)pin_i2s_bclk);
        gpio_set_dir((uint)pin_i2s_bclk, GPIO_OUT);
        gpio_put((uint)pin_i2s_bclk, 0);
        sleep_ms(50);   /* residual charge drained before the probe */
        gpio_deinit((uint)pin_i2s_data);
        gpio_deinit((uint)pin_i2s_bclk);
        int code = testPins((uint32_t)pin_i2s_data, (uint32_t)pin_i2s_bclk);
        if (code & 0x14) code = 0;
        out = code ? FRANK_AUDIO_I2S : FRANK_AUDIO_PWM;
#elif defined(FRANK_HAS_AUDIO_I2S)
        out = FRANK_AUDIO_I2S;
#elif defined(FRANK_HAS_AUDIO_PWM)
        out = FRANK_AUDIO_PWM;
#else
        out = FRANK_AUDIO_HDMI;
#endif
        auto_found = (int)out;
    }
    bool ok = false;
    switch (out) {
#ifdef FRANK_HAS_AUDIO_I2S
    case FRANK_AUDIO_I2S: ok = start_i2s(rate); break;
#endif
#ifdef FRANK_HAS_AUDIO_PWM
    case FRANK_AUDIO_PWM: ok = start_pwm(rate); break;
#endif
    case FRANK_AUDIO_HDMI:
        /* the islands announce the rate the ring is fed at (32 / 44.1 / 48 kHz) */
        ok = hdmi_audio_out() && frank_hdmi_audio_rate && frank_hdmi_audio_rate(rate);
        break;
    default: break;
    }
    out_kind = ok ? (int)out : -1;
    asked_kind = ok ? (int)(asked == FRANK_AUDIO_AUTO ? out : asked) : -1;
    /* the HDMI link only while the sound goes to it, else plain DVI (murm386's
     * HSTX driver, DnCraptor): no data islands for a sink to refuse */
    if (frank_video_set_dvi) frank_video_set_dvi(out_kind != FRANK_AUDIO_HDMI);
#if USE_HAT
    if (ok && on_hat) asked_kind = FRANK_AUDIO_HAT;
#endif
    printf("audio: %s at %lu Hz\n", ok ? frank_audio_name() : "no such output on this board", (unsigned long)rate);
    return asked_kind;
}
