# One lost ACK mutes a USB device for good: listen on the other data toggle

**Symptom.** A keyboard or mouse plugged in while the firmware runs is sometimes dead: mounted, its request in flight, no report ever, no error counted. Or a hub no longer notices what is plugged in or pulled out. Another plug-in, or a power cycle, helps.

**Cause.** The RP2040/RP2350 host controller drops a packet of the wrong data toggle without a word and without the ACK the USB specification asks for. A device that did not hear the ACK of its last packet repeats that packet on the old toggle for ever; the controller drops it for ever. (A PC acknowledges it, throws it away, and the two agree again.) A device that starts on DATA1 is the same case (0F0D:00C1, a Switch-style pad clone).

**Fix.** In the driver: `hcd_rp2040_in_listen()` (`hcd_rp2040.c`), called by `usbhid_task()`. An interrupt IN endpoint silent for 200 ms listens on the other toggle for two of its polls, then goes back; what a stuck device repeats is heard there. For every interrupt endpoint, hubs' too. The console's `keys` prints "toggles put right N". A firmware that runs TinyUSB without `usbhid` calls it itself, often, from where it calls `tuh_task()`.

**To test it** without waiting for a lost ACK: flip `next_pid` and the armed buffer's DATA1 bit of the device's own endpoint (not the hub's: look at the address), type, and see the keys come back.

**Found in:** frank-arcade (UMK3 on the FRANK PGA, a keyboard on a hub, 2026-12-28); the pad: frank-sdk's earlier `hcd_rp2040_in_toggle()`, which this replaces.
