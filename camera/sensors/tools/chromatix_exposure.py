#!/usr/bin/env python3
#
# Copyright (C) 2027 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
"""
Give a libchromatix of the IMX135 the exposure table of another resolution.

The table lists pairs of a gain (256 is 1x) and a line count, in steps of 3%.
The AEC picks the exposures from it, so that its highest line count also limits
the frame rate. Keep the steps of the table, but let the line count grow to
"lines", and the gain from there on to "gain".

    chromatix_exposure.py libchromatix_imx135_default_video.so lines gain
"""

import struct
import sys

DATA = 0x1000           # the file offset of load_chromatix's data
LAST = 13804 + 2        # the number of entries the AEC uses
COUNT = 13812           # the number of entries filled in
TABLE = 13816
ENTRIES = 404
MAX_INDEX = (17980, 18032)
STEP = 1.03


def main():
    path, lines, max_gain = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    d = bytearray(open(path, 'rb').read())
    old = [struct.unpack_from('<2i', d, DATA + TABLE + 8 * i) for i in range(ENTRIES)]
    table = []
    for gain, line in old:
        if line >= min(lines, max(l for g, l in old)):
            break
        table.append((gain, line))
    gain, line = table[-1]
    while round(line * STEP) < lines:
        line = round(line * STEP)
        table.append((gain, line))
    gain = round(gain * line * STEP / lines)
    while gain < max_gain and len(table) < ENTRIES - 1:
        table.append((gain, lines))
        gain = round(gain * STEP)
    table.append((max_gain, lines))
    if len(table) >= ENTRIES or table[0][0] != 256:
        raise ValueError('the table does not fit')

    struct.pack_into('<H', d, DATA + LAST, len(table))
    struct.pack_into('<i', d, DATA + COUNT, len(table))
    for o in MAX_INDEX:
        struct.pack_into('<i', d, DATA + o, len(table) - 1)
    for i in range(ENTRIES):
        struct.pack_into('<2i', d, DATA + TABLE + 8 * i, *(table[i] if i < len(table) else (0, 0)))
    open(path, 'wb').write(d)


if __name__ == '__main__':
    main()
