// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_sha256.hpp"

#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"
#include "kicad_drc.hpp"
#include "native_plan.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string repo_path(const std::string& rel) { return std::string(KR_SOURCE_DIR) + "/" + rel; }

struct SyntheticBoardOpts {
    bool four_layer = true;
    bool include_stackup = true;
    bool load_on_back = false;
    bool include_ref_planes = false;
    bool include_ref_slot = false;
    bool include_return_via = false;
    bool include_mid_obstacle = false;
    bool include_keepout_wall = false;
    bool include_keepout_vias = false;
    bool numeric_nets = false;
    bool use_arc_and_poly_edge = false;
    double board_w_mm = 30.0;
    double board_h_mm = 16.0;
    double src_y_p_mm = 8.0;
    double src_y_n_mm = 8.5;
    double dst_y_p_mm = 8.0;
    double dst_y_n_mm = 8.5;
};

std::string make_synthetic_pair_pcb(const SyntheticBoardOpts& o) {
    std::ostringstream os;
    os << "(kicad_pcb\n";
    os << "\t(version " << (o.numeric_nets ? 20240108 : 20260206) << ")\n";
    os << "\t(generator \"pcbnew\")\n";
    os << "\t(generator_version \"10.0\")\n";
    os << "\t(general (thickness 1.6))\n";
    os << "\t(layers\n";
    os << "\t\t(0 \"F.Cu\" signal)\n";
    if (o.four_layer) {
        os << "\t\t(4 \"In1.Cu\" power \"GND\")\n";
        os << "\t\t(6 \"In2.Cu\" power \"GND2\")\n";
    }
    os << "\t\t(2 \"B.Cu\" signal)\n";
    os << "\t\t(25 \"Edge.Cuts\" user)\n";
    os << "\t)\n";
    os << "\t(setup\n";
    if (o.include_stackup) {
        os << "\t\t(stackup\n";
        os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
        if (o.four_layer) {
            os << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n";
            os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.0175))\n";
            os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (material \"FR4\") (thickness 1.25) (epsilon_r 4.4))\n";
            os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.0175))\n";
            os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n";
        } else {
            os << "\t\t\t(layer \"dielectric 1\" (type \"core\") (material \"FR4\") (thickness 1.53) (epsilon_r 4.4))\n";
        }
        os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
        os << "\t\t)\n";
    }
    os << "\t\t(pad_to_mask_clearance 0)\n";
    os << "\t)\n";

    if (o.numeric_nets) {
        os << "\t(net 0 \"\")\n";
        os << "\t(net 1 \"PAIR_P\")\n";
        os << "\t(net 2 \"PAIR_N\")\n";
        os << "\t(net 3 \"GND\")\n";
        os << "\t(net 4 \"OBS\")\n";
    }

    auto net_field = [&](int id, const char* name) -> std::string {
        if (o.numeric_nets) return "(net " + std::to_string(id) + " \"" + name + "\")";
        return std::string("(net \"") + name + "\")";
    };

    // Source U1 on F.Cu at x=5 mm
    os << "\t(footprint \"Test:SRC\"\n";
    os << "\t\t(layer \"F.Cu\")\n";
    os << "\t\t(at 5 0)\n";
    os << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n";
    os << "\t\t(pad \"1\" smd rect (at 0 " << o.src_y_p_mm << ") (size 0.5 0.25) (layers \"F.Cu\" \"F.Mask\") "
       << net_field(1, "PAIR_P") << " (die_delay 1.5) (uuid \"10000000-0000-4000-8000-000000000001\"))\n";
    os << "\t\t(pad \"2\" smd rect (at 0 " << o.src_y_n_mm << ") (size 0.5 0.25) (layers \"F.Cu\" \"F.Mask\") "
       << net_field(2, "PAIR_N") << " (die_delay 1.5) (uuid \"10000000-0000-4000-8000-000000000002\"))\n";
    os << "\t)\n";

    // Load J1 at x=(board_w - 5) mm on F.Cu or B.Cu
    const double dst_x = o.board_w_mm - 5.0;
    const char* dst_layer = o.load_on_back ? "B.Cu" : "F.Cu";
    os << "\t(footprint \"Test:DST\"\n";
    os << "\t\t(layer \"" << dst_layer << "\")\n";
    os << "\t\t(at " << dst_x << " 0)\n";
    os << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\"))\n";
    os << "\t\t(pad \"1\" smd rect (at 0 " << o.dst_y_p_mm << ") (size 0.5 0.25) (layers \"" << dst_layer
       << "\") " << net_field(1, "PAIR_P") << " (uuid \"10000000-0000-4000-8000-000000000003\"))\n";
    os << "\t\t(pad \"2\" smd rect (at 0 " << o.dst_y_n_mm << ") (size 0.5 0.25) (layers \"" << dst_layer
       << "\") " << net_field(2, "PAIR_N") << " (uuid \"10000000-0000-4000-8000-000000000004\"))\n";
    os << "\t)\n";

    if (o.include_mid_obstacle) {
        const double mid_x = o.board_w_mm * 0.5;
        os << "\t(footprint \"Test:OBS\"\n";
        os << "\t\t(layer \"F.Cu\")\n";
        os << "\t\t(at " << mid_x << " 8.25)\n";
        os << "\t\t(property \"Reference\" \"R9\" (at 0 0 0) (layer \"F.SilkS\"))\n";
        os << "\t\t(pad \"1\" smd rect (at 0 0) (size 2.0 2.0) (layers \"F.Cu\") " << net_field(4, "OBS")
           << " (uuid \"10000000-0000-4000-8000-000000000005\"))\n";
        os << "\t)\n";
    }

    if (o.include_return_via) {
        const double mid_x = o.board_w_mm * 0.5;
        os << "\t(via (at " << mid_x << " 6.0) (size 0.5) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") "
           << (o.numeric_nets ? "(net 3)" : "(net \"GND\")")
           << " (uuid \"10000000-0000-4000-8000-000000000006\"))\n";
    }

    if (o.include_keepout_wall) {
        const double mid_x = o.board_w_mm * 0.5;
        os << "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"10000000-0000-4000-8000-000000000007\")\n";
        os << "\t\t(keepout (tracks not_allowed) (vias " << (o.include_keepout_vias ? "not_allowed" : "allowed")
           << ") (pads allowed) (copperpour allowed) (footprints allowed))\n";
        os << "\t\t(polygon (pts (xy " << (mid_x - 1.0) << " 1) (xy " << (mid_x + 1.0) << " 1) (xy "
           << (mid_x + 1.0) << " " << (o.board_h_mm - 1.0) << ") (xy " << (mid_x - 1.0) << " "
           << (o.board_h_mm - 1.0) << ")))\n";
        os << "\t)\n";
    }

    if (o.include_ref_planes && o.four_layer) {
        const std::string gnd_zone_net = o.numeric_nets ? "(net 3) (net_name \"GND\")" : "(net \"GND\")";
        os << "\t(zone " << gnd_zone_net << " (layer \"In1.Cu\") (uuid \"10000000-0000-4000-8000-000000000008\")\n";
        os << "\t\t(polygon (pts (xy 2 2) (xy " << (o.board_w_mm - 2.0) << " 2) (xy " << (o.board_w_mm - 2.0) << " "
           << (o.board_h_mm - 2.0) << ") (xy 2 " << (o.board_h_mm - 2.0) << ")))\n";
        if (o.include_ref_slot) {
            // Slot in the middle y=[6..10] leaving continuous plane along y=[2..5.5]
            os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 2 2) (xy " << (o.board_w_mm - 2.0)
               << " 2) (xy " << (o.board_w_mm - 2.0) << " 5.5) (xy 2 5.5)))\n";
            os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 2 5.5) (xy 11 5.5) (xy 11 "
               << (o.board_h_mm - 2.0) << ") (xy 2 " << (o.board_h_mm - 2.0) << ")))\n";
            os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 19 5.5) (xy " << (o.board_w_mm - 2.0)
               << " 5.5) (xy " << (o.board_w_mm - 2.0) << " " << (o.board_h_mm - 2.0) << ") (xy 19 "
               << (o.board_h_mm - 2.0) << ")))\n";
        } else {
            os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 2 2) (xy " << (o.board_w_mm - 2.0)
               << " 2) (xy " << (o.board_w_mm - 2.0) << " " << (o.board_h_mm - 2.0) << ") (xy 2 "
               << (o.board_h_mm - 2.0) << ")))\n";
        }
        os << "\t)\n";
        os << "\t(zone " << gnd_zone_net << " (layer \"In2.Cu\") (uuid \"10000000-0000-4000-8000-000000000009\")\n";
        os << "\t\t(polygon (pts (xy 2 2) (xy " << (o.board_w_mm - 2.0) << " 2) (xy " << (o.board_w_mm - 2.0) << " "
           << (o.board_h_mm - 2.0) << ") (xy 2 " << (o.board_h_mm - 2.0) << ")))\n";
        os << "\t\t(filled_polygon (layer \"In2.Cu\") (pts (xy 2 2) (xy " << (o.board_w_mm - 2.0)
           << " 2) (xy " << (o.board_w_mm - 2.0) << " " << (o.board_h_mm - 2.0) << ") (xy 2 "
           << (o.board_h_mm - 2.0) << ")))\n";
        os << "\t)\n";
    }

    // Board outline
    if (o.use_arc_and_poly_edge) {
        os << "\t(gr_poly (pts (xy 1 1) (xy " << (o.board_w_mm - 1.0) << " 1) (xy " << (o.board_w_mm - 1.0) << " "
           << (o.board_h_mm - 1.0) << ") (xy 1 " << (o.board_h_mm - 1.0)
           << ")) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        // Decorative small mounting cutout arc/circle far from signal path to exercise Edge.Cuts parsers
        os << "\t(gr_circle (center 2.5 2.5) (end 2.7 2.5) (width 0.1) (layer \"Edge.Cuts\"))\n";
        os << "\t(gr_arc (start 2 14) (mid 2.3 14.3) (end 2.6 14) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
    } else {
        os << "\t(gr_rect (start 1 1) (end " << (o.board_w_mm - 1.0) << " " << (o.board_h_mm - 1.0)
           << ") (stroke (width 0.1) (type default)) (layer \"Edge.Cuts\"))\n";
    }
    os << "\t(embedded_fonts no)\n";
    os << ")\n";
    return os.str();
}

DiffPairIntent make_pair_intent(const std::string& name = "PAIR", const std::string& np = "PAIR_P",
                                const std::string& nn = "PAIR_N", double w_um = 200.0, double g_um = 200.0) {
    DiffPairIntent intent;
    intent.name = name;
    intent.net_p = np;
    intent.net_n = nn;
    intent.preferred_width_um = w_um;
    intent.preferred_gap_um = g_um;
    return intent;
}

DiffPairIntent mirrored_pair(bool vertical) {
    auto pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200, vertical ? 400 : 300);
    pair.allowed_layers = {"F.Cu", "B.Cu"};
    pair.reference_layers = {"In1.Cu", "In2.Cu"};
    pair.reference_nets = {"GND"};
    pair.budgets.skew_limit_um = 2000;
    pair.budgets.skew_limit_ps = 15;
    pair.budgets.uncoupled_length_limit_um = 2100;
    return pair;
}

KiCadPcb crossover_board(bool vertical = false) {
    const auto name = vertical ? "staggered-vertical" : "staggered-corridor";
    return read_kicad_pcb_file(repo_path(std::string("tests/fixtures/") + name + ".kicad_pcb"));
}

void check_refusal(const RoutedDiffPairResult& result) {
    REQUIRE_FALSE(result.routed);
    REQUIRE_FALSE(result.refusal_reasons.empty());
    CHECK(result.segments_p.empty());
    CHECK(result.segments_n.empty());
    CHECK(result.vias_p.empty());
    CHECK(result.vias_n.empty());
    CHECK(result.paired_vias.empty());
}

}  // namespace

TEST_CASE("A staggered crossover needs a joint plan stage", "[diff_pair][item851]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--input", "pair.dsn", "--output", "pair.ses", "--diff-staggered-crossover"}, out, err) == kExitUsage);
    CHECK_THAT(err.str(), ContainsSubstring("requires a joint diff_pairs stage"));
}

TEST_CASE("Staggered vias close two mirrored layouts without changing pins or heading", "[diff_pair][item851]") {
    const bool vertical = GENERATE(false, true);
    const auto pcb = crossover_board(vertical);
    auto pair = mirrored_pair(vertical);
    DiffPairRouteOptions opt;
    opt.max_expansions = 30000;
    CHECK_FALSE(opt.staggered_crossover);
    for (const auto strategy : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
        opt.strategy = strategy;
        const auto control = route_diff_pair(pcb, pair, {}, opt);
        check_refusal(control);
        CHECK(control.expansions <= opt.max_expansions);
    }

    opt.strategy = DiffPairStrategy::Joint;
    opt.staggered_crossover = true;
    std::string text;
    const auto result = route_diff_pair(pcb, pair, {}, opt, &text);
    INFO((result.refusal_reasons.empty() ? "" : result.refusal_reasons.front()));
    REQUIRE(result.routed);
    CHECK(result.expansions <= opt.max_expansions);
    REQUIRE(result.paired_vias.size() == 1);
    const auto& via = result.paired_vias.front();
    REQUIRE(via.staggered_crossover);
    CHECK(via.return_path_checked);
    CHECK(via.return_path_ok);
    CHECK(via.transition_permitted);
    const Vec2 forward = vertical ? Vec2{0, 1} : Vec2{1, 0};
    CHECK(dot(via.pos_n_um - via.pos_p_um, forward) == Approx(vertical ? -1702.0 : 1654.0));
    for (const auto* segments : {&result.segments_p, &result.segments_n}) {
        REQUIRE_FALSE(segments->empty());
        CHECK(segments->front().layer == "F.Cu");
        CHECK(segments->back().layer == "B.Cu");
        for (const auto& seg : *segments) {
            CHECK(dot(seg.end_um - seg.start_um, forward) > 0);
            CHECK(seg.net_name == (segments == &result.segments_p ? pair.net_p : pair.net_n));
        }
    }
    const auto& m = result.metrics;
    CHECK(m.endpoints_connected);
    CHECK(m.polarity_preserved);
    CHECK(m.all_via_transitions_permitted);
    CHECK(m.return_path_gap_count == 0);
    CHECK(m.unpaired_via_count == 0);
    CHECK(m.combined_parallel_fraction > 0.8);
    CHECK(m.max_longest_uncoupled_um <= *pair.budgets.uncoupled_length_limit_um);
    const double length = (vertical ? 12000 : 16000) + (std::sqrt(2.0) - 1) * (vertical ? 600 : 604);
    CHECK(m.leg_p_length_um == Approx(length));
    CHECK(m.leg_n_length_um == Approx(length));
    REQUIRE(m.signed_delay_skew_ps);
    CHECK(std::abs(*m.signed_delay_skew_ps) > 0.1);
    CHECK(std::abs(*m.signed_delay_skew_ps) < *pair.budgets.skew_limit_ps);
    const auto readback = read_kicad_pcb(text);
    CHECK(check_pair_atomicity_invariant(readback, {pair}));
    CHECK(readback.vias_on_net(pair.net_p).size() == 1);
    CHECK(readback.vias_on_net(pair.net_n).size() == 1);
    const auto report = inspect_diff_pair(readback, pair);
    CHECK(report.delay_p.via_delay_ps > 0);
    CHECK(report.delay_n.via_delay_ps > 0);
    CHECK(report.check_length_skew.status == CheckStatus::Pass);
    CHECK(report.check_delay_skew.status == CheckStatus::Pass);
    CHECK(report.check_uncoupled_length.status == CheckStatus::Pass);

    // Equal final lengths still have a mismatch at the staggered vias.
    pair.budgets.skew_limit_um = 1;
    const auto rejected = route_diff_pair(pcb, pair, {}, opt);
    check_refusal(rejected);
    CHECK_THAT(rejected.refusal_reasons.front(), ContainsSubstring("length skew"));
}

TEST_CASE("A staggered crossover passes native verification and KiCad readback", "[diff_pair][item851][live851]") {
    const bool vertical = GENERATE(false, true);
    const auto pcb = crossover_board(vertical);
    KiCadDesignRules rules;
    auto& defaults = rules.net_classes.emplace_back();
    defaults.name = "Default";
    defaults.via_diameter_um = 500;
    defaults.via_drill_um = 300;
    const auto model = make_native_board_for_routing(read_kicad_input(pcb.raw_text, "pair"), rules);
    const auto& board = model.board;
    NativePlanInputs inputs{pcb, rules, {}, {}};
    inputs.diff_staggered_crossover = true;
    DiffPairsStageParams params;
    auto& spec = params.pair_rules.emplace_back();
    spec.name = "PAIR";
    spec.width_um = 200;
    spec.gap_um = vertical ? 400 : 300;
    spec.path = {{{"U1-1", "U1-2"}}, {{"U2-1", "U2-2"}}};
    std::string session, routed;
    for (int threads : {1, 4}) {
        auto options = model.options();
        options.threads = threads;
        RouteResult copper;
        copper.nets.resize(board.nets.size());
        PlanStageContext ctx{board, options, copper};
        PlanStageOutcome out;
        std::set<std::string> keep;
        auto text = pcb.raw_text;
        apply_native_stage({"pair", PlanStageKind::DiffPairs, true, true, false, params},
                           ctx, inputs, keep, text, out);
        INFO(out.error);
        REQUIRE(out.ok);
        CHECK(verify_routes(board, copper, options).empty());
        for (const auto* net : {"PAIR_P", "PAIR_N"}) {
            const int ni = board.net_index(net);
            REQUIRE(ni >= 0);
            CHECK(copper_connected(board, copper, ni));
            CHECK(copper.nets[ni].vias.size() == 1);
        }
        std::ostringstream ses;
        write_ses(ses, board, copper, "pair.ses", "pair.dsn");
        if (threads == 1) {
            session = ses.str();
            routed = text;
        } else {
            CHECK(session == ses.str());
            CHECK(routed == text);
        }
    }
    krtest::check_kicad_drc(vertical ? "hr_vertical851" : "hr_corridor851", routed, true);
}

TEST_CASE("The staggered transition respects via, return and phase limits", "[diff_pair][item851]") {
    auto pcb = crossover_board();
    auto pair = mirrored_pair(false);
    DiffPairRouteOptions opt;
    opt.staggered_crossover = true;
    SECTION("Same order needs only the ordinary paired transition") {
        auto text = pcb.raw_text;
        const auto load = text.find("(at 18 3)");
        text.replace(text.find("(at 0 -0.25)", load), 12, "(at 0 0.25)");
        text.replace(text.find("(at 0 0.25)", load), 11, "(at 0 -0.25)");
        const auto control = read_kicad_pcb(text);
        const auto ordinary = route_diff_pair(control, pair, {});
        const auto result = route_diff_pair(control, pair, {}, opt);
        REQUIRE(ordinary.routed);
        REQUIRE(result.routed);
        REQUIRE(result.paired_vias.size() == 1);
        CHECK_FALSE(result.paired_vias.front().staggered_crossover);
        CHECK(result.expansions == ordinary.expansions);
        CHECK(result.metrics.endpoints_connected);
        CHECK(result.metrics.polarity_preserved);
    }
    SECTION("A via keepout blocks only the second drill. The other side stays clear") {
        auto text = pcb.raw_text;
        text.insert(text.rfind(')'), R"((zone (net "") (layer "B.Cu")
            (keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
            (polygon (pts (xy 10.8 2.65) (xy 10.85 2.65) (xy 10.85 2.75) (xy 10.8 2.75)))))");
        const auto result = route_diff_pair(read_kicad_pcb(text), pair, {}, opt);
        REQUIRE(result.routed);
        REQUIRE(result.paired_vias.size() == 1);
        CHECK(result.paired_vias.front().pos_n_um.x < result.paired_vias.front().pos_p_um.x);
        CHECK(result.metrics.polarity_preserved);
    }
    SECTION("The ordinary search and the retry share the budget") {
        opt.max_expansions = 200;
        const auto result = route_diff_pair(pcb, pair, {}, opt);
        check_refusal(result);
        CHECK(result.expansions == opt.max_expansions);
        CHECK(result.attempts == 2);
    }
    SECTION("A hard limit leaves no copper") {
        SECTION("A prohibited span cannot connect the outer layers") {
            pair.permitted_transitions.push_back({"F.Cu", "In1.Cu", "through", {}, {}});
        }
        SECTION("A slot between the via centres cuts the return plane") {
            auto text = pcb.raw_text;
            text.insert(text.find("(xy 0.5 5.5)"), "(xy 9.61 5.5) (xy 9.61 1) (xy 9.6 1) (xy 9.6 5.5) ");
            pcb = read_kicad_pcb(text);
        }
        SECTION("A non-adjacent microvia cannot span the outer layers") {
            pair.permitted_transitions.push_back({"F.Cu", "B.Cu", "micro", {}, {}});
        }
        SECTION("Both possible second via sites are blocked") {
            auto text = pcb.raw_text;
            text.insert(text.rfind(')'), R"((zone (net "") (layer "F.Cu")
                (keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
                (polygon (pts (xy 10.65 2.35) (xy 11 2.35) (xy 11 3.65) (xy 10.65 3.65)))))");
            pcb = read_kicad_pcb(text);
        }
        SECTION("A buried via cannot connect surface pads") {
            pair.permitted_transitions.push_back({"F.Cu", "B.Cu", "buried", {}, {}});
        }
        SECTION("The selected reference net has no fill") { pair.reference_nets = {"VCC"}; }
        SECTION("A track keepout cuts both diagonal paths") {
            auto text = pcb.raw_text;
            text.insert(text.rfind(')'), R"((zone (net "") (layers "F.Cu" "B.Cu")
                (keepout (tracks not_allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
                (polygon (pts (xy 9.95 2.97) (xy 10.05 2.97) (xy 10.05 3.03) (xy 9.95 3.03)))))");
            pcb = read_kicad_pcb(text);
        }
        SECTION("No stitch serves both via sites") { opt.return_via_max_dist_um = 100; }
        SECTION("No legal layer change") { opt.allow_vias = false; }
        SECTION("The full uncoupled run exceeds the cap across layers") { pair.budgets.uncoupled_length_limit_um = 1970; }
        SECTION("The local phase exceeds the cap") { pair.budgets.skew_limit_ps = 1; }
        const auto result = route_diff_pairs(pcb, {pair}, {}, opt);
        REQUIRE(result.pairs.size() == 1);
        check_refusal(result.pairs.front());
        CHECK(result.edits.empty());
        CHECK(result.routed_pcb_text == pcb.raw_text);
    }
}

TEST_CASE("Strategy names and straight/obstacle coupled routing for Joint and LeadAndFollow", "[diff_pair]") {
    CHECK(std::string(diff_pair_strategy_name(DiffPairStrategy::Joint)) == "joint");
    CHECK(std::string(diff_pair_strategy_name(DiffPairStrategy::LeadAndFollow)) == "lead_and_follow");
    CHECK(std::string(diff_pair_strategy_name(static_cast<DiffPairStrategy>(99))) == "unknown");

    // 1. Clean obstacle-detour board exercising 45-deg bends, numeric nets, gr_poly/arc/circle Edge.Cuts,
    //    and complete stackup delay skew reporting.
    SyntheticBoardOpts opts;
    opts.four_layer = true;
    opts.include_stackup = true;
    opts.include_ref_planes = true;
    opts.include_mid_obstacle = true;
    opts.numeric_nets = true;
    opts.use_arc_and_poly_edge = true;

    const KiCadPcb pcb = read_kicad_pcb(make_synthetic_pair_pcb(opts));
    KiCadDesignRules rules;
    DiffPairIntent intent = make_pair_intent();
    intent.allowed_layers = {"F.Cu"};

    for (DiffPairStrategy strat : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
        DiffPairRouteOptions ropts;
        ropts.strategy = strat;
        ropts.allow_vias = false;

        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, ropts, &routed_text);
        INFO("strategy=" << diff_pair_strategy_name(strat));
        REQUIRE(res.routed);
        CHECK_FALSE(res.refused_hard_limit);
        CHECK(res.metrics.endpoints_connected);
        CHECK(res.metrics.polarity_preserved);
        CHECK(res.metrics.violations.empty());
        CHECK(res.metrics.leg_p_via_count == 0);
        CHECK(res.metrics.leg_n_via_count == 0);
        CHECK(res.metrics.combined_parallel_fraction >= 0.65);
        REQUIRE(res.metrics.mean_coupled_edge_gap_um.has_value());
        CHECK(*res.metrics.mean_coupled_edge_gap_um == Approx(200.0).margin(50.0));
        REQUIRE(res.metrics.min_edge_gap_um.has_value());
        CHECK(*res.metrics.min_edge_gap_um >= 195.0);
        CHECK(res.metrics.signed_delay_skew_ps.has_value());

        const KiCadPcb reparsed = read_kicad_pcb(routed_text);
        CHECK(check_pair_atomicity_invariant(reparsed, {intent}));
        // Lossless write preserved unrelated board bytes (stackup, footprints, obstacle pad).
        CHECK(reparsed.find_footprint("R9") != nullptr);
        CHECK(reparsed.stackup.has_stackup);
    }
}

TEST_CASE("LeadAndFollow refuses an unmatched layer change and an arc across the corridor", "[diff_pair][item90]") {
    const auto raw = make_synthetic_pair_pcb({});
    DiffPairRouteOptions opt;
    opt.strategy = DiffPairStrategy::LeadAndFollow;
    opt.max_lead_follow_retries = 2;
    auto intent = make_pair_intent();
    intent.allowed_layers = {"F.Cu", "B.Cu"};
    SECTION("Only N must change layers") {
        auto pcb = read_kicad_pcb(raw);
        pcb.footprints[1].pads[1].copper_layers = {"B.Cu"};
        const auto result = route_diff_pair(pcb, intent, {}, opt);
        CHECK_FALSE(result.routed);
        CHECK(result.vias_p.empty());
        CHECK(result.vias_n.empty());
        CHECK(result.segments_p.empty());
        CHECK(result.segments_n.empty());
    }
    SECTION("The arc blocks both legs") {
        auto board = raw;
        board.insert(board.rfind(')'), R"pcb(
           (arc (start 15 0) (mid 15.1 8) (end 15 16) (width 0.25) (layer "F.Cu") (net "OBS"))
        )pcb");
        opt.allow_vias = false;
        opt.max_expansions = 10000;
        opt.grid_pitch_um = 500;
        CHECK_FALSE(route_diff_pair(read_kicad_pcb(board), intent, {}, opt).routed);
    }
}

TEST_CASE("Fly-by routes connect both legs at each intermediate footprint or emit no copper", "[diff_pair][item90]") {
    auto raw = make_synthetic_pair_pcb({});
    auto intent = make_pair_intent();
    REQUIRE(resolve_pair_endpoints(read_kicad_pcb(raw), intent));
    raw.insert(raw.rfind(')'), R"pcb(
        (footprint "Test:TAP" (layer "F.Cu") (at 15 0)
            (property "Reference" "U3")
            (pad "1" smd rect (at 0 6) (size 0.5 0.25) (layers "F.Cu") (net "PAIR_P"))
            (pad "2" smd rect (at 0 6.5) (size 0.5 0.25) (layers "F.Cu") (net "PAIR_N")))
    )pcb");
    const auto pcb = read_kicad_pcb(raw);
    DiffPairRouteOptions opt;
    opt.route_fly_by = true;
    for (auto strategy : {DiffPairStrategy::LeadAndFollow, DiffPairStrategy::Joint}) {
        opt.strategy = strategy;
        auto r = route_diff_pair(pcb, intent, {}, opt);
        REQUIRE(r.routed);
        CHECK(r.metrics.endpoints_connected);
        for (const auto& leg : {r.segments_p, r.segments_n}) {
            const Vec2 tap{15000, leg.front().net_name == "PAIR_P" ? 6000.0 : 6500.0};
            CHECK(std::any_of(leg.begin(), leg.end(), [&](const auto& s) { return norm(s.end_um - tap) < 1.0; }));
        }
    }
    auto unpaired = pcb;
    unpaired.footprints.back().pads.pop_back();
    CHECK(route_diff_pair(unpaired, intent, {}, opt).refused_hard_limit);
    auto blocked = pcb;
    blocked.footprints[1].pads[0].copper_layers = {"B.Cu"};
    opt.allow_vias = false;
    std::string out;
    const auto failed = route_diff_pair(blocked, intent, {}, opt, &out);
    CHECK_FALSE(failed.routed);
    CHECK(failed.segments_p.empty());
    CHECK(failed.segments_n.empty());
    CHECK(out == raw);
}

TEST_CASE("LeadAndFollow mirrors the larger vias of a CSI clock transition", "[diff_pair][item534]") {
    SyntheticBoardOpts board;
    board.four_layer = true;
    board.load_on_back = true;
    const auto pcb = read_kicad_pcb(make_synthetic_pair_pcb(board));
    auto intent = make_pair_intent("CSI_CLK");
    intent.allowed_layers = {"F.Cu", "B.Cu"};
    intent.preferred_via_gap_um = 300.0;
    intent.permitted_transitions.push_back({"F.Cu", "B.Cu", "through", 900.0, 400.0});
    DiffPairRouteOptions options;
    options.strategy = DiffPairStrategy::LeadAndFollow;
    options.grid_pitch_um = 100.0;
    std::string routed;
    const auto result = route_diff_pair(pcb, intent, {}, options, &routed);
    REQUIRE(result.routed);
    krtest::check_kicad_drc("hr_csi_clock", routed);
    CHECK(result.metrics.endpoints_connected);
    CHECK(result.metrics.violations.empty());
    CHECK(result.metrics.unpaired_via_count == 0);
    REQUIRE(result.paired_vias.size() == 1);
    REQUIRE(result.vias_p.size() == 1);
    REQUIRE(result.vias_n.size() == 1);
    const auto& pair = result.paired_vias.front();
    CHECK(pair.from_layer == "F.Cu");
    CHECK(pair.to_layer == "B.Cu");
    CHECK(result.vias_p.front().span_layers == result.vias_n.front().span_layers);
    CHECK(pair.size_um == 900.0);
    CHECK(pair.center_spacing_um >= 1210.0);
    CHECK(pair.center_spacing_um <= 1210.0 + options.grid_pitch_um);
}

TEST_CASE("Paired-via escape, layer transition permissions, and return-path checking", "[diff_pair]") {
    // 4-layer board: source U1 on F.Cu, load J1 on B.Cu, filled GND reference planes on In1.Cu/In2.Cu,
    // and a nearby GND stitching via at (15, 6).
    SyntheticBoardOpts opts;
    opts.four_layer = true;
    opts.include_stackup = true;
    opts.load_on_back = true;
    opts.include_ref_planes = true;
    opts.include_return_via = true;

    const KiCadPcb pcb_with_ret = read_kicad_pcb(make_synthetic_pair_pcb(opts));
    KiCadDesignRules rules;
    DiffPairIntent intent = make_pair_intent();
    intent.allowed_layers = {"F.Cu", "B.Cu"};
    intent.permitted_transitions.push_back({"F.Cu", "B.Cu", "through", 500.0, 300.0});

    for (DiffPairStrategy strat : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
        DiffPairRouteOptions ropts;
        ropts.strategy = strat;
        ropts.return_via_max_dist_um = 15000.0;

        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb_with_ret, intent, rules, ropts, &routed_text);
        INFO("strategy=" << diff_pair_strategy_name(strat));
        REQUIRE(res.routed);
        CHECK(res.metrics.endpoints_connected);
        CHECK(res.metrics.polarity_preserved);
        CHECK(res.metrics.all_via_transitions_permitted);
        CHECK(res.metrics.paired_via_transitions >= 1);
        CHECK(res.metrics.unpaired_via_count == 0);
        CHECK(res.metrics.violations.empty());
        REQUIRE_FALSE(res.paired_vias.empty());
        CHECK(res.paired_vias[0].center_spacing_um >= 700.0);
        CHECK(res.paired_vias[0].transition_permitted);
        CHECK(res.paired_vias[0].return_path_checked);
        CHECK(res.paired_vias[0].return_path_ok);
        CHECK_THAT(res.paired_vias[0].return_path_note, ContainsSubstring("GND"));
    }

    // Without a return stitching via nearby, return_path_ok flags false with an explicit explanation.
    opts.include_return_via = false;
    const KiCadPcb pcb_no_ret = read_kicad_pcb(make_synthetic_pair_pcb(opts));
    {
        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        ropts.return_via_max_dist_um = 2000.0;
        RoutedDiffPairResult res = route_diff_pair(pcb_no_ret, intent, rules, ropts);
        REQUIRE(res.routed);
        REQUIRE_FALSE(res.paired_vias.empty());
        CHECK(res.paired_vias[0].return_path_checked);
        CHECK_FALSE(res.paired_vias[0].return_path_ok);
        CHECK_THAT(res.paired_vias[0].return_path_note, ContainsSubstring("no reference-net stitching via"));
    }

    // Disallowed blind-only transition fails cleanly without proposing illegal vias.
    {
        DiffPairIntent blind_only = intent;
        blind_only.permitted_transitions.clear();
        blind_only.permitted_transitions.push_back({"F.Cu", "B.Cu", "blind", 500.0, 300.0});
        KiCadDesignRules no_blind = rules;
        no_blind.board_rules.allow_blind_buried_vias = false;
        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb_with_ret, blind_only, no_blind, ropts, &routed_text);
        CHECK_FALSE(res.routed);
        CHECK(routed_text == pcb_with_ret.raw_text);
    }

    // Keepout wall blocking F.Cu forces paired-via detour onto B.Cu and back to F.Cu!
    {
        SyntheticBoardOpts kopts;
        kopts.four_layer = false;
        kopts.include_stackup = false;
        kopts.load_on_back = false;
        kopts.include_keepout_wall = true;
        kopts.include_keepout_vias = true;
        const KiCadPcb pcb_wall = read_kicad_pcb(make_synthetic_pair_pcb(kopts));
        DiffPairIntent wintent = make_pair_intent();
        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        RoutedDiffPairResult res = route_diff_pair(pcb_wall, wintent, rules, ropts);
        REQUIRE(res.routed);
        CHECK(res.metrics.endpoints_connected);
        CHECK(res.metrics.paired_via_transitions >= 2);
        CHECK(res.metrics.unpaired_via_count == 0);
        // Without stackup, delay skew is explicitly unavailable (never guessed).
        CHECK_FALSE(res.metrics.signed_delay_skew_ps.has_value());
        CHECK_FALSE(res.metrics.delay_unavailable_reason.empty());
    }
}

TEST_CASE("Reference-plane slot avoidance and Waffle 0.15 mm floor promotion", "[diff_pair]") {
    SyntheticBoardOpts opts;
    opts.four_layer = true;
    opts.include_stackup = true;
    opts.include_ref_planes = true;
    opts.include_ref_slot = true;

    const KiCadPcb pcb = read_kicad_pcb(make_synthetic_pair_pcb(opts));
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 200.0;
    rules.board_rules.min_clearance_um = 200.0;

    // Non-strict 150 um preference against 200 um board floor promotes both width & gap cleanly.
    DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 150.0, 150.0);
    intent.allowed_layers = {"F.Cu"};
    DiffPairRouteOptions ropts;
    ropts.strategy = DiffPairStrategy::Joint;
    ropts.allow_vias = false;
    ropts.ref_gap_penalty = 8.0;

    RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, ropts);
    REQUIRE(res.routed);
    CHECK(res.resolved_rules.effective_width_um == Approx(200.0));
    CHECK(res.resolved_rules.effective_gap_um == Approx(200.0));
    CHECK(res.resolved_rules.width_raised_by_floor);
    CHECK(res.resolved_rules.gap_raised_by_floor);
    CHECK(res.metrics.return_path_gap_count == 0);
    CHECK(res.metrics.violations.empty());
}

TEST_CASE("Impossible gaps and incompatible hard rule floors are refused cleanly", "[diff_pair]") {
    SyntheticBoardOpts opts;
    opts.four_layer = false;
    opts.include_stackup = false;
    opts.board_w_mm = 20.0;
    opts.board_h_mm = 12.0;
    opts.src_y_p_mm = 5.5;
    opts.src_y_n_mm = 6.5;
    opts.dst_y_p_mm = 5.5;
    opts.dst_y_n_mm = 6.5;
    const KiCadPcb pcb = read_kicad_pcb(make_synthetic_pair_pcb(opts));

    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 200.0;
    rules.board_rules.min_clearance_um = 200.0;

    // 1. Strict preference gap narrower than clearance floor
    {
        DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 80.0);
        intent.strict_preference = true;
        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, {}, &routed_text);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
        CHECK_FALSE(res.refusal_reasons.empty());
        CHECK(res.segments_p.empty());
        CHECK(res.segments_n.empty());
        CHECK(routed_text == pcb.raw_text);
        CHECK(check_pair_atomicity_invariant(read_kicad_pcb(routed_text), {intent}));
    }

    // 2. Hard max_gap_um narrower than clearance floor
    {
        DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);
        intent.max_gap_um = 100.0;
        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, {}, &routed_text);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
        CHECK_FALSE(res.refusal_reasons.empty());
        CHECK(routed_text == pcb.raw_text);
    }

    // 3. Non-positive gap / width preference
    {
        DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 0.0, -50.0);
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
        CHECK(res.refusal_reasons.size() >= 2);
    }

    // 4. Physically impossible huge gap exceeding board interior height (10 mm interior vs 15 mm gap)
    {
        DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 15000.0);
        std::string routed_text;
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, {}, &routed_text);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
        CHECK_THAT(res.refusal_reasons.front(), ContainsSubstring("exceeds routable board interior"));
        CHECK(routed_text == pcb.raw_text);
    }

    // 5. Explicit via drill / diameter below board hard floors
    {
        DiffPairIntent intent = make_pair_intent();
        DiffPairRouteOptions ropts;
        ropts.via_drill_um = 100.0;  // below 300 um floor
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, ropts);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
        CHECK_THAT(res.refusal_reasons.front(), ContainsSubstring("via_drill_um"));

        DiffPairRouteOptions ropts2;
        ropts2.via_diameter_um = 350.0;  // below 500 um floor / annular ring
        RoutedDiffPairResult res2 = route_diff_pair(pcb, intent, rules, ropts2);
        CHECK_FALSE(res2.routed);
        CHECK(res2.refused_hard_limit);
        CHECK_THAT(res2.refusal_reasons.front(), ContainsSubstring("via_diameter_um"));
    }

    // 6. Per-layer conflict on the only allowed layer
    {
        KiCadDesignRules lrules = rules;
        KiCadLayerConstraint lc;
        lc.name = "F_TIGHT_MAX";
        lc.layer_pattern = "F.Cu";
        lc.max_gap_um = 100.0;
        lrules.layer_constraints.push_back(lc);
        DiffPairIntent intent = make_pair_intent();
        intent.allowed_layers = {"F.Cu"};
        RoutedDiffPairResult res = route_diff_pair(pcb, intent, lrules);
        CHECK_FALSE(res.routed);
        CHECK(res.refused_hard_limit);
    }

    // 7. Impossible keepout wall on single layer (no vias) leaves zero orphan copper under both strategies
    {
        SyntheticBoardOpts wall_opts = opts;
        wall_opts.include_keepout_wall = true;
        const KiCadPcb pcb_wall = read_kicad_pcb(make_synthetic_pair_pcb(wall_opts));
        DiffPairIntent intent = make_pair_intent();
        intent.allowed_layers = {"F.Cu"};
        for (DiffPairStrategy strat : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
            DiffPairRouteOptions ropts;
            ropts.strategy = strat;
            ropts.allow_vias = false;
            ropts.max_lead_follow_retries = 2;
            std::string routed_text;
            RoutedDiffPairResult res = route_diff_pair(pcb_wall, intent, rules, ropts, &routed_text);
            CHECK_FALSE(res.routed);
            CHECK(res.segments_p.empty());
            CHECK(res.segments_n.empty());
            CHECK(routed_text == pcb_wall.raw_text);
            CHECK(check_pair_atomicity_invariant(read_kicad_pcb(routed_text), {intent}));
        }
    }
}

TEST_CASE("Atomic pair rip-up invariant, locked pairs, and multi-pair rip-up repair", "[diff_pair]") {
    // Two-pair single-layer board where Pair A's shortest path runs through a narrow choke point
    // or crosses Pair B; routing Pair A then Pair B tests multi-pair routing, atomic rip-up, and
    // rollback without ever leaving an orphan single leg.
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(generator_version \"10.0\")\n"
       << "\t(general (thickness 1.6))\n"
       << "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
       << "\t(setup (pad_to_mask_clearance 0))\n"
       << "\t(footprint \"Test:U1\" (layer \"F.Cu\") (at 5 0)\n"
       << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 0 6.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 6.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\"))\n"
       << "\t\t(pad \"3\" smd rect (at 0 11.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_P\"))\n"
       << "\t\t(pad \"4\" smd rect (at 0 11.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_N\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:J1\" (layer \"F.Cu\") (at 23 0)\n"
       << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 0 6.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 6.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\"))\n"
       << "\t\t(pad \"3\" smd rect (at 0 11.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_P\"))\n"
       << "\t\t(pad \"4\" smd rect (at 0 11.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_N\"))\n"
       << "\t)\n"
       << "\t(gr_rect (start 1 1) (end 27 17) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
       << "\t(embedded_fonts no)\n"
       << ")\n";

    const KiCadPcb pcb = read_kicad_pcb(os.str());
    KiCadDesignRules rules;
    DiffPairIntent pair_a = make_pair_intent("A", "A_P", "A_N", 200.0, 200.0);
    DiffPairIntent pair_b = make_pair_intent("B", "B_P", "B_N", 200.0, 200.0);
    std::vector<DiffPairIntent> intents = {pair_a, pair_b};

    DiffPairRouteOptions ropts;
    ropts.strategy = DiffPairStrategy::Joint;
    ropts.allow_vias = false;
    DiffPairBoardRouteResult board_res = route_diff_pairs(pcb, intents, rules, ropts);
    REQUIRE(board_res.all_routed);
    CHECK(board_res.pairs_routed == 2);
    CHECK(check_pair_atomicity_invariant(read_kicad_pcb(board_res.routed_pcb_text), intents));

    // Locked pair refuses rip-up on either net name.
    board_res.pairs[0].locked = true;
    CHECK_FALSE(atomic_rip_up_pair_by_net(board_res, pcb, "A_P"));
    CHECK_FALSE(atomic_rip_up_pair_by_net(board_res, pcb, "A_N"));
    CHECK(board_res.pairs[0].routed);
    CHECK_FALSE(atomic_rip_up_pair_by_net(board_res, pcb, "NO_SUCH_NET"));

    // Ripping up Pair B by its N leg removes BOTH B_P and B_N atomically while preserving Pair A!
    CHECK(atomic_rip_up_pair_by_net(board_res, pcb, "B_N"));
    CHECK(board_res.pairs[0].routed);
    CHECK_FALSE(board_res.pairs[1].routed);
    CHECK(board_res.pairs[1].segments_p.empty());
    CHECK(board_res.pairs[1].segments_n.empty());
    CHECK(board_res.total_atomic_ripups == 1);
    const KiCadPcb after_rip = read_kicad_pcb(board_res.routed_pcb_text);
    CHECK(check_pair_atomicity_invariant(after_rip, intents));
    CHECK_FALSE(after_rip.segments_on_net("A_P").empty());
    CHECK_FALSE(after_rip.segments_on_net("A_N").empty());
    CHECK(after_rip.segments_on_net("B_P").empty());
    CHECK(after_rip.segments_on_net("B_N").empty());

    // Unlock Pair A and rip up by its P leg.
    board_res.pairs[0].locked = false;
    CHECK(atomic_rip_up_pair_by_net(board_res, pcb, "A_P"));
    CHECK(board_res.pairs_routed == 0);
    CHECK(board_res.routed_pcb_text == pcb.raw_text);

    // Deliberately break atomicity by adding a single orphan segment for A_P: invariant must flag it!
    KiCadEditSet broken;
    KiCadSegment orphan;
    orphan.start_um = {5000.0, 6000.0};
    orphan.end_um = {23000.0, 6000.0};
    orphan.width_um = 200.0;
    orphan.layer = "F.Cu";
    orphan.net_name = "A_P";
    broken.add_segments.push_back(orphan);
    const KiCadPcb broken_pcb = read_kicad_pcb(pcb.write_with_edits(broken));
    std::vector<std::string> viols;
    CHECK_FALSE(check_pair_atomicity_invariant(broken_pcb, intents, &viols));
    REQUIRE(viols.size() == 1);
    CHECK_THAT(viols[0], ContainsSubstring("atomicity invariant"));

    // Crossing single-layer pair triggers atomic rip-up + rollback when unrepairable on 1 layer.
    std::ostringstream os2;
    os2 << "(kicad_pcb\n"
        << "\t(version 20260206)\n"
        << "\t(generator \"pcbnew\")\n"
        << "\t(generator_version \"10.0\")\n"
        << "\t(general (thickness 1.6))\n"
        << "\t(layers (0 \"F.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        << "\t(setup (pad_to_mask_clearance 0))\n"
        << "\t(footprint \"Test:C1\" (layer \"F.Cu\") (at 0 0)\n"
        << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        << "\t\t(pad \"1\" smd rect (at 4 7.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\"))\n"
        << "\t\t(pad \"2\" smd rect (at 4 7.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\"))\n"
        << "\t\t(pad \"3\" smd rect (at 20 7.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\"))\n"
        << "\t\t(pad \"4\" smd rect (at 20 7.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\"))\n"
        << "\t\t(pad \"5\" smd rect (at 12 3.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_P\"))\n"
        << "\t\t(pad \"6\" smd rect (at 12.5 3.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_N\"))\n"
        << "\t\t(pad \"7\" smd rect (at 12 11.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_P\"))\n"
        << "\t\t(pad \"8\" smd rect (at 12.5 11.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"B_N\"))\n"
        << "\t)\n"
        // Keepout boxes on left/right edges so Pair A divides the single layer top-to-bottom.
        << "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\")\n"
        << "\t\t(keepout (tracks not_allowed) (vias not_allowed))\n"
        << "\t\t(polygon (pts (xy 1 5.5) (xy 3.3 5.5) (xy 3.3 9.0) (xy 1 9.0)))\n"
        << "\t)\n"
        << "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\")\n"
        << "\t\t(keepout (tracks not_allowed) (vias not_allowed))\n"
        << "\t\t(polygon (pts (xy 20.7 5.5) (xy 23 5.5) (xy 23 9.0) (xy 20.7 9.0)))\n"
        << "\t)\n"
        << "\t(gr_rect (start 1 1) (end 23 13.5) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n"
        << "\t(embedded_fonts no)\n"
        << ")\n";
    const KiCadPcb cross_pcb = read_kicad_pcb(os2.str());
    DiffPairRouteOptions cross_opts;
    cross_opts.strategy = DiffPairStrategy::Joint;
    cross_opts.allow_vias = false;
    DiffPairBoardRouteResult cross_res = route_diff_pairs(cross_pcb, intents, rules, cross_opts);
    CHECK(cross_res.pairs[0].routed);
    CHECK_FALSE(cross_res.pairs[1].routed);
    CHECK(cross_res.total_atomic_ripups >= 1);
    CHECK(cross_res.total_rollbacks >= 1);
    CHECK(check_pair_atomicity_invariant(read_kicad_pcb(cross_res.routed_pcb_text), intents));
}

TEST_CASE("4-layer qfn_csi_underpad_diff head-to-head Joint vs LeadAndFollow and determinism", "[diff_pair]") {
    const KiCadPcb pcb = read_kicad_pcb_file(repo_path("bench/corpus/krt/qfn_csi_underpad_diff.kicad_pcb"));
    KiCadDesignRules rules;

    auto pairs = discover_diff_pairs_by_name(pcb);
    REQUIRE(pairs.size() == 2);
    for (auto& p : pairs) {
        p.preferred_width_um = 200.0;
        p.preferred_gap_um = 200.0;
    }

    for (DiffPairStrategy strat : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
        DiffPairRouteOptions ropts;
        ropts.strategy = strat;
        const DiffPairBoardRouteResult r1 = route_diff_pairs(pcb, pairs, rules, ropts);
        const DiffPairBoardRouteResult r2 = route_diff_pairs(pcb, pairs, rules, ropts);

        INFO("strategy=" << diff_pair_strategy_name(strat));
        REQUIRE(r1.all_routed);
        CHECK(r1.pairs_routed == 2);
        CHECK(r1.pairs_refused == 0);

        // Byte-identical determinism across repeated runs.
        CHECK(r1.routed_pcb_text == r2.routed_pcb_text);
        CHECK(r1.total_expansions == r2.total_expansions);

        const KiCadPcb out_pcb = read_kicad_pcb(r1.routed_pcb_text);
        CHECK(check_pair_atomicity_invariant(out_pcb, pairs));
        for (const auto& pr : r1.pairs) {
            INFO("pair=" << pr.pair_name << " par=" << pr.metrics.combined_parallel_fraction
                         << " skew_um=" << pr.metrics.signed_skew_um);
            CHECK(pr.routed);
            CHECK(pr.metrics.endpoints_connected);
            CHECK(pr.metrics.polarity_preserved);
            CHECK(pr.metrics.violations.empty());
            CHECK(pr.metrics.all_via_transitions_permitted);
            CHECK(pr.metrics.combined_parallel_fraction >= 0.65);
            CHECK(pr.metrics.unpaired_via_count == 0);
            REQUIRE(pr.vias_p.size() == pr.vias_n.size());
            REQUIRE(pr.paired_vias.size() == pr.vias_p.size());
            for (std::size_t i = 0; i < pr.vias_p.size(); ++i) {
                CHECK(pr.vias_p[i].span_layers == pr.vias_n[i].span_layers);
                CHECK(pr.paired_vias[i].center_spacing_um >= pr.effective_via_pitch_um - 0.1);
            }
            REQUIRE(pr.metrics.min_edge_gap_um.has_value());
            CHECK(*pr.metrics.min_edge_gap_um >= 195.0);
        }
    }
}

TEST_CASE("Verified pair definitions on qfn_diffpair_escape and lvds_converter_dualclk", "[diff_pair]") {
    KiCadDesignRules rules;

    // 1. qfn_diffpair_escape.kicad_pcb: 1-pad-per-net QFN escape fixture (no load pads for DP1/DP2).
    {
        const KiCadPcb pcb = read_kicad_pcb_file(repo_path("bench/corpus/krt/qfn_diffpair_escape.kicad_pcb"));
        auto pairs = discover_diff_pairs_by_name(pcb);
        REQUIRE(pairs.size() == 2);
        CHECK(pairs[0].name == "DP1");
        CHECK(pairs[1].name == "DP2");
        CHECK_FALSE(pairs[0].source_p.has_value());
        CHECK_FALSE(pairs[1].source_p.has_value());

        for (auto& p : pairs) {
            p.preferred_width_um = 200.0;
            p.preferred_gap_um = 200.0;
        }
        const DiffPairBoardRouteResult res = route_diff_pairs(pcb, pairs, rules);
        CHECK_FALSE(res.all_routed);
        CHECK(res.pairs_routed == 0);
        CHECK(res.pairs_refused == 2);
        CHECK(res.routed_pcb_text == pcb.raw_text);
    }

    // 2. lvds_converter_dualclk.kicad_pcb: /CLK+/- (4 pads each) and /DATA+/- (3 pads each).
    {
        const KiCadPcb pcb = read_kicad_pcb_file(repo_path("bench/corpus/krt/lvds_converter_dualclk.kicad_pcb"));
        auto pairs = discover_diff_pairs_by_name(pcb);
        REQUIRE(pairs.size() == 2);
        CHECK(pairs[0].name == "/CLK");
        CHECK(pairs[1].name == "/DATA");
        // Multi-pad nets require explicit endpoints; omitting them refuses cleanly.
        {
            DiffPairIntent unspec = pairs[1];
            unspec.preferred_width_um = 200.0;
            unspec.preferred_gap_um = 200.0;
            const RoutedDiffPairResult res = route_diff_pair(pcb, unspec, rules);
            CHECK_FALSE(res.routed);
            CHECK(res.refused_hard_limit);
            CHECK_FALSE(res.refusal_reasons.empty());
        }
        // Supplying explicit source/load endpoints for /DATA (J1:5/4 -> IC4:10/9) routes coupled cleanly!
        {
            DiffPairIntent data = pairs[1];
            data.source_p = DiffPairEndpoint{"J1", "5", "", {}, {}, std::nullopt, std::nullopt};
            data.source_n = DiffPairEndpoint{"J1", "4", "", {}, {}, std::nullopt, std::nullopt};
            data.load_p = DiffPairEndpoint{"IC4", "10", "", {}, {}, std::nullopt, std::nullopt};
            data.load_n = DiffPairEndpoint{"IC4", "9", "", {}, {}, std::nullopt, std::nullopt};
            data.preferred_width_um = 200.0;
            data.preferred_gap_um = 200.0;

            DiffPairRouteOptions ropts;
            ropts.strategy = DiffPairStrategy::Joint;
            std::string routed_text;
            const RoutedDiffPairResult res = route_diff_pair(pcb, data, rules, ropts, &routed_text);
            REQUIRE(res.routed);
            CHECK(res.metrics.endpoints_connected);
            CHECK(res.metrics.polarity_preserved);
            CHECK(res.metrics.violations.empty());
            CHECK(check_pair_atomicity_invariant(read_kicad_pcb(routed_text), {data}));
        }
    }
}

TEST_CASE("Complete stackup delay skew, static foreign copper/zones, blind/micro vias, and edge cases", "[diff_pair]") {
    // 1. 4-layer board with full stackup, filled GND planes on In1.Cu/In2.Cu, static foreign OBS track
    //    and filled OBS zone blocking the direct path, plus explicit reference layers/nets and custom netclass.
    {
        std::ostringstream os;
        os << "(kicad_pcb\n"
           << "\t(version 20260206)\n\t(generator \"pcbnew\")\n\t(generator_version \"10.0\")\n"
           << "\t(general (thickness 1.6))\n"
           << "\t(layers\n"
           << "\t\t(0 \"F.Cu\" signal)\n"
           << "\t\t(4 \"In1.Cu\" power \"GND\")\n"
           << "\t\t(6 \"In2.Cu\" power \"GND2\")\n"
           << "\t\t(2 \"B.Cu\" signal)\n"
           << "\t\t(25 \"Edge.Cuts\" user)\n"
           << "\t)\n"
           << "\t(setup\n"
           << "\t\t(stackup\n"
           << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n"
           << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.0175))\n"
           << "\t\t\t(layer \"dielectric 2\" (type \"core\") (material \"FR4\") (thickness 1.25) (epsilon_r 4.4))\n"
           << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.0175))\n"
           << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n"
           << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "\t\t)\n"
           << "\t\t(pad_to_mask_clearance 0)\n"
           << "\t)\n"
           << "\t(footprint \"Test:SRC\" (layer \"F.Cu\") (at 5 0)\n"
           << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "\t\t(pad \"1\" smd rect (at 0 8.0) (size 0.5 0.25) (layers \"F.Cu\") (net \"HS_P\") (die_delay 2.0) (uuid \"50000000-0000-4000-8000-000000000001\"))\n"
           << "\t\t(pad \"2\" smd rect (at 0 8.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"HS_N\") (die_delay 1.0) (uuid \"50000000-0000-4000-8000-000000000002\"))\n"
           << "\t)\n"
           << "\t(footprint \"Test:DST\" (layer \"B.Cu\") (at 25 0)\n"
           << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"B.SilkS\"))\n"
           << "\t\t(pad \"1\" smd rect (at 0 8.0) (size 0.5 0.25) (layers \"B.Cu\") (net \"HS_P\") (uuid \"50000000-0000-4000-8000-000000000003\"))\n"
           << "\t\t(pad \"2\" smd rect (at 0 8.5) (size 0.5 0.25) (layers \"B.Cu\") (net \"HS_N\") (uuid \"50000000-0000-4000-8000-000000000004\"))\n"
           << "\t)\n"
           // Existing foreign copper segment and filled zone on F.Cu across the middle of the direct path.
           << "\t(segment (start 15 6.8) (end 15 9.8) (width 0.25) (layer \"F.Cu\") (net \"FOREIGN\") (uuid \"50000000-0000-4000-8000-000000000010\"))\n"
           << "\t(zone (net \"FOREIGN\") (layer \"F.Cu\") (uuid \"50000000-0000-4000-8000-000000000011\")\n"
           << "\t\t(polygon (pts (xy 13.5 7.2) (xy 14.4 7.2) (xy 14.4 9.2) (xy 13.5 9.2)))\n"
           << "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 13.5 7.2) (xy 14.4 7.2) (xy 14.4 9.2) (xy 13.5 9.2)))\n"
           << "\t)\n"
           // Continuous filled GND planes on In1.Cu and In2.Cu + return stitching via.
           << "\t(zone (net \"GND\") (layer \"In1.Cu\") (uuid \"50000000-0000-4000-8000-000000000020\")\n"
           << "\t\t(polygon (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 15.5) (xy 0.5 15.5)))\n"
           << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 15.5) (xy 0.5 15.5)))\n"
           << "\t)\n"
           << "\t(zone (net \"GND\") (layer \"In2.Cu\") (uuid \"50000000-0000-4000-8000-000000000021\")\n"
           << "\t\t(polygon (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 15.5) (xy 0.5 15.5)))\n"
           << "\t\t(filled_polygon (layer \"In2.Cu\") (pts (xy 0.5 0.5) (xy 29.5 0.5) (xy 29.5 15.5) (xy 0.5 15.5)))\n"
           << "\t)\n"
           << "\t(via (at 15 11.5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"GND\") (uuid \"50000000-0000-4000-8000-000000000022\"))\n"
           << "\t(gr_rect (start 0 0) (end 30 16) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
           << ")\n";

        const KiCadPcb pcb = read_kicad_pcb(os.str());
        KiCadDesignRules rules;
        KiCadNetClass nc;
        nc.name = "HS_DIFF";
        nc.clearance_um = 200.0;
        nc.track_width_um = 200.0;
        nc.via_diameter_um = 550.0;
        nc.via_drill_um = 300.0;
        nc.diff_pair_width_um = 200.0;
        nc.diff_pair_gap_um = 200.0;
        nc.diff_pair_via_gap_um = 220.0;
        rules.net_classes.push_back(nc);
        rules.netclass_assignments.push_back({"HS_P", {"HS_DIFF"}});
        rules.netclass_assignments.push_back({"HS_N", {"HS_DIFF"}});

        DiffPairIntent intent;
        intent.name = "HS";
        intent.net_p = "HS_P";
        intent.net_n = "HS_N";
        intent.source_p = DiffPairEndpoint{"U1", "1", "", {}, {}, std::nullopt, std::nullopt};
        intent.source_n = DiffPairEndpoint{"U1", "2", "", {}, {}, std::nullopt, std::nullopt};
        intent.load_p = DiffPairEndpoint{"J1", "1", "", {}, {}, std::nullopt, std::nullopt};
        intent.load_n = DiffPairEndpoint{"J1", "2", "", {}, {}, std::nullopt, std::nullopt};
        intent.preferred_width_um = 200.0;
        intent.preferred_gap_um = 200.0;
        intent.allowed_layers = {"F.Cu", "B.Cu"};
        intent.reference_layers = {"In1.Cu", "In2.Cu"};
        intent.reference_nets = {"GND"};

        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        std::string routed_text;
        const RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, ropts, &routed_text);
        REQUIRE(res.routed);
        CHECK(res.effective_via_diameter_um >= 550.0);
        CHECK(res.metrics.endpoints_connected);
        CHECK(res.metrics.polarity_preserved);
        CHECK(res.metrics.paired_via_transitions >= 1);
        CHECK(res.metrics.return_path_gap_count == 0);
        CHECK(res.metrics.violations.empty());
        // Complete dielectric stackup + filled reference copper + via barrel enables electrical delay skew!
        REQUIRE(res.metrics.signed_delay_skew_ps.has_value());
        CHECK(res.metrics.delay_unavailable_reason.empty());

        // Also test microvia / blind-buried permissions when enabled on board rules.
        KiCadDesignRules mv_rules = rules;
        mv_rules.board_rules.allow_microvias = true;
        mv_rules.board_rules.allow_blind_buried_vias = true;
        mv_rules.board_rules.min_microvia_diameter_um = 300.0;
        mv_rules.board_rules.min_microvia_drill_um = 150.0;
        const RoutedDiffPairResult res_mv = route_diff_pair(pcb, intent, mv_rules, ropts);
        REQUIRE(res_mv.routed);
        CHECK(res_mv.metrics.all_via_transitions_permitted);
    }

    // 2. Edge-case refusals: coincident endpoints, invalid allowed_layers, and missing outline fallback.
    {
        std::ostringstream os;
        os << "(kicad_pcb\n"
           << "\t(version 20260206)\n\t(generator \"pcbnew\")\n\t(generator_version \"10.0\")\n"
           << "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
           << "\t(footprint \"Test:C\" (layer \"F.Cu\") (at 5 5)\n"
           << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.25) (layers \"F.Cu\") (net \"CO_P\") (uuid \"51000000-0000-4000-8000-000000000001\"))\n"
           << "\t\t(pad \"2\" smd rect (at 0 0) (size 0.5 0.25) (layers \"F.Cu\") (net \"CO_N\") (uuid \"51000000-0000-4000-8000-000000000002\"))\n"
           << "\t)\n"
           << "\t(footprint \"Test:D\" (layer \"F.Cu\") (at 20 5)\n"
           << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.25) (layers \"F.Cu\") (net \"CO_P\") (uuid \"51000000-0000-4000-8000-000000000003\"))\n"
           << "\t\t(pad \"2\" smd rect (at 0 0.5) (size 0.5 0.25) (layers \"F.Cu\") (net \"CO_N\") (uuid \"51000000-0000-4000-8000-000000000004\"))\n"
           << "\t)\n"
           << ")\n";
        const KiCadPcb pcb = read_kicad_pcb(os.str());
        KiCadDesignRules rules;
        DiffPairIntent intent;
        intent.name = "CO";
        intent.net_p = "CO_P";
        intent.net_n = "CO_N";
        intent.preferred_width_um = 200.0;
        intent.preferred_gap_um = 200.0;

        // Coincident source P and N pads -> refused cleanly.
        const RoutedDiffPairResult r_coinc = route_diff_pair(pcb, intent, rules);
        CHECK_FALSE(r_coinc.routed);
        CHECK(r_coinc.refused_hard_limit);

        // Invalid allowed_layers -> refused cleanly.
        SyntheticBoardOpts o;
        o.four_layer = false;
        const KiCadPcb ok_pcb = read_kicad_pcb(make_synthetic_pair_pcb(o));
        DiffPairIntent bad_layers = make_pair_intent();
        bad_layers.allowed_layers = {"NoSuch.Cu"};
        const RoutedDiffPairResult r_badl = route_diff_pair(ok_pcb, bad_layers, rules);
        CHECK_FALSE(r_badl.routed);
        CHECK(r_badl.refused_hard_limit);

        // Regression test: custom options.routed_margin_um must widen the routed gap floor before
        // computing pair pitch (not read the default 1.0 um prior to copying options.routed_margin_um).
        DiffPairRouteOptions wide_margin;
        wide_margin.routed_margin_um = 15.0;
        const RoutedDiffPairResult r_margin = route_diff_pair(ok_pcb, make_pair_intent(), rules, wide_margin);
        REQUIRE(r_margin.routed);
        REQUIRE(r_margin.metrics.min_edge_gap_um.has_value());
        CHECK(*r_margin.metrics.min_edge_gap_um >= 215.0);
    }
}

TEST_CASE("Atomic pair rip-up repair succeeds when ripping blocker pair frees corridor", "[diff_pair]") {
    // Planar 1-layer board with a narrow horizontal tunnel (y in [9.2, 10.75], height 1.55 mm):
    // fits ONE coupled diff pair (1.02 mm envelope), NOT two (1.83 mm).
    // Pair A (x=5 -> x=25, y=9.75/10.25) routes first straight through the tunnel, blocking Pair B.
    // Pair B (UB1 in left pocket x=[10,14], y=14.5 -> UB2 in right pocket x=[16,20], y=14.5) is
    // boxed by keepout walls below y=10.75 and can ONLY cross through the tunnel.
    // Atomic pair rip-up repair rips BOTH legs of Pair A, routes Pair B through the tunnel, and
    // re-routes Pair A cleanly over the top keepout bar (y < 7.6)!
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n\t(generator \"pcbnew\")\n\t(generator_version \"10.0\")\n"
       << "\t(layers (0 \"F.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
       << "\t(footprint \"Test:A1\" (layer \"F.Cu\") (at 5 0)\n"
       << "\t\t(property \"Reference\" \"UA1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 0 9.75) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\") (uuid \"60000000-0000-4000-8000-000000000001\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 10.25) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\") (uuid \"60000000-0000-4000-8000-000000000002\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:A2\" (layer \"F.Cu\") (at 25 0)\n"
       << "\t\t(property \"Reference\" \"UA2\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 0 9.75) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_P\") (uuid \"60000000-0000-4000-8000-000000000003\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 10.25) (size 0.5 0.25) (layers \"F.Cu\") (net \"A_N\") (uuid \"60000000-0000-4000-8000-000000000004\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:B1\" (layer \"F.Cu\") (at 0 14.5)\n"
       << "\t\t(property \"Reference\" \"UB1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 11.75 0) (size 0.25 0.5) (layers \"F.Cu\") (net \"B_P\") (uuid \"60000000-0000-4000-8000-000000000005\"))\n"
       << "\t\t(pad \"2\" smd rect (at 12.25 0) (size 0.25 0.5) (layers \"F.Cu\") (net \"B_N\") (uuid \"60000000-0000-4000-8000-000000000006\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:B2\" (layer \"F.Cu\") (at 0 14.5)\n"
       << "\t\t(property \"Reference\" \"UB2\" (at 0 0 0) (layer \"F.SilkS\"))\n"
       << "\t\t(pad \"1\" smd rect (at 18.25 0) (size 0.25 0.5) (layers \"F.Cu\") (net \"B_P\") (uuid \"60000000-0000-4000-8000-000000000007\"))\n"
       << "\t\t(pad \"2\" smd rect (at 17.75 0) (size 0.25 0.5) (layers \"F.Cu\") (net \"B_N\") (uuid \"60000000-0000-4000-8000-000000000008\"))\n"
       << "\t)\n"
       // Top keepout bar of the tunnel: x in [9, 21], y in [7.6, 9.2].
       << "\t(zone (net \"\") (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000010\")\n"
       << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
       << "\t\t(polygon (pts (xy 9 7.6) (xy 21 7.6) (xy 21 9.2) (xy 9 9.2)))\n"
       << "\t)\n"
       // Center bottom pillar blocking direct path between UB1 and UB2: x in [14, 16], y in [10.75, 20].
       << "\t(zone (net \"\") (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000011\")\n"
       << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
       << "\t\t(polygon (pts (xy 14 10.75) (xy 16 10.75) (xy 16 20) (xy 14 20)))\n"
       << "\t)\n"
       // Left & right bottom wings sealing UB1/UB2 pockets except upward into the tunnel.
       << "\t(zone (net \"\") (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000012\")\n"
       << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
       << "\t\t(polygon (pts (xy 9 10.75) (xy 10 10.75) (xy 10 20) (xy 9 20)))\n"
       << "\t)\n"
       << "\t(zone (net \"\") (layer \"F.Cu\") (uuid \"60000000-0000-4000-8000-000000000013\")\n"
       << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
       << "\t\t(polygon (pts (xy 20 10.75) (xy 21 10.75) (xy 21 20) (xy 20 20)))\n"
       << "\t)\n"
       << "\t(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
       << ")\n";

    const KiCadPcb pcb = read_kicad_pcb(os.str());
    KiCadDesignRules rules;
    DiffPairIntent pair_a;
    pair_a.name = "A";
    pair_a.net_p = "A_P";
    pair_a.net_n = "A_N";
    pair_a.preferred_width_um = 200.0;
    pair_a.preferred_gap_um = 200.0;

    DiffPairIntent pair_b;
    pair_b.name = "B";
    pair_b.net_p = "B_P";
    pair_b.net_n = "B_N";
    pair_b.preferred_width_um = 200.0;
    pair_b.preferred_gap_um = 200.0;

    DiffPairRouteOptions ropts;
    ropts.strategy = DiffPairStrategy::Joint;
    ropts.allow_vias = false;
    const DiffPairBoardRouteResult res = route_diff_pairs(pcb, {pair_a, pair_b}, rules, ropts);
    REQUIRE(res.all_routed);
    CHECK(res.pairs_routed == 2);
    CHECK(res.total_atomic_ripups >= 1);
    CHECK(res.pairs[0].ripup_count >= 1);
    CHECK(check_pair_atomicity_invariant(read_kicad_pcb(res.routed_pcb_text), {pair_a, pair_b}));
    for (const auto& pr : res.pairs) {
        CHECK(pr.routed);
        CHECK(pr.metrics.endpoints_connected);
        CHECK(pr.metrics.polarity_preserved);
        CHECK(pr.metrics.violations.empty());
    }
}

TEST_CASE("The drill minimum of the KiCad project sets the drill of pair vias", "[diff_pair][item353]") {
    SyntheticBoardOpts opts;
    opts.load_on_back = true;
    opts.include_ref_planes = true;
    const KiCadPcb pcb = read_kicad_pcb(make_synthetic_pair_pcb(opts));
    DiffPairIntent intent = make_pair_intent();
    intent.allowed_layers = {"F.Cu", "B.Cu"};
    auto drill = [&](const std::string& keys, const std::string& via_class) {
        const KiCadDesignRules rules = parse_kicad_project_rules(
            "{\"board\": {\"design_settings\": {\"rules\": {\"min_via_diameter\": 0.3" + keys +
            "}}}, \"net_settings\": {\"classes\": [{\"name\": \"Default\"" + via_class + "}]}}");
        const RoutedDiffPairResult res = route_diff_pair(pcb, intent, rules, DiffPairRouteOptions{});
        REQUIRE(res.routed);
        REQUIRE_FALSE(res.paired_vias.empty());
        for (const auto* leg : {&res.vias_p, &res.vias_n}) {
            REQUIRE_FALSE(leg->empty());
            for (const auto& v : *leg) CHECK(v.drill_um == Approx(res.paired_vias.front().drill_um));
        }
        return res.paired_vias.front().drill_um;
    };
    const std::string via_class = ", \"via_diameter\": 0.4, \"via_drill\": 0.2";
    CHECK(drill(", \"min_through_hole_diameter\": 0.15", via_class) == Approx(200.0));
    CHECK(drill(", \"min_through_hole_diameter\": 0.15", "") == Approx(150.0));
    CHECK(drill(", \"min_through_hole_diameter\": 0.25", via_class) == Approx(250.0));
    // Without a key, the KiCad default of 0.3 mm stays the minimum.
    CHECK(drill("", via_class) == Approx(300.0));
}

TEST_CASE("The pair router uses the cutouts of a keepout", "[diff_pair][zone_cutouts]") {
    SyntheticBoardOpts board;
    board.four_layer = false;
    board.include_stackup = false;
    board.load_on_back = false;
    const std::string plain = make_synthetic_pair_pcb(board);
    // The board is in the cutout of a keepout, so that the result is that of the board without the keepout.
    const std::string outer = "(polygon (pts (xy -90 -90) (xy 190 -90) (xy 190 190) (xy -90 190)))";
    const std::string cutout = "(polygon (pts (xy -80 -80) (xy 180 -80) (xy 180 180) (xy -80 180)))";
    const auto with_keepout = [&](const std::string& polygons) {
        std::string text = plain;
        text.insert(text.rfind(')'), "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"In1.Cu\" \"In2.Cu\" \"B.Cu\")"
                                     " (uuid \"ring\") (keepout (tracks not_allowed) (vias not_allowed)) " + polygons + ")\n");
        return read_kicad_pcb(text);
    };
    DiffPairRouteOptions opts;
    opts.strategy = DiffPairStrategy::Joint;
    const KiCadDesignRules rules;
    CHECK_FALSE(route_diff_pair(with_keepout(outer), make_pair_intent(), rules, opts).routed);
    CHECK(route_diff_pair(with_keepout(outer + cutout), make_pair_intent(), rules, opts).routed);
}

TEST_CASE("A pair crosses the fill of a zone that KiCad can fill again", "[diff_pair][item356]") {
    SyntheticBoardOpts board;
    board.four_layer = false;
    board.include_stackup = false;
    // The strip closes both layers from edge to edge between the source and the load.
    const std::string points = " (pts (xy 12 -5) (xy 18 -5) (xy 18 25) (xy 12 25))";
    const std::string outline = "(polygon" + points + ")";
    const std::string fill = "(filled_polygon (layer \"F.Cu\")" + points + ") (filled_polygon (layer \"B.Cu\")" + points + ")";
    const auto route = [&](const std::string& body, bool load_on_back = false) {
        SyntheticBoardOpts opts = board;
        opts.load_on_back = load_on_back;
        std::string text = make_synthetic_pair_pcb(opts);
        text.insert(text.rfind(')'), "(zone (net \"GND\") (layers \"F.Cu\" \"B.Cu\") (uuid \"strip\") " + body + ")\n");
        DiffPairRouteOptions options;
        options.strategy = DiffPairStrategy::Joint;
        return route_diff_pair(read_kicad_pcb(text), make_pair_intent(), KiCadDesignRules{}, options);
    };
    const auto crossed = route(outline + fill);
    REQUIRE(crossed.routed);
    CHECK(crossed.metrics.violations.empty());
    // A via pair can also go through the fill.
    CHECK(route("(polygon (pts (xy -5 -5) (xy 35 -5) (xy 35 25) (xy -5 25)))"
                "(filled_polygon (layer \"F.Cu\") (pts (xy -5 -5) (xy 35 -5) (xy 35 25) (xy -5 25)))"
                "(filled_polygon (layer \"B.Cu\") (pts (xy -5 -5) (xy 35 -5) (xy 35 25) (xy -5 25)))", true).routed);

    // KiCad does not fill these zones again, or the copper is a part of a pad or via.
    CHECK_FALSE(route(fill).routed);
    CHECK_FALSE(route("(polygon (pts (xy 12 -5) (xy 18 25)))" + fill).routed);
    CHECK_FALSE(route("(attr (teardrop (type padvia))) " + outline + fill).routed);
    CHECK_FALSE(route("(name \"$teardrop_padvia$\") " + outline + fill).routed);
    CHECK_FALSE(route("(keepout (tracks not_allowed) (vias not_allowed)) " + outline).routed);
}

namespace {
// A pair between two connectors with a pad pitch of 0.5 mm. The pads of other nets are on each side.
std::string fine_pitch_pcb(double w_mm, double h_mm, double x0, double x1, double y, const std::string& extra = "") {
    std::ostringstream os;
    os << "(kicad_pcb (version 20260206) (generator \"pcbnew\") (general (thickness 1.6))\n"
          "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
          "(gr_rect (start 0 0) (end " << w_mm << " " << h_mm << ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    const char* nets[] = {"L1", "L2", "PAIR_P", "PAIR_N", "L3", "L4"};
    for (int c = 0; c < 2; ++c) {
        os << "(footprint \"T:CONN\" (layer \"F.Cu\") (at " << (c ? x1 : x0) << " " << y << ") (property \"Reference\" \"" << (c ? "J1" : "U1")
           << "\" (at 0 0) (layer \"F.SilkS\"))\n";
        for (int i = 0; i < 6; ++i)
            os << "(pad \"" << i + 1 << "\" smd rect (at 0 " << (i - 2.5) * 0.5 << ") (size 1.6 0.3) (layers \"F.Cu\") (net \"" << nets[i] << "\"))\n";
        os << ")\n";
    }
    os << extra << ")\n";
    return os.str();
}

RoutedDiffPairResult route_fine_pitch(const std::string& text, DiffPairStrategy strategy, std::string* out = nullptr) {
    const KiCadPcb pcb = read_kicad_pcb(text);
    const DiffPairIntent intent = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 150.0, 150.0);
    const KiCadDesignRules rules = parse_kicad_project_rules(
        R"({"board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_track_width": 0.15}}}})");
    DiffPairRouteOptions options;
    options.strategy = strategy;
    return route_diff_pair(pcb, intent, rules, options, out);
}
}  // namespace

TEST_CASE("A pair on fine pads routes on a large board", "[diff_pair][item386]") {
    const auto strategy = GENERATE(DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow);
    CAPTURE(diff_pair_strategy_name(strategy));
    // The rule areas leave a channel of 1 mm from the source to the load. The grid of the full board has a step of more than 1.1 mm.
    const auto channel = [](double x0, double x1, double y, bool open) {
        std::ostringstream os;
        const auto area = [&](double ax, double ay, double bx, double by) {
            os << "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) (polygon (pts (xy " << ax
               << " " << ay << ") (xy " << bx << " " << ay << ") (xy " << bx << " " << by << ") (xy " << ax << " " << by << "))))\n";
        };
        area(x0 - 2, y - 2, x1 + 2, y - 0.5);
        area(x0 - 2, y + 0.5, x1 + 2, y + 2);
        area(x0 - 2, y - 2, x0 - 1.2, y + 2);
        area(x1 + 1.2, y - 2, x1 + 2, y + 2);
        if (!open) area(x0 + 9, y - 1, x0 + 10, y + 1);
        return os.str();
    };
    // The last two pairs are near an edge of the board, so the edge cuts the window.
    for (const double y : {100.2, 3.5, 196.3}) {
        CAPTURE(y);
        std::string routed, again;
        const auto text = fine_pitch_pcb(300, 200, 40.13, 70.4, y, channel(40.13, 70.4, y, true));
        const auto pr = route_fine_pitch(text, strategy, &routed);
        INFO((pr.refusal_reasons.empty() ? std::string() : pr.refusal_reasons.back()));
        REQUIRE(pr.routed);
        CHECK(pr.metrics.violations.empty());
        REQUIRE(pr.notes.size() == 1);
        CHECK_THAT(pr.notes[0], ContainsSubstring("found in a window of 40.3 x ") && ContainsSubstring("grid of 151 um"));
        route_fine_pitch(text, strategy, &again);
        CHECK(again == routed);
    }
    // The reason of a failure gives the last window and its grid step.
    const auto closed = route_fine_pitch(fine_pitch_pcb(300, 200, 40.13, 70.4, 100.2, channel(40.13, 70.4, 100.2, false)), strategy);
    CHECK_FALSE(closed.routed);
    REQUIRE(closed.refusal_reasons.size() == 1);
    CHECK_THAT(closed.refusal_reasons[0], ContainsSubstring("a rule area stopped it at (4") &&
                                              ContainsSubstring("the last search used a window of 115.4 x 90.5 mm around the pads, grid of "));
    // A board with the finest grid has one search and no window.
    const auto small = route_fine_pitch(fine_pitch_pcb(45, 20, 7.13, 37.4, 10.2, channel(7.13, 37.4, 10.2, false)), strategy);
    CHECK_FALSE(small.routed);
    REQUIRE(small.refusal_reasons.size() == 1);
    CHECK_THAT(small.refusal_reasons[0], !ContainsSubstring("window"));
}

TEST_CASE("The pair search makes its window larger", "[diff_pair][item386]") {
    // The channel has a wall. The only way round the wall is 5.4 mm away, outside the first window.
    std::ostringstream os;
    const auto area = [&](double ax, double ay, double bx, double by) {
        os << "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (keepout (tracks not_allowed) (vias not_allowed)) (polygon (pts (xy " << ax
           << " " << ay << ") (xy " << bx << " " << ay << ") (xy " << bx << " " << by << ") (xy " << ax << " " << by << "))))\n";
    };
    const double y = 100.2;
    for (const double x : {38.0, 60.0}) {  // A channel on each side of the wall holds the pads.
        area(x, y - 3, x + 13, y - 0.5);
        area(x, y + 0.5, x + 13, y + 3);
    }
    area(38, y - 3, 38.9, y + 3);
    area(71.7, y - 3, 73, y + 3);
    area(55, y - 5.4, 56, 199.9);
    const auto pr = route_fine_pitch(fine_pitch_pcb(300, 200, 40.13, 70.4, y, os.str()), DiffPairStrategy::Joint);
    INFO((pr.refusal_reasons.empty() ? std::string() : pr.refusal_reasons.back()));
    REQUIRE(pr.routed);
    CHECK(pr.metrics.violations.empty());
    REQUIRE(pr.notes.size() == 1);
    CHECK_THAT(pr.notes[0], ContainsSubstring("found in a window of 60.3 x 30.5 mm"));
}

TEST_CASE("Differential pair router obeys trunk width, breakout length and narrow leg limits", "[diff_pair][item368]") {
    // Build a 2-layer board where U1 has two fine-pitch SMD pads at (5, 8.0) and (5, 8.38) mm (0.38 mm pitch)
    // flanked by two keepout walls from x=4.5 to x=6.0 mm that leave a narrow breakout corridor for 120 um traces
    // but block 280 um trunk traces. Beyond x=6.0 mm, the board is open so the 280 um / 150 um trunk fits cleanly.
    auto make_neckdown_board = [&]() {
        SyntheticBoardOpts opts;
        opts.four_layer = false;
        opts.include_stackup = true;
        opts.load_on_back = false;
        opts.board_w_mm = 30.0;
        opts.board_h_mm = 16.0;
        opts.src_y_p_mm = 8.0;
        opts.src_y_n_mm = 8.38;
        opts.dst_y_p_mm = 8.0;
        opts.dst_y_n_mm = 8.5;
        std::string text = make_synthetic_pair_pcb(opts);
        // Add two keepout strips above and below the U1 pads on F.Cu from x=4.5 to x=6.0 mm:
        // top wall y in [6.0, 7.78], bottom wall y in [8.60, 10.4] -> clear channel y in [7.78, 8.60] (820 um wide).
        // A 120 um track at y=8.0 needs half_w(60) + static_margin(10) = 70 um -> top edge at 7.93 > 7.78 (fits!).
        // A 280 um track at y=8.0 needs half_w(140) + static_margin(10) = 150 um -> and two 280 um tracks at 430 um
        // pitch centered at 8.19 sit at 7.975 and 8.405 with outer edges at 7.825 and 8.555, plus 0.38 mm pad pitch
        // blocks a 280 um mutual clearance (280 + 120 + 1 = 401 > 380 um)!
        const std::string walls =
            "\t(zone (net \"\") (layers \"F.Cu\") (uuid \"ko_top\") "
            "(keepout (tracks not_allowed) (vias not_allowed)) "
            "(polygon (pts (xy 4.5 6.0) (xy 6.0 6.0) (xy 6.0 7.78) (xy 4.5 7.78))))\n"
            "\t(zone (net \"\") (layers \"F.Cu\") (uuid \"ko_bot\") "
            "(keepout (tracks not_allowed) (vias not_allowed)) "
            "(polygon (pts (xy 4.5 8.60) (xy 6.0 8.60) (xy 6.0 10.4) (xy 4.5 10.4))))\n";
        text.insert(text.rfind(')'), walls);
        return read_kicad_pcb(text);
    };

    const KiCadPcb pcb = make_neckdown_board();
    const KiCadDesignRules rules = parse_kicad_project_rules(
        R"({"board":{"design_settings":{"rules":{"min_track_width":0.10,"min_clearance":0.12}}}})");

    auto make_intent = [&]() {
        DiffPairIntent intent = make_pair_intent();
        intent.preferred_width_um.reset();
        intent.preferred_gap_um.reset();
        intent.trunk_limits.trunk_width_um = 280.0;
        intent.trunk_limits.trunk_gap_um = 150.0;
        intent.trunk_limits.breakout_width_um = 120.0;
        intent.trunk_limits.max_breakout_um = 2500.0;
        intent.trunk_limits.narrow_leg_layers_specified = true;
        intent.trunk_limits.narrow_leg_layers = {"F.Cu"};
        intent.trunk_limits.max_narrow_share = 0.25;
        return intent;
    };

    // 1. Passes with narrow breakout on F.Cu and 280 um trunk across the open board (both Joint and LeadAndFollow).
    for (const auto strat : {DiffPairStrategy::Joint, DiffPairStrategy::LeadAndFollow}) {
        DiffPairRouteOptions ropts;
        ropts.strategy = strat;
        ropts.allow_vias = false;
        std::string routed_text;
        const RoutedDiffPairResult res = route_diff_pair(pcb, make_intent(), rules, ropts, &routed_text);
        const std::string first_refusal = res.refusal_reasons.empty() ? std::string{} : res.refusal_reasons.front();
        INFO(first_refusal);
        REQUIRE(res.routed);
        CHECK(res.metrics.endpoints_connected);
        CHECK(res.metrics.polarity_preserved);
        CHECK(res.metrics.violations.empty());
        CHECK(res.metrics.leg_p_narrow_length_um > 0.0);
        CHECK(res.metrics.leg_n_narrow_length_um > 0.0);
        CHECK(res.metrics.max_breakout_distance_um <= 2500.0 + 1e-3);
        CHECK(res.metrics.leg_p_narrow_share <= 0.25 + 1e-6);
        CHECK(res.metrics.leg_n_narrow_share <= 0.25 + 1e-6);
        // Must report both narrow (120 um) and trunk (280 um) lengths on F.Cu.
        bool saw_narrow = false;
        bool saw_trunk = false;
        for (const auto& wl : res.metrics.length_by_width_layer) {
            CHECK(wl.layer == "F.Cu");
            if (wl.narrow && std::abs(wl.width_um - 120.0) < 1.0) saw_narrow = true;
            if (!wl.narrow && std::abs(wl.width_um - 280.0) < 1.0) saw_trunk = true;
        }
        CHECK(saw_narrow);
        CHECK(saw_trunk);

        // Breakout right at its measured limit still passes; below its measured limit fails.
        if (strat == DiffPairStrategy::Joint) {
            const double exact_limit = res.metrics.max_breakout_distance_um;
            DiffPairIntent at_limit = make_intent();
            at_limit.trunk_limits.max_breakout_um = exact_limit;
            const RoutedDiffPairResult ok_at = route_diff_pair(pcb, at_limit, rules, ropts);
            CHECK(ok_at.routed);

            DiffPairIntent too_tight = make_intent();
            too_tight.trunk_limits.max_breakout_um = std::max(100.0, exact_limit - 500.0);
            const RoutedDiffPairResult fail_tight = route_diff_pair(pcb, too_tight, rules, ropts);
            CHECK_FALSE(fail_tight.routed);
            REQUIRE_FALSE(fail_tight.refusal_reasons.empty());
            CHECK_THAT(fail_tight.refusal_reasons.front(), ContainsSubstring("breakout"));
        }
    }

    // 2. Narrow leg on a layer that does not permit it (F.Cu excluded from narrow_leg_layers).
    {
        DiffPairIntent forbid_f = make_intent();
        forbid_f.trunk_limits.narrow_leg_layers = {"B.Cu"};
        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        ropts.allow_vias = false;
        const RoutedDiffPairResult res = route_diff_pair(pcb, forbid_f, rules, ropts);
        CHECK_FALSE(res.routed);
        REQUIRE_FALSE(res.refusal_reasons.empty());
        CHECK_THAT(res.refusal_reasons.front(), ContainsSubstring("F.Cu"));
        CHECK(res.segments_p.empty());
        CHECK(res.segments_n.empty());
    }

    // 3. Narrow share exceeded (e.g. max_narrow_share = 0.01).
    {
        DiffPairIntent tight_share = make_intent();
        tight_share.trunk_limits.max_narrow_share = 0.01;
        DiffPairRouteOptions ropts;
        ropts.strategy = DiffPairStrategy::Joint;
        ropts.allow_vias = false;
        const RoutedDiffPairResult res = route_diff_pair(pcb, tight_share, rules, ropts);
        CHECK_FALSE(res.routed);
        REQUIRE_FALSE(res.refusal_reasons.empty());
        CHECK_THAT(res.refusal_reasons.front(), ContainsSubstring("max_narrow_share"));
        CHECK(res.segments_p.empty());
        CHECK(res.segments_n.empty());
    }

    // 4. Hard pre-validation refusals: breakout_width_um > trunk_width_um, below floor, unknown layer.
    {
        DiffPairIntent bad = make_intent();
        bad.trunk_limits.breakout_width_um = 350.0;
        const RoutedDiffPairResult res = route_diff_pair(pcb, bad, rules, DiffPairRouteOptions{});
        CHECK(res.refused_hard_limit);
        CHECK_FALSE(res.routed);
    }
    {
        DiffPairIntent bad = make_intent();
        bad.trunk_limits.breakout_width_um = 50.0;
        const RoutedDiffPairResult res = route_diff_pair(pcb, bad, rules, DiffPairRouteOptions{});
        CHECK(res.refused_hard_limit);
        CHECK_FALSE(res.routed);
    }
    {
        DiffPairIntent bad = make_intent();
        bad.trunk_limits.narrow_leg_layers = {"In9.Cu"};
        const RoutedDiffPairResult res = route_diff_pair(pcb, bad, rules, DiffPairRouteOptions{});
        CHECK(res.refused_hard_limit);
        CHECK_FALSE(res.routed);
    }
}

namespace {

// Dense 2-layer IC escape fixture for plan item 1106:
// U1 sits along the left edge (x=2.4 mm) with diff pair pads (U1:1 PAIR_P, U1:2 PAIR_N)
// directly above two neighbouring single-ended pads (U1:3 SIG1, U1:4 SIG2).
// A bottom-side keepout pocket under U1's pins + an F.Cu mechanical wall below U1:4 force
// SIG1 and SIG2 to escape to the right (+X) on F.Cu. Because J1 sits down-right at
// (14.0, 12.6)/(14.0, 13.2), naive first-pass pair routing sweeps diagonally down-right
// straight across U1:3 and U1:4, sealing both off. With `--diff-escape-guard`, the guard
// halos around U1:3 and U1:4 push the pair to exit straight right above U1:3 before
// turning down, freeing both single-ended pads so full-board routing reaches 100% completion
// with 0 trapped pads and 0 KiCad DRC violations.
std::string make_escape_trap_pcb(bool add_blocking_wall = false) {
    std::ostringstream os;
    os << "(kicad_pcb\n";
    os << "\t(version 20260206)\n";
    os << "\t(generator \"pcbnew\")\n";
    os << "\t(generator_version \"10.0\")\n";
    os << "\t(general (thickness 1.6))\n";
    os << "\t(layers\n";
    os << "\t\t(0 \"F.Cu\" signal)\n";
    os << "\t\t(2 \"B.Cu\" signal)\n";
    os << "\t\t(25 \"Edge.Cuts\" user)\n";
    os << "\t)\n";
    os << "\t(setup\n";
    os << "\t\t(stackup\n";
    os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
    os << "\t\t\t(layer \"dielectric 1\" (type \"core\") (material \"FR4\") (thickness 1.53) (epsilon_r 4.4))\n";
    os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
    os << "\t\t)\n";
    os << "\t\t(pad_to_mask_clearance 0)\n";
    os << "\t)\n";
    os << "\t(net 0 \"\")\n";
    os << "\t(net 1 \"PAIR_P\")\n";
    os << "\t(net 2 \"PAIR_N\")\n";
    os << "\t(net 3 \"SIG1\")\n";
    os << "\t(net 4 \"SIG2\")\n";

    // Dense IC U1 near left edge (x=2.0 mm leaves 0.75 mm to Edge.Cuts at x=1.0 mm: legal pad clearance
    // with 0 DRC violations, but no track can squeeze behind U1 on the left).
    os << "\t(footprint \"\"\n";
    os << "\t\t(layer \"F.Cu\")\n";
    os << "\t\t(at 2.0 0)\n";
    os << "\t\t(property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\") (hide yes))\n";
    os << "\t\t(pad \"1\" smd rect (at 0 5.0) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 1 \"PAIR_P\") (uuid \"11060000-0000-4000-8000-000000000001\"))\n";
    os << "\t\t(pad \"2\" smd rect (at 0 5.6) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 2 \"PAIR_N\") (uuid \"11060000-0000-4000-8000-000000000002\"))\n";
    os << "\t\t(pad \"3\" smd rect (at 0 6.8) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG1\") (uuid \"11060000-0000-4000-8000-000000000003\"))\n";
    os << "\t\t(pad \"4\" smd rect (at 0 7.6) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 4 \"SIG2\") (uuid \"11060000-0000-4000-8000-000000000004\"))\n";
    os << "\t)\n";

    // Pair destination J1 directly below-right (dy >> dx) so naive routing sweeps down across x=3.2..3.6
    // sealing off U1:3 (SIG1) and U1:4 (SIG2) inside the via-keepout pocket.
    os << "\t(footprint \"\"\n";
    os << "\t\t(layer \"F.Cu\")\n";
    os << "\t\t(at 0 13.0)\n";
    os << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\") (hide yes))\n";
    os << "\t\t(pad \"1\" smd rect (at 4.0 0) (size 0.3 0.5) (layers \"F.Cu\" \"F.Mask\") (net 1 \"PAIR_P\") (uuid \"11060000-0000-4000-8000-000000000005\"))\n";
    os << "\t\t(pad \"2\" smd rect (at 3.4 0) (size 0.3 0.5) (layers \"F.Cu\" \"F.Mask\") (net 2 \"PAIR_N\") (uuid \"11060000-0000-4000-8000-000000000006\"))\n";
    os << "\t)\n";

    // Single-ended loads R1, R2 on the right
    os << "\t(footprint \"\"\n";
    os << "\t\t(layer \"F.Cu\")\n";
    os << "\t\t(at 17.0 6.8)\n";
    os << "\t\t(property \"Reference\" \"R1\" (at 0 0 0) (layer \"F.SilkS\") (hide yes))\n";
    os << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG1\") (uuid \"11060000-0000-4000-8000-000000000007\"))\n";
    os << "\t)\n";
    os << "\t(footprint \"\"\n";
    os << "\t\t(layer \"F.Cu\")\n";
    os << "\t\t(at 17.0 7.6)\n";
    os << "\t\t(property \"Reference\" \"R2\" (at 0 0 0) (layer \"F.SilkS\") (hide yes))\n";
    os << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.3) (layers \"F.Cu\" \"F.Mask\") (net 4 \"SIG2\") (uuid \"11060000-0000-4000-8000-000000000008\"))\n";
    os << "\t)\n";

    // Bottom wall below U1:4 on F.Cu (blocks downward escape inside x < 2.95 while leaving J1's x=3.4..4.0 clear)
    os << "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"11060000-0000-4000-8000-000000000009\")\n";
    os << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n";
    os << "\t\t(polygon (pts (xy 1.5 8.4) (xy 2.95 8.4) (xy 2.95 10.2) (xy 1.5 10.2)))\n";
    os << "\t)\n";

    // Via keepout pocket directly over U1:3..U1:4 (x=1.5..3.25): SIG1/SIG2 must escape past x=3.5 before dropping a via
    os << "\t(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (uuid \"11060000-0000-4000-8000-000000000010\")\n";
    os << "\t\t(keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n";
    os << "\t\t(polygon (pts (xy 1.5 6.1) (xy 3.25 6.1) (xy 3.25 8.3) (xy 1.5 8.3)))\n";
    os << "\t)\n";

    // Optional right-side wall right beside naive PAIR_P (x=3.618 -> copper edge 3.728 < 3.74) so
    // baseline routes legally while any rightward guard-halo detour is blocked and must roll back atomically.
    if (add_blocking_wall) {
        os << "\t(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"B.Cu\") (uuid \"11060000-0000-4000-8000-000000000011\")\n";
        os << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n";
        os << "\t\t(polygon (pts (xy 3.74 1.5) (xy 22.0 1.5) (xy 22.0 11.5) (xy 3.74 11.5)))\n";
        os << "\t)\n";
    }

    // Board outline: left edge at x=1.0 mm leaves no escape room on the left of U1 (x=2.4 mm)
    os << "\t(gr_rect (start 1 1) (end 23 15) (stroke (width 0.1) (type default)) (layer \"Edge.Cuts\"))\n";
    os << "\t(embedded_fonts no)\n";
    os << ")\n";
    return os.str();
}

KiCadDesignRules make_item1106_rules() {
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 200.0;
    rules.board_rules.min_clearance_um = 200.0;
    rules.board_rules.min_via_diameter_um = 500.0;
    rules.board_rules.min_via_drill_um = 300.0;
    rules.board_rules.min_via_annular_width_um = 100.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_hole_to_hole_um = 250.0;
    rules.board_rules.min_copper_edge_clearance_um = 500.0;
    auto& defaults = rules.net_classes.emplace_back();
    defaults.name = "Default";
    defaults.track_width_um = 200.0;
    defaults.clearance_um = 200.0;
    defaults.via_diameter_um = 500.0;
    defaults.via_drill_um = 300.0;
    return rules;
}

}  // namespace

TEST_CASE("Escape-guard frees trapped non-pair IC pads and preserves default-off byte-identity",
          "[diff_pair][item1106]") {
    const KiCadPcb pcb = read_kicad_pcb(make_escape_trap_pcb(false));
    const KiCadDesignRules rules = make_item1106_rules();
    DiffPairIntent pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);
    pair.allowed_layers = {"F.Cu", "B.Cu"};

    // 1. Default-off baseline: escape_guard defaults false and stays byte-identical.
    DiffPairRouteOptions default_opt;
    CHECK_FALSE(default_opt.escape_guard);
    const DiffPairBoardRouteResult base1 = route_diff_pairs(pcb, {pair}, rules, default_opt);
    const DiffPairBoardRouteResult base2 = route_diff_pairs(pcb, {pair}, rules, DiffPairRouteOptions{});
    REQUIRE(base1.all_routed);
    CHECK(base1.routed_pcb_text == base2.routed_pcb_text);
    CHECK_FALSE(base1.escape_guard.enabled);

    // 2. Opt-in escape guard detects >= 2 newly trapped single-ended pads (U1:3, U1:4) and frees them.
    DiffPairRouteOptions guard_opt;
    guard_opt.escape_guard = true;
    guard_opt.escape_guard_max_passes = 3;
    const DiffPairBoardRouteResult guarded = route_diff_pairs(pcb, {pair}, rules, guard_opt);
    REQUIRE(guarded.all_routed);
    REQUIRE(guarded.escape_guard.enabled);
    CHECK(guarded.escape_guard.trapped_pads_before >= 2);
    CHECK(guarded.escape_guard.trapped_pads_after == 0);
    CHECK(guarded.escape_guard.guard_passes_run >= 1);
    CHECK(guarded.escape_guard.guard_passes_run <= 3);
    CHECK(guarded.escape_guard.improved);
    CHECK(guarded.escape_guard.modified);
    CHECK(guarded.escape_guard.probe_expansions > 0);
    REQUIRE(guarded.escape_guard.guard_pad_ids.size() >= 2);
    CHECK(std::is_sorted(guarded.escape_guard.guard_pad_ids.begin(), guarded.escape_guard.guard_pad_ids.end()));
    CHECK(guarded.pairs.front().metrics.endpoints_connected);
    CHECK(guarded.pairs.front().metrics.polarity_preserved);
    CHECK(guarded.pairs.front().metrics.violations.empty());
    CHECK(check_pair_atomicity_invariant(read_kicad_pcb(guarded.routed_pcb_text), {pair}));
    CHECK(guarded.reload_length_check.checked);
    CHECK(guarded.reload_length_check.ok);
    CHECK(guarded.reload_length_check.max_delta_um < 1.0);
}

TEST_CASE("Escape-guard leaves pair routes byte-identical when zero non-pair pads are trapped",
          "[diff_pair][item1106]") {
    SyntheticBoardOpts sopt;
    sopt.four_layer = false;
    sopt.board_w_mm = 30.0;
    sopt.board_h_mm = 16.0;
    std::string raw = make_synthetic_pair_pcb(sopt);
    // Add a well-separated single-ended net far from the pair path (y=3.0 mm).
    raw.insert(raw.rfind("(gr_rect"),
               "\t(net 5 \"FREE_SIG\")\n"
               "\t(footprint \"Test:FREE1\" (layer \"F.Cu\") (at 5 3) "
               "(property \"Reference\" \"R10\" (at 0 0 0) (layer \"F.SilkS\")) "
               "(pad \"1\" smd rect (at 0 0) (size 0.5 0.3) (layers \"F.Cu\") (net \"FREE_SIG\") "
               "(uuid \"11060000-0000-4000-8000-000000000101\")))\n"
               "\t(footprint \"Test:FREE2\" (layer \"F.Cu\") (at 24 3) "
               "(property \"Reference\" \"R11\" (at 0 0 0) (layer \"F.SilkS\")) "
               "(pad \"1\" smd rect (at 0 0) (size 0.5 0.3) (layers \"F.Cu\") (net \"FREE_SIG\") "
               "(uuid \"11060000-0000-4000-8000-000000000102\")))\n");
    const KiCadPcb pcb = read_kicad_pcb(raw);
    const KiCadDesignRules rules = make_item1106_rules();
    const DiffPairIntent pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);

    DiffPairRouteOptions off_opt;
    off_opt.escape_guard = false;
    DiffPairRouteOptions on_opt;
    on_opt.escape_guard = true;

    const DiffPairBoardRouteResult r_off = route_diff_pairs(pcb, {pair}, rules, off_opt);
    const DiffPairBoardRouteResult r_on = route_diff_pairs(pcb, {pair}, rules, on_opt);
    REQUIRE(r_off.all_routed);
    REQUIRE(r_on.all_routed);
    CHECK(r_on.escape_guard.enabled);
    CHECK(r_on.escape_guard.trapped_pads_before == 0);
    CHECK(r_on.escape_guard.trapped_pads_after == 0);
    CHECK(r_on.escape_guard.guard_passes_run == 0);
    CHECK_FALSE(r_on.escape_guard.modified);
    CHECK(r_on.routed_pcb_text == r_off.routed_pcb_text);
}

TEST_CASE("Escape-guard rolls back atomically when re-routing is blocked or violates pair invariants",
          "[diff_pair][item1106]") {
    const KiCadDesignRules rules = make_item1106_rules();

    SECTION("Blocked bypass corridor forces atomic rollback to baseline pair route") {
        const KiCadPcb pcb = read_kicad_pcb(make_escape_trap_pcb(/*add_blocking_ceiling=*/true));
        DiffPairIntent pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);
        pair.allowed_layers = {"F.Cu"};

        DiffPairRouteOptions off_opt;
        off_opt.allow_vias = false;
        const DiffPairBoardRouteResult baseline = route_diff_pairs(pcb, {pair}, rules, off_opt);
        REQUIRE(baseline.all_routed);

        DiffPairRouteOptions on_opt = off_opt;
        on_opt.escape_guard = true;
        on_opt.escape_guard_max_passes = 3;
        const DiffPairBoardRouteResult guarded = route_diff_pairs(pcb, {pair}, rules, on_opt);
        REQUIRE(guarded.all_routed);
        CHECK(guarded.escape_guard.trapped_pads_before >= 2);
        CHECK(guarded.escape_guard.rollbacks >= 1);
        CHECK_FALSE(guarded.escape_guard.modified);
        CHECK(guarded.routed_pcb_text == baseline.routed_pcb_text);
        CHECK(check_pair_atomicity_invariant(read_kicad_pcb(guarded.routed_pcb_text), {pair}));
    }

    SECTION("Tight coupling floor rejects guard pass that degrades coupling and rolls back atomically") {
        const KiCadPcb pcb = read_kicad_pcb(make_escape_trap_pcb(false));
        DiffPairIntent pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);
        pair.allowed_layers = {"F.Cu", "B.Cu"};

        DiffPairRouteOptions off_opt;
        const DiffPairBoardRouteResult baseline = route_diff_pairs(pcb, {pair}, rules, off_opt);
        REQUIRE(baseline.all_routed);

        DiffPairRouteOptions on_opt;
        on_opt.escape_guard = true;
        on_opt.escape_guard_max_passes = 2;
        on_opt.escape_guard_min_coupling_fraction = 0.9999;  // impossible floor -> forces invariant rollback
        const DiffPairBoardRouteResult guarded = route_diff_pairs(pcb, {pair}, rules, on_opt);
        REQUIRE(guarded.all_routed);
        CHECK(guarded.escape_guard.trapped_pads_before >= 2);
        CHECK(guarded.escape_guard.rollbacks >= 1);
        CHECK_FALSE(guarded.escape_guard.modified);
        CHECK(guarded.routed_pcb_text == baseline.routed_pcb_text);
        CHECK(check_pair_atomicity_invariant(read_kicad_pcb(guarded.routed_pcb_text), {pair}));
    }
}

TEST_CASE("Save/reload length invariance stays under 1 um across coupled runs, paired vias, and meanders",
          "[diff_pair][item1106]") {
    SyntheticBoardOpts sopt;
    sopt.four_layer = true;
    sopt.include_stackup = true;
    sopt.load_on_back = true;
    sopt.include_ref_planes = true;
    sopt.include_return_via = true;
    sopt.src_y_p_mm = 7.8;
    sopt.src_y_n_mm = 8.4;
    sopt.dst_y_p_mm = 9.0;
    sopt.dst_y_n_mm = 9.6;

    const KiCadPcb pcb = read_kicad_pcb(make_synthetic_pair_pcb(sopt));
    const KiCadDesignRules rules = make_item1106_rules();
    DiffPairIntent pair = make_pair_intent("PAIR", "PAIR_P", "PAIR_N", 200.0, 200.0);
    pair.allowed_layers = {"F.Cu", "B.Cu"};

    DiffPairRouteOptions ropts;
    ropts.verify_reload_length_invariance = true;
    const DiffPairBoardRouteResult routed = route_diff_pairs(pcb, {pair}, rules, ropts);
    REQUIRE(routed.all_routed);
    REQUIRE(routed.pairs.front().paired_vias.size() >= 1);

    // 1. Coupled run + paired vias written to disk and reloaded via read_kicad_pcb_file.
    const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path();
    const std::filesystem::path routed_path = tmp_dir / "hr_item1106_reload_via.kicad_pcb";
    {
        std::ofstream ofs(routed_path, std::ios::binary);
        ofs << routed.routed_pcb_text;
    }
    std::string reloaded_bytes;
    {
        std::ifstream ifs(routed_path, std::ios::binary);
        reloaded_bytes.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    }
    const DiffPairReloadLengthReport via_rep =
        check_diff_pair_reload_length_invariance(pcb, {pair}, routed, &rules, 1.0);
    REQUIRE(via_rep.checked);
    CHECK(via_rep.ok);
    CHECK(via_rep.max_delta_um < 1.0);
    REQUIRE(via_rep.pairs.size() == 1);
    CHECK(via_rep.pairs.front().in_memory_via_barrel_p_um > 1000.0);
    CHECK(via_rep.pairs.front().reloaded_via_barrel_p_um ==
          Approx(via_rep.pairs.front().in_memory_via_barrel_p_um).margin(0.01));
    CHECK(via_rep.pairs.front().delta_leg_p_um < 1.0);
    CHECK(via_rep.pairs.front().delta_leg_n_um < 1.0);
    CHECK(via_rep.pairs.front().delta_skew_um < 1.0);

    // 2. Compare reloaded PCB file bytes directly against in-memory routed PCB.
    const KiCadPcb pre_save_pcb = read_kicad_pcb(routed.routed_pcb_text);
    const DiffPairReloadLengthReport disk_rep =
        check_diff_pair_reload_length_invariance(pre_save_pcb, reloaded_bytes, {pair}, &rules, 1.0);
    CHECK(disk_rep.ok);
    CHECK(disk_rep.max_delta_um < 1.0);

    // 3. Negative drift detection: perturbing a leg segment in memory by 50 um before reload must fail < 1 um check.
    KiCadPcb perturbed_pre = pre_save_pcb;
    bool shifted = false;
    for (auto& seg : perturbed_pre.segments) {
        if (seg.net_name == "PAIR_P" && norm(seg.end_um - seg.start_um) > 500.0) {
            // Shift a non-endpoint bend or add a 50 um detour delta in the pre-save model
            const Vec2 mid = (seg.start_um + seg.end_um) * 0.5;
            KiCadSegment s1 = seg;
            KiCadSegment s2 = seg;
            s1.end_um = {mid.x, mid.y + 150.0};
            s2.start_um = s1.end_um;
            seg = s1;
            perturbed_pre.segments.push_back(s2);
            shifted = true;
            break;
        }
    }
    REQUIRE(shifted);
    const DiffPairReloadLengthReport bad_rep =
        check_diff_pair_reload_length_invariance(perturbed_pre, reloaded_bytes, {pair}, &rules, 1.0);
    CHECK_FALSE(bad_rep.ok);
    CHECK(bad_rep.max_delta_um >= 1.0);

    std::error_code ec;
    std::filesystem::remove(routed_path, ec);
}

TEST_CASE("Full-board escape-guard reaches 100% completion, 1t==4t determinism, CLI telemetry, and live KiCad DRC",
          "[diff_pair][item1106][live1106]") {
    const std::string pcb_text = make_escape_trap_pcb(false);
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const KiCadDesignRules rules = make_item1106_rules();

    const auto model = make_native_board_for_routing(read_kicad_input(pcb_text, "escape1106"), rules);
    const auto& board = model.board;

    RoutingPlan plan;
    plan.name = "escape1106";
    {
        PlanStage dp;
        dp.id = "diff_pairs";
        dp.kind = PlanStageKind::DiffPairs;
        dp.enabled = true;
        DiffPairsStageParams p;
        p.mode = DiffPairStageMode::Joint;
        auto& spec = p.pair_rules.emplace_back();
        spec.name = "PAIR";
        spec.width_um = 200.0;
        spec.gap_um = 200.0;
        spec.path = {{{"U1-1", "U1-2"}}, {{"J1-1", "J1-2"}}};
        dp.params = std::move(p);
        plan.stages.push_back(std::move(dp));
    }
    {
        PlanStage rt;
        rt.id = "route";
        rt.kind = PlanStageKind::Route;
        rt.enabled = true;
        rt.params = RouteStageParams{};
        plan.stages.push_back(std::move(rt));
    }

    auto run_plan_once = [&](bool enable_guard, int threads) {
        NativePlanInputs inputs{pcb, rules, {}, {}};
        RoutingPlanRunnerOptions ropt;
        ropt.base_options = model.options();
        ropt.base_options.threads = threads;
        ropt.base_options.diff_escape_guard = enable_guard;
        ropt.native = &inputs;
        RoutingPlanRunner runner(std::move(ropt));
        return runner.run(board, plan);
    };

    // 1. Without escape-guard: naive pair routing seals off SIG1/SIG2 -> open connections remain.
    const PlanExecutionReport unguarded = run_plan_once(false, 1);
    CHECK(unguarded.result.connections - unguarded.result.connections_routed > 0);

    // 2. With escape-guard at 1t and 4t: 0 trapped pads, 100% completion, 0 DRC, byte-identical SHA-256.
    std::string sha_ses_1t, sha_pcb_1t, final_pcb_text;
    for (int threads : {1, 4}) {
        const PlanExecutionReport rep = run_plan_once(true, threads);
        INFO(format_plan_report_json(rep, false));
        REQUIRE(rep.ok);
        CHECK(rep.result.connections_routed == rep.result.connections);
        CHECK(verify_routes(board, rep.result, model.options()).empty());
        for (const auto* net : {"PAIR_P", "PAIR_N", "SIG1", "SIG2"}) {
            const int ni = board.net_index(net);
            REQUIRE(ni >= 0);
            CHECK(copper_connected(board, rep.result, ni));
        }

        REQUIRE(rep.stages.size() >= 1);
        REQUIRE(rep.stages[0].diff_escape_guard.has_value());
        const auto& eg = *rep.stages[0].diff_escape_guard;
        CHECK(eg.enabled);
        CHECK(eg.trapped_pads_before >= 2);
        CHECK(eg.trapped_pads_after == 0);
        CHECK(eg.guard_passes_run >= 1);
        CHECK(eg.reload_length_checked);
        CHECK(eg.reload_length_ok);
        CHECK(eg.max_reload_length_delta_um < 1.0);

        const std::string plan_json = format_plan_report_json(rep, false);
        CHECK_THAT(plan_json, ContainsSubstring("\"diff_escape_guard\""));
        CHECK_THAT(plan_json, ContainsSubstring("\"trapped_pads_before\""));
        CHECK_THAT(plan_json, ContainsSubstring("\"trapped_pads_after\": 0"));
        CHECK_THAT(plan_json, ContainsSubstring("\"max_reload_length_delta_um\""));

        std::ostringstream ses;
        write_ses(ses, board, rep.result, "escape1106.ses", "escape1106.dsn");
        const std::string ses_sha = input_sha256(ses.str());
        const std::string pcb_sha = input_sha256(rep.native_pcb_text);
        if (threads == 1) {
            sha_ses_1t = ses_sha;
            sha_pcb_1t = pcb_sha;
            final_pcb_text = rep.native_pcb_text;
        } else {
            CHECK(ses_sha == sha_ses_1t);
            CHECK(pcb_sha == sha_pcb_1t);
        }
    }

    // 3. Live KiCad 10.0.9 DRC (--refill-zones --all-track-errors --severity-all): 0 violations, 0 opens.
    krtest::check_kicad_drc("hr_item1106_escape", final_pcb_text, true);
}

TEST_CASE("CLI parses --diff-escape-guard and reports diff_escape_guard JSON telemetry",
          "[diff_pair][cli][item1106]") {
    std::ostringstream help_out, help_err;
    CHECK(run_cli({"--help"}, help_out, help_err) == kExitOk);
    CHECK_THAT(help_out.str(), ContainsSubstring("--diff-escape-guard"));

    // Verify CLI route with --diff-escape-guard emits diff_escape_guard telemetry in --report JSON.
    const std::filesystem::path tmp = std::filesystem::temp_directory_path();
    const std::filesystem::path dsn_path = tmp / "hr_item1106_cli.dsn";
    const std::filesystem::path ses_path = tmp / "hr_item1106_cli.ses";
    const std::filesystem::path rep_path = tmp / "hr_item1106_cli_report.json";
    {
        std::ofstream ofs(dsn_path, std::ios::binary);
        ofs << "(pcb \"cli1106.dsn\"\n"
               "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad\") (host_version \"10.0.9\"))\n"
               "  (resolution um 10)\n"
               "  (unit um)\n"
               "  (structure\n"
               "    (layer F.Cu (type signal))\n"
               "    (layer B.Cu (type signal))\n"
               "    (boundary (path pcb 0 0 0 20000 0 20000 10000 0 10000 0 0))\n"
               "    (via \"Via[0-1]_500:300_um\")\n"
               "    (rule (width 200) (clearance 200))\n"
               "  )\n"
               "  (placement\n"
               "    (component \"SMD\" (place U1 4000 5000 front 0))\n"
               "    (component \"SMD\" (place U2 16000 5000 front 0))\n"
               "  )\n"
               "  (library\n"
               "    (image \"SMD\" (pin \"P\" 1 0 0))\n"
               "    (padstack \"P\" (shape (rect F.Cu -250 -250 250 250)) (attach off))\n"
               "    (padstack \"Via[0-1]_500:300_um\" (shape (circle F.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n"
               "  )\n"
               "  (network\n"
               "    (net N1 (pins U1-1 U2-1))\n"
               "    (class kicad_default N1 (circuit (use_via \"Via[0-1]_500:300_um\")) (rule (width 200) (clearance 200)))\n"
               "  )\n"
               "  (wiring)\n"
               ")\n";
    }
    std::ostringstream out, err;
    const int rc = run_cli({"--input", dsn_path.string(), "--output", ses_path.string(),
                            "--diff-escape-guard", "--report", rep_path.string(), "--threads", "1"},
                           out, err);
    INFO(err.str());
    REQUIRE(rc == kExitOk);
    std::ifstream ifs(rep_path);
    REQUIRE(ifs.good());
    const std::string rep_json{std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
    CHECK_THAT(rep_json, ContainsSubstring("\"diff_escape_guard\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"trapped_pads_before\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"trapped_pads_after\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"guard_passes_run\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"max_reload_length_delta_um\""));

    std::error_code ec;
    std::filesystem::remove(dsn_path, ec);
    std::filesystem::remove(ses_path, ec);
    std::filesystem::remove(rep_path, ec);
}
