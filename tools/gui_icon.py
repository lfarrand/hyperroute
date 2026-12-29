#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Generate the HyperRoute desktop GUI application icon.

  python3 tools/gui_icon.py [OUTPUT_ICO]      default: src/gui_icon.ico
  python3 tools/gui_icon.py --iconset DIR     write macOS PNGs for iconutil

Draws the routed H using only the Python standard library. Produces a Windows
.ico containing 32-bit BGRA DIB images (16, 24, 32, 48, 64) and a 256x256 PNG
image for Explorer, taskbar, Alt+Tab, and window titlebars.
"""
import argparse
import math
import os
from pathlib import Path
import struct
import sys
import zlib

SIZES = (16, 24, 32, 48, 64, 256)
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _clamp01(v):
    return min(1.0, max(0.0, v))


def trace_distance(x, y, *, stencil=False):
    """Signed distance to the edges of the upper trace, in a 100-unit tile.

    A chamfered upright and two horizontal runs meet a 45-degree segment.
    Each run extends into the next so there is no seam along the mitre.
    Rotate the sample by half a turn for the other trace.
    """
    stem = max(20 - x, x - 32, 17 - y, y - 57, (42 - x - y) * 0.707107)
    elbow = max(20 - x, x - 38.5, 45 - y, y - 57)
    diagonal = max(abs(x + y - 87) * 0.707107 - 6, 31 - x, x - 65, 21 - y, y - 57)
    end = max(57.5 - x, x - 74, 21 - y, y - 33)
    radius = math.hypot(x - 74, y - 27)
    # The stencil joins each pad to the upright for a continuous silhouette.
    bridge = max(68 - x, x - 80, 27 - y, y - 50) if stencil else math.inf
    return max(5 - radius, min(stem, elbow, diagonal, end, radius - 12, bridge))


def _blend(a, b, t):
    return tuple(int(lo + (hi - lo) * t + 0.5) for lo, hi in zip(a, b))


def rgba_pixels(size):
    """Return tightly packed top-down RGBA8888 pixels for a size x size icon."""
    if size <= 0:
        raise ValueError("icon size must be positive")
    px = 100.0 / size
    out = bytearray()
    for j in range(size):
        y = (j + 0.5) * px
        bg = _blend((30, 52, 73), (7, 15, 27), _clamp01((y - 4) / 92))
        rim = _blend((111, 150, 178), (22, 42, 62), y / 100)
        cyan = _blend((112, 253, 230), (15, 185, 225), _clamp01((y - 15) / 42))
        gold = _blend((255, 207, 99), (255, 128, 50), _clamp01((y - 43) / 42))
        for i in range(size):
            x = (i + 0.5) * px
            dx, dy = abs(x - 50) - 25, abs(y - 50) - 25
            edge = 21 - math.hypot(max(0, dx), max(0, dy)) - min(0, max(dx, dy))
            alpha = _clamp01(0.5 + edge / px)
            if not alpha:
                out.extend((0, 0, 0, 0))
                continue
            rgb = _blend(bg, rim, _clamp01(0.5 + (0.9 - edge) / px))
            for distance, colour in ((trace_distance(x, y), cyan), (trace_distance(100 - x, 100 - y), gold)):
                if distance < px / 2:
                    rgb = _blend(rgb, colour, _clamp01(0.5 - distance / px))
            out.extend((*rgb, int(alpha * 255 + 0.5)))
    return bytes(out)


def _png_chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


_LEN_TABLE = (
    (3, 0), (4, 0), (5, 0), (6, 0), (7, 0), (8, 0), (9, 0), (10, 0),
    (11, 1), (13, 1), (15, 1), (17, 1), (19, 2), (23, 2), (27, 2), (31, 2),
    (35, 3), (43, 3), (51, 3), (59, 3), (67, 4), (83, 4), (99, 4), (115, 4),
    (131, 5), (163, 5), (195, 5), (227, 5), (258, 0),
)
_DIST_TABLE = (
    (1, 0), (2, 0), (3, 0), (4, 0), (5, 1), (7, 1), (9, 2), (13, 2),
    (17, 3), (25, 3), (33, 4), (49, 4), (65, 5), (97, 5), (129, 6), (193, 6),
    (257, 7), (385, 7), (513, 8), (769, 8), (1025, 9), (1537, 9), (2049, 10),
    (3073, 10), (4097, 11), (6145, 11), (8193, 12), (12289, 12), (16385, 13), (24577, 13),
)


def _rev_bits(val, nbits):
    out = 0
    for _ in range(nbits):
        out = (out << 1) | (val & 1)
        val >>= 1
    return out


def _fixed_litlen_code(sym):
    if sym <= 143:
        return _rev_bits(0x30 + sym, 8), 8
    if sym <= 255:
        return _rev_bits(0x190 + (sym - 144), 9), 9
    if sym <= 279:
        return _rev_bits(sym - 256, 7), 7
    return _rev_bits(0xC0 + (sym - 280), 8), 8


_LITLEN_CODES = tuple(_fixed_litlen_code(s) for s in range(288))
_DIST_CODES = tuple(_rev_bits(d, 5) for d in range(30))


def _encode_len(length):
    for idx in range(len(_LEN_TABLE) - 1, -1, -1):
        base, extra = _LEN_TABLE[idx]
        if length >= base:
            return 257 + idx, extra, length - base
    raise ValueError("invalid DEFLATE match length")


def _encode_dist(dist):
    for idx in range(len(_DIST_TABLE) - 1, -1, -1):
        base, extra = _DIST_TABLE[idx]
        if dist >= base:
            return idx, extra, dist - base
    raise ValueError("invalid DEFLATE match distance")


def _deterministic_zlib_compress(raw, stride):
    """Pure-Python RFC 1950/1951 fixed-Huffman DEFLATE encoder.

    Produces identical bytes across all operating systems, Python builds, and
    libz versions (unlike zlib.compress whose match heuristics vary by libz).
    """
    out = bytearray(b"\x78\x01")
    bitbuf = 0
    bitlen = 0

    def put_bits(val, nbits):
        nonlocal bitbuf, bitlen
        bitbuf |= val << bitlen
        bitlen += nbits
        while bitlen >= 8:
            out.append(bitbuf & 0xFF)
            bitbuf >>= 8
            bitlen -= 8

    # Single final block (BFINAL=1), Fixed Huffman (BTYPE=01).
    put_bits(1, 1)
    put_bits(1, 2)

    n = len(raw)
    i = 0
    candidates = (4, stride) if stride > 4 else (4,)
    while i < n:
        best_len = 0
        best_dist = 0
        for d in candidates:
            if i < d:
                continue
            max_m = 258 if (n - i) > 258 else (n - i)
            m = 0
            while m < max_m and raw[i + m] == raw[i - d + m]:
                m += 1
            if m >= 3 and m > best_len:
                best_len = m
                best_dist = d
                if best_len == 258:
                    break
        if best_len >= 3:
            lsym, lextra, lval = _encode_len(best_len)
            code, cbits = _LITLEN_CODES[lsym]
            put_bits(code, cbits)
            if lextra:
                put_bits(lval, lextra)
            dsym, dextra, dval = _encode_dist(best_dist)
            put_bits(_DIST_CODES[dsym], 5)
            if dextra:
                put_bits(dval, dextra)
            i += best_len
        else:
            code, cbits = _LITLEN_CODES[raw[i]]
            put_bits(code, cbits)
            i += 1

    # End-of-block symbol 256.
    code, cbits = _LITLEN_CODES[256]
    put_bits(code, cbits)
    if bitlen > 0:
        out.append(bitbuf & 0xFF)
    out += struct.pack(">I", zlib.adler32(raw) & 0xFFFFFFFF)
    return bytes(out)


def png_bytes(size):
    """Encode size x size icon as a deterministic 8-bit RGBA PNG."""
    return encode_png(size, rgba_pixels(size))


def encode_png(size, raw):
    """Encode square RGBA pixels, including opaque mobile touch icons."""
    row_bytes = size * 4
    scanlines = bytearray()
    for j in range(size):
        scanlines.append(0)
        start = j * row_bytes
        scanlines += raw[start:start + row_bytes]
    return encode_scanlines(size, bytes(scanlines))


def encode_scanlines(size, scanlines):
    """Use the same fixed DEFLATE stream for the toolbar and desktop."""
    compressed = _deterministic_zlib_compress(scanlines, size * 4 + 1)
    return (
        PNG_SIGNATURE
        + _png_chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
        + _png_chunk(b"IDAT", compressed)
        + _png_chunk(b"IEND", b"")
    )


def dib_bytes(size):
    """Encode size x size icon as a 32-bit BGRA BMP DIB with 1-bpp AND mask for .ico."""
    raw = rgba_pixels(size)
    row_bytes = size * 4
    xor_mask = bytearray(size * row_bytes)
    and_stride = ((size + 31) // 32) * 4
    and_mask = bytearray(size * and_stride)

    for j in range(size):
        src_y = size - 1 - j
        src_row = src_y * row_bytes
        dst_row = j * row_bytes
        and_row = j * and_stride
        for i in range(size):
            r = raw[src_row + i * 4]
            g = raw[src_row + i * 4 + 1]
            b = raw[src_row + i * 4 + 2]
            a = raw[src_row + i * 4 + 3]
            xor_mask[dst_row + i * 4] = b
            xor_mask[dst_row + i * 4 + 1] = g
            xor_mask[dst_row + i * 4 + 2] = r
            xor_mask[dst_row + i * 4 + 3] = a
            if a == 0:
                and_mask[and_row + (i // 8)] |= 1 << (7 - (i % 8))

    header = struct.pack(
        "<IiiHHIIiiII",
        40,                       # biSize
        size,                     # biWidth
        size * 2,                 # biHeight (XOR + AND)
        1,                        # biPlanes
        32,                       # biBitCount
        0,                        # biCompression (BI_RGB)
        len(xor_mask) + len(and_mask),
        0, 0, 0, 0,
    )
    return header + bytes(xor_mask) + bytes(and_mask)


def ico_bytes(sizes=SIZES):
    """Build a multi-resolution Windows .ico file (DIB for <256, PNG for >=256)."""
    blobs = []
    for size in sizes:
        blob = png_bytes(size) if size >= 256 else dib_bytes(size)
        blobs.append((size, blob))

    out = bytearray()
    out += struct.pack("<HHH", 0, 1, len(blobs))
    offset = 6 + 16 * len(blobs)
    for size, blob in blobs:
        dim = 0 if size >= 256 else size
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    for _, blob in blobs:
        out += blob
    return bytes(out)


def parse_ico(data):
    """Parse an .ico byte buffer and return a list of entry metadata dicts."""
    if len(data) < 6:
        raise ValueError("ICO header too short")
    reserved, ico_type, count = struct.unpack("<HHH", data[:6])
    if reserved != 0 or ico_type != 1 or count == 0:
        raise ValueError("not a valid ICO file")
    entries = []
    for k in range(count):
        base = 6 + k * 16
        if base + 16 > len(data):
            raise ValueError("truncated ICO directory")
        w, h, _, _, planes, bpp, length, offset = struct.unpack("<BBBBHHII", data[base:base + 16])
        if offset + length > len(data):
            raise ValueError("truncated ICO entry payload")
        payload = data[offset:offset + length]
        fmt = "png" if payload.startswith(PNG_SIGNATURE) else "bmp"
        entries.append({
            "width": 256 if w == 0 else w,
            "height": 256 if h == 0 else h,
            "planes": planes,
            "bpp": bpp,
            "format": fmt,
            "payload": payload,
        })
    return entries


def write_iconset(directory):
    """Write the standard and Retina representations that macOS iconutil expects."""
    directory.mkdir(parents=True, exist_ok=True)
    images = {}
    for size in (16, 32, 128, 256, 512):
        for scale, suffix in ((1, ""), (2, "@2x")):
            pixels = size * scale
            if pixels not in images:
                images[pixels] = png_bytes(pixels)
            (directory / f"icon_{size}x{size}{suffix}.png").write_bytes(images[pixels])


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    output = parser.add_mutually_exclusive_group()
    output.add_argument("ico", nargs="?")
    output.add_argument("--iconset", type=Path)
    args = parser.parse_args(argv)
    if args.iconset:
        write_iconset(args.iconset)
        return 0
    here = os.path.dirname(os.path.abspath(__file__))
    out_path = args.ico or os.path.join(here, "..", "src", "gui_icon.ico")
    data = ico_bytes()
    with open(out_path, "wb") as f:
        f.write(data)
    print("wrote %s (%d bytes, %d sizes)" % (out_path, len(data), len(SIZES)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
