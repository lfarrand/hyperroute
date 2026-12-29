// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/fmeda_safety.hpp"
#include "kr/input_sha256.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace {
using namespace kr;
using Catch::Approx;
using Mode = FmedaMode;
using Fault = FmedaFault;
using Analyzer = FmedaSafetyAnalyzer;
const FmedaPair pair_refs{"R1", "R2"};

FmedaDiagnostic monitor(double spf, double mpf) {
    return {"ADC cross-check", "sense", spf, mpf, .002, .002, {}};
}

FmedaSplit split(double fraction, Fault fault, std::optional<FmedaDiagnostic> d = {}) {
    return {fraction, {{"limit", {fault, "limit lost", d}}}, false, {}};
}

FmedaInput basic(double safe = 991, double spf = 9) {
    FmedaInput in;
    in.current = {"road", input_sha256("netlist"), input_sha256("bom")};
    in.evidence = in.current;
    in.lifetime_h = 10000;
    in.proximity_mm = 5;
    in.goals["limit"] = {};
    in.bom["R1"] = {"divider", "V1", "P1", "J1", 0, 0};
    in.bom["R2"] = {"guard", "V2", "P2", "J2", 6, 8};
    in.models["R1"] = {FmedaSource::IecTr62380, "table 1", safe, {},
                       {{Mode::Open, split(1, Fault::Safe)}}};
    in.models["R2"] = {FmedaSource::Sn29500, "table 2", spf, {},
                       {{Mode::Short, split(1, Fault::SinglePointFault)}}};
    return in;
}

FmedaInput matrix() {
    auto in = basic(800, 200);
    in.models.at("R1").modes = {
        {Mode::Open, split(.8, Fault::Safe)},
        {Mode::Short, split(.005, Fault::SinglePointFault)},
        {Mode::Drift, split(.075, Fault::ResidualFault, monitor(.9, 0))},
        {Mode::StuckHigh, split(.075, Fault::LatentMultiPointFault)},
        {Mode::StuckLow, split(.045, Fault::PerceivedMultiPointFault)}
    };
    in.models.at("R2").modes = {
        {Mode::Parametric, split(1, Fault::DetectedMultiPointFault, monitor(0, .85))}
    };
    auto& goal = in.goals.at("limit");
    goal.asil = FmedaAsil::C;
    goal.sil = 2;
    goal.hft = 1;
    goal.beta_ccf[pair_refs] = {};
    return in;
}

FmedaMetrics metrics(const FmedaInput& in) {
    const auto result = Analyzer::analyze(in);
    const auto& goal = result.goals.at("limit");
    INFO(goal.reason);
    REQUIRE(goal.metrics);
    return *goal.metrics;
}

void unassessed(const FmedaInput& in, const std::string& reason) {
    const auto result = Analyzer::analyze(in);
    const auto& goal = result.goals.at("limit");
    CHECK(goal.reason == reason);
    CHECK_FALSE(goal.metrics);
    CHECK(result.json.find("UNASSESSED") != std::string::npos);
    CHECK(result.json.find("PMHF_FIT") == std::string::npos);
    CHECK(result.csv.find("UNASSESSED") != std::string::npos);
}

TEST_CASE("FMEDA reproduces the six-class hand worksheet and ordered dual faults", "[fmeda][item672]") {
    auto in = matrix();
    const auto result = Analyzer::analyze(in);
    REQUIRE(result.worksheet.size() == 6);
    const auto& rows = result.worksheet;
    for (const auto& row : rows) REQUIRE(row.rates);
    CHECK(rows[0].rates->safe == 640);
    CHECK(rows[1].rates->spf == 4);
    CHECK(rows[2].rates->rf == 6);
    CHECK(rows[2].rates->mpf_d == 54);
    CHECK(rows[3].rates->mpf_l == 60);
    CHECK(rows[4].rates->mpf_p == 36);
    CHECK(rows[5].rates->mpf_l == 30);
    CHECK(rows[5].rates->mpf_d == 170);
    const auto m = metrics(in);
    CHECK(m.rates.total() == 1000);
    CHECK(m.spfm == Approx(.99));
    CHECK(m.lfm == Approx(1 - 90. / 990));
    CHECK(m.sff == Approx(.864));
    CHECK(m.dangerous_undetected_fit == 136);
    // (60 * 200 + 30 * 150) * 5000 h / 1e9
    CHECK(m.dual_fit == Approx(.0825));
    CHECK(m.pmhf_fit == Approx(10.0825));
    CHECK(m.asil_pass);
    CHECK(m.sil_pass);
    in.lifetime_h *= 2;
    CHECK(metrics(in).pmhf_fit == Approx(10.165));
    in.goals.at("limit").asil = FmedaAsil::D;
    CHECK_FALSE(metrics(in).asil_pass);
}

TEST_CASE("FMEDA thresholds include the architectural limits and exclude the FIT limit", "[fmeda][item672]") {
    for (const auto& [asil, bad, maximum] : std::vector<std::tuple<FmedaAsil, double, double>>{
             {FmedaAsil::B, 10, 100}, {FmedaAsil::C, 3, 100}, {FmedaAsil::D, 1, 10}}) {
        auto in = basic(100 - bad, bad);
        in.goals.at("limit").asil = asil;
        CHECK(metrics(in).asil_pass);
        in.models.at("R2").lambda_fit = bad + .001;
        CHECK_FALSE(metrics(in).asil_pass);
        in.models.at("R1").lambda_fit = 10000;
        in.models.at("R2").lambda_fit = maximum;
        CHECK_FALSE(metrics(in).asil_pass);
        in.models.at("R2").lambda_fit = maximum - .001;
        CHECK(metrics(in).asil_pass);

        auto latent = matrix();
        latent.goals.at("limit").asil = asil;
        const double limit = asil == FmedaAsil::D ? 10 : asil == FmedaAsil::C ? 20 : 40;
        latent.models.at("R1").modes = {{Mode::Open, split(1, Fault::LatentMultiPointFault)}};
        latent.models.at("R2").modes = {{Mode::Drift, split(1, Fault::PerceivedMultiPointFault)}};
        latent.models.at("R1").lambda_fit = limit;
        latent.models.at("R2").lambda_fit = 100 - limit;
        CHECK(metrics(latent).asil_pass);
        latent.models.at("R1").lambda_fit = limit + .001;
        CHECK_FALSE(metrics(latent).asil_pass);
    }
}

TEST_CASE("FMEDA screens Route 1H by subsystem type, HFT, SFF and dangerous FIT", "[fmeda][item672]") {
    for (int sil = 1; sil <= 4; ++sil) {
        const double upper = std::array{10000., 1000., 100., 10.}[sil - 1];
        auto in = basic(100 * upper, upper);
        auto& goal = in.goals.at("limit");
        goal.sil = sil;
        goal.hft = 1;
        CHECK_FALSE(metrics(in).sil_pass);
        in.models.at("R2").lambda_fit = upper - .1;
        CHECK(metrics(in).sil_pass);
    }
    for (const auto& [safe, cap] : std::vector<std::pair<int, int>>{{59, 0}, {60, 1}, {90, 2}, {99, 3}}) {
        auto in = basic(safe, 100 - safe);
        CHECK(metrics(in).max_architectural_sil == cap);
        in.goals.at("limit").type_b = false;
        CHECK(metrics(in).max_architectural_sil == std::min(3, cap + 1));
    }
}

TEST_CASE("FMEDA checks every physical coupling and charges common intensity once", "[fmeda][item672]") {
    auto in = matrix();
    auto& b = in.bom.at("R2");
    b.rail = "V1";
    b.package = "P1";
    b.connector = "J1";
    b.x_mm = 3;
    b.y_mm = 4;
    auto& beta = in.goals.at("limit").beta_ccf.at(pair_refs);
    unassessed(in, "beta_ccf_required");
    beta = 0;
    unassessed(in, "beta_ccf_required");
    beta = .1;
    const auto r = Analyzer::analyze(in);
    const auto& link = r.goals.at("limit").dependencies.at(0);
    CHECK(link.common_cause_risk == "shared_rail|shared_package|shared_connector|proximity");
    CHECK(link.common_fit == 15);
    // Independent rates 135,185. Latent fractions .4 and .15.
    CHECK(link.dual_fit == Approx(.06868125));
    CHECK(metrics(in).pmhf_fit == Approx(25.06868125));
    CHECK(r.json.find("beta_CCF") != std::string::npos);
    b.x_mm.reset();
    unassessed(in, "incomplete_layout");
    b.x_mm = 3;
    b.package.reset();
    unassessed(in, "incomplete_layout");
}

TEST_CASE("FMEDA applies supplier Arrhenius acceleration to each mission bin", "[fmeda][item672]") {
    auto in = basic(100, 0);
    auto& a = in.models.at("R1");
    a.source = FmedaSource::Supplier;
    a.temperature = FmedaTemperature{25, .4, {{25, .25}, {85, .75}}};
    const auto report = Analyzer::analyze(in);
    CHECK(report.worksheet[0].acceleration.value() == Approx(10.43080487934).epsilon(1e-6));
    CHECK(metrics(in).rates.safe == Approx(1043.080487934).epsilon(1e-6));
    CHECK(report.csv.find("25=0.25|85=0.75") != std::string::npos);
    a.temperature->reference_c = -273.15;
    CHECK_THROWS_AS(Analyzer::analyze(in), std::invalid_argument);
    a.temperature->reference_c = 25;
    a.temperature->time_fraction_by_c[25] = .26;
    CHECK_THROWS_AS(Analyzer::analyze(in), std::invalid_argument);
}

TEST_CASE("FMEDA rejects invalid distributions, coverage, combinations and nonfinite inputs", "[fmeda][item672]") {
    auto in = matrix();
    auto& a = in.models.at("R1");
    auto& open = a.modes.at(Mode::Open);
    auto& d = *a.modes.at(Mode::Drift).by_goal.at("limit").diagnostic;
    auto& pairs = in.goals.at("limit").beta_ccf;
    SECTION("mode sum above") { open.fraction += 1.01e-6; }
    SECTION("mode sum below") { open.fraction -= 1.01e-6; }
    SECTION("negative fraction") { open.fraction = -.1; }
    SECTION("within tolerance") {
        open.fraction += .99e-6;
        CHECK_NOTHROW(Analyzer::analyze(in));
        return;
    }
    SECTION("negative FIT") { a.lambda_fit = -1; }
    SECTION("positive rate rounded to zero") { a.lambda_fit = std::numeric_limits<double>::denorm_min(); }
    SECTION("nonfinite FIT") { a.lambda_fit = std::numeric_limits<double>::infinity(); }
    SECTION("coverage above one") { d.dc_spf = 1.001; }
    SECTION("negative coverage") { d.dc_mpf = -.1; }
    SECTION("NaN coverage") { d.dc_spf = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("negative latency") { d.measured_s = -1; }
    SECTION("orphaned model") { in.bom.erase("R2"); }
    SECTION("orphaned effect") { open.by_goal["other"] = {}; }
    SECTION("beta outside range") { pairs.at(pair_refs) = 1.01; }
    SECTION("self pair") { pairs[{"R2", "R2"}] = .5; }
    SECTION("invalid SIL") { in.goals.at("limit").sil = 0; }
    SECTION("invalid HFT") { in.goals.at("limit").hft = 3; }
    SECTION("negative mission life") { in.lifetime_h = -1; }
    SECTION("overflow") { in.lifetime_h = 1e308; a.lambda_fit = 1e308; }
    CHECK_THROWS_AS(Analyzer::analyze(in), std::invalid_argument);
}

TEST_CASE("FMEDA withholds totals on unsupported rates, incomplete evidence or stale revisions", "[fmeda][item672]") {
    auto in = matrix();
    auto& a = in.models.at("R1");
    auto& d = a.modes.at(Mode::Drift).by_goal.at("limit").diagnostic;
    SECTION("unmapped BOM reference") { in.models.erase("R1"); unassessed(in, "missing_fit"); }
    SECTION("absent FIT") {
        a.lambda_fit.reset();
        unassessed(in, "missing_fit");
        const auto report = Analyzer::analyze(in);
        CHECK_FALSE(report.worksheet.front().rates);
        CHECK(report.json.find("\"lambda_FIT\":null") != std::string::npos);
    }
    SECTION("empty distribution") { a.modes.clear(); unassessed(in, "missing_split"); }
    SECTION("no safety block") { in.bom.at("R1").block = " "; unassessed(in, "missing_block"); }
    SECTION("no citation") { a.citation.clear(); unassessed(in, "missing_source"); }
    SECTION("wrong variant") { in.evidence.variant = "track"; unassessed(in, "stale_evidence"); }
    SECTION("stale BOM") { in.current.bom_sha256 = input_sha256("other"); unassessed(in, "stale_evidence"); }
    SECTION("stale netlist") { in.current.netlist_sha256 = input_sha256("new"); unassessed(in, "stale_evidence"); }
    SECTION("bad digest") { in.current.bom_sha256 = std::string(64, 'g'); unassessed(in, "missing_or_invalid_revision"); }
    SECTION("no signal") { d->signal.clear(); unassessed(in, "missing_diagnostic_evidence"); }
    SECTION("missing DC") { d->dc_spf.reset(); unassessed(in, "missing_coverage"); }
    SECTION("missing mechanism") { d.reset(); unassessed(in, "missing_coverage"); }
    SECTION("no latency") { d->measured_s.reset(); unassessed(in, "missing_detection_time"); }
    SECTION("missing pair") { in.goals.at("limit").beta_ccf.clear(); unassessed(in, "unpaired_latent_fault"); }
    SECTION("no partner fault") {
        in.models.at("R2").modes.at(Mode::Parametric) = split(1, Fault::Safe);
        unassessed(in, "missing_partner_rate");
    }
    SECTION("zero denominator") { unassessed(basic(0, 0), "undefined_metric_denominator"); }
    SECTION("no effect on second goal") {
        in.goals["stop"] = {};
        const auto r = Analyzer::analyze(in);
        CHECK(r.goals.at("limit").metrics);
        CHECK_FALSE(r.goals.at("stop").metrics);
        CHECK(r.goals.at("stop").reason == "missing_effect");
    }
}

FmedaInput divider() {
    auto in = basic(10, 990);
    in.transient_deck = "V1 in 0 5\nR1 in sense 1k\nR2 sense 0 1k\n.tran 1m 5m\n.probe sense";
    in.current.netlist_sha256 = input_sha256(in.transient_deck);
    in.evidence = in.current;
    in.goals["unprotected"] = {};
    auto d = monitor(.95, 0);
    d.measured_s.reset();
    d.window = FmedaWindow{2, 3};
    auto& modes = in.models.at("R1").modes;
    for (auto mode : {Mode::Open, Mode::Short, Mode::Drift}) {
        auto& m = modes[mode];
        m = split(mode == Mode::Open ? .5 : .25, Fault::ResidualFault, d);
        m.inject = true;
        m.by_goal["unprotected"] = {Fault::SinglePointFault, "no alarm", {}};
    }
    modes.at(Mode::Drift).drift_ohm = 1100;
    auto& b = in.models.at("R2").modes.at(Mode::Short);
    b = split(1, Fault::Safe);
    b.by_goal["unprotected"] = b.by_goal.at("limit");
    return in;
}

TEST_CASE("FMEDA simulates independent divider trials against two goals and credits timely detection only",
          "[fmeda][item672]") {
    auto in = divider();
    const auto original = in.transient_deck;
    const auto r = Analyzer::analyze(in);
    CHECK(in.transient_deck == original);
    REQUIRE(r.worksheet.size() == 8);
    const auto& rows = r.worksheet;
    CHECK(rows[0].injected_ohm == 1e12);
    CHECK(rows[2].injected_ohm == 1e-6);
    CHECK(rows[4].injected_ohm == 1100);
    CHECK(rows[0].detection == "detected");
    CHECK(rows[0].detection_s == 0);
    CHECK(rows[1].detection == "unmonitored");
    CHECK(rows[2].detection == "detected");
    CHECK(rows[4].detection == "missed");
    CHECK_FALSE(rows[4].detection_s);
    REQUIRE(r.goals.at("limit").metrics);
    REQUIRE(r.goals.at("unprotected").metrics);
    CHECK(r.goals.at("limit").metrics->pmhf_fit == Approx(2.875));
    CHECK(r.goals.at("unprotected").metrics->pmhf_fit == 10);
    CHECK(r.goals.at("limit").metrics->asil_pass);
    CHECK_FALSE(r.goals.at("unprotected").metrics->asil_pass);
    auto late = matrix();
    auto& d = *late.models.at("R1").modes.at(Mode::Drift).by_goal.at("limit").diagnostic;
    d.measured_s = .002001;
    CHECK(Analyzer::analyze(late).worksheet[2].detection == "late");
    CHECK(metrics(late).rates.rf == 60);
}

TEST_CASE("FMEDA samples a delayed alarm against the specified diagnostic interval", "[fmeda][item672]") {
    auto in = divider();
    in.transient_deck = "V1 in 0 PULSE(0 5 2m 1m 1m 10m 20m)\nR1 in sense 1k\n"
                        "R2 sense 0 1k\n.tran 1m 5m\n.probe sense";
    in.current.netlist_sha256 = input_sha256(in.transient_deck);
    in.evidence = in.current;
    auto& modes = in.models.at("R1").modes;
    for (auto& [mode, m] : modes)
        m.by_goal.at("limit").diagnostic->window = FmedaWindow{-1, 3};
    auto r = Analyzer::analyze(in);
    CHECK(r.worksheet.at(2).detection == "late");
    CHECK(r.worksheet.at(2).detection_s.value() == Approx(.003));
    CHECK(r.worksheet.at(2).rates.value().rf == Approx(2.5));
    modes.at(Mode::Short).by_goal.at("limit").diagnostic->interval_s = .003;
    r = Analyzer::analyze(in);
    CHECK(r.worksheet.at(2).detection == "detected");
    CHECK(r.worksheet.at(2).rates.value().rf == Approx(.125));
}

TEST_CASE("FMEDA refuses an invalid transient experiment or ambiguous alarm", "[fmeda][item672]") {
    auto in = divider();
    auto& modes = in.models.at("R1").modes;
    auto& d = *modes.at(Mode::Open).by_goal.at("limit").diagnostic;
    SECTION("missing deck") { in.transient_deck.clear(); unassessed(in, "missing_transient_deck"); }
    SECTION("deck digest mismatch") { in.transient_deck += "\n"; unassessed(in, "stale_transient_deck"); }
    SECTION("no drift value") {
        modes.at(Mode::Drift).drift_ohm.reset();
        CHECK_THROWS_AS(Analyzer::analyze(in), std::invalid_argument);
    }
    SECTION("bad window") { d.window->low_v = 4; CHECK_THROWS_AS(Analyzer::analyze(in), std::invalid_argument); }
    const auto check_probe = [&](const std::string& reason) {
        const auto report = Analyzer::analyze(in);
        CHECK_FALSE(report.goals.at("limit").metrics);
        CHECK(report.goals.at("unprotected").metrics);
        CHECK(report.worksheet[0].reason == reason);
    };
    SECTION("absent probe") { d.signal = "missing"; check_probe("missing_probe_or_interval"); }
    SECTION("short experiment") { d.interval_s = 1; check_probe("missing_probe_or_interval"); }
    SECTION("healthy circuit already alarms") { d.window->low_v = 2.6; check_probe("nominal_alarm"); }
}

TEST_CASE("FMEDA exports stable, parseable, revision-bound JSON and rectangular CSV", "[fmeda][item672]") {
    auto in = matrix();
    const std::string text = "ADC, \"rail\"\npath\\A\t";
    in.models.at("R1").citation = text;
    const auto first = Analyzer::analyze(in);
    const auto again = Analyzer::analyze(in);
    CHECK(first.json == again.json);
    CHECK(first.csv == again.csv);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(first.json).parse(root, error));
    const auto& fields = root.obj_val;
    CHECK(fields.at("certification_review").str_val == "screening_and_engineering_analysis_only");
    CHECK(fields.at("bom_sha256").str_val == in.current.bom_sha256);
    CHECK(fields.at("goals").arr_val.at(0).obj_val.at("PMHF_FIT").num_val == Approx(10.0825));
    const auto& part = fields.at("worksheet").arr_val.at(0).obj_val;
    CHECK(part.at("citation").str_val == text);
    CHECK(part.at("rail").str_val == "V1");
    CHECK(part.at("package").str_val == "P1");
    CHECK(part.at("connector").str_val == "J1");
    CHECK(part.at("x_mm").num_val == 0);
    const auto rows = detail::read_csv(first.csv, "worksheet");
    REQUIRE(rows.size() == 9);
    const auto& header = rows.front();
    const auto index = [&](const std::string& field) {
        return std::ranges::find(header, field) - header.begin();
    };
    for (std::size_t i = 1; i < rows.size(); ++i) {
        REQUIRE(rows[i].size() == header.size());
        CHECK(rows[i].at(index("certification_review")) == "screening_and_engineering_analysis_only");
    }
    CHECK(rows[3].at(index("citation")) == text);
    CHECK(rows[2].at(index("ASIL_pass")) == "true");
}
}  // namespace
