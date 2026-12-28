// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/board_input.hpp"
#include "kr/prog_recovery_access.hpp"
#include "strict_json.hpp"

#include <array>
#include <limits>
#include <utility>

namespace {
using namespace kr;

const std::array<std::string, 6> signals{"CLK", "DATA", "RETURN", "VREF", "RESET", "AUX"};

KiCadPcb sample(std::string first_layers = "B.Cu B.Mask", int shift = 0,
                std::string extra = {}, std::string height = "3 mm") {
    std::string text = R"((kicad_pcb (version 20260206) (generator "test")
      (layers (0 F.Cu signal) (2 B.Cu signal))
      (variants (variant (name A)) (variant (name B)))
      (net 0 "") (net 7 BOOT0)
      (footprint "L:Key" (layer B.Cu) (at 0 0) (property Reference H1)
        (pad 1 np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers *.Cu *.Mask))
        (pad 2 np_thru_hole circle (at 10 0) (size 1 1) (drill 1) (layers *.Cu *.Mask)))
      (footprint "L:Chip" (layer F.Cu) (at 20 20) (property Reference U1) (property Height "2 mm")
        (fp_rect (start -3 -3) (end 3 3) (layer F.Fab))
        (pad 7 smd rect (at 0 1) (size 1 1) (layers F.Cu F.Mask) (net 7)) )";
    std::string nets, pads;
    for (int i = 0; i < 6; ++i) {
        const auto n = std::to_string(i + 1);
        nets += "(net " + n + " " + signals[i] + ")";
        pads += "(pad " + n + " smd rect (at " + std::to_string(i - 3) +
                " 0) (size 1 1) (layers F.Cu F.Mask F.Paste) (net " + n + "))";
    }
    text.insert(text.find("(footprint"), nets);
    text += pads + R"()
      (footprint "L:Port" (layer F.Cu) (at 30 5) (property Reference J1) (property Height "3 mm")
        (variant (name B) (dnp yes))
        (fp_rect (start -2 -2) (end 2 2) (layer F.Fab)) )" + pads + R"()
      (footprint "L:Part" (layer B.Cu) (at 5 10) (property Reference R1)
        (variant (name A) (dnp yes))
        (fp_rect (start -1 -1) (end 1 1) (layer B.Fab))
        (property Height ")" + height + R"("))
      (footprint "TestPoint:TestPoint_Pad" (layer B.Cu) (at 15 0) (property Reference TP7)
        (pad 1 smd circle (at 0 0) (size 1 1) (layers B.Cu B.Mask) (net 7))))";
    for (int i = 0; i < 6; ++i) {
        const auto n = std::to_string(i + 1);
        text += "(footprint \"TestPoint:TestPoint_Pad\" (layer B.Cu) (at " +
                std::to_string(2 + 3 * (i % 3) + (i ? 0 : shift)) + " " + std::to_string(3 + 3 * (i / 3)) +
                ") (property Reference TP" + n + ") (pad 1 smd circle (at 0 0) (size 1 1) (layers " +
                (i ? "B.Cu B.Mask" : first_layers) + ") (net " + n + ")))";
    }
    return read_kicad_pcb(text + extra + ")");
}

ProgDevice device() {
    ProgDevice d;
    auto& load = d.first_load;
    load.state = ProgState::BareBoard;
    load.side = "B.Cu";
    load.pin_map_source = "Jig \"K\"\nrev. 1";
    load.tolerance_um = 50;
    load.controls.emplace();
    ProgFixture fixture;
    fixture.holes = {{"H1.1", {0, 0}, 400}, {"H1.2", {10000, 0}, 400}};
    fixture.envelopes = {{"latch", {5000, -10000}, {900, 2500}}};
    ProgConnector connector{"J1", {}, {2500, 0}};
    for (int i = 0; i < 6; ++i) {
        const auto n = std::to_string(i + 1);
        load.required[signals[i]] = {n, signals[i]};
        fixture.contacts_um[signals[i]] = {2000. + 3000 * (i % 3), -3000. - 3000 * (i / 3)};
        connector.pins[signals[i]] = n;
    }
    load.access = fixture;
    d.update = load;
    d.update.state = ProgState::Cased;
    d.update.side = "F.Cu";
    d.update.pin_map_source = "Port rev. 2";
    d.update.access = connector;
    d.recovery = d.update;
    d.recovery.controls->push_back({"hold boot", {"7", "BOOT0"}, "B.Cu", "TP7", "1", false, {500, 0}});
    return d;
}

ProgAccessPlan plan() {
    ProgAccessPlan p;
    auto& a = p.variants["A"];
    a.devices["U1"] = device();
    a.openings = std::vector<ProgZone>{{"F.Cu", "USB", {27450, 2450, 32550, 7550}}};
    return p;
}

void expect(const ProgResult& row, ProgStatus status, const std::string& detail = {}) {
    INFO(row.method << " " << row.reason);
    CHECK(row.status == status);
    if (!detail.empty()) CHECK(row.reason.find(detail) != std::string::npos);
}

TEST_CASE("A keyed bottom fixture and fitted port give independent results per assembly", "[prog397]") {
    const auto pcb = sample();
    auto p = plan();
    p.variants["B"] = p.variants.at("A");
    const auto before = input_sha256(pcb.raw_text);
    const auto project = input_sha256(p.project_json);
    const auto report = audit_prog_recovery_access(pcb, p);
    REQUIRE(report.size() == 6);
    CHECK(report[0].variant == "A");
    CHECK(report[0].device == "U1");
    CHECK(report[0].method == "first_load");
    expect(report[0], ProgStatus::Pass);
    expect(report[1], ProgStatus::Pass);
    expect(report[2], ProgStatus::Fail, "Case blocks hold boot");
    CHECK(report[3].variant == "B");
    expect(report[3], ProgStatus::Fail, "R1 blocks latch");
    expect(report[4], ProgStatus::Fail, "J1 is DNP");
    expect(report[5], ProgStatus::Fail, "J1 is DNP");
    const auto access = audit_test_access(pcb);
    for (const auto& net : signals) REQUIRE(access.nets.at(net).targets.size() == 1);

    const auto again = audit_prog_recovery_access(pcb, p);
    const auto json = format_prog_recovery_access_json(report);
    const auto text = format_prog_recovery_access_text(report);
    CHECK(json == format_prog_recovery_access_json(again));
    CHECK(text == format_prog_recovery_access_text(again));
    CHECK(text.find("recovery fail") != std::string::npos);
    CHECK(text.find("update pass") != std::string::npos);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    const auto& rows = root.obj_val.at("methods").arr_val;
    REQUIRE(rows.size() == 6);
    CHECK(rows[0].obj_val.at("pin_map_source").str_val == device().first_load.pin_map_source);
    CHECK(rows[3].obj_val.at("reason").str_val == "R1 blocks latch");
    CHECK(input_sha256(pcb.raw_text) == before);
    CHECK(input_sha256(p.project_json) == project);
    CHECK_FALSE(pcb.footprints.at(2).dnp);
    p.variants.at("A").openings->push_back({"B.Cu", "service", {14000, -1000, 16000, 1000}});
    expect(audit_prog_recovery_access(pcb, p)[2], ProgStatus::Pass);
}

TEST_CASE("Every contact must fit the same keyed rigid pose", "[prog397]") {
    auto p = plan();
    auto& load = p.variants.at("A").devices.at("U1").first_load;
    auto& f = std::get<ProgFixture>(load.access);
    auto check = [&](const KiCadPcb& pcb) { return audit_prog_recovery_access(pcb, p).front(); };
    SECTION("One displaced pad still passes the individual probe check") {
        const auto pcb = sample("B.Cu B.Mask", -1);
        const auto r = audit_test_access(pcb);
        for (const auto& net : signals) REQUIRE(r.nets.at(net).targets.size() == 1);
        expect(check(pcb), ProgStatus::Fail, "CLK");
    }
    SECTION("The wrong handedness is not a second pose") {
        for (auto& entry : f.contacts_um) entry.second.y *= -1;
        expect(check(sample()), ProgStatus::Fail, "AUX");
    }
    SECTION("Exchanged clock and data") {
        std::swap(f.contacts_um.at("CLK"), f.contacts_um.at("DATA"));
        expect(check(sample()), ProgStatus::Fail, "CLK");
    }
    SECTION("A loose tolerance still requires the contact to land on copper") {
        load.tolerance_um = 600;
        f.contacts_um.at("CLK").x += 501;
        expect(check(sample()), ProgStatus::Fail, "TP1.1");
    }
    SECTION("Rotation of the entire local frame keeps the pose") {
        f.holes[1].at_um = {0, 10000};
        for (auto& [name, pos] : f.contacts_um) pos = {-pos.y, pos.x};
        f.envelopes[0].at_um = {10000, 5000};
        expect(check(sample()), ProgStatus::Pass);
    }
    SECTION("Mask, unknown pad shape, paste, wrong side and no-probe rule") {
        expect(check(sample("B.Cu")), ProgStatus::Fail, "CLK");
        auto pcb = sample();
        pcb.footprints.at(5).pads[0].pad_shape = "custom";
        expect(check(pcb), ProgStatus::Incomplete, "Unknown mask");
        expect(check(sample("B.Cu B.Mask B.Paste")), ProgStatus::Fail, "TP1.1");
        p.profile.side = "F.Cu";
        expect(check(sample()), ProgStatus::Incomplete, "face");
        p.profile.side = "Both";
        p.do_not_probe.insert("RETURN");
        expect(check(sample()), ProgStatus::Fail, "RETURN");
    }
    SECTION("The reference and return are mandatory contacts") {
        f.contacts_um.erase("VREF");
        expect(check(sample()), ProgStatus::Incomplete, "VREF");
        load.required.erase("VREF");
        load.required.erase("RETURN");
        expect(check(sample()), ProgStatus::Incomplete, "Unmapped");
    }
    SECTION("The keyed peg must fit with no obstruction") {
        f.holes[1].at_um.x += 51;
        expect(check(sample()), ProgStatus::Fail, "H1.2");
        f.holes[1].at_um.x -= 51;
        f.holes[1].peg_radius_um = 501;
        expect(check(sample()), ProgStatus::Fail, "H1.2");
        f.holes[1].peg_radius_um = 400;
        p.variants.at("A").keepouts.push_back({"B.Cu", "clamp", {-500, -500, 500, 500}});
        expect(check(sample()), ProgStatus::Fail, "clamp blocks H1.1");
        p.variants.at("A").keepouts.clear();
        expect(check(sample()), ProgStatus::Pass);
    }
    SECTION("Unknown alignment and unsupported dimensions cannot pass") {
        auto pcb = sample();
        pcb.footprints[0].pads[0].drill_um = 0;
        expect(check(pcb), ProgStatus::Incomplete, "hole dimensions");
        pcb.footprints[0].pads[0].drill_is_oval = true;
        expect(check(pcb), ProgStatus::Incomplete, "slotted");
        f.holes[1].at_um.x = 0;
        expect(check(sample()), ProgStatus::Incomplete, "Coincident");
        f.holes[1].id = "H1.1";
        expect(check(sample()), ProgStatus::Fail, "H1.1");
        f.holes[1].id = "H1.7";
        expect(check(sample()), ProgStatus::Incomplete, "H1.7");
        f.holes.clear();
        expect(check(sample()), ProgStatus::Incomplete, "key");
    }
}

TEST_CASE("A port does not require exposed pads and must match the device", "[prog397]") {
    auto p = plan();
    auto& a = p.variants.at("A");
    auto& update = a.devices.at("U1").update;
    auto& c = std::get<ProgConnector>(update.access);
    p.do_not_probe = {signals.begin(), signals.end()};
    auto check = [&] { return audit_prog_recovery_access(sample(), p).at(1); };
    expect(check(), ProgStatus::Pass);
    SECTION("Port and device pin maps") {
        std::swap(c.pins.at("CLK"), c.pins.at("DATA"));
        expect(check(), ProgStatus::Fail, "J1.2");
        update.required.at("CLK").net = "DATA";
        expect(check(), ProgStatus::Fail, "U1.1");
        update.required.at("CLK").net = "CLK";
        c.pins.erase("CLK");
        expect(check(), ProgStatus::Incomplete, "CLK");
        c.pins["CLK"] = "6";
        expect(check(), ProgStatus::Incomplete, "Repeated");
    }
    SECTION("Mating clearance includes tolerance") {
        a.openings->front().box_um.x0 += 1;
        expect(check(), ProgStatus::Fail, "Case blocks J1");
        a.openings.reset();
        expect(check(), ProgStatus::Incomplete, "case");
        update.state = ProgState::BareBoard;
        a.keepouts.push_back({"F.Cu", "rib", {32549, 4500, 33000, 5500}});
        expect(check(), ProgStatus::Fail, "rib");
        a.keepouts.clear();
        c.plug.radius_um = -1;
        expect(check(), ProgStatus::Incomplete, "dimensions");
    }
    SECTION("Missing part, wrong face, unsupported profile") {
        c.reference = "J3";
        expect(check(), ProgStatus::Incomplete, "J3");
        c.reference = "J1";
        update.side = "B.Cu";
        expect(check(), ProgStatus::Fail, "wrong face");
        p.profile.min_pitch_um = 0;
        expect(audit_prog_recovery_access(sample(), p)[0], ProgStatus::Incomplete, "fixture");
    }
}

TEST_CASE("BOOT0 never supplies a method and only an explicit declaration means unused", "[prog397]") {
    auto p = plan();
    auto& d = p.variants.at("A").devices.at("U1");
    d = {};
    d.update.access = ProgUnused{};
    const auto rows = audit_prog_recovery_access(sample(), p);
    expect(rows[0], ProgStatus::Incomplete, "missing_data");
    expect(rows[1], ProgStatus::DeclaredUnused);
    expect(rows[2], ProgStatus::Incomplete, "missing_data");
    CHECK(format_prog_recovery_access_json(rows).find("declared_unused") != std::string::npos);
    CHECK(format_prog_recovery_access_text(rows).find("incomplete") != std::string::npos);
    d = device();
    auto check = [&] { return audit_prog_recovery_access(sample(), p).front(); };
    d.first_load.controls.reset();
    expect(check(), ProgStatus::Incomplete, "control");
    d.first_load.pin_map_source.clear();
    expect(check(), ProgStatus::Incomplete, "source");
    d.first_load.state = ProgState::Unknown;
    expect(check(), ProgStatus::Incomplete, "state");
    p.variants["invalid"] = p.variants.at("A");
    expect(audit_prog_recovery_access(sample(), p)[4], ProgStatus::Incomplete, "Unknown assembly variant");
}

TEST_CASE("A simultaneous button needs a clear path separate from the plug", "[prog397]") {
    auto p = plan();
    auto& r = p.variants.at("A").devices.at("U1").recovery;
    r.state = ProgState::BareBoard;
    r.controls->front() = {"reset", {"7", "BOOT0"}, "F.Cu", "SW1", "1", true, {500, 2000}};
    auto check = [&](int x) {
        const auto pcb = sample("B.Cu B.Mask", 0, "(footprint \"L:Button\" (layer F.Cu) (at " +
            std::to_string(x) + " 5) (property Reference SW1) (property Height \"2 mm\")"
            " (fp_rect (start -0.2 -0.2) (end 0.2 0.2) (layer F.Fab))"
            " (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 7)))");
        return audit_prog_recovery_access(pcb, p).at(2);
    };
    expect(check(35), ProgStatus::Pass);
    expect(check(33), ProgStatus::Fail, "J1 blocks reset");
    expect(check(31), ProgStatus::Fail, "SW1 blocks J1");
    r.controls->front().name.clear();
    expect(check(35), ProgStatus::Incomplete, "control");
}

TEST_CASE("Check latch height only for a fitted obstacle in its path", "[prog397]") {
    auto p = plan();
    p.variants["B"] = p.variants.at("A");
    auto check = [&](std::string h) { return audit_prog_recovery_access(sample("B.Cu B.Mask", 0, {}, h), p).at(3); };
    expect(check("2.45 mm"), ProgStatus::Pass);
    expect(check("2.451 mm"), ProgStatus::Fail, "R1");
    expect(check("unknown"), ProgStatus::Incomplete, "height");
    auto& f = std::get<ProgFixture>(p.variants.at("B").devices.at("U1").first_load.access);
    f.envelopes[0].at_um.y = std::numeric_limits<double>::quiet_NaN();
    expect(check("3 mm"), ProgStatus::Incomplete, "position");
}

TEST_CASE("The selected height field and MPN apply before the latch check", "[prog397]") {
    auto p = plan();
    p.variants["B"] = p.variants.at("A");
    p.heights.parts_mm["short"] = 1.5;
    p.heights.parts_mm["tall"] = 3.0;
    auto check = [&](std::string fields) {
        auto text = sample().raw_text;
        text.insert(text.find("(property Reference R1)"), "(variant (name B) " + fields + ")");
        const auto pcb = read_kicad_pcb(text);
        const auto rows = audit_prog_recovery_access(pcb, p);
        expect(rows[0], ProgStatus::Pass);
        return rows.at(3);
    };
    expect(check("(field (name Height) (value 2))"), ProgStatus::Pass);
    expect(check("(field (name Height) (value \"\")) (field (name MPN) (value short))"), ProgStatus::Pass);
    expect(check("(field (name Height) (value \"\")) (field (name MPN) (value tall))"), ProgStatus::Fail, "R1");
}

TEST_CASE("Missing evidence affects only methods that use it", "[prog397]") {
    auto p = plan();
    auto& a = p.variants.at("A");
    auto& d = a.devices.at("U1");
    d.first_load.required.at("CLK").device_pin = "9";
    d.recovery.controls->front().pin = "9";
    auto rows = audit_prog_recovery_access(sample(), p);
    expect(rows[0], ProgStatus::Incomplete, "U1.9");
    expect(rows[1], ProgStatus::Pass);
    expect(rows[2], ProgStatus::Incomplete, "TP7.9");
    a.openings->front().box_um = {};
    expect(audit_prog_recovery_access(sample(), p)[1], ProgStatus::Incomplete, "opening");
    auto pcb = sample();
    pcb.footprints[0].reference = "U1";
    expect(audit_prog_recovery_access(pcb, p)[1], ProgStatus::Incomplete, "ambiguous");
    const auto unknown = sample("B.Cu B.Mask", 0,
        "(footprint \"L:Part\" (layer F.Cu) (at 30 5) (property Reference C1))");
    expect(audit_prog_recovery_access(unknown, plan())[1], ProgStatus::Incomplete, "C1");
}

}  // namespace
