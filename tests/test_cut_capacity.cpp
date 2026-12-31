// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cut_capacity.hpp"

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::cuts;

TEST_CASE("A tight channel uses the widest run and each neighbour's clearance", "[cuts]") {
    Layout l;
    l.features = {{{-2000100, 0}, 10, 1, 1}, {{-1999999, 0}, 10, 2, 1}};
    l.wires = {{{{-2000080, -50}, {-2000080, 50}}, 13, 3, 1},
               {{{-2000070, -50}, {-2000070, 50}}, 21, 3, 1},
               {{{-2000030, -50}, {-2000030, 50}}, 30, 4, 1}};
    l.net_clearance = {0, 10, 10, 10, 10};
    CHECK(audit_cuts(l).overfull.empty());
    l.overrides[{3, 4}] = 11;
    auto audit = audit_cuts(l);
    REQUIRE(audit.overfull.size() == 1);
    CHECK(audit.overfull.front().shortfall_nm == 1);
    CHECK(audit.overfull.front().nets == std::vector<int>{3, 4});
    CHECK(audit_cuts(l, Options{80}).overfull.empty());
    CHECK(audit_cuts(l, Options{-1}).status == Status::InvalidInput);
    l.overrides.clear();
    l.wires.push_back({{{-2000050, -5}, {-2000050, 5}, {-2000040, 5}, {-2000040, -5}}, 1, 5, 1});
    CHECK(audit_cuts(l).overfull.empty());
    l.features.push_back({{-2000045, 3}, 1, 0, 1, Kind::Hole});
    CHECK_FALSE(audit_cuts(l).overfull.empty());
    l.net_clearance[2] = -1;
    CHECK(audit_cuts(l).status == Status::InvalidInput);
}

TEST_CASE("A via needs a free site inside the pad ring", "[cuts]") {
    Layout l;
    l.features = {{{-50, -50}, 35, 1, 1},
                  {{50, -50}, 35, 2, 1},
                  {{50, 50}, 35, 3, 1},
                  {{-50, 50}, 35, 4, 1},
                  {{0, 0}, 36, 5, 1, Kind::Via}};
    l.wires = {{{{-50, 0}, {0, -50}}, 10, 6, 1}};
    auto a = audit_cuts(l);
    REQUIRE(a.probes.size() == 1);
    CHECK(a.probes[0].room == Room::NoRoomVia);
    l.features.back().radius = 30;
    CHECK(via_room(l, 4).room == Room::Feasible);
    l.features[0].kind = Kind::UnsupportedShape;
    CHECK(via_room(l, 4).room == Room::Unknown);
    CHECK(audit_cuts(l).status == Status::UnsupportedShape);
}

TEST_CASE("A partition counts open nets once and includes all passages", "[cuts]") {
    Layout l;
    l.min_width = 10;
    l.outline = {{-100, -100}, {100, -100}, {100, -90}, {-40, -90}, {-40, 90}, {100, 90}, {100, 100}, {-100, 100}};
    for (int i = 1; i <= 3; ++i)
        for (int side : {-1, 1})
            l.features.push_back({{side * 20 * i, -95}, 2, i, 1});
    Options opt;
    opt.sample_board = false;
    opt.partitions = {{{0, 0}, {0, 1}, "neck"}};
    auto neck = audit_cuts(l, opt).tightest.value();
    CHECK(neck.slack == -1);
    CHECK(neck.intervals.at(1) == std::vector<std::pair<Nm, Nm>>{{-100, -90}, {90, 100}});
    l.layers = 7;
    for (auto& f : l.features)
        f.layers = 7;
    l.wires.push_back({{{-18, -95}, {18, -95}}, 10, 1, 2});
    l.features.push_back({{0, 95}, 2, 3, 1});
    auto detour = audit_cuts(l, opt).tightest.value();
    CHECK(detour.obligated == std::vector<int>{2});
    CHECK(detour.capacity.at(2) == 2);
    CHECK(detour.slack > 0);
    CHECK(audit_cuts(l).tightest->bound == Bound::Advisory);
}

Board cut_board() {
    Board b;
    b.layers.resize(2);
    b.nets.resize(3);
    b.default_width = 100;
    b.default_clearance = 50;
    b.boundaries = {{{-1000, -1000}, {1000, -1000}, {1000, 1000}, {-1000, 1000}, {-1000, -1000}}};
    for (auto& n : b.nets)
        n.clearance = 50;
    for (int side : {-1, 1}) {
        Pad pad;
        pad.pos = {side * 200., 0};
        pad.net = 0;
        pad.copper = {{0, Shape::circle(pad.pos, 100)}, {1, Shape::circle(pad.pos, 100)}};
        b.pads.push_back(pad);
    }
    b.fixed_wires.push_back({1, 0, 100, {{0, -300}, {0, 300}}});
    return b;
}

TEST_CASE("The cut report uses the final copper and the board rule floor", "[cuts]") {
    auto b = cut_board();
    RouterOptions rules;
    CHECK(audit_json(b, {}, rules).find(R"("overfull":[])") != std::string::npos);
    b.nets[0].clearance = 50.001;
    auto json = audit_json(b, {}, rules);
    CHECK(json.find(R"("shortfall_nm":2)") != std::string::npos);
    CHECK(json.find(R"("bound":"advisory")") != std::string::npos);
    CHECK(json.find(R"("intervals":[[-1000000,1000000]])") != std::string::npos);
    RouteResult r;
    r.fixed_wire_removed = {1};
    CHECK(audit_json(b, r, rules).find(R"("wires":0)") != std::string::npos);
    r.fixed_wire_kept_parts.emplace_back(0, b.fixed_wires.front());
    b.vias.resize(1);
    b.vias[0].diameter = 200;
    b.fixed_vias.push_back({2, 0, {-200, 400}});
    r.nets.resize(3);
    r.nets[2].vias.push_back({0, {200, 400}});
    r.nets[1].wires.push_back({0, 101, {{0, 350}, {0, 450}}});
    json = audit_json(b, r, rules);
    CHECK(json.find(R"("shortfall_nm":1000)") != std::string::npos);
    CHECK(json.find(R"("room":"unknown")") != std::string::npos);
    r.fixed_via_removed = {1};
    b.pads[0].copper[0].shape = Shape::rect(-300, -100, -100, 100);
    b.pads[1].copper[0].shape = Shape::capsule({190, 0}, {210, 0}, 100);
    b.pads[0].copper[1].shape.holes.push_back(Shape::circle({-200, 0}, 50));
    b.pads[1].copper[1].shape = Shape::rect(500, 500, 700, 700);
    b.fixed_wires.push_back({});
    b.boundaries.resize(2);
    json = audit_json(b, r, rules);
    CHECK(json.find(R"("inscribed_disks":3,"unsupported":3)") != std::string::npos);
    b.layers.resize(65);
    CHECK(audit_json(b, r, rules).find("unsupported_layers") != std::string::npos);
    b.layers.resize(2);
    r.nets[1].wires[0].width = 0;
    CHECK(audit_json(b, r, rules).find("invalid_input") != std::string::npos);
}

TEST_CASE("The board scan uses the full pad at a corner and across a cut", "[cuts]") {
    auto b = cut_board();
    b.fixed_wires.clear();
    for (auto& pad : b.pads) {
        const auto x = pad.pos.x;
        pad.copper = {{0, Shape::rect(x - 100, -100, x + 100, 100)}};
    }
    Options opt;
    opt.sample_board = false;
    opt.partitions = {{{0, 0}, {0, 1}, "middle"}};
    CHECK(audit_json(b, {}, {}, opt).find(R"("obligated_nets":[1])") != std::string::npos);
    b.fixed_wires.push_back({0, 0, 10, {{-110, 90}, {110, 90}}});
    CHECK(audit_json(b, {}, {}, opt).find(R"("tightest":null)") != std::string::npos);
    b.fixed_wires.clear();
    b.pads.front().copper[0].shape = Shape::rect(-300, -10, 10, 10);
    CHECK(audit_json(b, {}, {}, opt).find(R"("tightest":null)") != std::string::npos);
    b.pads.front().copper[0].shape = Shape::capsule({-300, 0}, {-5, 0}, 10);
    CHECK(audit_json(b, {}, {}, opt).find(R"("tightest":null)") != std::string::npos);
}

TEST_CASE("A saved crossing at a shared vertex counts once", "[cuts]") {
    auto b = cut_board();
    b.fixed_wires = {{1, 0, 101, {{0, 0}, {0, -300}}}, {1, 0, 101, {{0, 300}, {0, 0}}}};
    CHECK(audit_json(b, {}, {}).find(R"("shortfall_nm":1000)") != std::string::npos);
    b.fixed_wires.push_back({1, 0, 101, {{0, 300}, {50, 300}}});
    b.fixed_wires.push_back({1, 0, 101, {{50, -300}, {50, 300}}});
    CHECK(audit_json(b, {}, {}).find(R"("overfull":[])") != std::string::npos);
}

TEST_CASE("One and four workers give the same cut report and session", "[cuts]") {
    krtest::BoardSpec spec;
    spec.comps = {{"THT2", "R1", 4500, 3000}, {"THT2", "R2", 14000, 6000}};
    spec.nets = {{"A", {"R1-1", "R2-2"}}, {"B", {"R1-2", "R2-1"}}};
    auto b = read_dsn(krtest::make_dsn(spec));
    std::string expected;
    for (int count : {1, 4}) {
        RouterOptions o;
        o.threads = count;
        auto r = route_board(b, o);
        CHECK(verify_routes(b, r, o).empty());
        for (int i : {0, 1})
            CHECK(krtest::copper_connected(b, r, i));
        std::ostringstream before, after;
        write_ses(before, b, r, "test", "test.dsn");
        const auto report = audit_json(b, r, o);
        write_ses(after, b, r, "test", "test.dsn");
        CHECK(after.str() == before.str());
        CHECK(report.find(R"("overfull":[])") != std::string::npos);
        if (count == 1)
            expected = report + before.str();
        else
            CHECK(report + before.str() == expected);
    }
}

TEST_CASE("The CLI adds the audit after routing and preserves the session", "[cuts]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("cut-audit-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{dir};
    const auto dsn = fs::path(KR_SOURCE_DIR) / "examples/tutorial/01_simple_board/simple_board.dsn";
    auto read = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto ses = dir / "board.ses", report = dir / "board.json";
    std::ostringstream out, err;
    std::vector<std::string> args{"--input", dsn.string(), "--report", report.string()};
    auto saved = args;
    saved.push_back("--audit-cuts");
    REQUIRE(run_cli(saved, out, err) == kExitOk);
    CHECK(read(report).find(R"("cut_audit":)") != std::string::npos);
    args.insert(args.end(), {"--output", ses.string()});
    REQUIRE(run_cli(args, out, err) == kExitOk);
    const auto before = read(ses);
    REQUIRE_FALSE(before.empty());
    CHECK(read(report).find("cut_audit") == std::string::npos);
    args.push_back("--audit-cuts");
    REQUIRE(run_cli(args, out, err) == kExitOk);
    CHECK(read(ses) == before);
    const auto json = read(report);
    CHECK(json.find(R"("cut_audit":)") != std::string::npos);
    CHECK(json.find(R"("tightest":null)") != std::string::npos);
}

TEST_CASE("The CLI rejects an invalid cut gap and reads saved copper", "[cuts]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--cut-max-gap-mm", "1"}, out, err) == kExitUsage);
    CHECK(run_cli({"--audit-cuts", "--cut-max-gap-mm", "-1"}, out, err) == kExitUsage);
    CHECK(run_cli({"--audit-cuts", "--estimate"}, out, err) == kExitUsage);
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "rules/pic_programmer-rules.kicad_pcb";
    CHECK(run_cli({"--audit-cuts", "--pcb-in", file.string(), "--cut-max-gap-mm", "1.25"}, out, err) == kExitOk);
    CHECK(out.str().find(R"("max_gap_nm":1250000)") != std::string::npos);
    CHECK(out.str().find(R"("overfull":[])") != std::string::npos);
}
} // namespace
