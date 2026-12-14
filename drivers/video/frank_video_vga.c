/*
 * MURR — FRANK_VIDEO_OUT=auto: the VGA side, frank_video.c built again as a
 * vga_scan build (pio or hstx_pwm, by FRANK_VIDEO_AUTO_VGA_HSTX_PWM), its
 * names prefixed fvv_ (frank_video_rename.h); frank_video_auto.c is the API.
 * The board's HDMI defines stay, but the VGA branch of frank_video.c's chain
 * comes first and the HDMI audio ring is the HDMI side's alone.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: MIT
 */
#define FRANK_VIDEO_SIDE fvv_
#define FRANK_VIDEO_AUTO_VGA 1
#define FRANK_VIDEO_OUT_VGA 1
#define FRANK_VIDEO_VGA_SCAN 1
#if FRANK_VIDEO_AUTO_VGA_HSTX_PWM
#define FRANK_VIDEO_VGA_HSTX_PWM 1
#endif
#undef FRANK_VIDEO_DVI
#include "frank_video.c"
