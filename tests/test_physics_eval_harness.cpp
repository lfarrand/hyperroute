// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/physics_eval_harness.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
using namespace kr::physics;

Benchmark benchmark() {
    Benchmark b;
    b.id = "corner";
    b.source = "Synthetic field";
    b.reference = {{Support::point, 0, "tip", "unit current", Reference::A, 900, 1100, true},
                   {3, 4}, 1000};
    b.observed = b.reference;
    b.tolerance = 0.01;
    const std::string sha(64, 'a');
    b.provenance = {sha, sha, sha, {}, {}};
    b.refinement = Refinement{17, 5, 2};
    return b;
}

TEST_CASE("941 a decreasing mesh delta cannot qualify a singular maximum", "[physics_eval_harness]") {
    auto b = benchmark();
    for (auto support : {Support::point, Support::nodal_max}) {
        b.reference.probe.support = b.observed.probe.support = support;
        const auto score = evaluate(b);
        CHECK_FALSE(score.passed);
        CHECK_FALSE(score.convergence->resolved);
        CHECK(score.diagnostics.front() == "singular_point");
        CHECK(score.raw_error == 0);
    }
    for (auto support : {Support::radius, Support::ring, Support::volume}) {
        b.reference.probe.support = b.observed.probe.support = support;
        b.reference.probe.extent = b.observed.probe.extent = 1e-6;
        CHECK(evaluate(b).passed);
        b.observed.probe.extent *= 2;
        const auto score = evaluate(b);
        CHECK_FALSE(score.passed);
        CHECK_FALSE(score.convergence->resolved);
    }
    b.observed.probe.extent = 0;
    CHECK_THROWS_AS(evaluate(b), std::invalid_argument);
}

TEST_CASE("941 check both pole windows and keep the signed residual", "[physics_eval_harness]") {
    auto b = benchmark();
    b.reference.probe.metallic_corner = false;
    b.observed.probe.high_hz = 1000.01;
    b.observed.sample = {3.5, 3};
    b.resonance = Resonance{1000, 1000.0009, 0.1, 0.001};
    const auto score = evaluate(b);
    CHECK_FALSE(score.passed);
    CHECK(score.residual == std::complex<double>(0.5, -1));
    CHECK(score.raw_error == Catch::Approx(std::sqrt(1.25) / 5));
    CHECK(score.band == 4);
    CHECK(score.linewidth_fraction.value() == Catch::Approx(0.009));
    for (auto reason : {"singular_point", "probe_mismatch", "unresolved_linewidth", "outside_tolerance"})
        CHECK(std::find(score.diagnostics.begin(), score.diagnostics.end(), reason) != score.diagnostics.end());
}
}  // namespace
