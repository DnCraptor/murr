# Provenance

Where each frank-sdk file came from: which copy in which repo was the base,
and which fixes from the other copies were merged in. The variant tables are
in [inventory.md](inventory.md) (`tools/inventory.py`).

## Boards

| frank-sdk | Source of the pins | Notes |
|---|---|---|
| `boards/m2.yaml` | frank-test `core/board_table.c` PINS_* conventions (netlist); frank-dos `BOARD_M2` | clocks: frank-quake2 diag tuning (PSRAM 168 MHz RXDELAY 6, flash 126 MHz RXDELAY 5) |
| `boards/na.yaml` (was nx.yaml) | frank-test `FRANK_BOARD_NEXT`; frank-dos `BOARD_NX`, `boards/frank_next_master.h` | PIO plan from frank-dos (SDIO PIO0, HDMI+I2S PIO1, link PIO2 base 16) |
| `boards/nb.yaml` | frank-lab `frank_next2` netlist (rev 2.xx, unbuilt) | rev A's clocks and PIO plan: the same MCU, flash and PSRAM parts |
| `boards/sl.yaml` | frank-test "Core 2 / FRANK Next (slave)"; frank-react `drivers/link/link_pins.h` | one file for three pin-identical slaves |
| `boards/fz.yaml` | frank-test `FRANK_BOARD_Z0`, `boards/frank_z0.h` | FRANK Z0. Clocks untuned (378 MHz) |
| `boards/z0.yaml` | frank-quake2 (`BOARD_VARIANT=Z0`), frank-dos `BOARD_Z2`, `drivers/hdmi/hdmi.h` lane order | Waveshare RP2350-PiZero |

| `boards/fleet/*.yaml` | frank-test `core/board_table.c` at 239a330 (netlist-derived), imported with its comments | Z0pa's accessory pins to frank-dos's wiring and its PIO-USB socket (the user's decision, 2026-11-26) |
| `fleet/include/*.h`, `fleet/fleet.c` | frank-test `core/board_desc.h`, `frank_caps.h`, `video_mode.h`, the lookups of `board_table.c` | unchanged |

## Platform

| frank-sdk | Base | Merged in |
|---|---|---|
| `platform/psram.c` | frank-dos `drivers/psram/psram_init.c` (interrupts off in direct mode, ID read, size detection, fall-back to 84/66/33 MHz with a cap) | per-board `FRANK_PSRAM_RXDELAY` (frank-war2/quake2/blood); `FRANK_PSRAM_COOLDOWN` (frank-diablo used 3, the other nine repos 1; default 1); reset to SPI mode before the QPI enable (frank-shadowwarrior); RXDELAY clamped to its 3 bits |
| `platform/clocks.c` | frank-duke3d `common/platform/clocks.c` (XIP-cache flush and the voltage back to 1.10 V as the first runtime init, the safe flash timing before the SDK's 150 MHz, `/5` RXDELAY 3 across the PLL switch, clocks back to the boot state before a restart) | frank-dos's flash RXDELAY rule (the overflow past divider 7 fixed by scaling boot2's delay, xrip's rule) and the Quad Enable fix-up; clk_peri at about 126 MHz from any clk_sys |
| `platform/flash_config.[ch]`, `flash_timing.h` | xrip/pico-386 `drivers/flash-config` (799df1d) through frank-dos, MIT | unchanged |
| `platform/recovery.c` | frank-ecat `platform/platform.c` (reboot with core 1 forced off and PSRAM to SPI, crash capture, crumbs, stall watcher, profiler, safe mode → BOOTSEL) | frank-diablo's boot guard (3 failed boots → BOOTSEL) and the "reboot asked for from" record; frank-duke3d's `frank_clocks_for_reboot` in the reboot path; stall thresholds 1 s / ring from 0.5 s (a 2 s firmware watchdog fired before the 2 s threshold, so no PC was recorded: found on the Next 2026-11-26) |
| `platform/console.c` | frank-ecat `platform_uart_cmd` (`~BOOT~ ~RST~ ~VERB~ ~PROF~ ~C~`), frank-diablo `platform_console_poll` | new: a command table with `help`, and `OK <name>` after each command for scripts |
| `platform/heap.c` | frank-ecat `platform/ecat_malloc.c` (two dlmalloc mspaces, the spinlock with interrupts on, the C++ exception kept out of PSRAM) | board-agnostic PSRAM size; `psram_heap.c`'s game-specific tile cache left out |
| `platform/dlmalloc.c` | identical in all 8 repos (Doug Lea 2.8.6, public domain) | `dlmalloc_frank.c` sets the options |
| `platform/init.c` | frank-diablo `platform_early_init` (constructor 101: PSRAM before any C++ constructor) | core-1 guard (frank-blood: SDK 2.2 re-runs `.preinit_array` on core 1) |
| `ld/memmap_frank.ld` | pico-sdk 2.2.0 `memmap_default.ld` | frank-diablo/quake2: PSRAM sections, the 32 KB main stack (frank-blood), `mem*` from libc.a and libg.a and the 64-bit divisions in RAM |

## Drivers

| frank-sdk | Base | Merged in |
|---|---|---|
| `drivers/video/hstx/` | frank-react `drivers/hdmi` (pico_hdmi's psx_video, public domain: 640x480 and 800x600 switchable at run time, resync and FIFO counters) | frank-diablo's `psxv_beam_line()`; pins checked against the board file at compile time |
| `drivers/video/pio/` | frank-quake2 `drivers/hdmi_pio` (the only PIO HDMI that locks on the Waveshare PiZero, per frank-ecat's bench notes) | pins, lane order and PIO instance from the board file; its tables first in SCRATCH_X/Y (`ld/memmap_frank.ld`, as frank-quake2's script) |
| `drivers/video/murm/` | murm386 `drivers/hdmi` (branch `jit32`, 2026-12-03, MIT: the Murmulator's classic PIO HDMI; plain DVI, no data islands, preambles or guard bands, which older DVI monitors take where the other two lose the picture) | the emulator's renderers, OSD, 800x600 and HSTX paths left out: frank_video's rows in, its TMDS table, control symbols, DMA chain and 800x525 timing kept as they are; a picture's 252..255 by nearest colour (its remap); pins, lane order and PIO instance from the board file; an 8-pin variant (the clock in the data) for a board with its own pair order (OL), new |
| `drivers/video/frank_video.c` | new | one 320x240 8-bit mode over every output; HDMI audio as a 44.1 kHz ring (averaged 4:1 for hdmi_pio's 11025 Hz source); DVI mode on both HDMI back-ends (hdmi_pio's island slot filled with sync symbols, new); on HSTX the line builder (`migrations/video-v2.md`): a window with a border, PAL8 / PAL4 / RGB444 / RGB555 lines with their own palette, scanline dimming, a row's lines built once, 16-bit DMA doubling kept for even windows; 32 / 44.1 / 48 kHz HDMI audio |
| `drivers/video/pio/hdmi_lut.c`, `tmds_lut.h`, `tmds_pio.h`, `tmds_pair.h` (the LUT HDMI back-end, video-v2 phase 3) | pico-amiga `src/pico/video_pio.c`, `tmds_lut.h`, `tmds_pio.h`, `tmds_pair.h` (pico-speccy's PIO HDMI scheme: a line of entry numbers through a DMA chain and a converter state machine; pico-amiga's palette per line) | split into the scanout (`hdmi_lut.c`: the DMA chain, the serializer and converter programs from `hdmi_pio`'s opcodes, the line IRQ, four line buffers, `hdmi_lut_pump`) and the pure-C line builder (`tmds_lut.h`: `frank_line_t` in any 12-bit format at x1 / x1.5 / x2 / x3 / x4, dimmed, a kernel per format and scale, the window laid out from a catalogue row); the HDMI packets from `hstx_packet.c`; the three size knobs (`FRANK_HDMI_LUT_PAGES / DIRECT / PAIRS`); a stall-free start (the serializer's FIFO filled before it runs); the pins, lane order and PIO instance from the board file; the entry window in `.bss.frank_video_lut` at ORIGIN(RAM) through `ld/frank_ram_first.ld`; `tests/tmds_lut_test.c` (pico-amiga's `build-host/tmds_test`) decodes the tables like a receiver and checks every format, scale and layout against a plain encoder |
| `drivers/video/frank_video_modes.c` | new (pico-amiga `src/pico/video_modes.c` and pico-speccy `video_mode_table.h`: their proven rows) | the catalogue of output modes per back-end and clk_sys (`frank_video_timing`), the back-ends' clock rules, a row fitted to an emulated frame period (pico-speccy's `graphics_big_mode_fit`); pure C, tested on the host (`tests/`) |
| `drivers/video/hstx/` (frank-sdk) | — | the mode is any catalogue row at the running clk_sys (`psxv_set_timing`: clk_hstx = clk_sys / 1..4 by an integer divider, sync polarity per axis, the VIC and the picture aspect in the AVI InfoFrame); RGB444 beside BGR555 (`psxv_set_pixel_format`); a line counter (`psxv_lines`). The RAW_REPEAT blanking stays as the bench verified it on NX; pico-amiga's "no RAW_REPEAT" rule (a PCp2 / MURM2 failure) is an open bench point |
| `drivers/video/disphstx/` | frank-nes `drivers/disphstx` (Miroslav Nemecek's DispHSTX, PicoLibSDK; VGA over the HSTX with time dithering) | run on the calling core with an idle hook (`DispHstxVgaRunHere`); its DMA interrupt moved to DMA_IRQ_2 (it writes the shared vector table, frank_audio has DMA_IRQ_1); trimmed to the 8-bit pattern format, one strip, 640 pixels (30 KB of SRAM to 12); `clk_sys` stays the firmware's, `clk_hstx` 252 or 126 MHz from it; a line hook (`DispHstxVgaLineHook`: frank_video fills the row ring from the interrupt, the idle loop fell behind a busy core 1), the frame-to-frame palette swap switchable (`DispHstxVgaFrameDither`: off in frank_video, every row is two lines anyway, and it shimmered), a late-interrupt counter (`DispHstxVgaLate`). Replaces frank-test's pico_vga, which missed its ~280 ns line deadline under frank-sdk and never locked |
| `drivers/video/vga_pio/` | quakegeneric `drivers/vga-nextgen` (the Murmulator's PIO VGA, GPL-2.0) | rewritten for frank/video.h: whole 800-pixel lines with their syncs, a control DMA channel, a line of slack per interrupt; any pin base (M1's GPIO6) |
| `drivers/video/composite/` | frank-test `drivers/tv` (murmnes / frank-msx tv-software, PAL/NTSC over PIO) | built as frank-test builds it (`composite_tv.c`); fixed `sm_config_set_clkdiv(PIO->sm, ...)`, which wrote SM0's CLKDIV register whatever the video's state machine; rows from a callback, a vsync per field, PAL/NTSC switch, its symbols renamed `tv_*` (`tv_rename.h`); 504 MHz only |
| `drivers/storage/sd_spi/` | frank-diablo `drivers/sdcard` (frank-castle's block CRC-16 check, retries, card re-init; configurable clock) | pins from the board; hardware SPI when the pins fit an SPI block, PIO SPI otherwise; the SPI fall-back for SDIO renamed by a wrapper (frank-dos's compile definitions do not reach interface sources) |
| `drivers/storage/sdio/` | frank-dos `drivers/sdio` (SDIO_RP2350, Rabbit Hole Computing, MIT; frank-react's card layer with bounce buffer and cache) | PIO and pins from the board |
| `drivers/storage/fatfs/` | FatFs R0.15 w/patch1 (8 repos; frank-dos/murm386 had R0.14b) | `ffconf.h`'s fleet-differing settings overridable |
| `drivers/audio/i2s.c` | frank-diablo / frank-quake2 ping-pong DMA I2S | PIO2's pin function |
| `drivers/audio/tlv320.c` | frank-dos | unchanged |
| `drivers/audio/frank_audio.c` | new; the I2S/PWM probe is frank-dos's `testPins` (`platform/test_pins.c`) | PWM by DMA paced by the PWM wrap, one slice or two (frank-dos drove it from a timer IRQ per sample) |
| `drivers/input/usbhid/` | frank-war2 / frank-castle (XInput, the report parser, pad layouts) | frank-dos's PIO-USB host init, `tusb_config.h` (hub, 8 HID, CDC device) and dual-role `usb_console.c`; pico-speccy's `usb_hcd_router.c` and HCD wrappers (both ports as hosts); a previous keyboard report per HID interface |
| `drivers/input/ps2/` | frank-dos unified PS/2 (keyboard and mouse on one PIO) | new `ps2_set2.c`: set-2 codes to HID usages with the murmulator library's tables |
| `drivers/input/nespad/` | frank-dos | PIO from the board |
| `drivers/input/pio_usb/` | Pico-PIO-USB (sekigon-gonnoc, MIT) at c55e698 (0.7.3 and the Nov 2026 ACK changes: the receiver parked before each transaction, armed at our own EOP, FS ACK preloaded), through frank-dos | frank-386's no-response watchdog and presence probe, the SOF-only keepalive frame for flash writes, an overlong packet dropped, overridable pool sizes; upstream's packet capture (GPL-2.0) left out |
| `drivers/input/tinyusb/` | TinyUSB 0.21.0 as vendored by pico-speccy at 712a87f5, with its patches ([VENDORED.md](../drivers/input/tinyusb/VENDORED.md)) | `src/portable` cut to the RP2040/RP2350 drivers |
| `drivers/link/` | frank-blood / frank-amiga `common/link` (superset of frank-react's: resync, idle check, async bulk) | generic `link_proto.h` (its game's operations taken out); `frank_link.c`: HELLO with the clock check, ECHO soak, REBOOT |
| `host/` | frank-dos `host/ff_host.c`, `host_dir.c` (FatFs on a host directory) | new SDL2 implementation of the APIs |
| `tools/psram_unstick` | frank-react's recipe (its program was lost), rebuilt | RAM-only (no_flash) |

## Verified on hardware

| Date | Board | What |
|---|---|---|
| 2026-11-26 | NX (FRANK Next master) | `examples/hello`: 504 MHz at 1.65 V, flash /8 RXDELAY 7 (`60007708`), PSRAM 8 MB ID 0D 5D; 20/20 warm `~RST~` reboots with PSRAM intact; `~C hang~` → watchdog → safe mode (stage, arg, stall PCs resolving to the hanging line) → BOOTSEL → `picotool load` with nobody at the board |
| 2026-11-26 | NX | `examples/video`: HSTX 640x480@60 locked on the MS2109 capture (bars, ramp, moving box between grabs); firmware counts 59.98 fps and exactly 44100 HDMI audio frames a second. The capture stick's pitch is off by +4..9 % and differs per frequency: the stick, not the firmware (frank-dos saw it 8 % low) |
| 2026-11-26 | NX | `examples/diag`: SDIO card FAT32 mounted, 1 MB write/read-back intact (1.5 MB/s write, 7.1 MB/s read through FatFs; 12.7 MB/s raw at 72 MHz); TLV320 configured, I2S at exactly 44100 frames a second; HDMI audio through `frank_audio` at 44100; the HDMI-audio feed hang caught by safe mode and fixed |
| 2026-11-26 | NX | `frank unstick NX`: the RAM-only program ran, back to BOOTSEL, the next flash verified |
| 2026-11-26 | NX | a firmware scaffolded with video, audio, storage and input: built, linted, flashed, card and sound checked, picture changing |
| 2026-11-26 | host | hello, video, diag on SDL2 (headless): console commands, FatFs on a directory, the audio ring |
| 2026-12-11 | M2 (m2p2: MURM2 + Pico 2; a Pico 2 with an RP2350B for 540) | `examples/video` as the phase 2 test card at 378, 504 and 540 MHz (540 at VREG 1.80): every catalogue row of each clock locks the owner's monitor, picture right in PAL8 / PAL4 / RGB444 / RGB555 with the scanlines, `late` 0, no FIFO underrun, no resync; refresh by lines = the row's; the Pentagon fit 48.835 Hz (25.2 MHz, 645 lines) / 48.825 (27, 646); clk_hstx / 3 (36 MHz at 540, 25.2 at 378) clean. The 16:9 InfoFrame flag not visible on a 4:3 timing (the 16:9 rows next) |
| 2026-12-11 | M2 (m2p2, the RP2350B Pico 2) | phase 2's big modes: 1024x768, 1280x720, 1440x576, 1440x480, 800x600 x3 and the 75 / 90 Hz set at 378 / 504 / 540 by the counters (`late` 0, no resync, the line build at most 13 us at 504 / 540, 19 us at 378); the 16:9 AVI InfoFrame seen on the owner's monitor at 540: VIC 18 (720x576 at x1.5 + 16:9), VIC 30 (1440x576), VIC 15 (1440x480) stretched to 16:9; the test card's status strip legible at x1.5 and x3 |
| 2026-12-11 | M2 (m2p2) | after the rebase onto f7ca6f5: the 75 / 90 Hz rows (640x480@90 90.000, @75 73.256, 720x480@90 89.966, 720x576@75 73.279) and 1280x720@60 (60.000, the build 10 us) at 378, picture and status strip seen by the owner, `late` 0, no resync |
| 2026-12-11 | M2 (m2p2, the HSTX pins driven by PIO) | phase 3's LUT back-end at 378: `examples/video` at `-DFRANK_HDMI_BACKEND=lut`, every LUT row of the clock in the four formats at x1 / x1.5 / x3 / x4 with the scanlines and the 16:9 flag, `late` 0, `stalls` 0, the line build 10-11 us on average and 45 us at most; then pico-amiga on the LUT (`-DVIDEO_LUT=ON`, its PICO_DV setting): picture, HDMI sound and the menu seen by the owner, the heap 11 KB (21 on HSTX) |
| 2026-12-11 | Z0 (Waveshare RP2350-PiZero, a PIO board) | pico-amiga's ZERO2 image on the LUT back-end (`FRANK_HDMI_BACKEND=lut`, 4 pages of 720, PAL8 / PAL4 x1, RGB444 x2, the audio ring 512): picture, HDMI sound and the menu seen by the owner; the first PIO board on the LUT, the go / no-go passed |
