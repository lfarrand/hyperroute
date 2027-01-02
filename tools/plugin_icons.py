#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Draw the IPC plugin's toolbar icons with the routed H in each action colour.

  python3 tools/plugin_icons.py [FOLDER]      default: kicad_plugin/hyperroute_ipc

Writes <action>_24.png and <action>_48.png for each action. KiCad 10 shows no toolbar button
for a plugin action without an icon, so the icons are part of the plugin; they are committed,
and tests/python/test_ipc_plugin.py checks that this script still draws the same pixels.
"""
import os
import struct
import sys
import zlib

from gui_icon import encode_scanlines, trace_distance

COLOURS = {"route_unrouted": (46, 160, 67), "route_selected_nets": (33, 118, 208),
           "reroute_selected_parts": (207, 107, 15), "explain_unrouted": (130, 120, 190),
           "route_guided_net": (10, 153, 175), "routing_settings": (17, 146, 155),
           "open_copilot": (110, 95, 200)}
SIZES = (24, 48)
SIGNATURE = b"\x89PNG\r\n\x1a\n"


def pixels(size, colour):
    """PNG scanlines with an unfiltered RGBA row for each row of the mark."""
    px = 90 / size
    out = bytearray()
    for j in range(size):
        out.append(0)
        y = 5 + (j + 0.5) * px
        for i in range(size):
            x = 5 + (i + 0.5) * px
            distance = min(trace_distance(x, y, stencil=True),
                           trace_distance(100 - x, 100 - y, stencil=True))
            alpha = min(1.0, max(0.0, 0.5 - distance / px))
            out.extend((*colour, int(alpha * 255 + 0.5)))
    return bytes(out)


def png(size, colour):
    """The bytes of the icon's PNG file (8-bit RGBA)."""
    return encode_scanlines(size, pixels(size, colour))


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
