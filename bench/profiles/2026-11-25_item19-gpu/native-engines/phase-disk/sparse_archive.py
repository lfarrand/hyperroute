# SPDX-License-Identifier: AGPL-3.0-or-later
"""Losslessly encode sparse window arrays by byte column in blocks of 65,536 rows."""
import argparse
import hashlib
import lzma
from pathlib import Path

WIDTH = {"entries": 8, "records": 16, "path": 4}
ROWS = 65536


def encode(raw, width):
    if len(raw) % width:
        raise ValueError("incomplete row")
    encoder = lzma.LZMACompressor(filters=[{"id": lzma.FILTER_DELTA, "dist": 1},
                                         {"id": lzma.FILTER_LZMA2, "preset": 2}])
    parts = []
    for start in range(0, len(raw), ROWS*width):
        block = raw[start:start+ROWS*width]
        parts.append(encoder.compress(b"".join(block[col::width] for col in range(width))))
    return b"".join(parts) + encoder.flush()


def decode(encoded, width):
    columns = lzma.decompress(encoded)
    if len(columns) % width:
        raise ValueError("invalid column lengths")
    raw = bytearray(len(columns))
    for start in range(0,len(raw),ROWS*width):
        length = min(ROWS*width, len(raw)-start)
        count = length//width
        for col in range(width):
            raw[start+col:start+length:width] = columns[start+count*col:start+count*(col+1)]
    return raw


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path, help="original filename ending in .entries, .records or .path")
    parser.add_argument("encoded", type=Path, help="byte-column .xz file")
    parser.add_argument("--decode", action="store_true")
    args = parser.parse_args()
    width = WIDTH[args.raw.suffix[1:]]
    if args.decode:
        raw = decode(args.encoded.read_bytes(), width)
        with args.raw.open("xb") as f:
            f.write(raw)
    else:
        raw = args.raw.read_bytes()
        encoded = encode(raw, width)
        if decode(encoded, width) != raw:
            raise ValueError("lossless round trip differs")
        with args.encoded.open("xb") as f:
            f.write(encoded)
    print(hashlib.sha256(raw).hexdigest(), args.raw.name)
