// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/lan_corouting.hpp"
#include "kr/input_sha256.hpp"
#include "kr/native_board_model.hpp"
#include "kr/zone_fill_check.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"

#include <atomic>
#include <future>

namespace {
using namespace kr;
using namespace kr::lan;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

GuiSnapshot base() {
    auto design = std::make_shared<GuiDesign>();
    std::ifstream in(fs::path(KR_SOURCE_DIR) / "tests/fixtures/lan-887.kicad_pcb", std::ios::binary);
    design->board.assign(std::istreambuf_iterator<char>(in), {});
    REQUIRE(!design->board.empty());
    return {1, design};
}

Route run(int i) {
    const auto y = (3 + i * 3) * 1000000;
    return {"S" + std::to_string(i), "F.Cu", {{3000000, y}, {18000000, y}}};
}

Lease net(int i) { return {run(i).net, {}, {}}; }
Lease region() { return {{}, {}, std::pair{Point{2000000, 2000000}, Point{19000000, 4000000}}}; }

void verify(const View& view) {
    CHECK(input_sha256(view.board) == view.sha256);
    const auto m = make_native_board_for_routing(read_kicad_input(view.board, "lan.kicad_pcb"));
    REQUIRE(m.pcb.segments.size() == 3);
    REQUIRE_FALSE(m.pcb.zones.at(0).filled_polygons.empty());
    CHECK_FALSE(check_zone_fills(m.pcb).has_stale_fills());
    RouteResult trial;
    trial.nets.resize(m.board.nets.size());
    CHECK(verify_routes(m.board, trial, m.options()).empty());
    for (int i = 0; i < int(m.board.nets.size()); ++i)
        CHECK(krtest::copper_connected(m.board, trial, i, true));
    if (krtest::find_kicad_cli().empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        return;
    }
    const auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-887");
    const auto file = dir / "final.kicad_pcb";
    std::ofstream(file, std::ios::binary) << view.board;
    const auto report = dir / "drc.json";
    const auto cmd = "\"" + krtest::find_kicad_cli() +
        "\" pcb drc --all-track-errors --severity-all --format json --output \"" +
        report.string() + "\" \"" + file.string() + "\"";
    REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
    std::ifstream in(report);
    const std::string bytes{std::istreambuf_iterator<char>(in), {}};
    in.close();
    INFO(bytes);
    CHECK(bytes.find("\"violations\": []") != bytes.npos);
    CHECK(bytes.find("\"unconnected_items\": []") != bytes.npos);
    fs::remove_all(dir);
}

TEST_CASE("Co-routing starts offline and refuses public endpoints", "[lan887][offline887]") {
    const auto initial = base();
    CHECK_THROWS(Host(GuiSnapshot{0, nullptr}));
    Host host(initial);
    auto key = host.invite("a", 1h);
    CHECK_THROWS(host.invite("a", 2h));
    CHECK_THROWS(host.invite("b", 0s));
    for (auto ip : {"0.0.0.0", "127.0.0.2", "8.8.8.8", "example.org", "::1"}) {
        CHECK_THROWS(host.listen(ip));
        CHECK_THROWS(Peer(initial, key, 1234, ip).sync());
    }
    CHECK_THROWS(Peer(initial, {}, 1234).sync());
    CHECK(host.view().seats.empty());
    CHECK(host.view().board == initial.design->board);
}

TEST_CASE("Only a current seat token can change the common board", "[lan887][live_view]") {
    const auto initial = base();
    std::atomic<int> seconds = 0;
    Host host(initial, 1, [&] { return Clock::time_point{} + std::chrono::seconds(seconds.load()); });
    const auto port = host.listen();
    CHECK_THROWS(host.listen());
    const auto key = host.invite("a", 30s);
    auto bad = key;
    bad[0] ^= 1;
    CHECK_THROWS(Peer(initial, bad, port).sync());
    auto wrong = std::make_shared<GuiDesign>(*initial.design);
    wrong->rules = "different";
    CHECK_THROWS(Peer({0, wrong}, key, port).sync());
    Peer a(initial, key, port), b(initial, host.invite("b", 1h), port);
    a.sync({2, 5}, "S0");
    CHECK_FALSE(a.submit(0, run(0)));
    CHECK_THROWS(a.acquire(net(0), 0s));
    REQUIRE(a.acquire(net(0), 4s));
    CHECK_FALSE(b.acquire(net(0), 1s));
    CHECK(b.view().seats.at("a").selection == "S0");
    CHECK(b.view().seats.at("a").cursor == Point{2, 5});
    seconds = 4;
    CHECK_FALSE(a.submit(0, run(0)));
    REQUIRE(b.acquire(net(0), 60s));
    REQUIRE(a.acquire(region(), 10s));
    CHECK_FALSE(b.acquire(region(), 10s));
    CHECK_FALSE(b.submit(0, run(0)));
    CHECK_FALSE(a.submit(0, run(0)));
    CHECK_FALSE(a.submit(0, run(1)));
    b.release();
    REQUIRE(b.acquire({{}, "A0", {}}, 10s));
    CHECK_FALSE(a.submit(0, run(0)));
    b.release();
    REQUIRE(a.submit(0, run(0)));
    seconds = 30;
    CHECK_THROWS(a.sync());
    CHECK_THROWS(host.invite("a", 1h));
    CHECK_THROWS(a.undo(1, 1));
    CHECK(host.view().seats.empty());
    CHECK(host.view().revision() == 1);
}

TEST_CASE("Three live seats replay identical copper and pours in each order", "[lan887][live_view]") {
    const auto initial = base();
    std::string reference;
    for (int pass = 0; pass < 3; ++pass) {
        Host host(initial, pass == 0 ? 1 : 4);
        auto port = host.listen();
        std::vector<std::unique_ptr<Peer>> peers;
        for (int i = 0; i < 3; ++i) {
            peers.push_back(std::make_unique<Peer>(initial, host.invite(run(i).net, 1h), port,
                                                    "127.0.0.1", i == 0 ? 1 : 4));
            REQUIRE(peers.back()->acquire(net(i), 60s));
        }
        for (int j = 0; j < 3; ++j) {
            int i = (pass + j) % 3;
            auto& p = *peers[i];
            p.sync();
            REQUIRE(p.submit(p.view().revision(), run(i)));
            CHECK(host.view().log.back().actor == run(i).net);
        }
        const auto final = host.view();
        if (pass == 0) {
            verify(final);
            reference = final.board;
        }
        CHECK(final.board == reference);
        for (auto& p : peers) {
            p->sync();
            CHECK(p->view().board == final.board);
            CHECK(p->view().sha256 == final.sha256);
        }
        Peer late(initial, host.invite("late", 1h), port);
        late.sync();
        CHECK(late.view().sha256 == final.sha256);
        CHECK(late.view().log.size() == 3);
    }
}

TEST_CASE("Three simultaneous engineers retry only disjoint stale paths", "[lan887][live_view]") {
    const auto initial = base();
    Host host(initial);
    const auto port = host.listen();
    std::vector<std::unique_ptr<Peer>> peers;
    for (int i = 0; i < 3; ++i) {
        peers.push_back(std::make_unique<Peer>(initial, host.invite(run(i).net, 1h), port));
        REQUIRE(peers.back()->acquire(net(i), 60s));
    }
    std::vector<std::future<bool>> jobs;
    for (int i = 0; i < 3; ++i) {
        jobs.push_back(std::async(std::launch::async, [&, i] {
            auto& peer = *peers[i];
            for (int attempt = 0; attempt < 3; ++attempt) {
                const auto before = peer.view().revision();
                if (peer.submit(before, run(i))) return true;
                if (peer.view().revision() == before) return false;
            }
            return false;
        }));
    }
    for (auto& job : jobs) REQUIRE(job.get());
    const auto final = host.view();
    REQUIRE(final.revision() == 3);
    for (auto& peer : peers) {
        peer->sync();
        CHECK(peer->view().board == final.board);
        CHECK(peer->view().sha256 == final.sha256);
    }
}

TEST_CASE("One simultaneous request wins and the other seat must review the result", "[lan887][live_view]") {
    const auto initial = base();
    Host host(initial);
    auto port = host.listen();
    Peer a(initial, host.invite("a", 1h), port), b(initial, host.invite("b", 1h), port);
    REQUIRE(a.acquire(net(0), 1min));
    REQUIRE(b.acquire(net(1), 1min));
    auto crossing = run(1);
    crossing.path.insert(crossing.path.begin() + 1, {9000000, 2000000});
    auto first = std::async(std::launch::async, [&] { return a.submit(0, run(0)); });
    auto second = std::async(std::launch::async, [&] { return b.submit(0, crossing); });
    const bool won = first.get();
    REQUIRE(won != second.get());
    a.sync();
    b.sync();
    const auto hash = host.view().sha256;
    CHECK(a.view().sha256 == hash);
    CHECK(b.view().sha256 == hash);
    CHECK_FALSE((won ? b : a).submit(1, won ? crossing : run(0)));
    CHECK(host.view().sha256 == hash);
    CHECK(host.view().revision() == 1);
}

TEST_CASE("A local document change stops a remote update", "[lan887][live_view]") {
    GuiDocument doc;
    const auto file = fs::path(KR_SOURCE_DIR) / "tests/fixtures/lan-887.kicad_pcb";
    doc.open(file);
    const auto initial = doc.snapshot();
    Host host(initial);
    const auto port = host.listen();
    Peer a(initial, host.invite("a", 1h), port);
    REQUIRE(a.acquire(net(0), 1min));
    REQUIRE(a.submit(0, run(0)));
    doc.open(file);
    CHECK_THROWS(a.apply(doc));
    CHECK(doc.snapshot().design->board == initial.design->board);
    CHECK_FALSE(doc.dirty());
}

TEST_CASE("Undo preserves other nets and refuses a dependent run", "[lan887][live_view]") {
    const auto initial = base();
    Host host(initial);
    const auto port = host.listen();
    Peer a(initial, host.invite("a", 1h), port), b(initial, host.invite("b", 1h), port);
    REQUIRE(a.acquire(net(0), 1min));
    REQUIRE(b.acquire(net(1), 1min));
    auto retraced = run(0);
    retraced.path.push_back(retraced.path.front());
    CHECK_FALSE(a.submit(0, retraced));
    CHECK_FALSE(a.submit(0, {"S0", "F.Cu", {}}));
    CHECK_FALSE(a.submit(1, run(0)));
    REQUIRE(a.submit(0, run(0)));
    const auto first = a.view().sha256;
    CHECK_FALSE(a.submit(1, run(0)));
    CHECK_FALSE(b.submit(0, run(1)));
    CHECK_FALSE(b.undo(1, 1));
    REQUIRE(b.submit(1, run(1)));
    a.sync();
    REQUIRE(a.undo(2, 1));
    CHECK(read_kicad_pcb(a.view().board).segments.at(0).net_name == "S1");
    CHECK_FALSE(a.undo(3, 1));
    b.sync();
    REQUIRE(b.undo(3, 2));
    CHECK(b.view().sha256 == input_sha256(initial.design->board));
    a.sync();
    REQUIRE(a.submit(4, run(0)));
    REQUIRE(a.submit(5, {"S0", "F.Cu", {{18000000, 3000000}, {12000000, 4000000}, {3000000, 3000000}}}));
    CHECK_FALSE(a.undo(6, 5));
    REQUIRE(a.undo(6, 6));
    CHECK(a.view().sha256 == first);
    REQUIRE(a.undo(7, 5));
    CHECK(a.view().board == initial.design->board);
    CHECK(a.view().log.back().actor == "a");
}
}  // namespace
