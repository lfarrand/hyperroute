// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 344. All boards in these tests are original synthetic boards.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/ground_join_audit.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

using Items = std::vector<std::string>;

std::string num(double v) {
    std::ostringstream os;
    os << v;
    return os.str();
}

std::string xy(const char* head, double x, double y) {
    return "(" + std::string(head) + " " + num(x) + " " + num(y) + ")";
}

std::string pad(const std::string& number, double x, double y, const std::string& net,
                const std::string& rest = "(size 0.8 0.8) (layers \"F.Cu\")",
                const std::string& type = "smd rect") {
    return "(pad \"" + number + "\" " + type + " " + xy("at", x, y) + " " + rest + " (net \"" + net + "\"))";
}

std::string part(const std::string& ref, const std::string& value, double x, double y,
                 const std::string& body, const std::string& lib = "Test:Part",
                 const std::string& layer = "F.Cu") {
    return "(footprint \"" + lib + "\" (layer \"" + layer + "\") (uuid \"" + ref + "_" + num(x) + "_" + num(y) +
           "\") (at " + num(x) + " " + num(y) + ") (property \"Reference\" \"" + ref +
           "\" (at 0 0) (layer \"F.SilkS\")) (property \"Value\" \"" + value +
           "\" (at 0 1) (layer \"F.Fab\")) " + body + ")";
}

std::string track(double x0, double y0, double x1, double y1, const std::string& net,
                  const std::string& layer = "F.Cu", double width = 0.25) {
    return "(segment " + xy("start", x0, y0) + " " + xy("end", x1, y1) + " (width " + num(width) +
           ") (layer \"" + layer + "\") (net \"" + net + "\"))";
}

std::string filled_zone(const std::string& net, const std::string& layer,
                        double x0, double y0, double x1, double y1) {
    const std::string pts = "(pts (xy " + num(x0) + " " + num(y0) + ") (xy " + num(x1) + " " + num(y0) +
                            ") (xy " + num(x1) + " " + num(y1) + ") (xy " + num(x0) + " " + num(y1) + "))";
    return "(zone (net_name \"" + net + "\") (layer \"" + layer + "\") (uuid \"z_" + net + "_" + layer + "_" +
           num(x0) + "\") (polygon " + pts + ") (filled_polygon (layer \"" + layer + "\") " + pts + "))";
}

std::string board(const Items& items, const std::string& variants_sexpr = "") {
    std::string out =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\") (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) "
        "(2 \"B.Cu\" signal) (5 \"F.SilkS\" user))\n";
    if (!variants_sexpr.empty()) out += variants_sexpr + "\n";
    for (const auto& item : items) out += item + "\n";
    return out + ")\n";
}

Items base_two_ground_ics() {
    return {
        part("U1", "MCU", 10, 10, pad("1", 0, 0, "GND") + pad("2", 2, 0, "SIG1")),
        part("U2", "ADC", 90, 10, pad("1", 0, 0, "AGND") + pad("2", -2, 0, "SIG1")),
        track(12, 10, 88, 10, "SIG1"),
    };
}

Items operator+(Items a, const Items& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

GroundJoinSpec two_ground_spec(int expected = 1, std::vector<std::string> allowed_parts = {}) {
    GroundJoinSpec spec;
    spec.ground_nets = {"GND", "AGND"};
    spec.max_join_impedance_ohm = 1.0;
    GroundJoinPermittedSpec pj;
    pj.net_a = "GND";
    pj.net_b = "AGND";
    pj.expected_count = expected;
    pj.allowed_parts = std::move(allowed_parts);
    spec.permitted_joins = {pj};
    return spec;
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_i344_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream os(path / name, std::ios::binary);
        os << text;
        return (path / name).string();
    }
    std::string read(const std::string& name) const {
        std::ifstream is(path / name, std::ios::binary);
        std::ostringstream os;
        os << is.rdbuf();
        return os.str();
    }
};

}  // namespace

TEST_CASE("ground join: one join passes for 0-ohm resistor and ferrite bead", "[ground_join_audit]") {
    const Items r0_board = base_two_ground_ics() + Items{
        part("R1", "0R", 50, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"), "Resistor_SMD:R_0603"),
    };
    const auto rep = audit_ground_joins(read_kicad_pcb(board(r0_board)), two_ground_spec(1));
    CHECK(rep.has_plan);
    CHECK(rep.status == GroundJoinStatus::Pass);
    REQUIRE(rep.variants.size() == 1);
    const auto& base = rep.variants[0];
    CHECK(base.variant.empty());
    CHECK(base.status == GroundJoinStatus::Pass);
    CHECK(base.findings.empty());
    REQUIRE(base.joins.size() == 1);
    CHECK(base.joins[0].ref == "R1");
    CHECK(base.joins[0].type == GroundJoinType::LowImpedancePart);
    CHECK(base.joins[0].part_kind == "resistor");
    REQUIRE(base.joins[0].impedance_ohm.has_value());
    CHECK(*base.joins[0].impedance_ohm == Approx(0.0));
    CHECK(base.joins[0].position_um.x == Approx(50000.0));
    CHECK(base.joins[0].position_um.y == Approx(0.0));
    CHECK(base.joins[0].permitted);
    CHECK(base.joins[0].certain);
    CHECK_THAT(base.joins[0].path_text, ContainsSubstring("R1.2 > R1.1"));

    // A ferrite bead also counts as a single DC join.
    const Items fb_board = base_two_ground_ics() + Items{
        part("FB1", "PBY201209T-601Y-N", 45, 5, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"),
             "Inductor_SMD:L_0805"),
    };
    const auto fb_rep = audit_ground_joins(read_kicad_pcb(board(fb_board)), two_ground_spec(1, {"FB1"}));
    CHECK(fb_rep.status == GroundJoinStatus::Pass);
    REQUIRE(fb_rep.variants[0].joins.size() == 1);
    CHECK(fb_rep.variants[0].joins[0].ref == "FB1");
    CHECK(fb_rep.variants[0].joins[0].part_kind == "ferrite");
}

TEST_CASE("ground join: no join reports missing join and two joins reports extra join", "[ground_join_audit]") {
    // No join between GND and AGND.
    const auto missing = audit_ground_joins(read_kicad_pcb(board(base_two_ground_ics())), two_ground_spec(1));
    CHECK(missing.status == GroundJoinStatus::Fail);
    REQUIRE(missing.variants.size() == 1);
    CHECK(missing.variants[0].joins.empty());
    REQUIRE(missing.variants[0].findings.size() == 1);
    CHECK(missing.variants[0].findings[0].kind == GroundJoinFindingKind::MissingJoin);
    CHECK(missing.variants[0].findings[0].expected_count == 1);
    CHECK(missing.variants[0].findings[0].actual_count == 0);

    // Two 0-ohm joins when only one is expected.
    const Items two_joins = base_two_ground_ics() + Items{
        part("R1", "0R", 40, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        part("R2", "0R", 60, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        track(10, 10, 10, 0, "GND"),
        track(10, 0, 39, 0, "GND"),
        track(39, 0, 39, -3, "GND"),
        track(39, -3, 59, -3, "GND"),
        track(59, -3, 59, 0, "GND"),
        track(41, 0, 41, 3, "AGND"),
        track(41, 3, 61, 3, "AGND"),
        track(61, 3, 61, 0, "AGND"),
        track(61, 0, 90, 0, "AGND"),
        track(90, 0, 90, 10, "AGND"),
    };
    const auto extra = audit_ground_joins(read_kicad_pcb(board(two_joins)), two_ground_spec(1));
    CHECK(extra.status == GroundJoinStatus::Fail);
    REQUIRE(extra.variants[0].joins.size() == 2);
    REQUIRE(extra.variants[0].findings.size() == 1);
    CHECK(extra.variants[0].findings[0].kind == GroundJoinFindingKind::ExtraJoin);
    CHECK(extra.variants[0].findings[0].ref == "R2");
    REQUIRE(extra.variants[0].findings[0].position_um.has_value());
    CHECK(extra.variants[0].findings[0].position_um->x == Approx(60000.0));
    CHECK(extra.variants[0].findings[0].expected_count == 1);
    CHECK(extra.variants[0].findings[0].actual_count == 2);

    // Direct copper short between GND and AGND (routed clear of SIG1) is caught as an extra join.
    const Items shorted = base_two_ground_ics() + Items{
        part("R1", "0R", 50, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        track(10, 10, 10, 20, "GND"),
        track(10, 20, 50, 20, "GND"),
        track(50, 20, 90, 20, "AGND"),
        track(90, 20, 90, 10, "AGND"),
    };
    const auto short_rep = audit_ground_joins(read_kicad_pcb(board(shorted)), two_ground_spec(1, {"R1"}));
    CHECK(short_rep.status == GroundJoinStatus::Fail);
    REQUIRE(short_rep.variants[0].joins.size() == 2);
    CHECK(count_ground_join_findings(short_rep, GroundJoinFindingKind::ExtraJoin) == 1);
    CHECK(count_ground_join_findings(short_rep, GroundJoinFindingKind::MissingJoin) == 0);
}

TEST_CASE("ground join: unfitted 0-ohm part and assembly variants are checked", "[ground_join_audit]") {
    // Unfitted 0-ohm resistor in base assembly does not count as a join.
    const Items dnp_board = base_two_ground_ics() + Items{
        part("R1", "0R", 50, 0, "(attr smd dnp)" + pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
    };
    const auto dnp_rep = audit_ground_joins(read_kicad_pcb(board(dnp_board)), two_ground_spec(1));
    CHECK(dnp_rep.status == GroundJoinStatus::Fail);
    CHECK(dnp_rep.variants[0].joins.empty());
    CHECK(count_ground_join_findings(dnp_rep, GroundJoinFindingKind::MissingJoin) == 1);
    REQUIRE_FALSE(dnp_rep.variants[0].notes.empty());
    CHECK_THAT(dnp_rep.variants[0].notes[0], ContainsSubstring("R1 is not fitted"));

    // Board with three named assembly variants:
    //  * base: R1 fitted (0R), R2 DNP -> Pass
    //  * "isolated": R1 set DNP -> Fail (missing join)
    //  * "dual": R2 fitted (dnp no) alongside R1 -> Fail (extra join)
    //  * "high_r": R1 value changed to 10k -> Fail (missing join)
    const Items variant_items = base_two_ground_ics() + Items{
        part("R1", "0R", 40, 0,
             "(attr smd)"
             "(variant (name \"isolated\") (dnp yes))"
             "(variant (name \"high_r\") (field (name \"Value\") (value \"10k\")))" +
                 pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        part("R2", "0R", 60, 0,
             "(attr smd dnp)"
             "(variant (name \"dual\") (dnp no))" +
                 pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
    };
    const std::string variants_decl =
        "(variants (variant (name \"dual\")) (variant (name \"high_r\")) (variant (name \"isolated\")))";
    const auto vrep = audit_ground_joins(read_kicad_pcb(board(variant_items, variants_decl)), two_ground_spec(1));
    CHECK(vrep.status == GroundJoinStatus::Fail);
    REQUIRE(vrep.variants.size() == 4);

    CHECK(vrep.variants[0].variant.empty());
    CHECK(vrep.variants[0].status == GroundJoinStatus::Pass);
    CHECK(vrep.variants[0].joins.size() == 1);

    CHECK(vrep.variants[1].variant == "dual");
    CHECK(vrep.variants[1].status == GroundJoinStatus::Fail);
    CHECK(vrep.variants[1].joins.size() == 2);
    REQUIRE(vrep.variants[1].findings.size() == 1);
    CHECK(vrep.variants[1].findings[0].kind == GroundJoinFindingKind::ExtraJoin);

    CHECK(vrep.variants[2].variant == "high_r");
    CHECK(vrep.variants[2].status == GroundJoinStatus::Fail);
    CHECK(vrep.variants[2].joins.empty());
    REQUIRE(vrep.variants[2].findings.size() == 1);
    CHECK(vrep.variants[2].findings[0].kind == GroundJoinFindingKind::MissingJoin);

    CHECK(vrep.variants[3].variant == "isolated");
    CHECK(vrep.variants[3].status == GroundJoinStatus::Fail);
    CHECK(vrep.variants[3].joins.empty());
    REQUIRE(vrep.variants[3].findings.size() == 1);
    CHECK(vrep.variants[3].findings[0].kind == GroundJoinFindingKind::MissingJoin);
}

TEST_CASE("ground join: net tie counts once and capacitor does not count as DC join", "[ground_join_audit]") {
    // KiCad net tie with both net_tie_pad_groups AND copper polygon bridge must count exactly ONCE.
    const Items nt_board = base_two_ground_ics() + Items{
        part("NT1", "NetTie_2", 50, 0,
             "(net_tie_pad_groups \"1,2\")"
             "(fp_poly (pts (xy -1 -0.4) (xy 1 -0.4) (xy 1 0.4) (xy -1 0.4)) (layer \"F.Cu\") (fill solid))" +
                 pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"),
             "NetTie:NetTie-2_SMD_Pad0.5mm"),
        // Capacitor between GND and AGND must NOT count as a DC join!
        part("C1", "100nF", 70, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"), "Capacitor_SMD:C_0603"),
        // High-value resistor (10k > 1 ohm) must NOT count as a join!
        part("R9", "10k", 80, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"), "Resistor_SMD:R_0603"),
    };
    const auto rep = audit_ground_joins(read_kicad_pcb(board(nt_board)), two_ground_spec(1));
    CHECK(rep.status == GroundJoinStatus::Pass);
    REQUIRE(rep.variants[0].joins.size() == 1);
    CHECK(rep.variants[0].joins[0].ref == "NT1");
    CHECK(rep.variants[0].joins[0].type == GroundJoinType::NetTie);
    CHECK(rep.variants[0].joins[0].part_kind == "net_tie");

    // Capacitor alone (no net tie, no 0-ohm resistor) must give 0 DC joins -> missing join.
    const Items cap_only = base_two_ground_ics() + Items{
        part("C1", "100nF", 50, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"), "Capacitor_SMD:C_0603"),
        part("CY1", "1nF", 60, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND"), "Capacitor_SMD:C_1206"),
    };
    const auto cap_rep = audit_ground_joins(read_kicad_pcb(board(cap_only)), two_ground_spec(1));
    CHECK(cap_rep.status == GroundJoinStatus::Fail);
    CHECK(cap_rep.variants[0].joins.empty());
    CHECK(count_ground_join_findings(cap_rep, GroundJoinFindingKind::MissingJoin) == 1);
}

TEST_CASE("ground join: 3-pad net tie across three ground nets detects all three pairs", "[ground_join_audit]") {
    const auto make_board = [](const std::string& p1_net, const std::string& p2_net,
                               const std::string& p3_net, const std::string& tie_group) {
        const Items items = {
            part("U1", "ADC", 10, 10, pad("1", 0, 0, "AGND")),
            part("U2", "MCU", 50, 10, pad("1", 0, 0, "DGND")),
            part("U3", "BUCK", 90, 10, pad("1", 0, 0, "PGND")),
            part("NT1", "NetTie_3", 50, 0,
                 "(net_tie_pad_groups \"" + tie_group + "\")" +
                     pad("1", -2, 0, p1_net) + pad("2", 0, 0, p2_net) + pad("3", 2, 0, p3_net),
                 "NetTie:NetTie-3_SMD_Pad0.5mm"),
        };
        return read_kicad_pcb(board(items));
    };

    const auto check_order = [&](const std::string& p1, const std::string& p2,
                                 const std::string& p3, const std::string& tie_group) {
        const KiCadPcb pcb = make_board(p1, p2, p3, tie_group);

        // Expected 1 join on all three pairs passes and detects NT1 as a NetTie on every pair.
        GroundJoinSpec all_three;
        all_three.ground_nets = {"AGND", "DGND", "PGND"};
        all_three.permitted_joins = {
            {"AGND", "DGND", 1, {"NT1"}, {"net_tie"}},
            {"AGND", "PGND", 1, {"NT1"}, {"net_tie"}},
            {"DGND", "PGND", 1, {"NT1"}, {"net_tie"}},
        };
        const auto pass_rep = audit_ground_joins(pcb, all_three);
        CHECK(pass_rep.status == GroundJoinStatus::Pass);
        REQUIRE(pass_rep.variants.size() == 1);
        CHECK(pass_rep.variants[0].findings.empty());
        REQUIRE(pass_rep.variants[0].joins.size() == 3);
        for (const auto& j : pass_rep.variants[0].joins) {
            CHECK(j.ref == "NT1");
            CHECK(j.type == GroundJoinType::NetTie);
            CHECK(j.part_kind == "net_tie");
            CHECK(j.permitted);
        }

        // Forbidding DGND-PGND (expected_count = 0) fails with ground_join.extra on DGND-PGND.
        GroundJoinSpec forbid_dgnd_pgnd;
        forbid_dgnd_pgnd.ground_nets = {"AGND", "DGND", "PGND"};
        forbid_dgnd_pgnd.permitted_joins = {
            {"AGND", "DGND", 1, {"NT1"}, {"net_tie"}},
            {"AGND", "PGND", 1, {"NT1"}, {"net_tie"}},
            {"DGND", "PGND", 0, {}, {}},
        };
        const auto fail_rep = audit_ground_joins(pcb, forbid_dgnd_pgnd);
        CHECK(fail_rep.status == GroundJoinStatus::Fail);
        REQUIRE(fail_rep.variants.size() == 1);
        REQUIRE(fail_rep.variants[0].findings.size() == 1);
        const auto& f = fail_rep.variants[0].findings[0];
        CHECK(f.kind == GroundJoinFindingKind::ExtraJoin);
        CHECK(f.net_a == "DGND");
        CHECK(f.net_b == "PGND");
        CHECK(f.ref == "NT1");
        CHECK(f.expected_count == 0);
        CHECK(f.actual_count == 1);
    };

    check_order("AGND", "DGND", "PGND", "1,2,3");
    check_order("PGND", "AGND", "DGND", "3,1,2");
    check_order("DGND", "PGND", "AGND", "2,3,1");
}

TEST_CASE("ground join: mounting hole connects a shield ground", "[ground_join_audit]") {
    // Single mounting hole with plated screw pad on CHASSIS and ground ring pad on GND.
    const Items mh_board = {
        part("U1", "MCU", 10, 10, pad("1", 0, 0, "GND")),
        part("J1", "USB", 90, 10, pad("S1", 0, 0, "CHASSIS")),
        part("H1", "MountingHole_Pad", 20, 20,
             pad("1", 0, 0, "CHASSIS", "(size 4 4) (drill 3.2) (layers \"*.Cu\")", "thru_hole circle") +
                 pad("2", 2.5, 0, "GND", "(size 1 1) (drill 0.4) (layers \"*.Cu\")", "thru_hole circle"),
             "MountingHole:MountingHole_3.2mm_M3_Pad_Via"),
    };
    GroundJoinSpec spec;
    spec.ground_nets = {"GND", "CHASSIS"};
    spec.permitted_joins = {{"GND", "CHASSIS", 1, {"H1"}, {"mounting_hole"}}};
    const auto rep = audit_ground_joins(read_kicad_pcb(board(mh_board)), spec);
    CHECK(rep.status == GroundJoinStatus::Pass);
    REQUIRE(rep.variants[0].joins.size() == 1);
    CHECK(rep.variants[0].joins[0].ref == "H1");
    CHECK(rep.variants[0].joins[0].type == GroundJoinType::MountingHole);
    CHECK(rep.variants[0].joins[0].position_um.x == Approx(20000.0));
    CHECK(rep.variants[0].joins[0].position_um.y == Approx(20000.0));

    // Two separate mounting holes linked through a declared shared metal enclosure shield.
    const Items dual_mh_board = {
        part("H1", "M3", 10, 10,
             pad("1", 0, 0, "GND", "(size 4 4) (drill 3.2) (layers \"*.Cu\")", "thru_hole circle"),
             "MountingHole:MountingHole_3.2mm_M3_Pad"),
        part("H2", "M3", 90, 10,
             pad("1", 0, 0, "CHASSIS", "(size 4 4) (drill 3.2) (layers \"*.Cu\")", "thru_hole circle"),
             "MountingHole:MountingHole_3.2mm_M3_Pad"),
    };
    GroundJoinSpec shield_spec;
    shield_spec.ground_nets = {"GND", "CHASSIS"};
    shield_spec.permitted_joins = {{"GND", "CHASSIS", 1, {"H1", "H2"}, {"mounting_hole"}}};
    shield_spec.parts = {
        {"H1", "mounting_hole", std::nullopt, {}, "enclosure", "Mechanical drawing sheet 2"},
        {"H2", "mounting_hole", std::nullopt, {}, "enclosure", "Mechanical drawing sheet 2"},
    };
    const auto shield_rep = audit_ground_joins(read_kicad_pcb(board(dual_mh_board)), shield_spec);
    CHECK(shield_rep.status == GroundJoinStatus::Pass);
    REQUIRE(shield_rep.variants[0].joins.size() == 1);
    CHECK(shield_rep.variants[0].joins[0].ref == "H1+H2");
    CHECK(shield_rep.variants[0].joins[0].type == GroundJoinType::MountingHole);
}

TEST_CASE("ground join: signal distance to nearest join across split plane and domains", "[ground_join_audit]") {
    // GND zone covers x in [0, 49.5], AGND zone covers x in [50.5, 100] on In1.Cu.
    // Join R1 is at (50, 0).
    // SIG_NEAR crosses the split at y = 2 mm -> distance ~2 mm.
    // SIG_FAR crosses the split at y = 30 mm -> distance ~30 mm.
    const Items items = {
        part("U1", "MCU", 10, 10,
             pad("1", 0, 0, "GND") + pad("2", 0, -8, "SIG_NEAR") + pad("3", 0, 20, "SIG_FAR")),
        part("U2", "ADC", 90, 10,
             pad("1", 0, 0, "AGND") + pad("2", 0, -8, "SIG_NEAR") + pad("3", 0, 20, "SIG_FAR")),
        part("R1", "0R", 50, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        filled_zone("GND", "In1.Cu", 0, -5, 49.5, 40),
        filled_zone("AGND", "In1.Cu", 50.5, -5, 100, 40),
        track(10, 2, 90, 2, "SIG_NEAR", "F.Cu"),
        track(10, 30, 90, 30, "SIG_FAR", "F.Cu"),
    };
    const auto rep = audit_ground_joins(read_kicad_pcb(board(items)), two_ground_spec(1));
    CHECK(rep.status == GroundJoinStatus::Pass);
    REQUIRE(rep.variants[0].signals.size() == 2);
    const auto& s_far = rep.variants[0].signals[0];   // SIG_FAR < SIG_NEAR alphabetically
    const auto& s_near = rep.variants[0].signals[1];
    CHECK(s_far.net == "SIG_FAR");
    CHECK(s_far.evidence == "plane_crossing+component_domain");
    REQUIRE(s_far.nearest_join_distance_mm.has_value());
    CHECK(*s_far.nearest_join_distance_mm == Approx(30.0).margin(1.0));
    CHECK(s_far.nearest_join_ref == "R1");

    CHECK(s_near.net == "SIG_NEAR");
    REQUIRE(s_near.nearest_join_distance_mm.has_value());
    CHECK(*s_near.nearest_join_distance_mm == Approx(2.0).margin(1.0));
    CHECK(s_near.nearest_join_ref == "R1");
    CHECK(*s_near.nearest_join_distance_mm < *s_far.nearest_join_distance_mm);

    // Without a join, distance is nullopt.
    const auto no_join = audit_ground_joins(read_kicad_pcb(board(base_two_ground_ics())), std::nullopt);
    CHECK(no_join.status == GroundJoinStatus::Informational);
    REQUIRE(no_join.variants[0].signals.size() == 1);
    CHECK(no_join.variants[0].signals[0].net == "SIG1");
    CHECK_FALSE(no_join.variants[0].signals[0].nearest_join_distance_mm.has_value());
}

TEST_CASE("ground join: no-plan informational mode gives no verdict and single ground is not applicable",
          "[ground_join_audit]") {
    const Items r0_board = base_two_ground_ics() + Items{
        part("R1", "0R", 50, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
    };
    const auto info = audit_ground_joins(read_kicad_pcb(board(r0_board)), std::nullopt);
    CHECK_FALSE(info.has_plan);
    CHECK(info.active());
    CHECK(info.status == GroundJoinStatus::Informational);
    REQUIRE(info.variants.size() == 1);
    CHECK(info.variants[0].status == GroundJoinStatus::Informational);
    CHECK(info.variants[0].findings.empty());
    REQUIRE(info.variants[0].joins.size() == 1);
    CHECK(info.variants[0].joins[0].ref == "R1");

    // Single ground net -> NotApplicable and inactive (keeps single-GND board audits unchanged).
    const Items single_gnd = {
        part("U1", "MCU", 10, 10, pad("1", 0, 0, "GND") + pad("2", 2, 0, "SIG")),
        part("U2", "LED", 20, 10, pad("1", 0, 0, "GND") + pad("2", 2, 0, "SIG")),
    };
    const auto na = audit_ground_joins(read_kicad_pcb(board(single_gnd)), std::nullopt);
    CHECK_FALSE(na.active());
    CHECK(na.status == GroundJoinStatus::NotApplicable);
    CHECK(na.variants.empty());
}

TEST_CASE("ground join: unassessed when declared ground net is absent or zone is unfilled", "[ground_join_audit]") {
    // Declared ground net PGND is missing from the board.
    GroundJoinSpec missing_net_spec;
    missing_net_spec.ground_nets = {"GND", "PGND"};
    missing_net_spec.permitted_joins = {{"GND", "PGND", 1, {}, {}}};
    const Items gnd_only = {part("U1", "MCU", 10, 10, pad("1", 0, 0, "GND"))};
    const auto rep_missing = audit_ground_joins(read_kicad_pcb(board(gnd_only)), missing_net_spec);
    CHECK(rep_missing.status == GroundJoinStatus::Unassessed);
    CHECK(count_ground_join_findings(rep_missing, GroundJoinFindingKind::Unassessed) == 1);

    // A pad with an uncertain trapezoid extent touching another ground net gives a possible (uncertain) join.
    const Items uncertain_shape = {
        part("U1", "MCU", 10, 10, pad("1", 0, 0, "GND")),
        part("U2", "ADC", 11.2, 10,
             "(pad \"1\" smd trapezoid (at 0 0) (size 1.0 1.0) (rect_delta 0 0.8) (layers \"F.Cu\") (net \"AGND\"))"),
    };
    const auto rep_uncertain = audit_ground_joins(read_kicad_pcb(board(uncertain_shape)), two_ground_spec(0));
    CHECK(rep_uncertain.status == GroundJoinStatus::Unassessed);
    CHECK(count_ground_join_findings(rep_uncertain, GroundJoinFindingKind::Unassessed) == 1);
}

TEST_CASE("ground join: plan schema round-trip and strict validation", "[ground_join_audit][routing_plan]") {
    RoutingPlan plan = make_default_autoroute_plan();
    GroundJoinSpec spec;
    spec.ground_nets = {"GND", "AGND", "CHASSIS"};
    spec.max_join_impedance_ohm = 0.5;
    spec.permitted_joins = {
        {"GND", "AGND", 1, {"FB1"}, {"ferrite", "net_tie"}},
        {"GND", "CHASSIS", 1, {"H1"}, {"mounting_hole"}},
    };
    spec.parts = {
        {"FB1", "ferrite", 0.1, {{"1", "2"}}, "", "Datasheet DCR 0.1 ohm"},
        {"H1", "mounting_hole", std::nullopt, {}, "enclosure", "Mechanical sheet 1"},
    };
    plan.ground_joins = spec;
    REQUIRE(validate_routing_plan(plan).empty());

    const std::string json = serialize_routing_plan_json(plan);
    const auto parsed = parse_routing_plan_json(json);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_routing_plan_json(parsed.plan) == json);

    // Plugin plan format refuses ground_joins.
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);

    // Reject unknown keys in ground_joins.
    const auto bad_key = parse_routing_plan_json(
        R"({"schema_version":1,"ground_joins":{"ground_nets":["GND","AGND"],"unknown_field":1},"stages":[{"id":"r","stage":"route"}]})");
    CHECK_FALSE(bad_key.ok);
    REQUIRE_FALSE(bad_key.errors.empty());
    CHECK_THAT(bad_key.errors[0].path, ContainsSubstring("unknown_field"));

    // Validation catches invalid specs.
    const auto check_invalid = [&](auto mutate, const std::string& expect) {
        RoutingPlan p = plan;
        mutate(*p.ground_joins);
        std::string all;
        for (const auto& e : validate_routing_plan(p)) all += e.path + ": " + e.message + "\n";
        CHECK_THAT(all, ContainsSubstring(expect));
    };
    check_invalid([](GroundJoinSpec& s) { s.ground_nets = {"GND"}; }, "at least two ground nets");
    check_invalid([](GroundJoinSpec& s) { s.ground_nets = {"GND", "GND"}; }, "duplicate ground net");
    check_invalid([](GroundJoinSpec& s) { s.max_join_impedance_ohm = -1.0; }, "finite number >= 0");
    check_invalid([](GroundJoinSpec& s) { s.permitted_joins[0].net_b = "NOPE"; }, "not in ground_nets");
    check_invalid([](GroundJoinSpec& s) { s.permitted_joins[0].net_b = "GND"; }, "must differ from net_a");
    check_invalid([](GroundJoinSpec& s) { s.permitted_joins[0].expected_count = -1; }, "expected_count must be >= 0");
    check_invalid([](GroundJoinSpec& s) { s.permitted_joins[0].allowed_kinds = {"wire"}; }, "expected net_tie");
    check_invalid([](GroundJoinSpec& s) { s.parts[0].kind = "diode"; }, "expected resistor");
    check_invalid([](GroundJoinSpec& s) { s.parts[0].impedance_ohm = -0.1; }, "impedance_ohm must be");
    check_invalid([](GroundJoinSpec& s) {
        s.parts.push_back({"C1", "capacitor", std::nullopt, {{"1", "2"}}, "", ""});
    }, "isolated or capacitor part has no pairs");
}

TEST_CASE("ground join: CLI JSON and HTML reports are deterministic and feed finding_order",
          "[ground_join_audit][cli]") {
    const Items two_joins = base_two_ground_ics() + Items{
        part("R1", "0R", 40, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        part("R2", "0R", 60, 0, pad("1", -1, 0, "GND") + pad("2", 1, 0, "AGND")),
        track(10, 10, 10, 0, "GND"),
        track(10, 0, 39, 0, "GND"),
        track(39, 0, 39, -3, "GND"),
        track(39, -3, 59, -3, "GND"),
        track(59, -3, 59, 0, "GND"),
        track(41, 0, 41, 3, "AGND"),
        track(41, 3, 61, 3, "AGND"),
        track(61, 3, 61, 0, "AGND"),
        track(61, 0, 90, 0, "AGND"),
        track(90, 0, 90, 10, "AGND"),
    };
    RoutingPlan plan = make_default_autoroute_plan();
    plan.ground_joins = two_ground_spec(1);

    const TempDir dir;
    const std::string pcb_path = dir.write("b.kicad_pcb", board(two_joins));
    const std::string plan_path = dir.write("p.json", serialize_routing_plan_json(plan));

    const auto run = [&](const std::string& tag, const std::vector<std::string>& extra_args) {
        std::vector<std::string> args = {
            "--pcb-in", pcb_path, "--audit-board",
            "--audit-json", (dir.path / (tag + ".json")).string(),
            "--report-html", (dir.path / (tag + ".html")).string(),
        };
        args.insert(args.end(), extra_args.begin(), extra_args.end());
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        INFO(out.str() << err.str());
        CHECK(code == kExitOk);
        return std::pair{dir.read(tag + ".json"), dir.read(tag + ".html")};
    };

    const auto one = run("t1", {"--plan", plan_path, "--threads", "1"});
    const auto four = run("t4", {"--plan", plan_path, "--threads", "4"});
    CHECK(one == four);
    const auto& [json, html] = one;
    CHECK_THAT(json, ContainsSubstring("\"ground_joins\": {\"has_plan\":true"));
    CHECK_THAT(json, ContainsSubstring("\"code\":\"ground_join.extra\""));
    CHECK_THAT(json, ContainsSubstring("\"net\":\"SIG1\""));
    CHECK_THAT(json, ContainsSubstring("ground_join_failures=1"));
    CHECK_THAT(html, ContainsSubstring("<h2>Ground Net Joins</h2>"));
    CHECK_THAT(html, ContainsSubstring("ground_join.extra"));
    CHECK_THAT(html, ContainsSubstring("SIG1"));

    // Without --plan, informational mode lists both joins and emits no verdict/failures.
    const auto info = run("info", {});
    CHECK_THAT(info.first, ContainsSubstring("\"ground_joins\": {\"has_plan\":false"));
    CHECK_THAT(info.first, ContainsSubstring("\"status\":\"informational\""));
    CHECK(info.first.find("ground_join.extra") == std::string::npos);
    CHECK(info.first.find("ground_join_failures") == std::string::npos);
    CHECK_THAT(info.second, ContainsSubstring("<h2>Ground Net Joins</h2>"));
}
