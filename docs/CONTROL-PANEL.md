# The Control Panel

GEM Desktop has Atari's XControl panel: a window that lists CPX modules
(Control Panel eXtensions) and opens them. The panel is itself an Atari
program, `data/atari/CONTROL.PRG`, which `gemrun` runs like any other, so
it loads real CPX files, not just ours.

![The panel](screenshots/control-panel.png)

## Using it

- **Desk → Control Panel…** opens the panel. Double-click a module, or
  select it with the arrow keys and press Return.
- **Double-clicking a `.CPX` file** in a folder opens just that module, and
  the panel goes away when you close it.
- Ctrl+Q or the close box quits the panel. One panel runs at a time.

Two modules come with GEM Desktop:

| Module | Does |
| --- | --- |
| GEM Desktop | Desk colour, sort order, icons or text view, and hover menus. Changes show on the desktop at once; Cancel puts them back. |
| Clock | An analog clock with the time and date. An "event" CPX: it draws itself and gets timer, key and mouse events from the panel. |

![The GEM Desktop module](screenshots/cpx-desktop.png)
![The Clock module](screenshots/cpx-clock.png)

## Its folder

The panel's folder is `~/.config/gemdesk/panel`, which it sees as drive C:.

```
panel/
  CPX/          the modules it lists; add your own here
  GEMDESK.INF   a link to ../gemdesk.conf, for the GEM Desktop module
```

Each time the panel opens, the modules that come with GEM Desktop are
copied into `CPX/` if they are missing or if ours is a newer version. A CPX
saves its settings into its own file, so the copy there is yours and the
same version is never overwritten.

The desktop checks `gemdesk.conf` every second and takes up changes made to
it from outside, which is how the GEM Desktop module's choices show at once.

## Adding CPX modules

Copy `.CPX` files into `~/.config/gemdesk/panel/CPX`. File names must fit
8.3, as on the ST. If two files have the same CPX id, the panel lists the
newer version.

## How it works

A CPX file is a 512-byte header (magic 100, flags, id, version, icon and
title) followed by a GEMDOS program image. The panel reads it, relocates
it, clears its BSS and calls `cpx_init` at the start of its code with the
XCPB, the table of functions the panel offers. The module hands back a
CPXINFO. Pure C returns that pointer in A0 and gcc in D0, so the panel
takes whichever points into the module.

A **form CPX** runs its own dialog through `Xform_do` and returns 0 from
`cpx_call`. An **event CPX** returns nonzero and the panel's event loop
then calls its `cpx_draw`, `cpx_timer`, `cpx_key`, `cpx_button`, `cpx_m1`,
`cpx_m2`, `cpx_hook` and `cpx_close`, with the events chosen through
`Set_Evnt_Mask`.

The XCPB has all of Atari's functions: `rsh_fix`, `rsh_obfix`, `Popup`,
`Sl_size`, `Sl_x`, `Sl_y`, `Sl_arrow`, `Sl_dragx`, `Sl_dragy`, `Xform_do`,
`GetFirstRect`, `GetNextRect`, `Set_Evnt_Mask`, `XGen_Alert`, `CPX_Save`,
`Get_Buffer`, `getcookie` and `MFsave`. `CPX_Save` writes into the module's
own file at the start of its data segment, as XControl does.

### The calling convention

Atari's compilers pass `int` as 16 bits, gcc as 32. gcc's `-mshort` would
match, but in gcc 13 it crashes the compiler and miscompiles some 32-bit
arithmetic, so it is not used. Instead (`atari/lib/cpxlib.h`):

- calls out, from the panel to a module or from a module to the XCPB, lay
  their arguments out as 16-bit words and go through `cpx_invoke`
  (`atari/lib/invoke.S`);
- functions called in are wrapped with `FRAME_THUNK`, which hands the C
  function a pointer to the caller's arguments and returns its result in
  both D0 and A0.

So modules built with Pure C, Lattice or Turbo C see the panel they expect.

## Building

The Atari side lives in `atari/` and needs the m68k cross compiler
(`sudo apt install gcc-m68k-linux-gnu`). `atari/build.sh` builds
`data/atari/CONTROL.PRG` and `data/atari/cpx/*.CPX`; the built files are
checked in, so building the desktop does not need the cross compiler.
`atari/mkcpx.py` adds the CPX header, with each module's title and icon.

`meson test control` runs the panel headless: it opens Clock, checks that
its code ran, quits, then opens the GEM Desktop module on its own and
leaves it with OK.

## Not done yet

- CPX modules flagged to run at boot are not run when the desktop starts.
- Only our own modules have been tried; Atari's and other people's CPX
  files should work but are untested.
