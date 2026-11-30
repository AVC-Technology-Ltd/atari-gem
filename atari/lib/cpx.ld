/* Flat layout for CPX modules: the entry first in the text segment, the
 * saved settings first in the data segment. BASE as for prg.ld. */
SECTIONS
{
	. = BASE;
	.text : { *(.text.start) *(.text .text.*) *(.rodata .rodata.*) }
	.data : { *(.data.start) *(.data .data.*) . = ALIGN(4); }
	_etext_data = .;
	.bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) . = ALIGN(4); }
	_end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
