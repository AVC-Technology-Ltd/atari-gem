# Running Atari ST programs (gemrun)

`gemrun` runs Atari ST programs on Linux, in the way Wine runs Windows
programs: the program's own 68000 code runs on an emulated CPU, and the
operating system it calls (TOS) is reimplemented natively in C. No Atari
ROM image is needed or used.

This first version runs **TOS programs**: the text-mode `.TOS` and `.TTP`
programs that use GEMDOS, the BIOS and the XBIOS. **GEM programs** (`.PRG`
and `.APP` with windows and menus) are the next stage; they start, are told
there is no GEM yet, and most of them quit politely.

```sh
gemrun HELLO.TOS
gemrun -C ~/atari ~/atari/TOOLS/ARCHIVER.TTP -x FILES.ZIP
gemrun --help
```

From GEM Desktop, double-clicking a `.TOS`, `.TTP`, `.PRG` or `.APP` file
runs it in a terminal window.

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
| AES/VDI | Answers that there is no GEM yet |

`meson test` runs `tests/tos/run-tests.sh`, which runs small Atari programs
built from `tests/tos/src` (a hello world, a crash, keyboard input, and a
test program that checks about 35 GEMDOS/BIOS/XBIOS behaviours, including
`Super`, `Supexec` and `Pexec`), on both a 68000 and a 68030. The built
programs are checked in; rebuilding them needs `gcc-m68k-linux-gnu`
(`tests/tos/src/build.sh`).

## Next: GEM programs in real windows

The plan for stage 2, so GEM programs show up as ordinary GEM Desktop
windows rather than inside an emulated 640×400 screen:

1. **gemrun becomes a Wayland client** when a display is there, and stays a
   terminal program when not.
2. **AES windows are xdg-toplevels.** `wind_create`/`wind_open` make a
   toplevel; the compositor already draws the GEM frame (close box, title,
   full box, size box), so a click on the close box arrives as `WM_CLOSED`,
   a drag of the size box as `WM_SIZED`, and so on. Scroll bars and sliders
   are drawn by gemrun in the window's surface with the desktop's own
   drawing code, so the look matches.
3. **One virtual screen for VDI.** GEM programs draw in screen coordinates
   and clip to the rectangle list from `wind_get(WF_FIRSTXYWH)`. gemrun
   keeps a virtual screen as big as the real one; each VDI call is clipped
   to every window's work area and drawn with cairo into that window's
   buffer. Programs that draw straight into screen memory get a fallback
   window showing the whole virtual screen.
4. **Menus on the real menu bar.** `menu_bar` hands the program's menu to
   GEM Desktop through a small private Wayland protocol, so the program's
   menus replace the desktop's while its window is on top, as they did on
   the ST.
5. **Dialogs and alerts.** `form_alert` uses the desktop's own alert boxes;
   `objc_draw`/`form_do` draw resource trees from `.RSC` files with the same
   look.
6. **Fonts.** The system font is drawn with Pango at ST sizes (8×16 and 8×8
   cells) so text lines up the way programs expect; no Atari font files are
   used.

Roughly in order: AES application and event basics (`appl_*`, `evnt_*`),
VDI output (lines, fills, text, raster copy), windows, menus, resources and
dialogs, then the file selector (backed by the desktop's own).

## Not done yet

- GEM programs (see above), and Line-A drawing.
- Hardware access (sound chip, blitter, MFP timers, interrupts). Programs
  that drive the hardware directly, such as most games and demos, need a
  full-machine emulator like Hatari.
- Long file names and Pexec `ARGV` passing; command lines are cut to 125
  characters.
- Floppy and raw disk access (`Rwabs`, `Floprd`) report "drive not ready".
