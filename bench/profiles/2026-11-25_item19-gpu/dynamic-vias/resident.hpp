// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "persistent.hpp"
#include <array>

namespace dyn_via {
// Two padded board rasters and a variable-length batch share one mapped storage buffer.
// Only a completed fence permits writing the next batch or its dirty input tiles.
class ResidentMaps {
    static constexpr int side = 16;
    int width, height, columns, rows, padding;
    size_t stride, plane;
    std::array<std::vector<long long>, 2> copied;
public:
    uint64_t words_written{}, tiles_written{};

    ResidentMaps(int w, int h, int radius)
        : width(w), height(h), columns((w+side-1)/side), rows((h+side-1)/side), padding(radius),
          stride(size_t(columns)*side + 2*size_t(radius)),
          plane(stride*(size_t(rows)*side + 2*size_t(radius))) {}

    template<class Offsets>
    void submit(PersistentKernel& kernel, bool hard, int radius, const Offsets& disk,
                const std::vector<int>& ids, const std::vector<long long>& revisions, const uint16_t* map) {
        const size_t metadata = 2*plane;
        const size_t output = metadata + ids.size() + disk.size();
        bool grew = false;
        auto* data = kernel.prepare(metadata + 96 + disk.size() + 96*side*side, grew);
        if (grew) {
            std::fill_n(data, metadata, 0u);
            words_written += metadata;
            for (auto& versions : copied) versions.assign(revisions.size(), -2);
        }
        auto& versions = copied[hard];
        // Reuse the raster between different via classes that read the same occupancy plane.
        const size_t origin = (hard ? plane : 0) + size_t(padding)*stride + padding;
        const int reach = (radius+side-1)/side;
        for (size_t k = 0; k < ids.size(); ++k) {
            const int tx = ids[k]%columns, ty = ids[k]/columns;
            data[metadata+k] = static_cast<uint32_t>(origin + size_t(ty*side)*stride + tx*side);
            for (int by = std::max(0,ty-reach); by <= std::min(rows-1,ty+reach); ++by)
                for (int bx = std::max(0,tx-reach); bx <= std::min(columns-1,tx+reach); ++bx) {
                    const int tile = by*columns+bx;
                    if (versions[tile] == revisions[tile]) continue;
                    const int x = bx*side, y = by*side;
                    const int n = std::min(width-x,side), m = std::min(height-y,side);
                    for (int dy = 0; dy < m; ++dy) {
                        auto* dst = data + origin + size_t(y+dy)*stride + x;
                        const auto* src = map + size_t(y+dy)*width + x;
                        if (hard) std::transform(src,src+n,dst,[](uint16_t v){ return uint32_t(v!=0); });
                        else std::copy_n(src,n,dst);
                    }
                    versions[tile] = revisions[tile];
                    words_written += static_cast<size_t>(n)*m;
                    ++tiles_written;
                }
        }
        for (size_t k = 0; k < disk.size(); ++k)
            data[metadata+ids.size()+k] = static_cast<uint32_t>(disk[k].dy*static_cast<int64_t>(stride)+disk[k].dx);
        words_written += ids.size()+disk.size();
        via_probe::Shape shape{static_cast<uint32_t>(stride), static_cast<uint32_t>(metadata),
                               static_cast<uint32_t>(ids.size()), static_cast<uint32_t>(disk.size()), side, 0};
        kernel.dispatch(shape, output, ids.size()*side*side);
    }
};
} // namespace dyn_via
