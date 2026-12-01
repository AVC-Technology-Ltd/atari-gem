#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Runs GEMTEST.PRG under gemrun on a headless GEM Desktop: it opens a
# window, puts up its menus and draws, then quits by itself, and FONTS.PRG,
# which checks and draws the VDI's fonts. With
# gem-pointer to type keys, also tries the file selector, and runs SCRTEST.PRG and COLOUR.PRG in the ST
# screen window (gemrun -w), and checks a second copy is refused.
# usage: run-gem-test.sh path/to/gemdesk path/to/gemrun [path/to/gem-pointer]
set -u
GEMDESK=${1:?usage: run-gem-test.sh gemdesk gemrun}
GEMRUN=${2:?usage: run-gem-test.sh gemdesk gemrun}
GEMPTR=${3:-}
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
export XDG_RUNTIME_DIR="$WORK/run" HOME="$WORK/home"
mkdir -m 700 "$XDG_RUNTIME_DIR" "$HOME"
unset WAYLAND_DISPLAY DISPLAY
WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
	WLR_LIBINPUT_NO_DEVICES=1 "$GEMDESK" >"$WORK/desk.log" 2>&1 &
desk=$!
trap 'kill $desk 2>/dev/null; wait $desk 2>/dev/null; rm -rf "$WORK"' EXIT

for i in $(seq 50); do
	[ -S "$XDG_RUNTIME_DIR/wayland-0" ] && break
	sleep 0.1
done
if [ ! -S "$XDG_RUNTIME_DIR/wayland-0" ]; then
	echo "SKIP: the desktop did not start headless"
	cat "$WORK/desk.log"
	exit 77
fi
export WAYLAND_DISPLAY=wayland-0

cp "$HERE/GEMTEST.PRG" "$HERE/GEMTEST.RSC" "$WORK/"
out=$(timeout 30 "$GEMRUN" "$WORK/GEMTEST.PRG" AUTO 2>&1); code=$?
if [ $code -ne 0 ] || ! printf '%s' "$out" | grep -q "GEM TEST OK"; then
	echo "FAIL GEM test program: exit code $code"
	echo "$out"
	exit 1
fi
echo "ok   GEM window, menus and drawing on the desktop"

out=$(timeout 30 "$GEMRUN" "$WORK/GEMTEST.PRG" EMBED 2>&1); code=$?
if [ $code -ne 0 ] || ! printf '%s' "$out" | grep -q "EMBED OK" ||
		! printf '%s' "$out" | grep -q "USERDEF OK" ||
		! printf '%s' "$out" | grep -q "KEYBD OK" ||
		! printf '%s' "$out" | grep -q "ERASE OK"; then
	echo "FAIL resource built into a program: exit code $code"
	echo "$out"
	exit 1
fi
echo "ok   trees built into a program, USERDEF objects and form_keybd"

out=$(timeout 30 "$GEMRUN" -R low "$WORK/GEMTEST.PRG" SCREEN 2>&1); code=$?
if [ $code -ne 0 ] || ! printf '%s' "$out" | grep -q "SCREEN LOW OK"; then
	echo "FAIL -R low: GEM reports a low res screen: exit code $code"
	echo "$out"
	exit 1
fi
echo "ok   -R low: v_opnvwk and graf_handle report an ST low res screen"

cp "$HERE/FONTS.PRG" "$WORK/"
out=$(timeout 30 "$GEMRUN" "$WORK/FONTS.PRG" AUTO 2>&1); code=$?
if [ $code -ne 0 ] || ! printf '%s' "$out" | grep -q "FONTS OK"; then
	echo "FAIL GEM fonts: exit code $code"
	echo "$out"
	exit 1
fi
echo "ok   GEM fonts: GDOS faces, sizes, effects, rotation and metrics"

[ -n "$GEMPTR" ] || exit 0

# press: click the middle of the screen (the new window) and type a key;
# headless, the first key can go missing, so it is sent twice
press() {
	"$GEMPTR" abs 640 360 click >/dev/null 2>&1
	sleep 0.3
	"$GEMPTR" key "$1" >/dev/null 2>&1
	sleep 0.2
	"$GEMPTR" key "$1" >/dev/null 2>&1
}

# The number of windows gemdesk has shown so far, and a wait until it has
# shown another (a busy machine can take a while to start a program).
shown() { grep -c 'is shown$' "$WORK/desk.log" 2>/dev/null || true; }
wait_shown() {
	for i in $(seq 150); do
		[ "$(shown)" -gt "$1" ] && break
		sleep 0.1
	done
	sleep 0.5
}

# wait_exit PID SECONDS: its exit code, or 124 if still running
wait_exit() {
	for i in $(seq $(($2 * 10))); do
		if ! kill -0 "$1" 2>/dev/null; then
			wait "$1"
			return $?
		fi
		sleep 0.1
	done
	kill "$1" 2>/dev/null
	return 124
}

n=$(shown)
"$GEMRUN" "$WORK/GEMTEST.PRG" FSEL >"$WORK/fsel.log" 2>&1 &
fsel=$!
wait_shown $n
"$GEMPTR" key right >/dev/null 2>&1    # headless, the first key can go missing
"$GEMPTR" key right >/dev/null 2>&1
for k in f o n t s . p r g enter; do
	"$GEMPTR" key $k >/dev/null 2>&1
	sleep 0.05
done
wait_exit $fsel 10; code=$?
if [ $code -ne 0 ] || ! grep -q 'FSEL C:.\*\.PRG FONTS\.PRG OK' "$WORK/fsel.log"; then
	echo "FAIL file selector: exit code $code"
	cat "$WORK/fsel.log"
	exit 1
fi
echo "ok   the file selector, typed into"

cp "$HERE/DEMO.MSA" "$WORK/"
n=$(shown)
"$GEMRUN" -w -a "$WORK/DEMO.MSA" "$HERE/SCRTEST.PRG" >"$WORK/scr.log" 2>&1 &
scr=$!
wait_shown $n
press x
wait_exit $scr 10; code=$?
if [ $code -ne 0 ]; then
	echo "FAIL screen window: SCRTEST.PRG exit code $code"
	cat "$WORK/scr.log"
	exit 1
fi
echo "ok   a TOS program's screen in a window, with keys"

cp "$HERE/COLOUR.PRG" "$WORK/"
n=$(shown)
"$GEMRUN" -w "$WORK/COLOUR.PRG" >"$WORK/col.log" 2>&1 &
col=$!
wait_shown $n
out=$(timeout 10 "$GEMRUN" -w "$WORK/COLOUR.PRG" 2>&1); code=$?
if [ $code -ne 3 ] || ! printf '%s' "$out" | grep -q "already running"; then
	echo "FAIL second copy: exit code $code"
	echo "$out"
	exit 1
fi
echo "ok   a second copy of a running program is refused"
"$GEMPTR" abs 700 400 >/dev/null 2>&1
sleep 0.3
press x
wait_exit $col 10; code=$?
if [ $code -ne 0 ]; then
	echo "FAIL colour screen: COLOUR.PRG exit code $code"
	cat "$WORK/col.log"
	exit 1
fi
echo "ok   low resolution, palette, mouse and VBL in the screen window"
