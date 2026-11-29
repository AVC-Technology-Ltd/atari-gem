# Musashi 68000 emulator by Karl Stenerud (MIT licence, see readme.txt).
# m68kmake generates the opcode tables from m68k_in.c at build time.
m68kmake = executable('m68kmake', 'm68kmake.c', native: true,
	c_args: ['-w'])
m68kops = custom_target('m68kops',
	input: 'm68k_in.c',
	output: ['m68kops.c', 'm68kops.h'],
	command: [m68kmake, '@OUTDIR@', '@INPUT@'],
)
musashi_inc = include_directories('.', '../../src/tos')
musashi_args = ['-DMUSASHI_CNF="musashi_conf.h"']
musashi_lib = static_library('musashi',
	'm68kcpu.c', 'm68kdasm.c', 'softfloat/softfloat.c', m68kops,
	include_directories: musashi_inc,
	c_args: musashi_args + ['-w'],
	dependencies: cc.find_library('m', required: false),
)
