// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_cma.hpp"

#include <algorithm>
#include <bit>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

PecSurface chassis(bool slot = false, int nx = 8, int ny = 4) {
    PecSurface s;
    for (int y = 0; y <= ny; ++y)
        for (int x = 0; x <= nx; ++x)
            s.vertices_m.push_back({.1 * x / nx, .04 * y / ny, 0});
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            if (slot && x == nx / 2 && y > 0 && y < ny - 1) continue;
            std::size_t a = y * (nx + 1) + x, b = a + nx + 1;
            s.triangles.push_back({a, a + 1, b + 1});
            s.triangles.push_back({a, b + 1, b});
        }
    return s;
}

// Compare all numerical results bit for bit. Include the signs of zeros.
std::vector<std::uint64_t> bits(const std::vector<CmaSample>& sweep) {
    std::vector<std::uint64_t> data;
    auto add = [&](double x) { data.push_back(std::bit_cast<std::uint64_t>(x)); };
    for (const auto& s : sweep) {
        add(s.frequency_hz);
        add(s.min_resistance_eigenvalue);
        add(s.diagonal_loading);
        for (auto [i, j] : s.edges)
            data.insert(data.end(), {i, j});
        for (const auto& m : s.modes) {
            add(m.lambda);
            add(m.significance);
            add(m.angle_deg);
            add(m.correlation);
            add(m.relative_residual);
            data.push_back(m.ambiguous);
            for (double x : m.current)
                add(x);
            for (auto point : m.centroid_current_a_m)
                for (double x : point)
                    add(x);
            for (auto z : m.feed_mwc) {
                add(z.real());
                add(z.imag());
            }
            data.insert(data.end(), m.feed_rank.begin(), m.feed_rank.end());
        }
    }
    return data;
}

TEST_CASE("CMA checks radiation before loading and reports the original residual", "[item930]") {
    const std::vector<double> x{1, 0, 0, 2};
    CHECK_THROWS_AS(characteristic_modes({1, 0, 0, -1e-5}, x, 2, .5), std::invalid_argument);
    CHECK_THROWS_AS(characteristic_modes({1, 0, 0, -1e-16}, x, 2, 0), std::invalid_argument);
    CHECK_THROWS_AS(characteristic_modes({0}, {1}, 1), std::invalid_argument);
    CHECK_THROWS_AS(characteristic_modes({std::numeric_limits<double>::infinity()}, {1}, 1),
                    std::invalid_argument);
    auto m = characteristic_modes({1, 0, 0, -1e-16}, x, 2, 1e-6);
    CHECK(m.min_resistance_eigenvalue == -1e-16);
    CHECK(m.diagonal_loading > 1e-6);
    CHECK(m.modes[0].relative_residual > 0);
    CHECK(m.modes[0].relative_residual < 1e-6);
    CHECK(m.modes[1].relative_residual > 9e-7);
    CHECK(characteristic_modes({1}, {0}, 1).modes.front().relative_residual == 0);
}

TEST_CASE("CMA tracks a single reported mode past the new strongest mode", "[item930]") {
    auto p = chassis();
    std::vector<double> hz;
    for (int i = 5; i <= 30; ++i)
        hz.push_back(i * 1e8);
    auto sweep = sweep_cma(p, hz, 1);
    REQUIRE(sweep.size() == hz.size());
    for (const auto& sample : sweep) {
        const auto& mode = sample.modes.front();
        CHECK_FALSE(mode.ambiguous);
        CHECK(mode.correlation > .98);
        CHECK(mode.relative_residual < 1e-7);
        CHECK(mode.centroid_current_a_m.size() == p.triangles.size());
    }
    CHECK(sweep[8].modes.front().significance > .99);
    auto strongest = sweep_cma(p, {hz.back()}, 1).front().modes.front();
    CHECK(strongest.significance > sweep.back().modes.front().significance + .05);

    auto small = chassis(false, 4, 2);
    auto run = [&] { return sweep_cma(small, {.5e9, 3e9, 3.001e9}, 6); };
    auto coarse = run();
    CHECK(coarse[1].modes[4].correlation < .7);
    CHECK(coarse[1].modes[4].ambiguous);
    CHECK(coarse[2].modes[4].correlation > .99);
    CHECK(coarse[2].modes[4].ambiguous);
    for (const auto& mode : coarse.front().modes) {
        auto pivot = std::max_element(mode.current.begin(), mode.current.end(),
                                      [](double a, double b) { return std::abs(a) < std::abs(b); });
        CHECK(*pivot > 0);
    }
    CHECK(bits(coarse) == bits(run()));
}

TEST_CASE("A slot lowers the chassis resonance and increases peak feed coupling", "[item930]") {
    auto plain = sweep_cma(chassis(), {1.3e9, 1.34e9}, 1);
    auto slot = sweep_cma(chassis(true), {1.26e9, 1.3e9}, 1);
    for (const auto* sweep : {&plain, &slot}) {
        CHECK(sweep->front().modes.front().lambda < 0);
        CHECK(sweep->back().modes.front().lambda > 0);
        const auto& s = sweep->back();
        const auto& m = s.modes.front();
        REQUIRE(m.feed_rank.size() == s.edges.size());
        auto indices = m.feed_rank;
        std::sort(indices.begin(), indices.end());
        for (std::size_t i = 0; i < indices.size(); ++i)
            REQUIRE(indices[i] == i);
        CHECK(std::is_sorted(m.feed_rank.begin(), m.feed_rank.end(), [&](auto i, auto j) {
            return std::abs(m.feed_mwc[i]) > std::abs(m.feed_mwc[j]);
        }));
        CHECK(std::abs(m.feed_mwc[m.feed_rank.front()]) > 5 * std::abs(m.feed_mwc[m.feed_rank.back()]));
    }
    auto peak = [](const CmaSample& s) {
        const auto& mode = s.modes.front();
        return std::abs(mode.feed_mwc[mode.feed_rank.front()]);
    };
    // Compare both sheets at the same frequency.
    CHECK(peak(slot.back()) > 1.4 * peak(plain.front()));
}

TEST_CASE("The common current of two close PEC sheets approaches the single sheet limit", "[item930]") {
    auto p = chassis(false, 1, 1);
    double single = sweep_cma(p, {1e9}, 1).front().modes.front().lambda;
    for (auto point : chassis(false, 1, 1).vertices_m) {
        point[2] = 1e-6;
        p.vertices_m.push_back(point);
    }
    p.triangles.insert(p.triangles.end(), {{4, 5, 7}, {4, 7, 6}});
    auto pair = sweep_cma(p, {1e9}, 1);
    CHECK(std::abs(pair.front().modes.front().lambda / single - 1) < .001);
}

TEST_CASE("Both native PEC paths refuse dielectric stacks and large meshes", "[item930]") {
    auto p = chassis();
    p.finite_dielectric_stack = true;
    CHECK_THROWS_AS(sweep_cma(p, {1e9}, 1), std::invalid_argument);
    CHECK_THROWS_AS(pec_scattering_m2(p, 1e9), std::invalid_argument);
    auto large = chassis(false, 33, 33);
    CHECK_THROWS_AS(sweep_cma(large, {1e9}, 1), std::invalid_argument);
    CHECK_THROWS_AS(pec_scattering_m2(large, 1e9), std::invalid_argument);
}
}  // namespace
