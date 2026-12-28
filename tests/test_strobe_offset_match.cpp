// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

#include "kr/router.hpp"
#include "kr/strobe_offset_match.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using Catch::Approx;

// Two byte lanes, all on F.Cu. The first strobe is a pair, the second a net.
KiCadPcb lane_board(double longest = 11.5, double negative_leg = 10, std::string_view locked = {},
                    double positive_leg = 10) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << R"pcb((kicad_pcb (version 20240108) (generator pcbnew)
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.035))
        (layer "dielectric 1" (type "core") (thickness 1.53) (material "FR4") (epsilon_r 4.3))
        (layer "B.Cu" (type "copper") (thickness 0.035))))
      (net 0 "")
      (gr_rect (start 1 1) (end 32 40) (stroke (width 0.05)) (layer "Edge.Cuts"))
    )pcb";
    int id = 0;
    auto trace = [&](std::string_view name, double y, double length) {
        ++id;
        out << "(net " << id << " \"" << name << "\")\n";
        for (int side : {0, 1}) {
            out << "(footprint \"\" (layer \"F.Cu\") (at " << 5 + side * length << ' ' << y << ")"
                << " (property \"Reference\" \"U" << id << side << "\" (at 0 0) (layer \"F.SilkS\") hide)"
                << " (pad \"1\" smd circle (at 0 0) (size 0.2 0.2) (layers \"F.Cu\")"
                << " (net " << id << " \"" << name << "\")))\n";
        }
        out << "(segment (start 5 " << y << ") (end " << 5 + length << ' ' << y << ")"
            << " (width 0.2) (layer \"F.Cu\") (net " << id << ')'
            << (name == locked ? " (locked yes)" : "") << ")\n";
    };
    trace("DQS_P", 8, positive_leg);
    trace("DQS_N", 8.5, negative_leg);
    trace("DQ0", 14, 10.8);
    trace("DQ1", 19, longest);
    trace("CLK", 25, 12);
    trace("DQ8", 31, 9);
    return read_kicad_pcb(out.str() + ")\n");
}

StrobeOffsetGroup lane(bool time = true) {
    StrobeOffsetGroup g;
    g.data.name = "byte0";
    g.data.net_patterns = {"DQ0", "DQ1"};
    g.reference_pair = "DQS";
    if (time) {
        g.offset_ps = 10;
        g.data.tolerance_ps = 2;
        g.max_skew_ps = 0.1;
    } else {
        g.offset_mm = 1;
        g.data.tolerance_um = 200;
        g.max_skew_mm = 0.01;
    }
    return g;
}

LengthMatchOptions calibrated() {
    LengthMatchOptions options;
    options.calibration.emplace();
    for (const auto* layer : {"F.Cu", "B.Cu"})
        options.calibration->layers.push_back({layer, 10, 0, "fixture"});
    return options;
}

void check_copper(const StrobeOffsetResult& result) {
    INFO(result.reason);
    REQUIRE(result.accepted);
    const auto pcb = read_kicad_pcb(result.tuned_pcb_text);
    Board b;
    b.layers.push_back({"F.Cu", false});
    RouteResult routes;
    for (const auto& n : pcb.nets) {
        if (n.name.empty()) continue;
        const int index = static_cast<int>(b.nets.size());
        auto& net = b.nets.emplace_back();
        net.name = n.name;
        net.width = net.clearance = 200;
        for (const auto* pad : pcb.pads_on_net(n.name)) {
            net.pads.push_back(static_cast<int>(b.pads.size()));
            b.pads.push_back({pad->footprint_ref, pad->pad_number, index, pad->position_um,
                              {{0, pad->copper_shape_world()}}});
        }
        REQUIRE(net.pads.size() == 2);
        auto& route = routes.nets.emplace_back();
        for (const auto* s : pcb.segments_on_net(n.name))
            route.wires.push_back({0, s->width_um, {s->start_um, s->end_um}});
        CHECK(verify_length_matched_board_connectivity(pcb, n.name));
        CHECK(krtest::copper_connected(b, routes, index));
    }
    CHECK(b.nets.size() == 6);
    CHECK(verify_routes(b, routes, RouterOptions{}).empty());
}

void refused(const KiCadPcb& pcb, const StrobeOffsetResult& r, std::string_view reason) {
    INFO(r.reason);
    CHECK_FALSE(r.accepted);
    CHECK_FALSE(r.modified);
    CHECK_FALSE(r.reason.empty());
    if (!reason.empty()) CHECK(r.reason.find(reason) != std::string::npos);
    CHECK(r.tuned_pcb_text == pcb.serialize());
    if (r.initial) {
        REQUIRE(r.final);
        CHECK(r.final->reference.value == r.initial->reference.value);
        REQUIRE(r.final->data.size() == r.initial->data.size());
        for (std::size_t i = 0; i < r.initial->data.size(); ++i)
            CHECK(r.final->data[i].error == r.initial->data[i].error);
    }
}
}  // namespace

TEST_CASE("Strobe accepts both time limits and refuses 115 ps with a fixed pair", "[strobe]") {
    const auto input = lane_board(11.2);
    auto g = lane();
    const auto r = match_strobe_offset(input, g, nullptr, calibrated());
    check_copper(r);
    CHECK_FALSE(r.modified);
    CHECK(r.tuned_pcb_text == input.serialize());
    REQUIRE(r.initial);
    REQUIRE(r.initial->data.size() == 2);
    CHECK(r.initial->reference.value == Approx(100));
    CHECK(r.initial->data[0].value == Approx(108));
    CHECK(r.initial->data[0].error == Approx(-2));
    CHECK(r.initial->data[1].value == Approx(112));
    CHECK(r.initial->data[1].error == Approx(2));

    const auto over = lane_board();
    const auto rejected = match_strobe_offset(over, g, nullptr, calibrated());
    refused(over, rejected, "DQ1");
    REQUIRE(rejected.initial);
    CHECK(rejected.initial->data[1].error == Approx(5));

    g.data.net_patterns = {"DQ1"};
    const auto exact = match_strobe_offset(lane_board(11.5, 10.3, {}, 10.3), g, nullptr, calibrated());
    check_copper(exact);
    REQUIRE(exact.final);
    CHECK_FALSE(exact.modified);
    CHECK(exact.final->reference.value == Approx(103));
    CHECK(exact.final->data.front().value == Approx(115));
    CHECK(exact.final->data.front().error == Approx(2));
}

TEST_CASE("Strobe adds the minimum increase to both legs and tunes only short data", "[strobe]") {
    const auto input = lane_board();
    for (const bool time : {true, false}) {
        auto g = lane(time);
        g.allow_reference_increase = true;
        const double scale = time ? 10 : 1;
        const auto r = match_strobe_offset(input, g, nullptr, calibrated());
        check_copper(r);
        REQUIRE(r.modified);
        REQUIRE(r.final);
        REQUIRE(r.reference_target);
        REQUIRE(r.data_target);
        REQUIRE(r.final->reference.skew);
        REQUIRE(r.final->data.size() == 2);
        CHECK(*r.reference_target == Approx(10.3 * scale));
        CHECK(*r.data_target == Approx(11.3 * scale));
        CHECK(r.final->reference.value == Approx(10.3 * scale).margin(0.0002 * scale));
        CHECK(*r.final->reference.skew == Approx(0).margin(1e-8));
        CHECK(r.final->data[0].value == Approx(11.3 * scale).margin(0.0002 * scale));
        CHECK(r.final->data[1].value == Approx(11.5 * scale));
        for (const auto& p : r.final->data) {
            CHECK(std::abs(p.error) <= 0.2 * scale);
            CHECK(p.error == Approx(p.value - r.final->reference.value - scale));
        }
        const auto board = read_kicad_pcb(r.tuned_pcb_text);
        for (const auto* name : {"DQS_P", "DQS_N", "DQ0"}) CHECK(board.segments_on_net(name).size() > 1);
        for (const auto* name : {"DQ1", "CLK", "DQ8"}) CHECK(board.segments_on_net(name).size() == 1);
        const auto repeat = match_strobe_offset(board, g, nullptr, calibrated());
        CHECK(repeat.accepted);
        CHECK_FALSE(repeat.modified);
        CHECK(repeat.tuned_pcb_text == r.tuned_pcb_text);
    }
}

TEST_CASE("Strobe leaves an in-window data pair alone when its own skew limit passes", "[strobe]") {
    const auto input = lane_board(11.5, 9.6);
    auto g = lane(false);
    g.reference_net = "CLK";
    g.reference_pair.clear();
    g.data.net_patterns = {"DQ8"};
    g.data.diff_pair_names = {"DQS"};
    g.offset_mm = -2.2;
    g.max_skew_mm = 0.4;
    const auto result = match_strobe_offset(input, g);
    check_copper(result);
    const auto board = read_kicad_pcb(result.tuned_pcb_text);
    CHECK(board.segments_on_net("DQ8").size() > 1);
    CHECK(board.segments_on_net("DQS_P").size() == 1);
    CHECK(board.segments_on_net("DQS_N").size() == 1);
}

TEST_CASE("Strobe keeps byte lanes separate and supports negative offsets and driver paths", "[strobe]") {
    const auto input = lane_board();
    for (const bool time : {true, false}) {
        auto g = lane(time);
        g.reference_pair.clear();
        g.reference_net = "CLK";
        g.data.name = "byte1";
        g.data.net_patterns = {"DQ8"};
        g.data.driver_pin = "U60-1";
        g.data.receiver_pins = {"U61-1"};
        if (time) g.offset_ps = -10;
        else g.offset_mm = -1;
        const auto r = match_strobe_offset(input, g, nullptr, calibrated());
        check_copper(r);
        REQUIRE(r.final);
        CHECK(r.modified);
        CHECK(r.final->reference.value == Approx(time ? 120 : 12));
        CHECK(r.final->data.front().value == Approx(time ? 110 : 11).margin(0.002));
        const auto board = read_kicad_pcb(r.tuned_pcb_text);
        for (const auto* name : {"DQS_P", "DQS_N", "CLK", "DQ0", "DQ1"})
            CHECK(board.segments_on_net(name).size() == 1);
    }
}

TEST_CASE("Strobe measures stackup propagation and pair skew independently", "[strobe]") {
    const auto board = lane_board(11.2, 9.8);
    auto g = lane();
    const double rate = microstrip_ps_per_mm(200, 1530, 35, 4.3);
    g.offset_ps = 1.1 * rate;
    g.data.tolerance_ps = 0.21 * rate;
    const auto skew = match_strobe_offset(board, g);
    refused(board, skew, "skew");
    REQUIRE(skew.initial);
    CHECK(skew.delay_model_status == "stackup_calibrated");
    CHECK(skew.initial->reference.value == Approx(9.9 * rate));
    CHECK(*skew.initial->reference.skew == Approx(0.2 * rate));
    g.max_skew_ps = rate;
    const auto accepted = match_strobe_offset(board, g);
    check_copper(accepted);
    CHECK_FALSE(accepted.modified);
    CHECK(accepted.final->data[0].value == Approx(10.8 * rate));

    g.allow_reference_increase = true;
    g.offset_ps = rate;
    g.data.tolerance_ps = 0.2 * rate;
    const auto adjusted = match_strobe_offset(lane_board(), g);
    check_copper(adjusted);
    REQUIRE(adjusted.modified);
    REQUIRE(adjusted.final);
    CHECK(adjusted.final->reference.value == Approx(10.3 * rate).margin(0.002));
    CHECK(adjusted.final->data[0].value == Approx(11.3 * rate).margin(0.002));
    CHECK(adjusted.final->data[1].error <= *g.data.tolerance_ps);
}

TEST_CASE("Strobe restores every path if one leg or one data path is blocked", "[strobe]") {
    auto g = lane(false);
    g.allow_reference_increase = true;
    for (const auto* locked : {"DQS_N", "DQ0"}) {
        const auto input = lane_board(11.5, 10, locked);
        const auto r = match_strobe_offset(input, g);
        refused(input, r, locked == std::string_view("DQ0") ? "DQ0" : "DQS");
    }
}

TEST_CASE("Strobe checks the total uncoupled length on fixed and adjustable pairs", "[strobe]") {
    KiCadDesignRules rules;
    rules.custom_rules = parse_kicad_dru_rules(R"rules((version 1)
        (rule "total" (constraint diff_pair_gap (min 0.29mm) (max 0.31mm))
                      (constraint diff_pair_uncoupled (max 0.1mm))))rules");
    auto g = lane(false);
    g.max_skew_mm = 1;
    const auto uncovered = lane_board(11.1, 9.8);
    refused(uncovered, match_strobe_offset(uncovered, g, &rules), "diff_pair_uncoupled");
    check_copper(match_strobe_offset(lane_board(11.2), g, &rules));
    g.allow_reference_increase = true;
    const auto input = lane_board();
    refused(input, match_strobe_offset(input, g, &rules), "DQS");
}

TEST_CASE("Strobe refuses mixed units, missing paths, overlap and inconsistent fixed targets", "[strobe]") {
    const auto input = lane_board(11.2);
    auto g = lane(false);
    SECTION("two offsets") { g.offset_ps = 1; }
    SECTION("mixed tolerance") { g.data.tolerance_ps = 1; }
    SECTION("negative tolerance") { g.data.tolerance_um = -1; }
    SECTION("nonfinite offset") { g.offset_mm = std::numeric_limits<double>::infinity(); }
    SECTION("two references") { g.reference_net = "CLK"; }
    SECTION("receiver without driver") { g.data.receiver_pins = {"U31-1"}; }
    SECTION("driver with explicit pair") { g.data.driver_pin = "U30-1"; g.data.diff_pair_names = {"DQS"}; }
    SECTION("ambiguous reference") { g.reference_pair.clear(); g.reference_net = "DQ*"; }
    SECTION("same base name for two pairs") {
        auto text = input.serialize();
        for (const auto* name : {"DQ0", "DQ1"}) {
            const std::string replacement = std::string_view(name) == "DQ0" ? "DQS+" : "DQS-";
            for (auto pos = text.find(name); pos != std::string::npos; pos = text.find(name))
                text.replace(pos, 3, replacement);
        }
        const auto duplicate = read_kicad_pcb(text);
        g.data.net_patterns = {"DQ8"};
        refused(duplicate, match_strobe_offset(duplicate, g), "ambiguous");
        return;
    }
    SECTION("absent pair") { g.reference_pair = "absent"; }
    SECTION("data overlaps strobe") { g.data.net_patterns.push_back("DQS_N"); }
    SECTION("missing data net") { g.data.net_patterns.push_back("DQ99"); }
    SECTION("missing data pair") { g.data.diff_pair_names.push_back("unknown"); }
    SECTION("empty data") { g.data.net_patterns.clear(); }
    SECTION("fixed length") { g.data.target_length_um = 12000; }
    SECTION("fixed delay") { g = lane(); g.data.target_delay_ps = 120; }
    SECTION("missing receiver") {
        g.data.net_patterns = {"DQ0"};
        g.data.driver_pin = "U30-1";
        g.data.receiver_pins = {"U31-1", "U91-1"};
    }
    const auto r = match_strobe_offset(input, g, nullptr, calibrated());
    refused(input, r, "");
    detail::JsonValue json;
    std::string error;
    CHECK(detail::StrictJsonParser(format_strobe_offset_report_json(r)).parse(json, error));
}

TEST_CASE("Strobe report uses JSON numbers with a decimal point and escaped names", "[strobe]") {
    auto g = lane(false);
    g.data.name = "byte\n\"0\\";
    g.data.target_length_um = 11000;
    const auto r = match_strobe_offset(lane_board(11.2), g);
    REQUIRE(r.accepted);
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    const auto text = format_strobe_offset_report_json(r);
    {
        struct Restore {
            std::locale previous;
            ~Restore() { std::locale::global(previous); }
        } restore{std::locale::global(std::locale(std::locale::classic(), new Comma))};
        CHECK(text == format_strobe_offset_report_json(r));
    }
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(json, error));
    CHECK(json.obj_val.at("name").str_val == g.data.name);
    CHECK(json.obj_val.at("unit").str_val == "mm");
    CHECK(json.obj_val.at("final").obj_val.at("data").arr_val.at(0).obj_val.at("error").num_val == Approx(-0.2));
}
