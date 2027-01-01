// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/lan_corouting.hpp"
#include "kr/gui_constraint_matrix.hpp"
#include "kr/input_sha256.hpp"
#include "kr/placement_io.hpp"
#include "kr/schematic_writer.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <stdexcept>

namespace kr::lan {
namespace {
void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

KiCadDesignRules limits(const GuiDesign& design) {
    auto rules = parse_kicad_project_rules(design.project.value_or("{}"));
    if (design.rules) rules.custom_rules = parse_kicad_dru_rules(*design.rules, &rules.warnings);
    require(rules.warnings.empty(), "Check the project rules.");
    return rules;
}

bool topology(const ProjectEdit& edit) {
    return edit.kind != Change::Rule && edit.kind != Change::Place && edit.kind != Change::Value;
}

bool depends(const Entry& first, const Entry& later) {
    if (!first.change && !later.change) return first.route.net == later.route.net;
    if (!first.change || !later.change)
        return (first.change ? first.change : later.change)->kind != Change::Value;
    const auto& a = *first.change;
    const auto& b = *later.change;
    if (topology(a) || topology(b)) return true;
    if (a.kind == b.kind) return a.scope == b.scope;
    return a.kind != Change::Value && b.kind != Change::Value;
}

void authorize(const View& view, const Entry& entry, const ProjectEdit& edit) {
    const auto& lease = view.seats.at(entry.actor).lease;
    const auto& owned = edit.kind == Change::Rule ? lease.net_class :
                        edit.kind == Change::Place ? lease.component : lease.sheet;
    require(!edit.scope.empty() && owned == edit.scope, "Lock " + edit.scope + " first.");
    std::string conflicts;
    for (const auto& [actor, seat] : view.seats) {
        if (actor == entry.actor) continue;
        const auto& other = seat.lease;
        const bool pcb = other.region || !other.net.empty() || !other.component.empty();
        if ((topology(edit) && (pcb || !other.net_class.empty())) ||
            (edit.kind == Change::Place && pcb) ||
            (edit.kind == Change::Value && other.component == edit.target))
            conflicts += " conflicts with " + actor +
                " lock " + other.net + " " + other.component + " " + other.net_class +
                (other.region ? " PCB region" : "");
    }
    require(conflicts.empty(), describe(entry) + conflicts);
}

void rule(GuiDesign& design, const ProjectEdit& edit, const std::string& live_board) {
    const auto& field = edit.target;
    const bool width = field == "width" || field == "diff_pair_width";
    require(width || field == "clearance" || field == "diff_pair_gap", "Unknown matrix field.");
    require(design.project && edit.microns && edit.microns <= 100000, "Check the project and rule value.");
    const auto rules = limits(design);
    const auto& board = rules.board_rules;
    double floor = (width ? board.min_track_width_um : board.min_clearance_um).value_or(0);
    const auto key = field == "width" ? "track_width" : field;
    for (const auto& custom : rules.custom_rules)
        for (const auto& c : custom.constraints)
            if (c.kind == key || (width && c.kind == "track_width") ||
                (!width && (c.kind == "clearance" || c.kind == "physical_clearance")))
                floor = std::max(floor, c.min_um.value_or(0));
    for (const auto& layer : rules.layer_constraints) {
        const auto minimum = width ? layer.min_width_um :
            field == "diff_pair_gap" ? layer.min_gap_um : layer.min_clearance_um;
        floor = std::max(floor, minimum.value_or(0));
    }
    auto& json = *design.project;
    rule_json::Value root;
    std::string error;
    require(detail::StrictJsonParser(json).parse(root, error), "Invalid project JSON.");
    using K = rule_json::Kind;
    const auto& settings = rule_json::get(root, "net_settings", K::Object);
    const rule_json::Value* number = nullptr;
    for (const auto& row : rule_json::get(settings, "classes", K::Array).arr_val) {
        if (rule_json::text(row, "name") != edit.scope) continue;
        require(!number, "Duplicate class.");
        number = &rule_json::get(row, key, K::Number);
    }
    require(number && edit.microns > number->num_val * 1000 && edit.microns >= floor,
            "Keep the project and fabrication floors. Increase the class limit.");
    const auto pcb = read_kicad_pcb(live_board, UnknownBoardToken::Preserve);
    // Existing paths retain their committed widths. Never resize a peer's copper.
    if (field != "clearance") {
        auto check_path = [&](const KiCadSegment& path) {
            const auto classes = rules.net_classes_for_net(path.net_name);
            require(std::ranges::find(classes, edit.scope) == classes.end(),
                    "Review the existing PCB path on " + path.net_name + " first.");
        };
        for (const auto& path : pcb.segments) check_path(path);
        for (const auto& path : pcb.arcs) check_path(path);
    }
    GuiConstraintMatrix matrix(pcb, rules, {}, {}, {}, {{field, floor}});
    const auto preview = matrix.preview({{{edit.scope, field}, std::to_string(edit.microns) + "um"}});
    require(preview.ok() && preview.introduced.empty(), "The matrix requires a live PCB check.");
    // Change only the numeric token. Keep unknown project fields and all other bytes.
    const auto pos = number->byte_start;
    const auto digits = std::to_string(1000 + edit.microns % 1000).substr(1);
    json.replace(pos, json.find_first_not_of("-+0123456789.eE", pos) - pos,
                 std::to_string(edit.microns / 1000) + "." + digits);
}

void place(GuiDesign& design, const ProjectEdit& edit) {
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    const auto fp = std::ranges::find(pcb.footprints, edit.scope, &KiCadFootprint::reference);
    require(fp != pcb.footprints.end() && !fp->locked && pcb.segments.empty() && pcb.arcs.empty() &&
            pcb.vias.empty() && pcb.zones.empty(), "Move an unlocked part before you add copper.");
    const auto side = fp->layer == "F.Cu" ? PlacementSide::Front : PlacementSide::Back;
    auto result = apply_placement_moves_to_pcb_text(design.board,
        {{fp->reference, fp->uuid, edit.position.x / 1000., edit.position.y / 1000., fp->rotation_deg, side}});
    const auto rules = limits(design);
    require(result.ok && result.applied_moves == 1 &&
            check_placement_legality(extract_placement_board_from_text(result.pcb_text), &rules).legal,
            "Check the new part position.");
    design.board = std::move(result.pcb_text);
}

void schematic(GuiDesign& design, const ProjectEdit& edit) {
    auto& sheet = design.sheets.at(edit.scope);
    SchematicEditSpec spec;
    require(!edit.target.empty() && (edit.kind == Change::DeleteNet || !edit.value.empty()),
            "Specify the object and the new value.");
    if (edit.kind == Change::Value) {
        auto& symbol = spec.update_symbols.emplace_back();
        symbol.target_reference = edit.target;
        symbol.value = edit.value;
    } else if (edit.kind == Change::SheetName) {
        auto& child = spec.update_sheets.emplace_back();
        child.target_uuid = edit.target;
        child.sheetname = edit.value;
    } else if (edit.kind == Change::DeleteNet) {
        spec.remove_labels.emplace_back().text = edit.target;
    } else {
        auto label = edit.target;
        if (edit.kind == Change::PinLabel) {
            const auto before = extract_schematic_netlist_memory(design.root_sheet, design.sheets);
            std::vector<std::string> found;
            for (const auto& part : before.components)
                for (const auto& pin : part.pins)
                    if (part.sheetfile == edit.scope && part.reference + "." + pin.number == edit.target)
                        found.push_back(pin.net_name);
            require(found.size() == 1, "Check the pin reference.");
            label = found.front().substr(found.front().find_last_of('/') + 1);
        }
        spec.rename_nets.push_back({label, edit.value});
    }
    auto result = apply_schematic_edits(sheet, spec);
    require(result.modified, "The sheet did not change.");
    sheet = std::move(result.updated_text);
    const auto nets = extract_schematic_netlist_memory(design.root_sheet, design.sheets);
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    const auto sync = sync_schematic_to_pcb(nets, pcb);
    require(sync.added_footprints.empty() && sync.removed_footprints.empty() &&
            sync.added_nets.empty() && sync.removed_nets.empty() && sync.modified_nets.empty(),
            "The sheet change would disconnect a pin or merge nets.");
    if (edit.kind == Change::PinLabel || edit.kind == Change::RenameNet)
        require(sync.renamed_nets.size() == 1, "Select one connected net.");
    const auto rules = limits(design);
    for (const auto& rename : sync.renamed_nets)
        require(rules.custom_rules.empty() && rules.layer_constraints.empty() &&
                rules.net_classes_for_net(rename.old_name) == rules.net_classes_for_net(rename.new_name),
                "The net change can remove a rule.");
    design.board = sync.updated_pcb_text;
}

double clearance(const KiCadDesignRules& rules, const std::string& net) {
    double gap = rules.board_rules.min_clearance_um.value_or(0);
    for (const auto& name : rules.net_classes_for_net(net))
        if (const auto* row = rules.find_net_class(name)) gap = std::max(gap, row->clearance_um.value_or(0));
    return gap;
}
}  // namespace

void check_project_start(const GuiDesign& design) {
    if (design.sheets.empty()) return;
    const auto nets = extract_schematic_netlist_memory(design.root_sheet, design.sheets);
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    const auto report = sync_schematic_to_pcb(nets, pcb);
    require(report.added_footprints.empty() && report.removed_footprints.empty() &&
            report.modified_footprints.empty() && report.added_nets.empty() &&
            report.removed_nets.empty() && report.modified_nets.empty() && report.renamed_nets.empty(),
            "Synchronize the schematic and PCB before you start.");
    limits(design);
}

std::string describe(const Entry& entry) {
    if (entry.undo) return "Undo " + std::to_string(entry.undo);
    if (!entry.change) return "PCB " + entry.route.net;
    const auto& edit = *entry.change;
    const auto domain = edit.kind == Change::Rule ? "Matrix " : edit.kind == Change::Place ? "PCB " : "Sheet ";
    return domain + edit.scope + " " + edit.target;
}

std::string project_digest(const GuiDesign& design) {
    concurrent::wire::Writer w;
    w.text("HyperRoute project 894");
    w.text(input_sha256(design.board));
    for (const auto* part : {&design.project, &design.rules}) w.text(*part ? input_sha256(**part) : "");
    w.text(design.root_sheet);
    for (const auto& [file, bytes] : design.sheets) {
        w.text(file);
        w.text(input_sha256(bytes));
    }
    return input_sha256(w.data);
}

GuiDesign project_base(const GuiDesign& initial, const View& current, const Entry& proposal, bool replay) {
    std::map<Revision, const Entry*> active;
    for (const auto& item : current.log) {
        if (item.undo) active.erase(item.undo);
        else active.emplace(item.revision, &item);
    }
    if (proposal.undo) {
        require(active.contains(proposal.undo) && active.at(proposal.undo)->actor == proposal.actor,
                "Select your own active revision.");
        const auto& target = *active.at(proposal.undo);
        if (target.change && !replay) authorize(current, proposal, *target.change);
        for (auto it = active.upper_bound(proposal.undo); it != active.end(); ++it)
            require(!depends(target, *it->second), "Dependent revision " + std::to_string(it->first) +
                    " by " + it->second->actor + " " + describe(*it->second));
        active.erase(proposal.undo);
    } else {
        if (proposal.change && !replay) authorize(current, proposal, *proposal.change);
        active.emplace(proposal.revision, &proposal);
    }
    GuiDesign design = initial;
    design.object_keys.clear();
    for (const auto& [rev, entry] : active) {
        if (!entry->change) continue;
        const auto& edit = *entry->change;
        if (edit.kind == Change::Rule)
            rule(design, edit, entry == &proposal ? current.board : design.board);
        else if (edit.kind == Change::Place) place(design, edit);
        else schematic(design, edit);
        if (topology(edit) || edit.kind == Change::Place)
            for (const auto& [prior, other] : active)
                require(prior >= rev || other->change, "PCB path depends on the previous sheet or placement.");
    }
    return design;
}

void check_regions(const GuiDesign& candidate, unsigned workers) {
    const auto board = read_kicad_pcb(candidate.board, UnknownBoardToken::Preserve);
    const auto rules = limits(candidate);
    // Assign each copper object to one 10 mm strip. Check both sides of
    // every boundary. Read all neighbours, including other workers' strips.
    struct Copper {
        Shape shape;
        std::string net, layer;
        double gap;
        Box bounds;
    };
    std::vector<Copper> copper;

    auto add = [&](Shape shape, const std::string& net, const std::string& layer) {
        const auto gap = clearance(rules, net);
        const auto bounds = shape.bbox().inflated(gap);
        copper.push_back({std::move(shape), net, layer, gap, bounds});
    };
    for (const auto& fp : board.footprints)
        for (const auto& pad : fp.pads)
            for (const auto& layer : pad.copper_layers)
                add(pad.copper_shape_world(), pad.net_name, layer);
    for (const auto& via : board.vias)
        for (const auto& layer : via.span_layers)
            add(Shape::circle(via.position_um, via.size_um / 2), via.net_name, layer);
    for (const auto& zone : board.zones)
        for (const auto& polygon : zone.filled_polygons) {
            require(polygon.pts_um.size() >= 3, "Check the saved fill.");
            add(Shape::polygon(polygon.pts_um), zone.net_name, polygon.layer);
        }
    auto track = [&](const KiCadSegment& s) {
        require(s.width_um >= rules.board_rules.min_track_width_um.value_or(0), "Track below fabrication width.");
        add(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), s.net_name, s.layer);
    };
    for (const auto& s : board.segments) track(s);
    for (const auto& arc : board.arcs)
        for (const auto& chord : arc.chords(true)) track(chord);
    std::ranges::stable_sort(copper, {}, [](const Copper& c) { return c.bounds.x0; });
    std::map<std::int64_t, std::vector<std::size_t>> regions;
    for (std::size_t i = 0; i < copper.size(); ++i)
        regions[static_cast<std::int64_t>(std::floor(copper[i].bounds.x0 / 10000))].push_back(i);

    // Each job returns its first conflict. Select the lowest strip number
    // after all jobs finish. The worker count cannot change the witness.
    using Issue = std::optional<std::pair<std::int64_t, std::string>>;
    std::vector<std::future<Issue>> jobs;
    const auto count = std::min<std::size_t>(regions.size(), std::clamp(workers, 1u, 32u));
    for (std::size_t i = 0; i < count; ++i)
        jobs.push_back(std::async(std::launch::async, [&, i]() -> Issue {
            std::size_t index = 0;
            for (const auto& [strip, members] : regions) {
                if (index++ % count != i) continue;
                for (auto j : members) {
                    const auto& a = copper[j];
                    for (auto k = j + 1; k < copper.size(); ++k) {
                        const auto& b = copper[k];
                        if (b.bounds.x0 > a.bounds.x1) break;
                        if (b.bounds.y0 > a.bounds.y1 || a.bounds.y0 > b.bounds.y1 ||
                            a.layer != b.layer || (!a.net.empty() && a.net == b.net)) continue;
                        const auto distance = dist_shape_shape(a.shape, b.shape);
                        if (distance <= 0 || distance < std::max(a.gap, b.gap))
                            return std::pair{strip, "Clearance conflict in region " + std::to_string(strip) +
                                                   " between " + a.net + " and " + b.net};
                    }
                }
            }
            return {};
        }));
    Issue first;
    for (auto& job : jobs)
        if (auto issue = job.get(); issue && (!first || *issue < *first)) first = std::move(issue);
    if (first) throw std::invalid_argument(first->second);
}
}  // namespace kr::lan
