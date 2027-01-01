// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_cost_cliff_optimizer.hpp"
#include "kr/ai_pareto_explorer.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::pareto;
using namespace kr::cost_cliff;

Board blank() {
    Board b;
    b.width_mm = 100;
    b.height_mm = 80;
    b.clearance_mm = 0.1;
    b.context = std::string("variant\0rules", 13);
    return b;
}
Object item(Kind kind, double x, double y, double w = 1) {
    Object o;
    o.kind = kind;
    o.x_mm = x;
    o.y_mm = o.end_y_mm = y;
    o.end_x_mm = x + 1;
    o.width_mm = w;
    o.net = "VCC";
    if (kind == Kind::Via || kind == Kind::StitchSite) o.drill_mm = 0.3;
    return o;
}
Board fixture(double y = 10) {
    auto b = blank();
    auto& a = b.objects;
    a["U1"] = item(Kind::IC, 10, y, 2);
    a["U1"].rotation_deg = 80;
    a["C1"] = item(Kind::Passive, 22, y);
    a["C1"].decoupler = true;
    a["C1"].end_x_mm = 12;
    a["S1"] = item(Kind::StitchSite, 32, y);
    a["S1"].net = "GND";
    a["P1"] = item(Kind::Track, 42, y, 0.12);
    a["P1"].current_a = 4;
    a["P1"].power = true;
    a["O1"] = item(Kind::Open, 52, y, 0.25);
    return b;
}

TEST_CASE("824 all goals use bounded private copies and a stable non-dominated gallery") {
    for (auto b : {fixture(), fixture(60)}) {
        auto bytes = b.bytes();
        Engines engines{{}, 0.25, 0.1};
        for (auto goal : {Goal::BalancedPareto, Goal::CloseRemainingOpens,
                          Goal::OptimizePowerAndEmc, Goal::ReduceThermalHotspots}) {
            auto g = explore(b, {25, 100, goal}, engines);
            auto again = explore(b, {25, 100, goal}, engines);
            REQUIRE(g.before_sha256 == kr::input_sha256(bytes));
            REQUIRE(g.before_sha256 == g.after_sha256);
            REQUIRE(bytes == b.bytes());
            REQUIRE(g.steps == 16);
            REQUIRE(g.expansions == g.steps);
            REQUIRE(g.front.size() >= 2);
            REQUIRE(g.front.size() == again.front.size());
            REQUIRE(std::ranges::is_sorted(g.front, {}, &Candidate::id));
            for (std::size_t i = 0; i < g.front.size(); ++i) {
                const auto& c = g.front[i];
                REQUIRE(c.id == again.front[i].id);
                REQUIRE(c.diff.after.bytes() == again.front[i].diff.after.bytes());
                REQUIRE(c.steps.size() >= 2);
                REQUIRE(c.diff.baseline == evaluate(b, engines)->score);
                REQUIRE(c.diff.result == evaluate(c.diff.after, engines)->score);
                REQUIRE(c.diff.delta.drc_violations == 0);
                REQUIRE(c.diff.delta.est_cost_usd == c.diff.result.est_cost_usd - c.diff.baseline.est_cost_usd);
                REQUIRE(c.diff.delta.max_temp_c == c.diff.result.max_temp_c - c.diff.baseline.max_temp_c);
                for (const auto& other : g.front) REQUIRE_FALSE(dominates(other.diff.result, c.diff.result));
            }
            const auto& all = g.front.front();
            REQUIRE(all.id == "path-0");
            REQUIRE(all.steps.size() == 5);
            REQUIRE(all.diff.delta.unrouted_opens == -1);
            REQUIRE(all.diff.delta.via_count == 1);
            REQUIRE(all.diff.delta.wirelength_mm == 1);
            REQUIRE(all.diff.delta.max_temp_c < 0);
            REQUIRE(all.diff.delta.emc_risk_score < 0);
            REQUIRE(all.diff.after.objects.at("U1").rotation_deg == 90);
            REQUIRE(all.diff.after.objects.at("C1").x_mm == 17);
            REQUIRE(all.diff.after.objects.at("P1").width_mm == 0.24);
        }
    }
}

TEST_CASE("824 proposals and expansion accounting stop at independent exact limits") {
    auto b = fixture();
    for (unsigned steps : {0u, 1u, 8u, 30u}) {
        for (unsigned nodes : {0u, 1u, 5u, 12u, 100u}) {
            auto g = explore(b, {steps, nodes});
            REQUIRE(g.steps == std::min({steps, nodes, 16u}));
            REQUIRE(g.expansions == g.steps);
        }
    }
    unsigned calls = 0;
    auto search = [&](Board& copy, Action, Budget& budget) {
        REQUIRE(&copy != &b);
        ++calls;
        for (int i = 0; i < 3; ++i)
            if (!budget.expand()) return false;
        copy.objects.at("O1").kind = Kind::Track;
        return true;
    };
    auto g = explore(b, {22, 9}, {}, search);
    REQUIRE(calls == 3);
    REQUIRE(g.steps == 3);
    REQUIRE(g.expansions == 9);
    REQUIRE(g.front.size() == 1);
    REQUIRE(b.objects.at("O1").kind == Kind::Open);
    b.objects.at("O1").locked = true;
    REQUIRE(explore(b, {1, 4}, {}, search).front.empty());
}

TEST_CASE("824 a new violation kills the whole path immediately, even with equal total DRC") {
    auto b = fixture();
    for (bool dirty : {false, true}) {
        Engines e;
        e.verify = [&](const Board& copy) {
            REQUIRE(&copy != &b);
            auto v = *evaluate(copy);
            if (copy.objects.at("S1").kind == Kind::Via) v.violations.insert("new short");
            else if (dirty) v.violations.insert("old short");
            v.score.drc_violations = int(v.violations.size());
            return v;
        };
        auto g = explore(b, {}, e);
        REQUIRE(g.pruned_drc_regressions == 2);
        REQUIRE(g.steps < 16);
        REQUIRE_FALSE(g.front.empty());
        for (const auto& path : g.front) {
            REQUIRE(path.diff.after.objects.at("S1").kind == Kind::StitchSite);
            REQUIRE(path.diff.delta.drc_violations == 0);
        }
    }
    b.objects.at("S1").x_mm = 10;
    REQUIRE(explore(b).pruned_drc_regressions == 2);
    b.objects.at("P1").width_mm = 0;
    REQUIRE(explore(b).front.empty());
}

TEST_CASE("824 exact ties retain canonical IDs and later dominance removes earlier paths") {
    auto b = fixture();
    Engines e;
    e.verify = [](const Board& copy) {
        auto x = copy.objects.at("U1").x_mm;
        Evidence v;
        v.score.unrouted_opens = x == 10 ? 4 : x == 11 ? 2 : 1;
        v.score.emc_risk_score = x == 15 ? 5 : 1;
        return v;
    };
    int index = 0;
    auto g = explore(b, {5, 5}, e, [&](Board& trial, Action, Budget&) {
        trial.objects.at("U1").x_mm += ++index;
        return true;
    });
    REQUIRE(g.front.size() == 3);
    REQUIRE(g.front[0].id == "path-1");
    REQUIRE(g.front[1].id == "path-2");
    REQUIRE(g.front[2].id == "path-3");
}

TEST_CASE("824 approval rechecks evidence, refuses stale and modified revisions and undoes once") {
    auto b = fixture();
    b.pcb = "(board)\n";
    const auto original = b.bytes();
    REQUIRE_FALSE(evaluate(b));
    bool reject = false;
    Engines e;
    e.verify = [&](const Board& copy) {
        auto projected = copy;
        projected.pcb.clear();
        auto v = *evaluate(projected);
        if (reject && copy.objects.at("O1").kind == Kind::Track) ++v.score.drc_violations;
        return v;
    };
    REQUIRE(explore(b, {}, e).front.empty());
    bool changed_writer = false;
    e.materialize = [&](const Board& base, const Board& copy) {
        REQUIRE(&base != &b);
        REQUIRE(&copy != &b);
        return base.pcb + copy.sha256() + (changed_writer ? "different" : "");
    };
    auto g = explore(b, {}, e);
    REQUIRE_FALSE(g.front.empty());
    auto c = g.front.front();
    reject = true;
    REQUIRE_FALSE(apply(b, c));
    reject = false;
    changed_writer = true;
    REQUIRE_FALSE(apply(b, c));
    changed_writer = false;
    auto tampered = c;
    tampered.diff.after.context += "other";
    REQUIRE_FALSE(apply(b, tampered));
    b.context.push_back('x');
    REQUIRE_FALSE(apply(b, c));
    b.context.pop_back();
    REQUIRE(b.bytes() == original);
    auto undo = apply(b, c);
    REQUIRE(undo);
    REQUIRE(b.bytes() == c.diff.after.bytes());
    b.pcb += " ";
    REQUIRE_FALSE(undo->restore(b));
    b.pcb.pop_back();
    REQUIRE(undo->restore(b));
    REQUIRE(b.bytes() == original);
    REQUIRE(b.sha256() == g.before_sha256);
    REQUIRE_FALSE(undo->restore(b));

    struct Design {
        std::string pcb;
        std::string sha256() const { return kr::input_sha256(pcb); }
    };
    enum class Domain { Copper, Placement };
    struct Edit { Domain domain; std::string base_sha256, replacement; };
    Design d{b.pcb};
    auto edit = c.diff.ghost_edit<Edit, Domain>(d);
    REQUIRE(edit);
    REQUIRE(edit->base_sha256 == d.sha256());
    REQUIRE(edit->domain == Domain::Placement);
    REQUIRE(edit->replacement == c.diff.after.pcb);
    d.pcb.clear();
    REQUIRE_FALSE(c.diff.ghost_edit<Edit, Domain>(d));
}

Config profile() {
    Config cfg;
    auto& f = cfg.fab.emplace();
    cfg.reference_timestamp_utc = "2026-12-30T09:00:00Z";
    f.snapshot_timestamp_utc = cfg.reference_timestamp_utc;
    f.standard.min_track_width_um = 127;
    f.standard.min_copper_spacing_um = 127;
    f.standard.min_via_drill_um = 300;
    f.standard.min_via_pad_um = 600;
    f.standard_drills_mm = {0.3, 0.4, 0.5};
    f.included_tools = 2;
    f.tariffs = {{Tier::SecondSide, {125, 2000, 2}}, {Tier::FinePitch, {1000, 0, 2}},
                 {Tier::HDI, {6000, 500, 5}}, {Tier::NonstandardDrill, {200, 0, 1}},
                 {Tier::ExtraTools, {300, 75, 1}}, {Tier::GoldFinish, {400, 0, 1}}};
    return cfg;
}

const Cliff& find(const Report& r, Tier t) {
    auto it = std::ranges::find(r.ranked, t, &Cliff::tier);
    REQUIRE(it != r.ranked.end());
    return *it;
}

TEST_CASE("827 single underside passive, two narrow stubs and microvia rank by exact order savings") {
    auto b = blank();
    for (int i = 0; i < 50; ++i)
        b.objects["U" + std::to_string(i)] = item(Kind::Part, 2 + i, 2, 0.5);
    auto& cap = b.objects["cap"] = item(Kind::Passive, 5, 20);
    cap.layer = "B.Cu";
    cap.refdes = "C1";
    b.objects["stub1"] = item(Kind::Track, 25, 20, 0.0889);
    b.objects["stub2"] = item(Kind::Track, 35, 20, 0.0889);
    auto& via = b.objects["via"] = item(Kind::Via, 45, 20, 0.25);
    via.drill_mm = 0.1;
    via.drill = Drill::Microvia;
    auto original = b.bytes();
    auto r = assess(b, profile());
    REQUIRE(r.fab == Status::Assessed);
    REQUIRE(r.supply == Status::Unassessed);
    REQUIRE(r.ranked.size() == 3);
    REQUIRE(r.ranked.front().tier == Tier::HDI);
    for (const auto& c : r.ranked) {
        REQUIRE(c.remediation);
        REQUIRE(c.remediation->before.bytes() == original);
        REQUIRE(c.remediation->result.drc_violations == 0);
        REQUIRE(c.remediation->delta.drc_violations == 0);
    }
    const auto& h = r.ranked.front();
    REQUIRE(h.dollar_delta_usd == 65);
    REQUIRE(h.lead_time_days_delta == 5);
    const auto& v = h.remediation->after.objects.at("via");
    REQUIRE(v.drill == Drill::Mechanical);
    REQUIRE(v.drill_mm == 0.3);
    REQUIRE(v.width_mm == 0.6);
    const auto& s = r.ranked[1];
    REQUIRE(s.tier == Tier::SecondSide);
    REQUIRE(s.dollar_delta_usd == 21.25);
    REQUIRE(s.setup_fee_delta_usd == 20);
    REQUIRE(s.objects.front().refdes == "C1");
    REQUIRE(s.objects.front().layer == "B.Cu");
    REQUIRE(s.remediation->after.objects.at("cap").layer == "F.Cu");
    const auto& w = r.ranked.back();
    REQUIRE(w.tier == Tier::FinePitch);
    REQUIRE(w.objects.size() == 2);
    REQUIRE(w.objects.front().net == "VCC");
    REQUIRE(w.objects.front().x_mm == 25);
    REQUIRE(w.objects.front().y_mm == 20);
    REQUIRE(w.objects.front().measured == 0.0889);
    REQUIRE(w.objects.front().threshold == 0.127);
    REQUIRE(w.remediation->after.objects.at("stub2").width_mm == 0.127);
    REQUIRE(b.bytes() == original);
}
} // namespace

namespace {
TEST_CASE("827 projected and authoritative DRC and spacing gates veto otherwise cheaper edits") {
    auto b = blank();
    b.objects["A"] = item(Kind::Part, 2, 2);
    auto& p = b.objects["B"] = item(Kind::Passive, 2, 2);
    p.layer = "B.Cu";
    auto cfg = profile();
    auto report = assess(b, cfg);
    REQUIRE_FALSE(find(report, Tier::SecondSide).remediation);
    p.x_mm = 10;
    p.locked = true;
    REQUIRE_FALSE(find(assess(b, cfg), Tier::SecondSide).remediation);
    p.locked = false;
    cfg.engines.verify = [](const Board& copy) {
        Evidence e;
        if (copy.objects.at("B").layer == "F.Cu") {
            e.score.drc_violations = 1;
            e.violations.insert("courtyard");
        }
        return e;
    };
    REQUIRE_FALSE(find(assess(b, cfg), Tier::SecondSide).remediation);
    cfg.engines = {};
    b.objects["trace"] = item(Kind::Track, 20, 10, 0.09);
    auto& edge = b.objects["edge"] = item(Kind::Track, 20, 10.25, 0.14);
    edge.net = "GND";
    REQUIRE_FALSE(find(assess(b, cfg), Tier::FinePitch).remediation);
    edge.y_mm = edge.end_y_mm = 10.23;
    report = assess(b, cfg);
    REQUIRE(find(report, Tier::FinePitch).objects.size() == 3);
    REQUIRE_FALSE(find(report, Tier::FinePitch).remediation);
    auto& micro = b.objects["micro"] = item(Kind::Via, 30, 10, 0.2);
    micro.drill = Drill::BlindBuried;
    micro.drill_mm = 0.1;
    b.objects["blocker"] = item(Kind::Part, 30.8, 10);
    REQUIRE_FALSE(find(assess(b, cfg), Tier::HDI).remediation);
}

TEST_CASE("827 reprice drill changes across tiers and retain mandatory finishes") {
    auto b = blank();
    b.enig = true;
    b.layers = 6;
    auto cfg = profile();
    auto& f = *cfg.fab;
    f.included_tools = 1;
    f.included_layers = 4;
    f.included_area_mm2 = 7000;
    f.included_panels = 1;
    f.panel_width_mm = 80;
    f.panel_height_mm = 200;
    cfg.order_quantity = 5;
    for (auto t : {Tier::Area, Tier::Layers, Tier::Panel}) f.tariffs[t] = {200, 100, 1};
    auto& v = b.objects["v"] = item(Kind::Via, 10, 10);
    v.drill_mm = 0.4;
    auto& m = b.objects["m"] = item(Kind::Via, 15, 10);
    m.drill_mm = 0.2;
    m.drill = Drill::BlindBuried;
    auto r = assess(b, cfg);
    REQUIRE(find(r, Tier::HDI).remediation);
    REQUIRE(find(r, Tier::HDI).dollar_delta_usd == 61.25);
    REQUIRE(find(r, Tier::HDI).setup_fee_delta_usd == 4.25);
    REQUIRE(find(r, Tier::HDI).lead_time_days_delta == 4);
    REQUIRE(find(r, Tier::Panel).objects.front().measured == 3);
    REQUIRE(find(r, Tier::Area).objects.front().measured == 8000);
    REQUIRE(find(r, Tier::Layers).objects.front().measured == 6);
    REQUIRE(find(r, Tier::GoldFinish).remediation);
    REQUIRE_FALSE(find(r, Tier::GoldFinish).remediation->after.enig);
    b.finish_required = true;
    m.drill = Drill::Mechanical;
    m.drill_mm = 0.35;
    r = assess(b, cfg);
    REQUIRE_FALSE(find(r, Tier::GoldFinish).remediation);
    REQUIRE(find(r, Tier::ExtraTools).objects.size() == 2);
    REQUIRE(find(r, Tier::ExtraTools).remediation);
    REQUIRE(find(r, Tier::NonstandardDrill).objects.front().threshold == 0.4);
    REQUIRE(find(r, Tier::NonstandardDrill).remediation);
    REQUIRE(find(r, Tier::NonstandardDrill).dollar_delta_usd == 5.75);
    REQUIRE(find(r, Tier::NonstandardDrill).remediation->after.objects.at("m").drill_mm == 0.4);
    b.objects["finger"] = item(Kind::Finger, 22, 15);
    m.drill_mm = 0.6;
    f.panel_width_mm = 2;
    r = assess(b, cfg);
    REQUIRE_FALSE(find(r, Tier::NonstandardDrill).remediation);
    REQUIRE(find(r, Tier::GoldFinish).objects.front().id == "finger");
    REQUIRE(find(r, Tier::Panel).objects.front().measured == 0);
    m.drill_mm = 0.2;
    REQUIRE(find(assess(b, cfg), Tier::HDI).objects.front().metric == "drill_mm");
}

Config catalog() {
    Config cfg;
    cfg.order_quantity = 10;
    cfg.reference_timestamp_utc = "2026-12-30T09:00:01Z";
    auto& supply = cfg.supply.emplace();
    supply.snapshot_timestamp_utc = "2026-11-30T09:00:00Z";
    auto& parts = supply.part_catalog;
    CatalogPart good;
    good.package = "0603";
    good.pinout = "1+,2-";
    good.function_value = "10uF";
    good.volts = 25;
    good.amps = 2;
    good.watts = 1;
    good.max_temp_c = 85;
    good.unit_price_cents = 13;
    good.setup_cents = 75;
    good.stock_qty = 20;
    good.lead_days = 2;
    parts["safe"] = good;
    auto& old = parts["old"] = good;
    old.unit_price_cents = 50;
    old.stock_qty = 0;
    old.lifecycle_status = Lifecycle::Obsolete;
    old.basic_vs_extended = Library::Extended;
    old.setup_cents = 175;
    old.lead_days = 8;
    old.pin_compatible_alternates = {"old", "missing", "unsafe", "safe", "costly"};
    auto& bad = parts["unsafe"] = good;
    bad.unit_price_cents = 1;
    bad.volts = 16;
    parts["costly"] = good;
    parts["costly"].unit_price_cents = 150;
    return cfg;
}

Board bom() {
    auto b = blank();
    for (int i = 1; i <= 2; ++i) {
        auto ref = "C" + std::to_string(i);
        auto& o = b.objects[ref] = item(Kind::Passive, i * 5, 10);
        o.mpn = "old";
        o.refdes = ref;
    }
    return b;
}

TEST_CASE("827 local catalog verifies each rating, pinout, package, value, lifecycle and cumulative stock") {
    auto b = bom();
    auto cfg = catalog();
    auto& parts = cfg.supply->part_catalog;
    auto r = assess(b, cfg);
    REQUIRE(r.fab == Status::Unassessed);
    REQUIRE(r.supply == Status::Assessed);
    REQUIRE(r.warnings.size() == 1);
    const auto& c = find(r, Tier::Supply);
    REQUIRE(c.priced);
    REQUIRE(c.objects.size() == 6);
    REQUIRE(c.dollar_delta_usd == 8.40);
    REQUIRE(c.setup_fee_delta_usd == 1);
    REQUIRE(c.lead_time_days_delta == 6);
    REQUIRE(c.alternate == "safe");
    REQUIRE(c.remediation);
    REQUIRE(c.remediation->after.objects.at("C1").mpn == "safe");
    REQUIRE(c.remediation->after.objects.at("C2").mpn == "safe");
    REQUIRE(c.remediation->delta.drc_violations == 0);
    REQUIRE(b.objects.at("C2").mpn == "old");
    cfg.reference_timestamp_utc = "2026-12-30T09:00:00Z";
    REQUIRE(assess(b, cfg).warnings.empty());

    auto& alt = parts.at("safe");
    const auto good = alt;
    for (auto rating : {&CatalogPart::volts, &CatalogPart::amps, &CatalogPart::watts, &CatalogPart::max_temp_c}) {
        alt.*rating *= 0.99;
        REQUIRE_FALSE(find(assess(b, cfg), Tier::Supply).remediation);
        alt = good;
    }
    for (auto key : {&CatalogPart::package, &CatalogPart::pinout, &CatalogPart::function_value}) {
        alt.*key += "mismatch";
        REQUIRE_FALSE(find(assess(b, cfg), Tier::Supply).remediation);
        alt = good;
    }
    alt.lifecycle_status = Lifecycle::NRND;
    REQUIRE_FALSE(find(assess(b, cfg), Tier::Supply).priced);
    alt = good;
    auto& existing = b.objects["C3"] = item(Kind::Passive, 21, 10);
    existing.mpn = "safe";
    REQUIRE_FALSE(find(assess(b, cfg), Tier::Supply).remediation);
    alt.stock_qty = 30;
    REQUIRE(find(assess(b, cfg), Tier::Supply).dollar_delta_usd == 9.15);
    parts.at("old").lifecycle_status = Lifecycle::NRND;
    b.objects.at("C2").locked = true;
    REQUIRE_FALSE(find(assess(b, cfg), Tier::Supply).remediation);
}

TEST_CASE("827 incomplete inputs fail closed independently and never consult wall time") {
    auto b = bom();
    auto cfg = profile();
    b.enig = true;
    auto none = assess(b, {});
    REQUIRE(none.fab == Status::Unassessed);
    REQUIRE(none.supply == Status::Unassessed);
    REQUIRE(none.ranked.empty());
    cfg.supply = catalog().supply;
    cfg.reference_timestamp_utc = catalog().reference_timestamp_utc;
    for (auto ts : {"", "2026-11-30", "2026-x1-01T00:00:00Z", "2026-02-29T00:00:00Z",
                    "2026-11-20T24:00:00Z", "2027-01-01T00:00:00Z"}) {
        cfg.supply->snapshot_timestamp_utc = ts;
        auto r = assess(b, cfg);
        REQUIRE(r.fab == Status::Assessed);
        REQUIRE(r.supply == Status::Unassessed);
        REQUIRE(r.ranked.size() == 1);
        REQUIRE(r.ranked.front().tier == Tier::GoldFinish);
    }
    cfg.supply = catalog().supply;
    cfg.fab->standard.min_track_width_um = 0;
    REQUIRE(assess(b, cfg).fab == Status::Unassessed);
    REQUIRE(assess(b, cfg).supply == Status::Assessed);
    cfg.supply->part_catalog.at("old").stock_qty.reset();
    REQUIRE(assess(b, cfg).supply == Status::Unassessed);
    cfg.supply = catalog().supply;
    cfg.supply->part_catalog.at("safe").unit_price_cents.reset();
    REQUIRE(assess(b, cfg).supply == Status::Unassessed);
    cfg.supply = catalog().supply;
    cfg.supply->part_catalog.at("old").unit_price_cents = -1;
    REQUIRE(assess(b, cfg).supply == Status::Unassessed);
    cfg.supply->part_catalog.erase("old");
    REQUIRE(assess(b, cfg).supply == Status::Unassessed);
    cfg.fab = profile().fab;
    cfg.fab->tariffs.at(Tier::HDI).setup_cents = -1;
    REQUIRE(assess(b, cfg).fab == Status::Unassessed);
    cfg.order_quantity = 0;
    REQUIRE(assess(b, cfg).ranked.empty());
}
} // namespace

namespace {
TEST_CASE("824 unsupported actions, incorrect scope and incomplete evidence fail closed") {
    auto b = blank();
    REQUIRE(explore(b).front.empty());
    b = fixture();
    auto change_rules = [](Board& copy, Action, Budget&) {
        copy.clearance_mm = 0;
        return true;
    };
    REQUIRE(explore(b, {}, {}, change_rules).front.empty());
    auto outside = [](Board& copy, Action, Budget&) {
        copy.objects.at("U1").x_mm = 0;
        return true;
    };
    auto g = explore(b, {}, {}, outside);
    REQUIRE(g.pruned_drc_regressions == 5);
    REQUIRE(g.front.empty());
    Engines e;
    e.verify = [](const Board&) { return std::optional<Evidence>{}; };
    REQUIRE(explore(b, {}, e).front.empty());
    e.verify = [](const Board&) {
        Evidence v;
        v.score.max_temp_c = std::numeric_limits<double>::quiet_NaN();
        return v;
    };
    REQUIRE(explore(b, {}, e).front.empty());
    e.verify = [](const Board&) {
        Evidence v;
        v.complete = false;
        return v;
    };
    REQUIRE(explore(b, {}, e).front.empty());
    b.pcb = "native";
    e.verify = [](const Board&) { return Evidence{}; };
    e.materialize = [](const Board& base, const Board&) { return base.pcb; };
    REQUIRE(explore(b, {}, e).front.empty());
    REQUIRE_FALSE(preview(b, b, e));
}
} // namespace

namespace {
TEST_CASE("827 through-hole parts do not trigger a stencil and widening may not worsen an existing short") {
    auto b = blank();
    auto& tht = b.objects["J1"] = item(Kind::Part, 5, 10);
    tht.surface_mount = false;
    tht.layer = "B.Cu";
    b.objects["U1"] = item(Kind::IC, 10, 10);
    auto cfg = profile();
    REQUIRE(assess(b, cfg).ranked.empty());
    b.objects["P"] = item(Kind::Track, 10.6, 10, 0.09);
    auto original = evaluate(b);
    REQUIRE(original->score.drc_violations == 1);
    auto wider = b;
    wider.objects.at("P").width_mm = 0.127;
    REQUIRE(evaluate(wider)->score.drc_violations == 1);
    REQUIRE_FALSE(preview(b, wider));
    REQUIRE_FALSE(find(assess(b, cfg), Tier::FinePitch).remediation);
    b.objects["hole"] = item(Kind::Via, 30, 30, 0.3);
    REQUIRE(evaluate(b)->score.drc_violations == 2);
    b.objects["hole"].drill_mm = 0;
    REQUIRE(evaluate(b)->score.drc_violations == 2);
}
} // namespace
