# A line callback has one line's time, in the worst picture, not in the usual one

**Symptom.** The HDMI signal goes when a menu opens over some scenes and comes back when it closes; over others all is well. `video` counts late IRQs by the hundred thousand and resyncs.

**Cause.** The line callback (`frank_video_set_line_callback`) runs in the line's own interrupt. Its slowest line must fit one line period less the driver's part: 27.8 us at 800x600, 54.7 Hz. A scaler that skipped repeated pixels took 18 us over a plain backdrop and 27-28 us over a detailed one; from there every line is late, the driver resyncs, and the monitor lets go.

**Fix.** Give a line a cost that does not depend on the picture, or a time limit: frank-arcade's 640x480 to 800x600 menu scaler (`src/platform/video.c`) builds each row at a fixed cost and stops the optional blend after 7 us. Test with noise in the frame buffer, not with the menu you have, and look at "late IRQs" and "line IRQ ... at most" in `video`.

**Also there.** Two pixels written at once at an odd pixel: a plain `uint32_t` store may become STRD, which faults on an address that is not a multiple of 4 (core 1 stops: no picture). Store through a packed type.

**Found in:** frank-arcade (UMK3, 2026-12-28).
