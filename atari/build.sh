#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Rebuild the Control Panel (CONTROL.PRG) and the CPX modules that come
# with GEM Desktop, into data/atari/. Needs a 68000 cross compiler
# (Debian/Ubuntu: apt install gcc-m68k-linux-gnu). The built files are
# checked in, so building GEM Desktop does not need this.
#
# gcc's int is 32 bits, Atari's compilers' 16: calls between the panel and
# its modules pass 16-bit words, so they go through cpx_invoke (lib/invoke.S)
# one way and small frame thunks (lib/cpxlib.h) the other.
set -e
cd "$(dirname "$0")"
CC=${CC:-m68k-linux-gnu-gcc}
OBJCOPY=${OBJCOPY:-m68k-linux-gnu-objcopy}
NM=${NM:-m68k-linux-gnu-nm}
CFLAGS="-m68000 -Os -fomit-frame-pointer -ffreestanding -fno-builtin \
	-fno-pic -fno-asynchronous-unwind-tables -Wall -Wextra -Wno-unused \
	-Wno-array-bounds -Wno-missing-field-initializers -Wno-sign-compare"
OUT=../data/atari
MKPRG=../tests/tos/src/mkprg.py
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$OUT" ../data/CPX

# link SCRIPT OUTPUT OBJECTS...: link twice (at 0 and at 16 MB) and let
# mkprg.py find the relocations from the difference.
link() {
	script=$1; out=$2; shift 2
	for base in 0 0x1000000; do
		$CC -m68000 -nostdlib -static -Wl,-T,"$script" -Wl,--defsym,BASE=$base \
			-Wl,-z,norelro -Wl,--build-id=none -Wl,--no-warn-rwx-segments \
			-o "$tmp/link.$base.elf" "$@"
		$OBJCOPY -O binary -j .text -j .data "$tmp/link.$base.elf" "$tmp/link.$base.bin"
	done
	bss=$($NM "$tmp/link.0.elf" | awk '$3=="_end"{e=$1} $3=="_etext_data"{d=$1} END{print e, d}')
	python3 "$MKPRG" "$tmp/link.0.bin" "$tmp/link.0x1000000.bin" $bss "$out"
}

for s in lib/crt0.S lib/cpxstart.S lib/invoke.S; do
	b=$(basename "$s" .S)
	$CC $CFLAGS -Wa,--noexecstack -c -o "$tmp/$b.o" "$s"
done
$CC $CFLAGS -c -o "$tmp/gem.o" lib/gem.c
$CC $CFLAGS -c -o "$tmp/control.o" control/control.c
link ../tests/tos/src/prg.ld "$OUT/CONTROL.PRG" "$tmp/crt0.o" "$tmp/control.o" \
	"$tmp/invoke.o" "$tmp/gem.o"

# Each module: a program linked with cpxstart first, then the 512-byte
# CPX header in front of it (mkcpx.py knows each one's title and icon).
for c in cpx/*.c; do
	name=$(basename "$c" .c)
	$CC $CFLAGS -c -o "$tmp/$name.o" "$c"
	link lib/cpx.ld "$tmp/$name.prg" "$tmp/cpxstart.o" "$tmp/$name.o" \
		"$tmp/invoke.o" "$tmp/gem.o"
	python3 ./mkcpx.py "$name" "$tmp/$name.prg" "../data/CPX/$(echo "$name" | tr a-z A-Z).CPX"
done
