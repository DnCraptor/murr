/*
 * frank-sdk — a UART console started at run time (frank/platform.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * For a firmware built with FRANK_CONSOLE none whose log is a setting and whose
 * pins are its own (pico-amiga's Debug > UART log, its dbg_uart.c): a stdio
 * driver whose output goes into a ring, sent by the UART's TX interrupt on the
 * core that started it, so a printf does not wait for the wire (115200 baud is
 * 11.5 bytes a millisecond: a 300-byte log line took 26 ms through the SDK's
 * stdio_uart) unless the ring is full - then it waits for room, or, in an
 * interrupt, drops the rest. Input is read from the UART's 32-byte FIFO by
 * frank_console_poll(): the protocol ("~BOOT~", "~C help~") works over it.
 */
#include "frank/platform.h"

#include <stdlib.h>
#include <string.h>

#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/uart.h"
#include "pico/stdio/driver.h"
#include "pico/stdlib.h"

static uart_inst_t *uart;
static int tx_pin = -1, rx_pin = -1;
static uint32_t baud;
static char *ring;
static uint32_t mask;   /* ring size - 1 */
static bool ring_malloced;
static volatile uint32_t wr, rd;
static spin_lock_t *lock;
static bool on;

bool frank_console_uart_active(void) { return on; }

/* The FIFO filled from the ring; the TX interrupt on while the ring holds
 * more. Under the lock: the interrupt and a writer on either core call it. */
static void __not_in_flash_func(tx_fill)(void) {
    uart_hw_t *const hw = uart_get_hw(uart);
    uint32_t r = rd;
    while (r != wr && !(hw->fr & UART_UARTFR_TXFF_BITS)) hw->dr = (uint8_t)ring[r++ & mask];
    rd = r;
    if (r == wr) hw_clear_bits(&hw->imsc, UART_UARTIMSC_TXIM_BITS);
    else hw_set_bits(&hw->imsc, UART_UARTIMSC_TXIM_BITS);
}

static void __not_in_flash_func(tx_fill_locked)(void) {
    const uint32_t s = spin_lock_blocking(lock);
    tx_fill();
    spin_unlock(lock, s);
}

static void __not_in_flash_func(uart_isr)(void) { tx_fill_locked(); }

static inline bool in_irq(void) {
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    return (ipsr & 0x1FFu) != 0;
}

static void out_chars(const char *s, int n) {
    if (!on) return;
    const uint32_t size = mask + 1;
    for (int i = 0; i < n; i++) {
        while (wr - rd >= size) {   /* full: wait for room, or drop in an interrupt */
            if (in_irq()) goto out;
            tx_fill_locked();
        }
        ring[wr & mask] = s[i];
        __dmb();
        wr++;
    }
out:
    tx_fill_locked();
}

static int in_chars(char *buf, int len) {
    if (!on || rx_pin < 0) return PICO_ERROR_NO_DATA;
    int n = 0;
    while (n < len && uart_is_readable(uart)) buf[n++] = (char)(uart_get_hw(uart)->dr & 0xFF);
    return n ? n : PICO_ERROR_NO_DATA;
}

static stdio_driver_t drv = {
    .out_chars = out_chars,
    .in_chars = in_chars,
    .crlf_enabled = true,
};

/* The UART whose TX can be on this pin: GPIO 0 / 12 / 16 / 28 / 32 ... UART0,
 * 4 / 8 / 20 / 24 / 36 ... UART1 (the pin's function list). */
static uart_inst_t *uart_of(int pin) { return ((pin + 4) / 8) % 2 ? uart1 : uart0; }

bool frank_console_uart_start(int tx, int rx, uint32_t baud_rate, void *mem, uint32_t size) {
    if (on) return true;
    if (tx < 0 || size < 64 || (size & (size - 1))) return false;
    if (!mem) {
        mem = malloc(size);
        if (!mem) return false;
        ring_malloced = true;
    }
    if (!lock) lock = spin_lock_init((uint)spin_lock_claim_unused(true));
    ring = mem;
    mask = size - 1;
    wr = rd = 0;
    uart = uart_of(tx);
    tx_pin = tx;
    rx_pin = rx;
    baud = baud_rate;
    uart_init(uart, baud);
    gpio_set_function((uint)tx, GPIO_FUNC_UART);
    if (rx >= 0) {   /* idle high: an open line reads no break, no noise */
        gpio_pull_up((uint)rx);
        gpio_set_function((uint)rx, GPIO_FUNC_UART);
    }
    const uint irq = uart == uart0 ? UART0_IRQ : UART1_IRQ;
    irq_set_exclusive_handler(irq, uart_isr);
    irq_set_enabled(irq, true);
    on = true;
    stdio_set_driver_enabled(&drv, true);
    return true;
}

void frank_console_uart_move(void *mem, uint32_t size) {
    if (!on || !mem || size < 64 || (size & (size - 1))) return;
    const uint32_t s = spin_lock_blocking(lock);
    /* what the old ring holds, at most the new one's size, its newest bytes */
    uint32_t n = wr - rd;
    if (n > size) n = size;
    char *const dst = mem;
    for (uint32_t i = 0; i < n; i++) dst[i] = ring[(wr - n + i) & mask];
    char *const old = ring;
    ring = dst;
    mask = size - 1;
    rd = 0;
    wr = n;
    const bool was = ring_malloced;
    ring_malloced = false;
    spin_unlock(lock, s);
    if (was) free(old);
}

void frank_console_uart_flush(void) {
    if (!on) return;
    while (wr != rd) tx_fill_locked();
    uart_tx_wait_blocking(uart);
}

void frank_console_uart_reclock(void) {
    if (on) uart_set_baudrate(uart, baud);
}

void frank_console_uart_pins(void) {
    if (!on) return;
    gpio_set_function((uint)tx_pin, GPIO_FUNC_UART);
    if (rx_pin >= 0) gpio_set_function((uint)rx_pin, GPIO_FUNC_UART);
}
