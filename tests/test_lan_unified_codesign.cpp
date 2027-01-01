// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/lan_corouting.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "kicad_drc.hpp"
#include "test_environment.hpp"

#include <atomic>
#include <future>

namespace {
using namespace kr;
using namespace kr::lan;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
const fs::path source = fs::path(KR_SOURCE_DIR) / "tests/fixtures/lan-894.kicad_pcb";
const std::string root = "lan-894.kicad_sch";
const ProjectEdit value{Change::Value, root, "R1", "22k"};
const ProjectEdit gap{Change::Rule, "Default", "clearance", {}, 300};
const Lease sheet{{}, {}, {}, root};
const Lease matrix{{}, {}, {}, {}, "Default"};
const Route clk{"/CLK", "F.Cu", {{4050000, 5000000}, {4050000, 15000000}}};
const Route data{"/DATA", "F.Cu", {{5950000, 5000000}, {5950000, 15000000}}};

GuiSnapshot base() {
    GuiDocument doc;
    doc.open(source);
    doc.attach_schematic();
    return doc.snapshot();
}

struct Session {
    GuiSnapshot initial = base();
    Host host{initial};
    std::uint16_t port = host.listen();
    Peer a{initial, host.invite("Ana", 1h), port};
    Peer b{initial, host.invite("Ben", 1h), port};
    Peer c{initial, host.invite("Cam", 1h), port};
};

void live(const GuiDesign& design) {
    auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-894");
    for (const auto& [file, bytes] : design.sheets) std::ofstream(dir / file, std::ios::binary) << bytes;
    const auto board = dir / source.filename();
    std::ofstream(board, std::ios::binary) << design.board;
    std::ofstream(dir / "lan-894.kicad_pro", std::ios::binary) << *design.project;
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) REQUIRE_FALSE(krtest::require_live_kicad());
    else for (bool pcb : {false, true}) {
        const auto output = dir / "report.json";
        const auto command = "\"" + cli + (pcb ? "\" pcb drc --schematic-parity --all-track-errors" : "\" sch erc") +
            " --format json --severity-error --exit-code-violations --output \"" + output.string() +
            "\" \"" + (pcb ? board : dir / root).string() + "\"";
        const auto rc = krtest::run_cmd_quiet(command);
        std::ifstream in(output);
        const std::string report{std::istreambuf_iterator<char>(in), {}};
        INFO(report);
        REQUIRE(rc == 0);
        CHECK(report.find("\"violations\": []") != report.npos);
        if (pcb) {
            CHECK(report.find("\"unconnected_items\": []") != report.npos);
            CHECK(report.find("\"schematic_parity\": []") != report.npos);
        }
    }
    fs::remove_all(dir);
}

TEST_CASE("Project seats start offline and reject public endpoints", "[lan894][offline887]") {
    const auto initial = base();
    Host host(initial);
    const auto key = host.invite("Ana", 1h);
    for (const auto* ip : {"0.0.0.0", "example.org", "8.8.8.8", "::1"}) {
        CHECK_THROWS(host.listen(ip));
        CHECK_THROWS(Peer(initial, key, 1, ip).sync());
    }
    CHECK(host.view().seats.empty());
    CHECK(host.view().project_sha256 == project_digest(*initial.design));
}

TEST_CASE_METHOD(Session, "Matrix and sheet conflicts name the peer and the revision", "[lan894][live_view]") {
    REQUIRE(a.acquire(sheet, 1min));
    CHECK_FALSE(b.acquire(sheet, 1min));
    REQUIRE(b.acquire(matrix, 1min));
    CHECK_FALSE(c.acquire(matrix, 1min));
    REQUIRE(c.acquire({clk.net, {}, {}}, 1min));
    for (auto kind : {Change::RenameNet, Change::DeleteNet, Change::PinLabel}) {
        CHECK_FALSE(a.edit(0, {kind, root, kind == Change::PinLabel ? "R1.1" : "CLK", "NEW"}));
        CHECK(a.conflict().find("Cam") != std::string::npos);
        CHECK(a.conflict().find("/CLK") != std::string::npos);
    }
    CHECK_FALSE(a.edit(0, gap));
    CHECK_FALSE(b.edit(0, {Change::Rule, "Default", "width", {}, 50}));
    CHECK_FALSE(b.edit(0, {Change::Rule, "Default", "clearance", {}, 199}));
    CHECK_FALSE(b.edit(0, {Change::Rule, "Default", "clearance", {}, 1200}));
    CHECK_FALSE(b.edit(0, {Change::Rule, "Default", "waiver", {}, 400}));
    REQUIRE(host.view().revision() == 0);
    REQUIRE(b.edit(0, gap));
    CHECK_FALSE(c.submit(0, clk));
    CHECK(c.conflict().find("Ben Matrix Default clearance") != std::string::npos);
    REQUIRE(c.submit(1, clk));
    b.sync();
    CHECK_FALSE(b.undo(2, 1));
    CHECK(b.conflict().find("Cam PCB /CLK") != std::string::npos);
    CHECK_FALSE(c.undo(2, 1));
    REQUIRE(c.undo(2, 2));
    b.sync();
    REQUIRE(b.undo(3, 1));
    CHECK(host.view().project_sha256 == project_digest(*initial.design));
}

TEST_CASE_METHOD(Session, "Four seats replay sheet, matrix and independent paths", "[lan894][live_view]") {
    std::string digest;
    for (int pass = 0; pass < 3; ++pass) {
        Host hub(initial, pass ? 4 : 1);
        auto number = hub.listen();
        std::vector<std::unique_ptr<Peer>> peers;
        const Lease locks[] = {sheet, matrix, {clk.net, {}, {}}, {data.net, {}, {}}};
        for (int i = 0; i < 4; ++i) {
            auto key = hub.invite(std::to_string(i), 1h);
            peers.push_back(std::make_unique<Peer>(initial, key, number, "127.0.0.1", i % 2 ? 4 : 1));
            REQUIRE(peers.back()->acquire(locks[i], 1min));
        }
        std::vector<std::future<std::string>> jobs;
        for (int j = 0; j < 4; ++j) {
            int i = (pass + j) % 4;
            jobs.push_back(std::async(std::launch::async, [&, i] {
                auto& peer = *peers[i];
                for (int attempt = 0; attempt < 4; ++attempt) {
                    auto n = peer.view().revision();
                    if (i < 2 ? peer.edit(n, i ? gap : value) : peer.submit(n, i == 2 ? clk : data))
                        return std::string{};
                    if (peer.view().revision() == n) break;
                }
                return peer.conflict();
            }));
        }
        for (auto& job : jobs) REQUIRE(job.get() == "");
        const auto final = hub.view();
        REQUIRE(final.revision() == 4);
        if (!pass) {
            digest = final.project_sha256;
            live(*final.project);
        }
        CHECK(final.project_sha256 == digest);
        CHECK(final.project->sheets.at(root).find("22k") != std::string::npos);
        CHECK(final.project->board.find("22k") != std::string::npos);
        CHECK(final.project->project->find("0.300") != std::string::npos);
        for (auto& peer : peers) {
            peer->sync();
            const auto& result = *peer->view().project;
            CHECK(project_digest(result) == digest);
            CHECK(result.board == final.board);
            CHECK(result.sheets == final.project->sheets);
            CHECK(result.project == final.project->project);
        }
    }
}
}  // namespace
