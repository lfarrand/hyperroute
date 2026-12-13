# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use one device dispatch to create both the immutable owner field and its square summaries."""
import argparse
from pathlib import Path

from scan_opportunity import replace


def fuse_grid(root):
    src = root/'src'
    path = src/'router_grid.cpp'
    grid = path.read_text()
    mark = 'std::vector<uint32_t> metal_via_signatures(const int32_t*, int, int);'
    namespace = 'namespace kr::grid_router {'
    grid = replace(grid, namespace+'\n'+mark, '''namespace kr::via_owners {
std::vector<int32_t> build_fused(const std::vector<int32_t>&, const std::vector<int32_t>&,
                                 const std::vector<Offset>&, int, int, std::vector<uint32_t>&);
}
''' + namespace)
    original = '        vc.owner_field = via_owners::build(layer_owner, centres, offsets, nx_, ny_);'
    grid = replace(grid, original+'\n', '')
    grid = replace(grid, '            vc.coarse_owner_bits = metal_via_signatures(vc.owner_field.data(), nx_, ny_);',
                   '''            vc.owner_field = via_owners::build_fused(layer_owner, centres, offsets, nx_, ny_,
                                                     vc.coarse_owner_bits);''')
    grid = replace(grid, '            const unsigned sx = (nx_ + 3u) / 4;', '    '+original+'\n            const unsigned sx = (nx_ + 3u) / 4;')
    path.write_text(grid)



def fuse(root):
    fuse_grid(root)
    src = root/'src'
    # Keep the existing Metal pipeline lifetime, checks and owner buffer ABI.
    host = (src/'owner_field.mm').read_text()
    a = host.index('@R"(') + 4
    b = host.index(')";', a)
    host = host[:a] + Path(__file__).with_name('fused_via.metal').read_text() + host[b:]
    host = replace(host, 'build_metal(', 'build_fused(')
    host = replace(host, 'int nx, int ny) {', 'int nx, int ny, std::vector<uint32_t>& signatures) {')
    host = replace(host, '    if (disk.empty()) return centres;', '''    const uint32_t sx = (uint32_t(nx)+3)/4;
    const size_t squares = size_t(sx)*((uint32_t(ny)+3)/4);
    if (squares > UINT32_MAX / 16u) throw std::length_error("fused dispatch exceeds lane indexing");
    signatures.resize(squares);
    if (squares == 0) return centres;''')
    host = replace(host, '        auto diskBuf = [engine.device newBufferWithBytes:disk.data() length:disk.size()*sizeof(Offset) options:options];', '''        const Offset dummy{};
        auto diskBuf = [engine.device newBufferWithBytes:disk.empty() ? &dummy : disk.data()
                               length:disk.empty() ? sizeof(dummy) : disk.size()*sizeof(Offset) options:options];''')
    host = replace(host, '        auto cmd =', '''        auto words = [engine.device newBufferWithLength:squares*sizeof(uint32_t) options:options];
        auto cmd =''')
    host = replace(host, '!output || !enc', '!output || !words || !enc || engine.pipeline.threadExecutionWidth % 16')
    host = replace(host, 'uint32_t(disk.size()), 0', 'uint32_t(disk.size()), sx')
    host = replace(host, '        [enc dispatchThreads:MTLSizeMake(centres.size(), 1, 1)', '''        [enc setBuffer:words offset:0 atIndex:5];
        [enc dispatchThreads:MTLSizeMake(squares*16, 1, 1)''')
    host = replace(host, '        return result;', '''        std::memcpy(signatures.data(), words.contents, squares*sizeof(uint32_t));
        return result;''')
    (src/'via_signature.mm').write_text(host)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    fuse(p.parse_args().source)
