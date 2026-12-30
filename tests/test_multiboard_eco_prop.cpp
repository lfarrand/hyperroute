// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/input_sha256.hpp"
#include "kr/multiboard_eco_prop.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace {
using namespace kr::multiboard_eco;
using Engine = kr::MultiBoardEcoPropagator;

const Port base{"A", "J1"};
const Port card{"B", "P1"};
const Port through{"B", "J2"};
const Port last{"C", "P1"};

Signal line(std::string name, Direction direction = Direction::out, std::string local = {}) {
    if (local.empty()) local = name;
    return {name, local, direction, "3.3V", Polarity::none, {}, 0.1};
}

Pin pin(Signal signal) {
    return {std::move(signal), {}, 0.3};
}

Connector& port(System& s, const Port& p) {
    return s.boards.at(p.board_id).connectors.at(p.connector);
}

Signal& at(System& s, const Port& p, std::size_t pin_number) {
    return port(s, p).pins.at(pin_number - 1).signal;
}

// Independent hand map: A1 -> B3, A2 -> B2, A3 -> B1 (spare).
System stack() {
    System s;
    s.boards["A"] = {8, kr::input_sha256("base"),
                     {{"J1", {"K", {pin(line("CLK")), pin(line("DATA")), {}}}}}};
    s.boards["B"] = {4, kr::input_sha256("card"),
                     {{"P1", {"K", {{}, pin(line("DATA", Direction::in, "D")),
                                     pin(line("CLK", Direction::in, "C"))}}}}};
    s.mates["stack"] = {base, card, Mapping::direct_stack_mirror, {}};
    return s;
}

System chain() {
    auto s = stack();
    // B3 and B.J2.1 share copper C. A2's DATA stops at B.
    s.boards.at("B").connectors["J2"] = {"X", {pin(line("CLK", Direction::passive, "C")), {}}};
    s.boards["C"] = {12, kr::input_sha256("far"),
                     {{"P1", {"X", {{}, pin(line("CLK", Direction::in))}}}}};
    s.mates["link"] = {through, last, Mapping::keyed_pin_map, {2, 1}};
    return s;
}

void rejected(System s, const std::vector<Edit>& edits, Status reason) {
    const auto before = s;
    const auto plan = Engine::preview(s, edits);
    CHECK(plan.audit().status == reason);
    CHECK(plan.patches().empty());
    CHECK(Engine::apply(s, plan) == reason);
    CHECK(s == before);
}

}  // namespace

TEST_CASE("A mirrored swap moves aliases and produces reversible ordered patches", "[multiboard_eco]") {
    auto s = stack();
    const auto before = s;
    std::vector<Edit> edits{{{base, 2}, line("CLK")}, {{base, 1}, line("DATA")}};
    const auto plan = Engine::preview(s, edits);
    REQUIRE(plan.audit().status == Status::ok);
    REQUIRE(plan.patches().size() == 2);
    std::reverse(edits.begin(), edits.end());
    CHECK(plan.patches() == Engine::preview(s, edits).patches());
    const auto& child = plan.patches()[1];
    CHECK(child.board_id == "B");
    CHECK(child.revision == 4);
    CHECK(child.baseline_sha256 == s.boards.at("B").snapshot_sha256);
    CHECK(child.result_sha256.size() == 64);
    CHECK(child.result_sha256 != child.baseline_sha256);
    const std::vector<Change> expected{
        {{card, 2}, line("DATA", Direction::in, "D"), line("CLK", Direction::in, "C")},
        {{card, 3}, line("CLK", Direction::in, "C"), line("DATA", Direction::in, "D")}};
    CHECK(child.changes == expected);
    CHECK(s == before);
    REQUIRE(Engine::apply(s, plan) == Status::ok);
    CHECK(s.boards.at("B").snapshot_sha256 == child.result_sha256);
    CHECK(s.boards.at("B").revision == 5);
    CHECK(at(s, base, 1) == line("DATA"));
    CHECK(at(s, card, 3) == line("DATA", Direction::in, "D"));
    CHECK(Engine::apply(s, plan) == Status::conflict_hold);
    REQUIRE(Engine::undo(s, plan) == Status::ok);
    CHECK(s == before);
    CHECK(Engine::undo(s, plan) == Status::conflict_hold);
}

TEST_CASE("A crossover swaps just TX and RX and can be traversed backwards", "[multiboard_eco]") {
    auto s = stack();
    auto& mate = s.mates.at("stack");
    mate.mapping = Mapping::crossover_tx_rx_swap;
    at(s, card, 3) = {};
    at(s, base, 1) = line("TX");
    at(s, base, 2) = line("RX", Direction::in);
    at(s, card, 1) = line("RX", Direction::out, "LOCAL_TX");
    at(s, card, 2) = line("TX", Direction::in, "LOCAL_RX");
    const auto plan = Engine::preview(s, {{{base, 1}, line("SEND")},
                                          {{card, 1}, line("RETURN", Direction::out, "LOCAL_TX")}});
    REQUIRE(Engine::apply(s, plan) == Status::ok);
    CHECK(at(s, card, 2) == line("SEND", Direction::in, "LOCAL_RX"));
    CHECK(at(s, base, 2) == line("RETURN", Direction::in));
    CHECK(at(s, card, 3) == Signal{});
}

TEST_CASE("A rename follows local copper and a keyed cable across three boards", "[multiboard_eco]") {
    auto s = chain();
    const auto plan = Engine::preview(s, {{{base, 1}, line("SYSCLK")}});
    REQUIRE(plan.audit().status == Status::ok);
    CHECK(plan.audit().checked_contacts == 5);
    CHECK(plan.audit().opens == 0);
    CHECK(plan.audit().mismatches == 0);
    REQUIRE(plan.patches().size() == 3);
    CHECK(plan.patches()[0].changes.size() == 1);
    CHECK(plan.patches()[1].changes.size() == 2);
    CHECK(plan.patches()[2].changes.size() == 1);
    REQUIRE(Engine::apply(s, plan) == Status::ok);
    CHECK(at(s, card, 3) == line("SYSCLK", Direction::in, "C"));
    CHECK(at(s, through, 1) == line("SYSCLK", Direction::passive, "C"));
    CHECK(at(s, last, 2) == line("SYSCLK", Direction::in));
    CHECK(at(s, card, 2) == line("DATA", Direction::in, "D"));
    CHECK(Engine::audit(s).status == Status::ok);
    CHECK(Engine::preview(s, {{{base, 1}, line("SYSCLK")}}).patches().empty());
}

TEST_CASE("A swap carries the board alias through a second connector", "[multiboard_eco]") {
    auto s = chain();
    const auto before = s;
    const auto plan = Engine::preview(s, {{{base, 1}, line("DATA")}, {{base, 2}, line("CLK")}});
    REQUIRE(Engine::apply(s, plan) == Status::ok);
    CHECK(at(s, card, 3) == line("DATA", Direction::in, "D"));
    CHECK(at(s, through, 1) == line("DATA", Direction::passive, "D"));
    CHECK(at(s, last, 2) == line("DATA", Direction::in));
    REQUIRE(Engine::undo(s, plan) == Status::ok);
    CHECK(s == before);
}

TEST_CASE("Repeated instances and a straight cable share a source, never a board ID", "[multiboard_eco]") {
    auto s = stack();
    s.boards["C"] = s.boards.at("B");
    s.boards.at("A").connectors["J2"] = {"K", {{}, pin(line("DATA", Direction::passive)),
                                                     pin(line("CLK", Direction::passive))}};
    s.mates["second"] = {{"A", "J2"}, last, Mapping::one_to_one_cable, {}};
    const auto plan = Engine::preview(s, {{{base, 1}, line("CLOCK")}});
    REQUIRE(plan.patches().size() == 3);
    REQUIRE(Engine::apply(s, plan) == Status::ok);
    CHECK(at(s, card, 3) == line("CLOCK", Direction::in, "C"));
    CHECK(at(s, last, 3) == line("CLOCK", Direction::in, "C"));
    CHECK(at(s, {"A", "J2"}, 3) == line("CLOCK", Direction::passive));
}

TEST_CASE("Adding and removing a spare leaves other contacts untouched", "[multiboard_eco]") {
    auto s = stack();
    const auto add = Engine::preview(s, {{{base, 3}, line("ENABLE")}});
    REQUIRE(Engine::apply(s, add) == Status::ok);
    CHECK(at(s, card, 1) == line("ENABLE", Direction::passive));
    const auto remove = Engine::preview(s, {{{base, 3}, {}}});
    REQUIRE(Engine::apply(s, remove) == Status::ok);
    CHECK(at(s, card, 1) == Signal{});
    CHECK(at(s, card, 2) == line("DATA", Direction::in, "D"));
}

TEST_CASE("Unsafe electrical changes refuse the whole preview", "[multiboard_eco]") {
    auto s = chain();
    auto rail = line("CLK");
    rail.voltage_domain = "5V";
    SECTION("A fixed 3.3V consumer rejects 5V") {
        rejected(s, {{{base, 1}, rail}}, Status::voltage_mismatch);
    }
    SECTION("All receivers must explicitly support the new rail") {
        port(s, card).pins[2].allowed_domains = {"3.3V", "5V"};
        port(s, through).pins[0].allowed_domains = {"3.3V", "5V"};
        rejected(s, {{{base, 1}, rail}}, Status::voltage_mismatch);
        port(s, last).pins[1].allowed_domains = {"3.3V", "5V"};
        const auto plan = Engine::preview(s, {{{base, 1}, rail}});
        REQUIRE(Engine::apply(s, plan) == Status::ok);
        CHECK(at(s, last, 2).voltage_domain == "5V");
    }
    SECTION("A direct second driver is refused") {
        rejected(s, {{{card, 3}, line("CLK", Direction::out, "C")}}, Status::driver_contention);
    }
    SECTION("Drivers at opposite ends still contend") {
        rejected(s, {{{last, 2}, line("CLK")}}, Status::driver_contention);
    }
    SECTION("Current is checked at the far contact") {
        port(s, last).pins[1].current_limit_A = 0.15;
        auto load = line("CLK");
        load.max_current_A = 0.2;
        rejected(s, {{{base, 1}, load}}, Status::overcurrent);
    }
}

TEST_CASE("A differential pair must remain adjacent and complementary", "[multiboard_eco]") {
    auto s = stack();
    auto p = line("P");
    auto n = line("N");
    p.pair_id = n.pair_id = "lane";
    p.diff_pair_role = Polarity::positive;
    n.diff_pair_role = Polarity::negative;
    rejected(s, {{{base, 1}, p}}, Status::broken_pair);
    rejected(s, {{{base, 1}, p}, {{base, 3}, n}}, Status::broken_pair);
    const auto add = Engine::preview(s, {{{base, 1}, p}, {{base, 2}, n}});
    REQUIRE(Engine::apply(s, add) == Status::ok);
    std::swap(p.diff_pair_role, n.diff_pair_role);
    rejected(s, {{{base, 1}, p}}, Status::broken_pair);
    const auto flip = Engine::preview(s, {{{base, 1}, p}, {{base, 2}, n}});
    REQUIRE(Engine::apply(s, flip) == Status::ok);
    CHECK(at(s, card, 3).diff_pair_role == Polarity::negative);
    CHECK(at(s, card, 2).diff_pair_role == Polarity::positive);
    rejected(s, {{{base, 2}, {}}}, Status::broken_pair);
}

TEST_CASE("A conflict or cancellation cannot publish a partial revision", "[multiboard_eco]") {
    auto s = chain();
    const auto plan = Engine::preview(s, {{{base, 1}, line("REF")}});
    REQUIRE(plan.audit().status == Status::ok);
    SECTION("Unchanged revision but stale far digest") {
        s.boards.at("C").snapshot_sha256 = kr::input_sha256("concurrent edit");
    }
    SECTION("Stale pin even with the same digest") { at(s, last, 2).local_net_name = "OTHER"; }
    SECTION("New keying since approval") { s.mates.at("link").pin_map = {1, 2}; }
    SECTION("Cancellation midway through apply and undo") {
        const auto before = s;
        int polls = 0;
        const auto cancel = [&] { return ++polls == 2; };
        CHECK(Engine::apply(s, plan, cancel) == Status::cancelled);
        CHECK(s == before);
        REQUIRE(Engine::apply(s, plan) == Status::ok);
        const auto applied = s;
        polls = 0;
        CHECK(Engine::undo(s, plan, cancel) == Status::cancelled);
        CHECK(s == applied);
        s.boards.at("C").revision++;
        const auto changed = s;
        CHECK(Engine::undo(s, plan) == Status::conflict_hold);
        CHECK(s == changed);
        return;
    }
    const auto changed = s;
    CHECK(Engine::apply(s, plan) == Status::conflict_hold);
    CHECK(s == changed);
}

TEST_CASE("Incomplete or ambiguous maps never produce patches", "[multiboard_eco]") {
    auto s = chain();
    SECTION("Contact count") {
        port(s, last).pins.pop_back();
        rejected(s, {}, Status::pin_count_mismatch);
    }
    SECTION("Different keys") {
        port(s, last).key = "Y";
        rejected(s, {}, Status::key_mismatch);
    }
    SECTION("Non-bijective map") {
        s.mates.at("link").pin_map = {2, 2};
        rejected(s, {}, Status::invalid_mapping);
    }
    SECTION("A cable cannot use a port twice") {
        s.mates["other"] = s.mates.at("link");
        rejected(s, {}, Status::invalid_mapping);
    }
    SECTION("Missing connector") {
        s.mates.at("link").b.connector = "missing";
        rejected(s, {}, Status::invalid_pin);
    }
    SECTION("Invalid digest or revision overflow") {
        s.boards.at("C").revision = std::numeric_limits<std::uint64_t>::max();
        rejected(s, {{{base, 1}, line("REF")}}, Status::invalid_snapshot);
        s.boards.at("C").snapshot_sha256 = "bad";
        rejected(s, {}, Status::invalid_snapshot);
    }
    SECTION("An unrelated open or mismatch blocks another edit") {
        at(s, last, 2) = {};
        CHECK(Engine::audit(s).opens == 1);
        rejected(s, {{{base, 2}, line("OTHER")}}, Status::open_signal);
        at(s, last, 2) = line("OTHER", Direction::in);
        CHECK(Engine::audit(s).mismatches == 1);
        rejected(s, {{{base, 2}, line("ALT")}}, Status::signal_mismatch);
        s.mates.erase("link");
        CHECK(Engine::audit(s).opens == 4);
    }
    SECTION("Duplicate, contradictory, implicit swap and out of range requests") {
        rejected(s, {{{base, 1}, line("X")}, {{base, 1}, line("Y")}}, Status::ambiguous_edit);
        rejected(s, {{{base, 1}, line("X")}, {{last, 2}, line("Y", Direction::in)}}, Status::ambiguous_edit);
        rejected(s, {{{base, 1}, line("DATA")}}, Status::ambiguous_edit);
        rejected(s, {{{base, 0}, line("X")}}, Status::invalid_pin);
        rejected(s, {{{base, 4}, line("X")}}, Status::invalid_pin);
    }
}
