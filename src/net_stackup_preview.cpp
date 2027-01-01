// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/net_stackup_preview.hpp"

#include "kr/audit_report.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/fab_weight_mask_rules.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/stackup_profile_binder.hpp"
#include "kr/zone_fill_check.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using Status = NetPreviewStatus;

bool positive(double x) { return x > 0 && std::isfinite(x); }

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool complete(const KiCadPcb& pcb) {
    const auto& stack = pcb.stackup;
    if (!stack.has_stackup || stack.copper_layers.size() < 2 ||
        stack.dielectrics.size() + 1 != stack.copper_layers.size() ||
        !positive(stack.board_thickness_um.value_or(0))) return false;
    for (const auto& foil : stack.copper_layers)
        if (!positive(foil.thickness_um.value_or(0))) return false;
    for (std::size_t i = 0; i < stack.dielectrics.size(); ++i) {
        const auto& ply = stack.dielectrics[i];
        if (ply.upper_copper_layer != stack.copper_layers[i].canonical_name ||
            ply.lower_copper_layer != stack.copper_layers[i + 1].canonical_name ||
            !positive(ply.thickness_um.value_or(0)) || !positive(ply.epsilon_r.value_or(0)) ||
            *ply.epsilon_r < 1 || ply.material.empty() || ply.material == "Not specified") return false;
    }
    return true;
}

double neck_width(const KiCadPcb& pcb, const std::string& net) {
    const auto traces = pcb.segments_on_net(net);
    return traces.empty() ? 0 : (*std::ranges::min_element(traces, {}, &KiCadSegment::width_um))->width_um;
}

// A series path must visit every edge once. Reject a fork, loop or detached island.
void check_path(const KiCadPcb& pcb, const std::string& net) {
    using Point = std::tuple<std::string, double, double>;
    std::map<Point, std::vector<Point>> links;
    const auto join = [&](Point a, Point b) {
        links[a].push_back(b);
        links[b].push_back(a);
    };
    const auto pads = pcb.pads_on_net(net);
    require(!net.empty() && pads.size() == 2 && pcb.arcs_on_net(net).empty() &&
            std::ranges::none_of(pcb.zones, [&](const auto& z) { return z.net_name == net; }),
            "Select a two-pad net with straight tracks and no pours.");
    for (const auto* s : pcb.segments_on_net(net)) {
        require(s->length_um() > 0, "Empty track.");
        join({s->layer, s->start_um.x, s->start_um.y}, {s->layer, s->end_um.x, s->end_um.y});
    }
    for (const auto* v : pcb.vias_on_net(net)) {
        require(v->padstack_raw.empty() && !v->has_tertiary_drill() && !v->backdrill_size_um &&
                v->via_type == "through", "Use plain through vias.");
        join({v->start_layer, v->position_um.x, v->position_um.y},
             {v->end_layer, v->position_um.x, v->position_um.y});
    }
    const auto terminal = [&](const KiCadPad* pad) {
        require(pad->pad_type == "smd" && pad->copper_layers.size() == 1, "Use surface pads.");
        return Point{pad->copper_layers.front(), pad->position_um.x, pad->position_um.y};
    };
    auto at = terminal(pads.front());
    const auto end = terminal(pads.back());
    std::optional<Point> previous;
    while (at != end) {
        auto next = links.extract(at);
        require(!next.empty(), "Disconnected path.");
        auto& edges = next.mapped();
        if (previous) std::erase(edges, *previous);
        require(edges.size() == 1, "The current path has a branch or a loop.");
        previous = at;
        at = edges.front();
    }
    require(links.size() == 1 && links.at(end).size() == 1, "The path has extra copper.");
}

// Replace only numeric atoms. Keep comments, IDs and all unrelated records.
std::string edit(const KiCadPcb& pcb, const std::string& net, const NetSweep& p) {
    check_path(pcb, net);
    const auto& stack = pcb.stackup;
    require(std::ranges::equal(pcb.copper_layer_names(), stack.copper_layers, {}, {},
                               &StackupCopperLayer::canonical_name), "Check the foil order.");
    require(pcb.raw_text.find("kr.stackup.") == std::string::npos, "Edit the bound stackup profile first.");
    require(pcb.root.find_all("general").size() == 1 && pcb.root.find_all("setup").size() == 1,
            "Check the board thickness and setup.");
    const auto* setup = pcb.root.find("setup");
    require(setup->find_all("stackup").size() == 1, "Check the stackup.");
    const auto layers = setup->find("stackup")->find_all("layer");
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> changes;
    auto set = [&](const KiCadSExpr& item, const char* key, double number) {
        const auto fields = item.find_all(key);
        require(fields.size() == 1 && fields.front()->size() == 2 && positive(number), "Invalid dimension.");
        if (std::abs(fields.front()->number_at(1) - number) < 1e-12) return;
        require(!item.find("locked"), "The selected dimension is locked.");
        const auto& atom = fields.front()->items[1];
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::fixed << std::setprecision(6) << number;
        changes.emplace(atom.byte_start, std::pair{atom.byte_end - atom.byte_start, out.str()});
    };
    const auto grid = [](double um) { return detail::round_profile_dimension(um, .001, .001, 100000); };
    const double foil_um = grid(p.copper_oz * kCopperOzToUm);
    double total = *stack.board_thickness_um;
    for (const auto& foil : stack.copper_layers) {
        total += foil_um - *foil.thickness_um;
        const auto& layer = *layers.at(static_cast<std::size_t>(foil.stackup_index));
        require(layer.atom_at(1) == foil.canonical_name, "Ambiguous foil.");
        set(layer, "thickness", foil_um / 1000);
    }
    const auto& ply = stack.dielectrics.front();
    const auto& layer = *layers.at(static_cast<std::size_t>(ply.stackup_index));
    require(layer.atom_at(1) == ply.name, "Ambiguous dielectric.");
    set(layer, "thickness", grid(p.dielectric_um) / 1000);
    set(layer, "epsilon_r", p.epsilon_r);
    set(*pcb.root.find("general"), "thickness", grid(total + grid(p.dielectric_um) - *ply.thickness_um) / 1000);
    const double delta = p.neck_um - neck_width(pcb, net);
    for (const auto* s : pcb.segments_on_net(net))
        set(pcb.root.items.at(s->top_level_index), "width", grid(s->width_um + delta) / 1000);
    auto bytes = pcb.raw_text;
    for (const auto& [start, change] : changes) bytes.replace(start, change.first, change.second);
    return bytes;
}

std::string feature(const auto& item) {
    return item.uuid.empty() ? "offset:" + std::to_string(item.byte_start) : "uuid:" + item.uuid;
}

NetReading measure(const KiCadPcb& pcb, const std::string& net, const NetSweep& p,
                   const DruRuleEngine& engine, double width_floor, bool& violation) {
    NetReading r;
    auto add = [&](const std::string& name, double amps, double ohms) {
        if (r.current_limit.empty() || amps < r.ampacity_a) {
            r.ampacity_a = amps;
            r.current_limit = name;
        }
        const double mv = 1000 * p.current_a * ohms;
        r.drop_mv += mv;
        if (mv > r.largest_drop_mv) {
            r.largest_drop_mv = mv;
            r.drop_limit = name;
        }
    };
    const double neck = neck_width(pcb, net);
    for (const auto* s : pcb.segments_on_net(net)) {
        const auto width = engine.query_track_width({engine.net_index(net), engine.layer_index(s->layer),
            DruItemType::Track, {}, std::pair{s->start_um, s->end_um}});
        violation |= width.conflict || s->width_um < std::max(width_floor, width.min_um.value_or(0)) ||
                     (width.max_um && s->width_um > *width.max_um);
        const bool outer = s->layer == "F.Cu" || s->layer == "B.Cu";
        const auto a = ampacity_for_layer_a(s->width_um, pcb.stackup, s->layer, outer);
        require(a.resolved && a.assumptions.thickness_source == ThicknessSource::Stackup,
                "Track outside the current model.");
        const auto name = (s->width_um == neck ? "Neck " : "Track ") + feature(*s) + " " + s->layer;
        add(name, a.current_a, a.resistance_ohm_per_m * s->length_um() * 1e-6);
        ImpedanceLayerGeometry geom;
        std::vector<std::string> missing;
        std::string reason;
        if (!extract_layer_impedance_geometry(pcb.stackup, s->layer, geom, missing, reason))
            throw std::invalid_argument(reason);
        const auto z = solve_impedance(geom, s->width_um, p.gap_um);
        require(z.ok && positive(z.z0_ohm) && positive(z.z_diff_ohm.value_or(0)), z.refusal_reason);
        if (s->width_um == neck && z.z0_ohm > r.z0_ohm) {
            r.neck = name;
            r.z0_ohm = z.z0_ohm;
            r.zdiff_ohm = *z.z_diff_ohm;
        }
    }
    for (const auto* v : pcb.vias_on_net(net)) {
        const auto span = resolve_via_barrel_span_um(pcb.stackup, v->start_layer, v->end_layer);
        require(span.has_value(), "Missing via span.");
        const auto a = via_barrel_ampacity_a({v->drill_um, p.plating_um, *span, ThicknessSource::Stackup,
                                             v->start_layer, v->end_layer});
        require(a.resolved, a.unresolved_reason);
        add("Via " + feature(*v), a.ampacity_a, a.barrel_resistance_ohm);
    }
    require(!r.neck.empty() && positive(r.drop_mv), "No track data.");
    violation |= r.ampacity_a < p.current_a;
    return r;
}

NetResult audit(const GuiSnapshot& snapshot, const std::string& net, const NetSweep& p, bool dragging) {
    const auto& design = *snapshot.design;
    const auto pcb = read_kicad_pcb(design.board);
    require(complete(pcb), "Incomplete stackup after reload.");
    auto rules = parse_kicad_project_rules(design.project.value_or(""));
    UnifiedAuditOptions options;
    options.raw_dru_text = design.rules.value_or("");
    if (!options.raw_dru_text.empty()) {
        rules.custom_rules = parse_kicad_dru_rules(options.raw_dru_text, &rules.warnings);
        require(find_unread_kicad_rules(options.raw_dru_text, pcb, rules).empty(), "Unknown custom rules.");
    }
    const auto& limits = rules.board_rules;
    require(rules.warnings.empty() && positive(limits.min_clearance_um.value_or(0)) &&
            positive(limits.min_track_width_um.value_or(0)), "Check the project width and clearance limits.");
    DruEngineConfig config;
    config.raw_dru_text = options.raw_dru_text;
    const auto engine = DruRuleEngine::compile(pcb, rules, config);
    require(engine.ok(), "Check the project rules.");
    const auto fab = lookup_fab_capability_profile(p.fab);
    require(fab.has_value(), "Enter a fabrication profile ID.");
    auto rows = select_fab_weight_mask_rules(pcb, p.fab);
    const auto* front = rows.find("F.Cu");
    require(front && front->width.minimum_um && front->spacing.minimum_um,
            "No fabrication limits for this copper weight.");
    const double min_gap = std::max(*limits.min_clearance_um, *front->spacing.minimum_um);
    NetClearance target{net, std::max(p.gap_um, min_gap), {}};
    const auto clear = complete_clearance(snapshot, target, dragging);
    require(clear.problems.empty() && target.minimum, "Cannot verify the clearance to other copper.");
    bool violation = !clear.findings.empty() || p.gap_um < min_gap;
    auto r = measure(pcb, net, p, engine, std::max(*limits.min_track_width_um, *front->width.minimum_um), violation);
    r.clearance = *target.minimum;
    violation |= r.margin_um() < 0;
    if (!dragging) {
        const auto fills = check_zone_fills(pcb);
        require(!fills.has_stale_fills() && !fills.has_warnings(), "Refill the copper zones.");
        const auto grade = grade_kicad_pcb(pcb, &rules, options);
        const auto report = audit_weighted_fab_profile(pcb, *fab, rows);
        require(grade.dru_reader_errors.empty() && report.unverified_board_limits.empty(),
                "Incomplete rule or fabrication check.");
        violation |= grade.drc_violations || grade.unrouted_connections || !grade.violation_ids.empty() ||
                     !report.hard_limits_passed();
    }
    return {dragging ? Status::Estimate : violation ? Status::Violation : Status::Settled, r,
            violation ? "Check current, clearance, connectivity and fabrication limits." : ""};
}
} // namespace

NetStackupPreview::NetStackupPreview(const GuiSnapshot& source, std::string net)
    : source_{source.revision, source.design ? std::make_shared<const GuiDesign>(*source.design)
                                             : throw std::invalid_argument("Open a board.")},
      net_(std::move(net)), sha_(input_sha256(source_.design->board)) {
    const auto pcb = read_kicad_pcb(source_.design->board);
    settings_.neck_um = neck_width(pcb, net_);
    if (complete(pcb)) {
        settings_.copper_oz = *pcb.stackup.copper_layers.front().thickness_um / kCopperOzToUm;
        settings_.dielectric_um = *pcb.stackup.dielectrics.front().thickness_um;
        settings_.epsilon_r = *pcb.stackup.dielectrics.front().epsilon_r;
    }
}

bool NetStackupPreview::current(const GuiSnapshot& live) const {
    return live.revision == source_.revision && live.design && live.design->project == source_.design->project &&
           live.design->rules == source_.design->rules && input_sha256(live.design->board) == sha_;
}

NetResult NetStackupPreview::result(const GuiSnapshot& live) const {
    if (!current(live)) return {Status::StaleRevision, {}, "The board changed. Select the net again."};
    return result_;
}

std::optional<std::string> NetStackupPreview::candidate(const GuiSnapshot& live) const {
    if (result(live).status != Status::Settled || candidate_ == source_.design->board) return {};
    return candidate_;
}

NetResult NetStackupPreview::update(const GuiSnapshot& live, const NetSweep& p, bool dragging) {
    candidate_.clear();
    result_ = {};
    if (!current(live)) return result_ = {Status::StaleRevision, {}, "The board changed. Select the net again."};
    settings_ = p;
    try {
        const auto pcb = read_kicad_pcb(source_.design->board);
        if (!complete(pcb) || !positive(p.copper_oz) || !positive(p.dielectric_um) ||
            !positive(p.epsilon_r) || p.epsilon_r < 1 ||
            (!pcb.vias_on_net(net_).empty() && !positive(p.plating_um)))
            return result_ = {Status::MissingMaterial, {}, "Check the foil, dielectric and via plating data."};
        require(positive(p.neck_um) && positive(p.gap_um) && positive(p.current_a) &&
                std::isfinite(p.plating_um), "Enter the width, gap and load current.");
        auto copy = std::make_shared<GuiDesign>();
        copy->project = source_.design->project;
        copy->rules = source_.design->rules;
        copy->board = edit(pcb, net_, p);
        result_ = audit({live.revision, copy}, net_, p, dragging);
        if (result_.status == Status::Settled) candidate_ = std::move(copy->board);
    } catch (const std::exception& error) {
        result_ = {Status::Unassessed, {}, error.what()};
    }
    return result_;
}

bool NetStackupPreview::verifies(const std::string& before, const std::string& after,
                                 const std::string& project, const std::string& rules) const {
    if (result_.status != Status::Settled || before != source_.design->board || after != candidate_ ||
        project != source_.design->project.value_or("") || rules != source_.design->rules.value_or("")) return false;
    NetStackupPreview fresh(source_, net_);
    fresh.update(source_, settings_, false);
    return fresh.candidate(source_) == after;
}
} // namespace kr
