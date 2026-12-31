// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/connector_pin_function_audit.hpp"
#include "kr/part_data.hpp"
#include "kr/finding_order.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::pin_audit;
using O = Orientation;
using T = Terminal;
using V = Verdict;

Face header(std::string ref) {
    Geometry g{{{-400, -400}, {1400, 400}}, {}, {}, {}, {O::Straight}};
    return {std::move(ref),
            Family::PinHeader,
            "H",
            1000,
            g,
            {{"1", Point{0, 0}, Role::DPlus}, {"2", Point{1000, 0}, Role::DMinus}}};
}

void polarize(Face& plug, Face& socket) {
    plug.family = socket.family = Family::ShroudedKeyed;
    plug.geometry->tabs = {{{100, 400}, {200, 600}}};
    socket.geometry->slots = {{{90, 400}, {210, 610}}};
    socket.geometry->walls = {{{-500, -700}, {1500, -500}}};
}

bool has(const Check& check, const std::string& text) { return check.evidence.find(text) != std::string::npos; }

TEST_CASE("A mirrored header connects the opposite contacts", "[item985]") {
    auto plug = header("P1"), socket = header("J1");
    plug.geometry->possible = socket.geometry->possible = {O::Straight, O::MirrorX, O::HalfTurn};
    const auto report = audit_mating(plug, {socket}, "J1", {O::Straight});
    REQUIRE(report.reachable.size() == 9);
    const auto& mirror = report.reachable[7];
    CHECK(mirror.orientation == O::MirrorX);
    CHECK(mirror.shift == Point{1000, 0});
    CHECK(mirror.pairs == decltype(mirror.pairs){{"1", "2"}, {"2", "1"}});
    CHECK(std::ranges::any_of(report.checks, [](const Check& c) {
        return c.code == "pincheck.wrong_mate" && has(c, "mirror X") && has(c, "P1-1 D+ -> J1-2 D-");
    }));
    CHECK(report == audit_mating(plug, {socket}, "J1", {O::Straight}));
}

TEST_CASE("A key or a shroud stops an offset before contact", "[item985]") {
    auto plug = header("P"), socket = header("J");
    REQUIRE(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.size() == 3);
    polarize(plug, socket);
    plug.geometry->possible = socket.geometry->possible = {O::Straight, O::HalfTurn, O::MirrorX};
    const auto keyed = audit_mating(plug, {socket}, "J", {O::Straight});
    REQUIRE(keyed.reachable.size() == 1);
    CHECK(keyed.reachable[0].shift == Point{0, 0});
    CHECK(std::ranges::all_of(keyed.checks, [](const Check& c) { return c.verdict == V::Pass; }));
    // The tab now hits a wall even though the slot has enough space.
    socket.geometry->walls.push_back({{150, 450}, {250, 550}});
    CHECK(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.empty());
    socket.geometry->walls.back() = {{-600, -400}, {-300, 400}};
    CHECK(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.empty());
}

TEST_CASE("A single-sided flex cable cannot enter with its contacts up", "[item985]") {
    auto plug = header("P"), socket = header("J");
    plug.family = socket.family = Family::FpcFfc;
    plug.geometry->possible.push_back(O::MirrorY);
    socket.geometry->walls = {{{-500, -400}, {-400, 400}}, {{1400, -400}, {1500, 400}}};
    const auto allowed = audit_mating(plug, {socket}, "J", {O::Straight});
    REQUIRE(allowed.reachable.size() == 1);
    CHECK(allowed.reachable.front().orientation == O::Straight);
    plug.geometry->walls = socket.geometry->walls;
    CHECK(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.empty());
}

TEST_CASE("Opposing tabs cannot occupy the same space", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    socket.geometry->tabs = plug.geometry->tabs;
    plug.geometry->slots = socket.geometry->slots;
    CHECK(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.empty());
}

TEST_CASE("An offset cannot put an unmatched pin inside a solid face", "[item985]") {
    auto plug = header("P"), socket = header("J");
    socket.geometry->body = {{-2000, -400}, {3000, 400}};
    CHECK(audit_mating(plug, {socket}, "J", {O::Straight}).reachable.size() == 1);
    CHECK(audit_mating(socket, {plug}, "P", {O::Straight}).reachable.size() == 1);
    socket.contacts.back().centre = Point{900, 0};
    const auto report = audit_mating(plug, {socket}, "J", {O::Straight});
    CHECK(report.reachable.empty());
    REQUIRE_FALSE(report.checks.empty());
    CHECK(report.checks.back().verdict == V::Unassessed);
}

TEST_CASE("Only a compatible wrong socket engages", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    auto wrong = socket, incompatible = socket;
    wrong.ref = "J2";
    incompatible.ref = "J3";
    incompatible.interface_id = "other";
    const auto r = audit_mating(plug, {socket, incompatible, wrong}, "J", {O::Straight});
    REQUIRE(r.reachable.size() == 2);
    CHECK(r.reachable[1].socket == "J2");
    REQUIRE_FALSE(r.checks.empty());
    CHECK(r.checks.back().code == "pincheck.wrong_mate");
    CHECK(has(r.checks.back(), "J2-2"));
}

TEST_CASE("A reversible interface permits the declared second pose", "[item985]") {
    auto plug = header("P"), socket = header("J");
    for (Face* f : {&plug, &socket}) {
        f->family = Family::UsbC;
        f->geometry->possible = {O::Straight, O::HalfTurn};
        f->geometry->body = {{-900, -400}, {900, 400}};
        f->contacts = {{"A", Point{-500, 0}, Role::Ground}, {"B", Point{500, 0}, Role::Ground}};
    }
    socket.geometry->walls = {{{900, -400}, {1000, 400}}, {{-1000, -400}, {-900, 400}}};
    const auto r = audit_mating(plug, {socket}, "J", {O::Straight, O::HalfTurn});
    CHECK(r.reachable.size() == 2);
    CHECK(std::ranges::all_of(r.checks, [](const Check& c) { return c.verdict == V::Pass; }));
}

TEST_CASE("The intended pose checks protocol polarity at each pin", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    for (const auto& [a, b] :
         {std::pair{Role::Tx, Role::Rx}, {Role::DPlus, Role::DMinus}, {Role::CanH, Role::CanL}}) {
        plug.contacts[0].role = a;
        plug.contacts[1].role = b;
        socket.contacts = plug.contacts;
        if (a == Role::Tx) std::swap(socket.contacts[0].role, socket.contacts[1].role);
        auto checks = audit_mating(plug, {socket}, "J", {O::Straight}).checks;
        REQUIRE(checks.size() == 2);
        CHECK(checks.front().verdict == V::Pass);
        std::swap(socket.contacts[0].role, socket.contacts[1].role);
        checks = audit_mating(plug, {socket}, "J", {O::Straight}).checks;
        REQUIRE(checks.size() == 2);
        CHECK(checks.front().code == "pincheck.wiring");
        CHECK(checks.back().verdict == V::Fault);
    }
}

TEST_CASE("Missing face data and unknown roles stay unassessed", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    const auto unknown = [&](const std::vector<Face>& sockets) {
        const auto r = audit_mating(plug, sockets, "J", {O::Straight});
        CHECK(std::ranges::any_of(r.checks, [](const Check& c) { return c.verdict == V::Unassessed; }));
    };
    unknown({});
    unknown({socket, socket});
    socket.geometry->walls.clear();
    unknown({socket});
    polarize(plug, socket);
    socket.contacts[1].role = Role::Unknown;
    unknown({socket});
    socket.contacts[1].centre.reset();
    unknown({socket});
    socket.geometry.reset();
    unknown({socket});
    plug.geometry->tabs.clear();
    unknown({header("J")});
    plug.geometry.reset();
    unknown({header("J")});
}

TEST_CASE("One tilt applies to both contacts on insertion and withdrawal", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    plug.contacts[0].role = Role::Ground;
    plug.contacts[1].role = Role::Supply;
    std::vector<Travel> travel{{"2", 1000, 1000, 5}, {"1", 1100, 1150, 5}};
    Tilt tilt{-10000, -100000, 100000};
    auto r = audit_order(plug, travel, tilt);
    REQUIRE(r.size() == 2);
    CHECK(r[0].code == "pincheck.order");
    CHECK(has(r[0], "P-1 ground vs P-2 supply insertion"));
    CHECK(has(r[0], "insertion (ground last)"));
    CHECK(has(r[0], "-10000000 pm"));
    CHECK(r[1].verdict == V::Pass);
    // At opposite tilts the two ends would overlap. One tilt leaves 10 um.
    travel[1].make_um = 1120;
    travel[1].release_um = 1110;
    r = audit_order(plug, travel, tilt);
    REQUIRE(r.size() == 2);
    CHECK(r[0].verdict == V::Pass);
    CHECK(has(r[0], "= 10000000 pm"));
    CHECK(r[1].verdict == V::Fault);
    CHECK(has(r[1], "withdrawal"));
    CHECK(has(r[1], "= 0 pm"));
    tilt.datum_x_um = 20000;
    CHECK(audit_order(plug, travel, tilt).at(0).verdict == V::Pass);
    std::swap(plug.contacts[0].role, plug.contacts[1].role);
    CHECK(audit_order(plug, travel, tilt).at(0).verdict == V::Fault);
}

TEST_CASE("Nominal lengths cannot establish the contact order", "[item985]") {
    auto plug = header("P"), socket = header("J");
    polarize(plug, socket);
    plug.contacts[0].role = Role::Ground;
    std::vector<Travel> travel{{"1", 2000, 2000, 0}, {"2", 1000, 1000, 0}};
    const auto gap = [&](Tilt tilt) {
        const auto checks = audit_order(plug, travel, tilt);
        REQUIRE(checks.size() == 1);
        CHECK(checks[0].verdict == V::Unassessed);
    };
    gap({});
    gap({{}, -1, 1});
    gap({0, 1, -1});
    const Tilt tilt{0, -1, 1};
    travel[0].tolerance_um.reset();
    gap(tilt);
    travel[0].tolerance_um = 0;
    plug.contacts[0].role = Role::Unknown;
    gap(tilt);
    plug.contacts[0].role = Role::Tx;
    gap(tilt);
    plug.contacts[0].role = Role::Ground;
    plug.contacts.back().centre->y_um = 1;
    gap(tilt);
    plug.contacts.back().centre->y_um = 0;
    plug.geometry.reset();
    gap(tilt);
}

TEST_CASE("Only the fixed pair bypasses the switch", "[item985]") {
    const std::array<std::string, 4> pins{"1", "3", "2", "4"};
    const auto shorted = audit_switch("SW1", pins, "3", "1");
    CHECK(shorted.verdict == V::Fault);
    CHECK(has(shorted, "SW1-3 -> SW1-1"));
    CHECK(audit_switch("SW1", pins, "2", "4").verdict == V::Fault);
    CHECK(audit_switch("SW1", pins, "1", "4").verdict == V::Pass);
    CHECK(audit_switch("SW1", pins, "1", "5").verdict == V::Unassessed);
    CHECK(audit_switch("SW1", {"1", "1", "2", "4"}, "1", "4").verdict == V::Unassessed);
}

TEST_CASE("The physical source sets the body diode direction", "[item985]") {
    std::vector<Lead> leads{
        {"1", T::Gate, T::Gate, {}}, {"2", T::Source, T::Source, 0}, {"3", T::Drain, T::Drain, 5000}};
    auto r = audit_device("Q1", Device::NMos, leads, 650);
    REQUIRE(r.size() == 2);
    CHECK(r[0].verdict == V::Pass);
    CHECK(r[1].verdict == V::Pass);
    std::swap(leads[1].wired_as, leads[2].wired_as);
    std::swap(leads[1].off_mv, leads[2].off_mv);
    r = audit_device("Q1", Device::NMos, leads, 650);
    REQUIRE(r.size() == 2);
    CHECK(r[0].verdict == V::Fault);
    CHECK(has(r[0], "2 source -> drain"));
    CHECK(r[1].verdict == V::Fault);
    CHECK(has(r[1], "Q1-2 body diode -> Q1-3"));
    CHECK(has(r[1], "5000 - 0 = 5000 mV"));
    CHECK(audit_device("Q1", Device::PMos, leads, 650).at(1).verdict == V::Pass);
    CHECK(audit_device("Q1", Device::NMos, leads, {}).at(1).verdict == V::Unassessed);
    leads[2].physical = T::Unknown;
    CHECK(audit_device("Q1", Device::NMos, leads, 650).at(0).verdict == V::Unassessed);
}

TEST_CASE("The pin map distinguishes the emitter and the diode cathode", "[item985]") {
    std::vector<Lead> leads{
        {"A", T::Base, T::Base, {}}, {"B", T::Collector, T::Emitter, {}}, {"C", T::Emitter, T::Collector, {}}};
    CHECK(audit_device("Q2", Device::Npn, leads, {}).at(0).verdict == V::Fault);
    std::swap(leads[1].wired_as, leads[2].wired_as);
    CHECK(audit_device("Q2", Device::Pnp, leads, {}).at(0).verdict == V::Pass);
    leads = {{"1", T::Anode, T::Cathode, 700}, {"2", T::Cathode, T::Anode, 0}};
    const auto r = audit_device("D1", Device::Diode, leads, 700);
    REQUIRE(r.size() == 2);
    CHECK(r[0].verdict == V::Fault);
    CHECK(r[1].verdict == V::Fault);
    CHECK(has(r[1], "D1-1 diode -> D1-2"));
    leads[0].wired_as = T::Unknown;
    CHECK(audit_device("D1", Device::Diode, leads, 700).at(0).verdict == V::Unassessed);
}

TEST_CASE("Bias derating uses the cited curve only inside its range", "[item985]") {
    kr::PartThermalElectricalRecord part;
    auto& curve = part.dc_bias_capacitance;
    const auto check = [&](double v) { return audit_bias("C1", part, v, 8e-6); };
    CHECK(check(0).verdict == V::Unassessed);
    curve.points = {{0, 10e-6}, {4, 4e-6}};
    curve.qualification = kr::PartValueQualification::TypicalOnly;
    CHECK(check(2).verdict == V::Unassessed);
    curve.source = "Synthetic curve A";
    CHECK(check(0).verdict == V::Pass);
    const auto r = check(-2);
    CHECK(r.verdict == V::Fault);
    CHECK(has(r, "Synthetic curve A"));
    CHECK(has(r, "(2 - 0) / (4 - 0)"));
    CHECK(r == check(-2));
    CHECK(check(4).verdict == V::Fault);
    CHECK(check(4.0000000000001).verdict == V::Unassessed);
    CHECK(check(std::numeric_limits<double>::quiet_NaN()).verdict == V::Unassessed);
    curve.qualification = kr::PartValueQualification::InferredFallback;
    CHECK(check(2).verdict == V::Unassessed);
    curve.qualification = kr::PartValueQualification::TypicalOnly;
    curve.points[1].dc_voltage_v = 0;
    CHECK(check(0).verdict == V::Unassessed);
}

TEST_CASE("The crystal load uses the exact series fraction plus stray capacitance", "[item985]") {
    Crystal load{"Y1", 12000, 18000, 2000, 9200, 0};
    const auto r = audit_crystal(load);
    CHECK(r.verdict == V::Pass);
    CHECK(has(r, "(12000 * 18000) / (12000 + 18000) + 2000 = 276000000/30000 fF"));
    CHECK(has(r, "2 * CL"));
    CHECK(has(r, "equal capacitors and zero stray capacitance"));
    load.target = 9000;
    CHECK(audit_crystal(load).verdict == V::Fault);
    load.tolerance = 200;
    CHECK(audit_crystal(load).verdict == V::Pass);
    load.stray.reset();
    CHECK(audit_crystal(load).verdict == V::Unassessed);
    CHECK(audit_crystal({"Y2", 1, 2, 0, 1, 0}).verdict == V::Fault);
    CHECK_FALSE(has(audit_crystal({"Y2", 20000, 20000, 0, 10000, 0}), "2 * CL"));
    CHECK(has(audit_crystal({"Y2", 20000, 20000, 1, 10000, 0}), "2 * CL"));
    CHECK(audit_crystal({"Y2", 0, 20000, 1, 10000, 0}).verdict == V::Unassessed);
}

TEST_CASE("Each pin check has a finding group", "[item985]") {
    CHECK(kr::finding_group("pincheck.wiring") == kr::FindingGroup::CannotWork);
    for (const auto* code : {"pincheck.order", "pincheck.wrong_mate", "pincheck.unassessed", "pincheck.capacitance"})
        CHECK(kr::finding_group(code) == kr::FindingGroup::Unreliable);
}

}  // namespace
