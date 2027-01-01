// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/dynamic_phase_hud.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_rule_support.hpp"
#include "native_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() /
               ("kr_d3_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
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

struct SegSpec {
    double x0, y0, x1, y1, w;
    std::string layer;
    std::string net;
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
    std::optional<double> die_length_mm;
    std::optional<double> die_delay_ps;
    double drill_mm = 0.0;
};

struct BoardBuilder {
    int num_layers = 4;  // 4 = F.Cu/In1/In2/B.Cu, 6 = F.Cu/In1(GND)/In2(sig)/In3(GND)/In4(GND)/B.Cu
    bool include_stackup = true;
    bool include_er = true;
    bool include_die_thickness = true;
    bool include_cu_thickness = true;
    bool include_solder_mask = true;
    bool include_in1_plane = true;
    bool include_in2_plane = true;
    bool in1_gap = false;
    double in1_gap_x0 = 20.0;
    double in1_gap_x1 = 24.0;
    bool split_in1_nets = false;
    bool asymmetric_stripline = false;
    std::vector<PadSpec> pads;
    std::vector<SegSpec> segs;
    std::vector<ViaSpec> vias;
    std::vector<KiCadBoardProperty> props;

    std::string build() const {
        std::ostringstream os;
        os << std::setprecision(9);  // Keep one-nanometer changes to track and pad coordinates.
        os << "(kicad_pcb\n";
        os << "\t(version 20260206)\n";
        os << "\t(generator \"pcbnew\")\n";
        os << "\t(generator_version \"10.0\")\n";
        os << "\t(general (thickness 1.6))\n";
        os << "\t(layers\n";
        os << "\t\t(0 \"F.Cu\" signal)\n";
        if (num_layers == 6) {
            os << "\t\t(4 \"In1.Cu\" power \"GND1\")\n";
            os << "\t\t(6 \"In2.Cu\" signal)\n";
            os << "\t\t(8 \"In3.Cu\" power \"GND2\")\n";
            os << "\t\t(10 \"In4.Cu\" signal)\n";
        } else if (num_layers == 4) {
            os << "\t\t(4 \"In1.Cu\" power \"GND\")\n";
            os << "\t\t(6 \"In2.Cu\" power \"GND2\")\n";
        }
        os << "\t\t(2 \"B.Cu\" signal)\n";
        os << "\t\t(25 \"Edge.Cuts\" user)\n";
        os << "\t)\n";

        os << "\t(setup\n";
        if (include_stackup) {
            os << "\t\t(stackup\n";
            if (include_solder_mask) {
                os << "\t\t\t(layer \"F.Mask\" (type \"Top Solder Mask\") (thickness 0.015) (epsilon_r 3.8))\n";
            }
            auto cu_line = [&](const char* name, double th) {
                os << "\t\t\t(layer \"" << name << "\" (type \"copper\")";
                if (include_cu_thickness) os << " (thickness " << th << ")";
                os << ")\n";
            };
            auto die_line = [&](const char* name, const char* type, double th, double er) {
                os << "\t\t\t(layer \"" << name << "\" (type \"" << type << "\") (material \"FR4\")";
                if (include_die_thickness) os << " (thickness " << th << ")";
                if (include_er) os << " (epsilon_r " << er << ")";
                os << ")\n";
            };
            cu_line("F.Cu", 0.035);
            if (num_layers == 6) {
                die_line("dielectric 1", "prepreg", 0.12, 4.2);
                cu_line("In1.Cu", 0.0175);
                die_line("dielectric 2", "core", asymmetric_stripline ? 0.12 : 0.18, 4.2);
                cu_line("In2.Cu", 0.0175);
                die_line("dielectric 3", "prepreg", asymmetric_stripline ? 0.24 : 0.18, 4.2);
                cu_line("In3.Cu", 0.0175);
                die_line("dielectric 4", "core", 0.50, 4.4);
                cu_line("In4.Cu", 0.0175);
                die_line("dielectric 5", "prepreg", 0.12, 4.2);
            } else if (num_layers == 4) {
                die_line("dielectric 1", "prepreg", 0.12, 4.2);
                cu_line("In1.Cu", 0.0175);
                die_line("dielectric 2", "core", 1.25, 4.4);
                cu_line("In2.Cu", 0.0175);
                die_line("dielectric 3", "prepreg", 0.12, 4.2);
            } else {
                die_line("dielectric 1", "core", 1.53, 4.4);
            }
            cu_line("B.Cu", 0.035);
            if (include_solder_mask) {
                os << "\t\t\t(layer \"B.Mask\" (type \"Bottom Solder Mask\") (thickness 0.015))\n";
            }
            os << "\t\t)\n";
        }
        os << "\t\t(pad_to_mask_clearance 0)\n";
        os << "\t)\n";

        for (const auto& prop : props) {
            os << "\t(property " << quote_kicad_string(prop.key) << " " << quote_kicad_string(prop.value) << ")\n";
        }

        // Group pads by footprint ref.
        std::vector<std::string> refs;
        for (const auto& p : pads) {
            if (std::find(refs.begin(), refs.end(), p.ref) == refs.end()) refs.push_back(p.ref);
        }
        int uid = 1;
        for (const auto& ref : refs) {
            std::string fp_layer = "F.Cu";
            for (const auto& p : pads) {
                if (p.ref == ref) {
                    fp_layer = p.layer;
                    break;
                }
            }
            os << "\t(footprint \"Test:FP\"\n";
            os << "\t\t(layer \"" << fp_layer << "\")\n";
            os << "\t\t(at 0 0)\n";
            os << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 0 0) (layer \"F.SilkS\"))\n";
            for (const auto& p : pads) {
                if (p.ref != ref) continue;
                os << "\t\t(pad \"" << p.num << "\" " << (p.drill_mm > 0.0 ? "thru_hole circle" : "smd rect")
                   << " (at " << p.x << " " << p.y << ") (size 0.5 0.25)";
                if (p.drill_mm > 0.0) {
                    os << " (drill " << p.drill_mm << ") (layers \"*.Cu\")";
                } else {
                    os << " (layers \"" << p.layer << "\")";
                }
                os << " (net \"" << p.net << "\")";
                if (p.die_length_mm) os << " (die_length " << *p.die_length_mm << ")";
                if (p.die_delay_ps) os << " (die_delay " << *p.die_delay_ps << ")";
                os << " (uuid \"10000000-0000-4000-8000-000000000" << std::setw(3) << std::setfill('0') << uid++
                   << "\"))\n";
            }
            os << "\t)\n";
        }

        os << "\t(gr_rect (start 0 0) (end 50 30) (stroke (width 0.1)) (layer \"Edge.Cuts\"))\n";

        for (const auto& s : segs) {
            os << "\t(segment (start " << s.x0 << " " << s.y0 << ") (end " << s.x1 << " " << s.y1 << ") (width "
               << s.w << ") (layer \"" << s.layer << "\") (net \"" << s.net
               << "\") (uuid \"20000000-0000-4000-8000-000000000" << std::setw(3) << std::setfill('0') << uid++
               << "\"))\n";
        }
        for (const auto& v : vias) {
            os << "\t(via (at " << v.x << " " << v.y << ") (size " << v.size << ") (drill " << v.drill
               << ") (layers \"" << v.l0 << "\" \"" << v.l1 << "\") (net \"" << v.net
               << "\") (uuid \"30000000-0000-4000-8000-000000000" << std::setw(3) << std::setfill('0') << uid++
               << "\"))\n";
        }

        auto emit_zone = [&](const char* layer, const char* net, double x0, double x1) {
            os << "\t(zone (net \"" << net << "\") (layer \"" << layer
               << "\") (uuid \"40000000-0000-4000-8000-000000000" << std::setw(3) << std::setfill('0') << uid++
               << "\")\n";
            os << "\t\t(polygon (pts (xy " << x0 << " 1) (xy " << x1 << " 1) (xy " << x1 << " 29) (xy " << x0
               << " 29)))\n";
            os << "\t\t(filled_polygon (layer \"" << layer << "\") (pts (xy " << x0 << " 1) (xy " << x1
               << " 1) (xy " << x1 << " 29) (xy " << x0 << " 29)))\n";
            os << "\t)\n";
        };

        if (num_layers >= 4 && include_in1_plane) {
            if (split_in1_nets) {
                emit_zone("In1.Cu", "GND", 1, 20);
                emit_zone("In1.Cu", "VCC_3V3", 20, 49);
            } else if (in1_gap) {
                os << "\t(zone (net \"GND\") (layer \"In1.Cu\") (uuid \"40000000-0000-4000-8000-000000000901\")\n";
                os << "\t\t(polygon (pts (xy 1 1) (xy 49 1) (xy 49 29) (xy 1 29)))\n";
                os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 1 1) (xy " << in1_gap_x0 << " 1) (xy "
                   << in1_gap_x0 << " 29) (xy 1 29)))\n";
                os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy " << in1_gap_x1
                   << " 1) (xy 49 1) (xy 49 29) (xy " << in1_gap_x1 << " 29)))\n";
                os << "\t)\n";
            } else {
                emit_zone("In1.Cu", "GND", 1, 49);
            }
        }
        if (num_layers == 4 && include_in2_plane) {
            emit_zone("In2.Cu", "GND", 1, 49);
        }
        if (num_layers == 6) {
            emit_zone("In3.Cu", "GND", 1, 49);
        }

        os << "\t(embedded_fonts no)\n";
        os << ")\n";
        return os.str();
    }
};

// Build the opposing-bend (S-bend) fixture:
//   * Pitch = 0.40 mm (w = 0.20 mm, edge gap = 0.20 mm)
//   * Bend 1 at x ~ 12 mm turns +X -> +Y (downward, P on outside -> P picks up +0.80 mm)
//   * Vertical trunk y ~ 8.4 .. 16.0 mm carries signed mismatch +0.80 mm
//   * Bend 2 at y ~ 16 mm turns +Y -> +X (rightward, N on outside -> N picks up +0.80 mm, cancelling skew!)
//   * Final end-to-end mismatch = 0.000 mm!
BoardBuilder make_opposing_bend_board(bool include_stackup, bool invert_bends = false) {
    BoardBuilder b;
    b.include_stackup = include_stackup;

    DiffPairIntent intent;
    intent.name = "S_BEND";
    intent.net_p = "S_BEND_P";
    intent.net_n = "S_BEND_N";
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 200.0;
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 10.0;
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.skew_limit_um = 200.0;
    intent.budgets.uncoupled_length_limit_um = 1500.0;
    intent.budgets.edge_rate_ps = 35.0;
    b.props.push_back(encode_pair_intent_property(intent));

    if (!invert_bends) {
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "S_BEND_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "S_BEND_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 16.0, "F.Cu", "S_BEND_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 16.4, "F.Cu", "S_BEND_N", std::nullopt, std::nullopt},
        };
        // Leg P: (5,8)->(12.4,8)->(12.4,16)->(25,16)  len = 7.4 + 8.0 + 12.6 = 28.0 mm
        // Leg N: (5,8.4)->(12,8.4)->(12,16.4)->(25,16.4) len = 7.0 + 8.0 + 13.0 = 28.0 mm
        b.segs = {
            {5.0, 8.0, 12.4, 8.0, 0.20, "F.Cu", "S_BEND_P"},
            {12.4, 8.0, 12.4, 16.0, 0.20, "F.Cu", "S_BEND_P"},
            {12.4, 16.0, 25.0, 16.0, 0.20, "F.Cu", "S_BEND_P"},
            {5.0, 8.4, 12.0, 8.4, 0.20, "F.Cu", "S_BEND_N"},
            {12.0, 8.4, 12.0, 16.4, 0.20, "F.Cu", "S_BEND_N"},
            {12.0, 16.4, 25.0, 16.4, 0.20, "F.Cu", "S_BEND_N"},
        };
    } else {
        // Inverted S-bend: Bend 1 turns UP (-Y) so N is on the outside (negative P - N peak = -0.80 mm!)
        b.pads = {
            {"U1", "1", 5.0, 16.0, "F.Cu", "S_BEND_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 16.4, "F.Cu", "S_BEND_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "F.Cu", "S_BEND_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "F.Cu", "S_BEND_N", std::nullopt, std::nullopt},
        };
        // Leg P: (5,16)->(12,16)->(12,8)->(25,8)  len = 7.0 + 8.0 + 13.0 = 28.0 mm
        // Leg N: (5,16.4)->(12.4,16.4)->(12.4,8.4)->(25,8.4) len = 7.4 + 8.0 + 12.6 = 28.0 mm
        b.segs = {
            {5.0, 16.0, 12.0, 16.0, 0.20, "F.Cu", "S_BEND_P"},
            {12.0, 16.0, 12.0, 8.0, 0.20, "F.Cu", "S_BEND_P"},
            {12.0, 8.0, 25.0, 8.0, 0.20, "F.Cu", "S_BEND_P"},
            {5.0, 16.4, 12.4, 16.4, 0.20, "F.Cu", "S_BEND_N"},
            {12.4, 16.4, 12.4, 8.4, 0.20, "F.Cu", "S_BEND_N"},
            {12.4, 8.4, 25.0, 8.4, 0.20, "F.Cu", "S_BEND_N"},
        };
    }
    return b;
}

}  // namespace

TEST_CASE("An arc can connect to a track or pad between its endpoints", "[diff_pair_inspector][item90]") {
    auto pcb = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/arc-pair.kicad_pcb");
    DiffPairIntent intent;
    intent.name = "DP";
    intent.net_p = "DP_P";
    intent.net_n = "DP_N";
    auto& arc = pcb.arcs.front();
    auto& track = pcb.segments.front();
    REQUIRE(track.net_name == intent.net_p);
    track.start_um = {10000, 12000};
    track.end_um = {18000, 12000};
    auto tail = track;
    tail.start_um = track.end_um;
    tail.end_um = {18000, 14000};
    pcb.segments.push_back(tail);

    SECTION("The track starts on the arc") {
        const auto report = inspect_diff_pair(pcb, intent);
        REQUIRE(report.geometry_complete);
        CHECK(report.leg_p.copper_length_um == Approx(10000 + 1000 * std::acos(-1.0)));
    }
    SECTION("The order of the arc points does not change the path") {
        std::swap(arc.start_um, arc.end_um);
        const auto report = inspect_diff_pair(pcb, intent);
        REQUIRE(report.geometry_complete);
        CHECK(report.leg_p.copper_length_um == Approx(10000 + 1000 * std::acos(-1.0)));
    }
    SECTION("The track stops 0.5 mm from the centerline") {
        pcb.segments.front().start_um.y -= 500;
        pcb.segments.front().end_um.y -= 500;
        pcb.segments.back().start_um.y -= 500;
        CHECK_FALSE(inspect_diff_pair(pcb, intent).geometry_complete);
    }
    SECTION("The other half of the circle has no copper") {
        pcb.segments.front().start_um.y = 16000;
        CHECK_FALSE(inspect_diff_pair(pcb, intent).geometry_complete);
    }
    SECTION("An arc can start on another arc") {
        KiCadArc next = arc;
        next.start_um = pcb.segments.front().start_um;
        next.mid_um = {14000, 8000};
        next.end_um = pcb.segments.front().end_um;
        pcb.arcs.push_back(next);
        pcb.segments.erase(pcb.segments.begin());
        const auto report = inspect_diff_pair(pcb, intent);
        REQUIRE(report.geometry_complete);
        CHECK(report.leg_p.copper_length_um == Approx(2000 + 5000 * std::acos(-1.0)));
    }
    SECTION("A via connects the arc to the track on the back") {
        for (auto& s : pcb.segments) {
            if (s.net_name == intent.net_p) s.layer = "B.Cu";
        }
        pcb.footprints.back().pads.front().copper_layers = {"B.Cu"};
        CHECK_FALSE(inspect_diff_pair(pcb, intent).geometry_complete);
        KiCadVia via;
        via.net_name = intent.net_p;
        via.size_um = 600;
        via.drill_um = 300;
        via.position_um = arc.mid_um;
        via.span_layers = {"F.Cu", "B.Cu"};
        pcb.vias.push_back(via);
        const auto report = inspect_diff_pair(pcb, intent);
        REQUIRE(report.geometry_complete);
        CHECK(report.leg_p.copper_length_um == Approx(10000 + 1000 * std::acos(-1.0)));
    }
    SECTION("The source pad touches the interior of a longer arc") {
        arc.start_um = {10000, 16000};
        const auto report = inspect_diff_pair(pcb, intent);
        REQUIRE(report.geometry_complete);
        CHECK(report.leg_p.copper_length_um == Approx(10000 + 1000 * std::acos(-1.0)));
    }
}

TEST_CASE("The inspector measures both directions of a semicircular pair", "[diff_pair_inspector][item90]") {
    BoardBuilder b;
    b.pads = {
        {"U1", "1", 10, 15, "F.Cu", "A_P", {}, {}}, {"J1", "1", 20, 15, "F.Cu", "A_P", {}, {}},
        {"U1", "2", 10.4, 15, "F.Cu", "A_N", {}, {}}, {"J1", "2", 19.6, 15, "F.Cu", "A_N", {}, {}},
    };
    auto raw = b.build();
    raw.insert(raw.rfind(')'), R"pcb(
        (arc (start 10 15) (mid 15 10) (end 20 15) (width 0.2) (layer "F.Cu") (net "A_P"))
        (arc (start 19.6 15) (mid 15 10.4) (end 10.4 15) (width 0.2) (layer "F.Cu") (net "A_N"))
    )pcb");
    const auto pcb = read_kicad_pcb(raw);
    DiffPairIntent intent;
    intent.name = "A";
    intent.net_p = "A_P";
    intent.net_n = "A_N";
    intent.preferred_gap_um = 200;
    const auto report = inspect_diff_pair(pcb, intent);
    REQUIRE(report.geometry_complete);
    CHECK(report.polarity_preserved);
    CHECK(report.leg_p.copper_length_um == Approx(5000 * std::acos(-1.0)));
    CHECK(report.leg_n.copper_length_um == Approx(4600 * std::acos(-1.0)));
    CHECK(report.delay_available);
    CHECK(pcb.serialize() == raw);
}

namespace {
BoardBuilder pair_total_board() {
    BoardBuilder b;
    b.num_layers = 2;
    b.include_in1_plane = b.include_in2_plane = false;
    b.pads = {
        {"U1", "1", 10, 10, "F.Cu", "DP_P", {}, {}}, {"J1", "1", 20, 10, "F.Cu", "DP_P", {}, {}},
        {"U1", "2", 11, 10.5, "F.Cu", "DP_N", {}, {}}, {"J1", "2", 19, 10.5, "F.Cu", "DP_N", {}, {}},
    };
    b.segs = {{10, 10, 20, 10, 0.2, "F.Cu", "DP_P"}, {11, 10.5, 19, 10.5, 0.2, "F.Cu", "DP_N"}};
    return b;
}

KiCadDesignRules total_rules() {
    KiCadDesignRules rules;
    rules.custom_rules = parse_kicad_dru_rules(R"rules((version 1)
        (rule "total" (constraint diff_pair_gap (min 0.29mm) (max 0.31mm))
                      (constraint diff_pair_uncoupled (max 1.5mm))))rules");
    return rules;
}

void add_launch_rule(KiCadDesignRules& rules, const std::string& severity) {
    auto rule = parse_kicad_dru_rules(R"rules((version 1)
        (rule "launch" (condition "A.intersectsArea('launch')")
                       (constraint diff_pair_uncoupled (max 10mm))))rules").at(0);
    rule.severity = severity;
    rules.custom_rules.push_back(rule);
}
}  // namespace

TEST_CASE("Only a plan with a pair stage applies the KiCad total", "[diff_pair_inspector][item569]") {
    const auto pcb = read_kicad_pcb(pair_total_board().build());
    const auto text = R"((rule "total" (constraint diff_pair_uncoupled (max 1.5mm))))";
    RuleJob job{{RuleStage::Routing}, {}};
    CHECK_FALSE(analyze_kicad_rules(text, pcb, {}, job).ignored.empty());
    job.features.push_back(RuleFeature::DiffPairStage);
    const auto report = analyze_kicad_rules(text, pcb, {}, job);
    CHECK(report.ignored.empty());
    const auto& stages = report.rules.at(0).constraints.at(0).stages;
    CHECK(stages.at(static_cast<std::size_t>(RuleStage::Routing)).state == RuleState::Applied);
}

TEST_CASE("Two separate ends exceed the total uncoupled length", "[diff_pair_inspector][item569]") {
    auto b = pair_total_board();
    auto rules = total_rules();
    const auto pcb = read_kicad_pcb(b.build());
    DiffPairInspectOptions opt;
    opt.uncoupled_length_limit_um = 1000;
    const auto report = inspect_diff_pair_by_name(pcb, "DP", &rules, opt);
    REQUIRE(report.geometry_complete);
    CHECK(report.check_uncoupled_length.status == CheckStatus::Pass);
    CHECK(report.max_uncoupled_length_um == Approx(1000));
    REQUIRE(report.uncoupled_runs.size() == 2);
    CHECK(report.uncoupled_runs.front().start_um.x == Approx(10000));
    CHECK(report.uncoupled_runs.back().end_um.x == Approx(20000));
    REQUIRE(report.uncoupled_totals.size() == 1);
    const auto& t = report.uncoupled_totals.front();
    CHECK(t.rule == "total");
    CHECK(t.limit_um == 1500);
    CHECK(t.length_p_um == Approx(10000));
    CHECK(t.length_n_um == Approx(8000));
    CHECK(t.credited_n_um == Approx(8000));
    CHECK(t.total_um == Approx(2000));
    CHECK(t.check.status == CheckStatus::Fail);
    CHECK(report.overall_status == CheckStatus::Fail);
    const auto json = format_diff_pair_report_json(report);
    CHECK_THAT(json, ContainsSubstring("\"kind\": \"uncoupled_total_exceeded\""));
    CHECK_THAT(json, ContainsSubstring("\"credited_n_mm\": 8, \"total_mm\": 2, \"limit_mm\": 1.5"));
    rules.custom_rules.front().constraints.back().max_um = 2000;
    const auto equal = inspect_diff_pair_by_name(pcb, "DP", &rules);
    CHECK_FALSE(equal.uncoupled_length_limit_um);
    CHECK(equal.uncoupled_totals.at(0).check.status == CheckStatus::Pass);
    opt.uncoupled_length_limit_um = 999;
    CHECK(inspect_diff_pair_by_name(pcb, "DP", &rules, opt).check_uncoupled_length.status == CheckStatus::Fail);
    CHECK(inspect_diff_pair_by_name(pcb, "DP").uncoupled_totals.empty());
}

TEST_CASE("KiCad credit follows the track layer, gap and rule scope", "[diff_pair_inspector][item569]") {
    auto b = pair_total_board();
    auto rules = total_rules();
    b.segs[1].x1 = 15;
    b.segs.push_back({19, 10.5, 15, 10.5, 0.2, "F.Cu", "DP_N"});
    auto inspect = [&] { return inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "DP", &rules); };
    SECTION("A split and reversed track retains its credit") {
        CHECK(inspect().uncoupled_totals.at(0).total_um == Approx(2000));
    }
    SECTION("The layer changes at a via") {
        b.segs.back().layer = b.pads.back().layer = "B.Cu";
        b.vias.push_back({15, 10.5, 0.5, 0.3, "F.Cu", "B.Cu", "DP_N"});
        CHECK(inspect().uncoupled_totals.at(0).total_um == Approx(6000));
        auto back = rules.custom_rules.front();
        back.name = "back";
        back.layer_filter = "B.Cu";
        rules.custom_rules.push_back(back);
        const auto r = inspect();
        REQUIRE(r.uncoupled_totals.size() == 2);
        CHECK(r.uncoupled_totals[0].length_n_um == Approx(4000));
        CHECK(r.uncoupled_totals[1].rule == "back");
        CHECK(r.uncoupled_totals[1].total_um == Approx(4000));
        CHECK_THAT(format_diff_pair_report_json(r), ContainsSubstring("\"rule\": \"back\""));
    }
    SECTION("Both gap limits apply") {
        for (double y : {10.4, 10.6}) {
            b.segs[1].y0 = b.segs[1].y1 = b.segs[2].y0 = b.segs[2].y1 = y;
            b.pads[2].y = b.pads[3].y = y;
            CHECK(inspect().uncoupled_totals.at(0).total_um == Approx(10000));
        }
    }
    SECTION("Other copper separates the tracks") {
        b.segs.push_back({10.5, 10.25, 19.5, 10.25, 0.1, "F.Cu", "OTHER"});
        CHECK(inspect().uncoupled_totals.at(0).credited_n_um == 0);
        b.segs.back().layer = "B.Cu";
        CHECK(inspect().uncoupled_totals.at(0).credited_n_um == Approx(8000));
        b.vias.push_back({11, 10.25, 0.1, 0.05, "F.Cu", "B.Cu", "OTHER"});
        CHECK(inspect().uncoupled_totals.at(0).credited_n_um == Approx(4000));
    }
    SECTION("A tune pattern excludes a member from both lengths") {
        auto text = b.build();
        text.insert(text.rfind(')'), R"pcb((generated (type tuning_pattern)
            (members "20000000-0000-4000-8000-000000000006")) )pcb");
        const auto r = inspect_diff_pair_by_name(read_kicad_pcb(text), "DP", &rules);
        CHECK(r.uncoupled_totals.at(0).length_n_um == Approx(4000));
        CHECK(r.uncoupled_totals.at(0).credited_n_um == Approx(4000));
    }
    SECTION("Only the last applicable rule for each constraint has effect") {
        auto& rule = rules.custom_rules.front();
        rule.condition = "A.inDiffPair('DP') && A.NetName != 'OTHER' && A.hasNetclass('Default')";
        CHECK(inspect().uncoupled_totals.at(0).total_um == Approx(2000));
        rule.condition = "A.NetName == 'OTHER'";
        CHECK(inspect().uncoupled_totals.empty());
        rule.condition = "A.intersectsArea('launch')";
        const auto r = inspect();
        CHECK(r.uncoupled_totals.at(0).check.status == CheckStatus::Unavailable);
        CHECK_THAT(format_diff_pair_report_json(r), ContainsSubstring("\"status\": \"unassessed\""));
        rule.condition.clear();
        rule.severity = "ignore";
        CHECK(inspect().uncoupled_totals.empty());
    }
}

TEST_CASE("KiCad excludes diverging tracks from the coupled length", "[diff_pair_inspector][item569]") {
    auto b = pair_total_board();
    auto rules = total_rules();
    auto& gap = rules.custom_rules.front().constraints.front();
    b.segs[1].x0 = b.pads[2].x = 10;
    auto inspect = [&](double end_x, double dy) {
        b.segs[0].x1 = b.segs[1].x1 = b.pads[1].x = b.pads[3].x = end_x;
        b.segs[1].y1 = b.pads[3].y = 10.5 + dy;
        const auto r = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "DP", &rules);
        REQUIRE(r.geometry_complete);
        return r.uncoupled_totals.at(0);
    };
    SECTION("A 45-degree breakout starts within the gap limits") {
        gap.min_um = 100;
        gap.max_um = 500;
        const auto t = inspect(12, 2);
        CHECK(t.credited_n_um == 0);
        CHECK(t.total_um == Approx(2828.427));
        CHECK(t.check.status == CheckStatus::Fail);
    }
    SECTION("The intersection crosses each KiCad coordinate limit") {
        for (double dy : {0.175, 0.003, 0.002318, -0.002340}) {
            CAPTURE(dy);
            const auto t = inspect(20, dy);
            CHECK(t.check.status == CheckStatus::Fail);
            CHECK(t.credited_n_um == 0);
            CHECK(t.total_um == Approx(std::hypot(10.0, dy) * 1000).margin(0.001));
        }
        for (double dy : {0.002, 0.002317, -0.002339}) {
            CAPTURE(dy);
            const auto t = inspect(20, dy);
            CHECK(t.check.status == CheckStatus::Pass);
            CHECK(t.credited_n_um == Approx(10000).margin(0.001));
        }
    }
    SECTION("The far end of a nearly parallel track exceeds the gap limit") {
        gap.max_um = 301;
        CHECK(inspect(20, 0.002).credited_n_um == 0);
    }
    SECTION("The projection leaves one nanometer above a zero limit") {
        rules.custom_rules.front().constraints.back().max_um = 0;
        const auto t = inspect(20, -0.002339);
        CHECK(t.check.status == CheckStatus::Fail);
        CHECK(t.total_um == Approx(0.001));
        CHECK_THAT(t.check.summary, ContainsSubstring("0.000001 mm"));
        CHECK(inspect(20, 0.002317).check.status == CheckStatus::Pass);
    }
}

TEST_CASE("An unknown exception cannot suppress a possible error", "[diff_pair_inspector][item569]") {
    const auto pcb = read_kicad_pcb(pair_total_board().build());
    for (const auto* severity : {"ignore", "warning"}) {
        CAPTURE(severity);
        auto rules = total_rules();
        add_launch_rule(rules, severity);
        auto inspect = [&] { return inspect_diff_pair_by_name(pcb, "DP", &rules).uncoupled_totals.at(0); };
        const auto t = inspect();
        CHECK(t.check.status == CheckStatus::Unavailable);
        CHECK_THAT(t.check.unavailable_reason, ContainsSubstring("launch"));
        CHECK(t.severity == "error");
        rules.custom_rules.front().condition = "A.intersectsArea('other')";
        CHECK(inspect().severity == "error");
        rules.custom_rules.front().condition = "A.NetName == 'OTHER'";
        CHECK(inspect().severity == severity);
        auto definite = rules.custom_rules.front();
        definite.condition.clear();
        definite.severity = "warning";
        rules.custom_rules.front().condition.clear();
        rules.custom_rules.insert(rules.custom_rules.begin() + 1, definite);
        CHECK(inspect().severity == "warning");
    }
}

TEST_CASE("KiCad credits the negative arc at the radius limit", "[diff_pair_inspector][item569]") {
    auto rules = total_rules();
    rules.custom_rules.front().constraints.back().max_um = 50;
    auto inspect = [&](double inner, bool partial = false) {
        auto b = pair_total_board();
        b.segs.clear();
        std::ostringstream arcs;
        arcs << std::fixed << std::setprecision(6);
        for (int leg = 0; leg < 2; ++leg) {
            const double radius = inner + 0.5 * leg;
            const double sweep = std::acos(-1.0) / (partial && !leg ? 4 : 2);
            auto& a = b.pads[2 * leg];
            auto& z = b.pads[2 * leg + 1];
            a.x = 10 + radius;
            a.y = 10;
            z.x = 10 + radius * std::cos(sweep);
            z.y = 10 + radius * std::sin(sweep);
            arcs << "(arc (start " << a.x << " " << a.y << ") (mid " << 10 + radius * std::cos(sweep / 2)
                 << " " << 10 + radius * std::sin(sweep / 2) << ") (end " << z.x << " " << z.y
                 << ") (width 0.2) (layer \"F.Cu\") (net \"" << a.net << "\"))\n";
        }
        auto raw = b.build();
        raw.insert(raw.rfind(')'), arcs.str());
        const auto r = inspect_diff_pair_by_name(read_kicad_pcb(raw), "DP", &rules);
        REQUIRE(r.geometry_complete);
        return r.uncoupled_totals.at(0);
    };
    const auto small = inspect(0.4);
    CHECK(small.check.status == CheckStatus::Fail);
    CHECK(small.total_um == Approx(1413.7).margin(0.05));
    const auto equal = inspect(0.5);
    CHECK(equal.credited_n_um == Approx(1570.8).margin(0.05));
    CHECK(equal.check.status == CheckStatus::Pass);
    CHECK(inspect(0.6).check.status == CheckStatus::Pass);
    CHECK(inspect(0.5, true).total_um == Approx(785.4).margin(0.05));
    rules.custom_rules.front().constraints.back().max_um = 0;
    CHECK(inspect(0.5).check.status == CheckStatus::Pass);
    CHECK(inspect(0.499999).check.status == CheckStatus::Fail);
    CHECK(inspect(0.500001).check.status == CheckStatus::Pass);
}

TEST_CASE("The pair stage restores both legs when the total fails", "[diff_pair_inspector][item569]") {
    auto b = pair_total_board();
    b.segs.clear();
    const auto pcb = read_kicad_pcb(b.build());
    Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.vias.push_back({"Via[0-1]_600:300_um", 600, 300, 0, 1});
    for (int i = 0; i < 2; ++i) {
        Net net;
        net.name = i == 0 ? "DP_P" : "DP_N";
        net.width = 200;
        net.clearance = 150;
        net.via = 0;
        for (const auto& pad : b.pads) {
            if (pad.net != net.name) continue;
            const Vec2 at{pad.x * 1000, -pad.y * 1000};
            const auto box = Shape::polygon({at + Vec2{-250, -125}, at + Vec2{250, -125},
                                             at + Vec2{250, 125}, at + Vec2{-250, 125}});
            net.pads.push_back(static_cast<int>(board.pads.size()));
            board.pads.push_back({pad.ref, pad.num, i, at, {{0, box}}});
        }
        board.nets.push_back(net);
    }
    NativePlanInputs inputs{pcb, {}, {}, {}};
    RoutingPlanRunnerOptions options;
    options.native = &inputs;
    DiffPairsStageParams params;
    auto& spec = params.pair_rules.emplace_back();
    spec.name = "DP";
    spec.width_um = 200;
    spec.gap_um = 300;
    RoutingPlan plan;
    plan.stages = {{"pairs", PlanStageKind::DiffPairs, true, true, false, params},
                   {"verify", PlanStageKind::Verify, true, true, false, VerifyStageParams{}}};
    const auto pass = RoutingPlanRunner(options).run(board, plan);
    INFO(pass.stages.at(0).error);
    REQUIRE(pass.stages.at(0).ok);
    CHECK_FALSE(read_kicad_pcb(pass.native_pcb_text).segments.empty());
    for (const char* raw_severity : {"", "ignore", "warning"}) {
        const std::string severity(raw_severity);
        CAPTURE(severity);
        inputs.rules = total_rules();
        if (!severity.empty()) add_launch_rule(inputs.rules, severity);
        const auto fail = RoutingPlanRunner(options).run(board, plan);
        REQUIRE_FALSE(fail.stages.at(0).ok);
        const auto reason = severity.empty() ? "total uncoupled length" : "Unknown scope for rule 'launch'";
        CHECK_THAT(fail.stages.at(0).error, ContainsSubstring(reason));
        CHECK(fail.native_pcb_text == pcb.raw_text);
        REQUIRE(fail.result.nets.size() == 2);
        for (const auto& net : fail.result.nets) {
            CHECK(net.wires.empty());
            CHECK(net.vias.empty());
        }
    }
}

TEST_CASE("Two opposite bends cancel end-to-end while locating signed peak at first bend", "[diff_pair_inspector]") {
    // 1. Positive peak (P on outside of Bend 1)
    {
        const KiCadPcb pcb = read_kicad_pcb(make_opposing_bend_board(/*include_stackup=*/true).build());
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "S_BEND");

        REQUIRE(rep.geometry_complete);
        CHECK(rep.polarity_preserved);
        CHECK(rep.overall_status == CheckStatus::Pass);
        CHECK(rep.check_connectivity.status == CheckStatus::Pass);
        CHECK(rep.check_length_skew.status == CheckStatus::Pass);
        CHECK(rep.check_delay_skew.status == CheckStatus::Pass);
        CHECK(rep.check_uncoupled_length.status == CheckStatus::Pass);
        CHECK(rep.check_impedance_band.status == CheckStatus::Pass);
        CHECK(rep.check_reference_copper.status == CheckStatus::Pass);
        CHECK(rep.check_return_vias.status == CheckStatus::Pass);
        CHECK(rep.check_crosstalk_screening.status == CheckStatus::Deferred);

        // Near-zero final mismatch due to opposing-bend cancellation.
        CHECK(rep.leg_p.copper_length_um == Approx(28000.0).margin(1.0));
        CHECK(rep.leg_n.copper_length_um == Approx(28000.0).margin(1.0));
        CHECK(std::abs(rep.end_to_end_copper_mismatch_um) < 1.0);
        CHECK(std::abs(rep.end_to_end_length_mismatch_um) < 1.0);
        REQUIRE(rep.end_to_end_delay_skew_ps.has_value());
        CHECK(std::abs(*rep.end_to_end_delay_skew_ps) < 0.01);

        // Signed peak local mismatch located RIGHT AT Bend 1 (+0.80 mm = +800 um on P at (12.4, 8.4) mm)!
        REQUIRE(rep.peak_local_length_mismatch.valid);
        CHECK(rep.peak_local_length_mismatch.sign == "+");
        CHECK(rep.peak_local_length_mismatch.leg == "P");
        CHECK(rep.peak_local_length_mismatch.layer == "F.Cu");
        CHECK(rep.peak_local_length_mismatch.signed_value == Approx(800.0).margin(5.0));
        CHECK(rep.peak_local_length_mismatch.pos_um.x == Approx(12400.0).margin(50.0));
        CHECK(rep.peak_local_length_mismatch.pos_um.y == Approx(8400.0).margin(50.0));
        CHECK(rep.peak_local_length_mismatch.distance_from_source_um == Approx(7800.0).margin(50.0));

        // Signed peak local delay skew also locates at Bend 1 (~4.58 ps for 0.8 mm on FR4 microstrip)!
        REQUIRE(rep.peak_local_delay_skew.valid);
        CHECK(rep.peak_local_delay_skew.sign == "+");
        CHECK(rep.peak_local_delay_skew.leg == "P");
        CHECK(rep.peak_local_delay_skew.signed_value > 4.0);
        CHECK(rep.peak_local_delay_skew.signed_value < 5.5);
        CHECK(rep.peak_local_delay_skew.pos_um.x == Approx(12400.0).margin(50.0));
        CHECK(rep.peak_local_delay_skew.pos_um.y == Approx(8400.0).margin(50.0));
    }

    // 2. Negative peak (N on outside of Bend 1 -> signed P - N = -0.80 mm)
    {
        const KiCadPcb pcb = read_kicad_pcb(make_opposing_bend_board(/*include_stackup=*/true, /*invert=*/true).build());
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "S_BEND");
        REQUIRE(rep.geometry_complete);
        CHECK(std::abs(rep.end_to_end_length_mismatch_um) < 1.0);
        REQUIRE(rep.peak_local_length_mismatch.valid);
        CHECK(rep.peak_local_length_mismatch.sign == "-");
        CHECK(rep.peak_local_length_mismatch.leg == "N");
        CHECK(rep.peak_local_length_mismatch.signed_value == Approx(-800.0).margin(5.0));
        CHECK(rep.peak_local_length_mismatch.pos_um.x == Approx(12400.0).margin(50.0));
        CHECK(rep.peak_local_length_mismatch.pos_um.y == Approx(16000.0).margin(50.0));
        CHECK(rep.peak_local_delay_skew.sign == "-");
        CHECK(rep.peak_local_delay_skew.leg == "N");
    }

    // 3. 45-degree mitered opposing bends: analytical single-45 bend mismatch = 2 * pitch * (sqrt(2) - 1)
    {
        const double p = 0.40;
        const double miter = 0.5 * p * (std::sqrt(2.0) - 1.0);  // ~0.0828427 mm
        BoardBuilder b;
        b.include_stackup = true;
        DiffPairIntent intent;
        intent.name = "MITER45";
        intent.net_p = "MITER45_P";
        intent.net_n = "MITER45_N";
        intent.preferred_width_um = 200.0;
        intent.preferred_gap_um = 200.0;
        b.props.push_back(encode_pair_intent_property(intent));

        // Centerline: (5, 10) -> (12, 10) -> (18, 16) -> (26, 16) (45 deg down-right, then back to +X!)
        b.pads = {
            {"U1", "1", 5.0, 10.0 - 0.5 * p, "F.Cu", "MITER45_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 10.0 + 0.5 * p, "F.Cu", "MITER45_N", std::nullopt, std::nullopt},
            {"J1", "1", 26.0, 16.0 - 0.5 * p, "F.Cu", "MITER45_P", std::nullopt, std::nullopt},
            {"J1", "2", 26.0, 16.0 + 0.5 * p, "F.Cu", "MITER45_N", std::nullopt, std::nullopt},
        };
        const double c1x = 12.0, c1y = 10.0;
        const double c2x = 18.0, c2y = 16.0;
        b.segs = {
            // P (outer at c1, inner at c2)
            {5.0, c1y - 0.5 * p, c1x + miter, c1y - 0.5 * p, 0.20, "F.Cu", "MITER45_P"},
            {c1x + miter, c1y - 0.5 * p, c2x + miter, c2y - 0.5 * p, 0.20, "F.Cu", "MITER45_P"},
            {c2x + miter, c2y - 0.5 * p, 26.0, c2y - 0.5 * p, 0.20, "F.Cu", "MITER45_P"},
            // N (inner at c1, outer at c2)
            {5.0, c1y + 0.5 * p, c1x - miter, c1y + 0.5 * p, 0.20, "F.Cu", "MITER45_N"},
            {c1x - miter, c1y + 0.5 * p, c2x - miter, c2y + 0.5 * p, 0.20, "F.Cu", "MITER45_N"},
            {c2x - miter, c2y + 0.5 * p, 26.0, c2y + 0.5 * p, 0.20, "F.Cu", "MITER45_N"},
        };

        const KiCadPcb pcb = read_kicad_pcb(b.build());
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "MITER45");
        REQUIRE(rep.geometry_complete);
        CHECK(std::abs(rep.end_to_end_length_mismatch_um) < 1.0);
        const double expected_peak_um = 2.0 * (p * 1000.0) * (std::sqrt(2.0) - 1.0);  // ~331.37 um
        REQUIRE(rep.peak_local_length_mismatch.valid);
        CHECK(rep.peak_local_length_mismatch.sign == "+");
        CHECK(rep.peak_local_length_mismatch.signed_value == Approx(expected_peak_um).margin(5.0));
        // Peak sits right at the first 45-degree bend (around x ~ 12.1 mm), not at bend 2 (x ~ 18 mm)!
        CHECK(rep.peak_local_length_mismatch.pos_um.x < 13000.0);
    }
}

TEST_CASE("Removing stackup preserves identical geometric findings and explains unavailable delay/impedance",
          "[diff_pair_inspector]") {
    const KiCadPcb with_stackup = read_kicad_pcb(make_opposing_bend_board(/*include_stackup=*/true).build());
    const KiCadPcb without_stackup = read_kicad_pcb(make_opposing_bend_board(/*include_stackup=*/false).build());

    const DiffPairInspectReport r_with = inspect_diff_pair_by_name(with_stackup, "S_BEND");
    const DiffPairInspectReport r_no = inspect_diff_pair_by_name(without_stackup, "S_BEND");

    // Exact identity of every geometric finding when stackup is removed!
    REQUIRE(r_no.geometry_complete);
    CHECK(r_no.polarity_preserved == r_with.polarity_preserved);
    CHECK(r_no.leg_p.copper_length_um == Approx(r_with.leg_p.copper_length_um).margin(1e-6));
    CHECK(r_no.leg_n.copper_length_um == Approx(r_with.leg_n.copper_length_um).margin(1e-6));
    CHECK(r_no.end_to_end_copper_mismatch_um == Approx(r_with.end_to_end_copper_mismatch_um).margin(1e-6));
    CHECK(r_no.end_to_end_length_mismatch_um == Approx(r_with.end_to_end_length_mismatch_um).margin(1e-6));
    CHECK(r_no.combined_coupled_fraction == Approx(r_with.combined_coupled_fraction).margin(1e-6));
    CHECK(r_no.max_uncoupled_length_um == Approx(r_with.max_uncoupled_length_um).margin(1e-6));
    REQUIRE(r_no.uncoupled_runs.size() == r_with.uncoupled_runs.size());
    for (std::size_t i = 0; i < r_no.uncoupled_runs.size(); ++i) {
        CHECK(r_no.uncoupled_runs[i].leg == r_with.uncoupled_runs[i].leg);
        CHECK(r_no.uncoupled_runs[i].length_um == Approx(r_with.uncoupled_runs[i].length_um).margin(1e-6));
        CHECK(r_no.uncoupled_runs[i].start_um.x == Approx(r_with.uncoupled_runs[i].start_um.x).margin(1e-6));
        CHECK(r_no.uncoupled_runs[i].start_um.y == Approx(r_with.uncoupled_runs[i].start_um.y).margin(1e-6));
    }
    CHECK(r_no.peak_local_length_mismatch.sign == r_with.peak_local_length_mismatch.sign);
    CHECK(r_no.peak_local_length_mismatch.leg == r_with.peak_local_length_mismatch.leg);
    CHECK(r_no.peak_local_length_mismatch.signed_value ==
          Approx(r_with.peak_local_length_mismatch.signed_value).margin(1e-6));
    CHECK(r_no.peak_local_length_mismatch.pos_um.x == Approx(r_with.peak_local_length_mismatch.pos_um.x).margin(1e-6));
    CHECK(r_no.peak_local_length_mismatch.pos_um.y == Approx(r_with.peak_local_length_mismatch.pos_um.y).margin(1e-6));
    CHECK(r_no.peak_local_length_mismatch.distance_from_source_um ==
          Approx(r_with.peak_local_length_mismatch.distance_from_source_um).margin(1e-6));

    // Geometric checks still pass, while delay and impedance explain why they are unavailable.
    CHECK(r_no.check_connectivity.status == CheckStatus::Pass);
    CHECK(r_no.check_length_skew.status == CheckStatus::Pass);
    CHECK(r_no.check_uncoupled_length.status == CheckStatus::Pass);
    CHECK(r_no.check_reference_copper.status == CheckStatus::Pass);
    CHECK_FALSE(r_no.delay_available);
    CHECK_FALSE(r_no.impedance_available);
    CHECK(r_no.delay_calibration_status == DelayCalibrationStatus::Unavailable);
    CHECK(r_no.check_delay_skew.status == CheckStatus::Unavailable);
    CHECK_THAT(r_no.check_delay_skew.unavailable_reason, ContainsSubstring("stackup"));
    CHECK(r_no.check_impedance_band.status == CheckStatus::Unavailable);
    CHECK_THAT(r_no.check_impedance_band.unavailable_reason, ContainsSubstring("stackup"));
    CHECK(r_no.overall_status == CheckStatus::Unavailable);

    // Also verify missing epsilon_r and missing copper thickness produce specific reasons.
    {
        BoardBuilder b_no_er = make_opposing_bend_board(true);
        b_no_er.include_er = false;
        const DiffPairInspectReport r = inspect_diff_pair_by_name(read_kicad_pcb(b_no_er.build()), "S_BEND");
        CHECK_FALSE(r.delay_available);
        CHECK_FALSE(r.impedance_available);
        CHECK_THAT(r.check_delay_skew.unavailable_reason, ContainsSubstring("epsilon_r"));
    }
    {
        BoardBuilder b_no_cu = make_opposing_bend_board(true);
        b_no_cu.include_cu_thickness = false;
        const DiffPairInspectReport r = inspect_diff_pair_by_name(read_kicad_pcb(b_no_cu.build()), "S_BEND");
        CHECK_FALSE(r.delay_available);
        CHECK_THAT(r.check_delay_skew.unavailable_reason, ContainsSubstring("copper thickness"));
    }
}

TEST_CASE("Unequal launches, package die_length/die_delay, and in-budget stripline/microstrip pairs",
          "[diff_pair_inspector]") {
    // 1. Unequal PCB launch + asymmetric pad die_length and die_delay
    {
        BoardBuilder b;
        DiffPairIntent intent;
        intent.name = "LAUNCH";
        intent.net_p = "LAUNCH_P";
        intent.net_n = "LAUNCH_N";
        intent.preferred_width_um = 200.0;
        intent.preferred_gap_um = 200.0;
        intent.budgets.diff_impedance_ohm = 100.0;
        intent.budgets.diff_impedance_tolerance_ohm = 12.0;
        intent.budgets.skew_limit_ps = 5.0;
        intent.budgets.skew_limit_um = 500.0;
        intent.budgets.uncoupled_length_limit_um = 1500.0;
        intent.budgets.edge_rate_ps = 40.0;
        b.props.push_back(encode_pair_intent_property(intent));

        // Source P starts 2.0 mm further left than N, plus longer package die_length/die_delay.
        // Load P has die_length only (no die_delay) to exercise estimated_from_die_length fallback.
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "LAUNCH_P", 0.60, 4.0},
            {"U1", "2", 7.0, 8.4, "F.Cu", "LAUNCH_N", 0.20, 1.5},
            {"J1", "1", 25.0, 8.0, "F.Cu", "LAUNCH_P", 0.30, std::nullopt},
            {"J1", "2", 25.0, 8.4, "F.Cu", "LAUNCH_N", 0.10, std::nullopt},
        };
        b.segs = {
            {5.0, 8.0, 25.0, 8.0, 0.20, "F.Cu", "LAUNCH_P"},  // 20.0 mm copper (first 2.0 mm uncoupled!)
            {7.0, 8.4, 25.0, 8.4, 0.20, "F.Cu", "LAUNCH_N"},  // 18.0 mm copper
        };

        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "LAUNCH");
        REQUIRE(rep.geometry_complete);
        CHECK(rep.leg_p.copper_length_um == Approx(20000.0));
        CHECK(rep.leg_n.copper_length_um == Approx(18000.0));
        CHECK(rep.leg_p.package_length_um == Approx(900.0));
        CHECK(rep.leg_n.package_length_um == Approx(300.0));
        CHECK(rep.end_to_end_copper_mismatch_um == Approx(2000.0));
        CHECK(rep.end_to_end_package_mismatch_um == Approx(600.0));
        CHECK(rep.end_to_end_length_mismatch_um == Approx(2600.0));

        // Uncoupled 2.0 mm launch on P fails the 1.5 mm limit with exact start coordinates.
        CHECK(rep.check_uncoupled_length.status == CheckStatus::Fail);
        REQUIRE(rep.uncoupled_runs.size() == 1);
        CHECK(rep.uncoupled_runs[0].leg == "P");
        CHECK(rep.uncoupled_runs[0].layer == "F.Cu");
        CHECK(rep.uncoupled_runs[0].start_um.x == Approx(5000.0));
        CHECK(rep.uncoupled_runs[0].end_um.x == Approx(7000.0));
        CHECK(rep.uncoupled_runs[0].start_dist_um == Approx(0.0));
        CHECK(rep.uncoupled_runs[0].length_um == Approx(2000.0));
        CHECK(rep.uncoupled_runs[0].exceeds_limit);

        // Both length_skew and delay_skew exceed budgets, and mixed package delay source is recorded.
        CHECK(rep.check_length_skew.status == CheckStatus::Fail);
        CHECK(rep.check_delay_skew.status == CheckStatus::Fail);
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"uncoupled_run_exceeded\""));
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"length_skew_exceeded\""));
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"delay_skew_exceeded\""));
        CHECK(rep.delay_p.package_delay_source == "mixed");
        REQUIRE(rep.end_to_end_delay_skew_ps.has_value());
        CHECK(*rep.end_to_end_delay_skew_ps > 12.0);
        REQUIRE(rep.skew_fraction_of_edge_rate.has_value());
        CHECK(*rep.skew_fraction_of_edge_rate == Approx(std::abs(*rep.end_to_end_delay_skew_ps) / 40.0));
        CHECK(rep.overall_status == CheckStatus::Fail);
    }

    // 2. In-budget 6-layer symmetric AND asymmetric stripline pair (In2.Cu between In1.Cu and In3.Cu)
    for (bool asym : {false, true}) {
        BoardBuilder b;
        b.num_layers = 6;
        b.asymmetric_stripline = asym;
        b.include_solder_mask = false;

        DiffPairIntent intent;
        intent.name = "STRIPLINE";
        intent.net_p = "STRIPLINE_P";
        intent.net_n = "STRIPLINE_N";
        intent.preferred_width_um = 150.0;
        intent.preferred_gap_um = 150.0;
        intent.budgets.diff_impedance_ohm = 85.0;
        intent.budgets.diff_impedance_tolerance_ohm = 8.0;
        intent.budgets.skew_limit_ps = 3.0;
        intent.budgets.uncoupled_length_limit_um = 1000.0;
        intent.budgets.edge_rate_ps = 25.0;
        b.props.push_back(encode_pair_intent_property(intent));

        b.pads = {
            {"U1", "1", 5.0, 10.0, "In2.Cu", "STRIPLINE_P", 0.25, 1.8},
            {"U1", "2", 5.0, 10.3, "In2.Cu", "STRIPLINE_N", 0.25, 1.8},
            {"J1", "1", 25.0, 10.0, "In2.Cu", "STRIPLINE_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 10.3, "In2.Cu", "STRIPLINE_N", std::nullopt, std::nullopt},
        };
        b.segs = {
            {5.0, 10.0, 25.0, 10.0, 0.15, "In2.Cu", "STRIPLINE_P"},
            {5.0, 10.3, 25.0, 10.3, 0.15, "In2.Cu", "STRIPLINE_N"},
        };

        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "STRIPLINE");
        REQUIRE(rep.geometry_complete);
        CHECK(rep.overall_status == CheckStatus::Pass);
        CHECK(rep.check_delay_skew.status == CheckStatus::Pass);
        CHECK(rep.check_uncoupled_length.status == CheckStatus::Pass);
        CHECK(rep.check_impedance_band.status == CheckStatus::Pass);
        CHECK(rep.check_reference_copper.status == CheckStatus::Pass);
        CHECK(rep.check_return_vias.status == CheckStatus::Pass);
        REQUIRE(rep.min_z_diff_ohm.has_value());
        CHECK(*rep.min_z_diff_ohm > 79.0);
        CHECK(*rep.min_z_diff_ohm < 90.0);
        CHECK(rep.delay_uncertainty_percent.value() == Approx(4.0));
        CHECK(rep.impedance_uncertainty_percent.value() == Approx(6.0));
    }
}

TEST_CASE("Distinguish estimated analytical delay from partially and fully calibrated delay",
          "[diff_pair_inspector]") {
    BoardBuilder b;
    DiffPairIntent intent;
    intent.name = "CAL_PAIR";
    intent.net_p = "CAL_PAIR_P";
    intent.net_n = "CAL_PAIR_N";
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 200.0;
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 10.0;
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.uncoupled_length_limit_um = 1500.0;
    intent.budgets.edge_rate_ps = 35.0;
    b.props.push_back(encode_pair_intent_property(intent));

    b.pads = {
        {"U1", "1", 5.0, 10.0, "F.Cu", "CAL_PAIR_P", std::nullopt, std::nullopt},
        {"U1", "2", 5.0, 10.4, "F.Cu", "CAL_PAIR_N", std::nullopt, std::nullopt},
        {"J1", "1", 30.0, 10.0, "B.Cu", "CAL_PAIR_P", std::nullopt, std::nullopt},
        {"J1", "2", 30.0, 10.4, "B.Cu", "CAL_PAIR_N", std::nullopt, std::nullopt},
    };
    b.segs = {
        {5.0, 10.0, 20.0, 10.0, 0.20, "F.Cu", "CAL_PAIR_P"},
        {20.0, 10.0, 30.0, 10.0, 0.20, "B.Cu", "CAL_PAIR_P"},
        {5.0, 10.4, 20.0, 10.4, 0.20, "F.Cu", "CAL_PAIR_N"},
        {20.0, 10.4, 30.0, 10.4, 0.20, "B.Cu", "CAL_PAIR_N"},
    };
    b.vias = {
        {20.0, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "CAL_PAIR_P"},
        {20.0, 10.4, 0.5, 0.25, "F.Cu", "B.Cu", "CAL_PAIR_N"},
        {20.0, 9.0, 0.5, 0.25, "F.Cu", "B.Cu", "GND"},  // nearby return via
    };

    // 1. Default uncalibrated board -> Estimated
    const KiCadPcb pcb_est = read_kicad_pcb(b.build());
    const DiffPairInspectReport r_est = inspect_diff_pair_by_name(pcb_est, "CAL_PAIR");
    REQUIRE(r_est.delay_available);
    CHECK(r_est.delay_calibration_status == DelayCalibrationStatus::Estimated);
    CHECK(r_est.delay_calibration_source == "analytical_stackup_model");
    CHECK(r_est.delay_uncertainty_percent.value() == Approx(5.0));
    const std::string json_est = format_diff_pair_report_json(r_est);
    CHECK_THAT(json_est, ContainsSubstring("\"calibration_status\": \"estimated\""));
    CHECK_THAT(json_est, ContainsSubstring("\"is_calibrated\": false"));

    DiffPairInspectOptions model;
    model.model_solder_mask = true;
    model.dynamic_phase = PhaseLimits{25000, 1, 1};
    model.via_return_diameter_um = 800.0;
    const auto loaded = inspect_diff_pair(pcb_est, intent, nullptr, model);
    REQUIRE(loaded.delay_available);
    REQUIRE(loaded.layer_propagation.size() == 2);
    REQUIRE(r_est.layer_propagation.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& layer = loaded.layer_propagation[i];
        const auto& bare = r_est.layer_propagation[i];
        REQUIRE(layer.effective_er);
        REQUIRE(bare.effective_er);
        // B.Mask has no epsilon_r. Only F.Mask contributes to the estimate.
        const double delta = layer.layer == "F.Cu" ? 0.7 * (1.0 - std::exp(-4.6 * 15 / 120)) : 0;
        CHECK(*layer.effective_er == Approx(*bare.effective_er + delta));
        CHECK(layer.ps_per_mm == Approx(1000 * std::sqrt(*bare.effective_er + delta) / 299.792458));
    }
    REQUIRE(loaded.layer_transitions.size() == 2);
    const auto& tr = loaded.layer_transitions.front();
    REQUIRE(tr.barrel_length_um);
    REQUIRE(tr.via_delay_ps);
    // Compute L and C independently in SI units for a cylindrical barrel.
    const double er = (240 * 4.2 + 1250 * 4.4) / 1490;
    const double l = 2e-7 * *tr.barrel_length_um * 1e-6 * std::log(800.0 / 250.0);
    const double c = 2 * std::acos(-1.0) * 8.8541878128e-12 * er * *tr.barrel_length_um * 1e-6 /
                     std::log(800.0 / 250.0);
    const double expected = 0.5e12 * (l / 50 + c * 50);
    CHECK(*tr.via_delay_ps == Approx(expected));
    CHECK(loaded.delay_p.via_delay_ps == Approx(expected));
    REQUIRE(loaded.dynamic_phase->status == CheckStatus::Pass);
    CHECK(loaded.dynamic_phase->delay_p_ps == Approx(loaded.delay_p.copper_delay_ps + expected));
    CHECK(loaded.dynamic_phase->worst_time.start_layer_p == "F.Cu");
    CHECK(loaded.dynamic_phase->worst_time.end_layer_p == "B.Cu");
    CHECK(loaded.delay_uncertainty_percent == 20.0);
    model.via_return_diameter_um = 250.0;
    CHECK_FALSE(inspect_diff_pair(pcb_est, intent, nullptr, model).delay_available);

    // 2. Partial calibration (only F.Cu calibrated; B.Cu and via remain estimated)
    {
        DiffPairInspectOptions opts;
        PairDelayCalibration pcal;
        pcal.source = "TDR_coupon_F_only";
        pcal.layers.push_back({"F.Cu", 6.10, 1.5, "TDR_coupon_F_only"});
        opts.calibration = pcal;
        const DiffPairInspectReport r_part = inspect_diff_pair_by_name(pcb_est, "CAL_PAIR", nullptr, opts);
        REQUIRE(r_part.delay_available);
        CHECK(r_part.delay_calibration_status == DelayCalibrationStatus::PartiallyCalibrated);
        CHECK_THAT(r_part.delay_calibration_source, ContainsSubstring("mixed:"));
        CHECK_THAT(format_diff_pair_report_json(r_part),
                   ContainsSubstring("\"calibration_status\": \"partially_calibrated\""));
    }

    // 3. Full calibration stored losslessly in a board property (F.Cu, B.Cu, and via) -> Calibrated
    PairDelayCalibration full_cal;
    full_cal.source = "TDR_coupon_rev2";
    full_cal.default_uncertainty_percent = 1.5;
    full_cal.layers.push_back({"F.Cu", 6.20, 1.5, "TDR_F"});
    full_cal.layers.push_back({"B.Cu", 6.25, 1.5, "TDR_B"});
    full_cal.vias.push_back({"F.Cu", "B.Cu", 9.5, 2.5, "VNA_via"});

    model.calibration = full_cal;
    const auto calibrated = inspect_diff_pair(pcb_est, intent, nullptr, model);
    CHECK(calibrated.delay_p.via_delay_ps == Approx(9.5));
    CHECK(calibrated.delay_calibration_status == DelayCalibrationStatus::Calibrated);
    const KiCadBoardProperty cal_prop = encode_layer_delay_calibration_property(full_cal);
    auto decoded = decode_layer_delay_calibration_property(cal_prop);
    REQUIRE(decoded.has_value());
    CHECK(decoded->source == "TDR_coupon_rev2");
    REQUIRE(decoded->layers.size() == 2);
    REQUIRE(decoded->vias.size() == 1);

    b.props.push_back(cal_prop);
    const KiCadPcb pcb_cal = read_kicad_pcb(b.build());
    const DiffPairInspectReport r_cal = inspect_diff_pair_by_name(pcb_cal, "CAL_PAIR");
    REQUIRE(r_cal.delay_available);
    CHECK(r_cal.delay_calibration_status == DelayCalibrationStatus::Calibrated);
    CHECK(r_cal.delay_calibration_source == "TDR_coupon_rev2");
    CHECK(r_cal.delay_uncertainty_percent.value() == Approx(2.5));
    // Expected calibrated total delay on P: 15 mm * 6.20 + 10 mm * 6.25 + 9.5 = 93.0 + 62.5 + 9.5 = 165.0 ps
    CHECK(r_cal.delay_p.total_delay_ps == Approx(165.0).margin(0.05));
    CHECK(r_cal.delay_p.total_delay_ps != Approx(r_est.delay_p.total_delay_ps).margin(2.0));
    const std::string json_cal = format_diff_pair_report_json(r_cal);
    CHECK_THAT(json_cal, ContainsSubstring("\"calibration_status\": \"calibrated\""));
    CHECK_THAT(json_cal, ContainsSubstring("\"is_calibrated\": true"));
    CHECK_THAT(json_cal, ContainsSubstring("\"calibration_source\": \"TDR_coupon_rev2\""));

    // 4. Calibrated delay works even when stackup is removed (while impedance stays unavailable)
    b.include_stackup = false;
    const DiffPairInspectReport r_cal_nostack = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "CAL_PAIR");
    CHECK(r_cal_nostack.delay_available);
    CHECK(r_cal_nostack.delay_calibration_status == DelayCalibrationStatus::Calibrated);
    CHECK_FALSE(r_cal_nostack.impedance_available);
    CHECK(r_cal_nostack.check_impedance_band.status == CheckStatus::Unavailable);
}

TEST_CASE("Pair passing uncoupled-length limit while leaving impedance band reports both independently",
          "[diff_pair_inspector]") {
    BoardBuilder b;
    DiffPairIntent intent;
    intent.name = "Z_FAIL";
    intent.net_p = "Z_FAIL_P";
    intent.net_n = "Z_FAIL_N";
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 200.0;
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 10.0;  // target band: 90..110 ohm
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.uncoupled_length_limit_um = 1500.0;   // 1.5 mm limit
    intent.budgets.edge_rate_ps = 35.0;
    b.props.push_back(encode_pair_intent_property(intent));

    // x=5..15:  w=0.20 mm, edge gap=0.20 mm (y=8.0, 8.4) -> Z_diff ~ 96.0 ohm (in band!)
    // x=15..15.125: tiny symmetric 45-deg flare out to y=7.875, 8.525 (len = 0.177 mm << 1.5 mm!)
    // x=15.125..24.875: w=0.45 mm, edge gap=0.20 mm (0.65 - 0.45 = 0.20 mm -> COUPLED!)
    //                   Z_diff ~ 57.8 ohm -> LEAVES 90..110 ohm band!
    // x=24.875..25.0: tiny symmetric 45-deg flare back to y=8.0, 8.4
    // x=25..35: w=0.20 mm, edge gap=0.20 mm -> Z_diff ~ 96.0 ohm (in band!)
    b.pads = {
        {"U1", "1", 5.0, 8.0, "F.Cu", "Z_FAIL_P", std::nullopt, std::nullopt},
        {"U1", "2", 5.0, 8.4, "F.Cu", "Z_FAIL_N", std::nullopt, std::nullopt},
        {"J1", "1", 35.0, 8.0, "F.Cu", "Z_FAIL_P", std::nullopt, std::nullopt},
        {"J1", "2", 35.0, 8.4, "F.Cu", "Z_FAIL_N", std::nullopt, std::nullopt},
    };
    b.segs = {
        // Leg P
        {5.0, 8.0, 15.0, 8.0, 0.20, "F.Cu", "Z_FAIL_P"},
        {15.0, 8.0, 15.125, 7.875, 0.20, "F.Cu", "Z_FAIL_P"},
        {15.125, 7.875, 24.875, 7.875, 0.45, "F.Cu", "Z_FAIL_P"},  // offending wide span!
        {24.875, 7.875, 25.0, 8.0, 0.20, "F.Cu", "Z_FAIL_P"},
        {25.0, 8.0, 35.0, 8.0, 0.20, "F.Cu", "Z_FAIL_P"},
        // Leg N
        {5.0, 8.4, 15.0, 8.4, 0.20, "F.Cu", "Z_FAIL_N"},
        {15.0, 8.4, 15.125, 8.525, 0.20, "F.Cu", "Z_FAIL_N"},
        {15.125, 8.525, 24.875, 8.525, 0.45, "F.Cu", "Z_FAIL_N"},  // offending wide span!
        {24.875, 8.525, 25.0, 8.4, 0.20, "F.Cu", "Z_FAIL_N"},
        {25.0, 8.4, 35.0, 8.4, 0.20, "F.Cu", "Z_FAIL_N"},
    };

    const KiCadPcb pcb = read_kicad_pcb(b.build());
    const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "Z_FAIL");

    // Verify both checks independently!
    CHECK(rep.check_uncoupled_length.status == CheckStatus::Pass);
    CHECK(rep.max_uncoupled_length_um < 300.0);
    CHECK(rep.check_impedance_band.status == CheckStatus::Fail);
    CHECK(rep.check_delay_skew.status == CheckStatus::Pass);
    CHECK(rep.check_reference_copper.status == CheckStatus::Pass);
    CHECK(rep.overall_status == CheckStatus::Fail);

    // Use the reported coordinates to identify the exact offending 0.45 mm span on the board!
    REQUIRE(rep.impedance_out_of_band_spans.size() == 2);
    for (const auto& oob : rep.impedance_out_of_band_spans) {
        CHECK(oob.coupled);
        CHECK(oob.layer == "F.Cu");
        CHECK(oob.start_um.x == Approx(15125.0).margin(5.0));
        CHECK(oob.end_um.x == Approx(24875.0).margin(5.0));
        CHECK(oob.length_um == Approx(9750.0).margin(5.0));
        CHECK(oob.min_z_diff_ohm < 65.0);
        CHECK(oob.max_z_diff_ohm < 65.0);
        // Locate the board segment containing the reported midpoint (x_mm, y_mm): must be a 0.45 mm wide segment!
        bool matched_wide_segment = false;
        for (const auto& seg : pcb.segments) {
            if (seg.layer == oob.layer && dist_point_segment(oob.mid_um, seg.start_um, seg.end_um) < 1.0) {
                CHECK(seg.width_um == Approx(450.0));
                matched_wide_segment = true;
            }
        }
        CHECK(matched_wide_segment);
    }

    // Unified findings list carries the exact impedance_out_of_band findings with coordinates & distances.
    int z_findings = 0;
    for (const auto& f : rep.findings) {
        if (f.kind == "impedance_out_of_band") {
            ++z_findings;
            CHECK(f.check == "impedance_band");
            CHECK(f.layer == "F.Cu");
            CHECK(f.pos_um.x == Approx(20000.0).margin(5.0));
            CHECK(f.distance_from_source_um > 10000.0);
            CHECK(f.distance_from_source_um < 10300.0);
        }
    }
    CHECK(z_findings == 2);

    const std::string json = format_diff_pair_report_json(rep);
    CHECK_THAT(json, ContainsSubstring("\"kind\": \"impedance_out_of_band\""));
    CHECK_THAT(json, ContainsSubstring("\"out_of_band_spans\": ["));
    CHECK_THAT(json, ContainsSubstring("\"start_x_mm\": 15.125"));
    CHECK_THAT(json, ContainsSubstring("\"end_x_mm\": 24.875"));
    CHECK_THAT(json, ContainsSubstring("\"target_min_ohm\": 90"));
    CHECK_THAT(json, ContainsSubstring("\"target_max_ohm\": 110"));
}

TEST_CASE("Reference-copper gap, split plane, and layer changes with and without nearby return via",
          "[diff_pair_inspector]") {
    BoardBuilder b;
    b.in1_gap = true;
    b.in1_gap_x0 = 20.0;
    b.in1_gap_x1 = 24.0;

    DiffPairIntent intent;
    intent.name = "VIA_PAIR";
    intent.net_p = "VIA_PAIR_P";
    intent.net_n = "VIA_PAIR_N";
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 200.0;
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 10.0;
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.uncoupled_length_limit_um = 1500.0;
    b.props.push_back(encode_pair_intent_property(intent));

    b.pads = {
        {"U1", "1", 10.0, 10.0, "F.Cu", "VIA_PAIR_P", std::nullopt, std::nullopt},
        {"U1", "2", 10.0, 10.4, "F.Cu", "VIA_PAIR_N", std::nullopt, std::nullopt},
        {"J1", "1", 35.0, 10.0, "B.Cu", "VIA_PAIR_P", std::nullopt, std::nullopt},
        {"J1", "2", 35.0, 10.4, "B.Cu", "VIA_PAIR_N", std::nullopt, std::nullopt},
    };
    b.segs = {
        {10.0, 10.0, 28.0, 10.0, 0.20, "F.Cu", "VIA_PAIR_P"},
        {28.0, 10.0, 35.0, 10.0, 0.20, "B.Cu", "VIA_PAIR_P"},
        {10.0, 10.4, 28.0, 10.4, 0.20, "F.Cu", "VIA_PAIR_N"},
        {28.0, 10.4, 35.0, 10.4, 0.20, "B.Cu", "VIA_PAIR_N"},
    };
    b.vias = {
        {28.0, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "VIA_PAIR_P"},
        {28.0, 10.4, 0.5, 0.25, "F.Cu", "B.Cu", "VIA_PAIR_N"},
    };

    // 1. Gap at x=20..24 mm AND no return via near x=28 mm -> both checks fail independently!
    {
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "VIA_PAIR");
        CHECK(rep.check_reference_copper.status == CheckStatus::Fail);
        REQUIRE(rep.reference_gaps.size() == 2);
        CHECK(rep.reference_gaps[0].start_um.x == Approx(20000.0));
        CHECK(rep.reference_gaps[0].end_um.x == Approx(24000.0));
        CHECK(rep.reference_gaps[0].gap_length_um == Approx(4000.0));
        CHECK(rep.reference_gaps[0].start_dist_um == Approx(10000.0));

        CHECK(rep.check_return_vias.status == CheckStatus::Fail);
        REQUIRE(rep.layer_transitions.size() == 2);
        for (const auto& tr : rep.layer_transitions) {
            CHECK(tr.return_via_required);
            CHECK_FALSE(tr.return_via_found);
            CHECK(tr.status == CheckStatus::Fail);
            CHECK(tr.position_um.x == Approx(28000.0));
            CHECK(tr.distance_from_source_um == Approx(18000.0));
            CHECK(tr.via_delay_ps.has_value());
        }

        // Samples inside the 20..24 mm reference gap have available == false while intact spans remain available.
        int gap_unavail = 0;
        int intact_avail = 0;
        for (const auto& s : rep.impedance_samples) {
            if (s.layer == "F.Cu" && s.pos_um.x > 20100.0 && s.pos_um.x < 23900.0) {
                CHECK_FALSE(s.available);
                ++gap_unavail;
            } else if (s.available) {
                ++intact_avail;
            }
        }
        CHECK(gap_unavail > 0);
        CHECK(intact_avail > 0);

        const std::string json = format_diff_pair_report_json(rep);
        CHECK_THAT(json, ContainsSubstring("\"reference_layer\": \"In1.Cu\""));
        CHECK_THAT(json, ContainsSubstring("\"gap_length_mm\": 4"));
        CHECK_THAT(json, ContainsSubstring("\"return_via_found\": false"));
        CHECK_THAT(json, ContainsSubstring("\"kind\": \"reference_copper_gap\""));
        CHECK_THAT(json, ContainsSubstring("\"kind\": \"missing_return_via\""));
    }

    // 2. Far GND return via (6 mm away > 2.5 mm limit) still fails and reports exact distance!
    {
        BoardBuilder b_far = b;
        b_far.in1_gap = false;
        b_far.vias.push_back({28.0, 4.0, 0.5, 0.25, "F.Cu", "B.Cu", "GND"});
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b_far.build()), "VIA_PAIR");
        CHECK(rep.check_reference_copper.status == CheckStatus::Pass);
        CHECK(rep.check_return_vias.status == CheckStatus::Fail);
        REQUIRE(rep.layer_transitions[0].nearest_return_via_um.has_value());
        CHECK(*rep.layer_transitions[0].nearest_return_via_um == Approx(6000.0));
        CHECK_THAT(rep.layer_transitions[0].reason, ContainsSubstring("6 mm away"));
    }

    // 3. Positive control: continuous In1.Cu plane + nearby GND return via at (28, 9) (1.0 mm away) -> ALL PASS!
    {
        BoardBuilder b_ok = b;
        b_ok.in1_gap = false;
        b_ok.vias.push_back({28.0, 9.0, 0.5, 0.25, "F.Cu", "B.Cu", "GND"});
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b_ok.build()), "VIA_PAIR");
        CHECK(rep.check_reference_copper.status == CheckStatus::Pass);
        CHECK(rep.check_return_vias.status == CheckStatus::Pass);
        CHECK(rep.overall_status == CheckStatus::Pass);
        REQUIRE(rep.layer_transitions.size() == 2);
        CHECK(rep.layer_transitions[0].return_via_found);
        CHECK(rep.layer_transitions[0].nearest_return_via_net == "GND");
        CHECK(rep.layer_transitions[0].nearest_return_via_um.value() == Approx(1000.0));
        CHECK(rep.findings.empty());

        // The same copper fails if the intent permits only a blind via between the outer and the first inner layer.
        intent.permitted_transitions.push_back({"F.Cu", "In1.Cu", "blind", 300.0, 150.0});
        b_ok.props = {encode_pair_intent_property(intent)};
        const auto refused = inspect_diff_pair_by_name(read_kicad_pcb(b_ok.build()), "VIA_PAIR");
        CHECK(refused.check_return_vias.status == CheckStatus::Fail);
        REQUIRE(refused.findings.size() == 2);
        for (const auto& f : refused.findings) CHECK(f.kind == "unpermitted_via_transition");
        CHECK_THAT(format_diff_pair_report_json(refused), ContainsSubstring("\"kind\": \"unpermitted_via_transition\""));
    }

    // 4. Split reference plane (GND + VCC_3V3 on In1.Cu) populates split_reference_findings.
    {
        BoardBuilder b_split = b;
        b_split.in1_gap = false;
        b_split.split_in1_nets = true;
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b_split.build()), "VIA_PAIR");
        CHECK(rep.check_reference_copper.status == CheckStatus::Fail);
        CHECK(rep.split_reference_findings.size() == 2);
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"split_reference_plane\""));
    }

    // 5. Shared reference plane transition (6-layer F.Cu -> In2.Cu both adjacent to In1.Cu) needs no return via!
    {
        BoardBuilder b6;
        b6.num_layers = 6;
        b6.pads = {
            {"U1", "1", 10.0, 10.0, "F.Cu", "SH_P", std::nullopt, std::nullopt},
            {"U1", "2", 10.0, 10.4, "F.Cu", "SH_N", std::nullopt, std::nullopt},
            {"J1", "1", 30.0, 10.0, "In2.Cu", "SH_P", std::nullopt, std::nullopt},
            {"J1", "2", 30.0, 10.4, "In2.Cu", "SH_N", std::nullopt, std::nullopt},
        };
        b6.segs = {
            {10.0, 10.0, 20.0, 10.0, 0.20, "F.Cu", "SH_P"},
            {20.0, 10.0, 30.0, 10.0, 0.15, "In2.Cu", "SH_P"},
            {10.0, 10.4, 20.0, 10.4, 0.20, "F.Cu", "SH_N"},
            {20.0, 10.4, 30.0, 10.4, 0.15, "In2.Cu", "SH_N"},
        };
        b6.vias = {
            {20.0, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "SH_P"},
            {20.0, 10.4, 0.5, 0.25, "F.Cu", "B.Cu", "SH_N"},
        };
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b6.build()), "SH");
        CHECK(rep.check_return_vias.status == CheckStatus::Pass);
        REQUIRE(rep.layer_transitions.size() == 2);
        CHECK_FALSE(rep.layer_transitions[0].return_via_required);
        CHECK_THAT(rep.layer_transitions[0].reason, ContainsSubstring("shared reference layer In1.Cu"));
    }
}

TEST_CASE("Edge cases: incomplete pair, polarity crossing, rule budgets, lookup and calibration errors",
          "[diff_pair_inspector]") {
    CHECK(std::string(check_status_name(CheckStatus::Pass)) == "pass");
    CHECK(std::string(check_status_name(CheckStatus::Fail)) == "fail");
    CHECK(std::string(check_status_name(CheckStatus::Unavailable)) == "unavailable");
    CHECK(std::string(check_status_name(CheckStatus::Deferred)) == "deferred");
    CHECK(std::string(check_status_name(static_cast<CheckStatus>(99))) == "unavailable");

    CHECK(std::string(delay_calibration_status_name(DelayCalibrationStatus::Unavailable)) == "unavailable");
    CHECK(std::string(delay_calibration_status_name(DelayCalibrationStatus::Estimated)) == "estimated");
    CHECK(std::string(delay_calibration_status_name(DelayCalibrationStatus::PartiallyCalibrated)) ==
          "partially_calibrated");
    CHECK(std::string(delay_calibration_status_name(DelayCalibrationStatus::Calibrated)) == "calibrated");
    CHECK(std::string(delay_calibration_status_name(static_cast<DelayCalibrationStatus>(99))) == "unavailable");

    // Malformed calibration properties
    {
        KiCadBoardProperty wrong_key{"other.key", "(hr_layer_delay_calibration)"};
        CHECK_FALSE(decode_layer_delay_calibration_property(wrong_key).has_value());
        std::string err;
        KiCadBoardProperty wrong_head{"hyperroute.layer_delay_calibration", "(wrong_tag 1)"};
        CHECK_FALSE(decode_layer_delay_calibration_property(wrong_head, &err).has_value());
        CHECK_THAT(err, ContainsSubstring("hr_layer_delay_calibration"));
        KiCadBoardProperty bad_sexpr{"hyperroute.layer_delay_calibration", "(unterminated"};
        CHECK_FALSE(decode_layer_delay_calibration_property(bad_sexpr, &err).has_value());
        CHECK_FALSE(err.empty());
    }

    // Incomplete pair (leg N unrouted) + pair lookup by net_p/net_n and missing pair error
    {
        BoardBuilder b;
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "OPEN_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "OPEN_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "F.Cu", "OPEN_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "F.Cu", "OPEN_N", std::nullopt, std::nullopt},
        };
        b.segs = {{5.0, 8.0, 25.0, 8.0, 0.20, "F.Cu", "OPEN_P"}};
        const KiCadPcb pcb = read_kicad_pcb(b.build());

        DiffPairIntent found;
        CHECK(resolve_declared_diff_pair(pcb, "OPEN_P", found));
        CHECK(found.name == "OPEN");
        std::string err;
        CHECK_FALSE(resolve_declared_diff_pair(pcb, "NO_SUCH_PAIR", found, &err));
        CHECK_THAT(err, ContainsSubstring("available pairs: OPEN"));
        CHECK_THROWS_WITH(inspect_diff_pair_by_name(pcb, "NO_SUCH_PAIR"), ContainsSubstring("not found"));

        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "OPEN");
        CHECK_FALSE(rep.geometry_complete);
        CHECK(rep.check_connectivity.status == CheckStatus::Fail);
        CHECK(rep.check_delay_skew.status == CheckStatus::Unavailable);
        CHECK(rep.overall_status == CheckStatus::Fail);
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"open_leg\""));
    }

    // Crossing P and N legs on the same layer -> polarity_crossing finding
    {
        BoardBuilder b;
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "X_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 12.0, "F.Cu", "X_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 12.0, "F.Cu", "X_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.0, "F.Cu", "X_N", std::nullopt, std::nullopt},
        };
        b.segs = {
            {5.0, 8.0, 25.0, 12.0, 0.20, "F.Cu", "X_P"},
            {5.0, 12.0, 25.0, 8.0, 0.20, "F.Cu", "X_N"},
        };
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "X");
        CHECK(rep.geometry_complete);
        CHECK_FALSE(rep.polarity_preserved);
        CHECK(rep.check_connectivity.status == CheckStatus::Fail);
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"polarity_crossing\""));
    }

    // Companion .kicad_dru budgets (skew + uncoupled_length) and inferred target gap when no property exists
    {
        TempDir td("dru");
        BoardBuilder b;
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "DRU_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "DRU_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "F.Cu", "DRU_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "F.Cu", "DRU_N", std::nullopt, std::nullopt},
        };
        b.segs = {
            {5.0, 8.0, 25.0, 8.0, 0.20, "F.Cu", "DRU_P"},
            {5.0, 8.4, 25.0, 8.4, 0.20, "F.Cu", "DRU_N"},
        };
        const std::string pcb_path = td.write("board.kicad_pcb", b.build());
        td.write("board.kicad_dru",
                 "(version 1)\n"
                 "(rule \"pair_si\"\n"
                 "  (condition \"A.inDiffPair('*')\")\n"
                 "  (constraint skew (max 4ps))\n"
                 "  (constraint uncoupled_length (max 1.2mm))\n"
                 ")\n");
        const DiffPairInspectReport rep = inspect_diff_pair_file(pcb_path, "DRU");
        REQUIRE(rep.skew_budget_ps.has_value());
        CHECK(*rep.skew_budget_ps == Approx(4.0));
        REQUIRE(rep.uncoupled_length_limit_um.has_value());
        CHECK(*rep.uncoupled_length_limit_um == Approx(1200.0));
        CHECK(rep.check_delay_skew.status == CheckStatus::Pass);
        CHECK(rep.check_uncoupled_length.status == CheckStatus::Pass);
        CHECK(rep.check_impedance_band.status == CheckStatus::Unavailable);
        CHECK_THAT(rep.check_impedance_band.unavailable_reason, ContainsSubstring("target_impedance_ohm"));

        // Non-matching DRU rule must not leak onto DRU, and stricter matching rule must tighten (not loosen).
        td.write("board.kicad_dru",
                 "(version 1)\n"
                 "(rule \"other_pair\"\n"
                 "  (condition \"A.inDiffPair('OTHER*')\")\n"
                 "  (constraint skew (max 0.5ps))\n"
                 "  (constraint uncoupled_length (max 0.1mm))\n"
                 ")\n"
                 "(rule \"dru_loose\"\n"
                 "  (condition \"A.inDiffPair('DRU*')\")\n"
                 "  (constraint skew (max 10ps))\n"
                 ")\n"
                 "(rule \"dru_tight\"\n"
                 "  (condition \"A.NetName == 'DRU_P'\")\n"
                 "  (constraint skew (max 3ps))\n"
                 ")\n");
        const DiffPairInspectReport rep_scoped = inspect_diff_pair_file(pcb_path, "DRU");
        REQUIRE(rep_scoped.skew_budget_ps.has_value());
        CHECK(*rep_scoped.skew_budget_ps == Approx(3.0));
        CHECK_FALSE(rep_scoped.uncoupled_length_limit_um.has_value());

        // Companion rule loading can be disabled cleanly.
        DiffPairInspectOptions no_rules;
        no_rules.load_companion_rules = false;
        const DiffPairInspectReport rep_norules = inspect_diff_pair_file(pcb_path, "DRU", no_rules);
        CHECK_FALSE(rep_norules.skew_budget_ps.has_value());
    }

    // Regression: layer_constraints budgets, explicit reference_layers, uncoupled stripline, reverse-order
    // calibrated via, open leg P, malformed calibration property warning, and JSON control-char escaping.
    {
        BoardBuilder b;
        b.num_layers = 6;
        b.include_in1_plane = true;
        b.include_in2_plane = true;
        DiffPairIntent intent;
        intent.name = "REG";
        intent.net_p = "REG_P";
        intent.net_n = "REG_N";
        intent.reference_layers = {"In1.Cu", "In3.Cu"};
        intent.budgets.diff_impedance_ohm = 100.0;
        intent.budgets.diff_impedance_tolerance_ohm = 10.0;
        b.props.push_back(encode_pair_intent_property(intent));
        b.props.push_back(KiCadBoardProperty{"hyperroute.layer_delay_calibration", "(broken"});
        b.pads = {
            {"U1", "1", 5.0, 10.0, "In2.Cu", "REG_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 12.0, "In2.Cu", "REG_N", std::nullopt, std::nullopt},
            {"J1", "1", 30.0, 10.0, "B.Cu", "REG_P", std::nullopt, std::nullopt},
            {"J1", "2", 30.0, 12.0, "B.Cu", "REG_N", std::nullopt, std::nullopt},
        };
        // Wide spacing (2 mm) -> uncoupled stripline + two consecutive widened segments on In2.Cu for OOB merge.
        b.segs = {
            {5.0, 10.0, 12.0, 10.0, 0.50, "In2.Cu", "REG_P"},
            {12.0, 10.0, 20.0, 10.0, 0.55, "In2.Cu", "REG_P"},
            {20.0, 10.0, 30.0, 10.0, 0.20, "B.Cu", "REG_P"},
            {5.0, 12.0, 12.0, 12.0, 0.50, "In2.Cu", "REG_N"},
            {12.0, 12.0, 20.0, 12.0, 0.55, "In2.Cu", "REG_N"},
            {20.0, 12.0, 30.0, 12.0, 0.20, "B.Cu", "REG_N"},
        };
        b.vias = {
            {20.0, 10.0, 0.5, 0.25, "F.Cu", "B.Cu", "REG_P"},
            {20.0, 12.0, 0.5, 0.25, "F.Cu", "B.Cu", "REG_N"},
        };
        const KiCadPcb pcb = read_kicad_pcb(b.build());

        // Lookup explicit pair by net_p.
        DiffPairIntent by_net;
        CHECK(resolve_declared_diff_pair(pcb, "REG_P", by_net));
        CHECK(by_net.name == "REG");

        // Rules with layer_constraints supplying budgets & effective width/gap.
        KiCadDesignRules rules;
        KiCadLayerConstraint lc_other;
        lc_other.net_pattern = "OTHER_*";
        lc_other.max_skew_ps = 0.2;
        rules.layer_constraints.push_back(lc_other);
        KiCadLayerConstraint lc_match;
        lc_match.net_pattern = "REG_*";
        lc_match.max_skew_ps = 6.0;
        lc_match.max_uncoupled_length_um = 50000.0;
        rules.layer_constraints.push_back(lc_match);

        // Reverse-order via calibration (B.Cu -> In2.Cu matches In2.Cu -> B.Cu) + special chars in source.
        DiffPairInspectOptions opt;
        PairDelayCalibration cal;
        cal.source = "lab \"A\"\\1\n\r\t\x01";
        cal.layers = {{"In2.Cu", 6.8, 2.0, ""}, {"B.Cu", 5.9, 2.0, ""}};
        cal.vias = {{"B.Cu", "In2.Cu", 6.5, 4.0, ""}};
        opt.calibration = cal;

        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb, "REG", &rules, opt);
        CHECK(rep.delay_calibration_status == DelayCalibrationStatus::Calibrated);
        REQUIRE(rep.skew_budget_ps.has_value());
        CHECK(*rep.skew_budget_ps == Approx(6.0));
        REQUIRE(rep.uncoupled_length_limit_um.has_value());
        CHECK(*rep.uncoupled_length_limit_um == Approx(50000.0));
        CHECK(rep.check_impedance_band.status == CheckStatus::Fail);
        // Contiguous widened segments (5..12 and 12..20) merge into one 15 mm out-of-band span per leg.
        bool saw_merged_15mm = false;
        for (const auto& oob : rep.impedance_out_of_band_spans) {
            if (oob.layer == "In2.Cu" && oob.length_um > 14900.0) saw_merged_15mm = true;
        }
        CHECK(saw_merged_15mm);
        const std::string j = format_diff_pair_report_json(rep);
        CHECK_THAT(j, ContainsSubstring("\\\"A\\\"\\\\1\\n\\r\\t\\u0001"));

        // Without calibration option, malformed board calibration property triggers a warning.
        const DiffPairInspectReport rep_warn = inspect_diff_pair_by_name(pcb, "REG", &rules);
        CHECK_FALSE(rep_warn.warnings.empty());
    }

    // Regression: layer transition with no stackup and no zones -> return_vias unavailable + via barrel delay unavailable.
    {
        BoardBuilder b;
        b.include_stackup = false;
        b.include_in1_plane = false;
        b.include_in2_plane = false;
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "NV_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "NV_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "B.Cu", "NV_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "B.Cu", "NV_N", std::nullopt, std::nullopt},
        };
        b.segs = {
            {5.0, 8.0, 15.0, 8.0, 0.20, "F.Cu", "NV_P"},
            {15.0, 8.0, 25.0, 8.0, 0.20, "B.Cu", "NV_P"},
            {5.0, 8.4, 15.0, 8.4, 0.20, "F.Cu", "NV_N"},
            {15.0, 8.4, 25.0, 8.4, 0.20, "B.Cu", "NV_N"},
        };
        b.vias = {
            {15.0, 8.0, 0.5, 0.25, "F.Cu", "B.Cu", "NV_P"},
            {15.0, 8.4, 0.5, 0.25, "F.Cu", "B.Cu", "NV_N"},
        };
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "NV");
        CHECK(rep.check_return_vias.status == CheckStatus::Unavailable);
        CHECK_FALSE(rep.check_return_vias.unavailable_reason.empty());
        CHECK_FALSE(rep.delay_available);
        CHECK_FALSE(rep.leg_p.via_barrel_length_um.has_value());

        // With stackup restored but still no filled reference zones: impedance is uncontrolled (unavailable).
        b.include_stackup = true;
        const DiffPairInspectReport rep_no_ref = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "NV");
        CHECK_FALSE(rep_no_ref.impedance_available);
        CHECK_THAT(rep_no_ref.impedance_unavailable_reason, ContainsSubstring("no filled reference copper"));
        CHECK(rep_no_ref.check_reference_copper.status == CheckStatus::Fail);
    }

    // Regression: open leg P produces open_leg finding on P and null load endpoint in JSON.
    {
        BoardBuilder b;
        b.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "OP_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "OP_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "F.Cu", "OP_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "F.Cu", "OP_N", std::nullopt, std::nullopt},
        };
        b.segs = {{5.0, 8.4, 25.0, 8.4, 0.20, "F.Cu", "OP_N"}};
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "OP");
        CHECK_FALSE(rep.geometry_complete);
        bool saw_p_open = false;
        for (const auto& f : rep.findings) {
            if (f.kind == "open_leg" && f.leg == "P") saw_p_open = true;
        }
        CHECK(saw_p_open);
    }
}

TEST_CASE("Pair inventory preserves explicit intent and independent name matches", "[diff_pair_inspector][cli]") {
    TempDir td("inventory");
    const auto bytes = make_opposing_bend_board(true).build();
    const auto path = td.write("pair.kicad_pcb", bytes);
    std::ostringstream out, err;
    REQUIRE(run_cli({"--list-diff-pairs", "--", path}, out, err) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring(R"("net_p":"S_BEND_P","net_n":"S_BEND_N","source":"explicit")"));
    CHECK_THAT(out.str(), ContainsSubstring(R"("source":"name","convention":"_P/_N")"));
    CHECK(run_cli({"--list-diff-pairs", path, "--output", path}, out, err) == kExitUsage);
    CHECK(read_file(path) == bytes);
    CHECK(run_cli({"--list-diff-pairs", td.write("bad.kicad_pcb",
                   R"((kicad_pcb (property "hyperroute.diff_pair.x" "invalid")))")}, out, err) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("failed to decode property"));
    CHECK(diff_pair_inventory_json(KiCadPcb{}) == "{\"schema_version\":1,\"nets\":[],\"pairs\":[]}\n");
}

TEST_CASE("CLI --inspect-diff-pair is strictly read-only and emits versioned JSON", "[diff_pair_inspector][cli]") {
    TempDir td("cli");
    const std::string pcb_bytes = make_opposing_bend_board(/*include_stackup=*/true).build();
    const std::string pcb_path = td.write("s_bend.kicad_pcb", pcb_bytes);
    const std::string rep_path = td.at("report.json");

    auto run_args = [](const std::vector<std::string>& args) {
        std::ostringstream o, e;
        int code = run_cli(args, o, e);
        return std::tuple<int, std::string, std::string>{code, o.str(), e.str()};
    };

    // 1. Emit versioned JSON directly to stdout
    {
        auto [code, out, err] = run_args({"--input", pcb_path, "--inspect-diff-pair", "S_BEND"});
        INFO(err);
        CHECK(code == kExitOk);
        CHECK(read_file(pcb_path) == pcb_bytes);  // strictly read-only, byte-identical!
        CHECK_THAT(out, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(out, ContainsSubstring("\"read_only\": true"));
        CHECK_THAT(out, ContainsSubstring("\"sign_convention\": \"P_minus_N\""));
        CHECK_THAT(out, ContainsSubstring("\"overall_status\": \"pass\""));
        CHECK_THAT(out, ContainsSubstring("\"calibration_status\": \"estimated\""));
        CHECK_THAT(out, ContainsSubstring("\"edge_rate_ps\": 35"));
        CHECK_THAT(out, ContainsSubstring("\"skew_budget_ps\": 5"));
        CHECK_THAT(out, ContainsSubstring("\"peak_local_length_mismatch\": {\"signed_mm\": 0.8"));
        CHECK_THAT(out, ContainsSubstring("\"crosstalk_screening\": {\"status\": \"deferred\""));
    }

    // 2. Write versioned JSON atomically to --report FILE
    {
        auto [code, out, err] = run_args({"--input", pcb_path, "--inspect-diff-pair", "S_BEND", "--report", rep_path});
        INFO(err);
        CHECK(code == kExitOk);
        CHECK_THAT(out, ContainsSubstring("inspected pair S_BEND: overall=pass"));
        CHECK(read_file(pcb_path) == pcb_bytes);  // still byte-identical!
        const std::string written = read_file(rep_path);
        CHECK_THAT(written, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(written, ContainsSubstring("\"end_to_end_length_mismatch_mm\": 0"));
    }

    // 3. Usage & error handling
    {
        CHECK(std::get<0>(run_args({"--inspect-diff-pair"})) == kExitUsage);
        CHECK(std::get<0>(run_args({"--inspect-diff-pair", "S_BEND"})) == kExitUsage);
        CHECK(std::get<0>(run_args({"--input", pcb_path, "--output", td.at("x.ses"), "--inspect-diff-pair",
                                    "S_BEND"})) == kExitUsage);
        CHECK(std::get<0>(run_args({"--input", td.write("a.dsn", "(pcb x)"), "--inspect-diff-pair", "S_BEND"})) ==
              kExitUsage);
        CHECK(std::get<0>(run_args({"--input", pcb_path, "--inspect-diff-pair", "S_BEND", "--report", pcb_path})) ==
              kExitUsage);
        CHECK(std::get<0>(run_args({"--input", pcb_path, "--inspect-diff-pair", "MISSING"})) == kExitError);
        CHECK(std::get<0>(run_args({"--input", pcb_path, "--inspect-diff-pair", "S_BEND", "--report",
                                    td.at("no_such_dir/out.json")})) == kExitError);
        CHECK(read_file(pcb_path) == pcb_bytes);
    }
}

TEST_CASE("The impedance model uses the pair gap only where the legs are coupled", "[diff_pair_inspector][item220]") {
    BoardBuilder b;
    DiffPairIntent intent;
    intent.name = "LAUNCH";
    intent.net_p = "LAUNCH_P";
    intent.net_n = "LAUNCH_N";
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 200.0;
    b.props.push_back(encode_pair_intent_property(intent));
    b.pads = {
        {"U1", "1", 5.0, 8.0, "F.Cu", "LAUNCH_P", std::nullopt, std::nullopt},
        {"U1", "2", 7.0, 8.4, "F.Cu", "LAUNCH_N", std::nullopt, std::nullopt},
        {"J1", "1", 25.0, 8.0, "F.Cu", "LAUNCH_P", std::nullopt, std::nullopt},
        {"J1", "2", 25.0, 8.4, "F.Cu", "LAUNCH_N", std::nullopt, std::nullopt},
    };
    // The first 2 mm of P has no mate.
    b.segs = {
        {5.0, 8.0, 25.0, 8.0, 0.20, "F.Cu", "LAUNCH_P"},
        {7.0, 8.4, 25.0, 8.4, 0.20, "F.Cu", "LAUNCH_N"},
    };
    const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(b.build()), "LAUNCH");
    REQUIRE(rep.geometry_complete);

    int coupled = 0;
    int uncoupled = 0;
    for (const auto& s : rep.impedance_samples) {
        REQUIRE(s.available);
        REQUIRE(s.z0_ohm.has_value());
        REQUIRE(s.z_diff_ohm.has_value());
        if (s.coupled) {
            ++coupled;
            REQUIRE(s.gap_um.has_value());
            CHECK(*s.gap_um == Approx(200.0));
            CHECK(*s.z_diff_ohm < 1.95 * *s.z0_ohm);
        } else {
            ++uncoupled;
            CHECK(*s.z_diff_ohm == Approx(2.0 * *s.z0_ohm));
        }
    }
    CHECK(coupled > 0);
    CHECK(uncoupled > 0);
}

TEST_CASE("Differential pair inspector: the names of the findings are stable", "[item221]") {
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::BreakoutLengthExceeded)) ==
          "breakout_length_exceeded");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::DelaySkewExceeded)) == "delay_skew_exceeded");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::ImpedanceOutOfBand)) == "impedance_out_of_band");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::LengthSkewExceeded)) == "length_skew_exceeded");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::MissingReturnVia)) == "missing_return_via");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::NarrowLegLayerForbidden)) ==
          "narrow_leg_layer_forbidden");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::NarrowLegShareExceeded)) ==
          "narrow_leg_share_exceeded");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::OpenLeg)) == "open_leg");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::PolarityCrossing)) == "polarity_crossing");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::ReferenceCopperGap)) == "reference_copper_gap");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::SplitReferencePlane)) == "split_reference_plane");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::TrunkWidthViolation)) == "trunk_width_violation");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::UncoupledRunExceeded)) == "uncoupled_run_exceeded");
    CHECK(std::string(inspector_finding_kind_name(InspectorFindingKind::UnpermittedViaTransition)) == "unpermitted_via_transition");
}

TEST_CASE("Trunk width, breakout length and narrow leg limits: pass and fail", "[diff_pair_inspector][item368]") {
    auto has_finding = [](const DiffPairInspectReport& r, const std::string& kind) {
        for (const auto& f : r.findings) {
            if (f.kind == kind) return true;
        }
        return false;
    };

    // 1. Clean control: 20 mm pair with 2.0 mm narrow breakout (120 um) right at max_breakout_mm = 2.0 mm
    //    and 18.0 mm trunk (250 um) on F.Cu.
    BoardBuilder b;
    DiffPairIntent intent;
    intent.name = "USB";
    intent.net_p = "USB_P";
    intent.net_n = "USB_N";
    intent.trunk_limits.trunk_width_um = 250.0;
    intent.trunk_limits.trunk_gap_um = 150.0;
    intent.trunk_limits.breakout_width_um = 120.0;
    intent.trunk_limits.max_breakout_um = 2000.0;
    intent.trunk_limits.narrow_leg_layers_specified = true;
    intent.trunk_limits.narrow_leg_layers = {"F.Cu"};
    intent.trunk_limits.max_narrow_share = 0.15;

    // Property encode/decode round-trip preserves all trunk_limits fields.
    const KiCadBoardProperty prop = encode_pair_intent_property(intent);
    std::string decode_err;
    const auto decoded = decode_pair_intent_property(prop, &decode_err);
    REQUIRE(decoded.has_value());
    CHECK(decoded->trunk_limits == intent.trunk_limits);

    b.props.push_back(prop);
    b.pads = {
        {"U1", "1", 5.0, 8.0, "F.Cu", "USB_P", std::nullopt, std::nullopt},
        {"U1", "2", 5.0, 8.4, "F.Cu", "USB_N", std::nullopt, std::nullopt},
        {"J1", "1", 25.0, 8.0, "F.Cu", "USB_P", std::nullopt, std::nullopt},
        {"J1", "2", 25.0, 8.4, "F.Cu", "USB_N", std::nullopt, std::nullopt},
    };
    b.segs = {
        {5.0, 8.0, 7.0, 8.0, 0.12, "F.Cu", "USB_P"},
        {7.0, 8.0, 25.0, 8.0, 0.25, "F.Cu", "USB_P"},
        {5.0, 8.4, 7.0, 8.4, 0.12, "F.Cu", "USB_N"},
        {7.0, 8.4, 25.0, 8.4, 0.25, "F.Cu", "USB_N"},
    };
    const KiCadPcb pcb_ok = read_kicad_pcb(b.build());
    const DiffPairInspectReport rep_ok = inspect_diff_pair_by_name(pcb_ok, "USB");
    REQUIRE(rep_ok.geometry_complete);
    CHECK(rep_ok.check_trunk_and_breakout.status == CheckStatus::Pass);
    CHECK(rep_ok.overall_status == CheckStatus::Pass);
    CHECK(rep_ok.max_breakout_distance_um == Approx(2000.0));
    CHECK(rep_ok.leg_p_narrow_share == Approx(0.10));
    CHECK(rep_ok.leg_n_narrow_share == Approx(0.10));
    REQUIRE(rep_ok.length_by_width_layer.size() == 2);
    CHECK(rep_ok.length_by_width_layer[0].layer == "F.Cu");
    CHECK(rep_ok.length_by_width_layer[0].width_um == Approx(120.0));
    CHECK(rep_ok.length_by_width_layer[0].narrow);
    CHECK(rep_ok.length_by_width_layer[0].leg_p_length_um == Approx(2000.0));
    CHECK(rep_ok.length_by_width_layer[0].leg_n_length_um == Approx(2000.0));
    CHECK(rep_ok.length_by_width_layer[1].width_um == Approx(250.0));
    CHECK_FALSE(rep_ok.length_by_width_layer[1].narrow);
    CHECK(rep_ok.length_by_width_layer[1].total_length_um == Approx(36000.0));
    const std::string ok_json = format_diff_pair_report_json(rep_ok);
    CHECK_THAT(ok_json, ContainsSubstring("\"trunk_and_breakout\": {\"status\": \"pass\""));
    CHECK_THAT(ok_json, ContainsSubstring("\"length_by_width_layer\":"));
    CHECK_THAT(ok_json, ContainsSubstring("\"width_um\": 120"));
    CHECK_THAT(ok_json, ContainsSubstring("\"width_um\": 250"));

    // 2. Breakout length exceeded (2.1 mm vs 2.0 mm limit) and mid-trunk narrow neckdown.
    {
        DiffPairInspectOptions opt;
        opt.max_breakout_um = 1900.0;
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb_ok, "USB", nullptr, opt);
        CHECK(rep.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(rep.overall_status == CheckStatus::Fail);
        CHECK(has_finding(rep, "breakout_length_exceeded"));
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"breakout_length_exceeded\""));
    }
    {
        BoardBuilder bm = b;
        bm.segs = {
            {5.0, 8.0, 14.0, 8.0, 0.25, "F.Cu", "USB_P"},
            {14.0, 8.0, 15.0, 8.0, 0.12, "F.Cu", "USB_P"},
            {15.0, 8.0, 25.0, 8.0, 0.25, "F.Cu", "USB_P"},
            {5.0, 8.4, 25.0, 8.4, 0.25, "F.Cu", "USB_N"},
        };
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(read_kicad_pcb(bm.build()), "USB");
        CHECK(rep.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(rep, "breakout_length_exceeded"));
        CHECK(rep.max_breakout_distance_um == Approx(10000.0));
    }

    // 3. Narrow leg share exceeded (10% > 5%).
    {
        DiffPairInspectOptions opt;
        opt.max_narrow_share = 0.05;
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb_ok, "USB", nullptr, opt);
        CHECK(rep.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(rep, "narrow_leg_share_exceeded"));
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"narrow_leg_share_exceeded\""));
    }

    // 4. Narrow leg on a forbidden layer (B.Cu not in narrow_leg_layers = ["F.Cu"]), plus via anchor breakout.
    {
        BoardBuilder bv;
        bv.props.push_back(prop);
        bv.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "USB_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "USB_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "B.Cu", "USB_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "B.Cu", "USB_N", std::nullopt, std::nullopt},
        };
        // Via at x=15 mm; 1.5 mm narrow leg approaching via on F.Cu (permitted) and 1.0 mm narrow leg on B.Cu (forbidden).
        bv.vias = {
            {15.0, 8.0, 0.5, 0.3, "F.Cu", "B.Cu", "USB_P"},
            {15.0, 8.4, 0.5, 0.3, "F.Cu", "B.Cu", "USB_N"},
        };
        bv.segs = {
            {5.0, 8.0, 13.5, 8.0, 0.25, "F.Cu", "USB_P"},
            {13.5, 8.0, 15.0, 8.0, 0.12, "F.Cu", "USB_P"},
            {15.0, 8.0, 16.0, 8.0, 0.12, "B.Cu", "USB_P"},
            {16.0, 8.0, 25.0, 8.0, 0.25, "B.Cu", "USB_P"},
            {5.0, 8.4, 15.0, 8.4, 0.25, "F.Cu", "USB_N"},
            {15.0, 8.4, 25.0, 8.4, 0.25, "B.Cu", "USB_N"},
        };
        const KiCadPcb pcb_via = read_kicad_pcb(bv.build());
        const DiffPairInspectReport rep_forbid = inspect_diff_pair_by_name(pcb_via, "USB");
        CHECK(rep_forbid.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(rep_forbid, "narrow_leg_layer_forbidden"));
        CHECK_THAT(format_diff_pair_report_json(rep_forbid),
                   ContainsSubstring("\"kind\": \"narrow_leg_layer_forbidden\""));

        // Allowing B.Cu makes both via breakouts (1.5 mm and 1.0 mm <= 2.0 mm, share 12.5% <= 15%) pass!
        DiffPairInspectOptions opt_both;
        opt_both.narrow_leg_layers = std::vector<std::string>{"F.Cu", "B.Cu"};
        const DiffPairInspectReport rep_both = inspect_diff_pair_by_name(pcb_via, "USB", nullptr, opt_both);
        CHECK(rep_both.check_trunk_and_breakout.status == CheckStatus::Pass);
        CHECK(rep_both.max_breakout_distance_um == Approx(1500.0));
        // Separate per-layer, per-width rows for F.Cu and B.Cu.
        CHECK(rep_both.length_by_width_layer.size() == 4);
    }

    // 5. Trunk width violation (strict trunk_width_um with no narrow allowance, and width below breakout_width_um).
    {
        DiffPairIntent strict_intent;
        strict_intent.name = "USB";
        strict_intent.net_p = "USB_P";
        strict_intent.net_n = "USB_N";
        strict_intent.trunk_limits.trunk_width_um = 250.0;
        const DiffPairInspectReport rep = inspect_diff_pair(pcb_ok, strict_intent);
        CHECK(rep.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(rep, "trunk_width_violation"));
        CHECK_THAT(format_diff_pair_report_json(rep), ContainsSubstring("\"kind\": \"trunk_width_violation\""));
    }
    {
        DiffPairInspectOptions opt;
        opt.breakout_width_um = 150.0;  // board has 120 um segments
        const DiffPairInspectReport rep = inspect_diff_pair_by_name(pcb_ok, "USB", nullptr, opt);
        CHECK(rep.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(rep, "trunk_width_violation"));
    }

    // 6. Single narrow leg length limit (pad-to-via 3.0 mm: max anchor distance is 1.5 mm <= 2.0 mm,
    //    but contiguous narrow leg length is 3.0 mm > max_leg_length_um = 2.0 mm).
    {
        BoardBuilder bl;
        bl.props.push_back(prop);
        bl.pads = {
            {"U1", "1", 5.0, 8.0, "F.Cu", "USB_P", std::nullopt, std::nullopt},
            {"U1", "2", 5.0, 8.4, "F.Cu", "USB_N", std::nullopt, std::nullopt},
            {"J1", "1", 25.0, 8.0, "B.Cu", "USB_P", std::nullopt, std::nullopt},
            {"J1", "2", 25.0, 8.4, "B.Cu", "USB_N", std::nullopt, std::nullopt},
        };
        bl.vias = {
            {8.0, 8.0, 0.5, 0.3, "F.Cu", "B.Cu", "USB_P"},
            {8.0, 8.4, 0.5, 0.3, "F.Cu", "B.Cu", "USB_N"},
        };
        bl.segs = {
            {5.0, 8.0, 8.0, 8.0, 0.12, "F.Cu", "USB_P"},
            {8.0, 8.0, 25.0, 8.0, 0.25, "B.Cu", "USB_P"},
            {5.0, 8.4, 8.0, 8.4, 0.12, "F.Cu", "USB_N"},
            {8.0, 8.4, 25.0, 8.4, 0.25, "B.Cu", "USB_N"},
        };
        const KiCadPcb pcb_leg = read_kicad_pcb(bl.build());
        DiffPairInspectOptions opt_ok;
        opt_ok.max_breakout_um = 2000.0;
        opt_ok.max_narrow_share = 0.25;
        const DiffPairInspectReport r_ok = inspect_diff_pair_by_name(pcb_leg, "USB", nullptr, opt_ok);
        CHECK(r_ok.check_trunk_and_breakout.status == CheckStatus::Pass);
        CHECK(r_ok.max_breakout_distance_um == Approx(1500.0));
        CHECK(r_ok.max_narrow_leg_length_um == Approx(3000.0));

        DiffPairInspectOptions opt_fail = opt_ok;
        opt_fail.max_leg_length_um = 2000.0;
        const DiffPairInspectReport r_fail = inspect_diff_pair_by_name(pcb_leg, "USB", nullptr, opt_fail);
        CHECK(r_fail.check_trunk_and_breakout.status == CheckStatus::Fail);
        CHECK(has_finding(r_fail, "breakout_length_exceeded"));
    }
}

TEST_CASE("An exact window finds both signs of a bend that cancels at the load", "[item876]") {
    DiffPairInspectOptions options;
    options.dynamic_phase = PhaseLimits{1000, 1, 500};
    for (bool inverse : {false, true}) {
        const auto board = read_kicad_pcb(make_opposing_bend_board(true, inverse).build());
        for (double step : {25., 100000.}) {
            options.sample_step_um = step;
            const auto report = inspect_diff_pair_by_name(board, "S_BEND", nullptr, options);
            REQUIRE(report.dynamic_phase);
            const auto& phase = *report.dynamic_phase;
            INFO(phase.reason);
            REQUIRE(phase.status == CheckStatus::Fail);
            CHECK(report.overall_status == CheckStatus::Fail);
            CHECK(phase.delay_p_ps == Approx(phase.delay_n_ps));
            CHECK(phase.static_um == Approx(0).margin(1e-8));
            CHECK(phase.worst_length.delta_um == Approx(inverse ? -800. : 800.));
            CHECK(phase.worst_length.start_um == Approx(6400));
            CHECK(phase.worst_length.end_um == Approx(7400));
            CHECK(phase.worst_length.start_p.x == Approx(11400));
            CHECK(phase.worst_time.start_layer_n == "F.Cu");
            CHECK(std::abs(phase.worst_time.delta_ps) > 4);
            const auto json = format_diff_pair_report_json(report);
            CHECK_THAT(json, ContainsSubstring("\"worst_length\""));
            CHECK_THAT(json, ContainsSubstring("\"worst_time\""));
        }
    }
    const auto raw = read_kicad_pcb(make_opposing_bend_board(false).build());
    auto missing = inspect_diff_pair_by_name(raw, "S_BEND", nullptr, options);
    CHECK(missing.dynamic_phase->status == CheckStatus::Unavailable);
    CHECK_FALSE(missing.dynamic_phase->reason.empty());
    CHECK_FALSE(route_timing_hud(*missing.dynamic_phase, {}).delay);
    CHECK_THAT(format_diff_pair_report_json(missing), ContainsSubstring("\"dynamic_phase\""));
    auto stack = StackupDelayModel::build(raw);
    REQUIRE_THROWS(phase_trace(stack, "F.Cu", 200, {}, {1000, 0}));
    REQUIRE_THROWS(phase_via(stack, "F.Cu", "B.Cu"));
    options.calibration.emplace().layers = {{"F.Cu", 5, 0, "test"}};
    const auto calibrated = inspect_diff_pair_by_name(raw, "S_BEND", nullptr, options);
    CHECK(calibrated.dynamic_phase->worst_time.delta_ps == Approx(4));
    CHECK(calibrated.dynamic_phase->delay_p_ps == Approx(140));
    CHECK(calibrated.dynamic_phase->worst_time.start_um == Approx(6400));
}

TEST_CASE("A shifted window edge and simultaneous steps keep the exact sign", "[item876]") {
    std::vector<PhaseStation> path;
    for (const double x : {0., 20., 27., 47.}) {
        const double n = x == 0 ? 0 : x <= 27 ? 1 : 11;
        path.push_back({{{x, 0}, "F.Cu", x, x + (x >= 27 ? 7 : 0)}, {{x, 1}, "F.Cu", x, x + n}});
    }
    auto phase = check_dynamic_phase(path, {10, 6.8, {}});
    CHECK(phase.worst_time.start_um == Approx(17));
    CHECK(phase.worst_time.delta_ps == Approx(6.85));
    CHECK(phase.worst_time.start_n.x == Approx(17));
    CHECK(phase.worst_time.end_n.x == Approx(27));
    path[1].p.step_ps = 5;
    path[2].n.step_ps = 12;
    phase = check_dynamic_phase(path, {7, 5, {}});
    CHECK(phase.worst_time.delta_ps == Approx(-15.5));
    CHECK(phase.worst_time.side == -1);
    CHECK(check_dynamic_phase(path, {0, 0, {}}).status == CheckStatus::Unavailable);
    CHECK(check_dynamic_phase(path, {7, {}, {}}).status == CheckStatus::Unavailable);
    path.back().p.copper_ps = 0;
    CHECK(check_dynamic_phase(path, {7, 3, {}}).status == CheckStatus::Unavailable);
}

TEST_CASE("A series bridge is a point delay and the package overrides apply once", "[item876]") {
    auto b = make_opposing_bend_board(true);
    b.pads = {{"J1", "1", 5, 8, "F.Cu", "A_P", {}, 10}, {"J1", "2", 5, 8.4, "F.Cu", "A_N", {}, 2},
              {"R1", "1", 9, 8, "F.Cu", "A_P", {}, {}}, {"R2", "1", 9, 8.4, "F.Cu", "A_N", {}, {}},
              {"R1", "2", 11, 8, "F.Cu", "B_P", {}, {}}, {"R2", "2", 11, 8.4, "F.Cu", "B_N", {}, {}},
              {"J2", "1", 18, 8, "F.Cu", "B_P", {}, 3}, {"J2", "2", 18, 8.4, "F.Cu", "B_N", {}, 3}};
    b.segs = {{5, 8, 9, 8, 0.2, "F.Cu", "A_P"}, {5, 8.4, 9, 8.4, 0.2, "F.Cu", "A_N"},
              {11, 8, 18, 8, 0.2, "F.Cu", "B_P"}, {11, 8.4, 18, 8.4, 0.2, "F.Cu", "B_N"}};
    PairDelayCalibration cal;
    cal.layers = {{"F.Cu", 5, 0, "test"}};
    b.props = {encode_layer_delay_calibration_property(cal)};
    auto pcb = read_kicad_pcb(b.build());
    XSignalSpec p, n;
    p.name = "P";
    n.name = "N";
    p.start_pin = "J1-1";
    p.end_pin = "J2-1";
    n.start_pin = "J1-2";
    n.end_pin = "J2-2";
    p.start_package_delay_ps = 0;
    p.series_components.push_back({"R1", "resistor", "1", "2", 7});
    n.series_components.push_back({"R2", "resistor", "1", "2", 1});
    const PhaseLimits limits{1000, 5, {}};
    const auto phase = inspect_xsignal_phase(pcb, p, n, limits);
    INFO(phase.reason);
    REQUIRE(phase.status == CheckStatus::Fail);
    CHECK(phase.delay_p_ps == Approx(65));
    CHECK(phase.delay_n_ps == Approx(61));
    CHECK(phase.worst_time.delta_ps == Approx(6));
    CHECK(phase.worst_time.start_um == Approx(3000));
    CHECK(phase.worst_time.start_p.x == Approx(8000));
    p.series_components[0].propagation_delay_ps.reset();
    CHECK(inspect_xsignal_phase(pcb, p, n, limits).status == CheckStatus::Unavailable);
}

TEST_CASE("The limiting measurement sets the phase unit and the color", "[item876]") {
    RouteTimingLimits limits;
    limits.dynamic = {100, {}, 10};
    limits.static_um = 11;
    const std::vector<PhaseStation> path = {
        {{{0, 0}, "F.Cu"}, {{0, 1}, "F.Cu"}},
        {{{105, 0}, "F.Cu", 105, 50}, {{95, 1}, "F.Cu", 95, 49}}};
    const auto phase = check_dynamic_phase(path, limits.dynamic);
    const auto hud = route_timing_hud(phase, limits);
    REQUIRE(hud.dynamic_phase);
    CHECK(hud.dynamic_phase->unit == TimingUnit::Micrometres);
    CHECK(hud.dynamic_phase->color == TimingColor::Yellow);
    limits.dynamic.tolerance_ps = 0.1;
    CHECK(route_timing_hud(phase, limits).dynamic_phase->color == TimingColor::Red);
    limits.dynamic.tolerance_ps = -1;
    CHECK(route_timing_hud(phase, limits).dynamic_phase->color == TimingColor::Unavailable);
    TimingHud unavailable{};
    unavailable.delay.color = TimingColor::Unavailable;
    CHECK_FALSE(unavailable.passes());
}
