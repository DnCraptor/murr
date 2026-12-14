/*
 * MURR — FRANK_VIDEO_OUT=auto: HDMI and VGA on the same eight pins, one image
 * for both (pico-speccy's and pico-amiga's scheme). frank_video.c is built
 * twice (the HDMI side as configured, the VGA side through frank_video_vga.c),
 * its public names prefixed by frank_video_rename.h, and this file is the
 * API: each call goes to the side the pins chose (frank_video_probe: a VGA
 * ladder ties the first two pins together through the monitor's load, an
 * HDMI connector does not) or the firmware did (frank_video_select_output).
 * The side that does not run is never initialised: its SRAM is its static
 * data only, and VGA's scanout takes the LUT HDMI's entry window when the
 * HDMI side is the LUT (frank_video_vga_alloc below).
 * The same list as frank_video_rename.h's: a function added to frank/video.h
 * and frank_video.c goes into both.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#include "frank/video.h"

#include <stdlib.h>

#include "frank/platform.h"
#include "pico.h"

#if !defined(FRANK_VIDEO_VGA_BASE) || !FRANK_VIDEO_AUTO
#error "frank_video_auto.c: FRANK_VIDEO_OUT=auto, on a board with video.vga"
#endif

/* the two sides */
void fvh_frank_video_init(void);
void fvv_frank_video_init(void);
void fvh_frank_video_set_row_callback(frank_video_row_fn fn);
void fvv_frank_video_set_row_callback(frank_video_row_fn fn);
bool fvh_frank_video_set_mode(int w, int h);
bool fvv_frank_video_set_mode(int w, int h);
int fvh_frank_video_width(void);
int fvv_frank_video_width(void);
int fvh_frank_video_height(void);
int fvv_frank_video_height(void);
void fvh_frank_video_set_framebuffer(const uint8_t *fb);
void fvv_frank_video_set_framebuffer(const uint8_t *fb);
void fvh_frank_video_set_vsync_callback(void (*fn)(void));
void fvv_frank_video_set_vsync_callback(void (*fn)(void));
void fvh_frank_video_set_palette(const uint8_t *rgb, int stride);
void fvv_frank_video_set_palette(const uint8_t *rgb, int stride);
void fvh_frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride);
void fvv_frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride);
void fvh_frank_video_set_dvi(bool dvi);
void fvv_frank_video_set_dvi(bool dvi);
void fvh_frank_video_force_dvi(void);
void fvv_frank_video_force_dvi(void);
bool fvh_frank_video_dvi_forced(void);
bool fvv_frank_video_dvi_forced(void);
void fvh_frank_video_start(void);
void fvv_frank_video_start(void);
void fvh_frank_video_set_composite_pal(bool pal);
void fvv_frank_video_set_composite_pal(bool pal);
uint32_t fvh_frank_video_frame_count(void);
uint32_t fvv_frank_video_frame_count(void);
const char *fvh_frank_video_backend(void);
const char *fvv_frank_video_backend(void);
int fvh_frank_video_vb(void);
int fvv_frank_video_vb(void);
bool fvh_frank_hdmi_audio_rate(uint32_t hz);
bool fvv_frank_hdmi_audio_rate(uint32_t hz);
bool fvh_frank_video_select_mode(int m);
bool fvv_frank_video_select_mode(int m);
bool fvh_frank_video_set_timing(const frank_timing_t *t);
bool fvv_frank_video_set_timing(const frank_timing_t *t);
int fvh_frank_video_mode(void);
int fvv_frank_video_mode(void);
const frank_timing_t *fvh_frank_video_cur_timing(void);
const frank_timing_t *fvv_frank_video_cur_timing(void);
void fvh_frank_video_fit_frame(uint32_t frame_ns);
void fvv_frank_video_fit_frame(uint32_t frame_ns);
void fvh_frank_video_set_aspect_16_9(bool wide);
void fvv_frank_video_set_aspect_16_9(bool wide);
void fvh_frank_video_set_window(const frank_window_t *w);
void fvv_frank_video_set_window(const frank_window_t *w);
const frank_window_t *fvh_frank_video_cur_window(void);
const frank_window_t *fvv_frank_video_cur_window(void);
uint32_t fvh_frank_video_formats(void);
uint32_t fvv_frank_video_formats(void);
bool fvh_frank_video_set_line_callback(frank_video_line_fn fn);
bool fvv_frank_video_set_line_callback(frank_video_line_fn fn);
bool fvh_frank_video_set_vga_colour(int mode);
bool fvv_frank_video_set_vga_colour(int mode);
int fvh_frank_video_vga_colour(void);
int fvv_frank_video_vga_colour(void);
void fvh_frank_video_set_vga_pwm_phase(int n);
void fvv_frank_video_set_vga_pwm_phase(int n);
uint32_t fvh_frank_video_lines(void);
uint32_t fvv_frank_video_lines(void);
uint32_t fvh_frank_video_frame_lines(void);
uint32_t fvv_frank_video_frame_lines(void);
uint32_t fvh_frank_video_late_lines(void);
uint32_t fvv_frank_video_late_lines(void);
uint32_t fvh_frank_video_stalled_lines(void);
uint32_t fvv_frank_video_stalled_lines(void);
uint32_t fvh_frank_video_build_us(void);
uint32_t fvv_frank_video_build_us(void);
bool fvh_frank_video_pump(void);
bool fvv_frank_video_pump(void);
bool fvh_frank_video_set_colour_snap(bool on);
bool fvv_frank_video_set_colour_snap(bool on);
void *fvh_frank_video_spare(uint32_t size);
void *fvv_frank_video_spare(uint32_t size);
void fvh_frank_video_tft_brightness(int level);
void fvv_frank_video_tft_brightness(int level);
void fvh_frank_video_tft_panel(uint8_t madctl, bool invert);
void fvv_frank_video_tft_panel(uint8_t madctl, bool invert);
void fvh_frank_video_set_clock_drive(bool soft);
void fvv_frank_video_set_clock_drive(bool soft);
bool fvh_frank_video_set_crt(int mode, int strength);
bool fvv_frank_video_set_crt(int mode, int strength);
void __attribute__((noreturn)) fvh_frank_video_run(void (*idle)(void));
void __attribute__((noreturn)) fvv_frank_video_run(void (*idle)(void));

extern int testPins(uint32_t pin0, uint32_t pin1);

static volatile int8_t chosen = -1;   /* FRANK_VIDEO_OUTPUT_*; -1 until probed or selected */
static bool inited;

/* the pins' verdict (pico-speccy's graphics_init, pico-amiga's video_select):
 * a strict board (video.vga.probe: strict) takes VGA only on 0x1F (the two
 * pins tied through the ladder both ways), the others on 0 too. Once the
 * output runs, its answer: the probe drives the pins. */
int frank_video_probe(void) {
    if (inited) return chosen;
    const int code = testPins(FRANK_VIDEO_VGA_BASE, FRANK_VIDEO_VGA_BASE + 1);
#if FRANK_VIDEO_VGA_PROBE_STRICT
    const bool v = code == 0x1F;
#else
    const bool v = code == 0 || code == 0x1F;
#endif
    return v ? FRANK_VIDEO_OUTPUT_VGA : FRANK_VIDEO_OUTPUT_HDMI;
}

static bool is_vga(void) {
    if (chosen < 0) chosen = (int8_t)frank_video_probe();
    return chosen == FRANK_VIDEO_OUTPUT_VGA;
}

int frank_video_output(void) { return is_vga() ? FRANK_VIDEO_OUTPUT_VGA : FRANK_VIDEO_OUTPUT_HDMI; }

bool frank_video_select_output(int output) {
    if (output != FRANK_VIDEO_OUTPUT_HDMI && output != FRANK_VIDEO_OUTPUT_VGA) return false;
    if (inited) return output == chosen;
    chosen = (int8_t)output;
    return true;
}

/* vga_scan's memory: the LUT HDMI's entry window first (idle while VGA has
 * the pins; NULL from the other HDMI back-ends), else the heap's SRAM */
void *frank_video_vga_alloc(uint32_t size) {
    void *p = fvh_frank_video_spare(size);
    return p ? p : frank_sram_malloc(size);
}

void frank_video_init(void) {
    const bool v = is_vga();
    inited = true;
    if (v) fvv_frank_video_init();
    else fvh_frank_video_init();
}

void __attribute__((noreturn)) __not_in_flash_func(frank_video_run)(void (*idle)(void)) {
    if (chosen == FRANK_VIDEO_OUTPUT_VGA) fvv_frank_video_run(idle);
    fvh_frank_video_run(idle);
}

/* the VGA side's spare would be its own scanout's: none to lend */
void *frank_video_spare(uint32_t size) { return chosen == FRANK_VIDEO_OUTPUT_VGA ? NULL : fvh_frank_video_spare(size); }

/* the rest straight to the side (the line-rate ones in SRAM) */
void frank_video_set_row_callback(frank_video_row_fn fn) {
    if (is_vga()) fvv_frank_video_set_row_callback(fn);
    else fvh_frank_video_set_row_callback(fn);
}
bool frank_video_set_mode(int w, int h) { return is_vga() ? fvv_frank_video_set_mode(w, h) : fvh_frank_video_set_mode(w, h); }
int frank_video_width(void) { return is_vga() ? fvv_frank_video_width() : fvh_frank_video_width(); }
int frank_video_height(void) { return is_vga() ? fvv_frank_video_height() : fvh_frank_video_height(); }
void frank_video_set_framebuffer(const uint8_t *fb) {
    if (is_vga()) fvv_frank_video_set_framebuffer(fb);
    else fvh_frank_video_set_framebuffer(fb);
}
void frank_video_set_vsync_callback(void (*fn)(void)) {
    if (is_vga()) fvv_frank_video_set_vsync_callback(fn);
    else fvh_frank_video_set_vsync_callback(fn);
}
void frank_video_set_palette(const uint8_t *rgb, int stride) {
    if (is_vga()) fvv_frank_video_set_palette(rgb, stride);
    else fvh_frank_video_set_palette(rgb, stride);
}
void frank_video_set_pairs(const uint8_t *rgb_a, const uint8_t *rgb_b, int stride) {
    if (is_vga()) fvv_frank_video_set_pairs(rgb_a, rgb_b, stride);
    else fvh_frank_video_set_pairs(rgb_a, rgb_b, stride);
}
void frank_video_set_dvi(bool dvi) {
    if (is_vga()) fvv_frank_video_set_dvi(dvi);
    else fvh_frank_video_set_dvi(dvi);
}
void frank_video_force_dvi(void) {
    if (is_vga()) fvv_frank_video_force_dvi();
    else fvh_frank_video_force_dvi();
}
bool frank_video_dvi_forced(void) { return is_vga() ? fvv_frank_video_dvi_forced() : fvh_frank_video_dvi_forced(); }
bool frank_video_set_crt(int mode, int strength) { return is_vga() ? fvv_frank_video_set_crt(mode, strength) : fvh_frank_video_set_crt(mode, strength); }
void frank_video_start(void) {
    if (is_vga()) fvv_frank_video_start();
    else fvh_frank_video_start();
}
void frank_video_set_composite_pal(bool pal) {
    if (is_vga()) fvv_frank_video_set_composite_pal(pal);
    else fvh_frank_video_set_composite_pal(pal);
}
uint32_t frank_video_frame_count(void) { return is_vga() ? fvv_frank_video_frame_count() : fvh_frank_video_frame_count(); }
const char *frank_video_backend(void) { return is_vga() ? fvv_frank_video_backend() : fvh_frank_video_backend(); }
int frank_video_vb(void) { return is_vga() ? fvv_frank_video_vb() : fvh_frank_video_vb(); }
bool frank_hdmi_audio_rate(uint32_t hz) { return is_vga() ? fvv_frank_hdmi_audio_rate(hz) : fvh_frank_hdmi_audio_rate(hz); }
bool frank_video_select_mode(int m) { return is_vga() ? fvv_frank_video_select_mode(m) : fvh_frank_video_select_mode(m); }
bool frank_video_set_timing(const frank_timing_t *t) { return is_vga() ? fvv_frank_video_set_timing(t) : fvh_frank_video_set_timing(t); }
int frank_video_mode(void) { return is_vga() ? fvv_frank_video_mode() : fvh_frank_video_mode(); }
const frank_timing_t *frank_video_cur_timing(void) { return is_vga() ? fvv_frank_video_cur_timing() : fvh_frank_video_cur_timing(); }
void frank_video_fit_frame(uint32_t frame_ns) {
    if (is_vga()) fvv_frank_video_fit_frame(frame_ns);
    else fvh_frank_video_fit_frame(frame_ns);
}
void frank_video_set_aspect_16_9(bool wide) {
    if (is_vga()) fvv_frank_video_set_aspect_16_9(wide);
    else fvh_frank_video_set_aspect_16_9(wide);
}
void frank_video_set_window(const frank_window_t *w) {
    if (is_vga()) fvv_frank_video_set_window(w);
    else fvh_frank_video_set_window(w);
}
const frank_window_t *frank_video_cur_window(void) { return is_vga() ? fvv_frank_video_cur_window() : fvh_frank_video_cur_window(); }
uint32_t frank_video_formats(void) { return is_vga() ? fvv_frank_video_formats() : fvh_frank_video_formats(); }
bool frank_video_set_line_callback(frank_video_line_fn fn) { return is_vga() ? fvv_frank_video_set_line_callback(fn) : fvh_frank_video_set_line_callback(fn); }
bool frank_video_set_vga_colour(int mode) { return is_vga() ? fvv_frank_video_set_vga_colour(mode) : fvh_frank_video_set_vga_colour(mode); }
int frank_video_vga_colour(void) { return is_vga() ? fvv_frank_video_vga_colour() : fvh_frank_video_vga_colour(); }
void frank_video_set_vga_pwm_phase(int n) {
    if (is_vga()) fvv_frank_video_set_vga_pwm_phase(n);
    else fvh_frank_video_set_vga_pwm_phase(n);
}
uint32_t __not_in_flash_func(frank_video_lines)(void) { return chosen == FRANK_VIDEO_OUTPUT_VGA ? fvv_frank_video_lines() : fvh_frank_video_lines(); }
uint32_t __not_in_flash_func(frank_video_frame_lines)(void) { return chosen == FRANK_VIDEO_OUTPUT_VGA ? fvv_frank_video_frame_lines() : fvh_frank_video_frame_lines(); }
uint32_t frank_video_late_lines(void) { return is_vga() ? fvv_frank_video_late_lines() : fvh_frank_video_late_lines(); }
uint32_t frank_video_stalled_lines(void) { return is_vga() ? fvv_frank_video_stalled_lines() : fvh_frank_video_stalled_lines(); }
uint32_t frank_video_build_us(void) { return is_vga() ? fvv_frank_video_build_us() : fvh_frank_video_build_us(); }
bool __not_in_flash_func(frank_video_pump)(void) { return chosen == FRANK_VIDEO_OUTPUT_VGA ? fvv_frank_video_pump() : fvh_frank_video_pump(); }
bool frank_video_set_colour_snap(bool on) { return is_vga() ? fvv_frank_video_set_colour_snap(on) : fvh_frank_video_set_colour_snap(on); }
void frank_video_tft_brightness(int level) {
    if (is_vga()) fvv_frank_video_tft_brightness(level);
    else fvh_frank_video_tft_brightness(level);
}
void frank_video_tft_panel(uint8_t madctl, bool invert) {
    if (is_vga()) fvv_frank_video_tft_panel(madctl, invert);
    else fvh_frank_video_tft_panel(madctl, invert);
}
void frank_video_set_clock_drive(bool soft) {
    if (is_vga()) fvv_frank_video_set_clock_drive(soft);
    else fvh_frank_video_set_clock_drive(soft);
}
