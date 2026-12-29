// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/panel_packing_opt.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

constexpr double eps = 1e-8;
constexpr int max_copies = 4096;
constexpr int max_depth = 32;

double width(Box b) { return b.x1 - b.x0; }
double height(Box b) { return b.y1 - b.y0; }
Box shifted(Box b, Vec2 d) { return {b.x0 + d.x, b.y0 + d.y, b.x1 + d.x, b.y1 + d.y}; }
bool contains(Box a, Box b) {
    return a.x0 <= b.x0 + eps && a.y0 <= b.y0 + eps && a.x1 + eps >= b.x1 && a.y1 + eps >= b.y1;
}

bool dimension(double x) { return x >= 0.001 && x <= 10000; }
bool coordinate(double x) { return std::abs(x) <= 10000; }
bool valid_box(Box b) {
    return coordinate(b.x0) && coordinate(b.y0) && coordinate(b.x1) && coordinate(b.y1) && dimension(width(b)) &&
           dimension(height(b));
}

void validate_outline(const std::vector<Vec2>& p) {
    const auto n = p.size();
    if (n < 3 || n > 512) throw std::invalid_argument("Invalid outline vertex count");
    double area2 = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 a = p[i], b = p[(i + 1) % n], c = p[(i + 2) % n];
        if (!coordinate(a.x) || !coordinate(a.y) || !dimension(norm(b - a)) ||
            (cross(b - a, c - b) == 0 && dot(b - a, c - b) < 0))
            throw std::invalid_argument("Invalid outline edge");
        area2 += cross(a - p[0], b - p[0]);
        for (std::size_t j = i + 2; j < n; ++j)
            if ((j + 1) % n != i && segments_intersect(a, b, p[j], p[(j + 1) % n]))
                throw std::invalid_argument("Self-intersecting outline");
    }
    if (std::abs(area2) < eps) throw std::invalid_argument("Degenerate outline");
}

void validate(const PackingOrder& o) {
    const auto cost = [](double x) { return x >= 0 && x <= 1e9; };
    if (o.designs.empty() || o.sheets.empty() || o.kits < 1 || o.yield_per_mille < 1 || o.yield_per_mille > 1000 ||
        o.x_outs_per_sheet < 0 || !dimension(o.rail_width_mm) || !dimension(o.minimum_rail_mm) ||
        o.rail_width_mm < o.minimum_rail_mm || !dimension(o.minimum_web_mm) || o.minimum_web_mm > o.rail_width_mm ||
        !dimension(o.cutter_mm) || !dimension(o.tab_width_mm) || o.tab_width_mm < o.minimum_web_mm ||
        !dimension(o.max_tab_pitch_mm) || !dimension(o.grid_mm) || !(o.balance_limit >= 0 && o.balance_limit <= 0.5) ||
        (o.weave_angle_deg != 0 && o.weave_angle_deg != 10) || !cost(o.setup_cost) || !cost(o.routing_cost_per_mm) ||
        !cost(o.score_cost_per_mm) ||
        (o.cut != PackingCut::Either && o.cut != PackingCut::Score && o.cut != PackingCut::Tabs))
        throw std::invalid_argument("Invalid panel order or process limits");
    int copies = 0;
    for (const auto& d : o.designs) {
        if (d.stack.empty() || d.stack != o.designs.front().stack || d.per_kit < 1 || d.per_kit > max_copies - copies ||
            !std::ranges::all_of(d.overhangs_mm, valid_box))
            throw std::invalid_argument("Incompatible stack, kit count or component envelope");
        copies += d.per_kit;
        validate_outline(d.outline_mm);
    }
    for (const auto& s : o.sheets) {
        const Box panel{0, 0, s.width_mm, s.height_mm};
        const auto valid = [&](Box b) { return valid_box(b) && contains(panel, b); };
        if (!valid_box(panel) || !cost(s.material_cost) || !std::ranges::all_of(s.fiducials_mm, valid) ||
            !std::ranges::all_of(s.tooling_holes_mm, valid))
            throw std::invalid_argument("Invalid sheet or tooling keepout");
    }
}

Vec2 turn(Vec2 p, int angle) {
    if (angle % 90 != 0) {
        // Fixed sin/cos for 10 degrees, independent of the host math library.
        constexpr double c = 0.984807753012208, s = 0.17364817766693033;
        p = {c * p.x + s * p.y, c * p.y - s * p.x};
    }
    for (int i = 0; i < angle / 90; ++i) p = {p.y, -p.x};
    return p;
}

struct Piece {
    PackingPlacement pose;
    Shape outline;
    std::vector<Shape> parts;
    Box bounds;
    Vec2 centre;
    double area = 0, route_mm = 0;
    std::vector<Vec2> tabs;
};

Piece translate(Piece p, Vec2 delta) {
    p.pose.origin_mm = p.pose.origin_mm + delta;
    p.bounds = shifted(p.bounds, delta);
    p.centre = p.centre + delta;
    for (auto& v : p.outline.pts) v = v + delta;
    for (auto& part : p.parts)
        for (auto& v : part.pts) v = v + delta;
    for (auto& v : p.tabs) v = v + delta;
    return p;
}

// Reserve a complete cutter pass outside each outline, retaining a continuous
// waste web between passes. Space bridge centres by arc length around corners.
bool bridges(Piece& p, const PackingOrder& o) {
    const auto& v = p.outline.pts;
    double first = -1, last = 0, distance = 0;
    const double pitch = o.tab_width_mm + o.cutter_mm;
    const double web_gap = 2 * o.cutter_mm + o.minimum_web_mm;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const Vec2 a = v[i], edge = v[(i + 1) % v.size()] - a;
        // A tight return in a notch can close the web even on one board.
        for (std::size_t j = i + 2; j < v.size(); ++j) {
            if ((j + 1) % v.size() == i) continue;
            if (dist_segment_segment(a, v[(i + 1) % v.size()], v[j], v[(j + 1) % v.size()]) + eps < web_gap)
                return false;
        }
        const double length = norm(edge);
        const int n = static_cast<int>(std::ceil(length / o.max_tab_pitch_mm));
        if (p.tabs.size() + n > max_copies || length + eps < n * pitch) return false;
        for (int k = 0; k < n; ++k) {
            const double fraction = (k + 0.5) / n;
            const Vec2 point = a + edge * fraction;
            if (std::ranges::any_of(p.parts,
                                    [&](const Shape& part) { return dist_point_shape(point, part) < pitch / 2; }))
                continue;
            const double at = distance + fraction * length;
            if (first < 0)
                first = at;
            else if (at - last > o.max_tab_pitch_mm + eps)
                return false;
            last = at;
            p.tabs.push_back(point);
        }
        distance += length;
    }
    p.route_mm = distance - p.tabs.size() * o.tab_width_mm;
    return p.tabs.size() >= 2 && distance - last + first <= o.max_tab_pitch_mm + eps;
}

std::optional<Piece> make_piece(const PackingOrder& o, std::size_t index, int angle, PackingCut cut) {
    const auto& d = o.designs[index];
    const int rotation = angle - o.weave_angle_deg;
    if (rotation < 0 || rotation > 270 || rotation % 90 || (d.grain_lock && rotation % 180) ||
        (d.pick_and_place_orientation_lock && rotation != 0))
        return {};
    Piece p;
    p.pose = {index, {}, angle};
    p.outline = Shape::polygon(d.outline_mm);
    for (auto& v : p.outline.pts) v = turn(v, angle);
    const Box board = p.outline.bbox();
    p.bounds = board;
    for (const auto b : d.overhangs_mm) {
        auto part = Shape::rect(b.x0, b.y0, b.x1, b.y1);
        for (auto& v : part.pts) v = turn(v, angle);
        p.bounds.add(part.bbox());
        p.parts.push_back(std::move(part));
    }
    const auto& v = p.outline.pts;
    double area2 = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const Vec2 a = v[i] - v[0], b = v[(i + 1) % v.size()] - v[0];
        if (cut == PackingCut::Score && a.x != b.x && a.y != b.y) return {};
        area2 += cross(a, b);
        p.centre = p.centre + (a + b) * cross(a, b);
    }
    p.area = std::abs(area2) / 2;
    p.centre = v[0] + p.centre * (1 / (3 * area2));
    if (cut == PackingCut::Score) {
        if (v.size() != 4 || !p.parts.empty()) return {};
    } else if (!bridges(p, o))
        return {};
    p = translate(std::move(p), {-board.x0, -board.y0});
    p.pose.origin_mm = {};
    return p;
}

struct Process {
    const PackingOrder& order;
    std::size_t sheet;
    PackingCut cut;
    Box usable;
    double gap;
    std::vector<Box> obstacles;
    std::vector<std::vector<Piece>> variants;

    Process(const PackingOrder& o, std::size_t index, PackingCut method)
        : order(o), sheet(index), cut(method), variants(o.designs.size()) {
        const auto& s = o.sheets[index];
        const double inset = o.rail_width_mm + (cut == PackingCut::Tabs ? o.cutter_mm : 0);
        usable = {inset, inset, s.width_mm - inset, s.height_mm - inset};
        gap = cut == PackingCut::Tabs ? 2 * o.cutter_mm + o.minimum_web_mm : 0;
        obstacles = s.fiducials_mm;
        obstacles.insert(obstacles.end(), s.tooling_holes_mm.begin(), s.tooling_holes_mm.end());
        for (std::size_t i = 0; i < variants.size(); ++i)
            for (int angle = o.weave_angle_deg; angle < 360; angle += 90)
                if (auto p = make_piece(o, i, angle, cut)) variants[i].push_back(std::move(*p));
    }

    bool fits(const Piece& p) const {
        const auto b = p.bounds;
        if (!contains(usable, b)) return false;
        for (auto k : obstacles) {
            if (cut == PackingCut::Score) {
                // Both axes continue through the rails, even outside this row.
                const auto hit = [](double x, double lo, double hi) { return lo <= x && x <= hi; };
                if (hit(b.x0, k.x0, k.x1) || hit(b.x1, k.x0, k.x1) || hit(b.y0, k.y0, k.y1) || hit(b.y1, k.y0, k.y1))
                    return false;
            } else
                k = k.inflated(order.cutter_mm);
            if (b.x1 > k.x0 && b.x0 < k.x1 && b.y1 > k.y0 && b.y0 < k.y1) return false;
        }
        return true;
    }

    bool compatible(const Piece& a, const Piece& b) const {
        const Box x = a.bounds, y = b.bounds;
        const double dx = std::max(x.x0 - y.x1, y.x0 - x.x1), dy = std::max(x.y0 - y.y1, y.y0 - x.y1);
        if (cut == PackingCut::Score) {
            // Project every edge across the entire sheet. Overlapping
            // projections must be identical, even on disjoint rows.
            return (dx >= -eps || dy >= -eps) &&
                   (dx >= -eps || (std::abs(x.x0 - y.x0) <= eps && std::abs(x.x1 - y.x1) <= eps)) &&
                   (dy >= -eps || (std::abs(x.y0 - y.y0) <= eps && std::abs(x.y1 - y.y1) <= eps));
        }
        if (dx + eps >= gap || dy + eps >= gap) return true;
        if (dist_shape_shape(a.outline, b.outline) + eps < gap) return false;
        for (const auto& part : a.parts) {
            if (dist_shape_shape(part, b.outline) + eps < gap) return false;
            for (const auto& other : b.parts)
                if (dist_shape_shape(part, other) + eps < gap) return false;
        }
        return std::ranges::none_of(b.parts,
                                    [&](const Shape& part) { return dist_shape_shape(a.outline, part) + eps < gap; });
    }
};

void unique_scores(std::vector<double>& scores) {
    std::ranges::sort(scores);
    scores.erase(std::unique(scores.begin(), scores.end(), [](double a, double b) { return std::abs(a - b) <= eps; }),
                 scores.end());
}

// The search only supplies transforms. Reconstruct from the original design
// variants here, including cut lines, kit counts and the area moment.
std::optional<PackingLayout> check(const Process& process, const std::vector<PackingPlacement>& poses) {
    const auto& o = process.order;
    const auto& s = o.sheets[process.sheet];
    if (poses.empty() || poses.size() > max_copies) return {};
    PackingLayout out;
    out.sheet = process.sheet;
    out.cut = process.cut;
    std::vector<Piece> boards;
    std::vector<int> copies(o.designs.size());
    Vec2 moment;
    double area = 0, route = 0;
    for (const auto& pose : poses) {
        if (pose.design >= copies.size()) return {};
        const auto& variants = process.variants[pose.design];
        const auto it =
            std::ranges::find_if(variants, [&](const Piece& p) { return p.pose.rotation_deg == pose.rotation_deg; });
        if (it == variants.end()) return {};
        Piece p = translate(*it, pose.origin_mm);
        if (!process.fits(p)) return {};
        for (const auto& other : boards)
            if (!process.compatible(p, other)) return {};
        ++copies[pose.design];
        area += p.area;
        moment = moment + p.centre * p.area;
        if (process.cut == PackingCut::Score) {
            out.scores_x_mm.insert(out.scores_x_mm.end(), {p.bounds.x0, p.bounds.x1});
            out.scores_y_mm.insert(out.scores_y_mm.end(), {p.bounds.y0, p.bounds.y1});
        } else {
            out.tabs_mm.insert(out.tabs_mm.end(), p.tabs.begin(), p.tabs.end());
            route += p.route_mm;
        }
        boards.push_back(std::move(p));
    }
    out.kits_per_sheet = copies[0] / o.designs[0].per_kit;
    for (std::size_t i = 0; i < copies.size(); ++i)
        if (copies[i] != out.kits_per_sheet * o.designs[i].per_kit) return {};
    if (out.kits_per_sheet <= o.x_outs_per_sheet) return {};
    out.centroid_mm = moment * (1 / area);
    if (std::abs(out.centroid_mm.x - s.width_mm / 2) > s.width_mm * o.balance_limit + eps ||
        std::abs(out.centroid_mm.y - s.height_mm / 2) > s.height_mm * o.balance_limit + eps)
        return {};
    unique_scores(out.scores_x_mm);
    unique_scores(out.scores_y_mm);
    // Replay the completed cut list separately from the pairwise search.
    // A later row can introduce a full line through an earlier board.
    const auto crosses = [](const std::vector<double>& cuts, double low, double high) {
        const auto it = std::upper_bound(cuts.begin(), cuts.end(), low + eps);
        return it != cuts.end() && *it < high - eps;
    };
    if (process.cut == PackingCut::Score)
        for (const auto& board : boards) {
            const auto b = board.bounds;
            if (crosses(out.scores_x_mm, b.x0, b.x1) || crosses(out.scores_y_mm, b.y0, b.y1)) return {};
        }
    out.placements = poses;
    const std::int64_t capacity = (out.kits_per_sheet - o.x_outs_per_sheet) * o.yield_per_mille;
    out.sheets_required = (1000LL * o.kits + capacity - 1) / capacity;
    out.usable_kits = out.sheets_required * capacity / 1000;
    out.surplus_kits = out.usable_kits - o.kits;
    for (std::size_t i = 0; i < copies.size(); ++i) {
        const int per_kit = o.designs[i].per_kit;
        out.copies.push_back({copies[i], out.usable_kits * per_kit, out.surplus_kits * per_kit});
    }
    out.utilization_percent = 100 * area / (s.width_mm * s.height_mm);
    out.scrap_mm2_per_sheet = s.width_mm * s.height_mm - area;
    const double score = out.scores_x_mm.size() * s.height_mm + out.scores_y_mm.size() * s.width_mm;
    out.material_cost = out.sheets_required * s.material_cost;
    out.processing_cost = out.sheets_required * (route * o.routing_cost_per_mm + score * o.score_cost_per_mm);
    out.setup_cost = o.setup_cost;
    out.unit_cost = (out.setup_cost + out.material_cost + out.processing_cost) / o.kits;
    return out;
}

bool ranked_before(const PackingLayout& a, const PackingLayout& b) {
    return std::tuple(a.sheets_required, a.unit_cost, -a.utilization_percent, a.sheet) <
           std::tuple(b.sheets_required, b.unit_cost, -b.utilization_percent, b.sheet);
}

bool dominates(const PackingLayout& a, const PackingLayout& b) {
    return a.sheets_required <= b.sheets_required && a.unit_cost <= b.unit_cost &&
           a.utilization_percent >= b.utilization_percent;
}

struct Search {
    const Process& process;
    PackingReport& report;

    void offer(const std::vector<PackingPlacement>& poses, bool naive = false) const {
        auto layout = check(process, poses);
        if (!layout) return;
        if (naive && (!report.naive_grid || ranked_before(*layout, *report.naive_grid))) report.naive_grid = *layout;
        auto& front = report.pareto;
        for (const auto& old : front)
            if (dominates(old, *layout)) return;
        std::erase_if(front, [&](const PackingLayout& old) { return dominates(*layout, old); });
        front.push_back(std::move(*layout));
    }

    // Centre a repeating cell. Omit entire cells obstructed by tooling.
    void tile(const std::vector<Piece>& cell, bool naive) const {
        Box box;
        for (const auto& p : cell) box.add(p.bounds);
        const double gap = process.gap, dx = width(box) + gap, dy = height(box) + gap;
        const auto u = process.usable;
        int nx = static_cast<int>((width(u) + gap + eps) / dx);
        int ny = static_cast<int>((height(u) + gap + eps) / dy);
        if (nx < 1 || ny < 1) return;
        const int limit = max_copies / static_cast<int>(cell.size());
        if (nx > limit / ny) {
            report.search_limited = true;
            nx = std::min(nx, limit);
            ny = limit / nx;
        }
        const Vec2 start{u.x0 + (width(u) + gap - nx * dx) / 2 - box.x0,
                         u.y0 + (height(u) + gap - ny * dy) / 2 - box.y0};
        std::vector<PackingPlacement> poses;
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const auto before = poses.size();
                for (const auto& piece : cell) {
                    const auto p = translate(piece, start + Vec2{i * dx, j * dy});
                    if (!process.fits(p)) {
                        poses.resize(before);
                        break;
                    }
                    poses.push_back(p.pose);
                }
            }
        offer(poses, naive);
    }

    // In the baseline every copy gets the largest unturned bounding box.
    // Compact strips instead stack like boards side by side or end to end.
    void strips(int angle, bool vertical, bool naive) const {
        std::vector<Piece> cell;
        double w = 0, h = 0;
        std::vector<const Piece*> selected;
        for (const auto& variants : process.variants) {
            const auto it =
                std::ranges::find_if(variants, [&](const Piece& p) { return p.pose.rotation_deg == angle; });
            // Locked designs keep their base orientation as others turn.
            const auto& piece = it == variants.end() ? variants.front() : *it;
            selected.push_back(&piece);
            w = std::max(w, width(piece.bounds));
            h = std::max(h, height(piece.bounds));
        }
        if (std::ranges::none_of(selected, [&](const Piece* p) { return p->pose.rotation_deg == angle; })) return;
        double offset = 0;
        for (std::size_t i = 0; i < process.variants.size(); ++i) {
            const auto& piece = *selected[i];
            const auto b = piece.bounds;
            const int n = process.order.designs[i].per_kit;
            for (int k = 0; k < n; ++k) {
                Vec2 pos{offset, k * (height(b) + process.gap)};
                if (vertical) pos = {k * (width(b) + process.gap), offset};
                if (naive) pos = {cell.size() * (w + process.gap), (h - height(b)) / 2};
                cell.push_back(translate(piece, pos - Vec2{b.x0, b.y0}));
            }
            offset += (vertical ? height(b) : width(b)) + process.gap;
        }
        tile(cell, naive);
    }

    // Match opposing vertices at cutter clearance. A half-turned partner
    // can occupy the notch even though the two bounding boxes overlap.
    void nest(const Piece& a, const Piece& b) const {
        const auto& vertices = a.outline.pts;
        if (vertices.size() > 32) {
            report.search_limited = true;
            return;
        }
        double best =
            2 * width(a.bounds) * height(a.bounds) + process.gap * std::max(width(a.bounds), height(a.bounds));
        std::optional<Piece> partner;
        for (const auto v : vertices)
            for (const auto w : b.outline.pts)
                for (const double x : {-process.gap, 0., process.gap})
                    for (const double y : {-process.gap, 0., process.gap}) {
                        const Vec2 delta = v - w + Vec2{x, y};
                        Box box = a.bounds;
                        box.add(shifted(b.bounds, delta));
                        const double area = width(box) * height(box);
                        if (area >= best || width(box) > width(process.usable) + eps ||
                            height(box) > height(process.usable) + eps)
                            continue;
                        auto moved = translate(b, delta);
                        if (!process.compatible(a, moved)) continue;
                        best = area;
                        partner = std::move(moved);
                    }
        if (partner) tile({a, *partner}, false);
    }
};

// Enumerate placements in a fixed kit sequence. Sort identical copies by
// lattice index to remove permutations without excluding any layout.
class Lattice {
    const Search& search;
    const Process& process;
    std::vector<std::size_t> kit;
    std::vector<std::uint64_t> next_index;
    std::vector<Piece> placed;
    std::vector<PackingPlacement> poses;
    std::size_t remaining;

    void visit() {
        const auto design = kit[poses.size() % kit.size()];
        const auto& choices = process.variants[design];
        const auto u = process.usable;
        const double step = process.order.grid_mm;
        const auto nx = static_cast<std::uint64_t>((width(u) + eps) / step) + 1;
        const auto ny = static_cast<std::uint64_t>((height(u) + eps) / step) + 1;
        const auto first = next_index[design];
        for (std::uint64_t index = first; index < nx * ny * choices.size(); ++index) {
            if (remaining == 0) {
                search.report.search_limited = true;
                break;
            }
            --remaining;
            ++search.report.trials;
            const auto& prototype = choices[index % choices.size()];
            const auto pos = index / choices.size();
            const auto row = pos / nx;
            const Vec2 delta{u.x0 + (pos % nx) * step - prototype.bounds.x0,
                             u.y0 + row * step - prototype.bounds.y0};
            if (!contains(u, shifted(prototype.bounds, delta))) continue;
            Piece p = translate(prototype, delta);
            if (!process.fits(p) ||
                std::ranges::any_of(placed, [&](const Piece& a) { return !process.compatible(a, p); }))
                continue;
            next_index[design] = index + 1;
            poses.push_back(p.pose);
            placed.push_back(std::move(p));
            if (poses.size() % kit.size() == 0) search.offer(poses);
            if (poses.size() < max_depth)
                visit();
            else
                search.report.search_limited = true;
            placed.pop_back();
            poses.pop_back();
        }
        next_index[design] = first;
    }

  public:
    explicit Lattice(const Search& s)
        : search(s), process(s.process), next_index(process.variants.size()), remaining(process.order.trial_limit) {
        for (std::size_t i = 0; i < process.variants.size(); ++i)
            kit.insert(kit.end(), process.order.designs[i].per_kit, i);
    }

    void run() {
        if (kit.size() > max_depth)
            search.report.search_limited = true;
        else
            visit();
    }
};

const char* name(PackingCut cut) { return cut == PackingCut::Score ? "score" : "tabs"; }

template <class T, class Write> void array(std::ostream& out, const std::vector<T>& items, Write write) {
    out << '[';
    bool comma = false;
    for (const auto& item : items) {
        if (comma) out << ',';
        write(item);
        comma = true;
    }
    out << ']';
}

void write_layout(std::ostream& out, const PackingLayout& l) {
    const auto point = [&](Vec2 v) { out << '[' << v.x << ',' << v.y << ']'; };
    const auto scalar = [&](double x) { out << x; };
    out << R"({"sheet":)" << l.sheet << R"(,"cut":")" << name(l.cut) << R"(","kits_per_sheet":)" << l.kits_per_sheet
        << R"(,"sheets_required":)" << l.sheets_required << R"(,"usable_kits":)" << l.usable_kits
        << R"(,"surplus_kits":)" << l.surplus_kits << R"(,"utilization_percent":)" << l.utilization_percent
        << R"(,"scrap_mm2_per_sheet":)" << l.scrap_mm2_per_sheet << R"(,"material_cost":)" << l.material_cost
        << R"(,"processing_cost":)" << l.processing_cost << R"(,"setup_cost":)" << l.setup_cost << R"(,"unit_cost":)"
        << l.unit_cost << R"(,"centroid_mm":)";
    point(l.centroid_mm);
    out << R"(,"copies":)";
    array(out, l.copies, [&](const PackingCopies& c) {
        out << R"({"per_sheet":)" << c.per_sheet << R"(,"usable":)" << c.usable << R"(,"surplus":)" << c.surplus << '}';
    });
    out << R"(,"placements":)";
    array(out, l.placements, [&](const PackingPlacement& p) {
        out << R"({"design":)" << p.design << R"(,"rotation_deg":)" << p.rotation_deg << R"(,"origin_mm":)";
        point(p.origin_mm);
        out << '}';
    });
    out << R"(,"scores_x_mm":)";
    array(out, l.scores_x_mm, scalar);
    out << R"(,"scores_y_mm":)";
    array(out, l.scores_y_mm, scalar);
    out << R"(,"tabs_mm":)";
    array(out, l.tabs_mm, point);
    out << '}';
}

}  // namespace

std::vector<PackingSheet> PanelPackingOptimizer::catalog() {
    return {{457.2, 609.6, 30, {}, {}}, {406.4, 457.2, 30, {}, {}}, {533.4, 609.6, 30, {}, {}}, {}};
}

PackingReport PanelPackingOptimizer::optimize(const PackingOrder& order) {
    validate(order);
    PackingReport report;
    for (std::size_t i = 0; i < order.sheets.size(); ++i) {
        for (const auto cut : {PackingCut::Score, PackingCut::Tabs}) {
            if (order.cut != PackingCut::Either && order.cut != cut) continue;
            const Process process(order, i, cut);
            if (process.usable.empty() ||
                std::ranges::any_of(process.variants, [](const auto& v) { return v.empty(); }))
                continue;
            Search search{process, report};
            search.strips(order.weave_angle_deg, false, true);
            for (int angle = order.weave_angle_deg; angle < 360; angle += 90) {
                search.strips(angle, false, false);
                if (order.designs.size() > 1) search.strips(angle, true, false);
            }
            if (cut == PackingCut::Tabs && order.designs.size() == 1 && order.designs[0].per_kit == 1 &&
                order.designs[0].outline_mm.size() > 4) {
                for (const auto& a : process.variants[0])
                    for (const auto& b : process.variants[0])
                        if (std::abs(a.pose.rotation_deg - b.pose.rotation_deg) == 180) search.nest(a, b);
            }
            Lattice(search).run();
        }
    }
    std::stable_sort(report.pareto.begin(), report.pareto.end(), ranked_before);
    return report;
}

bool PanelPackingOptimizer::legal(const PackingOrder& order, const PackingLayout& layout) {
    validate(order);
    if (layout.sheet >= order.sheets.size() || (layout.cut != PackingCut::Tabs && layout.cut != PackingCut::Score) ||
        (order.cut != PackingCut::Either && order.cut != layout.cut))
        return false;
    const auto rebuilt = check(Process(order, layout.sheet, layout.cut), layout.placements);
    return rebuilt && rebuilt->scores_x_mm == layout.scores_x_mm && rebuilt->scores_y_mm == layout.scores_y_mm &&
           std::ranges::equal(rebuilt->tabs_mm, layout.tabs_mm,
                              [](Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; });
}

std::string PanelPackingOptimizer::json(const PackingReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << std::boolalpha << R"({"trials":)" << report.trials << R"(,"search_limited":)"
        << report.search_limited << R"(,"naive_grid":)";
    if (report.naive_grid)
        write_layout(out, *report.naive_grid);
    else
        out << "null";
    out << R"(,"pareto":)";
    array(out, report.pareto, [&](const PackingLayout& l) { write_layout(out, l); });
    return out.str() + "}";
}

std::string PanelPackingOptimizer::svg(const PackingOrder& order, const PackingLayout& layout) {
    if (!legal(order, layout)) throw std::invalid_argument("Invalid panel transforms or cuts");
    const auto& s = order.sheets[layout.sheet];
    const auto r = order.rail_width_mm;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(12) << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 )" << s.width_mm << ' '
        << s.height_mm << "\">\n";
    const auto rect = [&](Box b, const char* color) {
        out << "<rect x=\"" << b.x0 << "\" y=\"" << b.y0 << "\" width=\"" << width(b) << "\" height=\"" << height(b)
            << "\" fill=\"" << color << "\"/>\n";
    };
    const auto polygon = [&](const Shape& shape, const char* color) {
        out << "<polygon fill=\"" << color << "\" stroke=\"#123\" stroke-width=\"0.2\" points=\"";
        for (const auto v : shape.pts) out << v.x << ',' << v.y << ' ';
        out << "\"/>\n";
    };
    rect({0, 0, s.width_mm, s.height_mm}, "#789");
    rect({r, r, s.width_mm - r, s.height_mm - r}, "#eee");
    for (const auto b : s.fiducials_mm) rect(b, "#ea5");
    for (const auto b : s.tooling_holes_mm) rect(b, "#123");
    for (const auto& pose : layout.placements) {
        const auto p = translate(*make_piece(order, pose.design, pose.rotation_deg, layout.cut), pose.origin_mm);
        out << "<g data-design=\"" << pose.design << "\" data-rotation=\"" << pose.rotation_deg << "\">\n";
        polygon(p.outline, pose.design % 2 ? "#5ac" : "#4b9");
        for (const auto& part : p.parts) polygon(part, "#f96");
        out << "</g>\n";
    }
    for (double x : layout.scores_x_mm) out << "<path stroke=\"#c34\" d=\"M" << x << " 0V" << s.height_mm << "\"/>\n";
    for (double y : layout.scores_y_mm) out << "<path stroke=\"#c34\" d=\"M0 " << y << "H" << s.width_mm << "\"/>\n";
    for (const auto v : layout.tabs_mm)
        out << "<circle cx=\"" << v.x << "\" cy=\"" << v.y << "\" r=\"0.7\" fill=\"#123\"/>\n";
    return out.str() + "</svg>\n";
}

}  // namespace kr
