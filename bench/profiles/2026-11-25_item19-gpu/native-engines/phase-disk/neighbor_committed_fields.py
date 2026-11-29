# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure which common fields are predictable from committed mutations across a refill."""
from functools import lru_cache
from zipfile import ZipFile

from forward_neighbor_evidence import comparison
from forward_neighbor_study import ROOT, START, cases
from patch_frontier_evidence import words, decode_rows


def study(read):
    results = []
    with ZipFile(ROOT/'m4-patch-frontier.zip') as head, ZipFile(ROOT/'m4-long-patch-prefix.zip') as rest:
        for case in cases():
            w = case['ordinal']
            before, after = [words(read(f'tiles-{w}-{part}.bin')) for part in (0,1)]
            nx,ny,layers = before[3:6]
            if before[3:8] != after[3:8]:
                raise ValueError('window, net or generation changed')
            bx = (nx+7)//8
            original,_ = comparison(before,{})
            final,_ = comparison(after,{})
            shared = original.keys() & final.keys()
            predicted = {k:list(original[k]) for k in shared}
            def differences():
                changed = [key for key,v in predicted.items() if tuple(v)!=final[key]]
                return len(changed),sum(sum(a!=b for a,b in zip(predicted[k],final[k],strict=True)) for k in changed)

            @lru_cache(maxsize=8192)
            def address(node):
                layer,cell = divmod(node,nx*ny)
                y,x = divmod(cell,nx)
                if layer>=layers:
                    raise ValueError('invalid destination')
                tile = (y//8)*bx+x//8
                # The gather replicates the board edge into the padding lanes.
                xs = range(x%8,8) if x==nx-1 else (x%8,)
                ys = range(y%8,8) if y==ny-1 else (y%8,)
                return tile,layer,tuple(dy*8+dx for dy in ys for dx in xs)

            def apply(row):
                tile,l,lanes = address(row[0])
                flags = predicted.get(('node',tile,l,3))
                if flags is not None:
                    for i in lanes:
                        flags[i] |= 0x1000
                for field,value in ((1,row[5]),(2,row[6])):
                    vector = predicted.get(('site',tile,field))
                    if vector is not None:
                        for i in lanes:
                            vector[i] = value
                for j in range(row[2]):
                    dest,_,*label = row[7+6*j:13+6*j]
                    tile,l,lanes = address(dest)
                    for field,value in enumerate(label):
                        vector = predicted.get(('node',tile,l,field))
                        if vector is not None:
                            for i in lanes:
                                vector[i] = value

            untouched_fields,untouched_words = differences()
            dev = words(read(f'tiles-{w}-0.device'))
            committed = decode_rows(dev[2:])
            name = f'patch-{w}-0.oracle'
            oracle = decode_rows(words(head.read('capture/'+name)+rest.read(name)))
            offset = START-8193
            if committed != oracle[offset:offset+len(committed)] or dev[0]!=len(committed):
                raise ValueError('returned journals differ')
            for r in committed:
                apply(r)
            device_fields,device_words = differences()
            apply(oracle[offset+len(committed)])
            final_fields,final_words = differences()
            results.append(dict(phase=case['phase'],window=w,holdout=int(case['holdout']),
                                common_fields=len(shared),common_words=len(shared)*64,
                                initial_different_fields=untouched_fields,initial_different_words=untouched_words,
                                after_gpu_different_fields=device_fields,after_gpu_different_words=device_words,
                                after_cpu_different_fields=final_fields,after_cpu_different_words=final_words))
    return results
