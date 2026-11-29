# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct second packets from the first committed state and sparse corrections."""
import csv
from hashlib import sha256
from zipfile import ZipFile

from forward_neighbor_study import ROOT
from forward_residuals_evidence import PREVIOUS, fields, restore_parent, unpack, verify, words
from patch_frontier_evidence import decode_rows
from plane_packet_evidence import commits


def spans(raw):
    layout = list(fields(raw))
    return [(base,stride,key) for base,(stride,_,key,_) in layout if key is not None]


def committed(raw, output):
    data = list(raw)
    offsets = {key:(base,stride) for base,stride,key in spans(raw)}
    nx,ny = raw[3:5]
    def loc(n):
        layer, cell = divmod(n,nx*ny)
        y,x = divmod(cell,nx)
        return (y//8)*((nx+7)//8)+x//8, layer, (y%8)*8+x%8
    def addr(key,lane):
        base,stride = offsets[key]
        return base+stride*lane
    for row in decode_rows(words(output)[2:]):
        tile,layer,lane = loc(row[0])
        data[addr(('node',tile,layer,3),lane)] |= 0x1000
        for f in (1,2):
            data[addr(('site',tile,f),lane)] = row[4+f]
        for j in range(row[2]):
            n,_,*label = row[7+6*j:13+6*j]
            tile,layer,lane = loc(n)
            for f,value in enumerate(label):
                data[addr(('node',tile,layer,f),lane)] = value
    return data


def reconstruct(packet, current, previous, prior_index):
    w = words(packet)
    dense = words(current)
    vectors = spans(dense)
    old = {key:(base,stride) for base,stride,key in spans(previous)}
    nx,ny = dense[3:5]
    n,h = dense[15]//8,dense[12]
    copies = 4 if dense[17] and not dense[16] else 1
    prefix = vectors[0][0]
    old_prefix = next(iter(old.values()))[0]
    old_n,old_h = previous[15]//8,previous[12]
    dirs = 4+prefix+2*h
    if (w[:3]!=(2,len(dense),prefix) or w[dirs:dirs+3]!=(old_prefix,old_n,old_h)
            or w[4:4+prefix]!=dense[:prefix]):
        raise ValueError('changed tile header')
    def halo_names(raw, begin, count):
        start=begin+count*64*42
        return raw[start:start+raw[12]]
    halos=halo_names(dense,prefix,n)
    old_ids=[previous[old_prefix-old_n:old_prefix],halo_names(previous,old_prefix,old_n)]
    tiles=dense[prefix-n:prefix]
    halo_start=prefix+n*64*42+h
    if w[4+prefix:dirs]!=tuple(halos)+tuple(dense[halo_start+t*(1+64*copies)] for t in range(h)):
        raise ValueError('halo directories')
    maps=w[dirs+4:dirs+4+n+h]
    corr_at=w[dirs+3]
    base=dirs+4+n+h
    dest=list(dense[:prefix])+[None]*(len(dense)-prefix)
    dest[halo_start-h:halo_start]=halos
    for t,value in enumerate(w[4+prefix+h:dirs]):
        dest[halo_start+t*(1+64*copies)]=value
    index={}
    cursor=w[3]
    groups=new_refs=common=0
    allowed=set()
    for kind, names, width in ((0,tiles,42),(1,halos,copies)):
        for t,name in enumerate(names):
            mapping=maps[t+kind*n]
            shared=bool(mapping>>31)
            if shared:
                if old_ids[kind][mapping & 0x7fffffff]!=name:
                    raise ValueError('incorrect retained tile')
                common+=1
            elif mapping!=new_refs or name in old_ids[kind]:
                raise ValueError('incorrect new tile')
            for f in range(width):
                dst,stride,key=vectors[groups]
                groups+=1
                if shared:
                    src,step=old[key]
                    values=previous[src:src+64*step:step]
                    allowed.update(range(dst,dst+64*stride,stride))
                else:
                    ref=w[base+new_refs]
                    new_refs+=1
                    if ref & PREVIOUS:
                        values=prior_index[ref & ~PREVIOUS][0]
                    else:
                        if ref not in index:
                            if cursor!=w[3]+(ref & (PREVIOUS-1)):
                                raise ValueError('definition offset')
                            index[ref],length=unpack(w,cursor,ref>>27)
                            cursor+=length
                        values=index[ref]
                    if key[0]=='node' and key[-1]==1:
                        _,tile,layer,_=key
                        bx=(nx+7)//8
                        values=[restore_parent(v,(layer*ny+min(ny-1,tile//bx*8+i//8))*nx+
                                               min(nx-1,tile%bx*8+i%8)) for i,v in enumerate(values)]
                dest[dst:dst+64*stride:stride]=values
    if base+new_refs!=w[3] or cursor!=corr_at or (len(w)-corr_at)%2:
        raise ValueError('changed field lengths')
    for pos,value in zip(w[corr_at::2],w[corr_at+1::2],strict=True):
        if pos not in allowed or dest[pos]==value:
            raise ValueError('invalid correction')
        allowed.remove(pos)
        dest[pos]=value
    if tuple(dest)!=dense:
        raise ValueError('reconstructed dense input differs')
    return dict(shared_tiles=common,new_tiles=n+h-common,directory_bytes=4*dirs,
                mapping_bytes=4*(4+n+h),reference_bytes=4*new_refs,definition_bytes=4*(corr_at-w[3]),
                correction_bytes=4*(len(w)-corr_at))


def study(read):
    log=read('live/checks/video-0-metal.log').decode()
    with (ROOT/'forward-neighbor-runs.csv').open() as f:
        base=list(csv.DictReader(f))
    keys=[(int(r['window']),int(r['part'])) for r in base]
    def ledger(tag):
        lines=[list(map(int,s.split()[1:])) for s in log.splitlines() if s.startswith(tag+' ')]
        if [tuple(row[:2]) for row in lines]!=keys:
            raise ValueError(tag+' sequence')
        return {tuple(row[:2]):row[2:] for row in lines}
    detail,clocks,gathers,entries=map(ledger,('hr_changed_transport','hr_vector_wire','hr_forward_gather','hr_neighbor_entry'))
    downloads = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    rows=[]
    with ZipFile(ROOT/'m4-forward-neighbor.zip') as reference:
        if commits(log)!=commits(reference.read('live/checks/video-0-metal.log').decode()):
            raise ValueError('ordered queue or heuristic probe count differs')
        for b,key in zip(base,keys,strict=True):
            window,part=key
            stem=f'{window}-{part}'
            raw=reference.read('tiles-'+stem+'.bin')
            output=read('tiles-'+stem+'.device')
            wire=read('wire-'+stem+'.bin')
            if sha256(raw).hexdigest()!=downloads['tiles-'+stem+'.bin'] or output!=reference.read('tiles-'+stem+'.device'):
                raise ValueError('input or device journals differ from checked scalar continuation')
            size,retained,setup,encode,upload,sync,back=clocks[key]
            mode,ordinary,resident,corrections,audit,compact,mirror,check=detail[key]
            if (size,ordinary,audit)!= (len(wire),int(b['input_bytes']),len(raw)) or entries[key]!=[int(b['start']),int(b['committed'])]:
                raise ValueError('clock or capture differs')
            if part==0:
                prior,_=verify(wire,raw,{})
                state=committed(words(raw),output)
                first=wire
            if mode==2:
                metrics=reconstruct(wire,raw,state,prior)
                if sum(metrics[k] for k in metrics if k.endswith('_bytes'))!=size:
                    raise ValueError('incomplete wire accounting')
            else:
                if wire!=reference.read('wire-'+stem+'.bin'):
                    raise ValueError('ordinary packet mismatch')
                metrics=dict(shared_tiles=0,new_tiles=0,directory_bytes=0,mapping_bytes=0,reference_bytes=0,
                             definition_bytes=0,correction_bytes=0)
            if (resident!=4*len(state) or retained!=(len(first) if part else 0)
                    or corrections*8!=metrics['correction_bytes'] or min(detail[key]+clocks[key]+gathers[key])<0):
                raise ValueError('resident or correction accounting')
            rows.append(dict(phase=b['phase'],window=window,part=part,holdout=int(b['holdout']),start=int(b['start']),
                             committed=int(b['committed']),stop=int(b['stop']),mode=mode,dense_bytes=len(raw),
                             previous_wire_bytes=ordinary,input_bytes=size,result_bytes=int(b['result_bytes']),
                             committed_snapshot_bytes=resident,retained_wire_bytes=retained,corrections=corrections,
                             **metrics,gather_ns=gathers[key][0],pipeline_setup_ns=setup,encode_ns=encode,compact_ns=compact,
                             allocate_encode_commands_ns=upload,command_sync_ns=sync,readback_ns=back,host_mirror_ns=mirror,
                             audit_read_bytes=audit,audit_ns=check,wire_sha256=sha256(wire).hexdigest()))
    return rows
