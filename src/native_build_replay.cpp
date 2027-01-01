// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/native_build_replay.hpp"

#include "board_shapes.hpp"
#include "copper_connected.hpp"
#include "kr/audit_report.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/native_board_model.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_rules.hpp"
#include "kr/zone_fill_check.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace kr::replay {
namespace {
using std::string;

void require(bool ok, const string& message) {
    if (!ok) throw std::invalid_argument(message);
}

string raw(const string& text, const KiCadSExpr& node) {
    return text.substr(node.byte_start, node.byte_end - node.byte_start);
}

// The native writer adds copper before the font table or the closing bracket.
// Match all other records in file order. Reproduce the exact bytes before use.
std::vector<Record> changes(const string& before, const string& after) {
    auto a = parse_kicad_sexpr(before);
    auto b = parse_kicad_sexpr(after);
    require(b.size() >= a.size(), "The decision removes a record.");
    std::vector<Record> out;
    std::size_t j = 1;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        if (i == a.size() || a.items[i].head() == "embedded_fonts")
            while (j - i < b.size() - a.size())
                out.push_back({{}, raw(after, b.items.at(j++))});
        if (i == a.size()) break;
        auto source = raw(before, a.items[i]);
        auto replacement = raw(after, b.items.at(j++));
        if (source != replacement) out.push_back({std::move(source), std::move(replacement)});
    }
    require(!out.empty(), "The decision has no edits.");
    return out;
}

string without_position(string text, const KiCadSExpr& node) {
    const auto* at = node.find("at");
    require(at && node.find_all("at").size() == 1, "A part needs one position.");
    return text.erase(at->byte_start, at->byte_end - at->byte_start);
}

string apply_records(const string& before, const NativeCallout& step) {
    auto pcb = read_kicad_pcb(before);
    KiCadEditSet edits;
    for (const auto& record : step.records) {
        const auto& text = record.replacement;
        const auto node = parse_kicad_sexpr(text);
        const auto& type = node.head();
        const bool part = step.kind == Kind::PlacementBlock || step.kind == Kind::DecouplingMove;
        const bool allowed = part ? type == "footprint" :
            step.kind == Kind::PowerPour ? type == "zone" && !node.find("keepout") :
            step.kind == Kind::CriticalBusRoute && (type == "segment" || type == "via");
        require(allowed && raw(text, node) == text && !node.find("locked"), "Invalid decision record.");
        if (record.source.empty()) {
            require(!part, "Select an existing part.");
            edits.append_raw_elements.push_back(pcb.indent + text);
            continue;
        }
        const auto original = parse_kicad_sexpr(record.source);
        require(original.head() == type && !original.find("locked") && !original.find("keepout"),
                "The source is protected.");
        if (part)
            require(without_position(record.source, original) == without_position(text, node),
                    "Change only the part position or angle.");
        std::size_t index = 0;
        for (std::size_t i = 1; i < pcb.root.size(); ++i) {
            const auto& item = pcb.root.items[i];
            if (before.compare(item.byte_start, item.byte_end - item.byte_start, record.source) != 0) continue;
            require(!index, "The source occurs twice.");
            index = i;
        }
        require(index != 0, "The source changed or is missing.");
        edits.replace_top_level_raw.emplace_back(index, text);
    }
    return pcb.write_with_edits(edits);
}

struct Contact {
    Box bounds;
    string net, object;
    std::vector<string> layers;
    double gap;
};

// Check pad pairs and saved plane copper as well as tracks and vias. Use
// the exact shapes for distance. The boxes only remove distant pairs.
void geometry(NativeFrame& frame, const NativeBoardModel& model, std::set<string>& faults) {
    const auto& pcb = model.pcb;
    std::vector<Contact> contacts;
    std::set<std::size_t> changed;
    if (frame.callout) {
        for (const auto& r : frame.callout->records) {
            for (std::size_t i = 1; i < pcb.root.size(); ++i) {
                const auto& node = pcb.root.items[i];
                if (frame.pcb.compare(node.byte_start, node.byte_end - node.byte_start, r.replacement) == 0)
                    changed.insert(i);
            }
        }
        require(changed.size() == frame.callout->records.size(), "Ambiguous decision output.");
    }
    auto add = [&](std::size_t index, Shape shape, const string& net, const std::vector<string>& layers,
                   double local = 0., string object = {}) {
        const auto box = shape.bbox();
        require(!box.empty() && !layers.empty(), "Missing copper geometry.");
        if (object.empty()) object = pcb.root.items[index].head() + " " + std::to_string(index);
        for (const auto& layer : layers)
            require(model.board.layer_index(layer) >= 0, "Unknown copper layer.");
        const int ni = model.board.net_index(net);
        const double gap = ni < 0 ? 0 : model.board.nets[ni].clearance;
        contacts.push_back({box, net, std::move(object), layers, std::max({local, gap, *model.rules.board_rules.min_clearance_um})});
        frame.bounds_um.add(box);
        frame.copper.push_back(std::move(shape));
        if (changed.contains(index)) {
            auto& c = *frame.callout;
            c.bounds_um.add(box);
            if (c.layer.empty()) c.layer = layers.front();
        }
    };
    for (const auto& z : pcb.zones)
        if (!z.is_keepout)
            for (const auto& f : z.filled_polygons)
                add(z.top_level_index, Shape::polygon(f.pts_um), z.net_name, {f.layer}, z.clearance_um);
    const auto& rules = model.rules.board_rules;
    for (const auto& s : pcb.segments) {
        require(s.width_um > 0 && s.width_um >= rules.min_track_width_um.value_or(0), "Check the track width.");
        add(s.top_level_index, Shape::capsule(s.start_um, s.end_um, s.width_um / 2), s.net_name, {s.layer});
    }
    for (const auto& v : pcb.vias) {
        const bool micro = v.via_type == "micro";
        require(v.size_um > v.drill_um && v.drill_um > 0 &&
                v.drill_um >= (micro ? rules.min_microvia_drill_um : rules.min_via_drill_um).value_or(0) &&
                v.size_um >= (micro ? rules.min_microvia_diameter_um : rules.min_via_diameter_um).value_or(0) &&
                v.size_um - v.drill_um >= 2 * rules.min_via_annular_width_um.value_or(0), "Check the via size.");
        add(v.top_level_index, Shape::circle(v.position_um, v.size_um / 2), v.net_name, v.span_layers);
    }
    auto pads = detail::exact_pad_geometry(pcb);
    for (const auto& fp : pcb.footprints) {
        if (changed.contains(fp.top_level_index)) {
            auto& c = *frame.callout;
            c.layer = fp.layer;
            c.bounds_um.add(fp.position_um);
        }
        for (const auto& p : fp.pads) {
            if (p.pad_type == "np_thru_hole") continue;
            auto& pad = pads.at(&p);
            require(!pad.unverified && !pad.shapes.empty(), "Unknown pad shape.");
            for (auto& shape : pad.shapes)
                add(fp.top_level_index, std::move(shape), p.net_name, p.copper_layers,
                    p.effective_clearance_um(fp).value_or(0), fp.reference + "." + p.pad_number);
        }
    }
    require(!frame.bounds_um.empty(), "The board has no copper.");
    if (frame.callout) {
        auto& c = *frame.callout;
        const auto& b = c.bounds_um;
        require(!b.empty(), "The decision has no geometry.");
        c.anchor_um = {(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2};
    }
    for (std::size_t i = 0; i < contacts.size(); ++i) {
        const auto& a = contacts[i];
        for (std::size_t j = i + 1; j < contacts.size(); ++j) {
            const auto& b = contacts[j];
            if (!a.net.empty() && a.net == b.net) continue;
            const double gap = std::max(a.gap, b.gap);
            if (a.bounds.x1 + gap < b.bounds.x0 || b.bounds.x1 + gap < a.bounds.x0 ||
                a.bounds.y1 + gap < b.bounds.y0 || b.bounds.y1 + gap < a.bounds.y0) continue;
            for (const auto& layer : a.layers)
                if (std::ranges::find(b.layers, layer) != b.layers.end() &&
                    dist_shape_shape(frame.copper[i], frame.copper[j]) + 1e-6 < gap)
                    faults.insert("Clearance " + a.object + " (" + a.net + ") / " + b.object +
                                  " (" + b.net + ") on " + layer);
        }
    }
}
} // namespace

struct NativeTimeline::Checked : NativeFrame {
    ConnectivityPartition groups;
    std::set<string> complete, faults;
};

string NativeCallout::label() const { return "#" + std::to_string(number); }

NativeTimeline::Preview NativeTimeline::scrub(std::size_t step) const { return frames_.at(step); }

NativeTimeline::NativeTimeline(string pcb, string project, string rules)
    : project_(std::move(project)), rules_(std::move(rules)) {
    check(frames_, std::move(pcb), {});
    if (!conflicts_.empty()) throw std::invalid_argument(conflicts_.front().reason);
}

void NativeTimeline::check(History& trial, string pcb, std::optional<NativeCallout> callout) {
    const auto number = trial.size();
    auto rules = parse_kicad_project_rules(project_);
    if (!rules_.empty()) {
        for (const auto& node : parse_kicad_sexpr_list(rules_))
            require(node.head() == "version" || node.head() == "rule", "Unknown project rule record.");
        rules.custom_rules = parse_kicad_dru_rules(rules_, &rules.warnings);
        rules.placement_rules = parse_placement_rules(rules_);
    }
    require(rules.warnings.empty() && rules.board_rules.min_clearance_um.value_or(0) > 0,
            "Check the project clearance and rules.");
    auto m = make_native_board_for_routing(read_kicad_input(pcb, "replay.kicad_pcb"), std::move(rules), rules_);
    require(m.pcb.arcs.empty() && find_unread_kicad_rules(rules_, m.pcb, m.rules).empty(),
            "The replay cannot check an arc or rule.");
    UnifiedAuditOptions options;
    options.raw_dru_text = rules_;
    const auto grade = grade_kicad_pcb(m.pcb, &m.rules, options);
    require(grade.dru_reader_errors.empty(), "The CPU cannot read a rule.");
    auto f = std::make_shared<Checked>();
    f->pcb = std::move(pcb);
    f->callout = std::move(callout);
    f->faults.insert(grade.violation_ids.begin(), grade.violation_ids.end());
    const auto placement = check_placement_legality(extract_placement_board(m.pcb), &m.rules);
    for (const auto& v : placement.violations)
        f->faults.insert(string(placement_violation_kind_to_string(v.kind)) + " " + v.part_ref + " " + v.other_ref);
    const auto zones = check_zone_fills(m.pcb);
    if (zones.has_warnings()) f->faults.insert(zones.missing_fill_message());
    if (!zones.ok) f->faults.insert(zones.refusal_message());
    geometry(*f, m, f->faults);
    bool unknown = false;
    f->groups = extract_connectivity_partition(m.pcb, &unknown);
    require(!unknown, "The CPU cannot verify all pads.");
    RouteResult route;
    route.nets.resize(m.board.nets.size());
    for (std::size_t i = 0; i < m.board.nets.size(); ++i)
        if (m.board.nets[i].pads.size() >= 2 && detail::copper_connected(m.board, route, static_cast<int>(i), true))
            f->complete.insert(m.board.nets[i].name);

    // A route can close one pair and break another on the same net.
    auto preserve = [&](const Checked& old) {
        if (auto lost = find_broken_connectivity_pair(old.groups, f->groups))
            f->faults.insert("Disconnected " + *lost);
        for (const auto& net : old.complete)
            if (!f->complete.contains(net)) f->faults.insert("Open " + net);
    };
    if (number) preserve(*trial.back());
    if (number < frames_.size()) preserve(*frames_[number]);
    for (const auto& fault : f->faults)
        if (!number || !trial.back()->faults.contains(fault))
            conflicts_.push_back({number, fault, {}, {}});
    f->board_sha256 = input_sha256(f->pcb);
    f->timeline_sha256 = f->board_sha256;
    if (f->callout) {
        const auto& c = *f->callout;
        f->timeline_sha256 = input_sha256(trial.back()->timeline_sha256 + f->board_sha256 +
                                          std::to_string(static_cast<int>(c.kind)) + c.rationale);
    }
    trial.push_back(std::move(f));
}

bool NativeTimeline::rebuild(History trial, NativeCallout first, const string* expected) {
    conflicts_.clear();
    try {
        const auto end = std::max(first.number, size());
        while (trial.size() <= end) {
            auto step = trial.size() == first.number ? first : *frames_[trial.size()]->callout;
            step.bounds_um = {};
            step.layer.clear();
            auto pcb = apply_records(trial.back()->pcb, step);
            require(!expected || pcb == *expected, "The writer changed unrelated bytes.");
            require(pcb != trial.back()->pcb, "The decision has no effect.");
            check(trial, std::move(pcb), std::move(step));
        }
    } catch (const std::exception& e) {
        conflicts_.push_back({trial.size(), e.what(), {}, {}});
    }
    if (!conflicts_.empty()) return false;
    frames_.swap(trial);
    return true;
}

bool NativeTimeline::record(Kind kind, string rationale, const string& pcb) {
    NativeCallout step;
    step.number = size() + 1;
    step.kind = kind;
    step.rationale = std::move(rationale);
    try {
        require(!step.rationale.empty(), "Give a reason for the decision.");
        step.records = changes(frames_.back()->pcb, pcb);
    } catch (const std::exception& e) {
        conflicts_ = {{step.number, e.what(), {}, {}}};
        return false;
    }
    const auto added = std::ranges::count_if(step.records, [](const auto& r) { return r.source.empty(); });
    step.delta = "Added " + std::to_string(added) + ", changed " + std::to_string(step.records.size() - added);
    return rebuild(frames_, std::move(step), &pcb);
}

bool NativeTimeline::revise(std::size_t step, const std::vector<string>& replacements) {
    if (!step || step > size() || replacements.size() != frames_[step]->callout->records.size()) {
        conflicts_ = {{step, "Select one decision and supply all its records.", {}, {}}};
        return false;
    }
    auto replacement = *frames_[step]->callout;
    for (std::size_t i = 0; i < replacements.size(); ++i)
        replacement.records[i].replacement = replacements[i];
    return rebuild(History(frames_.begin(), frames_.begin() + step), std::move(replacement));
}

bool NativeTimeline::rebase(const GuiSnapshot& live) {
    History trial;
    try {
        require(size() && live.design && live.design->project.value_or("") == project_ &&
                live.design->rules.value_or("") == rules_, "Check the source and the project rules.");
        conflicts_.clear();
        check(trial, live.design->board, {});
        if (!conflicts_.empty()) return false;
    } catch (const std::exception& e) {
        conflicts_ = {{0, e.what(), {}, {}}};
        return false;
    }
    return rebuild(std::move(trial), *frames_[1]->callout);
}

bool NativeTimeline::commit(GuiDocument& document, std::uint64_t elapsed_ms) const {
    if (!ready() || document.preview()) return false;
    const auto live = document.snapshot();
    if (live.design->board != frames_.front()->pcb || live.design->project.value_or("") != project_ ||
        live.design->rules.value_or("") != rules_) return false;
    GuiBuild build;
    build.elapsed_ms = elapsed_ms;
    for (std::size_t i = 0; i <= size(); ++i) build.frames.push_back(scrub(i));
    document.apply_placement(read_kicad_pcb(frames_.back()->pcb), live.revision, std::move(build));
    return true;
}
} // namespace kr::replay
