# frank-sdk — pick the board. Include BEFORE pico_sdk_import.cmake:
#
#   set(FRANK_BOARD M2 CACHE STRING "Board")      # or -DFRANK_BOARD=NA
#   include(frank-sdk/cmake/board.cmake)
#   include(frank-sdk/pico_sdk_import.cmake)
#   project(myfw C CXX ASM)
#   pico_sdk_init()
#   add_subdirectory(frank-sdk)
#   add_executable(myfw main.c)
#   frank_firmware(myfw)
#
# The board's facts come from boards/gen/boards.json (tools/gen_boards.py),
# the same data the C headers are generated from.
#
# Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.19)   # string(JSON)

get_filename_component(FRANK_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(READ "${FRANK_SDK_DIR}/boards/gen/boards.json" _frank_boards)
string(JSON _n LENGTH "${_frank_boards}")
set(FRANK_BOARDS "")
math(EXPR _last "${_n} - 1")
foreach(_i RANGE ${_last})
    string(JSON _id MEMBER "${_frank_boards}" ${_i})
    list(APPEND FRANK_BOARDS ${_id})
endforeach()

if(NOT DEFINED FRANK_BOARD OR FRANK_BOARD STREQUAL "")
    message(FATAL_ERROR "frank-sdk: set FRANK_BOARD to one of: ${FRANK_BOARDS}")
endif()
string(TOUPPER "${FRANK_BOARD}" FRANK_BOARD)
# FRANK Next rev A was NX before rev B (NB) came
if(FRANK_BOARD STREQUAL "NX")
    message(WARNING "frank-sdk: FRANK_BOARD=NX is NA now (FRANK Next rev A); rev B is NB")
    set(FRANK_BOARD NA CACHE STRING "Board" FORCE)
endif()
if(NOT FRANK_BOARD IN_LIST FRANK_BOARDS)
    message(FATAL_ERROR "frank-sdk: FRANK_BOARD=${FRANK_BOARD} is not one of: ${FRANK_BOARDS}")
endif()
set_property(CACHE FRANK_BOARD PROPERTY STRINGS ${FRANK_BOARDS})

# what CMake needs to know of the board
macro(_frank_board_get var)
    string(JSON ${var} ERROR_VARIABLE _err GET "${_frank_boards}" ${FRANK_BOARD} ${ARGN})
    if(_err)
        set(${var} "")
    endif()
endmacro()
_frank_board_get(FRANK_BOARD_NAME name)
_frank_board_get(FRANK_BOARD_STATUS status)
_frank_board_get(FRANK_BOARD_STATUS_NOTE status_note)
option(FRANK_ALLOW_UNSTABLE "Build for a board marked unstable (boards/*.yaml status)" OFF)
if(FRANK_BOARD_STATUS STREQUAL "unstable")
    if(NOT FRANK_ALLOW_UNSTABLE)
        message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} (${FRANK_BOARD_NAME}) is unstable: ${FRANK_BOARD_STATUS_NOTE}. "
                            "No firmware is built for it; -DFRANK_ALLOW_UNSTABLE=ON to build anyway")
    endif()
    message(WARNING "frank-sdk: ${FRANK_BOARD} (${FRANK_BOARD_NAME}) is unstable: ${FRANK_BOARD_STATUS_NOTE}")
endif()
_frank_board_get(FRANK_BOARD_MCU mcu)
_frank_board_get(FRANK_BOARD_ROLE role)
_frank_board_get(FRANK_BOARD_CONSOLE_DEFAULT console default)
_frank_board_get(FRANK_BOARD_VIDEO_BACKEND video hdmi backend)
_frank_board_get(FRANK_BOARD_VGA_BASE video vga base)
_frank_board_get(FRANK_BOARD_COMPOSITE_BASE video composite base)
_frank_board_get(FRANK_BOARD_TFT_CS video tft cs)
_frank_board_get(FRANK_BOARD_SD_MODE sd mode)
_frank_board_get(FRANK_BOARD_SD_SPI_FALLBACK_DAT3 sd_spi_fallback dat3)
_frank_board_get(FRANK_BOARD_USB_NATIVE usb native)
_frank_board_get(FRANK_BOARD_PAIR pair)

set(FRANK_CONSOLE "${FRANK_BOARD_CONSOLE_DEFAULT}" CACHE STRING "Console: usb (CDC on the native port), uart or none")
set_property(CACHE FRANK_CONSOLE PROPERTY STRINGS usb uart none)
_frank_board_get(_rt runtime)
if(_rt STREQUAL "ON" OR _rt STREQUAL "true" OR _rt STREQUAL "1")
    set(_rt_default ON)
else()
    set(_rt_default OFF)
endif()
option(FRANK_RUNTIME_BOARD "The firmware finds its board at run time: nothing board-specific at boot" ${_rt_default})
if(FRANK_BOARD_MCU STREQUAL "rp2040" AND FRANK_RUNTIME_BOARD)
    message(FATAL_ERROR "frank-sdk: runtime board detection is not available on RP2040")
endif()

_frank_board_get(FRANK_BOARD_PIO_USB_DP usb pio_usb_dp)
_frank_board_get(FRANK_BOARD_PIO_PIO_USB pio pio_usb)
_frank_board_get(_ps2 ps2 kbd_clk)
_frank_board_get(_nes nespad clk)
set(FRANK_BOARD_HAS_PS2 OFF)
set(FRANK_BOARD_HAS_NESPAD OFF)
if(NOT _ps2 STREQUAL "")
    set(FRANK_BOARD_HAS_PS2 ON)
endif()
if(NOT _nes STREQUAL "")
    set(FRANK_BOARD_HAS_NESPAD ON)
endif()

# The USB host for frank_input: native (the board's USB port), pio (PIO-USB on
# usb.pio_usb_dp), both (pico-speccy's ZERO2: native and PIO-USB at once), or
# none. The native port cannot be the host and the CDC console at once: with
# the USB console the default is PIO-USB where the board has it, else none;
# without it, both ports where the board has both, else the native port with
# the UART console.
if(FRANK_BOARD_MCU STREQUAL "rp2040")
    # RP2040: PIO-USB is experimental, explicitly selected by
    # -DFRANK_USB_HOST=pio. Never take the NES pins/PIO from a default build.
    if(FRANK_BOARD_USB_NATIVE STREQUAL "host" AND FRANK_CONSOLE STREQUAL "uart")
        set(_host_default native)
    else()
        set(_host_default none)
    endif()
elseif(FRANK_BOARD_PIO_USB_DP AND FRANK_BOARD_USB_NATIVE STREQUAL "host" AND NOT FRANK_CONSOLE STREQUAL "usb")
    set(_host_default both)
elseif(FRANK_BOARD_PIO_USB_DP AND (FRANK_CONSOLE STREQUAL "usb" OR NOT FRANK_BOARD_USB_NATIVE STREQUAL "host"))
    set(_host_default pio)
elseif(FRANK_BOARD_USB_NATIVE STREQUAL "host" AND FRANK_CONSOLE STREQUAL "uart")
    set(_host_default native)
else()
    set(_host_default none)
endif()
set(FRANK_USB_HOST "${_host_default}" CACHE STRING "USB host: native, pio, both or none")
set_property(CACHE FRANK_USB_HOST PROPERTY STRINGS native pio both none)
if(FRANK_BOARD_MCU STREQUAL "rp2040")
    if(FRANK_USB_HOST STREQUAL "both")
        message(FATAL_ERROR "frank-sdk: RP2040 dual USB host (both) is not supported")
    endif()
    if(FRANK_USB_HOST STREQUAL "pio" AND NOT FRANK_BOARD STREQUAL "Z0P1")
        message(FATAL_ERROR "frank-sdk: RP2040 PIO-USB is an opt-in for Z0P1 only")
    endif()
endif()
if((FRANK_USB_HOST STREQUAL "native" OR FRANK_USB_HOST STREQUAL "both") AND FRANK_CONSOLE STREQUAL "usb")
    message(FATAL_ERROR "frank-sdk: the native USB port cannot be the host and the console: FRANK_CONSOLE=uart or none, or FRANK_USB_HOST=pio")
endif()
if(FRANK_USB_HOST STREQUAL "both" AND NOT FRANK_BOARD_USB_NATIVE STREQUAL "host")
    message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD}'s native USB port is not a host (boards/*.yaml usb.native)")
endif()
# PIO-USB takes a whole PIO: where the board gives it PS/2's instance
# (boards/z0.yaml: "pio_usb: 1, only when PS/2 is compiled out"), a PIO-USB
# build has no PS/2 (frank-test's FRANK_NO_PS2). With both, PIO-USB found no
# room and no USB keyboard worked (frank-idtech1 on the Waveshare PiZero).
_frank_board_get(_pio_ps2 pio ps2)
if((FRANK_USB_HOST STREQUAL "pio" OR FRANK_USB_HOST STREQUAL "both") AND FRANK_BOARD_HAS_PS2 AND NOT _pio_ps2 STREQUAL "" AND _pio_ps2 STREQUAL FRANK_BOARD_PIO_PIO_USB)
    set(FRANK_BOARD_HAS_PS2 OFF)
    set(FRANK_NO_PS2 ON)
    message(STATUS "frank-sdk: PIO-USB takes PIO${_pio_ps2}, PS/2's: no PS/2 in this build")
endif()
if((FRANK_USB_HOST STREQUAL "pio" OR FRANK_USB_HOST STREQUAL "both") AND NOT FRANK_BOARD_PIO_USB_DP)
    message(FATAL_ERROR "frank-sdk: ${FRANK_BOARD} has no PIO-USB pins (boards/*.yaml usb.pio_usb_dp)")
endif()
if(FRANK_BOARD_MCU STREQUAL "rp2040" AND FRANK_USB_HOST STREQUAL "pio")
    # Z0P1: GPIO6/7 are NES DATA1/2 and PIO0 has all 32 instructions
    # occupied by the USB TX, RX and EOP programs. No NES or I2S alongside it.
    set(FRANK_BOARD_HAS_NESPAD OFF)
    set(FRANK_NO_NESPAD ON)
    set(FRANK_NO_I2S ON)
    message(STATUS "frank-sdk: experimental RP2040 PIO-USB: no NES or I2S with the USB host")
endif()
if(FRANK_USB_HOST STREQUAL "pio")
    # Pico-PIO-USB (sekigon-gonnoc, MIT): TinyUSB's rp2040 family script picks it
    # up from here at pico_sdk_init() and makes tinyusb_pico_pio_usb (frank-dos).
    # Not with both: hcd_pio_usb.c is then only built by usb_hcd_pio_wrap.c.
    set(PICO_PIO_USB_PATH ${FRANK_SDK_DIR}/drivers/input/pio_usb)
endif()
# TinyUSB 0.21 with pico-speccy's patches (drivers/input/tinyusb/VENDORED.md),
# not the SDK's 0.18: both ports as hosts need its usbh.c
set(PICO_TINYUSB_PATH ${FRANK_SDK_DIR}/drivers/input/tinyusb)
if(FRANK_USB_HOST STREQUAL "both")
    set(CFG_TUH_RPI_PIO_USB 1)
endif()

string(TOLOWER "${FRANK_BOARD}" _bl)
if(FRANK_BOARD_MCU STREQUAL "rp2040")
    set(_frank_platform rp2040)
elseif(FRANK_BOARD_MCU MATCHES "^rp2350[ab]$")
    set(_frank_platform rp2350)
else()
    message(FATAL_ERROR "frank-sdk: unsupported MCU ${FRANK_BOARD_MCU} on ${FRANK_BOARD}")
endif()
set(PICO_PLATFORM "${_frank_platform}" CACHE STRING "" FORCE)
set(PICO_BOARD "frank_${_bl}" CACHE STRING "Pico board type" FORCE)
set(PICO_BOARD_HEADER_DIRS "${FRANK_SDK_DIR}/boards/gen" CACHE PATH "" FORCE)

message(STATUS "frank-sdk: board ${FRANK_BOARD} (${FRANK_BOARD_NAME}), ${FRANK_BOARD_MCU}, console ${FRANK_CONSOLE}, USB host ${FRANK_USB_HOST}")
