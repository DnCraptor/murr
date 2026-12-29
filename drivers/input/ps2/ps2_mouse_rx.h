/*
 * MURR — a PS/2 mouse's bytes put together into packets (ps2.c, from its
 * interrupt). Pure C: tests/ps2_mouse_test.c.
 *
 * SPDX-License-Identifier: MIT
 *
 * A packet is 3 bytes, 4 with a wheel, and nothing in the stream says where one
 * begins. A lost byte shifts all that follow, and a movement then reads as a
 * button held for good. Three things keep the reader in step:
 *   - a byte received damaged still counts: only its packet is thrown away;
 *   - after a pause the next byte is a packet's first;
 *   - what cannot be a packet is taken again from its second byte on.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The bytes of one packet come about 1 ms apart */
#define PS2_MOUSE_PAUSE_US 20000u

typedef struct {
    uint8_t packet[4];
    uint8_t n;              /* so many of its bytes are here */
    uint8_t id;             /* the mouse's: 0, 3 with a wheel, 4 also with buttons 4 and 5 */
    bool damaged;           /* one of them was not received right */
    uint32_t last_us;       /* when the last one came */
    uint32_t sync_errors;
} ps2_mouse_rx_t;

static inline bool ps2_mouse_is_packet(const ps2_mouse_rx_t *r) {
    const uint8_t status = r->packet[0], w = r->packet[3];
    if (!(status & 0x08)) return false;             /* always set */
    if ((status & 0xC0) == 0xC0) return false;      /* more than 255 counts both ways at once: rather a small negative movement */
    if (r->id < 3) return true;
    if (r->id == 4) return (w & 0xC0) == 0;
    return (w & 0xF8) == 0 || (w & 0xF8) == 0xF8;   /* the wheel: -8..7 */
}

/* One byte, or a negative number for a damaged one. True: r->packet is
 * complete, until the next call. */
static inline bool ps2_mouse_rx(ps2_mouse_rx_t *r, int data, uint32_t now_us) {
    const uint8_t size = r->id >= 3 ? 4 : 3;
    if (r->n >= size || now_us - r->last_us > PS2_MOUSE_PAUSE_US) r->n = 0;
    if (r->n == 0) r->damaged = false;
    r->last_us = now_us;
    if (data < 0) r->damaged = true;
    r->packet[r->n++] = (uint8_t)data;
    if (r->n < size || r->damaged) return false;
    if (ps2_mouse_is_packet(r)) return true;
    r->sync_errors++;
    for (uint8_t i = 1; i < size; i++) r->packet[i - 1] = r->packet[i];
    r->n--;
    return false;
}
