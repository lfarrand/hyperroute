// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/adaptive_block_reuse.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::reuse {
namespace {
using Ring = std::vector<Vec2>;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::invalid_argument(reason);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool valid(Vec2 p) { return std::abs(p.x) < 1e9 && std::abs(p.y) < 1e9; }

void check_path(const Ring& p, bool closed) {
    require(p.size() >= (closed ? 3u : 2u), "too few vertices");
    double area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto a = p[i], b = p[(i + 1) % p.size()];
        require(valid(a), "invalid coordinate");
        if (!closed && i + 1 == p.size()) break;
        require(norm(b - a) > kZeroGap, "zero-length edge");
        if (i || closed) {
            const auto incoming = a - p[i ? i - 1 : p.size() - 1];
            require(cross(incoming, b - a) != 0 || dot(incoming, b - a) > 0, "folded edge");
        }
        area += cross(a - p.front(), b - p.front());
        for (std::size_t j = 0; j + 1 < i; ++j) {
            if (closed && i + 1 == p.size() && j == 0) continue;
            require(!segments_intersect(a, b, p[j], p[j + 1]), "self-intersection");
        }
    }
    require(!closed || std::abs(area) > kZeroGap, "degenerate polygon");
}

double rim(Vec2 a, Vec2 b, const Ring& polygon) {
    double d = 1e100;
    for (std::size_t i = 0; i < polygon.size(); ++i)
        d = std::min(d, dist_segment_segment(a, b, polygon[i], polygon[(i + 1) % polygon.size()]));
    return d;
}

using Contract = std::map<std::string, std::pair<std::string, std::string>>;

void check_mapping(const Contract& expected, const Layout& l) {
    require(l.routes.size() == expected.size(), "net count");
    std::set<std::string> nets;
    std::set<std::pair<std::string, std::string>> pads;
    std::map<std::string, std::string> footprints;
    for (const auto& [name, r] : l.routes) {
        require(expected.contains(name) && !r.net.empty() && nets.insert(r.net).second, "net bijection");
        require(expected.at(name) == std::pair{r.pads[0].pin, r.pads[1].pin}, "pin assignment");
        for (const auto& pad : r.pads) {
            require(!pad.ref.empty() && !pad.number.empty() && !pad.footprint.empty() &&
                    pads.emplace(pad.ref, pad.number).second && positive(pad.diameter_um) &&
                    footprints.emplace(pad.ref, pad.footprint).first->second == pad.footprint, "physical pad");
        }
        check_path(r.path, false);
    }
}

void check_copper(const Block& block, const Layout& l, Qualification& row) {
    std::vector<std::pair<std::string, Shape>> copper;
    for (const auto& [name, m] : row.nets) {
        const auto& r = m.adapted;
        const auto& p = r.path;
        auto add = [&](Vec2 a, Vec2 b, double radius) {
            const Shape shape = Shape::capsule(a, b, radius);
            if (!point_in_polygon(a, l.outline) || rim(a, b, l.outline) < radius + block.edge_um)
                row.failures.push_back(name + " outline");
            for (const auto& hole : l.cutouts)
                if (dist_segment_shape(a, b, Shape::polygon(hole)) < radius + block.edge_um)
                    row.failures.push_back(name + " cutout");
            for (const auto& keepout : l.keepouts)
                if (dist_segment_shape(a, b, Shape::polygon(keepout)) < radius + block.clearance_um)
                    row.failures.push_back(name + " keepout");
            for (const auto& [other, s] : copper)
                if (other != name && dist_shape_shape(shape, s) + kZeroGap < block.clearance_um)
                    row.failures.push_back(name + " clearance " + other);
            copper.emplace_back(name, shape);
        };
        for (std::size_t i = 1; i < p.size(); ++i) add(p[i - 1], p[i], m.width_um / 2);
        add(p.front(), p.front(), r.pads[0].diameter_um / 2);
        add(p.back(), p.back(), r.pads[1].diameter_um / 2);
    }
}

void adapt(const Block& block, const Link& link, const Layout& l,
           const ImpedanceSynthesizer& solver, Qualification& row) {
    StackupTrace trace{l.region, l.layer, l.geometry, block.frequency_hz};
    trace = solver.synthesize(trace, SynthesisAxis::Width, link.single_ohm, l.min_width_um, l.max_width_um);
    // Quantise dimensions before solving again so the tested widths survive a native save.
    trace.width_um = std::clamp(std::round(trace.width_um * 1000) / 1000, l.min_width_um, l.max_width_um);
    auto estimate = solver.solve(trace);
    const double uncoupled_ps_per_mm = estimate.delay.ps_per_mm;
    double coupled_um = 0;
    const double single = estimate.impedance_ohm - link.single_ohm;
    auto& first = row.nets[link.primary.name];
    first.adapted = l.routes.at(link.primary.name);
    Measurement* second = nullptr;
    if (link.mate) {
        second = &row.nets[link.mate->name];
        second->adapted = l.routes.at(link.mate->name);
        const auto& a = first.adapted.path;
        auto& b = second->adapted.path;
        require(a.size() == 2 && b.size() == 2, "coupled run must be straight");
        const double length = norm(a[1] - a[0]);
        const Vec2 u = (a[1] - a[0]) * (1 / length), n{-u.y, u.x};
        require(std::abs(dot(n, b[1] - b[0])) <= kZeroGap &&
                dot(u, b[1] - a[0]) > 0 && dot(u, b[0] - a[0]) < length &&
                dot(u, b[1] - b[0]) > 0, "pair not parallel and overlapping");
        coupled_um = std::min(length, dot(u, b[1] - a[0])) - std::max(0., dot(u, b[0] - a[0]));
        trace.differential = true;
        const double pitch = dot(n, b[0] - a[0]);
        const auto ideal = solver.synthesize(trace, SynthesisAxis::Spacing, link.differential_ohm,
                                             block.clearance_um, l.max_gap_um);
        if (l.movable_mates) {
            const double target = std::round(ideal.spacing_um * 1000) / 1000 + trace.width_um;
            const Vec2 shift = n * (std::copysign(target, pitch) - pitch);
            for (auto& point : b) point = point + shift;
        }
        trace.spacing_um = std::abs(dot(n, b[0] - a[0])) - trace.width_um;
        require(trace.spacing_um > 0 && trace.spacing_um <= l.max_gap_um + kZeroGap, "invalid physical gap");
        estimate = solver.solve(trace);
    }
    auto measure = [&](Measurement& m) {
        m.width_um = trace.width_um;
        m.gap_um = trace.spacing_um;
        m.single_delta_ohm = single;
        m.pair_delta_ohm = second ? estimate.impedance_ohm - link.differential_ohm : 0;
        const auto& p = m.adapted.path;
        double length_um = 0;
        for (std::size_t i = 1; i < p.size(); ++i) length_um += norm(p[i] - p[i - 1]);
        // Staggered launches share only the longitudinal overlap of the two runs.
        m.delay_ps = (coupled_um * estimate.delay.ps_per_mm +
                      std::max(0., length_um - coupled_um) * uncoupled_ps_per_mm) / 1000;
        m.delay_margin_ps = link.max_delay_ps - m.delay_ps;
        if (!positive(m.delay_ps) || m.delay_margin_ps < 0) row.failures.push_back(m.adapted.net + " delay");
        if (!(std::abs(single) <= link.tolerance_ohm && std::abs(m.pair_delta_ohm) <= link.tolerance_ohm))
            row.failures.push_back(m.adapted.net + " impedance");
    };
    measure(first);
    if (second) {
        measure(*second);
        first.skew_margin_ps = second->skew_margin_ps =
            link.max_skew_ps - std::abs(first.delay_ps - second->delay_ps);
        if (first.skew_margin_ps < 0) row.failures.push_back(link.primary.name + " skew");
    }
}

Qualification evaluate(const Block& block, const Contract& pins, const Layout& l) {
    Qualification row;
    try {
        check_mapping(pins, l);
        check_path(l.outline, true);
        for (const auto& ring : l.keepouts) check_path(ring, true);
        for (const auto& hole : l.cutouts) {
            check_path(hole, true);
            for (std::size_t i = 0; i < hole.size(); ++i)
                require(point_in_polygon(hole[i], l.outline) &&
                        rim(hole[i], hole[(i + 1) % hole.size()], l.outline) > kZeroGap, "cutout outside");
            for (const auto& prev : l.cutouts) {
                if (&prev == &hole) break;
                require(dist_shape_shape(Shape::polygon(prev), Shape::polygon(hole)) > kZeroGap, "cutout overlap");
            }
        }
        require(l.geometry == LineGeometry::Microstrip || l.geometry == LineGeometry::Stripline ||
                l.geometry == LineGeometry::AsymmetricStripline, "expected a planar stackup");
        const ImpedanceSynthesizer solver(l.stackup);
        require(l.stackup.regions.contains(l.region), "missing stackup region");
        row.layers = l.stackup.regions.at(l.region).foils.size();
        for (const auto& link : block.links) adapt(block, link, l, solver, row);
        check_copper(block, l, row);
    } catch (const std::invalid_argument& e) {
        row.failures.emplace_back(e.what());
    }
    return row;
}
} // namespace

Matrix qualify(const Block& block, const std::vector<Layout>& layouts, unsigned workers) {
    require(!block.links.empty() && positive(block.clearance_um) && positive(block.edge_um) &&
            positive(block.frequency_hz) && workers > 0, "invalid contract");
    Contract pins;
    std::set<std::string> used;
    auto append = [&](const Net& net) {
        require(!net.name.empty() && !net.source.empty() && !net.sink.empty() &&
                used.insert(net.source).second && used.insert(net.sink).second &&
                pins.emplace(net.name, std::pair{net.source, net.sink}).second, "logical bijection");
    };
    for (const auto& link : block.links) {
        require(positive(link.single_ohm) && positive(link.max_delay_ps) &&
                std::isfinite(link.tolerance_ohm) && link.tolerance_ohm >= 0 &&
                (!link.mate || (positive(link.differential_ohm) && std::isfinite(link.max_skew_ps) &&
                                link.max_skew_ps >= 0)), "invalid electrical limits");
        append(link.primary);
        if (link.mate) append(*link.mate);
    }
    Matrix result;
    std::vector<Qualification*> rows;
    for (const auto& l : layouts) {
        auto [it, fresh] = result.try_emplace(l.name);
        require(fresh && !l.name.empty(), "ambiguous layout name");
        rows.push_back(&it->second);
    }
    const auto count = std::min<std::size_t>(workers, layouts.size());
    auto run = [&](std::size_t start) {
        for (auto i = start; i < layouts.size(); i += count)
            *rows[i] = evaluate(block, pins, layouts[i]);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < count; ++i) jobs.push_back(std::async(std::launch::async, run, i));
    if (count) run(0);
    for (auto& job : jobs) job.get();
    return result;
}

std::string format_matrix(const Matrix& matrix) {
    auto cell = [](const std::string& text) {
        std::string out;
        for (char c : text) {
            switch (c) {
                case '\\': out += "\\\\"; break;
                case '\t': out += "\\t"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                default: out += c;
            }
        }
        return out;
    };
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "layout\tresult\tlayers\tlogical\tphysical\twidth_um\tgap_um\tsingle_delta_ohm\tpair_delta_ohm"
           "\tdelay_ps\tdelay_margin_ps\tskew_margin_ps\tfailure\n";
    for (const auto& [layout, row] : matrix) {
        const auto prefix = cell(layout) + (row.pass() ? "\tPASS\t" : "\tFAIL\t") + std::to_string(row.layers);
        for (const auto& [net, m] : row.nets) {
            out << prefix << '\t' << cell(net) << '\t' << cell(m.adapted.net) << '\t' << m.width_um << '\t'
                << m.gap_um << '\t' << m.single_delta_ohm << '\t' << m.pair_delta_ohm << '\t' << m.delay_ps
                << '\t' << m.delay_margin_ps << '\t' << m.skew_margin_ps << "\t\n";
        }
        for (const auto& failure : row.failures)
            out << prefix << "\t\t\t\t\t\t\t\t\t\t" << cell(failure) << '\n';
    }
    return out.str();
}
} // namespace kr::reuse
