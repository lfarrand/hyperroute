// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

#include "kicad_drc.hpp"
#include "kr/pns_shove.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"
#include "test_environment.hpp"

namespace {
using namespace kr;

constexpr PnsId first{PnsKind::Track, 0}, second{PnsKind::Track, 1}, via{PnsKind::Via, 0};
constexpr Vec2 up{0, 500};

RouterOptions exact_rules() {
    RouterOptions opt;
    opt.routed_margin_um = opt.clearance_margin_um = 0;
    return opt;
}

PnsLayout empty() {
    PnsLayout layout;
    auto& b = layout.board;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}}};
    b.vias.push_back({"Through", 500, 300, 0, 0});
    return layout;
}

int add_net(Board& b) {
    const int n = int(b.nets.size());
    auto& net = b.nets.emplace_back();
    net.name = "SIG" + std::to_string(n);
    net.width = net.clearance = 200;
    net.via = 0;
    return n;
}

void pad(Board& b, int n, int layer, Vec2 p) {
    b.nets[n].pads.push_back(int(b.pads.size()));
    b.pads.push_back({"J" + std::to_string(b.pads.size() + 1), "1", n, p, {{layer, Shape::circle(p, 120)}}});
}

void track(Board& b, double y, bool anchored = true) {
    const int n = add_net(b);
    Vec2 a{3000, y}, z{27000, y};
    b.fixed_wires.push_back({n, 0, 200, {a, z}});
    if (anchored) {
        pad(b, n, 0, a);
        pad(b, n, 0, z);
    }
}

PnsLayout corridor() {
    auto l = empty();
    auto& b = l.board;
    for (int i = 0; i < 9; ++i) {
        const double y = 3000 + 750 * i;
        track(b, y);
        const Vec2 centre{14000, y}, end{26000, y};
        b.fixed_vias.push_back({i, 0, centre});
        b.fixed_wires.push_back({i, 1, 200, {centre, end}});
        pad(b, i, 1, end);
    }
    return l;
}

PnsLayout coupled() {
    auto l = empty();
    track(l.board, 4000);
    track(l.board, 4500);
    track(l.board, 5250);
    l.board.nets[0].name = "DATA_P";
    l.board.nets[1].name = "DATA_N";
    return l;
}

PnsRules pair_rules() {
    PnsRules rules;
    rules.pairs.push_back({0, 1, 300000, 0});
    return rules;
}

void legal(const PnsPreview& sample) {
    if (sample.blocker) {
        const auto& b = *sample.blocker;
        FAIL("blocker " << int(b.blocker_id.kind) << "/" << b.blocker_id.index << " reason " << int(b.kind)
             << " at " << b.location.x << ", " << b.location.y << " deficit " << b.deficit_nm
             << " after " << sample.steps << " steps");
    }
    REQUIRE(sample.legal());
    if (sample.margin_nm) CHECK(*sample.margin_nm >= 0);
}

// Independently check all copper, including objects the gesture never moved.
void verify(const PnsLayout& layout) {
    Board b = layout.board;
    RouteResult r;
    r.nets.resize(b.nets.size());
    for (const auto& w : b.fixed_wires) r.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : b.fixed_vias) r.nets[v.net].vias.push_back({v.padstack, v.pos});
    for (const auto& a : layout.arcs) r.nets[a.net].arcs.push_back(a.arc);
    b.fixed_wires.clear();
    b.fixed_vias.clear();
    auto findings = verify_routes(b, r, exact_rules());
    if (!findings.empty()) FAIL(findings.front().what);
    for (int net = 0; net < int(b.nets.size()); ++net) CHECK(krtest::copper_connected(b, r, net));
}

// Serialize the actual geometry at full precision for gesture replay.
std::string geometry(const PnsLayout& layout) {
    std::ostringstream out;
    out << std::hexfloat;
    auto point = [&](Vec2 p) { out << ' ' << p.x << ' ' << p.y; };
    for (const auto& w : layout.board.fixed_wires) {
        out << " W" << w.net << ' ' << w.layer << ' ' << w.width << ' ' << w.locked;
        for (auto p : w.pts) point(p);
    }
    for (const auto& v : layout.board.fixed_vias) {
        out << " V" << v.net << ' ' << v.padstack << ' ' << v.locked;
        point(v.pos);
    }
    for (const auto& a : layout.arcs) {
        out << " A" << a.net << ' ' << a.locked;
        for (auto p : {a.arc.start, a.arc.mid, a.arc.end}) point(p);
    }
    return out.str();
}

TEST_CASE("Nine through vias shove both layers in a repeatable ripple", "[pns-shove]") {
    const auto original = corridor();
    verify(original);
    auto replay = [&] {
        PnsShoveEngine engine(original, {}, exact_rules());
        std::string recording;
        for (double dy : {80.125, 480.001, 125.75, 500.0}) {
            const auto sample = engine.preview(first, {0, dy});
            legal(sample);
            CHECK(std::ranges::is_sorted(sample.moved));
            recording += geometry(engine.shown());
            CHECK(geometry(engine.committed()) == geometry(original));
        }
        const auto last = engine.preview(via, up);
        legal(last);
        CHECK(last.moved.size() == 27);
        CHECK(last.steps == 9);
        CHECK(last.margin_nm == 0);
        REQUIRE(engine.commit());
        CHECK_FALSE(engine.commit());
        for (int i = 0; i < 9; ++i)
            CHECK(engine.committed().board.fixed_vias[i].pos.y == 3500 + 700 * i);
        verify(engine.committed());
        REQUIRE(engine.undo());
        CHECK_FALSE(engine.undo());
        CHECK(geometry(engine.shown()) == geometry(original));
        return recording;
    };
    const auto bytes = replay();
    for (int i = 0; i < 3; ++i) CHECK(replay() == bytes);
}

TEST_CASE("A refused cascade names the exact obstacle and rolls back every layer", "[pns-shove]") {
    auto l = corridor();
    PnsRules rules;
    auto reason = PnsReason::Locked;
    SECTION("The last via is locked") { l.board.fixed_vias.back().locked = true; }
    SECTION("The last net is tuned") {
        rules.intent.tuned_nets.insert(8);
        reason = PnsReason::Protected;
    }
    SECTION("The last ripple exceeds the allowed depth") {
        rules.max_depth = 7;
        reason = PnsReason::Depth;
    }
    SECTION("The placement budget is exhausted") {
        rules.max_steps = 8;
        reason = PnsReason::Steps;
    }
    PnsShoveEngine engine(l, rules, exact_rules());
    legal(engine.preview(first, {0, 40}));
    const auto sample = engine.preview(first, up);
    REQUIRE(sample.blocker);
    const auto& why = *sample.blocker;
    CHECK(why.kind == reason);
    CHECK(why.blocker_net == 8);
    CHECK(why.blocker_id == PnsId{PnsKind::Via, 8});
    CHECK(why.deficit_nm == 100000);
    CHECK(why.location.x == 14000);
    CHECK(why.location.y == 9000);
    CHECK(sample.moved.empty());
    CHECK_FALSE(engine.commit());
    CHECK(geometry(engine.shown()) == geometry(l));
}

TEST_CASE("Hug and push packs a corridor exactly against its locked end", "[pns-shove]") {
    auto l = corridor();
    l.board.fixed_vias.back().locked = true;
    PnsShoveEngine engine(l, {}, exact_rules());
    legal(engine.preview(first, {0, 398.440}));
    auto sample = engine.preview(first, up, PnsMode::HugAndPush);
    legal(sample);
    CHECK(sample.applied_um.y == 400);
    CHECK(sample.margin_nm == 0);
    CHECK(sample.moved.size() == 24);
    REQUIRE(engine.commit());
    CHECK(engine.committed().board.fixed_vias.back().pos.y == 9000);
    verify(engine.committed());
}

TEST_CASE("Walkaround switches pass side without moving a locked obstacle", "[pns-shove]") {
    auto l = empty();
    track(l.board, 3000);
    l.board.fixed_vias.push_back({add_net(l.board), 0, {15000, 3500}});
    l.board.fixed_vias.front().locked = true;
    PnsShoveEngine engine(l, {}, exact_rules());
    for (double sign : {1.0, -1.0}) {
        const auto sample = engine.preview(first, up, PnsMode::Walkaround);
        legal(sample);
        CHECK(sample.moved == std::vector{first});
        const auto& b = engine.shown().board;
        CHECK(b.fixed_vias.front().pos.y == 3500);
        REQUIRE(b.fixed_wires.front().pts.size() == 10);
        CHECK((b.fixed_wires.front().pts[4].y - 3500) * sign > 550);
        verify(engine.shown());
        engine.flip_posture();
        CHECK_FALSE(engine.commit());
    }
    const auto locked = engine.preview(first, up);
    REQUIRE(locked.blocker);
    CHECK(locked.blocker->kind == PnsReason::Locked);
    CHECK(locked.blocker->deficit_nm == 550000);
}

TEST_CASE("A differential pair keeps its diagonal gap and zero skew in either posture", "[pns-shove]") {
    auto l = coupled();
    PnsShoveEngine engine(l, pair_rules(), exact_rules());
    const auto direct = engine.preview(first, up);
    legal(direct);
    REQUIRE(direct.moved.size() == 3);
    const auto path = geometry(engine.shown());
    engine.flip_posture();
    legal(engine.preview(second, up));
    REQUIRE(engine.commit());
    CHECK(geometry(engine.committed()) != path);
    const auto& wires = engine.committed().board.fixed_wires;
    for (int i = 1; i < 6; ++i) {
        const auto& a = wires[0].pts;
        const auto& b = wires[1].pts;
        const auto pitch = dist_segment_segment(a[i - 1], a[i], b[i - 1], b[i]);
        CHECK(pitch >= 500);
        CHECK(pitch <= 500.001);
    }
    verify(engine.committed());
    REQUIRE(engine.undo());
    CHECK(geometry(engine.shown()) == geometry(l));
}

TEST_CASE("Pair rules are enforced when a neighbour initiates the shove", "[pns-shove]") {
    auto l = coupled();
    auto rules = pair_rules();
    const PnsId other{PnsKind::Track, 2};
    {
        PnsShoveEngine engine(l, rules, exact_rules());
        const auto sample = engine.preview(other, {0, -500});
        legal(sample);
        CHECK(sample.moved.size() == 3);
        verify(engine.shown());
    }
    auto reason = PnsReason::Protected;
    SECTION("A named pair without limits cannot be pulled apart") { rules.pairs.clear(); }
    SECTION("A locked mate prevents both legs moving") {
        l.board.fixed_wires.front().locked = true;
        reason = PnsReason::Locked;
    }
    SECTION("The fixed length difference exceeds the tolerance") {
        rules.pairs.front().fixed_skew_nm = 120;
        rules.pairs.front().max_skew_nm = 100;
        reason = PnsReason::Skew;
    }
    SECTION("Incorrect target gap") {
        rules.pairs.front().gap_nm += 20;
        reason = PnsReason::PairGap;
    }
    PnsShoveEngine engine(l, rules, exact_rules());
    const auto sample = engine.preview(other, {0, -500});
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->kind == reason);
    if (reason == PnsReason::Skew || reason == PnsReason::PairGap) CHECK(sample.blocker->deficit_nm == 20);
    CHECK_FALSE(engine.commit());
    CHECK(geometry(engine.shown()) == geometry(l));
}

PnsLayout curved() {
    auto l = empty();
    auto& b = l.board;
    track(b, 3000);
    const int n = add_net(b);
    const Vec2 a{3000, 5000}, left{13000, 5000}, right{17000, 5000}, z{27000, 5000};
    pad(b, n, 0, a);
    pad(b, n, 0, z);
    b.fixed_wires.push_back({n, 0, 200, {a, left}});
    b.fixed_wires.push_back({n, 0, 200, {right, z}});
    l.arcs.push_back({n, {0, 200, left, {15000, 3800}, right}});
    return l;
}

TEST_CASE("Contact at the bow of an arc shoves its leads and preserves the circle", "[pns-shove]") {
    auto l = curved();
    const PnsId arc{PnsKind::Arc, 0};
    PnsShoveEngine engine(l, {}, exact_rules());
    verify(l);
    const auto sample = engine.preview(first, up);
    legal(sample);
    CHECK(sample.moved.size() == 4);
    REQUIRE(engine.commit());
    const auto& moved = engine.committed().arcs.front().arc;
    CHECK(moved.start.y == 5100);
    CHECK(moved.mid.y == 3900);
    CHECK(moved.end.y == 5100);
    verify(engine.committed());
    REQUIRE(engine.undo());
    CHECK(geometry(engine.shown()) == geometry(l));
    l.arcs.front().locked = true;
    PnsShoveEngine locked(l, {}, exact_rules());
    const auto refused = locked.preview(first, up);
    REQUIRE(refused.blocker);
    CHECK(refused.blocker->blocker_id == arc);
    CHECK(refused.blocker->deficit_nm == 100000);
    CHECK(refused.blocker->location.x == 15000);
    CHECK(refused.blocker->location.y == 3800);
    CHECK_FALSE(locked.commit());
}

TEST_CASE("Arc-to-arc and via contacts use the actual copper span", "[pns-shove]") {
    auto l = empty();
    auto& b = l.board;
    b.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
    for (double y : {4000, 4700}) {
        const int n = add_net(b);
        l.arcs.push_back({n, {0, 200, {10000, y}, {15000, y - 100}, {20000, y}}});
    }
    b.fixed_vias.push_back({add_net(b), 0, {15000, 5200}});
    b.fixed_vias.push_back({add_net(b), 0, {12000, 4500}, ViaKind::Blind, 2, 3});
    PnsShoveEngine engine(l, {}, exact_rules());
    const auto sample = engine.preview({PnsKind::Arc, 0}, up);
    legal(sample);
    CHECK(sample.moved.size() == 3);
    CHECK(engine.shown().board.fixed_vias[0].pos.y > 5200);
    CHECK(engine.shown().board.fixed_vias[1].pos.y == 4500);
    engine.cancel();
    CHECK(geometry(engine.shown()) == geometry(l));
    legal(engine.preview({PnsKind::Via, 1}, {100, 0}));
}

TEST_CASE("Net rules, board edges and keepouts report the tightest deficit in nm", "[pns-shove]") {
    auto l = empty();
    auto& b = l.board;
    track(b, 3000, false);
    PnsId expected = second;
    Vec2 delta = up;
    std::int64_t shortfall = 50000;
    SECTION("The other net sets a higher clearance floor") {
        track(b, 4100, false);
        b.nets[1].clearance = 450;
        b.fixed_wires[1].locked = true;
    }
    SECTION("A wire keepout excludes tracks") {
        Keepout ko;
        ko.kind = Keepout::Kind::Wire;
        ko.shape = Shape::rect(14500, 3750, 15500, 4700);
        b.keepouts.push_back(ko);
        expected = {PnsKind::Keepout, 0};
    }
    SECTION("Outer edge by one nm") {
        expected = {PnsKind::Edge, 0};
        delta = {0, -2400.001};
        shortfall = 1;
    }
    SECTION("Copper pour on a different net") {
        b.planes.push_back({add_net(b), 0, {{9000, 3750}, {22000, 3750}, {18000, 5000}}, {}});
        expected = {PnsKind::Keepout, 0};
    }
    SECTION("Static pad") {
        pad(b, add_net(b), 0, {14500, 3870});
        expected = {PnsKind::Pad, 0};
    }
    PnsShoveEngine engine(l, {}, exact_rules());
    const auto sample = engine.preview(first, delta);
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->blocker_id == expected);
    CHECK(sample.blocker->deficit_nm == shortfall);
    CHECK_FALSE(engine.commit());
}

TEST_CASE("Guards cover tuned segments, locked joints, teardown and stale drafts", "[pns-shove]") {
    auto l = empty();
    track(l.board, 3000);
    PnsRules r;
    auto reason = PnsReason::Protected;
    SECTION("Tuned meander") { r.intent.tuned_segments.push_back({0, 0, {5000, 3000}, {6000, 3000}}); }
    SECTION("Teardrop") { r.intent.teardrop_junctions.push_back({0, 0, {5000, 3000}}); }
    SECTION("Locked junction") {
        r.intent.locked_junctions.push_back({0, 0, {5000, 3000}});
        reason = PnsReason::Locked;
    }
    SECTION("Net lock") {
        r.intent.locked_net_names.insert("SIG0");
        reason = PnsReason::Locked;
    }
    SECTION("A mid-span pad cannot be abandoned") {
        pad(l.board, 0, 0, {15000, 3000});
        reason = PnsReason::Connectivity;
    }
    SECTION("A malformed via") {
        l.board.fixed_vias.push_back({0, 5, {15000, 3000}});
        reason = PnsReason::Invalid;
    }
    SECTION("Misconfigured pair") {
        r = pair_rules();
        reason = PnsReason::Invalid;
    }
    PnsShoveEngine engine(l, r);
    const auto sample = engine.preview(first, up);
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->kind == reason);
    CHECK_FALSE(engine.commit());
    CHECK(geometry(engine.shown()) == geometry(l));
}

TEST_CASE("Successive moves undo individually and invalid input drops a previous preview", "[pns-shove]") {
    auto l = empty();
    track(l.board, 3000, false);
    PnsShoveEngine engine(l);
    for (int i = 0; i < 3; ++i) {
        legal(engine.preview(first, {0.0009, 0.0009}));
        REQUIRE(engine.commit());
    }
    CHECK(engine.committed().board.fixed_wires[0].pts[0].y == 3000.003);
    legal(engine.preview(first, up));
    CHECK_FALSE(engine.preview(second, up).legal());
    CHECK_FALSE(engine.commit());
    CHECK_FALSE(engine.preview(first, {}).legal());
    CHECK_FALSE(engine.preview(first, {0, std::numeric_limits<double>::quiet_NaN()}).legal());
    for (int i = 0; i < 3; ++i) CHECK(engine.undo());
    CHECK(geometry(engine.committed()) == geometry(l));
}

// These fixtures have two copper layers, circular lands and through vias.
// Emit the actual accepted paths, including every lead, branch and arc.
std::string native(const PnsLayout& layout) {
    std::ostringstream text;
    text << std::fixed << std::setprecision(6);
    text << R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 30 20) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    const auto& b = layout.board;
    auto point = [&](const char* key, Vec2 p) {
        text << " (" << key << ' ' << p.x / 1000 << ' ' << 20 - p.y / 1000 << ')';
    };
    auto net = [&](int n) { text << " (net " << std::quoted(b.nets[n].name) << "))\n"; };
    auto stroke = [&](double width, int layer, int n) {
        text << " (width " << width / 1000 << ") (layer " << std::quoted(b.layers[layer].name) << ')';
        net(n);
    };
    for (const auto& p : b.pads) {
        const auto& land = p.copper.front();
        const auto layer = b.layers[land.layer].name;
        const double diameter = land.shape.r / 500;
        text << "(footprint \"Pin\" (layer " << std::quoted(layer) << ')';
        point("at", p.pos);
        text << " (property \"Reference\" " << std::quoted(p.ref) << " (at 0 0) (layer \"F.SilkS\") (hide yes))"
             << " (pad \"1\" smd circle (at 0 0) (size " << diameter << ' ' << diameter << ") (layers "
             << std::quoted(layer) << ')';
        net(p.net);
        text << ")\n";
    }
    for (const auto& w : b.fixed_wires) {
        for (std::size_t k = 1; k < w.pts.size(); ++k) {
            text << "(segment";
            point("start", w.pts[k - 1]);
            point("end", w.pts[k]);
            stroke(w.width, w.layer, w.net);
        }
    }
    for (const auto& v : b.fixed_vias) {
        text << "(via";
        point("at", v.pos);
        const auto& stack = b.vias[v.padstack];
        text << " (size " << stack.diameter / 1000 << ") (drill " << stack.drill / 1000
             << ") (layers \"F.Cu\" \"B.Cu\")";
        net(v.net);
    }
    for (const auto& a : layout.arcs) {
        text << "(arc";
        point("start", a.arc.start);
        point("mid", a.arc.mid);
        point("end", a.arc.end);
        stroke(a.arc.width, a.arc.layer, a.net);
    }
    return text.str() + ")\n";
}

TEST_CASE("Live DRC checks the recorded layout before, after and following undo", "[pns-shove][live]") {
    if (krtest::find_kicad_cli().empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        SKIP("Board checker unavailable");
    }
    auto l = corridor();
    PnsRules rules;
    auto mode = PnsMode::PushAndShove;
    bool flip = false;
    SECTION("Two-layer cascade") {}
    SECTION("Hug locked via") {
        l.board.fixed_vias.back().locked = true;
        mode = PnsMode::HugAndPush;
    }
    SECTION("Pair") { l = coupled(); rules = pair_rules(); }
    SECTION("Mirror pair") { l = coupled(); rules = pair_rules(); flip = true; }
    SECTION("Arc with fixed pad leads") { l = curved(); }
    SECTION("Walk around pad") {
        l = empty();
        track(l.board, 3000);
        pad(l.board, add_net(l.board), 0, {15000, 3500});
        mode = PnsMode::Walkaround;
    }
    namespace fs = std::filesystem;
    const auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-pns-drc");
    const auto path = dir / "gesture.kicad_pcb";
    std::ofstream(dir / "gesture.kicad_pro")
        << R"({"board":{"design_settings":{"rules":{"min_clearance":0.2,"min_track_width":0.15}}}})";
    auto check = [&](const PnsLayout& copper) {
        std::ofstream(path) << native(copper);
        const auto output = dir / "drc.json";
        const auto cmd = "\"" + krtest::find_kicad_cli() +
                         "\" pcb drc --all-track-errors --severity-all --format json --output \"" +
                         output.string() + "\" \"" + path.string() + "\"";
        REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
        std::ifstream file(output);
        const std::string data{std::istreambuf_iterator<char>(file), {}};
        detail::JsonValue report;
        std::string error;
        REQUIRE(detail::StrictJsonParser(data).parse(report, error));
        REQUIRE(report.obj_val.at("unconnected_items").arr_val.empty());
        INFO(data);
        REQUIRE(report.obj_val.at("violations").arr_val.empty());
    };
    PnsShoveEngine engine(l, rules, exact_rules());
    check(engine.committed());
    if (flip) engine.flip_posture();
    legal(engine.preview(first, up, mode));
    REQUIRE(engine.commit());
    check(engine.committed());
    REQUIRE(engine.undo());
    CHECK(native(engine.committed()) == native(l));
    check(engine.committed());
    fs::remove_all(dir);
}

TEST_CASE("A long cursor jump cannot skip intervening free copper", "[pns-shove]") {
    auto l = empty();
    for (double y : {3000, 3750, 4500}) track(l.board, y, false);
    PnsShoveEngine engine(l, {}, exact_rules());
    const auto sample = engine.preview(first, {0, 2500});
    legal(sample);
    CHECK(sample.moved.size() == 3);
    const auto& wires = engine.shown().board.fixed_wires;
    CHECK(wires[0].pts.front().y == 5500);
    CHECK(wires[1].pts.front().y == 5900);
    CHECK(wires[2].pts.front().y == 6300);
    verify(engine.shown());
    l.board.fixed_wires[1].locked = true;
    PnsShoveEngine stopped(l, {}, exact_rules());
    const auto refused = stopped.preview(first, {0, 2500});
    REQUIRE(refused.blocker);
    CHECK(refused.blocker->blocker_id == second);
    CHECK(refused.blocker->kind == PnsReason::Locked);
    CHECK_FALSE(stopped.commit());
}

TEST_CASE("Equal intrusions use stable object IDs and the pairwise clearance policy", "[pns-shove]") {
    auto l = empty();
    auto& b = l.board;
    track(b, 3000, false);
    for (double x : {19000, 11000}) {
        b.fixed_vias.push_back({add_net(b), 0, {x, 4150}});
        b.fixed_vias.back().locked = true;
    }
    auto opt = exact_rules();
    opt.keep_away_rules.push_back({"separation", {KeepAwaySelector::Kind::Net, "SIG0"},
                                   {KeepAwaySelector::Kind::Net, "SIG*"}, 400});
    PnsShoveEngine engine(l, {}, opt);
    const auto sample = engine.preview(first, up);
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->kind == PnsReason::Locked);
    CHECK(sample.blocker->blocker_id == via);
    CHECK(sample.blocker->location.x == 19000);
    CHECK(sample.blocker->deficit_nm == 100000);
}

TEST_CASE("Reversed pair declaration retains spacing through mirrored bends", "[pns-shove]") {
    auto l = coupled();
    std::ranges::reverse(l.board.fixed_wires[1].pts);
    PnsShoveEngine engine(l, pair_rules(), exact_rules());
    for (int i = 0; i < 2; ++i) {
        legal(engine.preview(second, {0, -500}));
        verify(engine.shown());
        engine.flip_posture();
    }
}

TEST_CASE("A rejected edit cannot replace the last certified layout", "[pns-shove]") {
    auto l = empty();
    track(l.board, 3000);
    PnsShoveEngine engine(l, {}, exact_rules());
    legal(engine.preview(first, up));
    REQUIRE(engine.commit());
    const auto accepted = geometry(engine.committed());
    legal(engine.preview(first, {0, 250}));
    engine.cancel();
    CHECK(geometry(engine.shown()) == accepted);
    CHECK_FALSE(engine.preview(first, {0, -5000}).legal());
    CHECK_FALSE(engine.commit());
    CHECK(geometry(engine.committed()) == accepted);
    CHECK(engine.undo());
    CHECK(geometry(engine.shown()) == geometry(l));
}

TEST_CASE("Via drill rules apply on a shared net, while wire-only restrictions do not", "[pns-shove]") {
    auto l = empty();
    auto& b = l.board;
    const int net = add_net(b);
    b.fixed_vias.push_back({net, 0, {10000, 3000}});
    b.fixed_vias.push_back({net, 0, {10000, 3900}});
    Keepout ko;
    ko.kind = Keepout::Kind::Wire;
    ko.shape = Shape::rect(9500, 2900, 10500, 3800);
    b.keepouts.push_back(ko);
    PnsShoveEngine engine(l, {}, exact_rules());
    const auto sample = engine.preview(via, up);
    legal(sample);
    CHECK(sample.moved.size() == 2);
    CHECK(engine.shown().board.fixed_vias[1].pos.y == 4050);
    verify(engine.shown());
    b.keepouts.front().kind = Keepout::Kind::Via;
    b.keepouts.front().shape = Shape::rect(9500, 3900, 10500, 4200);
    b.fixed_vias.pop_back();
    PnsShoveEngine stopped(l, {}, exact_rules());
    const auto denied = stopped.preview(via, up);
    REQUIRE(denied.blocker);
    CHECK(denied.blocker->blocker_id == PnsId{PnsKind::Keepout, 0});
    CHECK(denied.blocker->deficit_nm == 50000);
    CHECK(denied.blocker->location.y == 3900);
}

TEST_CASE("The independent verifier can veto a geometrically clear edit", "[pns-shove]") {
    auto l = empty();
    track(l.board, 4000, false);
    auto opt = exact_rules();
    opt.no_neckdown_classes = {"Power"};
    l.board.nets[0].class_name = "Power";
    l.board.nets[0].width = 300;
    PnsShoveEngine engine(l, {}, opt);
    const auto sample = engine.preview(first, up);
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->kind == PnsReason::Verification);
    CHECK_FALSE(engine.commit());
    CHECK(geometry(engine.shown()) == geometry(l));
}

TEST_CASE("Malformed geometry and named rules fail closed", "[pns-shove]") {
    auto l = empty();
    track(l.board, 4000);
    auto opt = exact_rules();
    SECTION("Missing protected area") { opt.protected_areas.push_back({"missing", "SIG0"}); }
    SECTION("Invalid margin") { opt.clearance_margin_um = -100; }
    SECTION("Single-point wire") { l.board.fixed_wires.front().pts.pop_back(); }
    SECTION("Collinear arc") { l.arcs.push_back({0, {0, 200, {0, 0}, {1, 1}, {2, 2}}}); }
    PnsShoveEngine engine(l, {}, opt);
    const auto sample = engine.preview(first, up);
    REQUIRE(sample.blocker);
    CHECK(sample.blocker->kind == PnsReason::Invalid);
    CHECK_FALSE(engine.commit());
}

}  // namespace
