#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Draw the IPC plugin's toolbar icons: two pads joined by a track, one colour per action.

  python3 tools/plugin_icons.py [FOLDER]      default: kicad_plugin/hyperroute_ipc

Writes <action>_24.png and <action>_48.png for each action. KiCad 10 shows no toolbar button
for a plugin action without an icon, so the icons are part of the plugin; they are committed,
and tests/python/test_ipc_plugin.py checks that this script still draws the same pixels.
"""
import math
import os
import struct
import sys
import zlib

COLOURS = {"route_unrouted": (46, 160, 67), "route_selected_nets": (33, 118, 208),
           "reroute_selected_parts": (224, 122, 20), "explain_unrouted": (130, 120, 190),
           "route_guided_net": (20, 168, 178), "routing_settings": (17, 146, 155)}
SIZES = (24, 48)
PADS = ((5, 18), (19, 6))                       # on a 24 x 24 canvas
TRACK = ((5, 18), (5, 12), (11, 6), (19, 6))
SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _to_segment(x, y, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0.0, min(1.0, ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy)))
    return math.sqrt((x - a[0] - t * dx) ** 2 + (y - a[1] - t * dy) ** 2)  # sqrt is exact everywhere; pow is not


def pixels(size, colour):
    """The icon as PNG scanlines (filter byte 0, then RGBA per pixel), edges anti-aliased."""
    s = size / 24.0
    out = bytearray()
    for j in range(size):
        out.append(0)
        for i in range(size):
            x, y = (i + 0.5) / s, (j + 0.5) / s
            d = min(_to_segment(x, y, TRACK[k], TRACK[k + 1]) for k in range(len(TRACK) - 1))
            alpha = min(1.0, (1.6 - d) * s)
            for cx, cy in PADS:
                r = math.sqrt((x - cx) ** 2 + (y - cy) ** 2)
                if r < 3.6:
                    alpha = max(alpha, min(1.0, (3.6 - r) * s))
                    if r < 1.5:  # the hole
                        alpha = min(alpha, (r - 1.0) * s * 2)
            out += bytes(colour) + bytes([int(max(0.0, min(1.0, alpha)) * 255)])
    return bytes(out)


def _chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


def png(size, colour):
    """The bytes of the icon's PNG file (8-bit RGBA)."""
    return (SIGNATURE + _chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + _chunk(b"IDAT", zlib.compress(pixels(size, colour), 9)) + _chunk(b"IEND", b""))


def read_pixels(data):
    """(size, scanlines) of a PNG this script wrote: what pixels() gave, whatever zlib packed it."""
    if not data.startswith(SIGNATURE):
        raise ValueError("not a PNG file")
    pos, size, packed = len(SIGNATURE), None, b""
    while pos < len(data):
        length, tag = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if tag == b"IHDR":
            size = struct.unpack(">II", body[:8])[0]
        elif tag == b"IDAT":
            packed += body
        pos += 12 + length
    return size, zlib.decompress(packed)


def main(argv):
    here = os.path.dirname(os.path.abspath(__file__))
    folder = argv[0] if argv else os.path.join(here, "..", "kicad_plugin", "hyperroute_ipc")
    for name, colour in sorted(COLOURS.items()):
        for size in SIZES:
            with open(os.path.join(folder, "%s_%d.png" % (name, size)), "wb") as f:
                f.write(png(size, colour))
    print("wrote %d icons to %s" % (len(COLOURS) * len(SIZES), folder))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
