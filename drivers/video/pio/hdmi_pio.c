/*
 * frank-quake2 — Quake II for RP2350
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * PIO HDMI output with audio (see hdmi_pio.h). From the frank-msx / pico-nes
 * driver (TMDS by table, no CPU per pixel) and the HDMI framing of
 * shuichitakano's PicoDVI (pico-infonesPlus): a data island in every
 * line's hsync, after its preamble; the active video after its preamble and
 * guard band.
 *
 * The output state machine sends 10 instructions a pixel (clk_sys / 2 at
 * 504 MHz: 25.2 MHz). It is fed by DMA channel "conv", 16 bytes (two
 * pixels) at a time, from the address the address state machine makes of
 * each 16-bit index of the line: 0x2000_0000 | index << 4, so an index can
 * name any 16 bytes of SRAM, SCRATCH_X and SCRATCH_Y included. The palette
 * (SCRATCH_X, rewritten from a staged copy at vblank) starts at index
 * pal_idx, the HDMI entries (SCRATCH_Y) 256 entries after it: control
 * symbols, the null islands and two slots the IRQ encodes packets into.
 *
 * DMA channel "line" sends the indices of a line in 4 blocks, loaded by
 * channel "ctrl" from the line's block list: the front porch with the data
 * preamble, the island, the rest of the blanking, the pixels (a row buffer
 * shared by the line pair, or one blank index repeated). The IRQ at the end
 * of the third block points "ctrl" at the next line's list and makes the one
 * after: its list, its island, its row.
 *
 * frank-sdk, the hi-res mode (hdmi_pio_set_hires): a line's own 640 pixels,
 * each a TMDS symbol balanced by itself (five ones in ten bits): a doubled
 * pixel balances against its complement, two different neighbours cannot.
 * Each channel is the nearest level such a symbol decodes to (bal_sym, 52
 * of 256 levels, 16..239). On RP2350 every one of the 256 colours: the IRQ
 * expands the line's 640 indices into its symbols (frank-kickstart's
 * hdmi_pio640), and the line's index list walks that buffer, 16 bytes an
 * index. On RP2040, which cannot afford the expansion, the first 16 colours:
 * the 256 palette entries are their pairs (index a << 4 | b).
 *
 * frank-sdk, the pairs mode (hdmi_pio_set_pairs, frank-dos's HDMI driver): a
 * line's own 320 indices, each two output pixels of any two colours the
 * firmware gave that entry (hdmi_pio_load_pairs). The two symbols of an entry
 * are chosen as a DC-balanced pair (balance_pair), values moved by the
 * fewest steps that make them so.
 */

#include "hdmi_pio.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "hstx_packet.h"
#include "frank/video.h"
#include "pico.h"
#include "../pio_video_compat.h"
#include "../hdmi_lane_order.h"

/* FRANK_VIDEO_PAIRS=1 (frank-dos): the pairs mode (hdmi_pio_set_pairs); off, its
 * 4 KB table and code are left out */
#ifndef FRANK_VIDEO_PAIRS
#define FRANK_VIDEO_PAIRS 0
#endif

#if !FRANK_TMDS_SIDESET
#error "hdmi_pio: explicit TMDS mapping requires six contiguous data pins; use HSTX or murm"
#endif

/* frank-sdk: the pins, lane order and PIO instance from the board
 * (boards/<id>.yaml video.hdmi, pio.video). Z0 wires the data lanes first, then
 * the clock, BGR, the pairs not inverted; the M2 layout clock first, RGB,
 * inverted. */
#define HDMI_PIO_BASE_PIN FRANK_VIDEO_HDMI_BASE
#define PIN_RGB_NOT_BGR FRANK_VIDEO_HDMI_RGB_NOT_BGR
#define PIN_INVERT_DIFFPAIRS FRANK_VIDEO_HDMI_INVERT_PAIRS
#define PIN_DATA FRANK_VIDEO_HDMI_DATA
#define PIN_CLK FRANK_VIDEO_HDMI_CLK

#define PIO_VIDEO PIO_INSTANCE(FRANK_PIO_VIDEO)
#define SM_VIDEO 0
#define SM_CONV 1
#define DMA_CTRL 0
#define DMA_LINE 1
#define DMA_CONV_CTRL 2
#define DMA_CONV 3

#define ACTIVE_LINES 480
#define TOTAL_LINES 525
#define HDMI_PIO_PIXEL_HZ 25200000u   /* clk_sys / 10 at 252, the PIO divider follows (psxv_start) */
#define HDMI_PIO_LINE_PIXELS 800u
#define VSYNC_FIRST 490 /* 490, 491 */
#define ROW_PIXELS 320  /* indices: each two output pixels */

/* the HDMI entries (index 256 + E_...) */
enum {
    E_BLANK = 0,     /* [vsync] */
    E_HSYNC = 2,     /* [vsync] */
    E_PRE_DATA = 4,  /* [vsync] the preamble to a data island */
    E_PRE_VIDEO = 6, /* the preamble to the active video */
    E_GUARD_VIDEO = 7,
    E_NULL = 8,      /* [vsync] 18 entries each */
    E_SLOT = 44,     /* [2] 18 entries each */
    E_COUNT = 80,
};
#define ISLAND_ENTRIES 18 /* 36 pixels: 2 guard, 32 packet, 2 guard */
/* the first palette entry's index; an HDMI entry's (hdmi_tab: 4 KB after) */
static uint16_t pal_idx;
#define IDX(e) (pal_idx + 256 + (e))
#define SRAM_INDEX(p) ((uint16_t)(((uintptr_t)(p) - SRAM_BASE) >> 4))

/* the two 4 KB banks, one after the other: one 64 KB window */
static uint32_t pal_tab[1024] __attribute__((section(".scratch_x.hdmi_pal"), aligned(4096)));
static uint32_t hdmi_tab[E_COUNT * 4] __attribute__((section(".scratch_y.hdmi_tab"), aligned(4096)));

typedef struct {
    const void *read;
    volatile void *write;
    uint32_t count;
    uint32_t ctrl;
} block_t;

/* the index lists (SRAM: read by DMA while the CPU works) */
static uint16_t head[2][8] __attribute__((section(".scratch_y.hdmi")));
static uint16_t isl_null[2][ISLAND_ENTRIES] __attribute__((section(".scratch_y.hdmi")));
static uint16_t isl_slot[2][ISLAND_ENTRIES] __attribute__((section(".scratch_y.hdmi")));
/* frank-sdk: DVI, nothing of HDMI's (murm386's HSTX driver, DnCraptor): the
 * island's place filled with the sync control symbol, its preamble and the
 * video's preamble and guard band with the blank one; the line's layout and
 * timing unchanged. For sinks that refuse HDMI packets; no sound then. Taken
 * at the start of the vertical blank, so a frame is one or the other. */
static uint16_t head_dvi[2][8] __attribute__((section(".scratch_y.hdmi")));
static uint16_t isl_dvi[2][ISLAND_ENTRIES] __attribute__((section(".scratch_y.hdmi")));
static uint16_t rest_active_dvi[54] __attribute__((section(".scratch_y.hdmi")));
/* DVI until asked for HDMI (frank_audio_init with the sound on HDMI, or
 * hdmi_pio_set_dvi(false)): every monitor shows it, DVI ones too */
static volatile bool dvi_only = true;
static bool dvi_now = true;
static uint16_t rest_active[54] __attribute__((section(".scratch_y.hdmi")));
static uint16_t rest_blank[2][54] __attribute__((section(".scratch_y.hdmi")));
static uint16_t blank_px[2] __attribute__((section(".scratch_y.hdmi")));
static uint16_t rows[2][ROW_PIXELS] __attribute__((section(".scratch_y.hdmi"), aligned(4)));
static block_t blocks[2][4] __attribute__((section(".scratch_y.hdmi"), aligned(16)));

static uint32_t ctrl_quiet, ctrl_irq; /* "line" ctrl words: incrementing reads */
static uint32_t ctrl_quiet_fixed;     /* the same, the read address fixed */

/* the palette staged by core 0, copied in at the next vblank */
static uint64_t stage[256];
static volatile int stage_pending;
/* the hi-res mode: the first 16 colours in balanced symbols; the rows (a line
 * is made two ahead of the one being sent: four buffers) */
static bool hires;
static bool pairs;
static uint64_t stage_hi[16];
#if FRANK_VIDEO_PAIRS
/* the pairs mode: an entry's two pixels, staged by the firmware */
static uint64_t stage_pr[256][2];
#endif
static uint16_t bal_sym[256]; /* 8-bit level -> the nearest DC-balanced data symbol */
static uint16_t hi_rows[4][ROW_PIXELS] __attribute__((aligned(4)));

/* RP2350: the hi-res mode in all 256 colours (see the top). Its memory comes
 * from the SRAM heap at the first switch to it: a firmware that stays at
 * 320x240 keeps the 24 KB. */
#ifndef FRANK_VIDEO_HIRES_FULL
#define FRANK_VIDEO_HIRES_FULL (!PICO_RP2040)
#endif
#if FRANK_VIDEO_HIRES_FULL
#define HIRES_W (2 * ROW_PIXELS)
typedef struct {
    uint64_t sym[4][HIRES_W];        /* a line's symbols (16-byte aligned: an index each two) */
    uint16_t ramp[4][ROW_PIXELS];    /* the index lists that send them */
    uint64_t pal[256];               /* each colour's balanced symbol, as shown */
    uint64_t stage[256];             /* ... as staged, taken at the next vblank */
    uint64_t black;
} hires_full_t;
static hires_full_t *hf;
static uint8_t last_rgb[256][3];     /* the palette last loaded: hf->stage is made of it */
static void fill_line(uint64_t *dst, uint64_t v);
#endif

static hdmi_pio_row_cb_t row_cb;
static psxv_vsync_cb_t vsync_cb;
static hdmi_pio_audio_source_t audio_source;

volatile uint32_t psxv_frame_count;
volatile uint32_t psxv_irq_us, psxv_irq_max_us, psxv_resyncs;
#if PICO_RP2040
volatile uint32_t psxv_fifo_stalls;
#endif

/* serialized lane symbols (see ser_lane): TERC4 by nibble, a lane each */
static uint64_t terc_lane[3][16];
static uint64_t guard12; /* the data island guard band on lanes 1 and 2 */

/* packets sent from the IRQ, made at init */
static hstx_packet_t pkt_acr, pkt_avi, pkt_aif;
static uint32_t audio_accum, audio_step; /* samples a line, 16.16: 735 a frame at 44.1 kHz */
static uint32_t audio_packets;           /* mod 48: the B flag */
static uint32_t audio_prev;
static uint32_t audio_cs;                /* IEC 60958 bits 24-27: the rate */
/* hdmi_pio_set_audio_rate's packets, taken at the next blanking (prepare_line) */
static hstx_packet_t pkt_acr_next, pkt_aif_next;
static uint32_t audio_step_next, audio_cs_next;
static volatile bool audio_rate_pending;
static void take_audio_rate(void);

extern uint8_t hstx_bch_table[256]; /* hstx_packet.c, in SRAM */

static const uint16_t tmds_table[256] = {
    0x100, 0x1ff, 0x1fe, 0x101, 0x1fc, 0x103, 0x102, 0x1fd, 0x1f8, 0x107, 0x106, 0x1f9, 0x104, 0x1fb, 0x1fa, 0x105,
    0x1f0, 0x10f, 0x10e, 0x1f1, 0x10c, 0x1f3, 0x1f2, 0x10d, 0x108, 0x1f7, 0x1f6, 0x109, 0x1f4, 0x10b, 0x2a0, 0x25f,
    0x1e0, 0x11f, 0x11e, 0x1e1, 0x11c, 0x1e3, 0x1e2, 0x11d, 0x118, 0x1e7, 0x1e6, 0x119, 0x1e4, 0x11b, 0x2b0, 0x24f,
    0x110, 0x1ef, 0x1ee, 0x111, 0x1ec, 0x113, 0x2b8, 0x247, 0x1e8, 0x117, 0x2bc, 0x243, 0x2be, 0x241, 0x240, 0x2bf,
    0x1c0, 0x13f, 0x13e, 0x1c1, 0x13c, 0x1c3, 0x1c2, 0x13d, 0x138, 0x1c7, 0x1c6, 0x139, 0x1c4, 0x13b, 0x290, 0x26f,
    0x130, 0x1cf, 0x1ce, 0x131, 0x1cc, 0x133, 0x298, 0x267, 0x1c8, 0x137, 0x29c, 0x263, 0x29e, 0x261, 0x260, 0x29f,
    0x120, 0x1df, 0x1de, 0x121, 0x1dc, 0x123, 0x288, 0x277, 0x1d8, 0x127, 0x28c, 0x273, 0x28e, 0x271, 0x270, 0x28f,
    0x1d0, 0x12f, 0x284, 0x27b, 0x286, 0x279, 0x278, 0x287, 0x282, 0x27d, 0x27c, 0x283, 0x27e, 0x281, 0x280, 0x27f,
    0x180, 0x17f, 0x17e, 0x181, 0x17c, 0x183, 0x182, 0x17d, 0x178, 0x187, 0x186, 0x179, 0x184, 0x17b, 0x2d0, 0x22f,
    0x170, 0x18f, 0x18e, 0x171, 0x18c, 0x173, 0x2d8, 0x227, 0x188, 0x177, 0x2dc, 0x223, 0x2de, 0x221, 0x220, 0x2df,
    0x160, 0x19f, 0x19e, 0x161, 0x19c, 0x163, 0x2c8, 0x237, 0x198, 0x167, 0x2cc, 0x233, 0x2ce, 0x231, 0x230, 0x2cf,
    0x190, 0x16f, 0x2c4, 0x23b, 0x2c6, 0x239, 0x238, 0x2c7, 0x2c2, 0x23d, 0x23c, 0x2c3, 0x23e, 0x2c1, 0x2c0, 0x23f,
    0x140, 0x1bf, 0x1be, 0x141, 0x1bc, 0x143, 0x2e8, 0x217, 0x1b8, 0x147, 0x2ec, 0x213, 0x2ee, 0x211, 0x210, 0x2ef,
    0x1b0, 0x14f, 0x2e4, 0x21b, 0x2e6, 0x219, 0x218, 0x2e7, 0x2e2, 0x21d, 0x21c, 0x2e3, 0x21e, 0x2e1, 0x2e0, 0x21f,
    0x1a0, 0x15f, 0x2f4, 0x20b, 0x2f6, 0x209, 0x208, 0x2f7, 0x2f2, 0x20d, 0x20c, 0x2f3, 0x20e, 0x2f1, 0x2f0, 0x20f,
    0x2fa, 0x205, 0x204, 0x2fb, 0x206, 0x2f9, 0x2f8, 0x207, 0x202, 0x2fd, 0x2fc, 0x203, 0x2fe, 0x201, 0x200, 0x2ff,
};

/* TERC4 (data islands) and the control symbols by CTL bits (c1 << 1 | c0),
 * bit 0 sent first, as in hstx_packet.c and PicoDVI */
static const uint16_t terc4[16] = {0x29c, 0x263, 0x2e4, 0x2e2, 0x171, 0x11e, 0x18e, 0x13c,
                                   0x2cc, 0x139, 0x19c, 0x2c6, 0x28e, 0x271, 0x163, 0x2c3};
static const uint16_t ctl_sym[4] = {0x354, 0x0ab, 0x154, 0x2ab};
#define GUARD_DATA 0x133 /* lanes 1, 2 of a data island guard band */
#define GUARD_VIDEO_0 0x2cc
#define GUARD_VIDEO_1 0x133

/* One lane's 10-bit symbol as the output program shifts it: 10 steps of 6
 * bits (a 2-bit pair a lane, the second half of the word 2 bits on). Lane 0
 * is TMDS channel 0 (blue, the syncs), 1 green, 2 red. */
static uint64_t ser_lane(uint16_t sym, int lane) {
#if FRANK_VIDEO_HDMI_HAS_PAIRS
    return frank_tmds_ser_lane(sym, (unsigned)lane);
#else
    int shift = lane == 1 ? 2 : (lane == 0) == (PIN_RGB_NOT_BGR != 0) ? 0 : 4;
    uint64_t out = 0;
    for (int i = 0; i < 10; i++) {
        out <<= 6;
        if (i == 5) out <<= 2;
        uint32_t b = (sym >> (9 - i)) & 1;
        b |= (b ^ 1) << 1;
        if (PIN_INVERT_DIFFPAIRS) b ^= 3;
        out |= (uint64_t)b << shift;
    }
    return out;
#endif
}

static uint64_t ser3(uint16_t l0, uint16_t l1, uint16_t l2) {
    return ser_lane(l0, 0) | ser_lane(l1, 1) | ser_lane(l2, 2);
}

static inline uint64_t *entry(int e) {
    return (uint64_t *)&hdmi_tab[e * 4];
}

static void set_hdmi_entry(int e, uint64_t v) {
    entry(e)[0] = v;
    entry(e)[1] = v;
}

/* a palette colour: the TMDS symbol, then its complement (DC balance) */
static inline void set_pal_entry(int i, uint64_t v) {
    uint64_t *c = (uint64_t *)&pal_tab[i * 4];
    c[0] = v;
    c[1] = v ^ 0x0003ffffffffffffull;
}

/* A data island into entries e..e+17, from a packet: lane 0 carries the
 * header and the syncs (hv: VSYNC << 1 | HSYNC levels), lanes 1 and 2 the
 * subpackets (laid out as hstx_packet.c does for the HSTX). */
static void __not_in_flash_func(encode_island)(int e, const hstx_packet_t *p, uint32_t hv) {
    uint64_t *d = entry(e);
    uint64_t g = terc_lane[0][0xc | hv] | guard12;
    d[0] = g;
    d[1] = g;
    d[34] = g;
    d[35] = g;
    for (int j = 0; j < 8; j++) {
        uint32_t v = p->subpacket[0][j] | p->subpacket[1][j] << 8 | p->subpacket[2][j] << 16 |
                     (uint32_t)p->subpacket[3][j] << 24;
        uint32_t x = (v ^ (v >> 7)) & 0x00aa00aa;
        v = v ^ x ^ (x << 7);
        x = (v ^ (v >> 14)) & 0x0000cccc;
        v = v ^ x ^ (x << 14);
        for (int k = 0; k < 4; k++) {
            int i = j * 4 + k;                   /* the packet's pixel */
            int sh = (k & 1) * 16 + (k >> 1) * 4; /* lane 1: 0, 16, 4, 20; lane 2: 8 more */
            uint32_t bit = (p->header[i >> 3] >> (i & 7)) & 1;
            uint32_t n0 = bit << 2 | hv | (i ? 8 : 0);
            d[2 + i] = terc_lane[0][n0] | terc_lane[1][(v >> sh) & 0xf] | terc_lane[2][(v >> (sh + 8)) & 0xf];
        }
    }
}

static inline uint32_t parity8(uint32_t v) {
    v ^= v >> 4;
    return (0x6996u >> (v & 0xf)) & 1;
}

/* the next audio packet: 4 samples interpolated up to the source's frame */
static void __not_in_flash_func(make_audio_packet)(hstx_packet_t *p) {
    uint32_t cur = audio_source();
    int pl = (int16_t)audio_prev, pr = (int16_t)(audio_prev >> 16);
    int dl = (int16_t)cur - pl, dr = (int16_t)(cur >> 16) - pr;
    audio_prev = cur;
    p->header[0] = 0x02;
    p->header[1] = 0x0f;
    p->header[2] = audio_packets == 0 ? 0x10 : 0; /* B: a new 192-sample block */
    /* the C bits: the channel status, a bit a frame of the 192-frame block
     * (frames 4p..4p+3 here): 2 no copyright asserted, 24-27 the rate,
     * 33 16-bit words (frank_video.c's LUT and HSTX send the same) */
    const uint32_t cs = audio_packets == 0 ? 1u << 2 : audio_packets == 6 ? audio_cs : audio_packets == 8 ? 1u << 1 : 0;
    if (++audio_packets == 48) audio_packets = 0;
    uint8_t v = hstx_bch_table[p->header[0]];
    v = hstx_bch_table[p->header[1] ^ v];
    p->header[3] = hstx_bch_table[p->header[2] ^ v];
    for (int k = 0; k < 4; k++) {
        uint8_t *d = p->subpacket[k];
        int l = pl + dl * (k + 1) / 4, r = pr + dr * (k + 1) / 4;
        d[0] = 0;
        d[1] = (uint8_t)l;
        d[2] = (uint8_t)(l >> 8);
        d[3] = 0;
        d[4] = (uint8_t)r;
        d[5] = (uint8_t)(r >> 8);
        d[6] = (uint8_t)((parity8(d[1] ^ d[2]) << 3 | parity8(d[4] ^ d[5]) << 7) ^ (cs >> k & 1 ? 0xCCu : 0u));
        uint8_t b = hstx_bch_table[0];
        for (int i = 1; i < 7; i++) b = hstx_bch_table[d[i] ^ b];
        d[7] = b;
    }
}

/* the 8-bit value a data symbol carries (DVI 1.0, 3.3.3: the decoder) */
static uint32_t tmds_decode(uint32_t sym) {
    uint32_t q = sym & 0xff, d;
    if (sym & 0x200) q ^= 0xff;
    d = q & 1;
    for (int i = 1; i < 8; i++) {
        uint32_t b = ((q >> i) ^ (q >> (i - 1))) & 1;
        if (!(sym & 0x100)) b ^= 1;
        d |= b << i;
    }
    return d;
}

/* every 8-bit level to the nearest one the TMDS encoder (DVI 1.0, 3.3.3) sends
 * DC-neutral: those whose transition-minimised byte has four ones, sent with
 * bit 9 = !bit 8. Only real encoder output: a receiver can take other codes
 * with five ones (many transitions) for control tokens and lose its word
 * alignment (no picture at all, seen on the Z0). */
static void make_balanced(void) {
    uint16_t best[256];
    int have[256];
    for (int v = 0; v < 256; v++) have[v] = 0;
    for (uint32_t d = 0; d < 256; d++) {
        int n1 = __builtin_popcount(d);
        bool xnor = n1 > 4 || (n1 == 4 && !(d & 1));
        uint32_t q = d & 1;
        for (int i = 1; i < 8; i++) {
            uint32_t b = ((q >> (i - 1)) ^ (d >> i)) & 1;
            if (xnor) b ^= 1;
            q |= b << i;
        }
        if (__builtin_popcount(q) != 4) continue;
        uint32_t sym = xnor ? (q ^ 0xff) | 0x200 : q | 0x100;   /* bit 8 = !xnor, bit 9 = its opposite */
        best[d] = (uint16_t)sym, have[d] = 1;
    }
    for (int v = 0; v < 256; v++) {
        int d = 0;
        while (!(v - d >= 0 && have[v - d]) && !(v + d < 256 && have[v + d])) d++;
        bal_sym[v] = v - d >= 0 && have[v - d] ? best[v - d] : best[v + d];
    }
}

#if FRANK_VIDEO_PAIRS
/* the pairs mode's table: the staged entries as they are */
static void __not_in_flash_func(set_pr)(void) {
    for (int i = 0; i < 256; i++) {
        uint64_t *c = (uint64_t *)&pal_tab[i * 4];
        c[0] = stage_pr[i][0];
        c[1] = stage_pr[i][1];
    }
}
#endif

/* the hi-res palette: entry a << 4 | b, the two pixels side by side */
static void __not_in_flash_func(set_pairs)(void) {
    for (int i = 0; i < 256; i++) {
        uint64_t *c = (uint64_t *)&pal_tab[i * 4];
        c[0] = stage_hi[i >> 4];
        c[1] = stage_hi[i & 15];
    }
}

/* before the start: at once; once the output runs, at the next vblank, with
 * the palette table remade for the mode (pairs of the first 16, or all 256)
 * from what was loaded last: a text screen and a 320x240 game in one run */
static volatile bool running;
static volatile int hires_want = -1;   /* 0 320x240, 1 hi-res, 2 pairs */
#if FRANK_VIDEO_HIRES_FULL
static void make_stage_full(void) {
    for (int i = 0; i < 256; i++)
        hf->stage[i] = ser3(bal_sym[last_rgb[i][2]], bal_sym[last_rgb[i][1]], bal_sym[last_rgb[i][0]]);
}

/* the mode's memory: the SRAM heap's, unless the firmware lends a region of
 * its own (frank_video_hires_memory, frank/video.h) */
__attribute__((weak)) void *frank_video_hires_memory(size_t n) {
    extern void *frank_sram_malloc(size_t n);
    return frank_sram_malloc(n);
}

/* the mode's memory, taken once, set up each time the mode is turned on (a
 * lent region is the firmware's again while the mode is off); false: none */
static bool hires_full_alloc(void) {
    if (!hf) {
        uint8_t *m = frank_video_hires_memory(sizeof(hires_full_t) + 15);
        if (!m) return false;
        hf = (hires_full_t *)(((uintptr_t)m + 15) & ~(uintptr_t)15);
    }
    hf->black = ser3(bal_sym[0], bal_sym[0], bal_sym[0]);
    for (int k = 0; k < 4; k++) {
        fill_line(hf->sym[k], hf->black);
        for (int i = 0; i < ROW_PIXELS; i++) hf->ramp[k][i] = (uint16_t)(SRAM_INDEX(hf->sym[k]) + i);
    }
    make_stage_full();
    for (int i = 0; i < 256; i++) hf->pal[i] = hf->stage[i];
    return true;
}
#endif

static void set_mode_want(int m) {
#if FRANK_VIDEO_HIRES_FULL
    if (m == 1) {
        while (running && stage_pending) tight_loop_contents();
        make_stage_full();   /* the palette as loaded, for the mode */
        if (!running)
            for (int i = 0; i < 256; i++) hf->pal[i] = hf->stage[i];
    }
#endif
    if (!running) {
        hires = m == 1;
        pairs = m == 2;
        return;
    }
    hires_want = m;
    while (hires_want >= 0) tight_loop_contents();   /* (a frame at most) */
}
bool hdmi_pio_set_hires(bool on) {
#if FRANK_VIDEO_HIRES_FULL
    if (on && !hires_full_alloc()) return false;
#endif
    set_mode_want(on ? 1 : 0);
    return true;
}
#if FRANK_VIDEO_PAIRS
void hdmi_pio_set_pairs(bool on) { set_mode_want(on ? 2 : 0); }
#endif

/* 640 8-bit pixels to 320 indices of pairs (the first 16 colours: RP2040) */
static void __not_in_flash_func(convert_row_hires)(uint16_t *dst, const uint8_t *src) {
    const uint32_t base = pal_idx;   /* a multiple of 256: OR adds it */
#if PICO_RP2040
    /* ARMv6-M faults on unaligned word loads. Keep the fast aligned path. */
    if ((uintptr_t)src & 3u) {
        for (int i = 0; i < ROW_PIXELS; i++)
            dst[i] = (uint16_t)(base | ((src[2 * i] & 15u) << 4) | (src[2 * i + 1] & 15u));
        return;
    }
#endif
    const uint32_t *s = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)dst;
    const uint32_t b2 = base | base << 16;
    for (int i = 0; i < ROW_PIXELS / 2; i++) {
        uint32_t w = s[i];
        d[i] = b2 | ((w & 0xf) << 4 | (w >> 8 & 0xf)) | ((w >> 16 & 0xf) << 4 | (w >> 24 & 0xf)) << 16;
    }
}

/* 8-bit pixels to 16-bit indices */
static void __not_in_flash_func(convert_row)(uint16_t *dst, const uint8_t *src) {
    const uint32_t base = pal_idx;   /* a multiple of 256: OR adds it */
#if PICO_RP2040
    if ((uintptr_t)src & 3u) {
        for (int i = 0; i < ROW_PIXELS; i++) dst[i] = (uint16_t)(base | src[i]);
        return;
    }
#endif
    const uint32_t *s = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)dst;
    const uint32_t b2 = base | base << 16;
    for (int i = 0; i < ROW_PIXELS / 4; i++) {
        uint32_t w = s[i];
        d[2 * i] = b2 | (w & 0xff) | (w & 0xff00) << 8;
        d[2 * i + 1] = b2 | (w >> 16 & 0xff) | (w >> 24) << 16;
    }
}

#if FRANK_VIDEO_HIRES_FULL
/* 640 indices to their symbols (frank-kickstart's hdmi_pio640): four pixels a
 * pass, four LDRDs from the palette and one STM of the eight words, in
 * integer registers (no FPU state in the IRQ). About 8 us a line at 504 MHz. */
static void __not_in_flash_func(expand_line)(uint64_t *dst, const uint8_t *src, const uint64_t *p) {
    const uint32_t *s = (const uint32_t *)src;
    const uint32_t *end = s + HIRES_W / 4;
    __asm volatile(
        "1:\n"
        "ldr    r3, [%[s]], #4\n"
        "uxtb   r6, r3\n"
        "ubfx   r8, r3, #8, #8\n"
        "ubfx   r10, r3, #16, #8\n"
        "lsr    r12, r3, #24\n"
        "add    r6, %[p], r6, lsl #3\n"
        "add    r8, %[p], r8, lsl #3\n"
        "add    r10, %[p], r10, lsl #3\n"
        "add    r12, %[p], r12, lsl #3\n"
        "ldrd   r6, r7, [r6]\n"
        "ldrd   r8, r9, [r8]\n"
        "ldrd   r10, r11, [r10]\n"
        "ldrd   r12, lr, [r12]\n"
        "stmia  %[d]!, {r6-r12, lr}\n"
        "cmp    %[s], %[e]\n"
        "bne    1b\n"
        : [s] "+r"(s), [d] "+r"(dst)
        : [p] "r"(p), [e] "r"(end)
        : "r3", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "lr", "cc", "memory");
}

static void __not_in_flash_func(fill_line)(uint64_t *dst, uint64_t v) {
    volatile uint32_t *d = (volatile uint32_t *)dst;   /* (not memset: it is in flash) */
    for (int i = 0; i < HIRES_W; i++) d[2 * i] = (uint32_t)v, d[2 * i + 1] = (uint32_t)(v >> 32);
}
#endif

static inline void set_block(block_t *b, const void *read, uint32_t count, uint32_t ctrl) {
    b->read = read;
    b->write = &PIO_VIDEO->txf[SM_CONV];
    b->count = count;
    b->ctrl = ctrl;
}

/* the block list, island and row of a line, into slot (the lines' parity
 * would not do: 525 a frame) */
static void __not_in_flash_func(prepare_line)(uint32_t line, uint32_t slot) {
    block_t *b = blocks[slot];
    int blank = line >= ACTIVE_LINES;
    int vs = line >= VSYNC_FIRST && line < VSYNC_FIRST + 2;
    uint32_t hv = vs ? 0 : 2; /* in the island: HSYNC asserted (low) */
    if (line == ACTIVE_LINES) {
        dvi_now = dvi_only;
        if (audio_rate_pending) take_audio_rate();   /* ahead of the AVI / AIF lines: a frame's packets of one rate */
    }

    /* the packet, if any: the info frames and the clock regeneration on
     * some blanking lines, audio as due */
    audio_accum += audio_step;
    const hstx_packet_t *pkt = NULL;
    hstx_packet_t audio;
    if (dvi_now)
        pkt = NULL;
    else if (blank && !vs && line == ACTIVE_LINES + 1)
        pkt = &pkt_avi;
    else if (blank && !vs && line == ACTIVE_LINES + 3)
        pkt = &pkt_aif;
    else if (blank && !vs && (line & 3) == 0)
        pkt = &pkt_acr;
    else if (audio_source && audio_accum >= 4u << 16) {
        audio_accum -= 4u << 16;
        make_audio_packet(&audio);
        pkt = &audio;
    }
    if (audio_accum > 8u << 16) audio_accum = 8u << 16; /* never a burst */

    set_block(&b[0], dvi_now ? head_dvi[vs] : head[vs], 8, ctrl_quiet);
    if (pkt) {
        encode_island(E_SLOT + slot * ISLAND_ENTRIES, pkt, hv);
        set_block(&b[1], isl_slot[slot], ISLAND_ENTRIES, ctrl_quiet);
    } else {
        set_block(&b[1], dvi_now ? isl_dvi[vs] : isl_null[vs], ISLAND_ENTRIES, ctrl_quiet);
    }
    if (!blank && (hires || pairs)) {
        uint16_t *row = hi_rows[line & 3];
        const uint8_t *src = row_cb ? row_cb(line) : NULL;
#if FRANK_VIDEO_HIRES_FULL
        if (hires) {   /* the line's symbols, sent through their fixed index list */
            row = hf->ramp[line & 3];
            if (src)
                expand_line(hf->sym[line & 3], src, hf->pal);
            else
                fill_line(hf->sym[line & 3], hf->black);
        } else
#endif
        if (src && pairs)
            convert_row(row, src);
        else if (src)
            convert_row_hires(row, src);
        else
            for (int i = 0; i < ROW_PIXELS; i++) row[i] = pal_idx;
        set_block(&b[2], dvi_now ? rest_active_dvi : rest_active, 54, ctrl_irq);
        set_block(&b[3], row, ROW_PIXELS, ctrl_quiet);
    } else if (!blank) {
        uint16_t *row = rows[(line >> 1) & 1];
        if (!(line & 1)) {
            const uint8_t *src = row_cb ? row_cb(line >> 1) : NULL;
            if (src)
                convert_row(row, src);
            else
                for (int i = 0; i < ROW_PIXELS; i++) row[i] = pal_idx;
        }
        set_block(&b[2], dvi_now ? rest_active_dvi : rest_active, 54, ctrl_irq);
        set_block(&b[3], row, ROW_PIXELS, ctrl_quiet);
    } else {
        set_block(&b[2], rest_blank[vs], 54, ctrl_irq);
        set_block(&b[3], &blank_px[vs], ROW_PIXELS, ctrl_quiet_fixed);
    }
}

static void __not_in_flash_func(dma_irq)(void) {
    static uint32_t line, slot; /* being sent */
    uint32_t t0 = timer_hw->timerawl;
    dma_hw->ints0 = 1u << DMA_LINE;
#if PICO_RP2040
    const uint32_t stall = 1u << (PIO_FDEBUG_TXSTALL_LSB + SM_VIDEO);
    if (PIO_VIDEO->fdebug & stall) {
        PIO_VIDEO->fdebug = stall;
        if (psxv_frame_count) psxv_fifo_stalls++; /* ignore initial pipeline fill */
    }
#endif
    uint32_t next = line + 1 == TOTAL_LINES ? 0 : line + 1;
    dma_channel_set_read_addr(DMA_CTRL, blocks[slot ^ 1], false);
    uint32_t after = next + 1 == TOTAL_LINES ? 0 : next + 1;
    if (line == ACTIVE_LINES + 1) {
        psxv_frame_count++;
        if (hires_want >= 0) { /* a mode change (hdmi_pio_set_hires): its palette table with it */
            hires = hires_want == 1;
            pairs = hires_want == 2;
            hires_want = -1;
            stage_pending = 1;
        }
        if (stage_pending) { /* the palette staged by core 0 */
#if FRANK_VIDEO_PAIRS
            if (pairs)
                set_pr();
            else
#endif
            if (hires) {
#if FRANK_VIDEO_HIRES_FULL
                volatile uint32_t *d = (volatile uint32_t *)hf->pal;   /* word copies in the IRQ */
                const uint32_t *src = (const uint32_t *)hf->stage;
                for (int i = 0; i < 512; i++) d[i] = src[i];
#else
                set_pairs();
#endif
            } else
                for (int i = 0; i < 256; i++) set_pal_entry(i, stage[i]);
            stage_pending = 0;
        }
        if (vsync_cb) vsync_cb();
    }
    prepare_line(after, slot); /* this line's slot: all loaded */
    line = next;
    slot ^= 1;
    uint32_t dt = timer_hw->timerawl - t0;
    psxv_irq_us += dt;
    if (dt > psxv_irq_max_us) psxv_irq_max_us = dt;
}

void hdmi_pio_set_row_callback(hdmi_pio_row_cb_t cb) {
    row_cb = cb;
}

void psxv_set_vsync_callback(psxv_vsync_cb_t cb) {
    vsync_cb = cb;
}

void hdmi_pio_set_audio_source(hdmi_pio_audio_source_t source) {
    audio_prev = 0;
    audio_packets = 0;
    __dmb();
    audio_source = source;
}

void hdmi_pio_load_palette(const uint8_t *rgb, int stride) {
    while (stage_pending) tight_loop_contents();
    for (int i = 0; i < 256; i++) {
        const uint8_t *c = rgb + i * stride;
        stage[i] = ser3(tmds_table[c[2]], tmds_table[c[1]], tmds_table[c[0]]);
        if (i < 16) stage_hi[i] = ser3(bal_sym[c[2]], bal_sym[c[1]], bal_sym[c[0]]);
#if FRANK_VIDEO_HIRES_FULL
        last_rgb[i][0] = c[0], last_rgb[i][1] = c[1], last_rgb[i][2] = c[2];
#endif
    }
#if FRANK_VIDEO_HIRES_FULL
    if (hf && (hires || hires_want == 1)) make_stage_full();
#endif
}

#if FRANK_VIDEO_PAIRS
/* ---- the pairs mode's entries (frank-dos's HDMI driver) ---- */

/* TMDS symbols as the PicoDVI table has them: bit 8 set for XOR, bit 9 for
 * XNOR. Sent with its data bits (0-7) flipped the symbol is the DC
 * complement; receivers take both. */
static uint16_t tmds_encode(uint8_t d8) {
    int s1 = __builtin_popcount(d8);
    uint32_t xnor = s1 > 4 || (s1 == 4 && !(d8 & 1));
    uint16_t q = d8 & 1;
    for (int i = 1; i < 8; i++)
        q |= (((q >> (i - 1)) ^ (d8 >> i) ^ xnor) & 1) << i;
    return q | (xnor ? 1u << 9 : 1u << 8);
}

/* ones minus zeros of a 10-bit symbol */
static inline int disparity(uint16_t sym) {
    return 2 * __builtin_popcount(sym & 0x3ff) - 10;
}

/* the value nearest to v whose symbol has a disparity of size 2k, by k
 * (0..4): made once at first use from the encoder */
static uint8_t near_val[256][5];
static bool near_made;
static void make_near(void) {
    static uint8_t have[5][256];   /* (static: 1.3 KB is too much for a small stack) */
    for (int k = 0; k < 5; k++)
        for (int v = 0; v < 256; v++) have[k][v] = 0;
    for (int v = 0; v < 256; v++) {
        int d = disparity(tmds_encode((uint8_t)v));
        have[(d < 0 ? -d : d) / 2][v] = 1;
    }
    for (int k = 0; k < 5; k++)
        for (int v = 0; v < 256; v++) {
            int d = 0;
            while (!(v - d >= 0 && have[k][v - d]) && !(v + d < 256 && have[k][v + d]) && d < 256) d++;
            near_val[v][k] = (uint8_t)(v - d >= 0 && have[k][v - d] ? v - d : v + d < 256 ? v + d : v);
        }
    near_made = true;
}

static inline int near_dist(int v, int k) {
    int x = near_val[v][k];
    return x > v ? x - v : v - x;
}

/* Two pixels of a lane as an exactly DC-balanced pair. A colour against
 * itself is the symbol and its complement; two values balance only when
 * their symbols' disparities are equal in size: where they are not, the
 * values move by the fewest steps that make them so. */
static void balance_pair(uint8_t va, uint8_t vb, uint16_t *a, uint16_t *b) {
    uint16_t sa = tmds_encode(va);
    if (va == vb) {
        *a = sa;
        *b = sa ^ 0xff;
        return;
    }
    int best = 0;
    for (int k = 1; k < 5; k++)
        if (near_dist(va, k) + near_dist(vb, k) < near_dist(va, best) + near_dist(vb, best))
            best = k;
    sa = tmds_encode(near_val[va][best]);
    uint16_t sb = tmds_encode(near_val[vb][best]);
    if (disparity(sa) + disparity(sb) != 0)
        sb ^= 0xff; /* -d(s) == d(s ^ 0xff) */
    *a = sa;
    *b = sb;
}

void hdmi_pio_load_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride) {
    /* never waits (see frank_video_set_pairs): a newer table replaces a pending one */
    stage_pending = 0;
    if (!near_made) make_near();
    for (int i = 0; i < 256; i++) {
        const uint8_t *a = rgb_a + i * stride, *b = rgb_b + i * stride;
        uint16_t ra, rb, ga, gb, ba, bb;
        balance_pair(a[0], b[0], &ra, &rb);
        balance_pair(a[1], b[1], &ga, &gb);
        balance_pair(a[2], b[2], &ba, &bb);
        stage_pr[i][0] = ser3(ba, ga, ra);
        stage_pr[i][1] = ser3(bb, gb, rb);
    }
}
#endif

void hdmi_pio_show_palette(void) {
    __dmb();
    stage_pending = 1;
}

int hdmi_pio_palette_pending(void) {
    return stage_pending;
}

static void pio_set_x(PIO pio, uint sm, uint32_t v) {
    for (int i = 0; i < 8; i++) { /* right shifts: the low nibble first */
        pio_sm_exec(pio, sm, pio_encode_set(pio_x, (v >> (i * 4)) & 0xf));
        pio_sm_exec(pio, sm, pio_encode_in(pio_x, 4));
    }
    pio_sm_exec(pio, sm, pio_encode_mov(pio_x, pio_isr));
}

static void fill16(uint16_t *p, uint16_t v, int n) {
    while (n--) *p++ = v;
}

static void make_tables(void) {
    for (int lane = 0; lane < 3; lane++)
        for (int n = 0; n < 16; n++) terc_lane[lane][n] = ser_lane(terc4[n], lane);
    guard12 = ser_lane(GUARD_DATA, 1) | ser_lane(GUARD_DATA, 2);

    make_balanced();
    for (int i = 0; i < 16; i++) stage_hi[i] = ser3(bal_sym[0], bal_sym[0], bal_sym[0]);
    for (int i = 0; i < 256; i++) stage[i] = ser3(tmds_table[0], tmds_table[0], tmds_table[0]);   /* (black: a switch to 320x240 before any palette) */
    if (hires)
        set_pairs();
    else
        for (int i = 0; i < 256; i++) set_pal_entry(i, ser3(tmds_table[0], tmds_table[0], tmds_table[0]));
    for (int vs = 0; vs < 2; vs++) {
        uint32_t v = vs ? 0 : 2; /* VSYNC level (low when asserted) */
        set_hdmi_entry(E_BLANK + vs, ser3(ctl_sym[v | 1], ctl_sym[0], ctl_sym[0]));
        set_hdmi_entry(E_HSYNC + vs, ser3(ctl_sym[v], ctl_sym[0], ctl_sym[0]));
        set_hdmi_entry(E_PRE_DATA + vs, ser3(ctl_sym[v | 1], ctl_sym[1], ctl_sym[1]));
        hstx_packet_t null;
        hstx_packet_set_null(&null);
        encode_island(E_NULL + vs * ISLAND_ENTRIES, &null, v);
    }
    set_hdmi_entry(E_PRE_VIDEO, ser3(ctl_sym[3], ctl_sym[1], ctl_sym[0]));
    set_hdmi_entry(E_GUARD_VIDEO, ser3(GUARD_VIDEO_0, GUARD_VIDEO_1, GUARD_VIDEO_0));

    for (int vs = 0; vs < 2; vs++) {
        fill16(head[vs], IDX(E_BLANK + vs), 4);
        fill16(head[vs] + 4, IDX(E_PRE_DATA + vs), 4);
        fill16(head_dvi[vs], IDX(E_BLANK + vs), 8);
        for (int k = 0; k < ISLAND_ENTRIES; k++) isl_null[vs][k] = IDX(E_NULL + vs * ISLAND_ENTRIES + k);
        for (int k = 0; k < ISLAND_ENTRIES; k++) isl_dvi[vs][k] = IDX(E_HSYNC + vs);
        fill16(rest_blank[vs], IDX(E_HSYNC + vs), 30);
        fill16(rest_blank[vs] + 30, IDX(E_BLANK + vs), 24);
        blank_px[vs] = IDX(E_BLANK + vs);
    }
    for (int s = 0; s < 2; s++)
        for (int k = 0; k < ISLAND_ENTRIES; k++) isl_slot[s][k] = IDX(E_SLOT + s * ISLAND_ENTRIES + k);
    /* hsync 30 (60 px, after the island's 36), back porch 19 (38 px), the
     * video preamble 4 (8 px), the guard band 1 (2 px) */
    fill16(rest_active, IDX(E_HSYNC), 30);
    fill16(rest_active + 30, IDX(E_BLANK), 19);
    fill16(rest_active + 49, IDX(E_PRE_VIDEO), 4);
    rest_active[53] = IDX(E_GUARD_VIDEO);
    memcpy(rest_active_dvi, rest_active, sizeof rest_active);
    fill16(rest_active_dvi + 49, IDX(E_BLANK), 5);

    /* 640x480 is VIC 1; 44.1 kHz until hdmi_pio_set_audio_rate */
    hstx_packet_set_avi_infoframe(&pkt_avi, 1, 0);
    hdmi_pio_set_audio_rate(44100);
}

static void __not_in_flash_func(take_audio_rate)(void) {
    pkt_acr = pkt_acr_next;
    pkt_aif = pkt_aif_next;
    audio_step = audio_step_next;
    audio_cs = audio_cs_next;
    audio_rate_pending = false;
}

/* the line is 800 pixels of 25.2 MHz (31.5 kHz, 60 Hz at 525): ACR N / CTS
 * (6272 / 28000 at 44.1, 6144 / 25200 at 48, 4096 / 25200 at 32), the
 * InfoFrame and the credit a line; applied at the next blanking */
bool hdmi_pio_set_audio_rate(uint32_t hz) {
    uint32_t n, cts;
    if (!frank_hdmi_acr(HDMI_PIO_PIXEL_HZ, hz, &n, &cts)) return false;
    while (audio_rate_pending) tight_loop_contents();
    hstx_packet_set_acr(&pkt_acr_next, n, cts);
    hstx_packet_set_audio_infoframe(&pkt_aif_next, hz, 2, 16);
    audio_step_next = (uint32_t)(((uint64_t)hz * HDMI_PIO_LINE_PIXELS << 16) / HDMI_PIO_PIXEL_HZ);
    audio_cs_next = frank_iec_rate_code(hz);
    __dmb();
    audio_rate_pending = true;
    if (!running) take_audio_rate();   /* no line IRQ to take it yet */
    return true;
}

void psxv_init(void) {
    frank_pio_video_check_tmds();
    hard_assert((uint32_t)hdmi_tab == (uint32_t)pal_tab + 4096);
    pal_idx = SRAM_INDEX(pal_tab);
    make_tables();

    for (int i = 0; i < 4; i++) dma_channel_claim(i);
    pio_sm_claim(PIO_VIDEO, SM_VIDEO);
    pio_sm_claim(PIO_VIDEO, SM_CONV);
#if FRANK_PIO_VIDEO == 0 && FRANK_PIO0_GPIO_BASE || FRANK_PIO_VIDEO == 1 && FRANK_PIO1_GPIO_BASE || \
    FRANK_PIO_VIDEO == 2 && FRANK_PIO2_GPIO_BASE
    pio_set_gpio_base(PIO_VIDEO, 16); /* 0 or 16 only: GPIO 16..47 */
#endif
    /* the address machine: SRAM_BASE | index << 4 (x: its top 12 bits) */
    static uint16_t conv_instr[5];
    conv_instr[0] = pio_encode_pull(false, true);
    conv_instr[1] = pio_encode_in(pio_null, 4);
    conv_instr[2] = pio_encode_in(pio_osr, 16);
    conv_instr[3] = pio_encode_in(pio_x, 12);
    conv_instr[4] = pio_encode_push(false, true);
    static const struct pio_program conv_program = {.instructions = conv_instr, .length = 5, .origin = -1};
    /* the output: a pixel in 10 steps on the 3 data pairs, the clock by side-set */
    static const uint16_t video_instr[] = {
        FRANK_TMDS_CLK_HIGH, FRANK_TMDS_CLK_HIGH, FRANK_TMDS_CLK_HIGH, FRANK_TMDS_CLK_HIGH, FRANK_TMDS_CLK_HIGH,
        FRANK_TMDS_CLK_LOW, FRANK_TMDS_CLK_LOW, FRANK_TMDS_CLK_LOW, FRANK_TMDS_CLK_LOW, FRANK_TMDS_CLK_LOW,
    };
    static const struct pio_program video_program = {.instructions = video_instr, .length = 10, .origin = -1};
    uint off_conv = pio_add_program(PIO_VIDEO, &conv_program);
    uint off_video = pio_add_program(PIO_VIDEO, &video_program);

    pio_sm_config cc = pio_get_default_sm_config();
    sm_config_set_wrap(&cc, off_conv, off_conv + conv_program.length - 1);
    sm_config_set_in_shift(&cc, true, false, 32);
    pio_sm_init(PIO_VIDEO, SM_CONV, off_conv, &cc);
    pio_set_x(PIO_VIDEO, SM_CONV, SRAM_BASE >> 20);

    cc = pio_get_default_sm_config();
    sm_config_set_wrap(&cc, off_video, off_video + video_program.length - 1);
    sm_config_set_sideset_pins(&cc, PIN_CLK);
    sm_config_set_sideset(&cc, 2, false, false);
    for (int i = 0; i < 2; i++) {
        pio_gpio_init(PIO_VIDEO, PIN_CLK + i);
        gpio_set_drive_strength(PIN_CLK + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(PIN_CLK + i, GPIO_SLEW_RATE_FAST);
    }
    for (int i = 0; i < 6; i++) {
        pio_gpio_init(PIO_VIDEO, PIN_DATA + i);
        gpio_set_drive_strength(PIN_DATA + i, GPIO_DRIVE_STRENGTH_12MA);
        gpio_set_slew_rate(PIN_DATA + i, GPIO_SLEW_RATE_FAST);
    }
    frank_pio_video_clock_pins(PIO_VIDEO, SM_VIDEO, PIN_CLK);
    pio_sm_set_consecutive_pindirs(PIO_VIDEO, SM_VIDEO, PIN_DATA, 6, true);
    sm_config_set_out_pins(&cc, PIN_DATA, 6);
    sm_config_set_out_shift(&cc, true, true, 30);
    sm_config_set_fifo_join(&cc, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&cc, (float)clock_get_hz(clk_sys) / 252000000.0f);
    pio_sm_init(PIO_VIDEO, SM_VIDEO, off_video, &cc);

    /* "line": the ctrl words its blocks load (16-bit indices, chained to
     * "ctrl"; the IRQ after the third) */
    dma_channel_config d = dma_channel_get_default_config(DMA_LINE);
    frank_pio_video_dma_priority(&d);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_16);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(PIO_VIDEO, SM_CONV, true));
    channel_config_set_chain_to(&d, DMA_CTRL);
    channel_config_set_irq_quiet(&d, true);
    ctrl_quiet = channel_config_get_ctrl_value(&d);
    channel_config_set_irq_quiet(&d, false);
    ctrl_irq = channel_config_get_ctrl_value(&d);
    channel_config_set_irq_quiet(&d, true);
    channel_config_set_read_increment(&d, false);
    ctrl_quiet_fixed = channel_config_get_ctrl_value(&d);

    /* "ctrl": a block (4 words) into the registers of "line", the last
     * write (ctrl_trig) starts it */
    d = dma_channel_get_default_config(DMA_CTRL);
    frank_pio_video_dma_priority(&d);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, true);
    channel_config_set_ring(&d, true, 4);
    dma_channel_configure(DMA_CTRL, &d, &dma_hw->ch[DMA_LINE].read_addr, blocks[0], 4, false);

    /* "conv": an index's 16 bytes to the output machine */
    d = dma_channel_get_default_config(DMA_CONV);
    frank_pio_video_dma_priority(&d);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_chain_to(&d, DMA_CONV_CTRL);
    channel_config_set_read_increment(&d, true);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(PIO_VIDEO, SM_VIDEO, true));
    dma_channel_configure(DMA_CONV, &d, &PIO_VIDEO->txf[SM_VIDEO], pal_tab, 4, false);

    /* "conv ctrl": the address machine's output into "conv", which it starts */
    d = dma_channel_get_default_config(DMA_CONV_CTRL);
    frank_pio_video_dma_priority(&d);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_chain_to(&d, DMA_CONV);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, false);
    channel_config_set_dreq(&d, pio_get_dreq(PIO_VIDEO, SM_CONV, false));
    dma_channel_configure(DMA_CONV_CTRL, &d, &dma_hw->ch[DMA_CONV].read_addr, &PIO_VIDEO->rxf[SM_CONV], 1, false);

    prepare_line(0, 0);
    prepare_line(1, 1);
}

void hdmi_pio_set_dvi(bool on) {
    dvi_only = on;
    if (!running) { /* before the start: the two lines made already too */
        dvi_now = on;
        prepare_line(0, 0);
        prepare_line(1, 1);
    }
}

void psxv_start(void) {
    frank_pio_video_bus_priority();
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq);
    irq_set_priority(DMA_IRQ_0, 0);
    dma_channel_acknowledge_irq0(DMA_LINE);
    dma_channel_set_irq0_enabled(DMA_LINE, true);
    irq_set_enabled(DMA_IRQ_0, true);
    pio_sm_set_enabled(PIO_VIDEO, SM_CONV, true);
    pio_sm_set_enabled(PIO_VIDEO, SM_VIDEO, true);
    dma_channel_start(DMA_CONV_CTRL);
    dma_channel_start(DMA_CTRL);
    running = true;
}
