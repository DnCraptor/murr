# frank-sdk video, extended: the plan

Status: **in work on branch `video-v2` (2026-12-10).** Done: the four pre-branch items
(the `#ifndef` guards, DV as a target with its PSRAM on GPIO47 and no VGA, I2S on
`dma_claim_unused_channel`, the four linker INCLUDE points; the W / WS modifier is not),
and the SDK side of phase 1: `frank_video_modes.c` (the whole catalogue, tested on the host
in `tests/`), `psx_video` on any catalogue row, the line builder in `frank_video.c` (window,
PAL8 / PAL4 / RGB444 / RGB555, dimming, 32 / 44.1 / 48 kHz), `~C mode N~` in
`examples/video`; pico-amiga's `video_hstx.c` and `hdmi_audio.c` replaced by an adapter
on `frank_video` (its `src/pico/video_frank.c`, the SDK a submodule), **bench-verified
on m2p2 (MURM2 + Pico 2) 2026-12-11: picture and HDMI sound in 720x576@50**, which also
settles the RAW_REPEAT question (psx_video's lists run there); the rest of the menu's
modes, scanlines and the picture position checked there too the same day. The platform move
followed (2026-12-11): pico-amiga is on `frank_firmware()` as a run-time board (the card's
clock and PSRAM speed through `frank_clocks_apply` / `frank_psram_init_cs`, no PSRAM
heap, `FRANK_CONSOLE none`), with its two linker fragments through
`frank_linker_fragments()`, an 8 KB main stack and core 1's 4 KB in SCRATCH_Y
(`FRANK_CORE1_STACK_SECTION`), `frank_watchdog_stop()` after `frank_boot_ok()`; it
builds for MURM2, PICO_PC and PICO_DV, bench-verified on m2p2 the same day. Phase 2's first
series (2026-12-11): `examples/video` is the test card (`~C mode~` lists the catalogue
at the running clock, `fmt pal8 / pal4 / rgb444 / rgb555`, `dim`, `fit`, `aspect`, `hz`
measured from `frank_video_lines()`, `cycle`), and `cmake -DFRANK_CPU_MHZ=378 / 540
-DFRANK_VREG=...` now reaches the compiler, so one source builds the 378 / 504 / 540
images. **Bench-verified on m2p2 the same day, the card driven over its console at 378,
504 and 540 MHz (540 on a second Pico 2, RP2350B, VREG 1.80: the first did not hold that
clock):** every catalogue row of each clock locks the owner's monitor with the picture
right in PAL8, PAL4, RGB444 and RGB555 and the scanlines at 3/4 and 1/2, `late` 0, no
FIFO underrun, no resync anywhere; the refresh by lines is the row's (60.000 / 48.835 /
59.977 / 50.063 / 50.000 / 60.000 / 72.765 at 25.2 and 50.4 MHz; 60.080 / 48.825 /
59.980 / 50.000 / 49.986 / 60.000 at 27 and 36); the Pentagon fit (`fit 20480000` on
640x480@50) measures 48.835 Hz at 25.2 MHz (645 lines) and 48.825 at 27 (646). **The
clk_hstx / 3 verdict: clean** (open decision 2, closed). The second series (2026-12-11,
awaiting the bench): the 75 / 90 Hz set (`FRANK_MODE_640x480_90 / _75`, `720x480_90`,
`720x576_75`: 37.8 MHz at 378, the 75 Hz rows refitted at 1.5x by `fit_frame`) and the big
modes (`FRANK_MODE_1024x768`, `1280x720_50 / _60`, `1440x576_50`, `1440x480_60`) in the
catalogue and the host test (106 rows at the four clocks); the line builder takes
`xscale` 3, 4 and `FRANK_XSCALE_3_2` (x1.5) beside 1 and 2, walking the source without a
division; `FRANK_VIDEO_MAX_W` (default 800, the test card 1980) sizes the HSTX line
buffers; `frank_timing_check` holds HSTX rows to an hsync of 44 and a back porch of 10
(the island, the video preamble) and a 12-bit run; 16:9 turns 576p's VIC 17 into 18.
`examples/video` grew `~C scale 1|1.5|2|3|4~` and each mode's own scale. **Run on m2p2
the same day at 378 / 504 / 540 by the counters, the 16:9 rows and the test card's
status strip by the owner's eye** (the strip at the bottom of the picture names the mode
and the settings, so the monitor says what it shows): every big row and 75 / 90 Hz row locks, `late` 0, no resync, in PAL8 / PAL4 /
RGB444 / RGB555 with the scanlines, at x1 / x1.5 / x2 / x3 / x4; the refresh by lines is
the row's (1024x768 48.852 at 25.2-class clocks, 59.037 at 540; 1280x720 48.826 / 48.828;
1440x576 48.792 / 48.828; 1440x480 59.925 / 59.940; 640x480@90 90.000, @75 73.256 refitted
to 75.095 for the 48K frame; 1280x720@60 60.000). The line build (`~C video~` prints the
longest) is 6-13 us at 540 and 504, up to 19 us at 378 where the line is 22 us
(1280x720@60): the first build, a pixel a store, took 17 us for 1024 pixels and stopped
the output, so the builder writes words (two pixels), fetches once per source pixel and
dims as it fetches; the next lever, if a firmware needs it, is the HSTX expander's
n_shifts (x3 / x4 by the HSTX itself with 16-bit DMA, when a whole line is one scale and
h_active divides). `frank_video_set_window` no longer waits for ever on an output that has
stopped (100 ms). The AVI InfoFrame's 16:9 flag is settled: at 540 the monitor stretched
VIC 18 (720x576 at x1.5 with `frank_video_set_aspect_16_9`), VIC 30 (1440x576) and VIC 15
(1440x480) to 16:9, the strip legible at x1.5 and x3; on a 4:3 timing the flag shows
nothing, as before. The 75 / 90 Hz rows and 1280x720@60 at 378: picture and strip seen
by the owner after the branch's rebase onto f7ca6f5 (the HDMI drivers' DVI switch; the
test card feeds the audio ring itself, so it stays HDMI with its InfoFrame). **Phase 3
(2026-12-11): the PIO LUT back-end** (`FRANK_HDMI_BACKEND=lut`, opt-in; `pio` stays the
PIO boards' default): `drivers/video/pio/hdmi_lut.c` (the DMA chain, the converter and
serializer state machines, the line IRQ, four line buffers, `hdmi_lut_pump`) and the pure-C
line builder `tmds_lut.h` (pico-amiga's, taking `frank_line_t` in every format at every
scale, a kernel per format and scale in SRAM), the HDMI packets shared with HSTX
(`hstx_packet.c`), the entry window at ORIGIN(RAM) through `ld/frank_ram_first.ld`,
`frank_video_pump()` (the example's `frank_video_run` calls it), `frank_video_set_colour_snap`,
`frank_video_spare`, `frank_video_stalled_lines` and `frank_video_build_us` for a firmware's
PERF line, the knobs (`FRANK_HDMI_LUT_PAGES` 1 / 3..5, `_DIRECT`, `_PAIRS`, `_PIC_W`,
`_SCALES`, `_FORMATS`; the sizes in `building.md`: the full setting overflowed PICO_DV's
RAM by 8 KB against `video_pio.c`'s 11 KB heap, pico-amiga's setting fits), `tests/tmds_lut_test.c` on the host at the three settings and both lane
orders (every format, scale, dimming and window against a plain encoder; the fixed entries
at four polarities; every catalogue row laid out at the four clocks). The catalogue's LUT
rule: hsync 44 and a back porch of 10 as HSTX, every horizontal field even (a slot is two
pixels). **Run on m2p2 at 378 (an HSTX board on the LUT: the same pins) the same day:**
every LUT row of the clock (640x480@60 / 75 / 90, 720x480@60 / 90, 720x576@50 / 75,
800x600@50 / 60, 1024x768, 1280x720@60) in PAL8 / PAL4 / RGB444 / RGB555 at x1 / x1.5 /
x3 / x4 with the scanlines and the 16:9 flag, `late` 0, `stalls` 0 (the start fills the
serializer's FIFO before it runs), the refresh by lines the row's; a line build is 10-11 us
on average and 45 us at most (a 64-colour ramp line with the island: every colour of a line
is encoded for that line, pico-amiga's scheme, so a line's cost is its colours), against a
line of 31.7 us at 25.2 MHz, with three lines of slack. The 90 Hz rows with the scanlines
on cannot sustain 64-colour lines (a build per output line); a persistent page for a
firmware with one palette is the lever, not taken. **pico-amiga on the LUT, m2p2 at 378
the same day** (`-DVIDEO_LUT=ON`: its PICO_DV setting, 4 pages of 720, PAL8 / PAL4 x1 and
RGB444 x2, the audio ring 512): picture, HDMI sound and the menu as on HSTX, the heap
11 KB where HSTX leaves 21. **Z0 (Waveshare RP2350-PiZero), the go / no-go, the same
day:** pico-amiga's ZERO2 image on the LUT, picture, HDMI sound and the menu seen by the
owner: go. **The test card on Z0 at 252 the same day** (`examples/video`, the full
setting): the clock's four LUT rows (640x480@60 / 50, 720x480@60, 720x576@50; the 50 MHz
rows are HSTX's, the LUT's serializer runs at clk_sys / 10) at x2 / x3 / x4 in every
format, `late` 0, `stalls` 0, the build 16-17 us on average and 70 at most. **At 252
the builder is at its edge where every output line is built anew:** x1, x1.5 and the
scanlines (dim 1 / 2) on the card's 64-colour lines leave 20-30 % of the lines late
(the build 26-29 us on average against a line of 31.7); at 378 the same set was clean.
A firmware at 252 keeps x2 without scanlines on busy lines, or takes a persistent page
(not taken). **A rare audio dropout found and fixed there:** `build_line` zeroed the
audio credit at line 0 of every frame, up to four frames thrown away a frame (956 of
960 at 50 Hz, 0.4 % under the ACR's rate: the sink's FIFO ran dry every so often; the
owner heard it on ZERO2); the credit now runs across frames and the card's `hz`
reports 44099-44100 frames a second to the sink at 60 and 50 Hz; pico-amiga on ZERO2 with
the fix: the owner heard it clean, no dropout. `frank_hdmi_audio_starved`
counts the frames the ring did not hold (pico-amiga's PERF starve). **DV (PICO_DV, the
RAM floor) the same day, at 504 from pico-amiga's settings:** the first image panicked at
`hdmi_start`, "No PIO state machines are available" (read from `last_crash` over the Debug
Probe's SWD; the UART log cut off in the banner): the DV and MURM board files put the SDK's
video on pio1, which pico-amiga fills (the SD card, PS/2, the NES pad, I2S); with
`FRANK_PIO_VIDEO=0` (video_pio.c's pio0) picture, HDMI sound and the menu seen by the
owner. The LUT's first run at 504 (the serializer at clk_sys / 10: 50.4 MHz rows, or the
25.2 rows by a divider of 2). **M1 (MURM, the owner's VGA board) the same day:** a red
screen (pico-amiga's "no PSRAM") with two modules, the same on the `-DVIDEO_FRANK=OFF`
A/B, so not the video path: one module's PSRAM is on GPIO 8 (the display's G0 on a
Murmulator 1: unusable there), the other an RP2350B with its chip on 19 where the SDK's
package rule takes 47; a module with the chip on 47 runs (picture on VGA). The SDK now
probes the board file's `psram.cs` list in its order (`frank_psram_probe`,
pico-speccy's lists: M1 47 / 19, M2 and PC 47 / 8 / 0, DV and Z0 47 / 0), a failed
`frank_psram_init_cs` releases its pin, and `frank_psram_answered_cs` tells an empty
socket from a part that answered its ID and failed the read-back (pico-amiga's red
against yellow). The module "on 19" turned out an RP2350A (red, so 19 was its first
probe all along) with a bad joint on its chip: resoldered, it runs (the owner,
2026-12-12). The LUT itself on M1 is not seen (VGA there).
**Phase 4 (2026-12-13), the code, awaiting the bench:** `frank_hdmi_audio_rate(32000 | 44100 |
48000)` on all three HDMI back-ends, `hdmi_pio` included (its ACR, InfoFrame and credit a line
were 44.1 constants; the new ones are taken at the next blanking); `frank_audio_init(FRANK_AUDIO_HDMI,
rate)` passes the rate on (another rate fails, where it used to play at 44.1 unannounced);
`frank_hdmi_acr()` picks N and CTS for all of them: the recommended N, or the nearest that makes
CTS whole within 128 fs / 1500 .. / 300 (the only row that needs it: 33.6 MHz, 800x600 on the LUT
at 504, 44.1 kHz: CTS 37333.33 truncated was 9 ppm fast, N 6279 / CTS 37375 is exact; the host
test holds all 249 row-rates exact); the IEC 60958 channel status on HSTX and `hdmi_pio` as the
LUT sends it (bits 2, 24-27 the rate, 33; HSTX's said 44.1 at every rate). The test card:
`~C rate R~`, the rate on the strip, `~C hz S~` over S seconds with the starved frames of the run.
Not yet: M1's HDMI on the LUT, 540 on the LUT, the 1-page setting measured against `hdmi_pio`
on a board (phase 8); the 630 MHz twins
(no such clock in the SDK's rules, deferred); the existing examples' captured frames on
every HSTX board. The text below is the proposal as
written; where the code deviates it says so in `frank/video.h` (the window in output
pixels with the line's own `xscale`, no `xscale2`).
Written from a reading of frank-sdk at 934e6f8 (2026-12-10, version.txt 0.1.0, no tags
yet), frank-apple release_2_00, pico-amiga 16629c5 and pico-speccy 712a87f5. The first
revision checked it against both projects' mode tables (`video_modes.c`,
`video_mode_table.h`, `Config.h`, `VIDEO::Reset`, `vga_timing_test.c`): the 630 MHz set
and the VGA twins at 540 / 630 went into the table, the places where the two projects'
numbers differ are named, VGA PWM on PIO and the TV / SOFTTV / TFT displays are in. The
second revision dropped versioning altogether: **the existing `frank/video.h` is extended
in place**, under its own `frank_video_*` names, in one code path, on a branch of
frank-sdk. The third checked every claim about frank-sdk against the repository itself
(`frank/video.h`, `frank_video.c`, the five backends, `CMakeLists.txt`, `boards/*.yaml`,
`ld/memmap_frank.ld`, `docs/licence-audit.md`, `docs/provenance.md`, `docs/gotchas/`):
the CMake names, the boards per backend, the audio rate, the licence position, the
composite driver's lineage and the Z0 note are now as the SDK has them. Nothing in it has
been built or run against frank-sdk. Laid out like frank-sdk's `docs/migrations/*.md`,
so it can move there as it is.

## Why

pico-amiga and pico-speccy are emulators of 50 Hz PAL machines. They run on the same
boards as the FRANK fleet (M1, M2, PC, Z0, plus the Pico DV and the W modules) and want
to move onto frank-sdk. frank-apple 2.00 moved its whole video onto `frank/video.h`.
These two cannot do that yet, because the API stops short of what they draw:

| | frank-sdk `frank/video.h` today | pico-amiga | pico-speccy |
|---|---|---|---|
| Output modes | 640x480@60 everywhere (320x240 doubled, or 640x480); HSTX also 800x600@72 | 640x480@60, 720x480@60, **720x576@50**, 800x600@50 / @60 | the same, plus Pentagon 48.83 Hz, 75 and 90 Hz (378 MHz), big modes 1024x768 / 800x600 x3 / 1280x720 / 1440x576 / 1440x480 at x1.5–x4, 16:9; composite PAL / NTSC and a 320x240 TFT on their boards |
| Pixels | 8-bit index, one 256-entry palette a frame | 12-bit 0x0RGB direct, or an index into **the line's own palette**, or 4-bit pairs (interlace) | 8-bit with a per-line palette (`lpal`), 640-wide rows (DS80, GMX) |
| clk_sys | multiples of 126 MHz | 252, 378, 504, 540 | 252, 378, 504, 540, 630 |
| Emulation pacing | `frank_video_frame_count()` | output lines (`video_lines()`): a frame starts at 70% of the scan | the same idea (V-Sync off: lines in 20 ms) |
| HDMI audio | one 44.1 kHz ring (`frank_hdmi_audio_write`); the HSTX driver knows 32 / 44.1 / 48 inside (`get_acr_params`) but the API fixes 44.1; on `hdmi_pio` the ring is averaged 4:1 to its 11025 Hz; none on murm | 48 kHz, data islands built by the scanout | HDMI audio mixed into its own scanout |
| HDMI or VGA | chosen per build (`FRANK_VIDEO_OUT`) | probed at boot, one image a board | probed at boot, one image a board |
| Extras | | scanlines | scanlines, CRT palette + grille, capture-safe colours, clock pair drive strength, VGA PWM |

Today each project carries its own scanouts: `src/pico/video_{hstx,pio,vga}.c`,
`tmds_*.h` and `hdmi_audio.c` in pico-amiga, and `src/drivers/{hdmi,vga-nextgen,tv,
tv-software,st7789}` in pico-speccy. This plan moves that work into frank-sdk, where any
PAL emulator (BK, NES PAL, Speccy) and any firmware that wants 50 Hz or more than 256
colours can use it.

## One header, extended in place

- **`frank/video.h` stays the header and `frank_video_*` the prefix.** Nothing that
  exists is renamed, removed or given a second signature. Everything new is a new
  function with a new name in the same header. There is no API version, no CMake
  option for it, no second library and no shim.
- **The three calls that already mean something keep meaning it:**

  | Existing call | Stays | The new thing next to it |
  |---|---|---|
  | `frank_video_set_mode(int w, int h)`: 320x240 or 640x480 | as is: 640x480@60 with a 320x240 window doubled, or a 640x480 window (on `hdmi_pio` 16 colours there, `FRANK_VIDEO_HIRES_PIO_COLOURS`; 256 on HSTX and VGA PIO) | `frank_video_select_mode(int id)`: a mode from the catalogue; `frank_video_set_timing(const frank_timing_t *)`: a row of the firmware's own |
  | `frank_video_set_row_callback(const uint8_t *fn(row))`: a PAL8 row on the frame palette | as is | `frank_video_set_line_callback(fn)`: `void fn(row, sub, frank_line_t *)`, a line in any format with its own palette |
  | `frank_video_set_palette(const uint8_t *rgb888, int stride)` | as is: the frame palette (converted once, at the vblank, as `pal16_next` is today; 256 entries, not worth a second call) | |
  | `frank_video_set_framebuffer`, `_width`, `_height`, `_init`, `_start`, `_run(idle)`, `_frame_count`, `_backend`, `_set_vsync_callback`, `_set_dvi`, `_set_composite_pal`, `frank_hdmi_audio_write` / `_free` / `_consumed` | as is | `frank_hdmi_audio_rate()` next to the ring |

- **One code path.** The existing calls are reimplemented on the new line builder:
  `frank_video_set_mode(320, 240)` is `select_mode(FRANK_MODE_640x480_60)` plus a window
  of 320 x 240 at `xscale2 = 4`, `yscale = 2`; `set_row_callback(fn)` is a built-in line
  callback that hands `fn(row)` on as PAL8 on the frame palette. There are not two
  scanouts in the library, an old and a new; there is one, and the old calls are its
  simplest use. That is how pico-sdk, Zephyr and ESP-IDF grow: by adding, with the name
  in the source staying the name in `nm`, in the debugger and in the IDE. (The first
  draft's versioned symbols and the second's second header were dropped for that.)
- **What that costs:** the machine code behind the existing calls changes for every
  firmware on the SDK, frank-apple included. So the check is behavioural, not byte for
  byte: every existing example gives the same captured frame on every board it builds
  for, before the branch merges (phase 1 below), and again at every phase. A firmware
  that wants the old `hdmi_pio` unchanged keeps it: it is a backend
  (`FRANK_HDMI_BACKEND=pio`), and backends are chosen in CMake as they are today.
- **Backends are the only build-time choice**, and the existing one grows:
  `FRANK_HDMI_BACKEND` = `hstx` | `pio` | `murm` | **`lut`** (new); `FRANK_VGA_BACKEND` =
  `hstx` (DispHSTX) | `pio` | **`hstx_pwm`** (new); `FRANK_VIDEO_OUT` = `hdmi` | `vga` |
  `composite` (kept as the name of SOFTTV) | **`auto`** | **`tv`** | **`tft`** (new).
  The defaults stay what `CMakeLists.txt` does today: the HDMI backend is the board's
  `video.hdmi.backend` from its yaml, `hstx` is refused on a board whose HDMI pins are out
  of HSTX's reach, and `lut` gets the same guard as `pio`. A backend that cannot take a
  line format refuses the call with a return value, it does not silently reduce.
- **Where it is written:** on a branch of frank-sdk, with pico-amiga's submodule pointed
  at the branch and pico-amiga as the first consumer. One copy of the code from the
  first commit; pico-speccy does not grow one of its own meanwhile.
- **The SDK version:** `version.txt` says 0.1.0 and there is no tag yet; the merge is
  the next minor (0.2.0) and, if the owner starts tagging, its first tag. Firmwares move
  their submodule when they choose to. A semver major only if and when `hdmi_pio` is
  retired (the last phase, optional).
- In one firmware there is one backend and one `DMA_IRQ_0`: the old calls and the new
  drive the same scanout, the last call wins.

## The additions to `frank/video.h`

```c
/* Next to what is there already (init, start, run, set_mode(w, h), set_row_callback,
 * set_palette, framebuffer, frame_count, backend, frank_hdmi_audio_write). */

/* ---- modes ---- */
typedef struct {
    uint32_t pixel_hz;
    uint16_t h_active, h_fp, h_sync, h_bp;     /* output pixels */
    uint16_t v_active, v_fp, v_sync, v_bp;     /* lines: the total is the sum, never "the last line" */
    uint8_t  hsync_neg, vsync_neg, hz;
    uint8_t  vic;                              /* CEA VIC for the AVI InfoFrame; 0: none */
} frank_timing_t;

enum { FRANK_VB_HSTX, FRANK_VB_PIO_LUT, FRANK_VB_PIO, FRANK_VB_VGA_PIO, FRANK_VB_VGA_HSTX,
       FRANK_VB_SOFTTV, FRANK_VB_TV, FRANK_VB_TFT };

/* The SDK's own mode ids: append only. A firmware maps its NVS byte onto them. */
enum {
    FRANK_MODE_640x480_60,  FRANK_MODE_640x480_50,  FRANK_MODE_720x480_60,  FRANK_MODE_720x576_50,
    FRANK_MODE_640x480_90,  FRANK_MODE_640x480_75,  FRANK_MODE_720x480_90,  FRANK_MODE_720x576_75,
    FRANK_MODE_1024x768_X4, FRANK_MODE_1024x768_X3, FRANK_MODE_800x600_X3,  FRANK_MODE_800x600_X2,
    FRANK_MODE_720x576_50_169, FRANK_MODE_1280x720_X3, FRANK_MODE_1440x576_X3,
    FRANK_MODE_1280x720_60, FRANK_MODE_1440x480_60, FRANK_MODE_800x600_60,  FRANK_MODE_800x600_72,
    FRANK_MODE_TV_PAL, FRANK_MODE_TV_NTSC, FRANK_MODE_TFT_320x240,
};

/* Pure C, no SDK headers (host-tested): the timing of mode m on backend vb at
 * clk_sys mhz; false when that backend cannot make it at that clock. */
bool frank_video_timing(int m, int vb, unsigned mhz, frank_timing_t *t);
/* Before start, or while running (a black frame in between). false: not here.
 * set_mode(w, h) is select_mode(FRANK_MODE_640x480_60) plus a window. */
bool frank_video_select_mode(int m);
/* A row of the firmware's own, outside the catalogue (the same checks apply). */
bool frank_video_set_timing(const frank_timing_t *t);
int  frank_video_mode(void);
const frank_timing_t *frank_video_cur_timing(void);

/* ---- the window: where the source sits in the output ---- */
typedef struct {
    int16_t x, y;            /* the picture's top left, output pixels / lines */
    int16_t src_x, src_y;    /* first source column / row shown (a cut) */
    int16_t w, h;            /* source columns / rows shown */
    uint8_t xscale2;         /* across, in halves: 2 = x1, 3 = x1.5, 4 = x2, 6 = x3, 8 = x4 */
    uint8_t yscale;          /* down: 1..4 */
    uint16_t border;         /* RGB444 around the picture */
} frank_window_t;
void frank_video_set_window(const frank_window_t *w);   /* from the next frame */

/* A 50 Hz mode's line count fitted to the emulated frame (period in ns, e.g.
 * Pentagon 71680 T at 3.5 MHz = 20480000 ns): the display then runs at the
 * machine's rate. 0: the table's own. Ignored by the 60 Hz entries. */
void frank_video_fit_frame(uint32_t frame_ns);
/* AVI InfoFrame: 4:3 or 16:9 (the VIC follows the mode where it is CEA) */
void frank_video_set_aspect_16_9(bool wide);

/* ---- lines ---- */
/* 12-bit formats, every backend; 24-bit ones (XRGB8888 pixels, or PAL8 through an
 * XRGB8888 palette), HSTX and TFT only. frank_video_formats() says which this
 * backend takes; a firmware picks per board, there is no build-wide depth. */
enum { FRANK_PX_PAL8, FRANK_PX_PAL4, FRANK_PX_RGB444, FRANK_PX_RGB555,
       FRANK_PX_XRGB8888, FRANK_PX_PAL8_XRGB };
enum { FRANK_LINE_DIM = 1, FRANK_LINE_DIM2 = 2 };      /* to 3/4, to 1/2 */
uint32_t frank_video_formats(void);                    /* bit n = FRANK_PX_n accepted */

typedef struct {             /* explicit widths: shared with -fno-short-enums code */
    const void     *px;      /* SRAM; NULL: the line in the border colour */
    const void     *pal;     /* PAL8 / PAL4: this line's palette, uint16_t RGB444 or
                                uint32_t XRGB8888 by fmt; NULL: the frame's */
    const void     *pal_odd; /* NULL, or the palette of the odd output columns: a CRT
                                grille (pico-speccy's phase A / B tables) */
    uint16_t w;              /* pixels in this line */
    uint8_t  fmt;
    uint8_t  xscale;         /* source columns a pixel covers: 1, or 2 (a lores line
                                in a hires-wide window: pico-amiga's DIRECT rows) */
    uint8_t  flags;
} frank_line_t;

/* Source row `row`; `sub` = which of its output lines (yscale 2). On the video
 * core, LEAD lines before the beam: must only point at a finished row.
 * set_row_callback(fn) is a built-in one that returns fn(row) as PAL8. */
typedef void (*frank_video_line_fn)(uint32_t row, uint32_t sub, frank_line_t *out);
bool frank_video_set_line_callback(frank_video_line_fn fn);   /* false: this backend takes PAL8 only */

/* ---- timing for the firmware ---- */
uint32_t frank_video_lines(void);        /* output lines begun since start */
uint32_t frank_video_frame_lines(void);  /* lines a frame (v_total) */
uint32_t frank_video_late_lines(void);   /* lines sent before they were built */
/* On the video core, inside frank_video_run's idle: build lines up to LEAD.
 * Needed by backends that encode on the CPU (PIO LUT, SOFTTV) and by the TFT's
 * frame push; a no-op elsewhere. */
bool frank_video_pump(void);

/* ---- outputs ---- */
int  frank_video_probe(void);            /* FRANK_VIDEO_OUT=auto: HDMI or VGA on the shared pins */
void frank_hdmi_audio_rate(uint32_t hz); /* 32000, 44100, 48000 */
/* Palette colours snapped to the levels whose doubled TMDS pair is one symbol, for
 * capture cards (pico-speccy's Capture-safe colours, hdmi_snap). PIO LUT only: on
 * HSTX the expander makes the symbols and this returns false, as on pico-speccy's
 * expander build today. */
bool frank_video_set_colour_snap(bool on);
void frank_video_set_clock_drive(bool soft);
enum { FRANK_VGA_SOLID, FRANK_VGA_CHECKER, FRANK_VGA_DITHER2, FRANK_VGA_DITHER4, FRANK_VGA_PWM };
bool frank_video_set_vga_colour(int mode);   /* live; PWM is reboot-class: false then */
void frank_video_set_vga_pwm_phase(int n);   /* 0..3 */
/* TFT: backlight 0..10 (PWM), the panel's MADCTL flags and inversion (read at init) */
void frank_video_tft_brightness(int level);
void frank_video_tft_panel(uint8_t madctl, bool invert);
```

## How it works

```
 firmware (core 0 / core 1)          frank_video (core 1)                   pins
 ┌──────────────────────┐ line_cb(r,s)┌──────────────────────────┐  DMA  ┌──────────┐
 │ its picture in its   │◄────────────│ line builder, LEAD lines │──────►│ HSTX     │
 │ own format           │ frank_line  │ ahead of the beam:       │       │ PIO LUT  │
 │ (amiga_row_t, ZX fb) │────────────►│  mode + window -> row    │       │ VGA PIO  │
 └──────────────────────┘             │  line -> native format   │       │ SOFTTV   │
          ▲ frank_video_lines()       │  sync, islands, borders  │       │ TV, TFT  │
          └───────────────────────────┴──────────────────────────┘       └──────────┘
```

1. For output line `l`, the builder works out from the mode and the window whether it is
   blanking, border or picture. For a picture line it finds the source `row` and `sub`.
2. It calls the line callback: `fn(row, sub, &line)`. The firmware returns a pointer to
   pixels already drawn in SRAM. The cost is a switch and a store; the IRQ contract is
   today's. A firmware on `set_row_callback` goes through the built-in PAL8 callback.
3. It turns the line into the backend's native form (table below) and adds the sync,
   the data island (audio), the video guard band and the border.
4. The firmware paces itself by `frank_video_lines()`. pico-amiga starts a frame when
   the scan is 70% into the picture, which leaves one framebuffer with no cut. A 60 Hz
   mode with 50 Hz emulation counts 20 ms in lines, which gives a moving cut, like
   pico-speccy's V-Sync off.

The video core: `frank_video_run(idle)` (already in the SDK). Line interrupts run on
their own. `idle` is the firmware's work in small steps, with `frank_video_pump()` in
between. pico-amiga works this way now with `amiga_render_pump()`, the other way round.

## Modes

**Numbers:** the SDK's own ids (`FRANK_MODE_*`, append only). The NVS byte stays the
firmware's: pico-speccy's `Config::VM_*` and pico-amiga's `video_modes.h` keep their
numbers and each maps them in one table (`VM_720x576_50 -> FRANK_MODE_720x576_50`,
pico-amiga's 17 `-> FRANK_MODE_800x600_60`). The SDK does not know which project a
mode came from; frank-react's 800x600@72 is one more row. The tables below are still
indexed by pico-speccy's VM numbers, because that is what both projects' notes and
bench logs use. The table is pure C, built on the host and checked there (pico-speccy
`tools/vga_timing_test.c`, pico-amiga `host/tests` / `tmds_test`).

### What decides whether a variant fits

A mode has variants for the clock.
- **HSTX:** clk_hstx = clk_sys / 1..4 (a two-bit field, no fraction), five of its cycles
  a pixel: the pixel clock is clk_sys / 5, 10, 15 or 20. clk_hstx = clk_sys / 1 at
  378 MHz gives 75.6 MHz: 720p and 1024x768 at 378 are HSTX-only (pico-speccy's
  `HDMI_HSTX == 2`, the TMDS expander). At 630 MHz 126 MHz is out of reach (630 / 5),
  so the standard set has 31.5 MHz twins at clk_hstx 157.5 = 630 / 4.
  **Open, for the bench (the odd divider):** clk_hstx has no DC50 bit (only the GPOUT
  generators have one), so an odd divider gives it an unequal duty cycle, and the
  serializer is DDR: the two half-bits of a cycle are then unequal (pico-speccy
  `hdmi_hstx.c`, which logs it as a fact and not a diagnosis). On m2p2 (hw 2026-09-23)
  clk_sys 378 = / 3 showed artefacts and 504 = / 4 was clean, but whether the divider
  or the line ISR's budget at 378 was the cause was not established. From that
  pico-speccy gives its HSTX big modes even dividers only (800x600 at 540: 54 MHz =
  540 / 2, a 1728-px line) while its standard modes at 378 still run clk_hstx 126 =
  378 / 3. pico-amiga runs 800x600 at 540 at 36 MHz (540 / 15, clk_hstx 180 = 540 / 3)
  on HSTX as well as PIO, taken over with the 540 MHz scheme (d3985f6) without a
  board report at that clock. **Settled on m2p2, 2026-12-11: / 3 is clean** (both
  36 MHz rows at 540 and every 25.2 MHz row at 378, all four line formats, on the
  owner's monitor; open decision 2). / 15 stays in the rule.
- **PIO HDMI:** 10 PIO cycles a pixel, a divider of a whole or half number >= 1 (2.5 at
  630 for the 25.2 MHz modes: no twins there). The ceiling is 54 MHz at 540.
- **VGA PIO:** any integer divider (a half at 378 for 63 MHz), and a monitor that
  knows the line rate.
- **VGA HSTX:** clk_hstx / k, k whole: 126 / k at 252, 378 and 504 (21 and 25.2 MHz),
  135 / k at 540 (27 MHz, k 5) and 157.5 / k at 630 (26.25 MHz, k 6). The 75 / 90 Hz
  set (37.8 MHz) is in none of those and stays off VGA HSTX.
- **SOFTTV / TV:** the composite line is 64 us (PAL) or 63.5 us (NTSC) whatever the
  clock; the DAC sample rate is the PIO's divider, chosen so a line is a whole number
  of samples (pico-speccy: 1152 bytes a line at most).
- **TFT:** no clock to fit; the SPI runs at `graphics_max_tft_freq_mhz` (62.5 MHz:
  a 320 x 240 x 16-bit frame in about 20 ms).

### The modes

What each mode shows of the source:

| VM | Mode | Source shown | Scale | Backends | Refresh | Notes |
|---|---|---|---|---|---|---|
| 0 | 640x480@60 | 320 x 240 | x2 | all | 60 | default: every display takes it; `set_mode(w, h)`'s mode |
| 1 | 640x480@50 | 320 x 240 | x2 | all | per machine | Pentagon 48.82 / 48K 50.08 / 128K 50.02 |
| 2 | 720x480@60 | 360 x 240 | x2 | all | 60 | 505 lines (pico-speccy) or 504 (pico-amiga): the timings below |
| 3 | 720x576@50 | 360 x 288 | x2 | all | 50 / per machine | |
| 4 | 640x480@90 | 320 x 240 | x2 | HSTX, PIO | 90.17 | 37.8 MHz, clk_sys 378 only, V-Sync off |
| 5 | 640x480@75 | 320 x 240 | x2 | HSTX, PIO | 73–75 per machine | the same |
| 6 | 720x480@90 | 360 x 240 | x2 | HSTX, PIO | 90.17 | the same |
| 7 | 720x576@75 | 360 x 288 | x2 | HSTX, PIO | 75 per machine | the same |
| 8 | 1024x768 | centre 256 x 192 | **x4** | HSTX, PIO (VGA at 504) | 59.04 at 540, else per machine | no border |
| 9 | 1024x768 | 320 x 240 -> 960 x 720 | **x3** | HSTX, PIO (VGA at 504) | the same | centred |
| 10 | 800x600 | centre 264 x 200 | **x3** | HSTX, PIO (VGA at 378) | per machine | paper + a thin border |
| 11 | 800x600@50 | 360 x 288 -> 720 x 576 | x2 | all | 50 / per machine | framed (`x2_pad`) |
| 12 | 720x576@50 16:9 | 360 x 288 -> 540 x 576 | **x1.5** across | HSTX | 50 | AVI InfoFrame 16:9 (VIC 18 at 540): a 4:3 picture keeps its shape on a 16:9 screen |
| 13 | 1280x720 (16:9) | 320 x 240 -> 960 x 720 | **x3** | HSTX, PIO | per machine | 160-px bars |
| 14 | 1440x576 (16:9) | 360 x 288 -> 1080 x 576 | **x3** across, x2 down | HSTX, PIO | per machine | 180-px bars; CEA 1440x576p50 at 540 |
| 15 | 1280x720@60 | 320 x 240 -> 960 x 720 | x3 | HSTX | 60.00 | clk_sys 378 only |
| 16 | 1440x480@60 | 360 x 240 -> 1080 x 480 | x3 across, x2 down | HSTX, PIO | 59.93 / 59.94 | CEA VIC 15 at 540 |
| 17 | 800x600@60 | 360 x 288 -> 720 x 576 | x2 | HSTX, PIO | 60.0 | pico-amiga's; framed |
| 18 | 800x600@72 | 320 x 240 -> 640 x 480 | x2 | HSTX | 72 | frank-sdk's (frank-react) |
| - | TV PAL / NTSC | 360 x 288 (PAL) / 320 x 240 (NTSC) | x1 | SOFTTV, TV | 50 / 60 | 625 or 624 / 525 or 524 lines, 4.43 / 3.58 MHz carrier (pico-speccy `tv_out_mode_t`) |
| - | TFT 320x240 | 320 x 240 | x1 | TFT | the push rate | ST7789 / ILI9341 over PIO SPI; no border |

"Per machine": a 50 Hz mode's line count is fitted to the emulated machine's frame
rate (pico-speccy `graphics_big_mode_fit()`: lines = pixel clock x frame T-states /
(line length x CPU clock), rounded, never fewer than the vertical blanking needs). The
picture then runs at the machine's own 48.83 / 50.08 / 50.02 Hz, with no frame dropped
or repeated. The 60 Hz entries keep their line count (V-Sync off). Here that is
`frank_video_fit_frame()` (above); it reproduces every hand-chosen count of pico-speccy's
HSTX-era rows (645 / 629 / 630, 620 / 605 / 605, 646 / 630 / 631, VGA 512 / 499 / 500 and
626 / 611 / 611). The Amiga's PAL frame (313 x 227 colour clocks, 49.92 Hz) can use it
too.

### The timings

From pico-speccy `src/drivers/graphics/video_mode_table.h` and pico-amiga
`src/pico/video_modes.c`. "Pentagon" is the line count before the per-machine fit.
pico-amiga's 800x600@50 rows are the same entries fitted to 50.0 Hz.

**Line counts are totals here, and in the SDK's table.** pico-speccy's HDMI `v_total`
is the last line (524 = 525 lines, `hdmi.c`), its VGA `vga_v_total` is the count
(lines 0..v_total-1, `vga.c`), and a VGA entry that leaves `vga_v_total` at 0 inherits
the HDMI number and runs one line short: pico-speccy's VGA 640x480@60 is 800 x 524
(60.11 Hz) where pico-amiga's is 525. Every SDK row carries its own total; nothing
inherits.

**Standard size (25.2 MHz at 252 / 378 / 504; 27 MHz at 540; 31.5 MHz at 630):**

| VM | clk_sys | Backends | Pixel clock | Total | Refresh |
|---|---|---|---|---|---|
| 0 | any | HDMI, VGA | 25.2 MHz | 800 x 525 (pico-speccy VGA: 524) | 60.0 Hz |
| 0 | 540 | HDMI, VGA HSTX | 27 MHz | 856 x 525 (VGA 526) | 60.08 Hz |
| 0 | 630 | HSTX | 31.5 MHz | 1000 x 525 | 60.0 Hz |
| 0 | 630 | VGA HSTX | 26.25 MHz | 832 x 526 | 60.0 Hz |
| 1 | any | HDMI | 25.2 MHz | 800 x 645 / 629 / 630 | 48.84 / 50.08 / 49.99 Hz |
| 1 | 540 | HDMI | 27 MHz | 856 x 646 / 630 / 631 | 48.83 / 50.07 / 49.99 Hz |
| 1 | 630 | HSTX | 31.5 MHz | 1000 x 645 / 629 / 630 | per machine |
| 1 | any | VGA, re-timed | 21 MHz (126/6) | 840 x 512 / 499 / 500 | 48.83 / 50.10 / 50.00 Hz |
| 1 | any | VGA PIO, legacy | 19.894737 MHz | 800 x 511 / 499 / 498 | pico-speccy v1.0.6's, see below |
| 1 | 540 | VGA HSTX | 27 MHz | 1080 x 512 / 499 / 500 | 48.83 / 50.10 / 50.00 Hz |
| 1 | 630 | VGA HSTX | 26.25 MHz | 1048 x 513 / 500 / 501 | per machine |
| 2 | any | HSTX, PIO | 25.2 MHz | 832 x **505** (pico-speccy) / **504** (pico-amiga) | 59.98 / 60.10 Hz |
| 2 | any | VGA, re-timed | 25.2 MHz | 824 x 510 | 59.97 Hz |
| 2 | any | VGA PIO, legacy | 27 MHz | 880 x 521 | 58.9 Hz |
| 2 | 540 | HDMI | 27 MHz | 864 x **521** (pico-speccy) / **520** (pico-amiga) | 59.98 / 60.10 Hz |
| 2 | 540 | VGA | 27 MHz | 880 x 511 (pico-speccy HSTX) / 864 x 520 (pico-amiga PIO) | 60.0 Hz |
| 2 | 630 | HSTX | 31.5 MHz | 1040 x 505 | 59.98 Hz |
| 2 | 630 | VGA HSTX | 26.25 MHz | 856 x 511 | 60.0 Hz |
| 3 | any | HSTX, PIO | 25.2 MHz | 832 x 620 / 605 / 605 | 48.85 / 50.06 / 50.06 Hz |
| 3 | any | VGA, re-timed | 25.2 MHz (126/5) | 824 x 626 / 611 / 611 | 48.85 / 50.05 / 50.05 Hz |
| 3 | any | VGA PIO, legacy | 27 MHz | 880 x 628 / 614 / 612 (pico-speccy); 880 x 614 (pico-amiga, 49.97 Hz) | |
| 3 | 540 | HDMI | 27 MHz | 864 x 640 / 624 / **625** (CEA 576p, VIC 17) | 48.83 / 50.08 / 50.00 Hz |
| 3 | 540 | VGA | 27 MHz | 880 x 628 / 613 / 613 (pico-speccy HSTX) / 864 x 625 (pico-amiga PIO) | |
| 3 | 630 | HSTX | 31.5 MHz | 1040 x 620 / 605 / 605 | per machine |
| 3 | 630 | VGA HSTX | 26.25 MHz | 856 x 628 / 612 / 613 | per machine |
| 4, 6 | 378 | HSTX, PIO | 37.8 MHz | 800 x 525, 832 x 505 | 90.17 / 89.97 Hz |
| 5, 7 | 378 | HSTX, PIO | 37.8 MHz | 800 x 645 / 629 / 630; 832 x 620 / 605 | 73.4–75.2 Hz |

Notes on the rows:
- **VM 2 differs by a line** between the projects (505 / 521 pico-speccy, 504 / 520
  pico-amiga). Both are proven on their own sinks. The SDK takes pico-speccy's, which
  came out of the 720-line audio work on the capture card and the TVs, and pico-amiga
  re-checks on its sinks in phase 6.
- **The legacy PIO VGA rows** (pico-speccy builds without `VGA_HSTX`: 19.894737 MHz
  for VM 1, 27 MHz with an 880-px line for VM 2 / 3) are kept by pico-speccy for
  monitors with stored analogue geometry and pinned by `vga_timing_test`'s "PIO
  compatibility" check. `frank_video_fit_frame()` cannot derive them (it gives 509
  where the table says 511, 613 where it says 612), so they are rows of their own,
  behind a board flag (`FRANK_VGA_LEGACY_TIMING`). Whether M1 / DV / Z0 want them at
  all is an open decision (below): m1p2 took the re-timed rows on 2026-09-23, and
  pico-amiga runs the re-timed numbers on PIO VGA today.
- **720x576@60** (pico-speccy's table [8], [25] and the 630 twin, `v_active >
  v_total`) is unreachable: no `Config::VM_*` maps to it (`VIDEO::Reset` sends
  `VM_720x576_50` to [4]..[6], and `graphics_fast_mode` notes [8] has no twin). Dropped.
- **Composite** (SOFTTV, TV): 625 / 624 lines at 15.625 kHz, 525 / 524 at 15.734 kHz;
  the line count is pico-speccy's `NUM_TV_LINES_t`, the carrier its `COLOR_FREQ_t`.
  `fit_frame()` does not apply: a TV wants its own line count.

**Big modes:**

| VM | clk_sys | Backends | Pixel clock | Total (Pentagon) | Refresh |
|---|---|---|---|---|---|
| 8, 9 | 540 | HSTX, PIO | 54 MHz | 1152 x 794 | 59.04 Hz (fixed) |
| 8 | 504 (HSTX also 252) | HSTX, PIO | 50.4 MHz | 1280 x 806 | per machine |
| 9 | 504 (HSTX also 252) | HSTX, PIO | 50.4 MHz | 1278 x 808 | per machine |
| 8, 9 | 504 | VGA | 63 MHz | 807 lines | per machine |
| 8, 9 | 378 | HSTX | 75.6 MHz | 1920 x 806 | per machine |
| 10, 11 | 378 | HSTX, PIO | 37.8 MHz | 1008 x 768 | per machine (pico-amiga: 1008 x 750, 50.0 Hz) |
| 10, 11 | 252, 504 | HSTX | 50.4 MHz | 1600 x 645 | per machine (pico-amiga: 1600 x 630, 50.0 Hz) |
| 10, 11 | 540 | HSTX | 54 MHz | 1728 x 640 | per machine |
| 10, 11 | 504 | PIO | 33.6 MHz | 1056 x 652 | per machine (pico-amiga: 1056 x 636, 50.03 Hz) |
| 10, 11 | 540 | PIO | 36 MHz | 1152 x 640 | per machine (pico-amiga: 1056 x 682 for 11, on HSTX too: / 3, clean on m2p2) |
| 11 | any | VGA | 42 MHz | 1108 x 628 | 60.36 Hz (VESA 800x600@60's line count) |
| 11 | 540 | VGA | 36 MHz | 1024 x 625 | 56 Hz (VESA 800x600@56; pico-amiga) |
| 13 | 504 (HSTX also 252) | HSTX, PIO | 50.4 MHz | 1344 x 768 (64-px blanking) | per machine |
| 13 | 540 | HSTX, PIO | 54 MHz | 1440 x 768 | per machine |
| 13 | 378 | HSTX | 75.6 MHz | 1980 x 782 (CEA 720p50's line) | per machine |
| 14 | 504 (HSTX also 252) | HSTX, PIO | 50.4 MHz | 1614 x 640 | per machine |
| 14 | 540 | HSTX, PIO | 54 MHz | 1728 x 640 (CEA 1440x576p50, VIC 30) | per machine |
| 15 | 378 | HSTX | 75.6 MHz | 1680 x 750 | 60.00 Hz |
| 16 | 504 (HSTX also 252) | HSTX, PIO | 50.4 MHz | 1602 x 525 | 59.93 Hz |
| 16 | 540 | HSTX, PIO | 54 MHz | 1716 x 525 (VIC 15) | 59.94 Hz |
| 17 | 252, 504 | HSTX | 50.4 MHz | 1344 x 625 | 60.0 Hz |
| 17 | 378 | HSTX, PIO | 37.8 MHz | 1008 x 625 | 60.0 Hz |
| 17 | 504 | PIO | 33.6 MHz | 896 x 625 | 60.0 Hz |
| 17 | 540 | HSTX (/ 3, clean on m2p2), PIO | 36 MHz | 960 x 625 | 60.0 Hz |
| 18 | 252, 504 | HSTX | 50.4 MHz | 1040 x 666 | 72 Hz (frank-sdk's, frank-react) |

No big mode and no 75 / 90 Hz set at 630 (pico-speccy offers none there either).

### What the big modes need beyond a timing row

(As built, 2026-12-11, HSTX: the rows above are `frank_video_modes.c`'s, one SDK mode id
per output timing, the scale the window's; `frank_line_t.xscale` 1 / 2 / 3 / 4 /
`FRANK_XSCALE_3_2`; `FRANK_VIDEO_MAX_W` for the line buffers; the VIC in the row, 17 -> 18
with `set_aspect_16_9`. 1280x720 at 50.4 MHz has its 64 px of blanking as 4 / 48 / 12,
pico-speccy's 2 / 48 / 14 moved by 2 px for HSTX's back porch rule.)

1. **Scales x1.5, x3 and x4**, not only x1 and x2, across and down independently. Here a
   source pixel does not fall on whole two-pixel slots:
   - the PIO converter sends two output pixels a slot;
   - HSTX doubles by 16-bit DMA.

   pico-speccy solves both ("x3 line layouts", `hdmi_x3_layouts[]`, one per mode and
   clock): the converter runs one byte per output pixel, control bytes go twice, and
   x3 / x1.5 use pair entries of two different colours. See its notes:
   `video-hdmi-vga.md`, "Packed-pair modes in the x4 / x3 / x1.5 scalers" (x4 fix
   hw-confirmed DVp2w 2026-11-05). The PIO LUT backend has these pair entries already
   for hires (`tab_mix`).
2. **Wider lines:** up to 1980 pixels. pico-amiga's LUT line is sized for 1056
   (`TL_LINE_MAX` 528 slots). Either the line buffers grow (SRAM, 2 bytes a slot x 4
   lines), or the widest modes are HSTX-only where they already are.
3. **The per-machine line count** (`frank_video_fit_frame()`).
4. **The AVI InfoFrame:** the aspect (4:3 / 16:9) and the VIC where the timing is CEA:
   - VIC 17 / 18: 576p50, 4:3 / 16:9;
   - VIC 30: 1440x576p50;
   - VIC 15: 1440x480p60;
   - VIC 1: 640x480.

   psx_video sends VIC 1 for 640x480 and 0 otherwise today.
5. **HDMI audio at any pixel clock:** ACR N/CTS from the pixel clock (75.6 MHz at 378,
   54 at 540), and the sample credit per line from the line length.

What was learnt on the hardware and goes into the code as rules:
- **HSTX: no RAW_REPEAT / TMDS_REPEAT for the blanking.** With `RAW_REPEAT | 688` a blank
  line played ~300 pixels, the frame ran at 63 Hz and no display locked (pico-amiga on
  PCp2 and MURM2, 2026-10-29). Split into runs of 255 the stream fell apart. Every
  control period is a RAW run, one word a pixel, as pico-speccy paces it. The test is
  lines a second, per mode.
- Some sinks refuse certain line lengths: at 25.2 MHz an 800-pixel line with 576 lines
  is silent on one TV while 816/832/848 play; 632/633 lines (48.8 Hz) drop on another
  (pico-speccy `video_mode_table.h`). The table keeps the proven numbers and records why.
- HDMI at 378 MHz on the Waveshare RP2350B-Plus-W: sync loss and streaks; 252 is clean
  (pico-speccy, boards.md, 2026-09-06). A board can mark clocks as unusable for video.
- A new mode is kept only once confirmed (pico-speccy / pico-amiga: revert after 15 s).
  That stays the firmware's menu; the SDK just answers `frank_video_timing()`.

## Backends

| Backend | Boards | The work | RGB444 / RGB555 | PAL8 / PAL4 | Where it runs |
|---|---|---|---|---|---|
| **HSTX** (`hstx/psx_video.c`: frank-react's pico_hdmi, DMA 0 / 1 and `DMA_IRQ_0`, clk_sys a multiple of 126 today) | M2, PC, NA, NB, FZ, FN, OL, AF, TW | the mode table instead of its two modes; the expander set for RGB444 (pico-amiga: NBITS = 3, the 0x0RGB nibbles straight into the lanes, at 240/255 peak), BGR555 (as now) or XRGB8888 (NBITS 7, pico-speccy's expander build, quakegeneric's layout); borders as RAW runs; clk_hstx at 378, 540 and 630 | sent as they are: the DMA reads the firmware's line, 16-bit transfers doubling it (`PSXV_LINE_DOUBLE`); XRGB8888 by 32-bit transfers, twice the DMA (100 -> 200 MB/s at 720 px) | through the line's palette into a 16-bit (or 32-bit) line buffer, about 720 lookups | the line IRQ, as now |
| **PIO LUT** (new: `pio/hdmi_lut.c`, from pico-amiga `video_pio.c` + `tmds_lut.h`, `tmds_pio.h`, `tmds_pair.h`) | DV, M1, Z0 (any PIO HDMI board) | `FRANK_HDMI_BACKEND=lut` | each **different** colour of the line encoded once into the line's page, numbers written for the pixels | the same through the palette | `frank_video_pump()` on core 1, LEAD = 3 lines (2 with 3 pages) |
| **PIO** (`pio/hdmi_pio.c`, frank-quake2's) | M1, Z0, DV: the boards whose yaml says `backend: pio` | none: 256 colours a frame (16 in 640x480), `set_line_callback` returns false for anything but PAL8 on the frame palette; kept for firmwares that want their binary as it is, and it is the only PIO HDMI known to lock on Z0 (`docs/gotchas/z0-hdmi-pio.md`) | ✗ | frame PAL8 | as now |
| **VGA PIO** (`vga_pio/vga_pio.c`) | M1, M2, PC, DV (the yamls with `video.vga`; FZ and Z0 are HDMI only) | the mode table, the window, every line format, the colour modes (below, PWM included) | through the pair table, dithered | the line's palette through the pair table once a line, then a byte a pixel | the line IRQ, as now |
| **VGA HSTX PWM** (new: `hstx/vga_hstx.c`, from pico-speccy `vga_hstx.c`, `vga_pwm.h`; `FRANK_VGA_BACKEND=hstx_pwm`) | M2, PC (VGA on GPIO 12-19) | the same templates and IRQ as VGA PIO, a 32-bit word a pixel: four PWM sub-samples | 13 or 29 levels a channel in each pixel, no pattern | the same | the line IRQ |
| **VGA HSTX** (DispHSTX, `FRANK_VGA_BACKEND=hstx`, the default on M2 / PC: Nemecek's library, its own free-for-any-purpose licence, a unity build on `DMA_IRQ_2`) | M2, PC | none: `set_line_callback` returns false; CMake's refusal names `hstx_pwm` | | | |
| **SOFTTV** (frank-sdk's `composite/tv-software.c` grown, `FRANK_VIDEO_OUT=composite` as today) | M2 (the one yaml with `video.composite`; M1 / PC / DV have the ladder and would add the key) | composite PAL / NTSC on the VGA pins (the 6-bit DAC, `CONV_DAC`, sync on base + 6), 624 / 625 / 524 / 525 lines, 4.43 / 3.58 MHz carrier; whole lines with the syncs in them as VGA PIO, 4 line buffers up to 1152 bytes; **clk_sys 504 only**, as `frank_video.c` enforces today (`docs/gotchas/composite-504-only.md`: the encoder takes most of core 1 at 378 and rows copied from PSRAM come late) | through a colour -> carrier table (two phases), its size measured in phase 5; if too big for SRAM, RGB444 lines are refused and the firmware sends the line's palette | the line's palette through the carrier table once a line, then a byte a pixel | the line IRQ |
| **TV** (new: `pio/tv.c`, from pico-speccy `tv.c`; `FRANK_VIDEO_OUT=tv`) | the TV boards (`TV_BASE_PIN` 6) | composite PAL / NTSC by PIO and a palette-conversion DMA (`conv_color`, 128 words in scratch_x, 4 channels), 320 x 240 | ✗: the DMA converts 256 colours a frame | frame PAL8, as `hdmi_pio`; `set_line_callback` returns false | DMA, as now |
| **TFT** (new: `tft/st7789.c`, from pico-speccy `st7789.c`; `FRANK_VIDEO_OUT=tft`) | ST7789 / ILI9341 over PIO SPI + DMA | a frame push, not a scan: `frank_video_pump()` on the video core calls the line callback a row at a time, converts to RGB565 / BGR565 and DMAs the row into the panel (pico-speccy's `refresh_lcd()` from the main loop today); `frank_video_lines()` counts pushed rows; backlight PWM, MADCTL flags, inversion | shifted to 565 (XRGB8888 too: the panel is 565) | through the line's palette to 565 | the pump |
| **murm** (`murm/hdmi_murm.c`, murm386's plain DVI, `FRANK_HDMI_BACKEND=murm`) | AF, OL, TW keep a PIO for it beside HSTX | as `hdmi_pio`: fed by the built-in PAL8 callback, 320x240 only, no islands and no `frank_hdmi_audio_*`; `set_line_callback` returns false | ✗ | frame PAL8 | as now |

**The two composite drivers are not rivals.** frank-sdk's existing composite is the
Murmulator software encoder: `composite/tv-software.c` is frank-test's `drivers/tv`
(murmnes / frank-msx lineage, `docs/provenance.md`), built through `composite_tv.c` with
its symbols renamed `tv_*`, a clkdiv fix (the original wrote SM0's register whatever the
state machine) and a vsync per field. pico-speccy's `tv-software/` is the same file with
a few hundred diff lines: rows pulled through `getLineBuffer(y)` instead of one buffer
pointer, `ESPectrum_vsync()` after row 240, the palette in scratch_x, the 4-bpp mode cut.
It encodes on the CPU in a timer callback: each palette colour becomes Y plus chroma samples for the two line
phases (`conv_colorNORM / INV[2][256]`, PAL's alternation by line), four DAC samples per
colour-carrier cycle (the state machine at `color_freq x 4`), lines of up to 1152 bytes
on the VGA ladder as a 6-bit DAC with the sync on pin 6, 262 / 312 progressive or
525 / 625 interlaced. That is the **SOFTTV** backend above, and the merge is the
pico-speccy delta, which v2's line callback and `frank_video_lines()` already provide.
pico-speccy's `tv.c` is a different driver for a different board (`TV_BASE_PIN` 6, the
"TV" variant): no encoder on the CPU, a PIO + palette-conversion DMA like `hdmi_pio`'s,
`conv_color[128]` of 16-bit entries (512 B in scratch_x), each palette index two 6-bit
pin bytes of 2 bits a gun with the syncs in bits 6 / 7, 240 colours (the top 16 indices
are the sync templates), the CPU only copies indices. That is the **TV** backend, and
it stays beside SOFTTV because the pins and the hardware differ; it is not a choice.

**12 and 24 bits are line formats, not two SDKs.** Every backend takes the 12-bit
formats. The 24-bit ones (`FRANK_PX_XRGB8888`, `FRANK_PX_PAL8_XRGB`) are taken by HSTX,
whose expander is XRGB8888 natively, and by the TFT, which reduces to 565; PIO LUT and
VGA refuse them, because their whole scheme keys on the colour (the LUT's `map[4096]`,
VGA's pair table `[2][4096]`: a 16-bit key would need 128 KB, a 24-bit one is not a
table). A firmware asks `frank_video_formats()` and picks per board: 24 bits on PC / M2,
12 on DV / M1 / Z0, or 12 everywhere if it does not care. There is no build-wide depth
and no backend that silently reduces a 24-bit line: a refused format is a refused
call, so the cost of the choice is in the firmware, not in the line IRQ. **pico-amiga
uses 12** (owner's decision: its registers, rows, LUT and menu are 0x0RGB, and AGA's
low nibbles are dropped before the queue; docs/PLAN.md, Lisa step 4). The 24-bit
formats exist for another firmware that wants them on an HSTX board.

**HSTX RAW** (pico-speccy `HDMI_HSTX=1`: the serializer fed PIO-style symbol words) is
not carried over. The expander path is what PCp2 and m2p2 run; the one thing RAW had
that the expander has not, the capture-card colour snap, lives on in the PIO LUT
backend (`frank_video_set_colour_snap()`).

The three single-output displays (SOFTTV, TV, TFT) take pio0 at base 0 in pico-speccy
and are never paired with the CYW43's PIO: the SDK's generated `FRANK_PIO_*` claims
must leave room for that (the `#ifndef` item under "Before the branch").

### PIO LUT, in short

A PIO HDMI line is 416 16-bit entry numbers, one per slot of two output pixels. An entry
is that slot's four TMDS pin words. A DMA chain and a converter state machine turn the
numbers into entries, so the CPU encodes only the colours (or hires pairs) that differ in
a line, once, and writes numbers. pico-speccy's PIO HDMI works this way with one fixed
palette; pico-amiga extends it to one palette per line.

- **The entry window:** 34 KB at the start of SRAM, 64 KB-aligned (the converter adds
  `number << 4` to a base). The SDK's linker script places it, but only when this backend
  is linked: a `.frank_video_lut` section ahead of `.data`.
- **The window's layout:**
  - fixed entries, encoded once: control periods, the island frame, the video lead, the
    packets that never change, a black pair;
  - 5 pages of 384 entries: a line's colours and its audio packet. Page = line % 5,
    because the second line of a row reuses the first's numbers.
- **Tables:** `tab_r`, `tab_gb` 4 KB, `tab_mix` 12 KB (hires pairs of different colours:
  per-lane [16][16], the second character within 4 levels so each pair stays DC-balanced),
  the map `tl` 8.6 KB (colour or pair -> entry, generation-tagged). About 60 KB of SRAM in
  all, against ~16 KB (SCRATCH_X/Y) for `hdmi_pio`.
- **The line layout** (`tl_layout_t`) comes from the mode at run time: porches, the island
  inside hsync, black slots either side of a narrower picture. pico-amiga's `tmds_test`
  lays out every mode at every clock from the table, decodes all 4096 colours as a
  receiver does, and checks the lookup lines word for word against the CPU encoder. It
  moves to frank-sdk's host tests with the backend.
- **The VGA scanout borrows the window when HDMI is not running** (`hdmi_spare()`): the
  probe picks one scanout per boot, and VGA's 22 KB of pair LUT and templates fit in the
  idle window.
- **Measured (pico-amiga, PICO_DV, 504 MHz):**
  - before LUT, CPU TMDS encoding cost 6.5 ms a frame on core 1;
  - with LUT, in Roots' 8-plane hires parts, `tl_active` takes 21% of core 1.

  The backend has to keep that.
- **Rule, already in frank-sdk's video.h for PIO:** no DMA reads from PSRAM while it runs
  (the video channel starves and HDMI drops: pico-amiga tried a per-line bitplane
  prefetch, and hires screens lost the picture). Rows are in SRAM.

### The HDMI backend on PIO boards: which one is the default

Three generations of the same converter design exist, and the question is which one a
PIO board (DV, M1, Z0) gets when a firmware does not say.

| | frank-sdk `hdmi_pio` (murmsnes lineage, as frank-nes `drivers/hdmi_pio`) | pico-speccy `hdmi.c` | pico-amiga `video_pio.c` + `tmds_lut.h` (the LUT backend) |
|---|---|---|---|
| Colours | 256 a frame: `palette[256]` -> `conv_color[1224]` words (4.9 KB, 4 KB-aligned), one 64-bit TMDS pair per index | a **pool of 184 slots** (240 on the expander build) shared by the 16 ZX colours, ULA+, TS-Conf 256c banks (`ts256`), Gigascreen blends, the UI block; a row may add `LPAL_K` = 4 entries (`hdmi_lpal_enable`, DS80 port #7E mid-frame) | **4096 direct**, or a palette of up to 64 a line (`pal`), any number of lines: 5 pages x 384 entries + 193 fixed, `map[4096]` colour -> entry |
| Pairs (two different colours in one slot) | none: a slot is one colour doubled | DS80 / GMX / Timex pairs from a 250-pair table (`init_profi_pair_lookup`), balanced for capture cards (`hdmi_snap`) | `tab_mix` [3][16][16]: any pair of two RGB444 colours, DC-balanced within 4 levels |
| Who encodes | the CPU copies indices into a line of entry numbers (`hdmi_copy_scanline_asm`), the converter SM makes words | the ISR writes indices, the converter makes words; new colours encoded into the pool on the fly | core 1 (`pump`, LEAD 2) encodes each new colour / pair of a line once into the line's page, then writes numbers |
| SRAM | about 5 KB + two index lines (~16 KB with SCRATCH) | `.hdmi_lut` at ORIGIN(RAM) ~12 KB + `conv_color_b` 4 KB in scratch_y | window 34 KB (64 KB-aligned) + `map` 8.6 KB + `tab_r` / `tab_gb` 4 KB + `tab_mix` 12 KB = **~60 KB** |
| Scales | x2 | x2, x3 layouts, x4 | x2 (x3 / x4 / x1.5 come with the big modes) |
| Audio | an 11025 Hz source in the blanking (`frank_video.c` averages the 44.1 kHz ring 4:1 into it) | islands in the ISR, the ACR / packets as pool entries | the line's packet in the line's page (16 slots) |

What each project needs from the default:

- **pico-amiga** needs the LUT whole on every PIO board: DIRECT rows (4096 colours), a
  palette per line, hires pairs, the audio packet per page. There is no smaller setting
  that shows an Amiga screen. Its SRAM is planned around the 60 KB (`docs/notes/board.md`,
  the SRAM map); the heap floor on DV is 14.7 KB.
- **pico-speccy** fits inside the LUT (a TS-Conf 256-colour line is 256 entries of a
  384-entry page; a DS80 line is at most 250 pairs of its 16 colours; the row palette
  changes are just that line's `pal`), but it does not have 44 KB of SRAM to spare: its
  images sit 4–28 KB from the flash floor and its SRAM is as full (`memory-sram-flash.md`).
  It needs the LUT **without** `map[4096]` (8.6 KB: its rows are PAL8, the lookup is by
  index) and it needs `tab_mix` (12 KB) only on the machines with pairs.
- **A small firmware** (frank-apple, a 256-colour console) needs 256 colours a frame
  and as little SRAM as `hdmi_pio` takes today.

So the decision is not "pio or lut" but what the LUT costs at its smallest. The LUT
backend gets three size knobs, board- or firmware-set in CMake:

| Knob | Off means | Saves |
|---|---|---|
| `FRANK_HDMI_LUT_PAGES` (1..5) | 1 page: one palette a frame (256 entries + the audio packet), re-encoded only on a palette change | 6 KB a page: 5 pages 33 KB, 1 page 9 KB |
| `FRANK_HDMI_LUT_DIRECT` | no RGB444 / RGB555 lines; PAL8 / PAL4 looked up by index (a 512 B map) | `map[4096]`, 8.6 KB |
| `FRANK_HDMI_LUT_PAIRS` | no two-colour slots: `xscale 1` lines and the x3 / x1.5 scales refused | `tab_mix`, 12 KB |

At 1 page, no direct, no pairs the LUT is about 13 KB: `hdmi_pio`'s size, 4096 colours
instead of 256, and the audio islands PIO HDMI never had. pico-speccy takes 5 pages, no
direct, pairs: ~45 KB. pico-amiga takes everything.

**The default:** the board's `video.hdmi.backend` (`pio` on M1, Z0 and DV) stays the
default through phase 7, so no firmware's SRAM moves without its author asking; `lut` is
opt-in (`-DFRANK_HDMI_BACKEND=lut`, refused on an HSTX board as `pio` is) and the two
projects opt in. The default flips to `lut` at its 1-page setting in phase 8, when `hdmi_pio`
retires, and only once the 1-page LUT has been measured at `hdmi_pio`'s size on a board
and every example on DV / M1 / Z0 shows the same frame on it. A firmware that wants
more sets the knobs; a board that cannot afford more keeps them off in its yaml.

### VGA, in short

All three VGA scanouts are one design, Murmulator's vga-nextgen: frank-sdk's
`vga_pio/vga_pio.c` (rewritten from it), pico-amiga's `src/pico/video_vga.c` (after
pico-speccy's) and pico-speccy's `drivers/vga-nextgen/vga.c`.

- **One way of driving the pins in all three.** A pin byte is R, G and B at 2 bits each (a
  64-colour ladder), with HSYNC on bit 6 and VSYNC on bit 7. One state machine runs
  `out pins, 8`.
- **Every line is a whole template with its syncs in it.** There are four: blank,
  vsync, and two picture lines used in turn.
- **Two DMA channels.** The data channel streams a template and chains to a control
  channel, which loads the next template's address. The control channel raises one
  interrupt a line, and that interrupt renders the line after next into the template
  that is not on the wire, so the interrupt has a whole line to do it. frank-sdk chose
  this design over its HSTX VGA, where the interrupt had about 280 ns and monitors did
  not lock (FRANK PGA).

So the VGA here is frank-sdk's `vga_pio.c` grown, not a new driver. What it has today:
640x480@60 at 25.2 MHz with 800-byte lines, a 320-pixel row doubled through a frame
palette of two neighbouring ladder levels, or a 640 hires row at the nearest of the 64
colours, plus stall and IRQ-time counters. It gains what the two projects have.

- **Timing from the mode table.** The template length and the sync lines come from
  `frank_timing_t`. The longest standard line is 1108 bytes (800x600@60 at 42 MHz); the
  big modes go to 1304 (1024x768 VESA at 63 MHz; pico-speccy's `VGA_MAX_LINE_SIZE_BIG`
  is 1344) and run narrow (below). The templates are sized to the boot mode's line, as
  pico-speccy does, so only a board that boots into a big mode pays for it. Sync
  polarity is a field of the mode:
  VESA 800x600@60 has positive H and V syncs, and pico-speccy's big modes need them to
  be matched.
- **The divider.**
  - The table prefers pixel clocks that divide clk_sys exactly: 21 MHz and 25.2 MHz
    are whole dividers at 252, 378 and 504, so the refresh no longer depends on the
    overclock (pico-speccy).
  - Where the divide is fractional, it is rounded to a step that makes a line a whole
    number of clk_sys cycles. Otherwise the stretched pixels start at a different
    place on each line and wander down the screen in waves (pico-amiga: 27 MHz at
    252 MHz, 9.33 becomes 9.3125).
  - VGA HSTX can only make clk_hstx / k with k whole (126, 135 or 157.5 MHz over k).
    That is why the VGA timings above use 21 and 25.2 MHz at the 126 MHz clocks, 27 at
    540 and 26.25 at 630, and why the 75 and 90 Hz set is not offered on it.
- **Line formats.**
  - **RGB444:** a table of pairs [line parity][4096] gives two pin bytes for each
    colour, 16 KB.
  - **PAL8 / PAL4 with the line's own palette:** the palette goes through the pair
    table once a line, into a byte for each index and column parity. A pixel is then a
    one-byte lookup, written 4 pixels at a time. pico-amiga found this step necessary:
    at 252 MHz a line is about 8200 cycles. Expanding each pixel through the full
    tables took longer than that, the interrupts that piled up were lost, and the
    sync count slipped with them.
  - **`pal_odd`** (the CRT grille) is a second pass of the same step for the odd
    columns: pico-speccy's phase B table.
  - **RGB555** is reduced to 444 first.
  - The border is written into the templates once, and the black either side of the
    window is never touched.
- **Colour modes** (new: `frank_video_set_vga_colour()`, live but for PWM):

  | Mode | Levels per channel | From |
  |---|---|---|
  | Solid | 4 (64 colours), no pattern | all three |
  | Checker | 7 | pico-amiga |
  | Dither 2x2 (default) | 13: Bayer 2x2 over each lores pixel | vga-nextgen, pico-amiga |
  | Dither 4x4 | 49: Bayer 4x4 over 2x2 lores pixels | pico-amiga |
  | PWM | 13 at k = 6 (21 MHz), 29 at k = 5 (25.2 MHz), in each pixel, no pattern | pico-speccy, VGA HSTX and VGA PIO |

  - The dithers mix in linear light (gamma 2.2). Mixed by the signal, the dark shades
    came out too light (pico-amiga).
  - The PWM phase can be set (`frank_video_set_vga_pwm_phase(0..3)`). On some monitors
    at 576p the sample point lands on the bright phase and the picture shows vertical
    stripes.
  - **PWM on PIO is in,** as pico-speccy ships it: the state machine at four times
    the pixel clock, four bytes a pixel in the templates (the line DMA 21 -> 84 MB/s,
    about 21 KB of heap), ON by default on every backend (owner, 2026-09-23). What is
    not settled is the monitor side: m1p2 takes one sample a pixel rather than the mean
    of four, which is what the phase knob is for, and the PIO half has not yet been seen
    on a monitor that integrates. Phase 5 puts it on m1p2 and DV with the phase knob
    and Dither as the bisect. `frank_video_set_vga_colour(FRANK_VGA_PWM)` is
    reboot-class (it sets the pair width) and returns false only where the templates
    did not fit the heap, where pico-speccy's `graphics_set_mode()` drops the width
    rather than the picture.
- **Scale and window.** Lores pixels are shown as pairs (x2). The big modes on VGA are
  narrow-only and scaled x4 / x3 / x2 in the interrupt (pico-speccy's `vga_big_layout`).
  Here that is `window.xscale2` and `yscale`, the same as HDMI.
- **Scanlines** (`FRANK_LINE_DIM`) dim the colour before it is dithered.
- **Pacing.** The VGA scanouts send the active lines first in a frame, where the HDMI
  ones put them last. `frank_video_lines()` hides that by counting from the picture's
  first line (pico-amiga's `vga_lines()` subtracts the window's `y`). A 50 Hz mode
  paces the emulation by frames; any other mode paces it by the 20 ms of a PAL frame
  counted in lines.
- **Late lines.** After it queues the next template, the interrupt checks whether the
  control channel has already fired again. If so, the line was late and it counts in
  `frank_video_late_lines()`.
- **Memory:**
  - VGA PIO: 22 KB (pair table 16 KB, four templates of up to 1108 bytes, the line
    LUT); under PWM the templates are four bytes a pixel, about 21 KB more from the
    heap, allocated separately so a thin heap drops the width and keeps the picture.
    On PIO HDMI boards this is the LUT backend's entry window, borrowed while HDMI is
    not running (`hdmi_spare()`): the probe picks one scanout per boot.
  - VGA HSTX PWM: about 24.6 KB of heap (templates 4 x 3.5 KB, palettes about 10 KB),
    plus 1 KB for the PWM table. Video DMA rises from 20 to about 100 MB/s, the same
    as HDMI over HSTX.
- **No audio over VGA.** The firmware sends sound through `frank_audio` (I2S, PWM);
  `frank_hdmi_audio_rate()` does nothing on a VGA scanout.
- **Host tests that come with it:** pico-speccy's `tools/vga_timing_test.c` checks
  every VGA mode's clock (126/k), its exact PIO divider at 252/378/504, the line
  length % 4, the refresh and the syncs; `tools/vga_pwm_test.c` checks the PWM levels.
  Both read the SDK's mode table instead of pico-speccy's.
- **Monitors.** After PWM is turned on, the monitor's Auto Adjust has to be pressed
  (pico-speccy, 2026-09-23). Some monitors report PAL 720x576@50 as 640x480@50.
- **Licence.** frank-sdk's `vga_pio.c` carries `GPL-2.0-or-later (after vga-nextgen,
  GPL-2.0)` in its header, while `docs/licence-audit.md` lists VGA as "pico-286
  vga-nextgen (xrip), MIT, MIT OK". The two disagree inside the SDK; phase 0 settles
  which is right before the VGA backend grows, because pico-speccy's and pico-amiga's
  VGA code (the pair tables, PWM, the colour modes) joins that file.

## HDMI audio

- **One ring, as now:** `frank_hdmi_audio_write()` / `_free()` / `_consumed()` and
  `frank_audio` with `FRANK_AUDIO_HDMI` (`frank_audio_ring_mem`, 1024 frames, shared
  with the I2S / PWM output: one plays at a time). Sound only with the HDMI picture
  (934e6f8); none on murm.
- **The rate:** `frank_hdmi_audio_rate(32000 | 44100 | 48000)` on every HDMI backend,
  44.1 when not called, `frank_audio_init(FRANK_AUDIO_HDMI, rate)` calls it:
  - the ACR N/CTS from the mode's pixel clock by `frank_hdmi_acr()` (pure C, host-tested):
    a fixed CTS must be whole or the sink plays the ring fast or slow, so N moves off the
    recommended value where CTS would not be; `hdmi_pio` keeps its one-frame source,
    the mean of four of the ring's at every rate (a packet is four frames);
  - the audio InfoFrame and the IEC 60958 channel status carry the rate (bits 24-27:
    0 for 44.1, 2 for 48, 3 for 32; pico-amiga sends 48 kHz).
- **The islands** are built by the backend in every line's hsync:
  - 44 characters: preamble, guard band, a 32-character packet, guard band;
  - every active line also gets a 10-character video preamble and guard band;
  - ACR and InfoFrames go on fixed blanking lines, sample packets wherever the credit
    allows.
- **Sample credit per line** (pico-amiga), for producer and consumer clocks that do not
  agree (a timer tick against the pixel clock):
  - two rates 1% either side of the nominal;
  - a cap that outlasts the longest run of lines with no sample packet, or the
    consumer under-delivers for good.
- The PIO LUT backend puts the line's audio packet into the line's page (16 slots of
  entries).
- **DVI** (`frank_video_set_dvi(true)`) leaves all of this out, as now.

## The output probe and memory

- `FRANK_VIDEO_OUT=auto` links the HDMI backend and VGA PIO for boards whose VGA ladder
  and HDMI share pins (M1, M2, PC, DV).
- `frank_video_probe()` runs once at boot, before the start: the passive levels of two
  display pins with pull-ups and pull-downs, about 130 ms, pico-speccy's `testPins()`
  (pico-amiga `board_test_pins()`).
- The two backends share memory (the LUT window, above): the image grows in flash, not
  in SRAM.

## How the two projects map onto it

**pico-amiga:** the coupling to `amiga_row_t` (25 places in three scanouts today)
becomes one function.

```c
static void amiga_lines(uint32_t row, uint32_t sub, frank_line_t *o) {
    const amiga_row_t *r = &fb[row];
    switch (r->mode) {
    case AMIGA_ROW_DIRECT: *o = (frank_line_t){ r->rgb, NULL, NULL, 360, FRANK_PX_RGB444, 2, 0 }; break;
    case AMIGA_ROW_IDX8:   *o = (frank_line_t){ r->idx, r->pal, NULL, 720, FRANK_PX_PAL8, 1, 0 }; break;
    case AMIGA_ROW_LACE4:  *o = (frank_line_t){ r->nib[sub], r->pal, NULL, 720, FRANK_PX_PAL4, 1, 0 }; return;
    }
    if (sub && !prev_lace) o->flags = video_scanlines;   /* the second line darker */
}
```

The window is 360 x 288 at `yscale` 2 in 720x576. In 640x480 it is a cut of 320 x 240,
and Picture position moves `src_x` by 12 columns. Pacing is `frank_video_lines()` at 70%.
Leaving the project: `video_hstx.c`, `video_pio.c`, `video_vga.c`, `tmds_lut.h`,
`tmds_pio.h`, `tmds_pair.h`, `hdmi_audio.c`. `video_modes.c` keeps the VM ->
`FRANK_MODE_*` map and the window rule, and loses its timing rows to the SDK's table.

**pico-speccy:**

| Today | On frank-sdk |
|---|---|
| `graphics_set_buffer` / `graphics_set_offset` | its line callback over the buffer, and the window |
| `graphics_set_bgcolor` | `window.border` |
| `hdmi_lpal_enable` / `vga_lpal_enable` | `line.pal` |
| `graphics_set_vmap` | decided in the line callback |
| DS80 / GMX 640 | `w = 640, xscale = 1` |
| scanlines | `flags` (DIM / DIM2) |
| CRT filter (`crt_filter` 1..6: palette-level colour, plus a grille where the two output pixels of a source pixel differ, VGA's phase A / B tables) | the colour half stays upstream in the palette; the grille is `pal` + `pal_odd`, which the LUT backend does with its pair entries and VGA with a second pair table |
| flash mode, text buffer, OSD, Hide border (the paper scaled by `blPutRow`), Gigascreen | stay in the project: drawn into its own buffer |
| 75 / 90 Hz, 540 / 630 MHz | variants in the mode table |
| x4 / x3 / x1.5 scalers, `x2_pad` framing | `window.xscale2`, `yscale`, `x`/`y` |
| `graphics_big_mode_fit()` (per machine) | `frank_video_fit_frame()` |
| 16:9 AVI InfoFrame (VM 12–16) | `frank_video_set_aspect_16_9()` |
| Capture-safe colours (`hdmi_snap`), clock drive | `frank_video_set_colour_snap()` on PIO LUT (refused on HSTX, as on the expander build today), `set_clock_drive()` |
| Video > VGA > Colour (Dither / PWM) on PIO and HSTX, PWM phase, `VGA_HSTX` | `frank_video_set_vga_colour()`, `set_vga_pwm_phase()`, the VGA HSTX PWM backend |
| Video > VGA > Guest palette (`vga_dither`: snap a guest palette to the 2:2:2 grid) | Solid against Dither per call; the 16 flat ZX colours never dither because an on-grid colour has a flat Bayer block |
| VGA menu colours (`kUiPaletteVga`, `vgaGridSnap`) | stay in the project |
| TV / SOFTTV / TFT builds (`graphics_set_buffer`, `refresh_lcd()`, `tv_out_mode_t`, `TFT_FLAGS`, `TFT_INVERSION`, `TFT_BRIGHTNESS`) | the SOFTTV, TV and TFT backends: `FRANK_MODE_TV_PAL` / `_NTSC`, `FRANK_MODE_TFT_320x240`, `frank_video_tft_*` |

Every display pico-speccy builds for is a backend here; none stays on a driver of its own.

## Before the branch: the SDK changes it needs

From the pico-amiga / pico-speccy analysis; each is its own PR and changes nothing for
existing firmwares.

1. `#ifndef` around the generated `FRANK_PIO_*` (`boards/gen/frank_*.h` has a bare
   `#define FRANK_PIO_VIDEO 1` where its `PICO_*` and `FRANK_CPU_MHZ` lines are guarded):
   pico-speccy moves HDMI to pio2 on M1 (its PIO SPI PSRAM fills pio0), PIO-USB on Z0
   takes a whole PIO, and the single-output displays take pio0 at base 0.
2. `boards/unverified/dv.yaml` (there: Pico 2 on the Pimoroni DV base, 504 MHz, HDMI PIO
   base 6, VGA base 6, PIO SPI SD, `no PSRAM`) verified as a target: it is pico-amiga's
   main bench board, which runs it **with** PSRAM on the CS1 pin (`BUTTER_PSRAM_GPIO`
   47 in `cmake/boards.cmake`) and with the NES pad on GPIO 8 / 9 that the yaml's note
   flags; and the W / WS modules as a modifier of a board.
3. I2S on `dma_claim_unused_channel` instead of the fixed 10 / 11 (`drivers/audio/i2s.c`;
   `psx_video` takes 0 / 1 by number too, `vga_pio` claims).
4. Linker hooks for a firmware's own sections: `ld/memmap_frank.ld` includes only
   `pico_flash_region.ld` and starts RAM with `.ram_vector_table`; the LUT backend's
   64 KB-aligned window goes first (`ORIGIN(RAM)` is aligned) when it is linked, and
   pico-amiga's Musashi overlays and pico-speccy's overlay windows need an `INCLUDE`
   of the firmware's own fragment.

## Phases

One branch of frank-sdk; pico-amiga's submodule points at it from phase 1 and is the
first consumer. Each phase is a commit series with the acceptance below; the branch
merges after phase 6 and gets its tag.

| # | What | Acceptance |
|---|---|---|
| 0 | Licence and provenance, on top of `docs/licence-audit.md` (2026-11-26: the author owns the pico-nes / pico-speccy / frank-msx lineage, all of it MIT in frank-sdk): what is new here is `tmds_pair.h`, `hdmi_audio.c` and the mode tables (pico-amiga's own, GPL-3 there), `tv.c` / `st7789.c` (pico-speccy's, so covered if they are his), and the `vga_pio.c` header against the audit's row; the headers that still say GPL (`hdmi_pio.c` GPL-3, `vga_pio.c` GPL-2+) brought in line with the audit | a row per file in the audit; nothing copied without one |
| 1 | **The vertical slice:** the line builder under the existing calls, `frank_timing_t`, the catalogue with its first three modes (640x480@60, 800x600@72, 720x576@50) on HSTX, RGB444 + PAL8 lines, the window, borders, audio islands at 48 kHz, `frank_video_lines()`; `set_mode(w, h)` and `set_row_callback` reimplemented on it; pico-amiga's `video_hstx.c` replaced by it | **every existing example gives the same captured frame on every HSTX board it builds for** (the bench's capture card through frank-dev); pico-amiga's `--shot` frames as 16629c5 from the host build; lines/s per mode; PERF no worse |
| 2 | The whole catalogue (standard set with the 540 / 630 twins, big modes, `fit_frame`, VIC / aspect, the / 3 rows marked) + the host test; HSTX PAL4 / RGB555, 378 and 540 MHz | a test card in every mode and format on M2, PC, NA; the sink's mode report (capture card's info) shows the VIC and aspect; a Pentagon fit runs 48.83 Hz measured from `frank_video_lines()`; the bench's verdict on clk_hstx / 3 written into the table |
| 3 | PIO LUT backend + linker window + `frank_video_pump()` + colour snap + the size knobs (pages, direct, pairs) + `tmds_test` in the host tests; pico-amiga's `video_pio.c` replaced; `hdmi_pio` untouched beside it and still the default | DV, M1, Z0: every mode at every clock; **Z0 first**, as a go / no-go: frank-sdk records that pico-speccy's PIO HDMI never locked a sink on its GPIO 32-39 (`z0-hdmi-pio.md`), the LUT is of that lineage, and pico-amiga's ZERO2 build has not been reported on the board; `late` = 0 and stalls = 0 at 504 MHz in the test card; SRAM per `nm -S` documented at the full, the pico-speccy (5 pages, no direct, pairs) and the 1-page setting; Roots' core 1 time no worse; the existing examples' frames on `FRANK_HDMI_BACKEND=pio` unchanged |
| 4 | HDMI audio rate, ACR / InfoFrame per rate on both HDMI backends | a 1 kHz tone captured at 32 / 44.1 / 48 kHz on HSTX and LUT, no drop over 10 minutes (the capture card through frank-dev) |
| 5 | VGA PIO grown (mode table, window, line formats, colour modes with PWM, big modes narrow, the legacy rows if kept), VGA HSTX PWM from pico-speccy, `FRANK_VIDEO_OUT=auto` + `frank_video_probe()`, `vga_timing_test` / `vga_pwm_test` in the host tests; the SDK's composite grown into SOFTTV with pico-speccy's deltas, the TV and TFT backends from pico-speccy's drivers; pico-amiga's `video_vga.c` replaced | M1, M2, PC, DV: the same image boots on a VGA monitor and on HDMI; every VGA mode locks at every clock; `late` = 0 with 720-wide PAL4 lines at 252 MHz; on M2 PWM shows no pattern and Dither (the bisect) matches VGA PIO; on m1p2 and DV PWM with the phase knob; a test card on a PAL TV over SOFTTV and TV, and on an ST7789 and an ILI9341 panel; the carrier table's size written down; the existing VGA example's frame unchanged |
| 5 status | **Code, 2026-12-13; the bench is the owner's.** `drivers/video/vga/vga_scan.c` (one scanout, two transports: PIO at any pin base, HSTX's serializer on GPIO 12-19 with PWM; MURR's `vga_pio.c`, pico-amiga's `video_vga.c` and pico-speccy's `vga_pwm.h` / `vga_hstx.c` in one, `vga_pio/` gone) takes the catalogue's VGA rows, the window, PAL8 / PAL4 / RGB444 / RGB555 lines at x1 / x1.5 / x2 / x3 / x4 and the colour modes (`frank_video_set_vga_colour`: Solid, Checker, Dither, Dither4 in linear light, PWM; `frank_video_set_vga_pwm_phase`); `FRANK_VGA_BACKEND` = `pio` / `hstx_pwm` / `hstx` (DispHSTX, still M2 / PC's default). `FRANK_VIDEO_OUT=auto`: frank_video.c built twice (`frank_video_vga.c`, the names prefixed by `frank_video_rename.h`), `frank_video_auto.c` the API, `frank_video_probe()` (`video.vga.probe: strict` on DV and Z0: VGA on 0x1F only), the VGA scanout's memory from the LUT's window or the heap's SRAM, no HDMI sound while VGA has the pins (frank_audio). Host: `vga_pwm_test` (pico-speccy's, sections 1-4), the VGA rows and `frank_vga_hstx_div` in `video_modes_test`. SOFTTV, TV, TFT (2026-12-13): the catalogue's `FRANK_MODE_TV_PAL` / `_NTSC` (320x240 in a 312 / 262-line field, `frank_video_select_mode` picks the standard before start) and `FRANK_MODE_TFT_320x240`; **SOFTTV** (`composite`) takes the TV rows and a line callback of PAL8 lines on the frame palette, 320 wide (`frank_video_formats()` = PAL8 only: a line palette or RGB444 is refused, the encoder converts each colour with float arithmetic and would not keep a line's time); **TV** (`FRANK_VIDEO_OUT=tv`, `drivers/video/tv/tv_rgb.c`, pico-speccy's `tv.c`) on the VGA ladder (`video.vga.base`), 15 kHz RGB with composite sync, the frame palette's 240 colours, rows or PAL8 lines as SOFTTV, the line timer on hardware alarm 2's IRQ in SRAM; **TFT** (`FRANK_VIDEO_OUT=tft`, `drivers/video/tft/tft_spi.c`, pico-speccy's `st7789.c`, `FRANK_TFT_PANEL`, `FRANK_TFT_INVERT`, `frank_video_tft_panel`, `frank_video_tft_brightness`) on `video.tft` (M1, M2, M1P1, M2P1: pico-speccy's pins), a line backend: `frank_video_pump()` builds a row (the window, PAL8 / PAL4 / RGB444 / RGB555 / XRGB8888 at any scale, 565) while the DMA sends the last, ~25 frames a second at 31 Mbit/s. The plan's TV PAL at 360x288 is 320x240 here (pico-speccy's TV picture). Bench (the owner's): a PAL TV over SOFTTV and TV, an ST7789 and an ILI9341 panel (`examples/video -DFRANK_VIDEO_OUT=tv|tft|composite`, `~C bl N~`, `~C video~`). VGA bench: `examples/video` built `-DFRANK_VIDEO_OUT=auto` on M1 / M2 / PC / DV, a VGA monitor and an HDMI sink in turn, `~C mode N~` through the VGA rows, `~C vga N~`, `~C phase N~`, `~C video~` for late / stalls | |
| 6 | **Merge and tag:** pico-amiga fully on the branch (its three scanouts, `tmds_*.h`, `hdmi_audio.c` gone), the branch into frank-sdk's main, `examples/video` extended with the new calls, the minor tag; pico-amiga's submodule on the tag | pico-amiga's `smoke.sh`, `--shot` frames and PERF unchanged against phase 5; every example on every board the frame of its base commit; frank-apple built on the tag shows the same frame on its boards |
| 6 status | **Done 2026-12-14 in the owner's fork** (drewpo28/murr: `main` fast-forwarded to `video-v2` and tagged `v0.2.0`; the tag removed again the same day, the owner's call: no tags and nothing more into `main` while the migration runs, the work stays on `video-v2`, which pico-amiga's submodule tracks; rh1tech/murr not touched). pico-amiga takes only MURR's video: `video_hstx.c`, `video_pio.c`, `video_vga.c`, `hdmi_audio.c`, `tmds*` and `-DVIDEO_FRANK` are gone, and its heaps are those of phase 5 (DV 8900 B). `examples/video`: `~C stat~` names the output, what the pins say, the mode, the line formats and DVI forced; new `~C snap N~` (the LUT's capture-card colours) and `~C bl N~` (the TFT backlight). The PC build of the examples works again (`host/`: `hardware/clocks.h`, the rest of `frank/video.h` as stand-ins). Fixed on the way (since phase 4): the `murm` builds of `examples/video` (no `hdmi_pio_set_audio_rate`, no HDMI audio ring in `~C hz~`). CI (`build.yml`) gains the `vga_scan` builds (pio and hstx_pwm), `auto` on M1 / M2 / DV / PC, `tv` and `tft`. Run here: every job of `build.yml` (117 example builds, the host builds, frank-idtech1 and frank-war2 on M2) and frank-apple on M2, the host tests. Not run: `mcp/tests` (no pytest on this machine); the frames on boards (the owner's users) | |
| 7.1 status | **Code, 2026-12-14** (pico-speccy's phase 7, its `docs/murr-plan.md`: what MURR's video lacked). **630 MHz** in the catalogue: the 25.2 MHz rows at 630 on PIO HDMI (LUT, `hdmi_pio`: divider 2.5), the 31.5 MHz twins on HSTX (clk_hstx 157.5 = 630 / 4, a line of 1000 / 1040 pixels: the same line rate and count), VGA PIO at 25 / 30, VGA HSTX at 157.5 / 6 = 26.25 MHz; 800x600, 75 / 90 Hz and the big modes refused at 630; `video_modes_test` runs every row at five clocks. **The clock pair's drive**: `frank_video_set_clock_drive(soft)` (8 mA slow or 12 mA fast, on `video.hdmi`'s clock pins, live; `FRANK_HDMI_SOFT_CLK`), `~C clk N~`. **The CRT grille**: `frank_line_t.pal_odd` taken (`FRANK_VIDEO_GRILLE=1`): pitch 2, or pitch 4 with `FRANK_LINE_GRILLE4` (three palettes), columns counted from the active area's left edge; VGA builds its line palette per column mod 4 from them, the LUT encodes a slot as a pair of the two columns' colours (DC-balanced as hires pairs; `tmds_lut_test` checks it at pitch 2 and 4), HSTX's builder takes each pixel from its column's palette (no DMA doubling on such a line); `~C grille 0..6~` (pico-speccy's six profiles). Not hw-tested: the board is the owner's | |
| 7 | pico-speccy on it (DS80, lpal, the CRT grille, 75 / 90 Hz, 540 / 630, snap, drive, VGA PWM on PIO, the TV / TFT builds) | its timing test and the board checks in its notes; `--shot`-class screens unchanged where it has them |
| 8 | Optional, later: the 1-page LUT measured at `hdmi_pio`'s size, `FRANK_HDMI_BACKEND` defaulting to `lut`, `hdmi_pio` retired; `__attribute__((deprecated))` on nothing unless something is really going; a semver major only if it is | every example on DV / M1 / Z0 the same frame on the 1-page LUT as on `hdmi_pio`, and no more SRAM per `nm -S` |

## Risks

- **Core 1 on PICO_DV.** The LUT scanout and Denise share it, and the budget is tight. A
  line callback per line is cheap, but phases 3 and 6 measure it before and after (PERF
  line).
- **SRAM.** pico-amiga's heap on PICO_DV is ~14.7 KB at its lowest. The backend's tables
  must not grow; check `nm -S` and `./check-release.sh` per phase.
- **One code path changes everyone's binary.** frank-apple and the examples run on the
  new line builder from phase 1. The capture check at every phase is what stands in for
  the byte-for-byte comparison a versioned API would have had; it needs the boards on
  the bench, not only the host.
- **Displays differ.** Some modes play on one sink and not another (above). Before a
  mode's numbers change, check them on the bench's MS2130 capture card and a TV.
- **IRQ code in flash.** Every function on the line path is `__not_in_flash_func`, and an
  inlined static helper must not land in flash (pico-amiga checks with
  `arm-none-eabi-nm`). frank-dev's ELF lint can check that the line path stays in RAM.
- **Licences.** frank-sdk is MIT and its audit (2026-11-26) decided that everything of
  the author's lineage goes in as MIT, pico-speccy's included; third-party code keeps its
  own (pico_hdmi public domain, DispHSTX Nemecek's free-for-any-purpose text, FatFs,
  SDIO_RP2350). Two headers lag the audit (`hdmi_pio.c` GPL-3, `vga_pio.c` GPL-2+
  against the audit's "vga-nextgen MIT"). What the audit does not cover is
  pico-amiga's own files (`tmds_pair.h`, `hdmi_audio.c`, the mode rows: GPL-3 in
  pico-amiga, the owner's to relicense) and where `tmds_pair.h`'s pair tables came from.
  Phase 0, before any copying.
- **Z0.** The LUT backend descends from pico-speccy's PIO HDMI, which frank-sdk says
  never locked a sink on the PiZero's GPIO 32-39; `hdmi_pio` (frank-quake2's) does.
  Phase 3 tries Z0 first; if the LUT does not lock there, Z0 keeps `hdmi_pio` and
  pico-amiga's ZERO2 build stays on 256 colours a frame on that board.
- **SOFTTV's CPU cost.** A composite line is built on the CPU in the line IRQ, as VGA's
  is, but a colour is a run of carrier samples, not a byte. The per-line palette pass
  (palette -> carrier table once a line) is what keeps it affordable; RGB444 lines need
  a 4096-entry table in two phases, and its size decides whether DIRECT rows go through
  it or are refused. Measured in phase 5, not assumed.
- **TV is frame-palette only.** Its DMA converts 256 colours a frame, so it takes PAL8
  on the frame palette and nothing else: pico-speccy's screens fit, pico-amiga's DIRECT
  rows do not. Stated, not worked around.

## Open decisions

Decided in the revisions: no API version, the existing header and prefix extended in
place with one code path; the mode ids are the SDK's own and each project maps its NVS
byte; VGA PWM on PIO is in, as pico-speccy ships it; the TV, SOFTTV and TFT displays are
backends, not "later"; the work happens on a frank-sdk branch with pico-amiga on it;
24-bit colour is a line format that HSTX and TFT take and the others refuse, chosen by
the firmware per board (`frank_video_formats()`), not a build-wide depth; the HDMI
backend on PIO boards stays `pio` by default until phase 8, the LUT is opt-in with size
knobs (pages, direct, pairs) and becomes the default only at its 1-page size, once
measured ("The HDMI backend on PIO boards", above).

Still open:

1. (Closed 2026-12-13: **retired**, the owner's call.) The legacy PIO VGA rows
   (19.894737 MHz; 27 MHz with the 880-px line): keep them behind
   `FRANK_VGA_LEGACY_TIMING` for M1 / DV / Z0, or retire them. The catalogue has the
   re-timed rows only (21 MHz 840 x 512 for 640x480@50, 25.2 MHz 824 x 611 for
   720x576@50; 27 MHz 1080 x 512 for 640x480@50 at 540), on PIO and HSTX alike.
   - **How there came to be two sets.** pico-speccy's VGA always ran on vga-nextgen's
     clocks: 19.894737 MHz for 640x480@50 (800 x 511 / 499 / 498) and 27 MHz with an
     880-px line for the 720-wide modes. When VGA moved onto the HSTX serializer
     (2026-09-23) those clocks were out of reach: clk_hstx is clk_sys / 1..4 with no
     fraction, so a VGA pixel can only be 126 MHz / k. The table was re-timed to
     21 MHz (126 / 6, 840 px, the same 25.0 kHz line rate so the vertical geometry
     stayed put; Pentagon became exact, 25000 / 512 = 48.828125) and 25.2 MHz
     (126 / 5, 824 px). Two things came out as side effects: the old 720-wide line
     was really 880 px, not the 864 its comment said, so 720x480@60 had run at
     58.89 Hz; and the new clocks are exact integer dividers on the PIO too (12 / 18 /
     24 and 10 / 15 / 20), where 19.894737 lost a 1/16 CLKDIV step and came out
     0.33 % high at 252 / 378, 0.25 % low at 504. m1p2 (PIO) was given the re-timed
     rows the same day and accepted every mode (its monitor calls 720x480@60
     "848x480", a label, not a fault). Two days later (5c99e1dd, 2026-09-25) the
     table was split: `#if VGA_HSTX` gets the new rows, PIO builds keep the old ones,
     with the reason "changing the back porch and active fraction can shift / crop
     the picture on monitors with stored analogue geometry", and
     `vga_timing_test` pins the old numbers ("PIO compatibility"). No board report
     in the notes asked for that split; it is caution for monitors not on the bench.
   - **Why it is a question for the SDK.** One table serves both backends. Keeping
     the legacy rows means a board flag and two rows per mode for VM 1 / 2 / 3, rows
     that `fit_frame()` cannot derive (509 for 511, 613 for 612), the 0.3 % refresh
     error on PIO that the re-timing removed, and 720x480@60 at 58.89 Hz. Dropping
     them means a PIO VGA user whose monitor had learnt the old geometry presses
     Auto Adjust once, and the risk the split was guarding against: a monitor that
     crops instead.
   - For retiring: m1p2's acceptance on 2026-09-23, pico-amiga has run the re-timed
     numbers on PIO VGA since it had VGA (video_vga.c's 824 x 510 and 880 x 614 rows
     are pico-speccy's HSTX-era numbers), and the cleaner refresh on PIO. For keeping:
     pico-speccy's stated reason and the test that pins the numbers. The SDK's table
     ships the re-timed rows; the legacy rows come in only if the owner wants the flag.
2. (Closed 2026-12-11: **clean**.) clk_hstx / 3 on HSTX (36 MHz at 540, 25.2 MHz at
   378): a bench answer, not a design one. On m2p2 (a Pico 2 with an RP2350B at 540,
   VREG 1.80; a Pico 2 at 378) the test card's every row at both clocks, 800x600@50 /
   @60 at 36 MHz and the six standard rows at 25.2, locked the owner's monitor with the
   picture right in all four line formats and the scanlines, `late` 0, no FIFO underrun,
   no resync. / 15 stays in the rule and pico-amiga's rows stand. The 2026-09-23
   artefacts at 378 were therefore not the divider (that firmware's line ISR budget is
   the candidate left). Not run: the 54 MHz / 2 row beside it (no such row in the
   catalogue until the big modes) and a capture card's error count (the owner's
   monitor only); the mechanism below stays as the explanation of what was feared.
   - **The mechanism.** The pixel clock on HSTX is clk_hstx / 5 and clk_hstx is
     clk_sys / 1..4, an integer field. With an odd divider clk_hstx is high for one
     more clk_sys cycle than it is low (/ 3: 2 + 1), there is no DC50 bit on that
     generator to even it out, and the HSTX serializer shifts on both edges, so one
     TMDS bit of each pair is a third longer than the other. The receiver's clock
     recovery sees a clock with the right period and the wrong duty.
   - **What the boards have said.** m2p2, 2026-09-23: 378 MHz (/ 3) artefacts, 504
     (/ 4) clean, cause not isolated (the line ISR's budget at 378 is the other
     candidate; the capture logs which divider was in force so a later run can
     tell). The Waveshare report of 2026-09-06 (sync loss at 378) is **not** this:
     that board ran PIO HDMI at a fractional 1.5 divider, on an LDO 3V3, and the
     clock pair's drive was the suspect. No board has run pico-amiga's 36 MHz rows at
     540 on HSTX (clk_hstx 180, also above the datasheet's 150 MHz, which 54 MHz at
     540 exceeds further at 270 and runs).
   - **Where it bites.** 25.2 MHz at 378 on HSTX (every standard mode on an HSTX
     board overclocked to 378: pico-speccy's `VM_FAST_CPU_MHZ`, the 75 / 90 Hz set's
     clock) is / 3; 36 MHz at 540 (pico-amiga's 800x600@50 / @60 on HSTX) is / 3;
     36 MHz at 378 would be / 2 and is fine; 37.8 MHz at 378 is / 2. Nothing at 252,
     504 or 630 is odd.
   - **What the bench settles.** The same sink, the same board, 800x600 at 540 on
     HSTX at 36 MHz (/ 3) against 54 MHz (/ 2), and 720x576 at 378 (/ 3) against 504
     (/ 4), on the MS2130 (it reports TMDS errors as dropped frames) and a TV. Clean
     at / 3: the rule keeps / 15 and pico-amiga's rows stand. Not clean: / 15 leaves
     the rule, pico-amiga's 800x600 at 540 moves to pico-speccy's 54 MHz 1728-px rows,
     and 378 on an HSTX board offers only what / 2 and / 1 can make (37.8 and 75.6
     MHz: the 75 / 90 Hz set and 720p), with the standard set at 378 taken off HSTX.
3. (Closed.) The existing composite backend and pico-speccy's drivers: frank-sdk's
   `composite/tv-software.c` and pico-speccy's `tv-software.c` are one driver (checked
   against frank-sdk itself at 934e6f8: the same file, a few hundred diff lines, the
   deltas listed under Backends) and merge into SOFTTV, which keeps the SDK's name
   `FRANK_VIDEO_OUT=composite` and its 504 MHz rule; `tv.c` is a separate board's
   driver and is the TV backend.
