// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/live_process_rules.hpp"

#include "insulation_surface.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

// Refresh every constrained path, including old neighbours after a deletion
// and unchanged traces over a refilled plane. Never inherit electrical markers.
std::optional<SiReport> electrical_review(const LiveProcessBoard& board) {
    if (!board.routed) return {};
    if (board.routed->rules.revision != board.revision)
        throw std::invalid_argument("stale routed snapshot");
    return screen_routed_si(board.routed->copper, board.routed->rules);
}

using Kind = ProcessKind;
using Rule = ProcessRule;
using Severity = ProcessSeverity;
using Ids = std::set<std::string>;

bool same(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool same_shape(const Shape& a, const Shape& b) {
    return a.kind == b.kind && same(a.a, b.a) && same(a.b, b.b) && a.r == b.r &&
           std::ranges::equal(a.pts, b.pts, same) && std::ranges::equal(a.holes, b.holes, same_shape);
}

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

// Keep transformed coordinates, projected shadows and nm conversions bounded.
bool bounded(Vec2 p) { return std::abs(p.x) <= 1e9 && std::abs(p.y) <= 1e9; }

void edges(const Shape& ring, auto visit) {
    for (std::size_t i = 0; i < ring.pts.size(); ++i)
        visit(ring.pts[i], ring.pts[(i + 1) % ring.pts.size()]);
}

void validate_solid(const Shape& shape) {
    require(shape.holes.empty(), "Expected solid artwork");
    if (shape.kind != Shape::Kind::Polygon) {
        require(bounded(shape.a) && bounded(shape.b) && shape.r > 0 && shape.r <= 1e9,
                "Invalid round artwork");
        return;
    }
    const auto& p = shape.pts;
    require(p.size() >= 3 && std::ranges::all_of(p, bounded), "Invalid polygon");
    double twice_area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto next = (i + 1) % p.size();
        require(!same(p[i], p[next]), "Empty polygon edge");
        twice_area += cross(p[i] - p[0], p[next] - p[0]);
        for (std::size_t j = i + 2; j < p.size(); ++j) {
            const auto end = (j + 1) % p.size();
            require(end == i || !segments_intersect(p[i], p[next], p[j], p[end]), "Crossed polygon");
        }
    }
    require(twice_area != 0, "Empty polygon");
}

void validate_board(const LiveProcessBoard& board) {
    const auto& r = board.rules;
    for (double d : {r.min_web_um, r.registration_um, r.mask_expansion_um, r.legend_um,
                     r.courtyard_um, r.edge_um, r.paste_um, r.max_perimeter_delta_um})
        require(d >= 0 && d <= 1e9, "Invalid process distance");
    if (r.wave)
        require(std::isfinite(r.wave->direction_deg) && r.wave->elevation_deg > 0 &&
                r.wave->elevation_deg < 90, "Invalid wave angles");

    const auto& outline = board.outline;
    require(outline.kind == Shape::Kind::Polygon, "Missing board polygon");
    const auto outer = Shape::polygon(outline.pts);
    validate_solid(outer);
    for (const auto& hole : outline.holes) {
        require(hole.kind == Shape::Kind::Polygon, "Expected polygonal cutout");
        validate_solid(hole);
        require(point_in_shape(hole.pts.front(), outer), "Cutout outside board");
        edges(outer, [&](Vec2 a, Vec2 b) {
            require(dist_segment_shape(a, b, hole) > 0, "Cutout meets board edge");
        });
        for (const auto& other : outline.holes) {
            if (&other == &hole) break;
            require(dist_shape_shape(hole, other) > 0, "Intersecting cutouts");
        }
    }
}

struct Feature {
    std::string id;
    LiveProcessItem source;
    dfa::Face face;
    Shape shape;
    std::optional<Shape> mask;
    Box box;
    Vec2 shadow;

    bool matches(const LiveProcessItem& b) const {
        const auto& a = source;
        return a.kind == b.kind && a.face == b.face && a.owner == b.owner && a.net == b.net &&
               a.height_um == b.height_um && a.passive == b.passive && same_shape(a.shape, b.shape) &&
               a.mask.has_value() == b.mask.has_value() && (!a.mask || same_shape(*a.mask, *b.mask)) &&
               same(a.pose.offset, b.pose.offset) && a.pose.rot_deg == b.pose.rot_deg &&
               a.pose.mirror_x == b.pose.mirror_x;
    }
};

Feature place(const std::string& id, const LiveProcessItem& item, const LiveProcessRules& rules) {
    require(!id.empty(), "Missing process object ID");
    Feature f{id, item, item.face, item.pose.apply(item.shape), {}, {}, {}};
    validate_solid(f.shape);
    if (item.pose.mirror_x)
        f.face = f.face == dfa::Face::Front ? dfa::Face::Back : dfa::Face::Front;
    f.box = f.shape.bbox();
    if (item.mask) {
        require(item.kind == Kind::pad || item.kind == Kind::via, "Opening without land or via");
        f.mask = item.pose.apply(*item.mask);
        validate_solid(*f.mask);
        f.box.add(f.mask->bbox().inflated(rules.mask_expansion_um));
    }
    if (item.kind == Kind::via) require(f.shape.kind == Shape::Kind::Circle, "Expected round via");
    if (item.passive) {
        const auto& p = *item.passive;
        require(item.kind == Kind::body && p.pads[0] != p.pads[1] &&
                (p.package == "0201" || p.package == "0402" || p.package == "0603"),
                "Invalid passive");
    }
    if (item.kind == Kind::body) {
        require(f.shape.kind == Shape::Kind::Polygon && !item.owner.empty(), "Invalid component body");
        if (rules.wave && rules.wave->face == f.face) {
            const auto& wave = *rules.wave;
            const double reach = item.height_um / std::tan(wave.elevation_deg * std::numbers::pi / 180);
            f.shadow = rotate({1, 0}, wave.direction_deg) * reach;
            require(reach > 0 && bounded(f.shadow), "Invalid wave reach");
            for (auto point : f.shape.pts) f.box.add(point + f.shadow);
        }
    }
    return f;
}

struct Scratch {
    detail::QueryScratch current, base;
};

// A settled scene owns a complete index. A preview indexes just its replacements,
// hiding old entries for the changed IDs. Neither path mutates the previous scene.
struct Scene {
    LiveProcessRules rules;
    Shape outline;
    std::map<std::string, std::shared_ptr<const Feature>> items;
    std::vector<const Feature*> order;
    detail::SpatialIndex index;
    Ids changed;
    const Scene* base = nullptr;  // Only for the lifetime of a preview.

    explicit Scene(const LiveProcessBoard& board, const Scene* old = nullptr, bool preview = false)
        : rules(board.rules), outline(board.outline), base(preview ? old : nullptr) {
        if (!old) validate_board(board);
        if (old) {
            for (const auto& [id, f] : old->items) {
                const auto it = board.items.find(id);
                if (it == board.items.end() || !f->matches(it->second)) changed.insert(id);
            }
            for (const auto& [id, item] : board.items)
                if (!old->items.contains(id)) changed.insert(id);
            // A passive's bounds depend on its terminals even if the body stayed put.
            for (const auto& [id, item] : board.items)
                if (item.passive && (changed.contains(item.passive->pads[0]) ||
                                     changed.contains(item.passive->pads[1]))) changed.insert(id);
        }
        for (const auto& [id, item] : board.items) {
            if (old && !changed.contains(id)) {
                if (!preview) items.emplace_hint(items.end(), id, old->items.at(id));
                continue;
            }
            auto f = std::make_shared<Feature>(place(id, item, rules));
            if (item.passive) {
                for (const auto& pad : item.passive->pads) {
                    const auto it = board.items.find(pad);
                    require(it != board.items.end() && it->second.kind == Kind::pad &&
                            it->second.owner == item.owner && !it->second.net.empty() &&
                            it->second.shape.kind == Shape::Kind::Polygon, "Invalid passive pad");
                    const auto land = place(pad, it->second, rules);
                    require(land.face == f->face, "Passive pad on wrong face");
                    f->box.add(land.box);
                }
            }
            items.emplace_hint(items.end(), id, std::move(f));
        }
    }

    const Feature& at(const std::string& id) const {
        if (base && !changed.contains(id)) return *base->items.at(id);
        return *items.at(id);
    }

    void build_index() {
        std::vector<Box> boxes;
        for (const auto& [id, f] : items) {
            order.push_back(f.get());
            boxes.push_back(f->box);
        }
        index.build(boxes, 2000);
    }

    void nearby(const Box& box, Scratch& scratch, auto visit) const {
        index.query(box, scratch.current, [&](int i) { visit(*order[i]); });
        if (base) {
            base->index.query(box, scratch.base, [&](int i) {
                const auto& f = *base->order[i];
                if (!changed.contains(f.id)) visit(f);
            });
        }
    }
};

std::int64_t nm(double um) { return std::llround(um * 1000); }

struct Gap {
    double distance;
    Vec2 marker;
};

// Find a common point even for overlapping strokes of unequal thickness.
Gap measure(const Shape& a, const Shape& b, double grow_a = 0, double grow_b = 0) {
    Vec2 p, q;
    if (a.kind == Shape::Kind::Capsule && b.kind == Shape::Kind::Capsule) {
        detail::closest_points_shape_shape(Shape::capsule(a.a, a.b, 0), 0,
                                           Shape::capsule(b.a, b.b, 0), 0, p, q);
        grow_a += a.r;
        grow_b += b.r;
    } else {
        detail::closest_points_shape_shape(a, 0, b, 0, p, q);
    }
    const double length = norm(q - p);
    const double lo = std::max(0., length - grow_b);
    const double hi = std::min(length, grow_a);
    const Vec2 mid = length > 0 ? p + (q - p) * ((lo + hi) / (2 * length)) : p;
    return {std::max(0., length - grow_a - grow_b), mid};
}

bool copper(Kind k) {
    return k == Kind::pad || k == Kind::via || k == Kind::trace || k == Kind::plane || k == Kind::spoke;
}

bool thermal_rule(Rule rule) {
    return rule == Rule::thermal_asymmetry || rule == Rule::tombstoning;
}

struct Evaluation {
    const Scene& scene;
    LiveProcessReport& report;
    const LiveProcessRules& rules;

    Evaluation(const Scene& s, LiveProcessReport& out) : scene(s), report(out), rules(s.rules) {}

    void add(Rule rule, const Feature& a, const std::string& other, Vec2 point, double deficit) {
        const auto severity = thermal_rule(rule) || rule == Rule::wave_shadow ? Severity::warning : Severity::error;
        report.findings.push_back({rule, severity, a.face, a.id, other, nm(std::max(0., deficit)),
                                   nm(point.x), nm(point.y)});
        if (thermal_rule(rule)) report.findings.back().terminals = a.source.passive->pads;
    }

    void edge(const Feature& f) {
        if (f.source.kind != Kind::courtyard) return;
        Gap best{std::numeric_limits<double>::infinity(), {}};
        auto boundary = [&](const Shape& ring) {
            edges(ring, [&](Vec2 a, Vec2 b) {
                const auto gap = measure(f.shape, Shape::capsule(a, b, 0));
                if (gap.distance < best.distance) best = gap;
            });
        };
        boundary(scene.outline);
        for (const auto& hole : scene.outline.holes) boundary(hole);
        const Vec2 sample = f.shape.kind == Shape::Kind::Polygon ? f.shape.pts.front() : f.shape.a;
        if (!point_in_shape(sample, scene.outline)) best.distance = -best.distance;
        if (best.distance <= kZeroGap || best.distance + kZeroGap < rules.edge_um)
            add(Rule::courtyard_edge, f, {}, best.marker, rules.edge_um - best.distance);
    }

    void shadow(const Feature& body, const Feature& pad) {
        if (same(body.shadow, {}) || body.source.owner == pad.source.owner) return;
        auto hit = measure(body.shape, pad.shape);
        edges(body.shape, [&](Vec2 a, Vec2 b) {
            if (hit.distance > kZeroGap && cross(b - a, body.shadow) != 0)
                hit = measure(Shape::polygon({a, b, b + body.shadow, a + body.shadow}), pad.shape);
        });
        if (hit.distance <= kZeroGap) add(Rule::wave_shadow, body, pad.id, hit.marker, 0);
    }

    void pair(const Feature& a, const Feature& b) {
        if (a.face != b.face) return;
        ++report.candidate_pairs;
        const double expansion = rules.mask_expansion_um, reg = rules.registration_um;
        auto check = [&](Rule rule, const Feature& first, const Feature& second, Gap gap, double min,
                         double tolerance = 0) {
            if (gap.distance <= tolerance + kZeroGap || gap.distance + kZeroGap < min + tolerance)
                add(rule, first, second.id, gap.marker, min + tolerance - gap.distance);
        };
        if (a.mask && b.mask)
            check(Rule::mask_web, a, b, measure(*a.mask, *b.mask, expansion, expansion), rules.min_web_um, 2 * reg);
        if (a.source.kind == b.source.kind) {
            const bool shared = !a.source.owner.empty() && a.source.owner == b.source.owner;
            if (a.source.kind == Kind::legend && !shared)
                check(Rule::legend_overlap, a, b, measure(a.shape, b.shape), rules.legend_um);
            if (a.source.kind == Kind::courtyard && !shared)
                check(Rule::courtyard_clearance, a, b, measure(a.shape, b.shape), rules.courtyard_um);
            if (a.source.kind == Kind::paste)
                check(Rule::paste_bridge, a, b, measure(a.shape, b.shape), rules.paste_um);
        }
        auto directed = [&](const Feature& x, const Feature& y) {
            if (x.mask && copper(y.source.kind))
                check(Rule::mask_exposure, x, y, measure(*x.mask, y.shape, expansion), 0, reg);
            if (x.source.kind == Kind::legend) {
                if (y.source.kind == Kind::pad)
                    check(Rule::legend_pad, x, y, measure(x.shape, y.shape), rules.legend_um);
                if (y.mask)
                    check(Rule::legend_opening, x, y, measure(x.shape, *y.mask, 0, expansion), rules.legend_um, reg);
            }
            if (x.source.kind == Kind::body && y.source.kind == Kind::pad) shadow(x, y);
        };
        directed(a, b);
        directed(b, a);
    }

    void thermal(const Feature& body, Scratch* scratch) {
        ++report.passive_checks;
        dfa::Artwork artwork;
        artwork.face = body.face;
        auto& passive = artwork.passives[body.source.owner];
        passive.package = body.source.passive->package;
        for (std::size_t i = 0; i < passive.terminals.size(); ++i) {
            auto& terminal = passive.terminals[i];
            const auto& pad = scene.at(body.source.passive->pads[i]);
            terminal.land = pad.id;
            artwork.lands[pad.id] = {body.source.owner, pad.shape, {}, {}};
            auto collect = [&](const Feature& f) {
                if (f.face != pad.face || f.source.net != pad.source.net) return;
                if (f.source.kind == Kind::via) terminal.via_centres.push_back(f.shape.a);
                if (f.source.kind == Kind::trace) terminal.traces.push_back(f.shape);
                if (f.source.kind == Kind::plane) terminal.planes.push_back(f.shape);
                if (f.source.kind == Kind::spoke) terminal.spokes.push_back(f.shape);
            };
            if (scratch) {
                scene.nearby(pad.box.inflated(kZeroGap), *scratch, collect);
            } else {
                for (const auto& [id, f] : scene.items) collect(*f);
            }
        }
        // Let the assembly audit measure the union of copper contact intervals.
        // Apply the draft's perimeter threshold here, without inventing provenance.
        const auto audit = dfa::audit_solder(artwork, {});
        for (const auto& row : audit.rows) {
            if (row.check != "passive_thermal") continue;
            const double excess = row.measurements.at("perimeter_delta_um") - rules.max_perimeter_delta_um;
            const auto& a = scene.at(passive.terminals[0].land);
            const auto& b = scene.at(passive.terminals[1].land);
            const auto point = measure(a.shape, b.shape).marker;
            if (!row.warnings.empty()) add(Rule::thermal_asymmetry, body, {}, point, 0);
            if (excess > kZeroGap) add(Rule::tombstoning, body, {}, point, excess);
        }
    }

    void full() {
        for (auto it = scene.items.begin(); it != scene.items.end(); ++it) {
            const auto& a = *it->second;
            edge(a);
            if (a.source.passive) thermal(a, nullptr);
            for (auto jt = std::next(it); jt != scene.items.end(); ++jt) pair(a, *jt->second);
        }
    }

    void local(const Scene& old, const LiveProcessReport& prior) {
        const auto& changed = scene.changed;
        Ids passives;
        // At the old position a changed heat sink may have left a terminal.
        // At the new position the same edit may have reached a different part.
        Scratch scratch;
        for (const auto* view : {&old, &scene}) {
            for (const auto& id : changed) {
                const auto it = view->items.find(id);
                if (it == view->items.end()) continue;
                const auto& a = *it->second;
                if (a.source.passive) passives.insert(id);
                if (copper(a.source.kind))
                    view->nearby(a.box.inflated(kZeroGap), scratch, [&](const Feature& b) {
                        if (b.source.passive) passives.insert(b.id);
                    });
            }
        }
        for (const auto& row : prior.findings) {
            if (changed.contains(row.first) || changed.contains(row.second)) continue;
            if (thermal_rule(row.rule) && passives.contains(row.first)) continue;
            report.findings.push_back(row);
        }

        const double reach = std::max({rules.min_web_um + 2 * rules.registration_um,
                                       rules.legend_um + rules.registration_um,
                                       rules.courtyard_um, rules.paste_um});
        for (const auto& id : changed) {
            const auto it = scene.items.find(id);
            if (it == scene.items.end()) continue;
            const auto& a = *it->second;
            edge(a);
            scene.nearby(a.box.inflated(reach + kZeroGap), scratch, [&](const Feature& b) {
                if (a.id < b.id) pair(a, b);
                else if (!changed.contains(b.id)) pair(b, a);
            });
        }
        for (const auto& id : passives) {
            if (changed.contains(id) && !scene.items.contains(id)) continue;
            const auto& part = scene.at(id);
            if (part.source.passive) thermal(part, &scratch);
        }
    }
};

}  // namespace

LiveProcessReport complete_process_rules(const LiveProcessBoard& board) {
    LiveProcessReport report;
    report.revision = board.revision;
    report.si = electrical_review(board);
    const Scene scene(board);
    Evaluation(scene, report).full();
    std::ranges::sort(report.findings);
    report.added = report.findings;
    return report;
}

struct LiveProcessChecker::Cache {
    Scene scene;
    LiveProcessReport report;

    static ProcessFallback fallback(const LiveProcessBoard& board, const Cache* prior, bool force_full) {
        if (force_full) return ProcessFallback::unknown_dependency;
        if (!prior) return ProcessFallback::first_revision;
        if (board.rules != prior->scene.rules) return ProcessFallback::settings;
        if (!same_shape(board.outline, prior->scene.outline)) return ProcessFallback::outline;
        return ProcessFallback::none;
    }

    Cache(const LiveProcessBoard& board, const Cache* prior, ProcessFallback cause, bool preview)
        : scene(board, cause == ProcessFallback::none ? &prior->scene : nullptr, preview) {
        report.revision = board.revision;
        report.si = electrical_review(board);
        report.fallback = cause;
        scene.build_index();
        report.indexed_items = scene.order.size();
        Evaluation evaluation(scene, report);
        if (report.fallback == ProcessFallback::none) evaluation.local(prior->scene, prior->report);
        else evaluation.full();
        std::ranges::sort(report.findings);
        if (prior) {
            const auto& before = prior->report.findings;
            const auto& after = report.findings;
            std::ranges::set_difference(after, before, std::back_inserter(report.added));
            std::ranges::set_difference(before, after, std::back_inserter(report.removed));
        } else {
            report.added = report.findings;
        }
    }
};

bool LiveProcessChecker::begin(std::uint64_t revision, bool dependencies_known) {
    if (requested_ && revision <= *requested_) return false;
    requested_ = revision;
    force_full_ = force_full_ || !dependencies_known;
    return true;
}

bool LiveProcessChecker::settle(const LiveProcessBoard& board) {
    if (board.revision != requested_ || current()) return false;
    const auto cause = Cache::fallback(board, previous_.get(), force_full_);
    previous_ = std::make_shared<Cache>(board, previous_.get(), cause, false);
    force_full_ = false;
    return true;
}

const LiveProcessReport* LiveProcessChecker::current() const {
    return previous_ && previous_->report.revision == requested_ ? &previous_->report : nullptr;
}

LiveProcessReport LiveProcessChecker::preview(const LiveProcessBoard& draft) const {
    if (draft.routed && requested_ && draft.revision < *requested_)
        throw std::invalid_argument("superseded SI preview");
    const auto cause = Cache::fallback(draft, previous_.get(), force_full_);
    return Cache(draft, previous_.get(), cause, true).report;
}

}  // namespace kr
