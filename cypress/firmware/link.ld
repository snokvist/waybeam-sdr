SECTIONS
{
	. = 0x26000;
	.text : { *(.text.entry) *(.text*) *(.rodata*) *(.data*) *(.bss*) }
	/DISCARD/ : { *(.ARM*) *(.note*) *(.comment) }
}
