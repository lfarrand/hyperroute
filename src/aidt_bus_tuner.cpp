// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/aidt_bus_tuner.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using Nm = std::int64_t;
using exact::Point;
constexpr Nm bound = 10'000'000'000; // Bound arithmetic before scaling dimensions or adding offsets.

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}
Nm nm(double um) {
    require(std::isfinite(um) && std::abs(um) <= bound / 1000, "coordinate out of range");
    return std::llround(um * 1000);
}
Point point(Vec2 v) {
    return {nm(v.x), nm(v.y)};
}
Vec2 microns(Point p) {
    return {p.x / 1000., p.y / 1000.};
}
bool dimension(Nm x) {
    return x > 0 && x <= bound;
}

struct Span {
    const KiCadSegment& original;
    TuningLane lane;
    Nm length, width, origin, baseline;
    bool horizontal;
    int direction;
    Nm offset = 0, run = 0, narrow = 0;
    Point at(Nm x, Nm y) const {
        Nm along = origin + direction * x, lateral = baseline + y;
        return horizontal ? Point{along, lateral} : Point{lateral, along};
    }
    Nm ramp_end() const { return run + std::abs(offset); }
};

// A replacement retains the end stations only. Reject taps that could
// otherwise disappear inside a detour, even if the corridor is clear of
// every foreign net.
void check_taps(const KiCadPcb& board, const KiCadSegment& s) {
    auto a = s.start_um, b = s.end_um;
    auto tap = [&](const Shape& shape) {
        if (segment_closer_than(a, b, shape, s.width_um / 2))
            require(point_in_shape(a, shape) || point_in_shape(b, shape),
                    "interior connection on selected span");
    };
    for (const auto& fp : board.footprints)
        for (const auto& pad : fp.pads)
            if (pad.net_name == s.net_name && pad.on_layer(s.layer)) tap(pad.copper_shape_world());
    for (const auto& via : board.vias)
        if (via.net_name == s.net_name) tap(Shape::circle(via.position_um, via.size_um / 2));
    for (const auto& other : board.segments)
        if (&other != &s && other.net_name == s.net_name && other.layer == s.layer)
            tap(Shape::capsule(other.start_um, other.end_um, other.width_um / 2));
    for (const auto& arc : board.arcs)
        if (arc.net_name == s.net_name && arc.layer == s.layer)
            for (const auto& chord : arc.chords(true))
                tap(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2));
}

Span span(const KiCadPcb& board, TuningLane lane, Nm minimum) {
    require(lane.segment < board.segments.size(), "missing segment");
    const auto& s = board.segments[lane.segment];
    auto a = point(s.start_um), b = point(s.end_um);
    bool horizontal = a.y == b.y;
    require(!s.locked && !s.net_name.empty() && (horizontal || a.x == b.x), "locked or unsupported span");
    Nm length = std::abs(a.x - b.x) + std::abs(a.y - b.y);
    require(lane.begin_nm >= 0 && lane.begin_nm < lane.end_nm && lane.end_nm <= length &&
                dimension(lane.max_offset_nm) && (lane.side == 1 || lane.side == -1) &&
                nm(s.width_um) >= minimum,
            "invalid tuning corridor or width");
    check_taps(board, s);
    return {s,
            lane,
            length,
            nm(s.width_um),
            horizontal ? a.x : a.y,
            horizontal ? a.y : a.x,
            horizontal,
            (horizontal ? b.x > a.x : b.y > a.y) ? 1 : -1};
}

void neck(Span& p, Span& n, PairEscape spec, const BusTuneRequest& request) {
    require(dimension(spec.pin_run_nm) && dimension(spec.neck_width_nm) && dimension(spec.neck_gap_nm) &&
                dimension(spec.trunk_gap_nm) && spec.neck_width_nm >= request.min_width_nm &&
                spec.neck_width_nm < p.width && spec.neck_gap_nm >= request.clearance_nm &&
                spec.neck_gap_nm < spec.trunk_gap_nm && p.width == n.width,
            "invalid escape widths or gaps");
    Nm pitch = spec.neck_width_nm + spec.neck_gap_nm;
    Nm delta = p.width + spec.trunk_gap_nm - pitch;
    require(std::abs(p.baseline - n.baseline) == pitch, "pin pitch mismatch");
    int sign = p.baseline > n.baseline ? 1 : -1;
    p.offset = sign * (delta / 2);
    n.offset = -sign * (delta - delta / 2);
    for (auto* leg : {&p, &n}) {
        leg->run = spec.pin_run_nm;
        leg->narrow = spec.neck_width_nm;
        double length = leg->run + std::numbers::sqrt2 * std::abs(leg->offset);
        require(std::isfinite(spec.max_neck_mm) && length <= spec.max_neck_mm * 1e6, "max-neck-mm exceeded");
        require(leg->ramp_end() <= leg->lane.begin_nm && leg->length - leg->ramp_end() >= leg->lane.end_nm,
                "escape intersects tuning corridor");
    }
}

struct Piece {
    KiCadSegment wire;
    Nm end;
    PhaseTravel travel;
};
using Path = std::vector<Piece>;

// Each 45 degree excursion adds exactly 2*(sqrt(2)-1)*height,
// independently of its flat. Round only the amplitude to the board grid.
Path build(const StackupDelayModel& stack, const Span& s, int count = 0, Nm height = 0) {
    Path path;
    Nm x = 0, y = 0;
    auto line = [&](Nm to, Nm lateral, Nm width) {
        if (x == to && y == lateral) return;
        auto a = s.at(x, y), b = s.at(to, lateral);
        KiCadSegment seg;
        seg.net_id = s.original.net_id;
        seg.net_name = s.original.net_name;
        seg.layer = s.original.layer;
        seg.width_um = width / 1000.;
        seg.start_um = microns(a);
        seg.end_um = microns(b);
        auto travel = phase_trace(stack, seg.layer, seg.width_um, a, b);
        path.push_back({std::move(seg), to, travel});
        x = to;
        y = lateral;
    };
    line(s.run, 0, s.narrow);
    line(s.ramp_end(), s.offset, s.narrow);
    for (int i = 0; i < count; ++i) {
        Nm pitch = (s.lane.end_nm - s.lane.begin_nm) / count;
        Nm flat = s.lane.style == TuningStyle::Serpentine ? (pitch - 2 * height) / 2 : 0;
        Nm start = s.lane.begin_nm + i * pitch + (pitch - flat - 2 * height) / 2;
        Nm top = s.offset + s.lane.side * height;
        line(start, s.offset, s.width);
        line(start + height, top, s.width);
        line(start + height + flat, top, s.width);
        line(start + 2 * height + flat, s.offset, s.width);
    }
    line(s.length - s.ramp_end(), s.offset, s.width);
    line(s.length - s.run, 0, s.narrow);
    line(s.length, 0, s.narrow);
    return path;
}

// Merge the longitudinal breakpoints so an unmatched bend is compared
// against only the corresponding fraction of its mate's straight span.
TimingHud measure(const TuningGroup& g, const Path& p, const Path& n, double reference) {
    auto steps = g.prefix;
    std::size_t i = 0, j = 0;
    for (Nm x = 0; i < p.size();) {
        Nm end = std::min(p[i].end, n[j].end);
        auto part = [&](const Path& path, std::size_t k) {
            double fraction = double(end - x) / (path[k].end - (k ? path[k - 1].end : 0));
            return PhaseTravel{path[k].travel.um * fraction, path[k].travel.ps * fraction};
        };
        steps.push_back({part(p, i), part(n, j), (end - x) / 1000.});
        if (p[i].end == end) ++i;
        if (n[j].end == end) ++j;
        x = end;
    }
    steps.insert(steps.end(), g.suffix.begin(), g.suffix.end());
    return timing_hud(steps, g.limits, reference);
}

// Double the integer grid so two odd half-widths retain their exact sum.
// For disjoint finite segments a nearest pair contains an endpoint.
bool clear_tracks(const KiCadSegment& a, const KiCadSegment& b, Nm clearance) {
    if (a.net_name == b.net_name || a.layer != b.layer) return true;
    auto twice = [](Vec2 v) {
        auto p = point(v);
        return Point{2 * p.x, 2 * p.y};
    };
    auto u = twice(a.start_um), v = twice(a.end_um), s = twice(b.start_um), t = twice(b.end_um);
    Nm radius = nm(a.width_um) + nm(b.width_um) + 2 * clearance;
    auto inside = [&](Point x, Point y, Point z) {
        return exact::contact(x, y, z, radius) == exact::Contact::Inside;
    };
    return exact::crossing(u, v, s, t) == exact::Crossing::Apart && !inside(u, v, s) && !inside(u, v, t) &&
           !inside(s, t, u) && !inside(s, t, v);
}

bool clear_board(const KiCadPcb& pcb, const KiCadEditSet& edits, const KiCadSegment& wire, Nm clearance) {
    for (const auto& s : edits.add_segments)
        if (!clear_tracks(wire, s, clearance)) return false;
    for (const auto& s : pcb.segments)
        if (!std::ranges::binary_search(edits.remove_top_level_indices, s.top_level_index) &&
            !clear_tracks(wire, s, clearance))
            return false;
    auto a = wire.start_um, b = wire.end_um;
    double gap = clearance / 1000., radius = wire.width_um / 2;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name == wire.net_name) continue;
            double limit = radius + std::max(gap, pad.effective_clearance_um(fp).value_or(0));
            if (pad.on_layer(wire.layer) && segment_closer_than(a, b, pad.copper_shape_world(), limit))
                return false;
            if (auto hole = pad.hole_shape_world(); hole && segment_closer_than(a, b, *hole, limit))
                return false;
        }
    }
    for (const auto& via : pcb.vias)
        if (via.net_name != wire.net_name &&
            segment_closer_than(a, b, Shape::circle(via.position_um, via.size_um / 2), gap + radius))
            return false;
    for (const auto& arc : pcb.arcs)
        if (arc.net_name != wire.net_name && arc.layer == wire.layer &&
            arc.distance_to_shape_um(Shape::capsule(a, b, radius)) < gap + arc.width_um / 2)
            return false;
    for (const auto& zone : pcb.zones)
        if ((zone.is_keepout || zone.net_name != wire.net_name) && zone.on_layer(wire.layer) &&
            segment_closer_than(a, b, zone.area(), radius + std::max(gap, zone.clearance_um)))
            return false;
    return true;
}

std::vector<Path> candidates(const StackupDelayModel& stack, const Span& s, Path base, double arrival,
                             double target, double floor, Nm clearance) {
    std::vector<Path> paths;
    if (arrival >= floor) paths.push_back(std::move(base));
    if (arrival >= target) return paths;
    double ps_per_um = stack.track_ps_per_um(stack.layer_index(s.original.layer), s.original.width_um);
    double amplitude = (target - arrival) * 1000 / (ps_per_um * 2 * (std::numbers::sqrt2 - 1));
    Nm available = s.lane.end_nm - s.lane.begin_nm;
    Nm spacing = s.width + clearance;
    // Search from sparse to dense. A local phase bump has exactly one peak.
    int limit = s.lane.style == TuningStyle::PhaseBump ? 1 : 64;
    for (int count = 1; count <= limit; ++count) {
        Nm pitch = available / count;
        Nm spare = spacing * (s.lane.style == TuningStyle::Serpentine ? 2 : 1);
        if (pitch <= spare) break;
        Nm cap = std::min(s.lane.max_offset_nm, (pitch - spare) / 2);
        Nm height = std::llround(std::min(double(cap), amplitude / count));
        if (height > 0 &&
            arrival + height * count * ps_per_um * 2 * (std::numbers::sqrt2 - 1) / 1000 >= floor)
            paths.push_back(build(stack, s, count, height));
    }
    return paths;
}
} // namespace

AiDTStudio::AiDTStudio(KiCadPcb board, std::optional<PairDelayCalibration> calibration)
    : live_(std::make_shared<KiCadPcb>(std::move(board))),
      stack_(StackupDelayModel::build(*live_, calibration)) {
}

AiDTStudio::Preview AiDTStudio::preview(const BusTuneRequest& request) const {
    Preview result;
    result.base_ = live_;
    try {
        require(!request.groups.empty() && dimension(request.clearance_nm) && dimension(request.min_width_nm),
                "invalid bus selection or fabrication rules");
        KiCadEditSet edits;
        edits.enforce_min_clearance_um = request.clearance_nm / 1000.;
        std::set<std::string> nets;
        auto select = [&](TuningLane lane) {
            auto s = span(*live_, lane, request.min_width_nm);
            require(nets.insert(s.original.net_name).second, "duplicate net");
            edits.remove_top_level_indices.push_back(s.original.top_level_index);
            return s;
        };
        std::vector<std::pair<Span, Span>> spans;
        for (const auto& g : request.groups) {
            auto p = select(g.p);
            auto n = g.n ? select(*g.n) : p;
            require(p.length == n.length && p.origin == n.origin && p.direction == n.direction &&
                        p.horizontal == n.horizontal && p.original.layer == n.original.layer,
                    "unaligned pair");
            if (g.escape) neck(p, n, *g.escape, request);
            spans.emplace_back(p, n);
        }
        std::ranges::sort(edits.remove_top_level_indices);
        std::vector<TimingHud> reports;
        for (const auto& g : request.groups) {
            const auto& [p, n] = spans[reports.size()];
            auto a = build(stack_, p), b = build(stack_, n);
            auto baseline = measure(g, a, b, request.reference_ps);
            double floor = std::max(g.limits.target_ps - g.limits.tolerance_ps,
                                    request.reference_ps - g.limits.relative_ps);
            double ceiling = std::min(g.limits.target_ps + g.limits.tolerance_ps,
                                      request.reference_ps + g.limits.relative_ps);
            double target = std::max({floor, g.limits.target_ps, baseline.phase.p.ps, baseline.phase.n.ps});
            require(floor <= ceiling && std::max(baseline.phase.p.ps, baseline.phase.n.ps) <= ceiling,
                    "delay cannot be reached by adding copper");
            target = std::min(target, ceiling);
            auto positives =
                candidates(stack_, p, std::move(a), baseline.phase.p.ps, target, floor, request.clearance_nm);
            auto negatives = g.n ? candidates(stack_, n, std::move(b), baseline.phase.n.ps, target, floor,
                                              request.clearance_nm)
                                 : std::vector<Path>{Path{}};
            auto append = [&](const Path& path) {
                for (const auto& part : path) {
                    if (!clear_board(*live_, edits, part.wire, request.clearance_nm)) return false;
                    edits.add_segments.push_back(part.wire);
                }
                return true;
            };
            auto try_pair = [&](const Path& pos, const Path& neg) {
                auto hud = measure(g, pos, g.n ? neg : pos, request.reference_ps);
                if (!hud.passes()) return false;
                auto mark = edits.add_segments.size();
                if (append(pos) && append(neg)) {
                    reports.push_back(hud);
                    return true;
                }
                edits.add_segments.resize(mark);
                return false;
            };
            bool found = std::ranges::any_of(positives, [&](const Path& pos) {
                return std::ranges::any_of(negatives, [&](const Path& neg) { return try_pair(pos, neg); });
            });
            require(found, "no clearance-safe timing and phase solution in corridor");
        }
        result.next_ = std::make_shared<KiCadPcb>(read_kicad_pcb(live_->write_with_edits(edits)));
        result.edits_ = std::move(edits);
        result.reports_ = std::move(reports);
    } catch (const std::exception& e) {
        result.error_ = e.what();
    }
    return result;
}
bool AiDTStudio::commit(const Preview& preview) {
    if (!preview.ok() || preview.base_ != live_) return false;
    past_.push_back(live_);
    live_ = preview.next_;
    future_.clear();
    return true;
}
bool AiDTStudio::undo() {
    if (past_.empty()) return false;
    future_.push_back(live_);
    live_ = past_.back();
    past_.pop_back();
    return true;
}
bool AiDTStudio::redo() {
    if (future_.empty()) return false;
    past_.push_back(live_);
    live_ = future_.back();
    future_.pop_back();
    return true;
}
} // namespace kr
