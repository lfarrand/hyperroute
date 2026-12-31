// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <sstream>

namespace {
using namespace kr;
using ai_autofix_studio::AutoFix;
using ai_provenance::ReviewLedger;

std::string replace(std::string input, const std::string& from, const std::string& to) {
    return input.replace(input.find(from), from.size(), to);
}

// Generated native board. The dense case routes 28 additional banks of
// 40 test points each. The pair has a real filled reference and package skew.
std::string routed(bool dense) {
    std::ostringstream s;
    s << R"((kicad_pcb (version 20260206)(general (thickness 1.55))
(layers (0 "F.Cu" signal))";
    for (int i = 1; i <= 8; ++i) s << "(" << 2*i+2 << " \"In" << i << ".Cu\" power)";
    s << R"((2 "B.Cu" signal)(25 "Edge.Cuts" user))
(setup (stackup (layer "F.Cu" (type "copper")(thickness 0.035)))";
    for (int i = 1; i <= 9; ++i) {
        s << "(layer \"dielectric " << i << "\" (type \"core\")(thickness 0.12)(epsilon_r 4.2))";
        if (i < 9) s << "(layer \"In" << i << ".Cu\" (type \"copper\")(thickness 0.035))";
    }
    s << R"((layer "B.Cu"(type "copper")(thickness 0.035))))
(gr_rect (start 0 0)(end 50 65)(layer "Edge.Cuts"))
(zone (net "GND")(layer "In1.Cu")
(polygon (pts (xy 1 1)(xy 49 1)(xy 49 64)(xy 1 64)))
(filled_polygon (layer "In1.Cu")(pts (xy 1 1)(xy 49 1)(xy 49 64)(xy 1 64))))
(footprint "IC"(layer "F.Cu")(at 5 5)(property "Reference" "U1")
(pad "1" smd rect(at 0 0)(size 0.3 0.2)(layers "F.Cu")(net "TX_P")(die_delay 2))
(pad "2" smd rect(at 0 0.4)(size 0.3 0.2)(layers "F.Cu")(net "TX_N")(die_delay 1)))
(footprint "IC"(layer "F.Cu")(at 35 5)(property "Reference" "U2")
(pad "1" smd rect(at 0 0)(size 0.3 0.2)(layers "F.Cu")(net "TX_P"))
(pad "2" smd rect(at 0 0.4)(size 0.3 0.2)(layers "F.Cu")(net "TX_N")))
(segment (start 5 5)(end 35 5)(width 0.2)(layer "F.Cu")(net "TX_P"))
(segment (start 5 5.4)(end 35 5.4)(width 0.2)(layer "F.Cu")(net "TX_N"))
(segment (start 6 8)(end 34 8)(width 0.15)(layer "F.Cu")(net "CLK"))
(via (at 41 7)(size 0.5)(drill 0.2)(layers "F.Cu" "B.Cu")(net "GND"))
(footprint "Cap"(layer "F.Cu")(at 38 9)(property "Reference" "C1")
(fp_rect (start -0.5 -0.5)(end 0.5 0.5)(layer "F.CrtYd")(width 0.05))
(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "F.Cu")(net "VDD")))
(footprint "Cap"(layer "F.Cu")(at 42 9)(property "Reference" "C2")
(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "F.Cu")(net "VDD")))
(footprint "Load"(layer "F.Cu")(at 18 10)(property "Reference" "U3")
(pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net "LOAD")))
)";
    if (dense) s << R"((segment(start 38 9)(end 42 9)(width 0.2)(layer "F.Cu")(net "VDD")))";
    for (int row = 0; dense && row < 28; ++row) {
        const double y = 13 + 1.8 * row;
        for (int pin = 0; pin < 40; ++pin) {
            s << "(footprint \"TP\"(layer \"F.Cu\")(at " << 4+pin << ' ' << y
              << ")(property \"Reference\" \"TP" << row*40+pin << "\")"
              << "(pad \"1\" smd circle(at 0 0)(size 0.35 0.35)(layers \"F.Cu\")(net \"D" << row << "\")))\n";
        }
        s << "(segment(start 4 " << y << ")(end 43 " << y
          << ")(width 0.15)(layer \"F.Cu\")(net \"D" << row << "\"))\n";
    }
    return s.str() + ")";
}

std::string sheet(bool pullup) {
    SchematicProjectSpec spec;
    auto& root = spec.root_sheet;
    if (pullup) {
        auto& resistor = root.symbols.emplace_back();
        resistor.lib_id = "Device:R";
        resistor.reference = "R1";
        resistor.value = "10k";
        resistor.x_mm = resistor.y_mm = 50.8;
        for (double y : {46.99, 54.61}) {
            auto& wire = root.wires.emplace_back();
            wire.x1_mm = 50.8;
            wire.x2_mm = 63.5;
            wire.y1_mm = wire.y2_mm = y;
            auto& label = root.labels.emplace_back();
            label.text = y < 50 ? "VCC" : "RESET";
            label.x_mm = 63.5;
            label.y_mm = y;
        }
    }
    auto bytes = generate_schematic_project(spec).front().content;
    // Leave room between the value text and resistor body.
    return pullup ? replace(bytes, "(at 53.34 52.07", "(at 57.15 52.07") : bytes;
}

GhostProject project() {
    return {R"({"board":{"design_settings":{"rules":{"min_clearance":0.1}}}})", {},
            {{"TX_P", "TX_N", 200, 200, 25, 100, 25, 1.1, .16}}, 2, .45, .12, "out", 0, 4, 2000,
            [](const GhostDesign& d) {
                const bool pullup = d.schematic.find("RESET") != std::string::npos;
                std::string deck = "V1 vdd 0 3\nR1 vdd out 10k\nR2 out 0 10k\n";
                if (pullup) deck += "R3 vdd out 10k\n";
                return GhostModels{d.sha256(), deck + ".op\n.probe out\n", {{"U3", pullup ? .2 : .1}}};
            }};
}

ai_provenance::ReviewTurn turn(const GhostDesign& live) {
    ai_provenance::ReviewTurn t;
    t.runtime.model_pack_id = "offline";
    t.runtime.model_pack_sha256 = input_sha256("model");
    t.runtime.board_sha256 = input_sha256(live.pcb);
    t.prompt_sha256 = input_sha256("apply a scoped edit");
    return t;
}

GhostDesign design(bool dense = false) { return {routed(dense), sheet(false), {}}; }

GhostEdit widen(const GhostDesign& live) {
    return {GhostDomain::Copper, live.sha256(), replace(live.pcb, "(width 0.15)", "(width 0.18)")};
}

bool has(const std::vector<GhostPrimitive>& v, GhostKind kind) {
    return std::ranges::find(v, kind, &GhostPrimitive::kind) != v.end();
}

TEST_CASE("Dense assisted edit needs explicit approval, readback and one exact undo", "[ghost]") {
    auto live = design(true);
    const auto base = live;
    auto p = project();
    ReviewLedger ledger;
    auto edit = widen(live);
    auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    INFO(g.delta().json());
    REQUIRE(g.can_accept());
    CHECK(g.state() == GhostDiffPreview::State::Pending);
    CHECK(g.delta().complete);
    CHECK(g.delta().before.at("unrouted") == 0);
    CHECK(live == base);
    CHECK(has(g.geometry().after, GhostKind::Segment));
    CHECK(g.delta().before.at("4:TX_P/TX_N/package_skew_ps") == 1);
    REQUIRE(g.accept(live, p, "Lee"));
    CHECK(g.state() == GhostDiffPreview::State::Accepted);
    CHECK_FALSE(g.accept(live, p, "Lee"));
    auto reopened = read_kicad_pcb(live.pcb);
    CHECK(reopened.footprints.size() == 1125);
    CHECK(reopened.copper_layer_names().size() == 10);
    CHECK(reopened.segments.at(2).width_um == Catch::Approx(180));
    ReviewLedger offline;
    REQUIRE(ai_provenance::verify_ledger_chain(ledger.jsonl(), ledger.checkpoint(), &offline).valid);
    CHECK(GhostDiffPreview::replay(base, live, p, offline.turn(1).verifier_outcome));
    CHECK_FALSE(GhostDiffPreview::replay(base, live, p, "forged"));
    auto tampered = replace(ledger.jsonl(), "reflection", "Reflection");
    CHECK_FALSE(ai_provenance::verify_ledger_chain(tampered, ledger.checkpoint()).valid);
    live.pcb += " ";
    CHECK_FALSE(g.undo(live, "Lee"));
    live.pcb.pop_back();
    REQUIRE(g.undo(live, "Lee"));
    CHECK(live == base);
    CHECK(g.state() == GhostDiffPreview::State::Undone);
    CHECK(live.sha256() == base.sha256());
    CHECK_FALSE(g.undo(live, "Lee"));
    CHECK(ledger.turn(2).reviewer_decision == ai_provenance::Decision::RolledBack);
}
} // namespace

namespace {
TEST_CASE("Dense copper fails closed on independent routing defects", "[ghost]") {
    auto live = design(true);
    auto edit = widen(live);
    auto p = project();
    std::string expected;
    bool drc = false;
    SECTION("impedance discontinuity") {
        edit.replacement = replace(live.pcb, "(width 0.2)", "(width 0.35)");
        p.paths.front().max_reflection = .12;
        expected = "reflection";
    }
    SECTION("coupled neighbour only") {
        edit.replacement = replace(live.pcb, "(start 6 8)(end 34 8)", "(start 6 5.8)(end 34 5.8)");
        expected = "parallel";
    }
    SECTION("package-adjusted skew on a detour") {
        edit.replacement = replace(live.pcb, "(start 5 5)(end 35 5)",
            "(start 5 5)(end 20 4)(width 0.2)(layer \"F.Cu\")(net \"TX_P\"))"
            "(segment(start 20 4)(end 35 5)");
        expected = "skew_ps";
    }
    SECTION("disconnected leg") {
        edit.replacement = replace(live.pcb, "(end 35 5)", "(end 34 5)");
        expected = "disconnected";
    }
    SECTION("pad collision from a component move") {
        edit = {GhostDomain::Placement, live.sha256(), replace(live.pcb, "(at 38 9)", "(at 18 10)")};
        drc = true;
    }
    SECTION("clearance violation") {
        edit.replacement = replace(live.pcb, "(at 41 7)", "(at 38 9)");
        drc = true;
    }
    SECTION("short") {
        edit.replacement = replace(live.pcb, "(end 34 8)", "(end 34 4)");
        drc = true;
    }
    ReviewLedger ledger;
    auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    const auto& d = g.delta();
    INFO(d.json());
    CHECK(d.drc_before == 0);
    CHECK(d.hs_checks_before == 0);
    if (drc) {
        CHECK(d.drc_after > 0);
    } else {
        CHECK(d.drc_after == 0);
        CHECK(d.hs_checks_after > 0);
        CHECK(std::ranges::any_of(d.faults_after, [&](const auto& f) { return f.find(expected) != f.npos; }));
    }
    REQUIRE_FALSE(g.can_accept());
    CHECK_FALSE(g.refusal().empty());
    CHECK_FALSE(g.accept(live, p, "Lee"));
    CHECK(g.reject(live, "Lee"));
    CHECK(live == design(true));
}

TEST_CASE("Verified canvas geometry and exact deltas cover each document", "[ghost]") {
    auto live = design();
    auto edit = widen(live);
    std::vector<GhostKind> expected;
    SECTION("decoupling placement") {
        edit = {GhostDomain::Placement, live.sha256(), replace(live.pcb, "(at 38 9)", "(at 39 10)")};
        expected = {GhostKind::Component, GhostKind::Courtyard, GhostKind::Ratline};
    }
    SECTION("via and trace") {
        edit.replacement = replace(edit.replacement, "(at 41 7)", "(at 42 7)");
        expected = {GhostKind::Via, GhostKind::Segment};
    }
    SECTION("schematic pull-up") {
        edit = {GhostDomain::Schematic, live.sha256(), sheet(true)};
        expected = {GhostKind::Symbol, GhostKind::Wire, GhostKind::Label};
    }
    SECTION("compiled enclosure cutout and parameter") {
        live.enclosure = "box(0,0,0,50,65,2)";
        edit = {GhostDomain::Enclosure, live.sha256(), "box(0,0,0,51,65,2)\nslot(8,8,-1,8,2,4)"};
        expected = {GhostKind::Bounds, GhostKind::Surface};
    }
    const auto original = live;
    ReviewLedger ledger;
    auto p = project();
    auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    INFO(g.delta().json());
    REQUIRE(g.can_accept());
    for (auto kind : expected) {
        if (edit.domain != GhostDomain::Schematic) CHECK(has(g.geometry().before, kind));
        CHECK(has(g.geometry().after, kind));
    }
    const auto& d = g.delta();
    CHECK(d.erc_after == 0);
    CHECK(d.spice_margin_delta == Catch::Approx(edit.domain == GhostDomain::Schematic ? .5 : 0).margin(1e-10));
    CHECK(d.thermal_delta_c == d.after.at("peak_c") - d.before.at("peak_c"));
    if (edit.domain == GhostDomain::Schematic) CHECK(d.thermal_delta_c > 0);
    VerificationScorecard score;
    score.edit = d;
    CHECK(score.json().find(d.json()) != std::string::npos);
    CHECK(ledger.turn(0).verifier_outcome == d.json());
    REQUIRE(live == original);
    REQUIRE(g.accept(live, p, "Lee"));
    REQUIRE(live.sha256() == d.after_sha256);
    CHECK_FALSE(g.reject(live, "Lee"));
    REQUIRE(g.undo(live, "Lee"));
    REQUIRE(live == original);
    auto second = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    CHECK(second.reject(live, "Lee"));
    CHECK_FALSE(second.accept(live, p, "Lee"));
    CHECK(live == original);
}

TEST_CASE("Stale, incomplete, malformed or regressing evidence never authorizes publication", "[ghost]") {
    auto live = design();
    const auto base = live;
    auto p = project();
    auto edit = widen(live);
    bool erc = false;
    SECTION("ERC free wire") {
        auto sch = live.schematic;
        sch.insert(sch.rfind(')'), "(wire(pts(xy 25.4 25.4)(xy 50.8 25.4))(uuid w))");
        edit = {GhostDomain::Schematic, live.sha256(), sch};
        erc = true;
    }
    SECTION("outside board") { edit.replacement = replace(live.pcb, "(at 38 9)", "(at 51 9)"); }
    SECTION("lost reference under the pair") {
        edit.replacement = replace(live.pcb, "(layer \"In1.Cu\")(pts (xy 1 1)(xy 49 1)",
                                   "(layer \"In1.Cu\")(pts (xy 1 6)(xy 49 6)");
        ReviewLedger ledger;
        auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
        INFO(g.delta().json());
        CHECK_FALSE(g.accept(live, p, "Lee"));
        CHECK(g.refusal().find("return-plane") != std::string::npos);
        REQUIRE(g.delta().hs_checks_after > 0);
        CHECK(g.delta().after.at("4:TX_P/TX_N/return_plane") > 0);
        CHECK(live == base);
        return;
    }
    SECTION("missing solver") { p.models = {}; }
    SECTION("path omitted") { p.paths.clear(); }
    SECTION("strict declared skew remains in force") {
        DiffPairIntent pair;
        pair.name = "channel";
        pair.net_p = "TX_P";
        pair.net_n = "TX_N";
        pair.budgets.skew_limit_ps = .5;
        pair.budgets.diff_impedance_ohm = 100;
        pair.budgets.diff_impedance_tolerance_ohm = 10;
        const auto prop = encode_pair_intent_property(pair);
        live.pcb.insert(live.pcb.rfind(')'), "(property " + quote_kicad_string(prop.key) + " " +
                                             quote_kicad_string(prop.value) + ")");
        ReviewLedger ledger;
        auto g = AutoFix::preview_edit(live, widen(live), p, turn(live), ledger);
        INFO(g.delta().json());
        CHECK(g.delta().hs_checks_before > 0);
        CHECK_FALSE(g.can_accept());
        return;
    }
    SECTION("custom rule unreadable") { p.custom_rules = "(version 1)(rule"; }
    SECTION("missing voltage probe") { p.probe = "missing"; }
    SECTION("stale model") { p.models = [](const auto&) { return GhostModels{}; }; }
    SECTION("stale proposal") { edit.base_sha256 = input_sha256("other"); }
    SECTION("stale model after preview") {
        ReviewLedger ledger;
        auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
        REQUIRE(g.can_accept());
        p.models = {};
        CHECK_FALSE(g.accept(live, p, "Lee"));
        CHECK(live == base);
        return;
    }
    SECTION("hidden stackup change") { edit.replacement = replace(edit.replacement, "epsilon_r 4.2", "epsilon_r 4.1"); }
    SECTION("empty geometry") { edit.replacement = live.pcb; }
    SECTION("bad enclosure") { edit = {GhostDomain::Enclosure, live.sha256(), "bad_script"}; }
    ReviewLedger ledger;
    auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    INFO(g.delta().json());
    if (erc) CHECK(g.delta().erc_after > g.delta().erc_before);
    CHECK_FALSE(g.can_accept());
    CHECK_FALSE(g.accept(live, p, "Lee"));
    CHECK(g.reject(live, "Lee"));
    CHECK(live == base);
}

TEST_CASE("Approval binds exact project, live bytes and reviewer", "[ghost]") {
    auto live = design();
    auto p = project();
    auto edit = widen(live);
    ReviewLedger ledger;
    auto g = AutoFix::preview_edit(live, edit, p, turn(live), ledger);
    REQUIRE(g.can_accept());
    std::string name = "Lee";
    SECTION("external change") { live.schematic += " "; }
    SECTION("rules changed") { p.parallel_gap_mm = .3; }
    SECTION("no reviewer") { name.clear(); }
    auto previous = live;
    CHECK_FALSE(g.accept(live, p, name));
    CHECK_FALSE(g.refusal().empty());
    CHECK(live == previous);
    CHECK(ledger.checkpoint().entry_count == 1);
}

TEST_CASE("Native copilot cards cannot publish on a stub pass", "[ghost]") {
    using namespace ai_copilot;
    auto live = design();
    auto snapshot = std::make_shared<BoardSnapshot>();
    snapshot->native_design = std::make_shared<GhostDesign>(live);
    snapshot->board_sha256 = input_sha256(live.pcb);
    snapshot->nets["CLK"] = {};
    snapshot->variant_id = "production";
    Editor editor;
    editor.require_verifier_pass = false;
    editor.commit = [](auto&, auto&) { FAIL("Legacy commit reached"); return false; };
    editor.prepare = [](const auto& b, const auto&) {
        auto next = std::make_shared<BoardSnapshot>(*b);
        auto d = std::make_shared<GhostDesign>(*b->native_design);
        d->pcb = widen(*d).replacement;
        next->native_design = d;
        next->board_sha256 = input_sha256(d->pcb);
        return next;
    };
    Controller c(snapshot, editor);
    const auto id = c.begin_turn({}, "widen");
    REQUIRE(c.finish_turn(id, "{\"card_id\":\"A\",\"board_sha256\":\"" + snapshot->board_sha256 +
        R"(","summary":"Widen","operations":[{"op":"set_net_width","target":"CLK","value_mm":0.18}]})"));
    CHECK_FALSE(c.verify_patch("A", [](auto&, auto&) { return true; }));
    CHECK(c.apply_patch("A") == PatchResult::Unverified);
    CHECK_FALSE(c.prepare_ghost("missing"));
    auto edit = c.prepare_ghost("A");
    REQUIRE(edit);
    ReviewLedger ledger;
    auto g = AutoFix::preview_edit(live, *edit, project(), turn(live), ledger);
    REQUIRE(g.accept(live, project(), "Lee"));
    CHECK(live.pcb == edit->replacement);
    editor.prepare = [](const auto&, const auto&) { return ai_copilot::Board{}; };
    Controller failed(snapshot, editor);
    REQUIRE(failed.finish_turn(failed.begin_turn({}, "widen"),
        "{\"card_id\":\"A\",\"board_sha256\":\"" + snapshot->board_sha256 +
        R"(","summary":"Widen","operations":[{"op":"set_net_width","target":"CLK","value_mm":0.18}]})"));
    CHECK_FALSE(failed.prepare_ghost("A"));
}

TEST_CASE("Omitted disciplines and unknown edits cannot publish", "[ghost]") {
    using namespace kr::ai_autofix_studio;
    Request r;
    r.board_sha256 = input_sha256("initial");
    r.target.finding_id = "repair";
    r.target.discipline = Discipline::DFM;
    r.scope.insert("trace");
    r.active.erase(Discipline::SI);
    Callbacks cb;
    cb.propose = [&](const auto&, const auto*) { return Patch{r.board_sha256, "move", r.scope}; };
    cb.apply = [&](const auto&) { return Preview{r.board_sha256, input_sha256("trial"), r.scope}; };
    cb.verify = [&](const auto& digest, Discipline d) {
        Verification v{digest, {}, true};
        if (digest == r.board_sha256 && d == Discipline::DFM) v.findings.push_back(r.target);
        return v;
    };
    cb.rollback = [](const auto& sha) { return sha; };
    cb.exchange = [](const auto&, const auto&) { FAIL("Incomplete checks reached exchange"); return true; };
    AutoFix review(r, cb);
    CHECK_FALSE(review.approve_and_commit(r.board_sha256));
    CHECK(review.audit().status == Status::VerificationFailed);
    CHECK_THROWS_AS(AiRemediationLoop::stage_ghost({}, {static_cast<GhostDomain>(99), {}, {}}),
                    std::invalid_argument);
}

TEST_CASE("Ghost palette keeps distinct translucent states on both themes", "[ghost]") {
    for (bool dark : {false, true}) {
        auto palette = ghost_palette(dark);
        CHECK(palette.before != palette.after);
        for (auto color : {palette.before, palette.after, palette.blocked}) {
            CHECK(color[3] > 175);
            CHECK(color[3] < 255);
            const double luma = .2126*color[0] + .7152*color[1] + .0722*color[2];
            CHECK((dark ? luma : 255-luma) > 135);
        }
    }
}
} // namespace
