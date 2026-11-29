#!/usr/bin/env python3
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
"""Make a GEMDOS .PRG/.TOS file from the same program linked at two bases.

usage: mkprg.py IMAGE_AT_0 IMAGE_AT_16MB END_HEX TEXTDATA_END_HEX OUTPUT

Every longword that differs by exactly 16 MB between the two images is an
absolute address, so it goes into the relocation table.
"""
import struct
import sys

DELTA = 0x1000000


def main():
    a = open(sys.argv[1], "rb").read()
    b = open(sys.argv[2], "rb").read()
    end = int(sys.argv[3], 16)
    textdata = int(sys.argv[4], 16)
    out = sys.argv[5]
    if len(a) != len(b):
        sys.exit("images differ in size")
    if len(a) > textdata:
        sys.exit("image is %d bytes, expected %d" % (len(a), textdata))
    # objcopy leaves off the alignment padding at the end; put it back.
    a += bytes(textdata - len(a))
    b += bytes(textdata - len(b))

    # A 16 MB shift changes only the top byte of each address, so the first
    # differing byte is where the longword starts.
    relocs = []
    i = 0
    while i < len(a):
        if a[i] != b[i]:
            if i & 1 or i + 4 > len(a):
                sys.exit("odd difference at offset %d" % i)
            va, = struct.unpack(">I", a[i:i + 4])
            vb, = struct.unpack(">I", b[i:i + 4])
            if vb - va != DELTA:
                sys.exit("unexpected difference at offset %d" % i)
            relocs.append(i)
            i += 4
        else:
            i += 1

    table = bytearray()
    if relocs:
        table += struct.pack(">I", relocs[0])
        for prev, cur in zip(relocs, relocs[1:]):
            gap = cur - prev
            while gap > 254:
                table.append(1)
                gap -= 254
            table.append(gap)
        table.append(0)
    else:
        table += struct.pack(">I", 0)

    bss = end - textdata
    header = struct.pack(">HIIIIIIH", 0x601A, len(a), 0, bss, 0, 0, 0, 0)
    with open(out, "wb") as f:
        f.write(header + a + table)
    print("%s: %d bytes of code and data, %d of BSS, %d relocations"
          % (out, len(a), bss, len(relocs)))


main()
