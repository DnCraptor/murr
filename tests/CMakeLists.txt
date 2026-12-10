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
