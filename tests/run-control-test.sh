#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# The Control Panel on a headless GEM Desktop: runs CONTROL.PRG under
# gemrun with the bundled CPX modules, opens the Clock module from the
# keyboard (an event CPX: its code has to run and read the time), closes
# it, and quits the panel. Then opens the GEM Desktop module directly, as
# a double-click on a .CPX file does, and leaves it with Return (OK).
# usage: run-control-test.sh gemdesk gemrun gem-pointer DATA_DIR
set -u
GEMDESK=${1:?usage: run-control-test.sh gemdesk gemrun gem-pointer data}
GEMRUN=${2:?usage: run-control-test.sh gemdesk gemrun gem-pointer data}
GEMPTR=${3:?usage: run-control-test.sh gemdesk gemrun gem-pointer data}
DATA=${4:?usage: run-control-test.sh gemdesk gemrun gem-pointer data}
WORK=$(mktemp -d)
export XDG_RUNTIME_DIR="$WORK/run" HOME="$WORK/home"
mkdir -m 700 "$XDG_RUNTIME_DIR" "$HOME"
unset WAYLAND_DISPLAY DISPLAY
desk=
trap 'kill $desk 2>/dev/null; wait $desk 2>/dev/null; chmod -R u+w "$WORK"; rm -rf "$WORK"' EXIT

# start_desk: a fresh headless desktop, so that the panel's window opens
# in the same place each time (the top left)
start_desk() {
	if [ -n "$desk" ]; then
		kill $desk 2>/dev/null
		wait $desk 2>/dev/null
	fi
	rm -f "$XDG_RUNTIME_DIR"/wayland-0*
	WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
		WLR_LIBINPUT_NO_DEVICES=1 "$GEMDESK" >"$WORK/desk.log" 2>&1 &
	desk=$!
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
}
start_desk

# The panel's folder, as GEM Desktop sets it up, and the shared modules
# in a folder the user cannot change, as on the System drive.
PANEL="$HOME/.config/gemdesk/panel"
SHARED="$WORK/shared"
mkdir -p "$PANEL/CPX" "$SHARED"
cp "$DATA"/CPX/*.CPX "$SHARED/"
chmod a-w "$SHARED" "$SHARED"/*
printf 'desk_colour=Meadow\nhover_menus=true\nview=icons\nsort=name\n' \
	>"$HOME/.config/gemdesk/gemdesk.conf"
ln -s ../gemdesk.conf "$PANEL/GEMDESK.INF"

# The panel's window opens at the top left of an empty desktop: click its
# title bar so that keys go to it. Headless, the first key can go missing,
# so a harmless one goes first.
focus() {
	"$GEMPTR" abs 249 80 click >/dev/null 2>&1
	sleep 0.5
	"$GEMPTR" key up >/dev/null 2>&1
	sleep 0.5
}
key() {
	"$GEMPTR" key "$1" >/dev/null 2>&1
	sleep 0.8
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
"$GEMRUN" -t -w -C "$PANEL" -d "E=$SHARED" "$DATA/atari/CONTROL.PRG" \
	'C:\CPX\ E:\' >"$WORK/cp.log" 2>&1 &
cp=$!
wait_shown $n
focus
key enter        # open the first module, Clock
sleep 1
key escape       # Clock closes on Escape
key ctrl+q       # and the panel quits
wait_exit $cp 10; code=$?
if [ $code -ne 0 ]; then
	echo "FAIL Control Panel: exit code $code"
	grep -v "evnt_multi\|graf_mkstate\|evnt_timer\|wind_get" "$WORK/cp.log" | tail -30
	exit 1
fi
if ! grep -q 'Fopen' "$WORK/cp.log" || ! grep -q 'GEMDOS \$2C' "$WORK/cp.log"; then
	echo "FAIL Control Panel: the Clock module did not run"
	grep -v "evnt_multi\|graf_mkstate\|evnt_timer\|wind_get" "$WORK/cp.log" | tail -30
	exit 1
fi
echo "ok   Control Panel lists modules and runs an event CPX"

start_desk
n=$(shown)
"$GEMRUN" -w -C "$PANEL" -d "D=$SHARED" "$DATA/atari/CONTROL.PRG" \
	'D:\DESKTOP.CPX' >"$WORK/dk.log" 2>&1 &
dk=$!
wait_shown $n
focus
key enter        # OK
wait_exit $dk 10; code=$?
if [ $code -ne 0 ]; then
	echo "FAIL GEM Desktop module: exit code $code"
	cat "$WORK/dk.log"
	exit 1
fi
if ! grep -q '^desk_colour=Meadow$' "$HOME/.config/gemdesk/gemdesk.conf"; then
	echo "FAIL GEM Desktop module changed the settings on OK alone"
	cat "$HOME/.config/gemdesk/gemdesk.conf"
	exit 1
fi
echo "ok   a CPX opened on its own (a form CPX, fixed up with rsh_fix)"
