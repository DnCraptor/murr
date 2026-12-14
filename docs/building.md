# Building

A firmware picks its board, includes frank-sdk, links the libraries it uses:

```cmake
set(FRANK_BOARD M2 CACHE STRING "Board")
include(frank-sdk/cmake/board.cmake)          # before the SDK
include(frank-sdk/pico_sdk_import.cmake)
project(myfw C CXX ASM)
pico_sdk_init()
add_subdirectory(frank-sdk)
add_executable(myfw src/main.c)
target_link_libraries(myfw frank_video frank_audio frank_storage frank_input)
frank_firmware(myfw)                          # the platform, linker script, console, image name
```

## Libraries

| Library | Header | Notes |
|---|---|---|
| `frank_platform` | `frank/platform.h` | always: clocks, PSRAM, heap, the console protocol, reboot, watchdog, safe mode, profiler |
| `frank_flash` | `frank/flash.h` | [flash storage](flash.md) after the firmware: erase, program, a sector at a time, with core 1 locked out |
| `frank_video` | `frank/video.h` | 320x240 8-bit rows or a frame buffer, a 256-entry palette; HDMI sound ring. On HSTX also the catalogue of output modes (720x576@50, 800x600; `frank_video_select_mode`), a window with a border, lines in the firmware's own format (`frank_video_set_line_callback`: 12-bit colour, a palette per line), a line counter to pace by ([migrations/video-v2.md](migrations/video-v2.md)) |
| `frank_audio` | `frank/audio.h` | `frank_audio_init(FRANK_AUDIO_AUTO / I2S / PWM / HDMI, rate)`, `frank_audio_write()` |
| `frank_storage` | `frank/storage.h` | `frank_sd_mount()`, then FatFs (`f_open`...) |
| `frank_input` | `frank/input.h` | `frank_input_poll()` each pass; keys as HID usages, mouse, `FRANK_PAD_*`. `frank/vkeys.h`: the menus' key vocabulary (FabGL's `VK_*` names, pico-speccy's and pico-amiga's menus) as one queue of (key, down) events from every source, the key state, a HID usage's key, a key's character |
| `frank_link` | `frank/link.h` | Next only: `frank_link_init()`, `frank_link_hello()`, `frank_link_serve()` |

## Build options

| Option | Values | Default |
|---|---|---|
| `FRANK_BOARD` | M1 M2 NA NB SL SB FZ FN Z0 DV PC TW AF OL, or GA GB XT (run time); RP2040 bring-up: M1P1 M2P1 PCP1 Z0P1 | (required) |
| `FRANK_ALLOW_UNSTABLE` | ON: build for a board marked `status: unstable` (TW) | OFF |
| `FRANK_CONSOLE` | `usb` (CDC on the native port), `uart`, `none` | the board's |
| `FRANK_RUNTIME_BOARD` | `ON`, `OFF` | `ON` for GA, GB, XT |
| `FRANK_USB_HOST` | `native`, `pio`, `both` (the native port and PIO-USB, pico-speccy's), `none` | PIO-USB where the board has it and the console is USB; both where the board has both and the console is not USB (Z0); the native port with a UART console; else none |
| `frank_linker_script(t LAUNCHER_KB n)` | in CMake, after `frank_firmware` | not a launcher: with it the firmware runs from the top n KB of a 16 MB flash and can write and start UF2 firmware below it (`frank/launch.h`, frank-kickstart's scheme) |
| `FRANK_USB_MSC` | `ON`, `OFF` | `OFF`: with `ON` (and a USB host) a USB stick on the host port is FatFs volume `1:` (`frank_usb_disk_*`, `frank/storage.h`) |
| `FRANK_VIDEO_OUT` | `hdmi`, `vga`, `composite` (504 MHz only: [why](gotchas/composite-504-only.md); M1P1, M2P1: 252 MHz bring-up), `auto` (HDMI and VGA in one image on a board with `video.hdmi` and `video.vga`: the pins probed at `frank_video_init`, or `frank_video_select_output()`; `FRANK_VGA_BACKEND` `pio` or `hstx_pwm`), `tv` (15 kHz RGB with composite sync on the VGA ladder, for a TV's SCART RGB input: pico-speccy's PIO + conversion DMA, the frame palette's 240 colours, PAL by default, NTSC with `frank_video_set_composite_pal(false)` before start), `tft` (an ST7789 or ILI9341 320x240 panel over PIO SPI on the board's `video.tft` pins, M1 / M2 and their P1s: a frame pushed by `frank_video_pump()` on the video core, ~25 frames a second; lines in PAL8, PAL4, RGB444, RGB555, XRGB8888) | `hdmi` |
| `FRANK_TFT_PANEL`, `FRANK_TFT_INVERT` | `st7789` (BGR565, MADCTL's X order set, as pico-speccy) or `ili9341` (RGB565); `INVERT` `ON`: the panel's inversion on (INVON). At run time, before `frank_video_init`: `frank_video_tft_panel(madctl, invert)`; the backlight `frank_video_tft_brightness(0..10)` | `st7789`, `OFF` |
| `FRANK_VGA_BACKEND` | `hstx` (DispHSTX, GPIO12-19, the common mode only), `hstx_pwm` (vga_scan on the HSTX serializer, GPIO12-19: the catalogue, lines, PWM colour), `pio` (vga_scan on PIO, any pins: the catalogue, lines, Bayer 2x2 by default) | `hstx` where the ladder is on GPIO12-19, else `pio`; with `auto`: `hstx_pwm` on GPIO12-19, else `pio` |
| `FRANK_VGA_FORMATS`, `FRANK_VGA_SCALES`, `FRANK_VGA_SCAN_PWM` (compile definitions) | vga_scan's line renderer in SRAM: the formats (bit n = `FRANK_PX_n`: PAL8, PAL4, RGB444, RGB555), the scales (1 x1, 2 x2, 4 x3, 8 x4, 16 x1.5), PWM built (0: none; a line in another shows as border). pico-amiga: `7`, `3`, `0` | `0xf`, `0x1f`, `1` |
| `FRANK_HDMI_BACKEND` | `hstx`, `pio`, `lut` (PIO HDMI by lookup, pico-amiga's `video_pio.c`: the whole catalogue, window, line formats and HDMI sound on a PIO board; `frank_video_pump()` on the video core builds the lines; its SRAM by the three knobs below; its two state machines on the board file's `FRANK_PIO_VIDEO` PIO, which a firmware with its own PIO plan overrides as a compile definition, pico-amiga: `FRANK_PIO_VIDEO=0`), `murm` (plain DVI over PIO, murm386's: for older DVI monitors; no HDMI sound, 320x240 only, clk_sys 252, 378 or 504 MHz) | the board's (PIO is the only one off GPIO12-19; `lut` is opt-in there until it has been measured at `pio`'s size: [migrations/video-v2.md](migrations/video-v2.md)) |
| `FRANK_HDMI_LUT_PAGES` | `1`, `3`, `4`, `5`: pages of the LUT's entry window. `1`: one key space a frame, PAL8 / PAL4 by index on the frame palette (or a line's, re-encoded when the pointer changes), no direct colour, no pairs (the small firmware); `3..5`: a page a line, every line's own colours, built three lines ahead with 5 pages and two with 4 or 3 (a row's second line copies its first's numbers with 4 and more; with 3 it is built again) | 5 |
| `FRANK_HDMI_LUT_PIC_W` | the widest picture (output pixels) a page holds: a page is a colour a slot, 8 bytes a pixel; a wider window's line ends in border once its page is full | 0: the widest line (`FRANK_VIDEO_MAX_W`) |
| `FRANK_HDMI_LUT_SCALES`, `FRANK_HDMI_LUT_FORMATS` | the scales (of `1;2;3;4;1.5`) and line formats (of `pal8;pal4;rgb444;rgb555`) the LUT builds: a kernel each per pair, about 500 bytes of SRAM; a line in another shows as border, `frank_video_formats()` names the formats | all |
| `FRANK_HDMI_AUDIO_RING` (a compile definition) | the HDMI audio ring's frames, a power of two (4 bytes each) | 1024 (21 ms at 48 kHz) |
| `FRANK_HDMI_LUT_DIRECT` | `ON`, `OFF`: RGB444 / RGB555 lines on the LUT (the map keyed by colour: 4096 keys and 64x64 pairs, 8.5 KB; `OFF`: a 1 KB map, PAL8 / PAL4 only, `frank_video_formats()` says so) | ON |
| `FRANK_HDMI_LUT_PAIRS` | `ON`, `OFF`: two different colours in one slot of the LUT (`tab_mix`, 12 KB): hires lines (`xscale` 1) and the x3 / x1.5 scales; `OFF`: such a slot shows its left pixel doubled | ON |
| `FRANK_HDMI_DVI` | `ON`, `OFF` | `OFF`: plain DVI from power-on, the HDMI link only while the sound is on HDMI (`frank_audio`); DEL held in the first 6 s after boot forces DVI for that boot (`frank_input_poll`); `ON`: the HDMI back-end (hstx or pio) in plain DVI for good, no HDMI sound: the same lines with no data islands, preambles or guard bands (DnCraptor's murm386 HSTX driver), every mode and clock of the back-end |
| `FRANK_CPU_MHZ`, `FRANK_VREG`, `FRANK_PSRAM_MHZ`, `FRANK_FLASH_MHZ`, `FRANK_*_RXDELAY` | a number (`FRANK_VREG`: `VREG_VOLTAGE_1_80`); a compile definition of the firmware's does the same | the board file's (tuned values; at another clock the safe PSRAM / flash maxima) |
| `FRANK_VIDEO_NO_HIRES` (a compile definition) | `1`: the HSTX line buffers stay 320 pixels wide (3.2 KB of SRAM back); no 640x480 rows, no mode wider than 640, no hires lines | unset |
| `FRANK_VIDEO_MAX_W` (a compile definition) | the widest output line the firmware builds (HSTX: 12 bytes of SRAM a pixel; the LUT: 8 bytes a pixel per page of the window plus 4 for the four line buffers, 1440 at most) : 800 takes the standard rows and 800x600; the big modes need 1024, 1280, 1440 or 1980 (1280x720 at 378 MHz) | 800 |
| `FRANK_VIDEO_GRILLE` (a compile definition) | `1`: a line's CRT grille is taken (`frank_line_t.pal_odd`, `FRANK_LINE_GRILLE4`: a palette per output column mod 2 or mod 4, pico-speccy's aperture grille) on VGA (not PWM), the LUT (a page a line, x2 / x4 lines) and HSTX's line builder; about 1.5 KB of SRAM on HSTX, 1.6 KB on VGA, 1.2 KB on the LUT | `0`: `pal_odd` ignored |
| `FRANK_HDMI_SOFT_CLK` (a compile definition) | `1`: the HDMI clock pair from power-on at 8 mA with a slow slew (pico-speccy's `HDMI_SOFT_CLK`, for sinks that lose lock on a sharp clock); at run time `frank_video_set_clock_drive(soft)`, on HSTX, LUT, `hdmi_pio` and `murm` | `0`: 12 mA, fast slew |

The LUT back-end's SRAM by its knobs, `nm -S` on `examples/video` for M2 at 378 MHz (built
with `FRANK_VIDEO_MAX_W` 1980, so the window takes 1440-pixel lines; a firmware at the
default 800 has a window of 34 KB at 5 pages, 12 KB at 1, and 4 KB of line buffers):

| Setting | Window | `tl` (map, keys) | Tables (`tab_r`, `tab_gb`, `tab_mix`) | Line buffers | In all | `.bss` of the image |
|---|---|---|---|---|---|---|
| full (5 pages, direct, pairs) | 60.3 KB | 8.9 KB | 16.2 KB | 6.8 KB | 93.2 KB | 415.6 KB |
| pico-speccy's (5 pages, no direct, pairs) | 60.3 KB | 1.4 KB | 16.2 KB | 6.8 KB | 85.7 KB | 408.1 KB |
| 5 pages, no direct, no pairs | 60.3 KB | 1.4 KB | 4.2 KB | 6.8 KB | 73.7 KB | 396.1 KB |
| 1 page | 15.3 KB | 1.9 KB | 4.2 KB | 6.8 KB | 29.2 KB | 351.6 KB |
| pico-amiga's (4 pages of a 720-pixel picture, direct, pairs; x1 / x2, PAL8 / PAL4 / RGB444) | 26.5 KB | 8.9 KB | 16.2 KB | 6.8 KB | 59.5 KB | 382.1 KB |

The same example on `pio` (hdmi_pio) is 327.5 KB of `.bss`, on `hstx` 359.3 KB. The LUT's
code in SRAM is 15.7 KB at the full setting (20 kernels), 10.1 KB at 1 page and 9.3 KB at
pico-amiga's six kernels. pico-amiga's PICO_DV build, whose heap is the SDK's floor
(its `check-release.sh` fails below 8 KB), fits with the four knobs set and
`FRANK_HDMI_AUDIO_RING` 512, where the full setting overflowed its RAM by 8 KB.

The host tests of the SDK's pure-C parts (the mode catalogue, the LUT's line builder
against a plain TMDS encoder, at the three knob settings and both lane orders): `cmake -S
tests -B b-tests && cmake --build b-tests && ctest --test-dir b-tests`.

The native USB port cannot be the console and the host at once: the build refuses
`FRANK_CONSOLE=usb` with `FRANK_USB_HOST=native` or `both`. With the host on PIO-USB the
USB console is frank-dos's dual-role one (TinyUSB device + host). Z0's default is `both`
and no console; `FRANK_CONSOLE=usb` gives the bench build (the CDC console on the native
port, the host on PIO-USB).

TinyUSB is frank-sdk's own 0.21 with pico-speccy's patches (`drivers/input/tinyusb`,
[VENDORED.md](../drivers/input/tinyusb/VENDORED.md)), not the SDK's 0.18.

## Boards found at run time

frank-test's way: one image per package that identifies the board itself (its pin
signatures) from the fleet table (`frank_fleet`, `board_desc.h`). Build for `GA`
(RP2350A), `GB` (RP2350B), `XT` (xt8086: no console), or any target with
`-DFRANK_RUNTIME_BOARD=ON` to keep its console pins (the Next's GP46/45). The boot then
does nothing board-specific: no clock raised, no PSRAM chip select driven, no watchdog
unless `FRANK_RUNTIME_BOOT_GUARD`. Once the board is known:

```c
frank_clocks_apply(mhz, vreg, flash_mhz, -1);            // the clock it chose
size_t n = frank_psram_init_cs(d->pins.psram_cs, 133);   // the descriptor's CS
frank_heap_add_psram(n);                                 // malloc grows into it
```

`examples/runtime` does it from the console (`~C board next~`). A firmware built for one
board file but with the board's own boot (pico-amiga) calls `frank_psram_probe(mhz)`
instead: the board file's `psram.cs` pins in their order (`FRANK_PSRAM_CS_LIST`; a pin the
package lacks is skipped, so the package's own pin comes first: M1 47 / 19, M2 and PC
47 / 8 / 0, DV and Z0 47 / 0), which is what `frank_psram_init()` does for a static board. A chip
found on the console UART's pin (GPIO0 on M2 / PC) keeps it: that console goes dark. After
a failed probe `frank_psram_answered_cs()` tells an empty socket (-1) from a part that
answered the Read ID and failed the read-back (wiring, a part that is not APS6404-compatible).

## CMake helpers

| Function | What it does |
|---|---|
| `frank_firmware(t [NAME n])` | the platform, the console, the linker script, panic captured, `<board>_<n>.uf2` |
| `frank_linker_script(t STACK_KB n)` | the same linker script with an n KB main stack (4..64, default 32): SRAM back for a firmware that measured its stack. After `frank_firmware()` |
| `frank_console_wrap_getchar(t)` | every `getchar_timeout_us()` returns only the bytes that are not the protocol; `~BOOT~`, `~RST~` and `~C cmd~` are acted on wherever keys are read. For firmware that reads the console as keys instead of calling `frank_console_poll()` |
| `frank_no_short_enums(t sources...)` | `-fno-short-enums` for those sources (struct layouts read from data files) |

A firmware with its own boot (frank-test) can link `frank_platform` alone and set what
`frank_firmware()` would: `FRANK_CONSOLE_USB`, `FRANK_RUNTIME_BOARD`, the linker script and
`-Wl,--wrap=panic`.

## Boards

Pins live in `boards/*.yaml`; `tools/gen_boards.py` checks them and writes
`boards/gen/` and `docs/boards/` (`--check` in CI). A new board: a YAML file with its
pins from the KiCad netlist (`kicad-cli sch export netlist`), then the generator.

## The desktop build

```
cmake -S frank-sdk/host -B build-host -DAPP_DIR=$PWD && cmake --build build-host
build-host/frank_app -sd ./sd
```

The firmware's `main()` runs on SDL2: the window is the screen, the terminal the console
(`~C help~`), a directory the SD card, the keyboard and mouse the input (SDL scancodes are
HID usages). Headless: `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy`.

## Tests

```
python3 tools/gen_boards.py --check
mcp/.venv/bin/python -m pytest -q mcp/tests
```
