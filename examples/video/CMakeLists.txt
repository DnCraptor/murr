# frank-sdk example: video. Build: cmake -B build -DFRANK_BOARD=M2 && cmake --build build
cmake_minimum_required(VERSION 3.19)

set(FRANK_BOARD "M2" CACHE STRING "Board")
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/board.cmake)
include(${FRANK_SDK_DIR}/pico_sdk_import.cmake)

project(video C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

add_subdirectory(${FRANK_SDK_DIR} frank-sdk)

add_executable(video main.c)
target_link_libraries(video frank_video)
# The software composite encoder needs more CPU time on RP2040 than
# the other video backends. Only this UAT example uses the higher clock.
if(FRANK_BOARD_MCU STREQUAL "rp2040" AND FRANK_VIDEO_OUT STREQUAL "composite")
    set(FRANK_TEST_COMPOSITE_CPU_MHZ 396 CACHE STRING "RP2040 composite UAT CPU frequency (MHz)")
    target_compile_definitions(video PRIVATE FRANK_CPU_MHZ=${FRANK_TEST_COMPOSITE_CPU_MHZ})
endif()
option(FRANK_TEST_COMPOSITE_PAL "Test the composite output in PAL instead of NTSC" OFF)
if(FRANK_TEST_COMPOSITE_PAL)
    if(NOT FRANK_VIDEO_OUT STREQUAL "composite")
        message(FATAL_ERROR "FRANK_TEST_COMPOSITE_PAL requires FRANK_VIDEO_OUT=composite")
    endif()
    target_compile_definitions(video PRIVATE FRANK_TEST_COMPOSITE_PAL=1)
endif()
# the bench's test card runs every row of the catalogue, the 1980-px line of
# 1280x720 at 378 included (12 bytes of SRAM a pixel: 23 KB of line buffers)
target_compile_definitions(video PRIVATE FRANK_VIDEO_MAX_W=1980 FRANK_VIDEO_GRILLE=1)   # ~C grille~
frank_firmware(video)
