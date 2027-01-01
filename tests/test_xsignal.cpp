// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/gui_options.hpp"
#include "tdr_fixture.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/routing_plan.hpp"
#include "kr/xsignal.hpp"
#include "native_plan.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

namespace fs = std::filesystem;

struct FourLayerBuilder {
    double width_mm = 120.0;
    double height_mm = 90.0;
    bool include_stackup = true;
    std::map<std::string, int> net_ids{{"", 0}};
    std::vector<std::string> net_order{""};
    std::vector<std::string> footprints;
    std::vector<std::string> segments;
    std::vector<std::string> vias;
    std::vector<std::string> zones;
    int uuid_seq = 1;

    std::string next_uuid() {
        std::ostringstream o;
        o << "40800000-0000-4000-8000-" << std::setw(12) << std::setfill('0') << (uuid_seq++);
        return o.str();
    }

    int ensure_net(const std::string& name) {
        auto it = net_ids.find(name);
        if (it != net_ids.end()) return it->second;
        const int id = static_cast<int>(net_order.size());
        net_ids[name] = id;
        net_order.push_back(name);
        return id;
    }

    void add_ic_column(const std::string& ref, double x_mm, const std::vector<std::pair<double, std::string>>& y_nets,
                       std::optional<double> die_delay_ps = std::nullopt) {
        std::ostringstream o;
        o << "  (footprint \"Test:IC\" (layer \"F.Cu\") (uuid \"" << next_uuid() << "\")\n"
          << "    (at " << x_mm << " 0)\n"
          << "    (property \"Reference\" \"" << ref << "\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (property \"Value\" \"IC\" (at 0 2 0) (layer \"F.Fab\") (uuid \"" << next_uuid() << "\"))\n";
        for (std::size_t i = 0; i < y_nets.size(); ++i) {
            const int nid = ensure_net(y_nets[i].second);
            o << "    (pad \"" << (i + 1) << "\" smd rect (at 0 " << y_nets[i].first << ") (size 0.8 0.8)"
              << " (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net " << nid << " \"" << y_nets[i].second << "\")";
            if (die_delay_ps) o << " (die_delay " << *die_delay_ps << ")";
            o << " (uuid \"" << next_uuid() << "\"))\n";
        }
        o << "  )\n";
        footprints.push_back(o.str());
    }

    void add_two_pin(const std::string& ref, const std::string& value, double x_mm, double y_mm,
                     const std::string& net_a, const std::string& net_b, double pitch_mm = 1.6) {
        const int na = ensure_net(net_a);
        const int nb = ensure_net(net_b);
        const double half = 0.5 * pitch_mm;
        std::ostringstream o;
        o << "  (footprint \"Test:R0603\" (layer \"F.Cu\") (uuid \"" << next_uuid() << "\")\n"
          << "    (at " << x_mm << " " << y_mm << ")\n"
          << "    (property \"Reference\" \"" << ref << "\" (at 0 -1.5 0) (layer \"F.SilkS\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (property \"Value\" \"" << value << "\" (at 0 1.5 0) (layer \"F.Fab\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"1\" smd rect (at " << -half << " 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\")"
          << " (net " << na << " \"" << net_a << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"2\" smd rect (at " << half << " 0) (size 0.8 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\")"
          << " (net " << nb << " \"" << net_b << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "  )\n";
        footprints.push_back(o.str());
    }

    void add_cmc4(const std::string& ref, double x_mm, double y_mm,
                  const std::string& n1, const std::string& n2,
                  const std::string& n3, const std::string& n4) {
        const int id1 = ensure_net(n1);
        const int id2 = ensure_net(n2);
        const int id3 = ensure_net(n3);
        const int id4 = ensure_net(n4);
        std::ostringstream o;
        o << "  (footprint \"Test:CMC4\" (layer \"F.Cu\") (uuid \"" << next_uuid() << "\")\n"
          << "    (at " << x_mm << " " << y_mm << ")\n"
          << "    (property \"Reference\" \"" << ref << "\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (property \"Value\" \"CMC\" (at 0 2 0) (layer \"F.Fab\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"1\" smd rect (at -1.5 -0.6) (size 0.6 0.6) (layers \"F.Cu\") (net " << id1 << " \"" << n1 << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"2\" smd rect (at -1.5 0.6) (size 0.6 0.6) (layers \"F.Cu\") (net " << id2 << " \"" << n2 << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"3\" smd rect (at 1.5 0.6) (size 0.6 0.6) (layers \"F.Cu\") (net " << id3 << " \"" << n3 << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "    (pad \"4\" smd rect (at 1.5 -0.6) (size 0.6 0.6) (layers \"F.Cu\") (net " << id4 << " \"" << n4 << "\") (uuid \"" << next_uuid() << "\"))\n"
          << "  )\n";
        footprints.push_back(o.str());
    }

    void add_seg(double x1, double y1, double x2, double y2, double w_mm,
                 const std::string& layer, const std::string& net) {
        const int nid = ensure_net(net);
        std::ostringstream o;
        o << "  (segment (start " << x1 << " " << y1 << ") (end " << x2 << " " << y2 << ") (width " << w_mm
          << ") (layer \"" << layer << "\") (net " << nid << ") (uuid \"" << next_uuid() << "\"))\n";
        segments.push_back(o.str());
    }

    void add_via(double x, double y, const std::string& net,
                 const std::string& from_l = "F.Cu", const std::string& to_l = "B.Cu",
                 double size_mm = 0.45, double drill_mm = 0.2) {
        const int nid = ensure_net(net);
        std::ostringstream o;
        o << "  (via (at " << x << " " << y << ") (size " << size_mm << ") (drill " << drill_mm
          << ") (layers \"" << from_l << "\" \"" << to_l << "\") (net " << nid << ") (uuid \"" << next_uuid() << "\"))\n";
        vias.push_back(o.str());
    }

    void add_keepout(double x1, double y1, double x2, double y2, const std::string& layer) {
        std::ostringstream o;
        o << "  (zone (net 0) (net_name \"\") (layer \"" << layer << "\") (uuid \"" << next_uuid() << "\")\n"
          << "    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))\n"
          << "    (polygon (pts (xy " << x1 << " " << y1 << ") (xy " << x2 << " " << y1
          << ") (xy " << x2 << " " << y2 << ") (xy " << x1 << " " << y2 << ")))\n"
          << "  )\n";
        zones.push_back(o.str());
    }

    std::string build() const {
        std::ostringstream o;
        o << "(kicad_pcb (version 20241229) (generator \"test_xsignal\")\n"
          << "  (general (thickness 1.54))\n"
          << "  (layers\n"
          << "    (0 \"F.Cu\" signal)\n"
          << "    (1 \"In1.Cu\" signal)\n"
          << "    (2 \"In2.Cu\" power)\n"
          << "    (31 \"B.Cu\" signal)\n"
          << "    (36 \"B.SilkS\" user)\n"
          << "    (37 \"F.SilkS\" user)\n"
          << "    (38 \"B.Mask\" user)\n"
          << "    (39 \"F.Mask\" user)\n"
          << "    (44 \"Edge.Cuts\" user)\n"
          << "    (48 \"B.Fab\" user)\n"
          << "    (49 \"F.Fab\" user)\n"
          << "  )\n"
          << "  (setup\n";
        if (include_stackup) {
            o << "    (stackup\n"
              << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
              << "      (layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.2))\n"
              << "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
              << "      (layer \"dielectric 2\" (type \"core\") (thickness 1.0) (material \"FR4\") (epsilon_r 4.6))\n"
              << "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
              << "      (layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.2))\n"
              << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
              << "    )\n";
        }
        o << "  )\n";
        for (std::size_t i = 0; i < net_order.size(); ++i) {
            o << "  (net " << i << " \"" << net_order[i] << "\")\n";
        }
        o << "  (gr_rect (start 0 0) (end " << width_mm << " " << height_mm << ") (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";
        for (const auto& f : footprints) o << f;
        for (const auto& z : zones) o << z;
        for (const auto& s : segments) o << s;
        for (const auto& v : vias) o << v;
        o << ")\n";
        return o.str();
    }
};

// Build the four-layer fixture required by Plan Item 408:
//  (a) Single-ended pin-to-pin path through series termination resistor R1 (with a keepout above side 1)
//  (b) Differential pair through two AC-coupling capacitors C1/C2 across F.Cu and In1.Cu with vias
//  (c) Matched xSignal group of four byte-lane signals DQ0..DQ3 through series resistors R2..R5
std::string build_item408_four_layer_fixture(bool with_polarity_swap = false) {
    FourLayerBuilder b;
    b.width_mm = 120.0;
    b.height_mm = 90.0;

    // Source U1 at x = 10 mm, destination U2 at x = 90 mm.
    b.add_ic_column("U1", 10.0, {
        {10.0, "SE_A"},
        {22.0, "DP_A_P"},
        {26.0, "DP_A_N"},
        {42.0, "DQ0_A"},
        {52.0, "DQ1_A"},
        {62.0, "DQ2_A"},
        {72.0, "DQ3_A"},
    });
    b.add_ic_column("U2", 90.0, {
        {10.0, "SE_B"},
        {22.0, with_polarity_swap ? "DP_B_N" : "DP_B_P"},
        {26.0, with_polarity_swap ? "DP_B_P" : "DP_B_N"},
        {42.0, "DQ0_B"},
        {52.0, "DQ1_B"},
        {62.0, "DQ2_B"},
        {72.0, "DQ3_B"},
    });

    // (a) Single-ended path through R1 at x = 50, y = 10.
    // Place a keepout on the upstream side (x=15..45, y=6..9) so meanders distribute cleanly across both sides.
    b.add_two_pin("R1", "33R", 50.0, 10.0, "SE_A", "SE_B");
    b.add_seg(10.0, 10.0, 49.2, 10.0, 0.2, "F.Cu", "SE_A");
    b.add_seg(50.8, 10.0, 90.0, 10.0, 0.2, "F.Cu", "SE_B");
    b.add_keepout(15.0, 5.5, 45.0, 9.0, "F.Cu");

    // (b) Differential pair through AC-coupling capacitors C1 (P) and C2 (N) at x = 48.
    // Upstream hops stay on F.Cu (microstrip). Downstream hops drop through vias to In1.Cu (stripline),
    // with intentional length asymmetry (+3.5 mm detour on P) so intra-pair skew > 20 ps before tuning.
    b.add_two_pin("C1", "100nF", 48.0, 22.0, "DP_A_P", with_polarity_swap ? "DP_B_N" : "DP_B_P");
    b.add_two_pin("C2", "100nF", 48.0, 26.0, "DP_A_N", with_polarity_swap ? "DP_B_P" : "DP_B_N");
    // P upstream on F.Cu (detoured +2 mm vertically)
    b.add_seg(10.0, 22.0, 22.0, 22.0, 0.15, "F.Cu", "DP_A_P");
    b.add_seg(22.0, 22.0, 22.0, 20.0, 0.15, "F.Cu", "DP_A_P");
    b.add_seg(22.0, 20.0, 32.0, 20.0, 0.15, "F.Cu", "DP_A_P");
    b.add_seg(32.0, 20.0, 32.0, 22.0, 0.15, "F.Cu", "DP_A_P");
    b.add_seg(32.0, 22.0, 47.2, 22.0, 0.15, "F.Cu", "DP_A_P");
    // N upstream straight on F.Cu
    b.add_seg(10.0, 26.0, 47.2, 26.0, 0.15, "F.Cu", "DP_A_N");
    // Downstream hops transition F.Cu -> In1.Cu -> F.Cu via vias
    const std::string p_out = with_polarity_swap ? "DP_B_N" : "DP_B_P";
    const std::string n_out = with_polarity_swap ? "DP_B_P" : "DP_B_N";
    b.add_seg(48.8, 22.0, 52.0, 22.0, 0.15, "F.Cu", p_out);
    b.add_via(52.0, 22.0, p_out, "F.Cu", "B.Cu");
    b.add_seg(52.0, 22.0, 86.0, 22.0, 0.15, "In1.Cu", p_out);
    b.add_via(86.0, 22.0, p_out, "F.Cu", "B.Cu");
    b.add_seg(86.0, 22.0, 90.0, 22.0, 0.15, "F.Cu", p_out);

    b.add_seg(48.8, 26.0, 52.0, 26.0, 0.15, "F.Cu", n_out);
    b.add_via(52.0, 26.0, n_out, "F.Cu", "B.Cu");
    b.add_seg(52.0, 26.0, 86.0, 26.0, 0.15, "In1.Cu", n_out);
    b.add_via(86.0, 26.0, n_out, "F.Cu", "B.Cu");
    b.add_seg(86.0, 26.0, 90.0, 26.0, 0.15, "F.Cu", n_out);

    // (c) Four byte-lane signals DQ0..DQ3 through series resistors R2..R5 at x = 50.
    // Give DQ0..DQ3 distinct initial lengths (DQ3 longest by ~6 mm) so tuning must close all 4 lanes.
    const double lane_y[4] = {42.0, 52.0, 62.0, 72.0};
    const double detour[4] = {0.0, 1.0, 2.0, 3.0};
    for (int i = 0; i < 4; ++i) {
        const std::string rref = "R" + std::to_string(i + 2);
        const std::string na = "DQ" + std::to_string(i) + "_A";
        const std::string nb = "DQ" + std::to_string(i) + "_B";
        const double y = lane_y[i];
        b.add_two_pin(rref, "22R", 50.0, y, na, nb);
        b.add_seg(10.0, y, 49.2, y, 0.2, "F.Cu", na);
        if (detour[i] > 0.0) {
            b.add_seg(50.8, y, 60.0, y, 0.2, "F.Cu", nb);
            b.add_seg(60.0, y, 60.0, y + detour[i], 0.2, "F.Cu", nb);
            b.add_seg(60.0, y + detour[i], 75.0, y + detour[i], 0.2, "F.Cu", nb);
            b.add_seg(75.0, y + detour[i], 75.0, y, 0.2, "F.Cu", nb);
            b.add_seg(75.0, y, 90.0, y, 0.2, "F.Cu", nb);
        } else {
            b.add_seg(50.8, y, 90.0, y, 0.2, "F.Cu", nb);
        }
    }

    return b.build();
}

void verify_native_pcb_clean(const KiCadPcb& pcb, double clearance_um,
                             const std::vector<std::string>& check_nets) {
    Board b;
    b.default_width = 150.0;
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
        UNSCOPED_INFO("violation: " << v.what << " net_a=" << v.net_a << " net_b=" << v.net_b);
    }
    CHECK(violations.empty());

    for (const auto& net_name : check_nets) {
        REQUIRE(nmap.count(net_name) == 1);
        CHECK(krtest::copper_connected(b, rr, nmap[net_name]));
        CHECK(verify_length_matched_board_connectivity(pcb, net_name));
    }
}

}  // namespace

TEST_CASE("xsignal:Four-layer fixture discovery, ambiguity, polarity swap, and missing delay", "[xsignal]") {
    const KiCadPcb pcb = read_kicad_pcb(build_item408_four_layer_fixture(false));

    XSignalDiscoverySpec disc;
    disc.source_component = "U1";
    disc.destination_component = "U2";
    disc.discover_diff_pairs = true;
    disc.component_delays_ps = {{"R1", 1.5}, {"C1", 2.0}, {"C2", 2.0}, {"R2", 1.0}, {"R3", 1.0}, {"R4", 1.0}};
    // Intentionally omit R5 to verify explicit missing_component_delay flagging.

    const auto d1 = discover_xsignals(pcb, disc);
    const auto d2 = discover_xsignals(pcb, disc);
    REQUIRE(d1.xsignals == d2.xsignals);
    REQUIRE(d1.xsignals.size() == 7);

    // Verify missing component delay is flagged explicitly for R5.
    bool saw_r5_missing = false;
    for (const auto& f : d1.findings) {
        if (f.kind == XSignalFindingKind::MissingComponentDelay && f.component == "R5") {
            saw_r5_missing = true;
        }
    }
    CHECK(saw_r5_missing);

    // Verify differential pair linkage across C1/C2.
    int linked_diff = 0;
    for (const auto& xs : d1.xsignals) {
        if (xs.diff_pair_name == "DP_A") {
            ++linked_diff;
            CHECK(xs.series_components.size() == 1);
            CHECK(xs.series_components[0].kind == "capacitor");
            CHECK_FALSE(xs.mate_xsignal.empty());
        }
    }
    CHECK(linked_diff == 2);

    // Verify lossless native board property persistence round-trip.
    KiCadEditSet prop_edits;
    for (const auto& xs : d1.xsignals) prop_edits.upsert_properties.push_back(encode_xsignal_property(xs));
    XSignalGroupSpec grp;
    grp.name = "BYTE0";
    grp.tolerance_ps = 2.0;
    grp.xsignal_names = {d1.xsignals[3].name, d1.xsignals[4].name, d1.xsignals[5].name, d1.xsignals[6].name};
    prop_edits.upsert_properties.push_back(encode_xsignal_group_property(grp));
    const KiCadPcb with_props = read_kicad_pcb(pcb.write_with_edits(prop_edits));
    const auto read_xs = read_xsignals_from_pcb(with_props);
    const auto read_grps = read_xsignal_groups_from_pcb(with_props);
    CHECK(read_xs.size() == d1.xsignals.size());
    REQUIRE(read_grps.size() == 1);
    CHECK(read_grps[0] == grp);

    // Verify JSON config parse & serialize round-trip plus strict rejection of bad keys.
    XSignalConfig cfg;
    cfg.xsignals = d1.xsignals;
    cfg.groups.push_back(grp);
    cfg.discoveries.push_back(disc);
    const std::string cfg_json = serialize_xsignal_config_json(cfg);
    XSignalConfig reparsed_cfg;
    std::vector<std::string> errs;
    REQUIRE(parse_xsignal_config_json(cfg_json, reparsed_cfg, errs));
    CHECK(errs.empty());
    CHECK(reparsed_cfg == cfg);

    XSignalConfig bad_cfg;
    std::vector<std::string> bad_errs;
    CHECK_FALSE(parse_xsignal_config_json(R"({"schema_version":1,"bogus_key":123})", bad_cfg, bad_errs));
    CHECK_FALSE(bad_errs.empty());

    // Verify series polarity swap detection on swapped fixture.
    const KiCadPcb swapped_pcb = read_kicad_pcb(build_item408_four_layer_fixture(true));
    const auto dswap = discover_xsignals(swapped_pcb, disc);
    bool saw_swap = false;
    for (const auto& f : dswap.findings) {
        if (f.kind == XSignalFindingKind::PolaritySwap) saw_swap = true;
    }
    CHECK(saw_swap);

    // Verify 4-pin common-mode choke discovery & ambiguous parallel branch flagging.
    FourLayerBuilder cmc_b;
    cmc_b.add_ic_column("U1", 10.0, {{20.0, "USB_IN_P"}, {24.0, "USB_IN_N"}, {40.0, "PAR_A"}});
    cmc_b.add_ic_column("U2", 70.0, {{20.0, "USB_OUT_P"}, {24.0, "USB_OUT_N"}, {40.0, "PAR_B"}});
    cmc_b.add_cmc4("CMC1", 40.0, 22.0, "USB_IN_P", "USB_IN_N", "USB_OUT_N", "USB_OUT_P");
    // Parallel resistors R10 and R11 between PAR_A and PAR_B create an ambiguous series branch.
    cmc_b.add_two_pin("R10", "33R", 40.0, 38.0, "PAR_A", "PAR_B");
    cmc_b.add_two_pin("R11", "33R", 40.0, 42.0, "PAR_A", "PAR_B");
    const KiCadPcb cmc_pcb = read_kicad_pcb(cmc_b.build());
    XSignalDiscoverySpec cmc_disc;
    cmc_disc.source_component = "U1";
    cmc_disc.destination_component = "U2";
    const auto dcmc = discover_xsignals(cmc_pcb, cmc_disc);
    bool saw_cmc = false;
    for (const auto& xs : dcmc.xsignals) {
        if (!xs.series_components.empty() && xs.series_components[0].kind == "common_mode_choke") saw_cmc = true;
    }
    CHECK(saw_cmc);
    bool saw_ambig = false;
    for (const auto& f : dcmc.findings) {
        if (f.kind == XSignalFindingKind::AmbiguousBranch) saw_ambig = true;
    }
    CHECK(saw_ambig);
    XSignalConfig ambiguous;
    ambiguous.discoveries.push_back(cmc_disc);
    const auto refused = tune_xsignals(cmc_pcb, ambiguous);
    CHECK_FALSE(refused.ok);
    CHECK_FALSE(refused.modified);
    CHECK(refused.after_audit.status == "fail");
    CHECK_FALSE(route_xsignal_diff_pairs(cmc_pcb, ambiguous, KiCadDesignRules{}, true).ok);

    // Verify audit flags open path, missing pin (unassessed), and out-of-range length/delay cleanly.
    XSignalSpec open_xs;
    open_xs.name = "OPEN_SIG";
    open_xs.start_pin = "U1-1";
    open_xs.end_pin = "U2-1";
    XSignalSpec missing_xs;
    missing_xs.name = "MISSING_PIN";
    missing_xs.start_pin = "U99-1";
    missing_xs.end_pin = "U2-1";
    const auto bad_audit = audit_xsignals(cmc_pcb, {open_xs, missing_xs});
    CHECK(bad_audit.status == "fail");
    bool saw_open = false;
    bool saw_unassessed = false;
    for (const auto& f : bad_audit.findings) {
        if (f.kind == XSignalFindingKind::OpenPath) saw_open = true;
        if (f.kind == XSignalFindingKind::Unassessed) saw_unassessed = true;
    }
    CHECK(saw_open);
    CHECK(saw_unassessed);
}

TEST_CASE("xsignal:3D Z-stack delay changes between microstrip, stripline, and via spans", "[xsignal]") {
    auto make_board = [](const std::string& seg_layer, const std::string& via_to_layer, bool with_stackup) {
        FourLayerBuilder b;
        b.include_stackup = with_stackup;
        b.add_ic_column("U1", 10.0, {{20.0, "SIG"}});
        b.add_ic_column("U2", 40.0, {{20.0, "SIG"}});
        if (seg_layer == "F.Cu") {
            b.add_seg(10.0, 20.0, 40.0, 20.0, 0.2, "F.Cu", "SIG");
        } else {
            b.add_seg(10.0, 20.0, 15.0, 20.0, 0.2, "F.Cu", "SIG");
            b.add_via(15.0, 20.0, "SIG", "F.Cu", via_to_layer);
            b.add_seg(15.0, 20.0, 35.0, 20.0, 0.2, seg_layer, "SIG");
            b.add_via(35.0, 20.0, "SIG", "F.Cu", via_to_layer);
            b.add_seg(35.0, 20.0, 40.0, 20.0, 0.2, "F.Cu", "SIG");
        }
        return read_kicad_pcb(b.build());
    };

    XSignalSpec xs;
    xs.name = "ZSTACK_SIG";
    xs.start_pin = "U1-1";
    xs.end_pin = "U2-1";
    xs.start_package_delay_ps = 5.0;
    xs.end_package_delay_ps = 4.0;

    // 1. Microstrip (F.Cu) vs Stripline (In1.Cu via F.Cu->In1.Cu) vs Full-board via span (B.Cu via F.Cu->B.Cu).
    const KiCadPcb pcb_ms = make_board("F.Cu", "F.Cu", true);
    const KiCadPcb pcb_sl = make_board("In1.Cu", "In1.Cu", true);
    const KiCadPcb pcb_bot = make_board("B.Cu", "B.Cu", true);

    const auto r_ms = audit_xsignals(pcb_ms, {xs});
    const auto r_sl = audit_xsignals(pcb_sl, {xs});
    const auto r_bot = audit_xsignals(pcb_bot, {xs});

    REQUIRE(r_ms.xsignals.size() == 1);
    REQUIRE(r_sl.xsignals.size() == 1);
    REQUIRE(r_bot.xsignals.size() == 1);
    CHECK(r_ms.delay_model == "physical_stackup");

    const auto& m_ms = r_ms.xsignals[0];
    const auto& m_sl = r_sl.xsignals[0];
    const auto& m_bot = r_bot.xsignals[0];

    // Stripline has higher effective permittivity than microstrip -> strictly larger copper delay for same 30 mm!
    CHECK(m_sl.copper_delay_ps > m_ms.copper_delay_ps + 10.0);
    // F.Cu -> In1.Cu via barrel spans 1 gap (0.200 + 0.035 = 0.235 mm per via = 0.470 mm total).
    CHECK(m_sl.via_barrel_length_mm == Catch::Approx(0.470).margin(0.01));
    CHECK(m_sl.via_barrel_delay_ps > 0.0);
    // F.Cu -> B.Cu via barrel spans all 3 dielectric gaps (0.235 + 1.035 + 0.235 = 1.505 mm per via = 3.010 mm total).
    CHECK(m_bot.via_barrel_length_mm == Catch::Approx(3.010).margin(0.01));
    CHECK(m_bot.via_barrel_delay_ps > m_sl.via_barrel_delay_ps * 5.0);
    // Package delays (5 + 4 = 9 ps) included identically.
    CHECK(m_ms.total_delay_ps == Catch::Approx(m_ms.copper_delay_ps + 9.0).margin(1e-4));

    // 2. Fallback when stackup is missing emits warning and uses estimated_fr4.
    const KiCadPcb pcb_nostack = make_board("F.Cu", "F.Cu", false);
    const auto r_fb = audit_xsignals(pcb_nostack, {xs});
    CHECK(r_fb.delay_model == "estimated_fr4");
    CHECK_FALSE(r_fb.warnings.empty());

    // 3. Hardware calibration overrides analytical model cleanly.
    PairDelayCalibration cal;
    cal.layers.push_back({"F.Cu", 7.5, 2.0, "fixture"});
    XSignalAuditOptions cal_opt;
    cal_opt.calibration = cal;
    const auto r_cal = audit_xsignals(pcb_ms, {xs}, {}, cal_opt);
    CHECK(r_cal.delay_model == "hardware_calibrated");
    CHECK(r_cal.xsignals[0].copper_delay_ps == Catch::Approx(30.0 * 7.5).margin(0.1));
}

TEST_CASE("xsignal:Four-layer fixture multi-side tuning closes intra-pair and group skew", "[xsignal]") {
    const KiCadPcb pcb = read_kicad_pcb(build_item408_four_layer_fixture(false));

    // Discover all 7 xSignals with full component delays.
    XSignalDiscoverySpec disc;
    disc.source_component = "U1";
    disc.destination_component = "U2";
    disc.discover_diff_pairs = true;
    disc.component_delays_ps = {
        {"R1", 1.5}, {"C1", 2.0}, {"C2", 2.0}, {"R2", 1.0}, {"R3", 1.0}, {"R4", 1.0}, {"R5", 1.0}
    };
    const auto discovered = discover_xsignals(pcb, disc);
    REQUIRE(discovered.xsignals.size() == 7);

    XSignalConfig cfg;
    XSignalGroupSpec byte_grp;
    byte_grp.name = "BYTE0";
    byte_grp.tolerance_ps = 2.0;
    byte_grp.time_matching = true;

    for (auto xs : discovered.xsignals) {
        if (xs.start_pin == "U1-1") {
            // Single-ended path through R1: require >= 86 mm total length (initial is ~78.4 mm),
            // forcing multi-side meander distribution across both SE_A and SE_B while avoiding the keepout on SE_A!
            xs.budget.min_length_mm = 86.0;
            xs.budget.max_length_mm = 90.0;
        } else if (xs.diff_pair_name == "DP_A") {
            xs.budget.intra_pair_skew_ps = 1.5;
        } else {
            xs.group_name = "BYTE0";
            byte_grp.xsignal_names.push_back(xs.name);
        }
        cfg.xsignals.push_back(std::move(xs));
    }
    cfg.groups.push_back(byte_grp);

    // Before tuning, single-ended is too short, diff pair has > 20 ps skew, and BYTE0 spread > 30 ps.
    const auto pre = audit_xsignals(pcb, cfg.xsignals, cfg.groups);
    CHECK(pre.status == "fail");
    REQUIRE(pre.diff_pairs.size() == 1);
    CHECK(pre.diff_pairs[0].abs_delay_skew_ps > 15.0);
    REQUIRE(pre.groups.size() == 1);
    CHECK(pre.groups[0].spread_delay_ps > 20.0);

    // Tune with shared 3D Z-stack delay model and multi-side distribution across series passives.
    XSignalTuneOptions topt;
    topt.time_matching = true;
    topt.distribute_across_series_sides = true;
    topt.persist_xsignal_properties = true;
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_track_width_um = 120.0;

    const auto tres = tune_xsignals(pcb, cfg, &rules, topt);
    const auto tres_repeat = tune_xsignals(pcb, cfg, &rules, topt);
    CHECK(tres.tuned_pcb_text == tres_repeat.tuned_pcb_text);  // Strict determinism
    CHECK(tres.modified);
    CHECK(tres.ok);
    CHECK(tres.all_matched);
    CHECK(tres.after_audit.status == "pass");

    // Verify meanders were legally distributed on BOTH sides of series resistor R1 (SE_A and SE_B)!
    const KiCadPcb tuned_pcb = read_kicad_pcb(tres.tuned_pcb_text);
    CHECK(tuned_pcb.segments_on_net("SE_A").size() > 1);
    CHECK(tuned_pcb.segments_on_net("SE_B").size() > 1);

    // Verify intra-pair skew and 4-lane byte group spread closed within tolerance.
    REQUIRE(tres.after_audit.diff_pairs.size() == 1);
    CHECK(tres.after_audit.diff_pairs[0].abs_delay_skew_ps <= 1.5 + 1e-3);
    REQUIRE(tres.after_audit.groups.size() == 1);
    CHECK(tres.after_audit.groups[0].spread_delay_ps <= 2.0 + 1e-3);

    // Verify zero internal DRC violations and copper_connected() on every signal net.
    verify_native_pcb_clean(tuned_pcb, 150.0, {
        "SE_A", "SE_B", "DP_A_P", "DP_B_P", "DP_A_N", "DP_B_N",
        "DQ0_A", "DQ0_B", "DQ1_A", "DQ1_B", "DQ2_A", "DQ2_B", "DQ3_A", "DQ3_B"
    });

    // Also verify tune_xsignal_diff_pair_skew convenience API on the differential pair alone.
    XSignalSpec dp_p, dp_n;
    for (const auto& xs : cfg.xsignals) {
        if (xs.diff_pair_name == "DP_A" && xs.polarity == XSignalPolarity::Positive) dp_p = xs;
        if (xs.diff_pair_name == "DP_A" && xs.polarity == XSignalPolarity::Negative) dp_n = xs;
    }
    // The limit on the negative leg is tighter than the limit on the positive leg.
    dp_p.budget.intra_pair_skew_ps = 100.0;
    const auto dp_tuned = tune_xsignal_diff_pair_skew(pcb, dp_p, dp_n, &rules, topt);
    REQUIRE(dp_tuned.before_audit.diff_pairs.size() == 1);
    CHECK(dp_tuned.before_audit.diff_pairs[0].skew_limit_ps == 1.5);
    CHECK(dp_tuned.before_audit.diff_pairs[0].status == "fail");
    CHECK(dp_tuned.ok);
    REQUIRE(dp_tuned.after_audit.diff_pairs.size() == 1);
    CHECK(dp_tuned.after_audit.diff_pairs[0].abs_delay_skew_ps <= 1.5 + 1e-3);

    auto strict = rules;
    strict.custom_rules = parse_kicad_dru_rules(R"((rule "pair" (constraint diff_pair_uncoupled (max 1mm))))");
    const auto refused = tune_xsignal_diff_pair_skew(pcb, dp_p, dp_n, &strict, topt);
    CHECK_FALSE(refused.ok);
    CHECK_FALSE(refused.modified);
    CHECK(refused.edits.empty());
    CHECK(refused.tuned_pcb_text == pcb.serialize());
    REQUIRE_FALSE(refused.warnings.empty());
    CHECK(refused.warnings.back().find("differential pair limit") != std::string::npos);

    auto unlocked = topt;
    unlocked.lock_tuned_segments = false;
    const auto free_pair = tune_xsignal_diff_pair_skew(pcb, dp_p, dp_n, &rules, unlocked);
    CHECK(free_pair.ok);
    CHECK(free_pair.locked_segment_uuids.empty());
    CHECK(read_protected_nets_from_pcb(read_kicad_pcb(free_pair.tuned_pcb_text)).empty());

    // Also verify route_xsignal_diff_pairs on an unrouted multi-hop differential xSignal pair across C1/C2.
    FourLayerBuilder rb;
    rb.width_mm = 60.0;
    rb.height_mm = 40.0;
    rb.add_ic_column("U1", 10.0, {{18.0, "RX_A_P"}, {20.0, "RX_A_N"}});
    rb.add_two_pin("C1", "100nF", 30.0, 18.0, "RX_A_P", "RX_B_P");
    rb.add_two_pin("C2", "100nF", 30.0, 20.0, "RX_A_N", "RX_B_N");
    rb.add_ic_column("U2", 50.0, {{18.0, "RX_B_P"}, {20.0, "RX_B_N"}});
    const KiCadPcb unrouted_dp = read_kicad_pcb(rb.build());
    XSignalConfig rcfg;
    XSignalDiscoverySpec rdisc;
    rdisc.source_component = "U1";
    rdisc.destination_component = "U2";
    rdisc.component_delays_ps = {{"C1", 2.0}, {"C2", 2.0}};
    rdisc.budget.intra_pair_skew_ps = 2.0;
    rcfg.discoveries.push_back(rdisc);
    const auto rres = route_xsignal_diff_pairs(unrouted_dp, rcfg, rules, true);
    CHECK(rres.hops_requested == 2);
    CHECK(rres.hops_routed == 2);
    std::string diag;
    for (const auto& e : rres.errors) diag += "err=" + e + "; ";
    for (const auto& f : rres.audit.findings) diag += f.code + ":" + f.message + "; ";
    INFO(diag);
    CHECK(rres.ok);
    CHECK(rres.audit.status == "pass");

    rcfg.discoveries.front().component_delays_ps["C2"] = 12.0;
    const auto skewed = route_xsignal_diff_pairs(unrouted_dp, rcfg, rules, true);
    REQUIRE(skewed.tuned);
    CHECK(skewed.ok);
    CHECK(unrouted_dp.write_with_edits(skewed.edits) == skewed.routed_pcb_text);
    verify_native_pcb_clean(read_kicad_pcb(skewed.routed_pcb_text), 150.0,
                            {"RX_A_P", "RX_B_P", "RX_A_N", "RX_B_N"});
}

TEST_CASE("xsignal:RoutingPlan and unified audit JSON and HTML reports", "[xsignal]") {
    const KiCadPcb pcb = read_kicad_pcb(build_item408_four_layer_fixture(false));

    // Keep the PDN rail and all three xSignal lists in the same routing plan.
    RoutingPlan plan = make_default_autoroute_plan();
    XSignalSpec xs;
    xs.name = "SE_PATH";
    xs.class_name = "CTRL";
    xs.start_pin = "U1-1";
    xs.end_pin = "U2-1";
    xs.series_components.push_back({"R1", "resistor", "1", "2", 1.5});
    xs.budget.min_length_mm = 82.0;
    xs.budget.max_length_mm = 90.0;
    plan.xsignals.push_back(xs);

    XSignalGroupSpec grp;
    grp.name = "CTRL_GRP";
    grp.xsignal_names = {"SE_PATH"};
    grp.tolerance_ps = 2.0;
    plan.xsignal_groups.push_back(grp);

    XSignalDiscoverySpec disc;
    disc.source_component = "U1";
    disc.destination_component = "U2";
    disc.source_pins = {"U1-2", "U1-3"};
    disc.destination_pins = {"U2-2", "U2-3"};
    disc.component_delays_ps = {{"C1", 2.0}, {"C2", 2.0}};
    disc.budget.intra_pair_skew_ps = 1.5;
    plan.xsignal_discoveries.push_back(disc);
    REQUIRE_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
    plan.pdn_rails.push_back({"+3V3", 3.3, 0.05, 0.5, 0.004, 80e-9});

    const std::string plan_json = serialize_routing_plan_json(plan);
    const auto parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_routing_plan_json(parsed.plan) == plan_json);

    for (const std::string key : {"pdn_rails", "xsignals", "xsignal_groups", "xsignal_discoveries"}) {
        CAPTURE(key);
        auto misspelled = plan_json;
        const auto pos = misspelled.find("\"" + key + "\"");
        REQUIRE(pos != std::string::npos);
        misspelled.erase(pos + key.size(), 1);
        const auto bad = parse_routing_plan_json(misspelled);
        CHECK_FALSE(bad.ok);
        CHECK(std::any_of(bad.errors.begin(), bad.errors.end(), [&](const auto& error) {
            return error.message.find("Did you mean '" + key + "'?") != std::string::npos;
        }));
    }

    // 2. Unified audit JSON and HTML include xsignals section and finding_order entries.
    UnifiedAuditOptions uopt;
    uopt.board_name = "item408_fixture";
    uopt.board_audit.xsignals = plan.xsignals;
    uopt.board_audit.xsignal_groups = plan.xsignal_groups;
    uopt.board_audit.xsignal_options.discoveries = plan.xsignal_discoveries;
    const auto ures = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(ures.board_audit.xsignals.status == "fail");
    CHECK(ures.verdict.verdict == BoardVerdict::DrcFailed);
    CHECK(ures.verdict.exit_code == kExitDrcFailed);
    const std::string audit_json = format_unified_audit_json(ures);
    const std::string audit_html = render_unified_audit_html(ures);
    CHECK(audit_json.find("\"xsignals\":") != std::string::npos);
    CHECK(audit_json.find("\"xsignal.length_out_of_range\"") != std::string::npos);
    CHECK(audit_json.find("\"xsignal.intra_pair_skew_exceeded\"") != std::string::npos);
    CHECK(audit_html.find("Named xSignals") != std::string::npos);
    CHECK(audit_html.find("SE_PATH") != std::string::npos);

    // 3. CLI --xsignals with --match-lengths and --audit-board (close streams before remove_all).
    const fs::path tmp_dir = fs::temp_directory_path() /
        ("hr_test_xsignal_cli_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(tmp_dir));
    const fs::path pcb_path = tmp_dir / "board.kicad_pcb";
    const fs::path tuned_path = tmp_dir / "tuned.kicad_pcb";
    const fs::path xsig_path = tmp_dir / "xsignals.json";
    const fs::path rep_path = tmp_dir / "audit.json";
    const fs::path html_path = tmp_dir / "audit.html";
    {
        std::ofstream pf(pcb_path, std::ios::binary);
        pf << pcb.serialize();
    }
    {
        XSignalConfig fcfg;
        fcfg.xsignals = {xs};
        std::ofstream xf(xsig_path, std::ios::binary);
        xf << serialize_xsignal_config_json(fcfg);
    }
    {
        std::ostringstream out_s, err_s;
        const int rc_match = run_cli(
            {"--match-lengths", pcb_path.string(), "--xsignals", xsig_path.string(),
             "--output", tuned_path.string()},
            out_s, err_s);
        INFO("match stderr: " << err_s.str());
        CHECK(rc_match == 0);
        CHECK(fs::exists(tuned_path));
    }
    {
        std::ostringstream out_s, err_s;
        const int rc_audit = run_cli(
            {"--pcb-in", tuned_path.string(), "--xsignals", xsig_path.string(),
             "--audit-json", rep_path.string(), "--report-html", html_path.string()},
            out_s, err_s);
        INFO("audit stderr: " << err_s.str());
        CHECK(rc_audit == 0);
        std::string rep_text;
        {
            std::ifstream rf(rep_path, std::ios::binary);
            rep_text.assign((std::istreambuf_iterator<char>(rf)), {});
        }
        CHECK(rep_text.find("\"SE_PATH\"") != std::string::npos);
        CHECK(rep_text.find("\"status\": \"pass\"") != std::string::npos);
    }
    // CLI error cases for --xsignals.
    {
        std::ostringstream out_s, err_s;
        CHECK(run_cli({"--match-lengths", pcb_path.string(), "--xsignals", xsig_path.string(),
                       "--length-group", "G:SE_A,SE_B"}, out_s, err_s) == kExitUsage);
        CHECK(err_s.str().find("--xsignals or --length-group") != std::string::npos);
        CHECK(run_cli({"--xsignals"}, out_s, err_s) == kExitUsage);
        CHECK(run_cli({"--xsignals", xsig_path.string()}, out_s, err_s) == kExitUsage);
    }
    {
        const fs::path bad_xsig = tmp_dir / "bad.json";
        {
            std::ofstream bf(bad_xsig, std::ios::binary);
            bf << R"({"schema_version":1,"unknown":true})";
        }
        std::ostringstream out_s, err_s;
        CHECK(run_cli({"--pcb-in", pcb_path.string(), "--xsignals", bad_xsig.string()}, out_s, err_s) == kExitUsage);
        std::ofstream(bad_xsig) << "{}";
        CHECK(run_cli({"--match-lengths", pcb_path.string(), "--xsignals", bad_xsig.string()}, out_s, err_s) == kExitUsage);
        CHECK(err_s.str().find("at least one path") != std::string::npos);
    }
    CHECK(fs::remove_all(tmp_dir) > 0);
}

TEST_CASE("xsignal:Budget limits, group discovery, arcs, error paths, and Z-stack router metrics", "[xsignal]") {
    const KiCadPcb pcb = read_kicad_pcb(build_item408_four_layer_fixture(false));

    // 1. Check StackupDelayModel via_span_len_um_and_delay_ps and router measure_coupled_pair_metrics agreement.
    const StackupDelayModel zm = StackupDelayModel::build(pcb);
    const auto [span_in1_um, span_in1_ps] = zm.via_span_len_um_and_delay_ps("F.Cu", "In1.Cu");
    const auto [span_b_um, span_b_ps] = zm.via_span_len_um_and_delay_ps("F.Cu", "B.Cu");
    CHECK(span_in1_um == Catch::Approx(235.0).margin(1.0));
    CHECK(span_b_um == Catch::Approx(1505.0).margin(1.0));
    CHECK(span_b_ps > span_in1_ps * 5.0);

    // Local 4-layer board with filled GND reference planes on In1.Cu and In2.Cu so electrical_model_ready is true.
    {
        std::ostringstream mp;
        mp << "(kicad_pcb (version 20241229) (generator \"test_xsignal\")\n"
           << "  (general (thickness 1.6))\n"
           << "  (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" power \"GND\") (6 \"In2.Cu\" power \"GND\") (31 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
           << "  (setup (stackup\n"
           << "    (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "    (layer \"dielectric 1\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n"
           << "    (layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "    (layer \"dielectric 2\" (type \"core\") (material \"FR4\") (thickness 1.2) (epsilon_r 4.4))\n"
           << "    (layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "    (layer \"dielectric 3\" (type \"prepreg\") (material \"FR4\") (thickness 0.12) (epsilon_r 4.2))\n"
           << "    (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
           << "  ))\n"
           << "  (net 0 \"\") (net 1 \"PAIR_P\") (net 2 \"PAIR_N\") (net 3 \"GND\")\n"
           << "  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.1)) (layer \"Edge.Cuts\") (uuid \"40890000-0000-4000-8000-000000000001\"))\n"
           << "  (footprint \"Test:SRC\" (layer \"F.Cu\") (at 5 10) (property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "    (pad \"1\" smd rect (at 0 -0.2) (size 0.5 0.25) (layers \"F.Cu\") (net 1 \"PAIR_P\") (die_delay 1.5) (uuid \"40890000-0000-4000-8000-000000000002\"))\n"
           << "    (pad \"2\" smd rect (at 0 0.2) (size 0.5 0.25) (layers \"F.Cu\") (net 2 \"PAIR_N\") (die_delay 1.0) (uuid \"40890000-0000-4000-8000-000000000003\"))\n"
           << "  )\n"
           << "  (footprint \"Test:DST\" (layer \"B.Cu\") (at 35 10) (property \"Reference\" \"U2\" (at 0 0 0) (layer \"B.SilkS\"))\n"
           << "    (pad \"1\" smd rect (at 0 -0.2) (size 0.5 0.25) (layers \"B.Cu\") (net 1 \"PAIR_P\") (die_delay 1.0) (uuid \"40890000-0000-4000-8000-000000000004\"))\n"
           << "    (pad \"2\" smd rect (at 0 0.2) (size 0.5 0.25) (layers \"B.Cu\") (net 2 \"PAIR_N\") (die_delay 1.0) (uuid \"40890000-0000-4000-8000-000000000005\"))\n"
           << "  )\n"
           << "  (segment (start 5 9.8) (end 20 9.8) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"40890000-0000-4000-8000-000000000006\"))\n"
           << "  (via (at 20 9.8) (size 0.45) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"40890000-0000-4000-8000-000000000007\"))\n"
           << "  (segment (start 20 9.8) (end 35 9.8) (width 0.2) (layer \"B.Cu\") (net 1) (uuid \"40890000-0000-4000-8000-000000000008\"))\n"
           << "  (segment (start 5 10.2) (end 18 10.2) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"40890000-0000-4000-8000-000000000009\"))\n"
           << "  (via (at 18 10.2) (size 0.45) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"40890000-0000-4000-8000-000000000010\"))\n"
           << "  (segment (start 18 10.2) (end 35 10.2) (width 0.2) (layer \"B.Cu\") (net 2) (uuid \"40890000-0000-4000-8000-000000000011\"))\n"
           << "  (zone (net 3) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"40890000-0000-4000-8000-000000000012\")\n"
           << "    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19)))\n"
           << "    (filled_polygon (layer \"In1.Cu\") (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19))))\n"
           << "  (zone (net 3) (net_name \"GND\") (layer \"In2.Cu\") (uuid \"40890000-0000-4000-8000-000000000013\")\n"
           << "    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19)))\n"
           << "    (filled_polygon (layer \"In2.Cu\") (pts (xy 1 1) (xy 39 1) (xy 39 19) (xy 1 19))))\n"
           << ")\n";
        const KiCadPcb ref_pcb = read_kicad_pcb(mp.str());
        DiffPairIntent dp_intent;
        dp_intent.name = "PAIR";
        dp_intent.net_p = "PAIR_P";
        dp_intent.net_n = "PAIR_N";
        dp_intent.reference_layers = {"In1.Cu", "In2.Cu"};
        const auto cmetrics = measure_coupled_pair_metrics(ref_pcb, dp_intent, 200.0);
        CHECK(cmetrics.endpoints_connected);
        REQUIRE(cmetrics.signed_delay_skew_ps.has_value());
        CHECK(*cmetrics.signed_delay_skew_ps == Catch::Approx(0.5).margin(0.2));
    }

    // 2. Check all budget violation branches: max_length_mm, min_delay_ps, max_delay_ps,
    //    group_tolerance_mm, intra_pair_skew_mm, missing series component ref, and compact DQS discovery.
    XSignalSpec too_long;
    too_long.name = "TOO_LONG";
    too_long.group_name = "LEN_GRP";
    too_long.start_pin = "U1-1";
    too_long.end_pin = "U2-1";
    too_long.series_components.push_back({"R1", "resistor", "1", "2", 1.5});
    too_long.budget.max_length_mm = 50.0;
    too_long.budget.max_delay_ps = 200.0;

    XSignalSpec too_fast;
    too_fast.name = "TOO_FAST";
    too_fast.group_name = "LEN_GRP";
    too_fast.start_pin = "U1-7";
    too_fast.end_pin = "U2-7";
    too_fast.series_components.push_back({"R5", "resistor", "1", "2", 1.0});
    too_fast.budget.min_delay_ps = 9999.0;
    too_fast.budget.group_tolerance_mm = 0.01;

    XSignalSpec bad_comp;
    bad_comp.name = "BAD_COMP";
    bad_comp.start_pin = "U1-1";
    bad_comp.end_pin = "U2-1";
    bad_comp.series_components.push_back({"R999", "resistor", "1", "2", 1.0});

    XSignalSpec dp_p;
    dp_p.name = "DP_LEN_P";
    dp_p.start_pin = "U1-2";
    dp_p.end_pin = "U2-2";
    dp_p.diff_pair_name = "DP_LEN";
    dp_p.polarity = XSignalPolarity::Positive;
    dp_p.mate_xsignal = "DP_LEN_N";
    dp_p.series_components.push_back({"C1", "capacitor", "1", "2", 2.0});
    dp_p.budget.intra_pair_skew_mm = 0.1;

    XSignalSpec dp_n;
    dp_n.name = "DP_LEN_N";
    dp_n.start_pin = "U1-3";
    dp_n.end_pin = "U2-3";
    dp_n.diff_pair_name = "DP_LEN";
    dp_n.polarity = XSignalPolarity::Negative;
    dp_n.mate_xsignal = "DP_LEN_P";
    dp_n.series_components.push_back({"C2", "capacitor", "1", "2", 2.0});

    XSignalGroupSpec len_grp;
    len_grp.name = "LEN_GRP";
    len_grp.xsignal_names = {"TOO_LONG", "TOO_FAST"};
    len_grp.tolerance_mm = 0.01;

    const auto lim_rep = audit_xsignals(pcb, {too_long, too_fast, bad_comp, dp_p, dp_n}, {len_grp});
    CHECK(lim_rep.status == "fail");
    int c_len = 0, c_del = 0, c_grp = 0, c_pair = 0, c_un = 0;
    for (const auto& f : lim_rep.findings) {
        if (f.kind == XSignalFindingKind::LengthOutOfRange) ++c_len;
        if (f.kind == XSignalFindingKind::DelayOutOfRange) ++c_del;
        if (f.kind == XSignalFindingKind::GroupSkewExceeded) ++c_grp;
        if (f.kind == XSignalFindingKind::IntraPairSkewExceeded) ++c_pair;
        if (f.kind == XSignalFindingKind::Unassessed) ++c_un;
    }
    CHECK(c_len >= 1);
    CHECK(c_del >= 2);
    CHECK(c_grp >= 1);
    CHECK(c_pair >= 1);
    CHECK(c_un >= 1);

    // 3. Discovery with group_name, name_prefix, package_delays_ps, discover_diff_pairs=false, max_series_hops=2.
    XSignalDiscoverySpec gdisc;
    gdisc.name_prefix = "DDR";
    gdisc.class_name = "BYTE";
    gdisc.group_name = "DDR_G0";
    gdisc.source_component = "U1";
    gdisc.destination_component = "U2";
    gdisc.source_pins = {"U1-4", "U1-5"};
    gdisc.destination_pins = {"U2-4", "U2-5"};
    gdisc.component_delays_ps = {{"R2", 1.0}, {"R3", 1.0}};
    gdisc.package_delays_ps = {{"U1-4", 3.5}, {"U2-4", 2.5}};
    gdisc.budget.group_tolerance_ps = 2.0;
    gdisc.discover_diff_pairs = false;
    gdisc.max_series_hops = 2;
    const auto gdr = discover_xsignals(pcb, gdisc);
    REQUIRE(gdr.xsignals.size() == 2);
    REQUIRE(gdr.groups.size() == 1);
    CHECK(gdr.groups[0].name == "DDR_G0");
    CHECK(gdr.xsignals[0].start_package_delay_ps == Catch::Approx(3.5));

    // Round-trip discovery spec through RoutingPlan JSON and check validation rejection of bad xSignal plans.
    RoutingPlan rplan = make_default_autoroute_plan();
    rplan.xsignal_discoveries.push_back(gdisc);
    const std::string rp_json = serialize_routing_plan_json(rplan);
    const auto rp_parsed = parse_routing_plan_json(rp_json);
    REQUIRE(rp_parsed.ok);
    CHECK(rp_parsed.plan == rplan);

    const auto bad_plan = parse_routing_plan_json(R"({
        "schema_version": 1,
        "xsignals": [
            {"name": "", "start_pin": "", "end_pin": "", "polarity": "bogus",
             "series_components": [{"ref": ""}],
             "budget": {"min_length_mm": 20, "max_length_mm": 10, "min_delay_ps": 50, "max_delay_ps": 10}}
        ],
        "xsignal_groups": [{"name": "", "tolerance_mm": -1}],
        "xsignal_discoveries": [{"max_series_hops": 99}],
        "stages": [{"id": "r", "stage": "route"}]
    })");
    CHECK_FALSE(bad_plan.ok);
    CHECK(bad_plan.errors.size() >= 1);

    RoutingPlan bad_in_mem = make_default_autoroute_plan();
    XSignalSpec bad_xs;
    bad_xs.budget.min_length_mm = 20.0;
    bad_xs.budget.max_length_mm = 10.0;
    bad_xs.budget.min_delay_ps = 50.0;
    bad_xs.budget.max_delay_ps = 10.0;
    bad_xs.series_components.push_back({"", "resistor", "", "", -1.0});
    bad_in_mem.xsignals.push_back(bad_xs);
    XSignalSpec dup_xs;
    dup_xs.name = "DUP";
    dup_xs.start_pin = "U1-1";
    dup_xs.end_pin = "U2-1";
    bad_in_mem.xsignals.push_back(dup_xs);
    bad_in_mem.xsignals.push_back(dup_xs);
    XSignalGroupSpec bad_grp;
    bad_grp.tolerance_mm = -1.0;
    bad_in_mem.xsignal_groups.push_back(bad_grp);
    XSignalDiscoverySpec bad_disc;
    bad_disc.max_series_hops = 99;
    bad_in_mem.xsignal_discoveries.push_back(bad_disc);
    const auto val_errs = validate_routing_plan(bad_in_mem);
    CHECK(val_errs.size() >= 8);

    // 4. Native LengthMatch stage via apply_native_stage with plan.xsignals.
    const std::string fixture_text = build_item408_four_layer_fixture(false);
    const KiCadPcb fixture_pcb = read_kicad_pcb(fixture_text);
    Board board_obj;
    board_obj.default_width = 200.0;
    board_obj.default_clearance = 150.0;
    for (const auto& l : fixture_pcb.copper_layer_names()) board_obj.layers.push_back({l, false});
    board_obj.vias.push_back({"Via_Default", 450.0, 200.0, 0, 3});
    for (const auto& n : fixture_pcb.nets) {
        if (n.name.empty()) continue;
        Net bn;
        bn.name = n.name;
        bn.width = 200.0;
        bn.clearance = 150.0;
        bn.via = 0;
        board_obj.nets.push_back(std::move(bn));
    }
    RoutingPlan lm_plan;
    lm_plan.name = "xsignal_lm_stage";
    XSignalSpec se_xs;
    se_xs.name = "SE_STAGE";
    se_xs.start_pin = "U1-1";
    se_xs.end_pin = "U2-1";
    se_xs.series_components.push_back({"R1", "resistor", "1", "2", 1.5});
    se_xs.budget.min_length_mm = 84.0;
    se_xs.budget.max_length_mm = 90.0;
    lm_plan.xsignals.push_back(se_xs);
    PlanStage st;
    st.id = "lm";
    st.kind = PlanStageKind::LengthMatch;
    LengthMatchStageParams lmp;
    lmp.time_matching = false;
    st.params = lmp;
    lm_plan.stages.push_back(st);

    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_track_width_um = 120.0;
    KiCadPcb empty_input_pcb = fixture_pcb;
    empty_input_pcb.segments.clear();
    empty_input_pcb.vias.clear();
    NativePlanInputs ninputs{empty_input_pcb, rules, TeardropOptions{}, "", ""};
    RouterOptions base_opt;
    RouteResult rres_stage;
    rres_stage.nets.resize(board_obj.nets.size());
    PlanStageContext sctx{board_obj, base_opt, rres_stage, false, 0, {}};
    std::set<std::string> keep;
    std::string stage_text = fixture_text;
    PlanStageOutcome outcome;
    apply_native_stage(lm_plan, st, sctx, ninputs, keep, stage_text, outcome);
    CHECK(outcome.ok);
    const auto post_stage_audit = audit_xsignals(read_kicad_pcb(stage_text), {se_xs});
    CHECK(post_stage_audit.status == "pass");
}

TEST_CASE("xsignal:Full JSON schema, auto-bridge, arcs, diff-pair tuner fallback, and length-group tuning", "[xsignal]") {
    // 1. Exercise full XSignalConfig JSON serialize + parse round-trip (every optional field, escapes, errors).
    XSignalConfig full_cfg;
    XSignalSpec xs1;
    xs1.name = "SIG\"1\\A";
    xs1.class_name = "HS";
    xs1.group_name = "GRP_1";
    xs1.start_pin = "U1-1";
    xs1.end_pin = "U2-1";
    xs1.diff_pair_name = "DP_X";
    xs1.polarity = XSignalPolarity::Positive;
    xs1.mate_xsignal = "SIG_N";
    xs1.start_package_delay_ps = 1.25;
    xs1.end_package_delay_ps = 2.5e0;
    xs1.series_components.push_back({"R1", "resistor", "1", "2", 1.5});
    xs1.budget.min_length_mm = 10.0;
    xs1.budget.max_length_mm = 120.0;
    xs1.budget.min_delay_ps = 50.0;
    xs1.budget.max_delay_ps = 900.0;
    xs1.budget.group_tolerance_mm = 0.5;
    xs1.budget.group_tolerance_ps = 5.0;
    xs1.budget.intra_pair_skew_mm = 0.1;
    xs1.budget.intra_pair_skew_ps = 1.0;
    full_cfg.xsignals.push_back(xs1);

    XSignalGroupSpec grp1;
    grp1.name = "GRP_1";
    grp1.class_name = "HS";
    grp1.xsignal_names = {xs1.name};
    grp1.tolerance_mm = 0.5123456789;
    grp1.target_length_mm = 98.765432101;
    grp1.target_delay_ps = 551.000000123;
    grp1.tolerance_ps = 5.0;
    grp1.intra_pair_skew_mm = 0.1;
    grp1.intra_pair_skew_ps = 1.0;
    full_cfg.groups.push_back(grp1);

    XSignalDiscoverySpec disc1;
    disc1.name_prefix = "AUTO";
    disc1.class_name = "BUS";
    disc1.group_name = "BUS_G";
    disc1.source_component = "U1";
    disc1.destination_component = "U2";
    disc1.source_pins = {"U1-1"};
    disc1.destination_pins = {"U2-1"};
    disc1.component_delays_ps = {{"R1", 1.5}};
    disc1.package_delays_ps = {{"U1-1", 2.0}};
    disc1.budget.min_delay_ps = 10.0;
    disc1.budget.max_delay_ps = 500.0;
    disc1.budget.intra_pair_skew_mm = 0.2;
    disc1.discover_diff_pairs = false;
    disc1.max_series_hops = 3;
    full_cfg.discoveries.push_back(disc1);

    full_cfg.xsignals.front().start_package_delay_ps = 1.23456789012345;
    full_cfg.xsignals.front().budget.max_delay_ps = 500.123456789;
    CHECK(decode_xsignal_property(encode_xsignal_property(full_cfg.xsignals.front())) == full_cfg.xsignals.front());
    CHECK(decode_xsignal_group_property(encode_xsignal_group_property(grp1)) == grp1);
    const std::string cfg_json = serialize_xsignal_config_json(full_cfg);
    XSignalConfig cfg_out;
    std::vector<std::string> cfg_errs;
    REQUIRE(parse_xsignal_config_json(cfg_json, cfg_out, cfg_errs));
    CHECK(cfg_out == full_cfg);

    // Invalid JSON syntax, bad numbers, bad types, out-of-range max_series_hops.
    auto bad_cfg_parse = [](std::string_view s) {
        XSignalConfig tmp;
        std::vector<std::string> errs;
        return parse_xsignal_config_json(s, tmp, errs);
    };
    CHECK_FALSE(bad_cfg_parse("{unterminated"));
    for (const auto* invalid : {
             R"({"schema_version":2})", R"({"schema_version":01})", R"({"schema_version":1.})",
             R"({"schema_version":1,"schema_version":1})", R"({"xsignals":[1]})",
             R"({"xsignals":[{"name":"bad","budget":{"min_delay_ps":5,"max_delay_ps":4}}]})",
             R"({"xsignals":[{"name":"A","series_components":[null,{"wrong":1}]}]})",
             R"({"xsignals":[{"name":"A","start_pin":"U1-1","end_pin":"U2-1","budget":{"extra":0}}]})",
             R"({"groups":[false]})", R"({"groups":[{"name":"G","xsignals":"S"}]})",
             R"({"discoveries":[null]})", R"({"discoveries":[{"component_delays_ps":0}]})"}) {
        CAPTURE(invalid);
        CHECK_FALSE(bad_cfg_parse(invalid));
    }
    CHECK_FALSE(bad_cfg_parse(R"({"xsignals": "nope"})"));
    CHECK_FALSE(bad_cfg_parse(R"({"xsignals": [{"name": "A", "start_pin": "U1-1", "end_pin": "U2-1", "start_package_delay_ps": -1, "series_components": ["R1"]}], "discoveries": [{"source_component": "U1", "destination_component": "U2", "discover_diff_pairs": "yes", "max_series_hops": 99}]})"));
    CHECK_FALSE(bad_cfg_parse(R"({"schema_version": 1, "xsignals": [{"name": "A", "start_pin": "U1-1", "end_pin": "U2-1", "start_package_delay_ps": 1e}]})"));

    // 2. RoutingPlan JSON bad-type & string-shorthand checks.
    const auto rp_short = parse_routing_plan_json(R"({
        "schema_version": 1,
        "name": "short_plan",
        "xsignals": [{
            "name": "S1", "start_pin": "U1-1", "end_pin": "U2-1", "polarity": "negative",
            "series_components": ["R1"],
            "budget": {"min_length_mm": 1, "max_length_mm": 100, "group_tolerance_mm": 0.5, "intra_pair_skew_mm": 0.2}
        }],
        "xsignal_groups": [{"name": "G1", "xsignals": ["S1"], "tolerance_mm": 0.5, "intra_pair_skew_mm": 0.2, "intra_pair_skew_ps": 1.0}],
        "stages": [{"id": "r", "stage": "route"}]
    })");
    REQUIRE(rp_short.ok);
    REQUIRE(rp_short.plan.xsignals.size() == 1);
    CHECK(rp_short.plan.xsignals[0].polarity == XSignalPolarity::Negative);
    CHECK(rp_short.plan.xsignals[0].series_components.size() == 1);

    CHECK_FALSE(parse_routing_plan_json(R"({"schema_version": 1, "xsignals": "bad", "xsignal_groups": "bad", "xsignal_discoveries": "bad", "stages": [{"id": "r", "stage": "route"}]})").ok);
    CHECK_FALSE(parse_routing_plan_json(R"({"schema_version": 1, "xsignals": [123, {"name": "A", "start_pin": "U1-1", "end_pin": "U2-1", "series_components": "bad", "budget": "bad", "extra_k": 1}], "xsignal_groups": [123], "xsignal_discoveries": [123, {"source_component": "U1", "destination_component": "U2", "component_delays_ps": "bad"}], "stages": [{"id": "r", "stage": "route"}]})").ok);
    CHECK_FALSE(parse_routing_plan_json(R"({"schema_version": 1, "xsignals": [{"name": "A", "start_pin": "U1-1", "end_pin": "U2-1", "series_components": [{"ref": "R1", "bad_k": 1}], "budget": {"bad_b": 1}}], "stages": [{"id": "r", "stage": "route"}]})").ok);

    // 3. Auto-bridge (2-pin omitted pins, 4-pin CMC omitted pins, empty series_components auto-traverse),
    //    arc segment measurement, and single-letter P/N diff-pair suffix discovery (CLKP/CLKN).
    FourLayerBuilder b;
    b.add_ic_column("U1", 10.0, {{20.0, "CLKP"}, {22.0, "CLKN"}});
    b.add_ic_column("U2", 90.0, {{20.0, "CLKP_END"}, {22.0, "CLKN_END"}});
    b.add_cmc4("L1", 50.0, 21.0, "CLKP", "CLKN", "CLKN_END", "CLKP_END");
    // Straight segments + an arc segment on CLKP.
    b.add_seg(10.0, 20.0, 30.0, 20.0, 0.2, "F.Cu", "CLKP");
    b.add_seg(34.0, 20.0, 48.5, 20.4, 0.2, "F.Cu", "CLKP");
    b.add_seg(51.5, 20.4, 90.0, 20.0, 0.2, "F.Cu", "CLKP_END");
    b.add_seg(10.0, 22.0, 48.5, 21.6, 0.2, "F.Cu", "CLKN");
    b.add_seg(51.5, 21.6, 90.0, 22.0, 0.2, "F.Cu", "CLKN_END");
    std::string arc_pcb_text = b.build();
    const int clkp_id = b.net_ids.at("CLKP");
    {
        std::ostringstream arc;
        arc << "  (arc (start 30 20) (mid 32 19) (end 34 20) (width 0.2) (layer \"F.Cu\") (net " << clkp_id
            << ") (uuid \"40899999-0000-4000-8000-000000000001\"))\n";
        arc_pcb_text.insert(arc_pcb_text.rfind(')'), arc.str());
    }
    const KiCadPcb arc_pcb = read_kicad_pcb(arc_pcb_text);

    XSignalDiscoverySpec cmc_disc;
    cmc_disc.source_component = "U1";
    cmc_disc.destination_component = "U2";
    cmc_disc.discover_diff_pairs = true;
    const auto cmc_res = discover_xsignals(arc_pcb, cmc_disc);
    REQUIRE(cmc_res.xsignals.size() == 2);
    CHECK_FALSE(cmc_res.xsignals[0].diff_pair_name.empty());

    // Omitted in_pin/out_pin on 4-pin CMC + empty series_components auto-traverse.
    XSignalSpec cmc_omit;
    cmc_omit.name = "CMC_OMIT";
    cmc_omit.start_pin = "U1-1";
    cmc_omit.end_pin = "U2-1";
    cmc_omit.series_components.push_back({"L1", "common_mode_choke", "", "", 2.0});
    XSignalSpec cmc_auto;
    cmc_auto.name = "CMC_AUTO";
    cmc_auto.start_pin = "U1-2";
    cmc_auto.end_pin = "U2-2";
    const auto cmc_rep = audit_xsignals(arc_pcb, {cmc_omit, cmc_auto});
    REQUIRE(cmc_rep.xsignals.size() == 2);
    CHECK(cmc_rep.xsignals[0].connected);
    CHECK(cmc_rep.xsignals[0].total_length_mm > 76.0);
    CHECK(cmc_rep.xsignals[1].connected);

    // 2-pin omitted in_pin/out_pin + empty tune_xsignals + length-based group & min_delay_ps floor tuning.
    const KiCadPcb fx = read_kicad_pcb(build_item408_four_layer_fixture(false));
    XSignalSpec omit2;
    omit2.name = "SE_OMIT2";
    omit2.start_pin = "U1-1";
    omit2.end_pin = "U2-1";
    omit2.series_components.push_back({"R1", "", "", "", 1.5});
    const auto omit2_rep = audit_xsignals(fx, {omit2});
    REQUIRE(omit2_rep.xsignals.size() == 1);
    CHECK(omit2_rep.xsignals[0].connected);

    const auto empty_tune = tune_xsignals(fx, XSignalConfig{});
    CHECK(empty_tune.ok);

    XSignalConfig disconnected;
    XSignalDiscoverySpec missing;
    missing.source_pins = {"U1-1"};
    missing.destination_pins = {"U2-2"};
    disconnected.discoveries.push_back(missing);
    const auto no_path = tune_xsignals(fx, disconnected);
    CHECK_FALSE(no_path.ok);
    CHECK_FALSE(no_path.all_matched);
    CHECK_FALSE(no_path.modified);
    CHECK(no_path.after_audit.status == "unassessed");
    UnifiedAuditOptions unknown;
    unknown.board_audit.xsignal_options.discoveries = disconnected.discoveries;
    const auto incomplete = run_unified_board_audit(fx, nullptr, unknown);
    CHECK(incomplete.verdict.verdict == BoardVerdict::Incomplete);
    CHECK(incomplete.verdict.exit_code == kExitPartial);

    XSignalGroupSpec missing_member;
    missing_member.name = "BUS";
    missing_member.xsignal_names = {omit2.name, "ABSENT"};
    CHECK(audit_xsignals(fx, {omit2}, {missing_member}).status == "unassessed");
    auto missing_mate = omit2;
    missing_mate.polarity = XSignalPolarity::Positive;
    missing_mate.mate_xsignal = "ABSENT";
    CHECK(audit_xsignals(fx, {missing_mate}).status == "unassessed");
    missing_mate.polarity = XSignalPolarity::Negative;
    CHECK(audit_xsignals(fx, {missing_mate}).status == "unassessed");

    // Length-based group tuning (tolerance_mm without tolerance_ps) + independent min_delay_ps floor.
    XSignalSpec lg0;
    lg0.name = "LG0";
    lg0.group_name = "LEN_ONLY";
    lg0.start_pin = "U1-4";
    lg0.end_pin = "U2-4";
    lg0.series_components.push_back({"R2", "resistor", "1", "2", 1.0});
    XSignalSpec lg1;
    lg1.name = "LG1";
    lg1.group_name = "LEN_ONLY";
    lg1.start_pin = "U1-5";
    lg1.end_pin = "U2-5";
    lg1.series_components.push_back({"R3", "resistor", "1", "2", 1.0});
    XSignalSpec min_del_xs = omit2;
    min_del_xs.name = "SE_MIN_DEL";
    min_del_xs.budget.min_delay_ps = 495.0;
    XSignalGroupSpec len_only_grp;
    len_only_grp.name = "LEN_ONLY";
    len_only_grp.xsignal_names = {"LG0", "LG1"};
    len_only_grp.tolerance_mm = 0.5;
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_track_width_um = 120.0;
    XSignalConfig len_cfg;
    len_cfg.xsignals = {lg0, lg1, min_del_xs};
    len_cfg.groups = {len_only_grp};
    const auto len_tune = tune_xsignals(fx, len_cfg, &rules);
    CHECK(len_tune.ok);
    CHECK(len_tune.after_audit.status == "pass");

    // 4. Exercise diff_pair_tuner.cpp layer_ps_per_um StackupDelayModel fallback on a pair without ref planes.
    DiffPairIntent dp_no_ref;
    dp_no_ref.name = "DP_A";
    dp_no_ref.net_p = "DP_A_P";
    dp_no_ref.net_n = "DP_A_N";
    dp_no_ref.budgets.skew_limit_ps = 1.0;
    DiffPairTuneOptions dp_topt;
    const auto dp_tres = tune_diff_pair_skew(fx, dp_no_ref, &rules, dp_topt);
    CHECK(dp_tres.pair_name == "DP_A");

    // 5. Exercise cli.cpp --plan xsignals fallback in --audit-only and missing --xsignals file error.
    const fs::path tmp_dir = fs::temp_directory_path() /
        ("hr_item408_cli_extra_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(tmp_dir));
    const fs::path pcb_p = tmp_dir / "board.kicad_pcb";
    const fs::path plan_p = tmp_dir / "plan.json";
    const fs::path audit_p = tmp_dir / "audit.json";
    {
        std::ofstream f(pcb_p, std::ios::binary);
        f << build_item408_four_layer_fixture(false);
    }
    {
        RoutingPlan pl = make_default_autoroute_plan();
        pl.xsignals.push_back(omit2);
        std::ofstream f(plan_p, std::ios::binary);
        f << serialize_routing_plan_json(pl);
    }
    {
        std::ostringstream out_s, err_s;
        CHECK(run_cli({"--pcb-in", pcb_p.string(), "--plan", plan_p.string(),
                       "--audit-json", audit_p.string()}, out_s, err_s) == 0);
        CHECK(fs::exists(audit_p));
    }
    {
        std::ostringstream out_s, err_s;
        CHECK(run_cli({"--pcb-in", pcb_p.string(), "--xsignals", (tmp_dir / "does_not_exist.json").string()},
                      out_s, err_s) != 0);
    }
    CHECK(fs::remove_all(tmp_dir) > 0);
}

TEST_CASE("xsignal: escaped names, canonical zeros and invalid discovery delays", "[xsignal]") {
    XSignalConfig cfg;
    std::vector<std::string> errors;
    REQUIRE(parse_xsignal_config_json(R"({
        "xsignals":[{"name":"CLK\u002b\b\f","start_pin":"U1-1","end_pin":"U2-1"}],
        "groups":[{"name":"G","xsignals":["CLK\u002b\b\f"]}],
        "discoveries":[{"source_component":"U1","destination_component":"U2"}]
    })", cfg, errors));
    auto& xs = cfg.xsignals.at(0);
    CHECK(xs.name == "CLK+\b\f");
    xs.start_package_delay_ps = -0.0;
    xs.budget.min_length_mm = -0.0;
    cfg.groups.at(0).tolerance_ps = -0.0;
    auto& disc = cfg.discoveries.at(0);
    disc.component_delays_ps["R1"] = -0.0;
    disc.package_delays_ps["U1-1"] = -0.0;
    const auto json = serialize_xsignal_config_json(cfg);
    CHECK(json.find(": -0") == std::string::npos);
    CHECK(decode_xsignal_property(encode_xsignal_property(xs)) == xs);
    XSignalConfig copy;
    REQUIRE(parse_xsignal_config_json(json, copy, errors));
    CHECK(copy.xsignals == cfg.xsignals);
    CHECK(copy.groups == cfg.groups);
    CHECK(copy.discoveries == cfg.discoveries);
    CHECK_FALSE(parse_xsignal_config_json(R"({"groups":[{"name":"\ud800"}]})", copy, errors));
    errors.clear();
    CHECK_FALSE(parse_xsignal_config_json(
        R"({"xsignals":[{"name":"A","start_pin":"U1-1","end_pin":"U2-1","series_components":[""]}]})", copy, errors));
    errors.clear();
    CHECK_FALSE(parse_xsignal_config_json(
        R"({"xsignals":[{"name":"A","start_pin":"U1-1","end_pin":"U2-1","min_delay_ps":2,"max_delay_ps":1}]})",
        copy, errors));

    const auto invalid = parse_routing_plan_json(R"({
        "schema_version":1,"stages":[{"id":"r","stage":"route"}],
        "xsignal_discoveries":[{"source_component":"U1","destination_component":"U2",
            "component_delays_ps":{"R1":-1},"package_delays_ps":{"U1-1":-2}}]
    })");
    REQUIRE_FALSE(invalid.ok);
    for (const auto* key : {"component_delays_ps.R1", "package_delays_ps.U1-1"}) {
        CHECK(std::any_of(invalid.errors.begin(), invalid.errors.end(), [&](const auto& e) {
            return e.path.find(key) != std::string::npos;
        }));
    }
}

TEST_CASE("xsignal: reject the wrong series direction before changing copper", "[xsignal]") {
    const auto pcb = read_kicad_pcb(build_item408_four_layer_fixture());
    XSignalConfig cfg;
    auto& xs = cfg.xsignals.emplace_back();
    xs.name = "SE_PATH";
    xs.start_pin = "U1-1";
    xs.end_pin = "U2-1";
    xs.series_components.push_back({"R1", "resistor", "2", "1", 1.5});
    const auto result = tune_xsignals(pcb, cfg);
    CHECK_FALSE(result.ok);
    CHECK_FALSE(result.modified);
    CHECK(result.before_audit.status == "unassessed");
    CHECK(result.tuned_pcb_text == pcb.serialize());
    xs.end_pin = "U1.1";
    CHECK(audit_xsignals(pcb, cfg.xsignals).status == "unassessed");
    const auto model = StackupDelayModel::build(pcb);
    CHECK(model.via_gap_len_um_and_delay_ps(std::numeric_limits<int>::max()).first == 0.0);
    FourLayerBuilder bare;
    bare.include_stackup = false;
    const auto fallback = StackupDelayModel::build(read_kicad_pcb(bare.build()));
    REQUIRE(fallback.used_fallback);
    for (int layer : {0, 1}) {
        CHECK(dielectric_ps_per_mm(fallback.track_effective_er(layer, 200.0)) ==
              Catch::Approx(fallback.track_ps_per_mm(layer, 200.0)));
    }
}

TEST_CASE("xsignal: audit and tuner use the same arc centerline and group limits", "[xsignal]") {
    FourLayerBuilder board;
    board.add_ic_column("U1", 10, {{20, "SIG"}});
    board.add_ic_column("U2", 14, {{20, "SIG"}});
    auto text = board.build();
    text.insert(text.rfind(')'), R"pcb((arc (start 10 20) (mid 12 18) (end 14 20)
        (width 0.2) (layer "F.Cu") (net 1)))pcb");
    const auto pcb = read_kicad_pcb(text);
    REQUIRE(pcb.arcs.size() == 1);
    XSignalConfig cfg;
    auto& xs = cfg.xsignals.emplace_back();
    xs.start_pin = "U1-1";
    xs.end_pin = "U2-1";
    xs.name = "ARC";
    xs.budget.group_tolerance_mm = 0.01;
    auto& group = cfg.groups.emplace_back();
    group.name = "G";
    group.xsignal_names = {xs.name};
    group.target_length_mm = 7.0;
    group.tolerance_mm = 1.0;
    auto audit = audit_xsignals(pcb, cfg.xsignals, cfg.groups);
    REQUIRE(audit.xsignals.size() == 1);
    CHECK(audit.xsignals.front().copper_length_mm == Catch::Approx(pcb.arcs.front().length_um() / 1000.0));
    REQUIRE(audit.groups.size() == 1);
    CHECK(audit.groups.front().tolerance_mm == 0.01);
    CHECK(audit.status == "fail");
    CHECK_FALSE(tune_xsignals(pcb, cfg).ok);
    group.target_length_mm = audit.xsignals.front().total_length_mm;
    CHECK(audit_xsignals(pcb, cfg.xsignals, cfg.groups).status == "pass");
    group.target_delay_ps = 0.0;
    group.tolerance_ps = 0.1;
    CHECK(audit_xsignals(pcb, cfg.xsignals, cfg.groups).status == "fail");
}

TEST_CASE("xsignal: invalid board properties and unresolved explicit pins stop tuning", "[xsignal]") {
    auto pcb = read_kicad_pcb(build_item408_four_layer_fixture());
    XSignalConfig cfg;
    auto& disc = cfg.discoveries.emplace_back();
    disc.source_component = "U1-999";
    disc.destination_component = "U2";
    CHECK_FALSE(tune_xsignals(pcb, cfg).ok);
    disc.source_pins = {"U1-1", "U1-999"};
    CHECK_FALSE(tune_xsignals(pcb, cfg).ok);
    disc.source_pins.pop_back();
    disc.max_series_hops = 33;
    CHECK_FALSE(tune_xsignals(pcb, cfg).ok);
    disc.max_series_hops = 6;
    pcb.properties.push_back({"hyperroute.xsignal.bad", "{"});
    pcb.properties.push_back({"hyperroute.xsignal_group.bad", "[]"});
    const auto invalid = tune_xsignals(pcb, cfg);
    CHECK_FALSE(invalid.ok);
    CHECK_FALSE(invalid.modified);
    CHECK(invalid.before_audit.status == "unassessed");
    CHECK(invalid.warnings.size() == 2);
    CHECK_FALSE(route_xsignal_diff_pairs(pcb, cfg, KiCadDesignRules{}, true).ok);
}

TEST_CASE("802 calibrated TDR maps the same copper for the CLI and inspector", "[802]") {
    krtest::TdrFiles files;
    const auto board = read_kicad_pcb_file(files.board.string());
    auto inspect = [&] { return inspect_tdr(board, files.request, files.paths); };
    const auto view = inspect();
    const auto& samples = view.profile.samples;
    REQUIRE_FALSE(samples.empty());
    CHECK(samples.front().location->point.object_uuid == "launch");
    CHECK(samples.back().location->point.object_uuid == "load");
    CHECK(samples.back().synthetic_ohm < 45);
    const auto& peak = *std::max_element(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
        return a.synthetic_ohm < b.synthetic_ohm;
    });
    CHECK(peak.synthetic_ohm > 100);
    CHECK(samples.at(160).measured_ohm.value() == 67);
    for (const auto* s : {&peak, &samples.at(160)}) {
        const auto& loc = s->location.value();
        CHECK(loc.point.layer == "F.Cu");
        CHECK(loc.point.object_uuid == "track");
        CHECK(loc.point.x_mm == 15);
        CHECK(loc.point.y_mm == 5);
        CHECK(std::abs(loc.distance_mm - 10) <= loc.resolution_mm);
        CHECK(loc.resolution_mm <= 1.5);
        CHECK(loc.velocity_error_mm == Catch::Approx(.05 * loc.distance_mm));
    }
    CHECK(samples.at(80).location->point.x_mm == Catch::Approx(10.14).margin(.02));
    GuiOptionState state;
    state.set_string("tdr_net", files.request.string());
    REQUIRE(gui_has_validation_errors(gui_validate_state(state)));
    state.set_string("pcb_in", files.board.string());
    state.set_string("xsignals", files.paths.string());
    REQUIRE_FALSE(gui_has_validation_errors(gui_validate_state(state)));
    const auto args = gui_build_cli_args(state);
    const auto expected = tdr_json(view);
    CHECK(expected.find(R"("measured_ohm":67)") != std::string::npos);
    CHECK(expected.find(R"("measured_ohm":null)") != std::string::npos);
    for (auto count : {"1", "4"}) {
        auto cmd = args;
        cmd.insert(cmd.end(), {"--threads", count});
        std::ostringstream out, err;
        const int rc = run_cli(cmd, out, err);
        INFO(err.str());
        REQUIRE(rc == 0);
        CHECK((out.str() == expected));
    }
    for (const auto& cmd : std::vector<std::vector<std::string>>{
            {"--tdr-net"}, {"--tdr-net", "test"}, {"--tdr-net", "test", "--pcb-in", "missing.kicad_pcb"},
            {"--tdr-net", "test", "--pcb-in", "x", "--threads", "0"},
            {"--tdr-net", "test", "--pcb-in", "x", "--output", "ignored.ses"}}) {
        std::ostringstream out, err;
        CHECK(run_cli(cmd, out, err) != 0);
        CHECK(out.str().empty());
        CHECK_FALSE(err.str().empty());
    }

    const std::string request = R"({"schema_version":1,"name":"CLK","planes":["B.Cu"],
        "rise_ps":20,"levels":"20-80","shape":"raised_cosine","reference_ohm":50,
        "load_ohm":50,"material_reference_hz":1e9,"velocity_uncertainty_fraction":0.04,)";
    std::ofstream(files.dir / "match.s2p") << "# GHz S RI R 50\n0 0 0 1 0 1 0 0 0\n400 0 0 1 0 1 0 0 0\n";
    std::ofstream(files.dir / "s11.csv") << "ghz,s11_re,s11_im\n0,0,0\n400,0,0\n";
    std::ofstream(files.request) << request << R"("capture":"s11.csv","plane_offset_ps":0,
        "blocks":[{"uuid":"launch","fixture":"match.s2p","open_stub_ps":1}]})";
    const auto s11 = inspect();
    CHECK(s11.profile.rise_10_90_ps == Catch::Approx(30.4));
    CHECK(s11.profile.samples.at(20).measured_ohm.value() == Catch::Approx(50));
    CHECK(tdr_json(s11).find("raised_cosine") != std::string::npos);
    for (auto bad : {"time_ps,z_ohm\n-1,50\n20,50", "time_ps,z_ohm\n0,-1\n10,50",
                     "time_ps,z_ohm\n400,50\n450,50", "ghz,s11_re,s11_im\n0,0,0\n400,1,1"}) {
        std::ofstream(files.dir / "s11.csv") << bad;
        CHECK_THROWS(inspect());
    }
    for (auto bad : {R"("blocks":[{"uuid":"missing"}]})", R"("blocks":[{"uuid":"track","offset_mm":21}]})",
                     R"("blocks":[{"uuid":"track","fixture":"wrong.s4p"}]})", R"("plane_offset_ps":4})"}) {
        std::ofstream(files.request) << request << bad;
        CHECK_THROWS(inspect());
    }
    std::ofstream(files.paths) << "{}!";
    CHECK_THROWS(inspect());
}

TEST_CASE("802 differential series paths traverse each via gap and a four-port fixture", "[802]") {
    krtest::TdrFiles files;
    FourLayerBuilder b;
    b.add_ic_column("U1", 5, {{10, "DP_A_P"}, {11, "DP_A_N"}});
    b.add_ic_column("U2", 45, {{10, "DP_B_P"}, {11, "DP_B_N"}});
    XSignalConfig config;
    for (int leg : {0, 1}) {
        const std::string suffix = leg ? "_N" : "_P";
        const std::string part = leg ? "C2" : "C1";
        const std::string in = "DP_A" + suffix, out = "DP_B" + suffix;
        const double y = 10 + leg;
        b.add_two_pin(part, "100nF", 15, y, in, out);
        b.add_seg(5, y, 14.2, y, .2, "F.Cu", in);
        b.add_seg(15.8, y, 20, y, .2, "F.Cu", out);
        b.add_via(20, y, out);
        b.add_seg(20, y, 35, y, .2, "B.Cu", out);
        b.add_via(35, y, out);
        b.add_seg(35, y, 45, y, .2, "F.Cu", out);
        auto& path = config.xsignals.emplace_back();
        path.name = in;
        path.polarity = leg ? XSignalPolarity::Negative : XSignalPolarity::Positive;
        path.diff_pair_name = "DP";
        path.start_pin = leg ? "U1-2" : "U1-1";
        path.end_pin = leg ? "U2-2" : "U2-1";
        path.series_components.push_back({part, "capacitor", "1", "2", 8.});
    }
    const auto pcb = read_kicad_pcb(b.build());
    std::ofstream(files.paths) << serialize_xsignal_config_json(config);
    const auto& via = pcb.vias.front();
    const auto& cap = pcb.footprints.at(2).pads.front();
    const std::string through = " 0 0 0 0 1 0 0 0  0 0 0 0 0 0 1 0  1 0 0 0 0 0 0 0  0 0 1 0 0 0 0 0\n";
    std::ofstream(files.dir / "part.s4p") << "# GHz S RI R 45\n0" << through << "400" << through;
    std::ofstream(files.request) << R"({"schema_version":1,"name":"DP_A_P","planes":["In1.Cu","In2.Cu"],
        "rise_ps":15,"levels":"10-90","shape":"gaussian","reference_ohm":90,"load_ohm":90,
        "material_reference_hz":1e9,"velocity_uncertainty_fraction":0.03,"blocks":[{"uuid":")"
        << cap.uuid << R"(","fixture":"part.s4p"},{"uuid":")" << via.uuid << R"(","shunt_pf":0.35}]})";
    const auto view = inspect_tdr(pcb, files.request, files.paths);
    REQUIRE(view.differential);
    bool back = false, found = false;
    for (const auto& s : view.profile.samples) {
        const auto& p = s.location->point;
        back |= p.layer == "B.Cu" && p.x_mm > 25 && p.x_mm < 30;
        found |= p.object_uuid == via.uuid && p.x_mm == 20 && p.y_mm == 10;
    }
    CHECK(back);
    CHECK(found);
    CHECK(view.profile.samples.back().location->point.x_mm == 45);
    config.xsignals.pop_back();
    std::ofstream(files.paths) << serialize_xsignal_config_json(config);
    CHECK_THROWS(inspect_tdr(pcb, files.request, files.paths));
}
