SECTIONS { . = 0x171000; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } /DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) } }
ASSERT(SIZEOF(.text) <= 0x1000, "tone.bin is too large")
