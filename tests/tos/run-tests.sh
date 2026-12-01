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
expect "a division by zero is ignored, and an illegal instruction gives 4 bombs" 252 $code "$out" "4 bombs (illegal instruction)"

out=$("$GEMRUN" "$WORK/FALCON.TOS" </dev/null 2>&1); code=$?
expect "a Falcon program's crash says it needs a Falcon" 248 $code "$out" "need an Atari Falcon"

out=$(echo q | "$GEMRUN" "$HERE/SCRTEST.PRG" J 2>&1); code=$?
expect "a jump to no memory is a bus error" 254 $code "$out" "2 bombs (bus error) at \$9000F6"

out=$(echo "World" | "$GEMRUN" "$WORK/GREET.TOS" 2>&1); code=$?
expect "keyboard input" 5 $code "$out" "Hello, World!"

for cpu in 68000 68030; do
	out=$("$GEMRUN" -c $cpu "$WORK/TOSTEST.TOS" one two </dev/null 2>&1); code=$?
	expect "GEMDOS/BIOS/XBIOS checks on a $cpu" 0 $code "$out" "ALL CHECKS PASSED"
done

for m in mouse mousevec; do
	out=$(GEMRUN_MOUSE="300:click,700:move:5:-3" "$GEMRUN" "$WORK/TOSTEST.TOS" $m </dev/null 2>&1); code=$?
	expect "a click and a move reach the program's own $m" 0 $code "$out" \
		"got \$FA \$00 \$00 \$F8 \$00 \$00 \$F8 \$05 \$FD"
done

out=$( (sleep 1; printf x) | "$GEMRUN" "$WORK/TOSTEST.TOS" iorec 2>&1); code=$?
expect "keys reach the keyboard IOREC for programs that watch it" 0 $code "$out" "IOREC key \$002D0078"

# Sound, recorded and checked: samples played through the YM's volume
# from an MFP timer, the STE's LMC1992 master volume, and DMA stereo.
if command -v python3 >/dev/null; then
	for m in digi quiet stereo; do
		out=$(GEMRUN_SOUND_FILE="$WORK/$m.raw" "$GEMRUN" "$WORK/TOSTEST.TOS" $m </dev/null 2>&1; \
			python3 -I "$HERE/soundcheck.py" $m "$WORK/$m.raw" 2>&1); code=$?
		case $m in
		digi) what="a timer-driven sample player makes a 1000 Hz tone"; want=" Hz" ;;
		quiet) what="the LMC1992's master volume silences it"; want="peak" ;;
		stereo) what="STE DMA sound plays in stereo"; want="left" ;;
		esac
		expect "$what" 0 $code "$out" "$want"
	done
else
	echo "ok   (sound checks skipped: no python3)"
fi

out=$("$GEMRUN" "$WORK/TOSTEST.TOS" busy </dev/null 2>&1); code=$?
case $out in *stuck*) code="$code, but called stuck" ;; esac
expect "a program polling the hardware is not taken as stuck" 0 "$code" "$out" "still running after 9 seconds"

out=$("$GEMRUN" -R low "$WORK/TOSTEST.TOS" xbtimer </dev/null 2>&1); code=$?
expect "Xbtimer sets up Timer B to count display lines, Jdisint stops it" 0 $code "$out" "Timer B from Xbtimer"
out=$("$GEMRUN" -R low "$WORK/TOSTEST.TOS" linea </dev/null 2>&1); code=$?
expect "Line-A: variables, fonts and every drawing call" 0 $code "$out" "LINE-A CHECKS PASSED"

# A program in AUTO runs the ones after it, as TOS does at boot.
mkdir -p "$WORK/boot/AUTO"
cp "$HERE/HELLO.TOS" "$WORK/boot/AUTO/0FIRST.PRG"
cp "$HERE/HELLO.TOS" "$WORK/boot/AUTO/LOADER.PRG"
cp "$HERE/HELLO.TOS" "$WORK/boot/AUTO/start.prg"
out=$("$GEMRUN" -C "$WORK/boot" "$WORK/boot/AUTO/LOADER.PRG" </dev/null 2>&1); code=$?
n=$(printf '%s\n' "$out" | grep -c "Hello, Atari world!")
expect "an AUTO program is followed by the next one, not the one before" 0 $code "$n" "^2$"

# Video: the VBL at the shifter's rate, and the screen as saved at the end.
out=$("$GEMRUN" "$WORK/TOSTEST.TOS" vbl </dev/null 2>&1); code=$?
expect "the VBL comes 71 times a second in mono" 0 $code "$out" "VBL 71 Hz"
out=$("$GEMRUN" -R low "$WORK/TOSTEST.TOS" vbl </dev/null 2>&1); code=$?
expect "and 50 in colour" 0 $code "$out" "VBL 50 Hz"
out=$("$GEMRUN" -R low "$WORK/TOSTEST.TOS" vbl60 </dev/null 2>&1); code=$?
expect "and 60 with the sync register at 60 Hz" 0 $code "$out" "VBL 60 Hz"
if command -v python3 >/dev/null; then
	out=$(GEMRUN_SCREEN_FILE="$WORK/raster.ppm" "$GEMRUN" -R low "$WORK/TOSTEST.TOS" raster </dev/null 2>&1; \
		python3 -I "$HERE/screencheck.py" raster "$WORK/raster.ppm" 2>&1); code=$?
	expect "Timer B raster colours: a new colour on every line" 0 $code "$out" "the video counter runs over the screen"
	out=$(GEMRUN_SCREEN_FILE="$WORK/scroll.ppm" "$GEMRUN" -R low "$WORK/TOSTEST.TOS" scroll </dev/null 2>&1; \
		python3 -I "$HERE/screencheck.py" scroll "$WORK/scroll.ppm" 2>&1); code=$?
	expect "STE video base low byte, line offset and pixel scroll" 0 $code "$out" "registers read back \$080404"
fi

out=$("$GEMRUN" "$WORK/TOSTEST.TOS" rez </dev/null 2>&1); code=$?
expect "a mono monitor by default" 0 $code "$out" "Getrez 2, sshiftmd 2, mono monitor, 640x400 in 1 planes"
out=$("$GEMRUN" -R low "$WORK/TOSTEST.TOS" rez </dev/null 2>&1); code=$?
expect "-R low: a colour monitor in low res" 0 $code "$out" "Getrez 0, sshiftmd 0, colour monitor, 320x200 in 4 planes"
out=$("$GEMRUN" -R medium "$WORK/TOSTEST.TOS" rez </dev/null 2>&1); code=$?
expect "-R medium" 0 $code "$out" "Getrez 1, sshiftmd 1, colour monitor, 640x200 in 2 planes"

out=$( (sleep 1; printf x; sleep 1; printf z) | "$GEMRUN" "$WORK/TOSTEST.TOS" ikbd 2>&1); code=$?
expect "keys reach a program's own ikbdsys as IKBD bytes" 0 $code "$out" "ikbdsys got \$2D \$AD"
expect "and a program polling the keyboard ACIA" 0 $code "$out" "polling got \$2C \$AC"

out=$( (sleep 1; printf x) | "$GEMRUN" "$WORK/TOSTEST.TOS" timer 2>&1); code=$?
expect "timer and VBL routines run while waiting for a key" 0 $code "$out" "ticks while waiting"

# Stopped with a floppy image in use: exits by the signal, without a core
# dump, and the image is still there and readable.
cp "$HERE/DEMO.MSA" "$WORK/STOP.MSA"
sleep 10 | "$GEMRUN" -a "$WORK/STOP.MSA" "$WORK/TOSTEST.TOS" timer >"$WORK/stop.out" 2>&1 &
pid=$!
sleep 1
kill -TERM $pid 2>/dev/null
wait $pid 2>/dev/null; code=$?
out=$(cat "$WORK/stop.out"; "$GEMRUN" -a "$WORK/STOP.MSA" "$WORK/HELLO.TOS" </dev/null 2>&1)
expect "stopping with kill saves the floppy and exits cleanly" 143 $code "$out" "Hello, Atari world!"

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

	# the same on a Pasti .STX disk
	"$GEMDISK" new "$WORK/TEST.STX" && "$GEMDISK" store "$WORK/TEST.STX" "$WORK/disk"
	out=$("$GEMRUN" "$WORK/TEST.STX" kept on stx </dev/null 2>&1); code=$?
	expect "program on an .STX image" 0 $code "$out" "saved"
	"$GEMDISK" extract "$WORK/TEST.STX" "$WORK/back-stx" >/dev/null
	out=$(cat "$WORK/back-stx/SAVED.TXT" 2>&1); code=$?
	expect "file written to the .STX image is kept" 0 $code "$out" "kept on stx"

	cp "$HERE/DEMO.MSA" "$WORK/DEMO.MSA"
	out=$("$GEMRUN" -a "$WORK/DEMO.MSA" 'A:\HELLO.TOS' </dev/null 2>&1); code=$?
	expect "sample disk DEMO.MSA" 0 $code "$out" "Hello, Atari world!"
	out=$("$GEMRUN" "$WORK/DEMO.MSA" </dev/null 2>&1); code=$?
	expect "a disk with several programs lists them" 2 $code "$out" "GEMTEST.PRG"

	# Sectors: a program reads and writes the boot sector directly, on an
	# image gemrun opened (-a) and on one whose files are elsewhere (-r).
	cp "$HERE/DEMO.MSA" "$WORK/RAW.MSA"
	out=$(echo q | "$GEMRUN" -a "$WORK/RAW.MSA" "$HERE/SCRTEST.PRG" W 2>&1); code=$?
	expect "Floprd and Getbpb on a floppy image" 0 $code "$out" "711 clusters"
	out=$(echo q | "$GEMRUN" -a "$WORK/RAW.MSA" "$HERE/SCRTEST.PRG" 2>&1); code=$?
	expect "a sector written with Flopwr is kept" 0 $code "$out" "OEM name GEMDES"
	"$GEMDISK" new "$WORK/RAW.STX"
	out=$(echo q | "$GEMRUN" -a "$WORK/RAW.STX" "$HERE/SCRTEST.PRG" W 2>&1)
	out=$(echo q | "$GEMRUN" -a "$WORK/RAW.STX" "$HERE/SCRTEST.PRG" 2>&1); code=$?
	expect "a sector written with Flopwr is kept on .STX" 0 $code "$out" "OEM name GEMDES"
	cp "$HERE/DEMO.MSA" "$WORK/RAW2.MSA"
	mkdir "$WORK/raw2"
	"$GEMDISK" extract "$WORK/RAW2.MSA" "$WORK/raw2" >/dev/null
	cp "$HERE/SCRTEST.PRG" "$WORK/raw2/"
	out=$(echo q | "$GEMRUN" -d "A=$WORK/raw2" -r "A=$WORK/RAW2.MSA" 'A:\SCRTEST.PRG' W 2>&1)
	out=$(echo q | "$GEMRUN" -a "$WORK/RAW2.MSA" "$HERE/SCRTEST.PRG" 2>&1); code=$?
	expect "sectors written with -r go into the image" 0 $code "$out" "OEM name GEMDES"

	chmod 444 "$WORK/TEST.MSA"
	out=$("$GEMRUN" "$WORK/TEST.MSA" again </dev/null 2>&1); code=$?
	expect "read-only image is left alone" 0 $code "$out" "read-only"
fi

[ $fails -eq 0 ] && echo "all gemrun tests passed"
exit $fails
