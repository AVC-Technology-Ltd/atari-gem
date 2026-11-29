#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Runs GEMTEST.PRG under gemrun on a headless GEM Desktop: it opens a
# window, puts up its menus and draws, then quits by itself.
# usage: run-gem-test.sh path/to/gemdesk path/to/gemrun
set -u
GEMDESK=${1:?usage: run-gem-test.sh gemdesk gemrun}
GEMRUN=${2:?usage: run-gem-test.sh gemdesk gemrun}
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
