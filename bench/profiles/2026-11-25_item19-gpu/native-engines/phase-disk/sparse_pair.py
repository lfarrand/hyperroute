# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct the flag-split capture from runs of indices into the first capture."""
from array import array
import struct


def spans(board_nodes, original, split):
    index = array("i", [-1]) * board_nodes
    for i, (node, _) in enumerate(struct.iter_unpack("<II", original)):
        if node >= board_nodes or index[node] != -1:
            raise ValueError("invalid original node index")
        index[node] = i

    start = length = 0
    for node, _ in struct.iter_unpack("<II", split):
        if node >= board_nodes or index[node] < 0:
            raise ValueError("new node absent from original")
        i = index[node]
        if length and i != start + length:
            yield start, length
            length = 0
        if not length:
            start = i
        length += 1
    if length:
        yield start, length


def rebuild(original, records, encoded):
    if len(original) % 8 or len(records) != len(original) * 2:
        raise ValueError("invalid original record lengths")
    entries = bytearray()
    labels = bytearray()
    pages = {}
    for first, length in struct.iter_unpack("<II", encoded):
        if not length or first + length > len(original) // 8:
            raise ValueError("invalid span")
        labels.extend(records[first*16:(first+length)*16])
        for node, _ in struct.iter_unpack("<II", memoryview(original)[first*8:(first+length)*8]):
            page, slot = divmod(node, 64)
            physical = 64 * pages.setdefault(page, len(pages)) + slot
            entries.extend(struct.pack("<II", node, physical))
    return entries, labels
