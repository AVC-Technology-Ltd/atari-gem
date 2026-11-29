#!/bin/sh
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
# Runs GEM Desktop as a window on an ordinary Linux desktop, for trying it
# out without a Raspberry Pi. Opens a terminal inside it once it is up.
#
#   tools/run-in-window.sh            (from the top of the repository)
#
# Close the window, or press Ctrl+Alt+Backspace inside it, to stop.

here=$(cd "$(dirname "$0")/.." && pwd)
gemdesk="$here/build/gemdesk"
if [ ! -x "$gemdesk" ]; then
	echo "Build it first:  meson setup build && ninja -C build" >&2
	exit 1
fi

# Use the X11 window backend whenever X11 (or XWayland under a Wayland
# desktop) is available: it is the most dependable way to run nested.
if [ -n "$DISPLAY" ] && [ -z "$WLR_BACKENDS" ]; then
	export WLR_BACKENDS=x11
fi

# Virtual machines often have no usable 3D driver; draw in software there.
if [ -z "$WLR_RENDERER" ]; then
	case "$(systemd-detect-virt 2>/dev/null)" in
	none|"") ;;
	*) export WLR_RENDERER=pixman ;;
	esac
fi

terminal=""
for t in foot lxterminal xfce4-terminal kgx gnome-terminal konsole alacritty kitty; do
	if command -v "$t" >/dev/null 2>&1; then
		terminal="$t"
		break
	fi
done

if [ -n "$terminal" ]; then
	exec "$gemdesk" -s "$terminal" "$@"
fi
exec "$gemdesk" "$@"
