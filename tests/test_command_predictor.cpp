// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/command_predictor.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <tuple>
#include <utility>

namespace {
using Predictor = kr::LocalCommandPredictor;
using Mode = Predictor::Mode;
using Selection = Predictor::Selection;
using Tool = Predictor::Tool;
using Context = Predictor::Context;
using Id = std::string_view;
using Hits = std::vector<Predictor::Suggestion>;

const auto enabled = Predictor::command_ids();
const Context routing{{Mode::PCB_2D, Selection::TRACK, Tool::ROUTE}, enabled};
const Context schematic{{Mode::SCHEMATIC, Selection::COMPONENT, Tool::SELECT}, enabled};

bool reason(const Predictor::Suggestion& hit, Id tag) {
    return std::find(hit.reasons.begin(), hit.reasons.end(), tag) != hit.reasons.end();
}

Id first(const Hits& hits) {
    REQUIRE_FALSE(hits.empty());
    return hits.front().command_id;
}

TEST_CASE("Cold palette offers only available actions and never trains by default", "[item700]") {
    Predictor p;
    Context ctx{{}, enabled};
    const auto empty = p.history_json();
    const auto defaults = p.suggest(ctx, " \t", 50);
    REQUIRE(defaults.size() == 5);
    CHECK(first(defaults) == "Route");
    CHECK(reason(defaults.front(), "workflow_prior"));
    CHECK(p.suggest(ctx, "", 0).empty());
    CHECK(p.suggest(ctx, "", 2).size() == 2);
    CHECK(first(p.suggest(routing)) == "AddVia");
    CHECK(first(p.suggest(schematic)) == "Rotate");
    CHECK(first(p.suggest({{Mode::SCHEMATIC}, enabled})) == "Place");
    CHECK(first(p.suggest({{Mode::VIEW_3D}, enabled})) == "Orbit");
    CHECK(first(p.suggest({{Mode::REVIEW}, enabled})) == "NextViolation");
    CHECK(first(p.suggest({{Mode::REVIEW, Selection::DRC_VIOLATION}, enabled})) == "InspectViolation");
    CHECK(first(p.suggest({{Mode::PCB_2D, Selection::PAD}, enabled})) == "InspectPad");
    CHECK(first(p.suggest({{Mode::PCB_2D, Selection::ZONE}, enabled})) == "RefillZone");
    CHECK_FALSE(p.record(ctx, "DRC"));
    CHECK_FALSE(p.restore_history(empty));
    CHECK(p.history_json() == empty);
    CHECK(p.suggest(ctx) == defaults);
}

TEST_CASE("Hard legality checks override history, exact queries and host state", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    Context ctx{{Mode::PCB_2D, Selection::DIFF_PAIR}, enabled, true, true};
    for (Id id : {"Undo", "Redo", "TuneDiffPairSkew"}) {
        REQUIRE(p.record(ctx, id));
        CHECK(first(p.suggest(ctx, id)) == id);
    }
    const auto tuned = p.suggest(ctx);
    REQUIRE(first(tuned) == "TuneDiffPairSkew");
    CHECK(reason(tuned.front(), "context_match:DIFF_PAIR"));
    ctx.can_undo = ctx.can_redo = false;
    ctx.state.selection = Selection::NONE;
    const auto snapshot = p.history_json();
    for (Id id : {"Undo", "Redo", "TuneDiffPairSkew", "AddVia", "Place", "InspectPad", "unknown"}) {
        CHECK(p.suggest(ctx, id).empty());
        CHECK_FALSE(p.record(ctx, id));
    }
    ctx.state.tool = Tool::ROUTE;
    CHECK(first(p.suggest(ctx, "via")) == "AddVia");
    ctx.enabled = {};
    CHECK(p.suggest(ctx).empty());
    CHECK_FALSE(p.record(ctx, "Route"));
    ctx = routing;
    ctx.state.mode = static_cast<Mode>(999);
    CHECK(p.suggest(ctx).empty());
    CHECK_FALSE(p.record(ctx, "Route"));
    ctx = routing;
    ctx.prev_2 = "Route";
    CHECK_FALSE(p.record(ctx, "Gloss"));
    ctx.prev_1 = "private target";
    CHECK_FALSE(p.record(ctx, "Gloss"));
    CHECK(p.history_json() == snapshot);
}

TEST_CASE("Transitions condition on both previous edits and the complete editor state", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    Context ctx = routing;
    ctx.prev_1 = "AddVia";
    ctx.prev_2 = "Route";
    for (int i = 0; i < 5; ++i) REQUIRE(p.record(ctx, "Gloss"));
    ctx.prev_2 = "RouteDiffPair";
    for (int i = 0; i < 12; ++i) REQUIRE(p.record(ctx, "DRC"));
    CHECK(first(p.suggest(ctx)) == "DRC");
    ctx.prev_2 = {};
    CHECK(first(p.suggest(ctx)) == "DRC"); // bigram backs off across both branches
    ctx.prev_2 = "Route";
    const auto hits = p.suggest(ctx);
    REQUIRE(first(hits) == "Gloss");
    CHECK(reason(hits.front(), "frequent_after:AddVia"));
    CHECK(reason(hits.front(), "trigram"));
    CHECK(reason(hits.front(), "recent"));

    constexpr Id restricted[] = {"DRC", "Route", "Find", "ZoomFit"};
    ctx.enabled = restricted;
    CHECK(first(p.suggest(ctx)) == "DRC");
    CHECK(p.suggest(ctx, "Gloss").empty());
    CHECK_FALSE(p.record(ctx, "Gloss"));
    ctx.enabled = enabled;
    for (auto state : {Predictor::State{Mode::PCB_2D, Selection::TRACK, Tool::SELECT},
                       Predictor::State{Mode::PCB_2D, Selection::NONE, Tool::ROUTE},
                       Predictor::State{Mode::REVIEW, Selection::TRACK, Tool::ROUTE}}) {
        ctx.state = state;
        CHECK(p.suggest(ctx) == Predictor{}.suggest(ctx));
    }
}

TEST_CASE("Fuzzy matching filters misses, fuses priors and breaks exact ties by ID", "[item700]") {
    Predictor p;
    Context ctx{{}, enabled};
    const auto initials = p.suggest(ctx, "D p");
    REQUIRE(first(initials) == "RouteDiffPair");
    CHECK(reason(initials.front(), "fuzzy_initials"));
    const auto thermal = p.suggest(ctx, "th");
    REQUIRE(first(thermal) == "ToggleThermalOverlay");
    CHECK(reason(thermal.front(), "fuzzy_prefix"));
    const auto subsequence = p.suggest(ctx, "rtdp");
    REQUIRE(first(subsequence) == "RouteDiffPair");
    CHECK(reason(subsequence.front(), "fuzzy_subsequence"));
    CHECK(p.suggest(ctx, "xyz").empty());
    CHECK(p.suggest(ctx, std::string(65, 'r')).empty());
    CHECK(first(p.suggest(ctx, "rou")) == "Route");
    p.set_history_enabled(true);
    for (int i = 0; i < 10; ++i) REQUIRE(p.record(ctx, "RouteDiffPair"));
    CHECK(first(p.suggest(ctx, "rou")) == "RouteDiffPair");
    CHECK(first(p.suggest(ctx, "track")) == "Route");
    const auto before = p.history_json();
    CHECK(p.suggest(ctx, "a private board name").empty());
    CHECK(p.history_json() == before);
    constexpr Id tied[] = {"ZoomFit", "Find", "Find"};
    ctx.enabled = tied;
    const auto both = p.suggest(ctx);
    REQUIRE(both.size() == 2);
    CHECK(both[0].score == both[1].score);
    CHECK(first(both) == "Find");
}

TEST_CASE("Session starts have their own prior even when in-session edits are more common", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    Context ctx = routing;
    ctx.prev_1 = "AddVia";
    for (int i = 0; i < 12; ++i) REQUIRE(p.record(ctx, "Gloss"));
    for (int i = 0; i < 4; ++i) REQUIRE(p.record(routing, "Find"));
    const auto opening = p.suggest(routing);
    REQUIRE(first(opening) == "Find");
    CHECK(reason(opening.front(), "session_start"));
    CHECK(first(p.suggest(ctx)) == "Gloss");
}

TEST_CASE("Recent edits overtake a larger stale count without a wall clock", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    for (int i = 0; i < 80; ++i) REQUIRE(p.record(routing, "DRC"));
    CHECK(first(p.suggest(routing)) == "DRC");
    for (int i = 0; i < 30; ++i) REQUIRE(p.record(routing, "Gloss"));
    CHECK(first(p.suggest(routing)) == "Gloss");
}

TEST_CASE("Bounded local snapshots refresh LRU entries, round trip and wipe", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    Context ctx = routing;
    REQUIRE(enabled.size() * enabled.size() > Predictor::max_entries);
    auto observe = [&](std::size_t i) {
        ctx.prev_2 = enabled[i / std::size(enabled)];
        ctx.prev_1 = enabled[i % std::size(enabled)];
        REQUIRE(p.record(ctx, "Gloss"));
    };
    for (std::size_t i = 0; i < Predictor::max_entries; ++i) observe(i);
    observe(0);
    observe(Predictor::max_entries);
    const auto saved = p.history_json();
    REQUIRE(saved.size() <= Predictor::max_json_bytes);
    CHECK(std::count(saved.begin(), saved.end(), '[') == Predictor::max_entries + 1);
    CHECK(saved.find(R"("Route","Route","Gloss",2,)") != std::string::npos);
    CHECK(saved.find(R"("Route","RouteDiffPair","Gloss")") == std::string::npos);
    Predictor copy;
    CHECK_FALSE(copy.restore_history(saved));
    copy.set_history_enabled(true);
    REQUIRE(copy.restore_history(std::string(saved)));
    CHECK(copy.history_json() == saved);
    CHECK(copy.suggest(ctx) == p.suggest(ctx));
    REQUIRE(copy.record(ctx, "DRC"));
    REQUIRE(p.record(ctx, "DRC"));
    CHECK(copy.history_json() == p.history_json());
    copy.clear_history();
    CHECK(copy.history_json() == Predictor{}.history_json());
    CHECK(copy.suggest(ctx) == Predictor{}.suggest(ctx));
    REQUIRE(copy.record(ctx, "DRC"));
    copy.set_history_enabled(false);
    copy.set_history_enabled(true);
    CHECK(copy.history_json() == Predictor{}.history_json());
    REQUIRE(p.restore_history(copy.history_json()));
    CHECK(p.suggest(ctx) == Predictor{}.suggest(ctx));
}

TEST_CASE("Restore rejects malformed, invalid or oversized profiles atomically", "[item700]") {
    Predictor p;
    p.set_history_enabled(true);
    REQUIRE(p.record(routing, "DRC"));
    const auto saved = p.history_json();
    const auto profile = [](const std::string& rows) { return R"({"version":1,"entries":[)" + rows + "]}"; };
    const std::string row = R"([0,2,1,"Route","AddVia","Gloss",1,1024])";
    std::string many = row;
    for (std::size_t i = 0; i < Predictor::max_entries; ++i) many += ',' + row;
    for (const std::string& bad : std::vector<std::string>{
             "{", R"({"version":2,"entries":[]})", R"({"version":1,"entries":{}})",
             profile(row + ',' + row), profile(many), profile("[]"),
             profile(R"([0,2,1,"","user text","Gloss",1,1024])"),
             profile(R"([0,2,1,0,"","Gloss",1,1024])"),
             profile(R"([0,0,1,"","","TuneDiffPairSkew",1,1024])"),
             profile(R"([0,0,1,"","","unknown",1,1024])"),
             profile(R"([0,2,1,"","","Gloss",1,1025])"),
             profile(R"([0,2,1,"","","Gloss",0,0])"),
             profile(R"([0,2,1,"","","Gloss",65536,1024])"),
             profile(R"([0,2,1,"","","Gloss",1.0,1024])"),
             profile(R"([0,2,-1,"","","Gloss",1,1024])"),
             profile(R"([0,7,1,"","","Gloss",1,1024])"),
             profile(R"([4,2,1,"","","Gloss",1,1024])"),
             saved + std::string(Predictor::max_json_bytes, ' ')}) {
        CHECK_FALSE(p.restore_history(bad));
        CHECK(p.history_json() == saved);
    }
}

struct Trace {
    Context context;
    std::vector<Id> actions;
};

struct Recall {
    int one = 0, three = 0;
    void observe(Id target, const std::vector<Id>& ranked) {
        const auto end = ranked.begin() + std::min<std::size_t>(3, ranked.size());
        if (!ranked.empty() && ranked.front() == target) ++one;
        if (std::find(ranked.begin(), end, target) != end) ++three;
    }
};

TEST_CASE("Frozen history improves next-action recall on two unseen projects", "[item700][recall]") {
    // The same shortcut map serves all projects. The frequency baseline gets
    // the same editor state, availability and training samples as the model.
    const Trace training[] = {
        {routing, {"Route", "AddVia", "Gloss", "DRC", "Route", "AddVia", "Gloss", "DRC"}},
        {routing, {"RouteDiffPair", "AddVia", "DRC", "ZoomFit", "RouteDiffPair", "AddVia", "DRC"}},
        {routing, {"Find", "Route", "AddVia", "Gloss", "DRC", "ZoomFit"}},
        {schematic, {"Place", "Rotate", "Wire", "Label", "ERC", "Place", "Rotate", "Wire", "Label", "ERC"}},
        {schematic, {"Find", "Place", "Wire", "Label", "ERC", "ZoomFit"}},
        {schematic, {"Place", "Rotate", "Wire", "Label", "Place", "Rotate", "Wire", "Label", "ERC"}}
    };
    const std::array<Trace, 2> sensor{{
        {schematic, {"Place", "Rotate", "Wire", "Label", "ERC", "ZoomFit"}},
        {routing, {"Find", "Route", "AddVia", "Gloss", "DRC", "Route", "AddVia", "Gloss", "DRC"}}
    }};
    const std::array<Trace, 2> controller{{
        {schematic, {"Find", "Place", "Rotate", "Wire", "Label", "Place", "Wire", "Label", "ERC"}},
        {routing, {"RouteDiffPair", "AddVia", "DRC", "ZoomFit", "Route", "AddVia", "Gloss", "DRC"}}
    }};

    Predictor model;
    model.set_history_enabled(true);
    const auto key = [](const Context& ctx) {
        return std::tuple(ctx.state.mode, ctx.state.selection, ctx.state.tool);
    };
    std::map<std::tuple<Mode, Selection, Tool>, std::map<Id, int>> frequency;
    const auto advance = [](Context& ctx, Id action) {
        ctx.prev_2 = std::exchange(ctx.prev_1, action);
        // Finishing a check returns to selection. Routing, placement and
        // wiring resume in the editor that owned the action.
        if (action == "DRC" || action == "ERC") ctx.state = {ctx.state.mode};
        if (action == "Route" || action == "RouteDiffPair") ctx.state = routing.state;
        if (action == "Place") ctx.state = schematic.state;
        if (action == "Wire") ctx.state = {Mode::SCHEMATIC, Selection::NONE, Tool::WIRE};
    };
    for (const auto& trace : training) {
        auto ctx = trace.context;
        for (Id action : trace.actions) {
            REQUIRE(model.record(ctx, action));
            ++frequency[key(ctx)][action];
            advance(ctx, action);
        }
    }
    const auto frozen = model.history_json();
    for (const auto* project : {&sensor, &controller}) {
        Recall learned, baseline;
        int edits = 0;
        for (const auto& trace : *project) {
            auto ctx = trace.context;
            for (Id action : trace.actions) {
                const auto& counts = frequency.at(key(ctx));
                std::vector<Id> common;
                for (const auto& [id, count] : counts) common.push_back(id);
                std::sort(common.begin(), common.end(), [&](Id a, Id b) {
                    return counts.at(a) != counts.at(b) ? counts.at(a) > counts.at(b) : a < b;
                });
                std::vector<Id> ranked;
                for (const auto& hit : model.suggest(ctx, "", 3)) ranked.push_back(hit.command_id);
                learned.observe(action, ranked);
                baseline.observe(action, common);
                advance(ctx, action);
                ++edits;
            }
        }
        CAPTURE(edits, learned.one, baseline.one, learned.three, baseline.three);
        CHECK(learned.one > baseline.one);
        CHECK((learned.three - baseline.three) * 100 >= 5 * edits);
    }
    CHECK(model.history_json() == frozen);
}
} // namespace
