# Musashi

The Motorola 680x0 CPU emulator by Karl Stenerud, from
https://github.com/kstenerud/Musashi at the commit in `UPSTREAM-COMMIT`.
gemrun uses it to run Atari ST programs (see `docs/TOS-PROGRAMS.md`).

The files here are as upstream, with one change: bus errors. Upstream only
stacks the 68010's bus error frame; gemrun needs the 68000's (the same
short frame as an address error), and a way to raise one for a given
address from a memory callback, `m68k_pulse_bus_error_at()`. Both are
marked "gemrun" in `m68kcpu.h`, `m68kcpu.c` and `m68k.h`. Only the files
needed to build are kept (the test suites and examples are left out). gemrun's settings are
in `src/tos/musashi_conf.h`, which Musashi reads instead of `m68kconf.h`
through its `MUSASHI_CNF` define; `m68kconf.h` is kept for its defaults.
`m68kops.c` and `m68kops.h` are generated from `m68k_in.c` by `m68kmake`
during the build.

## Licences

Musashi is under the MIT licence (see the top of `m68kcpu.c` and
`readme.txt`):

> Copyright © 1998-2001 Karl Stenerud
>
> Permission is hereby granted, free of charge, to any person obtaining a
> copy of this software and associated documentation files (the
> "Software"), to deal in the Software without restriction, including
> without limitation the rights to use, copy, modify, merge, publish,
> distribute, sublicense, and/or sell copies of the Software, and to permit
> persons to whom the Software is furnished to do so, subject to the
> following conditions:
>
> The above copyright notice and this permission notice shall be included
> in all copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
> OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
> MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
> NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
> DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
> OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
> USE OR OTHER DEALINGS IN THE SOFTWARE.

The `softfloat/` folder, used by Musashi's FPU emulation, is John R.
Hauser's SoftFloat Release 2b as adapted for MAME. Its licence allows use
and derivative works, including commercial ones, as long as its notice is
kept; the full notice is at the top of `softfloat/softfloat.c` and in
`softfloat/README.txt`.
