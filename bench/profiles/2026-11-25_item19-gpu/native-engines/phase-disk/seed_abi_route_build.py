# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a Mac-only transport overlay over the verified integrated source."""
import json
import re
import subprocess
import sys
from pathlib import Path
from zipfile import ZipFile

from seed_native_integration import ROOT, prepare, tree
from seed_coupled_route_run import census, digest

def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(old)
    return text.replace(old, new)

def build(q):
    prepare(q, None)
    (q/'before-build.json').write_text(json.dumps(census(), indent=2))
    src = q/'source/src'
    with ZipFile(ROOT/'seed_coupled_route.zip') as control:
        (src/'live_queue_trace.hpp').write_bytes(control.read('source/src/live_queue_trace.hpp'))
    # Real sibling module, resolved relative to the running executable.
    host = src/'radeon_prefix_host.cpp'
    code = replace(host.read_text(), '<windows.h>', '<mach-o/dyld.h>\n#include <dlfcn.h>')
    start = code.index('    wchar_t executable')
    end = code.index('    if (!entry)',start)
    code = code[:start]+'''    uint32_t n=0;
    _NSGetExecutablePath(nullptr, &n);
    std::vector<char> name(n);
    if (_NSGetExecutablePath(name.data(), &n)) throw std::runtime_error("cannot locate executable");
    auto path=std::filesystem::canonical(name.data()).parent_path()/"seed_abi_portable.dylib";
    void* module=dlopen(path.c_str(),RTLD_NOW | RTLD_LOCAL);
    if (!module) throw std::runtime_error(dlerror());
    auto entry=reinterpret_cast<Run>(dlsym(module,"hr_prefix_seed_integrated_v1"));
'''+code[end:]
    host.write_text(code.replace('hr_radeon_span','hr_portable_prefix_span').replace('Radeon','portable'))
    mock = (ROOT/'seed_native_goal_receipt_mock.hpp').read_text()
    mock = re.sub(r'std::bit_cast<([^>]+)>\((\w+)\)',r'__builtin_bit_cast(\1,\2)',mock)
    mock = mock.replace('std::popcount','__builtin_popcount')
    mock = mock[:mock.index('inline int hipGetDevice(')]+mock[mock.index('inline int hipEventCreate'):]
    (src/'portable_transport.hpp').write_text(mock)
    dll = (src/'radeon_prefix_run.hip').read_text()
    a = dll.index('        int index;')
    b = dll.index('        for (auto& event',a)
    dll = dll[:a]+'        std::fprintf(stderr,"hr_prefix_transport synchronous CPU kernel on Apple arm64\\n");\n'+dll[b:]
    dll = dll.replace('<hip/hip_runtime.h>','"portable_transport.hpp"').replace('__declspec(dllexport) ','')
    dll, count = re.subn(r'(\w+)<<<([^>]+)>>>\(',r'launch(\1,\2,',dll)
    if count != 3:
        raise ValueError('prefix launches')
    (src/'portable_prefix.cpp').write_text(dll)
    cm = q/'source/CMakeLists.txt'
    cm.write_text(replace(replace(cm.read_text(), 'src/owner_field.mm src/patch_live.mm)',
                                  'src/owner_field.mm src/radeon_prefix_host.cpp)'),
                          'src/owner_field.mm src/patch_live.mm PROPERTIES','src/owner_field.mm PROPERTIES'))
    configure=['cmake','-S','source','-B','build','-DCMAKE_BUILD_TYPE=Release','-DKR_BUILD_TESTS=OFF',
               '-DKR_NATIVE_GPU=ON','-DKR_GPU_ENGINES=metal','-DHR_OWNER_FIELD=ON','-DHR_OWNER_METAL=ON',
               '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON']
    commands=[configure,['cmake','--build','build','--target','hyperroute','--parallel','10'],
              ['clang++','-std=c++17','-O3','-ffp-contract=off','-dynamiclib','source/src/portable_prefix.cpp',
               '-o','build/seed_abi_portable.dylib']]
    (q/'build-commands.json').write_text(json.dumps(commands,indent=2))
    with (q/'build.log').open('x') as log:
        for cmd in commands:
            subprocess.run(cmd,cwd=q,stdout=log,stderr=subprocess.STDOUT,check=True)
    (q/'source-pins.json').write_text(json.dumps(tree(q/'source'),indent=2))
    (q/'image-pins.json').write_text(json.dumps({n:digest(q/'build'/n) for n in
        ('hyperroute','hr_gpu_metal.so','seed_abi_portable.dylib')},indent=2))

if __name__ == '__main__':
    build(Path(sys.argv[1]).resolve())
