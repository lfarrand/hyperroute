// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/collab_oplog.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr::collab;
using Session = kr::CollabSessionEngine;

Edit move_part(std::string ref, std::int64_t x) {
    return {std::move(ref), MoveComponent{{x, -100}}};
}

Edit trace(std::string id, std::string net, Point a, Point b, std::string layer = "top") {
    return {std::move(id), AddTrack{std::move(net), std::move(layer), a, b, 100000, 200000}};
}

const Edit& field(const BoardState& state, const std::string& id) {
    for (const auto& e : state.edits)
        if (e.entity == id) return e;
    throw std::logic_error("missing field");
}

void pull(Session& receiver, Session& sender, std::size_t limit = Session::max_delta_ops) {
    for (std::size_t i = 0; i <= sender.log().operations().size(); ++i) {
        const auto count = receiver.receive_delta(sender.sync_delta(receiver.sync_offer(), limit));
        REQUIRE(count <= limit);
        if (!count) return;
    }
    FAIL("delta did not advance");
}

TEST_CASE("Version one identity is byte-defined and independent of history", "[collab]") {
    Session a("a"), b("other");
    const auto first = a.edit(move_part("U1", 1));
    REQUIRE(first.hash == "7f2d9ebc52d18f4bd1f2b1f93345ee6b2d41d6d17c2da105a9ce402b84a43133");
    REQUIRE(a.board().sha256 == "db3cb19a691a1ab8ddcad540f7c9c36def6b5a6a0715faf6e4c04a305481b72f");
    b.edit(move_part("U1", 2));
    b.edit(move_part("U1", 1));
    REQUIRE(a.board().sha256 == b.board().sha256);
    b.edit(trace("T", "N", {10, 10}, {20, 20}));
    b.edit({"T", RemoveTrack{}});
    REQUIRE(a.board().sha256 == b.board().sha256);
}

TEST_CASE("All delivery orders give the same branch winner and undo restores its rival", "[collab]") {
    Session a("a"), b("b"), c("c");
    const auto left = a.edit(move_part("U1", 1));
    const auto right = b.edit(move_part("U1", 2));
    const auto other = c.edit(move_part("U2", 3));
    a.receive(other);
    const auto later = a.edit(move_part("U1", 4));
    const std::array ops{left, right, other, later};
    std::array indices{0, 1, 2, 3};
    std::string expected;
    do {
        Session replica("reader");
        for (auto i : indices) replica.receive(ops[i]);
        const auto state = replica.board();
        REQUIRE(state.conflicts.size() == 1);
        REQUIRE(state.conflicts.front().winner.hash == later.hash);
        REQUIRE(state.conflicts.front().displaced.hash == right.hash);
        if (expected.empty()) expected = state.sha256;
        REQUIRE(state.sha256 == expected);
    } while (std::next_permutation(indices.begin(), indices.end()));
    a.receive(right);
    a.undo(later.hash);
    REQUIRE(a.board().conflicts.at(0).winner.hash == right.hash);
    REQUIRE(std::get<MoveComponent>(field(a.board(), "U1").change).position.x == 2);
}

TEST_CASE("Offline subnetworks converge through packet loss, reorder and duplicate delivery", "[collab]") {
    std::mt19937 rng(695);
    std::string expected;
    for (int run = 0; run < 128; ++run) {
        CAPTURE(run);
        std::array<Session, 3> peers{Session("alice"), Session("bob"), Session("cara")};
        auto& [a, b, c] = peers;
        a.edit(move_part("U1", 0));
        pull(b, a);
        pull(c, a);
        // A and C remain connected. B loses contact after the common genesis.
        a.edit(move_part("U1", 1));
        a.edit(trace("T1", "A", {0, 0}, {4000000, 0}));
        pull(c, a);
        c.edit({"V1", AddVia{"C", {9000000, 2000000}, 250000, 200000}});
        c.edit({"C", UpdateNetProperty{"name", "sense"}});
        pull(a, c);
        b.edit(move_part("U1", 2));
        b.edit(trace("T2", "B", {2000000, -2000000}, {2000000, 2000000}));
        b.edit({"U2", RotateComponent{90000}});
        REQUIRE(a.board().sha256 != b.board().sha256);

        std::vector<Operation> packets = a.log().operations();
        packets.insert(packets.end(), b.log().operations().begin(), b.log().operations().end());
        // Also check a fresh replica under an arbitrary (even non-causal) permutation.
        std::shuffle(packets.begin(), packets.end(), rng);
        Session fresh("fresh");
        for (const auto& op : packets) fresh.receive(op);
        REQUIRE(fresh.log().pending() == 0);
        const auto state = fresh.board();
        REQUIRE(state.edits.size() == 5);
        REQUIRE(state.conflicts.size() == 2);
        REQUIRE(std::get<MoveComponent>(field(state, "U1").change).position.x == 2);
        REQUIRE(std::get<AddTrack>(field(state, "T2").change).net == "B");
        if (run == 0) expected = state.sha256;
        REQUIRE(state.sha256 == expected);

        for (auto& peer : peers) {
            std::shuffle(packets.begin(), packets.end(), rng);
            for (const auto& op : packets) {
                if (rng() % 3 == 0) continue;
                peer.receive(op);
                REQUIRE(peer.receive(op) == Receipt::Duplicate);
            }
        }
        // Heal through the middle peer, with no direct A-to-C connection.
        pull(b, a, 1);
        pull(b, c, 1);
        pull(a, b, 1);
        pull(c, b, 1);
        for (const auto& peer : peers) {
            REQUIRE(peer.log().clock() == fresh.log().clock());
            REQUIRE(peer.log().pending() == 0);
            REQUIRE(peer.log().frontier_hashes() == fresh.log().frontier_hashes());
            const auto actual = peer.board();
            REQUIRE(actual.sha256 == expected);
            REQUIRE(actual.conflicts.size() == 2);
            for (std::size_t i = 0; i < 2; ++i) {
                const auto& conflict = actual.conflicts[i];
                REQUIRE(conflict.code == "CONCURRENT_CONFLICT_RECORD");
                REQUIRE(conflict.winner.op_id.peer_id == "bob");
                REQUIRE(conflict.displaced.op_id.peer_id == "alice");
                REQUIRE(conflict.displaced.hash == state.conflicts[i].displaced.hash);
                REQUIRE(peer.log().digest(conflict.displaced) == conflict.displaced.hash);
            }
        }
    }
}

TEST_CASE("Disjoint changes, including separate net properties and layer scopes, compose", "[collab]") {
    Session a("a"), b("b");
    a.edit(move_part("U1", -1));
    a.edit({"U1", RotateComponent{-90000}});
    a.edit({"N", UpdateNetProperty{"name", std::string("ABC\0DEF", 7)}});
    a.edit(trace("top", "N", {0, 0}, {3000000, 0}));
    b.edit({"N", UpdateNetProperty{"class", "power"}});
    b.edit(trace("other", "M", {0, 0}, {3000000, 0}, "bottom"));
    b.edit(trace("same", "N", {0, 0}, {1500000, 0}));
    b.edit({"Z", EditZone{"Z", "top", {4000000, 0}, {9000000, 9000000}, 200000}});
    b.edit({"P", LockEntity{true}});
    pull(a, b);
    pull(b, a);
    REQUIRE(a.board().conflicts.empty());
    REQUIRE(a.board().edits.size() == 9);
    REQUIRE(a.board().sha256 == b.board().sha256);
    const auto both = a.edit(move_part("U2", 7));
    REQUIRE(both.parent_op_hashes.size() == 2);
    REQUIRE(both.op_id.lamport_tick == 6);
    REQUIRE(both.op_id.seq == 5);
    REQUIRE(a.log().frontier_hashes().size() == 1);
}

TEST_CASE("Clearance uses actual capsules, through vias and solid zone interiors", "[collab]") {
    auto conflicts = [](Edit first, Edit second) {
        Session a("a"), b("b");
        a.edit(std::move(first));
        a.receive(b.edit(std::move(second)));
        return a.board().conflicts.size();
    };
    const auto base = trace("T", "A", {0, 0}, {4000000, 0});
    REQUIRE(conflicts(base, trace("S", "B", {0, 399999}, {1000000, 399999})) == 1);
    REQUIRE(conflicts(base, trace("S", "B", {0, 400000}, {1000000, 400000})) == 0);
    REQUIRE(conflicts(trace("S", "B", {0, 0}, {4000000, 4000000}),
                      trace("T", "A", {0, 1000000}, {3000000, 4000000})) == 0);
    const Edit via{"V", AddVia{"B", {3000000, 0}, 200000, 200000}};
    REQUIRE(conflicts(base, via) == 1);
    const Edit zone{"Z", EditZone{"Z", "bottom", {0, -1000000}, {5000000, 1000000}, 0}};
    REQUIRE(conflicts(zone, via) == 1);
    REQUIRE(conflicts(via, zone) == 1);
    REQUIRE(conflicts(zone, trace("X", "A", {-1000000, 0}, {6000000, 0}, "bottom")) == 1);
    REQUIRE(conflicts(zone, {"Y", EditZone{"Y", "bottom", {6000000, 0}, {7000000, 9}, 0}}) == 0);
    Session a("a");
    a.edit(base);
    a.edit(via);
    REQUIRE(a.board().conflicts.at(0).code == "CLEARANCE_CONFLICT_RECORD");
}

TEST_CASE("Delete versus reroute and net renames preserve both review branches", "[collab]") {
    Session a("a"), b("b");
    a.edit(trace("T", "N", {0, 0}, {100, 100}));
    pull(b, a);
    a.edit(trace("T", "N", {0, 0}, {300, 100}));
    b.edit({"T", RemoveTrack{}});
    b.edit({"N", UpdateNetProperty{"name", "power"}});
    a.edit({"N", UpdateNetProperty{"name", "return"}});
    pull(a, b);
    pull(b, a);
    const auto state = a.board();
    REQUIRE(state.sha256 == b.board().sha256);
    REQUIRE(state.edits.size() == 1);
    REQUIRE(state.conflicts.size() == 2);
    REQUIRE(std::get<UpdateNetProperty>(state.edits.front().change).value == "power");
    REQUIRE(std::get<AddTrack>(state.conflicts.back().displaced.edit.change).b.x == 300);
    REQUIRE(std::holds_alternative<RemoveTrack>(state.conflicts.back().winner.edit.change));
}

TEST_CASE("Compensation retracts only the author's edit and survives exact replay", "[collab]") {
    Session a("a", "base"), b("b", "base");
    const auto initial = a.board().sha256;
    const auto first = a.edit(move_part("U1", 1));
    const auto second = a.edit(move_part("U1", 2));
    std::stringstream journal;
    const auto offset = a.checkpoint(journal);
    pull(b, a);
    const auto remote = b.edit(move_part("U2", 22));
    pull(a, b);
    REQUIRE_THROWS_AS(a.undo(remote.hash), std::invalid_argument);
    REQUIRE_THROWS_AS(a.undo("unknown"), std::invalid_argument);
    const auto undo = a.undo(second.hash);
    REQUIRE_THROWS_AS(a.undo(undo.hash), std::invalid_argument);
    REQUIRE_THROWS_AS(a.undo(second.hash), std::invalid_argument);
    REQUIRE(std::get<MoveComponent>(field(a.board(), "U1").change).position.x == 1);
    pull(b, a);
    REQUIRE(a.board().sha256 == b.board().sha256);
    REQUIRE(a.board().edits.size() == 2);
    b.edit(move_part("U1", 3));
    pull(a, b);
    a.undo(first.hash);
    REQUIRE(std::get<MoveComponent>(field(a.board(), "U1").change).position.x == 3);
    REQUIRE(a.board().sha256 == b.board().sha256);
    REQUIRE(a.board().sha256 != initial);
    REQUIRE(a.checkpoint(journal, offset) == a.log().operations().size());
    Session recovered("a", "base");
    recovered.recover(journal);
    REQUIRE(recovered.board().sha256 == a.board().sha256);
    REQUIRE(recovered.edit(move_part("U3", 5)).hash == a.edit(move_part("U3", 5)).hash);
    REQUIRE_THROWS_AS(recovered.recover(journal), std::invalid_argument);
    std::istringstream torn(journal.str().substr(0, journal.str().size() - 1));
    Session blank("x", "base");
    REQUIRE_THROWS_AS(blank.recover(torn), std::invalid_argument);
    REQUIRE(blank.log().operations().empty());
    journal.setstate(std::ios::badbit);
    REQUIRE_THROWS_AS(a.checkpoint(journal), std::ios_base::failure);
}

TEST_CASE("Only a complete verified causal history can occupy a peer sequence", "[collab]") {
    Session a("a"), b("b");
    const auto one = a.edit(move_part("R1", 1));
    const auto two = a.edit(move_part("R2", 2));
    const auto three = a.edit(move_part("R3", 3));
    auto forged = two;
    forged.edit = move_part("R2", 99);
    REQUIRE(b.receive(forged) == Receipt::Invalid);
    forged.op_id.lamport_tick = 99;
    forged.hash = b.log().digest(forged);
    REQUIRE(b.receive(forged) == Receipt::Buffered);
    REQUIRE(b.receive(three) == Receipt::Buffered);
    REQUIRE(b.receive(two) == Receipt::Buffered);
    REQUIRE(b.receive(two) == Receipt::Duplicate);
    REQUIRE(b.log().pending() == 3);
    REQUIRE(b.board().edits.empty());
    REQUIRE(b.receive(one) == Receipt::Accepted);
    REQUIRE(b.log().pending() == 0);
    REQUIRE(b.log().rejected_pending() == 1);
    REQUIRE(b.board().sha256 == a.board().sha256);
    REQUIRE(b.receive(one) == Receipt::Duplicate);
    REQUIRE(b.receive(forged) == Receipt::Invalid);
    forged = three;
    forged.op_id.seq = 0;
    REQUIRE(b.receive(forged) == Receipt::Invalid);
    forged = two;
    forged.parent_op_hashes.push_back(one.hash);
    REQUIRE(b.receive(forged) == Receipt::Invalid);
    forged = one;
    forged.edit.entity.clear();
    REQUIRE(b.receive(forged) == Receipt::Invalid);
    REQUIRE_THROWS_AS(b.edit({"V", AddVia{"N", {}, -1, 0}}), std::invalid_argument);
    REQUIRE_THROWS_AS(b.edit({"X", Undo{std::string(64, '0')}}), std::invalid_argument);
    REQUIRE_THROWS_AS(b.edit({"Z", EditZone{"Z", "top", {1, 1}, {}, 0}}), std::invalid_argument);
    REQUIRE_THROWS_AS(b.edit({"", LockEntity{false}}), std::invalid_argument);
    REQUIRE_THROWS_AS(b.edit(trace("t", "N", {}, {})), std::invalid_argument);
}

TEST_CASE("Bounded pending queue still admits the missing parent at capacity", "[collab]") {
    Session a("a"), b("b");
    const auto root = a.edit(move_part("U", 1));
    auto child = a.edit(move_part("U", 2));
    for (std::size_t i = 0; i < kr::CausalOpLog::max_pending; ++i) {
        child.parent_op_hashes = {kr::input_sha256(std::to_string(i))};
        child.hash = a.log().digest(child);
        REQUIRE(b.receive(child) == Receipt::Buffered);
    }
    REQUIRE(b.receive(a.log().operations().back()) == Receipt::Full);
    REQUIRE(b.receive(root) == Receipt::Accepted);
    REQUIRE(b.receive(a.log().operations().back()) == Receipt::Accepted);
    REQUIRE(b.log().pending() == 0);
    REQUIRE(b.log().rejected_pending() == kr::CausalOpLog::max_pending);
    REQUIRE(b.board().sha256 == a.board().sha256);
}

TEST_CASE("A full frontier fits the protocol and an established author can join every branch", "[collab]") {
    Session hub("0"), observer("observer");
    for (std::size_t i = 0; i < kr::CausalOpLog::max_peers; ++i) {
        const auto id = std::to_string(i);
        Session writer(id);
        REQUIRE(hub.receive(writer.edit({id, LockEntity{true}})) == Receipt::Accepted);
    }
    REQUIRE(hub.log().frontier_hashes().size() == kr::CausalOpLog::max_peers);
    REQUIRE(hub.receive(observer.edit(move_part("U", 0))) == Receipt::Full);
    const auto joined = hub.edit({"0", LockEntity{false}});
    REQUIRE(joined.parent_op_hashes.size() == kr::CausalOpLog::max_peers);
    Session replica("replica");
    pull(replica, hub);
    REQUIRE(replica.board().sha256 == hub.board().sha256);
    REQUIRE(replica.board().edits.size() == kr::CausalOpLog::max_peers);
    REQUIRE(replica.board().conflicts.empty());
}

TEST_CASE("Frames reject corruption, invalid inner operations and foreign genesis atomically", "[collab]") {
    Session a("a"), b("b"), other("c", "different board");
    a.edit(move_part("U", 0));
    const auto second = a.edit({"N", UpdateNetProperty{"name", "unique-property"}});
    const auto offer = b.sync_offer();
    auto delta = a.sync_delta(offer);
    REQUIRE_THROWS_AS(a.sync_delta(offer, 0), std::invalid_argument);
    REQUIRE_THROWS_AS(a.sync_delta(offer, Session::max_delta_ops + 1), std::invalid_argument);
    REQUIRE_THROWS_AS(a.sync_delta(other.sync_offer()), std::invalid_argument);
    REQUIRE_THROWS_AS(other.receive_delta(delta), std::invalid_argument);
    REQUIRE_THROWS_AS(b.receive_delta(offer), std::invalid_argument);
    REQUIRE_THROWS_AS(b.receive_delta(delta.substr(1)), std::invalid_argument);
    REQUIRE_THROWS_AS(b.receive_delta(delta + "x"), std::invalid_argument);
    REQUIRE_THROWS_AS(b.receive_delta(""), std::invalid_argument);
    REQUIRE(other.receive(second) == Receipt::Invalid);
    auto unknown = delta;
    const auto entity = unknown.find("U", 8 + 5 + 64 + 8);
    REQUIRE(entity != std::string::npos);
    unknown.at(entity + 8) = 99;  // Low byte of the first change tag.
    unknown.replace(unknown.size() - 64, 64, kr::input_sha256(unknown.substr(8, unknown.size() - 72)));
    REQUIRE_THROWS_AS(b.receive_delta(unknown), std::invalid_argument);
    delta.at(delta.find("unique-property")) ^= 1;
    REQUIRE_THROWS_AS(b.receive_delta(delta), std::invalid_argument);
    // Recompute only the outer checksum. The second operation still fails.
    delta.replace(delta.size() - 64, 64, kr::input_sha256(delta.substr(8, delta.size() - 72)));
    REQUIRE_THROWS_AS(b.receive_delta(delta), std::invalid_argument);
    REQUIRE(b.log().operations().empty());
    REQUIRE(b.log().pending() == 0);
    for (int i = 0; i < 80; ++i) a.edit(move_part("U", i));
    const auto first_page = a.sync_delta(offer);
    REQUIRE(b.receive_delta(first_page) == Session::max_delta_ops);
    REQUIRE(b.receive_delta(first_page) == Session::max_delta_ops);
    REQUIRE(b.log().operations().size() == Session::max_delta_ops);
    pull(b, a);
    REQUIRE(b.board().sha256 == a.board().sha256);
}

TEST_CASE("Presence times out on the caller's logical clock and reconnects on an offer", "[collab]") {
    Session a("a"), b("b");
    REQUIRE_FALSE(a.partitioned("b", 5));
    REQUIRE_FALSE(a.cursor("b"));
    a.sync_delta(b.sync_offer({3, -4}));
    REQUIRE(a.cursor("b") == Point{3, -4});
    a.advance(4);
    REQUIRE_FALSE(a.partitioned("b", 5));
    a.advance(5);
    REQUIRE(a.partitioned("b", 5));
    a.sync_delta(b.sync_offer({1, 2}));
    REQUIRE_FALSE(a.partitioned("b", 5));
    REQUIRE_THROWS_AS(a.advance(0), std::invalid_argument);
    REQUIRE(a.board().sha256 == b.board().sha256);
}

TEST_CASE("Region and functional group leases warn without veto and expire at the boundary", "[collab]") {
    kr::RegionLeaseManager leases;
    const BBoxMm box{0, 0, 10, 10};
    const auto own = leases.acquire({"a", box, "power", "top", 5});
    REQUIRE(own.overlapping_peers.empty());
    REQUIRE(leases.acquire({"a", box, {}, {}, 1}).overlapping_peers.empty());
    leases.advance(1);
    REQUIRE(leases.acquire({"c", box, {}, "bottom", 2}).overlapping_peers.empty());
    REQUIRE(leases.acquire({"b", BBoxMm{10, 10, 11, 11}, {}, "top", 1}).overlapping_peers ==
            std::set<std::string>{"a"});
    const auto group = leases.acquire({"d", std::nullopt, "power", {}, 5});
    REQUIRE(group.overlapping_peers == std::set<std::string>{"a"});
    REQUIRE_FALSE(leases.release("a", group.id));
    REQUIRE(leases.release("d", group.id));
    leases.advance(5);
    REQUIRE_FALSE(leases.release("a", own.id));
    REQUIRE(leases.acquire({"x", box, "power", {}, 1}).overlapping_peers.empty());
    REQUIRE_THROWS_AS(leases.advance(4), std::invalid_argument);
    REQUIRE_THROWS_AS(leases.acquire({"x", box, {}, {}, 0}), std::invalid_argument);
    REQUIRE_THROWS_AS(leases.acquire({"x", {}, {}, {}, 1}), std::invalid_argument);
    REQUIRE_THROWS_AS(leases.acquire({"x", BBoxMm{0, 1, 1, 0}, {}, {}, 1}), std::invalid_argument);
    leases.advance(std::numeric_limits<Tick>::max());
    REQUIRE_THROWS_AS(leases.acquire({"x", box, {}, {}, 1}), std::invalid_argument);
}

}  // namespace
