# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct the tile chosen before dispatch and check guarded retirement on Metal."""
from hashlib import sha256
import json
import math
from zipfile import ZipFile

from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, float32, words
from planar_fringe_evidence import ROOT, layout
from plane_packet_evidence import commits
from rank_refill_evidence import study as check_reference
from tile_refill_fields import verify_packet


def tile_origin(node, nx, ny):
    y,x = divmod(node%(nx*ny),nx)
    return (x//8*8,y//8*8)


def ranked_tiles(header, core, border):
    nx, ny, layers = header[3:6]
    plane = nx*ny
    start = 30+2*header[26]+72
    steps = list(map(float32,header[start:start+8*layers]))
    scores = {}
    for root in header[30:30+2*min(32,header[26]):2]:
        record = core.get(root)
        if record is None or record[2]!=header[7] or record[3]&0x1000:
            continue
        layer, cell = divmod(root,plane)
        y,x = divmod(cell,nx)
        step = steps[8*layer:8*layer+8]
        for node,label in border.items():
            if node//plane!=layer:
                continue
            yy,xx = divmod(node%plane,nx)
            dx,dy = xx-x,yy-y
            diagonal = min(abs(dx),abs(dy))
            h = float32(label[8])
            if not math.isfinite(h):
                continue
            d = (5 if dy<0 else 3) if dx<0 else (7 if dy<0 else 1)
            score = (float32(record[0]) + diagonal*step[d] + (abs(dx)-diagonal)*step[4 if dx<0 else 0]
                     + (abs(dy)-diagonal)*step[6 if dy<0 else 2] + h)
            tile = tile_origin(node,nx,ny)
            if math.isfinite(score) and (tile not in scores or (score,node)<scores[tile]):
                scores[tile] = (score,node)
    return sorted(scores.items(), key=lambda item: item[1])


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    batches = commits(log)
    shared = json.loads(read('shared-files.json'))
    downloads = {name:digest for digest,name in (line.split(maxsplit=1)
                 for line in read('download-pins.txt').decode().splitlines())}
    link = json.loads((ROOT/'studypc-current-label-link.json').read_bytes())
    result = []
    with ZipFile(ROOT/'m4-rank-refills.zip') as prior:
        control = check_reference(prior.read)
        expected = {f"tiles-{r['ordinal']}-0"+suffix for r in control
                    for suffix in ('.bin','.fringe','.parents','.pending')}
        if set(shared)!=expected:
            raise ValueError('incomplete entry and checkpoint references')
        for name,h in shared.items():
            if sha256(prior.read('live/'+name)).hexdigest()!=h or downloads[name]!=h:
                raise ValueError('entry or checkpoint differs from independent run')
        old_log = prior.read('live/live/checks/video-0-metal.log').decode()
        old_batches = commits(old_log)
        for base,prev,pick,command in zip(control,ledger(old_log,'hr_rank_entry'),ledger(log,'hr_forecast'),
                                          ledger(log,'hr_forecast_command'),strict=True):
            w,chosen,choose_ns = pick
            ordinal,first,first_stop,fault,node,hit,total,stop,gather,setup,wait,copy = command
            if (w!=ordinal or w!=base['ordinal'] or prev[:4]!=[w,first,first_stop,fault]
                    or min(choose_ns,gather,setup,wait,copy)<0):
                raise ValueError('entry outcome or clock differs')
            stem = f'tiles-{w}-0'
            def old(suffix):
                return prior.read('live/'+stem+suffix)
            raw,fringe,pending = (words(old(s)) for s in ('.bin','.fringe','.pending'))
            _,_,core,border = layout(raw,fringe,16)
            ranked = ranked_tiles(raw,core,border)
            if chosen!=(ranked[0][1][1] if ranked else -1):
                raise ValueError('forecast differs from entry-only score')
            nx,ny = raw[3:5]
            actual_tile = tile_origin(node,nx,ny) if fault else None
            fault_rank = next((i for i,(tile,_) in enumerate(ranked,1) if tile==actual_tile),None)
            expected_hit = fault_rank==1
            if node!=(pending[4] if fault else 0) or hit!=expected_hit:
                raise ValueError('fault or guarded decision differs')
            if (total,stop)!=((prev[4],prev[5]) if hit else (first,first_stop)):
                raise ValueError('incorrect guarded stop')
            device = words(read(stem+'.device'))
            rows = decode_rows(device[2:])
            scalar = decode_rows(words(prior.read(f'oracle/patch-{w}-0.oracle')))
            if (device[:2]!=(total,stop) or len(rows)!=total or rows!=scalar[:total]
                    or read(stem+'.directions')!=old('.directions')[:4*total]):
                raise ValueError('device expansions differ from the scalar prefix')
            walks = words(old('.walks'))
            expected_walks = tuple(v for i in range(0,len(walks),3) if walks[i]<total for v in walks[i:i+3])
            if words(read(stem+'.walks'))!=expected_walks:
                raise ValueError('external parent accesses differ')
            batch,*accepted = batches.pop((w,0))
            if (batch.split()[1:]!=list(map(str,(w,0,total,stop,4*len(raw))))
                    or accepted!=old_batches[(w,0)][1:1+total]):
                raise ValueError('host queue retirement differs')
            packet = words(read(stem+'.packed'))
            decoded = words(read(stem+'.decoded'))
            if chosen>=0:
                dense = words(read(stem+'.promotion'))
                if dense[:2]!=tile_origin(chosen,nx,ny) or len(dense)!=4202:
                    raise ValueError('incorrect forecast footprint')
                if hit and (read(stem+'.promotion')!=old('.promotion') or read(stem+'.decoded')!=old('.decoded')):
                    raise ValueError('resumed tile differs from the demand refill')
                if not hit and decoded:
                    raise ValueError('decoded an unused tile')
                # On a miss only the wire encoding was exercised. The comparison
                # uses the unmodified host snapshot for its resident words.
                verify_packet(raw,fringe,dense,rows[:first] if hit else [],packet,decoded if hit else dense)
            elif packet or decoded or hit:
                raise ValueError('packet without prediction')
            extra = total-first
            added_bytes = base['added_result_bytes'] if hit else 0
            row = dict(phase=base['phase'],window=w,predicted_node=chosen,actual_fault=node if fault else None,
                       clean_fault=fault,ranked_tiles=len(ranked),actual_tile_rank=fault_rank,hit=hit,initial=first,additional=extra,demand_additional=base['additional'],
                       committed=total,stop=stop,packed_bytes=4*len(packet),used_packet_bytes=4*len(packet)*hit,
                       added_result_bytes=added_bytes,choose_ns=choose_ns,gather_ns=gather,setup_ns=setup,
                       submit_to_completion_ns=wait,read_ns=copy)
            for trial in link['trials']:
                row[f"margin_ns_r{trial['round']}"] = (extra*trial[row['phase']]['allowance_ns_per_pop'] -
                    (row['packed_bytes']+added_bytes)/link['one_way_GB_s_before_protocol'])
            result.append(row)
    if batches:
        raise ValueError('unexpected device batches')
    return result
