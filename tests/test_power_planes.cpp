// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/cli.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

using namespace kr;
using namespace krtest;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Connectivity check that includes planned plane zones for plane-served nets.
bool plane_copper_connected(const Board& b, const RouteResult& r, int ni, bool existing = false) {
    struct Item {
        int layer;
        Shape shape;
        int pad;
    };
    std::vector<Item> items;
    const Net& net = b.nets[static_cast<std::size_t>(ni)];
    for (std::size_t k = 0; k < net.pads.size(); ++k)
        for (const auto& cs : b.pads[static_cast<std::size_t>(net.pads[k])].copper)
            items.push_back({cs.layer, cs.shape, static_cast<int>(k)});
    for (const auto& w : r.nets[static_cast<std::size_t>(ni)].wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), -1});
    for (const auto& v : r.nets[static_cast<std::size_t>(ni)].vias)
        items.push_back({-1, Shape::circle(v.pos, b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2), -1});
    if (existing) {
        for (const auto& fv : b.fixed_vias)
            if (fv.net == ni)
                items.push_back({-1, Shape::circle(fv.pos, b.vias[static_cast<std::size_t>(fv.padstack)].diameter / 2), -1});
    }
    for (const auto& pz : r.power_planes.zones)
        if (pz.net == ni && pz.outline_dsn.size() >= 3)
            items.push_back({pz.layer, Shape::polygon(pz.outline_dsn), -1});

    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int i) { return up[static_cast<std::size_t>(i)] == i ? i : up[static_cast<std::size_t>(i)] = find(up[static_cast<std::size_t>(i)]); };
    std::vector<int> first_shape(net.pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const std::size_t pk = static_cast<std::size_t>(items[i].pad);
        if (first_shape[pk] < 0) first_shape[pk] = static_cast<int>(i);
        else up[static_cast<std::size_t>(find(static_cast<int>(i)))] = find(first_shape[pk]);
    }
    for (std::size_t i = 0; i < items.size(); ++i)
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            const auto& a = items[i];
            const auto& c = items[j];
            if (a.layer >= 0 && c.layer >= 0 && a.layer != c.layer) continue;
            if (dist_shape_shape(a.shape, c.shape) <= 1e-3)
                up[static_cast<std::size_t>(find(static_cast<int>(i)))] = find(static_cast<int>(j));
        }
    int root = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const int f = find(static_cast<int>(i));
        if (root < 0) root = f;
        if (f != root) return false;
    }
    return true;
}

std::string render_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "test.ses", "test.dsn");
    return os.str();
}

// 4-layer board with GND + 3 split power rails (+3V3 left, +5V middle, +12V right) and signal nets.
BoardSpec four_layer_split_spec() {
    BoardSpec s;
    s.w = 48000;
    s.h = 24000;
    s.layers = 4;
    // GND pads across board (mix of THT and SMD)
    s.comps.push_back({"TP1", "G1", 6000, 6000});
    s.comps.push_back({"TP1", "G2", 24000, 6000});
    s.comps.push_back({"TP1", "G3", 42000, 6000});
    s.comps.push_back({"SMD1", "G4", 12000, 18000});
    s.comps.push_back({"SMD1", "G5", 36000, 18000});
    // +3V3 cluster on left (x = 6..12 mm)
    s.comps.push_back({"SMD1", "P3A", 6000, 12000});
    s.comps.push_back({"SMD1", "P3B", 10000, 12000});
    s.comps.push_back({"SMD1", "P3C", 8000, 16000});
    // +5V cluster in center (x = 22..26 mm)
    s.comps.push_back({"SMD1", "P5A", 22000, 12000});
    s.comps.push_back({"SMD1", "P5B", 26000, 12000});
    s.comps.push_back({"SMD1", "P5C", 24000, 16000});
    // +12V cluster on right (x = 38..42 mm)
    s.comps.push_back({"SMD1", "P12A", 38000, 12000});
    s.comps.push_back({"SMD1", "P12B", 42000, 12000});
    s.comps.push_back({"SMD1", "P12C", 40000, 16000});
    // Signal nets crossing between regions
    s.comps.push_back({"SMD2", "S1", 14000, 8000});
    s.comps.push_back({"SMD2", "S2", 32000, 8000});
    s.comps.push_back({"SMD2", "S3", 14000, 14000});
    s.comps.push_back({"SMD2", "S4", 32000, 14000});

    s.nets = {
        {"GND", {"G1-1", "G2-1", "G3-1", "G4-1", "G5-1"}},
        {"+3V3", {"P3A-1", "P3B-1", "P3C-1"}},
        {"+5V", {"P5A-1", "P5B-1", "P5C-1"}},
        {"+12V", {"P12A-1", "P12B-1", "P12C-1"}},
        {"SIG_A", {"S1-1", "S2-1"}},
        {"SIG_B", {"S1-2", "S2-2"}},
        {"SIG_C", {"S3-1", "S4-1"}},
        {"SIG_D", {"S3-2", "S4-2"}},
    };
    return s;
}

std::string sample_kicad_4layer(bool named_nets, double inner_cu_mm) {
    std::ostringstream o;
    o << "(kicad_pcb\n";
    o << "\t(version " << (named_nets ? 20260206 : 20240108) << ")\n";
    o << "\t(generator \"pcbnew\")\n";
    o << "\t(general (thickness 1.6))\n";
    o << "\t(layers\n";
    o << "\t\t(0 \"F.Cu\" signal)\n";
    o << "\t\t(4 \"In1.Cu\" signal)\n";
    o << "\t\t(6 \"In2.Cu\" signal)\n";
    o << "\t\t(2 \"B.Cu\" signal)\n";
    o << "\t\t(44 \"Edge.Cuts\" user)\n";
    o << "\t)\n";
    o << "\t(setup\n";
    o << "\t\t(stackup\n";
    o << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
    o << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (epsilon_r 4.5))\n";
    o << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness " << inner_cu_mm << "))\n";
    o << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.0) (epsilon_r 4.5))\n";
    o << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness " << inner_cu_mm << "))\n";
    o << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (epsilon_r 4.5))\n";
    o << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
    o << "\t\t)\n";
    o << "\t)\n";
    if (!named_nets) {
        o << "\t(net 0 \"\")\n";
        o << "\t(net 1 \"GND\")\n";
        o << "\t(net 2 \"+3V3\")\n";
        o << "\t(net 3 \"+5V\")\n";
        o << "\t(net 4 \"+12V\")\n";
        o << "\t(net 5 \"SIG_A\")\n";
        o << "\t(net 6 \"SIG_B\")\n";
        o << "\t(net 7 \"SIG_C\")\n";
        o << "\t(net 8 \"SIG_D\")\n";
    }
    o << "\t(footprint \"R_0603\"\n";
    o << "\t\t(layer \"F.Cu\")\n";
    o << "\t\t(at 10 -10)\n";
    o << "\t\t(property \"Reference\" \"R1\")\n";
    if (named_nets)
        o << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 1.0) (layers \"F.Cu\") (net \"GND\"))\n";
    else
        o << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 1.0) (layers \"F.Cu\") (net 1 \"GND\"))\n";
    o << "\t)\n";
    o << "\t(embedded_fonts no)\n";
    o << ")\n";
    return o.str();
}

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() / ("kr_planes_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

}  // namespace

TEST_CASE("power_planes: canonical rail auto-detection", "[power_planes]") {
    BoardSpec s;
    s.w = 40000;
    s.h = 20000;
    s.layers = 4;
    const std::vector<std::string> names = {
        "GND", "AGND", "DGND", "PGND", "VSS", "0V", "EARTH", "/Power/GND",
        "+3V3", "3V3", "+3.3V", "+5V", "5V", "+12V", "12V", "+24V", "VCC", "VDD", "VBAT", "VBUS", "VIN", "V3P3",
        "/Power/+1V8", "VCC_EN", "GND_DET", "5V_PG", "3V3_SW", "VDD_SENSE", "CLK", "SDA", "PWR_WIDE", "LONE_GND",
    };
    double x = 2000;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const int count = (names[i] == "LONE_GND") ? 1 : (names[i] == "PWR_WIDE" ? 4 : 2);
        std::vector<std::string> pins;
        for (int k = 0; k < count; ++k) {
            std::string ref = "U" + std::to_string(i) + "_" + std::to_string(k);
            s.comps.push_back({"SMD1", ref, x, 2000.0 + k * 2000.0});
            pins.push_back(ref + "-1");
        }
        s.nets.push_back({names[i], pins});
        x += 1100;
    }
    s.classes = "    (class Power PWR_WIDE (rule (width 500) (clearance 200)))\n";
    Board b = read_dsn(make_dsn(s));

    auto kind = [&](const std::string& name) { return classify_power_rail(b, b.net_index(name)); };
    for (const char* g : {"GND", "AGND", "DGND", "PGND", "VSS", "0V", "EARTH", "/Power/GND"})
        CHECK(kind(g) == PowerRailKind::Ground);
    for (const char* p : {"+3V3", "3V3", "+3.3V", "+5V", "5V", "+12V", "12V", "+24V", "VCC", "VDD", "VBAT", "VBUS", "VIN", "V3P3", "/Power/+1V8", "PWR_WIDE"})
        CHECK(kind(p) == PowerRailKind::Power);
    for (const char* sig : {"VCC_EN", "GND_DET", "5V_PG", "3V3_SW", "VDD_SENSE", "CLK", "SDA", "LONE_GND"})
        CHECK(kind(sig) == PowerRailKind::None);
    CHECK(classify_power_rail(b, -1) == PowerRailKind::None);
}

TEST_CASE("power_planes: explicit --plane spec parsing and validation", "[power_planes]") {
    PlaneSpec ps;
    std::string err;
    REQUIRE(parse_plane_spec("GND:In1.Cu", ps, err));
    CHECK(ps.net_name == "GND");
    CHECK(ps.layer_name == "In1.Cu");

    REQUIRE(parse_plane_spec(" /Power/+3V3 : In2.Cu ", ps, err));
    CHECK(ps.net_name == "/Power/+3V3");
    CHECK(ps.layer_name == "In2.Cu");

    CHECK_FALSE(parse_plane_spec("", ps, err));
    CHECK_FALSE(parse_plane_spec("GND", ps, err));
    CHECK_FALSE(parse_plane_spec(":In1.Cu", ps, err));
    CHECK_FALSE(parse_plane_spec("GND:", ps, err));

    std::vector<PlaneSpec> list;
    REQUIRE(parse_plane_specs_list("GND:In1.Cu,+3V3:In2.Cu,+5V:In2.Cu", list, err));
    REQUIRE(list.size() == 3);
    CHECK(list[0].net_name == "GND");
    CHECK(list[1].net_name == "+3V3");
    CHECK(list[2].layer_name == "In2.Cu");
    CHECK_FALSE(parse_plane_specs_list(" , ", list, err));
    CHECK_FALSE(parse_plane_specs_list("GND:In1.Cu,BADSPEC", list, err));
}

TEST_CASE("power_planes: format_kicad_zone deterministic UUIDv5 and round-trip", "[power_planes]") {
    const std::string u1 = deterministic_zone_uuid("GND", "In1.Cu", 0);
    const std::string u2 = deterministic_zone_uuid("GND", "In1.Cu", 0);
    const std::string u3 = deterministic_zone_uuid("GND", "In1.Cu", 1);
    const std::string u4 = deterministic_zone_uuid("+3V3", "In2.Cu", 0);
    CHECK(u1 == u2);
    CHECK(u1 != u3);
    CHECK(u1 != u4);
    REQUIRE(u1.size() == 36);
    CHECK(u1[14] == '5');  // RFC-4122 UUIDv5 version nibble
    CHECK((u1[19] == '8' || u1[19] == '9' || u1[19] == 'a' || u1[19] == 'b'));

    for (bool named : {false, true}) {
        KiCadPcb pcb = read_kicad_pcb(sample_kicad_4layer(named, 0.070));
        KiCadEditSet edits;

        KiCadZone z_gnd;
        z_gnd.name = "hr_gnd";
        z_gnd.net_name = "GND";
        z_gnd.layers = {"In1.Cu"};
        z_gnd.priority = 0;
        z_gnd.clearance_um = 200.0;
        z_gnd.min_thickness_um = 180.0;
        z_gnd.thermal_gap_um = 250.0;
        z_gnd.thermal_bridge_width_um = 320.0;
        z_gnd.connect_pads_mode = "thermal";
        z_gnd.hatch_pitch_um = 500.0;
        z_gnd.island_removal_mode = 0;
        z_gnd.outline_um = {{1000, -1000}, {47000, -1000}, {47000, -23000}, {1000, -23000}};
        edits.add_zones.push_back(z_gnd);

        KiCadZone z_solid = z_gnd;
        z_solid.name = "hr_3v3";
        z_solid.net_name = "+3V3";
        z_solid.layers = {"In2.Cu"};
        z_solid.priority = 2;
        z_solid.connect_pads_mode = "yes";
        z_solid.island_removal_mode = 2;
        edits.add_zones.push_back(z_solid);

        const std::string out_text = pcb.write_with_edits(edits);
        KiCadPcb reparsed = read_kicad_pcb(out_text);
        REQUIRE(reparsed.zones.size() == 2);

        const KiCadZone& r0 = reparsed.zones[0];
        CHECK(r0.name == "hr_gnd");
        CHECK(r0.net_name == "GND");
        REQUIRE(r0.layers.size() == 1);
        CHECK(r0.layers[0] == "In1.Cu");
        CHECK(r0.uuid == deterministic_zone_uuid("GND", "In1.Cu", 0));
        CHECK(r0.priority == 0);
        CHECK(std::abs(r0.clearance_um - 200.0) < 1e-3);
        CHECK(std::abs(r0.min_thickness_um - 180.0) < 1e-3);
        CHECK(std::abs(r0.thermal_gap_um - 250.0) < 1e-3);
        CHECK(std::abs(r0.thermal_bridge_width_um - 320.0) < 1e-3);
        CHECK(r0.connect_pads_mode == "thermal");
        CHECK(std::abs(r0.hatch_pitch_um - 500.0) < 1e-3);
        CHECK(r0.island_removal_mode == 0);
        REQUIRE(r0.outline_um.size() == 4);

        const KiCadZone& r1 = reparsed.zones[1];
        CHECK(r1.net_name == "+3V3");
        CHECK(r1.priority == 2);
        CHECK(r1.connect_pads_mode == "yes");
        CHECK(r1.island_removal_mode == 2);
    }
}

TEST_CASE("power_planes: 4-layer auto-planes with 3-rail split, zero overlap, copper_connected, 1t==8t", "[power_planes]") {
    Board b = read_dsn(make_dsn(four_layer_split_spec()));
    RouterOptions opt;
    opt.auto_planes = true;
    opt.threads = 1;
    opt.layer_copper_thickness_um = {{"In1.Cu", 70.0}, {"In2.Cu", 70.0}};

    RouteResult r1 = route_board(b, opt);
    REQUIRE(r1.power_planes.enabled);
    REQUIRE(r1.power_planes.zones.size() == 4);

    SECTION("The router also applies the split plane limit without a plan") {
        RouterOptions limited_opt;
        limited_opt.auto_planes = true;
        limited_opt.threads = 1;
        limited_opt.allow_split_planes = false;
        const auto single = route_board(b, limited_opt);
        REQUIRE(single.power_planes.zones.size() == 2);
        CHECK(single.power_planes.zones[0].layer != single.power_planes.zones[1].layer);
        CHECK(verify_routes(b, single, limited_opt).empty());
        CHECK(copper_connected(b, single, b.net_index("SIG_A")));
        limited_opt.auto_planes = false;
        limited_opt.plane_specs = {"+3V3:In2.Cu", "+5V:In2.Cu"};
        const auto limited = plan_power_planes(b, limited_opt);
        REQUIRE(limited.zones.size() == 1);
        CHECK(limited.zones[0].net_name == "+3V3");
        limited_opt.protected_nets = {"+3V3"};
        const auto unlocked = plan_power_planes(b, limited_opt);
        REQUIRE(unlocked.zones.size() == 1);
        CHECK(unlocked.zones[0].net_name == "+5V");
    }

    // Check GND whole-board plane on In1.Cu and 3 split rails on In2.Cu with 2 oz (70 um) stackup reporting.
    std::vector<const PlannedPlaneZone*> in2_zones;
    bool saw_gnd = false;
    for (const auto& pz : r1.power_planes.zones) {
        CHECK(pz.copper_thickness_um == 70.0);
        CHECK(pz.copper_thickness_source == "stackup");
        CHECK(pz.area_mm2 > 1.0);
        CHECK(pz.served_pads == pz.total_pads);
        if (pz.net_name == "GND") {
            saw_gnd = true;
            CHECK(pz.layer_name == "In1.Cu");
            CHECK(pz.topology == PlaneTopology::Whole);
            CHECK(pz.direct_pads == 3);  // 3 THT pads directly served
            CHECK(pz.via_tap_count >= 2);  // 2 SMD pads tapped via vias
        } else {
            CHECK(pz.layer_name == "In2.Cu");
            CHECK(pz.topology == PlaneTopology::Split);
            in2_zones.push_back(&pz);
        }
    }
    CHECK(saw_gnd);
    REQUIRE(in2_zones.size() == 3);

    // Exact clearance separation between every pair of split-plane polygons on In2.Cu.
    for (std::size_t i = 0; i < in2_zones.size(); ++i) {
        const Shape si = Shape::polygon(in2_zones[i]->outline_dsn);
        for (std::size_t j = i + 1; j < in2_zones.size(); ++j) {
            const Shape sj = Shape::polygon(in2_zones[j]->outline_dsn);
            const double gap = dist_shape_shape(si, sj);
            CHECK(gap >= 200.0 + opt.clearance_margin_um);
        }
    }

    // Zero verifier violations and 100% connectivity on all signal AND power nets.
    CHECK(verify_routes(b, r1, opt).empty());
    CHECK(r1.connections_routed == r1.connections);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const std::string& nm = b.nets[ni].name;
        if (nm.rfind("SIG_", 0) == 0) {
            CHECK(copper_connected(b, r1, static_cast<int>(ni)));
        } else {
            CHECK(plane_copper_connected(b, r1, static_cast<int>(ni)));
        }
    }

    // 1t == 8t determinism check (exact .ses, expansions, and zone report).
    RouterOptions opt8 = opt;
    opt8.threads = 8;
    RouteResult r8 = route_board(b, opt8);
    CHECK(render_ses(b, r1) == render_ses(b, r8));
    CHECK(r1.expansions == r8.expansions);
    REQUIRE(r1.power_planes.zones.size() == r8.power_planes.zones.size());
    for (std::size_t i = 0; i < r1.power_planes.zones.size(); ++i) {
        CHECK(r1.power_planes.zones[i].net_name == r8.power_planes.zones[i].net_name);
        CHECK(r1.power_planes.zones[i].outline_dsn.size() == r8.power_planes.zones[i].outline_dsn.size());
    }
}

TEST_CASE("power_planes: outside split-plane pad routes cleanly into its zone", "[power_planes]") {
    BoardSpec s = four_layer_split_spec();
    // Place an extra +3V3 SMD pad AND a +3V3 THT pad far over on the +12V side of the board!
    s.comps.push_back({"SMD1", "P3_FAR_SMD", 44000, 18000});
    s.comps.push_back({"TP1", "P3_FAR_THT", 44000, 10000});
    for (auto& n : s.nets) {
        if (n.name == "+3V3") {
            n.pins.push_back("P3_FAR_SMD-1");
            n.pins.push_back("P3_FAR_THT-1");
        }
    }
    Board b = read_dsn(make_dsn(s));
    RouterOptions opt;
    opt.auto_planes = true;
    opt.threads = 1;
    RouteResult res = route_board(b, opt);

    CHECK(verify_routes(b, res, opt).empty());
    CHECK(res.connections_routed == res.connections);
    const int p3_idx = b.net_index("+3V3");
    REQUIRE(p3_idx >= 0);
    CHECK(plane_copper_connected(b, res, p3_idx));

    // Confirm +3V3 recorded outside pads and served all of them.
    bool checked_p3 = false;
    for (const auto& pz : res.power_planes.zones) {
        if (pz.net_name == "+3V3") {
            checked_p3 = true;
            CHECK(pz.outside_pads >= 1);
            CHECK(pz.served_pads == pz.total_pads);
        }
    }
    CHECK(checked_p3);
}

TEST_CASE("power_planes: --plane-share reduces vias and recognizes existing stitching vias", "[power_planes]") {
    BoardSpec s;
    s.w = 30000;
    s.h = 20000;
    s.layers = 4;
    // Cluster of 6 GND SMD pads on F.Cu spaced 1.5 mm apart, plus 2 THT GND pads and 1 signal net.
    for (int i = 0; i < 6; ++i) {
        s.comps.push_back({"SMD1", "C" + std::to_string(i + 1), 6000.0 + (i % 3) * 1500.0, 6000.0 + (i / 3) * 1500.0});
    }
    s.comps.push_back({"TP1", "G1", 24000, 6000});
    s.comps.push_back({"SMD2", "R1", 10000, 14000});
    s.comps.push_back({"SMD2", "R2", 20000, 14000});
    s.nets = {
        {"GND", {"C1-1", "C2-1", "C3-1", "C4-1", "C5-1", "C6-1", "G1-1"}},
        {"SIG", {"R1-1", "R2-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    RouterOptions dedicated;
    dedicated.plane_specs = {"GND:In1.Cu"};
    dedicated.plane_share_um = 0.0;
    dedicated.threads = 1;
    RouteResult r_ded = route_board(b, dedicated);
    CHECK(verify_routes(b, r_ded, dedicated).empty());
    CHECK(plane_copper_connected(b, r_ded, b.net_index("GND")));
    CHECK(copper_connected(b, r_ded, b.net_index("SIG")));

    RouterOptions shared = dedicated;
    shared.plane_share_um = 2500.0;
    RouteResult r_shr = route_board(b, shared);
    CHECK(verify_routes(b, r_shr, shared).empty());
    CHECK(plane_copper_connected(b, r_shr, b.net_index("GND")));
    CHECK(copper_connected(b, r_shr, b.net_index("SIG")));

    const int gnd_i = b.net_index("GND");
    CHECK(r_shr.nets[static_cast<std::size_t>(gnd_i)].vias.size() <
          r_ded.nets[static_cast<std::size_t>(gnd_i)].vias.size());
    REQUIRE(r_shr.power_planes.zones.size() == 1);
    CHECK(r_shr.power_planes.zones[0].shared_via_count > 0);
    CHECK(r_shr.power_planes.zones[0].copper_thickness_source == "default");
    CHECK(r_shr.power_planes.zones[0].copper_thickness_um == 17.5);  // 0.5 oz inner default fallback per W1 contract

    // P1-6: Solid-connect net (--plane-solid-nets GND) controls KiCad zone pad-connection style ONLY;
    // small non-high-current pads still share plane vias under --plane-share R!
    RouterOptions solid = shared;
    solid.plane_solid_nets = {"GND"};
    RouteResult r_sol = route_board(b, solid);
    CHECK(verify_routes(b, r_sol, solid).empty());
    REQUIRE(r_sol.power_planes.zones.size() == 1);
    CHECK(r_sol.power_planes.zones[0].connect_pads_mode == "yes");
    CHECK(r_sol.nets[static_cast<std::size_t>(gnd_i)].vias.size() <
          r_ded.nets[static_cast<std::size_t>(gnd_i)].vias.size());
    CHECK(r_sol.power_planes.zones[0].shared_via_count > 0);

    // Existing fixed stitching via inside the zone is recognized as a shared tap when --plane-share > 0.
    BoardSpec s_stitch = s;
    s_stitch.wiring = "    (via \"Via[0-3]_600:300_um\" 7500 5000 (net GND))\n";
    Board b_stitch = read_dsn(make_dsn(s_stitch));
    RouteResult r_st = route_board(b_stitch, shared);
    CHECK(verify_routes(b_stitch, r_st, shared).empty());
    CHECK(plane_copper_connected(b_stitch, r_st, b_stitch.net_index("GND"), /*existing=*/true));
}

TEST_CASE("power_planes: local pour, 6-layer assignment, 2-layer handling, and non-rectangular outline", "[power_planes]") {
    // 1. P2-7: 2-layer board with --auto-planes emits a safe B.Cu GND pour; explicit --plane GND:B.Cu works.
    BoardSpec s2;
    s2.w = 30000;
    s2.h = 20000;
    s2.layers = 2;
    s2.comps = {{"TP1", "G1", 5000, 5000}, {"SMD1", "G2", 15000, 5000}, {"SMD1", "A1", 5000, 15000}, {"SMD1", "A2", 25000, 15000}};
    s2.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"A1-1", "A2-1"}}};
    Board b2 = read_dsn(make_dsn(s2));
    {
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(b2, opt);
        CHECK(plan.enabled);
        REQUIRE(plan.zones.size() == 1);
        CHECK(plan.zones[0].net_name == "GND");
        CHECK(plan.zones[0].layer_name == "B.Cu");
        CHECK(plan.zones[0].auto_outer_pour);
    }
    {
        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b2, opt);
        CHECK(verify_routes(b2, res, opt).empty());
        REQUIRE(res.power_planes.zones.size() == 1);
        CHECK(res.power_planes.zones[0].layer_name == "B.Cu");
        CHECK(copper_connected(b2, res, b2.net_index("SIG")));
        CHECK(plane_copper_connected(b2, res, b2.net_index("GND")));
    }

    // 2. Local pour on a compact outer-layer power rail.
    BoardSpec sloc;
    sloc.w = 60000;
    sloc.h = 40000;
    sloc.layers = 4;
    sloc.comps = {{"SMD1", "V1", 10000, 10000}, {"SMD1", "V2", 12500, 10000}, {"SMD1", "V3", 11000, 12000}};
    sloc.nets = {{"+5V", {"V1-1", "V2-1", "V3-1"}}};
    Board bloc = read_dsn(make_dsn(sloc));
    {
        RouterOptions opt;
        opt.plane_specs = {"+5V:B.Cu"};
        auto plan = plan_power_planes(bloc, opt);
        REQUIRE(plan.zones.size() == 1);
        CHECK(plan.zones[0].topology == PlaneTopology::Local);
        CHECK(plan.zones[0].area_mm2 < 60.0 * 40.0 * 0.25);
    }

    // 3. 6-layer board auto-planes uses In1.Cu..In4.Cu.
    BoardSpec s6 = four_layer_split_spec();
    s6.layers = 6;
    s6.comps.push_back({"TP1", "AG1", 8000, 4000});
    s6.comps.push_back({"TP1", "AG2", 40000, 4000});
    s6.nets.push_back({"AGND", {"AG1-1", "AG2-1"}});
    Board b6 = read_dsn(make_dsn(s6));
    {
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(b6, opt);
        CHECK(plan.zones.size() >= 4);
        std::set<std::string> layers_used;
        for (const auto& z : plan.zones) layers_used.insert(z.layer_name);
        CHECK(layers_used.count("In1.Cu") == 1);
        CHECK(layers_used.count("In4.Cu") == 1);
    }

    // 4. Non-rectangular L-shaped board outline with a board cutout.
    Board b_l = read_dsn(make_dsn(four_layer_split_spec()));
    b_l.boundaries = {{{0, 0}, {48000, 0}, {48000, 12000}, {24000, 12000}, {24000, 24000}, {0, 24000}}};
    b_l.cutouts = {Shape::polygon({{14000, 4000}, {18000, 4000}, {18000, 8000}, {14000, 8000}})};
    {
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu"};
        auto plan = plan_power_planes(b_l, opt);
        REQUIRE(plan.zones.size() == 1);
        CHECK(plan.zones[0].outline_dsn.size() >= 6);  // L-shaped rectilinear polygon
        CHECK(plan.zones[0].area_mm2 > 200.0);
    }

    // 5. Error/edge notes: 1-layer board, unknown --plane net/layer, malformed spec, no-outline fallback,
    //    and board with only GND rails (no power rails) + secondary GND on In2.Cu.
    {
        BoardSpec s1;
        s1.layers = 1;
        s1.with_via = false;
        s1.comps = {{"SMD1", "A1", 5000, 5000}, {"SMD1", "A2", 15000, 5000}};
        s1.nets = {{"GND", {"A1-1", "A2-1"}}};
        Board b1 = read_dsn(make_dsn(s1));
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(b1, opt);
        CHECK(plan.zones.empty());
        CHECK(!plan.notes.empty());
    }
    {
        Board b = read_dsn(make_dsn(four_layer_split_spec()));
        RouterOptions opt;
        opt.plane_specs = {"BADSPEC", "NO_SUCH_NET:In1.Cu", "GND:NO_SUCH_LAYER"};
        auto plan = plan_power_planes(b, opt);
        CHECK(plan.zones.empty());
        CHECK(plan.notes.size() >= 3);
    }
    {
        // Board with no boundaries (fallback outline from pad bbox) and two GND rails only.
        BoardSpec sg;
        sg.w = 30000;
        sg.h = 20000;
        sg.layers = 4;
        sg.comps = {{"TP1", "G1", 4000, 4000}, {"TP1", "G2", 26000, 16000},
                    {"TP1", "A1", 10000, 10000}, {"TP1", "A2", 20000, 10000}};
        sg.nets = {{"GND", {"G1-1", "G2-1"}}, {"AGND", {"A1-1", "A2-1"}}};
        Board bg = read_dsn(make_dsn(sg));
        bg.boundaries.clear();
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(bg, opt);
        CHECK(plan.zones.size() == 2);
    }
}

TEST_CASE("power_planes: default-off byte-identity invariant", "[power_planes]") {
    Board b = read_dsn(make_dsn(four_layer_split_spec()));
    RouterOptions opt_a, opt_b;
    opt_a.threads = 1;
    opt_b.threads = 4;
    RouteResult ra = route_board(b, opt_a);
    RouteResult rb = route_board(b, opt_b);
    CHECK_FALSE(ra.power_planes.enabled);
    CHECK(ra.power_planes.zones.empty());
    CHECK(render_ses(b, ra) == render_ses(b, rb));
    CHECK(ra.expansions == rb.expansions);
}

TEST_CASE("power_planes: CLI --auto-planes, --pcb-in, --pcb-out, --report, and usage errors", "[power_planes][cli]") {
    TempDir d("cli");
    const std::string dsn_path = d.write("board.dsn", make_dsn(four_layer_split_spec()));
    const std::string pcb_in_path = d.write("board.kicad_pcb", sample_kicad_4layer(/*named_nets=*/true, 0.070));
    const std::string ses_path = d.at("board.ses");
    const std::string pcb_out_path = d.at("board.routed.kicad_pcb");
    const std::string rep_path = d.at("board.report.json");

    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        int code = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
    };

    // Usage errors
    CHECK(std::get<0>(run({"--plane"})) == kExitUsage);
    CHECK(std::get<0>(run({"--plane", "BADSPEC"})) == kExitUsage);
    CHECK(std::get<0>(run({"--plane-share", "-5"})) == kExitUsage);
    CHECK(std::get<0>(run({"--plane-solid-nets"})) == kExitUsage);
    CHECK(std::get<0>(run({"--pcb-in"})) == kExitUsage);
    CHECK(std::get<0>(run({"--pcb-out"})) == kExitUsage);
    CHECK(std::get<0>(run({"--input", dsn_path, "--output", ses_path, "--pcb-out", pcb_out_path})) == kExitUsage);
    CHECK(std::get<0>(run({"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_in_path, "--pcb-out", d.at("bad.txt")})) == kExitUsage);
    CHECK(std::get<0>(run({"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_in_path, "--pcb-out", pcb_in_path})) == kExitUsage);

    // Full end-to-end CLI run with --auto-planes + --plane-share + --plane-solid-nets + --pcb-in + --pcb-out + --report
    auto [code, out, err] = run({
        "--input", dsn_path,
        "--output", ses_path,
        "--auto-planes",
        "--plane-share", "1500",
        "--plane-solid-nets", "GND",
        "--pcb-in", pcb_in_path,
        "--pcb-out", pcb_out_path,
        "--report", rep_path,
        "--threads", "1",
    });
    INFO(err);
    CHECK(code == kExitOk);
    REQUIRE(fs::exists(ses_path));
    REQUIRE(fs::exists(pcb_out_path));
    REQUIRE(fs::exists(rep_path));

    // Verify lossless native .kicad_pcb output parses cleanly and preserves untouched footprint verbatim.
    KiCadPcb routed_pcb = read_kicad_pcb_file(pcb_out_path);
    CHECK(routed_pcb.footprints.size() == 1);
    CHECK(routed_pcb.footprints[0].reference == "R1");
    CHECK(routed_pcb.zones.size() == 4);
    CHECK(!routed_pcb.segments.empty());
    CHECK(!routed_pcb.vias.empty());

    // Check GND zone emitted with solid pad connection (connect_pads yes).
    bool saw_solid_gnd = false;
    for (const auto& z : routed_pcb.zones) {
        if (z.net_name == "GND") {
            saw_solid_gnd = (z.connect_pads_mode == "yes");
        }
    }
    CHECK(saw_solid_gnd);

    // Verify JSON report includes power_planes with 2 oz (70.000 um) stackup copper thickness.
    std::ifstream rf(rep_path);
    std::string rjson((std::istreambuf_iterator<char>(rf)), {});
    CHECK_THAT(rjson, ContainsSubstring("\"power_planes\""));
    CHECK_THAT(rjson, ContainsSubstring("\"copper_thickness_um\": 70.000"));
    CHECK_THAT(rjson, ContainsSubstring("\"copper_thickness_source\": \"stackup\""));
    CHECK_THAT(rjson, ContainsSubstring("\"topology\": \"whole\""));
    CHECK_THAT(rjson, ContainsSubstring("\"topology\": \"split\""));
}

TEST_CASE("power_planes: net-current and currents-file JSON parsers", "[power_planes][current_sizing]") {
    NetCurrentSpec sp;
    std::string err;
    REQUIRE(parse_net_current_spec("+5V:3.0A", sp, err));
    CHECK(sp.net == "+5V");
    CHECK(sp.current_a == 3.0);
    CHECK(sp.temp_rise_c == 0.0);

    REQUIRE(parse_net_current_spec("+12V:5.0A@20C", sp, err));
    CHECK(sp.net == "+12V");
    CHECK(sp.current_a == 5.0);
    CHECK(sp.temp_rise_c == 20.0);

    REQUIRE(parse_net_current_spec(" /Power/VBAT : 2.5a@15K ", sp, err));
    CHECK(sp.net == "/Power/VBAT");
    CHECK(sp.current_a == 2.5);
    CHECK(sp.temp_rise_c == 15.0);

    CHECK_FALSE(parse_net_current_spec("", sp, err));
    CHECK_FALSE(parse_net_current_spec("NO_COLON", sp, err));
    CHECK_FALSE(parse_net_current_spec(":3.0A", sp, err));
    CHECK_FALSE(parse_net_current_spec("+5V:", sp, err));
    CHECK_FALSE(parse_net_current_spec("+5V:-2A", sp, err));
    CHECK_FALSE(parse_net_current_spec("+5V:abc", sp, err));
    CHECK_FALSE(parse_net_current_spec("+5V:3.0A@0C", sp, err));
    CHECK_FALSE(parse_net_current_spec("+5V:3.0A@200C", sp, err));

    // Flat JSON map
    {
        auto r = parse_currents_json(R"({"+5V": 3.0, "+12V": "5.0A@20C", "GND": {"current_a": 4.0, "temp_rise_c": 15.0, "ambient_temp_c": 30.0}})");
        REQUIRE(r.ok);
        REQUIRE(r.specs.size() == 3);
        CHECK(r.specs[0].net == "+5V");
        CHECK(r.specs[0].current_a == 3.0);
        CHECK(r.specs[1].net == "+12V");
        CHECK(r.specs[1].current_a == 5.0);
        CHECK(r.specs[1].temp_rise_c == 20.0);
        CHECK(r.specs[2].net == "GND");
        CHECK(r.specs[2].current_a == 4.0);
        CHECK(r.specs[2].temp_rise_c == 15.0);
        CHECK(r.specs[2].ambient_temp_c == 30.0);
    }

    // Structured JSON with nets + per-connection demands
    {
        auto r = parse_currents_json(R"({
            "temp_rise_c": 12.0,
            "ambient_temp_c": 25.0,
            "nets": {"+3V3": 1.5},
            "connections": [
                {"net": "+5V", "from": "J1-1", "to": "U1-1", "current_a": 3.0, "temp_rise_c": 10.0}
            ]
        })");
        REQUIRE(r.ok);
        REQUIRE(r.default_temp_rise_c.has_value());
        CHECK(*r.default_temp_rise_c == 12.0);
        REQUIRE(r.specs.size() == 2);
        CHECK(r.specs[0].net == "+3V3");
        CHECK(r.specs[0].temp_rise_c == 12.0);
        CHECK(r.specs[1].net == "+5V");
        CHECK(r.specs[1].from_pin == "J1-1");
        CHECK(r.specs[1].to_pin == "U1-1");
        CHECK(r.specs[1].temp_rise_c == 10.0);
    }

    // Malformed JSON cases
    CHECK_FALSE(parse_currents_json("").ok);
    CHECK_FALSE(parse_currents_json("[]").ok);
    CHECK_FALSE(parse_currents_json("{bad}").ok);
    CHECK_FALSE(parse_currents_json(R"({"+5V": -1.0})").ok);
    CHECK_FALSE(parse_currents_json(R"({"+5V": true})").ok);
    CHECK_FALSE(parse_currents_json(R"({"temp_rise_c": 0})").ok);
    CHECK_FALSE(parse_currents_json(R"({"nets": []})").ok);
    CHECK_FALSE(parse_currents_json(R"({"connections": {}} )").ok);
    CHECK_FALSE(parse_currents_json(R"({"connections": [{"net": "+5V", "current_a": -2}]})").ok);
    CHECK_FALSE(parse_currents_json(R"({"+5V": {"current_a": "bad"}})").ok);
    CHECK_FALSE(parse_currents_json(R"({"+5V": 1.0} trailing)").ok);
    CHECK_FALSE(parse_currents_json(R"({"unterminated)").ok);
}

TEST_CASE("power_planes: IPC-2152 2 oz vs 1 oz vs 0.5 oz trace width sizing, DRC clean, copper_connected", "[power_planes][current_sizing]") {
    BoardSpec s;
    s.w = 40000;
    s.h = 30000;
    s.layers = 2;
    s.comps = {
        {"TP1", "J1", 6000, 15000},
        {"TP1", "U1", 34000, 15000},
        {"SMD1", "R1", 10000, 6000},
        {"SMD1", "R2", 30000, 6000},
    };
    s.nets = {
        {"+5V", {"J1-1", "U1-1"}},
        {"SIG", {"R1-1", "R2-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    auto route_with_copper = [&](double thickness_um) {
        RouterOptions opt;
        opt.threads = 1;
        opt.temp_rise_c = 10.0;
        opt.net_currents = {{"+5V", 3.0, 0.0, 25.0, "", ""}};
        opt.layer_copper_thickness_um = {{"F.Cu", thickness_um}, {"B.Cu", thickness_um}};
        RouteResult res = route_board(b, opt);
        REQUIRE(verify_routes(b, res, opt).empty());
        REQUIRE(res.connections_routed == res.connections);
        CHECK(copper_connected(b, res, b.net_index("+5V")));
        CHECK(copper_connected(b, res, b.net_index("SIG")));
        REQUIRE(res.current_sizing.enabled);
        REQUIRE(res.current_sizing.entries.size() == 1);
        return res;
    };

    const RouteResult r_2oz = route_with_copper(70.0);
    const RouteResult r_1oz = route_with_copper(35.0);
    const RouteResult r_half = route_with_copper(17.5);

    const auto& e2 = r_2oz.current_sizing.entries[0];
    const auto& e1 = r_1oz.current_sizing.entries[0];
    const auto& eh = r_half.current_sizing.entries[0];

    CHECK(e2.status == "pass");
    CHECK(e1.status == "pass");
    CHECK(eh.status == "pass");
    CHECK(e2.thickness_source == "stackup");
    CHECK(e1.thickness_source == "stackup");
    CHECK(eh.thickness_source == "stackup");
    CHECK(e2.copper_thickness_um == 70.0);
    CHECK(e1.copper_thickness_um == 35.0);
    CHECK(eh.copper_thickness_um == 17.5);
    // Strictly narrower on 2 oz than 1 oz, and strictly narrower on 1 oz than 0.5 oz!
    CHECK(e2.required_width_um < e1.required_width_um);
    CHECK(e1.required_width_um < eh.required_width_um);
    CHECK(e2.effective_width_um < e1.effective_width_um);
    CHECK(e1.effective_width_um < eh.effective_width_um);
    CHECK(e2.ampacity_margin >= 1.0);
    CHECK(e1.ampacity_margin >= 1.0);
    CHECK(eh.ampacity_margin >= 1.0);
    CHECK(e2.required_vias >= 1);
    CHECK(e2.prefer_plane);

    // Signal net without declared current keeps default 250 um width!
    const int sig_i = b.net_index("SIG");
    REQUIRE(sig_i >= 0);
    REQUIRE(!r_1oz.nets[static_cast<std::size_t>(sig_i)].wires.empty());
    CHECK(r_1oz.nets[static_cast<std::size_t>(sig_i)].wires[0].width == 250.0);

    // Default-fallback flagging when stackup omits copper thickness:
    RouterOptions opt_def;
    opt_def.threads = 1;
    opt_def.net_currents = {{"+5V", 3.0, 0.0, 25.0, "", ""}};
    RouteResult r_def = route_board(b, opt_def);
    REQUIRE(r_def.current_sizing.enabled);
    REQUIRE(r_def.current_sizing.entries.size() == 1);
    CHECK(r_def.current_sizing.entries[0].thickness_source == "default");
    CHECK(r_def.current_sizing.entries[0].copper_thickness_um == 35.0);
}

TEST_CASE("power_planes: current-aware parallel power vias and --stitch-spacing-mm bridging 2 GND planes", "[power_planes][current_sizing]") {
    BoardSpec s;
    s.w = 36000;
    s.h = 24000;
    s.layers = 4;
    s.comps = {
        {"TP1", "G1", 5000, 5000},
        {"TP1", "G2", 31000, 5000},
        {"SMD1", "G3", 18000, 18000},
        {"SMD1", "P1", 8000, 12000},
        {"SMD1", "P2", 28000, 12000},
        {"SMD1", "S1", 10000, 6000},
        {"SMD1", "S2", 26000, 18000},
    };
    s.nets = {
        {"GND", {"G1-1", "G2-1", "G3-1"}},
        {"+5V", {"P1-1", "P2-1"}},
        {"SIG", {"S1-1", "S2-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    // 1. High-current +5V plane net (5.0 A) triggers parallel power vias (> 1 via per tap where room allows).
    {
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "+5V:In2.Cu"};
        opt.net_currents = {{"+5V", 5.0, 10.0, 25.0, "", ""}};
        opt.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"In1.Cu", 70.0}, {"In2.Cu", 70.0}, {"B.Cu", 35.0}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(plane_copper_connected(b, res, b.net_index("GND")));
        CHECK(plane_copper_connected(b, res, b.net_index("+5V")));
        CHECK(copper_connected(b, res, b.net_index("SIG")));

        const auto* p5_zone = [&]() -> const PlannedPlaneZone* {
            for (const auto& z : res.power_planes.zones)
                if (z.net_name == "+5V") return &z;
            return nullptr;
        }();
        REQUIRE(p5_zone != nullptr);
        CHECK(p5_zone->required_vias >= 2);
        CHECK(p5_zone->parallel_vias_added >= 1);
        CHECK(p5_zone->via_tap_count >= 3);

        // Current sizing report includes resolved +5V and unresolved GND (no declared current).
        REQUIRE(res.current_sizing.enabled);
        bool saw_p5 = false, saw_gnd_unres = false;
        for (const auto& e : res.current_sizing.entries) {
            if (e.net == "+5V") {
                saw_p5 = true;
                CHECK(e.has_declared_current);
                CHECK(e.routing_choice == "plane");
                CHECK(e.required_vias >= 2);
                CHECK(e.placed_vias >= 3);
                // Honest off-layer stub check (Thread #12): narrow F.Cu fan-out stub cannot carry 5 A
                CHECK(e.effective_width_um > 0.0);
                CHECK(e.effective_width_um < e.required_width_um);
                CHECK(e.status == "fail");
                CHECK(e.ampacity_margin < 1.0);
                CHECK(e.copper_thickness_um == 70.0);
                CHECK(e.thickness_source == "stackup");
            } else if (e.net == "GND") {
                saw_gnd_unres = true;
                CHECK_FALSE(e.has_declared_current);
                CHECK(e.status == "unresolved");
            }
        }
        CHECK(saw_p5);
        CHECK(saw_gnd_unres);
    }

    // 2. --stitch-spacing-mm bridges two GND plane layers (In1.Cu and In2.Cu) cleanly with 0 verifier violations.
    {
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "GND:In2.Cu"};
        opt.stitch_spacing_mm = 6.0;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.stitching_vias_placed >= 4);
        CHECK(res.current_sizing.stitching_vias_placed == res.power_planes.stitching_vias_placed);
        CHECK(plane_copper_connected(b, res, b.net_index("GND")));
        CHECK(copper_connected(b, res, b.net_index("+5V")));
        CHECK(copper_connected(b, res, b.net_index("SIG")));

        // Determinism check: 1t == 4t
        RouterOptions opt4 = opt;
        opt4.threads = 4;
        RouteResult r4 = route_board(b, opt4);
        CHECK(render_ses(b, res) == render_ses(b, r4));
        CHECK(res.power_planes.stitching_vias_placed == r4.power_planes.stitching_vias_placed);
    }
}

TEST_CASE("power_planes: --obstacle-zones routes signal cleanly around pre-existing foreign pour zone", "[power_planes]") {
    BoardSpec s;
    s.w = 36000;
    s.h = 24000;
    s.layers = 2;
    s.comps = {
        {"SMD1", "S1", 4000, 12000},
        {"SMD1", "S2", 32000, 12000},
        {"TP1", "G1", 18000, 12000},
        {"TP1", "G2", 18000, 4000},
    };
    s.nets = {
        {"SIG", {"S1-1", "S2-1"}},
        {"GND", {"G1-1", "G2-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    // Add a pre-existing GND copper pour block on F.Cu right between S1 and S2 (x = 12..24 mm, y = 8..16 mm).
    Plane block;
    block.net = b.net_index("GND");
    block.layer = 0;  // F.Cu
    block.outline = {{12000, 8000}, {24000, 8000}, {24000, 16000}, {12000, 16000}};
    b.planes.push_back(block);

    RouterOptions opt;
    opt.obstacle_zones = true;
    opt.skip_nets = {"GND"};
    opt.threads = 1;
    RouteResult res = route_board(b, opt);
    CHECK(verify_routes(b, res, opt).empty());
    const int sig_i = b.net_index("SIG");
    REQUIRE(sig_i >= 0);
    CHECK(copper_connected(b, res, sig_i));

    // Verify NO routed segment of SIG on F.Cu intersects or violates clearance against the kept GND pour polygon!
    const Shape pour_shape = Shape::polygon(block.outline);
    for (const RoutedWire& w : res.nets[static_cast<std::size_t>(sig_i)].wires) {
        if (w.layer != 0) continue;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * w.width);
            CHECK(dist_shape_shape(seg, pour_shape) >= b.default_clearance);
        }
    }
}

TEST_CASE("power_planes: CLI --net-current, --currents-file, --temp-rise-c, --stitch-spacing-mm, --obstacle-zones", "[power_planes][cli][current_sizing]") {
    TempDir d("cli_w3");
    const std::string dsn_path = d.write("board.dsn", make_dsn(four_layer_split_spec()));
    const std::string pcb_in_path = d.write("board.kicad_pcb", sample_kicad_4layer(/*named_nets=*/true, 0.070));
    const std::string cur_path = d.write("currents.json", R"({
        "temp_rise_c": 10.0,
        "nets": {"+5V": 3.0, "GND": "4.0A@15C"}
    })");
    const std::string bad_cur_path = d.write("bad_currents.json", "{not_json");
    const std::string ses_path = d.at("board.ses");
    const std::string rep_path = d.at("board.report.json");

    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        int code = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
    };

    // Usage errors
    CHECK(std::get<0>(run({"--net-current"})) == kExitUsage);
    CHECK(std::get<0>(run({"--net-current", "BAD"})) == kExitUsage);
    CHECK(std::get<0>(run({"--currents-file"})) == kExitUsage);
    CHECK(std::get<0>(run({"--temp-rise-c", "0"})) == kExitUsage);
    CHECK(std::get<0>(run({"--stitch-spacing-mm", "-1"})) == kExitUsage);
    CHECK(std::get<0>(run({"--input", dsn_path, "--output", ses_path, "--currents-file", bad_cur_path})) == kExitUsage);
    CHECK(std::get<0>(run({"--input", dsn_path, "--output", ses_path, "--currents-file", d.at("missing.json")})) == kExitError);

    // Full CLI run exercising all W3 flags + JSON report schema
    auto [code, out, err] = run({
        "--input", dsn_path,
        "--output", ses_path,
        "--auto-planes",
        "--currents-file", cur_path,
        "--net-current", "+12V:2.5A@20C",
        "--temp-rise-c", "10",
        "--stitch-spacing-mm", "8",
        "--obstacle-zones",
        "--pcb-in", pcb_in_path,
        "--report", rep_path,
        "--threads", "1",
    });
    INFO(err);
    CHECK(code == kExitOk);
    REQUIRE(fs::exists(rep_path));
    std::ifstream rf(rep_path);
    std::string rjson((std::istreambuf_iterator<char>(rf)), {});
    CHECK_THAT(rjson, ContainsSubstring("\"current_sizing\""));
    CHECK_THAT(rjson, ContainsSubstring("\"copper_thickness_um\": 70.000"));
    CHECK_THAT(rjson, ContainsSubstring("\"thickness_source\": \"stackup\""));
    CHECK_THAT(rjson, ContainsSubstring("\"required_width_um\""));
    CHECK_THAT(rjson, ContainsSubstring("\"effective_width_um\""));
    CHECK_THAT(rjson, ContainsSubstring("\"required_vias\""));
    CHECK_THAT(rjson, ContainsSubstring("\"ampacity_margin\""));
    CHECK_THAT(rjson, ContainsSubstring("\"unresolved\""));
}

TEST_CASE("power_planes: W3 edge cases (high-current auto-plane promotion, pcb-in obstacle zones, return vias, unresolved currents)", "[power_planes][cli][current_sizing]") {
    // 1. Auto-planes promotes a non-standard-named high-current net (MOTOR_BUS: 4.0A) via should_prefer_plane(),
    //    and reports unresolved status for unknown/out-of-range declared currents.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 5000, 5000}, {"TP1", "G2", 31000, 5000},
            {"SMD1", "M1", 10000, 14000}, {"SMD1", "M2", 26000, 14000},
            {"SMD1", "S1", 8000, 18000}, {"SMD1", "S2", 28000, 18000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"MOTOR_BUS", {"M1-1", "M2-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.auto_planes = true;
        opt.net_currents = {
            {"MOTOR_BUS", 4.0, 0.0, 25.0, "M1-1", "M2-1"},
            {"NO_SUCH_NET", 2.0, 0.0, 25.0, "", ""},
            {"SIG", 99.0, 10.0, 25.0, "", ""},  // exceeds 50 A IPC-2152 valid range -> unresolved
        };
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        bool promoted = false;
        for (const auto& z : res.power_planes.zones) {
            if (z.net_name == "MOTOR_BUS") promoted = true;
        }
        CHECK(promoted);
        int unres_count = 0;
        for (const auto& e : res.current_sizing.entries) {
            if (e.status == "unresolved") ++unres_count;
        }
        CHECK(unres_count >= 2);
    }

    // 2. Ground return vias placed beside foreign signal layer transitions when --stitch-spacing-mm > 0.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 4000, 4000}, {"TP1", "G2", 32000, 20000},
            {"SMD1", "A1", 8000, 12000}, {"SMD1", "A2", 28000, 12000},
            {"SMD1", "B1", 18000, 4000}, {"SMD1", "B2", 18000, 20000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG_H", {"A1-1", "A2-1"}},
            {"SIG_V", {"B1-1", "B2-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Force SIG_H to transition F.Cu -> B.Cu -> F.Cu across a keepout bar on F.Cu so return vias trigger.
        Keepout wall;
        wall.kind = Keepout::Kind::Wire;
        wall.layer = 0;
        wall.shape = Shape::polygon({{17500, 1000}, {18500, 1000}, {18500, 23000}, {17500, 23000}});
        b.keepouts.push_back(wall);
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "GND:In2.Cu"};
        opt.stitch_spacing_mm = 12.0;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.stitching_vias_placed >= 1);
        CHECK(res.power_planes.return_vias_placed >= 1);
    }

    // 3. --obstacle-zones with whole-board inner pour and outer pour enclosing foreign pads, plus CLI --pcb-in zone import
    //    and --currents-file structured connections + default temp_rise_c inheritance.
    {
        TempDir d("cli_w3_extra");
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"SMD1", "S1", 5000, 12000}, {"SMD1", "S2", 31000, 12000},
            {"TP1", "G1", 18000, 12000}, {"TP1", "G2", 18000, 4000},
        };
        s.nets = {{"SIG", {"S1-1", "S2-1"}}, {"GND", {"G1-1", "G2-1"}}};
        const std::string dsn_path = d.write("board.dsn", make_dsn(s));

        // Native .kicad_pcb containing a pre-existing GND pour zone on F.Cu (between S1 and S2) and whole-board In1.Cu pour.
        std::string pcb_text = sample_kicad_4layer(/*named_nets=*/true, 0.035);
        const std::size_t ins = pcb_text.rfind("(embedded_fonts");
        REQUIRE(ins != std::string::npos);
        pcb_text.insert(ins,
            "\t(zone (net \"GND\") (net_name \"GND\") (layer \"F.Cu\") (name \"kept_local\")\n"
            "\t\t(polygon (pts (xy 13 -8) (xy 23 -8) (xy 23 -16) (xy 13 -16)))\n"
            "\t)\n"
            "\t(zone (net \"GND\") (net_name \"GND\") (layer \"In1.Cu\") (name \"kept_inner\")\n"
            "\t\t(polygon (pts (xy 1 -1) (xy 35 -1) (xy 35 -23) (xy 1 -23)))\n"
            "\t)\n");
        const std::string pcb_in_path = d.write("board.kicad_pcb", pcb_text);
        const std::string cur_path = d.write("currents.json", R"({
            "temp_rise_c": 15.0,
            "ambient_temp_c": 25.0,
            "connections": [
                {"net": "SIG", "from": "S1-1", "to": "S2-1", "current_a": 1.0e0}
            ]
        })");
        const std::string ses_path = d.at("board.ses");
        const std::string rep_path = d.at("board.report.json");

        std::ostringstream o, e;
        const int rc = run_cli({
            "--input", dsn_path,
            "--output", ses_path,
            "--pcb-in", pcb_in_path,
            "--obstacle-zones",
            "--skip-net", "GND",
            "--currents-file", cur_path,
            "--report", rep_path,
            "--threads", "1",
        }, o, e);
        INFO(e.str());
        std::ifstream rf(rep_path);
        std::string rjson((std::istreambuf_iterator<char>(rf)), {});
        const bool checked = rjson.find("\"refill_checked\": true") != std::string::npos;
        if (checked) {
            CHECK(rc == kExitOk);
            CHECK_THAT(rjson, ContainsSubstring("\"connections_routed\": 2,"));
        } else {
            CHECK(rc == kExitPartial);
            CHECK_THAT(e.str(), ContainsSubstring("Cannot verify the pour connections."));
            CHECK_THAT(rjson, ContainsSubstring("\"refill_checked\": false"));
            CHECK_THAT(rjson, ContainsSubstring("\"connections_routed\": 1,"));
        }
        CHECK_THAT(rjson, ContainsSubstring("\"from\": \"S1-1\""));
        CHECK_THAT(rjson, ContainsSubstring("\"to\": \"S2-1\""));
        CHECK_THAT(rjson, ContainsSubstring("\"default_temp_rise_c\": 15.000"));
    }

    // 4. Extra JSON parser edge cases (escapes, bool/null, empty array/object, invalid escapes/numbers).
    {
        auto r = parse_currents_json(R"({"nets": {}, "connections": [], "extra_null": null, "extra_flag": false, "extra_true": true, "esc": "a\"b\\c\/d\b\f\n\r\t"})");
        CHECK(r.ok);
        CHECK_FALSE(parse_currents_json(R"({"a": "\q"})").ok);
        CHECK_FALSE(parse_currents_json(R"({"a": 1.0e})").ok);
        CHECK_FALSE(parse_currents_json(R"({"a": [1 2]})").ok);
        CHECK_FALSE(parse_currents_json(R"({"a" 1})").ok);
        CHECK_FALSE(parse_currents_json(R"({"": 1.0})").ok);
        CHECK_FALSE(parse_currents_json(R"({"connections": [123]})").ok);
        CHECK_FALSE(parse_currents_json(R"({"connections": [{"current_a": 1.0}]})").ok);
    }
}

TEST_CASE("power_planes: PR #225 review regression suite (threads #1-#16, #26-#28)", "[power_planes][current_sizing][cli]") {
    // Thread #1 & #9: CLI rejects --stitch-spacing-mm in (0, 0.5), and programmatic tiny spacing (1e-20)
    // terminates cleanly via checked integer indices + minimum pitch clamp + candidate budget.
    {
        std::ostringstream o, e;
        CHECK(run_cli({"--stitch-spacing-mm", "0.001"}, o, e) == kExitUsage);
        CHECK(run_cli({"--stitch-spacing-mm", "1e-20"}, o, e) == kExitUsage);
        CHECK(run_cli({"--stitch-spacing-mm", "0.49"}, o, e) == kExitUsage);

        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 4;
        s.comps = {{"TP1", "G1", 4000, 8000}, {"TP1", "G2", 20000, 8000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "GND:In2.Cu"};
        opt.stitch_spacing_mm = 1e-20;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.stitching_vias_placed > 0);
    }

    // Thread #26: JSON parser decodes \uXXXX escapes including non-ASCII UTF-8 and UTF-16 surrogate pairs.
    {
        const auto ok = parse_currents_json("{\"nets\": {\"Alimentaci\\u00f3n\": 3.0, \"Rail_\\uD83D\\uDD0B\": 1.5}}");
        REQUIRE(ok.ok);
        REQUIRE(ok.specs.size() == 2);
        CHECK(ok.specs[0].net == "Alimentaci\xC3\xB3n");
        CHECK(ok.specs[1].net == "Rail_\xF0\x9F\x94\x8B");
        CHECK_FALSE(parse_currents_json("{\"nets\": {\"\\uD83D\": 1.0}}").ok);
        CHECK_FALSE(parse_currents_json("{\"nets\": {\"\\uDC00\": 1.0}}").ok);
        CHECK_FALSE(parse_currents_json("{\"nets\": {\"\\u123G\": 1.0}}").ok);
    }

    // Thread #2: Governing thermal case evaluates EVERY declaration under its own (deltaT, ambient):
    // 2 A @ 1 C requires strictly wider copper & more vias than 3 A @ 100 C.
    {
        BoardSpec s;
        s.w = 40000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 5000, 5000}, {"TP1", "G2", 35000, 5000},
            {"SMD1", "P1", 10000, 14000}, {"SMD1", "P2", 30000, 14000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"+5V", {"P1-1", "P2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions o_hot;
        o_hot.plane_specs = {"GND:In1.Cu", "+5V:In2.Cu"};
        o_hot.net_currents = {{"+5V", 3.0, 100.0, 25.0, "", ""}};
        o_hot.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"In1.Cu", 35.0}, {"In2.Cu", 35.0}, {"B.Cu", 35.0}};
        const auto plan_hot = plan_power_planes(b, o_hot);

        RouterOptions o_both = o_hot;
        o_both.net_currents.push_back({"+5V", 2.0, 1.0, 25.0, "", ""});
        const auto plan_both = plan_power_planes(b, o_both);

        auto find_p5 = [](const PowerPlanePlanReport& rep) -> const PlannedPlaneZone* {
            for (const auto& z : rep.zones) if (z.net_name == "+5V") return &z;
            return nullptr;
        };
        REQUIRE(find_p5(plan_hot) != nullptr);
        REQUIRE(find_p5(plan_both) != nullptr);
        CHECK(find_p5(plan_both)->required_vias > find_p5(plan_hot)->required_vias);
        CHECK(find_p5(plan_both)->thermal_bridge_width_um >= find_p5(plan_hot)->thermal_bridge_width_um);
    }

    // Threads #3 & #5: Simultaneous loads sharing a source terminal aggregate to 6 A (3 A + 3 A),
    // while disjoint multi-connections without concurrency model or invalid endpoints are marked unresolved.
    {
        BoardSpec s;
        s.w = 48000;
        s.h = 30000;
        s.layers = 2;
        s.comps = {
            {"TP1", "U1", 8000, 15000},
            {"TP1", "U2", 24000, 22000},
            {"TP1", "U3", 24000, 8000},
            {"TP1", "U4", 40000, 15000},
        };
        s.nets = {{"PWR", {"U1-1", "U2-1", "U3-1", "U4-1"}}};
        Board b = read_dsn(make_dsn(s));

        // 3a. Shared source U1-1 feeding U2-1 (3 A) and U3-1 (3 A) -> trunk sized for 6 A!
        RouterOptions opt_star;
        opt_star.layer_copper_thickness_um = {{"F.Cu", 70.0}, {"B.Cu", 70.0}};
        opt_star.net_currents = {
            {"PWR", 3.0, 10.0, 25.0, "U1-1", "U2-1"},
            {"PWR", 3.0, 10.0, 25.0, "U1-1", "U3-1"},
        };
        opt_star.threads = 1;
        RouteResult r_star = route_board(b, opt_star);
        CHECK(verify_routes(b, r_star, opt_star).empty());
        bool saw_6a = false;
        for (const auto& e : r_star.current_sizing.entries) {
            if (e.net == "PWR" && e.declared_current_a >= 5.99) {
                saw_6a = true;
                CHECK(e.status == "pass");
                CHECK(e.effective_width_um >= e.required_width_um - 1e-3);
            }
        }
        CHECK(saw_6a);

        // Plane sizing for shared source U1-1 must also require more vias for 6 A than a single 3 A connection.
        RouterOptions p3, p6;
        p3.plane_specs = {"PWR:B.Cu"};
        p3.net_currents = {{"PWR", 3.0, 10.0, 25.0, "U1-1", "U2-1"}};
        p6 = p3;
        p6.net_currents.push_back({"PWR", 3.0, 10.0, 25.0, "U1-1", "U3-1"});
        const auto pl3 = plan_power_planes(b, p3);
        const auto pl6 = plan_power_planes(b, p6);
        REQUIRE(pl3.zones.size() == 1);
        REQUIRE(pl6.zones.size() == 1);
        CHECK(pl6.zones[0].required_vias > pl3.zones[0].required_vias);

        // 3b. Disjoint multi-connections (U1-1->U2-1 and U3-1->U4-1) -> unresolved (never falsely pass!).
        RouterOptions opt_disj;
        opt_disj.net_currents = {
            {"PWR", 3.0, 10.0, 25.0, "U1-1", "U2-1"},
            {"PWR", 3.0, 10.0, 25.0, "U3-1", "U4-1"},
        };
        opt_disj.threads = 1;
        RouteResult r_disj = route_board(b, opt_disj);
        REQUIRE_FALSE(r_disj.current_sizing.entries.empty());
        for (const auto& e : r_disj.current_sizing.entries) {
            CHECK(e.status == "unresolved");
        }

        // 3c. Invalid endpoint (BAD-99) -> unresolved.
        RouterOptions opt_bad;
        opt_bad.net_currents = {{"PWR", 2.0, 10.0, 25.0, "U1-1", "BAD-99"}};
        opt_bad.threads = 1;
        RouteResult r_bad = route_board(b, opt_bad);
        REQUIRE(r_bad.current_sizing.entries.size() == 1);
        CHECK(r_bad.current_sizing.entries[0].status == "unresolved");
    }

    // Thread #4: --plane-share accounts for declared per-pad current so small high-current SMD pads
    // keep dedicated leader vias instead of sharing one narrow stub & via.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        // Two small SMD pads (0.8 x 0.8 mm < 2 mm^2) placed 1.6 mm apart (< plane_share_um = 3000)
        s.comps = {
            {"TP1", "G1", 4000, 4000}, {"TP1", "G2", 32000, 4000},
            {"SMD1", "P1", 16000, 12000}, {"SMD1", "P2", 18000, 12000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"+5V", {"P1-1", "P2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions o_nocur;
        o_nocur.plane_specs = {"GND:In1.Cu", "+5V:In2.Cu"};
        o_nocur.plane_share_um = 4000.0;
        o_nocur.threads = 1;
        RouteResult r_nocur = route_board(b, o_nocur);

        RouterOptions o_cur = o_nocur;
        o_cur.net_currents = {{"+5V", 2.0, 10.0, 25.0, "", ""}};
        RouteResult r_cur = route_board(b, o_cur);
        CHECK(verify_routes(b, r_cur, o_cur).empty());

        const int p5_i = b.net_index("+5V");
        REQUIRE(p5_i >= 0);
        // Without current declaration, the two nearby pads share 1 via; with 2.0 A declared, BOTH get dedicated vias!
        CHECK(r_nocur.nets[static_cast<std::size_t>(p5_i)].vias.size() == 1);
        CHECK(r_cur.nets[static_cast<std::size_t>(p5_i)].vias.size() >= 2);
    }

    // Thread #6: Unresolved candidate layer (out-of-range thickness) marks net unresolved rather than skipping it.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {{"SMD1", "A1", 6000, 12000}, {"SMD1", "A2", 30000, 12000}};
        s.nets = {{"PWR", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        // In1.Cu has 300 um (> 210 um IPC-2152 max) -> unresolved on In1.Cu, even though F.Cu is valid 35 um!
        opt.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"In1.Cu", 300.0}, {"In2.Cu", 35.0}, {"B.Cu", 35.0}};
        opt.net_currents = {{"PWR", 2.0, 10.0, 25.0, "", ""}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        REQUIRE(res.current_sizing.entries.size() == 1);
        CHECK(res.current_sizing.entries[0].status == "unresolved");
    }

    // Thread #7: Electrical width is a hard min_width floor (neckdown cannot emit copper below required width).
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "S1", 6000, 6000}, {"SMD1", "S2", 30000, 6000},
            {"SMD1", "P1", 6000, 14000}, {"SMD1", "P2", 30000, 14000},
        };
        s.nets = {{"SIG", {"S1-1", "S2-1"}}, {"PWR", {"P1-1", "P2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Place a tight horizontal channel around P1 (gap ~900 um) where 250 um neckdown would fit,
        // but 3.0 A on 1 oz (~1200 um) does NOT fit — router must refuse to neck down below electrical floor!
        Keepout ktop, kbot;
        ktop.layer = 0; ktop.kind = Keepout::Kind::Wire;
        ktop.shape = Shape::polygon({{7200, 14550}, {10000, 14550}, {10000, 18000}, {7200, 18000}});
        kbot.layer = 0; kbot.kind = Keepout::Kind::Wire;
        kbot.shape = Shape::polygon({{7200, 10000}, {10000, 10000}, {10000, 13450}, {7200, 13450}});
        b.keepouts.push_back(ktop);
        b.keepouts.push_back(kbot);
        RouterOptions opt;
        opt.neckdown_um = 2000.0;
        opt.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"B.Cu", 35.0}};
        opt.net_currents = {{"PWR", 3.0, 10.0, 25.0, "", ""}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        const int pi = b.net_index("PWR");
        REQUIRE(pi >= 0);
        REQUIRE(res.current_sizing.entries.size() == 1);
        const double req_w = res.current_sizing.entries[0].required_width_um;
        CHECK(req_w > 900.0);
        // Every emitted PWR segment must be >= required electrical width (no illegal 250 um neckdown!).
        for (const RoutedWire& w : res.nets[static_cast<std::size_t>(pi)].wires) {
            CHECK(w.width >= req_w - 1e-6);
        }
    }

    // Thread #8 & #15: Two close independent plane pads (< 3 mm apart) are NOT merged into one tap group;
    // each gets its own parallel via array, and tap capacity is evaluated per limiting tap group.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 4000, 4000}, {"TP1", "G2", 32000, 4000},
            {"SMD1", "P1", 15000, 12000}, {"SMD1", "P2", 17400, 12000},  // 2.4 mm apart (< 3 mm!)
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"+5V", {"P1-1", "P2-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "+5V:In2.Cu"};
        opt.net_currents = {{"+5V", 5.0, 10.0, 25.0, "", ""}};  // requires >= 2 vias per tap
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        const int p5_i = b.net_index("+5V");
        REQUIRE(p5_i >= 0);
        // Each of the 2 independent pads gets >= 2 vias -> at least 4 vias total!
        CHECK(res.nets[static_cast<std::size_t>(p5_i)].vias.size() >= 4);
    }

    // Thread #10: Retained narrow incremental fixed wire is audited (never masked by p.w fallback).
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {{"SMD1", "A1", 6000, 8000}, {"SMD1", "A2", 24000, 8000}};
        s.nets = {{"PWR", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        FixedWire fw;
        fw.net = b.net_index("PWR");
        fw.layer = 0;
        fw.width = 200.0;  // undersized for 3.0 A on 1 oz
        fw.pts = {{6000, 8000}, {24000, 8000}};
        b.fixed_wires.push_back(fw);

        RouterOptions opt;
        opt.incremental = true;
        opt.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"B.Cu", 35.0}};
        opt.net_currents = {{"PWR", 3.0, 10.0, 25.0, "", ""}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        REQUIRE(res.current_sizing.entries.size() == 1);
        CHECK(std::abs(res.current_sizing.entries[0].effective_width_um - 200.0) < 1e-6);
        CHECK(res.current_sizing.entries[0].status == "fail");
        CHECK(res.current_sizing.entries[0].ampacity_margin < 1.0);
    }

    // Thread #11: Trace net transitioning layers through a single undersized via fails barrel capacity check.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 2;
        s.comps = {{"SMD1", "A1", 6000, 12000}, {"SMD1", "A2", 30000, 12000}};
        s.nets = {{"PWR", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Full-height keepout on F.Cu forces PWR to transition F.Cu -> B.Cu -> F.Cu through single vias.
        Keepout wall;
        wall.kind = Keepout::Kind::Wire;
        wall.layer = 0;
        wall.shape = Shape::polygon({{17500, 500}, {18500, 500}, {18500, 23500}, {17500, 23500}});
        b.keepouts.push_back(wall);
        RouterOptions opt;
        // 6 oz outer copper makes 5.0 A trace width easy (~380 um), while a single 0.3 mm via barrel cannot carry 5 A!
        opt.layer_copper_thickness_um = {{"F.Cu", 210.0}, {"B.Cu", 210.0}};
        opt.net_currents = {{"PWR", 5.0, 10.0, 25.0, "", ""}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        const int pi = b.net_index("PWR");
        REQUIRE(res.nets[static_cast<std::size_t>(pi)].vias.size() >= 2);
        REQUIRE(res.current_sizing.entries.size() == 1);
        CHECK(res.current_sizing.entries[0].status == "fail");
        CHECK(res.current_sizing.entries[0].ampacity_margin < 1.0);
    }

    // Threads #12, #13, #14, #16:
    //  - Direct-only plane pads report "unresolved" (post-refill audit required), never fabricated pass;
    //  - Stitching & return vias are excluded from pz.via_tap_count, shared_via_count, and placed_vias;
    //  - Incomplete plane fanout fails current sizing rather than retaining pre-route pass.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 6000, 12000}, {"TP1", "G2", 30000, 12000},
            {"SMD1", "B1", 18000, 12000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"BLK", {"B1-1"}}};
        Board b = read_dsn(make_dsn(s));

        // Direct THT-only GND plane with --stitch-spacing-mm: stitching vias MUST NOT inflate tap count,
        // and all-direct GND plane reports "unresolved" (awaiting post-refill copper/spoke audit).
        RouterOptions opt;
        opt.plane_specs = {"GND:In1.Cu", "GND:In2.Cu"};
        opt.stitch_spacing_mm = 6.0;
        opt.net_currents = {{"GND", 3.0, 10.0, 25.0, "", ""}};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.stitching_vias_placed >= 4);
        for (const auto& z : res.power_planes.zones) {
            CHECK(z.via_tap_count == 0);  // Thread #14: stitching vias excluded from via_tap_count!
        }
        REQUIRE(res.current_sizing.entries.size() == 1);
        CHECK(res.current_sizing.entries[0].placed_vias == 0);
        CHECK(res.current_sizing.entries[0].status == "unresolved");

        // Incomplete plane fan-out (Thread #13 & #16): surround an SMD plane pad with a solid keepout ring so fanout fails.
        BoardSpec s2;
        s2.w = 36000;
        s2.h = 24000;
        s2.layers = 4;
        s2.comps = {{"SMD1", "P1", 10000, 12000}, {"SMD1", "P2", 26000, 12000}};
        s2.nets = {{"+5V", {"P1-1", "P2-1"}}};
        Board b2 = read_dsn(make_dsn(s2));
        Keepout cage;
        cage.kind = Keepout::Kind::All;
        cage.layer = -1;
        cage.shape = Shape::polygon({{23000, 9000}, {29000, 9000}, {29000, 15000}, {23000, 15000}});
        b2.keepouts.push_back(cage);
        RouterOptions opt2;
        opt2.plane_specs = {"+5V:In2.Cu"};
        opt2.net_currents = {{"+5V", 1.0, 10.0, 25.0, "", ""}};
        opt2.threads = 1;
        RouteResult r2 = route_board(b2, opt2);
        REQUIRE(r2.current_sizing.entries.size() == 1);
        CHECK(r2.current_sizing.entries[0].status == "fail");
    }

    // Threads #27 & #28: --obstacle-zones preserves pl.windows cutouts in Shape::holes,
    // keeps Wire keepout when only a foreign THT pad lies inside the pour, and emits a note when a
    // foreign sole-layer pad forces skipping a zone.
    {
        BoardSpec s;
        s.w = 36000;
        s.h = 24000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "W1", 18000, 12000},  // inside window cutout of GND pour!
            {"SMD1", "W2", 32000, 12000},
            {"TP1", "T1", 18000, 18000},   // THT foreign pad inside pour -> escapes on B.Cu!
            {"TP1", "T2", 32000, 18000},
            {"TP1", "G1", 4000, 4000},
            {"TP1", "G2", 32000, 4000},
        };
        s.nets = {
            {"WIN_SIG", {"W1-1", "W2-1"}},
            {"THT_SIG", {"T1-1", "T2-1"}},
            {"GND", {"G1-1", "G2-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Local GND pour on F.Cu covering x=12..24, y=8..22 with a window around W1 (x=15..21, y=9..15)
        // and enclosing foreign THT pad T1 (18, 18) outside the window.
        Plane pl;
        pl.net = b.net_index("GND");
        pl.layer = 0;
        pl.outline = {{12000, 8000}, {24000, 8000}, {24000, 22000}, {12000, 22000}};
        pl.windows = {{{15000, 9000}, {21000, 9000}, {21000, 15000}, {15000, 15000}}};
        b.planes.push_back(pl);

        RouterOptions opt;
        opt.obstacle_zones = true;
        opt.skip_nets = {"GND"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        // Both WIN_SIG (escaping via window cutout!) and THT_SIG (escaping on B.Cu!) route completely!
        const int wi = b.net_index("WIN_SIG");
        const int ti = b.net_index("THT_SIG");
        CHECK(copper_connected(b, res, wi));
        CHECK(copper_connected(b, res, ti));
        // THT_SIG must NOT slice across the solid F.Cu pour outside the window!
        Shape kept_pour = Shape::polygon(pl.outline);
        kept_pour.holes.push_back(Shape::polygon(pl.windows[0]));
        for (const RoutedWire& w : res.nets[static_cast<std::size_t>(ti)].wires) {
            if (w.layer != 0) continue;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                CHECK(dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * w.width), kept_pour) >=
                      b.default_clearance - 1.0);
            }
        }

        // Foreign sole-layer SMD pad inside a pour WITHOUT a window -> explicit diagnostic note in res.notes.
        Board b_strand = b;
        b_strand.planes[0].windows.clear();
        RouteResult r_strand = route_board(b_strand, opt);
        bool saw_skip_note = false;
        for (const std::string& note : r_strand.notes) {
            if (note.find("obstacle-zones: skipped") != std::string::npos) saw_skip_note = true;
        }
        CHECK(saw_skip_note);
    }
}

TEST_CASE("power_planes PR3: P1-5 expanded power tokens and strict signal-suffix exclusion", "[power_planes]") {
    BoardSpec s;
    s.w = 50000;
    s.h = 20000;
    s.layers = 4;
    const std::vector<std::string> power_names = {
        "VDC", "/VIO_BANK_2", "VIO_3V3", "VIO", "VCCIO_0", "VCCIO2",
        "VDDA", "VDDD", "AVDD", "DVDD", "VDDQ", "VAUX", "VUSB", "VFPGA",
    };
    const std::vector<std::string> signal_names = {
        "VDC_EN", "VDC_SENSE", "VIO_EN", "VIO_PGOOD", "VIO_FAULT",
        "VIO_OK", "VIO_PG", "VIO_RST", "VIO_SHDN", "VIO_CTRL",
        "/Power/VDC_SENSE", "/IO/VIO_BANK_EN",
    };
    double x = 2000;
    int idx = 0;
    auto add_net = [&](const std::string& name) {
        std::string r1 = "P" + std::to_string(idx) + "A";
        std::string r2 = "P" + std::to_string(idx) + "B";
        s.comps.push_back({"SMD1", r1, x, 4000});
        s.comps.push_back({"SMD1", r2, x, 10000});
        s.nets.push_back({name, {r1 + "-1", r2 + "-1"}});
        x += 1600;
        ++idx;
    };
    for (const auto& n : power_names) add_net(n);
    for (const auto& n : signal_names) add_net(n);
    Board b = read_dsn(make_dsn(s));
    for (const auto& n : power_names) {
        INFO(n);
        CHECK(classify_power_rail(b, b.net_index(n)) == PowerRailKind::Power);
    }
    for (const auto& n : signal_names) {
        INFO(n);
        CHECK(classify_power_rail(b, b.net_index(n)) == PowerRailKind::None);
    }
}

TEST_CASE("power_planes PR3: P0-2 4-rail surrounded split preserves all 4 rails with zero overlap", "[power_planes]") {
    // +3V3 surrounds +1V2 on all four sides (top, bottom, left, right), alongside +1V1 and VBUS.
    // Before P0-2, fill_mask_holes() re-filled +3V3's eroded clearance ring around +1V2 and
    // extract_rectilinear_polygon() swallowed the interior hole, causing +1V2 to be rejected!
    BoardSpec s;
    s.w = 56000;
    s.h = 30000;
    s.layers = 4;
    // GND whole plane
    s.comps.push_back({"TP1", "G1", 5000, 4000});
    s.comps.push_back({"TP1", "G2", 51000, 4000});
    // +3V3 surrounding ring
    s.comps.push_back({"SMD1", "P3_L", 8000, 15000});
    s.comps.push_back({"SMD1", "P3_R", 34000, 15000});
    s.comps.push_back({"SMD1", "P3_T", 21000, 26000});
    s.comps.push_back({"SMD1", "P3_B", 21000, 4000});
    s.comps.push_back({"SMD1", "P3_TL", 10000, 25000});
    s.comps.push_back({"SMD1", "P3_BR", 32000, 5000});
    // +1V2 compact island surrounded inside +3V3
    s.comps.push_back({"SMD1", "P12A", 20000, 14500});
    s.comps.push_back({"SMD1", "P12B", 22000, 14500});
    s.comps.push_back({"SMD1", "P12C", 21000, 16000});
    // +1V1 upper right cluster
    s.comps.push_back({"SMD1", "P11A", 45000, 22000});
    s.comps.push_back({"SMD1", "P11B", 49000, 22000});
    s.comps.push_back({"SMD1", "P11C", 47000, 25000});
    // VBUS lower right cluster
    s.comps.push_back({"SMD1", "VB1", 45000, 8000});
    s.comps.push_back({"SMD1", "VB2", 49000, 8000});
    s.comps.push_back({"SMD1", "VB3", 47000, 11000});

    s.nets = {
        {"GND", {"G1-1", "G2-1"}},
        {"+3V3", {"P3_L-1", "P3_R-1", "P3_T-1", "P3_B-1", "P3_TL-1", "P3_BR-1"}},
        {"+1V2", {"P12A-1", "P12B-1", "P12C-1"}},
        {"+1V1", {"P11A-1", "P11B-1", "P11C-1"}},
        {"VBUS", {"VB1-1", "VB2-1", "VB3-1"}},
    };
    Board b = read_dsn(make_dsn(s));

    RouterOptions opt;
    opt.plane_specs = {"GND:In1.Cu", "+3V3:In2.Cu", "+1V2:In2.Cu", "+1V1:In2.Cu", "VBUS:In2.Cu"};
    opt.threads = 1;
    RouteResult res = route_board(b, opt);

    REQUIRE(res.power_planes.zones.size() == 5);
    std::set<std::string> emitted_in2;
    std::vector<const PlannedPlaneZone*> in2_zones;
    for (const auto& pz : res.power_planes.zones) {
        if (pz.layer_name == "In2.Cu") {
            emitted_in2.insert(pz.net_name);
            in2_zones.push_back(&pz);
            CHECK(pz.area_mm2 > 0.25);
        }
    }
    CHECK(emitted_in2.count("+3V3") == 1);
    CHECK(emitted_in2.count("+1V2") == 1);
    CHECK(emitted_in2.count("+1V1") == 1);
    CHECK(emitted_in2.count("VBUS") == 1);

    // Every pair of In2.Cu zones must satisfy exact clearance separation.
    for (std::size_t i = 0; i < in2_zones.size(); ++i) {
        const Shape si = Shape::polygon(in2_zones[i]->outline_dsn);
        for (std::size_t j = i + 1; j < in2_zones.size(); ++j) {
            const Shape sj = Shape::polygon(in2_zones[j]->outline_dsn);
            CHECK(dist_shape_shape(si, sj) >= 200.0 + opt.clearance_margin_um - 1e-3);
        }
    }
    CHECK(verify_routes(b, res, opt).empty());
    CHECK(res.connections_routed == res.connections);
}

TEST_CASE("power_planes PR3: P0-1 outer-pour island detection, automatic bridge stitching, and unstitchable fail", "[power_planes]") {
    // 1. Single-layer B.Cu GND pour sliced completely in half by a foreign fixed track on B.Cu:
    //    P0-1 must detect the disconnected island, bridge it via F.Cu, and leave 0 unbridged islands & 0 DRC!
    {
        BoardSpec s;
        s.w = 32000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"TP1", "G1", 6000, 9000},
            {"TP1", "G2", 26000, 9000},
            {"TP1", "S1", 16000, 1500},
            {"TP1", "S2", 16000, 16500},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"SIG_CUT", {"S1-1", "S2-1"}},
        };
        // Pre-existing copper on B.Cu slicing vertically from y=1.5 to y=16.5 across x=16 mm,
        // plus two flanking keepouts near top/bottom edges so B.Cu pour is genuinely cut into 2 islands!
        s.wiring = "    (wire (path B.Cu 400 16000 1500 16000 16500) (net SIG_CUT))\n";
        Board b = read_dsn(make_dsn(s));
        // Extend SIG_CUT barrier to edges via small foreign keepouts at top & bottom of the slice on B.Cu.
        Keepout kt;
        kt.kind = Keepout::Kind::All;
        kt.layer = 1;
        kt.shape = Shape::capsule({16000, 0}, {16000, 1800}, 400);
        b.keepouts.push_back(kt);
        Keepout kb = kt;
        kb.shape = Shape::capsule({16000, 16200}, {16000, 18000}, 400);
        b.keepouts.push_back(kb);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.islands_detected >= 1);
        CHECK(res.power_planes.islands_stitched >= 1);
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK(res.power_planes.bridge_wires_placed >= 1);
        CHECK(res.connections_routed == res.connections);
    }

    // 2. Dual-layer F.Cu + B.Cu GND pours with overlapping islands and 0 initial fanout vias:
    //    P0-1 Strategy 1 places a direct 1-via cross-layer stitch!
    {
        BoardSpec s;
        s.w = 32000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "GF1", 6000, 9000},   // F.Cu SMD left
            {"SMD1", "GF2", 26000, 9000},  // F.Cu SMD right
        };
        s.nets = {{"GND", {"GF1-1", "GF2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Slice F.Cu vertically down x=16 mm while leaving B.Cu completely open!
        Keepout kf;
        kf.kind = Keepout::Kind::All;
        kf.layer = 0;
        kf.shape = Shape::capsule({16000, 0}, {16000, 18000}, 400);
        b.keepouts.push_back(kf);

        RouterOptions opt;
        opt.plane_specs = {"GND:F.Cu", "GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.islands_detected >= 1);
        CHECK(res.power_planes.islands_stitched >= 1);
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK(res.power_planes.bridge_vias_placed >= 1);
        CHECK(res.connections_routed == res.connections);
    }

    // 3. Unstitchable island: full-height all-layer keepout wall cuts board completely in half ->
    //    P0-1 MUST report islands_remaining >= 1 and mark GND incomplete (never silent exit 0)!
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 5000, 8000}, {"TP1", "G2", 25000, 8000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        Keepout wall;
        wall.kind = Keepout::Kind::All;
        wall.layer = -1;  // blocks BOTH F.Cu and B.Cu completely!
        wall.shape = Shape::capsule({15000, 0}, {15000, 16000}, 600);
        b.keepouts.push_back(wall);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.islands_detected >= 1);
        CHECK(res.power_planes.islands_remaining >= 1);
        CHECK(res.connections_routed < res.connections);
        const int gi = b.net_index("GND");
        REQUIRE(gi >= 0);
        CHECK_FALSE(res.nets[static_cast<std::size_t>(gi)].complete());
        CHECK_FALSE(res.nets[static_cast<std::size_t>(gi)].issues.empty());
    }
}

TEST_CASE("power_planes PR3: P0-3 soft inner split-plane signal transit keeps In1.Cu solid", "[power_planes]") {
    BoardSpec s = four_layer_split_spec();
    Board b = read_dsn(make_dsn(s));
    // Block F.Cu and B.Cu completely down the center x=20 mm so SIG_A..SIG_D MUST transit
    // through the split-plane inner layer In2.Cu while solid GND In1.Cu stays track-free!
    for (int l : {0, 3}) {
        Keepout wall;
        wall.kind = Keepout::Kind::Wire;
        wall.layer = l;
        wall.shape = Shape::capsule({20000, 0}, {20000, 24000}, 400);
        b.keepouts.push_back(wall);
    }

    RouterOptions opt;
    opt.auto_planes = true;
    opt.threads = 1;
    RouteResult res = route_board(b, opt);
    CHECK(verify_routes(b, res, opt).empty());
    CHECK(res.connections_routed == res.connections);
    CHECK(res.power_planes.islands_remaining == 0);

    bool used_in2 = false;
    bool used_in1 = false;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (b.nets[ni].name.rfind("SIG_", 0) != 0) continue;
        CHECK(copper_connected(b, res, static_cast<int>(ni)));
        for (const RoutedWire& w : res.nets[ni].wires) {
            if (w.layer == 1) used_in1 = true;
            if (w.layer == 2) used_in2 = true;
        }
    }
    CHECK_FALSE(used_in1);  // Solid whole-board GND plane on In1.Cu remains unbroken!
    CHECK(used_in2);        // Signals escaped cleanly across soft split-plane layer In2.Cu!
}

TEST_CASE("power_planes PR3: P1-4 starved-thermal PTH pad detection and native (zone_connect 2) upgrade", "[power_planes]") {
    TempDir d("starved_p14");
    // Construct a 4-layer board where PTH pad J3-35 (+3V3) is tightly boxed on 3 sides by foreign
    // PTH pads on a header row so <= 1 cardinal spoke can reach the main +3V3 zone on In2.Cu.
    const std::string pcb_text = R"((kicad_pcb
	(version 20240108)
	(generator "pcbnew")
	(general (thickness 1.6))
	(layers
		(0 "F.Cu" signal)
		(4 "In1.Cu" signal)
		(6 "In2.Cu" signal)
		(2 "B.Cu" signal)
		(44 "Edge.Cuts" user)
	)
	(net 0 "")
	(net 1 "GND")
	(net 2 "+3V3")
	(net 3 "SIG1")
	(net 4 "SIG2")
	(net 5 "SIG3")
	(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
	(footprint "Test:Header"
		(layer "F.Cu")
		(at 15 10)
		(property "Reference" "J3")
		(pad "35" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "+3V3"))
		(pad "33" thru_hole circle (at -1.95 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 3 "SIG1"))
		(pad "37" thru_hole circle (at 1.95 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 4 "SIG2"))
		(pad "36" thru_hole circle (at 0 -1.95) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 5 "SIG3"))
	)
	(footprint "Test:P" (layer "F.Cu") (at 5 10) (property "Reference" "P1")
		(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "+3V3"))
	)
	(footprint "Test:G" (layer "F.Cu") (at 5 5) (property "Reference" "G1")
		(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
	)
	(footprint "Test:G" (layer "F.Cu") (at 25 5) (property "Reference" "G2")
		(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
	)
	(embedded_fonts no)
)
)";
    BoardSpec s;
    s.w = 30000;
    s.h = 20000;
    s.layers = 4;
    // Match exact DSN coordinates (y up = -kicad_y; here use positive 10000 center)
    s.comps = {
        {"TP1", "J3", 15000, 10000},
        {"TP1", "B1", 13200, 10000},
        {"TP1", "B2", 16800, 10000},
        {"TP1", "B3", 15000, 11800},
        {"TP1", "P1", 5000, 10000},
        {"TP1", "G1", 5000, 5000},
        {"TP1", "G2", 25000, 5000},
    };
    s.nets = {
        {"GND", {"G1-1", "G2-1"}},
        {"+3V3", {"J3-1", "P1-1"}},
        {"SIG1", {"B1-1"}},
        {"SIG2", {"B2-1"}},
        {"SIG3", {"B3-1"}},
    };
    Board b = read_dsn(make_dsn(s));
    // Rename J3 pad pin "1" -> "35" to match the .kicad_pcb footprint pad number.
    for (Pad& pad : b.pads) {
        if (pad.ref == "J3" && pad.pin == "1") pad.pin = "35";
    }

    RouterOptions opt;
    opt.plane_specs = {"GND:In1.Cu", "+3V3:In2.Cu"};
    opt.threads = 1;
    RouteResult res = route_board(b, opt);
    CHECK(verify_routes(b, res, opt).empty());
    CHECK(res.power_planes.starved_thermals_detected >= 1);
    CHECK(res.power_planes.starved_thermals_upgraded >= 1);
    bool found_j3_35 = false;
    for (const auto& ov : res.power_planes.solid_pad_overrides) {
        if (ov.ref == "J3" && ov.pin == "35" && ov.net_name == "+3V3") found_j3_35 = true;
    }
    CHECK(found_j3_35);

    // Verify lossless KiCadEditSet pad (zone_connect 2) write & round-trip!
    KiCadPcb pcb = read_kicad_pcb(pcb_text);
    KiCadEditSet edits;
    edits.set_pad_zone_connect.push_back({"J3", "35", 2, std::nullopt});
    const std::string patched = pcb.write_with_edits(edits);
    KiCadPcb reparsed = read_kicad_pcb(patched);
    const KiCadPad* p35 = reparsed.find_pad("J3", "35");
    REQUIRE(p35 != nullptr);
    REQUIRE(p35->zone_connect.has_value());
    CHECK(*p35->zone_connect == 2);
    // Re-patching an existing (zone_connect ...) updates in-place cleanly without duplicating it.
    KiCadEditSet edits2;
    edits2.set_pad_zone_connect.push_back({"J3", "35", 1, std::nullopt});
    KiCadPcb reparsed2 = read_kicad_pcb(reparsed.write_with_edits(edits2));
    const KiCadPad* p35_2 = reparsed2.find_pad("J3", "35");
    REQUIRE(p35_2 != nullptr);
    REQUIRE(p35_2->zone_connect.has_value());
    CHECK(*p35_2->zone_connect == 1);
}

TEST_CASE("power_planes PR3: P1-6 --plane-solid-nets decoupled from --plane-share while keeping high-current leaders", "[power_planes][current_sizing]") {
    BoardSpec s;
    s.w = 32000;
    s.h = 20000;
    s.layers = 4;
    // Cluster of 6 small +3V3 SMD pads spaced 1.5 mm apart, plus 1 THT +3V3 pad
    for (int i = 0; i < 6; ++i) {
        s.comps.push_back({"SMD1", "U" + std::to_string(i + 1), 6000.0 + (i % 3) * 1500.0, 6000.0 + (i / 3) * 1500.0});
    }
    s.comps.push_back({"TP1", "J1", 26000, 6000});
    s.nets = {{"+3V3", {"U1-1", "U2-1", "U3-1", "U4-1", "U5-1", "U6-1", "J1-1"}}};
    Board b = read_dsn(make_dsn(s));

    RouterOptions base;
    base.plane_specs = {"+3V3:In2.Cu"};
    base.plane_share_um = 2500.0;
    base.threads = 1;
    RouteResult r_thermal = route_board(b, base);

    RouterOptions solid = base;
    solid.plane_solid_nets = {"+3V3"};
    RouteResult r_solid = route_board(b, solid);

    const int pi = b.net_index("+3V3");
    REQUIRE(pi >= 0);
    CHECK(verify_routes(b, r_solid, solid).empty());
    REQUIRE(r_solid.power_planes.zones.size() == 1);
    CHECK(r_solid.power_planes.zones[0].connect_pads_mode == "yes");
    // Exact same via sharing as thermal mode!
    CHECK(r_solid.nets[static_cast<std::size_t>(pi)].vias.size() ==
          r_thermal.nets[static_cast<std::size_t>(pi)].vias.size());
    CHECK(r_solid.power_planes.zones[0].shared_via_count > 0);

    // Adding a high-current declaration on +3V3 still promotes high-current pads to exclusive leaders!
    RouterOptions high_cur = solid;
    high_cur.net_currents.push_back({"+3V3", 3.0, 10.0, 25.0, "", ""});
    RouteResult r_hc = route_board(b, high_cur);
    CHECK(verify_routes(b, r_hc, high_cur).empty());
    CHECK(r_hc.nets[static_cast<std::size_t>(pi)].vias.size() >
          r_solid.nets[static_cast<std::size_t>(pi)].vias.size());
}

TEST_CASE("power_planes PR3: P2-7 safe 2-layer --auto-planes GND pour and clean rollback", "[power_planes]") {
    // 1. Clean 2-layer board with GND + signal: --auto-planes emits safe B.Cu GND pour with 0 opens & 0 DRC!
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 20000;
        s.layers = 2;
        s.comps = {
            {"TP1", "G1", 5000, 5000}, {"SMD1", "G2", 15000, 5000}, {"TP1", "G3", 25000, 5000},
            {"SMD1", "A1", 5000, 15000}, {"SMD1", "A2", 25000, 15000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1", "G3-1"}}, {"SIG", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));

        RouterOptions opt;
        opt.auto_planes = true;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.connections_routed == res.connections);
        REQUIRE(res.power_planes.zones.size() == 1);
        CHECK(res.power_planes.zones[0].net_name == "GND");
        CHECK(res.power_planes.zones[0].layer_name == "B.Cu");
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK_FALSE(res.power_planes.auto_outer_rollback);
        CHECK(copper_connected(b, res, b.net_index("SIG")));
        CHECK(plane_copper_connected(b, res, b.net_index("GND")));
    }

    // 2. 2-layer board with NO ground rail: skips cleanly with diagnostic note.
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 20000;
        s.layers = 2;
        s.comps = {{"SMD1", "A1", 5000, 10000}, {"SMD1", "A2", 25000, 10000}};
        s.nets = {{"SIG", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(b, opt);
        CHECK(plan.enabled);
        CHECK(plan.zones.empty());
        CHECK(!plan.notes.empty());
    }

    // 3. 2-layer board where B.Cu is blocked by an all-layer keepout wall (unstitchable GND island):
    //    --auto-planes MUST cleanly roll back to normal routing rather than leaving a broken pour!
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 5000, 9000}, {"TP1", "G2", 25000, 9000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Block > 80% of B.Cu so surviving coverage < 25%, while F.Cu remains open!
        for (const std::vector<Vec2>& poly : std::vector<std::vector<Vec2>>{
                 {{7500, 0}, {22500, 0}, {22500, 18000}, {7500, 18000}},
                 {{0, 0}, {30000, 0}, {30000, 6500}, {0, 6500}},
                 {{0, 11500}, {30000, 11500}, {30000, 18000}, {0, 18000}},
             }) {
            Keepout kb;
            kb.kind = Keepout::Kind::All;
            kb.layer = 1;
            kb.shape = Shape::polygon(poly);
            b.keepouts.push_back(kb);
        }

        RouterOptions opt;
        opt.auto_planes = true;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.auto_outer_rollback);
        CHECK(res.power_planes.zones.empty());
        CHECK(res.connections_routed == res.connections);
        CHECK(copper_connected(b, res, b.net_index("GND")));
    }
}

TEST_CASE("power_planes PR3: P0-1 advanced bridge stitching (2-layer bridge, via-in-SMD, cutouts & NPTH)", "[power_planes]") {
    // 1. 2-layer bridge track (Strategy 2b) + board cutout + NPTH mounting hole (PadClearance) + foreign wire/via:
    //    GND:B.Cu has G1 (left, x=5 mm) and G2 (right, x=27 mm).
    //    B.Cu is cut full-height at x=10 mm and x=22 mm, while F.Cu is cut full-height at x=16 mm
    //    (including real routed foreign traces and a foreign via). Neither single-layer F.Cu nor
    //    single-layer B.Cu can cross, forcing Strategy 2b (F.Cu -> via -> B.Cu -> via -> F.Cu)
    //    and verifying exact 0 DRC and 0 remaining islands!
    {
        BoardSpec s;
        s.w = 32000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"TP1", "G1", 5000, 9000},
            {"TP1", "G2", 27000, 9000},
            // Routed foreign net across F.Cu at x=16 mm (with SMD + THT pads to produce a real wire & via)
            {"SMD1", "FA", 16000, 3000},
            {"SMD1", "FB", 16000, 15000},
            // Routed foreign net near B.Cu cut at x=10 mm
            {"SMD1", "BA", 10000, 3000},
            {"TP1", "BB", 10000, 15000},
            // Extra foreign signal with via to exercise foreign-via obstacle filters
            {"SMD1", "VA", 22000, 3000},
            {"TP1", "VB", 22000, 15000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"F_BAR", {"FA-1", "FB-1"}},
            {"B_BAR1", {"BA-1", "BB-1"}},
            {"B_BAR2", {"VA-1", "VB-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        // Full-height B.Cu cuts at x=11.5 mm and x=20.5 mm (leaving B.Cu open between x=12..20 mm)
        // cleanly offset from BA/BB (x=10 mm) and VA/VB (x=22 mm) so foreign signals + vias route freely!
        Keepout kb1;
        kb1.kind = Keepout::Kind::All;
        kb1.layer = 1;
        kb1.shape = Shape::capsule({11500, 0}, {11500, 18000}, 400);
        b.keepouts.push_back(kb1);

        Keepout kb2;
        kb2.kind = Keepout::Kind::All;
        kb2.layer = 1;
        kb2.shape = Shape::capsule({20500, 0}, {20500, 18000}, 400);
        b.keepouts.push_back(kb2);

        // Full-height F.Cu cut at x=17.5 mm (cleanly offset from FA/FB at x=16 mm so F_BAR routes right beside it!)
        Keepout kf;
        kf.kind = Keepout::Kind::All;
        kf.layer = 0;
        kf.shape = Shape::capsule({17500, 0}, {17500, 18000}, 400);
        b.keepouts.push_back(kf);

        // Board cutout + foreign NPTH mounting hole (PadClearance) away from the bridge.
        b.cutouts.push_back(Shape::polygon({{2000, 14000}, {4000, 14000}, {4000, 16000}, {2000, 16000}}));
        PadClearance npth;
        npth.net = -1;
        npth.floor = 1200.0;
        npth.holes.push_back(Shape::circle({28000, 15000}, 1000.0));
        b.pad_clearances.push_back(npth);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.islands_detected >= 1);
        CHECK(res.power_planes.islands_stitched >= 1);
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK(res.power_planes.bridge_vias_placed >= 1);
        CHECK(res.power_planes.bridge_wires_placed >= 1);
        CHECK(res.connections_routed == res.connections);
    }

    // 2. Last-resort Strategy 1b (via-in-same-net-SMD-pad cross-layer stitch):
    //    An F.Cu SMD GND pad is completely ringed by a foreign keepout moat on F.Cu so no F.Cu track
    //    can leave the pad, while B.Cu carries a surviving GND pour directly underneath the SMD pad!
    {
        BoardSpec s;
        s.w = 28000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"SMD1", "G_SMD", 14000, 9000},  // 1.2 x 0.6 mm F.Cu SMD pad
            {"TP1", "G_MAIN", 5000, 9000},
            {"TP1", "G_MAIN2", 23000, 9000},
        };
        s.nets = {{"GND", {"G_SMD-1", "G_MAIN-1", "G_MAIN2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Enlarge G_SMD pad to 2.2 x 2.2 mm thermal pad on F.Cu and surround it tightly on F.Cu with a ring keepout!
        for (Pad& pad : b.pads) {
            if (pad.ref == "G_SMD") {
                pad.copper.clear();
                pad.copper.push_back({0, Shape::rect(12900, 7900, 15100, 10100)});
            }
        }
        for (const std::pair<Vec2, Vec2>& seg : std::vector<std::pair<Vec2, Vec2>>{
                 {{12300, 7300}, {15700, 7300}},
                 {{15700, 7300}, {15700, 10700}},
                 {{15700, 10700}, {12300, 10700}},
                 {{12300, 10700}, {12300, 7300}},
             }) {
            Keepout kf;
            kf.kind = Keepout::Kind::All;
            kf.layer = 0;
            kf.shape = Shape::capsule(seg.first, seg.second, 250.0);
            b.keepouts.push_back(kf);
        }

        RouterOptions opt;
        opt.plane_specs = {"GND:F.Cu", "GND:B.Cu"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(res.power_planes.islands_detected >= 1);
        CHECK(res.power_planes.islands_stitched >= 1);
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK(res.power_planes.bridge_vias_placed >= 1);
        CHECK(res.connections_routed == res.connections);
    }

    // 3. Auto-planes scattered tiny rail usefulness floor (P0-3 planner):
    //    On a 4L board with large +3V3, large VBUS, and a 3-pad rail VAUX whose pads are tightly boxed
    //    in 3 separate pockets (< 2 mm^2 each), keep_best_component keeps only 1 pocket (area < 10 mm^2,
    //    pads_in = 1 < 3 and 1/3 < 50%), so --auto-planes leaves VAUX to trace routing.
    {
        BoardSpec s;
        s.w = 60000;
        s.h = 30000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 5000, 4000}, {"TP1", "G2", 55000, 4000},
            {"SMD1", "P3_1", 10000, 15000}, {"SMD1", "P3_2", 14000, 15000},
            {"SMD1", "P3_3", 12000, 13000}, {"SMD1", "P3_4", 12000, 17000},
            {"SMD1", "P3_5", 26000, 15000}, {"SMD1", "P3_6", 30000, 15000},
            {"SMD1", "P3_7", 28000, 13000}, {"SMD1", "P3_8", 28000, 17000},
            {"SMD1", "VB_1", 44000, 15000}, {"SMD1", "VB_2", 48000, 15000},
            {"SMD1", "VB_3", 46000, 13000}, {"SMD1", "VB_4", 46000, 17000},
            {"SMD1", "VA_1", 12000, 15000}, {"SMD1", "VA_2", 28000, 15000}, {"SMD1", "VA_3", 46000, 15000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"+3V3", {"P3_1-1", "P3_2-1", "P3_3-1", "P3_4-1", "P3_5-1", "P3_6-1", "P3_7-1", "P3_8-1"}},
            {"VBUS", {"VB_1-1", "VB_2-1", "VB_3-1", "VB_4-1"}},
            {"VAUX", {"VA_1-1", "VA_2-1", "VA_3-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.auto_planes = true;
        auto plan = plan_power_planes(b, opt);
        bool saw_scattered_note = false;
        for (const std::string& note : plan.notes) {
            if (note.find("left scattered rail") != std::string::npos) saw_scattered_note = true;
        }
        CHECK(saw_scattered_note);
    }
}

TEST_CASE("power_planes PR3 review regressions: threads #1-#19 and MSVC 19.52 Box::add", "[power_planes][kicad_pcb]") {
    // 1. Threads #1 & #2 & #19: Disambiguated physical pad (zone_connect 2) for duplicate pad numbers (MP / MP@1),
    //    plus error on ambiguous or unmatched override.
    {
        const std::string pcb_text = R"((kicad_pcb
	(version 20240108)
	(generator "pcbnew")
	(general (thickness 1.6))
	(layers
		(0 "F.Cu" signal)
		(2 "B.Cu" signal)
		(44 "Edge.Cuts" user)
	)
	(net 0 "")
	(net 1 "GND")
	(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
	(footprint "Test:Conn"
		(layer "F.Cu")
		(at 0 0)
		(property "Reference" "J1")
		(pad "MP" thru_hole circle (at 5 5) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
		(pad "MP" thru_hole circle (at 15 5) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND"))
	)
	(embedded_fonts no)
)
)";
        KiCadPcb pcb = read_kicad_pcb(pcb_text);

        // Disambiguating by position_um with DSN alias "MP@1" patches ONLY the (15, 5) physical pad.
        KiCadEditSet edits;
        edits.set_pad_zone_connect.push_back({"J1", "MP@1", 2, Vec2{15000.0, 5000.0}});
        KiCadPcb patched = read_kicad_pcb(pcb.write_with_edits(edits));
        REQUIRE(patched.footprints.size() == 1);
        REQUIRE(patched.footprints[0].pads.size() == 2);
        CHECK_FALSE(patched.footprints[0].pads[0].zone_connect.has_value());
        REQUIRE(patched.footprints[0].pads[1].zone_connect.has_value());
        CHECK(*patched.footprints[0].pads[1].zone_connect == 2);

        // Ambiguous without position_um throws instead of silently modifying every duplicate pad.
        KiCadEditSet amb;
        amb.set_pad_zone_connect.push_back({"J1", "MP", 2, std::nullopt});
        CHECK_THROWS_AS(pcb.write_with_edits(amb), std::invalid_argument);

        // Unmatched pad throws instead of silently claiming repair.
        KiCadEditSet miss;
        miss.set_pad_zone_connect.push_back({"J1", "99", 2, Vec2{1000.0, 1000.0}});
        CHECK_THROWS_AS(pcb.write_with_edits(miss), std::invalid_argument);
    }

    // 2. Threads #3, #4, #7, #8: Span-aware FixedVia (blind F.Cu-In1.Cu via must NOT falsely connect B.Cu
    //    islands or act as a B.Cu anchor) and padstack span enforcement in 2-layer bridge transitions.
    {
        BoardSpec s;
        s.w = 32000;
        s.h = 18000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 5000, 9000},
            {"TP1", "G2", 27000, 9000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Slice B.Cu (layer 3) vertically at x=16 mm.
        Keepout kb;
        kb.kind = Keepout::Kind::All;
        kb.layer = 3;
        kb.shape = Shape::capsule({16000, 0}, {16000, 18000}, 400);
        b.keepouts.push_back(kb);
        // Add a fixed blind F.Cu..In1.Cu GND via (using the through padstack 0, overridden per-instance!)
        // plus a fixed F.Cu wire connecting G1 to that blind via: it must NOT touch B.Cu!
        FixedVia fv;
        fv.net = b.net_index("GND");
        fv.padstack = 0;
        fv.pos = {25000, 9000};  // directly over G2's B.Cu island, but blind F.Cu-In1.Cu ONLY!
        fv.kind = ViaKind::Blind;
        fv.layer_from = 0;
        fv.layer_to = 1;
        b.fixed_vias.push_back(fv);
        FixedWire fw;
        fw.net = b.net_index("GND");
        fw.layer = 0;
        fw.width = 250.0;
        fw.pts = {{5000, 9000}, {25000, 9000}};
        b.fixed_wires.push_back(fw);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res;
        res.nets.resize(b.nets.size());
        PowerPlanePlanReport rep = plan_power_planes(b, opt);
        // With should_stop=true we observe pure verification connectivity before stitching:
        // blind via at (25000, 9000) does NOT touch B.Cu, so G1 and G2 stay disconnected!
        PowerPlaneVerifyContext stop_ctx;
        stop_ctx.should_stop = []() { return true; };
        PowerPlaneVerifyStats st = verify_and_stitch_power_planes(b, opt, opt, res, rep, stop_ctx);
        CHECK(st.stopped_early);
        CHECK(st.searches == 0);
        CHECK(st.expansions == 0);
        CHECK(rep.islands_detected >= 1);
        CHECK(rep.islands_remaining >= 1);

        // Thread #8: If the board's ONLY padstack does not span F.Cu..B.Cu (e.g. blind F.Cu-In1.Cu),
        // bridge stitching cannot jump F.Cu <-> B.Cu with that padstack and leaves 0 illegal vias.
        Board b_blind_only = read_dsn(make_dsn(s));
        b_blind_only.vias[0].kind = ViaKind::Blind;
        b_blind_only.vias[0].layer_from = 0;
        b_blind_only.vias[0].layer_to = 1;
        Keepout kf_wall;
        kf_wall.kind = Keepout::Kind::All;
        kf_wall.layer = 0;
        kf_wall.shape = Shape::capsule({16000, 0}, {16000, 18000}, 400);
        b_blind_only.keepouts.push_back(kf_wall);
        b_blind_only.keepouts.push_back(kb);
        // Also block inner layers so no single-layer bridge works either.
        for (int il : {1, 2}) {
            Keepout ki = kb;
            ki.layer = il;
            b_blind_only.keepouts.push_back(ki);
        }
        RouteResult r_blind;
        r_blind.nets.resize(b_blind_only.nets.size());
        PowerPlanePlanReport rep_blind = plan_power_planes(b_blind_only, opt);
        verify_and_stitch_power_planes(b_blind_only, opt, opt, r_blind, rep_blind);
        CHECK(rep_blind.bridge_vias_placed == 0);
        CHECK(rep_blind.islands_remaining >= 1);
    }

    // 3. Thread #5: Exact copper intersection (not square bbox corner) in island DSU linking.
    {
        BoardSpec s;
        s.w = 24000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 4000, 8000}, {"SMD1", "G2", 20000, 8000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        // Put a B.Cu keepout leaving a corner gap right at (12000, 8000) and a G2 via at (12000, 8000)
        // whose copper circle (r = 300 um) does NOT reach an island across a 350 um diagonal gap.
        b.vias[0].diameter = 600.0;
        Keepout kb;
        kb.kind = Keepout::Kind::All;
        kb.layer = 1;
        kb.shape = Shape::capsule({12000, 0}, {12000, 16000}, 400);
        b.keepouts.push_back(kb);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res;
        res.nets.resize(b.nets.size());
        const int gi = b.net_index("GND");
        // Place a via at x=12000 (inside the cleared gap; r=300 um, while surviving B.Cu starts >= 600 um away).
        res.nets[static_cast<std::size_t>(gi)].vias.push_back({0, {12000.0, 8000.0}});
        PowerPlanePlanReport rep = plan_power_planes(b, opt);
        PowerPlaneVerifyContext stop_ctx;
        stop_ctx.should_stop = []() { return true; };
        verify_and_stitch_power_planes(b, opt, opt, res, rep, stop_ctx);
        CHECK(rep.islands_detected >= 1);
        CHECK(rep.islands_remaining >= 1);
    }

    // 4. Thread #6: Thermal pad with a severed West spoke does NOT falsely union across foreign copper.
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {
            {"TP1", "G1", 15000, 9000},
            {"TP1", "G2", 6000, 9000},
            {"TP1", "G3", 24000, 9000},
            {"TP1", "S1", 13600, 2000},
            {"TP1", "S2", 13600, 16000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1", "G3-1"}},
            {"SIG", {"S1-1", "S2-1"}},
        };
        s.wiring = "    (wire (path B.Cu 300 13600 2000 13600 16000) (net SIG))\n";
        Board b = read_dsn(make_dsn(s));
        // Close top/bottom of SIG cut at x=13600 on B.Cu: G1's West spoke (toward x=13600) is cut by SIG,
        // while North/South/East spokes connect G1 cleanly to G3! G2 on the left MUST stay detected as disconnected.
        Keepout kt;
        kt.kind = Keepout::Kind::All;
        kt.layer = 1;
        kt.shape = Shape::capsule({13600, 0}, {13600, 2500}, 400);
        b.keepouts.push_back(kt);
        Keepout kb = kt;
        kb.shape = Shape::capsule({13600, 15500}, {13600, 18000}, 400);
        b.keepouts.push_back(kb);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res;
        res.nets.resize(b.nets.size());
        PowerPlanePlanReport rep = plan_power_planes(b, opt);
        PowerPlaneVerifyContext stop_ctx;
        stop_ctx.should_stop = []() { return true; };
        verify_and_stitch_power_planes(b, opt, opt, res, rep, stop_ctx);
        CHECK(rep.islands_detected >= 1);
        CHECK(rep.islands_remaining >= 1);
    }

    // 5. Thread #9: Auto-split usefulness floor applies pruning even when ALL automatic rails fail -> 0 slivers.
    {
        // Board 10 x 6 mm with 2 power rails whose pads are interlaced so neither covers >= 50% or >= 10 mm^2.
        BoardSpec s;
        s.w = 10000;
        s.h = 6000;
        s.layers = 4;
        s.comps = {
            {"TP1", "G1", 1500, 1500}, {"TP1", "G2", 8500, 1500},
            {"SMD1", "A1", 2000, 4000}, {"SMD1", "B1", 3200, 4000}, {"SMD1", "A2", 4400, 4000},
            {"SMD1", "B2", 5600, 4000}, {"SMD1", "A3", 6800, 4000}, {"SMD1", "B3", 8000, 4000},
        };
        s.nets = {
            {"GND", {"G1-1", "G2-1"}},
            {"+3V3", {"A1-1", "A2-1", "A3-1"}},
            {"+5V", {"B1-1", "B2-1", "B3-1"}},
        };
        Board b = read_dsn(make_dsn(s));
        RouterOptions opt;
        opt.auto_planes = true;
        PowerPlanePlanReport plan = plan_power_planes(b, opt);
        int in2_zones = 0;
        for (const auto& pz : plan.zones) {
            if (pz.layer_name == "In2.Cu") ++in2_zones;
        }
        CHECK(in2_zones == 0);
    }

    // 6. Thread #10: --only-nets leaves unselected plane nets untouched (no bridge tracks/vias, no unrouted count).
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 16000;
        s.layers = 2;
        s.comps = {
            {"TP1", "G1", 5000, 8000}, {"TP1", "G2", 25000, 8000},
            {"SMD1", "A1", 5000, 13000}, {"SMD1", "A2", 25000, 13000},
        };
        s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"A1-1", "A2-1"}}};
        Board b = read_dsn(make_dsn(s));
        Keepout kb;
        kb.kind = Keepout::Kind::All;
        kb.layer = 1;
        kb.shape = Shape::capsule({15000, 0}, {15000, 16000}, 400);
        b.keepouts.push_back(kb);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.only_nets = {"SIG"};
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        const int gi = b.net_index("GND");
        REQUIRE(gi >= 0);
        CHECK(res.nets[static_cast<std::size_t>(gi)].wires.empty());
        CHECK(res.nets[static_cast<std::size_t>(gi)].vias.empty());
        CHECK(res.power_planes.bridge_wires_placed == 0);
        CHECK(res.power_planes.islands_remaining == 0);
        CHECK(res.connections_routed == res.connections);
    }

    // 7. Threads #12 & #16: Successful bridge stitching reconciles previously failed fanout counts & clears stale
    //    issues AND reports positive A* expansions & searches merged into RouteResult.
    {
        BoardSpec s;
        s.w = 32000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 6000, 9000}, {"TP1", "G2", 26000, 9000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        Keepout kb;
        kb.kind = Keepout::Kind::All;
        kb.layer = 1;
        kb.shape = Shape::capsule({16000, 0}, {16000, 18000}, 400);
        b.keepouts.push_back(kb);
        // Add overlapping F.Cu baffles so no single straight line can cross x=16 mm -> A* MUST run!
        Keepout kf1;
        kf1.kind = Keepout::Kind::All;
        kf1.layer = 0;
        kf1.shape = Shape::capsule({14500, 0}, {14500, 14000}, 400);
        b.keepouts.push_back(kf1);
        Keepout kf2 = kf1;
        kf2.shape = Shape::capsule({17500, 4000}, {17500, 18000}, 400);
        b.keepouts.push_back(kf2);

        RouterOptions opt;
        opt.plane_specs = {"GND:B.Cu"};
        opt.threads = 1;
        RouteResult res;
        res.nets.resize(b.nets.size());
        const int gi = b.net_index("GND");
        // Seed a stale failed fanout count & issue on GND to verify Thread #12 reconciliation.
        res.nets[static_cast<std::size_t>(gi)].connections = 1;
        res.nets[static_cast<std::size_t>(gi)].connections_routed = 0;
        res.nets[static_cast<std::size_t>(gi)].issues.push_back("stale fanout failure");
        PowerPlanePlanReport rep = plan_power_planes(b, opt);
        PowerPlaneVerifyStats st = verify_and_stitch_power_planes(b, opt, opt, res, rep);
        CHECK(rep.islands_remaining == 0);
        CHECK(rep.islands_stitched >= 1);
        CHECK(st.searches >= 1);
        CHECK(st.expansions > 0);
        CHECK(res.nets[static_cast<std::size_t>(gi)].connections_routed == 1);
        CHECK(res.nets[static_cast<std::size_t>(gi)].issues.empty());

        // End-to-end via route_board(): GND is the only net and is plane-skipped during negotiation,
        // so positive res.expansions/res.searches prove bridge A* counters merged into router totals!
        RouteResult full = route_board(b, opt);
        CHECK(verify_routes(b, full, opt).empty());
        CHECK(full.power_planes.islands_remaining == 0);
        CHECK(full.expansions > 0);
        CHECK(full.searches >= 1);
    }

    // 8. Threads #13 & #15: 2-layer auto_outer_rollback fails closed when cancelled (strips unsafe zone, no
    //    second pass) and merges discarded first-pass work & phases on normal fallback.
    {
        BoardSpec s;
        s.w = 30000;
        s.h = 18000;
        s.layers = 2;
        s.comps = {{"TP1", "G1", 5000, 9000}, {"TP1", "G2", 25000, 9000}};
        s.nets = {{"GND", {"G1-1", "G2-1"}}};
        Board b = read_dsn(make_dsn(s));
        for (const std::vector<Vec2>& poly : std::vector<std::vector<Vec2>>{
                 {{7500, 0}, {22500, 0}, {22500, 18000}, {7500, 18000}},
                 {{0, 0}, {30000, 0}, {30000, 6500}, {0, 6500}},
                 {{0, 11500}, {30000, 11500}, {30000, 18000}, {0, 18000}},
             }) {
            Keepout kb;
            kb.kind = Keepout::Kind::All;
            kb.layer = 1;
            kb.shape = Shape::polygon(poly);
            b.keepouts.push_back(kb);
        }

        // Normal rollback: preserves discarded first-pass phases and work (Thread #15).
        RouterOptions opt;
        opt.auto_planes = true;
        opt.threads = 1;
        RouteResult res = route_board(b, opt);
        CHECK(res.power_planes.auto_outer_rollback);
        CHECK(res.power_planes.zones.empty());
        bool saw_discarded_phase = false;
        for (const auto& ph : res.phases) {
            if (ph.name.rfind("auto-planes rollback, discarded: ", 0) == 0) saw_discarded_phase = true;
        }
        CHECK(saw_discarded_phase);

        // Cancelled run: fails closed, strips unsafe auto outer zone without running a second pass (Thread #13).
        RouterOptions copt = opt;
        copt.cancel = []() { return true; };
        copt.cancel_poll_ms = 0;
        RouteResult cres = route_board(b, copt);
        CHECK(cres.stopped_early);
        CHECK(cres.power_planes.auto_outer_rollback);
        CHECK(cres.power_planes.zones.empty());
    }
}


// ---------------------------------------------------------------------------
// Plan Item 93: Concave geodesic split planes, castellated edge pins,
// outer-layer starved-thermal relaxation, boxed SMD island drop, width steps
// ---------------------------------------------------------------------------

TEST_CASE("power_planes item93: geodesic split planes around concave cutout, castellated edge pins, and bridge channels",
          "[power_planes][item93]") {
    // 4-layer U-shaped board with a deep concave slot cutout separating left and right wings,
    // plus castellated edge pads sitting within the edge_inset band along the outer rim.
    Board b;
    b.name = "concave_castellated_split";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
    b.vias = {{"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3}};
    // U-shaped board: 40 mm x 24 mm with a deep cutout [16..24 mm] x [8..24 mm]
    b.boundaries = {{{0, 0}, {40000, 0}, {40000, 24000}, {24000, 24000},
                     {24000, 8000}, {16000, 8000}, {16000, 24000}, {0, 24000}}};

    auto add_n = [&](const std::string& name) {
        Net n;
        n.name = name;
        n.width = 200.0;
        n.clearance = 200.0;
        n.via = 0;
        const int idx = static_cast<int>(b.nets.size());
        b.nets.push_back(std::move(n));
        return idx;
    };
    auto add_p = [&](const std::string& ref, const std::string& pin, int net, Vec2 pos, int layer, double r = 450.0) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({layer, Shape::circle(pos, r)});
        const int idx = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        b.nets[static_cast<std::size_t>(net)].pads.push_back(idx);
        return idx;
    };

    const int n_gnd = add_n("GND");
    const int n_3v3 = add_n("+3V3");
    const int n_5v = add_n("+5V");

    // GND pads on both wings.
    add_p("G1", "1", n_gnd, {4000, 4000}, -1);
    add_p("G2", "1", n_gnd, {36000, 4000}, -1);
    add_p("G3", "1", n_gnd, {6000, 20000}, -1);
    add_p("G4", "1", n_gnd, {34000, 20000}, -1);

    // +3V3 on left wing top (including a castellated edge pad at x=250 inside edge_inset=600!)
    // AND on right wing top, while +5V occupies the lower connecting bridge [12..28 mm, y=2..6 mm].
    add_p("P3_C1", "1", n_3v3, {250, 18000}, 0, 500.0);    // castellated edge pin on left rim
    add_p("P3_L1", "1", n_3v3, {7000, 19000}, 0);
    add_p("P3_L2", "1", n_3v3, {11000, 15000}, 0);
    add_p("P3_R1", "1", n_3v3, {29000, 19000}, 0);
    add_p("P3_R2", "1", n_3v3, {39750, 18000}, 0, 500.0);  // castellated edge pin on right rim

    add_p("P5_M1", "1", n_5v, {12000, 4000}, 0);
    add_p("P5_M2", "1", n_5v, {20000, 4000}, 0);
    add_p("P5_M3", "1", n_5v, {28000, 4000}, 0);

    RouterOptions opt;
    opt.edge_clearance_um = 600.0;
    opt.plane_specs = {"GND:In1.Cu", "+3V3:In2.Cu", "+5V:In2.Cu"};
    opt.threads = 1;

    const PowerPlanePlanReport plan = plan_power_planes(b, opt);
    REQUIRE(plan.enabled);
    int n_3v3_zones = 0, n_5v_zones = 0;
    std::vector<Shape> in2_3v3, in2_5v;
    for (const auto& pz : plan.zones) {
        REQUIRE(pz.outline_dsn.size() >= 3);
        // No zone vertex may enter the concave cutout region (16000..24000, 8000..24000).
        for (const Vec2& pt : pz.outline_dsn) {
            CHECK_FALSE((pt.x > 16050.0 && pt.x < 23950.0 && pt.y > 8050.0));
        }
        if (pz.layer_name == "In2.Cu" && pz.net_name == "+3V3") {
            ++n_3v3_zones;
            in2_3v3.push_back(Shape::polygon(pz.outline_dsn));
        }
        if (pz.layer_name == "In2.Cu" && pz.net_name == "+5V") {
            ++n_5v_zones;
            in2_5v.push_back(Shape::polygon(pz.outline_dsn));
        }
    }
    // Multi-component geodesic split preserves +3V3 on BOTH wings and records a bridge channel!
    CHECK(n_3v3_zones >= 2);
    CHECK(n_5v_zones >= 1);
    CHECK(plan.bridge_channels_detected >= 1);
    CHECK_FALSE(plan.split_bridge_channels.empty());
    // Exact clearance holds between every +3V3 and +5V split zone.
    for (const Shape& s3 : in2_3v3) {
        for (const Shape& s5 : in2_5v) {
            CHECK(dist_shape_shape(s3, s5) >= 200.0 - 1.0);
        }
    }

    // Route at 1t and 4t: 0 verifier violations, deterministic 1t == 4t.
    RouteResult r1 = route_board(b, opt);
    RouterOptions opt4 = opt;
    opt4.threads = 4;
    RouteResult r4 = route_board(b, opt4);
    CHECK(verify_routes(b, r1, opt).empty());
    CHECK(verify_routes(b, r4, opt4).empty());
    std::ostringstream os1, os4;
    write_ses(os1, b, r1, "det", "det.dsn");
    write_ses(os4, b, r4, "det", "det.dsn");
    CHECK(os1.str() == os4.str());
}

TEST_CASE("power_planes: CLI writes a relaxed thermal to the native pad", "[power_planes][cli][item535]") {
    BoardSpec s;
    s.w = 34000;
    s.h = 18000;
    s.width = 350;
    s.comps = {{"TP1", "G1", 5000, 9000}, {"TP1", "G2", 16000, 9000}, {"TP1", "G3", 27000, 9000}};
    s.nets = {{"GND", {"G1-1", "G2-1", "G3-1"}}};
    // Block the east and west spokes. The north and south gaps admit a 280 um spoke, but not 350 um.
    s.extra_library = "    (image Stop (pin Block 1 0 0))\n"
                      "    (padstack Block (shape (circle B.Cu 200)) (attach off))\n";
    s.comps.push_back({"Stop", "E", 17200, 9000});
    s.comps.push_back({"Stop", "W", 14800, 9000});
    s.comps.push_back({"Stop", "N", 15525, 10050});
    s.comps.push_back({"Stop", "S", 15525, 7950});
    for (const auto* ref : {"E", "W", "N", "S"}) s.nets.push_back({ref, {std::string(ref) + "-1"}});

    TempDir d("thermal");
    const auto pcb = d.write("in.kicad_pcb", R"pcb((kicad_pcb (version 20240108) (generator pcbnew)
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 0 "") (net 1 "GND")
      (footprint "Test:Pad" (layer "F.Cu") (at 16 -9)
        (property "Reference" "G2" (at 0 0) (layer "F.SilkS"))
        (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "GND")))))pcb");
    const auto routed = d.at("out.kicad_pcb");
    const auto report = d.at("report.json");
    std::ostringstream out, err;
    const int rc = run_cli({"--input", d.write("board.dsn", make_dsn(s)), "--output", d.at("board.ses"),
                            "--plane", "GND:B.Cu", "--pcb-in", pcb, "--pcb-out", routed, "--report", report,
                            "--threads", "1"}, out, err);
    INFO(err.str());
    REQUIRE(rc == kExitOk);
    std::ifstream file(report);
    const std::string json{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    CHECK_THAT(json, ContainsSubstring(R"("thermal_pad_overrides": [{"ref": "G2", "pin": "1", "net": "GND", "layer": "B.Cu")"));
    const auto board = read_kicad_pcb_file(routed);
    REQUIRE(board.footprints.size() == 1);
    REQUIRE(board.footprints.front().pads.size() == 1);
    const auto& pad = board.footprints.front().pads.front();
    CHECK(pad.thermal_gap_um == 160.0);
    CHECK(pad.thermal_bridge_width_um == 280.0);
}

TEST_CASE("power_planes item93: bounded outer-layer starved-thermal local clearance relaxation before solid fallback",
          "[power_planes][kicad_pcb][item93]") {
    BoardSpec s;
    s.w = 34000;
    s.h = 18000;
    s.layers = 2;
    s.comps = {
        {"TP1", "G1", 5000, 9000},
        {"TP1", "G2", 16000, 9000},   // relaxable outer-layer starved thermal pad
        {"TP1", "G3", 27000, 9000},   // tightly boxed -> must fall back to solid connect
        {"TP1", "G4", 21500, 14000},  // anchor pad
    };
    s.nets = {{"GND", {"G1-1", "G2-1", "G3-1", "G4-1"}}, {"SIG", {}}};
    Board b = read_dsn(make_dsn(s));
    const int gi = b.net_index("GND");
    const int si = b.net_index("SIG");
    REQUIRE(gi >= 0);
    REQUIRE(si >= 0);

    // Give GND a wide thermal relief (gap=300 um, spoke=350 um) on B.Cu so foreign tracks placed
    // at an intermediate distance starve the wide 350 um spokes on G2 while permitting relaxed
    // 200..240 um spokes with full legal clearance!
    RouterOptions opt;
    opt.plane_specs = {"GND:B.Cu"};
    opt.threads = 1;
    PowerPlanePlanReport rep = plan_power_planes(b, opt);
    REQUIRE(rep.zones.size() == 1);
    rep.zones[0].thermal_gap_um = 300.0;
    rep.zones[0].thermal_bridge_width_um = 350.0;
    rep.zones[0].clearance_um = 200.0;
    rep.zones[0].min_thickness_um = 150.0;

    RouteResult res;
    res.nets.resize(b.nets.size());
    // G2 is at (16000, 9000), TP1 pad radius ~850 um -> pad edge at 850.
    // Block East & West of G2 completely, and place two vertical tracks flanking the North/South
    // spoke corridors at x = 16000 +/- 480 (width 200 -> inner edge at +/- 380):
    //   - Baseline spoke half_w=175 + clr=200 + 20 = 395 > 380 => BLOCKED (0 spokes)!
    //   - Relaxed spoke (0.8x -> spoke=280 -> half_w=140) + clr=200 + 20 = 360 < 380 => CLEAR (2 spokes)!
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{14800, 7800}, {14800, 10200}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{17200, 7800}, {17200, 10200}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{15520, 9750}, {15520, 9950}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{16480, 9750}, {16480, 9950}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{15520, 8050}, {15520, 8250}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{16480, 8050}, {16480, 8250}}});

    // Tightly box G3 at (27000, 9000) on all 4 sides at distance 1150 from center -> even relaxed fails -> solid!
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{25850, 7850}, {28150, 7850}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{25850, 10150}, {28150, 10150}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{25850, 7850}, {25850, 10150}}});
    res.nets[static_cast<std::size_t>(si)].wires.push_back({1, 200.0, {{28150, 7850}, {28150, 10150}}});

    verify_and_stitch_power_planes(b, opt, opt, res, rep);
    CHECK(rep.starved_thermals_detected >= 2);
    CHECK(rep.starved_thermals_relaxed >= 1);
    CHECK(rep.starved_thermals_upgraded >= 1);

    bool g2_relaxed = false, g2_solid = false, g3_solid = false;
    for (const auto& tp : rep.thermal_pad_overrides) {
        if (tp.ref == "G2") {
            g2_relaxed = true;
            CHECK(tp.thermal_gap_um < 300.0);
            CHECK(tp.thermal_bridge_width_um < 350.0);
            CHECK(tp.valid_spokes_before < 2);
            CHECK(tp.valid_spokes_after >= 2);
        }
    }
    for (const auto& sp : rep.solid_pad_overrides) {
        if (sp.ref == "G2") g2_solid = true;
        if (sp.ref == "G3") g3_solid = true;
    }
    CHECK(g2_relaxed);
    CHECK_FALSE(g2_solid);
    CHECK(g3_solid);

    // High-current ampacity guard: if G2 carries 10 A, relaxed spokes cannot satisfy ampacity -> falls back to solid.
    RouterOptions hi_opt = opt;
    hi_opt.net_currents.push_back({"GND", 10.0, 10.0, 25.0, "", ""});
    PowerPlanePlanReport hi_rep = plan_power_planes(b, hi_opt);
    REQUIRE(hi_rep.zones.size() == 1);
    hi_rep.zones[0].thermal_gap_um = 300.0;
    hi_rep.zones[0].thermal_bridge_width_um = 350.0;
    hi_rep.zones[0].clearance_um = 200.0;
    hi_rep.zones[0].min_thickness_um = 150.0;
    RouteResult hi_res;
    hi_res.nets.resize(b.nets.size());
    hi_res.nets[static_cast<std::size_t>(si)].wires = res.nets[static_cast<std::size_t>(si)].wires;
    verify_and_stitch_power_planes(b, hi_opt, hi_opt, hi_res, hi_rep);
    bool g2_solid_hi = false;
    for (const auto& sp : hi_rep.solid_pad_overrides) {
        if (sp.ref == "G2") g2_solid_hi = true;
    }
    CHECK(g2_solid_hi);

    // Lossless KiCadPcb round-trip of KiCadPadThermalEdit (insert + in-place replace).
    const std::string minimal_pcb =
        "(kicad_pcb (version 20240108) (generator pcbnew)\n"
        "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
        "  (net 0 \"\") (net 1 \"GND\")\n"
        "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 16 9)\n"
        "    (property \"Reference\" \"G2\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 1.7 1.7) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        ")\n";
    KiCadPcb doc = read_kicad_pcb(minimal_pcb);
    KiCadEditSet ed;
    ed.set_pad_thermal_relief.push_back({"G2", "1", 200.0, 220.0, Vec2{16000.0, 9000.0}});
    const std::string out1 = doc.write_with_edits(ed);
    KiCadPcb doc2 = read_kicad_pcb(out1);
    REQUIRE(doc2.footprints.size() == 1);
    REQUIRE(doc2.footprints[0].pads.size() == 1);
    REQUIRE(doc2.footprints[0].pads[0].thermal_gap_um.has_value());
    REQUIRE(doc2.footprints[0].pads[0].thermal_bridge_width_um.has_value());
    CHECK(std::abs(*doc2.footprints[0].pads[0].thermal_gap_um - 200.0) < 1e-3);
    CHECK(std::abs(*doc2.footprints[0].pads[0].thermal_bridge_width_um - 220.0) < 1e-3);

    // Second edit updates in place cleanly.
    KiCadEditSet ed2;
    ed2.set_pad_thermal_relief.push_back({"G2", "1", 150.0, 180.0, Vec2{16000.0, 9000.0}});
    const std::string out2 = doc2.write_with_edits(ed2);
    KiCadPcb doc3 = read_kicad_pcb(out2);
    REQUIRE(doc3.footprints[0].pads[0].thermal_gap_um.has_value());
    CHECK(std::abs(*doc3.footprints[0].pads[0].thermal_gap_um - 150.0) < 1e-3);
    CHECK(std::abs(*doc3.footprints[0].pads[0].thermal_bridge_width_um - 180.0) < 1e-3);

    // Unmatched thermal override throws cleanly.
    KiCadEditSet bad_ed;
    bad_ed.set_pad_thermal_relief.push_back({"NOPE", "1", 150.0, 180.0, std::nullopt});
    CHECK_THROWS_AS(doc.write_with_edits(bad_ed), std::invalid_argument);
}

TEST_CASE("power_planes item93: single-plane boxed SMD thermal pad drops via into opposing pour and width stepping works",
          "[power_planes][current_sizing][item93]") {
    // 2-layer board with GND:B.Cu pour and a boxed F.Cu SMD thermal pad completely ringed on
    // F.Cu by foreign traces so only a direct via drop into the surviving B.Cu pour can stitch it.
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.comps = {
        {"TP1", "G1", 4000, 8000},
        {"TP1", "G2", 20000, 8000},
        {"SMD1", "U1", 12000, 8000},  // boxed F.Cu SMD pad
    };
    s.nets = {{"GND", {"G1-1", "G2-1", "U1-1"}}, {"SIG", {}}};
    Board b = read_dsn(make_dsn(s));
    const int si = b.net_index("SIG");
    REQUIRE(si >= 0);

    RouterOptions opt;
    opt.plane_specs = {"GND:B.Cu"};
    opt.threads = 1;
    PowerPlanePlanReport rep = plan_power_planes(b, opt);
    REQUIRE(rep.zones.size() == 1);

    RouteResult res;
    res.nets.resize(b.nets.size());
    // Box U1-1 on F.Cu on all 4 sides with a closed ring of foreign traces (x=10000..14000, y=6000..10000).
    res.nets[static_cast<std::size_t>(si)].wires.push_back({0, 250.0, {{10000, 6000}, {14000, 6000}, {14000, 10000}, {10000, 10000}, {10000, 6000}}});

    verify_and_stitch_power_planes(b, opt, opt, res, rep);
    CHECK(rep.islands_remaining == 0);
    CHECK(rep.bridge_vias_placed >= 1);
    CHECK(verify_routes(b, res, opt).empty());

    // Per-branch and per-layer width stepping plan via plan_net_width_steps().
    BoardSpec s4;
    s4.w = 24000;
    s4.h = 16000;
    s4.layers = 4;
    s4.comps = {{"TP1", "U1", 4000, 8000}, {"TP1", "U2", 12000, 8000}, {"TP1", "R1", 20000, 8000}};
    s4.nets = {{"+5V", {"U1-1", "U2-1", "R1-1"}}};
    Board b4 = read_dsn(make_dsn(s4));
    const int p5 = b4.net_index("+5V");
    REQUIRE(p5 >= 0);
    RouterOptions wopt;
    wopt.layer_copper_thickness_um = {{"F.Cu", 35.0}, {"In1.Cu", 17.5}, {"In2.Cu", 17.5}, {"B.Cu", 35.0}};
    wopt.net_currents = {
        {"+5V", 3.0, 10.0, 25.0, "U1-1", "U2-1"},
        {"+5V", 0.5, 10.0, 25.0, "U2-1", "R1-1"},
    };
    const NetWidthStepPlan wplan = plan_net_width_steps(b4, p5, wopt);
    CHECK(wplan.net_name == "+5V");
    REQUIRE(wplan.branches.size() >= 2);
    REQUIRE(wplan.governing_per_layer.size() == 4);
    // 0.5 oz inner layers require strictly wider traces than 1 oz outer layers.
    CHECK(wplan.governing_per_layer[1].required_width_um > wplan.governing_per_layer[0].required_width_um);
    CHECK(wplan.governing_per_layer[0].required_width_um == wplan.governing_per_layer[3].required_width_um);
    // 3.0 A trunk requires strictly wider trace than 0.5 A branch.
    CHECK(wplan.branches[0].per_layer[0].required_width_um > wplan.branches[1].per_layer[0].required_width_um);
}

TEST_CASE("power_planes item93: ambiguous thermal edit, DSN alias stripping, and CLI bridge/thermal JSON",
          "[power_planes][kicad_pcb][cli][item93]") {
    const std::string dup_pcb =
        "(kicad_pcb (version 20240108) (generator pcbnew)\n"
        "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
        "  (net 0 \"\") (net 1 \"GND\")\n"
        "  (footprint \"Test:Dual\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"J1\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "    (pad \"1\" thru_hole circle (at 5 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        ")\n";
    KiCadPcb doc = read_kicad_pcb(dup_pcb);
    KiCadEditSet amb;
    amb.set_pad_thermal_relief.push_back({"J1", "1", 180.0, 200.0, std::nullopt});
    CHECK_THROWS_AS(doc.write_with_edits(amb), std::invalid_argument);

    // DSN alias "1@0" resolves cleanly with position disambiguation.
    KiCadEditSet alias_ed;
    alias_ed.set_pad_thermal_relief.push_back({"J1", "1@0", 190.0, 210.0, Vec2{10000.0, 10000.0}});
    const std::string alias_out = doc.write_with_edits(alias_ed);
    CHECK(alias_out.find("(thermal_gap 0.19)") != std::string::npos);
    CHECK(alias_out.find("(thermal_bridge_width 0.21)") != std::string::npos);

    // End-to-end CLI report emission for split_bridge_channels & starved_thermals_relaxed.
    const std::filesystem::path tmp = std::filesystem::temp_directory_path() / "hr_item93_cli_cov";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp);
    const std::string dsn_path = (tmp / "split.dsn").string();
    const std::string ses_path = (tmp / "split.ses").string();
    const std::string rep_path = (tmp / "split.json").string();
    {
        BoardSpec s = four_layer_split_spec();
        s.comps.push_back({"SMD1", "P3_FAR_SMD", 44000, 18000});
        s.comps.push_back({"TP1", "P3_FAR_THT", 44000, 10000});
        for (auto& n : s.nets) {
            if (n.name == "+3V3") {
                n.pins.push_back("P3_FAR_SMD-1");
                n.pins.push_back("P3_FAR_THT-1");
            }
        }
        std::ofstream(dsn_path) << make_dsn(s);
    }
    std::ostringstream out_s, err_s;
    const int rc = run_cli({"--input", dsn_path, "--output", ses_path, "--report", rep_path,
                            "--auto-planes", "--threads", "1"}, out_s, err_s);
    CHECK(rc == 0);
    std::string rep_text;
    {
        std::ifstream rf(rep_path);
        rep_text.assign((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
        rf.close();
    }
    CHECK(rep_text.find("\"bridge_channels_detected\"") != std::string::npos);
    CHECK(rep_text.find("\"starved_thermals_relaxed\"") != std::string::npos);
    CHECK(rep_text.find("\"thermal_pad_overrides\"") != std::string::npos);
    CHECK(rep_text.find("\"split_bridge_channels\"") != std::string::npos);
    std::filesystem::remove_all(tmp);
}

TEST_CASE("An outer pad keeps full spokes when a smaller gap gives clearance", "[power_planes][item533][gap533]") {
    BoardSpec s;
    s.comps = {{"TP1", "G1", 3000, 5000}, {"TP1", "G2", 10000, 5000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {}}};
    const Board b = read_dsn(make_dsn(s));
    RouterOptions opt;
    opt.plane_specs = {"GND:B.Cu"};
    opt.relax_thermal_gap = true;
    auto report = plan_power_planes(b, opt);
    REQUIRE(report.zones.size() == 1);
    auto& zone = report.zones[0];
    zone.thermal_gap_um = 800;
    zone.thermal_bridge_width_um = 350;
    zone.min_thickness_um = 150;
    zone.clearance_um = 200;
    RouteResult result;
    result.nets.resize(b.nets.size());
    auto& wires = result.nets.at(static_cast<std::size_t>(b.net_index("SIG"))).wires;
    // Each track blocks the end of a full spoke at the initial gap.
    for (double d : {-2020.0, 2020.0}) {
        wires.push_back({1, 200, {{9300, 5000 + d}, {10700, 5000 + d}}});
        wires.push_back({1, 200, {{10000 + d, 4300}, {10000 + d, 5700}}});
    }
    verify_and_stitch_power_planes(b, opt, opt, result, report);
    REQUIRE(report.thermal_pad_overrides.size() == 1);
    const auto& pad = report.thermal_pad_overrides.front();
    CHECK(pad.ref == "G2");
    CHECK(pad.valid_spokes_before == 0);
    CHECK(pad.valid_spokes_after >= 2);
    CHECK(pad.thermal_gap_um == 520);
    CHECK(pad.thermal_bridge_width_um == 350);
    CHECK(report.solid_pad_overrides.empty());
    CHECK(report.zones.front().clearance_um == 200);

    // The live test uses the same copper and the actual pad edit.
    const std::string original = R"pcb((kicad_pcb (version 20241229) (generator "hyperroute_test")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "GND") (net 2 "SIG")
  (gr_rect (start 0 0) (end 20 10) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
  (footprint "Test:Pad" (layer "F.Cu") (at 10 5)
    (property "Reference" "G2" (at 0 0) (layer "F.SilkS") hide)
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8)
      (layers "*.Cu" "*.Mask") (net 1 "GND") (thermal_bridge_angle 0)))
  (footprint "Test:Pad" (layer "F.Cu") (at 3 5)
    (property "Reference" "G1" (at 0 0) (layer "F.SilkS") hide)
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8)
      (layers "*.Cu" "*.Mask") (net 1 "GND") (thermal_bridge_angle 0)))
  (segment (start 9.3 2.98) (end 10.7 2.98) (width 0.2) (layer "B.Cu") (net 2))
  (segment (start 9.3 7.02) (end 10.7 7.02) (width 0.2) (layer "B.Cu") (net 2))
  (segment (start 7.98 4.3) (end 7.98 5.7) (width 0.2) (layer "B.Cu") (net 2))
  (segment (start 12.02 4.3) (end 12.02 5.7) (width 0.2) (layer "B.Cu") (net 2))
  (zone (net 1) (net_name "GND") (layer "B.Cu") (hatch edge 0.5)
    (connect_pads (clearance 0.2)) (min_thickness 0.15)
    (fill yes (thermal_gap 0.8) (thermal_bridge_width 0.35))
    (polygon (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10))))))pcb";
    KiCadEditSet edits;
    edits.set_pad_thermal_relief.push_back({pad.ref, pad.pin, pad.thermal_gap_um,
                                           pad.thermal_bridge_width_um, Vec2{10000, 5000}});
    const auto edited = read_kicad_pcb(original).write_with_edits(edits);
    CHECK_THAT(edited, ContainsSubstring("(thermal_gap 0.52)"));
    CHECK(edited.find("(zone_connect 2)") == std::string::npos);
    if (const char* dir = std::getenv("KR_THERMAL_FIXTURE_DIR")) {
        REQUIRE((std::ofstream(fs::path(dir) / "before.kicad_pcb") << original).good());
        REQUIRE((std::ofstream(fs::path(dir) / "after.kicad_pcb") << edited).good());
    }
}

TEST_CASE("The current plane option needs a known layer and a demand", "[power_planes][cli][item533]") {
    TempDir dir("current_plane");
    BoardSpec s;
    s.layers = 4;
    s.comps = {{"TP1", "J1", 4000, 5000}, {"TP1", "J2", 16000, 5000}};
    s.nets = {{"+5V", {"J1-1", "J2-1"}}};
    const auto input = dir.write("board.dsn", make_dsn(s));
    const auto pcb = dir.write("board.kicad_pcb", sample_kicad_4layer(true, 0.070));
    const auto report = dir.at("result.json");
    auto run = [&](std::vector<std::string> options) {
        std::vector<std::string> args{"--input", input, "--output", dir.at("board.ses"),
                                      "--report", report, "--threads", "1", "--relax-thermal-gap"};
        args.insert(args.end(), options.begin(), options.end());
        std::ostringstream out, err;
        const auto code = run_cli(args, out, err);
        CAPTURE(code, err.str());
        return code;
    };
    CHECK(run({"--current-plane"}) == kExitUsage);
    CHECK(run({"--current-plane", "In1.Cu"}) == kExitUsage);
    CHECK(run({"--current-plane", "In9.Cu", "--pcb-in", pcb, "--net-current", "+5V:2A"}) == kExitUsage);
    REQUIRE(run({"--current-plane", "In1.Cu", "--current-plane", "In2.Cu", "--pcb-in", pcb,
                 "--net-current", "+5V:2A"}) == kExitOk);
    std::ifstream file(report);
    const std::string json((std::istreambuf_iterator<char>(file)), {});
    CHECK_THAT(json, ContainsSubstring("Estimate only. Assume a continuous plane"));
    CHECK_THAT(json, ContainsSubstring("distance=200 um"));
}
