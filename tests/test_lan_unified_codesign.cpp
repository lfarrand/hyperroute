// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/lan_corouting.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "kicad_drc.hpp"
#include "test_environment.hpp"

#include <catch2/generators/catch_generators.hpp>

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
    fs::copy(source.parent_path() / "lan-894-libs", dir, fs::copy_options::recursive);
    for (const auto& [file, bytes] : design.sheets) std::ofstream(dir / file, std::ios::binary) << bytes;
    const auto board = dir / source.filename();
    std::ofstream(board, std::ios::binary) << design.board;
    std::ofstream(dir / "lan-894.kicad_pro", std::ios::binary) << *design.project;
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) REQUIRE_FALSE(krtest::require_live_kicad());
    else for (bool pcb : {false, true}) {
        const auto output = dir / "report.json";
        const auto command = "\"" + cli + (pcb ? "\" pcb drc --schematic-parity --all-track-errors" : "\" sch erc") +
            " --format json --severity-all --exit-code-violations --output \"" + output.string() +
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
    CHECK_FALSE(b.edit(2, {Change::Rule, "Default", "width", {}, 400}));
    CHECK_FALSE(b.undo(2, 1));
    CHECK(b.conflict().find("Cam PCB /CLK") != std::string::npos);
    CHECK_FALSE(c.undo(2, 1));
    REQUIRE(c.undo(2, 2));
    b.sync();
    REQUIRE(b.undo(3, 1));
    CHECK(host.view().project_sha256 == project_digest(*initial.design));
}

TEST_CASE("Three and four seats replay sheet, matrix and independent paths", "[lan894][live_view]") {
    const int seats = GENERATE(3, 4);
    auto initial = base();
    std::string digest;
    for (int pass = 0; pass < 3; ++pass) {
        Host hub(initial, pass ? 4 : 1);
        auto number = hub.listen();
        std::vector<std::unique_ptr<Peer>> peers;
        const Lease locks[] = {sheet, matrix, {clk.net, {}, {}}, {data.net, {}, {}}};
        for (int i = 0; i < seats; ++i) {
            auto key = hub.invite(std::to_string(i), 1h);
            peers.push_back(std::make_unique<Peer>(initial, key, number, "127.0.0.1", i % 2 ? 4 : 1));
            REQUIRE(peers.back()->acquire(locks[i], 1min));
        }
        std::vector<std::future<std::string>> jobs;
        for (int j = 0; j < seats; ++j) {
            int i = (pass + j) % seats;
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
        if (seats == 3) {
            auto& layout = *peers.back();
            REQUIRE(layout.acquire(locks[3], 1min));
            REQUIRE(layout.submit(layout.view().revision(), data));
        }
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
TEST_CASE("A project requires a current authenticated invitation and identical files", "[lan894][live_view]") {
    auto initial = base();
    std::atomic<int> seconds{0};
    Host server(initial, 1, [&] { return Clock::time_point{} + std::chrono::seconds(seconds.load()); });
    auto token = server.invite("Ana", 30s);
    auto number = server.listen();
    auto bad = token;
    bad[0] ^= 1;
    CHECK_THROWS(Peer(initial, {}, number).sync());
    CHECK_THROWS(Peer(initial, bad, number).sync());
    auto inconsistent = std::make_shared<GuiDesign>(*initial.design);
    inconsistent->board.replace(inconsistent->board.find("10k"), 3, "1k");
    CHECK_THROWS(Host(GuiSnapshot{0, inconsistent}));
    auto mismatch = std::make_shared<GuiDesign>(*initial.design);
    mismatch->sheets.at(root) += " ";
    CHECK_THROWS(Peer({0, mismatch}, token, number).sync());
    Peer peer(initial, token, number);
    REQUIRE(peer.acquire(sheet, 1s));
    seconds = 1;
    CHECK_FALSE(peer.edit(0, value));
    REQUIRE(peer.acquire(sheet, 1min));
    seconds = 30;
    CHECK_THROWS(peer.edit(0, value));
    CHECK(server.view().seats.empty());
    CHECK(server.view().revision() == 0);
}

TEST_CASE_METHOD(Session, "Pin labels and placements require a checked native update", "[lan894][live_view]") {
    REQUIRE(a.acquire(sheet, 1min));
    CHECK_FALSE(a.edit(0, {Change::PinLabel, root, "R1.3", "OUT"}));
    CHECK_FALSE(a.edit(0, {Change::SheetName, root, "missing", "OUT"}));
    CHECK_FALSE(a.edit(0, {Change::RenameNet, root, "CLK", "DATA"}));
    for (const auto kind : {Change::RenameNet, Change::PinLabel}) {
        const auto n = a.view().revision();
        const bool ok = a.edit(n, {kind, root, kind == Change::PinLabel ? "R1.1" : "CLK", "OUT"});
        INFO(a.conflict());
        REQUIRE(ok);
        CHECK(a.view().board.find("/OUT") != std::string::npos);
        CHECK(a.view().board.find("/CLK") == std::string::npos);
        REQUIRE(a.undo(n + 1, n + 1));
        CHECK(a.view().project_sha256 == project_digest(*initial.design));
    }
    REQUIRE(c.acquire({{}, "R1", {}}, 1min));
    auto n = c.view().revision();
    CHECK_FALSE(c.edit(n, {Change::Place, "R1", {}, {}, 0, {5000000, 15000000}}));
    const bool ok = c.edit(n, {Change::Place, "R1", {}, {}, 0, {9000000, 5000000}});
    INFO(c.conflict());
    REQUIRE(ok);
    CHECK(read_kicad_pcb(c.view().board).footprints.at(0).position_um.x == 9000);
    REQUIRE(c.undo(n + 1, n + 1));
    CHECK(c.view().project_sha256 == project_digest(*initial.design));
}

TEST_CASE_METHOD(Session, "Independent undo keeps the other seats and restores all bytes", "[lan894][live_view]") {
    REQUIRE(a.acquire(sheet, 1min));
    REQUIRE(b.acquire(matrix, 1min));
    REQUIRE(a.edit(0, value));
    b.sync();
    for (const auto* field : {"width", "diff_pair_width", "diff_pair_gap"}) {
        auto n = b.view().revision();
        const bool ok = b.edit(n, {Change::Rule, "Default", field, {}, 350});
        INFO(b.conflict());
        REQUIRE(ok);
    }
    a.sync();
    const auto settings = a.view().project->project;
    REQUIRE(a.undo(4, 1));
    CHECK(a.view().project->project == settings);
    CHECK(a.view().project->sheets == initial.design->sheets);
    CHECK(a.view().board == initial.design->board);
    b.sync();
    CHECK_FALSE(b.undo(5, 2));
    for (int n = 4; n >= 2; --n) REQUIRE(b.undo(b.view().revision(), n));
    c.sync();
    CHECK(c.view().project_sha256 == project_digest(*initial.design));
    CHECK(c.view().project->project == initial.design->project);
    CHECK(c.view().log.back().actor == "Ben");
    CHECK(c.view().log.back().undo == 2);
}

TEST_CASE_METHOD(Session, "The desktop installs and saves one checked revision", "[lan894][live_view]") {
    auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-894-save");
    auto board = dir / source.filename();
    for (auto ext : {".kicad_pcb", ".kicad_sch", ".kicad_pro"})
        fs::copy_file(fs::path(source).replace_extension(ext), fs::path(board).replace_extension(ext));
    GuiDocument doc;
    doc.open(board);
    doc.attach_schematic();
    doc.attach_schematic();
    REQUIRE(a.acquire(sheet, 1min));
    REQUIRE(a.edit(0, value));
    REQUIRE(b.acquire(matrix, 1min));
    REQUIRE(b.edit(1, gap));
    c.sync();
    const auto revision = doc.revision();
    REQUIRE(c.apply(doc));
    CHECK(doc.revision() == revision + 1);
    CHECK_FALSE(c.apply(doc));
    CHECK_THROWS(doc.save_as(dir / "copy.kicad_pcb"));
    CHECK_THROWS(doc.attach_schematic());
    doc.save();
    GuiDocument saved;
    saved.open(board);
    saved.attach_schematic();
    CHECK(project_digest(*saved.snapshot().design) == host.view().project_sha256);
    doc.undo();
    CHECK_THROWS(c.apply(doc));
    CHECK(project_digest(*doc.snapshot().design) == project_digest(*initial.design));
    fs::remove_all(dir);
}
TEST_CASE("Every seat finds the same regional clearance conflict", "[lan894][offline887]") {
    auto project = *base().design;
    project.project->replace(project.project->find("0.2,"), 3, "1.4");
    std::string message;
    for (unsigned threads : {1u, 4u}) {
        try {
            check_regions(project, threads);
            FAIL("The regional check accepted a clearance conflict.");
        } catch (const std::invalid_argument& issue) {
            if (message.empty()) message = issue.what();
            CHECK(message == issue.what());
            CHECK(message.find("Clearance conflict") != message.npos);
        }
    }
}

TEST_CASE_METHOD(Session, "A local file change cancels the complete project update", "[lan894][live_view]") {
    const auto dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-894-guard");
    for (auto ext : {".kicad_pcb", ".kicad_sch", ".kicad_pro"})
        fs::copy_file(fs::path(source).replace_extension(ext), fs::path(dir / source.filename()).replace_extension(ext));
    GuiDocument doc;
    doc.open(dir / source.filename());
    doc.attach_schematic();
    auto candidate = *initial.design;
    candidate.sheets.clear();
    CHECK_THROWS(doc.apply_project(candidate, doc.revision()));
    candidate.sheets["extra.kicad_sch"] = "extra";
    CHECK_THROWS(doc.apply_project(candidate, doc.revision()));
    REQUIRE(a.acquire(sheet, 1min));
    REQUIRE(a.edit(0, value));
    std::ofstream(dir / root, std::ios::app) << " ";
    CHECK_THROWS(a.apply(doc));
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.dirty());
    CHECK(project_digest(*doc.snapshot().design) == project_digest(*initial.design));
    fs::remove_all(dir);
}
}  // namespace
