# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add a Metal-only diagnostic for cache-preserving coarse via rejections to a private source tree."""
import argparse
from pathlib import Path

from scan_opportunity import replace


def edit(path, old, new):
    path.write_text(replace(path.read_text(), old, new))


def integrate(root, release=False):
    src = root/'src'
    here = Path(__file__).parent
    template = (here/'via_signature_dispatch.mm.in').read_text()
    host = replace(template, '@VIA_SIGNATURE_SOURCE@', (here/'via_signature.metal').read_text())
    (src/'via_signature.mm').write_text(host)
    header = src/'router_internal.hpp'
    mark = '    std::vector<int32_t> owner_field;'
    edit(header, mark, mark+'\n    std::vector<uint32_t> coarse_owner_bits;')
    grid = src/'router_grid.cpp'
    mark = 'namespace kr::grid_router {'
    edit(grid, mark, mark+'\nstd::vector<uint32_t> metal_via_signatures(const int32_t*, int, int);')
    mark = '        vc.owner_field = via_owners::build(layer_owner, centres, offsets, nx_, ny_);'
    gpu_build = 'vc.coarse_owner_bits = metal_via_signatures(vc.owner_field.data(), nx_, ny_);'
    if release:
        edit(grid, '#include <cstdio>', '#include <cstdio>\n#include <cstdlib>\n#include <cstring>')
        edit(grid, mark, mark+'''
        const auto* signature_engine = std::getenv("HR_GPU_ENGINE");
        if (signature_engine && std::strcmp(signature_engine, "metal") == 0) {
            ''' + gpu_build + '''
        } else {
            const unsigned sx = (nx_ + 3u) / 4;
            vc.coarse_owner_bits.assign(static_cast<std::size_t>(sx)*((ny_ + 3u)/4), 0);
            for (int y = 0; y < ny_; ++y) for (int x = 0; x < nx_; ++x) {
                auto& bits = vc.coarse_owner_bits[static_cast<std::size_t>(y/4)*sx + x/4];
                const auto owner = vc.owner_field[static_cast<std::size_t>(y)*nx_+x];
                if (owner == kFree) bits = ~0u;
                else if (owner >= 0) bits |= 1u << (owner & 31);
            }
        }''')
    else:
        edit(grid, mark, mark+'\n        '+gpu_build)
    with (root/'CMakeLists.txt').open('a') as f:
        f.write('\ntarget_sources(kr_core PRIVATE src/via_signature.mm)\n'
                'set_source_files_properties(src/via_signature.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")\n')
    search = src/'router_search.cpp'
    text = search.read_text()
    a = text.index('    auto eval_via =')
    b = text.index('    long long hexp =', a)
    body = text[a:b]
    marker = '        float best = detail::kHeurInf;'
    body = replace(body, marker, '''        const auto square = static_cast<std::size_t>(Y)*hsx_+X;
        const auto bits = via_classes_[p.via_class].coarse_owner_bits[square];
        const bool excluded = (bits & (1u << (u_net & 31))) == 0;
        bool safe_skip = excluded;
        if (excluded) {
            ++signature_hits;
            // A skipped scan must leave the same via-cache entries and counters.
            // These two unconditional rejections precede every original via_check.
            for (int yy = fy0; yy <= fy1 && safe_skip; ++yy) {
                for (int xx = fx0; xx <= fx1; ++xx) {
                    const auto c = static_cast<std::size_t>(yy)*nx_+xx;
                    if (!no_via_[c] && !cx.sites[c].own && cx.sites[c].seen != cx.search_gen) {
                        safe_skip = false;
                        break;
                    }
                }
            }
        }
        const auto before = cx.via_checks;
''' + marker)
    if release:
        body = replace(body, '            ++signature_hits;\n', '')
        body = replace(body, '        const auto before = cx.via_checks;', '        if (safe_skip) return detail::kHeurInf;')
        search.write_text(text[:a] + body + text[b:])
        return
    body = replace(body, 'if (best <= vc_f) return vc_f;',
                   '''if (best <= vc_f) {
                        if (excluded) throw std::runtime_error("via signature hid minimum");
                        return vc_f;
                    }''')
    body = replace(body, '        return best;', '''        if (excluded && best != detail::kHeurInf)
            throw std::runtime_error("via signature hid a finite price");
        if (safe_skip) {
            if (cx.via_checks != before) throw std::runtime_error("via signature hid a cache write");
            ++safe_scans;
            safe_cells += (fx1-fx0+1)*(fy1-fy0+1);
        }
        return best;''')
    text = text[:a] + '    long long signature_hits = 0, safe_scans = 0, safe_cells = 0;\n' + body + text[b:]
    marker = 'kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
    search.write_text(replace(text, marker, marker+r'''
    std::fprintf(stderr, "via_signature %lld %lld %lld\n", signature_hits, safe_scans, safe_cells);'''))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--release', action='store_true')
    args = parser.parse_args()
    integrate(args.source, args.release)
