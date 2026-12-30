// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dfa_4way_matrix.hpp"
#include "kr/dynamic_copper_healer.hpp"
#include "kr/live_dfx_engine.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>

namespace {
using namespace kr;

struct Timing {
    using Clock = std::chrono::steady_clock;
    std::vector<double> times;
    template <class Fn> void run(Fn fn) {
        auto start = Clock::now();
        fn();
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    void report(const char* label) {
        std::sort(times.begin(), times.end());
        std::cout << label << " n=" << times.size() << " ms median=" << times[times.size() / 2]
                  << " p95=" << times[(times.size() - 1) * 95 / 100] << " max=" << times.back() << '\n';
    }
};

KiCadZone plane(std::string id, double x = 0, double end = 16000) {
    KiCadZone z;
    z.uuid = id;
    z.net_name = id;
    z.layers = {"F.Cu", "B.Cu"};
    z.outline_um = {{x, 0}, {end, 0}, {end, 16000}, {x, 16000}};
    return z;
}

KiCadPad land(std::string net, Vec2 p) {
    KiCadPad pad;
    pad.net_name = net;
    pad.pad_shape = "rect";
    pad.position_um = p;
    pad.size_um = {800, 600};
    pad.copper_layers = {"F.Cu", "B.Cu"};
    return pad;
}

KiCadVia via(Vec2 p) {
    KiCadVia v;
    v.position_um = p;
    v.size_um = 420;
    v.drill_um = 200;
    v.span_layers = {"F.Cu", "B.Cu"};
    v.net_name = "signal";
    return v;
}

KiCadSegment line(Vec2 a, Vec2 b) {
    KiCadSegment s;
    s.net_name = "signal";
    s.layer = "F.Cu";
    s.start_um = a;
    s.end_um = b;
    s.width_um = 160;
    return s;
}

bool covered(const copper::Fill& fill, const KiCadZone& z, Vec2 p) {
    for (auto& poly : fill.for_zone(z))
        if (poly.layer == "F.Cu" && point_in_polygon(p, poly.pts_um)) return true;
    return false;
}

TEST_CASE("Dirty copper matches fresh split planes over fifty trace and via drags", "[cv][copper]") {
    KiCadPcb b;
    b.zones = {plane("left", 0, 15700), plane("right", 16300, 32000)};
    auto& fp = b.footprints.emplace_back();
    fp.pads = {land("left", {1500, 1400}), land("right", {30500, 1400})};
    for (int x = 0; x < 24; ++x)
        for (int y = 0; y < 11; ++y) {
            Vec2 at{700. + x * 1300, 3000. + y * 1200};
            b.vias.push_back(via(at));
            b.segments.push_back(line(at, at + Vec2{460., 210.}));
            if ((x + y) % 2) b.segments.back().layer = "B.Cu";
        }
    b.segments.push_back(line({2000, 2000}, {4500, 1900}));
    b.vias.push_back(via({4500, 1900}));
    copper::Healer one, four;
    auto initial = one.incremental_heal(b);
    REQUIRE(initial.islands == 4);
    REQUIRE(initial == four.incremental_heal(b, {}, 4));
    auto all = four.dirty_tiles().size();
    REQUIRE(all == 64);
    Timing timer;
    std::set<std::string> hashes;
    for (int i = 0; i < 50; ++i) {
        double x = 2500 + 510 * i;
        b.segments.back() = line({x, 1950}, {x + 2200, 1800. + (i % 7) * 52});
        // A sequence has two unsaved transactions. First drag the trace,
        // then translate the via to meet its endpoint on both layers.
        timer.run([&] { four.incremental_heal(b, {}, 4); });
        const auto& traceOnly = four.fill();
        REQUIRE(traceOnly == one.incremental_heal(b));
        REQUIRE(traceOnly == copper::full_refill(b));
        for (auto& tile : four.dirty_tiles()) REQUIRE(tile.layer == "F.Cu");
        b.vias.back().position_um = b.segments.back().end_um;
        timer.run([&] { four.incremental_heal(b, {}, 4); });
        const auto& incremental = one.incremental_heal(b);
        REQUIRE(four.dirty_tiles() == one.dirty_tiles());
        REQUIRE_FALSE(four.dirty_tiles().empty());
        REQUIRE(four.dirty_tiles().size() < all / 4);
        REQUIRE(four.fill() == incremental);
        auto fresh = copper::full_refill(b, {}, (i % 2) ? 1 : 4);
        REQUIRE(incremental.polygons == fresh.polygons);
        REQUIRE(incremental.islands == fresh.islands);
        REQUIRE(incremental.pruned == fresh.pruned);
        REQUIRE(incremental.sha256 == fresh.sha256);
        hashes.insert(fresh.sha256);
    }
    REQUIRE(hashes.size() == 50);
    for (auto& z : b.zones) {
        const auto merged = four.fill().for_zone(z);
        REQUIRE(merged.size() == 2);
        for (auto& poly : merged) REQUIRE(poly.pts_um.size() > 100);
    }
    timer.report("copper heal 4 workers");
    std::cout << "50/50 parity, final SHA-256 " << four.fill().sha256 << '\n';
}

TEST_CASE("Tile seams carry orphan removal across clean patches and history", "[cv][copper]") {
    KiCadPcb b;
    b.zones = {plane("g", -4000, 20000)};
    auto& z = b.zones.front();
    z.layers = {"F.Cu"};
    z.cutouts_um = {{{1000, 6000}, {3000, 6000}, {3000, 8000}, {1000, 8000}}};
    auto& fp = b.footprints.emplace_back();
    fp.pads = {land("g", {-2000, 2000})};
    copper::Healer h;
    REQUIRE_FALSE(h.undo());
    auto before = h.incremental_heal(b);
    REQUIRE(covered(before, z, {18000, 3000}));
    REQUIRE_FALSE(covered(before, z, {2000, 6500}));
    REQUIRE(h.incremental_heal(b) == before);
    REQUIRE(h.dirty_tiles().empty());
    b.segments.push_back(line({6000, -1000}, {6000, 18000}));
    auto after = h.incremental_heal(b, {}, 4);
    REQUIRE(h.dirty_tiles().size() == 4);
    REQUIRE(after.pruned == 1);
    REQUIRE_FALSE(covered(after, z, {18000, 3000}));
    REQUIRE(covered(after, z, {4000, 3300}));
    REQUIRE(h.undo());
    REQUIRE(h.fill() == before);
    REQUIRE_FALSE(h.undo());
    REQUIRE(h.redo());
    REQUIRE_FALSE(h.redo());
    REQUIRE(h.fill() == after);
    b.segments.clear();
    REQUIRE(h.incremental_heal(b) == before);
    b.zones.clear();
    REQUIRE(h.incremental_heal(b).polygons.empty());
    REQUIRE(h.dirty_tiles().size() == 24);
    REQUIRE_THROWS(copper::Healer(0));
    REQUIRE_THROWS(h.incremental_heal(b, {{"absent", {}}}));
}

TEST_CASE("Per-instance thermal and void edits, pad and arc motion", "[cv][copper]") {
    KiCadPcb b;
    b.zones = {plane("a"), plane("b", 18000, 30000)};
    auto& z = b.zones.front();
    auto& fp = b.footprints.emplace_back();
    fp.pads = {land("a", {2000, 2000}), land("b", {21000, 2000}), land("other", {8000, 3000})};
    fp.pads[0].zone_connect = 1;
    fp.pads[2].rotation_deg = 45;
    b.vias.push_back(via({5000, 2000}));
    copper::Healer h;
    auto normal = h.incremental_heal(b);
    REQUIRE(covered(normal, z, {2000, 2450}));
    REQUIRE_FALSE(covered(normal, z, {2300, 2450}));
    REQUIRE(covered(normal, z, {5500, 2000}));
    copper::Overrides rules;
    auto& rule = rules["a"];
    rule.spokes = 2;
    rule.spoke_width_nm = 100000;
    rule.clearance_nm = 400000;
    auto edited = h.incremental_heal(b, rules, 4);
    REQUIRE_FALSE(covered(edited, z, {2000, 2450}));
    REQUIRE(covered(edited, z, {2500, 2020}));
    REQUIRE_FALSE(covered(edited, z, {2500, 2100}));
    REQUIRE_FALSE(covered(edited, z, {5500, 2000}));
    for (auto& tile : h.dirty_tiles()) REQUIRE(tile.zone == "a");
    rule.mode = copper::Voiding::Solid;
    REQUIRE(covered(h.incremental_heal(b, rules), z, {2300, 2450}));
    rule.mode = copper::Voiding::Isolate;
    REQUIRE(h.incremental_heal(b, rules).islands == 2);
    rule.spokes = 80;
    REQUIRE_THROWS(h.incremental_heal(b, rules));
    REQUIRE(h.fill().islands == 2);
    b.arcs.emplace_back();
    auto& arc = b.arcs.front();
    static_cast<KiCadSegment&>(arc) = line({9500, 9000}, {10500, 9000});
    arc.mid_um = {10000, 9500};
    REQUIRE_FALSE(covered(h.incremental_heal(b), z, arc.mid_um));
    fp.pads[2].position_um = {5500, 3400};
    arc.mid_um.y = 8700;
    REQUIRE(h.incremental_heal(b, {}, 4) == copper::full_refill(b));
    for (auto& k : h.dirty_tiles()) REQUIRE(k.zone == "a");
}

TEST_CASE("Save a routed dynamic plane with its own healed fill", "[cv][copper]") {
    std::string text = "(kicad_pcb (version " + std::to_string(kMaxSupportedKiCadPcbVersion) + R"( )
 (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 18 14) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "test" (layer "F.Cu") (at 4 4)
   (property "Reference" "U1" (at 0 -1.5) (layer "F.SilkS"))
   (pad "1" smd rect (at 0 0) (size 1.6 1.6) (layers "F.Cu") (net "GND"))
   (pad "2" smd rect (at 2 5) (size 1.6 1.6) (layers "F.Cu") (net "S"))
   (pad "3" smd rect (at 9 5) (size 1.6 1.6) (layers "F.Cu") (net "S"))
   (pad "4" smd rect (at 10 0) (size 1.6 1.6) (layers "F.Cu") (net "GND")))
 (zone (net "GND") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000001")
   (hatch edge 0.5) (connect_pads (clearance 0.35)) (min_thickness 0.1)
   (fill yes (thermal_gap 0.4) (thermal_bridge_width 0.4))
   (polygon (pts (xy 1 1) (xy 17 1) (xy 17 13) (xy 1 13))))
))";
    auto b = read_kicad_pcb(text);
    copper::Healer h;
    auto prior = h.incremental_heal(b);
    KiCadEditSet route;
    auto track = line({6000, 9000}, {13000, 9000});
    track.net_name = "S";
    track.width_um = 300;
    route.add_segments.push_back(track);
    b = read_kicad_pcb(b.write_with_edits(route));
    auto& zone = b.zones.at(0);
    const auto& result = h.incremental_heal(b, {}, 4);
    REQUIRE(result.sha256 != prior.sha256);
    REQUIRE(result.islands == 1);
    REQUIRE_FALSE(covered(result, zone, {9000, 9000}));
    REQUIRE(covered(result, zone, {9000, 7500}));
    zone.filled_polygons = result.for_zone(zone);
    KiCadEditSet edit;
    edit.replace_top_level_raw.emplace_back(zone.top_level_index, format_kicad_zone(zone, 0, true));
    auto saved = b.write_with_edits(edit);
    REQUIRE(read_kicad_pcb(saved).zones.at(0).filled_polygons.size() == zone.filled_polygons.size());
    if (auto path = std::getenv("KR_HEALED_BOARD")) {
        std::ofstream file(path, std::ios::binary);
        file << saved;
        file.close();
        REQUIRE(file.good());
    }
}

TEST_CASE("Symmetric editable package rules survive both interchange formats", "[cv][dfa]") {
    using namespace dfa;
    FourWayMatrix m;
    REQUIRE(height_tier(1000) == Tier::Low);
    REQUIRE(height_tier(1000.01) == Tier::Standard);
    REQUIRE(height_tier(4000) == Tier::Standard);
    REQUIRE(height_tier(4001) == Tier::Tall);
    REQUIRE_THROWS(height_tier(-1));
    for (std::string name :
         {"0402", "0603", "QFN", "BGA", "Connector", "Electrolytic", "new,\"custom\"\\class"}) {
        for (auto tier : {Tier::Low, Tier::Standard, Tier::Tall}) {
            m.set({name, tier}, {"QFN", Tier::Standard}, {200, 300, 400, 500 + int(tier) * 250});
        }
    }
    m.set({"QFN", Tier::Standard}, {"0402", Tier::Low}, {110, 130, 175, 250});
    REQUIRE(m.get({"0402", Tier::Low}, {"QFN", Tier::Standard})[0] == 110);
    REQUIRE(m.get({"QFN", Tier::Standard}, {"Electrolytic", Tier::Tall})[3] == 1000);
    REQUIRE(FourWayMatrix::from_csv(m.csv()).json() == m.json());
    REQUIRE(FourWayMatrix::from_json(m.json()).csv() == m.csv());
    REQUIRE_THROWS(m.get({"absent"}, {"absent"}));
    REQUIRE_THROWS(m.set({"a"}, {"b"}, {10, 20, -1, 30}));
    REQUIRE_THROWS(FourWayMatrix::from_csv(m.csv() + "\"broken"));
    REQUIRE_THROWS(FourWayMatrix::from_csv(m.csv() + "a,"));
    REQUIRE_THROWS(FourWayMatrix::from_json("[[\"a\",3,\"b\",1,1,2,3,4]]"));
    REQUIRE_THROWS(FourWayMatrix::from_json("[[\"a\",1,\"b\",1,1,2,3,4],[\"b\",1,\"a\",1,1,2,3,4]]"));
}

TEST_CASE("Local end, side and lead labels rotate with their actual edge", "[cv][dfa]") {
    using namespace dfa;
    FourWayMatrix m;
    m.set({"a"}, {"b", Tier::Tall}, {100, 200, 300, 400});
    for (double deg : {0., 45., 90., 180., 270.}) {
        Package a{"A", "a", {0, 0}, {1000, 500}, deg, 1000};
        Package b{"B", "b", rotate({1250, 0}, deg), {1000, 500}, deg, 5000};
        auto get = [&]() { return drag_halos(m, b, {a}).at(0); };
        auto end = get();
        REQUIRE(end.contact == Contact::EndToEnd);
        REQUIRE(end.edge_a == 1);
        REQUIRE(end.edge_b == 3);
        REQUIRE(end.signal == Signal::Red);
        REQUIRE(std::abs(end.gap_um - 250) < kZeroGap);
        REQUIRE(end.limit_ring.r == 300);
        REQUIRE(end.warning_ring.r == 350);
        REQUIRE(end.halo(true, true)[1].r == 350);
        REQUIRE(point_in_shape(end.a, end.halo(false, false)[3]));
        REQUIRE(point_in_shape(end.a, end.limit_ring));
        b.center = rotate({0, 620}, deg);
        REQUIRE(get().contact == Contact::SideToSide);
        REQUIRE(get().signal == Signal::Amber);
        b.rotation_deg = deg + 90;
        b.center = rotate({0, 1050}, deg);
        REQUIRE(get().contact == Contact::SideToEnd);
        REQUIRE(get().signal == Signal::Clear);
        a.pins[2] = true;
        REQUIRE(get().contact == Contact::PinToBody);
        REQUIRE(get().signal == Signal::Red);
        b.center = {0, 0};
        REQUIRE(get().gap_um == 0);
        b.size = {20, 30};
        REQUIRE(get().gap_um == 0);
        b.face = Face::Back;
        REQUIRE(drag_halos(m, b, {a}).empty());
    }
}

TEST_CASE("Drag overlays match every relevant batch decision", "[cv][dfa]") {
    using namespace dfa;
    FourWayMatrix m;
    m.set({"0603"}, {"0603"}, {180, 220, 260, 300});
    std::vector<Package> scene;
    for (int i = 0; i < 64; ++i)
        scene.push_back(
            {std::to_string(i), "0603", {(i % 8) * 1800., (i / 8) * 1000.}, {1400, 650}, (i % 8) * 45., 850});
    scene.push_back({"drag", "0603", {}, {1400, 650}, 0, 800});
    Timing timer;
    int red = 0, amber = 0;
    for (int i = 0; i < 50; ++i) {
        auto& part = scene.back();
        part.center = {230. * i, 140. * i + 250};
        part.rotation_deg = 45. * (i % 8);
        std::vector<Approach> live;
        timer.run([&] { live = drag_halos(m, part, scene); });
        auto full = batch_dfa(m, scene);
        std::erase_if(full, [](auto& p) { return p.second != "drag"; });
        REQUIRE(live.size() == full.size());
        for (size_t k = 0; k < full.size(); ++k) {
            auto& d = live[k];
            auto& f = full[k];
            REQUIRE(std::tie(d.first, d.contact, d.signal, d.gap_um, d.a.x, d.a.y, d.b.x, d.b.y) ==
                    std::tie(f.first, f.contact, f.signal, f.gap_um, f.a.x, f.a.y, f.b.x, f.b.y));
            red += d.signal == Signal::Red;
            amber += d.signal == Signal::Amber;
        }
    }
    REQUIRE(red > 0);
    REQUIRE(amber > 0);
    timer.report("DFA drag");
}

TEST_CASE("Unsaved edits preserve all six inspection classes and exact witnesses", "[cv][dfx]") {
    using namespace dfx;
    std::vector<Feature> scene{
        {"a", "F", "n", Kind::Trace, Shape::capsule({0, 0}, {500, 0}, 100)},
        {"b", "F", "n", Kind::Trace, Shape::capsule({0, 0}, {500, 250}, 100)},
        {"c", "F", "n", Kind::Via, Shape::circle({2000, 0}, 200)},
        {"d", "F", "n", Kind::Pad, Shape::circle({2450, 0}, 200)},
        {"e", "F", "", Kind::MaskOpening, Shape::rect(3000, 0, 3300, 300)},
        {"f", "F", "", Kind::MaskOpening, Shape::rect(3350, 0, 3650, 300)},
        {"g", "F", "", Kind::Silk, Shape::capsule({4000, 0}, {4600, 0}, 50)},
        {"h", "F", "", Kind::Hole, Shape::circle({4300, 0}, 150)},
        {"i",
         "F",
         "p",
         Kind::Thermal,
         Shape::circle({6000, 0}, 200),
         0,
         {Shape::capsule({6000, 0}, {6500, 0}, 100), Shape::capsule({6000, 0}, {5500, 0}, 100)}},
        {"j", "F", "n", Kind::Via, Shape::circle({6400, 100}, 100)},
        {"k", "F", "", Kind::Probe, Shape::circle({8000, 0}, 500)},
        {"l", "F", "", Kind::Body, Shape::rect(8300, -200, 8900, 200), 5000}};
    for (int i = 0; i < 300; ++i)
        scene.push_back(
            {"fixed" + std::to_string(i), "F", "x", Kind::Pad, Shape::circle({10000. + i * 700, 0}, 150)});
    LiveEngine one, four;
    const auto baseline = scene;
    auto initial = one.refresh({scene});
    REQUIRE(initial == four.refresh({scene}, 4));
    std::set<Defect> found;
    for (auto& hit : initial) found.insert(hit.defect);
    REQUIRE(found.size() == 6);
    auto at = [&](Defect kind, double x, double y) {
        return std::any_of(initial.begin(), initial.end(),
                           [&](auto& f) { return f.defect == kind && f.x_um == x && f.y_um == y; });
    };
    REQUIRE(at(Defect::AcidTrap, 0, 0));
    REQUIRE(at(Defect::CopperSliver, 2225, 0));
    REQUIRE(at(Defect::MaskDam, 3325, 0));
    REQUIRE(at(Defect::SilkOverlap, 4300, 0));
    REQUIRE(at(Defect::StarvedThermal, 6000, 0));
    REQUIRE(at(Defect::StarvedThermal, 6400, 0));
    REQUIRE(at(Defect::ProbeClearance, 8300, 0));
    Timing timer;
    for (int i = 0; i < 50; ++i) {
        Transaction edit;
        for (int j : {1, 3, 5, 7, 9, 11}) {
            auto& f = scene[j];
            f = baseline[j];
            if (i % 4 == 0) f.layer = "B";
            if (i % 4 == 2) {
                Transform shift;
                shift.offset = {0., 2000. + i * 10};
                f.solid = shift.apply(f.solid);
            }
            if (j == 9 && i % 2) f.solid = Shape::circle({6400., 100. + (i % 5) * 10}, 100);
            edit.put.push_back(f);
        }
        timer.run([&] { four.refresh(edit, 4); });
        REQUIRE(one.refresh(edit) == four.findings());
        REQUIRE(four.findings() == full_dfx(scene, {}, i % 2 ? 1 : 4));
        REQUIRE(four.inspected() == 7);
        if (!(i % 2))
            REQUIRE(four.findings().empty());
        else
            REQUIRE(four.findings().size() == initial.size());
    }
    timer.report("live DFx 4 workers");
    scene.erase(scene.begin() + 9);
    REQUIRE(four.refresh({{}, {"j"}}, 4) == full_dfx(scene));
    REQUIRE(four.inspected() == 1);
    for (auto& f : four.findings()) REQUIRE(f.defect != Defect::StarvedThermal);
    auto retained = four.findings();
    REQUIRE(four.refresh({}) == retained);
}

TEST_CASE("Narrow copper, acute notch, silk across pad and via probe ring", "[cv][dfx]") {
    using namespace dfx;
    LiveEngine live;
    std::vector<Feature> scene{
        {"a", "F", "", Kind::Copper,
         Shape::polygon({{0, 0}, {900, 0}, {900, 500}, {600, 500}, {500, 100}, {400, 500}, {0, 500}})},
        {"b", "F", "", Kind::Trace, Shape::capsule({0, 600}, {500, 600}, 25)},
        {"c", "B", "", Kind::Pad, Shape::rect(0, 0, 50, 200)},
        {"d", "B", "", Kind::Silk, Shape::capsule({-100, 50}, {300, 50}, 40)},
        {"e", "B", "", Kind::Probe, Shape::circle({2000, 0}, 300)},
        {"f", "B", "", Kind::Via, Shape::circle({2120, 0}, 100)},
        {"g",
         "B",
         "p",
         Kind::Thermal,
         Shape::circle({4000, 0}, 150),
         0,
         {Shape::capsule({4000, 0}, {4400, 0}, 60), Shape::capsule({4600, 0}, {4900, 0}, 100)}}};
    auto saved = live.refresh({scene}, 4);
    for (auto id : {"a", "b", "c", "e", "g"})
        REQUIRE(std::any_of(saved.begin(), saved.end(), [&](auto& f) { return f.first == id; }));
    REQUIRE(std::any_of(saved.begin(), saved.end(), [](auto& f) { return f.defect == Defect::SilkOverlap; }));
    REQUIRE_THROWS(live.refresh({scene, {"a"}}));
    REQUIRE_THROWS(live.refresh({{}, {""}}));
    REQUIRE_THROWS(live.refresh({{}, {"a", "a"}}));
    scene[0].solid.pts.clear();
    REQUIRE_THROWS(live.refresh({scene}));
    scene[6].spokes[0].r = -1;
    REQUIRE_THROWS(live.refresh({{scene[6]}}));
    REQUIRE(live.findings() == saved);
    Rules r;
    r.min_angle_deg = 181;
    REQUIRE_THROWS(LiveEngine{r});
    r.min_copper_sliver_um = -1;
    REQUIRE_THROWS(LiveEngine{r});
}
TEST_CASE("Nanometre tile boundary, layer migration and same-net anchors", "[cv][copper]") {
    KiCadPcb board;
    board.zones = {plane("rail", -8000, 8000)};
    board.vias = {via({-2000, 2000})};
    board.vias.front().net_name = "rail";
    copper::Healer h;
    auto initial = h.incremental_heal(board);
    REQUIRE(initial.islands == 2);
    // The foreign capsule's radius including clearance and rounding is
    // 280002 nm, initially one nm short of the negative-to-positive seam.
    board.segments = {line({-1800, 1300}, {-280.003, 1300})};
    h.incremental_heal(board);
    REQUIRE(h.dirty_tiles().size() == 1);
    REQUIRE(h.dirty_tiles()[0].x == -1);
    board.segments.front().end_um.x = -280.001;
    auto result = h.incremental_heal(board, {}, 4);
    REQUIRE(h.dirty_tiles().size() == 2);
    REQUIRE(result == copper::full_refill(board));
    board.segments.front().layer = "B.Cu";
    REQUIRE(h.incremental_heal(board, {}, 4) == copper::full_refill(board));
    REQUIRE(h.dirty_tiles().size() == 4);
    board.segments.clear();
    REQUIRE(h.incremental_heal(board) == initial);
}

TEST_CASE("Acute T branch on an unsaved trace", "[cv][dfx]") {
    using namespace dfx;
    Feature bar{"bar", "F", "n", Kind::Trace, Shape::capsule({0, 0}, {2000, 0}, 100)};
    Feature tap{"tap", "F", "n", Kind::Trace, Shape::capsule({1000, 0}, {1500, 200}, 100)};
    LiveEngine live;
    auto hits = live.refresh({{bar, tap}}, 4);
    REQUIRE(hits.size() == 1);
    REQUIRE(hits[0].defect == Defect::AcidTrap);
    REQUIRE(hits[0].x_um == 1000);
    REQUIRE(hits[0].y_um == 0);
    tap.solid.b = {1000, 500};
    REQUIRE(live.refresh({{tap}}).empty());
}
} // namespace
