ENTRY(reset)
MEMORY {
    FLASH (rx) : ORIGIN = 0, LENGTH = 256K
    RAM (rw) : ORIGIN = 0x20000000, LENGTH = 16K
}
SECTIONS {
    .vectors : { KEEP(*(.vectors)) } >FLASH
    .text : { *(.text*) *(.rodata*) } >FLASH
    code_end = .;
    .fixtures : { *(.fixtures) } >FLASH
    .bss (NOLOAD) : { *(.bss*) *(COMMON) } >RAM
    .stack (NOLOAD) : {
        . = ALIGN(8);
        stack_low = .;
        . += 2048;
        stack_high = .;
    } >RAM
}
