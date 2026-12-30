// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/ai_routing_guidance.hpp"
#include "strict_json.hpp"
#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <algorithm>
#include <functional>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using G = AiRoutingGuidance;
using Catch::Approx;

constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double invalid = std::numeric_limits<double>::quiet_NaN();

TEST_CASE("Guidance blends baseline rank with bounded conflict risk", "[ai-guidance]") {
    const G::Net nets[] = {{9, {0.0}}, {6, {0.5}}, {2, {0.5}}, {8, {1.0}}};
    const std::vector<G::Priority> baseline{{9, 1}, {6, 0.75}, {2, 0.5}, {8, 0.25}};
    for (double alpha : {0.0, -1.0, invalid, inf}) {
        const auto r = G::compute_guided_net_order(nets, alpha);
        CHECK(r.order == baseline);
        CHECK(r.reordered_nets == 0);
        CHECK_FALSE(r.fallback_used);
    }
    const auto guided = G::compute_guided_net_order(nets, 1);
    CHECK(guided.order == std::vector<G::Priority>{{8, 1}, {2, 0.5}, {6, 0.5}, {9, 0}});
    CHECK(guided.order == G::compute_guided_net_order(nets, 2).order);
    CHECK(guided.reordered_nets == 4);
    CHECK_FALSE(guided.fallback_used);
    const auto partial = G::compute_guided_net_order(nets, 0.5);
    CHECK(partial.order == std::vector<G::Priority>{{6, 0.625}, {8, 0.625}, {2, 0.5}, {9, 0.5}});
    CHECK(partial.reordered_nets == 3);
    CHECK(G::compute_guided_net_order({}, 1).order.empty());
}

TEST_CASE("Missing or corrupt predictions use only the local fallback", "[ai-guidance]") {
    const G::Net nets[] = {{3, {inf, 1}}, {1, {invalid, 3}}, {2, {{}, 0}}, {4, {-1}}, {5, {42}}};
    const auto r = G::compute_guided_net_order(nets, 1);
    CHECK(r.fallback_used);
    CHECK(r.order == std::vector<G::Priority>{{5, 1}, {1, 0.75}, {3, 0.5}, {2, 0}, {4, 0}});
    CHECK_FALSE(G::compute_guided_net_order(nets, 0).fallback_used);
    const G::Net close[] = {{0, {0.5}}, {1, {std::nextafter(0.5, 1.0)}}};
    CHECK(G::compute_guided_net_order(close, 1).order.front().net_id == 1);
}

TEST_CASE("Grid costs and top cells report the actual bounded penalties", "[ai-guidance]") {
    const G::Signal cells[] = {{-2}, {0.25}, {1}, {0.75}, {10}, {inf, 1}, {invalid}, {{}, 3}};
    const auto off = G::build_congestion_penalty_grid(cells, 0);
    CHECK(off.multipliers == std::vector<double>(8, 1));
    CHECK(off.top_hotspot_cells.empty());
    CHECK(off.max_penalty_multiplier == 1);
    CHECK_FALSE(off.fallback_used);
    const auto r = G::build_congestion_penalty_grid(cells, 1, 3);
    CHECK(r.fallback_used);
    CHECK(r.multipliers == std::vector<double>{1, 1.75, 4, 3.25, 4, 2.5, 1, 3.25});
    CHECK(r.top_hotspot_cells == std::vector<std::size_t>{2, 4, 3});
    CHECK(r.max_penalty_multiplier == 4);
    const auto half = G::build_congestion_penalty_grid(cells, 0.5);
    CHECK(half.max_penalty_multiplier == 2.5);
    CHECK(half.top_hotspot_cells == std::vector<std::size_t>{2, 4, 3, 7, 5, 1});
    CHECK(G::build_congestion_penalty_grid(cells, 1, 0).top_hotspot_cells.empty());
    CHECK(G::build_congestion_penalty_grid({}, 1).max_penalty_multiplier == 1);
    std::vector<G::Signal> ramp;
    for (int i = 0; i <= 100; ++i) ramp.push_back({i / 100.0});
    const auto m = G::build_congestion_penalty_grid(ramp, 1).multipliers;
    CHECK(std::adjacent_find(m.begin(), m.end(), std::greater_equal<>()) == m.end());
}

PlacerPart part(std::string ref, double x, double y, bool fixed = false) {
    PlacerPart p;
    p.ref = ref;
    p.pos_um = {x, y};
    p.locked = fixed;
    return p;
}

PlacerBoard board() {
    PlacerBoard b;
    b.outline_um = {{0, 0}, {16000, 0}, {16000, 10000}, {0, 10000}};
    return b;
}

const G::Edge links[] = {{{0, 0}, {1, 0}}, {{0, 1}, {1, 1}}};

PlacerBoard crossed() {
    auto b = board();
    b.parts = {part("U1", 3000, 5000), part("U2", 13000, 5000, true)};
    b.parts[0].pins = {{"1", "A", {0, 500}}, {"2", "B", {0, -500}}};
    b.parts[1].pins = {{"1", "A", {0, -500}}, {"2", "B", {0, 500}}};
    return b;
}

void check_cards(const PlacerBoard& b, const std::vector<G::GhostMove>& cards) {
    std::size_t id = 0;
    for (const auto& card : cards) {
        CHECK(card.undo_group_id == ++id);
        CHECK(card.crossing_delta == card.after.crossings - card.before.crossings);
        CHECK(card.hpwl_delta_mm == card.after.hpwl_mm - card.before.hpwl_mm);
        CHECK(card.loop_inductance_delta_nh == card.after.loop_inductance_nh - card.before.loop_inductance_nh);
        CHECK(card.crossing_delta <= 0);
        CHECK(card.hpwl_delta_mm <= 0);
        CHECK(card.loop_inductance_delta_nh <= 0);
        CHECK((card.crossing_delta < 0 || card.hpwl_delta_mm < 0 || card.loop_inductance_delta_nh < 0));
        auto applied = b;
        for (const auto& c : card.changes) {
            auto& p = applied.parts.at(c.part);
            CHECK_FALSE(p.locked);
            CHECK(p.pos_um.x == c.before.pos_um.x);
            CHECK(p.pos_um.y == c.before.pos_um.y);
            CHECK(p.angle_deg == c.before.angle_deg);
            p.pos_um = c.after.pos_um;
            p.angle_deg = c.after.angle_deg;
            CHECK(is_part_on_board(applied, p));
        }
        CHECK(verify_placement_legality(applied, {}, {}, &b).ok);
    }
}

TEST_CASE("Quarter turns untangle a crossing without editing the board", "[ai-guidance]") {
    auto b = crossed();
    const auto cards = G::propose_placement_improvements(b, links);
    REQUIRE(cards.size() == 3);
    check_cards(b, cards);
    const auto& best = cards.front();
    CHECK(best.kind == G::Move::Rotate);
    CHECK(best.before.crossings == 1);
    CHECK(best.after.crossings == 0);
    CHECK(best.before.hpwl_mm == 22);
    CHECK(best.after.hpwl_mm == 20);
    REQUIRE(best.changes.size() == 1);
    CHECK(best.changes.front().after.angle_deg == 180);
    CHECK(cards[1].changes.front().after.angle_deg == 90);
    CHECK(cards[2].changes.front().after.angle_deg == 270);
    CHECK(b.parts[0].angle_deg == 0);
    b.parts[0].allowed_rotations_deg = {-90};
    const auto restricted = G::propose_placement_improvements(b, links);
    REQUIRE(restricted.size() == 1);
    CHECK(restricted.front().changes.front().after.angle_deg == 270);
    b.parts[0].locked = true;
    CHECK(G::propose_placement_improvements(b, links).empty());
}

TEST_CASE("Static edges count once and segments of one net never conflict", "[ai-guidance]") {
    auto b = crossed();
    b.parts.push_back(part("U3", 7000, 5000, true));
    b.parts.push_back(part("U4", 9000, 5000, true));
    b.parts[2].pins = b.parts[3].pins = {{"1", "C"}};
    const G::Edge fixed{{2, 0}, {3, 0}};
    const G::Edge first[] = {fixed, links[0], links[1]};
    const G::Edge last[] = {links[1], links[0], fixed};
    const auto cards = G::propose_placement_improvements(b, first);
    REQUIRE_FALSE(cards.empty());
    CHECK(cards.front().before.crossings == 3);
    CHECK(cards.front().after.crossings == 0);
    CHECK(G::to_json(cards) == G::to_json(G::propose_placement_improvements(b, last)));
    b.parts[2].pins = b.parts[3].pins = {{"1", "A"}};
    const auto shared = G::propose_placement_improvements(b, first);
    REQUIRE_FALSE(shared.empty());
    CHECK(shared.front().before.crossings == 2);
    CHECK(shared.front().before.hpwl_mm == 22);  // Count this four-pad net only once.
}

TEST_CASE("A shorter rotation cannot introduce a new crossing or violate a fixed pose", "[ai-guidance]") {
    auto b = crossed();
    b.parts[0].pins = b.parts[1].pins;
    b.parts[0].pins.push_back({"3", "OUT", {-1500, 0}});
    b.parts[1].pins.push_back({"3", "OUT", {0, 0}});
    b.parts[0].allowed_rotations_deg = {180};
    REQUIRE_FALSE(G::propose_placement_improvements(b, {}).empty());
    CHECK(G::propose_placement_improvements(b, links).empty());
    PlacerOptions options;
    options.mode = PlacerMode::Missing;
    CHECK(G::propose_placement_improvements(b, {}, {}, options).empty());
}

TEST_CASE("Rotated asymmetric courtyards must fit even when all pads fit", "[ai-guidance]") {
    auto b = crossed();
    b.parts[0].allowed_rotations_deg = {180};
    b.parts[0].local_courtyard_um.x1 = 3500;
    b.parts[0].allow_body_overhang = true;
    CHECK(G::propose_placement_improvements(b, links).empty());
    b.parts[0].local_courtyard_um.x1 = 2000;
    REQUIRE_FALSE(G::propose_placement_improvements(b, links).empty());
    b.parts.push_back(part("X1", 1400, 5000, true));
    CHECK(G::propose_placement_improvements(b, links).empty());
    b.parts.back().side = PlacerSide::Back;
    CHECK(G::propose_placement_improvements(b, links).empty());
}

TEST_CASE("Positions of identical packages swap as a single undo group", "[ai-guidance]") {
    auto b = board();
    b.parts = {part("R1", 3000, 4000), part("R2", 3000, 6000),
               part("U1", 13000, 6000, true), part("U2", 13000, 4000, true)};
    b.parts[0].footprint = b.parts[1].footprint = "R_0603";
    b.parts[0].pins = b.parts[2].pins = {{"1", "A"}};
    b.parts[1].pins = b.parts[3].pins = {{"1", "B"}};
    const G::Edge edges[] = {{{0, 0}, {2, 0}}, {{1, 0}, {3, 0}}};
    const auto cards = G::propose_placement_improvements(b, edges);
    REQUIRE(cards.size() == 1);
    check_cards(b, cards);
    const auto& c = cards.front();
    CHECK(c.kind == G::Move::Swap);
    REQUIRE(c.changes.size() == 2);
    CHECK(c.changes[0].after.pos_um.y == 6000);
    CHECK(c.changes[1].after.pos_um.y == 4000);
    CHECK(c.before.crossings == 1);
    CHECK(c.after.crossings == 0);
    CHECK(c.hpwl_delta_mm == -4);
    CHECK(G::to_json(cards).find("\"kind\":\"swap\"") != std::string::npos);
    b.parts[1].locked = true;
    CHECK(G::propose_placement_improvements(b, edges).empty());
    b.parts[1].locked = false;
    b.parts[1].footprint = "R_0805";
    CHECK(G::propose_placement_improvements(b, edges).empty());
}

const G::DecouplingPair loops[] = {{links[0], links[1]}};

PlacerBoard bypass() {
    auto b = board();
    b.parts = {part("C1", 11000, 5000), part("U1", 3000, 5000, true)};
    b.parts[0].pins = b.parts[1].pins = {{"1", "VDD", {0, 200}}, {"2", "GND", {0, -200}}};
    return b;
}

TEST_CASE("Capacitor pulls shorten both legs while preserving courtyard gaps", "[ai-guidance]") {
    auto b = bypass();
    for (auto& pin : b.parts[1].pins) pin.local_pos_um.x = 250;
    const auto cards = G::propose_placement_improvements(b, links, loops);
    REQUIRE(cards.size() == 4);
    check_cards(b, cards);
    const auto& c = cards.front();
    CHECK(c.kind == G::Move::Pull);
    CHECK(c.before.loop_distance_mm == 15.5);
    CHECK(c.after.loop_distance_mm == 2);
    CHECK(c.before.loop_inductance_nh == Approx(12.4));
    CHECK(c.after.loop_inductance_nh == Approx(1.6));
    CHECK(c.loop_inductance_delta_nh == Approx(-10.8));
    CHECK(c.changes.front().after.pos_um.x == 4250);
    CHECK(G::to_json(cards).find("\"kind\":\"pull\"") != std::string::npos);

    b.parts.push_back(part("X1", 4250, 5000, true));
    const auto blocked = G::propose_placement_improvements(b, links, loops);
    REQUIRE(blocked.size() == 3);
    check_cards(b, blocked);
    for (const auto& card : blocked) CHECK(card.changes.front().after.pos_um.x < 4250);
    b.outline_um = {{2200, 4200}, {16000, 4200}, {16000, 5800}, {2200, 5800}};
    CHECK(verify_placement_legality(b).ok);
    CHECK(G::propose_placement_improvements(b, links, loops).empty());
    b.parts.pop_back();
    REQUIRE(G::propose_placement_improvements(b, links, loops).size() == 1);
    b.cutouts_um.push_back({{4500, 4800}, {4600, 4800}, {4600, 5200}, {4500, 5200}});
    CHECK(G::propose_placement_improvements(b, links, loops).empty());
    b = bypass();
    b.parts[0].locked = true;
    CHECK(G::propose_placement_improvements(b, links, loops).empty());
}

TEST_CASE("A shorter net cannot excuse a regression in the bypass loop", "[ai-guidance]") {
    auto b = bypass();
    b.parts[0].pins.push_back({"3", "OUT", {1000, 0}});
    b.parts[1].pins.push_back({"3", "OUT", {0, 0}});
    b.parts[0].allowed_rotations_deg = {180};
    // Omit ratsnest edges here to isolate the loop check from the crossing check.
    REQUIRE_FALSE(G::propose_placement_improvements(b, {}).empty());
    const auto cards = G::propose_placement_improvements(b, {}, loops);
    REQUIRE_FALSE(cards.empty());
    for (const auto& c : cards) CHECK(c.kind != G::Move::Rotate);
}

TEST_CASE("Invalid boards and stale bindings fail closed", "[ai-guidance]") {
    auto b = bypass();
    const G::Edge stale[] = {{{0, 2}, {1, 0}}};
    const G::Edge wrong_net[] = {{{0, 0}, {1, 1}}};
    const G::DecouplingPair same_net[] = {{links[0], links[0]}};
    CHECK(G::propose_placement_improvements(b, stale).empty());
    CHECK(G::propose_placement_improvements(b, wrong_net).empty());
    CHECK(G::propose_placement_improvements(b, links, same_net).empty());
    b.parts[0].pos_um.x = 1e30;
    CHECK(G::propose_placement_improvements(b, links, loops).empty());
    b.parts[0].pos_um.x = invalid;
    CHECK(G::propose_placement_improvements(b, links, loops).empty());
}

TEST_CASE("Preview JSON is reproducible and includes both poses and exact metrics", "[ai-guidance]") {
    const auto b = crossed();
    auto cards = G::propose_placement_improvements(b, links);
    REQUIRE_FALSE(cards.empty());
    const auto json = G::to_json(cards);
    CHECK(json == G::to_json(G::propose_placement_improvements(b, links)));
    CHECK(G::to_json({}) == R"({"schema_version":1,"cards":[]})");
    detail::JsonValue doc;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(doc, error));
    CHECK(doc.obj_val.at("schema_version").int_val == 1);
    const auto& list = doc.obj_val.at("cards").arr_val;
    REQUIRE(list.size() == cards.size());
    const auto& best = list.front().obj_val;
    CHECK(best.at("kind").str_val == "rotate");
    CHECK(best.at("undo_group_id").int_val == 1);
    CHECK(best.at("crossing_delta").int_val == -1);
    CHECK(best.at("hpwl_delta_mm").num_val == -2);
    CHECK(best.at("loop_inductance_delta_nh").num_val == 0);
    CHECK(best.at("before").obj_val.at("crossings").int_val == 1);
    CHECK(best.at("after").obj_val.at("crossings").int_val == 0);
    const auto& change = best.at("changes").arr_val.at(0).obj_val;
    CHECK(change.at("before").obj_val.at("angle_deg").num_val == 0);
    CHECK(change.at("after").obj_val.at("angle_deg").num_val == 180);
    cards.front().hpwl_delta_mm = invalid;
    CHECK_THROWS_AS(G::to_json(cards), std::invalid_argument);
}

}  // namespace

TEST_CASE("CLI guidance is opt-in and a zero blend is byte-identical", "[ai-guidance][cli]") {
    namespace fs = std::filesystem;
    krtest::BoardSpec board;
    board.comps = {{"TP1", "A", 3000, 2500}, {"TP1", "B", 6000, 2500}, {"TP1", "C", 3000, 7000},
                   {"TP1", "D", 9500, 7000}, {"TP1", "E", 16000, 7000}};
    board.nets = {{"short", {"A-1", "B-1"}}, {"fanout", {"C-1", "D-1", "E-1"}}};
    const auto dir = fs::temp_directory_path() / ("guide-" + std::to_string(reinterpret_cast<uintptr_t>(&board)));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{dir};
    const auto input = (dir / "in.dsn").string(), output = (dir / "out.ses").string();
    const auto report = (dir / "out.json").string();
    std::ofstream(input) << krtest::make_dsn(board);
    auto run = [&](std::vector<std::string> flags, int expected = kr::kExitOk) {
        std::vector<std::string> args{"--input", input, "--output", output, "--report", report};
        args.insert(args.end(), flags.begin(), flags.end());
        std::ostringstream out, err;
        const int code = kr::run_cli(args, out, err);
        INFO(err.str());
        REQUIRE(code == expected);
        if (code != kr::kExitOk) return std::string{};
        const auto text = kr::read_file(report);
        const bool ignored = std::ranges::find(flags, "--ai-guide-alpha") != flags.end() &&
                             std::ranges::find(flags, "--ai-guide") == flags.end();
        CHECK((err.str().find("warning: --ai-guide-alpha") != std::string::npos) == ignored);
        CHECK(err.str().find("note: --ai-guide-alpha") == std::string::npos);
        CHECK((text.find("--ai-guide-alpha has no effect") != std::string::npos) == ignored);
        kr::detail::JsonValue json;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(text).parse(json, error));
        REQUIRE(json.obj_val.at("verifier_violations").arr_val.empty());
        const auto at = text.find("\"ai_guidance\":");
        return at == text.npos ? std::string{} : text.substr(at, text.find('}', at) - at + 1);
    };
    REQUIRE(run({}).empty());
    const auto baseline = kr::read_file(output);
    REQUIRE(run({"--ai-guide", "--ai-guide-alpha", "0"}).empty());
    CHECK(kr::read_file(output) == baseline);
    CHECK(run({"--ai-guide-alpha", "1"}).empty());
    run({"--ai-guide-alpha", "-1", "--ai-guide"}, kr::kExitUsage);
    CHECK(run({"--ai-guide"}).find("\"alpha\":0.35") != std::string::npos);
    run({"--ai-guide-alpha", "2", "--ai-guide"}, kr::kExitUsage);
    const auto guided = run({"--ai-guide-alpha", "1", "--ai-guide"});
    CHECK(guided.find("\"reordered_nets\":2") != std::string::npos);
    CHECK(guided.find("\"net_order\":[1,0]") != std::string::npos);
    const auto session = kr::read_file(output);
    CHECK(run({"--ai-guide", "--ai-guide-alpha", "1"}) == guided);
    CHECK(kr::read_file(output) == session);
    run({"--ai-guide-alpha", "nan"}, kr::kExitUsage);
    run({"--ai-guide-alpha"}, kr::kExitUsage);
}
