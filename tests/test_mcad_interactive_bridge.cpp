// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mcad_interactive_bridge.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <stdexcept>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace {
using namespace kr;
constexpr int mm = 1000000;
constexpr auto ecad = McadSide::ECAD;
constexpr auto mcad = McadSide::MCAD;
constexpr auto accept = IdxDecision::Accept;
constexpr auto reject = IdxDecision::Reject;
using State = McadState;

IdxPoint pt(int x, int y) { return {x * mm, y * mm}; }

McadHostSession assembly() {
    McadHostSession h;
    h.datum = {{4, -2, 3}, 1, "mm", "right"};
    h.clearance_nm = mm;
    h.board.transaction = "start";
    h.board.sequence = 7;
    h.board.board_sha256 = input_sha256("assembly");
    h.board.base_sha256 = input_sha256("rules");
    auto& items = h.board.items;
    auto add = [&](std::string id, IdxKind kind, IdxShape shape, std::vector<IdxPoint> points) -> IdxItem& {
        auto& item = items[id];
        item.kind = kind;
        item.shape = shape;
        item.points = std::move(points);
        item.source = input_sha256(id);
        return item;
    };
    add("edge", IdxKind::Outline, IdxShape::Rect, {pt(0, 0), pt(100, 60)});
    add("connector", IdxKind::Component, IdxShape::Pose, {pt(10, 10)}).height = 3 * mm;
    auto& rf = add("rf", IdxKind::Component, IdxShape::Pose, {pt(70, 10)});
    rf.locked = true;
    rf.height = mm;
    rf.back = true;
    h.parts["connector"] = {"J1", pt(2, 1)};
    h.parts["rf"] = {"ANT1", pt(1, 1)};
    add("MH1", IdxKind::MountingHole, IdxShape::Pose, {pt(10, 30)}).drill = 2 * mm;
    add("K1", IdxKind::Keepout, IdxShape::Polygon, {pt(40, 20), pt(46, 20), pt(46, 30), pt(40, 30)});
    add("Z1", IdxKind::HeightKeepout, IdxShape::Rect, {pt(60, 25), pt(80, 40)}).height = 2 * mm;
    h.copper_nm["zone"] = {pt(30, 25), pt(35, 33)};
    h.copper_nm["trace"] = {pt(20, 5), pt(22, 18)};
    return h;
}

McadProposal edit(const McadHostSession& host, std::string id, std::string target, McadDelta delta,
                  McadSide author = mcad) {
    return {id, author, host.board.board_sha256, "Check \"fit\" \\ clearance", target, delta, {}, {}};
}

void connect_local(McadInteractiveBridge& bridge, const McadHostSession& h) {
    bridge.handshake("::1", h.board.board_sha256, h.datum);
}

detail::JsonValue parsed(const std::string& bytes) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(bytes).parse(value, error));
    return value;
}

std::string round_trip() {
    auto host = assembly();
    const auto original = host.board;
    McadInteractiveBridge bridge(host);
    connect_local(bridge, host);
    CHECK_FALSE(bridge.sync(original.board_sha256));
    const auto& row = bridge.propose(edit(host, "move", "J1", MoveComponent{pt(10, 0)}));
    CHECK(row.state == State::COUNTER_PROPOSED);
    CHECK(row.before.points.front() == pt(10, 10));
    CHECK(row.proposed.points.front() == pt(20, 10));
    REQUIRE(row.interference);
    CHECK(row.interference->obstacle == "trace");
    CHECK(row.interference->overlap_nm == McadRect{pt(19, 9), pt(22, 11)});
    CHECK(row.counter_offset_nm == pt(-3, 0));
    CHECK_THROWS(bridge.decide("move", mcad, accept));
    CHECK(bridge.decide("move", ecad, accept).state == State::ACCEPTED);
    bridge.propose(edit(host, "hole", "MH1", EditMountingHole{pt(5, 0)}, ecad));
    bridge.decide("hole", mcad, accept);
    CHECK_THROWS(bridge.commit({"move", "move"}));
    CHECK(idx_json(host.board) == idx_json(original));
    const auto sha = bridge.commit({"move", "hole"});
    CHECK(sha != original.board_sha256);
    CHECK(row.state == State::APPLIED_VERIFIED);
    CHECK(host.board.sequence == 8);
    CHECK(host.board.items.at("connector").points.front() == pt(17, 10));
    CHECK(host.board.items.at("MH1").points.front() == pt(15, 30));
    auto expected = original.items;
    expected.at("connector").points.front() = pt(17, 10);
    expected.at("MH1").points.front() = pt(15, 30);
    CHECK(host.board.items == expected);
    CHECK(bridge.sync(original.board_sha256)->items == expected);
    CHECK_FALSE(bridge.sync(sha));
    CHECK_THROWS(bridge.decide("move", ecad, reject));
    CHECK(bridge.rollback() == original.board_sha256);
    CHECK(row.state == State::ROLLED_BACK);
    CHECK(bridge.review("hole").state == State::ROLLED_BACK);
    CHECK(idx_json(host.board) == idx_json(original));
    CHECK_THROWS(bridge.rollback());
    const auto ledger = bridge.transcript_json();
    const auto events = parsed(ledger).obj_val.at("events").arr_val;
    bool archived = false;
    for (const auto& event : events) {
        if (!event.obj_val.contains("commit")) continue;
        const auto start = event.obj_val.at("commit").byte_start;
        const auto delta = read_idx_json(ledger.substr(start, ledger.find('\n', start) - start));
        CHECK(delta.type == IdxType::SendChanges);
        CHECK(delta.base_sha256 == input_sha256(idx_json(original)));
        CHECK(delta.items == IdxItems{{"connector", expected.at("connector")}, {"MH1", expected.at("MH1")}});
        CHECK(read_idx_xml(idx_xml(delta)).items == delta.items);
        archived = true;
    }
    REQUIRE(archived);
    return ledger;
}

TEST_CASE("A negotiated assembly transaction is deterministic and reversible", "[mcad]") {
    const auto first = round_trip();
    CHECK(round_trip() == first);
}

TEST_CASE("The original instance map, digest, datum and local endpoint are mandatory", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    auto p = edit(h, "a", "MH1", EditMountingHole{pt(1, 0)});
    CHECK_THROWS(b.propose(p));
    for (const auto* peer : {"", "0.0.0.0", "127.0.0.1.example", "192.0.2.1", "::", "localhost:80"})
        CHECK_THROWS(b.handshake(peer, p.baseline_sha256, h.datum));
    auto wrong = h.datum;
    wrong.quarter_turns = 0;
    CHECK_THROWS(b.handshake("localhost", p.baseline_sha256, wrong));
    CHECK_THROWS(b.handshake("ipc", "stale", h.datum));
    connect_local(b, h);
    CHECK_THROWS(connect_local(b, h));
    auto stale = p;
    stale.proposal_id = "old";
    stale.baseline_sha256 = input_sha256("old");
    CHECK(b.propose(stale).state == State::STALE_BASELINE);
    CHECK_THROWS(b.commit({"old"}));
    b.propose(p);
    CHECK_THROWS(b.propose(p));
    b.decide("a", ecad, accept);
    SECTION("The host removed a linked instance") { h.board.items.erase("rf"); }
    SECTION("The assembly datum rotated") { h.datum = wrong; }
    SECTION("The layout changed the same hole") { h.board.items.at("MH1").points[0] = pt(4, 6); }
    SECTION("An unrelated electrical change altered the baseline") { h.board.board_sha256 = input_sha256("new"); }
    const auto external = idx_json(h.board);
    CHECK_THROWS(b.commit({"a"}));
    CHECK(b.review("a").state == State::STALE_BASELINE);
    CHECK(idx_json(h.board) == external);
}

TEST_CASE("A signed lock acknowledgement is scoped and rechecked before publication", "[mcad]") {
    auto h = assembly();
    bool valid = true;
    McadInteractiveBridge b(h, [&](const McadProposal& p) {
        return valid && p.override_lock_ack == "approved" && p.target == "rf" &&
               p.proposal_id == "signed" && p.baseline_sha256 == h.board.board_sha256 &&
               std::get<RotateComponent>(p.delta).delta_mdeg == 90000;
    });
    connect_local(b, h);
    auto p = edit(h, "unsigned", "ANT1", RotateComponent{90000});
    CHECK(b.propose(p).reason == "ECAD lock");
    p.proposal_id = "replayed";
    p.override_lock_ack = "approved";
    CHECK(b.propose(p).state == State::REJECTED);
    p.proposal_id = "signed";
    CHECK(b.propose(p).state == State::PROPOSED);
    b.decide("signed", ecad, accept);
    valid = false;
    CHECK_THROWS(b.commit({"signed"}));
    CHECK(h.board.items.at("rf").angle == 0);
    valid = true;
    b.commit({"signed"});
    CHECK(h.board.items.at("rf").angle == 90000);
    CHECK(h.board.items.at("rf").locked);
    CHECK(b.transcript_json().find("approved") == std::string::npos);
    h.board.items.at("rf").locked = false;
    CHECK_THROWS(b.rollback());
}

TEST_CASE("Both hosts can move a hole and counter an outstanding edit", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    connect_local(b, h);
    const auto& first = b.propose(edit(h, "first", "MH1", EditMountingHole{pt(2, 0)}));
    auto reply = edit(h, "race", "MH1", EditMountingHole{pt(3, 0)}, ecad);
    CHECK(b.propose(reply).reason == "Concurrent edit");
    reply.counter_to = "first";
    reply.proposal_id = "reply";
    CHECK(b.propose(reply).state == State::COUNTER_PROPOSED);
    CHECK(first.state == State::REJECTED);
    b.decide("reply", mcad, accept);
    b.propose(edit(h, "pending", "J1", RotateComponent{90000}));
    b.commit({"reply"});
    CHECK(b.review("pending").state == State::STALE_BASELINE);
    CHECK(h.board.items.at("MH1").points.front() == pt(13, 30));
    b.propose(edit(h, "return", "MH1", EditMountingHole{pt(-1, 0)}));
    b.decide("return", ecad, accept);
    b.commit({"return"});
    CHECK(h.board.items.at("MH1").points.front() == pt(12, 30));
    CHECK_FALSE(b.sync(h.board.board_sha256));
    b.rollback();
    CHECK(h.board.items.at("MH1").points.front() == pt(13, 30));
}

TEST_CASE("Joint clearance checks cover pending, accepted and selected subsets", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    connect_local(b, h);
    b.propose(edit(h, "a", "J1", MoveComponent{pt(0, 10)}));
    b.propose(edit(h, "b", "MH1", EditMountingHole{pt(0, -10)}));
    b.decide("a", ecad, accept);
    CHECK(b.decide("b", ecad, accept).state == State::REJECTED);
    const auto& c = b.propose(edit(h, "c", "MH1", EditMountingHole{pt(0, -10)}));
    REQUIRE(c.interference);
    CHECK(c.interference->obstacle == "connector");
    b.decide("c", ecad, reject);
    b.propose(edit(h, "d", "MH1", EditMountingHole{pt(0, -20)}));
    b.decide("d", ecad, accept);
    CHECK_THROWS(b.commit({"d"}));
    CHECK(h.board.items.at("MH1").points.front() == pt(10, 30));
    b.commit({"a", "d"});
    CHECK(h.board.items.at("MH1").points.front() == pt(10, 10));
}

TEST_CASE("Preview covers copper, mechanical keepouts, edges and height restrictions", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    connect_local(b, h);
    const auto& hole = b.propose(edit(h, "hole", "MH1", EditMountingHole{pt(22, 0)}));
    REQUIRE(hole.interference);
    CHECK(hole.interference->obstacle == "zone");
    CHECK(hole.counter_offset_nm == pt(-4, 0));
    b.decide("hole", ecad, reject);
    const auto& keepout = b.propose(edit(h, "k", "MH1", EditMountingHole{pt(32, -5)}));
    REQUIRE(keepout.interference);
    CHECK(keepout.interference->obstacle == "K1");
    const auto& height = b.propose(edit(h, "z", "J1", MoveComponent{pt(60, 20)}));
    REQUIRE(height.interference);
    CHECK(height.interference->obstacle == "Z1");
    const auto& edge = b.propose(edit(h, "edge", "edge", EditBoardOutline{{pt(0, 0), pt(50, 50)}}));
    CHECK(edge.state == State::REJECTED);
    b.propose(edit(h, "expand", "edge", EditBoardOutline{{pt(-2, -2), pt(101, 61)}}));
    b.propose(edit(h, "region", "K1", EditKeepoutRegion{{pt(50, 25), pt(55, 30)}}));
    b.propose(edit(h, "limit", "Z1", SetMaxHeightZone{4 * mm}));
    for (const auto* id : {"expand", "region", "limit"}) b.decide(id, ecad, accept);
    b.commit({"expand", "region", "limit"});
    CHECK(h.board.items.at("K1").points[2] == pt(55, 30));
    CHECK(h.board.items.at("Z1").height == 4 * mm);
    CHECK(h.board.items.at("edge").points.front() == pt(-2, -2));
}

TEST_CASE("Cross-probe translates board identity to assembly focus in both directions", "[mcad]") {
    auto h = assembly();
    const auto original = idx_json(h.board);
    McadInteractiveBridge b(h);
    connect_local(b, h);
    int index = 0;
    for (const auto* target : {"J1", "MH1", "K1", "ANT1"}) {
        const auto id = std::to_string(++index);
        const auto& from = b.propose(edit(h, id, target, HighlightSelection{}, ecad));
        REQUIRE(from.focus);
        if (index == 1) {
            CHECK(from.refdes == "J1");
            CHECK(from.focus == McadFocus{{13 * mm, 6 * mm, 3 * mm}, {15 * mm, 10 * mm, 6 * mm}});
        }
        const auto& to = b.propose(edit(h, id + "R", "", HighlightSelection{from.focus}));
        CHECK(to.request.target == from.request.target);
        CHECK(to.state == State::APPLIED_VERIFIED);
        CHECK_THROWS(b.commit({id}));
    }
    CHECK_THROWS(b.propose(edit(h, "missing", "", HighlightSelection{McadFocus{}})));
    CHECK(idx_json(h.board) == original);
}

std::string frame(const std::string& method, const std::string& params) {
    return R"({"jsonrpc":"2.0","id":"r","method":")" + method + R"(","params":{)" + params + "}}";
}

std::string digest(const McadHostSession& h) {
    return R"("baseline_sha256":")" + h.board.board_sha256 + "\"";
}

std::string hello(const McadHostSession& h) {
    return frame("handshake", digest(h) +
        R"(,"host":"ipc","origin_mm":[4,-2,3],"unit":"mm","quarter_turns":1,"Z_up_handedness":"right")");
}

std::string proposal(const McadHostSession& h, const std::string& id, const std::string& target,
                     const std::string& kind, const std::string& delta) {
    return frame("propose", digest(h) + R"(,"proposal_id":")" + id + R"(","target":")" + target +
                 R"(","author_side":"MCAD","rationale":"fit","kind":")" + kind + R"(","delta":)" + delta);
}

TEST_CASE("Framed local RPC carries live decisions, selection events and board refresh", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    const auto original = h.board.board_sha256;
#ifndef _WIN32
    CHECK_THROWS(b.serve_once(mcad, -1, -1));
#endif
    auto call = [&](McadSide peer, const std::string& req) {
        std::string response;
#ifndef _WIN32
        int in[2], out[2];
        REQUIRE(::pipe(in) == 0);
        REQUIRE(::pipe(out) == 0);
        worker::write_frame(in[1], req);
        ::close(in[1]);
        REQUIRE(b.serve_once(peer, in[0], out[1]));
        REQUIRE_FALSE(b.serve_once(peer, in[0], out[1]));
        ::close(in[0]);
        ::close(out[1]);
        response = worker::read_frame(out[0]).value();
        ::close(out[0]);
#else
        response = b.rpc(peer, req);
#endif
        auto reply = parsed(response);
        REQUIRE(reply.obj_val.at("id").str_val == "r");
        REQUIRE(reply.obj_val.contains("result"));
        return reply.obj_val.at("result");
    };
    CHECK(call(mcad, hello(h)).str_val == original);
    auto live = call(mcad, proposal(h, "a", "J1", "MoveComponent", "[10000000,0]"));
    CHECK(live.obj_val.at("state").str_val == "COUNTER_PROPOSED");
    CHECK(call(ecad, frame("poll", R"("cursor":2)")).obj_val.at("obstacle").str_val == "trace");
    CHECK(call(ecad, frame("poll", R"("cursor":3)")).kind == detail::JsonValue::Kind::Null);
    call(ecad, frame("accept", R"("proposal_id":"a")"));
    const auto sha = call(ecad, frame("commit", digest(h) + R"(,"ids":["a"])")).str_val;
    CHECK(sha != original);
    CHECK(call(mcad, frame("sync", digest(h))).kind == detail::JsonValue::Kind::Null);
    CHECK(call(mcad, frame("sync", R"("baseline_sha256":"old")")).obj_val.at("items").arr_val.size() == 6);
    CHECK(call(ecad, frame("rollback", digest(h))).str_val == original);
    call(mcad, proposal(h, "b", "MH1", "EditMountingHole", "[1000000,0]"));
    call(ecad, frame("reject", R"("proposal_id":"b")"));
    call(mcad, proposal(h, "c", "J1", "RotateComponent", "90000"));
    call(mcad, proposal(h, "d", "edge", "EditBoardOutline", "[[0,0],[110000000,60000000]]"));
    call(mcad, proposal(h, "e", "K1", "EditKeepoutRegion", "[[40000000,20000000],[47000000,30000000]]"));
    call(mcad, proposal(h, "f", "Z1", "SetMaxHeightZone", "4000000"));
    call(mcad, proposal(h, "g", "J1", "HighlightSelection", "null"));
    auto reverse = call(mcad, proposal(h, "h", "", "HighlightSelection",
                                    "[[13000000,6000000,3000000],[15000000,10000000,6000000]]"));
    CHECK(reverse.obj_val.at("refdes").str_val == "J1");
}

TEST_CASE("Malformed and misdirected frames cannot alter the assembly", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    const auto initial = idx_json(h.board);
    auto error = [&](McadSide peer, const std::string& req) {
        return parsed(b.rpc(peer, req)).obj_val.at("error").obj_val.at("code").int_val;
    };
    CHECK(error(mcad, "{") == -32700);
    CHECK(error(mcad, R"({"id":1,"id":1})") == -32700);
    CHECK(error(mcad, "{}") == -32600);
    CHECK(error(mcad, frame("unknown", "")) == -32601);
    CHECK(error(mcad, frame("poll", R"("cursor":0)")) == -32602);
    CHECK(error(mcad, std::string(worker::max_frame_bytes + 1, 'x')) == -32700);
    connect_local(b, h);
    CHECK(error(mcad, frame("rollback", digest(h))) == -32602);
    CHECK(error(ecad, proposal(h, "a", "J1", "MoveComponent", "[1,0]")) == -32602);
    for (const auto* delta : {"[]", "[0,0]", "[1.5,2]", "[2147483647,0]", "[0,1,2]", "[false,1]"})
        CHECK(error(mcad, proposal(h, "a", "J1", "MoveComponent", delta)) == -32602);
    CHECK(error(mcad, proposal(h, "a", "J1", "RotateComponent", "45000")) == -32602);
    CHECK(error(mcad, proposal(h, "a", "MH1", "MoveComponent", "[1,2]")) == -32602);
    CHECK(error(mcad, proposal(h, "a", "Z1", "SetMaxHeightZone", "-10")) == -32602);
    CHECK(error(mcad, proposal(h, "a", "gone", "HighlightSelection", "null")) == -32602);
    CHECK(error(mcad, proposal(h, "a", "K1", "Invalid", "[[0,0],[1,2]]")) == -32602);
    CHECK(error(mcad, frame("poll", R"("cursor":-1)")) == -32602);
    CHECK(error(ecad, frame("commit", digest(h) + R"(,"ids":[1])")) == -32602);
    CHECK(idx_json(h.board) == initial);
}

TEST_CASE("Unsupported or ambiguous host geometry fails closed", "[mcad]") {
    auto h = assembly();
    SECTION("Non-finite origin") { h.datum.origin_mm[0] = std::numeric_limits<double>::infinity(); }
    SECTION("Sub-nm origin") { h.datum.origin_mm[2] = 0.0000001; }
    SECTION("Unit") { h.datum.unit = "in"; }
    SECTION("Handedness") { h.datum.Z_up_handedness = "left"; }
    SECTION("Duplicate identity") { h.parts.at("connector").refdes = "ANT1"; }
    SECTION("Missing courtyard") { h.parts.erase("connector"); }
    SECTION("Copper identity collision") { h.copper_nm["edge"] = h.copper_nm.at("zone"); }
    SECTION("Inverted range") { h.copper_nm["zone"].high = pt(0, 0); }
    SECTION("Nonrectangular keepout") { h.board.items.at("K1").points[1] = pt(42, 21); }
    SECTION("Missing edge") { h.board.items.erase("edge"); }
    CHECK_THROWS(McadInteractiveBridge{h});
}

TEST_CASE("Outside-board witnesses identify the first offending strip and correct both axes", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    connect_local(b, h);
    const auto& r = b.propose(edit(h, "corner", "J1", MoveComponent{pt(-9, -11)}));
    REQUIRE(r.interference);
    CHECK(r.interference->obstacle == "edge");
    CHECK(r.interference->overlap_nm == McadRect{pt(-1, -2), pt(0, 0)});
    CHECK(r.counter_offset_nm == pt(1, 2));
    b.decide("corner", ecad, accept);
    b.commit({"corner"});
    CHECK(h.board.items.at("connector").points.front() == pt(2, 1));
    for (int y : {-30, 30}) {
        const auto id = std::to_string(y);
        const auto& hole = b.propose(edit(h, id, "MH1", EditMountingHole{pt(0, y)}));
        CHECK(hole.counter_offset_nm == pt(0, y < 0 ? 1 : -1));
        b.decide(id, ecad, reject);
    }
}

TEST_CASE("A rejected suggestion cannot borrow authority from another lock or proposal", "[mcad]") {
    auto h = assembly();
    McadInteractiveBridge b(h);
    connect_local(b, h);
    auto unsigned_move = edit(h, "signed", "rf", MoveComponent{pt(1, 0)});
    unsigned_move.override_lock_ack = "unverified";
    CHECK(b.propose(unsigned_move).state == State::REJECTED);
    auto p = edit(h, "p", "MH1", EditMountingHole{pt(1, 0)});
    b.propose(p);
    p.counter_to = "p";
    p.proposal_id = "q";
    CHECK_THROWS(b.propose(p));
    p.author_side = ecad;
    p.target = "J1";
    p.delta = RotateComponent{-90000};
    CHECK_THROWS(b.propose(p));
    CHECK(b.review("p").state == State::PROPOSED);
}

TEST_CASE("A rotated courtyard is rechecked, and equivalent board states hash identically", "[mcad]") {
    auto h = assembly();
    auto other = h;
    other.board.transaction = "sync-3";
    McadInteractiveBridge a(h), b(other);
    connect_local(a, h);
    connect_local(b, other);
    a.propose(edit(h, "selection", "K1", HighlightSelection{}));
    a.propose(edit(h, "left", "J1", RotateComponent{-90000}));
    b.propose(edit(other, "right", "J1", RotateComponent{270000}));
    a.decide("left", ecad, accept);
    b.decide("right", ecad, accept);
    const auto sha = a.commit({"left"});
    CHECK(b.commit({"right"}) == sha);
    CHECK(h.board.items.at("connector").angle == 270000);
    CHECK(h.board.transaction != other.board.transaction);
    auto focus = a.propose(edit(h, "view", "J1", HighlightSelection{})).focus;
    CHECK(focus == McadFocus{{12 * mm, 7 * mm, 3 * mm}, {16 * mm, 9 * mm, 6 * mm}});
}

TEST_CASE("Fractional datums preserve whole nanometres in focus and archive", "[mcad]") {
    auto h = assembly();
    h.datum.origin_mm = {-0.000001, 1.6, -0.25};
    h.datum.quarter_turns = 3;
    McadInteractiveBridge b(h);
    const auto req = frame("handshake", digest(h) +
        R"(,"host":"127.0.0.1","origin_mm":[-0.000001,1.6,-0.25],"unit":"mm","quarter_turns":3,"Z_up_handedness":"right")");
    CHECK(parsed(b.rpc(mcad, req)).obj_val.contains("result"));
    const auto& row = b.propose(edit(h, "probe", "J1", HighlightSelection{}));
    CHECK(row.focus == McadFocus{{-11000001, -10400000, -250000}, {-9000001, -6400000, 2750000}});
    const auto ledger = parsed(b.transcript_json());
    const auto& origin = ledger.obj_val.at("events").arr_val.front().obj_val.at("handshake").obj_val.at("origin_mm");
    CHECK(origin.arr_val[0].num_val == -0.000001);
    CHECK(origin.arr_val[1].num_val == 1.6);
}

TEST_CASE("Out-of-range suggestions are discarded without integer wraparound", "[mcad]") {
    auto h = assembly();
    const auto lo = std::numeric_limits<int>::min();
    const auto hi = std::numeric_limits<int>::max();
    h.copper_nm["plane"] = {{lo, lo}, {hi, hi}};
    McadInteractiveBridge b(h);
    connect_local(b, h);
    const auto& r = b.propose(edit(h, "move", "J1", MoveComponent{pt(1, 0)}));
    CHECK(r.state == State::REJECTED);
    REQUIRE(r.interference);
    CHECK(r.interference->obstacle == "plane");
    CHECK_FALSE(r.counter_offset_nm);
    CHECK_THROWS(b.decide("move", ecad, accept));
}

}  // namespace
