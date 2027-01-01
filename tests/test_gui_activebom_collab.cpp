// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_activebom_collab.hpp"
#include "kr/input_sha256.hpp"
#include "cross_probe_files.hpp"

#include <catch2/catch_test_macros.hpp>

#ifdef KR_TEST_BOM_PANEL
#include "imgui.h"
#include "imgui_internal.h"
#endif

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::workbench;
using namespace kr::collab;
using std::string;
namespace fs = std::filesystem;

struct Scratch {
    fs::path dir;
    Scratch() {
        for (int i = 0; i < 1000; ++i) {
            dir = fs::temp_directory_path() / ("activebom-" + std::to_string(i));
            if (fs::create_directory(dir)) return;
        }
        throw std::runtime_error("Cannot create test directory");
    }
    ~Scratch() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
};

constexpr auto first = "2026-01-01T00:00:00Z";
constexpr auto later = "2026-02-01T00:00:00Z";
constexpr auto day = std::chrono::year(2026) / 1 / 1;
const VariantCostRequest order{5, "Local", "USD", day, day + std::chrono::months(2)};
const TemplateApproval proof{1, "Lee", "symbol", "footprint", {{"1","IN"}, {"2","GND"}}, true};
const ManagedTemplate pattern{"Regulator", 1, input_sha256(proof.symbol_bytes),
                              input_sha256(proof.footprint_bytes)};
const Probe link{"U1", "sch/1", "pcb/1", "A", pinout_digest(proof.pins)};
const string declaration = R"({"manufacturer":"Maker","mpn":"A","package":"S2","revision":"1",
 "jurisdiction":"EU","issuer":"Factory","issued":"2026-01-01","retrieved":"2026-02-01",
 "expires":"2027-01-01","signed":true,"standard":"IPC-1754","kind":"reach","complete":true,
 "substances":[{"scope":"connector","cas":"7439-92-1","ppm":1000}]})";

Component part(string key) {
    return {key, key, "Maker", "S2", "5 V", "2 W", "85 C", "Active", pattern.symbol_sha256,
            pattern.footprint_sha256, link.pinout_sha256, true, true, 1, 100, {80,60,40,20}, {}};
}

DbLib catalog() {
    DbLib db;
    auto a = part("A");
    a.approved = {"B", "C", "D", "Missing"};
    db.commit(a, proof);
    auto cheap = part("C");
    cheap.prices = {30,20,10,5};
    cheap.lifecycle = "Approved";
    db.commit(cheap, proof);
    db.commit(part("B"), proof);
    auto other = part("D");
    auto different = proof;
    different.pins["2"] = "OUT";
    other.pinout_sha256 = pinout_digest(different.pins);
    db.commit(other, different);
    return db;
}

DbLib change(const string& before, const string& after) {
    auto csv = catalog().csv();
    csv.replace(csv.find(before), before.size(), after);
    DbLib db;
    db.refresh_csv(csv);
    return db;
}

TEST_CASE("ActiveBOM reads a local snapshot only on request", "[activebom]") {
    Scratch tmp;
    ActiveBomPanel p("a", "base");
    const auto db = catalog();
    p.published = first;
    p.source = (tmp.dir / "catalog.csv").string();
    std::ofstream(p.source, std::ios::binary) << db.csv();
    CHECK(p.bom.database().parts().empty());
    CHECK(p.bom.view(order).rows.empty());
    p.read_snapshot();
    p.bom.bind(link);
    CHECK(p.bom.database().parts() == db.parts());
    std::ofstream(p.source, std::ios::binary) << change("Active","Obsolete").csv();
    CHECK(p.bom.view(order).rows.at(0).light == Light::Green);
    p.published = later;
    p.read_snapshot();
    CHECK(p.bom.view(order).rows.at(0).light == Light::Red);
    p.read_snapshot();
    p.source = (tmp.dir / "bad.csv").string();
    CHECK_THROWS(p.read_snapshot());
    std::ofstream(p.source) << "bad";
    CHECK_THROWS(p.read_snapshot());
    for (const auto* source : {"https://example.invalid/parts.csv", "//server/db", "file:parts", R"(\\host\a)"}) {
        p.source = source;
        CHECK_THROWS_AS(p.read_snapshot(), std::invalid_argument);
        CHECK_THROWS(p.review.save_git(p.source));
    }
    CHECK(p.bom.database().parts().at("A").lifecycle == "Obsolete");
}

TEST_CASE("SQLite and Git give the same design bindings as CSV", "[activebom]") {
    Scratch tmp;
    const auto db = catalog();
    ActiveBomPanel p("a", "base");
    p.published = first;
    p.source = (tmp.dir / "parts.db").string();
    CHECK_THROWS(p.read_snapshot());
    if (has_sqlite()) {
        db.save_sqlite(p.source);
        p.read_snapshot();
        p.bom.bind(link);
        CHECK(p.bom.probe("pcb/1").schematic_id == "sch/1");
        CHECK(p.bom.database().parts() == db.parts());
        change("5 V", "2 V").save_sqlite(p.source);
        p.published = later;
        CHECK_THROWS(p.read_snapshot());
        CHECK(p.bom.holds().contains("U1"));
    } else CHECK_THROWS(db.save_sqlite(p.source));
    p.source = (tmp.dir / "parts.git").string();
    if (has_local_git()) {
        p.part_commit = db.save_git(p.source);
        const auto newer = change("Active","NRND").save_git(p.source);
        CHECK(newer != p.part_commit);
        p.published = first;
        p.read_snapshot();
        CHECK(p.bom.database().parts() == db.parts());
        p.published = later;
        p.part_commit.clear();
        p.read_snapshot();
        CHECK(p.bom.database().parts().at("A").lifecycle == "NRND");
        p.part_commit = "short";
        CHECK_THROWS(p.read_snapshot());
    } else CHECK_THROWS(p.read_snapshot());
}

TEST_CASE("A breaking refresh holds the instance and preserves the whole catalog", "[activebom]") {
    ActiveBomWorkbench model;
    const auto db = catalog();
    model.refresh(db, first);
    model.bind(link);
    CHECK_THROWS(model.bind(link));
    CHECK_THROWS(model.bind({"U2","s2","p2","D",link.pinout_sha256}));
    auto incoming = change(pattern.symbol_sha256, input_sha256("different"));
    SECTION("Footprint") { incoming = change(pattern.footprint_sha256, input_sha256("other")); }
    SECTION("Symbol") {}
    SECTION("Pinout") { incoming = change(link.pinout_sha256, input_sha256("wrong")); }
    SECTION("Package") { incoming = change("S2","QFN"); }
    SECTION("Rating") { incoming = change("2 W","1 W"); }
    SECTION("Temperature") { incoming = change("85 C","65 C"); }
    SECTION("Missing key") { incoming = {}; }
    CHECK_THROWS(model.refresh(incoming, later));
    CHECK(model.database().csv() == db.csv());
    const auto held = model.view(order).rows.at(0);
    CHECK(held.light == Light::Red);
    CHECK(held.alternates.empty());
    CHECK_THROWS(model.substitute("U1", "C", 1));
    model.refresh(change("Active", "NRND"), later);
    CHECK(model.holds().empty());
    CHECK(model.view(order).rows.at(0).light == Light::Amber);
    CHECK_THROWS(model.refresh(db, first));
}

TEST_CASE("Stock, price breaks and exact alternate pinouts follow the current order", "[activebom]") {
    ActiveBomWorkbench model;
    model.refresh(catalog(), first);
    model.bind(link);
    model.bind({"U2","sch/2","pcb/2","A",link.pinout_sha256});
    CHECK(model.probe("sch/1").pcb_id == "pcb/1");
    const auto view = model.view(order);
    REQUIRE(view.cost.lines.size() == 1);
    CHECK(view.cost.lines[0].required == 10);
    CHECK(view.cost.lines[0].price_break->from_quantity == 10);
    CHECK(view.cost.total_micros == 600);
    CHECK(view.rows.at(0).alternates == std::vector<string>{"C","B"});
    CHECK_THROWS(model.substitute("pcb/1","D",1));
    CHECK_THROWS(model.substitute("U1","C",101));
    CHECK(model.probe("U1").key == "A");
    auto more = order;
    more.boards = 51;
    CHECK(model.view(more).rows.at(0).light == Light::Red);
    model.refresh(change("\"100\"","\"0\""), later);
    CHECK(model.view(order).rows.at(0).light == Light::Red);
    CHECK_FALSE(model.view(order).cost.total_micros);
    model.substitute("pcb/1","C",5);
    CHECK(model.probe("sch/1").key == "C");
    CHECK(model.probe("U1").pinout_sha256 == link.pinout_sha256);
    CHECK(model.probe("U2").key == "A");
    CHECK(model.view(order).rows.at(0).light == Light::Green);
}

TEST_CASE("Revision-specific declarations take priority over component flags", "[activebom]") {
    ActiveBomWorkbench model;
    model.refresh(catalog(), first);
    model.bind(link);
    ComplianceAuditor evidence("2026-03-01", "EU");
    evidence.ingest(declaration);
    const auto view = model.view(order, &evidence);
    CHECK(view.audit.fitted.at(0).assessment.reach.status == ComplianceStatus::Pass);
    CHECK(view.audit.fitted.at(0).assessment.rohs.status == ComplianceStatus::Unassessed);
    CHECK(view.rows.at(0).light == Light::Red);
}

TEST_CASE("Managed templates enforce the revision, ratings, digests and approval", "[activebom]") {
    ActiveBomPanel p("a","base");
    p.published = first;
    p.pattern = pattern;
    p.draft = part("A");
    p.approval = proof;
    p.pin_table = "1,IN\n2,GND\n";
    auto invalid = p;
    SECTION("Missing voltage") { invalid.draft.voltage = " "; }
    SECTION("Missing power") { invalid.draft.power.clear(); }
    SECTION("Missing temperature") { invalid.draft.temperature.clear(); }
    SECTION("Missing template") { invalid.pattern.name.clear(); }
    SECTION("Invalid version") { invalid.pattern.version = 0; }
    SECTION("Obsolete") { invalid.draft.lifecycle = "Obsolete"; }
    SECTION("NRND") { invalid.draft.lifecycle = "NRND"; }
    SECTION("Unapproved") { invalid.approval.lifecycle_approved = false; }
    SECTION("Different symbol") { invalid.approval.symbol_bytes += "!"; }
    SECTION("Different footprint") { invalid.approval.footprint_bytes += "!"; }
    SECTION("Duplicate pin") { invalid.pin_table += "1,OUT"; }
    CHECK_THROWS(invalid.save_part());
    CHECK(invalid.bom.database().parts().empty());
    p.save_part();
    CHECK_THROWS(p.save_part());
    p.draft = part("B");
    p.draft.lifecycle = "Approved";
    p.published = later;
    p.approval.symbol_bytes = "new";
    p.pattern.symbol_sha256 = input_sha256("new");
    CHECK_THROWS(p.pattern.validate(p.draft, p.approval));
    CHECK_THROWS(p.save_part());
    ++p.pattern.version;
    p.save_part();
    CHECK(p.bom.database().parts().size() == 2);
}

Edit move(std::int64_t x) { return {"U1", MoveComponent{{x,0}}}; }

TEST_CASE("A review choice applies once to the exact pair", "[activebom]") {
    ReviewSession a("a","board"), b("b","board");
    a.edit(move(1));
    const auto remote = b.edit(move(2));
    CHECK(a.receive(remote) == Receipt::Accepted);
    CHECK(a.receive(remote) == Receipt::Duplicate);
    const auto conflict = a.board().conflicts.at(0);
    a.resolve(conflict, Decision::Defer);
    CHECK_THROWS(a.resolve(conflict, Decision::Merge));
    CHECK_THROWS(a.resolve(conflict, Decision::Merge, Edit{"U2", MoveComponent{{9,0}}}));
    auto action = Decision::AcceptLocal;
    std::int64_t expected = 1;
    SECTION("Local") {}
    SECTION("Peer") { action = Decision::AcceptPeer; expected = 2; }
    SECTION("Merge") { action = Decision::Merge; expected = 3; }
    SECTION("Keep proposals") { action = Decision::KeepBoth; expected = 2; }
    SECTION("Reject both") { action = Decision::Reject; expected = 0; }
    a.resolve(conflict, action, move(3));
    const auto state = a.board();
    CHECK(state.conflicts.empty());
    REQUIRE(a.reviews().size() == 1);
    CHECK(a.reviews().begin()->second.decision == action);
    CHECK(a.reviews().begin()->second.reviewer == "a");
    if (expected) CHECK(std::get<MoveComponent>(state.edits.at(0).change).position.x == expected);
    else CHECK(state.edits.empty());
    CHECK_THROWS(a.resolve(conflict, action));
    if (has_local_git()) {
        Scratch tmp;
        const auto repo = tmp.dir / "reviews.git";
        a.comment("t", {1,2}, "U1", "Review");
        const auto commit = a.save_git(repo);
        b.load_git(repo, commit);
        CHECK(b.board().sha256 == state.sha256);
        CHECK(b.replay_bytes() == a.replay_bytes());
        CHECK(b.reviews().begin()->second.decision == action);
        CHECK(b.threads() == a.threads());
        b.save_git(repo);
        a.load_git(repo);
        CHECK(a.board().conflicts.empty());
    }
}

TEST_CASE("A later move and an unrelated decision cannot erase an open conflict", "[activebom]") {
    ReviewSession a("a","board"), b("b","board"), c("c","board");
    a.edit(move(1));
    a.receive(b.edit(move(2)));
    const auto early = a.board().conflicts.at(0);
    a.receive(c.edit(move(3)));
    REQUIRE(a.board().conflicts.size() == 3);
    a.edit(move(4));
    REQUIRE(a.board().conflicts.size() == 3);
    a.resolve(early, Decision::AcceptPeer);
    REQUIRE(a.board().conflicts.size() == 2);
    auto state = a.board();
    CHECK(std::get<MoveComponent>(state.edits.at(0).change).position.x == 4);
    for (const auto& conflict : state.conflicts)
        if (conflict.displaced.op_id.peer_id == "b") CHECK_THROWS(a.resolve(conflict, Decision::AcceptLocal));
    if (has_local_git()) {
        Scratch tmp;
        const auto repo = tmp.dir / "reviews.git";
        a.save_git(repo);
        c.load_git(repo);
        CHECK(c.board().conflicts.size() == 2);
        CHECK(c.reviews().size() == 3);
        CHECK(c.replay_bytes() == a.replay_bytes());
        ReviewSession wrong("z","other");
        CHECK_THROWS(wrong.load_git(repo));
        CHECK(wrong.reviews().empty());
    }
}

TEST_CASE("Replay is causal across delivery orders and lease expiry is exact", "[activebom]") {
    ReviewSession a("a","base"), b("b","base");
    const auto root = a.edit(move(0));
    b.receive(root);
    const auto local = a.edit(move(1));
    const auto remote = b.edit(move(2));
    a.receive(remote);
    const std::array ops{root, local, remote};
    std::array indices{0,1,2};
    do {
        ReviewSession copy("reader","base");
        for (auto index : indices) copy.receive(ops.at(index));
        REQUIRE(copy.board().conflicts.size() == 1);
        CHECK(copy.replay_bytes() == a.replay_bytes());
        CHECK(copy.board().sha256 == a.board().sha256);
    } while (std::next_permutation(indices.begin(), indices.end()));
    const auto left = a.acquire({"a", BBoxMm{1,1,5,5},"","F.Cu",3});
    CHECK(a.acquire({"b",BBoxMm{4,4,6,6},"","F.Cu",1}).overlapping_peers.contains("a"));
    CHECK(a.leases().size() == 2);
    a.advance(1);
    CHECK(a.leases().size() == 1);
    CHECK_FALSE(a.release("b", left.id));
    CHECK(a.release("a", left.id));
    CHECK(a.leases().empty());
}
} // namespace

#ifdef KR_TEST_BOM_PANEL
namespace {
TEST_CASE("The offline panel binds parts and records review actions in ImGui", "[activebom][gui]") {
    struct Context {
        Context() { ImGui::CreateContext(); }
        ~Context() { ImGui::DestroyContext(); }
    } context;
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1800, 2400};
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &w, &h);
    ActiveBomWindow window;
    window.peer = "a";
    window.genesis = "base";
    auto frame = [&](const char* button = nullptr, const string& first_id = {}, const string& second_id = {}) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1500, 2200});
        if (button) {
            const auto* win = ImGui::FindWindowByName("ActiveBOM and collaborative review");
            REQUIRE(win);
            auto id = win->ID;
            if (!first_id.empty()) id = ImHashStr(first_id.c_str(), 0, id);
            if (!second_id.empty()) id = ImHashStr(second_id.c_str(), 0, id);
            auto& ctx = *ImGui::GetCurrentContext();
            ctx.NavActivateId = ctx.NavActivateDownId = ImHashStr(button, 0, id);
        }
        window.draw();
        ImGui::Render();
    };
    frame();
    CHECK_FALSE(window.open);
    io.AddKeyEvent(ImGuiKey_F8, true);
    frame();
    io.AddKeyEvent(ImGuiKey_F8, false);
    frame("Start offline session");
    REQUIRE(window.panel);
    auto& p = *window.panel;
    Scratch temp;
    p.repository = (temp.dir / "session.git").string();
    p.source = (temp.dir / "catalog.csv").string();
    p.published = first;
    p.link = link;
    std::ofstream(p.source, std::ios::binary) << catalog().csv();
    frame();
    CHECK(p.bom.database().parts().empty());
    CHECK_FALSE(fs::exists(p.repository));
    frame("Refresh local snapshot");
    frame("Bind");
    REQUIRE(p.message.empty());
    frame("Cross-probe", "U1");
    REQUIRE(p.selected);
    CHECK(p.selected->pcb_id == "pcb/1");
    p.declaration = declaration;
    p.as_of = "2026-03-01";
    frame("Add declaration");
    REQUIRE(p.auditor);
    frame("Add declaration");
    frame("Clear evidence");
    frame("Use alternate","U1","C");
    CHECK(p.bom.probe("U1").key == "C");
    frame("Managed templates");
    REQUIRE(p.page == ActiveBomPanel::Page::Templates);
    p.pattern = pattern;
    p.draft = part("E");
    p.approval = proof;
    p.pin_table = "1,IN\n2,GND";
    p.published = later;
    frame("Validate and add part");
    CHECK(p.bom.database().parts().contains("E"));
    p.pattern = {};
    frame("Use template", "Regulator");
    CHECK(p.pattern.symbol_sha256 == pattern.symbol_sha256);
    frame("ActiveBOM");
    if (has_local_git()) {
        frame("Commit parts to local Git");
        CHECK_FALSE(p.part_commit.empty());
    }
    frame("Collaborative review");
    REQUIRE(p.page == ActiveBomPanel::Page::Review);
    p.entity = "U1";
    frame("Record move");
    frame("Causal history");
    ReviewSession peer("b","base");
    p.review.receive(peer.edit(move(2)));
    frame("Acquire");
    CHECK(p.review.leases().size() == 1);
    frame("Release##1");
    CHECK(p.review.leases().empty());
    p.now = 2;
    frame("Advance");
    REQUIRE(p.review.reviews().size() == 1);
    const auto key = p.review.reviews().begin()->first;
    frame("Accept remote", key.first, key.second);
    CHECK(p.review.board().conflicts.empty());
    frame();
    if (has_local_git()) {
        frame("Commit review");
        CHECK_FALSE(p.commit.empty());
        frame("Replay local Git");
    }
    CHECK(p.message.empty());
    frame("ActiveBOM");
    p.boards = 0;
    frame();
    CHECK_FALSE(p.message.empty());
    p.boards = 2;
    frame("Dismiss");
    CHECK(p.message.empty());
}
} // namespace
#endif

namespace {
TEST_CASE("A buffered child cannot hide its parents' conflict", "[activebom]") {
    ReviewSession a("a","base"), b("b","base"), reader("reader","base");
    const auto first_op = a.edit(move(1));
    const auto other = b.edit(move(2));
    a.receive(other);
    const auto joined = a.edit(move(3));
    CHECK(reader.receive(joined) == Receipt::Buffered);
    CHECK_THROWS(reader.replay_bytes());
    reader.receive(first_op);
    reader.receive(other);
    CHECK(reader.replay_bytes() == a.replay_bytes());
    CHECK(reader.log().replay().conflicts.empty());
    CHECK(reader.board().conflicts.size() == 1);
    CHECK(reader.reviews().begin()->first == a.reviews().begin()->first);
}

TEST_CASE("Local Git combines peer histories without losing reviews or leases", "[activebom]") {
    if (!has_local_git()) return;
    Scratch tmp;
    const auto repo = tmp.dir / "review.git";
    ReviewSession a("a","base"), b("b","base");
    a.edit(move(1));
    a.advance(2);
    a.acquire({"a", BBoxMm{0.25, 1, 2, 4}, "", "F.Cu", 8});
    a.comment("a", {0,0}, "U1", "A");
    const auto left = a.save_git(repo);
    b.edit(move(2));
    b.acquire({"b", {}, "RF", "F.Cu", 4});
    b.comment("b", {1,1}, "U2", "B");
    b.load_git(repo, left);
    REQUIRE(b.board().conflicts.size() == 1);
    REQUIRE(b.leases().size() == 2);
    CHECK(b.leases().begin()->second.request.region_bbox_mm->left == 0.25);
    CHECK(b.threads().size() == 2);
    const auto open = b.save_git(repo);
    a.load_git(repo, open);
    CHECK(a.leases().size() == 2);
    CHECK(a.board().sha256 == b.board().sha256);
    CHECK(a.replay_bytes() == b.replay_bytes());
    a.resolve(a.board().conflicts.at(0), Decision::AcceptLocal);
    a.load_git(repo, open);
    CHECK(a.board().conflicts.empty());
    b.resolve(b.board().conflicts.at(0), Decision::Reject);
    const auto rival = b.save_git(repo);
    CHECK_THROWS(a.load_git(repo, rival));
    CHECK(a.reviews().begin()->second.decision == Decision::AcceptLocal);
    a.advance(10);
    a.load_git(repo, left);
    CHECK(a.leases().empty());
    CHECK(a.reviews().size() == 1);
    ReviewSession fork("a", "base");
    fork.edit(move(42));
    CHECK_THROWS(fork.load_git(repo, left));
    CHECK(fork.log().operations().size() == 1);
}
} // namespace

namespace {
TEST_CASE_METHOD(probe_test::Files, "ActiveBOM selects a part on a repeated sheet by both IDs", "[activebom]") {
    auto data = bytes(board);
    data.insert(data.find("(path \"/b/chip"), "(uuid right) ");
    write(board, data);
    ActiveBomPanel panel("a", "base");
    panel.schematic = root.string();
    Probe target{"U1", "chip", "right", "A", link.pinout_sha256};
    panel.cross_probe(target);
    REQUIRE(panel.split);
    CHECK(panel.split->sheet() == 2);
    CHECK(panel.split->focus()->pad.first == 1);
    target.schematic_id = "wrong";
    CHECK_THROWS(panel.cross_probe(target));
    CHECK_FALSE(panel.split);
    target.pcb_id = "missing";
    CHECK_THROWS(panel.cross_probe(target));
    panel.schematic = "//remote/design.kicad_sch";
    CHECK_THROWS(panel.cross_probe(target));
}
} // namespace

namespace {
TEST_CASE("Every peer sees every concurrent pair in any delivery order", "[activebom]") {
    ReviewSession a("a", "base"), b("b", "base"), c("c", "base");
    const std::array ops{a.edit(move(1)), b.edit(move(2)), c.edit(move(3))};
    std::array indices{0, 1, 2};
    std::set<ConflictKey> keys;
    do {
        ReviewSession reader("reader", "base");
        for (auto index : indices) reader.receive(ops.at(index));
        REQUIRE(reader.board().conflicts.size() == 3);
        for (const auto& [key, entry] : reader.reviews()) keys.insert(key);
        CHECK(keys.size() == 3);
    } while (std::next_permutation(indices.begin(), indices.end()));
    a.receive(ops[1]);
    a.resolve(a.board().conflicts.front(), Decision::AcceptLocal);
    a.receive(ops[2]);
    CHECK(a.board().conflicts.size() == 2);
    CHECK(a.reviews().size() == 3);
}

TEST_CASE("A buffered track replacement preserves clearance review", "[activebom]") {
    ReviewSession a("a", "base"), b("b", "base"), reader("reader", "base");
    const auto root = a.edit({"left", AddVia{"A", {0, 0}, 10, 10}});
    b.receive(root);
    const auto hit = b.edit({"right", AddVia{"B", {2, 2}, 10, 10}});
    const auto clear = b.edit({"right", AddVia{"B", {200, 200}, 10, 10}});
    reader.receive(clear);
    reader.receive(hit);
    reader.receive(root);
    REQUIRE(reader.board().conflicts.size() == 1);
    CHECK(reader.board().conflicts.front().code == "CLEARANCE_CONFLICT_RECORD");
    CHECK(reader.log().replay().conflicts.empty());
    ReviewSession c("c", "base");
    a.receive(c.edit({"right", AddVia{"B", {1, 1}, 10, 10}}));
    const auto conflict = a.board().conflicts.at(0);
    CHECK_THROWS(a.resolve(conflict, Decision::Merge, move(2)));
    CHECK_THROWS(a.resolve(conflict, Decision::Merge, Edit{"left", AddVia{"A", {9, 9}, 10, 10}}));
    CHECK(a.board().conflicts.size() == 1);
}

TEST_CASE("A local Git restart restores a lease once", "[activebom]") {
    if (!has_local_git()) return;
    Scratch tmp;
    const auto repo = tmp.dir / "session.git";
    ReviewSession a("a","base"), restored("a","base");
    a.acquire({"a", {}, "RF", "F.Cu", 10});
    const auto commit = a.save_git(repo);
    restored.load_git(repo, commit);
    REQUIRE(restored.leases().size() == 1);
    CHECK(restored.release("a", restored.leases().begin()->first));
    restored.load_git(repo, commit);
    CHECK(restored.leases().empty());
}
} // namespace

namespace {
TEST_CASE("The template version gate survives a Git restart and a CSV refresh", "[activebom]") {
    if (!has_local_git()) return;
    Scratch tmp;
    ActiveBomWorkbench a, b;
    auto v2 = pattern;
    v2.version = 2;
    a.author(v2, part("X"), proof, first);
    const auto repo = tmp.dir / "library.git";
    a.database().save_git(repo);
    DbLib db;
    db.refresh_git(repo);
    b.refresh(db, first);
    CHECK(b.database().templates().at("Regulator").version == 2);
    b.refresh(catalog(), later);
    CHECK_THROWS(b.author(pattern, part("Y"), proof, "2026-04-01T00:00:00Z"));
    CHECK_FALSE(b.database().parts().contains("Y"));
    CHECK(b.database().templates().at("Regulator").version == 2);
}
} // namespace
