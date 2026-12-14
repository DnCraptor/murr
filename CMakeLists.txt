# frank-sdk — libraries and frank_firmware(). add_subdirectory() it after
# pico_sdk_init(), with cmake/board.cmake included before the SDK (see there).
#
# Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
# SPDX-License-Identifier: MIT

if(NOT DEFINED FRANK_SDK_DIR)
    message(FATAL_ERROR "frank-sdk: include(frank-sdk/cmake/board.cmake) before pico_sdk_import.cmake")
endif()

file(READ "${FRANK_SDK_DIR}/version.txt" FRANK_SDK_VERSION)
string(STRIP "${FRANK_SDK_VERSION}" FRANK_SDK_VERSION)

# ---- the platform: clocks, PSRAM, heap, console, reboot, hang recovery ----
add_library(frank_platform INTERFACE)
# RP2040: its own clocks, no PSRAM. The order is the link order of the RAM code
if(FRANK_BOARD_MCU STREQUAL "rp2040")
    set(_clocks clocks_rp2040.c)
    set(_flash_config)
    set(_psram psram_none.c)
    set(_platform_libs hardware_timer)
    set(_xip_cache)
else()
    set(_clocks clocks.c)
    set(_flash_config flash_config.c)
    set(_psram psram.c)
    set(_platform_libs hardware_xip_cache)
    set(_xip_cache hardware_xip_cache)
endif()
list(TRANSFORM _clocks PREPEND ${FRANK_SDK_DIR}/platform/)
list(TRANSFORM _flash_config PREPEND ${FRANK_SDK_DIR}/platform/)
list(TRANSFORM _psram PREPEND ${FRANK_SDK_DIR}/platform/)
target_sources(frank_platform INTERFACE
    ${_clocks}
    ${FRANK_SDK_DIR}/platform/console.c
    ${FRANK_SDK_DIR}/platform/console_uart.c
    ${_flash_config}
    ${FRANK_SDK_DIR}/platform/heap.c
    ${FRANK_SDK_DIR}/platform/init.c
    ${_psram}
    ${FRANK_SDK_DIR}/platform/recovery.c
    ${FRANK_SDK_DIR}/platform/dlmalloc_frank.c
    ${FRANK_SDK_DIR}/platform/test_pins.c
)
target_include_directories(frank_platform INTERFACE
    ${FRANK_SDK_DIR}/platform/include
    ${FRANK_SDK_DIR}/platform
)
target_link_libraries(frank_platform INTERFACE
    pico_stdlib
    pico_multicore
    hardware_clocks
    hardware_flash
    hardware_vreg
    hardware_watchdog
    ${_platform_libs}
)
target_compile_definitions(frank_platform INTERFACE
    FRANK_SDK_VERSION="${FRANK_SDK_VERSION}"
    # frank_clocks_init() replaces the SDK's clock choice
    PICO_STDIO_UART_SUPPORT_CHARS_AVAILABLE_CALLBACK=0
    # core 1's stack is in main RAM (frank_launch_core1): SCRATCH_X stays free
    # for time-critical code and the PIO HDMI palette table
    PICO_CORE1_STACK_SIZE=0
)
# cmake -DFRANK_CPU_MHZ=378 (FRANK_VREG=VREG_VOLTAGE_1_80, FRANK_PSRAM_MHZ, ...): the
# board header's clock values, overridden for every source of the firmware (the
# header's #ifndef yields; at a clock other than the board's tuned one it falls
# back to the safe PSRAM / flash maxima). The bench's way to run one firmware at
# 378 / 504 / 540 (examples/video, docs/migrations/video-v2.md phase 2).
foreach(_v FRANK_CPU_MHZ FRANK_VREG FRANK_PSRAM_MHZ FRANK_FLASH_MHZ FRANK_PSRAM_RXDELAY FRANK_FLASH_RXDELAY)
    if(DEFINED ${_v} AND NOT "${${_v}}" STREQUAL "")
        target_compile_definitions(frank_platform INTERFACE ${_v}=${${_v}})
        message(STATUS "frank-sdk: ${_v}=${${_v}} (the board header's value overridden)")
    endif()
endforeach()

# ---- video: HDMI over HSTX or PIO, as the board needs (frank/video.h) ----
add_library(frank_video INTERFACE)
target_sources(frank_video INTERFACE
    ${FRANK_SDK_DIR}/drivers/video/frank_video.c
    ${FRANK_SDK_DIR}/drivers/video/frank_video_modes.c   # the catalogue of modes: pure C
)
target_include_directories(frank_video INTERFACE
    ${FRANK_SDK_DIR}/drivers/video/include
    ${FRANK_SDK_DIR}/drivers/video/hstx      # hstx_packet.h is shared by both
)
# the output: hdmi (default), vga or composite, one per build (shared pins); or
# auto: HDMI and VGA in one image, the pins probed at frank_video_init
# (frank_video_probe) or the firmware's choice (frank_video_select_output):
# frank_video.c twice (the HDMI side as FRANK_HDMI_BACKEND says, the VGA side
# vga_scan's, FRANK_VGA_BACKEND pio or hstx_pwm), frank_video_auto.c the API
# tv: 15 kHz RGB with composite sync on the VGA ladder (SCART RGB; pico-speccy's
# drivers/tv), PAL or NTSC lines; tft: an ST7789 or ILI9341 320x240 panel over
# PIO SPI (pico-speccy's drivers/st7789), FRANK_TFT_PANEL / FRANK_TFT_INVERT
set(FRANK_VIDEO_OUT "hdmi" CACHE STRING "Video output: hdmi, vga, composite, tv, tft or auto (hdmi and vga)")
set_property(CACHE FRANK_VIDEO_OUT PROPERTY STRINGS hdmi vga composite tv tft auto)
if(FRANK_VIDEO_OUT STREQUAL "auto")
    if(FRANK_BOARD_VGA_BASE STREQUAL "" OR FRANK_BOARD_VIDEO_BACKEND STREQUAL "")
        message(FATAL_ERROR "frank-sdk: FRANK_VIDEO_OUT=auto needs HDMI and VGA on ${FRANK_BOARD} (video.hdmi, video.vga)")
    endif()
    if(FRANK_BOARD_VGA_BASE STREQUAL "12" AND NOT FRANK_BOARD_MCU STREQUAL "rp2040")
        set(_vga_default hstx_pwm)
    else()
        set(_vga_default pio)
    endif()
    set(FRANK_VGA_BACKEND "${_vga_default}" CACHE STRING "VGA back-end: hstx (DispHSTX), hstx_pwm or pio")
    if(NOT FRANK_VGA_BACKEND STREQUAL "pio" AND NOT FRANK_VGA_BACKEND STREQUAL "hstx_pwm")
        message(FATAL_ERROR "frank-sdk: FRANK_VIDEO_OUT=auto takes FRANK_VGA_BACKEND=pio or hstx_pwm (vga_scan), not ${FRANK_VGA_BACKEND}")
    endif()
    if(FRANK_VGA_BACKEND STREQUAL "hstx_pwm" AND (FRANK_BOARD_MCU STREQUAL "rp2040" OR NOT FRANK_BOARD_VGA_BASE STREQUAL "12"))
        message(FATAL_ERROR "frank-sdk: FRANK_VGA_BACKEND=hstx_pwm needs an RP2350 with the ladder on GPIO12-19; use pio")
    endif()
    target_sources(frank_video INTERFACE
        ${FRANK_SDK_DIR}/drivers/video/frank_video_vga.c
        ${FRANK_SDK_DIR}/drivers/video/frank_video_auto.c
        ${FRANK_SDK_DIR}/drivers/video/vga/vga_scan.c)
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/vga ${FRANK_SDK_DIR}/drivers/video)
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_AUTO=1)
    if(FRANK_VGA_BACKEND STREQUAL "hstx_pwm")
        target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_AUTO_VGA_HSTX_PWM=1)
    endif()
endif()
if(FRANK_BOARD_MCU STREQUAL "rp2040")
    if(FRANK_VIDEO_OUT STREQUAL "composite" AND FRANK_BOARD_COMPOSITE_BASE STREQUAL "")
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no composite pinout")
    endif()
    if(FRANK_VIDEO_OUT STREQUAL "vga" AND FRANK_BOARD_VGA_BASE STREQUAL "")
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no VGA pinout")
    endif()
endif()
if(FRANK_VIDEO_OUT STREQUAL "vga")
    # hstx: Miroslav Nemecek's DispHSTX (frank-nes, frank-msx), GPIO12-19 only,
    # time-dithered colour, 640x480 and rows only; pio and hstx_pwm: vga_scan
    # (drivers/video/vga), the catalogue's VGA rows, the window, lines, the
    # colour modes (frank_video_set_vga_colour): pio on any pin base (M1's
    # GPIO6), Bayer 2x2 by default; hstx_pwm the serializer on GPIO12-19, PWM
    # inside each pixel. The default: hstx where the ladder is on GPIO12-19.
    if(FRANK_BOARD_VGA_BASE STREQUAL "12" AND NOT FRANK_BOARD_MCU STREQUAL "rp2040")
        set(_vga_default hstx)
    else()
        set(_vga_default pio)
    endif()
    set(FRANK_VGA_BACKEND "${_vga_default}" CACHE STRING "VGA back-end: hstx (DispHSTX), hstx_pwm or pio")
    set_property(CACHE FRANK_VGA_BACKEND PROPERTY STRINGS hstx hstx_pwm pio)
    if(FRANK_VGA_BACKEND STREQUAL "hstx_pwm" AND (FRANK_BOARD_MCU STREQUAL "rp2040" OR NOT FRANK_BOARD_VGA_BASE STREQUAL "12"))
        message(FATAL_ERROR "frank-sdk: FRANK_VGA_BACKEND=hstx_pwm needs an RP2350 with the ladder on GPIO12-19; use pio")
    endif()
    if(FRANK_VGA_BACKEND STREQUAL "hstx")
        if(FRANK_BOARD_MCU STREQUAL "rp2040")
            message(FATAL_ERROR "frank-sdk: RP2040 has no HSTX; use FRANK_VGA_BACKEND=pio")
        endif()
        set(_dh ${FRANK_SDK_DIR}/drivers/video/disphstx)
        # disphstx.c #includes the library's other C files (a unity build)
        target_sources(frank_video INTERFACE ${_dh}/disphstx.c ${_dh}/disphstx_vga_m33.S ${_dh}/disphstx_dvi_m33.S)
        target_include_directories(frank_video INTERFACE ${_dh})
        target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_VGA_DISPHSTX=1
            USE_DISPHSTX=1 DISPHSTX_PICOSDK=1 DISPHSTX_USE_DVI=0 DISPHSTX_USE_VGA=1
            USE_DRAWCAN=0 USE_TEXT=0 USE_RAND=0
            # only what frank_video uses (the 8-row pattern, a colour
            # separator), one strip, 640 pixels: 30 KB of SRAM down to ~12
            DISPHSTX_WIDTHMAX=640 DISPHSTX_STRIP_MAX=1 DISPHSTX_SLOT_MAX=2
            DISPHSTX_USE_FORMAT_1=0
            DISPHSTX_USE_FORMAT_1_PAL=0
            DISPHSTX_USE_FORMAT_12=0
            DISPHSTX_USE_FORMAT_15=0
            DISPHSTX_USE_FORMAT_16=0
            DISPHSTX_USE_FORMAT_2=0
            DISPHSTX_USE_FORMAT_2_PAL=0
            DISPHSTX_USE_FORMAT_3=0
            DISPHSTX_USE_FORMAT_3_PAL=0
            DISPHSTX_USE_FORMAT_4=0
            DISPHSTX_USE_FORMAT_4_PAL=0
            DISPHSTX_USE_FORMAT_6=0
            DISPHSTX_USE_FORMAT_6_PAL=0
            DISPHSTX_USE_FORMAT_8=0
            DISPHSTX_USE_FORMAT_8_PAL=0
            DISPHSTX_USE_FORMAT_ATEXT=0
            DISPHSTX_USE_FORMAT_ATTR1_PAL=0
            DISPHSTX_USE_FORMAT_ATTR2_PAL=0
            DISPHSTX_USE_FORMAT_ATTR3_PAL=0
            DISPHSTX_USE_FORMAT_ATTR4_PAL=0
            DISPHSTX_USE_FORMAT_ATTR5_PAL=0
            DISPHSTX_USE_FORMAT_ATTR6_PAL=0
            DISPHSTX_USE_FORMAT_ATTR7_PAL=0
            DISPHSTX_USE_FORMAT_ATTR8_PAL=0
            DISPHSTX_USE_FORMAT_HSTX_15=0
            DISPHSTX_USE_FORMAT_HSTX_16=0
            DISPHSTX_USE_FORMAT_MTEXT=0
            DISPHSTX_USE_FORMAT_PAT_8=0
            DISPHSTX_USE_FORMAT_RLE8=0
            DISPHSTX_USE_FORMAT_RLE8_PAL=0
            DISPHSTX_USE_FORMAT_TILE16_8=0
            DISPHSTX_USE_FORMAT_TILE16_8_PAL=0
            DISPHSTX_USE_FORMAT_TILE32_8=0
            DISPHSTX_USE_FORMAT_TILE32_8_PAL=0
            DISPHSTX_USE_FORMAT_TILE4_8=0
            DISPHSTX_USE_FORMAT_TILE4_8_PAL=0
            DISPHSTX_USE_FORMAT_TILE8_8=0
            DISPHSTX_USE_FORMAT_TILE8_8_PAL=0)
        target_link_libraries(frank_video INTERFACE hardware_pll hardware_vreg)
        set_source_files_properties(${_dh}/disphstx.c PROPERTIES COMPILE_OPTIONS
            "-Wno-unused-function;-Wno-unused-variable;-Wno-unused-parameter;-Wno-unused-but-set-variable;-Wno-sign-compare;-Wno-incompatible-pointer-types;-Wno-int-conversion;-Wno-pointer-sign")
    else()
        target_sources(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/vga/vga_scan.c)
        target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/vga)
        target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_VGA_SCAN=1)
        if(FRANK_VGA_BACKEND STREQUAL "hstx_pwm")
            target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_VGA_HSTX_PWM=1)
        endif()
    endif()
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_OUT_VGA=1)
elseif(FRANK_VIDEO_OUT STREQUAL "tv")
    if(FRANK_BOARD_VGA_BASE STREQUAL "")
        message(FATAL_ERROR "frank-sdk: FRANK_VIDEO_OUT=tv drives the VGA ladder: ${FRANK_BOARD} has none (video.vga)")
    endif()
    target_sources(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/tv/tv_rgb.c)
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/tv)
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_OUT_TV=1)
elseif(FRANK_VIDEO_OUT STREQUAL "tft")
    if(FRANK_BOARD_TFT_CS STREQUAL "")
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no TFT pinout (video.tft)")
    endif()
    set(FRANK_TFT_PANEL "st7789" CACHE STRING "TFT panel: st7789 or ili9341")
    set_property(CACHE FRANK_TFT_PANEL PROPERTY STRINGS st7789 ili9341)
    option(FRANK_TFT_INVERT "TFT: the panel's colour inversion on (INVON)" OFF)
    if(FRANK_TFT_PANEL STREQUAL "ili9341")
        set(_tft_ili 1)
    elseif(FRANK_TFT_PANEL STREQUAL "st7789")
        set(_tft_ili 0)
    else()
        message(FATAL_ERROR "frank-sdk: FRANK_TFT_PANEL: st7789 or ili9341, not ${FRANK_TFT_PANEL}")
    endif()
    if(FRANK_TFT_INVERT)
        set(_tft_inv 1)
    else()
        set(_tft_inv 0)
    endif()
    target_sources(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/tft/tft_spi.c)
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/tft)
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_OUT_TFT=1
        FRANK_TFT_ILI9341=${_tft_ili} FRANK_TFT_INVERT=${_tft_inv})
    target_link_libraries(frank_video INTERFACE hardware_pwm)
    pico_generate_pio_header(frank_video ${FRANK_SDK_DIR}/drivers/video/tft/tft_spi.pio)
elseif(FRANK_VIDEO_OUT STREQUAL "composite")
    target_sources(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/composite/composite_tv.c)
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/composite)
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_OUT_COMPOSITE=1
        TV_BASE_PIN=FRANK_VIDEO_COMPOSITE_BASE "PIO_VIDEO=PIO_INSTANCE(FRANK_PIO_VIDEO)")
endif()
# the board's back-end, or PIO on an HSTX board (HSTX only reaches GPIO12-19);
# murm on any board: murm386's plain DVI over PIO, for the older DVI monitors
# the other two lose (no HDMI sound, 320x240 only, clk_sys a multiple of 252 MHz)
# lut on any board: PIO HDMI by lookup (drivers/video/pio/hdmi_lut.c, pico-amiga's
# video_pio.c): the catalogue of modes, a window, lines in the firmware's own format
# with a palette per line, 4096 colours, the audio islands; opt-in on the PIO boards
# (pio stays their default until it has been measured at hdmi_pio's size:
# docs/migrations/video-v2.md), and the way to run the catalogue on a PIO board.
# Its SRAM is set by its knobs (docs/building.md): the entry window of
# FRANK_HDMI_LUT_PAGES pages (1: one palette a frame, 3..5: a page a line) of the
# widest picture (FRANK_HDMI_LUT_PIC_W), the colour map for RGB444 / RGB555 lines
# (FRANK_HDMI_LUT_DIRECT), the tables for two colours in one slot, hires lines and
# the x3 / x1.5 scales (FRANK_HDMI_LUT_PAIRS), and the kernels built: one per
# scale (FRANK_HDMI_LUT_SCALES) and format (FRANK_HDMI_LUT_FORMATS) in SRAM.
set(FRANK_HDMI_BACKEND "${FRANK_BOARD_VIDEO_BACKEND}" CACHE STRING "HDMI back-end: hstx, pio, lut or murm")
set_property(CACHE FRANK_HDMI_BACKEND PROPERTY STRINGS hstx pio lut murm)
if(FRANK_HDMI_BACKEND STREQUAL "hstx" AND NOT FRANK_BOARD_VIDEO_BACKEND STREQUAL "hstx")
    message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD}'s HDMI pins are out of HSTX's reach: FRANK_HDMI_BACKEND=pio or lut")
endif()
if(FRANK_HDMI_BACKEND STREQUAL "pio" AND FRANK_BOARD_VIDEO_BACKEND STREQUAL "hstx")
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_USE_PIO=1)
endif()
set(FRANK_HDMI_LUT_PAGES 5 CACHE STRING "LUT HDMI: pages of the entry window (1, or 3..5: a page a line)")
option(FRANK_HDMI_LUT_DIRECT "LUT HDMI: RGB444 / RGB555 lines (the colour map, 8 KB)" ON)
option(FRANK_HDMI_LUT_PAIRS "LUT HDMI: two colours in a slot (hires lines, x3 / x1.5; 12 KB of tables)" ON)
set(FRANK_HDMI_LUT_PIC_W 0 CACHE STRING "LUT HDMI: the widest picture a page holds, output pixels (0: the widest line, FRANK_VIDEO_MAX_W)")
set(FRANK_HDMI_LUT_SCALES "1;2;3;4;1.5" CACHE STRING "LUT HDMI: the scales built (a kernel each in SRAM), of 1 2 3 4 1.5")
set(FRANK_HDMI_LUT_FORMATS "pal8;pal4;rgb444;rgb555" CACHE STRING "LUT HDMI: the line formats built (a kernel each per scale)")
if(FRANK_HDMI_BACKEND STREQUAL "lut")
    set(_lut_scales 0)
    foreach(_s IN LISTS FRANK_HDMI_LUT_SCALES)
        if(_s STREQUAL "1")
            math(EXPR _lut_scales "${_lut_scales} | 1")
        elseif(_s STREQUAL "2")
            math(EXPR _lut_scales "${_lut_scales} | 2")
        elseif(_s STREQUAL "3")
            math(EXPR _lut_scales "${_lut_scales} | 4")
        elseif(_s STREQUAL "4")
            math(EXPR _lut_scales "${_lut_scales} | 8")
        elseif(_s STREQUAL "1.5")
            math(EXPR _lut_scales "${_lut_scales} | 16")
        else()
            message(FATAL_ERROR "frank-sdk: FRANK_HDMI_LUT_SCALES: '${_s}' is not a scale (1 2 3 4 1.5)")
        endif()
    endforeach()
    set(_lut_formats 0)
    foreach(_f IN LISTS FRANK_HDMI_LUT_FORMATS)
        string(TOLOWER "${_f}" _f)
        if(_f STREQUAL "pal8")
            math(EXPR _lut_formats "${_lut_formats} | 1")
        elseif(_f STREQUAL "pal4")
            math(EXPR _lut_formats "${_lut_formats} | 2")
        elseif(_f STREQUAL "rgb444")
            math(EXPR _lut_formats "${_lut_formats} | 4")
        elseif(_f STREQUAL "rgb555")
            math(EXPR _lut_formats "${_lut_formats} | 8")
        else()
            message(FATAL_ERROR "frank-sdk: FRANK_HDMI_LUT_FORMATS: '${_f}' is not a format (pal8 pal4 rgb444 rgb555)")
        endif()
    endforeach()
    if(_lut_scales EQUAL 0 OR _lut_formats EQUAL 0)
        message(FATAL_ERROR "frank-sdk: the LUT needs a scale and a format (FRANK_HDMI_LUT_SCALES, FRANK_HDMI_LUT_FORMATS)")
    endif()
    if(FRANK_HDMI_LUT_DIRECT)
        set(_lut_direct 1)
    else()
        set(_lut_direct 0)
    endif()
    if(FRANK_HDMI_LUT_PAIRS)
        set(_lut_pairs 1)
    else()
        set(_lut_pairs 0)
    endif()
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_HDMI_LUT=1
        FRANK_HDMI_LUT_PAGES=${FRANK_HDMI_LUT_PAGES} FRANK_HDMI_LUT_DIRECT=${_lut_direct}
        FRANK_HDMI_LUT_PAIRS=${_lut_pairs} FRANK_HDMI_LUT_PIC_W=${FRANK_HDMI_LUT_PIC_W}
        FRANK_HDMI_LUT_SCALES=${_lut_scales} FRANK_HDMI_LUT_FORMATS=${_lut_formats})
endif()
# DVI on the HDMI back-end (hstx or pio), as murm386's HSTX driver does it: the
# same lines with nothing of HDMI's in them, so no HDMI sound. Without it the
# link is DVI only while the sound is not on HDMI (frank_audio).
option(FRANK_HDMI_DVI "HDMI back-end in DVI for good (no data islands, no HDMI sound)" OFF)
if(FRANK_HDMI_DVI AND (FRANK_VIDEO_OUT STREQUAL "hdmi" OR FRANK_VIDEO_OUT STREQUAL "auto") AND NOT FRANK_HDMI_BACKEND STREQUAL "murm")
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_DVI=1)
endif()
if(NOT FRANK_VIDEO_OUT STREQUAL "hdmi" AND NOT FRANK_VIDEO_OUT STREQUAL "auto")
    # no HDMI sources
elseif(FRANK_HDMI_BACKEND STREQUAL "murm")
    if(FRANK_BOARD_VIDEO_BACKEND STREQUAL "")
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no HDMI")
    endif()
    target_sources(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/murm/hdmi_murm.c)
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/murm)
    target_compile_definitions(frank_video INTERFACE FRANK_VIDEO_HDMI_MURM=1)
elseif(FRANK_HDMI_BACKEND STREQUAL "hstx")
    target_sources(frank_video INTERFACE
        ${FRANK_SDK_DIR}/drivers/video/hstx/psx_video.c
        ${FRANK_SDK_DIR}/drivers/video/hstx/hstx_packet.c
        ${FRANK_SDK_DIR}/drivers/video/hstx/hstx_data_island_queue.c
    )
elseif(FRANK_HDMI_BACKEND STREQUAL "pio")
    target_sources(frank_video INTERFACE
        ${FRANK_SDK_DIR}/drivers/video/pio/hdmi_pio.c
        ${FRANK_SDK_DIR}/drivers/video/hstx/hstx_packet.c
    )
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/pio)
elseif(FRANK_HDMI_BACKEND STREQUAL "lut")
    if(FRANK_BOARD_VIDEO_BACKEND STREQUAL "")
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no HDMI")
    endif()
    target_sources(frank_video INTERFACE
        ${FRANK_SDK_DIR}/drivers/video/pio/hdmi_lut.c
        ${FRANK_SDK_DIR}/drivers/video/hstx/hstx_packet.c
    )
    target_include_directories(frank_video INTERFACE ${FRANK_SDK_DIR}/drivers/video/pio)
endif()
target_link_libraries(frank_video INTERFACE hardware_dma hardware_irq hardware_pio pico_stdlib)

# frank_firmware(<target> [NAME <release name>])
#   - the board's console (FRANK_CONSOLE: usb or uart), the frank-sdk linker
#     script, panic captured, the C++ exception kept out of PSRAM;
#   - short enums stay (newlib and the SDK are built with them). Code that
#     reads struct layouts from data files (game ports) takes
#     frank_no_short_enums(<sources>), and never shares an enum-typed struct
#     member with SDK or driver code: use uint8_t/uint16_t there (frank-castle);
#   - the image named <board>_<name>.uf2 next to the usual outputs.
function(frank_firmware target)
    cmake_parse_arguments(FW "" "NAME" "" ${ARGN})
    if(NOT FW_NAME)
        set(FW_NAME ${target})
    endif()
    target_link_libraries(${target} frank_platform)
    target_compile_definitions(${target} PRIVATE FRANK_FIRMWARE_NAME="${FW_NAME}")   # the USB console's product name
    # with frank_input's USB host linked, the SDK's stdio_usb compiles to nothing:
    # a USB console is then frank-dos's dual-role usb_console (host on PIO-USB)
    get_target_property(_libs ${target} LINK_LIBRARIES)
    set(_host OFF)
    if("frank_input" IN_LIST _libs AND NOT FRANK_USB_HOST STREQUAL "none")
        set(_host ON)
    endif()
    if(FRANK_CONSOLE STREQUAL "usb" AND _host)
        pico_enable_stdio_usb(${target} 0)
        pico_enable_stdio_uart(${target} 0)
        target_sources(${target} PRIVATE ${FRANK_SDK_DIR}/drivers/input/usbhid/usb_console.c)
        target_compile_definitions(${target} PRIVATE FRANK_CONSOLE_USB=1 USB_CDC_CONSOLE=1)
        target_link_libraries(${target} tinyusb_device pico_unique_id)
    elseif(FRANK_CONSOLE STREQUAL "usb")
        pico_enable_stdio_usb(${target} 1)
        pico_enable_stdio_uart(${target} 0)
        target_compile_definitions(${target} PRIVATE FRANK_CONSOLE_USB=1)
    elseif(FRANK_CONSOLE STREQUAL "uart")
        pico_enable_stdio_usb(${target} 0)
        pico_enable_stdio_uart(${target} 1)
        target_compile_definitions(${target} PRIVATE FRANK_CONSOLE_USB=0)
    elseif(FRANK_CONSOLE STREQUAL "none")
        # no console at all (xt8086: every pin a UART could use belongs to the CPU bus)
        pico_enable_stdio_usb(${target} 0)
        pico_enable_stdio_uart(${target} 0)
        target_compile_definitions(${target} PRIVATE FRANK_CONSOLE_USB=0)
    else()
        message(FATAL_ERROR "frank-sdk: FRANK_CONSOLE must be usb, uart or none")
    endif()
    if(FRANK_RUNTIME_BOARD)
        target_compile_definitions(${target} PRIVATE FRANK_RUNTIME_BOARD=1)
    else()
        target_compile_definitions(${target} PRIVATE FRANK_RUNTIME_BOARD=0)
    endif()
    if(FRANK_BOARD_MCU STREQUAL "rp2040")
        pico_set_linker_script(${target} ${FRANK_SDK_DIR}/ld/memmap_frank_rp2040.ld)
    else()
        pico_set_linker_script(${target} ${FRANK_SDK_DIR}/ld/memmap_frank.ld)
    endif()
    # the script's INCLUDE fragments: the SDK's empty ones unless frank_linker_fragments()
    target_link_options(${target} PRIVATE
        "LINKER:-L${FRANK_SDK_DIR}/ld"
        -Wl,--wrap=panic
        -Wl,--wrap=__cxa_allocate_exception
        -Wl,--print-memory-usage
    )
    pico_add_link_depend(${target} ${FRANK_SDK_DIR}/ld/frank_memory.ld ${FRANK_SDK_DIR}/ld/frank_ram_first.ld
        ${FRANK_SDK_DIR}/ld/frank_post_data.ld ${FRANK_SDK_DIR}/ld/frank_post_bss.ld)
    string(TOLOWER "${FRANK_BOARD}" _bl)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${_bl}_${FW_NAME}")
    pico_add_extra_outputs(${target})
endfunction()

# frank_linker_fragments(<target> <dir>): the firmware's own copies of the
# linker script's INCLUDE fragments, from <dir> (any it does not have stay the
# SDK's empty ones): frank_memory.ld (extra MEMORY regions), frank_ram_first.ld
# (a section at ORIGIN(RAM), 64 KB-aligned: the LUT video backend's entry window,
# pico-amiga's .hdmi_lut), frank_post_data.ld (after .data: code overlays with
# their load images in flash, pico-amiga's Musashi handler sets), frank_post_bss.ld
# (after .bss). Works with the plain script and after frank_linker_script().
function(frank_linker_fragments target dir)
    get_filename_component(dir "${dir}" ABSOLUTE)
    target_link_options(${target} BEFORE PRIVATE "LINKER:-L${dir}")
    foreach(_f frank_memory.ld frank_ram_first.ld frank_post_data.ld frank_post_bss.ld)
        if(EXISTS ${dir}/${_f})
            pico_add_link_depend(${target} ${dir}/${_f})
        endif()
    endforeach()
endfunction()

# frank_linker_script(<target> [STACK_KB <n>] [BSS_OVERLAY <objlib>...]):
# frank-sdk's linker script, changed:
#   STACK_KB n   a main stack of n KB instead of 32 (a power of two, 4..64), for
#                a firmware that needs the SRAM and has measured its stack
#                (frank-test: 8 KB, where it ran on 4);
#   LAUNCHER_KB n  a launcher (frank/launch.h): the firmware runs from the top n KB
#                of the board's flash (PICO_FLASH_SIZE_BYTES: 16 MB, 4 MB on M1),
#                its sector 0 at 0x10000000, the 4 KB below it
#                (ZERO_BLOCK) for a launched firmware's own sector 0 and all the
#                rest of the flash for that firmware (frank-kickstart's layout);
#   BSS_OVERLAY  the .bss of these OBJECT libraries shares one SRAM region (an
#                OVERLAY): for firmware that runs one of them at a time and
#                never touches the others' data (frank-idtech1: Doom, Heretic,
#                Hexen, Strife). crt0 zeroes the whole of it at boot.
# frank_firmware() sets the plain script; call this after it.
function(frank_linker_script target)
    cmake_parse_arguments(LS "" "STACK_KB;LAUNCHER_KB" "BSS_OVERLAY" ${ARGN})
    if(FRANK_BOARD_MCU STREQUAL "rp2040")
        if(LS_LAUNCHER_KB OR LS_BSS_OVERLAY)
            message(FATAL_ERROR "frank_linker_script: RP2040 LAUNCHER_KB and BSS_OVERLAY are not ported yet")
        endif()
        if(NOT LS_STACK_KB)
            set(LS_STACK_KB 8)
        endif()
        if(NOT LS_STACK_KB MATCHES "^(4|8|16|32|64)$")
            message(FATAL_ERROR "frank_linker_script: STACK_KB must be 4, 8, 16, 32 or 64")
        endif()
        file(READ ${FRANK_SDK_DIR}/ld/memmap_frank_rp2040.ld _ld)
        math(EXPR _origin "0x20040000 - ${LS_STACK_KB} * 1024" OUTPUT_FORMAT HEXADECIMAL)
        string(FIND "${_ld}" "ORIGIN = 0x2003e000, LENGTH = 8k - 256" _at)
        if(_at LESS 0)
            message(FATAL_ERROR "frank_linker_script: RP2040 STACK_RAM layout changed")
        endif()
        string(REPLACE "LENGTH = 256k - 8k" "LENGTH = 256k - ${LS_STACK_KB}k" _ld "${_ld}")
        string(REPLACE "ORIGIN = 0x2003e000, LENGTH = 8k - 256" "ORIGIN = ${_origin}, LENGTH = ${LS_STACK_KB}k - 256" _ld "${_ld}")
        set(_out ${CMAKE_CURRENT_BINARY_DIR}/${target}_memmap_frank.ld)
        file(WRITE ${_out} "${_ld}")
        pico_set_linker_script(${target} ${_out})
        return()
    endif()
    if(NOT LS_STACK_KB)
        set(LS_STACK_KB 32)
    endif()
    if(NOT LS_STACK_KB MATCHES "^(4|8|16|32|64)$")
        message(FATAL_ERROR "frank_linker_script: STACK_KB must be 4, 8, 16, 32 or 64")
    endif()
    file(READ ${FRANK_SDK_DIR}/ld/memmap_frank.ld _ld)
    math(EXPR _origin "0x20080000 - ${LS_STACK_KB} * 1024" OUTPUT_FORMAT HEXADECIMAL)
    # the region keeps its "- 256" (the launchers', gotchas/launcher-stack-top.md);
    # .stack_dummy is sized from LENGTH(STACK_RAM)
    string(FIND "${_ld}" "ORIGIN = 0x20078000, LENGTH = 32k - 256" _at)
    if(_at LESS 0)
        message(FATAL_ERROR "frank_linker_script: STACK_KB no longer matches ld/memmap_frank.ld's STACK_RAM")
    endif()
    string(REPLACE "LENGTH = 512k - 32k" "LENGTH = 512k - ${LS_STACK_KB}k" _ld "${_ld}")
    string(REPLACE "ORIGIN = 0x20078000, LENGTH = 32k - 256" "ORIGIN = ${_origin}, LENGTH = ${LS_STACK_KB}k - 256" _ld "${_ld}")
    string(REPLACE "(32 KB less MOS2's 256)" "(${LS_STACK_KB} KB less MOS2's 256)" _ld "${_ld}")
    if(LS_BSS_OVERLAY)
        set(_bss_in "        *(SORT_BY_ALIGNMENT(SORT_BY_NAME(.bss*)))
        *(.sram_bss*) /* frank-sdk */
        *(COMMON)
        PROVIDE(__global_pointer$ = . + 2K);
        *(.sbss*)
        . = ALIGN(4);
        __bss_end__ = .;
    } > RAM
")
        string(FIND "${_ld}" "${_bss_in}" _at)
        if(_at LESS 0)
            message(FATAL_ERROR "frank_linker_script: BSS_OVERLAY no longer matches ld/memmap_frank.ld's .bss")
        endif()
        set(_ex "")
        foreach(_l ${LS_BSS_OVERLAY})
            string(APPEND _ex " *${_l}.dir*")
        endforeach()
        set(_ov "")
        foreach(_l ${LS_BSS_OVERLAY})
            string(APPEND _ov "        .bss.${_l} {
            *${_l}.dir*(.bss*)
            *${_l}.dir*(COMMON)
            *${_l}.dir*(.sbss*)
        }
")
        endforeach()
        set(_bss_out "        *(EXCLUDE_FILE(${_ex}) .bss*)
        *(.sram_bss*) /* frank-sdk */
        *(EXCLUDE_FILE(${_ex}) COMMON)
        PROVIDE(__global_pointer$ = . + 2K);
        *(EXCLUDE_FILE(${_ex}) .sbss*)
        . = ALIGN(4);
    } > RAM

    /* frank-sdk BSS_OVERLAY: one of these runs at a time, they share the RAM */
    OVERLAY : NOCROSSREFS {
${_ov}    } > RAM

    .bss_tail (NOLOAD) : {
        . = ALIGN(4);
        __bss_end__ = .;
    } > RAM
")
        string(REPLACE "${_bss_in}" "${_bss_out}" _ld "${_ld}")
    endif()
    if(LS_LAUNCHER_KB)
        # the image's header (vectors, binary info, IMAGE_DEF) in sector 0, the
        # rest at the top of the flash; a zeroed ZERO_BLOCK below it, so that
        # writing this firmware forgets any launched one
        set(_flash "16M")
        if(PICO_FLASH_SIZE_BYTES)
            set(_flash "${PICO_FLASH_SIZE_BYTES}")
        endif()
        set(_regions "BOOT2(rx) : ORIGIN = 0x10000000, LENGTH = 4k
    ERASE(rx) : ORIGIN = 0x10000000 + ${_flash} - ${LS_LAUNCHER_KB}k - 4k, LENGTH = 4k
    FLASH(rx) : ORIGIN = 0x10000000 + ${_flash} - ${LS_LAUNCHER_KB}k, LENGTH = ${LS_LAUNCHER_KB}k")
        string(REPLACE "INCLUDE \"pico_flash_region.ld\"" "${_regions}" _ld "${_ld}")
        set(_hdr_in "    .text : {
        __logical_binary_start = .;
        KEEP (*(.vectors))
        KEEP (*(.binary_info_header))
        __binary_info_header_end = .;
        KEEP (*(.embedded_block))
        __embedded_block_end = .;
        KEEP (*(.reset))")
        set(_hdr_out "    /* frank-sdk LAUNCHER_KB: the header in sector 0, ZERO_BLOCK, then the code */
    .xip_hdr : {
        __logical_binary_start = .;
        KEEP (*(.vectors))
        KEEP (*(.binary_info_header))
        __binary_info_header_end = .;
        KEEP (*(.embedded_block))
        __embedded_block_end = .;
        . = ALIGN(4);
    } > BOOT2

    .erase : {
        KEEP (*(.frank_zero_block))
    } > ERASE

    .text : {
        KEEP (*(.reset))")
        string(FIND "${_ld}" "${_hdr_in}" _at)
        if(_at LESS 0)
            message(FATAL_ERROR "frank_linker_script: LAUNCHER_KB no longer matches ld/memmap_frank.ld's .text")
        endif()
        string(REPLACE "${_hdr_in}" "${_hdr_out}" _ld "${_ld}")
        target_compile_definitions(${target} PRIVATE FRANK_LAUNCHER_KB=${LS_LAUNCHER_KB})
    endif()
    set(_out ${CMAKE_CURRENT_BINARY_DIR}/${target}_memmap_frank.ld)
    file(WRITE ${_out} "${_ld}")
    pico_set_linker_script(${target} ${_out})
endfunction()

# frank_console_wrap_getchar(<target>): every getchar_timeout_us() in the
# target gets the console with the protocol (~BOOT~, ~RST~, ~C ...~) taken
# out and acted on, for firmware whose own code reads the console as keys.
function(frank_console_wrap_getchar target)
    target_compile_definitions(${target} PRIVATE FRANK_CONSOLE_WRAP_GETCHAR=1)
    # getchar_timeout_us() is an inline alias: the function behind it
    target_link_options(${target} PRIVATE -Wl,--wrap=stdio_getchar_timeout_us)
endfunction()

# -fno-short-enums for these sources only (see frank_firmware); the linker's
# enum-size warning is expected then and silenced for the target.
function(frank_no_short_enums target)
    set_source_files_properties(${ARGN} TARGET_DIRECTORY ${target} PROPERTIES COMPILE_OPTIONS -fno-short-enums)
    target_link_options(${target} PRIVATE -Wl,--no-enum-size-warning)
endfunction()

# ---- storage: the microSD (SPI or SDIO, as the board has it) and FatFs (frank/storage.h) ----
add_library(frank_storage INTERFACE)
target_sources(frank_storage INTERFACE
    ${FRANK_SDK_DIR}/drivers/storage/frank_storage.c
    ${FRANK_SDK_DIR}/drivers/storage/fatfs/ff.c
    ${FRANK_SDK_DIR}/drivers/storage/fatfs/ffsystem.c
    ${FRANK_SDK_DIR}/drivers/storage/fatfs/ffunicode.c
    ${FRANK_SDK_DIR}/drivers/storage/sd_spi/pio_spi.c
    ${FRANK_SDK_DIR}/drivers/storage/usb_msc.c
    ${FRANK_SDK_DIR}/drivers/storage/frank_launch.c
)
target_include_directories(frank_storage INTERFACE
    ${FRANK_SDK_DIR}/drivers/storage/include
    ${FRANK_SDK_DIR}/drivers/storage/fatfs
    ${FRANK_SDK_DIR}/drivers/storage/sd_spi
    ${FRANK_SDK_DIR}/drivers/storage
)
pico_generate_pio_header(frank_storage ${FRANK_SDK_DIR}/drivers/storage/sd_spi/spi.pio)
# FRANK_USB_MSC=ON: a USB stick on the host port as FatFs volume 1 ("1:",
# frank/storage.h frank_usb_disk_*); TinyUSB's MSC host class goes in. Needs
# a USB host: without one the stick is simply never there.
option(FRANK_USB_MSC "A USB stick on the USB host port as FatFs volume 1" OFF)
if(FRANK_USB_MSC AND NOT FRANK_USB_HOST STREQUAL "none")
    target_compile_definitions(frank_storage INTERFACE FRANK_USB_MSC=1 CFG_TUH_MSC=1)
    message(STATUS "frank-sdk: USB mass storage as drive 1:")
endif()
# FRANK_SD_SPI_ONLY=ON: an SDIO board's card over SPI alone, on its SDIO pins
# (CLK, CMD as MOSI, DAT0 as MISO, DAT3 as CS: boards/*.yaml sd_spi_fallback),
# PIO SPI, as frank-test runs FRANK Next's: no SDIO driver, its SRAM saved
option(FRANK_SD_SPI_ONLY "An SDIO board's microSD over SPI only (its SDIO pins)" OFF)
if(FRANK_SD_SPI_ONLY AND FRANK_BOARD_SD_MODE STREQUAL "sdio")
    if(FRANK_BOARD_SD_SPI_FALLBACK_DAT3 STREQUAL "")
        message(FATAL_ERROR "frank-sdk: FRANK_SD_SPI_ONLY: board ${FRANK_BOARD} has no sd_spi_fallback pins")
    endif()
    target_sources(frank_storage INTERFACE ${FRANK_SDK_DIR}/drivers/storage/sd_spi/sdcard.c)
    target_compile_definitions(frank_storage INTERFACE FRANK_SD_SPI_ONLY=1)
elseif(FRANK_BOARD_SD_MODE STREQUAL "sdio")
    target_sources(frank_storage INTERFACE
        ${FRANK_SDK_DIR}/drivers/storage/sdio/sd_sdio.c
        ${FRANK_SDK_DIR}/drivers/storage/sdio/sdio_rp2350.cpp
        ${FRANK_SDK_DIR}/drivers/storage/sd_spi/sd_spi_fallback.c
    )
    target_include_directories(frank_storage INTERFACE ${FRANK_SDK_DIR}/drivers/storage/sdio)
    target_compile_definitions(frank_storage INTERFACE SD_SPI_FALLBACK=1)
    pico_generate_pio_header(frank_storage ${FRANK_SDK_DIR}/drivers/storage/sdio/sdio_rp2350.pio)
elseif(FRANK_BOARD_SD_MODE STREQUAL "spi")
    target_sources(frank_storage INTERFACE ${FRANK_SDK_DIR}/drivers/storage/sd_spi/sdcard.c)
endif()
target_link_libraries(frank_storage INTERFACE frank_platform hardware_spi hardware_pio hardware_dma hardware_gpio
    hardware_flash ${_xip_cache})

# ---- primary flash storage after the firmware (frank/flash.h, docs/flash.md) ----
add_library(frank_flash INTERFACE)
target_sources(frank_flash INTERFACE ${FRANK_SDK_DIR}/platform/flash.c)
target_link_libraries(frank_flash INTERFACE frank_platform pico_multicore)

# ---- audio: I2S (+ TLV320), PWM or HDMI (frank/audio.h) ----
add_library(frank_audio INTERFACE)
target_sources(frank_audio INTERFACE
    ${FRANK_SDK_DIR}/drivers/audio/frank_audio.c
    ${FRANK_SDK_DIR}/drivers/audio/i2s.c
    ${FRANK_SDK_DIR}/drivers/audio/tlv320.c
    ${FRANK_SDK_DIR}/drivers/audio/es8311.c
    ${FRANK_SDK_DIR}/drivers/audio/pcm5122.c
)
target_include_directories(frank_audio INTERFACE ${FRANK_SDK_DIR}/drivers/audio/include ${FRANK_SDK_DIR}/drivers/audio)
pico_generate_pio_header(frank_audio ${FRANK_SDK_DIR}/drivers/audio/audio_i2s.pio)
target_link_libraries(frank_audio INTERFACE frank_platform hardware_pio hardware_dma hardware_pwm hardware_i2c hardware_irq)

# ---- the wall clock: DS3231 or RV-3032, on the board's I2C or the caller's bus (frank/rtc.h) ----
add_library(frank_rtc INTERFACE)
target_sources(frank_rtc INTERFACE ${FRANK_SDK_DIR}/drivers/rtc/rtc.c)
target_include_directories(frank_rtc INTERFACE ${FRANK_SDK_DIR}/drivers/rtc/include)
target_link_libraries(frank_rtc INTERFACE pico_stdlib hardware_i2c)

# ---- input: USB host (native or PIO-USB), PS/2, NES pads (frank/input.h) ----
add_library(frank_input INTERFACE)
if(FRANK_NO_PS2)
    target_compile_definitions(frank_input INTERFACE FRANK_NO_PS2=1)
endif()
if(FRANK_NO_NESPAD)
    target_compile_definitions(frank_input INTERFACE FRANK_NO_NESPAD=1)
endif()
if(FRANK_NO_I2S)
    target_compile_definitions(frank_input INTERFACE FRANK_NO_I2S=1)
endif()
target_sources(frank_input INTERFACE ${FRANK_SDK_DIR}/drivers/input/frank_input.c
    ${FRANK_SDK_DIR}/drivers/input/vkeys.c)   # frank/vkeys.h: the menus' key vocabulary, pure C
target_include_directories(frank_input INTERFACE ${FRANK_SDK_DIR}/drivers/input/include)
target_link_libraries(frank_input INTERFACE frank_platform hardware_pio hardware_clocks)
if(FRANK_BOARD_HAS_PS2)
    target_sources(frank_input INTERFACE
        ${FRANK_SDK_DIR}/drivers/input/ps2/ps2.c
        ${FRANK_SDK_DIR}/drivers/input/ps2/ps2_set2.c)
    # ps2_set2.c names the keys by TinyUSB's HID_KEY_*: its header, USB host or not
    target_include_directories(frank_input INTERFACE ${FRANK_SDK_DIR}/drivers/input/ps2 ${PICO_TINYUSB_PATH}/src)
    pico_generate_pio_header(frank_input ${FRANK_SDK_DIR}/drivers/input/ps2/ps2.pio)
endif()
if(FRANK_BOARD_HAS_NESPAD)
    target_sources(frank_input INTERFACE ${FRANK_SDK_DIR}/drivers/input/nespad/nespad.c)
    target_include_directories(frank_input INTERFACE ${FRANK_SDK_DIR}/drivers/input/nespad)
endif()
set(_hid ${FRANK_SDK_DIR}/drivers/input/usbhid)
if(FRANK_USB_HOST STREQUAL "native" OR FRANK_USB_HOST STREQUAL "pio" OR FRANK_USB_HOST STREQUAL "both")
    target_sources(frank_input INTERFACE
        ${_hid}/hid_app.c ${_hid}/hid_mouse.c ${_hid}/hid_pad_layout.c ${_hid}/hid_ri.c ${_hid}/hid_rip.c ${_hid}/xinput_host.c)
    target_include_directories(frank_input INTERFACE ${_hid})
    target_link_libraries(frank_input INTERFACE tinyusb_host hardware_dma)
    # Pico-PIO-USB's endpoint pool: 20, not 32, at 188 bytes each (a hub, a
    # receiver, a keyboard and a pad take ~14; frank-duke3d on FN/Z0/AF ran
    # out of SRAM with TinyUSB 0.21's)
    target_compile_definitions(frank_input INTERFACE PIO_USB_EP_POOL_CNT=20)
    if(FRANK_USB_HOST STREQUAL "pio")
        target_compile_definitions(frank_input INTERFACE FRANK_USB_HOST=2 CFG_TUH_RPI_PIO_USB=1
            PIO_USB_DP_PIN=${FRANK_BOARD_PIO_USB_DP} PIO_USB_PIO=${FRANK_BOARD_PIO_PIO_USB})
        target_link_libraries(frank_input INTERFACE tinyusb_pico_pio_usb)
    elseif(FRANK_USB_HOST STREQUAL "both")
        # both ports as hosts (pico-speccy's ZERO2): each host driver compiled
        # once more with its hcd_* renamed, usb_hcd_router.c the real hcd_*.
        # Pico-PIO-USB is built here, not by TinyUSB's family script.
        set(_pu ${FRANK_SDK_DIR}/drivers/input/pio_usb/src)
        target_sources(frank_input INTERFACE
            ${_hid}/usb_hcd_router.c ${_hid}/usb_hcd_native_wrap.c ${_hid}/usb_hcd_pio_wrap.c
            ${_pu}/pio_usb.c ${_pu}/pio_usb_host.c ${_pu}/pio_usb_device.c ${_pu}/usb_crc.c)
        target_include_directories(frank_input INTERFACE ${_pu} ${PICO_TINYUSB_PATH}/src)
        target_compile_definitions(frank_input INTERFACE FRANK_USB_HOST=3 CFG_TUH_RPI_PIO_USB=1 PIO_USB_USE_TINYUSB
            PIO_USB_DP_PIN=${FRANK_BOARD_PIO_USB_DP} PIO_USB_PIO=${FRANK_BOARD_PIO_PIO_USB})
        target_link_libraries(frank_input INTERFACE hardware_pio pico_multicore)
        pico_generate_pio_header(frank_input ${_pu}/usb_tx.pio)
        pico_generate_pio_header(frank_input ${_pu}/usb_rx.pio)
    else()
        target_compile_definitions(frank_input INTERFACE FRANK_USB_HOST=1)
    endif()
else()
    target_compile_definitions(frank_input INTERFACE FRANK_USB_HOST=0)
endif()

# ---- the master-slave link (FRANK Next): frank/link.h ----
if(FRANK_BOARD_PAIR OR FRANK_BOARD_ROLE STREQUAL "slave")
    add_library(frank_link INTERFACE)
    target_sources(frank_link INTERFACE
        ${FRANK_SDK_DIR}/drivers/link/frank_link.c
        ${FRANK_SDK_DIR}/drivers/link/link_bus.c
        ${FRANK_SDK_DIR}/drivers/link/link_proto.c
        ${FRANK_SDK_DIR}/drivers/link/link_session.c)
    target_include_directories(frank_link INTERFACE ${FRANK_SDK_DIR}/drivers/link/include ${FRANK_SDK_DIR}/drivers/link)
    pico_generate_pio_header(frank_link ${FRANK_SDK_DIR}/drivers/link/link_bus.pio)
    target_link_libraries(frank_link INTERFACE frank_platform hardware_dma hardware_pio hardware_clocks)
endif()

# ---- the fleet: frank-test's run-time board table (board_desc.h), generated from
#      boards/fleet/*.yaml, for firmware that finds its board at run time ----
add_library(frank_fleet INTERFACE)
target_sources(frank_fleet INTERFACE ${FRANK_SDK_DIR}/boards/gen/frank_fleet.c ${FRANK_SDK_DIR}/fleet/fleet.c)
target_include_directories(frank_fleet INTERFACE ${FRANK_SDK_DIR}/fleet/include)
