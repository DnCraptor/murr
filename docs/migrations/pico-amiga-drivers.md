# frank-sdk's other drivers against pico-amiga and pico-speccy

Status: **survey with the owner's decisions (2026-12-10); the platform move done
(2026-12-11, branch `video-v2`): pico-amiga on `frank_firmware()`, items 4 (core 1's stack
size and section as compile definitions) and 5 (`frank_boot_ok()` before the ROM and the
disks, then `frank_watchdog_stop()`) settled; the SD high speed (1), the audio rate (2),
the volume (3), the PCM5122 order (6: pico-amiga keeps its own audio drivers for now) and
the W / WS modifier still open.** Read from frank-sdk at 934e6f8
(`drivers/{storage,audio,input,rtc,link}`, `platform/`, `ld/memmap_frank.ld`,
`docs/provenance.md`, `docs/inventory.md`, `docs/gotchas/`), pico-amiga 16629c5
(`src/pico/`: `psram.c`, `clock.c`, `audio_out.c`, `hdmi_audio.c`, `input*.cpp`,
`drivers/`, `cmake/boards.cmake`) and pico-speccy 712a87f5 (`src/drivers/`,
`cmake/{board-pins,wifi}.cmake`, `src/app/Config.cpp`). The video side is in
[video-v2.md](video-v2.md); this is everything else a move onto frank-sdk touches.

## Decisions

| | Decision | By |
|---|---|---|
| Network | **Goes into the SDK.** frank-sdk has no CYW43 / lwIP at all today (the only mention is `boards/sb.yaml`); pico-speccy's Wi-Fi and both projects' `_W` / `_WS` board variants need it there, not in the firmware. | owner, 2026-12-10 |
| PIO SPI PSRAM | **Skipped.** pico-speccy's `psram_spi` (M1 without butter PSRAM) stays in pico-speccy; the SDK knows QMI CS1 only. pico-amiga's M1 is on CS1 (GPIO 19). | owner, 2026-12-10 |
| RTC | **Nothing to add to the SDK; the projects add it.** `frank/rtc.h` stays as it is. The Amiga's MSM6242 and the Spectrum's Mr Gluk MC146818 are emulated devices, and on the new boards that carry a real DS3231 / RV-3032 (FRANK Next, MegaFRANK, the mini) pico-amiga and pico-speccy feed their emulated clocks from the SDK's driver. On the Murmulator-class boards nothing changes (pico-speccy: SNTP). | owner, 2026-12-10 |
| Linker, overlays, code placement | **The SDK must take pico-speccy's overlay logic and both projects' flash / SRAM / PSRAM code placement as they are** (the section below): a requirement, not a nice-to-have. | owner, 2026-12-10 |

## Taken as they are: the same lineage

- **PSRAM** (`platform/psram.c`): frank-dos's QMI CS1 driver, the same as pico-amiga's
  `src/pico/psram.c` (retime after a clk_sys change, size probe, 135 MHz ceiling), plus
  the fall-back to 84 / 66 / 33 MHz, the board's RXDELAY from its yaml and the return to
  SPI mode before a reboot. One condition: the SDK's dlmalloc puts blocks over 14 KB
  (`FRANK_SRAM_SMALL`) into PSRAM, and pico-amiga gives PSRAM to the guest wholesale.
  The SDK's heap must get only what is left (`frank_heap_add_psram()`), or LHA / DMS
  buffers land in PSRAM unasked.
- **SD and FatFs** (`drivers/storage/sd_spi`, `fatfs`): the same Elehobica driver
  (`sdcard.c`: 12 repos, 5 variants in the SDK's inventory), hardware SPI when the pins
  sit on a block and PIO SPI otherwise, block CRC and retries. FatFs R0.15 with exFAT;
  `ffconf.h` is overridable by compile definitions, so pico-amiga's CP1251, ANSI LFN,
  `FF_VOLUMES 2`, `FF_FS_TINY 0` and `FF_FS_LOCK 0` stay. Gain: a USB stick as volume
  "1:" (`usb_msc.c`, `frank_usb_disk_poll()`); pico-amiga has a stub (`usb_disk_stub.c`).
- **Clocks** (`platform/clocks.c`): `frank_clocks_apply()` is pico-amiga's
  `clock_overclock()` (vreg, the flash timing rule, the PLL switch under a timing safe
  for both clocks) plus the Quad Enable fix and the warm-reset voltage. 540 and 630 go
  through `set_sys_clock_khz`; vreg up to 1.80 V on the same scale.
- **NES pad, PS/2** (`drivers/input/nespad`, `ps2`): the same PIO lineage. The SDK's
  PS/2 is frank-dos's keyboard-and-mouse-on-one-PIO driver (set-2 codes to HID usages),
  and needs DAT = CLK + 1 (pico-amiga: MURM2 2 / 3, DV 14 / 15 fit). pico-speccy's
  `ps2/ps2.c` is of that line; pico-amiga's `ps2kbd_mrmltr` is the older keyboard-only
  one and goes.
- **USB HID** (`drivers/input/usbhid`): the same `hid_rip` report parser and
  `xinput_host`, an identical `tusb_config.h` (hub, 6 devices, 8 HID interfaces). The
  API (`frank/input.h`: HID usages with modifiers, one merged mouse, two pads with axes
  and 17 button bits, pads by source) covers the Amiga (two ports, the CD32 pad) and the
  ZX (Kempston mouse, two joysticks). **Not checked:** the SDK's `hid_app.c` is 904
  lines against the projects' 2255 (`hid_app.cpp` + `joy_hid.cpp`); the vendor pad
  layouts, `HidMouseLayout.h` and the composite-receiver handling in the extra lines
  have to be diffed against `hid_pad_layout.c` (248 lines) and `hid_mouse.c` before
  pico-speccy's pad list is declared covered.
- **Platform** (`frank/platform.h`): the console protocol (`~C cmd~`, `frank_console_add`,
  the frank-dev MCP driving it), the crash screen hook, the boot guard, the watchdog,
  crumbs, the PC profiler of both cores (`tools/prof.py`). For pico-amiga this replaces
  `dbg_uart`, `board_pcprof` and the `PICO_AMIGA_KEYS` bench hooks with one mechanism.
  USB host on the native port leaves the console on the UART, which is where
  pico-amiga's log is today.
- **Audio codecs** (`drivers/audio`): I2S (TDA1387, PCM5102), PWM by DMA paced by the PWM
  wrap (no interrupt per sample: lighter than pico-amiga's alarm ISR), the HDMI ring,
  the PCM5122 HAT (ZERO2), ES8311 (MURM2's codec, from pico-speccy) and TLV320 are all
  in. pico-speccy's 595 shift-register and beeper paths stay in the project.

## There, but to be extended

1. **SD high speed.** The SDK caps clk_peri at 150 MHz (the datasheet's figure; 126 from
   252 / 378 / 504) and the SPI at 30 MHz (`SDCARD_CLK_FAST_MHZ`), so a card runs at
   25.2. pico-amiga's 1b5f48b (CMD6 high speed to 50 MHz behind a CRC16 self-test,
   clk_peri from clk_sys up to 300 MHz, even dividers; marked `PICO-AMIGA:` in
   `sdcard.c`) is not in the SDK. Port the patch, and decide clk_peri 150 against 300
   explicitly: the SDK's rule is per firmware today.
2. **Audio rate.** The SDK's I2S divider is integer, clk_sys / 256 / mdiv: the Amiga's
   31300 Hz becomes 31250 at 504 MHz with nothing to steer it, where pico-amiga's
   `audio_out.c` steers the PIO's Q8 divider against its own sample alarm. Needs a
   fractional divider and a trim call (`frank_audio_consumed()` already measures the
   real rate). pico-speccy's 31250 is exact and unaffected.
3. **Volume.** `frank_audio_set_volume()` is a right shift (powers of two); pico-amiga's
   is Q8 and applies to HDMI too. A Q8 gain in the SDK's mixer.
4. **Stacks.** The main stack is a parameter already (`frank_linker_script(STACK_KB
   4..64)`, 32 by default, in its own region at the top of RAM); core 1's 16 KB in main
   RAM is a constant in `recovery.c` (`FRANK_CORE1_STACK`). pico-amiga's stacks are
   6 KB in all (core 1 on a 4 KB static) and DV's heap floor is 14.7 KB: core 1's size
   becomes a parameter too, and 4 KB must be a legal answer for both.
5. **Boot guard.** Three failed boots in a row end in BOOTSEL (`frank_boot_ok()` clears
   the count). An emulator that crashes on a bad ROM or config must call `boot_ok`
   before it loads either, and the mode revert after 15 s stays the firmware's.
6. **PCM5122 before PS/2.** On ZERO2 the HAT's I2C (2 / 3) shares the PS/2 pins;
   pico-amiga probes the DAC first (`audio_out_pcm5122_present()`), the SDK probes it
   inside `frank_audio_init()`. The order is the firmware's; `frank_input_init()` after
   `frank_audio_init()`.

## Not in the SDK

- **Network.** Decided: in. What goes in: the CYW43439 bring-up (`pico_cyw43_arch`,
  the gSPI divider computed for the real clk_sys: pico-speccy's
  `CYW43_PIO_CLOCK_DIV_DYNAMIC`), lwIP in poll mode on core 0 with the memory from a
  firmware-owned arena (pico-speccy's `NetArena`, `lwipopts.h`), DNS and SNTP, a
  socket layer (`WifiNet` / `WifiSock`), and the board side: the `_W` / `_WS` modules
  as a modifier of a board rather than a board (pico-amiga `cmake/boards.cmake`: the
  header's GP26-28 move to 40-42 on `_WS`, the LED on the radio on `_W`, the module's
  PSRAM pads on 47, the CYW43's PIO claim next to the video's). ZiFi (an ESP over UART,
  pico-speccy's other network) is the project's unless the owner says otherwise.
- **PIO SPI PSRAM.** Decided: skipped.
- **Link, launcher.** Not needed by either project. The launcher (`frank/launch.h`, a
  UF2 from the card under the firmware) is a later gain, not a migration item.

## Linker, overlays and code placement

What the two projects do today, and what the SDK's linker story is, do not meet. The
owner's requirement: the SDK takes the projects' schemes, the projects do not give them
up.

**What frank-sdk has.** One flat `ld/memmap_frank.ld`, pico-sdk 2.2.0's
`memmap_default.ld` copied and edited: the PSRAM sections (`.psram_data`, `.psram_bss`,
`.psram_heap`), `.sram_bss`, the `STACK_RAM` region, the PIO HDMI tables first in
SCRATCH_X / Y, `__frank_flash_reserve`, `.time_critical*` swept into `.data`. The only
`INCLUDE` left is `pico_flash_region.ld`. `frank_linker_script()` edits that text by
string replacement (`STACK_KB`, `LAUNCHER_KB`, `BSS_OVERLAY` for object libraries whose
`.bss` share one region) and stops with an error when the text it looks for has moved.
There is no code overlay, no region split, no code in PSRAM, and no place for a
firmware's own fragment.

**What pico-amiga does** (`src/pico/ld/`, `CMakeLists.txt`): pico-sdk 2.3's `.incl`
tree with `pico_add_linker_script_override_path` and two fragments of its own:
`section_ram_vector_table.incl` puts the PIO HDMI entry window first in RAM, 64 KB-aligned,
ahead of the vector table; `section_extra_post_data.incl` lays Musashi's two hot handler
sets (`m68k_ovl_000`, `m68k_ovl_020`) as an ld `OVERLAY` at one SRAM address, load
images in flash (`AT> RAM_STORE`), not copied by crt0, `board_load_cpu_overlay()` copies
the running CPU's set, `HEAP_LOC` starts the heap at the window's end. `AMIGA_HOT` is
`.time_critical.amiga`; `arm-none-eabi-nm` checks that a static marked hot was not
inlined into a flash caller. The audio ring lives in PSRAM.

**What pico-speccy does** (`rp2350-memmap.ld` as a `configure_file` template fed by
`cmake/memory-layout.cmake`, `src/app/CodeOverlay.h`):

- **Regions.** `RAM_128K` at `ORIGIN(RAM)` for the eight Z80 pages, in its own SRAM bank
  with its own AHB port, so the HDMI DMA reading the framebuffer and the CPU reading
  Z80 RAM never stall each other; `RAM` 384 KB for everything else.
- **Code overlays.** Fixed-VMA SRAM windows under the core 0 stack (`.gsovl`,
  `.ngsovl`, `.dmarovl`, `.tsovl`, `.ftovl`, `.nxovl`, `.dmaovl`; `.elmovl` aliases the
  static ZX pages 5 / 7; `.zxovl` between `.data` and `.bss`), each a family of code one
  optional subsystem runs (TS-Conf, General Sound, the Next, eLeMeNt, Z80 DMA, VDAC2,
  the classic renderers). The load image sits in flash as `.data`'s does and crt0 does
  not copy it; `CodeOverlay::apply()` copies the windows this boot needs and the rest
  go to the heap through the firmware's own `_sbrk()`, whose heap is a list of regions
  that jumps over a resident window (dlmalloc takes a non-contiguous MORECORE). No
  relocation, no PIC: the VMA is fixed. Window sizes are CMake options (`AUTO` or a
  number), windows are collected by object file where a directory is one feature and by
  per-function section marks (`NX_OVL_CODE`, `ELM_OVL_CODE`) elsewhere; the rule is
  that nothing in a window is reachable on a machine that did not load it. Measured on
  DV: 40 KB of heap back on a plain 48K session.
- **Code placement.** `Z80_CORE_IN_RAM` (every function of `Z80_JLS.cpp` in `.data`),
  `TSCONF_HOT_IN_RAM`, `WD1793_IN_RAM` (off: flash), the `.time_critical` sweep with
  object-file excludes, libgcc's hot helpers in RAM, `PSRAMROM_CODE_OBJECTS`: objects
  whose code runs **from PSRAM** through the XIP alias (`.psramroms`, with the ROM
  images), a hot-page pool of SRAM frames for the guest's hottest PSRAM pages (the
  project's own, stays).
- **Flash.** Two images per board (4 and 16 MB, `FLASH_16MB`), a firmware-owned flash
  partition sized dynamically (the GM.DLS bank), ROM flashing at 252 MHz with the QMI
  re-tuned per block.

**What the SDK needs to become, for both to link unchanged:**

1. **The pico-sdk `.incl` tree, not a flat script.** frank-sdk's edits become override
   fragments of their own (`memory_psram.incl`, `sections_psram.incl`,
   `section_extra_post_data.incl` for the scratch tables, `sections_stack.incl` for
   `STACK_RAM`) under `pico_add_linker_script_override_path`, so a firmware's fragments
   drop in beside them: pico-amiga's two files as they are, pico-speccy's region split
   as a `memory_ram.incl` override. `frank_linker_script()`'s string replacement goes;
   `STACK_KB`, `LAUNCHER_KB` and `BSS_OVERLAY` become fragments or `DEFINED()` symbols.
2. **Code overlays as an SDK facility** (`frank/overlay.h`): pico-speccy's
   `CodeOverlay` generalised: windows declared in CMake (`frank_code_overlay(name
   OBJECTS ... | SECTION .xovl_code SIZE n|AUTO ALIAS region)`), the fixed-VMA layout
   under the stack generated into the script, `frank_overlay_load(id)` with the deferred
   copy, the region-list `_sbrk()` in `platform/heap.c` (dlmalloc is already the SDK's),
   the `[OVL]` boot-log lines. pico-amiga's Musashi pair is the degenerate case: two
   sets at one address, one always loaded.
3. **Placement knobs as SDK options**, not per-project linker text: a function or an
   object file into RAM (`.time_critical` with excludes, whole-object rules), libgcc's
   helpers in RAM, **code in PSRAM** (`.psram_text`, the XIP alias, with the warning
   that it runs at XIP-miss speed), ROM images in PSRAM, the first-in-RAM 64 KB-aligned
   window the LUT video backend wants (video-v2.md).
4. **The ELF lint in `frank check`**: a static marked for SRAM that landed in flash
   (pico-amiga's `nm` rule), a function on the line path in flash
   (`gotchas/irq-code-in-flash.md`), a DMA buffer in PSRAM (there already), a call
   from outside a window into it (NOCROSSREFS where the overlay allows it).
5. **Flash**: two sizes per board are there (`PICO_FLASH_SIZE_BYTES`, M1 4 MB); a
   firmware-owned partition after `__frank_flash_reserve` with a size the firmware
   sets; the per-block QMI re-tune in `frank_uf2_flash()`'s writer, or a writer the
   firmware can call with its own blocks.
6. Core 1's stack size as a parameter (item 4 above).

## RTC

Both emulators have a guest battery clock that wants a real time:

- pico-amiga: `src/amiga/rtc.c` (the MSM6242 at $DC0000, mapped when `cfg.rtc_time`
  is set). The host sets it (`host/main.c`); **the board never does**, so an A500+ /
  A600 / A1200 on the board has no battery clock and Workbench asks for the date.
- pico-speccy: Mr Gluk's MC146818 + CMOS NVRAM (`Config::rtc_enabled`), set over
  SNTP when Wi-Fi is up (`Config::sntp_auto`, `wifi_tz`); without a network the date
  is whatever the guest keeps.

The SDK's `frank/rtc.h` is a DS3231 / RV-3032 driver over caller-supplied register
read / write, for boards that carry the chip (FRANK Next GP2/3, MegaFRANK GP28/29,
the mini GP28/29, xt8086). None of today's Murmulator-class boards does. The owner's
decision (2026-12-10): the SDK side is complete as it is; the work is in the
projects, for the new boards. pico-amiga sets `cfg.rtc_time` from
`frank_rtc_init_board()` + `frank_rtc_read()` where a chip answers (the MSM6242 then
appears at $DC0000 on the board as it does on the host), and pico-speccy feeds the
Mr Gluk registers the same way, with SNTP as before where there is no chip. A board
without the chip keeps today's behaviour.
