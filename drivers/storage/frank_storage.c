/*
 * frank-sdk — mount, timestamps, the "sd" console command.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "diskio.h"
#include "frank/platform.h"
#include "pico/stdlib.h"

static FATFS fs;

/* FAT timestamps: 2026-01-01 until a firmware with a clock (the Next's DS3231)
 * supplies its own get_fattime() */
__attribute__((weak)) DWORD get_fattime(void) {
    return ((DWORD)(2026 - 1980) << 25) | (1u << 21) | (1u << 16);
}

const char *frank_sd_driver(void) {
#if FRANK_SD_MODE_SDIO && !FRANK_SD_SPI_ONLY
    return "sdio";
#else
    return "spi";
#endif
}

static void cmd_sd(const char *args) {
    if (args[0] == 'b') {
#if FRANK_SD_MODE_SDIO && !FRANK_SD_SPI_ONLY
        extern void sd_bench(void);
        sd_bench();
#else
        printf("sd bench: SDIO only\n");
#endif
        return;
    }
    DWORD free_clusters;
    FATFS *f;
    FRESULT r = f_getfree("", &free_clusters, &f);
    if (r != FR_OK) {
        printf("sd (%s): not mounted (%d)\n", frank_sd_driver(), r);
        return;
    }
    const unsigned long long total = (unsigned long long)(f->n_fatent - 2) * f->csize * 512;
    const unsigned long long freeb = (unsigned long long)free_clusters * f->csize * 512;
    printf("sd (%s): %s, %llu MB, %llu MB free\n", frank_sd_driver(),
           f->fs_type == FS_EXFAT ? "exFAT" : f->fs_type == FS_FAT32 ? "FAT32" : "FAT", total >> 20, freeb >> 20);
    FFDIR d;
    FILINFO fi;
    if (f_opendir(&d, "/") == FR_OK) {
        int n = 0;
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0] && n++ < 20)
            printf("  %s%s %lu\n", fi.fname, (fi.fattrib & AM_DIR) ? "/" : "", (unsigned long)fi.fsize);
        f_closedir(&d);
    }
}

/* "~C put PATH SIZE~", then SIZE bytes: a file to the card (its folders
 * made), "+" for each 512 bytes written, so a UART console without flow
 * control keeps up (`frank put`; frank-dev's, from frank-ecat's) */
static void cmd_put(const char *a) {
    /* the size is the last word, the path all before it: a path may have spaces */
    char path[256];
    unsigned size;
    const char *sp = strrchr(a, ' ');
    const size_t pn = sp ? (size_t)(sp - a) : 0;
    if (!sp || !pn || pn >= sizeof path || sscanf(sp + 1, "%u", &size) != 1) {
        printf("PUT FAIL usage: put PATH SIZE\n");
        return;
    }
    memcpy(path, a, pn);
    path[pn] = 0;
    for (char *p = path + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            f_mkdir(path);
            *p = '/';
        }
    static FIL f;
    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        printf("PUT FAIL open %s\n", path);
        return;
    }
    printf("PUT READY %u\n", size);
    static uint8_t buf[512];
    unsigned got = 0, n = 0;
    uint32_t sum = 0;
    bool ok = true;
    while (got < size) {
        const int c = getchar_timeout_us(3000000);
        if (c < 0) {
            ok = false;
            break;
        }
        buf[n++] = (uint8_t)c;
        sum = sum * 31 + (uint8_t)c;
        got++;
        if (n == sizeof buf || got == size) {
            UINT w;
            if (f_write(&f, buf, n, &w) != FR_OK || w != n) {
                ok = false;
                break;
            }
            n = 0;
            frank_watchdog_feed();
            putchar('+');
            stdio_flush();
        }
    }
    f_close(&f);
    printf(ok ? "\nPUT OK %u %08lx\n" : "\nPUT FAIL at %u %08lx\n", got, (unsigned long)sum);
}

/* "~C get PATH~": a file from the card, as hex lines of 64 bytes between
 * "GET size" and "GET END sum" (the sum as put's; tools/download.py) */
static void cmd_get(const char *a) {
    while (*a == ' ') a++;
    static FIL f;
    if (f_open(&f, a, FA_READ) != FR_OK) {
        printf("GET FAIL open %s\n", a);
        return;
    }
    printf("GET %lu\n", (unsigned long)f_size(&f));
    static uint8_t buf[64];
    UINT n;
    uint32_t sum = 0;
    while (f_read(&f, buf, sizeof buf, &n) == FR_OK && n) {
        char line[2 * sizeof buf + 2];
        for (UINT i = 0; i < n; i++) {
            static const char hx[] = "0123456789abcdef";
            line[2 * i] = hx[buf[i] >> 4], line[2 * i + 1] = hx[buf[i] & 15];
            sum = sum * 31 + buf[i];
        }
        line[2 * n] = '\n', line[2 * n + 1] = 0;
        fputs(line, stdout);
        frank_watchdog_feed();
    }
    f_close(&f);
    printf("GET END %08lx\n", (unsigned long)sum);
}

FRESULT frank_sd_mount(void) {
    FRESULT fr = FR_NOT_READY;
    for (int attempt = 0; attempt < 6 && fr != FR_OK; attempt++) {
        fr = f_mount(&fs, "", 1);
        if (fr != FR_OK) {
            frank_watchdog_feed();
            sleep_ms(50 << attempt);
        }
    }
    printf("SD (%s): mount %s (%d)\n", frank_sd_driver(), fr == FR_OK ? "ok" : "FAILED", fr);
    frank_console_add("sd", cmd_sd, "the card: size, free space, the root directory; 'sd bench' (SDIO)");
    frank_console_add("put", cmd_put, "PATH SIZE: a file to the card, then SIZE bytes (frank put)");
    frank_console_add("get", cmd_get, "PATH: a file from the card as hex lines (frank get)");
    frank_usb_disk_init();      /* the "usb" command, where a stick can be (FRANK_USB_MSC) */
    return fr;
}
