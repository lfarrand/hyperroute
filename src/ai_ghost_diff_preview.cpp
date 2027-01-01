// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_ghost_diff_preview.hpp"

#include "ai_cost_cliff_native.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/audit_report.hpp"
#include "kr/enclosure_code_mode.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/net_stackup_preview.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_rules.hpp"
#include "kr/schematic_lint.hpp"
#include "kr/spice_sim.hpp"
#include "kr/thermal_dc.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace kr {
namespace {

using Metrics = std::map<std::string, double>;
using Primitives = std::vector<GhostPrimitive>;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

struct Revision {
    Metrics metrics;
    std::vector<std::string> faults;
    int drc = 0, erc = 0, hs = 0;
    std::string models, fixed, incomplete, mechanical;
    ConnectivityPartition connectivity;
    Primitives shapes;

    void check(const std::string& key, double value, double limit) {
        require(std::isfinite(value) && std::isfinite(limit), "Invalid reading " + key);
        metrics[key] = value;
        metrics[key + "/limit"] = limit;
        if (value > limit) {
            ++hs;
            faults.push_back("HS " + key);
        }
    }
    void violation(std::string name) {
        ++drc;
        faults.push_back("DRC " + name);
    }
};

// Frame variable-length strings by hashing them separately. Use lossless
// decimal precision for all floating point inputs, including tolerances.
std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

std::string constraints(const GhostProject& p) {
    require(p.models && p.max_parallel_mm > 0 && p.parallel_gap_mm > 0 &&
            p.max_coupling > 0 && p.max_coupling <= .5 && p.min_voltage < p.max_voltage &&
            p.thermal_cell_um > 0 && !p.probe.empty(), "Incomplete project checks or solver inputs");
    auto out = stream();
    out << input_sha256(p.project_json) << input_sha256(p.custom_rules) << input_sha256(p.probe);
    auto numbers = [&](std::initializer_list<double> values) {
        for (double x : values) {
            require(std::isfinite(x), "Invalid project constraint");
            out << ' ' << x;
        }
    };
    numbers({p.max_parallel_mm, p.parallel_gap_mm, p.max_coupling, p.min_voltage, p.max_voltage, p.thermal_cell_um});
    if (p.net_preview) {
        const auto& sweep = p.net_preview->settings();
        out << " net " << input_sha256(p.net_preview->net()) << input_sha256(sweep.fab);
        numbers({sweep.copper_oz, sweep.dielectric_um, sweep.epsilon_r, sweep.neck_um,
                 sweep.gap_um, sweep.current_a, sweep.plating_um});
    }
    const auto& e = p.enclosure;
    numbers({e.wall_mm, e.clearance_mm, e.standoff_mm, e.headroom_mm, e.min_wall_mm,
             e.density_g_cm3, e.component_clearance_mm});
    for (const auto& path : p.paths) {
        require(path.width_um > 0 && path.gap_um > 0 && path.tolerance_um >= 0 &&
                path.impedance_ohm > 0 && path.tolerance_ohm >= 0 && path.max_skew_ps >= 0 &&
                path.max_reflection >= 0 && path.max_reflection < 1, "Invalid path limits");
        out << ' ' << input_sha256(path.positive) << input_sha256(path.negative);
        numbers({path.width_um, path.gap_um, path.tolerance_um, path.impedance_ohm,
                 path.tolerance_ohm, path.max_skew_ps, path.max_reflection});
    }
    return input_sha256(out.str());
}

std::string pair_id(const std::string& a, const std::string& b) {
    return std::to_string(a.size()) + ":" + a + "/" + b;
}

void inspect(Revision& r, const KiCadPcb& pcb, const KiCadDesignRules& rules,
             const GhostPath& path, DiffPairIntent intent) {
    const auto id = pair_id(path.positive, path.negative) + "/";
    require(resolve_pair_endpoints(pcb, intent), id + "missing endpoints");
    DiffPairInspectOptions opt;
    opt.trunk_width_um = path.width_um;
    opt.trunk_gap_um = path.gap_um;
    opt.gap_tolerance_um = path.tolerance_um;
    // Leave the native skew limit in force, including tighter custom rules.
    opt.target_impedance_ohm = path.impedance_ohm;
    opt.impedance_tolerance_ohm = path.tolerance_ohm;
    const auto report = inspect_diff_pair(pcb, intent, &rules, opt);
    require(!report.zone_fill_check.has_stale_fills() && !report.zone_fill_check.has_warnings(),
            id + "stale or missing reference fill");
    const bool connected = report.geometry_complete && report.check_connectivity.status == CheckStatus::Pass;
    r.check(id + "disconnected", !connected, 0);
    if (!connected) {
        r.incomplete = id + "disconnected path";
        return;
    }
    const auto gaps = report.reference_gaps.size() + report.split_reference_findings.size();
    r.check(id + "return_plane", static_cast<double>(gaps), 0);
    if (gaps) {
        // Do not present nominal impedance or propagation over a void as evidence.
        r.incomplete = id + "return-plane discontinuity";
        return;
    }
    require(report.end_to_end_abs_delay_skew_ps && report.min_z_diff_ohm && report.max_z_diff_ohm &&
            report.check_reference_copper.status != CheckStatus::Unavailable &&
            report.check_return_vias.status != CheckStatus::Unavailable && !report.impedance_samples.empty(),
            id + "incomplete skew, impedance or return-path evidence");
    r.check(id + "skew_ps", *report.end_to_end_abs_delay_skew_ps,
            std::min(path.max_skew_ps, report.skew_budget_ps.value_or(path.max_skew_ps)));
    r.metrics[id + "package_skew_ps"] = report.delay_p.package_delay_ps - report.delay_n.package_delay_ps;
    r.metrics[id + "min_ohm"] = *report.min_z_diff_ohm;
    r.metrics[id + "max_ohm"] = *report.max_z_diff_ohm;
    r.check(id + "return_via", report.check_return_vias.status != CheckStatus::Pass, 0);
    // Include the launch, each impedance step and the termination in |Gamma|.
    std::map<std::string, double> last;
    double gamma = 0, width = 0, gap = 0, z_error = 0;
    auto step = [&](double a, double b) {
        gamma = std::max(gamma, std::abs((a - b) / (a + b)));
    };
    for (const auto& s : report.impedance_samples) {
        require(s.available && s.z_diff_ohm && *s.z_diff_ohm > 0 && std::isfinite(*s.z_diff_ohm),
                id + "unassessed impedance span");
        const auto z = *s.z_diff_ohm;
        step(last.contains(s.leg) ? last.at(s.leg) : path.impedance_ohm, z);
        last[s.leg] = z;
        z_error = std::max(z_error, std::abs(z - path.impedance_ohm));
        width = std::max(width, std::abs(s.width_um - path.width_um));
        if (s.gap_um) gap = std::max(gap, std::abs(*s.gap_um - path.gap_um));
    }
    for (const auto& leg : last) step(leg.second, path.impedance_ohm);
    r.check(id + "reflection", gamma, path.max_reflection);
    r.check(id + "impedance_error_ohm", z_error, path.tolerance_ohm);
    r.check(id + "width_error_um", width, path.tolerance_um);
    r.check(id + "gap_error_um", gap, path.tolerance_um);
    r.check(id + "uncoupled_um", report.max_uncoupled_length_um, report.uncoupled_length_limit_um.value_or(0));
    if (intent.budgets.diff_impedance_ohm && intent.budgets.diff_impedance_tolerance_ohm) {
        const auto z = *intent.budgets.diff_impedance_ohm;
        r.check(id + "declared_impedance_error_ohm",
                std::max(std::abs(z - *report.min_z_diff_ohm), std::abs(z - *report.max_z_diff_ohm)),
                *intent.budgets.diff_impedance_tolerance_ohm);
    }
    for (const auto& f : report.findings)
        if (f.severity == "error") r.check(id + f.kind + "/" + f.leg, 1, 0);
}

void electrical(Revision& r, const KiCadPcb& pcb, const KiCadDesignRules& rules, const GhostProject& p) {
    std::vector<std::string> warnings;
    auto declared = read_pair_intents_from_pcb(pcb, &warnings);
    require(warnings.empty(), "Unreadable pair constraints");
    auto pairs = discover_diff_pairs_by_name(pcb);
    pairs.insert(pairs.end(), declared.begin(), declared.end());
    ParallelRunAuditOptions opt;
    opt.spec.max_gap_mm = p.parallel_gap_mm;
    opt.spec.max_length_mm = p.max_parallel_mm;
    opt.spec.max_backward_coupling = p.max_coupling;
    opt.spec.exempt_length_groups = false;
    opt.min_reported_length_um = 0;
    std::set<std::string> covered;
    for (const auto& path : p.paths) {
        const auto id = pair_id(path.positive, path.negative);
        require(covered.insert(id).second && path.positive != path.negative, "Duplicate or invalid path");
        DiffPairIntent intent;
        intent.name = id;
        intent.net_p = path.positive;
        intent.net_n = path.negative;
        for (const auto& pair : declared)
            if (pair.net_p == path.positive && pair.net_n == path.negative) intent = pair;
        inspect(r, pcb, rules, path, intent);
        opt.explicit_diff_pairs.emplace_back(path.positive, path.negative);
    }
    for (const auto& pair : pairs)
        require(covered.contains(pair_id(pair.net_p, pair.net_n)), "Missing high-speed path " + pair.name);
    // Audit the entire board. An aggressor may move without touching either victim leg.
    auto parallel = audit_parallel_runs(pcb, &rules, opt);
    require(parallel.has_limits && parallel.status != "unassessed", "Unassessed coupling");
    for (const auto& pair : parallel.pairs) {
        if (pair.exempt || pair.total_unshielded_length_um == 0) continue;
        auto id = pair_id(pair.net_a, pair.net_b);
        require(pair.max_backward_coupling_kb.has_value(), id + " missing coupling");
        r.check(id + "/coupling", *pair.max_backward_coupling_kb, p.max_coupling);
        r.metrics[id + "/parallel_um"] = pair.total_unshielded_length_um;
        r.metrics[id + "/min_gap_um"] = pair.min_gap_um;
    }
    for (const auto& f : parallel.findings) {
        require(f.kind != ParallelRunFindingKind::Unassessed, "Unassessed parallel run");
        if (f.kind == ParallelRunFindingKind::LengthExceeded)
            r.check(pair_id(f.net_a, f.net_b) + "/parallel_" + f.units, f.measured_value, f.limit_value);
    }
}

void solve(Revision& r, const GhostDesign& design, const KiCadPcb& pcb, const GhostProject& p) {
    const auto model = p.models(design);
    require(model.design_sha256 == design.sha256() && !model.watts.empty(), "Stale or incomplete solver inputs");
    auto inputs = stream();
    inputs << model.design_sha256 << input_sha256(model.spice_deck);
    const auto spice = simulate_spice(model.spice_deck);
    const auto probe = std::ranges::find(spice.probes, p.probe, &SpiceProbe::node);
    require(spice.passed && spice.diagnostic.empty() && probe != spice.probes.end() && !probe->samples.empty(),
            "Missing SPICE voltage probe");
    double margin = std::numeric_limits<double>::infinity();
    for (auto v : probe->samples) {
        require(v.imag() == 0 && std::isfinite(v.real()), "Expected real voltage samples");
        if (p.cost) r.metrics["peak_v"] = std::max(r.metrics["peak_v"], std::abs(v.real()));
        margin = std::min({margin, v.real() - p.min_voltage, p.max_voltage - v.real()});
    }
    r.metrics["spice_margin_v"] = margin;
    if (p.cost) {
        require(model.peak_amps && std::isfinite(*model.peak_amps) && *model.peak_amps >= 0,
                "Missing peak current");
        r.metrics["peak_a"] = *model.peak_amps;
    }
    auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    // Explicit loads replace embedded operating points for the same part.
    std::erase_if(board.heat_sources, [&](const auto& load) { return model.watts.contains(load.ref); });
    for (const auto& [ref, watts] : model.watts) {
        const auto* fp = pcb.find_footprint(ref);
        require(fp && !fp->dnp && std::isfinite(watts) && watts >= 0, "Invalid thermal load");
        if (p.cost) {
            r.metrics["peak_w"] = std::max(r.metrics["peak_w"], watts);
            r.metrics["cost/watts/" + ref] = watts;
        }
        inputs << ' ' << input_sha256(ref) << ' ' << watts;
        PartHeatSource heat;
        heat.ref = ref;
        heat.power_w = watts;
        heat.layer = fp->layer == "F.Cu" ? 0 : static_cast<int>(pcb.copper_layer_names().size()) - 1;
        for (const auto& pad : fp->pads) heat.footprint_um.add(pad.copper_shape_world().bbox());
        require(!heat.footprint_um.empty(), "Missing thermal contact");
        board.heat_sources.push_back(heat);
    }
    ThermalDcOptions options;
    options.cell_size_um = p.thermal_cell_um;
    const auto thermal = solve_thermal_steady(board, options);
    require(thermal.ok && std::isfinite(thermal.max_temp_c), "Thermal solve failed " + thermal.error);
    r.metrics["peak_c"] = thermal.max_temp_c;
    r.models = input_sha256(inputs.str());
}

std::array<double, 3> mm(Vec2 p) { return {p.x / 1000, p.y / 1000, 0}; }

// Bind the stackup, rules, pad definitions, package delays, locks and plane
// fills to the base revision. Footprints may translate, never rewrite pads.
std::string fixed_inputs(const KiCadPcb& pcb) {
    std::string bytes;
    const auto add = [&](const KiCadSExpr& node) {
        bytes.append(pcb.raw_text, node.byte_start, node.byte_end - node.byte_start);
    };
    for (const auto& item : pcb.root.items) {
        if (!item.is_list) continue;
        if (!item.find("locked")) {
            if (item.head() == "segment" || item.head() == "via") continue;
            if (item.head() == "footprint") {
                for (const auto& field : item.items)
                    if (!field.is_list || field.head() != "at") add(field);
                continue;
            }
        }
        add(item);
    }
    return input_sha256(bytes);
}

void board_shapes(Revision& r, const KiCadPcb& pcb, const PlacementBoard& placement) {
    std::map<std::string, Vec2> first;
    std::map<std::string, Box> spans;
    for (const auto& part : placement.parts) {
        const auto layer = part.side == PlacementSide::Front ? "F.Cu" : "B.Cu";
        auto box = [&](GhostKind kind, Box b) {
            if (!b.empty()) r.shapes.push_back({kind, part.reference, layer,
                                               {mm({b.x0, b.y0}), mm({b.x1, b.y1})}});
        };
        auto body = part.body_world.bbox_um;
        for (const auto& pad : part.pads) {
            for (const auto& shape : pad.copper_shapes_world) body.add(shape.bbox());
            if (pad.net_name.empty()) continue;
            spans[pad.net_name].add(pad.position_um);
            const auto [it, inserted] = first.emplace(pad.net_name, pad.position_um);
            if (!inserted)
                r.shapes.push_back({GhostKind::Ratline, pad.net_name, layer,
                                    {mm(it->second), mm(pad.position_um)}});
        }
        box(GhostKind::Component, body);
        const auto& court = part.active_courtyard();
        if (court.polygons_world.empty()) box(GhostKind::Courtyard, court.bbox_um);
        for (const auto& ring : court.polygons_world) {
            GhostPrimitive polygon{GhostKind::Courtyard, part.reference, court.layer, {}};
            for (auto point : ring) polygon.points_mm.push_back(mm(point));
            r.shapes.push_back(std::move(polygon));
        }
    }
    // Use the world coordinates of the pads in each private revision.
    double hpwl = 0;
    for (const auto& [net, box] : spans)
        hpwl += (box.x1 - box.x0) + (box.y1 - box.y0);
    require(std::isfinite(hpwl), "Invalid pad positions");
    r.metrics["hpwl_um"] = hpwl;
    for (const auto& s : pcb.segments)
        r.shapes.push_back({GhostKind::Segment, s.net_name, s.layer,
                            {mm(s.start_um), mm(s.end_um)}, s.width_um / 1000});
    for (const auto& v : pcb.vias)
        r.shapes.push_back({GhostKind::Via, v.net_name, v.start_layer + "/" + v.end_layer,
                            {mm(v.position_um)}, v.drill_um / 1000, v.size_um / 2000});
}

void layout(Revision& r, const KiCadPcb& pcb, const KiCadDesignRules& rules) {
    r.fixed = fixed_inputs(pcb);
    const auto placement = extract_placement_board(pcb);
    // The board grader covers tracks and vias. A component move can
    // violate pad clearance without either. Sweep pad bounds in X.
    struct Contact {
        const PlacementPad* pad;
        const Shape* shape;
        Box box;
        std::string id;
    };
    std::vector<Contact> contacts;
    for (const auto& part : placement.parts)
        for (const auto& pad : part.pads)
            for (const auto& shape : pad.copper_shapes_world)
                contacts.push_back({&pad, &shape, shape.bbox(), part.reference + "." + pad.pad_number});
    std::ranges::sort(contacts, {}, [](const auto& c) { return c.box.x0; });
    const auto gap = *rules.board_rules.min_clearance_um;
    for (auto a = contacts.begin(); a != contacts.end(); ++a) {
        for (auto b = a + 1; b != contacts.end() && b->box.x0 < a->box.x1 + gap; ++b) {
            if (b->box.y0 >= a->box.y1 + gap || a->box.y0 >= b->box.y1 + gap ||
                a->pad == b->pad || (!a->pad->net_name.empty() && a->pad->net_name == b->pad->net_name))
                continue;
            const auto& layers = b->pad->copper_layers;
            if (std::ranges::any_of(a->pad->copper_layers, [&](const auto& layer) {
                    return std::ranges::find(layers, layer) != layers.end();
                }) && dist_shape_shape(*a->shape, *b->shape) + kZeroGap < gap)
                r.violation("pad clearance/" + a->id + "/" + b->id);
        }
    }
    for (const auto& issue : check_placement_legality(placement, &rules).violations) {
        require(issue.kind != PlacementViolationKind::RuleNotEvaluated, "Unassessed placement rule");
        r.violation(std::string(placement_violation_kind_to_string(issue.kind)) + "/" +
                    issue.part_ref + "/" + issue.other_ref + "/" + issue.rule);
    }
    board_shapes(r, pcb, placement);
}

void sheet_shapes(Revision& r, const std::string& bytes) {
    const auto root = parse_kicad_sexpr(bytes);
    require(!root.find("sheet"), "Child sheets require project ERC");
    auto sheet = schematic::resolve_sheet(root, "main");
    require(sheet.issues.empty(), "Incomplete schematic resolution");
    for (const auto& s : sheet.strokes) {
        const auto kind = s.ink == schematic::Ink::Wire ? GhostKind::Wire : GhostKind::Symbol;
        GhostPrimitive stroke{kind, s.id, {}, {}, s.width, s.radius, s.start, s.end};
        for (auto pt : s.points) stroke.points_mm.push_back({pt.x, pt.y, 0});
        r.shapes.push_back(std::move(stroke));
    }
    for (const auto& t : sheet.texts)
        r.shapes.push_back({GhostKind::Label, t.value, {}, {{t.at.x, t.at.y, 0}}, t.height});
}

void schematic_checks(Revision& r, const std::string& bytes) {
    // The native lint graph resolves contacts, conflicting drivers, power
    // flags, dangling wires and unresolved symbols from this sheet alone.
    for (const auto& f : lint_schematic(bytes).findings) {
        require(f.code != "unavailable", "Unavailable schematic evidence");
        r.faults.push_back("ERC " + f.code + "/" + f.object + "/" + f.related);
        ++r.erc;
    }
    sheet_shapes(r, bytes);
}

Revision measure(const GhostDesign& design, const GhostProject& p) {
    Revision r;
    const auto pcb = read_kicad_pcb(design.pcb);
    auto rules = parse_kicad_project_rules(p.project_json);
    UnifiedAuditOptions options;
    options.raw_dru_text = p.custom_rules;
    if (!p.custom_rules.empty()) {
        rules.custom_rules = parse_kicad_dru_rules(p.custom_rules, &rules.warnings);
        rules.placement_rules = parse_placement_rules(p.custom_rules);
        require(find_unread_kicad_rules(p.custom_rules, pcb, rules).empty(), "Unreadable custom rules");
    }
    require(rules.warnings.empty() && rules.board_rules.min_clearance_um.value_or(0) > 0, "Missing clearance rules");
    const auto grade = grade_kicad_pcb(pcb, &rules, options);
    bool unknown = false;
    r.connectivity = extract_connectivity_partition(pcb, &unknown);
    require(!unknown && grade.dru_reader_errors.empty(), "Unverified pads or rules");
    for (const auto& id : grade.violation_ids) {
        require(!id.starts_with("dru:compile_error"), "Rule compilation failed");
        r.violation(id);
    }
    r.metrics["unrouted"] = grade.unrouted_connections;
    if (p.net_preview) {
        for (const auto& foil : pcb.stackup.copper_layers)
            r.metrics["foil_um/" + foil.canonical_name] = foil.thickness_um.value();
        const auto& ply = pcb.stackup.dielectrics.at(0);
        r.metrics["dielectric_um"] = ply.thickness_um.value();
        r.metrics["dielectric_er"] = ply.epsilon_r.value();
    }
    layout(r, pcb, rules);
    electrical(r, pcb, rules, p);
    schematic_checks(r, design.schematic);
    solve(r, design, pcb, p);
    if (!design.enclosure.empty()) {
        auto solid = compile_enclosure_script(pcb, design.enclosure, p.enclosure);
        if (!solid.exportable()) r.mechanical = "The enclosure wall is too thin or the mesh is open.";
        for (const auto& collision : solid.collisions()) {
            r.mechanical = "The enclosure touches " + collision.reference + ". Increase the clearance.";
            r.violation("Enclosure collision/" + collision.reference);
        }
        if (!solid.exportable()) r.violation("Enclosure wall or mesh");
        const auto& body = solid.body();
        const auto& bounds = body.verification.bounds;
        r.shapes.push_back({GhostKind::Bounds, "body", {}, {bounds[0], bounds[1]}});
        for (const auto& tri : body.mesh)
            r.shapes.push_back({GhostKind::Surface, "body", {}, {tri[0], tri[1], tri[2]}});
    }
    std::sort(r.shapes.begin(), r.shapes.end());
    std::sort(r.faults.begin(), r.faults.end());
    return r;
}

void qualify(const GhostDesign& before, const GhostDesign& after, const GhostProject& p,
             VerificationDelta& d, GhostGeometry& geometry) {
    d.before_sha256 = before.sha256();
    d.after_sha256 = after.sha256();
    d.rules_sha256 = constraints(p);
    // Only a fresh reconstruction of the exact editor edit can change the stack.
    if (p.net_preview)
        require(before.schematic == after.schematic && before.enclosure == after.enclosure &&
                p.net_preview->verifies(before.pcb, after.pcb, p.project_json, p.custom_rules),
                "The selected net or its checks changed.");
    auto a = measure(before, p);
    auto b = measure(after, p);
    d.complete = a.incomplete.empty() && b.incomplete.empty();
    d.models_before_sha256 = a.models;
    d.models_after_sha256 = b.models;
    d.drc_before = a.drc;
    d.drc_after = b.drc;
    d.erc_before = a.erc;
    d.erc_after = b.erc;
    d.hs_checks_before = a.hs;
    d.hs_checks_after = b.hs;
    d.spice_margin_delta = b.metrics.at("spice_margin_v") - a.metrics.at("spice_margin_v");
    d.thermal_delta_c = b.metrics.at("peak_c") - a.metrics.at("peak_c");
    d.before = std::move(a.metrics);
    d.after = std::move(b.metrics);
    d.faults_before = std::move(a.faults);
    d.faults_after = std::move(b.faults);
    std::vector<std::string> added;
    std::ranges::set_difference(d.faults_after, d.faults_before, std::back_inserter(added));
    if (!d.complete) d.refusal = b.incomplete.empty() ? a.incomplete : b.incomplete;
    else if (!b.mechanical.empty()) d.refusal = b.mechanical;
    else if (!before.enclosure.empty() && after.enclosure.empty()) d.refusal = "The enclosure script is empty.";
    else if (!p.cost && !p.net_preview && a.fixed != b.fixed) d.refusal = "Protected board or rule inputs changed";
    else if (auto lost = find_broken_connectivity_pair(a.connectivity, b.connectivity))
        d.refusal = "Disconnected " + *lost;
    else if (!added.empty()) d.refusal = "The edit adds a violation. Check " + added.front();
    // A persistent violation ID may hide a deeper intrusion. Without an
    // independent magnitude for every instance, never certify that change.
    else if (before.pcb != after.pcb && (b.drc || b.hs))
        d.refusal = "Remaining DRC or high-speed fault cannot be proven unchanged";
    if (!d.complete) return;
    std::ranges::set_difference(a.shapes, b.shapes, std::back_inserter(geometry.before));
    std::ranges::set_difference(b.shapes, a.shapes, std::back_inserter(geometry.after));
    // Only an exact reconstruction can authorize a layer or part number change.
    if (p.cost && d.refusal.empty()) cost_cliff::detail::verify_cost(before, after, p, d, geometry);
    // A stack-only edit has a visible table of layer changes and no XY change.
    if (d.refusal.empty() && geometry.before.empty() && geometry.after.empty() &&
        !(p.net_preview && a.fixed != b.fixed)) d.refusal = "No visible geometry change";
}

} // namespace

cost_cliff::Report cost_cliff::assess_native(const GhostDesign& live, const GhostProject& project) {
    Report report;
    try {
        report = detail::candidates(live, project);
    } catch (const std::exception& e) {
        report.warnings.push_back(e.what());
        return report;
    }
    for (auto& c : report.ranked) {
        if (!c.after) continue;
        if (c.remediation) {
            try {
                GhostGeometry geometry;
                VerificationDelta d;
                auto trial = live;
                trial.pcb = c.remediation->after.pcb;
                qualify(live, trial, project, d, geometry);
                if (d.complete && d.refusal.empty()) {
                    c.remediation->baseline.drc_violations = d.drc_before;
                    c.remediation->result.drc_violations = d.drc_after;
                    c.remediation->delta.drc_violations = d.drc_after - d.drc_before;
                    c.verification = std::move(d);
                    continue;
                }
                report.warnings.push_back(d.refusal);
            } catch (const std::exception& e) {
                report.warnings.push_back(e.what());
            }
        }
        c.remediation.reset();
        c.after.reset();
        c.alternate.clear();
        c.priced = false;
        c.savings_cents = c.lead_time_days_delta = 0;
        c.dollar_delta_usd = c.setup_fee_delta_usd = 0;
    }
    detail::rank(report);
    return report;
}

GhostDiffPreview::GhostDiffPreview(const GhostDesign& live, const GhostEdit& edit, const GhostProject& p,
                                   ai_provenance::ReviewTurn turn, ai_provenance::ReviewLedger& ledger)
    : before_(live), turn_(std::move(turn)), ledger_(ledger) {
    try {
        delta_.before_sha256 = before_.sha256();
        after_ = AiRemediationLoop::stage_ghost(before_, edit);
        qualify(before_, after_, p, delta_, geometry_);
        if (turn_.runtime.board_sha256 != input_sha256(before_.pcb))
            delta_.refusal = "Stale proposal or attestation";
    } catch (const std::exception& e) {
        delta_.complete = false;
        delta_.refusal = "Incomplete CPU verification: " + std::string(e.what());
        geometry_ = {};
    }
    refusal_ = delta_.refusal;
    record(State::Pending, {});
}

void GhostDiffPreview::outline_blocked_edit() {
    if (delta_.complete || state_ != State::Pending || after_.pcb.empty()) return;
    const auto shapes = [&](const GhostDesign& design) {
        Revision r;
        if (before_.pcb != after_.pcb) {
            const auto pcb = read_kicad_pcb(design.pcb);
            board_shapes(r, pcb, extract_placement_board(pcb));
        } else sheet_shapes(r, design.schematic);
        std::sort(r.shapes.begin(), r.shapes.end());
        return r.shapes;
    };
    const auto a = shapes(before_), b = shapes(after_);
    GhostGeometry outline;
    std::ranges::set_difference(a, b, std::back_inserter(outline.before));
    std::ranges::set_difference(b, a, std::back_inserter(outline.after));
    geometry_ = std::move(outline);
}

bool GhostDiffPreview::replay(const GhostDesign& before, const GhostDesign& after,
                              const GhostProject& p, std::string_view outcome) {
    VerificationDelta fresh;
    GhostGeometry geometry;
    try {
        qualify(before, after, p, fresh, geometry);
        return fresh.refusal.empty() && fresh.json() == outcome;
    } catch (const std::exception&) {
        return false;
    }
}

bool GhostDiffPreview::accept(GhostDesign& live, const GhostProject& current, std::string reviewer) {
    if (!can_accept()) return false;
    // Re-read the retained bytes and current rules/models before publishing.
    if (!replay(before_, after_, current, delta_.json()) || !can_accept() ||
        live != before_ || live.sha256() != delta_.before_sha256) {
        refusal_ = "Stale live revision, rules or solver evidence";
        return false;
    }
    auto next = after_;
    if (!record(State::Accepted, std::move(reviewer))) return false;
    static_assert(std::is_nothrow_swappable_v<GhostDesign>);
    std::swap(live, next);
    return true;
}

bool GhostDiffPreview::reject(const GhostDesign& live, std::string reviewer) {
    return state_ == State::Pending && live == before_ && live.sha256() == delta_.before_sha256 &&
           record(State::Rejected, std::move(reviewer));
}

bool GhostDiffPreview::undo(GhostDesign& live, std::string reviewer) {
    if (state_ != State::Accepted || live != after_ || live.sha256() != delta_.after_sha256 ||
        before_.sha256() != delta_.before_sha256) return false;
    auto original = before_;
    if (!record(State::Undone, std::move(reviewer))) return false;
    std::swap(live, original);
    return true;
}

} // namespace kr
