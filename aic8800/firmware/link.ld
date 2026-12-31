SECTIONS { . = 0x171000; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } /DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) } }
ASSERT(SIZEOF(.text) <= 0x1000, "stream.bin reaches into what it saves at 0x172000")
