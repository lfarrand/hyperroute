// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/msl_lot_xray_planner.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace {

using namespace kr;
using Lots = MslLotPlanner;
using Views = XrayViewPlanner;
constexpr int hour = 3600;

MslShift simple() {
    return {{{"r1", "A", Msl::M5A, 6, 24, 0, 22}, {"r2", "B", Msl::M3, 9, 168}},
            {{"L1", {{"A", 3}}, 3 * hour, 600, 2400},
             {"L2", {{"B", 4}}, 4 * hour, 600, 2400}}, 1, 0, 600};
}

TEST_CASE("Reel exposure includes prior use, setup, queue and reflow", "[msl1005]") {
    auto shift = simple();
    shift.lots.push_back({"L3", {{"A", 3}}, 5 * hour, 600, 2400});
    const auto plan = Lots::plan(shift);
    CHECK_FALSE(plan.due_order);
    REQUIRE(plan.selected);
    const auto& runs = plan.selected->runs;
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].queue_start_s == 600);
    CHECK(runs[0].reflow_s == hour);
    CHECK(runs[1].lot_id == "L3");
    CHECK(runs[1].draws[0].remaining == 0);
    CHECK(runs[1].draws[0].exposure_hours == 22 + 6600.0 / hour);
    CHECK(runs[2].draws[0].opened_at == 6600);
    CHECK(runs[2].draws[0].exposure_hours == 1);
    CHECK(Lots::verify(shift, *plan.selected));
    shift.reels[0].accumulated_exposure_hours = 23;
    CHECK_FALSE(Lots::plan(shift).selected);
    shift.lots.pop_back();
    REQUIRE(Lots::plan(shift).selected);
    shift.lots[0].queue_s++;
    CHECK_FALSE(Lots::plan(shift).selected);
    shift.lots[0].queue_s--;
    shift.reels[0].floor_life_hours = 1;
    shift.reels[0].accumulated_exposure_hours = 1e-18;
    CHECK_FALSE(Lots::plan(shift).selected);
}

TEST_CASE("Do not round exposure into the allowed interval", "[msl1005]") {
    auto shift = simple();
    shift.lots.resize(1);
    shift.reload_s = 0;
    auto& lot = shift.lots.front();
    lot.queue_s = 0;
    auto& reel = shift.reels.front();
    SECTION("Prior exposure exceeds 25 seconds by a fraction of a second") {
        reel.floor_life_hours = 1;
        reel.accumulated_exposure_hours = std::nextafter(25.0 / hour, 1.0);
        lot.process_s = hour - 25;
    }
    SECTION("The floor limit is just below 283 seconds") {
        reel.floor_life_hours = std::nextafter(283.0 / hour, 0.0);
        reel.accumulated_exposure_hours = 0.0625;
        lot.process_s = 283 - 225;
    }
    CHECK_FALSE(Lots::plan(shift).selected);
    --lot.process_s;
    CHECK(Lots::plan(shift).selected);
}

TEST_CASE("Only a completed qualified bake resets the reel clock", "[msl1005]") {
    auto shift = simple();
    shift.start_s = 3 * hour;
    shift.lots.resize(1);
    shift.lots[0].due_s = 4 * hour;
    auto& reel = shift.reels.front();
    reel.msl_level = Msl::M6;
    reel.floor_life_hours = 2;
    CHECK_FALSE(Lots::plan(shift).selected);
    reel.validated_bake_state = ReelBake{0, 2 * hour, 125, true};
    reel.min_bake_c = 124;
    reel.max_bake_c = 126;
    reel.min_bake_s = 2 * hour;
    const auto plan = Lots::plan(shift);
    REQUIRE(plan.selected);
    CHECK(plan.selected->runs.front().draws.front().exposure_hours == 2);
    auto& bake = *reel.validated_bake_state;
    SECTION("No validation") { bake.validated = false; }
    SECTION("The carrier prohibits baking") { reel.bake_banned = true; }
    SECTION("The bake was short") { --bake.end_s; }
    SECTION("The oven was cold") { bake.temperature_c = 123; }
    SECTION("The oven was hot") { bake.temperature_c = 127; }
    SECTION("The bake preceded opening") { reel.opened_at = 1; }
    SECTION("The bake has not finished") { bake.end_s = shift.start_s + 1; }
    SECTION("No qualified duration") { reel.min_bake_s = 0; }
    CHECK_THROWS_AS(Lots::plan(shift), std::invalid_argument);
}

TEST_CASE("Use physical reel stock once and keep spare feeders when possible", "[msl1005]") {
    auto shift = simple();
    shift.reels.front().accumulated_exposure_hours = 0;
    shift.lots.push_back({"L3", {{"A", 3}}, 5 * hour, 600, 2400});
    shift.feeder_slots = 2;
    auto plan = Lots::plan(shift);
    REQUIRE(plan.due_order);
    CHECK(plan.selected == plan.due_order);
    CHECK(plan.selected->feeder_changes == 2);
    CHECK(plan.selected->runs[2].loads.empty());
    shift.reels[0].qty_available = 5;
    CHECK_FALSE(Lots::plan(shift).selected);
    CHECK_FALSE(Lots::verify(shift, *plan.selected));
    shift.reels.push_back({"r3", "A", Msl::M4, 3, 72});
    shift.lots[2].demand[0].quantity = 5;
    plan = Lots::plan(shift);
    REQUIRE(plan.selected);
    CHECK(plan.selected->runs[0].draws[0].reel_id == "r3");
    CHECK(plan.selected->feeder_changes == 3);
    CHECK(Lots::verify(shift, *plan.selected));
    shift.lots[2].demand = {{"A", 3}, {"A", 3}};
    CHECK_FALSE(Lots::plan(shift).selected);
    shift.lots[2].demand = {{"A", 2}, {"A", 3}};
    REQUIRE(Lots::plan(shift).selected);
    shift.lots[2].demand.push_back({"B", 1});
    shift.feeder_slots = 1;
    CHECK_FALSE(Lots::plan(shift).selected);
}

TEST_CASE("A tight deadline can force a physical reload with no savings", "[msl1005]") {
    auto shift = simple();
    shift.reels[0].accumulated_exposure_hours = 21;
    shift.lots[0].due_s = hour;
    shift.lots[1].due_s = 2 * hour;
    shift.lots.push_back({"L3", {{"A", 3}}, 3 * hour, 600, 2400});
    const auto plan = Lots::plan(shift);
    REQUIRE(plan.selected);
    CHECK(plan.selected == plan.due_order);
    CHECK(plan.selected->feeder_changes == 3);
    CHECK(plan.selected->runs[2].draws[0].opened_at == 0);
    CHECK(plan.selected->runs[2].draws[0].exposure_hours == 24);
    shift.reels[0].accumulated_exposure_hours += 0.01;
    CHECK_FALSE(Lots::plan(shift).selected);
}

TEST_CASE("The baseline must keep the correct idle reel", "[msl1005]") {
    auto shift = simple();
    shift.feeder_slots = 2;
    shift.reels[0].accumulated_exposure_hours = 0;
    shift.reels.push_back({"r3", "C", Msl::M3, 5, 168});
    shift.lots.push_back({"L3", {{"C", 5}}, 5 * hour, 600, 2400});
    shift.lots.push_back({"L4", {{"B", 2}}, 6 * hour, 600, 2400});
    shift.lots.back().allowed_steps = std::set<std::string>{"queue", "reflow"};
    const auto plan = Lots::plan(shift);
    REQUIRE(plan.due_order);
    CHECK(plan.due_order->runs[2].mounted == std::set<std::string>{"r2", "r3"});
    CHECK(plan.due_order->feeder_changes == 3);
    CHECK(plan.selected == plan.due_order);
}

TEST_CASE("Process permissions apply to actual steps and reloads", "[msl1005]") {
    auto shift = simple();
    auto& lot = shift.lots[1];
    lot.process_steps = {"wash"};
    lot.allowed_steps = std::set<std::string>{"wash", "queue", "reflow", "open", "reload"};
    REQUIRE(Lots::plan(shift).selected);
    for (const auto* step : {"open", "reload", "queue", "wash", "reflow"}) {
        lot.allowed_steps->erase(step);
        CHECK_FALSE(Lots::plan(shift).selected);
        lot.allowed_steps->insert(step);
    }
    lot.allowed_steps->clear();
    CHECK_FALSE(Lots::plan(shift).selected);
    lot.allowed_steps.reset();
    lot.process_steps = {"bake"};
    CHECK_FALSE(Lots::plan(shift).selected);
    lot.process_steps.clear();
    lot.due_s = hour - 1;
    CHECK_FALSE(Lots::plan(shift).selected);
    lot.due_s = hour;
    REQUIRE(Lots::plan(shift).selected);
    shift.start_s = std::numeric_limits<std::int64_t>::max() - 10;
    for (auto& row : shift.lots) row.due_s = std::numeric_limits<std::int64_t>::max();
    CHECK_FALSE(Lots::plan(shift).selected);
}

TEST_CASE("Reject invalid reel and lot evidence", "[msl1005]") {
    auto shift = simple();
    SECTION("Repeated reel") { shift.reels.push_back(shift.reels.front()); }
    SECTION("Repeated lot") { shift.lots.push_back(shift.lots.front()); }
    SECTION("Unknown level") { shift.reels[0].msl_level = Msl::Unknown; }
    SECTION("Extended label") { shift.reels[0].floor_life_hours = 25; }
    SECTION("Unknown prior exposure") {
        shift.reels[0].accumulated_exposure_hours = std::numeric_limits<double>::quiet_NaN();
    }
    SECTION("The clock cannot represent the limit in seconds") {
        shift.reels[0].msl_level = Msl::M1;
        shift.reels[0].floor_life_hours = std::numeric_limits<double>::max();
    }
    SECTION("Bad clock") { shift.reload_s = -1; }
    SECTION("Negative demand") { shift.lots[0].demand[0].quantity = -1; }
    CHECK_THROWS_AS(Lots::plan(shift), std::invalid_argument);
}

TEST_CASE("Reject a modified production record", "[msl1005]") {
    const auto shift = simple();
    auto schedule = Lots::plan(shift).selected.value();
    auto& run = schedule.runs[0];
    SECTION("Missing lot") { schedule.runs.pop_back(); }
    SECTION("Repeated lot") { schedule.runs.back() = run; }
    SECTION("Unknown lot") { run.lot_id = "X"; }
    SECTION("Unlisted reel") { run.draws[0].reel_id = "X"; }
    SECTION("Missing draw") { run.draws.clear(); }
    SECTION("False reset") { run.draws[0].exposure_hours = 1; }
    SECTION("Wrong stock") { run.draws[0].remaining++; }
    SECTION("Wrong cost") { schedule.feeder_changes = 0; }
    SECTION("Wrong clock") { run.reflow_s--; }
    CHECK_FALSE(Lots::verify(shift, schedule));
}

// The ten shift cards specify the order of due dates. Each lot uses the
// common passive reel and one device reel. Both feeder slots must be full.
MslShift card(std::string_view order, int index) {
    MslShift shift;
    shift.feeder_slots = 2;
    shift.reload_s = 65 + 5 * index;
    shift.reels = {{"P", "P", Msl::M2, 0, 8760, 0, 500},
                   {"A", "A", Msl::M5A, 0, 24, 0, 21},
                   {"B", "B", Msl::M4, 0, 72, 0, 65},
                   {"C", "C", Msl::M3, 0, 168},
                   {"D", "D", Msl::M5, 0, 48}};
    int i = 0;
    for (const char device : order) {
        const int qty = 10 + (index * 7 + i * 3) % 23;
        shift.reels[0].qty_available += 4 * qty;
        shift.reels[device - 'A' + 1].qty_available += qty;
        shift.lots.push_back({std::to_string(i), {{"P", 4 * qty}, {std::string(1, device), qty}},
                              2100 + 1240 * i + 80 * index, 120 + index, 500 + 10 * qty});
        ++i;
    }
    return shift;
}

// This oracle has no scheduler state. Count transitions directly on every
// permutation of a two-slot card. Check deadlines and the short A clock.
std::pair<int, int> enumerate(const MslShift& shift) {
    std::vector<std::size_t> order(shift.lots.size());
    std::iota(order.begin(), order.end(), 0);
    int baseline = -1, best = 100;
    do {
        int changes = 1;
        std::int64_t finish = shift.reload_s;
        std::string previous;
        bool valid = true;
        for (const auto i : order) {
            const auto& lot = shift.lots[i];
            const auto& part = lot.demand[1].part_id;
            if (previous != part) {
                ++changes;
                finish += shift.reload_s;
            }
            finish += lot.queue_s + lot.process_s;
            if (finish > lot.due_s || (part == "A" && finish > 3 * hour)) valid = false;
            previous = part;
        }
        if (baseline == -1) baseline = valid ? changes : 0;
        if (valid) best = std::min(best, changes);
    } while (std::next_permutation(order.begin(), order.end()));
    return {baseline, best};
}

TEST_CASE("Ten held-out shift cards match exact enumeration", "[msl1005]") {
    std::array<double, 10> savings{};
    int index = 0;
    for (const auto* order : {"ABCACB", "BABACD", "ACBABC", "CDACDBA", "BADBCA",
                              "ADBCCBA", "CABDBAC", "BCDACBA", "ABCDACBD", "CACBDABA"}) {
        CAPTURE(order);
        auto shift = card(order, index);
        const auto [baseline, best] = enumerate(shift);
        const auto plan = Lots::plan(shift);
        REQUIRE(plan.due_order);
        REQUIRE(plan.selected);
        CHECK(plan.due_order->feeder_changes == static_cast<std::size_t>(baseline));
        CHECK(plan.selected->feeder_changes == static_cast<std::size_t>(best));
        CHECK(Lots::verify(shift, *plan.due_order));
        CHECK(Lots::verify(shift, *plan.selected));
        std::map<std::string, int> stock;
        std::map<std::string, std::int64_t> openings;
        for (const auto& reel : shift.reels) {
            stock[reel.reel_id] = reel.qty_available;
            if (reel.opened_at) openings[reel.reel_id] = *reel.opened_at;
        }
        for (const auto& run : plan.selected->runs) {
            const auto& lot = shift.lots.at(std::stoul(run.lot_id));
            CHECK(run.reflow_s <= lot.due_s);
            REQUIRE(run.draws.size() == 2);
            for (std::size_t i = 0; i < 2; ++i) {
                const auto& draw = run.draws[i];
                const auto it = std::find_if(shift.reels.begin(), shift.reels.end(),
                    [&](const auto& r) { return r.reel_id == draw.reel_id; });
                REQUIRE(it != shift.reels.end());
                const auto& reel = *it;
                CHECK(reel.part_id == lot.demand[i].part_id);
                CHECK(draw.quantity == lot.demand[i].quantity);
                stock.at(draw.reel_id) -= draw.quantity;
                CHECK(stock.at(draw.reel_id) >= 0);
                CHECK(draw.remaining == stock.at(draw.reel_id));
                const auto opened = openings.try_emplace(draw.reel_id, run.start_s).first->second;
                CHECK(draw.opened_at == opened);
                const auto exposure = reel.accumulated_exposure_hours +
                                      static_cast<double>(run.reflow_s - opened) / hour;
                CHECK(exposure == draw.exposure_hours);
                CHECK(exposure <= reel.floor_life_hours);
            }
        }
        for (const auto& [id, left] : stock) CHECK(left == 0);
        savings[index++] = 100.0 * (baseline - best) / baseline;
        std::reverse(shift.reels.begin(), shift.reels.end());
        std::reverse(shift.lots.begin(), shift.lots.end());
        CHECK(Lots::plan(shift) == plan);
    }
    std::sort(savings.begin(), savings.end());
    CHECK(savings[4] == 100.0 / 3);
    CHECK(savings[5] == 37.5);
    CHECK((savings[4] + savings[5]) / 2 >= 15);
}

using enum XrayDefect;
constexpr std::array<XrayPair, 10> pairs{{
    {Void, HeadInPillow}, {Void, Bridge}, {Void, OpenNonWet}, {Void, InsufficientSolder},
    {HeadInPillow, Bridge}, {HeadInPillow, OpenNonWet}, {HeadInPillow, InsufficientSolder},
    {Bridge, OpenNonWet}, {Bridge, InsufficientSolder}, {OpenNonWet, InsufficientSolder}
}};

XrayCalibration calibration() {
    return {true, 300, 10, 50, 200, 3, 1000, 4000, 8, 12, {}};
}

// Synthetic reference coupons. Each row gives projected feature gaps in um.
// The solver only sees the reference rows. The second coupon stays blind.
using Coupon = std::array<std::array<int, 10>, 8>;
constexpr Coupon bga_reference{{
    {62, 84, 54, 18, 72,  6, 12, 88, 45, 11},
    {49, 72, 40, 25, 53,  9, 14, 64, 42, 19},
    {21, 62, 22, 53, 74, 12, 18, 75, 48, 14},
    {18, 52, 21, 41, 54, 16, 20, 71, 42, 19},
    {15, 39, 19, 13, 47, 21, 44, 56, 16, 25},
    {18, 45, 22, 15, 58, 18, 39, 41, 22, 21},
    {23, 38, 16, 20, 43, 22, 24, 37, 15, 47},
    {15, 43, 18, 21, 36, 25, 23, 41, 16, 43}
}};
constexpr Coupon bga_blind{{
    {55, 79, 61, 12, 74, 10, 10, 90, 47, 14},
    {41, 64, 35, 24, 60, 14, 12, 65, 39, 22},
    {20, 58, 24, 48, 68, 10, 19, 73, 46, 17},
    {19, 58, 18, 45, 58, 19, 24, 67, 44, 24},
    {12, 44, 17, 17, 41, 22, 47, 61, 15, 24},
    {22, 44, 19, 19, 53, 13, 42, 37, 25, 23},
    {20, 35, 17, 22, 39, 24, 25, 42, 19, 42},
    {21, 47, 25, 19, 40, 23, 22, 45, 11, 46}
}};

constexpr Coupon qfn_reference{{
    {45, 56, 50, 15, 52, 11, 22, 63, 40, 12},
    {46, 57, 46, 19, 56,  8, 19, 65, 42, 22},
    {37, 48, 23, 55, 49, 14, 17, 62, 43, 23},
    {41, 54, 25, 52, 57, 12, 16, 67, 48, 20},
    {23, 47, 15, 21, 52, 16, 43, 25, 14, 38},
    {18, 43, 17, 19, 49, 17, 42, 21, 15, 43},
    {45, 38, 24, 23, 22, 25, 15, 48, 11, 52},
    {49, 42, 21, 21, 24, 23, 17, 52, 16, 45}
}};
constexpr Coupon qfn_blind{{
    {44, 53, 53, 17, 56,  9, 23, 60, 37, 14},
    {43, 55, 50, 16, 52, 13, 20, 69, 39, 25},
    {39, 53, 19, 51, 44, 11, 18, 59, 47, 20},
    {46, 50, 22, 56, 51, 15, 20, 68, 44, 18},
    {19, 46, 20, 17, 53, 19, 41, 23, 17, 35},
    {17, 39, 22, 17, 46, 19, 44, 25, 13, 48},
    {49, 40, 22, 20, 19, 24, 19, 46, 12, 49},
    {46, 39, 24, 17, 23, 22, 21, 49, 17, 46}
}};

XrayRecipe recipe(bool qfn, const Coupon& coupon) {
    XrayRecipe result{qfn ? "QFN-48 0.5 mm" : "BGA-256 0.4 mm", {pairs.begin(), pairs.end()}, {}};
    for (std::size_t i = 0; i < coupon.size(); ++i) {
        const int n = static_cast<int>(i);
        const XrayAngle angle{15000 + (n / 4) * 20000, (n % 4) * 90000};
        auto view = calibration();
        if (qfn) {
            view.source_object_mm = 60;
            view.object_detector_mm = 180;
            view.lever_um = 3500;
            view.noise_counts = 14;
        }
        view.attenuation_permille += 20 * (n / 4);
        for (std::size_t j = 0; j < pairs.size(); ++j) {
            const int neighbor = (j == 1 && n < 4) ? 410 : 90;
            const int opposite = qfn && (j == 9 || n == 0) ? 530 : 65;
            view.measurements[pairs[j]] = {coupon[i][j], 120, neighbor, opposite};
        }
        result.views.emplace(angle, view);
    }
    return result;
}

// Check every subset, including all ties and the empty set.
std::set<XrayAngle> minimum(const XrayPlan& full) {
    std::set<XrayAngle> best;
    for (const auto& [angle, seen] : full.observable) best.insert(angle);
    for (unsigned mask = 0; mask < (1U << full.observable.size()); ++mask) {
        std::set<XrayPair> covered;
        std::set<XrayAngle> trial;
        unsigned bit = 1;
        for (const auto& [angle, seen] : full.observable) {
            if (mask & bit) {
                trial.insert(angle);
                covered.insert(seen.begin(), seen.end());
            }
            bit <<= 1;
        }
        if (covered == full.resolved &&
            (trial.size() < best.size() || (trial.size() == best.size() && trial < best))) best = trial;
    }
    return best;
}

TEST_CASE("Blind BGA and QFN scans preserve the full set of distinctions", "[msl1005]") {
    for (const bool qfn : {false, true}) {
        const auto training = recipe(qfn, qfn ? qfn_reference : bga_reference);
        const auto plan = Views::plan(training);
        REQUIRE(Views::verify(training, plan));
        CHECK(Views::plan(training) == plan);
        CHECK(plan.selected == minimum(plan));
        const auto held = recipe(qfn, qfn ? qfn_blind : bga_blind);
        // Each digit identifies a pair in the table above. Check each angle
        // against the coupon labels before we compare the two scans.
        constexpr std::array<std::string_view, 8> bga_labels{
            "012478", "012478", "13478", "13478", "1467", "1467", "1479", "1479"};
        constexpr std::array<std::string_view, 8> qfn_labels{
            "", "02478", "03478", "03478", "146", "146", "017", "017"};
        const auto& labels = qfn ? qfn_labels : bga_labels;
        auto measured = Views::plan(held);
        std::size_t row = 0;
        for (const auto& [angle, visible] : measured.observable) {
            std::set<XrayPair> expected;
            for (const char digit : labels.at(row++)) expected.insert(pairs.at(digit - '0'));
            CHECK(visible == expected);
            CHECK(plan.observable.at(angle) == expected);
        }
        CHECK(row == labels.size());
        CHECK(measured.resolved == plan.resolved);
        CHECK(measured.selected == minimum(measured));
        measured.selected = plan.selected;
        CHECK(Views::verify(held, measured));
        std::set<XrayPair> expected{pairs[5]};
        if (qfn) expected.insert(pairs[9]);
        CHECK(measured.unresolved == expected);
        CHECK(measured.resolved.size() == pairs.size() - expected.size());
        CHECK(measured.selected.size() == (qfn ? 3 : 4));
        CHECK(4 * measured.selected.size() <= 3 * held.views.size());
    }
}

TEST_CASE("X-ray bounds exclude touching intervals and missing measurements", "[msl1005]") {
    auto view = calibration();
    // Blur is 8 um. Each endpoint can move 7 um. The resolution is 8 um.
    view.measurements[pairs[0]] = {31, 120, 100, 100};
    XrayRecipe test{"LGA", {pairs[0]}, {{{0, 0}, view}}};
    auto& v = test.views.begin()->second;
    auto& m = v.measurements.begin()->second;
    REQUIRE(Views::plan(test).resolved.contains(pairs[0]));
    SECTION("Geometric blur") { ++v.focal_spot_um; }
    SECTION("Tilt") { ++v.tilt_slope_ppm; }
    SECTION("Pose") { ++v.pose_error_um; }
    SECTION("Resolution") { --m.gap_um; }
    SECTION("Beam attenuation") { v.attenuation_permille = 600; }
    SECTION("Neighbor") { m.neighbor_permille = 500; }
    SECTION("Opposite side") { m.opposite_permille = 500; }
    SECTION("No reference") { v.measurements.clear(); }
    auto hidden = Views::plan(test);
    CHECK(hidden.selected.empty());
    CHECK(hidden.unresolved == test.pairs);
    CHECK(Views::verify(test, hidden));
    hidden.resolved = test.pairs;
    hidden.unresolved.clear();
    CHECK_FALSE(Views::verify(test, hidden));
}

TEST_CASE("Keep all essential angles and reject a false witness", "[msl1005]") {
    XrayRecipe test{"BGA", {pairs[0], pairs[1]}, {}};
    for (int i = 0; i < 2; ++i) {
        auto view = calibration();
        view.measurements[pairs[i]] = {40, 200, 10, 10};
        test.views.emplace(XrayAngle{20000, 90000 * i}, view);
    }
    auto plan = Views::plan(test);
    REQUIRE(plan.selected.size() == test.views.size());
    CHECK(plan.selected == minimum(plan));
    plan.selected.erase(plan.selected.begin());
    CHECK_FALSE(Views::verify(test, plan));
    plan.selected.insert({6000, 0});
    CHECK_FALSE(Views::verify(test, plan));
}

TEST_CASE("An exact cover can exclude the largest view", "[msl1005]") {
    XrayRecipe test{"LGA", {pairs.begin(), pairs.begin() + 6}, {}};
    for (int i = 0; i < 3; ++i) {
        auto view = calibration();
        const std::array<unsigned, 3> masks{0b001111, 0b010011, 0b101100};
        for (int j = 0; j < 6; ++j)
            if (masks[i] & (1U << j)) view.measurements[pairs[j]] = {50, 180, 90, 40};
        test.views.emplace(XrayAngle{20000, i * 90000}, view);
    }
    const auto plan = Views::plan(test);
    CHECK(plan.selected == minimum(plan));
    CHECK(plan.selected.size() == 2);
    CHECK_FALSE(plan.selected.contains({20000, 0}));
}

TEST_CASE("Reject invalid X-ray data", "[msl1005]") {
    auto test = recipe(false, bga_reference);
    auto& view = test.views.begin()->second;
    SECTION("Missing package") { test.package.clear(); }
    SECTION("No calibration") { view.calibrated = false; }
    SECTION("Invalid distance") { view.source_object_mm = 0; }
    SECTION("Negative error") { view.pose_error_um = -1; }
    SECTION("Missing bound") { view.measurements.begin()->second.opposite_permille = -1; }
    SECTION("Bad fraction") { view.measurements.begin()->second.neighbor_permille = 1001; }
    SECTION("Unknown pair") { test.pairs.erase(pairs[2]); }
    SECTION("Reversed pair") { test.pairs.insert({Bridge, Void}); }
    CHECK_THROWS_AS(Views::plan(test), std::invalid_argument);
}

} // namespace
