# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare resident outputs with scalar evidence. Controls are read only after the run."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
from struct import Struct
from seed_adaptive_resident_pack import META, source

PREFIX, FINE, LAST = 8192, 131072, 231884
ACCEPTED_SHA = '6e18c71b97bc18f1e0df1b4b508475843adfd904fd13f40471492f99087d0dc6'
SUFFIX_SHA = '3f5fb592b59fce6cdbb06dac9baf9c8f7274fecd951cc3dea264edc027d802dd'
FORMATS = dict(raw='3I', accepted='Q', offers='3IfiI4B', pre1='Q', post1='Q', pre2='Q', post2='Q',
               exit='I', **{'exit-labels':'IfiI4B','exit-flags':'2I','exit-queue':'Q','forward-sites':'4I'})


def digest(b):
    return sha256(b).hexdigest()


def controls(read):
    accepted = read('accepted')
    if digest(accepted) != ACCEPTED_SHA or digest(accepted[PREFIX*8:]) != SUFFIX_SHA:
        raise ValueError('window identity or suffix hash')
    sites = {r[0] for r in Struct('<4I').iter_unpack(read('sites'))}
    for _, n, _, _ in Struct('<2IiI').iter_unpack(read('vias')):
        sites.add(n % (3445*1181))
    all_sites = list(Struct('<4I').iter_unpack(read('exit-sites')))
    forward = bytearray()
    for row in all_sites:
        if row[0] in sites:
            forward.extend(Struct('<4I').pack(*row))
        elif row[1]!=1 or row[3]!=0:
            raise ValueError('unexpected backward-only cache row')
    if len(forward)!=len(sites)*16:
        raise ValueError('forward cache row absent at exit')
    buffers = {n:read(n) for n in FORMATS if n not in ('accepted','forward-sites')}
    buffers.update(accepted=accepted[PREFIX*8:], **{'forward-sites':forward})
    return buffers,len(all_sites)-len(sites)


def first_diff(name, expected, actual):
    if expected==actual:
        return None
    fmt=Struct('<'+FORMATS[name])
    size=fmt.size
    offset=next((i for i,(a,b) in enumerate(zip(expected,actual)) if a!=b),
                min(len(expected),len(actual)))
    index=offset//size
    def row(b):
        if index*size==len(b):
            return None
        piece=b[index*size:(index+1)*size]
        return list(fmt.unpack(piece)) if len(piece)==size else {'truncated_hex':piece.hex()}
    ref,got=row(expected),row(actual)
    if name in ('raw','offers'):
        at=next((v[0] for v in (ref,got) if isinstance(v,list)),LAST)
    elif name=='accepted':
        at=PREFIX+index+1
    elif name in ('pre1','post1'):
        at=PREFIX
    elif name in ('pre2','post2'):
        at=FINE
    else:
        at=LAST
    return dict(stream=name,accepted_row=at,record_index=index,byte_offset=offset,expected=ref,actual=got)


def observed_costs(read, offers):
    meta=META.unpack(read('meta'))
    cells={n:(occ,hist) for n,_,occ,hist,_,_,_ in Struct('<3If3I').iter_unpack(read('cells'))}
    stride=meta[0]*meta[1]
    via_occ={n%stride:occ for _,n,occ,_ in Struct('<2IiI').iter_unpack(read('vias'))}
    counts=Counter()
    for r in Struct('<3IfiI4B').iter_unpack(offers):
        n,d=r[1],r[6]
        occ,hist=cells[n]
        kind='track'
        if d==8:
            kind='via'
            occ=max(occ,via_occ[n%stride])
        counts[kind+'_with_positive_occupancy']+=int(occ>0)
        counts[kind+'_with_history']+=int(hist>0)
    return dict(pressure=meta[14],via_cost=meta[15],grid=meta[16],via_spacing=meta[17],
                via_spacing_steps=meta[9],bends=sorted(set(meta[18:90])),
                steps=sorted(set(meta[90:])),**counts)


def verify(read, output):
    ref,backward=controls(read)
    differences=[]
    records={}
    state=json.loads((output/'state.json').read_bytes())
    for name,b in ref.items():
        path=output/name
        if not path.exists():
            # Missing final-state output after a safe handback is described by the return status.
            if state['status'] not in (1,2) and name not in ('raw','offers','accepted','exit'):
                continue
            actual=b''
        else:
            actual=path.read_bytes()
        diff=first_diff(name,b,actual)
        if diff:
            differences.append(diff)
        records[name]=dict(records=len(b)//Struct('<'+FORMATS[name]).size,
                           bytes=len(b),sha256=digest(b))
    expected_counts=dict(status=1,row=LAST,raw=records['raw']['records'],accepted=LAST-PREFIX,
        coarse_accepted=FINE-PREFIX,fine_accepted=LAST-FINE,via_calls=len(read('vias'))//16,
        edge_calls=len(read('edges'))//20,near_checks=len(read('near'))//12,
        near_blocks=sum(r[2] for r in Struct('<3I').iter_unpack(read('near'))),
        path_nodes=records['exit']['records']-3,exit_queue_keys=records['exit-queue']['records'])
    expected_counts['via_offers']=sum(r[6]==8 for r in Struct('<3IfiI4B').iter_unpack(ref['offers']))
    expected_counts['track_offers']=records['offers']['records']-expected_counts['via_offers']
    expected_counts['goal']=Struct('<I').unpack(ref['exit'][-4:])[0]
    expected_counts['border']=Struct('<I').unpack(ref['exit'][4:8])[0]
    wrong={k:(v,state.get(k)) for k,v in expected_counts.items() if state.get(k)!=v}
    # Activations happen after the track/via offers for the last accepted key in that stage.
    order='raw accepted offers pre1 post1 pre2 post2 exit exit-labels exit-flags exit-queue forward-sites'.split()
    differences.sort(key=lambda d:(d['accepted_row'],order.index(d['stream'])))
    return dict(ok=not (wrong or differences),first_divergence=next(iter(differences),None),
                counter_mismatches=wrong,controls=records,backward_only_sites=backward,
                observed_costs=observed_costs(read,ref['offers']),
                control_bytes=sum(v['bytes'] for v in records.values()),state=state)


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture',type=Path)
    parser.add_argument('output',type=Path)
    args=parser.parse_args()
    with source(args.capture) as read:
        report=verify(read,args.output)
    print(json.dumps(report,indent=2))
    raise SystemExit(0 if report['ok'] else 1)
