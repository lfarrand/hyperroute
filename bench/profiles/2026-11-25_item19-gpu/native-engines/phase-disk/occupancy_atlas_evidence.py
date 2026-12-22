# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check incremental exact and margin counts against the device and independent scalar fields."""
import csv
import struct
from hashlib import sha256
from zipfile import ZipFile

from direct_refill_evidence import ledger
from forward_residuals_evidence import PREVIOUS, ROOT, unpack
from plane_packet_evidence import fields, words


def accounting(raw, layout, packet, entry, definitions):
    """Count removable words while preserving definitions referenced by any other field in this epoch."""
    prefix,tail = packet[2:4]
    start = int(entry['arena_start_bytes'])//4
    epoch = int(entry['epoch'])
    refs = packet[4+prefix+2*raw[12]:tail]
    vectors = [key for _,(_,_,key,_) in layout if key is not None]
    removed = raw[12]  # one derived block count in the halo directory per tile
    for key,ref in zip(vectors,refs,strict=True):
        occ = key[0]=='halo' or (key[0]=='site' and key[-1] in (3,4)) or (key[0]=='node' and key[-1]==5)
        offset = ref & (PREVIOUS-1)
        token = (epoch, offset if ref&PREVIOUS else start+offset)
        if token not in definitions:
            if ref&PREVIOUS:
                raise ValueError('unknown definition')
            _,size = unpack(packet,tail+offset,ref>>27)
            definitions[token] = [int(entry['window']),4*size,True]
        definitions[token][2] &= occ
        removed += occ
    return 4*removed


def run_packet(changes):
    """Two words per run. The address uses 24 bits and length minus one uses eight."""
    output = bytearray()
    first = value = length = 0
    for key,new in sorted(changes):
        if not 0<=key<1<<24:
            raise ValueError('24-bit tile address exceeded')
        if length and key==first+length and new==value and length<256:
            length += 1
        else:
            if length:
                output.extend(struct.pack('<II',first|((length-1)<<24),value))
            first,value,length = key,new,1
    if length:
        output.extend(struct.pack('<II',first|((length-1)<<24),value))
    return bytes(output)


def study(read):
    pins = dict(x.split(maxsplit=1)[::-1] for x in read('download-pins.txt').decode().splitlines())
    log = read('live/checks/video-0-metal.log').decode()
    events = ledger(log,'hr_atlas')
    mirror,definitions = {},{}
    result = {}
    with ZipFile(ROOT/'m4-rank-refills.zip') as base, ZipFile(ROOT/'m4-field-arena.zip') as arena:
        entries = csv.DictReader(arena.read('field-arena-runs.csv').decode().splitlines())
        for event,entry in zip(events,entries,strict=True):
            w,requested,installed,fresh,clean,dirty,scanned,added,replaced,writes,resident,*ns = event
            stem = f'tiles-{w}-0'
            def pinned(ext,data):
                if sha256(data).hexdigest()!=pins[stem+ext]:
                    raise ValueError(f'capture mismatch at {stem+ext}')
                return words(data)
            raw = pinned('.bin',base.read('live/'+stem+'.bin'))
            updates = pinned('.changes',read(stem+'.changes'))
            output = pinned('.occ',read(stem+'.occ'))
            layout = list(fields(raw))
            vectors = [(offset,key) for offset,(_,_,key,_) in layout if key is not None]
            ids = sorted({key[1] for _,key in vectors})
            if (len(ids)!=requested or w!=int(entry['window']) or len(output)!=256*requested or
                    len(set(ids)-mirror.keys())!=fresh or fresh+clean+dirty!=requested or
                    writes<resident or len(updates)!=2*(added+replaced) or min(ns)<0):
                raise ValueError('invalid occupancy entry')
            computed = []
            cold = new = changed = restored = 0
            nx,ny = raw[3:5]
            bx = (nx+7)//8
            for i,t in enumerate(ids):
                tile = output[256*i:256*(i+1)]
                old = mirror.get(t,(0,)*256)
                diffs = 0
                for slot,(v,prev) in enumerate(zip(tile,old,strict=True)):
                    cold += bool(v)
                    if v!=prev:
                        computed.append((256*t+slot,v))
                        diffs += 1
                        restored += v==0
                if t in mirror:
                    changed += diffs
                else:
                    new += diffs
                mirror[t] = tile
            if (sorted(zip(updates[::2],updates[1::2],strict=True))!=sorted(computed) or
                    (new,changed,len(mirror))!=(added,replaced,installed)):
                raise ValueError('device snapshot and writes disagree')
            packed = run_packet(zip(updates[::2],updates[1::2],strict=True))
            expanded = []
            for code,value in struct.iter_unpack('<II',packed):
                offset = code & 0xffffff
                expanded.extend((offset+lane,value) for lane in range(1+(code>>24)))
            if expanded!=sorted(computed):
                raise ValueError('run packet does not recreate the device changes')
            use_margin = bool(raw[16] or raw[17])
            per_layer = bool(raw[17] and not raw[16])
            # Reproduce padded reads from their clipped physical cells. Block
            # counts include physical sites once, even at a partial board edge.
            def values(t):
                counts = mirror[t]
                by_layer = [counts[64*l:64*(l+1)] for l in range(4)]
                sites = [sum(bool(v>>16) for v in lane) if use_margin else max(v&65535 for v in lane)
                         for lane in zip(*by_layer,strict=True)]
                block = sum(bool(v) for v in sites)
                lanes = []
                for lane in range(64):
                    x = min(nx-1,t%bx*8+lane%8)
                    y = min(ny-1,t//bx*8+lane//8)
                    lanes.append((y%8)*8+x%8)
                return by_layer,sites,block,lanes
            tables = {t:values(t) for t in ids}
            halo_ids = [k[1] for _,k in vectors if k[0]=='halo' and k[2]==0]
            halo_stride = 1+64*(4 if per_layer else 1)
            halo_start = len(raw)-raw[12]*halo_stride
            observed = 0
            for offset,(stride,length,key,category) in layout:
                if key is None:
                    if category=='halo occupancy':
                        tile_idx = (offset-halo_start)//halo_stride
                        if raw[offset]!=tables[halo_ids[tile_idx]][2]:
                            raise ValueError('halo block differs')
                        observed += 1
                    continue
                by_layer,sites,block,lanes = tables[key[1]]
                if key[0]=='site' and key[-1]==4:
                    expected = [block]*64
                elif (key[0]=='site' and key[-1]==3) or (key[0]=='halo' and not per_layer):
                    expected = [sites[l] for l in lanes]
                elif key[0]=='halo' or (key[0]=='node' and key[-1]==5):
                    layer = by_layer[key[2]]
                    expected = [layer[l]>>16 if use_margin else layer[l]&65535 for l in lanes]
                else:
                    continue
                if tuple(expected)!=raw[offset:offset+stride*length:stride]:
                    raise ValueError('scalar occupancy projection differs')
                observed += length
            packet = words(arena.read(stem+'.wire'))
            removable = accounting(raw,layout,packet,entry,definitions)
            result[w] = dict(phase=entry['phase'],window=w,requested_tiles=requested,installed_tiles=installed,
                             fresh_tiles=fresh,clean_hits=clean,dirty_hits=dirty,scanned_xy=scanned,
                             total_writes=writes,writes_to_resident=resident,fresh_pairs=added,changed_pairs=replaced,
                             zero_replacements=restored,cold_pair_bytes=8*cold,update_bytes=4*len(updates),
                             run_bytes=len(packed),run_sha256=sha256(packed).hexdigest(),
                             original_occupancy_words=observed,audit_id_bytes=4*len(ids),audit_bytes=4*len(output),
                             core_wire_bytes=len(packet)*4,removable_index_bytes=removable,exclusive_definition_bytes=0,
                             init_ns=ns[0],prepare_ns=ns[1],setup_ns=ns[2],wait_ns=ns[3],audit_ns=ns[4])
    if sum(n for _,n,_ in definitions.values())!=sum(int(r['new_definition_bytes']) for r in
            csv.DictReader((ROOT/'field-arena-runs.csv').read_text().splitlines())):
        raise ValueError('dictionary definition accounting differs')
    for w,size,exclusive in definitions.values():
        if exclusive:
            result[w]['exclusive_definition_bytes'] += size
    for row in result.values():
        row['net_extra_bytes'] = row['update_bytes']-row['removable_index_bytes']-row['exclusive_definition_bytes']
    return list(result.values())
