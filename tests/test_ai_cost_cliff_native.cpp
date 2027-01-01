// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_autofix_studio_bridge.hpp"
#include "kr/ai_cost_cliff_optimizer.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/shop_preview.hpp"
#include "assisted_fixture.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>
#include <limits>

namespace {
using namespace kr;
using namespace cost_cliff;
using ai_autofix_studio::AutoFix;
using ai_provenance::ReviewLedger;
using assisted_fixture::replace;
using assisted_fixture::turn;

GhostDesign board(Tier tier) {
    std::string pcb = R"((kicad_pcb (version 20260206)(generator "test")
(general (thickness 1.6))
(layers (0 "F.Cu" signal)(4 "In1.Cu" power)(6 "In2.Cu" power)(2 "B.Cu" signal)(25 "Edge.Cuts" user))
(setup (stackup
(layer "F.Cu" (type "copper")(thickness 0.035))
(layer "dielectric 1" (type "core")(thickness 0.2)(epsilon_r 4.2))
(layer "In1.Cu" (type "copper")(thickness 0.035))
(layer "dielectric 2" (type "core")(thickness 1.06)(epsilon_r 4.2))
(layer "In2.Cu" (type "copper")(thickness 0.035))
(layer "dielectric 3" (type "core")(thickness 0.2)(epsilon_r 4.2))
(layer "B.Cu" (type "copper")(thickness 0.035))))
(gr_rect (start 0 0)(end 20 20)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
(footprint "R"(layer "F.Cu")(at 4 5)(uuid "10000000-0000-4000-8000-000000000001")
(path "/10000000-0000-4000-8000-000000000011")
(property "Reference" "R1")(property "Value" "10k")(property "MPN" "A")(attr smd)
(pad "1" smd rect(at 1 0)(size 0.4 0.4)(layers "F.Cu")(net "SIG")))
(footprint "R"(layer "F.Cu")(at 10 5)(uuid "10000000-0000-4000-8000-000000000002")
(path "/10000000-0000-4000-8000-000000000012")
(property "Reference" "R2")(property "Value" "10k")(property "MPN" "A")(attr smd)
(pad "1" smd rect(at -1 0)(size 0.4 0.4)(layers "F.Cu")(net "SIG")))
(segment (start 5 5)(end 9 5)(width 0.2)(layer "F.Cu")(net "SIG"))
)";
    if (tier == Tier::SecondSide)
        pcb += R"((footprint "C"(layer "B.Cu")(at 12 10)(property "Reference" "C1")(attr smd)
(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "B.Cu"))))";
    if (tier == Tier::FinePitch) pcb = replace(pcb, "(width 0.2)", "(width 0.1)");
    if (tier == Tier::HDI)
        pcb += R"((via micro (at 7 5)(size 0.25)(drill 0.1)(layers "F.Cu" "In1.Cu")(net "SIG")))";
    if (tier == Tier::Supply) pcb = replace(pcb, R"("MPN" "A")", R"("MPN" "OLD")");
    return {pcb + ")", assisted_fixture::sheet(false), {}};
}

Config inputs() {
    Config cfg;
    cfg.limits = {4, 1, .5, 90};
    cfg.movable_passives = {"C1"};
    cfg.order_quantity = 10;
    cfg.reference_timestamp_utc = "2026-12-30T10:00:00Z";
    auto& f = cfg.fab.emplace();
    f.snapshot_timestamp_utc = "2026-12-29T10:00:00Z";
    f.standard.min_track_width_um = 127;
    f.standard.min_copper_spacing_um = 127;
    f.standard.min_via_drill_um = 300;
    f.standard.min_via_pad_um = 600;
    f.standard_drills_mm = {.3, .4};
    f.tariffs = {{Tier::SecondSide, {700, 300, 2}}, {Tier::FinePitch, {900, 0, 1}},
                 {Tier::HDI, {1500, 100, 3}}};
    auto& s = cfg.supply.emplace();
    s.snapshot_timestamp_utc = "2026-12-28T10:00:00Z";
    auto& a = s.part_catalog["A"];
    a.package = "R";
    a.pinout = "1";
    a.function_value = "10k";
    a.volts = 10;
    a.amps = 2;
    a.watts = 1;
    a.max_temp_c = 100;
    a.unit_price_cents = 20;
    a.setup_cents = 50;
    a.stock_qty = 20;
    a.lead_days = 1;
    auto& old = s.part_catalog["OLD"] = a;
    old.pin_compatible_alternates = {"A"};
    old.lifecycle_status = Lifecycle::Obsolete;
    old.unit_price_cents = 70;
    old.lead_days = 7;
    return cfg;
}

GhostProject review(const Config& cfg) {
    auto p = assisted_fixture::project();
    p.project_json = replace(p.project_json, R"("min_clearance":0.1)", R"("min_clearance":0.1,"min_track_width":0.1)");
    p.paths.clear();
    p.cost = std::make_shared<Config>(cfg);
    p.models = [](const GhostDesign& d) {
        GhostModels model{d.sha256(), "V1 out 0 3\nR1 out 0 10k\n.op\n.probe out\n",
                          {{"R1", .001}, {"R2", .001}}, .2};
        if (d.pcb.find("\"C1\"") != std::string::npos) model.watts["C1"] = 0;
        return model;
    };
    return p;
}

TEST_CASE("827 native cost edits require exact CPU evidence and one approval", "[cost]") {
    for (const auto& [tier, cents] : std::map<Tier, int>{{Tier::SecondSide, 1000}, {Tier::FinePitch, 900},
                                                       {Tier::HDI, 1600}, {Tier::Supply, 550}}) {
        CAPTURE(static_cast<int>(tier));
        auto live = board(tier);
        const auto original = live;
        auto p = review(inputs());
        const auto report = assess_native(live, p);
        CAPTURE(report.warnings);
        REQUIRE(report.ranked.size() == 1);
        const auto& c = report.ranked.front();
        REQUIRE(c.tier == tier);
        REQUIRE(c.remediation);
        REQUIRE(c.verification);
        REQUIRE(c.before.cents - c.after->cents == cents);
        REQUIRE(c.savings_cents == cents);
        REQUIRE(c.before.tiers.contains(tier));
        REQUIRE(c.after->tiers.empty());
        const auto& source = tier == Tier::Supply ? report.supply_source : report.fab_source;
        REQUIRE(source);
        REQUIRE(source->sha256.size() == 64);
        REQUIRE(c.verification->json().find(source->timestamp_utc + "/" + source->sha256) != std::string::npos);
        const auto edit = c.remediation->ghost_edit<GhostEdit, GhostDomain>(live);
        REQUIRE(edit);
        ReviewLedger ledger;
        auto discarded = AutoFix::preview_edit(live, *edit, p, turn(live), ledger);
        REQUIRE(discarded.reject(live, "Lee"));
        REQUIRE_FALSE(discarded.accept(live, p, "Lee"));
        REQUIRE(live == original);
        auto g = AutoFix::preview_edit(live, *edit, p, turn(live), ledger);
        REQUIRE(g.can_accept());
        REQUIRE(g.delta().json() == c.verification->json());
        REQUIRE(g.delta().drc_before == 0);
        REQUIRE(g.delta().drc_after == 0);
        REQUIRE(g.delta().after.at("cost/savings_cents") == cents);
        REQUIRE(g.delta().after.at("unrouted") == 0);
        REQUIRE(g.delta().after.at("peak_a") == .2);
        REQUIRE(g.delta().after.at("peak_w") == .001);
        REQUIRE(g.delta().after.at("peak_v") == 3);
        REQUIRE(g.delta().after.at("peak_c") < 90);
        REQUIRE(g.accept(live, p, "Lee"));
        const auto applied = read_kicad_pcb(live.pcb);
        if (tier == Tier::SecondSide) {
            REQUIRE(applied.find_footprint("C1")->layer == "F.Cu");
            REQUIRE(applied.find_footprint("C1")->pads.front().copper_layers.front() == "F.Cu");
        }
        if (tier == Tier::FinePitch) REQUIRE(applied.segments.front().width_um == 127);
        if (tier == Tier::HDI) {
            REQUIRE(applied.vias.front().via_type == "through");
            REQUIRE(applied.vias.front().drill_um == 300);
        }
        if (tier == Tier::Supply) REQUIRE(applied.find_footprint("R1")->mpn == "A");
        REQUIRE(assess_native(live, p).ranked.empty());
        REQUIRE(GhostDiffPreview::replay(original, live, p, g.delta().json()));
        REQUIRE(g.undo(live, "Lee"));
        REQUIRE(live == original);
        REQUIRE_FALSE(g.undo(live, "Lee"));
    }
}
} // namespace

namespace {
TEST_CASE("827 reject absent, future and incomplete snapshots independently", "[cost]") {
    const auto live = board(Tier::Supply);
    const auto p = GhostProject{};
    REQUIRE(assess_native(live, p).ranked.empty());
    auto cfg = inputs();
    const auto original = assess_native(live, review(cfg));
    REQUIRE(original.fab_source);
    REQUIRE(original.supply_source);
    cfg.supply->part_catalog.at("A").stock_qty = 21;
    cfg.fab->standard.min_via_pad_um += .00001;
    auto changed = assess_native(live, review(cfg));
    REQUIRE(changed.supply_source->sha256 != original.supply_source->sha256);
    REQUIRE(changed.fab_source->sha256 != original.fab_source->sha256);
    for (auto ts : {"", "2026-02-30T00:00:00Z", "0000-12-31T00:00:00Z", "2026-12-30T10:00:01Z"}) {
        cfg.fab->snapshot_timestamp_utc = cfg.supply->snapshot_timestamp_utc = ts;
        auto r = assess_native(live, review(cfg));
        REQUIRE(r.fab == cost_cliff::Status::Unassessed);
        REQUIRE(r.supply == cost_cliff::Status::Unassessed);
        REQUIRE_FALSE(r.fab_source);
        REQUIRE_FALSE(r.supply_source);
        REQUIRE(r.ranked.empty());
    }
    cfg = inputs();
    cfg.fab.reset();
    cfg.supply.reset();
    REQUIRE(assess_native(live, review(cfg)).ranked.empty());
    cfg = inputs();
    cfg.supply->part_catalog.at("OLD").package = "wrong";
    REQUIRE_FALSE(assess_native(live, review(cfg)).supply_source);
    cfg = inputs();
    cfg.stale_days = 0;
    REQUIRE(assess_native(live, review(cfg)).warnings.size() == 2);
}

TEST_CASE("827 solver evidence and local quotes must still match at Accept", "[cost]") {
    auto live = board(Tier::Supply);
    const auto original = live;
    const auto cfg = inputs();
    const auto p = review(cfg);
    auto report = assess_native(live, p);
    REQUIRE(report.ranked.front().remediation);
    const auto edit = report.ranked.front().remediation->ghost_edit<GhostEdit, GhostDomain>(live);
    REQUIRE(edit);
    ReviewLedger ledger;
    for (auto bad : {Limits{2, 1, .5, 90}, Limits{4, .1, .5, 90}, Limits{4, 1, .0001, 90},
                     Limits{4, 1, .5, 30}, Limits{}}) {
        auto changed = cfg;
        changed.limits = bad;
        auto unsafe = review(changed);
        const auto blocked = assess_native(live, unsafe);
        REQUIRE_FALSE(blocked.ranked.front().remediation);
        REQUIRE_FALSE(blocked.ranked.front().after);
        REQUIRE(blocked.ranked.front().alternate.empty());
        auto g = AutoFix::preview_edit(live, *edit, unsafe, turn(live), ledger);
        REQUIRE_FALSE(g.can_accept());
        REQUIRE_FALSE(g.accept(live, unsafe, "Lee"));
        auto safe = AutoFix::preview_edit(live, *edit, p, turn(live), ledger);
        REQUIRE(safe.can_accept());
        REQUIRE_FALSE(safe.accept(live, unsafe, "Lee"));
        REQUIRE(live == original);
    }
    auto changed = cfg;
    changed.supply->part_catalog.at("A").stock_qty = 21;
    auto g = AutoFix::preview_edit(live, *edit, p, turn(live), ledger);
    REQUIRE_FALSE(g.accept(live, review(changed), "Lee"));
    changed.supply->part_catalog.at("A").max_temp_c = 99;
    REQUIRE_FALSE(AutoFix::preview_edit(live, *edit, review(changed), turn(live), ledger).can_accept());
    auto forged = *edit;
    forged.replacement += " ";
    REQUIRE_FALSE(AutoFix::preview_edit(live, forged, p, turn(live), ledger).can_accept());
    auto missing = p;
    missing.models = [&](const GhostDesign& d) {
        auto model = p.models(d);
        if (d != live) model.peak_amps.reset();
        return model;
    };
    REQUIRE_FALSE(assess_native(live, missing).ranked.front().remediation);
    REQUIRE(live == original);
}

TEST_CASE("827 a pad collision on the other side blocks the cost edit", "[cost]") {
    auto live = board(Tier::SecondSide);
    live.pcb = replace(live.pcb, "(at 12 10)", "(at 4.85 5)");
    const auto p = review(inputs());
    auto report = assess_native(live, p);
    REQUIRE(report.ranked.size() == 1);
    REQUIRE_FALSE(report.ranked.front().remediation);
    REQUIRE_FALSE(report.warnings.empty());
    auto collision = replace(live.pcb, R"("C"(layer "B.Cu"))", R"("C"(layer "F.Cu"))");
    collision = replace(collision, R"((layers "B.Cu"))", R"((layers "F.Cu"))");
    ReviewLedger ledger;
    auto g = AutoFix::preview_edit(live, {GhostDomain::Placement, live.sha256(), collision}, p, turn(live), ledger);
    REQUIRE(g.delta().drc_after > g.delta().drc_before);
    REQUIRE_FALSE(g.can_accept());
    REQUIRE_FALSE(g.accept(live, p, "Lee"));
}

TEST_CASE("827 native eligibility includes each supply trigger and mechanical via class", "[cost]") {
    auto cfg = inputs();
    auto& old = cfg.supply->part_catalog.at("OLD");
    old.lifecycle_status = Lifecycle::Active;
    for (int i = 0; i < 3; ++i) {
        auto part = old;
        if (i == 0) old.stock_qty = 0;
        if (i == 1) old.lifecycle_status = Lifecycle::NRND;
        if (i == 2) old.basic_vs_extended = Library::Extended;
        const auto report = assess_native(board(Tier::Supply), review(cfg));
        REQUIRE(report.ranked.size() == 1);
        REQUIRE(report.ranked.front().remediation);
        old = part;
    }
    for (auto type : {"blind", "buried", ""}) {
        auto live = board(Tier::HDI);
        live.pcb = replace(live.pcb, "via micro", std::string("via ") + type);
        auto report = assess_native(live, review(cfg));
        REQUIRE(report.ranked.size() == 1);
        REQUIRE(report.ranked.front().remediation);
    }
}
} // namespace

namespace {
TEST_CASE("827 the native audit checks pad spacing and the drill schedule", "[cost]") {
    auto cfg = inputs();
    auto& f = *cfg.fab;
    auto live = board(Tier::FinePitch);
    live.pcb.insert(live.pcb.size() - 1, R"((footprint "C"(layer "F.Cu")(at 7 5.37)
(property "Reference" "C3")(pad "1" smd rect(at 0 0)(size 0.4 0.4)(layers "F.Cu")(net "N"))))");
    const auto blocked = assess_native(live, review(cfg));
    REQUIRE(blocked.ranked.size() == 1);
    REQUIRE(blocked.ranked.front().objects.size() == 3);
    REQUIRE_FALSE(blocked.ranked.front().remediation);
    live.pcb = replace(live.pcb, "5.37", "5.38");
    const auto marginal = assess_native(live, review(cfg));
    REQUIRE(marginal.ranked.front().objects.size() == 1);
    REQUIRE_FALSE(marginal.ranked.front().remediation);

    live = board(Tier::HDI);
    live.pcb = replace(live.pcb, "via micro", "via");
    live.pcb = replace(live.pcb, R"((layers "F.Cu" "In1.Cu"))", R"((layers "F.Cu" "B.Cu"))");
    live.pcb = replace(live.pcb, "(size 0.25)(drill 0.1)", "(size 0.5)(drill 0.3)");
    f.standard.small_via_mid_drill_max_um = 300;
    f.standard.small_via_mid_pad_min_um = 650;
    auto report = assess_native(live, review(cfg));
    REQUIRE(report.ranked.size() == 1);
    REQUIRE(report.ranked.front().objects.front().metric == "pad_mm");
    REQUIRE(report.ranked.front().remediation);
    f.standard.small_via_drill_surcharge_um = 350;
    report = assess_native(live, review(cfg));
    REQUIRE(report.ranked.front().remediation);
    REQUIRE(read_kicad_pcb(report.ranked.front().remediation->after.pcb).vias.front().drill_um == 400);
    f.standard.min_via_pad_um = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_FALSE(assess_native(live, review(cfg)).fab_source);
}

TEST_CASE("827 incomplete native input cannot release a proposal", "[cost]") {
    auto cfg = inputs();
    auto live = board(Tier::Supply);
    auto p = review(cfg);
    p.models = [](const GhostDesign& d) {
        return GhostModels{d.sha256(), "V1 out 0 3\nR1 out 0 10k\n.op\n.probe out\n", {{"R2", .001}}, .2};
    };
    REQUIRE_FALSE(assess_native(live, p).ranked.front().remediation);
    p = review(cfg);
    p.min_voltage = 3.1;
    REQUIRE_FALSE(assess_native(live, p).ranked.front().remediation);
    p = review(cfg);
    live.pcb = replace(live.pcb, R"((property "MPN" "OLD"))",
                       R"((property "MPN" "OLD")(property "Manufacturer Part Number" "OLD"))");
    REQUIRE_FALSE(assess_native(live, p).ranked.front().remediation);
    live.pcb = "invalid";
    REQUIRE_FALSE(assess_native(live, p).warnings.empty());
    pareto::Board projection;
    projection.pcb = board(Tier::FinePitch).pcb;
    REQUIRE(assess(projection, cfg).ranked.empty());
}
} // namespace

namespace {
TEST_CASE("827 reject a load increase that occurs only on the new revision", "[cost]") {
    const auto p = review(inputs());
    auto live = board(Tier::FinePitch);
    const auto report = assess_native(live, p);
    REQUIRE(report.ranked.front().remediation);
    const auto edit = report.ranked.front().remediation->ghost_edit<GhostEdit, GhostDomain>(live);
    REQUIRE(edit);
    for (int i = 0; i < 4; ++i) {
        auto changed = p;
        changed.models = [&](const GhostDesign& d) {
            auto m = p.models(d);
            if (d != live) {
                if (i == 0) m.peak_amps = 1.1;
                if (i == 1) m.watts["R1"] = .51;
                if (i == 2) m.spice_deck = replace(m.spice_deck, "out 0 3", "out 0 5");
                if (i == 3) m.peak_amps = std::numeric_limits<double>::infinity();
            }
            return m;
        };
        ReviewLedger ledger;
        auto g = AutoFix::preview_edit(live, *edit, changed, turn(live), ledger);
        REQUIRE_FALSE(g.can_accept());
        REQUIRE_FALSE(g.accept(live, changed, "Lee"));
        REQUIRE_FALSE(assess_native(live, changed).ranked.front().remediation);
    }
}

TEST_CASE("827 repeat the same offline review on one and four threads", "[cost]") {
    auto cfg = inputs();
    cfg.fab->standard.sources.push_back({"min_track_width", "local", "2026-12-28", "four layers", true});
    cfg.fab->standard.unconfirmed_limits.insert("min_plated_slot_width");
    const auto p = review(cfg);
    const auto run = [&](Tier tier) {
        auto live = board(tier);
        auto r = assess_native(live, p);
        const auto& c = r.ranked.at(0);
        return c.verification.value().json() + c.remediation.value().after.pcb;
    };
    std::map<Tier, std::string> expected;
    for (auto tier : {Tier::SecondSide, Tier::FinePitch, Tier::HDI, Tier::Supply})
        expected[tier] = run(tier);
    for (int i = 0; i < 3; ++i) {
        std::map<Tier, std::future<std::string>> pending;
        for (const auto& entry : expected)
            pending.emplace(entry.first, std::async(std::launch::async, run, entry.first));
        for (auto& [tier, result] : pending) REQUIRE(result.get() == expected.at(tier));
    }
}

TEST_CASE("Apply the shop tariff to the exact native copies before approval", "[cost][shop989]") {
    auto cfg = inputs();
    auto request = std::make_shared<ShopRequest>();
    cfg.shop = request;
    using enum Measure;
    request->tariff = ShopTariff{"shop", cfg.reference_timestamp_utc, "ENIG", cfg.order_quantity,
        {{CopperLayers, {4, {{"four", 2, 500}}}}, {DrillTools, {2, {{"tool", 1, 120}}}},
         {DrillHits, {2, {}}}, {FinishUm2, {10000, {}}}, {SlotClasses, {0, {}}}}};
    request->measure = [](const pareto::Board& copy) {
        const auto pcb = read_kicad_pcb(copy.pcb);
        ShopFeatures result{"ENIG", {}, {{"pad", 100}}, {}, pcb.copper_layer_names()};
        if (!pcb.vias.empty()) {
            result.drills.push_back({"datum", 300});
            result.drills.push_back({"via", static_cast<unsigned>(pcb.vias.front().drill_um)});
        }
        return result;
    };
    request->quote = {{"four", 500}, {"tool", 120}};
    auto r = assess_native(board(Tier::HDI), review(cfg));
    REQUIRE(r.shop_price);
    REQUIRE(r.ranked.size() == 1);
    REQUIRE(r.ranked[0].verification);
    CHECK(r.ranked[0].savings_cents == 120);
    CHECK(r.ranked[0].after->cents == 500);
    CHECK(r.ranked[0].verification->before.at("cost/order_cents") == 620);
    request->quote.pop_back();
    CHECK(assess_native(board(Tier::HDI), review(cfg)).ranked.empty());
    CHECK(assess_native(board(Tier::FinePitch), review(cfg)).ranked.empty());
    auto supply = assess_native(board(Tier::Supply), review(cfg));
    REQUIRE(supply.ranked.size() == 1);
    REQUIRE(supply.ranked[0].verification);
    CHECK(supply.ranked[0].savings_cents == 550);
    CHECK(supply.ranked[0].verification->before.contains("cost/shop/" + supply.fab_source->sha256));
}
} // namespace
