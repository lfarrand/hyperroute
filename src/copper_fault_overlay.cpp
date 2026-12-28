// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_fault_overlay.hpp"

#include "kr/router.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace kr {
namespace {

bool valid(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

bool usable(const Shape& s) {
    if (!std::ranges::all_of(s.holes, usable)) return false;
    if (s.kind == Shape::Kind::Polygon)
        return s.pts.size() >= 3 && std::ranges::all_of(s.pts, valid);
    return valid(s.a) && (s.kind == Shape::Kind::Circle || valid(s.b)) &&
           std::isfinite(s.r) && s.r > 0;
}

struct Edge {
    Vec2 a, b;
    double radius;

    Vec2 nearest(Vec2 p) const {
        const auto d = b - a;
        const double length2 = dot(d, d);
        if (length2 == 0) return a;
        return a + d * std::clamp(dot(p - a, d) / length2, 0.0, 1.0);
    }
};

template<class Visit>
void edges(const Shape& s, Visit visit) {
    if (s.kind != Shape::Kind::Polygon) {
        visit(Edge{s.a, s.kind == Shape::Kind::Circle ? s.a : s.b, s.r});
        return;
    }
    Vec2 last = s.pts.back();
    for (Vec2 p : s.pts) {
        visit(Edge{last, p, 0});
        last = p;
    }
}

// For two separate segments, at least one nearest point is an endpoint.
// Project in both directions. Move each point out by its own copper radius.
std::optional<CopperGap> nearest_gap(const CopperFault& fault) {
    std::optional<CopperGap> best;
    double distance = std::numeric_limits<double>::infinity();
    double measured = distance;
    for (const auto& a : fault.sides[0]) {
        for (const auto& b : fault.sides[1]) {
            measured = std::min(measured, dist_shape_shape(a.shape, b.shape));

            edges(a.shape, [&](Edge x) {
                edges(b.shape, [&](Edge y) {
                    auto consider = [&](Vec2 p, Vec2 q) {
                        const double length = norm(q - p);
                        const double gap = length - x.radius - y.radius;
                        if (gap < -kZeroGap || gap >= distance || !std::isfinite(gap)) return;
                        const Vec2 direction = length == 0 ? Vec2{} : (q - p) * (1 / length);
                        CopperGap candidate{p + direction * x.radius, q - direction * y.radius};
                        if (dist_point_shape(candidate.edge_a, a.shape) > kZeroGap ||
                            dist_point_shape(candidate.edge_b, b.shape) > kZeroGap) return;
                        best = candidate;
                        distance = gap;
                    };
                    consider(x.a, y.nearest(x.a));
                    consider(x.b, y.nearest(x.b));
                    consider(x.nearest(y.a), y.a);
                    consider(x.nearest(y.b), y.b);
                });
            });
        }
    }
    // A cutout can remove an outer edge. Never substitute a more distant pair.
    if (std::abs(measured - distance) > kZeroGap) return {};
    return best;
}

std::string value(const char* name, double um) {
    char text[64];
    const auto end = std::to_chars(text, text + sizeof text, um).ptr;
    return name + std::string(text, end) + " " + CopperRow::units;
}

CopperSelection unavailable(std::string reason) {
    return {{}, {}, {}, std::move(reason)};
}

CopperSelection clearance(const CopperFault& fault, CopperRow& row) {
    if (!row.limit_um || !std::isfinite(*row.limit_um) || *row.limit_um <= 0 || row.rule.empty())
        return unavailable("The clearance rule or limit is missing or invalid.");
    const auto gap = nearest_gap(fault);
    if (!gap) return unavailable("Cannot locate both copper edges at the measured gap.");
    const double actual = norm(gap->edge_b - gap->edge_a);
    if (row.actual_um && (*row.actual_um < 0 || !std::isfinite(*row.actual_um) ||
                           std::abs(*row.actual_um - actual) > kZeroGap))
        return unavailable("The measured gap does not agree with the copper.");
    if (!row.actual_um) row.actual_um = actual;
    row.gap = gap;
    if (!row.point) row.point = (gap->edge_a + gap->edge_b) * 0.5;
    Box box;
    box.add(gap->edge_a);
    box.add(gap->edge_b);
    // Keep space for the two callouts, even for a gap smaller than one um.
    return {box.inflated(std::max(1.0, actual * 0.5)),
            {{gap->edge_a, value("Actual ", *row.actual_um)}, {gap->edge_b, value("Limit ", *row.limit_um)}},
            {}, {}};
}

Vec2 anchor(const Shape& s) {
    return s.kind == Shape::Kind::Polygon ? s.pts.front() : s.a;
}

CopperSelection locate(const CopperFault& fault, CopperRow& row) {
    if (row.point && !valid(*row.point)) return unavailable("The position is invalid.");
    if (row.layer.empty()) return unavailable("The report does not specify the layer.");
    const bool is_short = row.kind == CopperFaultKind::short_circuit;
    if (is_short && (fault.nets[0].empty() || fault.nets[1].empty() || fault.nets[0] == fault.nets[1]))
        return unavailable("The report does not identify two different nets.");

    CopperSelection selection;
    std::set<std::string> ids;
    for (std::size_t i = 0; i < fault.sides.size(); ++i) {
        const auto& side = fault.sides[i];
        if (side.empty() && row.kind != CopperFaultKind::open)
            return unavailable("The report does not locate both pieces of copper.");
        for (const auto& piece : side) {
            if (piece.object.empty() || !ids.insert(piece.object).second || piece.layer != row.layer ||
                !usable(piece.shape))
                return unavailable("The copper identity, layer or shape is missing or invalid.");
            if (is_short && piece.net != fault.nets[i])
                return unavailable("The copper net does not agree with the short report.");
            if (row.kind != CopperFaultKind::clearance) selection.marks.push_back(piece);
        }
        if (is_short) selection.labels.push_back({anchor(side.front().shape), fault.nets[i]});
    }
    if (row.kind == CopperFaultKind::clearance) return clearance(fault, row);
    if (!row.point && !selection.marks.empty()) row.point = anchor(selection.marks.front().shape);
    if (!row.point) return unavailable("The report has no coordinates.");
    selection.viewport = Box{row.point->x, row.point->y, row.point->x, row.point->y};
    for (const auto& piece : selection.marks) selection.viewport->add(piece.shape.bbox());
    selection.viewport = selection.viewport->inflated(1);
    return selection;
}

bool matches(const CopperRow& row, const CopperSelection& selection, CopperHit hit) {
    if (row.point && norm(*row.point - hit.point) <= hit.radius_um) return true;
    if (row.gap && dist_point_segment(hit.point, row.gap->edge_a, row.gap->edge_b) <= hit.radius_um)
        return true;
    return std::ranges::any_of(selection.marks, [&](const CopperPiece& piece) {
        return dist_point_shape(hit.point, piece.shape) <= hit.radius_um;
    });
}

}  // namespace

CopperFault trace_clearance(const Violation& obstacle, std::span<const std::string> layers,
                            std::string rule, double limit_um, std::vector<CopperPiece> trace,
                            CopperPiece other) {
    CopperFault fault;
    fault.rule = std::move(rule);
    fault.limit_um = limit_um;
    if (obstacle.clearance) {
        const auto& measurement = *obstacle.clearance;
        fault.actual_um = measurement.actual_um;
        if (measurement.layer >= 0 && static_cast<std::size_t>(measurement.layer) < layers.size())
            fault.layer = layers[measurement.layer];
    }
    fault.sides[0] = std::move(trace);
    fault.sides[1].push_back(std::move(other));
    return fault;
}

std::vector<CopperFaultOverlay::Entry> CopperFaultOverlay::prepare(
    const std::string& scope, const ReviewResult* result, std::vector<CopperFault> faults) {
    std::vector<Entry> entries;
    for (const auto& f : faults) {
        CopperRow row{next_id_++, scope, f.kind, f.layer, f.rule, f.actual_um, f.limit_um, f.point, {}, {}};
        CopperSelection selection;
        if (result && (result->revision != revision_ || result->outcome.state == ReviewState::stale))
            selection = unavailable("The check is stale. Run it again.");
        else if (result && (!f.marker || f.marker->view != ReviewView::board ||
                 std::ranges::find(result->outcome.markers, *f.marker) == result->outcome.markers.end()))
            selection = unavailable("The check has no matching board marker.");
        else
            selection = locate(f, row);
        row.reason = selection.reason;
        if (!row.reason.empty()) row.point.reset();
        entries.push_back({std::move(row), std::move(selection)});
    }
    return entries;
}

void CopperFaultOverlay::changed(std::uint64_t revision) {
    if (revision == revision_) return;
    revision_ = revision;
    preview_.clear();
    for (auto& [scope, entries] : checks_) {
        for (auto& entry : entries) {
            entry.row.gap.reset();
            entry.row.point.reset();
            entry.row.reason = "The board revision changed. Run the check again.";
            entry.selection = unavailable(entry.row.reason);
        }
    }
}

void CopperFaultOverlay::preview(std::uint64_t revision, std::vector<CopperFault> faults) {
    if (revision == revision_) preview_ = prepare({}, nullptr, std::move(faults));
}

void CopperFaultOverlay::check(std::string scope, const ReviewResult& result, std::vector<CopperFault> faults) {
    if (result.revision != revision_ && checks_.contains(scope)) return;
    checks_[scope] = prepare(scope, &result, std::move(faults));
}

CopperLists CopperFaultOverlay::lists(CopperSource source, const std::string& layer,
                                      std::optional<CopperHit> hit) const {
    CopperLists lists;
    auto collect = [&](const std::vector<Entry>& entries) {
        for (const auto& entry : entries) {
            const auto& row = entry.row;
            auto& list = row.kind == CopperFaultKind::clearance ? lists.clearance_errors : lists.connectivity_errors;
            ++list.source_count;
            if (!layer.empty() && row.layer != layer) continue;
            if (hit && !matches(row, entry.selection, *hit)) continue;
            list.rows.push_back(row);
        }
    };
    if (source == CopperSource::preview) {
        collect(preview_);
    } else {
        for (const auto& [scope, entries] : checks_) collect(entries);
    }
    return lists;
}

CopperSelection CopperFaultOverlay::select(std::uint64_t id) const {
    auto find = [id](const std::vector<Entry>& entries) -> const CopperSelection* {
        for (const auto& entry : entries)
            if (entry.row.id == id) return &entry.selection;
        return nullptr;
    };
    if (const auto* selection = find(preview_)) return *selection;
    for (const auto& [scope, entries] : checks_)
        if (const auto* selection = find(entries)) return *selection;
    return unavailable("The selected fault is no longer available.");
}

}  // namespace kr
