// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/surface_flux_leakage_2d.hpp"
#include "kr/shunt_spreading_sense.hpp"
#include "board_shapes.hpp"
#include "insulation_surface.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>

namespace kr {
namespace {
using namespace conduction_detail;
using Matrix = std::vector<Axis>;

void stamp(Matrix &a, std::size_t i, std::size_t j, double conductance) {
    a[i][i] += conductance;
    a[j][j] += conductance;
    a[i][j] -= conductance;
    a[j][i] -= conductance;
}

Box intersection(Box a, Box b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

Matrix sheet(const SurfaceLayout &l, std::size_t count, int refinement) {
    Axis xs, ys;
    auto cut = [&](Box b) {
        if (!valid(b) || !contains(l.roi, {b.x0, b.y0}) || !contains(l.roi, {b.x1, b.y1})) return false;
        xs.insert(xs.end(), {b.x0, b.x1});
        ys.insert(ys.end(), {b.y0, b.y1});
        return true;
    };
    if (!cut(l.roi)) return {};
    std::vector<std::pair<Box, const SurfaceLand *>> exposed;
    for (auto &land : l.lands) {
        if (land.node >= count || !valid(land.copper)) return {};
        if (!land.opening) continue;
        Box a = land.copper, b = *land.opening;
        if (!valid(b)) return {};
        Box contact = intersection(a, b);
        if (contact.x1 <= contact.x0 || contact.y1 <= contact.y0) continue;
        if (!cut(contact)) return {};
        exposed.emplace_back(contact, &land);
    }
    for (auto slot : l.slots)
        if (!cut(slot) || slot.x1 == slot.x0 || slot.y1 == slot.y0) return {};
    if (l.substrate) {
        for (const auto &hole : l.substrate->holes)
            if (!cut(intersection(hole.bbox(), l.roi))) return {};
    }
    auto x = mesh(xs, l.pitch_um, refinement), y = mesh(ys, l.pitch_um, refinement);
    const auto nx = x.size(), ny = y.size();
    Grid g(nx, ny, 1);
    if (g.edges.empty()) return {};
    std::vector<std::size_t> electrode(nx * ny, count);
    std::vector<bool> sampled(exposed.size());
    for (std::size_t j = 0; j < ny; ++j)
        for (std::size_t i = 0; i < nx; ++i) {
            auto index = i + nx * j;
            const Vec2 p{x[i], y[j]};
            for (std::size_t k = 0; k < exposed.size(); ++k) {
                const auto &[box, land] = exposed[k];
                if (!box.contains(p)) continue;
                // Projection onto a pad edge can leave a small roundoff error.
                if (!land->contact.empty() && std::none_of(land->contact.begin(), land->contact.end(),
                        [&](const Shape &shape) { return dist_point_shape(p, shape) <= kZeroGap; })) continue;
                if (l.substrate && !point_in_shape(p, *l.substrate)) continue;
                auto &e = electrode[index];
                if (e != count && e != land->node) return {};
                e = land->node;
                sampled[k] = true;
            }
            if (!i || !j) continue;
            Vec2 mid{std::midpoint(x[i - 1], x[i]), std::midpoint(y[j - 1], y[j])};
            if (std::any_of(l.slots.begin(), l.slots.end(), [&](Box b) { return contains(b, mid); })) continue;
            if (l.substrate && !point_in_shape(mid, *l.substrate)) continue;
            const double ratio = (y[j] - y[j - 1]) / (x[i] - x[i - 1]);
            g.edges[index - 1][0] += 0.5 * ratio;
            g.edges[index - 1 - nx][0] += 0.5 * ratio;
            g.edges[index - nx][1] += 0.5 / ratio;
            g.edges[index - 1 - nx][1] += 0.5 / ratio;
        }
    if (std::ranges::find(sampled, false) != sampled.end()) return {};
    // Unit electrode excitations, all other exposed nets grounded.
    Matrix currents(count, Axis(count));
    for (std::size_t source = 0; source < count; ++source) {
        Axis v(nx * ny, std::numeric_limits<double>::quiet_NaN());
        for (std::size_t i = 0; i < v.size(); ++i)
            if (electrode[i] != count) v[i] = electrode[i] == source ? 1 : 0;
        if (!g.solve(v)) return {};
        for (std::size_t i = 0; i < v.size(); ++i)
            if (electrode[i] != count) currents[source][electrode[i]] += g.flux(i, v);
    }
    Matrix result(count, Axis(count));
    for (std::size_t a = 0; a < count; ++a) {
        for (std::size_t b = 0; b < a; ++b) {
            double ab = currents[a][b], ba = currents[b][a];
            if (!(std::abs(ab - ba) < 1e-7 && ab < 1e-7)) return {};
            stamp(result, a, b, std::max(0., -0.5 * (ab + ba)));
        }
        if (!(std::abs(std::accumulate(currents[a].begin(), currents[a].end(), 0.0)) < 1e-7)) return {};
    }
    return result;
}

// The grounded nodal matrix is positive definite. Gauss-Jordan on this
// small circuit also gives the driving-point resistances on the inverse diagonal.
bool circuit(Matrix a, const SurfaceCircuit &c, Axis &v, Axis &resistance) {
    const auto n = a.size();
    Matrix inverse(n, Axis(n));
    v.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (c.fixed_v[i]) {
            if (!std::isfinite(*c.fixed_v[i])) return false;
            v[i] = *c.fixed_v[i];
            a[i].assign(n, 0);
            a[i][i] = 1;
        } else
            inverse[i][i] = 1;
    }
    for (std::size_t k = 0; k < n; ++k) {
        double pivot = a[k][k];
        if (!(pivot > 0 && std::isfinite(pivot))) return false;
        for (std::size_t j = 0; j < n; ++j) {
            a[k][j] /= pivot;
            inverse[k][j] /= pivot;
        }
        v[k] /= pivot;
        for (std::size_t i = 0; i < n; ++i)
            if (i != k) {
                double factor = a[i][k];
                for (std::size_t j = 0; j < n; ++j) {
                    a[i][j] -= factor * a[k][j];
                    inverse[i][j] -= factor * inverse[k][j];
                }
                v[i] -= factor * v[k];
            }
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(v[i]) || !std::isfinite(inverse[i][i])) return false;
        resistance[i] = inverse[i][i];
    }
    return true;
}
} // namespace

SurfaceReport solve_surface_flux(const SurfaceLayout &l, const SurfaceCircuit &c, FilmCorner corner) {
    const auto n = c.fixed_v.size();
    if (n < 2 || n > 64 || !(corner.rh_percent >= 0 && corner.rh_percent <= 100) ||
        !(corner.sheet_ohm.value_or(0) > 0) || !std::isfinite(*corner.sheet_ohm) || !(l.pitch_um > 0) ||
        !std::isfinite(l.pitch_um) || l.lands.empty())
        return {};
    Matrix dry(n, Axis(n));
    for (auto r : c.branches) {
        if (r.a >= n || r.b >= n || r.a == r.b || !(r.ohm > 0) || !std::isfinite(r.ohm)) return {};
        stamp(dry, r.a, r.b, 1 / r.ohm);
    }
    // Reject floating islands before elimination. Roundoff can otherwise
    // leave an apparently positive last pivot in a singular subcircuit.
    std::vector<bool> anchored(n);
    for (std::size_t i = 0; i < n; ++i) anchored[i] = c.fixed_v[i].has_value();
    for (std::size_t pass = 0; pass < n; ++pass)
        for (auto r : c.branches)
            if (anchored[r.a] || anchored[r.b]) anchored[r.a] = anchored[r.b] = true;
    if (std::find(anchored.begin(), anchored.end(), false) != anchored.end()) return {};
    Axis baseline, wet, th(n), loaded(n);
    if (!circuit(dry, c, baseline, th)) return {};
    auto coarse = sheet(l, n, 1), fine = sheet(l, n, 2);
    if (coarse.empty() || fine.empty()) return {};
    SurfaceReport result;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            double change = std::abs(coarse[i][j] - fine[i][j]);
            // Absolute noise floor for screened pairs and disconnected islands.
            if (change > 1e-7) {
                if (change > 0.02 * std::abs(fine[i][j])) return {};
                result.refinement_fraction = std::max(result.refinement_fraction, change / std::abs(fine[i][j]));
            }
            dry[i][j] += fine[i][j] / *corner.sheet_ohm;
        }
    if (!circuit(dry, c, wet, loaded)) return {};
    for (std::size_t i = 0; i < n; ++i) {
        double leakage = -std::inner_product(fine[i].begin(), fine[i].end(), wet.begin(), 0.) / *corner.sheet_ohm;
        if (!std::isfinite(leakage) || !std::isfinite(wet[i] - baseline[i])) return {};
        result.nodes.push_back({th[i], baseline[i], wet[i], wet[i] - baseline[i], leakage, th[i] >= 250000});
    }
    result.squares = std::move(fine);
    result.unassessed = false;
    return result;
}

namespace {
bool on_mask(const KiCadSExpr &pad, const std::string &face) {
    const auto *layers = pad.find("layers");
    if (!layers) return false;
    for (std::size_t i = 1; i < layers->size(); ++i) {
        const auto &name = layers->atom_at(i);
        if (name == face || name == "*.Mask" || name == "F&B.Mask") return true;
    }
    return false;
}

double margin(const KiCadSExpr &record, const char *key, double fallback) {
    const auto *field = record.find(key);
    return field ? field->number_at(1) * 1000 : fallback;
}

bool is_watch_crystal(const KiCadFootprint &part) {
    if (part.dnp || !(part.reference.starts_with('Y') || part.reference.starts_with('X') ||
                      part.library_id.starts_with("Crystal:"))) return false;
    std::string value;
    for (char c : part.value)
        if (c != ' ') value += c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
    if (value.ends_with("hz")) value.resize(value.size() - 2);
    return value == "32k" || value == "32.768k" || value == "32768" || value == "32000";
}

// A positive mask margin cannot add copper. A negative margin reduces the aperture.
std::vector<Shape> contact_shapes(KiCadPad pad, const KiCadSExpr &node, double offset) {
    auto shapes = detail::checked_pad_copper(pad, &node);
    if (offset >= 0 || shapes.empty()) return shapes;
    if (pad.pad_shape == "custom") return {};
    const double r = pad.roundrect_rratio.value_or(0) * std::min(pad.size_um.x, pad.size_um.y) + offset;
    pad.size_um = pad.size_um + Vec2{2 * offset, 2 * offset};
    if (pad.pad_shape != "roundrect" || r <= 0) return {pad.copper_shape_world()};
    shapes.clear();
    append_rounded_rect_shapes(pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg),
                               pad.size_um, r, pad.rotation_deg, shapes);
    return shapes;
}
} // namespace

SurfaceReport solve_surface_flux(const KiCadPcb &pcb, const SurfaceRegion &region,
                                 const SurfaceCircuit &c, FilmCorner corner) try {
    if ((region.layer != "F.Cu" && region.layer != "B.Cu") || region.nets.size() != c.fixed_v.size() ||
        !conduction_detail::valid(region.roi)) return {};
    std::map<std::string, std::size_t> nodes;
    for (const auto &net : region.nets)
        if (net.empty() || !nodes.emplace(net, nodes.size()).second) return {};

    auto board = detail::build_board_surface_model(pcb);
    if (!board.valid) return {};
    SurfaceLayout layout{intersection(region.roi, board.outer_bbox), region.pitch_um, {}, {}};
    layout.substrate = Shape::polygon(std::move(board.outer_poly));
    for (const auto &opening : board.openings)
        if (!intersection(opening.bbox, layout.roi).empty())
            layout.substrate->holes.push_back(detail::opening_to_shape(opening));

    const auto *setup = pcb.root.find("setup");
    const double base = setup ? margin(*setup, "pad_to_mask_clearance", 0) : 0;
    const std::string mask = region.layer == "F.Cu" ? "F.Mask" : "B.Mask";
    std::vector<bool> crystal(nodes.size());
    for (const auto &part : pcb.footprints) {
        if (part.top_level_index >= pcb.root.size()) return {};
        const auto &record = pcb.root.items[part.top_level_index];
        const auto pads = record.find_all("pad");
        if (pads.size() != part.pads.size()) return {};
        const double local = margin(record, "solder_mask_margin", base);
        // A crystal can share a net with a test point on the opposite face.
        if (is_watch_crystal(part)) {
            for (const auto &pin : part.pads) {
                const auto it = nodes.find(pin.net_name);
                if (it != nodes.end() && !c.fixed_v[it->second]) crystal[it->second] = true;
            }
        }
        for (std::size_t k = 0; k < pads.size(); ++k) {
            const auto &pad = part.pads[k];
            const auto &node = *pads[k];
            if (!pad.on_layer(region.layer) || pad.pad_type == "np_thru_hole") continue;
            if (auto hole = pad.hole_shape_world(); hole && !intersection(hole->bbox(), layout.roi).empty())
                layout.substrate->holes.push_back(*hole);
            if (!on_mask(node, mask)) continue;
            if (pad.pad_shape != "custom" && intersection(pad.copper_shape_world().bbox(), layout.roi).empty())
                continue;
            const auto offset = margin(node, "solder_mask_margin", local);
            if (!std::isfinite(offset)) return {};
            if (pad.pad_shape != "custom" && std::min(pad.size_um.x, pad.size_um.y) + 2 * offset <= 0) continue;
            auto shapes = contact_shapes(pad, node, offset);
            if (shapes.empty()) return {};
            Box bounds;
            for (const auto &shape : shapes) bounds.add(shape.bbox());
            const Box contact = intersection(bounds, layout.roi);
            if (contact.x0 >= contact.x1 || contact.y0 >= contact.y1) continue;
            const auto it = nodes.find(pad.net_name);
            if (it == nodes.end()) return {};
            layout.lands.push_back({it->second, contact, contact, std::move(shapes)});
        }
    }
    auto report = solve_surface_flux(layout, c, corner);
    for (std::size_t i = 0; i < report.nodes.size(); ++i) {
        report.nodes[i].watch_crystal = crystal[i];
        report.nodes[i].high_impedance |= crystal[i];
    }
    return report;
} catch (const ParseError &) {
    return {};
}
} // namespace kr
