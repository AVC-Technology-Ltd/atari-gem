#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Runs the Atari test programs under gemrun and checks what they do.
# usage: run-tests.sh path/to/gemrun   (meson test does this for you)
set -u
GEMRUN=${1:?usage: run-tests.sh path/to/gemrun}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
cp "$HERE"/*.TOS "$HERE"/GEMTEST.* "$WORK"/
fails=0

expect() { # name, expected exit code, actual exit code, output, wanted text
	if [ "$3" != "$2" ]; then
		echo "FAIL $1: exit code $3, wanted $2"; echo "$4"; fails=$((fails + 1))
	elif ! printf '%s' "$4" | grep -q "$5"; then
		echo "FAIL $1: output lacks \"$5\""; echo "$4"; fails=$((fails + 1))
	else
		echo "ok   $1"
	fi
}

out=$("$GEMRUN" "$WORK/HELLO.TOS" </dev/null 2>&1); code=$?
expect "hello" 0 $code "$out" "Hello, Atari world!"

out=$("$GEMRUN" "$WORK/CRASH.TOS" </dev/null 2>&1); code=$?
expect "crash gives 5 bombs" 251 $code "$out" "5 bombs (division by zero)"

out=$(echo "World" | "$GEMRUN" "$WORK/GREET.TOS" 2>&1); code=$?
expect "keyboard input" 5 $code "$out" "Hello, World!"

for cpu in 68000 68030; do
	out=$("$GEMRUN" -c $cpu "$WORK/TOSTEST.TOS" one two </dev/null 2>&1); code=$?
	expect "GEMDOS/BIOS/XBIOS checks on a $cpu" 0 $code "$out" "ALL CHECKS PASSED"
done

out=$("$GEMRUN" -C "$WORK" -d D="$WORK" "$WORK/TOSTEST.TOS" </dev/null 2>&1); code=$?
expect "drive options" 0 $code "$out" "ALL CHECKS PASSED"

out=$("$GEMRUN" "$HERE/run-tests.sh" </dev/null 2>&1); code=$?
expect "refuses a non-Atari file" 1 $code "$out" "not an Atari program"

out=$(env -u WAYLAND_DISPLAY "$GEMRUN" "$WORK/GEMTEST.PRG" </dev/null 2>&1); code=$?
expect "GEM program without a desktop" 1 $code "$out" "needs GEM"

# Floppy images: a program on an .MSA disk runs as A:, and a file it
# writes is saved back into the image.
GEMDISK=$(dirname "$GEMRUN")/gemdisk
if [ -x "$GEMDISK" ]; then
	mkdir "$WORK/disk"
	cp "$HERE/SAVE.TOS" "$WORK/disk/"
	"$GEMDISK" new "$WORK/TEST.MSA" && "$GEMDISK" store "$WORK/TEST.MSA" "$WORK/disk"
	out=$("$GEMRUN" "$WORK/TEST.MSA" kept on disk </dev/null 2>&1); code=$?
	expect "program on a floppy image" 0 $code "$out" "saved"
	"$GEMDISK" extract "$WORK/TEST.MSA" "$WORK/back" >/dev/null
	out=$(cat "$WORK/back/SAVED.TXT" 2>&1); code=$?
	expect "file written to the image is kept" 0 $code "$out" "kept on disk"

	cp "$HERE/DEMO.MSA" "$WORK/DEMO.MSA"
	out=$("$GEMRUN" -a "$WORK/DEMO.MSA" 'A:\HELLO.TOS' </dev/null 2>&1); code=$?
	expect "sample disk DEMO.MSA" 0 $code "$out" "Hello, Atari world!"
	out=$("$GEMRUN" "$WORK/DEMO.MSA" </dev/null 2>&1); code=$?
	expect "a disk with several programs lists them" 2 $code "$out" "GEMTEST.PRG"

	chmod 444 "$WORK/TEST.MSA"
	out=$("$GEMRUN" "$WORK/TEST.MSA" again </dev/null 2>&1); code=$?
	expect "read-only image is left alone" 0 $code "$out" "read-only"
fi

[ $fails -eq 0 ] && echo "all gemrun tests passed"
exit $fails
