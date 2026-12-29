// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "sparse_lu_accelerate.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <sstream>

namespace {
using namespace kr;
using detail::SparsePolicy;
using detail::compare_sparse_job;
using Step = SpiceLUStep<double>;

std::string network(int width, int count, std::string_view command) {
    std::ostringstream deck;
    deck << "I1 0 n0 pulse(0 .001 1n 1n 1n 3n 12n)\n";
    for (int i = 0; i < count; ++i) {
        deck << "R" << i << " n" << i << " 0 1k\n";
        if (i % width) deck << "Rh" << i << " n" << i << " n" << i-1 << " 100\n";
        if (i >= width) deck << "Rv" << i << " n" << i << " n" << i-width << " 100\n";
    }
    deck << "C1 n0 0 1p\n.probe n0 n" << count-1 << '\n' << command;
    return deck.str();
}

void check_bytes(const SpiceResult& a, const SpiceResult& b) {
    CHECK(a.json == b.json);
    CHECK(a.html == b.html);
    REQUIRE(a.probes.size() == b.probes.size());
    for (std::size_t i = 0; i < a.probes.size(); ++i) {
        const auto& x = a.probes[i].samples;
        const auto& y = b.probes[i].samples;
        REQUIRE(x.size() == y.size());
        CHECK(std::memcmp(x.data(), y.data(), x.size()*sizeof(x.front())) == 0);
    }
}
}  // namespace

TEST_CASE("Sparse dispatch checks dimension and known reuse before symbolic work", "[item636]") {
    const SpiceCsc<double> a(2, [](auto add) { add(0, 0, 1); add(1, 1, 2); });
    SparseGate gate;
    auto decide = [&](std::optional<std::size_t> reuse) {
        return sparse_solver_dispatch(a.offsets, a.rows, reuse, gate);
    };
    const std::vector<std::size_t> large(SpiceCsc<double>::max_rows+2);
    CHECK(sparse_solver_dispatch(large, {}, 1, gate).reason == "memory_limit");
    CHECK(decide({}).reason == "below_min_n");
    CHECK_FALSE(decide({}).elements);
    gate.min_n = 2;
    CHECK(decide({}).reason == "unknown");
    CHECK(decide(0).reason == "below_min_reuse");
    CHECK(decide(1).reason == "below_min_fill");
    gate.min_fill = 1;
    CHECK(decide(1).candidate());
    gate.min_fill = std::nextafter(1., 2.);
    CHECK_FALSE(decide(1).candidate());
    gate.min_fill = std::numeric_limits<double>::quiet_NaN();
    CHECK(decide(1).reason == "unknown");
    gate = {0, 0, 0};
    CHECK(decide({}).candidate());
    CHECK_FALSE(decide({}).elements);
    CHECK(sparse_solver_dispatch({}, {}, 1, gate).reason == "unknown");
    CHECK(sparse_solver_dispatch(a.offsets, {}, 1, gate).reason == "unknown");
    const std::size_t invalid[]{1, 2};
    CHECK(sparse_solver_dispatch(a.offsets, invalid, 1, SparseGate{0}).reason == "unknown");
}

TEST_CASE("Sparse symbolic estimate counts shared fill once and bounds the work", "[item636]") {
    // Eliminate the centre first. Three leaves form a clique. Ground is isolated.
    auto star = [](std::size_t n) {
        return SpiceCsc<double>(n, [n](auto add) {
            for (std::size_t i = 0; i < n; ++i) {
                add(i, i, static_cast<double>(n));
                if (i > 1) {
                    add(i, 1, -1);
                    add(1, i, -1);
                }
            }
        });
    };
    const auto small = star(5);
    const auto d = sparse_solver_dispatch(small.offsets, small.rows, 1, {5, 17./11.});
    CHECK(d.candidate());
    CHECK(d.elements == 17);
    if (spice_accelerate_support() != AccelerateSupport::unavailable) {
        // The second matrix has a different pattern. Discard even the first trial.
        const SpiceCsc<double> diagonal(5, [](auto add) {
            for (std::size_t i = 0; i < 5; ++i) add(i, i, 1);
        });
        const Step steps[]{{small, {1, 2, 3, 4, 5}}, {diagonal, {1, 2, 3, 4, 5}}};
        AccelerateOptions config;
        config.gate = SparseGate{5, 1.5, 0};
        const auto trial = compare_spice_accelerate<double>(steps, config);
        CHECK(trial.stats.decision.reason == "below_min_fill");
        CHECK(trial.stats.probes == 2);
        CHECK(trial.stats.factorizations == 1);
        CHECK(trial.trial.empty());
        CHECK(trial.solution.size() == 10);
    }
    const auto wide = star(3000);
    CHECK(sparse_solver_dispatch(wide.offsets, wide.rows, 1, {}).reason == "below_min_fill");
    // Eliminate a chain before its 3000 leaves. Each column is narrow
    // but the remaining clique would exceed the fill budget.
    const SpiceCsc<double> chain(6001, [](auto add) {
        for (std::size_t i = 0; i <= 6000; ++i) add(i, i, 5);
        for (std::size_t i = 1; i <= 3000; ++i) {
            if (i > 1) add(i, i-1, -1);
            add(i+3000, i, -1);
        }
    });
    CHECK(sparse_solver_dispatch(chain.offsets, chain.rows, 1, {}).reason == "memory_limit");
}

TEST_CASE("Sparse comparison retains the portable vector on all structural exits", "[item636]") {
    const SpiceCsc<double> a(2048, [](auto add) {
        for (std::size_t i = 0; i < 2048; ++i) add(i, i, 2);
    });
    const Step steps[]{{a, std::vector<double>(2048, 3)}};
    AccelerateOptions config;
    config.gate = SparseGate{};
    const auto unknown = compare_spice_accelerate<double>(steps, config);
    CHECK(unknown.status == AccelerateStatus::gated);
    CHECK(unknown.stats.decision.reason == "unknown");
    config.planned_reuse = 1;
    const auto sparse = compare_spice_accelerate<double>(steps, config);
    CHECK(sparse.stats.decision.reason == "below_min_fill");
    CHECK(sparse.stats.decision.elements == 2048);
    CHECK(sparse.stats.analyses == 0);
    CHECK(sparse.stats.factorizations == 0);
    CHECK(sparse.trial.empty());
    CHECK(sparse.solution == std::vector<double>(2048, 1.5));
    config.gate->min_fill = 0;
    config.scaling = AccelerateScaling::hungarian_and_order;
    if (spice_accelerate_support() != AccelerateSupport::lu)
        CHECK(compare_spice_accelerate<double>(steps, config).stats.decision.reason == "unknown");
    config.scaling = AccelerateScaling::standard;
    config.gate->max_bytes = 1;
    config.gate->min_fill = 1;
    const auto capped = compare_spice_accelerate<double>(steps, config);
    CHECK(capped.stats.decision.reason == "memory_limit");
    CHECK(capped.stats.analyses == 0);
    config.gate->min_fill = 0;
    const auto limited = compare_spice_accelerate<double>(steps, config);
    if (spice_accelerate_support() != AccelerateSupport::unavailable) {
        CHECK(limited.status == AccelerateStatus::memory_limit);
        CHECK(limited.stats.analyses == 1);
        CHECK(limited.stats.factorizations == 0);
    }
    CHECK(limited.solution == sparse.solution);
}

TEST_CASE("Complete sparse jobs distinguish DC, fixed time steps and singular failures", "[item636]") {
    const auto dc = compare_sparse_job(network(16, 256, ".dc I1 0 0 1"), SparsePolicy::structure);
    CHECK(dc.fallback == "below_min_reuse");
    CHECK(dc.reference.portable.solves == 1);
    CHECK(dc.candidate.estimates == 0);
    const auto deck = network(16, 256, ".tran 1n 8.5n");
    const std::vector<TransientWindow> windows{{"n0", 0, 8e-9, .01, 0, 1e-12, 1.1e-9}};
    const auto run = compare_sparse_job(deck, SparsePolicy::structure, {}, {}, windows);
    CHECK(run.reference.planned_reuse == 7);
    CHECK(run.reference.assemblies == 3);
    CHECK(run.reference.portable.solves == 10);
    CHECK(run.reference.portable.worst <= 1);
    CHECK(run.candidate.decision.candidate());
    CHECK(run.candidate.estimates == 1);
    const auto repeat = compare_sparse_job(deck, SparsePolicy::structure, {}, {}, windows);
    CHECK(run.digest == repeat.digest);
    detail::JsonValue report;
    std::string error;
    REQUIRE(detail::StrictJsonParser(run.digest).parse(report, error));
    const auto& data = report.obj_val;
    CHECK(data.at("estimated_factor_bytes").int_val == 8*data.at("estimated_factor_elements").int_val);
    CHECK(data.at("fill_est").num_val >= 2);
    CHECK(data.at("attempt").obj_val.at("actual_fill").kind == detail::JsonValue::Kind::Null);
    CHECK(data.at("reference").obj_val.at("actual_fill").int_val > 0);
    CHECK(run.digest.find("seconds") == std::string::npos);
    CHECK(run.timings.find("checked_total") != std::string::npos);
    check_bytes(run.reference.wave, repeat.reference.wave);
    if (spice_accelerate_support() == AccelerateSupport::unavailable) {
        CHECK(run.fallback == "unavailable");
    } else {
        CHECK(run.fallback == "none");
        CHECK(run.candidate.worst <= 1);
        CHECK(run.candidate.verified == 10);
        CHECK(run.candidate.factorizations == 3);
        const auto limited = compare_sparse_job(deck, SparsePolicy::fixed, {0, 0, 0, 1});
        CHECK(limited.fallback == "memory_limit");
        CHECK(limited.candidate.factorizations == 0);
        check_bytes(run.reference.wave, limited.reference.wave);
        const auto fail = compare_sparse_job(deck, SparsePolicy::structure, {}, {},
                                             {{"n0", 0, 8e-9, .1, 0, 1e-12, .1e-9}});
        CHECK(fail.fallback == "mismatch");
        check_bytes(run.reference.wave, fail.reference.wave);
    }
    CHECK_THROWS_WITH(compare_sparse_job("I1 x 0 1\n.op\n.probe x", SparsePolicy::fixed),
                      Catch::Matchers::ContainsSubstring("Singular SPICE matrix"));
}

TEST_CASE("Sparse offline policy comparison uses separate development and test families", "[item636]") {
    // The split and thresholds are fixed before the first job.
    auto compare = [](const char* split, const char* family, const std::string& deck,
                      std::string_view reason, bool production = false) {
        CAPTURE(split, family);
        SpiceResult reference;
        for (auto policy : {SparsePolicy::portable, SparsePolicy::fixed, SparsePolicy::dimension,
                            SparsePolicy::structure}) {
            const auto job = compare_sparse_job(deck, policy);
            if (policy == SparsePolicy::portable) {
                reference = job.reference.wave;
                if (production) check_bytes(reference, simulate_spice(deck));
            } else {
                check_bytes(reference, job.reference.wave);
                if (policy == SparsePolicy::structure) CHECK(job.candidate.decision.reason == reason);
                if (policy == SparsePolicy::dimension)
                    CHECK(job.candidate.decision.reason == (job.reference.rows < 128 ? "below_min_n" : "none"));
                if (policy == SparsePolicy::fixed) CHECK(job.candidate.decision.candidate());
                if (job.candidate.decision.candidate())
                    CHECK(job.fallback == (spice_accelerate_support() == AccelerateSupport::unavailable ?
                                           "unavailable" : "none"));
                else CHECK(job.fallback == job.candidate.decision.reason);
            }
            CHECK(job.total_seconds >= job.attempt_seconds + job.reference.total_seconds - 1e-12);
            CHECK(job.reference.portable.worst <= 1);
            std::cout << "SPARSE_JOB {\"split\":\"" << split << "\",\"family\":\"" << family
                      << "\",\"record\":" << job.digest << ",\"local\":" << job.timings << "}\n";
        }
    };
    std::string comments;
    for (int i = 0; i < 3000; ++i) comments += "* input comment\n";
    compare("development", "comments", comments+"V1 x 0 1\nR1 x 0 1k\n.op\n.probe x", "below_min_n");
    std::ostringstream parallel;
    parallel << "I1 0 x ac 1\n";
    for (int i = 0; i < 2000; ++i) parallel << "R" << i << " x 0 1k\n";
    compare("development", "parallel", parallel.str()+".ac lin 128 1 1000\n.probe x", "below_min_n");
    std::ostringstream hub;
    hub << "I1 0 hub 1m\n";
    for (int i = 0; i < 160; ++i)
        hub << "R" << i << " hub n" << i << " 100\nRs" << i << " n" << i << " 0 1k\n";
    compare("development", "hub", hub.str()+".dc I1 0 .01 .001\n.probe hub", "below_min_fill");
    compare("test", "ladder", network(1100, 1100, ".dc I1 0 .01 .001"), "below_min_fill", true);
    compare("test", "mesh", network(34, 1156, ".tran 1n 24n"), "none", true);
}
