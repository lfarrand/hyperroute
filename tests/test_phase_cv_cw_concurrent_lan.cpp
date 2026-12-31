// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/concurrent_lan_session.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <future>
#include <stdexcept>

namespace {
using namespace kr::concurrent;
using kr::collab::Receipt;
const Polygon outline{{0, 0}, {90000, 0}, {90000, 90000}, {40000, 90000}, {0, 60000}};
const std::string local = "127.0.0.1";
const std::array<std::string, 4> ids{"sheet", "matrix", "route-A", "route-B"};

Edit line(std::string id = "line", std::string net = "CLK", int y = 20000) {
    return {Kind::Track, id, "top", {}, {net}, {{10000, y}, {80000, y}}, 1000, 1500};
}
Edit zone() { return {Kind::Pour, "plane", "top", {}, {"GND"}, outline, 0, 1000}; }

std::array<Revision, 4> proposals(const ProjectReconciler& p) {
    return {{p.propose(ids[0], {{Kind::Symbol, "U1", "sheet", "amp", {}, {{10, 20}}},
                                {Kind::Move, "U1", "sheet", {}, {}, {{30, 20}}},
                                {Kind::Value, "U1", "sheet", "new", {}, {}},
                                {Kind::Pin, "U1.1", "sheet", "in", {"DATA"}, {{30, 20}}},
                                {Kind::Wire, "w", "sheet", {}, {"DATA"}, {{30, 20}, {30, 90}}},
                                {Kind::Label, "label", "sheet", "data", {"DATA"}, {{30, 90}}}}),
             p.propose(ids[1], {{Kind::ECSet, "delay", "bus", "max delay", {"DATA"}, {}},
                                {Kind::PCSet, "width", "bus", {}, {"DATA"}, {}, 0, 0, 4000},
                                {Kind::SCSet, "space", "bus", {}, {"DATA"}, {}, 0, 5000}}),
             p.propose(ids[2], {line(), zone(), {Kind::Placement, "U1", "top", {}, {}, {{12000, 9000}}}}),
             p.propose(ids[3], {{Kind::Via, "via", {}, {}, {"AUX"}, {{50000, 22500}}, 1000, 500},
                                {Kind::Arc,
                                 "arc",
                                 "top",
                                 {},
                                 {"AUX"},
                                 {{10000, 50000}, {20000, 40000}, {30000, 50000}},
                                 1000}})}};
}

void equal(const Snapshot& a, const Snapshot& b) {
    CHECK(a.fields == b.fields);
    CHECK(a.pours == b.pours);
    CHECK(a.hazards == b.hazards);
    CHECK(a.conflicts == b.conflicts);
    CHECK(a.project_sha256 == b.project_sha256);
    CHECK(a.board_sha256 == b.board_sha256);
    CHECK(a.poured_sha256 == b.poured_sha256);
}

TEST_CASE("Local collaboration defaults to offline, private literal addresses only", "[offline]") {
    LanSession host;
    LanPeer peer("a");
    CHECK_FALSE(host.serve_one());
    CHECK(host.snapshot().project_sha256 == peer.project().snapshot().project_sha256);
    CHECK_THROWS(peer.sync());
    CHECK_THROWS(peer.next());
    for (std::string a : {"127.0.0.1", "10.0.0.1", "172.16.0.8", "172.31.255.254", "192.168.1.2"})
        CHECK(allowed_address(a));
    for (std::string a : {"0.0.0.0", "1.1.1.1", "localhost", "127.0.0.2", "::1", "172.15.255.255",
                          "172.32.0.0", "192.169.1.2", "10.0.1", "10.0.0.1 "}) {
        CHECK_FALSE(allowed_address(a));
        CHECK_THROWS(host.listen(a, random_secret()));
        CHECK_THROWS(peer.connect(a, 1, random_secret()));
    }
    CHECK_FALSE(allowed_address(std::string("127.0.0.1\0a", 11)));
    CHECK_THROWS(host.listen(local, {}));
    CHECK_THROWS(peer.connect(local, 1, {}));
}

TEST_CASE("Frame authentication covers ciphertext, nonce sequence and tag", "[offline]") {
    auto key = random_secret();
    Frames tx(key), rx(key), wrong(random_secret());
    CHECK_THROWS(Frames(Secret{}));
    std::string body("secret\0edit", 11);
    auto a = tx.seal(body), b = tx.seal("after");
    CHECK(a.find(body) == std::string::npos);
    CHECK_THROWS(wrong.open(a));
    CHECK_THROWS(rx.open("plain"));
    CHECK_THROWS(rx.open(b));
    auto changed = a;
    changed.front() ^= 1;
    CHECK_THROWS(rx.open(changed));
    changed = a;
    changed.back() ^= 1;
    CHECK_THROWS(rx.open(changed));
    CHECK(rx.open(a) == body);
    CHECK_THROWS(rx.open(a));
    CHECK(rx.open(b) == "after");
    CHECK_THROWS(rx.open(b));
    CHECK_THROWS(tx.seal(std::string(1U << 20, 'x')));
}

TEST_CASE("Lock requests are atomic across names and actual polygon boundaries", "[offline]") {
    LockTable locks;
    CHECK_FALSE(locks.acquire("a", {}));
    CHECK_FALSE(locks.acquire("a", {{}, {}, {{{0, 0}, {1, 2}, {1, 2}}}}));
    CHECK_FALSE(valid_region({{0, 0}, {1, 1}, {0, 1}, {1, 0}}));
    CHECK_FALSE(valid_region({{1, 1}, {2, 2}}));
    REQUIRE(locks.acquire("a", {{"power"}, {"U1"}, {outline}}));
    CHECK(locks.acquire("a", {{"power"}, {"U2"}, {outline}}));
    CHECK_FALSE(locks.acquire("b", {{"x"}, {"U2"}, {}}));
    CHECK_FALSE(locks.acquire("b", {{"power"}, {"free"}, {}}));
    CHECK(locks.acquire("c", {{"x"}, {"free"}, {}}));
    CHECK_FALSE(locks.acquire("b", {{}, {}, {{{80000, 80000}, {100000, 80000}, {80000, 100000}}}}));
    CHECK(locks.acquire("b", {{}, {}, {{{0, 89000}, {2000, 89000}, {0, 87000}}}}));
    CHECK_FALSE(locks.permits("b", line()));
    CHECK_FALSE(locks.permits("b", line("outside", "power", 100000)));
    CHECK(locks.permits("b", line("U1", "a", 100000)));
    CHECK_FALSE(locks.permits("b", Edit{Kind::Placement, "U1", "top", {}, {}, {{0, 100000}}}));
    CHECK(locks.permits("a", line()));
    CHECK(locks.permits("b", line("outside", "a", 100000)));
    CHECK_FALSE(locks.permits("b", proposals(ProjectReconciler{})[3].edits.back()));
    locks.release("a");
    CHECK(locks.permits("b", line()));
}

TEST_CASE("Four seats converge across 24 orders and out-of-order causal catch-up", "[offline]") {
    ProjectReconciler reference("board");
    const auto batch = proposals(reference);
    for (auto& rev : batch) REQUIRE(reference.receive(rev) == Receipt::Accepted);
    auto state = reference.snapshot();
    REQUIRE(state.conflicts.empty());
    REQUIRE(state.fields.size() == 14);
    REQUIRE(state.pours.at("plane").size() >= 3);
    REQUIRE(state.hazards.size() == 1);
    CHECK(state.hazards.front() == Hazard{"clearance", "line", "via", ids[2], ids[3], 1500});
    CHECK(state.poured_sha256 != kr::input_sha256(""));
    Edit erase = line();
    erase.erase = true;
    erase.points.clear();
    auto heal = reference.propose(ids[2], {erase});
    REQUIRE(reference.receive(heal) == Receipt::Accepted);
    CHECK(reference.snapshot().hazards.empty());
    CHECK(reference.snapshot().poured_sha256 != state.poured_sha256);
    std::array<int, 4> order{0, 1, 2, 3};
    int count = 0;
    do {
        ProjectReconciler seat("board", 4), rejoining("board", 4);
        CHECK(rejoining.receive(heal) == Receipt::Buffered);
        for (int i : order) {
            auto rev = Revision::decode(batch[i].encode());
            REQUIRE(seat.receive(rev) == Receipt::Accepted);
            REQUIRE(rejoining.receive(rev) == Receipt::Accepted);
            CHECK(seat.receive(rev) == Receipt::Duplicate);
        }
        equal(seat.snapshot(), state);
        equal(rejoining.snapshot(), reference.snapshot());
        CHECK(rejoining.history().back().hash == heal.hash);
        ++count;
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(count == 24);
}

TEST_CASE("Concurrent net changes and rules defer atomic batches with both histories", "[offline]") {
    for (auto change : std::vector<Edit>{{Kind::Net, "CLK", "sheet", "clock", {"CLK"}, {}},
                                         {Kind::Net, "CLK", "sheet", {}, {"CLK"}, {}, 0, 0, 0, true},
                                         {Kind::SCSet, "tight", "bus", {}, {"CLK"}, {}, 0, 9000},
                                         line()}) {
        ProjectReconciler a, b;
        auto left = a.propose("a", {change});
        auto right = b.propose("b", {line(), zone()});
        CHECK(a.receive(left) == Receipt::Accepted);
        CHECK(a.receive(right) == Receipt::Accepted);
        CHECK(b.receive(right) == Receipt::Accepted);
        CHECK(b.receive(left) == Receipt::Accepted);
        equal(a.snapshot(), b.snapshot());
        REQUIRE(a.snapshot().conflicts.size() == 1);
        CHECK(a.snapshot().conflicts.front().first == left.hash);
        CHECK(a.snapshot().conflicts.front().second == right.hash);
        CHECK(a.snapshot().fields.empty());
        CHECK(a.history().size() == 2);
        auto reviewed = a.propose("a", {line("reviewed", "AUX")});
        CHECK(a.receive(reviewed) == Receipt::Accepted);
        CHECK(b.receive(reviewed) == Receipt::Accepted);
        equal(a.snapshot(), b.snapshot());
        CHECK(a.snapshot().fields.size() == 1);
    }
}

TEST_CASE("Dirty DFM preserves clean pairs, honours layers, geometry and class floors", "[offline]") {
    ProjectReconciler p({}, 4);
    auto update = [&](std::string peer, std::vector<Edit> edits) {
        REQUIRE(p.receive(p.propose(peer, std::move(edits))) == Receipt::Accepted);
    };
    auto bottom = line("bottom", "AUX");
    bottom.scope = "bottom";
    update("one", {line(), bottom, line("parallel", "DATA", 23500)});
    CHECK(p.snapshot().hazards.empty());
    update("two", {{Kind::PCSet, "width", "bus", {}, {"CLK"}, {}, 0, 2000, 3000}});
    auto h = p.snapshot().hazards;
    REQUIRE(h.size() == 2);
    CHECK(h[0].code == "clearance");
    CHECK(h[1] == Hazard{"width", "line", "width", "one", "two", 3000});
    update("three", {zone()});
    CHECK(p.snapshot().hazards == h);
    auto before = p.snapshot().poured_sha256;
    update("two", {line("parallel", "DATA", 30000)});
    CHECK(p.snapshot().hazards.size() == 1);
    CHECK(p.snapshot().poured_sha256 != before);
    auto plane = zone();
    plane.id = "other";
    plane.nets = {"VCC"};
    plane.points = {{50000, 50000}, {60000, 50000}, {60000, 60000}, {50000, 60000}};
    update("one", {plane});
    CHECK(p.snapshot().pours.size() == 2);
    auto curve = proposals(p)[3].edits.back();
    auto second = curve;
    second.id = "curve2";
    second.nets = {"CLK"};
    update("one", {curve, second});
    REQUIRE(p.snapshot().hazards.size() > 2);
    auto moved = second;
    for (auto& pt : moved.points) pt.y += 200000;
    update("two", {moved});
    CHECK(p.snapshot().hazards.size() == 2);
}

TEST_CASE("Malformed revisions cannot mutate the visible snapshot", "[offline]") {
    ProjectReconciler p;
    auto a = p.propose("one", {line()});
    auto initial = p.snapshot();
    CHECK_THROWS(Revision::decode(a.encode() + "x"));
    CHECK_THROWS(Revision::decode(a.encode().substr(0, 10)));
    CHECK_THROWS(Revision::decode(std::string(8, '\xff')));
    CHECK_THROWS(p.propose("one", {line(), line()}));
    CHECK_THROWS(p.propose("one", {}));
    CHECK(ProjectReconciler("different").receive(a) == Receipt::Invalid);
    a.edits.front().radius++;
    CHECK(p.receive(a) == Receipt::Invalid);
    a.edits.front().points.clear();
    CHECK(p.receive(a) == Receipt::Invalid);
    equal(p.snapshot(), initial);
}

} // namespace

TEST_CASE("Encrypted host authenticates session, genesis and unique seat", "[lan][live_view]") {
    LanSession host("base");
    auto key = random_secret();
    auto port = host.listen(local, key);
    CHECK_THROWS(host.listen(local, key));
    auto accept = [&] { return std::async(std::launch::async, [&] { return host.serve_one(); }); };
    auto wrong = accept();
    LanPeer guest("seat", "base");
    CHECK_THROWS(guest.connect(local, port, random_secret()));
    CHECK_FALSE(wrong.get());
    auto mismatch = accept();
    CHECK_THROWS(LanPeer("seat", "foreign").connect(local, port, key));
    CHECK_FALSE(mismatch.get());
    auto joined = accept();
    {
        LanPeer user("seat", "base");
        user.connect(local, port, key);
        auto again = accept();
        CHECK_THROWS(guest.connect(local, port, key));
        CHECK_FALSE(again.get());
        REQUIRE(user.acquire({{"DATA"}, {}, {}}));
        // Abrupt close releases ownership.
    }
    CHECK_FALSE(joined.get());
    auto reconnect = accept();
    guest.connect(local, port, key);
    CHECK(guest.acquire({{"DATA"}, {}, {}}));
    guest.disconnect();
    CHECK(reconnect.get());
}

TEST_CASE("Four live editor threads broadcast, arbitrate and replay on reconnect", "[lan][live_view]") {
    LanSession host("board", 4);
    auto token = random_secret();
    auto port = host.listen(local, token);
    std::array<std::future<bool>, 4> servers;
    std::array<LanPeer, 4> seats{{LanPeer{ids[0], "board", 1}, LanPeer{ids[1], "board", 4},
                                  LanPeer{ids[2], "board", 1}, LanPeer{ids[3], "board", 4}}};
    auto join = [&](int i) {
        servers[i] = std::async(std::launch::async, [&] { return host.serve_one(); });
        seats[i].connect(local, port, token);
    };
    for (int i = 0; i < 4; ++i) join(i);
    Presence cursor{{-1, 57}, {"U1", "line"}};
    REQUIRE(seats[0].announce(cursor));
    seats[3].next();
    REQUIRE(seats[3].presence().at(ids[0]) == cursor);
    REQUIRE(seats[0].acquire({{"CLK"}, {"U1"}, {outline}}));
    CHECK_FALSE(seats[2].acquire({{"new"}, {"U1"}, {}}));
    CHECK(seats[1].acquire({{"new"}, {}, {}}));
    CHECK_FALSE(seats[3].acquire({{}, {}, {outline}}));
    const auto concurrent = proposals(seats[0].project());
    CHECK_FALSE(seats[2].publish(concurrent[2]));
    CHECK_FALSE(seats[2].publish(concurrent[3]));
    CHECK_FALSE(seats[3].publish(concurrent[3]));
    CHECK(host.snapshot().fields.empty());
    REQUIRE(seats[0].release());
    auto bad = concurrent[2];
    bad.edits.front().radius++;
    CHECK_FALSE(seats[2].publish(bad));
    std::array<std::future<bool>, 4> send;
    for (int i = 0; i < 4; ++i)
        send[i] = std::async(std::launch::async, [&, i] { return seats[i].publish(concurrent[i]); });
    for (auto& f : send) REQUIRE(f.get());
    CHECK(seats[2].publish(concurrent[2]));
    auto stable = host.snapshot();
    REQUIRE(stable.fields.size() == 14);
    REQUIRE(stable.hazards.size() == 1);
    for (auto& seat : seats) {
        REQUIRE(seat.sync());
        equal(seat.project().snapshot(), stable);
    }
    REQUIRE(seats[1].acquire({{}, {}, {outline}}));
    auto moved = seats[2].project().propose(ids[2], {line("line", "CLK", 200000)});
    CHECK_FALSE(seats[2].publish(moved));
    equal(host.snapshot(), stable);
    seats[1].disconnect();
    CHECK(servers[1].get());
    REQUIRE(seats[2].publish(moved));
    CHECK_FALSE(seats[2].presence().contains(ids[1]));
    CHECK(host.snapshot().hazards.empty());
    CHECK(host.snapshot().poured_sha256 != stable.poured_sha256);
    join(1);
    equal(seats[1].project().snapshot(), host.snapshot());

    // Reuse four connections to deliver each permutation of four sibling
    // transactions. Each round starts at the same frontier on every seat.
    std::array<int, 4> order{0, 1, 2, 3};
    int round = 0;
    do {
        auto batch = proposals(seats[1].project());
        auto oracle = seats[1].project();
        for (auto& rev : batch) REQUIRE(oracle.receive(rev) == Receipt::Accepted);
        for (auto i : order) REQUIRE(seats[i].publish(batch[i]));
        for (auto& seat : seats) {
            REQUIRE(seat.sync());
            equal(seat.project().snapshot(), oracle.snapshot());
        }
        ++round;
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(round == 24);
    for (auto& seat : seats) seat.disconnect();
    for (auto& f : servers) CHECK(f.get());
    LanSession stale("board");
    auto stalePort = stale.listen(local, token);
    auto refused = std::async(std::launch::async, [&] { return stale.serve_one(); });
    CHECK_THROWS(seats[0].connect(local, stalePort, token));
    CHECK_FALSE(refused.get());
    equal(seats[0].project().snapshot(), host.snapshot());
}

TEST_CASE("Deletion cannot orphan a routed net and causal recreation is explicit", "[offline]") {
    ProjectReconciler p;
    auto commit = [&](std::vector<Edit> edits) {
        auto rev = p.propose("author", std::move(edits));
        REQUIRE(p.receive(rev) == Receipt::Accepted);
        return rev.hash;
    };
    Edit net{Kind::Net, "CLK", "sheet", "clock", {"CLK"}, {}};
    auto source = commit({net, line()});
    net.erase = true;
    auto denied = commit({net, zone()});
    REQUIRE(p.snapshot().conflicts.size() == 1);
    CHECK(p.snapshot().conflicts.front() == Conflict{denied, source, "deleted net"});
    CHECK(p.snapshot().fields.size() == 2);
    CHECK(p.snapshot().pours.empty());
    auto drop = line();
    drop.erase = true;
    commit({net, drop});
    CHECK(p.snapshot().fields.empty());
    commit({line()});
    CHECK(p.snapshot().conflicts.size() == 2);
    CHECK(p.snapshot().fields.empty());
    net.erase = false;
    commit({line(), net});
    CHECK(p.snapshot().fields.contains({Kind::Track, "line"}));
    auto replacement = proposals(p)[3].edits.back();
    replacement.id = "line";
    commit({replacement});
    CHECK_FALSE(p.snapshot().fields.contains({Kind::Track, "line"}));
    CHECK(p.snapshot().fields.contains({Kind::Arc, "line"}));
}

TEST_CASE("Component deletion racing placement is held on both replicas", "[offline]") {
    ProjectReconciler a, b;
    auto drop = a.propose("sch", {{Kind::Symbol, "Q1", "sheet", {}, {}, {}, 0, 0, 0, true}});
    auto place = b.propose("pcb", {{Kind::Placement, "Q1", "top", {}, {}, {{500, 500}}}});
    for (auto r : {drop, place}) CHECK(a.receive(r) == Receipt::Accepted);
    for (auto r : {place, drop}) CHECK(b.receive(r) == Receipt::Accepted);
    equal(a.snapshot(), b.snapshot());
    REQUIRE(a.snapshot().conflicts.size() == 1);
    CHECK(a.snapshot().conflicts[0].reason == "component deletion");
}

TEST_CASE("Two through four routers cut and heal the same polygon across all delivery orders", "[offline]") {
    ProjectReconciler seed;
    auto initial = seed.propose("owner", {zone()});
    REQUIRE(seed.receive(initial) == Receipt::Accepted);
    const auto uncut = seed.snapshot().poured_sha256;
    std::vector<Revision> cuts;
    for (int i = 0; i < 4; ++i) {
        auto seat = "router" + std::to_string(i);
        cuts.push_back(seed.propose(
            seat, {line("track" + seat, seat, 10000 + 15000 * i),
                   {Kind::Via, "via" + seat, {}, {}, {seat}, {{20000, 15000 + 15000 * i}}, 1000}}));
    }
    for (int count = 2; count <= 4; ++count) {
        auto serial = seed;
        std::vector<int> order;
        for (int i = 0; i < count; ++i) {
            order.push_back(i);
            REQUIRE(serial.receive(cuts[i]) == Receipt::Accepted);
        }
        CHECK(serial.snapshot().poured_sha256 != uncut);
        CHECK(serial.snapshot().pours.at("plane").size() == 1 + 2 * order.size());
        // Invalidate every region with a new floor. Four workers now have
        // at least four distinct regions even in the two-router case.
        auto rule = serial.propose(
            "matrix",
            {{Kind::SCSet, "gap", "signals", {}, {"router0", "router1", "router2", "router3"}, {}, 0, 9000}});
        REQUIRE(serial.receive(rule) == Receipt::Accepted);
        REQUIRE_FALSE(serial.snapshot().hazards.empty());
        CHECK(serial.snapshot().hazards.front().first_peer != serial.snapshot().hazards.front().second_peer);
        do {
            ProjectReconciler parallel({}, 4);
            REQUIRE(parallel.receive(initial) == Receipt::Accepted);
            for (auto i : order) REQUIRE(parallel.receive(cuts[i]) == Receipt::Accepted);
            REQUIRE(parallel.receive(rule) == Receipt::Accepted);
            equal(parallel.snapshot(), serial.snapshot());
        } while (std::next_permutation(order.begin(), order.end()));
        for (int i = 0; i < count; ++i) {
            auto remove = cuts[i].edits;
            for (auto& e : remove) e.erase = true;
            REQUIRE(serial.receive(serial.propose(cuts[i].id.peer_id, remove)) == Receipt::Accepted);
        }
        CHECK(serial.snapshot().poured_sha256 == uncut);
        CHECK(serial.snapshot().hazards.empty());
    }
}
