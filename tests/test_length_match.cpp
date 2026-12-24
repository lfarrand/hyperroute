// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/length_match.hpp"
#include "kr/movable_fills.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct LmSegSpec {
    double x0, y0, x1, y1, w;
    std::string layer;
    std::string net;
    bool locked = false;
};

struct LmViaSpec {
    double x, y, size, drill;
    std::string l0, l1;
    std::string net;
};

struct LmPadSpec {
    std::string ref;
    std::string num;
    double x, y;
    std::string layer;
    std::string net;
    double size_x = 0.30;
    double size_y = 0.30;
    double drill_mm = 0.0;
    std::optional<double> die_length_mm;
    std::optional<double> die_delay_ps;
};

struct LmKeepoutRect {
    double x0, y0, x1, y1;
    std::string layer = "F.Cu";
};

struct LmForeignZone {
    double x0, y0, x1, y1;
    std::string layer = "F.Cu";
    std::string net = "AUX";
    bool locked = false;
};

struct LmBoardBuilder {
    double x0 = 0.0, y0 = 0.0, x1 = 60.0, y1 = 40.0;
    bool include_stackup = true;
    bool partial_stackup = false;
    bool use_poly_outline = false;
    bool use_circle_outline = false;
    bool use_line_arc_outline = false;
    std::vector<std::string> extra_nets;
    std::vector<LmPadSpec> pads;
    std::vector<LmSegSpec> segs;
    std::vector<LmViaSpec> vias;
    std::vector<LmKeepoutRect> keepouts;
    std::vector<LmForeignZone> foreign_zones;
    std::vector<KiCadBoardProperty> props;

    std::string build() const {
        std::ostringstream os;
        os << "(kicad_pcb\n";
        os << "\t(version 20260206)\n";
        os << "\t(generator \"pcbnew\")\n";
        os << "\t(generator_version \"10.0\")\n";
        os << "\t(general (thickness 1.6))\n";
        os << "\t(layers\n";
        os << "\t\t(0 \"F.Cu\" signal)\n";
        os << "\t\t(4 \"In1.Cu\" signal)\n";
        os << "\t\t(6 \"In2.Cu\" power \"GND\")\n";
        os << "\t\t(2 \"B.Cu\" signal)\n";
        os << "\t\t(25 \"Edge.Cuts\" user)\n";
        os << "\t)\n";

        os << "\t(setup\n";
        if (include_stackup) {
            os << "\t\t(stackup\n";
            os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.3))\n";
            os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n";
            if (!partial_stackup) {
                os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.060) (material \"FR4\") (epsilon_r 4.3))\n";
            } else {
                os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.060))\n";
            }
            os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.3))\n";
            os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t)\n";
        }
        os << "\t)\n";

        std::vector<std::string> nets = {"", "GND"};
        auto add_net = [&](const std::string& n) {
            if (n.empty()) return;
            if (std::find(nets.begin(), nets.end(), n) == nets.end()) nets.push_back(n);
        };
        for (const auto& n : extra_nets) add_net(n);
        for (const auto& p : pads) add_net(p.net);
        for (const auto& s : segs) add_net(s.net);
        for (const auto& v : vias) add_net(v.net);
        for (const auto& z : foreign_zones) add_net(z.net);

        auto net_id = [&](const std::string& n) -> int {
            for (std::size_t i = 0; i < nets.size(); ++i) {
                if (nets[i] == n) return static_cast<int>(i);
            }
            return 0;
        };

        for (std::size_t i = 0; i < nets.size(); ++i) {
            os << "\t(net " << i << " " << quote_kicad_string(nets[i]) << ")\n";
        }
        for (const auto& pr : props) {
            os << "\t(property " << quote_kicad_string(pr.key) << " " << quote_kicad_string(pr.value) << ")\n";
        }

        if (use_line_arc_outline) {
            const double r = 2.0;
            os << "\t(gr_line (start " << (x0 + r) << " " << y0 << ") (end " << x1 << " " << y0
               << ") (width 0.1) (layer \"Edge.Cuts\"))\n";
            os << "\t(gr_line (start " << x1 << " " << y0 << ") (end " << x1 << " " << y1
               << ") (width 0.1) (layer \"Edge.Cuts\"))\n";
            os << "\t(gr_line (start " << x1 << " " << y1 << ") (end " << x0 << " " << y1
               << ") (width 0.1) (layer \"Edge.Cuts\"))\n";
            os << "\t(gr_line (start " << x0 << " " << y1 << ") (end " << x0 << " " << (y0 + r)
               << ") (width 0.1) (layer \"Edge.Cuts\"))\n";
            os << "\t(gr_arc (start " << x0 << " " << (y0 + r) << ") (mid " << (x0 + 0.58) << " " << (y0 + 0.58)
               << ") (end " << (x0 + r) << " " << y0 << ") (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        } else if (use_circle_outline) {
            const double cx = 0.5 * (x0 + x1);
            const double cy = 0.5 * (y0 + y1);
            os << "\t(gr_circle (center " << cx << " " << cy << ") (end " << x1 << " " << cy
               << ") (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        } else if (use_poly_outline) {
            os << "\t(gr_poly (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") (xy " << x1 << " "
               << y1 << ") (xy " << x0 << " " << y1 << ")) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        } else {
            os << "\t(gr_rect (start " << x0 << " " << y0 << ") (end " << x1 << " " << y1
               << ") (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        }

        std::vector<std::string> refs;
        for (const auto& p : pads) {
            if (std::find(refs.begin(), refs.end(), p.ref) == refs.end()) refs.push_back(p.ref);
        }
        for (const auto& ref : refs) {
            os << "\t(footprint \"Test:FP\"\n";
            os << "\t\t(layer \"F.Cu\")\n";
            os << "\t\t(at 0 0)\n";
            os << "\t\t(property \"Reference\" " << quote_kicad_string(ref) << ")\n";
            os << "\t\t(property \"Value\" \"PART\")\n";
            for (const auto& p : pads) {
                if (p.ref != ref) continue;
                const bool tht = (p.drill_mm > 0.0);
                os << "\t\t(pad " << quote_kicad_string(p.num) << " " << (tht ? "thru_hole circle" : "smd rect")
                   << " (at " << p.x << " " << p.y << ") (size " << p.size_x << " " << p.size_y << ")";
                if (tht) os << " (drill " << p.drill_mm << ")";
                os << " (layers " << (tht ? "\"*.Cu\"" : quote_kicad_string(p.layer)) << ")";
                os << " (net " << net_id(p.net) << " " << quote_kicad_string(p.net) << ")";
                if (p.die_length_mm) os << " (die_length " << *p.die_length_mm << ")";
                if (p.die_delay_ps) os << " (die_delay " << *p.die_delay_ps << ")";
                os << ")\n";
            }
            os << "\t)\n";
        }

        for (std::size_t i = 0; i < keepouts.size(); ++i) {
            const auto& k = keepouts[i];
            os << "\t(zone (net 0) (net_name \"\") (layer " << quote_kicad_string(k.layer) << ") (uuid \"ko-" << i
               << "\")\n";
            os << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n";
            os << "\t\t(polygon (pts (xy " << k.x0 << " " << k.y0 << ") (xy " << k.x1 << " " << k.y0 << ") (xy "
               << k.x1 << " " << k.y1 << ") (xy " << k.x0 << " " << k.y1 << ")))\n";
            os << "\t)\n";
        }

        for (std::size_t i = 0; i < foreign_zones.size(); ++i) {
            const auto& z = foreign_zones[i];
            os << "\t(zone (net " << net_id(z.net) << ") (net_name " << quote_kicad_string(z.net)
               << ") (layer " << quote_kicad_string(z.layer) << ") (uuid \"fz-" << i << "\")"
               << (z.locked ? " (locked yes)" : "") << "\n";
            os << "\t\t(polygon (pts (xy " << z.x0 << " " << z.y0 << ") (xy " << z.x1 << " " << z.y0 << ") (xy "
               << z.x1 << " " << z.y1 << ") (xy " << z.x0 << " " << z.y1 << ")))\n";
            os << "\t\t(filled_polygon (layer " << quote_kicad_string(z.layer) << ") (pts (xy " << z.x0 << " "
               << z.y0 << ") (xy " << z.x1 << " " << z.y0 << ") (xy " << z.x1 << " " << z.y1 << ") (xy " << z.x0
               << " " << z.y1 << ")))\n";
            os << "\t)\n";
        }

        for (std::size_t i = 0; i < segs.size(); ++i) {
            const auto& s = segs[i];
            os << "\t(segment (start " << s.x0 << " " << s.y0 << ") (end " << s.x1 << " " << s.y1
               << ") (width " << s.w << ") (layer " << quote_kicad_string(s.layer) << ")";
            if (s.locked) os << " (locked yes)";
            os << " (net " << net_id(s.net) << ") (uuid \"seg-" << i << "\"))\n";
        }

        for (std::size_t i = 0; i < vias.size(); ++i) {
            const auto& v = vias[i];
            os << "\t(via (at " << v.x << " " << v.y << ") (size " << v.size << ") (drill " << v.drill
               << ") (layers " << quote_kicad_string(v.l0) << " " << quote_kicad_string(v.l1)
               << ") (net " << net_id(v.net) << ") (uuid \"via-" << i << "\"))\n";
        }

        os << ")\n";
        return os.str();
    }
};

// Bridge a native KiCadPcb into HyperRoute's Board + RouteResult so we can run
// BOTH `verify_routes()` AND `krtest::copper_connected()` on tuned native output!
void verify_native_with_core_verifier(const KiCadPcb& pcb, double clearance_um,
                                      const std::vector<std::string>& check_nets) {
    Board b;
    b.default_width = 200.0;
    b.default_clearance = clearance_um;
    const auto copper = pcb.copper_layer_names();
    std::map<std::string, int> lmap;
    for (int i = 0; i < static_cast<int>(copper.size()); ++i) {
        b.layers.push_back({copper[static_cast<std::size_t>(i)], false});
        lmap[copper[static_cast<std::size_t>(i)]] = i;
    }
    b.vias.push_back({"Via_Default", 450.0, 200.0, 0, std::max(0, static_cast<int>(copper.size()) - 1)});

    std::map<std::string, int> nmap;
    for (const auto& n : pcb.nets) {
        if (n.name.empty() || nmap.count(n.name)) continue;
        nmap[n.name] = static_cast<int>(b.nets.size());
        Net bn;
        bn.name = n.name;
        bn.width = b.default_width;
        bn.clearance = clearance_um;
        bn.via = 0;
        b.nets.push_back(std::move(bn));
    }

    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            auto nit = nmap.find(p.net_name);
            if (nit == nmap.end()) continue;
            Pad bp;
            bp.ref = fp.reference;
            bp.pin = p.pad_number;
            bp.net = nit->second;
            bp.pos = p.position_um;
            const Shape sh = p.copper_shape_world();
            for (const auto& ln : p.copper_layers) {
                auto lit = lmap.find(ln);
                if (lit != lmap.end()) bp.copper.push_back({lit->second, sh});
            }
            const int pid = static_cast<int>(b.pads.size());
            b.pads.push_back(std::move(bp));
            b.nets[static_cast<std::size_t>(nit->second)].pads.push_back(pid);
        }
    }

    for (const auto& z : pcb.zones) {
        if (z.is_keepout && z.outline_um.size() >= 3) {
            for (const auto& ln : z.layers) {
                auto lit = lmap.find(ln);
                if (lit == lmap.end()) continue;
                Keepout ko;
                ko.kind = Keepout::Kind::Wire;
                ko.layer = lit->second;
                ko.shape = Shape::polygon(z.outline_um);
                b.keepouts.push_back(std::move(ko));
            }
        }
    }

    RouteResult rr;
    rr.nets.resize(b.nets.size());
    for (const auto& s : pcb.segments) {
        auto nit = nmap.find(s.net_name);
        auto lit = lmap.find(s.layer);
        if (nit == nmap.end() || lit == lmap.end()) continue;
        RoutedWire w;
        w.layer = lit->second;
        w.width = s.width_um;
        w.pts = {s.start_um, s.end_um};
        rr.nets[static_cast<std::size_t>(nit->second)].wires.push_back(std::move(w));
    }
    for (const auto& v : pcb.vias) {
        auto nit = nmap.find(v.net_name);
        if (nit == nmap.end()) continue;
        rr.nets[static_cast<std::size_t>(nit->second)].vias.push_back(RoutedVia{0, v.position_um});
    }

    RouterOptions ropt;
    ropt.clearance_margin_um = 0.0;
    ropt.routed_margin_um = 0.0;
    ropt.edge_clearance_um = 0.0;
    const auto violations = verify_routes(b, rr, ropt);
    for (const auto& v : violations) {
        UNSCOPED_INFO("violation: " << v.what << " net_a=" << v.net_a << " net_b=" << v.net_b
                                    << " at (" << v.where.x << "," << v.where.y << ")");
    }
    CHECK(violations.empty());

    for (const auto& net_name : check_nets) {
        REQUIRE(nmap.count(net_name) == 1);
        CHECK(krtest::copper_connected(b, rr, nmap[net_name]));
        CHECK(verify_length_matched_board_connectivity(pcb, net_name));
    }
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_lm69_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        auto p = path / name;
        std::ofstream out(p, std::ios::binary);
        out << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

}  // namespace

TEST_CASE("length_match: single-ended byte-lane group matched with core verifier and copper_connected", "[length_match]") {
    LmBoardBuilder bb;
    // 4-bit single-ended lane on F.Cu with distinct initial lengths (10, 14, 18, 22 mm).
    const double lens[4] = {10.0, 14.0, 18.0, 22.0};
    for (int i = 0; i < 4; ++i) {
        const std::string net = "DQ" + std::to_string(i);
        const double y = 6.0 + i * 8.0;
        bb.pads.push_back({"U1", std::to_string(i + 1), 5.0, y, "F.Cu", net});
        bb.pads.push_back({"U2", std::to_string(i + 1), 5.0 + lens[i], y, "F.Cu", net});
        bb.segs.push_back({5.0, y, 5.0 + lens[i], y, 0.20, "F.Cu", net});
    }

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.mode = LengthMatchMode::Length;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("byte0:DQ*;tol=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.modified);
    REQUIRE(res.groups.size() == 1);
    CHECK(res.groups[0].target_length_um == Approx(22000.0).margin(1.0));
    CHECK(res.groups[0].max_shortfall_um == Approx(0.0).margin(1e-6));
    CHECK(res.groups[0].total_meanders >= 3);

    for (const auto& m : res.groups[0].members) {
        CHECK(m.achieved_length_um == Approx(22000.0).margin(250.0));
        if (m.name == "DQ3") CHECK(m.status == "untouched");
        else CHECK(m.status == "matched");
    }

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    verify_native_with_core_verifier(tuned, 200.0, {"DQ0", "DQ1", "DQ2", "DQ3"});

    const std::string json = format_length_match_report_json(res);
    CHECK_THAT(json, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(json, ContainsSubstring("\"all_matched\": true"));
    CHECK_THAT(json, ContainsSubstring("\"delay_model_status\": \"stackup_calibrated\""));
    CHECK_THAT(json, ContainsSubstring("\"protected_nets\":"));
}

TEST_CASE("length_match: microstrip vs stripline time-matching yields equal ps with unequal physical lengths", "[length_match]") {
    LmBoardBuilder bb;
    // SIG_OUTER on F.Cu (microstrip, faster velocity, lower ps/mm)
    // SIG_INNER on In1.Cu (stripline, slower velocity, higher ps/mm)
    // Both start at 15 mm physical length -> SIG_INNER has higher delay (ps) than SIG_OUTER!
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "SIG_OUTER"});
    bb.pads.push_back({"U2", "1", 20.0, 10.0, "F.Cu", "SIG_OUTER"});
    bb.segs.push_back({5.0, 10.0, 20.0, 10.0, 0.20, "F.Cu", "SIG_OUTER"});

    bb.pads.push_back({"U1", "2", 5.0, 25.0, "In1.Cu", "SIG_INNER"});
    bb.pads.push_back({"U2", "2", 20.0, 25.0, "In1.Cu", "SIG_INNER"});
    bb.segs.push_back({5.0, 25.0, 20.0, 25.0, 0.20, "In1.Cu", "SIG_INNER"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.mode = LengthMatchMode::Time;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("timing:SIG_*;tol=1.5ps", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    CHECK(res.delay_model_status == "stackup_calibrated");
    REQUIRE(res.groups.size() == 1);

    // Check layer models distinguish microstrip (< stripline ps/mm).
    double fcu_ps_mm = 0.0, in1_ps_mm = 0.0;
    for (const auto& lm : res.layer_models) {
        if (lm.layer == "F.Cu") fcu_ps_mm = lm.ps_per_mm;
        if (lm.layer == "In1.Cu") in1_ps_mm = lm.ps_per_mm;
    }
    REQUIRE(fcu_ps_mm > 5.0);
    REQUIRE(in1_ps_mm > fcu_ps_mm + 0.5);

    const auto& members = res.groups[0].members;
    REQUIRE(members.size() == 2);
    const auto& m_in = (members[0].name == "SIG_INNER") ? members[0] : members[1];
    const auto& m_out = (members[0].name == "SIG_OUTER") ? members[0] : members[1];

    // Physical lengths must be UNEQUAL (outer microstrip must be physically LONGER to match inner stripline delay).
    CHECK(m_out.achieved_length_um > m_in.achieved_length_um + 1500.0);
    // Delays in picoseconds must be EQUAL within tolerance!
    CHECK(std::abs(m_out.achieved_delay_ps - m_in.achieved_delay_ps) <= 1.5);
    CHECK(m_in.status == "untouched");
    CHECK(m_out.status == "matched");

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    verify_native_with_core_verifier(tuned, 200.0, {"SIG_OUTER", "SIG_INNER"});

    // Missing stackup & partial stackup fallback + explicit hardware calibration paths.
    LmBoardBuilder bb_no_stackup = bb;
    bb_no_stackup.include_stackup = false;
    const auto res_est = match_board_lengths(read_kicad_pcb(bb_no_stackup.build()), nullptr, opts);
    CHECK(res_est.delay_model_status == "estimated");
    CHECK(!res_est.model_assumptions.empty());

    LmBoardBuilder bb_partial = bb;
    bb_partial.partial_stackup = true;
    const auto res_part = match_board_lengths(read_kicad_pcb(bb_partial.build()), nullptr, opts);
    CHECK(res_part.delay_model_status == "estimated");

    LengthMatchOptions hw_opts = opts;
    PairDelayCalibration cal;
    cal.source = "tdr_coupon";
    cal.layers = {{"F.Cu", 5.8, 1.0, "tdr"}, {"In1.Cu", 7.1, 1.0, "tdr"},
                  {"In2.Cu", 7.1, 1.0, "tdr"}, {"B.Cu", 5.8, 1.0, "tdr"}};
    cal.vias = {{"F.Cu", "B.Cu", 12.5, 2.0, "tdr"}};
    hw_opts.calibration = cal;
    const auto res_hw = match_board_lengths(pcb, nullptr, hw_opts);
    CHECK(res_hw.delay_model_status == "hardware_calibrated");
}

TEST_CASE("length_match: pad die_length, die_delay, and stackup via-barrel delay verified numerically", "[length_match]") {
    LmBoardBuilder bb;
    // Net A: 10 mm on F.Cu + via F.Cu->B.Cu + 5 mm on B.Cu + pad die_length 2.5 mm + pad die_delay 10 ps.
    // Stackup between F.Cu and B.Cu: 0.5*(35+35) + 200 + 35 + 1060 + 35 + 200 = 1565 um!
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "NET_A", 0.30, 0.30, 0.0, 2.5, std::nullopt});
    bb.pads.push_back({"U2", "1", 20.0, 10.0, "B.Cu", "NET_A", 0.30, 0.30, 0.0, std::nullopt, 10.0});
    bb.segs.push_back({5.0, 10.0, 15.0, 10.0, 0.20, "F.Cu", "NET_A"});
    bb.vias.push_back({15.0, 10.0, 0.45, 0.20, "F.Cu", "B.Cu", "NET_A"});
    bb.segs.push_back({15.0, 10.0, 20.0, 10.0, 0.20, "B.Cu", "NET_A"});

    // Net B: 15 mm straight on F.Cu, no via, no die_length -> shorter by via barrel (1.565 mm) + die_length (2.5 mm) = 4.065 mm!
    bb.pads.push_back({"U1", "2", 5.0, 25.0, "F.Cu", "NET_B"});
    bb.pads.push_back({"U2", "2", 20.0, 25.0, "F.Cu", "NET_B"});
    bb.segs.push_back({5.0, 25.0, 20.0, 25.0, 0.20, "F.Cu", "NET_B"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.mode = LengthMatchMode::Length;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("via_die:NET_A,NET_B;tol=0.20mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);

    const auto& ma = res.groups[0].members[0];
    const auto& mb = res.groups[0].members[1];
    REQUIRE(ma.name == "NET_A");
    REQUIRE(mb.name == "NET_B");

    CHECK(ma.chain.via_count == 1);
    CHECK(ma.chain.via_barrel_length_um == Approx(1565.0).margin(1.0));

    // The via touches the middle of an arc on In1.Cu. Only the part from F.Cu to In1.Cu carries the signal.
    auto inner = bb;
    inner.pads[1].layer = "In1.Cu";
    inner.segs.erase(inner.segs.begin() + 1);
    auto inner_text = inner.build();
    inner_text.insert(inner_text.rfind(')'), R"pcb(
       (arc (start 20 10) (mid 15 10) (end 17.5 12.5) (width 0.2) (layer "In1.Cu") (net "NET_A"))
    )pcb");
    const auto arc_result = match_board_lengths(read_kicad_pcb(inner_text), nullptr, opts);
    REQUIRE(arc_result.groups.size() == 1);
    const auto& arc_chain = arc_result.groups.front().members.at(0).chain;
    CHECK(arc_chain.copper_length_um == Approx(10000 + 3750 * std::acos(-1.0)));
    CHECK(arc_chain.via_barrel_length_um == Approx(235.0));
    const double expected_via_ps = 1565.0 * std::sqrt(4.3) / 299.792458;
    CHECK(ma.chain.via_barrel_delay_ps == Approx(expected_via_ps).margin(0.05));
    CHECK(ma.chain.die_length_um == Approx(2500.0).margin(1.0));
    CHECK(ma.chain.die_delay_source == "mixed");
    CHECK(ma.chain.die_delay_ps > 20.0);  // 10 ps explicit + 2.5 mm * ~6 ps/mm
    CHECK(ma.initial_length_um == Approx(15000.0 + 1565.0 + 2500.0).margin(2.0));
    CHECK(mb.achieved_length_um == Approx(ma.initial_length_um).margin(200.0));
    CHECK(mb.meander_count >= 1);

    // Also verify missing-stackup via barrel fallback estimation.
    LmBoardBuilder bb_nostack = bb;
    bb_nostack.include_stackup = false;
    const auto res_ns = match_board_lengths(read_kicad_pcb(bb_nostack.build()), nullptr, opts);
    REQUIRE(res_ns.groups.size() == 1);
    CHECK(res_ns.groups[0].members[0].chain.via_barrel_length_um == Approx(1600.0).margin(1.0));
}

TEST_CASE("length_match: cross-series resistor and capacitor end-to-end chain matching", "[length_match]") {
    LmBoardBuilder bb;
    // Chain 0: U1-1 --(10mm, TX0)--> R1-1 / R1-2 --(10mm, TX0_TERM)--> U2-1  (total 20 mm)
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "TX0"});
    bb.pads.push_back({"R1", "1", 15.0, 10.0, "F.Cu", "TX0"});
    bb.pads.push_back({"R1", "2", 16.5, 10.0, "F.Cu", "TX0_TERM"});
    bb.pads.push_back({"U2", "1", 26.5, 10.0, "F.Cu", "TX0_TERM"});
    bb.segs.push_back({5.0, 10.0, 15.0, 10.0, 0.20, "F.Cu", "TX0"});
    bb.segs.push_back({16.5, 10.0, 26.5, 10.0, 0.20, "F.Cu", "TX0_TERM"});

    // Chain 1: U1-2 --(6mm, TX1)--> C1-1 / C1-2 --(8mm, TX1_AC)--> U2-2 (total 14 mm -> needs +6 mm!)
    bb.pads.push_back({"U1", "2", 5.0, 25.0, "F.Cu", "TX1"});
    bb.pads.push_back({"C1", "1", 11.0, 25.0, "F.Cu", "TX1"});
    bb.pads.push_back({"C1", "2", 12.5, 25.0, "F.Cu", "TX1_AC"});
    bb.pads.push_back({"U2", "2", 20.5, 25.0, "F.Cu", "TX1_AC"});
    bb.segs.push_back({5.0, 25.0, 11.0, 25.0, 0.20, "F.Cu", "TX1"});
    bb.segs.push_back({12.5, 25.0, 20.5, 25.0, 0.20, "F.Cu", "TX1_AC"});

    // Decoupling cap C2 from TX1 to GND must NOT pull GND into Chain 1!
    bb.pads.push_back({"C2", "1", 11.0, 28.0, "F.Cu", "TX1"});
    bb.pads.push_back({"C2", "2", 12.5, 28.0, "F.Cu", "GND"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("ser:TX0,TX1;tol=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);
    REQUIRE(res.groups[0].members.size() == 2);

    const auto& m0 = res.groups[0].members[0];
    const auto& m1 = res.groups[0].members[1];
    CHECK(m0.chain.series_components == std::vector<std::string>{"R1"});
    CHECK(m1.chain.series_components == std::vector<std::string>{"C1"});
    CHECK(m0.initial_length_um == Approx(20000.0).margin(1.0));
    CHECK(m1.initial_length_um == Approx(14000.0).margin(1.0));
    CHECK(m1.achieved_length_um == Approx(20000.0).margin(250.0));

    // Verify GND was NOT included in Chain 1.
    for (const auto& n : m1.chain.net_names) CHECK(n != "GND");
}

TEST_CASE("length_match: multi-run spillover meander avoids obstacle on primary straight run", "[length_match]") {
    LmBoardBuilder bb;
    // Reference net: 35 mm long.
    bb.pads.push_back({"U1", "1", 5.0, 5.0, "F.Cu", "BUS0"});
    bb.pads.push_back({"U2", "1", 40.0, 5.0, "F.Cu", "BUS0"});
    bb.segs.push_back({5.0, 5.0, 40.0, 5.0, 0.20, "F.Cu", "BUS0"});

    // Target net BUS1: two orthogonal straight runs of 12 mm + 12 mm = 24 mm (needs +11 mm!).
    // Constrain run 1 (horizontal along y=18) tightly above & below with keepouts leaving only a
    // narrow corridor (~1.2 mm) so run 1 can absorb only part of +11 mm and MUST spill over to run 2!
    bb.pads.push_back({"U1", "2", 5.0, 18.0, "F.Cu", "BUS1"});
    bb.pads.push_back({"U2", "2", 17.0, 30.0, "F.Cu", "BUS1"});
    bb.segs.push_back({5.0, 18.0, 17.0, 18.0, 0.20, "F.Cu", "BUS1"});
    bb.segs.push_back({17.0, 18.0, 17.0, 30.0, 0.20, "F.Cu", "BUS1"});

    // Obstacles pinching run 1 on both sides.
    bb.keepouts.push_back({6.0, 14.0, 16.0, 16.8, "F.Cu"});
    bb.keepouts.push_back({6.0, 19.2, 16.0, 22.0, "F.Cu"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.max_amplitude_um = 2500.0;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("spill:BUS*;tol=0.30mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);

    const auto& m1 = (res.groups[0].members[0].name == "BUS1") ? res.groups[0].members[0] : res.groups[0].members[1];
    CHECK(m1.status == "matched");
    CHECK(m1.meander_runs.size() >= 2);  // Spilled across BOTH straight runs!
    CHECK(m1.achieved_length_um == Approx(35000.0).margin(300.0));

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    verify_native_with_core_verifier(tuned, 200.0, {"BUS0", "BUS1"});
}

TEST_CASE("length_match: impossible-room area-bounded fixture reports exact shortfall cleanly with zero DRC", "[length_match]") {
    LmBoardBuilder bb;
    bb.use_line_arc_outline = true;
    // Reference net: 45 mm.
    bb.pads.push_back({"U1", "1", 5.0, 6.0, "F.Cu", "TIGHT0"});
    bb.pads.push_back({"U2", "1", 50.0, 6.0, "F.Cu", "TIGHT0"});
    bb.segs.push_back({5.0, 6.0, 50.0, 6.0, 0.20, "F.Cu", "TIGHT0"});

    // Boxed-in net TIGHT1: only 8 mm straight run, boxed in by foreign copper zone, keepout, via, and THT drill!
    bb.pads.push_back({"U1", "2", 10.0, 20.0, "F.Cu", "TIGHT1"});
    bb.pads.push_back({"U2", "2", 18.0, 20.0, "F.Cu", "TIGHT1"});
    bb.segs.push_back({10.0, 20.0, 18.0, 20.0, 0.20, "F.Cu", "TIGHT1"});

    bb.foreign_zones.push_back({10.0, 17.5, 18.0, 19.65, "F.Cu", "AUX"});
    bb.keepouts.push_back({10.0, 20.35, 18.0, 22.5, "F.Cu"});
    bb.pads.push_back({"J1", "1", 14.0, 19.2, "F.Cu", "AUX", 0.6, 0.6, 0.35});
    bb.vias.push_back({14.0, 20.8, 0.50, 0.25, "F.Cu", "B.Cu", "AUX"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.extra_keepout_boxes_um.push_back({9000.0, 18500.0, 19000.0, 19600.0});
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("tight:TIGHT*;tol=0.20mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    CHECK_FALSE(res.all_matched);
    REQUIRE(res.groups.size() == 1);
    CHECK_FALSE(res.groups[0].all_matched);

    const auto& m1 = res.groups[0].members[1];
    CHECK(m1.name == "TIGHT1");
    CHECK(m1.status == "shortfall");
    CHECK(m1.shortfall_um > 30000.0);
    CHECK(m1.shortfall_um == Approx(res.groups[0].target_length_um - m1.achieved_length_um).margin(1.0));
    CHECK(res.groups[0].max_shortfall_um == Approx(m1.shortfall_um).margin(1.0));

    // Zero DRC violations on the resulting board!
    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    verify_native_with_core_verifier(tuned, 200.0, {"TIGHT0", "TIGHT1"});
}

TEST_CASE("length_match: a meander enters a zone fill that can move but does not cut it", "[length_match]") {
    // N1 needs 6 mm more. A keepout closes its lower side, and a zone fill of AUX is on its upper side.
    const auto match = [](double top, bool locked) {
        LmBoardBuilder bb;
        bb.pads.push_back({"U1", "1", 5.0, 6.0, "F.Cu", "N0"});
        bb.pads.push_back({"U2", "1", 35.0, 6.0, "F.Cu", "N0"});
        bb.segs.push_back({5.0, 6.0, 35.0, 6.0, 0.20, "F.Cu", "N0"});
        bb.pads.push_back({"U1", "2", 8.0, 20.0, "F.Cu", "N1"});
        bb.pads.push_back({"U2", "2", 32.0, 20.0, "F.Cu", "N1"});
        bb.segs.push_back({8.0, 20.0, 32.0, 20.0, 0.20, "F.Cu", "N1"});
        bb.keepouts.push_back({6.0, 16.0, 34.0, 19.6, "F.Cu"});
        if (top > 0.0) bb.foreign_zones.push_back({6.0, 20.4, 34.0, top, "F.Cu", "AUX", locked});
        LengthMatchOptions opts;
        LengthMatchGroupSpec g;
        REQUIRE(parse_length_group_spec("fill:N*;tol=0.20mm", g));
        opts.groups.push_back(g);
        return match_board_lengths(read_kicad_pcb(bb.build()), nullptr, opts);
    };
    const auto notes = [](const LengthMatchResult& res) {
        const auto& n = res.groups.at(0).members.at(1).notes;
        return std::count(n.begin(), n.end(), MovableFills::refill_note("AUX"));
    };
    const LengthMatchResult free = match(0.0, false), wide = match(28.0, false);
    REQUIRE(free.all_matched);
    CHECK(notes(free) == 0);
    REQUIRE(wide.all_matched);
    CHECK(notes(wide) == 1);
    CHECK(wide.edits.add_segments.size() == free.edits.add_segments.size());
    // A locked fill is an obstacle, and a narrow fill would be cut into two parts.
    CHECK_FALSE(match(28.0, true).all_matched);
    CHECK_FALSE(match(20.9, false).all_matched);
}

TEST_CASE("length_match: pair-to-group matching matches differential pair mean against single-ended nets", "[length_match]") {
    LmBoardBuilder bb;
    bb.use_poly_outline = true;
    // Single-ended reference DQ0 = 24 mm.
    bb.pads.push_back({"U1", "1", 5.0, 6.0, "F.Cu", "DQ0"});
    bb.pads.push_back({"U2", "1", 29.0, 6.0, "F.Cu", "DQ0"});
    bb.segs.push_back({5.0, 6.0, 29.0, 6.0, 0.20, "F.Cu", "DQ0"});

    // Differential pair DQS0_P / DQS0_N: P = 18 mm, N = 18.5 mm (mean 18.25 mm < 24 mm).
    bb.pads.push_back({"U1", "2", 5.0, 18.0, "F.Cu", "DQS0_P"});
    bb.pads.push_back({"U2", "2", 23.0, 18.0, "F.Cu", "DQS0_P"});
    bb.segs.push_back({5.0, 18.0, 23.0, 18.0, 0.20, "F.Cu", "DQS0_P"});

    bb.pads.push_back({"U1", "3", 5.0, 18.5, "F.Cu", "DQS0_N"});
    bb.pads.push_back({"U2", "3", 23.5, 18.5, "F.Cu", "DQS0_N"});
    bb.segs.push_back({5.0, 18.5, 23.5, 18.5, 0.20, "F.Cu", "DQS0_N"});

    // Unrouted net in group to test unrouted member reporting as well.
    bb.extra_nets.push_back("DQ_EMPTY");

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("lane:DQ0;pair=DQS0,NONEXISTENT_PAIR;tol=0.30mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);
    CHECK(!res.groups[0].notes.empty());  // Notes nonexistent pair

    const LengthMatchMemberReport* pair_m = nullptr;
    for (const auto& m : res.groups[0].members) {
        if (m.kind == LengthMatchMemberKind::DiffPair) pair_m = &m;
    }
    REQUIRE(pair_m != nullptr);
    CHECK(pair_m->status == "matched");
    CHECK(pair_m->achieved_length_um == Approx(24000.0).margin(300.0));
    REQUIRE(pair_m->leg_p.has_value());
    REQUIRE(pair_m->leg_n.has_value());
    CHECK(std::abs(pair_m->leg_p->total_length_um - pair_m->leg_n->total_length_um) <= 300.0);

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    verify_native_with_core_verifier(tuned, 200.0, {"DQ0", "DQS0_P", "DQS0_N"});

    const std::string json = format_length_match_report_json(res);
    CHECK_THAT(json, ContainsSubstring("\"kind\": \"diff_pair\""));
    CHECK_THAT(json, ContainsSubstring("\"leg_p\":"));
    CHECK_THAT(json, ContainsSubstring("\"leg_n\":"));
}

TEST_CASE("length_match: auto DDR classification across DDR3, Allwinner H3, RAM_D, and LPDDR naming", "[length_match]") {
    LmBoardBuilder bb;
    bb.use_circle_outline = true;
    bb.extra_nets = {
        "DDR3_DQ0", "DDR3_DQ1", "DDR3_DQ7", "DDR3_DQ8", "DDR3_DQ9",
        "DDR3_DQS0_P", "DDR3_DQS0_N", "DDR3_DM0", "DDR3_DQS1_P", "DDR3_DQS1_N", "DDR3_DM1",
        "DDR3_CK_P", "DDR3_CK_N", "DDR3_A0", "DDR3_A1", "DDR3_BA0", "DDR3_RAS", "DDR3_CAS", "DDR3_WE",
        "RAM_D0", "RAM_D1", "RAM_D8", "RAM_D9", "RAM_LDM", "RAM_UDM", "RAM_LDQS+", "RAM_LDQS-",
        "RAM_UDQS+", "RAM_UDQS-", "RAM_CK+", "RAM_CK-", "RAM_A0", "RAM_CS#", "RAM_RESET#",
        "/DDR3 16x1/SDQ0", "/DDR3 16x1/SDQ1", "/DDR3 16x1/SDQS0P", "/DDR3 16x1/SDQS0N", "/DDR3 16x1/SDQM0",
        "/DDR3 16x1/SCKP", "/DDR3 16x1/SCKN", "/DDR3 16x1/SA0", "/DDR3 16x1/SRAS", "/DDR3 16x1/SVREF",
        "LPDDR4_DQ0", "LPDDR4_DBI0", "LPDDR4_CA0", "LPDDR4_BG0", "LPDDR4_ACT_N",
        "SPI_CONFIG_SCK", "IO_SCK", "VCC-DRAM", "+3.3V", "unconnected-(U1-Pad1)"
    };

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const auto groups = discover_auto_ddr_groups(pcb);

    auto find_group = [&](const std::string& name) -> const LengthMatchGroupSpec* {
        for (const auto& g : groups) {
            if (g.name == name) return &g;
        }
        return nullptr;
    };

    REQUIRE(find_group("DDR3_byte_lane_0") != nullptr);
    REQUIRE(find_group("DDR3_byte_lane_1") != nullptr);
    REQUIRE(find_group("DDR3_clock") != nullptr);
    REQUIRE(find_group("DDR3_addr_cmd") != nullptr);
    REQUIRE(find_group("RAM_byte_lane_0") != nullptr);
    REQUIRE(find_group("RAM_byte_lane_1") != nullptr);
    REQUIRE(find_group("RAM_clock") != nullptr);
    REQUIRE(find_group("RAM_addr_cmd") != nullptr);
    REQUIRE(find_group("/DDR3 16x1_byte_lane_0") != nullptr);
    REQUIRE(find_group("/DDR3 16x1_clock") != nullptr);
    REQUIRE(find_group("/DDR3 16x1_addr_cmd") != nullptr);
    REQUIRE(find_group("LPDDR4_byte_lane_0") != nullptr);
    REQUIRE(find_group("LPDDR4_addr_cmd") != nullptr);

    // Non-DDR / power / SPI nets must never be classified into any DDR group.
    for (const auto& g : groups) {
        for (const auto& n : g.net_patterns) {
            CHECK(n != "SPI_CONFIG_SCK");
            CHECK(n != "IO_SCK");
            CHECK(n != "VCC-DRAM");
            CHECK(n != "+3.3V");
            CHECK(n != "/DDR3 16x1/SVREF");
        }
    }
}

TEST_CASE("length_match: KiCad 10 tuning profiles, JSON config, and spec parsing", "[length_match]") {
    LengthMatchGroupSpec g;
    std::string err;
    REQUIRE(parse_length_group_spec("auto", g, &err));
    CHECK(g.source == LengthGroupSource::AutoDDR);
    REQUIRE(parse_length_group_spec("profiles", g, &err));
    CHECK(g.source == LengthGroupSource::KiCadTuningProfile);
    REQUIRE(parse_length_group_spec("bus:DQ0,DQ1;tol=150um;target=0.02ns;no-series;no-pairs", g, &err));
    CHECK(g.tolerance_um == Approx(150.0));
    CHECK(g.target_delay_ps == Approx(20.0));
    CHECK_FALSE(g.trace_series_components);
    CHECK_FALSE(g.include_diff_pairs);

    CHECK_FALSE(parse_length_group_spec("", g, &err));
    CHECK_FALSE(parse_length_group_spec("badformat", g, &err));
    CHECK_FALSE(parse_length_group_spec("g:DQ0;tol=abc", g, &err));
    CHECK_FALSE(parse_length_group_spec("g:DQ0;target=-5mm", g, &err));
    CHECK_FALSE(parse_length_group_spec("g:DQ0;bogus=1", g, &err));
    CHECK_FALSE(parse_length_group_spec("g:DQ0;badclause", g, &err));

    std::vector<LengthMatchGroupSpec> jgroups;
    const std::string jtxt = R"({
        "groups": [
            {
                "name": "ddr_json",
                "nets": ["DQ0", "DQ1"],
                "diff_pairs": ["DQS0"],
                "target_mm": 25.0,
                "tolerance_mm": 0.2,
                "tolerance_ps": 1.5,
                "trace_series_components": true,
                "include_diff_pairs": true
            }
        ]
    })";
    REQUIRE(parse_length_groups_json(jtxt, jgroups, &err));
    REQUIRE(jgroups.size() == 1);
    CHECK(jgroups[0].name == "ddr_json");
    CHECK(jgroups[0].target_length_um == Approx(25000.0));
    CHECK_FALSE(parse_length_groups_json("{bad json", jgroups, &err));
    CHECK_FALSE(parse_length_groups_json("{\"other\": 1}", jgroups, &err));

    // KiCad 10 .kicad_pro tuning profiles + tuning_pattern_settings discovery.
    LmBoardBuilder bb;
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "PROF_A"});
    bb.pads.push_back({"U2", "1", 15.0, 10.0, "F.Cu", "PROF_A"});
    bb.segs.push_back({5.0, 10.0, 15.0, 10.0, 0.20, "F.Cu", "PROF_A"});
    bb.pads.push_back({"U1", "2", 5.0, 22.0, "F.Cu", "PROF_B"});
    bb.pads.push_back({"U2", "2", 20.0, 22.0, "F.Cu", "PROF_B"});
    bb.segs.push_back({5.0, 22.0, 20.0, 22.0, 0.20, "F.Cu", "PROF_B"});

    const std::string pro_json = R"({
        "board": {
            "design_settings": {
                "tuning_pattern_settings": {
                    "single_track_defaults": {
                        "max_amplitude": 2.0,
                        "min_amplitude": 0.2,
                        "single_sided": false,
                        "spacing": 0.5
                    }
                }
            }
        },
        "net_settings": {
            "classes": [
                {"name": "DDR_PROF", "clearance": 0.15, "track_width": 0.2, "tuning_profile": "DDR_50OHM"}
            ],
            "netclass_patterns": [
                {"pattern": "PROF_*", "netclass": "DDR_PROF"}
            ]
        },
        "tuning_profiles": {
            "tuning_profiles_impedance_geometric": [
                {"name": "DDR_50OHM", "target_length_mm": 21.0, "tolerance_mm": 0.25}
            ]
        }
    })";
    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const KiCadDesignRules rules = parse_kicad_project_rules(pro_json);
    const auto pgroups = discover_kicad_tuning_profile_groups(pcb, rules, pro_json);
    REQUIRE(pgroups.size() == 1);
    CHECK(pgroups[0].name == "profile:DDR_50OHM");
    CHECK(pgroups[0].target_length_um == Approx(21000.0));

    LengthMatchOptions opts;
    opts.kicad_pro_json = pro_json;
    const auto res = match_board_lengths(pcb, &rules, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);
    CHECK(res.groups[0].target_length_um == Approx(21000.0));
}

TEST_CASE("length_match: protection preservation through reload and cleanup, plus byte-identical determinism", "[length_match]") {
    LmBoardBuilder bb;
    bb.pads.push_back({"U1", "1", 5.0, 8.0, "F.Cu", "NET0"});
    bb.pads.push_back({"U2", "1", 23.0, 8.0, "F.Cu", "NET0"});
    bb.segs.push_back({5.0, 8.0, 23.0, 8.0, 0.20, "F.Cu", "NET0"});

    bb.pads.push_back({"U1", "2", 5.0, 20.0, "F.Cu", "NET1"});
    bb.pads.push_back({"U2", "2", 18.0, 20.0, "F.Cu", "NET1"});
    bb.segs.push_back({5.0, 20.0, 18.0, 20.0, 0.20, "F.Cu", "NET1"});

    // Unrelated unlocked collinear net to prove cleanup simplifies unlocked segments while preserving locked meanders!
    bb.pads.push_back({"U1", "3", 5.0, 32.0, "F.Cu", "OTHER"});
    bb.pads.push_back({"U2", "3", 25.0, 32.0, "F.Cu", "OTHER"});
    bb.segs.push_back({5.0, 32.0, 15.0, 32.0, 0.20, "F.Cu", "OTHER"});
    bb.segs.push_back({15.0, 32.0, 25.0, 32.0, 0.20, "F.Cu", "OTHER"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("g:NET*;tol=0.25mm", g));
    opts.groups.push_back(g);

    // Determinism: run1 == run2 byte-for-byte.
    const LengthMatchResult r1 = match_board_lengths(pcb, nullptr, opts);
    const LengthMatchResult r2 = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(r1.ok);
    REQUIRE(r1.all_matched);
    CHECK(r1.tuned_pcb_text == r2.tuned_pcb_text);
    CHECK(format_length_match_report_json(r1) == format_length_match_report_json(r2));

    // Reload and verify protection metadata + (locked yes) segments survive.
    const KiCadPcb reloaded = read_kicad_pcb(r1.tuned_pcb_text);
    const auto pmeta = read_protected_nets_from_pcb(reloaded);
    REQUIRE(!pmeta.empty());
    int locked_count = 0;
    for (const auto& s : reloaded.segments) {
        if (s.net_name == "NET1" && s.locked) ++locked_count;
    }
    CHECK(locked_count > 0);

    // Re-running length matching on the reloaded board leaves protected meanders untouched.
    const LengthMatchResult r3 = match_board_lengths(reloaded, nullptr, opts);
    CHECK_FALSE(r3.modified);
    CHECK(r3.tuned_pcb_text == r1.tuned_pcb_text);

    // Native cleanup preserves every locked meander segment while simplifying unlocked collinear `OTHER`.
    const NativeCleanupResult cl = cleanup_native_length_matched(reloaded);
    CHECK(cl.modified);
    CHECK(cl.preserved_tuned_segments == locked_count);
    CHECK(cl.simplified_segments == 1);
    const KiCadPcb cleaned = read_kicad_pcb(cl.cleaned_pcb_text);
    int locked_after = 0;
    for (const auto& s : cleaned.segments) {
        if (s.net_name == "NET1" && s.locked) ++locked_after;
    }
    CHECK(locked_after == locked_count);
    CHECK(verify_length_matched_board_connectivity(cleaned, "NET1"));
    CHECK(verify_length_matched_board_connectivity(cleaned, "OTHER"));
}

TEST_CASE("length_match: CLI --match-lengths, --time-matching, --length-group, --length-report", "[length_match][cli]") {
    TempDir td;
    LmBoardBuilder bb;
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "DDR3_DQ0"});
    bb.pads.push_back({"U2", "1", 17.0, 10.0, "F.Cu", "DDR3_DQ0"});
    bb.segs.push_back({5.0, 10.0, 17.0, 10.0, 0.20, "F.Cu", "DDR3_DQ0"});
    bb.pads.push_back({"U1", "2", 5.0, 25.0, "In1.Cu", "DDR3_DQ1"});
    bb.pads.push_back({"U2", "2", 17.0, 25.0, "In1.Cu", "DDR3_DQ1"});
    bb.segs.push_back({5.0, 25.0, 17.0, 25.0, 0.20, "In1.Cu", "DDR3_DQ1"});

    const std::string in_pcb = td.write("board.kicad_pcb", bb.build());
    const std::string out_pcb = td.at("tuned.kicad_pcb");
    const std::string rep_json = td.at("report.json");
    const std::string grp_json = td.write("groups.json", R"([{"name":"lane0","nets":["DDR3_DQ*"],"tolerance_ps":2.0}])");

    auto run = [](std::vector<std::string> args) {
        std::ostringstream o, e;
        const int code = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
    };

    // Usage errors
    CHECK(std::get<0>(run({"--time-matching"})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths"})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths", "board.dsn"})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths", in_pcb, "--output", in_pcb})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths", in_pcb, "--output", td.at("bad.ses")})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths", in_pcb, "--length-report", in_pcb})) == kExitUsage);
    CHECK(std::get<0>(run({"--match-lengths", in_pcb, "--length-group", "bad"})) == kExitUsage);

    // Report-only stdout with auto DDR detection
    {
        auto [code, o, e] = run({"--match-lengths", in_pcb, "--time-matching", "--length-group", "auto"});
        CHECK(code == kExitOk);
        CHECK_THAT(o, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(o, ContainsSubstring("\"mode\": \"time\""));
        CHECK_THAT(o, ContainsSubstring("\"DDR3_byte_lane_0\""));
    }

    // Full output + JSON group file + report file
    {
        auto [code, o, e] = run({"--match-lengths", in_pcb, "--time-matching", "--length-group", "@" + grp_json,
                                 "--output", out_pcb, "--length-report", rep_json});
        CHECK(code == kExitOk);
        CHECK_THAT(o, ContainsSubstring("all_matched=true"));
        CHECK(fs::exists(out_pcb));
        CHECK(fs::exists(rep_json));
        const KiCadPcb tuned = read_kicad_pcb_file(out_pcb);
        CHECK(verify_length_matched_board_connectivity(tuned, "DDR3_DQ0"));
        CHECK(verify_length_matched_board_connectivity(tuned, "DDR3_DQ1"));
    }
}

TEST_CASE("length_match: copper arc obstacles, arc lengths, and edge-case diagnostics", "[length_match]") {
    // Regression test for fb_t2q_human live KiCad 10 DRC finding: copper `(arc ...)` tracks must
    // act as exact clearance obstacles AND contribute to copper length/delay measurement.
    LmBoardBuilder bb;
    bb.pads.push_back({"U1", "1", 5.0, 10.0, "F.Cu", "ARC_REF"});
    bb.pads.push_back({"U2", "1", 25.0, 10.0, "F.Cu", "ARC_REF"});
    bb.segs.push_back({5.0, 10.0, 25.0, 10.0, 0.20, "F.Cu", "ARC_REF"});

    bb.pads.push_back({"U1", "2", 5.0, 20.0, "F.Cu", "ARC_TUNE"});
    bb.pads.push_back({"U2", "2", 20.0, 20.0, "F.Cu", "ARC_TUNE"});
    bb.segs.push_back({5.0, 20.0, 20.0, 20.0, 0.20, "F.Cu", "ARC_TUNE"});

    // Inject a foreign copper `(arc ...)` right above ARC_TUNE (y ~ 19.3..19.5) and another arc on ARC_REF.
    std::string raw = bb.build();
    const std::size_t close = raw.rfind(')');
    REQUIRE(close != std::string::npos);
    raw.insert(close,
               "\t(arc (start 10.0 19.5) (mid 12.5 19.3) (end 15.0 19.5) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"arc-obs\"))\n"
               "\t(arc (start 25.0 10.0) (mid 26.0 9.5) (end 27.0 10.0) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"arc-ref\"))\n");

    const KiCadPcb pcb = read_kicad_pcb(raw);
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("arcgrp:ARC_*;tol=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.groups.size() == 1);
    const auto& m_ref = res.groups[0].members[0];
    const auto& m_tune = res.groups[0].members[1];
    CHECK(m_ref.name == "ARC_REF");
    REQUIRE(pcb.arcs.size() == 2);
    CHECK(m_ref.initial_length_um == Approx(20000 + pcb.arcs[0].length_um() + pcb.arcs[1].length_um()));
    auto arc_only = pcb;
    arc_only.segments.clear();
    arc_only.arcs.front().start_um = {5000, 10000};
    arc_only.arcs.front().mid_um = {15000, 5000};
    arc_only.arcs.front().end_um = {25000, 10000};
    CHECK(verify_length_matched_board_connectivity(arc_only, "ARC_REF"));
    CHECK_FALSE(verify_length_matched_board_connectivity(arc_only, "ARC_TUNE"));
    CHECK(m_tune.name == "ARC_TUNE");
    CHECK(m_tune.status == "matched");

    // Verify all emitted meander segments on ARC_TUNE clear the foreign copper arc at y ~ 19.3..19.5.
    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    for (const auto& s : tuned.segments) {
        if (s.net_name != "ARC_TUNE" || !s.locked) continue;
        // Must clear the arc midpoint (12500, 19300) by half_w + half_w + clearance = 400 um!
        CHECK(dist_point_segment({12500.0, 19300.0}, s.start_um, s.end_um) >= 400.0);
    }

    // Edge-case diagnostics: malformed protected property, unrouted diff pair, empty board groups.
    KiCadBoardProperty bad_prop;
    bad_prop.key = "hyperroute.length_matched_nets";
    bad_prop.value = "(wrong_head 123)";
    std::string perr;
    CHECK(decode_protected_nets_property(bad_prop, &perr).empty());
    CHECK(!perr.empty());

    LmBoardBuilder empty_bb;
    empty_bb.extra_nets = {"FOO", "BAR_P", "BAR_N"};
    empty_bb.props.push_back(bad_prop);
    const KiCadPcb empty_pcb = read_kicad_pcb(empty_bb.build());
    const auto res_none = match_board_lengths(empty_pcb);
    CHECK(res_none.groups.empty());
    CHECK(!res_none.warnings.empty());

    LengthMatchOptions unrouted_opts;
    LengthMatchGroupSpec ug;
    REQUIRE(parse_length_group_spec("unr:FOO,BAR_*;target=10mm", ug));
    unrouted_opts.groups.push_back(ug);
    const auto res_unr = match_board_lengths(empty_pcb, nullptr, unrouted_opts);
    REQUIRE(res_unr.groups.size() == 1);
    CHECK_FALSE(res_unr.all_matched);
    for (const auto& m : res_unr.groups[0].members) {
        CHECK(m.status == "unrouted");
    }
}

TEST_CASE("length_match: JSON escapes, ferrite chains, custom rules, circle outline, and calibrated via", "[length_match]") {
    // 1. JSON parser full coverage (escapes, null, empty containers, malformed inputs)
    std::vector<LengthMatchGroupSpec> jg;
    std::string err;
    const std::string valid_j =
        R"({"meta": null, "empty_arr": [], "empty_obj": {}, "groups": [{"name": "g\"1\\\n\t\r\b\f\/\u0041", "patterns": ["N0", "N1"], "target_ps": 100.0, "tolerance_ps": 1.0}]})";
    REQUIRE(parse_length_groups_json(valid_j, jg, &err));
    REQUIRE(jg.size() == 1);
    CHECK_THAT(jg[0].name, ContainsSubstring("g\"1"));

    for (const char* bad : {"", "[] extra", "\"unterminated", "\"bad\\u12\"", "\"bad\\u12ZZ\"",
                            "[1 2]", "{\"a\" 1}", "{\"a\": 1 \"b\": 2}", "[1e]", "[123]"}) {
        CHECK_FALSE(parse_length_groups_json(bad, jg, &err));
    }

    // Bare mm number in spec parser
    LengthMatchGroupSpec bare;
    REQUIRE(parse_length_group_spec("bare:N0,N1;tol=0.2;target=15", bare, &err));
    CHECK(bare.tolerance_um == Approx(200.0));
    CHECK(bare.target_length_um == Approx(15000.0));

    // 2. Circle outline + ferrite bead (FB1) + compact DDR pair (SDQS0P/N) + custom layer_constraints + calibrated via
    LmBoardBuilder bb;
    bb.use_circle_outline = true;
    // Reference chain across FB1 (reverse pad order: FB1 connects NET_END -> NET_START)
    bb.pads.push_back({"U1", "1", 20.0, 15.0, "F.Cu", "NET_START"});
    bb.pads.push_back({"FB1", "2", 26.0, 15.0, "F.Cu", "NET_START"});
    bb.pads.push_back({"FB1", "1", 27.5, 15.0, "F.Cu", "NET_END"});
    bb.pads.push_back({"U2", "1", 35.0, 15.0, "B.Cu", "NET_END"});
    bb.segs.push_back({20.0, 15.0, 26.0, 15.0, 0.20, "F.Cu", "NET_START"});
    bb.segs.push_back({27.5, 15.0, 32.0, 15.0, 0.20, "F.Cu", "NET_END"});
    bb.vias.push_back({32.0, 15.0, 0.45, 0.20, "F.Cu", "B.Cu", "NET_END"});
    bb.segs.push_back({32.0, 15.0, 35.0, 15.0, 0.20, "B.Cu", "NET_END"});

    // Compact DDR pair SDQS0P / SDQS0N boxed tightly to exercise pair shortfall + custom rules
    bb.pads.push_back({"U1", "2", 20.0, 22.0, "F.Cu", "SDQS0P"});
    bb.pads.push_back({"U2", "2", 28.0, 22.0, "F.Cu", "SDQS0P"});
    bb.segs.push_back({20.0, 22.0, 28.0, 22.0, 0.20, "F.Cu", "SDQS0P"});
    bb.pads.push_back({"U1", "3", 20.0, 22.5, "F.Cu", "SDQS0N"});
    bb.pads.push_back({"U2", "3", 28.0, 22.5, "F.Cu", "SDQS0N"});
    bb.segs.push_back({20.0, 22.5, 28.0, 22.5, 0.20, "F.Cu", "SDQS0N"});

    // Foreign filled zone + obstacle pad near SDQS0P/N to trigger pad/zone checks and pair shortfall
    bb.foreign_zones.push_back({19.0, 20.0, 29.0, 21.6, "F.Cu", "AUX"});
    bb.pads.push_back({"J9", "1", 24.0, 23.2, "F.Cu", "AUX", 0.5, 0.5, 0.25});

    // Explicit pair intent property on board
    DiffPairIntent dpi;
    dpi.name = "EXPL_PAIR";
    dpi.net_p = "SDQS0P";
    dpi.net_n = "SDQS0N";
    bb.props.push_back(encode_pair_intent_property(dpi));

    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 180.0;
    rules.board_rules.min_hole_clearance_um = 220.0;
    rules.board_rules.min_copper_edge_clearance_um = 400.0;
    KiCadNetClass nc;
    nc.name = "HS";
    nc.priority = 1;
    nc.clearance_um = 200.0;
    nc.diff_pair_gap_um = 220.0;
    nc.tuning_profile = "TP1";
    rules.net_classes.push_back(nc);
    rules.netclass_patterns.push_back({"*", "HS"});
    KiCadLayerConstraint lc;
    lc.name = "hs_clr";
    lc.net_class_pattern = "HS";
    lc.min_clearance_um = 210.0;
    rules.layer_constraints.push_back(lc);

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    opts.mode = LengthMatchMode::Time;
    opts.groups.clear();
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("mix:NET_END,SDQS0*;target=250ps;tol=1.0ps", g));
    opts.groups.push_back(g);
    PairDelayCalibration cal;
    cal.source = "vna";
    cal.layers = {{"F.Cu", 6.0, 1.0, "vna"}, {"B.Cu", 6.0, 1.0, "vna"}};
    cal.vias = {{"F.Cu", "B.Cu", 11.0, 2.0, "vna"}};
    opts.calibration = cal;

    const auto res = match_board_lengths(pcb, &rules, opts);
    REQUIRE(res.ok);
    REQUIRE(res.groups.size() == 1);
    const std::string json = format_length_match_report_json(res);
    CHECK_THAT(json, ContainsSubstring("\"FB1\""));
    CHECK_THAT(json, ContainsSubstring("\"shortfall\""));

    // Also run `profiles` keyword with `format_length_match_report_json` and `no-series` mode.
    LengthMatchOptions prof_opts;
    LengthMatchGroupSpec pg;
    REQUIRE(parse_length_group_spec("profiles", pg));
    prof_opts.groups.push_back(pg);
    const auto res_p = match_board_lengths(pcb, &rules, prof_opts);
    CHECK_THAT(format_length_match_report_json(res_p), ContainsSubstring("kicad_tuning_profile"));

    LengthMatchOptions noser_opts;
    LengthMatchGroupSpec nsg;
    REQUIRE(parse_length_group_spec("ns:NET_START,NET_END;no-series", nsg));
    noser_opts.groups.push_back(nsg);
    const auto res_ns = match_board_lengths(pcb, &rules, noser_opts);
    REQUIRE(res_ns.groups.size() == 1);
    CHECK(res_ns.groups[0].members.size() == 2);
}

TEST_CASE("Length matching uses the cutouts of a keepout", "[length_match][zone_cutouts]") {
    LmBoardBuilder bb;
    for (int i = 0; i < 2; ++i) {
        const std::string net = "DQ" + std::to_string(i);
        const double x = 15.0 + 4.0 * i, y = 6.0 + 8.0 * i;
        bb.pads.push_back({"U1", std::to_string(i + 1), 5.0, y, "F.Cu", net});
        bb.pads.push_back({"U2", std::to_string(i + 1), x, y, "F.Cu", net});
        bb.segs.push_back({5.0, y, x, y, 0.20, "F.Cu", net});
    }
    const std::string plain = bb.build();
    // The board is in the cutout of a keepout, so that the result is that of the board without the keepout.
    const std::string outer = "(polygon (pts (xy -90 -90) (xy 190 -90) (xy 190 190) (xy -90 190)))";
    const std::string cutout = "(polygon (pts (xy -80 -80) (xy 180 -80) (xy 180 180) (xy -80 180)))";
    const auto with_keepout = [&](const std::string& polygons) {
        std::string text = plain;
        text.insert(text.rfind(')'), "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"In1.Cu\" \"In2.Cu\" \"B.Cu\")"
                                     " (uuid \"ring\") (keepout (tracks not_allowed) (vias not_allowed)) " + polygons + ")\n");
        return read_kicad_pcb(text);
    };
    LengthMatchOptions opts;
    opts.mode = LengthMatchMode::Length;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("byte0:DQ*;tol=0.25mm", g));
    opts.groups.push_back(g);
    CHECK_FALSE(match_board_lengths(with_keepout(outer), nullptr, opts).all_matched);
    CHECK(match_board_lengths(with_keepout(outer + cutout), nullptr, opts).all_matched);
}
