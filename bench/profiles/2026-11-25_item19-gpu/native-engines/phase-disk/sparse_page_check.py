# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check all first-touch addresses, returned labels and parent chains in a live window."""
from array import array
import struct
import sys


def verify(header, entries, records, path, earlier):
    ordinal, board_nodes, generation, goal, touched, page_count, slabs, length = header
    if (min(ordinal, generation) < 0 or board_nodes <= 0 or not 0 < touched <= board_nodes
            or len(entries) != 8*touched or len(records) != 16*touched or len(path) != 4*length
            or (goal == -1) != (length == 0) or goal < -1 or goal >= board_nodes):
        raise ValueError("invalid sparse record lengths or goal")
    # Map each logical board node to its returned record, independently of physical slab order.
    index = array("i", [-1]) * board_nodes
    pages = {}
    seen = 0
    for i, (node, physical) in enumerate(struct.iter_unpack("<II", entries)):
        if node >= board_nodes or index[node] != -1:
            raise ValueError("node out of range or touched twice")
        page, slot = divmod(node, 64)
        if physical != 64*pages.setdefault(page, len(pages)) + slot:
            raise ValueError("first-touch physical mapping differs")
        index[node] = i
        parent, tag = struct.unpack_from("<iI", records, i*16+4)
        if tag > generation or (tag == generation and not -1 <= parent < board_nodes):
            raise ValueError("invalid node generation or parent")
        seen += tag == generation
    if page_count != len(pages) or slabs != (page_count+255)//256:
        raise ValueError("page or slab count differs")
    # The earlier slice is independent of this store and includes references to rejected neighbours.
    references = array("I")
    references.frombytes(earlier)
    if sys.byteorder != "little":
        references.byteswap()
    if not references or any(n >= board_nodes or index[n] < 0 for n in references):
        raise ValueError("prior node access absent from full sparse window")
    node = goal
    for step in range(length-1, -1, -1):
        expected, = struct.unpack_from("<I", path, step*4)
        if node != expected or node < 0 or index[node] < 0:
            raise ValueError("device parent chain differs")
        node, tag = struct.unpack_from("<iI", records, index[node]*16+4)
        if tag != generation:
            raise ValueError("stale parent in device path")
    if node != -1:
        raise ValueError("path did not reach a seed")
    directory = ((board_nodes+63)//64)*4
    node_slabs = slabs*256*64*16
    # Getters and outputs are explicit Metal buffers. Driver and host allocator overhead are excluded.
    staging = slabs*8 + touched*8 + touched*16 + (page_count*8 + (touched+1)*4 if length else 0)
    return dict(touched=touched, current_generation=seen, pages=page_count, slabs=slabs,
                directory_bytes=directory, slab_bytes=node_slabs, state_bytes=directory+node_slabs,
                exit_buffer_bytes=staging, total_buffer_bytes=directory+node_slabs+staging,
                first_touch_bytes=touched*16, returned_bytes=touched*16, path_nodes=length,
                earlier_references=len(references))
