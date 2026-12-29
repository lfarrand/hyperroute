// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

#include "kr/fiber_weave.hpp"

namespace {
using namespace kr;
using Catch::Approx;

// Illustrative widths and dielectric constants, not material specifications.
WeavePly ply1080() {
    return {6.0, 3.0, nominal_weave(GlassStyle::S1080, 210.0, 210.0)};
}

WeavePair parallel_pair(double spacing = 25400.0 / 120.0, double length = 100000.0) {
    return {{{0, 0}, {length, 0}}, {{0, spacing}, {length, spacing}}};
}

WeaveZigzag corridor() {
    WeaveZigzag options{80.0, 110.0, 80.0};
    options.pitch_um = 10000.0;
    return options;
}

TEST_CASE("Weave Dk repeats along both axes and follows the declared origin", "[fiber_weave]") {
    WeavePly ply{6, 3, WeaveFabric{GlassStyle::S2116, {400, 150}, {500, 200}}};
    ply.origin_um = {10, 20};
    FiberWeaveAnalyzer analyzer(ply);
    CHECK(analyzer.dk_at({10, 20}) == 6.0);
    CHECK(analyzer.dk_at({210, 20}) == 4.5);
    CHECK(analyzer.dk_at({10, 170}) == 4.5);
    CHECK(analyzer.dk_at({-290, -230}) == 3.0);
    CHECK(analyzer.dk_at({10, 20}, {200, 150}) == 3.0);
    CHECK(analyzer.dk_at({1510, -780}) == 6.0);
}

TEST_CASE("Weave phase extrema match yarn and resin integrals over whole periods", "[fiber_weave]") {
    // Half-pitch spacing places one leg on warp and the other in a window.
    // Crossing a weft yarn changes both delay densities simultaneously.
    const auto worst = [](GlassStyle style, double fill) {
        auto fabric = nominal_weave(style, 1, 1);
        fabric.warp.width_um = 0.5 * fabric.warp.pitch_um;
        fabric.weft.width_um = fill * fabric.weft.pitch_um;
        const double length = 200 * fabric.weft.pitch_um;
        const auto pair = parallel_pair(0.5 * fabric.warp.pitch_um, length);
        const FiberWeaveAnalyzer analyzer({6, 3, fabric});
        const auto report = analyzer.analyze(pair);
        REQUIRE(report.estimate);
        const double expected = length / 299.792458 *
            ((1 - fill) * (std::sqrt(4.5) - std::sqrt(3.0)) + fill * (std::sqrt(6.0) - std::sqrt(4.5)));
        CHECK(report.estimate->min_skew_ps == Approx(-expected));
        CHECK(report.estimate->max_skew_ps == Approx(expected));
        CHECK(report.estimate->p95_skew_ps == Approx(expected));
        CHECK(report.estimate->worst_skew_ps == Approx(expected));
        CHECK(report.estimate->max_scd21 == Approx(std::abs(std::sin(std::numbers::pi * 0.001 * expected))));
        CHECK(report.material_bound_ps > expected);
        return report.estimate->worst_skew_ps / length;
    };
    // These supplied fill fractions, not the style identifiers, set the ordering.
    const double a = worst(GlassStyle::S106, 0.65);
    const double b = worst(GlassStyle::S1080, 0.40);
    const double c = worst(GlassStyle::S7628, 0.85);
    CHECK(b > a);
    CHECK(a > c);
}

TEST_CASE("Weave registration resonance is differential at half pitch and common at full pitch", "[fiber_weave]") {
    auto ply = ply1080();
    const FiberWeaveAnalyzer analyzer(ply);
    const auto pair = parallel_pair();
    const auto report = analyzer.analyze(pair);
    CHECK(report.estimate->worst_skew_ps > 100.0);
    const auto common = analyzer.analyze(parallel_pair(ply.fabric->warp.pitch_um));
    CHECK(common.estimate->worst_skew_ps < 1e-9);

    auto spread = nominal_weave(GlassStyle::S3313, 1, 1);
    spread.spread = true;
    spread.warp.width_um = spread.warp.pitch_um;
    spread.weft.width_um = 0.95 * spread.weft.pitch_um;
    ply.fabric = spread;
    CHECK(FiberWeaveAnalyzer(ply).analyze(pair).estimate->worst_skew_ps < 1e-9);
    ply.fabric->style = GlassStyle::S1080;
    CHECK(FiberWeaveAnalyzer(ply).analyze(pair).estimate->worst_skew_ps < 1e-9);
}

TEST_CASE("Weave aligned extrema detect windows between uniform phase samples", "[fiber_weave]") {
    const FiberWeaveAnalyzer analyzer({6, 3, WeaveFabric{GlassStyle::S3313, {400, 399}, {500, 500}}});
    const auto pair = parallel_pair(200);
    const auto report = analyzer.analyze(pair, {4});
    CHECK(report.estimate->p95_skew_ps == 0);
    const double expected = 100000 * (std::sqrt(6.0) - std::sqrt(4.5)) / 299.792458;
    CHECK(report.estimate->min_skew_ps == Approx(-expected));
    CHECK(report.estimate->max_skew_ps == Approx(expected));
    CHECK(analyzer.dk_at(pair.p.front(), report.estimate->worst_phase_um) !=
          analyzer.dk_at(pair.n.front(), report.estimate->worst_phase_um));
    const WeavePair vertical{{{0, 0}, {0, 100000}}, {{-200, 0}, {-200, 100000}}};
    const FiberWeaveAnalyzer turned({6, 3, WeaveFabric{GlassStyle::S3313, {500, 500}, {400, 399}}});
    CHECK(turned.analyze(vertical, {4}).estimate->worst_skew_ps == Approx(expected));
}

TEST_CASE("Weave integrals survive segmentation, negative travel, polarity and frame rotation", "[fiber_weave]") {
    auto ply = ply1080();
    const FiberWeaveAnalyzer analyzer(ply);
    WeavePair paths{{{-1500, 1300}, {750, -50}, {750, -50}, {750, -900}},
                    {{-1500, 1400}, {500, -250}, {500, -600}}};
    const auto report = analyzer.analyze(paths);
    CHECK(report.projected_p_um.x == 2250);
    CHECK(report.projected_p_um.y == 2200);
    CHECK(report.length_delta_um == Approx(std::hypot(2250, 1350) + 850 - std::hypot(2000, 1650) - 350));
    std::swap(paths.p, paths.n);
    auto swapped = analyzer.analyze(paths);
    CHECK(swapped.estimate->max_skew_ps == -report.estimate->min_skew_ps);
    CHECK(swapped.estimate->min_skew_ps == -report.estimate->max_skew_ps);
    std::reverse(paths.n.begin(), paths.n.end());
    paths.p.insert(paths.p.begin() + 1, {-500, 575});
    const auto split = analyzer.analyze(paths);
    CHECK(split.estimate->worst_skew_ps == Approx(report.estimate->worst_skew_ps));
    for (auto* leg : {&paths.p, &paths.n})
        for (auto& v : *leg) v = rotate(v, 37.0);
    ply.warp_angle_deg = 37;
    const auto rotated = FiberWeaveAnalyzer(ply).analyze(paths);
    CHECK(rotated.estimate->worst_skew_ps == Approx(report.estimate->worst_skew_ps));
}

TEST_CASE("Weave unknown dimensions give a bound and no invented mitigation", "[fiber_weave]") {
    WeavePly ply{6, 3};
    ply.dk_uncertainty = 0.2;
    const FiberWeaveAnalyzer analyzer(ply);
    const auto pair = parallel_pair();
    const auto report = analyzer.analyze(pair);
    CHECK_FALSE(analyzer.dk_at({0, 0}));
    CHECK_FALSE(report.estimate);
    CHECK(report.material_bound_ps == Approx(100000 * (std::sqrt(6.2) - std::sqrt(2.8)) / 299.792458));
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, corridor()).after);

    const FiberWeaveAnalyzer uniform({4, 4, ply1080().fabric});
    auto unequal = pair;
    unequal.p.back().x += 1000;
    CHECK(uniform.analyze(unequal).estimate->min_skew_ps == Approx(2000.0 / 299.792458));
    CHECK_FALSE(WeaveMitigator::preview(uniform, pair, {}, corridor()).after);
}

TEST_CASE("Weave panel rotation and paired zig-zags reduce sampled worst skew", "[fiber_weave]") {
    const FiberWeaveAnalyzer analyzer(ply1080());
    const auto pair = parallel_pair();
    const auto angles = analyzer.panel_sweep(pair, {0, 10, -10});
    REQUIRE(angles.size() == 3);
    CHECK(angles[1].estimate->worst_skew_ps < 0.1 * angles[0].estimate->worst_skew_ps);
    CHECK(angles[2].estimate->worst_skew_ps < 0.1 * angles[0].estimate->worst_skew_ps);
    const auto result = WeaveMitigator::preview(analyzer, pair, {}, corridor());
    REQUIRE(result.after);
    CHECK(result.refusal.empty());
    CHECK(result.after->estimate->max_skew_ps < result.before.estimate->max_skew_ps);
    CHECK(result.after->estimate->worst_skew_ps < 0.2 * result.before.estimate->worst_skew_ps);
    CHECK(result.after->length_delta_um == Approx(0).margin(1e-8));
    CHECK(result.after->length_p_um == Approx(100000.0 * std::hypot(1.0, 0.2)));
    CHECK(result.amplitude_um == 500);
    CHECK(result.min_gap_um == Approx(pair.n[0].y / std::hypot(1.0, 0.2) - 80.0));
    REQUIRE(result.candidate.p.size() == 22);
    CHECK(norm(result.candidate.p.front() - pair.p.front()) == 0);
    CHECK(norm(result.candidate.p.back() - pair.p.back()) == 0);
    CHECK(norm(result.candidate.n.front() - pair.n.front()) == 0);
    CHECK(norm(result.candidate.n.back() - pair.n.back()) == 0);

    const auto repeated = WeaveMitigator::preview(analyzer, pair, {}, corridor());
    REQUIRE(repeated.after);
    CHECK(repeated.after->estimate->worst_skew_ps == result.after->estimate->worst_skew_ps);
    CHECK(repeated.after->estimate->worst_phase_um.x == result.after->estimate->worst_phase_um.x);
    CHECK(repeated.after->estimate->worst_phase_um.y == result.after->estimate->worst_phase_um.y);
    const auto reversed = WeaveMitigator::preview(analyzer, {pair.n, pair.p}, {}, corridor());
    REQUIRE(reversed.after);
    CHECK(reversed.after->estimate->min_skew_ps == -result.after->estimate->max_skew_ps);
    for (std::size_t i = 0; i < result.candidate.p.size(); ++i) {
        CHECK(norm(repeated.candidate.p[i] - result.candidate.p[i]) == 0);
        CHECK(norm(reversed.candidate.n[i] - result.candidate.p[i]) == 0);
    }
}

TEST_CASE("Weave mitigation checks obstacles between vertices and narrows at a blocked bend", "[fiber_weave]") {
    const FiberWeaveAnalyzer analyzer(ply1080());
    const auto pair = parallel_pair();
    auto opt = corridor();
    const auto pad = Shape::circle({2500, 710}, 30);
    const auto narrowed = WeaveMitigator::preview(analyzer, pair, {pad}, opt);
    REQUIRE(narrowed.after);
    CHECK(narrowed.amplitude_um == 250);
    for (const auto* leg : {&narrowed.candidate.p, &narrowed.candidate.n})
        for (std::size_t i = 1; i < leg->size(); ++i)
            CHECK(dist_segment_shape((*leg)[i - 1], (*leg)[i], pad) >= 130.0);

    opt.min_amplitude_um = 500;
    for (const auto& obstacle : {pad, Shape::rect(4900, -20, 5100, 20),
                                 Shape::capsule({1000, 405}, {1250, 450}, 30)}) {
        const auto blocked = WeaveMitigator::preview(analyzer, pair, {obstacle}, opt);
        CHECK_FALSE(blocked.after);
        CHECK(blocked.candidate.p.empty());
        CHECK(blocked.candidate.n.empty());
        CHECK_FALSE(blocked.refusal.empty());
    }
    opt.min_gap_um = 128;
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
    opt.min_amplitude_um = 25;
    REQUIRE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
    opt.skew_limit_ps = 0;
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
}

TEST_CASE("Weave stack checks differential impedance and reproduces homogeneous stripline delay", "[fiber_weave]") {
    const FiberWeaveAnalyzer analyzer(ply1080());
    const auto pair = parallel_pair();
    WeaveSweep sweep;
    auto opt = corridor();
    opt.min_amplitude_um = 500;
    opt.allowed_impedance = WeaveImpedance{30, 250};
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
    sweep.stack = WeaveStack{80, pair.n.front().y, 18, 120, 120};
    const auto checked = WeaveMitigator::preview(analyzer, pair, {}, opt, sweep);
    REQUIRE(checked.after);
    REQUIRE(checked.after->estimate->differential);
    const auto z = *checked.after->estimate->differential;
    CHECK(z.min_ohm > 30);
    CHECK(z.max_ohm > z.min_ohm);
    CHECK(z.max_ohm < 250);
    CHECK(checked.before.estimate->worst_skew_ps == Approx(analyzer.analyze(pair).estimate->worst_skew_ps));
    opt.allowed_impedance = WeaveImpedance{z.min_ohm + 1, z.max_ohm};
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt, sweep).after);
    sweep.stack->upper_plane_um.reset();
    CHECK(analyzer.analyze(pair, sweep).estimate->differential->min_ohm > 0);
    sweep.stack->spacing_um += 1;
    CHECK_THROWS_AS(WeaveMitigator::preview(analyzer, pair, {}, opt, sweep), std::invalid_argument);
}

TEST_CASE("Weave preview rejects invalid sampling and geometry", "[fiber_weave]") {
    auto ply = ply1080();
    const FiberWeaveAnalyzer analyzer(ply);
    auto pair = parallel_pair();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    ply.fabric->weft.width_um = 0;
    CHECK_THROWS_AS(FiberWeaveAnalyzer{ply}, std::invalid_argument);
    CHECK_THROWS_AS(analyzer.analyze(pair, {1}), std::invalid_argument);
    CHECK_THROWS_AS(analyzer.analyze(pair, {257}), std::invalid_argument);
    CHECK_THROWS_AS(analyzer.analyze(pair, {4, nan}), std::invalid_argument);
    CHECK_THROWS_AS(analyzer.analyze({}), std::invalid_argument);
    CHECK_THROWS_AS(analyzer.dk_at({0, nan}), std::invalid_argument);
    auto opt = corridor();
    opt.pitch_um = 0;
    CHECK_THROWS_AS(WeaveMitigator::preview(analyzer, pair, {}, opt), std::invalid_argument);
    opt = corridor();
    CHECK_THROWS_AS(WeaveMitigator::preview(analyzer, pair, {Shape::circle({}, nan)}, opt),
                    std::invalid_argument);
    pair.n.back().y += 100;
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
    pair.p.push_back({100001, 5});
    CHECK_FALSE(WeaveMitigator::preview(analyzer, pair, {}, opt).after);
    pair.n.back().x = nan;
    CHECK_THROWS_AS(analyzer.analyze(pair), std::invalid_argument);
}

}  // namespace
