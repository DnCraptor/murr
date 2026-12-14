/*
 * NES/SNES gamepad driver via PIO
 * Based on pico-infonesPlus by shuichitakano and fhoedemakers
 * https://github.com/fhoedemakers/pico-infonesPlus
 * SPDX-License-Identifier: MIT
 *
 * Fork maintained as part of FRANK NES by Mikhail Matveev.
 * https://rh1.tech | https://github.com/rh1tech/frank-nes
 */

#include "nespad.h"
#include "hardware/pio.h"
#include "hardware/gpio.h"
#include <stdio.h>

/*
 * TX-triggered reader, using pico-bk's NES clock/latch sequence. CLK stays
 * low while idle and during the latch pulse. The first sample is taken
 * before the first rising clock edge, and both data pins are sampled together.
 * Each request produces exactly one RX word; no free-running polls.
 * Sixteen clocks (pico-speccy): an SNES pad's 12 buttons; an NES pad answers 1
 * (released) past its eight.
 */
/* Sideset = CLK, SET = LATCH, IN = DATA1 (and DATA2 where present). */
#ifdef FRANK_NESPAD_DATA2
#if FRANK_NESPAD_DATA2 != FRANK_NESPAD_DATA + 1
#error "NES: DATA2 must be DATA + 1"
#endif
#define NESPAD_INPUTS 2
#else
#define NESPAD_INPUTS 1
#endif

/* in pins, N is patched to the inputs nespad_begin2 is given */
static uint16_t nespad_program_instructions[] = {
    0x80a0, /* 0: pull block          side 0       */
    0xea01, /* 1: set pins, 1         side 0 [10]  */
    0xe02f, /* 2: set x, 15           side 0       */
    0xe000, /* 3: set pins, 0         side 0       */
    0x4400 | NESPAD_INPUTS, /* 4: in pins, inputs side 0 [4] */
    0xf500, /* 5: set pins, 0         side 1 [5]   */
    0x0044, /* 6: jmp x--, 4          side 0       */
};

#define NESPAD_WRAP_TARGET 0
#define NESPAD_WRAP        6

static const struct pio_program nespad_program = {
    .instructions = nespad_program_instructions,
    .length = 7,
    .origin = -1,
};

static PIO pio = PIO_INSTANCE(FRANK_PIO_NESPAD);   /* frank-sdk: the board's pio.nespad */
static int8_t sm = -1;
static bool pad_initialized = false;
static bool read_pending;
static uint8_t inputs = NESPAD_INPUTS;
static uint32_t decode_buttons(uint32_t bits);

uint32_t nespad_state = 0;
uint32_t nespad_state2 = 0;

bool nespad_begin(uint32_t cpu_khz, uint8_t clkPin, uint8_t dataPin,
                  uint8_t latPin)
{
#if NESPAD_INPUTS == 2
    if (dataPin + 1 != FRANK_NESPAD_DATA2) return false;
#endif
    return nespad_begin2(cpu_khz, clkPin, dataPin, latPin, NESPAD_INPUTS);
}

bool nespad_begin2(uint32_t cpu_khz, uint8_t clkPin, uint8_t dataPin,
                   uint8_t latPin, uint8_t nInputs)
{
    if (pad_initialized) return true;
    inputs = nInputs == 2 ? 2 : 1;
    nespad_program_instructions[4] = (uint16_t)(0x4400 | inputs);
#if !PICO_RP2040
    /* A PIO block reaches 32 consecutive GPIOs from its gpio_base (0 or 16): a
     * pad above GPIO31 (MURM2_WS: data on 40/41) needs base 16, set before any
     * program is in the block - the SDK refuses it after (pico-speccy). */
    uint8_t maxPin = clkPin;
    if (latPin > maxPin) maxPin = latPin;
    if (dataPin + inputs - 1 > maxPin) maxPin = (uint8_t)(dataPin + inputs - 1);
    const uint wantBase = maxPin >= 32 ? 16u : 0u;
    if (pio_get_gpio_base(pio) != wantBase && pio_set_gpio_base(pio, wantBase) != PICO_OK) {
        printf("NES: pio%u gpio_base %u refused (block in use)\n", (unsigned)PIO_NUM(pio), wantBase);
        return false;
    }
#endif
    sm = pio_claim_unused_sm(pio, false);
    if (sm < 0)
        return false;
    if (!pio_can_add_program(pio, &nespad_program)) {
        pio_sm_unclaim(pio, sm);
        sm = -1;
        return false;
    }

    uint offset = pio_add_program(pio, &nespad_program);
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + NESPAD_WRAP_TARGET, offset + NESPAD_WRAP);
    sm_config_set_sideset(&c, 1, false, false);

    sm_config_set_sideset_pins(&c, clkPin);
    sm_config_set_in_pins(&c, dataPin);
    sm_config_set_set_pins(&c, latPin, 1);

    pio_gpio_init(pio, clkPin);
    pio_gpio_init(pio, latPin);
    for (uint8_t i = 0; i < inputs; i++) {
        pio_gpio_init(pio, dataPin + i);
        gpio_set_pulls(dataPin + i, true, false);   /* released (1) when unplugged */
    }
    /* 64-bit masks: pins above 31 (1 << 40 on an int is undefined) */
    const uint64_t out = ((uint64_t)1 << clkPin) | ((uint64_t)1 << latPin);
    uint64_t all = out;
    for (uint8_t i = 0; i < inputs; i++) all |= (uint64_t)1 << (dataPin + i);
    pio_sm_set_pindirs_with_mask64(pio, sm, out, all);

    /* Sixteen clocks; each IN samples both ports on two-controller boards. */
    sm_config_set_in_shift(&c, true, true, 16 * inputs);
    sm_config_set_clkdiv_int_frac(&c, cpu_khz / 1000, 0); /* 1 MHz */

    pio_sm_clear_fifos(pio, sm);
    if (pio_sm_init(pio, sm, offset, &c) != PICO_OK) {   /* the pins outside the block's window */
        pio_remove_program(pio, &nespad_program, offset);
        pio_sm_unclaim(pio, sm);
        sm = -1;
        return false;
    }
    pio_sm_set_enabled(pio, sm, true);

    read_pending = false;
    pad_initialized = true;
    return true;
}

/* clk_sys changed: back to the 1 MHz clock (nespad_begin took the boot clock's) */
void nespad_reclock(uint32_t cpu_khz)
{
    if (!pad_initialized || sm < 0) return;
    pio_sm_set_clkdiv_int_frac(pio, sm, cpu_khz / 1000, 0);
}

/* Trigger PIO read (non-blocking). Result ready in ~100µs via nespad_read_finish(). */
void nespad_read_start(void)
{
    if (!pad_initialized || sm < 0 || read_pending)
        return;
    /* Only one outstanding request, including after a caller's timeout. */
    if (pio_sm_is_tx_fifo_full(pio, sm)) return;
    read_pending = true;
    pio_sm_put(pio, sm, 0);
}

/* Wait for PIO read to complete and update nespad_state.
 * Call ~100µs+ after nespad_read_start(). If called later, returns instantly.
 * Uses timeout to avoid deadlock if PIO fails. */
void nespad_read_finish(void)
{
    if (!pad_initialized || sm < 0 || !read_pending)
        return;

    /* Wait up to ~500µs for PIO to push result (read takes ~100µs) */
    for (int i = 0; i < 5000 && pio_sm_is_rx_fifo_empty(pio, sm); i++)
        tight_loop_contents();
    if (pio_sm_is_rx_fifo_empty(pio, sm))
        return; /* timeout — keep previous state */

    uint32_t raw = pio_sm_get(pio, sm);
    read_pending = false;

    /* Right-shift autopush: the 16 (or 2 x 16 interleaved) bits in the top of
     * the word, the first bit lowest; 0 = pressed. */
    if (inputs == 2) {
        const uint32_t bits = ~raw;
        uint32_t a = 0, b = 0;
        for (unsigned i = 0; i < 12; ++i) {
            a |= ((bits >> (2 * i)) & 1u) << i;
            b |= ((bits >> (2 * i + 1)) & 1u) << i;
        }
        nespad_state = decode_buttons(a);
        nespad_state2 = decode_buttons(b);
    } else {
        nespad_state = decode_buttons(~(raw >> 16) & 0xFFFu);
        nespad_state2 = 0;
    }
}

/* The bits in the order the pad sends them (NES: A B Select Start Up Down Left
 * Right; SNES: B Y Select Start Up Down Left Right A X L R) -> DPAD_*: bit i is
 * 1 << 2i (DPAD_A the first, DPAD_RT the twelfth). */
static uint32_t decode_buttons(uint32_t bits) {
    uint32_t state = 0;
    for (unsigned i = 0; i < 12; ++i)
        if (bits & (1u << i)) state |= 1u << (2 * i);
    return state;
}

/* Convenience: trigger + block. Use start/finish for overlapped reads. */
/* The PIO has the result of the read nespad_read_start() began: then
 * nespad_read_finish() returns at once. */
bool nespad_read_ready(void)
{
    return pad_initialized && sm >= 0 && read_pending && !pio_sm_is_rx_fifo_empty(pio, sm);
}

void nespad_read(void)
{
    nespad_read_start();
    nespad_read_finish();
}
