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
#include "kr/gui_document.hpp"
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
    std::optional<double> die_length_mm = std::nullopt;
    std::optional<double> die_delay_ps = std::nullopt;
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
        os.precision(10);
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
    CHECK(arc_chain.copper_length_um == Approx(10000 + 2500 * std::acos(-1.0)).margin(0.1));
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
    bb.pads.push_back({"C2", "1", 9.0, 25.0, "F.Cu", "TX1"});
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

    // The board output must leave the complete report on stdout.
    {
        auto [code, o, e] = run({"--match-lengths", in_pcb, "--output", td.at("stdout.kicad_pcb")});
        CHECK(code == kExitOk);
        REQUIRE_FALSE(o.empty());
        CHECK(o.front() == '{');
        CHECK_THAT(o, ContainsSubstring("\"shortfall_mm\""));
    }

    // Protect the group file and both companion files, including hard links.
    {
        const auto link = td.at("alias.json");
        fs::create_hard_link(grp_json, link);
        for (const auto& path : {grp_json, link, td.at("board.kicad_pro"), td.at("board.kicad_dru")}) {
            CAPTURE(path);
            auto [code, o, e] = run({"--match-lengths", in_pcb, "--length-group", "@" + grp_json,
                                     "--length-report", path});
            CHECK(code == kExitUsage);
            CHECK_THAT(e, ContainsSubstring("--length-report"));
        }
        CHECK(fs::equivalent(link, grp_json));
        CHECK_FALSE(fs::exists(td.at("board.kicad_pro")));
        CHECK_FALSE(fs::exists(td.at("board.kicad_dru")));
    }

    // A failure report also protects each input. Do not write a board for invalid units.
    {
        const auto missing = td.at("missing.kicad_pcb");
        const auto failure = td.at("failure.json");
        CHECK(std::get<0>(run({"--match-lengths", missing, "--report", failure})) == kExitError);
        CHECK(fs::exists(failure));
        const auto invalid = td.at("invalid.kicad_pcb");
        CHECK(std::get<0>(run({"--match-lengths", in_pcb, "--time-matching", "--length-group",
                               "wrong:DDR3_*;target=17mm", "--output", invalid})) != kExitOk);
        CHECK_FALSE(fs::exists(invalid));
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
    // One arc is disconnected. The other continues past the terminal pad.
    CHECK(m_ref.initial_length_um == Approx(20000));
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

namespace {

// Independent copper-graph walker (plan item 366).
// Parses copper segments, vias, pads, and 2-pad series passives directly from `pcb`,
// without sharing the matcher's graph code, and computes driver-to-receiver length
// and Item 312 propagation delay along the unique path.
struct IndependentWalkResult {
    bool reachable = false;
    bool has_loop = false;
    double length_um = 0.0;
    double copper_um = 0.0;
    double via_barrel_um = 0.0;
    double delay_ps = 0.0;
    std::vector<std::string> series_refs;
};

IndependentWalkResult independent_walk_driver_to_receiver(
    const KiCadPcb& pcb, std::string_view driver_pin, std::string_view receiver_pin,
    bool trace_series = true, bool include_via_barrel = true) {
    IndependentWalkResult out;
    const auto copper_layers = pcb.copper_layer_names();
    std::map<std::string, int> lmap;
    for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) {
        lmap[copper_layers[static_cast<std::size_t>(i)]] = i;
    }

    // Build Item 312 physical stackup gaps independently.
    struct WalkGap {
        double h_um = 0.0;
        double er = 0.0;
        double barrel_um = 0.0;
    };
    std::vector<WalkGap> gaps;
    std::vector<double> cu_t;
    if (pcb.stackup.has_stackup && copper_layers.size() >= 2 &&
        pcb.stackup.copper_layers.size() == copper_layers.size()) {
        bool ok = true;
        cu_t.resize(copper_layers.size(), 0.0);
        for (std::size_t i = 0; i < copper_layers.size(); ++i) {
            const auto& cu = pcb.stackup.copper_layers[i];
            if (cu.canonical_name != copper_layers[i] || !cu.thickness_um || *cu.thickness_um <= 0.0) {
                ok = false;
                break;
            }
            cu_t[i] = *cu.thickness_um;
            if (i == 0) continue;
            WalkGap g;
            for (const auto* ply : pcb.stackup.dielectrics_between(copper_layers[i - 1], copper_layers[i])) {
                if (!ply->thickness_um || *ply->thickness_um <= 0.0 || !ply->epsilon_r || *ply->epsilon_r < 1.0) {
                    ok = false;
                    break;
                }
                g.h_um += *ply->thickness_um;
                g.er += (*ply->thickness_um) * (*ply->epsilon_r);
            }
            if (!ok || g.h_um <= 0.0) {
                ok = false;
                break;
            }
            g.er /= g.h_um;
            g.barrel_um = g.h_um + 0.5 * (cu_t[i - 1] + cu_t[i]);
            gaps.push_back(g);
        }
        if (!ok) gaps.clear();
    }

    auto track_rate_ps_per_um = [&](int layer, double width_um) -> double {
        const int nl = static_cast<int>(copper_layers.size());
        const bool outer = (layer <= 0 || layer >= nl - 1);
        if (gaps.empty()) return estimated_fr4_ps_per_mm(outer) / 1000.0;
        if (outer) {
            const auto& g = (layer == 0) ? gaps.front() : gaps.back();
            return microstrip_ps_per_mm(width_um, g.h_um, cu_t[static_cast<std::size_t>(layer)], g.er) / 1000.0;
        }
        const auto& a = gaps[static_cast<std::size_t>(layer - 1)];
        const auto& b = gaps[static_cast<std::size_t>(layer)];
        return dielectric_ps_per_mm((a.h_um * a.er + b.h_um * b.er) / (a.h_um + b.h_um)) / 1000.0;
    };

    auto via_gap_len_delay = [&](int lower_layer) -> std::pair<double, double> {
        const int nl = static_cast<int>(copper_layers.size());
        if (nl < 2) return {0.0, 0.0};
        if (gaps.empty()) {
            const double len = estimated_board_thickness_um() / static_cast<double>(nl - 1);
            return {len, (len / 1000.0) * estimated_fr4_ps_per_mm(false)};
        }
        const auto& g = gaps[static_cast<std::size_t>(lower_layer)];
        return {g.barrel_um, (g.barrel_um / 1000.0) * dielectric_ps_per_mm(g.er)};
    };

    // Collect all pads and find driver/receiver.
    struct WPad {
        const KiCadPad* pad = nullptr;
        std::string id;
        std::vector<int> layers;
        Shape shape;
    };
    std::vector<WPad> pads;
    std::size_t drv_idx = std::numeric_limits<std::size_t>::max();
    std::size_t rx_idx = std::numeric_limits<std::size_t>::max();
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.net_name.empty()) continue;
            WPad wp;
            wp.pad = &p;
            wp.id = fp.reference + "-" + p.pad_number;
            for (const auto& ln : p.copper_layers) {
                auto it = lmap.find(ln);
                if (it != lmap.end()) wp.layers.push_back(it->second);
            }
            wp.shape = p.copper_shape_world();
            if (wp.id == driver_pin) drv_idx = pads.size();
            if (wp.id == receiver_pin) rx_idx = pads.size();
            pads.push_back(std::move(wp));
        }
    }
    if (drv_idx >= pads.size() || rx_idx >= pads.size()) return out;

    struct WEdge {
        std::size_t to = 0;
        double copper_um = 0.0;
        double via_um = 0.0;
        double delay_ps = 0.0;
        std::string series_ref;
    };
    std::vector<std::vector<WEdge>> adj(pads.size());

    auto is_power = [](std::string_view n) {
        return n.empty() || n == "GND" || n == "VCC" || n == "VDD" || n == "VSS";
    };
    auto is_two_pad_series = [&](const KiCadFootprint& fp) {
        if (fp.pads.size() != 2 || fp.reference.size() < 2) return false;
        const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(fp.reference[0])));
        const bool ok_pfx = ((c0 == 'R' || c0 == 'C' || c0 == 'L') &&
                             std::isdigit(static_cast<unsigned char>(fp.reference[1]))) ||
                            (fp.reference.size() >= 3 && c0 == 'F' &&
                             std::toupper(static_cast<unsigned char>(fp.reference[1])) == 'B' &&
                             std::isdigit(static_cast<unsigned char>(fp.reference[2])));
        if (!ok_pfx) return false;
        const auto& a = fp.pads[0].net_name;
        const auto& b = fp.pads[1].net_name;
        return !a.empty() && !b.empty() && a != b && !is_power(a) && !is_power(b);
    };

    // Collect relevant nets via series passives starting from driver's net.
    std::set<std::string> nets{pads[drv_idx].pad->net_name};
    if (trace_series) {
        bool grew = true;
        while (grew) {
            grew = false;
            for (const auto& fp : pcb.footprints) {
                if (!is_two_pad_series(fp)) continue;
                const auto& a = fp.pads[0].net_name;
                const auto& b = fp.pads[1].net_name;
                if (nets.count(a) && !nets.count(b)) {
                    nets.insert(b);
                    grew = true;
                } else if (nets.count(b) && !nets.count(a)) {
                    nets.insert(a);
                    grew = true;
                }
            }
        }
    }

    // Build per-net split segment + via graph.
    for (const auto& net : nets) {
        std::vector<std::size_t> npads;
        for (std::size_t i = 0; i < pads.size(); ++i) {
            if (pads[i].pad->net_name == net) npads.push_back(i);
        }
        std::map<int, std::vector<Vec2>> pts;
        const auto segs = pcb.segments_on_net(net);
        for (const auto* s : segs) {
            auto lit = lmap.find(s->layer);
            if (lit == lmap.end() || s->length_um() <= 1e-3) continue;
            pts[lit->second].push_back(s->start_um);
            pts[lit->second].push_back(s->end_um);
        }
        std::map<int, std::vector<std::pair<Vec2, std::size_t>>> lnodes;
        auto node = [&](int layer, Vec2 p) -> std::size_t {
            for (std::size_t pi : npads) {
                if (std::find(pads[pi].layers.begin(), pads[pi].layers.end(), layer) != pads[pi].layers.end() &&
                    dist_point_shape(p, pads[pi].shape) <= 1.0) {
                    return pi;
                }
            }
            for (const auto& [kp, id] : lnodes[layer]) {
                if (norm(kp - p) <= 1.0) return id;
            }
            const std::size_t id = adj.size();
            adj.emplace_back();
            lnodes[layer].emplace_back(p, id);
            return id;
        };
        for (const auto* v : pcb.vias_on_net(net)) {
            int lmin = static_cast<int>(copper_layers.size()), lmax = -1;
            for (const auto& ln : v->span_layers) {
                auto lit = lmap.find(ln);
                if (lit != lmap.end()) {
                    lmin = std::min(lmin, lit->second);
                    lmax = std::max(lmax, lit->second);
                }
            }
            if (lmax < lmin && !copper_layers.empty()) {
                lmin = 0;
                lmax = static_cast<int>(copper_layers.size()) - 1;
            }
            for (int l = lmin; l <= lmax; ++l) {
                pts[l].push_back(v->position_um);
                if (l > lmin) {
                    const std::size_t a = node(l - 1, v->position_um);
                    const std::size_t b = node(l, v->position_um);
                    if (a != b) {
                        const auto [vl, vp] = via_gap_len_delay(l - 1);
                        adj[a].push_back({b, 0.0, vl, vp, {}});
                        adj[b].push_back({a, 0.0, vl, vp, {}});
                    }
                }
            }
        }
        // Pad projections and crossings.
        for (std::size_t i = 0; i < segs.size(); ++i) {
            const auto* s = segs[i];
            auto lit = lmap.find(s->layer);
            if (lit == lmap.end()) continue;
            const Vec2 d = s->end_um - s->start_um;
            const double d2 = dot(d, d);
            if (d2 <= 1e-6) continue;
            for (std::size_t pi : npads) {
                if (std::find(pads[pi].layers.begin(), pads[pi].layers.end(), lit->second) == pads[pi].layers.end()) continue;
                const double t = std::clamp(dot(pads[pi].pad->position_um - s->start_um, d) / d2, 0.0, 1.0);
                const Vec2 foot = s->start_um + d * t;
                if (dist_point_shape(foot, pads[pi].shape) <= 1.0) pts[lit->second].push_back(foot);
            }
            for (std::size_t j = 0; j < i; ++j) {
                const auto* r = segs[j];
                if (r->layer != s->layer) continue;
                const Vec2 e = r->end_um - r->start_um;
                const double det = cross(d, e);
                if (std::abs(det) <= 1e-9) continue;
                const double t = cross(r->start_um - s->start_um, e) / det;
                const double u = cross(r->start_um - s->start_um, d) / det;
                if (t > 1e-6 && t < 1.0 - 1e-6 && u > 1e-6 && u < 1.0 - 1e-6) {
                    pts[lit->second].push_back(s->start_um + d * t);
                }
            }
        }
        std::map<int, std::vector<Vec2>> unique_pts;
        for (auto& [l, vec] : pts) {
            for (const Vec2& p : vec) {
                bool dup = false;
                for (const Vec2& k : unique_pts[l]) {
                    if (norm(p - k) <= 1.0) {
                        dup = true;
                        break;
                    }
                }
                if (!dup) unique_pts[l].push_back(p);
            }
        }
        std::map<std::tuple<int, std::size_t, std::size_t>, double> ivs;
        for (const auto* s : segs) {
            auto lit = lmap.find(s->layer);
            if (lit == lmap.end() || s->length_um() <= 1e-3) continue;
            const auto& uvec = unique_pts[lit->second];
            const Vec2 dir = (s->end_um - s->start_um) * (1.0 / s->length_um());
            std::vector<std::pair<double, std::size_t>> cuts;
            for (std::size_t k = 0; k < uvec.size(); ++k) {
                if (dist_point_segment(uvec[k], s->start_um, s->end_um) <= 1.0) {
                    cuts.emplace_back(dot(uvec[k] - s->start_um, dir), k);
                }
            }
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t k = 1; k < cuts.size(); ++k) {
                const auto [ia, ib] = std::minmax(cuts[k - 1].second, cuts[k].second);
                if (ia == ib) continue;
                auto& w = ivs[{lit->second, ia, ib}];
                w = std::max(w, s->width_um);
            }
        }
        for (const auto& [key, w] : ivs) {
            const auto [l, ia, ib] = key;
            const Vec2 pa = unique_pts[l][ia];
            const Vec2 pb = unique_pts[l][ib];
            const std::size_t na = node(l, pa);
            const std::size_t nb = node(l, pb);
            if (na == nb) continue;
            const double len = norm(pb - pa);
            const double ps = len * track_rate_ps_per_um(l, w);
            adj[na].push_back({nb, len, 0.0, ps, {}});
            adj[nb].push_back({na, len, 0.0, ps, {}});
        }
    }

    // Bridge 2-pad series passives.
    if (trace_series) {
        for (const auto& fp : pcb.footprints) {
            if (!is_two_pad_series(fp)) continue;
            std::size_t a = pads.size(), b = pads.size();
            for (std::size_t i = 0; i < pads.size(); ++i) {
                if (pads[i].pad == &fp.pads[0]) a = i;
                if (pads[i].pad == &fp.pads[1]) b = i;
            }
            if (a < pads.size() && b < pads.size() && a != b) {
                adj[a].push_back({b, 0.0, 0.0, 0.0, fp.reference});
                adj[b].push_back({a, 0.0, 0.0, 0.0, fp.reference});
            }
        }
    }

    // BFS from drv_idx.
    constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> parent(adj.size(), kNone);
    std::vector<WEdge> via_edge(adj.size());
    std::vector<std::size_t> q{drv_idx};
    parent[drv_idx] = drv_idx;
    for (std::size_t qi = 0; qi < q.size(); ++qi) {
        const std::size_t u = q[qi];
        for (const auto& e : adj[u]) {
            if (e.to == parent[u]) continue;
            if (parent[e.to] != kNone) {
                out.has_loop = true;
                return out;
            }
            parent[e.to] = u;
            via_edge[e.to] = e;
            q.push_back(e.to);
        }
    }
    if (parent[rx_idx] == kNone) return out;
    out.reachable = true;
    std::set<std::string> srefs;
    for (std::size_t cur = rx_idx; cur != drv_idx; cur = parent[cur]) {
        const auto& e = via_edge[cur];
        out.copper_um += e.copper_um;
        out.via_barrel_um += e.via_um;
        out.delay_ps += e.delay_ps;
        if (!e.series_ref.empty()) srefs.insert(e.series_ref);
    }
    out.series_refs.assign(srefs.begin(), srefs.end());
    out.length_um = out.copper_um + (include_via_barrel ? out.via_barrel_um : 0.0);
    return out;
}

bool has_exact_segment(const KiCadPcb& pcb, std::string_view net, std::string_view layer,
                       double x0_mm, double y0_mm, double x1_mm, double y1_mm) {
    const Vec2 a{x0_mm * 1000.0, y0_mm * 1000.0};
    const Vec2 b{x1_mm * 1000.0, y1_mm * 1000.0};
    for (const auto& s : pcb.segments) {
        if (s.net_name != net || s.layer != layer) continue;
        const bool fwd = norm(s.start_um - a) <= 1.0 && norm(s.end_um - b) <= 1.0;
        const bool rev = norm(s.start_um - b) <= 1.0 && norm(s.end_um - a) <= 1.0;
        if (fwd || rev) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("item366: two-branch net tunes only the short branch and preserves trunk and long branch",
          "[length_match][item366]") {
    LmBoardBuilder bb;
    bb.x1 = 60.0;
    bb.y1 = 45.0;
    // U1-1 (5,15) --10mm trunk--> J(15,15) --20mm long branch--> U2-1 (35,15)  [30 mm]
    //                                      --14mm short branch-> U3-1 (15,29)  [24 mm]
    bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "CLK"});
    bb.pads.push_back({"U2", "1", 35.0, 15.0, "F.Cu", "CLK"});
    bb.pads.push_back({"U3", "1", 15.0, 29.0, "F.Cu", "CLK"});
    bb.segs.push_back({5.0, 15.0, 15.0, 15.0, 0.20, "F.Cu", "CLK"});
    bb.segs.push_back({15.0, 15.0, 35.0, 15.0, 0.20, "F.Cu", "CLK"});
    bb.segs.push_back({15.0, 15.0, 15.0, 29.0, 0.20, "F.Cu", "CLK"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("clk2:CLK;driver=U1-1;receivers=U2-1,U3-1;max_diff=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.modified);
    REQUIRE(res.groups.size() == 1);
    const auto& gr = res.groups[0];
    CHECK(gr.driver_pin == "U1-1");
    CHECK(gr.target_length_um == Approx(30000.0).margin(1.0));
    CHECK(gr.achieved_spread_um <= 250.0);
    REQUIRE(gr.members.size() == 2);

    const auto& m_long = gr.members[0];
    const auto& m_short = gr.members[1];
    CHECK(m_long.name == "U1-1->U2-1");
    CHECK(m_long.kind == LengthMatchMemberKind::PinPair);
    CHECK(m_long.status == "untouched");
    CHECK(m_long.meander_count == 0);
    CHECK(m_long.achieved_length_um == Approx(30000.0).margin(1.0));

    CHECK(m_short.name == "U1-1->U3-1");
    CHECK(m_short.kind == LengthMatchMemberKind::PinPair);
    CHECK(m_short.status == "matched");
    CHECK(m_short.meander_count >= 1);
    CHECK(m_short.initial_length_um == Approx(24000.0).margin(1.0));
    CHECK(m_short.achieved_length_um == Approx(30000.0).margin(250.0));

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    // Shared trunk and long branch remain verbatim.
    CHECK(has_exact_segment(tuned, "CLK", "F.Cu", 5.0, 15.0, 15.0, 15.0));
    CHECK(has_exact_segment(tuned, "CLK", "F.Cu", 15.0, 15.0, 35.0, 15.0));

    // Independent copper-graph walk confirms both lengths and zero loops.
    const auto w_long = independent_walk_driver_to_receiver(tuned, "U1-1", "U2-1");
    const auto w_short = independent_walk_driver_to_receiver(tuned, "U1-1", "U3-1");
    REQUIRE(w_long.reachable);
    REQUIRE_FALSE(w_long.has_loop);
    REQUIRE(w_short.reachable);
    REQUIRE_FALSE(w_short.has_loop);
    CHECK(w_long.length_um == Approx(m_long.achieved_length_um).margin(1.0));
    CHECK(w_short.length_um == Approx(m_short.achieved_length_um).margin(1.0));
    CHECK(std::abs(w_long.length_um - w_short.length_um) <= 250.0);

    verify_native_with_core_verifier(tuned, 200.0, {"CLK"});

    // Deterministic across runs, idempotent on re-run, and preserved by cleanup.
    const LengthMatchResult res2 = match_board_lengths(pcb, nullptr, opts);
    CHECK(res2.tuned_pcb_text == res.tuned_pcb_text);
    CHECK(format_length_match_report_json(res2) == format_length_match_report_json(res));
    CHECK_THAT(format_length_match_report_json(res), ContainsSubstring("\"kind\": \"pin_pair\""));
    CHECK_THAT(format_length_match_report_json(res), ContainsSubstring("\"achieved_spread_mm\""));

    const LengthMatchResult rerun = match_board_lengths(tuned, nullptr, opts);
    CHECK(rerun.all_matched);
    CHECK_FALSE(rerun.modified);

    const NativeCleanupResult clean = cleanup_native_length_matched(tuned);
    CHECK(clean.preserved_tuned_segments >= 1);
    const auto w_clean = independent_walk_driver_to_receiver(read_kicad_pcb(clean.cleaned_pcb_text), "U1-1", "U3-1");
    CHECK(w_clean.length_um == Approx(w_short.length_um).margin(1.0));
}

TEST_CASE("item366: three-branch net with unsplit shared trunk tunes both short branches without altering others",
          "[length_match][item366]") {
    LmBoardBuilder bb;
    bb.x1 = 60.0;
    bb.y1 = 50.0;
    // Single unsplit segment (5,15)->(29,15) from U1-1 to U2-1:
    //   trunk (5,15)->(15,15) = 10mm (shared by U2-1, U3-1, U4-1)
    //   branch U2-1 (15,15)->(29,15) = 14mm -> total 24mm (short!)
    // Nested sub-trunk (15,15)->(15,20) = 5mm (shared by U3-1 and U4-1):
    //   branch U3-1 (15,20)->(35,20) = 20mm -> total 35mm (longest!)
    //   branch U4-1 (15,20)->(15,36) = 16mm -> total 31mm (short!)
    bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "CLK3"});
    bb.pads.push_back({"U2", "1", 29.0, 15.0, "F.Cu", "CLK3"});
    bb.pads.push_back({"U3", "1", 35.0, 20.0, "F.Cu", "CLK3"});
    bb.pads.push_back({"U4", "1", 15.0, 36.0, "F.Cu", "CLK3"});
    bb.segs.push_back({5.0, 15.0, 29.0, 15.0, 0.20, "F.Cu", "CLK3"});
    bb.segs.push_back({15.0, 15.0, 15.0, 20.0, 0.20, "F.Cu", "CLK3"});
    bb.segs.push_back({15.0, 20.0, 35.0, 20.0, 0.20, "F.Cu", "CLK3"});
    bb.segs.push_back({15.0, 20.0, 15.0, 36.0, 0.20, "F.Cu", "CLK3"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    // Empty receiver list auto-discovers all three receivers from driver pad U1-1.
    REQUIRE(parse_length_group_spec("clk3:driver=U1-1;max_diff=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.modified);
    REQUIRE(res.groups.size() == 1);
    const auto& gr = res.groups[0];
    REQUIRE(gr.members.size() == 3);
    CHECK(gr.target_length_um == Approx(35000.0).margin(1.0));
    CHECK(gr.achieved_spread_um <= 250.0);

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    // Root trunk piece (5,15)->(15,15), nested sub-trunk (15,15)->(15,20), and U3-1 branch stay straight.
    CHECK(has_exact_segment(tuned, "CLK3", "F.Cu", 5.0, 15.0, 15.0, 15.0));
    CHECK(has_exact_segment(tuned, "CLK3", "F.Cu", 15.0, 15.0, 15.0, 20.0));
    CHECK(has_exact_segment(tuned, "CLK3", "F.Cu", 15.0, 20.0, 35.0, 20.0));

    for (const auto& m : gr.members) {
        const auto w = independent_walk_driver_to_receiver(tuned, m.driver_pin, m.receiver_pin);
        REQUIRE(w.reachable);
        REQUIRE_FALSE(w.has_loop);
        CHECK(w.length_um == Approx(m.achieved_length_um).margin(1.0));
        CHECK(w.length_um == Approx(35000.0).margin(250.0));
        if (m.receiver_pin == "U3-1") {
            CHECK(m.status == "untouched");
            CHECK(w.length_um == Approx(35000.0).margin(0.5));
        } else {
            CHECK(m.status == "matched");
            CHECK(m.meander_count >= 1);
        }
    }

    verify_native_with_core_verifier(tuned, 200.0, {"CLK3"});
}

TEST_CASE("item366: series resistor on trunk and branch is included in driver-to-receiver matching",
          "[length_match][item366]") {
    LmBoardBuilder bb;
    bb.x1 = 60.0;
    bb.y1 = 45.0;
    // Trunk: U1-1 (5,15) --6mm (CLK_IN)--> R1 (11,15 / 12.5,15) --6mm (CLK_T)--> J(18.5,15) [12 mm]
    // Branch A (long):  J(18.5,15) --20mm (CLK_T)--> U2-1 (38.5,15) [total 32 mm, series {R1}]
    // Branch B (short): J(18.5,15) --7mm (CLK_T)--> R2 (18.5,22 / 18.5,23.5) --8mm (CLK_B)--> U3-1 (26.5,23.5)
    //                   [total 27 mm, deficit 5 mm, series {R1, R2}]
    // Decoupling cap C1 from CLK_B to GND must be ignored.
    bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "CLK_IN"});
    bb.pads.push_back({"R1", "1", 11.0, 15.0, "F.Cu", "CLK_IN"});
    bb.pads.push_back({"R1", "2", 12.5, 15.0, "F.Cu", "CLK_T"});
    bb.pads.push_back({"U2", "1", 38.5, 15.0, "F.Cu", "CLK_T"});
    bb.pads.push_back({"R2", "1", 18.5, 22.0, "F.Cu", "CLK_T"});
    bb.pads.push_back({"R2", "2", 18.5, 23.5, "F.Cu", "CLK_B"});
    bb.pads.push_back({"U3", "1", 26.5, 23.5, "F.Cu", "CLK_B"});
    bb.pads.push_back({"C1", "1", 26.5, 25.5, "F.Cu", "CLK_B"});
    bb.pads.push_back({"C1", "2", 26.5, 27.5, "F.Cu", "GND"});

    bb.segs.push_back({5.0, 15.0, 11.0, 15.0, 0.20, "F.Cu", "CLK_IN"});
    bb.segs.push_back({12.5, 15.0, 18.5, 15.0, 0.20, "F.Cu", "CLK_T"});
    bb.segs.push_back({18.5, 15.0, 38.5, 15.0, 0.20, "F.Cu", "CLK_T"});
    bb.segs.push_back({18.5, 15.0, 18.5, 22.0, 0.20, "F.Cu", "CLK_T"});
    bb.segs.push_back({18.5, 23.5, 26.5, 23.5, 0.20, "F.Cu", "CLK_B"});
    bb.segs.push_back({26.5, 23.5, 26.5, 25.5, 0.20, "F.Cu", "CLK_B"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("ser_tree:CLK_IN;driver=U1-1;receivers=U2-1,U3-1;max_diff=0.25mm", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.modified);
    REQUIRE(res.groups.size() == 1);
    const auto& gr = res.groups[0];
    REQUIRE(gr.members.size() == 2);
    CHECK(gr.achieved_spread_um <= 250.0);

    const auto& ma = gr.members[0];
    const auto& mb = gr.members[1];
    CHECK(ma.receiver_pin == "U2-1");
    CHECK(ma.status == "untouched");
    CHECK(ma.chain.series_components == std::vector<std::string>{"R1"});
    CHECK(ma.achieved_length_um == Approx(32000.0).margin(1.0));

    CHECK(mb.receiver_pin == "U3-1");
    CHECK(mb.status == "matched");
    CHECK(mb.initial_length_um == Approx(27000.0).margin(1.0));
    CHECK(mb.achieved_length_um == Approx(32000.0).margin(250.0));
    CHECK(mb.chain.series_components == std::vector<std::string>{"R1", "R2"});

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    // Trunk and branch A remain unchanged.
    CHECK(has_exact_segment(tuned, "CLK_IN", "F.Cu", 5.0, 15.0, 11.0, 15.0));
    CHECK(has_exact_segment(tuned, "CLK_T", "F.Cu", 12.5, 15.0, 18.5, 15.0));
    CHECK(has_exact_segment(tuned, "CLK_T", "F.Cu", 18.5, 15.0, 38.5, 15.0));

    const auto wa = independent_walk_driver_to_receiver(tuned, "U1-1", "U2-1");
    const auto wb = independent_walk_driver_to_receiver(tuned, "U1-1", "U3-1");
    REQUIRE(wa.reachable);
    REQUIRE(wb.reachable);
    CHECK(wa.length_um == Approx(ma.achieved_length_um).margin(1.0));
    CHECK(wb.length_um == Approx(mb.achieved_length_um).margin(1.0));
    CHECK(wa.series_refs == std::vector<std::string>{"R1"});
    CHECK(wb.series_refs == std::vector<std::string>{"R1", "R2"});
    CHECK(std::abs(wa.length_um - wb.length_um) <= 250.0);

    verify_native_with_core_verifier(tuned, 200.0, {"CLK_IN", "CLK_T", "CLK_B"});
}

TEST_CASE("item366: time-limit tuning uses item 312 physical stackup model and fallback warning",
          "[length_match][item366]") {
    LmBoardBuilder bb;
    bb.x1 = 60.0;
    bb.y1 = 45.0;
    // Trunk on F.Cu (10 mm, w=0.20 mm).
    // Branch 1 on In1.Cu (20 mm stripline, w=0.20 mm) via through-hole via F.Cu..B.Cu at (15,15).
    //   Only the F.Cu -> In1.Cu gap (235 um) is traversed; unused In1.Cu..B.Cu stub adds 0 ps!
    // Branch 2 on F.Cu (20 mm microstrip, w=0.10 mm — narrow width for distinct microstrip er_eff).
    // Both branches have ~30 mm physical length, but Branch 1 (stripline + via) is slower in ps!
    bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "CLK_T"});
    bb.pads.push_back({"U2", "1", 35.0, 15.0, "In1.Cu", "CLK_T"});
    bb.pads.push_back({"U3", "1", 15.0, 35.0, "F.Cu", "CLK_T"});
    bb.segs.push_back({5.0, 15.0, 15.0, 15.0, 0.20, "F.Cu", "CLK_T"});
    bb.vias.push_back({15.0, 15.0, 0.45, 0.20, "F.Cu", "B.Cu", "CLK_T"});
    bb.segs.push_back({15.0, 15.0, 35.0, 15.0, 0.20, "In1.Cu", "CLK_T"});
    bb.segs.push_back({15.0, 15.0, 15.0, 35.0, 0.10, "F.Cu", "CLK_T"});

    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    LengthMatchOptions opts;
    LengthMatchGroupSpec g;
    REQUIRE(parse_length_group_spec("clk_ps:CLK_T;driver=U1-1;receivers=U2-1,U3-1;max_diff=1.5ps", g));
    opts.groups.push_back(g);

    const LengthMatchResult res = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(res.ok);
    REQUIRE(res.all_matched);
    REQUIRE(res.modified);
    REQUIRE(res.groups.size() == 1);
    const auto& gr = res.groups[0];
    CHECK(gr.mode == LengthMatchMode::Time);
    CHECK(gr.achieved_spread_ps <= 1.5);
    REQUIRE(gr.members.size() == 2);

    const auto& m_strip = gr.members[0];
    const auto& m_micro = gr.members[1];
    CHECK(m_strip.receiver_pin == "U2-1");
    CHECK(m_strip.status == "untouched");
    CHECK(m_strip.chain.via_count == 1);
    CHECK(m_strip.chain.via_barrel_length_um == Approx(235.0).margin(1.0));

    CHECK(m_micro.receiver_pin == "U3-1");
    CHECK(m_micro.status == "matched");
    CHECK(m_micro.meander_count >= 1);
    // Microstrip branch must become physically longer than stripline branch to match delay in ps.
    CHECK(m_micro.achieved_length_um > m_strip.achieved_length_um + 1000.0);
    CHECK(std::abs(m_micro.achieved_delay_ps - m_strip.achieved_delay_ps) <= 1.5);

    const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
    const auto w_strip = independent_walk_driver_to_receiver(tuned, "U1-1", "U2-1");
    const auto w_micro = independent_walk_driver_to_receiver(tuned, "U1-1", "U3-1");
    REQUIRE(w_strip.reachable);
    REQUIRE(w_micro.reachable);
    CHECK(w_strip.length_um == Approx(m_strip.achieved_length_um).margin(1.0));
    CHECK(w_micro.length_um == Approx(m_micro.achieved_length_um).margin(1.0));
    CHECK(w_strip.delay_ps == Approx(m_strip.achieved_delay_ps).margin(0.05));
    CHECK(w_micro.delay_ps == Approx(m_micro.achieved_delay_ps).margin(0.05));
    CHECK(std::abs(w_strip.delay_ps - w_micro.delay_ps) <= 1.5);

    verify_native_with_core_verifier(tuned, 200.0, {"CLK_T"});

    // Missing stackup falls back to Item 312 FR4 rates with a single warning.
    LmBoardBuilder bb_ns = bb;
    bb_ns.include_stackup = false;
    const KiCadPcb pcb_ns = read_kicad_pcb(bb_ns.build());
    const LengthMatchResult res_ns = match_board_lengths(pcb_ns, nullptr, opts);
    REQUIRE(res_ns.ok);
    REQUIRE(res_ns.all_matched);
    bool has_fallback_warn = false;
    for (const auto& w : res_ns.warnings) {
        if (w.find("Missing, incomplete or mismatched stackup") != std::string::npos) has_fallback_warn = true;
    }
    CHECK(has_fallback_warn);
    const KiCadPcb tuned_ns = read_kicad_pcb(res_ns.tuned_pcb_text);
    const auto w_ns_strip = independent_walk_driver_to_receiver(tuned_ns, "U1-1", "U2-1");
    const auto w_ns_micro = independent_walk_driver_to_receiver(tuned_ns, "U1-1", "U3-1");
    CHECK(w_ns_strip.delay_ps == Approx(res_ns.groups[0].members[0].achieved_delay_ps).margin(0.05));
    CHECK(w_ns_micro.delay_ps == Approx(res_ns.groups[0].members[1].achieved_delay_ps).margin(0.05));
    CHECK(std::abs(w_ns_strip.delay_ps - w_ns_micro.delay_ps) <= 1.5);
}

TEST_CASE("item366: impossible group, zero-stub branch, copper loop, disconnected receiver, and parsers",
          "[length_match][item366]") {
    // 1. Short exclusive branch boxed by keepouts cannot reach 25 mm deficit -> clean shortfall.
    {
        LmBoardBuilder bb;
        bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "CLK_IMP"});
        bb.pads.push_back({"U2", "1", 40.0, 15.0, "F.Cu", "CLK_IMP"});
        bb.pads.push_back({"U3", "1", 15.0, 21.0, "F.Cu", "CLK_IMP"});
        bb.segs.push_back({5.0, 15.0, 15.0, 15.0, 0.20, "F.Cu", "CLK_IMP"});
        bb.segs.push_back({15.0, 15.0, 40.0, 15.0, 0.20, "F.Cu", "CLK_IMP"});  // 35 mm total
        bb.segs.push_back({15.0, 15.0, 15.0, 21.0, 0.20, "F.Cu", "CLK_IMP"});  // 16 mm total (needs +19 mm!)
        bb.keepouts.push_back({10.0, 16.0, 14.2, 22.0, "F.Cu"});
        bb.keepouts.push_back({15.8, 16.0, 20.0, 22.0, "F.Cu"});

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        LengthMatchOptions opts;
        LengthMatchGroupSpec g;
        REQUIRE(parse_length_group_spec("imp:CLK_IMP;driver=U1-1;receivers=U2-1,U3-1;max_diff=0.25mm", g));
        opts.groups.push_back(g);

        const auto res = match_board_lengths(pcb, nullptr, opts);
        REQUIRE(res.ok);
        CHECK_FALSE(res.all_matched);
        REQUIRE(res.groups.size() == 1);
        CHECK_FALSE(res.groups[0].all_matched);
        CHECK(res.groups[0].max_shortfall_um > 1000.0);
        const auto& m_short = res.groups[0].members[1];
        CHECK(m_short.status == "shortfall");
        CHECK(m_short.shortfall_um > 1000.0);

        const KiCadPcb tuned = read_kicad_pcb(res.tuned_pcb_text);
        CHECK(has_exact_segment(tuned, "CLK_IMP", "F.Cu", 15.0, 15.0, 40.0, 15.0));
        const auto w_long = independent_walk_driver_to_receiver(tuned, "U1-1", "U2-1");
        const auto w_short = independent_walk_driver_to_receiver(tuned, "U1-1", "U3-1");
        CHECK(w_long.length_um == Approx(35000.0).margin(1.0));
        CHECK(w_short.length_um == Approx(m_short.achieved_length_um).margin(1.0));
        verify_native_with_core_verifier(tuned, 200.0, {"CLK_IMP"});
    }

    // 2. Receiver sitting directly on shared trunk (no exclusive segments) -> clean shortfall, untouched board.
    {
        LmBoardBuilder bb;
        bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "FLY"});
        bb.pads.push_back({"U2", "1", 15.0, 15.0, "F.Cu", "FLY"});
        bb.pads.push_back({"U3", "1", 30.0, 15.0, "F.Cu", "FLY"});
        bb.segs.push_back({5.0, 15.0, 30.0, 15.0, 0.20, "F.Cu", "FLY"});

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        LengthMatchOptions opts;
        LengthMatchGroupSpec g;
        REQUIRE(parse_length_group_spec("fly:FLY;driver=U1-1;receivers=U2-1,U3-1;max_diff=0.25mm", g));
        opts.groups.push_back(g);

        const auto res = match_board_lengths(pcb, nullptr, opts);
        CHECK_FALSE(res.all_matched);
        CHECK_FALSE(res.modified);
        REQUIRE(res.groups.size() == 1);
        CHECK(res.groups[0].members[0].status == "shortfall");
        CHECK_THAT(res.groups[0].members[0].notes.front(), ContainsSubstring("no exclusive branch segments"));
    }

    // 3. Copper loop -> ambiguous path refused without corrupting copper.
    {
        LmBoardBuilder bb;
        bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "LOOP"});
        bb.pads.push_back({"U2", "1", 25.0, 15.0, "F.Cu", "LOOP"});
        bb.pads.push_back({"U3", "1", 15.0, 25.0, "F.Cu", "LOOP"});
        bb.segs.push_back({5.0, 15.0, 25.0, 15.0, 0.20, "F.Cu", "LOOP"});
        bb.segs.push_back({15.0, 15.0, 15.0, 25.0, 0.20, "F.Cu", "LOOP"});
        bb.segs.push_back({15.0, 25.0, 25.0, 25.0, 0.20, "F.Cu", "LOOP"});
        bb.segs.push_back({25.0, 25.0, 25.0, 15.0, 0.20, "F.Cu", "LOOP"});

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        LengthMatchOptions opts;
        LengthMatchGroupSpec g;
        REQUIRE(parse_length_group_spec("lp:LOOP;driver=U1-1;receivers=U2-1,U3-1;max_diff=0.25mm", g));
        opts.groups.push_back(g);

        const auto res = match_board_lengths(pcb, nullptr, opts);
        CHECK_FALSE(res.all_matched);
        CHECK_FALSE(res.modified);
        REQUIRE(res.groups.size() == 1);
        CHECK_THAT(res.groups[0].members[0].notes.front(), ContainsSubstring("copper loop"));
    }

    // 4. Disconnected receiver and explicit target shorter than longest branch.
    {
        LmBoardBuilder bb;
        bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "DISC"});
        bb.pads.push_back({"U2", "1", 25.0, 15.0, "F.Cu", "DISC"});
        bb.pads.push_back({"U3", "1", 15.0, 25.0, "F.Cu", "DISC"});
        bb.segs.push_back({5.0, 15.0, 25.0, 15.0, 0.20, "F.Cu", "DISC"});

        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        LengthMatchOptions opts;
        LengthMatchGroupSpec g;
        REQUIRE(parse_length_group_spec("disc:DISC;driver=U1-1;receivers=U2-1,U3-1;target=10mm;max_diff=0.25mm", g));
        opts.groups.push_back(g);

        const auto res = match_board_lengths(pcb, nullptr, opts);
        CHECK_FALSE(res.all_matched);
        CHECK_FALSE(res.modified);
        REQUIRE(res.groups.size() == 1);
        CHECK(res.groups[0].members[0].status == "shortfall");
        CHECK_THAT(res.groups[0].members[0].notes.front(), ContainsSubstring("cannot shorten"));
        CHECK(res.groups[0].members[1].status == "unrouted");
    }

    // 5. Spec & JSON parser validation for driver, receivers, max_diff_mm, max_diff_ps.
    {
        LengthMatchGroupSpec g;
        std::string err;
        CHECK_FALSE(parse_length_group_spec("bad:CLK;receivers=U2-1,U3-1", g, &err));
        CHECK_THAT(err, ContainsSubstring("without a driver"));
        CHECK_FALSE(parse_length_group_spec("bad:CLK;driver=U1-1;max_diff=-1mm", g, &err));

        std::vector<LengthMatchGroupSpec> jg;
        const std::string ok_json = R"({"groups": [{"name": "drv", "driver": "U1-1", "receivers": ["U2-1", "U3-1"], "max_diff_mm": 0.4, "max_diff_ps": 3.0}]})";
        REQUIRE(parse_length_groups_json(ok_json, jg, &err));
        REQUIRE(jg.size() == 1);
        CHECK(jg[0].driver_pin == "U1-1");
        CHECK(jg[0].receiver_pins == std::vector<std::string>{"U2-1", "U3-1"});
        CHECK(jg[0].max_diff_um == Approx(400.0));
        CHECK(jg[0].max_diff_ps == Approx(3.0));

        CHECK_FALSE(parse_length_groups_json(R"({"groups": [{"name": "bad", "receivers": ["U2-1"]}]})", jg, &err));
    }

    // 6. Diagnostics: missing driver, ambiguous driver/receiver, receiver == driver, arc + die_length/die_delay,
    //    partial stackup fallback, and hardware calibration override.
    {
        LmBoardBuilder bb;
        bb.partial_stackup = true;
        bb.pads.push_back({"U1", "1", 5.0, 15.0, "F.Cu", "NET_D", 0.30, 0.30, 0.0, 1.0, std::nullopt});
        bb.pads.push_back({"U1", "2", 5.0, 20.0, "F.Cu", "NET_D"});  // makes bare "U1" ambiguous on NET_D
        bb.pads.push_back({"U2", "1", 25.0, 15.0, "F.Cu", "NET_D", 0.30, 0.30, 0.0, std::nullopt, 5.0});
        bb.pads.push_back({"U3", "1", 15.0, 29.0, "F.Cu", "NET_D"});
        bb.segs.push_back({5.0, 15.0, 15.0, 15.0, 0.20, "F.Cu", "NET_D"});
        bb.segs.push_back({15.0, 15.0, 25.0, 15.0, 0.20, "F.Cu", "NET_D"});
        bb.segs.push_back({15.0, 15.0, 15.0, 29.0, 0.20, "F.Cu", "NET_D"});
        std::string pcb_txt = bb.build();
        // Add a small routed arc stub on NET_D to exercise ArcChord graph pathing.
        pcb_txt.insert(pcb_txt.rfind(')'),
                       "\t(arc (start 5 15) (mid 5 17.5) (end 5 20) (width 0.2) (layer \"F.Cu\") (net 2))\n");
        const KiCadPcb pcb = read_kicad_pcb(pcb_txt);

        // Missing driver on board
        LengthMatchOptions o1;
        LengthMatchGroupSpec g1;
        REQUIRE(parse_length_group_spec("miss_drv:driver=U9-1;max_diff=0.25mm", g1));
        o1.groups.push_back(g1);
        CHECK_FALSE(match_board_lengths(pcb, nullptr, o1).all_matched);

        // Ambiguous bare driver ref "U1"
        LengthMatchOptions o2;
        LengthMatchGroupSpec g2;
        REQUIRE(parse_length_group_spec("amb_drv:NET_D;driver=U1;receivers=U2-1,U3-1;max_diff=0.25mm", g2));
        o2.groups.push_back(g2);
        CHECK_FALSE(match_board_lengths(pcb, nullptr, o2).all_matched);

        // Missing receiver, ambiguous receiver, and receiver == driver
        LengthMatchOptions o3;
        LengthMatchGroupSpec g3;
        REQUIRE(parse_length_group_spec("bad_rx:NET_D;driver=U1-1;receivers=U9-1,U1,U1-1;max_diff=0.25mm", g3));
        o3.groups.push_back(g3);
        const auto r3 = match_board_lengths(pcb, nullptr, o3);
        CHECK_FALSE(r3.all_matched);
        REQUIRE(r3.groups.size() == 1);
        CHECK(r3.groups[0].members.size() == 3);

        // Time mode with partial stackup + explicit calibration + die_length/die_delay on U1-1/U2-1
        LengthMatchOptions o4;
        LengthMatchGroupSpec g4;
        REQUIRE(parse_length_group_spec("cal_ps:NET_D;driver=U1-1;receivers=U2-1,U3-1;max_diff=2.0ps", g4));
        o4.groups.push_back(g4);
        PairDelayCalibration cal;
        cal.source = "vna";
        cal.layers = {{"F.Cu", 6.5, 0.5, "vna"}};
        o4.calibration = cal;
        const auto r4 = match_board_lengths(pcb, nullptr, o4);
        REQUIRE(r4.ok);
        CHECK(r4.all_matched);
        CHECK(r4.groups[0].members[0].chain.die_delay_source == "mixed");
    }
}

namespace {
LmBoardBuilder lm_line(const std::string& net = "DATA") {
    LmBoardBuilder b;
    b.pads = {{"U1", "1", 5, 15, "F.Cu", net}, {"U2", "1", 25, 15, "F.Cu", net}};
    b.segs = {{5, 15, 25, 15, 0.2, "F.Cu", net}};
    return b;
}

LengthMatchOptions lm_options(std::string_view spec = "bus:DATA;target=24mm;tol=0.1mm") {
    LengthMatchOptions opts;
    REQUIRE(parse_length_group_spec(spec, opts.groups.emplace_back()));
    return opts;
}

LmBoardBuilder lm_pair() {
    auto b = lm_line("BUS_P");
    b.pads.push_back({"U1", "2", 5, 15.5, "F.Cu", "BUS_N"});
    b.pads.push_back({"U2", "2", 25, 15.5, "F.Cu", "BUS_N"});
    b.segs.push_back({5, 15.5, 25, 15.5, 0.2, "F.Cu", "BUS_N"});
    return b;
}
}  // namespace

TEST_CASE("Length group JSON checks the depth of each container", "[length_match]") {
    std::vector<LengthMatchGroupSpec> groups;
    std::string error;
    auto nested = [](int n) {
        return R"({"groups":[{"nets":["A"]}],"extra":)" + std::string(n, '[') + "0" + std::string(n, ']') + "}";
    };
    CHECK(parse_length_groups_json(nested(511), groups, &error));
    CHECK_FALSE(parse_length_groups_json(nested(512), groups, &error));
    CHECK_THAT(error, ContainsSubstring("512"));
    CHECK_FALSE(parse_length_groups_json(std::string(100000, '['), groups));
}

TEST_CASE("Length group Unicode escapes preserve the literal net name", "[length_match]") {
    std::vector<LengthMatchGroupSpec> groups;
    REQUIRE(parse_length_groups_json(R"([{"nets":["\u00e9\u20ac\ud83d\ude80"]}])", groups));
    CHECK(groups.at(0).net_patterns.at(0) == "\xc3\xa9\xe2\x82\xac\xf0\x9f\x9a\x80");
    for (const auto* bad : {R"(\ud800)", R"(\ud800\u0001)", R"(\udc00)", R"(\q)", "\n"}) {
        std::string err;
        CHECK_FALSE(parse_length_groups_json(std::string(R"([{"nets":[")") + bad + R"("]}])", groups, &err));
        CHECK_FALSE(err.empty());
    }
}

TEST_CASE("An invalid length group cannot enable automatic discovery", "[length_match]") {
    std::vector<LengthMatchGroupSpec> groups;
    std::string error;
    for (const auto* bad : {R"({"groups":[]})", R"([{}])", R"([{"net":["A"]}])", R"([{"nets":"A"}])",
                            R"([{"nets":["A"]},{"patterns":[1]}])", R"([{"diff_pairs":["  "]}])",
                            R"([{"nets":["A"],"tolerance_mm":-1}])", R"([{"nets":["A"],"target_ps":"1"}])",
                            R"([{"nets":["A"],"include_diff_pairs":1}])", R"([{"name":12,"nets":["A"]}])",
                            R"([{"nets":["A"],"nets":["B"]}])", R"([{"nets":["A"],"tol":1}])",
                            R"([{"nets":["A"],"target_mm":01}])", R"([{"nets":["A"],"target_mm":1.}])"}) {
        CAPTURE(bad);
        CHECK_FALSE(parse_length_groups_json(bad, groups, &error));
        CHECK(groups.empty());
    }
}

TEST_CASE("DDR discovery needs memory context for data and commands", "[length_match]") {
    LmBoardBuilder b;
    SECTION("QSPI data") { b.extra_nets = {"DQ0", "DQ1", "DQS0_P", "DQS0_N"}; }
    SECTION("Commands") { b.extra_nets = {"/CS", "/WE", "/ACT", "/RAS", "/CAS", "/CMD1", "/CKE", "/ODT"}; }
    SECTION("An integer suffix cannot wrap to lane zero") {
        b.extra_nets = {"DDR3_DQ0", "DDR3_DQ4294967297", "DDR3_DQS2147483648_P"};
    }
    CHECK(discover_auto_ddr_groups(read_kicad_pcb(b.build())).empty());
}

TEST_CASE("A DDR termination rail cannot extend the signal path", "[length_match]") {
    for (const auto* rail : {"DDR3_VTT", "VTT_DDR", "LPDDR_VPP"}) {
        auto b = lm_line();
        b.pads[1].ref = "R1";
        b.pads.push_back({"R1", "2", 26, 15, "F.Cu", rail});
        const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, lm_options());
        CHECK(result.groups.at(0).members.at(0).initial_length_um == Approx(20000));
        CHECK(result.groups.at(0).members.at(0).chain.series_components.empty());
    }
}

TEST_CASE("A shunt across the pair does not join the leg paths", "[length_match]") {
    auto b = lm_pair();
    b.pads[1].ref = b.pads[3].ref = "R7";
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, lm_options("pair:BUS_*"));
    REQUIRE(result.all_matched);
    const auto& pair = result.groups.at(0).members.at(0);
    CHECK(pair.leg_p->net_names == std::vector<std::string>{"BUS_P"});
    CHECK(pair.leg_n->net_names == std::vector<std::string>{"BUS_N"});
    CHECK(pair.initial_length_um == Approx(20000));
    CHECK(result.protected_nets.empty());
}

TEST_CASE("Only the connected pad path contributes to a length target", "[length_match]") {
    auto b = lm_line();
    b.segs.push_back({15, 15, 15, 28, 0.2, "F.Cu", "DATA"});
    b.segs.push_back({30, 30, 55, 30, 0.2, "F.Cu", "DATA"});
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, lm_options());
    const auto& m = result.groups.at(0).members.at(0);
    CHECK(m.initial_length_um == Approx(20000));
    CHECK_FALSE(result.modified);
    CHECK_FALSE(result.all_matched);
}

TEST_CASE("An incomplete path cannot set a target or pass as matched", "[length_match]") {
    for (bool pair : {false, true}) {
        auto b = pair ? lm_pair() : lm_line();
        b.segs.back().x1 = 24;
        const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, lm_options("g:*"));
        REQUIRE_FALSE(result.all_matched);
        CHECK_FALSE(result.modified);
        CHECK(result.groups.at(0).target_length_um == 0);
        CHECK(result.groups.at(0).members.back().status == "unrouted");
    }
}

TEST_CASE("Overlapping groups measure the result of the first edit", "[length_match]") {
    auto opts = lm_options();
    REQUIRE(parse_length_group_spec("again:DATA;target=24mm;tol=0.1mm", opts.groups.emplace_back()));
    const auto result = match_board_lengths(read_kicad_pcb(lm_line().build()), nullptr, opts);
    REQUIRE(result.all_matched);
    REQUIRE(result.groups.size() == 2);
    CHECK(result.groups[1].members.at(0).initial_length_um ==
          Approx(result.groups[0].members.at(0).achieved_length_um).margin(0.1));
    CHECK(result.groups[1].total_meanders == 0);
    CHECK(result.groups[1].members.at(0).status == "protected");
}

TEST_CASE("A later group cannot move a path beyond the first target", "[length_match]") {
    auto b = lm_line();
    b.segs = {{5, 15, 15, 15, 0.2, "F.Cu", "DATA"}, {15, 15, 25, 15, 0.2, "F.Cu", "DATA"}};
    auto opts = lm_options("first:DATA;target=22mm;tol=0.1mm");
    REQUIRE(parse_length_group_spec("second:DATA;target=24mm;tol=0.1mm", opts.groups.emplace_back()));
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, opts);
    REQUIRE(result.groups.at(0).all_matched);
    CHECK_FALSE(result.all_matched);
    CHECK(result.groups.at(1).total_meanders == 0);
    CHECK(result.groups.at(1).members.at(0).achieved_length_um == Approx(22000).margin(100));
    verify_native_with_core_verifier(read_kicad_pcb(result.tuned_pcb_text), 200, {"DATA"});
}

TEST_CASE("Length and delay targets must use the selected units", "[length_match]") {
    const auto pcb = read_kicad_pcb(lm_line().build());
    for (const auto* spec : {"g:DATA;tol=1ps", "g:DATA;target=90ps", "g:DATA;max_diff=3ps"}) {
        const auto result = match_board_lengths(pcb, nullptr, lm_options(spec));
        CHECK_FALSE(result.ok);
        CHECK_FALSE(result.modified);
    }
    auto opts = lm_options();
    opts.mode = LengthMatchMode::Time;
    CHECK_FALSE(match_board_lengths(pcb, nullptr, opts).ok);
}

TEST_CASE("An over-target path reports its absolute error without an edit", "[length_match]") {
    const auto result = match_board_lengths(read_kicad_pcb(lm_line().build()), nullptr, lm_options("g:DATA;target=15mm"));
    CHECK_FALSE(result.all_matched);
    CHECK_FALSE(result.modified);
    CHECK(result.groups.at(0).max_shortfall_um == Approx(5000));
}

TEST_CASE("Only a real lock protects a net", "[length_match]") {
    const auto pcb = read_kicad_pcb(lm_line().build());
    auto opts = lm_options();
    opts.lock_tuned_segments = false;
    const auto tuned = match_board_lengths(pcb, nullptr, opts);
    REQUIRE(tuned.modified);
    CHECK(tuned.protected_nets.empty());
    CHECK(read_protected_nets_from_pcb(read_kicad_pcb(tuned.tuned_pcb_text)).empty());
    const auto same = match_board_lengths(pcb, nullptr, lm_options("ref:DATA"));
    CHECK(same.groups.at(0).members.at(0).protected_nets.empty());
    CHECK(same.groups.at(0).protected_nets.empty());
    CHECK(same.protected_nets.empty());
}

TEST_CASE("A trombone preserves existing pad and via junctions", "[length_match]") {
    auto b = lm_line();
    SECTION("A pad touches the interior") { b.pads.push_back({"U3", "1", 15, 15, "F.Cu", "DATA"}); }
    SECTION("A via touches the interior") { b.vias.push_back({15, 15, 0.5, 0.2, "F.Cu", "B.Cu", "DATA"}); }
    SECTION("An offset via touches the track edge") { b.vias.push_back({15, 15.3, 0.5, 0.2, "F.Cu", "B.Cu", "DATA"}); }
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, lm_options());
    CHECK_FALSE(result.modified);
    CHECK_FALSE(result.all_matched);
    verify_native_with_core_verifier(read_kicad_pcb(result.tuned_pcb_text), 200, {"DATA"});
}

TEST_CASE("Length matcher cleanup checks the full replacement chord", "[length_match]") {
    auto b = lm_line();
    b.segs = {{5, 15, 15, 15.06, 0.2, "F.Cu", "DATA"}, {15, 15.06, 25, 15, 0.2, "F.Cu", "DATA"}};
    REQUIRE(cleanup_native_length_matched(read_kicad_pcb(b.build())).modified);
    SECTION("A pad at the join") { b.pads.push_back({"U3", "1", 15, 15.06, "F.Cu", "DATA"}); }
    SECTION("A via at the join") { b.vias.push_back({15, 15.06, 0.5, 0.2, "F.Cu", "B.Cu", "DATA"}); }
    SECTION("A track inside the new clearance") { b.segs.push_back({14, 14.62, 16, 14.62, 0.2, "F.Cu", "AUX"}); }
    SECTION("A local zone floor") {
        b.foreign_zones.push_back({14, 13, 16, 14.42, "F.Cu", "AUX", true});
        auto pcb = read_kicad_pcb(b.build());
        REQUIRE(cleanup_native_length_matched(pcb).modified);
        pcb.zones.at(0).clearance_um = 500;
        CHECK_FALSE(cleanup_native_length_matched(pcb).modified);
        return;
    }
    SECTION("An oval hole on all copper layers") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb(
        (footprint "Hole" (layer "F.Cu") (at 15 13.66) (property "Reference" "H1")
          (pad "" np_thru_hole oval (at 0 0) (size 0.6 2) (drill oval 0.6 2) (layers "B.Cu"))))pcb");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(text)).modified);
        return;
    }
    SECTION("Custom copper outside the anchor") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb(
        (footprint "Custom" (layer "F.Cu") (at 15 12) (property "Reference" "J1")
          (pad "1" smd custom (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "GND")
            (options (clearance outline) (anchor rect))
            (primitives (gr_line (start 0 0) (end 0 2.62) (width 0.2))))))pcb");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(text)).modified);
        return;
    }
    SECTION("An unknown custom pad primitive prevents a merge") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb(
        (footprint "Custom" (layer "F.Cu") (at 15 10) (property "Reference" "J1")
          (pad "1" smd custom (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "GND")
            (primitives (unknown (start 0 0) (end 0 5))))))pcb");
        const auto result = cleanup_native_length_matched(read_kicad_pcb(text));
        CHECK_FALSE(result.modified);
        CHECK_FALSE(result.notes.empty());
        return;
    }
    SECTION("The custom edge floor applies to the replacement") {
        KiCadDesignRules rules;
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "edge" (constraint edge_clearance (min 5mm))))");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(b.build()), &rules).modified);
        return;
    }
    SECTION("The circular cutout reaches the clearance") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb((gr_circle (center 15 4.36) (end 25 4.36)
                    (stroke (width 0.1)) (layer "Edge.Cuts")))pcb");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(text)).modified);
        return;
    }
    SECTION("The arc of the edge reaches the clearance") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb((gr_arc (start 5 4.36) (mid 15 14.36) (end 25 4.36)
                    (stroke (width 0.1)) (layer "Edge.Cuts")))pcb");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(text)).modified);
        return;
    }
    SECTION("The copper arc reaches the clearance") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb((arc (start 5 4.6) (mid 15 14.6) (end 25 4.6)
                    (width 0.2) (layer "F.Cu") (net 1)))pcb");
        CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(text)).modified);
        return;
    }
    CHECK_FALSE(cleanup_native_length_matched(read_kicad_pcb(b.build())).modified);
}

TEST_CASE("Length matcher clearance uses both objects and all applicable class floors", "[length_match]") {
    auto b = lm_line();
    b.segs.push_back({5, 15.8, 25, 15.8, 0.2, "F.Cu", "AUX"});
    const auto pcb = read_kicad_pcb(b.build());
    REQUIRE(match_board_lengths(pcb, nullptr, lm_options()).all_matched);
    KiCadDesignRules rules;
    SECTION("A track restriction cannot pass as a clearance rule") {
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "track" (constraint disallow track)))");
    }
    SECTION("The lower priority class has the larger floor") {
        KiCadNetClass small, large;
        small.name = "small";
        small.clearance_um = 200;
        large.name = "large";
        large.priority = 10;
        large.clearance_um = 900;
        rules.net_classes = {small, large};
        rules.netclass_assignments.push_back({"DATA", {"small", "large"}});
    }
    SECTION("The rule applies to this layer and these two nets") {
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "gap" (layer "B.Cu")
            (condition "A.NetName == 'DATA' && B.NetName == 'AUX'") (constraint clearance (min 1mm))))");
        REQUIRE(match_board_lengths(pcb, &rules, lm_options()).all_matched);
        rules.custom_rules.at(0).layer_filter = "F.Cu";
    }
    SECTION("An unsupported condition prevents unsafe edits") {
        rules.custom_rules = parse_kicad_dru_rules(R"rule((rule "unsupported"
            (condition "A.unknownPredicate()") (constraint clearance (min 1mm))))rule");
    }
    const auto result = match_board_lengths(pcb, &rules, lm_options());
    CHECK_FALSE(result.modified);
    CHECK_FALSE(result.all_matched);
}

TEST_CASE("Length matcher checks the mate floor and the pair budgets before commit", "[length_match]") {
    auto b = lm_pair();
    auto opts = lm_options("pair:BUS_*;target=24mm;tol=0.1mm");
    REQUIRE(match_board_lengths(read_kicad_pcb(b.build()), nullptr, opts).all_matched);
    KiCadDesignRules rules;
    DiffPairIntent pair;
    pair.name = "BUS";
    pair.net_p = "BUS_P";
    pair.net_n = "BUS_N";
    SECTION("A minimum gap in a custom rule protects both legs") {
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "minimum" (constraint diff_pair_gap (min 0.5mm))))");
    }
    SECTION("A custom skew rule prevents a one-sided edit") {
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "skew" (constraint skew (max 0.1mm))))");
        b.segs.back().locked = true;
    }
    SECTION("The negative leg has a larger floor") {
        KiCadNetClass nc;
        nc.name = "negative";
        nc.clearance_um = 500;
        rules.net_classes.push_back(nc);
        rules.netclass_patterns.push_back({"BUS_N", "negative"});
    }
    SECTION("A layer budget tightens an explicit limit") {
        pair.budgets.uncoupled_length_limit_um = 50000;
        auto& layer = rules.layer_constraints.emplace_back();
        layer.layer_pattern = "F.Cu";
        layer.net_pattern = "BUS_*";
        layer.max_uncoupled_length_um = 1000;
    }
    SECTION("A hard maximum gap excludes an outward excursion") { pair.max_gap_um = 320; }
    SECTION("A rule limits the uncoupled length") {
        rules.custom_rules = parse_kicad_dru_rules(R"((rule "pair" (constraint diff_pair_uncoupled (max 1mm))))");
    }
    SECTION("A locked leg prevents a legal residual skew") {
        pair.budgets.skew_limit_um = 100;
        b.segs.back().locked = true;
    }
    b.props.push_back(encode_pair_intent_property(pair));
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), &rules, opts);
    CHECK_FALSE(result.all_matched);
    CHECK_FALSE(result.modified);
    CHECK(result.edits.empty());
    CHECK(result.groups.at(0).members.at(0).status == "shortfall");
}

TEST_CASE("The final pair verdict checks skew even when the mean is within tolerance", "[length_match]") {
    auto b = lm_pair();
    b.segs.back().locked = true;
    b.segs.back().x1 = b.pads.back().x = 24.6;
    auto opts = lm_options("pair:BUS_*;target=20mm;tol=0.25mm");
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), nullptr, opts);
    CHECK_FALSE(result.all_matched);
    CHECK(result.groups.at(0).max_shortfall_um == Approx(400));
}

TEST_CASE("Near equal runs use the longest segment first", "[length_match]") {
    auto b = lm_line();
    b.pads[1].x = 35.00225;
    b.segs = {{5, 15, 15, 15, 0.2, "F.Cu", "DATA"}, {15, 15, 25.00075, 15, 0.2, "F.Cu", "DATA"},
              {25.00075, 15, 35.00225, 15, 0.2, "F.Cu", "DATA"}};
    const auto pcb = read_kicad_pcb(b.build());
    const auto result = match_board_lengths(pcb, nullptr, lm_options("g:DATA;target=32mm"));
    REQUIRE(result.modified);
    CHECK(result.edits.remove_top_level_indices.at(0) == pcb.segments.back().top_level_index);
}

TEST_CASE("A permitted pair edit keeps its locks and stays within the gap limit", "[length_match]") {
    auto b = lm_pair();
    DiffPairIntent pair;
    pair.name = "BUS";
    pair.net_p = "BUS_P";
    pair.net_n = "BUS_N";
    SECTION("Maximum gap") { pair.max_gap_um = 5000; }
    SECTION("Delay skew") { pair.budgets.skew_limit_ps = 1; }
    KiCadDesignRules rules;
    SECTION("Both limits") {
        pair.max_gap_um = 5000;
        pair.budgets.skew_limit_ps = 1;
    }
    SECTION("Other pairs and layers do not limit this pair") {
        rules.custom_rules = parse_kicad_dru_rules(R"rule(
            (rule "other net" (condition "A.NetName == 'OTHER*'") (constraint diff_pair_uncoupled (max 0.1mm)))
            (rule "other pair" (condition "A.inDiffPair('OTHER')") (constraint diff_pair_uncoupled (max 0.1mm)))
            (rule "other layer" (layer "B.Cu") (constraint diff_pair_uncoupled (max 0.1mm))))rule");
        REQUIRE(rules.custom_rules.size() == 3);
    }
    b.props.push_back(encode_pair_intent_property(pair));
    const auto result = match_board_lengths(read_kicad_pcb(b.build()), &rules,
                                            lm_options("pair:BUS_*;target=21mm;tol=0.1mm"));
    INFO(format_length_match_report_json(result));
    REQUIRE(result.all_matched);
    REQUIRE(result.modified);
    CHECK(result.protected_nets == std::vector<std::string>{"BUS_N", "BUS_P"});
    verify_native_with_core_verifier(read_kicad_pcb(result.tuned_pcb_text), 200, {"BUS_N", "BUS_P"});
}

namespace {
std::string adjacent_patterns() {
    LmBoardBuilder bb;
    for (int i = 0; i < 3; ++i) {
        const std::string net = "LANE" + std::to_string(i);
        const double y = 8.0 + 5 * i;
        const double x = i == 2 ? 19.0 : 17.0;
        bb.pads.push_back({"U1", std::to_string(i + 1), 5.0, y, "F.Cu", net});
        bb.pads.push_back({"U2", std::to_string(i + 1), x, y, "F.Cu", net});
        bb.segs.push_back({5.0, y, x, y, 0.2, "F.Cu", net, i == 2});
    }
    LengthMatchOptions options;
    options.groups.emplace_back();
    REQUIRE(parse_length_group_spec("bus:LANE*;tol=0.1mm", options.groups.back()));
    const auto result = match_board_lengths(read_kicad_pcb(bb.build()), nullptr, options);
    REQUIRE(result.ok);
    REQUIRE(result.all_matched);
    REQUIRE(result.groups.front().total_meanders == 2);
    return result.tuned_pcb_text;
}

const KiCadSegment& member_track(const KiCadPcb& pcb, const std::string& id) {
    const auto it = std::find_if(pcb.segments.begin(), pcb.segments.end(), [&](const auto& s) { return s.uuid == id; });
    REQUIRE(it != pcb.segments.end());
    return *it;
}
}  // namespace

TEST_CASE("A reloaded pattern changes only its own extent and Undo restores the board", "[length_match][item600]") {
    TempDir files;
    const auto bytes = adjacent_patterns();
    REQUIRE(bytes == adjacent_patterns());
    GuiDocument doc;
    doc.open(files.write("bus.kicad_pcb", bytes));
    const auto before = read_kicad_pcb(doc.snapshot().design->board);
    const auto patterns = read_length_patterns(before);
    REQUIRE(patterns.size() == 2);
    const auto& first = patterns.front();
    REQUIRE(first.member_uuids.size() > 4);
    CHECK(first.target_um == Approx(14000).margin(0.2));
    CHECK(first.tolerance_um == Approx(100));
    CHECK(norm(first.base_start_um - first.base_end_um) == Approx(12000));
    CHECK(first.bumps == 1);
    LengthPatternEdit edit;
    edit.end_um = first.end_um - 100;
    const auto command = preview_length_pattern(doc.snapshot(), first.id, edit);
    doc.stage(command);
    REQUIRE(doc.preview());
    const auto preview = doc.preview()->board;
    CHECK(doc.snapshot().design->board == bytes);
    doc.cancel();
    doc.stage(preview_length_pattern(doc.snapshot(), first.id, edit));
    CHECK(doc.preview()->board == preview);
    doc.accept();
    doc.save();
    GuiDocument reloaded;
    reloaded.open(doc.path());
    const auto after = read_kicad_pcb(reloaded.snapshot().design->board);
    const auto saved = read_length_patterns(after);
    REQUIRE(saved.size() == 2);
    CHECK(saved[0].member_uuids == first.member_uuids);
    CHECK(saved[0].end_um == Approx(*edit.end_um));
    CHECK(saved[0].begin_um == Approx(first.begin_um));
    CHECK(saved[0].amplitude_um == Approx(first.amplitude_um));
    CHECK(saved[0].target_um == first.target_um);
    CHECK(saved[1].member_uuids == patterns[1].member_uuids);
    CHECK(after.segments.size() == before.segments.size());
    double measured = 0;
    for (const auto& old : before.segments) {
        const auto& s = member_track(after, old.uuid);
        CHECK(s.locked == old.locked);
        if (s.net_name != first.net_name) {
            CHECK(preview.substr(s.byte_start, s.byte_end - s.byte_start) ==
                  bytes.substr(old.byte_start, old.byte_end - old.byte_start));
        } else {
            measured += std::hypot(s.end_um.x - s.start_um.x, s.end_um.y - s.start_um.y);
        }
    }
    CHECK(measured == Approx(14000).margin(100));
    verify_native_with_core_verifier(after, 200.0, {"LANE0", "LANE1", "LANE2"});

    LengthPatternEdit height;
    height.amplitude_um = first.amplitude_um + 25;
    reloaded.stage(preview_length_pattern(reloaded.snapshot(), first.id, height));
    reloaded.accept();
    const auto raised = read_kicad_pcb(reloaded.snapshot().design->board);
    CHECK(read_length_patterns(raised).front().amplitude_um == Approx(*height.amplitude_um));
    double length = 0;
    for (const auto* track : raised.segments_on_net(first.net_name)) length += track->length_um();
    CHECK(length == Approx(measured + 50).margin(0.2));
    CHECK(length == Approx(14000).margin(100));
    verify_native_with_core_verifier(raised, 200.0, {"LANE0", "LANE1", "LANE2"});
    reloaded.undo();
    CHECK(reloaded.snapshot().design->board == preview);
    doc.undo();
    CHECK(doc.snapshot().design->board == bytes);
    CHECK_THROWS_WITH(doc.stage(command), ContainsSubstring("old revision"));
    doc.redo();
    CHECK(doc.snapshot().design->board == preview);
}

TEST_CASE("A stale or ambiguous length pattern cannot overwrite a manual edit", "[length_match][item600]") {
    TempDir files;
    auto bytes = adjacent_patterns();
    const auto pcb = read_kicad_pcb(bytes);
    const auto pattern = read_length_patterns(pcb).at(0);
    const auto& member = member_track(pcb, pattern.member_uuids.at(1));
    const auto& item = pcb.root.items.at(member.top_level_index);
    const auto groups = pcb.root.find_all("group");
    REQUIRE(groups.size() == 2);
    const auto& group = *groups.front();
    std::string reason;
    SECTION("one nanometer change") {
        const auto& atom = item.find("end")->items.at(1);
        bytes.replace(atom.byte_start, atom.byte_end - atom.byte_start,
                      std::to_string((member.end_um.x + 0.001) / 1000));
        reason = "External edit";
    }
    SECTION("changed lock") {
        const auto* lock = item.find("locked");
        REQUIRE(lock);
        bytes.erase(lock->byte_start, lock->byte_end - lock->byte_start);
        reason = "External edit";
    }
    SECTION("missing track") {
        bytes.erase(member.byte_start, member.byte_end - member.byte_start);
        reason = "Missing length pattern member";
    }
    SECTION("duplicate track") {
        bytes.insert(member.byte_end, bytes.substr(member.byte_start, member.byte_end - member.byte_start));
        reason = "Duplicate track";
    }
    SECTION("duplicate ownership") {
        bytes.insert(group.byte_end, bytes.substr(group.byte_start, group.byte_end - group.byte_start));
        reason = "Duplicate length pattern";
    }
    SECTION("another generator claims the track") {
        bytes.insert(bytes.rfind(')'), "(generated (members \"" + member.uuid + "\"))");
        reason = "Another group";
    }
    SECTION("group lock") {
        bytes.insert(group.byte_end - 1, " (locked yes)");
        reason = "locked length pattern";
    }
    SECTION("new owner of a member") {
        const auto& id = group.find("members")->items.at(1);
        bytes.replace(id.byte_start, id.byte_end - id.byte_start, "\"other\"");
        reason = "Unexpected length pattern member";
    }
    SECTION("damaged group name") {
        bytes[group.items.at(1).byte_end - 2] = 'x';
        reason = "Damaged length pattern";
    }
    GuiDocument doc;
    doc.open(files.write("changed.kicad_pcb", bytes));
    LengthPatternEdit edit;
    edit.end_um = pattern.end_um - 100;
    CHECK_THROWS_WITH(preview_length_pattern(doc.snapshot(), pattern.id, edit), ContainsSubstring(reason));
    CHECK(doc.snapshot().design->board == bytes);
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE("Length pattern previews enforce clearance, extent and target limits", "[length_match][item600]") {
    TempDir files;
    auto bytes = adjacent_patterns();
    const auto pcb = read_kicad_pcb(bytes);
    const auto pattern = read_length_patterns(pcb).front();
    LengthPatternEdit edit;
    std::string reason;
    SECTION("amplitude limit") {
        edit.amplitude_um = pattern.max_amplitude_um + 1;
        reason = "limits";
    }
    SECTION("length limit") {
        edit.amplitude_um = pattern.amplitude_um + 100;
        reason = "tolerance";
    }
    SECTION("lead margin") {
        edit.begin_um = 0;
        reason = "limits";
    }
    SECTION("turns cannot fit") {
        edit.end_um = pattern.begin_um + 100;
        reason = "too short";
    }
    SECTION("a new obstacle blocks the requested position") {
        edit.begin_um = pattern.begin_um + 3000;
        edit.end_um = pattern.end_um + 3000;
        KiCadSegment obstacle;
        obstacle.net_name = "GND";
        obstacle.layer = pattern.layer;
        obstacle.width_um = 200;
        obstacle.start_um = {14000, pattern.base_start_um.y + 900};
        obstacle.end_um = {14000, pattern.base_start_um.y + 1800};
        KiCadEditSet edits;
        edits.add_segments.push_back(obstacle);
        bytes = pcb.write_with_edits(edits);
        reason = "clearance";
    }
    GuiDocument doc;
    doc.open(files.write("limits.kicad_pcb", bytes));
    CHECK_THROWS_WITH(preview_length_pattern(doc.snapshot(), pattern.id, edit), ContainsSubstring(reason));
    CHECK_THROWS_WITH(preview_length_pattern(doc.snapshot(), "unknown", edit), ContainsSubstring("unsupported"));
    CHECK_FALSE(doc.preview());
}

TEST_CASE("A board editor can sort group members and remove board properties", "[length_match][item600]") {
    const auto pcb = read_kicad_pcb(adjacent_patterns());
    const auto before = read_length_patterns(pcb);
    REQUIRE(before.size() == 2);
    KiCadEditSet edits;
    for (const auto& p : pcb.properties) edits.remove_top_level_indices.push_back(p.top_level_index);
    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        const auto& group = pcb.root.items[i];
        if (group.head() != "group") continue;
        const auto* members = group.find("members");
        REQUIRE(members);
        std::string sorted = "(members";
        auto ids = before.at(edits.replace_top_level_raw.size()).member_uuids;
        std::sort(ids.begin(), ids.end());
        for (const auto& id : ids) sorted += " " + quote_kicad_string(id);
        auto raw = pcb.raw_text.substr(group.byte_start, group.byte_end - group.byte_start);
        raw.replace(members->byte_start - group.byte_start, members->byte_end - members->byte_start, sorted + ")");
        edits.replace_top_level_raw.emplace_back(i, raw);
    }
    const std::string other = "(generated (type \"other\") (members \"seg-2\"))";
    edits.append_raw_elements.push_back(other);
    TempDir files;
    GuiDocument doc;
    doc.open(files.write("sorted.kicad_pcb", pcb.write_with_edits(edits)));
    LengthPatternEdit move;
    move.begin_um = before[1].begin_um + 100;
    doc.stage(preview_length_pattern(doc.snapshot(), before[1].id, move));
    CHECK(doc.preview()->board.find(other) != std::string::npos);
    const auto after = read_length_patterns(read_kicad_pcb(doc.preview()->board));
    REQUIRE(after.size() == 2);
    CHECK(after[1].member_uuids == before[1].member_uuids);
    CHECK(after[1].begin_um == Approx(*move.begin_um));
    CHECK(after[0].begin_um == before[0].begin_um);
}

TEST_CASE("Time limits stay with a run after an edit and a package change", "[length_match][item740]") {
    auto board = lm_line();
    board.pads.front().die_delay_ps = 0;
    board.pads.back().die_length_mm = 1;
    auto options = lm_options("bus:DATA;target=150ps;tol=1ps");
    options.mode = LengthMatchMode::Time;
    SECTION("Use the net endpoints") {}
    SECTION("Use the driver and receiver") {
        options.groups.front().driver_pin = "U1-1";
        options.groups.front().receiver_pins = {"U2-1"};
    }
    const auto tuned = match_board_lengths(read_kicad_pcb(board.build()), nullptr, options);
    INFO(format_length_match_report_json(tuned));
    REQUIRE(tuned.all_matched);
    TempDir files;
    GuiDocument doc;
    doc.open(files.write("timed.kicad_pcb", tuned.tuned_pcb_text));
    auto read = [](const std::string& text) {
        return read_length_patterns(read_kicad_pcb(text)).at(0);
    };
    const auto pattern = read(doc.snapshot().design->board);
    REQUIRE(pattern.measured_path);
    const auto& m = *pattern.measured_path;
    CHECK(m.start_package.source == "declared_pad_time");
    CHECK(m.start_package.ps == 0);
    CHECK(m.end_package.source == "estimated_from_length");
    CHECK_FALSE(m.delays_declared);
    CHECK(m.total_delay_ps == Approx(150).margin(1));
    CHECK(m.status == "pass");
    CHECK_FALSE(pattern.delay_inputs_changed);
    LengthPatternEdit edit;
    edit.end_um = pattern.end_um - 50;
    doc.stage(preview_length_pattern(doc.snapshot(), pattern.id, edit));
    const auto preview = read(doc.preview()->board);
    CHECK(preview.measured_path->total_delay_ps == Approx(m.total_delay_ps));
    doc.accept();
    doc.undo();
    CHECK(read(doc.snapshot().design->board).measured_path->total_delay_ps == m.total_delay_ps);
    doc.redo();
    doc.save();
    GuiDocument reopened;
    reopened.open(doc.path());
    CHECK(read(reopened.snapshot().design->board).measured_path->status == "pass");
    auto design = std::make_shared<GuiDesign>(*reopened.snapshot().design);
    const auto pos = design->board.find("(die_delay 0)");
    REQUIRE(pos != std::string::npos);
    design->board.replace(pos, 13, "(die_delay 20)");
    const auto changed = read(design->board);
    REQUIRE(changed.delay_inputs_changed);
    CHECK(changed.measured_path->total_delay_ps == Approx(preview.measured_path->total_delay_ps + 20));
    CHECK(changed.measured_path->status == "fail");
    const auto length = match_board_lengths(read_kicad_pcb(design->board), nullptr, lm_options("bus:DATA"));
    CHECK_FALSE(length.all_matched);
    CHECK_FALSE(length.modified);
    CHECK_THROWS_AS(preview_length_pattern({2, design}, pattern.id, edit), std::invalid_argument);
}

TEST_CASE("A series part contributes once through edit, undo and reload", "[length_match][item740]") {
    auto board = lm_line();
    board.pads.front().die_length_mm = 1;
    board.pads.back().net = "TAIL";
    board.pads.back().die_delay_ps = 3;
    board.pads.push_back({"R1", "1", 14, 15, "F.Cu", "DATA"});
    board.pads.push_back({"R1", "2", 16, 15, "F.Cu", "TAIL"});
    board.segs.front().x1 = 14;
    board.segs.push_back({16, 15, 25, 15, 0.2, "F.Cu", "TAIL"});
    XSignalConfig config;
    auto& path = config.xsignals.emplace_back();
    path.name = "full";
    path.start_pin = "U1-1";
    path.end_pin = "U2-1";
    path.start_package_delay_ps = 0;
    path.series_components.push_back({"R1", "resistor", "1", "2", 8});
    path.require_declared_delays = true;
    path.budget.min_delay_ps = 134;
    path.budget.max_delay_ps = 137;
    XSignalTuneOptions options;
    options.profiles[{"DATA", "F.Cu"}] = {200, 6, 3.25};
    options.profiles[{"TAIL", "F.Cu"}] = {200, 6, 3.25};
    const auto pcb = read_kicad_pcb(board.build());
    const auto tuned = tune_xsignals(pcb, config, nullptr, options);
    INFO(format_xsignal_audit_json(tuned.after_audit));
    REQUIRE(tuned.ok);
    CHECK(tuned.tuned_pcb_text == tune_xsignals(pcb, config, nullptr, options).tuned_pcb_text);
    XSignalAuditOptions timing;
    timing.profiles = options.profiles;
    auto check = [&](const std::string& text) {
        const auto patterns = read_length_patterns(read_kicad_pcb(text), timing);
        REQUIRE_FALSE(patterns.empty());
        for (const auto& pattern : patterns) {
            REQUIRE(pattern.measured_path);
            const auto& m = *pattern.measured_path;
            REQUIRE(m.series_components.size() == 1);
            CHECK(m.series_delay_ps == 8);
            CHECK(m.start_package.source == "override");
            CHECK(m.total_delay_ps == Approx(m.copper_delay_ps + 11));
            CHECK(m.status == "pass");
            CHECK(m.net_names == std::vector<std::string>{"DATA", "TAIL"});
        }
        return patterns.front();
    };
    TempDir files;
    GuiDocument doc;
    doc.open(files.write("series.kicad_pcb", tuned.tuned_pcb_text));
    const auto pattern = check(doc.snapshot().design->board);
    LengthPatternEdit edit;
    edit.end_um = pattern.end_um - 50;
    doc.stage(preview_length_pattern(doc.snapshot(), pattern.id, edit, timing));
    check(doc.preview()->board);
    doc.accept();
    doc.undo();
    check(doc.snapshot().design->board);
    doc.redo();
    doc.save();
    GuiDocument reopened;
    reopened.open(doc.path());
    check(reopened.snapshot().design->board);

    path.series_components.front().propagation_delay_ps.reset();
    KiCadEditSet update;
    update.upsert_properties.push_back(encode_xsignal_property(path));
    auto design = std::make_shared<GuiDesign>(*reopened.snapshot().design);
    design->board = read_kicad_pcb(design->board).write_with_edits(update);
    const auto missing = read_length_patterns(read_kicad_pcb(design->board), timing).front();
    CHECK(missing.delay_inputs_changed);
    CHECK_FALSE(missing.measured_path->delays_declared);
    CHECK(missing.measured_path->status != "pass");
    CHECK_THROWS_AS(preview_length_pattern({3, design}, pattern.id, edit, timing), std::invalid_argument);
}
