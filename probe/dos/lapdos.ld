/* LAPDOS.COM: everything in one section that starts at 100h, as DOS loads it */
SECTIONS
{
    . = 0x100;
    .text : { *(.start) *(.text*) *(.rdata*) *(.data*) }
    .bss : { _bss_start = .; *(.bss*) *(COMMON) _bss_end = .; }
    /DISCARD/ : { *(.eh_frame*) *(.drectve) *(.comment) *(.debug*) *(.idata*) *(.reloc) }
}
