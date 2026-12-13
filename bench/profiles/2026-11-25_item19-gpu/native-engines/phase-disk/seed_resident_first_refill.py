# SPDX-License-Identifier: AGPL-3.0-or-later
"""Suspend a first-seed expansion at its first missing planar tile, and service it once."""
from collections import defaultdict
import csv
from hashlib import sha256
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_coupled_long_prefix import LONG, PINS, STOPS, build, certify, unpack
from seed_host_handback import scalar_queue
from seed_request_packing import require
from seed_rollback import key, pack


def replace(source, before, after):
    require(source.count(before) == 1, 'unexpected pinned source ' + before)
    return source.replace(before, after)


def compile_fixture(route, folder):
    build(route, folder)
    header = folder/'prefix_search.hip.hpp'
    source = header.read_text()
    begin = source.index('    __device__ Stop expand(')
    end = source.index('\n};', begin)
    expand = source[begin:end].replace('Stop expand(', 'Attempt expand(').replace('return ', 'co_return ')
    before = 'if (nk<0) { record_stop("neighbor-tile",xx,yy); co_return outside; }'
    expand = replace(expand, before, '''if (nk<0) {
                record_stop("neighbor-tile",xx,yy);
                uint tile=(uint(yy)/8)*((p->nx+7)/8)+uint(xx)/8;
                co_yield Fault{p->ordinal,p->gen,tile,uint(key),uint(key>>32),d};
                nk=slot(xx,yy);
                if (nk<0) co_return outside;
            }''')
    source = source[:begin]+expand+source[end:]
    source = replace(source, 'return p->width*p->height;', 'return p->width*p->height+64;')
    source = replace(source, 'int lo=0,hi=p->height/8;',
                     'if (tile==resident) return p->width*p->height+(y%8)*8+x%8;\n        int lo=0,hi=p->height/8;')
    source = replace(source, '__global__ void run_patch(',
                     'static void start(Search&);\nstatic Stop drive(Search&,Attempt,uint,uint*);\n'
                     'static void finish(Search&);\n__global__ void run_patch(')
    # The archive stores the original site and node strides. Add the spare only after parsing.
    source = replace(source, 'ptr+=6*s.area();', 'ptr+=6*p->width*p->height;')
    source = replace(source, 's.halo_ids=ptr+9*p->nl*s.area();', 's.halo_ids=ptr+9*p->nl*p->width*p->height;')
    source = replace(source, 'uint completed=0;', 'start(s);\n    uint completed=0;')
    source = replace(source, 'reason=s.expand(k,n,l,x,y,index,f,result+2+completed*73);',
                     'uint* row=result+2+completed*73;\n        reason=drive(s,s.expand(k,n,l,x,y,index,f,row),completed,row);')
    source = replace(source, 'record_stop("external-floor",', 'floor_stop=k; record_stop("external-floor",')
    source = replace(source, 'result[0]=completed;', 'finish(s);\n    result[0]=completed;')
    header.write_text(source)
    exe = folder/'resume'
    subprocess.run(['c++', '-std=c++20', '-O2', '-ffp-contract=off', '-I', folder,
                    ROOT/'seed_resident_first_refill.cpp', '-o', exe], check=True)
    return exe


def directory(blob):
    raw = words(blob)
    head = raw[:30]
    nt = head[15]//8
    start = 30+2*head[26]
    end = start+72+8*head[5]+3*head[25]+(2*head[20]+1)**2
    ids = raw[end:end+nt]
    require(ids == tuple(sorted(set(ids))) and head[5]==4 and head[14:16]==(8,8*nt), 'core layout')
    sites = end+nt
    nodes = sites+nt*384
    def tile(world):
        i = ids.index(world)
        fields = raw[sites+384*i:sites+384*(i+1)]
        for l in range(4):
            at = nodes+576*(l*nt+i)
            fields += raw[at:at+576]
        require(len(fields)==64*(6+4*9), 'short independent tile')
        return fields
    return head, raw[start:end], ids, tile


FIELDS = ('attempts', 'row', 'tile', 'node', 'priority', 'direction', 'partial_offers', 'partial_probes',
          'heap_keys', 'ties_with_pop', 'requests', 'resumes', 'completed_retry', 'rejected', 'floor_key')


def execute(folder, exe, mode):
    request = folder/'request.bin'
    request.unlink(missing_ok=True)
    args = [exe, mode, 'entry', 'bounds', 'reply', 'edges', 'packet', 'state']
    msg = subprocess.check_output(args, cwd=folder, text=True).split()
    rows, probes, masks, stop = unpack((folder/'packet').read_bytes(), LONG)
    require(len(msg)==3+len(FIELDS), 'receipt layout')
    fields = dict(zip(FIELDS, map(int,msg[3:]), strict=True))
    tag = STOPS[stop] if msg[0]=='kernel' else msg[0]
    receipt = request.read_bytes() if request.exists() else b''
    return (rows, probes, masks), (tag,int(msg[1]),int(msg[2])), fields, receipt


def study(folder):
    for name, digest in PINS.items():
        require(sha256((ROOT/name).read_bytes()).hexdigest()==digest, name)
    results = []
    with ZipFile(ROOT/'seed_coupled_route.zip') as route, ZipFile(ROOT/'m5-seed-edge-demand.zip') as old:
        exe = compile_fixture(route, folder)
        offsets = {w:s for w,part,s,*_ in ledger(route.read('checks/video.log').decode(),'hr_fused_bounds') if part==0}
        edges = defaultdict(lambda: defaultdict(list))
        for w,at,*edge in ledger(old.read('scalar/checks/video.log').decode(),'hr_scalar_edge'):
            edges[w][at].append(edge)
        with (ROOT/'seed_coupled_long_prefix.csv').open() as f:
            published = list(csv.DictReader(f))
        require(len(published)==len(offsets)==24, 'window count')
        for row in published:
            w = int(row['window'])
            stem = f'{w}-0'
            dense = route.read(f'tiles-{stem}.bin')
            hdr, tables, ids, core = directory(dense)
            oh, otables, oids, original = directory(old.read(f'full/tiles-{stem}.bin'))
            require(hdr[:12]+hdr[13:15]+hdr[16:26]==oh[:12]+oh[13:15]+oh[16:26] and
                    hdr[1]==w and tables==otables, 'window/generation/parameters')
            for t in set(ids).intersection(oids):
                require(core(t)==original(t), 'original overlap differs')
            (folder/'entry').write_bytes(dense)
            (folder/'bounds').write_bytes(route.read(f'wire-{stem}.bin')[offsets[w]*4:])
            oracle = decode_rows(words(old.read(f'scalar/patch-{stem}.oracle')))
            trace = probe_rows(old.read(f'scalar/patch-{stem}.probes'))
            calls = [len(oracle)]
            for at,items in sorted(edges[w].items()):
                for node,d,_,allowed in items:
                    calls.extend((at,node,d,allowed))
            (folder/'edges').write_bytes(pack(calls))
            base, stop, f, receipt = execute(folder,exe,'control')
            keep, denial = certify(*base,oracle,trace,edges[w])
            require((len(base[0]),keep,*stop)==(int(row['proposed']),int(row['certified']),
                    row['kernel_stop'],int(row['read_x']),int(row['read_y'])) and not receipt, 'published control')
            # Compare the outgoing boundary key to an independent replay of all previous pushes.
            if stop[0]=='external-floor':
                floor = hdr[29]<<32|hdr[28]
                require(hdr[27]==1 and f['floor_key']>=floor and not f['attempts'], 'floor retirement barrier')
            data = dict(phase=row['phase'],window=w,base_proposed=len(base[0]),base_certified=keep,
                        first_boundary=row['first_boundary'],attempt_tile=f['tile'] if f['attempts'] else '',
                        attempted_row=f['row'] if f['attempts'] else '',partial_offers=f['partial_offers'],
                        partial_probes=f['partial_probes'],direction=f['direction'] if f['attempts'] else '',
                        heap_keys=f['heap_keys'],ties_with_pop=f['ties_with_pop'],
                        donor_core=int(f['attempts']>0 and f['tile'] in oids),
                        issue='',request_bytes=0,reply_bytes=0,extra_rows=0,extra_offers=0,
                        extra_probes=0,extra_directions=0,equal_priority_pairs=0,extra_return_bytes=0,kernel_stop=stop[0],
                        blocked_key=f['floor_key'] or '',external_floor=floor if stop[0]=='external-floor' else '',
                        end_certified=keep,end_reason=row['first_boundary'])
            if denial:
                denied, why, status, receipt = execute(folder,exe,'demand')
                require(why[0]=='geometry' and all(a==b[:keep] for a,b in zip(denied,base,strict=True)) and
                        status['rejected']==1 and status['attempts']==status['resumes']==0 and not receipt,
                        'denied before refill')
                data['issue']='denied at row '+str(denial[0])
            elif len(base[0])>keep:
                data['issue']='oracle exhausted before request'
            elif not f['attempts']:
                data['issue']='no planar fault'
            elif not data['donor_core']:
                data['issue']='core absent from original'
            else:
                t=f['tile']
                require(t not in ids and f['row']==keep+1 and f['attempts']==1, 'first unsupported read')
                heap, expanded = scalar_queue(dense,oracle[:keep])
                expected = next(k for k in heap if not expanded(k & 0xffffffff))
                require(expected==key(oracle[keep])==f['priority']<<32|f['node'], 'pending scalar key')
                tile = original(t)
                reply = pack((w,hdr[7],t,*tile))
                # A reply from the preceding generation must preserve the partial pop, all fields and heap.
                base_state = (folder/'state').read_bytes()
                (folder/'reply').write_bytes(pack((w,(hdr[7]-1)&0xffffffff,t,*tile)))
                bad, bad_stop, bad_status, receipt = execute(folder,exe,'demand')
                require(bad==base and bad_stop==stop and bad_status['rejected']==1 and
                        not bad_status['resumes'] and (folder/'state').read_bytes()==base_state, 'stale reply')
                expected_receipt = pack((w,hdr[7],t,f['node'],f['priority'],f['direction']))
                require(receipt==expected_receipt, 'stale request')
                (folder/'reply').write_bytes(reply)
                resumed, final_stop, status, receipt = execute(folder,exe,'demand')
                require(receipt==expected_receipt and status['resumes']==status['requests']==1 and
                        all(status[k]==f[k] for k in FIELDS[1:10]), 'resume identity')
                require(all(a[:keep]==b for a,b in zip(resumed,base,strict=True)), 'prefix before refill')
                new_bytes = (folder/'packet').stat().st_size
                old_bytes = (2+85*keep+(keep+3)//4)*4
                live = (folder/'state').read_bytes()
                eager, eager_stop, _, receipt = execute(folder,exe,'eager')
                require(resumed==eager and final_stop==eager_stop and not receipt and
                        (folder/'state').read_bytes()==live, 'eager live state, heap or partial row')
                end, denial2 = certify(*resumed,oracle,trace,edges[w])
                require(end>=keep and status['completed_retry']==int(len(resumed[0])>keep), 'retired prefix')
                data.update(issue='one refill',request_bytes=len(expected_receipt),reply_bytes=len(reply),
                            extra_rows=end-keep,extra_offers=sum(r[2] for r in resumed[0][keep:end]),
                            extra_probes=sum(map(len,resumed[1][keep:end])),
                            extra_directions=sum(m.bit_count() for m in resumed[2][keep:end]),
                            equal_priority_pairs=sum(resumed[0][i][1]==resumed[0][i-1][1] and
                                                     resumed[0][i][0]!=resumed[0][i-1][0] for i in range(keep,end)),
                            extra_return_bytes=new_bytes-old_bytes,end_certified=end,end_reason='denied-edge' if denial2 else
                            'oracle-end' if end<len(resumed[0]) else final_stop[0])
            results.append(data)
    return results


if __name__=='__main__':
    with TemporaryDirectory() as tmp:
        print(as_csv(study(Path(tmp))),end='')
