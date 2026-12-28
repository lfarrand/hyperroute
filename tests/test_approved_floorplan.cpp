// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/approved_floorplan.hpp"
#include "kr/cli.hpp"

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

std::string board_text() {
    std::string text = R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (1 "In1.Cu" power) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 0 "") (net 1 "A") (net 2 "B") (net 3 "VDD_SENSE") (net 4 "VDD_EN")
      (net 5 "GND") (net 6 "VDD")
      (gr_rect (start 0 0) (end 60 30) (layer "Edge.Cuts") (width 0.1))
      (gr_rect (start 10 2) (end 14 5) (layer "Edge.Cuts") (width 0.1))
      (footprint "Large" (layer "F.Cu") (at 30 15)
        (property "Reference" "U1" (at 0 0) (layer "F.SilkS"))
        (fp_rect (start -5 -7) (end 5 7) (layer "F.CrtYd") (width 0.1))
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 5 "GND")))
      (footprint "R" (layer "F.Cu") (at 6 9)
        (property "Reference" "R1" (at 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 6 "VDD")))
      (segment (start 2 2) (end 3 2) (width 0.25) (layer "F.Cu") (net 5))
      (via (at 3 2) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 5))
      (zone (net 0) (layer "F.Cu") (keepout (tracks not_allowed))
        (polygon (pts (xy 40 1) (xy 45 1) (xy 45 4) (xy 40 4))))
    )";
    for (int i = 0; i < 3; ++i) {
        text += "(footprint \"Port\" (layer \"F.Cu\") (at " + std::to_string(i == 0 ? 5 : 55) +
                " " + std::to_string(i == 2 ? 25 : 15) + ") (property \"Reference\" \"J" +
                std::to_string(i + 1) + "\" (at 0 0) (layer \"F.SilkS\"))";
        text += R"(
        (pad "1" smd rect (at 0 -1) (size 1 1) (layers "F.Cu") (net 1 "A"))
        (pad "2" smd rect (at 0 1) (size 1 1) (layers "F.Cu") (net 2 "B"))
        (pad "3" smd rect (at 1 -1) (size 1 1) (layers "F.Cu") (net 3 "VDD_SENSE"))
        (pad "4" smd rect (at 1 1) (size 1 1) (layers "F.Cu") (net 4 "VDD_EN"))))";
    }
    return text + ")";
}

TEST_CASE("Draft corridors avoid large parts and planes stay inside the board", "[approved_floorplan]") {
    const auto pcb = read_kicad_pcb(board_text());
    auto plan = seed_routing_plan(pcb);
    auto json = format_routing_floorplan(plan);
    CHECK(json == format_routing_floorplan(seed_routing_plan(pcb)));
    CHECK(json == format_routing_floorplan(read_routing_floorplan(pcb, json)));
    CHECK(json.find("\"estimated_vias\":4") != std::string::npos);
    CHECK(pcb.raw_text == board_text());
    int groups = 0, corridors = 0, planes = 0;
    const auto obstacle = Shape::rect(25000, 8000, 35000, 22000);
    for (const auto& i : plan.items) {
        CHECK(i.state == FloorplanDecision::Pending);
        if (i.kind == "group") {
            ++groups;
            if (i.id == "group/J1") CHECK(i.members == std::vector<std::string>{"J1", "R1"});
        } else if (i.kind == "corridor") {
            ++corridors;
            CHECK(i.layer == "F.Cu");
            CHECK(i.nets.size() == 4);
            REQUIRE(i.path_um.size() >= 3);
            for (size_t j = 1; j < i.path_um.size(); ++j)
                CHECK(dist_segment_shape(i.path_um[j - 1], i.path_um[j], obstacle) > 0);
        } else {
            ++planes;
            CHECK(i.layer == "In1.Cu");
            REQUIRE(i.nets.size() == 1);
            CHECK((i.nets.front() == "VDD" || i.nets.front() == "GND"));
            REQUIRE_FALSE(i.regions_um.empty());
            for (auto box : i.regions_um) {
                CHECK((box.x0 >= 0 && box.y0 >= 0 && box.x1 <= 60000 && box.y1 <= 30000));
                CHECK((box.x1 <= 10000 || box.x0 >= 14000 || box.y1 <= 2000 || box.y0 >= 5000));
                CHECK((box.x1 <= 40000 || box.x0 >= 45000 || box.y1 <= 1000 || box.y0 >= 4000));
            }
        }
    }
    CHECK(groups == 4);
    CHECK(corridors == 2);
    CHECK(planes == 2);
}

TEST_CASE("Routing needs a current decision for each ID", "[approved_floorplan]") {
    auto pcb = read_kicad_pcb(board_text());
    auto plan = seed_routing_plan(pcb);
    for (auto& i : plan.items) i.state = FloorplanDecision::Approved;
    auto& item = plan.items.at(5);
    REQUIRE(item.kind == "corridor");
    auto check = [&] { require_approved_plan(pcb, format_routing_floorplan(plan)); };
    CHECK_NOTHROW(check());
    item.state = FloorplanDecision::Pending;
    CHECK_THROWS_WITH(check(), ContainsSubstring(item.id) && ContainsSubstring("pending"));
    item.state = FloorplanDecision::Rejected;
    CHECK_THROWS_WITH(check(), ContainsSubstring(item.id) && ContainsSubstring("rejected"));
    item.state = FloorplanDecision::Locked;
    CHECK_NOTHROW(check());
    SECTION("A board edit changes the SHA-256 even if all obstacles stay in place") {
        pcb = read_kicad_pcb(board_text() + "\n");
        CHECK_THROWS_WITH(check(), ContainsSubstring(item.id) && ContainsSubstring("board_sha256"));
    }
    SECTION("A move in memory invalidates the decision with the same input bytes") {
        pcb.footprints.front().position_um.x += 1;
        CHECK_THROWS_WITH(check(), ContainsSubstring(item.id) && ContainsSubstring("obstacle_fingerprint"));
    }
    SECTION("A new board hash cannot restore an old decision") {
        pcb = read_kicad_pcb(board_text() + "\n");
        auto json = format_routing_floorplan(plan);
        json.replace(json.find(plan.board_sha256), 64, seed_routing_plan(pcb).board_sha256);
        CHECK_THROWS_WITH(require_approved_plan(pcb, json), ContainsSubstring(item.id));
    }
    SECTION("A zone edit invalidates the review") {
        pcb.zones.at(0).outline_um.front().y += 1;
        CHECK_THROWS_WITH(check(), ContainsSubstring("obstacle_fingerprint"));
    }
    SECTION("The file cannot redefine a path or its nets") {
        item.nets.clear();
        CHECK_THROWS_WITH(check(), ContainsSubstring(item.id));
    }
    SECTION("A deleted item is still required") {
        const auto id = plan.items.back().id;
        plan.items.pop_back();
        CHECK_THROWS_WITH(check(), ContainsSubstring(id));
        plan.items.clear();
        CHECK_THROWS_WITH(check(), ContainsSubstring("group/J1"));
    }
    SECTION("Duplicate and unknown IDs fail") {
        plan.items.push_back(plan.items.front());
        CHECK_THROWS_WITH(check(), ContainsSubstring("Duplicate"));
        plan.items.back().id = "unknown";
        CHECK_THROWS_WITH(check(), ContainsSubstring("unknown"));
    }
    SECTION("Bad syntax, schema, binding and states fail") {
        auto json = format_routing_floorplan(plan);
        auto change = [&](std::string from, std::string to) {
            auto copy = json;
            copy.replace(copy.find(from), from.size(), to);
            require_approved_plan(pcb, copy);
        };
        CHECK_THROWS_AS(change("schema_version", "version"), std::invalid_argument);
        CHECK_THROWS_AS(change("approved", "yes"), std::invalid_argument);
        CHECK_THROWS_AS(change("\"state\"", "\"other\""), std::invalid_argument);
        CHECK_THROWS_AS(change("\"id\"", "\"other\""), std::invalid_argument);
        CHECK_THROWS_AS(change("binding_sha256", "binding"), std::invalid_argument);
        CHECK_THROWS_AS(change("\"state\"", "\"state\":null,\"state\""), std::invalid_argument);
        CHECK_THROWS_AS(change("estimated_vias\":4", "estimated_vias\":1"), std::invalid_argument);
        CHECK_THROWS_AS(require_approved_plan(pcb, json + "x"), std::invalid_argument);
    }
}

TEST_CASE("A draft needs a closed board and a review needs items", "[approved_floorplan]") {
    CHECK_THROWS_AS(seed_routing_plan(read_kicad_pcb("(kicad_pcb (version 20240108))")), std::invalid_argument);
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108)
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
        (gr_rect (start 0 0) (end 10 10) (layer "Edge.Cuts") (width 0.1))))");
    const auto empty = format_routing_floorplan(seed_routing_plan(pcb));
    CHECK_THROWS_WITH(require_approved_plan(pcb, empty), ContainsSubstring("no items"));
}

struct Files {
    fs::path dir = fs::temp_directory_path() /
                   ("kr_approval_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string path(const char* name) const { return (dir / name).string(); }
    std::string put(const char* name, const std::string& bytes) const {
        std::ofstream(path(name), std::ios::binary) << bytes;
        return path(name);
    }
    std::string get(const char* name) const {
        std::ifstream file(path(name), std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }
};

TEST_CASE("The CLI gates a route before it writes a session", "[approved_floorplan]") {
    Files files;
    const auto pcb = files.put("b.kicad_pcb", board_text());
    const auto review = files.path("b.hr_floorplan.json");
    const auto output = files.path("b.ses");
    krtest::BoardSpec spec;
    spec.comps = {{"SMD2", "J1", 5000, 5000}, {"SMD2", "J2", 15000, 5000}};
    spec.nets = {{"A", {"J1-1", "J2-1"}}, {"B", {"J1-2", "J2-2"}}};
    const auto dsn = files.put("b.dsn", krtest::make_dsn(spec));
    std::ostringstream out, err;
    auto run = [&](const std::vector<std::string>& args) {
        err.str("");
        out.str("");
        return run_cli(args, out, err);
    };
    CHECK(run({"--input", pcb, "--seed-routing-plan"}) == kExitOk);
    CHECK(out.str() == format_routing_floorplan(seed_routing_plan(read_kicad_pcb(board_text()))));
    CHECK_FALSE(fs::exists(review));
    CHECK(run({"--pcb-in", pcb, "--seed-routing-plan", "--output", pcb}) == kExitUsage);
    CHECK(run({"--require-approved-plan"}) == kExitUsage);
    CHECK(run({"--seed-routing-plan", "--seed-routing-plan", "--pcb-in", pcb}) == kExitUsage);
    CHECK(run({"--seed-routing-plan", "--pcb-in", files.path("missing.kicad_pcb")}) == kExitError);
    CHECK(run({"--require-approved-plan", review, "--input", dsn, "--output", output}) == kExitUsage);
    CHECK(run({"--seed-routing-plan", "--pcb-in", pcb, "--input", dsn, "--output", review}) == kExitOk);
    CHECK(files.get("b.kicad_pcb") == board_text());
    std::vector<std::string> route{"--input", dsn, "--output", output, "--pcb-in", pcb,
                                   "--require-approved-plan", review};
    CHECK(run(route) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("pending"));
    CHECK_FALSE(fs::exists(output));
    auto plan = read_routing_floorplan(read_kicad_pcb(board_text()), files.get("b.hr_floorplan.json"), files.get("b.dsn"));
    for (auto& i : plan.items) i.state = FloorplanDecision::Approved;
    files.put("b.hr_floorplan.json", format_routing_floorplan(plan));
    files.put("b.kicad_pcb", board_text() + "\n");
    CHECK(run(route) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("board_sha256"));
    files.put("b.kicad_pcb", board_text());
    files.put("b.dsn", krtest::make_dsn(spec) + "\n");
    CHECK(run(route) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("dsn_sha256"));
    CHECK_FALSE(fs::exists(output));
    files.put("b.dsn", krtest::make_dsn(spec));
    route.insert(route.end(), {"--report", review});
    CHECK(run(route) == kExitUsage);
    route.resize(8);
    const auto code = run(route);
    INFO(err.str());
    REQUIRE(code == kExitOk);
    const auto gated = files.get("b.ses");
    REQUIRE_FALSE(gated.empty());
    route.resize(6);
    REQUIRE(fs::remove(output));
    REQUIRE(run(route) == kExitOk);
    CHECK(gated == files.get("b.ses"));
}
}  // namespace
