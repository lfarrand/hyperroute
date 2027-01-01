// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard_system_matcher.hpp"
#include "kr/widebus_swizzle_opt.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <future>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace {
using namespace kr;
using namespace kr::pdn;

TEST_CASE("DC neck and slot superpose return domains", "[item898]") {
    Network mesh{3, {{1, 0, .006}, {2, 1, .002}, {3, 1, .004}, {3, 0, .008}}};
    const auto rows = shared_return(mesh, {{"digital", 2, 2}, {"ref", 3, .1}});
    // Digital alone drives 6 || (4+8) milliohms. The quiet tap sees 8/12 of that.
    CHECK(std::abs(rows[1].contribution_mv.at("digital") - 16. / 3) < 1e-10);
    CHECK(std::abs(rows[0].total_mv - 184. / 15) < 1e-10);
    CHECK(std::abs(rows[1].total_mv - 52. / 9) < 1e-10);
    CHECK_THROWS_AS(shared_return(mesh, {{"a", 2, 1}, {"a", 1, 2}}), std::invalid_argument);
    CHECK_THROWS(shared_return(mesh, {{"ref", 4, 0}}));
    CHECK_THROWS(shared_return({2, {{0, 1, .1}}}, {}));
    CHECK_THROWS(shared_return({1, {{1, 0, .1, 1e-9}}}, {}));
    CHECK_THROWS(shared_return({1, {{1, 0, 0}}}, {}));
    CHECK_THROWS(shared_return({0, {}}, {}));
}

TEST_CASE("Simultaneous supply and ground pin groups agree with transient reference", "[item898]") {
    Network net{7,
                {{0, 1, .008, 1e-9},
                 {1, 2, .004, .5e-9},
                 {2, 3, .002, .15e-9},
                 {2, 4, .003, .25e-9},
                 {5, 7, .001, .1e-9},
                 {6, 7, .002, .15e-9},
                 {7, 0, .005, .3e-9},
                 {2, 7, .009, .25e-9, 2e-6},
                 {3, 5, .010, .05e-9, 100e-9},
                 {4, 6, .012, .08e-9, 80e-9}}};
    std::vector<Port> ports{{"A", 3, 5, 1.5, 5e-9}, {"B", 4, 6, 1., 8e-9}};
    // Independent ngspice transient, 1 V source, PWL loads, maximum step 5 ps.
    for (int scale : {1, 2}) {
        const auto r = transient(net, ports, 5e-12 / scale, 40000 * scale);
        REQUIRE(r.ports.size() == 2);
        CHECK(std::abs(r.ports[0].mv - 95.94407) < .001);
        CHECK(std::abs(r.ports[1].mv - 106.8532) < .001);
        CHECK(r.worst.group == "B");
        CHECK(std::abs(r.worst.time_s - 18.4325e-9) < 6e-12);
    }
    CHECK_THROWS(transient(net, ports, 0, 1));
    CHECK_THROWS(transient(net, ports, 1e-9, 7));
    CHECK_THROWS(transient(net, {}, 1e-9, 100));
    CHECK_THROWS(transient({1, {{0, 1, 0, 0, 1e-6}}}, {{"A", 1, 0, 1, 1}}, 1, 2));
    CHECK(std::abs(transient({1, {{0, 1, .125}}}, {{"B", 1, 0, 2, 1, 1}}, 1, 3).worst.mv - 250) < 1e-10);
}

TEST_CASE("Route budgets identify the local and accumulated excess", "[item898]") {
    Budget budget{4, 100, 2, 85, 5};
    std::vector<Section> path{{"s1", Kind::Trace, 3, 75, 3, 85}, {"v2", Kind::Via, 2, 25, -2, 78}};
    auto t = compare(budget, path, {{"s1", {2, 60, 2, 85, 5}}, {"v2", {2, 25, 3, 85, 5}}});
    CHECK(t.signed_skew_ps == 1);
    REQUIRE(t.overruns.size() == 6);
    CHECK(t.overruns[0].id == "s1");
    CHECK(t.overruns[0].excess == 1);
    CHECK(t.overruns[1].excess == 15);
    CHECK(t.overruns[2].metric == "skew_ps");
    CHECK(t.overruns[3].id == "v2");
    CHECK(t.overruns[3].excess == 2);
    CHECK(t.overruns[4].id.empty());
    CHECK(t.overruns[4].actual == 5);
    CHECK_THROWS(compare(budget, {}));
    CHECK_THROWS(compare(budget, path, {{"lost", budget}}));
    CHECK_THROWS(compare({1, 1, 1, 1, 2}, path));
    path[0].delay_ps = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(compare(budget, path));
}

TEST_CASE("Split route and via models remain tied to extraction UUIDs", "[item898]") {
    RoutedPairLeg leg;
    leg.complete = true;
    RoutedSpan span;
    span.segment_uuid = "arc";
    span.arc_chord = true;
    span.length_um = 1250;
    leg.spans = {span, span};
    RoutedViaTransition via;
    via.via_uuid = "hole";
    leg.vias = {via};
    Budget b{10, 100, 10, 100, 5};
    std::vector<Section> models{{"arc", Kind::Trace, 2, 10, 1, 100}, {"hole", Kind::Via, 1, 5, -1, 102}};
    auto t = compare_route(b, leg, models, {{"arc", {4, 25, 3, 100, 5}}});
    CHECK(t.loss_db == 6);
    CHECK(t.delay_ps == 30);
    CHECK(t.signed_skew_ps == 1.5);
    REQUIRE(t.overruns.size() == 1);
    CHECK(t.overruns[0].id == "arc");
    CHECK_THROWS(compare_route(b, leg, {models.front()}));
    leg.vias[0].transition_permitted = false;
    CHECK_THROWS(compare_route(b, leg, models));
    leg.has_branches = true;
    CHECK_THROWS(compare_route(b, leg, models));
}

TEST_CASE("Both measured models are mandatory for every profile", "[item898]") {
    for (auto link : {Link::Pcie7, Link::Cei224G, Link::Ddr5Cudimm}) {
        auto p = profile(link);
        CHECK(p.revision == 1);
        if (link == Link::Pcie7) CHECK(p.gt_s == 128);
        Model pkg{"package", p.mask.knots}, ch{"channel", p.mask.knots};
        for (auto& point : pkg.samples) point.insertion_db = 0;
        ChannelMeasurement m;
        CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
        m.impedance_ohm = p.mask.impedance_ohm;
        m.signed_skew_ps = 0;
        CHECK(assess(link, pkg, ch, m) == Status::Pass);
        CHECK(assess(link, {}, ch, m) == Status::Unassessed);
        CHECK(assess(link, pkg, {}, m) == Status::Unassessed);
        pkg.samples[0].insertion_db = 1;
        CHECK(assess(link, pkg, ch, m) == Status::Fail);
        pkg.samples[0].insertion_db = 0;
        ch.samples[0].return_db = 0;
        CHECK(assess(link, pkg, ch, m) == Status::Fail);
        ch.samples[1].return_db.reset();
        CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
        ch.samples.pop_back();
        CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
    }
    CHECK_THROWS(profile(static_cast<Link>(123)));
}

using namespace kr::widebus;
struct Bus {
    Contract contract;
    KiCadPcb pcb;
};

// Synthetic breakout. Two whole data bytes and DQ0/1 of a third byte
// face their opposite pads. The last byte is an immovable check lane.
Bus fixture(unsigned data, Memory memory) {
    Contract contract{memory, "U1", {}};
    const unsigned count = 11 * (data + 1);
    std::ostringstream text;
    text << "(kicad_pcb (version " << kMaxSupportedKiCadPcbVersion << R"()
(generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
(gr_poly (pts (xy 0 0)(xy 30 0)(xy 30 110)(xy 0 110)) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    for (unsigned i = 1; i <= count; ++i) text << "(net " << i << " \"D" << i << "\")\n";
    for (unsigned j = 0; j <= data; ++j) {
        Lane lane{};
        lane.byte_group = 1;
        lane.bit_group.fill(1);
        lane.ecc = j == data;
        for (unsigned k = 0; k < 8; ++k) lane.dq[k] = std::to_string(11 * j + k + 1);
        lane.dqs_p = std::to_string(11 * j + 9);
        lane.dqs_n = std::to_string(11 * j + 10);
        lane.dm_dbi = std::to_string(11 * j + 11);
        contract.lanes.push_back(lane);
    }
    for (unsigned side : {1, 2}) {
        text << "(footprint \"BGA\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"U" << side
             << "\" (at 10 10) (layer \"F.SilkS\") (hide yes))\n";
        for (unsigned i = 1; i <= count; ++i) {
            unsigned net = i;
            if (side == 2) {
                if (i <= 22) net = i <= 11 ? i + 11 : i - 11;
                if (i == 23 || i == 24) net = 47 - i;
            }
            text << "(pad \"" << i << "\" smd circle (at " << (side == 1 ? 4 : 24) + i % 2 << " " << i + 3
                 << ") (size 0.4 0.4) (layers \"F.Cu\") (net " << net << " \"D" << net << "\"))\n";
        }
        text << ")\n";
    }
    text << ")\n";
    return {contract, read_kicad_pcb(text.str())};
}

TEST_CASE("Wide data bus has deterministic reversible byte and bit ECO", "[item899]") {
    for (auto memory : {Memory::Ddr4, Memory::Ddr5, Memory::Lpddr5, Memory::Hbm}) {
        auto [c, pcb] = fixture(memory == Memory::Ddr5 ? 8 : 4, memory);
        auto one = optimize(pcb, c);
        auto four = optimize(pcb, c, {4096, 4});
        REQUIRE(one.change.accepted);
        REQUIRE(one.change.forward.moves.size() == 24);
        CHECK(one.after.length_nm < one.before.length_nm);
        CHECK(one.before.crossings == 122);
        CHECK(one.after.crossings == 0);
        CHECK(one.evaluated == four.evaluated);
        CHECK(one.after == four.after);
        CHECK(format_swap_change_record_json(one.change) == format_swap_change_record_json(four.change));
        auto updated = apply_swap_direction_to_pcb_text(pcb.raw_text, one.change.forward);
        CHECK(updated != pcb.raw_text);
        CHECK(apply_swap_direction_to_pcb_text(updated, one.change.inverse) == pcb.raw_text);
        if (const auto* out = std::getenv("KR_SWIZZLE_BOARD"); out && memory == Memory::Ddr5) {
            // Route the aligned assignment to verify the resulting pad nets in DRC.
            auto board = read_kicad_pcb(updated);
            KiCadEditSet edits;
            for (const auto& pad : board.footprints.front().pads) {
                KiCadSegment seg;
                seg.start_um = pad.position_um;
                seg.end_um = {pad.position_um.x + 20000, pad.position_um.y};
                seg.net_id = pad.net_id;
                seg.net_name = pad.net_name;
                seg.layer = "F.Cu";
                seg.width_um = 200;
                edits.add_segments.push_back(seg);
            }
            write_kicad_pcb_file(out, board, edits);
        }
    }
}

std::vector<SwapMove> exchange(std::string a, std::string b) {
    return {{{"U1", a}, {"U1", b}}, {{"U1", b}, {"U1", a}}};
}

TEST_CASE("Bus refuses decoupled DQ, strobe, mask, ECC and polarity", "[item899]") {
    auto [c, pcb] = fixture(4, Memory::Ddr4);
    for (auto moves : {exchange("1", "12"), exchange("9", "20"), exchange("10", "9"), exchange("11", "22"),
                       exchange("45", "46"), exchange("1", "9"), exchange("1", "99")}) {
        auto record = annotate(pcb, c, moves);
        CHECK_FALSE(record.accepted);
        CHECK(record.forward.moves.empty());
        CHECK(record.inverse.moves.empty());
        CHECK_FALSE(record.refusals.empty());
    }
    std::vector<SwapMove> partial;
    for (int i = 1; i <= 10; ++i) {
        auto pair = exchange(std::to_string(i), std::to_string(i + 11));
        partial.insert(partial.end(), pair.begin(), pair.end());
    }
    CHECK_FALSE(annotate(pcb, c, partial).accepted);
    auto mask_pair = exchange("11", "22");
    partial.insert(partial.end(), mask_pair.begin(), mask_pair.end());
    CHECK(annotate(pcb, c, partial).accepted);
    c.lanes[1].byte_group = 2;
    CHECK_FALSE(annotate(pcb, c, partial).accepted);
    c.lanes[1].byte_group = 1;
    c.lanes[1].ecc = true;
    CHECK_FALSE(annotate(pcb, c, partial).accepted);
    c.lanes[1].ecc = false;
    c.lanes[0].polarity_locked = false;
    CHECK(annotate(pcb, c, exchange("9", "10")).accepted);
    c.lanes[0].bit_group[0] = 0;
    CHECK_FALSE(annotate(pcb, c, exchange("1", "2")).accepted);
    CHECK(optimize(pcb, c, {1, 4}).evaluated == 1);
    CHECK_THROWS(optimize(pcb, c, {5, 0}));
    for (auto& lane : c.lanes) {
        lane.dm_dbi.clear();
        lane.byte_group = 0;
        lane.bit_group.fill(0);
        lane.polarity_locked = true;
    }
    CHECK(optimize(pcb, c).evaluated == 0);
    c.lanes[1].dq[0] = "1";
    CHECK_THROWS(optimize(pcb, c));
    CHECK_THROWS(optimize(pcb, {Memory::Hbm, "", {}}));
}

TEST_CASE("Incomplete breakout cannot generate a board ECO", "[item899]") {
    auto [c, pcb] = fixture(4, Memory::Hbm);
    SECTION("ambiguous") {
        pcb.footprints[0].pads.push_back(pcb.footprints[0].pads.front());
    }
    SECTION("missing") {
        pcb.footprints[0].pads.pop_back();
    }
    SECTION("remote missing") {
        pcb.footprints[1].pads.pop_back();
    }
    SECTION("no text") {
        pcb.raw_text.clear();
    }
    SECTION("bad coordinate") {
        pcb.footprints[0].pads[0].position_um.x = 1e9;
    }
    CHECK_THROWS(optimize(pcb, c));
}
} // namespace

namespace {
using namespace kr::system_match;

TEST_CASE("Capacity-aware partition routes through rigid flex and cable", "[item900]") {
    const std::map<std::string, unsigned> caps{{"a", 3}, {"b", 2}, {"c", 4}};
    const std::vector<Block> blocks{{"cpu", 2, {"a"}}, {"sensor", 4, {"c"}}, {"reg", 1, {}}};
    const std::vector<kr::system_match::Net> nets{{"serial", "cpu", "sensor"}, {"core", "reg", "cpu"}};
    const std::vector<Bridge> links{{"flex", "a", "b", Kind::Flex}, {"loom", "b", "c", Kind::Cable}};
    auto plan = partition(caps, blocks, nets, links);
    REQUIRE(plan.board.at("reg") == "a");
    CHECK(plan.routes.at("core").empty());
    CHECK(plan.routes.at("serial") == std::vector<std::string>{"flex", "loom"});
    CHECK_FALSE(plan.truncated);
    CHECK(partition(caps, blocks, nets, links, 1).truncated);
    CHECK(partition(caps, blocks, nets, {}).board.empty());
    CHECK_THROWS(partition(caps, blocks, {{"x", "bad", "cpu"}}, links));
    CHECK_THROWS(partition(caps, blocks, nets, {{"a", "a", "b", Kind::Trace}}));
    CHECK_THROWS(partition(caps, {{"foo", 2, {"x"}}}, nets, links));
}

System chain() {
    // Three boards A, B and C with a cable between A and B. The harness
    // intentionally crosses conductors. All physical contacts mate 1:1.
    System s;
    auto add = [&](std::string name, std::string owner, bool plug, bool end) {
        s.connectors[name] = {owner, 2, plug ? Gender::Plug : Gender::Socket, true, plug, end};
    };
    add("A", "boardA", true, true);
    add("L", "loom", false, false);
    add("R", "loom", true, false);
    add("B1", "boardB", false, false);
    add("B2", "boardB", true, false);
    add("C", "boardC", false, true);
    for (unsigned i : {1, 2}) {
        s.connections.push_back({{"A", i}, {"L", i}, Kind::Connector});
        s.conductors.emplace(Pin{"L", i}, Pin{"R", 3 - i});
        s.connections.push_back({{"L", i}, {"R", 3 - i}, Kind::Cable});
        s.connections.push_back({{"R", i}, {"B1", i}, Kind::Connector});
        s.connections.push_back({{"B1", i}, {"B2", i}, Kind::Trace});
        s.connections.push_back({{"B2", i}, {"C", i}, Kind::Connector});
    }
    s.signals = read_csv("connector,pin,signal\r\nA,1,P\nA,2,N\nL,1,P\nL,2,N\nR,1,N\nR,2,P\n"
                         "B1,1,N\nB1,2,P\nB2,1,N\nB2,2,P\nC,1,N\nC,2,P");
    return s;
}

TEST_CASE("CSV is strict about assignments and quoting", "[item900]") {
    auto rows = read_csv("connector,pin,signal\n\"J,2\",11,\"A\"\"B\"\n");
    CHECK(rows.at({"J,2", 11}) == "A\"B");
    for (auto row : {"A,0,X", "A,1x,X", "A,1,X\nA,1,Y", "A,2", "A,2,\"X", "A,3,\"Y\"x", "A,3,ab\""})
        CHECK_THROWS(read_csv(std::string("connector,pin,signal\n") + row));
    CHECK_THROWS(read_csv("x,y,z"));
    CHECK_THROWS(read_csv(""));
}

TEST_CASE("Mating audit locates wiring and physical faults", "[item900]") {
    auto s = chain();
    CHECK(match(s).empty());
    Fault expected = Fault::Floating;
    SECTION("header") {
        s.connectors["A"].pin1_left = false;
        expected = Fault::Reversed;
    }
    SECTION("reversed map") {
        s.connections[0].b.number = 2;
        expected = Fault::Reversed;
    }
    SECTION("same gender") {
        s.connectors["A"].gender = Gender::Socket;
        expected = Fault::GenderMismatch;
    }
    SECTION("key") {
        s.connectors["A"].positive_key = false;
        expected = Fault::KeyMismatch;
    }
    SECTION("short") {
        s.connections.push_back(s.connections.front());
        expected = Fault::Short;
    }
    SECTION("missing mate") {
        s.connections.pop_back();
    }
    SECTION("missing signal") {
        s.signals.erase({"B2", 1});
    }
    SECTION("wrong net") {
        s.signals[{"R", 2}] = "N";
        expected = Fault::SignalMismatch;
    }
    SECTION("open ring") {
        for (auto& item : s.connectors) item.second.terminal = false;
    }
    SECTION("unknown pin") {
        s.connections.front().a.number = 3;
        expected = Fault::UnknownPin;
    }
    SECTION("bad harness") {
        s.connectors["R"].owner = "wrong";
        expected = Fault::Topology;
    }
    SECTION("mates on same owner") {
        s.connectors["A"].owner = "loom";
        expected = Fault::Topology;
    }
    SECTION("split mate") {
        s.connections[0].b.connector = "B1";
        expected = Fault::Topology;
    }
    auto faults = match(s);
    REQUIRE(std::any_of(faults.begin(), faults.end(), [&](const Issue& i) { return i.fault == expected; }));
    CHECK_THROWS(Proposal(s, {"A", 1}, {"A", 2}));
}

TEST_CASE("Verified stitched channel follows actual conductor mapping", "[item900]") {
    auto s = chain();
    std::vector<Section> models;
    for (const auto& e : s.connections) {
        bool cable = e.kind == Kind::Cable;
        models.push_back(
            {std::to_string(models.size()), e.kind, cable ? 4. : 1., cable ? 90. : 10., 1., cable ? 112. : 99.});
    }
    Section tx{"tx", Kind::Trace, 2, 25, -1, 100}, rx{"rx", Kind::Trace, 1, 10, -1, 100};
    Budget b{10, 164, 3, 100, 10};
    auto ch = assemble(s, {"A", 1}, {"C", 2}, models, tx, rx, 28, b);
    REQUIRE(ch.path.size() == 7);
    CHECK(ch.path[2].kind == Kind::Cable);
    CHECK(ch.path[3].id == "7");
    CHECK(ch.trial.delay_ps == 165);
    CHECK(ch.trial.loss_db == 11);
    CHECK(ch.measurement.name == "P");
    CHECK(ch.measurement.samples[0].insertion_db == 11);
    CHECK(ch.measurement.signed_skew_ps == 3);
    CHECK(ch.measurement.impedance_ohm == 112);
    CHECK(ch.trial.overruns.size() == 4);
    CHECK_THROWS(assemble(s, {"A", 1}, {"C", 1}, models, tx, rx, 28, b));
    CHECK_THROWS(assemble(s, {"A", 1}, {"C", 2}, {}, tx, rx, 28, b));
    models[1].kind = Kind::Via;
    CHECK_THROWS(assemble(s, {"A", 1}, {"C", 2}, models, tx, rx, 28, b));
}

TEST_CASE("Parallel analyses agree with the serial solution", "[item898][item900]") {
    auto solve = [] {
        auto board = chain();
        auto proposal = Proposal(board, {"A", 1}, {"A", 2});
        auto bounce = shared_return({2, {{1, 0, .002}, {1, 2, .004}}}, {{"ref", 1, 0}, {"digital", 2, 3}});
        auto worst =
            transient({1, {{0, 1, .01, 2e-9}, {0, 1, .002, 0, 1e-6}}}, {{"cpu", 1, 0, 2, 1e-9}}, 1e-11, 5000)
                .worst;
        return std::tuple{proposal.diff(), bounce[0].contribution_mv, worst.mv, worst.time_s};
    };
    const auto serial = solve();
    std::vector<std::future<decltype(solve())>> workers;
    for (unsigned i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, solve));
    for (auto& job : workers) CHECK(job.get() == serial);
}

TEST_CASE("Swaps from either board and harness require exact diff and snapshot", "[item900]") {
    const auto original = chain();
    auto s = original;
    Proposal forward(s, {"A", 1}, {"A", 2}), reverse(s, {"C", 1}, {"C", 2}), middle(s, {"R", 1}, {"R", 2});
    REQUIRE(forward.diff().size() == 12);
    CHECK(forward.diff() == reverse.diff());
    CHECK(forward.diff() == middle.diff());
    CHECK_FALSE(forward.approve(s, {}));
    CHECK(s == original);
    s.connectors["R"].pin1_left = false;
    CHECK_FALSE(forward.approve(s, forward.diff()));
    s = original;
    REQUIRE(reverse.approve(s, reverse.diff()));
    CHECK(s.signals.at({"A", 1}) == "N");
    CHECK(s.signals.at({"R", 2}) == "N");
    CHECK(match(s).empty());
    auto edited = s;
    s.signals.at({"C", 1}) = "external";
    CHECK_FALSE(reverse.undo(s));
    CHECK(s.signals.at({"C", 1}) == "external");
    s = edited;
    REQUIRE(reverse.undo(s));
    CHECK(s == original);
    REQUIRE(forward.approve(s, forward.diff()));
    CHECK(s == edited);
    CHECK(forward.undo(s));
    CHECK(s == original);
    CHECK_THROWS(Proposal(s, {"A", 1}, {"C", 1}));
}
} // namespace
