# A Logitech receiver drops off once at power-on: keep polling USB for 3 s

**Symptom.** A USB keyboard (a Logitech Unifying receiver, 046D:C534, on a hub) is dead about one start in two, until the next power-on, in a firmware that runs its main loop right after boot. The same keyboard always works where boot screens come first.

**Cause.** At power-on the receiver enumerates, sends one report and then drops off the bus and comes back: the hub reports a connection change on its port. With the main loop already running (polling tuh_task only every few milliseconds, and not at all while it starts up), TinyUSB never enumerated it again. The old device stays "mounted" at its address and its endpoints are polled, but nothing answers, so no error shows. Seen over SWD: the HID interface mounted, the endpoints armed, the event queue empty, the hub's last port status "connected, not enabled, connection change".

**Fix.** Poll the USB host without pause (tuh_task every few hundred microseconds) for 3 s after boot before the main loop starts. Faster polling inside the loop alone did not help.

**See also.** A device or a hub that stays mute with no error can also be a lost ACK: [usb-lost-ack-toggle.md](usb-lost-ack-toggle.md). The driver now recovers from that by itself; whether it was part of this case was not tested, so keep the 3 s.

**Found in:** frank-dev's player (UF2s made on the board), FRANK PGA (2026-12-08).
