#!/usr/bin/env python3
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Checks a screen gemrun saved (GEMRUN_SCREEN_FILE, 640x400 PPM) for what
# a TOSTEST video mode drew.
# usage: screencheck.py raster|scroll file.ppm
import sys


def load(path):
    with open(path, "rb") as f:
        data = f.read()
    head = data.split(b"\n", 3)
    if head[0] != b"P6" or head[1] != b"640 400":
        sys.exit("not a 640x400 PPM")
    pix = head[3]
    return lambda x, y: tuple(pix[(y * 640 + x) * 3:(y * 640 + x) * 3 + 3])


def raster(px):
    # line i has colour 0 = $0RGB with R = i & 7, G = (i >> 3) & 7, B = i >> 6
    good = 0
    for i in range(200):
        want = tuple(v * 255 // 7 for v in (i & 7, (i >> 3) & 7, (i >> 6) & 7))
        if px(100, 2 * i) == want and px(500, 2 * i + 1) == want:
            good += 1
    print(f"{good} of 200 lines have their own colour")
    return good >= 198


def scroll(px):
    good = 0
    for y in range(200):
        lit = [x for x in range(640) if px(x, 2 * y) != (0, 0, 0)]
        if lit == [32, 33]:
            good += 1
    print(f"{good} of 200 lines show the pixel scrolled to x 16")
    return good == 200


px = load(sys.argv[2])
ok = {"raster": raster, "scroll": scroll}[sys.argv[1]](px)
sys.exit(0 if ok else 1)
