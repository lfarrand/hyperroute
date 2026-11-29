// SPDX-License-Identifier: AGPL-3.0-or-later
// Exact per-window dynamic occupancy read-set tracker for negotiation windows.
#pragma once
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

struct NegotiationReadsetGuard {
    bool active = false;
    uint32_t ordinal = 0;
    uint32_t flags = 0;
    int nl = 0, nx = 0, ny = 0, blk_cols = 0, blk_rows = 0;
    bool pres_pos = false;

    static std::ofstream& stream() {
        static std::ofstream out;
        if (!out.is_open()) {
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.open("readset.bin", std::ios::binary);
        }
        return out;
    }
    static std::vector<uint64_t>& masks() {
        static std::vector<uint64_t> m;
        return m;
    }
    static std::vector<uint32_t>& touched() {
        static std::vector<uint32_t> t;
        return t;
    }

    NegotiationReadsetGuard(bool on, uint32_t ord, int nl_, int nx_, int ny_,
                            bool corr_on, bool pres_gt_zero, bool margin_on)
        : active(on), ordinal(ord),
          flags((corr_on ? 1u : 0u) | (pres_gt_zero ? 2u : 0u) | (margin_on ? 4u : 0u)),
          nl(nl_), nx(nx_), ny(ny_), blk_cols((nx_ + 7) / 8), blk_rows((ny_ + 7) / 8),
          pres_pos(pres_gt_zero) {
        if (!active) return;
        if (nl != 4) throw std::logic_error("readset capture requires 4 layers");
        auto& m = masks();
        const std::size_t need = static_cast<std::size_t>(nl) * blk_rows * blk_cols;
        if (m.size() != need) m.assign(need, 0);
        touched().clear();
    }

    inline void mark_cell(int l, int x, int y) {
        if (!active) return;
        const uint32_t tile = static_cast<uint32_t>((l * blk_rows + (y >> 3)) * blk_cols + (x >> 3));
        const uint64_t bit = uint64_t{1} << (((y & 7) << 3) | (x & 7));
        auto& m = masks();
        if (m[tile] == 0) touched().push_back(tile);
        m[tile] |= bit;
    }

    template <class OffsetVec>
    inline void mark_disk(int l, int x, int y, const OffsetVec& disk) {
        if (!active) return;
        for (const auto& o : disk) {
            const int xx = x + o.dx, yy = y + o.dy;
            if (xx >= 0 && xx < nx && yy >= 0 && yy < ny) mark_cell(l, xx, yy);
        }
    }

    template <class ViaClassT>
    inline void mark_via(int x, int y, const ViaClassT& vc) {
        if (!active || !pres_pos) return;
        for (const auto& sp : vc.spans) {
            const int yy = y + sp.dy;
            if (yy < 0 || yy >= ny) continue;
            const int x0 = std::max(0, x + sp.dx0);
            const int x1 = std::min(nx - 1, x + sp.dx1);
            for (int xx = x0; xx <= x1; ++xx) {
                for (int l = 0; l < nl; ++l) mark_cell(l, xx, yy);
            }
        }
    }

    ~NegotiationReadsetGuard() {
        if (!active) return;
        auto& t = touched();
        auto& m = masks();
        std::sort(t.begin(), t.end());
        auto& out = stream();
        uint32_t hdr[3] = {ordinal, flags, static_cast<uint32_t>(t.size())};
        out.write(reinterpret_cast<const char*>(hdr), sizeof(hdr));
        for (uint32_t tile : t) {
            uint64_t bm = m[tile];
            m[tile] = 0;
            out.write(reinterpret_cast<const char*>(&tile), sizeof(tile));
            out.write(reinterpret_cast<const char*>(&bm), sizeof(bm));
        }
        t.clear();
    }
};
