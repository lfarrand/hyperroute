// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_cost_cliff_optimizer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <string_view>
#include <tuple>

namespace kr::cost_cliff {
namespace {
using namespace pareto;
using enum Tier;
using Findings = std::map<Tier, std::vector<Offender>>;
using Ids = std::vector<std::string>;

bool assembly(const Object& o) {
    return o.kind == Kind::Part || o.kind == Kind::Passive || o.kind == Kind::IC;
}
Offender at(const Board& b, const std::string& id, std::string metric, double actual, double limit) {
    if (id.empty()) return {"board", {}, {}, {}, 0, 0, metric, actual, limit};
    const auto& o = b.objects.at(id);
    return {id, o.refdes, o.net, o.layer, o.x_mm, o.y_mm, metric, actual, limit};
}

bool usable(const FabProfile& f, int layers) {
    const auto& s = f.standard;
    if (f.tariffs.empty() || (s.expected_copper_layers && s.expected_copper_layers != layers)) return false;
    auto positive = [](double n) { return std::isfinite(n) && n > 0; };
    for (const auto& [tier, price] : f.tariffs) {
        if (price.cents < 0 || price.setup_cents < 0 || price.days < 0 || price.days > 1000000)
            return false;
        switch (tier) {
        case FinePitch:
            if (!positive(s.min_track_width_um) || !positive(s.min_copper_spacing_um)) return false;
            break;
        case ExtraTools:
        case NonstandardDrill:
        case HDI:
            if (!positive(s.min_via_drill_um) || (tier == ExtraTools && !f.included_tools) ||
                (tier == NonstandardDrill && f.standard_drills_mm.empty()) ||
                !std::ranges::all_of(f.standard_drills_mm, positive)) return false;
            break;
        case Panel:
            if (!positive(f.panel_width_mm) || !positive(f.panel_height_mm) || !f.included_panels) return false;
            break;
        case Layers: if (!f.included_layers) return false; break;
        case Area: if (!positive(f.included_area_mm2)) return false; break;
        case Supply: return false;
        default: break;
        }
    }
    return true;
}

Findings detect(const Board& b, const FabProfile& f, unsigned qty) {
    Findings findings;
    auto add = [&](Tier t, const std::string& id, const std::string& metric, double actual, double limit) {
        if (f.tariffs.contains(t)) findings[t].push_back(at(b, id, metric, actual, limit));
    };
    Ids front, back, vias, fingers;
    std::set<double> sizes;
    const double width = f.standard.min_track_width_um / 1000;
    const double space = f.standard.min_copper_spacing_um / 1000;
    const double drill = f.standard.min_via_drill_um / 1000;
    for (auto it = b.objects.begin(); it != b.objects.end(); ++it) {
        const auto& [id, o] = *it;
        if (assembly(o) && o.surface_mount) {
            if (o.layer == "F.Cu") front.push_back(id);
            if (o.layer == "B.Cu") back.push_back(id);
        }
        if (o.kind == Kind::Finger) fingers.push_back(id);
        if (o.kind == Kind::Track && o.width_mm < width)
            add(FinePitch, id, "width_mm", o.width_mm, width);
        if (o.kind == Kind::Via) {
            if (o.drill != Drill::Mechanical)
                add(HDI, id, o.drill == Drill::Microvia ? "microvia_drill_mm" : "blind_buried_drill_mm",
                    o.drill_mm, drill);
            else {
                if (o.drill_mm < drill) add(HDI, id, "drill_mm", o.drill_mm, drill);
                if (!f.standard_drills_mm.empty() && !f.standard_drills_mm.contains(o.drill_mm)) {
                    auto next = f.standard_drills_mm.lower_bound(std::max(drill, o.drill_mm));
                    const double limit = next == f.standard_drills_mm.end() ? *f.standard_drills_mm.rbegin() : *next;
                    add(NonstandardDrill, id, "drill_mm", o.drill_mm, limit);
                }
                sizes.insert(o.drill_mm);
                vias.push_back(id);
            }
        }
        if (!f.tariffs.contains(FinePitch) || assembly(o)) continue;
        for (auto j = b.objects.begin(); j != it; ++j) {
            if (assembly(j->second)) continue;
            const double gap = gap_mm(o, j->second);
            if (gap + 1e-12 < space) {
                add(FinePitch, id, "gap_mm", gap, space);
                add(FinePitch, j->first, "gap_mm", gap, space);
            }
        }
    }
    if (!front.empty() && !back.empty()) {
        const auto& minority = front.size() < back.size() ? front : back;
        for (const auto& id : minority) add(SecondSide, id, "opposite_side_parts", static_cast<double>(minority.size()), 0);
    }
    if (sizes.size() > f.included_tools)
        for (const auto& id : vias) add(ExtraTools, id, "tools", static_cast<double>(sizes.size()), f.included_tools);
    if (b.enig && fingers.empty()) add(GoldFinish, "", "enig", 1, 0);
    for (const auto& id : fingers) add(GoldFinish, id, "gold_finger", 1, 0);
    if (unsigned(b.layers) > f.included_layers) add(Layers, "", "layers", b.layers, f.included_layers);
    const double area = b.width_mm * b.height_mm;
    if (area > f.included_area_mm2) add(Area, "", "area_mm2", area, f.included_area_mm2);
    if (f.tariffs.contains(Panel)) {
        auto capacity = [&](double w, double h) {
            return std::floor(f.panel_width_mm / w) * std::floor(f.panel_height_mm / h);
        };
        const double count = std::max(capacity(b.width_mm, b.height_mm), capacity(b.height_mm, b.width_mm));
        if (!count) add(Panel, "", "boards_per_panel", 0, 1);
        else if (std::ceil(qty / count) > f.included_panels)
            add(Panel, "", "panels", std::ceil(qty / count), f.included_panels);
    }
    return findings;
}

bool repair(Board& b, Tier t, const std::vector<Offender>& objects, const FabProfile& f) {
    if (t == GoldFinish && b.enig && !b.finish_required && objects.front().metric == "enig") {
        b.enig = false;
        return true;
    }
    // When all holes are already standard, merge the smallest tool into
    // the next larger one until the included count is met. Only grow holes.
    std::set<double> keep;
    if (t == ExtraTools) {
        for (const auto& offender : objects) keep.insert(b.objects.at(offender.id).drill_mm);
        while (keep.size() > f.included_tools) keep.erase(keep.begin());
    }
    for (const auto& offender : objects) {
        if (!b.objects.contains(offender.id)) return false;
        auto& o = b.objects.at(offender.id);
        if (keep.contains(o.drill_mm)) continue;
        if (o.locked) return false;
        if (t == SecondSide && o.kind == Kind::Passive) {
            o.layer = o.layer == "B.Cu" ? "F.Cu" : "B.Cu";
        } else if (t == FinePitch && offender.metric == "width_mm") {
            o.width_mm = offender.threshold;
        } else if (t == HDI || t == NonstandardDrill || t == ExtraTools) {
            // Never reduce hole or annular ring. No smaller current path.
            double hole = std::max(o.drill_mm, f.standard.min_via_drill_um / 1000);
            if (!keep.empty()) hole = std::max(hole, *keep.begin());
            if (!f.standard_drills_mm.empty()) {
                auto size = f.standard_drills_mm.lower_bound(hole);
                if (size == f.standard_drills_mm.end()) return false;
                hole = *size;
            }
            const double ring = std::max((o.width_mm - o.drill_mm) / 2,
                                       f.standard.min_via_annular_ring_um.value_or(0) / 1000);
            o.width_mm = std::max(hole + 2 * ring, f.standard.min_via_pad_um / 1000);
            o.drill_mm = hole;
            o.drill = Drill::Mechanical;
            o.layer = "*.Cu";
        } else return false;
    }
    return true;
}

void savings(Cliff& c, std::int64_t cents, std::int64_t setup, int days) {
    c.dollar_delta_usd = (cents + setup) / 100.0;
    c.setup_fee_delta_usd = setup / 100.0;
    c.lead_time_days_delta = days;
    c.priced = true;
}

void fabricate(Report& report, const Board& b, const Config& cfg) {
    const auto& f = *cfg.fab;
    const auto before = detect(b, f, cfg.order_quantity);
    for (const auto& [tier, objects] : before) {
        Cliff c{};
        c.tier = tier;
        c.objects = objects;
        const auto price = f.tariffs.at(tier);
        savings(c, price.cents, price.setup_cents, price.days);
        Board trial = b;
        if (repair(trial, tier, objects, f)) {
            const auto after = detect(trial, f, cfg.order_quantity);
            // Reprice the entire order. Widening a stub can cross the spacing
            // threshold, and a new mechanical tool can introduce another fee.
            std::int64_t cents = 0, setup = 0;
            int days = 0;
            for (const auto& [key, charge] : f.tariffs) {
                int sign = int(before.contains(key)) - int(after.contains(key));
                cents += sign * charge.cents;
                setup += sign * charge.setup_cents;
                days += sign * charge.days;
            }
            if (!after.contains(tier) && cents + setup >= 0 && (days > 0 || cents + setup > 0)) {
                c.remediation = preview(b, trial, cfg.engines);
                if (c.remediation) savings(c, cents, setup, days);
            }
        }
        report.ranked.push_back(std::move(c));
    }
    report.fab = Status::Assessed;
}

std::optional<std::chrono::sys_seconds> timestamp(const std::string& s) {
    using namespace std::chrono;
    constexpr std::string_view format = "0000-00-00T00:00:00Z";
    if (s.size() != format.size()) return {};
    for (unsigned i = 0; i < format.size(); ++i)
        if (format[i] == '0' ? s[i] < '0' || s[i] > '9' : s[i] != format[i]) return {};
    auto n = [&](int i, int len = 2) { return std::stoi(s.substr(i, len)); };
    year_month_day date{year{n(0, 4)}, month{unsigned(n(5))}, day{unsigned(n(8))}};
    if (!date.ok() || n(11) >= 24 || n(14) >= 60 || n(17) >= 60) return {};
    return sys_days{date} + hours{n(11)} + minutes{n(14)} + seconds{n(17)};
}

bool qualified(const CatalogPart& a, const CatalogPart& b) {
    return b.lifecycle_status == Lifecycle::Active && b.basic_vs_extended == Library::Basic &&
           !a.package.empty() && a.package == b.package && !a.pinout.empty() && a.pinout == b.pinout &&
           !a.function_value.empty() && a.function_value == b.function_value &&
           a.volts > 0 && a.amps > 0 && a.watts > 0 &&
           b.volts >= a.volts && b.amps >= a.amps && b.watts >= a.watts &&
           std::isfinite(b.volts + b.amps + b.watts);
}

void source(Report& report, const Board& b, const Config& cfg) {
    const auto& snapshot = *cfg.supply;
    const auto& catalog = snapshot.part_catalog;
    auto then = timestamp(snapshot.snapshot_timestamp_utc), now = timestamp(cfg.reference_timestamp_utc);
    if (!then || !now || *then > *now || catalog.empty()) return;
    if ((*now - *then).count() > 86400LL * cfg.stale_days)
        report.warnings.push_back("Stale local supply snapshot: " + snapshot.snapshot_timestamp_utc);

    std::map<std::string, Ids> groups;
    for (const auto& [id, o] : b.objects) {
        if (!assembly(o)) continue;
        if (o.mpn.empty() || !catalog.contains(o.mpn)) return;
        groups[o.mpn].push_back(id);
    }
    auto demand = [&](const Ids& ids) { return std::uint64_t(ids.size()) * cfg.order_quantity; };
    for (const auto& [mpn, part] : catalog)
        if (mpn.empty() || !part.unit_price_cents || !part.setup_cents || !part.lead_days ||
            !part.stock_qty || *part.unit_price_cents < 0 || *part.setup_cents < 0 || *part.lead_days < 0)
            return;
    for (const auto& [mpn, ids] : groups) {
        const auto& a = catalog.at(mpn);
        auto qty = demand(ids);
        bool shortfall = *a.stock_qty < qty;
        if (!shortfall && a.lifecycle_status == Lifecycle::Active && a.basic_vs_extended == Library::Basic)
            continue;
        Cliff c{};
        c.tier = Supply;
        c.mpn = mpn;
        bool locked = false;
        for (const auto& id : ids) {
            locked |= b.objects.at(id).locked;
            if (shortfall) c.objects.push_back(at(b, id, "stock_qty", static_cast<double>(*a.stock_qty), static_cast<double>(qty)));
            if (a.lifecycle_status != Lifecycle::Active)
                c.objects.push_back(at(b, id, a.lifecycle_status == Lifecycle::NRND ? "nrnd" : "obsolete", 1, 0));
            if (a.basic_vs_extended == Library::Extended) c.objects.push_back(at(b, id, "extended", 1, 0));
        }
        std::int64_t best = -1;
        for (const auto& name : a.pin_compatible_alternates) {
            if (locked || name == mpn || !catalog.contains(name)) continue;
            const auto& alt = catalog.at(name);
            auto extra = groups.contains(name) ? demand(groups.at(name)) : 0;
            if (!qualified(a, alt) || *alt.stock_qty < qty + extra) continue;
            const int setup = *a.setup_cents - (extra ? 0 : *alt.setup_cents);
            const int price = *a.unit_price_cents - *alt.unit_price_cents;
            // Keep cents exact even at the largest representable order.
            constexpr auto max_cents = (1ULL << 53) - 1 - std::numeric_limits<int>::max();
            if (qty > max_cents / std::max(1, std::abs(price))) continue;
            auto cents = std::int64_t(qty) * price;
            int days = *a.lead_days - *alt.lead_days;
            if (cents + setup < 0 || cents + setup < best ||
                (cents + setup == best && days <= c.lead_time_days_delta)) continue;
            auto trial = b;
            for (const auto& id : ids) trial.objects.at(id).mpn = name;
            auto diff = preview(b, trial, cfg.engines);
            if (!diff) continue;
            best = cents + setup;
            savings(c, cents, setup, days);
            c.alternate = name;
            c.remediation = std::move(diff);
        }
        report.ranked.push_back(std::move(c));
    }
    report.supply = Status::Assessed;
}
} // namespace

Report assess(const pareto::Board& board, const Config& cfg) {
    const auto base = board;
    Report report;
    if (!cfg.order_quantity || !evaluate(base, cfg.engines)) return report;
    if (cfg.fab && usable(*cfg.fab, base.layers)) fabricate(report, base, cfg);
    if (cfg.supply) source(report, base, cfg);
    std::stable_sort(report.ranked.begin(), report.ranked.end(), [](const Cliff& a, const Cliff& b) {
        return std::tie(a.dollar_delta_usd, a.lead_time_days_delta) >
               std::tie(b.dollar_delta_usd, b.lead_time_days_delta);
    });
    return report;
}
} // namespace kr::cost_cliff
