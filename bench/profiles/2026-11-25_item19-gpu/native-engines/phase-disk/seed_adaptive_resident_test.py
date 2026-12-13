# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise replay with alternate heap order, dispatch boundaries, and missing inputs."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import random
import shutil
from struct import Struct
import subprocess
from tempfile import TemporaryDirectory
from seed_adaptive_resident_pack import EDGE, NODE, SITE, source
from seed_adaptive_resident_verify import verify


def exercise(exe, inputs, capture, scratch):
    def run(inp, out, quota, code, audit=False):
        p=subprocess.run([exe, inp, out, str(quota), *(['--audit'] if audit else [])],check=False)
        if p.returncode!=code:
            raise RuntimeError(f'{out.name}: return code {p.returncode}, expected {code}')
        return json.loads((out/'state.json').read_bytes())
    def require(ok,reason):
        if not ok:
            raise ValueError(reason)
    with TemporaryDirectory(dir=scratch) as tmp, source(capture) as read:
        root=Path(tmp)
        copy=root/'modified'
        shutil.copytree(inputs,copy)
        # Rekey visits the set of open nodes. No recorded per-pop ordering is required.
        queue=[v[0] for v in Struct('<Q').iter_unpack((copy/'queue').read_bytes())]
        random.Random(19903).shuffle(queue)
        (copy/'queue').write_bytes(b''.join(Struct('<Q').pack(k) for k in queue))
        control=root/'control'
        state=run(copy,control,73,0,True)
        checked=verify(read,control)
        require(checked['ok'],checked['first_divergence'])
        result={'shuffled_queue_dispatches':state['dispatches']}
        mutated=bytearray((control/'offers').read_bytes())
        index=12345
        pos=index*28+8
        mutated[pos]^=1
        (control/'offers').write_bytes(mutated)
        diff=verify(read,control)['first_divergence']
        require(diff['stream']=='offers' and diff['record_index']==index and diff['byte_offset']==pos,diff)
        result['control_bit_flip']=diff

        def handback(name,reason,row=None,node=None):
            dest=root/name
            s=run(copy,dest,257,2)
            require(s['status']==reason and s['path_nodes']==0 and
                    (row is None or s['row']==row) and (node is None or s['bad_node']==node),s)
            require(Struct('<3I').unpack((dest/'exit').read_bytes())==(s['row'],s['border'],0),s)
            result[name]={k:s[k] for k in ('status','row','phase','bad_node','detail')}

        first_edge=Struct('<5I').unpack_from(read('edges'))
        row,n,d,kind,_=first_edge
        edge_id=(n*8+d)*2+kind
        edges=list(EDGE.iter_unpack((copy/'edges').read_bytes()))
        (copy/'edges').write_bytes(b''.join(EDGE.pack(k,v) for k,v in edges if k!=edge_id))
        handback('missing_directed_edge',6,row,n)
        (copy/'edges').write_bytes(b''.join(EDGE.pack(k,-1 if k==edge_id else v) for k,v in edges))
        handback('conflicting_directed_edge',8,row,n)
        shutil.copyfile(inputs/'edges',copy/'edges')

        sites=list(SITE.iter_unpack((copy/'sites').read_bytes()))
        known={s for s,valid,occ,own,_ in sites if valid}
        row,n,_,_=next(r for r in Struct('<2IiI').iter_unpack(read('vias')) if r[1]%(3445*1181) not in known)
        site=n%(3445*1181)
        for code,name,reason in [(-2,'missing_via',7),(-3,'conflicting_via',8)]:
            (copy/'sites').write_bytes(b''.join(SITE.pack(s,valid,occ,own,code if s==site else reply)
                                                for s,valid,occ,own,reply in sites))
            handback(name,reason,row,n)
        shutil.copyfile(inputs/'sites',copy/'sites')

        key,=Struct('<Q').unpack_from(read('post2'))
        n=key&0xffffffff
        nodes=bytearray((copy/'nodes').read_bytes())
        idx=next(i for i,r in enumerate(NODE.iter_unpack(nodes)) if r[0]==n)
        nodes[idx*NODE.size+28]&=~4
        (copy/'nodes').write_bytes(nodes)
        handback('missing_fine_field',5,131072,n)
        manifest=json.loads((inputs/'manifest.json').read_bytes())
        require(all(sha256((inputs/k).read_bytes()).hexdigest()==v['sha256']
                    for k,v in manifest['files'].items()),'original checkpoint changed')
        return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('executable','inputs','capture','scratch'):
        p.add_argument(name,type=Path)
    a=p.parse_args()
    print(json.dumps(exercise(a.executable.resolve(),a.inputs,a.capture,a.scratch),indent=2))
