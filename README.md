# GEM Desktop

**A Wayland desktop for Raspberry Pi, by AVC Technology Ltd.**

A desktop for Raspberry Pi OS in the spirit of Digital Research's GEM, the
desktop of the Atari ST. It is its own Wayland compositor: it draws the menu
bar, the desk with its drive icons, folder windows, alert boxes and the frames
around every application window, and runs ordinary Wayland apps such as
Chromium, Firefox, foot and LibreOffice.

The look is a modern take, not a copy: crisp outlines, a coloured desk, striped
title bars and inverted selections, drawn from scratch. No Atari or DRI
artwork, fonts or other assets are used.

![Menus](docs/screenshots/menus.png)
![Windows](docs/screenshots/windows.png)

## What works in this first version

- **Menu bar** with Desk, File, View and Options menus. As in GEM, menus drop
  down when the pointer touches a title (switch this off in Options).
  A clock sits on the right.
- **The desk**: System, Home, Programs and Trash icons, plus an icon for each
  USB stick or drive mounted under `/media`, `/run/media` or `/mnt`. Icons
  can be dragged anywhere and remember where you put them.
- **Folder windows** drawn by the desktop. Double-clicking a folder opens it
  in the same window, and the close box goes back up a level, closing the
  window when you get back to where you started (GEM's behaviour). Info line,
  icon and text views, sorting, scroll bar, size box, full box.
- **Files**: open with a double click (via `xdg-open`), drag onto another
  folder or drive to move (copies across drives), drag onto the Trash or press
  Delete to trash (freedesktop trash, so other apps see it), Empty Trash,
  New Folder, Show Info.
- **Programs**: a window listing every installed application.
- **Desk accessories**: the Desk menu starts a terminal, browser, editor and
  calculator, picked from what is installed.
- **Application windows** get a GEM style frame with close box, title bar and
  full box. Move by the title bar or Alt+drag, resize from any edge,
  double-click the title to fill the screen. Full-screen apps work.
- **Alerts** for confirmations, with a heavier outline on the default button.
- **Desk colours**: Meadow, Lagoon, Slate, Plum, Ember and Paper.

### Atari ST programs

`gemrun` runs Atari ST programs on the 68000 emulator Musashi, with TOS
and GEM themselves rewritten in C, so no Atari ROM is needed. TOS programs
(`.TOS`, `.TTP`) run in a terminal; GEM programs (`.PRG`, `.APP`) open
their windows on the desktop and put their menus on its menu bar. A `.PRG`
that is not a GEM program, such as a utility with a text screen or a game
that draws its own screen, gets the ST's screen in a window, in low,
medium or high resolution, with its keys and mouse. Programs that stop
responding get an alert to quit them, and each program runs once.
Double-click one on the desk, or run `gemrun PROGRAM.PRG`. Floppy disk images
(`.ST`, `.MSA`, `.DIM`, `.STX`) open like disks, and programs on them see drive A:. Details:
[docs/TOS-PROGRAMS.md](docs/TOS-PROGRAMS.md).

### Control Panel

Desk → Control Panel… opens Atari's XControl panel, which loads CPX
modules. Two come with it: **GEM Desktop** (desk colour, sort order, view
and hover menus, applied as you change them) and **Clock**. They live in
`/CPX` on the System drive, shared by everyone. Drop other CPX files on the
panel's window to add them for yourself, and double-click a `.CPX` file to
open it on its own. Details:
[docs/CONTROL-PANEL.md](docs/CONTROL-PANEL.md).

![The Control Panel](docs/screenshots/control-panel.png)

### Keys

| Keys | Does |
| --- | --- |
| Alt+Tab | Switch window |
| Alt+F4 | Close window |
| Alt+F10 | Fill the screen / restore |
| Alt or Super + drag | Move a window (right button resizes) |
| Ctrl+Alt+T | Terminal |
| Ctrl+Alt+Backspace | Leave the desktop at once |
| Ctrl+Alt+F1…F12 | Switch virtual terminal |

In folder windows: arrows select, Enter opens, Backspace goes up, Delete
trashes, Ctrl+A selects all, Ctrl+N makes a folder, Ctrl+I shows info,
Ctrl+W closes.

## Build and install on Raspberry Pi OS

Raspberry Pi OS Trixie (Debian 13), 64-bit, on a Pi 4 or Pi 5
(step by step: [docs/GETTING-STARTED.md](docs/GETTING-STARTED.md)):

```sh
sudo apt install build-essential meson ninja-build pkg-config \
    libwlroots-0.18-dev libwayland-dev wayland-protocols libxkbcommon-dev \
    libcairo2-dev libpango1.0-dev libpixman-1-dev libdrm-dev libpulse-dev foot
meson setup build
ninja -C build
meson test -C build
sudo ninja -C build install
```

wlroots 0.17 (Ubuntu 24.04, Bookworm backports) also builds, for development.

### Try it without a Pi, or without logging out

`tools/run-in-window.sh` runs GEM Desktop as a window on any Linux desktop
(tested on Ubuntu 24.04), with a terminal open inside it. See
[docs/GETTING-STARTED.md](docs/GETTING-STARTED.md) for step-by-step
instructions, including a virtual machine on Windows or a Mac.

### Use it as your desktop

`sudo ninja -C build install` adds a **GEM Desktop** session. Either choose it
at the login screen, or make it the default in `/etc/lightdm/lightdm.conf`:

```ini
[Seat:*]
user-session=gemdesk
```

You can also log in on a text console and run `gemdesk-session`.

## Settings

`~/.config/gemdesk/gemdesk.conf` is written as you change things from the
menus. You can also edit it, for example to change the desk accessories:

```ini
desk_colour=Lagoon
hover_menus=true
view=icons
sort=name
terminal=foot
accessory=Terminal|foot
accessory=Web Browser|chromium
accessory=Text Editor|mousepad
```

Other files read at start-up:

- `~/.config/gemdesk/environment`: environment variables, such as
  `XKB_DEFAULT_LAYOUT=gb` (otherwise the layout comes from
  `/etc/default/keyboard`).
- `~/.config/gemdesk/autostart`: an executable script run once the desktop
  is up.

## Layout of the code

| File | Purpose |
| --- | --- |
| `src/main.c` | Start-up, Wayland globals, timers |
| `src/output.c` | Screens |
| `src/input.c` | Keyboard, pointer, shortcuts, click routing |
| `src/view.c` | Windows: frames, stacking, focus, move and resize, app windows |
| `src/desktop.c` | The desk and its icons |
| `src/menubar.c` | Menu bar, drop-down menus and their commands |
| `src/folder.c` | Folder and Programs windows |
| `src/alert.c` | Alert boxes |
| `src/drag.c` | Dragging icons and files |
| `src/ui.c` | Drawing helpers and the icon set |
| `src/fs.c` | Files, trash, mounts, `.desktop` parsing (unit tested) |
| `src/config.c` | Settings file |
| `src/tos/` | gemrun: TOS (GEMDOS, BIOS, XBIOS) for Atari programs |
| `src/floppy.c` | Atari floppy images (.ST, .MSA, .DIM, .STX) and their FAT12 files |
| `src/disks.c` | Opening floppy images on the desk |
| `src/gemdisk.c` | gemdisk: list, extract, store or make floppy images |
| `src/tos/gem/` | gemrun's GEM: AES, VDI and its Wayland windows; `screen.c` is the ST screen window |
| `src/control.c` | Opening the Control Panel; taking up settings it changes |
| `atari/` | The Control Panel and its CPX modules, Atari programs built with `atari/build.sh` |
| `src/runlock.h` | One copy of each Atari program at a time |
| `protocols/` | Wayland protocol for GEM programs' menus on the menu bar |
| `third_party/musashi/` | The Musashi 68000 emulator (MIT) |
| `tools/gem-pointer.c` | Drives the pointer and keyboard for headless tests and screenshots |

### Headless testing

```sh
WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 ./build/gemdesk &
./build/gem-pointer abs 60 150 dclick    # open Home
grim shot.png
```

## Not done yet

- **Tested here, not yet on a Pi.** Development used wlroots 0.17 with the
  headless backend; the wlroots 0.18 code paths were checked against 0.18
  headers but not run. The first real-hardware run may need fixes.
- Atari GEM support is new: simple GEM programs run, with GDOS-style
  fonts and a full file selector, but Line-A drawing is still to come.
  Games that drive the sound chip, timers or keyboard hardware directly need Hatari.
- No Xwayland, so X11-only apps do not start.
- No layer-shell, so panels, docks and on-screen keyboards from other
  projects do not appear.
- No HiDPI scaling; screens run at scale 1.
- Renaming files, copy progress, and dragging files into application windows.
- The menu bar and icons live on the first screen; other screens show the
  desk colour only.

## Copyright

Copyright © 2026 AVC Technology Ltd. GEM Desktop is open source under the
[MIT licence](LICENSE), which also lists the third-party material used.
