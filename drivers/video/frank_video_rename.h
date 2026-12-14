/*
 * MURR — FRANK_VIDEO_OUT=auto: frank_video.c is built twice, the HDMI side
 * and the VGA side (frank_video_vga.c), and frank_video_auto.c is the API.
 * Included first by each copy: its public names get the side's prefix
 * (FRANK_VIDEO_SIDE: fvh_ or fvv_), so that frank/video.h declares, and the
 * copy defines, fvh_frank_video_init and the rest. Not renamed: the
 * catalogue (frank_video_modes.c, built once) and the HDMI audio ring's
 * functions (the HDMI copy owns the ring, the VGA copy has none).
 * The same list as frank_video_auto.c's: a function added to frank/video.h
 * and frank_video.c goes into both.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#pragma once

#define FV_CAT2(a, b) a##b
#define FV_CAT(a, b)  FV_CAT2(a, b)
#define FV_NAME(n)    FV_CAT(FRANK_VIDEO_SIDE, n)

#define frank_video_init FV_NAME(frank_video_init)
#define frank_video_set_row_callback FV_NAME(frank_video_set_row_callback)
#define frank_video_set_mode FV_NAME(frank_video_set_mode)
#define frank_video_width FV_NAME(frank_video_width)
#define frank_video_height FV_NAME(frank_video_height)
#define frank_video_set_framebuffer FV_NAME(frank_video_set_framebuffer)
#define frank_video_set_vsync_callback FV_NAME(frank_video_set_vsync_callback)
#define frank_video_set_palette FV_NAME(frank_video_set_palette)
#define frank_video_set_pairs FV_NAME(frank_video_set_pairs)
#define frank_video_set_dvi FV_NAME(frank_video_set_dvi)
#define frank_video_force_dvi FV_NAME(frank_video_force_dvi)
#define frank_video_dvi_forced FV_NAME(frank_video_dvi_forced)
#define frank_video_set_crt FV_NAME(frank_video_set_crt)
#define frank_video_start FV_NAME(frank_video_start)
#define frank_video_set_composite_pal FV_NAME(frank_video_set_composite_pal)
#define frank_video_frame_count FV_NAME(frank_video_frame_count)
#define frank_video_backend FV_NAME(frank_video_backend)
#define frank_video_vb FV_NAME(frank_video_vb)
#define frank_hdmi_audio_rate FV_NAME(frank_hdmi_audio_rate)
#define frank_video_select_mode FV_NAME(frank_video_select_mode)
#define frank_video_set_timing FV_NAME(frank_video_set_timing)
#define frank_video_mode FV_NAME(frank_video_mode)
#define frank_video_cur_timing FV_NAME(frank_video_cur_timing)
#define frank_video_fit_frame FV_NAME(frank_video_fit_frame)
#define frank_video_set_aspect_16_9 FV_NAME(frank_video_set_aspect_16_9)
#define frank_video_set_window FV_NAME(frank_video_set_window)
#define frank_video_cur_window FV_NAME(frank_video_cur_window)
#define frank_video_formats FV_NAME(frank_video_formats)
#define frank_video_set_line_callback FV_NAME(frank_video_set_line_callback)
#define frank_video_set_vga_colour FV_NAME(frank_video_set_vga_colour)
#define frank_video_vga_colour FV_NAME(frank_video_vga_colour)
#define frank_video_set_vga_pwm_phase FV_NAME(frank_video_set_vga_pwm_phase)
#define frank_video_lines FV_NAME(frank_video_lines)
#define frank_video_frame_lines FV_NAME(frank_video_frame_lines)
#define frank_video_late_lines FV_NAME(frank_video_late_lines)
#define frank_video_stalled_lines FV_NAME(frank_video_stalled_lines)
#define frank_video_build_us FV_NAME(frank_video_build_us)
#define frank_video_pump FV_NAME(frank_video_pump)
#define frank_video_set_colour_snap FV_NAME(frank_video_set_colour_snap)
#define frank_video_spare FV_NAME(frank_video_spare)
#define frank_video_tft_brightness FV_NAME(frank_video_tft_brightness)
#define frank_video_tft_panel FV_NAME(frank_video_tft_panel)
#define frank_video_set_clock_drive FV_NAME(frank_video_set_clock_drive)
#define frank_video_run FV_NAME(frank_video_run)
#define frank_video_output FV_NAME(frank_video_output)
#define frank_video_probe FV_NAME(frank_video_probe)
#define frank_video_select_output FV_NAME(frank_video_select_output)
