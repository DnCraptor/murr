/*
 * frank-sdk — the microSD card and FatFs.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 *
 * The driver follows the board: SPI (hardware SPI on the card's pins, else PIO
 * SPI) or 4-bit SDIO with the SPI driver as its fall-back (FRANK Next). Both
 * check every block's CRC and retry (frank-castle; SPI: SDCARD_READ_CRC,
 * SDCARD_READ_RETRIES). DMA never writes PSRAM: PSRAM buffers go through an
 * SRAM bounce buffer (frank-react). The SPI driver switches the card to high
 * speed (CMD6, SCK up to 50 MHz behind a CRC self-test; SDCARD_HIGH_SPEED,
 * sdcard_set_high_speed(), sdcard_reclock() after a clk_sys change: sdcard.h).
 * FatFs R0.16 with exFAT and long names; ffconf.h settings can be overridden
 * with compile definitions (FF_CODE_PAGE, FF_LFN_UNICODE, FF_FS_LOCK,
 * FF_STR_VOLUME_ID for "SD:" / "USB:", ...).
 *
 * With FRANK_USB_MSC (and a USB host) a USB stick on the host port is FatFs
 * volume 1 ("1:/..."), the card staying "" / "0:" (usb_msc.c, frank-linux's
 * usbmsc). It comes and goes: the firmware calls frank_usb_disk_poll() from
 * its main loop and acts on the answer.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ff.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mount the card at "" (0:), retrying with growing pauses (a card just
 * inserted, a slow one). Returns the FatFs result, FR_OK = 0. Adds the "sd"
 * console command. */
FRESULT frank_sd_mount(void);
const char *frank_sd_driver(void);   /* "sdio" or "spi" */

/* ---- a USB stick as volume 1 (FRANK_USB_MSC; without it: never present) ---- */

/* Adds the "usb" console command (state; 'usb eject'); frank_sd_mount calls it. */
void frank_usb_disk_init(void);
/* From the main loop, never from inside a FatFs call or an interrupt: mounts
 * a stick that was plugged in (1), unmounts one that was pulled (-1), else 0.
 * A stick without a usable file system is reported once and left alone. */
int frank_usb_disk_poll(void);
/* Unmount on request (every write is on the stick already when it returns);
 * the stick is then ignored until it is unplugged and plugged in again. */
void frank_usb_disk_eject(void);
bool frank_usb_disk_mounted(void);   /* "1:" is usable */
bool frank_usb_disk_present(void);   /* a device is enumerated (mounted or not) */
uint32_t frank_usb_disk_sectors(void);

#ifdef __cplusplus
}
#endif
