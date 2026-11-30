#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Rebuild the test programs in tests/tos/ from these sources. Needs a 68000
# cross compiler (Debian/Ubuntu: apt install gcc-m68k-linux-gnu). The built
# programs are checked in, so running the tests does not need this.
set -e
cd "$(dirname "$0")"
CC=${CC:-m68k-linux-gnu-gcc}
OBJCOPY=${OBJCOPY:-m68k-linux-gnu-objcopy}
NM=${NM:-m68k-linux-gnu-nm}
CFLAGS="-m68000 -Os -fomit-frame-pointer -ffreestanding -fno-builtin -fno-pic \
	-fno-asynchronous-unwind-tables -Wall -Wextra -Wno-unused -Wno-array-bounds"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# link NAME OBJECTS...: link twice (at 0 and at 16 MB) and let mkprg.py
# find the relocations from the difference.
link() {
	name=$1; shift
	for base in 0 0x1000000; do
		$CC -m68000 -nostdlib -static -Wl,-T,prg.ld -Wl,--defsym,BASE=$base \
			-Wl,-z,norelro -Wl,--build-id=none -Wl,--no-warn-rwx-segments -o "$tmp/$name.$base.elf" "$@"
		$OBJCOPY -O binary -j .text -j .data "$tmp/$name.$base.elf" "$tmp/$name.$base.bin"
	done
	bss=$($NM "$tmp/$name.0.elf" | awk '$3=="_end"{e=$1} $3=="_etext_data"{d=$1} END{print e, d}')
	python3 ./mkprg.py "$tmp/$name.0.bin" "$tmp/$name.0x1000000.bin" $bss "../$name"
}

for s in crt0.S hello.S crash.S falcon.S; do
	$CC $CFLAGS -Wa,--noexecstack -c -o "$tmp/${s%.S}.o" "$s"
done
for c in tostest.c greet.c gemtest.c save.c scrtest.c colour.c fonts.c; do
	$CC $CFLAGS -c -o "$tmp/${c%.c}.o" "$c"
done
link HELLO.TOS "$tmp/hello.o"
link CRASH.TOS "$tmp/crash.o"
link FALCON.TOS "$tmp/falcon.o"
link TOSTEST.TOS "$tmp/crt0.o" "$tmp/tostest.o"
link GREET.TOS "$tmp/crt0.o" "$tmp/greet.o"
link SAVE.TOS "$tmp/crt0.o" "$tmp/save.o"
link GEMTEST.PRG "$tmp/crt0.o" "$tmp/gemtest.o"
link SCRTEST.PRG "$tmp/crt0.o" "$tmp/scrtest.o"
link COLOUR.PRG "$tmp/crt0.o" "$tmp/colour.o"
link FONTS.PRG "$tmp/crt0.o" "$tmp/fonts.o"
python3 ./mkrsc.py ../GEMTEST.RSC
