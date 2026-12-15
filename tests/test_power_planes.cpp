// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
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
    CHECK(r_shr.power_planes.zones[0].copper_thickness_um == 35.0);

    // Solid-connect net (--plane-solid-nets GND) keeps dedicated vias even when plane_share_um > 0.
    RouterOptions solid = shared;
    solid.plane_solid_nets = {"GND"};
    RouteResult r_sol = route_board(b, solid);
    CHECK(verify_routes(b, r_sol, solid).empty());
    REQUIRE(r_sol.power_planes.zones.size() == 1);
    CHECK(r_sol.power_planes.zones[0].connect_pads_mode == "yes");
    CHECK(r_sol.nets[static_cast<std::size_t>(gnd_i)].vias.size() ==
          r_ded.nets[static_cast<std::size_t>(gnd_i)].vias.size());

    // Existing fixed stitching via inside the zone is recognized as a shared tap when --plane-share > 0.
    BoardSpec s_stitch = s;
    s_stitch.wiring = "    (via \"Via[0-3]_600:300_um\" 7500 5000 (net GND))\n";
    Board b_stitch = read_dsn(make_dsn(s_stitch));
    RouteResult r_st = route_board(b_stitch, shared);
    CHECK(verify_routes(b_stitch, r_st, shared).empty());
    CHECK(plane_copper_connected(b_stitch, r_st, b_stitch.net_index("GND"), /*existing=*/true));
}

TEST_CASE("power_planes: local pour, 6-layer assignment, 2-layer handling, and non-rectangular outline", "[power_planes]") {
    // 1. 2-layer board with --auto-planes skips automatic inner planes; explicit --plane GND:B.Cu works.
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
        CHECK(plan.zones.empty());
        CHECK(!plan.notes.empty());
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
