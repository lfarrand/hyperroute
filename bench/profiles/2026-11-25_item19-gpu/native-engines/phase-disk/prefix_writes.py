# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count tiles required for the original CPU prefix's expanded flags and improving labels."""
from pathlib import Path
import json
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows, words


def footprint(raw, rows):
    packet = words(raw)
    nx, ny, layers = packet[3:6]
    tile_columns = (nx+7)//8
    directory = 30+2*packet[26]+72+8*layers+3*packet[25]+(2*packet[20]+1)**2
    resident = set(packet[directory:directory+packet[15]//8])
    if len(resident)!=81 or packet[0]!=3 or packet[14]!=8:
        raise ValueError("unexpected writable tile directory")
    labels, tiles, layered = set(), set(), set()
    counts = []
    first_miss = None
    for step, row in enumerate(rows, 1):
        for node in (row[0], *row[7::6]):
            if node >= nx*ny*layers:
                raise ValueError("label outside board")
            layer, cell = divmod(node, nx*ny)
            y, x = divmod(cell,nx)
            tile = (y//8)*tile_columns+x//8
            labels.add(node)
            tiles.add(tile)
            layered.add((tile,layer))
            if first_miss is None and tile not in resident:
                first_miss = step
        if step in (128,256,512,1024):
            counts.append(dict(pops=step, writable_labels=len(labels), xy_tiles=len(tiles),
                               layer_tiles=len(layered), missing_tiles=len(tiles-resident),
                               supplied_without_writes=len(resident-tiles)))
    if len(rows)!=1024:
        raise ValueError("incomplete independent continuation")
    return dict(first_write_outside=first_miss, prefixes=counts)


def collect(root):
    with (ZipFile(root/"m4-long-patch-prefix.zip") as ext, ZipFile(root/"m4-patch-frontier.zip") as fixed,
          ZipFile(root/"m4-patch-occupancy-halo.zip") as halo):
        result = []
        for s in json.loads(ext.read("summary.json"))["samples"]:
            ordinal, part = s["ordinal"], s["part"]
            name = f"patch-{ordinal}-{part}.oracle"
            oracle = decode_rows(words(fixed.read("capture/"+name)+ext.read(name)))
            raw = halo.read(f"tiles-{ordinal}-{part}.bin")
            if words(raw)[:3] != (3,ordinal,part):
                raise ValueError("input and oracle identity differ")
            result.append(dict(ordinal=ordinal, part=part, phase=s["phase"], holdout=s["holdout"],
                               **footprint(raw,oracle)))
    if len(result)!=14 or len({(s["ordinal"],s["part"]) for s in result})!=14:
        raise ValueError("incomplete sample")
    return result


if __name__=="__main__":
    print(json.dumps(collect(Path(__file__).resolve().parent),indent=2))
