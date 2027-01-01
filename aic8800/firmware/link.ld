SECTIONS { . = 0x170800; .text : { *(.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) } /DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) } }
ASSERT(SIZEOF(.text) <= 0x1800, "stream.bin reaches into what it saves at 0x172000")
