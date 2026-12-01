# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
project('gemdesk', 'c',
	version: '0.1.0',
	license: 'MIT',
	meson_version: '>=0.61.0',
	default_options: ['c_std=gnu11', 'warning_level=2', 'werror=false'],
)

add_project_arguments([
	'-DWLR_USE_UNSTABLE',
	'-Wno-unused-parameter',
	'-Wno-missing-field-initializers',
	'-Wno-format-truncation',
], language: 'c')

cc = meson.get_compiler('c')

# Atari floppy images (.ST, .MSA, .DIM, .STX), shared by gemrun, the desktop and
# gemdisk.
floppy_lib = static_library('gemfloppy', 'src/floppy.c')
floppy_inc = include_directories('src')
executable('gemdisk', 'src/gemdisk.c', link_with: floppy_lib, install: true)
test('floppy', executable('test_floppy', 'tests/test_floppy.c',
	link_with: floppy_lib, include_directories: floppy_inc))

# gemrun runs Atari ST programs: Musashi for the 68000, TOS in C.
subdir('third_party/musashi')
gemrun_src = [
	'src/tos/main.c',
	'src/tos/machine.c',
	'src/tos/gemdos.c',
	'src/tos/files.c',
	'src/tos/console.c',
	'src/tos/bios.c',
	'src/tos/aes.c',
	'src/tos/psg.c',
	'src/tos/mfp.c',
	'src/tos/video.c',
	'src/tos/linea.c',
]
gemrun_deps = [dependency('threads'), cc.find_library('m', required: false)]
gemrun_args = [musashi_args]

# Sound goes to PulseAudio (or PipeWire's stand-in for it). Without the
# library programs still run, silently.
pulse_dep = dependency('libpulse-simple', required: get_option('sound'))
if pulse_dep.found()
	gemrun_deps += pulse_dep
	gemrun_args += '-DHAVE_PULSE'
endif

wayland_scanner_dep = dependency('wayland-scanner', native: true, required: false)
if wayland_scanner_dep.found()
	wayland_scanner = find_program(
		wayland_scanner_dep.get_variable('wayland_scanner'), native: true)
endif

# GEM programs open their windows on the desktop through Wayland. Without
# these libraries gemrun still runs TOS programs; GEM ones are told no.
gem_client_deps = [
	dependency('wayland-client', required: get_option('gem')),
	dependency('wayland-cursor', required: get_option('gem')),
	dependency('wayland-protocols', required: get_option('gem')),
	dependency('cairo', required: get_option('gem')),
	dependency('xkbcommon', required: get_option('gem')),
]
have_gem = wayland_scanner_dep.found()
foreach d : gem_client_deps
	have_gem = have_gem and d.found()
endforeach
if have_gem
	gem_xml = [
		gem_client_deps[2].get_variable('pkgdatadir') / 'stable/xdg-shell/xdg-shell.xml',
		gem_client_deps[2].get_variable('pkgdatadir') /
			'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
		'protocols/gem-menu-unstable-v1.xml',
	]
	foreach xml : gem_xml
		gemrun_src += custom_target(xml.underscorify() + '_client_h',
			input: xml, output: '@BASENAME@-client-protocol.h',
			command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
		gemrun_src += custom_target(xml.underscorify() + '_code',
			input: xml, output: '@BASENAME@-protocol.c',
			command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
	endforeach
	gemrun_src += [
		'src/tos/gem/wl.c',
		'src/tos/gem/vdi.c',
		'src/tos/gem/aes.c',
		'src/tos/gem/objc.c',
		'src/tos/gem/screen.c',
	]
	gemrun_deps += gem_client_deps
	gemrun_deps += cc.find_library('m', required: false)
	gemrun_args += '-DHAVE_GEM'
endif

executable('gemrun', gemrun_src,
	link_with: [musashi_lib, floppy_lib],
	include_directories: [musashi_inc, floppy_inc],
	dependencies: gemrun_deps,
	c_args: gemrun_args,
	install: true,
)
gemrun_tests = find_program('tests/tos/run-tests.sh')
test('gemrun', gemrun_tests, args: [meson.current_build_dir() / 'gemrun'],
	workdir: meson.current_source_dir() / 'tests/tos', timeout: 120)

if not get_option('desktop')
	subdir_done()
endif

# Raspberry Pi OS Trixie / Debian 13 ship wlroots 0.18; 0.17 is accepted so
# the desktop can be developed on Ubuntu 24.04.
wlroots = dependency('wlroots-0.18', required: false)
if not wlroots.found()
	wlroots = dependency('wlroots', version: ['>=0.17.0', '<0.19.0'])
endif

wayland_server = dependency('wayland-server')
wayland_protocols = dependency('wayland-protocols')
xkbcommon = dependency('xkbcommon')
cairo = dependency('cairo')
pangocairo = dependency('pangocairo')
pixman = dependency('pixman-1')
libdrm = dependency('libdrm').partial_dependency(compile_args: true, includes: true)
math = cc.find_library('m', required: false)

wl_protocol_dir = wayland_protocols.get_variable('pkgdatadir')

if not wayland_scanner_dep.found()
	error('wayland-scanner is needed to build the desktop')
endif

protocols = [
	wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
	'protocols/gem-menu-unstable-v1.xml',
]

protocol_sources = []
foreach xml : protocols
	protocol_sources += custom_target(
		xml.underscorify() + '_h',
		input: xml,
		output: '@BASENAME@-protocol.h',
		command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
	)
endforeach
# wlroots carries the code for the standard protocols; ours needs its own.
protocol_sources += custom_target('gem_menu_server_code',
	input: 'protocols/gem-menu-unstable-v1.xml',
	output: '@BASENAME@-server-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])

fs_lib = static_library('gemfs', 'src/fs.c')

gemdesk = executable('gemdesk',
	'src/main.c',
	'src/output.c',
	'src/input.c',
	'src/view.c',
	'src/ui.c',
	'src/config.c',
	'src/desktop.c',
	'src/menubar.c',
	'src/gemmenu.c',
	'src/disks.c',
	'src/folder.c',
	'src/alert.c',
	'src/drag.c',
	'src/control.c',
	protocol_sources,
	link_with: [fs_lib, floppy_lib],
	dependencies: [wlroots, wayland_server, xkbcommon, cairo, pangocairo,
		pixman, libdrm, math],
	c_args: [
		'-DGEMDESK_DATADIR="@0@"'.format(get_option('prefix') / get_option('datadir') / 'gemdesk'),
		'-DGEMDESK_SRCDATA="@0@"'.format(meson.current_source_dir() / 'data'),
	],
	install: true,
)

# The Control Panel and the CPX modules that come with it, built from
# atari/ by atari/build.sh (a 68000 cross compiler) and checked in. The
# modules go in the shared CPX folder, where an administrator can add
# others for everyone, and /CPX at the top of the System drive leads to it,
# as C:\CPX did on an ST.
install_data('data/atari/CONTROL.PRG',
	install_dir: get_option('datadir') / 'gemdesk' / 'atari')
install_data('data/CPX/CLOCK.CPX', 'data/CPX/DESKTOP.CPX',
	install_dir: get_option('datadir') / 'gemdesk' / 'CPX')
install_symlink('CPX', install_dir: '/',
	pointing_to: get_option('prefix') / get_option('datadir') / 'gemdesk' / 'CPX')

install_data('data/gemdesk.desktop',
	install_dir: get_option('datadir') / 'wayland-sessions')
install_data('data/gemdesk-session', install_dir: get_option('bindir'),
	install_mode: 'rwxr-xr-x')

test_fs = executable('test_fs', 'tests/test_fs.c', link_with: fs_lib,
	include_directories: include_directories('src'))
test('fs', test_fs)

# Development helper for driving the pointer in tests and screenshots.
wayland_client = dependency('wayland-client', required: false)
if wayland_client.found()
	vptr_src = []
	foreach xml : ['tools/protocols/wlr-virtual-pointer-unstable-v1.xml',
			'tools/protocols/virtual-keyboard-unstable-v1.xml']
		vptr_src += custom_target(xml.underscorify() + '_client_h', input: xml,
			output: '@BASENAME@-client-protocol.h',
			command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
		vptr_src += custom_target(xml.underscorify() + '_code', input: xml,
			output: '@BASENAME@-protocol.c',
			command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
	endforeach
	gem_pointer = executable('gem-pointer', 'tools/gem-pointer.c', vptr_src,
		dependencies: [wayland_client, xkbcommon])
endif

if have_gem
	gem_test_args = [gemdesk, meson.current_build_dir() / 'gemrun']
	gem_test_deps = [gemdesk]
	if wayland_client.found()
		gem_test_args += gem_pointer
		gem_test_deps += gem_pointer
	endif
	test('gem', find_program('tests/tos/run-gem-test.sh'),
		args: gem_test_args, depends: gem_test_deps, timeout: 90)
endif
if have_gem and wayland_client.found()
	test('control', find_program('tests/run-control-test.sh'),
		args: [gemdesk, meson.current_build_dir() / 'gemrun', gem_pointer,
			meson.current_source_dir() / 'data'],
		depends: [gemdesk, gem_pointer], timeout: 60)
endif
