// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "kr/discrete_antenna_assembly.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

namespace {

using Ant = kr::DiscreteAntenna;
using Assembler = kr::DiscreteAntennaAssembler;
using Status = kr::DiscreteAntennaAssembly::Status;
using Role = Ant::Role;
using Finish = Ant::Spring::Finish;
using Site = Ant::Chip::Site;
using Substrate = Ant::Flex::Substrate;
using Form = Ant::External::Form;

constexpr auto pcb = R"((kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal) (2 "B.Cu" power))
  (setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "core") (material "FR4")
      (thickness 0.8) (epsilon_r 4) (loss_tangent 0.018))
    (layer "B.Cu" (type "copper") (thickness 0.035))))
  (footprint "Aerial" (layer "F.Cu") (at 1.000001 1)
    (property "Reference" "A1")
    (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "RF"))
    (pad "2" smd rect (at 0 1) (size 0.4 0.2) (layers "F.Cu") (net "GND")))))";

Ant chip() {
    Ant a;
    a.part_variant = "chip-2\"B\\7";
    a.board_sha256 = kr::input_sha256(pcb);
    a.host_drawing = "shell B\nrev. 2";
    a.orientation = "front +90";
    a.datasheet = "drawing D4 p.7";
    a.return_net = "GND";
    a.position_tolerance_nm = 10;
    a.body_nm = {{500000, 500000, 0}, {1500000, 2500000, 1500000}};
    a.lands = {{"A1", "1", "F.Cu", "RF", Role::Feed, {1000001, 1000000, 0}, {1000001, 1000000, 0}, {}},
               {"A1", "2", "F.Cu", "GND", Role::Return, {1000001, 2000000, 0}, {1000001, 2000000, 0}, {}}};
    a.mounting = Ant::Chip{Site::Corner, 40000000, 20000000, 40000000, 20000000,
                           {{-1, 0, -800000}, {3000000, 3000000, 2000000}}};
    return a;
}

Ant sprung(bool lds = false) {
    auto a = chip();
    a.part_variant = lds ? "molded" : "plate";
    if (lds) {
        a.mounting = Ant::Lds{{{300000, 300000, -200000}, {1700000, 2700000, 1700000}}, 200000};
    } else {
        a.mounting = Ant::StampedPifa{};
        a.lands[1].role = Role::Short;
    }
    for (auto& p : a.lands) p.spring = Ant::Spring{800000, 1000000, 1200000, 0, Finish::Gold};
    return a;
}

Ant::Cable cable() {
    return {"coax-120", "snap-1", "snap-1", 5000000, 5000000, {{1000000, 0, 0}, {9000000, 2000000, 1000000}}};
}

Ant flex() {
    auto a = chip();
    a.part_variant = "film C";
    a.body_nm = {{9000000, 500000, 0}, {30000000, 3500000, 300000}};
    a.mounting = Ant::Flex{cable(), "curved lid", "film-80", Substrate::Abs, 1234567};
    return a;
}

bool has(const std::vector<std::string>& list, const std::string& code) {
    return std::find(list.begin(), list.end(), code) != list.end();
}

void invalid(const Ant& a, const std::string& code) {
    const auto result = Assembler::assemble(a);
    INFO(result.json);
    CHECK(result.status == Status::Invalid);
    CHECK(has(result.errors, code));
    CHECK_FALSE(result.cutout);
    CHECK(result.boxes.empty());
    CHECK(result.json.find("\"scene\":null") != std::string::npos);
    CHECK_FALSE(result.matching_available);
    CHECK_FALSE(result.pattern_available);
}

void measure(Ant& a) {
    const auto host = Assembler::assemble(a).installation_sha256;
    a.one_port = {"fixture.s1p", host};
    a.embedded_pattern = {"chamber run 4", host};
}

void stale(const Ant& a) {
    const auto r = Assembler::assemble(a);
    INFO(r.json);
    CHECK(r.status == Status::Unassessed);
    CHECK_FALSE(r.matching_available);
    CHECK_FALSE(r.pattern_available);
    CHECK(has(r.missing, "one_port.host_mismatch"));
    CHECK(has(r.missing, "embedded_pattern.host_mismatch"));
}

TEST_CASE("Discrete assemblies round trip all installed sources and exact coordinates", "[discrete_antenna]") {
    auto wire = flex();
    wire.mounting = Ant::External{cable(), Form::Whip};
    for (auto a : {chip(), sprung(), flex(), sprung(true), wire}) {
        a.obstacles_nm.push_back({{-50, 0, 0}, {-1, 1, 1}});
        a.solid_model = "drawing solids 1";
        measure(a);
        const auto r = Assembler::assemble(a);
        INFO(r.json);
        REQUIRE(r.status == Status::Assessed);
        CHECK(r.matching_available);
        CHECK(r.pattern_available);
        CHECK(r.json == Assembler::assemble(a).json);
        CHECK(r.json == Assembler::assemble(Assembler::from_json(r.json)).json);
        REQUIRE(r.cutout);
        REQUIRE(r.cutout->ports.size() == 1);
        CHECK(r.cutout->ports.front().return_conductor.pad.number == "2");
        CHECK(r.boxes.front().bounds_nm.high == a.body_nm.high);
        const auto exported = kr::export_em3d_cutout(pcb, *r.cutout);
        kr::detail::JsonValue root;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(exported).parse(root, error));
        const auto& port = root.obj_val.at("request").obj_val.at("ports").arr_val.at(0).obj_val;
        CHECK(port.at("signal").obj_val.at("at").arr_val.at(0).int_val == 1000001);
        CHECK(port.at("return").obj_val.at("net").str_val == "GND");
    }
}

TEST_CASE("Scene ports select the original 3D lands even with a leading anchor", "[discrete_antenna]") {
    auto a = sprung();
    a.lands.insert(a.lands.begin(), {"A1", "3", "F.Cu", "", Role::Anchor, {500000, 500000, 0}, {500000, 500000, 0}, {}});
    std::swap(a.lands[1], a.lands[2]);
    auto r = Assembler::assemble(a);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(r.json).parse(root, error));
    const auto& scene = root.obj_val.at("scene").obj_val;
    const auto& port = scene.at("ports").arr_val.at(0).obj_val;
    CHECK(port.at("signal_land").int_val == 2);
    CHECK(port.at("return_land").int_val == 1);
    const auto& body = scene.at("boxes").arr_val.at(0).obj_val;
    CHECK(body.at("purpose").str_val == "body");
    CHECK(body.at("bounds_nm").arr_val.at(1).arr_val.at(2).int_val == a.body_nm.high.z);
    a.lands.front().net = "GND";
    invalid(a, "A1.3.net");
}

TEST_CASE("A packaged one-port supports matching only on its measured host", "[discrete_antenna]") {
    auto a = chip();
    auto r = Assembler::assemble(a);
    CHECK(r.status == Status::Unassessed);
    CHECK(has(r.missing, "one_port"));
    a.one_port = {"measured.s1p", r.installation_sha256};
    r = Assembler::assemble(Assembler::from_json(Assembler::assemble(a).json));
    CHECK(r.matching_available);
    CHECK_FALSE(r.pattern_available);
    a.datasheet = " ";
    r = Assembler::assemble(a);
    CHECK(r.status == Status::Unassessed);
    CHECK(has(r.missing, "datasheet"));
    CHECK_FALSE(r.matching_available);
    measure(a);
    CHECK(Assembler::assemble(a).status == Status::Unassessed);
    a = chip();
    measure(a);
    SECTION("board fill") { a.board_sha256 = kr::input_sha256("different copper"); }
    SECTION("host drawing") { a.host_drawing += "b"; }
    SECTION("pose") { a.orientation = "back -90"; }
    SECTION("part") { a.part_variant += "-B"; }
    SECTION("interior") { a.solid_model = "revised metal"; }
    SECTION("contact") { a.lands.front().installed_nm.y++; }
    stale(a);
}

TEST_CASE("Chip ground dimensions are compared on both installed axes", "[discrete_antenna]") {
    auto a = chip();
    auto& c = std::get<Ant::Chip>(a.mounting);
    a.lands.push_back({"A1", "3", "F.Cu", "TUNE", Role::Tuning, {600000, 700000, 0}, {600000, 700000, 0}, {}});
    auto r = Assembler::assemble(a);
    REQUIRE(r.cutout);
    CHECK(r.cutout->box_um->x0 == -0.001);
    CHECK(r.warnings.empty());
    c.site = Site::Edge;
    SECTION("short X") { --c.ground_x_nm; }
    SECTION("short Y") { --c.ground_y_nm; }
    r = Assembler::assemble(a);
    CHECK(r.errors.empty());
    CHECK(has(r.warnings, "chip.undersized_ground_detuning"));
    c.ground_y_nm = 0;
    invalid(a, "chip.ground");
    c.site = Site::Unknown;
    invalid(a, "chip.site");
}

TEST_CASE("A floating anchor cannot stand in for an electrical short", "[discrete_antenna]") {
    auto a = sprung();
    auto& p = a.lands.back();
    p.role = Role::Anchor;
    p.net.clear();
    p.spring.reset();
    invalid(a, "missing_return");
    p.role = Role::Short;
    invalid(a, "A1.2.net");
    p.net = "OTHER";
    invalid(a, "A1.2.return_net");
    p.net = "GND";
    invalid(a, "A1.2.missing_spring");
    p.role = Role::Return;
    invalid(a, "A1.2.return_role");
}

TEST_CASE("Spring contacts include the travel endpoints and the entire tolerance stack", "[discrete_antenna]") {
    for (auto a : {sprung(), sprung(true)}) {
        for (auto& p : a.lands) {
            const auto saved = p.spring;
            auto& s = *p.spring;
            const auto id = p.reference + "." + p.number;
            s.finish = Finish::Enig;
            s.nominal_gap_nm = s.min_compressed_nm;
            CHECK(Assembler::assemble(a).errors.empty());
            --s.nominal_gap_nm;
            invalid(a, id + ".travel");
            s.nominal_gap_nm = s.max_working_nm;
            CHECK(Assembler::assemble(a).errors.empty());
            ++s.nominal_gap_nm;
            invalid(a, id + ".travel");
            s.nominal_gap_nm = 1000000;
            s.gap_tolerance_nm = 200000;
            CHECK(Assembler::assemble(a).errors.empty());
            ++s.gap_tolerance_nm;
            invalid(a, id + ".travel");
            s.gap_tolerance_nm = 0;
            s.min_compressed_nm = s.max_working_nm = s.nominal_gap_nm;
            invalid(a, id + ".travel");
            s = *saved;
            s.finish = Finish::Other;
            invalid(a, id + ".finish");
            p.spring.reset();
            invalid(a, id + ".missing_spring");
            p.spring = saved;
        }
    }
}

TEST_CASE("Drawing tolerances, spring mating height and solid collisions use exact nm", "[discrete_antenna]") {
    auto a = sprung();
    a.lands[0].installed_nm.x += 10;
    a.lands[1].installed_nm.y -= 10;
    CHECK(Assembler::assemble(a).errors.empty());
    ++a.lands[0].installed_nm.x;
    invalid(a, "A1.1.alignment");
    --a.lands[0].installed_nm.x;
    a.body_nm.high.z = 999999;
    invalid(a, "A1.1.off_body");
    a.body_nm.high.z = 1500000;
    a.obstacles_nm.push_back({{500000, 500000, 1500000}, {800000, 800000, 2000000}});
    CHECK(Assembler::assemble(a).errors.empty());
    --a.obstacles_nm.front().low.z;
    invalid(a, "body.collision");
    a = chip();
    a.obstacles_nm.push_back({{2000000, 0, 0}, {2500000, 100, 100}});
    invalid(a, "keepout.collision");
}

TEST_CASE("Cable corridors must join the launch to the body without fouling obstacles", "[discrete_antenna]") {
    auto a = flex();
    auto& c = std::get<Ant::Flex>(a.mounting).coax;
    CHECK(Assembler::assemble(a).errors.empty());
    SECTION("one nm below minimum bend") {
        --c.installed_bend_nm;
        invalid(a, "cable.bend");
    }
    SECTION("unbounded bend") {
        c.min_bend_nm = 0;
        invalid(a, "cable.bend");
    }
    SECTION("wrong coax connector") {
        c.installed_mate = "snap-2";
        invalid(a, "cable.mate");
    }
    SECTION("anchor outside") {
        c.corridor_nm.low.x += 2;
        invalid(a, "cable.disconnected");
    }
    SECTION("radiator outside") {
        --c.corridor_nm.high.x;
        invalid(a, "cable.disconnected");
    }
    SECTION("foreign volume") {
        a.obstacles_nm.push_back({{5000000, 0, 0}, {5100000, 100000, 200000}});
        invalid(a, "corridor.collision");
    }
}

TEST_CASE("Curved flex placement retains adhesive, dielectric host and peel offset", "[discrete_antenna]") {
    for (auto material : {Substrate::Abs, Substrate::Polycarbonate, Substrate::Glass}) {
        auto a = flex();
        auto& f = std::get<Ant::Flex>(a.mounting);
        f.substrate = material;
        measure(a);
        const auto r = Assembler::assemble(a);
        CHECK(has(r.warnings, "flex.dielectric_loading"));
        const auto restored = Assembler::from_json(r.json);
        CHECK(std::get<Ant::Flex>(restored.mounting).substrate == material);
        ++f.peel_offset_nm;
        stale(a);
        f.adhesive.clear();
        invalid(a, "flex.mount");
    }
    auto a = flex();
    std::get<Ant::Flex>(a.mounting).substrate = Substrate::Unknown;
    invalid(a, "flex.mount");
}

TEST_CASE("Cable replacement and helix reversal invalidate external measurements", "[discrete_antenna]") {
    auto a = flex();
    a.mounting = Ant::External{cable(), Form::Whip};
    auto& wire = std::get<Ant::External>(a.mounting);
    measure(a);
    wire.coax.variant = "coax-130";
    stale(a);
    wire.form = Form::LeftHelix;
    measure(a);
    wire.form = Form::RightHelix;
    stale(a);
}

TEST_CASE("The plated carrier fits the inner walls with clearance on all six faces", "[discrete_antenna]") {
    auto a = sprung(true);
    const auto r = Assembler::assemble(a);
    REQUIRE(r.boxes.size() == 2);
    CHECK(r.boxes[0].purpose == "carrier");
    CHECK(r.boxes[1].purpose == "wall_interior");
    auto& l = std::get<Ant::Lds>(a.mounting);
    auto& v = l.wall_interior_nm;
    SECTION("left") { ++v.low.x; }
    SECTION("front") { ++v.low.y; }
    SECTION("bottom") { ++v.low.z; }
    SECTION("right") { --v.high.x; }
    SECTION("rear") { --v.high.y; }
    SECTION("top") { --v.high.z; }
    SECTION("missing clearance") { l.clearance_nm = 0; }
    invalid(a, "lds.wall_clearance");
}

TEST_CASE("Invalid land, drawing and dimension inputs cannot create solver ports", "[discrete_antenna]") {
    auto a = chip();
    SECTION("missing feed") {
        a.lands.erase(a.lands.begin());
        invalid(a, "missing_feed");
    }
    SECTION("ambiguous feed") {
        a.lands.back().role = Role::Feed;
        invalid(a, "A1.2.feed");
    }
    SECTION("reused pad") {
        a.lands.back().number = "1";
        invalid(a, "A1.1.pad");
    }
    SECTION("shorted launch") {
        a.lands[0].installed_nm = a.lands[1].installed_nm;
        ++a.lands[0].installed_nm.z;
        a.lands[0].drawing_nm = a.lands[0].installed_nm;
        invalid(a, "coincident_terminals");
    }
    SECTION("missing drawing") {
        a.host_drawing.clear();
        invalid(a, "installation.identity");
    }
    SECTION("missing envelope") {
        a.body_nm = {};
        invalid(a, "body.invalid_volume");
    }
    SECTION("inverted obstacle") {
        a.obstacles_nm.push_back({{0, 1, 0}, {1, 0, 1}});
        invalid(a, "obstacle.invalid_volume");
    }
    SECTION("negative tolerance") {
        a.position_tolerance_nm = -1;
        invalid(a, "tolerance");
    }
    SECTION("unrepresentable position") {
        a.lands[0].installed_nm.x = std::numeric_limits<Ant::Nm>::min();
        invalid(a, "A1.1.position");
        const auto json = Assembler::assemble(a).json;
        CHECK(Assembler::assemble(Assembler::from_json(json)).json == json);
    }
    SECTION("overflowing stack") {
        a = sprung();
        a.lands[0].spring->gap_tolerance_nm = std::numeric_limits<Ant::Nm>::max();
        invalid(a, "A1.1.travel");
    }
}

TEST_CASE("Antenna JSON rejects malformed inputs and recomputes reported claims", "[discrete_antenna]") {
    const auto json = Assembler::assemble(chip()).json;
    auto replace = [&](const std::string& before, const std::string& after) {
        auto changed = json;
        const auto pos = changed.find(before);
        REQUIRE(pos != std::string::npos);
        return changed.replace(pos, before.size(), after);
    };
    for (const auto& text : {json + "!", replace("kr.discrete_antenna", "unrelated"), replace("version\":1", "version\":2"),
                             replace("\"chip\"", "\"other\""), replace("\"corner\"", "\"other\""),
                             replace("1000001,", "1000001.1,"), replace("1000001,", ""),
                             replace("[500000,500000,0],", ""), replace(",\"spring\":null", ""),
                             replace("\"ground_x_nm\"", "\"ground_z_nm\"")}) {
        CHECK_THROWS_AS(Assembler::from_json(text), std::invalid_argument);
    }
    const auto edited = replace("\"pattern_available\":false", "\"pattern_available\":true");
    CHECK(Assembler::assemble(Assembler::from_json(edited)).json == json);
}

}  // namespace
