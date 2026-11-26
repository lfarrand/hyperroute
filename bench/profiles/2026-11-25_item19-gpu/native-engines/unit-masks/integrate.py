# SPDX-License-Identifier: AGPL-3.0-or-later
"""Integrate static block masks with the live hard-occupancy map in a private owner-field router."""
import argparse
from pathlib import Path
import shutil

from scan_opportunity import replace


def prepare(root, audit):
    src = root / 'src'
    shutil.copyfile(Path(__file__).with_name('board_masks.mm'), src/'board_masks.mm')
    shutil.copyfile(Path(__file__).with_name('board_masks_win.cpp'), src/'board_masks_win.cpp')
    config = root/'CMakeLists.txt'
    with config.open('a') as f:
        f.write('''
if(HR_OWNER_METAL)
  target_sources(kr_core PRIVATE src/board_masks.mm)
  set_property(SOURCE src/board_masks.mm APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
  set_property(SOURCE src/router_grid.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_BOARD_MASK_METAL)
elseif(HR_OWNER_HIP AND WIN32)
  target_sources(kr_core PRIVATE src/board_masks_win.cpp)
  set_property(SOURCE src/router_grid.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_BOARD_MASK_HIP)
endif()
''')
    header = src/'router_internal.hpp'
    text = header.read_text()
    mark = '    std::vector<uint8_t> h_stat_kind_;'
    text = replace(text, mark, '    std::vector<uint16_t> blocked_tracks_, occupied_margin_;\n'+mark)
    mark = '        count_m_[i] = now;'
    text = replace(text, mark, mark+'''
        if ((was == 0) != (now == 0)) {
            const auto sq = ((i / layer_cells_) * hsy_ + (y >> 2)) * hsx_ + (x >> 2);
            const uint16_t bit = static_cast<uint16_t>(1u << (4*(y&3) + (x&3)));
            if (now) occupied_margin_[sq] |= bit;
            else occupied_margin_[sq] &= static_cast<uint16_t>(~bit);
        }''')
    header.write_text(text)
    grid = src/'router_grid.cpp'
    text = grid.read_text()
    mark = 'void GridRouter::build_heuristic() {'
    text = replace(text, mark, '''#ifdef HR_BOARD_MASK_METAL
std::vector<uint16_t> metal_track_blocks(const uint32_t*, int, int, int);
#elif defined(HR_BOARD_MASK_HIP)
std::vector<uint16_t> hip_track_blocks(const uint32_t*, int, int, int);
#endif
'''+mark)
    mark = '    h_stat_kind_.assign(ns, 0);'
    text = replace(text, mark, '''    static_assert(kHeurShift == 2);
    occupied_margin_.assign(ns, 0);
    bool from_device = false;
#ifdef HR_BOARD_MASK_METAL
    const char* engine = std::getenv("HR_GPU_ENGINE");
    if (engine && std::strcmp(engine, "metal") == 0) {
        blocked_tracks_ = metal_track_blocks(static_cell_.data(), nx_, ny_, nl_);
        from_device = true;
    }
#elif defined(HR_BOARD_MASK_HIP)
    const char* engine = std::getenv("HR_GPU_ENGINE");
    if (engine && std::strcmp(engine, "hip") == 0) {
        blocked_tracks_ = hip_track_blocks(static_cell_.data(), nx_, ny_, nl_);
        from_device = true;
    }
#endif
    if (!from_device) blocked_tracks_.assign(ns, 0);
'''+mark)
    mark = '                if (sc & kStaticWireBlock) continue;'
    start = text.index('void GridRouter::build_heuristic()')
    grid.write_text('#include <cstdlib>\n#include <cstring>\n'+text[:start]+replace(text[start:], mark, '''
                const auto slot = srow + (x >> 2);
                const uint16_t bit = static_cast<uint16_t>(1u << (4*(y&3)+(x&3)));
                if (!from_device && (sc & kStaticWireBlock)) blocked_tracks_[slot] |= bit;
'''+('''                if (((blocked_tracks_[slot] & bit) != 0) != ((sc & kStaticWireBlock) != 0))
                    throw std::runtime_error("static track mask differs");
''' if audit else '')+mark))
    search = src/'router_search.cpp'
    text = search.read_text()
    a=text.index('    auto eval_sq =')
    b=text.index('    auto eval_via =',a)
    body=text[a:b]
    marker='        float best = detail::kHeurInf;'
    pred='''        bool certified_blocked = false;
        if (single && !p.has_neck) {
            // A terminal can override a static prohibition. Ignore that whole mask
            // whenever a terminal is present. Clipping and extra restrictions can
            // only remove cells, so the whole-square proof is conservative.
            const uint16_t banned = has_term || cx.hterm_sq.empty() ? 0 : blocked_tracks_[si];
            const uint16_t occupied = hard_ ? occupied_margin_[si] : 0;
            certified_blocked = static_cast<uint16_t>(banned | occupied) == 0xffffu;
        }
'''
    if audit:
        pred += '        if (certified_blocked) ++mask_hits;\n'
        body = replace(body, 'if (best <= 1.0f) return 1.0f;', '''if (best <= 1.0f) {
                        if (certified_blocked) throw std::runtime_error("blocked mask hid unit cost");
                        return 1.0f;
                    }''')
        body = replace(body, '        return best;', '''        if (certified_blocked && best != detail::kHeurInf)
            throw std::runtime_error("blocked mask hid finite cost");
        return best;''')
    else:
        pred += '        if (certified_blocked) return detail::kHeurInf;\n'
    body = replace(body, marker,pred+marker)
    text=text[:a]+('    long long mask_hits = 0;\n' if audit else '')+body+text[b:]
    if audit:
        marker='kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
        text=replace(text,marker,marker+r'''
    std::fprintf(stderr, "board_mask_hits %lld\n", mask_hits);''')
    search.write_text(text)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    p.add_argument('--audit', action='store_true')
    args = p.parse_args()
    prepare(args.source,args.audit)
