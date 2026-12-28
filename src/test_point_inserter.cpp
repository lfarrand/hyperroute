// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/test_point_inserter.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "kr/audit_report.hpp"
#include "kr/dru_rules.hpp"
#include "kr/footprint_gen.hpp"
#include "kr/placement_io.hpp"
#include "kr/schematic_writer.hpp"

namespace kr {
namespace {

using Anchors = std::set<std::tuple<std::string, double, double>>;

struct Obstacle {
    Shape shape;
    std::string net;
    double gap = 0;
    bool reserved = false;
};

struct Scene {
    std::vector<std::vector<Vec2>> contours;
    std::map<std::string, std::vector<Obstacle>> obstacles;
    std::map<std::string, Anchors> anchors;
    std::string error;
};

void track(Scene& scene, const KiCadSegment& s, bool reserve = false) {
    scene.obstacles[s.layer].push_back({Shape::capsule(s.start_um, s.end_um, s.width_um / 2),
                                        reserve ? "" : s.net_name, 0, reserve});
}

Scene geometry(const KiCadPcb& pcb, const TestPointOptions& opt, const DruRuleEngine& rules) {
    Scene scene;
    scene.contours = detail::density_contours(pcb);
    if (scene.contours.empty()) scene.error = "incomplete_outline";
    const auto pads = detail::exact_pad_geometry(pcb);
    const auto board = extract_placement_board(pcb);
    const double hole = rules.hole_clearance_bound_um();
    for (const std::string side : {"F.Cu", "B.Cu"}) {
        if (!pcb.find_layer(side) || (opt.profile.side != "Both" && opt.profile.side != side)) continue;
        auto& objects = scene.obstacles[side];
        const auto anchor = [&](const std::string& net, Vec2 p) {
            scene.anchors[net].emplace(side, std::round(p.x * 1000) / 1000, std::round(p.y * 1000) / 1000);
        };
        const auto graphics = [&](const KiCadSExpr& root, const KiCadFootprint* fp) {
            for (const auto& item : root.items) {
                const auto& kind = item.head();
                const auto* layer = item.find("layer");
                if ((!kind.starts_with("gr_") && !kind.starts_with("fp_") && kind != "property") ||
                    !layer || layer->atom_at(1) != side) continue;
                std::vector<Shape> shapes;
                if (!detail::copper_graphic_shapes(item, fp, shapes)) scene.error = "unknown_copper";
                for (auto& shape : shapes) objects.push_back({std::move(shape), ""});
            }
        };
        graphics(pcb.root, nullptr);
        for (const auto& fp : pcb.footprints) {
            const auto& record = pcb.root.items.at(fp.top_level_index);
            graphics(record, &fp);
            for (const auto* pad : record.find_all("pad"))
                if (pad->find("padstack")) scene.error = "unknown_copper";
            for (const auto& pad : fp.pads) {
                if (auto drill = pad.hole_shape_world()) objects.push_back({*drill, pad.net_name, hole});
                if (!pad.on_layer(side) || pad.pad_type == "np_thru_hole") continue;
                const auto& geom = pads.at(&pad);
                if (geom.unverified || geom.shapes.empty()) scene.error = "unknown_copper";
                const Vec2 center = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
                for (const auto& shape : geom.shapes) {
                    objects.push_back({shape, pad.net_name, pad.effective_clearance_um(fp).value_or(0)});
                    if (dist_point_shape(center, shape) == 0) anchor(pad.net_name, center);
                }
            }
        }
        for (const auto& via : pcb.vias) {
            if (!via.spans_layer(side)) continue;
            objects.push_back({Shape::circle(via.position_um, via.size_um / 2), via.net_name, hole});
            if (!via.padstack_raw.empty()) scene.error = "unknown_copper";
            if (!via.remove_unused_layers || via.keep_end_layers) anchor(via.net_name, via.position_um);
        }
        for (const auto& s : pcb.segments) {
            if (s.layer != side) continue;
            track(scene, s);
            anchor(s.net_name, s.start_um);
            anchor(s.net_name, s.end_um);
            anchor(s.net_name, (s.start_um + s.end_um) * 0.5);
        }
        for (const auto& arc : pcb.arcs) {
            if (arc.layer != side) continue;
            for (const auto& chord : arc.chords(true)) track(scene, chord);
            for (auto p : {arc.start_um, arc.mid_um, arc.end_um}) anchor(arc.net_name, p);
        }
        // Protect outlines as well as the current fill. A refill must not consume a stub.
        for (const auto& z : pcb.zones) {
            if (z.on_layer(side)) objects.push_back({z.area(), "", z.clearance_um});
            for (const auto& fill : z.filled_polygons)
                if (fill.layer == side) objects.push_back({Shape::polygon(fill.pts_um), "", z.clearance_um});
        }
        for (const auto& area : board.keepouts)
            if (area.applies_to_side(side == "F.Cu" ? PlacementSide::Front : PlacementSide::Back))
                objects.push_back({Shape::polygon(area.outline_um, area.cutouts_um), ""});
    }
    for (const auto& s : opt.open_paths) track(scene, s, true);
    return scene;
}

std::vector<KiCadSegment> positions(const KiCadNet& net, const Anchors& anchors, const TestPointOptions& opt) {
    std::vector<KiCadSegment> result;
    // Four rings, eight compass directions. Round toward the anchor on the 1 nm lattice.
    for (int ring = 1; ring <= 4; ++ring) {
        for (const auto& [side, x, y] : anchors) {
            for (Vec2 d : {Vec2{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}) {
                if (result.size() == opt.candidates_per_net) return result;
                KiCadSegment s;
                s.net_name = net.name;
                s.net_id = net.id;
                s.layer = side;
                s.width_um = std::ceil(opt.width_um * 1000) / 1000;
                s.start_um = {x, y};
                s.end_um = s.start_um + d * (std::floor(opt.max_stub_um * ring * 250 / norm(d)) / 1000);
                if (s.length_um() > 0 && s.length_um() <= opt.max_stub_um) result.push_back(s);
            }
        }
    }
    return result;
}

enum class Check { Clear, Collision, Reserved };

Check free_area(const Scene& scene, const KiCadSegment& s, double radius, double gap, double edge,
                const TestAccessReport& access) {
    for (const auto& [name, row] : access.nets)
        for (const auto& target : row.targets)
            if (norm(s.end_um - target.position_um) < access.profile.min_pitch_um) return Check::Collision;

    bool inside = false;
    for (const auto& loop : scene.contours) {
        if (point_in_polygon(s.end_um, loop)) inside = !inside;
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const auto a = loop[i], b = loop[(i + 1) % loop.size()];
            if (dist_point_segment(s.end_um, a, b) < radius + edge ||
                dist_segment_segment(s.start_um, s.end_um, a, b) < s.width_um / 2 + edge)
                return Check::Collision;
        }
    }
    if (!inside) return Check::Collision;
    for (const auto& o : scene.obstacles.at(s.layer)) {
        const double limit = std::max(gap, o.gap) + 10;
        // The stub must touch its own net. The probe land needs free area even on that net.
        if (dist_point_shape(s.end_um, o.shape) < radius + limit ||
            (s.net_name != o.net && segment_closer_than(s.start_um, s.end_um, o.shape, s.width_um / 2 + limit)))
            return o.reserved ? Check::Reserved : Check::Collision;
    }
    return Check::Clear;
}

std::string footprint(const KiCadPcb& pcb, const KiCadSegment& s, const std::string& ref, double diameter) {
    const auto mm = [](double um) { return format_nm_as_mm(std::llround(um * 1000)); };
    const std::string at = mm(s.end_um.x) + " " + mm(s.end_um.y);
    const std::string side = s.layer.substr(0, 1);
    const std::string key = ref + "|" + s.layer + "|" + at + "|" + s.net_name;
    const auto uuid = [&](const char* scope) {
        return " (uuid " + quote_kicad_string(deterministic_schematic_uuid(scope, key)) + ")";
    };
    // A custom diameter has no matching library part. Keep this footprint local to the board.
    const auto net = (pcb.uses_named_nets ? "" : std::to_string(s.net_id) + " ") + quote_kicad_string(s.net_name);
    return pcb.indent + "(footprint \"HyperRoute_TestPoint_D" + mm(diameter) + "mm\" (layer \"" +
           s.layer + "\")" + uuid("test-point") + " (at " + at + ") (property \"Reference\" \"" + ref +
           "\" (at 0 0) (layer \"" + side + ".SilkS\") (hide yes))"
           " (attr smd board_only exclude_from_pos_files exclude_from_bom)"
           " (pad \"1\" smd circle (at 0 0) (size " + mm(diameter) + " " + mm(diameter) +
           ") (property pad_prop_testpoint) (layers \"" + s.layer + "\" \"" + side + ".Mask\") (net " +
           net + ")" + uuid("test-point-pad") + "))";
}

TestAccessReport audit(const KiCadPcb& pcb, const TestPointOptions& opt) {
    return audit_test_access(pcb, opt.profile, opt.do_not_probe, opt.heights);
}

std::size_t count_access(const TestAccessReport& report) {
    return std::count_if(report.nets.begin(), report.nets.end(),
                         [](const auto& entry) { return !entry.second.targets.empty(); });
}

bool retained(const TestAccessReport& before, const TestAccessReport& after) {
    for (const auto& [name, row] : before.nets) {
        const auto& targets = after.nets.at(name).targets;
        for (const auto& old : row.targets)
            if (std::none_of(targets.begin(), targets.end(), [&](const auto& t) {
                    return t.id == old.id && t.side == old.side && norm(t.position_um - old.position_um) == 0;
                })) return false;
    }
    return true;
}

std::vector<KiCadSegment> candidates(const Scene& scene, const KiCadPcb& pcb, const KiCadNet& net,
                                     const TestPointOptions& opt, const TestAccessReport& access,
                                     const DruRuleEngine& rules, double diameter, std::string& reason) {
    if (!scene.anchors.contains(net.name)) return {};
    const auto all = positions(net, scene.anchors.at(net.name), opt);
    const int ni = rules.net_index(net.name);
    const double gap = std::max(opt.clearance_um, rules.net_pair_clearance_bound_um(ni));
    const double edge = std::max(gap, opt.rules.board_rules.min_copper_edge_clearance_um.value_or(0)) + 10;
    std::vector<Check> checks(all.size());
    const auto workers = std::min<std::size_t>({opt.threads, all.size(), 32});
    const auto check = [&](std::size_t first) {
        for (auto i = first; i < all.size(); i += workers)
            checks[i] = free_area(scene, all[i], diameter / 2, gap, edge, access);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, check, i));
    check(0);
    for (auto& job : jobs) job.get();

    // One audit checks mask openings and height clearance for all alternatives.
    // Pitch conflicts between alternatives are harmless. Only one can enter the board.
    KiCadEditSet batch;
    std::vector<std::pair<std::string, std::size_t>> ids;
    std::size_t number = 1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (checks[i] == Check::Reserved) reason = "open_path";
        if (checks[i] != Check::Clear) continue;
        const auto& s = all[i];
        const int li = rules.layer_index(s.layer);
        const auto span = std::make_pair(s.start_um, s.end_um);
        const auto width = rules.query_track_width({ni, li, DruItemType::Track, s.end_um, span});
        if (width.conflict || s.width_um < width.min_um.value_or(0) || s.width_um > width.max_um.value_or(s.width_um) ||
            !rules.check_solder_mask_clearance(s.end_um, s.end_um, diameter / 2, li, ni, 10).clear ||
            !rules.check_solder_mask_clearance(s.start_um, s.end_um, s.width_um / 2, li, ni, 10).clear ||
            rules.query_disallow(DruItemType::Pad, ni, li, s.end_um).disallowed ||
            rules.query_disallow(DruItemType::Track, ni, li, s.end_um, span).disallowed) continue;
        std::string ref;
        do { ref = "TP" + std::to_string(number++); } while (pcb.find_footprint(ref));
        batch.append_raw_elements.push_back(footprint(pcb, s, ref, diameter));
        ids.emplace_back(ref + ".1", i);
    }
    if (ids.empty()) return {};
    const auto view = audit(read_kicad_pcb(pcb.write_with_edits(batch)), opt);
    const auto& row = view.nets.at(net.name);
    std::set<std::string> valid;
    for (const auto* choices : {&row.targets, &row.pitch_conflicts})
        for (const auto& t : *choices) valid.insert(t.id);
    std::vector<KiCadSegment> result;
    for (const auto& [id, i] : ids)
        if (valid.contains(id)) result.push_back(all[i]);
    return result;
}

bool open_without_path(const KiCadPcb& pcb, const TestPointOptions& opt) {
    KiCadEditSet plan;
    plan.add_segments = opt.open_paths;
    for (auto& s : plan.add_segments) {
        const auto* net = pcb.find_net(s.net_name);
        if (!std::isfinite(s.width_um) || s.width_um < 0.001 || !std::isfinite(s.length_um()) ||
            !net || s.net_name.empty() || !pcb.find_layer(s.layer))
            throw std::invalid_argument("Check the width, net and layer of each reserved path.");
        s.net_id = net->id;
    }
    const auto parts = plan.empty() ? extract_connectivity_partition(pcb)
                                    : extract_connectivity_partition(read_kicad_pcb(pcb.write_with_edits(plan)));
    for (const auto& [name, p] : parts)
        if (std::any_of(p.component_ids.begin(), p.component_ids.end(), [](int id) { return id != 0; })) return true;
    return false;
}

}  // namespace

TestPointInsertion insert_test_points(const KiCadPcb& pcb, const TestPointOptions& opt) {
    TestPointInsertion result;
    result.board_text = pcb.serialize();
    auto access = audit(pcb, opt);
    result.access_before = result.access_after = count_access(access);
    if (!opt.enabled) return result;

    std::vector<std::string> pending;
    for (const auto& [name, row] : access.nets) {
        if (row.do_not_probe) result.skipped[name] = "do_not_probe";
        else if (!row.targets.empty()) continue;
        else if (opt.high_speed.contains(name)) result.skipped[name] = "high_speed";
        else if (opt.high_voltage.contains(name)) result.skipped[name] = "high_voltage";
        else if (!opt.budget) result.skipped[name] = "budget";
        else pending.push_back(name);
    }
    if (pending.empty()) return result;
    if (!std::isfinite(opt.max_stub_um) || opt.max_stub_um <= 0 || !std::isfinite(opt.width_um) ||
        opt.width_um < 0.001 || !std::isfinite(opt.clearance_um) || opt.clearance_um < 0 ||
        !opt.threads || !opt.candidates_per_net) throw std::invalid_argument("Check the test point limits.");

    if (open_without_path(pcb, opt)) {
        for (const auto& name : pending) result.skipped[name] = "unreserved_connection";
        return result;
    }
    DruEngineConfig cfg;
    cfg.raw_dru_text = opt.raw_dru_text;
    const auto rules = DruRuleEngine::compile(pcb, opt.rules, cfg);
    auto scene = geometry(pcb, opt, rules);
    if (!rules.ok()) scene.error = "invalid_rules";
    if (!scene.error.empty()) {
        for (const auto& name : pending) result.skipped[name] = scene.error;
        return result;
    }
    const auto* setup = pcb.root.find("setup");
    const auto* mask = setup ? setup->find("pad_to_mask_clearance") : nullptr;
    const double shrink = mask ? std::max(0.0, -1000 * mask->number_at(1)) : 0;
    const double diameter = std::ceil((opt.profile.min_diameter_um + 2 * shrink) * 1000) / 1000;
    UnifiedAuditOptions checks;
    checks.raw_dru_text = opt.raw_dru_text;
    auto grade = grade_kicad_pcb(pcb, &opt.rules, checks);
    KiCadPcb current = pcb;
    std::size_t number = 1;
    for (const auto& name : pending) {
        if (result.added.size() == opt.budget) {
            result.skipped[name] = "budget";
            continue;
        }
        const auto* net = current.find_net(name);
        auto& reason = result.skipped[name];
        reason = "no_free_area";
        if (!net) continue;
        auto& choices = result.candidates[name];
        choices = candidates(scene, current, *net, opt, access, rules, diameter, reason);
        while (current.find_footprint("TP" + std::to_string(number))) ++number;
        const auto ref = "TP" + std::to_string(number);
        for (const auto& s : choices) {
            KiCadEditSet edit;
            edit.add_segments.push_back(s);
            edit.append_raw_elements.push_back(footprint(current, s, ref, diameter));
            auto trial = read_kicad_pcb(current.write_with_edits(edit));
            auto next = audit(trial, opt);
            const auto& targets = next.nets.at(name).targets;
            const auto target = std::find_if(targets.begin(), targets.end(),
                                             [&](const auto& t) { return t.id == ref + ".1"; });
            reason = "access_conflict";
            if (target == targets.end() || !retained(access, next)) continue;

            reason = "trial_rejected";
            auto after = grade_kicad_pcb(trial, &opt.rules, checks);
            if (!after.dru_reader_errors.empty() || after.unrouted_connections > grade.unrouted_connections ||
                !std::includes(grade.violation_ids.begin(), grade.violation_ids.end(),
                               after.violation_ids.begin(), after.violation_ids.end()) ||
                (opt.accept_trial && !opt.accept_trial(current, trial))) continue;

            // Publish only a complete pad and stub. No rollback edit touches the original bytes.
            result.added.emplace(name, *target);
            result.skipped.erase(name);
            scene.obstacles.at(s.layer).push_back({Shape::circle(s.end_um, diameter / 2), name});
            track(scene, s);
            current = std::move(trial);
            access = std::move(next);
            grade = std::move(after);
            break;
        }
    }
    result.access_after = count_access(access);
    result.board_text = std::move(current.raw_text);
    return result;
}

}  // namespace kr
