// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/preroute_pinout.hpp"

#include "kicad_drc.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <numeric>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::preroute;

TEST_CASE("The X-ray identifies opposite pins and the short channel", "[preroute]") {
    cuts::Layout l;
    l.min_width = 10;
    l.outline = {{-100, -100}, {100, -100}, {100, -90}, {-40, -90}, {-40, 90}, {100, 90}, {100, 100}, {-100, 100}};
    for (int i = 1; i <= 3; ++i)
        for (int side : {-1, 1}) l.features.push_back({{side * 20 * i, -95}, 2, i, 1});
    cuts::Options opt;
    opt.sample_board = false;
    opt.partitions = {{{0, 0}, {0, 1}, "neck"}};
    auto report = xray(l, {"J1.1", "J2.3", "J1.2", "J2.2", "J1.3", "J2.1"}, opt);
    REQUIRE(report.audit.tightest);
    CHECK(report.audit.tightest->bound == cuts::Bound::ExactIntervals);
    CHECK(report.audit.tightest->intervals.at(1) == std::vector<std::pair<cuts::Nm, cuts::Nm>>{{-100, -90}, {90, 100}});
    CHECK(report.missing_tracks == 1);
    REQUIRE(report.demand.size() == 3);
    CHECK(report.demand[2].left == std::vector<std::string>{"J1.3"});
    CHECK(report.demand[2].right == std::vector<std::string>{"J2.1"});

    l.features.push_back({{0, 95}, 2, 0, 1});
    auto edge = xray(l, {"J1.1", "J2.3", "J1.2", "J2.2", "J1.3", "J2.1", "J3.1"}, opt);
    CHECK(edge.edge_pins.at(1).at(93) == std::vector<std::string>{"J3.1"});
    CHECK(edge.edge_pins.at(1).at(97) == std::vector<std::string>{"J3.1"});
    CHECK(edge.missing_tracks == 2);
    l.outline.clear();
    l.features = {{{0, 0}, 10, 1, 1}, {{100, 0}, 10, 2, 1}};
    l.wires = {{{{50, -50}, {50, 50}}, 61, 3, 1}};
    l.clearance = 10;
    auto channel = xray(l, {"U1.1", "U1.2"});
    REQUIRE(channel.pinch_pins == std::vector<std::pair<std::string, std::string>>{{"U1.1", "U1.2"}});
    CHECK(channel.audit.overfull.front().shortfall_nm == 1);
    CHECK_THROWS_AS(xray(l, {"U1.1", "U1.1"}), std::invalid_argument);
}

Index crossings(const std::vector<Index>& p) {
    cuts::Layout l;
    std::vector<std::pair<Index, Index>> edges;
    for (Index i = 0; i < p.size(); ++i) {
        int net = static_cast<int>(i + 1);
        l.features.push_back({{static_cast<int>(i) * 10, 0}, 1, net, 1});
        l.features.push_back({{static_cast<int>(p[i]) * 10, 100}, 1, net, 1});
        edges.emplace_back(2 * i, 2 * i + 1);
    }
    return rank_poses(l, edges, {}).front().crossings;
}

TEST_CASE("Equal crossing counts need different strip layer counts", "[preroute]") {
    std::vector<Index> a{2, 1, 0, 3}, b{3, 0, 1, 2};
    CHECK(crossings(a) == 3);
    CHECK(crossings(b) == 3);
    CHECK(certify(Scope::EmptyStrip, a)->strip_layers() == 3);
    CHECK(certify(Scope::EmptyStrip, b)->strip_layers() == 2);
    CHECK_FALSE(certify(Scope::Board, a));
    CHECK_FALSE(certify(Scope::EmptyStrip, {0, 0}));
    CHECK_FALSE(certify(Scope::EmptyStrip, {1}));
}

TEST_CASE("Every strip permutation through eight pins has matching witnesses", "[preroute]") {
    for (Index n = 0; n <= 8; ++n) {
        std::vector<Index> p(n);
        std::iota(p.begin(), p.end(), 0);
        do {
            auto strip = certify(Scope::EmptyStrip, p);
            REQUIRE(strip);
            auto ordered = [&](const auto& list, bool increasing) {
                for (Index i = 1; i < list.size(); ++i) {
                    Index a = list[i - 1], b = list[i];
                    if (a >= b || b >= n || (p[a] < p[b]) != increasing) return false;
                }
                return true;
            };
            REQUIRE(ordered(strip->decreasing, false));
            REQUIRE(strip->decreasing.size() == strip->strip_layers());
            std::vector<Index> covered;
            for (const auto& chain : strip->chains) {
                REQUIRE(ordered(chain, true));
                covered.insert(covered.end(), chain.begin(), chain.end());
            }
            std::sort(covered.begin(), covered.end());
            REQUIRE(covered.size() == n);
            for (Index i = 0; i < n; ++i) REQUIRE(covered[i] == i);
        } while (std::next_permutation(p.begin(), p.end()));
    }
}

TEST_CASE("Pose scores use exact turns about fixed centroids", "[preroute]") {
    cuts::Layout l;
    l.features = {
        {{90, 100}, 1, 1, 1}, {{110, 100}, 1, 2, 1}, {{110, 200}, 1, 1, 1}, {{90, 200}, 1, 2, 1}, {{0, 0}, 1, 0, 1}};
    auto source = l;
    Part a{{100, 100}, {0, 1}, {{180}, {0, true}, {0}, {90}, {270}}};
    const std::vector<std::pair<Index, Index>> edges{{0, 2}, {1, 3}};
    auto ranks = rank_poses(l, edges, {a});
    REQUIRE(ranks.size() == 5);
    CHECK(ranks.front() == Ranking{0, {{0, true}}});
    CHECK(ranks.back() == Ranking{1, {{0}}});
    Part b{{100, 200}, {2, 3}, {{0}, {180}}}, c{{0, 0}, {4}, {{0}, {90, true}}};
    auto all = rank_poses(l, edges, {a, b, c});
    REQUIRE(all.size() == 20);
    CHECK(std::is_sorted(all.begin(), all.end()));
    CHECK(l == source);
    CHECK_THROWS_AS(rank_poses(l, edges, {a, b, c, c}), std::invalid_argument);
    CHECK_THROWS_AS(rank_poses(l, edges, {a, a}), std::invalid_argument);
    a.allowed = {{45}};
    CHECK_THROWS_AS(rank_poses(l, edges, {a}), std::invalid_argument);
}

Board connector() {
    Board b;
    b.name = "connector";
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 16000}, {0, 16000}, {0, 0}}};
    b.vias = {{"Via[0-1]_600:300_um", 600, 300}};
    for (int i = 0; i < 4; ++i) {
        b.nets.push_back({std::string(1, static_cast<char>('A' + i)), {2 * i, 2 * i + 1}, 250, 200, 0, "default"});
        for (int j = 0; j < 2; ++j) {
            Vec2 pos{j ? 16000. : 4000., 3000. + 3000 * i};
            b.pads.push_back(
                {j ? "J2" : "J1", std::to_string(i + 1), i, pos, {{j && !i ? 1 : 0, Shape::circle(pos, 400)}}});
        }
    }
    // Only the via breaks the gap to J1.1 after the swap. The trace is on B.Cu.
    b.fixed_vias = {{0, 0, {4800, 3000}}};
    b.fixed_wires = {{0, 1, 250, {{4800, 3000}, {16000, 3000}}}, {3, 0, 250, {{4000, 12000}, {16000, 12000}}}};
    return b;
}

const Pinout original{0, 0, 1, 1, 2, 2, 3, 3}, swap_ab{1, 0, 0, 1, 2, 2, 3, 3}, swap_bc{0, 0, 2, 1, 1, 2, 3, 3};
const std::vector<LockGroup> locks{{{1}, {}}, {{0}, {0}}};

void check_witness(const Witness& w, const Pinout& pins) {
    const auto& b = w.board;
    REQUIRE(b.pads.size() == pins.size());
    for (Index i = 0; i < pins.size(); ++i) REQUIRE(b.pads[i].net == pins[i]);
    REQUIRE(w.route.existing_violations.empty());
    REQUIRE(verify_routes(b, w.route, {}).empty());
    for (int i = 0; i < 4; ++i) CHECK(copper_connected(b, w.route, i, true));
}

std::string sessions(const Survival& result) {
    std::ostringstream text;
    text << result.trials;
    for (Index i : result.accepted) text << ' ' << i;
    for (const auto& w : result.witnesses) write_ses(text, w.board, w.route, "pinout", "connector.dsn");
    return text.str();
}

TEST_CASE("The swapped connector rejects one via and retains the independent lock", "[preroute]") {
    auto b = connector();
    auto r = replay(b, {original, swap_ab}, locks);
    REQUIRE(r.state == State::Verified);
    REQUIRE(r.accepted == std::vector<Index>{0});
    REQUIRE(r.witnesses.size() == 2);
    check_witness(r.witnesses[0], original);
    check_witness(r.witnesses[1], swap_ab);
    for (const auto& w : r.witnesses) {
        CHECK(w.board.fixed_vias.empty());
        REQUIRE(w.board.fixed_wires.size() == 1);
        CHECK(w.board.fixed_wires.front().net == 3);
    }
    const auto& swapped = r.witnesses.back();
    REQUIRE_FALSE(swapped.route.nets[0].vias.empty());
    for (const auto& v : swapped.route.nets[0].vias) CHECK(norm(v.pos - b.fixed_vias[0].pos) > 0);
    CHECK(b.fixed_vias.size() == 1);
    CHECK(b.fixed_wires.size() == 2);
    CHECK(b.pads[0].net == 0);
    CHECK(b.nets[0].pads == std::vector<int>{0, 1});
    auto via_only = replay(b, {original, swap_ab}, {{{}, {0}}});
    REQUIRE(via_only.state == State::Verified);
    CHECK(via_only.accepted.empty());
    auto reversed = replay(b, {original, swap_ab}, {locks[1], locks[0]});
    CHECK(reversed.accepted == std::vector<Index>{1});
    CHECK(reversed.trials == 6);
    b.fixed_vias.front().locked = true;
    CHECK(replay(b, {original, swap_ab}, locks).state == State::Conflict);
}

TEST_CASE("The other connector preserves every proposed track and via", "[preroute]") {
    auto b = connector();
    auto r = replay(b, {original, swap_bc}, locks);
    REQUIRE(r.state == State::Verified);
    REQUIRE(r.accepted == std::vector<Index>{0, 1});
    REQUIRE(r.witnesses.size() == 2);
    check_witness(r.witnesses[0], original);
    check_witness(r.witnesses[1], swap_bc);
    for (const auto& w : r.witnesses) {
        REQUIRE(w.board.fixed_wires.size() == 2);
        REQUIRE(w.board.fixed_vias.size() == 1);
        const auto& v = w.board.fixed_vias.front();
        CHECK(v.padstack == 0);
        CHECK(v.net == 0);
        CHECK(v.pos.x == 4800);
        CHECK(v.pos.y == 3000);
        for (Index i = 0; i < 2; ++i) {
            const auto& x = w.board.fixed_wires[i];
            const auto& y = b.fixed_wires[i];
            CHECK(x.net == y.net);
            CHECK(x.layer == y.layer);
            CHECK(x.width == y.width);
            REQUIRE(x.pts.size() == 2);
            for (Index j = 0; j < 2; ++j) CHECK(norm(x.pts[j] - y.pts[j]) == 0);
        }
    }
}

TEST_CASE("A change to a retained record invalidates the lock", "[preroute]") {
    const auto b = connector();
    const LockGroup all{{0, 1}, {0}};
    Witness w{b, {}};
    REQUIRE(locks_intact(b, all, w));
    w.board.fixed_wires[1].pts[0].x += 0.001;
    CHECK_FALSE(locks_intact(b, all, w));
    w.board = b;
    w.board.fixed_vias[0].pos.y += 0.001;
    CHECK_FALSE(locks_intact(b, all, w));
    w.board = b;
    w.route.fixed_via_removed = {1};
    CHECK_FALSE(locks_intact(b, all, w));
    w.route.fixed_via_removed = {0};
    w.route.fixed_wire_kept_parts.emplace_back(0, b.fixed_wires[0]);
    CHECK_FALSE(locks_intact(b, all, w));
}

TEST_CASE("Incomplete or invalid trials cannot offer locks", "[preroute]") {
    auto b = connector();
    std::vector<Pinout> pins{original, swap_bc};
    for (Budget budget : {Budget{1}, Budget{256, 0}, Budget{256, 1}, Budget{256, 1, 4}}) {
        auto r = replay(b, pins, locks, budget);
        CHECK(r.state == State::Unknown);
        CHECK(r.accepted.empty());
        CHECK(r.witnesses.empty());
    }
    CHECK_THROWS_AS(replay(b, {original}, locks), std::invalid_argument);
    CHECK_THROWS_AS(replay(b, {original, original}, locks), std::invalid_argument);
    CHECK_THROWS_AS(replay(b, {original, {0}}, locks), std::invalid_argument);
    CHECK_THROWS_AS(replay(b, pins, std::vector<LockGroup>(7)), std::invalid_argument);
    CHECK_THROWS_AS(replay(b, pins, {{{1}, {}}, {{1}, {}}}), std::invalid_argument);
    CHECK_THROWS_AS(replay(b, pins, {{{99}, {}}}), std::invalid_argument);
    auto broken = b;
    broken.nets[0].pads.pop_back();
    CHECK_THROWS_AS(replay(broken, pins, locks), std::invalid_argument);
    broken = b;
    broken.pads[2].copper = broken.pads[0].copper;
    CHECK(replay(broken, pins, locks).state == State::Conflict);
    broken = b;
    broken.fixed_wires[1].pts = {{2000, 14500}, {3000, 14500}};
    auto loose = replay(broken, pins, locks);
    CHECK(loose.state == State::Unknown);
    CHECK(loose.accepted.empty());
    b.fixed_vias[0].layer_from = 0;
    CHECK(replay(b, pins, locks).state == State::Unknown);
}

TEST_CASE("The same pinouts give identical sessions with one and four workers", "[preroute][replay981]") {
    auto b = connector();
    const std::vector<Pinout> pins{original, swap_bc, swap_ab, {2, 0, 0, 1, 1, 2, 3, 3}};
    std::string first;
    for (int workers : {1, 4, 1, 4, 1, 4}) {
        auto r = replay(b, pins, locks, {256, 1'000'000, workers});
        REQUIRE(r.state == State::Verified);
        REQUIRE(r.witnesses.size() == 4);
        if (first.empty()) first = sessions(r);
        CHECK(sessions(r) == first);
    }
}

// Write the actual pads and all copper of this two-layer fixture for KiCad.
std::string pcb(const Witness& witness) {
    const auto& b = witness.board;
    std::ostringstream s;
    s << std::fixed << std::setprecision(6);
    s << R"((kicad_pcb (version 20260206) (generator "hyperroute")
(general (thickness 1.6)) (paper "A4")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (1 "F.Mask" user) (3 "B.Mask" user))
(setup (pad_to_mask_clearance 0))
(gr_rect (start 0 0) (end 20 16) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    auto xy = [&](Vec2 p) { s << p.x / 1000 << ' ' << p.y / 1000; };
    for (const auto& p : b.pads) {
        const auto& layer = b.layers[p.copper.front().layer].name;
        s << "(footprint \"Land\" (layer \"" << layer << "\") (at ";
        xy(p.pos);
        s << ") (property \"Reference\" \"" << p.ref << p.pin
          << "\" (at 0 0) (layer \"F.SilkS\") (hide yes)) (pad \"1\" smd circle (at 0 0) (size 0.8 0.8) (layers \""
          << layer << "\") (net \"" << b.nets[p.net].name << "\")))\n";
    }
    auto wire = [&](int net, const auto& w) {
        for (Index i = 1; i < w.pts.size(); ++i) {
            s << "(segment (start ";
            xy(w.pts[i - 1]);
            s << ") (end ";
            xy(w.pts[i]);
            s << ") (width " << w.width / 1000 << ") (layer \"" << b.layers[w.layer].name << "\") (net \""
              << b.nets[net].name << "\"))\n";
        }
    };
    auto via = [&](int net, const auto& v) {
        s << "(via (at ";
        xy(v.pos);
        const auto& stack = b.vias[v.padstack];
        s << ") (size " << stack.diameter / 1000 << ") (drill " << stack.drill / 1000
          << ") (layers \"F.Cu\" \"B.Cu\") (net \"" << b.nets[net].name << "\"))\n";
    };
    for (const auto& w : b.fixed_wires) wire(w.net, w);
    for (const auto& v : b.fixed_vias) via(v.net, v);
    for (const auto& nr : witness.route.nets) REQUIRE(nr.arcs.empty());
    for (int i = 0; i < 4; ++i) {
        for (const auto& w : witness.route.nets[i].wires) wire(i, w);
        for (const auto& v : witness.route.nets[i].vias) via(i, v);
    }
    return s.str() + ")";
}

TEST_CASE("KiCad checks all copper on both connector replays", "[preroute][live981]") {
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        SKIP("KiCad is unavailable");
    }
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
                     ("kr-pinout-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    const auto file = dir / "board.kicad_pcb", report = dir / "drc.json";
    for (const auto& pinout : {swap_ab, swap_bc}) {
        auto result = replay(connector(), {original, pinout}, locks);
        REQUIRE(result.state == State::Verified);
        for (const auto& w : result.witnesses) {
            REQUIRE((std::ofstream(file) << pcb(w)).good());
            auto command = "\"" + cli + "\" pcb drc --severity-all --all-track-errors --format json --output \"" +
                           report.string() + "\" \"" + file.string() + "\"";
            REQUIRE(krtest::run_cmd_quiet(command) == 0);
            std::ifstream input(report);
            std::string json{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            INFO(json);
            if (krtest::require_live_kicad()) CHECK(json.find(R"("kicad_version": "10.0.9")") != std::string::npos);
            CHECK(json.find(R"("violations": [])") != std::string::npos);
            CHECK(json.find(R"("unconnected_items": [])") != std::string::npos);
            input.close();
            fs::remove(report);
        }
    }
    fs::remove_all(dir);
}
} // namespace
