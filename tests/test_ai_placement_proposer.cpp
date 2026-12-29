// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/ai_placement_proposer.hpp"
#include "kr/board_input.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <algorithm>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>

using namespace kr;

namespace {

std::string part(std::string ref, int net, int x, int y, bool locked, bool header = false) {
    std::string text = "(footprint \"Test:Point\" (layer \"F.Cu\") " + std::string(locked ? "(locked yes)" : "") +
           "(uuid \"" + ref + "-id\") (at " + std::to_string(x) + " " + std::to_string(y) +
           ") (property \"Reference\" \"" + ref + R"(" (at 0 0) (layer "F.SilkS"))
       (fp_rect (start -0.5 -0.5) (end 0.5 0.5) (stroke (width 0.05) (type solid))
          (fill none) (layer "F.CrtYd"))
       (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net )" +
           std::to_string(net) + " \"N" + std::to_string(net) + "\")))\n";
    if (header) {
        text.replace(text.find("(end 0.5 0.5)"), 13, "(end 0.5 3)");
        text.insert(text.find("(pad"), R"((pad "2" smd circle (at 0 2) (size 0.6 0.6) (layers "F.Cu") (net 2 "N2")))");
    }
    return text;
}

KiCadPcb fixture(int channels = 1, std::string extra = "", bool curved = false, bool header = false) {
    std::string text = R"((kicad_pcb (version 20241229) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (47 "F.CrtYd" user))
        (net 0 "")
    )";
    text += curved ? R"((gr_circle (center 16 12) (end 32 12) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))"
                   : R"((gr_rect (start 0 0) (end 32 24) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts")))";
    for (int i = 1; i <= channels; ++i) {
        const auto id = std::to_string(i);
        text += "(net " + id + " \"N" + id + "\")";
        text += part("J" + id, i, 4, 4 + 4 * i, true, header);
        text += part("R" + id, i, 26, 4 + 4 * i, false);
    }
    return read_kicad_pcb(text + extra + ")");
}

PlacementAdviceModel fit() {
    PlacementAdviceModel m;
    m.family = "sensor";
    m.positions_um["R1"] = {5500, -8000};
    m.cost_per_mm = 1;
    m.cost_per_shared_cell = 2;
    return m;
}

PlacementAdviceOptions settings(const KiCadPcb& pcb, const PlacementAdviceModel& m) {
    PlacementAdviceOptions o;
    o.family = "sensor";
    o.approved_model_sha256 = placement_model_sha256(m);
    o.revision_sha256 = input_sha256(pcb.raw_text);
    o.mode = PlacementAdviceMode::Both;
    return o;
}

bool synthetic_check(const KiCadPcb&, const KiCadPcb&, const KiCadDesignRules&,
                     const Board& b, const RouteResult& route) {
    for (std::size_t i = 0; i < b.nets.size(); ++i) {
        if (b.nets[i].pads.size() > 1 && !krtest::copper_connected(b, route, static_cast<int>(i))) return false;
    }
    return verify_routes(b, route, RouterOptions{}).empty();
}

KiCadPcb header_board() {
    return fixture(1, part("U2", 2, 17, 15, false) + R"((net 2 "N2"))", false, true);
}

PlacementAdviceModel header_model() {
    auto m = fit();
    m.positions_um = {{"R1", {5250, -8000}}, {"U2", {5250, -10000}}};
    return m;
}

const PlacementAlternative& find_row(const PlacementAdvice& result, std::string_view id) {
    const auto it = std::find_if(result.ranked.begin(), result.ranked.end(),
                                 [&](const auto& row) { return row.id == id; });
    REQUIRE(it != result.ranked.end());
    return *it;
}

void check_gain(const PlacementAdvice& result, int connections) {
    INFO(result.reason);
    REQUIRE(result.proposed_pcb);
    REQUIRE(result.winner == "example");
    const auto& best = find_row(result, result.winner);
    REQUIRE(best.full);
    CHECK(best.full->complete);
    CHECK(best.full->clean_connections == connections);
    CHECK(best.full->wire_mm > 0);
    CHECK(best.full->vias == 0);
    for (auto id : {"cpu", "input"}) {
        const auto& control = find_row(result, id);
        REQUIRE(control.full);
        CHECK(control.full->clean_connections == connections);
        CHECK(control.full->expansions > best.full->expansions);
    }
    const auto placed = extract_placement_board_from_text(*result.proposed_pcb);
    CHECK(check_placement_legality(placed).legal);
    const auto* j = placed.find_part("J1");
    REQUIRE(j);
    CHECK(j->locked);
    CHECK(j->x_um == 4000);
    CHECK(j->y_um == 8000);
    CHECK(j->side == PlacementSide::Front);
    CHECK(j->angle_deg == 0);
}

}  // namespace

TEST_CASE("Placement advice compares positions and cost with both controls", "[ai-placement]") {
    const auto pcb = header_board();
    const auto m = header_model();
    auto opt = settings(pcb, m);
    for (auto mode : {PlacementAdviceMode::Positions, PlacementAdviceMode::Cost, PlacementAdviceMode::Both}) {
        opt.mode = mode;
        auto result = propose_ai_placement(pcb, opt, &m, synthetic_check);
        REQUIRE(result.ranked.size() >= 3);
        CHECK(result.rejected.empty());
        if (mode != PlacementAdviceMode::Cost) check_gain(result, 2);
        else {
            CHECK(result.reason == "CPU placement ranks first");
            CHECK_FALSE(result.proposed_pcb);
        }
        if (mode != PlacementAdviceMode::Positions) {
            const auto& tight = find_row(result, "affinity");
            const auto& loose = find_row(result, "spread");
            CHECK(tight.hpwl_mm < loose.hpwl_mm);
            CHECK(tight.trial.failed_connections == 0);
            CHECK(tight.trial.expansions < loose.trial.expansions);
            CHECK_FALSE(loose.full);
        }
    }
}

TEST_CASE("Curved outline and repeated channels give the same ranks across workers", "[ai-placement][golden]") {
    const auto pcb = fixture(2, part("C1", 1, 20, 16, false) + part("C2", 1, 20, 5, false), true);
    auto m = fit();
    m.positions_um = {{"R1", {5250, -8000}}, {"C1", {4000, -9250}},
                      {"C2", {5250, -9250}}, {"R2", {5250, -12000}}};
    auto opt = settings(pcb, m);
    auto baseline = propose_ai_placement(pcb, opt, &m, synthetic_check);
    check_gain(baseline, 4);
    const auto& wide = find_row(baseline, "spread");
    CHECK(wide.shared_cells > 0);
    CHECK(wide.cost == wide.hpwl_mm + 2 * wide.shared_cells);
    CHECK(baseline.ranked.front().id == "example");
    for (int workers : {1, 4, 2}) {
        opt.threads = workers;
        const auto r = propose_ai_placement(pcb, opt, &m, synthetic_check);
        CHECK(r.ranked == baseline.ranked);
        CHECK(r.proposed_pcb == baseline.proposed_pcb);
        CHECK(r.winner == baseline.winner);
    }
}

TEST_CASE("A shorter estimate cannot overrule the full route", "[ai-placement]") {
    const auto pcb = fixture(1, part("C1", 1, 20, 16, false) + part("C2", 1, 20, 5, false));
    auto m = fit();
    m.positions_um = {{"R1", {5250, -8000}}, {"C1", {4000, -9250}}, {"C2", {5250, -9250}}};
    const auto result = propose_ai_placement(pcb, settings(pcb, m), &m, synthetic_check);
    CHECK_FALSE(result.proposed_pcb);
    CHECK(result.reason == "no verified gain");
    const auto& example = find_row(result, "example");
    const auto& cpu = find_row(result, "cpu");
    REQUIRE(example.full);
    REQUIRE(cpu.full);
    CHECK(example.hpwl_mm < cpu.hpwl_mm);
    CHECK(example.full->expansions > cpu.full->expansions);
}

TEST_CASE("Explicit illegal placement seeds never reach the ranker", "[ai-placement]") {
    auto pcb = fixture();
    auto m = fit();
    auto opt = settings(pcb, m);
    SECTION("Overlap") { m.positions_um["R1"] = {4000, -8000}; }
    SECTION("Courtyard margin") { m.positions_um["R1"] = {5100, -8000}; }
    SECTION("Custom gap") {
        opt.rules.placement_rules = parse_placement_rules("(rule gap (constraint courtyard_clearance (min 1mm)))");
        REQUIRE(opt.rules.placement_rules.size() == 1);
    }
    SECTION("Locked connector") { m.positions_um["J1"] = {4000, -9000}; }
    SECTION("Locked group") {
        pcb = fixture(1, R"((group "analog" (uuid "g1") (locked yes) (members "R1-id")))");
    }
    SECTION("Unknown selector") { m.positions_um["R9"] = {8000, -12000}; }
    SECTION("Repeated selector") { m.positions_um["R1-id"] = {8000, -12000}; }
    SECTION("Off board") { m.positions_um["R1"] = {-2000, -8000}; }
    SECTION("Curved edge") {
        pcb = fixture(1, "", true);
        m.positions_um["R1"] = {1500, 2500};
    }
    SECTION("Keepout") {
        pcb = fixture(1, R"((zone (net 0) (layer "F.Cu") (keepout (footprints not_allowed))
            (polygon (pts (xy 10 6) (xy 14 6) (xy 14 10) (xy 10 10)))))");
        m.positions_um["R1"] = {12000, -8000};
    }
    SECTION("Hard fence") {
        FloorplanBlock block;
        block.name = "east";
        block.refs = {"R1"};
        block.hard_fence_um = FloorplanBox{16000, -18000, 30000, -2000};
        opt.floorplan.blocks.push_back(block);
    }
    opt.approved_model_sha256 = placement_model_sha256(m);
    opt.revision_sha256 = input_sha256(pcb.raw_text);
    const auto r = propose_ai_placement(pcb, opt, &m, synthetic_check);
    INFO(r.reason);
    REQUIRE_FALSE(r.ranked.empty());
    CHECK(std::count(r.rejected.begin(), r.rejected.end(), "example") == 1);
    for (const auto& row : r.ranked) CHECK(row.id != "example");
}

TEST_CASE("Placement advice abstains when the model or the evidence is uncertain", "[ai-placement]") {
    const auto pcb = header_board();
    auto m = header_model();
    auto opt = settings(pcb, m);
    const PlacementAdviceModel* active = &m;
    PlacementCertification checker = synthetic_check;
    std::string expected;
    SECTION("Absent model") { active = nullptr; }
    SECTION("Unseen family") { opt.family = "radio"; }
    SECTION("No approval") { opt.approved_model_sha256.clear(); }
    SECTION("Stale board") { opt.revision_sha256 = input_sha256("old"); expected = "stale board"; }
    SECTION("Changed fit") { m.cost_per_mm = 3; expected = "model unavailable"; }
    SECTION("Changed pose") { m.positions_um["R1"].x += 1; expected = "model unavailable"; }
    SECTION("Abstention") { m.abstain = true; }
    SECTION("Corrupt weight") { m.cost_per_mm = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("Corrupt position") { m.positions_um["R1"].x = std::numeric_limits<double>::infinity(); }
    SECTION("Negative bound") { m.error_bound = -1; }
    SECTION("Cost overflow") {
        m.cost_per_mm = std::numeric_limits<double>::max() / 4;
        opt.approved_model_sha256 = placement_model_sha256(m);
        expected = "invalid cost";
    }
    SECTION("Invalid budget") { opt.full_budget = 0; }
    SECTION("Short trials stop early") { opt.trial_budget = 1; }
    SECTION("Unknown gap") {
        opt.rules.placement_rules = parse_placement_rules("(rule bad (constraint physical_clearance (min 5xyz)))");
    }
    SECTION("Touching intervals") {
        m.error_bound = 0.25;
        opt.approved_model_sha256 = placement_model_sha256(m);
        expected = "cost intervals overlap";
    }
    SECTION("Equal model costs") {
        m.cost_per_mm = 0;
        opt.approved_model_sha256 = placement_model_sha256(m);
        expected = "cost intervals overlap";
    }
    SECTION("No independent checks") {
        checker = {};
        expected = "independent checks incomplete";
    }
    SECTION("Rejected evidence") {
        checker = [](const auto&...) { return false; };
        expected = "independent checks incomplete";
    }
    SECTION("Checker failed") {
        checker = [](const auto&...) -> bool { throw std::runtime_error("check failed"); };
        expected = "check failed";
    }
    const auto r = propose_ai_placement(pcb, opt, active, checker);
    CHECK_FALSE(r.proposed_pcb);
    CHECK_FALSE(r.reason.empty());
    CHECK(r.winner.empty());
    if (!expected.empty()) CHECK(r.reason == expected);
    if (expected == "cost intervals overlap") {
        REQUIRE(r.ranked.size() > 1);
        for (const auto& row : r.ranked) CHECK_FALSE(row.full);
    }
}

TEST_CASE("Disabled placement advice preserves the default placement and session", "[ai-placement][golden]") {
    const auto pcb = header_board();
    const auto original = pcb.raw_text;
    auto defaults = [&] {
        const auto initial = extract_placement_board(pcb);
        const auto cpu = place_board(build_placer_board_from_placement(initial, pcb));
        REQUIRE(cpu.ok);
        const auto written = apply_placement_moves_to_pcb_text(original, extract_placement_moves(initial, cpu.board));
        REQUIRE(written.ok);
        const auto placed = read_kicad_pcb(written.pcb_text);
        const auto b = build_router_board_from_kicad_pcb(placed, extract_placement_board(placed));
        const auto route = route_board(b, RouterOptions{});
        REQUIRE(synthetic_check(pcb, placed, {}, b, route));
        std::ostringstream session;
        write_ses(session, b, route, "test", "test.dsn");
        return std::pair{written.pcb_text, session.str()};
    };
    const auto before = defaults();
    const auto m = header_model();
    const auto off = propose_ai_placement(pcb, {}, &m, synthetic_check);
    CHECK(off.ranked.empty());
    CHECK_FALSE(off.proposed_pcb);
    CHECK(defaults() == before);
    // A designer can discard a complete proposal without changing either artifact.
    REQUIRE(propose_ai_placement(pcb, settings(pcb, m), &m, synthetic_check).proposed_pcb);
    CHECK(pcb.raw_text == original);
    CHECK(defaults() == before);
}

TEST_CASE("A group cannot split even if each new pose fits", "[ai-placement]") {
    const auto pcb = fixture(1, R"((group "pair" (uuid "g") (members "R1-id" "J1-id")))");
    const auto m = fit();
    const auto result = propose_ai_placement(pcb, settings(pcb, m), &m, synthetic_check);
    CHECK_FALSE(result.proposed_pcb);
    CHECK(result.reason == "CPU placement failed verification");
}

TEST_CASE("Short trials detect a legal placement behind a routing barrier", "[ai-placement]") {
    const auto pcb = fixture(1, R"((zone (net 0) (layers "F.Cu" "B.Cu")
        (keepout (tracks not_allowed) (vias not_allowed) (footprints allowed))
        (polygon (pts (xy 10 0) (xy 12 0) (xy 12 24) (xy 10 24)))))");
    const auto m = fit();
    const auto result = propose_ai_placement(pcb, settings(pcb, m), &m, synthetic_check);
    CHECK(find_row(result, "input").trial.failed_connections == 1);
    CHECK(result.ranked.front().trial.failed_connections == 0);
    CHECK_FALSE(result.proposed_pcb);
}

TEST_CASE("Equal legal costs use the candidate ID and keep the CPU default", "[ai-placement]") {
    const auto pcb = fixture(1, part("C1", 1, 20, 16, false));
    auto m = fit();
    m.positions_um = {{"R1", {5250, -8000}}, {"C1", {6500, -8000}}};
    const auto result = propose_ai_placement(pcb, settings(pcb, m), &m, synthetic_check);
    REQUIRE(result.ranked.size() >= 2);
    CHECK(result.ranked[0].cost == result.ranked[1].cost);
    CHECK(result.ranked[0].id == "cpu");
    CHECK(result.ranked[1].id == "example");
    CHECK(result.reason == "cost intervals overlap");
    CHECK_FALSE(result.proposed_pcb);
}
