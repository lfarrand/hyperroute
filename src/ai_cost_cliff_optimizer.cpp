// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "ai_cost_cliff_native.hpp"

#include "kr/input_sha256.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <string_view>
#include <tuple>

namespace kr::cost_cliff {
namespace {
using namespace pareto;
using pareto::Board;
using enum Tier;
using Findings = std::map<Tier, std::vector<Offender>>;
using Ids = std::vector<std::string>;

// Frame each string and sequence. Record the exact binary64 values.
struct Digest {
    std::string bytes;
    void add(std::uint64_t n) {
        for (int i = 0; i < 64; i += 8) bytes.push_back(static_cast<char>((n >> i) & 255));
    }
    void add(const std::string& s) { add(s.size()); bytes += s; }
    void real(double value) { add(std::bit_cast<std::uint64_t>(value)); }
};

Citation cite(const FabProfile& f) {
    Digest d;
    d.add(f.snapshot_timestamp_utc);
    const auto& s = f.standard;
    for (auto str : {&s.id, &s.source, &s.version, &s.layer_scope, &s.effective_date, &s.description,
                     &s.price_disclaimer, &s.via_protection_source}) d.add(*str);
    d.add(s.outer_copper_oz);
    d.add(s.expected_copper_layers);
    d.add(s.ring_and_drill_min_layers);
    d.add(s.via_protection_confirmed);
    d.add(s.via_protection_types.size());
    for (auto type : s.via_protection_types) d.add(static_cast<unsigned>(type));
    d.add(s.sources.size());
    for (const auto& source : s.sources) {
        d.add(source.limit);
        d.add(source.page);
        d.add(source.read_on);
        d.add(source.conditions);
        d.add(source.confirmed);
    }
    d.add(s.unconfirmed_limits.size());
    for (const auto& key : s.unconfirmed_limits) d.add(key);
    for (double v : {s.min_track_width_um, s.min_copper_spacing_um, s.pth_to_copper_outer_um,
                     s.pth_to_copper_inner_um, s.npth_to_copper_um, s.pth_to_hole_um, s.via_to_via_um,
                     s.via_to_copper_um, s.min_via_drill_um, s.min_via_pad_um, s.min_pth_annular_ring_um,
                     s.small_via_drill_surcharge_um, s.small_via_mid_drill_max_um, s.small_via_mid_pad_min_um,
                     f.included_area_mm2, f.panel_width_mm, f.panel_height_mm}) d.real(v);
    for (auto v : {s.min_via_annular_ring_um, s.min_copper_to_routed_edge_um, s.min_copper_to_vcut_edge_um,
                   s.min_plated_slot_width_um, s.min_plated_slot_length_ratio, s.min_surface_pad_width_um}) {
        d.add(v.has_value());
        if (v) d.real(*v);
    }
    d.add(f.included_tools);
    d.add(f.included_layers);
    d.add(f.included_panels);
    d.add(f.standard_drills_mm.size());
    for (double drill : f.standard_drills_mm) d.real(drill);
    for (const auto& [tier, charge] : f.tariffs) {
        d.add(static_cast<unsigned>(tier));
        d.add(charge.cents);
        d.add(charge.setup_cents);
        d.add(charge.days);
    }
    return {f.snapshot_timestamp_utc, input_sha256(d.bytes)};
}

Citation cite(const Snapshot& s) {
    Digest d;
    d.add(s.snapshot_timestamp_utc);
    for (const auto& [name, part] : s.part_catalog) {
        d.add(name);
        d.add(part.package);
        d.add(part.pinout);
        d.add(part.function_value);
        d.add(static_cast<unsigned>(part.lifecycle_status));
        d.add(static_cast<unsigned>(part.basic_vs_extended));
        for (double v : {part.volts, part.amps, part.watts, part.max_temp_c}) d.real(v);
        d.add(*part.unit_price_cents);
        d.add(*part.setup_cents);
        d.add(*part.lead_days);
        d.add(*part.stock_qty);
        d.add(part.pin_compatible_alternates.size());
        for (const auto& key : part.pin_compatible_alternates) d.add(key);
    }
    return {s.snapshot_timestamp_utc, input_sha256(d.bytes)};
}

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
    for (auto n : {s.min_via_pad_um, s.min_via_annular_ring_um.value_or(0), s.small_via_drill_surcharge_um,
                   s.small_via_mid_drill_max_um, s.small_via_mid_pad_min_um})
        if (!std::isfinite(n) || n < 0) return false;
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

Findings detect(const Board& b, const FabProfile& f, unsigned qty, const FabProfileAuditReport* audit) {
    Findings findings;
    auto add = [&](Tier t, const std::string& id, const std::string& metric, double actual, double limit) {
        if (f.tariffs.contains(t)) findings[t].push_back(at(b, id, metric, actual, limit));
    };
    Ids front, back, vias, fingers;
    std::set<double> sizes;
    const double width = f.standard.min_track_width_um / 1000;
    const double space = f.standard.min_copper_spacing_um / 1000;
    const double drill = std::max(f.standard.min_via_drill_um, f.standard.small_via_drill_surcharge_um) / 1000;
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
                else if (o.drill_mm <= f.standard.small_via_mid_drill_max_um / 1000 &&
                         o.width_mm < f.standard.small_via_mid_pad_min_um / 1000)
                    add(HDI, id, "pad_mm", o.width_mm, f.standard.small_via_mid_pad_min_um / 1000);
                if (!f.standard_drills_mm.empty() && !f.standard_drills_mm.contains(o.drill_mm)) {
                    auto next = f.standard_drills_mm.lower_bound(std::max(drill, o.drill_mm));
                    const double limit = next == f.standard_drills_mm.end() ? *f.standard_drills_mm.rbegin() : *next;
                    add(NonstandardDrill, id, "drill_mm", o.drill_mm, limit);
                }
                sizes.insert(o.drill_mm);
                vias.push_back(id);
            }
        }
        if (audit || !f.tariffs.contains(FinePitch) || assembly(o)) continue;
        for (auto j = b.objects.begin(); j != it; ++j) {
            if (assembly(j->second)) continue;
            const double gap = gap_mm(o, j->second);
            if (gap + 1e-12 < space) {
                add(FinePitch, id, "gap_mm", gap, space);
                add(FinePitch, j->first, "gap_mm", gap, space);
            }
        }
    }
    if (audit && f.tariffs.contains(FinePitch)) {
        for (const auto& hit : audit->hard_limit_findings) {
            if (hit.code != "copper_spacing_violation" && hit.code != "copper_touching") continue;
            for (const auto& id : {hit.subject, hit.other})
                findings[FinePitch].push_back({id, {}, {}, hit.layer, hit.x_um / 1000, hit.y_um / 1000,
                                               "gap_mm", hit.measured_um / 1000, hit.limit_um / 1000});
        }
    }
    if (!front.empty() && !back.empty()) {
        for (const auto& id : back) add(SecondSide, id, "opposite_side_parts", static_cast<double>(back.size()), 0);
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
        if (t == SecondSide && o.kind == Kind::Passive && o.layer == "B.Cu") {
            o.layer = "F.Cu";
        } else if (t == FinePitch && offender.metric == "width_mm") {
            o.width_mm = offender.threshold;
        } else if (t == HDI || t == NonstandardDrill || t == ExtraTools) {
            // Never reduce hole or annular ring. No smaller current path.
            double hole = std::max({o.drill_mm, f.standard.min_via_drill_um / 1000,
                                    f.standard.small_via_drill_surcharge_um / 1000});
            if (!keep.empty()) hole = std::max(hole, *keep.begin());
            if (!f.standard_drills_mm.empty()) {
                auto size = f.standard_drills_mm.lower_bound(hole);
                if (size == f.standard_drills_mm.end()) return false;
                hole = *size;
            }
            const double ring = std::max((o.width_mm - o.drill_mm) / 2,
                                       f.standard.min_via_annular_ring_um.value_or(0) / 1000);
            o.width_mm = std::max(hole + 2 * ring, f.standard.min_via_pad_um / 1000);
            if (hole <= f.standard.small_via_mid_drill_max_um / 1000)
                o.width_mm = std::max(o.width_mm, f.standard.small_via_mid_pad_min_um / 1000);
            o.drill_mm = hole;
            o.drill = Drill::Mechanical;
            o.layer = "*.Cu";
        } else return false;
    }
    return true;
}

void savings(Cliff& c, std::int64_t cents, std::int64_t setup, int days) {
    c.savings_cents = cents + setup;
    c.dollar_delta_usd = c.savings_cents / 100.0;
    c.setup_fee_delta_usd = setup / 100.0;
    c.lead_time_days_delta = days;
    c.priced = true;
}

std::optional<Preview> checked(const Board& b, const Board& trial, const Config& cfg) {
    auto diff = preview(b, trial, cfg.engines);
    if (!diff || diff->result.drc_violations || diff->result.unrouted_opens ||
        (cfg.limits.max_temp_c > 0 && diff->result.max_temp_c > cfg.limits.max_temp_c)) return {};
    return diff;
}

void fabricate(Report& report, const Board& b, const Config& cfg, const detail::NativeAudit& audit) {
    const auto& f = *cfg.fab;
    const auto initial = audit ? audit(b) : std::nullopt;
    if (audit && (!initial || initial->condition_mismatch())) return;
    const auto before = detect(b, f, cfg.order_quantity, initial ? &*initial : nullptr);
    const auto quote = [&](const Findings& findings) {
        Quote q;
        for (const auto& [key, price] : f.tariffs) {
            if (!findings.contains(key)) continue;
            q.tiers.insert(key);
            q.cents += std::int64_t(price.cents) + price.setup_cents;
            q.setup_cents += price.setup_cents;
            q.days += price.days;
        }
        return q;
    };
    const auto original = quote(before);
    report.fab_source = cite(f);
    for (const auto& [tier, objects] : before) {
        Cliff c{};
        c.before = original;
        c.tier = tier;
        c.objects = objects;
        const auto price = f.tariffs.at(tier);
        savings(c, price.cents, price.setup_cents, price.days);
        Board trial = b;
        if (repair(trial, tier, objects, f)) {
            const auto updated_audit = audit ? audit(trial) : std::nullopt;
            const auto after = detect(trial, f, cfg.order_quantity, updated_audit ? &*updated_audit : nullptr);
            // Reprice the entire order. Widening a stub can cross the spacing
            // threshold, and a new mechanical tool can introduce another fee.
            auto updated = quote(after);
            const auto total = original.cents - updated.cents;
            const auto setup = original.setup_cents - updated.setup_cents;
            const int days = original.days - updated.days;
            if ((!audit || updated_audit) && !after.contains(tier) && total >= 0 && (days > 0 || total > 0)) {
                c.remediation = checked(b, trial, cfg);
                if (c.remediation) {
                    savings(c, total - setup, setup, days);
                    c.after = updated;
                }
            }
        }
        report.ranked.push_back(std::move(c));
    }
    report.fab = Status::Assessed;
}

} // namespace

namespace detail {
std::optional<std::chrono::sys_seconds> timestamp(const std::string& s) {
    using namespace std::chrono;
    constexpr std::string_view format = "0000-00-00T00:00:00Z";
    if (s.size() != format.size()) return {};
    for (unsigned i = 0; i < format.size(); ++i)
        if (format[i] == '0' ? s[i] < '0' || s[i] > '9' : s[i] != format[i]) return {};
    auto n = [&](int i, int len = 2) { return std::stoi(s.substr(i, len)); };
    year_month_day date{year{n(0, 4)}, month{unsigned(n(5))}, day{unsigned(n(8))}};
    if (n(0, 4) == 0 || !date.ok() || n(11) >= 24 || n(14) >= 60 || n(17) >= 60) return {};
    return sys_days{date} + hours{n(11)} + minutes{n(14)} + seconds{n(17)};
}

bool qualified(const CatalogPart& a, const CatalogPart& b) {
    return b.lifecycle_status == Lifecycle::Active && b.basic_vs_extended == Library::Basic &&
           !a.package.empty() && a.package == b.package && !a.pinout.empty() && a.pinout == b.pinout &&
           !a.function_value.empty() && a.function_value == b.function_value &&
           a.volts > 0 && a.amps > 0 && a.watts > 0 && a.max_temp_c > 0 &&
           b.volts >= a.volts && b.amps >= a.amps && b.watts >= a.watts &&
           b.max_temp_c >= a.max_temp_c && std::isfinite(b.volts + b.amps + b.watts + b.max_temp_c);
}

} // namespace detail

namespace {
void source(Report& report, const Board& b, const Config& cfg) {
    const auto& snapshot = *cfg.supply;
    const auto& catalog = snapshot.part_catalog;
    auto then = detail::timestamp(snapshot.snapshot_timestamp_utc), now = detail::timestamp(cfg.reference_timestamp_utc);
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
    report.supply_source = cite(snapshot);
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
            if (!detail::qualified(a, alt) || *alt.stock_qty < qty + extra) continue;
            const int setup = *a.setup_cents - (extra ? 0 : *alt.setup_cents);
            const int price = *a.unit_price_cents - *alt.unit_price_cents;
            // Keep cents exact even at the largest representable order.
            constexpr auto max_cents = (1ULL << 53) - 1 - std::numeric_limits<int>::max();
            if (qty > max_cents / std::max({1, *a.unit_price_cents, *alt.unit_price_cents})) continue;
            auto cents = std::int64_t(qty) * price;
            int days = *a.lead_days - *alt.lead_days;
            if (cents + setup < 0 || (cents + setup == 0 && days <= 0) || cents + setup < best ||
                (cents + setup == best && days <= c.lead_time_days_delta)) continue;
            auto trial = b;
            for (const auto& id : ids) trial.objects.at(id).mpn = name;
            auto diff = checked(b, trial, cfg);
            if (!diff || diff->result.max_temp_c > alt.max_temp_c ||
                std::ranges::any_of(ids, [&](const auto& id) { return b.objects.at(id).current_a > alt.amps; }))
                continue;
            c.before = {std::int64_t(qty) * *a.unit_price_cents + *a.setup_cents,
                        *a.setup_cents, *a.lead_days, {Supply}};
            c.after = Quote{c.before.cents - cents - setup, c.before.setup_cents - setup, *alt.lead_days, {}};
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
    // Only Item 815 can qualify an edit to a native document.
    if (!board.pcb.empty()) return {};
    return detail::assess_projection(board, cfg, {});
}

Report detail::assess_projection(const pareto::Board& board, const Config& cfg, const NativeAudit& audit) {
    const auto base = board;
    Report report;
    if (!cfg.order_quantity || !evaluate(base, cfg.engines)) return report;
    if (cfg.fab && usable(*cfg.fab, base.layers)) {
        const auto then = detail::timestamp(cfg.fab->snapshot_timestamp_utc);
        const auto now = detail::timestamp(cfg.reference_timestamp_utc);
        if (then && now && *then <= *now) {
            if ((*now - *then).count() > 86400LL * cfg.stale_days)
                report.warnings.push_back("Stale local fabrication profile " + cfg.fab->snapshot_timestamp_utc);
            fabricate(report, base, cfg, audit);
        }
    }
    if (cfg.supply) source(report, base, cfg);
    if (cfg.shop && !audit) reprice(report, base, cfg);
    rank(report);
    return report;
}

void detail::rank(Report& report) {
    std::stable_sort(report.ranked.begin(), report.ranked.end(), [](const Cliff& a, const Cliff& b) {
        return std::tie(a.savings_cents, a.lead_time_days_delta) >
               std::tie(b.savings_cents, b.lead_time_days_delta);
    });
}
} // namespace kr::cost_cliff
