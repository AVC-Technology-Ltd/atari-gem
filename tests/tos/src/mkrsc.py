#!/usr/bin/env python3
# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Builds GEMTEST.RSC, the resource file for the GEM test program: a menu
# tree and a dialog, in the standard GEM resource format (big-endian).
# usage: mkrsc.py OUTPUT
import struct
import sys

G_BOX, G_TEXT, G_BOXTEXT, G_IMAGE, G_USERDEF, G_IBOX, G_BUTTON = 20, 21, 22, 23, 24, 25, 26
G_BOXCHAR, G_STRING, G_FTEXT, G_FBOXTEXT, G_ICON, G_TITLE = 27, 28, 29, 30, 31, 32
SELECTABLE, DEFAULT, EXIT, EDITABLE, RBUTTON, LASTOB = 1, 2, 4, 8, 16, 32
SELECTED, CROSSED, CHECKED, DISABLED, OUTLINED, SHADOWED = 1, 2, 4, 8, 16, 32
TEXT_TYPES = (G_STRING, G_BUTTON, G_TITLE)
TED_TYPES = (G_TEXT, G_BOXTEXT, G_FTEXT, G_FBOXTEXT)


class Obj:
    def __init__(self, kind, x, y, w, h, spec=0, flags=0, state=0, children=()):
        self.kind, self.x, self.y, self.w, self.h = kind, x, y, w, h
        self.spec, self.flags, self.state = spec, flags, state
        self.children = list(children)


def flatten(root):
    """Objects in GEM order (parent before children), with links set."""
    out = []

    def walk(o):
        o.index = len(out)
        out.append(o)
        for c in o.children:
            walk(c)

    walk(root)
    for o in out:
        o.head = o.children[0].index if o.children else -1
        o.tail = o.children[-1].index if o.children else -1
        for a, b in zip(o.children, o.children[1:]):
            a.next = b.index
        if o.children:
            o.children[-1].next = o.index
    root.next = -1
    out[-1].flags |= LASTOB
    return out


def menu_tree():
    titles = [" Desk ", " File ", " Options "]
    menus = [
        ["  About GEM Test...  ", ("-" * 21, DISABLED)] +
        [("  Desk Accessory %d  " % i) for i in range(1, 7)],
        ["  New Window      ^N", "  Dialog...       ^D", "  Alert...        ^A",
         ("-" * 20, DISABLED), "  Quit            ^Q"],
        [("  Show Grid", 0, CHECKED), "  Big Dots", ("  Print", DISABLED)],
    ]
    x = 0
    title_objs = []
    for t in titles:
        title_objs.append(Obj(G_TITLE, x, 0, len(t), 0x301, t))
        x += len(t)
    active = Obj(G_IBOX, 2, 0, x, 0x301, 0, children=title_objs)
    bar = Obj(G_BOX, 0, 0, 80, 0x201, 0x00001100, children=[active])
    boxes = []
    tx = 2
    for t, items in zip(titles, menus):
        width = max(len(i if isinstance(i, str) else i[0]) for i in items)
        objs = []
        for n, it in enumerate(items):
            if isinstance(it, str):
                it = (it, 0)
            text, state = it[0], it[1] | (it[2] if len(it) > 2 else 0)
            objs.append(Obj(G_STRING, 0, n, width, 1, text.ljust(width), state=state))
        boxes.append(Obj(G_BOX, tx, 0, width, len(items), 0x00FF1100, children=objs))
        tx += len(t)
    screen = Obj(G_IBOX, 0, 0x301, 80, 19, 0, children=boxes)
    return Obj(G_IBOX, 0, 0, 80, 25, 0, children=[bar, screen])


def dialog_tree():
    ted = ("@" + "_" * 19, "Name: " + "_" * 20, "X" * 20)
    radios = Obj(G_IBOX, 2, 7, 34, 1, 0, children=[
        Obj(G_BUTTON, 0, 0, 10, 1, "Red", SELECTABLE | RBUTTON, SELECTED),
        Obj(G_BUTTON, 12, 0, 10, 1, "Green", SELECTABLE | RBUTTON),
        Obj(G_BUTTON, 24, 0, 10, 1, "Blue", SELECTABLE | RBUTTON),
    ])
    return Obj(G_BOX, 0, 0, 38, 12, 0x00021100, state=OUTLINED, children=[
        Obj(G_STRING, 2, 1, 30, 1, "Tell gemrun about yourself"),
        Obj(G_FTEXT, 2, 3, 26, 1, ted, EDITABLE),
        Obj(G_STRING, 2, 5, 18, 1, "Favourite colour:"),
        radios,
        Obj(G_BUTTON, 14, 10, 10, 1, "Cancel", SELECTABLE | EXIT),
        Obj(G_BUTTON, 26, 10, 10, 1, "OK", SELECTABLE | DEFAULT | EXIT),
    ])


def build(trees):
    flat = [flatten(t) for t in trees]
    data = bytearray(36)
    pending = []           # (offset in data, what) for pointers

    def put_string(s):
        off = len(data)
        data.extend(s.encode("latin-1") + b"\0")
        return off

    # strings first
    str_off = {}
    for objs in flat:
        for o in objs:
            if o.kind in TEXT_TYPES:
                str_off[id(o)] = put_string(o.spec)
            elif o.kind in TED_TYPES:
                str_off[id(o)] = [put_string(s) for s in o.spec]
    if len(data) & 1:
        data.append(0)
    # TEDINFOs
    ted_base = len(data)
    nted = 0
    ted_off = {}
    for objs in flat:
        for o in objs:
            if o.kind in TED_TYPES:
                p = str_off[id(o)]
                ted_off[id(o)] = len(data)
                data.extend(struct.pack(">3l8h", p[0], p[1], p[2], 3, 6, 0,
                                        0x1180, 0, 1, len(o.spec[0]) + 1,
                                        len(o.spec[1]) + 1))
                nted += 1
    # objects
    obj_base = len(data)
    tree_off = []
    nobs = 0
    for objs in flat:
        tree_off.append(len(data))
        for o in objs:
            if o.kind in TEXT_TYPES:
                spec = str_off[id(o)]
            elif o.kind in TED_TYPES:
                spec = ted_off[id(o)]
            else:
                spec = o.spec
            data.extend(struct.pack(">3h3HL4H", o.next, o.head, o.tail, o.kind,
                                    o.flags, o.state, spec & 0xFFFFFFFF,
                                    o.x, o.y, o.w, o.h))
            nobs += 1
    trindex = len(data)
    for off in tree_off:
        data.extend(struct.pack(">L", off))
    size = len(data)
    data[0:36] = struct.pack(">18H", 0, obj_base, ted_base, size, size,
                             size, 36, size, size, trindex, nobs, len(trees),
                             nted, 0, 0, 0, 0, size)
    return bytes(data)


if __name__ == "__main__":
    with open(sys.argv[1], "wb") as f:
        f.write(build([menu_tree(), dialog_tree()]))
