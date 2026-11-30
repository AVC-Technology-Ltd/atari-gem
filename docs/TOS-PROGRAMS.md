# Running Atari ST programs (gemrun)

`gemrun` runs Atari ST programs on Linux, in the way Wine runs Windows
programs: the program's own 68000 code runs on an emulated CPU, and the
operating system it calls (TOS) is reimplemented natively in C. No Atari
ROM image is needed or used.

It runs **TOS programs**, the text-mode `.TOS` and `.TTP` programs that use
GEMDOS, the BIOS and the XBIOS, in a terminal. It also runs **GEM
programs** (`.PRG`, `.APP`) on GEM Desktop: their windows open as real
desktop windows, and their menus appear on the desktop's menu bar while
they are in front. This is the first stage of GEM support: simple GEM
programs work, with GDOS-style fonts and a full file selector, and wider VDI
coverage is still growing (see [GEM programs](#gem-programs)).

```sh
gemrun HELLO.TOS
gemrun -C ~/atari ~/atari/TOOLS/ARCHIVER.TTP -x FILES.ZIP
gemrun GAMES.MSA                      # runs the program on the disk, as A:
gemrun -a DISK1.ST 'A:\TOOLS\EDIT.PRG'
gemrun --help
```

From GEM Desktop, double-clicking a `.TOS` or `.TTP` file runs it in a
terminal window; double-clicking a `.PRG`, `.APP` or `.GTP` file runs it as
a GEM program with its own windows. A `.PRG` that is really a text program
shows nothing that way: rename it `.TOS`.

## Why Musashi

| Option | Licence | What it is | Fit |
| --- | --- | --- | --- |
| **Musashi** | MIT | A 68000–68040 CPU core only | Chosen: same licence as GEM Desktop, small, used by MAME for years, and leaves the OS to us |
| Hatari | GPL 2 | A whole ST: CPU, video, sound, floppies | Runs everything, but needs a TOS ROM (or EmuTOS) and is a whole machine in a window, not programs on our desktop. GPL would cover the combined program |
| ARAnyM | GPL 2 | A virtual Atari for FreeMiNT | Same licence issue; aimed at MiNT, not at single programs |
| EmuTOS | GPL 2 | A free TOS ROM replacement | Could run inside Musashi, but brings GPL and puts GEM in a 640×400 screen instead of real windows |

Musashi is vendored unchanged in `third_party/musashi` (upstream commit in
`UPSTREAM-COMMIT`). Our settings live in `src/tos/musashi_conf.h`, which
Musashi reads through its `MUSASHI_CNF` hook. Its FPU code includes
SoftFloat 2b, whose permissive licence asks that its notice is kept; it is.

## How it works

```
 Atari program (68000 code)          gemrun (C on the host)
 ──────────────────────────          ─────────────────────────────────
 move.w #9,-(sp)
 trap   #1          ───────────▶  vector $84 → stub in fake ROM
                                    ILLEGAL  → tos_illegal_hook()
                                              → gemdos_call(): Cconws
                                    RTE      ◀── D0 = result
 addq.l #6,sp       ◀───────────
```

* **CPU.** Musashi as a plain 68000 by default (`-c 68030` for TT/Falcon
  software). Odd-address word access raises an address error, as on an ST.
* **Traps.** Every OS entry point (TRAP #1 GEMDOS, #2 AES/VDI, #13 BIOS,
  #14 XBIOS, Line-A, and the crash vectors) points at a two-word stub in the
  fake ROM: `ILLEGAL` then `RTE`. Musashi passes every illegal instruction to
  `tos_illegal_hook()`; when it comes from the stub area the call is handled
  in C and the `RTE` returns to the program. An `ILLEGAL` anywhere else is a
  real one and bombs as it should.
* **Taking over vectors still works.** Programs that hook a trap with
  `Setexc` and chain to the old vector simply jump to our stub, with the
  frame on the stack exactly as TOS would have it.
* **Calling back into 68000 code** (Supexec today; AES callbacks and
  `Pexec` children use the same idea) pushes the address of a return stub
  and jumps; the routine's `RTS` lands on the stub, whose `RTE` finishes the
  original trap.
* **Processes.** `Pexec` saves the parent's CPU state, starts the child
  below the parent's frame on the supervisor stack, and restores the parent
  when the child calls `Pterm`, with the exit code in D0.
* **Crashes** print the classic bomb count and the address instead of
  taking the desktop down: `the program crashed: 5 bombs (division by zero)
  at $008106`.

### Memory map

| Address | What |
| --- | --- |
| `$000000`–`$0003FF` | Exception vectors |
| `$000400`–`$0005FF` | System variables (`_hz_200`, `_sysbase`, `_memtop`, `_p_cookies`, …) |
| `$001400` | Line-A variables |
| `$001900` | Cookie jar (`_CPU`, `_MCH` = ST, `_FPU`, `_VDO`, `GEMR`) |
| `$001A00` | Getbpb answers, and the mouse packet for the IKBD vector |
| `$004000`–`$007FFF` | Supervisor stack |
| `$008000`–screen | Program memory (Malloc, basepages) |
| top 32 KB of RAM | Screen memory (32000 bytes, any of the three resolutions) |
| `$E00000` | Fake ROM: OS header (says TOS 2.06), stubs, keyboard interrupt |
| `$FA0000`–`$FBFFFF` | Cartridge port: reads as 0 |
| `$FF8000`– | Hardware registers: see below |

Memory is 4 MB by default (`-m 1` to `-m 14`).

As on an ST, the 68000 gets a **bus error** (2 bombs) when it touches an
address where nothing is: past the end of memory, between the ROM and the
hardware registers, or the first 2 KB from user mode; and when it writes to
the ROM or the cartridge. Programs that probe for memory or hardware with
their own bus error handler see what they would on a real machine, and a
program that jumps into nowhere stops at once with a crash alert rather
than running on through empty memory.

### Files and drives

Drive `C:` is the program's folder unless `-C DIR` says otherwise; `-d X=DIR`
maps any other letter. Atari paths are matched against host names without
regard to case, so `C:\DATA\SCORES.DAT` finds `data/scores.dat`. Directory
listings only show names that fit 8.3, in capitals, as an ST would see them.

### Floppy disk images

Atari software is mostly kept as floppy disk images. gemrun, GEM Desktop
and the `gemdisk` tool read four kinds, and write changes back in the same
kind:

| Kind | What it is |
| --- | --- |
| `.ST` | Every sector, in order (raw) |
| `.MSA` | Magic Shadow Archiver: track by track, run-length packed |
| `.DIM` | FastCopy Pro: a 32-byte header, then every sector |
| `.STX` | Pasti: each track as the drive saw it, with sector timing |

`.STX` images open like the others and their files can be run, but the
copy protection on them is not emulated: the sectors are read as plain
data, so a protected game that checks its disk will not get past that
check (that needs a full-machine emulator like Hatari). Changes are written
back into the `.STX` in place, keeping its timing data, as long as every
sector on the disk is a plain one; a disk with protection sectors (missing,
duplicated or with deliberate errors) is read-only, and saying so is all
GEM Desktop and gemrun do when its files change.

* **In gemrun**, `-a IMAGE` (or `-d X=IMAGE`) makes the disk a drive.
  Given an image instead of a program, gemrun runs the program on it, as
  `A:`; if there are several, it lists them so you can name one
  (`gemrun -a GAMES.MSA 'A:\GAME2.PRG'`). The folder holding the image is
  `C:`. Files the program writes to the disk are saved back into the image
  when it finishes, unless the image is read-only.
* **On GEM Desktop**, an image shows as a floppy disk; double-click it to
  open it like a disk. You can copy files in and out, make folders and
  delete files; a second after the files stop changing they are written
  back into the image. Programs started from it see it as `A:`. Names are
  made to fit 8.3 in capitals, as on a real ST disk.
* **`gemdisk`** works from a terminal:

  ```sh
  gemdisk list GAMES.MSA            # what is on it
  gemdisk extract GAMES.MSA games/  # copy its files out
  gemdisk store GAMES.MSA games/    # replace its files with a folder's
  gemdisk new BLANK.ST              # a blank 720 KB disk (.st, .msa, .dim, .stx)
  ```

How it works: the image is read into memory as plain sectors, and its FAT12
file system (the same as a DOS floppy, with Atari boot sectors) is copied
out to a private folder, which gemrun maps as a drive and the desktop opens
as a window. Writing back rebuilds the disk's FAT and folders from that
folder, keeping the boot sector and volume label, and saves the image in
its own format. A disk that would be too full is left unchanged.

`tests/tos/DEMO.MSA` is a sample disk to try: it holds `GEMTEST.PRG`, a few
small TOS programs and a `README.TXT`, all built from this repository.

![A floppy image opened on the desktop](screenshots/floppy-image.png)

Programs that read the disk itself, such as virus killers and disk
utilities, can: `Floprd`, `Flopwr`, `Flopfmt`, `Flopver`, `Rwabs` and
`Getbpb` work on drives backed by an image. Sectors written that way are
saved into the image too (when files were also changed, the files win but
a new boot sector is kept). On GEM Desktop, gemrun is given the image as
well as its folder (`-r A=IMAGE`); it writes changed sectors straight into
the image when the program ends, and the desktop notices and reads the
disk again.

### The console

In a terminal, output goes through a VT52-to-ANSI translator, and the Atari
character set is turned into UTF-8 (accented letters, Hebrew, Greek and
maths symbols). Keys get ST scancodes, including arrows, Insert, Delete,
Help (Page Up), Undo (Page Down) and F1–F4. Piped input and output work, so
programs can be scripted and tested.

### The ST screen in a window

Programs started from GEM Desktop have no terminal, and many `.PRG` files
are not GEM programs at all: utilities with a text screen, and games that
draw straight into screen memory. GEM Desktop starts every `.PRG`, `.APP`
and `.GTP` with `gemrun -w`, and the first time such a program prints
through TOS or writes to screen memory, its screen appears in a window
(GEM programs, which call `appl_init`, get their own windows instead).

![A TOS program's screen in a window](screenshots/st-screen.png)
![A low-resolution program with its own palette and mouse pointer](screenshots/st-colour.png)

* **All three resolutions**: high (640×400 mono, the default), medium
  (640×200, 4 colours) and low (320×200, 16 colours), chosen with
  `Setscreen` or the shifter register. The window is always 640×400; low
  resolution pixels are doubled. Colours come from `Setpalette`, `Setcolor`
  or the palette registers, ST or STE.
* **Screen memory**: whatever `Physbase` points at is shown, so `Setscreen`
  page flipping works. The console is drawn into screen memory, VT52 and
  all, with the 8×16 font in high resolution and 8×8 in the others, so
  text and graphics mix as on an ST.
* **Keyboard**: keys typed into the window reach `Bconin`, `Crawcin`,
  `Cconis` and the rest; `Kbshift` sees Shift, Control and Alternate.
* **Mouse**: a program that sets the IKBD mouse vector (`Initmous`, or
  through `Kbdvbase`) gets relative mouse packets as the pointer moves over
  the window, with the buttons, from a keyboard interrupt, as on an ST.
  The desktop's pointer is hidden there, since such programs draw their own.
* **Vertical blank**: a handler the program puts at `$70` is called 50
  times a second.
* **Closing the window** ends the program.
* Some old utilities call `appl_init` and open a blank, borderless window
  over the whole desk to keep GEM off the screen, then draw on the screen
  themselves. That window is not shown; the ST screen is.

### Stuck and crashed programs

A program that makes no TOS calls for 8 seconds while it has a window gets
an alert: *"… is not responding. Wait for it, or quit it?"*. Wait asks again
30 seconds later; Quit ends it, and gemrun logs where it was (the program
counter and the last hardware register it read). Run from a terminal, it
just says so once. A crash also shows an alert when the program has a window,
rather than vanishing. The alert draws one bomb for each bomb, as an ST did,
and gemrun's log gives the program counter, whether the program was in
user or supervisor mode, and the code it stopped at.

GEM Desktop starts only one copy of each program: double-clicking a program
that is already running (or stuck) says so instead of starting another.

### Hardware registers

There is no emulated hardware, but a few registers that programs poll in a
loop give answers that move on, so the loop ends: the keyboard ACIA says it
is ready to send, the video address counter sweeps the screen, the MFP
timer data registers count down, and GPIP says there is a mono monitor.
The video base and shifter resolution registers and the palette work.
Everything else reads as 0 and ignores writes.

## What works

| Area | Status |
| --- | --- |
| PRG/TOS/TTP loader | Header, relocation, BSS, basepage, command line, fast-load flag |
| GEMDOS console | Cconin, Cconout, Cconws, Cconrs, Cconis, Crawio, Crawcin, Cnecin |
| GEMDOS files | Fopen, Fcreate, Fclose, Fread, Fwrite, Fseek, Fdelete, Frename, Fattrib, Fdatime, Fdup, Fforce, Fsfirst, Fsnext, Fsetdta, Fgetdta |
| GEMDOS folders/drives | Dsetdrv, Dgetdrv, Dsetpath, Dgetpath, Dcreate, Ddelete, Dfree |
| GEMDOS memory | Malloc, Mxalloc, Mfree, Mshrink |
| GEMDOS processes | Pexec (modes 0, 3, 4, 5, 6, 7), Pterm0, Pterm, Ptermres, Super |
| GEMDOS misc | Sversion, Tgetdate, Tgettime |
| BIOS | Bconstat, Bconin, Bconout, Setexc, Tickcal, Drvmap, Kbshift, Rwabs, Getbpb (on floppy images) |
| XBIOS | Initmous, Physbase, Logbase, Getrez, Setscreen, Setpalette, Setcolor, Floprd, Flopwr, Flopfmt, Flopver, Supexec, Random, Gettime, Keytbl, Iorec, Kbdvbase, Vsync, and harmless answers for the rest |
| Interrupts | Vertical blank (a handler at `$70`), and the keyboard interrupt for mouse packets |
| Line-A | `$A000` init returns the tables; mouse show/hide accepted |
| AES/VDI | See [GEM programs](#gem-programs); without a display, GEM programs are told there is no GEM |

`meson test` runs `tests/tos/run-tests.sh`, which runs small Atari programs
built from `tests/tos/src` (a hello world, a crash, keyboard input, and a
test program that checks about 35 GEMDOS/BIOS/XBIOS behaviours, including
`Super`, `Supexec` and `Pexec`), on both a 68000 and a 68030. The built
programs are checked in; rebuilding them needs `gcc-m68k-linux-gnu`
(`tests/tos/src/build.sh`).

## GEM programs

![A GEM program's menus on the desktop's menu bar](screenshots/gem-program.png)

![A resource dialog from the same program](screenshots/gem-dialog.png)

When gemrun finds a Wayland display it is also a Wayland client, and GEM
calls (TRAP #2) are answered by an AES and a VDI written in C:

* **Each GEM window is a desktop window.** `wind_create`/`wind_open` make
  an xdg toplevel, and GEM Desktop draws its frame (close box, title, full
  box), so the close box arrives as `WM_CLOSED`, the full box as
  `WM_FULLED`, a resize as `WM_SIZED` and a click on a window behind as
  `WM_TOPPED`. gemrun draws the info line and the scroll bars and sliders
  inside the window, and turns clicks on them into `WM_ARROWED`,
  `WM_VSLID` and `WM_HSLID`.
* **One virtual screen.** GEM programs draw in screen coordinates and clip
  to the rectangle list from `wind_get(WF_FIRSTXYWH)`. Each window keeps its
  place on a virtual screen as big as the real one, and every VDI call is
  drawn with cairo into the window (or dialog) it falls in. The VDI reports
  16 colours in 4 planes, like an ST in low resolution with more pixels,
  with the ST's standard palette.
* **Menus on the desktop's menu bar.** `menu_bar` hands the program's menu
  tree to GEM Desktop through a small Wayland protocol of ours,
  `protocols/gem-menu-unstable-v1.xml`. While one of the program's windows
  is in front, its titles replace the desktop's own; picking an item sends
  `MN_SELECTED` back. Shortcuts written in the menu (`^Q`) are shown as
  `Ctrl+Q`. The desk accessory slots in the first menu are left out.
* **Dialogs and alerts** are small windows of their own, centred over the
  program's window and kept in front of it while they are open. `form_alert` shows
  the alert with its icon and buttons; `objc_draw` and `form_do` draw
  resource trees loaded with `rsrc_load` and handle text fields, radio
  buttons, default and exit buttons, Return and Undo.
* **Mouse and keyboard** arrive as GEM events (`evnt_multi`,
  `evnt_button`, `evnt_keybd`, double clicks, wheel as arrow messages), and
  keys carry ST scancodes and the Atari character set.

| Area | Status |
| --- | --- |
| appl | init, exit, find, read, write |
| evnt | keybd, button, mouse, mesag, timer, multi, dclick |
| menu | bar, icheck, ienable, tnormal, text, register |
| objc | add, delete, draw, find, offset, order, edit, change; USERDEF objects are drawn by the program's own routine |
| form | do, dial, alert, error, center |
| graf | handle, mouse, mkstate, dragbox, rubberbox, slidebox, watchbox |
| wind | create, open, close, delete, get, set, find, update, calc, new |
| rsrc | load, free, gaddr, saddr, obfix; resources built into a program (through `ap_ptree`) work too |
| fsel | input, exinput, with a selector of its own (see [The file selector](#the-file-selector)) |
| scrp, shel | read and write the clipboard path; shel_read gives the program's own name |
| VDI output | lines (widths, dashes), markers, fill area, bars, circles, ellipses, arcs, pies, rounded boxes, text with alignment and effects, justified text |
| VDI attributes | colours, fill styles and patterns, user patterns, writing modes, clipping |
| VDI raster | `vro_cpyfm`, `vrt_cpyfm` and `vr_trnfm` with planar memory forms |
| VDI text | `vst_load_fonts`, `vqt_name`, `vst_font`, `vst_point`, `vst_height`, `vst_effects`, `vst_rotation`, `vst_alignment`, `v_justified` |
| VDI queries | extended inquire, text extent and width, font info, colours, mouse and keys |

`tests/tos/GEMTEST.PRG` (source in `tests/tos/src/gemtest.c`, resource built
by `mkrsc.py`) is a small GEM program with a menu bar, windows, drawing,
clicks, typing, a dialog, alerts and the file selector. `meson test` runs it on a headless GEM
Desktop as the `gem` test.

### Fonts

Font 1 is the system font: monospaced, in the cells the AES uses (8×16
at 10 point). `vst_load_fonts` adds three GDOS fonts, which `vqt_name`
lists and `vst_font` picks:

| Id | Name | Drawn with |
| --- | --- | --- |
| 2 | Swiss | the system's sans-serif font |
| 14 | Dutch | the system's serif font |
| 15 | Typewriter | the system's monospaced font |

They come from fontconfig, so they are whatever fonts the Pi has for those
families (usually DejaVu). They are proportional and come in any size;
10 point is 16 pixels, as with the system font. Bold and italic use the
font's real bold and italic faces. The other effects (light, underlined,
outlined and shadowed) and the four rotations (0, 90, 180 and 270
degrees) work with every font. `v_justified` spreads text over the given
width, between words or between letters. `vqt_extent`, `vqt_width`,
`vqt_fontinfo` and `vqt_attributes` measure the font in use, and
`vqt_extent` turns its box with the text.

![GEM fonts](screenshots/gem-fonts.png)

`tests/tos/FONTS.PRG` (source in `tests/tos/src/fonts.c`) draws the
picture above, and it checks the sizes the VDI reports. It runs as part of
the `gem` test.

### The file selector

`fsel_input` and `fsel_exinput` show a selector in the desktop's style:

- **Drives:** every drive the program has is listed down the left, with the
  name of the folder or disk image behind it. On a disk opened on GEM
  Desktop, for example, A: is the disk.
- **Files:** the folder's files are listed with icons for folders,
  programs and other files, and with their sizes and dates.
- **Scrolling:** the scroll bar's thumb drags, a click above or below it
  moves a page, and the mouse wheel scrolls.
- **Folder field:** this holds the folder and the pattern (`C:\GAMES\*.PRG`).
  Click it, or press Tab, to type in another folder or pattern.
- **Keys:** typing a name jumps to it, and the up and down arrows choose.
  Return opens a folder or picks the file, Backspace in an empty name goes
  up a folder, and Escape or Undo cancels.
- **Last folder:** when a program gives no folder, the selector starts
  where the last one ended.

![The file selector](screenshots/file-selector.png)

### Still to come

- Line-A drawing. (Programs that draw straight into screen memory now
  get [the ST screen in a window](#the-st-screen-in-a-window).)
- Desk accessories, and running more than one GEM program as one GEM
  "session".
- Window placement: Wayland lets the desktop choose where windows go, so a
  program's requested position is not always where its window appears.

## Not done yet

- Line-A drawing, and the GEM parts listed under "Still to come".
- Hardware access (sound chip, blitter, MFP timer interrupts, the
  keyboard through the ACIA, joysticks). Programs that drive the hardware
  directly, such as most demos and many games, need a full-machine emulator
  like Hatari. Games that use TOS for their keys and mouse, and draw into
  screen memory, can run.
- Long file names and Pexec `ARGV` passing; command lines are cut to 125
  characters.
- Raw disk access works only on floppy images, not on folders, and there
  is no floppy controller: programs that program the FDC themselves (copy
  protection, fast loaders) do not work.
