// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_command_bar_actions.hpp"
#include "kr/ai_glassbox_feedback.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kr::ai_command_bar;
using namespace kr::ai_glassbox;
using kr::input_sha256;
namespace fs = std::filesystem;

Board fixture() {
    Board b;
    b.revision = "R4";
    b.nets["VDD"] = {520000, 200000, "(constraint track_width (min 0.25mm))", true};
    b.nets["GND"] = {};
    b.objects = {{"U1", {Kind::Part, "VDD", {0, 0}}},
                 {"C1", {Kind::Decoupler, "VDD", {3000000, 0}}},
                 {"T1", {Kind::Stub, "VDD", {0, 3000000}, 100000}},
                 {"P1", {Kind::Pin, "VDD", {0, 0}}},
                 {"M1", {Kind::Marker, "VDD", {0, 0}, 0, "narrow stub"}}};
    return b;
}

// Exact CPU host for the fixture. The power net has two terminals and
// a minimum stub width. The grounded obstacle must clear the capacitor.
// Thermal/current readings are fixture solver samples indexed by width.
Report cpu(const Board& b) {
    auto cap = b.objects.at("C1").at;
    auto chip = b.objects.at("U1").at;
    auto width = b.objects.at("T1").width_nm;
    Report r{digest(b),
             {},
             std::abs(cap.x - chip.x) + std::abs(cap.y - chip.y),
             width < b.stub_nm ? 340000 : 330000,
             width < b.stub_nm ? 200 : 450,
             true};
    if (width < b.stub_nm) r.violations.insert("width/T1");
    for (const auto& [id, o] : b.objects)
        if (o.kind == Kind::Via && kr::exact::contact(o.at, o.at, cap, 600000) == kr::exact::Contact::Inside)
            r.violations.insert("clearance/C1/" + id);
    return r;
}

TEST_CASE("Dense graph synthesis is bounded and deterministic in both editors") {
    Board b;
    for (int i = 0; i < 500; ++i) {
        auto n = "N" + std::to_string(i);
        b.nets[n] = {};
        b.objects["U" + n] = {Kind::Part, n, {i, 0}};
        b.objects["C" + n] = {Kind::Decoupler, n, {i, 2000000}};
    }
    for (auto editor : {Editor::Pcb, Editor::Schematic}) {
        Selection s{editor, SelectionKind::Component, "UN42"};
        auto a = synthesize(b, s);
        auto repeat = synthesize(b, s);
        std::cout << (editor == Editor::Pcb ? "PCB" : "Schematic") << " work=" << a.work
                  << " latency_ns=" << a.latency_ns << '\n';
        REQUIRE(a.latency_ns >= 0);
        REQUIRE(a.latency_ns < 50000000);
        REQUIRE(a.work == (editor == Editor::Pcb ? 4500 : 4000));
        REQUIRE(a.work == repeat.work);
        REQUIRE(a.ranked == repeat.ranked);
        auto encode = [](const Catalog& catalog) {
            std::string bytes;
            for (const auto& action : catalog.ranked)
                bytes += action.id + " " + action.label + " " + std::to_string(action.score) + "\n";
            return bytes;
        };
        REQUIRE(encode(a) == encode(repeat));
        std::cout << "Catalog SHA-256 " << input_sha256(encode(a)) << '\n';
        REQUIRE(a.top_three().size() == 3);
        for (const auto& action : a.top_three())
            CHECK(action.id.ends_with("/N42"));
        CHECK(std::is_sorted(a.ranked.begin(), a.ranked.end(), [](const Action& a, const Action& b) {
            return a.score == b.score ? a.id < b.id : a.score > b.score;
        }));
        auto fallback = synthesize(b, s, std::nullopt);
        CHECK(a.ranked.front().score > fallback.ranked.front().score);
        CHECK(a.search("rLeN42").size() >= 1);
        CHECK(a.search("does-not-exist").empty());
    }
}

TEST_CASE("Each selection resolves its own net and every chip previews a copy") {
    Board b = fixture();
    const auto original = snapshot_bytes(b);
    for (auto editor : {Editor::Pcb, Editor::Schematic}) {
        for (auto [kind, id] : std::map<SelectionKind, std::string>{{SelectionKind::Component, "U1"},
                                                                    {SelectionKind::Net, "VDD"},
                                                                    {SelectionKind::Pin, "P1"},
                                                                    {SelectionKind::DrcMarker, "M1"},
                                                                    {SelectionKind::Region, ""},
                                                                    {SelectionKind::EmptyCanvas, ""}}) {
            Selection s{editor, kind, id, {10, 10}, {-10, -10}};
            CommandBar bar(b, s, cpu);
            REQUIRE(bar.key(Key::Open));
            REQUIRE(bar.items().size() >= 3);
            if (kind != SelectionKind::EmptyCanvas) CHECK(bar.items().front().score >= 1000);
            for (const auto& a : bar.items()) {
                REQUIRE(bar.key(Key::HoverPreview, a.id));
                CHECK(bar.preview()->before_sha256 == input_sha256(original));
                CHECK(bar.preview()->action == a);
                CHECK(snapshot_bytes(b) == original);
                if (!a.edit) CHECK_FALSE(bar.key(Key::EnterApply));
            }
        }
    }
}

TEST_CASE("Keyboard focus invalidates previews, Enter rechecks and Undo restores exact bytes") {
    auto b = fixture();
    const auto original = snapshot_bytes(b);
    CommandBar bar(b, {Editor::Pcb, SelectionKind::Component, "U1"}, cpu);
    CHECK_FALSE(bar.key(Key::ArrowUp));
    CHECK_FALSE(bar.undo_last());
    REQUIRE(bar.key(Key::Open));
    REQUIRE(bar.open());
    REQUIRE(bar.key(Key::ArrowUp));
    CHECK(bar.index() == bar.items().size() - 1);
    REQUIRE(bar.key(Key::ArrowDown));
    CHECK(bar.index() == 0);
    REQUIRE(bar.key(Key::Tab));
    CHECK(bar.index() == 1);
    REQUIRE(bar.key(Key::Filter, "zzzz"));
    CHECK_FALSE(bar.key(Key::Tab));
    REQUIRE(bar.key(Key::Filter, "PuLL/VdD"));
    REQUIRE(bar.items().size() == 1);
    CHECK_FALSE(bar.key(Key::HoverPreview, "bogus"));
    CHECK_FALSE(bar.key(Key::EnterApply));
    REQUIRE(bar.key(Key::HoverPreview));
    auto p = *bar.preview();
    REQUIRE(p.verified);
    CHECK(p.hpwl_delta_nm == -2000000);
    CHECK(p.action.edit->after.at.x == b.pull_nm);
    CHECK(p.drc_before == 1);
    CHECK(p.drc_after == 1);
    CHECK(p.new_violations == 0);
    REQUIRE(bar.key(Key::Tab));
    CHECK_FALSE(bar.key(Key::EnterApply));
    REQUIRE(bar.key(Key::HoverPreview));
    CHECK(*bar.preview() == p);
    REQUIRE(bar.key(Key::HoverPreview, bar.preview()->action.id));
    CHECK(*bar.preview() == p);
    REQUIRE(bar.key(Key::EnterApply));
    CHECK_FALSE(bar.open());
    CHECK(bar.transaction()->action_id == "pull/VDD");
    CHECK(bar.transaction()->before_sha256 == input_sha256(original));
    CHECK(bar.transaction()->after_sha256 == digest(b));
    CHECK(b.objects.at("C1").at.x == 1000000);
    b.revision = "external";
    CHECK_FALSE(bar.undo_last());
    b.revision = "R4";
    REQUIRE(bar.key(Key::Undo));
    CHECK(snapshot_bytes(b) == original);
    CHECK_FALSE(bar.undo_last());
    REQUIRE(bar.key(Key::Open));
    REQUIRE(bar.key(Key::HoverPreview, "widen/VDD"));
    CHECK(bar.preview()->thermal_delta_mk == -10000);
    CHECK(bar.preview()->current_delta_ma == 250);
    CHECK(bar.preview()->drc_after == 0);
    REQUIRE(bar.key(Key::EscapeCancel));
    CHECK_FALSE(bar.key(Key::EnterApply));
    CHECK(snapshot_bytes(b) == original);
}

TEST_CASE("Real geometry failures and missing, stale or changed CPU evidence cannot commit") {
    auto b = fixture();
    Selection s{Editor::Pcb, SelectionKind::Net, "VDD", {3000000, 0}};
    auto original = b;
    CommandBar bar(b, s, cpu);
    REQUIRE(bar.key(Key::Open));
    for (auto id : {"return/VDD", "stitch/GND"}) {
        REQUIRE(bar.key(Key::HoverPreview, id));
        CHECK(bar.preview()->drc_after == 2);
        CHECK(bar.preview()->new_violations == 1);
        CHECK_FALSE(bar.preview()->verified);
        CHECK_FALSE(bar.key(Key::EnterApply));
    }
    CHECK(b == original);
    bool drift = false;
    CommandBar changed(b, s, [&](const Board& copy) {
        auto r = cpu(copy);
        if (drift && r.violations.empty()) r.violations.insert("different");
        return r;
    });
    REQUIRE(changed.key(Key::Open));
    REQUIRE(changed.key(Key::HoverPreview, "widen/VDD"));
    drift = true;
    CHECK_FALSE(changed.key(Key::EnterApply));
    REQUIRE(changed.key(Key::HoverPreview));
    CHECK(changed.preview()->drc_before == changed.preview()->drc_after);
    CHECK(changed.preview()->new_violations == 1);
    for (const Verify& verify :
         std::vector<Verify>{{},
                             [](const Board&) -> Report { throw std::runtime_error("offline"); },
                             [](const Board&) { return Report{}; },
                             [](const Board& copy) {
                                 auto r = cpu(copy);
                                 r.board_sha256 = "old";
                                 return r;
                             }}) {
        CommandBar refused(b, s, verify);
        REQUIRE(refused.key(Key::Open));
        REQUIRE(refused.key(Key::HoverPreview, "pull/VDD"));
        CHECK_FALSE(refused.preview()->verified);
        CHECK_FALSE(refused.key(Key::EnterApply));
    }
    CHECK(b == original);
    REQUIRE(bar.key(Key::HoverPreview, "pull/VDD"));
    b.nets.at("VDD").rule = "changed";
    CHECK_FALSE(bar.key(Key::EnterApply));
    CHECK_FALSE(bar.key(Key::HoverPreview));
}

TEST_CASE("Legal via, pin and width edits undo in one step, axial pull handles both sides") {
    auto b = fixture();
    b.objects.at("C1").at.x = -3000000;
    b.objects.at("P1").note = "retain this";

    for (std::string id : {"stitch/GND", "return/VDD", "pin-check/VDD", "widen/VDD", "pull/VDD"}) {
        auto before = b;
        Selection s{
            id.starts_with("pin") ? Editor::Schematic : Editor::Pcb, SelectionKind::Pin, "P1", {5000000, 0}};
        CommandBar bar(b, s, cpu);
        REQUIRE(bar.key(Key::Open));
        REQUIRE(bar.key(Key::HoverPreview, id));
        auto delta = *bar.preview()->action.edit;
        REQUIRE(bar.key(Key::EnterApply));
        CHECK(b.objects.at(delta.id) == delta.after);
        if (id.starts_with("pin")) CHECK(b.objects.at("P1").note.starts_with("retain this\nReview ERC"));
        if (id.starts_with("pull")) CHECK(delta.after.at.x == -1000000);
        REQUIRE(bar.undo_last());
        CHECK(b == before);
    }
}

TEST_CASE("Radial chips stay inside both viewport scales without overlap") {
    CHECK(light.accessible());
    CHECK(dark.accessible());
    CHECK_FALSE((Theme{0xffffff, 0xffffff, 0}.accessible()));
    CHECK_FALSE((Theme{0, 0xffffff, 0xffffff}.accessible()));
    CHECK_FALSE(radial(0, 0, 1, 1, 100));
    CHECK_FALSE(radial(0, 0, 800, 600, 125));
    for (int dpi : {100, 200})
        for (int x : {-10, 400, 900})
            for (int y : {-10, 240, 600}) {
                auto r = radial(x, y, 800, 480, dpi);
                REQUIRE(r);
                CHECK(r == radial(x, y, 800, 480, dpi));
                for (const auto& a : *r) {
                    CHECK(a.x >= 0);
                    CHECK(a.y >= 0);
                    CHECK(a.x + a.width <= 800);
                    CHECK(a.y + a.height <= 480);
                    for (const auto& b : *r)
                        if (&a != &b)
                            CHECK((a.x + a.width <= b.x || b.x + b.width <= a.x || a.y + a.height <= b.y ||
                                   b.y + b.height <= a.y));
                }
            }
}

const std::string board_hash = input_sha256("board");
const std::string output = R"({"nets":["VDD"]})";
const std::string uuid = "12345678-0000-4000-8000-000000000001";

TEST_CASE("Every proof pill needs the current local witness, including isolation and sandbox") {
    ProofStrip strip;
    strip.answer = "Local answer";
    Inventory local;
    CHECK(strip.details(board_hash, local).empty());
    for (const auto& p : strip.pills(board_hash, local))
        CHECK(p.badge == Badge::Amber);
    std::map<Check, Jump> jumps{{Check::Netlist, {"run/nets.json", Json{"/nets/0"}}},
                                {Check::KiCadDrc, {"run/drc.json", Location{uuid, {12000, -25000}}}},
                                {Check::Ngspice, {"sim.raw", Waveform{"V(VDD)"}}},
                                {Check::DatasheetPage, {"sheet.pdf", Crop{4, 10, 20, 30, 40}}},
                                {Check::ZeroNetwork, {"runtime.json", Json{"/network"}}},
                                {Check::Sandbox, {"sandbox.json", Json{"/sandbox"}}},
                                {Check::ConstraintCheck, {"rules.json", Json{"/rule~1width~0"}}}};
    for (const auto& [type, j] : jumps) {
        auto name = "local-tool-" + std::to_string(static_cast<int>(type));
        auto& ref = strip.evidence[type];
        ref = {name, input_sha256(output), board_hash, j, Status::Passed};
        CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
        auto& w = local[j.artifact];
        w = {type, name, board_hash, output, Status::Passed, j.target};
        auto p = strip.resolve(type, board_hash, local);
        REQUIRE(p.badge == Badge::Green);
        REQUIRE(p.jump);
        CHECK(p.jump->artifact == j.artifact);
        CHECK(p.jump->target.index() == j.target.index());
        w.status = Status::Failed;
        CHECK(strip.resolve(type, board_hash, local).badge == Badge::Red);
        w.status = Status::Unrun;
        CHECK(strip.resolve(type, board_hash, local).badge == Badge::Amber);
        w.status = Status::Passed;
        ref.status = Status::Unrun;
        CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
        ref.status = Status::Passed;
        auto stale = strip.resolve(type, input_sha256("next"), local);
        CHECK(stale.stale);
        CHECK_FALSE(stale.jump);
        CHECK(stale.badge == Badge::Amber);
    }
    auto line = strip.one_line(board_hash, local);
    CHECK(line.find('\n') == std::string::npos);
    CHECK(line.find("unverified") == std::string::npos);
    strip.expanded = true;
    CHECK(strip.details(board_hash, local).size() == 7);
    CHECK(strip.one_line("drift", local).find("stale") != std::string::npos);
    local["sim.raw"].status = Status::Failed;
    CHECK(strip.one_line(board_hash, local).find("failed") != std::string::npos);
    local.clear();
    CHECK(strip.one_line(board_hash, local).find("unverified") != std::string::npos);
}

TEST_CASE("Evidence resolver rejects unsafe or malformed jumps even if present in inventory") {
    ProofStrip strip;
    Inventory local;
    auto resolve = [&](Check type, Jump jump) {
        local[jump.artifact] = {type, "tool", board_hash, output, Status::Passed, jump.target};
        strip.evidence[type] = {"tool", input_sha256(output), board_hash, jump, Status::Passed};
        return strip.resolve(type, board_hash, local);
    };
    for (auto path : {"http://remote", "https://remote", "../file", "a/../b", "/root", "a\\file",
                      "file:unsafe", "%2e%2e/secret", "//server/x", "", "a//b"})
        CHECK_FALSE(resolve(Check::Netlist, {path, Json{"/nets"}}).jump);
    for (auto pointer : {"a", "/../x", "/bad~2", "/bad~", "/http://remote", "/a\nb"})
        CHECK_FALSE(resolve(Check::Netlist, {"ok", Json{pointer}}).jump);
    CHECK_FALSE(resolve(Check::Ngspice, {"ok", Json{"/nets"}}).jump);
    CHECK_FALSE(resolve(Check::Ngspice, {"ok", Waveform{"http://remote"}}).jump);
    CHECK_FALSE(resolve(Check::DatasheetPage, {"ok", Crop{0, 0, 0, 5, 5}}).jump);
    CHECK_FALSE(resolve(Check::DatasheetPage, {"ok", Crop{1, 0, 5, 5, 5}}).jump);
    CHECK_FALSE(resolve(Check::KiCadDrc, {"ok", Location{"abc", {}}}).jump);
    CHECK_FALSE(resolve(Check::KiCadDrc, {"ok", Location{std::string(36, '0'), {}}}).jump);
    CHECK_FALSE(resolve(Check::Sandbox, {"ok", Location{uuid, {}}}).jump);
    auto type = Check::Netlist;
    REQUIRE(resolve(type, {"ok", Json{"/nets"}}).jump);
    auto& ref = strip.evidence[type];
    auto& witness = local["ok"];
    for (auto bad : {std::string{}, std::string(64, 'z'), input_sha256("wrong")}) {
        ref.output_sha256 = bad;
        CHECK(strip.resolve(type, board_hash, local).badge == Badge::Amber);
    }
    ref.output_sha256 = input_sha256(output);
    ref.tool = " ";
    CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
    ref.tool = "tool";
    witness.tool = "other";
    CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
    witness.tool = ref.tool;
    ref.jump.target = Json{"/nets/999"};
    CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
    ref.jump.target = witness.target;
    witness.bytes = {};
    CHECK_FALSE(strip.resolve(type, board_hash, local).jump);
    witness.bytes = output;
    witness.board_sha256 = input_sha256("previous");
    CHECK(strip.resolve(type, board_hash, local).stale);
}

struct Temp {
    fs::path dir = fs::temp_directory_path() /
                   ("hr-cr-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path path = dir / "test.hrvault";
    Temp() { REQUIRE(fs::create_directory(dir)); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void sql(const char* query) const {
        sqlite3* db = nullptr;
        REQUIRE(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK);
        auto rc = sqlite3_exec(db, query, nullptr, nullptr, nullptr);
        REQUIRE(sqlite3_close(db) == SQLITE_OK);
        REQUIRE(rc == SQLITE_OK);
    }
};
const Scope scope{"radio", board_hash, 42};

TEST_CASE("Pins outrank generic advice by revision after reopen and raw removal compacts each time") {
    Temp t;
    const std::string single = "private-one-c147", excluded = "excluded-two-99c0", wiped = "wipe-three-dee2";
    Correction a{scope, "layout", single, "approved", 100};
    Correction b{scope, "power", "keep", excluded, 101};
    Correction c{scope, "layout", wiped, "reviewed", 101};
    std::string first, x, y;
    {
        Vault db(t.path);
        first = db.pin_verified(a);
        CHECK(db.pin_verified(a) == first);
        x = db.pin_verified(b);
        y = db.pin_verified(c);
        db.pin_verified({{"other", board_hash, 42}, "power", "other project", excluded, 101});
        CHECK_FALSE(verify_zero_residual_markers(t.path, {single}));
        CHECK_FALSE(verify_zero_residual_markers(t.path, {excluded}));
        CHECK_FALSE(verify_zero_residual_markers(t.path, {wiped}));
    }
    {
        Vault db(t.path);
        auto items = db.retrieve_pinned_for_prompt(scope, {{"layout", "generic"}});
        REQUIRE(items.size() == 4);
        CHECK(items[0].integrity_sha256 == std::min(x, y));
        CHECK(items[1].integrity_sha256 == std::max(x, y));
        CHECK(items[2].integrity_sha256 == first);
        CHECK(items[2].pin->rationale == a.rationale);
        CHECK(items[2].pin->payload == single);
        CHECK_FALSE(items.back().pin);
        CHECK(items.back().payload == "generic");
        CHECK(db.retrieve_pinned_for_prompt({"radio", board_hash, 43}).empty());
        CHECK(db.retrieve_pinned_for_prompt({"radio", input_sha256("other"), 42}).empty());
        CHECK(db.retrieve_pinned_for_prompt({"absent", board_hash, 42}).empty());
        REQUIRE(db.erase(first) == 1);
        CHECK(verify_zero_residual_markers(t.path, {single}));
        CHECK(db.erase(first) == 0);
        REQUIRE(db.purge_excluded("radio", "excluded-*") == 1);
        CHECK_FALSE(verify_zero_residual_markers(t.path, {excluded}));
        REQUIRE(db.purge_excluded("other", "*two*") == 1);
        CHECK(verify_zero_residual_markers(t.path, {single, excluded}));
        CHECK_FALSE(verify_zero_residual_markers(t.path, {wiped}));
        REQUIRE(db.wipe() == 1);
        CHECK(verify_zero_residual_markers(t.path, {single, excluded, wiped}));
    }
    Vault reopened(t.path);
    CHECK(reopened.retrieve_pinned_for_prompt(scope).empty());
}

TEST_CASE("Failed deletes roll back and corrupted pins cannot become advice") {
    Temp t;
    REQUIRE_THROWS_AS(Vault(":memory:"), std::invalid_argument);
    REQUIRE_THROWS_AS(Vault(t.dir), std::runtime_error);
    Vault db(t.path);
    CHECK_THROWS_AS(db.erase(""), std::invalid_argument);
    CHECK_THROWS_AS(db.purge_excluded("radio", ""), std::invalid_argument);
    CHECK_THROWS_AS(db.pin_verified({scope, "subject", "", "reason", 2}), std::invalid_argument);
    auto id = db.pin_verified({scope, "VDD", "approved", "reason", 1});
    t.sql("CREATE TRIGGER reject BEFORE DELETE ON hr_pins BEGIN SELECT RAISE(ABORT,'locked'); END;");
    CHECK_THROWS_AS(db.erase(id), std::runtime_error);
    REQUIRE(db.retrieve_pinned_for_prompt(scope).size() == 1);
    t.sql("DROP TRIGGER reject; UPDATE hr_pins SET payload='tampered';");
    CHECK_THROWS_AS(db.retrieve_pinned_for_prompt(scope), std::runtime_error);
    std::ofstream(t.path.string() + "-shm") << "orphan";
    CHECK(db.wipe() == 1);
    CHECK(verify_zero_residual_markers(t.path, {"orphan", "approved", "tampered"}));
    auto conflict = t.path.string() + "-shm";
    fs::create_directory(conflict);
    CHECK_THROWS_AS(db.wipe(), std::runtime_error);
    CHECK(fs::is_directory(conflict));
    fs::remove(conflict);
    CHECK(db.wipe() == 0);
}

TEST_CASE("Negative control detects deleted bytes in free pages, sidecars and split markers") {
    Temp t;
    const std::string marker = "freepage-private-sentinel-84841";
    CHECK_FALSE(verify_zero_residual_markers(t.path, {marker}));
    t.sql("PRAGMA secure_delete=OFF; PRAGMA auto_vacuum=NONE; VACUUM;"
          "CREATE TABLE residue(bytes TEXT);"
          "INSERT INTO residue VALUES(zeroblob(20000) || 'freepage-private-sentinel-84841');"
          "DELETE FROM residue;");
    CHECK_FALSE(verify_zero_residual_markers(t.path, {marker}));
    t.sql("PRAGMA secure_delete=ON; VACUUM;");
    CHECK(verify_zero_residual_markers(t.path, {marker}));
    CHECK_FALSE(verify_zero_residual_markers(t.path, {""}));
    for (auto suffix : {"-wal", "-shm", "-journal"}) {
        fs::path file = t.path;
        file += suffix;
        std::ofstream(file) << "sidecar";
        CHECK_FALSE(verify_zero_residual_markers(t.path, {marker}));
        fs::remove(file);
    }
    std::ofstream(t.path, std::ios::binary) << std::string(65530, 'x') << marker;
    CHECK_FALSE(verify_zero_residual_markers(t.path, {marker}));
}
} // namespace
