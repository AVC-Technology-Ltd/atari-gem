/* Flat layout for TOS programs; BASE is 0 or a probe address, see build.sh */
SECTIONS
{
	. = BASE;
	.text : { *(.text.start) *(.text .text.*) *(.rodata .rodata.*) }
	.data : { *(.data .data.*) . = ALIGN(4); }
	_etext_data = .;
	.bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) . = ALIGN(4); }
	_end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
