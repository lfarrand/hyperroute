// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/cli.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placer.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "kr/wide_corridors.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDirGuard {
    fs::path dir;
    explicit TempDirGuard(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_wc_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// Build a clean-room 4-layer multi-channel top-side MOSFET (Q1, Q2 on F.Cu) to
// bottom-side current-sense shunt (R1, R2 on B.Cu) KiCad 10 PCB (50 x 36 mm).
std::string make_multichannel_fet_shunt_pcb() {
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
      << "\t\t(1 \"In1.Cu\" signal)\n"
      << "\t\t(2 \"In2.Cu\" signal)\n"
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
      << "\t(net 1 \"CH1_PWR\")\n"
      << "\t(net 2 \"CH2_PWR\")\n"
      << "\t(net 3 \"GATE1\")\n"
      << "\t(net 4 \"GATE2\")\n"
      << "\t(net 5 \"SENSE1\")\n"
      << "\t(net 6 \"SENSE2\")\n"
      << "\t(net 7 \"OBS_NET\")\n"
      << "\t(gr_rect (start 0 0) (end 50 36) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"00000000-0000-0000-0000-000000000001\"))\n";

    auto add_fp = [&](const std::string& ref, const std::string& side_layer, double fx, double fy,
                      const std::vector<std::tuple<std::string, double, double, double, double, int, std::string>>& pads,
                      int uid_base) {
        const std::string paste = (side_layer == "F.Cu") ? "F.Paste" : "B.Paste";
        const std::string mask = (side_layer == "F.Cu") ? "F.Mask" : "B.Mask";
        const std::string fab = (side_layer == "F.Cu") ? "F.Fab" : "B.Fab";
        const std::string mirror = (side_layer == "B.Cu") ? " (justify mirror)" : "";
        o << "\t(footprint \"FP_" << ref << "\"\n"
          << "\t\t(layer \"" << side_layer << "\")\n"
          << "\t\t(uuid \"00000000-0000-0000-0000-" << std::setw(12) << std::setfill('0') << uid_base << "\")\n"
          << "\t\t(at " << fx << " " << fy << ")\n"
          << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -3.5 0) (layer \"" << fab << "\") (uuid \"00000000-0000-0000-0001-"
          << std::setw(12) << std::setfill('0') << uid_base << "\") (effects (font (size 1 1) (thickness 0.15))" << mirror << "))\n"
          << "\t\t(property \"Value\" \"" << ref << "\" (at 0 3.5 0) (layer \"" << fab << "\") (uuid \"00000000-0000-0000-0002-"
          << std::setw(12) << std::setfill('0') << uid_base << "\") (effects (font (size 1 1) (thickness 0.15))" << mirror << "))\n";
        int pi = 1;
        for (const auto& [pnum, px, py, sx, sy, nid, nname] : pads) {
            o << "\t\t(pad \"" << pnum << "\" smd rect (at " << px << " " << py << ") (size " << sx << " " << sy
              << ") (layers \"" << side_layer << "\" \"" << paste << "\" \"" << mask << "\") (net "
              << nid << " \"" << nname
              << "\") (uuid \"00000000-0000-0000-0003-" << std::setw(12) << std::setfill('0')
              << (uid_base * 10 + pi) << "\"))\n";
            ++pi;
        }
        o << "\t)\n";
    };

    // Channel 1: top-side MOSFET Q1 -> bottom-side current-sense shunt R1.
    add_fp("Q1", "F.Cu", 10.0, 10.0, {
        {"1", 0.0,  0.0, 2.2, 2.2, 1, "CH1_PWR"},
        {"2", -3.0, 0.0, 1.0, 1.0, 3, "GATE1"}
    }, 10);
    add_fp("R1", "B.Cu", 39.0, 10.0, {
        {"1", 0.0,  0.0, 2.2, 2.2, 1, "CH1_PWR"},
        {"2", 3.5,  0.0, 1.0, 1.0, 5, "SENSE1"}
    }, 20);

    // Channel 2: top-side MOSFET Q2 -> bottom-side current-sense shunt R2.
    add_fp("Q2", "F.Cu", 10.0, 26.0, {
        {"1", 0.0,  0.0, 2.2, 2.2, 2, "CH2_PWR"},
        {"2", -3.0, 0.0, 1.0, 1.0, 4, "GATE2"}
    }, 30);
    add_fp("R2", "B.Cu", 39.0, 26.0, {
        {"1", 0.0,  0.0, 2.2, 2.2, 2, "CH2_PWR"},
        {"2", 3.5,  0.0, 1.0, 1.0, 6, "SENSE2"}
    }, 40);

    // Foreign top-side obstacle right along the direct CH1 axis to force avoidance.
    add_fp("OBS1", "F.Cu", 22.0, 10.0, {
        {"1", 0.0, 0.0, 2.0, 2.0, 7, "OBS_NET"}
    }, 50);

    // Gate driver & sense controller U1 (top-side, along left/bottom edge).
    add_fp("U1", "F.Cu", 25.0, 32.5, {
        {"1", -4.5, 0.0, 1.0, 1.0, 3, "GATE1"},
        {"2", -1.5, 0.0, 1.0, 1.0, 4, "GATE2"},
        {"3",  1.5, 0.0, 1.0, 1.0, 5, "SENSE1"},
        {"4",  4.5, 0.0, 1.0, 1.0, 6, "SENSE2"}
    }, 60);

    o << ")\n";
    return o.str();
}

Board make_board_from_kicad_pcb(const std::string& pcb_text, double width_um = 50000.0, double height_um = 36000.0) {
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    Board b;
    b.name = "wide_corridor_fixture";
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.boundaries.push_back({{0.0, 0.0}, {width_um, 0.0}, {width_um, -height_um}, {0.0, -height_um}});
    for (const auto& lname : pcb.copper_layer_names()) {
        Layer ly;
        ly.name = lname;
        b.layers.push_back(std::move(ly));
    }
    ViaPadstack vp;
    vp.name = "Via[0-3]_750:350_um";
    vp.diameter = 750.0;
    vp.drill = 350.0;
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
            const Shape rect = Shape::rect(pad.pos.x - hx, pad.pos.y - hy, pad.pos.x + hx, pad.pos.y + hy);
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

Board make_simple_2l_board(double w_um, double h_um) {
    Board b;
    b.name = "simple_2l";
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.boundaries.push_back({{0.0, 0.0}, {w_um, 0.0}, {w_um, h_um}, {0.0, h_um}});
    b.layers.push_back({"F.Cu"});
    b.layers.push_back({"B.Cu"});
    ViaPadstack vp;
    vp.name = "Via[0-1]_750:350_um";
    vp.diameter = 750.0;
    vp.drill = 350.0;
    vp.top = 0;
    vp.bot = 1;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);
    return b;
}

int add_net(Board& b, const std::string& name) {
    Net n;
    n.name = name;
    n.width = b.default_width;
    n.clearance = b.default_clearance;
    n.via = 0;
    b.nets.push_back(std::move(n));
    return static_cast<int>(b.nets.size()) - 1;
}

int add_smd_pad(Board& b, const std::string& ref, const std::string& pin, int net_idx, int layer_idx,
                Vec2 pos, double sx, double sy) {
    Pad pad;
    pad.ref = ref;
    pad.pin = pin;
    pad.net = net_idx;
    pad.pos = pos;
    pad.copper.push_back({layer_idx, Shape::rect(pos.x - 0.5 * sx, pos.y - 0.5 * sy,
                                                 pos.x + 0.5 * sx, pos.y + 0.5 * sy)});
    const int idx = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(pad));
    if (net_idx >= 0) b.nets[static_cast<std::size_t>(net_idx)].pads.push_back(idx);
    return idx;
}

bool zone_and_copper_connected(const Board& b, const RouteResult& r, int ni) {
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
        for (int li : ls) items.push_back({li, Shape::polygon(pz.outline_dsn), -1});
    }
    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int x) -> int {
        return up[static_cast<std::size_t>(x)] == x
                   ? x
                   : up[static_cast<std::size_t>(x)] = find(up[static_cast<std::size_t>(x)]);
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

bool kicad_cli_available() {
#ifdef _WIN32
    return std::system("kicad-cli --version >NUL 2>&1") == 0;
#else
    return std::system("kicad-cli --version >/dev/null 2>&1") == 0;
#endif
}

// Count top-level objects inside a named JSON array field ("violations" / "unconnected_items")
// in KiCad 10.0.9's kicad-cli DRC JSON report without external dependencies.
int count_json_array_objects(const std::string& json_text, const std::string& field_name) {
    const std::string needle = "\"" + field_name + "\"";
    std::size_t pos = json_text.find(needle);
    if (pos == std::string::npos) return -1;
    pos = json_text.find('[', pos + needle.size());
    if (pos == std::string::npos) return -1;
    int depth_arr = 0;
    int depth_obj = 0;
    bool in_str = false;
    bool esc = false;
    int count = 0;
    for (std::size_t i = pos; i < json_text.size(); ++i) {
        const char c = json_text[i];
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '[') {
            ++depth_arr;
        } else if (c == ']') {
            --depth_arr;
            if (depth_arr == 0) return count;
        } else if (c == '{') {
            if (depth_arr == 1 && depth_obj == 0) ++count;
            ++depth_obj;
        } else if (c == '}') {
            --depth_obj;
        }
    }
    return -1;
}

bool run_live_kicad_drc(const fs::path& work_dir, const fs::path& pcb_path,
                        int& out_violations, int& out_unconnected, std::string& out_raw_json) {
    const fs::path drc_json = work_dir / "drc.json";
    std::error_code ec;
    fs::remove(drc_json, ec);
#ifdef _WIN32
    const std::string cmd =
        "kicad-cli pcb drc --refill-zones --all-track-errors --severity-all --format json --output \"" +
        drc_json.string() + "\" \"" + pcb_path.string() + "\" >NUL 2>&1";
#else
    const std::string cmd =
        "kicad-cli pcb drc --refill-zones --all-track-errors --severity-all --format json --output \"" +
        drc_json.string() + "\" \"" + pcb_path.string() + "\" >/dev/null 2>&1";
#endif
    const int rc = std::system(cmd.c_str());
    if (rc != 0 || !fs::exists(drc_json)) return false;
    std::ifstream ifs(drc_json, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    out_raw_json = ss.str();
    out_violations = count_json_array_objects(out_raw_json, "violations");
    out_unconnected = count_json_array_objects(out_raw_json, "unconnected_items");
    return out_violations >= 0 && out_unconnected >= 0;
}

}  // namespace

TEST_CASE("obstacle-avoiding variable-width corridor stays wide in open regions and narrows cleanly at bottlenecks",
          "[wide_corridors]") {
    // 26 x 12 mm board: left pad Q1-1 and right pad R1-1 separated by two opposing foreign
    // obstacle walls leaving a ~1.0 mm clear copper channel in the center.
    Board b = make_simple_2l_board(26000.0, 12000.0);
    const int pwr = add_net(b, "PWR");
    const int obs = add_net(b, "OBS");
    add_smd_pad(b, "Q1", "1", pwr, 0, {4000.0, 6000.0}, 2000.0, 2000.0);
    add_smd_pad(b, "R1", "1", pwr, 0, {22000.0, 6000.0}, 2000.0, 2000.0);
    // Opposing obstacles at x=13000 spanning from edges toward y=6000, leaving ~1.5 mm physical
    // gap -> after 0.25 mm clearances on both sides, ~0.9-1.0 mm legal copper bottleneck.
    add_smd_pad(b, "O1", "1", obs, 0, {13000.0, 2500.0}, 2000.0, 5200.0);  // top edge at y=5100
    add_smd_pad(b, "O2", "1", obs, 0, {13000.0, 9500.0}, 2000.0, 5200.0);  // bottom edge at y=6900

    WideCorridorRuleSpec rule;
    rule.id = "pwr_neck";
    rule.net = "PWR";
    rule.side = WideCorridorSide::Front;
    rule.target_width_mm = 2.0;
    rule.min_width_mm = 0.6;
    rule.clearance_mm = 0.25;

    RouterOptions opt;
    opt.threads = 1;
    opt.wide_corridor_rules = {rule};

    const WideCorridorSynthesisResult synth = synthesize_wide_corridors(b, opt, {rule});
    REQUIRE(synth.report.enabled);
    REQUIRE(synth.report.passed);
    REQUIRE(synth.report.corridors.size() == 1);
    REQUIRE(synth.zones.size() == 1);

    const WideCorridorRuleReport& cr = synth.report.corridors[0];
    CHECK(cr.passed);
    CHECK(cr.refusal_code == WideCorridorRefusalCode::None);
    CHECK(cr.achieved_min_width_um >= 600.0);
    CHECK(cr.achieved_min_width_um < 1900.0);  // Confirmed narrowing through the bottleneck.

    // Outside the bottleneck, the polygon expands to near full target width (~2.0 mm).
    Box poly_bb;
    for (const Vec2& p : synth.zones[0].outline_dsn) poly_bb.add(p);
    CHECK((poly_bb.y1 - poly_bb.y0) >= 1800.0);

    // Must stay clear of both foreign obstacle pads.
    const Shape zshape = Shape::polygon(synth.zones[0].outline_dsn);
    for (const Pad& pad : b.pads) {
        if (pad.net == pwr) continue;
        for (const auto& cs : pad.copper) {
            CHECK(dist_shape_shape(zshape, cs.shape) >= 240.0);
        }
    }

    // End-to-end route_board check: 0 verifier violations and full pad connectivity.
    const RouteResult res = route_board(b, opt);
    REQUIRE(verify_routes(b, res, opt).empty());
    REQUIRE(zone_and_copper_connected(b, res, pwr));
}

TEST_CASE("sequential multi-rule avoidance and deterministic pinched-net pass reordering",
          "[wide_corridors]") {
    // 28 x 16 mm board with two parallel/competing high-current nets sharing a constrained
    // horizontal corridor between top/bottom obstacles.
    Board b = make_simple_2l_board(28000.0, 16000.0);
    const int net_a = add_net(b, "BUS_A");
    const int net_b = add_net(b, "BUS_B");
    const int obs = add_net(b, "OBS");

    // BUS_A runs horizontally at y=8000 (wide target 2.4 mm).
    add_smd_pad(b, "A1", "1", net_a, 0, {4000.0, 8000.0}, 1800.0, 1800.0);
    add_smd_pad(b, "A2", "1", net_a, 0, {24000.0, 8000.0}, 1800.0, 1800.0);

    // BUS_B starts slightly below BUS_A and crosses into a tight upper-right pocket where
    // BUS_A routed first can pinch BUS_B.
    add_smd_pad(b, "B1", "1", net_b, 0, {5000.0, 4200.0}, 1800.0, 1800.0);
    add_smd_pad(b, "B2", "1", net_b, 0, {23000.0, 4200.0}, 1800.0, 1800.0);

    // Central obstacle narrows the vertical space between BUS_A and BUS_B.
    add_smd_pad(b, "O1", "1", obs, 0, {14000.0, 12800.0}, 3000.0, 3400.0);
    add_smd_pad(b, "O2", "1", obs, 0, {14000.0, 1400.0}, 3000.0, 1800.0);

    WideCorridorRuleSpec ra;
    ra.id = "rule_a";
    ra.net = "BUS_A";
    ra.side = WideCorridorSide::Front;
    ra.target_width_mm = 2.6;
    ra.min_width_mm = 0.8;
    ra.clearance_mm = 0.25;
    ra.max_passes = 4;

    WideCorridorRuleSpec rb;
    rb.id = "rule_b";
    rb.net = "BUS_B";
    rb.side = WideCorridorSide::Front;
    rb.target_width_mm = 2.6;
    rb.min_width_mm = 0.8;
    rb.clearance_mm = 0.25;
    rb.max_passes = 4;

    RouterOptions opt;
    opt.threads = 1;
    const WideCorridorSynthesisResult synth = synthesize_wide_corridors(b, opt, {ra, rb});
    REQUIRE(synth.report.enabled);
    REQUIRE(synth.report.passed);
    REQUIRE(synth.zones.size() == 2);
    REQUIRE(synth.report.passes_run >= 1);
    REQUIRE(synth.report.passes_run <= 4);

    // Verify sequential avoidance: synthesized corridors of BUS_A and BUS_B keep full clearance!
    const Shape sa = Shape::polygon(synth.zones[0].outline_dsn);
    const Shape sb = Shape::polygon(synth.zones[1].outline_dsn);
    REQUIRE(synth.zones[0].net != synth.zones[1].net);
    CHECK(dist_shape_shape(sa, sb) >= 240.0);

    // Pinched-net reordering test: place BUS_A directly blocking BUS_B's narrow gate unless BUS_B
    // gets priority in pass 2.
    Board b2 = make_simple_2l_board(24000.0, 14000.0);
    const int n1 = add_net(b2, "NET_1");
    const int n2 = add_net(b2, "NET_2");
    const int ob2 = add_net(b2, "OBS");
    add_smd_pad(b2, "P1", "1", n1, 0, {4000.0, 7000.0}, 1600.0, 1600.0);
    add_smd_pad(b2, "P2", "1", n1, 0, {20000.0, 7000.0}, 1600.0, 1600.0);
    add_smd_pad(b2, "Q1", "1", n2, 0, {4000.0, 4000.0}, 1600.0, 1600.0);
    add_smd_pad(b2, "Q2", "1", n2, 0, {20000.0, 4000.0}, 1600.0, 1600.0);
    // Obstacle pushes NET_1 slightly downward, pinching NET_2 if NET_1 goes first.
    add_smd_pad(b2, "OB", "1", ob2, 0, {12000.0, 10500.0}, 4000.0, 4800.0);

    WideCorridorRuleSpec r1 = ra;
    r1.id = "r1";
    r1.net = "NET_1";
    r1.target_width_mm = 2.4;
    r1.min_width_mm = 0.6;
    WideCorridorRuleSpec r2 = rb;
    r2.id = "r2";
    r2.net = "NET_2";
    r2.target_width_mm = 2.4;
    r2.min_width_mm = 0.6;

    const WideCorridorSynthesisResult s2 = synthesize_wide_corridors(b2, opt, {r1, r2});
    REQUIRE(s2.report.passed);
    REQUIRE(s2.zones.size() == 2);
    CHECK(dist_shape_shape(Shape::polygon(s2.zones[0].outline_dsn),
                           Shape::polygon(s2.zones[1].outline_dsn)) >= 240.0);
}

TEST_CASE("3x3 phase-optimized overlap via stitching maximizes via count, respects via_in_pad=false, and checks inner layers",
          "[wide_corridors]") {
    // 4-layer board: F.Cu (0), In1.Cu (1), In2.Cu (2), B.Cu (3).
    Board b;
    b.name = "stitch_4l";
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.boundaries.push_back({{0.0, 0.0}, {30000.0, 0.0}, {30000.0, 20000.0}, {0.0, 20000.0}});
    b.layers.push_back({"F.Cu"});
    b.layers.push_back({"In1.Cu"});
    b.layers.push_back({"In2.Cu"});
    b.layers.push_back({"B.Cu"});
    ViaPadstack vp;
    vp.name = "Via[0-3]_750:350_um";
    vp.diameter = 750.0;
    vp.drill = 350.0;
    vp.top = 0;
    vp.bot = 3;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);

    const int pwr = add_net(b, "PWR");
    const int sig = add_net(b, "INNER_SIG");

    // Same-net SMD pad inside the left side of the overlap patch to verify via_in_pad=false exclusion.
    add_smd_pad(b, "Q1", "1", pwr, 0, {11500.0, 10000.0}, 1800.0, 1800.0);

    // Foreign signal track on inner layer In1.Cu (layer 1) running right across the (px=0, py=0) grid column!
    FixedWire inner_trk;
    inner_trk.net = sig;
    inner_trk.layer = 1;  // In1.Cu
    inner_trk.width = 250.0;
    inner_trk.pts = {{10400.0, 6000.0}, {10400.0, 14000.0}};
    b.fixed_wires.push_back(inner_trk);

    // 5.2 x 3.4 mm overlap rectangle on both F.Cu and B.Cu.
    const std::vector<Vec2> overlap_rect = {
        {10000.0, 8300.0}, {15200.0, 8300.0}, {15200.0, 11700.0}, {10000.0, 11700.0}
    };

    RouterOptions opt;
    const double via_dia = 750.0;
    const double via_drill = 350.0;
    const double via_pitch = 1050.0;
    const double clr = 200.0;

    // 1. With via_in_pad = false: phase search maximizes legal via count, avoids same-net SMD pad
    //    and avoids the foreign In1.Cu inner-layer track!
    const OverlapStitchResult no_vip = optimize_overlap_via_stitching(
        b, opt, pwr, overlap_rect, overlap_rect, {}, {}, via_dia, via_drill, via_pitch, clr, /*via_in_pad=*/false);
    REQUIRE(no_vip.via_positions_dsn.size() >= 4);
    const int max_phase = *std::max_element(no_vip.phase_via_counts.begin(), no_vip.phase_via_counts.end());
    const int min_phase = *std::min_element(no_vip.phase_via_counts.begin(), no_vip.phase_via_counts.end());
    CHECK(static_cast<int>(no_vip.via_positions_dsn.size()) == max_phase);
    CHECK(max_phase > min_phase);  // 3x3 phase optimization strictly beats sub-optimal alignment!

    const Shape smd_shape = b.pads[0].copper[0].shape;
    const Shape inner_cap = Shape::capsule(inner_trk.pts[0], inner_trk.pts[1], 0.5 * inner_trk.width);
    for (const Vec2& vpos : no_vip.via_positions_dsn) {
        // Must NOT land on or overlap same-net SMD pad when via_in_pad=false.
        CHECK(dist_point_shape(vpos, smd_shape) >= 0.5 * via_dia + opt.clearance_margin_um - 1e-3);
        // Must clear foreign inner-layer In1.Cu track!
        CHECK(dist_point_shape(vpos, inner_cap) >= 0.5 * via_dia + clr + opt.clearance_margin_um - 1e-3);
    }

    // 2. With via_in_pad = true: same-net SMD pad becomes eligible so legal via count increases!
    const OverlapStitchResult with_vip = optimize_overlap_via_stitching(
        b, opt, pwr, overlap_rect, overlap_rect, {}, {}, via_dia, via_drill, via_pitch, clr, /*via_in_pad=*/true);
    CHECK(with_vip.via_positions_dsn.size() > no_vip.via_positions_dsn.size());
    for (const Vec2& vpos : with_vip.via_positions_dsn) {
        // Inner-layer foreign copper is STILL strictly cleared even when via_in_pad=true.
        CHECK(dist_point_shape(vpos, inner_cap) >= 0.5 * via_dia + clr + opt.clearance_margin_um - 1e-3);
    }
}

TEST_CASE("IPC-2152 electrical sign-off refuses silent narrowing and transfer-via shortfalls",
          "[wide_corridors]") {
    // Subcase A: obstacle pinch allows ~0.9 mm width, but declared 12 A @ 10 C on 1 oz Cu requires > 4 mm.
    {
        Board b = make_simple_2l_board(26000.0, 12000.0);
        const int pwr = add_net(b, "HIGH_I");
        const int obs = add_net(b, "OBS");
        add_smd_pad(b, "Q1", "1", pwr, 0, {4000.0, 6000.0}, 2000.0, 2000.0);
        add_smd_pad(b, "R1", "1", pwr, 0, {22000.0, 6000.0}, 2000.0, 2000.0);
        add_smd_pad(b, "O1", "1", obs, 0, {13000.0, 2500.0}, 2000.0, 5200.0);
        add_smd_pad(b, "O2", "1", obs, 0, {13000.0, 9500.0}, 2000.0, 5200.0);

        WideCorridorRuleSpec rule;
        rule.id = "high_i_refuse";
        rule.net = "HIGH_I";
        rule.side = WideCorridorSide::Front;
        rule.target_width_mm = 5.0;
        rule.min_width_mm = 0.4;       // Intentionally smaller than IPC-2152 floor!
        rule.target_current_a = 12.0;  // IPC-2152 @ 10 C, 35 um Cu demands > 4 mm!
        rule.temp_rise_c = 10.0;

        RouterOptions opt;
        opt.threads = 1;
        opt.wide_corridor_rules = {rule};

        const WideCorridorSynthesisResult synth = synthesize_wide_corridors(b, opt, {rule});
        REQUIRE(synth.report.enabled);
        REQUIRE_FALSE(synth.report.passed);
        REQUIRE(synth.zones.empty());  // Kill criterion: NEVER silently emit an under-ampacity zone!
        REQUIRE(synth.report.corridors.size() == 1);
        CHECK_FALSE(synth.report.corridors[0].passed);
        CHECK(synth.report.corridors[0].refusal_code == WideCorridorRefusalCode::NeckBelowAmpacity);
        CHECK(synth.report.corridors[0].ipc_required_width_um > 3000.0);
        CHECK(synth.report.corridors[0].required_min_width_um >= synth.report.corridors[0].ipc_required_width_um);
        CHECK(synth.report.corridors[0].achieved_min_width_um < synth.report.corridors[0].required_min_width_um);
        CHECK_FALSE(synth.report.refusals.empty());

        // Refusal telemetry must also propagate through route_board().
        const RouteResult res = route_board(b, opt);
        REQUIRE(res.wide_corridors.enabled);
        REQUIRE_FALSE(res.wide_corridors.passed);
        REQUIRE(res.wide_corridors.corridors.size() == 1);
        CHECK(res.wide_corridors.corridors[0].refusal_code == WideCorridorRefusalCode::NeckBelowAmpacity);
    }

    // Subcase B: dual-side corridor with a tight overlap pocket refusing a 20-via transfer requirement.
    {
        Board b = make_simple_2l_board(24000.0, 12000.0);
        const int pwr = add_net(b, "DUAL_I");
        const int obs = add_net(b, "OBS");
        add_smd_pad(b, "Q1", "1", pwr, 0, {4000.0, 6000.0}, 2000.0, 2000.0);   // F.Cu
        add_smd_pad(b, "R1", "1", pwr, 1, {20000.0, 6000.0}, 2000.0, 2000.0);  // B.Cu
        // Box the middle region tightly with foreign pads on B.Cu and F.Cu so only ~2-4 vias can fit.
        add_smd_pad(b, "O1", "1", obs, 0, {12000.0, 2200.0}, 8000.0, 4400.0);
        add_smd_pad(b, "O2", "1", obs, 0, {12000.0, 9800.0}, 8000.0, 4400.0);
        add_smd_pad(b, "O3", "1", obs, 1, {12000.0, 2200.0}, 8000.0, 4400.0);
        add_smd_pad(b, "O4", "1", obs, 1, {12000.0, 9800.0}, 8000.0, 4400.0);

        WideCorridorRuleSpec rule;
        rule.id = "dual_via_shortfall";
        rule.net = "DUAL_I";
        rule.side = WideCorridorSide::Both;
        rule.target_width_mm = 1.6;
        rule.min_width_mm = 1.0;
        rule.min_transfer_vias = 25;  // Exceeds what fits in the small overlap pocket!

        RouterOptions opt;
        const WideCorridorSynthesisResult synth = synthesize_wide_corridors(b, opt, {rule});
        REQUIRE(synth.report.enabled);
        REQUIRE_FALSE(synth.report.passed);
        REQUIRE(synth.zones.empty());
        REQUIRE(synth.report.corridors.size() == 1);
        CHECK_FALSE(synth.report.corridors[0].passed);
        CHECK(synth.report.corridors[0].refusal_code == WideCorridorRefusalCode::TransferViaShortfall);
        CHECK(synth.report.corridors[0].achieved_transfer_vias < synth.report.corridors[0].required_transfer_vias);
        CHECK_FALSE(synth.report.refusals.empty());
    }
}

TEST_CASE("placement corridor reservation keeps high-current corridor open vs unreserved control",
          "[wide_corridors][placer]") {
    auto build_board = []() {
        PlacerBoard b;
        b.name = "corridor_place";
        b.outline_um = {{0.0, 0.0}, {30000.0, 0.0}, {30000.0, 20000.0}, {0.0, 20000.0}};

        // Locked top-side MOSFET Q1 and locked bottom-side shunt R1 connected on PHASE_A at y=10000.
        PlacerPart q1;
        q1.ref = "Q1";
        q1.pos_um = {5000.0, 10000.0};
        q1.side = PlacerSide::Front;
        q1.locked = true;
        q1.local_courtyard_um = {-1500.0, -1500.0, 1500.0, 1500.0};
        q1.pins.push_back({"1", "PHASE_A", {0.0, 0.0}, 600.0, false});
        q1.pins.push_back({"2", "SIG_PULL", {0.0, 0.0}, 300.0, false});
        b.parts.push_back(q1);

        PlacerPart r1;
        r1.ref = "R1";
        r1.pos_um = {25000.0, 10000.0};
        r1.side = PlacerSide::Back;
        r1.locked = true;
        r1.local_courtyard_um = {-1500.0, -1500.0, 1500.0, 1500.0};
        r1.pins.push_back({"1", "PHASE_A", {0.0, 0.0}, 600.0, false});
        r1.pins.push_back({"2", "SIG_PULL", {0.0, 0.0}, 300.0, false});
        b.parts.push_back(r1);

        // Movable through-hole part U_BLK connected on SIG_PULL so wirelength alone pulls it
        // straight onto the centerline (15000, 10000) blocking both F.Cu and B.Cu!
        PlacerPart blk;
        blk.ref = "U_BLK";
        blk.pos_um = {15000.0, 10000.0};
        blk.side = PlacerSide::Front;
        blk.locked = false;
        blk.local_courtyard_um = {-2000.0, -2000.0, 2000.0, 2000.0};
        blk.pins.push_back({"1", "SIG_PULL", {0.0, 0.0}, 400.0, true});
        b.parts.push_back(blk);

        b.nets.push_back({"PHASE_A", 2.0, 0.0});
        b.nets.push_back({"SIG_PULL", 1.0, 0.0});
        return b;
    };

    const PlacerBoard base = build_board();

    PlacerCorridorSpec cor;
    cor.id = "phase_a_corridor";
    cor.net = "PHASE_A";
    cor.parts = {"Q1", "R1"};
    cor.side = "both";
    cor.target_width_um = 2400.0;
    cor.min_width_um = 1500.0;
    cor.clearance_um = 300.0;
    cor.transition_zone_um = 2000.0;
    cor.weight = 40.0;

    // 1. Unreserved control (wide_corridors empty): default placement stays intact.
    PlacerOptions ctrl_opt;
    ctrl_opt.mode = PlacerMode::All;
    ctrl_opt.seed = 1;
    const PlacerResult ctrl = place_board(base, {}, ctrl_opt);
    REQUIRE(ctrl.ok);
    REQUIRE(ctrl.report.wide_corridors.empty());
    const auto ctrl_eval = evaluate_placement_corridors(ctrl.board, {cor});
    REQUIRE(ctrl_eval.size() == 1);

    // 2. Corridor-reserved placement: pushes U_BLK off the PHASE_A corridor!
    PlacerOptions res_opt = ctrl_opt;
    res_opt.wide_corridors = {cor};
    const PlacerResult reserved = place_board(base, {}, res_opt);
    REQUIRE(reserved.ok);
    REQUIRE(reserved.report.wide_corridors.size() == 1);
    const PlacerCorridorScore& rsc = reserved.report.wide_corridors[0];
    CHECK(rsc.dual_side);
    CHECK(rsc.satisfied);
    CHECK(rsc.transition_zone_clear);
    CHECK(rsc.estimated_capacity_um >= cor.target_width_um - 1e-3);
    CHECK(rsc.blockage_overlap_um <= ctrl_eval[0].blockage_overlap_um);
    CHECK(rsc.estimated_capacity_um >= ctrl_eval[0].estimated_capacity_um);
    CHECK_THAT(reserved.report.to_json(), ContainsSubstring("\"wide_corridors\""));

    // Confirm U_BLK moved clear of y=10000 in the reserved placement vs centered in the unreserved control.
    const double ctrl_dy = std::abs(ctrl.board.parts[2].pos_um.y - 10000.0);
    const double res_dy = std::abs(reserved.board.parts[2].pos_um.y - 10000.0);
    CHECK(res_dy > ctrl_dy + 500.0);
}

TEST_CASE("RoutingPlan wide_corridors JSON round-trip, strict validation, default-off identity, 1t==4t determinism, and CLI telemetry",
          "[wide_corridors][routing_plan][cli]") {
    // 1. Declarative RoutingPlan round-trip & unknown-key rejection.
    RoutingPlan plan;
    plan.name = "wide_corridor_plan";
    WideCorridorRuleSpec r;
    r.id = "ch1";
    r.net = "CH1_PWR";
    r.parts = {"Q1", "R1"};
    r.side = WideCorridorSide::Both;
    r.target_width_mm = 2.0;
    r.min_width_mm = 1.0;
    r.clearance_mm = 0.25;
    r.target_current_a = 4.0;
    r.temp_rise_c = 20.0;
    r.side_transition_cost = 6.0;
    r.via_in_pad = false;
    r.stitch_via_diameter_mm = 0.75;
    r.stitch_via_drill_mm = 0.35;
    r.stitch_via_pitch_mm = 1.05;
    r.min_transfer_vias = 2;
    r.priority = 3;
    r.max_passes = 4;
    plan.wide_corridors.push_back(r);

    AutoPlanesStageParams ap;
    ap.auto_detect = false;
    ap.wide_corridors = true;
    PlanStage st_ap;
    st_ap.id = "planes";
    st_ap.kind = PlanStageKind::AutoPlanes;
    st_ap.params = ap;
    plan.stages.push_back(st_ap);

    PlanStage st_rt;
    st_rt.id = "route";
    st_rt.kind = PlanStageKind::Route;
    st_rt.params = RouteStageParams{};
    plan.stages.push_back(st_rt);

    const std::string json1 = serialize_routing_plan_json(plan);
    REQUIRE_THAT(json1, ContainsSubstring("\"wide_corridors\""));
    const PlanParseResult parsed = parse_routing_plan_json(json1);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.errors.empty());
    REQUIRE(parsed.plan == plan);
    REQUIRE(serialize_routing_plan_json(parsed.plan) == json1);

    // Unknown key in wide_corridors must be strictly rejected.
    const std::string bad_json = R"({
      "schema_version": 1,
      "wide_corridors": [{"net": "CH1_PWR", "unknown_field": 1}],
      "stages": [{"id": "r", "stage": "route", "params": {}}]
    })";
    const PlanParseResult bad_res = parse_routing_plan_json(bad_json);
    REQUIRE_FALSE(bad_res.ok);
    REQUIRE_FALSE(bad_res.errors.empty());

    // 2. Default-off byte-identity and 1t == 4t deterministic output SHA-256 equality.
    const std::string pcb_text = make_multichannel_fet_shunt_pcb();
    const KiCadPcb base_pcb = read_kicad_pcb(pcb_text);
    const Board board = make_board_from_kicad_pcb(pcb_text);

    RouterOptions off1;
    off1.threads = 1;
    RouterOptions off2;
    off2.threads = 1;
    off2.wide_corridors = false;
    const RouteResult res_off1 = route_board(board, off1);
    const RouteResult res_off2 = route_board(board, off2);
    REQUIRE(res_off1.wide_corridors.enabled == false);
    REQUIRE(res_off2.wide_corridors.enabled == false);
    auto render_ses = [&](const RouteResult& rr) {
        std::ostringstream oss;
        write_ses(oss, board, rr, "fixture.ses", "fixture.dsn");
        return oss.str();
    };
    REQUIRE(render_ses(res_off1) == render_ses(res_off2));

    RouterOptions on1;
    on1.threads = 1;
    on1.stackup = base_pcb.stackup;
    on1.wide_corridor_rules = {r};
    RouterOptions on4 = on1;
    on4.threads = 4;

    const RouteResult res_1t = route_board(board, on1);
    const RouteResult res_4t = route_board(board, on4);
    REQUIRE(res_1t.wide_corridors.enabled);
    REQUIRE(res_1t.wide_corridors.passed);
    REQUIRE(verify_routes(board, res_1t, on1).empty());
    REQUIRE(verify_routes(board, res_4t, on4).empty());

    const std::string ses_1t = render_ses(res_1t);
    const std::string ses_4t = render_ses(res_4t);
    REQUIRE(input_sha256(ses_1t) == input_sha256(ses_4t));
    REQUIRE(format_wide_corridor_report_json(res_1t.wide_corridors) ==
            format_wide_corridor_report_json(res_4t.wide_corridors));

    // 3. CLI --wide-corridors + --report JSON telemetry check.
    TempDirGuard tmp("cli_report");
    const fs::path pcb_path = tmp.dir / "fixture.kicad_pcb";
    const fs::path out_pcb = tmp.dir / "out.kicad_pcb";
    const fs::path rep_path = tmp.dir / "report.json";
    const fs::path plan_path = tmp.dir / "plan.json";
    {
        std::ofstream f(pcb_path, std::ios::binary);
        f << pcb_text;
    }
    {
        std::ofstream f(plan_path, std::ios::binary);
        f << json1;
    }
    std::ostringstream cli_out, cli_err;
    const int rc = run_cli(
        {"--pcb-in", pcb_path.string(), "--pcb-out", out_pcb.string(),
         "--wide-corridors", "--plan", plan_path.string(), "--report", rep_path.string(),
         "--threads", "1"},
        cli_out, cli_err);
    INFO("cli_out=" << cli_out.str() << "\ncli_err=" << cli_err.str());
    REQUIRE(rc == kExitOk);
    REQUIRE(fs::exists(rep_path));
    std::ifstream rf(rep_path, std::ios::binary);
    std::ostringstream rbuf;
    rbuf << rf.rdbuf();
    const std::string rep_json = rbuf.str();
    CHECK_THAT(rep_json, ContainsSubstring("\"wide_corridors\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"achieved_min_width_um\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"achieved_transfer_vias\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"phase_via_counts\""));
}

TEST_CASE("live KiCad 10.0.9 refill + DRC on multi-channel top MOSFET to bottom shunt dual-side wide corridors (0 DRC, 0 opens)",
          "[wide_corridors][live_kicad]") {
    if (!kicad_cli_available()) {
        SKIP("kicad-cli is not available in this environment");
    }

    TempDirGuard tmp("live_fet_shunt");
    const std::string pcb_text = make_multichannel_fet_shunt_pcb();
    const KiCadPcb base_pcb = read_kicad_pcb(pcb_text);
    const Board board = make_board_from_kicad_pcb(pcb_text);

    WideCorridorRuleSpec ch1;
    ch1.id = "ch1_fet_shunt";
    ch1.net = "CH1_PWR";
    ch1.parts = {"Q1", "R1"};
    ch1.side = WideCorridorSide::Both;
    ch1.target_width_mm = 2.0;
    ch1.min_width_mm = 1.0;
    ch1.clearance_mm = 0.25;
    ch1.target_current_a = 4.0;
    ch1.temp_rise_c = 20.0;
    ch1.via_in_pad = false;
    ch1.stitch_via_diameter_mm = 0.75;
    ch1.stitch_via_drill_mm = 0.35;
    ch1.stitch_via_pitch_mm = 1.05;
    ch1.priority = 3;

    WideCorridorRuleSpec ch2 = ch1;
    ch2.id = "ch2_fet_shunt";
    ch2.net = "CH2_PWR";
    ch2.parts = {"Q2", "R2"};

    RouterOptions opt;
    opt.threads = 1;
    opt.stackup = base_pcb.stackup;
    opt.wide_corridor_rules = {ch1, ch2};

    const RouteResult res = route_board(board, opt);
    REQUIRE(res.wide_corridors.enabled);
    INFO("wide_corridors_json=" << format_wide_corridor_report_json(res.wide_corridors));
    REQUIRE(res.wide_corridors.passed);
    REQUIRE(res.wide_corridors.corridors.size() == 2);
    for (const auto& cr : res.wide_corridors.corridors) {
        CHECK(cr.passed);
        CHECK(cr.side_transitions >= 1);
        CHECK(cr.achieved_min_width_um >= cr.required_min_width_um);
        CHECK(cr.achieved_transfer_vias >= cr.required_transfer_vias);
        CHECK(cr.achieved_transfer_vias >= 1);
    }

    // Internal verifier and connectivity checks on both wide-corridor power nets and signal nets.
    REQUIRE(verify_routes(board, res, opt).empty());
    for (const std::string& sig_name : {"GATE1", "GATE2", "SENSE1", "SENSE2"}) {
        const int ni = board.net_index(sig_name);
        REQUIRE(ni >= 0);
        CHECK(krtest::copper_connected(board, res, ni));
    }
    for (const std::string& pwr_name : {"CH1_PWR", "CH2_PWR"}) {
        const int ni = board.net_index(pwr_name);
        REQUIRE(ni >= 0);
        CHECK(zone_and_copper_connected(board, res, ni));
    }

    // Emit lossless tracks, overlap stitching vias, and simplified F.Cu / B.Cu zones to KiCad 10 PCB.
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

    const fs::path routed_path = tmp.dir / "routed_fet_shunt.kicad_pcb";
    {
        std::ofstream f(routed_path, std::ios::binary);
        f << base_pcb.write_with_edits(edits);
    }

    // Live KiCad 10.0.9 zone refill + full DRC (--refill-zones --all-track-errors --severity-all):
    // MUST have 0 DRC violations and 0 unconnected items!
    int drc_violations = -1;
    int drc_unconnected = -1;
    std::string raw_drc;
    REQUIRE(run_live_kicad_drc(tmp.dir, routed_path, drc_violations, drc_unconnected, raw_drc));
    INFO("kicad_drc_json=" << raw_drc);
    REQUIRE(drc_violations == 0);
    REQUIRE(drc_unconnected == 0);
}
