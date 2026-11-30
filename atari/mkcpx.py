#!/usr/bin/env python3
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
"""Put a CPX header in front of a GEMDOS program, making a CPX module.

usage: mkcpx.py NAME PROGRAM OUTPUT

NAME picks the module's title, id, version and icon from MODULES below.
The header is XControl's: 512 bytes, big-endian.
"""
import struct
import sys

CPX_SETONLY, CPX_BOOTINIT, CPX_RESIDENT = 1, 2, 4

DESKTOP_ICON = """
................................
..############################..
..#..........................#..
..#.##########################..
..#..........................#..
..############################..
..#..........................#..
..#..####.............####...#..
..#..#..#.............#..#...#..
..#..####.............####...#..
..#..........................#..
..#..####....................#..
..#..#..#.......#########....#..
..#..####.......#.......##...#..
..#.............#.......#.#..#..
..#.............#.......####.#..
..#.............#..........#.#..
..#.............############.#..
..#..........................#..
..############################..
...............####.............
.............########...........
..........##############........
................................
"""

CLOCK_ICON = """
................................
............########............
.........###...##...###.........
.......##......##......##.......
......#........##........#......
.....#.........##.........#.....
....#..........##..........#....
....#..........##..........#....
...#...........##...........#...
...#...........##...........#...
...##..........##..........##...
...###.........####......####...
...##..........######......##...
...#.............####.......#...
...#...............###......#...
....#................##....#....
....#.......................#...
.....#.....................#....
......#.........##........#.....
.......##.......##.....##.......
.........###.........###........
............#########...........
................................
................................
"""

MODULES = {
    "desktop": dict(id=b"GDsk", version=0x0100, flags=0,
                    icon_text="Desktop", title="GEM Desktop",
                    icon=DESKTOP_ICON, i_color=0x4000, t_color=0x1000),
    "clock": dict(id=b"GClk", version=0x0100, flags=0,
                  icon_text="Clock", title="Clock",
                  icon=CLOCK_ICON, i_color=0x1000, t_color=0x1000),
}


def icon_words(art):
    rows = [r for r in art.strip("\n").split("\n")]
    if len(rows) != 24 or any(len(r) != 32 for r in rows):
        sys.exit("icons are 32 x 24: got %d rows of %s" %
                 (len(rows), sorted(set(len(r) for r in rows))))
    words = []
    for r in rows:
        bits = int(r.replace("#", "1").replace(".", "0"), 2)
        words += [bits >> 16, bits & 0xFFFF]
    return words


def text(s, n):
    b = s.encode("ascii")[:n - 1]
    return b + bytes(n - len(b))


def main():
    name, prg, out = sys.argv[1:4]
    m = MODULES.get(name)
    if not m:
        sys.exit("no CPX header details for %s in mkcpx.py" % name)
    hdr = struct.pack(">HH4sH", 100, m["flags"], m["id"], m["version"])
    hdr += text(m["icon_text"], 14)
    hdr += struct.pack(">48H", *icon_words(m["icon"]))
    hdr += struct.pack(">H", m["i_color"])
    hdr += text(m["title"], 18)
    hdr += struct.pack(">H", m["t_color"])
    hdr += bytes(64 + 306)
    assert len(hdr) == 512, len(hdr)
    with open(prg, "rb") as f:
        body = f.read()
    with open(out, "wb") as f:
        f.write(hdr + body)


if __name__ == "__main__":
    main()
