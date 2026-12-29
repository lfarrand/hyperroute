// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_options.hpp"
#include "kr/live_view.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/variant_portfolio.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
using krtest::BoardSpec;
using krtest::copper_connected;
using krtest::make_dsn;
namespace fs = std::filesystem;

namespace {

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "out.ses", "in.dsn");
    return os.str();
}

BoardSpec simple_two_net_board() {
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    s.comps.push_back({"SMD1", "U1", 4000, 4000});
    s.comps.push_back({"SMD1", "U2", 16000, 4000});
    s.comps.push_back({"SMD1", "U3", 4000, 10000});
    s.comps.push_back({"SMD1", "U4", 16000, 10000});
    s.nets.push_back({"N0", {"U1-1", "U2-1"}});
    s.nets.push_back({"N1", {"U3-1", "U4-1"}});
    return s;
}

BoardSpec crossing_bus_board(int n = 5) {
    BoardSpec s;
    s.w = 22000;
    s.h = 16000;
    s.layers = 2;
    const double y0 = 3500;
    const double dy = 2000;
    for (int i = 0; i < n; ++i) {
        s.comps.push_back({"SMD1", "L" + std::to_string(i), 4000, y0 + i * dy});
        s.comps.push_back({"SMD1", "R" + std::to_string(i), 18000, y0 + i * dy});
    }
    for (int i = 0; i < n; ++i) {
        s.nets.push_back({"N" + std::to_string(i),
                          {"L" + std::to_string(i) + "-1", "R" + std::to_string(n - 1 - i) + "-1"}});
    }
    return s;
}

BoardSpec three_pad_and_two_pad_board() {
    BoardSpec s;
    s.w = 22000;
    s.h = 16000;
    s.layers = 2;
    s.comps.push_back({"SMD1", "A1", 4000, 4000});
    s.comps.push_back({"SMD1", "A2", 11000, 4000});
    s.comps.push_back({"SMD1", "A3", 18000, 4000});
    s.comps.push_back({"SMD1", "B1", 4000, 11000});
    s.comps.push_back({"SMD1", "B2", 18000, 11000});
    s.nets.push_back({"NA", {"A1-1", "A2-1", "A3-1"}});
    s.nets.push_back({"NB", {"B1-1", "B2-1"}});
    return s;
}

Board make_synthetic_board(int layers, double width_um, double height_um, int pad_count, double pitch_um,
                           bool add_outline = true) {
    Board b;
    b.name = "synthetic";
    for (int l = 0; l < layers; ++l) {
        Layer layer;
        layer.name = "L" + std::to_string(l);
        b.layers.push_back(layer);
    }
    if (add_outline) {
        b.boundaries.push_back({{0, 0}, {width_um, 0}, {width_um, height_um}, {0, height_um}});
    }
    const int cols = std::max(2, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(pad_count)))));
    for (int i = 0; i < pad_count; ++i) {
        Pad pad;
        pad.ref = "U1";
        pad.pin = std::to_string(i + 1);
        pad.net = i / 2;
        const double x = 1000.0 + static_cast<double>(i % cols) * pitch_um;
        const int row = i / cols;
        const double y = 1000.0 + static_cast<double>(row) * pitch_um;
        pad.pos = {x, y};
        pad.copper.push_back({0, Shape::circle(pad.pos, 150.0)});
        b.pads.push_back(std::move(pad));
    }
    const int net_count = pad_count / 2;
    for (int n = 0; n < net_count; ++n) {
        Net net;
        net.name = "N" + std::to_string(n);
        net.pads = {2 * n, 2 * n + 1};
        b.nets.push_back(std::move(net));
    }
    return b;
}

struct TempDir {
    fs::path path;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("kr_variant_portfolio_" + std::to_string(stamp));
        REQUIRE(fs::create_directory(path));
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream stream(p, std::ios::binary);
        stream << content;
        stream.close();
        REQUIRE(stream.good());
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

std::string read_file_text(const std::string& path) {
    std::ifstream is(path, std::ios::binary);
    std::ostringstream os;
    REQUIRE(is.good());
    os << is.rdbuf();
    is.close();
    return os.str();
}

}  // namespace

TEST_CASE("variant_portfolio labels, measured flags, rejections, and quantization", "[variant_portfolio]") {
    CHECK(std::string(variant_arm_label(VariantArmKind::Default)) == "default");
    CHECK(std::string(variant_arm_label(VariantArmKind::Portfolio8)) == "portfolio");
    CHECK(std::string(variant_arm_label(VariantArmKind::PassRollback)) == "pass_rollback");
    CHECK(std::string(variant_arm_label(VariantArmKind::PruneUnroutable)) == "prune_unroutable");
    CHECK(std::string(variant_arm_label(VariantArmKind::ParallelAstar)) == "parallel_astar");
    CHECK(std::string(variant_arm_label(VariantArmKind::GlobalRoute)) == "global_route");

    CHECK(variant_arm_flags(VariantArmKind::Default).empty());
    CHECK(variant_arm_flags(VariantArmKind::Portfolio8) == std::vector<std::string>{"--portfolio", "8"});
    CHECK(variant_arm_flags(VariantArmKind::PassRollback) == std::vector<std::string>{"--pass-rollback"});
    CHECK(variant_arm_flags(VariantArmKind::PruneUnroutable) == std::vector<std::string>{"--prune-unroutable"});
    CHECK(variant_arm_flags(VariantArmKind::ParallelAstar) == std::vector<std::string>{"--parallel-astar"});
    CHECK(variant_arm_flags(VariantArmKind::GlobalRoute) == std::vector<std::string>{"--global-route"});

    CHECK(std::string(variant_rejection_text(VariantRejection::None)).empty());
    CHECK(std::string(variant_rejection_text(VariantRejection::Unverified)) == "unverified");
    CHECK(std::string(variant_rejection_text(VariantRejection::VerifierViolation)) == "verifier_violation");
    CHECK(std::string(variant_rejection_text(VariantRejection::LostPadConnection)) == "lost_pad_connection");
    CHECK(std::string(variant_rejection_text(VariantRejection::FewerRoutedConnections)) == "fewer_routed_connections");

    CHECK(quantize_track_um(0.0) == 0);
    CHECK(quantize_track_um(12.3456) == 12346);
    CHECK(quantize_track_um(-1.0) == std::numeric_limits<long long>::max());
    CHECK(quantize_track_um(std::numeric_limits<double>::quiet_NaN()) == std::numeric_limits<long long>::max());
    CHECK(quantize_track_um(std::numeric_limits<double>::infinity()) == std::numeric_limits<long long>::max());
    CHECK(quantize_track_um(1e13) == std::numeric_limits<long long>::max());
}

TEST_CASE("make_variant_arm_options enables only measured item 134 options without single-parameter tuning",
          "[variant_portfolio]") {
    RouterOptions base;
    base.threads = 2;
    base.max_iterations = 20;
    base.pres_growth = 1.7;
    base.hist_increment = 0.5;
    base.astar_weight = 1.0;
    base.via_cost = 10.0;
    base.layer_direction_cost = 0.0;
    base.verbose = true;

    base.checkpoint = true;
    base.on_checkpoint = [](const RouteResult&, const std::string&, int) {};
    const RouterOptions d = make_variant_arm_options(base, VariantArmKind::Default);
    CHECK(d.checkpoint);
    CHECK(static_cast<bool>(d.on_checkpoint));
    CHECK(d.verbose == base.verbose);
    CHECK(d.portfolio == base.portfolio);
    CHECK(d.pass_rollback == base.pass_rollback);
    CHECK(d.prune_unroutable == base.prune_unroutable);
    CHECK(d.parallel_astar == base.parallel_astar);
    CHECK(d.global_route == base.global_route);

    auto check_untuned = [&](const RouterOptions& opt) {
        CHECK(opt.max_iterations == base.max_iterations);
        CHECK(opt.pres_growth == base.pres_growth);
        CHECK(opt.hist_increment == base.hist_increment);
        CHECK(opt.astar_weight == base.astar_weight);
        CHECK(opt.via_cost == base.via_cost);
        CHECK(opt.layer_direction_cost == base.layer_direction_cost);
        CHECK_FALSE(opt.verbose);
        CHECK_FALSE(opt.checkpoint);
        CHECK_FALSE(static_cast<bool>(opt.on_checkpoint));
    };

    const RouterOptions p8 = make_variant_arm_options(base, VariantArmKind::Portfolio8);
    check_untuned(p8);
    CHECK(p8.portfolio == 8);
    CHECK(p8.pass_rollback);
    CHECK_FALSE(p8.prune_unroutable);
    CHECK_FALSE(p8.parallel_astar);
    CHECK_FALSE(p8.global_route);

    const RouterOptions rb = make_variant_arm_options(base, VariantArmKind::PassRollback);
    check_untuned(rb);
    CHECK(rb.portfolio == 1);
    CHECK(rb.pass_rollback);

    const RouterOptions pr = make_variant_arm_options(base, VariantArmKind::PruneUnroutable);
    check_untuned(pr);
    CHECK(pr.portfolio == 1);
    CHECK(pr.prune_unroutable);

    const RouterOptions pa = make_variant_arm_options(base, VariantArmKind::ParallelAstar);
    check_untuned(pa);
    CHECK(pa.portfolio == 1);
    CHECK(pa.parallel_astar);

    const RouterOptions gr = make_variant_arm_options(base, VariantArmKind::GlobalRoute);
    check_untuned(gr);
    CHECK(gr.portfolio == 1);
    CHECK(gr.global_route);
}

TEST_CASE("Each variant arm uses only its own option", "[variant_portfolio]") {
    RouterOptions base;
    base.portfolio = 2;
    base.pass_rollback = false;
    base.prune_unroutable = true;
    base.parallel_astar = true;
    base.global_route = true;

    for (const auto kind : {VariantArmKind::Default, VariantArmKind::Portfolio8, VariantArmKind::PassRollback,
                            VariantArmKind::PruneUnroutable, VariantArmKind::ParallelAstar, VariantArmKind::GlobalRoute}) {
        CAPTURE(variant_arm_label(kind));
        const auto opt = make_variant_arm_options(base, kind);
        CHECK(opt.portfolio == (kind == VariantArmKind::Portfolio8 ? 8 : 1));
        CHECK(opt.pass_rollback);
        CHECK(opt.prune_unroutable == (kind == VariantArmKind::PruneUnroutable));
        CHECK(opt.parallel_astar == (kind == VariantArmKind::ParallelAstar));
        CHECK(opt.global_route == (kind == VariantArmKind::GlobalRoute));
    }
}

TEST_CASE("static board feature extraction and fixed table selection cover all profiles and caps",
          "[variant_portfolio]") {
    Board ml_fine = make_synthetic_board(/*layers=*/4, /*w=*/10000, /*h=*/10000, /*pads=*/24, /*pitch=*/500);
    const BoardStaticFeatures f1 = extract_board_static_features(ml_fine);
    CHECK(f1.copper_layers == 4);
    CHECK(f1.on_board_pads == 24);
    CHECK(f1.routable_nets == 12);
    CHECK(std::abs(f1.min_pad_pitch_um - 500.0) < 1e-3);
    CHECK(std::abs(f1.board_area_mm2 - 100.0) < 1e-3);
    CHECK(std::abs(f1.pad_density_per_cm2 - 24.0) < 1e-3);
    CHECK(std::abs(f1.net_density_per_cm2 - 12.0) < 1e-3);
    CHECK(std::abs(f1.pads_per_net - 2.0) < 1e-3);

    const StaticSelectorChoice c1 = select_variant_arms(f1, 0);
    CHECK(c1.profile_id == "multilayer_fine_pitch_dense");
    REQUIRE(c1.selected_arms.size() == 6);
    CHECK(c1.selected_arms[0] == VariantArmKind::Default);
    CHECK(c1.selected_arms[1] == VariantArmKind::PruneUnroutable);
    CHECK(c1.selected_arms[2] == VariantArmKind::PassRollback);
    CHECK(c1.omitted_arms.empty());

    const StaticSelectorChoice c1_cap = select_variant_arms(f1, 3);
    CHECK(c1_cap.profile_id == "multilayer_fine_pitch_dense");
    CHECK(c1_cap.selected_arms == std::vector<VariantArmKind>{VariantArmKind::Default, VariantArmKind::PruneUnroutable,
                                                              VariantArmKind::PassRollback});
    CHECK(c1_cap.omitted_arms.size() == 3);

    const StaticSelectorChoice c1_one = select_variant_arms(f1, 1);
    CHECK(c1_one.selected_arms == std::vector<VariantArmKind>{VariantArmKind::Default});
    CHECK(c1_one.omitted_arms.size() == 5);

    Board ml_std = make_synthetic_board(/*layers=*/4, /*w=*/50000, /*h=*/50000, /*pads=*/8, /*pitch=*/2540);
    const BoardStaticFeatures f2 = extract_board_static_features(ml_std);
    const StaticSelectorChoice c2 = select_variant_arms(f2, 0);
    CHECK(c2.profile_id == "multilayer_standard");
    CHECK(c2.selected_arms[0] == VariantArmKind::Default);
    CHECK(c2.selected_arms[1] == VariantArmKind::Portfolio8);

    Board two_fine = make_synthetic_board(/*layers=*/2, /*w=*/20000, /*h=*/20000, /*pads=*/8, /*pitch=*/600);
    const BoardStaticFeatures f3 = extract_board_static_features(two_fine);
    const StaticSelectorChoice c3 = select_variant_arms(f3, 0);
    CHECK(c3.profile_id == "two_layer_dense_or_fine");
    CHECK(c3.selected_arms[0] == VariantArmKind::Default);
    CHECK(c3.selected_arms[1] == VariantArmKind::PassRollback);

    Board two_sparse = make_synthetic_board(/*layers=*/2, /*w=*/80000, /*h=*/80000, /*pads=*/4, /*pitch=*/4000);
    const BoardStaticFeatures f4 = extract_board_static_features(two_sparse);
    const StaticSelectorChoice c4 = select_variant_arms(f4, 0);
    CHECK(c4.profile_id == "standard_fallback");
    CHECK(c4.selected_arms[0] == VariantArmKind::Default);

    Board no_outline = make_synthetic_board(/*layers=*/2, /*w=*/0, /*h=*/0, /*pads=*/4, /*pitch=*/2000,
                                            /*add_outline=*/false);
    const BoardStaticFeatures f5 = extract_board_static_features(no_outline);
    CHECK(f5.board_area_mm2 > 0.0);
    CHECK(f5.on_board_pads == 4);

    Pad off;
    off.ref = "OFF";
    off.pin = "1";
    off.net = 0;
    off.pos = {-5000.0, -5000.0};
    off.copper.push_back({0, Shape::circle(off.pos, 150.0)});
    two_sparse.pads.push_back(off);
    two_sparse.nets[0].pads.push_back(static_cast<int>(two_sparse.pads.size() - 1));
    const BoardStaticFeatures f4_off = extract_board_static_features(two_sparse);
    CHECK(f4_off.on_board_pads == 4);
}

TEST_CASE("variant_arm_better enforces deterministic total order", "[variant_portfolio]") {
    VariantArmReport a;
    a.index = 0;
    a.connections = 10;
    a.routed = 9;
    a.open_connections = 1;
    a.vias = 4;
    a.track_mm = 20.0;

    VariantArmReport more_routed = a;
    more_routed.index = 1;
    more_routed.routed = 10;
    more_routed.open_connections = 0;
    more_routed.vias = 10;
    more_routed.track_mm = 90.0;
    CHECK(variant_arm_better(more_routed, a));
    CHECK_FALSE(variant_arm_better(a, more_routed));

    VariantArmReport fewer_vias = a;
    fewer_vias.index = 2;
    fewer_vias.vias = 3;
    fewer_vias.track_mm = 99.0;
    CHECK(variant_arm_better(fewer_vias, a));
    CHECK_FALSE(variant_arm_better(a, fewer_vias));

    VariantArmReport shorter = a;
    shorter.index = 3;
    shorter.track_mm = 19.990;
    CHECK(variant_arm_better(shorter, a));
    CHECK_FALSE(variant_arm_better(a, shorter));

    VariantArmReport tie_hi = a;
    tie_hi.index = 4;
    tie_hi.track_mm = a.track_mm + 1e-7;  // within 1 um quantization
    CHECK(variant_arm_better(a, tie_hi));
    CHECK_FALSE(variant_arm_better(tie_hi, a));
    CHECK_FALSE(variant_arm_better(a, a));
}

TEST_CASE("conservative selector rejects unverified, violating, pad-losing, and regressing arms and reports oracle gap",
          "[variant_portfolio]") {
    StaticSelectorChoice choice;
    choice.profile_id = "multilayer_fine_pitch_dense";
    choice.max_arms = 0;
    choice.omitted_arms = {VariantArmKind::GlobalRoute};

    VariantArmReport base;
    base.kind = VariantArmKind::Default;
    base.verified = true;
    base.connections = 20;
    base.routed = 15;
    base.vias = 8;
    base.track_mm = 50.0;

    VariantArmReport unverified = base;
    unverified.kind = VariantArmKind::Portfolio8;
    unverified.verified = false;
    unverified.routed = 20;

    VariantArmReport violating = base;
    violating.kind = VariantArmKind::PassRollback;
    violating.verified = true;
    violating.violations = 2;
    violating.routed = 19;

    // The oracle can count this route. The selector must keep the original pad connection.
    VariantArmReport pad_losing = base;
    pad_losing.kind = VariantArmKind::PruneUnroutable;
    pad_losing.verified = true;
    pad_losing.violations = 0;
    pad_losing.lost_pad_connections = 1;
    pad_losing.routed = 18;

    VariantArmReport fewer = base;
    fewer.kind = VariantArmKind::ParallelAstar;
    fewer.verified = true;
    fewer.routed = 14;

    const VariantPortfolioReport rep =
        evaluate_variant_candidates({base, unverified, violating, pad_losing, fewer}, choice);
    CHECK(rep.winner_index == 0);
    CHECK(rep.winner_label == "default");
    CHECK(rep.default_routed == 15);
    CHECK(rep.winner_routed == 15);
    CHECK(rep.gain_over_default_connections == 0);
    CHECK(rep.oracle_index == 3);
    CHECK(rep.oracle_label == "prune_unroutable");
    CHECK(rep.oracle_routed == 18);
    CHECK(rep.oracle_gain_over_default_connections == 3);
    CHECK(rep.oracle_gap_connections == 3);
    REQUIRE(rep.rejected_arms.size() == 4);
    CHECK(rep.rejected_arms[0].rejection_reason == "unverified");
    CHECK(rep.rejected_arms[1].rejection_reason == "verifier_violation");
    CHECK(rep.rejected_arms[2].rejection_reason == "lost_pad_connection");
    CHECK(rep.rejected_arms[3].rejection_reason == "fewer_routed_connections");

    VariantArmReport clean_gain = base;
    clean_gain.kind = VariantArmKind::PassRollback;
    clean_gain.verified = true;
    clean_gain.routed = 17;
    clean_gain.vias = 7;
    clean_gain.track_mm = 48.5;

    const VariantPortfolioReport rep_win = evaluate_variant_candidates({base, clean_gain}, choice);
    CHECK(rep_win.winner_index == 1);
    CHECK(rep_win.winner_label == "pass_rollback");
    CHECK(rep_win.winner_routed == 17);
    CHECK(rep_win.gain_over_default_connections == 2);
    CHECK(rep_win.oracle_index == 1);
    CHECK(rep_win.oracle_gap_connections == 0);
    CHECK(rep_win.rejected_arms.empty());

    VariantArmReport tied_pad_loss = base;
    tied_pad_loss.kind = VariantArmKind::PruneUnroutable;
    tied_pad_loss.verified = true;
    tied_pad_loss.lost_pad_connections = 1;
    tied_pad_loss.vias = 8;
    tied_pad_loss.track_mm = 45.0;
    const VariantPortfolioReport rep_track_gap = evaluate_variant_candidates({base, tied_pad_loss}, choice);
    CHECK(rep_track_gap.winner_index == 0);
    CHECK(rep_track_gap.oracle_index == 1);
    CHECK(rep_track_gap.oracle_gap_connections == 0);
    CHECK(rep_track_gap.oracle_gap_vias == 0);
    CHECK(std::abs(rep_track_gap.oracle_gap_track_mm - 5.0) < 1e-6);

    VariantArmReport nan_track = base;
    nan_track.kind = VariantArmKind::PassRollback;
    nan_track.verified = true;
    nan_track.track_mm = std::numeric_limits<double>::quiet_NaN();
    const VariantPortfolioReport rep_nan = evaluate_variant_candidates({base, nan_track}, choice);
    CHECK(rep_nan.winner_index == 0);
    CHECK(rep_nan.arms[1].track_um_quantized == std::numeric_limits<long long>::max());

    VariantPortfolioReport esc_rep = rep;
    esc_rep.selector_profile = "prof\"\\\b\f\n\r\t\x01";
    const std::string json = variant_portfolio_report_json(esc_rep);
    CHECK_THAT(json, ContainsSubstring("\"selector_profile\": \"prof\\\"\\\\\\b\\f\\n\\r\\t\\u0001\""));
    CHECK_THAT(json, ContainsSubstring("\"winner_label\": \"default\""));
    CHECK_THAT(json, ContainsSubstring("\"oracle_label\": \"prune_unroutable\""));
    CHECK_THAT(json, ContainsSubstring("\"oracle_gap_connections\": 3"));
    CHECK_THAT(json, ContainsSubstring("\"rejected_arms\": ["));
    CHECK_THAT(json, ContainsSubstring("\"lost_pad_connection\""));
    CHECK_THAT(json, ContainsSubstring("\"omitted_arms\": [\"global_route\"]"));

    const VariantPortfolioReport empty_rep = evaluate_variant_candidates({}, choice);
    CHECK(empty_rep.evaluated_arms == 0);
    CHECK(empty_rep.winner_index == -1);
}

TEST_CASE("A verified variant takes priority over an invalid attempt 0", "[variant_portfolio]") {
    VariantArmReport base;
    base.verified = true;
    base.connections = 2;
    base.routed = 2;
    base.track_mm = 10.0;
    VariantArmReport clean = base;
    clean.kind = VariantArmKind::PassRollback;
    clean.index = 1;
    clean.vias = 2;
    clean.track_mm = 20.0;

    SECTION("Attempt 0 has a violation") { base.violations = 1; }
    SECTION("Attempt 0 has no verification") { base.verified = false; }
    SECTION("Attempt 0 stopped early") { base.stopped_early = true; }

    CHECK(variant_arm_better(clean, base));
    CHECK_FALSE(variant_arm_better(base, clean));
    const auto report = evaluate_variant_candidates({base, clean}, {});
    CHECK_FALSE(report.arms[0].eligible);
    CHECK(report.arms[1].eligible);
    CHECK(report.oracle_index == 1);
    CHECK(report.winner_index == report.oracle_index);
    REQUIRE(report.rejected_arms.size() == 1);
    CHECK(report.rejected_arms.front().index == 0);
    CHECK(report.rejected_arms.front().rejection_reason == (base.violations ? "verifier_violation" : "unverified"));
}

TEST_CASE("If no arm passes, the report identifies the reason for each rejection", "[variant_portfolio]") {
    VariantArmReport base;
    base.stopped_early = true;
    VariantArmReport other;
    other.kind = VariantArmKind::PassRollback;
    other.verified = true;
    other.violations = 1;
    const auto report = evaluate_variant_candidates({base, other}, {});
    REQUIRE(report.arms.size() == 2);
    CHECK(report.winner_index == -1);
    CHECK(report.oracle_index == -1);
    CHECK_FALSE(report.arms[0].selected);
    CHECK_FALSE(report.arms[1].selected);
    CHECK_FALSE(report.arms[0].eligible);
    CHECK_FALSE(report.arms[1].eligible);
    REQUIRE(report.rejected_arms.size() == 2);
    CHECK(report.rejected_arms[0].rejection_reason == "unverified");
    CHECK(report.rejected_arms[1].rejection_reason == "verifier_violation");
}

TEST_CASE("A live stop or a job deadline prevents further attempts", "[variant_portfolio]") {
    const Board board = read_dsn(make_dsn(simple_two_net_board()));
    LiveViewServer stop;
    RouterOptions opt;
    opt.threads = 1;
    std::chrono::steady_clock::time_point now{};
    SECTION("A live stop applies to the full job") {
        opt.live_stop_source = &stop;
        opt.progress = [&](const Progress& p) {
            if (p.phase == "done") stop.request_stop();
        };
    }
    SECTION("The first attempt uses the full time limit") {
        opt.time_limit_s = 1;
        opt.profile_clock = [&] { return now; };
        opt.progress = [&](const Progress& p) {
            if (p.phase == "done") now += std::chrono::seconds(2);
        };
    }
    const auto run = route_variant_portfolio(board, opt);
    REQUIRE(run.report.arms.size() == 1);
    CHECK(run.report.omitted_arms.size() == 5);
    CHECK(run.result.stopped_early);
    if (opt.time_limit_s > 0) CHECK_FALSE(run.result.time_limit_phase.empty());
    CHECK(verify_routes(board, run.result, opt).empty());
    for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni)
        CHECK(copper_connected(board, run.result, ni));
}

TEST_CASE("A failed self-check disqualifies attempt zero even when clearance passes", "[variant_portfolio]") {
    const Board board = read_dsn(make_dsn(simple_two_net_board()));
    RouterOptions opt;
    opt.threads = 1;
    auto incumbent = route_board(board, opt);
    REQUIRE(verify_routes(board, incumbent, opt).empty());
    incumbent.work.self_check.occupancy = 1;

    VariantPortfolioOptions variants;
    variants.explicit_arms = {VariantArmKind::PassRollback};
    const auto run = select_route_variants(board, opt, incumbent, variants);
    REQUIRE(run.report.arms.size() == 2);
    CHECK(run.report.arms[0].rejection == VariantRejection::Unverified);
    CHECK(run.report.winner_index == 1);
    CHECK(run.report.oracle_index == 1);
    CHECK(run.result.work.self_check.failures() == 0);
    CHECK(verify_routes(board, run.result, opt).empty());
    CHECK(copper_connected(board, run.result, 0));
    CHECK(copper_connected(board, run.result, 1));

    variants.max_arms = 1;
    CHECK_THROWS_AS(select_route_variants(board, opt, std::move(incumbent), variants), std::runtime_error);
}

TEST_CASE("A verified variant can complete a partial route", "[variant_portfolio]") {
    const Board board = read_dsn(make_dsn(simple_two_net_board()));
    RouterOptions opt;
    opt.threads = 1;
    auto partial = route_board(board, opt);
    REQUIRE(partial.connections_routed == 2);
    partial.nets[0].wires.clear();
    partial.nets[0].vias.clear();
    --partial.connections_routed;
    REQUIRE_FALSE(copper_connected(board, partial, 0));
    VariantPortfolioOptions variants;
    variants.explicit_arms = {VariantArmKind::Default, VariantArmKind::PassRollback, VariantArmKind::GlobalRoute};
    const auto run = select_route_variants(board, opt, std::move(partial), variants);
    REQUIRE(run.report.winner_index == 1);
    CHECK(run.report.gain_over_default_connections == 1);
    CHECK(run.report.oracle_gap_connections == 0);
    CHECK(verify_routes(board, run.result, opt).empty());
    CHECK(copper_connected(board, run.result, 0));
    CHECK(copper_connected(board, run.result, 1));
    variants.max_arms = 1;
    CHECK_THROWS_AS(select_route_variants(board, opt, RouteResult{}, variants), std::runtime_error);
    variants.explicit_arms = {static_cast<VariantArmKind>(42)};
    CHECK_THROWS_AS(route_variant_portfolio(board, opt, variants), std::invalid_argument);
}

TEST_CASE("count_lost_pad_connections detects broken pad connectivity on real routed copper", "[variant_portfolio]") {
    const Board board = read_dsn(make_dsn(three_pad_and_two_pad_board()));
    RouterOptions opt;
    opt.threads = 1;
    const RouteResult baseline = route_board(board, opt);
    REQUIRE(verify_routes(board, baseline, opt).empty());
    REQUIRE(baseline.connections_routed == baseline.connections);
    for (int ni = 0; ni < static_cast<int>(board.nets.size()); ++ni) {
        REQUIRE(copper_connected(board, baseline, ni));
    }

    CHECK(count_lost_pad_connections(board, baseline, baseline) == 0);

    RouteResult drop_nb = baseline;
    const int nb = board.net_index("NB");
    REQUIRE(nb >= 0);
    drop_nb.nets[static_cast<std::size_t>(nb)].wires.clear();
    drop_nb.nets[static_cast<std::size_t>(nb)].vias.clear();
    CHECK(count_lost_pad_connections(board, baseline, drop_nb) == 1);

    // Net NA connects three pads. Net NB connects two pads.
    RouteResult drop_all = drop_nb;
    const int na = board.net_index("NA");
    REQUIRE(na >= 0);
    drop_all.nets[static_cast<std::size_t>(na)].wires.clear();
    drop_all.nets[static_cast<std::size_t>(na)].vias.clear();
    CHECK(count_lost_pad_connections(board, baseline, drop_all) == 3);

    RouteResult only_nb = baseline;
    only_nb.nets[static_cast<std::size_t>(na)].wires.clear();
    only_nb.nets[static_cast<std::size_t>(na)].vias.clear();
    CHECK(count_lost_pad_connections(board, only_nb, baseline) == 0);

    Board empty_board;
    CHECK(count_lost_pad_connections(empty_board, RouteResult{}, RouteResult{}) == 0);
}

TEST_CASE("route_variant_portfolio guarantees attempt-0 byte-identity, 1t == 4t determinism, and non-regression",
          "[variant_portfolio]") {
    const Board simple_board = read_dsn(make_dsn(simple_two_net_board()));
    RouterOptions opt1;
    opt1.threads = 1;
    const RouteResult default_simple = route_board(simple_board, opt1);
    const std::string default_simple_ses = render_ses(simple_board, default_simple);

    VariantPortfolioOptions cap1;
    cap1.max_arms = 1;
    const VariantPortfolioRun simple_cap1 = route_variant_portfolio(simple_board, opt1, cap1);
    CHECK(simple_cap1.report.evaluated_arms == 1);
    CHECK(simple_cap1.report.omitted_arms.size() == 5);
    CHECK(simple_cap1.report.winner_index == 0);
    CHECK(render_ses(simple_board, simple_cap1.result) == default_simple_ses);

    const VariantPortfolioRun simple_full = route_variant_portfolio(simple_board, opt1);
    CHECK(simple_full.report.evaluated_arms == 6);
    CHECK(simple_full.report.winner_index == 0);
    CHECK(simple_full.report.winner_routed >= default_simple.connections_routed);
    CHECK(verify_routes(simple_board, simple_full.result, opt1).empty());
    CHECK(render_ses(simple_board, simple_full.result) == default_simple_ses);
    for (int ni = 0; ni < static_cast<int>(simple_board.nets.size()); ++ni) {
        CHECK(copper_connected(simple_board, simple_full.result, ni));
    }

    const Board bus_board = read_dsn(make_dsn(crossing_bus_board()));
    const RouteResult default_bus = route_board(bus_board, opt1);
    const std::string default_bus_ses = render_ses(bus_board, default_bus);

    const VariantPortfolioRun bus_cap1 = route_variant_portfolio(bus_board, opt1, cap1);
    CHECK(render_ses(bus_board, bus_cap1.result) == default_bus_ses);

    RouterOptions opt4 = opt1;
    opt4.threads = 4;
    const VariantPortfolioRun bus_1t = route_variant_portfolio(bus_board, opt1);
    const VariantPortfolioRun bus_4t = route_variant_portfolio(bus_board, opt4);

    CHECK(render_ses(bus_board, bus_1t.result) == render_ses(bus_board, bus_4t.result));
    CHECK(bus_1t.report.selector_profile == bus_4t.report.selector_profile);
    CHECK(bus_1t.report.winner_index == bus_4t.report.winner_index);
    CHECK(bus_1t.report.winner_label == bus_4t.report.winner_label);
    CHECK(bus_1t.report.oracle_index == bus_4t.report.oracle_index);
    CHECK(bus_1t.report.oracle_gap_connections == bus_4t.report.oracle_gap_connections);
    CHECK(bus_1t.report.winner_routed >= default_bus.connections_routed);
    CHECK(bus_1t.report.gain_over_default_connections >= 0);
    CHECK(verify_routes(bus_board, bus_1t.result, opt1).empty());
    for (int ni = 0; ni < static_cast<int>(bus_board.nets.size()); ++ni) {
        CHECK(copper_connected(bus_board, bus_1t.result, ni));
    }
    REQUIRE(bus_1t.report.arms.size() == bus_4t.report.arms.size());
    for (std::size_t i = 0; i < bus_1t.report.arms.size(); ++i) {
        CHECK(bus_1t.report.arms[i].label == bus_4t.report.arms[i].label);
        CHECK(bus_1t.report.arms[i].routed == bus_4t.report.arms[i].routed);
        CHECK(bus_1t.report.arms[i].violations == bus_4t.report.arms[i].violations);
        CHECK(bus_1t.report.arms[i].lost_pad_connections == bus_4t.report.arms[i].lost_pad_connections);
        CHECK(bus_1t.report.arms[i].vias == bus_4t.report.arms[i].vias);
        CHECK(bus_1t.report.arms[i].track_um_quantized == bus_4t.report.arms[i].track_um_quantized);
        CHECK(bus_1t.report.arms[i].expansions == bus_4t.report.arms[i].expansions);
        CHECK(bus_1t.report.arms[i].rejection_reason == bus_4t.report.arms[i].rejection_reason);
    }
}

TEST_CASE("route_variant_portfolio handles explicit arms, cancellation, log callback, and max_expansions rejection",
          "[variant_portfolio]") {
    const Board board = read_dsn(make_dsn(simple_two_net_board()));

    std::vector<std::string> logs;
    RouterOptions opt;
    opt.threads = 1;
    opt.log = [&](const std::string& msg) { logs.push_back(msg); };
    VariantPortfolioOptions vp_opt;
    vp_opt.explicit_arms = {VariantArmKind::PassRollback, VariantArmKind::PassRollback,
                            VariantArmKind::PruneUnroutable};
    const VariantPortfolioRun explicit_run = route_variant_portfolio(board, opt, vp_opt);
    CHECK(explicit_run.report.evaluated_arms == 3);
    CHECK(explicit_run.report.omitted_arms.size() == 3);
    CHECK_FALSE(logs.empty());
    CHECK_THAT(logs.back(), ContainsSubstring("variant_portfolio:"));

    // A cancel request prevents further attempts.
    std::atomic<int> polls{0};
    RouterOptions cancel_opt;
    cancel_opt.threads = 1;
    cancel_opt.cancel = [&]() { return polls.fetch_add(1, std::memory_order_relaxed) >= 1; };
    VariantPortfolioOptions cancel_vp;
    cancel_vp.explicit_arms = {VariantArmKind::PassRollback};
    const VariantPortfolioRun cancelled_run = route_variant_portfolio(board, cancel_opt, cancel_vp);
    CHECK(cancelled_run.report.winner_index == 0);
    CHECK(cancelled_run.result.stopped_early);
    REQUIRE(cancelled_run.report.arms.size() == 1);
    REQUIRE_FALSE(cancelled_run.report.omitted_arms.empty());
    CHECK(cancelled_run.report.omitted_arms.front() == "pass_rollback");

    // A single-thread expansion limit excludes the parallel portfolio.
    RouterOptions cap_opt;
    cap_opt.threads = 1;
    cap_opt.max_expansions = 1000000;
    VariantPortfolioOptions cap_vp;
    cap_vp.explicit_arms = {VariantArmKind::Portfolio8};
    const VariantPortfolioRun capped_run = route_variant_portfolio(board, cap_opt, cap_vp);
    CHECK(capped_run.report.winner_index == 0);
    REQUIRE(capped_run.report.arms.size() == 2);
    CHECK_FALSE(capped_run.report.arms[1].verified);
    CHECK(capped_run.report.arms[1].rejection_reason == "unverified");
}

TEST_CASE("CLI --variant-portfolio runs deterministically and writes variant_portfolio JSON report",
          "[variant_portfolio][cli]") {
    TempDir tmp;
    const std::string dsn = tmp.file("simple.dsn", make_dsn(simple_two_net_board()));
    fs::create_directories(tmp.path / "def");
    fs::create_directories(tmp.path / "vp1");
    fs::create_directories(tmp.path / "vp4");
    const std::string ses_def = (tmp.path / "def" / "out.ses").string();
    const std::string ses_1t = (tmp.path / "vp1" / "out.ses").string();
    const std::string ses_4t = (tmp.path / "vp4" / "out.ses").string();
    const std::string rep_def = tmp.at("default.json");
    const std::string rep_1t = tmp.at("vp_1t.json");
    const std::string rep_4t = tmp.at("vp_4t.json");

    {
        std::ostringstream out, err;
        CHECK(run_cli({"--input", dsn, "--output", ses_def, "--report", rep_def, "--threads", "1"}, out, err) == 0);
    }
    {
        std::ostringstream out, err;
        CHECK(run_cli({"--input", dsn, "--output", ses_1t, "--report", rep_1t, "--threads", "1",
                       "--variant-portfolio", "--portfolio", "1"},
                      out, err) == 0);
    }
    {
        std::ostringstream out, err;
        CHECK(run_cli({"--input", dsn, "--output", ses_4t, "--report", rep_4t, "--threads", "4",
                       "--variant-portfolio", "--checkpoint"},
                      out, err) == 0);
    }

    const std::string def_bytes = read_file_text(ses_def);
    const std::string vp1_bytes = read_file_text(ses_1t);
    const std::string vp4_bytes = read_file_text(ses_4t);
    REQUIRE_FALSE(def_bytes.empty());
    CHECK(vp1_bytes == def_bytes);
    CHECK(vp1_bytes == vp4_bytes);

    for (const auto& path : {rep_def, rep_1t, rep_4t}) {
        const auto text = read_file_text(path);
        detail::JsonValue root;
        std::string error;
        const bool parsed = detail::StrictJsonParser(text).parse(root, error);
        INFO(error);
        REQUIRE(parsed);
        if (path == rep_def) {
            CHECK_FALSE(root.obj_val.contains("variant_portfolio"));
            continue;
        }
        const auto& report = root.obj_val.at("variant_portfolio").obj_val;
        CHECK_FALSE(report.at("selector_profile").str_val.empty());
        CHECK(report.at("board_features").obj_val.at("copper_layers").int_val == 2);
        CHECK(report.at("winner_label").str_val == "default");
        CHECK(report.at("oracle_gap_connections").int_val == 0);
        CHECK(report.at("evaluated_arms").int_val == 6);
        CHECK(report.at("arms").arr_val.size() == 6);
        CHECK(report.at("winner_routed").int_val == root.obj_val.at("connections_routed").int_val);
    }
}

TEST_CASE("The CLI rejects variant conflicts before it reads the board or plan", "[variant_portfolio][cli]") {
    TempDir tmp;
    const std::vector<std::vector<std::string>> conflicts{
        {"--portfolio", "2"}, {"--pass-rollback"}, {"--no-pass-rollback"}, {"--prune-unroutable"},
        {"--parallel-astar"}, {"--global-route"}, {"--plan", tmp.at("missing.json")}, {"--autoroute"},
        {"--bus-lane-orders"}, {"--resume", tmp.at("missing.json")}, {"--save-plan", tmp.at("plan.json")},
        {"--replay-wave", tmp.at("wave.bin")}};
    for (const auto& conflict : conflicts) {
        CAPTURE(conflict.front());
        std::vector<std::string> args{"--input", tmp.at("missing.dsn"), "--output", tmp.at("out.ses"),
                                      "--variant-portfolio"};
        args.insert(args.end(), conflict.begin(), conflict.end());
        std::ostringstream out, err;
        CHECK(run_cli(args, out, err) == 64);
        CHECK(err.str() == "error: --variant-portfolio conflicts with " + conflict.front() + "\n");
    }
}

TEST_CASE("The GUI keeps the verified portfolio off until the user selects it", "[variant_portfolio][gui_model]") {
    GuiOptionState state;
    state.set_string("input", "board.dsn");
    state.set_string("output", "board.ses");
    const auto enabled = [&] {
        const auto args = gui_build_cli_args(state);
        return std::count(args.begin(), args.end(), "--variant-portfolio");
    };
    CHECK(enabled() == 0);
    state.set_bool("variant_portfolio", true);
    CHECK(enabled() == 1);
    CHECK_FALSE(gui_has_validation_errors(gui_validate_state(state)));
    state.set_int("portfolio", 8);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_int("portfolio", 1);
    state.set_bool("pass_rollback", false);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_bool("pass_rollback", true);
    state.set_bool("prune_unroutable", true);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_bool("prune_unroutable", false);
    state.set_string("plan", "plan.json");
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
}
