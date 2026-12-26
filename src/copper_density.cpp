// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_density.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

#include "board_shapes.hpp"
#include "copper_rings.hpp"
#include "kr/zone_fill_check.hpp"
#include "strict_json.hpp"

namespace kr {

DensityProfile parse_density_profile(std::string_view text) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error)) throw std::invalid_argument(error);
    const auto& fields = root.obj_val;
    if (fields.size() < 2 || !fields.contains("schema_version") ||
        fields.at("schema_version").kind != Kind::Number || fields.at("schema_version").num_val != 1)
        throw std::invalid_argument("Specify schema_version 1 and at least one density limit.");
    DensityProfile p;
    for (const auto& [key, value] : fields) {
        const double n = value.num_val;
        if (key == "schema_version") continue;
        if (value.kind != Kind::Number || !std::isfinite(n) || n < 0 ||
            (key != "max_dielectric_delta_um" && n > 1))
            throw std::invalid_argument("Invalid density limit: " + key);
        if (key == "min_fraction") p.min_fraction = n;
        else if (key == "max_fraction") p.max_fraction = n;
        else if (key == "max_pair_delta") p.max_pair_delta = n;
        else if (key == "max_dielectric_delta_um") p.max_dielectric_delta_um = n;
        else throw std::invalid_argument("Unknown density limit: " + key);
    }
    if (p.min_fraction && p.max_fraction && *p.min_fraction > *p.max_fraction)
        throw std::invalid_argument("min_fraction exceeds max_fraction.");
    return p;
}

namespace {

// A horizontal line crosses each polygon an even number of times. All Edge.Cuts
// contours share one parity bit so nested contours remove material. Each copper
// shape has its own bit. A positive count measures their union, irrespective of net.
enum class Material { Board, Copper, Drill, Removed };

struct Boundary {
    double low, high;
    Vec2 a, b;
    double radius;
    std::size_t id;
};

struct Sweep {
    std::vector<Material> material{Material::Board};
    std::vector<Boundary> edges;
    std::vector<std::size_t> owner;
    std::map<std::size_t, double> excluded_um2;
    double removed_um2 = 0;
    bool valid = true;

    static bool valid_point(Vec2 p) {
        return std::abs(p.x) < 1e10 && std::abs(p.y) < 1e10;
    }

    void polygon(const std::vector<Vec2>& pts, std::size_t id) {
        if (pts.size() < 3 || !std::all_of(pts.begin(), pts.end(), valid_point)) {
            valid = false;
            return;
        }
        Vec2 a = pts.back();
        for (auto b : pts) {
            if (a.y != b.y) edges.push_back({std::min(a.y, b.y), std::max(a.y, b.y), a, b, 0, id});
            a = b;
        }
    }

    void solid_polygon(const std::vector<Vec2>& pts, Material m) {
        polygon(pts, material.size());
        material.push_back(m);
    }

    void circle(Vec2 c, double r, Material m) {
        if (!valid_point(c) || !(r > 0 && r < 1e10)) {
            valid = false;
            return;
        }
        edges.push_back({c.y - r, c.y + r, c, c, r, material.size()});
        material.push_back(m);
    }

    void add(const Shape& s, Material m = Material::Copper) {
        if (!s.holes.empty()) {
            valid = false;
            return;
        }
        if (s.kind == Shape::Kind::Polygon) {
            solid_polygon(s.pts, m);
            return;
        }
        circle(s.a, s.r, m);
        const Vec2 d = s.b - s.a;
        if (s.kind == Shape::Kind::Capsule && norm(d) > 0) {
            circle(s.b, s.r, m);
            const Vec2 n = Vec2{-d.y, d.x} * (s.r / norm(d));
            solid_polygon({s.a + n, s.b + n, s.b - n, s.a - n}, m);
        }
    }

    void exclude(std::size_t ring, const Shape& shape) {
        owner.resize(material.size());
        add(shape, Material::Removed);
        owner.resize(material.size(), ring);
        excluded_um2.try_emplace(ring, 0);
    }

    // Split at each vertex, circle extremum and cell row. A strip is at most
    // 5 um high. Integrate its midline width, split exactly at column edges.
    void integrate(const CopperDensity& grid, Material target, std::vector<double>& areas_um2) {
        if (target == Material::Copper && material.size() == 1) return;
        using Hit = std::pair<double, std::size_t>;
        std::sort(edges.begin(), edges.end(), [](auto& a, auto& b) { return a.low < b.low; });
        std::vector<const Boundary*> active;
        std::vector<Hit> hits;
        std::vector<bool> inside(material.size());
        std::map<std::size_t, int> removed;
        std::size_t cursor = 0;
        const double pitch = grid.pitch_um;
        for (int row = 0; row < grid.rows; ++row) {
            const double end = grid.y_um + (row + 1) * pitch;
            for (double y = grid.y_um + row * pitch; y < end;) {
                while (cursor < edges.size() && edges[cursor].low <= y) active.push_back(&edges[cursor++]);
                std::erase_if(active, [y](auto e) { return e->high <= y; });
                double next = active.empty() ? end : std::min(y + grid.strip_um, end);
                if (cursor < edges.size()) next = std::min(next, edges[cursor].low);
                for (auto e : active) next = std::min(next, e->high);
                const double mid = (y + next) / 2;
                hits.clear();
                for (auto e : active) {
                    const double dy = mid - e->a.y;
                    if (e->radius > 0) {
                        const double dx = std::sqrt(std::max(0.0, e->radius * e->radius - dy * dy));
                        hits.emplace_back(e->a.x - dx, e->id);
                        hits.emplace_back(e->a.x + dx, e->id);
                    } else {
                        const Vec2 d = e->b - e->a;
                        hits.emplace_back(e->a.x + d.x * (dy / d.y), e->id);
                    }
                }
                std::sort(hits.begin(), hits.end());
                int copper = 0, drills = 0;
                double left = grid.x_um;
                for (const auto& [right, id] : hits) {
                    // Count the difference once for the layer and once for each
                    // affected ring. A slot or a track can reduce this area.
                    if (inside[0] && !drills && !copper && !removed.empty() && right > left) {
                        const double area = (right - left) * (next - y);
                        removed_um2 += area;
                        for (const auto& entry : removed) excluded_um2.at(entry.first) += area;
                    }
                    if (inside[0] && right > left && (target == Material::Board || (copper && !drills))) {
                        int col = std::max(0, static_cast<int>((left - grid.x_um) / pitch));
                        for (; col < grid.columns && left < right; ++col) {
                            const double x = std::min(right, grid.x_um + (col + 1) * pitch);
                            areas_um2[row * grid.columns + col] += (x - left) * (next - y);
                            left = x;
                        }
                    }
                    inside[id] = !inside[id];
                    if (material[id] == Material::Copper) copper += inside[id] ? 1 : -1;
                    if (material[id] == Material::Drill) drills += inside[id] ? 1 : -1;
                    if (material[id] == Material::Removed) {
                        const auto ring = owner[id];
                        if (inside[id]) ++removed[ring];
                        else if (--removed.at(ring) == 0) removed.erase(ring);
                    }
                    left = right;
                }
                y = next;
            }
        }
    }
};

// The native copper model has no shapes for text and drawings on copper.
bool unmodelled_copper(const KiCadSExpr& root) {
    for (const auto& node : root.items) {
        const auto& kind = node.head();
        if (kind == "footprint" || kind == "module") {
            if (unmodelled_copper(node)) return true;
            continue;
        }
        if (kind == "zone" && root.head() != "kicad_pcb" && !node.find("keepout")) return true;
        if (!kind.starts_with("gr_") && !kind.starts_with("fp_") && kind != "property" &&
            kind != "dimension" && kind != "barcode") continue;
        const auto* layer = node.find("layer");
        if (layer && layer->size() > 1 && layer->items[1].atom.ends_with(".Cu")) return true;
    }
    return false;
}

std::string contact_issue(const KiCadPcb& pcb, const std::string& name, bool stale,
                          const ZoneFillCheckReport& check) {
    for (const auto& entry : check.stale_fills)
        if (entry.layer == name) return "stale_fill";
    bool missing = false, unsupported = false;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        if (z.layers.empty()) unsupported = true;
        if (!z.on_layer(name)) continue;
        if (stale) return "stale_fill";
        if (z.top_level_index && z.top_level_index < pcb.root.size()) {
            const auto& node = pcb.root.items[z.top_level_index];
            const auto* fill = node.find("fill");
            if (fill && fill->size() > 1 && fill->items[1].atom == "no") return "stale_fill";
            const auto* thick = node.find("filled_areas_thickness");
            if (thick && thick->size() > 1 && thick->items[1].atom == "yes") unsupported = true;
            if (z.layers.size() > 1)
                for (const auto* poly : node.find_all("filled_polygon"))
                    if (!poly->find("layer")) unsupported = true;
        }
        missing |= std::none_of(z.filled_polygons.begin(), z.filled_polygons.end(), [&](const auto& fill) {
            return fill.layer == name && fill.pts_um.size() >= 3;
        });
    }
    if (unsupported) return "unsupported_fill";
    return missing ? "missing_fill" : "";
}

bool incomplete_track(const KiCadPcb& pcb, const std::vector<std::string>& names) {
    for (const auto& s : pcb.segments) {
        if (s.width_um <= 0 || std::find(names.begin(), names.end(), s.layer) == names.end()) return true;
        if (!s.top_level_index || s.top_level_index >= pcb.root.size()) continue;
        const auto& node = pcb.root.items[s.top_level_index];
        for (auto key : {"start", "end"}) {
            const auto* point = node.find(key);
            if (!point || point->size() < 3) return true;
        }
    }
    return std::any_of(pcb.arcs.begin(), pcb.arcs.end(), [&](const auto& arc) {
        return std::find(names.begin(), names.end(), arc.layer) == names.end();
    });
}

std::string collect(const KiCadPcb& pcb, const std::string& name, const detail::LayerRings& rings,
                    const std::map<const KiCadPad*, detail::ExactPadGeom>& pads, Sweep& sweep) {
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || !z.on_layer(name)) continue;
        for (const auto& fill : z.filled_polygons)
            if (fill.layer == name) sweep.solid_polygon(fill.pts_um, Material::Copper);
    }
    auto track = [&](const KiCadSegment& s) {
        sweep.add(Shape::capsule(s.start_um, s.end_um, s.width_um / 2));
    };
    for (const auto& s : pcb.segments)
        if (s.layer == name) track(s);
    for (const auto& arc : pcb.arcs)
        if (arc.layer == name)
            for (const auto& s : arc.chords()) track(s);
    for (const auto& hole : rings.drills) sweep.add(hole, Material::Drill);
    for (const auto& shape : rings.kept) sweep.add(shape);
    for (const auto& [ring, shape] : rings.removed) sweep.exclude(ring, shape);
    for (const auto& fp : pcb.footprints) {
        const auto nodes = fp.top_level_index && fp.top_level_index < pcb.root.size()
            ? pcb.root.items[fp.top_level_index].find_all("pad") : std::vector<const KiCadSExpr*>{};
        for (std::size_t i = 0; i < fp.pads.size(); ++i) {
            const auto& p = fp.pads[i];
            const auto* node = i < nodes.size() ? nodes[i] : nullptr;
            if (p.pad_type == "thru_hole") continue;
            if (const auto hole = p.hole_shape_world()) sweep.add(*hole, Material::Drill);
            if (p.pad_type == "np_thru_hole" || !p.on_layer(name)) continue;
            const auto& geom = pads.at(&p);
            const auto* remove = node ? node->find("remove_unused_layers") : nullptr;
            if (geom.unverified || p.pad_shape == "custom" || p.size_um.x <= 0 || p.size_um.y <= 0 ||
                (node && (node->find("padstack") || node->find("chamfer"))) ||
                (remove && (remove->size() < 2 || remove->items[1].atom == "yes")))
                return "Cannot measure the pad geometry.";
            for (const auto& s : geom.shapes) sweep.add(s);
        }
    }
    return {};
}

// Compare at the precision given in the report. Do not flag equality.
double rounded(double x) { return std::round(x * 1e9) / 1e9; }

bool over(double x, std::optional<double> limit) { return limit && x > *limit; }

void compare_dielectrics(const KiCadStackup& stack, const std::vector<std::string>& names, CopperDensity& r) {
    if (!stack.has_stackup || stack.copper_layers.size() != names.size() ||
        !std::equal(names.begin(), names.end(), stack.copper_layers.begin(),
                    [](const auto& name, const auto& layer) { return name == layer.canonical_name; })) {
        r.stackup_issue = "The stackup is missing or does not match the copper layers.";
        return;
    }
    std::vector<double> gaps;
    for (std::size_t i = 1; i < names.size(); ++i) {
        const auto plies = stack.dielectrics_between(names[i - 1], names[i]);
        double total = 0;
        for (auto ply : plies) {
            if (!(ply->thickness_um.value_or(0) > 0)) {
                total = 0;
                break;
            }
            total += *ply->thickness_um;
        }
        if (!std::isfinite(total) || total <= 0) {
            r.stackup_issue = "A dielectric thickness is missing or invalid.";
            return;
        }
        gaps.push_back(total);
    }
    auto label = [&](std::size_t i) { return names[i] + " / " + names[i + 1]; };
    for (std::size_t i = 0; i < gaps.size() / 2; ++i) {
        const auto j = gaps.size() - 1 - i;
        const double delta = rounded(std::abs(gaps[i] - gaps[j]));
        r.dielectrics.push_back({label(i), label(j), gaps[i], gaps[j], delta,
                                 over(delta, r.profile.max_dielectric_delta_um)});
    }
}

}  // namespace

CopperDensity audit_copper_density(const KiCadPcb& pcb, const DensityProfile& profile, bool fills_stale,
                                   const ZoneFillCheckReport* checked) {
    CopperDensity r;
    r.profile = profile;
    const auto names = pcb.copper_layer_names();
    compare_dielectrics(pcb.stackup, names, r);
    auto unavailable = [&](std::string reason) {
        r.issue = std::move(reason);
        r.layers.clear();
        r.board_mm2.clear();
        r.columns = r.rows = 0;
        return r;
    };
    const auto fill_check = checked ? ZoneFillCheckReport{} : check_zone_fills(pcb);
    const bool unsupported = unmodelled_copper(pcb.root) || incomplete_track(pcb, names);
    std::map<std::string, detail::LayerRings> rings;
    for (const auto& name : names) {
        const auto problem = unsupported ? "unsupported_copper" :
            contact_issue(pcb, name, fills_stale, checked ? *checked : fill_check);
        auto& layer = rings[name];
        layer = detail::density_rings(pcb, names, name, problem, r.rings);
        if (!r.issue.empty()) continue;
        if (unsupported) r.issue = "Cannot measure copper graphics, footprint zones or incomplete tracks.";
        else if (!problem.empty()) r.issue = "Refill the copper zones in KiCad and save the board. Check " + name + ".";
        else r.issue = layer.issue;
    }
    if (!r.issue.empty()) return r;
    const auto contours = detail::density_contours(pcb);
    if (names.empty() || contours.empty()) return unavailable("Supply copper layers and closed board edges.");
    Box box;
    for (const auto& pts : contours)
        for (auto point : pts) box.add(point);
    const double nx = std::ceil((box.x1 - box.x0) / r.pitch_um);
    const double ny = std::ceil((box.y1 - box.y0) / r.pitch_um);
    if (!(nx >= 1 && ny >= 1 && nx * ny * names.size() <= 250000 &&
          std::abs(box.x0) < 1e10 && std::abs(box.y0) < 1e10))
        return unavailable("The board dimensions are invalid or the grid exceeds 250000 layer cells.");
    r.x_um = box.x0;
    r.y_um = box.y0;
    r.columns = static_cast<int>(nx);
    r.rows = static_cast<int>(ny);
    // Keep the denominator independent of the copper and of layer order.
    Sweep outline;
    for (const auto& pts : contours) outline.polygon(pts, 0);
    if (!outline.valid) return unavailable("Cannot measure the board outline.");
    std::vector<double> board_um2(r.rows * r.columns);
    outline.integrate(r, Material::Board, board_um2);
    const double area = std::accumulate(board_um2.begin(), board_um2.end(), 0.0);
    if (!(area > 0)) return unavailable("The board has no measurable area.");
    const auto pads = detail::exact_pad_geometry(pcb);
    for (const auto& name : names) {
        Sweep sweep = outline;
        const auto issue = collect(pcb, name, rings.at(name), pads, sweep);
        if (!issue.empty()) return unavailable(issue);
        DensityLayer layer;
        layer.name = name;
        if (!sweep.valid) return unavailable("Cannot measure the copper geometry.");
        std::vector<double> copper_um2(board_um2.size());
        layer.cells.resize(board_um2.size());
        sweep.integrate(r, Material::Copper, copper_um2);
        double total = 0;
        for (std::size_t i = 0; i < layer.cells.size(); ++i) {
            auto& cell = layer.cells[i];
            if (board_um2[i] <= 0) continue;
            total += copper_um2[i];
            cell.fraction = rounded(std::clamp(copper_um2[i] / board_um2[i], 0.0, 1.0));
            cell.outside = (profile.min_fraction && cell.fraction < *profile.min_fraction) ||
                            over(cell.fraction, profile.max_fraction);
        }
        layer.fraction = rounded(std::clamp(total / area, 0.0, 1.0));
        layer.all_rings_fraction = rounded(std::clamp((total + sweep.removed_um2) / area, 0.0, 1.0));
        for (const auto& [ring, lost] : sweep.excluded_um2) r.rings.at(ring).excluded_mm2 = rounded(lost / 1e6);
        r.layers.push_back(std::move(layer));
    }
    for (auto cell_area : board_um2) r.board_mm2.push_back(cell_area / 1e6);
    for (std::size_t i = 0; i < r.layers.size() / 2; ++i) {
        auto& a = r.layers[i];
        auto& b = r.layers[r.layers.size() - 1 - i];
        const double delta = rounded(std::abs(a.fraction - b.fraction));
        r.pairs.push_back({a.name, b.name, a.fraction, b.fraction, delta, over(delta, profile.max_pair_delta)});
        for (std::size_t k = 0; k < a.cells.size(); ++k) {
            const double local = rounded(std::abs(a.cells[k].fraction - b.cells[k].fraction));
            a.cells[k].pair_outside = b.cells[k].pair_outside = over(local, profile.max_pair_delta);
        }
    }
    return r;
}

}  // namespace kr
