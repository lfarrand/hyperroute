// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "kr/diff_pair_tuner.hpp"
#include "kr/movable_fills.hpp"

#include "kicad_drc.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

struct SegSpec {
    double x0, y0, x1, y1, w;
    std::string layer;
    std::string net;
    bool locked = false;
};

struct ViaSpec {
    double x, y, size, drill;
    std::string l0, l1;
    std::string net;
};

struct PadSpec {
    std::string ref;
    std::string num;
    double x, y;
    std::string layer;
    std::string net;
    double size_x = 0.30;
    double size_y = 0.30;
    double drill_mm = 0.0;
};

struct KeepoutRect {
    double x0, y0, x1, y1;
    std::string layer = "F.Cu";
};

struct ForeignZoneRect {
    double x0, y0, x1, y1;
    std::string layer = "F.Cu";
    std::string net = "AUX";
    bool locked = false;
};

struct TunerBoardBuilder {
    double x0 = 0.0, y0 = 0.0, x1 = 50.0, y1 = 30.0;
    bool include_stackup = true;
    bool use_poly_outline = false;
    bool use_circle_outline = false;
    bool use_line_arc_outline = false;
    bool emit_segment_uuids = true;
    bool include_gnd_plane = true;
    std::vector<PadSpec> pads;
    std::vector<SegSpec> segs;
    std::vector<ViaSpec> vias;
    std::vector<KeepoutRect> keepouts;
    std::vector<ForeignZoneRect> foreign_zones;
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
        os << "\t\t(4 \"In1.Cu\" power \"GND\")\n";
        os << "\t\t(6 \"In2.Cu\" power \"GND2\")\n";
        os << "\t\t(2 \"B.Cu\" signal)\n";
        os << "\t\t(25 \"Edge.Cuts\" user)\n";
        os << "\t)\n";

        os << "\t(setup\n";
        if (include_stackup) {
            // 4L microstrip stackup: h=200 um, Er=4.3, t_cu=35 um -> ~100 ohm coupled at w=250, gap=258 um
            os << "\t\t(stackup\n";
            os << "\t\t\t(layer \"F.Mask\" (type \"Top Solder Mask\") (thickness 0.015) (epsilon_r 3.8))\n";
            os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.3))\n";
            os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.060) (material \"FR4\") (epsilon_r 4.3))\n";
            os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.200) (material \"FR4\") (epsilon_r 4.3))\n";
            os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
            os << "\t\t)\n";
        }
        os << "\t)\n";

        // Collect unique nets deterministically
        std::vector<std::string> nets = {"", "GND"};
        auto add_net = [&](const std::string& n) {
            if (n.empty()) return;
            for (const auto& ex : nets) {
                if (ex == n) return;
            }
            nets.push_back(n);
        };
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

        // Board outline on Edge.Cuts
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

        // Footprints (one per distinct ref)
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
                os << " (net " << net_id(p.net) << " " << quote_kicad_string(p.net) << "))\n";
            }
            os << "\t)\n";
        }

        // Reference GND plane on In1.Cu
        if (include_gnd_plane) {
            os << "\t(zone (net " << net_id("GND") << ") (net_name \"GND\") (layer \"In1.Cu\") (uuid \"gnd-zone-in1\")\n";
            os << "\t\t(polygon (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0 << ") (xy " << x1 << " "
               << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
            os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy " << x0 << " " << y0 << ") (xy " << x1 << " " << y0
               << ") (xy " << x1 << " " << y1 << ") (xy " << x0 << " " << y1 << ")))\n";
            os << "\t)\n";
        }

        // Foreign filled copper zones
        for (std::size_t i = 0; i < foreign_zones.size(); ++i) {
            const auto& z = foreign_zones[i];
            os << "\t(zone (net " << net_id(z.net) << ") (net_name " << quote_kicad_string(z.net)
               << ") (layer " << quote_kicad_string(z.layer) << ") (uuid \"fzone-" << i << "\")"
               << (z.locked ? " (locked yes)" : "") << "\n";
            os << "\t\t(polygon (pts (xy " << z.x0 << " " << z.y0 << ") (xy " << z.x1 << " " << z.y0 << ") (xy "
               << z.x1 << " " << z.y1 << ") (xy " << z.x0 << " " << z.y1 << ")))\n";
            os << "\t\t(filled_polygon (layer " << quote_kicad_string(z.layer) << ") (pts (xy " << z.x0 << " "
               << z.y0 << ") (xy " << z.x1 << " " << z.y0 << ") (xy " << z.x1 << " " << z.y1 << ") (xy " << z.x0
               << " " << z.y1 << ")))\n";
            os << "\t)\n";
        }

        // Keepout zones
        for (std::size_t i = 0; i < keepouts.size(); ++i) {
            const auto& k = keepouts[i];
            os << "\t(zone (net 0) (net_name \"\") (layer " << quote_kicad_string(k.layer) << ") (uuid \"ko-" << i
               << "\")\n";
            os << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed) (copperpour not_allowed))\n";
            os << "\t\t(polygon (pts (xy " << k.x0 << " " << k.y0 << ") (xy " << k.x1 << " " << k.y0 << ") (xy "
               << k.x1 << " " << k.y1 << ") (xy " << k.x0 << " " << k.y1 << ")))\n";
            os << "\t)\n";
        }

        // Segments
        for (std::size_t i = 0; i < segs.size(); ++i) {
            const auto& s = segs[i];
            os << "\t(segment (start " << s.x0 << " " << s.y0 << ") (end " << s.x1 << " " << s.y1 << ") (width "
               << s.w << ") (layer " << quote_kicad_string(s.layer) << ")";
            if (s.locked) os << " (locked yes)";
            os << " (net " << net_id(s.net) << ")";
            if (emit_segment_uuids) os << " (uuid \"seg-" << i << "\")";
            os << ")\n";
        }

        // Vias
        for (std::size_t i = 0; i < vias.size(); ++i) {
            const auto& v = vias[i];
            os << "\t(via (at " << v.x << " " << v.y << ") (size " << v.size << ") (drill " << v.drill
               << ") (layers " << quote_kicad_string(v.l0) << " " << quote_kicad_string(v.l1) << ") (net "
               << net_id(v.net) << ") (uuid \"via-" << i << "\"))\n";
        }

        os << ")\n";
        return os.str();
    }
};

// Helper: build a coupled 4L microstrip pair (w=0.30 mm, gap=0.20 mm -> pitch=0.50 mm,
// coupled Z_diff ~94.5 ohm, uncoupled 2*Z0 ~111 ohm inside 100 +/- 15 ohm) with an asymmetric
// launch dogleg on one leg introducing `skew_mm` (positive => P longer, negative => N longer).
TunerBoardBuilder make_asymmetric_launch_board(double skew_mm, double run_len_mm = 28.0,
                                               bool include_stackup = true) {
    TunerBoardBuilder b;
    b.x0 = 0.0;
    b.y0 = 0.0;
    b.x1 = std::max(45.0, 12.0 + run_len_mm + 8.0);
    b.y1 = 30.0;
    b.include_stackup = include_stackup;

    const double w = 0.30;
    const double pitch = 0.50;  // edge gap = 0.20 mm
    const double y_p = 14.0;
    const double y_n = y_p + pitch;
    const double x_start = 8.0;
    const double x_run0 = 12.0;
    const double x_end = x_run0 + run_len_mm;

    b.pads.push_back({"U1", "1", x_start, y_p, "F.Cu", "DP_P"});
    b.pads.push_back({"U1", "2", x_start, y_n, "F.Cu", "DP_N"});
    b.pads.push_back({"U2", "1", x_end, y_p, "F.Cu", "DP_P"});
    b.pads.push_back({"U2", "2", x_end, y_n, "F.Cu", "DP_N"});

    auto add_launch_with_extra = [&](double y_base, double extra_mm, double dir_sign, const std::string& net) {
        if (extra_mm <= 1e-6) {
            b.segs.push_back({x_start, y_base, x_run0, y_base, w, "F.Cu", net});
            return;
        }
        // 45-degree chamfered launch dogleg inside [x_start, x_run0] adding exact `extra_mm`!
        // Pure 45-degree bump of height h adds 2*(sqrt(2)-1)*h; tall chamfered bump adds 2*h - 4*(2-sqrt(2))*m.
        const double m = 0.30;
        const double max45 = 4.0 * (std::sqrt(2.0) - 1.0) * m;
        const double x_a = x_start + 0.5;
        if (extra_mm <= max45) {
            const double h = extra_mm / (2.0 * (std::sqrt(2.0) - 1.0));
            const double y_hi = y_base + dir_sign * h;
            b.segs.push_back({x_start, y_base, x_a, y_base, w, "F.Cu", net});
            b.segs.push_back({x_a, y_base, x_a + h, y_hi, w, "F.Cu", net});
            b.segs.push_back({x_a + h, y_hi, x_a + h + 0.8, y_hi, w, "F.Cu", net});
            b.segs.push_back({x_a + h + 0.8, y_hi, x_a + 2.0 * h + 0.8, y_base, w, "F.Cu", net});
            b.segs.push_back({x_a + 2.0 * h + 0.8, y_base, x_run0, y_base, w, "F.Cu", net});
        } else {
            const double h = 0.5 * (extra_mm + 4.0 * (2.0 - std::sqrt(2.0)) * m);
            const double f = 0.8;
            const double y1 = y_base + dir_sign * m;
            const double y2 = y_base + dir_sign * (h - m);
            const double y3 = y_base + dir_sign * h;
            b.segs.push_back({x_start, y_base, x_a, y_base, w, "F.Cu", net});
            b.segs.push_back({x_a, y_base, x_a + m, y1, w, "F.Cu", net});
            b.segs.push_back({x_a + m, y1, x_a + m, y2, w, "F.Cu", net});
            b.segs.push_back({x_a + m, y2, x_a + 2 * m, y3, w, "F.Cu", net});
            b.segs.push_back({x_a + 2 * m, y3, x_a + 2 * m + f, y3, w, "F.Cu", net});
            b.segs.push_back({x_a + 2 * m + f, y3, x_a + 3 * m + f, y2, w, "F.Cu", net});
            b.segs.push_back({x_a + 3 * m + f, y2, x_a + 3 * m + f, y1, w, "F.Cu", net});
            b.segs.push_back({x_a + 3 * m + f, y1, x_a + 4 * m + f, y_base, w, "F.Cu", net});
            b.segs.push_back({x_a + 4 * m + f, y_base, x_run0, y_base, w, "F.Cu", net});
        }
    };

    if (skew_mm >= 0.0) {
        add_launch_with_extra(y_p, skew_mm, -1.0, "DP_P");
        add_launch_with_extra(y_n, 0.0, 1.0, "DP_N");
    } else {
        add_launch_with_extra(y_p, 0.0, -1.0, "DP_P");
        add_launch_with_extra(y_n, -skew_mm, 1.0, "DP_N");
    }

    // Main coupled straight run
    b.segs.push_back({x_run0, y_p, x_end, y_p, w, "F.Cu", "DP_P"});
    b.segs.push_back({x_run0, y_n, x_end, y_n, w, "F.Cu", "DP_N"});

    return b;
}

DiffPairIntent make_dp_intent() {
    DiffPairIntent intent;
    intent.name = "DP";
    intent.net_p = "DP_P";
    intent.net_n = "DP_N";
    intent.preferred_width_um = 300.0;
    intent.preferred_gap_um = 200.0;
    intent.reference_layers = {"In1.Cu"};
    intent.reference_source = ReferenceLayerSource::Explicit;
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 15.0;
    intent.budgets.edge_rate_ps = 50.0;
    return intent;
}

KiCadDesignRules make_default_rules() {
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_copper_edge_clearance_um = 500.0;
    KiCadNetClass def;
    def.name = "Default";
    def.clearance_um = 150.0;
    def.track_width_um = 200.0;
    def.diff_pair_width_um = 300.0;
    def.diff_pair_gap_um = 200.0;
    rules.net_classes.push_back(def);
    return rules;
}

// Move the straight track of N to a gap of 0.7 mm, so that the pair can have a clearance above 0.2 mm.
KiCadDesignRules widen_pair(TunerBoardBuilder& builder, double clearance_um) {
    for (auto& pad : builder.pads) pad.y += pad.net == "DP_N" ? 0.5 : 0.0;
    for (auto& seg : builder.segs) {
        if (seg.net == "DP_N") seg.y0 = seg.y1 = 15.0;
    }
    KiCadDesignRules rules = make_default_rules();
    rules.net_classes.front().clearance_um = clearance_um;
    rules.net_classes.front().diff_pair_gap_um = 700.0;
    return rules;
}

const MeanderCandidateReport* find_candidate(const DiffPairTuneResult& res, MeanderCandidateKind kind) {
    for (const auto& c : res.candidates) {
        if (c.kind == kind) return &c;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("The tuner divides a semicircle deficit between two straight spans", "[diff_pair_tuner][item90]") {
    const auto pcb = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/arc-pair.kicad_pcb");
    auto intent = make_dp_intent();
    intent.budgets = {};
    const auto rules = make_default_rules();
    DiffPairTuneOptions options;
    options.skew_limit_um = 1.0;
    options.lead_margin_um = 550.0;
    options.max_amplitude_um = 1200.0;
    options.evaluate_controls = false;
    auto tune = [&](const KiCadPcb& input) { return tune_diff_pair_skew(input, intent, &rules, options); };
    const auto result = tune(pcb);
    for (const auto& c : result.candidates) {
        for (const auto& reason : c.failure_reasons) UNSCOPED_INFO(reason);
    }
    REQUIRE(result.ok);
    REQUIRE(result.modified);
    CHECK(result.initial_length_mismatch_um == Approx(2000 * std::acos(-1.0) - 4000));
    CHECK(std::abs(result.final_inspect.end_to_end_length_mismatch_um) <= 1);
    CHECK(result.edits.remove_top_level_indices.size() == 2);
    CHECK(result.tuned_pcb_text == tune(pcb).tuned_pcb_text);
    const auto out = read_kicad_pcb(result.tuned_pcb_text);
    REQUIRE(out.arcs.size() == 1);
    CHECK(out.arcs.front().length_um() == Approx(2000 * std::acos(-1.0)));
    const auto spans = read_tuned_spans_from_pcb(out);
    REQUIRE(spans.size() == 1);
    std::size_t locked = 0;
    for (const auto& s : out.segments) {
        if (s.locked) ++locked;
    }
    CHECK(locked > 0);
    CHECK(spans.front().locked_segment_uuids.size() == locked);

    SECTION("The total area limit applies to both excursions") {
        options.max_excursion_area_mm2 = 4.0;
        const auto denied = tune(pcb);
        CHECK_FALSE(denied.ok);
        CHECK(denied.tuned_pcb_text == pcb.raw_text);
    }
    SECTION("A foreign arc prevents the second excursion") {
        auto raw = pcb.raw_text;
        raw.insert(raw.rfind(')'), R"pcb(
          (arc (start 13 15.4) (mid 15.5 15.45) (end 18 15.4) (width 0.2) (layer "F.Cu") (net "OBS"))
        )pcb");
        const auto denied = tune(read_kicad_pcb(raw));
        CHECK_FALSE(denied.ok);
        CHECK(denied.edits.empty());
    }
    SECTION("A locked track prevents the second excursion") {
        auto locked_board = pcb;
        locked_board.segments.back().locked = true;
        CHECK_FALSE(tune(locked_board).modified);
    }
}

TEST_CASE("Unequal consecutive spans share the skew of a semicircle", "[diff_pair_tuner][item534]") {
    const auto original = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/arc-pair.kicad_pcb");
    auto intent = make_dp_intent();
    intent.budgets = {};
    const auto rules = make_default_rules();
    DiffPairTuneOptions options;
    options.skew_limit_um = 1.0;
    options.lead_margin_um = 550.0;
    options.sparse_max_amplitude_um = options.max_amplitude_um = 1500.0;
    options.evaluate_controls = false;

    // The short track has room for only 2.65 mm of meander. The long track fits one full bump.
    for (const std::string joint : {"11.75", "14.25"}) {
        INFO(joint);
        auto raw = original.raw_text;
        for (const std::string prefix : {"(start ", "(end "}) {
            const auto pos = raw.find(prefix + "13 14.6)");
            REQUIRE(pos != std::string::npos);
            raw.replace(pos + prefix.size(), 2, joint);
        }
        const auto pcb = read_kicad_pcb(raw);
        const auto result = tune_diff_pair_skew(pcb, intent, &rules, options);
        REQUIRE(result.ok);
        REQUIRE(result.edits.remove_top_level_indices.size() == 2);
        CHECK(std::abs(result.final_inspect.end_to_end_length_mismatch_um) <= 1.0);
        CHECK(result.tuned_pcb_text == tune_diff_pair_skew(pcb, intent, &rules, options).tuned_pcb_text);
        krtest::check_kicad_drc("hr_skew_" + joint, result.tuned_pcb_text);
        auto locked = pcb;
        locked.segments.back().locked = true;
        CHECK_FALSE(tune_diff_pair_skew(locked, intent, &rules, options).modified);
    }
}

TEST_CASE("The tuner names a fill that is inside the clearance of the pair only", "[diff_pair_tuner][movable_fills]") {
    // The pair needs 0.5 mm. A zone of this board has 0.2 mm, so KiCad keeps the fill 0.5 mm away.
    auto intent = make_dp_intent();
    intent.preferred_gap_um = 700.0;
    intent.budgets = {};
    DiffPairTuneOptions options;
    options.skew_limit_um = 50.0;
    options.check_em_effective_skew = false;
    const auto tune = [&](std::optional<double> fill_y_um) {
        TunerBoardBuilder builder = make_asymmetric_launch_board(0.65, 16.0);
        const KiCadDesignRules rules = widen_pair(builder, 500.0);
        if (fill_y_um) builder.foreign_zones.push_back({1.0, *fill_y_um / 1000.0, 44.0, 25.0, "F.Cu", "AUX"});
        const KiCadPcb pcb = read_kicad_pcb(builder.build());
        for (const auto& zone : pcb.zones) CHECK(zone.clearance_um == 200.0);
        return tune_diff_pair_skew(pcb, intent, &rules, options);
    };
    const auto free = tune(std::nullopt);
    for (const auto& reason : free.refusal_reasons) UNSCOPED_INFO(reason);
    REQUIRE(free.ok);
    REQUIRE(free.modified);
    double edge_um = 0.0;
    for (const auto& s : free.edits.add_segments) edge_um = std::max({edge_um, s.start_um.y + 150.0, s.end_um.y + 150.0});
    REQUIRE(edge_um > 15200.0);

    const auto notes = [&](double distance_um) {
        const auto result = tune(edge_um + distance_um);
        REQUIRE(result.ok);
        CHECK(result.edits.add_segments.size() == free.edits.add_segments.size());
        return std::count(result.notes.begin(), result.notes.end(), MovableFills::refill_note("AUX"));
    };
    CHECK(notes(100.0) == 1);  // in the clearance of the zone
    CHECK(notes(350.0) == 1);  // in the clearance of the pair only
    CHECK(notes(550.0) == 0);
}

TEST_CASE("The tuner keeps the clearance of the pair at the shape of an earlier span",
          "[diff_pair_tuner][movable_fills]") {
    auto text = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/arc-pair.kicad_pcb").raw_text;
    auto intent = make_dp_intent();
    intent.budgets = {};
    auto rules = make_default_rules();
    rules.net_classes.front().clearance_um = 250.0;
    DiffPairTuneOptions options;
    options.skew_limit_um = 1.0;
    options.lead_margin_um = 550.0;
    options.max_amplitude_um = 1200.0;
    options.evaluate_controls = false;
    // AUX has a fill with the form of a ring, and a via in the strip between the shapes of the two spans.
    // One shape can cut the strip, because the ring is a way around. Two shapes cut the via off.
    const auto tune = [&](const std::string& strip_end) {
        std::string raw = text;
        raw.insert(raw.rfind(')'), "(zone (net \"AUX\") (layer \"F.Cu\") (uuid \"ring\") (connect_pads (clearance 0.05))"
                   " (min_thickness 0.1) (fill yes)\n (polygon (pts (xy 5.6 15.2) (xy 20.4 15.2) (xy 20.4 18.4) (xy 5.6 18.4)))"
                   "\n (filled_polygon (layer \"F.Cu\") (pts (xy 5.6 15.2) (xy 20.4 15.2) (xy 20.4 18.4) (xy 13 18.4) (xy 13 17.4)"
                   " (xy 19.4 17.4) (xy 19.4 " + strip_end + ") (xy 6.6 " + strip_end + ") (xy 6.6 17.4) (xy 13 17.4)"
                   " (xy 13 18.4) (xy 5.6 18.4))))\n"
                   "(via (at 13 15.7) (size 0.4) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net \"AUX\"))\n");
        return tune_diff_pair_skew(read_kicad_pcb(raw), intent, &rules, options);
    };
    // The shapes end at 15.848 mm. The fill needs its minimum width of 0.1 mm beside the clearance.
    const auto wide = tune("16.35");
    REQUIRE(wide.ok);
    CHECK(wide.edits.remove_top_level_indices.size() == 2);
    CHECK(std::count(wide.notes.begin(), wide.notes.end(), MovableFills::refill_note("AUX")) == 1);
    // The strip is wide enough for the clearance of the zone (0.05 mm), but not for the pair (0.25 mm).
    const auto narrow = tune("16.1");
    CHECK_FALSE(narrow.ok);
    CHECK(narrow.edits.empty());
}

TEST_CASE("The cleanup of a pair names each fill that a new track enters", "[diff_pair_tuner][movable_fills]") {
    // P has a jog away from N. The new straight track is 0.25 mm from the fill. The pair needs 0.3 mm, the zone 0.2 mm.
    const auto clean = [](double fill_x0, double fill_x1) {
        TunerBoardBuilder builder = make_asymmetric_launch_board(0.65, 24.0);
        const KiCadDesignRules rules = widen_pair(builder, 300.0);
        builder.segs.erase(builder.segs.end() - 2);
        const std::vector<Vec2> path = {{12.0, 14.0}, {20.0, 14.0}, {21.0, 13.0}, {25.0, 13.0}, {26.0, 14.0}, {36.0, 14.0}};
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            builder.segs.push_back({path[i].x, path[i].y, path[i + 1].x, path[i + 1].y, 0.3, "F.Cu", "DP_P"});
        }
        builder.foreign_zones.push_back({fill_x0, 13.45, fill_x1, 13.6, "F.Cu", "AUX"});
        return cleanup_native_diff_pair(read_kicad_pcb(builder.build()), make_dp_intent(), &rules);
    };
    const auto inside = clean(22.0, 24.0);
    REQUIRE(inside.modified);
    CHECK(std::count(inside.notes.begin(), inside.notes.end(), MovableFills::refill_note("AUX")) == 1);
    const auto away = clean(2.0, 4.0);
    REQUIRE(away.modified);
    CHECK(std::count(away.notes.begin(), away.notes.end(), MovableFills::refill_note("AUX")) == 0);
}

TEST_CASE("D5 tuner leaves in-budget differential pairs byte-identically untouched", "[diff_pair_tuner]") {
    const TunerBoardBuilder bb = make_asymmetric_launch_board(0.02);  // tiny 20 um / ~0.12 ps skew
    const std::string raw = bb.build();
    const KiCadPcb pcb = read_kicad_pcb(raw);
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 100.0;
    opts.skew_limit_ps = 1.0;

    const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);

    REQUIRE(res.ok);
    REQUIRE(res.in_budget_untouched);
    REQUIRE_FALSE(res.modified);
    REQUIRE(res.selected_kind == MeanderCandidateKind::NoChange);
    REQUIRE(res.edits.empty());
    REQUIRE(res.tuned_pcb_text == raw);
    REQUIRE(res.candidates.size() == 1);
    REQUIRE(res.candidates[0].kind == MeanderCandidateKind::NoChange);
    REQUIRE(res.candidates[0].selected);
    REQUIRE(res.candidates[0].legal);
    REQUIRE_FALSE(res.hardware_calibrated);
    REQUIRE(res.hardware_accuracy_claim_withheld);
}

TEST_CASE("D5 sparse local tuning meets budget in strictly less area than broad trombone and beats controls",
          "[diff_pair_tuner]") {
    // +0.70 mm on P => N arrives earlier and receives local skew compensation.
    const TunerBoardBuilder bb = make_asymmetric_launch_board(0.70, 28.0);
    const std::string raw = bb.build();
    const KiCadPcb pcb = read_kicad_pcb(raw);
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 50.0;
    opts.skew_limit_ps = 2.0;
    opts.max_excursion_area_mm2 = 10.0;
    opts.evaluate_controls = true;

    const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);

    REQUIRE(res.ok);
    REQUIRE_FALSE(res.in_budget_untouched);
    REQUIRE(res.modified);
    REQUIRE(res.earlier_leg == "N");
    REQUIRE(res.selected_kind == MeanderCandidateKind::LocalSparse);

    const auto* no_chg = find_candidate(res, MeanderCandidateKind::NoChange);
    const auto* sparse = find_candidate(res, MeanderCandidateKind::LocalSparse);
    const auto* broad = find_candidate(res, MeanderCandidateKind::BroadTrombone);
    const auto* dense = find_candidate(res, MeanderCandidateKind::DenseMeander);
    const auto* remote = find_candidate(res, MeanderCandidateKind::RemoteMeander);
    REQUIRE(no_chg != nullptr);
    REQUIRE(sparse != nullptr);
    REQUIRE(broad != nullptr);
    REQUIRE(dense != nullptr);
    REQUIRE(remote != nullptr);

    // Sparse and broad are both legal, and sparse wins in strictly less area!
    REQUIRE(sparse->legal);
    REQUIRE(sparse->selected);
    REQUIRE(broad->legal);
    REQUIRE_FALSE(broad->selected);
    REQUIRE(sparse->geometry.excursion_area_mm2 < broad->geometry.excursion_area_mm2);

    // Controls are flagged as controls and never selected over primary candidates.
    REQUIRE(dense->is_control);
    REQUIRE(remote->is_control);
    REQUIRE_FALSE(dense->selected);
    REQUIRE_FALSE(remote->selected);

    // Step D4 validated meander topology ranking preserved across all evaluated candidates:
    // BroadTrombone (F) < LocalSparse (C) < RemoteMeander (C_far) < DenseMeander (D) < NoChange (B)
    REQUIRE(broad->em_effective_skew_ps.has_value());
    REQUIRE(sparse->em_effective_skew_ps.has_value());
    REQUIRE(remote->em_effective_skew_ps.has_value());
    REQUIRE(dense->em_effective_skew_ps.has_value());
    REQUIRE(no_chg->em_effective_skew_ps.has_value());
    CHECK(*broad->em_effective_skew_ps < *sparse->em_effective_skew_ps);
    CHECK(*sparse->em_effective_skew_ps < *remote->em_effective_skew_ps);
    CHECK(*remote->em_effective_skew_ps < *dense->em_effective_skew_ps);
    CHECK(*dense->em_effective_skew_ps < *no_chg->em_effective_skew_ps);

    // Mode-conversion (|S_cd21| RMS, more negative is better) follows the exact same D4 ranking!
    REQUIRE(broad->mode_conversion_scd21_rms_db.has_value());
    REQUIRE(sparse->mode_conversion_scd21_rms_db.has_value());
    REQUIRE(remote->mode_conversion_scd21_rms_db.has_value());
    REQUIRE(dense->mode_conversion_scd21_rms_db.has_value());
    REQUIRE(no_chg->mode_conversion_scd21_rms_db.has_value());
    CHECK(*broad->mode_conversion_scd21_rms_db < *sparse->mode_conversion_scd21_rms_db);
    CHECK(*sparse->mode_conversion_scd21_rms_db < *remote->mode_conversion_scd21_rms_db);
    CHECK(*remote->mode_conversion_scd21_rms_db < *dense->mode_conversion_scd21_rms_db);
    CHECK(*dense->mode_conversion_scd21_rms_db < *no_chg->mode_conversion_scd21_rms_db);

    // Broad-vs-sparse return-loss / uncoupled-length trade-off from D4 confirmed:
    REQUIRE(sparse->return_loss_sdd11_max_db.has_value());
    REQUIRE(broad->return_loss_sdd11_max_db.has_value());
    CHECK(*sparse->return_loss_sdd11_max_db <= *broad->return_loss_sdd11_max_db);

    // Remote control sits far downstream from skew onset compared to local sparse!
    CHECK(remote->geometry.distance_from_onset_um > sparse->geometry.distance_from_onset_um + 10000.0);

    // Final reimport check: lossless .kicad_pcb re-parses cleanly, meets geometric skew, locks tuned spans!
    const KiCadPcb tuned_pcb = read_kicad_pcb(res.tuned_pcb_text);
    const DiffPairInspectReport recheck = inspect_diff_pair(tuned_pcb, intent, &rules);
    REQUIRE(recheck.geometry_complete);
    CHECK(std::abs(recheck.end_to_end_length_mismatch_um) < 25.0);
    int locked_count = 0;
    for (const auto& s : tuned_pcb.segments) {
        if (s.net_name == "DP_N" && s.locked) ++locked_count;
    }
    CHECK(locked_count == sparse->geometry.locked_segment_count);
    CHECK(locked_count >= 3);

    const auto meta = read_tuned_spans_from_pcb(tuned_pcb);
    REQUIRE(meta.size() == 1);
    CHECK(meta[0].pair_name == "DP");
    CHECK(meta[0].tuned_leg == "N");
    CHECK(meta[0].kind == MeanderCandidateKind::LocalSparse);
    CHECK(static_cast<int>(meta[0].locked_segment_uuids.size()) == locked_count);
}

TEST_CASE("D5 only broad trombone meets tight EM-effective skew and mode-conversion budget", "[diff_pair_tuner]") {
    // Reference ~1.58 mm (~9.2 ps) deficit where only BroadTrombone (F) achieves <= 3.0 ps
    // effective residual skew and <= -20.0 dB mode conversion (while Sparse C, Remote C_far, Dense D fail).
    const TunerBoardBuilder bb = make_asymmetric_launch_board(-1.58, 28.0);  // N longer => P arrives earlier!
    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 50.0;
    opts.skew_limit_ps = 3.0;
    opts.max_mode_conversion_db = -20.0;
    opts.check_em_effective_skew = true;

    const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);

    REQUIRE(res.ok);
    REQUIRE(res.earlier_leg == "P");
    REQUIRE(res.selected_kind == MeanderCandidateKind::BroadTrombone);

    const auto* sparse = find_candidate(res, MeanderCandidateKind::LocalSparse);
    const auto* broad = find_candidate(res, MeanderCandidateKind::BroadTrombone);
    const auto* dense = find_candidate(res, MeanderCandidateKind::DenseMeander);
    const auto* remote = find_candidate(res, MeanderCandidateKind::RemoteMeander);
    REQUIRE(sparse != nullptr);
    REQUIRE(broad != nullptr);
    REQUIRE(dense != nullptr);
    REQUIRE(remote != nullptr);

    CHECK_FALSE(sparse->legal);
    CHECK_FALSE(sparse->skew_ok);
    CHECK_FALSE(sparse->mode_conversion_ok);
    CHECK_FALSE(dense->legal);
    CHECK_FALSE(remote->legal);
    CHECK(broad->legal);
    CHECK(broad->selected);
    CHECK(broad->geometry.tuned_leg == "P");
    CHECK(*broad->em_effective_skew_ps <= 3.0);
    CHECK(*broad->mode_conversion_scd21_rms_db <= -20.0);
}

TEST_CASE("D5 only broad trombone meets large geometric skew deficit inside a short longitudinal span",
          "[diff_pair_tuner]") {
    // Short 7.5 mm run with 2.4 mm deficit: LocalSparse (capped at 0.9 mm amplitude & 3*w sparse spacing)
    // cannot fit 2.4 mm in 7.5 mm, while BroadTrombone uses a tall 45-degree chamfered trombone and succeeds!
    const TunerBoardBuilder bb = make_asymmetric_launch_board(2.40, 7.5);
    const KiCadPcb pcb = read_kicad_pcb(bb.build());
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 50.0;
    opts.check_em_effective_skew = false;
    opts.sparse_max_amplitude_um = 900.0;
    opts.max_amplitude_um = 2800.0;

    const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);

    REQUIRE(res.ok);
    REQUIRE(res.selected_kind == MeanderCandidateKind::BroadTrombone);
    const auto* sparse = find_candidate(res, MeanderCandidateKind::LocalSparse);
    const auto* broad = find_candidate(res, MeanderCandidateKind::BroadTrombone);
    REQUIRE(sparse != nullptr);
    REQUIRE(broad != nullptr);
    CHECK_FALSE(sparse->legal);
    CHECK_FALSE(sparse->generated);
    CHECK(broad->legal);
    CHECK(broad->selected);
    CHECK(std::abs(res.final_inspect.end_to_end_length_mismatch_um) < 25.0);
}

TEST_CASE("D5 cleanup preserves locked tuned meander verbatim while simplifying unlocked jogs",
          "[diff_pair_tuner]") {
    // Build a board with +0.65 mm launch skew AND an unlocked redundant jog on the mate leg (P) downstream.
    TunerBoardBuilder bb = make_asymmetric_launch_board(0.65, 24.0);
    // Replace P's straight segment with a 3-segment unlocked jog of the same total delta so cleanup can simplify it!
    // Last two segments in bb.segs are P's run and N's run.
    bb.segs.erase(bb.segs.end() - 2);
    const double w = 0.30;
    const double y_p = 14.0;
    bb.segs.push_back({12.0, y_p, 20.0, y_p, w, "F.Cu", "DP_P"});
    bb.segs.push_back({20.0, y_p, 21.0, y_p - 0.5, w, "F.Cu", "DP_P"});
    bb.segs.push_back({21.0, y_p - 0.5, 23.0, y_p - 0.5, w, "F.Cu", "DP_P"});
    bb.segs.push_back({23.0, y_p - 0.5, 24.0, y_p, w, "F.Cu", "DP_P"});
    bb.segs.push_back({24.0, y_p, 36.0, y_p, w, "F.Cu", "DP_P"});

    const KiCadPcb orig_pcb = read_kicad_pcb(bb.build());
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 50.0;
    opts.check_em_effective_skew = false;
    const DiffPairTuneResult tuned = tune_diff_pair_skew(orig_pcb, intent, &rules, opts);
    REQUIRE(tuned.ok);
    REQUIRE(tuned.modified);

    const KiCadPcb tuned_pcb = read_kicad_pcb(tuned.tuned_pcb_text);

    // 1. Cleanup with preservation ON (default): tuned meander segments preserved verbatim, unlocked jog simplified!
    NativeCleanupOptions keep_opts;
    keep_opts.respect_locked_tuned_spans = true;
    const NativeCleanupResult cleaned = cleanup_native_diff_pair(tuned_pcb, intent, &rules, keep_opts);
    CHECK(cleaned.preserved_tuned_segments >= 3);
    CHECK(cleaned.modified);
    CHECK(cleaned.simplified_segments >= 2);
    CHECK(cleaned.length_removed_um > 100.0);

    const KiCadPcb cleaned_pcb = read_kicad_pcb(cleaned.cleaned_pcb_text);
    // Every locked meander segment on N is preserved at exact coordinates!
    int n_locked_before = 0;
    int n_locked_after = 0;
    for (const auto& s : tuned_pcb.segments) {
        if (s.net_name == "DP_N" && s.locked) ++n_locked_before;
    }
    for (const auto& s : cleaned_pcb.segments) {
        if (s.net_name == "DP_N" && s.locked) ++n_locked_after;
    }
    CHECK(n_locked_before >= 3);
    CHECK(n_locked_after == n_locked_before);

    // 2. Control: cleanup with preservation OFF straightens away the meander on N!
    NativeCleanupOptions strip_opts;
    strip_opts.respect_locked_tuned_spans = false;
    const NativeCleanupResult stripped = cleanup_native_diff_pair(tuned_pcb, intent, &rules, strip_opts);
    CHECK(stripped.modified);
    CHECK(stripped.preserved_tuned_segments == 0);
    const KiCadPcb stripped_pcb = read_kicad_pcb(stripped.cleaned_pcb_text);
    const DiffPairInspectReport before_strip = inspect_diff_pair(tuned_pcb, intent, &rules);
    const DiffPairInspectReport after_strip = inspect_diff_pair(stripped_pcb, intent, &rules);
    CHECK(after_strip.leg_n.copper_length_um < before_strip.leg_n.copper_length_um - 500.0);
}

TEST_CASE("D5 area budget, obstacle avoidance, and explicit refusal when blocked", "[diff_pair_tuner]") {
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    SECTION("Tight area budget selects LocalSparse and rejects BroadTrombone") {
        const TunerBoardBuilder bb = make_asymmetric_launch_board(0.55, 25.0);
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        opts.max_excursion_area_mm2 = 2.0;
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE(res.ok);
        REQUIRE(res.selected_kind == MeanderCandidateKind::LocalSparse);
        const auto* broad = find_candidate(res, MeanderCandidateKind::BroadTrombone);
        REQUIRE(broad != nullptr);
        CHECK_FALSE(broad->area_ok);
        CHECK_FALSE(broad->legal);
    }

    SECTION("Tight impedance band rejects excursions whose uncoupled Z_diff leaves target band") {
        const TunerBoardBuilder bb = make_asymmetric_launch_board(0.60, 24.0);
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        opts.target_impedance_ohm = 100.0;
        opts.impedance_tolerance_ohm = 8.0;  // 92..108 ohm; uncoupled 2*Z0 (~112.9 ohm) fails!
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE_FALSE(res.ok);
        const auto* sparse = find_candidate(res, MeanderCandidateKind::LocalSparse);
        REQUIRE(sparse != nullptr);
        CHECK_FALSE(sparse->impedance_ok);
        CHECK_FALSE(sparse->legal);
    }

    SECTION("Localized keepout near onset forces deterministic shift along span") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.60, 25.0);
        // Place a native keepout zone blocking the launch and first 4 mm of the run outward from N (+Y)
        bb.keepouts.push_back({7.5, 14.8, 16.0, 18.0, "F.Cu"});
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE(res.ok);
        REQUIRE(res.modified);
        const auto* chosen = find_candidate(res, res.selected_kind);
        REQUIRE(chosen != nullptr);
        CHECK(chosen->geometry.excursion_start_um.x >= 16000.0 - 10.0);
    }

    SECTION("Full corridor blockage and obstacles produce explicit refusal with original board preserved") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.80, 20.0);
        // Block the entire outward corridor (+Y side of N) across launch + main run
        bb.keepouts.push_back({7.5, 14.7, 33.0, 22.0, "F.Cu"});
        bb.pads.push_back({"U9", "1", 18.0, 16.0, "F.Cu", "OTHER", 0.8, 0.8, 0.4});
        bb.vias.push_back({22.0, 16.0, 0.6, 0.3, "F.Cu", "B.Cu", "OTHER"});
        bb.foreign_zones.push_back({24.0, 15.0, 30.0, 20.0, "F.Cu", "OTHER"});
        const std::string raw = bb.build();
        const KiCadPcb pcb = read_kicad_pcb(raw);
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        opts.extra_keepout_boxes_um.push_back({7500.0, 14700.0, 33000.0, 19000.0});
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE_FALSE(res.ok);
        REQUIRE_FALSE(res.modified);
        REQUIRE(res.tuned_pcb_text == raw);
        REQUIRE_FALSE(res.refusal_reasons.empty());
    }
}

TEST_CASE("D5 determinism, stackup-free graceful mode, JSON formatting, and property round-trip",
          "[diff_pair_tuner]") {
    SECTION("Repeated runs produce byte-identical .kicad_pcb and versioned JSON") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.65, 26.0);
        bb.use_poly_outline = true;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const DiffPairIntent intent = make_dp_intent();
        const KiCadDesignRules rules = make_default_rules();

        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.skew_limit_ps = 2.0;
        opts.peak_local_skew_limit_ps = 10.0;
        opts.max_return_loss_db = -14.0;

        const DiffPairTuneResult r1 = tune_diff_pair_skew(pcb, intent, &rules, opts);
        const DiffPairTuneResult r2 = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE(r1.ok);
        REQUIRE(r1.tuned_pcb_text == r2.tuned_pcb_text);

        const std::string j1 = format_diff_pair_tune_report_json(r1);
        const std::string j2 = format_diff_pair_tune_report_json(r2);
        REQUIRE(j1 == j2);
        CHECK_THAT(j1, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(j1, ContainsSubstring("\"hardware_calibrated\": false"));
        CHECK_THAT(j1, ContainsSubstring("\"hardware_accuracy_claim_withheld\": true"));
        CHECK_THAT(j1, ContainsSubstring("\"local_sparse\""));
        CHECK_THAT(j1, ContainsSubstring("\"broad_trombone\""));
        CHECK_THAT(j1, ContainsSubstring("\"dense_meander\""));
        CHECK_THAT(j1, ContainsSubstring("\"remote_meander\""));
        CHECK_THAT(j1, ContainsSubstring("\"mode_conversion_scd21_rms_db\""));
        CHECK_THAT(j1, ContainsSubstring("\"em_skew_uncertainty_ps\""));
    }

    SECTION("Stackup-free board tunes by geometric length and reports impedance unavailable gracefully") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.60, 24.0, /*include_stackup=*/false);
        bb.use_circle_outline = true;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const DiffPairIntent intent = make_dp_intent();
        const KiCadDesignRules rules = make_default_rules();

        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        const DiffPairTuneResult res = tune_diff_pair_skew_by_name(pcb, "DP", &rules, opts);
        REQUIRE(res.ok);
        REQUIRE(res.modified);
        CHECK_FALSE(res.final_inspect.delay_available);
        CHECK_FALSE(res.final_inspect.impedance_available);
        CHECK(std::abs(res.final_inspect.end_to_end_length_mismatch_um) < 25.0);
    }

    SECTION("Missing pair name and malformed tuned-span property handling") {
        const TunerBoardBuilder bb = make_asymmetric_launch_board(0.0, 20.0);
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        const DiffPairTuneResult missing = tune_diff_pair_skew_by_name(pcb, "NO_SUCH_PAIR");
        REQUIRE_FALSE(missing.ok);
        REQUIRE_FALSE(missing.refusal_reasons.empty());

        TunedSpanMetadata m;
        m.pair_name = "DP";
        m.tuned_leg = "N";
        m.tuned_net = "DP_N";
        m.layer = "F.Cu";
        m.kind = MeanderCandidateKind::BroadTrombone;
        m.locked_segment_uuids = {"u1", "u2"};
        const KiCadBoardProperty prop = encode_tuned_spans_property({m});
        std::string err;
        const auto decoded = decode_tuned_spans_property(prop, &err);
        REQUIRE(err.empty());
        REQUIRE(decoded.size() == 1);
        CHECK(decoded[0].kind == MeanderCandidateKind::BroadTrombone);
        CHECK(decoded[0].locked_segment_uuids.size() == 2);

        KiCadBoardProperty bad_prop;
        bad_prop.key = prop.key;
        bad_prop.value = "(wrong_head 1)";
        std::string bad_err;
        CHECK(decode_tuned_spans_property(bad_prop, &bad_err).empty());
        CHECK_FALSE(bad_err.empty());

        KiCadBoardProperty syntax_err_prop;
        syntax_err_prop.key = prop.key;
        syntax_err_prop.value = "(hr_tuned_skew_spans (broken";
        std::string syn_err;
        CHECK(decode_tuned_spans_property(syntax_err_prop, &syn_err).empty());
        CHECK_FALSE(syn_err.empty());
    }
}

TEST_CASE("D5 edge cases: gr_line/gr_arc outline, individual obstacles, local/return-loss limits, and incomplete pairs",
          "[diff_pair_tuner]") {
    const DiffPairIntent intent = make_dp_intent();
    const KiCadDesignRules rules = make_default_rules();

    SECTION("Board with gr_line+gr_arc Edge.Cuts and UUID-less segments tunes cleanly") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.60, 24.0);
        bb.use_line_arc_outline = true;
        bb.emit_segment_uuids = false;
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        // No explicit skew budget -> default 50 um note emitted; rules without board hole/edge floors exercised
        KiCadDesignRules minimal_rules;
        minimal_rules.board_rules.min_clearance_um = 150.0;
        DiffPairTuneOptions opts;
        opts.check_em_effective_skew = false;
        opts.use_kicad_default_floors = false;
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &minimal_rules, opts);
        REQUIRE(res.ok);
        REQUIRE(res.modified);
        REQUIRE_FALSE(res.notes.empty());
        const std::string j = format_diff_pair_tune_report_json(res);
        CHECK_THAT(j, ContainsSubstring("defaulted skew_limit_um"));

        // Re-tuning / cleanup on an already-clean tuned board preserves locked segments and makes no edits
        const KiCadPcb tuned_pcb = read_kicad_pcb(res.tuned_pcb_text);
        const NativeCleanupResult clean = cleanup_native_diff_pair(tuned_pcb, intent, &rules);
        CHECK(clean.preserved_tuned_segments >= 3);
    }

    SECTION("Peak local skew, uncoupled length, and return loss limits filter candidates accurately") {
        const TunerBoardBuilder bb = make_asymmetric_launch_board(0.70, 28.0);
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.skew_limit_ps = 2.0;
        opts.peak_local_skew_limit_um = 200.0;
        opts.peak_local_skew_limit_ps = 1.5;
        opts.uncoupled_length_limit_um = 4000.0;
        opts.max_return_loss_db = -16.5;
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE(res.ok);
        REQUIRE(res.selected_kind == MeanderCandidateKind::LocalSparse);
        const auto* broad = find_candidate(res, MeanderCandidateKind::BroadTrombone);
        const auto* remote = find_candidate(res, MeanderCandidateKind::RemoteMeander);
        REQUIRE(broad != nullptr);
        REQUIRE(remote != nullptr);
        CHECK_FALSE(broad->impedance_ok);
        CHECK_FALSE(broad->mode_conversion_ok);
        CHECK_FALSE(remote->peak_local_skew_ok);
    }

    SECTION("Board edge clearance blocks excursions when pair runs right beside Edge.Cuts") {
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.80, 18.0);
        bb.y1 = 15.3;  // N is at y=14.50, edge at 15.3 -> only 0.8 mm margin, cannot bulge outward!
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        const DiffPairTuneResult res = tune_diff_pair_skew(pcb, intent, &rules, opts);
        REQUIRE_FALSE(res.ok);
        const std::string j = format_diff_pair_tune_report_json(res);
        CHECK_THAT(j, ContainsSubstring("board edge clearance violation"));
    }

    SECTION("Individual foreign track, via, drill, filled zone, and extra keepout blockers are detected") {
        auto run_with_blocker = [&](auto add_blocker) {
            TunerBoardBuilder bb = make_asymmetric_launch_board(0.65, 16.0);
            add_blocker(bb);
            const KiCadPcb pcb = read_kicad_pcb(bb.build());
            DiffPairTuneOptions opts;
            opts.skew_limit_um = 50.0;
            opts.check_em_effective_skew = false;
            return tune_diff_pair_skew(pcb, intent, &rules, opts);
        };

        // Foreign track parallel along outward side of N
        const auto r_track = run_with_blocker([](TunerBoardBuilder& bb) {
            bb.segs.push_back({7.5, 15.0, 29.0, 15.0, 0.25, "F.Cu", "AUX"});
        });
        CHECK_FALSE(r_track.ok);

        // Foreign via row along outward side of N
        const auto r_via = run_with_blocker([](TunerBoardBuilder& bb) {
            for (double x = 8.0; x <= 28.0; x += 1.0) {
                bb.vias.push_back({x, 15.2, 0.6, 0.3, "F.Cu", "B.Cu", "AUX"});
            }
        });
        CHECK_FALSE(r_via.ok);

        // Foreign drill row along outward side of N (THT pads on B.Cu only so drill check triggers!)
        const auto r_drill = run_with_blocker([](TunerBoardBuilder& bb) {
            for (double x = 8.0; x <= 28.0; x += 1.2) {
                bb.pads.push_back({"H1", "1", x, 15.2, "B.Cu", "AUX", 0.3, 0.3, 0.4});
            }
        });
        CHECK_FALSE(r_drill.ok);

        // Foreign filled zone on F.Cu along outward side of N. A locked fill stays an obstacle.
        const auto r_zone = run_with_blocker([](TunerBoardBuilder& bb) {
            bb.foreign_zones.push_back({7.5, 14.9, 29.0, 20.0, "F.Cu", "AUX", true});
        });
        CHECK_FALSE(r_zone.ok);

        // KiCad fills an unlocked zone again, so the same shape as without the zone is legal (plan item 386).
        const auto r_free = run_with_blocker([](TunerBoardBuilder&) {});
        const auto r_movable = run_with_blocker([](TunerBoardBuilder& bb) {
            bb.foreign_zones.push_back({7.5, 14.9, 29.0, 20.0, "F.Cu", "AUX"});
        });
        REQUIRE(r_free.ok);
        CHECK(r_movable.ok);
        CHECK(r_movable.edits.add_segments.size() == r_free.edits.add_segments.size());
        CHECK(std::count(r_movable.notes.begin(), r_movable.notes.end(), MovableFills::refill_note("AUX")) == 1);
        CHECK(std::count(r_free.notes.begin(), r_free.notes.end(), MovableFills::refill_note("AUX")) == 0);

        // A strip of fill along the pair is legal while its minimum width stays free beside the shape.
        const auto r_wide_strip = run_with_blocker([](TunerBoardBuilder& bb) {
            bb.foreign_zones.push_back({1.0, 14.9, 44.0, 15.4, "F.Cu", "AUX"});
        });
        CHECK(r_wide_strip.ok);

        // Each shape would cut a narrower strip into two parts, so each shape is refused.
        const auto r_strip = run_with_blocker([](TunerBoardBuilder& bb) {
            bb.foreign_zones.push_back({1.0, 14.9, 44.0, 15.2, "F.Cu", "AUX"});
        });
        CHECK_FALSE(r_strip.ok);
        CHECK(std::any_of(r_strip.refusal_reasons.begin(), r_strip.refusal_reasons.end(), [](const std::string& s) {
            return s.find("the shape cuts the zone fill of net 'AUX' into two parts") != std::string::npos;
        }));

        // Caller extra_keepout_boxes_um blocking outward side of N
        TunerBoardBuilder bb = make_asymmetric_launch_board(0.65, 16.0);
        const KiCadPcb pcb = read_kicad_pcb(bb.build());
        DiffPairTuneOptions opts;
        opts.skew_limit_um = 50.0;
        opts.check_em_effective_skew = false;
        opts.extra_keepout_boxes_um.push_back({7500.0, 14800.0, 29000.0, 20000.0});
        const auto r_box = tune_diff_pair_skew(pcb, intent, &rules, opts);
        CHECK_FALSE(r_box.ok);
    }

    SECTION("Incomplete pair, delay budget without stackup, and zero-skew impedance refusal") {
        // Incomplete pair (no segments)
        TunerBoardBuilder empty_bb;
        empty_bb.pads.push_back({"U1", "1", 8.0, 14.0, "F.Cu", "DP_P"});
        empty_bb.pads.push_back({"U1", "2", 8.0, 14.5, "F.Cu", "DP_N"});
        empty_bb.pads.push_back({"U2", "1", 28.0, 14.0, "F.Cu", "DP_P"});
        empty_bb.pads.push_back({"U2", "2", 28.0, 14.5, "F.Cu", "DP_N"});
        const KiCadPcb empty_pcb = read_kicad_pcb(empty_bb.build());
        const auto r_inc = tune_diff_pair_skew(empty_pcb, intent, &rules);
        CHECK_FALSE(r_inc.ok);
        const auto c_inc = cleanup_native_diff_pair(empty_pcb, intent, &rules);
        CHECK_FALSE(c_inc.modified);
        CHECK_FALSE(c_inc.notes.empty());

        // Delay skew budget requested when stackup is missing
        const TunerBoardBuilder nostack = make_asymmetric_launch_board(0.60, 20.0, /*include_stackup=*/false);
        const KiCadPcb nostack_pcb = read_kicad_pcb(nostack.build());
        DiffPairTuneOptions delay_only;
        delay_only.skew_limit_ps = 1.5;
        const auto r_nodelay = tune_diff_pair_skew(nostack_pcb, intent, &rules, delay_only);
        CHECK_FALSE(r_nodelay.ok);

        // Zero net skew failing an impossible impedance target
        const TunerBoardBuilder bal = make_asymmetric_launch_board(0.0, 20.0);
        const KiCadPcb bal_pcb = read_kicad_pcb(bal.build());
        DiffPairTuneOptions bad_z;
        bad_z.skew_limit_um = 50.0;
        bad_z.target_impedance_ohm = 50.0;
        bad_z.impedance_tolerance_ohm = 2.0;
        const auto r_badz = tune_diff_pair_skew(bal_pcb, intent, &rules, bad_z);
        CHECK_FALSE(r_badz.ok);
        CHECK_FALSE(r_badz.refusal_reasons.empty());
    }
}

TEST_CASE("The pair tuner uses the cutouts of a keepout", "[diff_pair_tuner][zone_cutouts]") {
    const std::string plain = make_asymmetric_launch_board(0.60, 25.0).build();
    // The board is in the cutout of a keepout, so that the result is that of the board without the keepout.
    const std::string outer = "(polygon (pts (xy -90 -90) (xy 190 -90) (xy 190 190) (xy -90 190)))";
    const std::string cutout = "(polygon (pts (xy -80 -80) (xy 180 -80) (xy 180 180) (xy -80 180)))";
    const auto with_keepout = [&](const std::string& polygons) {
        std::string text = plain;
        text.insert(text.rfind(')'), "(zone (net 0) (net_name \"\") (layers \"F.Cu\" \"In1.Cu\" \"In2.Cu\" \"B.Cu\")"
                                     " (uuid \"ring\") (keepout (tracks not_allowed) (vias not_allowed)) " + polygons + ")\n");
        return read_kicad_pcb(text);
    };
    const auto rules = make_default_rules();
    DiffPairTuneOptions opts;
    opts.skew_limit_um = 50.0;
    opts.check_em_effective_skew = false;
    const auto tuned = [&](const KiCadPcb& pcb) { return tune_diff_pair_skew(pcb, make_dp_intent(), &rules, opts).modified; };
    CHECK_FALSE(tuned(with_keepout(outer)));
    CHECK(tuned(with_keepout(outer + cutout)));
}

TEST_CASE("Tuned differential-pair meanders preserve pad-center + via-barrel lengths within 1 um on reload",
          "[diff_pair_tuner][item1106]") {
    const TunerBoardBuilder bb = make_asymmetric_launch_board(0.70, 26.0, /*include_stackup=*/true);
    const KiCadPcb orig_pcb = read_kicad_pcb(bb.build());
    const KiCadDesignRules rules = make_default_rules();
    const DiffPairIntent intent = make_dp_intent();

    DiffPairTuneOptions opts;
    opts.skew_limit_um = 40.0;
    opts.check_em_effective_skew = false;
    const DiffPairTuneResult tuned = tune_diff_pair_skew(orig_pcb, intent, &rules, opts);
    REQUIRE(tuned.ok);
    REQUIRE(tuned.modified);

    const DiffPairReloadLengthReport rep =
        check_tuned_pair_reload_length_invariance(orig_pcb, intent, tuned, &rules, 1.0);
    REQUIRE(rep.checked);
    CHECK(rep.ok);
    CHECK(rep.max_delta_um < 1.0);
    REQUIRE(rep.pairs.size() == 1);
    CHECK(rep.pairs.front().endpoints_connected_before);
    CHECK(rep.pairs.front().endpoints_connected_after);
    CHECK(rep.pairs.front().delta_leg_p_um < 1.0);
    CHECK(rep.pairs.front().delta_leg_n_um < 1.0);
    CHECK(rep.pairs.front().delta_skew_um < 1.0);
}
