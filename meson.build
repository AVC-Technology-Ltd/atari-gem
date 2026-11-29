project('gemdesk', 'c',
	version: '0.1.0',
	meson_version: '>=0.60.0',
	default_options: ['c_std=gnu11', 'warning_level=2', 'werror=false'],
)

add_project_arguments([
	'-DWLR_USE_UNSTABLE',
	'-Wno-unused-parameter',
	'-Wno-missing-field-initializers',
	'-Wno-format-truncation',
], language: 'c')

cc = meson.get_compiler('c')

# gemrun runs Atari ST programs: Musashi for the 68000, TOS in C.
subdir('third_party/musashi')
executable('gemrun',
	'src/tos/main.c',
	'src/tos/machine.c',
	'src/tos/gemdos.c',
	'src/tos/files.c',
	'src/tos/console.c',
	'src/tos/bios.c',
	'src/tos/aes.c',
	link_with: musashi_lib,
	include_directories: musashi_inc,
	c_args: musashi_args,
	install: true,
)
gemrun_tests = find_program('tests/tos/run-tests.sh')
test('gemrun', gemrun_tests, args: [meson.current_build_dir() / 'gemrun'],
	workdir: meson.current_source_dir() / 'tests/tos')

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

wayland_scanner = find_program(
	dependency('wayland-scanner', native: true).get_variable('wayland_scanner'),
	native: true,
)
wl_protocol_dir = wayland_protocols.get_variable('pkgdatadir')

protocols = [
	wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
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

fs_lib = static_library('gemfs', 'src/fs.c')

executable('gemdesk',
	'src/main.c',
	'src/output.c',
	'src/input.c',
	'src/view.c',
	'src/ui.c',
	'src/config.c',
	'src/desktop.c',
	'src/menubar.c',
	'src/folder.c',
	'src/alert.c',
	'src/drag.c',
	protocol_sources,
	link_with: fs_lib,
	dependencies: [wlroots, wayland_server, xkbcommon, cairo, pangocairo,
		pixman, libdrm, math],
	install: true,
)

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
	vptr_xml = 'tools/protocols/wlr-virtual-pointer-unstable-v1.xml'
	vptr_src = [
		custom_target('vptr_client_h', input: vptr_xml,
			output: '@BASENAME@-client-protocol.h',
			command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
		custom_target('vptr_code', input: vptr_xml,
			output: '@BASENAME@-protocol.c',
			command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
	]
	executable('gem-pointer', 'tools/gem-pointer.c', vptr_src,
		dependencies: wayland_client)
endif
