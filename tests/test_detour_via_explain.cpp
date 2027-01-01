// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/detour_via_explain.hpp"

#include "detour_fixture.hpp"
#include "kr/copper_connected.hpp"
#include "kr/native_board_model.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

namespace {
using namespace kr;
using namespace kr::assisted_fixture;

constexpr SpanSelection track{false, 0}, via{true, 0};

using detour_fixture::Sample;

void expect_live(const SpanWitness& w) {
    INFO(w.summary());
    if (!w.replacement && w.reason == "Cannot find KiCad for the swap check." && krtest::environment("KR_REQUIRE_LIVE") != "1")
        SKIP("The live check requires KiCad 10.0.9.");
    REQUIRE(w.replacement);
    CHECK(w.after_um < w.before_um);
}

TEST_CASE("Only a replay can name the cause of a detour", "[982]") {
    Sample s;
    s.detour();
    SECTION("Track on a locked net") {
        s.cross("B", 9, true);
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        REQUIRE(w.hits.size() == 1);
        const auto& h = w.hits.front();
        CHECK(h.object == "track");
        CHECK(h.net == "B");
        CHECK(h.index == 3);
        CHECK(h.layer == "F.Cu");
        CHECK(h.locked);
        CHECK(h.necessary);
        CHECK(h.distance_um == 0);
        CHECK(h.shortfall_um == h.required_um);
        CHECK(h.shortfall_um > 0);
        CHECK_FALSE(w.replacement);
    }
    SECTION("Keepout") {
        s.out << R"((zone (net "")(layer "F.Cu")
(keepout (tracks not_allowed)(vias allowed)(pads allowed)(copperpour allowed)(footprints allowed))
(polygon (pts (xy 12 9)(xy 13 9)(xy 13 11)(xy 12 11)))))";
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        REQUIRE(w.hits.size() == 1);
        CHECK(w.hits.front().object == "keepout");
        CHECK(w.hits.front().necessary);
        CHECK_FALSE(w.replacement);
    }
    SECTION("Two independent blockers") {
        s.cross();
        s.cross("C", 16);
        const auto w = explain_span(s.get(), track, 1);
        INFO(w.summary());
        REQUIRE(w.hits.size() == 2);
        CHECK_FALSE(w.hits[0].necessary);
        CHECK_FALSE(w.hits[1].necessary);
        CHECK(w.hits[0].net != w.hits[1].net);
        CHECK(w.status == SpanStatus::SearchLimitReached);
        CHECK(w.expansions == 1);
        CHECK(replay_span(s.get(), w));
        auto invalid = w;
        invalid.hits[1].necessary = true;
        CHECK_FALSE(replay_span(s.get(), invalid));
        invalid = w;
        invalid.candidate.pts.front().x += 1;
        CHECK_FALSE(replay_span(s.get(), invalid));
        CHECK_FALSE(w.replacement);
    }
    SECTION("Pad near the span") {
        s.pad("B", 15, 10.4);
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        REQUIRE(w.hits.size() == 1);
        CHECK(w.hits.front().necessary);
        CHECK(w.hits.front().object == "pad");
        CHECK(w.hits.front().distance_um == 50);
        CHECK_FALSE(w.replacement);
    }
    SECTION("A fixed via can have a land and a hole at the same site") {
        s.hole("B", 10, true);
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        REQUIRE_FALSE(w.hits.empty());
        for (const auto& h : w.hits) {
            CHECK(h.object == "via");
            CHECK(h.locked);
            CHECK(h.necessary);
        }
        CHECK_FALSE(w.replacement);
    }
}

TEST_CASE("A rule lift removes only one clause from the diagnostic copy", "[982]") {
    Sample s;
    s.detour();
    s.pad("B", 15, 10.6);
    auto doc = s.get();
    doc.rules = R"((version 1)
(rule "Wide gap" (constraint clearance (min 0.5mm)) (constraint track_width (min 0.1mm)))
(rule "Other width" (condition "A.NetName == 'B'") (constraint track_width (min 0.15mm))))";
    const auto rules = doc.rules;
    const auto w = explain_span(doc, track);
    INFO(w.summary());
    CHECK(doc.rules == rules);
    CHECK(replay_span(doc, w));
    doc.rules.reset();
    CHECK_FALSE(replay_span(doc, w));
    REQUIRE(w.hits.size() == 2);
    CHECK(w.hits[0].object == "pad");
    CHECK(w.hits[0].distance_um == 250);
    CHECK(w.hits[0].required_um == 510);
    CHECK(w.hits[1].object == "custom rule");
    CHECK(w.hits[1].rule == "Wide gap / clearance");
    CHECK(w.hits[1].necessary);
    CHECK_FALSE(w.replacement);
}

TEST_CASE("A counterfactual cannot relax a width or edge rule for a swap", "[982]") {
    Sample s;
    s.detour();
    SECTION("The direct track is too narrow") {
        auto doc = s.get();
        doc.rules = R"((version 1)(rule "Minimum" (constraint track_width (min 0.35mm))))";
        const auto w = explain_span(doc, track);
        INFO(w.summary());
        REQUIRE_FALSE(w.hits.empty());
        CHECK(w.hits.back().rule == "Minimum / track_width");
        CHECK(w.hits.back().necessary);
        CHECK_FALSE(w.replacement);
    }
    SECTION("An internal edge crosses the path") {
        s.out << R"((gr_rect(start 12 9)(end 13 11)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts")))";
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        REQUIRE_FALSE(w.hits.empty());
        CHECK(w.hits.front().rule == "edge clearance");
        CHECK(w.hits.front().necessary);
        CHECK_FALSE(w.replacement);
    }
}

TEST_CASE("The original connection and the KiCad check are mandatory", "[982]") {
    Sample s;
    s.detour();
    SECTION("The selected trace is a branch") {
        s.line("A", 5, 15, 5, 16);
        CHECK(explain_span(s.get(), {false, 3}).status == SpanStatus::Inconclusive);
    }
    SECTION("A locked segment protects the complete net") {
        auto doc = s.get();
        doc.board = replace(doc.board, "(width 0.2)", "(width 0.2)(locked yes)");
        CHECK(explain_span(doc, track).status == SpanStatus::Inconclusive);
    }
    SECTION("A direct track has no shorter path") {
        s.cross();
        CHECK(explain_span(s.get(), {false, 3}).status == SpanStatus::Inconclusive);
    }
    SECTION("An open net prevents publication") {
        s.pad("B", 12, 7);
        s.pad("B", 14, 7);
        const auto w = explain_span(s.get(), track);
        CHECK_FALSE(w.replacement);
        CHECK(w.reason == "A net has an open connection after readback.");
    }
    SECTION("KiCad detects a dangling track on a different net") {
        s.line("B", 11, 6, 12, 6, true);
        const auto w = explain_span(s.get(), track);
        INFO(w.summary());
        CHECK_FALSE(w.replacement);
        if (w.reason == "Cannot find KiCad for the swap check." && krtest::environment("KR_REQUIRE_LIVE") != "1")
            SKIP("The live check requires KiCad 10.0.9.");
        CHECK(w.reason == "KiCad did not confirm zero violations and zero open connections.");
    }
}

TEST_CASE("A via can be necessary on the tested span", "[982]") {
    Sample s;
    SECTION("Pad layers do not meet") {
        s.jump(true);
        const auto w = explain_span(s.get(), via);
        INFO(w.summary());
        REQUIRE(w.hits.size() == 1);
        CHECK(w.hits.front().necessary);
        CHECK(w.via == ViaNeed::ForcedByPads);
        CHECK_FALSE(w.replacement);
    }
    SECTION("Locked copper is fixed") {
        s.jump();
        s.cross("B", 12, true);
        const auto w = explain_span(s.get(), via);
        INFO(w.summary());
        CHECK(w.via == ViaNeed::FixedOnSpan);
        CHECK_FALSE(w.replacement);
    }
    SECTION("The other net can move") {
        s.jump();
        s.cross("B", 6.25);
        const auto doc = s.get();
        const auto w = explain_span(doc, via, 2);
        INFO(w.summary());
        CHECK(w.via == ViaNeed::MovableBlocker);
        CHECK(w.status == SpanStatus::SearchLimitReached);
        const auto done = explain_span(doc, via);
        expect_live(done);
        CHECK(done.via == ViaNeed::Removable);
        CHECK(read_kicad_pcb(*done.replacement).vias_on_net("A").empty());
    }
}

TEST_CASE("The priority search stops without a partial edit", "[982]") {
    Sample s;
    s.detour();
    s.cross();
    auto doc = s.get();
    const auto before = input_sha256(doc.board);
    int polls = 0;
    const auto w = explain_span(doc, track, 20000, [&] { return ++polls == 10; });
    INFO(w.summary());
    CHECK(w.status == SpanStatus::Cancelled);
    CHECK(w.expansions > 0);
    CHECK_FALSE(w.replacement);
    CHECK(input_sha256(doc.board) == before);
    CHECK(explain_span(doc, {false, 100}).status == SpanStatus::Inconclusive);
    SECTION("Four nets exceed the bound") {
        s.cross("C", 10);
        s.cross("D", 13);
        s.cross("E", 16);
        const auto many = explain_span(s.get(), track);
        CHECK(many.hits.size() == 4);
        CHECK(many.order.empty());
        CHECK_FALSE(many.replacement);
    }
    SECTION("A short detour costs less than two new vias") {
        Sample short_path;
        short_path.detour(11);
        short_path.pad("B", 15, 9.3);
        short_path.pad("B", 15, 10.5);
        short_path.line("B", 15, 9.3, 15, 10.5);
        const auto bad = explain_span(short_path.get(), track);
        INFO(bad.summary());
        CHECK_FALSE(bad.replacement);
        CHECK(bad.reason == "The total cost did not decrease.");
    }
}

TEST_CASE("Three blocking nets move under the original rules", "[982][live_kicad]") {
    Sample s;
    s.detour();
    s.loop("B", 8);
    s.loop("C", 14);
    s.loop("D", 20);
    s.cross("FIX", 27, true);
    const auto doc = s.get();
    auto w = explain_span(doc, track);
    expect_live(w);
    INFO(w.summary());
    REQUIRE(w.order.size() == 4);
    CHECK(w.order.front() == "A");
    CHECK(replay_span(doc, w));
    for (int threads : {1, 4, 4}) {
        auto again = explain_span(doc, track, 20000, {}, threads);
        CHECK(w.summary() == again.summary());
        CHECK(w.replacement == again.replacement);
    }
    const auto next = native_board_snapshot(*w.replacement, *doc.project, "");
    RouteResult r;
    r.nets.resize(next.board.nets.size());
    for (int n = 0; n < int(next.board.nets.size()); ++n) CHECK(copper_connected(next.board, r, n, true));
    CHECK(next.options().min_clearance_um == 100);
    REQUIRE(next.pcb.segments_on_net("FIX").size() == 1);
    CHECK(next.pcb.segments_on_net("FIX").front()->locked);
    CHECK(w.replacement->find("(start 27 8)(end 27 12)") != std::string::npos);
}

TEST_CASE("Ghost review and the editor keep exact revisions", "[982][live_kicad]") {
    Sample s;
    s.detour();
    s.loop("B", 9);
    const auto doc = s.get();
    const auto w = explain_span(doc, track);
    expect_live(w);
    GhostDesign live{doc.board, sheet(false), {}};
    const auto before = live;
    auto p = project();
    p.paths.clear();
    ai_provenance::ReviewLedger ledger;
    GhostEdit edit{GhostDomain::Copper, live.sha256(), *w.replacement};
    GhostDiffPreview first(live, edit, p, turn(live), ledger);
    INFO(first.refusal());
    REQUIRE(first.can_accept());
    CHECK_FALSE(first.geometry().before.empty());
    CHECK_FALSE(first.geometry().after.empty());
    CHECK(first.reject(live, "Editor"));
    CHECK(live == before);
    GhostDiffPreview second(live, edit, p, turn(live), ledger);
    REQUIRE(second.accept(live, p, "Editor"));
    CHECK(live.pcb == *w.replacement);
    REQUIRE(second.undo(live, "Editor"));
    CHECK(live == before);

    namespace fs = std::filesystem;
    const auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-swap");
    const auto file = dir / "swap.kicad_pcb";
    std::ofstream(file, std::ios::binary) << doc.board;
    GuiDocument editor;
    editor.open(file);
    editor.apply_placement(read_kicad_pcb(*w.replacement), editor.revision());
    editor.undo();
    CHECK(editor.snapshot().design->board == doc.board);
    editor.redo();
    CHECK(editor.snapshot().design->board == *w.replacement);
    fs::remove_all(dir);
}
}  // namespace
