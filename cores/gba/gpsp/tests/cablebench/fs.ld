/* The Four Swords-like bench ROM: ROM code plus code copied to IWRAM/EWRAM at start.
 * .iwram and .ewram are linked at their RAM addresses and loaded in ROM right after .text. */
ENTRY(_start)
MEMORY
{
    rom (rx) : ORIGIN = 0x08000000, LENGTH = 32M
    iwram (rwx) : ORIGIN = 0x03001000, LENGTH = 0x6000
    ewram (rwx) : ORIGIN = 0x02010000, LENGTH = 0x10000
}
SECTIONS
{
    .text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) } > rom
    .iwram : { __iwram_start = .; *(.iwram) *(.iwram.*) __iwram_end = .; } > iwram AT> rom
    .ewram : { __ewram_start = .; *(.ewram) *(.ewram.*) __ewram_end = .; } > ewram AT> rom
    __iwram_load = LOADADDR(.iwram);
    __ewram_load = LOADADDR(.ewram);
    .data : { *(.data*) *(.bss*) *(COMMON) } > rom
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) }
}
ASSERT(SIZEOF(.data) == 0, "the cable bench ROM has no data or bss")
