// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_prompt_refiner.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::ai_refiner;

BoardDesignState board() {
    BoardDesignState s;
    s.rails = {{"VBUS", {Supply::Input, 5000, 3000, 0}},
               {"logic", {Supply::Ldo, 3300, 500, 35}}};
    s.blocks = {{"MCU", {BlockKind::Mcu, 60, 340, "logic", 3300, 300}},
                {"USB-C", {BlockKind::UsbC, 40, 80, "VBUS", 5000, 60}}};
    return s;
}

VerificationProof pass(const Revision& r) {
    CHECK(r.status() == VerificationStatus::Stale);
    CHECK_FALSE(r.proof);
    return {r.id, r.state_digest, 0, 0, true, r.state.rf_advisory_banner_required};
}

void rejected(RefinementEngine& engine, const Patch& patch, std::string_view reason) {
    const auto before = engine.to_json();
    bool called = false;
    try {
        engine.apply(patch, [&](const Revision& r) {
            called = true;
            return pass(r);
        });
        FAIL("Invalid edit accepted");
    } catch (const std::invalid_argument& e) {
        INFO(e.what());
        CHECK(std::string_view(e.what()).find(reason) != std::string_view::npos);
    }
    CHECK_FALSE(called);
    CHECK(engine.to_json() == before);
}

constexpr auto swap_prompt = "swap buck to 3.3V 2A";
constexpr auto antenna_prompt = "add 2.4GHz meander antenna with 8mm keepout";
constexpr auto antenna_id = "2.4GHz meander antenna";

TEST_CASE("Prompts refine one revision at a time with live proof and cumulative deltas", "[ai-refiner]") {
    RefinementEngine e(board(), pass);
    const auto& first = e.refine(swap_prompt, pass);
    CHECK(first.id == 1);
    CHECK(first.parent == 0);
    CHECK(first.metrics.bom_cost_cents == 545);
    CHECK(first.metrics.part_count == 3);
    CHECK(first.metrics.board_area_mm2 == 2400);
    CHECK(first.metrics.power_headroom_pct == 85);
    CHECK(first.state.rails.at("logic") == PowerRail{Supply::Buck, 3300, 2000, 125});
    const auto swap = e.compare(0, 1);
    CHECK(swap.bom_cost_delta_usd == 0.90);
    CHECK(swap.part_count_delta == 0);
    CHECK(swap.board_area_delta_mm2 == 0);
    CHECK(swap.power_headroom_delta_pct == 45);
    CHECK(swap.modified_blocks == std::vector<std::string>{"logic"});
    CHECK(swap.verification_status_before == VerificationStatus::Passed);
    CHECK(swap.verification_status_after == VerificationStatus::Passed);
    CHECK_FALSE(first.state.rf_advisory_banner_required);

    const auto& antenna = e.refine(antenna_prompt, pass);
    CHECK(antenna.parent == 1);
    CHECK(antenna.state.blocks.at(antenna_id).keepout_mm == 8);
    CHECK(antenna.state.rf_advisory_banner_required);
    REQUIRE(antenna.proof);
    CHECK(antenna.proof->rf_safety_banner_ack);
    const auto added = e.compare(1, 2);
    CHECK(added.added_blocks == std::vector<std::string>{antenna_id});
    CHECK(added.bom_cost_delta_usd == 0.15);
    CHECK(added.part_count_delta == 1);
    CHECK(added.power_headroom_delta_pct == 0);
    CHECK(added.proof_before == first.proof);
    CHECK(added.proof_after == antenna.proof);

    const auto& shrunk = e.refine("shrink board to 45x30mm", pass);
    REQUIRE(shrunk.proof);
    CHECK(shrunk.proof->revision == 3);
    CHECK(shrunk.proof->state_digest == shrunk.state_digest);
    CHECK(shrunk.state.rf_advisory_banner_required);
    CHECK(shrunk.status() == VerificationStatus::Passed);
    CHECK(e.compare(2, 3).board_area_delta_mm2 == -1050);
    const auto all = e.compare(0, 3);
    CHECK(all.board_area_delta_mm2 == -1050);
    CHECK(all.part_count_delta == 1);
    CHECK(all.power_headroom_delta_pct == 45);
    CHECK(all.bom_cost_delta_usd == 1.05);
    CHECK(all.added_blocks == added.added_blocks);
    CHECK(all.modified_blocks == swap.modified_blocks);
    CHECK(all.removed_blocks.empty());
    CHECK(e.compare(3, 0).removed_blocks == added.added_blocks);
    CHECK(e.compare(3, 0).part_count_delta == -1);
    CHECK(e.to_html().find("RF safety advisory") != std::string::npos);

    const auto original = shrunk.state_digest;
    const auto& restored = e.revert_to(1);
    CHECK(restored.state_digest == first.state_digest);
    CHECK(restored.proof == first.proof);
    CHECK(e.size() == 4);
    const auto& branch = e.branch_from(1);
    CHECK(branch.parent == 1);
    CHECK(branch.id == 4);
    CHECK(branch.state_digest == first.state_digest);
    CHECK(branch.status() == VerificationStatus::Stale);
    const auto& alternative = e.refine("upgrade to 4 layers", pass);
    CHECK(alternative.parent == 4);
    CHECK(alternative.state.layer_count == 4);
    CHECK_FALSE(alternative.state.rf_advisory_banner_required);
    CHECK(e.compare(3, 5).board_area_delta_mm2 == 1050);
    CHECK(e.revert_to(3).state_digest == original);
    CHECK(e.current().state.layer_count == 2);
    CHECK_THROWS_AS(e.revert_to(90), std::out_of_range);
    CHECK_THROWS_AS(e.branch_from(90), std::out_of_range);
    CHECK_THROWS_AS(e.compare(3, 90), std::out_of_range);
    CHECK(e.current().id == 3);
}

TEST_CASE("A rejected patch cannot change history or call a verifier", "[ai-refiner]") {
    RefinementEngine e(board(), pass);
    e.refine(antenna_prompt, pass);
    rejected(e, {ResizeOutline{15, 15}}, "including keepout");
    rejected(e, {ResizeOutline{23, 23}}, "routing and keepouts");
    rejected(e, {SetKeepoutMargin{antenna_id, 7}}, "at least 8");
    rejected(e, {SetKeepoutMargin{"unknown", 2}}, "existing block");
    rejected(e, {SetFabProfile{"advanced"}, RemoveFunctionalBlock{"logic"}}, "MCU depends on logic");
    rejected(e, {RemoveFunctionalBlock{"absent"}}, "existing block");
    rejected(e, {SwapRegulator{"logic", {Supply::Ldo, 3300, 250, 20}}}, "draws 300 mA");
    rejected(e, {SwapRegulator{"logic", {Supply::Buck, 5000, 2000, 90}}}, "needs 3300 mV");
    rejected(e, {SwapRegulator{"VBUS", {Supply::Buck, 5000, 2000, 90}}}, "existing regulator");
    rejected(e, {AddFunctionalBlock{"MCU", board().blocks.at("MCU")}}, "already exists");
    rejected(e, {AddFunctionalBlock{"logic", board().blocks.at("MCU")}}, "unique");
    rejected(e, {ChangeLayerCount{4}, ChangeLayerCount{6}}, "Conflicting edits");
    rejected(e, {RemoveFunctionalBlock{"MCU"}, AddFunctionalBlock{"MCU", board().blocks.at("MCU")}},
             "Conflicting edits");
    rejected(e, {ChangeLayerCount{3}}, "even layer count");
    rejected(e, {SetPassivePackageFloor{"small"}}, "four-digit");
    rejected(e, {SetFabProfile{"\n"}}, "printable");
    rejected(e, {ResizeOutline{std::numeric_limits<double>::infinity(), 20}}, "outline");
    rejected(e, {ResizeOutline{0, 40}}, "outline");
    rejected(e, {SetKeepoutMargin{"MCU", std::numeric_limits<double>::quiet_NaN()}}, "clearance");
    rejected(e, {AddFunctionalBlock{"load", {BlockKind::Can, 10, 10, "", 3300, 10}}}, "named supply");
    rejected(e, {AddFunctionalBlock{"load", {BlockKind::Can, 10, 10, "logic", 3300, -1}}}, "current");
    rejected(e, {AddFunctionalBlock{"load", {BlockKind::Sensor, -1, 10, ""}}}, "positive area");
    rejected(e, {SwapRegulator{"logic", {Supply::Ldo, 3300, 500, -10}}}, "nonnegative cost");
    rejected(e, {}, "No design change");
    rejected(e, {ChangeLayerCount{2}}, "No design change");

    e.apply({SetKeepoutMargin{antenna_id, 9}, SetPassivePackageFloor{"0603"}, SetFabProfile{"fine"}});
    CHECK(e.current().state.fab_profile == "fine");
    CHECK(e.current().state.passive_package_floor == "0603");
    CHECK(e.compare(1, 2).modified_blocks == std::vector<std::string>{antenna_id});
    CHECK(e.current().status() == VerificationStatus::Stale);
    e.apply({RemoveFunctionalBlock{"logic"}, RemoveFunctionalBlock{"MCU"}});
    CHECK(e.compare(2, 3).part_count_delta == -2);
    CHECK(e.compare(2, 3).bom_cost_delta_usd == -3.75);
}

TEST_CASE("Headroom sums all loads, includes the boundary and honors the policy", "[ai-refiner]") {
    RefinementEngine e(board());
    FunctionalBlock sensor{BlockKind::Sensor, 8, 30, "logic", 3300, 100, 0, 0, 3};
    e.apply({AddFunctionalBlock{"temperature", sensor}});
    CHECK(e.compare(0, 1).power_headroom_delta_pct == -20);
    CHECK(e.compare(0, 1).part_count_delta == 3);
    sensor.current_ma = 1;
    rejected(e, {AddFunctionalBlock{"pressure", sensor}}, "reserve 20%");
    auto s = e.current().state;
    s.minimum_headroom_pct = 19;
    RefinementEngine relaxed(s);
    relaxed.apply({AddFunctionalBlock{"pressure", sensor}});
    s.minimum_headroom_pct = 21;
    CHECK_THROWS_AS(RefinementEngine{s}, std::invalid_argument);
    s.minimum_headroom_pct = -1;
    CHECK_THROWS_AS(RefinementEngine{s}, std::invalid_argument);
    s = board();
    s.routing_margin_pct = -1;
    CHECK_THROWS_AS(RefinementEngine{s}, std::invalid_argument);
}

TEST_CASE("Verification stays revision-bound and preserves failed witnesses", "[ai-refiner]") {
    RefinementEngine e(board(), pass);
    const auto& stale = e.refine(antenna_prompt);
    CHECK(stale.status() == VerificationStatus::Stale);
    CHECK_FALSE(stale.proof);
    CHECK(e.compare(0, 1).verification_status_after == VerificationStatus::Stale);
    const auto before = e.to_json();
    CHECK_THROWS_AS(e.reverify({}), std::invalid_argument);
    CHECK_THROWS_AS(e.reverify([&](const Revision&) { return *e.revision(0).proof; }), std::invalid_argument);
    CHECK_THROWS_AS(e.reverify([](const Revision& r) {
        return VerificationProof{r.id, "wrong", 0, 0, true, true};
    }), std::invalid_argument);
    CHECK_THROWS_AS(e.reverify([](const Revision& r) {
        return VerificationProof{r.id, r.state_digest, -1, 0, true, true};
    }), std::invalid_argument);
    CHECK_THROWS_AS(e.apply({ChangeLayerCount{4}}, [](const Revision&) -> VerificationProof {
        throw std::runtime_error("simulation unavailable");
    }), std::runtime_error);
    CHECK(e.to_json() == before);

    const auto& missing_ack = e.reverify([](const Revision& r) {
        return VerificationProof{r.id, r.state_digest, 0, 0, true, false};
    });
    CHECK(missing_ack.status() == VerificationStatus::Failed);
    const auto& failed = e.reverify([](const Revision& r) {
        return VerificationProof{r.id, r.state_digest, 2, 3, false, true};
    });
    CHECK(failed.status() == VerificationStatus::Failed);
    const auto& fresh = e.reverify(pass);
    CHECK(fresh.status() == VerificationStatus::Passed);
    CHECK(fresh.state_digest == stale.state_digest);
    CHECK(stale.status() == VerificationStatus::Stale);
    const auto d = e.compare(failed.id, fresh.id);
    CHECK(d.verification_status_before == VerificationStatus::Failed);
    CHECK(d.verification_status_after == VerificationStatus::Passed);
    REQUIRE(d.proof_before);
    REQUIRE(d.proof_after);
    CHECK(d.proof_before->drc_errors == 3);
    CHECK_FALSE(d.proof_before->spice_passed);
    CHECK(d.proof_after->erc_errors == 0);
    CHECK(d.proof_after->spice_passed);
    CHECK(e.to_html().find("Failed") != std::string::npos);
    e.refine("remove 2.4GHz meander antenna");
    CHECK(e.current().state.rf_advisory_banner_required);
    const auto html = e.to_html();
    CHECK(html.find("Removed 2.4GHz meander antenna") != std::string::npos);
    CHECK(html.find("Acknowledged") != std::string::npos);
    CHECK(html.find("Required") != std::string::npos);
}

TEST_CASE("Local parser consumes the full intent and treats custom proposals as untrusted", "[ai-refiner]") {
    RefinementEngine e(board());
    e.refine(" SWAP LDO to 3.3 V / 750 mA ");
    CHECK(e.current().state.rails.at("logic").max_current_ma == 750);
    e.refine("resize board to 45 × 30 mm");
    CHECK(e.current().state.width_mm == 45);
    e.refine("change to 6 layers");
    CHECK(e.current().state.layer_count == 6);
    const auto before = e.to_json();
    for (auto prompt : {"", "swap to 2A", "swap buck to 3.3V -1A", "upgrade to 2.5 layers",
                        "upgrade to 4 layers or 6 layers", "shrink board to 20x30cm", "remove regulator",
                        "upgrade to 4 layers", "shrink board to 100x100mm", "swap buckto 3.3V 2A",
                        "set keepout for MCU", "set fab profile to budget or premium",
                        "swap buck to 3.3V 2A and remove MCU", "add 2.4GHz meander antenna with 4mm keepout"})
        CHECK_THROWS_AS(e.refine(prompt), std::invalid_argument);
    auto ambiguous = board();
    ambiguous.rails.emplace("backup", PowerRail{Supply::Buck, 1800, 100, 20});
    CHECK_THROWS_AS(parse_prompt(swap_prompt, ambiguous), std::invalid_argument);
    CHECK_THROWS_AS(parse_prompt(swap_prompt, {}), std::invalid_argument);
    CHECK_THROWS_AS(e.refine("edit", {}, {}), std::invalid_argument);
    CHECK_THROWS_AS(e.refine("edit", {}, [](auto, const auto&) -> Patch {
        return {SetFabProfile{"fine"}, ResizeOutline{1, 1}};
    }), std::invalid_argument);
    CHECK(e.to_json() == before);
    e.refine("receive telemetry", pass, [](std::string_view text, const BoardDesignState& s) -> Patch {
        CHECK(text == "receive telemetry");
        CHECK(s.layer_count == 6);
        return {AddFunctionalBlock{"radio", {BlockKind::Wireless, 16, 210, "logic", 3300, 40, 2, 3}}};
    });
    CHECK(e.current().state.rf_advisory_banner_required);
    CHECK(e.current().status() == VerificationStatus::Passed);
}

TEST_CASE("Local intent covers typed settings and checks keepout floors", "[ai-refiner]") {
    RefinementEngine e(board());
    e.refine(antenna_prompt, pass);
    e.refine("set keepout for 2.4GHz meander antenna to 9mm");
    CHECK(e.current().state.blocks.at(antenna_id).keepout_mm == 9);
    CHECK(e.current().status() == VerificationStatus::Stale);
    CHECK_THROWS_AS(e.refine("set keepout for 2.4GHz meander antenna to 2mm"), std::invalid_argument);
    e.refine("set passive package floor to 0603");
    e.refine("set fab profile to Fine-4L ");
    CHECK(e.current().state.passive_package_floor == "0603");
    CHECK(e.current().state.fab_profile == "Fine-4L");
    e.apply({AddFunctionalBlock{"regulator", {BlockKind::Other, 2, 5, ""}}});
    CHECK_THROWS_AS(e.refine("remove regulator"), std::invalid_argument);
}

TEST_CASE("Reentrant callbacks cannot change history or reuse candidate IDs", "[ai-refiner]") {
    RefinementEngine e(board());
    e.refine(swap_prompt);
    const auto original = e.to_json();
    CHECK_THROWS_AS(e.reverify([&](const Revision& r) {
        e.apply({ChangeLayerCount{6}});
        return pass(r);
    }), std::invalid_argument);
    CHECK_THROWS_AS(e.refine("edit", {}, [&](auto, const auto&) -> Patch {
        e.revert_to(0);
        return {ChangeLayerCount{4}};
    }), std::invalid_argument);
    CHECK_THROWS_AS(e.refine("edit", {}, [&](auto, const auto&) -> Patch {
        e.refine("change to 6 layers");
        return {ChangeLayerCount{4}};
    }), std::invalid_argument);
    CHECK(e.to_json() == original);
    CHECK(e.refine("change to 6 layers", pass).id == 2);
}

TEST_CASE("Each electrical witness independently prevents a passing result", "[ai-refiner]") {
    RefinementEngine e(board());
    for (int failure = 0; failure < 3; ++failure) {
        const auto& checked = e.reverify([&](const Revision& r) {
            return VerificationProof{r.id, r.state_digest, failure == 0, failure == 1, failure != 2, false};
        });
        CHECK(checked.status() == VerificationStatus::Failed);
    }
    CHECK(e.current().state_digest == e.revision(0).state_digest);
}

TEST_CASE("Timeline exports are reproducible, escaped and use actual branch parents", "[ai-refiner]") {
    auto replay = [] {
        RefinementEngine e(board(), pass);
        e.refine(swap_prompt);
        e.branch_from(0);
        e.apply({SetFabProfile{"</pre><script>&\"\\"}, ChangeLayerCount{6}}, pass);
        return e;
    };
    auto e = replay();
    const auto json = e.to_json();
    const auto html = e.to_html();
    CHECK(json == replay().to_json());
    CHECK(html == replay().to_html());
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("&lt;script&gt;&amp;") != std::string::npos);
    CHECK(html.find("RF safety advisory") == std::string::npos);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("schema_version").int_val == 1);
    CHECK(root.obj_val.at("active_revision").int_val == 3);
    CHECK(root.obj_val.at("active_proof").obj_val.at("state_digest").str_val == e.current().state_digest);
    const auto& timeline = root.obj_val.at("revisions").arr_val;
    REQUIRE(timeline.size() == 4);
    CHECK(timeline[0].obj_val.at("parent").kind == kr::detail::JsonValue::Kind::Null);
    CHECK(timeline[1].obj_val.at("proof").kind == kr::detail::JsonValue::Kind::Null);
    CHECK(timeline[2].obj_val.at("parent").int_val == 0);
    CHECK(timeline[2].obj_val.at("delta").obj_val.at("bom_cost_delta_usd").num_val == 0);
    CHECK(timeline[3].obj_val.at("state").obj_val.at("fab_profile").str_val == e.current().state.fab_profile);
    const auto& state = timeline[3].obj_val.at("state");
    const auto end = json.find(",\"verification_status\":", state.byte_start);
    CHECK(kr::input_sha256(json.substr(state.byte_start, end - state.byte_start)) == e.current().state_digest);
}
}  // namespace
