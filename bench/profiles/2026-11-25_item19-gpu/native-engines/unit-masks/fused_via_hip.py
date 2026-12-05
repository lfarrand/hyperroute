# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare an isolated Windows owner-field router with fused HIP fields and exact cache updates."""
from pathlib import Path
import argparse
import shutil

from integrate_via_signature import integrate, edit
from via_signature_writes import instrument
from fused_via import fuse_grid
from scan_opportunity import replace


def prepare(root, audit):
    integrate(root, release=True)
    instrument(root, audit)
    fuse_grid(root)
    src = root/'src'
    here = Path(__file__).parent
    (src/'via_signature.mm').unlink()  # Generated for Metal in the private copy only.
    shutil.copyfile(here/'fused_via_win.cpp', src/'fused_via_win.cpp')
    edit(root/'CMakeLists.txt', 'target_sources(kr_core PRIVATE src/via_signature.mm)\n'
         'set_source_files_properties(src/via_signature.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")',
         'target_sources(kr_core PRIVATE src/fused_via_win.cpp)')
    grid = src/'router_grid.cpp'
    edit(grid, 'std::strcmp(signature_engine, "metal")', 'std::strcmp(signature_engine, "hip")')
    if audit:
        mark = '        p.via_class = static_cast<int>(via_classes_.size());'
        edit(grid, mark, '''        {
            const unsigned sx = (nx_ + 3u)/4;
            std::vector<uint32_t> expected(vc.coarse_owner_bits.size(), 0);
            for (int yy = 0; yy < ny_; ++yy) for (int xx = 0; xx < nx_; ++xx) {
                const auto c = static_cast<std::size_t>(yy)*nx_+xx;
                auto owner = via_owners::scalar_site(layer_owner, centres[c], offsets, xx, yy, nx_, ny_);
                if (vc.owner_field[c] != owner) throw std::runtime_error("fused HIP owner differs");
                auto& bits = expected[static_cast<std::size_t>(yy/4)*sx+xx/4];
                if (owner == kFree) bits = ~0u;
                else if (owner >= 0) bits |= 1u << (owner & 31);
            }
            if (expected != vc.coarse_owner_bits) throw std::runtime_error("fused HIP signature differs");
            std::fprintf(stderr, "fused_check %zu %zu\\n", vc.owner_field.size(), expected.size());
        }
''' + mark)
    # Reuse the qualified HIP memory management and upload paths, preserving the pinned pricing DLL.
    host = (src/'owner_field.hip').read_text()
    begin = host.index('__global__ void static_owners')
    end = host.index('namespace {', begin)
    host = host[:begin] + (here/'fused_via_kernel.hip').read_text() + '\n' +host[end:]
    host = replace(host, '#include <cstdint>', '#include <cstdint>\n#include <cstring>')
    host = replace(host, 'int hr_build_hip_owners(', 'int hr_fused_via(')
    host = replace(host, 'int32_t* output, uint32_t nx', 'int32_t* output, uint32_t* words, uint32_t nx')
    host = replace(host, '        if (ordinal < 0 ||', '''        if (next.integrated || std::strncmp(next.gcnArchName, "gfx1201", 7) != 0) continue;
        if (ordinal < 0 ||''')
    host = replace(host, '    Buffer base, masks, shape, answer;', '''    const unsigned sx = (nx+3)/4;
    const size_t squares = size_t(sx)*((ny+3)/4);
    Buffer base, masks, shape, answer, signatures;
    status = hipMalloc(&signatures.data, squares*sizeof(uint32_t));
    if (status != hipSuccess) return status;''')
    host = replace(host, '    status = hipMalloc(&shape.data, disk_bytes);',
                   '    status = hipMalloc(&shape.data, offsets ? disk_bytes : sizeof(int2));')
    host = replace(host, '    status = hipMemcpy(shape.data, disk, disk_bytes, hipMemcpyHostToDevice);',
                   '    if (offsets) status = hipMemcpy(shape.data, disk, disk_bytes, hipMemcpyHostToDevice);')
    host = replace(host, '    static_owners<<<unsigned((cells + 255) / 256), 256>>>(',
                   '    fused_owners<<<unsigned((squares + 15) / 16), 256>>>(')
    host = replace(host, 'static_cast<int32_t*>(answer.data), nx, ny, offsets);',
                   'static_cast<int32_t*>(answer.data), static_cast<uint32_t*>(signatures.data), nx, ny, offsets, sx, squares);')
    mark = '    return hipMemcpy(output, answer.data, bytes, hipMemcpyDeviceToHost);'
    host = replace(host, mark, '''    status = hipMemcpy(words, signatures.data, squares*sizeof(uint32_t), hipMemcpyDeviceToHost);
    if (status != hipSuccess) return status;
''' + mark)
    (src/'fused_via.hip').write_text(host)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('root', type=Path)
    p.add_argument('--audit', action='store_true')
    args = p.parse_args()
    prepare(args.root,args.audit)
