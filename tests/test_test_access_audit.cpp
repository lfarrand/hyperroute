// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

#include "kr/kicad_pcb.hpp"
#include "kr/test_access_audit.hpp"

namespace {
using namespace kr;

KiCadPcb fixture(const std::string& items) {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (net 0 "") (net 1 "A") (net 2 "B") (net 3 "C")
        )" + items + ")");
}

std::string point(const std::string& ref, double x, int net = 1) {
    return "(footprint \"TestPoint:TestPoint_Pad_D1.0mm\" (layer F.Cu) (at " + std::to_string(x) +
           " 0) (property Reference \"" + ref + "\") (pad 1 smd circle (at 0 0) (size 1 1)"
           " (layers F.Cu F.Mask) (net " + std::to_string(net) + ")))";
}

TEST_CASE("Fixture pitch applies to all nets and includes the exact limit", "[test_access264]") {
    auto p = default_test_fixture_profile();
    const auto board = fixture(point("TP2", 1.27, 2) + point("TP1", 0));
    const auto dense = audit_test_access(board);
    CHECK(dense.metric == "physical access only");
    CHECK(dense.profile.name == "HyperRoute ICT 100 mil");
    CHECK_FALSE(dense.profile.source.empty());
    CHECK_FALSE(dense.profile.date.empty());
    CHECK(dense.profile.min_diameter_um == 890);
    CHECK(dense.profile.min_pitch_um == 2540);
    REQUIRE(dense.nets.size() == 3);
    REQUIRE(dense.nets.at("A").targets.size() == 1);
    CHECK(dense.nets.at("A").targets[0].kind == ProbeKind::TestPad);
    CHECK(dense.nets.at("B").pitch_conflicts.size() == 1);
    CHECK(dense.no_access == std::vector<std::string>{"B", "C"});

    p.name = "Dense probes";
    p.min_pitch_um = 1270;
    const auto sparse = audit_test_access(board, p);
    CHECK(sparse.profile.name == p.name);
    CHECK(sparse.profile.body_clearance_um == p.body_clearance_um);
    CHECK(sparse.nets.at("B").targets.size() == 1);
    CHECK(sparse.no_access == std::vector<std::string>{"C"});

    const auto excluded = audit_test_access(board, default_test_fixture_profile(), {"A"});
    CHECK(excluded.nets.at("A").do_not_probe);
    CHECK(excluded.nets.at("A").targets.empty());
    CHECK(excluded.nets.at("B").targets.size() == 1);
    CHECK(excluded.no_access == std::vector<std::string>{"C"});
}

TEST_CASE("Single choices precede spare targets and pitch also applies within a net", "[test_access264]") {
    const auto board = fixture(point("TP1", 0) + point("TP2", 1, 2) + point("TP3", 5) +
                               point("TP4", 6) + point("TP5", 10));
    const auto r = audit_test_access(board);
    const auto& a = r.nets.at("A");
    REQUIRE(a.targets.size() == 2);
    CHECK(a.targets[0].id == "TP3.1");
    CHECK(a.targets[1].position_um.x == 10000);
    CHECK(a.pitch_conflicts.size() == 2);
    CHECK(r.nets.at("B").targets.size() == 1);
}

TEST_CASE("A do_not_probe name also protects copper absent from the net table", "[test_access264]") {
    auto board = fixture(point("TP1", 0));
    board.nets.clear();
    const auto r = audit_test_access(board, default_test_fixture_profile(), {"A"});
    CHECK(r.nets.at("A").do_not_probe);
    CHECK(r.nets.at("A").targets.empty());
    CHECK(r.no_access.empty());
}

TEST_CASE("Mask margins pass from board to part to pad without enlarging copper", "[test_access264]") {
    const auto pcb = fixture(R"(
        (setup (pad_to_mask_clearance -0.1) (tenting back))
        (via (at 0 0) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 1))
        (footprint "L:P" (layer F.Cu) (at 0 0) (property Reference "J1")
          (solder_mask_margin -0.05)
          (pad 1 thru_hole circle (at 4 0) (size 1 1) (drill 0.4) (layers *.Cu *.Mask) (net 2))
          (pad 2 thru_hole circle (at 8 0) (size 0.8 0.8) (drill 0.4) (layers *.Cu *.Mask)
             (solder_mask_margin 0.2) (net 3))))");
    const auto r = audit_test_access(pcb);
    CHECK(r.no_access == std::vector<std::string>{"A", "C"});
    REQUIRE(r.nets.at("B").targets.size() == 1);
    CHECK(r.nets.at("B").targets.front().diameter_um == 900);
}

TEST_CASE("Height rules use the actual side and the body edge", "[test_access264]") {
    const auto pcb = fixture(point("TP1", 3) + R"(
        (footprint "L:Part" (at 0 0) (layer F.Cu) (property Reference "U1") (property MPN "part")
            (fp_rect (start -1 -1) (end 1 1) (layer F.Fab)))
        (footprint "L:Part" (at 3 0) (layer B.Cu) (property Reference "U2") (property Height "10 mm")
            (fp_rect (start -1 -1) (end 1 1) (layer B.CrtYd))))");
    const auto unknown = audit_test_access(pcb);
    CHECK(unknown.unknown_height == std::vector<std::string>{"U1"});
    CHECK(unknown.missing_body_outline.empty());
    CHECK(unknown.nets.at("A").targets.empty());
    auto p = default_test_fixture_profile();
    HeightPlan plan;
    plan.parts_mm["part"] = 5.08;
    auto check = [&] { return audit_test_access(pcb, p, {}, plan); };
    CHECK(check().unknown_height.empty());
    CHECK(check().nets.at("A").targets.size() == 1);
    plan.parts_mm["part"] = 5.09;
    CHECK(check().nets.at("A").targets.empty());
    p.body_clearance_um[5.08] = 2000;
    CHECK(check().nets.at("A").targets.size() == 1);
    p.body_clearance_um[5.08] = 2001;
    CHECK(check().nets.at("A").targets.empty());
}

TEST_CASE("Pad property, mask layer, diameter and probe side control pad access", "[test_access264]") {
    const auto pcb = fixture(R"(
        (footprint "L:P" (layer F.Cu) (at 0 0) (property Reference "J1")
          (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 1))
          (pad 2 smd rect (at 4 0) (size 1 1) (property pad_prop_testpoint) (layers F.Cu) (net 1))
          (pad 3 smd oval (at 8 0) (size 2 0.88) (property pad_prop_testpoint) (layers F.Cu F.Mask) (net 1))
          (pad 4 smd rect (at 12 0) (size 1 1) (property pad_prop_testpoint) (layers F.Cu F.Mask)
             (solder_mask_margin -0.06) (net 1))
          (pad 5 smd roundrect (at 16 0) (size 1 0.89) (property pad_prop_testpoint) (layers F.Cu F.Mask) (net 2))
          (pad 6 thru_hole circle (at 20 0) (size 1 1) (drill 0.4) (layers *.Cu B.Mask)
             (remove_unused_layers no) (net 3))
          (pad 7 np_thru_hole circle (at 24 0) (size 2 2) (drill 1) (layers *.Cu *.Mask) (net 1))))");
    auto p = default_test_fixture_profile();
    p.side = "F.Cu";
    const auto front = audit_test_access(pcb, p);
    CHECK(front.missing_body_outline == std::vector<std::string>{"J1"});
    CHECK(front.no_access == std::vector<std::string>{"A", "C"});
    REQUIRE(front.nets.at("B").targets.size() == 1);
    CHECK(front.nets.at("B").targets.front().diameter_um == 890);
    p.side = "B.Cu";
    const auto back = audit_test_access(pcb, p);
    CHECK(back.no_access == std::vector<std::string>{"A", "B"});
    REQUIRE(back.nets.at("C").targets.size() == 1);
    const auto& pin = back.nets.at("C").targets.front();
    CHECK(pin.kind == ProbeKind::ThroughHolePin);
    CHECK(pin.side == "B.Cu");
    CHECK(pin.id == "J1.6");
}

TEST_CASE("Via faces use KiCad defaults, board settings, overrides and span", "[test_access264]") {
    const std::string via = "(via (at 0 0) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 1))";
    CHECK(audit_test_access(fixture(via)).nets.at("A").targets.empty());
    const auto pcb = fixture("(setup (tenting front))" + via + R"(
        (via (at 4 0) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 2)
             (tenting (front no) (back yes)))
        (via (at 8 0) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 3) (covering (back yes)))
        (via blind (at 12 0) (size 1) (drill 0.4) (layers In1.Cu In2.Cu) (net 3))
        (via (at 16 0) (size 0.8) (drill 0.2) (layers F.Cu B.Cu) (net 3)))");
    const auto r = audit_test_access(pcb);
    REQUIRE(r.nets.at("A").targets.size() == 1);
    CHECK(r.nets.at("A").targets[0].side == "B.Cu");
    REQUIRE(r.nets.at("B").targets.size() == 1);
    CHECK(r.nets.at("B").targets[0].kind == ProbeKind::Via);
    CHECK(r.nets.at("B").targets[0].side == "F.Cu");
    CHECK(r.no_access == std::vector<std::string>{"C"});

    const auto both = audit_test_access(fixture("(setup (pcbplotparams (viasonmask yes)))" + via));
    CHECK(both.nets.at("A").targets.size() == 1);
    CHECK(both.nets.at("A").pitch_conflicts.size() == 1);
}

TEST_CASE("Unresolved mask data never supplies a target", "[test_access264]") {
    auto pcb = fixture(R"(
        (via (at 0 0) (size 1) (drill 0.4) (layers F.Cu B.Cu) (net 1))
        (footprint "L:P" (layer F.Cu) (at 5 0) (property Reference "TP1")
          (pad 1 smd circle (at 0 0) (size 1 1) (net 2))))");
    pcb.via_defaults.tent_front = ViaFeature::FromBoard;
    auto p = default_test_fixture_profile();
    p.side = "F.Cu";
    const auto r = audit_test_access(pcb, p);
    CHECK(r.no_access.size() == 3);
    REQUIRE(r.nets.at("A").unknown_mask.size() == 1);
    CHECK(r.nets.at("A").unknown_mask.front().side == "F.Cu");
    CHECK(r.nets.at("B").unknown_mask.size() == 1);
}

TEST_CASE("Invalid fixture limits fail before the audit", "[test_access264]") {
    const auto pcb = fixture("");
    auto p = default_test_fixture_profile();
    SECTION("No source") { p.source.clear(); }
    SECTION("Unknown face") { p.side = "F.Mask"; }
    SECTION("Zero pitch") { p.min_pitch_um = 0; }
    SECTION("Infinite target") { p.min_diameter_um = std::numeric_limits<double>::infinity(); }
    SECTION("No base clearance") { p.body_clearance_um.erase(0); }
    SECTION("Negative gap") { p.body_clearance_um[1] = -1; }
    CHECK_THROWS_AS(audit_test_access(pcb, p), std::invalid_argument);
}

}  // namespace
