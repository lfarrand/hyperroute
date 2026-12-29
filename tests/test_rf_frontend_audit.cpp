// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_frontend_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {

using namespace kr;
using Catch::Approx;
using Kind = RfStageKind;

bool has(const std::vector<RfFinding>& findings, const std::string& code, bool unknown = false) {
    return std::any_of(findings.begin(), findings.end(), [&](const auto& f) {
        return f.code == code && f.unassessed == unknown;
    });
}

void valid_json(const std::string& text) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(root, error));
    CHECK(root.obj_val.contains("passed"));
}

void stitch(KiCadPcb& pcb, Vec2 p) {
    auto& via = pcb.vias.emplace_back();
    via.position_um = p;
    via.net_name = "GND";
    via.span_layers = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
}

struct Board {
    KiCadPcb pcb;
    RfFrontend rf;

    Board() {
        rf.ground = {"GND", "F.Cu", "In1.Cu", 4};
        for (auto layer : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
            auto& cu = pcb.layers.emplace_back();
            cu.canonical_name = layer;
            cu.is_copper = true;
        }
        auto& zone = pcb.zones.emplace_back();
        zone.net_name = "GND";
        auto& fill = zone.filled_polygons.emplace_back();
        fill.layer = "In1.Cu";
        fill.pts_um = {{-1000,-1000},{20000,-1000},{20000,10000},{-1000,10000}};
        pcb.footprints.emplace_back();
        pad("ep", {0, 7000}, "GND");
        stitch(pcb, {0, 7000});
    }

    void pad(const std::string& id, Vec2 at, const std::string& net = {}) {
        auto& p = pcb.footprints.front().pads.emplace_back();
        p.uuid = id;
        p.position_um = at;
        p.net_name = net.empty() ? id : net;
        p.copper_layers = {"F.Cu"};
    }

    void track(std::string id, Vec2 from, Vec2 to, std::string net) {
        auto& t = pcb.segments.emplace_back();
        t.uuid = std::move(id);
        t.start_um = from;
        t.end_um = to;
        t.net_name = std::move(net);
        t.width_um = 200;
        t.layer = "F.Cu";
    }

    RfStage& add(std::string id, Kind kind, std::string from, std::string to, double gain = 0,
                 double nf = 0, double ip = 30) {
        auto& s = rf.stages.emplace_back();
        s.id = std::move(id);
        s.kind = kind;
        s.in.pad = std::move(from);
        s.out.pad = std::move(to);
        s.input_ohm = s.output_ohm = 50;
        s.gain_db = gain;
        s.nf_db = nf;
        s.iip3_dbm = ip;
        s.ground_pad = "ep";
        s.isolation_db = 30;
        return s;
    }

    void receiver() {
        pad("ant", {0,0});
        pad("mid", {2000,0});
        pad("rx", {4000,0});
        rf.branches.push_back({"rx", {"ant",{}}, {"rx",{}}, 5.8e9, false});
        const double three = 10 * std::log10(2.0);
        add("filter", Kind::Saw, "ant", "mid", -three, three, 20);
        add("amp", Kind::Lna, "mid", "rx", 10, three, 10);
    }

    void line() {
        pad("a", {0,0}, "RF");
        pad("b", {6000,0}, "RF");
        pad("c1", {1000,0}, "RF");
        pad("c2", {5000,0}, "RF");
        track("t", {6000,0}, {0,0}, "RF");
        auto& s = add("line", Kind::Cpwg, "a", "b");
        s.tracks = {"t"};
        s.shunts = {{"c1","ep"},{"c2","ep"}};
        for (double x : {0, 2000, 4000, 6000})
            for (double y : {-500, 500}) stitch(pcb, {x,y});
        rf.branches.push_back({"tx", {"a",{}}, {"b",{}}, 5.8e9, true});
    }

    RfFrontendReport audit() const { return RfFrontendAuditor::audit(pcb, rf); }
    std::vector<RfFinding> findings() const { return audit().branches.at(0).findings; }
};

TEST_CASE("Friis and coherent input intercept distinguish pre- and post-LNA loss", "[rf_frontend]") {
    Board board;
    board.receiver();
    auto r = board.audit();
    REQUIRE(r.passed());
    const auto& b = r.branches.at(0);
    CHECK(b.gain_db.value() == Approx(10 * std::log10(5.0)));
    CHECK(b.nf_total_db.value() == Approx(10 * std::log10(4.0)));
    CHECK(b.iip3_dbm.value() == Approx(-10 * std::log10(0.01 + 0.5 / 10)));
    CHECK_FALSE(b.tx_loss_db);
    auto& stages = board.rf.stages;
    std::swap(stages[0].in, stages[1].in);
    std::swap(stages[0].out, stages[1].out);
    const auto reversed = board.audit();
    REQUIRE(reversed.passed());
    CHECK(reversed.branches[0].nf_total_db.value() == Approx(10 * std::log10(2.1)));
    CHECK(reversed.branches[0].iip3_dbm.value() == Approx(-10 * std::log10(0.1 + 10.0 / 100)));
}

TEST_CASE("Only rejection before the LNA reduces the incident blocker", "[rf_frontend]") {
    Board board;
    board.receiver();
    board.rf.branches[0].blocker = RfBranch::Blocker{6.2e9, -10};
    CHECK(has(board.findings(), "blocker_gain_db", true));
    auto& stages = board.rf.stages;
    stages[0].blocker_gain_db = -40;
    const auto filtered = board.audit();
    REQUIRE(filtered.passed());
    CHECK(filtered.branches[0].first_lna_blocker_dbm.value() == -50);
    valid_json(filtered.json());
    std::swap(stages[0].in, stages[1].in);
    std::swap(stages[0].out, stages[1].out);
    CHECK(board.audit().branches[0].first_lna_blocker_dbm.value() == -10);
    stages[1].kind = Kind::Pa;
    stages[1].blocker_gain_db = 10;
    CHECK(has(board.findings(), "first_lna", true));
}

TEST_CASE("State selects each throw and shared FEM exactly once", "[rf_frontend]") {
    Board board;
    board.pad("tx", {0,0});
    board.pad("common", {1000,0});
    board.add("PA", Kind::Pa, "tx", "common", 20, 3, 10);
    for (int i = 1; i <= 4; ++i) {
        const auto id = std::to_string(i);
        board.pad(id, {3000, i * 1000.0});
        board.pad("port" + id, {5000, i * 1000.0});
        board.add("S" + id, Kind::Switch, "common", id, -i, i, 30).states = {id};
        const Kind parts[] = {Kind::Diplexer, Kind::Triplexer, Kind::Baw, Kind::LowPass};
        board.add("F" + id, parts[i - 1], id, "port" + id, -1, 1, 40);
        board.rf.branches.push_back({id, {"tx",{}}, {"port" + id,{}}, 2.45e9, true});
    }
    const auto r = board.audit();
    REQUIRE(r.passed());
    REQUIRE(r.branches.size() == 4);
    for (const auto& b : r.branches) {
        const double i = std::stoi(b.state);
        CHECK(b.path == std::vector<std::string>{"PA", "S" + b.state, "F" + b.state});
        CHECK(b.tx_loss_db.value() == Approx(i + 1));
        CHECK(b.gain_db.value() == Approx(19 - i));
        const double loss = std::pow(10.0, i / 10);
        CHECK(b.nf_total_db.value() == Approx(10 * std::log10(std::pow(10.0, 0.3) +
              (loss - 1) / 100 + (std::pow(10.0, 0.1) - 1) * loss / 100)));
        CHECK(b.iip3_dbm.value() == Approx(-10 * std::log10(0.1 + 0.1 + 0.01 / loss)));
    }
    std::reverse(board.rf.branches.begin(), board.rf.branches.end());
    std::reverse(board.rf.stages.begin(), board.rf.stages.end());
    CHECK(board.audit().json() == r.json());
    valid_json(r.json());
    board.rf.stages[1].isolation_db = 12;
    board.rf.stages[1].input_ohm = 70;
    const auto bad = board.audit();
    CHECK_FALSE(bad.passed());
    CHECK(has(bad.branches[3].findings, "isolation_db"));
    CHECK(has(bad.branches[3].findings, "step_ohm"));
    CHECK(bad.branches[0].findings.empty());
}

TEST_CASE("Incomplete states, cycles and missing measurements never pass", "[rf_frontend]") {
    Board board;
    board.receiver();
    auto& s = board.rf.stages[0];
    SECTION("no active edge") {
        s.states = {"other"};
        CHECK(has(board.findings(), "open_path", true));
    }
    SECTION("loop") {
        s.out = s.in;
        CHECK(has(board.findings(), "cycle", true));
    }
    SECTION("unselected switch") {
        board.add("also", Kind::Switch, "ant", "rx");
        CHECK(has(board.findings(), "ambiguous_path", true));
    }
    SECTION("no S parameters") {
        s.kind = Kind::Switch;
        s.id = "S\"1\\\n";
        s.gain_db.reset();
        s.input_ohm.reset();
        s.isolation_db.reset();
        const auto r = board.audit();
        CHECK_FALSE(r.passed());
        CHECK_FALSE(r.branches[0].nf_total_db);
        CHECK_FALSE(r.branches[0].gain_db);
        CHECK_FALSE(r.branches[0].iip3_dbm);
        CHECK(has(r.branches[0].findings, "s21_db", true));
        CHECK(has(r.branches[0].findings, "isolation_db", true));
        CHECK(has(r.branches[0].findings, "port_ohm", true));
        CHECK(r.json().find("unassessed") != std::string::npos);
        valid_json(r.json());
    }
    SECTION("missing NF, nonfinite IP") {
        s.nf_db.reset();
        s.iip3_dbm = std::numeric_limits<double>::infinity();
        auto r = board.audit();
        CHECK(r.branches[0].gain_db);
        CHECK_FALSE(r.branches[0].nf_total_db);
        CHECK_FALSE(r.branches[0].iip3_dbm);
        CHECK(has(r.branches[0].findings, "nf_db", true));
        CHECK(has(r.branches[0].findings, "iip3_dbm", true));
        valid_json(r.json());
    }
    SECTION("range") {
        s.nf_db = 4000;
        CHECK(has(board.findings(), "cascade_range", true));
    }
    SECTION("duplicate state") {
        board.rf.branches.push_back(board.rf.branches[0]);
        CHECK_THROWS_AS(board.audit(), std::invalid_argument);
    }
    SECTION("no physical pin") {
        board.pcb.footprints.clear();
        CHECK(has(board.findings(), "signal_pad", true));
    }
}

TEST_CASE("Both CPWG fences, shunt stubs, ground span and plane coverage", "[rf_frontend]") {
    Board board;
    board.line();
    REQUIRE(board.audit().passed());
    auto& pcb = board.pcb;
    auto& s = board.rf.stages.front();
    SECTION("shunt offset and ground via") {
        auto& c = pcb.footprints[0].pads.back();
        c.position_um.y = 400;
        pcb.vias[0].span_layers = {"In1.Cu","In2.Cu"};
        CHECK(has(board.findings(), "shunt_stub_um"));
        CHECK(has(board.findings(), "ground_via"));
        c.position_um.y = 0;
        stitch(pcb, {0,7000});
        CHECK(board.audit().passed());
    }
    SECTION("missing shunt evidence") {
        s.shunts[0] = {"absent","also absent"};
        CHECK(has(board.findings(), "ground_pad", true));
        CHECK(has(board.findings(), "shunt_pad", true));
    }
    SECTION("wrong fence net") {
        pcb.vias[3].net_name = "RF";
        CHECK(has(board.findings(), "fence_left"));
        CHECK_FALSE(has(board.findings(), "fence_right"));
        board.rf.ground.high_isolation = true;
        CHECK(has(board.findings(), "fence_right"));
    }
    SECTION("split and reversed track cannot mask a gap across the joint") {
        pcb.segments[0].start_um.x = 2000;
        board.track("t2", {2000,0}, {6000,0}, "RF");
        s.tracks.push_back("t2");
        CHECK(board.audit().passed());
        pcb.vias[3].net_name = "VCC";
        CHECK(has(board.findings(), "fence_left"));
        CHECK_FALSE(has(board.findings(), "fence_right"));
    }
    SECTION("mate shunt requires a balanced port") {
        s.shunts[0].mate = true;
        CHECK(has(board.findings(), "differential_port", true));
    }
    SECTION("slot") {
        pcb.zones[0].filled_polygons[0].pts_um = {{-1000,-1000},{7000,-1000},{7000,1000},
                                                 {1211,1000},{1211,-1},{1210,-1},{1210,1000},{-1000,1000}};
        CHECK(has(board.findings(), "plane_gap"));
        pcb.zones.clear();
        CHECK(has(board.findings(), "return_fill", true));
    }
    SECTION("untraceable segments") {
        s.tracks = {"lost"};
        CHECK(has(board.findings(), "feed_path", true));
        s.tracks = {"t"};
        pcb.segments[0].end_um.x = 1;
        CHECK(has(board.findings(), "feed_path", true));
        pcb.segments[0].end_um.x = 0;
        pcb.segments[0].start_um.x = 5999;
        CHECK(has(board.findings(), "feed_path", true));
    }
}

TEST_CASE("Differential balun legs retain their pair impedance and electrical skew", "[rf_frontend]") {
    Board board;
    board.pad("p", {0,0}, "P");
    board.pad("n", {0,500}, "N");
    board.pad("bp", {2000,0}, "P");
    board.pad("bn", {2000,500}, "N");
    board.pad("ant", {4000,0});
    board.track("p1", {0,0}, {2000,0}, "P");
    board.track("n1", {0,500}, {1000,1500}, "N");
    board.track("n2", {2000,500}, {1000,1500}, "N");
    auto& line = board.add("pair", Kind::Microstrip, "p", "bp");
    line.in.mate = "n";
    line.out.mate = "bn";
    line.input_ohm = line.output_ohm = 100;
    line.tracks = {"p1"};
    line.mate_tracks = {"n1","n2"};
    board.rf.branches.push_back({"balanced", line.in, {"ant",{}}, 5.8e9, true});
    auto& balun = board.add("B1", Kind::Balun, "bp", "ant");
    balun.in.mate = "bn";
    balun.input_ohm = 100;
    CHECK(has(board.findings(), "skew_um"));
    CHECK(has(board.findings(), "phase_deg"));
    board.pcb.segments[1].end_um.y = board.pcb.segments[2].end_um.y = 500;
    CHECK(board.audit().passed());
    balun.input_ohm.reset();
    CHECK(has(board.findings(), "port_ohm", true));
    board.rf.stages[0].mate_tracks.clear();
    CHECK(has(board.findings(), "mate_path", true));
    balun.kind = Kind::Series;
    CHECK(has(board.findings(), "differential_port", true));
}

TEST_CASE("Series alignment and filter bypass are geometric checks", "[rf_frontend]") {
    Board board;
    board.receiver();
    board.track("in", {0,0}, {1000,1000}, "ant");
    board.track("out", {2000,0}, {1100,1000}, "mid");
    CHECK(has(board.findings(), "bypass_gap_um"));
    board.pcb.vias.clear();
    CHECK(has(board.findings(), "ground_via"));
    board.rf.stages[0].kind = Kind::Series;
    CHECK(has(board.findings(), "series_alignment"));
    board.pcb.segments.clear();
    stitch(board.pcb, {0,7000});
    CHECK(board.audit().passed());
}

struct Enclosure {
    KiCadPcb pcb;
    ShieldCan can;

    Enclosure() {
        can.ground = {"GND", "F.Cu", "In1.Cu", 4};
        can.frame_um = {0,0,8000,6000};
        can.via_reach_um = 100;
        can.height_um = 1000;
        can.mask_open = true;
        can.bands = {{"ISM", 5.75e9, 5.85e9}};
        for (double x : {0,2000,4000,6000,8000})
            for (double y : {0,6000}) stitch(pcb, {x,y});
        for (double y : {2000,4000})
            for (double x : {0,8000}) stitch(pcb, {x,y});
    }

    ShieldCanReport audit() const { return ShieldCanAuditor::audit(pcb, can); }
};

TEST_CASE("Shield pitch follows the closed frame and ignores unrelated vias", "[rf_frontend]") {
    Enclosure e;
    const auto ok = e.audit();
    REQUIRE(ok.passed());
    CHECK(ok.max_pitch_um == 2000);
    CHECK(ok.pitch_limit_um == Approx(299792458e6 / 5.85e9 / 20));
    e.pcb.vias.front().net_name = "VCC";
    stitch(e.pcb, {500,500});
    const auto bad = e.audit();
    CHECK(bad.max_pitch_um == 4000);
    CHECK(has(bad.findings, "perimeter_pitch_um"));
    stitch(e.pcb, {-50,0});
    CHECK(e.audit().passed());
    e.can.ground.high_isolation = true;
    CHECK(e.audit().pitch_limit_um == Approx(ok.pitch_limit_um / 2));
    CHECK_FALSE(e.audit().passed());
    std::reverse(e.pcb.vias.begin(), e.pcb.vias.end());
    const auto json = e.audit().json();
    valid_json(json);
    std::reverse(e.pcb.vias.begin(), e.pcb.vias.end());
    CHECK(e.audit().json() == json);
    e.pcb.vias.clear();
    CHECK(has(e.audit().findings, "missing_fence"));
    CHECK(e.audit().max_pitch_um == 28000);
}

TEST_CASE("Notch mechanical clearances and slot length are independent", "[rf_frontend]") {
    Enclosure e;
    e.can.notches.push_back({"RF1", 400, 100, 300, 80, 100, 100});
    auto r = e.audit();
    CHECK(has(r.findings, "notch_ceiling_um"));
    CHECK(has(r.findings, "notch_side_um"));
    auto& n = e.can.notches.front();
    n.width_um = 500;
    n.height_um = 180;
    REQUIRE(e.audit().passed());
    n.width_um = r.aperture_limit_um;
    CHECK(e.audit().passed());
    n.width_um += 1;
    CHECK(has(e.audit().findings, "slot_um"));
    n.shielded = true;
    CHECK(e.audit().passed());
    e.can.mask_open = false;
    CHECK(has(e.audit().findings, "mask_open"));
    e.can.mask_open.reset();
    CHECK(has(e.audit().findings, "mask_open", true));
    n.height_um = -1;
    CHECK_THROWS_AS(e.audit(), std::invalid_argument);
}

TEST_CASE("Exact loaded TE101 and TE110 modes at 5.8 GHz", "[rf_frontend]") {
    Enclosure e;
    e.can.harmonics = 1;
    e.can.bands = {{"line", 5.8e9, 5.8e9}};
    const double edge = 299792458e6 / (2 * 5.8e9) * std::sqrt(2.0);
    e.can.frame_um.x1 = edge;
    e.can.height_um = edge;
    auto r = e.audit();
    REQUIRE(r.hits.size() == 1);
    const auto& h = r.hits[0];
    CHECK(h.family == CavityFamily::TE);
    CHECK(h.m == 1);
    CHECK(h.n == 0);
    CHECK(h.p == 1);
    CHECK(h.frequency_hz == Approx(5.8e9).epsilon(1e-13));
    CHECK(has(r.findings, "cavity_hz"));
    valid_json(r.json());
    CHECK(e.audit().json() == r.json());

    e.can.cavity_er = 4;
    e.can.frame_um = {0,0,edge/2,edge/2};
    e.can.height_um = 1000;
    r = e.audit();
    REQUIRE(r.hits.size() == 1);
    CHECK(r.hits[0].family == CavityFamily::TE);
    CHECK(r.hits[0].m == 1);
    CHECK(r.hits[0].n == 1);
    CHECK(r.hits[0].p == 0);
    CHECK(r.hits[0].frequency_hz == Approx(5.8e9).epsilon(1e-13));
    e.can.cavity_er = 1;
    CHECK(e.audit().hits.empty());
}

TEST_CASE("Both polarizations, harmonics and higher indices are screened", "[rf_frontend]") {
    Enclosure e;
    e.can.frame_um = {0,0,10000,10000};
    e.can.height_um = 10000;
    const double f = 299792458e6 / 20000;
    const double f111 = f * std::sqrt(3.0), f410 = f * std::sqrt(17.0);
    e.can.bands = {{"second", f111 / 2 - 1, f111 / 2 + 1}, {"third", f410 / 3 - 1, f410 / 3 + 1}};
    const auto r = e.audit();
    bool te = false, tm = false, higher = false;
    for (const auto& h : r.hits) {
        if (h.band == "second" && h.harmonic == 2 && h.m == 1 && h.n == 1 && h.p == 1) {
            CHECK(h.frequency_hz == Approx(f111));
            if (h.family == CavityFamily::TE) te = true;
            else tm = true;
        }
        if (h.band == "third" && h.harmonic == 3 && h.m == 4 && h.n == 1 && h.p == 0) higher = true;
    }
    CHECK(te);
    CHECK(tm);
    CHECK(higher);
    valid_json(r.json());
    e.can.harmonics = 1;
    e.can.bands = {{"forbidden", f - 1, f + 1}};
    CHECK(e.audit().hits.empty());
    e.can.bands = {{"large", 1e12, 1e14}};
    CHECK(has(e.audit().findings, "mode_budget", true));
    e.can.cavity_er = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(e.audit(), std::invalid_argument);
}

}  // namespace
