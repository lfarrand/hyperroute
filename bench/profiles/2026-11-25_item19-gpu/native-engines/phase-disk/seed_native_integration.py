# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild the private first-seed source and replay archived commands without a router or GPU."""
import argparse
from collections import defaultdict
import csv
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows
from seed_combined_wire import encode_return
import seed_native_goal_receipt as goal

ROOT = Path(__file__).resolve().parent
NAME = 'seed_native_integration'


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def tree(source):
    return {p.relative_to(source).as_posix(): digest(p) for p in sorted(source.rglob('*')) if p.is_file()}


def prepare(stage, native):
    pins = json.loads((ROOT/(NAME+'_pins.json')).read_bytes())
    for name, pin in pins['inputs'].items():
        require(digest(ROOT/name) == pin, name)
    require(not stage.exists(), 'supply a new private path')
    if native:
        require(native != stage and native not in stage.parents, 'stage overlaps native input')
    stage.mkdir(parents=True,mode=0o700)
    with tarfile.open(ROOT/'seed_native_sparse_emit_base.tar.gz') as archive:
        def read(name):
            if native:
                return (native/name).read_bytes()
            return archive.extractfile(name).read()
        manifest = read('source-pins.json')
        require(sha256(manifest).hexdigest() == pins['native_manifest'], 'native manifest')
        for entry in json.loads(manifest):
            name = entry['Path']
            if not name.startswith('source/'):
                continue
            data = read(name)
            require(sha256(data).hexdigest() == entry['Hash'].lower(), name)
            dest = stage/name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
    subprocess.run(['patch','-s','-F','0','-p1','-i',ROOT/(NAME+'.patch')],cwd=stage/'source',check=True)
    require(tree(stage/'source') == pins['source'], 'integrated source pin mismatch')


def compile_tests(stage):
    source = stage/'source'
    src = source/'src'
    (stage/'windows.h').write_text('''#pragma once
#include <cstring>
#include <cstdlib>
#include <dlfcn.h>
using HMODULE=void*;
constexpr int LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR=1,LOAD_LIBRARY_SEARCH_DEFAULT_DIRS=2;
inline unsigned GetModuleFileNameW(void*,wchar_t* p,unsigned){p[0]=L'x';p[1]=0;return 1;}
inline HMODULE LoadLibraryExW(const char* p,void*,int){
    return std::strcmp(p,"hr_prefix_hip.dll")==0 ? dlopen(std::getenv("HR_TEST_DLL"),RTLD_NOW) : nullptr;
}
inline unsigned GetLastError(){return 0;}
inline auto GetProcAddress(HMODULE module,const char* symbol){return dlsym(module,symbol);}
''')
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
    mock = (ROOT/'seed_native_goal_receipt_mock.hpp').read_text()
    mock = re.sub(r'std::bit_cast<([^>]+)>\((\w+)\)',r'__builtin_bit_cast(\1,\2)',mock)
    mock = mock.replace('std::popcount','__builtin_popcount')
    mock = mock.replace('inline std::vector<size_t> downloads;', '''inline std::vector<size_t> downloads;
inline bool inject_stale=false;
extern "C" size_t test_download(unsigned i){return i<downloads.size() ? downloads[i] : 0;}
extern "C" void test_reset(bool stale){downloads.clear();inject_stale=stale;}''')
    mock = mock.replace('    std::memcpy(dst,src,bytes);','''    std::memcpy(dst,src,bytes);
    if (direction==hipMemcpyDeviceToHost && inject_stale && downloads.size()==1 && bytes==16)
        --dst[1];''')
    (stage/'hip_mock.hpp').write_text(mock)
    dll = (src/'radeon_prefix_run.hip').read_text().replace('<hip/hip_runtime.h>','"hip_mock.hpp"')
    dll = dll.replace('__declspec(dllexport) ','')
    dll, count = re.subn(r'(\w+)<<<([^>]+)>>>\(',r'launch(\1,\2,',dll)
    require(count == 3 and '<<<' not in dll, 'native launches')
    (stage/'dll.cpp').write_text(dll)
    flags = ['clang++','-O1','-ffp-contract=off','-fsanitize=address,undefined','-fno-sanitize-recover=all',
             '-I',stage,'-I',src,'-I',source/'include']
    library = stage/'hr_prefix_hip.dll'
    subprocess.run(flags+['-std=c++17','-shared','-fPIC',stage/'dll.cpp','-o',library],check=True)
    flags += ['-std=c++20']
    subprocess.run(flags+[ROOT/(NAME+'_test.cpp'),src/'radeon_prefix_host.cpp',library,'-o',stage/'fixture'],check=True)
    engine = source/'experiments/native_gpu'
    subprocess.run(flags+['-fsyntax-only','-DKR_NATIVE_GPU','-DHR_OWNER_FIELD','-I',engine,src/'router_search.cpp'],check=True)
    prices = ROOT/'seed_native_goal_receipt_prices.cpp'
    subprocess.run(flags+['-I',engine,'-DRECEIPT_TEST_DRIVER','-shared','-fPIC',prices,'-o',stage/'hr_gpu_hip.so'],check=True)
    subprocess.run(flags+['-I',engine,prices,engine/'engine.cpp','-o',stage/'prices'],check=True)
    subprocess.run([stage/'prices'],env=dict(os.environ,HR_GPU_ENGINE='hip',HR_GPU_DEFER_INIT='0'),check=True)


def fixtures(stage):
    directories = []
    with ZipFile(ROOT/'seed_goal_handback.zip') as coupled, ZipFile(ROOT/'m5-seed-edge-demand.zip') as old:
        full = {int(r['window']):r for r in csv.DictReader(old.read('entries.csv').decode().splitlines()) if r['arm']=='full'}
        for archive, base in [(old,'full/'),(coupled,'')]:
            log = archive.read(base+'checks/video.log').decode()
            geometry = defaultdict(list)
            for w,row,node,direction,_,allowed in goal.records(log,'hr_checked_edge'):
                geometry[w].extend((row,node,direction,allowed))
            samples = [(w,int(r['committed'])) for w,r in full.items()] if base else [
                (w,n) for w,_,n,_,_ in goal.records(log,'hr_seed_proposal')]
            require(len(samples)==24 and {w for w,_ in samples}==set(full), 'archive windows')
            for w,accepted in samples:
                res = goal.replay(stage,archive,base,w,geometry[w],accepted)
                case = stage/f"case-{w}-{res['layout']}"
                entry = goal.unpack((case/'entry.bin').read_bytes())
                mask_words = goal.unpack((case/'mask-words.bin').read_bytes())
                masks = goal.pack([(mask_words[i//4]>>(8*(i%4)))&255 for i in range(res['rows'])])
                packet = encode_return((case/'rows.bin').read_bytes(),(case/'probes.bin').read_bytes(),masks,entry[:30])
                (case/'sparse.bin').write_bytes(packet)
                original = old.read(f'full/tiles-{w}-0.bin')
                (case/'full-keys.bin').write_bytes(original[:4*(30+2*256)])
                (case/'phase.bin').write_bytes(goal.pack([int(full[w]['phase']!='negotiation')]))
                if accepted < res['rows']:
                    scalar = decode_rows(goal.unpack(old.read(f'scalar/patch-{w}-0.oracle')))
                    (case/'continuation.bin').write_bytes(goal.pack(scalar[accepted][:2]))
                directories.append(case)
    return directories


def replay(stage):
    compile_tests(stage)
    cases = fixtures(stage)
    with (stage/'replay.log').open('w') as log:
        run = subprocess.run([stage/'fixture',*cases],env=dict(os.environ,HR_TEST_DLL=str(stage/'hr_prefix_hip.dll')),
                             stdout=subprocess.PIPE,stderr=log,text=True,check=True)
    rows = run.stdout.splitlines()
    require(len(rows)==384 and len({tuple(row.split(',')[:5]) for row in rows})==384, 'switch matrix')
    return 'window,coupled,sparse,receipt,audit,proposed,accepted,stop,complete,path_nodes,frame_bytes\n'+run.stdout


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage',type=Path)
    parser.add_argument('--native',type=Path,help='optional read-only original prepared native stage')
    args=parser.parse_args()
    stage=args.stage.resolve()
    prepare(stage,args.native.resolve() if args.native else None)
    result=replay(stage)
    (stage/'replay.csv').write_text(result)
    require(result.encode()==(ROOT/(NAME+'.csv')).read_bytes(),'filed ledger differs')
    print('Verified 384 command replays and source pins in',stage)
