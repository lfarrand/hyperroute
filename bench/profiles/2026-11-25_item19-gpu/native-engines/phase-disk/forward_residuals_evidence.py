# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct the exact original forward fields, including scalar board-index parents."""
import csv

from forward_vectors_evidence import PREVIOUS, ROOT, fields, study as vector_study, verify as verify_literal, words

U32 = 0xffffffff


def unpack(data, at, mode):
    if mode == 0:
        return data[at:at+64], 64
    if mode == 1:
        return (data[at],)*64, 1
    if 2 <= mode <= 16:
        width = 1 if mode == 2 else 2 if mode <= 4 else 4
        indices = data[at+mode:at+mode+2*width]
        palette = data[at:at+mode]
        return tuple(palette[(indices[i*width//32] >> (i*width%32)) & ((1<<width)-1)]
                     for i in range(64)), mode+2*width
    if mode not in (17, 18):
        raise ValueError('unknown field definition')
    low, width = data[at:at+2]
    if width > 32 or low == 0:
        raise ValueError('invalid residual base or width')
    mask = data[at+2] | (data[at+3]<<32) if mode == 17 else (1<<64)-1
    header = 4 if mode==17 else 2
    length = (mask.bit_count()*width+31)//32
    body = data[at+header:at+header+length]
    if len(body) != length:
        raise ValueError('incomplete residual body')
    bits = sum(v << (32*i) for i, v in enumerate(body))
    values = []
    for lane in range(64):
        if mask & (1 << lane):
            values.append(low+(bits & ((1<<width)-1)))
            bits >>= width
        else:
            values.append(0)
    if bits or max(values)>U32:
        raise ValueError('residual overflow or nonzero padding')
    return tuple(values), header+length


def restore_parent(value, node):
    if value == U32:
        return U32
    if value == U32-node:
        return (node-1) & U32
    return (node+value) & U32


def verify(wire, original, prior, *, relative_parents=True):
    w = words(wire)
    counts = dict(masked_definitions=0, dense_residual_definitions=0,
                  parent_definition_bytes=0, g_definition_bytes=0)
    if w[0] == 0:
        index, stats = verify_literal(wire, original, prior)
        return index, dict(**stats, **counts)
    raw = words(original)
    prefix, payload = w[2:4]
    layout = list(fields(raw))
    dirs = [base+i for base, (_, length, key, _) in layout if key is None for i in range(length)]
    vectors = [(base, stride, key) for base, (stride, _, key, _) in layout if key is not None]
    if (w[:2] != (1,len(raw)) or prefix != vectors[0][0] or payload != 4+len(dirs)+len(vectors)
            or tuple(raw[i] for i in dirs) != w[4:4+len(dirs)] or len(dirs)+64*len(vectors)!=len(raw)):
        raise ValueError('tile header or directory mismatch')
    nx, ny = raw[3:5]
    bx = (nx+7)//8
    cursor = payload
    here = {}
    previous_refs = local_refs = 0
    borrowed = set()
    refs = w[4+len(dirs):payload]
    for (base, stride, field), ref in zip(vectors, refs, strict=True):
        key = ref & ~PREVIOUS
        if ref & PREVIOUS:
            values, length = prior[key]
            previous_refs += 1
            borrowed.add(key)
        elif key in here:
            values, length = here[key]
            local_refs += 1
        else:
            if payload + (key & (PREVIOUS-1)) != cursor:
                raise ValueError('definition offset mismatch')
            mode = key>>27
            values, length = unpack(w, cursor, mode)
            here[key] = values, length
            cursor += length
            counts['masked_definitions'] += mode == 17
            counts['dense_residual_definitions'] += mode == 18
            if field[0]=='node' and field[-1] in (0,1):
                name = 'parent_definition_bytes' if field[-1]==1 else 'g_definition_bytes'
                counts[name] += 4*length
        if relative_parents and field[0]=='node' and field[-1]==1:
            _, tile, layer, _ = field
            x0, y0 = 8*(tile%bx), 8*(tile//bx)
            values = tuple(restore_parent(v, layer*nx*ny+min(ny-1,y0+i//8)*nx+min(nx-1,x0+i%8))
                           for i,v in enumerate(values))
        if values != raw[base:base+64*stride:stride]:
            raise ValueError(f'decoded field differs at {field}')
    if cursor != len(w):
        raise ValueError('unused payload')
    return here, dict(header_bytes=16, directory_bytes=4*len(dirs), index_bytes=4*len(vectors),
                      definition_bytes=4*(cursor-payload), new_vectors=len(here), previous_refs=previous_refs,
                      local_refs=local_refs, avoided_definition_bytes=4*sum(prior[k][1] for k in borrowed),
                      literal=0, **counts)


def study(read, log=None):
    rows = vector_study(read, log, verify_packet=verify)
    with (ROOT/'forward-vectors-runs.csv').open() as f:
        for r, b in zip(rows, csv.DictReader(f), strict=True):
            if (r['window'],r['part']) != (int(b['window']),int(b['part'])):
                raise ValueError('vector comparison differs')
            r['vector_bytes'] = int(b['input_bytes'])
    return rows


def per_handoff_margin(rows, trials):
    """Remaining uniform integration allocation after serialized input and useful output."""
    # PCIe 5.0 x16, 32 GT/s per lane and 128/130 line coding, before protocol overhead.
    ceiling = 16*32*(128/130)/8
    result = []
    for trial in trials:
        if trial['engine'] != 'hip':
            continue
        for r in rows:
            rate = trial[r['phase']]['integration_ns_per_pop']
            transfer = (r['input_bytes']+r['result_bytes'])/ceiling
            allowance = r['committed']*rate
            result.append(dict(round=trial['round'], phase=r['phase'], window=r['window'], part=r['part'],
                               holdout=r['holdout'], committed=r['committed'], input_bytes=r['input_bytes'],
                               result_bytes=r['result_bytes'], allowance_ns=allowance,
                               minimum_serial_transfer_ns=transfer, remaining_ns=allowance-transfer))
    return result
