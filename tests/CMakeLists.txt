# frank-sdk host tests: the pure-C parts of the SDK on the desktop.
#   cmake -S tests -B build-tests && cmake --build build-tests && ctest --test-dir build-tests
cmake_minimum_required(VERSION 3.19)
project(frank_tests C)
set(CMAKE_C_STANDARD 11)
enable_testing()
get_filename_component(FRANK_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

add_executable(video_modes_test video_modes_test.c ${FRANK_SDK_DIR}/drivers/video/frank_video_modes.c)
target_include_directories(video_modes_test PRIVATE ${FRANK_SDK_DIR}/drivers/video/include)
target_compile_options(video_modes_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME video_modes COMMAND video_modes_test)

# the PIO LUT HDMI back-end's encoder, in four builds: the full one (every row
# of the catalogue: the widest line), Z0's lanes and pairs, pico-speccy's knobs
# (no direct colour), the one-page build
function(frank_lut_test name)
    add_executable(${name} tmds_lut_test.c ${FRANK_SDK_DIR}/drivers/video/frank_video_modes.c)
    target_include_directories(${name} PRIVATE ${FRANK_SDK_DIR}/drivers/video/include ${FRANK_SDK_DIR}/drivers/video/pio)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(${name} PRIVATE ${ARGN})
    add_test(NAME ${name} COMMAND ${name})
endfunction()
frank_lut_test(tmds_lut_test FRANK_VIDEO_MAX_W=1440 FRANK_VIDEO_GRILLE=1 FRANK_VIDEO_MASK=1)
frank_lut_test(tmds_lut_test_z0 FRANK_VIDEO_HDMI_RGB_NOT_BGR=0 FRANK_VIDEO_HDMI_INVERT_PAIRS=0)
frank_lut_test(tmds_lut_test_speccy FRANK_HDMI_LUT_PAGES=5 FRANK_HDMI_LUT_DIRECT=0 FRANK_HDMI_LUT_PAIRS=1
               FRANK_VIDEO_GRILLE=1 FRANK_VIDEO_MASK=1)
frank_lut_test(tmds_lut_test_small FRANK_HDMI_LUT_PAGES=1)
# pico-amiga's setting: 4 pages of a 720-pixel picture, x1 / x2, no RGB555, the mask
frank_lut_test(tmds_lut_test_amiga FRANK_VIDEO_MAX_W=800 FRANK_HDMI_LUT_PAGES=4 FRANK_HDMI_LUT_PIC_W=720
    FRANK_HDMI_LUT_SCALES=3 FRANK_HDMI_LUT_FORMATS=7 FRANK_VIDEO_MASK=1)

# the virtual keys (drivers/input/vkeys.c): the ranges, the HID table, the queue
add_executable(vkeys_test vkeys_test.c ${FRANK_SDK_DIR}/drivers/input/vkeys.c)
target_include_directories(vkeys_test PRIVATE ${FRANK_SDK_DIR}/drivers/input/include)
target_compile_options(vkeys_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME vkeys COMMAND vkeys_test)

# a PS/2 mouse's bytes to packets (drivers/input/ps2/ps2_mouse_rx.h)
add_executable(ps2_mouse_test ps2_mouse_test.c)
target_include_directories(ps2_mouse_test PRIVATE ${FRANK_SDK_DIR}/drivers/input/ps2)
target_compile_options(ps2_mouse_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME ps2_mouse COMMAND ps2_mouse_test)

# VGA's PWM sub-samples (drivers/video/vga/vga_pwm.h, pico-speccy's test)
add_executable(vga_pwm_test vga_pwm_test.c)
target_include_directories(vga_pwm_test PRIVATE ${FRANK_SDK_DIR}/drivers/video/vga)
target_compile_options(vga_pwm_test PRIVATE -Wall -Wextra -Werror)
add_test(NAME vga_pwm COMMAND vga_pwm_test)
