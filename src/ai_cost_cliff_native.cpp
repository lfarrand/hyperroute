// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "ai_cost_cliff_native.hpp"

#include "kr/assembly_variant.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace kr::cost_cliff::detail {
namespace {
using pareto::Board;
using pareto::Drill;
using pareto::Kind;
using pareto::Object;

struct Projection {
    Board board;
    std::map<std::string, std::size_t> indices;
    Box bounds;
    bool complete_bom = true;

    Object& add(Kind kind, std::string id, std::size_t index, Vec2 pos, double width, bool locked) {
        if (id.empty() || !indices.emplace(id, index).second)
            throw std::invalid_argument("Missing or duplicate object ID");
        auto& o = board.objects[id];
        o.kind = kind;
        o.x_mm = (pos.x - bounds.x0) / 1000;
        o.y_mm = (pos.y - bounds.y0) / 1000;
        o.width_mm = width / 1000;
        o.locked = locked;
        return o;
    }

    Projection(const KiCadPcb& pcb, const GhostProject& project) {
        const auto& cfg = *project.cost;
        bounds = extract_placement_board(pcb).outline_bbox();
        board.width_mm = (bounds.x1 - bounds.x0) / 1000;
        board.height_mm = (bounds.y1 - bounds.y0) / 1000;
        board.layers = static_cast<int>(pcb.copper_layer_names().size());
        if (!pcb.arcs.empty() || bounds.empty()) throw std::invalid_argument("Unsupported routing or outline");
        for (const auto& s : pcb.segments) {
            auto& o = add(Kind::Track, "segment/" + std::to_string(s.top_level_index), s.top_level_index,
                          s.start_um, s.width_um, s.locked);
            o.end_x_mm = (s.end_um.x - bounds.x0) / 1000;
            o.end_y_mm = (s.end_um.y - bounds.y0) / 1000;
            o.net = s.net_name;
            o.layer = s.layer;
        }
        for (const auto& v : pcb.vias) {
            auto& o = add(Kind::Via, "via/" + std::to_string(v.top_level_index), v.top_level_index,
                          v.position_um, v.size_um, v.locked || !v.padstack_raw.empty() ||
                          !v.backdrill_start_layer.empty() || v.has_tertiary_drill());
            o.drill_mm = v.drill_um / 1000;
            o.drill = v.via_type == "micro" ? Drill::Microvia :
                      v.via_type == "through" ? Drill::Mechanical : Drill::BlindBuried;
            o.layer = v.start_layer + "/" + v.end_layer;
            o.net = v.net_name;
        }
        AssemblyVariantOptions opt;
        opt.project_json = project.project_json;
        opt.exclude_dnp = true;
        const auto assembly = audit_assembly_variant(pcb, opt);
        complete_bom = assembly.findings.empty();
        for (const auto& part : assembly.parts) {
            if (part.dnp) continue;
            const auto* fp = pcb.find_footprint(part.reference);
            if (!fp || fp->top_level_index != part.top_level_index)
                throw std::invalid_argument("Ambiguous footprint");
            // The native placement check uses the actual pad and courtyard shapes.
            auto& o = add(cfg.movable_passives.contains(part.reference) ? Kind::Passive : Kind::Part,
                          part.reference, part.top_level_index, part.position_um, 1, fp->locked);
            o.refdes = part.reference;
            o.layer = part.layer;
            o.surface_mount = std::ranges::any_of(fp->pads, [](const auto& pad) { return pad.pad_type == "smd"; });
            o.mpn = part.mpn;
            if (cfg.supply && cfg.supply->part_catalog.contains(o.mpn)) {
                const auto& row = cfg.supply->part_catalog.at(o.mpn);
                if (!part.in_bom || row.package != part.package || row.function_value != part.value)
                    complete_bom = false;
            }
        }
    }
};

std::string dimension(double mm) {
    char buf[64];
    auto result = std::to_chars(buf, buf + sizeof buf, mm, std::chars_format::fixed, 6);
    if (result.ec != std::errc{}) throw std::invalid_argument("Unsupported dimension");
    return {buf, result.ptr};
}

// Change only the named fields. Apply byte ranges in reverse order.
std::string write(const KiCadPcb& pcb, const Projection& base, const Board& next) {
    std::vector<PlacementMove> moves;
    std::map<std::size_t, std::pair<std::size_t, std::string>> edits;
    auto replace = [&](const KiCadSExpr& node, std::string value) {
        edits.emplace(node.byte_start, std::pair{node.byte_end - node.byte_start, std::move(value)});
    };
    for (const auto& [id, o] : next.objects) {
        const auto& old = base.board.objects.at(id);
        if (old == o) continue;
        const auto& node = pcb.root.items.at(base.indices.at(id));
        if (node.find("locked")) return {};
        auto field = [&](const char* key, std::string value) {
            const auto fields = node.find_all(key);
            if (fields.size() != 1) throw std::invalid_argument("Ambiguous cost edit");
            replace(*fields.front(), "(" + std::string(key) + " " + value + ")");
        };
        if (o.kind == Kind::Track) {
            field("width", dimension(o.width_mm));
        } else if (o.kind == Kind::Via) {
            if (old.drill != Drill::Mechanical) {
                if (node.atom_at(1) != "micro" && node.atom_at(1) != "blind" && node.atom_at(1) != "buried")
                    return {};
                replace(node.items.at(1), {});
            }
            field("layers", R"("F.Cu" "B.Cu")");
            field("size", dimension(o.width_mm));
            field("drill", dimension(o.drill_mm));
        } else if (o.mpn != old.mpn) {
            const KiCadSExpr* target = nullptr;
            for (const auto* prop : node.find_all("property")) {
                if (prop->atom_at(1) != "MPN" && prop->atom_at(1) != "Manufacturer Part Number") continue;
                if (target || prop->atom_at(2) != old.mpn) return {};
                target = &prop->items.at(2);
            }
            if (!target) return {};
            replace(*target, quote_kicad_string(o.mpn));
        } else {
            const auto& fp = *pcb.find_footprint(id);
            moves.push_back({id, fp.uuid, fp.position_um.x, fp.position_um.y, fp.rotation_deg, PlacementSide::Front});
        }
    }
    if (!moves.empty()) return apply_placement_moves_to_pcb_text(pcb.raw_text, moves).pcb_text;
    auto bytes = pcb.raw_text;
    for (auto i = edits.rbegin(); i != edits.rend(); ++i)
        bytes.replace(i->first, i->second.first, i->second.second);
    return bytes;
}

void metrics(std::map<std::string, double>& m, const Quote& q, const Limits& limit) {
    m["cost/order_cents"] = static_cast<double>(q.cents);
    m["cost/setup_cents"] = static_cast<double>(q.setup_cents);
    m["cost/lead_days"] = q.days;
    for (auto tier : q.tiers) m["cost/tier/" + std::to_string(static_cast<int>(tier))] = 1;
    auto check = [&](const char* key, double max) {
        const double value = m.at(key);
        if (!(max > 0 && std::isfinite(max) && std::isfinite(value) && value <= max))
            throw std::invalid_argument(std::string("Missing or exceeded limit for ") + key);
        m[std::string(key) + "/limit"] = max;
        m[std::string(key) + "/margin"] = max - value;
    };
    check("peak_v", limit.volts);
    check("peak_a", limit.amps);
    check("peak_w", limit.watts);
    check("peak_c", limit.max_temp_c);
    if (m.at("spice_margin_v") < 0 || m.at("unrouted") != 0)
        throw std::invalid_argument("Voltage or connectivity check failed");
}
} // namespace

Report candidates(const GhostDesign& live, const GhostProject& project) {
    if (!project.cost) return {};
    const auto pcb = read_kicad_pcb(live.pcb);
    const Projection base(pcb, project);
    auto cfg = *project.cost;
    cfg.engines = {}; // The CPU must read the native copies itself.
    if (!base.complete_bom) cfg.supply.reset();
    auto audit = [&](const Board& trial) -> std::optional<FabProfileAuditReport> {
        if (trial == base.board) return audit_board_fab_profile(pcb, cfg.fab->standard);
        const auto bytes = write(pcb, base, trial);
        if (bytes.empty()) return {};
        const auto updated = read_kicad_pcb(bytes);
        const Projection reopened(updated, project);
        for (const auto& [id, o] : trial.objects) {
            const auto& actual = reopened.board.objects.at(id);
            if (o.drill != actual.drill || std::abs(o.width_mm - actual.width_mm) > 1e-12 ||
                std::abs(o.drill_mm - actual.drill_mm) > 1e-12 ||
                (o.kind == Kind::Passive && o.layer != actual.layer)) return {};
        }
        return audit_board_fab_profile(updated, cfg.fab->standard);
    };
    auto report = assess_projection(base.board, cfg, audit);
    for (auto& c : report.ranked) {
        for (auto& o : c.objects) {
            if (o.metric == "gap_mm") continue; // The audit uses native coordinates.
            o.x_mm += base.bounds.x0 / 1000;
            o.y_mm += base.bounds.y0 / 1000;
        }
        if (!c.remediation) continue;
        auto& diff = *c.remediation;
        diff.before.pcb = live.pcb;
        diff.after.pcb = write(pcb, base, diff.after);
        if (diff.after.pcb.empty() || diff.after.pcb == live.pcb) c.remediation.reset();
    }
    if (cfg.shop) {
        auto original = base.board;
        original.pcb = live.pcb;
        reprice(report, original, cfg);
        rank(report);
    }
    return report;
}

void verify_cost(const GhostDesign& before, const GhostDesign& after, const GhostProject& project,
                 VerificationDelta& delta, GhostGeometry& geometry) {
    const auto report = candidates(before, project);
    const auto& cfg = *project.cost;
    for (const auto& c : report.ranked) {
        if (!c.remediation || c.remediation->after.pcb != after.pcb ||
            before.schematic != after.schematic || before.enclosure != after.enclosure) continue;
        const auto& source = c.tier == Tier::Supply ? *report.supply_source : *report.fab_source;
        auto limits = [&](const std::string& mpn) {
            auto l = cfg.limits;
            if (!mpn.empty()) {
                const auto& part = cfg.supply->part_catalog.at(mpn);
                l.volts = std::min(l.volts, part.volts);
                l.amps = std::min(l.amps, part.amps);
                l.watts = std::min(l.watts, part.watts);
                l.max_temp_c = std::min(l.max_temp_c, part.max_temp_c);
            }
            return l;
        };
        for (const auto& o : c.objects) {
            const auto key = "cost/watts/" + o.refdes;
            if (!o.refdes.empty() && (!delta.before.contains(key) || !delta.after.contains(key)))
                throw std::invalid_argument("Missing power for " + o.refdes);
        }
        metrics(delta.before, c.before, limits(c.mpn));
        metrics(delta.after, *c.after, limits(c.alternate));
        delta.before["cost/source/" + source.timestamp_utc + "/" + source.sha256] = cfg.order_quantity;
        if (report.shop_price && c.tier == Tier::Supply)
            delta.before["cost/shop/" + report.fab_source->sha256] = cfg.order_quantity;
        delta.after["cost/savings_cents"] = static_cast<double>(c.savings_cents);
        if (c.tier == Tier::Supply) {
            std::set<std::string> seen;
            for (const auto& o : c.objects) {
                if (!seen.insert(o.refdes).second) continue;
                auto label = [&](const std::string& name) {
                    return GhostPrimitive{GhostKind::Label, o.refdes + " " + name, o.layer, {{o.x_mm, o.y_mm, 0}}};
                };
                geometry.before.push_back(label(c.mpn));
                geometry.after.push_back(label(c.alternate));
            }
        }
        return;
    }
    throw std::invalid_argument("The edit does not match a local cost reduction");
}
} // namespace kr::cost_cliff::detail
