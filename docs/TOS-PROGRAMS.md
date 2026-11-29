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
programs work, and wider VDI coverage, fonts and the file selector are
still growing (see [GEM programs](#gem-programs)).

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
| `$004000`–`$007FFF` | Supervisor stack |
| `$008000`–screen | Program memory (Malloc, basepages) |
| top 32 KB of RAM | Screen buffer, 640×400 mono |
| `$E00000` | Fake ROM: OS header (says TOS 2.06), stubs |
| `$FF8000`– | Hardware registers: read as 0, writes ignored |

Memory is 4 MB by default (`-m 1` to `-m 14`).

### Files and drives

Drive `C:` is the program's folder unless `-C DIR` says otherwise; `-d X=DIR`
maps any other letter. Atari paths are matched against host names without
regard to case, so `C:\DATA\SCORES.DAT` finds `data/scores.dat`. Directory
listings only show names that fit 8.3, in capitals, as an ST would see them.

### Floppy disk images

Atari software is mostly kept as floppy disk images. gemrun, GEM Desktop
and the `gemdisk` tool read three kinds, and write changes back in the same
kind:

| Kind | What it is |
| --- | --- |
| `.ST` | Every sector, in order (raw) |
| `.MSA` | Magic Shadow Archiver: track by track, run-length packed |
| `.DIM` | FastCopy Pro: a 32-byte header, then every sector |

`.STX` (Pasti) images of copy-protected disks are not supported: they hold
the disk's low-level timing, which only a full-machine emulator like Hatari
can use.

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
  gemdisk new BLANK.ST              # a blank 720 KB disk (.st, .msa, .dim)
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

### The console

Output goes through a VT52-to-ANSI translator, and the Atari character set
is turned into UTF-8 (accented letters, Hebrew, Greek and maths symbols).
Keys get ST scancodes, including arrows, Insert, Delete, Help (Page Up),
Undo (Page Down) and F1–F4. Piped input and output work, so programs can be
scripted and tested.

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
| BIOS | Bconstat, Bconin, Bconout, Setexc, Tickcal, Drvmap, Kbshift; disks report "not ready" |
| XBIOS | Physbase, Logbase, Getrez, Supexec, Random, Gettime, Keytbl, Iorec, Kbdvbase, Vsync, and harmless answers for the rest |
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
| objc | add, delete, draw, find, offset, order, edit, change |
| form | do, dial, alert, error, center |
| graf | handle, mouse, mkstate, dragbox, rubberbox, slidebox, watchbox |
| wind | create, open, close, delete, get, set, find, update, calc, new |
| rsrc | load, free, gaddr, saddr, obfix |
| fsel | input, with a simple dialog of its own |
| scrp, shel | read and write the clipboard path; shel_read gives the program's own name |
| VDI output | lines (widths, dashes), markers, fill area, bars, circles, ellipses, arcs, pies, rounded boxes, text with alignment and effects, justified text |
| VDI attributes | colours, fill styles and patterns, user patterns, writing modes, clipping |
| VDI raster | `vro_cpyfm`, `vrt_cpyfm` and `vr_trnfm` with planar memory forms |
| VDI queries | extended inquire, text extent and width, font info, colours, mouse and keys |

`tests/tos/GEMTEST.PRG` (source in `tests/tos/src/gemtest.c`, resource built
by `mkrsc.py`) is a small GEM program with a menu bar, windows, drawing,
clicks, typing, a dialog and alerts. `meson test` runs it on a headless GEM
Desktop as the `gem` test.

### Still to come

- Fonts other than the system font (GDOS), and text sizes beyond the
  8×8 and 8×16 cells.
- A richer file selector backed by the desktop's own folders.
- Programs that draw straight into screen memory or use Line-A drawing,
  which need a window showing the whole virtual screen.
- Desk accessories, and running more than one GEM program as one GEM
  "session".
- Window placement: Wayland lets the desktop choose where windows go, so a
  program's requested position is not always where its window appears.

## Not done yet

- Line-A drawing, and the GEM parts listed under "Still to come".
- Hardware access (sound chip, blitter, MFP timers, interrupts). Programs
  that drive the hardware directly, such as most games and demos, need a
  full-machine emulator like Hatari.
- Long file names and Pexec `ARGV` passing; command lines are cut to 125
  characters.
- Raw disk access (`Rwabs`, `Floprd`) reports "drive not ready", even for
  floppy images: programs see their files, not their sectors.
