# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply the native diagnostic to the archived goal source and run packet-only ASan/UBSan tests."""
from collections import defaultdict
from hashlib import sha256
import os
import json
from pathlib import Path
import re
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
NAME = 'seed_native_goal_receipt'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def unpack(data):
    return list(struct.unpack(f'<{len(data)//4}I', data))


def pack(words):
    return struct.pack(f'<{len(words)}I', *words)


def records(log, tag):
    return [list(map(int, line.split()[1:])) for line in log.splitlines() if line.startswith(tag+' ')]


def prepare(stage, archive, pins):
    for name in archive.namelist():
        if name.startswith('source/'):
            archive.extract(name, stage)
    source = stage/'source'
    src = source/'src'
    subprocess.run(['patch', '-s', '-p1', '-i', ROOT/(NAME+'.patch')], cwd=source, check=True)
    for name, pin in pins['overlay_sources'].items():
        require(sha256((source/name).read_bytes()).hexdigest() == pin, name)
    # Use the real host loader call and ABI signature. Only Win32 resolution,
    # the HIP runtime and launch syntax need substitutes in the packet fixture.
    symbol = 'hr_prefix_seed_native_goal_receipt_v1'
    (stage/'windows.h').write_text('''#pragma once
#include <cstring>
using HMODULE=void*;
constexpr int LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR=1, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS=2;
inline unsigned GetModuleFileNameW(void*,wchar_t* p,unsigned){p[0]=L'x';p[1]=0;return 1;}
inline HMODULE LoadLibraryExW(const char*,void*,int){return reinterpret_cast<void*>(1);}
inline unsigned GetLastError(){return 0;}
extern "C" int SYMBOL(const unsigned*,size_t,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,
                       unsigned*,size_t,unsigned*,unsigned*,double*);
inline auto GetProcAddress(HMODULE,const char* name){return std::strcmp(name,"SYMBOL")==0 ? SYMBOL : nullptr;}
'''.replace('SYMBOL',symbol))
    dll = (src/'radeon_prefix_run.hip').read_text().replace('<hip/hip_runtime.h>', '"'+NAME+'_mock.hpp"')
    dll = dll.replace('__declspec(dllexport) ', '')
    dll, n = re.subn(r'(\w+)<<<([^>]+)>>>\(', r'launch(\1,\2,', dll)
    require(n == 3 and '<<<' not in dll, 'native launches')
    (stage/'emulated_dll.hpp').write_text(dll)
    for suffix in ('_test.cpp','_mock.hpp'):
        (stage/(NAME+suffix)).write_bytes((ROOT/(NAME+suffix)).read_bytes())
    flags = ['clang++','-std=c++20','-O1','-ffp-contract=off','-fsanitize=address,undefined',
             '-fno-sanitize-recover=all','-I',stage,'-I',src,'-I',source/'include']
    subprocess.run(flags+[stage/(NAME+'_test.cpp'),src/'radeon_prefix_host.cpp','-o',stage/'test'],check=True)
    # Check the real router translation unit, substituting declarations for the
    # Windows trace provider. This neither links nor executes a router.
    (stage/'bcrypt.h').write_text('''#pragma once
using BCRYPT_ALG_HANDLE=void*; using BCRYPT_HASH_HANDLE=void*; using NTSTATUS=long;
using PUCHAR=unsigned char*; using ULONG=unsigned long;
#define BCRYPT_SUCCESS(x) ((x)>=0)
#define BCRYPT_SHA256_ALGORITHM L"SHA256"
NTSTATUS BCryptHashData(void*,PUCHAR,ULONG,ULONG);
NTSTATUS BCryptOpenAlgorithmProvider(void**,const wchar_t*,const wchar_t*,ULONG);
NTSTATUS BCryptCreateHash(void*,void**,PUCHAR,ULONG,PUCHAR,ULONG,ULONG);
NTSTATUS BCryptFinishHash(void*,PUCHAR,ULONG,ULONG);
NTSTATUS BCryptDestroyHash(void*); NTSTATUS BCryptCloseAlgorithmProvider(void*,ULONG);
''')
    subprocess.run(flags+['-fsyntax-only','-DKR_NATIVE_GPU','-DHR_OWNER_FIELD',
                          '-I',source/'experiments/native_gpu',src/'router_search.cpp'],check=True)
    subprocess.run([stage/'test'],check=True)
    engine = source/'experiments/native_gpu'
    prices = ROOT/(NAME+'_prices.cpp')
    subprocess.run(flags+['-I',engine,'-DRECEIPT_TEST_DRIVER','-shared','-fPIC',prices,
                          '-o',stage/'hr_gpu_hip.so'],check=True)
    subprocess.run(flags+['-I',engine,prices,engine/'engine.cpp','-o',stage/'prices'],check=True)
    subprocess.run([stage/'prices'],env=dict(os.environ,HR_GPU_ENGINE='hip',HR_GPU_DEFER_INIT='0'),check=True)



def replay(stage, archive, base, window, geometry, accepted):
    stem = f'{window}-0'
    read = lambda name: archive.read(base+name)
    dense = unpack(read('tiles-'+stem+'.bin'))
    wire = unpack(read('wire-'+stem+'.bin'))
    tiles = dense[15]//8
    bounds = wire[-16:]
    require(bounds[8:11] == [tiles,4,0] and bounds[15] == 0, 'cold bounds')
    for i, tile in enumerate(dense[wire[2]-tiles:wire[2]]):
        bounds.append(tile<<8 | i)
    rows = unpack(read('tiles-'+stem+'.device'))
    probes = unpack(read('probes-'+stem+'.bin'))
    count, stop = rows[:2]
    path, key = [], []
    if base:
        masks = unpack(read(f'requests-{window}.bin'))
        require(len(masks)==count and max(masks)<256,'empty case direction masks')
        packed = [sum(v<<(8*j) for j,v in enumerate(masks[i:i+4])) for i in range(0,count,4)]
    else:
        fixed = unpack(read('return-'+stem+'.bin'))
        end = 2+85*count
        packed = fixed[end:end+(count+3)//4]
        trailer = fixed[end+len(packed):]
        if trailer:
            key, path = trailer[:2], trailer[3:]
            require(window==16982 and trailer[2]==len(path)==55 and pack(path)==read('test/goal/path.bin'),
                    'scalar path')
    frame = [0,count,stop,len(path)]
    r, p = 2, 0
    for _ in range(count):
        n, m = 7+6*rows[r+2], 1+probes[p]
        frame.extend(rows[r:r+n]); frame.extend(probes[p:p+m])
        r += n
        p += m
    require((r,p)==(len(rows),len(probes)),'archive row/probe extents')
    frame.extend(packed+key+path)
    frame[0] = len(frame)
    case = stage/f'case-{window}-{"full" if base else "coupled"}'
    case.mkdir()
    for name, data in [('entry',dense),('bounds',bounds),('expected',frame),('expected-wire',wire),
                       ('rows',rows),('probes',probes),('mask-words',packed),
                       ('edges',geometry),('path',path),('outcome',[accepted,int(stop in (5,6))])]:
        (case/(name+'.bin')).write_bytes(pack(data))
    (case/'expected-audit.bin').write_bytes(read('audit-'+stem+'.bin'))
    return dict(layout='full' if base else 'coupled',window=window,rows=count,accepted=accepted,stop=stop,
                path_nodes=len(path),price_cells=(dense[10]-dense[8]+1)*(dense[11]-dense[9]+1)*dense[5],
                receipt_bytes=4*len(frame),audit_bytes=4*len(dense),receipt_sha256=sha256(pack(frame)).hexdigest())


def main():
    pins = json.loads((ROOT/(NAME+'_pins.json')).read_bytes())
    for name, pin in pins['files'].items():
        require(sha256((ROOT/name).read_bytes()).hexdigest()==pin,name)
    with TemporaryDirectory() as tmp, ZipFile(ROOT/'seed_goal_handback.zip') as coupled, \
            ZipFile(ROOT/'m5-seed-edge-demand.zip') as old:
        stage = Path(tmp)
        prepare(stage,coupled,pins)
        results = []
        for archive,base in [(coupled,''),(old,'full/')]:
            log = archive.read(base+'checks/video.log').decode()
            geometry = defaultdict(list)
            for window,row,node,direction,_,allowed in records(log,'hr_checked_edge'):
                geometry[window].extend([row,node,direction,allowed])
            samples = [(20316,348)] if base else [(w,n) for w,_,n,_,_ in records(log,'hr_seed_proposal')]
            for window,accepted in samples:
                results.append(replay(stage,archive,base,window,geometry[window],accepted))
        # Reuse the same simulated DLL buffers, including after the successful goal.
        directories = [stage/f"case-{r['window']}-{r['layout']}" for r in results]
        run = subprocess.run([stage/'test',*directories],capture_output=True,text=True)
        require(run.returncode==0,run.stderr)
    require(len(results)==25 and len({(r['layout'],r['window']) for r in results})==25,'case coverage')
    print(json.dumps(results,indent=2))


if __name__=='__main__':
    main()
