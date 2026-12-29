// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/smt_feeder_planner.hpp"

#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {

using namespace kr;
using Planner = SmtFeederSequencePlanner;

SmtJob fixture() {
    SmtJob job;
    auto& m = job.machine;
    m.reach_mm = {-100, -100, 500, 500};
    m.nozzles = {{"N0402", 8}, {"N0603", 2}, {"NSOIC", 1}, {"NQFN", 2}, {"NBGA_Large", 1}};
    m.feeder_banks = {{"front", 12, 8, {0, -30}}};
    job.global_fiducials_mm[SmtSide::Top] = {{0, 0}, {0, 40}, {40, 0}};
    return job;
}

SmtPart part(std::string ref, std::string mpn, double x, int width = 8) {
    return {ref, {mpn, "0402", width}, "N0402", {x, 25}, 0, 0.5};
}

void refused(const SmtJob& job, const std::string& reason) {
    const auto result = Planner::plan(job);
    REQUIRE_FALSE(result.audit.verified());
    CHECK(result.audit.errors.front().find(reason) != std::string::npos);
    CHECK(result.program.feeders.empty());
    CHECK(result.program.steps.empty());
}

SmtPlan checked(const SmtJob& job) {
    auto plan = Planner::plan(job);
    INFO((plan.audit.verified() ? "ok" : plan.audit.errors.front()));
    REQUIRE(plan.audit.verified());
    CHECK(plan.audit.expected == plan.audit.placed);
    CHECK(Planner::verify(job, plan.program).verified());
    return plan;
}

void rejected(const SmtJob& job, const SmtProgram& program, const std::string& reason) {
    const auto audit = Planner::verify(job, program);
    REQUIRE_FALSE(audit.verified());
    CHECK(audit.errors.front().find(reason) != std::string::npos);
}

TEST_CASE("SMT widths, common feeders, blocked slots and indexed trays", "[smt]") {
    auto job = fixture();
    auto& bank = job.machine.feeder_banks.front();
    bank.fixed = {{0, {"A", "0402", 8}}, {1, {"common", "other", 16}}};
    bank.blocked_slots = {3};
    job.parts = {part("R1", "A", 0), part("R2", "A", 20), part("R3", "B", 32, 12),
                 part("C1", "C", 40, 16), part("C2", "D", 56, 24), part("J1", "E", 72, 32),
                 part("U1", "F", 80, 0)};
    job.machine.tray_zones["tray"] = {80, -15};
    auto result = checked(job);
    const auto& feeders = result.program.feeders;
    REQUIRE(feeders.size() == 7);
    CHECK(feeders[0].slot == 0);
    for (std::size_t i = 0; i < feeders.size(); ++i)
        CHECK(feeders[i].width == std::vector<int>{1, 1, 2, 2, 3, 0, 2}[i]);
    CHECK(feeders[5].bank == "tray");
    CHECK(feeders[6].slot == 1);
    SECTION("one slot short") {
        bank.slot_count = 11;
        refused(job, "overflow");
    }
    SECTION("duplicate blocked slot") {
        bank.blocked_slots.push_back(2);
        refused(job, "overlap");
    }
    SECTION("tray overflow") {
        job.parts.push_back(part("U2", "G", 90, 0));
        refused(job, "Tray zone overflow");
    }
    SECTION("replay protects reservations") {
        auto program = result.program;
        program.feeders[0].slot++;
        rejected(job, program, "Moved fixed");
        program = result.program;
        program.feeders.pop_back();
        rejected(job, program, "Missing fixed");
        program = result.program;
        program.feeders[5].bank = "front";
        rejected(job, program, "tray");
    }
}

TEST_CASE("SMT packing preserves space for triples and doubles across fragmented banks", "[smt]") {
    auto job = fixture();
    job.machine.feeder_banks = {{"a", 4, 8, {0, -10}}, {"b", 4, 8, {80, -10}}};
    job.parts = {part("A", "a", 0, 32), part("B", "b", 80, 32), part("C", "c", 40, 16)};
    refused(job, "overflow");
    job.machine.feeder_banks[0].slot_count = 6;
    job.machine.feeder_banks[1].slot_count = 2;
    checked(job);
    job.machine.feeder_banks = {{"a", 4, 8, {0, -10}}, {"b", 3, 8, {80, -10}}};
    job.parts = {part("A", "a", 8), part("B", "b", 80, 32), part("C", "c", 0, 32)};
    auto result = checked(job);
    CHECK(result.program.feeders.front().slot == 0);
    job.parts = {part("A", "a", 0, 32), part("B", "b", 5, 16), part("C", "c", 10, 16)};
    CHECK(checked(job).program.feeders.front().bank == "b");
}

TEST_CASE("SMT two-head station assignment matches exhaustive legal pairs", "[smt]") {
    auto job = fixture();
    auto& bank = job.machine.feeder_banks.front();
    bank.slot_count = 7;
    bank.blocked_slots = {3};
    job.parts = {part("A", "a", 35), part("B", "b", 21, 16), part("C", "a", 37)};
    const auto plan = checked(job);
    double minimum = std::numeric_limits<double>::infinity();
    for (int a = 0; a < 7; ++a)
        for (int b = 0; b < 6; ++b) {
            if (a == 3 || b == 2 || b == 3 || std::abs(a - b) != 2) continue;
            minimum = std::min(minimum, norm(Vec2{a * 8.0 - 35, 55}) + norm(Vec2{a * 8.0 - 37, 55})
                                        + norm(Vec2{b * 8.0 - 21, 55}));
        }
    const auto& stations = plan.program.feeders;
    CHECK(norm(stations[0].pickup_mm - job.parts[0].board_mm) +
          norm(stations[0].pickup_mm - job.parts[2].board_mm) +
          norm(stations[1].pickup_mm - job.parts[1].board_mm) == minimum);
    CHECK(plan.audit.gang_picks == 1);
    job.machine.head_spacing_mm = 16.000001;
    CHECK(checked(job).audit.gang_picks == 0);
    job.machine.head_spacing_mm = 16;
    job.machine.nozzles["N0402"] = 1;
    CHECK(checked(job).audit.gang_picks == 0);
}

TEST_CASE("SMT gang picks reduce carriage travel and cycle time against RefDes order", "[smt]") {
    auto job = fixture();
    job.machine.gantry_heads = 8;
    job.machine.feeder_banks[0].slot_count = 16;
    for (int i = 0; i < 8; ++i) {
        auto p = part("R" + std::to_string(i), "p" + std::to_string(i), 16 * i);
        job.parts.push_back(p);
        p.reference[0] = 'C';
        p.board_mm.y = 50;
        job.parts.push_back(p);
    }
    auto result = checked(job);
    const auto& a = result.audit;
    CHECK(a.gang_picks == 2);
    CHECK(a.cycles == 2);
    CHECK(a.seconds_per_board < a.naive_seconds_per_board);
    CHECK(a.travel_savings_pct > 50);
    CHECK(a.cph == 3600 * 16 / a.seconds_per_board);
    CHECK(a.nozzle_changes == 0);
    const auto json = Planner::json(job, result.program);
    std::reverse(job.parts.begin(), job.parts.end());
    CHECK(Planner::json(job, checked(job).program) == json);
    job.machine.nozzles["N0402"] = 2;
    CHECK(checked(job).audit.cycles == 8);
}

TEST_CASE("SMT neighboring short part precedes a tall part and replay rejects a reversal", "[smt]") {
    auto job = fixture();
    auto tall = part("L1", "inductor", 0, 24);
    tall.height_mm = 12;
    tall.nozzle_class = "NSOIC";
    job.parts = {tall, part("R1", "chip", 5)};
    auto result = checked(job);
    auto& steps = result.program.steps;
    REQUIRE(steps.size() == 2);
    CHECK(steps[0].reference == "R1");
    CHECK(result.audit.nozzle_changes == 1);
    std::swap(steps[0], steps[1]);
    std::swap(steps[0].cycle, steps[1].cycle);
    rejected(job, result.program, "Z-height collision");
    job.machine.clearance_radius_mm = 4.99;
    CHECK(Planner::verify(job, result.program).verified());
    job.parts.push_back(part("R2", "chip", 48));
    job.parts.push_back(tall);
    job.parts.back().reference = "L2";
    job.parts.back().board_mm.x = 50;
    CHECK(checked(job).audit.nozzle_changes == 1);
}

TEST_CASE("SMT checks distinct global marks per fitted side and fine pitch local marks", "[smt]") {
    auto job = fixture();
    auto& marks = job.global_fiducials_mm[SmtSide::Top];
    job.parts = {part("U1", "device", 0, 0)};
    job.machine.tray_zones["left"] = {20, -10};
    auto& p = job.parts.front();
    p.nozzle_class = "NBGA_Large";
    p.line.package = "fbga";
    refused(job, "lead pitch");
    p.lead_pitch_mm = 0.5;
    refused(job, "local U1");
    p.local_fiducials_mm = {{10, 10}, {10, 10}};
    refused(job, "local U1");
    p.local_fiducials_mm.push_back({15, 15});
    CHECK(checked(job).audit.warnings.empty());
    p.line.package = "LQFP";
    p.local_fiducials_mm.clear();
    refused(job, "local U1");
    p.lead_pitch_mm = 0.51;
    marks = {{0, 0}, {0, 0}};
    refused(job, "Top global");
    marks = {{0, 0}, {1, 1}, {2, 2}};
    CHECK(checked(job).audit.warnings.size() == 1);
    p.side = SmtSide::Bottom;
    refused(job, "Bottom global");
    p.dnp = true;
    CHECK(checked(job).program.steps.empty());
}

TEST_CASE("SMT rotated panel repeats populated references exactly once per side and copy", "[smt]") {
    auto job = fixture();
    job.panels = {{{0, 0}, 0}, {{100, 100}, 1}};
    job.parts = {part("R1", "a", 5), part("R2", "b", 5), part("D1", "dummy", 1)};
    job.parts[0].rotation_deg = -30;
    job.parts[1].side = SmtSide::Bottom;
    job.parts[2].dnp = true;
    job.parts[2].nozzle_class.clear();
    job.global_fiducials_mm[SmtSide::Bottom] = {{0, 0}, {40, 40}};
    auto result = checked(job);
    auto& program = result.program;
    REQUIRE(program.steps.size() == 4);
    CHECK(program.feeders.size() == 2);
    const auto& a = result.audit;
    CHECK(a.cph == 3600 * 2 / a.seconds_per_board);
    for (std::size_t i = 0; i < program.steps.size(); ++i) {
        const auto& s = program.steps[i];
        CHECK(s.reference == (i < 2 ? "R1" : "R2"));
        CHECK(s.panel_mm.x == (s.panel ? 125 : 5));
        CHECK(s.panel_mm.y == (s.panel ? 95 : 25));
        if (i < 2) CHECK(s.rotation_deg == (s.panel ? 60 : 330));
    }
    SECTION("DNP injection") {
        program.steps.back().reference = "D1";
        rejected(job, program, "DNP");
    }
    SECTION("board coordinate changed by one representable step") {
        auto& x = program.steps[0].board_mm.x;
        x = std::nextafter(x, 100.0);
        rejected(job, program, "mismatch");
    }
    SECTION("panel or rotation changed") {
        program.steps[1].panel_mm.y += 0.001;
        rejected(job, program, "mismatch");
        program.steps[1].panel_mm.y = 95;
        program.steps[1].rotation_deg += 1;
        rejected(job, program, "mismatch");
    }
    SECTION("missing instance") {
        program.steps.pop_back();
        rejected(job, program, "Missing placement");
    }
}

TEST_CASE("SMT planner names unavailable resources and incomplete inputs", "[smt]") {
    auto job = fixture();
    auto& m = job.machine;
    job.parts = {part("R1", "a", 0)};
    SECTION("unavailable nozzle") {
        m.nozzles.erase("N0402");
        refused(job, "N0402");
    }
    SECTION("unreachable station") {
        m.reach_mm.y0 = 0;
        refused(job, "head reach");
        m.feeder_banks[0].fixed.push_back({2, job.parts[0].line});
        refused(job, "Fixed feeder");
    }
    SECTION("unreachable panel") {
        job.panels.front().offset_mm.x = 600;
        refused(job, "head reach");
    }
    SECTION("illegal machine") {
        m.gantry_heads = 9;
        refused(job, "head count");
        m.gantry_heads = 1;
        refused(job, "head count");
        m.gantry_heads = 2;
        m.head_spacing_mm = 0;
        refused(job, "pitch");
        m.head_spacing_mm = 8;
        m.travel_mm_s = 0;
        refused(job, "timing");
    }
    SECTION("invalid width and height") {
        job.parts.front().line.tape_width_mm = 10;
        refused(job, "Unsupported tape");
        job.parts.front().height_mm = std::numeric_limits<double>::quiet_NaN();
        refused(job, "geometry");
    }
    SECTION("one line cannot require conflicting tooling") {
        job.parts.push_back(job.parts.front());
        refused(job, "duplicate reference");
        job.parts.back().reference = "R2";
        job.parts.back().nozzle_class = "N0603";
        refused(job, "Inconsistent");
        job.parts.back().line.package = "0603";
        CHECK(checked(job).program.feeders.size() == 2);
        job.parts.back().line.package = "0402";
        job.parts.back().line.tape_width_mm = 12;
        CHECK(checked(job).program.feeders.size() == 2);
    }
}

TEST_CASE("SMT independent replay rejects altered pickups, coordinates and placements", "[smt]") {
    auto job = fixture();
    job.parts = {part("A", "A", 0), part("B", "B", 16)};
    auto program = checked(job).program;
    auto& steps = program.steps;
    auto& feeders = program.feeders;
    REQUIRE(steps[0].cycle == steps[1].cycle);
    SECTION("duplicate") {
        steps.push_back(steps[0]);
        rejected(job, program, "Duplicate placement");
        CHECK_THROWS_AS(Planner::json(job, program), std::invalid_argument);
        CHECK_THROWS_AS(Planner::csv(job, program), std::invalid_argument);
    }
    SECTION("slot overlap") {
        feeders[1].slot = feeders[0].slot;
        feeders[1].pickup_mm = feeders[0].pickup_mm;
        rejected(job, program, "overlap");
    }
    SECTION("missing feeder") {
        feeders.pop_back();
        rejected(job, program, "Missing feeder");
    }
    SECTION("wrong cycle, pitch or reach") {
        steps[0].cycle = 0;
        rejected(job, program, "cycle");
        steps[0].cycle = 1;
        steps[1].head = steps[0].head;
        rejected(job, program, "pitch");
        steps[1].head = 2;
        rejected(job, program, "head");
    }
    SECTION("nozzle shortage") {
        job.machine.nozzles["N0402"] = 1;
        rejected(job, program, "unavailable");
    }
    SECTION("pickup changed") {
        feeders[0].pickup_mm.x += 1;
        rejected(job, program, "Wrong pickup");
    }
    SECTION("place in reverse head order") {
        std::reverse(steps.begin(), steps.end());
        CHECK(Planner::verify(job, program).verified());
    }
}

TEST_CASE("SMT verified dry run exports deterministic escaped JSON and rectangular CSV", "[smt]") {
    auto job = fixture();
    job.parts = {part("R1", "A,\"B\"\nC\\D", 1.125)};
    job.global_fiducials_mm[SmtSide::Top].pop_back();
    const auto program = checked(job).program;
    auto json = Planner::json(job, program);
    auto csv = Planner::csv(job, program);
    CHECK(json == Planner::json(job, program));
    CHECK(csv == Planner::csv(job, program));
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(parsed, error));
    const auto& records = parsed.obj_val.at("records").arr_val;
    REQUIRE(records.size() == 4);
    CHECK(records[0].obj_val.at("mpn").str_val == job.parts[0].line.mpn);
    CHECK(records[1].obj_val.at("panel_x_mm").num_val == 1.125);
    CHECK(records[2].obj_val.at("record").str_val == "warning");
    CHECK(records[3].obj_val.at("status").str_val == "verified");
    auto rows = detail::read_csv(csv, "dry run");
    REQUIRE(rows.size() == 5);
    for (const auto& row : rows) CHECK(row.size() == rows.front().size());
    CHECK(rows[1][2] == job.parts[0].line.mpn);
    CHECK(rows[2][0] == "place");
    CHECK(rows[4][0] == "audit");
}


TEST_CASE("SMT 2-opt improves a four-head nearest-neighbour tour in carriage coordinates", "[smt]") {
    auto job = fixture();
    job.machine.gantry_heads = 4;
    auto& bank = job.machine.feeder_banks.front();
    bank.origin_mm = {};
    const std::vector<Vec2> nearest = {{5, 0}, {7, 9}, {12, 6}, {1, 10}};
    Vec2 previous{};
    double greedy = 0;
    for (int i = 0; i < 4; ++i) {
        const auto id = std::to_string(i);
        auto p = part(id, id, 0);
        p.board_mm = nearest[i] + Vec2{16.0 * i, 0};
        bank.fixed.push_back({2 * i, p.line});
        job.parts.push_back(p);
        greedy += norm(nearest[i] - previous);
        previous = nearest[i];
    }
    auto result = checked(job);
    REQUIRE(result.audit.cycles == 1);
    const auto& last = result.program.steps.back();
    const double home = norm(last.panel_mm - Vec2{16.0 * last.head, 0});
    CHECK(result.audit.travel_mm - home < greedy);
    CHECK(result.audit.seconds_per_board == result.audit.travel_mm / 500 + 0.08 + 4 * 0.1);
}

TEST_CASE("SMT replay requires the whole active station inside the calibrated reach", "[smt]") {
    auto job = fixture();
    job.machine.feeder_banks.front().slot_count = 3;
    job.parts = {part("J1", "port", 0, 32)};
    auto program = checked(job).program;
    job.machine.reach_mm.x1 = 15;
    rejected(job, program, "head reach");
    refused(job, "head reach");
    job.machine.feeder_banks.front().fixed.push_back({0, job.parts.front().line});
    refused(job, "Fixed feeder");
}

TEST_CASE("SMT short placement unlocks a closer target on an already picked feeder", "[smt]") {
    auto job = fixture();
    job.parts = {part("A", "a", 0), part("B", "b", 1), part("C", "b", 80)};
    job.parts[1].height_mm = job.parts[2].height_mm = 2;
    const auto result = checked(job);
    CHECK(result.audit.gang_picks == 1);
    CHECK(result.audit.cycles == 2);
    CHECK(result.program.steps.back().reference == "B");
}

}  // namespace
