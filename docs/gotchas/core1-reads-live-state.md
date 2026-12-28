# What core 1 draws from must be a copy: the machine is in its next frame already

**Symptom.** The screen flashes one bright colour for one frame, now and then, mostly at a change of scene. No simulator shows it.

**Cause.** Core 0 hands a picture over and goes on with the next frame; core 1 comes to it later and reads the palette the machine is writing now. A game that loads an arena's colours and blacks them out again before its frame ends (UMK3, before ROUND 1) is caught between the two: an empty page in the arena's sky colour.

**Fix.** Copy what the picture depends on (the palettes changed, the scroll, the page) when it is handed over, and let core 1 read only the copy.

**To test it** on the computer, let the drawing take the picture late on purpose, in the middle of the next frame, and compare each picture with the one drawn in time (frank-arcade: `tools/host.sh umk3 -DWOLF_LATE -DWOLF_CHECK`).

**Found in:** frank-arcade (UMK3, 2026-12-28).
