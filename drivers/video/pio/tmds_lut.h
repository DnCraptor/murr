/*
 * frank-sdk — PIO HDMI by lookup (the LUT back-end, hdmi_lut.c): a line is
 * h_total / 2 16-bit entry numbers, one per slot of two output pixels; an
 * entry is the slot's four TMDS pin words (tmds_pio.h). The DMA turns the
 * numbers into entries through a PIO address converter, so the CPU encodes
 * only each DIFFERENT colour (or pair of colours) of a line, once, and writes
 * numbers. pico-speccy's PIO HDMI works this way with one fixed palette;
 * pico-amiga (src/pico/tmds_lut.h, where this comes from) extended it to a
 * palette per line, and this takes frank_line_t: any of the 12-bit formats,
 * at x1, x1.5, x2, x3 or x4 across, dimmed or not.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * The entries live in one 64 KB-aligned window (number n at window + 16 n):
 *   [0, TL_FIXED)              encoded once per mode: the control periods, the
 *                              island's frame, the video lead, the packets that
 *                              never change (null, ACR, AVI, VSI, AIF), the border
 *                              colour, four audio packets (one per line buffer)
 *   TL_FIXED + p * TL_PAGE...  page p: a line's own colours (p = line % pages,
 *                              FRANK_HDMI_LUT_PAGES of them: a page must outlive
 *                              the line after its own, which may copy its
 *                              numbers; 5 for the four line buffers), or, with
 *                              1 page, the frame's palette, re-encoded only when
 *                              it changes (a small firmware: hdmi_pio's class)
 *
 * The knobs (CMake FRANK_HDMI_LUT_*; the sizes in docs/building.md):
 *   PAGES 1..5   1: one key space for the frame: PAL8 / PAL4 by index on the
 *                frame palette (or a line's, re-encoded when the pointer
 *                changes), no direct colour, no pairs; 3..5: a page a line
 *   DIRECT       RGB444 / RGB555 lines (the map keyed by colour: 4096 keys and
 *                64 x 64 pairs of indices, 8.5 KB); off: PAL8 / PAL4 by index
 *                and 16 x 16 pairs (a 1 KB map)
 *   PAIRS        two different colours in one slot (tab_mix, 12 KB): hires
 *                lines (xscale 1) and the x3 / x1.5 scales; off: such a slot
 *                shows its left pixel doubled
 *   PIC_W        the widest picture a page holds (a page is a colour a slot:
 *                8 bytes a pixel a page); default the widest line
 *   SCALES       the scales built (a mask: x1, x2, x3, x4, x1.5), FORMATS the
 *                formats (PAL8, PAL4, RGB444, RGB555): a kernel each, ~500
 *                bytes of SRAM; a line in another is border
 *
 * A line in slots (tl_layout_t, from the mode's row): the front porch [0, fp),
 * hsync [fp, sync_end) with the island at its start (22 slots: 4 of preamble,
 * 1 guard, 16 of packet, 1 guard), the back porch up to blank with the video
 * lead in its last 5, then the active period [blank, line) with the picture
 * at pic_x, pic_w slots, the border colour either side. So a row needs an
 * hsync of 44 pixels and a back porch of 10, every field even (tl_timing_ok).
 *
 * Pure C (no SDK headers): tests/tmds_lut_test.c checks every line against a
 * plain encoder, for every format, scale and layout.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "frank/video.h"
#include "tmds_pio.h"

#ifndef FRANK_HDMI_LUT_PAGES
#define FRANK_HDMI_LUT_PAGES 5
#endif
#ifndef FRANK_HDMI_LUT_DIRECT
#define FRANK_HDMI_LUT_DIRECT 1
#endif
#ifndef FRANK_HDMI_LUT_PAIRS
#define FRANK_HDMI_LUT_PAIRS 1
#endif
/* the widest picture a page must hold (output pixels; 0: the widest line) */
#ifndef FRANK_HDMI_LUT_PIC_W
#define FRANK_HDMI_LUT_PIC_W 0
#endif
/* the scales built (bit 0 x1, 1 x2, 2 x3, 3 x4, 4 x1.5) and the formats
 * (bit FRANK_PX_*): a kernel each, in SRAM; a line in another is border */
#ifndef FRANK_HDMI_LUT_SCALES
#define FRANK_HDMI_LUT_SCALES 0x1f
#endif
#ifndef FRANK_HDMI_LUT_FORMATS
#define FRANK_HDMI_LUT_FORMATS 0xf
#endif
#if FRANK_HDMI_LUT_PAGES < 1 || FRANK_HDMI_LUT_PAGES > 5 || FRANK_HDMI_LUT_PAGES == 2
#error "frank-sdk: FRANK_HDMI_LUT_PAGES is 1 (one key space a frame) or 3..5 (a page a line)"
#endif
#define TL_PAGES    FRANK_HDMI_LUT_PAGES
#define TL_PER_LINE (TL_PAGES >= 3)
#define TL_DIRECT   (TL_PER_LINE && FRANK_HDMI_LUT_DIRECT)
#define TL_PAIRS    (TL_PER_LINE && FRANK_HDMI_LUT_PAIRS)
#define TL_SCALES   (FRANK_HDMI_LUT_SCALES)
#define TL_FORMATS  (FRANK_HDMI_LUT_FORMATS & (TL_DIRECT ? 0xf : 0x3))

/* the widest line (FRANK_VIDEO_MAX_W, at most the widest PIO row: 1440) */
#define TL_MAX_W    (FRANK_VIDEO_MAX_W > 1440 ? 1440 : FRANK_VIDEO_MAX_W)
/* a page: a colour a picture slot, of the widest picture (a wider window's
 * line ends in border once the page is full) */
#define TL_PIC_W    (FRANK_HDMI_LUT_PIC_W > 0 && FRANK_HDMI_LUT_PIC_W < TL_MAX_W ? FRANK_HDMI_LUT_PIC_W : TL_MAX_W)
#define TL_PAGE     (TL_PIC_W / 2)
#define TL_LINE_MAX (TL_MAX_W / 2 + 144)      /* slots a line: the widest blanking is 288 px */
#define TL_ISLAND_N 22
#define TL_PK_N     5
enum { TL_PK_NULL, TL_PK_ACR, TL_PK_AVI, TL_PK_VSI, TL_PK_AIF };

/* the fixed entry numbers (vs, hs: 1 inside the sync pulse) */
#define TL_E_CTRL(vs, hs)  ((vs) * 2 + (hs))                     /* a control period, both pixels */
#define TL_E_PRE(vs, k)    (4 + (vs) * 5 + (k))                  /* island preamble + guard, 5 slots */
#define TL_E_POST(vs)      (14 + (vs))                           /* island trailing guard */
#define TL_E_LEAD(k)       (16 + (k))                            /* video preamble + guard, 5 slots */
#define TL_E_PK(id, vs, k) (32 + ((id) * 2 + (vs)) * 16 + (k))   /* a fixed packet, 16 slots */
#define TL_E_BORDER        192                                   /* the border colour, doubled */
#define TL_E_AUDIO(a, k)   (193 + (a) * 16 + (k))                /* audio packet a (0..3), 16 slots */
#define TL_FIXED           257
#define TL_ENTRIES         (TL_FIXED + TL_PAGES * TL_PAGE)
/* the map's keys. A page a line: [0, 256) a PAL8 / PAL4 line's indices, or
 * [0, 4096) a direct line's colours (one format a line), and from TL_PAIR_BASE
 * its pairs of indices, both below TL_PAIR_IDX (64 with the colour map:
 * pico-amiga's palettes; 16 without: a ZX's). One page: an index and its
 * dimming, for the frame. */
#define TL_PAIR_IDX        (TL_DIRECT ? 64 : 16)
#define TL_PAIR_BASE       256
#define TL_KEYS            (TL_PER_LINE ? TL_PAIR_BASE + TL_PAIR_IDX * TL_PAIR_IDX + (TL_DIRECT ? 0 : 0) : 768)

typedef char tl_assert_entries_[TL_ENTRIES <= 4096 ? 1 : -1];   /* 12-bit numbers */
typedef char tl_assert_page_[TL_PAGE <= 1024 ? 1 : -1];         /* 10-bit map indices */

typedef uint32_t tl_entry_t[4];

typedef struct {
    int line, fp, sync_end, blank;   /* slots */
    int pic_x, pic_w;                /* the picture within the active period, slots */
    int src_x;                       /* the window's first source column, output pixels */
} tl_layout_t;

typedef struct {
    tl_layout_t L;
    tl_entry_t *lut;
    const uint32_t (*tab_r)[4];
    const uint32_t (*tab_gb)[4];
    const uint32_t (*tab_mix)[16][16][4];
    uint32_t terc[3][16][2];     /* TERC4 nibble -> pin words, per lane */
    uint8_t hs_lvl[2], vs_lvl[2];   /* the sync level by "in the pulse" */
    uint16_t border;             /* 0x0RGB */
    uint16_t gen;                /* the map's tag: 1..63 */
    int n;                       /* 1 page: entries used */
    const void *last_pal;        /* 1 page: the palette of the last line */
    uint16_t map[TL_KEYS];       /* colour / index / pair -> entry, tagged gen << 10 */
} tl_t;

/* a character (three 10-bit symbols) as its two pin words */
static inline void tl_char(uint32_t w[2], uint16_t l0, uint16_t l1, uint16_t l2) {
    uint32_t a[2], b[2], c[2];
    tmds_lane_words(0, l0, a);
    tmds_lane_words(1, l1, b);
    tmds_lane_words(2, l2, c);
    w[0] = a[0] | b[0] | c[0];
    w[1] = a[1] | b[1] | c[1];
}

static inline uint32_t tl_dim(uint32_t c, uint32_t flags) {
    if (flags & FRANK_LINE_DIM2) return (c >> 1) & 0x777u;
    if (flags & FRANK_LINE_DIM) return c - ((c >> 2) & 0x333u);
    return c;
}

/* the row's layout: false where this back-end cannot lay it out */
static inline bool tl_timing_ok(const frank_timing_t *t) {
    const int ht = t->h_active + t->h_fp + t->h_sync + t->h_bp;
    return !((t->h_fp | t->h_sync | t->h_bp | t->h_active) & 1) && t->h_sync >= 44 && t->h_bp >= 10 &&
           t->h_active <= TL_MAX_W && ht / 2 <= TL_LINE_MAX;
}

static inline void tl_layout(tl_t *t, const frank_timing_t *tm) {
    const int ht = tm->h_active + tm->h_fp + tm->h_sync + tm->h_bp;
    t->L.line = ht / 2;
    t->L.fp = tm->h_fp / 2;
    t->L.sync_end = (tm->h_fp + tm->h_sync) / 2;
    t->L.blank = (ht - tm->h_active) / 2;
    t->L.pic_x = 0;
    t->L.pic_w = tm->h_active / 2;
    t->L.src_x = 0;
}

/* the picture's place from the window (output pixels: x, w and src_x even) */
static inline void tl_window(tl_t *t, const frank_window_t *w) {
    const int active = t->L.line - t->L.blank;
    int x = w->x < 0 ? 0 : w->x / 2, n = w->w < 0 ? 0 : w->w / 2;
    if (x > active) x = active;
    if (x + n > active) n = active - x;
    t->L.pic_x = x;
    t->L.pic_w = n;
    t->L.src_x = w->src_x < 0 ? 0 : w->src_x & ~1;
}

static inline void tl_reset(tl_t *t) {
    if (++t->gen == 64) {   /* tags wrapped: forget every entry */
        memset(t->map, 0, sizeof t->map);
        t->gen = 1;
    }
    t->n = 0;
}

static inline void tl_set_border(tl_t *t, uint16_t rgb) {
    t->border = (uint16_t)(rgb & 0xfff);
    tmds_doubled(t->lut[TL_E_BORDER], t->border, t->tab_r, t->tab_gb);
}

/* The tables and the TERC4 symbols; the fixed entries come with tl_fixed. */
static inline void tl_init(tl_t *t, tl_entry_t *lut, const uint32_t tab_r[16][4], const uint32_t tab_gb[256][4],
                           const uint32_t tab_mix[3][16][16][4], const uint16_t terc4[16]) {
    memset(t, 0, sizeof *t);
    t->lut = lut;
    t->tab_r = tab_r;
    t->tab_gb = tab_gb;
    t->tab_mix = tab_mix;
    for (int lane = 0; lane < 3; lane++)
        for (int n = 0; n < 16; n++) tmds_lane_words(lane, terc4[n], t->terc[lane][n]);
    t->gen = 1;
    t->L = (tl_layout_t){416, 6, 38, 56, 0, 360, 0};
}

/* The entries that follow from the sync polarity: the control periods, the
 * island's frame (preamble, guard bands: the island sits inside hsync), the
 * video lead (preamble + guard, both syncs inactive), and the border. */
static inline void tl_fixed(tl_t *t, bool hsync_neg, bool vsync_neg, const uint16_t terc4[16]) {
    for (int p = 0; p < 2; p++) {
        t->hs_lvl[p] = (uint8_t)(hsync_neg ? !p : p);
        t->vs_lvl[p] = (uint8_t)(vsync_neg ? !p : p);
    }
    static const uint16_t ctrl[4] = {TMDS_CTRL_00, TMDS_CTRL_01, TMDS_CTRL_10, TMDS_CTRL_11};
    uint32_t w[2];
    for (int vs = 0; vs < 2; vs++) {
        for (int hs = 0; hs < 2; hs++) {
            tmds_ctrl_words(t->vs_lvl[vs], t->hs_lvl[hs], w);
            uint32_t *e = t->lut[TL_E_CTRL(vs, hs)];
            e[0] = e[2] = w[0];
            e[1] = e[3] = w[1];
        }
        /* inside hsync: lane 0's control symbol carries the levels */
        const uint16_t c0 = ctrl[t->vs_lvl[vs] << 1 | t->hs_lvl[1]];
        const uint16_t gb0 = terc4[0xC | t->vs_lvl[vs] << 1 | t->hs_lvl[1]];
        uint32_t pre[2], gb[2];
        tl_char(pre, c0, TMDS_CTRL_01, TMDS_CTRL_01);   /* CTL0 = CTL2 = 1: the data island preamble */
        tl_char(gb, gb0, 0x133, 0x133);                 /* the data island guard band */
        for (int k = 0; k < 4; k++) {
            uint32_t *e = t->lut[TL_E_PRE(vs, k)];
            e[0] = e[2] = pre[0];
            e[1] = e[3] = pre[1];
        }
        uint32_t *e = t->lut[TL_E_PRE(vs, 4)];
        e[0] = e[2] = gb[0];
        e[1] = e[3] = gb[1];
        e = t->lut[TL_E_POST(vs)];
        e[0] = e[2] = gb[0];
        e[1] = e[3] = gb[1];
    }
    /* the video preamble (CTL0 = 1) and guard band, both syncs inactive */
    uint32_t pre[2], gb[2];
    tl_char(pre, ctrl[t->vs_lvl[0] << 1 | t->hs_lvl[0]], TMDS_CTRL_01, TMDS_CTRL_00);
    tl_char(gb, 0x2cc, 0x133, 0x2cc);
    for (int k = 0; k < 4; k++) {
        uint32_t *e = t->lut[TL_E_LEAD(k)];
        e[0] = e[2] = pre[0];
        e[1] = e[3] = pre[1];
    }
    uint32_t *e = t->lut[TL_E_LEAD(4)];
    e[0] = e[2] = gb[0];
    e[1] = e[3] = gb[1];
    tl_set_border(t, t->border);
}

/* A packet (a 4-byte header with its BCH byte, four 8-byte subpackets with
 * theirs) as the island's 32 packet characters, TERC4 nibbles per lane
 * (HDMI 1.4b 5.2.3.4):
 *   lane 0: D0 = HSYNC, D1 = VSYNC, D2 = header bit t, D3 = 0 on the first
 *   lane 1: D0..D3 = bit 2t of subpackets 0..3;  lane 2: bit 2t + 1
 * sync: the levels in the pulse (vs: the line's), D1 << 1 | D0. */
static inline void tl_packet_nibbles(uint8_t nib[32][3], const uint8_t hdr[4], const uint8_t sp[4][8], uint32_t sync) {
    const uint32_t h = hdr[0] | hdr[1] << 8 | (uint32_t)hdr[2] << 16 | (uint32_t)hdr[3] << 24;
    for (int i = 0; i < 8; i++) {
        uint32_t v = sp[0][i] | sp[1][i] << 8 | sp[2][i] << 16 | (uint32_t)sp[3][i] << 24;
        uint32_t x = (v ^ (v >> 7)) & 0x00aa00aa;   /* the 4x8 bit matrix transposed in two steps */
        v = v ^ x ^ (x << 7);
        x = (v ^ (v >> 14)) & 0x0000cccc;
        v = v ^ x ^ (x << 14);
        const int t = 4 * i;
        nib[t][1] = (uint8_t)(v & 15);
        nib[t + 1][1] = (uint8_t)((v >> 16) & 15);
        nib[t + 2][1] = (uint8_t)((v >> 4) & 15);
        nib[t + 3][1] = (uint8_t)((v >> 20) & 15);
        nib[t][2] = (uint8_t)((v >> 8) & 15);
        nib[t + 1][2] = (uint8_t)((v >> 24) & 15);
        nib[t + 2][2] = (uint8_t)((v >> 12) & 15);
        nib[t + 3][2] = (uint8_t)((v >> 28) & 15);
        for (int k = 0; k < 4; k++) nib[t + k][0] = (uint8_t)(sync | ((h >> (t + k)) & 1) << 2 | ((t + k) ? 8u : 0u));
    }
}

static inline uint32_t tl_sync(const tl_t *t, bool vsync) { return (uint32_t)t->vs_lvl[vsync ? 1 : 0] << 1 | t->hs_lvl[1]; }

/* 16 entries of a packet's 32 characters */
static inline void tl_packet_entries(const tl_t *t, uint32_t *e, const uint8_t nib[32][3]) {
    for (int k = 0; k < 32; k++, e += 2) {
        e[0] = t->terc[0][nib[k][0]][0] | t->terc[1][nib[k][1]][0] | t->terc[2][nib[k][2]][0];
        e[1] = t->terc[0][nib[k][0]][1] | t->terc[1][nib[k][1]][1] | t->terc[2][nib[k][2]][1];
    }
}

/* a fixed packet's entries, for both sync states; nib is made by the caller */
static inline void tl_packet_fixed(tl_t *t, int id, bool vsync, const uint8_t nib[32][3]) {
    tl_packet_entries(t, t->lut[TL_E_PK(id, vsync ? 1 : 0, 0)], nib);
}

/* The blanking part of a line: control periods, the island's frame (its 16
 * packet slots are the caller's: tl_island_*) and, before an active line, the
 * video lead. dvi: no island, no lead (control periods throughout). */
static inline void tl_blank(const tl_t *t, uint16_t *it, bool vsync, bool active, bool dvi) {
    const tl_layout_t *L = &t->L;
    const int vs = vsync ? 1 : 0;
    for (int s = 0; s < L->fp; s++) it[s] = (uint16_t)TL_E_CTRL(vs, 0);
    if (dvi) {
        for (int s = L->fp; s < L->sync_end; s++) it[s] = (uint16_t)TL_E_CTRL(vs, 1);
        for (int s = L->sync_end; s < L->blank; s++) it[s] = (uint16_t)TL_E_CTRL(vs, 0);
        return;
    }
    for (int k = 0; k < 5; k++) it[L->fp + k] = (uint16_t)TL_E_PRE(vs, k);
    it[L->fp + 21] = (uint16_t)TL_E_POST(vs);
    for (int s = L->fp + TL_ISLAND_N; s < L->sync_end; s++) it[s] = (uint16_t)TL_E_CTRL(vs, 1);
    for (int s = L->sync_end; s < L->blank; s++) it[s] = (uint16_t)TL_E_CTRL(vs, 0);
    if (active)
        for (int k = 0; k < 5; k++) it[L->blank - 5 + k] = (uint16_t)TL_E_LEAD(k);
}

/* the island's 16 packet slots: a fixed packet, or audio packet `a` (its
 * entries written here, from the caller's nibbles) */
static inline void tl_island_fixed(const tl_t *t, uint16_t *it, int id, bool vsync) {
    for (int k = 0; k < 16; k++) it[t->L.fp + 5 + k] = (uint16_t)TL_E_PK(id, vsync ? 1 : 0, k);
}
static inline void tl_island_audio(tl_t *t, uint16_t *it, int a, const uint8_t nib[32][3]) {
    tl_packet_entries(t, t->lut[TL_E_AUDIO(a, 0)], nib);
    for (int k = 0; k < 16; k++) it[t->L.fp + 5 + k] = (uint16_t)TL_E_AUDIO(a, k);
}

/* a vertical-blanking line's active part */
static inline void tl_active_blank(const tl_t *t, uint16_t *it, bool vsync) {
    const uint16_t e = (uint16_t)TL_E_CTRL(vsync ? 1 : 0, 0);
    for (int s = t->L.blank; s < t->L.line; s++) it[s] = e;
}

/* slots [from, to) of a line set to entry e */
static inline void tl_fill(uint16_t *it, int from, int to, uint32_t e) {
    if (from >= to) return;
    if (from & 1) it[from++] = (uint16_t)e;
    uint32_t *q = (uint32_t *)(it + from);
    const uint32_t ee = e | e << 16;
    for (; from + 2 <= to; from += 2) *q++ = ee;
    if (from < to) it[from] = (uint16_t)e;
}

/* an active line's border: all of it (no picture), or either side of the picture */
static inline void tl_active_border(const tl_t *t, uint16_t *it, bool picture) {
    const tl_layout_t *L = &t->L;
    if (!picture) {
        tl_fill(it, L->blank, L->line, TL_E_BORDER);
        return;
    }
    tl_fill(it, L->blank, L->blank + L->pic_x, TL_E_BORDER);
    tl_fill(it, L->blank + L->pic_x + L->pic_w, L->line, TL_E_BORDER);
}

/* The kernels: the slots of one line in one format at one scale, as a
 * function each (TL_FN: out of line, in SRAM on the Pico) so that the hot
 * loop keeps its few values in registers. A slot's two source pixels a and
 * b come from p = src_x + 2 s; a == b (or no pairs, or a pair whose key does
 * not fit) is the left one doubled. A key found in the map is the entry it
 * names; a new one is encoded into entry base + n. Returns n, or -1 when
 * the page is full (one page: the caller forgets it and builds again). */
#ifndef TL_FN
#define TL_FN static __attribute__((noinline))
#endif

TL_FN void tl_enc(tl_t *t, uint32_t cur, uint32_t c) { tmds_doubled(t->lut[cur], c, t->tab_r, t->tab_gb); }
TL_FN void tl_enc_pair(tl_t *t, uint32_t cur, uint32_t a, uint32_t b) {
    tmds_pair(t->lut[cur], (uint16_t)a, (uint16_t)b, t->tab_r, t->tab_gb, t->tab_mix);
}

#define TL_LOOKUP(KEY, ENC)                                      \
    do {                                                         \
        const uint32_t k_ = (KEY);                               \
        if (k_ != key) {                                         \
            key = k_;                                            \
            uint32_t m_ = map[k_];                               \
            if ((m_ ^ tag) >= 0x400u) {                          \
                if (n >= TL_PAGE) {                              \
                    tl_fill(dst, s, w, TL_E_BORDER);             \
                    return -1;                                   \
                }                                                \
                m_ = tag | (uint32_t)n;                          \
                map[k_] = (uint16_t)m_;                          \
                ENC;                                             \
                n++;                                             \
            }                                                    \
            cur = base + (m_ & 0x3FFu);                          \
        }                                                        \
        dst[s] = (uint16_t)cur;                                  \
    } while (0)

/* NAME: the kernel; AEXPR / BEXPR: the source pixels of p; IDX(a): a PAL
 * line's index at a (its colour COL(a) = pal[IDX(a)] dimmed); PAIR_IDX: the
 * indices a pair key takes (0: no pairs) */
#define TL_KERNEL(NAME, AEXPR, BEXPR, IDX, COL, PAIR_IDX)                                          \
    TL_FN int NAME(tl_t *t, uint16_t *dst, int w, const void *px, const uint16_t *pal, uint32_t flags, \
                   uint32_t o, uint32_t base, int n, uint32_t key_off_) {                          \
        TL_KEY_OFF_DECL;                                                                           \
        uint16_t *const map = t->map;                                                              \
        const uint32_t tag = (uint32_t)t->gen << 10;                                               \
        uint32_t key = 0xFFFFFFFFu, cur = 0;                                                       \
        (void)pal; (void)flags;                                                                    \
        for (int s = 0; s < w; s++) {                                                              \
            const uint32_t p = o + 2u * (uint32_t)s;                                               \
            const uint32_t a = (AEXPR), b = (BEXPR);                                               \
            const uint32_t ia = IDX(a), ib = a == b ? ia : IDX(b);                                 \
            if (ia == ib || !(PAIR_IDX) || !TL_PAIRS || (ia | ib) + 1u > (uint32_t)(PAIR_IDX)) {   \
                TL_LOOKUP(ia + key_off, tl_enc(t, TL_CUR_, COL(ia)));                              \
            } else {                                                                               \
                TL_LOOKUP(TL_PAIR_BASE + ia * (uint32_t)(PAIR_IDX) + ib,                           \
                          tl_enc_pair(t, TL_CUR_, COL(ia), COL(ib)));                              \
            }                                                                                      \
        }                                                                                          \
        return n;                                                                                  \
    }
#define TL_CUR_ (base + (uint32_t)n)
#if TL_PER_LINE
#define TL_KEY_OFF_DECL const uint32_t key_off = 0; (void)key_off_   /* a page a line: no dimming key */
#else
#define TL_KEY_OFF_DECL const uint32_t key_off = key_off_
#endif

/* the five scales' source pixels of p */
#define TL_A_X2 (p >> 1)
#define TL_B_X2 (p >> 1)
#define TL_A_X1 (p)
#define TL_B_X1 (p + 1u)
#define TL_A_X3 (p / 3u)
#define TL_B_X3 ((p + 1u) / 3u)
#define TL_A_X4 (p >> 2)
#define TL_B_X4 (p >> 2)
#define TL_A_X3_2 (2u * p / 3u)
#define TL_B_X3_2 (2u * (p + 1u) / 3u)

/* the formats' index and colour */
#define TL_IDX8(a) ((uint32_t)((const uint8_t *)px)[a])
#define TL_COL8(i) tl_dim(pal[i], flags)
#define TL_IDX4(a) ((uint32_t)(((const uint8_t *)px)[(a) >> 1] >> (((a) & 1) ? 0 : 4)) & 15u)
#define TL_COL4(i) tl_dim(pal[i], flags)
#define TL_IDX444(a) tl_dim(((const uint16_t *)px)[a] & 0xfffu, flags)   /* the colour is the key */
#define TL_COLD(i) (i)
#define TL_IDX555(a) tl_dim((((const uint16_t *)px)[a] >> 1 & 0xfu) << 8 | (((const uint16_t *)px)[a] >> 6 & 0xfu) << 4 | (((const uint16_t *)px)[a] >> 11 & 0xfu), flags)

/* a kernel per scale in TL_SCALES, and NULL in the table for the others */
#if TL_SCALES & 1
#define TL_KERNEL_X1(FMT, IDX, COL, P) TL_KERNEL(tl_k_##FMT##_x1, TL_A_X1, TL_B_X1, IDX, COL, P)
#define TL_K_X1(FMT) tl_k_##FMT##_x1
#else
#define TL_KERNEL_X1(FMT, IDX, COL, P)
#define TL_K_X1(FMT) NULL
#endif
#if TL_SCALES & 2
#define TL_KERNEL_X2(FMT, IDX, COL, P) TL_KERNEL(tl_k_##FMT##_x2, TL_A_X2, TL_B_X2, IDX, COL, P)
#define TL_K_X2(FMT) tl_k_##FMT##_x2
#else
#define TL_KERNEL_X2(FMT, IDX, COL, P)
#define TL_K_X2(FMT) NULL
#endif
#if TL_SCALES & 4
#define TL_KERNEL_X3(FMT, IDX, COL, P) TL_KERNEL(tl_k_##FMT##_x3, TL_A_X3, TL_B_X3, IDX, COL, P)
#define TL_K_X3(FMT) tl_k_##FMT##_x3
#else
#define TL_KERNEL_X3(FMT, IDX, COL, P)
#define TL_K_X3(FMT) NULL
#endif
#if TL_SCALES & 8
#define TL_KERNEL_X4(FMT, IDX, COL, P) TL_KERNEL(tl_k_##FMT##_x4, TL_A_X4, TL_B_X4, IDX, COL, P)
#define TL_K_X4(FMT) tl_k_##FMT##_x4
#else
#define TL_KERNEL_X4(FMT, IDX, COL, P)
#define TL_K_X4(FMT) NULL
#endif
#if TL_SCALES & 16
#define TL_KERNEL_X3_2(FMT, IDX, COL, P) TL_KERNEL(tl_k_##FMT##_x3_2, TL_A_X3_2, TL_B_X3_2, IDX, COL, P)
#define TL_K_X3_2(FMT) tl_k_##FMT##_x3_2
#else
#define TL_KERNEL_X3_2(FMT, IDX, COL, P)
#define TL_K_X3_2(FMT) NULL
#endif
#define TL_KERNELS(FMT, IDX, COL, PAIR_IDX)  \
    TL_KERNEL_X2(FMT, IDX, COL, PAIR_IDX)    \
    TL_KERNEL_X1(FMT, IDX, COL, PAIR_IDX)    \
    TL_KERNEL_X3(FMT, IDX, COL, PAIR_IDX)    \
    TL_KERNEL_X4(FMT, IDX, COL, PAIR_IDX)    \
    TL_KERNEL_X3_2(FMT, IDX, COL, PAIR_IDX)
#define TL_K_NONE {NULL, NULL, NULL, NULL, NULL}
#if TL_FORMATS & 1
TL_KERNELS(pal8, TL_IDX8, TL_COL8, TL_PAIR_IDX)
#define TL_K_ROW_PAL8 TL_K_ROW(pal8)
#else
#define TL_K_ROW_PAL8 TL_K_NONE
#endif
#if TL_FORMATS & 2
TL_KERNELS(pal4, TL_IDX4, TL_COL4, 16)
#define TL_K_ROW_PAL4 TL_K_ROW(pal4)
#else
#define TL_K_ROW_PAL4 TL_K_NONE
#endif
#if TL_FORMATS & 4
TL_KERNELS(rgb444, TL_IDX444, TL_COLD, 0)
#define TL_K_ROW_RGB444 TL_K_ROW(rgb444)
#else
#define TL_K_ROW_RGB444 TL_K_NONE
#endif
#if TL_FORMATS & 8
TL_KERNELS(rgb555, TL_IDX555, TL_COLD, 0)
#define TL_K_ROW_RGB555 TL_K_ROW(rgb555)
#else
#define TL_K_ROW_RGB555 TL_K_NONE
#endif

typedef int (*tl_kernel_fn)(tl_t *, uint16_t *, int, const void *, const uint16_t *, uint32_t, uint32_t, uint32_t, int, uint32_t);

/* The CRT grille (frank_line_t.pal_odd) on x2 and x4 lines, a page a line: a
 * slot is one source pixel, its two output pixels from two of the four
 * palettes tp (the active area's columns mod 4: tp[0], tp[1] on a slot at a
 * column 0 mod 4, tp[2], tp[3] at 2), encoded as a pair (tab_mix: DC-balanced
 * as hires pixels are). The key: the index, plus 256 on a column 2 slot of a
 * pitch-4 grille (g4 1; 0 at pitch 2, where tp[2], tp[3] are tp[0], tp[1]).
 * ph0: the phase of slot 0; sh: 1 at x2, 2 at x4. FRANK_VIDEO_GRILLE builds. */
#if FRANK_VIDEO_GRILLE && TL_PAIRS && (TL_SCALES & 0xa)
#define TL_KERNEL_G(NAME, IDX)                                                                           \
    TL_FN int NAME(tl_t *t, uint16_t *dst, int w, const void *px, const uint16_t *const *tp, uint32_t flags, \
                   uint32_t o, uint32_t base, uint32_t ph0, uint32_t g4, uint32_t sh) {                 \
        uint16_t *const map = t->map;                                                                    \
        const uint32_t tag = (uint32_t)t->gen << 10;                                                     \
        uint32_t key = 0xFFFFFFFFu, cur = 0;                                                             \
        int n = 0;                                                                                       \
        for (int s = 0; s < w; s++) {                                                                    \
            const uint32_t p = o + 2u * (uint32_t)s;                                                     \
            const uint32_t a = p >> sh, ia = IDX(a), ph = (ph0 + (uint32_t)s) & g4;                      \
            TL_LOOKUP(ia + (ph << 8), tl_enc_pair(t, TL_CUR_, tl_dim(tp[2 * ph][ia], flags),             \
                                                  tl_dim(tp[2 * ph + 1][ia], flags)));                   \
        }                                                                                                \
        return n;                                                                                        \
    }
typedef int (*tl_grille_fn)(tl_t *, uint16_t *, int, const void *, const uint16_t *const *, uint32_t, uint32_t,
                            uint32_t, uint32_t, uint32_t, uint32_t);
#if TL_FORMATS & 1
TL_KERNEL_G(tl_g_pal8, TL_IDX8)
#define TL_G_PAL8 tl_g_pal8
#else
#define TL_G_PAL8 NULL
#endif
#if TL_FORMATS & 2
TL_KERNEL_G(tl_g_pal4, TL_IDX4)
#define TL_G_PAL4 tl_g_pal4
#else
#define TL_G_PAL4 NULL
#endif
static const tl_grille_fn tl_grille[2] = {TL_G_PAL8, TL_G_PAL4};
#define TL_GRILLE 1
#else
#define TL_GRILLE 0
#endif
#define TL_K_ROW(FMT) {TL_K_X1(FMT), TL_K_X2(FMT), TL_K_X3(FMT), TL_K_X4(FMT), TL_K_X3_2(FMT)}
static const tl_kernel_fn tl_kernels[4][5] = {TL_K_ROW_PAL8, TL_K_ROW_PAL4, TL_K_ROW_RGB444, TL_K_ROW_RGB555};

/* the line's colours into the picture slots, each new one encoded into page
 * `page` (a page a line) or the frame's one page. frame_pal: the palette a
 * PAL8 / PAL4 line without its own takes. false: a format this build does not
 * take (the caller shows the border). */
static inline bool tl_active(tl_t *t, uint16_t *it, int page, const frank_line_t *ln, const uint16_t *frame_pal) {
    const tl_layout_t *L = &t->L;
    uint16_t *dst = it + L->blank + L->pic_x;
    const bool x3_2 = ln->xscale == FRANK_XSCALE_3_2;
    const int xs = x3_2 ? 1 : ln->xscale;
    const uint16_t *pal = ln->pal ? (const uint16_t *)ln->pal : frame_pal;
    if (ln->fmt > FRANK_PX_RGB555 || !ln->w || (xs != 1 && xs != 2 && xs != 3 && xs != 4)) return false;
    const tl_kernel_fn k = tl_kernels[ln->fmt][x3_2 ? 4 : xs - 1];
    if (!k) return false;   /* a format or scale this build left out */
    /* what the line has past src_x, in slots */
    const int have = (x3_2 ? (int)ln->w * 3 / 2 : (int)ln->w * xs) - L->src_x;
    int w = have > 0 ? have / 2 : 0;
    if (w > L->pic_w) w = L->pic_w;
    tl_fill(dst, w, L->pic_w, TL_E_BORDER);
    if (!w) return true;
#if TL_GRILLE
    if (ln->pal_odd && ln->fmt <= FRANK_PX_PAL4 && !x3_2 && (xs == 2 || xs == 4) && tl_grille[ln->fmt]) {
        const uint16_t *odd = (const uint16_t *)ln->pal_odd;
        const uint32_t np = ln->fmt == FRANK_PX_PAL4 ? 16 : 256;
        const bool g4 = (ln->flags & FRANK_LINE_GRILLE4) != 0;
        const uint16_t *const tp[4] = {pal, odd, g4 ? odd + np : pal, g4 ? odd + 2 * np : odd};
        tl_reset(t);
        tl_grille[ln->fmt](t, dst, w, ln->px, tp, ln->flags, (uint32_t)L->src_x, (uint32_t)(TL_FIXED + page * TL_PAGE),
                           (uint32_t)L->pic_x & 1, g4, xs == 4 ? 2 : 1);
        return true;
    }
#endif
#if TL_PER_LINE
    tl_reset(t);
    const int n = k(t, dst, w, ln->px, pal, ln->flags, (uint32_t)L->src_x, (uint32_t)(TL_FIXED + page * TL_PAGE), 0, 0);
    (void)n;   /* a page holds a line's slots (-1, the rest border, only past FRANK_HDMI_LUT_PIC_W) */
#else
    (void)page;
    if (ln->pal != t->last_pal) {   /* another palette: the keys mean other colours */
        t->last_pal = ln->pal;
        tl_reset(t);
    }
    const uint32_t key_off = ln->flags & FRANK_LINE_DIM2 ? 512 : ln->flags & FRANK_LINE_DIM ? 256 : 0;
    int n = k(t, dst, w, ln->px, pal, ln->flags, (uint32_t)L->src_x, TL_FIXED, t->n, key_off);
    if (n < 0) {   /* the page full in the middle of the line: forgotten, the
                    * line again with the page to itself (its keys fit: a page
                    * is 256 entries and more) */
        tl_reset(t);
        n = k(t, dst, w, ln->px, pal, ln->flags, (uint32_t)L->src_x, TL_FIXED, 0, key_off);
        if (n < 0) n = TL_PAGE;
    }
    t->n = n;
#endif
    return true;
}
