# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen each predictor-selected graph, Metal priority stream and independent board trace."""
import hashlib
import struct
from handoff_budget import source_windows


def verify_graph(ordinal, data, device_lines):
    windows, nx, ny = source_windows()
    phase, row = windows[ordinal]
    _, net, x0, y0, x1, y1, pops, expected = row.split()
    net, x0, y0, x1, y1, pops = map(int, (net,x0,y0,x1,y1,pops))
    magic, width, height, layers, _, image_net = struct.unpack_from("<6I", data)
    if (magic, width, height, layers, image_net) != (0x46574432, x1-x0+1, y1-y0+1, 4, net):
        raise ValueError("graph identity differs")
    cells = width * height * layers
    offset = (9 + 72 + 8*layers)*4
    seeds, = struct.unpack_from("<I", data, offset)
    offset += (1 + 2*seeds + 4*cells)*4
    taken, fingerprint, edge, length = struct.unpack_from("<4I", data, offset)
    path = struct.unpack_from(f"<{length}I", data, offset+16)
    if taken != pops or edge not in (0,1) or len(data) != offset+16+4*length or any(n >= cells for n in path):
        raise ValueError("invalid CPU route trailer")
    if device_lines[0] != "window" or device_lines[-1] != "end" or len(device_lines) != pops+2:
        raise ValueError("incomplete Metal trace")
    digest = hashlib.sha256()
    fnv = 2166136261
    for line in device_lines[1:-1]:
        label, value = line.split()
        key = int(value)
        local = key & 0xffffffff
        if label != "pop" or key >> 64 or local >= cells:
            raise ValueError("invalid device key")
        l, site = divmod(local, width*height)
        y, x = divmod(site, width)
        board = (l*ny+y+y0)*nx+x+x0
        digest.update(struct.pack("<Q", (key & 0xffffffff00000000) | board))
        fnv = ((fnv ^ local) * 16777619 ^ ((key >> 32) ^ 0x80000000)) * 16777619 & 0xffffffff
    if digest.hexdigest() != expected or fingerprint != fnv:
        raise ValueError("accepted keys differ from live video")
    return dict(ordinal=ordinal, phase=phase, net=net, bounds=[x0,y0,x1,y1], cells=cells,
                seeds=seeds, input_bytes=offset, pops=pops, path_nodes=length, edge=edge, digest=expected)
