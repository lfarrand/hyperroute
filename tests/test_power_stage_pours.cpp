// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/current_sizing.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/power_planes.hpp"
#include "kr/power_stage_pours.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Build a clean-room 4-layer synchronous buck KiCad 10 PCB (45 x 33 mm).
// Optional choke_sw adds opposing foreign GND pads that pinch the /SW bridge
// below 250 um after zone refill to exercise post-refill neck failure & rollback.
std::string make_buck_kicad_pcb(bool choke_sw = false) {
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20260206)\n"
      << "\t(generator \"hyperroute_test\")\n"
      << "\t(generator_version \"10.0\")\n"
      << "\t(general\n"
      << "\t\t(thickness 1.6)\n"
      << "\t\t(legacy_teardrops no)\n"
      << "\t)\n"
      << "\t(paper \"A4\")\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(1 \"In1.Cu\" power)\n"
      << "\t\t(2 \"In2.Cu\" power)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(32 \"B.Adhes\" user \"B.Adhesive\")\n"
      << "\t\t(33 \"F.Adhes\" user \"F.Adhesive\")\n"
      << "\t\t(34 \"B.Paste\" user)\n"
      << "\t\t(35 \"F.Paste\" user)\n"
      << "\t\t(36 \"B.SilkS\" user \"B.Silkscreen\")\n"
      << "\t\t(37 \"F.SilkS\" user \"F.Silkscreen\")\n"
      << "\t\t(38 \"B.Mask\" user)\n"
      << "\t\t(39 \"F.Mask\" user)\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t\t(48 \"B.Fab\" user)\n"
      << "\t\t(49 \"F.Fab\" user)\n"
      << "\t)\n"
      << "\t(setup\n"
      << "\t\t(stackup\n"
      << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.5))\n"
      << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.06) (material \"FR4\") (epsilon_r 4.5))\n"
      << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.5))\n"
      << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t)\n"
      << "\t\t(pad_to_mask_clearance 0)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"GND\")\n"
      << "\t(net 2 \"/VIN\")\n"
      << "\t(net 3 \"/SW\")\n"
      << "\t(net 4 \"/VOUT\")\n"
      << "\t(net 5 \"/HG\")\n"
      << "\t(net 6 \"/LG\")\n"
      << "\t(net 7 \"/FB\")\n"
      << "\t(gr_rect (start 0 0) (end 45 33) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"00000000-0000-0000-0000-000000000001\"))\n";

    auto add_fp = [&](const std::string& ref, double fx, double fy,
                      const std::vector<std::tuple<std::string, double, double, double, double, int, std::string>>& pads,
                      int uid_base) {
        o << "\t(footprint \"FP_" << ref << "\"\n"
          << "\t\t(layer \"F.Cu\")\n"
          << "\t\t(uuid \"00000000-0000-0000-0000-" << std::setw(12) << std::setfill('0') << uid_base << "\")\n"
          << "\t\t(at " << fx << " " << fy << ")\n"
          << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -5.0 0) (layer \"F.Fab\") (uuid \"00000000-0000-0000-0001-"
          << std::setw(12) << std::setfill('0') << uid_base << "\") (effects (font (size 1 1) (thickness 0.15))))\n"
          << "\t\t(property \"Value\" \"" << ref << "\" (at 0 2 0) (layer \"F.Fab\") (uuid \"00000000-0000-0000-0002-"
          << std::setw(12) << std::setfill('0') << uid_base << "\") (effects (font (size 1 1) (thickness 0.15))))\n";
        int pi = 1;
        for (const auto& [pnum, px, py, sx, sy, nid, nname] : pads) {
            o << "\t\t(pad \"" << pnum << "\" smd rect (at " << px << " " << py << ") (size " << sx << " " << sy
              << ") (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net " << nid << " \"" << nname
              << "\") (uuid \"00000000-0000-0000-0003-" << std::setw(12) << std::setfill('0') << (uid_base * 10 + pi) << "\"))\n";
            ++pi;
        }
        o << "\t)\n";
    };

    // Input connector J1 & input bulk cap C1 (/VIN + GND)
    add_fp("J1", 4.5, 13.0, {
        {"1", 0.0, -3.0, 2.2, 2.2, 2, "/VIN"},
        {"2", 0.0,  3.0, 2.2, 2.2, 1, "GND"}
    }, 10);
    add_fp("C1", 10.0, 13.0, {
        {"1", 0.0, -3.0, 1.6, 2.0, 2, "/VIN"},
        {"2", 0.0,  3.0, 1.6, 2.0, 1, "GND"}
    }, 20);

    // High-side MOSFET Q1 (/VIN, /SW, /HG)
    add_fp("Q1", 17.0, 11.0, {
        {"1", -2.0, -1.0, 1.8, 2.0, 2, "/VIN"},
        {"2",  2.0, -1.0, 1.8, 2.0, 3, "/SW"},
        {"3", -1.0,  4.0, 1.0, 1.0, 5, "/HG"}
    }, 30);

    // Low-side MOSFET Q2 (/SW, GND, /LG)
    add_fp("Q2", 19.0, 18.5, {
        {"1",  0.0, -2.5, 1.8, 2.0, 3, "/SW"},
        {"2",  0.0,  2.5, 1.8, 2.0, 1, "GND"},
        {"3", -4.0,  2.5, 1.0, 1.0, 6, "/LG"}
    }, 40);

    // Power inductor L1 (/SW -> /VOUT)
    add_fp("L1", 28.0, 12.0, {
        {"1", -3.5, 0.0, 2.4, 3.2, 3, "/SW"},
        {"2",  3.5, 0.0, 2.4, 3.2, 4, "/VOUT"}
    }, 50);

    // Output bulk cap C6 & output terminal block J2 (/VOUT + GND)
    add_fp("C6", 37.5, 15.0, {
        {"1", 0.0, -3.0, 1.6, 2.0, 4, "/VOUT"},
        {"2", 0.0,  3.0, 1.6, 2.0, 1, "GND"}
    }, 60);
    add_fp("J2", 41.5, 15.0, {
        {"1", 0.0, -3.0, 2.2, 2.2, 4, "/VOUT"},
        {"2", 0.0,  3.0, 2.2, 2.2, 1, "GND"}
    }, 70);

    // Buck controller U1 (GND, /HG, /LG, /FB)
    add_fp("U1", 12.5, 26.5, {
        {"1", -3.0, 0.0, 0.9, 1.2, 1, "GND"},
        {"2", -1.0, 0.0, 0.9, 1.2, 5, "/HG"},
        {"3",  1.0, 0.0, 0.9, 1.2, 6, "/LG"},
        {"4",  3.0, 0.0, 0.9, 1.2, 7, "/FB"}
    }, 80);

    // Feedback sense resistor R1 (/VOUT -> /FB)
    add_fp("R1", 35.0, 26.5, {
        {"1",  2.5, 0.0, 1.0, 1.0, 4, "/VOUT"},
        {"2", -1.5, 0.0, 1.0, 1.0, 7, "/FB"}
    }, 90);

    if (choke_sw) {
        // Two opposing GND obstacle pads flanking the corridor between Q1-2/Q2-1 and L1-1.
        // Leaving only a ~0.12 mm copper pinch after 0.24 mm zone clearance (< 250 um min_neck_um).
        add_fp("OBS1", 21.7, 7.0, {
            {"1", 0.0, 0.0, 1.6, 6.2, 1, "GND"}
        }, 100);
        add_fp("OBS2", 21.7, 17.5, {
            {"1", 0.0, 0.0, 1.6, 13.5, 1, "GND"}
        }, 110);
    }

    o << ")\n";
    return o.str();
}

// Build a routable DSN-frame (Y-up) Board matching the buck KiCad PCB exactly.
Board make_buck_board(const std::string& pcb_text) {
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    Board b;
    b.name = "buck";
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.boundaries.push_back({{0.0, 0.0}, {45000.0, 0.0}, {45000.0, -33000.0}, {0.0, -33000.0}});
    for (const auto& lname : pcb.copper_layer_names()) {
        Layer ly;
        ly.name = lname;
        b.layers.push_back(std::move(ly));
    }
    ViaPadstack vp;
    vp.name = "Via[0-3]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = static_cast<int>(b.layers.size()) - 1;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);

    for (const auto& kn : pcb.nets) {
        if (kn.name.empty()) continue;
        Net n;
        n.name = kn.name;
        n.width = b.default_width;
        n.clearance = b.default_clearance;
        n.via = 0;
        b.nets.push_back(std::move(n));
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& kp : fp.pads) {
            Pad pad;
            pad.ref = fp.reference;
            pad.pin = kp.pad_number;
            pad.net = b.net_index(kp.net_name);
            pad.pos = {kp.position_um.x, -kp.position_um.y};
            const double hx = 0.5 * kp.size_um.x;
            const double hy = 0.5 * kp.size_um.y;
            const Shape rect = Shape::rect(pad.pos.x - hx, pad.pos.y - hy,
                                           pad.pos.x + hx, pad.pos.y + hy);
            if (kp.pad_type == "thru_hole") {
                pad.copper.push_back({-1, rect});
            } else {
                for (const auto& cl : kp.copper_layers) {
                    const int li = b.layer_index(cl);
                    if (li >= 0) pad.copper.push_back({li, rect});
                }
            }
            const int pidx = static_cast<int>(b.pads.size());
            b.pads.push_back(std::move(pad));
            if (b.pads.back().net >= 0) {
                b.nets[static_cast<std::size_t>(b.pads.back().net)].pads.push_back(pidx);
            }
        }
    }
    return b;
}

// Connectivity helper that counts multilayer PlannedPlaneZone polygons as copper.
bool power_stage_copper_connected(const Board& b, const RouteResult& r, int ni) {
    struct Item {
        int layer;
        Shape shape;
        int pad;
    };
    std::vector<Item> items;
    const Net& net = b.nets[static_cast<std::size_t>(ni)];
    for (std::size_t k = 0; k < net.pads.size(); ++k) {
        for (const auto& cs : b.pads[static_cast<std::size_t>(net.pads[k])].copper) {
            items.push_back({cs.layer, cs.shape, static_cast<int>(k)});
        }
    }
    for (const auto& w : r.nets[static_cast<std::size_t>(ni)].wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            items.push_back({w.layer, Shape::capsule(w.pts[k], w.pts[k + 1], 0.5 * w.width), -1});
        }
    }
    for (const auto& v : r.nets[static_cast<std::size_t>(ni)].vias) {
        items.push_back({-1, Shape::circle(v.pos, 0.5 * b.vias[static_cast<std::size_t>(v.padstack)].diameter), -1});
    }
    for (const auto& pz : r.power_planes.zones) {
        if (pz.net != ni || pz.outline_dsn.size() < 3) continue;
        const std::vector<int> ls = pz.layers.empty() ? std::vector<int>{pz.layer} : pz.layers;
        for (int li : ls) {
            items.push_back({li, Shape::polygon(pz.outline_dsn), -1});
        }
    }
    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int x) -> int {
        return up[static_cast<std::size_t>(x)] == x ? x : up[static_cast<std::size_t>(x)] = find(up[static_cast<std::size_t>(x)]);
    };
    std::vector<int> first_shape(net.pads.size(), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const std::size_t p_idx = static_cast<std::size_t>(items[i].pad);
        if (first_shape[p_idx] < 0) first_shape[p_idx] = static_cast<int>(i);
        else up[static_cast<std::size_t>(find(static_cast<int>(i)))] = find(first_shape[p_idx]);
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (items[i].layer >= 0 && items[j].layer >= 0 && items[i].layer != items[j].layer) continue;
            if (dist_shape_shape(items[i].shape, items[j].shape) <= 1.0) {
                up[static_cast<std::size_t>(find(static_cast<int>(i)))] = find(static_cast<int>(j));
            }
        }
    }
    int root = -1;
    for (std::size_t k = 0; k < net.pads.size(); ++k) {
        if (first_shape[k] < 0) return false;
        const int r_id = find(first_shape[k]);
        if (root < 0) root = r_id;
        else if (r_id != root) return false;
    }
    return true;
}

bool live_kicad_available() {
    const int rc1 = std::system("kicad-cli --version >/dev/null 2>&1");
    const int rc2 = std::system("python3 -c \"import pcbnew\" >/dev/null 2>&1");
    return rc1 == 0 && rc2 == 0;
}

struct TempDirGuard {
    fs::path dir;
    explicit TempDirGuard(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_ps_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// Refill zones in a KiCadPcb using live KiCad 10 pcbnew.ZONE_FILLER.
bool refill_with_kicad_pcbnew(const fs::path& work_dir, const KiCadPcb& in_pcb,
                              KiCadPcb& out_pcb, std::string& err_msg) {
    const fs::path in_path = work_dir / "in.kicad_pcb";
    const fs::path out_path = work_dir / "refilled.kicad_pcb";
    const fs::path py_path = work_dir / "refill.py";
    {
        std::ofstream f(in_path, std::ios::binary);
        f << in_pcb.raw_text;
    }
    {
        std::ofstream f(py_path, std::ios::binary);
        f << "import pcbnew, sys\n"
          << "b = pcbnew.LoadBoard(sys.argv[1])\n"
          << "filler = pcbnew.ZONE_FILLER(b)\n"
          << "ok = filler.Fill(b.Zones())\n"
          << "assert ok, 'ZONE_FILLER.Fill failed'\n"
          << "b.Save(sys.argv[2])\n";
    }
    const std::string cmd = "python3 \"" + py_path.string() + "\" \"" + in_path.string() + "\" \"" +
                            out_path.string() + "\" >/dev/null 2>&1";
    if (std::system(cmd.c_str()) != 0 || !fs::exists(out_path)) {
        err_msg = "KiCad pcbnew ZONE_FILLER failed";
        return false;
    }
    out_pcb = read_kicad_pcb_file(out_path.string());
    return true;
}

// Run kicad-cli pcb drc --format json --refill-zones and return (violations, unconnected).
bool run_kicad_drc(const fs::path& work_dir, const fs::path& pcb_path,
                   int& out_violations, int& out_unconnected) {
    const fs::path drc_json = work_dir / "drc.json";
    const fs::path parse_out = work_dir / "drc_counts.txt";
    const std::string cmd = "kicad-cli pcb drc --format json --refill-zones --output \"" +
                            drc_json.string() + "\" \"" + pcb_path.string() + "\" >/dev/null 2>&1";
    if (std::system(cmd.c_str()) != 0 || !fs::exists(drc_json)) return false;
    const std::string py =
        "python3 -c \"import json,sys; d=json.load(open(sys.argv[1])); "
        "open(sys.argv[2],'w').write(f'{len(d.get(\\\"violations\\\",[]))} {len(d.get(\\\"unconnected_items\\\",[]))}')\" \"" +
        drc_json.string() + "\" \"" + parse_out.string() + "\"";
    if (std::system(py.c_str()) != 0 || !fs::exists(parse_out)) return false;
    std::ifstream pf(parse_out);
    out_violations = -1;
    out_unconnected = -1;
    pf >> out_violations >> out_unconnected;
    return out_violations >= 0 && out_unconnected >= 0;
}

// Build a synthetic filled KiCadZone with a rectangular or hourglass polygon for fast offline tests.
KiCadFilledPolygon make_rect_filled_poly(const std::string& layer, const std::string& net,
                                         double x0, double y0, double x1, double y1) {
    KiCadFilledPolygon fp;
    fp.layer = layer;
    fp.net_name = net;
    fp.pts_um = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    for (const Vec2& p : fp.pts_um) fp.bbox_um.add(p);
    return fp;
}

KiCadFilledPolygon make_choked_bridge_poly(const std::string& layer, const std::string& net,
                                           double neck_width_um) {
    // Two wide pads at x=[0..2000] and x=[4000..6000] (y=[0..2000]), joined by a narrow neck
    // of height `neck_width_um` centered at y=1000 across x=[2000..4000].
    const double y_lo = 1000.0 - 0.5 * neck_width_um;
    const double y_hi = 1000.0 + 0.5 * neck_width_um;
    KiCadFilledPolygon fp;
    fp.layer = layer;
    fp.net_name = net;
    fp.pts_um = {
        {0.0, 0.0}, {2000.0, 0.0}, {2000.0, y_lo}, {4000.0, y_lo},
        {4000.0, 0.0}, {6000.0, 0.0}, {6000.0, 2000.0}, {4000.0, 2000.0},
        {4000.0, y_hi}, {2000.0, y_hi}, {2000.0, 2000.0}, {0.0, 2000.0}
    };
    for (const Vec2& p : fp.pts_um) fp.bbox_um.add(p);
    return fp;
}

std::string ses_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "buck.ses", "buck.dsn");
    return os.str();
}

}  // namespace

TEST_CASE("zone_families declarative RoutingPlan JSON round-trip and validation", "[power_stage_pours][routing_plan]") {
    RoutingPlan plan = make_default_autoroute_plan();
    plan.stages.insert(plan.stages.begin(), PlanStage{
        "auto_planes", PlanStageKind::AutoPlanes, true, true, false,
        AutoPlanesStageParams{{}, 0.0, {}, true, false, true}
    });

    ZoneFamilySpec fam;
    fam.id = "buck_main";
    fam.emit_multilayer = true;
    fam.default_min_neck_um = 250.0;

    ZoneFamilyMemberSpec sw;
    sw.name = "Compact SW bridge";
    sw.net = "/SW";
    sw.role = PowerStageRole::SwitchNode;
    sw.layers = {"F.Cu"};
    sw.required_pads = {"Q1-2", "Q2-1", "L1-1"};
    sw.connect_pads_mode = "yes";
    sw.priority = 4;
    sw.clearance_um = 240.0;
    sw.min_thickness_um = 180.0;
    sw.min_neck_um = 250.0;
    sw.max_load_vias = 0;

    ZoneFamilyMemberSpec vout;
    vout.name = "Output bus";
    vout.net = "/VOUT";
    vout.role = PowerStageRole::OutputBus;
    vout.layers = {"F.Cu"};
    vout.required_pads = {"L1-2", "C6-1", "J2-1"};
    vout.connect_pads_mode = "thru_hole_only";
    vout.priority = 3;
    ParallelTransferSpec pt;
    pt.target_zone_name = "Parallel output bus";
    pt.target_layers = {"In2.Cu", "B.Cu"};
    pt.anchor_pad = "L1-2";
    pt.declared_current_a = 5.0;
    pt.temp_rise_c = 20.0;
    pt.via_diameter_um = 600.0;
    pt.via_drill_um = 300.0;
    pt.via_plating_um = 20.0;
    pt.via_pitch_um = 900.0;
    pt.min_vias = 0;
    pt.parallel_sharing_factor = 0.85;
    vout.parallel_transfer = pt;

    ZoneFamilyMemberSpec gnd;
    gnd.name = "Ground return";
    gnd.net = "GND";
    gnd.role = PowerStageRole::GroundPlane;
    gnd.layers = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
    gnd.connect_pads_mode = "thermal";
    gnd.priority = 0;
    gnd.whole_board = true;

    fam.members = {sw, vout, gnd};
    plan.zone_families = {fam};

    REQUIRE(validate_routing_plan(plan).empty());
    const std::string json1 = serialize_routing_plan_json(plan);
    REQUIRE_THAT(json1, ContainsSubstring("\"zone_families\""));
    REQUIRE_THAT(json1, ContainsSubstring("\"power_stage_pours\": true"));
    REQUIRE_THAT(json1, ContainsSubstring("\"max_load_vias\": 0"));
    REQUIRE_THAT(json1, ContainsSubstring("\"parallel_transfer\""));

    const PlanParseResult parsed = parse_routing_plan_json(json1);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan == plan);
    REQUIRE(serialize_routing_plan_json(parsed.plan) == json1);

    // Plugin serializer refuses zone_families cleanly.
    REQUIRE_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);

    // Role round-trip.
    REQUIRE(parse_power_stage_role(power_stage_role_name(PowerStageRole::Custom)) == PowerStageRole::Custom);
    REQUIRE(parse_power_stage_role(power_stage_role_name(PowerStageRole::SwitchNode)) == PowerStageRole::SwitchNode);
    REQUIRE(parse_power_stage_role(power_stage_role_name(PowerStageRole::InputBus)) == PowerStageRole::InputBus);
    REQUIRE(parse_power_stage_role(power_stage_role_name(PowerStageRole::OutputBus)) == PowerStageRole::OutputBus);
    REQUIRE(parse_power_stage_role(power_stage_role_name(PowerStageRole::GroundPlane)) == PowerStageRole::GroundPlane);
    REQUIRE_FALSE(parse_power_stage_role("unknown_role").has_value());

    // Strict validation errors: inverted priorities, invalid connect_pads, bad transfer, unknown key.
    {
        RoutingPlan bad = plan;
        bad.zone_families[0].members[0].priority = 2;  // SW (2) <= VOUT (3) on F.Cu
        bad.zone_families[0].members[1].connect_pads_mode = "invalid_mode";
        bad.zone_families[0].members[0].max_load_vias = -1;
        bad.zone_families[0].members[1].parallel_transfer->via_drill_um = 700.0;  // >= diameter
        bad.zone_families[0].members[1].parallel_transfer->parallel_sharing_factor = 1.5;
        const auto errs = validate_routing_plan(bad);
        REQUIRE(errs.size() >= 5);
    }
    {
        const std::string bad_json =
            "{\"schema_version\": 1, \"zone_families\": [{\"id\": \"f1\", \"unknown_k\": 1, "
            "\"members\": [{\"name\": \"m\", \"net\": \"/SW\", \"role\": \"bogus\", \"layers\": [\"F.Cu\"], "
            "\"bad_field\": 2, \"parallel_transfer\": {\"target_zone_name\": \"p\", \"target_layers\": [\"B.Cu\"], "
            "\"anchor_pad\": \"L1-2\", \"extra_pt\": 3}}]}], \"stages\": [{\"id\": \"r\", \"stage\": \"route\", \"params\": {}}]}";
        const PlanParseResult pr = parse_routing_plan_json(bad_json);
        REQUIRE_FALSE(pr.ok);
        REQUIRE(pr.errors.size() >= 4);
    }
}

TEST_CASE("power-stage buck synthesis: priority 4>3>0, 0 SW vias, 5-via L1 transfer, 1t==4t, default identity",
          "[power_stage_pours]") {
    const std::string pcb_text = make_buck_kicad_pcb(/*choke_sw=*/false);
    const KiCadPcb base_pcb = read_kicad_pcb(pcb_text);
    const Board board = make_buck_board(pcb_text);

    // 1. Default routing (power_stage_pours OFF) must stay clean and emit zero power-stage zones.
    RouterOptions def_opt;
    def_opt.threads = 1;
    def_opt.stackup = base_pcb.stackup;
    const RouteResult def_r1 = route_board(board, def_opt);
    const RouteResult def_r2 = route_board(board, def_opt);
    REQUIRE_FALSE(def_r1.power_planes.enabled);
    REQUIRE(def_r1.power_planes.zones.empty());
    REQUIRE(ses_text(board, def_r1) == ses_text(board, def_r2));

    // 2. Opt-in --power-stage-pours with 5.0 A @ 20 C on /VOUT (IPC-2152 -> 5 transfer vias at L1-2).
    RouterOptions ps_opt;
    ps_opt.threads = 1;
    ps_opt.power_stage_pours = true;
    ps_opt.stackup = base_pcb.stackup;
    ps_opt.net_currents.push_back({"/VOUT", 5.0, 20.0, 25.0, "", ""});

    const RouteResult r1t = route_board(board, ps_opt);
    REQUIRE(r1t.power_planes.enabled);
    REQUIRE(r1t.power_planes.zones.size() == 5);
    REQUIRE(r1t.power_planes.transfer_clusters.size() >= 1);

    // Verify priorities: SW=4, VIN=3, VOUT=3, Parallel VOUT=3 (In2.Cu+B.Cu), GND=0 (4-layer).
    const PlannedPlaneZone* z_sw = nullptr;
    const PlannedPlaneZone* z_vin = nullptr;
    const PlannedPlaneZone* z_vout = nullptr;
    const PlannedPlaneZone* z_vout_par = nullptr;
    const PlannedPlaneZone* z_gnd = nullptr;
    for (const auto& pz : r1t.power_planes.zones) {
        if (pz.net_name == "/SW") z_sw = &pz;
        else if (pz.net_name == "/VIN") z_vin = &pz;
        else if (pz.net_name == "/VOUT" && pz.layer_names.size() == 1) z_vout = &pz;
        else if (pz.net_name == "/VOUT" && pz.layer_names.size() == 2) z_vout_par = &pz;
        else if (pz.net_name == "GND") z_gnd = &pz;
    }
    REQUIRE(z_sw != nullptr);
    REQUIRE(z_vin != nullptr);
    REQUIRE(z_vout != nullptr);
    REQUIRE(z_vout_par != nullptr);
    REQUIRE(z_gnd != nullptr);
    REQUIRE(z_sw->priority == 4);
    REQUIRE(z_vin->priority == 3);
    REQUIRE(z_vout->priority == 3);
    REQUIRE(z_vout_par->priority == 3);
    REQUIRE(z_gnd->priority == 0);
    REQUIRE(z_sw->connect_pads_mode == "yes");
    REQUIRE(z_gnd->layer_names.size() == 4);
    REQUIRE(z_vout_par->layer_names == std::vector<std::string>{"In2.Cu", "B.Cu"});

    // Verify 0 load vias on /SW and 5-via parallel transfer cluster at L1-2.
    const int sw_idx = board.net_index("/SW");
    const int vout_idx = board.net_index("/VOUT");
    REQUIRE(sw_idx >= 0);
    REQUIRE(vout_idx >= 0);
    REQUIRE(r1t.nets[static_cast<std::size_t>(sw_idx)].vias.empty());
    const PowerStageTransferCluster* l1_cl = nullptr;
    for (const auto& cl : r1t.power_planes.transfer_clusters) {
        if (cl.anchor_pad == "L1-2") l1_cl = &cl;
    }
    REQUIRE(l1_cl != nullptr);
    REQUIRE(l1_cl->required_vias == 5);
    REQUIRE(l1_cl->placed_vias == 5);
    REQUIRE(l1_cl->via_positions_dsn.size() == 5);
    REQUIRE(r1t.nets[static_cast<std::size_t>(vout_idx)].vias.size() >= 5);

    // Verify zero router clearance violations and full connectivity across all nets.
    REQUIRE(verify_routes(board, r1t, ps_opt).empty());
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (board.nets[ni].pads.size() >= 2) {
            REQUIRE(power_stage_copper_connected(board, r1t, static_cast<int>(ni)));
        }
    }

    // Plan item 358: a hole at a gap of 700 um from the first via of the group. The distance is 600 um for one net and
    // 800 um for two nets.
    for (const bool same : {true, false}) {
        INFO("same net " << same);
        const Vec2 first = l1_cl->via_positions_dsn.front();
        Board holes = board;
        PadClearance hole;
        hole.uuid = "hole";
        hole.net = same ? vout_idx : sw_idx;
        hole.holes.push_back(Shape::circle({first.x, first.y + 150 + 700 + 200}, 200));
        holes.pad_clearances.push_back(hole);
        RouterOptions opt = ps_opt;
        opt.power_stage_pours = false;
        opt.hole_to_hole_um = 600;
        opt.hole_to_hole_other_net_um = 800;
        const auto report = synthesize_power_stage_pours(holes, opt, r1t.power_planes.resolved_zone_families);
        const auto cluster = std::find_if(report.transfer_clusters.begin(), report.transfer_clusters.end(),
                                          [](const auto& c) { return c.anchor_pad == "L1-2"; });
        REQUIRE(cluster != report.transfer_clusters.end());
        REQUIRE_FALSE(cluster->via_positions_dsn.empty());
        double nearest = 1e9;
        for (const Vec2& via : cluster->via_positions_dsn) nearest = std::min(nearest, dist_point_shape(via, hole.holes[0]) - 150);
        REQUIRE(nearest >= (same ? 600 : 800));
        REQUIRE((nearest < 701) == same);
    }

    // Verify native multilayer emission via planned_zone_to_kicad + KiCadZone::on_layer.
    const KiCadZone k_gnd = planned_zone_to_kicad(*z_gnd, 0);
    REQUIRE(k_gnd.layers.size() == 4);
    REQUIRE(k_gnd.on_layer("F.Cu"));
    REQUIRE(k_gnd.on_layer("In1.Cu"));
    REQUIRE(k_gnd.on_layer("In2.Cu"));
    REQUIRE(k_gnd.on_layer("B.Cu"));
    REQUIRE_FALSE(k_gnd.on_layer("In3.Cu"));
    const std::string gnd_sexpr = format_kicad_zone(k_gnd, 0, true);
    REQUIRE_THAT(gnd_sexpr, ContainsSubstring("(layers \"F.Cu\" \"In1.Cu\" \"In2.Cu\" \"B.Cu\")"));
    REQUIRE_THAT(gnd_sexpr, ContainsSubstring("(priority 0)"));

    // Verify 1t == 4t byte-identical determinism.
    RouterOptions ps_opt_4t = ps_opt;
    ps_opt_4t.threads = 4;
    const RouteResult r4t = route_board(board, ps_opt_4t);
    REQUIRE(ses_text(board, r1t) == ses_text(board, r4t));
    REQUIRE(r1t.power_planes.zones.size() == r4t.power_planes.zones.size());
    REQUIRE(r1t.power_planes.transfer_clusters[0].via_positions_dsn.size() ==
            r4t.power_planes.transfer_clusters[0].via_positions_dsn.size());
    for (std::size_t vi = 0; vi < r1t.power_planes.transfer_clusters[0].via_positions_dsn.size(); ++vi) {
        REQUIRE(r1t.power_planes.transfer_clusters[0].via_positions_dsn[vi].x ==
                r4t.power_planes.transfer_clusters[0].via_positions_dsn[vi].x);
        REQUIRE(r1t.power_planes.transfer_clusters[0].via_positions_dsn[vi].y ==
                r4t.power_planes.transfer_clusters[0].via_positions_dsn[vi].y);
    }

    // Also verify emit_multilayer = false emits per-layer zones cleanly.
    ZoneFamilySpec single_fam = r1t.power_planes.resolved_zone_families.front();
    single_fam.emit_multilayer = false;
    RouterOptions single_opt = ps_opt;
    single_opt.power_stage_pours = false;
    const PowerStageSynthesisReport srep = synthesize_power_stage_pours(board, single_opt, {single_fam});
    REQUIRE(srep.enabled);
    REQUIRE(srep.zones.size() == 9);  // SW(1) + VIN(1) + VOUT(1) + Parallel(2) + GND(4)
}

TEST_CASE("post-refill neck measurement, all 8 audit codes, board_audit JSON, and rollback",
          "[power_stage_pours][board_audit]") {
    // 1. Direct neck-width accuracy check on wide vs choked bridge polygons.
    const Box pad_a{200.0, 400.0, 1400.0, 1600.0};
    const Box pad_b{4600.0, 400.0, 5800.0, 1600.0};

    const KiCadFilledPolygon wide_poly = make_choked_bridge_poly("F.Cu", "/SW", 1000.0);
    const NeckMeasurement wide_nm = measure_polygon_terminal_neck_um(wide_poly, pad_a, pad_b);
    REQUIRE(wide_nm.connected);
    REQUIRE(wide_nm.min_neck_um >= 900.0);

    const KiCadFilledPolygon narrow_poly = make_choked_bridge_poly("F.Cu", "/SW", 160.0);
    const NeckMeasurement narrow_nm = measure_polygon_terminal_neck_um(narrow_poly, pad_a, pad_b);
    REQUIRE(narrow_nm.connected);
    REQUIRE(narrow_nm.min_neck_um < 250.0);
    REQUIRE(narrow_nm.min_neck_um >= 100.0);

    // 2. Exercise all 8 PowerStageAuditCode findings deterministically on synthetic KiCadPcb.
    const std::string pcb_text = make_buck_kicad_pcb(/*choke_sw=*/false);
    KiCadPcb pcb = read_kicad_pcb(pcb_text);

    ZoneFamilySpec fam;
    fam.id = "audit_all_codes";
    ZoneFamilyMemberSpec sw;
    sw.name = "Compact SW bridge";
    sw.net = "/SW";
    sw.role = PowerStageRole::SwitchNode;
    sw.layers = {"F.Cu"};
    sw.required_pads = {"Q1-2", "L1-1"};
    sw.priority = 4;
    sw.min_neck_um = 250.0;
    sw.max_load_vias = 0;

    ZoneFamilyMemberSpec vout;
    vout.name = "Output bus";
    vout.net = "/VOUT";
    vout.role = PowerStageRole::OutputBus;
    vout.layers = {"F.Cu"};
    vout.required_pads = {"L1-2", "C6-1"};
    vout.priority = 3;
    vout.min_neck_um = 250.0;
    ParallelTransferSpec pt;
    pt.target_zone_name = "Parallel output bus";
    pt.target_layers = {"In2.Cu", "B.Cu"};
    pt.anchor_pad = "L1-2";
    pt.min_vias = 5;
    vout.parallel_transfer = pt;

    ZoneFamilyMemberSpec gnd;
    gnd.name = "Ground return";
    gnd.net = "GND";
    gnd.role = PowerStageRole::GroundPlane;
    gnd.layers = {"F.Cu", "In1.Cu"};
    gnd.priority = 0;
    gnd.whole_board = true;

    fam.members = {sw, vout, gnd};

    // Case A: MissingZone on all members.
    {
        const PowerStageAuditReport rep = audit_power_stage_pours(pcb, {fam});
        REQUIRE(rep.enabled);
        REQUIRE_FALSE(rep.passed);
        REQUIRE_FALSE(rep.findings.empty());
        REQUIRE(rep.findings[0].code == PowerStageAuditCode::MissingZone);
    }

    // Case B: UnfilledZone, PriorityOrder, LoadViaExceeded, TransferViaShortfall, TerminalUnconnected,
    // TerminalDisconnected, and NeckTooNarrow.
    {
        KiCadPcb p2 = pcb;
        // SW zone: priority 2 (wrong vs 4 and <= VOUT 3 -> PriorityOrder!), filled with choked neck.
        KiCadZone zsw;
        zsw.name = "Compact SW bridge";
        zsw.net_name = "/SW";
        zsw.layers = {"F.Cu"};
        zsw.priority = 2;
        // Bridge connecting Q1-2 (19000, 10000) to L1-1 (24500, 12000) with 140 um choke in the middle.
        KiCadFilledPolygon sw_fp;
        sw_fp.layer = "F.Cu";
        sw_fp.net_name = "/SW";
        sw_fp.pts_um = {
            {17500.0, 8500.0}, {21000.0, 8500.0}, {21000.0, 11930.0}, {22500.0, 11930.0},
            {22500.0, 10000.0}, {26000.0, 10000.0}, {26000.0, 14000.0}, {22500.0, 14000.0},
            {22500.0, 12070.0}, {21000.0, 12070.0}, {21000.0, 12500.0}, {17500.0, 12500.0}
        };
        for (const Vec2& p : sw_fp.pts_um) sw_fp.bbox_um.add(p);
        zsw.filled_polygons.push_back(sw_fp);
        p2.zones.push_back(zsw);

        // Add an illegal SW load via to trigger LoadViaExceeded.
        KiCadVia bad_sw_via;
        bad_sw_via.net_name = "/SW";
        bad_sw_via.position_um = {19500.0, 10500.0};
        bad_sw_via.size_um = 600.0;
        bad_sw_via.drill_um = 300.0;
        bad_sw_via.start_layer = "F.Cu";
        bad_sw_via.end_layer = "B.Cu";
        bad_sw_via.span_layers = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
        p2.vias.push_back(bad_sw_via);

        // VOUT zone: two disconnected islands covering L1-2 and C6-1 -> TerminalDisconnected + TransferViaShortfall.
        KiCadZone zvout;
        zvout.name = "Output bus";
        zvout.net_name = "/VOUT";
        zvout.layers = {"F.Cu"};
        zvout.priority = 3;
        zvout.filled_polygons.push_back(make_rect_filled_poly("F.Cu", "/VOUT", 30000.0, 10000.0, 33000.0, 14000.0));
        zvout.filled_polygons.push_back(make_rect_filled_poly("F.Cu", "/VOUT", 36000.0, 10000.0, 39000.0, 14000.0));
        p2.zones.push_back(zvout);

        // Parallel VOUT zone: present but unfilled -> UnfilledZone.
        KiCadZone zpar;
        zpar.name = "Parallel output bus";
        zpar.net_name = "/VOUT";
        zpar.layers = {"In2.Cu", "B.Cu"};
        zpar.priority = 3;
        p2.zones.push_back(zpar);

        // GND zone: unfilled on In1.Cu -> UnfilledZone.
        KiCadZone zgnd;
        zgnd.name = "Ground return";
        zgnd.net_name = "GND";
        zgnd.layers = {"F.Cu", "In1.Cu"};
        zgnd.priority = 0;
        zgnd.filled_polygons.push_back(make_rect_filled_poly("F.Cu", "GND", 500.0, 500.0, 44500.0, 32500.0));
        p2.zones.push_back(zgnd);

        // Also test TerminalUnconnected by adding a member with an uncontacted pad.
        ZoneFamilySpec fam2 = fam;
        fam2.members[0].required_pads.push_back("Q2-1");  // (19000, 16000) outside sw_fp

        // Run through audit_board with a named BoardAuditOptions variable (no anonymous temporary).
        BoardAuditOptions audit_opt;
        audit_opt.zone_families = {fam2};
        const BoardAuditReport brep = audit_board(p2, nullptr, audit_opt);
        REQUIRE(brep.power_stage_pours.enabled);
        REQUIRE_FALSE(brep.power_stage_pours.passed);
        const auto& rows = brep.finding_witnesses.obligations;
        const auto bridge = std::find_if(rows.begin(), rows.end(), [](const auto& ob) {
            return ob.domain == ElectricalIntentDomain::PowerStageBridge && ob.net_name == "/SW";
        });
        REQUIRE(bridge != rows.end());
        CHECK(bridge->status == ObligationStatus::Violated);
        CHECK(bridge->limit_value == 0.25);
        REQUIRE(bridge->measured_value);
        CHECK(*bridge->measured_value < 0.25);

        std::set<PowerStageAuditCode> seen;
        for (const auto& f : brep.power_stage_pours.findings) seen.insert(f.code);
        REQUIRE(seen.count(PowerStageAuditCode::PriorityOrder) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::UnfilledZone) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::LoadViaExceeded) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::TerminalUnconnected) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::TerminalDisconnected) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::NeckTooNarrow) == 1);
        REQUIRE(seen.count(PowerStageAuditCode::TransferViaShortfall) == 1);

        const std::string ajson = format_board_audit_json(brep);
        REQUIRE_THAT(ajson, ContainsSubstring("\"power_stage_pours\""));
        REQUIRE_THAT(ajson, ContainsSubstring("power_stage.neck_too_narrow"));
        REQUIRE_THAT(ajson, ContainsSubstring("power_stage.load_via_exceeded"));
        REQUIRE_THAT(ajson, ContainsSubstring("power_stage.transfer_via_shortfall"));
    }

    // 3. Offline clean rollback when post-refill check fails (choked neck or refill failure).
    {
        const Board board = make_buck_board(pcb_text);
        RouterOptions opt;
        opt.power_stage_pours = true;
        opt.stackup = pcb.stackup;

        // Refill callback returns unfilled PCB -> audit fails -> exact rollback to base pcb.
        const PowerStageApplyResult rb1 = apply_power_stage_pours_with_rollback(
            pcb, board, opt, {},
            [](const KiCadPcb& cand, KiCadPcb& out_p, std::string&) {
                out_p = cand;  // no filled_polygons populated
                return true;
            });
        REQUIRE_FALSE(rb1.applied);
        REQUIRE(rb1.rolled_back);
        REQUIRE(rb1.resulting_pcb.raw_text == pcb.raw_text);

        // Refill callback returns explicit error -> exact rollback.
        const PowerStageApplyResult rb2 = apply_power_stage_pours_with_rollback(
            pcb, board, opt, {},
            [](const KiCadPcb&, KiCadPcb&, std::string& err_msg) {
                err_msg = "simulated refill backend error";
                return false;
            });
        REQUIRE_FALSE(rb2.applied);
        REQUIRE(rb2.rolled_back);
        REQUIRE(rb2.rollback_reason == "simulated refill backend error");
        REQUIRE(rb2.resulting_pcb.raw_text == pcb.raw_text);
    }
}

TEST_CASE("live KiCad 10.0.9 refill, priority carving, 0 DRC / 0 opens, and choked-SW rollback",
          "[power_stage_pours][live_kicad]") {
    if (!live_kicad_available()) {
        SKIP("kicad-cli or pcbnew is not available in this environment");
    }

    // Part 1: Full routed clean-room 4-layer buck fixture -> refill -> audit_board -> KiCad 10.0.9 DRC.
    {
        TempDirGuard tmp("buck_live");
        const std::string pcb_text = make_buck_kicad_pcb(/*choke_sw=*/false);
        const KiCadPcb base_pcb = read_kicad_pcb(pcb_text);
        const Board board = make_buck_board(pcb_text);

        RouterOptions opt;
        opt.threads = 1;
        opt.power_stage_pours = true;
        opt.stackup = base_pcb.stackup;
        opt.net_currents.push_back({"/VOUT", 5.0, 20.0, 25.0, "", ""});

        const RouteResult res = route_board(board, opt);
        REQUIRE(verify_routes(board, res, opt).empty());

        // Emit lossless tracks, vias, and priority-nested multilayer zones into KiCad 10 PCB.
        KiCadEditSet edits;
        for (std::size_t ni = 0; ni < res.nets.size() && ni < board.nets.size(); ++ni) {
            const std::string& net_name = board.nets[ni].name;
            const KiCadNet* kn = base_pcb.find_net(net_name);
            const int nid = kn ? kn->id : -1;
            for (const auto& w : res.nets[ni].wires) {
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    KiCadSegment seg;
                    seg.start_um = {w.pts[k].x, -w.pts[k].y};
                    seg.end_um = {w.pts[k + 1].x, -w.pts[k + 1].y};
                    seg.width_um = w.width;
                    seg.layer = board.layers[static_cast<std::size_t>(w.layer)].name;
                    seg.net_name = net_name;
                    seg.net_id = nid;
                    edits.add_segments.push_back(std::move(seg));
                }
            }
            for (const auto& v : res.nets[ni].vias) {
                KiCadVia kv = make_kicad_via(board, static_cast<int>(ni), v.padstack, v.pos, true, &base_pcb);
                kv.net_id = nid;
                edits.add_vias.push_back(std::move(kv));
            }
        }
        for (std::size_t zi = 0; zi < res.power_planes.zones.size(); ++zi) {
            KiCadZone kz = planned_zone_to_kicad(res.power_planes.zones[zi], zi);
            if (const KiCadNet* kn = base_pcb.find_net(kz.net_name)) kz.net_id = kn->id;
            edits.add_zones.push_back(std::move(kz));
        }

        const KiCadPcb candidate = read_kicad_pcb(base_pcb.write_with_edits(edits));
        KiCadPcb refilled;
        std::string rerr;
        REQUIRE(refill_with_kicad_pcbnew(tmp.dir, candidate, refilled, rerr));

        // Verify F.Cu GND carved cleanly around /SW, /VIN, /VOUT pads after KiCad refill.
        const KiCadZone* ref_gnd = nullptr;
        for (const auto& z : refilled.zones) {
            if (z.net_name == "GND") ref_gnd = &z;
        }
        REQUIRE(ref_gnd != nullptr);
        REQUIRE(ref_gnd->priority == 0);
        REQUIRE(ref_gnd->layers.size() == 4);
        bool gnd_fcu_filled = false;
        for (const auto& fp : ref_gnd->filled_polygons) {
            if (fp.layer != "F.Cu") continue;
            gnd_fcu_filled = true;
            // SW pad Q1-2 (19000, 10000), VIN pad C1-1 (10000, 10000), VOUT pad L1-2 (31500, 12000)
            // must all be carved out of F.Cu GND!
            REQUIRE_FALSE(point_in_polygon({19000.0, 10000.0}, fp.pts_um));
            REQUIRE_FALSE(point_in_polygon({10000.0, 10000.0}, fp.pts_um));
            REQUIRE_FALSE(point_in_polygon({31500.0, 12000.0}, fp.pts_um));
        }
        REQUIRE(gnd_fcu_filled);

        // Verify post-refill board_audit passes with 0 findings, 0 SW vias, 5 L1 transfer vias.
        BoardAuditOptions audit_opt;
        audit_opt.zone_families = res.power_planes.resolved_zone_families;
        const BoardAuditReport brep = audit_board(refilled, nullptr, audit_opt);
        REQUIRE(brep.power_stage_pours.enabled);
        INFO("audit_json=" << format_power_stage_audit_json(brep.power_stage_pours));
        REQUIRE(brep.power_stage_pours.findings.empty());
        REQUIRE(brep.power_stage_pours.passed);

        // Live KiCad 10.0.9 DRC: 0 violations and 0 unconnected items!
        const fs::path refilled_path = tmp.dir / "refilled.kicad_pcb";
        int drc_viols = -1;
        int drc_unconn = -1;
        REQUIRE(run_kicad_drc(tmp.dir, refilled_path, drc_viols, drc_unconn));
        REQUIRE(drc_viols == 0);
        REQUIRE(drc_unconn == 0);

        // A failed command must not reuse the clean report from the previous run.
        REQUIRE_FALSE(run_kicad_drc(tmp.dir, tmp.dir / "missing.kicad_pcb", drc_viols, drc_unconn));
    }

    // Part 2: Live KiCad 10.0.9 refill on choked /SW obstacle board -> neck failure detected & clean rollback!
    {
        TempDirGuard tmp("buck_choke");
        const std::string choked_text = make_buck_kicad_pcb(/*choke_sw=*/true);
        const KiCadPcb choked_pcb = read_kicad_pcb(choked_text);
        const Board choked_board = make_buck_board(choked_text);

        // Explicitly supply a /SW bridge outline spanning across the obstacle pinch so KiCad's
        // refill carves the choke and post-refill audit detects neck_too_narrow and rolls back cleanly.
        ZoneFamilySpec fam;
        fam.id = "choke_check";
        ZoneFamilyMemberSpec sw;
        sw.name = "Compact SW bridge";
        sw.net = "/SW";
        sw.role = PowerStageRole::SwitchNode;
        sw.layers = {"F.Cu"};
        sw.required_pads = {"Q1-2", "L1-1"};
        sw.connect_pads_mode = "yes";
        sw.priority = 4;
        sw.clearance_um = 240.0;
        sw.min_thickness_um = 100.0;
        sw.min_neck_um = 250.0;
        sw.max_load_vias = 0;
        fam.members = {sw};

        // Place a simple rectangular /SW zone over Q1-2..L1-1 directly so KiCad carves the OBS1/OBS2 pinch.
        KiCadEditSet edits;
        KiCadZone kz;
        kz.name = "Compact SW bridge";
        kz.net_name = "/SW";
        kz.net_id = 3;
        kz.layers = {"F.Cu"};
        kz.priority = 4;
        kz.connect_pads_mode = "yes";
        kz.clearance_um = 240.0;
        kz.min_thickness_um = 100.0;
        kz.outline_um = {{17000.0, 8000.0}, {26500.0, 8000.0}, {26500.0, 15000.0}, {17000.0, 15000.0}};
        edits.add_zones.push_back(kz);

        const KiCadPcb cand = read_kicad_pcb(choked_pcb.write_with_edits(edits));
        KiCadPcb refilled;
        std::string rerr;
        REQUIRE(refill_with_kicad_pcbnew(tmp.dir, cand, refilled, rerr));

        const PowerStageAuditReport arep = audit_power_stage_pours(refilled, {fam});
        REQUIRE_FALSE(arep.passed);
        bool saw_neck_or_disc = false;
        for (const auto& f : arep.findings) {
            if (f.code == PowerStageAuditCode::NeckTooNarrow ||
                f.code == PowerStageAuditCode::TerminalDisconnected) {
                saw_neck_or_disc = true;
            }
        }
        REQUIRE(saw_neck_or_disc);

        // Now verify apply_power_stage_pours_with_rollback rolls back cleanly on the choked board.
        RouterOptions opt;
        opt.stackup = choked_pcb.stackup;
        const PowerStageApplyResult rb = apply_power_stage_pours_with_rollback(
            choked_pcb, choked_board, opt, {fam},
            [&](const KiCadPcb& in_p, KiCadPcb& out_p, std::string& e) {
                return refill_with_kicad_pcbnew(tmp.dir, in_p, out_p, e);
            });
        REQUIRE_FALSE(rb.applied);
        REQUIRE(rb.rolled_back);
        REQUIRE(rb.resulting_pcb.raw_text == choked_pcb.raw_text);
    }
}

TEST_CASE("power-stage pours CLI, RoutingPlanRunner, validation matrix, and edge cases",
          "[power_stage_pours][routing_plan][cli]") {
    const std::string pcb_text = make_buck_kicad_pcb(/*choke_sw=*/false);
    const KiCadPcb base_pcb = read_kicad_pcb(pcb_text);
    const Board board = make_buck_board(pcb_text);

    // 1. Full zone_families JSON parser & validator error matrix.
    const std::vector<std::string> bad_plans = {
        "{\"schema_version\":1,\"zone_families\":42,\"stages\":[{\"id\":\"r\",\"stage\":\"route\",\"params\":{}}]}",
        "{\"schema_version\":1,\"zone_families\":[123],\"stages\":[{\"id\":\"r\",\"stage\":\"route\",\"params\":{}}]}",
        "{\"schema_version\":1,\"zone_families\":[{\"id\":\"\",\"default_min_neck_um\":-5,\"members\":99}],\"stages\":[{\"id\":\"r\",\"stage\":\"route\",\"params\":{}}]}",
        "{\"schema_version\":1,\"zone_families\":[{\"id\":\"dup\",\"members\":[123]},{\"id\":\"dup\",\"members\":[]}],\"stages\":[{\"id\":\"r\",\"stage\":\"route\",\"params\":{}}]}",
        "{\"schema_version\":1,\"zone_families\":[{\"id\":\"f\",\"members\":["
            "{\"name\":\"\",\"net\":\"\",\"layers\":[],\"priority\":200,\"clearance_um\":-1,\"min_thickness_um\":0,"
            "\"min_neck_um\":-1,\"pad_margin_um\":-1,\"parallel_transfer\":7},"
            "{\"name\":\"m1\",\"net\":\"/SW\",\"layers\":[\"F.Cu\"],\"parallel_transfer\":{\"target_zone_name\":\"\","
            "\"target_layers\":[],\"anchor_pad\":\"\",\"declared_current_a\":-1,\"temp_rise_c\":0,"
            "\"via_diameter_um\":0,\"via_drill_um\":0,\"via_plating_um\":0,\"via_pitch_um\":0,\"min_vias\":-1}},"
            "{\"name\":\"m1\",\"net\":\"/SW\",\"layers\":[\"F.Cu\"]}"
        "]}],\"stages\":[{\"id\":\"r\",\"stage\":\"route\",\"params\":{}}]}"
    };
    for (const auto& js : bad_plans) {
        const PlanParseResult pr = parse_routing_plan_json(js);
        REQUIRE_FALSE(pr.ok);
        REQUIRE_FALSE(pr.errors.empty());
    }

    // 2. RoutingPlanRunner executing AutoPlanes (power_stage_pours=true) + Route with explicit zone_families.
    {
        RoutingPlan plan;
        plan.schema_version = kRoutingPlanSchemaVersion;
        plan.name = "buck_plan";
        plan.zone_families = infer_power_stage_zone_families(board, RouterOptions{});
        REQUIRE(plan.zone_families.size() == 1);
        AutoPlanesStageParams ap;
        ap.auto_detect = false;
        ap.power_stage_pours = true;
        plan.stages.push_back({"planes", PlanStageKind::AutoPlanes, true, true, false, ap});
        plan.stages.push_back({"route", PlanStageKind::Route, true, true, false, RouteStageParams{}});

        RoutingPlanRunnerOptions ropt;
        ropt.base_options.threads = 1;
        ropt.base_options.stackup = base_pcb.stackup;
        RoutingPlanRunner runner(ropt);
        const PlanExecutionReport prep = runner.run(board, plan);
        REQUIRE(prep.validation_errors.empty());
        REQUIRE(prep.result.power_planes.enabled);
        REQUIRE(prep.result.power_planes.zones.size() == 5);
    }

    // 3. Combined --auto-planes + --power-stage-pours (supersedes auto whole-board zones on covered layers).
    {
        RouterOptions opt;
        opt.auto_planes = true;
        opt.power_stage_pours = true;
        opt.stackup = base_pcb.stackup;
        const PowerPlanePlanReport rep = plan_power_planes(board, opt);
        REQUIRE(rep.enabled);
        REQUIRE(rep.zones.size() >= 5);
    }

    // 4. Non-rectangular (5-vertex chamfered) board outline + synthesis refusal paths + empty required_pads.
    {
        Board lboard = board;
        lboard.boundaries = {{{0.0, 0.0}, {42000.0, 0.0}, {45000.0, -3000.0}, {45000.0, -33000.0}, {0.0, -33000.0}}};
        RouterOptions opt;
        opt.power_stage_pours = true;
        opt.stackup = base_pcb.stackup;
        const PowerStageSynthesisReport srep = synthesize_power_stage_pours(lboard, opt);
        REQUIRE(srep.enabled);
        REQUIRE(srep.refusals.empty());
        REQUIRE(srep.zones.size() == 5);

        // Board with < 2 layers -> refusal.
        Board one_layer = board;
        one_layer.layers.resize(1);
        ZoneFamilySpec ref_fam;
        ref_fam.id = "refusal_test";
        ZoneFamilyMemberSpec m_ok;
        m_ok.name = "SW no req pads";
        m_ok.net = "/SW";
        m_ok.layers = {"F.Cu"};
        m_ok.priority = 4;
        ref_fam.members = {m_ok};
        const PowerStageSynthesisReport s1 = synthesize_power_stage_pours(one_layer, RouterOptions{}, {ref_fam});
        REQUIRE_FALSE(s1.refusals.empty());

        // Missing net, missing layer, missing required pad, bad parallel transfer anchor, and empty required_pads.
        ZoneFamilySpec mixed_fam;
        mixed_fam.id = "mixed_refusals";
        ZoneFamilyMemberSpec m_bad_net = m_ok;
        m_bad_net.name = "bad_net";
        m_bad_net.net = "/NO_SUCH_NET";
        ZoneFamilyMemberSpec m_bad_layer = m_ok;
        m_bad_layer.name = "bad_layer";
        m_bad_layer.layers = {"In99.Cu"};
        ZoneFamilyMemberSpec m_bad_pad = m_ok;
        m_bad_pad.name = "bad_pad";
        m_bad_pad.required_pads = {"Q1-99"};
        ZoneFamilyMemberSpec m_auto_pads = m_ok;
        m_auto_pads.name = "auto_pads";
        m_auto_pads.required_pads.clear();  // exercises auto pad collection on layer
        ParallelTransferSpec bad_pt;
        bad_pt.target_zone_name = "bad_par";
        bad_pt.target_layers = {"In2.Cu"};
        bad_pt.anchor_pad = "NO_L1-9";
        m_auto_pads.parallel_transfer = bad_pt;
        mixed_fam.members = {m_bad_net, m_bad_layer, m_bad_pad, m_auto_pads};

        const PowerStageSynthesisReport s2 = synthesize_power_stage_pours(board, RouterOptions{}, {mixed_fam});
        REQUIRE(s2.refusals.size() >= 4);
        REQUIRE(s2.zones.size() == 1);

        // apply_power_stage_pours_with_rollback rolls back cleanly when synthesis reports refusals.
        const PowerStageApplyResult rb_ref = apply_power_stage_pours_with_rollback(
            base_pcb, board, RouterOptions{}, {mixed_fam}, nullptr);
        REQUIRE_FALSE(rb_ref.applied);
        REQUIRE(rb_ref.rolled_back);
        REQUIRE(rb_ref.resulting_pcb.raw_text == base_pcb.raw_text);
    }

    // 5. Audit edge cases: missing terminal pad, missing parallel zone, edge-touch contact, unnamed zone match, JSON escaping.
    {
        KiCadPcb epcb = base_pcb;
        KiCadZone z_unnamed;
        z_unnamed.name = "";  // forces fallback match by (net, layer)
        z_unnamed.net_name = "/SW";
        z_unnamed.layers = {"F.Cu"};
        z_unnamed.priority = 4;
        // Edge-touch Q1-2 at (19000, 10000) with size (1800, 2000): polygon covers [19100..26000, 9000..14000]
        // so Q1-2 center is outside [19100..26000] but right half of pad contacts polygon!
        z_unnamed.filled_polygons.push_back(make_rect_filled_poly("F.Cu", "/SW", 19100.0, 9000.0, 26000.0, 14000.0));
        epcb.zones.push_back(z_unnamed);

        ZoneFamilySpec efam;
        efam.id = "esc\"\\\n\r\t";
        ZoneFamilyMemberSpec em;
        em.name = "SW edge";
        em.net = "/SW";
        em.role = PowerStageRole::SwitchNode;
        em.layers = {"F.Cu"};
        em.required_pads = {"Q1-2", "L1-1", "NO_PART-1"};
        em.priority = 4;
        ParallelTransferSpec ept;
        ept.target_zone_name = "MissingParallel";
        ept.target_layers = {"In2.Cu"};
        ept.anchor_pad = "L1-1";
        ept.min_vias = 2;
        em.parallel_transfer = ept;
        efam.members = {em};

        const PowerStageAuditReport erep = audit_power_stage_pours(epcb, {efam});
        REQUIRE_FALSE(erep.passed);
        REQUIRE(erep.members.size() == 1);
        REQUIRE(erep.members[0].contacted_terminals == 2);  // Q1-2 via edge sample + L1-1
        const std::string ejs = format_power_stage_audit_json(erep);
        REQUIRE_THAT(ejs, ContainsSubstring("power_stage.missing_zone"));
        REQUIRE_THAT(ejs, ContainsSubstring("power_stage.terminal_unconnected"));
    }

    // 6. CLI end-to-end: --power-stage-pours + --pcb-in + --pcb-out + --audit-board + standalone --plan audit.
    {
        TempDirGuard tmp("cli_ps");
        const fs::path pcb_path = tmp.dir / "buck.kicad_pcb";
        const fs::path dsn_path = tmp.dir / "buck.dsn";
        const fs::path ses_path = tmp.dir / "buck.ses";
        const fs::path pcb_out_path = tmp.dir / "buck_out.kicad_pcb";
        const fs::path audit_path = tmp.dir / "audit1.json";
        const fs::path audit2_path = tmp.dir / "audit2.json";
        const fs::path plan_path = tmp.dir / "plan.json";
        {
            std::ofstream f(pcb_path, std::ios::binary);
            f << pcb_text;
        }
        // Write a minimal valid Specctra DSN matching buck.kicad_pcb so CLI runs offline anywhere.
        {
            std::ostringstream d;
            d << "(pcb \"buck.dsn\"\n"
              << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad\") (host_version \"10.0\"))\n"
              << "  (resolution um 10)\n"
              << "  (unit um)\n"
              << "  (structure\n"
              << "    (layer F.Cu (type signal))\n"
              << "    (layer In1.Cu (type power))\n"
              << "    (layer In2.Cu (type power))\n"
              << "    (layer B.Cu (type signal))\n"
              << "    (boundary (path pcb 0 0 0 45000 0 45000 -33000 0 -33000 0 0))\n"
              << "    (via \"Via[0-3]_600:300_um\")\n"
              << "    (rule (width 250) (clearance 200))\n"
              << "  )\n"
              << "  (placement\n";
            for (const auto& fp : base_pcb.footprints) {
                d << "    (component \"IMG_" << fp.reference << "\" (place " << fp.reference << " "
                  << fp.position_um.x << " " << -fp.position_um.y << " front 0))\n";
            }
            d << "  )\n  (library\n";
            for (const auto& fp : base_pcb.footprints) {
                d << "    (image \"IMG_" << fp.reference << "\"\n";
                for (const auto& kp : fp.pads) {
                    d << "      (pin \"PS_" << fp.reference << "_" << kp.pad_number << "\" "
                      << kp.pad_number << " " << kp.local_position_um.x << " " << -kp.local_position_um.y << ")\n";
                }
                d << "    )\n";
            }
            for (const auto& fp : base_pcb.footprints) {
                for (const auto& kp : fp.pads) {
                    const double hx = 0.5 * kp.size_um.x;
                    const double hy = 0.5 * kp.size_um.y;
                    d << "    (padstack \"PS_" << fp.reference << "_" << kp.pad_number << "\"\n"
                      << "      (shape (rect F.Cu " << -hx << " " << -hy << " " << hx << " " << hy << "))\n"
                      << "      (attach off)\n    )\n";
                }
            }
            d << "    (padstack \"Via[0-3]_600:300_um\"\n"
              << "      (shape (circle F.Cu 600)) (shape (circle In1.Cu 600))\n"
              << "      (shape (circle In2.Cu 600)) (shape (circle B.Cu 600)) (attach off)\n    )\n"
              << "  )\n  (network\n";
            for (const auto& net : board.nets) {
                d << "    (net \"" << net.name << "\" (pins";
                for (int pi : net.pads) {
                    d << " " << board.pads[static_cast<std::size_t>(pi)].ref << "-"
                      << board.pads[static_cast<std::size_t>(pi)].pin;
                }
                d << "))\n";
            }
            d << "    (class kicad_default";
            for (const auto& net : board.nets) d << " \"" << net.name << "\"";
            d << " (circuit (use_via \"Via[0-3]_600:300_um\")) (rule (width 250) (clearance 200)))\n"
              << "  )\n  (wiring)\n)\n";
            std::ofstream f(dsn_path, std::ios::binary);
            f << d.str();
        }

        std::ostringstream cli_out, cli_err;
        const int rc = run_cli(
            {"--input", dsn_path.string(), "--output", ses_path.string(),
             "--pcb-in", pcb_path.string(), "--pcb-out", pcb_out_path.string(),
             "--power-stage-pours", "--threads", "1",
             "--audit-board", "--audit-json", audit_path.string()},
            cli_out, cli_err);
        REQUIRE((rc == 0 || rc == 1 || rc == 2));
        REQUIRE_THAT(cli_out.str(), ContainsSubstring("routed 3/3 connections"));
        REQUIRE_THAT(cli_err.str(), ContainsSubstring("power stage pours: synthesized 5 zones"));
        REQUIRE(fs::exists(pcb_out_path));
        REQUIRE(fs::exists(audit_path));

        const KiCadPcb out_pcb = read_kicad_pcb_file(pcb_out_path.string());
        REQUIRE(out_pcb.zones.size() == 5);
        bool saw_multilayer_gnd = false;
        for (const auto& z : out_pcb.zones) {
            if (z.net_name == "GND" && z.layers.size() == 4) saw_multilayer_gnd = true;
        }
        REQUIRE(saw_multilayer_gnd);

        // Save plan with zone_families and run standalone --audit-board --plan.
        RoutingPlan splan = make_default_autoroute_plan();
        splan.zone_families = infer_power_stage_zone_families(board, RouterOptions{});
        {
            std::ofstream f(plan_path, std::ios::binary);
            f << serialize_routing_plan_json(splan);
        }
        std::ostringstream cli_out2, cli_err2;
        const int rc2 = run_cli(
            {"--audit-board", "--pcb-in", pcb_out_path.string(),
             "--plan", plan_path.string(), "--audit-json", audit2_path.string()},
            cli_out2, cli_err2);
        REQUIRE((rc2 == 0 || rc2 == 1 || rc2 == 2));
        REQUIRE(fs::exists(audit2_path));
    }
}
