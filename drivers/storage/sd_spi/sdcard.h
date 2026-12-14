/*
 * frank-sdk: the SPI microSD driver's pins, from the board file (boards/<id>.yaml
 * sd, or sd_spi_fallback on a board whose card is SDIO). Hardware SPI where the
 * card sits on an SPI block's pins, PIO SPI (the board's pio.sd) where not.
 */
#ifndef _SDCARD_H_
#define _SDCARD_H_

#include "pico.h"

#if defined(FRANK_HAS_SD_SPI_FALLBACK)
#define SDCARD_PIN_SPI0_SCK  FRANK_SD_SPI_FALLBACK_CLK
#define SDCARD_PIN_SPI0_MOSI FRANK_SD_SPI_FALLBACK_CMD
#define SDCARD_PIN_SPI0_MISO FRANK_SD_SPI_FALLBACK_DAT0
#define SDCARD_PIN_SPI0_CS   FRANK_SD_SPI_FALLBACK_DAT3
#elif defined(FRANK_SD_MODE_SPI)
#define SDCARD_PIN_SPI0_SCK  FRANK_SD_CLK
#define SDCARD_PIN_SPI0_MOSI FRANK_SD_CMD
#define SDCARD_PIN_SPI0_MISO FRANK_SD_DAT0
#define SDCARD_PIN_SPI0_CS   FRANK_SD_DAT3
#else
#error "sd_spi: the board has no SPI microSD (boards/*.yaml sd.mode)"
#endif

/* GPIO n's SPI function is on SPI((n / 8) % 2), as RX when n % 4 == 0, SCK at 2,
 * TX at 3: hardware SPI when the card's pins fit that, on one block. */
#define SDCARD_HW_PINS (SDCARD_PIN_SPI0_SCK % 4 == 2 && SDCARD_PIN_SPI0_MOSI == SDCARD_PIN_SPI0_SCK + 1 && \
                        SDCARD_PIN_SPI0_MISO % 4 == 0 && \
                        (SDCARD_PIN_SPI0_SCK / 8) % 2 == (SDCARD_PIN_SPI0_MISO / 8) % 2)
#if SDCARD_HW_PINS && !defined(FRANK_SD_FORCE_PIO)
#define SDCARD_SPI_BUS ((SDCARD_PIN_SPI0_SCK / 8) % 2 ? spi1 : spi0)
#else
#define SDCARD_PIO PIO_INSTANCE(FRANK_PIO_SD)
#define SDCARD_PIO_SM (-1)        /* claimed at init */
#endif

/* Build options (a firmware's compile definitions): SDCARD_CLK_FAST_MHZ (30,
 * default speed on the hardware-SPI path), SDCARD_HIGH_SPEED (1),
 * SDCARD_READ_CRC (1: every block read is CRC-checked), SDCARD_READ_RETRIES (5). */

#ifdef __cplusplus
extern "C" {
#endif

void disk_invalidate(void);

/* Liveness probe for callers that generate no I/O of their own (the OSD menu
 * can sit on screen for minutes). 1 = a card answered, 0 = gone — and in that
 * case the drive is flagged STA_NOINIT, so the next mount runs a full
 * CMD0/ACMD41 cycle, which a re-inserted (power-cycled) card requires. */
int sdcard_alive(void);

/* clk_sys changed (a firmware that changes clk_sys after the mount): re-derive the SPI clock for the
 * new rate. Without it the divider computed at boot keeps running, i.e. SCK is
 * scaled by new/old clock (252 -> 378 MHz put the PIO path at 30 MHz). */
void sdcard_reclock(void);

/* Enable/disable onboard LED (GPIO 25) blink on physical SD card access */
void sdcard_set_led_blink(int enable);

/* SD high-speed mode (CMD6, SCK up to 50 MHz; on the hardware-SPI path the
 * even dividers of clk_peri under that). Live in both directions on a mounted
 * card; default SDCARD_HIGH_SPEED (1). The driver only keeps a rate that passes its CRC16 self-test —
 * g_sd_hs_mode / g_sd_sck_hz (sdcard.c) say what it settled on. */
void sdcard_set_high_speed(int enable);

/* FatFS hooks (called from ff.c): tag emulator-internal scratch files (under
 * "/tmp/") at open so their I/O does not blink the onboard LED. fp is the FIL*
 * (opaque here). set_active announces the FIL a read/write is about to serve;
 * untag clears it on close. FatFS is single-threaded, so one active slot suffices. */
void sdcard_led_tag(const void *fp, const char *path);
void sdcard_led_untag(const void *fp);
void sdcard_led_set_active(const void *fp);

/* What the driver settled on: g_sd_hs_mode 0 = default speed, 0x80 = the card
 * has no high speed, 0x81 = none passed the self-test, else the program (PIO)
 * or the divider (SPI); g_sd_sck_hz the SCK now. Read errors (frank-castle). */
extern volatile uint8_t  g_sd_hs_mode;
extern volatile uint32_t g_sd_sck_hz;
extern volatile uint32_t sd_crc_errors, sd_token_errors, sd_retries;

#ifdef __cplusplus
}
#endif

#endif // _SDCARD_H_
