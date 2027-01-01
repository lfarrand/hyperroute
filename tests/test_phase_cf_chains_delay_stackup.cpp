// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/constraint_workbook.hpp"
#include "kr/native_board_model.hpp"
#include "route_checks.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/native_plan.hpp"
#include "kr/gui_document.hpp"
#include "kr/pair_part_drag.hpp"
#include "kr/protocol_compliance.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

NativeChainFiles two_hops() {
    return {R"((kicad_sch (version 20260722) (net_chain "path"
        (from "U1" "1") (to "U2" "1") (net_class "Bus") (nets "C" "A" "B"))))",
        R"((kicad_pcb (version 20260624)
        (footprint "IC" (property "Reference" "U1") (pad "1" (net "A")))
        (footprint "IC" (property "Reference" "U2") (pad "1" (net "C")))
        (footprint "R" (property "Reference" "R1") (pad "1" (net "B")) (pad "2" (net "A")))
        (footprint "C" (property "Reference" "C1") (pad "1" (net "B")) (pad "2" (net "C")))
        (net_chains (net_chain (name "path") (members (net "B") (net "A") (net "C"))))))",
        {}, R"({"net_settings":{"net_chain_netclasses":{"path":"Bus"},"net_chain_classes":{"path":{}}},
                "tuning_profiles":{}})"};
}

void change(std::string& s, std::string_view old, std::string_view replacement) {
    auto pos = s.find(old);
    REQUIRE(pos != s.npos);
    s.replace(pos, old.size(), replacement);
}

TEST_CASE("CF named chains traverse unordered native members and preserve explicit evidence", "[phase_cf]") {
    const auto files = two_hops();
    CHECK_THROWS_AS(read_kicad_pcb(files.board), ParseError);
    auto in = read_native_chains(files);
    INFO(in.error);
    REQUIRE(in.ok());
    REQUIRE(in.paths.xsignals.size() == 1);
    auto& x = in.paths.xsignals.front();
    CHECK(x.ordered_nets == std::vector<std::string>{"A", "B", "C"});
    REQUIRE(x.series_components.size() == 2);
    CHECK(x.series_components[0].in_pin == "2");
    CHECK(x.series_components[1].kind == "capacitor");
    x.start_package_delay_ps = 0;
    x.end_package_delay_ps = 2;
    x.require_declared_delays = true;
    x.series_components[0].propagation_delay_ps = 1.123456789123;
    x.series_components[1].propagation_delay_ps = 0;
    x.budget.max_delay_ps = 150;
    x.group_name = "lanes";
    x.diff_pair_name = "bus";
    x.polarity = XSignalPolarity::Negative;
    x.mate_xsignal = "mate";
    auto& group = in.paths.groups.emplace_back();
    group.name = x.group_name;
    group.xsignal_names = {x.name};
    group.target_delay_ps = 145;
    group.tolerance_ps = 5;
    auto written = write_native_chains(files, in.paths);
    INFO(written.error);
    REQUIRE(written.ok());
    CHECK(written.losses.size() >= 11);
    auto reload = read_native_chains(written.files);
    REQUIRE(reload.paths == in.paths);
    auto twice = write_native_chains(reload.files, reload.paths);
    REQUIRE(twice.ok());
    CHECK(twice.files.board == written.files.board);
    CHECK(twice.files.schematic == written.files.schematic);
    CHECK(twice.files.sidecar == written.files.sidecar);
    auto down = write_native_chains(written.files, in.paths, 10);
    CHECK_FALSE(down.ok());
    CHECK(down.files.sidecar == written.files.sidecar);
    CHECK(down.files.board == written.files.board);
    CHECK_FALSE(down.losses.empty());
    auto stale = written.files;
    change(stale.sidecar, "U1-1", "U1-2");
    CHECK_FALSE(read_native_chains(stale).ok());
    stale.sidecar = "{";
    CHECK_FALSE(read_native_chains(stale).ok());
    x.ordered_nets.clear();
    CHECK(write_native_chains(files, in.paths).paths == reload.paths);
    x.series_components.pop_back();
    CHECK_FALSE(write_native_chains(files, in.paths).ok());
}

TEST_CASE("CF rejects ambiguous connectivity and preserves unsupported records", "[phase_cf]") {
    auto f = two_hops();
    SECTION("unsupported field") {
        change(f.schematic, "(nets", "(constraint 7) (nets");
        const auto in = read_native_chains(f);
        REQUIRE(in.ok());
        CHECK(in.losses.back().find("(constraint 7)") != std::string::npos);
        auto out = write_native_chains(f, in.paths);
        CHECK_FALSE(out.ok());
        CHECK(out.files.schematic == f.schematic);
        return;
    }
    SECTION("branch") { change(f.board, "(net_chains", R"((footprint "X" (property "Reference" "J1")
        (pad "3" (net "B"))) (net_chains)"); }
    SECTION("duplicate") { change(f.board, "(net_chains", R"((net_chains (net_chain (name "path") (members)))"); }
    SECTION("wrong version") { change(f.board, "20260624", "20260206"); }
    SECTION("endpoint") { change(f.schematic, "U2", "MISSING"); }
    SECTION("board disagrees") { change(f.schematic, R"("C")", R"("D")"); }
    SECTION("class disagrees") { change(f.project, "Bus", "Other"); }
    SECTION("unknown passive") { change(f.board, "R1", "U3"); }
    SECTION("duplicate reference") { change(f.board, "C1", "R1"); }
    SECTION("duplicate pin") { change(f.board, R"("2" (net "A"))", R"("1" (net "A"))"); }
    SECTION("wrong exit") { change(f.board, R"("1" (net "B"))", R"("1" (net "D"))"); }
    const auto failed = read_native_chains(f);
    CHECK_FALSE(failed.ok());
    CHECK(failed.paths.empty());
    CHECK_FALSE(failed.losses.empty());
}

TEST_CASE("CF a choke exit follows the member nets and never a guessed winding", "[phase_cf]") {
    auto f = two_hops();
    f.project.clear();
    change(f.board, "R1", "FB1");
    change(f.board, "C1", "CMC2");
    change(f.board, R"("CMC2"))", R"("CMC2") (pad "3" (net "D")) (pad "4" (net "E")))");
    auto in = read_native_chains(f);
    INFO(in.error);
    REQUIRE(in.ok());
    auto& x = in.paths.xsignals.front();
    CHECK(x.series_components[0].kind == "ferrite_bead");
    CHECK(x.series_components[1].kind == "common_mode_choke");
    CHECK(x.series_components[1].out_pin == "2");
    std::swap(x.series_components[1].in_pin, x.series_components[1].out_pin);
    CHECK_FALSE(write_native_chains(f, in.paths).ok());
}

std::string board_text() {
    return R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (44 "Edge.Cuts" user))
        (net 1 "DATA_P") (net 2 "DATA_N")
        (footprint "T:IC" (layer "F.Cu") (at 3 4) (property "Reference" "J1")
          (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "DATA_P") (die_length 1))
          (pad "2" smd rect (at 0 0.5) (size 0.2 0.2) (layers "F.Cu") (net 2 "DATA_N") (die_delay 2)))
        (footprint "T:IC" (layer "F.Cu") (at 18 4) (property "Reference" "U1")
          (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "DATA_P") (die_delay 3))
          (pad "2" smd rect (at 0 0.5) (size 0.2 0.2) (layers "F.Cu") (net 2 "DATA_N") (die_delay 3)))
        (gr_rect (start 0 0) (end 22 15) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
        (segment (start 3 4) (end 18 4) (width 0.2) (layer "F.Cu") (net 1))
        (segment (start 3 4.5) (end 18 4.5) (width 0.2) (layer "F.Cu") (net 2))))";
}

XSignalConfig signals() {
    XSignalConfig cfg;
    for (bool pos : {true, false}) {
        auto& x = cfg.xsignals.emplace_back();
        x.name = pos ? "P" : "N";
        x.start_pin = pos ? "J1-1" : "J1-2";
        x.end_pin = pos ? "U1-1" : "U1-2";
        x.polarity = pos ? XSignalPolarity::Positive : XSignalPolarity::Negative;
        x.diff_pair_name = "DATA";
        x.budget.intra_pair_skew_ps = 8;
        x.budget.min_delay_ps = 10;
        x.budget.max_delay_ps = 150;
        x.budget.max_length_mm = 25;
    }
    return cfg;
}

TEST_CASE("CF endpoints preserve zero and report signed slack across a package-only edit", "[phase_cf]") {
    auto pcb = read_kicad_pcb(board_text());
    auto cfg = signals();
    auto& pos = cfg.xsignals.front();
    const auto audit = [&] { return audit_xsignals(pcb, cfg.xsignals); };
    auto initial = audit();
    REQUIRE(initial.status == "pass");
    const auto& p = initial.xsignals.back();
    CHECK_FALSE(p.delays_declared);
    CHECK(p.start_package.source == "estimated_from_length");
    CHECK(p.start_package_delay_ps == Approx(1000 / 149.896229));
    CHECK(*p.delay_margin_ps == Approx(8 - std::abs(p.start_package_delay_ps - 2)));
    pos.require_declared_delays = true;
    CHECK(audit().status == "unassessed");
    CHECK_FALSE(tune_xsignals(pcb, cfg).ok);
    auto& pad = pcb.footprints[0].pads[0];
    pad.package_delay_ps = 0;
    CHECK(audit().xsignals.back().delays_declared);
    CHECK(audit().xsignals.back().start_package_delay_ps == 0);
    pad.package_delay_ps = 25;
    CHECK(audit().status == "fail");
    CHECK(*audit().xsignals.back().delay_margin_ps == Approx(-15));
    pos.start_package_delay_ps = 0;
    CHECK(audit().status == "pass");
    CHECK(audit().xsignals.back().start_package.source == "override");
    auto duplicate = pos;
    duplicate.name = "branch";
    duplicate.polarity = XSignalPolarity::SingleEnded;
    duplicate.start_package_delay_ps = 7;
    cfg.xsignals.push_back(duplicate);
    const auto conflict = audit();
    CHECK(conflict.status == "unassessed");
    CHECK(conflict.xsignals[1].status == "unassessed");
    CHECK(conflict.xsignals[2].status == "unassessed");
    CHECK(resolve_endpoint_delay(pad, -1).source == "invalid");
    CHECK_FALSE(resolve_endpoint_delay(KiCadPad{}).ps);
}

TEST_CASE("CF one-sided channel overrides retain the other leg's evidence", "[phase_cf]") {
    auto pcb = read_kicad_pcb(board_text());
    DiffChannelSpec spec;
    spec.name = "DATA";
    spec.skew_budget_ps = 4;
    spec.legs.push_back({"leg", "DATA_P", "DATA_N", "J1-1", "U1-1", "J1-2", "U1-2", {}, {}});
    spec.mux_states.push_back({"default", {"leg"}, {}});
    auto report = inspect_diff_channel(pcb, spec);
    REQUIRE(report.states.size() == 1);
    CHECK_FALSE(report.states[0].declared_delays());
    CHECK(report.states[0].source_p.source == "estimated_from_length");
    spec.source_package_delay_p_ps = 0;
    report = inspect_diff_channel(pcb, spec);
    const auto& state = report.states.front();
    CHECK(state.declared_delays());
    CHECK(state.source_p.ps == 0);
    CHECK(state.source_n.ps == 2);
    CHECK(state.source_p.source == "override");
}

TEST_CASE("CF series delays and live pad values survive tune, reload and a later pin-table edit", "[phase_cf]") {
    auto text = board_text();
    change(text, "(net 1 \"DATA_P\")", "(net 3 \"TAIL_P\") (net 1 \"DATA_P\")");
    change(text, "(net 1 \"DATA_P\") (die_delay 3)", "(net 3 \"TAIL_P\") (die_delay 3)");
    change(text, "(segment (start 3 4) (end 18 4)", R"(
      (footprint "T:R" (layer "F.Cu") (at 10 4) (property "Reference" "R1")
       (pad "1" smd rect (at -1 0) (size 0.25 0.25) (layers "F.Cu") (net 1 "DATA_P"))
       (pad "2" smd rect (at 1 0) (size 0.25 0.25) (layers "F.Cu") (net 3 "TAIL_P")))
      (segment (start 11 4) (end 18 4) (width 0.2) (layer "F.Cu") (net 3))
      (segment (start 3 4) (end 9 4))");
    auto board = read_kicad_pcb(text);
    auto cfg = signals();
    cfg.xsignals.resize(1);
    auto& x = cfg.xsignals.front();
    x.polarity = XSignalPolarity::SingleEnded;
    x.diff_pair_name.clear();
    x.ordered_nets = {"DATA_P", "TAIL_P"};
    x.require_declared_delays = true;
    x.start_package_delay_ps = 0;
    x.series_components.push_back({"R1", "resistor", "1", "2", {}});
    const auto missing = audit_xsignals(board, cfg.xsignals);
    CHECK(missing.status == "unassessed");
    CHECK_FALSE(protocol_path(x, missing.xsignals[0]).pcb_ps);
    CHECK(format_xsignal_audit_json(missing).find("\"propagation_delay_ps\": null") != std::string::npos);
    x.series_components[0].propagation_delay_ps = -1;
    const auto invalid = audit_xsignals(board, cfg.xsignals);
    CHECK_FALSE(invalid.xsignals[0].delays_declared);
    CHECK_FALSE(protocol_path(x, invalid.xsignals[0]).pcb_ps);
    x.series_components[0].propagation_delay_ps = 0;
    const auto zero = audit_xsignals(board, cfg.xsignals);
    CHECK(zero.status == "pass");
    CHECK(zero.xsignals[0].delays_declared);
    CHECK(format_xsignal_audit_json(zero).find("declared_passive") != std::string::npos);
    CHECK(render_xsignal_audit_html(zero).find("R1 (declared_passive) 0 ps") != std::string::npos);
    x.series_components[0].propagation_delay_ps = 8;
    const auto m = audit_xsignals(board, cfg.xsignals).xsignals.front();
    CHECK(m.total_delay_ps == Approx(m.copper_delay_ps + 11));
    const auto declared = protocol_path(x, m);
    CHECK(declared.pcb_ps == m.copper_delay_ps + 8);
    CHECK(declared.package_ps == 3);
    auto stale = x;
    stale.series_components[0].propagation_delay_ps = 6;
    CHECK_FALSE(protocol_path(stale, m).pcb_ps);
    stale.series_components.push_back(x.series_components.front());
    CHECK(audit_xsignals(board, {stale}).status == "unassessed");
    LengthMatchOptions opts;
    opts.xsignal_config = cfg;
    opts.persist_xsignal_properties = true;
    auto result = match_board_lengths(board, nullptr, opts);
    REQUIRE(result.ok);
    REQUIRE_FALSE(result.groups.empty());
    CHECK(result.groups[0].members[0].chain.series_delay_ps == 8);
    const auto json = format_length_match_report_json(result);
    CHECK(json.find("declared_passive") != std::string::npos);
    CHECK(json.find("\"start_package_delay_ps\": 0") != std::string::npos);
    CHECK(json.find("\"end_package_delay_ps\": 3") != std::string::npos);
    auto saved = result.tuned_pcb_text;
    auto reopened = read_kicad_pcb(saved);
    CHECK(read_xsignals_from_pcb(reopened) == cfg.xsignals);
    CHECK(audit_xsignals(reopened, {}).xsignals[0].total_delay_ps == Approx(m.total_delay_ps));
    change(saved, "(die_delay 3)", "(die_delay 170)");
    CHECK(audit_xsignals(read_kicad_pcb(saved), {}).status == "fail");
    x.ordered_nets = {"TAIL_P", "DATA_P"};
    CHECK(audit_xsignals(board, cfg.xsignals).status == "unassessed");
}

TEST_CASE("CF RC1 schematic resave keeps board membership and direction in the property", "[phase_cf]") {
    auto files = two_hops();
    auto in = read_native_chains(files);
    auto out = write_native_chains(files, in.paths);
    REQUIRE(out.ok());
    out.files.sidecar.clear();
    out.files.schematic = "(kicad_sch (version 20261130))";
    change(out.files.board, "20260624", "20261031");
    auto recovered = read_native_chains(out.files);
    INFO(recovered.error);
    REQUIRE(recovered.ok());
    CHECK(recovered.paths == in.paths);
    CHECK_FALSE(recovered.losses.empty());
    auto again = write_native_chains(out.files, recovered.paths);
    REQUIRE(again.ok());
    CHECK(again.files.schematic == out.files.schematic);
    CHECK(again.files.board == out.files.board);
    change(out.files.board, "hyperroute.xsignal_config", "removed");
    CHECK_FALSE(read_native_chains(out.files).ok());
}

Board drag_board() {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {22000, 0}, {22000, 15000}, {0, 15000}}};
    b.vias.push_back({"Through", 600, 300, 0, 1});
    for (int i = 0; i < 2; ++i) {
        auto& n = b.nets.emplace_back();
        n.name = i ? "DATA_N" : "DATA_P";
        n.width = 200;
        n.clearance = 100;
        n.pads = {i * 2, i * 2 + 1};
        Vec2 a{3000, 4000.0 + 500 * i}, z{18000, a.y};
        b.pads.push_back({"J1", std::to_string(i + 1), i, a, {{0, Shape::circle(a, 100)}}});
        b.pads.push_back({"U1", std::to_string(i + 1), i, z, {{0, Shape::circle(z, 100)}}});
        b.fixed_wires.push_back({i, 0, 200, {a, z}});
    }
    return b;
}

TEST_CASE("CF drag rechecks live pins on finish and recomputes skew on undo", "[phase_cf]") {
    auto b = drag_board();
    auto timing = std::make_shared<DragTiming>();
    timing->pin_table = read_kicad_pcb(board_text());
    timing->paths = signals();
    PairPartRules rules;
    rules.pairs.push_back({{0, 0}, {1, 0}, 150, 10, 180, {6, 8}});
    rules.timing = timing;
    PairPartDrag drag(b, "J1", rules);
    REQUIRE(drag.preview({500, 0}));
    auto original_time = drag.timing().xsignals.back().total_delay_ps;
    timing->pin_table.footprints[0].pads[0].package_delay_ps = 0;
    CHECK_FALSE(drag.finish());
    REQUIRE(drag.preview({500, 0}));
    CHECK(drag.timing().xsignals.back().total_delay_ps < original_time);
    REQUIRE(drag.finish());
    auto moved = drag.timing().xsignals.back().total_delay_ps;
    REQUIRE(drag.undo());
    CHECK(drag.timing().xsignals.back().total_delay_ps > moved);
    CHECK(b.pads[0].pos.x == 3000);
    PairPartDrag pair(b, DragSegment{0, 0}, rules);
    REQUIRE(pair.preview({0, 250}));
    timing->pin_table.footprints[0].pads[0].package_delay_ps = 80;
    CHECK_FALSE(pair.preview({0, 300}));
    CHECK_FALSE(pair.finish());
    pair.cancel();
    CHECK(pair.timing().status == "fail");
    timing->pin_table.footprints[0].pads[0].package_delay_ps = 0;
    b.fixed_vias.push_back({0, 0, {8000, 4000}});
    b.fixed_vias.push_back({0, 0, {13000, 4000}});
    b.fixed_wires[0].pts.back().x = 8000;
    b.fixed_wires.push_back({0, 1, 200, {{8000, 4000}, {13000, 4000}}});
    b.fixed_wires.push_back({0, 0, 200, {{13000, 4000}, {18000, 4000}}});
    timing->paths.xsignals[0].budget.intra_pair_skew_ps = 50;
    timing->paths.xsignals[1].budget.intra_pair_skew_ps = 50;
    PairPartDrag strict(b, "J1", rules);
    CHECK_FALSE(strict.preview({}));
    CHECK(strict.timing().status == "fail");
    CHECK(strict.timing().diff_pairs.front().status == "fail");
    rules.pairs.front().max_skew_ps = 50;
    PairPartDrag vias(b, "J1", rules);
    REQUIRE(vias.preview({}));
    CHECK(vias.timing().xsignals.back().vias.size() == 2);
    CHECK(vias.timing().xsignals.back().via_barrel_delay_ps > 0);
    CHECK(vias.timing().diff_pairs.front().abs_delay_skew_ps > 10);
    timing->pin_table.footprints.clear();
    CHECK_FALSE(vias.preview({}));
}

RoutingProfile profile_for(bool inner) {
    RoutingProfile p;
    p.name = "bus";
    p.net_class = "Bus";
    p.region = "main";
    p.layer = inner ? "In1.Cu" : "F.Cu";
    p.geometry = inner ? LineGeometry::Stripline : LineGeometry::Microstrip;
    p.frequency_hz = 2e9;
    p.stack.library.materials["core"] = {2116, 55, 4.05, 0.016, 1e9};
    auto& region = p.stack.regions["main"];
    const int count = inner ? 4 : 2;
    for (int i = 0; i < count; ++i) {
        auto& f = region.foils.emplace_back();
        f.layer = i == 0 ? "F.Cu" : i + 1 == count ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        f.reference_plane = f.layer != p.layer;
        f.thickness_um = 18;
        f.weight_oz_ft2 = 0.5;
        f.top = FoilRoughness::cannonball(0.2);
        if (i + 1 < count) f.below.push_back({"core", PlyKind::Core, 200});
    }
    p.grid_um = 10;
    p.min_width_um = p.min_gap_um = 100;
    p.max_width_um = p.max_gap_um = 400;
    p.weave_bound_ps_per_mm = 0.02;
    p.tolerance_ohm = 1;
    ImpedanceSynthesizer solver(p.stack);
    StackupTrace q{p.region, p.layer, p.geometry, p.frequency_hz, 202};
    p.z0_ohm = solver.solve(q).impedance_ohm;
    q.width_um = 200;
    q.differential = true;
    q.spacing_um = 301;
    p.zdiff_ohm = solver.solve(q).impedance_ohm;
    return p;
}

KiCadDesignRules bus_rules() {
    KiCadDesignRules r;
    r.board_rules.min_clearance_um = 80;
    r.board_rules.min_track_width_um = 80;
    auto& nc = r.net_classes.emplace_back();
    nc.name = "Bus";
    nc.track_width_um = 150;
    nc.clearance_um = 100;
    nc.diff_pair_gap_um = 150;
    r.netclass_assignments = {{"DATA_P", {"Bus"}}, {"DATA_N", {"Bus"}}};
    return r;
}

TEST_CASE("CF layer profile supplies the rounded pair, single trace and nominal time", "[phase_cf][stackup]") {
    for (bool inner : {false, true}) {
        CAPTURE(inner);
        const auto p = profile_for(inner);
        auto text = board_text();
        if (inner) {
            change(text, "(2 \"B.Cu\" signal)", "(4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal)");
            for (auto token : {"(layers \"F.Cu\")", "(layer \"F.Cu\") (net"}) {
                while (text.find(token) != text.npos)
                    change(text, token, token[6] == 's' ? "(layers \"In1.Cu\")" : "(layer \"In1.Cu\") (net");
            }
        }
        auto pcb = read_kicad_pcb(text);
        pcb.stackup = p.stack.sample_stackup(pcb, p.region, p.frequency_hz);
        auto rules = bus_rules();
        ConstraintWorkbook book(pcb, rules);
        auto staged = book.preview_profile(p);
        INFO(staged.error);
        REQUIRE(staged.ok());
        CHECK(staged.affected_nets.size() == 2);
        REQUIRE(book.commit(staged));
        const auto json = book.to_json();
        auto g = book.profile("DATA_P", p.layer, p.stack);
        CHECK(g.width_um == 200);
        CHECK(g.gap_um == 300);
        CHECK(g.weave_bound_ps_per_mm == 0.02);
        CHECK(book.limit("DATA_N", p.layer, "width").value == g.width_um);
        CHECK(book.limit("DATA_P", p.layer, "diff_pair_gap").value == g.gap_um);
        StackupTrace q{p.region, p.layer, p.geometry, p.frequency_hz, 200};
        ImpedanceSynthesizer solver(p.stack);
        CHECK(g.single.impedance_ohm == solver.solve(q).impedance_ohm);
        auto single = book.bind_profile("DATA_P", p.layer, p.stack);
        CHECK(single.begin()->second.ps_per_mm == solver.solve(q).delay.ps_per_mm);
        q.differential = true;
        q.spacing_um = 300;
        CHECK(g.pair.impedance_ohm == solver.solve(q).impedance_ohm);
        DiffPairIntent intent;
        intent.name = "DATA";
        intent.net_p = "DATA_P";
        intent.net_n = "DATA_N";
        XSignalAuditOptions opt;
        opt.profiles = book.bind_profile("DATA_P", p.layer, p.stack, &intent);
        CHECK(intent.reference_layers.size() == (inner ? 2 : 1));
        CHECK(intent.preferred_gap_um == 300);
        CHECK(intent.preferred_width_um == 200);
        CHECK(intent.allowed_layers == std::vector<std::string>{p.layer});
        auto cfg = signals();
        const auto report = audit_xsignals(pcb, cfg.xsignals, {}, opt);
        REQUIRE(report.status == "pass");
        CHECK(report.xsignals[0].copper_delay_ps == Approx(15 * solver.solve(q).delay.ps_per_mm));
        CHECK(report.xsignals[0].delay_model == "stackup_profile");
        pcb.segments[1].width_um = 180;
        CHECK(audit_xsignals(pcb, cfg.xsignals, {}, opt).status == "unassessed");
        auto altered = p.stack;
        altered.library.materials.at("core").df = 0.02;
        CHECK_THROWS_AS(book.profile("DATA_P", p.layer, altered), std::invalid_argument);
        CHECK_FALSE(book.preview({{{"Bus", "width", {}, p.layer}, "170 um"}}).ok());
        CHECK_FALSE(book.preview({{{"Bus", "diff_pair_gap", {}, p.layer}, ""}}).ok());
        REQUIRE(book.undo());
        CHECK_THROWS_AS(book.profile("DATA_P", p.layer, p.stack), std::invalid_argument);
        auto restored = book.preview_json(json);
        INFO(restored.error);
        REQUIRE(book.commit(restored));
        CHECK(book.to_json() == json);
        CHECK(book.profile("DATA_N", p.layer, p.stack).pair.delay.ps_per_mm == g.pair.delay.ps_per_mm);
        auto conflicted = intent;
        conflicted.max_gap_um = 250;
        CHECK_THROWS_AS(book.bind_profile("DATA_P", p.layer, p.stack, &conflicted), std::invalid_argument);
        pcb.stackup.dielectrics[0].epsilon_r = 9;
        CHECK_FALSE(ConstraintWorkbook(pcb, rules).preview_json(json).ok());

        auto blank = read_kicad_pcb(text.substr(0, text.find("(segment")) + ")");
        std::string routed;
        const auto pair = route_diff_pair(blank, intent, rules, {}, &routed);
        for (const auto& reason : pair.refusal_reasons) WARN(reason);
        REQUIRE(pair.routed);
        REQUIRE_FALSE(pair.segments_p.empty());
        CHECK(pair.segments_p.front().width_um == g.width_um);
        CHECK(pair.segments_p.front().layer == p.layer);
        CHECK(pair.metrics.target_gap_um == g.gap_um);
        CHECK(audit_xsignals(read_kicad_pcb(routed), cfg.xsignals, {}, opt).status == "unassessed");
        ConstraintWorkbook reloaded(blank, rules);
        REQUIRE(reloaded.commit(reloaded.preview_json(json)));
        opt.profiles = reloaded.bind_profile("DATA_P", p.layer, p.stack, &intent);
        const auto checked = audit_xsignals(read_kicad_pcb(routed), cfg.xsignals, {}, opt);
        CHECK(checked.status == "pass");
    }
}

TEST_CASE("CF infeasible or incomplete profiles never replace the live rules", "[phase_cf][stackup]") {
    auto p = profile_for(false);
    auto board = read_kicad_pcb(board_text());
    ConstraintWorkbook book(board, bus_rules(), {}, {{{"Bus", "width"}, 220}});
    auto before = book.to_json();
    CHECK_FALSE(book.preview_profile(p).ok());
    auto restricted = bus_rules();
    auto& floor = restricted.layer_constraints.emplace_back();
    floor.layer_pattern = "F.Cu";
    floor.min_gap_um = 320;
    CHECK_FALSE(ConstraintWorkbook(board, restricted).preview_profile(p).ok());
    SECTION("missing reference") { p.stack.regions.at("main").foils.back().reference_plane = false; }
    SECTION("impossible") { p.z0_ohm = 999; }
    SECTION("zero frequency") { p.frequency_hz = 0; }
    SECTION("rounding") { p.tolerance_ohm = 0; }
    SECTION("fixed gap") { p.min_gap_um = p.max_gap_um = 100; p.tolerance_ohm = 1; }
    SECTION("incomplete") { p.grid_um = 0; }
    SECTION("unsupported") { p.geometry = LineGeometry::Broadside; }
    SECTION("fixed width") { p.min_width_um = p.max_width_um = 200; p.zdiff_ohm = 2000; }
    CHECK_THROWS_AS(solve_routing_profile(p), std::invalid_argument);
    CHECK(book.to_json() == before);
}

TEST_CASE("CF editable meanders remeasure the bound path and reject stale timing", "[phase_cf]") {
    auto board = board_text();
    change(board, "(die_length 1)", "(die_delay 1)");
    auto pcb = read_kicad_pcb(board);
    auto cfg = signals();
    cfg.xsignals.resize(1);
    auto& x = cfg.xsignals[0];
    x.polarity = XSignalPolarity::SingleEnded;
    x.diff_pair_name.clear();
    x.require_declared_delays = true;
    x.budget.min_delay_ps = 107;
    x.budget.max_delay_ps = 112;
    XSignalTuneOptions options;
    options.profiles[{"DATA_P", "F.Cu"}] = {200, 6, 3.25};
    auto tuned = tune_xsignals(pcb, cfg, nullptr, options);
    INFO(format_xsignal_audit_json(tuned.after_audit));
    REQUIRE(tuned.ok);
    REQUIRE(tuned.total_meanders > 0);
    auto saved = read_kicad_pcb(tuned.tuned_pcb_text);
    CHECK_THROWS_AS(read_length_patterns(saved), std::invalid_argument);
    XSignalAuditOptions timing;
    timing.profiles = options.profiles;
    auto patterns = read_length_patterns(saved, timing);
    REQUIRE_FALSE(patterns.empty());
    auto pattern = patterns.front();
    CHECK(pattern.xsignal_name == x.name);
    CHECK_FALSE(pattern.delay_inputs_changed);
    auto relaxed = x;
    relaxed.budget.min_delay_ps.reset();
    KiCadEditSet replace;
    replace.upsert_properties.push_back(encode_xsignal_property(relaxed));
    auto changed_target = read_kicad_pcb(saved.write_with_edits(replace));
    CHECK_THROWS_AS(read_length_patterns(changed_target, timing), std::invalid_argument);
    REQUIRE(pattern.measured_path);
    CHECK(pattern.measured_path->status == "pass");
    CHECK(pattern.measured_path->total_delay_ps == Approx(107).margin(0.1));
    auto design = std::make_shared<GuiDesign>();
    design->board = tuned.tuned_pcb_text;
    LengthPatternEdit edit;
    edit.end_um = pattern.end_um - 50;
    const auto command = preview_length_pattern({1, design}, pattern.id, edit, timing);
    auto after = read_kicad_pcb(saved.write_with_edits(command.edits));
    CHECK(read_length_patterns(after, timing)[0].measured_path->status == "pass");
    change(design->board, "(die_delay 1)", "(die_delay 2)");
    auto revised = read_kicad_pcb(design->board);
    const auto revised_path = read_length_patterns(revised, timing)[0];
    CHECK(revised_path.delay_inputs_changed);
    CHECK(revised_path.measured_path->status == "pass");
    const auto fresh = preview_length_pattern({2, design}, pattern.id, edit, timing);
    auto rebound = read_kicad_pcb(revised.write_with_edits(fresh.edits));
    CHECK_FALSE(read_length_patterns(rebound, timing)[0].delay_inputs_changed);
    change(design->board, "(die_delay 2)", "(die_delay 20)");
    auto changed = read_length_patterns(read_kicad_pcb(design->board), timing);
    REQUIRE(changed[0].measured_path);
    CHECK(changed[0].delay_inputs_changed);
    CHECK(changed[0].measured_path->status == "fail");
    CHECK_THROWS_AS(preview_length_pattern({2, design}, pattern.id, edit, timing), std::invalid_argument);
    CHECK(read_length_patterns(saved, timing)[0].measured_path->status == "pass");
}

TEST_CASE("Protocol paths require current declarations at both ends", "[item740]") {
    auto board = read_kicad_pcb(board_text());
    auto cfg = signals();
    auto& x = cfg.xsignals[0];
    auto measure = [&] { return audit_xsignals(board, cfg.xsignals).xsignals.back(); };
    const auto estimated = measure();
    REQUIRE(estimated.status == "pass");
    CHECK_FALSE(protocol_path(x, estimated).package_ps);
    x.start_package_delay_ps = 0;
    CHECK_FALSE(protocol_path(x, estimated).package_ps);
    CHECK(protocol_path(x, measure()).package_ps == 3);
    x.start_package_delay_ps.reset();
    auto& pin = board.footprints[0].pads[0];
    pin.package_delay_ps = 0;
    const auto both = measure();
    REQUIRE(both.delays_declared);
    CHECK(both.start_package.length_um == 1000);
    CHECK(both.start_package.ps == 0);
    CHECK(protocol_path(x, both).package_ps == 3);
    x.budget.max_delay_ps = 1;
    CHECK(measure().status == "fail");
    CHECK_FALSE(protocol_path(x, measure()).pcb_ps);
    x.budget.max_delay_ps.reset();
    pin.package_length_um.reset();
    pin.package_delay_ps.reset();
    const auto no_time = audit_xsignals(board, cfg.xsignals);
    CHECK_FALSE(protocol_path(x, no_time.xsignals.back()).package_ps);
    CHECK(format_xsignal_audit_json(no_time).find("\"start_package_delay_ps\": null") != std::string::npos);
    CHECK(render_xsignal_audit_html(no_time).find("J1-1 (unknown)") != std::string::npos);
    XSignalGroupSpec group;
    group.name = "bus";
    group.xsignal_names = {"P", "N"};
    group.target_delay_ps = 3;
    group.tolerance_mm = 10;
    CHECK(audit_xsignals(board, cfg.xsignals, {group}).status == "fail");
}

TEST_CASE("Pair previews use the complete paths and reject stale limits", "[item740]") {
    auto b = drag_board();
    auto timing = std::make_shared<DragTiming>();
    timing->pin_table = read_kicad_pcb(board_text());
    timing->paths = signals();
    PairPartRules rules;
    rules.pairs.push_back({{0, 0}, {1, 0}, 150, 6, 180, {}, 500, 900});
    rules.timing = timing;
    PairPartDrag drag(b, "J1", rules);
    REQUIRE(drag.preview({500, 0}));
    CHECK(drag.preview_current());
    const auto shown = format_xsignal_audit_json(drag.timing());
    CHECK(drag.preview({500, 0}));
    CHECK(format_xsignal_audit_json(drag.timing()) == shown);
    timing->pin_table.footprints[0].pads[0].uuid = "replacement";
    CHECK_FALSE(drag.preview_current());
    CHECK_FALSE(drag.finish());
    REQUIRE(drag.preview({500, 0}));
    timing->paths.xsignals.front().budget.max_delay_ps = 149;
    CHECK_FALSE(drag.preview_current());
    CHECK_FALSE(drag.finish());
    REQUIRE(drag.preview({500, 0}));
    timing->pin_table.footprints[0].pads[0].package_delay_ps = 9;
    CHECK_FALSE(drag.preview_current());
    CHECK(drag.timing().status == "fail");
    CHECK_FALSE(drag.preview({500, 0}));
    timing->paths.xsignals.resize(1);
    timing->paths.xsignals[0].polarity = XSignalPolarity::SingleEnded;
    timing->paths.xsignals[0].diff_pair_name.clear();
    CHECK_FALSE(drag.preview({500, 0}));
}

}  // namespace

namespace {

KiCadPcb profile_board(bool inner, bool embedded = false) {
    auto text = board_text();
    text.resize(text.find("(segment"));
    // These two inline footprints have no external library.
    while (text.find("T:IC") != text.npos) change(text, "T:IC", "IC");
    text += ")";
    change(text, "(net 2 \"DATA_N\")", "(net 2 \"DATA_N\") (net 3 \"CLK\")");
    for (auto token : {"(die_length 1)", "(die_delay 2)", "(die_delay 3)", "(die_delay 3)"})
        change(text, token, "");
    for (int i = 0; i < 2; ++i) {
        change(text, "(pad \"1\" smd", R"((pad "3" smd rect (at 0 6) (size 0.4 0.4)
            (layers "F.Cu") (net 3 "CLK")) (pad 1 smd)");
    }
    if (inner) {
        change(text, "(2 \"B.Cu\" signal)", "(4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal)");
        while (text.find("(layers \"F.Cu\")") != text.npos)
            change(text, "(layers \"F.Cu\")", "(layers \"In1.Cu\")");
    }
    if (embedded) {
        auto native = profile_for(inner).stack.to_kicad_pcb("main");
        native.resize(native.rfind(')'));
        text = native + text.substr(text.find("(net 1"));
    }
    return read_kicad_pcb(text);
}

KiCadDesignRules profile_rules() {
    auto rules = bus_rules();
    rules.netclass_assignments.push_back({"CLK", {"Bus"}});
    return rules;
}

DiffPairIntent data_intent() {
    DiffPairIntent pair;
    pair.name = "DATA";
    pair.net_p = "DATA_P";
    pair.net_n = "DATA_N";
    return pair;
}

LengthMatchOptions clock_group(const SignalTraceProfiles& rates, double target) {
    LengthMatchOptions options;
    options.mode = LengthMatchMode::Time;
    options.xsignal_profiles = rates;
    auto& group = options.groups.emplace_back();
    group.name = "clock";
    group.net_patterns = {"CLK"};
    group.target_delay_ps = target;
    group.tolerance_ps = 0.1;
    return options;
}

TEST_CASE("One class profile routes and times reloaded traces and pairs", "[profile741][stackup]") {
    for (const bool inner : {false, true}) {
        CAPTURE(inner);
        const auto p = profile_for(inner);
        const auto board = profile_board(inner, true);
        auto rules = profile_rules();
        ConstraintWorkbook book(board, rules);
        const auto preview = book.preview_profile(p);
        INFO(preview.error);
        REQUIRE(preview.affected_nets == std::set<std::string>{"CLK", "DATA_N", "DATA_P"});
        REQUIRE(book.commit(preview));
        const auto saved = book.to_json();
        const auto single = book.route_profile("CLK", p.layer, p.stack);
        CHECK(single.board_text == book.route_profile("CLK", p.layer, p.stack, {}, 4).board_text);
        const auto clock_board = read_kicad_pcb(single.board_text);
        ConstraintWorkbook loaded(clock_board, rules);
        REQUIRE(loaded.commit(loaded.preview_json(saved)));
        const auto pair = loaded.route_profile("DATA_P", p.layer, p.stack, data_intent());
        const auto both = read_kicad_pcb(pair.board_text);
        const auto model = make_native_board_for_routing(read_kicad_input(pair.board_text, "reload.kicad_pcb"), rules);
        RouteResult fixed;
        fixed.nets.resize(model.board.nets.size());
        CHECK(verify_routes(model.board, fixed, model.options()).empty());
        auto rates = single.profiles;
        rates.insert(pair.profiles.begin(), pair.profiles.end());
        const auto delays = measure_profile_copper(both, rates, &rules);
        REQUIRE(delays.size() == 3);
        const auto pos = both.segments_on_net("DATA_P");
        const auto neg = both.segments_on_net("DATA_N");
        REQUIRE_FALSE(pos.empty());
        REQUIRE_FALSE(neg.empty());
        const double gap = std::abs(pos.front()->start_um.y - neg.front()->start_um.y) -
                           (pos.front()->width_um + neg.front()->width_um) / 2;
        CHECK(gap == Approx(300).margin(0.002));
        CHECK(loaded.limit("DATA_N", p.layer, "diff_pair_gap").value == gap);
        for (const auto& [net, delay] : delays) {
            CAPTURE(net);
            CHECK(krtest::copper_connected(model.board, fixed, model.board.net_index(net), true));
            double mm = 0;
            for (const auto* segment : both.segments_on_net(net)) {
                CHECK(segment->layer == p.layer);
                CHECK(segment->width_um == 200);
                CHECK(loaded.limit(net, p.layer, "width").value == segment->width_um);
                mm += norm(segment->end_um - segment->start_um) / 1000;
            }
            StackupTrace q{p.region, p.layer, p.geometry, p.frequency_hz, 200, 0, net != "CLK", gap};
            const auto calc = ImpedanceSynthesizer(p.stack).solve(q);
            CHECK(std::abs(calc.impedance_ohm - (q.differential ? p.zdiff_ohm : p.z0_ohm)) <= p.tolerance_ohm);
            CHECK(delay.nominal_ps == Approx(mm * calc.delay.ps_per_mm));
            REQUIRE(delay.weave_range_ps);
            CHECK(delay.weave_range_ps->first == Approx(mm * (calc.delay.ps_per_mm - 0.02)));
            CHECK(delay.weave_range_ps->second == Approx(mm * (calc.delay.ps_per_mm + 0.02)));
        }
        auto pair_options = clock_group(rates, delays.at("DATA_P").nominal_ps);
        pair_options.groups.front().net_patterns = {"DATA_*"};
        const auto timed = match_board_lengths(both, &rules, pair_options);
        REQUIRE(timed.ok);
        const auto& member = timed.groups.at(0).members.at(0);
        REQUIRE(member.leg_p);
        REQUIRE(member.leg_n);
        CHECK(member.leg_p->copper_delay_ps == Approx(delays.at("DATA_P").nominal_ps));
        CHECK(member.leg_n->copper_delay_ps == Approx(delays.at("DATA_N").nominal_ps));
        // Neither tuner may retain the differential rate through a separated meander.
        pair_options.groups.front().target_delay_ps = delays.at("DATA_P").nominal_ps + 20;
        const auto separated = match_board_lengths(both, &rules, pair_options);
        CHECK_FALSE(separated.all_matched);
        CHECK_FALSE(separated.modified);
        CHECK(separated.tuned_pcb_text == both.serialize());

        auto options = clock_group(rates, delays.at("CLK").nominal_ps + 15);
        const auto matched = match_board_lengths(both, &rules, options);
        REQUIRE(matched.ok);
        REQUIRE(matched.modified);
        const auto& clock = matched.groups.at(0).members.at(0);
        CHECK(clock.initial_delay_ps == Approx(delays.at("CLK").nominal_ps));
        const auto tuned = measure_profile_copper(read_kicad_pcb(matched.tuned_pcb_text), rates);
        CHECK(clock.achieved_delay_ps == Approx(tuned.at("CLK").nominal_ps).margin(0.001));
        options.groups[0].driver_pin = "J1-3";
        options.groups[0].receiver_pins = {"U1-3"};
        const auto branch = match_board_lengths(both, &rules, options);
        REQUIRE(branch.ok);
        CHECK(branch.groups.at(0).members.at(0).initial_delay_ps == Approx(delays.at("CLK").nominal_ps));
        CHECK_THROWS_AS(loaded.route_profile("CLK", p.layer, p.stack), std::invalid_argument);
    }
}

TEST_CASE("Profile previews preserve floors and retire stale timing", "[profile741][stackup]") {
    auto p = profile_for(false);
    const auto pcb = profile_board(false);
    auto rules = profile_rules();
    ConstraintWorkbook book(pcb, rules);
    REQUIRE(book.commit(book.preview_profile(p)));
    const auto route = book.route_profile("CLK", p.layer, p.stack);
    auto copper = read_kicad_pcb(route.board_text);
    auto options = clock_group(route.profiles, 110);
    SECTION("embedded materials and explicit pair references") {
        ConstraintWorkbook native(profile_board(false, true), rules);
        REQUIRE(native.commit(native.preview_json(book.to_json())));
        auto pair = data_intent();
        pair.reference_layers = {"In1.Cu"};
        CHECK_THROWS_AS(native.bind_profile("DATA_P", p.layer, p.stack, &pair), std::invalid_argument);
        p.stack.library.materials.at("core").glass_style = 1080;
        CHECK_FALSE(native.preview_profile(p).ok());
    }
    SECTION("copy has its own revision") {
        auto copy = book;
        auto copied = copy.bind_profile("CLK", p.layer, p.stack);
        copy = book;
        CHECK_THROWS_AS(measure_profile_copper(copper, copied), std::invalid_argument);
        CHECK(measure_profile_copper(copper, route.profiles).size() == 1);
        copied = route.profiles;
        copied[{"DATA_P", p.layer}] = route.profiles.begin()->second;
        CHECK_THROWS_AS(measure_profile_copper(copper, copied), std::invalid_argument);
    }
    SECTION("material and fixed dimensions") {
        auto changed = p;
        changed.stack.library.materials.at("core").dk += 0.04;
        changed.min_gap_um = changed.max_gap_um = 300;
        changed.min_width_um = changed.max_width_um = 200;
        changed.weave_bound_ps_per_mm = 0;
        REQUIRE(book.commit(book.preview_profile(changed)));
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        const auto next = book.route_profile("CLK", p.layer, changed.stack);
        const auto& delay = next.delays.at("CLK");
        CHECK_FALSE(delay.weave_range_ps);
        CHECK(delay.nominal_ps != route.delays.at("CLK").nominal_ps);
        StackupTrace q{p.region, p.layer, p.geometry, p.frequency_hz, 200};
        CHECK(delay.nominal_ps == Approx(delay.length_mm * ImpedanceSynthesizer(changed.stack).solve(q).delay.ps_per_mm));
        REQUIRE(book.undo());
        CHECK_THROWS_AS(measure_profile_copper(copper, next.profiles), std::invalid_argument);
        CHECK(book.route_profile("CLK", p.layer, p.stack).delays.at("CLK").nominal_ps == route.delays.at("CLK").nominal_ps);
        REQUIRE(book.redo());
        CHECK_THROWS_AS(book.profile("CLK", p.layer, p.stack), std::invalid_argument);
    }
    SECTION("a layer minimum on the single trace survives a later optimum") {
        auto& layer = rules.layer_constraints.emplace_back();
        layer.net_pattern = "CLK";
        layer.layer_pattern = p.layer;
        layer.min_width_um = 220;
        layer.name = "clock minimum";
        const auto preview = ConstraintWorkbook(pcb, rules).preview_profile(p);
        CHECK_FALSE(preview.ok());
        CHECK(preview.error.find("clock minimum") != std::string::npos);
        CHECK(preview.affected_nets.contains("CLK"));
    }
    SECTION("the original class clearance remains a floor") {
        rules.net_classes.front().clearance_um = 330;
        ConstraintWorkbook guarded(pcb, rules);
        REQUIRE(guarded.commit(guarded.preview({{{"Bus", "clearance"}, "90 um"}})));
        CHECK_FALSE(guarded.preview_profile(p).ok());
    }
    SECTION("a second class protects its width") {
        auto& extra = rules.net_classes.emplace_back();
        extra.name = "Fast";
        rules.netclass_assignments.back().second.push_back("Fast");
        ConstraintWorkbook guarded(pcb, rules, {}, {{{"Fast", "width"}, 250}});
        CHECK_FALSE(guarded.preview_profile(p).ok());
    }
    SECTION("pair matrix floor") {
        ConstraintWorkbook guarded(pcb, rules, {}, {{{"Bus", "clearance", "Bus", p.layer}, 330}});
        const auto preview = guarded.preview_profile(p);
        CHECK_FALSE(preview.ok());
        CHECK(preview.affected_nets.contains("DATA_N"));
        CHECK_FALSE(guarded.commit(preview));
        CHECK_FALSE(guarded.preview({{{"Bus", "clearance", "Bus", p.layer}, "100 um"}}).ok());
    }
    SECTION("rule and assignment edits") {
        rules.board_rules.min_track_width_um = 210;
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        CHECK_FALSE(ConstraintWorkbook(pcb, rules).preview_json(book.to_json()).ok());
        rules = profile_rules();
        rules.net_classes.front().clearance_um = 101;
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        rules = profile_rules();
        rules.netclass_assignments.pop_back();
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        REQUIRE(book.commit(book.preview({{{"Bus", "clearance"}, "110 um"}})));
        CHECK_THROWS_AS(measure_profile_copper(copper, route.profiles), std::invalid_argument);
    }
    SECTION("removing the declared stack invalidates both rates") {
        copper.stackup = p.stack.sample_stackup(copper, p.region, p.frequency_hz);
        ConstraintWorkbook native(copper, rules);
        REQUIRE(native.commit(native.preview_json(book.to_json())));
        const auto rates = native.bind_profile("CLK", p.layer, p.stack);
        copper.stackup = {};
        CHECK_THROWS_AS(measure_profile_copper(copper, rates), std::invalid_argument);
        std::swap(copper.layers[0].copper_order, copper.layers[1].copper_order);
        CHECK_THROWS_AS(measure_profile_copper(copper, route.profiles), std::invalid_argument);
    }
    SECTION("a disconnected track has no usable delay") {
        auto& segment = copper.segments.front();
        segment.end_um = (segment.start_um + segment.end_um) * 0.5;
        CHECK_THROWS_AS(measure_profile_copper(copper, route.profiles), std::invalid_argument);
    }
    SECTION("width, layer, material and rate edits") {
        copper.segments.front().layer = "B.Cu";
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        copper.segments.front().layer = p.layer;
        copper.stackup = p.stack.sample_stackup(copper, p.region, p.frequency_hz);
        copper.stackup.dielectrics.front().epsilon_r = 5;
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        copper.stackup = {};
        options.xsignal_profiles.begin()->second.ps_per_mm += 0.1;
        CHECK_FALSE(match_board_lengths(copper, &rules, options).ok);
        XSignalTuneOptions x;
        x.profiles = options.xsignal_profiles;
        CHECK_FALSE(tune_xsignals(copper, signals(), &rules, x).ok);
    }
    SECTION("an xSignal edit cannot separate the profiled legs") {
        const auto pair = book.route_profile("DATA_P", p.layer, p.stack, data_intent());
        const auto routed = read_kicad_pcb(pair.board_text);
        auto cfg = signals();
        for (auto& signal : cfg.xsignals) signal.budget.min_delay_ps = 105;
        XSignalTuneOptions opt;
        opt.profiles = pair.profiles;
        const auto tuned = tune_xsignals(routed, cfg, &rules, opt);
        CHECK_FALSE(tuned.all_matched);
        CHECK_FALSE(tuned.modified);
        CHECK(tuned.tuned_pcb_text == pair.board_text);
    }
    SECTION("gap changes behind a correct minimum") {
        const auto pair = book.route_profile("DATA_P", p.layer, p.stack, data_intent());
        auto bent = read_kicad_pcb(pair.board_text);
        bent.segments.front().end_um.y += 5;
        CHECK_THROWS_AS(measure_profile_copper(bent, pair.profiles), std::invalid_argument);
        bent.segments.front().end_um.y -= 10;
        CHECK_THROWS_AS(measure_profile_copper(bent, pair.profiles), std::invalid_argument);
        bent.segments.clear();
        CHECK_THROWS_AS(measure_profile_copper(bent, pair.profiles), std::invalid_argument);
    }
    SECTION("grid and version checks") {
        p.grid_um = 0.0001;
        const auto invalid = book.preview_profile(p);
        CHECK_FALSE(invalid.ok());
        CHECK(invalid.affected_nets.contains("CLK"));
        p.grid_um = 10;
        p.min_gap_um = p.max_gap_um = 301;
        CHECK_FALSE(book.preview_profile(p).ok());
        auto json = p.to_json();
        change(json, "schema_version\":1", "schema_version\":2");
        CHECK_THROWS_AS(RoutingProfile::from_json(json), std::invalid_argument);
    }
}
}  // namespace
