// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autofix_studio_bridge.hpp"

#include "assisted_fixture.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::ai_autofix_studio;

kr::detail::JsonValue parse(const std::string& text) {
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(text).parse(root, error));
    REQUIRE(root.obj_val.at("schema_version").int_val == 1);
    return root;
}

namespace fixture = kr::assisted_fixture;
const auto source_pcb = fixture::routed(false);
const auto first_pcb = fixture::replace(source_pcb, "(width 0.21)", "(width 0.24)");
const auto retry_pcb = fixture::replace(source_pcb, "(width 0.21)", "(width 0.23)");
const auto base = kr::input_sha256(source_pcb);
const auto candidate = kr::input_sha256(first_pcb);
const auto other = kr::input_sha256(retry_pcb);
const Finding clearance{"gap-1", Discipline::DRC, Severity::Error, "R2", "DATA", 420, 125,
                        "clearance \"low\"\n\\", 70};
const Finding noise{"noise-1", Discipline::EMC, Severity::Warning, "L2", "SW", 21, 22, "emission", 4};

struct Host {
    Request request;
    std::string live = base, scratch = base;
    int applies = 0, rollbacks = 0, exchanges = 0;
    std::vector<Finding> before{clearance}, after;
    bool si_available = true;
    std::vector<std::pair<std::string, Discipline>> verified;
    Callbacks callbacks;

    Host() {
        request.board_sha256 = base;
        request.target = clearance;
        request.scope = {"R2", "trace", "U1"};
        request.locked_parts = {"U1"};
        request.protected_copper = {"trace"};
        request.max_attempts = 1;
        callbacks.propose = [](const Request& r, const Attempt*) {
            return Patch{r.board_sha256, "move R2", {"R2"}};
        };
        callbacks.apply = [&](const Patch& patch) {
            ++applies;
            scratch = applies == 1 ? candidate : other;
            return Preview{patch.base_sha256, scratch, patch.objects};
        };
        callbacks.verify = [&](const std::string& sha, Discipline discipline) {
            verified.emplace_back(sha, discipline);
            Verification report{sha, {}, discipline != Discipline::SI || si_available};
            for (const auto& f : sha == base ? before : after)
                if (f.discipline == discipline) report.findings.push_back(f);
            return report;
        };
        callbacks.rollback = [&](const std::string& sha) {
            ++rollbacks;
            scratch = sha;
            return scratch;
        };
        callbacks.copper_inputs = [&] {
            auto live_design = fixture::design();
            return CopperInputs{live_design, scratch == candidate ? first_pcb : retry_pcb,
                                fixture::project(), fixture::turn(live_design)};
        };
        callbacks.exchange = [&](const std::string& expected, const std::string& replacement) {
            ++exchanges;
            if (live != expected) return false;
            live = replacement;
            return true;
        };
    }
};

TEST_CASE("A scoped preview verifies every discipline and needs approval before a single undo",
          "[ai_autofix_studio_bridge]") {
    Host h;
    AutoFix fix(h.request, h.callbacks);
    const auto& audit = fix.audit();
    REQUIRE(audit.status == Status::ReadyForHumanApproval);
    REQUIRE(h.live == base);
    REQUIRE(h.scratch == candidate);
    REQUIRE(h.verified.size() == 12);
    for (const auto& sha : {base, candidate})
        for (auto d : h.request.active)
            REQUIRE(std::count(h.verified.begin(), h.verified.end(), std::pair{sha, d}) == 1);
    REQUIRE(audit.attempts.front().resolved);
    REQUIRE(audit.attempts.front().verified);
    REQUIRE(audit.attempts.front().copper);
    REQUIRE(audit.attempts.front().copper->complete);
    CHECK(audit.attempts.front().review_sha256.size() == 64);
    REQUIRE_FALSE(fix.undo());
    REQUIRE(fix.approve_and_commit(h.live));
    REQUIRE(h.live == candidate);
    REQUIRE(audit.status == Status::Committed);
    REQUIRE_FALSE(fix.approve_and_commit(base));
    REQUIRE_FALSE(fix.reject_and_rollback());
    const auto root = parse(to_json(audit));
    const auto& evidence = root.obj_val.at("attempts").arr_val.at(0).obj_val.at("copper").obj_val;
    CHECK(evidence.at("after").obj_val.contains("4:TX_P/TX_N/reflection"));
    CHECK(evidence.at("before").obj_val.contains("4:TX_P/TX_N/skew_ps"));
    REQUIRE(root.obj_val.at("undo").obj_val.at("before_sha256").str_val == base);
    REQUIRE(root.obj_val.at("target").obj_val.at("message").str_val == clearance.message);
    h.live = other;
    REQUIRE_FALSE(fix.undo());
    REQUIRE(h.live == other);
    h.live = candidate;
    REQUIRE(fix.undo());
    REQUIRE(audit.status == Status::Undone);
    REQUIRE(h.live == base);
    REQUIRE_FALSE(fix.undo());
    REQUIRE(h.rollbacks == 0);
}

TEST_CASE("Studio keeps incomplete copper proposals available for review", "[ai_autofix_studio_bridge]") {
    Host h;
    SECTION("All discipline callbacks report success without measurements") {
        h.callbacks.copper_inputs = {};
    }
    SECTION("The host supplies copper inputs but omits a required check") {
        h.request.target.discipline = Discipline::DFM;
        h.before = {h.request.target};
        SECTION("No DRC") { h.request.active.erase(Discipline::DRC); }
        SECTION("No ERC") { h.request.active.erase(Discipline::ERC); }
        SECTION("No SI") { h.request.active.erase(Discipline::SI); }
    }
    AutoFix fix(h.request, h.callbacks);
    REQUIRE(fix.audit().status == Status::ReadyForHumanApproval);
    const auto& attempt = fix.audit().attempts.at(0);
    CHECK_FALSE(attempt.verified);
    CHECK_FALSE(attempt.copper);
    CHECK(attempt.patch.operations == "move R2");
    CHECK(diff_summary(fix.audit()).find("review only") != std::string::npos);
    CHECK(h.scratch == candidate);
    CHECK(h.rollbacks == 0);
    CHECK_FALSE(fix.approve_and_commit(base));
    CHECK(fix.audit().status == Status::VerificationFailed);
    CHECK(h.exchanges == 0);
    CHECK(h.rollbacks == 1);
    CHECK(attempt.rollback_sha256 == base);
    CHECK(h.scratch == base);
    CHECK(h.live == base);
}

TEST_CASE("Studio rejects invalid copper evidence before approval", "[ai_autofix_studio_bridge]") {
    Host h;
    SECTION("The host has no private revision") {
        h.callbacks.copper_inputs = [] { return std::nullopt; };
    }
    SECTION("The host supplies a different candidate") {
        auto inputs = *h.callbacks.copper_inputs();
        inputs.replacement_pcb += " ";
        h.callbacks.copper_inputs = [inputs] { return inputs; };
    }
    SECTION("Only a neighbour moves") {
        const auto moved = fixture::move_clock(source_pcb);
        h.callbacks.apply = [&](const Patch& patch) {
            h.scratch = kr::input_sha256(moved);
            return Preview{base, h.scratch, patch.objects};
        };
        h.callbacks.copper_inputs = [moved] {
            auto board = fixture::design();
            return CopperInputs{board, moved, fixture::project(), fixture::turn(board)};
        };
        AutoFix fix(h.request, h.callbacks);
        const auto& attempt = fix.audit().attempts.at(0);
        REQUIRE(attempt.copper);
        CHECK(attempt.copper->drc_after == 0);
        CHECK(attempt.copper->hs_checks_after > 0);
        CHECK_FALSE(fix.approve_and_commit(base));
        CHECK(h.exchanges == 0);
        CHECK(h.scratch == base);
        return;
    }
    AutoFix fix(h.request, h.callbacks);
    const auto& attempt = fix.audit().attempts.at(0);
    CHECK_FALSE(attempt.verified);
    CHECK(attempt.patch.operations == "move R2");
    CHECK(fix.audit().status == Status::VerificationFailed);
    CHECK_FALSE(fix.approve_and_commit(base));
    CHECK(fix.audit().status == Status::VerificationFailed);
    CHECK(h.exchanges == 0);
    CHECK(h.rollbacks == 1);
    CHECK(h.live == base);
}

TEST_CASE("Studio must reproduce the reviewed measurements at publication", "[ai_autofix_studio_bridge]") {
    Host h;
    auto current = CopperInputs{fixture::design(), first_pcb, fixture::project(), fixture::turn(fixture::design())};
    h.callbacks.copper_inputs = [&] { return current; };
    AutoFix fix(h.request, h.callbacks);
    REQUIRE(fix.audit().attempts.at(0).verified);
    SECTION("The board changes") { current.base.pcb += " "; }
    SECTION("The baseline changes") { h.before.clear(); }
    SECTION("A new finding appears") { h.after.push_back(noise); }
    SECTION("The SI check stops before approval") { h.si_available = false; }
    SECTION("The project changes") { current.project.project_json += " "; }
    SECTION("The model changes but its output stays the same") {
        current.project.models = [make = current.project.models](const auto& board) {
            auto model = make(board);
            model.spice_deck += "\n";
            return model;
        };
    }
    SECTION("The host drops the solver") { current.project.models = {}; }
    SECTION("The host drops a path") { current.project.paths.clear(); }
    SECTION("The model pack changes") { current.turn.runtime.model_pack_sha256 = other; }
    SECTION("The prompt changes") { current.turn.prompt_sha256 = other; }
    SECTION("The attestation expires") { current.turn.runtime.board_sha256 = other; }
    CHECK_FALSE(fix.approve_and_commit(base));
    CHECK(fix.audit().status == Status::VerificationFailed);
    CHECK(h.exchanges == 0);
    CHECK(h.rollbacks == 1);
    CHECK(h.live == base);
}

TEST_CASE("Regression evidence survives rollback and feeds only a fresh retry", "[ai_autofix_studio_bridge]") {
    Host h;
    h.after = {noise};
    bool witness = false;
    SECTION("equal counts never offset a new EMC violation") {}
    SECTION("a clean second attempt starts from the original") {
        h.request.max_attempts = 3;
        h.callbacks.propose = [&](const Request&, const Attempt* previous) {
            if (previous) {
                witness = previous->status == Status::RejectedRegression &&
                          previous->introduced == std::vector{noise} &&
                          previous->rollback_sha256 == base && h.scratch == base;
                h.after.clear();
            }
            return Patch{base, previous ? "move less" : "move", {"R2"}};
        };
    }
    AutoFix fix(h.request, h.callbacks);
    const auto& audit = fix.audit();
    REQUIRE(h.rollbacks == 1);
    REQUIRE(h.live == base);
    REQUIRE(audit.attempts.at(0).status == Status::RejectedRegression);
    REQUIRE(audit.attempts.at(0).introduced == std::vector{noise});
    REQUIRE(audit.attempts.at(0).rollback_sha256 == base);
    const auto attempts = parse(to_json(audit)).obj_val.at("attempts").arr_val;
    REQUIRE(attempts.at(0).obj_val.at("introduced").arr_val.size() == 1);
    if (h.request.max_attempts == 1) {
        REQUIRE(audit.status == Status::RejectedRegression);
        REQUIRE_FALSE(fix.approve_and_commit(base));
        REQUIRE(h.scratch == base);
    } else {
        REQUIRE(witness);
        REQUIRE(audit.attempts.size() == 2);
        REQUIRE(audit.status == Status::ReadyForHumanApproval);
        REQUIRE(fix.approve_and_commit(base));
        REQUIRE(h.live == other);
    }
}

TEST_CASE("A new finding in any channel blocks promotion", "[ai_autofix_studio_bridge]") {
    Host h;
    for (auto discipline : h.request.active) {
        h.after = {noise};
        h.after.front().discipline = discipline;
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::RejectedRegression);
        REQUIRE(fix.audit().attempts.front().introduced == h.after);
        REQUIRE(h.scratch == base);
        REQUIRE_FALSE(fix.approve_and_commit(base));
    }
}

TEST_CASE("Target reduction needs a measured positive delta and no worsening", "[ai_autofix_studio_bridge]") {
    Host h;
    h.after = {clearance};
    SECTION("human rejection of a measured improvement") {
        h.after.front().magnitude = 40;
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().attempts.at(0).target_reduction == 30);
        REQUIRE(diff_summary(fix.audit()).find("reduced by 30") != std::string::npos);
        REQUIRE(parse(to_json(fix.audit())).obj_val.at("status").str_val == "ReadyForHumanApproval");
        REQUIRE(fix.reject_and_rollback());
        REQUIRE(fix.audit().status == Status::RejectedByHuman);
        REQUIRE_FALSE(fix.approve_and_commit(base));
    }
    SECTION("same finding, unmeasured") {
        h.after.front().magnitude = 0;
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::NoImprovement);
    }
    SECTION("unchanged retry bound") {
        h.request.max_attempts = 3;
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::NoImprovement);
        REQUIRE(h.applies == 3);
    }
    SECTION("increased severity on a previously present violation") {
        h.before.push_back(noise);
        h.after = {noise};
        h.after.front().severity = Severity::Critical;
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::RejectedRegression);
        REQUIRE(fix.audit().attempts.at(0).worsened == h.after);
    }
    SECTION("abandoned preview") {
        h.after.clear();
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::ReadyForHumanApproval);
    }
    REQUIRE(h.rollbacks == h.applies);
    REQUIRE(h.scratch == base);
}

TEST_CASE("Board and object guards cover proposed and actual edits", "[ai_autofix_studio_bridge]") {
    Host h;
    SECTION("locked, protected or outside scope") {
        for (const std::string id : {"U1", "trace", "D1"}) {
            h.callbacks.propose = [&](const Request&, const Attempt*) { return Patch{base, "move", {id}}; };
            AutoFix fix(h.request, h.callbacks);
            REQUIRE(fix.audit().status == Status::RejectedScope);
        }
        REQUIRE(h.applies == 0);
    }
    SECTION("undeclared change to locked part") {
        h.callbacks.apply = [](const Patch&) { return Preview{base, candidate, {"R2", "U1"}}; };
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::RejectedScope);
        REQUIRE(h.rollbacks == 1);
    }
    SECTION("proposal stale") {
        h.callbacks.propose = [](const Request&, const Attempt*) { return Patch{other, "move", {"R2"}}; };
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::StaleBoard);
        REQUIRE(h.applies == 0);
    }
    SECTION("candidate bound to wrong base") {
        h.callbacks.apply = [](const Patch&) { return Preview{other, candidate, {"R2"}}; };
        AutoFix fix(h.request, h.callbacks);
        REQUIRE(fix.audit().status == Status::StaleBoard);
        REQUIRE(h.rollbacks == 1);
    }
    SECTION("changed before or during approval") {
        bool race = false;
        SECTION("stale at click") {}
        SECTION("stale at atomic publication") { race = true; }
        AutoFix fix(h.request, h.callbacks);
        h.live = other;
        REQUIRE_FALSE(fix.approve_and_commit(race ? base : h.live));
        REQUIRE(fix.audit().status == Status::StaleBoard);
        REQUIRE(h.live == other);
        REQUIRE(h.rollbacks == 1);
        REQUIRE(h.exchanges == (race ? 1 : 0));
    }
    REQUIRE(h.scratch == base);
}

TEST_CASE("Missing evidence and callback failures fail closed", "[ai_autofix_studio_bridge]") {
    Host h;
    h.request.max_attempts = 3;
    Status expected = Status::InvalidRequest;
    SECTION("wrong digest format") { h.request.board_sha256 = std::string(64, 'x'); }
    SECTION("empty verifier set") { h.request.active.clear(); }
    SECTION("budget out of bounds") { h.request.max_attempts = 4; }
    SECTION("missing callback") { h.callbacks.rollback = {}; }
    SECTION("absent target") {
        h.before.clear();
        expected = Status::VerificationFailed;
    }
    SECTION("ambiguous baseline finding IDs") {
        h.before.push_back(clearance);
        expected = Status::VerificationFailed;
    }
    SECTION("incomplete verification") {
        h.callbacks.verify = [](const auto& sha, Discipline d) {
            Verification report{sha, {}, !(sha == candidate && d == Discipline::SI)};
            if (sha == base && d == Discipline::DRC) report.findings.push_back(clearance);
            return report;
        };
        expected = Status::VerificationFailed;
    }
    SECTION("verifier returned a report for the wrong snapshot") {
        h.callbacks.verify = [](const auto& sha, Discipline d) {
            Verification report{sha == candidate ? other : sha, {}, true};
            if (sha == base && d == Discipline::DRC) report.findings.push_back(clearance);
            return report;
        };
        expected = Status::VerificationFailed;
    }
    SECTION("invalid finding") {
        h.after = {noise};
        h.after[0].magnitude = -1;
        expected = Status::VerificationFailed;
    }
    SECTION("proposal unavailable") {
        h.callbacks.propose = [](const Request&, const Attempt*) { return std::nullopt; };
        expected = Status::NoProposal;
    }
    SECTION("proposer threw") {
        h.callbacks.propose = [](const Request&, const Attempt*) -> Patch { throw std::runtime_error("failed"); };
        expected = Status::CallbackFailed;
    }
    SECTION("apply threw after partial change") {
        h.callbacks.apply = [&](const Patch&) -> Preview {
            h.scratch = candidate;
            throw std::runtime_error("apply");
        };
        expected = Status::CallbackFailed;
    }
    SECTION("rollback failed or restored a different digest") {
        h.after = {noise};
        SECTION("wrong digest") { h.callbacks.rollback = [](const auto&) { return other; }; }
        SECTION("exception") {
            h.callbacks.rollback = [](const auto&) -> std::string { throw std::runtime_error("rollback"); };
        }
        expected = Status::RollbackFailed;
    }
    AutoFix fix(h.request, h.callbacks);
    REQUIRE(fix.audit().status == expected);
    REQUIRE_FALSE(fix.approve_and_commit(base));
    REQUIRE(h.applies <= 1);
    REQUIRE(h.live == base);
    if (expected != Status::RollbackFailed) REQUIRE(h.scratch == base);
}

TEST_CASE("Publication and undo exceptions retain the live snapshot", "[ai_autofix_studio_bridge]") {
    Host h;
    bool fail = false;
    h.callbacks.exchange = [&](const auto&, const auto& replacement) {
        if (fail) throw std::runtime_error("exchange");
        h.live = replacement;
        return true;
    };
    AutoFix fix(h.request, h.callbacks);
    SECTION("approval") {
        fail = true;
        REQUIRE_FALSE(fix.approve_and_commit(base));
        REQUIRE(fix.audit().status == Status::CallbackFailed);
        REQUIRE(h.live == base);
        REQUIRE(h.rollbacks == 1);
    }
    SECTION("undo can be retried") {
        REQUIRE(fix.approve_and_commit(base));
        fail = true;
        REQUIRE_FALSE(fix.undo());
        REQUIRE(h.live == candidate);
        fail = false;
        REQUIRE(fix.undo());
    }
}

TEST_CASE("Audit JSON is invariant to verifier enumeration order", "[ai_autofix_studio_bridge]") {
    Host h, reversed;
    Finding second = clearance;
    second.finding_id = "gap-0";
    h.before.push_back(second);
    reversed.before.insert(reversed.before.begin(), second);
    h.after = reversed.after = {second};
    AutoFix first(h.request, h.callbacks), last(reversed.request, reversed.callbacks);
    REQUIRE(first.audit().status == Status::ReadyForHumanApproval);
    REQUIRE(to_json(first.audit()) == to_json(last.audit()));
}

BoardIntent controller() {
    using enum BlockKind;
    using enum Protocol;
    return {70, 30, 20, 20,
            {{"USB-C PD", Source, "", 0, 0, Rail{"VBUS", 5000, 500}, 0, 60, {0, 0, 10, 10}, {}},
             {"reg", Buck, "VBUS", 5000, 2, Rail{"VDD", 3300, 300}, 90, 70, {10, 0, 10, 10}, {}},
             {"Cortex-M", MCU, "VDD", 3300, 100, {}, 0, 120, {20, 0, 15, 15},
              {{"sensor", "i2c", I2C, 3300, {"PB6", "PB7"}}, {"radio", "com", UART, 3300, {"PA2", "PA3"}}}},
             {"temp", Sensor, "VDD", 3300, 5, {}, 0, 20, {36, 0, 8, 8},
              {{"control", "i2c", I2C, 3300, {"SCL", "SDA"}}}},
             {"BLE", RF, "VDD", 3300, 45, {}, 0, 60, {52, 6, 10, 10, 5},
              {{"host", "com", UART, 3300, {"RX", "TX"}}}}},
            {{"i2c", I2C, true}, {"com", UART}}};
}

void blocked(const BoardIntent& board, const std::string& reason) {
    const auto plan = compose(board);
    REQUIRE_FALSE(plan.valid());
    REQUIRE(plan.intent.blocks.size() == board.blocks.size());
    const auto text = to_json(plan);
    INFO(text);
    REQUIRE(text.find(reason) != std::string::npos);
    REQUIRE(text == to_json(compose(board)));
    REQUIRE_FALSE(parse(text).obj_val.at("valid").bool_val);
}

TEST_CASE("PD to buck to controller, sensor and RF reserves area and converter headroom",
          "[ai_autofix_studio_bridge]") {
    auto board = controller();
    const auto plan = compose(board);
    REQUIRE(plan.valid());
    REQUIRE(plan.required_mm2 == 396);
    REQUIRE(plan.power_tree.size() == 2);
    REQUIRE(plan.power_tree[0].producer == "reg");
    REQUIRE(plan.power_tree[0].load_ma == 150);
    REQUIRE(plan.power_tree[0].required_ma == 180);
    REQUIRE(plan.power_tree[1].load_ma == 112);
    REQUIRE(plan.power_tree[1].required_ma == 135);
    const auto text = to_json(plan);
    REQUIRE(text == to_json(compose(board)));
    const auto root = parse(text);
    REQUIRE(root.obj_val.at("blocks").arr_val.size() == 5);
    REQUIRE(root.obj_val.at("buses").arr_val.size() == 2);
    REQUIRE(root.obj_val.at("diff_summary").str_val == diff_summary(plan));
    REQUIRE(root.obj_val.at("blocks").arr_val.back().obj_val.at("zone").obj_val.at("keepout_mm").int_val == 5);

    board.blocks.push_back({"quiet", BlockKind::LDO, "VDD", 3300, 1, Rail{"low", 1800, 100},
                            0, 12, {0, 15, 6, 6}, {}});
    board.blocks.push_back({"readout", BlockKind::ADC, "low", 1800, 10, {}, 0, 14, {30, 20, 5, 5, 2}, {}});
    const auto extended = compose(board);
    REQUIRE(extended.valid());
    REQUIRE(extended.power_tree.at(1).load_ma == 161);
    REQUIRE(extended.power_tree.at(2).load_ma == 121);
}

TEST_CASE("Power and area ambiguities stay visible on the complete intent", "[ai_autofix_studio_bridge]") {
    auto b = controller();
    auto& buck = b.blocks[1];
    auto& sensor = b.blocks[3];
    auto& rf = b.blocks[4];
    SECTION("absent brief") { blocked({}, "Specify 1-4096"); }
    SECTION("duplicate IDs") { sensor.id = rf.id; blocked(b, "unique block"); }
    SECTION("ambiguous producer") { buck.output->id = "VBUS"; blocked(b, "duplicate output"); }
    SECTION("missing output") { buck.output.reset(); blocked(b, "Which rail does"); }
    SECTION("missing supply") { sensor.supply.clear(); blocked(b, "Which rail supplies"); }
    SECTION("missing load") { sensor.draw_ma = 0; blocked(b, "load current"); }
    SECTION("invalid source") { b.blocks[0].supply = "VDD"; blocked(b, "External source"); }
    SECTION("no efficiency") { buck.efficiency_percent = 0; blocked(b, "efficiency?"); }
    SECTION("impossible conversion") {
        b.blocks[0].output->mv = buck.input_mv = 3000;
        blocked(b, "below input");
    }
    SECTION("self-powered converter") {
        buck.input_mv = 3300;
        buck.supply = "VDD";
        blocked(b, "dependency cycle");
    }
    SECTION("wrong supply") { sensor.supply = "VBUS"; blocked(b, "Supply voltage mismatch"); }
    SECTION("buck overload") { buck.output->capacity_ma = 149; blocked(b, "Current overload"); }
    SECTION("upstream margin") { b.blocks[0].output->capacity_ma = 134; blocked(b, "VBUS: Current"); }
    SECTION("missing area") { rf.footprint_mm2 = 0; blocked(b, "footprint area"); }
    SECTION("routing space") { buck.footprint_mm2 = 90; blocked(b, "Zone too small"); }
    SECTION("outline overflow") { b.width_mm = 10; blocked(b, "Board area overflow"); }
    SECTION("RF near regulator") { rf.zone = {10, 12, 10, 10, 4}; blocked(b, "BLE and reg"); }
    SECTION("analog clearance") {
        rf.kind = BlockKind::Analog;
        rf.zone.keepout_mm = 0;
        blocked(b, "sensitive-zone keepout");
    }
    SECTION("edge keepout") { rf.zone.x_mm = 60; blocked(b, "outside board"); }
}

TEST_CASE("Required interfaces resolve to compatible domains, unique physical pins and complete wiring",
          "[ai_autofix_studio_bridge]") {
    auto b = controller();
    auto& mcu = b.blocks[2];
    auto& port = mcu.ports[0];
    auto& sensor = b.blocks[3].ports[0];
    auto& bus = b.buses[0];
    SECTION("5 V driver into 3.3 V only") {
        port.io_mv = 5000;
        blocked(b, "I/O voltage mismatch");
        bus.level_shifted = true;
        REQUIRE(compose(b).valid());
    }
    SECTION("pin-mux conflict") { port.pins[0] = "PA2"; blocked(b, "pin-mux conflict"); }
    SECTION("allocate around fixed pins and move a flexible signal off the only legal pin") {
        port.pins.clear();
        port.pin_choices = {{"PA2", "PB6", "PB8"}, {"PB6"}};
        const auto plan = compose(b);
        REQUIRE(plan.valid());
        const auto& assigned = plan.intent.blocks[2].ports[0].pins;
        REQUIRE(assigned == std::vector<std::string>{"PB8", "PB6"});
        REQUIRE(to_json(plan) == to_json(compose(plan.intent)));
        port.pin_choices[0].pop_back();
        blocked(b, "No conflict-free pin allocation");
        REQUIRE(compose(b).intent.blocks[2].ports[0].pins.empty());
    }
    SECTION("fixed pin outside the device mux") {
        port.pin_choices = {{"PA8"}, {"PB7"}};
        blocked(b, "Unsupported pin");
    }
    SECTION("required pins missing") { port.pins.clear(); blocked(b, "Allocate all"); }
    SECTION("missing bias") { bus.pullups = false; blocked(b, "Missing I2C pull-ups"); }
    SECTION("unallocated required bus") { port.bus = ""; blocked(b, "required interface"); }
    SECTION("unallocated peer") { b.blocks[3].ports.clear(); blocked(b, "bus endpoints"); }
    SECTION("duplicate bus") { b.buses[1].id = bus.id; blocked(b, "unique bus"); }
    SECTION("point-to-point bus cannot have a third peer") {
        b.blocks[3].ports.push_back({"serial", "com", Protocol::UART, 3300, {"RX", "TX"}});
        blocked(b, "point-to-point");
    }
    SECTION("same block consumes a bus twice") {
        mcu.ports.push_back({"debug", "com", Protocol::UART, 3300, {"P1", "P2"}});
        blocked(b, "Duplicate endpoint");
    }
    SECTION("duplicate interface") { port.name = "radio"; blocked(b, "Ambiguous interface"); }
    SECTION("differential termination") {
        for (auto protocol : {Protocol::CAN, Protocol::USB, Protocol::RS485}) {
            bus.protocol = port.protocol = sensor.protocol = protocol;
            bus.terminated = false;
            blocked(b, "Missing bus termination");
            bus.terminated = true;
            REQUIRE(compose(b).valid());
        }
    }
    SECTION("wire counts") {
        for (auto protocol : {Protocol::SPI, Protocol::Ethernet, Protocol::GPIO, Protocol::SWD}) {
            bus.protocol = port.protocol = sensor.protocol = protocol;
            port.pins = {"A", "B", "C", "D"};
            port.pins.resize(protocol == Protocol::GPIO ? 1 : protocol == Protocol::SWD ? 2 : 4);
            sensor.pins = port.pins;
            REQUIRE(compose(b).valid());
        }
    }
    SECTION("unknown protocol") { bus.protocol = static_cast<Protocol>(99); blocked(b, "unique bus"); }
}
}  // namespace
