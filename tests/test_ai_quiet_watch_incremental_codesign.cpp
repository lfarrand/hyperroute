// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_ambient_coach.hpp"
#include "kr/ai_prompt_refiner.hpp"
#include "kr/ai_watch_review_pack.hpp"
#include "kr/input_sha256.hpp"
#include "kr/gui_ai_quiet_canvas.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr;
using namespace kr::ai_refiner;
constexpr Box board{-10000, -10000, 10000, 10000};

TEST_CASE("Watch cancels obsolete passes and coalesces a drag into one stable pass", "[816]") {
    AiWatchController watch;
    REQUIRE(watch.edit(1, 0, board));
    auto old = watch.begin_pass(250);
    REQUIRE(old);
    REQUIRE(watch.set_dragging(true, 251));
    CHECK(old->cancelled());
    CHECK_FALSE(watch.publish(std::move(*old)));
    CHECK_FALSE(watch.set_dragging(false, 249));
    for (unsigned i = 2; i <= 80; ++i) {
        REQUIRE(watch.edit(i, 250 + i, {0, 0, 200.0 * i, 5}));
        CHECK_FALSE(watch.begin_pass(250 + i));
    }
    CHECK_FALSE(watch.begin_pass(4000));
    REQUIRE(watch.set_dragging(false, 4000));
    CHECK_FALSE(watch.begin_pass(4249));
    auto pass = watch.begin_pass(4250);
    REQUIRE(pass);
    CHECK(pass->revision() == 80);
    CHECK(pass->dirty().x0 == board.x0);
    CHECK(pass->dirty().x1 == 16000);
    pass->return_path("SW", {-100, 0}, {100, 0}, {-50, -50, 50, 50}, true);
    REQUIRE(watch.publish(std::move(*pass)));
    CHECK_FALSE(watch.begin_pass(4500));
    REQUIRE(watch.inline_pills(4500).size() == 1);
    CHECK(watch.set_dragging(true, 4600));
    CHECK(watch.inline_pills(4600).empty());
    REQUIRE(watch.edit(81, 4601, board));
    CHECK(watch.set_dragging(false, 4602));
    CHECK(watch.inline_pills(4602).empty());
}

TEST_CASE("Watch caps the strongest distinct actionable hazards independent of submission order", "[816]") {
    WatchPreferences prefs;
    prefs.min_confidence = 0;
    auto run = [&](bool reverse) {
        AiWatchController watch(prefs);
        REQUIRE(watch.edit(1, 0, board));
        auto pass = watch.begin_pass(250);
        REQUIRE(pass);
        WatchAdvisory a{};
        a.rule = "decoupling";
        a.object = "C0";
        a.net = "VDD";
        a.note = "Shorten loop";
        a.evidence = WatchEvidence::SolverVerified;
        a.confidence = 1;
        a.layer = "Top";
        for (int i = 0; i < 64; ++i) {
            const int id = reverse ? 63 - i : i;
            a.object = "C" + std::to_string(id);
            a.confidence = 0.90 + id / 1000.0;
            pass->submit(board, a);
            a.location.x += 100;
            pass->submit(board, a);
        }
        a.object = "C63";
        a.confidence = 0.99;
        a.note = "Shorten the loop now";
        pass->submit(board, a);
        a.layer = "Bottom";
        a.confidence = 0.98;
        pass->submit(board, a);
        a.confidence = 1;
        a.object = "C99";
        a.note.clear();
        pass->submit(board, a);
        a.note = "Weak signal";
        a.confidence = 0.89;
        a.rule = "other";
        pass->submit(board, a);
        REQUIRE(watch.publish(std::move(*pass)));
        auto pills = watch.inline_pills(250);
        REQUIRE(pills.size() == 3);
        CHECK(pills[0].confidence == 0.99);
        CHECK(pills[1].layer == "Bottom");
        CHECK(pills[2].object == "C62");
        watch.dismiss(pills[0]);
        auto next = watch.inline_pills(251);
        REQUIRE(next.size() == 3);
        CHECK(next[0].layer == "Bottom");
        CHECK(next[2].object == "C61");
        watch.mute("decoupling");
        CHECK(watch.inline_pills(252).empty());
        return std::vector{pills[0].fingerprint(), pills[1].fingerprint(), pills[2].fingerprint()};
    };
    CHECK(run(true) == run(false));
}

TEST_CASE("Dismissal survives revisions and restart, and expires on material geometry changes", "[816]") {
    auto publish = [](AiWatchController& watch, unsigned rev, double distance) {
        REQUIRE(watch.edit(rev, rev * 1000, board));
        auto pass = watch.begin_pass(rev * 1000 + 250);
        REQUIRE(pass);
        pass->decoupling("C2", "U1.VDD", {distance, 0}, {});
        pass->clearance("U3", {}, 0.4, 0.21, 0.2);
        pass->thermal("Q1", "U4", {}, {200, 0});
        REQUIRE(watch.publish(std::move(*pass)));
        return watch.inline_pills(rev * 1000 + 250);
    };
    AiWatchController first({}, {}, "A");
    const auto original = publish(first, 1, 3000);
    REQUIRE(original.size() == 3);
    REQUIRE(original[0].rule == "decoupling");
    first.dismiss(original[0]);
    first.snooze(original[1], 4);
    first.snooze(original[2], {}, true);
    CHECK(publish(first, 2, 3001).empty());
    AiWatchController next({}, first.pill_memory(), "B");
    auto after_restart = publish(next, 3, 3000);
    REQUIRE(after_restart.size() == 1);
    CHECK(after_restart.front().rule == original[2].rule);
    next.snooze(after_restart.front());
    auto expired = publish(next, 4, 3000);
    REQUIRE(expired.size() == 1);
    CHECK(expired.front().rule == original[1].rule);
    next.clear_silence(original[2].fingerprint());
    CHECK(next.inline_pills(4400).size() == 2);
    auto worse = publish(next, 5, 6000);
    REQUIRE(worse.size() == 3);
    CHECK(worse.front().improvement_ratio == 3);
    CHECK(next.pill_memory().empty());
    CHECK_THROWS_AS(AiWatchController{}.snooze(original[0], {}, true), std::invalid_argument);
}

TEST_CASE("Verified coach findings share the board pill budget and geometry identity", "[816]") {
    using namespace kr::ai_coach;
    AiWatchController watch;
    View view{std::string(64, 'a'), "Top", {0, 0, 10, 10}};
    Finding f{{view.board_sha256, "VCC", "U1", "Top", "pad", {1, 1, 2, 2}}, "ERC", "rating",
              Kind::unverified_datasheet, Severity::error, {}, {}, {}};
    auto publish = [&](unsigned rev, const std::vector<Finding>& findings) {
        REQUIRE(watch.edit(rev, rev * 1000, board));
        auto pass = watch.begin_pass(rev * 1000 + 250);
        REQUIRE(pass);
        submit_watch_findings(*pass, {}, findings);
        submit_watch_findings(*pass, view, findings);
        REQUIRE(watch.publish(std::move(*pass)));
        return watch.inline_pills(rev * 1000 + 250);
    };
    auto duplicate = f;
    duplicate.rule = "other-rule";
    auto pills = publish(1, {f, duplicate});
    REQUIRE(pills.size() == 1);
    CHECK(pills[0].rule == "unindexed-datasheet");
    watch.dismiss(pills[0]);
    view.board_sha256.assign(64, 'b');
    f.target.board_sha256 = view.board_sha256;
    CHECK(publish(2, {f, duplicate}).empty());
    f.target.geometry_fingerprint = "new-pad";
    CHECK(publish(3, {f}).size() == 1);
    std::vector<Finding> batch;
    for (auto kind : {Kind::clearance, Kind::split_plane_crossing, Kind::thermal_hotspot, Kind::narrow_trace,
                      Kind::missing_decoupling, Kind::missing_return_via, Kind::other}) {
        f.kind = kind;
        batch.push_back(f);
    }
    REQUIRE(publish(4, batch).size() == 3);
    CHECK(watch.report(4250).advisories.size() == 6);
    f.kind = Kind::unverified_datasheet;
    f.target.ref.clear();
    CHECK(publish(5, {f}).empty());
}

TEST_CASE("One passive overlay handles edit bursts and rejects stale clicks", "[816][watch]") {
    using namespace kr::gui_ai;
    using namespace kr::ai_coach;
    QuietCanvas canvas;
    auto snapshot = std::make_shared<ai_copilot::BoardSnapshot>();
    for (int i = 0; i < 24; ++i)
        snapshot->findings["gap" + std::to_string(i)].focus = ai_copilot::Point{double(i), double(i)};
    CanvasIndex index{snapshot, {}, {}, {}};
    CHECK(canvas.hazard_badges(index).size() == 3);
    CHECK(canvas.watch_pills(0).empty());
    CHECK_THROWS_AS(canvas.start_watch(""), std::invalid_argument);
    auto& watch = canvas.start_watch("A");
    REQUIRE(canvas.key("Ctrl+K"));
    auto tick = [&](unsigned revision, std::size_t cap, const std::string& geometry) {
        const unsigned start = revision * 1000;
        for (unsigned i = 0; i < 25; ++i) {
            REQUIRE(watch.edit(start + i, start + i, board));
            CHECK_FALSE(watch.begin_pass(start + i));
            CHECK(canvas.watch_pills(start + i).empty());
        }
        CHECK_FALSE(watch.begin_pass(start + 273));
        auto pass = watch.begin_pass(start + 274);
        REQUIRE(pass);
        View view{std::string(64, 'a'), "Top", {0, 0, 10, 10}, cap};
        std::vector<Finding> batch;
        for (int i = 0; i < 24; ++i) {
            const auto severity = i == 23 ? Severity::error : i == 22 ? Severity::warning : Severity::advisory;
            batch.push_back({{view.board_sha256, "VIN", "U" + std::to_string(i), "Top", geometry,
                              {1, 1, 2, 2}}, "ERC", "ratings", Kind::unverified_datasheet, severity, {}, {}, {}});
        }
        submit_watch_findings(*pass, view, batch);
        std::reverse(batch.begin(), batch.end());
        submit_watch_findings(*pass, view, batch);
        REQUIRE(watch.publish(std::move(*pass)));
        CHECK_FALSE(watch.begin_pass(start + 500));
        CHECK(canvas.hazard_badges(index).empty());
        CHECK(canvas.command_bar());
        CHECK_FALSE(canvas.drawer());
        CHECK_FALSE(canvas.popover());
        CHECK_FALSE(canvas.request(CanvasSurface::Modal));
        auto pills = canvas.watch_pills(start + 500);
        CHECK(pills.size() <= 3);
        return pills;
    };
    const auto first = tick(1, 100, "a");
    REQUIRE(first.size() == 3);
    CHECK(first[0].object == "U23");
    CHECK(first[1].object == "U22");
    CHECK(canvas.click_pill(first[0], PillAction::Dismiss, 1500));
    CHECK(canvas.click_pill(first[1], PillAction::Snooze, 1500));
    CHECK_FALSE(canvas.click_pill(first[1], PillAction::Snooze, 1500));
    for (unsigned i = 2; i < 6; ++i) {
        const auto pills = tick(i, 1, "a");
        REQUIRE(pills.size() == 1);
        CHECK(pills[0].object == first[2].object);
    }
    CHECK(tick(6, 0, "a").empty());
    REQUIRE(tick(7, 2, "b").size() == 2);
    CHECK_FALSE(canvas.click_pill(first[0], PillAction::Dismiss, 7500));
    CHECK(watch.pill_memory().empty());
    CHECK(canvas.command_bar());
}

CoDesignState design() {
    CoDesignState state;
    state.components = {{"U1", "Buck-A"}, {"U2", "Custom"}};
    state.nets = {{"VCC", "U1.OUT"}, {"CLK~/1", "U2.3"}};
    state.bom_parts = state.components;
    state.spice_models = {{"U1", "Buck-A"}};
    state.connector_edges = {{"J1", "right"}};
    state.clearance_mm = {{"CLK~/1", 0.3}, {"VCC", 0.25}};
    state.enclosure_parameters = {{"height_mm", 18}, {"wall_mm", 1.75}};
    state.max_cost_cents = 500;
    state.manually_edited = {"/components/U2", "/nets/CLK~0~11", "/enclosure_code_mode/parameters/wall_mm"};
    return state;
}

VerificationProof clean(const CoDesignState& state, RevisionId revision, const std::string& digest) {
    CHECK(input_sha256(state.to_json()) == digest);
    return {revision, digest, 0, 0, true, false};
}

detail::JsonValue parse(const std::string& json) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    return root;
}

// Independently follow the serialized JSON Pointers in the five-artifact
// fixture. An operation must address a real leaf on both sides of the turn.
void check_leaf(const detail::JsonValue& root, std::string_view path, const detail::JsonValue& expected) {
    const auto* leaf = &root;
    while (!path.empty()) {
        REQUIRE(path.front() == '/');
        path.remove_prefix(1);
        const auto end = std::min(path.size(), path.find('/'));
        leaf = &leaf->obj_val.at(std::string(path.substr(0, end)));
        path.remove_prefix(end);
    }
    CHECK(leaf->kind == expected.kind);
    CHECK(leaf->str_val == expected.str_val);
    CHECK(leaf->num_val == expected.num_val);
}

TEST_CASE("Five-artifact turns are minimal, canonical, replayable and byte reversible", "[816]") {
    CoDesignEngine engine(design()), parallel(design());
    std::vector<std::string> snapshots;
    std::vector<CoDesignTurn> turns;
    for (auto prompt : {"Move the connector J1 to the left edge", "Shrink Code-Mode 3D enclosure height to 12 mm",
                        "Swap buck regulator U1 to Buck-B", "Tighten clearance for VCC to 0.35mm",
                        "Tighten BOM budget to 420 cents"}) {
        snapshots.push_back(engine.current().to_json());
        const auto turn = engine.preview(prompt);
        CHECK(turn.conflicts.empty());
        CHECK(turn.to_json() == parallel.preview(prompt).to_json());
        const auto json = parse(turn.to_json());
        CHECK(json.obj_val.at("operations").arr_val.size() == (turns.size() == 2 ? 3 : 1));
        REQUIRE(engine.apply(turn, clean) == TurnResult::Applied);
        const auto before = parse(snapshots.back());
        const auto after = parse(engine.current().to_json());
        for (const auto& op : json.obj_val.at("operations").arr_val) {
            CHECK(op.obj_val.at("op").str_val == "replace");
            const auto& path = op.obj_val.at("path").str_val;
            check_leaf(before, path, op.obj_val.at("before"));
            check_leaf(after, path, op.obj_val.at("value"));
        }
        CHECK(engine.apply(turn, {}) == TurnResult::NoChange);
        REQUIRE(parallel.apply(turn, clean) == TurnResult::Applied);
        CHECK(parallel.current().to_json() == engine.current().to_json());
        turns.push_back(turn);
    }
    const auto& state = engine.current();
    CHECK(state.connector_edges.at("J1") == "left");
    CHECK(state.enclosure_parameters.at("height_mm") == 12);
    CHECK(state.components.at("U1") == "Buck-B");
    CHECK(state.bom_parts.at("U1") == "Buck-B");
    CHECK(state.spice_models.at("U1") == "Buck-B");
    CHECK(state.max_cost_cents == 420);
    CHECK(state.clearance_mm.at("VCC") == 0.35);
    CHECK(state.nets == design().nets);
    CHECK(state.components.at("U2") == "Custom");
    CHECK(state.clearance_mm.at("CLK~/1") == 0.3);
    CHECK(state.enclosure_parameters.at("wall_mm") == 1.75);
    CHECK(state.manually_edited == design().manually_edited);
    CHECK(parse(state.to_json()).obj_val.at("schematic").obj_val.at("nets").obj_val.size() == 2);
    CHECK(turns[2].operations[0].path == "/bom/parts/U1");
    CHECK(turns[2].operations[1].path == "/ngspice_checks/models/U1");
    CHECK(turns[2].operations[2].path == "/schematic/components/U1");
    for (const auto& turn : turns) CHECK(engine.apply(turn, {}) == TurnResult::NoChange);
    while (!snapshots.empty()) {
        REQUIRE(engine.undo());
        CHECK(engine.current().to_json() == snapshots.back());
        snapshots.pop_back();
    }
    CHECK_FALSE(engine.undo());
    REQUIRE(engine.apply(turns.front(), clean) == TurnResult::Applied);
    CHECK(engine.apply(engine.preview("move connector to left edge"), {}) == TurnResult::NoChange);
    REQUIRE(engine.apply(engine.preview("move J1 to right edge"), clean) == TurnResult::Applied);
    CHECK(engine.apply(turns.front(), {}) == TurnResult::NoChange);
    CHECK(engine.apply(engine.preview("move connector to left edge"), clean) == TurnResult::Applied);
}

TEST_CASE("Explicit confirmation is bound to the complete protected diff", "[816]") {
    auto state = design();
    state.user_locked = {"/bom/parts", "/enclosure_code_mode/parameters/height_mm", "/components/J1"};
    state.manually_edited.insert("/schematic/components/U1");
    CoDesignEngine engine(state);
    const auto turn = engine.preview("swap buck to NewPart");
    const auto report = parse(turn.to_json());
    REQUIRE(report.obj_val.at("conflicts").arr_val.size() == 3);
    const auto& first = report.obj_val.at("operations").arr_val.front().obj_val;
    CHECK(first.at("op").str_val == "replace");
    CHECK(first.at("before").str_val == "Buck-A");
    CHECK(first.at("value").str_val == "NewPart");
    CHECK(engine.apply(turn, {}) == TurnResult::ManualConflict);
    CHECK(engine.apply(turn, clean, {true, "stale"}) == TurnResult::ManualConflict);
    CHECK(engine.apply(turn, clean, {false, turn.diff_digest()}) == TurnResult::ManualConflict);
    auto forged = turn;
    forged.conflicts.clear();
    CHECK(engine.apply(forged, clean) == TurnResult::StaleDiff);
    auto net = engine.preview("set clearance for CLK~/1 to 0.2 mm");
    CHECK(net.conflicts == std::vector<std::string>{"/pcb_constraints/clearance_mm/CLK~0~11"});
    CHECK(engine.apply(net, clean) == TurnResult::ManualConflict);
    CHECK(engine.apply(engine.preview("move J1 to top edge"), clean) == TurnResult::ManualConflict);
    CHECK(engine.apply(engine.preview("set enclosure height to 14mm"), clean) == TurnResult::ManualConflict);
    CHECK(engine.current().to_json() == state.to_json());
    REQUIRE(engine.apply(turn, clean, {true, turn.diff_digest()}) == TurnResult::ManualConflict);
    state.user_locked.clear();
    CoDesignEngine unlocked(state);
    const auto manual = unlocked.preview("swap regulator U1 to NewPart");
    REQUIRE(unlocked.apply(manual, clean, {true, manual.diff_digest()}) == TurnResult::Applied);
    CHECK(unlocked.current().manually_edited == state.manually_edited);
    CHECK(unlocked.apply(net, clean, {true, net.diff_digest()}) == TurnResult::StaleDiff);
    CHECK(unlocked.undo());
    CHECK(unlocked.current().to_json() == state.to_json());
    state.user_locked = {"/components/U1"};
    CHECK(CoDesignEngine(state).preview("swap buck to NewPart").conflicts.size() == 3);
}

TEST_CASE("Manual edits between turns survive stale previews, confirmed replacements and undo", "[816]") {
    CoDesignEngine engine(design());
    REQUIRE(engine.apply(engine.preview("move J1 to left edge"), clean) == TurnResult::Applied);
    const auto stale = engine.preview("shrink enclosure height to 10mm");
    engine.record_manual("/enclosure_code_mode/parameters/height_mm", 15.0);
    engine.record_manual("/schematic/nets/CLK~0~11", std::string("U2.9"));
    engine.record_manual("/bom/max_cost_cents", 450);
    CHECK(engine.apply(stale, clean) == TurnResult::StaleDiff);
    const auto manual = engine.current().to_json();
    CHECK_THROWS_AS(engine.record_manual("/pcb_constraints/clearance_mm/VCC", 3), std::invalid_argument);
    CHECK_THROWS_AS(engine.record_manual("/bom/parts/missing", std::string("X")), std::invalid_argument);
    const auto turn = engine.preview(stale.prompt);
    CHECK(engine.apply(turn, clean) == TurnResult::ManualConflict);
    REQUIRE(engine.apply(turn, clean, {true, turn.diff_digest()}) == TurnResult::Applied);
    REQUIRE(engine.undo());
    CHECK(engine.current().to_json() == manual);
    REQUIRE(engine.undo());
    CHECK(engine.current().connector_edges.at("J1") == "right");
    CHECK(engine.current().enclosure_parameters.at("height_mm") == 15);
    CHECK(engine.current().nets.at("CLK~/1") == "U2.9");
    CHECK(engine.current().max_cost_cents == 450);
    CHECK(engine.apply(engine.preview("tighten BOM budget to 401 cents"), clean) == TurnResult::ManualConflict);
    REQUIRE(engine.apply(engine.preview("swap buck to NewPart"), clean) == TurnResult::Applied);
    engine.record_manual("/bom/parts/U1", std::string("Selected"));
    REQUIRE(engine.undo());
    CHECK(engine.current().bom_parts.at("U1") == "Selected");
    CHECK(engine.current().components.at("U1") == "Buck-A");
    CHECK(engine.current().spice_models.at("U1") == "Buck-A");
}

TEST_CASE("Missing, failing, stale and nested verification cannot publish any partial turn", "[816]") {
    CoDesignEngine engine(design());
    const auto turn = engine.preview("swap buck U1 to NewPart");
    CHECK(engine.apply(turn, {}) == TurnResult::VerificationFailed);
    for (int fault = 0; fault < 5; ++fault) {
        auto check = [&](const auto& state, RevisionId id, const auto& digest) {
            auto proof = clean(state, id, digest);
            if (fault == 0) ++proof.erc_errors;
            if (fault == 1) ++proof.drc_errors;
            if (fault == 2) proof.spice_passed = false;
            if (fault == 3) ++proof.revision;
            if (fault == 4) proof.state_digest.clear();
            return proof;
        };
        CHECK(engine.apply(turn, check) == TurnResult::VerificationFailed);
    }
    auto nested = [&](const auto& state, RevisionId id, const auto& digest) {
        engine.undo();
        return clean(state, id, digest);
    };
    CHECK_THROWS_AS(engine.apply(turn, nested), std::invalid_argument);
    CHECK(engine.current().to_json() == design().to_json());
    CHECK_FALSE(engine.undo());
    CHECK(engine.apply(turn, clean) == TurnResult::Applied);
}

TEST_CASE("Ambiguous IDs, invalid paths, missing dependencies and partial prompts fail closed", "[816]") {
    auto state = design();
    state.connector_edges["J2"] = "bottom";
    state.bom_parts.erase("U1");
    CoDesignEngine engine(state);
    for (auto prompt : {"move connector to bottom edge", "move J1 to far edge", "swap buck U1 to NewPart",
                        "shrink enclosure height to 22mm", "set enclosure height to 0mm",
                        "set clearance for VCC to 3mm and swap buck", "set BOM budget to 2.5 cents",
                        "tighten clearance for VCC to 0.2mm", "tighten BOM budget to 600 cents",
                        "swap buck to ", "move J1 to left edge now", "swap buck U1 to"}) {
        CHECK_THROWS_AS(engine.preview(prompt), std::invalid_argument);
    }
    CHECK(state.to_json() == engine.current().to_json());
    state.user_locked.insert("/components/U~");
    CHECK_THROWS_AS(CoDesignEngine{state}, std::invalid_argument);
    state.user_locked.clear();
    state.enclosure_parameters["wall_mm"] = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(CoDesignEngine{state}, std::invalid_argument);
}
}  // namespace
