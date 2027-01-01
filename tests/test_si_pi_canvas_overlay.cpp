// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/si_pi_canvas_overlay.hpp"
#include "kr/kicad_pcb.hpp"
#include "tdr_fixture.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <bit>
#include <cmath>

namespace {
using namespace kr;
using namespace kr::si_canvas;
using Catch::Approx;

KiCadZone plane(const std::string& layer) {
    KiCadZone z;
    z.net_name = "GND";
    z.layers = {layer};
    z.outline_um = {{0,0}, {30000,0}, {30000,10000}, {0,10000}};
    auto& f = z.filled_polygons.emplace_back();
    f.layer = layer;
    f.pts_um = z.outline_um;
    return z;
}

struct Route {
    krtest::TdrFiles files;
    KiCadPcb pcb = read_kicad_pcb_file(files.board.string());
    TdrInspector view = inspect_tdr(pcb, files.request, files.paths);
    Overlay map;
    Route() {
        pcb.zones.push_back(plane("B.Cu"));
        auto& run = pcb.segments.emplace_back();
        run.layer = "F.Cu";
        run.net_name = "NOISE";
        run.uuid = "noise";
        run.start_um = {14000,5500};
        run.end_um = {7000,5500};
        run.width_um = 240;
    }
};

// Hash each value in wire order. Do not read structure padding.
std::uint64_t hash(const Overlay& overlay) {
    std::uint64_t h = 14695981039346656037ULL;
    auto add = [&](auto n) {
        for (auto b : std::bit_cast<std::array<unsigned char,sizeof(n)>>(n))
            h = (h ^ b) * 1099511628211ULL;
    };
    for (auto& s : overlay.strokes()) {
        add(s.trace);
        for (auto* v : {&s.begin, &s.end}) {
            add(v->um.x);
            add(v->um.y);
            add(v->echo_ps);
            for (int i = 0; i < 8; ++i) add(v->values.get(static_cast<Field>(i)));
            add(v->rgba);
        }
    }
    for (auto& t : overlay.legend().ticks) {
        add(t.value);
        add(t.color);
    }
    return h;
}

TEST_CASE_METHOD(Route, "885 selected route preserves electrical timing, a TDR slot and a 3 nm board void", "[885]") {
    REQUIRE(view.traces.size() == 1);
    const auto& t = view.traces.front();
    CHECK(t.from.x_mm == 5);
    CHECK(t.to.x_mm == 25);
    auto& zone = pcb.zones.front();
    zone.cutouts_um = {{{8000,4500},{8000.003,4500},{8000.003,5500},{8000,5500}}};
    REQUIRE(map.refresh({1,1,1}, pcb, view));
    const auto& all = map.strokes();
    auto gap = std::find_if(all.begin(), all.end(), [](const auto& s) { return s.gap(); });
    REQUIRE(gap != all.end());
    REQUIRE(gap != all.begin());
    CHECK(gap->begin.um.x == Approx(8000));
    CHECK(gap->end.um.x == Approx(8000.003));
    CHECK_FALSE((gap - 1)->gap());
    CHECK_FALSE((gap + 1)->gap());
    CHECK(gap->begin.values.z0_deviation > (gap - 1)->end.values.z0_deviation);
    CHECK(gap->begin.values.zdiff_deviation > (gap - 1)->end.values.zdiff_deviation);
    const auto id = static_cast<std::size_t>(gap - all.begin());
    const auto click = map.pick(id, {8000.001, 5020});
    const auto back = map.at_echo(click.echo_ps);
    REQUIRE(back);
    CHECK(back->stroke == id);
    CHECK(back->point.object_uuid == "track");
    CHECK(back->point.layer == "F.Cu");
    CHECK(back->point.x_mm == Approx(8.000001));
    CHECK(back->point.y_mm == 5);
    CHECK(back->echo_ps == click.echo_ps);
    CHECK(back->region.box_um->x0 == Approx(7000.001));
    CHECK(back->region.box_um->y1 == 6000);
    CHECK(map.at_echo(gap->begin.echo_ps)->stroke == id);
    CHECK(map.at_echo(gap->end.echo_ps)->stroke == id);
    CHECK_FALSE(map.at_echo(-1));
    CHECK_FALSE(map.at_echo(t.end_ps + .1));
    for (const auto& s : all) {
        const auto hit = map.pick(&s - all.data(), (s.begin.um + s.end.um) * .5);
        REQUIRE(map.at_echo(hit.echo_ps)->stroke == hit.stroke);
        for (const auto& endpoint : {s.begin.um, s.end.um}) {
            const auto edge = map.pick(hit.stroke, endpoint);
            REQUIRE(map.at_echo(edge.echo_ps)->stroke == hit.stroke);
        }
        if (hit.point.x_mm > 14.75 && hit.point.x_mm < 15.25) CHECK(s.gap());
    }
    const auto& sample = view.profile.samples.at(80);
    CHECK(map.at_echo(sample.time_ps)->point.x_mm == Approx(sample.location->point.x_mm));
    auto& fill = zone.filled_polygons.front();
    fill.pts_um[1].x = fill.pts_um[2].x = 18000;
    REQUIRE(map.refresh({1,1,2}, pcb, view));
    CHECK(map.strokes().back().gap());
    CHECK_FALSE(map.refresh({1,1,2}, pcb, view));
    fill.is_island = true;
    REQUIRE(map.refresh({1,1,3}, pcb, view));
    for (const auto& s : map.strokes()) CHECK(s.gap());
    view.traces.front().to.x_mm = 18;
    REQUIRE(map.refresh({1,2,3}, pcb, view));
    CHECK(map.strokes().back().end.um.x == Approx(18000));
    view.traces.clear();
    CHECK_THROWS(map.refresh({2,2,3}, pcb, view));
    CHECK_FALSE(map.revision());
    CHECK(map.strokes().empty());
}

TEST_CASE_METHOD(Route, "885 peak coupling, copper loss, accessible legends and repeat hashes", "[885]") {
    REQUIRE(map.refresh({1,1,1}, pcb, view));
    const auto& all = map.strokes();
    const auto& peak = all[map.at_echo(view.traces[0].end_ps / 4)->stroke].begin.values;
    const double u = (360. + 35) / 200;
    const double er = 2.6 + 1.6 / std::sqrt(1 + 12 / u);
    CHECK(peak.next_mv == Approx(250 / std::exp(1.)));
    CHECK(peak.fext_mv == Approx(500 / std::exp(1.) * (1 - er / 4.2)));
    CHECK(peak.next_db == Approx(20 * std::log10(peak.next_mv / 1000)));
    CHECK(peak.fext_db == Approx(20 * std::log10(peak.fext_mv / 1000)));
    CHECK(all.front().begin.values.next_mv == 0);
    CHECK(all.back().begin.values.fext_mv == 0);
    CHECK(all.back().end.values.drop_mv == Approx(20 * 17240. / (360 * 35)));
    CHECK(map.legend().unit == "ohm");
    CHECK(map.legend().gap_marker == Rgba{213,94,0,255});
    map.recolor(Field::DropMv, Palette::Cividis);
    CHECK(all.front().begin.rgba == Rgba{0,34,78,255});
    CHECK(all.back().end.rgba == Rgba{254,232,56,255});
    CHECK(map.legend().unit == "mV");
    const auto expected = hash(map);
    for (auto workers : {1,4,4}) {
        Overlay repeat;
        repeat.refresh({1,1,1}, pcb, view, {}, workers);
        repeat.recolor(Field::DropMv, Palette::Cividis);
        CHECK(repeat.legend() == map.legend());
        CHECK(hash(repeat) == expected);
    }
    map.recolor(Field::NextDb, Palette::Viridis);
    CHECK(map.legend().unit == "dB");
    map.recolor(Field::ReturnPath, Palette::OkabeItoDiverging);
    CHECK(map.legend().unit == "ratio");
    CHECK(map.legend().ticks.front().value == 0);
    CHECK(map.legend().ticks.back().value > 0);
}

TEST_CASE_METHOD(Route, "885 a via separates two echo intervals and each stripline reference matters", "[885]") {
    auto& stack = pcb.stackup;
    for (const auto& name : {"In2.Cu","In3.Cu"}) {
        auto c = stack.copper_layers.back();
        c.canonical_name = name;
        c.stackup_index += 2;
        stack.copper_layers.push_back(c);
        auto d = stack.dielectrics.back();
        d.stackup_index += 2;
        stack.dielectrics.push_back(d);
    }
    pcb.zones.push_back(plane("In3.Cu"));
    view.differential = true;
    view.reference_ohm = 100;
    view.traces = {{{5,5,"F.Cu","a"}, {10,5,"F.Cu","a"}, 360, 120, 0, 50},
                   {{10,5,"F.Cu","b"}, {11,5,"F.Cu","b"}, 120, 120, 50, 60},
                   {{11,5,"In2.Cu","c"}, {16,5,"In2.Cu","c"}, 120, 120, 70, 130}};
    REQUIRE(map.refresh({1,1,1}, pcb, view));
    auto vertex = [&](double time) { return map.strokes().at(map.at_echo(time)->stroke).begin; };
    CHECK(vertex(51).values.z0_deviation > vertex(10).values.z0_deviation);
    CHECK(vertex(51).rgba != vertex(71).rgba);
    CHECK_FALSE(map.at_echo(65));
    CHECK(map.at_echo(70)->point.layer == "In2.Cu");
    CHECK(map.at_echo(100)->point.object_uuid == "c");
    CHECK(map.at_echo(100)->point.x_mm == 13.5);
    CHECK(vertex(70).values.severity == 0);
    pcb.zones.pop_back();
    REQUIRE(map.refresh({1,1,2}, pcb, view));
    CHECK(vertex(70).values.severity > 0);
    CHECK(vertex(50).values.severity == 0);
    view.traces.back().begin_ps = 51;
    CHECK_THROWS(map.refresh({2,1,2}, pcb, view));
    view.traces.back().begin_ps = 70;
    stack.dielectrics.pop_back();
    CHECK_THROWS(map.refresh({2,1,2}, pcb, view));
    CHECK_THROWS(map.refresh({2,1,2}, pcb, view, {""}));
    stack.dielectrics.front().epsilon_r.reset();
    CHECK_THROWS(map.refresh({2,1,2}, pcb, view));
    CHECK_FALSE(map.revision());
}
} // namespace
