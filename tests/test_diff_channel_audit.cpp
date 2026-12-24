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
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() /
               ("kr_ch189_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream os(p, std::ios::binary | std::ios::trunc);
        os.write(content.data(), static_cast<std::streamsize>(content.size()));
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

std::string read_text(const std::string& p) {
    std::ifstream is(p, std::ios::binary);
    std::ostringstream ss;
    ss << is.rdbuf();
    return ss.str();
}

struct PadEntry {
    std::string ref;
    std::string pin;
    double x_mm = 0.0;
    double y_mm = 0.0;
    std::string layer = "F.Cu";
    std::string net;
    std::optional<double> die_delay_ps;
};

struct SegEntry {
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    double w_mm = 0.19;
    std::string layer = "F.Cu";
    std::string net;
};

struct ViaEntry {
    double x = 0.0, y = 0.0;
    double size_mm = 0.45;
    double drill_mm = 0.20;
    std::string l0 = "F.Cu";
    std::string l1 = "B.Cu";
    std::string net;
};

struct ChannelBoardBuilder {
    bool include_stackup = true;
    bool include_in1_plane = true;
    bool unfilled_in1_zone = false;
    bool in1_void = false;
    double in1_void_x0 = 26.0;
    double in1_void_x1 = 30.0;
    bool include_in2_plane = true;
    std::vector<PadEntry> pads;
    std::vector<SegEntry> segs;
    std::vector<ViaEntry> vias;

    std::string build() const {
        std::ostringstream os;
        os << "(kicad_pcb\n";
        os << "  (version 20241229)\n";
        os << "  (generator \"hyperroute_test\")\n";
        os << "  (layers\n"
              "    (0 \"F.Cu\" signal)\n"
              "    (1 \"In1.Cu\" power)\n"
              "    (2 \"In2.Cu\" power)\n"
              "    (31 \"B.Cu\" signal)\n"
              "    (44 \"Edge.Cuts\" user)\n"
              "  )\n";
        os << "  (setup\n";
        if (include_stackup) {
            os << "    (stackup\n"
                  "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
                  "      (layer \"dielectric 1\" (type \"prepreg\") (thickness 0.20) (epsilon_r 4.4))\n"
                  "      (layer \"In1.Cu\" (type \"copper\") (thickness 0.0175))\n"
                  "      (layer \"dielectric 2\" (type \"core\") (thickness 1.10) (epsilon_r 4.4))\n"
                  "      (layer \"In2.Cu\" (type \"copper\") (thickness 0.0175))\n"
                  "      (layer \"dielectric 3\" (type \"prepreg\") (thickness 0.20) (epsilon_r 4.4))\n"
                  "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
                  "    )\n";
        }
        os << "  )\n";

        std::map<std::string, int> net_ids;
        net_ids[""] = 0;
        int next_net = 1;
        auto ensure_net = [&](const std::string& n) {
            if (!n.empty() && !net_ids.count(n)) net_ids[n] = next_net++;
        };
        ensure_net("GND");
        for (const auto& p : pads) ensure_net(p.net);
        for (const auto& s : segs) ensure_net(s.net);
        for (const auto& v : vias) ensure_net(v.net);

        std::vector<std::pair<int, std::string>> sorted_nets;
        for (const auto& [name, id] : net_ids) sorted_nets.emplace_back(id, name);
        std::sort(sorted_nets.begin(), sorted_nets.end());
        for (const auto& [id, name] : sorted_nets) {
            os << "  (net " << id << " \"" << name << "\")\n";
        }

        // Group pads by footprint ref deterministically.
        std::map<std::string, std::vector<const PadEntry*>> fp_pads;
        for (const auto& p : pads) fp_pads[p.ref].push_back(&p);
        for (const auto& [ref, plist] : fp_pads) {
            os << "  (footprint \"Test:FP\" (layer \"F.Cu\") (at 0 0)\n";
            os << "    (property \"Reference\" \"" << ref << "\")\n";
            for (const auto* p : plist) {
                const int nid = net_ids.at(p->net);
                os << "    (pad \"" << p->pin << "\" smd rect (at " << p->x_mm << " " << p->y_mm
                   << ") (size 0.30 0.30) (layers \"" << p->layer << "\") (net " << nid << " \"" << p->net << "\")";
                if (p->die_delay_ps) os << " (die_delay " << *p->die_delay_ps << ")";
                os << ")\n";
            }
            os << "  )\n";
        }

        for (const auto& s : segs) {
            os << "  (segment (start " << s.x0 << " " << s.y0 << ") (end " << s.x1 << " " << s.y1
               << ") (width " << s.w_mm << ") (layer \"" << s.layer << "\") (net " << net_ids.at(s.net) << "))\n";
        }
        for (const auto& v : vias) {
            os << "  (via (at " << v.x << " " << v.y << ") (size " << v.size_mm << ") (drill " << v.drill_mm
               << ") (layers \"" << v.l0 << "\" \"" << v.l1 << "\") (net " << net_ids.at(v.net) << "))\n";
        }

        auto emit_zone = [&](const std::string& layer, bool filled, bool with_void) {
            os << "  (zone (net " << net_ids.at("GND") << ") (net_name \"GND\") (layer \"" << layer
               << "\") (uuid \"zone-" << layer << "\")\n";
            os << "    (polygon (pts (xy 0 0) (xy 80 0) (xy 80 40) (xy 0 40)))\n";
            if (filled) {
                if (!with_void) {
                    os << "    (filled_polygon (layer \"" << layer
                       << "\") (pts (xy 0 0) (xy 80 0) (xy 80 40) (xy 0 40)))\n";
                } else {
                    os << "    (filled_polygon (layer \"" << layer << "\") (pts (xy 0 0) (xy " << in1_void_x0
                       << " 0) (xy " << in1_void_x0 << " 40) (xy 0 40)))\n";
                    os << "    (filled_polygon (layer \"" << layer << "\") (pts (xy " << in1_void_x1
                       << " 0) (xy 80 0) (xy 80 40) (xy " << in1_void_x1 << " 40)))\n";
                }
            }
            os << "  )\n";
        };

        if (include_in1_plane) emit_zone("In1.Cu", !unfilled_in1_zone, in1_void);
        if (include_in2_plane) emit_zone("In2.Cu", true, false);

        os << ")\n";
        return os.str();
    }
};

struct UsbcFixtureConfig {
    double leg0_p_extra_mm = 0.0;   // >0 makes P longer on leg 0
    double leg1_p_extra_mm = 0.0;   // >0 makes P longer on leg 1; <0 makes N longer
    double leg2a_p_extra_mm = 0.0;
    double leg2b_p_extra_mm = 0.0;
    bool plug_b_p_vias = false;     // 2 vias on P leg of plug_b (F.Cu -> B.Cu -> F.Cu)
    bool swap_after_ac_caps = false;
    bool swap_at_connector_a = false;
    bool esd_stub_t_branch = false;
    double esd_stub_mm = 2.2;
    bool esd_flow_through = false;
    bool dangling_stub_p = false;
    bool uncoupled_launch_excursion = false;
    double launch_width_mm = 0.19;  // 0.19 mm uncompensated vs ~0.25 mm compensated
    bool in1_void = false;
    bool unfilled_in1_zone = false;
    bool include_die_delay = false;
};

// Add a coupled horizontal leg from (x0, y_p) to (x1, y_p) with optional extra length on P or N
// using a clean vertical jog (detour length = 2 * jog_h).
void add_leg_tracks(ChannelBoardBuilder& b,
                    double x0,
                    double x1,
                    double y_p,
                    double y_n,
                    double p_extra_mm,
                    double w_mm,
                    const std::string& net_p,
                    const std::string& net_n,
                    const std::string& layer = "F.Cu") {
    const double xm = 0.5 * (x0 + x1);
    auto add_line_with_detour = [&](double y, double extra, double dir, const std::string& net) {
        if (std::abs(extra) <= 1e-6) {
            b.segs.push_back({x0, y, x1, y, w_mm, layer, net});
            return;
        }
        const double h = 0.5 * extra;
        b.segs.push_back({x0, y, xm - 1.0, y, w_mm, layer, net});
        b.segs.push_back({xm - 1.0, y, xm - 1.0, y + dir * h, w_mm, layer, net});
        b.segs.push_back({xm - 1.0, y + dir * h, xm + 1.0, y + dir * h, w_mm, layer, net});
        b.segs.push_back({xm + 1.0, y + dir * h, xm + 1.0, y, w_mm, layer, net});
        b.segs.push_back({xm + 1.0, y, x1, y, w_mm, layer, net});
    };
    if (p_extra_mm >= 0.0) {
        add_line_with_detour(y_p, p_extra_mm, -1.0, net_p);
        add_line_with_detour(y_n, 0.0, 1.0, net_n);
    } else {
        add_line_with_detour(y_p, 0.0, -1.0, net_p);
        add_line_with_detour(y_n, -p_extra_mm, 1.0, net_n);
    }
}

DiffChannelSpec make_usbc_channel_spec(bool model_all_pkg_delays = false) {
    DiffChannelSpec spec;
    spec.name = "USB3_TX";
    spec.net_class = "USB3_SS";
    spec.skew_budget_mm = 1.0;
    spec.skew_budget_ps = 10.0;
    spec.max_via_asymmetry = 0;
    spec.max_stub_mm = 1.5;
    spec.uncoupled_launch_limit_mm = 1.0;
    spec.target_impedance_ohm = 90.0;
    spec.impedance_tolerance_ohm = 9.0;
    spec.coupled_width_um = 190.0;
    spec.coupled_gap_um = 127.0;
    spec.gap_tolerance_um = 60.0;
    spec.min_ref_coverage_pct = 100.0;

    if (model_all_pkg_delays) {
        spec.source_package_delay_p_ps = 12.0;
        spec.source_package_delay_n_ps = 12.0;
        spec.load_package_delay_p_ps = 8.0;
        spec.load_package_delay_n_ps = 8.0;
    }

    spec.legs = {
        {"ic_to_caps", "SS_TX_P", "SS_TX_N", "U1.1", "C1.1", "U1.2", "C2.1", {}, {}},
        {"caps_to_mux", "SS_TX_AC_P", "SS_TX_AC_N", "C1.2", "U2.1", "C2.2", "U2.2", {}, {}},
        {"mux_to_usbc_a", "USBC_TX1_P", "USBC_TX1_N", "U2.5", "J1.A2", "U2.6", "J1.A3", {}, {}},
        {"mux_to_usbc_b", "USBC_TX2_P", "USBC_TX2_N", "U2.7", "J1.B2", "U2.8", "J1.B3", {}, {}},
    };

    DiffChannelSeriesComponentSpec caps;
    caps.id = "ac_caps";
    caps.kind = "series_passive";
    caps.p_in = "C1.1";
    caps.p_out = "C1.2";
    caps.n_in = "C2.1";
    caps.n_out = "C2.2";
    if (model_all_pkg_delays) {
        caps.package_delay_p_ps = 4.0;
        caps.package_delay_n_ps = 4.0;
    }
    spec.series_components = {caps};

    DiffChannelMuxStateSpec st_a;
    st_a.state = "plug_a";
    st_a.leg_ids = {"ic_to_caps", "caps_to_mux", "mux_to_usbc_a"};
    DiffChannelMuxMappingSpec ma;
    ma.ref = "U2";
    ma.p_in = "U2.1";
    ma.p_out = "U2.5";
    ma.n_in = "U2.2";
    ma.n_out = "U2.6";
    if (model_all_pkg_delays) {
        ma.package_delay_p_ps = 15.0;
        ma.package_delay_n_ps = 15.0;
    }
    st_a.mux_mappings = {ma};

    DiffChannelMuxStateSpec st_b;
    st_b.state = "plug_b";
    st_b.leg_ids = {"ic_to_caps", "caps_to_mux", "mux_to_usbc_b"};
    DiffChannelMuxMappingSpec mb;
    mb.ref = "U2";
    mb.p_in = "U2.1";
    mb.p_out = "U2.7";
    mb.n_in = "U2.2";
    mb.n_out = "U2.8";
    if (model_all_pkg_delays) {
        mb.package_delay_p_ps = 15.0;
        mb.package_delay_n_ps = 15.0;
    }
    st_b.mux_mappings = {mb};

    spec.mux_states = {st_a, st_b};
    return spec;
}

std::string build_usbc_channel_board(const UsbcFixtureConfig& cfg) {
    ChannelBoardBuilder b;
    b.in1_void = cfg.in1_void;
    b.unfilled_in1_zone = cfg.unfilled_in1_zone;

    // Coupled geometry: width = 0.19 mm, center-to-center = 0.317 mm (edge gap = 0.127 mm).
    constexpr double kW = 0.19;
    constexpr double kPitch = 0.317;
    constexpr double y0_p = 10.0;
    constexpr double y0_n = y0_p + kPitch;
    constexpr double y_b_p = 20.0;
    constexpr double y_b_n = y_b_p + kPitch;

    const std::optional<double> dd = cfg.include_die_delay ? std::optional<double>(6.0) : std::nullopt;

    // Leg 0 pads: U1 -> C1/C2
    b.pads.push_back({"U1", "1", 5.0, y0_p, "F.Cu", "SS_TX_P", dd});
    b.pads.push_back({"U1", "2", 5.0, y0_n, "F.Cu", "SS_TX_N", dd});
    b.pads.push_back({"C1", "1", 18.0, y0_p, "F.Cu", "SS_TX_P", std::nullopt});
    b.pads.push_back({"C2", "1", 18.0, y0_n, "F.Cu", "SS_TX_N", std::nullopt});

    // Leg 1 pads: C1.2/C2.2 -> U2.1/U2.2
    const std::string c1_out_net = cfg.swap_after_ac_caps ? "SS_TX_AC_N" : "SS_TX_AC_P";
    const std::string c2_out_net = cfg.swap_after_ac_caps ? "SS_TX_AC_P" : "SS_TX_AC_N";
    b.pads.push_back({"C1", "2", 20.0, y0_p, "F.Cu", c1_out_net, std::nullopt});
    b.pads.push_back({"C2", "2", 20.0, y0_n, "F.Cu", c2_out_net, std::nullopt});
    b.pads.push_back({"U2", "1", 34.0, y0_p, "F.Cu", "SS_TX_AC_P", std::nullopt});
    b.pads.push_back({"U2", "2", 34.0, y0_n, "F.Cu", "SS_TX_AC_N", std::nullopt});

    // Leg 2a pads: U2.5/U2.6 -> J1.A2/J1.A3 (0.5 mm fine-pitch connector J1 when uncoupled launch tested)
    const double j1_a3_y = cfg.uncoupled_launch_excursion ? (y0_p + 2.5) : y0_n;
    const std::string j1_a2_net = cfg.swap_at_connector_a ? "USBC_TX1_N" : "USBC_TX1_P";
    const std::string j1_a3_net = cfg.swap_at_connector_a ? "USBC_TX1_P" : "USBC_TX1_N";
    b.pads.push_back({"U2", "5", 38.0, y0_p, "F.Cu", "USBC_TX1_P", std::nullopt});
    b.pads.push_back({"U2", "6", 38.0, y0_n, "F.Cu", "USBC_TX1_N", std::nullopt});
    b.pads.push_back({"J1", "A2", 56.0, y0_p, "F.Cu", j1_a2_net, dd});
    b.pads.push_back({"J1", "A3", 56.0, j1_a3_y, "F.Cu", j1_a3_net, dd});
    // Add fine-pitch neighbor pad on J1 at 0.5 mm pitch so J1 classifies as fine-pitch.
    b.pads.push_back({"J1", "A1", 56.0, y0_p - 0.5, "F.Cu", "GND", std::nullopt});

    // Leg 2b pads: U2.7/U2.8 -> J1.B2/J1.B3
    b.pads.push_back({"U2", "7", 38.0, y_b_p, "F.Cu", "USBC_TX2_P", std::nullopt});
    b.pads.push_back({"U2", "8", 38.0, y_b_n, "F.Cu", "USBC_TX2_N", std::nullopt});
    b.pads.push_back({"J1", "B2", 56.0, y_b_p, "F.Cu", "USBC_TX2_P", dd});
    b.pads.push_back({"J1", "B3", 56.0, y_b_n, "F.Cu", "USBC_TX2_N", dd});

    // Leg 0 tracks
    add_leg_tracks(b, 5.0, 18.0, y0_p, y0_n, cfg.leg0_p_extra_mm, kW, "SS_TX_P", "SS_TX_N");

    // Leg 1 tracks
    if (!cfg.swap_after_ac_caps) {
        add_leg_tracks(b, 20.0, 34.0, y0_p, y0_n, cfg.leg1_p_extra_mm, kW, "SS_TX_AC_P", "SS_TX_AC_N");
    } else {
        // Crossed routing on PCB: C1.2 (SS_TX_AC_N) -> U2.2, C2.2 (SS_TX_AC_P) -> U2.1.
        b.segs.push_back({20.0, y0_p, 27.0, y0_p, kW, "F.Cu", "SS_TX_AC_N"});
        b.segs.push_back({27.0, y0_p, 27.0, y0_n, kW, "F.Cu", "SS_TX_AC_N"});
        b.segs.push_back({27.0, y0_n, 34.0, y0_n, kW, "F.Cu", "SS_TX_AC_N"});
        b.segs.push_back({20.0, y0_n, 25.0, y0_n, kW, "F.Cu", "SS_TX_AC_P"});
        b.segs.push_back({25.0, y0_n, 25.0, y0_p, kW, "F.Cu", "SS_TX_AC_P"});
        b.segs.push_back({25.0, y0_p, 34.0, y0_p, kW, "F.Cu", "SS_TX_AC_P"});
    }

    // Leg 2a tracks
    if (cfg.swap_at_connector_a) {
        b.segs.push_back({38.0, y0_p, 48.0, y0_p, kW, "F.Cu", "USBC_TX1_P"});
        b.segs.push_back({48.0, y0_p, 48.0, j1_a3_y, kW, "F.Cu", "USBC_TX1_P"});
        b.segs.push_back({48.0, j1_a3_y, 56.0, j1_a3_y, kW, "F.Cu", "USBC_TX1_P"});
        b.segs.push_back({38.0, y0_n, 46.0, y0_n, kW, "F.Cu", "USBC_TX1_N"});
        b.segs.push_back({46.0, y0_n, 46.0, y0_p, kW, "F.Cu", "USBC_TX1_N"});
        b.segs.push_back({46.0, y0_p, 56.0, y0_p, kW, "F.Cu", "USBC_TX1_N"});
    } else if (cfg.uncoupled_launch_excursion) {
        // Coupled until x=53.0 mm, then uncoupled 3.0 mm pad launch at J1 where N breaks away by 2.5 mm.
        b.segs.push_back({38.0, y0_p, 53.0, y0_p, kW, "F.Cu", "USBC_TX1_P"});
        b.segs.push_back({53.0, y0_p, 56.0, y0_p, cfg.launch_width_mm, "F.Cu", "USBC_TX1_P"});
        b.segs.push_back({38.0, y0_n, 53.0, y0_n, kW, "F.Cu", "USBC_TX1_N"});
        b.segs.push_back({53.0, y0_n, 53.0, j1_a3_y, cfg.launch_width_mm, "F.Cu", "USBC_TX1_N"});
        b.segs.push_back({53.0, j1_a3_y, 56.0, j1_a3_y, cfg.launch_width_mm, "F.Cu", "USBC_TX1_N"});
    } else {
        add_leg_tracks(b, 38.0, 56.0, y0_p, y0_n, cfg.leg2a_p_extra_mm, kW, "USBC_TX1_P", "USBC_TX1_N");
    }

    // Optional ESD pad on USBC_TX1_P
    if (cfg.esd_stub_t_branch) {
        b.pads.push_back({"D1", "1", 46.0, y0_p - cfg.esd_stub_mm, "F.Cu", "USBC_TX1_P", std::nullopt});
        b.segs.push_back({46.0, y0_p, 46.0, y0_p - cfg.esd_stub_mm, kW, "F.Cu", "USBC_TX1_P"});
    } else if (cfg.esd_flow_through) {
        // Flow-through ESD pad sits directly on the USBC_TX1_P trunk.
        b.pads.push_back({"D1", "1", 46.0, y0_p, "F.Cu", "USBC_TX1_P", std::nullopt});
    }
    if (cfg.dangling_stub_p) {
        b.segs.push_back({49.0, y0_p, 49.0, y0_p - 2.0, kW, "F.Cu", "USBC_TX1_P"});
    }

    // Leg 2b tracks
    if (cfg.plug_b_p_vias) {
        // P leg drops to B.Cu and returns to F.Cu (2 vias, 0 vias on N).
        b.segs.push_back({38.0, y_b_p, 44.0, y_b_p, kW, "F.Cu", "USBC_TX2_P"});
        b.vias.push_back({44.0, y_b_p, 0.45, 0.20, "F.Cu", "B.Cu", "USBC_TX2_P"});
        b.segs.push_back({44.0, y_b_p, 50.0, y_b_p, kW, "B.Cu", "USBC_TX2_P"});
        b.vias.push_back({50.0, y_b_p, 0.45, 0.20, "F.Cu", "B.Cu", "USBC_TX2_P"});
        b.segs.push_back({50.0, y_b_p, 56.0, y_b_p, kW, "F.Cu", "USBC_TX2_P"});
        b.segs.push_back({38.0, y_b_n, 56.0, y_b_n, kW, "F.Cu", "USBC_TX2_N"});
    } else {
        add_leg_tracks(b, 38.0, 56.0, y_b_p, y_b_n, cfg.leg2b_p_extra_mm, kW, "USBC_TX2_P", "USBC_TX2_N");
    }

    return b.build();
}

// The codes of one channel state. The JSON report must have the same codes.
std::set<std::string> json_finding_codes(const DiffChannelAuditReport& rep, std::size_t state = 0) {
    std::set<std::string> codes;
    const std::string json = format_diff_channel_report_json(rep);
    for (const auto& f : rep.states.at(state).findings) {
        codes.insert(f.kind);
        CHECK_THAT(json, ContainsSubstring("\"kind\":\"" + f.kind + "\""));
    }
    codes.erase("unmodeled_package_delay");  // Information only. The fixture gives no package delays.
    return codes;
}

}  // namespace

TEST_CASE("Multi-span USB-C channel distinguishes cumulative skew cancellation from compounding",
          "[diff_channel][diff_channel_audit]") {
    const DiffChannelSpec spec = make_usbc_channel_spec(/*model_all_pkg_delays=*/false);

    SECTION("opposing skews across AC caps cancel end-to-end") {
        UsbcFixtureConfig cfg;
        cfg.leg0_p_extra_mm = 0.80;
        cfg.leg1_p_extra_mm = -0.80;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        const auto& st_a = rep.states[0];
        CHECK(st_a.state == "plug_a");
        CHECK(st_a.complete);
        CHECK(st_a.legs.size() == 3);
        CHECK(st_a.legs[0].planar_mismatch_um == Approx(800.0).margin(1.0));
        CHECK(st_a.legs[1].planar_mismatch_um == Approx(-800.0).margin(1.0));
        CHECK(st_a.legs[2].planar_mismatch_um == Approx(0.0).margin(1.0));
        CHECK(st_a.end_to_end_planar_mismatch_um == Approx(0.0).margin(1.0));
        CHECK(st_a.sum_abs_leg_planar_mismatch_um == Approx(1600.0).margin(2.0));
        CHECK(st_a.skew_cancelled);
        CHECK(st_a.check_length_skew.status == CheckStatus::Pass);
        CHECK(st_a.check_delay_skew.status == CheckStatus::Pass);
        CHECK(st_a.check_via_balance.status == CheckStatus::Pass);
        CHECK(st_a.check_polarity.status == CheckStatus::Pass);
        CHECK(st_a.check_esd_stubs.status == CheckStatus::Pass);
        CHECK(st_a.check_uncoupled_launch.status == CheckStatus::Pass);
        CHECK(st_a.check_reference_coverage.status == CheckStatus::Pass);
        CHECK(st_a.overall_status == CheckStatus::Pass);
        CHECK(rep.overall_status == CheckStatus::Pass);
        CHECK(json_finding_codes(rep).empty());
    }

    SECTION("same-sign skews across legs compound and fail channel budget") {
        UsbcFixtureConfig cfg;
        cfg.leg0_p_extra_mm = 0.80;
        cfg.leg1_p_extra_mm = 0.80;
        cfg.leg2a_p_extra_mm = 0.40;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        const auto& st_a = rep.states[0];
        CHECK(st_a.end_to_end_planar_mismatch_um == Approx(2000.0).margin(2.0));
        CHECK_FALSE(st_a.skew_cancelled);
        CHECK(st_a.check_length_skew.status == CheckStatus::Fail);
        CHECK(st_a.overall_status == CheckStatus::Fail);
        bool saw_len_finding = false;
        for (const auto& f : st_a.findings) {
            if (f.kind == "channel_length_skew_exceeded") saw_len_finding = true;
        }
        CHECK(saw_len_finding);
    }
}

TEST_CASE("Plug-A vs Plug-B mux asymmetry, via barrels and explicit unmodeled package delay markers",
          "[diff_channel][diff_channel_audit]") {
    UsbcFixtureConfig cfg;
    cfg.plug_b_p_vias = true;
    const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));

    SECTION("unmodeled IC, passive and mux package delays are explicitly marked") {
        const DiffChannelSpec spec = make_usbc_channel_spec(/*model_all_pkg_delays=*/false);
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        const auto& st_a = rep.states[0];
        const auto& st_b = rep.states[1];

        CHECK(st_a.overall_status == CheckStatus::Pass);
        CHECK(st_a.vias_p == 0);
        CHECK(st_a.vias_n == 0);
        CHECK(st_a.via_asymmetry == 0);

        CHECK(st_b.state == "plug_b");
        CHECK(st_b.vias_p == 2);
        CHECK(st_b.vias_n == 0);
        CHECK(st_b.via_asymmetry == 2);
        CHECK(st_b.check_via_balance.status == CheckStatus::Fail);
        REQUIRE(st_b.end_to_end_barrel_included_mismatch_um.has_value());
        CHECK(*st_b.end_to_end_barrel_included_mismatch_um > 2500.0);
        CHECK(st_b.check_length_skew.status == CheckStatus::Fail);
        CHECK(st_b.overall_status == CheckStatus::Fail);
        CHECK(json_finding_codes(rep, 1).contains("channel_via_asymmetry"));
        CHECK(json_finding_codes(rep, 1).contains("channel_barrel_skew_exceeded"));
        CHECK_FALSE(json_finding_codes(rep, 1).contains("channel_length_skew_exceeded"));

        // Explicit unmodeled package delay markers for U1, ac_caps, U2, J1.
        CHECK(st_b.has_unmodeled_package_delay);
        CHECK(st_b.package_delay_status == "unmodeled_package_delay");
        CHECK(st_b.delay_scope == "pcb_copper_and_vias_only");
        bool saw_mux_unmodeled = false;
        bool saw_source_unmodeled = false;
        bool saw_series_unmodeled = false;
        bool saw_load_unmodeled = false;
        for (const auto& u : st_b.unmodeled_package_delays) {
            CHECK(u.code == "unmodeled_package_delay");
            if (u.role == "mux" && u.component == "U2") saw_mux_unmodeled = true;
            if (u.role == "source_ic" && u.component == "U1") saw_source_unmodeled = true;
            if (u.role == "series_passive" && u.component == "ac_caps") saw_series_unmodeled = true;
            if (u.role == "load_connector" && u.component == "J1") saw_load_unmodeled = true;
        }
        CHECK(saw_mux_unmodeled);
        CHECK(saw_source_unmodeled);
        CHECK(saw_series_unmodeled);
        CHECK(saw_load_unmodeled);

        const std::string json = format_diff_channel_report_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"package_delay_status\": \"unmodeled_package_delay\""));
        CHECK_THAT(json, ContainsSubstring("\"code\":\"unmodeled_package_delay\""));
        CHECK_THAT(json, ContainsSubstring("\"vias_p\": 2"));
        CHECK_THAT(json, ContainsSubstring("\"via_asymmetry\": 2"));
    }

    SECTION("modeled package delays mark package_delay_status complete") {
        UsbcFixtureConfig clean_cfg;
        clean_cfg.include_die_delay = true;
        const KiCadPcb clean_pcb = read_kicad_pcb(build_usbc_channel_board(clean_cfg));
        const DiffChannelSpec full_spec = make_usbc_channel_spec(/*model_all_pkg_delays=*/true);
        const DiffChannelAuditReport rep = inspect_diff_channel(clean_pcb, full_spec);
        REQUIRE(rep.states.size() == 2);
        CHECK_FALSE(rep.states[0].has_unmodeled_package_delay);
        CHECK(rep.states[0].package_delay_status == "complete");
        CHECK(rep.states[0].delay_scope == "pcb_plus_full_package");
        CHECK(rep.states[0].unmodeled_package_delays.empty());

        // Also test KiCad pad die_delay resolution without explicit spec endpoint delays.
        DiffChannelSpec die_spec = full_spec;
        die_spec.source_package_delay_p_ps.reset();
        die_spec.source_package_delay_n_ps.reset();
        die_spec.load_package_delay_p_ps.reset();
        die_spec.load_package_delay_n_ps.reset();
        const DiffChannelAuditReport die_rep = inspect_diff_channel(clean_pcb, die_spec);
        CHECK(die_rep.states[0].package_delay_status == "complete");
    }
}

TEST_CASE("Injected P/N polarity inversions are detected across series passives, muxes and connectors",
          "[diff_channel][diff_channel_audit]") {
    const DiffChannelSpec spec = make_usbc_channel_spec();

    SECTION("polarity swap across series AC coupling capacitors") {
        UsbcFixtureConfig cfg;
        cfg.swap_after_ac_caps = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        CHECK(rep.states[0].check_polarity.status == CheckStatus::Fail);
        CHECK(rep.states[0].end_to_end_polarity_inverted);
        CHECK(rep.states[0].polarity_inversions_count == 1);
        REQUIRE_FALSE(rep.states[0].polarity_events.empty());
        CHECK(rep.states[0].polarity_events[0].kind == "series_component_swap");
        CHECK(rep.states[0].polarity_events[0].location == "ac_caps");
        CHECK(json_finding_codes(rep).contains("channel_polarity_inversion"));
    }

    SECTION("polarity swap at USB-C connector pins") {
        UsbcFixtureConfig cfg;
        cfg.swap_at_connector_a = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        CHECK(rep.states[0].check_polarity.status == CheckStatus::Fail);
        CHECK(rep.states[0].end_to_end_polarity_inverted);
        CHECK(rep.states[0].polarity_inversions_count == 1);
        CHECK(rep.states[1].check_polarity.status == CheckStatus::Pass);
        CHECK_FALSE(json_finding_codes(rep, 1).contains("channel_polarity_inversion"));
    }

    SECTION("double swap across caps and connector reports both events and restored end polarity") {
        UsbcFixtureConfig cfg;
        cfg.swap_after_ac_caps = true;
        cfg.swap_at_connector_a = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        REQUIRE(rep.states.size() == 2);
        CHECK(rep.states[0].polarity_inversions_count == 2);
        CHECK_FALSE(rep.states[0].end_to_end_polarity_inverted);
        CHECK(rep.states[0].check_polarity.status == CheckStatus::Fail);
    }

    SECTION("mux polarity inversion and allow_polarity_inversion override") {
        DiffChannelSpec mux_swap_spec = make_usbc_channel_spec();
        mux_swap_spec.mux_states[1].mux_mappings[0].polarity_inverted = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board({}));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, mux_swap_spec);
        CHECK(rep.states[1].check_polarity.status == CheckStatus::Fail);
        CHECK(rep.states[1].polarity_inversions_count >= 1);

        mux_swap_spec.allow_polarity_inversion = true;
        const DiffChannelAuditReport allowed = inspect_diff_channel(pcb, mux_swap_spec);
        CHECK(allowed.states[1].check_polarity.status == CheckStatus::Pass);
    }
}

TEST_CASE("Channel transitions count each change in physical polarity once", "[diff_channel][diff_channel_audit]") {
    auto spec = make_usbc_channel_spec();
    auto& mux = spec.mux_states[0].mux_mappings[0];
    std::swap(mux.p_out, mux.n_out);
    UsbcFixtureConfig cfg;
    std::string expected_kind = "mux_swap";

    SECTION("A crossed mux restores polarity after a leg swap") {
        cfg.swap_after_ac_caps = true;
    }
    SECTION("A four-pin common-mode choke restores polarity after a leg swap") {
        cfg.swap_after_ac_caps = true;
        spec.series_components.push_back({"U2", "common_mode_choke", mux.p_in, mux.p_out,
                                          mux.n_in, mux.n_out, std::nullopt, std::nullopt});
        spec.mux_states[0].mux_mappings.clear();
        expected_kind = "series_component_swap";
    }
    SECTION("The mux inversion flag cancels the crossed output pins") {
        mux.polarity_inverted = true;
    }

    const auto rep = inspect_diff_channel(read_kicad_pcb(build_usbc_channel_board(cfg)), spec);
    const auto& state = rep.states.at(0);
    REQUIRE(state.complete);
    CHECK_FALSE(state.end_to_end_polarity_inverted);
    CHECK(state.legs.at(2).source_p == "U2.5");
    CHECK(state.polarity_inversions_count == (cfg.swap_after_ac_caps ? 2 : 0));
    REQUIRE(state.polarity_events.size() == (cfg.swap_after_ac_caps ? 2 : 0));
    if (cfg.swap_after_ac_caps) {
        CHECK(state.polarity_events[0].location == "ac_caps");
        CHECK(state.polarity_events[1].location == "U2");
        CHECK(state.polarity_events[1].kind == expected_kind);
    }
}

TEST_CASE("ESD pad contacts use the copper width and the connected path", "[diff_channel][diff_channel_audit]") {
    auto spec = make_usbc_channel_spec();
    spec.legs[2].esd_pads_p = {"D1.1"};
    UsbcFixtureConfig cfg;
    cfg.esd_stub_t_branch = true;
    auto pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
    const auto branch = std::find_if(pcb.segments.begin(), pcb.segments.end(), [](const auto& seg) {
        return seg.net_name == "USBC_TX1_P" && seg.start_um.x == seg.end_um.x;
    });
    REQUIRE(branch != pcb.segments.end());

    SECTION("The tap starts 80 um from the center of a 190 um trunk") {
        branch->start_um.y -= 80;
        // The end cap overlaps D1.1 by 45 um.
        branch->end_um.y += 200;
        const auto rep = inspect_diff_channel(pcb, spec);
        const auto& state = rep.states.at(0);
        REQUIRE(state.complete);
        const auto& stubs = state.legs.at(2).stubs;
        REQUIRE(stubs.size() == 1);
        CHECK(stubs[0].pad_ref == "D1.1");
        CHECK(stubs[0].stub_length_um == Approx(1920.0));
        CHECK(stubs[0].exceeds_limit);
        CHECK(state.check_esd_stubs.status == CheckStatus::Fail);
    }
    SECTION("The trunk edge touches the pad away from the centerline") {
        pcb.segments.erase(branch);
        for (auto& fp : pcb.footprints) {
            if (fp.reference == "D1") fp.pads.at(0).position_um.y = 9800;
        }
        const auto rep = inspect_diff_channel(pcb, spec);
        const auto& state = rep.states.at(0);
        CHECK(state.check_esd_stubs.status == CheckStatus::Pass);
        CHECK(state.legs.at(2).stubs.at(0).flow_through);
    }
    SECTION("An isolated trace to a declared pad fails both checks") {
        branch->start_um.y -= 500;
        const auto rep = inspect_diff_channel(pcb, spec);
        const auto& state = rep.states.at(0);
        CHECK_FALSE(state.complete);
        CHECK(state.check_connectivity.status == CheckStatus::Fail);
        CHECK(state.check_esd_stubs.status == CheckStatus::Fail);
        CHECK(state.stub_violations_count == 1);
        CHECK_THAT(state.legs.at(2).errors.at(0), ContainsSubstring("D1.1"));
        CHECK(state.legs.at(2).stubs.empty());
        const auto finding = std::find_if(state.findings.begin(), state.findings.end(), [](const auto& f) {
            return f.kind == "channel_esd_pad_disconnected" && f.component == "D1.1";
        });
        REQUIRE(finding != state.findings.end());
        CHECK_FALSE(finding->measured_value.has_value());
    }
    SECTION("An isolated pad on the net also fails without an explicit declaration") {
        spec.legs[2].esd_pads_p.clear();
        pcb.segments.erase(branch);
        const auto rep = inspect_diff_channel(pcb, spec);
        CHECK(rep.states.at(0).check_connectivity.status == CheckStatus::Fail);
        CHECK(rep.states.at(0).check_esd_stubs.status == CheckStatus::Fail);
    }
}

TEST_CASE("ESD T-stub 2.2 mm fails while 0 mm flow-through ESD pad passes", "[diff_channel][diff_channel_audit]") {
    const DiffChannelSpec spec = make_usbc_channel_spec();

    SECTION("2.2 mm T-branched ESD stub exceeds 1.5 mm limit") {
        UsbcFixtureConfig cfg;
        cfg.esd_stub_t_branch = true;
        cfg.esd_stub_mm = 2.2;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        DiffChannelSpec esd_spec = spec;
        esd_spec.legs[2].esd_pads_p = {"D1.1"};
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, esd_spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_esd_stubs.status == CheckStatus::Fail);
        CHECK(st_a.stub_violations_count == 1);
        CHECK(st_a.max_stub_um == Approx(2200.0).margin(5.0));
        REQUIRE(st_a.legs[2].stubs.size() == 1);
        CHECK(st_a.legs[2].stubs[0].pad_ref == "D1.1");
        CHECK_FALSE(st_a.legs[2].stubs[0].flow_through);
        CHECK(st_a.legs[2].stubs[0].exceeds_limit);
        CHECK(json_finding_codes(rep) == std::set<std::string>{"channel_esd_stub_exceeded"});
    }

    SECTION("0 mm flow-through ESD pad passes with flow_through=true") {
        UsbcFixtureConfig cfg;
        cfg.esd_flow_through = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_esd_stubs.status == CheckStatus::Pass);
        CHECK(st_a.stub_violations_count == 0);
        CHECK(json_finding_codes(rep).empty());
        CHECK(st_a.flow_through_pad_count == 1);
        CHECK(st_a.max_stub_um == Approx(0.0).margin(1.0));
        REQUIRE(st_a.legs[2].stubs.size() == 1);
        CHECK(st_a.legs[2].stubs[0].pad_ref == "D1.1");
        CHECK(st_a.legs[2].stubs[0].flow_through);
    }

    SECTION("2.0 mm dangling open stub fails stub audit") {
        UsbcFixtureConfig cfg;
        cfg.dangling_stub_p = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_esd_stubs.status == CheckStatus::Fail);
        REQUIRE(st_a.legs[2].stubs.size() == 1);
        CHECK(st_a.legs[2].stubs[0].kind == "dangling_stub");
        CHECK(st_a.legs[2].stubs[0].stub_length_um == Approx(2000.0).margin(5.0));
    }
}

TEST_CASE("Uncoupled fine-pitch pad launch impedance excursion and reference-plane coverage audit",
          "[diff_channel][diff_channel_audit]") {
    const DiffChannelSpec spec = make_usbc_channel_spec();

    SECTION("uncompensated 0.19 mm uncoupled fine-pitch pad launch fails") {
        UsbcFixtureConfig cfg;
        cfg.uncoupled_launch_excursion = true;
        cfg.launch_width_mm = 0.19;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_uncoupled_launch.status == CheckStatus::Fail);
        CHECK(st_a.uncompensated_launch_count >= 1);
        bool saw_j1_uncomp = false;
        for (const auto& ul : st_a.legs[2].uncoupled_launches) {
            if (ul.exceeds_limit) {
                saw_j1_uncomp = true;
                CHECK(ul.adjacent_component == "J1");
                CHECK(ul.near_fine_pitch_or_series);
                CHECK(ul.impedance_evaluated);
                CHECK_FALSE(ul.width_compensated);
                REQUIRE(ul.recommended_se_width_um.has_value());
                CHECK(*ul.recommended_se_width_um > 210.0);
                REQUIRE(ul.uncoupled_z_diff_ohm.has_value());
                CHECK(*ul.uncoupled_z_diff_ohm > 99.0);
            }
        }
        CHECK(saw_j1_uncomp);
        CHECK(json_finding_codes(rep).contains("uncompensated_uncoupled_launch"));
    }

    SECTION("width-compensated uncoupled pad launch passes") {
        // Compute exact single-ended 45 ohm width on F.Cu for this stackup.
        const KiCadPcb probe = read_kicad_pcb(build_usbc_channel_board({}));
        ImpedanceLayerGeometry geom;
        std::vector<std::string> missing;
        std::string refusal;
        REQUIRE(extract_layer_impedance_geometry(probe.stackup, "F.Cu", geom, missing, refusal));
        const ImpedanceInverseResult inv = solve_width_for_z0(geom, 45.0);
        REQUIRE(inv.ok);

        UsbcFixtureConfig cfg;
        cfg.uncoupled_launch_excursion = true;
        cfg.launch_width_mm = inv.solved_width_um / 1000.0;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_uncoupled_launch.status == CheckStatus::Pass);
        CHECK(st_a.uncompensated_launch_count == 0);
        CHECK_FALSE(json_finding_codes(rep).contains("uncompensated_uncoupled_launch"));
        bool saw_compensated = false;
        for (const auto& ul : st_a.legs[2].uncoupled_launches) {
            if (ul.length_um > 1000.0 && ul.width_compensated) saw_compensated = true;
        }
        CHECK(saw_compensated);
    }

    SECTION("reference-plane void reduces per-leg coverage and fails") {
        UsbcFixtureConfig cfg;
        cfg.in1_void = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_reference_coverage.status == CheckStatus::Fail);
        CHECK(st_a.ref_coverage_available);
        CHECK(st_a.ref_coverage_pct < 99.0);
        CHECK(st_a.legs[1].ref_coverage_pct < 80.0);
        CHECK(st_a.legs[1].ref_gap_count >= 2);
        CHECK(json_finding_codes(rep) == std::set<std::string>{"channel_reference_plane_gap"});
    }

    SECTION("a plane with two nets gives a split plane and no gap") {
        auto pcb = read_kicad_pcb(build_usbc_channel_board({}));
        CHECK(json_finding_codes(inspect_diff_channel(pcb, spec)).empty());
        const auto in1 = std::find_if(pcb.zones.begin(), pcb.zones.end(), [](const auto& z) { return z.on_layer("In1.Cu"); });
        REQUIRE(in1 != pcb.zones.end());
        auto other = *in1;
        other.net_name = "VCC";
        other.filled_polygons.at(0).net_name = "VCC";
        for (auto& p : in1->filled_polygons.at(0).pts_um) p.x = std::min(p.x, 28000.0);
        for (auto& p : other.filled_polygons.at(0).pts_um) p.x = std::max(p.x, 28000.0);
        pcb.zones.push_back(other);
        const auto rep = inspect_diff_channel(pcb, spec);
        CHECK(rep.states[0].check_reference_coverage.status == CheckStatus::Fail);
        CHECK(rep.states[0].legs[1].split_plane_crossings == 2);
        CHECK(json_finding_codes(rep) == std::set<std::string>{"channel_split_reference_plane"});
    }

    SECTION("unfilled zone flags unfilled_zones_present and fails reference coverage") {
        UsbcFixtureConfig cfg;
        cfg.unfilled_in1_zone = true;
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);

        const auto& st_a = rep.states[0];
        CHECK(st_a.check_reference_coverage.status == CheckStatus::Fail);
        CHECK(st_a.legs[0].unfilled_zones_present);
        CHECK(st_a.ref_coverage_pct == Approx(0.0).margin(0.1));
    }
}

TEST_CASE("RoutingPlan channels schema round-trips, validates strictly, and integrates with board_audit and CLI",
          "[diff_channel][diff_channel_audit][cli]") {
    RoutingPlan plan = make_default_autoroute_plan();
    plan.channels.push_back(make_usbc_channel_spec(/*model_all_pkg_delays=*/false));

    const std::string plan_json = serialize_routing_plan_json(plan);
    const PlanParseResult parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_routing_plan_json(parsed.plan) == plan_json);

    // Plugin serializer refuses plans with channels.
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);

    // Validation catches malformed channel definitions.
    {
        RoutingPlan bad = plan;
        bad.channels[0].mux_states[0].leg_ids.push_back("missing_leg");
        bad.channels[0].max_via_asymmetry = -1;
        bad.channels[0].max_stub_mm = -0.5;
        bad.channels[0].min_ref_coverage_pct = 120.0;
        const auto errs = validate_routing_plan(bad);
        CHECK(errs.size() >= 4);
    }
    {
        std::vector<DiffChannelSpec> chs;
        std::vector<std::string> errs;
        CHECK_FALSE(parse_diff_channel_specs_json("{\"schema_version\":1,\"unknown\":1,\"channels\":[]}", chs, errs));
        CHECK_FALSE(errs.empty());
        CHECK(parse_diff_channel_specs_json(plan_json, chs, errs));
        REQUIRE(chs.size() == 1);
        CHECK(chs[0] == plan.channels[0]);
    }

    TempDir td("cli");
    const std::string pcb_bytes = build_usbc_channel_board({});
    const std::string pcb_path = td.write("usbc.kicad_pcb", pcb_bytes);
    const std::string plan_path = td.write("plan.json", plan_json);
    const std::string rep_path = td.at("channel.json");
    const std::string audit_path = td.at("audit.json");

    auto run_args = [](const std::vector<std::string>& args) {
        std::ostringstream o, e;
        const int code = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
    };

    // 1. CLI --inspect-channel NAME --plan FILE to stdout (strictly read-only).
    {
        auto [code, out, err] = run_args({"--input", pcb_path, "--inspect-channel", "USB3_TX", "--plan", plan_path});
        INFO(err);
        CHECK(code == kExitOk);
        CHECK(read_text(pcb_path) == pcb_bytes);
        CHECK_THAT(out, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(out, ContainsSubstring("\"read_only\": true"));
        CHECK_THAT(out, ContainsSubstring("\"channel\": \"USB3_TX\""));
        CHECK_THAT(out, ContainsSubstring("\"state\": \"plug_a\""));
        CHECK_THAT(out, ContainsSubstring("\"state\": \"plug_b\""));
        CHECK_THAT(out, ContainsSubstring("\"package_delay_status\": \"unmodeled_package_delay\""));
        CHECK_THAT(out, ContainsSubstring("\"overall_status\": \"pass\""));
    }

    // 2. CLI --inspect-channel all --plan FILE --report FILE.
    {
        auto [code, out, err] = run_args(
            {"--input", pcb_path, "--inspect-channel", "all", "--plan", plan_path, "--report", rep_path});
        INFO(err);
        CHECK(code == kExitOk);
        CHECK_THAT(out, ContainsSubstring("inspected 1 channel(s)"));
        const std::string written = read_text(rep_path);
        CHECK_THAT(written, ContainsSubstring("\"channels\": ["));
        CHECK_THAT(written, ContainsSubstring("\"channel\": \"USB3_TX\""));
    }

    // 3. CLI --inspect-channel standalone JSON file (without --plan).
    {
        auto [code, out, err] = run_args({"--input", pcb_path, "--inspect-channel", plan_path});
        INFO(err);
        CHECK(code == kExitOk);
        CHECK_THAT(out, ContainsSubstring("\"channel\": \"USB3_TX\""));
    }

    // 4. Read-only file wrapper in diff_pair_inspector.cpp.
    {
        const DiffChannelAuditReport file_rep = inspect_diff_channel_file(pcb_path, plan.channels[0]);
        CHECK(file_rep.overall_status == CheckStatus::Pass);
        DiffPairInspectOptions no_rules_opt;
        no_rules_opt.load_companion_rules = false;
        const DiffChannelAuditReport no_rules_rep =
            inspect_diff_channel_file(pcb_path, plan.channels[0], no_rules_opt);
        CHECK(no_rules_rep.overall_status == CheckStatus::Pass);
        CHECK(read_text(pcb_path) == pcb_bytes);
    }

    // 5. Board audit integration (--pcb-in + --audit-board + --plan + --audit-json).
    {
        const KiCadPcb pcb = read_kicad_pcb(pcb_bytes);
        BoardAuditOptions bopt;
        bopt.channels = plan.channels;
        const BoardAuditReport brep = audit_board(pcb, nullptr, bopt);
        REQUIRE(brep.diff_channels.size() == 1);
        CHECK(brep.diff_channels[0].overall_status == CheckStatus::Pass);
        CHECK_THAT(format_board_audit_json(brep), ContainsSubstring("\"diff_channels\": ["));

        auto html_plan = plan;
        html_plan.channels[0].name = "USB<3>&TX";
        html_plan.channels[0].mux_states[0].state = "plug<a>";
        html_plan.channels[0].legs[2].esd_pads_p = {"D<1>.1"};
        const auto html_plan_path = td.write("html-plan.json", serialize_routing_plan_json(html_plan));
        const auto html_path = td.at("audit.html");
        auto [code, out, err] = run_args({"--pcb-in", pcb_path, "--audit-board", "--plan", html_plan_path,
                                         "--audit-json", audit_path, "--report-html", html_path});
        INFO(err);
        CHECK((code == kExitOk || code == 2 || code == 3));
        CHECK_THAT(read_text(audit_path), ContainsSubstring("\"diff_channels\": ["));
        const auto html = read_text(html_path);
        CHECK_THAT(html, ContainsSubstring("Differential channels"));
        CHECK_THAT(html, ContainsSubstring("USB&lt;3&gt;&amp;TX"));
        CHECK_THAT(html, ContainsSubstring("plug&lt;a&gt;"));
        CHECK_THAT(html, ContainsSubstring("plug_b"));
        CHECK_THAT(html, ContainsSubstring("Channel findings 1"));
        CHECK_THAT(html, ContainsSubstring("<td>ESD stubs</td><td>fail</td>"));
        CHECK_THAT(html, ContainsSubstring("D&lt;1&gt;.1"));
        CHECK(html.find("D<1>") == std::string::npos);
        CHECK(html.find("USB<3>") == std::string::npos);
        CHECK(html.find("No signal-integrity findings.") == std::string::npos);
    }

    // Item 351: the table of custom rules says which types change the audit of a channel.
    {
        const TempDir rules_dir("rules");
        const std::string board = rules_dir.write("usbc.kicad_pcb", pcb_bytes);
        auto open_gap = plan;
        open_gap.channels[0].coupled_gap_um.reset();
        const std::string open_plan = rules_dir.write("plan.json", serialize_routing_plan_json(open_gap));
        std::string messages;
        auto channel_result = [&](const std::string& constraint, const std::string& used_plan) {
            rules_dir.write("usbc.kicad_dru", "(rule \"r\" (constraint " + constraint + "))");
            const std::string json = rules_dir.at("audit.json");
            messages = std::get<2>(run_args({"--pcb-in", board, "--audit-board", "--plan", used_plan, "--audit-json", json}));
            const std::string text = read_text(json);
            const auto from = text.find("\"diff_channels\": [");
            REQUIRE(from != std::string::npos);
            int depth = 0;
            std::size_t to = text.find('[', from);
            do {
                depth += (text[to] == '[') - (text[to] == ']');
            } while (++to < text.size() && depth > 0);
            return text.substr(from, to - from);
        };
        const std::string base = channel_result("silk_clearance (min 1mm)", open_plan);
        const std::string fixed = channel_result("silk_clearance (min 1mm)", plan_path);
        // `max` is the limit of a requested gap, so it needs one. The tracks have a gap of 0.127 mm,
        // and the channel has a tolerance of 0.06 mm.
        CHECK((channel_result("diff_pair_gap (opt 3mm) (max 0.18mm)", open_plan) !=
               channel_result("diff_pair_gap (opt 3mm)", open_plan)));
        // The gap in the plan has priority over the rule.
        CHECK(channel_result("diff_pair_gap (opt 3mm)", plan_path) == fixed);
        CHECK_THAT(messages, ContainsSubstring("only a channel without coupled_gap_um in the plan uses this type"));
        channel_result("diff_pair_gap (opt 3mm)", open_plan);
        CHECK_THAT(messages, ContainsSubstring("audit applied diff_pair_gap in part"));
        for (const auto& row : kicad_rule_support_table()) {
            if (row.type == "disallow" || row.type == "zone_connection" || row.type == "via_span") continue;
            for (const char* arg : {"min", "opt", "max"}) {
                const std::string value = std::string(arg) == "max" ? "0.01mm" : "3mm";
                INFO(row.type << " " << arg);
                const auto& cell = row.cell(RuleStage::Audit);
                if (cell.applied.find(arg) != std::string_view::npos) continue;  // the audit test covers it
                if (row.type == "diff_pair_gap" && std::string(arg) == "max") continue;  // see above
                CHECK((channel_result(std::string(row.type) + " (" + arg + " " + value + ")", open_plan) != base) ==
                      (cell.feature == RuleFeature::Channels && cell.feature_applied.find(arg) != std::string_view::npos));
            }
        }
    }

    // A conflict must fail before either mode reads input or writes output.
    for (const auto& conflict : std::vector<std::vector<std::string>>{
             {"--inspect-diff-pair", "USB3_TX"}, {"--match-lengths", pcb_path}, {"--audit-board"},
             {"--pcb-in", pcb_path}, {"--pcb-out", rep_path}, {"--add-teardrops"}, {"--repair-hygiene"},
             {"--place", "all"}, {"--floorplan", plan_path}, {"--save-plan", rep_path}, {"--autoroute"},
             {"--inspect-gerber", pcb_path}, {"--cross-format-report", rep_path}, {"--report-html", rep_path},
             {"--inspect-channel", "all"}, {"--preflight"}, {"--plan-report", rep_path}}) {
        CAPTURE(conflict.front());
        for (bool first : {false, true}) {
            std::vector<std::string> args{"--input", pcb_path, "--inspect-channel", "USB3_TX", "--plan", plan_path};
            args.insert(first ? args.begin() : args.end(), conflict.begin(), conflict.end());
            const auto [code, out, err] = run_args(args);
            CHECK(code == kExitUsage);
            CHECK(out.empty());
            CHECK_THAT(err, ContainsSubstring("--inspect-channel"));
        }
    }
    CHECK(read_text(pcb_path) == pcb_bytes);

    // 6. CLI error handling.
    {
        const auto [dup_code, dup_out, dup_err] = run_args(
            {"--input", pcb_path, "--input", pcb_path, "--inspect-channel", plan_path});
        CHECK(dup_code == kExitUsage);
        CHECK_THAT(dup_err, ContainsSubstring("--input"));
        auto [c1, o1, e1] = run_args({"--inspect-channel", "USB3_TX", "--plan", plan_path});
        CHECK(c1 == kExitUsage);
        auto [c2, o2, e2] =
            run_args({"--input", pcb_path, "--output", td.at("out.ses"), "--inspect-channel", "USB3_TX", "--plan", plan_path});
        CHECK(c2 == kExitUsage);
        auto [c3, o3, e3] = run_args({"--input", pcb_path, "--inspect-channel", "NO_SUCH_CH", "--plan", plan_path});
        CHECK(c3 == kExitUsage);
        auto [c4, o4, e4] =
            run_args({"--input", pcb_path, "--inspect-channel", "USB3_TX", "--plan", plan_path, "--report", pcb_path});
        CHECK(c4 == kExitUsage);
    }
}

TEST_CASE("Channel audit edge cases: default state, implicit passives, missing stackup, open leg and delay failure",
          "[diff_channel][diff_channel_audit]") {
    SECTION("empty legs channel reports unavailable with warning") {
        DiffChannelSpec empty_spec;
        empty_spec.name = "EMPTY";
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board({}));
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, empty_spec);
        CHECK(rep.overall_status == CheckStatus::Unavailable);
        CHECK_FALSE(rep.warnings.empty());
    }

    SECTION("default state with implicit two-pin passives, colon/hyphen pins, and delay-only budget failure") {
        UsbcFixtureConfig cfg;
        cfg.leg0_p_extra_mm = 0.60;  // 0.60 mm <= 1.0 mm length budget, ~3.6 ps > 1.0 ps delay budget!
        const KiCadPcb pcb = read_kicad_pcb(build_usbc_channel_board(cfg));

        DiffChannelSpec spec;
        spec.name = "IMPLICIT_CAPS";
        spec.skew_budget_mm = 1.0;
        spec.skew_budget_ps = 1.0;
        spec.target_impedance_ohm = 90.0;
        spec.legs = {
            {"leg0", "SS_TX_P", "SS_TX_N", "U1:1", "C1:1", "U1-2", "C2-1", {}, {}},
            {"leg1", "SS_TX_AC_P", "SS_TX_AC_N", "C1.2", "U2.1", "C2.2", "U2.2", {}, {}},
        };
        const DiffChannelAuditReport rep = inspect_diff_channel(pcb, spec);
        REQUIRE(rep.states.size() == 1);
        CHECK(rep.states[0].state == "default");
        CHECK(rep.states[0].check_length_skew.status == CheckStatus::Pass);
        CHECK(rep.states[0].check_delay_skew.status == CheckStatus::Fail);
        CHECK(json_finding_codes(rep) == std::set<std::string>{"channel_delay_skew_exceeded"});
        CHECK(rep.states[0].has_unmodeled_package_delay);
    }

    SECTION("missing stackup marks delay unavailable and uses geometric fallback for uncoupled launch") {
        ChannelBoardBuilder b;
        b.include_stackup = false;
        b.pads = {
            {"U1", "1", 5.0, 10.0, "F.Cu", "P", std::nullopt},
            {"U1", "2", 5.0, 10.317, "F.Cu", "N", std::nullopt},
            {"J1", "1", 20.0, 10.0, "F.Cu", "P", std::nullopt},
            {"J1", "2", 20.0, 12.5, "F.Cu", "N", std::nullopt},
        };
        b.segs = {
            {5.0, 10.0, 17.0, 10.0, 0.19, "F.Cu", "P"},
            {17.0, 10.0, 20.0, 10.0, 0.19, "F.Cu", "P"},
            {5.0, 10.317, 17.0, 10.317, 0.19, "F.Cu", "N"},
            {17.0, 10.317, 17.0, 12.5, 0.19, "F.Cu", "N"},
            {17.0, 12.5, 20.0, 12.5, 0.19, "F.Cu", "N"},
        };
        DiffChannelSpec spec;
        spec.name = "NO_STACKUP";
        spec.coupled_width_um = 190.0;
        spec.uncoupled_launch_limit_mm = 1.0;
        spec.legs = {{"l0", "P", "N", "U1.1", "J1.1", "U1.2", "J1.2", {}, {}}};
        const DiffChannelAuditReport rep = inspect_diff_channel(read_kicad_pcb(b.build()), spec);
        REQUIRE(rep.states.size() == 1);
        CHECK_FALSE(rep.states[0].delay_available);
        CHECK(rep.states[0].check_delay_skew.status == CheckStatus::Unavailable);
        CHECK(rep.states[0].check_length_skew.status == CheckStatus::Unavailable);
        CHECK(rep.states[0].check_uncoupled_launch.status == CheckStatus::Fail);
    }

    SECTION("open leg and missing pad produce connectivity failure and unavailable downstream checks") {
        ChannelBoardBuilder b;
        b.pads = {
            {"U1", "1", 5.0, 10.0, "F.Cu", "P", std::nullopt},
            {"U1", "2", 5.0, 10.317, "F.Cu", "N", std::nullopt},
            {"J1", "1", 20.0, 10.0, "F.Cu", "P", std::nullopt},
            {"J1", "2", 20.0, 10.317, "F.Cu", "N", std::nullopt},
        };
        b.segs = {{5.0, 10.317, 20.0, 10.317, 0.19, "F.Cu", "N"}};  // P is open!
        DiffChannelSpec spec;
        spec.name = "OPEN_LEG";
        spec.legs = {{"l0", "P", "N", "U1.1", "J1.1", "U1.2", "J1.2", {}, {}}};
        const DiffChannelAuditReport rep = inspect_diff_channel(read_kicad_pcb(b.build()), spec);
        REQUIRE(rep.states.size() == 1);
        CHECK_FALSE(rep.states[0].complete);
        CHECK(rep.states[0].check_connectivity.status == CheckStatus::Fail);
        CHECK(rep.states[0].check_length_skew.status == CheckStatus::Unavailable);
        CHECK(rep.states[0].check_via_balance.status == CheckStatus::Unavailable);
        CHECK(rep.states[0].check_esd_stubs.status == CheckStatus::Unavailable);
        CHECK(rep.states[0].check_uncoupled_launch.status == CheckStatus::Unavailable);
        CHECK(json_finding_codes(rep) == std::set<std::string>{"channel_open_leg"});

        // Missing pad and missing leg id handling.
        spec.legs[0].load_p = "NO_PART.9";
        const DiffChannelAuditReport miss = inspect_diff_channel(read_kicad_pcb(b.build()), spec);
        CHECK_FALSE(miss.states[0].complete);
        CHECK_FALSE(miss.states[0].legs[0].errors.empty());

        DiffChannelSpec bad_leg_ref = spec;
        bad_leg_ref.mux_states.push_back({"bad", {"no_such_leg"}, {}});
        const DiffChannelAuditReport miss_leg = inspect_diff_channel(read_kicad_pcb(b.build()), bad_leg_ref);
        CHECK_FALSE(miss_leg.states[0].complete);
        CHECK_FALSE(miss_leg.states[0].legs[0].errors.empty());
    }

    SECTION("standalone single-channel and wrapper JSON parsing") {
        const std::string single_json = R"({
            "name": "PCIE_TX0",
            "net_class": "PCIE",
            "max_stub_mm": 1.2,
            "legs": [
                {"id": "l0", "net_p": "P", "net_n": "N", "source_p": "U1.1", "load_p": "C1.1",
                 "source_n": "U1.2", "load_n": "C2.1", "esd_pads_p": ["D1.1"], "esd_pads_n": ["D1.2"]}
            ],
            "series_components": [
                {"id": "caps", "kind": "common_mode_choke", "p_in": "C1.1", "p_out": "C1.2",
                 "n_in": "C2.1", "n_out": "C2.2"}
            ]
        })";
        std::vector<DiffChannelSpec> chs;
        std::vector<std::string> errs;
        REQUIRE(parse_diff_channel_specs_json(single_json, chs, errs));
        REQUIRE(chs.size() == 1);
        CHECK(chs[0].name == "PCIE_TX0");
        CHECK(chs[0].legs[0].esd_pads_p.size() == 1);
        CHECK(chs[0].series_components[0].kind == "common_mode_choke");

        const std::string wrap_json = "{\"schema_version\": 1, \"channels\": [" + single_json + "]}";
        REQUIRE(parse_diff_channel_specs_json(wrap_json, chs, errs));
        REQUIRE(chs.size() == 1);

        // Reject bad schema version and non-object JSON.
        CHECK_FALSE(parse_diff_channel_specs_json("{\"schema_version\": 9, \"channels\": []}", chs, errs));
        CHECK_FALSE(parse_diff_channel_specs_json("[]", chs, errs));
        CHECK_FALSE(parse_diff_channel_specs_json("{bad json", chs, errs));
    }

    SECTION("JSON serialization of findings, stubs, polarity events, warnings and strict parser errors") {
        // Format reports containing stubs, polarity events, warnings and partial package delays.
        UsbcFixtureConfig stub_cfg;
        stub_cfg.esd_stub_t_branch = true;
        stub_cfg.esd_stub_mm = 2.2;
        stub_cfg.swap_after_ac_caps = true;
        DiffChannelSpec partial_spec = make_usbc_channel_spec(/*model_all_pkg_delays=*/false);
        partial_spec.source_package_delay_p_ps = 5.0;
        partial_spec.source_package_delay_n_ps = 5.0;
        partial_spec.skew_budget_ps.reset();
        const DiffChannelAuditReport rep =
            inspect_diff_channel(read_kicad_pcb(build_usbc_channel_board(stub_cfg)), partial_spec);
        CHECK(rep.states[0].delay_scope == "pcb_plus_partial_package");
        CHECK(rep.states[0].check_delay_skew.status == CheckStatus::Unavailable);
        const std::string rep_json = format_diff_channel_report_json(rep);
        CHECK_THAT(rep_json, ContainsSubstring("\"pad_ref\":\"D1.1\""));
        CHECK_THAT(rep_json, ContainsSubstring("\"kind\":\"series_component_swap\""));
        CHECK_THAT(rep_json, ContainsSubstring("\"pos_mm\":["));

        DiffChannelSpec empty_spec;
        empty_spec.name = "WARN_EMPTY";
        const std::string empty_json =
            format_diff_channel_report_json(inspect_diff_channel(read_kicad_pcb(build_usbc_channel_board({})), empty_spec));
        CHECK_THAT(empty_json, ContainsSubstring("defines no legs"));

        // Full modeled package-delay RoutingPlan round-trip.
        RoutingPlan full_plan = make_default_autoroute_plan();
        full_plan.channels.push_back(make_usbc_channel_spec(/*model_all_pkg_delays=*/true));
        full_plan.channels[0].legs[2].esd_pads_p = {"D1.1"};
        full_plan.channels[0].legs[2].esd_pads_n = {"D1.2"};
        const std::string full_json = serialize_routing_plan_json(full_plan);
        const PlanParseResult fp = parse_routing_plan_json(full_json);
        REQUIRE(fp.ok);
        CHECK(fp.plan == full_plan);

        // Strict JSON parser error paths for channels schema.
        const std::vector<std::string> bad_jsons = {
            R"({"schema_version":1,"channels":"not-array","stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[123],"stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[{"name":"C","bad_key":1,"legs":"x","series_components":"x","mux_states":"x"}],"stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[{"name":"C","legs":[1,{"id":"a","bad":1}],"series_components":[1,{"bad":1}],"mux_states":[1,{"state":"s","bad":1,"mux_mappings":"x"}]}],"stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[{"name":"C","legs":[{"id":"a","source_p":"U1.1","load_p":"C1.1","source_n":"U1.2","load_n":"C2.1"}],"mux_states":[{"state":"s","leg_ids":["a"],"mux_mappings":[1,{"bad":1}]}]}],"stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[{"name":"","skew_budget_mm":-1,"skew_budget_ps":-1,"uncoupled_launch_limit_mm":-1,"target_impedance_ohm":0,"impedance_tolerance_ohm":0,"coupled_width_um":0,"coupled_gap_um":0,"gap_tolerance_um":0,"legs":[]}],"stages":[{"stage":"route"}]})",
            R"({"schema_version":1,"channels":[{"name":"DUP","legs":[{"id":"a","source_p":"bad","load_p":"bad","source_n":"bad","load_n":"bad"},{"id":"a","source_p":"U1.1","load_p":"C1.1","source_n":"U1.2","load_n":"C2.1"}],"series_components":[{"kind":"bogus","p_in":"bad"}],"mux_states":[{"state":"","leg_ids":[]},{"state":"s","leg_ids":["a"],"mux_mappings":[{"p_in":"bad"}]},{"state":"s","leg_ids":["a"]}]},{"name":"DUP","legs":[{"id":"x","source_p":"U1.1","load_p":"C1.1","source_n":"U1.2","load_n":"C2.1"}]}],"stages":[{"stage":"route"}]})",
        };
        for (const auto& bj : bad_jsons) {
            const auto r = parse_routing_plan_json(bj);
            CHECK_FALSE(r.ok);
            CHECK_FALSE(r.errors.empty());
        }

        // Additional CLI --inspect-channel paths (single --report, non-pcb, missing file, bad json).
        TempDir td("cli_extra");
        const std::string pcb_path = td.write("u.kicad_pcb", build_usbc_channel_board({}));
        const std::string plan_path = td.write("p.json", full_json);
        const std::string rep_path = td.at("single.json");
        const std::string bad_file = td.write("bad.json", "{bad");
        auto run_args = [](const std::vector<std::string>& args) {
            std::ostringstream o, e;
            const int code = run_cli(args, o, e);
            return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
        };
        auto [c1, o1, e1] =
            run_args({"--input", pcb_path, "--inspect-channel", "USB3_TX", "--plan", plan_path, "--report", rep_path});
        CHECK(c1 == kExitOk);
        CHECK_THAT(o1, ContainsSubstring("inspected channel USB3_TX"));
        auto [c2, o2, e2] = run_args({"--input", td.write("x.dsn", ""), "--inspect-channel", "USB3_TX", "--plan", plan_path});
        CHECK(c2 == kExitUsage);
        auto [c3, o3, e3] = run_args({"--input", pcb_path, "--inspect-channel", td.at("missing.json")});
        CHECK(c3 == kExitError);
        auto [c4, o4, e4] = run_args({"--input", pcb_path, "--inspect-channel", bad_file});
        CHECK(c4 == kExitUsage);
    }
}

TEST_CASE("Differential channel audit: the names of the findings are stable", "[item221]") {
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelBarrelSkewExceeded)) == "channel_barrel_skew_exceeded");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelDelaySkewExceeded)) == "channel_delay_skew_exceeded");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelEsdPadDisconnected)) == "channel_esd_pad_disconnected");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelEsdStubExceeded)) == "channel_esd_stub_exceeded");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelLengthSkewExceeded)) == "channel_length_skew_exceeded");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelOpenLeg)) == "channel_open_leg");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelPolarityInversion)) == "channel_polarity_inversion");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelReferencePlaneGap)) == "channel_reference_plane_gap");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelSplitReferencePlane)) == "channel_split_reference_plane");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::ChannelViaAsymmetry)) == "channel_via_asymmetry");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::UncompensatedUncoupledLaunch)) == "uncompensated_uncoupled_launch");
    CHECK(std::string(channel_finding_kind_name(ChannelFindingKind::UnmodeledPackageDelay)) == "unmodeled_package_delay");
}
