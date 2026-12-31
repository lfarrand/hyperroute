// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multichannel_rooms.hpp"
#include "kr/constraint_workbook.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

namespace {
using namespace kr;

RepeatCircuit circuit(int count = 4) {
    RepeatCircuit c;
    c.sheet.expression = count == 4 ? "Repeat(Driver, 1, N)" : "Repeat(Sensor, 1, N)";
    c.sheet.count = count;
    c.sheet.ref_format = "{ref}0{index}";
    c.sheet.net_format = "{net}_{index}";
    c.size_um = {20000, 20000};
    c.pitch_um = {22000, 0};
    for (std::string role : {"U1", "U2", "K1", "K2"}) {
        auto& part = c.parts.emplace_back();
        part.reference = role;
        part.value = "Tap";
        part.footprint = "Contact";
        part.pins.push_back({"1", "Pin", "passive", role[0] == 'U' ? "OUT[1..N]" : "Kelvin"});
    }
    return c;
}

TEST_CASE("Compile each channel with a stable reference and a separate bus member", "[rooms]") {
    for (int count : {4, 8}) {
        auto c = circuit(count);
        auto& device = c.parts.front();
        device.value = count == 4 ? "Gate driver" : "Temperature sensor";
        device.footprint = count == 4 ? "SOIC-8" : "SOT-23-5";
        device.pins.push_back({"2", "Supply", "power_in", "VCC"});
        device.pins.push_back({"3", "Return", "power_in", "GND"});
        device.pins.push_back({"4", "Enable", "input", count == 4 ? "PWM[1..N]" : "Select[1..N]"});
        c.sheet.shared = {"VCC", "GND"};
        const auto channels = compile_circuits({c});
        std::reverse(c.parts.begin(), c.parts.end());
        const auto again = compile_circuits({c});
        REQUIRE(channels.size() == static_cast<size_t>(count));
        for (size_t i = 0; i < channels.size(); ++i) {
            auto n = std::to_string(i + 1);
            const auto& part = channels[i].parts.at("U1");
            CHECK(part.reference == "U10" + n);
            CHECK(part.pins.at(0).net_name == "OUT[" + n + "]");
            CHECK(part.pins.at(1).net_name == "VCC");
            CHECK(part.pins.at(2).net_name == "GND");
            CHECK(part.pins.at(3).net_name == (count == 4 ? "PWM[" : "Select[") + n + "]");
            CHECK(channels[i].parts.at("K1").pins.front().net_name == "Kelvin_" + n);
            CHECK(part.path == again[i].parts.at("U1").path);
            CHECK(channels[i].room.contains(Vec2{22000. * i + 50, 100}));
        }
    }
}

TEST_CASE("Keep local and shared nets separate in fragment copies", "[rooms]") {
    RepeatSheet spec{"Repeat(A,1,2)", {"R1"}, {"VCC", "X"}};
    spec.shared.insert("VCC");
    auto pair = compile_channels(spec);
    const auto& a = pair.front();
    auto& b = pair.back();
    CHECK(channel_mapping(a, b).nets.at("VCC") == "VCC");
    b.nets["VCC"] = "PWR";
    CHECK_THROWS(channel_mapping(a, b));
    b.nets["VCC"] = "VCC";
    b.nets["X"] = a.nets.at("X");
    CHECK_THROWS(channel_mapping(a, b));
}

TEST_CASE("Reject incomplete or conflicting channel declarations", "[rooms]") {
    auto c = circuit();
    SECTION("overlap") {
        CHECK_THROWS(compile_circuits({c, c}));
        return;
    }
    SECTION("unmatched template brace") { c.sheet.ref_format = "{ref}}{index}"; }
    SECTION("missing bus prefix") { c.parts.front().pins.front().net_name = "[1..N]"; }
    SECTION("empty list") {
        CHECK_THROWS(compile_circuits({}));
        return;
    }
    SECTION("wrong shape") { c.size_um.x = -1; }
    SECTION("wrong pin") { c.parts.front().pins.push_back(c.parts.front().pins.front()); }
    SECTION("unknown role") { c.sheet.refs = {"Q1"}; }
    SECTION("unbound bus") { c.sheet.count = 0; }
    SECTION("missing bracket") { c.parts.front().pins.front().net_name = "OUT[1"; }
    SECTION("duplicate references") { c.sheet.ref_format = "{ref}"; }
    SECTION("duplicate roles") { c.parts.push_back(c.parts.back()); }
    SECTION("shared bus") { c.sheet.shared = {"OUT[1..N]"}; }
    SECTION("unbound net") { c.sheet.shared = {"not_there"}; }
    SECTION("reversed range") { c.sheet.expression = "Repeat(Driver,4,1)"; }
    SECTION("non-isomorphic ranges") {
        c.parts[0].pins[0].net_name = c.parts[1].pins[0].net_name = "Signal";
        auto b = c;
        b.sheet.expression = "Repeat(Driver,5,6)";
        b.parts.back().value = "Different";
        CHECK_THROWS(compile_circuits({c, b}));
        return;
    }
    CHECK_THROWS(compile_circuits({c}));
}

TEST_CASE("Use exact room names and a concave boundary in both rule interfaces", "[rooms]") {
    BoardRoom room{"Stage", "manual", {{0, 0}, {10, 0}, {10, 10}, {6, 10}, {6, 3}, {4, 3}, {4, 10}, {0, 10}}};
    KiCadPcb pcb;
    pcb.nets = {{1, "a"}, {2, "b"}};
    KiCadDesignRules rules;
    KiCadNetClass nc;
    nc.name = "Bus";
    nc.clearance_um = 100;
    rules.net_classes.push_back(nc);
    rules.netclass_assignments = {{"a", {"Bus"}}, {"b", {"Bus"}}};
    DruEngineConfig config;
    config.extra_rule_areas = {room.rule_area()};
    ConstraintWorkbook book(pcb, rules, config);
    auto preview = book.paste("clearance,Bus\nBus,0.3mm", ',', "F.Cu", room.scope());
    INFO(preview.error);
    REQUIRE(book.commit(preview));
    ClearanceQuery q;
    q.net_a = book.engine().net_index("a");
    q.net_b = book.engine().net_index("b");
    q.layer_idx = book.engine().layer_index("F.Cu");
    q.point_um = Vec2{4, 5};
    CHECK(book.engine().query_clearance(q).effective_um == 300);
    CHECK(book.engine().rule_areas_overlap(room.scope(), room.scope(), q.layer_idx));
    CHECK(book.engine().has_rule_area("Stage"));
    auto plain = config;
    plain.extra_rule_areas.front().is_room = false;
    CHECK(DruRuleEngine::compile(pcb, rules, config).state_fingerprint() !=
          DruRuleEngine::compile(pcb, rules, plain).state_fingerprint());
    q.point_b_um = Vec2{5, 5};
    CHECK(book.engine().query_clearance(q).effective_um == 100);
    CHECK_FALSE(book.paste("clearance,Bus\nBus,0.4mm", ',', {}, "InRoom('stage')").ok());
    CHECK_FALSE(book.paste("clearance,Bus\nBus,0.4mm", ',', {}, "InRoom('Stage') || true").ok());
    auto& rule = config.extra_rules.emplace_back();
    rule.name = "Stage";
    auto& limit = rule.constraints.emplace_back();
    limit.kind = "clearance";
    limit.min_um = 420;
    auto compile = [&] { return DruRuleEngine::compile(pcb, rules, config); };
    rule.condition = "InRoom('Stage')";
    auto engine = compile();
    REQUIRE_FALSE(engine.has_fatal_errors());
    q.point_b_um.reset();
    CHECK(engine.query_clearance(q).effective_um == 420);
    q.segment_um = std::pair{Vec2{2, 5}, Vec2{8, 5}};
    CHECK(engine.query_clearance(q).effective_um == 100);
    for (auto bad :
         {"InRoom('No')", "InRoom('St*')", "InRoom(Stage)", "InRoom('Stage',)", "InRoom()", "InRoom('a','b')"}) {
        rule.condition = bad;
        CHECK(compile().has_fatal_errors());
    }
    rule.condition = "InRoom('Stage')";
    config.extra_rule_areas.push_back(room.rule_area());
    CHECK(compile().has_fatal_errors());
    config.extra_rule_areas.pop_back();
    config.extra_rule_areas.front().outline_um.clear();
    CHECK(compile().has_fatal_errors());
    room.name = "Lee's pad";
    CHECK(room.scope() == "InRoom('Lee\\'s pad')");
    config.extra_rules.clear();
    config.extra_rule_areas = {room.rule_area()};
    ConstraintWorkbook named(pcb, rules, config);
    REQUIRE(named.commit(named.paste("clearance,Bus\nBus,0.3mm", ',', "F.Cu", room.scope())));
    q.segment_um.reset();
    CHECK(named.engine().query_clearance(q).effective_um == 300);
    room.name = "bad\n";
    CHECK_THROWS(room.scope());
}

const std::string empty_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 180 25) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))))";

std::string fixture(const std::vector<RoomChannel>& channels) {
    std::ostringstream s;
    s << empty_board.substr(0, empty_board.size() - 1);
    int slot = 0;
    for (const auto& c : channels) {
        for (const auto& [role, part] : c.parts) {
            const auto layer = role == "U1" ? "F.Cu" : "B.Cu";
            const int x = slot * 22 + (role[1] == '1' ? 5 : 15) + (slot ? 1 : 0);
            const int y = role[0] == 'K' ? 15 : (role == "U1" ? 8 : 10);
            const int angle = !slot && role == "U1" ? 90 : 0;
            s << "(footprint \"Contact\" (layer \"" << layer << "\") (at " << x << " " << y << " " << angle
              << ") (property \"Reference\" \"" << part.reference << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))"
              << " (property \"Value\" \"Tap\" (at 0 0) (layer \"F.Fab\") (hide yes))"
              << " (attr smd) (pad \"1\" smd circle (at 0 0 " << angle << ") (size 1.4 1.4) (layers \"" << layer
              << "\") (net \"" << part.pins.front().net_name << "\")))\n";
        }
        ++slot;
    }
    s << R"(
 (segment (start 5 8) (end 8 8) (width 0.4) (layer "F.Cu") (net "OUT[1]"))
 (arc (start 8 8) (mid 10 6) (end 12 8) (width 0.4) (layer "F.Cu") (net "OUT[1]"))
 (segment (start 12 8) (end 12 10) (width 0.4) (layer "F.Cu") (net "OUT[1]"))
 (via (at 12 10) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net "OUT[1]"))
 (zone (net "OUT[1]") (layer "B.Cu") (uuid "00000000-0000-4000-8000-000000000001") (hatch edge 0.5)
  (connect_pads yes (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 11 9) (xy 16 9) (xy 16 11) (xy 11 11)))
  (filled_polygon (layer "B.Cu") (pts (xy 11 9) (xy 16 9) (xy 16 11) (xy 11 11))))
 (zone (net "Kelvin_1") (layer "B.Cu") (uuid "00000000-0000-4000-8000-000000000002") (name "Kelvin") (hatch edge 0.5)
  (connect_pads yes (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 4 14) (xy 16 14) (xy 16 16) (xy 4 16)))
  (filled_polygon (layer "B.Cu") (pts (xy 4 14) (xy 16 14) (xy 16 16) (xy 4 16))))))";
    return s.str();
}

const std::string clean = R"({"kicad_version":"10.0.9","coordinate_units":"mm","ignored_checks":[],
    "unconnected_items":[],"violations":[]})";

ZoneRefillOutput mock(ZoneRefillInput input, ZoneCheck, std::stop_token) { return {input.board, clean}; }

std::vector<CircuitTarget> destinations(const std::vector<RoomChannel>& channels) {
    std::vector<CircuitTarget> targets;
    for (size_t i = 1; i < channels.size(); ++i)
        targets.push_back({channels[i], {{22000. * i, 0}, 0}});
    return targets;
}

void exercise(int count, const ZoneRefillRunner& runner) {
    const auto channels = compile_circuits({circuit(count)});
    const auto input = fixture(channels);
    auto command = copy_room_formats({input, {}, {}}, channels, 0, runner);
    const auto out = read_kicad_pcb(command.apply(input));
    REQUIRE(out.segments.size() == 2 * channels.size());
    REQUIRE(out.arcs.size() == channels.size());
    REQUIRE(out.vias.size() == channels.size());
    REQUIRE(out.zones.size() == 2 * channels.size());
    for (size_t i = 0; i < channels.size(); ++i) {
        const auto& c = channels[i];
        const auto* fp = out.find_footprint(c.parts.at("U1").reference);
        REQUIRE(fp);
        CHECK(fp->rotation_deg == 90);
        CHECK(fp->position_um.x == 5000 + 22000. * i);
        CHECK(fp->pads[0].rotation_deg == 90);
        CHECK(out.arcs[i].net_name == c.nets.at("OUT[1..N]"));
        CHECK(out.arcs[i].mid_um.x == 10000 + 22000. * i);
        CHECK(out.vias[i].net_name == out.arcs[i].net_name);
        CHECK(out.vias[i].position_um.x == 12000 + 22000. * i);
        CHECK(out.zones[2 * i].net_name == out.arcs[i].net_name);
        CHECK(out.zones[2 * i + 1].name == "Kelvin");
        CHECK(out.zones[2 * i + 1].net_name == c.nets.at("Kelvin"));
        CHECK(out.zones[2 * i + 1].outline_um[0].x == 4000 + 22000. * i);
        CHECK_FALSE(out.zones[2 * i + 1].filled_polygons.empty());
    }
    CHECK(command.apply(out.raw_text, true) == input);
    CHECK_THROWS(command.apply(input, true));
    if (const char* dir = std::getenv("KR_ROOM_OUTPUT")) {
        std::ofstream file(std::filesystem::path(dir) / ("rooms-" + std::to_string(count) + ".kicad_pcb"));
        file << out.raw_text;
        REQUIRE(file.good());
    }
}

TEST_CASE("Copy every channel in one edit", "[rooms]") {
    exercise(4, mock);
    exercise(8, mock);
}

TEST_CASE("KiCad verifies each saved copy after the refill", "[rooms_live]") {
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
    exercise(4, kicad_zone_runner());
    exercise(8, kicad_zone_runner());
}
} // namespace

namespace {
TEST_CASE("Refuse the entire copy if the last target or the saved copper fails", "[rooms]") {
    auto channels = compile_circuits({circuit()});
    auto input = fixture(channels);
    auto targets = destinations(channels);
    auto& last = targets.back().channel;
    ZoneRefillRunner run = mock;
    SECTION("unused net") {
        channels[0].nets["Unused"] = "A";
        for (auto& target : targets)
            target.channel.nets["Unused"] = "B";
    }
    SECTION("altered fill after refill") {
        run = [](ZoneRefillInput board, ZoneCheck mode, std::stop_token) {
            if (mode == ZoneCheck::Refill) {
                const auto i = board.board.rfind("(xy 70.000000 16.000000)");
                REQUIRE(i != std::string::npos);
                board.board.replace(i + 4, 2, "71");
            }
            return ZoneRefillOutput{board.board, clean};
        };
    }
    SECTION("missing source") {
        CHECK_THROWS(copy_room_formats({input, {}, {}}, channels, channels.size(), mock));
        return;
    }
    SECTION("missing net") { last.nets.erase("Kelvin"); }
    SECTION("two nets have the same name") { last.nets["Kelvin"] = last.nets.at("OUT[1..N]"); }
    SECTION("different source role") { last.parts.erase("K2"); }
    SECTION("different target pin") { last.parts.at("K1").pins.front().net_name = "wrong"; }
    SECTION("missing physical component") { last.parts.at("K1").reference = "K99"; }
    SECTION("duplicate target") { targets.push_back(targets[0]); }
    SECTION("different physical pad") { input.replace(input.rfind("1.4 1.4"), 7, "1.3 1.3"); }
    SECTION("missing pour net") { input.replace(input.rfind("Kelvin_1"), 8, "unbound"); }
    SECTION("cut through the pour") { channels[0].room.boundary_um = Shape::rect(0, 0, 15800, 20000).pts; }
    SECTION("invalid transform") { targets.back().transform.quarter_turns = 4; }
    SECTION("target already routed") { last.room.boundary_um = channels.front().room.boundary_um; }
    SECTION("wrong physical net") { input.replace(input.find("Kelvin_1"), 8, "Kelvin_2"); }
    SECTION("refill removes a pour") {
        run = [](ZoneRefillInput board, ZoneCheck mode, std::stop_token) {
            if (mode == ZoneCheck::Refill) {
                KiCadEditSet edits;
                auto pcb = read_kicad_pcb(board.board);
                edits.remove_top_level_indices.push_back(pcb.zones.back().top_level_index);
                board.board = pcb.write_with_edits(edits);
            }
            return ZoneRefillOutput{board.board, clean};
        };
    }
    SECTION("KiCad reports a warning") {
        run = [](ZoneRefillInput board, ZoneCheck, std::stop_token) {
            auto json = clean;
            json.insert(json.rfind(']'), R"({"type":"clearance","severity":"warning","items":[]})");
            return ZoneRefillOutput{board.board, json};
        };
    }
    SECTION("invalid KiCad version") {
        run = [](ZoneRefillInput board, ZoneCheck, std::stop_token) {
            auto json = clean;
            json.replace(json.find("10.0.9"), 6, "10.0.8");
            return ZoneRefillOutput{board.board, json};
        };
    }
    CHECK_THROWS_AS(copy_room_formats({input, {}, {}}, channels.front(), targets, run), std::invalid_argument);
}

std::string sheet(const RoomChannel& channel) {
    SchematicProjectSpec spec;
    auto& lib = spec.root_sheet.lib_symbols.emplace_back();
    lib.lib_id = "Room:Tap";
    auto& pin = lib.pins.emplace_back();
    pin.number = "1";
    pin.name = "Pin";
    for (const auto& [role, part] : channel.parts) {
        auto& sym = spec.root_sheet.symbols.emplace_back();
        sym.lib_id = lib.lib_id;
        sym.reference = part.reference;
        sym.value = part.value;
        sym.footprint = part.footprint;
        sym.x_mm = 20;
        sym.y_mm = 20.0 * spec.root_sheet.symbols.size();
        auto& label = spec.root_sheet.global_labels.emplace_back();
        label.text = part.pins.front().net_name;
        label.x_mm = sym.x_mm;
        label.y_mm = sym.y_mm;
    }
    return generate_schematic_project(spec).at(0).content;
}

struct LibraryFile {
    std::filesystem::path name =
        std::filesystem::temp_directory_path() / ("kr-rooms-" + std::to_string(std::random_device{}()) + ".snippet");
    ~LibraryFile() {
        std::error_code error;
        std::filesystem::remove(name, error);
    }
};

void reuse(const ZoneRefillRunner& runner) {
    const auto channels = compile_circuits({circuit()});
    const auto& source = channels.front();
    const auto sch = sheet(source);
    ZoneRefillInput input{fixture({source}), {}, {}};
    LibraryFile file;
    save_design_snippet(file.name, sch, input, runner);
    RoomNames refs{{"K101", "J1"}, {"K201", "J2"}, {"U101", "J3"}, {"U201", "J4"}};
    RoomNames nets{{"OUT[1]", "Drive"}, {"Kelvin_1", "Sense"}};
    ZoneRefillInput dest{empty_board, {}, {}};
    auto paste = [&] { return paste_design_snippet(file.name, dest, refs, nets, {{40000, 0}, 1}, runner); };
    auto pasted = paste();
    auto board = read_kicad_pcb(pasted.pcb.after);
    auto other = extract_schematic_netlist_memory("other.kicad_sch", {{"other.kicad_sch", pasted.schematic}});
    REQUIRE(other.components.size() == 4);
    REQUIRE(board.footprints.size() == 4);
    for (const auto& part : other.components) {
        const auto* pad = board.find_pad(part.reference, "1");
        REQUIRE(pad);
        CHECK(pad->net_name == part.pins.at(0).net_name);
    }
    REQUIRE(board.find_footprint("J3"));
    CHECK(board.find_footprint("J3")->rotation_deg == 0);
    REQUIRE(board.zones.size() == 2);
    CHECK(board.zones.back().net_name == "Sense");
    CHECK(board.zones.back().outline_um[0].x == 26000);
    CHECK(board.zones.back().outline_um[0].y == 4000);
    CHECK(board.segments.size() == 2);
    CHECK(board.arcs.at(0).net_name == "Drive");
    CHECK(board.vias.at(0).position_um.x == 30000);
    CHECK(pasted.pcb.apply(pasted.pcb.after, true) == dest.board);
    if (const char* dir = std::getenv("KR_ROOM_OUTPUT"))
        std::ofstream(std::filesystem::path(dir) / "paste.kicad_pcb") << pasted.pcb.after;
    dest.board = pasted.pcb.after;
    CHECK_THROWS(paste());
    dest.board = empty_board;
    nets.erase("Kelvin_1");
    CHECK_THROWS(paste());
    nets.emplace("Kelvin_1", "Drive");
    CHECK_THROWS(paste());
    nets["Kelvin_1"] = "Sense";
    auto bad = input;
    bad.board.replace(bad.board.find("K101"), 4, "X001");
    CHECK_THROWS(save_design_snippet(file.name, sch, bad, runner));
    std::ofstream(file.name, std::ios::app | std::ios::binary) << 'X';
    CHECK_THROWS(paste());
}

TEST_CASE("A room with no zones still requires a clean DRC report", "[rooms]") {
    auto channels = compile_circuits({circuit()});
    auto input = fixture(channels);
    input.erase(input.find("(zone"));
    input += ")";
    auto command = copy_room_formats({input, {}, {}}, channels.front(), destinations(channels), mock);
    CHECK(read_kicad_pcb(command.after).arcs.size() == channels.size());
    CHECK_THROWS(copy_room_formats(
        {input, {}, {}}, channels.front(), destinations(channels),
        [](ZoneRefillInput board, ZoneCheck, std::stop_token) { return ZoneRefillOutput{board.board, "{}"}; }));
}

TEST_CASE("Paste the saved sheet and rotated copper into a new project", "[rooms]") { reuse(mock); }
TEST_CASE("KiCad checks the library board and the project that receives it", "[rooms_live]") {
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad 10.0.9.");
    reuse(kicad_zone_runner());
}
} // namespace
