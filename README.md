# MURR (RP2040/RP2350 SDK)

Inside the tree it is still called frank-sdk: the submodule path, CMake, the C API, the
MCP servers and the docs all keep that name.

The common base of RP2040/RP2350 firmware for FRANK, Murmulator, Olimex, Waveshare, Adafruit
and other boards: board definitions, the platform (clocks, PSRAM, heap, console, reboot and
hang recovery), drivers, examples, the fleet's hard-won lessons, and MCP servers that build,
flash and check firmware on the bench.

| Target | Board | Video | Sound | Input |
|---|---|---|---|---|
| `M2` | FRANK M2 / Murmulator 2.0 pinout (FRANK, PGA, MegaFRANK, miniFRANK) | HDMI (HSTX or PIO), VGA, composite | I2S, PWM, HDMI | USB, PS/2, NES |
| `M1` | Murmulator 1.x + Pico 2 ("M1P2") | HDMI (PIO) | I2S, PWM, HDMI | USB, PS/2, NES |
| `NA` + `SL` | FRANK Next rev A (1.xx), master + slave (`NX` before) | HDMI (HSTX) | TLV320 (I2S), HDMI | USB (hub) |
| `NB` + `SB` | FRANK Next rev B (2.xx), master + slave; no board built yet (the slave's link is wired mirrored: drivers/link's reversed layout) | HDMI (HSTX) | TLV320 (I2S), HDMI | USB (hub) |
| `FZ` | FRANK Z0 | HDMI (HSTX) | TLV320 (I2S), PCM5122 DAC HAT, HDMI | PIO-USB |
| `FN` | FRANK Nano | HDMI (HSTX) | HDMI | PIO-USB |
| `Z0` | Waveshare RP2350-PiZero | HDMI (PIO) | PCM5122 DAC HAT, I2S module, PWM, HDMI | USB / PIO-USB (PS/2 when not PIO-USB), NES |
| `DV` | Pimoroni Pico DV Demo Base + Pico Plus 2 (DVp2, pico-amiga's bench board) | HDMI (PIO) | I2S (PCM5100A), PWM, HDMI | USB, PS/2 |
| `PC` | Olimex PICO-PC + Pico 2 | HDMI (HSTX), VGA | PWM, HDMI | USB, PS/2, NES |
| `TW` | UKTailwind Pico Computer 3 — **unstable** (does not run 504 MHz; cmake refuses it unless `-DFRANK_ALLOW_UNSTABLE=ON`) | HDMI (HSTX) | PCM5102A (I2S), HDMI | USB (hub); PS/2, NES on its I/O header |
| `OL` | Olimex RP2350pc (its own RP2350B; not the PICO-PC carrier) | HDMI (HSTX, its own pair order) | ES8311 (I2S), HDMI | USB (hub) |
| `AF` | Adafruit Fruit Jam (not yet run here) | HDMI (HSTX) | TLV320 (I2S), HDMI | PIO-USB |
| `GA`, `GB`, `XT` | any board of the package, found at run time (frank-test's images; XT = xt8086, no console) | the firmware's | the firmware's | the firmware's |
| `M1P1`, `M2P1`, `PCP1`, `Z0P1` | the same carriers (Murmulator 1.x, 2.0, Olimex PICO-PC, Waveshare RP2040-PiZero) with an RP2040 Pico; bring-up, not yet run here ([RP2040 video](docs/rp2040-video.md)) | HDMI, DVI (PIO); VGA (not Z0P1); composite (M1P1, M2P1) | pending | pending |
| `HOST` | the desktop (SDL2): `cmake -S host -DAPP_DIR=...` | window | SDL | keyboard, mouse |

Every HDMI output carries sound (data islands) or runs as DVI (`frank_video_set_dvi`); a
board with HSTX pins can take the PIO back-end too (`-DFRANK_HDMI_BACKEND=pio`). Every HDMI
board can take `-DFRANK_HDMI_BACKEND=lut`: PIO HDMI by lookup (pico-amiga's scanout), which
runs the whole mode catalogue, window and line formats of the HSTX driver on PIO pins, with
the firmware pumping the line builder on the video core (`frank_video_pump()`); its SRAM is
set by three knobs ([docs/building.md](docs/building.md)). Every HDMI
board can take `-DFRANK_HDMI_BACKEND=murm`: murm386's plain DVI over PIO (no data islands,
preambles or guard bands), for the older DVI monitors the other two lose; no HDMI sound.
`boards/unverified/` is for a board whose sources contradict each other, until a bench run settles it.

`boards/fleet/` is the run-time side: every board frank-test can identify (14 and a
fallback), its full pin map, capabilities and pin signature, generated into the C table
`frank_fleet` and cross-checked pin for pin against the build target each runs as
([docs/fleet.md](docs/fleet.md)).

Pins live only in [`boards/*.yaml`](boards); `tools/gen_boards.py` checks them (no pin
twice, each PIO inside one GPIO window, the two halves of a pair at one clock) and
generates the board headers, [the pin tables](docs/boards) and the MCP's data.

## Use

- New firmware: [docs/new-firmware.md](docs/new-firmware.md)
- The bench: [docs/bench.md](docs/bench.md)
- Before debugging anything: [docs/gotchas](docs/gotchas/README.md)
- Libraries and build options: [docs/building.md](docs/building.md)
- Where each file came from: [docs/provenance.md](docs/provenance.md)
- All docs: [docs/README.md](docs/README.md)

## MCP

```
cd mcp && python3 -m venv .venv && .venv/bin/pip install -e ".[test]"
```

- `frank-docs` (read-only): boards, pins, the C API, examples, gotchas, the console protocol.
- `frank-dev`: bench status, build, ELF lint, flash, console, frame/audio capture, new firmware.

## Libraries

| Library | Header | What |
|---|---|---|
| `frank_platform` | `frank/platform.h` | clocks, PSRAM, heap, console, reboot, hang recovery (always linked) |
| `frank_video` | `frank/video.h` | 320x240 8-bit on HDMI (HSTX/PIO), VGA or composite; HDMI audio; on HSTX a catalogue of modes (720x576@50, 800x600), a window and lines in the firmware's own format |
| `frank_audio` | `frank/audio.h` | I2S (+TLV320), PWM, HDMI: one ring |
| `frank_storage` | `frank/storage.h`, `frank/launch.h` | microSD over SPI (high speed) or SDIO, FatFs R0.16; a USB stick as volume `1:` (`FRANK_USB_MSC`); launching UF2 firmware from the card (`LAUNCHER_KB`) |
| `frank_input` | `frank/input.h` | USB host (native or PIO-USB), PS/2, NES pads |
| `frank_link` | `frank/link.h` | the Next's master-slave link |

## Credits

SDK and USB
- **Raspberry Pi Ltd**: the [Pico SDK](https://github.com/raspberrypi/pico-sdk),
  and the linker script `ld/memmap_frank.ld` is built on its `memmap_default.ld`
- **Ha Thach and the TinyUSB contributors**: [TinyUSB](https://github.com/hathach/tinyusb)
  0.21.0, as pico-speccy vendors it with its patches
- **sekigon-gonnoc**: [Pico-PIO-USB](https://github.com/sekigon-gonnoc/Pico-PIO-USB)
- **Ryan Wendland**: the XInput host driver, from [usb64](https://github.com/Ryzee119/usb64)
- **Fruit-Bat**: the HID report descriptor parser (`hid_ri`, `hid_rip`)
- **drewpo28**: pico-speccy's HidPadLayout, the base of the USB gamepad descriptor
  decoder (`hid_pad_layout`)

Video
- **fliperama86**: pico_hdmi, the base of the HSTX HDMI driver
- **Miroslav Nemecek (Panda38)**: DispHSTX from
  [PicoLibSDK](https://github.com/Panda381/PicoLibSDK), VGA over the HSTX
- **DnCraptor**: [murm386](https://github.com/DnCraptor/murm386)'s plain DVI over
  PIO (`drivers/video/murm`), and the DVI approach in the other HDMI drivers
- **The Murmulator project**: vga-nextgen, the design of the PIO VGA driver; the PS/2
  keyboard library's scan code tables

Storage and memory
- **ChaN**: [FatFs](http://elm-chan.org/fsw/ff/) R0.16
- **Rabbit Hole Computing**: SDIO_RP2350, the SDIO card driver
- **Elehobica**: the SPI SD card driver
- **Doug Lea**: dlmalloc 2.8.6
- **xrip**: flash-config from pico-386 (the flash timing and the Quad Enable write);
  with DnCraptor, pico-launcher's way of launching a UF2 from the card

Input
- **shuichitakano and fhoedemakers**: the NES/SNES pad driver, from
  [pico-infonesPlus](https://github.com/fhoedemakers/pico-infonesPlus)

MURR
- **Mikhail Matveev** ([rh1.tech](https://rh1.tech), xtreme@rh1.tech): the SDK, the
  board files and the fleet table, the platform, the drivers' integration, the examples
  and the MCP servers; merged from the FRANK firmware (frank-dos, frank-ecat,
  frank-quake2, frank-diablo, frank-blood, frank-duke3d, frank-war2, frank-test and
  others). [docs/provenance.md](docs/provenance.md) says where each file came from.

## Licence

MIT, see [LICENSE](LICENSE). Third-party code keeps its own licence (listed there).
