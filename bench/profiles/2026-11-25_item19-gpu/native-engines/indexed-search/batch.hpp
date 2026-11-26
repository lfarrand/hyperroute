// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../../forward-batches/window.hpp"
#include "layout.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <ostream>
#include <string>

namespace indexed_search {
using U = std::uint32_t;
constexpr U missing = ~U{0};

static_assert(sizeof(Window) == 456 && sizeof(Cell) == 20 && sizeof(Node) == 24 && sizeof(Result) == 24);

struct Batch {
    std::vector<Job> jobs;
    std::vector<Window> windows;
    std::vector<Cell> cells;
    U heap_keys{}, trace_keys{};

    void add(const char* file) {
        Job j = load(file);
        if (j.layers != 4 || j.w <= 0 || j.h <= 0 || std::uint64_t(j.w) * j.h * 4 > 1'000'000)
            throw std::runtime_error("requires a bounded, four-layer capture");
        Window w{};
        w.width = j.w;
        w.height = j.h;
        w.count = w.width * w.height * 4;
        w.trace_cap = std::max(65536u, 4 * w.count);  // independent of oracle length
        U heap_capacity = ((w.width + 31) & ~31u) * w.height * 4;
#ifdef HR_INDEXED_LAZY_STATE
        heap_capacity += 32 * visited_words_per_lane(w.width, 4 * w.height);
#endif
        if (cells.size() > missing - w.count || heap_keys > missing - heap_capacity || trace_keys > missing - w.trace_cap)
            throw std::length_error("capture batch exceeds 32-bit offsets");
        w.base = static_cast<U>(cells.size());
        w.heap_base = heap_keys;
        w.trace_base = trace_keys;
        heap_keys += heap_capacity;
        trace_keys += w.trace_cap;
        w.steps = j.steps;
        w.near_squared = j.near;
        w.via = j.via;
        std::transform(j.bend.begin(), j.bend.end(), w.bends, [](U n){return std::bit_cast<float>(n);});
        std::transform(j.step.begin(), j.step.end(), w.step, [](U n){return std::bit_cast<float>(n);});
        const U stride = j.weighted ? 4 : 2;
        for (U n = 0; n < w.count; ++n) {
            const U* raw = j.graph.data() + n * stride;
            Cell c{raw[0], std::bit_cast<float>(raw[1]), 1, 1, missing};
            if (j.weighted) {
                c.track_cost = std::bit_cast<float>(raw[2]);
                c.via_cost = std::bit_cast<float>(raw[3]);
            }
            cells.push_back(c);
        }
        for (std::size_t k = 0; k < j.seeds.size(); k += j.weighted ? 2 : 1) {
            if (j.seeds[k] >= w.count) throw std::runtime_error("invalid source");
            cells[w.base + j.seeds[k]].seed_bits = j.weighted ? j.seeds[k + 1] : 0;
        }
        windows.push_back(w);
        jobs.push_back(std::move(j));
    }

    void check_result(std::size_t i, const Result& r, const U* path) const {
        const auto& j = jobs[i];
        if (r.status || r.taken != j.expected || r.fingerprint != j.trace || r.edge != j.edge || r.path_size != j.path.size()
            || !std::equal(j.path.rbegin(), j.path.rend(), path))
            throw std::runtime_error("GPU expansion count, edge or path differs at window " + std::to_string(i));
    }

    void check(std::ostream& trace, const Result* results, const U* paths, const std::uint64_t* keys, bool packed = false) const {
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            const auto& j = jobs[i];
            const auto& w = windows[i];
            const auto& r = results[i];
            check_result(i, r, paths + (packed ? r.packed_offset : w.base));
            trace << "window\n";
            U hash = 2166136261u;
            for (U k = 0; k < r.taken; ++k) {
                const auto key = keys[w.trace_base + k];
                hash = ((hash ^ U(key)) * 16777619u ^ (U(key >> 32) ^ 0x80000000u)) * 16777619u;
                trace << "pop " << key << '\n';
            }
            if (hash != j.trace) throw std::runtime_error("GPU priority trace differs at window " + std::to_string(i));
            trace << "end\n";
        }
    }
};
}
