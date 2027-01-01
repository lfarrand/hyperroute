// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/adaptive_block_reuse.hpp"

#include "kr/sexpr.hpp"
#include "kr/stackup_profile_binder.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::reuse {
namespace {
using Ring = std::vector<Vec2>;

// A standalone board has no project file. Apply KiCad 10.0.9 defaults
// before synthesis, even when the fabricator permits smaller features.
constexpr double track_floor = 200, clearance_floor = 200, edge_floor = 500;
constexpr double drill_floor = 300, annulus_floor = 100, hole_spacing = 250;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::invalid_argument(reason);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool floor_value(double x) { return std::isfinite(x) && x >= 0; }
bool on_grid(double x) { return std::abs(x) < 1e6 && x == std::round(x * 1000) / 1000; }
bool identifier(const std::string& s) {
    return !s.empty() && std::ranges::all_of(s, [](unsigned char c) { return c > 32 && c < 127; });
}

void check_path(const Ring& p, bool closed) {
    require(p.size() >= (closed ? 3u : 2u), "too few vertices");
    double area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto a = p[i], b = p[(i + 1) % p.size()];
        require(on_grid(a.x) && on_grid(a.y), "coordinate outside KiCad nanometre grid");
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
    for (const auto& [name, _] : expected)
        require(l.routes.contains(name), "net count: missing " + name);
    require(l.routes.size() == expected.size(), "net count: extra physical route");
    std::set<std::string> nets;
    std::set<std::pair<std::string, std::string>> pads;
    std::map<std::string, std::string> footprints;
    for (const auto& [name, r] : l.routes) {
        require(identifier(r.net) && nets.insert(r.net).second, "net bijection " + name);
        require(expected.at(name) == std::pair{r.pads[0].pin, r.pads[1].pin}, "pin assignment " + name);
        for (const auto& pad : r.pads) {
            require(identifier(pad.ref) && identifier(pad.number) && identifier(pad.footprint) &&
                    pads.emplace(pad.ref, pad.number).second && positive(pad.diameter_um) &&
                    on_grid(pad.diameter_um) && on_grid(pad.drill_um) && floor_value(pad.drill_um) &&
                    (pad.drill_um == 0 || (pad.drill_um >= drill_floor &&
                     pad.diameter_um >= pad.drill_um + 2 * annulus_floor)) &&
                    footprints.emplace(pad.ref, pad.footprint).first->second == pad.footprint, "physical pad " + name);
        }
        check_path(r.path, false);
    }
}

void margin(Qualification& row, const std::string& key, double slack) {
    auto [it, fresh] = row.margins_um.emplace(key, slack);
    if (!fresh) it->second = std::min(it->second, slack);
}

void check_copper(const Block& block, const Layout& l, Qualification& row) {
    // Keep the centre lines in integer nm and radii in half nm. Equal
    // clearances then compare exactly for parallel horizontal or vertical runs.
    auto nm = [](Vec2 p) { return Vec2{std::round(p.x * 1000), std::round(p.y * 1000)}; };
    std::vector<std::pair<std::string, Shape>> copper_nm;
    for (const auto& [name, m] : row.nets) {
        const auto& r = m.adapted;
        const auto& p = r.path;
        if (r.pads[0].drill_um > 0 && r.pads[1].drill_um > 0)
            margin(row, name + " hole spacing", norm(p.back() - p.front()) -
                   (r.pads[0].drill_um + r.pads[1].drill_um) / 2 - hole_spacing);
        auto add = [&](Vec2 a, Vec2 b, double radius) {
            const Shape shape = Shape::capsule(nm(a), nm(b), std::round(radius * 2000) / 2);
            const double d = rim(a, b, l.outline);
            const bool inside = point_in_polygon(a, l.outline) && point_in_polygon(b, l.outline);
            margin(row, name + " outline", (inside ? d : -d) - radius - block.edge_um);
            auto obstacles = [&](const auto& rings, const char* kind, double floor) {
                for (std::size_t i = 0; i < rings.size(); ++i)
                    margin(row, name + kind + std::to_string(i),
                           dist_segment_shape(a, b, Shape::polygon(rings[i])) - radius - floor);
            };
            obstacles(l.cutouts, " cutout ", block.edge_um);
            obstacles(l.keepouts, " keepout ", block.clearance_um);
            for (const auto& [other, s] : copper_nm) {
                if (other == name) continue;
                const double gap = dist_segment_segment(shape.a, shape.b, s.a, s.b) - shape.r - s.r;
                margin(row, name + " clearance " + other, gap / 1000 - block.clearance_um);
            }
            copper_nm.emplace_back(name, shape);
        };
        for (std::size_t i = 1; i < p.size(); ++i) add(p[i - 1], p[i], m.width_um / 2);
        add(p.front(), p.front(), r.pads[0].diameter_um / 2);
        add(p.back(), p.back(), r.pads[1].diameter_um / 2);
    }
}

void adapt(const Block& block, const Link& link, const Layout& l,
           const ImpedanceSynthesizer& solver, Qualification& row) {
    StackupTrace trace{l.region, l.layer, l.geometry, block.frequency_hz};
    const double floor = std::max({link.min_width_um, l.min_width_um, track_floor});
    require(floor <= l.max_width_um, "width below fabrication floor");
    trace.width_um = floor == l.max_width_um ? floor :
        solver.synthesize(trace, SynthesisAxis::Width, link.single_ohm, floor, l.max_width_um).width_um;
    trace.width_um = detail::round_profile_dimension(trace.width_um, l.grid_um, floor, l.max_width_um);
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
        trace.differential = true;
        const double pitch = dot(n, b[0] - a[0]);
        if (l.movable_mates) {
            const double gap = block.clearance_um == l.max_gap_um ? l.max_gap_um :
                solver.synthesize(trace, SynthesisAxis::Spacing, link.differential_ohm,
                                  block.clearance_um, l.max_gap_um).spacing_um;
            const double target = trace.width_um +
                detail::round_profile_dimension(gap, l.grid_um, block.clearance_um, l.max_gap_um);
            const Vec2 shift = n * (std::copysign(target, pitch) - pitch);
            for (auto& point : b) {
                point.x = std::round((point.x + shift.x) * 1000) / 1000;
                point.y = std::round((point.y + shift.y) * 1000) / 1000;
            }
            check_path(b, false);
            require(std::abs(dot(n, b[1] - b[0])) <= kZeroGap, "rounded pair not parallel");
        }
        // The exported centre lines determine both the coupling and the delay.
        coupled_um = std::min(length, dot(u, b[1] - a[0])) - std::max(0., dot(u, b[0] - a[0]));
        trace.spacing_um = std::abs(dot(n, b[0] - a[0])) - trace.width_um;
        // For axis-aligned runs the exact pitch is an integral number of nm.
        // Avoid losing a boundary gap to subtraction at a large board offset.
        if ((a[0].x == a[1].x && b[0].x == b[1].x) || (a[0].y == a[1].y && b[0].y == b[1].y))
            trace.spacing_um = std::round(trace.spacing_um * 1000) / 1000;
        require(coupled_um > 0 && positive(trace.spacing_um), "invalid physical gap");
        margin(row, link.primary.name + " minimum gap", trace.spacing_um - block.clearance_um);
        margin(row, link.primary.name + " maximum gap", l.max_gap_um - trace.spacing_um);
        estimate = solver.solve(trace);
    }
    auto measure = [&](Measurement& m) {
        m.width_um = trace.width_um;
        margin(row, m.adapted.net + " minimum width", trace.width_um - floor);
        margin(row, m.adapted.net + " maximum width", l.max_width_um - trace.width_um);
        m.gap_um = trace.spacing_um;
        m.paired = second != nullptr;
        m.single_ps_per_mm = uncoupled_ps_per_mm;
        m.pair_ps_per_mm = second ? estimate.delay.ps_per_mm : 0;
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
        m.single_margin_ohm = link.tolerance_ohm - std::abs(single);
        m.pair_margin_ohm = link.tolerance_ohm - std::abs(m.pair_delta_ohm);
        if (m.single_margin_ohm < 0) row.failures.push_back(m.adapted.net + " single impedance");
        if (second && m.pair_margin_ohm < 0) row.failures.push_back(m.adapted.net + " pair impedance");
    };
    measure(first);
    if (second) {
        measure(*second);
        first.skew_ps = second->skew_ps = std::abs(first.delay_ps - second->delay_ps);
        first.skew_margin_ps = second->skew_margin_ps = link.max_skew_ps - first.skew_ps;
        if (first.skew_margin_ps < 0) row.failures.push_back(link.primary.name + " skew");
    }
}

void verify_export(const KiCadPcb& pcb, const Layout& l, const Qualification& row) {
    std::map<std::pair<std::string, std::string>, const KiCadPad*> terminals;
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads)
            require(terminals.emplace(std::pair{fp.reference, pad.pad_number}, &pad).second, "duplicate land");
    std::size_t segment = 0;
    for (const auto& [name, m] : row.nets) {
        const auto& route = m.adapted;
        for (const auto& pad : route.pads) {
            const auto entry = terminals.extract({pad.ref, pad.number});
            const auto pos = &pad == &route.pads.front() ? route.path.front() : route.path.back();
            require(entry && entry.mapped()->net_name == route.net && entry.mapped()->on_layer(l.layer) &&
                    norm(entry.mapped()->position_um - pos) < kZeroGap &&
                    std::abs(entry.mapped()->size_um.x - pad.diameter_um) < kZeroGap &&
                    std::abs(entry.mapped()->drill_um - pad.drill_um) < kZeroGap, "reloaded terminal " + name);
        }
        for (std::size_t i = 1; i < route.path.size(); ++i) {
            require(segment < pcb.segments.size(), "missing copper " + name);
            const auto& s = pcb.segments[segment++];
            require(s.net_name == route.net && s.layer == l.layer && std::abs(s.width_um - m.width_um) < kZeroGap &&
                    norm(s.start_um - route.path[i - 1]) < kZeroGap && norm(s.end_um - route.path[i]) < kZeroGap,
                    "reloaded copper " + name);
        }
    }
    require(terminals.empty() && segment == pcb.segments.size(), "extra copper");
}

// Keep the physical net and terminal sets closed. In particular, do not
// manufacture a ground pin when the schematic has no return connection.
std::string export_board(const Block& block, const Layout& l, const Qualification& row) {
    auto board = l.stackup.to_kicad_pcb(l.region);
    board.erase(board.rfind(')'));
    const std::string side = l.layer == "B.Cu" ? "B" : "F";
    board.insert(board.find("(1 \"F.Mask\""), "(25 \"Edge.Cuts\" user) (5 \"F.SilkS\" user) (7 \"B.SilkS\" user) ");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << board << std::fixed << std::setprecision(6);
    auto point = [&](Vec2 p) { out << p.x / 1000 << ' ' << p.y / 1000; };
    auto edge = [&](const Ring& ring) {
        auto prev = ring.back();
        for (auto p : ring) {
            out << "(gr_line (start ";
            point(prev);
            out << ") (end ";
            point(p);
            out << ") (stroke (width 0.05) (type default)) (layer \"Edge.Cuts\"))\n";
            prev = p;
        }
    };
    edge(l.outline);
    for (const auto& hole : l.cutouts) edge(hole);
    auto polygon = [&](const Ring& ring) {
        out << " (polygon (pts";
        for (auto p : ring) {
            out << " (xy ";
            point(p);
            out << ")";
        }
        out << ")))\n";
    };
    for (const auto& keepout : l.keepouts) {
        out << "(zone (net 0) (net_name \"\") (layer " << quote_kicad_string(l.layer)
            << ") (hatch edge 0.5) (keepout (tracks not_allowed) (vias not_allowed)"
               " (pads not_allowed) (copperpour not_allowed) (footprints allowed))";
        polygon(keepout);
    }

    using Land = std::tuple<Pad, Vec2, std::string>;
    std::map<std::string, std::vector<Land>> footprints;
    int id = 0, plane = 0;
    std::string plane_name;
    for (const auto& [_, m] : row.nets) {
        const auto& r = m.adapted;
        const auto net = std::to_string(++id);
        if (m.reference) {
            plane = id;
            plane_name = r.net;
        }
        out << "(net " << net << " " << quote_kicad_string(r.net) << ")\n";
        for (int i = 0; i < 2; ++i)
            footprints[r.pads[i].ref].emplace_back(r.pads[i], i ? r.path.back() : r.path.front(),
                                                   net + " " + quote_kicad_string(r.net));
        for (std::size_t j = 1; j < r.path.size(); ++j) {
            out << "(segment (start ";
            point(r.path[j - 1]);
            out << ") (end ";
            point(r.path[j]);
            out << ") (width " << m.width_um / 1000 << ") (layer " << quote_kicad_string(l.layer)
                << ") (net " << net << "))\n";
        }
    }
    for (const auto& foil : l.stackup.regions.at(l.region).foils) {
        if (!foil.reference_plane) continue;
        out << "(zone (net " << plane << ") (net_name " << quote_kicad_string(plane_name)
            << ") (layer " << quote_kicad_string(foil.layer) << ") (hatch edge 0.5)"
            << " (connect_pads yes (clearance " << block.clearance_um / 1000 << ")) (min_thickness "
            << std::max(l.min_width_um, track_floor) / 1000 << ") (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)"
               " (island_removal_mode 1))";
        polygon(l.outline);
    }
    for (const auto& [ref, pads] : footprints) {
        const auto origin = std::get<1>(pads.front());
        out << "(footprint " << quote_kicad_string(std::get<0>(pads.front()).footprint)
            << " (layer \"" << side << ".Cu\") (at ";
        point(origin);
        out << ") (property \"Reference\" " << quote_kicad_string(ref)
            << " (at 0 0) (layer \"" << side << ".SilkS\") (hide yes)) (attr smd)\n";
        for (const auto& [pad, p, net] : pads) {
            const bool plated = pad.drill_um > 0;
            require(plated || l.layer == side + ".Cu", "inner route needs plated terminals");
            out << "(pad " << quote_kicad_string(pad.number) << (plated ? " thru_hole" : " smd")
                << " circle (at ";
            point(p - origin);
            out << ") (size " << pad.diameter_um / 1000 << " " << pad.diameter_um / 1000 << ")";
            if (plated) out << " (drill " << pad.drill_um / 1000 << ") (layers \"*.Cu\" \"*.Mask\")";
            else out << " (layers \"" << side << ".Cu\" \"" << side << ".Mask\")";
            out << " (net " << net << "))\n";
        }
        out << ")\n";
    }

    const auto text = out.str() + ")\n";
    verify_export(read_kicad_pcb(text), l, row);
    return text;
}

// Zone clearance sets the distance to other copper. Only a project rule
// sets the distance from the filled reference plane to Edge.Cuts.
std::string project_rules(const Block& block, const Layout& l) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6)
        << R"({"board":{"design_settings":{"rules":{"min_clearance":)" << block.clearance_um / 1000
        << R"(,"min_track_width":)" << std::max(track_floor, l.min_width_um) / 1000
        << R"(,"min_copper_edge_clearance":)" << block.edge_um / 1000 << "}}}}\n";
    return out.str();
}

Qualification evaluate(Block block, const Contract& pins, const Layout& l) {
    Qualification row;
    try {
        const auto region = l.stackup.regions.find(l.region);
        require(region != l.stackup.regions.end(), "missing stackup region");
        row.layers = region->second.foils.size();
        check_mapping(pins, l);
        require(floor_value(l.min_edge_um) && floor_value(l.min_clearance_um) &&
                positive(l.grid_um) && positive(l.min_width_um) && l.min_width_um <= l.max_width_um &&
                positive(l.max_width_um) && positive(l.max_gap_um), "invalid fabrication limits");
        block.clearance_um = std::max({block.clearance_um, l.min_clearance_um, clearance_floor});
        block.edge_um = std::max({block.edge_um, l.min_edge_um, edge_floor});
        require(on_grid(block.edge_um) && on_grid(block.clearance_um) && on_grid(l.min_width_um),
                "project floor outside KiCad nanometre grid");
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
        for (const auto& foil : region->second.foils) {
            require(on_grid(foil.thickness_um), "copper thickness outside KiCad nanometre grid");
            for (const auto& ply : foil.below)
                require(on_grid(ply.pressed_um * ply.count), "dielectric outside KiCad nanometre grid");
        }
        if (block.reference) {
            Measurement m;
            m.reference = true;
            m.adapted = l.routes.at(block.reference->name);
            for (const auto& pad : m.adapted.pads) require(pad.drill_um > 0, "unplated return");
            const double floor = std::max(l.min_width_um, track_floor);
            const double width = std::ceil(floor / l.grid_um) * l.grid_um;
            m.width_um = detail::round_profile_dimension(width, l.grid_um, floor, l.max_width_um);
            margin(row, m.adapted.net + " minimum width", m.width_um - floor);
            margin(row, m.adapted.net + " maximum width", l.max_width_um - m.width_um);
            row.nets.emplace(block.reference->name, std::move(m));
        }
        for (const auto& link : block.links) {
            try {
                adapt(block, link, l, solver, row);
            } catch (const std::invalid_argument& e) {
                row.nets.erase(link.primary.name);
                if (link.mate) row.nets.erase(link.mate->name);
                row.failures.push_back(link.primary.name + " adaptation: " + e.what());
            }
        }
        check_copper(block, l, row);
        for (const auto& [key, slack] : row.margins_um)
            if (slack < 0) row.failures.push_back(key);
        if (row.failures.empty()) {
            row.board_text = export_board(block, l, row);
            row.project_text = project_rules(block, l);
        }
    } catch (const ParseError& e) {
        row.failures.emplace_back(e.what());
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
        require(identifier(net.name) && identifier(net.source) && identifier(net.sink) &&
                used.insert(net.source).second && used.insert(net.sink).second &&
                pins.emplace(net.name, std::pair{net.source, net.sink}).second, "logical bijection");
    };
    for (const auto& link : block.links) {
        require(floor_value(link.min_width_um) && positive(link.single_ohm) && positive(link.max_delay_ps) &&
                std::isfinite(link.tolerance_ohm) && link.tolerance_ohm >= 0 &&
                (!link.mate || (positive(link.differential_ohm) && std::isfinite(link.max_skew_ps) &&
                                link.max_skew_ps >= 0)), "invalid electrical limits");
        append(link.primary);
        if (link.mate) append(*link.mate);
    }
    if (block.reference) append(*block.reference);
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
        << "layout\tresult\tlayers\tlogical\tphysical\tcheck\tvalue\tmargin\tunit\tstatus\n";
    for (const auto& [layout, row] : matrix) {
        const auto prefix = cell(layout) + (row.pass() ? "\tPASS\t" : "\tFAIL\t") + std::to_string(row.layers);
        for (const auto& [net, m] : row.nets) {
            const auto key = prefix + '\t' + cell(net) + '\t' + cell(m.adapted.net) + '\t';
            auto value = [&](const char* check, double x, const char* unit, std::optional<double> slack = {}) {
                out << key << check << '\t' << x << '\t';
                if (slack) out << *slack;
                out << '\t' << unit << '\t' << (slack && *slack < 0 ? "FAIL" : "PASS") << '\n';
            };
            for (const auto& pad : m.adapted.pads)
                out << key << "terminal " << cell(pad.pin) << '\t' << cell(pad.ref) << ' ' << cell(pad.number)
                    << "\t\t\tPASS\n";
            value("width", m.width_um, "um");
            if (m.reference) continue;
            value("single rate", m.single_ps_per_mm, "ps/mm");
            value("single impedance delta", m.single_delta_ohm, "ohm", m.single_margin_ohm);
            value("delay", m.delay_ps, "ps", m.delay_margin_ps);
            if (m.paired) {
                value("gap", m.gap_um, "um");
                value("pair rate", m.pair_ps_per_mm, "ps/mm");
                value("pair impedance delta", m.pair_delta_ohm, "ohm", m.pair_margin_ohm);
                value("skew", m.skew_ps, "ps", m.skew_margin_ps);
            }
        }
        for (const auto& [key, slack] : row.margins_um)
            out << prefix << "\t\t\t" << cell(key) << "\t\t" << slack << "\tum\t" << (slack < 0 ? "FAIL" : "PASS") << '\n';
        for (const auto& failure : row.failures)
            out << prefix << "\t\t\t" << cell(failure) << "\t\t\t\tFAIL\n";
    }
    return out.str();
}
} // namespace kr::reuse
