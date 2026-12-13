# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify the wire packet and Metal's expanded tile against two independent runs."""
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows, words
from planar_fringe_evidence import ROOT, layout
from tile_resume_evidence import keys, study as resume_study


def verify_packet(header, border, original, rows, wire, decoded, *, side=8):
    nx, ny, layers = header[3:6]
    stride = nx*ny
    _, _, inner, outer = layout(header, border, 16)
    labels = inner | outer
    sites_after = {}
    labels_after = {}
    for row in rows:
        node = row[0]
        current = labels_after.get(node, labels[node][:4])
        labels_after[node] = (*current[:3], current[3] | 0x1000)
        sites_after[node % stride] = row[5:7]
        for j in range(7, len(row), 6):
            dest, _, cost, parent, gen, flags = row[j:j+6]
            labels_after[dest] = (cost, parent, gen, flags)

    x0, y0 = original[:2]
    pitch = side + 2
    lanes = pitch * pitch
    mask_words = (lanes + 31) // 32
    cells = [min(ny-1,max(0,y0+i//pitch-1))*nx + min(nx-1,max(0,x0+i%pitch-1)) for i in range(lanes)]
    expected_tile = list(original)
    directory = []
    payload = []
    reused = constant_fields = uniform_savings = 0
    header_words = 2+(mask_words+2)*(1+layers)
    for group in range(1+layers):
        width = 6 if group==0 else 9
        base = 2 if group==0 else 2+lanes*(6+9*(group-1))
        fresh = []
        mask = 0
        for lane,cell in enumerate(cells):
            at = base + width*lane
            if group==0 and cell in inner:
                if cell in sites_after:
                    expected_tile[at+1:at+3] = sites_after[cell]
            elif group and (node := (group-1)*stride+cell) in labels:
                if node in labels_after:
                    expected_tile[at:at+4] = labels_after[node]
            else:
                fresh.append(original[at:at+width])
                mask |= 1<<lane
                continue
            reused += width

        position = header_words + len(payload)
        constants = 0
        for f,plane in enumerate(zip(*fresh,strict=True)):
            if len(set(plane))==1:
                payload.append(plane[0])
                constants |= 1<<f
                constant_fields += 1
                uniform_savings += len(plane)-1
            else:
                payload.extend(plane)
        directory.extend((mask >> (32*i)) & 0xffffffff for i in range(mask_words))
        directory.extend((position,constants))

    if wire != (x0,y0,*directory,*payload):
        raise ValueError('packed tile differs from independent fresh fields')
    if tuple(expected_tile)!=decoded:
        raise ValueError('Metal decoded tile differs from the committed state')
    if len(wire)!=len(original)-reused-uniform_savings+len(directory):
        raise ValueError('field accounting does not reconcile')
    return dict(resident_bytes=4*reused,constant_fields=constant_fields,uniform_savings_bytes=4*uniform_savings,
                directory_bytes=4*len(directory),changed_words=sum(a!=b for a,b in zip(original,decoded,strict=True)))


def study(read):
    with (ZipFile(ROOT/'m4-tile-resume.zip') as dense,
          ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo):
        # Replay this run's actual heap and commits using the independently
        # captured original dense inputs. Below we verify the new input path.
        def with_original(name):
            return dense.read(name) if name.endswith('.promotion') else read(name)

        results = resume_study(with_original)
        for row in results:
            stem = f"tiles-{row['window']}-{row['part']}"
            for suffix in ('.device','.walks','.directions','.pending','.fringe','.parents'):
                if read(stem+suffix)!=dense.read(stem+suffix):
                    raise ValueError('dense and packed handoffs disagree')
            header = words(halo.read(stem+'.bin'))
            prefix = decode_rows(words(read(stem+'.device'))[2:])[:row['first']]
            wire = words(read(stem+'.packed'))
            audit = words(read(stem+'.decoded'))
            stats = verify_packet(header,words(read(stem+'.fringe')),words(dense.read(stem+'.promotion')),
                                  prefix,wire,audit)
            if stats['resident_bytes']!=row['overlapping_bytes']:
                raise ValueError('resident fields differ from the dense overlap')
            row['dense_bytes'] = row['refill_bytes']
            row['refill_bytes'] = len(wire)*4
            row['decode_audit_bytes'] = len(audit)*4
            row.update(stats)
    return results


def pending_coverage(read):
    """Count entry keys inside the prospective footprint up to the first competing key."""
    with ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo:
        for row in study(read):
            stem = f"tiles-{row['window']}-{row['part']}"
            header = words(halo.read(stem+'.bin'))
            nx, ny = header[3:5]
            _, _, core, _ = layout(header,words(read(stem+'.fringe')),16)
            pending = keys(words(read(stem+'.pending'))[6:])
            y0, x0 = divmod((pending[0] & 0xffffffff) % (nx*ny),nx)
            cutoff = (header[28] | header[29]<<32) if header[27] else 1<<64
            for key in pending:
                node = key & 0xffffffff
                y, x = divmod(node % (nx*ny),nx)
                if node not in core and (x//8,y//8)!=(x0//8,y0//8):
                    cutoff = min(cutoff,key)
            before = [key for key in pending if key<cutoff]
            yield (row['window'],row['part'],len(before),
                   sum((key & 0xffffffff) not in core for key in before))
