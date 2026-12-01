# Copyright (c) 2026 AVC Technology Ltd
# SPDX-License-Identifier: MIT
#
# Checks a recording made with GEMRUN_SOUND_FILE (raw s16 stereo, 44.1 kHz)
# by run-tests.sh: soundcheck.py digi|quiet|stereo FILE
import sys, array
kind, path = sys.argv[1], sys.argv[2]
a = array.array('h'); a.frombytes(open(path, 'rb').read())
if sys.byteorder == 'big': a.byteswap()
L, R = a[0::2], a[1::2]
# skip the first 0.15 s (the chip settling) and look at the next 0.3 s
L, R = L[6615:6615 + 13230], R[6615:6615 + 13230]
if len(L) < 13230:
    print('too short'); sys.exit(1)
if kind == 'digi':
    x = sum(1 for i in range(1, len(L)) if (L[i-1] < 0) != (L[i] < 0))
    hz = x / 2 / 0.3
    print('%.0f Hz' % hz); sys.exit(0 if 900 < hz < 1100 else 1)
if kind == 'quiet':
    peak = max(max(map(abs, L)), max(map(abs, R)))
    print('peak', peak); sys.exit(0 if peak < 100 else 1)
if kind == 'stereo':
    ml, mr = sum(L) / len(L), sum(R) / len(R)
    print('left %.0f right %.0f' % (ml, mr)); sys.exit(0 if ml > 2000 and mr < -2000 else 1)
