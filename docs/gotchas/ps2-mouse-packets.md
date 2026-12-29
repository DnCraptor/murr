# A PS/2 mouse button lets go while it is held, or stays held for good

**Symptom.** Nothing can be dragged with a PS/2 mouse: a held button is released after 150 ms. In an older build, or another driver: a button that nobody holds stays pressed, and the pointer jumps.

**Cause.** The second one came first. A PS/2 packet is 3 bytes, 4 with a wheel, without a mark where it begins. ps2.c dropped a byte with a parity error, and all bytes after it shifted by one: a movement was read as the buttons. The 150 ms were a cure for that symptom, and they release every button held longer.

**Fix.** Keep in step instead of guessing (`ps2_mouse_rx.h`, `tests/ps2_mouse_test.c`): a damaged byte still takes its place in the packet, and only that packet is thrown away; after 20 ms of silence the next byte is a packet's first; what cannot be a packet is read again from its second byte. The packets are put together in the interrupt handler, so a main loop busy for a second loses nothing. A packet whose movement overflowed still tells the buttons.

**Found in:** pico-pxa (windows dragged with the mouse).
