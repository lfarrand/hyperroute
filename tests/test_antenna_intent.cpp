// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_intent.hpp"

#include "kr/input_sha256.hpp"
#include "kr/swap_change_record.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <limits>
#include <set>
#include <stdexcept>

namespace {
using namespace kr;
using Method = AntennaEvidenceKind;
using Pol = AntennaPolarization;

std::string board(const std::string& property = {});

AntennaIntent sample(AntennaKind kind = AntennaKind::Pcb) {
    AntennaIntent a;
    a.id = "ANT1";
    a.kind = kind;
    a.radiator_id = kind == AntennaKind::Pcb ? "printed-1" : "assembly-2";
    a.footprint_id = "Test:Port";
    a.document = "drawing \"α\" \\ page 3";
    a.revision = "C";
    a.model_min_hz = 1000000000;
    a.model_max_hz = 6000000000;
    a.feed = {"A1", "1", "RF"};
    a.return_path = {"A1", "2", "GND"};
    a.reference_plane = "antenna terminal";
    a.impedance_ohm = 50;
    a.ground = AntennaGround::Counterpoise;
    a.keepout = AntennaKeepout::AllLayers;
    a.allowed_um = {-4000, -2500, -10, 3000, 1000, 1600};
    a.board_sha256 = antenna_board_sha256(board());
    a.stackup_sha256 = input_sha256("stackup");
    a.feed_sha256 = input_sha256("feed");
    a.bands = {{"low", 2400000000, 2483500000, -10, 2, 0.6, Pol::RHCP, 3, "array", 0.25}};
    a.hosts = {{"case", AntennaState::InEnclosure, input_sha256("case"), {}}};
    if (kind == AntennaKind::CoaxLaunch) a.hosts.front().cable_sha256 = input_sha256("cable");
    return a;
}

AntennaObservation measured() { return {-10, 2, 0.6, Pol::RHCP, 3, 0.25}; }

void qualify(AntennaEvidenceLedger& ledger, const AntennaIntent& a) {
    ledger.append(a, "low", "case", Method::OtaChamber, measured(), "chamber trace");
}

std::string board(const std::string& property) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (35 "F.Fab" user))
 (gr_rect (start 0 0) (end 12 8) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "Test:Port" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000001") (at 4 4)
  (property "Reference" "A1" (at 0 0) (layer "F.Fab") (hide yes))
  )" + property + R"(
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "RF")
   (uuid "00000000-0000-4000-8000-000000000002"))
  (pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu") (net "GND")
   (uuid "00000000-0000-4000-8000-000000000003")))
 (zone (net "GND") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000004") (hatch edge 0.5)
  (connect_pads (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 6 1) (xy 11 1) (xy 11 7) (xy 6 7))))))";
}

SchematicNetlist schematic() {
    return parse_kicad_schematic_netlist(R"((export (nets
      (net (name "RF") (node (ref "A1") (pin "1") (pinfunction "RF")))
      (net (name "GND") (node (ref "A1") (pin "2") (pinfunction "SHIELD"))))))");
}

TEST_CASE("Antenna JSON preserves all radiator types and normalizes unordered sets", "[antenna_intent]") {
    for (auto k : {AntennaKind::Pcb, AntennaKind::ChipSmt, AntennaKind::CoaxLaunch, AntennaKind::StampedPifa,
                   AntennaKind::Fpc, AntennaKind::Lds, AntennaKind::ExternalWire}) {
        auto a = sample(k);
        a.bands.push_back({"high", 5100000000, 5800000000, {}, 1.8, {}, Pol::Linear, {}, {}, {}});
        a.hosts.push_back({"bare", AntennaState::FreeSpace, input_sha256("bare"), a.hosts[0].cable_sha256});
        a.matching_sites = {"L3", "C2"};
        const auto json = format_antenna_intent_json(a);
        const auto copy = parse_antenna_intent_json(" \n" + json);
        CHECK(copy.kind == k);
        CHECK(copy.document == a.document);
        CHECK(copy.bands.front().f_max_hz == 5800000000);
        CHECK_FALSE(copy.bands.front().max_s11_db);
        CHECK(format_antenna_intent_json(copy) == json);
        std::swap(a.bands[0], a.bands[1]);
        std::swap(a.hosts[0], a.hosts[1]);
        CHECK(format_antenna_intent_json(a) == json);
        std::swap(a.matching_sites[0], a.matching_sites[1]);
        CHECK(format_antenna_intent_json(a) != json);
    }
}

TEST_CASE("Antenna schema rejects missing, ambiguous or invented input", "[antenna_intent]") {
    auto a = sample();
    auto& b = a.bands.front();
    SECTION("unsupported version") { a.schema_version = 2; }
    SECTION("unknown radiator") { a.kind = AntennaKind::Unknown; }
    SECTION("unknown policy") { a.keepout = static_cast<AntennaKeepout>(45); }
    SECTION("bad digest") { a.board_sha256 = std::string(64, 'G'); }
    SECTION("short digest") { a.feed_sha256 = "0123"; }
    SECTION("unspecified return") { a.return_path.net.clear(); }
    SECTION("shorted return") { a.return_path.net = a.feed.net; }
    SECTION("same pin") { a.return_path.pin = a.feed.pin; }
    SECTION("empty volume") { a.allowed_um = {}; }
    SECTION("blank reference plane") { a.reference_plane = "  "; }
    SECTION("invalid UTF-8") { a.document = "\xff"; }
    SECTION("control character") { a.revision = "a\tb"; }
    SECTION("infinite impedance") { a.impedance_ohm = std::numeric_limits<double>::infinity(); }
    SECTION("nonpositive impedance") { a.impedance_ohm = 0; }
    SECTION("duplicate site") { a.matching_sites = {"L1", "L1"}; }
    SECTION("empty band set") { a.bands.clear(); }
    SECTION("duplicate band") { a.bands.push_back(b); }
    SECTION("duplicate host") { a.hosts.push_back(a.hosts[0]); }
    SECTION("absent cable") { a.kind = AntennaKind::CoaxLaunch; }
    SECTION("empty band") { b.f_min_hz = b.f_max_hz; }
    SECTION("outside model") { b.f_max_hz = a.model_max_hz + 1; }
    SECTION("no match limit") { b.max_vswr.reset(); b.max_s11_db.reset(); }
    SECTION("positive S11") { b.max_s11_db = 10; }
    SECTION("VSWR below unity") { b.max_vswr = 0.99; }
    SECTION("efficiency in percent") { b.min_total_efficiency = 65; }
    SECTION("negative axial ratio") { b.max_axial_ratio_db = -1; }
    SECTION("linear with axial ratio") { b.polarization = Pol::Linear; }
    SECTION("missing group") { b.mimo_group.reset(); }
    SECTION("impossible correlation") { b.max_ecc = 1.1; }
    REQUIRE_THROWS_AS(format_antenna_intent_json(a), std::invalid_argument);
}

TEST_CASE("Closed antenna JSON rejects extra keys and type coercion", "[antenna_intent]") {
    const auto json = format_antenna_intent_json(sample());
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"\"id\":", "\"id\":\"dup\",\"id\":"}, {"\"pin\":", "\"extra\":1,\"pin\":"},
             {"\"ground\":", "\"oops\":"}, {"\"Pcb\"", "\"fabricated\""}, {"2400000000", "2.4e9"},
             {"\"ANT1\"", "null"}, {"\"impedance_ohm\":50", "\"impedance_ohm\":\"50\""},
             {"\"matching_sites\":[]", "\"matching_sites\":{}"}, {"\"feed\":{", "\"feed\":null,\"x\":{"}}) {
        auto bad = json;
        bad.replace(bad.find(from), from.size(), to);
        REQUIRE_THROWS_AS(parse_antenna_intent_json(bad), std::invalid_argument);
    }
    REQUIRE_THROWS_AS(parse_antenna_intent_json(json + "[]"), std::invalid_argument);
}

TEST_CASE("Only measured whole-band observables qualify an installed antenna", "[antenna_intent]") {
    const auto a = sample();
    AntennaEvidenceLedger ledger;
    CHECK_FALSE(ledger.certified(a));
    for (auto method : {Method::Analytical, Method::FullWaveEm}) {
        ledger.append(a, "low", "case", method, measured(), "prediction");
        CHECK_FALSE(ledger.certified(a));
    }
    const auto match = AntennaObservation{-10, 2, {}, {}, {}, {}};
    ledger.append(a, "low", "case", Method::VnaMeasured, match, "network");
    CHECK_FALSE(ledger.certified(a));
    auto ota = measured();
    ota.s11_db.reset();
    ota.vswr.reset();
    ledger.append(a, "low", "case", Method::OtaChamber, ota, "radiation");
    CHECK(ledger.certified(a));
    const auto json = ledger.json();
    auto copy = AntennaEvidenceLedger::from_json(json);
    REQUIRE(copy.records().size() == 4);
    CHECK(copy.records()[2].artifact_sha256 == input_sha256("network"));
    CHECK(copy.certified(a));
    CHECK(copy.json() == json);
    CHECK_THROWS_AS(copy.append(a, "low", "case", Method::VnaMeasured, ota, "vna"), std::invalid_argument);
    CHECK_THROWS_AS(copy.append(a, "low", "case", Method::OtaChamber, {}, "empty"), std::invalid_argument);
    CHECK_THROWS_AS(copy.append(a, "low", "case", Method::OtaChamber, ota, ""), std::invalid_argument);
    CHECK_THROWS_AS(copy.append(a, "low", "absent", Method::OtaChamber, ota, "x"), std::invalid_argument);
    CHECK(copy.json() == json);
    for (const auto& key : {"network", "radiation"}) {
        auto bad = json;
        bad.replace(bad.find(input_sha256(key)), 64, input_sha256("different"));
        CHECK_THROWS_AS(AntennaEvidenceLedger::from_json(bad), std::invalid_argument);
    }
    auto bad = json;
    bad.replace(bad.find("0.6"), 3, "0.7");
    CHECK_THROWS_AS(AntennaEvidenceLedger::from_json(bad), std::invalid_argument);
    auto empty = AntennaEvidenceLedger{}.json();
    CHECK(AntennaEvidenceLedger::from_json(empty).records().empty());
    empty.replace(empty.find('1'), 1, "2");
    CHECK_THROWS_AS(AntennaEvidenceLedger::from_json(empty), std::invalid_argument);
    auto truncated = json;
    const auto last = truncated.rfind(",{\"band_id\"");
    REQUIRE(last != std::string::npos);
    truncated.erase(last, truncated.find(']', last) - last);
    CHECK_THROWS_AS(AntennaEvidenceLedger::from_json(truncated), std::invalid_argument);
}

TEST_CASE("A passing result cannot hide a contradictory measurement", "[antenna_intent]") {
    const auto a = sample();
    auto o = measured();
    SECTION("reflection") { o.s11_db = -9.99; }
    SECTION("standing wave") { o.vswr = 2.01; }
    SECTION("efficiency") { o.total_efficiency = 0.59; }
    SECTION("opposite hand") { o.polarization = Pol::LHCP; }
    SECTION("axial ratio") { o.axial_ratio_db = 3.01; }
    SECTION("correlation") { o.ecc = 0.26; }
    AntennaEvidenceLedger ledger;
    ledger.append(a, "low", "case", Method::OtaChamber, o, "outside limit");
    qualify(ledger, a);
    CHECK_FALSE(ledger.certified(a));
}

TEST_CASE("Changing a shared RF input invalidates all evidence until refreshed", "[antenna_intent]") {
    auto a = sample(AntennaKind::CoaxLaunch);
    AntennaEvidenceLedger ledger;
    qualify(ledger, a);
    const auto original = ledger.json();
    const auto change = input_sha256("edited");
    SECTION("board and fills") { a.board_sha256 = change; }
    SECTION("stackup") { a.stackup_sha256 = change; }
    SECTION("feed") { a.feed_sha256 = change; }
    SECTION("return") { a.return_path.net = "GND2"; }
    SECTION("reference plane") { a.reference_plane = "connector"; }
    SECTION("matching population") { a.matching_sites = {"L3"}; }
    SECTION("radiator") { a.radiator_id = "assembly-3"; }
    SECTION("drawing") { a.revision = "D"; }
    SECTION("band edge") { ++a.bands[0].f_min_hz; }
    SECTION("band limit") { a.bands[0].max_ecc = 0.5; }
    SECTION("cable") { a.hosts[0].cable_sha256 = change; }
    SECTION("enclosure") { a.hosts[0].enclosure_sha256 = change; }
    SECTION("pose") { a.hosts[0].state = AntennaState::HandHeld; }
    CHECK(ledger.stale(0, a));
    CHECK_FALSE(ledger.certified(a));
    CHECK(ledger.json() == original);
    qualify(ledger, a);
    CHECK(ledger.stale(0, a));
    CHECK_FALSE(ledger.stale(1, a));
    CHECK(ledger.certified(a));
    CHECK(ledger.records()[0].record_sha256 != ledger.records()[1].record_sha256);
}

TEST_CASE("Only affected band and host pairs go stale", "[antenna_intent]") {
    auto a = sample();
    a.hosts.push_back({"hand", AntennaState::HandHeld, input_sha256("hand"), {}});
    a.bands.push_back({"high", 5100000000, 5800000000, -10, {}, {}, Pol::RHCP, {}, {}, {}});
    AntennaEvidenceLedger ledger;
    for (const auto& b : a.bands) {
        for (const auto& h : a.hosts) {
            CHECK_FALSE(ledger.certified(a));
            ledger.append(a, b.id, h.id, Method::OtaChamber, measured(), b.id + h.id);
        }
    }
    REQUIRE(ledger.certified(a));
    ++a.bands[0].f_min_hz;
    a.hosts[0].enclosure_sha256 = input_sha256("different");
    for (std::size_t i = 0; i < 4; ++i) CHECK(ledger.stale(i, a) == (i != 3));
    CHECK_FALSE(ledger.certified(a));
    a.hosts.erase(a.hosts.begin());
    a.bands.erase(a.bands.begin());
    CHECK(ledger.stale(0, a));
    CHECK(ledger.certified(a));
}

TEST_CASE("Manual and prompted installation share a checked, reversible preview", "[antenna_intent]") {
    for (auto kind : {AntennaKind::Pcb, AntennaKind::CoaxLaunch}) {
        auto a = sample(kind);
        const auto other = a;
        auto next = a;
        if (kind == AntennaKind::CoaxLaunch) next.hosts[0].cable_sha256 = input_sha256("longer");
        else ++next.bands[0].f_min_hz;
        const auto pcb = read_kicad_pcb(board());
        const auto pins = schematic();
        const auto prompt = compile_antenna_prompt({"ANT1"}, {next});
        const AntennaPreview manual(a, next, pins, pcb), prompted(a, prompt, pins, pcb);
        CHECK(format_antenna_intent_json(manual.proposed()) == format_antenna_intent_json(prompted.proposed()));
        AntennaEvidenceLedger ledger;
        qualify(ledger, a);
        REQUIRE_FALSE(prompted.apply(a, false));
        CHECK(ledger.certified(a));
        REQUIRE(prompted.apply(a, true));
        CHECK_FALSE(manual.apply(a, true));
        CHECK_FALSE(ledger.certified(a));
        CHECK(ledger.certified(other));
        REQUIRE(prompted.undo(a));
        CHECK_FALSE(prompted.undo(a));
        CHECK(ledger.certified(a));
        CHECK(format_antenna_intent_json(a) == format_antenna_intent_json(other));
    }
}

TEST_CASE("Prompt and preview reject ambiguous sources and unknown roles", "[antenna_intent]") {
    const auto a = sample();
    CHECK_THROWS_AS(compile_antenna_prompt({"ANT1", false}, {a}), std::invalid_argument);
    CHECK_THROWS_AS(compile_antenna_prompt({"ANT1"}, {a, a}), std::invalid_argument);
    CHECK_THROWS_AS(compile_antenna_prompt({"ANT2"}, {a}), std::invalid_argument);
    auto next = a;
    auto pcb = read_kicad_pcb(board());
    auto pins = schematic();
    SECTION("another antenna") { next.id = "ANT2"; }
    SECTION("wrong board") { next.board_sha256 = input_sha256("another board"); }
    SECTION("wrong part") { next.footprint_id = "Other"; }
    SECTION("ambiguous part") { pcb.footprints.push_back(pcb.footprints[0]); }
    SECTION("unfitted") { pcb.footprints[0].dnp = true; }
    SECTION("missing feed") { pcb.footprints[0].pads.erase(pcb.footprints[0].pads.begin()); }
    SECTION("ambiguous pad") { pcb.footprints[0].pads.push_back(pcb.footprints[0].pads[0]); }
    SECTION("bad return") { pins.pins.at({"A1", "2"}).pinfunction = "NC"; }
    SECTION("wrong role") { pins.pins.at({"A1", "1"}).pinfunction = "GND"; }
    SECTION("missing schematic pin") { pins.pins.clear(); }
    SECTION("nonexistent match") { next.matching_sites = {"C15"}; }
    CHECK_THROWS_AS(AntennaPreview(a, next, pins, pcb), std::invalid_argument);
}

TEST_CASE("Schematic and layout properties preserve historical evidence", "[antenna_intent]") {
    for (auto kind : {AntennaKind::Pcb, AntennaKind::CoaxLaunch}) {
        AntennaInstallation installation{sample(kind), {}};
        qualify(installation.ledger, installation.intent);
        ++installation.intent.bands[0].f_min_hz;
        const auto property = format_antenna_property(installation, true);
        const auto symbol = parse_kicad_sexpr("(symbol (property \"Reference\" \"A1\") " + property + ")");
        const auto from_symbol = read_antenna_property(symbol);
        const auto layout = board(format_antenna_property(from_symbol, false));
        CHECK(antenna_board_sha256(layout) == installation.intent.board_sha256);
        const auto pcb = read_kicad_pcb(layout);
        REQUIRE(pcb.root.find("footprint"));
        const auto result = read_antenna_property(*pcb.root.find("footprint"));
        CHECK(result.ledger.stale(0, result.intent));
        CHECK_FALSE(result.ledger.certified(result.intent));
        CHECK(format_antenna_property(result, true) == property);
        const auto wrong = parse_kicad_sexpr("(symbol (property \"Reference\" \"A2\") " + property + ")");
        CHECK_THROWS_AS(read_antenna_property(wrong), std::invalid_argument);
        auto swapped = *pcb.root.find("footprint");
        swapped.items.at(1).atom = "Test:Different";
        CHECK_THROWS_AS(read_antenna_property(swapped), std::invalid_argument);
        CHECK_THROWS_AS(read_antenna_property(pcb.root), std::invalid_argument);
        CHECK_THROWS_AS(read_antenna_property(parse_kicad_sexpr("(symbol)")), std::invalid_argument);
        const auto duplicate = parse_kicad_sexpr("(symbol " + property + property + ")");
        CHECK_THROWS_AS(read_antenna_property(duplicate), std::invalid_argument);
    }
}

TEST_CASE("KiCad refill retains printed and coaxial antenna properties", "[antenna_intent][antenna_live]") {
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL to run KiCad.");
    const auto runner = kicad_zone_runner();
    auto findings = [](const ZoneRefillOutput& result) {
        detail::JsonValue report;
        std::string error;
        REQUIRE(detail::StrictJsonParser(result.drc_json).parse(report, error));
        CHECK(report.obj_val.at("unconnected_items").arr_val.empty());
        std::multiset<std::string> issues;
        for (const auto& v : report.obj_val.at("violations").arr_val)
            issues.insert(v.obj_val.at("severity").str_val + " " + v.obj_val.at("type").str_val);
        return issues;
    };
    const auto baseline = findings(runner({board(), {}, {}}, ZoneCheck::Refill, {}));
    for (auto kind : {AntennaKind::Pcb, AntennaKind::CoaxLaunch}) {
        AntennaInstallation a{sample(kind), {}};
        qualify(a.ledger, a.intent);
        const auto symbol = parse_kicad_sexpr("(symbol (property \"Reference\" \"A1\") " + format_antenna_property(a, true) + ")");
        const auto property = format_antenna_property(read_antenna_property(symbol), false);
        const auto result = runner({board(property), {}, {}}, ZoneCheck::Refill, {});
        CHECK(findings(result) == baseline);
        const auto pcb = read_kicad_pcb(result.board);
        REQUIRE_FALSE(pcb.zones.at(0).filled_polygons.empty());
        REQUIRE(pcb.root.find("footprint"));
        auto loaded = read_antenna_property(*pcb.root.find("footprint"));
        CHECK(format_antenna_property(loaded, false) == property);
        loaded.intent.board_sha256 = antenna_board_sha256(result.board);
        CHECK(loaded.ledger.stale(0, loaded.intent));
        CHECK_FALSE(loaded.ledger.certified(loaded.intent));
        qualify(loaded.ledger, loaded.intent);
        CHECK(loaded.ledger.certified(loaded.intent));
    }
}

}  // namespace
