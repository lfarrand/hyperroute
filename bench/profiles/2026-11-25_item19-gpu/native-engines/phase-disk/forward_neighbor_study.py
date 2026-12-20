# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure adjacent field snapshots across one ordinary scalar expansion."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace
from patch_long_prefix import selected

ROOT = Path(__file__).resolve().parent
START = 8193 + 32
LIMIT = 480


def cases():
    return [r for r in selected() if r['part']==0]


def prepare(src):
    router, kernel = src/'router_search.cpp', src/'patch_kernel.hpp'
    with ZipFile(ROOT/'m4-forward-residuals.zip') as archive:
        pins = dict(line.split(maxsplit=1)[::-1] for line in archive.read('source-pins.txt').decode().splitlines())
        from hashlib import sha256
        for name in ('router_search.cpp','patch_kernel.hpp','patch_live.mm','forward_vectors.hpp','forward_vectors_decode.hpp'):
            if sha256((src/name).read_bytes()).hexdigest() != pins['live/source/src/'+name]:
                raise ValueError('residual source differs '+name)
    code = router.read_text()
    a = code.index('    const int late = [ordinal]')
    b = code.index('    ++cx.search_gen;', a)
    guard = ' || '.join('ordinal=='+str(r['ordinal']) for r in cases())
    code = code[:a]+f'    const bool sampled = {guard};\n    int next_handoff={START}, handoff=0;\n'+code[b:]
    a = code.index('        const int part = late &&')
    b = code.index('            if (!single', a)
    code = code[:a]+'''        if (sampled && handoff<2 && at==next_handoff) {
            const int part=handoff++;
'''+code[b:]
    code = replace(code,'            device=patch_live::run(input);','''            device=patch_live::run(input);
            next_handoff=at+int(device.pops.size())+1;
            std::fprintf(stderr,"hr_neighbor_entry %u %d %d %zu\\n",ordinal,part,at,device.pops.size());''')
    code = replace(code,'            const auto& pop=device.pops[cursor++];',
                   '            const int part=handoff-1;\n            const auto& pop=device.pops[cursor++];')
    router.write_text(code)
    kernel.write_text(replace(kernel.read_text(),'while (completed<1024)',f'while (completed<{LIMIT})'))
