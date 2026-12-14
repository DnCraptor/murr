/* frank-sdk: frank_ram_first.ld, the SDK's default: output sections at ORIGIN(RAM),
 * before .ram_vector_table (ORIGIN(RAM) is 64 KB-aligned). A firmware's own copy, in the
 * directory it gives frank_linker_fragments(), replaces it (and should keep the section
 * below if it links the LUT HDMI back-end).
 * SPDX-License-Identifier: MIT */
    /* The LUT HDMI back-end's entry window (drivers/video/pio/hdmi_lut.c): its PIO
     * address converter makes window | entry << 4 from the window's top 16 bits, so
     * the window must sit inside one 64 KB block. First in RAM, where that costs
     * nothing; NOLOAD and outside crt0's .bss range (the driver fills it). The vector
     * table after it gets its own 512-byte alignment. Empty on any other back-end. */
    .frank_video_lut (NOLOAD) : {
        . = ALIGN(65536);
        KEEP(*(.bss.frank_video_lut))
        . = ALIGN(512);
    } > RAM
