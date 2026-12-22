# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independently recover the binary32 heuristic and priority of every recorded rekey input."""
import math
import struct

PARAMS = struct.Struct("<16i7I4f")
QUERY = struct.Struct("<Iii2fI" + "fI" * 5)
REPLY = struct.Struct("<2f")


def f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def axis(x, low, high):
    return max(0, low - x, x - high)


def coordinate(i, lo, hi, start, end, shift):
    if i <= lo:
        return start
    if i > hi:
        return end + 1
    return i << shift


def verify(params, queries, replies, nx, ny):
    p = PARAMS.unpack(params)
    count, shift, cg, fg, ce, fe, fine = p[16:23]
    cstop, fstop, slack, epsilon = p[23:]
    if not count or len(queries) != count * QUERY.size or len(replies) != count * REPLY.size:
        raise ValueError("invalid rekey buffer lengths")
    previous = -1
    finite = 0
    for row, offset in zip(QUERY.iter_unpack(queries), range(0, len(replies), REPLY.size), strict=True):
        node, x, y, g, octile, goal = row[:6]
        if node <= previous or x != node % nx or y != node // nx % ny:
            raise ValueError("rekey identity or insertion order differs")
        previous = node
        coarse = 0.0
        if goal != cg:
            corners = []
            for i in range(4):
                dist, tag = row[6+2*i:8+2*i]
                if tag & 0xfffffffc == cg | 4:
                    corners.append(dist)
                elif ce:
                    corners.append(math.inf)
                else:
                    cx = coordinate((x >> shift) + i % 2, p[4],p[6],p[0],p[2],shift)
                    cy = coordinate((y >> shift) + i // 2, p[5],p[7],p[1],p[3],shift)
                    lb = max(axis(cx,p[8],p[10]), axis(cy,p[9],p[11]))
                    corners.append(max(0., f32(cstop - lb)))
            coarse = max(0., f32(f32(min(corners)*slack) - epsilon))
        h = max(octile, coarse)
        if fine and math.isfinite(h):
            fd, tag = row[-2:]
            if tag & 0xfffffffc != fg | 4:
                if fe:
                    fd = math.inf
                else:
                    dx, dy = sorted((axis(x,p[12],p[14]), axis(y,p[13],p[15])))
                    distance = f32((dy-dx) + f32(dx * f32(math.sqrt(2))))
                    fd = f32(fstop - distance)
            h = max(h, max(0., f32(f32(fd*slack) - epsilon)))
        if replies[offset:offset+REPLY.size] != REPLY.pack(h, g+h):
            raise ValueError(f"rekey priority differs at node {node}")
        finite += math.isfinite(h)
    return count, finite
