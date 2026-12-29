// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_regime_bench.hpp"
#include "kr/input_sha256.hpp"
#include "spice_regime_checks.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <limits>
#include <random>

namespace {
using namespace kr;
using namespace kr::regime;

detail::JsonValue parse(const std::string& text) {
    detail::JsonValue result;
    std::string error;
    const bool valid = detail::StrictJsonParser(text).parse(result, error);
    INFO(error);
    REQUIRE(valid);
    return result;
}

struct Scratch {
    std::filesystem::path dir = std::filesystem::temp_directory_path() /
        ("kr-regimes-" + std::to_string(std::random_device{}()));
    Scratch() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~Scratch() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};
}  // namespace

TEST_CASE("SPICE regimes compare every fixture at one, four and eight workers", "[item640]") {
    SpiceRegimeOptions options;
    options.ticer = true;
    const auto one = spice_regime_bench(options);
    CHECK(one.json.find("seconds") == std::string::npos);
    CHECK(one.json.find("rss") == std::string::npos);
    const auto cases = parse(one.json).obj_val.at("cases").arr_val;
    const auto diagnostics = parse(one.diagnostics).obj_val.at("cases").arr_val;
    REQUIRE(cases.size() == 6);
    REQUIRE(diagnostics.size() == cases.size());
    const char* gates[]{"below_min_n", "none", "none", "below_min_reuse", "below_min_fill", "below_min_fill"};
    for (std::size_t i = 0; i < cases.size(); ++i) {
        const auto& row = cases[i].obj_val;
        const auto& dispatch = row.at("dispatch").obj_val;
        CHECK(dispatch.at("gate").str_val == gates[i]);
        CHECK(row.at("max_scaled_residual").num_val <= 1);
        CHECK(dispatch.at("reference").obj_val.at("solve").int_val > 0);
        if (row.at("case").str_val.ends_with("_tran")) {
            const auto& comparison = row.at("transient").obj_val;
            CHECK(comparison.at("verdict").str_val == "pass");
            const auto& window = comparison.at("windows").arr_val.at(0).obj_val;
            CHECK(window.at("reference").obj_val.at("events").int_val == 2);
            CHECK(window.at("candidate").obj_val.at("events").int_val == 2);
        }
        const auto& phases = diagnostics[i].obj_val.at("phases").obj_val.at("seconds").obj_val.at("reference");
        for (const auto* key : {"input_parse", "stamp_assembly", "symbolic", "numeric", "solve", "output"})
            CHECK(phases.obj_val.at(key).kind == detail::JsonValue::Kind::Number);
        CHECK(diagnostics[i].obj_val.contains("process_peak_rss_bytes"));
    }
    CHECK(cases[1].obj_val.at("dispatch").obj_val.at("fill_est").num_val >= 10);
    CHECK(cases[1].obj_val.at("ticer").obj_val.at("eliminated").int_val > 0);
    CHECK(cases[3].obj_val.at("load_sweep").obj_val.at("preparations").int_val == 1);
    CHECK(cases[5].obj_val.at("dispatch").obj_val.at("fill_est").num_val < 3.5);
    for (auto workers : {4u, 8u}) {
        options.threads = workers;
        CHECK(spice_regime_bench(options).json == one.json);
    }
}

TEST_CASE("SPICE regimes only load pinned local transient experiments", "[item640]") {
    Scratch scratch;
    const std::string deck = "I1 0 n 1m\nR1 n 0 100\n.probe n\n.tran 1e-9 4e-9\n";
    const auto hash = input_sha256(deck);
    std::ofstream(scratch.dir/"rail.cir", std::ios::binary) << deck;
    SpiceRegimeOptions options;
    options.manifest = scratch.dir/"manifest";
    const auto line = "BSD-3-Clause " + hash + " rail.cir\n";
    std::ofstream(options.manifest) << line << "Apache-2.0 " << hash << " rail.cir\n";
    const auto result = parse(spice_regime_bench(options).json);
    const auto& rows = result.obj_val.at("cases").arr_val;
    REQUIRE(rows.size() == 8);
    CHECK(rows[0].obj_val.at("license").str_val == "BSD-3-Clause");
    CHECK(rows[1].obj_val.at("deck_sha256").str_val == hash);
    for (const std::string bad : {"", "MIT abc rail.cir", "BSD-3-Clause abc rail.cir",
             "Apache-2.0 abc ../rail.cir", "Apache-2.0 abc https://invalid", "BSD-3-Clause abc x extra",
             "BSD-3-Clause abc absent.cir"}) {
        std::ofstream(options.manifest) << bad;
        CHECK_THROWS(spice_regime_bench(options));
    }
    std::ofstream(options.manifest) << line;
    std::ofstream(scratch.dir/"rail.cir") << "altered";
    CHECK_THROWS(spice_regime_bench(options));
    const std::string op = "R1 n 0 100\n.probe n\n.op\n";
    std::ofstream(scratch.dir/"rail.cir", std::ios::binary) << op;
    std::ofstream(options.manifest) << "BSD-3-Clause " << input_sha256(op) << " rail.cir";
    CHECK_THROWS(spice_regime_bench(options));
    options.manifest.clear();
    for (auto count : {9999u, 250001u}) {
        options.pdn_nodes = count;
        CHECK_THROWS(spice_regime_bench(options));
    }
}

TEST_CASE("SPICE regimes reject unchecked fallback and incomplete or inaccurate solutions", "[item640]") {
    const std::string deck = "V1 n 0 1\nR1 n 0 1k\n.probe n\n.tran 1e-9 4e-9";
    auto job = detail::compare_sparse_job(deck, detail::SparsePolicy::structure);
    verify_job("tiny", "tran", job);
    CHECK_THROWS(verify_job("pex", "tran", job));
    CHECK_THROWS(verify_job("active", "tran", job));
    job.candidate.solves = 1;
    CHECK_THROWS(verify_job("tiny", "tran", job));
    job.candidate.solves = 0;
    job.fallback = "unavailable";
    CHECK_THROWS(verify_job("tiny", "tran", job));
    job.fallback = "below_min_n";
    job.reference.portable.worst = 1;
    verify_job("tiny", "tran", job);
    job.reference.portable.worst = 1.0001;
    CHECK_THROWS(verify_job("tiny", "tran", job));
    job.reference.portable.worst = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(verify_job("tiny", "tran", job));
    const auto& record = job.reference.record.value();
    auto other = record;
    other.engine = "external";
    other.version = "test";
    CHECK(compare_records(record, other).verdict == "pass");
    other.volts.at("n")[1] += .006;
    CHECK_THROWS(compare_records(record, other));
    other = record;
    other.volts.at("n")[2] -= .0002;
    CHECK(compare_records(record, other).verdict == "pass");
    const std::vector<TransientWindow> window{{"n", 0, 4e-9, .9999, 0, 1e-9, 2e-9}};
    CHECK_THROWS(compare_records(record, other, window));
    other = record;
    --other.accepted_points;
    CHECK_THROWS(compare_records(record, other));
    const auto& wave = job.reference.wave;
    auto edited = wave;
    edited.probes[0].samples[0] += std::complex<double>{0, .001};
    CHECK_THROWS(sweep_peak(wave, edited));
    edited = wave;
    edited.axis[1] = 2;
    CHECK_THROWS(sweep_peak(wave, edited));
    edited.probes[0].samples.pop_back();
    CHECK_THROWS(sweep_peak(wave, edited));
    edited.probes.clear();
    CHECK_THROWS(sweep_peak(wave, edited));
}
