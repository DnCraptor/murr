/*
 * frank-sdk — the PIO LUT HDMI back-end's pure C checked on the host:
 * drivers/video/pio/tmds_pio.h (the TMDS word tables) and tmds_lut.h (lines
 * as entry numbers through the entry window).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * From pico-amiga's host/tests/tmds_test.c. The tables are decoded the way a
 * receiver would: the pin patterns unpacked, every pair differential, the
 * 10-bit characters recovered and TMDS-decoded against the intended levels,
 * every pixel pair DC-balanced. Then random lines in every format, at every
 * scale, dimmed or not, through random windows, resolved through the window
 * must give exactly what a plain encoder gives; the blanking's entries sit
 * where the layout says for every row of the catalogue the LUT can take, at
 * every clock; a packet's nibbles are what HDMI 1.4b 5.2.3.4 lays out.
 *
 * Built four times (tests/CMakeLists.txt): the full build, Z0's lane order
 * and pair polarity, pico-speccy's knobs (5 pages, no direct colour, pairs)
 * and the one-page build.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tmds_lut.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t rnd(void) { static uint32_t s = 12345; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }

/* HDMI 1.4b table 5-6: the TERC4 characters (hstx_packet.c's) */
static const uint16_t terc4[16] = {0x29c, 0x263, 0x2e4, 0x2e2, 0x171, 0x11e, 0x18e, 0x13c,
                                   0x2cc, 0x139, 0x19c, 0x2c6, 0x28e, 0x271, 0x163, 0x2c3};
static const uint16_t ctrl[4] = {TMDS_CTRL_00, TMDS_CTRL_01, TMDS_CTRL_10, TMDS_CTRL_11};

/* ---- the receiver's side ---- */
static uint16_t lane_sym(const uint32_t w[2], int lane) {
    uint16_t s = 0;
    for (int t = 0; t < 10; t++) {
        const uint32_t pins = (w[t / 5] >> (6 * (t % 5) + tmds_lane_shift[lane])) & 3u;
        CHECK(pins == 1 || pins == 2, "lane %d t %d: pins %u not differential", lane, t, pins);
        /* the true bit: the second pin of an N/P pair, the first of a P/N one */
        s |= (uint16_t)((TMDS_PAIR_INVERTED ? pins >> 1 : pins & 1) << t);
    }
    return s;
}

static int tmds_decode(uint16_t s) {
    uint8_t d = (uint8_t)s;
    if (s & 0x200) d = (uint8_t)~d;
    uint8_t out = d & 1;
    for (int i = 1; i < 8; i++) {
        int b = ((d >> i) ^ (d >> (i - 1))) & 1;
        if (!(s & 0x100)) b ^= 1;
        out |= (uint8_t)(b << i);
    }
    return out;
}

/* The doubled and mixed tables; snap (the capture card mode): every character
 * balanced by itself, a doubled pixel one character twice, a mixed pair the
 * two levels exactly. Returns the mixed pairs' worst second-level deviation. */
static int tables_check(bool snap, uint32_t tab_r[16][4], uint32_t tab_gb[256][4], uint32_t mix[3][16][16][4]) {
    tmds_build_tables(tab_r, tab_gb, snap);
    for (int c = 0; c < 4096; c++) {
        uint32_t w[4];
        tmds_doubled(w, (uint32_t)c, tab_r, tab_gb);
        const int nib[3] = {c & 15, (c >> 4) & 15, (c >> 8) & 15};   /* lane 0 blue, 1 green, 2 red */
        for (int lane = 0; lane < 3; lane++) {
            const uint16_t a = lane_sym(w, lane), b = lane_sym(w + 2, lane);
            const int want = tmds_level(nib[lane], snap);
            CHECK(tmds_decode(a) == want, "colour %03X lane %d: first decodes %02X, want %02X", c, lane, tmds_decode(a), want);
            const int db = tmds_decode(b) - want;
            CHECK(db >= -1 && db <= 1, "colour %03X lane %d: second decodes %02X", c, lane, tmds_decode(b));
            CHECK(tmds_ones(a) + tmds_ones(b) == 10, "colour %03X lane %d: pair not DC-balanced", c, lane);
            if (snap) CHECK(a == b && tmds_ones(a) == 5, "snap: colour %03X lane %d: %03X %03X", c, lane, a, b);
        }
    }
    if (snap)
        for (int n = 0; n < 16; n++) {
            int d = tmds_level(n, true) - tmds_level(n, false);
            if (d < 0) d = -d;
            CHECK(d <= 2, "snap: nibble %X moves by %d", n, d);
        }
    tmds_build_mixed(mix, snap);
    int maxdev = 0;
    for (int lane = 0; lane < 3; lane++)
        for (int a = 0; a < 16; a++)
            for (int b = 0; b < 16; b++) {
                const uint32_t *w = mix[lane][a][b];
                const uint16_t ca = lane_sym(w, lane), cb = lane_sym(w + 2, lane);
                CHECK(tmds_decode(ca) == tmds_level(a, snap), "mixed %X/%X lane %d: first %02X", a, b, lane, tmds_decode(ca));
                int d = tmds_decode(cb) - tmds_level(b, snap);
                if (d < 0) d = -d;
                if (d > maxdev) maxdev = d;
                CHECK(d <= (snap ? 0 : 4), "mixed %X/%X lane %d: second off by %d", a, b, lane, d);
                CHECK(tmds_ones(ca) + tmds_ones(cb) == 10, "mixed %X/%X lane %d: not balanced", a, b, lane);
            }
    /* tmds_pair on equal and different neighbours */
    for (int i = 0; i < 64; i++) {
        const uint16_t l = (uint16_t)(i * 67 & 0xFFF), r = (i & 1) ? l : (uint16_t)(i * 151 & 0xFFF);
        uint32_t w[4];
        tmds_pair(w, l, r, tab_r, tab_gb, mix);
        const int pa[3] = {l & 15, (l >> 4) & 15, l >> 8};
        for (int lane = 0; lane < 3; lane++)
            CHECK(tmds_decode(lane_sym(w, lane)) == tmds_level(pa[lane], snap), "pair %d lane %d", i, lane);
    }
    return maxdev;
}

/* ---- the plain encoder: a line's output pixels, then its slots ---- */
/* the line's colour at source pixel k, as tl_active must see it */
static uint32_t src_colour(const frank_line_t *ln, const uint16_t *frame_pal, uint32_t k) {
    const uint16_t *pal = ln->pal ? ln->pal : frame_pal;
    uint32_t c;
    switch (ln->fmt) {
    case FRANK_PX_PAL8: c = pal[((const uint8_t *)ln->px)[k]]; break;
    case FRANK_PX_PAL4: c = pal[(((const uint8_t *)ln->px)[k >> 1] >> ((k & 1) ? 0 : 4)) & 15]; break;
    case FRANK_PX_RGB444: c = ((const uint16_t *)ln->px)[k] & 0xfff; break;
    default: {
        const uint32_t s = ((const uint16_t *)ln->px)[k];
        c = ((s >> 1) & 0xf) << 8 | ((s >> 6) & 0xf) << 4 | ((s >> 11) & 0xf);
    }
    }
    return tl_dim(c, ln->flags);
}

/* whether a pair of source pixels a, b may share a mixed slot in this build */
static bool pair_ok(const frank_line_t *ln, uint32_t a, uint32_t b) {
    if (!TL_PAIRS) return false;
    if (ln->fmt == FRANK_PX_PAL8) {
        const uint8_t *ix = ln->px;
        return (ix[a] | ix[b]) < TL_PAIR_IDX;
    }
    return ln->fmt == FRANK_PX_PAL4;
}

/* the output pixels of the line past src_x = 0: their source pixel index.
 * x1.5 is a, a, b per two source pixels; a line of odd width shows w * 3 / 2
 * output pixels (as the HSTX builder: its last pixel once). */
static int expand(const frank_line_t *ln, uint32_t *src_of) {
    int n = 0;
    if (ln->xscale == FRANK_XSCALE_3_2) {
        for (uint32_t k = 0; k < ln->w; k++) {
            src_of[n++] = k;
            if (!(k & 1)) src_of[n++] = k;
        }
        n = ln->w * 3 / 2;
    } else {
        for (uint32_t k = 0; k < ln->w; k++)
            for (int r = 0; r < ln->xscale; r++) src_of[n++] = k;
    }
    return n;
}

static int lut_check(const uint32_t tab_r[16][4], const uint32_t tab_gb[256][4], const uint32_t mix[3][16][16][4],
                     int rounds) {
    static tl_entry_t lut[TL_ENTRIES];
    static tl_t t;
    static uint16_t items[TL_LINE_MAX];
    static uint32_t src_of[4 * TL_MAX_W + 8];
    static uint8_t px8[TL_MAX_W], px4[TL_MAX_W / 2 + 1];
    static uint16_t px16[TL_MAX_W], frame_pal[256], own_pal[4][256];   /* a pool: a line's own palette is a new pointer */
    tl_init(&t, lut, tab_r, tab_gb, TL_PAIRS ? mix : NULL, terc4);
    /* 720x576 at 540's row: 864 x 625, 27 MHz; the whole active area */
    frank_timing_t tm = {27000000, 720, 12, 64, 68, 576, 5, 5, 39, 1, 1, 50, 17};
    tl_layout(&t, &tm);
    tl_fixed(&t, true, true, terc4);
    for (int i = 0; i < 256; i++) frame_pal[i] = (uint16_t)(rnd() & 0xfff);
    int lines = 0, refused = 0, paired = 0, grilled = 0;
    for (int n = 0; n < rounds; n++, lines++) {
        frank_line_t ln;
        memset(&ln, 0, sizeof ln);
        ln.fmt = (uint8_t)(n % 4);
        static const uint8_t scales[5] = {1, 2, 3, 4, FRANK_XSCALE_3_2};
        ln.xscale = scales[(n / 4) % 5];
        ln.flags = (uint8_t)((n / 20) % 3);   /* none, DIM, DIM2 */
        if (n % 97 == 0) {   /* another frame palette: the keys of a one-page build mean other colours */
            for (int i = 0; i < 256; i++) frame_pal[i] = (uint16_t)(rnd() & 0xfff);
            tl_reset(&t);
        }
        /* a line's own palette: new colours under a new pointer (a one-page
         * build tells palettes apart by the pointer: the one it last encoded
         * keeps its colours, as a firmware's row buffer does) */
        if (own_pal[n & 3] != t.last_pal)
            for (int i = 0; i < 256; i++) own_pal[n & 3][i] = (uint16_t)(rnd() & 0xfff);
        ln.pal = (n & 8) ? own_pal[n & 3] : NULL;
        ln.w = (uint16_t)(8 + rnd() % (ln.xscale == 1 ? 712 : ln.xscale == 2 ? 352 : 240));
        const int idx_max = (n & 16) ? 256 : TL_PAIR_IDX;   /* pairs need small indices */
        uint32_t v = 0;
        for (int x = 0; x < ln.w; x++) {   /* runs, as on a real screen */
            if (rnd() % 4 == 0) v = rnd();
            px8[x] = (uint8_t)(v % idx_max);
            px16[x] = (uint16_t)v;
            if (!(x & 1)) px4[x >> 1] = (uint8_t)(v << 4 & 0xf0);
            else px4[x >> 1] |= (uint8_t)(v & 15);
        }
        ln.px = ln.fmt == FRANK_PX_PAL8 ? (const void *)px8 : ln.fmt == FRANK_PX_PAL4 ? (const void *)px4 : (const void *)px16;
        /* the CRT grille: x2 and x4 palette lines, half of them, pitch 2 or 4 */
        static uint16_t odd[3 * 256];
        const uint32_t np = ln.fmt == FRANK_PX_PAL4 ? 16 : 256;
        /* (a build without FRANK_VIDEO_GRILLE gets pal_odd too, and must show pal alone) */
        const bool odd_on = ln.fmt <= FRANK_PX_PAL4 && (ln.xscale == 2 || ln.xscale == 4) && (n & 64);
        const bool gr = TL_GRILLE && odd_on;
        if (odd_on) {
            for (int i = 0; i < 3 * 256; i++) odd[i] = (uint16_t)(rnd() & 0xfff);
            ln.pal_odd = odd;
            if (n & 128) ln.flags |= FRANK_LINE_GRILLE4;
            grilled += gr;
        }
        /* the window: x and w even in the active area, src_x even */
        frank_window_t w;
        memset(&w, 0, sizeof w);
        w.x = (int16_t)((rnd() % 20) * 2);
        w.w = (int16_t)(((rnd() % 340) + 20) * 2);
        if (w.x + w.w > 720) w.w = (int16_t)(720 - w.x);
        if (w.w > TL_PIC_W) w.w = TL_PIC_W;   /* a page holds the widest picture's slots */
        w.src_x = (int16_t)((n & 32) ? (rnd() % 40) * 2 : 0);
        w.border = (uint16_t)(rnd() & 0xfff);
        tl_window(&t, &w);
        tl_set_border(&t, w.border);
        const int page = n % TL_PAGES;
        const bool vsync = n % 7 == 0;
        for (int s = 0; s < t.L.line; s++) items[s] = 0xFFFF;
        tl_blank(&t, items, vsync, true, false);
        tl_island_fixed(&t, items, TL_PK_NULL, vsync);
        tl_active_border(&t, items, true);
        const bool took = tl_active(&t, items, page, &ln, frame_pal);
        const int sc_bit = ln.xscale == FRANK_XSCALE_3_2 ? 16 : 1 << (ln.xscale - 1);
        const bool built = (TL_FORMATS >> ln.fmt & 1) && (TL_SCALES & sc_bit);
        CHECK(took == built, "line %d: fmt %d x%d took %d", n, ln.fmt, ln.xscale, took);
        if (!took) {
            tl_active_border(&t, items, false);
            refused++;
        }
        /* what each slot should carry */
        const int n_out = expand(&ln, src_of);
        const int have = n_out - w.src_x;
        int slots = have > 0 ? have / 2 : 0;
        if (slots > t.L.pic_w) slots = t.L.pic_w;
        uint32_t border[4];
        tmds_doubled(border, w.border, tab_r, tab_gb);
        for (int s = 0; s < t.L.line; s++) {
            CHECK(items[s] < TL_ENTRIES, "line %d slot %d: entry %u", n, s, items[s]);
            if (items[s] >= TL_ENTRIES) break;
            const uint32_t *e = lut[items[s]];
            const int x = s - t.L.blank - t.L.pic_x;
            if (s < t.L.blank) continue;
            if (!took || x < 0 || x >= slots) {
                CHECK(items[s] == TL_E_BORDER, "line %d slot %d: not the border (%u): fmt %d x%d w %d src_x %d took %d x %d slots %d have %d n_out %d pic %d+%d",
                      n, s, items[s], ln.fmt, ln.xscale, ln.w, w.src_x, took, x, slots, have, n_out, t.L.pic_x, t.L.pic_w);
                CHECK(!memcmp(e, border, 16), "line %d slot %d: border words", n, s);
                continue;
            }
            const uint32_t a = src_of[w.src_x + 2 * x], b = src_of[w.src_x + 2 * x + 1];
            const uint32_t ca = src_colour(&ln, frame_pal, a), cb = src_colour(&ln, frame_pal, b);
            uint32_t want[4];
            if (gr) {   /* the slot's two columns from their palettes */
                const uint32_t ix = ln.fmt == FRANK_PX_PAL8 ? ((const uint8_t *)ln.px)[a]
                                                            : (((const uint8_t *)ln.px)[a >> 1] >> ((a & 1) ? 0 : 4)) & 15u;
                const bool g4 = (ln.flags & FRANK_LINE_GRILLE4) != 0;
                const uint16_t *pal = ln.pal ? (const uint16_t *)ln.pal : frame_pal;
                const uint16_t *tp[4] = {pal, odd, g4 ? odd + np : pal, g4 ? odd + 2 * np : odd};
                const uint32_t col = 2u * (uint32_t)(t.L.pic_x + x);   /* the active area's column */
                tmds_pair(want, (uint16_t)tl_dim(tp[col & 3][ix], ln.flags), (uint16_t)tl_dim(tp[(col + 1) & 3][ix], ln.flags),
                          tab_r, tab_gb, mix);
            } else if (a == b || ca == cb || !pair_ok(&ln, a, b)) tmds_doubled(want, ca, tab_r, tab_gb);
            else {
                tmds_pair(want, (uint16_t)ca, (uint16_t)cb, tab_r, tab_gb, mix);
                paired++;
            }
            /* a doubled colour from a pair of equal indices is one entry either way */
            if (a != b && ca == cb && pair_ok(&ln, a, b)) {
                uint32_t alt[4];
                tmds_pair(alt, (uint16_t)ca, (uint16_t)cb, tab_r, tab_gb, mix);
                CHECK(!memcmp(alt, want, 16), "equal colours pair");
            }
#if TL_PER_LINE
            CHECK(items[s] >= TL_FIXED + page * TL_PAGE && items[s] < TL_FIXED + (page + 1) * TL_PAGE,
                  "line %d slot %d: entry %u off page %d", n, s, items[s], page);
#else
            CHECK(items[s] >= TL_FIXED, "line %d slot %d: entry %u not a colour", n, s, items[s]);
#endif
            if (memcmp(e, want, 16)) {
                int found = -1;
                for (int c = 0; c < 4096 && found < 0; c++) {
                    uint32_t d[4];
                    tmds_doubled(d, (uint32_t)c, tab_r, tab_gb);
                    if (!memcmp(d, e, 16)) found = c;
                }
                CHECK(0, "line %d (fmt %d x%d flags %d pal %d src_x %d) slot %d (x %d: src %u, %u, colours %03X %03X): entry %u holds %03X (n %d gen %d)",
                      n, ln.fmt, ln.xscale, ln.flags, ln.pal != NULL, w.src_x, s, x, a, b, ca, cb, items[s], found, t.n, t.gen);
                break;
            }
        }
#if !TL_PER_LINE
        CHECK(t.n <= TL_PAGE, "line %d: %d entries", n, t.n);
#endif
    }
    printf("  %d lines, %d refused (a format or scale left out), %d mixed slots, %d with a grille\n", lines, refused,
           paired, grilled);
    return lines;
}

/* ---- the fixed entries and the blanking's shape ---- */
static void fixed_check(const uint32_t tab_r[16][4], const uint32_t tab_gb[256][4], const uint32_t mix[3][16][16][4]) {
    static tl_entry_t lut[TL_ENTRIES];
    static tl_t t;
    tl_init(&t, lut, tab_r, tab_gb, mix, terc4);
    for (int pol = 0; pol < 4; pol++) {
        const bool hneg = pol & 1, vneg = pol & 2;
        tl_set_border(&t, 0x123);
        tl_fixed(&t, hneg, vneg, terc4);
        for (int vs = 0; vs < 2; vs++) {
            const int vl = vneg ? !vs : vs;
            for (int hs = 0; hs < 2; hs++) {
                const int hl = hneg ? !hs : hs;
                const uint32_t *e = lut[TL_E_CTRL(vs, hs)];
                CHECK(e[0] == e[2] && e[1] == e[3], "ctrl %d %d: the two pixels differ", vs, hs);
                CHECK(lane_sym(e, 0) == ctrl[vl << 1 | hl] && lane_sym(e, 1) == TMDS_CTRL_00 && lane_sym(e, 2) == TMDS_CTRL_00,
                      "ctrl pol %d vs %d hs %d: %03X %03X %03X", pol, vs, hs, lane_sym(e, 0), lane_sym(e, 1), lane_sym(e, 2));
            }
            const int hl = hneg ? 0 : 1;   /* inside hsync */
            for (int k = 0; k < 4; k++) {
                const uint32_t *e = lut[TL_E_PRE(vs, k)];
                CHECK(lane_sym(e, 0) == ctrl[vl << 1 | hl] && lane_sym(e, 1) == TMDS_CTRL_01 && lane_sym(e, 2) == TMDS_CTRL_01,
                      "island preamble pol %d vs %d k %d", pol, vs, k);
            }
            const uint32_t *g = lut[TL_E_PRE(vs, 4)], *p = lut[TL_E_POST(vs)];
            CHECK(!memcmp(g, p, 16), "guard bands differ");
            CHECK(lane_sym(g, 0) == terc4[0xC | vl << 1 | hl] && lane_sym(g, 1) == 0x133 && lane_sym(g, 2) == 0x133,
                  "island guard pol %d vs %d", pol, vs);
        }
        const int vl0 = vneg ? 1 : 0, hl0 = hneg ? 1 : 0;   /* both syncs inactive */
        for (int k = 0; k < 4; k++) {
            const uint32_t *e = lut[TL_E_LEAD(k)];
            CHECK(lane_sym(e, 0) == ctrl[vl0 << 1 | hl0] && lane_sym(e, 1) == TMDS_CTRL_01 && lane_sym(e, 2) == TMDS_CTRL_00,
                  "video preamble pol %d k %d", pol, k);
        }
        const uint32_t *vg = lut[TL_E_LEAD(4)];
        CHECK(lane_sym(vg, 0) == 0x2cc && lane_sym(vg, 1) == 0x133 && lane_sym(vg, 2) == 0x2cc, "video guard pol %d", pol);
        uint32_t b[4];
        tmds_doubled(b, 0x123, tab_r, tab_gb);
        CHECK(!memcmp(lut[TL_E_BORDER], b, 16), "border pol %d", pol);
        /* a packet: nibbles laid out as HDMI 1.4b 5.2.3.4, into 16 entries */
        uint8_t hdr[4], sp[4][8], nib[32][3];
        for (int i = 0; i < 4; i++) hdr[i] = (uint8_t)rnd();
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 8; i++) sp[j][i] = (uint8_t)rnd();
        for (int vs = 0; vs < 2; vs++) {
            const uint32_t sync = tl_sync(&t, vs);
            CHECK(sync == (uint32_t)((vneg ? !vs : vs) << 1 | (hneg ? 0 : 1)), "sync bits pol %d vs %d: %u", pol, vs, sync);
            tl_packet_nibbles(nib, hdr, sp, sync);
            for (int c = 0; c < 32; c++) {
                const uint32_t hbit = (hdr[c >> 3] >> (c & 7)) & 1;
                CHECK(nib[c][0] == (sync | hbit << 2 | (c ? 8 : 0)), "packet char %d lane 0: %X", c, nib[c][0]);
                uint32_t l1 = 0, l2 = 0;
                for (int j = 0; j < 4; j++) {
                    l1 |= ((sp[j][(2 * c) >> 3] >> ((2 * c) & 7)) & 1u) << j;
                    l2 |= ((sp[j][(2 * c + 1) >> 3] >> ((2 * c + 1) & 7)) & 1u) << j;
                }
                CHECK(nib[c][1] == l1 && nib[c][2] == l2, "packet char %d lanes 1, 2: %X %X want %X %X", c, nib[c][1], nib[c][2], l1, l2);
            }
            tl_packet_fixed(&t, TL_PK_AVI, vs, nib);
            for (int k = 0; k < 16; k++) {
                const uint32_t *e = lut[TL_E_PK(TL_PK_AVI, vs, k)];
                for (int h = 0; h < 2; h++)
                    for (int lane = 0; lane < 3; lane++)
                        CHECK(lane_sym(e + 2 * h, lane) == terc4[nib[2 * k + h][lane]], "packet entry %d char %d lane %d", k, h, lane);
            }
            uint16_t items[TL_LINE_MAX];
            tl_island_audio(&t, items, 3, nib);
            for (int k = 0; k < 16; k++)
                CHECK(!memcmp(lut[TL_E_AUDIO(3, k)], lut[TL_E_PK(TL_PK_AVI, vs, k)], 16) && items[t.L.fp + 5 + k] == TL_E_AUDIO(3, k),
                      "audio entry %d", k);
        }
    }
}

/* every row of the catalogue the LUT takes, at every clock: its layout and
 * the blanking of a line in it, plain and DVI, vsync and not */
static int layout_check(const uint32_t tab_r[16][4], const uint32_t tab_gb[256][4], const uint32_t mix[3][16][16][4]) {
    static tl_entry_t lut[TL_ENTRIES];
    static tl_t t;
    static uint16_t items[TL_LINE_MAX];
    tl_init(&t, lut, tab_r, tab_gb, mix, terc4);
    static const unsigned clocks[] = {252, 378, 504, 540};
    int rows = 0;
    for (int m = 0; m < FRANK_MODE_COUNT; m++)
        for (unsigned c = 0; c < 4; c++) {
            frank_timing_t tm;
            if (!frank_video_timing(m, FRANK_VB_PIO_LUT, clocks[c], &tm)) continue;
            const bool fits = tm.h_active <= TL_MAX_W;
            CHECK(tl_timing_ok(&tm) == fits, "%s at %u: timing_ok %d", frank_mode_name(m), clocks[c], tl_timing_ok(&tm));
            if (!fits) continue;
            rows++;
            tl_layout(&t, &tm);
            tl_fixed(&t, tm.hsync_neg, tm.vsync_neg, terc4);
            const tl_layout_t *L = &t.L;
            CHECK(L->line == frank_timing_h_total(&tm) / 2 && L->line <= TL_LINE_MAX && L->fp + TL_ISLAND_N <= L->sync_end &&
                  L->sync_end + 5 <= L->blank && L->pic_x == 0 && L->pic_w == tm.h_active / 2 && L->blank + L->pic_w == L->line,
                  "%s at %u: layout %d %d %d %d %d %d", frank_mode_name(m), clocks[c], L->line, L->fp, L->sync_end, L->blank, L->pic_x, L->pic_w);
            for (int kind = 0; kind < 8; kind++) {
                const bool vs = kind & 1, active = kind & 2, dvi = kind & 4;
                for (int s = 0; s < L->line; s++) items[s] = 0xFFFF;
                tl_blank(&t, items, vs, active, dvi);
                if (!dvi) tl_island_fixed(&t, items, TL_PK_ACR, vs);
                if (active) tl_active_border(&t, items, false);
                else tl_active_blank(&t, items, vs);
                int bad = 0;
                for (int s = 0; s < L->line; s++) {
                    uint16_t want;
                    if (s < L->fp) want = TL_E_CTRL(vs, 0);
                    else if (dvi) want = s < L->sync_end ? TL_E_CTRL(vs, 1) : s < L->blank ? TL_E_CTRL(vs, 0) : active ? TL_E_BORDER : TL_E_CTRL(vs, 0);
                    else if (s < L->fp + 5) want = TL_E_PRE(vs, s - L->fp);
                    else if (s < L->fp + 21) want = TL_E_PK(TL_PK_ACR, vs, s - L->fp - 5);
                    else if (s == L->fp + 21) want = TL_E_POST(vs);
                    else if (s < L->sync_end) want = TL_E_CTRL(vs, 1);
                    else if (s < L->blank - (active ? 5 : 0)) want = TL_E_CTRL(vs, 0);
                    else if (s < L->blank) want = TL_E_LEAD(s - L->blank + 5);
                    else want = active ? TL_E_BORDER : TL_E_CTRL(vs, 0);
                    if (items[s] != want) bad++;
                }
                CHECK(!bad, "%s at %u kind %d: %d slots off", frank_mode_name(m), clocks[c], kind, bad);
            }
        }
    return rows;
}

int main(void) {
    static uint32_t tab_r[16][4], tab_gb[256][4], mix[3][16][16][4];
    printf("tmds_lut_test: pages %d, direct %d, pairs %d, rgb_not_bgr %d, invert_pairs %d, max_w %d, entries %d, keys %d\n",
           TL_PAGES, TL_DIRECT, TL_PAIRS, FRANK_VIDEO_HDMI_RGB_NOT_BGR, FRANK_VIDEO_HDMI_INVERT_PAIRS, TL_MAX_W, TL_ENTRIES, TL_KEYS);
    tables_check(true, tab_r, tab_gb, mix);
    const int lines_snap = lut_check(tab_r, tab_gb, mix, 600);
    const int maxdev = tables_check(false, tab_r, tab_gb, mix);
    for (int vs = 0; vs < 2; vs++)
        for (int hs = 0; hs < 2; hs++) {
            uint32_t w[2];
            tmds_ctrl_words(vs, hs, w);
            CHECK(lane_sym(w, 0) == ctrl[(vs << 1) | hs], "ctrl vs %d hs %d lane 0", vs, hs);
            CHECK(lane_sym(w, 1) == TMDS_CTRL_00 && lane_sym(w, 2) == TMDS_CTRL_00, "ctrl lanes 1/2");
            CHECK(!(w[0] >> 30) && !(w[1] >> 30), "bits 30/31 must stay clear");
        }
    const int lines = lut_check(tab_r, tab_gb, mix, 3000);
    fixed_check(tab_r, tab_gb, mix);
    const int rows = layout_check(tab_r, tab_gb, mix);
    if (fails) {
        printf("tmds_lut_test: %d failures\n", fails);
        return 1;
    }
    printf("tmds_lut_test: 4096 doubled colours, 3x256 mixed pairs (2nd within +-%d), 4 control states, %d lookup lines"
           " (%d snapped), the fixed entries at 4 polarities, %d rows of the catalogue laid out OK\n",
           maxdev, lines, lines_snap, rows);
    return 0;
}
