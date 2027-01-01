// SPDX-License-Identifier: AGPL-3.0-or-later
// Item 830. Standalone Apple timing screen. One process per arm.
#include "kr/input_sha256.hpp"
#include "kr/metal4_timeline_bvh_refit.hpp"

#include <pthread/qos.h>

#include <chrono>
#include <iostream>
#include <string_view>
#include <utility>

using namespace kr::cq;

int main(int argc, char** argv) {
    if (argc != 2)
        return 2;
    const std::string_view arm = argv[1];
    if (arm != "A" && arm != "B" && arm != "F")
        return 2;
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) ||
        qos_class_self() != QOS_CLASS_USER_INTERACTIVE)
        return 3;

    const bool batched = arm != "A";
    const auto path = arm == "B" ? Timeline::metal4 : Timeline::fenced;
    Scene boxes;
    for (int i = 0; i < 4096; ++i) {
        const int x = 10 * (i % 64), y = 10 * (i / 64);
        boxes.push_back({x, y, x + 10, y + 10, 0});
    }
    std::array<std::vector<Candidate>, 32> data;
    std::vector<Wave> waves;
    for (auto& row : data) {
        for (unsigned j = 0; j < 8193; ++j) {
            const auto i = (j + static_cast<unsigned>(waves.size())) % 4096;
            row.push_back({i, (i + 1 + (j % 3) * 64) % 4096, j % 5});
        }
        waves.push_back({boxes, row});
    }
    Tile weights;
    for (int i = 0; i < 256; ++i)
        weights[i] = (i % 13 - 6) / 16.0f;
    auto run = [&] {
        if (batched)
            return score_waves(waves, weights, path);
        BatchResult all{path, false, {}};
        for (const auto& w : waves) {
            auto part = score_waves({&w, 1}, weights, path);
            if (part.used != path)
                return BatchResult{};
            all.waves.push_back(std::move(part.waves.front()));
        }
        return all;
    };

    const auto reference = score_waves(waves, weights, Timeline::cpu);
    if (run().used != path)
        return 4;
    const auto start = std::chrono::steady_clock::now();
    const auto result = run();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (result.used != path || result.waves.size() != waves.size())
        return 5;
    std::string bytes;
    for (std::size_t i = 0; i < waves.size(); ++i) {
        const auto& actual = result.waves[i];
        const auto& expected = reference.waves[i];
        if (actual.cells != expected.cells || actual.edges != expected.edges || actual.scores != expected.scores)
            return 6;
        bytes.append(reinterpret_cast<const char*>(actual.cells.data()), actual.cells.size() * sizeof(std::uint32_t));
        bytes.append(reinterpret_cast<const char*>(actual.edges.data()), actual.edges.size() * sizeof(Edge));
        bytes.append(reinterpret_cast<const char*>(actual.scores.data()), sizeof(Tile));
    }
    std::cout << argv[1] << ' ' << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()
              << ' ' << kr::input_sha256(bytes) << '\n';
}
