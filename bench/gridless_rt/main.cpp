// SPDX-License-Identifier: AGPL-3.0-or-later
#include "api.hpp"
#include "scene.hpp"

#include <bit>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using Clock = std::chrono::steady_clock;
using Millis = std::chrono::duration<double, std::milli>;

int main(int argc, char** argv) {
    try {
        if (argc != 4) throw std::runtime_error("usage: gridless_rt cpu|compute|rt FILE SHADER_DIRECTORY");
        const std::string mode = argv[1];
        if (mode != "cpu" && mode != "compute" && mode != "rt")
            throw std::runtime_error("unknown backend " + mode);
        const auto scene = load_scene(argv[2]);
        const auto start = Clock::now();
        GpuResult result{};
        if (mode == "cpu") {
            result.device = "CPU (one thread)";
            result.masks = cpu_masks(scene);
            result.query_ms = Millis(Clock::now() - start).count();
        } else {
            auto shader = std::filesystem::path(argv[3]) / (mode + ".spv");
            result = gpu_run(mode == "rt", scene.boxes, scene.nodes, scene.rays, shader.string());
        }
        const auto refine_start = Clock::now();
        const auto hits = refine(scene, result.masks);
        const auto finish = Clock::now();
        const auto expected = oracle_masks(scene); // Outside the backend timing.
        if (expected.size() != hits.size() || expected.size() != result.masks.size())
            throw std::runtime_error("incompatible mask lengths");
        uint64_t candidates = 0, blockers = 0, missed = 0, differences = 0;
        for (size_t i = 0; i < hits.size(); ++i) {
            candidates += std::popcount(result.masks[i]);
            blockers += std::popcount(expected[i]);
            missed += std::popcount(expected[i] & ~result.masks[i]);
            differences += std::popcount(expected[i] ^ hits[i]);
        }
        // The compute backend consumes the same host-built BVH as the CPU.
        const double host_build_ms = mode == "rt" ? 0.0 : scene.bvh_build_ms;
        std::cout << std::fixed << std::setprecision(6)
                  << "{\"mode\":" << std::quoted(mode) << ",\"device\":" << std::quoted(result.device)
                  << ",\"obstacles\":" << scene.boxes.size() << ",\"probes\":" << scene.rays.size()
                  << ",\"candidates\":" << candidates << ",\"blockers\":" << blockers
                  << ",\"missed_blockers\":" << missed << ",\"refined_differences\":" << differences
                  << ",\"setup_ms\":" << host_build_ms + result.setup_ms << ",\"query_ms\":" << result.query_ms
                  << ",\"refine_ms\":" << Millis(finish - refine_start).count()
                  << ",\"cold_ms\":" << host_build_ms + Millis(finish - start).count() << "}\n";
        return (missed || differences) ? 2 : 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
