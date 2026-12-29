// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hdi_lamination.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;

// Two transitions joined on the outer and innermost laser layers. The second
// laser pair is offset by 1 mm from the first. Also used for native DRC.
std::string hdi_board(int n, int levels) {
    auto layer = [n](int i) -> std::string {
        if (i == 0) return "F.Cu";
        if (i == n - 1) return "B.Cu";
        return "In" + std::to_string(i) + ".Cu";
    };
    std::ostringstream s;
    s << R"((kicad_pcb (version 20260206) (generator "hyperroute")
      (layers )";
    for (int i = 0; i < n; ++i)
        s << '(' << (i == 0 ? 0 : i == n - 1 ? 2 : 2 * i + 2) << " \"" << layer(i) << "\" signal)";
    s << R"((25 "Edge.Cuts" user)) (setup (stackup )";
    for (int i = 0; i < n; ++i) {
        s << "(layer \"" << layer(i) << R"(" (type "copper") (thickness 0.035)))";
        if (i + 1 < n)
            s << "(layer \"dielectric " << i + 1 << "\" (type \""
              << (i < levels || i >= n - levels - 1 ? "prepreg" : "core")
              << R"(") (thickness 0.075) (material "FR4")))";
    }
    s << R"()) (gr_rect (start 5 5) (end 25 20) (stroke (width 0.1) (type solid))
        (fill no) (layer "Edge.Cuts")) )";
    auto trace = [&](int x, int y, int x2, int y2, int i) {
        s << "(segment (start " << x << ' ' << y << ") (end " << x2 << ' ' << y2
          << ") (width 0.2) (layer \"" << layer(i) << R"(") (net "SIG")))";
    };
    trace(10, 10, 20, 10, 0);
    for (int i = 0; i < levels; ++i) {
        for (int x : {10, 20}) {
            s << "(via micro (at " << x << ' ' << 10 + i
              << ") (size 0.4) (drill 0.1) (layers \"" << layer(i) << "\" \"" << layer(i + 1)
              << R"(") (filling yes) (capping yes) (net "SIG")))";
            if (i) trace(x, 9 + i, x, 10 + i, i);
        }
    }
    trace(10, 9 + levels, 20, 9 + levels, levels);
    return s.str() + ')';
}

HdiProfile profile() {
    HdiProfile p;
    p.fabricator = "supplier-A";
    p.min_capture_ring_um = 100;
    p.min_target_ring_um = 80;
    p.min_wrap_um = 5;
    p.min_cap_um = 10;
    p.max_dimple_um = 15;
    p.min_stagger_um = 500;
    p.min_resin_percent = 45;
    p.min_thermal_cycles = 100;
    p.min_reflows = 6;
    return p;
}

HdiProcess process(int n, HdiBuild build) {
    HdiProcess m;
    m.build = build;
    m.plies.resize(n - 1, {"1080", 50, true});
    m.standard.wrap_um = 5;
    m.standard.dimple_um = 15;
    m.standard.cap_um = 10;
    m.standard.copper_filled = true;
    return m;
}

bool has(const HdiAudit& audit, const std::string& code) {
    return std::any_of(audit.findings.begin(), audit.findings.end(),
                       [&](const auto& f) { return f.code == code; });
}

TEST_CASE("Each HDI press joins both filled faces and exposes one drill pair", "[hdi]") {
    for (auto build : {HdiBuild::OnePlusN, HdiBuild::TwoPlusN, HdiBuild::ThreePlusN, HdiBuild::AnyLayer}) {
        const auto g = HdiLaminationGraph::build(8, build);
        REQUIRE(g.sequential_presses == (build == HdiBuild::AnyLayer ? 3 : static_cast<int>(build) + 1));
        REQUIRE(g.steps.front().operation == HdiOperation::CorePress);
        for (std::size_t i = 0; i < g.steps.size(); ++i) {
            const auto& step = g.steps[i];
            for (auto dep : step.requires_steps) REQUIRE(dep < i);
            if (step.operation == HdiOperation::Mechanical && step.cycle > 0) {
                REQUIRE(step.requires_steps.size() == 2);
                for (auto dep : step.requires_steps)
                    CHECK(g.steps[dep].operation == HdiOperation::CopperFill);
            }
        }
        CHECK(g.drill_step({0, 7}, "through"));
        CHECK_FALSE(g.drill_step({0, 7}, "blind"));
        CHECK_FALSE(g.drill_step({0, 2}, "micro"));
        CHECK_FALSE(g.drill_step({0, 2}, "blind"));
        CHECK_FALSE(g.drill_step({1, 5}, "buried"));
        CHECK(g.drill_step({6, 7}, "micro"));
        CHECK(g.drill_step({3, 4}, "micro").has_value() == (build == HdiBuild::AnyLayer));
    }
    CHECK(HdiLaminationGraph::build(7, HdiBuild::OnePlusN).steps.empty());
    CHECK(HdiLaminationGraph::build(6, HdiBuild::ThreePlusN).steps.empty());
}

TEST_CASE("Native 6L and 8L laser transitions have no automatic coupon signoff", "[hdi]") {
    for (int n : {6, 8}) {
        auto board = read_kicad_pcb(hdi_board(n, n / 2 - 2));
        auto m = process(n, n == 6 ? HdiBuild::OnePlusN : HdiBuild::TwoPlusN);
        auto a = audit_pcb_hdi(board, profile(), m);
        REQUIRE(a.findings.empty());
        CHECK_FALSE(a.qualified());
        REQUIRE(a.drill_steps.size() == board.vias.size());
        REQUIRE(a.drill_steps.front().has_value());
        CHECK(a.graph.steps[*a.drill_steps.front()].cycle == n / 2 - 2);
        CHECK(a.interfaces.size() == (n == 6 ? 0 : 2));
        for (const auto& edge : a.interfaces) {
            CHECK(edge.kind == HdiInterfaceKind::Staggered);
            CHECK(edge.pitch_um == 1000);
        }
        std::swap(board.vias[0].start_layer, board.vias[0].end_layer);
        CHECK(audit_pcb_hdi(board, profile(), m).findings.empty());
        board.vias[0].end_layer = "In3.Cu";
        CHECK(has(audit_pcb_hdi(board, profile(), m), "impossible_drill_span"));
    }
}

TEST_CASE("HDI screens mirror each ply and fail closed on omitted stack data", "[hdi]") {
    auto pcb = read_kicad_pcb(hdi_board(6, 1));
    auto m = process(6, HdiBuild::OnePlusN);
    auto p = profile();
    auto audit = [&] { return audit_pcb_hdi(pcb, p, m); };
    SECTION("copper") { pcb.stackup.copper_layers[1].thickness_um = 18; }
    SECTION("dielectric") { pcb.stackup.dielectrics[1].thickness_um = 80; }
    SECTION("weave") { m.plies.back().glass_style = "2116"; }
    SECTION("two plies per gap") {
        auto& d = pcb.stackup.dielectrics;
        d.front().thickness_um = d.back().thickness_um = 35;
        auto extra = d.front();
        extra.thickness_um = 45;
        d.insert(d.begin() + 1, extra);
        extra = d.back();
        extra.thickness_um = 45;
        d.insert(d.end() - 1, extra);
        m.plies.resize(7, m.plies.front());
        CHECK_FALSE(has(audit(), "asymmetric_stackup"));
        CHECK(has(audit(), "laser_aspect_ratio"));
        std::swap(d[0], d[1]);
    }
    SECTION("absent stackup or incomplete layer build") {
        pcb.stackup.copper_layers[1].thickness_um.reset();
        CHECK(has(audit(), "incomplete_stackup"));
        pcb.stackup.has_stackup = false;
        CHECK(has(audit(), "incomplete_stackup"));
        m.build = HdiBuild::ThreePlusN;
        CHECK(has(audit(), "invalid_buildup"));
        return;
    }
    CHECK(has(audit(), "asymmetric_stackup"));
}

TEST_CASE("Profile and process measurements screen microvia geometry and fatigue risks", "[hdi]") {
    auto pcb = read_kicad_pcb(hdi_board(8, 2));
    auto p = profile();
    auto m = process(8, HdiBuild::TwoPlusN);
    auto audit = [&] { return audit_pcb_hdi(pcb, p, m); };
    SECTION("Class 2 and 3 aspect ratio boundaries and finished hole basis") {
        auto& d = pcb.stackup.dielectrics;
        d.front().thickness_um = d.back().thickness_um = 85;
        CHECK(has(audit(), "laser_aspect_ratio"));
        p.product_class = HdiClass::Class2;
        p.revision = HdiRevision::Ipc2226A;
        CHECK(audit().findings.empty());
        p.diameter = HdiDiameter::Finished;
        CHECK(has(audit(), "invalid_laser_diameter"));
        m.standard.finished_um = 90;
        CHECK(has(audit(), "laser_aspect_ratio"));
        p.max_aspect = 0.95;
        CHECK(audit().findings.empty());
    }
    SECTION("endpoint lands and plating") {
        pcb.vias[0].padstack_raw = "(padstack)";
        CHECK(has(audit(), "target_ring"));
        auto& v = m.overrides[0] = m.standard;
        v.target_pad_um = 260;
        v.capture_pad_um = 300;
        CHECK(audit().findings.empty());
        v.target_pad_um = 259;
        v.capture_pad_um = 299;
        v.dimple_um = 16;
        v.wrap_um.reset();
        v.copper_filled = false;
        for (auto code : {"target_ring", "capture_ring", "wrap_plating", "dimple", "copper_fill"})
            CHECK(has(audit(), code));
        p.min_wrap_um = 0;
        CHECK(has(audit(), "missing_wrap_spec"));
    }
    SECTION("VIPPO needs actual fill, capping and the specified cap thickness") {
        auto& pad = pcb.footprints.emplace_back().pads.emplace_back();
        pad.pad_type = "smd";
        pad.pad_shape = "rect";
        pad.copper_layers = {"F.Cu"};
        pad.position_um = pcb.vias[0].position_um;
        pad.size_um = {400, 400};
        CHECK(audit().findings.empty());
        m.standard.cap_um = 9;
        CHECK(has(audit(), "vippo_cap"));
        m.standard.cap_um = 10;
        pcb.vias[0].protection.capped = ViaFeature::No;
        CHECK(has(audit(), "vippo_cap"));
        pcb.vias[0].protection.filled = ViaFeature::No;
        CHECK(has(audit(), "copper_fill"));
    }
    SECTION("stagger pitch, resin and laser compatibility") {
        pcb.vias[2].position_um.y -= 500;
        CHECK(audit().findings.empty());
        pcb.vias[2].position_um.y -= 1;
        m.plies[1].laser_compatible = false;
        m.plies[1].resin_percent = 44;
        for (auto code : {"stagger_pitch", "resin_starvation", "glass_weave"})
            CHECK(has(audit(), code));
    }
    SECTION("invalid inputs cannot qualify") {
        p.min_reflows = 0;
        m.overrides[100] = m.standard;
        for (auto& v : pcb.vias) v.drill_um = 0;
        for (auto code : {"incomplete_profile", "unknown_via_override", "invalid_via_geometry", "no_microvias"})
            CHECK(has(audit(), code));
    }
}

KiCadPcb stack_board() {
    auto pcb = read_kicad_pcb(hdi_board(8, 3));
    auto vias = pcb.vias;
    pcb.vias = {vias[4], vias[0], vias[2]};
    for (auto& v : pcb.vias) v.position_um = vias[0].position_um;
    return pcb;
}

HdiCouponLedger coupon(const HdiBinding& binding) {
    HdiCouponLedger ledger;
    ledger.binding = binding;
    ledger.coupon = "C-\"47\"";
    ledger.signer = "lab";
    ledger.signature = "fixture-signature";
    ledger.tests[HdiTest::Ist] = {HdiStatus::Pass, "IST-1", 100, 10};
    ledger.tests[HdiTest::Microsection] = {HdiStatus::Pass, "section-1", 0, 12};
    ledger.tests[HdiTest::Reflow] = {HdiStatus::Pass, "heat-1", 6, 14};
    return ledger;
}

// Only accept this fixture's exact payload, signer and signature.
HdiQualification verified(const HdiCouponLedger& ledger) {
    return {&ledger, 10, [expected = ledger.signing_payload()](auto signer, auto payload, auto signature) {
        return signer == "lab" && payload == expected && signature == "fixture-signature";
    }};
}

TEST_CASE("Stack depth is independent of file order and a buried interface needs evidence", "[hdi]") {
    auto pcb = stack_board();
    auto m = process(8, HdiBuild::ThreePlusN);
    auto p = profile();
    auto a = audit_pcb_hdi(pcb, p, m);
    REQUIRE(a.interfaces.size() == 2);
    CHECK(a.interfaces[0].kind == HdiInterfaceKind::Stacked);
    CHECK(a.interfaces[0].levels == 2);
    CHECK(a.interfaces[1].levels == 3);
    CHECK(has(a, "stack_coupon_required"));
    p.max_unqualified_stack = 2;
    CHECK(audit_pcb_hdi(pcb, p, m).findings.size() == 1);
    auto core = pcb.vias[0];
    core.start_layer = "In3.Cu";
    core.end_layer = "In4.Cu";
    core.via_type = "blind";
    pcb.vias.push_back(core);
    a = audit_pcb_hdi(pcb, p, m);
    REQUIRE(a.interfaces.size() == 3);
    CHECK(a.interfaces.back().kind == HdiInterfaceKind::OnBuried);
    CHECK(has(a, "buried_coupon_required"));
    auto ledger = coupon(a.binding);
    CHECK(audit_pcb_hdi(pcb, p, m, verified(ledger)).qualified());
    pcb.vias.back().net_name = "other";
    CHECK(has(audit_pcb_hdi(pcb, p, m), "interface_net_mismatch"));
    m.build = HdiBuild::AnyLayer;
    CHECK(has(audit_pcb_hdi(pcb, p, m), "impossible_drill_span"));
    pcb.vias.back().via_type = "micro";
    pcb.vias.back().net_name = "SIG";
    CHECK(audit_pcb_hdi(pcb, p, m).interfaces.back().levels == 4);
}

TEST_CASE("Adjacent stacked columns are not staggered and overlapping drills cannot be waived", "[hdi]") {
    auto pcb = read_kicad_pcb(hdi_board(8, 2));
    auto m = process(8, HdiBuild::TwoPlusN);
    const auto p = profile();
    for (int i : {0, 1}) pcb.vias[i + 2].position_um = pcb.vias[i].position_um;
    auto a = audit_pcb_hdi(pcb, p, m);
    REQUIRE(a.interfaces.size() == 2);
    for (const auto& edge : a.interfaces) CHECK(edge.kind == HdiInterfaceKind::Stacked);
    auto through = pcb.vias[0];
    through.end_layer = "B.Cu";
    through.via_type = "through";
    pcb.vias.push_back(through);
    a = audit_pcb_hdi(pcb, p, m);
    CHECK(has(a, "overlapping_drills"));
    auto ledger = coupon(a.binding);
    CHECK_FALSE(audit_pcb_hdi(pcb, p, m, verified(ledger)).qualified());
    pcb.vias.back().position_um.x += 1500;
    CHECK_FALSE(has(audit_pcb_hdi(pcb, p, m), "overlapping_drills"));
}

TEST_CASE("Coupon JSON preserves signed evidence and rejects ambiguous records", "[hdi]") {
    auto m = process(8, HdiBuild::ThreePlusN);
    auto ledger = coupon(audit_pcb_hdi(stack_board(), profile(), m).binding);
    ledger.tests[HdiTest::Hats] = {HdiStatus::Missing, "", 0, 0};
    ledger.tests[HdiTest::OmD] = {HdiStatus::Expired, "old", 50, 2};
    auto json = ledger.json();
    auto copy = HdiCouponLedger::from_json(json);
    CHECK(copy.json() == json);
    CHECK(copy.signing_payload() == ledger.signing_payload());
    CHECK_THROWS_AS(HdiCouponLedger::from_json(json + "x"), std::invalid_argument);
    CHECK_THROWS_AS(HdiCouponLedger::from_json(json.insert(1, "\"class\":2,")), std::invalid_argument);
    json = ledger.json();
    json.replace(json.find("HATS"), 4, "unknown");
    CHECK_THROWS_AS(HdiCouponLedger::from_json(json), std::invalid_argument);
    auto malformed = ledger;
    malformed.binding.product_class = 1;
    CHECK_THROWS_AS(HdiCouponLedger::from_json(malformed.json()), std::invalid_argument);
    malformed.binding.stackup_sha256[0] = 'g';
    CHECK_THROWS_AS(HdiCouponLedger::from_json(malformed.json()), std::invalid_argument);
    ledger.tests[HdiTest::Ist].cycles = -1;
    CHECK_THROWS_AS(HdiCouponLedger::from_json(ledger.json()), std::invalid_argument);
}

TEST_CASE("Class 3 signoff binds the fabricator, revision, build, geometry and process", "[hdi]") {
    auto pcb = stack_board();
    auto m = process(8, HdiBuild::ThreePlusN);
    auto p = profile();
    auto ledger = coupon(audit_pcb_hdi(pcb, p, m).binding);
    auto q = verified(ledger);
    auto audit = [&] { return audit_pcb_hdi(pcb, p, m, q); };
    REQUIRE(audit().qualified());
    SECTION("revision") { p.revision = HdiRevision::Ipc6012E; }
    SECTION("fabricator") { p.fabricator = "supplier-B"; }
    SECTION("policy") { p.min_stagger_um += 1; }
    SECTION("geometry") { pcb.vias.front().size_um += 1; }
    SECTION("glass") { m.plies.front().glass_style = m.plies.back().glass_style = "2116"; }
    SECTION("mask") { pcb.stackup.solder_masks.emplace_back().thickness_um = 10; }
    SECTION("process") { m.standard.wrap_um = 6; }
    SECTION("missing laser suitability") { m.plies[0].laser_compatible.reset(); }
    SECTION("invalid signature") { ledger.signature = "different"; }
    SECTION("changed evidence") { ledger.tests[HdiTest::Ist].cycles += 1; }
    SECTION("no verifier") { q.verify = {}; }
    SECTION("unsigned") { ledger.signature.clear(); }
    CHECK(audit().evidence == HdiStatus::Missing);
    CHECK(has(audit(), "stack_coupon_required"));
}

TEST_CASE("Reflow, thermal and microsection reports must all be current and signed", "[hdi]") {
    const auto pcb = stack_board();
    const auto m = process(8, HdiBuild::ThreePlusN);
    for (auto revision : {HdiRevision::Ipc6012E, HdiRevision::Ipc6012F}) {
        auto p = profile();
        p.revision = revision;
        auto ledger = coupon(audit_pcb_hdi(pcb, p, m).binding);
        auto status = [&] { return audit_pcb_hdi(pcb, p, m, verified(ledger)).evidence; };
        auto& stress = ledger.tests[HdiTest::Ist];
        stress.cycles = 99;
        CHECK(status() == HdiStatus::Missing);
        stress.status = HdiStatus::Missing;
        ledger.tests[HdiTest::Hats] = {HdiStatus::Pass, "HATS-2", 101, 10};
        CHECK(status() == HdiStatus::Pass);
        ledger.tests[HdiTest::Hats].expires_day = 9;
        CHECK(status() == HdiStatus::Expired);
        ledger.tests[HdiTest::OmD] = {HdiStatus::Fail, "OM-D-3", 100, 10};
        CHECK(status() == HdiStatus::Fail);
        ledger.tests.erase(HdiTest::Hats);
        ledger.tests[HdiTest::OmD].status = HdiStatus::Pass;
        CHECK(status() == HdiStatus::Pass);
        ledger.tests[HdiTest::Reflow].cycles = 5;
        CHECK(status() == HdiStatus::Missing);
        ledger.tests[HdiTest::Reflow].cycles = 6;
        ledger.tests[HdiTest::Microsection].report.clear();
        CHECK(status() == HdiStatus::Missing);
        ledger.tests.erase(HdiTest::Microsection);
        CHECK(status() == HdiStatus::Missing);
    }
}
}  // namespace
