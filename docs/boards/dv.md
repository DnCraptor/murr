# Pimoroni Pico DV Demo Base, Pico Plus 2 (DVp2) — target `DV`

Generated from [`boards/dv.yaml`](../../boards/dv.yaml) by `tools/gen_boards.py`. Do not edit.

- **MCU:** RP2350B, role single
- **Covers:** Pimoroni Pico DV Demo Base
- **Flash:** 16M W25Q128JV
- **PSRAM:** 8M on CS GPIO47; probed in the order GPIO47 / 0 (a pin the package lacks is skipped)
- **Clocks:** CPU 504 MHz at 1.65 V, PSRAM ≤ 133 MHz, flash ≤ 66 MHz
- **Console:** USB CDC by default; UART1 TX GPIO20 / RX GPIO21
- **HDMI:** PIO on GPIO6-13 (clock pair GPIO6)
- **PIO:** ps2 → PIO0, sd → PIO0, video → PIO1, i2s → PIO2; PIO0 base 0, PIO1 base 0, PIO2 base 0

| GPIO | Function |
|---:|---|
| 5 | sd |
| 6 | video.hdmi / video.vga |
| 7 | video.hdmi / video.vga |
| 8 | video.hdmi / video.vga |
| 9 | video.hdmi / video.vga |
| 10 | video.hdmi / video.vga |
| 11 | video.hdmi / video.vga |
| 12 | video.hdmi / video.vga |
| 13 | video.hdmi / video.vga |
| 14 | ps2 |
| 15 | ps2 |
| 18 | sd |
| 19 | sd |
| 20 | console.uart |
| 21 | console.uart |
| 22 | sd |
| 25 | led |
| 26 | audio.i2s / audio.pwm |
| 27 | audio.i2s / audio.pwm |
| 28 | audio.i2s |
| 47 | psram |

Shared (a build uses one of each group): audio.i2s vs audio.pwm; video.hdmi vs video.vga

Sources: pico-amiga cmake/boards.cmake PICO_DV (run on the bench, 2026-10..12), src/pico/tmds_pio.h (lane order checked against pico-speccy's hdmi_pins_pio); pico-speccy cmake/board-pins.cmake PICO_DV, src/drivers/hdmi/hdmi.h (lane order)
