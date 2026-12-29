/*
 * MURR — drivers/input/ps2/ps2_mouse_rx.h checked on the host: a mouse that
 * moves with its left button held, and what a lost, a damaged and an extra byte
 * do to that.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ps2_mouse_rx.h"

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static ps2_mouse_rx_t rx;
static uint32_t now;
static int packets, wrong, buttons;     /* taken; with something the mouse did not send; the last one's */
static uint8_t sent[4];

static void byte(int b) {
    now += 1000;
    if (!ps2_mouse_rx(&rx, b, now)) return;
    packets++;
    buttons = rx.packet[0] & 7;
    if (memcmp(rx.packet, sent, rx.id >= 3 ? 4 : 3)) wrong++;
}
enum { FINE, LOST, DAMAGED, EXTRA };
/* One packet; `what` happens to its byte number `at` */
static void packet(int b, int dx, int dy, int wheel, int what, int at) {
    const int size = rx.id >= 3 ? 4 : 3;
    sent[0] = (uint8_t)(8 | b | (dx < 0) << 4 | (dy < 0) << 5);
    sent[1] = (uint8_t)dx;
    sent[2] = (uint8_t)dy;
    sent[3] = (uint8_t)wheel;
    for (int i = 0; i < size; i++) {
        if (what == EXTRA && i == at) byte(0x55);
        if (what == LOST && i == at) continue;
        byte(what == DAMAGED && i == at ? -2 : sent[i]);
    }
    now += 1000;
}
static void start(int id) {
    memset(&rx, 0, sizeof rx);
    rx.id = (uint8_t)id;
    packets = wrong = 0;
    buttons = -1;
}
static int some(void) { return rand() % 61 - 30; }

int main(void) {
    static const int ids[] = {0, 3, 4};
    for (int k = 0; k < 3; k++) {
        const int id = ids[k];

        /* ---- 1. nothing wrong: every packet, whatever it holds ---- */
        start(id);
        for (int i = 0; i < 5000; i++) packet(rand() & 7, rand() % 511 - 255, rand() % 511 - 255, id ? rand() % 8 : 0, FINE, 0);
        CHECK(packets == 5000 && !wrong && !rx.sync_errors, "id %d, a clean stream: %d packets, %d wrong", id, packets, wrong);

        /* ---- 2. a damaged byte costs its own packet and nothing else ---- */
        for (int at = 0; at < (id ? 4 : 3); at++) {
            start(id);
            for (int i = 0; i < 1000; i++) packet(1, some(), some(), 0, i % 10 == 5 ? DAMAGED : FINE, at);
            CHECK(packets == 900 && !wrong, "id %d, byte %d damaged: %d packets, %d wrong", id, at, packets, wrong);
        }

        /* ---- 3. a byte lost or one too many, then a pause: in step from there ---- */
        for (int what = LOST; what <= EXTRA; what += EXTRA - LOST)
            for (int at = 0; at < (id ? 4 : 3); at++)
                for (int i = 0; i < 1000; i++) {
                    start(id);
                    packet(1, some(), some(), 0, FINE, 0);
                    packet(1, some(), some(), 0, what, at);
                    now += 25000;
                    packets = wrong = 0;
                    packet(0, 0, 0, 0, FINE, 0);        /* the button let go */
                    CHECK(packets == 1 && !wrong && buttons == 0, "id %d, %s byte %d, then a pause: %d packets, %d wrong, buttons %d",
                          id, what == LOST ? "lost" : "extra", at, packets, wrong, buttons);
                }

        /* ---- 4. the same without any pause: with a wheel it finds the way back by itself ---- */
        if (id == 3) {
            int worst = 0;
            for (int i = 0; i < 20000; i++) {
                start(id);
                packet(1, some(), some(), 0, FINE, 0);
                packet(1, some(), some(), 0, i & 1 ? LOST : EXTRA, rand() & 3);
                int last = 0;
                for (int j = 1; j <= 200; j++) {
                    const int before = wrong, taken = packets;
                    packet(1, some(), some(), 0, FINE, 0);
                    if (wrong != before || packets == taken) last = j;
                }
                if (last > worst) worst = last;
            }
            printf("without a pause: in step after %d packets at most\n", worst);
            CHECK(worst < 50, "without a pause: %d packets out of step", worst);
        }
    }

    /* ---- 5. the time's wrap is no pause ---- */
    start(3);
    now = 0xFFFFFFFFu - 2500;
    rx.last_us = now;
    packet(1, 5, 5, 0, FINE, 0);
    CHECK(packets == 1 && !wrong, "the time wraps inside a packet");

    printf(failures ? "%d failures\n" : "ps2_mouse_rx: all right\n", failures);
    return failures != 0;
}
