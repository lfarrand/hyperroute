// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/bus_router.hpp"
#include "kr/checkpoint.hpp"
#include "kr/complete_draft_preview.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "fixtures.hpp"
#include "native_checkpoint.hpp"
#include "route_checks.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace {
using namespace kr;

template<class T>
concept Output = requires(const T& t, const KiCadPcb& pcb) { pcb.write_with_edits(t); } ||
                 requires(const T& t, const Board& b, std::ostream& os) { write_ses(os, b, t, "", ""); } ||
                 requires(const T& t, const Board& b, const KiCadPcb& pcb) { write_routed_kicad_pcb(b, t, pcb); } ||
                 requires(const T& t, NativeCheckpointRunnerState& state) { state.result = t; } ||
                 requires(const T& t) { score_route_result(t, 0); } || requires(T& t) { t.apply(); };
static_assert(Output<RouteResult> && Output<KiCadEditSet>);
static_assert(!Output<CompleteDraftPreview> && !Output<DraftReport> && !Output<DraftPath>);
static_assert(!std::is_convertible_v<DraftReport, RouteResult>);

struct Fixture {
    Board board;
    RouteResult legal;
    CompleteDraftPreview preview;

    Fixture() {
        board.layers = {{"F.Cu"}, {"B.Cu"}};
        board.default_width = 100;
        board.default_clearance = 100;
    }

    int pad(int net, Vec2 p, int layer) {
        const int i = int(board.pads.size());
        board.nets[net].pads.push_back(i);
        board.pads.push_back({"J", std::to_string(i), net, p, {{layer, Shape::circle(p, 30)}}});
        return i;
    }

    void open(std::string name, Vec2 a, Vec2 b, int from = 0, int to = 0) {
        const int n = int(board.nets.size());
        board.nets.push_back({std::move(name), {}, 100, 100, -1, ""});
        pad(n, a, from);
        pad(n, b, to);
        legal.nets.emplace_back();
        legal.set_net_counts(n, 1, 0, 0);
    }

    const DraftReport& request() {
        preview.request(board, legal, 7);
        REQUIRE(preview.view(7));
        return *preview.view(7);
    }
};

// Reconstruct the verifier input independently, without a conversion in
// production. Check the original result and every additional pair of nets.
RouteResult check(const Fixture& f, const DraftReport& d) {
    auto trial = f.legal;
    for (const auto& path : d.paths) {
        const int n = path.connection.net;
        REQUIRE_FALSE(path.vertices.empty());
        CHECK(norm(path.vertices.front().position - f.board.pads[path.connection.source_pad].pos) == 0);
        CHECK(norm(path.vertices.back().position - f.board.pads[path.connection.target_pad].pos) == 0);
        for (std::size_t i = 1; i < path.vertices.size(); ++i) {
            const auto a = path.vertices[i - 1], b = path.vertices[i];
            if (a.layer == b.layer)
                trial.nets[n].wires.push_back({a.layer, 100, {a.position, b.position}});
            else
                trial.nets[n].vias.push_back({f.board.nets[n].via, a.position});
        }
    }
    const auto before = verify_routes(f.board, f.legal, {});
    auto all = verify_routes(f.board, trial, {});
    REQUIRE(d.legal_drc.size() == before.size());
    REQUIRE(all.size() == before.size() + d.conflicts.size());
    for (const auto& v : before) {
        const auto it = std::find_if(all.begin(), all.end(), [&](const Violation& other) {
            return other.what == v.what && norm(other.where - v.where) == 0;
        });
        REQUIRE(it != all.end());
        all.erase(it);
    }
    for (const auto& m : d.conflicts) {
        const auto it = std::find_if(all.begin(), all.end(), [&](const Violation& v) {
            return std::minmax(v.net_a, v.net_b) == std::minmax(m.first.net, m.second.net);
        });
        REQUIRE(it != all.end());
        if (it->clearance) {
            CHECK((it->clearance->actual_um <= kZeroGap) == (m.rule == PreviewConflict::Short));
            CHECK(it->clearance->layer == m.layer);
        }
        all.erase(it);
    }
    CHECK(all.empty());
    return trial;
}

TEST_CASE("Two clear paths short each other and a third has no layer transition", "[complete_draft]") {
    Fixture f;
    f.open("X", {0, 1600}, {6000, 1600});
    f.open("Y", {2300, 0}, {2300, 4900});
    f.open("BLOCKED", {8000, 0}, {8000, 4900}, 0, 1);
    for (int first : {0, 2}) {
        auto alone = preview_conflict_path(f.board, f.legal, {first, first + 1, {}, {}});
        REQUIRE(alone.path.size() == 2);
        CHECK(alone.markers.empty());
    }
    const auto& d = f.request();
    CHECK(d.legal_open == 3);
    CHECK(d.legal_drc.empty());
    CHECK_FALSE(d.complete());
    REQUIRE(d.paths.size() == 2);
    REQUIRE(d.no_path.size() == 1);
    CHECK(d.no_path[0].net == 2);
    CHECK(d.no_path[0].source_pad == 4);
    CHECK(d.no_path[0].target_pad == 5);
    REQUIRE(d.conflicts.size() == 1);
    const auto& m = d.conflicts.front();
    CHECK(m.rule == PreviewConflict::Short);
    CHECK(m.layer == 0);
    CHECK(m.first.net == 0);
    CHECK(m.second.net == 1);
    CHECK(m.first.path == 0);
    CHECK(m.second.path == 1);
    CHECK(m.first.id == "draft/0/0");
    CHECK(m.second.id == "draft/1/0");
    CHECK(m.first.name == "track");
    CHECK(m.second.name == "track");
    CHECK(m.position.x == 2300);
    CHECK(m.position.y == 1600);
    const auto trial = check(f, d);
    CHECK(krtest::copper_connected(f.board, trial, 0));
    CHECK(krtest::copper_connected(f.board, trial, 1));
    CHECK_FALSE(krtest::copper_connected(f.board, trial, 2));
    CHECK_FALSE(krtest::copper_connected(f.board, f.legal, 0));

    f.board.pads[5].copper.front().layer = 0;
    const auto& full = f.request();
    CHECK(full.complete());
    CHECK(full.legal_open == 3);
    CHECK(full.paths.size() == 3);
    CHECK(full.conflicts.size() == 1);
    check(f, full);
}

TEST_CASE("A draft separates old DRC, board conflicts and a joint short", "[complete_draft]") {
    Fixture f;
    f.open("X", {0, 0}, {6000, 0});
    f.open("Y", {2100, -2000}, {2100, 2000});
    f.board.nets.push_back({"BUS", {}, 100, 100, -1, ""});
    f.legal.nets.emplace_back().wires.push_back({0, 100, {{4000, -1500}, {4000, 1500}}});
    f.pad(2, {5200, 150}, 0);
    for (Vec2 p : {Vec2{4000, 1200}, Vec2{1000, 0}}) {
        Keepout k;
        k.shape = Shape::circle(p, 50);
        k.name = "window";
        f.board.keepouts.push_back(k);
    }
    f.legal.existing_violations = verify_routes(f.board, f.legal, {});
    const auto& d = f.request();
    CHECK(d.complete());
    CHECK(d.legal_open == 2);
    REQUIRE(d.legal_drc.size() == 1);
    REQUIRE(d.existing_violations.size() == 1);
    CHECK(d.legal_drc.front().what == f.legal.existing_violations.front().what);
    CHECK(d.existing_violations.front().what == d.legal_drc.front().what);
    REQUIRE(d.conflicts.size() == 4);
    check(f, d);
    for (const auto& m : d.conflicts) {
        CHECK(m.first.net == 0);
        CHECK(m.first.path == 0);
        CHECK(m.layer == 0);
        CHECK(m.position.y == 0);
        if (m.second.path) {
            CHECK(m.rule == PreviewConflict::Short);
            CHECK(m.position.x == 2100);
            CHECK(m.second.net == 1);
        } else if (m.second.id == "pad/4") {
            CHECK(m.rule == PreviewConflict::Clearance);
            CHECK(m.second.name == "J-4");
            CHECK(m.second.net == 2);
            CHECK(m.position.x == 5200);
        } else if (m.second.id == "keepout/1") {
            CHECK(m.rule == PreviewConflict::Keepout);
            CHECK(m.second.net == -1);
            CHECK(m.position.x == 1000);
        } else {
            CHECK(m.second.id == "BUS track 0/0");
            CHECK(m.second.net == 2);
            CHECK(m.rule == PreviewConflict::Short);
            CHECK(m.position.x == 4000);
        }
    }
}

TEST_CASE("Draft pair checks respect layers, margins and via drill precedence", "[complete_draft]") {
    Fixture f;
    SECTION("parallel clearance at the routed margin") {
        f.open("X", {0, 0}, {6000, 0});
        f.open("Y", {1500, 200}, {4500, 200});
        const auto& d = f.request();
        check(f, d);
        REQUIRE(d.conflicts.size() == 1);
        const auto& m = d.conflicts.front();
        CHECK(m.rule == PreviewConflict::Clearance);
        CHECK(m.position.x == 1500);
        CHECK(m.position.y == 0);
        CHECK(dist_point_segment(m.position, {1500, 200}, {4500, 200}) == 200);
    }
    SECTION("different layers and the first legal gap") {
        f.open("X", {0, 0}, {6000, 0});
        f.open("Y", {1500, 201}, {4500, 201});
        f.open("Z", {3000, -2000}, {3000, 2000}, 1, 1);
        const auto& d = f.request();
        CHECK(d.complete());
        CHECK(d.conflicts.empty());
        check(f, d);
    }
    SECTION("through vias, a track on the back and static pads") {
        f.open("A", {0, 0}, {0, 0}, 0, 1);
        f.open("B", {350, 0}, {350, 0}, 0, 1);
        f.open("C", {-2000, 0}, {2000, 0}, 1, 1);
        f.board.vias.push_back({"TH", 400, 200, 0, 1});
        f.board.nets[0].via = f.board.nets[1].via = 0;
        const auto& d = f.request();
        const auto trial = check(f, d);
        CHECK(krtest::copper_connected(f.board, trial, 0));
        int joint = 0;
        for (const auto& m : d.conflicts) {
            if (!m.second.path) continue;
            ++joint;
            CHECK(m.rule == PreviewConflict::Hole);
            CHECK(m.layer == (m.second.net == 1 ? -1 : 1));
            CHECK(m.position.x == (m.first.net == 0 ? 0 : 350));
            CHECK(m.position.y == 0);
        }
        CHECK(joint == 3);
    }
}

TEST_CASE("Open ends use legal copper groups and keep all reachable subtrees", "[complete_draft]") {
    Fixture f;
    f.open("MULTI", {0, 0}, {1500, 0});
    f.pad(0, {3000, 0}, 1);
    f.pad(0, {6000, 0}, 1);
    f.pad(0, {3000, 2000}, 1);
    f.legal.nets[0].wires.push_back({0, 100, {{0, 0}, {1500, 0}}});
    f.legal.set_net_counts(0, 4, 1, 0);
    const auto& d = f.request();
    REQUIRE(d.no_path.size() == 1);
    CHECK(d.no_path[0].target_pad == 2);
    REQUIRE(d.paths.size() == 2);
    CHECK(d.paths[0].connection.source_pad == 2);
    CHECK(d.paths[1].connection.target_pad == 4);
    CHECK(d.conflicts.empty());
    check(f, d);
}

TEST_CASE("Draft output commands refuse even a complete clear path", "[complete_draft]") {
    Fixture f;
    f.open("X", {0, 0}, {6000, 0});
    f.board.nets.push_back({"BUS", {}, 100, 100, -1, ""});
    f.legal.nets.emplace_back().wires.push_back({0, 100, {{0, 2000}, {6000, 2000}}});
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator pcbnew)
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "X") (net 2 "BUS")))");
    auto bytes = [&] {
        std::ostringstream session, score;
        write_ses(session, f.board, f.legal, "out.ses", "base.dsn");
        NativeCheckpointRunnerState state;
        state.result = f.legal;
        const auto s = score_route_result(f.legal, int(verify_routes(f.board, f.legal, {}).size()));
        score << f.legal.connections << ' ' << s.routed << ' ' << s.violations << ' ' << s.vias << ' '
              << s.track_mm << ' ' << f.legal.expansions;
        return std::array{session.str(), write_routed_kicad_pcb(f.board, f.legal, pcb),
                          serialize_native_checkpoint_json({}, "{}", "", "out.kicad_pcb", "", state), score.str()};
    };
    const auto baseline = bytes();
    REQUIRE(baseline[0].find("BUS") != std::string::npos);
    REQUIRE(baseline[1].find("(segment") != std::string::npos);
    REQUIRE(baseline[2].find("schema_version") != std::string::npos);
    const auto& d = f.request();
    REQUIRE(d.complete());
    REQUIRE(d.conflicts.empty());
    CHECK(d.permits(DraftAction::View));
    for (auto action : {DraftAction::Apply, DraftAction::ExportSession, DraftAction::ExportBoard,
                        DraftAction::SaveCheckpoint, DraftAction::ScoreBenchmark}) {
        CHECK_FALSE(d.permits(action));
        CHECK(bytes() == baseline);
    }
    CHECK_FALSE(krtest::copper_connected(f.board, f.legal, 0));
    f.preview.reload();
    CHECK(bytes() == baseline);
}

TEST_CASE("A diagnostic request leaves the default router session unchanged", "[complete_draft]") {
    krtest::BoardSpec spec;
    spec.with_via = false;
    spec.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000},
                  {"SMD1", "U3", 2000, 2000}, {"SMD1", "U4", 6000, 2000}};
    spec.nets = {{"OPEN", {"U1-1", "U2-1"}}, {"ROUTED", {"U3-1", "U4-1"}}};
    spec.extra_structure = "    (keepout \"\" (rect F.Cu 9500 -100 10500 10100))\n";
    const Board b = read_dsn(krtest::make_dsn(spec));
    const auto legal = route_board(b, {});
    REQUIRE(legal.connections == 2);
    REQUIRE(legal.connections_routed == 1);
    REQUIRE(verify_routes(b, legal, {}).empty());
    REQUIRE(krtest::copper_connected(b, legal, 1));
    auto session = [&] {
        std::ostringstream out;
        write_ses(out, b, legal, "default.ses", "test.dsn");
        return out.str();
    };
    const auto before = session();
    CompleteDraftPreview preview;
    CHECK_FALSE(preview.view(42));
    preview.request(b, legal, 42);
    const auto* d = preview.view(42);
    REQUIRE(d);
    CHECK(d->complete());
    CHECK(d->legal_open == 1);
    CHECK(d->legal_drc.empty());
    REQUIRE(d->conflicts.size() == 1);
    CHECK(d->conflicts[0].rule == PreviewConflict::Keepout);
    CHECK(session() == before);
    CHECK_FALSE(krtest::copper_connected(b, legal, 0));
}

TEST_CASE("Only an explicit request creates a draft and each invalidation removes it", "[complete_draft]") {
    Fixture f;
    CHECK_FALSE(f.preview.view(0));
    CHECK(f.request().complete());
    f.preview.cancel();
    CHECK_FALSE(f.preview.view(7));
    f.open("X", {0, 0}, {3000, 0});
    f.request();
    f.preview.reload();
    CHECK_FALSE(f.preview.view(7));
    f.request();
    CHECK_FALSE(f.preview.view(8));
    CHECK_FALSE(f.preview.view(7));
    f.request();
    f.preview.board_changed(6);
    CHECK_FALSE(f.preview.view(7));
    f.request();
    SECTION("stale total") { ++f.legal.connections; }
    SECTION("stale net count") { f.legal.set_net_counts(0, 2, 0, 0); }
    SECTION("different board") { f.legal.nets.clear(); }
    SECTION("unsupported model") { f.legal.nets[0].arcs.emplace_back(); }
    CHECK_THROWS_AS(f.preview.request(f.board, f.legal, 7), std::invalid_argument);
    CHECK_FALSE(f.preview.view(7));
}

}  // namespace
