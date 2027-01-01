// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/shop_preview.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>
#include <limits>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::cost_cliff;
using enum Measure;

Config config() {
    Config cfg;
    cfg.reference_timestamp_utc = "2026-12-31T11:00:00Z";
    return cfg;
}

ShopTariff tariff() {
    return {"shop", "2026-12-01T00:00:00Z", "ENIG", 1,
            {{SlotClasses, {3, {{"mixed", 1, 320}}}},
             {FinishUm2, {50000000, {{"gold", 10000000, 150}}}},
             {DrillHits, {8, {{"extra", 2, 50}, {"dense", 5, 100}}}},
             {DrillTools, {3, {{"tool", 1, 100}}}},
             {CopperLayers, {8, {{"layers", 2, 500}}}}}};
}

ShopFeatures features() {
    return {"ENIG", {{"S1", 800, true}, {"S2", 800, true}},
            {{"J1", 9000000}, {"J2", 1000000}}, {{"H1", 200}, {"H2", 200}}, {"F.Cu", "B.Cu"}};
}

TEST_CASE("Each shop fee identifies the feature that crosses its limit", "[shop989]") {
    auto board = features();
    REQUIRE(assess_shop(config(), tariff(), board, {}).status == Status::Assessed);
    board.slots.push_back({"S3", 800, false});
    auto r = assess_shop(config(), tariff(), board, {{"mixed", 320}});
    REQUIRE(r.before);
    REQUIRE(r.before->lines.size() == 1);
    const auto& slot = r.before->lines.front();
    CHECK(slot.measure == SlotClasses);
    CHECK(slot.fee.cents == 320);
    CHECK(slot.measured == 2);
    CHECK(slot.fee.above == 1);
    CHECK(slot.crossing_id == "S3");
    CHECK(slot.contributors == std::vector<std::string>{"S1", "S3"});

    board.drills.insert(board.drills.end(), {{"H3", 300}, {"H4", 300}, {"H5", 300}, {"H6", 300}});
    board.copper_layers.insert(board.copper_layers.end(), {"In1.Cu", "In2.Cu"});
    const std::vector<QuotedFee> quote{{"layers", 500}, {"extra", 50}, {"tool", 100}, {"mixed", 320}, {"dense", 100}};
    const auto all = assess_shop(config(), tariff(), board, quote, features());
    REQUIRE(all.before);
    REQUIRE(all.before->lines.size() == 5);
    CHECK(all.before->lines[1].crossing_id == "H3");
    CHECK(all.before->lines[2].crossing_id == "H6");
    CHECK(all.before->lines[3].crossing_id == "H3");
    CHECK(all.before->lines[4].crossing_id == "In1.Cu");
    CHECK(all.savings_cents == 1070);
    auto wrong = quote;
    std::swap(wrong[0].cents, wrong[1].cents);
    CHECK_FALSE(assess_shop(config(), tariff(), board, wrong).before);
    wrong[0] = wrong[1] = quote[1];
    CHECK_FALSE(assess_shop(config(), tariff(), board, wrong).before);
    CHECK_FALSE(assess_shop(config(), tariff(), board, {}).before);
}

TEST_CASE("Reprice the complete order at the ENIG area boundary", "[shop989]") {
    auto board = features();
    board.areas.back().area_um2++;
    const auto review = [&](const ShopFeatures& trial) {
        return assess_shop(config(), tariff(), board, {{"gold", 150}}, trial);
    };
    auto trial = features();
    auto saved = review(trial);
    REQUIRE(saved.before);
    REQUIRE(saved.after);
    CHECK(saved.before->lines.at(0).crossing_id == "J2");
    CHECK(saved.before->lines.at(0).measured == 10000001);
    CHECK(saved.before->surcharges.cents == 150);
    CHECK(saved.after->surcharges.cents == 0);
    CHECK(saved.savings_cents == 150);
    trial.drills.push_back({"H3", 200});
    CHECK(review(trial).savings_cents == 100);
    trial.drills.back().diameter_um = 300; // Two other fees consume the saving.
    CHECK_FALSE(review(trial).savings_cents);
    CHECK_FALSE(review(trial).after);
    trial.copper_layers.push_back("In1.Cu");
    CHECK_FALSE(review(trial).after);
    trial.finish = "HASL";
    CHECK_FALSE(review(trial).after);
    trial = features();
    trial.areas.front().area_um2 = 50000000;
    CHECK_FALSE(review(trial).after);
}

TEST_CASE("An incomplete tariff or feature list cannot produce a price", "[shop989]") {
    auto board = features();
    std::optional<ShopTariff> t = tariff();
    SECTION("missing") { t.reset(); }
    SECTION("undated") { t->timestamp_utc.clear(); }
    SECTION("invalid") { t->timestamp_utc = "2026-02-29T00:00:00Z"; }
    SECTION("future") { t->timestamp_utc = "2027-01-01T00:00:00Z"; }
    SECTION("quantity") { t->quantity = 2; }
    SECTION("scale") { t->scales.erase(DrillHits); }
    SECTION("wrong key") { t->scales[static_cast<Measure>(7)] = {}; t->scales.erase(DrillHits); }
    SECTION("duplicate fee") { t->scales[SlotClasses].fees[0].line = "gold"; }
    SECTION("negative price") { t->scales[DrillHits].fees[0].cents = -1; }
    SECTION("limit") { t->scales[CopperLayers].maximum = 1; }
    SECTION("duplicate") { board.slots.back().id = "S1"; }
    SECTION("no area") { board.areas[0].area_um2 = 0; }
    SECTION("overflow") { board.areas[1].area_um2 = std::numeric_limits<std::uint64_t>::max(); }
    SECTION("tool") { board.drills.back().diameter_um = 0; }
    SECTION("layer") { board.copper_layers.back().clear(); }
    const auto r = assess_shop(config(), t, board, {}, features());
    CHECK(r.status == Status::Unassessed);
    CHECK_FALSE(r.before);
    CHECK_FALSE(r.after);
    CHECK_FALSE(r.savings_cents);
}

PanelUnit unit() {
    return {{Material::Copper, "F.Cu", "", {{0, 0}, {60, 0}, {60, 12}, {0, 12}}},
            {Material::Mask, "F.Mask", "", {{-2, -2}, {12, -2}, {12, 13}, {-2, 13}}},
            {Material::Silk, "F.SilkS", "R1", {{1, 20}, {5, 21}, {7, 30}}}};
}

std::vector<PanelUnit> rotated() {
    std::vector<PanelUnit> units;
    auto copy = unit();
    for (int i = 0; i < 4; ++i) {
        units.push_back(copy);
        std::reverse(copy.begin(), copy.end());
        for (auto& region : copy) {
            auto& ring = region.ring_nm;
            std::reverse(ring.begin(), ring.end());
            std::rotate(ring.begin(), ring.begin() + 1, ring.end());
            for (auto& p : ring) p = {1000 - p.y, p.x + 300};
        }
    }
    return units;
}

TEST_CASE("Compare the final panel regions at all four rotations", "[shop989]") {
    auto units = rotated();
    auto result = panel_designs(units);
    REQUIRE(result);
    CHECK(result->distinct == 1);
    CHECK(result->indices == std::vector<std::size_t>{0, 0, 0, 0});
    SECTION("legend alone") { units[0][2].legend = "R7"; }
    SECTION("one nm of copper") { units[0][0].ring_nm[2].x++; }
    SECTION("one nm of mask") { units[0][1].ring_nm[1].y++; }
    SECTION("one nm of ink") { units[0][2].ring_nm[1].x--; }
    SECTION("other side") { units[0][2].layer = "B.SilkS"; }
    SECTION("mirror") {
        for (auto& region : units[0])
            for (auto& p : region.ring_nm) p.x = -p.x;
    }
    SECTION("hole") {
        units[0].push_back({Material::Copper, "F.Cu", "", {{1, 1}, {2, 1}, {2, 2}}, true});
    }
    result = panel_designs(units);
    REQUIRE(result);
    CHECK(result->distinct == 2);
    CHECK(result->indices == std::vector<std::size_t>{0, 1, 1, 1});
}

TEST_CASE("Cancel a common boundary and reject invalid rings", "[shop989]") {
    auto copy = unit();
    auto& ring = copy[0].ring_nm;
    SECTION("split a trace") {
        ring = {{0, 0}, {20, 0}, {30, 0}, {30, 12}, {0, 12}, {0, 0}};
        copy.push_back({Material::Copper, "F.Cu", "", {{30, 0}, {60, 0}, {60, 12}, {30, 12}}});
        auto result = panel_designs({unit(), copy});
        REQUIRE(result);
        CHECK(result->distinct == 1);
        return;
    }
    SECTION("empty") { copy.clear(); }
    SECTION("invalid coordinate") { ring[0].x = std::numeric_limits<std::int64_t>::min(); }
    SECTION("no layer") { copy[0].layer.clear(); }
    SECTION("short") { ring.resize(2); }
    SECTION("self crossing") { std::swap(ring[1], ring[2]); }
    CHECK_FALSE(panel_designs({copy}));
}

FeedRequest load() {
    FeedRequest r;
    auto& job = r.panel;
    job.machine.reach_mm = {-100, -100, 500, 500};
    job.machine.nozzles = {{"N", 2}};
    job.machine.feeder_banks = {{"west", 4, 8, {0, -30}}};
    job.global_fiducials_mm[SmtSide::Top] = {{0, 0}, {0, 40}, {40, 0}};
    for (int i = 0; i < 3; ++i)
        job.parts.push_back({std::string("R") + std::to_string(i + 1), {"A", "0402"}, "N",
                             {10.0 + 8 * i, 25}, 0, 0.5});
    r.strips = {{"tape", {"A", "0402"}, 4, 1}};
    return r;
}

TEST_CASE("Feed complete panels and never use a pocket twice", "[shop989]") {
    auto cfg = config();
    cfg.order_quantity = 3;
    auto r = load();
    r.strips = {{"A1", {"A", "0402"}, 16, 2, 1, {6}, {11}, 1, {3}}};
    const auto feed = prove_feed(cfg, r);
    REQUIRE(feed.status == Status::Assessed);
    REQUIRE_FALSE(feed.exhausted);
    REQUIRE(feed.program);
    REQUIRE(SmtFeederSequencePlanner::verify(r.panel, *feed.program).verified());
    REQUIRE(feed.schedule.size() == 9);
    std::set<std::size_t> pockets;
    for (const auto& pick : feed.schedule) {
        CHECK(pick.strip == "A1");
        CHECK(pick.bank == "west");
        CHECK(pick.turn_quarters == 3);
        CHECK(pockets.insert(pick.pocket).second);
    }
    CHECK(pockets == std::set<std::size_t>{3, 4, 5, 8, 9, 10, 13, 14, 15});
    r.reload_every = 0;
    const auto locked = prove_feed(cfg, r);
    REQUIRE(locked.exhausted);
    CHECK(locked.exhausted->panel == 1);
    CHECK(locked.exhausted->placement == 0);
    CHECK(locked.exhausted->pocket == 6);
}

TEST_CASE("A count of seven cannot feed two panels of three", "[shop989]") {
    auto cfg = config();
    cfg.order_quantity = 2;
    auto r = load();
    r.strips = {{"short", {"A", "0402"}, 2}, {"long", {"A", "0402"}, 6, 1, 0, {5}},
                {"last", {"A", "0402"}, 1}};
    const auto result = prove_feed(cfg, r);
    REQUIRE(result.program);
    REQUIRE(result.exhausted);
    REQUIRE(result.schedule.size() == 5);
    const auto& failure = *result.exhausted;
    CHECK(failure.strip == "short");
    CHECK(failure.bank == "west");
    CHECK(failure.slot == result.program->feeders.at(0).slot);
    CHECK(failure.slot == 2);
    CHECK(failure.mpn == "A");
    CHECK(failure.panel == 1);
    CHECK(failure.placement == 2);
    CHECK(failure.pocket == 2);
    CHECK(failure.reference == result.program->steps.at(2).reference);
    CHECK(result.schedule.front().strip == "long");
    CHECK(result.schedule.back().strip == "short");
    r.strips[0].pockets++;
    CHECK_FALSE(prove_feed(cfg, r).exhausted);
}

// Try all orders of the remaining cuts. Stop at a partial panel.
std::size_t search(std::vector<std::size_t> remaining, std::size_t need) {
    if (!need) return 0;
    std::size_t best = 0;
    for (std::size_t i = 0; i < remaining.size(); ++i) {
        if (!remaining[i]) continue;
        auto next = remaining;
        const auto count = std::min<std::size_t>(next[i], 3);
        next[i] -= count;
        best = std::max(best, count + (count == 3 ? search(next, need - count) : 0));
    }
    return best;
}

TEST_CASE("Compare the longest legal prefix with all small cut orders", "[shop989]") {
    auto cfg = config();
    cfg.order_quantity = 4;
    auto r = load();
    for (std::size_t a = 1; a <= 7; ++a)
        for (std::size_t b = 1; b <= 7; ++b)
            for (std::size_t c = 1; c <= 7; ++c) {
                r.strips = {{"a", {"A", "0402"}, a}, {"b", {"A", "0402"}, b}, {"c", {"A", "0402"}, c}};
                auto result = prove_feed(cfg, r);
                const auto count = search({a, b, c}, 12);
                REQUIRE(result.schedule.size() == count);
                REQUIRE(result.exhausted.has_value() == (count < 12));
                std::set<std::pair<std::string, std::size_t>> used;
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& pick = result.schedule[i];
                    REQUIRE(used.emplace(pick.strip, pick.pocket).second);
                    if (i % 3) {
                        REQUIRE(result.schedule[i - 1].strip == pick.strip);
                        REQUIRE(result.schedule[i - 1].pocket + 1 == pick.pocket);
                    }
                }
            }
}

TEST_CASE("Stop the whole line at the first unavailable pick", "[shop989]") {
    auto r = load();
    r.panel.parts.back().line.mpn = "B";
    r.strips.push_back({"wrong", {"B", "0402"}, 8, 0, 0, {}, {}, 1});
    const auto result = prove_feed(config(), r);
    REQUIRE(result.exhausted);
    CHECK(result.exhausted->strip == "wrong");
    CHECK(result.exhausted->mpn == "B");
    CHECK(result.exhausted->turn_quarters == 3);
    CHECK(result.exhausted->placement == result.schedule.size());
    r.strips.back().allowed_turns = {3};
    CHECK(prove_feed(config(), r).schedule.size() == 3);
    r.strips.back().pitch_mm = 2;
    CHECK(prove_feed(config(), r).exhausted->strip.empty());
    r.strips.clear();
    const auto empty = prove_feed(config(), r);
    REQUIRE(empty.exhausted);
    CHECK(empty.exhausted->placement == 0);
}

TEST_CASE("Reject ambiguous stock and unsupported machine input", "[shop989]") {
    auto cfg = config();
    auto r = load();
    SECTION("duplicate strip") { r.strips.push_back(r.strips.front()); }
    SECTION("leader") { r.strips[0].leader = 5; }
    SECTION("damage") { r.strips[0].damaged = {4}; }
    SECTION("angle") { r.strips[0].pick_quarters = -1; }
    SECTION("rotation") { r.panel.parts[0].rotation_deg = 7; }
    SECTION("incomplete block") { cfg.order_quantity = 3; r.reload_every = 2; }
    SECTION("no order") { cfg.order_quantity = 0; }
    SECTION("replay") { r.panel.machine.nozzles.clear(); }
    const auto result = prove_feed(cfg, r);
    CHECK(result.status == Status::Unassessed);
    CHECK_FALSE(result.program);
    CHECK(result.schedule.empty());
}

TEST_CASE("Share a Basic feeder only after all checks pass", "[shop989]") {
    auto cfg = config();
    auto r = load();
    auto& catalog = cfg.supply.emplace().part_catalog;
    cfg.supply->snapshot_timestamp_utc = cfg.reference_timestamp_utc;
    auto& a = catalog["A"];
    a.package = "0402";
    a.pinout = "1-2";
    a.function_value = "1k";
    a.volts = 50;
    a.amps = 1;
    a.watts = 0.1;
    a.max_temp_c = 120;
    auto& b = catalog["B"] = a;
    b.basic_vs_extended = Library::Extended;
    b.pin_compatible_alternates.insert("A");
    r.panel.parts[1].line.mpn = "B";
    r.approved = {{"R2", "B", "A"}};
    r.check = [](const SmtJob& old, const SmtJob& proposed) {
        return SwapChecks{old.parts[1].line.mpn == "B", proposed.parts[1].line.mpn == "A"};
    };
    auto preview = prove_feed(cfg, r);
    REQUIRE(preview.program);
    CHECK(preview.program->feeders.size() == 1);
    CHECK(preview.schedule.size() == 3);
    CHECK(r.panel.parts[1].line.mpn == "B");
    SECTION("no approval") { b.pin_compatible_alternates.clear(); }
    SECTION("absent catalog") { cfg.supply.reset(); }
    SECTION("no date") { cfg.supply->snapshot_timestamp_utc.clear(); }
    SECTION("unknown reference") { r.approved[0].reference = "R3"; }
    SECTION("duplicate") { r.approved.push_back(r.approved.front()); }
    SECTION("no check") { r.check = {}; }
    SECTION("electrical") { r.check = [](auto&, auto&) { return SwapChecks{false, true}; }; }
    SECTION("mechanical") { r.check = [](auto&, auto&) { return SwapChecks{true, false}; }; }
    SECTION("extended") { a.basic_vs_extended = Library::Extended; }
    SECTION("package") { a.package = "0603"; }
    SECTION("rating") { a.volts = 25; }
    SECTION("pinout") { a.pinout.clear(); }
    const auto rejected = prove_feed(cfg, r);
    CHECK_FALSE(rejected.program);
    CHECK(rejected.schedule.empty());
}

std::string replay() {
    std::ostringstream stream;
    auto board = features();
    board.slots.push_back({"S3", 1200, false});
    board.areas[1].area_um2++;
    auto price = assess_shop(config(), tariff(), board, {{"gold", 150}, {"mixed", 320}}, features());
    for (const auto& line : price.before.value().lines)
        stream << line.fee.line << ' ' << line.crossing_id << ' ' << line.measured << ' ' << line.fee.cents << '\n';
    stream << price.savings_cents.value() << '\n';
    auto units = rotated();
    units[0][2].legend = "R7";
    auto designs = panel_designs(units).value();
    stream << designs.distinct;
    for (auto index : designs.indices) stream << ' ' << index;
    stream << '\n';
    auto request = load();
    auto write = [&](const Pick& p) {
        stream << p.strip << ' ' << p.bank << ' ' << p.slot << ' ' << p.mpn << ' ' << p.reference
               << ' ' << p.pocket << ' ' << p.panel << ' ' << p.placement << ' ' << p.turn_quarters << '\n';
    };
    for (const auto& p : prove_feed(config(), request).schedule) write(p);
    request.strips[0].pockets--;
    write(prove_feed(config(), request).exhausted.value());
    return stream.str();
}

TEST_CASE("The shop preview repeats on one and four workers", "[shop989][shop_replay]") {
    const auto expected = replay();
    INFO(expected);
    for (int repeat = 0; repeat < 3; ++repeat) {
        CHECK(replay() == expected);
        std::vector<std::future<std::string>> jobs;
        for (int worker = 0; worker < 4; ++worker)
            jobs.push_back(std::async(std::launch::async, replay));
        for (auto& job : jobs) CHECK(job.get() == expected);
    }
}
} // namespace

TEST_CASE("Use the local quote for a projected Item 827 edit", "[shop989]") {
    auto cfg = config();
    auto& fab = cfg.fab.emplace();
    fab.snapshot_timestamp_utc = cfg.reference_timestamp_utc;
    fab.tariffs[Tier::GoldFinish] = {900, 200, 1};
    pareto::Board board;
    board.width_mm = board.height_mm = 20;
    board.enig = true;
    auto request = std::make_shared<ShopRequest>();
    cfg.shop = request;
    CHECK(assess(board, cfg).fab == Status::Unassessed);
    request->tariff = tariff();
    request->quote = {{"gold", 150}};
    request->measure = [](const pareto::Board& b) {
        auto view = features();
        if (b.enig) ++view.areas[0].area_um2;
        return view;
    };
    auto r = assess(board, cfg);
    REQUIRE(r.shop_price);
    REQUIRE(r.ranked.size() == 1);
    CHECK(r.ranked[0].savings_cents == 150);
    CHECK(r.ranked[0].before.cents == 150);
    CHECK(r.ranked[0].after->cents == 0);
    CHECK(r.ranked[0].lead_time_days_delta == 0);
    CHECK(r.ranked[0].setup_fee_delta_usd == 0);
    request->measure = [](const pareto::Board& b) -> std::optional<ShopFeatures> {
        if (!b.enig) return {};
        auto view = features();
        ++view.areas[0].area_um2;
        return view;
    };
    CHECK(assess(board, cfg).ranked.empty());
    request->tariff.reset();
    CHECK(assess(board, cfg).ranked.empty());
}

TEST_CASE("Check placement angles on a rotated unit in the same panel", "[shop989]") {
    auto r = load();
    r.panel.parts.resize(1);
    r.panel.panels.push_back({{100, 100}, 1});
    r.strips[0].allowed_turns = {0, 1};
    auto result = prove_feed(config(), r);
    REQUIRE(result.program);
    REQUIRE(result.schedule.size() == 2);
    for (const auto& p : result.schedule)
        CHECK(90 * p.turn_quarters == result.program->steps[p.placement].rotation_deg);
    r.strips[0].allowed_turns = {result.schedule[0].turn_quarters};
    auto partial = prove_feed(config(), r);
    REQUIRE(partial.exhausted);
    CHECK(partial.exhausted->placement == 1);
    CHECK(partial.exhausted->pocket == 2);
}
