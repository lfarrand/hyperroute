// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/tooling_fixture_replay.hpp"

#include "kr/stencil_tooling.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <utility>

namespace {
using namespace kr;
using F = ReuseFailure;

struct Revision {
    ExistingFoil foil;
    RevisedPasteFace face;
    DrilledPlate plate;
    RevisedFixture board;

    Revision() {
        foil.side = face.side = "F.Cu";
        foil.registration = plate.registration = {{0}, Vec2{20, 20}};
        foil.offsets_um = {{0, 0}};
        foil.thickness_um = 100;
        foil.fiducial_limit_um = Vec2{20, 20};
        foil.fiducials_um = face.fiducials_um = {{"L", {-1000, 0}}, {"R", {5000, 0}}};
        foil.apertures = {{"U1.1", "A", {-200, -100, 200, 100}, 1},
                          {"U1.2", "B", {3800, -100, 4200, 100}, 1}};
        face.lands = {{"U1.1", {"A", {-250, -150, 250, 150}, PasteUse::Required}},
                      {"U1.2", {"B", {3750, -150, 4250, 150}, PasteUse::Required}}};

        plate.offset_um = Vec2{};
        plate.gap_um = 3000;
        plate.z_tolerance_um = 50;
        plate.original.fixture_pins = 2;
        plate.original.contacts = {{"A", "TP1", "B.Cu", {0, 1000}, 800, ContactKind::TestPad, "", 1},
                                   {"B", "TP2", "B.Cu", {4000, 1000}, 800, ContactKind::TestPad, "", 2}};
        auto& step = plate.original.steps.emplace_back();
        step.operation = "isolation";
        step.from = "A";
        step.to = "B";
        step.unit = "ohm";
        step.minimum = 10;
        step.connections = {{0, 1}, {1, 2}};
        plate.probes[1] = plate.probes[2] = {100, 300, 3500, 450, 550};
        board.program = plate.original;
        board.exposed_radius_um = {{"TP1", 400}, {"TP2", 400}};
        board.parts.emplace();
    }

    ToolDecision paste() const { return replay_foil(foil, face); }
    ToolDecision test() const { return replay_fixture(plate, board); }
};

TEST_CASE("Replay uses plotted rectangles and the original ICT program", "[tooling_fixture_replay]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator test)
      (layers (0 F.Cu signal) (31 B.Cu signal) (35 F.Paste user) (38 B.Mask user))
      (net 1 A) (net 2 B)
      (gr_rect (start 0 0) (end 40 40) (layer Edge.Cuts) (width 0.1))
      (footprint IC (layer F.Cu) (at 10 10) (property Reference U1)
        (pad 1 smd rect (at 0 0) (size 1 1) (layers F.Cu F.Paste) (net 1))
        (pad 2 smd rect (at 4 0) (size 1 1) (layers F.Cu F.Paste) (net 2)))
      (footprint Test (layer B.Cu) (at 10 20) (property Reference TP1)
        (pad 1 smd circle (at 0 0) (size 1 1) (layers B.Cu B.Mask) (net 1)))
      (footprint Test (layer B.Cu) (at 14 20) (property Reference TP2)
        (pad 1 smd circle (at 0 0) (size 1 1) (layers B.Cu B.Mask) (net 2)))))");
    StencilProcess process;
    process.evidence = "Coupon A";
    process.foil_um = 100;
    const auto plot = StencilToolingGenerator::generate(pcb, process);
    REQUIRE(plot.ready());
    REQUIRE(plot.openings.size() == 2);
    Revision r;
    r.foil.fiducials_um = r.face.fiducials_um = {{"L", {2000, 2000}}, {"R", {38000, 2000}}};
    r.foil.apertures.clear();
    r.face.lands.clear();
    for (const auto& opening : plot.openings) {
        const auto& fp = pcb.footprints.at(opening.source.footprint);
        const auto& pad = fp.pads.at(opening.source.pad);
        REQUIRE(opening.foil_um == r.foil.thickness_um);
        REQUIRE(pad.pad_shape == "rect");
        REQUIRE(pad.rotation_deg == 0);
        const auto site = fp.reference + "." + pad.pad_number;
        r.foil.apertures.push_back({site, pad.net_name, opening.image.bbox(), 0.95});
        r.face.lands[site] = {pad.net_name, pad.copper_shape_world().bbox(), PasteUse::Required};
    }
    TestProgramProfile profile;
    profile.isolation_pairs = {{"A", "B"}};
    r.plate.original = ElectricalTestProgramGenerator::generate(pcb, profile);
    r.board.program = r.plate.original;
    r.board.exposed_radius_um = {{"TP1.1", 500}, {"TP2.1", 500}};
    r.board.parts->push_back({"U1", "F.Cu", {9000, 9000, 15000, 11000}, 1200});
    const auto before = r.plate.original.json();
    REQUIRE(r.paste().reusable());
    REQUIRE(r.test().reusable());
    const auto contact = r.board.program.steps.at(0).connections.at(0).contact;
    r.board.program.contacts.at(contact).position_um.x += 500;
    CHECK(r.test().failure == F::Contact);
    CHECK(r.plate.original.json() == before);
    CHECK(r.paste().reusable());
}

TEST_CASE("One setup keeps both tools unchanged", "[tooling_fixture_replay]") {
    const Revision r;
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& result : {r.paste(), r.test()}) {
            REQUIRE(result.reusable());
            REQUIRE(result.setup);
            CHECK(result.setup->degrees == 0);
            CHECK(result.setup->offset_um.x == 0);
            CHECK(result.setup->offset_um.y == 0);
        }
    }
    CHECK(r.foil.apertures[1].bounds_um.x0 == 3800);
    CHECK(r.foil.thickness_um == 100);
    CHECK(r.foil.fiducials_um.at("R").x == 5000);
    CHECK(r.plate.original.contacts[1].position_um.x == 4000);
    CHECK(r.plate.original.steps[0].connections[1].channel == 2);
    CHECK(r.plate.probes.at(2).tip_radius_um == 100);
}

TEST_CASE("Only a permitted quarter turn can register the whole tool", "[tooling_fixture_replay]") {
    for (int d : {90, 180, 270}) {
        CAPTURE(d);
        Revision r;
        const Vec2 shift{7800, 900};
        const auto move = [=](Vec2 p) {
            if (d == 90) return Vec2{-p.y, p.x} + shift;
            if (d == 180) return Vec2{-p.x, -p.y} + shift;
            return Vec2{p.y, -p.x} + shift;
        };
        for (auto& [id, p] : r.face.fiducials_um) p = move(p);
        for (auto& [id, pad] : r.face.lands) {
            const auto [x0, y0, x1, y1] = pad.copper_um;
            pad.copper_um = {};
            pad.copper_um.add(move({x0, y0}));
            pad.copper_um.add(move({x1, y1}));
        }
        for (auto& c : r.board.program.contacts) c.position_um = move(c.position_um);
        r.foil.offsets_um.push_back(shift);
        r.plate.offset_um = shift;
        CHECK(r.paste().failure == F::Fiducial);
        CHECK(r.test().failure == F::Contact);
        r.foil.registration.degrees.insert(d);
        r.plate.registration.degrees.insert(d);
        for (const auto& result : {r.paste(), r.test()}) {
            REQUIRE(result.reusable());
            REQUIRE(result.setup);
            CHECK(result.setup->degrees == d);
            CHECK(result.setup->offset_um.x == shift.x);
            CHECK(result.setup->offset_um.y == shift.y);
        }
        CHECK(r.plate.original.contacts[0].position_um.y == 1000);
        CHECK(r.foil.apertures[0].bounds_um.x0 == -200);
    }
}

TEST_CASE("The last common offset fails at the second aperture", "[tooling_fixture_replay]") {
    Revision r;
    r.foil.fiducial_limit_um = Vec2{150, 20};
    r.face.lands.at("U1.1").copper_um = {-150, -150, 350, 150};
    r.face.lands.at("U1.2").copper_um = {3650, -150, 4150, 150};
    r.foil.offsets_um = {{-100, 0}, {100, 0}};
    const auto both = r.paste();
    CHECK(both.failure == F::Coverage);
    CHECK(both.aperture == 1);
    CHECK(both.subject == "U1.2");
    REQUIRE(both.setup);
    CHECK(both.setup->offset_um.x == 100);
    for (int i : {0, 1}) {
        auto single = r;
        single.face.lands.erase(single.foil.apertures[i].site);
        single.foil.apertures.erase(single.foil.apertures.begin() + i);
        const auto result = single.paste();
        REQUIRE(result.reusable());
        CHECK(result.setup->offset_um.x == (i ? 100 : -100));
    }
}

TEST_CASE("Nominal coverage and contact do not prove tolerance", "[tooling_fixture_replay]") {
    Revision r;
    r.face.lands.at("U1.1").copper_um = {-190, -100, 210, 100};
    r.foil.apertures[0].min_overlap = 0.9;
    r.board.program.contacts[1].position_um.x += 280;
    const auto paste = r.paste();
    CHECK(paste.failure == F::Coverage);
    CHECK(paste.aperture == 0);
    CHECK(paste.error_um.x == -20);
    CHECK(paste.error_um.y == -20);
    const auto pin = r.test();
    CHECK(pin.failure == F::Contact);
    CHECK(pin.pin == 2);
    CHECK(pin.error_um.x == -20);
    CHECK(pin.error_um.y == -20);
    r.plate.registration.tolerance_um = r.foil.registration.tolerance_um = Vec2{};
    CHECK(r.paste().reusable());
    CHECK(r.test().reusable());
    r.board.program.contacts[1].position_um.x += 100;
    CHECK(r.test().failure == F::Contact);
    r.plate.offset_um = Vec2{380, 0};
    CHECK(r.test().pin == 1);
    CHECK(r.test().failure == F::Contact);
}

TEST_CASE("A forbidden deposit can occur strictly inside the box", "[tooling_fixture_replay]") {
    Revision r;
    r.foil.apertures[0].bounds_um = {-5, -5, 5, 5};
    r.face.keepouts_um["K"] = {9, 6, 11, 8};
    for (const auto& e : {Vec2{}, Vec2{-20, -20}, Vec2{-20, 20}, Vec2{20, -20}, Vec2{20, 20}}) {
        auto sample = r;
        sample.foil.registration.tolerance_um = Vec2{};
        sample.foil.offsets_um = {e};
        REQUIRE(sample.paste().reusable());
    }
    const auto out = r.paste();
    CHECK(out.failure == F::ForbiddenPaste);
    CHECK(out.subject == "K");
    CHECK(out.aperture == 0);
    CHECK(out.error_um.x == 10);
    CHECK(out.error_um.y == 7);
    CHECK(r.test().reusable());
}

TEST_CASE("The deposit must clear adjacent pads at the limit", "[tooling_fixture_replay]") {
    Revision r;
    r.foil.apertures[0].min_overlap = 0.94;
    r.face.lands.at("U1.1").copper_um.x1 = 200;
    auto& other = r.face.lands["R1.1"];
    other = {"C", {219, -100, 500, 100}, PasteUse::Unfitted};
    for (const auto use : {PasteUse::Unfitted, PasteUse::NoPaste}) {
        other.paste = use;
        const auto out = r.paste();
        CHECK(out.failure == F::ForbiddenPaste);
        CHECK(out.subject == "R1.1");
        CHECK(out.error_um.x == 20);
    }
    other.net = "A";
    CHECK(r.paste().failure == F::ForbiddenPaste);
    other.copper_um.x0 = 221;
    CHECK(r.paste().reusable());
    other.paste = PasteUse::Required;
    CHECK(r.paste().failure == F::Mapping);
}

TEST_CASE("Missing sites and changed nets cannot carry tool identity", "[tooling_fixture_replay]") {
    Revision r;
    r.face.lands.at("U1.1").net = "new";
    CHECK(r.paste().failure == F::Mapping);
    CHECK(r.test().reusable());
    r.face.lands.at("U1.1").net = "A";
    r.board.program.contacts[1].net = "new";
    CHECK(r.test().failure == F::Mapping);
    CHECK(r.test().pin == 2);
    CHECK(r.paste().reusable());
    r.face.lands.at("U1.1").paste = PasteUse::Unfitted;
    CHECK(r.paste().failure == F::ForbiddenPaste);
    r.face.lands.erase("U1.1");
    CHECK(r.paste().failure == F::Mapping);
    r.board.program.contacts.pop_back();
    CHECK(r.test().failure == F::Mapping);
    CHECK(r.test().pin == 2);
    CHECK(r.test().subject == "TP2");
}

TEST_CASE("The fixture keeps the original checks and switched channels", "[tooling_fixture_replay]") {
    Revision r;
    auto& program = r.board.program;
    auto& step = program.steps[0];
    SECTION("Channel swap") {
        std::swap(step.connections[0].channel, step.connections[1].channel);
        const auto out = r.test();
        CHECK(out.failure == F::Channel);
        CHECK(out.check == 0);
        CHECK(out.pin == 1);
        CHECK(out.subject == "TP1");
        CHECK(out.expected_channel == 1);
        CHECK(out.actual_channel == 2);
        CHECK(r.plate.original.steps[0].connections[0].channel == 1);
    }
    SECTION("Contact order changes without a wiring change") {
        std::swap(program.contacts[0], program.contacts[1]);
        CHECK(r.test().failure == F::Channel);
        CHECK(r.test().actual_pin == 2);
        std::swap(step.connections[0].contact, step.connections[1].contact);
        CHECK(r.test().reusable());
    }
    SECTION("A later check is missing") {
        auto later = step;
        later.operation = "pre_power";
        r.plate.original.steps.push_back(later);
        const auto out = r.test();
        CHECK(out.failure == F::LostCheck);
        CHECK(out.check == 1);
        CHECK(out.subject == "pre_power");
    }
    SECTION("The limit or identity changed") {
        step.minimum = 5;
        CHECK(r.test().failure == F::LostCheck);
        step.minimum = 10;
        step.reason = "fixture_change";
        CHECK(r.test().failure == F::LostCheck);
        step.reason.clear();
        step.references = {"R2"};
        CHECK(r.test().failure == F::LostCheck);
        step.references.clear();
        step.connections[0].contact = 2;
        CHECK(r.test().failure == F::LostCheck);
    }
    SECTION("The original check has no valid path") {
        step.connections[1].channel = 1;
        r.plate.original = program;
        CHECK(r.test().failure == F::LostCheck);
        r.plate.original.steps[0].connections[0].contact = 9;
        CHECK(r.test().failure == F::LostCheck);
        r.plate.original.steps.clear();
        CHECK(r.test().failure == F::MissingData);
    }
    SECTION("The guard connection changes") {
        program.fixture_pins = 3;
        program.contacts.push_back({"C", "TP3", "B.Cu", {8000, 1000}, 800, ContactKind::TestPad, "", 3});
        step.connections.push_back({2, 3});
        step.guard_nets = {"C"};
        r.plate.original = program;
        r.plate.probes[3] = r.plate.probes.at(1);
        r.board.exposed_radius_um["TP3"] = 400;
        REQUIRE(r.test().reusable());
        step.connections.back().channel = 4;
        CHECK(r.test().failure == F::Channel);
        CHECK(r.test().pin == 3);
        step.guard_nets.clear();
        CHECK(r.test().failure == F::LostCheck);
    }
    CHECK(r.paste().reusable());
}

TEST_CASE("The plate and each probe must clear fitted parts", "[tooling_fixture_replay]") {
    Revision r;
    auto& parts = *r.board.parts;
    parts.push_back({"J1", "F.Cu", {5000, 2000, 6000, 3000}, 3100});
    REQUIRE(r.test().reusable());
    parts[0].side = "B.Cu";
    parts[0].height_um = 2950;
    auto out = r.test();
    CHECK(out.failure == F::PlateCollision);
    CHECK(out.subject == "J1");
    CHECK(out.gap_error_um == -50);
    parts[0].height_um = 2949;
    CHECK(r.test().reusable());
    parts.push_back({"C1", "B.Cu", {4319, 999, 4500, 1030}, 800});
    out = r.test();
    CHECK(out.failure == F::ProbeCollision);
    CHECK(out.subject == "C1");
    CHECK(out.pin == 2);
    CHECK(out.error_um.x == 20);
    CHECK(out.error_um.y == 0);
    CHECK(r.paste().reusable());
    r.plate.registration.tolerance_um = Vec2{};
    CHECK(r.test().reusable());
}

TEST_CASE("Both ends of the travel range must pass", "[tooling_fixture_replay]") {
    Revision r;
    auto& p = r.plate.probes.at(2);
    p.max_stroke_um = 549;
    CHECK(r.test().failure == F::Stroke);
    CHECK(r.test().gap_error_um == -50);
    CHECK(r.test().pin == 2);
    p.max_stroke_um = 550;
    p.min_stroke_um = 451;
    CHECK(r.test().failure == F::Stroke);
    CHECK(r.test().gap_error_um == 50);
    CHECK(r.paste().reusable());
}

TEST_CASE("Incomplete or invalid metadata prevents reuse", "[tooling_fixture_replay]") {
    Revision r;
    SECTION("Foil data") {
        r.foil.registration.tolerance_um.reset();
        CHECK(r.paste().failure == F::MissingData);
        r.foil.registration.tolerance_um = Vec2{-1, 0};
        CHECK(r.paste().failure == F::MissingData);
        r.foil.registration.tolerance_um = Vec2{};
        r.foil.registration.degrees = {0, 45};
        CHECK(r.paste().failure == F::MissingData);
        r.foil.registration.degrees = {0};
        r.foil.thickness_um = 0;
        CHECK(r.paste().failure == F::MissingData);
    }
    SECTION("Marks") {
        r.face.fiducials_um.erase("L");
        CHECK(r.paste().failure == F::Mapping);
        r.face.fiducials_um["L"] = r.face.fiducials_um.at("R");
        CHECK(r.paste().failure == F::Mapping);
        r.foil.fiducial_limit_um.reset();
        CHECK(r.paste().failure == F::MissingData);
    }
    SECTION("Geometry and process limits") {
        r.face.keepouts_um["K"] = {};
        CHECK(r.paste().failure == F::MissingData);
        r.face.keepouts_um.clear();
        r.foil.apertures[1].min_overlap = std::numeric_limits<double>::quiet_NaN();
        CHECK(r.paste().failure == F::MissingData);
        r.face.lands.at("U1.1").paste = PasteUse::Unknown;
        CHECK(r.paste().subject == "U1.1");
    }
    SECTION("Fixture tolerances") {
        r.plate.registration.tolerance_um.reset();
        CHECK(r.test().failure == F::MissingData);
        r.plate.registration.tolerance_um = Vec2{};
        r.plate.z_tolerance_um.reset();
        CHECK(r.test().failure == F::MissingData);
        r.plate.z_tolerance_um = 0;
        r.plate.offset_um.reset();
        CHECK(r.test().failure == F::MissingData);
    }
    SECTION("Height evidence") {
        r.board.parts->push_back({"J1", "B.Cu", {0, 0, 100, 200}, {}});
        CHECK(r.test().failure == F::MissingData);
        CHECK(r.test().subject == "J1");
        r.board.parts.reset();
        CHECK(r.test().failure == F::MissingData);
    }
    SECTION("Mechanical data") {
        r.board.exposed_radius_um.erase("TP2");
        CHECK(r.test().failure == F::MissingData);
        r.board.exposed_radius_um["TP2"] = 401;
        CHECK(r.test().failure == F::MissingData);
        r.board.exposed_radius_um["TP2"] = 400;
        r.plate.probes.at(1).max_stroke_um.reset();
        CHECK(r.test().failure == F::MissingData);
        CHECK(r.test().pin == 1);
    }
    SECTION("Unassigned sites cannot replace a missing pin") {
        r.board.program.contacts.push_back({"A", "TP3", "B.Cu", {0, 1000}, 800, ContactKind::TestPad, "", 0});
        CHECK(r.test().reusable());
        r.board.program.steps[0].connections[0].contact = 2;
        CHECK(r.test().failure == F::Channel);
        r.plate.original.contacts[0].net.clear();
        CHECK(r.test().failure == F::Mapping);
        CHECK(r.test().pin == 1);
    }
    SECTION("Ambiguous or unavailable pins") {
        r.board.program.contacts[0].pin = 2;
        CHECK(r.test().failure == F::Mapping);
        r.board.program.contacts[0].pin = 1;
        r.board.program.contacts[0].rejection = "masked";
        CHECK(r.test().failure == F::Contact);
        CHECK(r.test().pin == 1);
        r.board.program.contacts[0].rejection.clear();
        r.board.program.fixture_pins = 3;
        CHECK(r.test().failure == F::Mapping);
        r.board.program.method = ProbeMethod::FlyingProbe;
        CHECK(r.test().failure == F::Mapping);
    }
}

} // namespace
