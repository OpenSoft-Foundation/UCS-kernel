OUTPUT_FORMAT(binary)
ENTRY(_start)

SECTIONS
{
    . = 0x400000;
    .text : {
        KEEP(*(.text.entry))
        *(.text .text.*)
    }
    .rodata : {
        *(.rodata .rodata.*)
    }
    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
