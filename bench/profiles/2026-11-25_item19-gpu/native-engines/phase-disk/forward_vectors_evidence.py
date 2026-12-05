# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check layout-derived destinations and lossless field sharing against the dense captures."""
import csv
from hashlib import sha256
import json
from zipfile import ZipFile

from block_dictionary import ROOT, pinned
from current_label_evidence import staged_input
from plane_packet_evidence import commits, fields, words

PREVIOUS = 1 << 26


def verify(wire, original, prior):
    w, dense = words(wire), words(original)
    if len(w) < 4 or w[1] != len(dense):
        raise ValueError("vector header")
    if w[0] == 0:
        if w[2:4] != (0, 0) or w[4:] != dense:
            raise ValueError("literal differs")
        return {}, dict(header_bytes=16, directory_bytes=0, index_bytes=0, definition_bytes=len(original),
                        new_vectors=0, previous_refs=0, local_refs=0, avoided_definition_bytes=0, literal=1)
    prefix, payload = w[2:4]
    spans = list(fields(dense))
    vectors = [(base, stride) for base, (stride, length, key, _) in spans if key is not None]
    # Prefix and halo directories are kept verbatim. Halo occupancy flags precede the references.
    locations = [base+i for base, (_, length, key, _) in spans if key is None for i in range(length)]
    if (w[0] != 1 or prefix != vectors[0][0] or payload != 4+len(locations)+len(vectors)
            or payload > len(w) or len(locations)+64*len(vectors) != len(dense)):
        raise ValueError("layout extent")
    for dest, value in zip(locations, w[4:4+len(locations)], strict=True):
        if dense[dest] != value:
            raise ValueError("directory value")
    refs = w[4+len(locations):payload]
    here = {}
    cursor = payload
    old = local = 0
    borrowed = set()
    for (base, stride), ref in zip(vectors, refs, strict=True):
        key = ref & ~PREVIOUS
        if ref & PREVIOUS:
            value = prior[key]
            old += 1
            borrowed.add(key)
        elif key in here:
            value = here[key]
            local += 1
        else:
            n = ref >> 27
            if payload + (ref & (PREVIOUS-1)) != cursor or n > 16:
                raise ValueError("invalid vector definition")
            if n == 0:
                value = w[cursor:cursor+64]
                cursor += 64
            elif n == 1:
                value = (w[cursor],)*64
                cursor += 1
            else:
                bits = 1 if n == 2 else 2 if n <= 4 else 4
                palette = w[cursor:cursor+n]
                indices = w[cursor+n:cursor+n+2*bits]
                value = tuple(palette[(indices[i*bits//32] >> (i*bits%32)) & ((1<<bits)-1)]
                              for i in range(64))
                cursor += n+2*bits
            here[key] = value
        if value != dense[base:base+64*stride:stride]:
            raise ValueError("vector differs")
    if cursor != len(w):
        raise ValueError("unconsumed data")
    def size(key):
        count = key >> 27
        if not count:
            return 64
        if count == 1:
            return 1
        return count + (2 if count == 2 else 4 if count <= 4 else 8)
    return here, dict(header_bytes=16, directory_bytes=4*len(locations), index_bytes=4*len(refs),
                      definition_bytes=4*(cursor-payload), new_vectors=len(here), previous_refs=old,
                      local_refs=local, avoided_definition_bytes=4*sum(map(size, borrowed)), literal=0)


def study(read, log=None, *, verify_packet=verify):
    with (ROOT/'forward-dictionary-runs.csv').open() as f:
        baseline = {(int(r['window']), int(r['part'])): r for r in csv.DictReader(f)}
    rows = []
    with (ZipFile(ROOT/'m4-current-labels.zip') as labels,
          ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as source):
        pins = json.loads(labels.read('archive-sha256.json'))
        if log is not None:
            reference = pinned(labels, pins, 'live/checks/video-0-metal.log').decode()
            actual_commits = commits(log)
            if actual_commits != commits(reference):
                raise ValueError("forward commits or heuristic probes differ")
            def clocks(tag):
                lines = [list(map(int,s.split()[1:])) for s in log.splitlines() if s.startswith(tag+' ')]
                table = {tuple(line[:2]): line[2:] for line in lines}
                if len(lines) != 36 or set(table) != set(baseline):
                    raise ValueError("unmatched clocks")
                return table
            gather, timings = clocks('hr_forward_gather'), clocks('hr_vector_wire')
        for r in json.loads(pinned(labels, pins, 'summary.json'))['samples']:
            key = r['ordinal'], r['part']
            stem = f'{key[0]}-{key[1]}'
            b = baseline.pop(key)
            staged, _ = staged_input(source.read(f'tiles-{stem}.bin'))
            if sha256(staged).hexdigest() != r['staged_sha256']:
                raise ValueError("generation-filtered input differs")
            wire = read(f'wire-{stem}.bin')
            if key[1] == 0:
                prior, retained, window = {}, 0, key[0]
            elif key != (window, 1):
                raise ValueError("handoff order")
            index, accounting = verify_packet(wire, staged, prior)
            row = dict(phase=r['phase'], window=key[0], part=key[1], holdout=int(r['holdout']),
                       committed=r['committed'], dense_bytes=len(staged), block_bytes=int(b['input_bytes']),
                       input_bytes=len(wire), retained_input_bytes=retained, **accounting,
                       wire_sha256=sha256(wire).hexdigest())
            if key[1] == 0:
                prior, retained = index, len(wire) if index else 0
            if log is not None:
                output = f'tiles-{stem}.device'
                if read(output) != pinned(labels, pins, output):
                    raise ValueError("device result differs")
                size, kept, setup, encode, upload, sync, back = timings[key]
                if (size, kept) != (len(wire), row['retained_input_bytes']) or min(timings[key]+gather[key]) < 0:
                    raise ValueError("native wire accounting differs")
                probe_words = sum(1 + int(line.split()[-1]) for line in actual_commits[key]
                                  if line.startswith('hr_patch_commit '))
                row.update(result_bytes=len(read(output))+4*probe_words, gather_ns=gather[key][0], pipeline_setup_ns=setup, encode_ns=encode,
                           allocate_encode_commands_ns=upload, command_sync_ns=sync, readback_ns=back)
            rows.append(row)
    if baseline:
        raise ValueError("missing handoffs")
    return rows


def definition_cost(wire):
    """Attribute each newly transmitted definition to the first field that references it."""
    from collections import Counter
    w = words(wire)
    if not w[0]:
        return Counter(literal=4*w[1])
    prefix, payload = w[2:4]
    layers, halos, tiles = w[4+5], w[4+12], w[4+15]//8
    per_tile = 6+9*layers
    refs = w[4+prefix+2*halos:payload]
    sizes = Counter()
    seen = set()
    for i, ref in enumerate(refs):
        if ref & PREVIOUS or ref in seen:
            continue
        seen.add(ref)
        f = i % per_tile
        if i >= tiles*per_tile:
            category = 'halo'
        elif f < 6:
            category = 'site'
        else:
            category = ('g', 'parent', 'stamp', 'flags', 'board', 'board',
                        'board', 'board', 'heuristic')[(f-6)%9]
        count = ref >> 27
        slots = 64 if not count else 1 if count == 1 else count + (2 if count<=2 else 4 if count<=4 else 8)
        sizes[category] += 4*slots
    if sum(sizes.values()) != 4*(len(w)-payload):
        raise ValueError("definition charges do not cover the payload")
    return sizes
