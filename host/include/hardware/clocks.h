#pragma once
/* the PC build's clocks: clk_sys at the boards' common 252 MHz (the catalogue's
 * "what this clock allows" in examples/video) */
#include <stdint.h>
enum clock_index { clk_sys };
static inline uint32_t clock_get_hz(enum clock_index c) { (void)c; return 252000000u; }
