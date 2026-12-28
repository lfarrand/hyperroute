// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/complete_draft_preview.hpp"

#include "kr/bypass_reserve.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Groups = std::vector<std::vector<int>>;

// Grow one tree per reachable set of pad groups. A pad with no transition
// to the first group can still reach another open end on its own layer.
void propose(const Board& board, const RouteResult& legal, const RouterOptions& options,
             const Groups& groups, ConflictPathGrid& grid, DraftReport& report) {
    const int net = board.pads[groups.front().front()].net;
    auto connect = [&](const auto& source, const auto& target) {
        for (int from : source) {
            for (int to : target) {
                grid.source_pad = from;
                grid.target_pad = to;
                auto proposal = preview_conflict_path(board, legal, grid, options);
                if (proposal.path.empty()) continue;
                const auto index = report.paths.size();
                report.paths.push_back({{net, from, to}, std::move(proposal.path)});
                const DraftObject path{net, "draft/" + std::to_string(index), "draft path", index};
                for (const auto& hit : proposal.markers)
                    report.conflicts.push_back({hit.kind, hit.position, hit.layer, path,
                                                {hit.net, hit.id, hit.object, std::nullopt}});
                return true;
            }
        }
        return false;
    };
    std::vector<bool> reached(groups.size());
    std::size_t remaining = groups.size();
    for (std::size_t root = 0; root < groups.size(); ++root) {
        if (reached[root]) continue;
        if (root != 0) report.no_path.push_back({net, groups.front().front(), groups[root].front()});
        reached[root] = true;
        --remaining;
        std::vector<std::size_t> tree{root};
        for (std::size_t i = 0; i < tree.size() && remaining; ++i) {
            for (std::size_t j = root + 1; j < groups.size(); ++j) {
                if (reached[j] || !connect(groups[tree[i]], groups[j])) continue;
                reached[j] = true;
                --remaining;
                tree.push_back(j);
            }
        }
    }
}

struct Piece {
    DraftObject object;
    Shape shape;
    int layer;
    double drill;
};

// The verifier reports the origin of one object. Mark the intersection
// instead, or a closest point on the first centreline for parallel runs,
// short end gaps and tangencies. A via has just one centre.
Vec2 location(const Shape& a, const Shape& b) {
    if (a.kind == Shape::Kind::Circle) return a.a;
    if (b.kind == Shape::Kind::Circle) return b.a;
    const Vec2 d = a.b - a.a, e = b.b - b.a;
    if (cross(d, e) != 0 && segments_intersect(a.a, a.b, b.a, b.b))
        return a.a + d * (cross(b.a - a.a, e) / cross(d, e));
    auto project = [&](Vec2 p) {
        return a.a + d * std::clamp(dot(p - a.a, d) / dot(d, d), 0.0, 1.0);
    };
    Vec2 best = a.a;
    for (Vec2 p : {a.b, project(b.a), project(b.b)})
        if (dist_point_segment(p, b.a, b.b) < dist_point_segment(best, b.a, b.b)) best = p;
    return best;
}

// Match the through-via verifier's precedence. One pair contributes at
// most one finding, even when the drills and the lands both overlap.
std::optional<PreviewConflict> pair_rule(const Board& board, const RouterOptions& opt,
                                         const Piece& a, const Piece& b) {
    constexpr double tol = 1e-3;  // 1 nm
    const bool same = a.object.net == b.object.net;
    if (a.layer >= 0 && b.layer >= 0 && a.layer != b.layer) return {};
    if (a.drill > 0 && b.drill > 0 &&
        norm(a.shape.a - b.shape.a) < (a.drill + b.drill) / 2 + opt.hole_gap(same) - tol)
        return PreviewConflict::Hole;
    if (same) {
        if (a.layer < 0 && b.layer < 0 && norm(a.shape.a - b.shape.a) < a.shape.r + b.shape.r - tol)
            return PreviewConflict::Hole;
        return {};
    }
    auto bore = [&](const Piece& via, const Piece& other) {
        return via.drill > 0 &&
               dist_point_shape(via.shape.a, other.shape) < via.drill / 2 + opt.hole_clearance_um - tol;
    };
    if (bore(a, b) || bore(b, a)) return PreviewConflict::Hole;
    const double gap = dist_shape_shape(a.shape, b.shape);
    if (gap <= kZeroGap) return PreviewConflict::Short;
    if (gap < std::max(detail::routed_clearance(board, a.object.net, opt),
                       detail::routed_clearance(board, b.object.net, opt)) - tol)
        return PreviewConflict::Clearance;
    return {};
}

void check_together(const Board& board, RouteResult trial, const RouterOptions& options, DraftReport& report) {
    const auto opt = detail::with_margin(options);
    std::vector<Piece> pieces;
    std::vector<Box> boxes;
    double reach = 0;
    for (std::size_t i = 0; i < report.paths.size(); ++i) {
        const auto& path = report.paths[i];
        const int net = path.connection.net;
        const auto& n = board.nets[net];
        const double width = n.width > 0 ? n.width : board.default_width;
        auto& copper = trial.nets[net];
        reach = std::max(reach, detail::routed_clearance(board, net, opt));
        for (std::size_t k = 1; k < path.vertices.size(); ++k) {
            const auto a = path.vertices[k - 1], b = path.vertices[k];
            const bool via = a.layer != b.layer;
            const std::string id = "draft/" + std::to_string(i) + "/" + std::to_string(k - 1);
            if (via) {
                const auto& v = board.vias.at(n.via);
                copper.vias.push_back({n.via, a.position});
                pieces.push_back({{net, id, "via", i}, Shape::circle(a.position, v.diameter / 2), -1, v.drill});
                reach = std::max({reach, opt.hole_clearance_um + v.drill / 2,
                                  std::max(opt.hole_gap(false), opt.hole_gap(true)) + v.drill});
            } else {
                copper.wires.push_back({a.layer, width, {a.position, b.position}});
                pieces.push_back({{net, id, "track", i}, Shape::capsule(a.position, b.position, width / 2),
                                  a.layer, 0});
            }
            boxes.push_back(pieces.back().shape.bbox());
        }
    }
    detail::SpatialIndex index;
    index.build(boxes, 2000);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const auto& a = pieces[i];
        index.query(boxes[i].inflated(reach + 1), [&](int j) {
            const auto& b = pieces[j];
            // Item 279 already marked conflicts within a single proposal.
            if (b.object.path <= a.object.path) return;
            if (const auto rule = pair_rule(board, opt, a, b))
                report.conflicts.push_back({*rule, location(a.shape, b.shape), std::max(a.layer, b.layer),
                                            a.object, b.object});
        });
    }

    // Compare multiplicities per unordered net pair, including unowned
    // obstacles. One extra marker must never hide a missing one on another net.
    std::map<std::pair<int, int>, int> delta;
    for (const auto& v : verify_routes(board, trial, options)) ++delta[std::minmax(v.net_a, v.net_b)];
    for (const auto& v : report.legal_drc) --delta[std::minmax(v.net_a, v.net_b)];
    for (const auto& m : report.conflicts) --delta[std::minmax(m.first.net, m.second.net)];
    for (const auto& entry : delta)
        if (entry.second != 0) throw std::logic_error("Draft markers disagree with the joint verifier");
}

}  // namespace

void CompleteDraftPreview::request(const Board& board, const RouteResult& legal, std::uint64_t revision,
                                   const RouterOptions& options, const std::vector<double>& x_um,
                                   const std::vector<double>& y_um) {
    cancel();
    if (legal.nets.size() != board.nets.size() || legal.connections_routed < 0 ||
        legal.connections < legal.connections_routed)
        throw std::invalid_argument("Draft requires the legal result for this board");
    DraftReport report;
    report.legal_open = legal.connections - legal.connections_routed;
    report.legal_drc = verify_routes(board, legal, options);
    report.existing_violations = legal.existing_violations;
    const auto joined = detail::joined_pad_groups(board, legal);
    ConflictPathGrid grid{-1, -1, x_um, y_um};
    for (std::size_t i = 0; i < legal.nets.size(); ++i) {
        const auto& route = legal.nets[i];
        if (route.complete()) continue;
        std::map<int, std::size_t> indices;
        Groups groups;
        for (int pad : board.nets[i].pads) {
            const int group = joined.at(pad);
            if (group < 0) continue;
            const auto [it, inserted] = indices.emplace(group, groups.size());
            if (inserted) groups.emplace_back();
            groups[it->second].push_back(pad);
        }
        if (route.connections_routed < 0 || route.connections <= route.connections_routed ||
            groups.size() != std::size_t(route.connections - route.connections_routed) + 1)
            throw std::invalid_argument("Open count disagrees with the legal pad groups");
        propose(board, legal, options, groups, grid, report);
    }
    if (report.paths.size() + report.no_path.size() != std::size_t(report.legal_open))
        throw std::invalid_argument("Draft connections disagree with the legal total");
    check_together(board, legal, options, report);
    revision_ = revision;
    report_ = std::move(report);
}

const DraftReport* CompleteDraftPreview::view(std::uint64_t revision) {
    board_changed(revision);
    return report_ ? &*report_ : nullptr;
}

}  // namespace kr
