# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare a private native sparse overlay and replay first-seed commands, offline."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, words
from seed_edge_evidence import by_window, check_snapshot, verify_edges
import seed_combined_wire as wire

ROOT = Path(__file__).resolve().parent
PINS = {
    'm5-seed-edge-demand.zip': '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602',
    'seed_portable_return.patch': 'b9ba09f0854a94e9aea16c8d3cd09481dc2dcd259a2422e2ef8bad51f3a46c57',
    'seed_portable_return.csv': 'c52925cf718d3f5567f0364857f3b28b09f09e292a799ccef1203e8bb9c5b397',
    'seed_combined_wire.csv': '911e1e5d5b6f2d11683b960e8a37a255d7ab39e1fea461a72290d9e61bf250a5',
    'seed_return_codec.py': '9234b8619af1b73148664b1145444ca6d6c75a9cbc355222c03196cd2ba72910',
    'seed_combined_wire.py': 'e176e08545c3f3e37ccd83597386d7a905db8f5153c2e9511ebb2a56cf823e0d',
    'seed_edge_evidence.py': 'd3a2ad92f49c53c7b120b62f872d9261db3cf7e50703648a2fc0ee4c0cc081b7',
    'seed_native_sparse_emit_base.tar.gz': '7403609503403d58c501d0688dc674a6f7660a098ed3240c729d0c79ddbf22b4',
}
NATIVE_PINS = '3bfd7e57c14434450b4d77db869f8eddb613193d9e91bd4bdef326611dc05314'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def check(ok, what):
    if not ok:
        raise ValueError(what)


def copy_source(overlay, read):
    manifest = read('source-pins.json')
    check(sha(manifest) == NATIVE_PINS, 'native stage pin manifest')
    for entry in json.loads(manifest):
        name = entry['Path']
        if name.startswith('source/'):
            data = read(name)
            check(sha(data) == entry['Hash'].lower(), name)
            dest = overlay/name
            dest.parent.mkdir(exist_ok=True, parents=True)
            dest.write_bytes(data)


def prepare(base, overlay):
    check(base != overlay and base not in overlay.parents, 'overlay must be outside pinned base')
    overlay.mkdir(parents=True, exist_ok=True)
    check(not any(overlay.iterdir()), 'overlay must be empty')
    for name, expected in PINS.items():
        check(sha((ROOT/name).read_bytes()) == expected, name)
    if base is None:
        with tarfile.open(ROOT/'seed_native_sparse_emit_base.tar.gz', mode='r:gz') as files:
            copy_source(overlay, lambda name: files.extractfile(name).read())
    else:
        copy_source(overlay, lambda name: (base/name).read_bytes())
    with (ROOT/'seed_native_sparse_emit.patch').open('rb') as patch:
        subprocess.run(['patch','-p1'], cwd=overlay/'source', stdin=patch, stdout=sys.stderr, check=True)
    src = overlay/'source/src'
    # Execute the actual DLL control flow. Replace only the unavailable platform
    # annotation, HIP runtime header and kernel launch syntax in the fixture TU.
    dll = (src/'radeon_prefix_run.hip').read_text().replace('<hip/hip_runtime.h>', '"seed_native_sparse_emit_mock.hpp"')
    dll = dll.replace('__declspec(dllexport) ', '')
    dll, n = re.subn(r'(\w+)<<<([^>]+)>>>' + r'\(', r'launch(\1,\2,', dll)
    check(n == 5 and '<<<' not in dll, 'unexpected DLL launches')
    (overlay/'emulated_dll.hpp').write_text(dll)
    # Resolve only this overlay's DLL export in the unmodified host adapter.
    (overlay/'windows.h').write_text(r'''#pragma once
#include <cstring>
using HMODULE = void*;
constexpr int LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR=1, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS=2;
inline unsigned GetModuleFileNameW(void*,wchar_t* out,unsigned) {
    out[0]=L'x'; out[1]=0; return 1;
}
inline HMODULE LoadLibraryExW(const char*,void*,int){return reinterpret_cast<void*>(1);}
inline unsigned GetLastError(){return 0;}
extern "C" int hr_prefix_run_sparse_v1(const unsigned*,size_t,size_t,unsigned,unsigned,unsigned,
                                       unsigned,unsigned,unsigned*,unsigned,unsigned*,unsigned*,double*);
inline auto GetProcAddress(HMODULE,const char* name) {
    return std::strcmp(name,"hr_prefix_run_sparse_v1")==0 ? hr_prefix_run_sparse_v1 : nullptr;
}
''')
    subprocess.run(['clang++','-std=c++20','-O1','-g','-ffp-contract=off','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','-I',src,'-I',ROOT,'-I',overlay,
                    ROOT/'seed_native_sparse_emit_test.cpp',src/'radeon_prefix_host.cpp','-o',overlay/'fixture'], check=True)
    subprocess.run([overlay/'fixture'], cwd=overlay, check=True)


def table(name):
    with (ROOT/name).open() as f:
        return {(r['arm'],r['window']): r for r in csv.DictReader(f)}


def replay(stage):
    item34 = table('seed_portable_return.csv')
    item27 = table('seed_combined_wire.csv')
    rows = []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z, (stage/'emulation.log').open('w') as log:
        print('Portable emulation. Device identification and HIP events below are stand-ins.',file=log,flush=True)
        cases = list(csv.DictReader(z.read('entries.csv').decode().splitlines()))
        scalar = {}
        for w, at, *edge in ledger(z.read('scalar/checks/video.log').decode(),'hr_scalar_edge'):
            scalar.setdefault(w,{}).setdefault(at,[]).append(edge)
        logs = {a: z.read(a+'/checks/video.log').decode() for a in ('full','ring')}
        checked = {a: by_window(log,'hr_checked_edge') for a,log in logs.items()}
        committed = {a: by_window(log,'hr_patch_commit') for a,log in logs.items()}
        for c in cases:
            arm, window = key = c['arm'], c['window']
            stem = window+'-0'
            initial = z.read(f'{arm}/wire-{stem}.bin')
            (stage/'input').write_bytes(initial)
            (stage/'dense_input').write_bytes(z.read(f'{arm}/tiles-{stem}.bin'))
            layout = wire.fields.Layout.parse(words(initial))
            _, bounds = layout.split_payload()
            subprocess.run([stage/'fixture',str(len(initial)//4-len(bounds))],cwd=stage,stderr=log,check=True)
            rows_bin = (stage/'rows').read_bytes()
            probes = (stage/'probes').read_bytes()
            masks = (stage/'masks').read_bytes()
            packet = (stage/'packet').read_bytes()
            audit = (stage/'audit').read_bytes()
            for data, member in [(rows_bin,f'tiles-{stem}.device'),(probes,f'probes-{stem}.bin'),
                                 (masks,f'requests-{window}.bin'),(audit,f'audit-{stem}.bin')]:
                check(data == z.read(f'{arm}/{member}'), (key,member))
            grid = layout.prefix[4:34]
            check(wire.encode_return(rows_bin,probes,masks,grid) == packet, (key,'item 27 packet'))
            check(wire.decode_return(packet,grid) == (rows_bin,probes,masks), (key,'item 27 decode'))
            native_rows = decode_rows(words(rows_bin)[2:])
            n = len(native_rows)
            accepted = int(c['committed'])
            check(native_rows[:accepted] == decode_rows(words(z.read(f'scalar/patch-{stem}.oracle')))[:accepted]
                  and probe_rows(probes)[:accepted] == probe_rows(z.read(f'scalar/patch-{stem}.probes'))[:accepted],
                  (key,'scalar retirement'))
            w = int(window)
            terminal, edges = verify_edges(native_rows,words(masks),accepted,scalar[w],checked[arm].pop(w,[]))
            check((terminal,edges)==(int(c['terminal_checks']),int(c['checked_edges'])), (key,'edge decisions'))
            # Match the original host's retirement ledger, including the first denied
            # row's absence. The returned packet itself includes that row and its suffix.
            commits = [[0, at, (row[1]<<32)|row[0], row[2], row[4], len(hits)]
                       for at,(row,hits) in enumerate(zip(native_rows[:accepted],probe_rows(probes)[:accepted]),1)]
            check(committed[arm].pop(w,[]) == commits, (key,'committed rows'))
            check_snapshot(z.read(f'{arm}/tiles-{stem}.bin'),native_rows,audit)
            prior = item34.pop(key)
            cost = item27.pop(key)
            check((n,accepted,words(rows_bin)[1],len(packet),len(audit)) ==
                  tuple(int(prior[k]) for k in ('proposed','retired','stop','packet_bytes','audit_bytes'))
                  and len(packet) == int(cost['return_bytes']) and sha(packet) == prior['packet_sha256']
                  and sha(audit) == prior['audit_sha256'], (key,'archived ledgers'))
            rows.append(dict(arm=arm,window=w,proposed=n,retired=accepted,stop=words(rows_bin)[1],
                             offers=sum(r[2] for r in native_rows),discarded_offers=sum(r[2] for r in native_rows[accepted:]),
                             checked_edges=edges,header_bytes=12,body_and_masks_bytes=len(packet)-12,
                             packet_bytes=len(packet),audit_bytes_if_enabled=len(audit),
                             packet_sha256=sha(packet),audit_sha256=sha(audit)))
    check(len(rows)==48 and not item34 and not item27 and not any(checked.values())
          and not any(committed.values()), 'incomplete replay')
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('native_stage', type=Path, nargs='?', help='optional original native cache stage')
    parser.add_argument('empty_overlay', type=Path)
    args = parser.parse_args()
    stage = args.empty_overlay.resolve()
    prepare(args.native_stage.resolve() if args.native_stage else None,stage)
    rows = replay(stage)
    writer = csv.DictWriter(sys.stdout,fieldnames=rows[0].keys(),lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
