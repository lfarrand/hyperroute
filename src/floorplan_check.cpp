// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/floorplan_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include "kr/board_audit.hpp"
#include "kr/copperhead_parity.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/region_infer.hpp"
#include "name_hint.hpp"

namespace kr {

namespace {

// KiCad writes positions to 1 nm. A part that the placer put exactly on a limit can be
// one rounding step past it in the file.
constexpr double kToleranceUm = 0.01;
constexpr double kToleranceDeg = 0.001;

using State = FloorplanRuleState;

std::string quoted(const std::string& s) { return "'" + s + "'"; }

double angle_difference(double a, double b) {
    const double d = std::abs(std::remainder(a - b, 360.0));
    return std::min(d, 360.0 - d);
}

double box_distance(const Box& a, const Box& b) {
    return std::hypot(std::max({0.0, a.x0 - b.x1, b.x0 - a.x1}),
                      std::max({0.0, a.y0 - b.y1, b.y0 - a.y1}));
}

Box copper_world(const PlacerPart& part) {
    if (!part.local_copper_um.empty()) {
        PlacerPart copper = part;
        copper.local_courtyard_um = part.local_copper_um;
        return placer_part_courtyard_world(copper);
    }
    Box box;
    for (const auto& pin : part.pins) {
        const Vec2 p = placer_part_pin_world(part, pin);
        const Vec2 r{pin.pad_radius_um, pin.pad_radius_um};
        box.add(p - r);
        box.add(p + r);
    }
    return box;
}

// The distance from a connector to the named side of the real outline. An overhang is 0.
// Empty if the pads are not inside the outline.
std::optional<double> edge_gap(const std::vector<Vec2>& outline, const PlacerPart& part,
                               const std::string& edge) {
    // Turn the named side to +x.
    const auto turn = [&](Vec2 p) {
        if (edge == "top") return Vec2{p.y, p.x};
        if (edge == "left") return Vec2{-p.x, p.y};
        if (edge == "bottom") return Vec2{-p.y, p.x};
        return p;
    };
    const auto turn_box = [&](const Box& b) {
        Box out;
        out.add(turn({b.x0, b.y0}));
        out.add(turn({b.x1, b.y1}));
        return out;
    };
    const Box copper = turn_box(copper_world(part));
    Box body = turn_box(placer_part_courtyard_world(part));
    body.add(copper);
    const Vec2 c{0.5 * (copper.x0 + copper.x1), 0.5 * (copper.y0 + copper.y1)};

    int crossings = 0;
    double outermost = -std::numeric_limits<double>::infinity();
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const Vec2 a = turn(outline[i]), b = turn(outline[(i + 1) % outline.size()]);
        const auto at = [&](double y) { return a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x); };
        if ((a.y > c.y) != (b.y > c.y) && at(c.y) > c.x) {
            ++crossings;
            outermost = std::max(outermost, at(c.y));
        }
        // The part of this side that is opposite the connector body.
        const double lo = std::max(std::min(a.y, b.y), body.y0);
        const double hi = std::min(std::max(a.y, b.y), body.y1);
        if (lo > hi) continue;
        const std::array<double, 2> ends = a.y == b.y ? std::array{a.x, b.x} : std::array{at(lo), at(hi)};
        for (double x : ends)
            if (x > c.x) nearest = std::min(nearest, x);
    }
    if (crossings % 2 == 0) return std::nullopt;
    // More than one crossing: the board continues after a recess, so this is not its side.
    return std::max(0.0, (crossings > 1 ? outermost : nearest) - body.x1);
}

class Checker {
public:
    Checker(const PlacerBoard& board, const FloorplanSpec& spec, const PlacerOptions& options)
        : spec_(spec), options_(options), board_(board), ids_(resolve_placer_identities(board_)) {}

    FloorplanRuleReport check_parts() {
        part_rules();
        return std::move(report_);
    }

    FloorplanRuleReport run(const KiCadPcb& pcb, const KiCadDesignRules* rules) {
        if (rules && rules->board_rules.min_copper_edge_clearance_um) {
            options_.copper_to_edge_um =
                std::max(options_.copper_to_edge_um, *rules->board_rules.min_copper_edge_clearance_um);
        }
        blocks();
        keep_away();
        adjacency();
        connectors();
        part_rules();
        pin_rules(pcb);
        channel_arrays();
        intent(pcb);
        for (const auto& d : measure_placement_rows(pcb, spec_.intent.rows)) {
            const auto& guide = spec_.intent.rows[d.row];
            const auto& ref = guide.slots[d.slot].reference;
            const auto path = "intent.rows[" + std::to_string(d.row) + "].slots[" + std::to_string(d.slot) + "]";
            auto& r = add(path, d.check, guide.name + "/" + ref, false);
            r.comparison = "abs <=";
            r.limit = guide.tolerance_mm;
            r.measured = d.measured_mm;
            if (!r.measured) {
                r.reason = d.problem;
            } else if (d.within(guide.tolerance_mm)) {
                r.state = State::Met;
            } else {
                r.state = State::NotMet;
                r.reason = "The absolute deviation exceeds the row tolerance";
                r.parts = {ref};
            }
        }
        return std::move(report_);
    }

private:
    struct Members {
        std::vector<std::size_t> parts;
        std::string problem;  // why the block has no usable members
    };

    const FloorplanSpec& spec_;
    PlacerOptions options_;
    const PlacerBoard& board_;
    PlacerIdentityTable ids_;
    std::map<std::string, Members> members_;
    FloorplanRuleReport report_;

    // Empty if exactly one part matches this reference or UUID.
    std::string ref_problem(const std::string& ref) const {
        const PartMatch m = resolve_part_selector(ids_, ref);
        if (m.kind == PartMatchKind::NotFound) return "the board has no part " + quoted(ref);
        if (m.kind == PartMatchKind::Ambiguous) {
            return "the reference " + quoted(ref) + " is ambiguous: " +
                   std::to_string(m.matches.size()) + " parts have it (UUIDs: " +
                   format_uuid_list(m.match_uuids) + ")";
        }
        return {};
    }

    std::string refs_problem(const std::vector<std::string>& refs) const {
        for (const auto& ref : refs)
            if (auto problem = ref_problem(ref); !problem.empty()) return problem;
        return {};
    }

    const PlacerPart& part(const std::string& ref) const {
        const PartMatch m = resolve_part_selector(ids_, ref);
        return board_.parts[m.index];
    }

    bool block_selects_index(const FloorplanBlock& block, std::size_t idx) const {
        for (const auto& r : block.refs) {
            const PartMatch m = resolve_part_selector(ids_, r);
            if (m.kind == PartMatchKind::Unique && m.index == idx) return true;
        }
        const auto& p = board_.parts[idx];
        FloorplanBlock no_refs = block;
        no_refs.refs.clear();
        return floorplan_block_selects(no_refs, p.ref, p.sheet_name, p.group_names, p.component_classes);
    }

    FloorplanRuleResult& add(std::string rule, std::string check, std::string subject, bool hard) {
        FloorplanRuleResult row;
        row.rule = std::move(rule);
        row.check = std::move(check);
        row.subject = std::move(subject);
        row.hard = hard;
        report_.rules.push_back(std::move(row));
        return report_.rules.back();
    }

    // A rule without a limit has nothing to break. It is never hard.
    void no_limit(std::string rule, std::string check, std::string subject, std::string reason) {
        add(std::move(rule), std::move(check), std::move(subject), false).reason = std::move(reason);
    }

    static void set_state(FloorplanRuleResult& row, double measured, double limit, double tolerance,
                          std::string reason) {
        row.measured = measured;
        row.limit = limit;
        const bool met = row.comparison == ">=" ? measured >= limit - tolerance : measured <= limit + tolerance;
        row.state = met ? State::Met : State::NotMet;
        if (!met) row.reason = std::move(reason);
        std::sort(row.parts.begin(), row.parts.end());
        if (met) row.parts.clear();
    }

    static void set_mm(FloorplanRuleResult& row, double measured_um, double limit_um, std::string reason) {
        set_state(row, measured_um / 1000.0, limit_um / 1000.0, kToleranceUm / 1000.0, std::move(reason));
    }

    void blocks() {
        for (std::size_t bi = 0; bi < spec_.blocks.size(); ++bi) {
            const auto& block = spec_.blocks[bi];
            const std::string path = "blocks[" + std::to_string(bi) + "]";
            Members& found = members_[block.name];
            found.problem = selector_problem(block);
            for (std::size_t i = 0; i < board_.parts.size(); ++i) {
                if (block_selects_index(block, i)) found.parts.push_back(i);
            }

            auto& row = add(path, "members", block.name, true);
            row.unit = "parts";
            row.comparison = ">=";
            if (found.problem.empty()) set_state(row, static_cast<double>(found.parts.size()), 1.0, 0.0, "");
            else row.reason = found.problem;

            if (block.hard_fence_um) fence(path, block, found);
            if (block.target_box_um) {
                measure_members(add(path + ".target_box_um", "target_box", block.name, false), found,
                                [box = block.target_box_um->to_box()](const PlacerPart& p) {
                                    return box_distance({p.pos_um.x, p.pos_um.y, p.pos_um.x, p.pos_um.y}, box);
                                },
                                "the position of a member is outside the target box");
            }
            if (block.preferred_side != PlacerSidePreference::Any) {
                auto& side = add(path + ".preferred_side", "preferred_side", block.name, false);
                side.unit = "parts";
                if (!found.problem.empty()) {
                    side.reason = found.problem;
                    continue;
                }
                const auto want = block.preferred_side == PlacerSidePreference::Front ? PlacerSide::Front
                                                                                      : PlacerSide::Back;
                for (std::size_t i : found.parts)
                    if (board_.parts[i].side != want) side.parts.push_back(board_.parts[i].ref);
                set_state(side, static_cast<double>(side.parts.size()), 0.0, 0.0, "a member is on the other side");
            }
        }
    }

    std::string selector_problem(const FloorplanBlock& block) const {
        if (auto problem = refs_problem(block.refs); !problem.empty()) return problem;
        const auto unused = [&](const std::vector<std::string>& names, const char* kind,
                                std::vector<std::string> FloorplanBlock::*field) -> std::string {
            for (const auto& name : names) {
                FloorplanBlock one;
                one.*field = {name};
                if (std::none_of(board_.parts.begin(), board_.parts.end(), [&](const PlacerPart& p) {
                        return floorplan_block_selects(one, p.ref, p.sheet_name, p.group_names, p.component_classes);
                    })) return std::string("the ") + kind + " " + quoted(name) + " selects no part";
            }
            return {};
        };
        if (auto p = unused(block.ref_globs, "glob", &FloorplanBlock::ref_globs); !p.empty()) return p;
        if (auto p = unused(block.sheet_names, "sheet name", &FloorplanBlock::sheet_names); !p.empty()) return p;
        if (auto p = unused(block.group_names, "group name", &FloorplanBlock::group_names); !p.empty()) return p;
        if (block.refs.empty() && block.ref_globs.empty() && block.sheet_names.empty() && block.group_names.empty())
            return "the block has no parts";
        return {};
    }

    // Report the largest distance and name each part that has one.
    template <class Distance>
    void measure_members(FloorplanRuleResult& row, const Members& found, Distance distance_um, std::string reason) {
        if (!found.problem.empty()) {
            row.reason = found.problem;
            return;
        }
        double worst = 0.0;
        for (std::size_t i : found.parts) {
            const double d = distance_um(board_.parts[i]);
            worst = std::max(worst, d);
            if (d > kToleranceUm) row.parts.push_back(board_.parts[i].ref);
        }
        set_mm(row, worst, 0.0, std::move(reason));
    }

    void fence(const std::string& path, const FloorplanBlock& block, const Members& found) {
        const Box box = block.hard_fence_um->to_box();
        measure_members(add(path + ".hard_fence_um", "hard_fence", block.name, true), found,
                        [&](const PlacerPart& p) {
                            const Box c = placer_part_courtyard_world(p);
                            return std::max({0.0, box.x0 - c.x0, box.y0 - c.y0, c.x1 - box.x1, c.y1 - box.y1});
                        },
                        "the courtyard of a member is outside the fence");
        if (!block.hard_fence_exclusive) return;
        Members others;
        others.problem = found.problem;
        for (std::size_t i = 0, next = 0; i < board_.parts.size(); ++i) {
            if (next < found.parts.size() && found.parts[next] == i) ++next;
            else others.parts.push_back(i);
        }
        measure_members(add(path + ".hard_fence_exclusive", "hard_fence_exclusive", block.name, true), others,
                        [&](const PlacerPart& p) {
                            const Box c = placer_part_courtyard_world(p);
                            return std::max(0.0, std::min({box.x1 - c.x0, c.x1 - box.x0, box.y1 - c.y0, c.y1 - box.y0}));
                        },
                        "a part that is not a member is in the fence");
    }

    std::string pair_problem(const std::string& a, const std::string& b) const {
        for (const auto* name : {&a, &b}) {
            const auto it = members_.find(*name);
            if (it == members_.end()) return "the file has no block " + quoted(*name);
            if (!it->second.problem.empty()) return "block " + quoted(*name) + ": " + it->second.problem;
        }
        return {};
    }

    void keep_away() {
        for (std::size_t i = 0; i < spec_.keep_away.size(); ++i) {
            const auto& rule = spec_.keep_away[i];
            auto& row = add("keep_away[" + std::to_string(i) + "]", "keep_away",
                            rule.block_a + " to " + rule.block_b, rule.hard);
            row.comparison = ">=";
            row.limit = rule.min_distance_um / 1000.0;
            row.reason = pair_problem(rule.block_a, rule.block_b);
            if (!row.reason.empty()) continue;
            double nearest = std::numeric_limits<double>::infinity();
            std::set<std::string> close;
            for (std::size_t a : members_.at(rule.block_a).parts) {
                const Box box = placer_part_courtyard_world(board_.parts[a]);
                for (std::size_t b : members_.at(rule.block_b).parts) {
                    if (a == b) continue;
                    const double d = box_distance(box, placer_part_courtyard_world(board_.parts[b]));
                    nearest = std::min(nearest, d);
                    if (d < rule.min_distance_um - kToleranceUm)
                        close.insert({board_.parts[a].ref, board_.parts[b].ref});
                }
            }
            if (!std::isfinite(nearest)) {
                row.reason = "the two blocks have only the same part";
                continue;
            }
            row.parts.assign(close.begin(), close.end());
            set_mm(row, nearest, rule.min_distance_um, "the courtyards are too close");
        }
    }

    void adjacency() {
        for (std::size_t i = 0; i < spec_.adjacency.size(); ++i) {
            const auto& rule = spec_.adjacency[i];
            const std::string path = "adjacency[" + std::to_string(i) + "]";
            const std::string subject = rule.block_a + " to " + rule.block_b;
            if (!(rule.max_distance_um > 0.0)) {
                no_limit(path, "adjacency", subject, "the rule has no max_distance_um");
                continue;
            }
            auto& row = add(path, "adjacency", subject, false);
            row.limit = rule.max_distance_um / 1000.0;
            row.reason = pair_problem(rule.block_a, rule.block_b);
            if (!row.reason.empty()) continue;
            // The placer pulls the mean positions of the two blocks together.
            const auto center = [&](const std::string& name) {
                Vec2 sum;
                const auto& parts = members_.at(name).parts;
                for (std::size_t p : parts) sum = sum + board_.parts[p].pos_um;
                return sum * (1.0 / static_cast<double>(parts.size()));
            };
            set_mm(row, norm(center(rule.block_a) - center(rule.block_b)), rule.max_distance_um,
                   "the block centers are too far apart");
        }
    }

    void connectors() {
        for (std::size_t i = 0; i < spec_.connectors.size(); ++i) {
            const auto& rule = spec_.connectors[i];
            const std::string path = "connectors[" + std::to_string(i) + "]";
            if (rule.edge == "none") {
                no_limit(path + ".edge", "connector_edge", rule.ref, "the edge 'none' turns the rule off");
                continue;
            }
            const std::string problem = ref_problem(rule.ref);
            auto& row = add(path + ".edge", "connector_edge", rule.ref + " to " + rule.edge, true);
            // The same limit as the default margin of a part rule. The placer can need more.
            const double limit_um =
                std::max(1000.0 * FloorplanPartRule{}.edge_margin_mm, options_.copper_to_edge_um + 250.0);
            row.limit = limit_um / 1000.0;
            if (!problem.empty()) row.reason = problem;
            else if (!board_.has_valid_outline()) row.reason = "the board has no closed outline";
            else if (part(rule.ref).pins.empty()) row.reason = "the connector has no copper pad";
            else if (const auto gap = edge_gap(board_.outline_um, part(rule.ref), rule.edge)) {
                row.parts = {rule.ref};
                set_mm(row, *gap, limit_um, "the connector is not at the " + rule.edge + " edge");
            } else {
                row.state = State::NotMet;
                row.parts = {rule.ref};
                row.reason = "the connector pads are outside the board";
            }
            if (!rule.angle_deg) continue;
            auto& turn = add(path + ".angle_deg", "connector_angle", rule.ref, true);
            turn.unit = "deg";
            turn.reason = problem;
            if (!problem.empty()) continue;
            turn.parts = {rule.ref};
            set_state(turn, angle_difference(part(rule.ref).angle_deg, *rule.angle_deg), 0.0, kToleranceDeg,
                      "the connector does not have the angle " + std::to_string(*rule.angle_deg));
        }
    }

    void part_rules() {
        const auto measured = evaluate_part_floorplan_rules(board_, spec_).measurements;
        const auto find = [&](std::size_t rule, std::string_view check) -> const PartRuleMeasurement* {
            for (const auto& m : measured)
                if (m.rule == rule && m.check == check) return &m;
            return nullptr;
        };
        for (std::size_t i = 0; i < spec_.part_rules.size(); ++i) {
            const auto& rule = spec_.part_rules[i];
            const std::string path = "part_rules[" + std::to_string(i) + "]";
            const std::string problem = ref_problem(rule.ref);
            bool any = false;
            const auto check = [&](const char* field, const char* name, std::string subject, double limit_mm,
                                   const std::string& blocked, const char* no_measurement, const char* reason) {
                any = true;
                auto& row = add(path + "." + field, name, std::move(subject), true);
                row.limit = limit_mm;
                const auto* m = find(i, name);
                if (!blocked.empty()) row.reason = blocked;
                else if (!m) row.reason = no_measurement;
                else {
                    row.parts = {rule.ref};
                    set_mm(row, 1000.0 * m->measured_mm, 1000.0 * m->limit_mm, reason);
                }
            };
            if (rule.fixed_point_um) {
                check("fixed_point_mm", "fixed_point", rule.ref, 0.05, problem, "",
                      "the part is not at the fixed point");
            }
            if (!rule.board_edge.empty()) {
                check("board_edge", "board_edge", rule.ref + " to " + rule.board_edge, rule.edge_margin_mm, problem,
                      "the board has no closed outline", "the part is too far from the board edge");
            }
            const std::string anchor = rule.attach_to_part + (rule.attach_to_pin.empty() ? "" : "." + rule.attach_to_pin);
            if (rule.max_distance_mm > 0.0 && !rule.attach_to_part.empty()) {
                const std::string missing = "part " + quoted(rule.attach_to_part) + " has no pad or net " +
                                            quoted(rule.attach_to_pin);
                check("max_distance_mm", "max_distance", rule.ref + " to " + anchor, rule.max_distance_mm,
                      problem.empty() ? ref_problem(rule.attach_to_part) : problem, missing.c_str(),
                      "the part is too far from its anchor");
            } else if (rule.max_distance_mm > 0.0 || !anchor.empty()) {
                any = true;
                no_limit(path + ".max_distance_mm", "max_distance", rule.ref,
                         rule.attach_to_part.empty() ? "the rule does not name the anchor part"
                                                     : "the rule has no max_distance_mm");
            }
            if (!any) no_limit(path, "part_rule", rule.ref, "the rule has no condition");
        }
    }

    void pin_rules(const KiCadPcb& pcb) {
        if (spec_.pin_rules.empty()) return;
        FloorplanSpec pins;
        add_critical_pin_rules(pins.decoupling, build_infer_board_from_kicad_pcb(pcb), {}, spec_.pin_rules);
        for (auto& rule : pins.decoupling.rules) rule.weight = 0.0;
        const auto report = evaluate_decoupling(board_, pins, options_, {});
        for (std::size_t i = 0; i < spec_.pin_rules.size(); ++i) {
            const auto& rule = spec_.pin_rules[i];
            if (rule.target.empty()) continue;
            auto& row = add("pin_rules[" + std::to_string(i) + "]", "pin_distance",
                            rule.ref + " to " + rule.target + "." + rule.pin, false);
            const auto found = std::find_if(report.critical_parts.begin(), report.critical_parts.end(),
                [&](const auto& entry) {
                    return entry.rule.cap_ref == rule.ref && entry.rule.ic_ref == rule.target && entry.rule.pin == rule.pin;
                });
            if (found == report.critical_parts.end()) {
                row.reason = "The two parts need unique references and a common net at the pin.";
                continue;
            }
            row.parts = {rule.ref, rule.target};
            set_mm(row, found->distance_um, found->rule.limit_um, "The part is too far from the pin.");
        }
    }

    void channel_arrays() {
        for (std::size_t i = 0; i < spec_.channel_arrays.size(); ++i) {
            const auto& array = spec_.channel_arrays[i];
            const std::string path = "channel_arrays[" + std::to_string(i) + "]";
            if (array.mode == ChannelArrayMode::Free) {
                no_limit(path, "channel_position", array.name, "the mode 'free' has no limit");
                continue;
            }
            const bool hard = array.mode == ChannelArrayMode::Hard;
            auto& row = add(path, "channel_position", array.name, hard);
            for (const auto& slice : array.slices)
                if (row.reason.empty()) row.reason = refs_problem(slice.refs);
            if (!row.reason.empty()) continue;

            // The resolver refuses a locked part because the placer cannot move it. Here nothing moves.
            PlacerBoard board = board_;
            for (auto& p : board.parts) p.locked = false;
            PlacerOptions options = options_;
            options.allow_side_flip = true;
            FloorplanSpec one;
            one.channel_arrays = {array};
            std::vector<ResolvedChannelArray> resolved;
            if (!resolve_channel_arrays(board, one, options, resolved, &row.reason)) continue;
            const auto& slots = resolved.front().slots;
            if (slots.empty()) {
                row.reason = "the array has no slots";
                continue;
            }
            // The placer can move the full array. Thus measure each slot from the first one.
            const Vec2 origin = part(slots.front().ref).pos_um - slots.front().local_slot_offset_um;
            double error = 0.0, turn = 0.0;
            std::vector<std::string> turned, wrong_side;
            bool names_side = false;
            for (const auto& slot : slots) {
                const auto& p = part(slot.ref);
                const double d = norm(p.pos_um - origin - slot.local_slot_offset_um);
                const double a = angle_difference(p.angle_deg, slot.rotation_deg);
                error = std::max(error, d);
                turn = std::max(turn, a);
                if (d > kToleranceUm) row.parts.push_back(slot.ref);
                if (a > kToleranceDeg) turned.push_back(slot.ref);
                if (slot.side == ChannelArraySide::Any) continue;
                names_side = true;
                if ((slot.side == ChannelArraySide::Back) != (p.side == PlacerSide::Back)) wrong_side.push_back(slot.ref);
            }
            set_mm(row, error, 0.0, "a part is not in its slot");
            auto& angle = add(path + ".rotation_deg", "channel_angle", array.name, hard);
            angle.unit = "deg";
            angle.parts = std::move(turned);
            set_state(angle, turn, 0.0, kToleranceDeg, "a part does not have the angle of its role");
            if (names_side) {
                auto& side = add(path + ".side", "channel_side", array.name, hard);
                side.unit = "parts";
                side.parts = std::move(wrong_side);
                set_state(side, static_cast<double>(side.parts.size()), 0.0, 0.0, "a part is not on the side of its role");
            }
            if (array.origin_um) {
                // The placer uses a different origin if this one is not legal.
                set_mm(add(path + ".origin_um", "channel_origin", array.name, false), norm(origin - *array.origin_um),
                       0.0, "the array does not start at its origin");
            }
        }
    }

    // Item 102 makes the measurement. A bad reference gets its reason here, because the
    // audit gives one reason for an unknown part and for a shared reference.
    void add_audit(const KiCadPcb& pcb, const std::string& path, const PlacementIntent& one,
                   const std::string& problem) {
        for (const auto& m : audit_placement_intent(pcb, one)) {
            // A missing limit is -1. The audit then has no permitted value.
            auto& row = add(path + (m.check == "chain_order" ? ".refs" : m.check == "chain_detour" ? ".max_detour_ratio" : ""),
                            m.check, m.subject, m.permitted.has_value());
            row.unit = m.unit;
            row.comparison = m.comparison;
            row.measured = m.measured;
            row.limit = m.permitted;
            if (m.status == "pass") {
                row.state = State::Met;
            } else if (m.status == "fail") {
                row.state = State::NotMet;
                row.reason = "the measured value breaks the limit";
            } else {
                row.reason = !m.permitted ? "the rule has no limit" : problem.empty() ? m.reason : problem;
            }
        }
    }

    void intent(const KiCadPcb& pcb) {
        const auto& all = spec_.intent;
        const auto path = [](const char* list, std::size_t i) {
            return std::string("intent.") + list + "[" + std::to_string(i) + "]";
        };
        for (std::size_t i = 0; i < all.hot_loops.size(); ++i) {
            PlacementIntent one;
            one.hot_loops = {all.hot_loops[i]};
            std::vector<std::string> refs;
            for (const auto& contact : all.hot_loops[i].contacts) refs.push_back(contact.reference);
            add_audit(pcb, path("hot_loops", i), one, refs_problem(refs));
        }
        for (std::size_t i = 0; i < all.chains.size(); ++i) {
            PlacementIntent one;
            one.chains = {all.chains[i]};
            add_audit(pcb, path("chains", i), one, refs_problem(all.chains[i].references));
        }
        for (const auto& limit : all.crystal_min_edge_mm) {
            PlacementIntent one;
            one.crystal_min_edge_mm = {limit};
            add_audit(pcb, "intent.crystal_min_edge_mm." + limit.first, one, ref_problem(limit.first));
        }
        for (const auto& limit : all.radio_max_edge_mm) {
            PlacementIntent one;
            one.radio_max_edge_mm = {limit};
            add_audit(pcb, "intent.radio_max_edge_mm." + limit.first, one, ref_problem(limit.first));
        }
        for (std::size_t i = 0; i < all.blocks.size(); ++i) {
            const auto& block = all.blocks[i];
            const std::string problem = refs_problem(block.members);
            if (block.foreign_parts.empty())
                no_limit(path("blocks", i), "foreign_block_intrusion", block.name, "the rule names no foreign part");
            for (std::size_t k = 0; k < block.foreign_parts.size(); ++k) {
                PlacementIntent one;
                one.blocks = {{block.name, block.members, {block.foreign_parts[k]}}};
                add_audit(pcb, path("blocks", i) + ".foreign_refs[" + std::to_string(k) + "]", one,
                          problem.empty() ? ref_problem(block.foreign_parts[k]) : problem);
            }
        }
    }
};

}  // namespace

FloorplanRuleReport check_floorplan_rules(const KiCadPcb& pcb, const FloorplanSpec& floorplan,
                                          const KiCadDesignRules* rules, const PlacerOptions& options) {
    const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb, rules);
    return Checker(board, floorplan, options).run(pcb, rules);
}

FloorplanRuleReport check_placer_part_rules(const PlacerBoard& board, const FloorplanSpec& floorplan) {
    return Checker(board, floorplan, {}).check_parts();
}

std::string floorplan_rule_messages(const FloorplanRuleReport& report) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3);
    for (const auto& r : report.rules) {
        if (r.state == State::Met) continue;
        os << "floorplan: " << detail::single_line(r.rule) << ": " << floorplan_rule_state_name(r.state)
           << (r.hard ? "" : " (soft)") << ": " << detail::single_line(r.subject) << ": "
           << detail::single_line(r.reason);
        if (r.measured && r.limit)
            os << " (measured " << *r.measured << ", limit " << r.comparison << " " << *r.limit << " " << r.unit << ")";
        os << "\n";
    }
    os << "floorplan: " << report.count(State::Met) << " met, " << report.count(State::NotMet) << " not met, "
       << report.count(State::NotChecked) << " not checked\n";
    return os.str();
}

}  // namespace kr
