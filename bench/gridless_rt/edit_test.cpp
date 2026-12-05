// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.hpp"
#include <filesystem>
#include <iostream>
#include <stdexcept>

// Replace one static obstacle. Invalidate its old result and send the new
// primitive to CPU refinement for every query. The GPU index stays resident
// logically across this edit. Exercise changes in both directions.
int main(int argc, char** argv) {
    try {
        if (argc != 4) throw std::runtime_error("usage: edit_test MODE FIXTURE SHADER_DIR");
        auto s = load_scene(argv[2]);
        const std::string mode = argv[1];
        const auto before = oracle_masks(s);
        auto candidates = mode == "cpu" ? cpu_masks(s) :
            gpu_run(mode == "rt", s.boxes, s.nodes, s.rays,
                    (std::filesystem::path(argv[3]) / (mode + ".spv")).string()).masks;
        if (refine(s, candidates) != before) throw std::runtime_error("original scene differs");
        const size_t stride = (s.boxes.size() + 31) / 32;
        size_t clear_query = 0;
        while (clear_query < s.queries.size() && (before[clear_query * stride] & 1u)) ++clear_query;
        if (clear_query == s.queries.size()) throw std::runtime_error("fixture lacks a clear query");
        s.obstacles[0] = s.queries[clear_query];
        for (size_t q = 0; q < s.queries.size(); ++q) candidates[q * stride] |= 1u;
        const auto after = refine(s, candidates);
        if (after != oracle_masks(s)) throw std::runtime_error("edited scene differs");
        bool removed = false, inserted = false;
        for (size_t q = 0; q < s.queries.size(); ++q) {
            auto i = q * stride;
            removed |= (before[i] & ~after[i] & 1u) != 0;
            inserted |= (after[i] & ~before[i] & 1u) != 0;
        }
        if (!removed || !inserted) throw std::runtime_error("fixture failed to exercise both edits");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
