# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the new occupancy inputs against prior complete-route captures."""
from patch_frontier_evidence import words
from patch_tile_misses import halo_directory


def check_halo_input(original, sparse, extended):
    old, fixed, data = words(sparse), words(original), words(extended)
    ids = halo_directory(old)
    if not (data[0] == 3 and old[0] == 2 and fixed[0] == 1 and data[12] == len(ids)
            and data[1:12] == old[1:12] and data[13:len(old)] == old[13:]
            and list(data[len(old):len(old) + len(ids)]) == ids):
        raise ValueError("writable tiles, queue, halo directory or other initial inputs changed")
    nx, ny, layers = old[3:6]
    bx = (nx + 7) // 8
    copies = layers if old[17] and not old[16] else 1
    start = len(old) + len(ids)
    stride = 1 + 64*copies
    if len(data) != start + len(ids)*stride:
        raise ValueError("halo payload size differs from the predicted cost")
    fx, fy, fw, fh = fixed[12:16]
    base = 30 + 2*fixed[26] + 72 + 8*layers + 3*fixed[25] + (2*fixed[20]+1)**2
    cells = 0
    for index, tile in enumerate(ids):
        ty, tx = divmod(tile, bx)
        pos = start + index * stride
        for slot in range(64):
            x = min(nx-1, tx*8 + slot%8)
            y = min(ny-1, ty*8 + slot//8)
            if not (fx <= x < fx+fw and fy <= y < fy+fh):
                continue
            cells += 1
            cell = (y-fy)*fw + x-fx
            if data[pos] != fixed[base + 6*cell + 4]:
                raise ValueError("halo block occupancy differs")
            for layer in range(copies):
                expected = (base + 6*fw*fh + 9*(layer*fw*fh+cell) + 5 if copies > 1
                            else base + 6*cell + 3)
                if data[pos+1+layer*64+slot] != fixed[expected]:
                    raise ValueError("halo cell occupancy differs")
    return dict(halo_tiles=len(ids), halo_bytes=len(extended)-len(sparse), fixed_overlap_cells=cells)
