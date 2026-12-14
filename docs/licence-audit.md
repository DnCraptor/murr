# Licence audit (phase 1, 2026-11-26)

frank-sdk is MIT.

**Decision (2026-11-26):** the author confirmed that all of this code is his, including the
pico-nes, pico-speccy, frank-msx and pico-infonesPlus lineage he maintains. Every file
below therefore goes into frank-sdk under MIT, and each gets the frank-sdk MIT header
when it is merged. Third-party code that keeps its own licence: FatFs (ChaN, BSD-1),
Elehobica SPI SD (BSD-2), SDIO_RP2350 (MIT), usb64 xinput (MIT), pico_hdmi (public domain).
Those keep their licence files next to them.

The table records where each driver came from.

**Open (2026-12-10, video-v2 phase 0):** two headers still carry the upstream licence
where the table says "own → MIT": `drivers/video/pio/hdmi_pio.c` (GPL-3.0-or-later) and
`drivers/video/vga_pio/vga_pio.c` (GPL-2.0-or-later, after vga-nextgen). vga_pio is a
rewrite of the Murmulator's driver by another author, so its header may be the right one;
hdmi_pio is the author's own. The author decides; nothing was changed here.
(2026-12-13: `vga_pio.c` is gone, replaced by `drivers/video/vga/vga_scan.c`, MIT: the row
below.)

| Driver | Origin | Upstream licence | Header today | Verdict |
|---|---|---|---|---|
| HSTX HDMI `psx_video`, `hstx_packet` | pico_hdmi | public domain | — | MIT OK |
| PIO HDMI `hdmi_pio` (quake2), `hdmi.c` (frank-dos, murm386) | frank-msx / pico-nes | GPL-3 | GPL-3 (quake2), none (dos) | own → MIT |
| frank-ecat HDMI | pico-speccy | GPL-3 | — | own → MIT |
| USB HID gamepad decoders (RIP parser, vendor layouts) | pico-speccy | GPL-3 | MIT | own → MIT |
| `xinput_host` | usb64 (Ryan Wendland) | MIT | MIT | MIT OK |
| NES pad | pico-infonesPlus | GPL-3 | MIT | own → MIT |
| VGA | pico-286 vga-nextgen (xrip) | MIT | MIT | MIT OK |
| VGA `vga_scan`, `vga_pwm.h` (video-v2 phase 5) | vga-nextgen's design (MIT); pico-amiga `src/pico/video_vga.c`, pico-speccy `vga_pwm.h` / `vga_hstx.c` | MIT (vga-nextgen); GPL-3 (pico-amiga, pico-speccy) | MIT | own → MIT |
| TV `drivers/video/tv/tv_rgb.c` (video-v2 phase 5) | pico-speccy `drivers/tv/tv.c` (the PIO programs, the DMA chain, the timing; the line loop rewritten) | GPL-3 (pico-speccy) | MIT | own → MIT |
| TFT `drivers/video/tft/tft_spi.c` (video-v2 phase 5) | pico-speccy `drivers/st7789/st7789.c` (the command list, the backlight, the pixel orders; the push split into rows) | GPL-3 (pico-speccy) | MIT | own → MIT |
| TFT `drivers/video/tft/tft_spi.pio` | pico-examples `st7789_lcd.pio` (Raspberry Pi), through pico-speccy | BSD-3 | BSD-3 | OK (its header kept) |
| PS/2 unified driver | unknown | ? | GPL-2+ | own → MIT |
| SDIO | SDIO_RP2350 (Rabbit Hole Computing) | MIT | MIT / GPL-3 wrapper | MIT OK (rewrap) |
| SPI SD (`sdcard.c`, `pio_spi`) | Elehobica | BSD-2 | BSD | OK |
| FatFs | ChaN | BSD-1 | — | OK |
| link, clocks, psram, platform, audio | own | — | GPL-2/3 | relicense to MIT |
| PIO LUT HDMI `hdmi_lut.c`, `tmds_lut.h`, `tmds_pio.h` (video-v2 phase 3, 2026-12-11) | pico-amiga `src/pico/video_pio.c`, `tmds_lut.h`, `tmds_pio.h` (the author's own; the scheme pico-speccy's `hdmi.c`) | GPL-3 (pico-amiga) | MIT | own → MIT |
| TMDS pair tables `tmds_pair.h` | pico-speccy (the balanced character pairs), through pico-amiga's `tmds_pair.h` | GPL-3 | MIT | own → MIT |
| the HDMI packets of the LUT (`hstx_packet.c`, shared with HSTX) | pico_hdmi | public domain | — | MIT OK |

Side finding: frank-dos and murm386 (MIT) ship the pico-nes-derived PIO HDMI driver.
