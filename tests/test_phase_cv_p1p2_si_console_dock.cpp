// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cad_console_strokes.hpp"
#include "kr/context_properties_dock.hpp"
#include "kr/si_canvas_heatmaps.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
namespace si = kr::si_canvas;
namespace cad = kr::cad;
namespace dock = kr::inspector;
constexpr auto nan_value = std::numeric_limits<double>::quiet_NaN();

std::vector<si::Span> route() {
    si::Span trace{{0, 0, 0}, {4'000'000, 0, 0}};
    trace.current_a = 1;
    si::Span neck{trace.to, {5'000'000, 0, 0}};
    neck.width_um = 75;
    neck.current_a = 1;
    si::Span arc{neck.to, {6'000'000, 1'000'000, 0}, si::Center{5'000'000, 1'000'000}};
    si::Span via{arc.to, {6'000'000, 1'000'000, 1, 800'000}};
    via.current_a = 2;
    si::Span strip{via.to, {6'000'000, 4'000'000, 1, 800'000}};
    strip.stripline = true;
    strip.solved_drop_mv = -3;
    return {trace, neck, arc, via, strip};
}

auto bits(const si::Segment& s) {
    std::vector<std::uint64_t> result;
    for (const auto* v : {&s.begin, &s.end}) {
        for (double d : {v->cursor.mm, v->cursor.ps})
            result.push_back(std::bit_cast<std::uint64_t>(d));
        for (auto f : {si::Field::Z0Deviation, si::Field::ZdiffDeviation, si::Field::NextMv, si::Field::FextMv,
                       si::Field::NextDb, si::Field::FextDb, si::Field::DropMv, si::Field::ReturnPath})
            result.push_back(std::bit_cast<std::uint64_t>(v->values.get(f)));
    }
    return result;
}

TEST_CASE("885: physical cuts, signed loss and deterministic vertex attributes") {
    using namespace si;
    auto spans = route();
    std::vector<Void> slots{{0, 1'000'010, -50, 1'000'013, 50, 300},
                            {1, 5'900'000, 2'400'000, 6'100'000, 2'600'000, 250}};
    std::vector<Aggressor> aggressors{{{{3'000'000, 200'000, 0}, {1'500'000, 200'000, 0}}},
                                      {{{6'200'000, 1'000'000, 1, 800'000}, {6'200'000, 3'000'000, 1, 800'000}}},
                                      {{{6'200'000, 1'000'000, 0}, {6'200'000, 1'000'000, 1, 800'000}}},
                                      {{{0, 0, 0}, {1'000'000, 1'000'000, 0}}}};
    Options opts;
    opts.step_mm = 0.4;
    Heatmap map(spans, slots, aggressors, opts, 1), parallel(spans, slots, aggressors, opts, 4);
    REQUIRE(map.segments() == parallel.segments());
    REQUIRE(map.legend() == parallel.legend());
    REQUIRE(map.segments().size() > 20);
    for (std::size_t i = 0; i < map.segments().size(); ++i) {
        const auto& s = map.segments()[i];
        CHECK(bits(s) == bits(parallel.segments()[i]));
        if (i) {
            const auto& prev = map.segments()[i - 1].end;
            CHECK(prev.cursor.board == s.begin.cursor.board);
            CHECK(prev.cursor.mm == s.begin.cursor.mm);
            CHECK(prev.cursor.ps == s.begin.cursor.ps);
            CHECK(prev.values.drop_mv == s.begin.values.drop_mv);
        }
        CHECK(map.at_ps(s.end.cursor.ps)->board == s.end.cursor.board);
        CHECK(map.at_mm(s.end.cursor.mm)->board == s.end.cursor.board);
        if (s.begin.cursor.span == 0) {
            const bool overlap = s.begin.cursor.mm >= 1.5 && s.end.cursor.mm <= 3;
            CHECK((s.begin.values.next_mv > 0) == overlap);
            CHECK((s.begin.values.fext_mv > 0) == overlap);
            CHECK(std::abs(s.end.values.drop_mv - s.end.cursor.mm * 17240 / (150 * 35)) < 1e-10);
        }
    }
    const auto& all = map.segments();
    auto slot = std::find_if(all.begin(), all.end(), [](const auto& s) { return s.begin.values.severity > 0; });
    REQUIRE(slot != all.end());
    CHECK(slot->begin.cursor.board.x_nm == 1'000'010);
    CHECK(slot->end.cursor.board.x_nm == 1'000'013);
    CHECK(slot->begin.values.z0_deviation > all.front().begin.values.z0_deviation);
    CHECK(slot->begin.values.zdiff_deviation > all.front().begin.values.zdiff_deviation);
    CHECK((slot + 1)->begin.values.severity == 0);
    auto first = [&](std::size_t index) {
        auto it =
            std::find_if(all.begin(), all.end(), [&](const auto& s) { return s.begin.cursor.span == index; });
        REQUIRE(it != all.end());
        return it->begin.values;
    };
    CHECK(first(1).z0_deviation > first(0).z0_deviation);
    CHECK(first(3).next_mv > 0);
    CHECK(first(4).fext_mv == 0);
    CHECK(first(4).next_mv > 0);
    CHECK(first(4).drop_mv > first(3).drop_mv);
    CHECK(std::abs(all.back().end.values.drop_mv - first(4).drop_mv + 3) < 1e-10);
    map.recolor(Field::ReturnPath, Palette::OkabeItoDiverging);
    CHECK(map.legend().front().value == 0);
    CHECK(map.legend().back().value == slot->begin.values.severity);
    CHECK(slot->begin.color == map.legend().back().color);
    map.recolor(Field::DropMv, Palette::Cividis, {{0, 20}});
    CHECK(map.legend().front() == Tick{0, {0, 34, 78}});
    CHECK(map.legend().back() == Tick{20, {254, 232, 56}});
    CHECK(map.legend()[2].value == 10);
    CHECK(all.front().begin.color != all.front().end.color);
    CHECK_THROWS_AS(map.recolor(Field::DropMv, Palette::Viridis, {{3, 2}}), std::invalid_argument);
    CHECK_THROWS_AS(first(0).get(static_cast<Field>(42)), std::invalid_argument);
}

TEST_CASE("885: analytic arc clipping and round-trip board, EM and TDR cursors") {
    using namespace si;
    auto spans = route();
    std::vector<Void> slots{{0, 5'600'000, 0, 5'900'000, 400'000, 300}};
    Span outer{{6'200'000, 1'000'000, 0}, {5'000'000, -200'000, 0}, Center{5'000'000, 1'000'000, true}};
    Heatmap map(spans, slots, {{outer}});
    auto arc = map.pick(5'600'000, 200'000, 0);
    REQUIRE(arc);
    CHECK(arc->board == Point{5'600'000, 200'000, 0});
    CHECK(std::abs(arc->mm - 5 - std::asin(0.6)) < 1e-12);
    CHECK(map.at_ps(arc->ps)->board == arc->board);
    CHECK(map.at_mm(arc->mm)->board == arc->board);
    auto click = map.pick(2'123'456, 100, 0);
    REQUIRE(click);
    CHECK(click->board == Point{2'123'456, 0, 0});
    CHECK(map.at_ps(click->ps)->board == click->board);
    CHECK(map.pick(6'000'000, 1'000'000, 1)->board == spans[3].to);
    CHECK(map.pick(6'000'000, 1'000'000, 0)->board == spans[3].from);
    Point middle{6'000'000, 1'000'000, 0, 321'654};
    auto em = map.pick_3d(middle);
    REQUIRE(em);
    CHECK(em->board == middle);
    CHECK(map.at_ps(em->ps)->board == middle);
    CHECK(std::abs(em->mm - 5 - std::numbers::pi / 2 - 0.321654) < 1e-12);
    CHECK_FALSE(map.pick(0, 0, 7));
    CHECK_FALSE(map.at_ps(-1));
    CHECK_FALSE(map.at_mm(nan_value));
    CHECK_FALSE(map.at_mm(100));
    CHECK(map.at_mm(0)->board == spans[0].from);
    std::vector<Point> edges;
    for (const auto& s : map.segments()) {
        if (s.begin.values.severity > 0) {
            edges.push_back(s.begin.cursor.board);
            edges.push_back(s.end.cursor.board);
            CHECK(s.begin.values.next_mv > 0);
        }
    }
    REQUIRE_FALSE(edges.empty());
    CHECK(edges.front() == arc->board);
    CHECK(edges.back() == Point{5'800'000, 400'000, 0});
    Heatmap reverse({outer}, {}, {{spans[2]}});
    CHECK(reverse.segments().front().begin.values.next_mv > 0);
    CHECK(reverse.pick(7'000'000, 3'000'000, 0)->board == outer.from);
    Span circle{{1'000'000, 0, 0}, {1'000'000, 0, 0}, Center{0, 0}};
    Heatmap ring({circle}, {{0, -500'000, -1'100'000, 500'000, -900'000, 400}});
    CHECK(std::abs(ring.segments().back().end.cursor.mm - 2 * std::numbers::pi) < 1e-12);
    CHECK(ring.pick(0, -1'000'000, 0)->board == Point{0, -1'000'000, 0});
}

TEST_CASE("885: oblique plane splits and display-independent electrical totals") {
    using namespace si;
    auto spans = route();
    Void diagonal{0, {{500'000, -500'000}, {500'010, -500'000}, {1'500'010, 500'000}, {1'500'000, 500'000}}, 250};
    Options opts;
    opts.step_mm = 10;
    Heatmap coarse(spans, {diagonal}, {}, opts);
    opts.step_mm = 0.025;
    Heatmap fine(spans, {diagonal}, {}, opts, 4);
    CHECK(coarse.segments().back().end == fine.segments().back().end);
    REQUIRE(coarse.segments().size() > 2);
    auto cut = coarse.segments()[1];
    CHECK(cut.begin.cursor.board.x_nm == 1'000'000);
    CHECK(cut.end.cursor.board.x_nm == 1'000'010);
    CHECK(cut.begin.values.severity == 0.6);
    CHECK(coarse.segments()[2].begin.values.severity == 0);
    for (const auto& s : fine.segments()) {
        const auto& p = s.begin.cursor;
        CHECK(fine.at_ps(p.ps)->board == p.board);
        CHECK(fine.at_mm(p.mm)->board == p.board);
    }
    CHECK_THROWS_AS(Heatmap(spans, {{0, {{0, 0}, {0, 1}}, 250}}), std::invalid_argument);
    CHECK_THROWS_AS(Heatmap(spans, {{0, 0, 0, 0, 1, 250}}), std::invalid_argument);
    CHECK_THROWS_AS(Heatmap(spans, {}, {}, opts, 0), std::invalid_argument);
    // A run exactly on the exposed edge is discontinuous over the closed interval.
    Heatmap edge({spans.front()}, {{0, 100, 0, 110, 25, 200}}, {}, opts);
    const auto& overlap = edge.segments()[1];
    CHECK(overlap.begin.cursor.board.x_nm == 100);
    CHECK(overlap.end.cursor.board.x_nm == 110);
    CHECK(overlap.begin.values.severity == 0.5);
    opts.step_mm = 1e-9;
    CHECK_THROWS_AS(Heatmap(spans, {}, {}, opts), std::invalid_argument);
}

TEST_CASE("885: electrical sensitivity and invalid geometry") {
    using namespace si;
    Span victim = route().front();
    auto measure = [&](Nm gap, Nm length, double edge, double height) {
        victim.height_um = height;
        Span run{{0, 150'000 + gap, 0}, {length, 150'000 + gap, 0}};
        Heatmap m({victim}, {}, {{run, edge, 1200}});
        CHECK(m.legend().front().value == m.legend().back().value);
        return m.segments().front().begin.values;
    };
    auto base = measure(50'000, 1'000'000, 100, 100);
    CHECK(base.next_mv > base.fext_mv);
    CHECK(std::abs(base.next_db - 20 * std::log10(base.next_mv / 1200)) < 1e-10);
    CHECK(std::abs(base.fext_db - 20 * std::log10(base.fext_mv / 1200)) < 1e-10);
    CHECK(base.next_mv > measure(60'000, 1'000'000, 100, 100).next_mv);
    CHECK(base.next_mv < measure(50'000, 2'000'000, 100, 100).next_mv);
    CHECK(base.fext_mv > measure(50'000, 1'000'000, 200, 100).fext_mv);
    CHECK(base.next_mv < measure(50'000, 1'000'000, 100, 150).next_mv);
    CHECK_THROWS_AS(Heatmap({}), std::invalid_argument);
    CHECK_THROWS_AS(Heatmap({victim, victim}), std::invalid_argument);
    CHECK_THROWS_AS(Heatmap({victim}, {}, {{victim, 0}}), std::invalid_argument);
    CHECK_THROWS_AS(Heatmap({victim}, {{0, 0, -10, 10, 10, 50}}), std::invalid_argument);
    victim.er = nan_value;
    CHECK_THROWS_AS(Heatmap({victim}), std::invalid_argument);
}

TEST_CASE("888: strict decimal distances and Cartesian and polar commands") {
    using namespace cad;
    Console c;
    REQUIRE(c.execute("x 2.5mm -1.25"));
    REQUIRE(c.execute("y +250um; ix -10mil; iy .01; ix 1 5mil"));
    CHECK(c.cursor() == ConsolePoint{3'246'000, 387'000});
    REQUIRE(c.execute("x -1; iangle 90 2mm; iangle -180 10mil"));
    CHECK(c.cursor() == ConsolePoint{-1'254'000, 2'387'000});
    auto picked = c.execute("pick +.001mm -0.0005um");
    REQUIRE(picked);
    CHECK(picked.events == std::vector<Event>{{Action::Pick, {1000, -1}}});
    CHECK(distance_nm("0.5mil") == 12700);
    CHECK(distance_nm("0.000000500mm") == 1);
    CHECK_FALSE(distance_nm("1000000000.01mm"));
    CHECK_THROWS_AS(Console({INT64_MAX, 0}), std::invalid_argument);
    for (auto bad : {"x 4x#",       "x +",        "x -.",           "x 1.",
                     "x 1.2.3",     "x nan",      "y INF",          "x 1e2",
                     "y --1",       "x 0x10",     "x 0.0000000001", "ix 9999999999999999999999999999",
                     "x 1 mm",      "y 4 5",      "iy 1 2",         "ix 1 2z",
                     "ix",          "iangle 45",  "iangle 2mm 1",   "pick 5",
                     "pick 1 2 z",  "pick 1 4x#", "x 1;iy 2;bad",   "x 1;",
                     "Cancel args", "",           "ix 1000000000mm"}) {
        CAPTURE(bad);
        auto result = c.execute(bad);
        CHECK_FALSE(result);
        CHECK(result.events.empty());
        CHECK(c.cursor() == ConsolePoint{1000, -1});
    }
}

TEST_CASE("888: atomic alias expansion, diagnostics, conflict and absolute replay") {
    using namespace cad;
    Console c;
    REQUIRE(c.execute("alias step ix 1mil 2um; AddVia"));
    REQUIRE(c.execute("alias twice step;step;FlipLayer"));
    REQUIRE(c.execute("funckey K twice;ZoomFit;Undo;Cancel;ZoomIn"));
    CHECK_FALSE(c.execute("funckey XX step"));
    CHECK_FALSE(c.execute("alias fail x 4x#"));
    CHECK_FALSE(c.execute("alias fail x 1;"));
    CHECK_FALSE(c.execute("funckey + pick 1"));
    REQUIRE(c.execute("funckey + ZoomIn"));
    CHECK(c.key('+').events == std::vector<Event>{{Action::ZoomIn, {}}});
    CHECK_FALSE(c.execute("funckey K Undo"));
    CHECK_FALSE(c.execute("alias step Cancel"));
    CHECK_FALSE(c.execute("alias x Undo"));
    CHECK_FALSE(c.execute("alias AddVia Cancel"));
    CHECK_FALSE(c.execute("alias a! Undo"));
    CHECK_FALSE(c.execute("alias empty   "));
    CHECK_FALSE(c.key('z'));
    REQUIRE(c.execute("alias a ix 10;b"));
    REQUIRE(c.execute("alias b a"));
    c.start_recording();
    CHECK(c.execute("a").error.find("cycle") != std::string::npos);
    CHECK(c.cursor() == ConsolePoint{});
    auto key = c.key('K');
    REQUIRE(key);
    REQUIRE(key.events.size() == 9);
    CHECK(key.events[1] == Event{Action::AddVia, {25400, 2000}});
    CHECK(key.events[4] == Event{Action::FlipLayer, {50800, 4000}});
    auto tape = c.stop_recording();
    CHECK(tape == key.events);
    Console other({1, 2});
    CHECK(other.replay(tape).events == key.events);
    CHECK(other.cursor() == c.cursor());
    tape.back().position.x_nm = INT64_MAX;
    CHECK_FALSE(other.replay(tape));
    CHECK(other.cursor() == c.cursor());
    for (int i = 0; i < 35; ++i)
        REQUIRE(c.execute("alias deep" + std::to_string(i) + " deep" + std::to_string(i + 1)));
    CHECK(c.execute("deep0").error.find("limit") != std::string::npos);
}

TEST_CASE("888: only armed, fast and sufficiently large gestures match") {
    using namespace cad;
    std::vector<Stroke> patterns{{Action::Cancel, {}},
                                 {Action::ZoomFit, {{0, 0}, {1, 0}, {1, 1}}},
                                 {Action::ZoomIn, {{0, 0}, {0, -1}}},
                                 {Action::Undo, {{0, 0}, {-1, 0}}},
                                 {Action::AddVia, {{0, 0}, {1, 1}}},
                                 {Action::FlipLayer, {{0, 0}, {0, 1}}}};
    constexpr auto armed = Capture::GestureButton;
    for (auto scale : {30., 100., 400.}) {
        std::vector<Sample> draw{{{10, 5}, 0}, {{11, 5}, 2}, {{10 + scale, 5}, 20}, {{10 + scale, 5 + scale}, 90}};
        CHECK(recognize(draw, armed, patterns) == Action::ZoomFit);
        CHECK_FALSE(recognize(draw, Capture::OrdinaryDrag, patterns));
        draw.back().time_ms = 20000;
        CHECK_FALSE(recognize(draw, armed, patterns));
        draw.back().time_ms = 10;
        CHECK_FALSE(recognize(draw, armed, patterns));
    }
    auto match = [&](double x, double y, std::uint64_t ms = 80) {
        std::vector<Sample> trace{{{0, 0}, 0}, {{x, y}, ms}};
        return recognize(trace, armed, patterns);
    };
    CHECK(match(-80, 1) == Action::Undo);
    CHECK(match(80, 80) == Action::AddVia);
    CHECK(match(0, 70) == Action::FlipLayer);
    CHECK(match(0, -70) == Action::ZoomIn);
    CHECK_FALSE(match(0, -70, 0));
    CHECK_FALSE(match(0, 3, 1));
    CHECK_FALSE(match(0, nan_value));
    CHECK_FALSE(match(100, 0));
    patterns.push_back({Action::Cancel, {{0, 0}, {-1, 0}}});
    CHECK_FALSE(match(-60, 0));
    CHECK_FALSE(recognize({}, armed, patterns));
}

dock::Row row(const dock::Dock& inspector, dock::Field field) {
    auto rows = inspector.rows();
    auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.field == field; });
    REQUIRE(it != rows.end());
    return *it;
}

TEST_CASE("889: persistent pre-click defaults follow tool focus and history") {
    using namespace dock;
    using enum Field;
    Model m;
    m.state.visible = false;
    m.state.width_px = 404;
    Dock view(m);
    CHECK(view.rows().empty());
    CHECK_FALSE(view.undo());
    CHECK_FALSE(view.redo());
    m.active = Tool::Differential;
    REQUIRE(view.rows().size() == 7);
    const auto initial = m.state;
    for (auto bad : {"0mm", "-1mil", "0.00001um", "10", "4x#", "1mm ", "1.0mmum", "NaNmm", "1 mm", "mm"}) {
        CHECK_FALSE(view.edit(Width, bad));
    }
    CHECK_FALSE(view.edit(Layer, ""));
    CHECK_FALSE(view.edit(Layer, "<Mixed>"));
    CHECK_FALSE(view.edit(Layer, " Top"));
    CHECK_FALSE(view.edit(ViaStructure, "a\tb"));
    CHECK_FALSE(view.edit(Angle, "60"));
    CHECK_FALSE(view.edit(Locked, "yes"));
    CHECK_FALSE(view.edit(Width, "200um"));
    CHECK_FALSE(view.edit(NetClass, "signals"));
    CHECK(m.revision == 0);
    REQUIRE(view.edit(Layer, "Inner1"));
    REQUIRE(view.edit(Width, "8mil"));
    REQUIRE(view.edit(Gap, "180um"));
    REQUIRE(view.edit(ViaStructure, "blind"));
    REQUIRE(view.edit(Angle, "free"));
    REQUIRE(view.edit(Grid, "0.05mm"));
    REQUIRE(view.edit(Locked, "true"));
    CHECK(m.revision == 7);
    CHECK(row(view, Locked).shared == "true");
    m.active = Tool::PlaceVia;
    CHECK(row(view, ViaStructure).shared == "through");
    REQUIRE(view.undo());
    m.active = Tool::Differential;
    CHECK(row(view, Locked).shared == "false");
    REQUIRE(view.redo());
    Model reopened;
    reopened.state = m.state;
    reopened.active = Tool::Differential;
    CHECK(row(Dock(reopened), Width).shared == "8mil");
    CHECK_FALSE(reopened.state.visible);
    CHECK(reopened.state.width_px == 404);
    for (int i = 0; i < 7; ++i)
        REQUIRE(view.undo());
    CHECK(m.state == initial);
    REQUIRE(view.edit(Angle, "90"));
    CHECK_FALSE(view.redo());
}

TEST_CASE("889: heterogeneous edits touch a single eligible property and restore exact bytes") {
    using namespace dock;
    using enum Field;
    Model m;
    m.objects = {
        {"f", {Kind::Footprint, {{Layer, "Top"}, {Locked, "true"}, {Angle, "90"}}}},
        {"t", {Kind::Track, {{Layer, "Bottom"}, {Width, "0.200000mm"}, {NetClass, "Power"}, {Locked, "false"}}}},
        {"v", {Kind::Via, {{Layer, "Top"}, {ViaStructure, "blind"}, {Drill, "10mil"}, {NetClass, "Data"}}}},
        {"p", {Kind::Pad, {{Layer, "Top"}, {Drill, "254um"}, {NetClass, "Data"}, {Clearance, "0.10mm"}}}},
        {"z", {Kind::Zone, {{Layer, "Top"}, {Clearance, "110um"}, {NetClass, "Clock"}}}},
        {"s", {Kind::Text, {{Layer, "Bottom"}, {Text, "<Mixed>"}, {Width, "200um"}, {NetClass, "opaque"}}}}};
    auto original = m.objects;
    m.selection = {"t", "f", "p", "z", "v", "s", "t", "gone"};
    Dock d(m);
    CHECK(row(d, Layer).count == 6);
    CHECK_FALSE(d.edit(Angle, "free"));
    CHECK_FALSE(row(d, Layer).shared);
    CHECK(row(d, NetClass).count == 4);
    CHECK(row(d, NetClass).display() == "<Mixed>");
    CHECK(row(d, Text).shared == "<Mixed>");
    CHECK(row(d, Drill).shared == "254um");
    CHECK(row(d, Width).shared == "0.200000mm");
    CHECK_FALSE(row(d, Clearance).shared);
    REQUIRE(d.edit(NetClass, "Fast"));
    auto changed = original;
    for (auto key : {"p", "t", "v", "z"})
        changed.at(key).fields.at(NetClass) = "Fast";
    CHECK(m.objects == changed);
    CHECK(row(d, NetClass).shared == "Fast");
    REQUIRE(d.edit(Layer, "Top"));
    CHECK(row(d, Layer).shared == "Top");
    CHECK(m.objects.at("t").fields.at(Width) == "0.200000mm");
    m.selection = {"s"};
    REQUIRE(d.undo());
    CHECK(m.objects == changed);
    CHECK(row(d, Layer).shared == "Bottom");
    REQUIRE(d.undo());
    CHECK(m.objects == original);
    CHECK_FALSE(d.undo());
    REQUIRE(d.redo());
    CHECK(m.objects == changed);
    m.objects = original;
    ++m.revision;
    m.selection = {"p", "t"};
    CHECK_FALSE(row(d, NetClass).shared);
    CHECK_FALSE(d.redo());
    CHECK_FALSE(d.undo());
    CHECK(m.objects == original);
    REQUIRE(d.edit(Width, "125um"));
    CHECK(m.objects.at("s") == original.at("s"));
    REQUIRE(d.undo());
    CHECK(m.objects == original);
}

} // namespace
