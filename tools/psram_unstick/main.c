/*
 * frank-sdk: psram_unstick (see CMakeLists.txt). Runs from RAM only: the flash
 * is what is in trouble.
 * SPDX-License-Identifier: MIT
 */
#include "hardware/gpio.h"
#include "hardware/structs/sysinfo.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"

int main(void) {
    const bool rp2350a = *((io_ro_32 *)(SYSINFO_BASE + SYSINFO_PACKAGE_SEL_OFFSET)) & 1u;
    /* every chip select the board file lists: a part on any of them lets go of the bus */
    static const uint8_t list[] = { FRANK_PSRAM_CS_LIST };
    for (unsigned i = 0; i < sizeof list; i++) {
        if (rp2350a && list[i] > 29u) continue;
        gpio_init(list[i]);
        gpio_set_dir(list[i], GPIO_OUT);
        gpio_put(list[i], 1);   /* deselect */
    }
    busy_wait_ms(200);
    reset_usb_boot(0, 0);       /* back to BOOTSEL: the flash loads verify again */
    while (1) tight_loop_contents();
}
