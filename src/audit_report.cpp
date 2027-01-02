// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/audit_report.hpp"
#include "kr/layout_checks.hpp"
#include "kr/nozzle_pickup_audit.hpp"
#include "kr/version.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "board_shapes.hpp"
#include "rule_json.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/geometry.hpp"
#include "kr/thermal_dc.hpp"

namespace kr {

namespace {

// Exact physical copper contact (zero air gap; floating-point epsilon only,
// matching src/board_audit.cpp:4146-4147).
constexpr double kConnectTolUm = 1e-6;
constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// Deterministic locale-independent JSON and HTML escaping / formatting
// ---------------------------------------------------------------------------

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double v, int prec) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    return o.str();
}

std::string json_opt_num(const std::optional<double>& v, double scale, int prec) {
    if (!v.has_value()) return "null";
    return json_num(*v * scale, prec);
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::string html_num(double v, int prec) {
    if (!std::isfinite(v)) return "N/A";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(prec) << v;
    return o.str();
}

std::string html_opt_num(const std::optional<double>& v, double scale, int prec, std::string_view suffix = {}) {
    if (!v.has_value() || !std::isfinite(*v * scale)) return "-";
    return html_num(*v * scale, prec) + std::string(suffix);
}

bool boxes_overlap(const Box& a, const Box& b, double tol) {
    return !(a.x1 + tol < b.x0 || b.x1 + tol < a.x0 ||
             a.y1 + tol < b.y0 || b.y1 + tol < a.y0);
}

// KiCad Y-down rotation: positive angle is CCW on screen (+X -> -Y).
Vec2 kicad_rotate_um(Vec2 p, double deg) {
    if (std::abs(deg) <= 1e-9) return p;
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

// ---------------------------------------------------------------------------
// Exact pad copper geometry (circle, oval, rect, roundrect, trapezoid, custom)
// ---------------------------------------------------------------------------

using detail::ExactPadGeom;

double read_prim_stroke_width_um(const KiCadSExpr& node) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* w = st->find("width"); w && w->size() >= 2) {
            return std::max(0.0, w->number_at(1) * 1000.0);
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) {
        return std::max(0.0, w->number_at(1) * 1000.0);
    }
    return 0.0;
}

bool prim_is_filled(const KiCadSExpr& node) {
    if (const auto* fl = node.find("fill"); fl && fl->size() >= 2 && !fl->items[1].is_list) {
        const std::string& v = fl->items[1].atom;
        return v != "no" && v != "none";
    }
    return true;
}

void build_exact_pad_shapes(const KiCadPad& pad,
                            const KiCadSExpr* pad_node,
                            std::vector<Shape>& out_shapes,
                            bool& out_unverified) {
    out_shapes.clear();
    out_unverified = false;
    const Vec2 center = pad.position_um + kicad_rotate_um(pad.drill_offset_um, pad.rotation_deg);

    if (pad.pad_shape == "circle" || pad.pad_shape == "oval" || pad.pad_shape == "rect") {
        out_shapes.push_back(pad.copper_shape_world());
        return;
    }

    if (pad.pad_shape == "roundrect") {
        double rratio = 0.25;
        if (pad_node) {
            if (const auto* rr = pad_node->find("roundrect_rratio"); rr && rr->size() >= 2) {
                const double parsed = rr->number_at(1);
                if (std::isfinite(parsed)) rratio = std::clamp(parsed, 0.0, 0.5);
            }
        }
        const double r = rratio * std::min(pad.size_um.x, pad.size_um.y);
        if (r <= 1e-6) {
            out_shapes.push_back(pad.copper_shape_world());
            return;
        }
        append_rounded_rect_shapes(center, pad.size_um, r, pad.rotation_deg, out_shapes);
        return;
    }

    if (pad.pad_shape == "trapezoid") {
        out_shapes.push_back(detail::trapezoid_pad_shape(pad, pad_node));
        return;
    }

    if (pad.pad_shape == "custom") {
        // Include anchor copper shape + exact custom primitives from AST.
        if (pad.size_um.x > 0.0 && pad.size_um.y > 0.0) {
            out_shapes.push_back(pad.copper_shape_world());
        }
        const KiCadSExpr* prims = pad_node ? pad_node->find("primitives") : nullptr;
        if (!prims) {
            out_unverified = true;
            if (out_shapes.empty()) out_shapes.push_back(pad.copper_shape_world());
            return;
        }
        auto xform = [&](Vec2 p_local) -> Vec2 {
            return pad.position_um + kicad_rotate_um(p_local, pad.rotation_deg);
        };
        auto append_edges = [&](const std::vector<Vec2>& pts, bool closed, double r) {
            if (pts.size() < 2) return;
            const std::size_t n = closed ? pts.size() : pts.size() - 1;
            for (std::size_t i = 0; i < n; ++i) {
                out_shapes.push_back(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], r));
            }
        };
        for (std::size_t i = 1; i < prims->size(); ++i) {
            const auto& item = prims->items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            const double sr = 0.5 * read_prim_stroke_width_um(item);
            if (h == "gr_poly") {
                const auto* pts_node = item.find("pts");
                if (!pts_node) continue;
                std::vector<Vec2> pts;
                for (std::size_t k = 1; k < pts_node->size(); ++k) {
                    const auto& pt = pts_node->items[k];
                    if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                        pts.push_back(xform({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0}));
                    }
                }
                if (pts.size() >= 3) {
                    if (prim_is_filled(item)) out_shapes.push_back(Shape::polygon(pts));
                    if (sr > 0.0 || !prim_is_filled(item)) append_edges(pts, true, sr);
                }
            } else if (h == "gr_rect") {
                const auto* st = item.find("start");
                const auto* en = item.find("end");
                if (st && en && st->size() >= 3 && en->size() >= 3) {
                    const double x0 = st->number_at(1) * 1000.0;
                    const double y0 = st->number_at(2) * 1000.0;
                    const double x1 = en->number_at(1) * 1000.0;
                    const double y1 = en->number_at(2) * 1000.0;
                    std::vector<Vec2> corners = {xform({x0, y0}), xform({x1, y0}), xform({x1, y1}), xform({x0, y1})};
                    if (prim_is_filled(item)) out_shapes.push_back(Shape::polygon(corners));
                    if (sr > 0.0 || !prim_is_filled(item)) append_edges(corners, true, sr);
                }
            } else if (h == "gr_line") {
                const auto* st = item.find("start");
                const auto* en = item.find("end");
                if (st && en && st->size() >= 3 && en->size() >= 3) {
                    out_shapes.push_back(Shape::capsule(
                        xform({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0}),
                        xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}), sr));
                }
            } else if (h == "gr_circle") {
                const auto* ct = item.find("center");
                const auto* en = item.find("end");
                if (ct && en && ct->size() >= 3 && en->size() >= 3) {
                    const Vec2 c = xform({ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0});
                    const Vec2 e = xform({en->number_at(1) * 1000.0, en->number_at(2) * 1000.0});
                    const double r = norm(e - c);
                    if (r > 1e-6) out_shapes.push_back(Shape::circle(c, r + sr));
                }
            } else {
                out_unverified = true;
            }
        }
        if (out_shapes.empty()) out_shapes.push_back(pad.copper_shape_world());
        return;
    }

    // Unknown pad shape: fall back to bounding shape and flag unverified.
    out_unverified = true;
    out_shapes.push_back(pad.copper_shape_world());
}

std::map<const KiCadPad*, ExactPadGeom> build_exact_pad_geom_map(const KiCadPcb& pcb,
                                                                 bool* out_any_unverified = nullptr) {
    std::map<const KiCadPad*, ExactPadGeom> geom_map;
    bool any_unverified = false;
    for (const auto& fp : pcb.footprints) {
        std::vector<const KiCadSExpr*> pad_nodes;
        if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
            pad_nodes = pcb.root.items[fp.top_level_index].find_all("pad");
        }
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const KiCadPad& pad = fp.pads[pi];
            const KiCadSExpr* pn = (pi < pad_nodes.size()) ? pad_nodes[pi] : nullptr;
            ExactPadGeom eg;
            eg.pad = &pad;
            build_exact_pad_shapes(pad, pn, eg.shapes, eg.unverified);
            if (eg.unverified) any_unverified = true;
            for (const auto& sh : eg.shapes) eg.bbox.add(sh.bbox());
            geom_map.emplace(&pad, std::move(eg));
        }
    }
    if (out_any_unverified) *out_any_unverified = any_unverified;
    return geom_map;
}

double dist_point_pad_shapes(Vec2 p, const ExactPadGeom& eg) {
    double best = 1e300;
    for (const auto& sh : eg.shapes) best = std::min(best, dist_point_shape(p, sh));
    return best;
}

double dist_segment_pad_shapes(Vec2 a, Vec2 b, const ExactPadGeom& eg) {
    double best = 1e300;
    for (const auto& sh : eg.shapes) best = std::min(best, dist_segment_shape(a, b, sh));
    return best;
}

double dist_shape_pad_shapes(const Shape& s, const ExactPadGeom& eg) {
    double best = 1e300;
    for (const auto& sh : eg.shapes) best = std::min(best, dist_shape_shape(s, sh));
    return best;
}

double dist_pad_pad_shapes(const ExactPadGeom& a, const ExactPadGeom& b) {
    double best = 1e300;
    for (const auto& sa : a.shapes) {
        for (const auto& sb : b.shapes) {
            best = std::min(best, dist_shape_shape(sa, sb));
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Candidate-specific DRU, rule-area, teardrop, & native copper clearance checks
// ---------------------------------------------------------------------------

bool zone_is_teardrop(const KiCadPcb& pcb, const KiCadZone& z) {
    if (z.name == "$teardrop_padvia$") return true;
    if (z.top_level_index > 0 && z.top_level_index < pcb.root.size()) {
        const auto& znode = pcb.root.items[z.top_level_index];
        if (const auto* attr = znode.find("attr"); attr && attr->find("teardrop")) return true;
    }
    return false;
}

// Teardrop copper fillets (`(attr (teardrop ...))`) are pad/via junction reinforcements,
// never reference planes. Filter them from `.zones` when running SI reference-plane
// continuity checks so a tiny GND/power teardrop on F.Cu/B.Cu does not impersonate a
// split reference plane under inner-layer signals.
KiCadPcb pcb_without_teardrop_zones(const KiCadPcb& pcb) {
    KiCadPcb filtered = pcb;
    filtered.zones.clear();
    filtered.zones.reserve(pcb.zones.size());
    for (const auto& z : pcb.zones) {
        if (!zone_is_teardrop(pcb, z)) filtered.zones.push_back(z);
    }
    return filtered;
}

bool pcb_has_teardrop_zones(const KiCadPcb& pcb) {
    for (const auto& z : pcb.zones) {
        if (zone_is_teardrop(pcb, z)) return true;
    }
    return false;
}

std::vector<std::string> expand_zone_layers(const KiCadPcb& pcb, const std::vector<std::string>& declared) {
    const auto board_cu = pcb.copper_layer_names();
    std::vector<std::string> out;
    auto push_u = [&](const std::string& l) {
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    for (const auto& tok : declared) {
        if (tok == "*.Cu") {
            for (const auto& l : board_cu) push_u(l);
        } else if (tok == "F&B.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_outer_copper_layer(l)) push_u(l);
            }
        } else if (tok == "*.Inner.Cu") {
            for (const auto& l : board_cu) {
                if (pcb.is_inner_copper_layer(l)) push_u(l);
            }
        } else {
            push_u(tok);
        }
    }
    return out;
}

std::string stable_entity_key(const std::string& uuid, std::size_t idx) {
    return uuid.empty() ? ("idx#" + std::to_string(idx)) : uuid;
}

// Split the edges at crossings and at the ends of collinear runs. The interiors
// on either side of an open piece are constant. Test both sides to handle reversed
// rings, coincident fills, and the doubled bridges that KiCad uses for cutouts.
// The caller tries both polygons so containment works in either direction.
bool zone_overlap_point(const Shape& a, const Shape& b, Vec2& point) {
    const auto inside = [](Vec2 p, const Shape& shape) {
        return point_in_polygon(p, shape.pts) &&
               std::none_of(shape.holes.begin(), shape.holes.end(),
                            [&](const Shape& h) { return point_in_polygon(p, h.pts); });
    };
    const Box box = b.bbox();
    const auto test_ring = [&](const Shape& ring) {
        for (std::size_t i = 0; i < ring.pts.size(); ++i) {
            const Vec2 u = ring.pts[i], v = ring.pts[(i + 1) % ring.pts.size()];
            Box edge;
            edge.add(u);
            edge.add(v);
            if (!boxes_overlap(edge, box, kZeroGap)) continue;
            const Vec2 d = v - u;
            const double length = norm(d);
            if (length <= kZeroGap) continue;
            std::vector<double> cuts{0, 1};
            for (const Shape* shape : {&a, &b}) {
                if (shape != &ring) detail::split_round_boundary(u, v, *shape, cuts);
                for (const auto& h : shape->holes)
                    if (&h != &ring) detail::split_round_boundary(u, v, h, cuts);
            }
            std::sort(cuts.begin(), cuts.end());
            const Vec2 step = Vec2{-d.y, d.x} * (2 * kZeroGap / length);
            for (std::size_t k = 1; k < cuts.size(); ++k) {
                if ((cuts[k] - cuts[k - 1]) * length <= kZeroGap) continue;
                const Vec2 mid = u + d * (0.5 * (cuts[k] + cuts[k - 1]));
                for (Vec2 p : {mid + step, mid - step}) {
                    if (inside(p, a) && inside(p, b)) {
                        point = p;
                        return true;
                    }
                }
            }
        }
        return false;
    };
    return test_ring(a) || std::any_of(a.holes.begin(), a.holes.end(), test_ring);
}

void evaluate_candidate_dru_and_copper_violations(
    const KiCadPcb& pcb,
    const KiCadDesignRules* rules,
    const UnifiedAuditOptions& opt,
    const std::vector<KiCadSegment>& arc_segs,
    const std::map<const KiCadPad*, ExactPadGeom>& pad_geoms,
    BoardGrade& grade) {
    const KiCadDesignRules empty_rules;
    const KiCadDesignRules& eff_rules = rules ? *rules : empty_rules;
    DruEngineConfig cfg;
    cfg.raw_dru_text = opt.raw_dru_text;
    const DruRuleEngine eng = DruRuleEngine::compile(pcb, eff_rules, cfg);

    std::set<std::string> viol_set;
    auto add_viol = [&](std::string id) { viol_set.insert(std::move(id)); };

    if (!eng.ok()) {
        // Only custom-rule diagnostics move out of the board checks. Keep failures
        // such as an invalid rule area or too many copper layers fail-closed.
        for (const auto& error : eng.errors()) {
            if (error.starts_with("rule '")) grade.dru_reader_errors.push_back(error);
            else add_viol("dru:compile_error:" + error);
        }
    }

    // Pre-collect rule areas (keepouts and named rule areas) for full polygon containment checks.
    struct RuleAreaCache {
        std::vector<std::string> layers;
        const std::vector<Vec2>* outline = nullptr;
        Box bbox;
        Vec2 centroid;
    };
    std::vector<RuleAreaCache> rule_areas;
    for (const auto& rz : pcb.zones) {
        if ((!rz.is_keepout && rz.name.empty()) || rz.outline_um.size() < 3) continue;
        RuleAreaCache rac;
        rac.layers = expand_zone_layers(pcb, rz.layers);
        rac.outline = &rz.outline_um;
        Vec2 c{0.0, 0.0};
        for (const auto& p : rz.outline_um) {
            rac.bbox.add(p);
            c = c + p;
        }
        rac.centroid = c * (1.0 / static_cast<double>(rz.outline_um.size()));
        rule_areas.push_back(std::move(rac));
    }

    // Footprint rule areas also use board coordinates.
    std::vector<Shape> pour_keepouts;
    for (const auto& z : pcb.zones)
        if (z.is_keepout) pour_keepouts.push_back(z.area());
    for (const auto& item : pcb.root.items) {
        if (!item.is_list || (item.head() != "footprint" && item.head() != "module")) continue;
        for (const auto* z : item.find_all("zone")) {
            if (!z->find("keepout")) continue;
            const auto rings = read_zone_rings(*z);
            pour_keepouts.push_back(Shape::polygon(rings.outline_um, rings.cutouts_um));
        }
    }

    // Pre-extract non-keepout zone polygons (both pre-existing zones and newly generated teardrops)
    // so Zone-to-Zone checks (including same-pass teardrop-to-teardrop!) run cleanly.
    struct ZonePolyInfo {
        std::size_t zone_idx = 0;
        std::string zkey;
        std::string net_name;
        int net_idx = -1;
        std::string layer;
        int layer_idx = -1;
        bool is_teardrop = false;
        const std::vector<Vec2>* pts = nullptr;
        Shape shape;
        Box bbox;
        Vec2 centroid;
    };
    std::vector<ZonePolyInfo> zone_polys;
    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const KiCadZone& z = pcb.zones[zi];
        if (z.is_keepout) continue;
        const std::string zkey = stable_entity_key(z.uuid, zi);
        const int ni = eng.net_index(z.net_name);
        const bool is_td = zone_is_teardrop(pcb, z);
        auto push_poly = [&](const std::string& layer, const std::vector<Vec2>& pts,
                             const std::vector<std::vector<Vec2>>& cutouts = {}) {
            if (pts.size() < 3) return;
            ZonePolyInfo info;
            info.zone_idx = zi;
            info.zkey = zkey;
            info.net_name = z.net_name;
            info.net_idx = ni;
            info.layer = layer;
            info.layer_idx = eng.layer_index(layer);
            info.is_teardrop = is_td;
            info.pts = &pts;
            info.shape = Shape::polygon(pts, cutouts);
            info.bbox = info.shape.bbox();
            Vec2 c{0.0, 0.0};
            for (const auto& p : pts) c = c + p;
            info.centroid = c * (1.0 / static_cast<double>(pts.size()));
            zone_polys.push_back(std::move(info));
        };
        if (!z.filled_polygons.empty()) {
            for (const auto& fp : z.filled_polygons) push_poly(fp.layer, fp.pts_um);
        } else if (z.outline_um.size() >= 3) {
            for (const auto& l : expand_zone_layers(pcb, z.layers)) push_poly(l, z.outline_um, z.cutouts_um);
        }
    }

    // 1. Check non-keepout zones against DRU disallow rules (full polygon: centroid, edges, AND
    //    contained rule areas!), keepouts, and (for teardrops) foreign pads, tracks/arcs, vias, & zones.
    for (std::size_t zp_i = 0; zp_i < zone_polys.size(); ++zp_i) {
        const auto& zp = zone_polys[zp_i];
        const auto& pts = *zp.pts;

        // A zero-width segment query includes contact. Ask the engine about an
        // interior point instead, preserving its layer, item and net filters.
        for (const auto& ko : pour_keepouts) {
            const auto box = ko.bbox();
            if (box.x1 <= zp.bbox.x0 || zp.bbox.x1 <= box.x0 ||
                box.y1 <= zp.bbox.y0 || zp.bbox.y1 <= box.y0) continue;
            Vec2 p;
            if (!zone_overlap_point(ko, zp.shape, p) && !zone_overlap_point(zp.shape, ko, p)) continue;
            std::string blocking;
            if (eng.is_segment_blocked_by_keepout(p, p, 0.0, 0.0, zp.layer_idx,
                                                  KeepoutQueryKind::CopperPour, zp.net_idx, &blocking)) {
                add_viol("dru:keepout:zone:" + blocking + ":" + zp.net_name + ":" + zp.layer + ":" + zp.zkey);
            }
        }

        auto check_zone_point = [&](Vec2 pt) {
            if (const DisallowCheck dc = eng.query_disallow(DruItemType::Zone, zp.net_idx, zp.layer_idx, pt);
                dc.disallowed) {
                add_viol("dru:disallow:zone:" + dc.rule_name + ":" + zp.net_name + ":" + zp.layer + ":" + zp.zkey);
            }
        };

        if (zp.shape.holes.empty() || point_in_shape(zp.centroid, zp.shape)) check_zone_point(zp.centroid);
        for (std::size_t k = 0; k < pts.size(); ++k) {
            const Vec2 a = pts[k];
            const Vec2 b = pts[(k + 1) % pts.size()];
            if (const DisallowCheck dc = eng.query_disallow(DruItemType::Zone, zp.net_idx, zp.layer_idx,
                                                            a, std::make_pair(a, b));
                dc.disallowed) {
                add_viol("dru:disallow:zone:" + dc.rule_name + ":" + zp.net_name + ":" + zp.layer + ":" + zp.zkey);
            }
        }
        // Full containment check: catch rule areas lying wholly inside the zone polygon away from its centroid.
        for (const auto& rac : rule_areas) {
            if (!boxes_overlap(zp.bbox, rac.bbox, kConnectTolUm)) continue;
            if (!rac.layers.empty() &&
                std::find(rac.layers.begin(), rac.layers.end(), zp.layer) == rac.layers.end()) {
                continue;
            }
            if (point_in_shape(rac.centroid, zp.shape)) {
                check_zone_point(rac.centroid);
            }
            for (const Vec2& rv : *rac.outline) {
                if (point_in_shape(rv, zp.shape)) {
                    check_zone_point(rv);
                    break;
                }
            }
        }

        if (!zp.is_teardrop) continue;

        // 1a. Teardrop vs foreign pads on same layer (using exact pad geometry).
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.pad_type == "np_thru_hole" || !pad.on_layer(zp.layer)) continue;
                if (!zp.net_name.empty() && pad.net_name == zp.net_name) continue;
                ClearanceQuery cq;
                cq.net_a = zp.net_idx;
                cq.net_b = eng.net_index(pad.net_name);
                cq.layer_idx = zp.layer_idx;
                cq.type_a = DruItemType::Zone;
                cq.type_b = pad.pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad;
                cq.point_um = zp.centroid;
                cq.point_b_um = pad.position_um;
                cq.pad_uuid_b = pad.uuid;
                cq.footprint_ref_b = fp.reference;
                const double req = eng.query_clearance(cq).effective_um;
                const auto& eg = pad_geoms.at(&pad);
                if (!boxes_overlap(zp.bbox, eg.bbox, std::max(req, 0.0))) continue;
                const double gap = dist_shape_pad_shapes(zp.shape, eg);
                if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                    add_viol("dru:clearance:teardrop_pad:" + zp.zkey + ":" + fp.reference + ":" + pad.pad_number);
                }
            }
        }

        // 1b. Teardrop vs foreign tracks and routed arcs on same layer.
        auto check_td_seg = [&](const KiCadSegment& seg, std::size_t si) {
            if (seg.layer != zp.layer) return;
            if (!zp.net_name.empty() && seg.net_name == zp.net_name) return;
            ClearanceQuery cq;
            cq.net_a = zp.net_idx;
            cq.net_b = eng.net_index(seg.net_name);
            cq.layer_idx = zp.layer_idx;
            cq.type_a = DruItemType::Zone;
            cq.type_b = DruItemType::Track;
            cq.point_um = zp.centroid;
            cq.segment_b_um = std::make_pair(seg.start_um, seg.end_um);
            const double req = eng.query_clearance(cq).effective_um;
            Box sb;
            sb.add(seg.start_um);
            sb.add(seg.end_um);
            if (!boxes_overlap(zp.bbox, sb.inflated(0.5 * seg.width_um), std::max(req, 0.0))) return;
            const double gap = dist_segment_shape(seg.start_um, seg.end_um, zp.shape) - 0.5 * seg.width_um;
            if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                add_viol("dru:clearance:teardrop_track:" + zp.zkey + ":" + stable_entity_key(seg.uuid, si));
            }
        };
        for (std::size_t si = 0; si < pcb.segments.size(); ++si) check_td_seg(pcb.segments[si], si);
        for (std::size_t si = 0; si < arc_segs.size(); ++si) check_td_seg(arc_segs[si], si);

        // 1c. Teardrop vs foreign vias (span-aware!).
        for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
            const KiCadVia& via = pcb.vias[vi];
            if (!via.spans_layer(zp.layer)) continue;
            if (!zp.net_name.empty() && via.net_name == zp.net_name) continue;
            ClearanceQuery cq;
            cq.net_a = zp.net_idx;
            cq.net_b = eng.net_index(via.net_name);
            cq.layer_idx = zp.layer_idx;
            cq.type_a = DruItemType::Zone;
            cq.type_b = DruItemType::Via;
            cq.point_um = zp.centroid;
            cq.point_b_um = via.position_um;
            const double req = eng.query_clearance(cq).effective_um;
            Box vb;
            vb.add(via.position_um);
            if (!boxes_overlap(zp.bbox, vb.inflated(0.5 * via.size_um), std::max(req, 0.0))) continue;
            const double gap = dist_point_shape(via.position_um, zp.shape) - 0.5 * via.size_um;
            if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                add_viol("dru:clearance:teardrop_via:" + zp.zkey + ":" + stable_entity_key(via.uuid, vi));
            }
        }

        // 1d. Teardrop vs foreign zones on same layer (including same-pass teardrops!).
        for (std::size_t oj = 0; oj < zone_polys.size(); ++oj) {
            const auto& oz = zone_polys[oj];
            if (oz.zone_idx == zp.zone_idx || oz.layer != zp.layer) continue;
            if (!zp.net_name.empty() && oz.net_name == zp.net_name) continue;
            ClearanceQuery cq;
            cq.net_a = zp.net_idx;
            cq.net_b = oz.net_idx;
            cq.layer_idx = zp.layer_idx;
            cq.type_a = DruItemType::Zone;
            cq.type_b = DruItemType::Zone;
            cq.point_um = zp.centroid;
            cq.point_b_um = oz.centroid;
            const double req = eng.query_clearance(cq).effective_um;
            if (!boxes_overlap(zp.bbox, oz.bbox, std::max(req, 0.0))) continue;
            const double gap = dist_shape_shape(zp.shape, oz.shape);
            if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                const std::string& k1 = std::min(zp.zkey, oz.zkey);
                const std::string& k2 = std::max(zp.zkey, oz.zkey);
                add_viol("dru:clearance:teardrop_zone:" + zp.layer + ":" + k1 + ":" + k2);
            }
        }
    }

    // 2. Tracks (segments + routed arcs): DRU disallow, keepouts, AND native foreign-copper
    //    short/clearance checks (track-track, track-pad, track-via).
    struct TrackEntry {
        const KiCadSegment* seg = nullptr;
        std::string key;
        const char* tag = "track";
        int net_idx = -1;
        int layer_idx = -1;
        Box bbox;
    };
    std::map<std::string, std::vector<TrackEntry>> tracks_by_layer;
    auto register_track = [&](const KiCadSegment& s, std::size_t idx, const char* tag) {
        const int li = eng.layer_index(s.layer);
        const int ni = eng.net_index(s.net_name);
        const Vec2 mid = (s.start_um + s.end_um) * 0.5;
        const std::string skey = std::string(tag) + ":" + stable_entity_key(s.uuid, idx);
        if (const DisallowCheck dc = eng.query_disallow(DruItemType::Track, ni, li, mid,
                                                        std::make_pair(s.start_um, s.end_um));
            dc.disallowed) {
            add_viol(std::string("dru:disallow:") + tag + ":" + dc.rule_name + ":" + s.net_name + ":" + s.layer + ":" +
                     stable_entity_key(s.uuid, idx));
        }
        std::string blocking;
        if (eng.is_segment_blocked_by_keepout(s.start_um, s.end_um, 0.5 * s.width_um, 0.0, li,
                                              KeepoutQueryKind::Track, ni, &blocking)) {
            add_viol(std::string("dru:keepout:") + tag + ":" + blocking + ":" + s.net_name + ":" + s.layer + ":" +
                     stable_entity_key(s.uuid, idx));
        }
        Box b;
        b.add(s.start_um);
        b.add(s.end_um);
        tracks_by_layer[s.layer].push_back({&s, skey, tag, ni, li, b.inflated(0.5 * s.width_um)});
    };
    for (std::size_t i = 0; i < pcb.segments.size(); ++i) register_track(pcb.segments[i], i, "track");
    for (std::size_t i = 0; i < arc_segs.size(); ++i) register_track(arc_segs[i], i, "arc");

    // Pre-index pads by layer for fast sweep-line checks.
    struct PadEntry {
        const KiCadPad* pad = nullptr;
        const ExactPadGeom* geom = nullptr;
        int net_idx = -1;
        std::string key;
    };
    std::map<std::string, std::vector<PadEntry>> pads_by_layer;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole") continue;
            const auto& eg = pad_geoms.at(&pad);
            const int ni = eng.net_index(pad.net_name);
            const std::string pkey = fp.reference + ":" + pad.pad_number;
            for (const auto& l : pad.copper_layers) {
                pads_by_layer[l].push_back({&pad, &eg, ni, pkey});
            }
        }
    }

    // Determine conservative sweep padding so bbox sweep never misses a wide clearance rule.
    double sweep_pad_um = std::max(eff_rules.board_rules.min_clearance_um.value_or(0.0), 500.0);
    for (const auto& nc : eff_rules.net_classes) {
        if (nc.clearance_um) sweep_pad_um = std::max(sweep_pad_um, *nc.clearance_um);
    }
    for (const auto& lc : eff_rules.layer_constraints) {
        if (lc.min_clearance_um) sweep_pad_um = std::max(sweep_pad_um, *lc.min_clearance_um);
    }
    auto scan_dru_clearances = [&](const std::vector<KiCadDruRule>& dru_rules) {
        for (const auto& r : dru_rules) {
            for (const auto& c : r.constraints) {
                if (c.kind == "clearance") {
                    if (c.min_um) sweep_pad_um = std::max(sweep_pad_um, *c.min_um);
                    if (c.opt_um) sweep_pad_um = std::max(sweep_pad_um, *c.opt_um);
                }
            }
        }
    };
    scan_dru_clearances(eff_rules.custom_rules);
    if (!opt.raw_dru_text.empty()) {
        scan_dru_clearances(parse_kicad_dru_rules(opt.raw_dru_text));
    }

    // Track-vs-Track (sorted X-sweep per layer) + Track-vs-Pad + Track-vs-Via.
    for (auto& [layer, tvec] : tracks_by_layer) {
        std::sort(tvec.begin(), tvec.end(), [](const TrackEntry& a, const TrackEntry& b) {
            return std::tie(a.bbox.x0, a.bbox.y0, a.key) < std::tie(b.bbox.x0, b.bbox.y0, b.key);
        });
        for (std::size_t i = 0; i < tvec.size(); ++i) {
            const auto& ta = tvec[i];
            for (std::size_t j = i + 1; j < tvec.size(); ++j) {
                const auto& tb = tvec[j];
                if (tb.bbox.x0 > ta.bbox.x1 + sweep_pad_um) break;
                if (!ta.seg->net_name.empty() && ta.seg->net_name == tb.seg->net_name) continue;
                if (tb.bbox.y0 > ta.bbox.y1 + sweep_pad_um || ta.bbox.y0 > tb.bbox.y1 + sweep_pad_um) continue;
                ClearanceQuery cq;
                cq.net_a = ta.net_idx;
                cq.net_b = tb.net_idx;
                cq.layer_idx = ta.layer_idx;
                cq.type_a = DruItemType::Track;
                cq.type_b = DruItemType::Track;
                cq.segment_um = std::make_pair(ta.seg->start_um, ta.seg->end_um);
                cq.segment_b_um = std::make_pair(tb.seg->start_um, tb.seg->end_um);
                const double req = eng.query_clearance(cq).effective_um;
                const double d = dist_segment_segment(ta.seg->start_um, ta.seg->end_um,
                                                      tb.seg->start_um, tb.seg->end_um);
                const double gap = d - 0.5 * (ta.seg->width_um + tb.seg->width_um);
                if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                    const std::string& k1 = std::min(ta.key, tb.key);
                    const std::string& k2 = std::max(ta.key, tb.key);
                    add_viol("drc:clearance:track_track:" + layer + ":" + k1 + ":" + k2);
                }
            }
        }

        // Track vs foreign pads on same layer.
        if (auto pit = pads_by_layer.find(layer); pit != pads_by_layer.end()) {
            for (const auto& ta : tvec) {
                for (const auto& pe : pit->second) {
                    if (!ta.seg->net_name.empty() && ta.seg->net_name == pe.pad->net_name) continue;
                    if (!boxes_overlap(ta.bbox, pe.geom->bbox, sweep_pad_um)) continue;
                    ClearanceQuery cq;
                    cq.net_a = ta.net_idx;
                    cq.net_b = pe.net_idx;
                    cq.layer_idx = ta.layer_idx;
                    cq.type_a = DruItemType::Track;
                    cq.type_b = pe.pad->pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad;
                    cq.segment_um = std::make_pair(ta.seg->start_um, ta.seg->end_um);
                    cq.point_b_um = pe.pad->position_um;
                    cq.pad_uuid_b = pe.pad->uuid;
                    cq.footprint_ref_b = pe.pad->footprint_ref;
                    const double req = eng.query_clearance(cq).effective_um;
                    const double gap =
                        dist_segment_pad_shapes(ta.seg->start_um, ta.seg->end_um, *pe.geom) - 0.5 * ta.seg->width_um;
                    if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                        add_viol("drc:clearance:track_pad:" + layer + ":" + ta.key + ":" + pe.key);
                    }
                }
            }
        }

        // Track vs foreign vias spanning this layer.
        for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
            const KiCadVia& via = pcb.vias[vi];
            if (!via.spans_layer(layer)) continue;
            const int vni = eng.net_index(via.net_name);
            const std::string vkey = stable_entity_key(via.uuid, vi);
            Box vb;
            vb.add(via.position_um);
            vb = vb.inflated(0.5 * via.size_um);
            for (const auto& ta : tvec) {
                if (!ta.seg->net_name.empty() && ta.seg->net_name == via.net_name) continue;
                if (!boxes_overlap(ta.bbox, vb, sweep_pad_um)) continue;
                ClearanceQuery cq;
                cq.net_a = ta.net_idx;
                cq.net_b = vni;
                cq.layer_idx = ta.layer_idx;
                cq.type_a = DruItemType::Track;
                cq.type_b = DruItemType::Via;
                cq.segment_um = std::make_pair(ta.seg->start_um, ta.seg->end_um);
                cq.point_b_um = via.position_um;
                const double req = eng.query_clearance(cq).effective_um;
                const double gap = dist_point_segment(via.position_um, ta.seg->start_um, ta.seg->end_um) -
                                   0.5 * (ta.seg->width_um + via.size_um);
                if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                    add_viol("drc:clearance:track_via:" + layer + ":" + ta.key + ":" + vkey);
                }
            }
        }
    }

    // 3. Vias: DRU disallow, keepouts, Via-vs-Via, and Via-vs-Pad foreign clearances.
    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const KiCadVia& v = pcb.vias[vi];
        const int ni = eng.net_index(v.net_name);
        const std::string vkey = stable_entity_key(v.uuid, vi);
        std::uint64_t span_mask = 0;
        int first_li = -1;
        for (const auto& l : v.span_layers) {
            const int li = eng.layer_index(l);
            if (li >= 0 && li < 64) {
                if (first_li < 0) first_li = li;
                span_mask |= (std::uint64_t{1} << static_cast<unsigned>(li));
            }
        }
        // Legacy KiCad boards and the session writer use "blind" for both partial spans.
        std::string_view kind = v.via_type;
        if (kind == "blind" && !v.span_layers.empty() &&
            !pcb.is_outer_copper_layer(v.span_layers.front()) && !pcb.is_outer_copper_layer(v.span_layers.back()))
            kind = "buried";
        if (const DisallowCheck dc = eng.query_disallow(DruItemType::Via, ni, first_li, v.position_um,
                                                        std::nullopt, {}, span_mask, kind);
            dc.disallowed) {
            add_viol("dru:disallow:via:" + dc.rule_name + ":" + v.net_name + ":" + vkey);
        }
        std::string blocking;
        if (eng.is_via_blocked_by_keepout(v.position_um, 0.5 * v.size_um, 0.0, span_mask, ni, &blocking, kind)) {
            add_viol("dru:keepout:via:" + blocking + ":" + v.net_name + ":" + vkey);
        }

        // Via vs foreign Via on any shared layer.
        for (std::size_t vj = vi + 1; vj < pcb.vias.size(); ++vj) {
            const KiCadVia& ov = pcb.vias[vj];
            if (!v.net_name.empty() && v.net_name == ov.net_name) continue;
            const double gap = norm(v.position_um - ov.position_um) - 0.5 * (v.size_um + ov.size_um);
            if (gap > sweep_pad_um) continue;
            for (const auto& l : v.span_layers) {
                if (!ov.spans_layer(l)) continue;
                ClearanceQuery cq;
                cq.net_a = ni;
                cq.net_b = eng.net_index(ov.net_name);
                cq.layer_idx = eng.layer_index(l);
                cq.type_a = DruItemType::Via;
                cq.type_b = DruItemType::Via;
                cq.point_um = v.position_um;
                cq.point_b_um = ov.position_um;
                const double req = eng.query_clearance(cq).effective_um;
                if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                    const std::string ovkey = stable_entity_key(ov.uuid, vj);
                    add_viol("drc:clearance:via_via:" + l + ":" + std::min(vkey, ovkey) + ":" + std::max(vkey, ovkey));
                }
            }
        }

        // Via vs foreign Pad on any shared layer.
        Box vb;
        vb.add(v.position_um);
        vb = vb.inflated(0.5 * v.size_um);
        for (const auto& l : v.span_layers) {
            auto pit = pads_by_layer.find(l);
            if (pit == pads_by_layer.end()) continue;
            const int li = eng.layer_index(l);
            for (const auto& pe : pit->second) {
                if (!v.net_name.empty() && v.net_name == pe.pad->net_name) continue;
                if (!boxes_overlap(vb, pe.geom->bbox, sweep_pad_um)) continue;
                ClearanceQuery cq;
                cq.net_a = ni;
                cq.net_b = pe.net_idx;
                cq.layer_idx = li;
                cq.type_a = DruItemType::Via;
                cq.type_b = pe.pad->pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad;
                cq.point_um = v.position_um;
                cq.point_b_um = pe.pad->position_um;
                cq.pad_uuid_b = pe.pad->uuid;
                cq.footprint_ref_b = pe.pad->footprint_ref;
                const double req = eng.query_clearance(cq).effective_um;
                const double gap = dist_point_pad_shapes(v.position_um, *pe.geom) - 0.5 * v.size_um;
                if (gap + kConnectTolUm < req || (req <= 0.0 && gap < -kConnectTolUm)) {
                    add_viol("drc:clearance:via_pad:" + l + ":" + vkey + ":" + pe.key);
                }
            }
        }
    }

    for (const auto& vid : viol_set) {
        ++grade.drc_violations;
        grade.violation_ids.push_back(vid);
    }
}

// ---------------------------------------------------------------------------
// Disjoint-set union & exact pad-to-pad connectivity partition
// ---------------------------------------------------------------------------

struct Dsu {
    std::vector<int> parent;
    explicit Dsu(std::size_t n) : parent(n) {
        for (std::size_t i = 0; i < n; ++i) parent[i] = static_cast<int>(i);
    }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(b)] = a;
    }
};

struct NetCopperGroup {
    std::vector<const KiCadPad*> pads;
    std::vector<const KiCadSegment*> segs;
    std::vector<const KiCadVia*> vias;
    std::vector<const KiCadFilledPolygon*> zones;
};

bool pads_share_copper_layer(const KiCadPad& a, const KiCadPad& b) {
    for (const auto& la : a.copper_layers) {
        if (b.on_layer(la)) return true;
    }
    return false;
}

std::string canonical_pad_id(const KiCadPad& p, std::size_t ordinal) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << p.footprint_ref << "." << p.pad_number << "#" << ordinal;
    return o.str();
}

NetConnectivityPartition compute_net_connectivity_partition(
    const std::string& net_name,
    const NetCopperGroup& grp,
    const std::map<const KiCadPad*, ExactPadGeom>& pad_geoms,
    BoardGrade* grade_out) {
    NetConnectivityPartition part;
    const std::size_t n_pads = grp.pads.size();
    if (n_pads < 2) return part;

    std::vector<const KiCadPad*> pads = grp.pads;
    std::sort(pads.begin(), pads.end(), [](const KiCadPad* a, const KiCadPad* b) {
        return std::tie(a->footprint_ref, a->pad_number, a->position_um.x, a->position_um.y, a->uuid) <
               std::tie(b->footprint_ref, b->pad_number, b->position_um.x, b->position_um.y, b->uuid);
    });

    const std::size_t n_segs = grp.segs.size();
    const std::size_t n_vias = grp.vias.size();
    const std::size_t n_zones = grp.zones.size();
    const std::size_t off_seg = n_pads;
    const std::size_t off_via = off_seg + n_segs;
    const std::size_t off_zone = off_via + n_vias;

    std::vector<const ExactPadGeom*> pad_g;
    pad_g.reserve(n_pads);
    for (const KiCadPad* p : pads) pad_g.push_back(&pad_geoms.at(p));

    std::vector<Box> seg_boxes;
    seg_boxes.reserve(n_segs);
    for (const KiCadSegment* s : grp.segs) {
        Box b;
        b.add(s->start_um);
        b.add(s->end_um);
        seg_boxes.push_back(b.inflated(0.5 * s->width_um));
    }

    std::vector<Shape> zone_shapes;
    std::vector<Box> zone_boxes;
    zone_shapes.reserve(n_zones);
    zone_boxes.reserve(n_zones);
    for (const KiCadFilledPolygon* fp : grp.zones) {
        Shape sh = Shape::polygon(fp->pts_um);
        zone_boxes.push_back(sh.bbox());
        zone_shapes.push_back(std::move(sh));
    }

    Dsu dsu(n_pads + n_segs + n_vias + n_zones);

    // Pad <-> Pad (using exact pad geometry)
    for (std::size_t i = 0; i < n_pads; ++i) {
        for (std::size_t j = i + 1; j < n_pads; ++j) {
            if (!boxes_overlap(pad_g[i]->bbox, pad_g[j]->bbox, kConnectTolUm)) continue;
            if (!pads_share_copper_layer(*pads[i], *pads[j])) continue;
            if (dist_pad_pad_shapes(*pad_g[i], *pad_g[j]) <= kConnectTolUm) {
                dsu.unite(static_cast<int>(i), static_cast<int>(j));
            }
        }
    }

    // Segment <-> Segment (includes routed arc chord segments)
    for (std::size_t a = 0; a < n_segs; ++a) {
        const KiCadSegment* sa = grp.segs[a];
        for (std::size_t b = a + 1; b < n_segs; ++b) {
            const KiCadSegment* sb = grp.segs[b];
            if (sa->layer != sb->layer) continue;
            if (!boxes_overlap(seg_boxes[a], seg_boxes[b], kConnectTolUm)) continue;
            if (dist_segment_segment(sa->start_um, sa->end_um, sb->start_um, sb->end_um) <=
                0.5 * (sa->width_um + sb->width_um) + kConnectTolUm) {
                dsu.unite(static_cast<int>(off_seg + a), static_cast<int>(off_seg + b));
            }
        }
    }

    // Pad <-> Segment / Via / Zone
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        const KiCadPad* p = pads[pi];
        const ExactPadGeom& eg = *pad_g[pi];
        for (std::size_t si = 0; si < n_segs; ++si) {
            const KiCadSegment* s = grp.segs[si];
            if (!p->on_layer(s->layer)) continue;
            if (!boxes_overlap(eg.bbox, seg_boxes[si], kConnectTolUm)) continue;
            if (dist_segment_pad_shapes(s->start_um, s->end_um, eg) <=
                0.5 * s->width_um + kConnectTolUm) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_seg + si));
            }
        }
        for (std::size_t vi = 0; vi < n_vias; ++vi) {
            const KiCadVia* v = grp.vias[vi];
            const double vr = 0.5 * v->size_um;
            Box vb;
            vb.add(v->position_um);
            if (!boxes_overlap(eg.bbox, vb.inflated(vr), kConnectTolUm)) continue;
            bool shared = false;
            for (const auto& l : v->span_layers) {
                if (p->on_layer(l)) {
                    shared = true;
                    break;
                }
            }
            if (shared && dist_point_pad_shapes(v->position_um, eg) <= vr + kConnectTolUm) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_via + vi));
            }
        }
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (!p->on_layer(grp.zones[zi]->layer)) continue;
            if (!boxes_overlap(eg.bbox, zone_boxes[zi], kConnectTolUm)) continue;
            if (dist_shape_pad_shapes(zone_shapes[zi], eg) <= kConnectTolUm) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_zone + zi));
            }
        }
    }

    // Via <-> Segment / Via / Zone
    for (std::size_t vi = 0; vi < n_vias; ++vi) {
        const KiCadVia* v = grp.vias[vi];
        const double vr = 0.5 * v->size_um;
        Box vb;
        vb.add(v->position_um);
        vb = vb.inflated(vr);
        for (std::size_t si = 0; si < n_segs; ++si) {
            const KiCadSegment* s = grp.segs[si];
            if (!v->spans_layer(s->layer)) continue;
            if (!boxes_overlap(vb, seg_boxes[si], kConnectTolUm)) continue;
            if (dist_point_segment(v->position_um, s->start_um, s->end_um) <=
                vr + 0.5 * s->width_um + kConnectTolUm) {
                dsu.unite(static_cast<int>(off_via + vi), static_cast<int>(off_seg + si));
            }
        }
        for (std::size_t vj = vi + 1; vj < n_vias; ++vj) {
            const KiCadVia* ov = grp.vias[vj];
            const double sum_r = vr + 0.5 * ov->size_um + kConnectTolUm;
            if (norm(v->position_um - ov->position_um) > sum_r) continue;
            bool shared = false;
            for (const auto& l : v->span_layers) {
                if (ov->spans_layer(l)) {
                    shared = true;
                    break;
                }
            }
            if (shared) dsu.unite(static_cast<int>(off_via + vi), static_cast<int>(off_via + vj));
        }
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (!v->spans_layer(grp.zones[zi]->layer)) continue;
            if (!boxes_overlap(vb, zone_boxes[zi], kConnectTolUm)) continue;
            if (dist_point_shape(v->position_um, zone_shapes[zi]) <= vr + kConnectTolUm) {
                dsu.unite(static_cast<int>(off_via + vi), static_cast<int>(off_zone + zi));
            }
        }
    }

    // Segment <-> Zone
    for (std::size_t si = 0; si < n_segs; ++si) {
        const KiCadSegment* s = grp.segs[si];
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (s->layer != grp.zones[zi]->layer) continue;
            if (!boxes_overlap(seg_boxes[si], zone_boxes[zi], kConnectTolUm)) continue;
            if (dist_segment_shape(s->start_um, s->end_um, zone_shapes[zi]) <=
                0.5 * s->width_um + kConnectTolUm) {
                dsu.unite(static_cast<int>(off_seg + si), static_cast<int>(off_zone + zi));
            }
        }
    }

    // Zone <-> Zone
    for (std::size_t za = 0; za < n_zones; ++za) {
        for (std::size_t zb = za + 1; zb < n_zones; ++zb) {
            if (grp.zones[za]->layer != grp.zones[zb]->layer) continue;
            if (!boxes_overlap(zone_boxes[za], zone_boxes[zb], kConnectTolUm)) continue;
            if (dist_shape_shape(zone_shapes[za], zone_shapes[zb]) <= kConnectTolUm) {
                dsu.unite(static_cast<int>(off_zone + za), static_cast<int>(off_zone + zb));
            }
        }
    }

    // Canonical component relabeling: first pad in each component defines its deterministic ID.
    part.pad_ids.reserve(n_pads);
    part.component_ids.resize(n_pads);
    std::map<int, int> root_remap;
    int next_comp = 0;
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        part.pad_ids.push_back(canonical_pad_id(*pads[pi], pi));
        const int r = dsu.find(static_cast<int>(pi));
        auto it = root_remap.find(r);
        if (it == root_remap.end()) it = root_remap.emplace(r, next_comp++).first;
        part.component_ids[pi] = it->second;
    }

    if (grade_out) {
        const int net_total = static_cast<int>(n_pads - 1);
        const int net_unrouted = next_comp - 1;
        grade_out->total_connections += net_total;
        grade_out->unrouted_connections += net_unrouted;
        grade_out->routed_connections += (net_total - net_unrouted);

        // Emit exact K_N connected-pair identities for nets up to 512 pads (covers >256 pads
        // statelessly when ImprovementGate::evaluate() is called directly!). Additionally,
        // run_unified_board_audit() enforces O(N) exact partition refinement for ANY net size.
        if (n_pads <= 512) {
            std::map<int, std::vector<std::size_t>> comp_members;
            for (std::size_t pi = 0; pi < n_pads; ++pi) {
                comp_members[part.component_ids[pi]].push_back(pi);
            }
            for (const auto& [cid, members] : comp_members) {
                (void)cid;
                if (members.size() < 2) continue;
                for (std::size_t i = 0; i < members.size(); ++i) {
                    const std::string& id_a = part.pad_ids[members[i]];
                    for (std::size_t j = i + 1; j < members.size(); ++j) {
                        grade_out->connected_pair_ids.push_back(net_name + ":" + id_a + "<->" + part.pad_ids[members[j]]);
                    }
                }
            }
        }
    }
    return part;
}

ConnectivityPartition extract_connectivity_partition_with_geoms(
    const KiCadPcb& pcb,
    const std::vector<KiCadSegment>& arc_segs,
    const std::map<const KiCadPad*, ExactPadGeom>& pad_geoms,
    BoardGrade* grade_out) {
    std::map<std::string, NetCopperGroup> by_net;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.net_name.empty() || p.pad_type == "np_thru_hole") continue;
            by_net[p.net_name].pads.push_back(&p);
        }
    }
    for (const auto& s : pcb.segments) {
        if (!s.net_name.empty()) by_net[s.net_name].segs.push_back(&s);
    }
    for (const auto& s : arc_segs) {
        if (!s.net_name.empty()) by_net[s.net_name].segs.push_back(&s);
    }
    for (const auto& v : pcb.vias) {
        if (!v.net_name.empty()) by_net[v.net_name].vias.push_back(&v);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() >= 3) by_net[z.net_name].zones.push_back(&fp);
        }
    }

    ConnectivityPartition all_parts;
    for (const auto& [net_name, grp] : by_net) {
        if (grp.pads.size() < 2) continue;
        all_parts.emplace(net_name, compute_net_connectivity_partition(net_name, grp, pad_geoms, grade_out));
    }
    return all_parts;
}

// ---------------------------------------------------------------------------
// Deterministic total-order sorting helpers for JSON and HTML output
// ---------------------------------------------------------------------------

std::vector<ImpedanceDeviationFinding> sorted_impedance_deviations(
    const std::vector<ImpedanceDeviationFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const ImpedanceDeviationFinding& a, const ImpedanceDeviationFinding& b) {
        return std::tie(a.net_name, a.mate_net, a.layer, a.is_differential, a.start_um.x, a.start_um.y,
                        a.end_um.x, a.end_um.y, a.width_um, a.measured_ohm, a.target_ohm, a.deviation_ohm,
                        a.equation_id, a.reason) <
               std::tie(b.net_name, b.mate_net, b.layer, b.is_differential, b.start_um.x, b.start_um.y,
                        b.end_um.x, b.end_um.y, b.width_um, b.measured_ohm, b.target_ohm, b.deviation_ohm,
                        b.equation_id, b.reason);
    });
    return out;
}

std::vector<ReferencePlaneSplitFinding> sorted_reference_splits(
    const std::vector<ReferencePlaneSplitFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const ReferencePlaneSplitFinding& a, const ReferencePlaneSplitFinding& b) {
        return std::tie(a.net_name, a.signal_layer, a.reference_layer, a.kind, a.start_um.x, a.start_um.y,
                        a.end_um.x, a.end_um.y, a.gap_length_um, a.ref_net_before, a.ref_net_after, a.reason) <
               std::tie(b.net_name, b.signal_layer, b.reference_layer, b.kind, b.start_um.x, b.start_um.y,
                        b.end_um.x, b.end_um.y, b.gap_length_um, b.ref_net_before, b.ref_net_after, b.reason);
    });
    return out;
}

std::vector<ReturnViaFinding> sorted_return_vias(const std::vector<ReturnViaFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const ReturnViaFinding& a, const ReturnViaFinding& b) {
        return std::tie(a.net_name, a.from_layer, a.to_layer, a.from_ref_layer, a.to_ref_layer,
                        a.via_pos_um.x, a.via_pos_um.y, a.max_allowed_um, a.reason) <
               std::tie(b.net_name, b.from_layer, b.to_layer, b.from_ref_layer, b.to_ref_layer,
                        b.via_pos_um.x, b.via_pos_um.y, b.max_allowed_um, b.reason);
    });
    return out;
}

std::vector<HygieneFinding> sorted_hygiene_findings(const std::vector<HygieneFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const HygieneFinding& a, const HygieneFinding& b) {
        return std::tie(a.kind, a.severity, a.net_name, a.layer, a.pos_um.x, a.pos_um.y,
                        a.reference, a.element_index, a.reason) <
               std::tie(b.kind, b.severity, b.net_name, b.layer, b.pos_um.x, b.pos_um.y,
                        b.reference, b.element_index, b.reason);
    });
    return out;
}

std::vector<FabDrillViolation> sorted_fab_violations(const std::vector<FabDrillViolation>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const FabDrillViolation& a, const FabDrillViolation& b) {
        return std::tie(a.rule_id, a.limit_kind, a.entity_kind, a.footprint_ref, a.pad_number, a.net_name,
                        a.position_um.x, a.position_um.y, a.drill_um, a.drill_secondary_um, a.limit_um,
                        a.uuid, a.message) <
               std::tie(b.rule_id, b.limit_kind, b.entity_kind, b.footprint_ref, b.pad_number, b.net_name,
                        b.position_um.x, b.position_um.y, b.drill_um, b.drill_secondary_um, b.limit_um,
                        b.uuid, b.message);
    });
    return out;
}

std::vector<DecouplingFinding> sorted_decoupling_findings(const std::vector<DecouplingFinding>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const DecouplingFinding& a, const DecouplingFinding& b) {
        return std::tie(a.rule_id, a.kind, a.ic_ref, a.pin_number, a.net_name, a.pin_pos_um.x, a.pin_pos_um.y,
                        a.nearest_cap_ref, a.distance_basis, a.message) <
               std::tie(b.rule_id, b.kind, b.ic_ref, b.pin_number, b.net_name, b.pin_pos_um.x, b.pin_pos_um.y,
                        b.nearest_cap_ref, b.distance_basis, b.message);
    });
    return out;
}

std::vector<GeneratedTeardrop> sorted_generated_teardrops(const std::vector<GeneratedTeardrop>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const GeneratedTeardrop& a, const GeneratedTeardrop& b) {
        return std::tie(a.layer, a.net_name, a.anchor_kind, a.footprint_ref, a.pad_number,
                        a.anchor_pos_um.x, a.anchor_pos_um.y, a.zone_uuid, a.anchor_uuid,
                        a.length_um, a.base_width_um) <
               std::tie(b.layer, b.net_name, b.anchor_kind, b.footprint_ref, b.pad_number,
                        b.anchor_pos_um.x, b.anchor_pos_um.y, b.zone_uuid, b.anchor_uuid,
                        b.length_um, b.base_width_um);
    });
    return out;
}

std::vector<SkippedTeardropJunction> sorted_skipped_teardrops(const std::vector<SkippedTeardropJunction>& in) {
    auto out = in;
    std::sort(out.begin(), out.end(), [](const SkippedTeardropJunction& a, const SkippedTeardropJunction& b) {
        return std::tie(a.reason, a.layer, a.net_name, a.anchor_kind, a.footprint_ref, a.pad_number,
                        a.anchor_pos_um.x, a.anchor_pos_um.y, a.anchor_uuid,
                        a.required_clearance_um, a.observed_clearance_um, a.detail) <
               std::tie(b.reason, b.layer, b.net_name, b.anchor_kind, b.footprint_ref, b.pad_number,
                        b.anchor_pos_um.x, b.anchor_pos_um.y, b.anchor_uuid,
                        b.required_clearance_um, b.observed_clearance_um, b.detail);
    });
    return out;
}

std::vector<std::string> sorted_strings(const std::vector<std::string>& in) {
    auto out = in;
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------------------
// JSON sub-object writers (alphabetically sorted keys)
// ---------------------------------------------------------------------------

void write_string_array_json(std::ostringstream& o, const std::vector<std::string>& vals) {
    o << "[";
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(vals[i]);
    }
    o << "]";
}

void write_inverse_json(std::ostringstream& o, const ImpedanceInverseResult& r) {
    o << "{"
      << "\"achieved_ohm\":" << json_num(r.achieved_ohm, 3) << ","
      << "\"bounds\":{"
      << "\"epsilon_r\":[" << json_num(r.bounds.min_er, 2) << "," << json_num(r.bounds.max_er, 2) << "],"
      << "\"max_t_over_h\":" << json_num(r.bounds.max_t_over_h, 3) << ","
      << "\"s_over_h\":[" << json_num(r.bounds.min_s_over_h, 3) << "," << json_num(r.bounds.max_s_over_h, 3) << "],"
      << "\"w_over_h\":[" << json_num(r.bounds.min_w_over_h, 3) << "," << json_num(r.bounds.max_w_over_h, 3) << "]"
      << "},"
      << "\"delay_ps_per_mm\":" << json_num(r.delay_ps_per_mm, 4) << ","
      << "\"epsilon_eff\":" << json_num(r.epsilon_eff, 4) << ","
      << "\"equation_id\":" << json_escape(r.equation_id) << ","
      << "\"error_ohm\":" << json_num(r.error_ohm, 4) << ","
      << "\"is_differential\":" << (r.is_differential ? "true" : "false") << ","
      << "\"ok\":" << (r.ok ? "true" : "false") << ","
      << "\"refusal_reason\":" << (r.refusal_reason.empty() ? "null" : json_escape(r.refusal_reason)) << ","
      << "\"solved_gap_um\":" << json_opt_num(r.solved_gap_um, 1.0, 3) << ","
      << "\"solved_width_um\":" << json_num(r.solved_width_um, 3) << ","
      << "\"target_ohm\":" << json_num(r.target_ohm, 3)
      << "}";
}

void write_grade_json(std::ostringstream& o, const BoardGrade& g) {
    o << "{"
      << "\"drc_violations\":" << g.drc_violations << ","
      << "\"hygiene_findings\":" << g.hygiene_findings << ","
      << "\"objective_score\":" << json_num(g.objective_score, 4) << ","
      << "\"routed_connections\":" << g.routed_connections << ","
      << "\"si_findings\":" << g.si_findings << ","
      << "\"total_connections\":" << g.total_connections << ","
      << "\"total_wirelength_mm\":" << json_num(g.total_wirelength_um / 1000.0, 4) << ","
      << "\"unrouted_connections\":" << g.unrouted_connections << ","
      << "\"via_count\":" << g.via_count
      << "}";
}

const char* verdict_badge_class(BoardVerdict v) {
    switch (v) {
        case BoardVerdict::CompleteClean:     return "badge-clean";
        case BoardVerdict::CompleteEscalated: return "badge-escalated";
        case BoardVerdict::Incomplete:        return "badge-incomplete";
        case BoardVerdict::DrcFailed:         return "badge-failed";
    }
    return "badge-failed";
}

}  // namespace

std::string format_pdn_cavity_json(const PdnCavityReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto& q = report.request;
    o << std::setprecision(15) << "{\"schema_version\":1,\"net\":" << json_escape(q.net)
      << ",\"load\":" << json_escape(q.load) << ",\"vrm\":" << json_escape(q.vrm)
      << ",\"f_max_hz\":" << q.f_max_hz << ",\"ac\":{";
    if (report.ac) {
        const auto& ac = *report.ac;
        o << "\"status\":\"assessed\",\"method\":" << json_escape(ac.method)
          << ",\"supply_layer\":" << json_escape(ac.supply_layer)
          << ",\"return_layer\":" << json_escape(ac.return_layer) << ",\"target_ohm\":";
        if (ac.target_ohm) o << *ac.target_ohm << ",\"samples_above_target\":" << ac.above_target;
        else o << "null,\"samples_above_target\":null";
        o << ",\"modes\":[";
        for (const auto& m : ac.modes) {
            if (&m != &ac.modes.front()) o << ',';
            o << "{\"mode\":" << json_escape(m.first) << ",\"hz\":" << m.second << '}';
        }
        o << "],\"anti_resonances\":[";
        for (const auto& p : ac.peaks) {
            if (&p != &ac.peaks.front()) o << ',';
            o << "{\"hz\":" << p.hz << ",\"ohm\":" << p.ohm << ",\"mode\":" << json_escape(p.mode)
              << ",\"branch\":" << json_escape(p.branch) << ",\"above_target\":"
              << (!ac.target_ohm ? "null" : p.ohm > *ac.target_ohm ? "true" : "false") << '}';
        }
        o << "],\"columns\":[\"hz\",\"z11_real_ohm\",\"z11_imag_ohm\",\"z21_real_ohm\",\"z21_imag_ohm\"],\"sweep\":[";
        for (const auto& s : ac.sweep) {
            if (&s != &ac.sweep.front()) o << ',';
            o << '[' << s.hz << ',' << s.z11.real() << ',' << s.z11.imag() << ','
              << s.z21.real() << ',' << s.z21.imag() << ']';
        }
        o << ']';
    } else o << "\"status\":\"unassessed\",\"reason\":" << json_escape(report.ac_reason);
    o << "},\"step\":{";
    if (report.step) {
        const auto& s = *report.step;
        o << "\"status\":\"assessed\",\"method\":\"refined-trapezoidal\",\"rise_s\":" << q.rise_s << ",\"hold_s\":" << q.hold_s
          << ",\"v_min\":" << q.v_min << ",\"v_max\":" << q.v_max
          << ",\"dv_min_v\":" << s.dv_min << ",\"dv_max_v\":" << s.dv_max
          << ",\"lower_margin_v\":" << s.lower_margin_v << ",\"upper_margin_v\":" << s.upper_margin_v
          << ",\"pex_hz\":" << s.pex_hz << ",\"stop_s\":" << s.stop_s
          << ",\"max_step_s\":" << s.max_step_s << ",\"refinement_error_v\":" << s.refinement_error_v
          << ",\"confirmation_s\":" << s.confirmation_s << ",\"settling_status\":"
          << (s.settling_s ? "\"confirmed_in_window\"" : "\"unconfirmed\"") << ",\"settling_s\":";
        if (s.settling_s) o << *s.settling_s;
        else o << "null,\"settling_reason\":" << json_escape(s.settling_reason);
        o << ",\"spice_deck\":" << json_escape(s.deck);
    } else o << "\"status\":\"unassessed\",\"reason\":" << json_escape(report.step_reason);
    o << "}}";
    return o.str();
}

std::string render_pdn_cavity_html(const PdnCavityReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto& q = report.request;
    o << "<h2>PDN cavity and load step</h2><div class=\"panel\"><p>" << html_escape(q.net)
      << " &middot; Load " << html_escape(q.load) << " &middot; VRM " << html_escape(q.vrm)
      << ". Use these estimates for comparison only.</p>\n";
    if (report.ac) {
        const auto& ac = *report.ac;
        o << "<h3>Plane modes</h3><p>" << html_escape(ac.supply_layer) << " / " << html_escape(ac.return_layer)
          << " (" << ac.method << "), DC to " << q.f_max_hz*1e-6 << " MHz. ";
        if (ac.target_ohm)
            o << ac.above_target << " of " << ac.sweep.size() << " samples exceed " << *ac.target_ohm << " ohm.";
        else o << "Target unassessed. Specify voltage, ripple and current step.";
        o << "</p><ul>";
        for (const auto& m : ac.modes)
            o << "<li>" << html_escape(m.first) << " at " << m.second*1e-6 << " MHz</li>";
        o << "</ul><h3>Anti-resonance peaks</h3><table><tr><th>MHz</th><th>|Z11| (ohm)</th>"
             "<th>Above target</th><th>Dominant mode</th><th>Capacitor or VRM</th></tr>";
        for (const auto& p : ac.peaks)
            o << "<tr><td>" << p.hz*1e-6 << "</td><td>" << p.ohm << "</td><td>"
              << (!ac.target_ohm ? "unassessed" : p.ohm > *ac.target_ohm ? "yes" : "no")
              << "</td><td>" << html_escape(p.mode) << "</td><td>" << html_escape(p.branch) << "</td></tr>";
        o << "</table><details><summary>Port impedance</summary><table><tr><th>Hz</th>"
             "<th>|Z11| (ohm)</th><th>|Z21| (ohm)</th></tr>";
        for (const auto& s : ac.sweep)
            o << "<tr><td>" << s.hz << "</td><td>" << std::abs(s.z11) << "</td><td>"
              << std::abs(s.z21) << "</td></tr>";
        o << "</table></details>";
    } else o << "<p>AC unassessed. " << html_escape(report.ac_reason) << "</p>";
    if (report.step) {
        const auto& s = *report.step;
        o << "<h3>Load step</h3><p>Rise " << q.rise_s*1e9 << " ns. Hold " << q.hold_s*1e9
          << " ns. Limits " << q.v_min << " to " << q.v_max << " V.</p><p>Voltage change from "
          << s.dv_min << " to " << s.dv_max
          << " V. Lower margin " << s.lower_margin_v << " V. Upper margin " << s.upper_margin_v
          << " V.</p><p>PEX frequency " << s.pex_hz*1e-6 << " MHz. Stop " << s.stop_s*1e9
          << " ns. Maximum sample interval " << s.max_step_s*1e12 << " ps. Refinement difference "
          << s.refinement_error_v << " V.</p><p>Confirmation interval " << s.confirmation_s*1e9 << " ns. ";
        if (s.settling_s) o << "Time to settle after release " << *s.settling_s*1e9 << " ns in this window.";
        else o << "Settling unconfirmed. " << html_escape(s.settling_reason);
        o << "</p>";
    } else o << "<p>Load step unassessed. " << html_escape(report.step_reason) << "</p>";
    o << "</div>\n";
    return o.str();
}

Shape detail::trapezoid_pad_shape(const KiCadPad& pad, const KiCadSExpr* pad_node) {
    double dx = 0.0, dy = 0.0;
    if (const auto* rd = pad_node ? pad_node->find("rect_delta") : nullptr; rd && rd->size() >= 3) {
        dx = rd->number_at(1) * 500.0;
        dy = rd->number_at(2) * 500.0;
    }
    const double hx = std::max(0.0, pad.size_um.x * 0.5), hy = std::max(0.0, pad.size_um.y * 0.5);
    std::vector<Vec2> corners{{-hx + dy, -hy - dx}, {hx - dy, -hy + dx}, {hx + dy, hy - dx}, {-hx - dy, hy + dx}};
    for (Vec2& corner : corners) corner = pad.position_um + kicad_rotate_um(corner + pad.drill_offset_um, pad.rotation_deg);
    return Shape::polygon(std::move(corners));
}

std::map<const KiCadPad*, ExactPadGeom> detail::exact_pad_geometry(const KiCadPcb& pcb) {
    return build_exact_pad_geom_map(pcb);
}

// ---------------------------------------------------------------------------
// Public API: Connectivity Partitions, Exit Codes, Grading & Unified Pipeline
// ---------------------------------------------------------------------------

ConnectivityPartition extract_connectivity_partition(const KiCadPcb& pcb,
                                                     bool* out_unverified_pad_shapes) {
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);
    const auto pad_geoms = build_exact_pad_geom_map(pcb, out_unverified_pad_shapes);
    return extract_connectivity_partition_with_geoms(pcb, arc_segs, pad_geoms, nullptr);
}

std::optional<std::string> find_broken_connectivity_pair(const ConnectivityPartition& before,
                                                         const ConnectivityPartition& after) {
    for (const auto& [net_name, bpart] : before) {
        auto ait = after.find(net_name);
        if (ait == after.end()) {
            // Net disappeared or lost all multi-pad connectivity
            std::map<int, std::size_t> first_in_comp;
            for (std::size_t i = 0; i < bpart.pad_ids.size(); ++i) {
                auto [it, ins] = first_in_comp.emplace(bpart.component_ids[i], i);
                if (!ins) {
                    return net_name + ":" + bpart.pad_ids[it->second] + "<->" + bpart.pad_ids[i];
                }
            }
            continue;
        }
        const auto& apart = ait->second;
        std::map<std::string, int> after_comp_by_pad;
        for (std::size_t i = 0; i < apart.pad_ids.size(); ++i) {
            after_comp_by_pad.emplace(apart.pad_ids[i], apart.component_ids[i]);
        }
        // O(N) exact partition-refinement check: every before-component must map to one
        // single after-component.
        std::map<int, std::pair<int, std::size_t>> mapped_after;
        for (std::size_t i = 0; i < bpart.pad_ids.size(); ++i) {
            const int bc = bpart.component_ids[i];
            auto ac_it = after_comp_by_pad.find(bpart.pad_ids[i]);
            const int ac = (ac_it == after_comp_by_pad.end()) ? (-1 - static_cast<int>(i)) : ac_it->second;
            auto [mit, ins] = mapped_after.emplace(bc, std::make_pair(ac, i));
            if (!ins && mit->second.first != ac) {
                return net_name + ":" + bpart.pad_ids[mit->second.second] + "<->" + bpart.pad_ids[i];
            }
        }
    }
    return std::nullopt;
}

std::vector<Shape> detail::custom_pad_primitives(const KiCadPad& pad, const KiCadSExpr& node) {
    KiCadPad bare = pad;
    bare.size_um = {};  // Omit the anchor.
    std::vector<Shape> shapes;
    bool unverified = false;
    build_exact_pad_shapes(bare, &node, shapes, unverified);
    return shapes;
}

int cli_exit_code_for_verdict(const BoardVerdictReport& verdict) {
    switch (verdict.verdict) {
        case BoardVerdict::CompleteClean:
            return kExitOk;
        case BoardVerdict::CompleteEscalated:
            return verdict.exit_code == 0 ? kExitOk : kExitDrcFailed;
        case BoardVerdict::Incomplete:
            return kExitPartial;
        case BoardVerdict::DrcFailed:
            return kExitDrcFailed;
    }
    return kExitDrcFailed;
}

BoardGrade grade_kicad_pcb(const KiCadPcb& pcb,
                           const KiCadDesignRules* rules,
                           const UnifiedAuditOptions& opt) {
    BoardGrade g;
    SiAuditOptions si_opt = opt.board_audit.si;
    si_opt.routed.reset();  // Screen the final copper once. The grade uses only the original checks.
    if (!opt.board_audit.copper_overlap.empty()) {
        for (const auto& net : copper_overlap_reference_exempt_nets(opt.board_audit.copper_overlap)) {
            si_opt.skip_reference_plane_nets.insert(net);
        }
    }
    const SiAuditReport si = pcb_has_teardrop_zones(pcb)
                                 ? audit_board_signal_integrity(pcb_without_teardrop_zones(pcb), rules, si_opt)
                                 : audit_board_signal_integrity(pcb, rules, si_opt);
    const HygieneAuditReport hy = audit_board_hygiene(pcb, rules, opt.board_audit.hygiene);
    const CopperOverlapReport overlap = opt.board_audit.copper_overlap.empty()
                                            ? CopperOverlapReport{}
                                            : audit_copper_overlap(pcb, opt.board_audit.copper_overlap);
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);
    const auto pad_geoms = build_exact_pad_geom_map(pcb);

    g.via_count = static_cast<int>(pcb.vias.size());
    double wl_um = 0.0;
    for (const auto& s : pcb.segments) wl_um += s.length_um();
    for (const auto& arc : pcb.arcs) wl_um += arc.length_um();
    g.total_wirelength_um = wl_um;
    g.hygiene_findings = hy.counts.total();
    g.si_findings = static_cast<int>(si.impedance_deviations.size() +
                                     si.reference_splits.size() +
                                     si.return_via_findings.size() +
                                     si.gate_loop_hazards.size());
    const auto members = opt.apply_teardrops ? teardrop_members(pcb) : std::set<std::string>{};
    if (members.empty()) {
        g.objective_score = compute_board_objective(pcb, &si, &hy, &overlap);
    } else {
        // A fillet flank is not a route stub. Score route length and hygiene
        // without those flanks. Check all copper for clearance and connectivity.
        auto routes = pcb;
        auto flank = [&](const auto& track) { return members.contains(track.uuid); };
        std::erase_if(routes.segments, flank);
        std::erase_if(routes.arcs, flank);
        const auto routing_hygiene = audit_board_hygiene(routes, rules, opt.board_audit.hygiene);
        g.objective_score = compute_board_objective(routes, &si, &routing_hygiene, &overlap);
    }

    if (opt.board_audit.verdict_input) {
        g.drc_violations += std::max(0, opt.board_audit.verdict_input->drc_violations);
    }
    evaluate_candidate_dru_and_copper_violations(pcb, rules, opt, extract_routed_copper_arc_segments(pcb, true),
                                                 pad_geoms, g);

    if (opt.strict_fab_drills) {
        const FabDrillAuditReport fd = audit_fab_drills(pcb, opt.fab_drills);
        for (const auto& v : fd.violations) {
            ++g.drc_violations;
            g.violation_ids.push_back(v.rule_id + ":" + v.footprint_ref + ":" + v.pad_number);
        }
    }
    if (opt.strict_decoupling) {
        const DecouplingAuditReport dc = audit_decoupling_proximity(pcb, opt.decoupling, rules);
        for (const auto& f : dc.findings) {
            ++g.drc_violations;
            g.violation_ids.push_back(f.rule_id + ":" + f.ic_ref + ":" + f.pin_number);
        }
    }
    if (opt.strict_semantic_silkscreen) {
        const SemanticSilkscreenReport ss = audit_semantic_silkscreen(pcb, opt.board_audit.semantic_silkscreen);
        for (const auto& f : ss.findings) {
            ++g.drc_violations;
            g.violation_ids.push_back(std::string(semantic_silkscreen_kind_name(f.kind)) + ":" +
                                      f.component_ref + ":" + f.pin_number);
        }
    }

    (void)extract_connectivity_partition_with_geoms(pcb, arc_segs, pad_geoms, &g);
    std::sort(g.violation_ids.begin(), g.violation_ids.end());
    std::sort(g.connected_pair_ids.begin(), g.connected_pair_ids.end());
    return g;
}

// Use the results for the final copper. A track on the same net cannot give
// the width of a zone neck or the distance to the first sense junction.
void ElectricalIntentInputs::add_solver_results(const BoardAuditReport& audit) {
    using Domain = ElectricalIntentDomain;
    using Status = ObligationStatus;
    solver_results.clear();
    const auto add = [&](Domain domain, const std::string& name, const std::string& net) -> ElectricalIntentObligation& {
        auto& ob = solver_results.emplace_back();
        ob.domain = domain;
        ob.rule_id = electrical_intent_rule_id(domain);
        ob.reference = name;
        ob.net_name = net;
        ob.object_id = make_board_scope_object_id(std::string(electrical_intent_domain_str(domain)) + ":" + net);
        ob.obligation_id = ob.rule_id + "|" + name + "|" + ob.object_id;
        ob.layer = ob.layer_span = "board";
        return ob;
    };
    for (const auto& m : audit.power_stage_pours.members) {
        auto& ob = add(Domain::PowerStageBridge, m.family_id + "/" + m.zone_name, m.net_name);
        ob.layers = m.layers;
        ob.units = "mm";
        if (m.min_neck_um > 0) ob.limit_value = m.min_neck_um / 1000.0;
        // A single terminal has no bridge. The solver copies the limit into the width in this case.
        if (m.required_terminals >= 2 && m.measured_neck_um > 0)
            ob.measured_value = m.measured_neck_um / 1000.0;
        if (!m.passed) {
            ob.status = Status::Violated;
            ob.message = "The power stage does not meet the zone requirements.";
        } else if (ob.measured_value && ob.limit_value && m.all_terminals_connected) {
            ob.status = Status::Verified;
            ob.message = "The zone connects the terminals and meets the minimum width.";
        } else {
            ob.unavailable_reason = "missing_bridge_measurement";
            ob.missing_assumptions = {"terminal_pair_and_neck_limit"};
            ob.message = "The audit needs two connected terminals and a minimum width.";
        }
    }
    for (const auto& g : audit.si.gate_loops) {
        auto& ob = add(Domain::GateReturnLoop, g.loop_name, g.gate_net.empty() ? g.drive_net : g.gate_net);
        ob.message = g.reason;
        if (g.status == CheckStatus::Pass || g.status == CheckStatus::Fail)
            ob.status = g.status == CheckStatus::Pass ? Status::Verified : Status::Violated;
        else {
            ob.unavailable_reason = "gate_loop_unavailable";
            ob.missing_assumptions = {"gate_return_path"};
        }
        if (g.drive_layers.empty() || g.return_layers.empty()) continue;
        const bool area = g.max_allowed_loop_area_mm2 > 0 && g.loop_area_mm2 > g.max_allowed_loop_area_mm2 + 1e-6;
        ob.units = area ? "mm2" : "mm";
        ob.measured_value = area ? g.loop_area_mm2 : g.max_separation_mm;
        ob.limit_value = area ? g.max_allowed_loop_area_mm2 : g.max_allowed_separation_mm;
        ob.location_um = g.max_separation_pos_um;
        ob.layers = g.drive_layers;
        if (g.drive_layers.size() == 1) ob.layer = ob.layer_span = g.drive_layers.front();
    }
    for (const auto& s : audit.sense_tap_audit.sense_taps) {
        auto& ob = add(Domain::KelvinSenseTap, s.contract_name.empty() ? s.sense_pin : s.contract_name, s.net);
        ob.units = "mm";
        ob.limit_value = s.tap_radius_um / 1000.0;
        if (s.dist_to_allowed_um) ob.measured_value = *s.dist_to_allowed_um / 1000.0;
        if (s.first_junction_um && !s.first_junction_layer.empty()) {
            ob.location_um = *s.first_junction_um;
            ob.layer = ob.layer_span = s.first_junction_layer;
            ob.layers = {ob.layer};
        }
        if (!s.passed) {
            ob.status = Status::Violated;
            ob.message = "The sense connection fails the tap or quiet zone check.";
        } else if (s.tap_checked && ob.measured_value) {
            ob.status = Status::Verified;
            ob.message = "The first connection to the load copper meets the tap requirements.";
        } else {
            ob.unavailable_reason = "missing_sense_junction";
            ob.missing_assumptions = {"sense_tap_junction"};
            ob.message = "The audit has no distance to the first sense junction.";
        }
    }
    for (const auto& c : audit.commutation_loops.loops) {
        // Item 307 permits geometry only. Keep an explicit calibrated contract for this loop.
        if (std::any_of(commutation_loops.begin(), commutation_loops.end(), [&](const auto& contract) {
                return contract.contract_id == c.name && contract.switch_net == c.switch_net;
            })) continue;
        auto& ob = add(Domain::CommutationLoop, c.name, c.switch_net);
        if (!c.geometry_ok) {
            ob.unavailable_reason = "missing_loop_geometry";
            ob.missing_assumptions = {"commutation_loop_geometry"};
            ob.message = c.geometry_refusal_reason;
        } else {
            ob.measured_value = c.planar_loop_area_mm2;
            ob.units = "mm2";
            ob.unavailable_reason = "missing_calibrated_inductance";
            ob.missing_assumptions = {"calibrated_partial_inductance_model", "max_inductance_nh"};
            ob.message = "The planar area does not give a calibrated inductance.";
        }
    }
}

std::string RuleWaiver::to_json() const {
    std::ostringstream o;
    o << "{\"anchor\":{\"view\":\"pcb\",\"document\":" << json_escape(document)
      << ",\"kind\":" << json_escape(kind);
    if (kind == "net") {
        o << ",\"net\":" << json_escape(target);
    } else {
        o << ",\"ref\":" << json_escape(target) << ",\"uuid\":" << json_escape(uuid);
        if (kind == "pad") o << ",\"pad\":" << json_escape(pad);
    }
    o << "},\"code\":" << json_escape(code) << ",\"object_ids\":";
    write_string_array_json(o, object_ids);
    o << ",\"geometry_digest\":" << json_escape(geometry_digest)
      << ",\"rule_digest\":" << json_escape(rule_digest)
      << ",\"net_class_digest\":" << json_escape(net_class_digest)
      << ",\"fab_digest\":" << json_escape(fab_digest)
      << ",\"reviewer\":" << json_escape(reviewer) << ",\"rationale\":" << json_escape(rationale) << "}";
    return o.str();
}

std::string RuleWaiverReport::to_json() const {
    auto list = [](const std::vector<RuleWaiver>& rows) {
        std::string result = "[";
        for (const auto& row : rows) {
            if (result.size() > 1) result += ',';
            result += row.to_json();
        }
        return result + "]";
    };
    return "{\"schema_version\":1,\"source_digest\":" + json_escape(source_digest) +
           ",\"candidates\":" + list(candidates) +
           ",\"active_waived\":" + list(active_waived) + ",\"stale_waiver\":" + list(stale_waiver) + "}";
}

namespace {

// The displayed profile rounds lengths. Preserve every limit at full precision for review.
std::string profile_digest(const FabCapabilityProfile& p) {
    FabProfileAuditReport limits;
    limits.profile = p;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << format_fab_profile_audit_json(limits) << p.expected_copper_layers << ' ' << p.ring_and_drill_min_layers
      << std::setprecision(std::numeric_limits<double>::max_digits10);
    for (const auto v : {p.min_track_width_um, p.min_copper_spacing_um, p.pth_to_copper_outer_um,
                         p.pth_to_copper_inner_um, p.npth_to_copper_um, p.pth_to_hole_um, p.via_to_via_um,
                         p.via_to_copper_um, p.min_via_drill_um, p.min_via_pad_um, p.min_pth_annular_ring_um,
                         p.small_via_drill_surcharge_um, p.small_via_mid_drill_max_um, p.small_via_mid_pad_min_um})
        o << ' ' << v;
    for (const auto v : {p.min_via_annular_ring_um, p.min_copper_to_routed_edge_um, p.min_copper_to_vcut_edge_um,
                         p.min_plated_slot_width_um, p.min_plated_slot_length_ratio, p.min_surface_pad_width_um}) {
        o << '|';
        if (v) o << *v;
    }
    return compute_board_digest_sha256(o.str());
}

std::string class_revision(const KiCadDesignRules& rules, const std::string& net) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(std::numeric_limits<double>::max_digits10) << json_escape(net);
    for (const auto& name : rules.net_classes_for_net(net)) {
        o << json_escape(name);
        const auto* c = rules.find_net_class(name);
        if (!c) continue;
        o << c->priority << json_escape(c->tuning_profile);
        for (const auto v : {c->clearance_um, c->track_width_um, c->via_diameter_um, c->via_drill_um,
                             c->microvia_diameter_um, c->microvia_drill_um, c->diff_pair_width_um,
                             c->diff_pair_gap_um, c->diff_pair_via_gap_um}) {
            o << '|';
            if (v) o << *v;
        }
    }
    return compute_board_digest_sha256(o.str());
}

RuleWaiver read_waiver(const rule_json::Value& row) {
    using namespace rule_json;
    fields(row, {"anchor", "code", "object_ids", "geometry_digest", "rule_digest", "net_class_digest",
                 "fab_digest", "reviewer", "rationale"});
    const auto& anchor = get(row, "anchor", Kind::Object);
    fields(anchor, {"view", "document", "kind", "net", "ref", "pad", "uuid"});
    RuleWaiver w;
    w.document = text(anchor, "document");
    w.kind = text(anchor, "kind");
    w.target = text(anchor, w.kind == "net" ? "net" : "ref");
    if (w.kind != "net") w.uuid = text(anchor, "uuid");
    if (w.kind == "pad") w.pad = text(anchor, "pad");
    if (text(anchor, "view") != "pcb" || (w.kind != "net" && w.kind != "pad" && w.kind != "component"))
        throw std::invalid_argument("invalid waiver anchor");
    w.code = text(row, "code");
    for (const auto& id : get(row, "object_ids", Kind::Array).arr_val) w.object_ids.push_back(text(id));
    std::sort(w.object_ids.begin(), w.object_ids.end());
    if (w.object_ids.empty() || std::adjacent_find(w.object_ids.begin(), w.object_ids.end()) != w.object_ids.end())
        throw std::invalid_argument("expected distinct waiver object IDs");
    auto digest = [&](const char* key) {
        const auto& value = text(row, key);
        if (value.size() != 64 || value.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::invalid_argument("invalid waiver digest");
        return value;
    };
    w.geometry_digest = digest("geometry_digest");
    w.rule_digest = digest("rule_digest");
    w.net_class_digest = digest("net_class_digest");
    w.fab_digest = digest("fab_digest");
    w.reviewer = text(row, "reviewer");
    w.rationale = text(row, "rationale");
    return w;
}

// A net anchor covers that net's copper, including its pads. A pad or part anchor
// covers only the named object. An absent or ambiguous UUID cannot grant a waiver.
struct WaiverObject {
    std::string id, net, geometry;
};

using WaiverScope = std::pair<std::string, std::string>;

std::map<WaiverScope, std::vector<WaiverObject>> waiver_objects(const KiCadPcb& pcb) {
    std::map<WaiverScope, std::vector<WaiverObject>> objects;
    std::map<std::string, int> counts, references, nets;
    for (const auto& net : pcb.nets) ++nets[net.name];
    auto shape = [&](const auto& item) {
        std::ostringstream o;
        o.imbue(std::locale::classic());
        o << std::setprecision(std::numeric_limits<double>::max_digits10);
        // Retain pad primitives, cutouts, via stacks and other file-only geometry.
        if (item.byte_end <= pcb.raw_text.size() && item.byte_end > item.byte_start)
            o << json_escape(std::string_view(pcb.raw_text).substr(item.byte_start, item.byte_end - item.byte_start));
        ++counts[item.uuid];
        return o;
    };
    auto copper = [&](const auto& item, const std::string& geometry) {
        if (!item.net_name.empty())
            objects[{"net", item.net_name}].push_back({item.uuid, item.net_name, compute_board_digest_sha256(geometry)});
    };
    auto tracks = [&](const auto& items) {
        for (const auto& t : items) {
            auto o = shape(t);
            o << json_escape(t.layer) << ' ' << t.start_um.x << ' ' << t.start_um.y << ' ' << t.end_um.x
              << ' ' << t.end_um.y << ' ' << t.width_um;
            if constexpr (requires { t.mid_um; }) o << ' ' << t.mid_um.x << ' ' << t.mid_um.y;
            copper(t, o.str());
        }
    };
    tracks(pcb.segments);
    tracks(pcb.arcs);
    for (const auto& v : pcb.vias) {
        auto o = shape(v);
        o << v.position_um.x << ' ' << v.position_um.y << ' ' << v.size_um << ' ' << v.drill_um
          << json_escape(v.start_layer) << json_escape(v.end_layer);
        copper(v, o.str());
    }
    for (const auto& z : pcb.zones) {
        auto o = shape(z);
        for (auto p : z.outline_um) o << ' ' << p.x << ' ' << p.y;
        copper(z, o.str());
    }
    for (const auto& fp : pcb.footprints) {
        ++references[fp.reference];
        auto part = shape(fp);
        part << fp.position_um.x << ' ' << fp.position_um.y << ' ' << fp.rotation_deg << json_escape(fp.layer);
        auto& component = objects[{"component", fp.reference}];
        component.push_back({fp.uuid, "", compute_board_digest_sha256(part.str())});
        for (const auto& p : fp.pads) {
            auto o = shape(p);
            o << json_escape(fp.uuid) << json_escape(fp.layer) << ' ' << p.position_um.x << ' ' << p.position_um.y
              << ' ' << p.size_um.x << ' ' << p.size_um.y << ' ' << p.rotation_deg << ' ' << p.drill_um;
            WaiverObject pad{p.uuid, p.net_name, compute_board_digest_sha256(o.str())};
            objects[{"pad", fp.reference + "." + p.pad_number}].push_back(pad);
            component.push_back(pad);
            if (!p.net_name.empty()) objects[{"net", p.net_name}].push_back(pad);
        }
    }
    for (auto& [scope, items] : objects) {
        if ((scope.first == "component" && references[scope.second] != 1) ||
            (scope.first == "net" && nets[scope.second] > 1) ||
            (scope.first == "pad" && items.size() != 1) ||
            std::any_of(items.begin(), items.end(), [&](const auto& obj) {
                return obj.id.empty() || counts.at(obj.id) != 1;
            })) items.clear();
        // The first item of a component is the footprint itself.
        if (!items.empty()) std::sort(items.begin() + (scope.first == "component" ? 1 : 0), items.end(),
                                      [](const auto& a, const auto& b) { return a.id < b.id; });
    }
    return objects;
}

}  // namespace

RuleWaiverReport review_rule_waivers(const KiCadPcb& pcb, const KiCadDesignRules& rules,
                                     const FindingOrder& findings, const FabCapabilityProfile& profile,
                                     std::string_view document, std::string_view raw_dru_text) {
    RuleWaiverReport result;
    result.source_digest = rules.project_revision;
    const auto objects = waiver_objects(pcb);
    const auto fab = profile_digest(profile);
    std::map<std::string, std::string> class_revisions;
    const auto revision = compute_board_digest_sha256(rules.project_revision +
        (raw_dru_text.empty() ? rules.rule_revision : compute_board_digest_sha256(raw_dru_text)));
    std::map<std::string, int> matches;
    for (const auto& row : findings.rows) for (const auto& f : row.findings) {
        if (f.check == "drc" || f.code.empty()) continue;
        RuleWaiver w;
        w.kind = f.reference.empty() ? "net" : f.pad.empty() ? "component" : "pad";
        w.target = f.reference.empty() ? f.net : f.reference;
        w.pad = f.pad;
        auto it = objects.find({w.kind, w.kind == "pad" ? f.reference + "." + f.pad : w.target});
        if (w.target.empty() || it == objects.end() || it->second.empty()) continue;
        if (w.kind != "net") w.uuid = it->second.front().id;
        w.document = document;
        w.code = f.code;
        w.fab_digest = fab;
        w.rule_digest = revision;
        auto items = it->second;
        auto peer = objects.find({"net", f.other});
        for (std::string_view prefix : {"track:", "arc:", "via:", "zone:"})
            if (f.other.starts_with(prefix)) peer = objects.find({"net", f.other.substr(prefix.size())});
        if (peer == objects.end()) peer = objects.find({"pad", f.other});
        if (peer == objects.end()) peer = objects.find({"component", f.other});
        if (!f.other.empty() && peer != objects.end() && peer != it) {
            if (peer->second.empty()) continue;
            items.insert(items.end(), peer->second.begin(), peer->second.end());
        }
        std::ostringstream geometry, classes;
        geometry.imbue(std::locale::classic());
        geometry << std::setprecision(std::numeric_limits<double>::max_digits10)
                 << json_escape(f.check) << json_escape(f.object) << json_escape(f.other) << json_escape(f.layer)
                 << json_escape(f.severity) << json_escape(f.units) << json_escape(f.limit_kind);
        for (auto p : {f.position_um, f.end_um}) {
            geometry << '|';
            if (p) geometry << p->x << ' ' << p->y;
        }
        for (auto value : {f.measured, f.limit}) {
            geometry << '|';
            if (value) geometry << *value;
        }
        for (const auto& obj : items) {
            w.object_ids.push_back(obj.id);
            geometry << json_escape(obj.id) << obj.geometry;
            auto [i, fresh] = class_revisions.try_emplace(obj.net);
            if (fresh) i->second = class_revision(rules, obj.net);
            classes << i->second;
        }
        std::sort(w.object_ids.begin(), w.object_ids.end());
        w.object_ids.erase(std::unique(w.object_ids.begin(), w.object_ids.end()), w.object_ids.end());
        w.geometry_digest = compute_board_digest_sha256(geometry.str());
        w.net_class_digest = compute_board_digest_sha256(classes.str());
        ++matches[w.to_json()];
        result.candidates.push_back(std::move(w));
    }
    if (!rules.rule_waivers_json) return result;
    const auto root = rule_json::parse(*rules.rule_waivers_json, {"schema_version", "waivers"});
    std::set<std::string> seen;
    for (const auto& row : rule_json::get(root, "waivers", rule_json::Kind::Array).arr_val) {
        auto w = read_waiver(row);
        auto key = w;
        key.reviewer.clear();
        key.rationale.clear();
        const auto identity = key.to_json();
        if (!seen.insert(identity).second) throw std::invalid_argument("duplicate waiver");
        auto& group = matches[identity] == 1 ? result.active_waived : result.stale_waiver;
        group.push_back(std::move(w));
    }
    return result;
}

UnifiedAuditResult run_unified_board_audit(const KiCadPcb& pcb,
                                           const KiCadDesignRules* rules,
                                           const UnifiedAuditOptions& opt) {
    UnifiedAuditResult res;
    res.schema_version = kUnifiedAuditReportSchemaVersion;
    res.board_name = opt.board_name;

    struct AuditPcbState {
        KiCadPcb pcb;
        std::string pcb_text;
        bool modified = false;
    };

    AuditPcbState state{pcb, pcb.serialize(), false};

    // Pre-check DRU compilation when any mutating step is requested: refuse mutations if
    // ruleset compilation fails so uncompiled disallow/clearance rules are never bypassed.
    std::string dru_compile_refusal;
    if (opt.apply_hygiene_repairs || opt.apply_teardrops) {
        const KiCadDesignRules empty_rules;
        const KiCadDesignRules& eff_rules = rules ? *rules : empty_rules;
        DruEngineConfig cfg;
        cfg.raw_dru_text = opt.raw_dru_text;
        const DruRuleEngine eng = DruRuleEngine::compile(state.pcb, eff_rules, cfg);
        if (!eng.ok()) {
            dru_compile_refusal = "cannot verify candidate copper because .kicad_dru compilation failed: " +
                                  (eng.errors().empty() ? std::string("unknown rule error") : eng.errors().front());
        }
    }

    // Exact O(N) partition-refinement guard attached to every gated mutation step so even
    // nets with >512 pads never lose pair-level protection across component merges or splits.
    ConnectivityPartition step_baseline_partition;
    bool checking_after_partition = false;
    auto grade_fn = [&](const AuditPcbState& st) {
        BoardGrade g = grade_kicad_pcb(st.pcb, rules, opt);
        if (checking_after_partition) {
            const ConnectivityPartition after_part = extract_connectivity_partition(st.pcb);
            if (const auto broken = find_broken_connectivity_pair(step_baseline_partition, after_part)) {
                ++g.drc_violations;
                g.violation_ids.push_back("connectivity:broken_pair:" + *broken);
                std::sort(g.violation_ids.begin(), g.violation_ids.end());
            }
        }
        return g;
    };

    if (opt.apply_hygiene_repairs) {
        if (!dru_compile_refusal.empty()) {
            HygieneRepairResult hr;
            hr.refused = true;
            hr.refusal_reason = dru_compile_refusal;
            hr.notes.push_back(dru_compile_refusal);
            hr.repaired_pcb_text = state.pcb_text;
            GateDecisionRecord rec;
            rec.step_name = "hygiene_repair";
            rec.before = grade_kicad_pcb(state.pcb, rules, opt);
            rec.after = rec.before;
            rec.accepted = false;
            rec.rolled_back = false;
            rec.reason = "refused: " + dru_compile_refusal;
            res.hygiene_repair = std::move(hr);
            res.gate_history.push_back(std::move(rec));
        } else {
            ImprovementGate gate(opt.gate_policy);
            HygieneRepairResult candidate_hr;
            bool step_had_edits = false;
            step_baseline_partition = extract_connectivity_partition(state.pcb);
            checking_after_partition = false;

            GateDecisionRecord rec = gate.run_step(
                "hygiene_repair",
                state,
                [&](AuditPcbState& st) {
                    candidate_hr = apply_safe_hygiene_repairs(st.pcb, opt.hygiene_repair);
                    step_had_edits = !candidate_hr.refused && !candidate_hr.edits.empty() &&
                                     !candidate_hr.repaired_pcb_text.empty() &&
                                     candidate_hr.repaired_pcb_text != st.pcb_text;
                    if (step_had_edits) {
                        st.pcb = read_kicad_pcb(candidate_hr.repaired_pcb_text);
                        st.pcb_text = candidate_hr.repaired_pcb_text;
                        st.modified = true;
                    }
                    checking_after_partition = true;
                },
                grade_fn);
            checking_after_partition = false;

            if (candidate_hr.refused) {
                rec.rolled_back = false;
                rec.reason = "refused: " + candidate_hr.refusal_reason;
                res.hygiene_repair = std::move(candidate_hr);
            } else if (!step_had_edits && !rec.accepted) {
                rec.rolled_back = false;
                rec.reason = "no-op: no safe hygiene repairs required";
                res.hygiene_repair = std::move(candidate_hr);
            } else if (rec.accepted && !rec.rolled_back) {
                res.hygiene_repair = std::move(candidate_hr);
            }
            res.gate_history.push_back(std::move(rec));
        }
    }

    if (opt.apply_teardrops) {
        if (!dru_compile_refusal.empty()) {
            GateDecisionRecord rec;
            rec.step_name = "add_teardrops";
            rec.before = grade_kicad_pcb(state.pcb, rules, opt);
            rec.after = rec.before;
            rec.accepted = false;
            rec.rolled_back = false;
            rec.reason = "refused: " + dru_compile_refusal;
            res.gate_history.push_back(std::move(rec));
        } else {
            // Teardrops are clearance-verified additive copper enhancements that do not
            // shorten wirelength or remove vias; their gate invariant is non-regression
            // (zero new DRU/clearance violations, zero lost connections, non-worsening objective).
            GatePolicy td_policy = opt.gate_policy;
            td_policy.allow_equal_objective = true;
            ImprovementGate gate(td_policy);
            TeardropPlanResult candidate_td;
            bool step_had_edits = false;
            step_baseline_partition = extract_connectivity_partition(state.pcb);
            checking_after_partition = false;

            GateDecisionRecord rec = gate.run_step(
                "add_teardrops",
                state,
                [&](AuditPcbState& st) {
                    auto preview = preview_teardrops(st.pcb_text, opt.teardrops, rules);
                    candidate_td = teardrop_report(preview, opt.teardrops);
                    std::string next_text = std::move(preview.after);
                    step_had_edits = !next_text.empty() && next_text != st.pcb_text;
                    if (step_had_edits) {
                        st.pcb = read_kicad_pcb(next_text);
                        st.pcb_text = std::move(next_text);
                        st.modified = true;
                    }
                    checking_after_partition = true;
                },
                grade_fn);
            checking_after_partition = false;

            if (rec.accepted && !rec.rolled_back) {
                if (!step_had_edits) {
                    rec.reason = "no-op: no teardrop edits applied";
                }
                res.teardrops = std::move(candidate_td);
            }
            res.gate_history.push_back(std::move(rec));
        }
    }

    // Re-run all read-only audits on the exact winning PCB so every report field
    // matches the written copper. Exclude teardrop copper fillets from SI reference-plane
    // zones so tiny GND/power teardrops do not register as split reference planes.
    BoardAuditOptions final_audit_opt = opt.board_audit;
    if (opt.check_pours && final_audit_opt.verdict_input) {
        const auto checked = opt.check_pours(state.modified ? &state.pcb_text : nullptr, *final_audit_opt.verdict_input);
        if (!checked.empty()) state.pcb = read_kicad_pcb(checked);
    }
    if (final_audit_opt.raw_dru_text.empty() && !opt.raw_dru_text.empty()) {
        final_audit_opt.raw_dru_text = opt.raw_dru_text;
    }
    final_audit_opt.density_fills_stale |= state.modified;
    res.board_audit = audit_board(state.pcb, rules, final_audit_opt);
    if (pcb_has_teardrop_zones(state.pcb)) {
        res.board_audit.si =
            audit_board_signal_integrity(pcb_without_teardrop_zones(state.pcb), rules, opt.board_audit.si);
    }
    res.fab_drills = audit_fab_drills(state.pcb, opt.fab_drills);
    res.decoupling = audit_decoupling_proximity(state.pcb, opt.decoupling, rules);
    res.finding_witnesses = build_finding_witness_bundle(
        state.pcb, res.board_audit, &res.fab_drills, &res.decoupling, opt.board_audit.witness_options);
    res.board_audit.finding_witnesses = res.finding_witnesses;

    bool any_unverified_pads = false;
    (void)extract_connectivity_partition(state.pcb, &any_unverified_pads);
    res.unverified_pad_shapes = any_unverified_pads;
    const BoardGrade final_grade = grade_kicad_pcb(state.pcb, rules, opt);
    if (!final_grade.dru_reader_errors.empty()) {
        const KiCadDesignRules empty_rules;
        const KiCadDesignRules& eff_rules = rules ? *rules : empty_rules;
        res.unread_custom_rules = find_unread_kicad_rules(opt.raw_dru_text, state.pcb, eff_rules);
        // Never report a clean board if the engine gains a diagnostic that the support report lacks.
        if (res.unread_custom_rules.empty()) {
            for (const auto& error : final_grade.dru_reader_errors)
                res.unread_custom_rules.push_back({"", 0, "", error});
        }
    }

    BoardVerdictInput vi;
    if (final_audit_opt.verdict_input) {
        vi = *final_audit_opt.verdict_input;
        // Reconcile caller-supplied router counts with the winning PCB's real connectivity & DRC
        // so router counts can never hide an extra disconnected net or candidate violation.
        vi.unrouted_connections = std::max(vi.unrouted_connections, final_grade.unrouted_connections);
        vi.total_connections = std::max(vi.total_connections, final_grade.total_connections);
        if (vi.total_connections > 0) {
            vi.routed_connections =
                std::min(vi.routed_connections, std::max(0, vi.total_connections - vi.unrouted_connections));
        }
        vi.drc_violations = std::max(vi.drc_violations, final_grade.drc_violations);
    } else {
        vi.total_connections = final_grade.total_connections;
        vi.routed_connections = final_grade.routed_connections;
        vi.unrouted_connections = final_grade.unrouted_connections;
        vi.drc_violations = final_grade.drc_violations;
    }
    if (opt.strict_sense_taps && !res.board_audit.sense_tap_audit.empty() &&
        !res.board_audit.sense_tap_audit.passed()) {
        vi.drc_violations += res.board_audit.sense_tap_audit.total_tap_violations() +
                             res.board_audit.sense_tap_audit.total_quiet_violations() +
                             res.board_audit.sense_tap_audit.total_decoupling_failures();
    }
    vi.drc_violations += res.board_audit.placement_rules.failed();
    vi.gap_rules_unknown = res.board_audit.placement_rules.not_evaluated();
    if (vi.gap_rules_unknown > 0) vi.checks_not_run.push_back("placement_rules");
    vi.unread_custom_rules = static_cast<int>(res.unread_custom_rules.size());
    if (vi.unread_custom_rules > 0) vi.checks_not_run.push_back("custom_rules");
    vi.insulation_failed = res.board_audit.insulation.count(InsulationResult::Fail);
    vi.insulation_unknown = res.board_audit.insulation.count(InsulationResult::Unknown);
    vi.copper_overlap_failed = res.board_audit.copper_overlap.count(CopperOverlapStatus::Fail);
    vi.copper_overlap_unknown = res.board_audit.copper_overlap.count(CopperOverlapStatus::Unknown);
    if (res.board_audit.si.check_impedance == CheckStatus::Unavailable) {
        vi.checks_not_run.push_back("impedance");
    }
    if (res.board_audit.si.check_reference_planes == CheckStatus::Unavailable) {
        vi.checks_not_run.push_back("reference_planes");
    }
    if (res.board_audit.si.check_return_vias == CheckStatus::Unavailable) {
        vi.checks_not_run.push_back("return_vias");
    }
    if (std::string_view(res.board_audit.inside_corners.status()) == "not_run") {
        vi.checks_not_run.push_back("inside_corners");
    }
    if (res.board_audit.open_pins.pins_checked == 0) vi.checks_not_run.push_back("open_pins");
    const int fab_failures = res.board_audit.fab_profile.board_limit_failures();
    const int fab_unconfirmed =
        static_cast<int>(res.board_audit.fab_profile.hard_limit_findings.size()) - fab_failures;
    // Without a selected profile the limits are only a reference, so they do not change the verdict.
    const bool selected_fab = opt.board_audit.fab_profile || opt.board_audit.fab_weight_mask;
    if (selected_fab) {
        vi.fab_limits_failed = fab_failures;
        vi.fab_unverified_limits = res.board_audit.fab_profile.unverified_board_limits;
    }
    vi.fab_profile_condition_mismatch = selected_fab && res.board_audit.fab_profile.condition_mismatch();
    for (const auto& gap : res.board_audit.fab_profile.limits_not_checked) {
        if (!gap.partial) vi.checks_not_run.push_back("fab_profile." + gap.limit);
    }
    res.drc_violations = vi.drc_violations;
    vi.xsignal_failed = res.board_audit.xsignals.status == "fail";
    vi.xsignal_unassessed = res.board_audit.xsignals.status == "unassessed";
    res.verdict = classify_board_verdict(vi);
    // Align unified audit exit codes with HyperRoute's non-overlapping CLI contract:
    // 0 = clean, 2 = incomplete (outputs written), 3 = drc-failed (outputs written),
    // leaving 1 strictly reserved for hard errors where nothing was written.
    res.verdict.exit_code = cli_exit_code_for_verdict(res.verdict);
    res.verdict.exit_code_policy =
        "0=complete-clean (or non-strict escalated), 2=incomplete (outputs written), "
        "3=drc-failed (outputs written); 1 reserved for hard error (nothing written)";

    if (!selected_fab && fab_failures > 0) {
        res.verdict.reasons.push_back("fab_reference_limit_findings=" + std::to_string(fab_failures));
    }
    if (fab_unconfirmed > 0) {
        res.verdict.reasons.push_back("fab_unconfirmed_limit_findings=" + std::to_string(fab_unconfirmed));
    }
    if (res.unverified_pad_shapes) {
        res.verdict.reasons.push_back("unverified_pad_shapes=true");
    }
    if (!res.fab_drills.violations.empty()) {
        res.verdict.reasons.push_back("fab_drill_violations=" +
                                      std::to_string(res.fab_drills.violations.size()));
    }
    if (!res.decoupling.findings.empty()) {
        res.verdict.reasons.push_back("decoupling_findings=" +
                                      std::to_string(res.decoupling.findings.size()));
    }
    if (const int n = res.board_audit.commutation_loops.input_capacitor_findings; n > 0) {
        res.verdict.reasons.push_back("converter_input_capacitor_findings=" + std::to_string(n));
    }
    if (!res.board_audit.sense_tap_audit.empty() && !res.board_audit.sense_tap_audit.passed()) {
        if (res.board_audit.sense_tap_audit.total_tap_violations() > 0) {
            res.verdict.reasons.push_back("sense_tap_violations=" +
                                          std::to_string(res.board_audit.sense_tap_audit.total_tap_violations()));
        }
        if (res.board_audit.sense_tap_audit.total_quiet_violations() > 0) {
            res.verdict.reasons.push_back("quiet_zone_violations=" +
                                          std::to_string(res.board_audit.sense_tap_audit.total_quiet_violations()));
        }
        if (res.board_audit.sense_tap_audit.total_decoupling_failures() > 0) {
            res.verdict.reasons.push_back("decoupling_loop_failures=" +
                                          std::to_string(res.board_audit.sense_tap_audit.total_decoupling_failures()));
        }
    }
    if (res.board_audit.hygiene.counts.total() > 0) {
        res.verdict.reasons.push_back("hygiene_findings=" +
                                      std::to_string(res.board_audit.hygiene.counts.total()));
    }
    if (const auto n = res.board_audit.open_pins.findings.size())
        res.verdict.reasons.push_back("open_input_pins=" + std::to_string(n));
    if (const auto n = res.board_audit.connector_mating.findings.size())
        res.verdict.reasons.push_back("blocked_connector_mating_faces=" + std::to_string(n));
    if (res.board_audit.semantic_silkscreen.counts.total() > 0) {
        res.verdict.reasons.push_back("semantic_silkscreen_findings=" +
                                      std::to_string(res.board_audit.semantic_silkscreen.counts.total()));
    }
    const std::size_t si_total = res.board_audit.si.impedance_deviations.size() +
                                 res.board_audit.si.reference_splits.size() +
                                 res.board_audit.si.return_via_findings.size() +
                                 res.board_audit.si.gate_loop_hazards.size();
    if (si_total > 0) {
        res.verdict.reasons.push_back("si_findings=" + std::to_string(si_total));
    }
    if (const auto n = count_protection_results(res.board_audit.protection_checks, ProtectionStatus::Fail))
        res.verdict.reasons.push_back("protection_failures=" + std::to_string(n));
    if (const auto n = count_protection_results(res.board_audit.protection_checks, ProtectionStatus::Unassessed))
        res.verdict.reasons.push_back("protection_unassessed=" + std::to_string(n));
    if (res.board_audit.passive_ratings) {
        const auto& pr = *res.board_audit.passive_ratings;
        const int failed = pr.rating_exceeded_count + pr.margin_failed_count;
        if (failed > 0)
            res.verdict.reasons.push_back("passive_rating_findings=" + std::to_string(failed));
        if (pr.unknown_count > 0)
            res.verdict.reasons.push_back("passive_rating_unknown=" + std::to_string(pr.unknown_count));
    }
    if (const auto n = count_ground_join_findings(res.board_audit.ground_joins, GroundJoinFindingKind::MissingJoin) +
                       count_ground_join_findings(res.board_audit.ground_joins, GroundJoinFindingKind::ExtraJoin))
        res.verdict.reasons.push_back("ground_join_failures=" + std::to_string(n));
    if (const auto n = count_ground_join_findings(res.board_audit.ground_joins, GroundJoinFindingKind::Unassessed))
        res.verdict.reasons.push_back("ground_join_unassessed=" + std::to_string(n));
    if (res.board_audit.rule_coverage && res.board_audit.rule_coverage->has_findings()) {
        res.verdict.reasons.push_back("rule_coverage_findings=" +
                                      std::to_string(res.board_audit.rule_coverage->diagnostics.size()));
    }
    if (!res.board_audit.antipad_sliver.merged_plane_antipad_slots.empty()) {
        res.verdict.reasons.push_back(
            "merged_plane_antipad_slot=" +
            std::to_string(res.board_audit.antipad_sliver.merged_plane_antipad_slots.size()));
    }
    if (!res.board_audit.antipad_sliver.same_net_etch_slivers.empty()) {
        res.verdict.reasons.push_back(
            "same_net_etch_sliver=" +
            std::to_string(res.board_audit.antipad_sliver.same_net_etch_slivers.size()));
    }
    if (res.board_audit.parallel_runs.has_limits && !res.board_audit.parallel_runs.findings.empty()) {
        res.verdict.reasons.push_back(
            "parallel_run_findings=" + std::to_string(res.board_audit.parallel_runs.findings.size()));
    }

    res.finding_order = build_finding_order(res, state.pcb, vi.unrouted_connections, final_grade.drc_violations);
    res.pcb_modified = state.modified;
    res.read_only = !state.modified;
    if (state.modified) {
        res.updated_pcb_text = std::move(state.pcb_text);
    }

    res.board_audit.read_only = res.read_only;
    res.board_audit.gate_history = res.gate_history;
    res.board_audit.verdict = res.verdict;

    const std::string& in_bytes = !opt.input_board_bytes.empty() ? opt.input_board_bytes : pcb.raw_text;
    res.input_board_sha256 = compute_board_digest_sha256(in_bytes);
    res.output_board_sha256 =
        res.pcb_modified ? compute_board_digest_sha256(res.updated_pcb_text) : res.input_board_sha256;
    res.benchmark_version = opt.benchmark_version.empty() ? "hyperroute-bench-v1" : opt.benchmark_version;
    int copper_layers = 0;
    for (const auto& ly : pcb.layers) {
        if (ly.is_copper) ++copper_layers;
    }
    res.fab_profile = res.board_audit.fab_profile.profile.id;
    const FabProfileSelectionResult fpsel = select_fab_profile_for_layers(
        copper_layers > 0 ? copper_layers : 2, res.fab_profile);
    res.checker_versions = opt.checker_versions;
    if (res.checker_versions.find("hyperroute") == res.checker_versions.end()) {
        res.checker_versions["hyperroute"] = KR_VERSION;
    }
    res.build_commit = KR_BUILD_COMMIT;
    res.budget = opt.budget.empty() ? "read_only_audit" : opt.budget;

    std::vector<DrcFindingRecord> drc_recs;
    for (const auto& fv : res.fab_drills.violations) {
        drc_recs.push_back({fv.rule_id.empty() ? "drill_out_of_range" : fv.rule_id,
                            fv.uuid, "", fv.net_name, "", fv.message});
    }
    for (const auto& hf : res.board_audit.hygiene.findings) {
        drc_recs.push_back({hygiene_kind_name(hf.kind),
                            hf.net_name, hf.layer, hf.net_name, "", hf.reason});
    }
    const FabProfileSpec prof = fpsel.ok ? fpsel.profile : builtin_fab_profiles().front();
    const DrcCountSummary dsum = classify_drc_findings_by_profile(prof, drc_recs);
    res.drc_raw_count = dsum.raw_total;
    res.drc_unique_count = dsum.unique_total;
    res.drc_critical_count = dsum.critical_raw;
    res.drc_advisory_count = dsum.advisory_raw;
    if (rules && rules->rule_waivers_json) {
        const auto& stem = rules->source_stem.empty() ? opt.board_name : rules->source_stem;
        res.rule_waivers = review_rule_waivers(state.pcb, *rules, res.finding_order, res.board_audit.fab_profile.profile,
                                               stem + ".kicad_pcb", opt.raw_dru_text);
    }

    return res;
}

// ---------------------------------------------------------------------------
// Public API: Deterministic schema_version = 1 JSON Serializer
// ---------------------------------------------------------------------------

std::string format_panel_audit_json(const PanelAuditReport& report) {
    std::ostringstream o;
    o << "{\"conflicts\":[";
    for (std::size_t i = 0; i < report.conflicts.size(); ++i) {
        const auto& f = report.conflicts[i];
        o << (i ? "," : "") << "{\"feature\":" << json_escape(f.feature)
          << ",\"object\":" << json_escape(f.object) << ",\"kind\":" << json_escape(f.kind) << "}";
    }
    o << "],\"unchecked\":[";
    for (std::size_t i = 0; i < report.unchecked.size(); ++i)
        o << (i ? "," : "") << json_escape(report.unchecked[i]);
    o << "]}";
    return o.str();
}

std::string format_regulator_feedback_json(const FeedbackReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '[';
    for (const auto& r : report) {
        if (&r != &report.front()) o << ',';
        o << "{\"ref\":" << json_escape(r.ref) << ",\"mpn\":" << json_escape(r.mpn)
          << ",\"equation\":" << json_escape(r.equation) << ",\"status\":" << json_escape(r.status)
          << ",\"scope\":\"pad_nets_only\",\"output_uv\":";
        if (r.output_uv) o << '[' << r.output_uv->min << ',' << r.output_uv->max << ']';
        else o << "null";
        o << ",\"findings\":";
        write_string_array_json(o, r.findings);
        o << ",\"evidence\":";
        write_string_array_json(o, r.evidence);
        o << '}';
    }
    o << ']';
    return o.str();
}

namespace {

const char* probe_kind(ProbeKind kind) {
    if (kind == ProbeKind::TestPad) return "test_pad";
    return kind == ProbeKind::Via ? "via" : "through_hole_pin";
}

void write_probes(std::ostringstream& o, const std::vector<ProbeTarget>& targets) {
    o << '[';
    for (const auto& t : targets) {
        if (&t != &targets.front()) o << ',';
        o << "{\"kind\":" << json_escape(probe_kind(t.kind)) << ",\"id\":" << json_escape(t.id)
          << ",\"side\":" << json_escape(t.side) << ",\"x_um\":" << t.position_um.x
          << ",\"y_um\":" << t.position_um.y << ",\"diameter_um\":" << t.diameter_um << '}';
    }
    o << ']';
}

}  // namespace

std::string format_test_access_json(const TestAccessReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto& p = report.profile;
    o << std::boolalpha << std::setprecision(17)
      << "{\"metric\":" << json_escape(report.metric) << ",\"profile\":{\"name\":" << json_escape(p.name)
      << ",\"source\":" << json_escape(p.source) << ",\"date\":" << json_escape(p.date)
      << ",\"side\":" << json_escape(p.side) << ",\"min_diameter_um\":" << p.min_diameter_um
      << ",\"min_pitch_um\":" << p.min_pitch_um << ",\"body_clearance_um\":[";
    for (const auto& [height, gap] : p.body_clearance_um)
        o << (height == 0 ? "" : ",") << '[' << height << ',' << gap << ']';
    o << ']';
    if (!p.probes.empty()) {
        o << ",\"probes\":{";
        for (const auto& [side, face] : p.probes) {
            if (side != p.probes.begin()->first) o << ',';
            o << json_escape(side) << ":{\"type\":" << json_escape(face.type)
              << ",\"tip_radius_um\":" << face.tip_radius_um << ",\"slope\":" << face.slope
              << ",\"shaft_radius_um\":" << face.shaft_radius_um;
            if (face.grid_um > 0)
                o << ",\"grid_um\":[" << face.grid_um << ',' << face.origin_um.x << ',' << face.origin_um.y << ']';
            o << ",\"keepouts_um\":[";
            for (const auto& box : face.keepouts_um) {
                if (&box != &face.keepouts_um.front()) o << ',';
                o << '[' << box.x0 << ',' << box.y0 << ',' << box.x1 << ',' << box.y1 << ']';
            }
            o << "]}";
        }
        o << '}';
    }
    o << "},\"nets\":{";
    std::size_t net_count = 0, selected = 0, excluded = 0;
    for (const auto& [name, row] : report.nets) {
        if (net_count++) o << ',';
        selected += row.targets.size();
        excluded += row.do_not_probe;
        o << json_escape(name) << ":{\"do_not_probe\":" << row.do_not_probe << ",\"targets\":";
        write_probes(o, row.targets);
        o << ",\"pitch_conflicts\":";
        write_probes(o, row.pitch_conflicts);
        o << ",\"unknown_mask\":";
        write_probes(o, row.unknown_mask);
        if (!p.probes.empty()) {
            o << ",\"off_grid\":";
            write_probes(o, row.off_grid);
            o << ",\"in_keepout\":";
            write_probes(o, row.in_keepout);
            o << ",\"shadowed\":";
            write_probes(o, row.shadowed);
        }
        o << '}';
    }
    o << "},\"net_count\":" << net_count << ",\"nets_with_access\":" << report.nets_with_access()
      << ",\"excluded_nets\":" << excluded << ",\"target_count\":" << selected << ",\"no_access\":";
    write_string_array_json(o, report.no_access);
    o << ",\"unknown_height\":";
    write_string_array_json(o, report.unknown_height);
    o << ",\"missing_body_outline\":";
    write_string_array_json(o, report.missing_body_outline);
    o << '}';
    return o.str();
}

std::string format_dft_coverage_json(const DftCoverageReport& r) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::boolalpha << "{\"revision\":" << json_escape(r.revision)
      << ",\"required\":" << r.faults.size() << ",\"covered\":" << r.covered << ",\"uncovered_nets\":";
    write_string_array_json(o, r.uncovered_nets);
    o << ",\"fixtures\":{";
    for (const auto& [method, access] : r.fixtures) {
        if (method != r.fixtures.begin()->first) o << ',';
        o << json_escape(method) << ':' << format_test_access_json(access);
    }
    o << "},\"entities\":{";
    for (const auto& [ref, entity] : r.entities) {
        if (ref != r.entities.begin()->first) o << ',';
        o << json_escape(ref) << ':' << json_escape(entity);
    }
    o << "},\"unknown_bsdl\":";
    write_string_array_json(o, r.unknown_bsdl);
    o << ",\"endpoints\":[";
    for (const auto& pin : r.endpoints) {
        if (&pin != &r.endpoints.front()) o << ',';
        o << "{\"ref\":" << json_escape(pin.ref) << ",\"pin\":" << json_escape(pin.pin)
          << ",\"net\":" << json_escape(pin.net) << ",\"control\":" << pin.access.control
          << ",\"observe\":" << pin.access.observe << '}';
    }
    o << "],\"faults\":[";
    for (const auto& f : r.faults) {
        if (&f != &r.faults.front()) o << ',';
        o << "{\"ref\":" << json_escape(f.ref) << ",\"net\":" << json_escape(f.net)
          << ",\"fault\":" << json_escape(f.fault) << ",\"covered\":" << f.covered << ",\"checks\":[";
        for (const auto& check : f.checks) {
            if (&check != &f.checks.front()) o << ',';
            o << "{\"method\":" << json_escape(check.method) << ",\"stimulus\":" << json_escape(check.stimulus)
              << ",\"observation\":" << json_escape(check.observation) << ",\"limit\":" << json_escape(check.limit)
              << ",\"status\":" << json_escape(check.status) << ",\"result\":";
            if (const auto& result = check.result)
                o << "{\"revision\":" << json_escape(result->revision)
                  << ",\"evidence_id\":" << json_escape(result->evidence_id)
                  << ",\"detected\":" << result->detected << '}';
            else o << "null";
            o << '}';
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string format_tool_access_json(const ToolAccessReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(17) << "{\"side\":" << json_escape(report.side)
      << ",\"status\":" << json_escape(report.status) << ",\"findings\":[";
    bool first = true;
    for (const auto& f : report.findings) {
        if (!first) o << ',';
        first = false;
        o << "{\"code\":" << json_escape(tool_access_code_name(f.issue))
          << ",\"target\":" << json_escape(f.target);
        if (f.gap_um)
            o << ",\"blocker\":" << json_escape(f.blocker) << ",\"gap_um\":" << *f.gap_um
              << ",\"required_um\":" << f.required_um;
        o << '}';
    }
    o << "],\"cycle\":";
    write_string_array_json(o, report.cycle);
    o << ",\"order\":";
    write_string_array_json(o, report.order);
    o << '}';
    return o.str();
}

std::string format_assembly_variant_json(const AssemblyVariantReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::boolalpha << "{\"variant\":" << json_escape(report.variant)
      << ",\"revision\":" << json_escape(report.revision)
      << ",\"board_sha256\":" << json_escape(report.board_sha256)
      << ",\"project_sha256\":" << json_escape(report.project_sha256)
      << ",\"bom_sha256\":" << json_escape(report.bom_sha256)
      << ",\"export_options\":{\"exclude_dnp\":" << report.exclude_dnp
      << ",\"ref_delimiter\":\",\",\"ref_range_delimiter\":\"-\"},\"parts\":[";
    bool first = true;
    for (const auto& p : report.parts) {
        if (!first) o << ',';
        first = false;
        o << "{\"object_id\":" << json_escape(p.object_id)
          << ",\"uuid\":" << json_escape(p.uuid) << ",\"path\":" << json_escape(p.path)
          << ",\"reference\":" << json_escape(p.reference) << ",\"package\":" << json_escape(p.package)
          << ",\"value\":" << json_escape(p.value) << ",\"mpn\":" << json_escape(p.mpn)
          << ",\"dnp\":" << p.dnp << ",\"fitted\":" << !p.dnp
          << ",\"exclude_from_bom\":" << p.exclude_from_bom
          << ",\"exclude_from_pos_files\":" << p.exclude_from_pos_files
          << ",\"in_bom\":" << p.in_bom << ",\"in_position_file\":" << p.in_position_file
          << ",\"bom_reason\":" << json_escape(p.bom_reason)
          << ",\"position_reason\":" << json_escape(p.position_reason)
          << ",\"status\":" << json_escape(p.status)
          << ",\"sources\":{\"reference\":" << json_escape(p.reference_source)
          << ",\"package\":" << json_escape(p.package_source)
          << ",\"value\":" << json_escape(p.value_source)
          << ",\"mpn\":" << json_escape(p.mpn_source) << ",\"dnp\":" << json_escape(p.dnp_source)
          << ",\"exclude_from_bom\":" << json_escape(p.bom_source)
          << ",\"exclude_from_pos_files\":" << json_escape(p.position_source) << "}}";
    }
    o << "],\"findings\":[";
    first = true;
    for (const auto& f : report.findings) {
        if (!first) o << ',';
        first = false;
        o << "{\"code\":" << json_escape(assembly_issue_code_name(f.issue))
          << ",\"object_id\":" << json_escape(f.object_id) << ",\"reference\":" << json_escape(f.reference)
          << ",\"row\":" << f.row << ",\"message\":" << json_escape(f.message) << '}';
    }
    o << "]}";
    return o.str();
}

std::string format_nozzle_pickup_json(const NozzlePickupReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(17) << "{\"status\":" << json_escape(report.status)
      << ",\"reason\":" << json_escape(report.reason)
      << ",\"variant\":" << json_escape(report.variant)
      << ",\"position_profile\":" << json_escape(report.position_profile)
      << ",\"csv_sha256\":" << json_escape(report.csv_sha256)
      << ",\"profiles_sha256\":" << json_escape(report.profiles_sha256) << ",\"findings\":[";
    auto point = [&](const std::optional<Vec2>& p) {
        if (p) o << '[' << p->x << ',' << p->y << ']';
        else o << "null";
    };
    bool first = true;
    for (const auto& f : report.findings) {
        if (!first) o << ',';
        first = false;
        o << "{\"reference\":" << json_escape(f.reference) << ",\"object_id\":" << json_escape(f.object_id)
          << ",\"package\":" << json_escape(f.package) << ",\"row\":" << f.row
          << ",\"status\":" << json_escape(f.status) << ",\"reason\":" << json_escape(f.reason)
          << ",\"pickup_um\":";
        point(f.pickup_um);
        o << ",\"pad_center_um\":";
        point(f.pad_center_um);
        o << ",\"margin_um\":";
        if (f.margin_um) o << *f.margin_um;
        else o << "null";
        o << '}';
    }
    o << "]}";
    return o.str();
}

std::string format_pick_and_place_json(const PickAndPlaceReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"status\":" << json_escape(report.status)
      << ",\"profile\":" << json_escape(report.profile)
      << ",\"csv_sha256\":" << json_escape(report.csv_sha256);
    if (!report.orientations_sha256.empty())
        o << ",\"orientations_sha256\":" << json_escape(report.orientations_sha256)
          << ",\"assembler\":" << json_escape(report.assembler);
    o << ",\"expected\":" << report.expected << ",\"matched\":" << report.matched
      << ",\"findings\":[";
    bool first = true;
    for (const auto& f : report.findings) {
        if (!first) o << ',';
        first = false;
        o << "{\"code\":" << json_escape(position_issue_code_name(f.issue))
          << ",\"reference\":" << json_escape(f.reference) << ",\"row\":" << f.row
          << ",\"object_id\":" << json_escape(f.object_id) << ",\"message\":" << json_escape(f.message)
          << ",\"error\":" << json_opt_num(f.error, 1, 10) << ",\"limit\":" << json_opt_num(f.limit, 1, 10)
          << ",\"units\":" << json_escape(f.units) << '}';
    }
    o << "]}";
    return o.str();
}

std::string format_unified_audit_json(const UnifiedAuditResult& res) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    const auto imp_devs = sorted_impedance_deviations(res.board_audit.si.impedance_deviations);
    const auto ref_splits = sorted_reference_splits(res.board_audit.si.reference_splits);
    const auto ret_vias = sorted_return_vias(res.board_audit.si.return_via_findings);
    const auto imp_unavail = sorted_strings(res.board_audit.si.impedance_unavailable_reasons);
    const auto hy_findings = sorted_hygiene_findings(res.board_audit.hygiene.findings);
    const auto fab_viols = sorted_fab_violations(res.fab_drills.violations);
    const auto dc_findings = sorted_decoupling_findings(res.decoupling.findings);
    const auto dc_ground = sorted_strings(res.decoupling.identified_ground_nets);
    const auto dc_supply = sorted_strings(res.decoupling.identified_supply_nets);

    o << "{\n";
    o << "  \"antipad_sliver_audit\": "
      << format_antipad_sliver_audit_json(res.board_audit.antipad_sliver, 2) << ",\n";
    if (res.board_audit.pick_and_place)
        o << "  \"pick_and_place\": " << format_pick_and_place_json(*res.board_audit.pick_and_place) << ",\n";
    if (res.board_audit.panel)
        o << "  \"panel\": " << format_panel_audit_json(*res.board_audit.panel) << ",\n";
    if (res.board_audit.regulator_feedback)
        o << "  \"regulator_feedback\": " << format_regulator_feedback_json(*res.board_audit.regulator_feedback) << ",\n";
    if (res.board_audit.tool_access)
        o << "  \"tool_access\": " << format_tool_access_json(*res.board_audit.tool_access) << ",\n";
    if (res.board_audit.assembly_variant)
        o << "  \"assembly_variant\": " << format_assembly_variant_json(*res.board_audit.assembly_variant) << ",\n";
    o << "  \"passive_entry\": " << format_passive_entry_json(res.board_audit.passive_entry) << ",\n";
    o << "  \"assembly_placement\": "
      << format_assembly_placement_audit_json(res.board_audit.assembly_placement) << ",\n";
    o << "  \"board_name\": " << json_escape(res.board_name) << ",\n";
    if (!res.pour_connections.empty())
        o << "  \"pour_connections\": " << pour_connections_json(res.pour_connections) << ",\n";
    o << "  \"commutation_loop_audit\": "
      << format_commutation_loop_audit_json(res.board_audit.commutation_loops, 2) << ",\n";
    if (res.board_audit.dft_coverage)
        o << "  \"dft_coverage\": " << format_dft_coverage_json(*res.board_audit.dft_coverage) << ",\n";
    if (res.board_audit.test_access)
        o << "  \"test_access\": " << format_test_access_json(*res.board_audit.test_access) << ",\n";
    if (!res.board_audit.connector_mating.findings.empty()) {
        o << "  \"connector_mating\": " << format_connector_mating_json(res.board_audit.connector_mating) << ",\n";
    }
    o << "  \"emc_audit\": "
      << format_emc_audit_json(res.board_audit.emc, 2) << ",\n";

    // decoupling_review
    o << "  \"decoupling_review\": {\n";
    o << "    \"active_ics_checked\": " << res.decoupling.active_ics_checked << ",\n";
    o << "    \"coupled_ic_supply_pins\": " << res.decoupling.coupled_ic_supply_pins << ",\n";
    o << "    \"decoupling_caps_found\": " << res.decoupling.decoupling_caps_found << ",\n";
    o << "    \"distant_decoupling_findings\": " << res.decoupling.distant_decoupling_findings << ",\n";
    o << "    \"findings\": [";
    for (std::size_t i = 0; i < dc_findings.size(); ++i) {
        const auto& f = dc_findings[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"distance_basis\":" << json_escape(f.distance_basis) << ","
          << "\"euclidean_distance_mm\":" << json_opt_num(f.euclidean_distance_um, 0.001, 4) << ","
          << "\"ic_ref\":" << json_escape(f.ic_ref) << ","
          << "\"kind\":" << json_escape(decoupling_issue_kind_name(f.kind)) << ","
          << "\"message\":" << json_escape(f.message) << ","
          << "\"nearest_cap_ground_net\":" << json_escape(f.nearest_cap_ground_net) << ","
          << "\"nearest_cap_ref\":" << json_escape(f.nearest_cap_ref) << ","
          << "\"net_name\":" << json_escape(f.net_name) << ","
          << "\"pin_function\":" << json_escape(f.pin_function) << ","
          << "\"pin_number\":" << json_escape(f.pin_number) << ","
          << "\"pin_position_mm\":[" << json_num(f.pin_pos_um.x / 1000.0, 4) << ","
          << json_num(f.pin_pos_um.y / 1000.0, 4) << "],"
          << "\"routed_distance_mm\":" << json_opt_num(f.routed_distance_um, 0.001, 4) << ","
          << "\"rule_id\":" << json_escape(f.rule_id) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"threshold_mm\":" << json_num(f.threshold_um / 1000.0, 4)
          << "}";
    }
    if (!dc_findings.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"identified_ground_nets\": ";
    write_string_array_json(o, dc_ground);
    o << ",\n";
    o << "    \"identified_supply_nets\": ";
    write_string_array_json(o, dc_supply);
    o << ",\n";
    o << "    \"max_distance_mm\": " << json_num(res.decoupling.options.max_distance_mm, 4) << ",\n";
    o << "    \"passed\": " << (res.decoupling.passed() ? "true" : "false") << ",\n";
    o << "    \"total_ic_supply_pins_checked\": " << res.decoupling.total_ic_supply_pins_checked << ",\n";
    o << "    \"uncoupled_rail_findings\": " << res.decoupling.uncoupled_rail_findings << "\n";
    o << "  },\n";

    o << "  \"drill_aspect\": " << format_drill_aspect_json(res.fab_drills) << ",\n";
    o << "  \"fab_profile\": " << format_fab_profile_audit_json(res.board_audit.fab_profile) << ",\n";
    if (res.board_audit.fab_weight_mask)
        o << "  \"fab_weight_mask\": " << format_fab_weight_mask_json(*res.board_audit.fab_weight_mask, json_escape) << ",\n";
    o << "  \"inside_corners\": " << format_inside_corners_json(res.board_audit.inside_corners) << ",\n";
    o << "  \"open_pins\": " << format_open_pins_json(res.board_audit.open_pins) << ",\n";
    o << "  \"parallel_runs\": " << format_parallel_runs_json(res.board_audit.parallel_runs) << ",\n";
    o << "  \"xsignals\": " << format_xsignal_audit_json(res.board_audit.xsignals) << ",\n";

    // fab_drills
    o << "  \"fab_drills\": {\n";
    o << "    \"max_drill_mm\": " << json_num(res.fab_drills.options.max_drill_um / 1000.0, 4) << ",\n";
    o << "    \"min_drill_mm\": " << json_num(res.fab_drills.options.min_drill_um / 1000.0, 4) << ",\n";
    o << "    \"npth_pad_drills_checked\": " << res.fab_drills.npth_pad_drills_checked << ",\n";
    o << "    \"observed_max_drill_mm\": " << json_num(res.fab_drills.observed_max_drill_um / 1000.0, 4) << ",\n";
    o << "    \"observed_min_drill_mm\": " << json_num(res.fab_drills.observed_min_drill_um / 1000.0, 4) << ",\n";
    o << "    \"passed\": " << (res.fab_drills.passed() ? "true" : "false") << ",\n";
    o << "    \"pth_pad_drills_checked\": " << res.fab_drills.pth_pad_drills_checked << ",\n";
    o << "    \"total_drills_checked\": " << res.fab_drills.total_drills_checked << ",\n";
    o << "    \"via_drills_checked\": " << res.fab_drills.via_drills_checked << ",\n";
    o << "    \"violations\": [";
    for (std::size_t i = 0; i < fab_viols.size(); ++i) {
        const auto& v = fab_viols[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"drill_mm\":" << json_num(v.drill_um / 1000.0, 4) << ","
          << "\"drill_secondary_mm\":" << json_num(v.drill_secondary_um / 1000.0, 4) << ","
          << "\"entity_kind\":" << json_escape(drill_entity_kind_name(v.entity_kind)) << ","
          << "\"footprint_ref\":" << json_escape(v.footprint_ref) << ","
          << "\"limit_kind\":" << json_escape(drill_limit_kind_name(v.limit_kind)) << ","
          << "\"limit_mm\":" << json_num(v.limit_um / 1000.0, 4) << ","
          << "\"message\":" << json_escape(v.message) << ","
          << "\"net_name\":" << json_escape(v.net_name) << ","
          << "\"pad_number\":" << json_escape(v.pad_number) << ","
          << "\"position_mm\":[" << json_num(v.position_um.x / 1000.0, 4) << ","
          << json_num(v.position_um.y / 1000.0, 4) << "],"
          << "\"rule_id\":" << json_escape(v.rule_id) << ","
          << "\"severity\":" << json_escape(v.severity)
          << "}";
    }
    if (!fab_viols.empty()) o << "\n    ";
    o << "]\n";
    o << "  },\n";

    o << "  \"finding_order\": " << format_finding_order_json(res.finding_order) << ",\n";
    if (res.rule_waivers) o << "  \"rule_waivers\": " << res.rule_waivers->to_json() << ",\n";
    // finding_witnesses (Item 170 object-linked locations + electrical-intent obligations)
    o << "  \"finding_witnesses\": " << format_finding_witness_bundle_json(res.finding_witnesses) << ",\n";

    // gate_history
    o << "  \"gate_history\": [";
    for (std::size_t i = 0; i < res.gate_history.size(); ++i) {
        const auto& g = res.gate_history[i];
        if (i) o << ",";
        o << "\n    {"
          << "\"accepted\":" << (g.accepted ? "true" : "false") << ","
          << "\"after\":";
        write_grade_json(o, g.after);
        o << ",\"before\":";
        write_grade_json(o, g.before);
        o << ",\"reason\":" << json_escape(g.reason) << ","
          << "\"rolled_back\":" << (g.rolled_back ? "true" : "false") << ","
          << "\"step_name\":" << json_escape(g.step_name)
          << "}";
    }
    if (!res.gate_history.empty()) o << "\n  ";
    o << "],\n";

    // hygiene
    const auto& hc = res.board_audit.hygiene.counts;
    o << "  \"hygiene\": {\n";
    o << "    \"counts\": {"
      << "\"acute_acid_traps\":" << hc.acute_acid_traps << ","
      << "\"awkward_pad_entries\":" << hc.awkward_pad_entries << ","
      << "\"dangling_vias\":" << hc.dangling_vias << ","
      << "\"long_off_grid_segments\":" << hc.long_off_grid_segments << ","
      << "\"mounting_hole_hazards\":" << hc.mounting_hole_hazards << ","
      << "\"orphan_stubs\":" << hc.orphan_stubs << ","
      << "\"redundant_loops\":" << hc.redundant_loops << ","
      << "\"pour_intrusions\":" << hc.pour_intrusions << ","
      << "\"silkscreen_hazards\":" << hc.silkscreen_hazards << ","
      << "\"soft_sliver_joints\":" << hc.soft_sliver_joints << ","
      << "\"solder_mask_hazards\":" << hc.solder_mask_hazards << ","
      << "\"total\":" << hc.total()
      << "},\n";
    o << "    \"board_id\": {"
      << "\"title\":" << json_escape(res.board_audit.hygiene.board_id.title) << ","
      << "\"revision\":" << json_escape(res.board_audit.hygiene.board_id.revision) << ","
      << "\"title_readable\":" << (res.board_audit.hygiene.board_id.title_readable ? "true" : "false") << ","
      << "\"revision_readable\":" << (res.board_audit.hygiene.board_id.revision_readable ? "true" : "false") << ","
      << "\"summary\":" << json_escape(res.board_audit.hygiene.board_id.summary)
      << "},\n";
    o << "    \"pours\": " << format_pour_audit_json(res.board_audit.hygiene.pours) << ",\n";
    o << "    \"findings\": [";
    for (std::size_t i = 0; i < hy_findings.size(); ++i) {
        const auto& f = hy_findings[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"kind\":" << json_escape(hygiene_kind_name(f.kind)) << ","
          << "\"layer\":" << json_escape(f.layer) << ","
          << "\"measured_value\":" << json_opt_num(f.measured_value, 1.0, 3) << ","
          << "\"net\":" << json_escape(f.net_name) << ","
          << "\"pos_mm\":[" << json_num(f.pos_um.x / 1000.0, 4) << ","
          << json_num(f.pos_um.y / 1000.0, 4) << "],"
          << "\"reason\":" << json_escape(f.reason) << ","
          << "\"reference\":" << (f.reference.empty() ? "null" : json_escape(f.reference)) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"threshold_value\":" << json_opt_num(f.threshold_value, 1.0, 3)
          << "}";
    }
    if (!hy_findings.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"repair\": ";
    if (!res.hygiene_repair) {
        o << "null\n";
    } else {
        const auto& hr = *res.hygiene_repair;
        o << "{"
          << "\"connectivity_preserved\":" << (hr.connectivity_preserved ? "true" : "false") << ","
          << "\"notes\":";
        write_string_array_json(o, hr.notes);
        o << ","
          << "\"refusal_reason\":" << (hr.refusal_reason.empty() ? "null" : json_escape(hr.refusal_reason)) << ","
          << "\"refused\":" << (hr.refused ? "true" : "false") << ","
          << "\"removed_dangling_vias\":" << hr.removed_dangling_vias << ","
          << "\"removed_stub_segments\":" << hr.removed_stub_segments << ","
          << "\"rolled_back_for_connectivity\":" << hr.rolled_back_for_connectivity << ","
          << "\"skipped_locked_elements\":" << hr.skipped_locked_elements
          << "}\n";
    }
    o << "  },\n";

    if (!res.board_audit.diff_channels.empty())
        o << "  \"diff_channels\": " << format_diff_channels_array_json(res.board_audit.diff_channels) << ",\n";
    if (!res.board_audit.protection_checks.empty())
        o << "  \"protection_checks\": " << format_protection_checks_json(res.board_audit.protection_checks) << ",\n";
    if (res.board_audit.ground_joins.active())
        o << "  \"ground_joins\": " << format_ground_joins_json(res.board_audit.ground_joins) << ",\n";
    if (!res.board_audit.placement_rules.empty())
        o << "  \"placement_rules\": " << format_placement_rules_json(res.board_audit.placement_rules) << ",\n";
    if (!res.board_audit.placement_intent.empty())
        o << "  \"placement_intent\": " << format_placement_audit_json(res.board_audit.placement_intent) << ",\n";
    o << "  \"copper_density\": " << format_density_json(res.board_audit.copper_density, json_escape) << ",\n";
    if (!res.board_audit.net_bounds.empty())
        o << "  \"net_bounds\": " << format_net_bounds_json(res.board_audit.net_bounds) << ",\n";
    if (!res.board_audit.insulation.empty())
        o << "  \"insulation\": " << format_insulation_json(res.board_audit.insulation) << ",\n";
    if (!res.board_audit.copper_overlap.empty())
        o << "  \"copper_overlap\": " << format_copper_overlap_json(res.board_audit.copper_overlap) << ",\n";
    if (!res.board_audit.vmin_signoff.empty())
        o << "  \"vmin_signoff\": " << format_vmin_signoff_list_json(res.board_audit.vmin_signoff) << ",\n";
    if (res.board_audit.passive_ratings)
        o << "  \"passive_ratings\": " << format_passive_ratings_json(*res.board_audit.passive_ratings) << ",\n";
    if (res.board_audit.pdn_cavity)
        o << "  \"pdn_cavity\": " << format_pdn_cavity_json(*res.board_audit.pdn_cavity) << ",\n";
    if (res.board_audit.pdn_impedance)
        o << "  \"pdn_impedance\": " << format_pdn_impedance_json(*res.board_audit.pdn_impedance) << ",\n";
    if (!res.board_audit.vmin_signoff.empty()) {
        o << "  \"via_currents\": [";
        for (std::size_t i = 0; i < res.board_audit.vmin_signoff.size(); ++i) {
            const auto& vc = res.board_audit.vmin_signoff[i];
            o << (i ? "," : "") << "{\"case\":" << json_escape(vc.name)
              << ",\"nets\":" << format_via_current_list_json(vc.via_currents) << "}";
        }
        o << "],\n";
    }
    if (res.kicad_rules) o << "  \"kicad_rules\": " << res.kicad_rules->to_json() << ",\n";
    if (!res.board_audit.sense_tap_audit.empty())
        o << "  \"sense_tap_audit\": " << format_sense_tap_audit_json(res.board_audit.sense_tap_audit) << ",\n";
    o << "  \"pcb_modified\": " << (res.pcb_modified ? "true" : "false") << ",\n";
    o << "  \"read_only\": " << (res.read_only ? "true" : "false") << ",\n";
    if (res.board_audit.rule_coverage)
        o << "  \"rule_coverage\": " << format_rule_coverage_json(*res.board_audit.rule_coverage) << ",\n";
    o << "  \"schema_version\": " << res.schema_version << ",\n";

    o << "  \"semantic_silkscreen\": "
      << format_semantic_silkscreen_json(res.board_audit.semantic_silkscreen) << ",\n";

    o << "  \"signal_boundaries\": "
      << format_signal_boundary_audit_json(res.board_audit.signal_boundaries) << ",\n";

    // signal_integrity
    o << "  \"signal_integrity\": {\n";
    if (res.board_audit.si.routed)
        o << "    \"routed\": " << format_si_json(*res.board_audit.si.routed) << ",\n";
    o << "    \"audited_net_count\": " << res.board_audit.si.audited_net_count << ",\n";
    o << "    \"audited_segment_count\": " << res.board_audit.si.audited_segment_count << ",\n";
    o << "    \"audited_transition_count\": " << res.board_audit.si.audited_transition_count << ",\n";
    o << "    \"check_impedance\": " << json_escape(check_status_name(res.board_audit.si.check_impedance)) << ",\n";
    o << "    \"check_reference_planes\": "
      << json_escape(check_status_name(res.board_audit.si.check_reference_planes)) << ",\n";
    o << "    \"check_return_vias\": "
      << json_escape(check_status_name(res.board_audit.si.check_return_vias)) << ",\n";
    o << "    \"check_gate_loops\": "
      << json_escape(check_status_name(res.board_audit.si.check_gate_loops)) << ",\n";
    o << "    \"impedance_deviations\": [";
    for (std::size_t i = 0; i < imp_devs.size(); ++i) {
        const auto& d = imp_devs[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"deviation_ohm\":" << json_num(d.deviation_ohm, 3) << ","
          << "\"end_mm\":[" << json_num(d.end_um.x / 1000.0, 4) << "," << json_num(d.end_um.y / 1000.0, 4) << "],"
          << "\"equation_id\":" << json_escape(d.equation_id) << ","
          << "\"gap_um\":" << json_opt_num(d.gap_um, 1.0, 2) << ","
          << "\"is_differential\":" << (d.is_differential ? "true" : "false") << ","
          << "\"layer\":" << json_escape(d.layer) << ","
          << "\"mate_net\":" << json_escape(d.mate_net) << ","
          << "\"measured_ohm\":" << json_num(d.measured_ohm, 3) << ","
          << "\"net\":" << json_escape(d.net_name) << ","
          << "\"reason\":" << json_escape(d.reason) << ","
          << "\"start_mm\":[" << json_num(d.start_um.x / 1000.0, 4) << "," << json_num(d.start_um.y / 1000.0, 4) << "],"
          << "\"target_ohm\":" << json_num(d.target_ohm, 3) << ","
          << "\"tolerance_ohm\":" << json_num(d.tolerance_ohm, 3) << ","
          << "\"topology\":" << json_escape(impedance_topology_name(d.topology)) << ","
          << "\"width_um\":" << json_num(d.width_um, 2)
          << "}";
    }
    if (!imp_devs.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"impedance_unavailable_reasons\": ";
    write_string_array_json(o, imp_unavail);
    o << ",\n";
    o << "    \"reference_splits\": [";
    for (std::size_t i = 0; i < ref_splits.size(); ++i) {
        const auto& s = ref_splits[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"end_mm\":[" << json_num(s.end_um.x / 1000.0, 4) << "," << json_num(s.end_um.y / 1000.0, 4) << "],"
          << "\"gap_length_mm\":" << json_num(s.gap_length_um / 1000.0, 4) << ","
          << "\"kind\":" << json_escape(reference_split_kind_name(s.kind)) << ","
          << "\"net\":" << json_escape(s.net_name) << ","
          << "\"reason\":" << json_escape(s.reason) << ","
          << "\"ref_net_after\":" << json_escape(s.ref_net_after) << ","
          << "\"ref_net_before\":" << json_escape(s.ref_net_before) << ","
          << "\"reference_layer\":" << json_escape(s.reference_layer) << ","
          << "\"signal_layer\":" << json_escape(s.signal_layer) << ","
          << "\"start_mm\":[" << json_num(s.start_um.x / 1000.0, 4) << "," << json_num(s.start_um.y / 1000.0, 4) << "]"
          << "}";
    }
    if (!ref_splits.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"reference_transitions\": " << format_reference_transitions_json(res.board_audit.si) << ",\n";
    if (!res.board_audit.si.pad_cutouts.empty())
        o << "    \"pad_cutouts\": " << format_pad_cutouts_json(res.board_audit.si.pad_cutouts, json_escape) << ",\n";
    o << "    \"gate_loops\": " << format_gate_loop_summaries_json(res.board_audit.si.gate_loops) << ",\n";
    o << "    \"gate_loop_hazards\": " << format_gate_loop_hazards_json(res.board_audit.si.gate_loop_hazards) << ",\n";
    o << "    \"return_via_findings\": [";
    for (std::size_t i = 0; i < ret_vias.size(); ++i) {
        const auto& r = ret_vias[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"from_layer\":" << json_escape(r.from_layer) << ","
          << "\"from_ref_layer\":" << json_escape(r.from_ref_layer) << ","
          << "\"max_allowed_mm\":" << json_num(r.max_allowed_um / 1000.0, 4) << ","
          << "\"nearest_return_via_mm\":" << json_opt_num(r.nearest_return_via_um, 0.001, 4) << ","
          << "\"net\":" << json_escape(r.net_name) << ","
          << "\"pos_mm\":[" << json_num(r.via_pos_um.x / 1000.0, 4) << "," << json_num(r.via_pos_um.y / 1000.0, 4) << "],"
          << "\"reason\":" << json_escape(r.reason) << ","
          << "\"to_layer\":" << json_escape(r.to_layer) << ","
          << "\"to_ref_layer\":" << json_escape(r.to_ref_layer)
          << "}";
    }
    if (!ret_vias.empty()) o << "\n    ";
    o << "]\n";
    o << "  },\n";

    o << "  \"via_stubs\": " << format_via_stubs_json(res.board_audit.via_stubs) << ",\n";
    // stackup_impedances
    o << "  \"stackup_impedances\": [";
    for (std::size_t i = 0; i < res.board_audit.stackup_impedances.size(); ++i) {
        const auto& s = res.board_audit.stackup_impedances[i];
        const auto mf = sorted_strings(s.missing_fields);
        if (i) o << ",";
        o << "\n    {"
          << "\"differential\":";
        if (s.differential) write_inverse_json(o, *s.differential);
        else o << "null";
        o << ",\"layer\":" << json_escape(s.layer)
          << ",\"missing_fields\":";
        write_string_array_json(o, mf);
        o << ",\"refusal_reason\":" << (s.refusal_reason.empty() ? "null" : json_escape(s.refusal_reason))
          << ",\"single_ended\":";
        if (s.single_ended) write_inverse_json(o, *s.single_ended);
        else o << "null";
        o << ",\"stackup_ready\":" << (s.stackup_ready ? "true" : "false")
          << ",\"topology\":" << json_escape(impedance_topology_name(s.topology))
          << "}";
    }
    if (!res.board_audit.stackup_impedances.empty()) o << "\n  ";
    o << "],\n";

    // teardrops
    o << "  \"teardrops\": ";
    if (!res.teardrops) {
        o << "null,\n";
    } else {
        const auto& td = *res.teardrops;
        const auto gen = sorted_generated_teardrops(td.generated);
        const auto skp = sorted_skipped_teardrops(td.skipped);
        o << "{\n";
        o << "    \"generated\": [";
        for (std::size_t i = 0; i < gen.size(); ++i) {
            const auto& g = gen[i];
            if (i) o << ",";
            o << "\n      {"
              << "\"anchor_kind\":" << json_escape(teardrop_anchor_kind_name(g.anchor_kind)) << ","
              << "\"anchor_mm\":[" << json_num(g.anchor_pos_um.x / 1000.0, 4) << ","
              << json_num(g.anchor_pos_um.y / 1000.0, 4) << "],"
              << "\"base_width_mm\":" << json_num(g.base_width_um / 1000.0, 4) << ","
              << "\"curved\":" << (g.curved ? "true" : "false") << ","
              << "\"footprint_ref\":" << json_escape(g.footprint_ref) << ","
              << "\"layer\":" << json_escape(g.layer) << ","
              << "\"length_mm\":" << json_num(g.length_um / 1000.0, 4) << ","
              << "\"net_name\":" << json_escape(g.net_name) << ","
              << "\"pad_number\":" << json_escape(g.pad_number) << ","
              << "\"used_two_segments\":" << (g.used_two_segments ? "true" : "false") << ","
              << "\"zone_uuid\":" << json_escape(g.zone_uuid)
              << "}";
        }
        if (!gen.empty()) o << "\n    ";
        o << "],\n";
        o << "    \"junctions_evaluated\": " << td.junctions_evaluated << ",\n";
        o << "    \"pad_param_blocks_updated\": " << td.pad_param_blocks_updated << ",\n";
        o << "    \"pad_teardrops_generated\": " << td.pad_teardrops_generated << ",\n";
        o << "    \"skipped\": [";
        for (std::size_t i = 0; i < skp.size(); ++i) {
            const auto& s = skp[i];
            if (i) o << ",";
            o << "\n      {"
              << "\"anchor_kind\":" << json_escape(teardrop_anchor_kind_name(s.anchor_kind)) << ","
              << "\"detail\":" << json_escape(s.detail) << ","
              << "\"footprint_ref\":" << json_escape(s.footprint_ref) << ","
              << "\"layer\":" << json_escape(s.layer) << ","
              << "\"net_name\":" << json_escape(s.net_name) << ","
              << "\"observed_clearance_mm\":" << json_num(s.observed_clearance_um / 1000.0, 4) << ","
              << "\"pad_number\":" << json_escape(s.pad_number) << ","
              << "\"reason\":" << json_escape(teardrop_skip_reason_name(s.reason)) << ","
              << "\"required_clearance_mm\":" << json_num(s.required_clearance_um / 1000.0, 4)
              << "}";
        }
        if (!skp.empty()) o << "\n    ";
        o << "],\n";
        o << "    \"skipped_by_filter_ratio\": " << td.skipped_by_filter_ratio << ",\n";
        o << "    \"skipped_disabled\": " << td.skipped_disabled << ",\n";
        o << "    \"skipped_existing\": " << td.skipped_existing << ",\n";
        o << "    \"skipped_for_clearance\": " << td.skipped_for_clearance << ",\n";
        o << "    \"skipped_too_short\": " << td.skipped_too_short << ",\n";
        o << "    \"teardrops_generated\": " << td.teardrops_generated << ",\n";
        o << "    \"via_param_blocks_updated\": " << td.via_param_blocks_updated << ",\n";
        o << "    \"via_teardrops_generated\": " << td.via_teardrops_generated << "\n";
        o << "  },\n";
    }

    if (!res.unread_custom_rules.empty()) {
        o << "  \"drc_violations\": " << res.drc_violations << ",\n";
        o << "  \"unread_custom_rules\": [";
        for (std::size_t i = 0; i < res.unread_custom_rules.size(); ++i) {
            const auto& u = res.unread_custom_rules[i];
            if (i) o << ",";
            o << "\n    {"
              << "\"constraint_type\":" << json_escape(u.constraint_type) << ","
              << "\"line\":" << u.line << ","
              << "\"reason\":" << json_escape(u.reason) << ","
              << "\"rule\":" << json_escape(u.rule_name)
              << "}";
        }
        o << "\n  ],\n";
    }
    o << "  \"unverified_pad_shapes\": " << (res.unverified_pad_shapes ? "true" : "false") << ",\n";

    // verdict
    const auto& v = res.verdict;
    const std::string vname = v.verdict_name.empty() ? std::string(board_verdict_name(v.verdict)) : v.verdict_name;
    o << "  \"input_board_sha256\": " << json_escape(res.input_board_sha256) << ",\n";
    o << "  \"output_board_sha256\": " << json_escape(res.output_board_sha256) << ",\n";
    o << "  \"report_meta\": {\n";
    o << "    \"benchmark_version\": " << json_escape(res.benchmark_version) << ",\n";
    o << "    \"budget\": " << json_escape(res.budget) << ",\n";
    o << "    \"checker_versions\": {";
    {
        std::size_t ci = 0;
        for (const auto& [ck, cv] : res.checker_versions) {
            if (ci++) o << ", ";
            o << json_escape(ck) << ": " << json_escape(cv);
        }
    }
    o << "},\n";
    o << "    \"commit\": " << json_escape(res.build_commit.empty() ? std::string(KR_BUILD_COMMIT) : res.build_commit)
      << ",\n";
    o << "    \"fab_profile_version\": " << json_escape(res.board_audit.fab_profile.profile.version) << ",\n";
    o << "    \"fab_profile\": " << json_escape(res.fab_profile) << "\n";
    o << "  },\n";
    o << "  \"drc_counts\": {\n";
    o << "    \"raw_violations\": " << res.drc_raw_count << ",\n";
    o << "    \"unique_affected_objects\": " << res.drc_unique_count << ",\n";
    o << "    \"critical_raw\": " << res.drc_critical_count << ",\n";
    o << "    \"advisory_raw\": " << res.drc_advisory_count << "\n";
    o << "  },\n";
    o << "  \"verdict\": {\n";
    o << "    \"exit_code\": " << v.exit_code << ",\n";
    o << "    \"exit_code_policy\": " << json_escape(v.exit_code_policy) << ",\n";
    o << "    \"input_board_sha256\": " << json_escape(res.input_board_sha256) << ",\n";
    o << "    \"output_board_sha256\": " << json_escape(res.output_board_sha256) << ",\n";
    o << "    \"rule_checks\": " << v.rule_checks.to_json() << ",\n";
    o << "    \"reasons\": ";
    write_string_array_json(o, v.reasons);
    o << ",\n";
    o << "    \"checks_not_run\": ";
    write_string_array_json(o, v.checks_not_run);
    o << ",\n";
    o << "    \"summary\": " << json_escape(v.summary) << ",\n";
    o << "    \"verdict\": " << json_escape(vname) << "\n";
    o << "  }\n";
    o << "}\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Public API: Self-Contained Single-File HTML5 Audit Report Renderer
// ---------------------------------------------------------------------------

std::string render_unified_audit_html(const UnifiedAuditResult& res) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    const auto imp_devs = sorted_impedance_deviations(res.board_audit.si.impedance_deviations);
    const auto ref_splits = sorted_reference_splits(res.board_audit.si.reference_splits);
    const auto ret_vias = sorted_return_vias(res.board_audit.si.return_via_findings);
    const auto imp_unavail = sorted_strings(res.board_audit.si.impedance_unavailable_reasons);
    const auto hy_findings = sorted_hygiene_findings(res.board_audit.hygiene.findings);
    const auto& ss_findings = res.board_audit.semantic_silkscreen.findings;
    const auto fab_viols = sorted_fab_violations(res.fab_drills.violations);
    const auto dc_findings = sorted_decoupling_findings(res.decoupling.findings);

    const std::string title = res.board_name.empty() ? "HyperRoute Board Audit Report"
                                                     : ("HyperRoute Audit: " + res.board_name);
    const std::string vname = res.verdict.verdict_name.empty()
                                  ? std::string(board_verdict_name(res.verdict.verdict))
                                  : res.verdict.verdict_name;

    int stackup_ready = 0;
    for (const auto& s : res.board_audit.stackup_impedances) {
        if (s.stackup_ready) ++stackup_ready;
    }
    const auto& channels = res.board_audit.diff_channels;
    std::size_t channel_findings = 0;
    for (const auto& channel : channels) {
        for (const auto& f : channel.findings) {
            if (f.severity != "info") ++channel_findings;
        }
    }
    const std::size_t si_total = imp_devs.size() + ref_splits.size() + ret_vias.size() + channel_findings;
    const int hy_total = res.board_audit.hygiene.counts.total();
    int gate_accepted = 0;
    int gate_rolled_back = 0;
    for (const auto& g : res.gate_history) {
        if (g.accepted) ++gate_accepted;
        if (g.rolled_back) ++gate_rolled_back;
    }

    o << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n"
      << "<meta charset=\"utf-8\">\n"
      << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
      << "<title>" << html_escape(title) << "</title>\n"
      << "<style>\n"
      << ":root{--bg:#f7f8fa;--card:#ffffff;--fg:#1a202c;--muted:#5a6577;--border:#dce1e8;"
      << "--head:#eef2f7;--accent:#2563eb;--ok:#126331;--ok-bg:#dcfce7;--warn:#854d0e;"
      << "--warn-bg:#fef9c3;--err:#b91c1c;--err-bg:#fee2e2;--mono:ui-monospace,SFMono-Regular,"
      << "Menlo,Consolas,monospace;}\n"
      << "@media (prefers-color-scheme:dark){:root{--bg:#0f141b;--card:#171e29;--fg:#e6edf3;"
      << "--muted:#9aa6b2;--border:#2b3646;--head:#1e2736;--accent:#60a5fa;--ok:#4ade80;"
      << "--ok-bg:#14532d;--warn:#facc15;--warn-bg:#422006;--err:#f87171;--err-bg:#450a0a;}}\n"
      << "*{box-sizing:border-box;}body{margin:0;padding:24px;background:var(--bg);color:var(--fg);"
      << "font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;line-height:1.45;}\n"
      << ".wrap{max-width:1280px;margin:0 auto;}header{display:flex;flex-wrap:wrap;gap:16px;"
      << "align-items:center;justify-content:space-between;background:var(--card);border:1px solid var(--border);"
      << "border-radius:10px;padding:18px 22px;margin-bottom:20px;}\n"
      << "h1{margin:0 0 4px 0;font-size:1.35rem;}h2{margin:26px 0 10px 0;font-size:1.05rem;"
      << "border-bottom:1px solid var(--border);padding-bottom:6px;}h3{margin:14px 0 8px 0;font-size:0.95rem;}\n"
      << ".meta{color:var(--muted);font-size:0.88rem;}.badge{display:inline-block;padding:6px 12px;"
      << "border-radius:999px;font-weight:700;font-size:0.85rem;letter-spacing:0.02em;text-transform:uppercase;}\n"
      << ".badge-clean{background:var(--ok-bg);color:var(--ok);}.badge-escalated{background:var(--warn-bg);"
      << "color:var(--warn);}.badge-incomplete{background:var(--warn-bg);color:var(--warn);}"
      << ".badge-failed{background:var(--err-bg);color:var(--err);}\n"
      << ".pill{display:inline-block;padding:2px 8px;border-radius:999px;font-size:0.78rem;font-weight:600;}\n"
      << ".pill-ok{background:var(--ok-bg);color:var(--ok);}.pill-warn{background:var(--warn-bg);color:var(--warn);}"
      << ".pill-err{background:var(--err-bg);color:var(--err);}\n"
      << ".cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(175px,1fr));gap:12px;margin-bottom:18px;}\n"
      << ".card{background:var(--card);border:1px solid var(--border);border-radius:8px;padding:12px 14px;}\n"
      << ".card .k{font-size:0.78rem;color:var(--muted);text-transform:uppercase;letter-spacing:0.04em;}\n"
      << ".card .v{font-size:1.35rem;font-weight:700;margin:4px 0 2px 0;font-family:var(--mono);}\n"
      << ".card .s{font-size:0.8rem;color:var(--muted);}\n"
      << ".panel{background:var(--card);border:1px solid var(--border);border-radius:8px;padding:14px 16px;"
      << "margin-bottom:16px;overflow-x:auto;}\n"
      << "table{width:100%;border-collapse:collapse;font-size:0.85rem;}th,td{text-align:left;"
      << "padding:7px 9px;border-bottom:1px solid var(--border);vertical-align:top;}\n"
      << "th{background:var(--head);font-weight:600;white-space:nowrap;}td.num{font-family:var(--mono);"
      << "white-space:nowrap;}code{font-family:var(--mono);font-size:0.83rem;}\n"
      << ".empty{color:var(--muted);font-style:italic;margin:6px 0;}ul{margin:6px 0;padding-left:20px;}\n"
      << "body{font-variant-numeric:tabular-nums;}summary{cursor:pointer;}\n"
      << ":focus-visible{outline:3px solid var(--accent);outline-offset:2px;}\n"
      << "@media (prefers-color-scheme: light){:root{color-scheme:light;}}\n"
      << "@media (prefers-color-scheme: dark){:root{color-scheme:dark;}}\n"
      << "@media (prefers-contrast: more){:root{--border:var(--fg);--muted:var(--fg);}}\n"
      << "@media (forced-colors: active){:root{--border:CanvasText;--accent:Highlight;}"
      << ".badge,.pill{border:1px solid CanvasText;}}\n"
      << "@media (prefers-reduced-motion: reduce){*{animation:none;transition:none;scroll-behavior:auto;}}\n"
      << "</style>\n</head>\n<body>\n<div class=\"wrap\" role=\"main\">\n";

    // Header + Verdict
    o << "<header>\n<div>\n<h1>" << html_escape(title) << "</h1>\n"
      << "<div class=\"meta\">Schema v" << res.schema_version
      << " &middot; Mode: " << (res.read_only ? "Read-only" : "Modified (gated)")
      << " &middot; Exit code: <code>" << res.verdict.exit_code << "</code></div>\n"
      << "<div class=\"meta\" role=\"status\" aria-live=\"polite\">" << html_escape(res.verdict.summary) << "</div>\n";
    if (res.verdict.rule_checks.requested != FabTier::None) {
        o << "<details><summary>Fabrication rules and selected nets</summary><pre>"
          << html_escape(res.verdict.rule_checks.to_json()) << "</pre></details>\n";
    }
    if (!res.verdict.reasons.empty()) {
        o << "<div class=\"meta\">Reasons: ";
        for (std::size_t i = 0; i < res.verdict.reasons.size(); ++i) {
            if (i) o << ", ";
            o << "<code>" << html_escape(res.verdict.reasons[i]) << "</code>";
        }
        o << "</div>\n";
    }
    o << "</div>\n<div><span class=\"badge " << verdict_badge_class(res.verdict.verdict) << "\">"
      << html_escape(vname) << "</span></div>\n</header>\n" << render_finding_order_html(res.finding_order);
    if (res.rule_waivers) {
        auto section = [&](const char* title, const auto& rows) {
            o << "<h2>" << title << "</h2><ul>";
            for (const auto& w : rows)
                o << "<li>" << html_escape(w.code) << " " << html_escape(w.target)
                  << (w.kind == "pad" ? "." + html_escape(w.pad) : "") << " ("
                  << html_escape(w.reviewer) << ") " << html_escape(w.rationale) << "</li>";
            o << "</ul>";
        };
        section("Active waivers", res.rule_waivers->active_waived);
        section("Stale waivers", res.rule_waivers->stale_waiver);
    }

    // Summary Cards
    o << "<section class=\"cards\">\n";
    o << "<div class=\"card\"><div class=\"k\">Stackup Layers</div><div class=\"v\">"
      << stackup_ready << "/" << res.board_audit.stackup_impedances.size()
      << "</div><div class=\"s\">Impedance-ready copper layers</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">SI Findings</div><div class=\"v\">"
      << si_total << "</div><div class=\"s\">Imp " << imp_devs.size()
      << " &middot; Splits " << ref_splits.size() << " &middot; RetVia " << ret_vias.size();
    if (!channels.empty()) o << " &middot; Channel findings " << channel_findings;
    o << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Hygiene Hazards</div><div class=\"v\">"
      << hy_total << "</div><div class=\"s\">Stubs " << res.board_audit.hygiene.counts.orphan_stubs
      << " &middot; Vias " << res.board_audit.hygiene.counts.dangling_vias
      << " &middot; Acid " << res.board_audit.hygiene.counts.acute_acid_traps << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Semantic Silkscreen</div><div class=\"v\">"
      << ss_findings.size() << "</div><div class=\"s\">Pin-1 "
      << (res.board_audit.semantic_silkscreen.counts.hidden_pin1_markers +
          res.board_audit.semantic_silkscreen.counts.missing_pin1_markers +
          res.board_audit.semantic_silkscreen.counts.misplaced_pin1_markers)
      << " &middot; Polarity " << res.board_audit.semantic_silkscreen.counts.polarity_label_mismatches
      << "</div></div>\n";
    o << "<div class=\"card\"><div class=\"k\">Antipad &amp; Slivers</div><div class=\"v\">"
      << res.board_audit.antipad_sliver.total_findings() << "</div><div class=\"s\">Slots "
      << res.board_audit.antipad_sliver.merged_plane_antipad_slots.size() << " &middot; Slivers "
      << res.board_audit.antipad_sliver.same_net_etch_slivers.size() << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Commutation Loops</div><div class=\"v\">"
      << res.board_audit.commutation_loops.loops.size() << "</div><div class=\"s\">Slots "
      << res.board_audit.commutation_loops.loops_with_slot_crossings << " &middot; Fwd Vias "
      << res.board_audit.commutation_loops.loops_with_pulsed_vias << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">EMC Screening</div><div class=\"v\">"
      << res.board_audit.emc.findings.size() << "</div><div class=\"s\">"
      << html_escape(emc_profile_name(res.board_audit.emc.profile)) << " &middot; Unassessed "
      << res.board_audit.emc.unassessed_count << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Fab Drill Violations</div><div class=\"v\">"
      << fab_viols.size() << "</div><div class=\"s\">" << res.fab_drills.total_drills_checked
      << " drills (" << html_num(res.fab_drills.observed_min_drill_um / 1000.0, 3) << ".."
      << html_num(res.fab_drills.observed_max_drill_um / 1000.0, 3) << " mm)</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Decoupling Findings</div><div class=\"v\">"
      << dc_findings.size() << "</div><div class=\"s\">" << res.decoupling.coupled_ic_supply_pins << "/"
      << res.decoupling.total_ic_supply_pins_checked << " pins coupled &middot; "
      << res.decoupling.decoupling_caps_found << " caps</div></div>\n";

    if (res.teardrops) {
        const int sk_total = static_cast<int>(res.teardrops->skipped.size());
        o << "<div class=\"card\"><div class=\"k\">Teardrops</div><div class=\"v\">"
          << res.teardrops->teardrops_generated << "</div><div class=\"s\">"
          << res.teardrops->pad_teardrops_generated << " pad / " << res.teardrops->via_teardrops_generated
          << " via &middot; " << sk_total << " skipped</div></div>\n";
    } else {
        o << "<div class=\"card\"><div class=\"k\">Teardrops</div><div class=\"v\">-</div>"
          << "<div class=\"s\">Not applied</div></div>\n";
    }

    o << "<div class=\"card\"><div class=\"k\">Improvement Gate</div><div class=\"v\">"
      << gate_accepted << "/" << res.gate_history.size()
      << "</div><div class=\"s\">" << gate_rolled_back << " rolled back</div></div>\n";
    o << "</section>\n";

    // 1. Improvement Gate History
    o << "<h2>Improvement Gate History</h2>\n<div class=\"panel\">\n";
    if (res.gate_history.empty()) {
        o << "<p class=\"empty\">No mutating post-route steps executed (read-only audit).</p>\n";
    } else {
        o << "<table><thead><tr><th>Step</th><th>Outcome</th><th>DRC</th><th>Unrouted</th>"
          << "<th>Objective</th><th>Wirelength (mm)</th><th>Vias</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& g : res.gate_history) {
            const char* pill = g.accepted ? "pill-ok" : (g.rolled_back ? "pill-err" : "pill-warn");
            const char* label = g.accepted ? "ACCEPTED" : (g.rolled_back ? "ROLLED BACK" : "REJECTED");
            o << "<tr><td><code>" << html_escape(g.step_name) << "</code></td>"
              << "<td><span class=\"pill " << pill << "\">" << label << "</span></td>"
              << "<td class=\"num\">" << g.before.drc_violations << " &rarr; " << g.after.drc_violations << "</td>"
              << "<td class=\"num\">" << g.before.unrouted_connections << " &rarr; " << g.after.unrouted_connections << "</td>"
              << "<td class=\"num\">" << html_num(g.before.objective_score, 3) << " &rarr; "
              << html_num(g.after.objective_score, 3) << "</td>"
              << "<td class=\"num\">" << html_num(g.before.total_wirelength_um / 1000.0, 2) << " &rarr; "
              << html_num(g.after.total_wirelength_um / 1000.0, 2) << "</td>"
              << "<td class=\"num\">" << g.before.via_count << " &rarr; " << g.after.via_count << "</td>"
              << "<td>" << html_escape(g.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    const auto& stubs = res.board_audit.via_stubs;
    o << "<h2>Longest via stubs</h2><div class=\"panel\"><p>" << html_escape(stubs.status)
      << " &middot; " << stubs.stub_count << " stubs &middot; " << stubs.exceeded.size()
      << " over limit &middot; " << stubs.attention.size() << " ends need attention &middot; "
      << stubs.unknown.size() << " vias with unknown contacts or spans</p>";
    if (stubs.status == "unknown") o << "<p>Missing or incomplete stackup.</p>";
    for (const auto& name : stubs.unmatched_classes)
        o << "<p>No via has a known assignment to class " << html_escape(name) << ".</p>";
    if (!stubs.longest.empty()) {
        o << "<table><thead><tr><th>Via</th><th>Net</th><th>End</th><th>From / to</th>"
          << "<th>Nominal (&micro;m)</th><th>Range (&micro;m)</th><th>Quarter wave (GHz)</th>"
          << "<th>Limit (&micro;m)</th><th>Result</th></tr></thead><tbody>";
        for (const auto& s : stubs.longest) {
            o << "<tr><td>" << s.via_index << "</td><td>" << html_escape(s.net) << "</td><td>"
              << html_escape(s.side) << (s.backdrilled ? " (back drill)" : "") << "</td><td>"
              << html_escape(s.contact_layer) << " / " << html_escape(s.end_layer) << "</td><td>"
              << html_num(s.length_um, 3) << "</td><td>";
            if (s.min_um && s.max_um) o << html_num(*s.min_um, 3) << " to " << html_num(*s.max_um, 3);
            else o << "unknown";
            o << "</td><td>" << (s.quarter_wave_ghz ? html_num(*s.quarter_wave_ghz, 4) : "unknown")
              << "</td><td>" << html_opt_num(s.limit_um, 1, 3) << "</td><td>" << html_escape(s.comparison)
              << (s.contact_at_risk ? " (contact at risk)" : "") << "</td></tr>";
        }
        o << "</tbody></table>";
    }
    o << "</div>\n";

    // 2. Stackup Impedance Table
    o << "<h2>Per-Layer Stackup Impedance</h2>\n<div class=\"panel\">\n";
    if (res.board_audit.stackup_impedances.empty()) {
        o << "<p class=\"empty\">No stackup layer entries reported.</p>\n";
    } else {
        o << "<table><thead><tr><th>Layer</th><th>Topology</th><th>Status</th>"
          << "<th>Single-Ended</th><th>Differential</th><th>Equation / Refusal</th></tr></thead><tbody>\n";
        for (const auto& s : res.board_audit.stackup_impedances) {
            o << "<tr><td><code>" << html_escape(s.layer) << "</code></td>"
              << "<td>" << html_escape(impedance_topology_name(s.topology)) << "</td>"
              << "<td><span class=\"pill " << (s.stackup_ready ? "pill-ok" : "pill-warn") << "\">"
              << (s.stackup_ready ? "READY" : "REFUSED") << "</span></td>";

            o << "<td class=\"num\">";
            if (s.single_ended && s.single_ended->ok) {
                o << html_num(s.single_ended->solved_width_um, 1) << " &micro;m &rarr; "
                  << html_num(s.single_ended->achieved_ohm, 2) << " &Omega; ("
                  << html_num(s.single_ended->delay_ps_per_mm, 3) << " ps/mm)";
            } else if (s.single_ended) {
                o << html_escape(s.single_ended->refusal_reason);
            } else {
                o << "-";
            }
            o << "</td><td class=\"num\">";
            if (s.differential && s.differential->ok) {
                o << html_num(s.differential->solved_width_um, 1) << " / "
                  << html_opt_num(s.differential->solved_gap_um, 1.0, 1) << " &micro;m &rarr; "
                  << html_num(s.differential->achieved_ohm, 2) << " &Omega;";
            } else if (s.differential) {
                o << html_escape(s.differential->refusal_reason);
            } else {
                o << "-";
            }
            o << "</td><td>";
            if (!s.stackup_ready) {
                o << html_escape(s.refusal_reason);
                if (!s.missing_fields.empty()) {
                    o << " [missing: ";
                    const auto mf = sorted_strings(s.missing_fields);
                    for (std::size_t i = 0; i < mf.size(); ++i) {
                        if (i) o << ", ";
                        o << "<code>" << html_escape(mf[i]) << "</code>";
                    }
                    o << "]";
                }
            } else {
                std::string eq;
                if (s.single_ended && !s.single_ended->equation_id.empty()) eq = s.single_ended->equation_id;
                else if (s.differential && !s.differential->equation_id.empty()) eq = s.differential->equation_id;
                o << (eq.empty() ? "-" : ("<code>" + html_escape(eq) + "</code>"));
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    if (res.board_audit.pick_and_place) {
        const auto& pos = *res.board_audit.pick_and_place;
        o << "<h2>Pick-and-place coordinates</h2><div class=\"panel\"><p>" << html_escape(pos.status)
          << " &middot; Matched " << pos.matched << " of " << pos.expected
          << " &middot; Profile " << html_escape(pos.profile)
          << "</p><p>CSV SHA-256 " << html_escape(pos.csv_sha256)
          << "</p><table><thead><tr><th>Row</th><th>Reference</th><th>Finding</th><th>Signed error</th>"
             "<th>Limit</th><th>Object ID</th></tr></thead><tbody>";
        for (const auto& f : pos.findings) {
            const auto suffix = " " + html_escape(f.units);
            o << "<tr><td>" << (f.row ? std::to_string(f.row) : "-") << "</td><td>" << html_escape(f.reference)
              << "</td><td>" << position_issue_code_name(f.issue) << " " << html_escape(f.message)
              << "</td><td>" << html_opt_num(f.error, 1, 10, suffix)
              << "</td><td>" << html_opt_num(f.limit, 1, 10, suffix)
              << "</td><td><code>" << html_escape(f.object_id) << "</code></td></tr>";
        }
        o << "</tbody></table></div>\n";
    }

    if (res.board_audit.panel) {
        o << "<h2>Panel clearance</h2><p>Conflicts " << res.board_audit.panel->conflicts.size()
          << ". Items not checked " << res.board_audit.panel->unchecked.size() << ".</p>\n";
        for (const auto& f : res.board_audit.panel->conflicts)
            o << "<p>" << html_escape(f.feature) << " touches " << html_escape(f.kind)
              << " " << html_escape(f.object) << "</p>\n";
        for (const auto& s : res.board_audit.panel->unchecked)
            o << "<p>Not checked " << html_escape(s) << "</p>\n";
    }
    if (res.board_audit.regulator_feedback) {
        o << "<h2>Regulator feedback</h2><p>This check uses pad nets only. "
             "It does not verify copper continuity.</p>";
        for (const auto& r : *res.board_audit.regulator_feedback) {
            o << "<h3>" << html_escape(r.ref) << " " << html_escape(r.mpn) << " " << html_escape(r.status) << "</h3>";
            if (r.output_uv)
                o << "<p>Output from " << r.output_uv->min << " to " << r.output_uv->max << " µV</p>";
            for (const auto& message : r.findings) o << "<p>" << html_escape(message) << "</p>";
            for (const auto& fact : r.evidence) o << "<p>" << html_escape(fact) << "</p>";
        }
    }
    if (res.board_audit.tool_access) {
        const auto& tool = *res.board_audit.tool_access;
        o << "<h2>Vertical tool access</h2><div class=\"panel\"><p>"
          << html_escape(tool.side) << " &middot; " << html_escape(tool.status) << "</p>";
        for (const auto& f : tool.findings) {
            o << "<p>" << tool_access_code_name(f.issue) << " " << html_escape(f.target);
            if (f.gap_um)
                o << " &rarr; " << html_escape(f.blocker) << ", gap " << *f.gap_um
                  << " &micro;m, minimum " << f.required_um << " &micro;m";
            o << "</p>";
        }
        const auto& steps = tool.cycle.empty() ? tool.order : tool.cycle;
        if (!steps.empty()) {
            o << (tool.cycle.empty() ? "<p>Verified order " : "<p>Cycle ");
            for (std::size_t i = 0; i < steps.size(); ++i)
                o << (i ? " &rarr; " : "") << html_escape(steps[i]);
            o << "</p>";
        }
        o << "</div>\n";
    }

    if (res.board_audit.assembly_variant) {
        const auto& list = *res.board_audit.assembly_variant;
        o << "<h2>Assembly parts</h2><div class=\"panel\"><p>Variant "
          << html_escape(list.variant.empty() ? "(base)" : list.variant)
          << " &middot; Revision " << html_escape(list.revision)
          << " &middot; Exclude DNP " << (list.exclude_dnp ? "yes" : "no")
          << "</p><p>SHA-256 &middot; Board " << list.board_sha256 << "<br>Project " << list.project_sha256
          << "<br>BOM " << (list.bom_sha256.empty() ? "No BOM" : list.bom_sha256)
          << "</p><table><thead><tr><th>Reference</th><th>Footprint</th><th>Value</th><th>MPN</th>"
             "<th>Fit</th><th>BOM</th><th>Position</th><th>Status</th><th>Object ID</th></tr></thead><tbody>";
        for (const auto& p : list.parts) {
            o << "<tr>";
            auto cell = [&](const std::string& value, const std::string& source) {
                o << "<td>" << html_escape(value) << "<br><small>" << html_escape(source) << "</small></td>";
            };
            cell(p.reference, p.reference_source);
            cell(p.package, p.package_source);
            cell(p.value, p.value_source);
            cell(p.mpn, p.mpn_source);
            cell(p.dnp ? "DNP" : "Fit", p.dnp_source);
            cell(p.in_bom ? "Yes" : "No", p.bom_reason);
            cell(p.in_position_file ? "Yes" : "No", p.position_reason);
            o << "<td>" << html_escape(p.status) << "</td><td><code>" << html_escape(p.object_id)
              << "</code></td></tr>";
        }
        o << "</tbody></table>";
        for (const auto& f : list.findings) {
            o << "<p>" << assembly_issue_code_name(f.issue) << " " << html_escape(f.reference);
            if (f.row) o << " (BOM row " << f.row << ")";
            o << " &middot; " << html_escape(f.message) << " <code>" << html_escape(f.object_id) << "</code></p>";
        }
        o << "</div>\n";
    }
    {
        const auto& ap = res.board_audit.assembly_placement;
        o << "<h2>Assembly placement audit</h2>\n<div class=\"panel\">\n"
          << "<p class=\"meta\">Read-only checks (do not mutate board files or change the verdict; "
          << "<code>hole-covered</code> is an assembly-sequence note, never a refusal; "
          << "<code>capacitor-stress</code> reports a stress risk, not a failure rate). "
          << "Thresholds: <code>solder_heat_near_mm=" << html_num(ap.options.solder_heat_near_mm, 3)
          << "</code>, <code>hole_head_clear_mm="
          << (ap.options.hole_head_clear_mm ? html_num(*ap.options.hole_head_clear_mm, 3)
                                            : ("auto (M3=" + html_num(ap.options.default_m3_head_clear_mm, 3) + ")"))
          << "</code>, <code>hole_covered_margin_mm=" << html_num(ap.options.hole_covered_margin_mm, 3)
          << "</code>, <code>cap_stress_mm=" << html_num(ap.options.cap_stress_mm, 3)
          << "</code>, <code>cap_stress_angle_deg=" << html_num(ap.options.cap_stress_angle_deg, 1)
          << "</code>, <code>cap_stress_min_size_mm=" << html_num(ap.options.cap_stress_min_size_mm, 3)
          << "</code> &middot; Counts: solder-heat-near=<strong>" << ap.counts.solder_heat_near
          << "</strong>, hole-covered=<strong>" << ap.counts.hole_covered
          << "</strong>, hole-head-clear=<strong>" << ap.counts.hole_head_clear
          << "</strong>, capacitor-stress=<strong>" << ap.counts.capacitor_stress
          << "</strong> (chip capacitors checked: " << ap.chip_capacitors_checked << ").</p>\n";
        if (ap.findings.empty()) {
            o << "<p>No assembly placement findings.</p>\n";
        } else {
            o << "<table><thead><tr><th>Class</th><th>Severity</th><th>Primary</th>"
              << "<th>Secondary</th><th>Layer</th><th>Measured (mm)</th>"
              << "<th>Center (mm)</th><th>Threshold (mm)</th><th>Detail</th></tr></thead><tbody>\n";
            for (const auto& f : ap.findings) {
                const std::string primary = f.primary_pad.empty() ? f.primary_ref : (f.primary_ref + "." + f.primary_pad);
                const std::string secondary = f.secondary_pad.empty() ? f.secondary_ref : (f.secondary_ref + "." + f.secondary_pad);
                o << "<tr><td><code>" << html_escape(assembly_audit_class_name(f.audit_class))
                  << "</code></td><td>" << html_escape(assembly_audit_severity_name(f.severity))
                  << "</td><td>" << html_escape(primary)
                  << "</td><td>" << html_escape(secondary)
                  << "</td><td>" << html_escape(f.layer)
                  << "</td><td>" << html_num(f.measured_mm, 4)
                  << "</td><td>" << html_opt_num(f.center_distance_mm, 1.0, 4)
                  << "</td><td>" << html_num(f.threshold_mm, 4)
                  << "</td><td>" << html_escape(f.reason) << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
        o << "</div>\n";
    }

    if (const auto& gaps = res.board_audit.placement_rules; !gaps.empty()) {
        o << "<h2>Gap rules of the board</h2>\n<div class=\"panel\">\n<p>" << gaps.rule_count
          << " rules, " << gaps.failed() << " failures, " << gaps.not_evaluated() << " rules without a result.</p>\n"
          << "<table><thead><tr><th>Code</th><th>Part</th><th>Other part</th><th>Side</th><th>Severity</th>"
          << "<th>Message</th></tr></thead><tbody>\n";
        for (const auto& f : gaps.findings) {
            o << "<tr><td><code>" << placement_violation_kind_to_string(f.kind) << "</code></td><td>"
              << html_escape(f.part_ref) << "</td><td>" << html_escape(f.other_ref) << "</td><td>"
              << html_escape(f.side) << "</td><td>" << html_escape(f.severity) << "</td><td>"
              << html_escape(f.detail) << "</td></tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    }

    if (!res.board_audit.placement_intent.empty()) {
        o << "<h2>Placement intent</h2>\n<div class=\"panel\">\n"
          << "<p>These checks do not change the board verdict.</p>\n"
          << "<table><thead><tr><th>Check</th><th>Subject</th><th>Measured</th>"
          << "<th>Permitted</th><th>Unit</th><th>Result</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& row : res.board_audit.placement_intent) {
            o << "<tr><td>" << html_escape(row.check) << "</td><td>" << html_escape(row.subject)
              << "</td><td>" << (row.measured ? net_bound_number(row.measured) : "Unavailable")
              << "</td><td>" << html_escape(row.comparison) << " "
              << (row.permitted ? net_bound_number(row.permitted) : "Unavailable")
              << "</td><td>" << html_escape(row.unit) << "</td><td>" << html_escape(row.status)
              << "</td><td>" << html_escape(row.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    }

    if (const auto& coverage = res.board_audit.rule_coverage; coverage && coverage->has_findings()) {
        o << "<h2>Rule coverage</h2>\n<div class=\"panel\">\n"
          << "<table><thead><tr><th>Code</th><th>Severity</th><th>Object</th>"
          << "<th>Message</th></tr></thead><tbody>\n";
        for (const auto& diag : coverage->diagnostics) {
            o << "<tr><td><code>" << html_escape(diag.code) << "</code></td>"
              << "<td>" << html_escape(diag.severity) << "</td>"
              << "<td><code>" << html_escape(diag.object) << "</code></td>"
              << "<td>" << html_escape(diag.message) << "</td></tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    }

    if (!res.unread_custom_rules.empty()) {
        o << "<h2>Custom rules that the audit could not read</h2>\n<div class=\"panel\">\n"
          << "<p>Board violations: " << res.drc_violations
          << ". The count excludes the rules below.</p>\n"
          << "<table><thead><tr><th>Rule</th><th>Line</th><th>Constraint</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& u : res.unread_custom_rules) {
            o << "<tr><td><code>" << html_escape(u.rule_name) << "</code></td>"
              << "<td>" << (u.line > 0 ? std::to_string(u.line) : std::string("-")) << "</td>"
              << "<td><code>" << html_escape(u.constraint_type) << "</code></td>"
              << "<td>" << html_escape(u.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    }

    if (res.kicad_rules && !(res.kicad_rules->ignored.empty() && res.kicad_rules->notes.empty())) {
        o << "<h2>Custom rules that this job did not apply</h2>\n<div class=\"panel\">\n<ul>\n";
        for (const auto& line : res.kicad_rules->ignored)
            o << "<li><strong>Warning:</strong> " << html_escape(line) << "</li>\n";
        for (const auto& line : res.kicad_rules->notes) o << "<li>" << html_escape(line) << "</li>\n";
        o << "</ul>\n<p>KiCad can check these rules. The audit JSON has the full list.</p>\n</div>\n";
    }

    o << render_density_html(res.board_audit.copper_density, html_escape);
    if (!res.board_audit.net_bounds.empty()) {
        o << "<h2>Net bounds</h2>\n<div class=\"panel\">\n"
          << "<p>These checks do not change the board verdict.</p>\n";
        for (const auto& row : res.board_audit.net_bounds) {
            o << "<h3><code>" << html_escape(row.net) << "</code> &mdash; "
              << (row.passed ? "PASS" : "FAIL") << "</h3>\n";
            if (!row.reason.empty()) o << "<p>" << html_escape(row.reason) << "</p>\n";
            if (row.pad_gap_tree_mm)
                o << "<p>Minimum pad gap tree length " << net_bound_number(row.pad_gap_tree_mm) << " mm</p>\n";
            o << "<table><thead><tr><th>Bound</th><th>Measured</th><th>Permitted</th>"
              << "<th>Result</th></tr></thead><tbody>\n";
            for (const auto& check : row.checks) {
                o << "<tr><td>" << html_escape(check.bound) << "</td><td>"
                  << (check.measured ? net_bound_number(check.measured) : "Unavailable")
                  << "</td><td>" << net_bound_number(check.permitted) << "</td><td>"
                  << (check.passed ? "PASS" : "FAIL") << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
        o << "</div>\n";
    }

    if (!res.board_audit.insulation.empty()) {
        o << "<h2>Insulation requirements</h2>\n<div class=\"panel\">\n"
          << "<p>The user supplied each value. This check does not certify the board.</p>\n";
        if (!res.board_audit.insulation.construction.empty()) {
            const auto& con = res.board_audit.insulation.construction;
            o << "<h3>Board construction</h3>\n<table><thead><tr><th>Field</th><th>Value</th></tr></thead><tbody>\n";
            for (const auto& field : construction_fields(con))
                o << "<tr><td>" << field.name << "</td><td>"
                  << (field.value ? html_escape(*field.value) : "Not supplied") << "</td></tr>\n";
            o << "<tr><td>qualified</td><td>" << (is_qualified_construction(con) ? "yes" : "no")
              << "</td></tr>\n</tbody></table>\n";
        }
        for (const auto& envelope : res.board_audit.insulation.envelopes)
            o << "<p>" << html_escape(envelope.description()) << "</p>\n";
        for (const auto& reason : res.board_audit.insulation.hardware_unknown)
            o << "<p>Hardware unknown. " << html_escape(reason) << "</p>\n";
        for (const auto& row : res.board_audit.insulation.pairs) {
            o << "<h3><code>" << html_escape(row.a) << "</code> / <code>" << html_escape(row.b)
              << "</code> &mdash; " << insulation_result_name(row.result) << "</h3>\n"
              << "<table><thead><tr><th>Requirement</th><th>Measured (mm)</th><th>Required (mm)</th>"
              << "<th>Qualifying document</th><th>Result</th><th>Code</th><th>Reason</th></tr></thead><tbody>\n";
            for (const auto& check : row.checks) {
                o << "<tr><td>" << check.requirement << "</td><td>"
                  << (check.measured_mm ? net_bound_number(check.measured_mm) : "Unavailable") << "</td><td>";
                if (check.required_mm) {
                    o << net_bound_number(check.required_mm);
                    if (check.reduced_applied && check.base_required_mm)
                        o << " (reduced from " << net_bound_number(check.base_required_mm) << ")";
                } else {
                    o << "Unavailable";
                }
                o << "</td><td>"
                  << (check.qualifying_document ? html_escape(*check.qualifying_document) : "None") << "</td><td>"
                  << insulation_result_name(check.result) << "</td><td>"
                  << (check.finding ? insulation_finding_kind_name(*check.finding) : "") << "</td><td>";
                for (const auto& reason : check.reasons) o << html_escape(reason) << " ";
                if (!check.witness_path.empty()) {
                    o << "Path: ";
                    for (std::size_t wi = 0; wi < check.witness_path.size(); ++wi) {
                        if (wi) o << " &rarr; ";
                        const auto& wp = check.witness_path[wi];
                        o << "(" << net_bound_number(std::round(wp.pos_um.x) / 1000.0 + 0.0) << ", "
                          << net_bound_number(std::round(wp.pos_um.y) / 1000.0 + 0.0) << ") ["
                          << html_escape(wp.layer) << "]";
                    }
                }
                o << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
            o << "<table><thead><tr><th>Region</th><th>Layer</th><th>Measured distance (mm)</th>"
              << "<th>Objects</th></tr></thead><tbody>\n";
            if (row.outer_surface_distances.empty()) {
                o << "<tr><td>Outer surface</td><td>-</td><td>None on same outer face</td><td>-</td></tr>\n";
            } else {
                for (const auto& d : row.outer_surface_distances) {
                    o << "<tr><td>Outer surface</td><td>" << html_escape(d.layer) << "</td><td>"
                      << net_bound_number(d.distance_mm) << "</td><td>"
                      << (d.between.size() == 2 ? html_escape(d.between[0] + " to " + d.between[1]) : "-")
                      << "</td></tr>\n";
                }
            }
            if (row.inner_layer_distances.empty()) {
                o << "<tr><td>Inner layer</td><td>-</td><td>None on same inner layer</td><td>-</td></tr>\n";
            } else {
                for (const auto& d : row.inner_layer_distances) {
                    o << "<tr><td>Inner layer</td><td>" << html_escape(d.layer) << "</td><td>"
                      << net_bound_number(d.distance_mm) << "</td><td>"
                      << (d.between.size() == 2 ? html_escape(d.between[0] + " to " + d.between[1]) : "-")
                      << "</td></tr>\n";
                }
            }
            o << "</tbody></table>\n";
            if (row.isolation_slots) {
                o << "<h4>Isolation slots</h4><p>Each slot is a separate alternative. "
                     "The board did not change. All distances are in mm.</p>\n";
                for (const auto& slot : row.isolation_slots->proposals) {
                    auto mm = [](double um) { return net_bound_number(um / 1000); };
                    o << "<p>Round end centers (" << mm(slot.start_um.x) << ", " << mm(slot.start_um.y)
                      << ") and (" << mm(slot.end_um.x) << ", " << mm(slot.end_um.y)
                      << "). Width " << mm(slot.width_um) << ". Creepage changes from "
                      << net_bound_number(slot.creepage_before_mm) << " to " << net_bound_number(slot.creepage_after_mm)
                      << " (gain " << net_bound_number(slot.gain_mm) << ", margin " << net_bound_number(slot.creepage_margin_mm)
                      << "). Air distance " << net_bound_number(slot.air_mm) << " (margin "
                      << net_bound_number(slot.air_margin_mm) << "). Gaps to copper " << mm(slot.copper_gap_um)
                      << ", edge " << mm(slot.edge_gap_um) << ", hole "
                      << (slot.hole_gap_um ? mm(*slot.hole_gap_um) : "N/A") << ".</p><p>Checks still necessary</p><ul>";
                    for (const auto& name : slot.not_checked) o << "<li>" << html_escape(name) << "</li>";
                    o << "</ul>\n";
                }
                for (const auto& reason : row.isolation_slots->rejections)
                    o << "<p>Slot rejected. " << html_escape(reason) << "</p>\n";
            }
            if (!row.construction.empty()) {
                o << "<table><thead><tr><th>Construction</th><th>Value</th></tr></thead><tbody>\n";
                for (const auto& field : construction_fields(row.construction))
                    o << "<tr><td>" << field.name << "</td><td>"
                      << (field.value ? html_escape(*field.value) : "Not supplied") << "</td></tr>\n";
                o << "<tr><td>qualified</td><td>" << (is_qualified_construction(row.construction) ? "yes" : "no")
                  << "</td></tr>\n</tbody></table>\n";
            }
            for (const auto& record : row.records) {
                o << "<table><thead><tr><th>Record</th><th>Value</th></tr></thead><tbody>\n";
                for (const auto& field : insulation_fields(record))
                    o << "<tr><td>" << field.name << "</td><td>"
                      << (field.value ? html_escape(*field.value) : "Not supplied") << "</td></tr>\n";
                if (record.min_inner_clearance_mm)
                    o << "<tr><td>min_inner_clearance_mm</td><td>"
                      << net_bound_number(record.min_inner_clearance_mm) << "</td></tr>\n";
                if (record.reduced_clearance_mm)
                    o << "<tr><td>reduced_clearance_mm</td><td>"
                      << net_bound_number(record.reduced_clearance_mm) << "</td></tr>\n";
                if (record.reduced_creepage_mm)
                    o << "<tr><td>reduced_creepage_mm</td><td>"
                      << net_bound_number(record.reduced_creepage_mm) << "</td></tr>\n";
                o << "</tbody></table>\n";
            }
        }
        o << "</div>\n";
    }

    if (!res.board_audit.copper_overlap.empty()) {
        o << "<h2>Copper Overlap Capacitance Estimate</h2>\n<div class=\"panel\">\n"
          << render_copper_overlap_html(res.board_audit.copper_overlap) << "</div>\n";
    }

    if (!res.board_audit.vmin_signoff.empty()) {
        o << "<h2>Power-Rail V_min Sign-Off</h2>\n<div class=\"panel\">\n";
        for (const auto& vc : res.board_audit.vmin_signoff) {
            o << render_vmin_signoff_html(vc) << "\n";
            for (const auto& vias : vc.via_currents) o << render_via_current_html(vias) << "\n";
        }
        o << "</div>\n";
    }
    if (res.board_audit.passive_ratings) {
        o << render_passive_ratings_html(*res.board_audit.passive_ratings);
    }
    if (res.board_audit.pdn_cavity)
        o << render_pdn_cavity_html(*res.board_audit.pdn_cavity);
    if (res.board_audit.pdn_impedance) {
        o << render_pdn_impedance_html(*res.board_audit.pdn_impedance);
    }
    if (!res.board_audit.sense_tap_audit.empty()) {
        o << "<h2>Kelvin Sense-Tap &amp; Decoupling-Loop Audit</h2>\n<div class=\"panel\">\n"
          << render_sense_tap_audit_html(res.board_audit.sense_tap_audit)
          << "</div>\n";
    }

    if (!res.board_audit.protection_checks.empty()) {
        o << "<h2>Protection Switch Checks</h2>\n<div class=\"panel\">\n"
          << render_protection_checks_html(res.board_audit.protection_checks) << "</div>\n";
    }
    if (res.board_audit.ground_joins.active()) {
        o << "<h2>Ground Net Joins</h2>\n<div class=\"panel\">\n"
          << render_ground_joins_html(res.board_audit.ground_joins) << "</div>\n";
    }

    // 3. Signal Integrity Findings
    o << "<h2>Signal Integrity Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Checks: Impedance=<code>" << html_escape(check_status_name(res.board_audit.si.check_impedance))
      << "</code>, Reference Planes=<code>" << html_escape(check_status_name(res.board_audit.si.check_reference_planes))
      << "</code>, Return Vias=<code>" << html_escape(check_status_name(res.board_audit.si.check_return_vias))
      << "</code>, Gate Loops=<code>" << html_escape(check_status_name(res.board_audit.si.check_gate_loops))
      << "</code> &middot; Audited " << res.board_audit.si.audited_net_count << " nets, "
      << res.board_audit.si.audited_segment_count << " segments, "
      << res.board_audit.si.audited_transition_count << " transitions.</p>\n";

    if (!imp_unavail.empty()) {
        o << "<h3>Impedance Model Notes</h3><ul>\n";
        for (const auto& r : imp_unavail) o << "<li>" << html_escape(r) << "</li>\n";
        o << "</ul>\n";
    }

    if (!channels.empty()) {
        o << "<h3>Differential channels</h3>\n";
        for (const auto& channel : channels) {
            o << "<h4><code>" << html_escape(channel.channel_name) << "</code> &mdash; "
              << html_escape(check_status_name(channel.overall_status)) << "</h4>\n";
            for (const auto& warning : channel.warnings) o << "<p>" << html_escape(warning) << "</p>\n";
            for (const auto& state : channel.states) {
                o << "<p><strong>" << html_escape(state.state) << "</strong> &mdash; "
                  << html_escape(check_status_name(state.overall_status)) << "</p>\n"
                  << "<table><thead><tr><th>Check</th><th>Result</th><th>Details</th></tr></thead><tbody>\n";
                auto row = [&](const char* label, const CheckResult& check) {
                    o << "<tr><td>" << label << "</td><td>" << html_escape(check_status_name(check.status))
                      << "</td><td>" << html_escape(check.summary) << "</td></tr>\n";
                };
                row("Connectivity", state.check_connectivity);
                row("Length skew", state.check_length_skew);
                row("Delay skew", state.check_delay_skew);
                row("Via balance", state.check_via_balance);
                row("Polarity", state.check_polarity);
                row("ESD stubs", state.check_esd_stubs);
                row("Uncoupled launch", state.check_uncoupled_launch);
                row("Reference coverage", state.check_reference_coverage);
                o << "</tbody></table>\n";
                for (const auto& f : state.findings) o << "<p>" << html_escape(f.summary) << "</p>\n";
            }
        }
    }
    if (const auto& routed = res.board_audit.si.routed) {
        o << "<h3>Routed signal screen</h3><p>Revision " << routed->revision << " &middot; "
          << html_escape(routed->status) << "</p>\n";
        for (const auto& marker : routed->findings) {
            o << "<p><code>" << html_escape(marker.code) << "</code> " << html_escape(marker.net)
              << " " << html_escape(marker.layer) << " &middot; " << html_escape(marker.evidence);
            for (const auto& [key, value] : marker.values)
                o << " &middot; " << html_escape(key) << " = " << html_num(value, 6);
            o << "</p>\n";
        }
    } else if (channels.empty() && imp_devs.empty() && ref_splits.empty() && ret_vias.empty() &&
               res.board_audit.si.gate_loop_hazards.empty()) {
        o << "<p class=\"empty\">No signal-integrity findings.</p>\n";
    }
    if (!imp_devs.empty()) {
        o << "<h3>Impedance Deviations</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Layer</th><th>Mode</th><th>Width / Gap (&micro;m)</th>"
          << "<th>Measured (&Omega;)</th><th>Target (&Omega;)</th><th>Delta (&Omega;)</th>"
          << "<th>Equation</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& d : imp_devs) {
            o << "<tr><td><code>" << html_escape(d.net_name) << "</code></td>"
              << "<td><code>" << html_escape(d.layer) << "</code></td>"
              << "<td>" << (d.is_differential ? "diff" : "se") << "</td>"
              << "<td class=\"num\">" << html_num(d.width_um, 1) << " / " << html_opt_num(d.gap_um, 1.0, 1) << "</td>"
              << "<td class=\"num\">" << html_num(d.measured_ohm, 2) << "</td>"
              << "<td class=\"num\">" << html_num(d.target_ohm, 2) << "</td>"
              << "<td class=\"num\">" << html_num(d.deviation_ohm, 2) << "</td>"
              << "<td><code>" << html_escape(d.equation_id) << "</code></td>"
              << "<td>" << html_escape(d.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!ref_splits.empty()) {
        o << "<h3>Reference-Plane Splits</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Signal</th><th>Reference</th><th>Kind</th>"
          << "<th>Start (mm)</th><th>Gap (mm)</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& s : ref_splits) {
            o << "<tr><td><code>" << html_escape(s.net_name) << "</code></td>"
              << "<td><code>" << html_escape(s.signal_layer) << "</code></td>"
              << "<td><code>" << html_escape(s.reference_layer) << "</code></td>"
              << "<td>" << html_escape(reference_split_kind_name(s.kind)) << "</td>"
              << "<td class=\"num\">(" << html_num(s.start_um.x / 1000.0, 3) << ", "
              << html_num(s.start_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << html_num(s.gap_length_um / 1000.0, 3) << "</td>"
              << "<td>" << html_escape(s.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!res.board_audit.si.reference_transitions.empty()) {
        auto label = [](const std::string& s) { return s.empty() ? "unknown" : html_escape(s); };
        auto compact_opt = [](const std::optional<double>& v) -> std::string {
            if (!v || !std::isfinite(*v)) return "-";
            std::ostringstream s;
            s.imbue(std::locale::classic());
            s << std::setprecision(9) << *v;
            return s.str();
        };
        o << "<h3>Reference transitions (advisory)</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Position (mm)</th><th>Signal layers</th>"
          << "<th>Reference before</th><th>Reference after</th><th>Return</th>"
          << "<th>Capacitance (F)</th><th>Frequency (Hz)</th><th>Reactance (ohm)</th>"
          << "<th>Max impedance (ohm)</th><th>Nearest (mm)</th><th>Limit (mm)</th>"
          << "<th>Status</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& r : res.board_audit.si.reference_transitions) {
            o << "<tr><td>" << html_escape(r.net_name) << "</td>"
              << "<td>(" << html_num(r.via_pos_um.x / 1000.0, 3) << ", "
              << html_num(r.via_pos_um.y / 1000.0, 3) << ")</td>"
              << "<td>" << html_escape(r.from_layer) << " &rarr; " << html_escape(r.to_layer) << "</td>"
              << "<td>" << label(r.from_ref_layer) << " / " << label(r.from_ref_net) << "</td>"
              << "<td>" << label(r.to_ref_layer) << " / " << label(r.to_ref_net) << "</td>"
              << "<td>" << (!r.capacitor_ref.empty() ? html_escape(r.capacitor_ref)
                                                     : (r.nearest_return_um ? "via or pin" : "-"))
              << "</td><td>" << compact_opt(r.capacitance_f)
              << "</td><td>" << compact_opt(r.frequency_hz)
              << "</td><td>" << html_opt_num(r.impedance_ohm, 1.0, 4)
              << "</td><td>" << compact_opt(r.max_impedance_ohm)
              << "</td><td>" << html_opt_num(r.nearest_return_um, 0.001, 6) << "</td>"
              << "<td>" << html_num(r.max_allowed_um / 1000.0, 6) << "</td>"
              << "<td>" << transition_status_name(r.status) << "</td>"
              << "<td>" << html_escape(r.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!ret_vias.empty()) {
        o << "<h3>Return-Via Proximity</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Transition</th><th>Position (mm)</th>"
          << "<th>Nearest (mm)</th><th>Limit (mm)</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& r : ret_vias) {
            o << "<tr><td><code>" << html_escape(r.net_name) << "</code></td>"
              << "<td><code>" << html_escape(r.from_layer) << "</code> &rarr; <code>"
              << html_escape(r.to_layer) << "</code></td>"
              << "<td class=\"num\">(" << html_num(r.via_pos_um.x / 1000.0, 3) << ", "
              << html_num(r.via_pos_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << html_opt_num(r.nearest_return_via_um, 0.001, 3) << "</td>"
              << "<td class=\"num\">" << html_num(r.max_allowed_um / 1000.0, 3) << "</td>"
              << "<td>" << html_escape(r.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!res.board_audit.si.gate_loops.empty()) {
        o << "<h3>Gate-Drive and Switching-Return Loops</h3>\n"
          << "<table><thead><tr><th>Loop</th><th>Drive</th><th>Return</th><th>Area (mm&sup2;)</th>"
          << "<th>Max Sep (mm)</th><th>Driver Via (mm)</th><th>FET Via (mm)</th><th>Status</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& gl : res.board_audit.si.gate_loops) {
            o << "<tr><td><code>" << html_escape(gl.loop_name) << "</code></td>"
              << "<td><code>" << html_escape(gl.drive_net)
              << (gl.gate_net.empty() ? "" : (" / " + html_escape(gl.gate_net))) << "</code></td>"
              << "<td><code>" << html_escape(gl.return_net) << "</code></td>"
              << "<td class=\"num\">" << html_num(gl.loop_area_mm2, 3) << "</td>"
              << "<td class=\"num\">" << html_num(gl.max_separation_mm, 3) << " / "
              << html_num(gl.max_allowed_separation_mm, 3) << "</td>"
              << "<td class=\"num\">" << html_opt_num(gl.driver_return_via_mm, 1.0, 3) << "</td>"
              << "<td class=\"num\">" << html_opt_num(gl.fet_return_via_mm, 1.0, 3) << "</td>"
              << "<td><code>" << html_escape(check_status_name(gl.status)) << "</code></td>"
              << "<td>" << html_escape(gl.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    {
        const auto& sb = res.board_audit.signal_boundaries;
        o << "<h3>Fast signals near edges and foreign region crossings (review points)</h3>\n"
          << "<p class=\"meta\">Plane edge=<code>" << html_escape(sb.plane_edge_status)
          << "</code> (limit " << html_num(sb.plane_edge_limit_h, 2)
          << " H), Board edge=<code>" << html_escape(sb.board_edge_status)
          << "</code> (limit " << html_num(sb.board_edge_limit_h, 2)
          << " H), Foreign regions=<code>" << html_escape(sb.foreign_region_status)
          << "</code> &middot; Fast nets checked: " << sb.fast_nets_checked
          << ", Regions with geometry: " << sb.regions_with_geometry
          << ", Region nets checked: " << sb.nets_checked_for_regions << ".</p>\n";
        if (!sb.unavailable_reasons.empty()) {
            o << "<ul>\n";
            for (const auto& r : sb.unavailable_reasons) o << "<li>" << html_escape(r) << "</li>\n";
            o << "</ul>\n";
        }
        if (!sb.edge_findings.empty()) {
            o << "<table><thead><tr><th>Code</th><th>Net</th><th>Signal layer</th><th>Ref layer</th>"
              << "<th>Length below limit (mm / H)</th><th>Min distance (mm / H / W)</th>"
              << "<th>Limit (H / mm)</th><th>Source</th></tr></thead><tbody>\n";
            for (const auto& f : sb.edge_findings) {
                o << "<tr><td><code>" << html_escape(signal_edge_code_name(f.kind)) << "</code></td>"
                  << "<td><code>" << html_escape(f.net_name) << "</code></td>"
                  << "<td><code>" << html_escape(f.signal_layer) << "</code></td>"
                  << "<td><code>" << html_escape(f.reference_layer) << "</code></td>"
                  << "<td class=\"num\">" << html_num(f.length_below_limit_um / 1000.0, 3) << " mm / "
                  << html_num(f.length_below_limit_h, 2) << " H</td>"
                  << "<td class=\"num\">" << html_num(f.min_distance_um / 1000.0, 3) << " mm / "
                  << html_num(f.min_distance_h, 2) << " H / " << html_num(f.min_distance_w, 2) << " W</td>"
                  << "<td class=\"num\">" << html_num(f.limit_h, 2) << " H / "
                  << html_num(f.limit_um / 1000.0, 3) << " mm</td>"
                  << "<td>" << html_escape(f.limit_source) << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
        if (!sb.foreign_region_findings.empty()) {
            o << "<p class=\"meta\">Each foreign region crossing is a review point and not an error.</p>\n"
              << "<table><thead><tr><th>Code</th><th>Net</th><th>Net kind</th><th>Foreign region</th>"
              << "<th>Region kind</th><th>Source</th><th>Layers</th><th>Length inside (mm)</th>"
              << "<th>Guide source</th></tr></thead><tbody>\n";
            for (const auto& f : sb.foreign_region_findings) {
                o << "<tr><td><code>" << html_escape(foreign_region_code_name()) << "</code></td>"
                  << "<td><code>" << html_escape(f.net_name) << "</code></td>"
                  << "<td>" << html_escape(f.net_kind) << "</td>"
                  << "<td><code>" << html_escape(f.region_name) << "</code></td>"
                  << "<td>" << html_escape(f.region_kind) << "</td>"
                  << "<td>" << html_escape(f.region_source) << "</td><td>";
                for (std::size_t li = 0; li < f.layers.size(); ++li) {
                    if (li) o << ", ";
                    o << "<code>" << html_escape(f.layers[li]) << "</code>";
                }
                o << "</td><td class=\"num\">" << html_num(f.length_inside_um / 1000.0, 3) << "</td>"
                  << "<td>" << html_escape(f.limit_source) << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
    }
    o << "</div>\n";

    // 4. Hygiene Hazards & Repairs
    o << "<h2>Hygiene &amp; Manufacturing Audit</h2>\n<div class=\"panel\">\n";
    if (!res.board_audit.hygiene.board_id.summary.empty()) {
        o << "<p class=\"meta\">Board identification: "
          << html_escape(res.board_audit.hygiene.board_id.summary) << "</p>\n";
    }
    if (res.hygiene_repair) {
        const auto& hr = *res.hygiene_repair;
        o << "<p class=\"meta\">Hygiene repair: "
          << (hr.refused ? ("REFUSED (" + html_escape(hr.refusal_reason) + ")")
                         : ("removed " + std::to_string(hr.removed_stub_segments) + " stub(s), " +
                            std::to_string(hr.removed_dangling_vias) + " dangling via(s), skipped " +
                            std::to_string(hr.skipped_locked_elements) + " locked"))
          << "</p>\n";
    }
    if (!res.board_audit.hygiene.pours.empty()) {
        o << "<h3>Power pours</h3>";
        const auto& pours = res.board_audit.hygiene.pours;
        if (std::any_of(pours.begin(), pours.end(), [](const auto& row) { return !row.cross_sections.empty(); }))
            o << "<p>DC sections: " << html_escape(kThermalDcDisclaimer) << "</p>";
        o << "<table><thead><tr><th>Zone</th><th>Net</th><th>Layer</th>"
          << "<th>Intrusions</th><th>Length inside (mm)</th><th>Cut</th><th>Foreign nets</th>"
          << "<th>Minimum section without / with foreign copper (mm&sup2;)</th></tr></thead><tbody>\n";
        for (const auto& row : res.board_audit.hygiene.pours) {
            o << "<tr><td>" << row.zone_index << "</td><td>" << html_escape(row.net)
              << "</td><td>" << html_escape(row.layer) << "</td><td>" << row.intrusions
              << "</td><td>" << json_num(row.length_inside_um / 1000, 6)
              << "</td><td>" << (row.cut ? "yes" : "no") << "</td><td>";
            for (const auto& net : row.offending_nets) o << html_escape(net) << "<br>";
            o << "</td><td>";
            for (const auto& c : row.cross_sections) {
                o << html_escape(c.from_pin) << " to " << html_escape(c.to_pin) << " ("
                  << json_num(c.current_a, 6) << " A) ";
                if (!c.error.empty()) o << html_escape(c.error);
                else o << json_opt_num(c.without_foreign_mm2, 1, 9) << " / "
                       << json_opt_num(c.with_foreign_mm2, 1, 9);
                o << "<br>";
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (hy_findings.empty() && hy_total == 0 &&
        std::none_of(res.board_audit.hygiene.pours.begin(), res.board_audit.hygiene.pours.end(),
                     [](const auto& row) { return row.intrusions > 0; })) {
        o << "<p class=\"empty\">No hygiene hazards detected.</p>\n";
    } else if (!hy_findings.empty()) {
        o << "<table><thead><tr><th>Kind</th><th>Severity</th><th>Net</th><th>Layer</th>"
          << "<th>Position (mm)</th><th>Measured / Limit</th><th>Reference</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& f : hy_findings) {
            o << "<tr><td><code>" << html_escape(hygiene_kind_name(f.kind)) << "</code></td>"
              << "<td>" << html_escape(f.severity) << "</td>"
              << "<td><code>" << html_escape(f.net_name) << "</code></td>"
              << "<td><code>" << html_escape(f.layer) << "</code></td>"
              << "<td class=\"num\">(" << html_num(f.pos_um.x / 1000.0, 3) << ", "
              << html_num(f.pos_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << html_opt_num(f.measured_value, 1.0, 2) << " / "
              << html_opt_num(f.threshold_value, 1.0, 2) << "</td>"
              << "<td>" << html_escape(f.reference) << "</td>"
              << "<td>" << html_escape(f.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    if (!res.board_audit.connector_mating.findings.empty()) {
        const auto& cm = res.board_audit.connector_mating;
        o << "<h2>Connector mating access</h2>\n<div class=\"panel\">\n<p class=\"meta\">Connectors checked: "
          << cm.connectors_checked << " &middot; Blocked: " << cm.findings.size() << "</p>\n"
          << "<table><thead><tr><th>Code</th><th>Connector</th><th>Layer</th><th>Position (mm)</th>"
          << "<th>Available / Required (mm)</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& f : cm.findings) {
            o << "<tr><td><code>" << connector_mating_code_name(f.issue) << "</code></td><td>"
              << html_escape(f.reference) << "</td><td><code>" << html_escape(f.layer)
              << "</code></td><td class=\"num\">(" << html_num(f.position_um.x / 1000.0, 3) << ", "
              << html_num(f.position_um.y / 1000.0, 3) << ")</td><td class=\"num\">"
              << html_num(f.available_opening_um / 1000.0, 3) << " / "
              << html_num(f.required_opening_um / 1000.0, 3) << "</td><td>"
              << html_escape(f.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    }

    const auto test_access = [&](const TestAccessReport& access) {
        const auto& p = access.profile;
        o << "<h2>Test access</h2>\n<div class=\"panel\">\n<p>" << html_escape(p.name)
          << " &middot; " << access.metric << " &middot; " << html_escape(p.side)
          << " &middot; Minimum diameter " << p.min_diameter_um << " um, pitch " << p.min_pitch_um
          << " um</p>\n<p>" << html_escape(p.source) << " (" << html_escape(p.date) << ")</p>\n";
        for (const auto& [height, gap] : p.body_clearance_um) {
            o << "<p>Body clearance " << gap << " um";
            if (height == 0) o << " (base rule)";
            else o << " above " << height << " mm";
            o << ".</p>\n";
        }
        for (const auto& [side, face] : p.probes)
            o << "<p>" << html_escape(side) << " " << html_escape(face.type)
              << " &middot; Tip radius " << face.tip_radius_um << " um, slope " << face.slope
              << ", shaft radius " << face.shaft_radius_um << " um, grid " << face.grid_um
              << " um, no-probe boxes " << face.keepouts_um.size() << "</p>\n";
        const auto parts = [&](const char* label, const auto& refs) {
            if (refs.empty()) return;
            o << "<p>" << label;
            for (const auto& ref : refs) o << " " << html_escape(ref);
            o << "</p>\n";
        };
        parts("Unknown height. Use the largest clearance for", access.unknown_height);
        parts("Missing body outline. No gap check for", access.missing_body_outline);
        o << "<p>Nets with access " << access.nets_with_access() << " &middot; Nets without access "
          << access.no_access.size() << "</p>\n"
          << "<table><thead><tr><th>Net</th><th>Selected targets (X, Y and diameter in um)</th>"
          << "<th>Pitch conflicts</th><th>Unknown mask</th>";
        if (!p.probes.empty()) o << "<th>Fixture exclusions</th>";
        o << "</tr></thead><tbody>\n";
        for (const auto& [name, row] : access.nets) {
            o << "<tr><td>" << html_escape(name) << "</td><td>";
            if (row.targets.empty()) o << (row.do_not_probe ? "Do not probe" : "No access");
            for (const auto& t : row.targets)
                o << probe_kind(t.kind) << " " << html_escape(t.id) << " " << html_escape(t.side)
                  << " (" << t.position_um.x << ", " << t.position_um.y << ", " << t.diameter_um << ")<br>";
            o << "</td><td>" << row.pitch_conflicts.size() << "</td><td>";
            for (const auto& t : row.unknown_mask)
                o << html_escape(t.id) << " " << html_escape(t.side) << "<br>";
            o << "</td>";
            if (!p.probes.empty()) {
                o << "<td>";
                for (const auto& t : row.shadowed) o << "Shadowed " << html_escape(t.id) << " " << t.side << "<br>";
                for (const auto& t : row.off_grid) o << "Off grid " << html_escape(t.id) << " " << t.side << "<br>";
                for (const auto& t : row.in_keepout) o << "Keepout " << html_escape(t.id) << " " << t.side << "<br>";
                o << "</td>";
            }
            o << "</tr>\n";
        }
        o << "</tbody></table>\n</div>\n";
    };
    if (res.board_audit.test_access) test_access(*res.board_audit.test_access);
    if (const auto& dft = res.board_audit.dft_coverage) {
        o << "<h2>Assembly fault coverage</h2>\n<div class=\"panel\"><p>Revision " << html_escape(dft->revision)
          << " &middot; Covered " << dft->covered << " of " << dft->faults.size() << " required faults</p>\n"
          << "<p>Uncovered nets";
        for (const auto& net : dft->uncovered_nets) o << " " << html_escape(net);
        o << "</p><p>unknown_bsdl";
        for (const auto& ref : dft->unknown_bsdl) o << " " << html_escape(ref);
        o << "</p>\n";
        for (const auto& [ref, entity] : dft->entities)
            o << "<p>" << html_escape(ref) << " &middot; " << html_escape(entity) << "</p>\n";
        for (const auto& pin : dft->endpoints)
            o << "<p>" << html_escape(pin.ref) << "." << html_escape(pin.pin) << " " << html_escape(pin.net)
              << (pin.access.control ? " control" : "") << (pin.access.observe ? " observe" : "") << "</p>\n";
        o << "<table><thead><tr><th>Reference</th><th>Net</th><th>Fault</th><th>Coverage</th>"
          << "<th>Method, stimulus, observation, limit, status and recorded result</th></tr></thead><tbody>\n";
        for (const auto& f : dft->faults) {
            o << "<tr><td>" << html_escape(f.ref) << "</td><td>" << html_escape(f.net) << "</td><td>"
              << html_escape(f.fault) << "</td><td>" << (f.covered ? "Covered" : "Uncovered") << "</td><td>";
            for (const auto& check : f.checks) {
                o << html_escape(check.method) << " &middot; " << html_escape(check.stimulus) << " &middot; "
                  << html_escape(check.observation) << " &middot; " << html_escape(check.limit)
                  << " &middot; " << html_escape(check.status);
                if (const auto& result = check.result)
                    o << " &middot; " << html_escape(result->evidence_id) << " (revision "
                      << html_escape(result->revision) << (result->detected ? ", detected)" : ", not detected)");
                else o << " (planned)";
                o << "<br>";
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table></div>\n";
        for (const auto& [method, access] : dft->fixtures) {
            o << "<h3>" << html_escape(method) << "</h3>\n";
            test_access(access);
        }
    }

    // Pins without a connection (plan item 379)
    const auto& open_pins = res.board_audit.open_pins;
    o << "<h2>Pins without a connection</h2>\n<div class=\"panel\">\n<p class=\"meta\">Status: "
      << open_pins.status() << " &middot; Pins checked: " << open_pins.pins_checked
      << " &middot; Open inputs: " << open_pins.findings.size()
      << " &middot; Other open pins (notes): " << open_pins.notes.size() << "</p>\n";
    if (const auto reason = open_pins.reason(); !reason.empty()) o << "<p>" << html_escape(reason) << "</p>\n";
    if (!open_pins.findings.empty() || !open_pins.notes.empty() || !open_pins.unnumbered.empty()) {
        o << "<table><thead><tr><th>Code</th><th>Part</th><th>Pin</th><th>Pin name</th><th>Pin type</th>"
          << "<th>Position (mm)</th></tr></thead><tbody>\n";
        for (const auto* list : {&open_pins.findings, &open_pins.notes, &open_pins.unnumbered}) {
            for (const auto& f : *list) {
                o << "<tr><td><code>" << open_pin_code_name(f.issue) << "</code></td><td>"
                  << html_escape(f.reference + " " + f.value) << "</td><td><code>" << html_escape(f.pad_number)
                  << "</code></td><td><code>" << html_escape(f.pin_function) << "</code></td><td>"
                  << html_escape(f.pin_type) << "</td><td class=\"num\">(" << html_num(f.position_um.x / 1000, 3)
                  << ", " << html_num(f.position_um.y / 1000, 3) << ") " << html_escape(f.layer) << "</td></tr>\n";
            }
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    // 5. Semantic Silkscreen Audit (Item 197)
    o << "<h2>Semantic Silkscreen Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Polarized parts checked: "
      << res.board_audit.semantic_silkscreen.polarized_components_checked
      << " &middot; Connectors checked: " << res.board_audit.semantic_silkscreen.connectors_checked
      << " &middot; Polarity labels checked: " << res.board_audit.semantic_silkscreen.polarity_labels_checked
      << "</p>\n";
    if (ss_findings.empty()) {
        o << "<p class=\"empty\">No marker or label errors. See the polarity evidence for unassessed terminals.</p>\n";
    } else {
        o << "<table><thead><tr><th>Kind</th><th>Ref:Pin</th><th>Net</th><th>Glyph</th>"
          << "<th>Layer</th><th>Position (mm)</th><th>Target / Other (mm)</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& f : ss_findings) {
            const std::string ref_pin = f.pin_number.empty() ? f.component_ref
                                                             : (f.component_ref + ":" + f.pin_number);
            const std::string glyph = f.glyph_text.empty() ? f.glyph_kind
                                                           : (f.glyph_kind + " '" + f.glyph_text + "'");
            o << "<tr><td><code>" << html_escape(semantic_silkscreen_kind_name(f.kind)) << "</code></td>"
              << "<td><code>" << html_escape(ref_pin) << "</code></td>"
              << "<td><code>" << html_escape(f.net_name.empty() ? "-" : f.net_name) << "</code></td>"
              << "<td><code>" << html_escape(glyph) << "</code></td>"
              << "<td><code>" << html_escape(f.layer) << "</code></td>"
              << "<td class=\"num\">(" << html_num(f.position_um.x / 1000.0, 3) << ", "
              << html_num(f.position_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << html_opt_num(f.distance_to_target_um, 0.001, 3) << " / "
              << html_opt_num(f.distance_to_nearest_other_um, 0.001, 3) << "</td>"
              << "<td>" << html_escape(f.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    const auto& decisions = res.board_audit.semantic_silkscreen.polarity_decisions;
    if (!decisions.empty()) {
        o << "<h3>Polarity evidence</h3><table><thead><tr><th>Ref</th><th>Pad name</th>"
          << "<th>Schematic pin function</th><th>Net</th><th>Label</th><th>Polarity</th>"
          << "<th>Reason</th></tr></thead><tbody>\n";
        for (const auto& d : decisions) {
            o << "<tr><td>" << html_escape(d.component_ref) << "</td><td>" << html_escape(d.pad_name)
              << "</td><td>" << html_escape(d.pin_function) << "</td><td>" << html_escape(d.net_name)
              << "</td><td>" << html_escape(d.glyph_text) << "</td><td>" << html_escape(d.polarity)
              << "</td><td>" << html_escape(d.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";
    const auto& entries = res.board_audit.passive_entry;
    o << "<h2>Small passive parts</h2><p>Unequal entries (advisory) " << entries.findings.size()
      << " of " << entries.checked << ". Maximum body " << entries.profile.max_body_mm
      << " mm. Ratio limit " << entries.profile.max_ratio << ". Missing body dimensions "
      << entries.missing_body << ". Unsupported pad pairs " << entries.unsupported_pads << ".</p>\n";
    for (const auto& f : entries.findings) {
        o << "<p>" << html_escape(f.reference);
        if (!f.pads[0].widths_um.empty() && !f.pads[1].widths_um.empty())
            o << " (width ratio " << f.width_ratio << ")";
        for (const auto& pad : f.pads) {
            o << " &middot; Pad " << html_escape(pad.pad) << ", " << pad.widths_um.size()
              << (pad.widths_um.size() == 1 ? " entry" : " entries");
            if (!pad.widths_um.empty()) {
                o << ", " << pad.min_width_um;
                if (pad.min_width_um != pad.max_width_um) o << " to " << pad.max_width_um;
                o << " &micro;m";
            }
            if (pad.solid) o << ", solid";
            if (pad.thermal) o << ", thermal";
        }
        o << "</p>\n";
    }
    // 4b. Plane Antipad Slots & Same-Net Etching Slivers
    o << render_antipad_sliver_audit_html(res.board_audit.antipad_sliver);

    // 4b2. Parallel Runs and Backward Coupling (plan item 338)
    o << render_parallel_runs_html(res.board_audit.parallel_runs);

    // 4b3. Named xSignals (plan item 408)
    o << render_xsignal_audit_html(res.board_audit.xsignals);

    // 4c. Switching Commutation-Loop Copper Geometry & Partial Inductance
    o << render_commutation_loop_audit_html(res.board_audit.commutation_loops, &res.finding_witnesses.geometry);

    // 4d. Unified EMC Pre-Compliance Screening (plan item 406)
    o << render_emc_audit_html(res.board_audit.emc);

    // 5. Fab Drill Violations
    o << "<h2>Fab Drill Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Limits: [" << html_num(res.fab_drills.options.min_drill_um / 1000.0, 3)
      << " mm, " << html_num(res.fab_drills.options.max_drill_um / 1000.0, 3)
      << " mm] &middot; Checked: " << res.fab_drills.total_drills_checked
      << " (" << res.fab_drills.pth_pad_drills_checked << " PTH, "
      << res.fab_drills.npth_pad_drills_checked << " NPTH, "
      << res.fab_drills.via_drills_checked << " vias)</p>\n";
    if (fab_viols.empty()) {
        o << "<p class=\"empty\">All checked drill diameters are within the limits.</p>\n";
    } else {
        o << "<table><thead><tr><th>Rule</th><th>Entity</th><th>Ref:Pad</th><th>Net</th>"
          << "<th>Position (mm)</th><th>Drill (mm)</th><th>Limit (mm)</th><th>Message</th></tr></thead><tbody>\n";
        for (const auto& v : fab_viols) {
            const std::string ref_pad = v.footprint_ref.empty() ? "-" : (v.footprint_ref + ":" + v.pad_number);
            o << "<tr><td><code>" << html_escape(v.rule_id) << "</code></td>"
              << "<td>" << html_escape(drill_entity_kind_name(v.entity_kind)) << "</td>"
              << "<td><code>" << html_escape(ref_pad) << "</code></td>"
              << "<td><code>" << html_escape(v.net_name) << "</code></td>"
              << "<td class=\"num\">(" << html_num(v.position_um.x / 1000.0, 3) << ", "
              << html_num(v.position_um.y / 1000.0, 3) << ")</td>"
              << "<td class=\"num\">" << html_num(v.drill_um / 1000.0, 3) << "</td>"
              << "<td class=\"num\">" << html_num(v.limit_um / 1000.0, 3) << "</td>"
              << "<td>" << html_escape(v.message) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    const auto& drills = res.fab_drills;
    const auto& corners = res.board_audit.inside_corners;
    o << "<h2>Fabrication advice</h2>\n<div class=\"panel\">\n"
      << "<p>Drill aspect ratio (" << drills.aspect_status() << "). Checked " << drills.aspect_checked
      << ". Skipped " << drills.aspect_skipped << ". Maximum allowed "
      << html_num(drills.options.max_aspect_ratio, 6) << ". Highest measured "
      << (drills.worst_aspect_ratio ? html_num(*drills.worst_aspect_ratio, 6) : "N/A") << ".</p>\n"
      << "<p>Inside corner radius (" << corners.status() << "). Checked " << corners.checked
      << ". Skipped " << corners.skipped << ". Minimum allowed "
      << html_num(corners.min_radius_um / 1000, 6) << " mm. Smallest measured "
      << (corners.smallest_um ? html_num(*corners.smallest_um / 1000, 6) + " mm" : "N/A") << ".</p>\n";
    if (!drills.aspect_findings.empty() || !corners.findings.empty()) {
        o << "<table><thead><tr><th>Rule</th><th>Position (mm)</th><th>Measured</th>"
          << "<th>Limit</th></tr></thead><tbody>\n";
        for (const auto& f : drills.aspect_findings) {
            o << "<tr data-rule-id=\"fab-rules.max-drill-aspect\" data-object-id=\""
              << html_escape(f.object_id) << "\" data-layer=\"" << html_escape(f.layer_span)
              << "\"><td>fab-rules.max-drill-aspect</td><td>" << html_num(f.position_um.x / 1000, 6)
              << ", " << html_num(f.position_um.y / 1000, 6) << "</td><td>"
              << html_num(f.depth_um / 1000, 6) << " mm / " << html_num(f.diameter_um / 1000, 6)
              << " mm = " << html_num(f.ratio, 6) << "</td><td>"
              << html_num(drills.options.max_aspect_ratio, 6) << "</td></tr>\n";
        }
        for (const auto& f : corners.findings) {
            o << "<tr data-rule-id=\"fab-rules.min-inside-radius\" data-object-id=\""
              << html_escape(f.object_id) << "\" data-layer=\"" << html_escape(f.layer)
              << "\"><td>fab-rules.min-inside-radius</td><td>" << html_num(f.position_um.x / 1000, 6)
              << ", " << html_num(f.position_um.y / 1000, 6) << "</td><td>"
              << html_num(f.radius_um / 1000, 6) << " mm</td><td>"
              << html_num(corners.min_radius_um / 1000, 6) << " mm</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    // 5b. Object-linked witness viewer and electrical-intent obligations (Item 170)
    o << render_finding_witness_html_section(res.finding_witnesses, &res.verdict);

    // 6. Decoupling Proximity Audit
    o << "<h2>Decoupling Proximity Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Limit: " << html_num(res.decoupling.options.max_distance_mm, 2)
      << " mm &middot; Active ICs: " << res.decoupling.active_ics_checked
      << " &middot; Supply pins coupled: " << res.decoupling.coupled_ic_supply_pins << "/"
      << res.decoupling.total_ic_supply_pins_checked << " &middot; Caps found: "
      << res.decoupling.decoupling_caps_found << "</p>\n";
    if (dc_findings.empty()) {
        o << "<p class=\"empty\">All checked IC supply pins meet decoupling proximity rules.</p>\n";
    } else {
        o << "<table><thead><tr><th>Rule</th><th>IC:Pin</th><th>Net</th><th>Nearest Cap</th>"
          << "<th>Euclidean (mm)</th><th>Routed (mm)</th><th>Limit (mm)</th><th>Message</th></tr></thead><tbody>\n";
        for (const auto& f : dc_findings) {
            o << "<tr><td><code>" << html_escape(f.rule_id) << "</code></td>"
              << "<td><code>" << html_escape(f.ic_ref + ":" + f.pin_number) << "</code></td>"
              << "<td><code>" << html_escape(f.net_name) << "</code></td>"
              << "<td><code>" << html_escape(f.nearest_cap_ref.empty() ? "-" : f.nearest_cap_ref) << "</code></td>"
              << "<td class=\"num\">" << html_opt_num(f.euclidean_distance_um, 0.001, 3) << "</td>"
              << "<td class=\"num\">" << html_opt_num(f.routed_distance_um, 0.001, 3) << "</td>"
              << "<td class=\"num\">" << html_num(f.threshold_um / 1000.0, 3) << "</td>"
              << "<td>" << html_escape(f.message) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    o << "</div>\n";

    // 6b. Fabrication Profile Audit (Hole-Class Rules and Process Surcharges)
    const auto& fp_aud = res.board_audit.fab_profile;
    const auto fp_unchecked = fp_aud.unchecked_limit_names();
    const std::string fp_source = fp_aud.profile.source.empty() ? "built-in" : fp_aud.profile.source;
    o << "<h2>Fabrication Profile Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">"
      << (fp_aud.profile.is_user_supplied() ? "User-supplied limits: " : "Profile: ")
      << "<code>" << html_escape(fp_aud.profile.id)
      << "</code> &middot; Source: <code>" << html_escape(fp_source)
      << "</code> &middot; Version " << html_escape(fp_aud.profile.version);
    if (!fp_aud.profile.effective_date.empty()) {
        o << " (dated " << html_escape(fp_aud.profile.effective_date) << ")";
    }
    o << " &middot; Holes checked: " << fp_aud.pth_holes_checked << " PTH, "
      << fp_aud.via_holes_checked << " via, " << fp_aud.npth_holes_checked << " NPTH"
      << " &middot; Hard limits: " << fp_aud.hard_limit_findings.size()
      << " &middot; Unchecked limits: " << fp_unchecked.size()
      << " &middot; Process surcharges: " << fp_aud.surcharge_findings.size()
      << " &middot; " << html_escape(fp_aud.profile.price_disclaimer) << "</p>\n"
      << "<p class=\"meta\">Via protection types that the profile lists: ";
    if (fp_aud.profile.via_protection_types.empty()) {
        o << "none specified";
    } else {
        for (std::size_t i = 0; i < fp_aud.profile.via_protection_types.size(); ++i)
            o << (i ? ", " : "") << via_protection_type_name(fp_aud.profile.via_protection_types[i]);
    }
    o << " &middot; " << (fp_aud.profile.via_protection_confirmed ? "Source: " : "<strong>Not confirmed</strong>: ")
      << html_escape(fp_aud.profile.via_protection_source) << "</p>\n";
    if (!fp_aud.profile.sources.empty()) {
        if (fp_aud.copper_assumed && !fp_aud.profile.is_user_supplied())
            o << "<p>Missing copper thicknesses use the profile assumption.</p>\n";
        o << "<details><summary>Sources and conditions for " << html_escape(fp_aud.profile.layer_scope)
          << " copper layers</summary><table><thead><tr><th>Limit</th><th>Conditions</th>"
             "<th>" << (fp_aud.profile.is_user_supplied() ? "Origin" : "Supplier page")
          << "</th><th>Read on</th></tr></thead><tbody>\n";
        const auto strip_url_schemes = [](std::string_view text) {
            std::string out;
            out.reserve(text.size());
            for (std::size_t pos = 0; pos < text.size();) {
                if (text.substr(pos).starts_with("https://")) {
                    pos += 8;
                } else if (text.substr(pos).starts_with("http://")) {
                    pos += 7;
                } else {
                    out.push_back(text[pos++]);
                }
            }
            return out;
        };
        for (const auto& source : fp_aud.profile.sources) {
            o << "<tr><td>" << html_escape(source.limit) << "</td><td>"
              << (source.confirmed ? "" : "<strong>Not confirmed</strong> ")
              << html_escape(strip_url_schemes(source.conditions)) << "</td><td>"
              << html_escape(strip_url_schemes(source.page))
              << "</td><td>" << html_escape(source.read_on) << "</td></tr>\n";
        }
        o << "</tbody></table></details>\n";
    }
    o << "<h3>Unchecked Limits</h3>\n";
    if (fp_unchecked.empty()) {
        o << "<p class=\"meta\">None.</p>\n";
    } else {
        o << "<p class=\"meta\">Omitted or unconfirmed limits are not passes: ";
        for (std::size_t i = 0; i < fp_unchecked.size(); ++i) {
            if (i) o << ", ";
            o << "<code>" << html_escape(fp_unchecked[i]) << "</code>";
        }
        o << "</p>\n";
    }
    if (!fp_aud.limits_not_checked.empty()) {
        o << "<h3>Limits Not Checked</h3>\n"
          << "<table><thead><tr><th>Limit</th><th>Extent</th><th>Objects</th><th>Reason</th></tr></thead><tbody>\n";
        for (const auto& g : fp_aud.limits_not_checked) {
            o << "<tr><td><code>" << html_escape(g.limit) << "</code></td><td>"
              << (g.partial ? "Partly checked" : "Not checked") << "</td><td class=\"num\">"
              << (g.count > 0 ? std::to_string(g.count) : "-") << "</td><td>" << html_escape(g.reason) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!fp_aud.hard_limit_findings.empty()) {
        o << "<h3>Hard Capability Limits</h3>\n"
          << "<table><thead><tr><th>Code</th><th>Layer</th><th>Subject</th><th>Other</th>"
          << "<th>Measured (mm)</th><th>Limit (mm)</th><th>Confirmed</th><th>Position (mm)</th></tr></thead><tbody>\n";
        for (const auto& f : fp_aud.hard_limit_findings) {
            o << "<tr><td><code>" << html_escape(f.code) << "</code></td>"
              << "<td><code>" << html_escape(f.layer) << "</code></td>"
              << "<td><code>" << html_escape(f.subject) << "</code></td>"
              << "<td><code>" << html_escape(f.other.empty() ? "-" : f.other) << "</code></td>"
              << "<td class=\"num\">" << html_num(f.measured_um / 1000.0, 4) << "</td>"
              << "<td class=\"num\">" << html_num(f.limit_um / 1000.0, 4) << "</td>"
              << "<td>" << (fp_aud.profile.finding_confirmed(f.code) ? "yes" : "no") << "</td>"
              << "<td class=\"num\">(" << html_num(f.x_um / 1000.0, 3) << ", "
              << html_num(f.y_um / 1000.0, 3) << ")</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!fp_aud.surcharge_findings.empty()) {
        o << "<h3>Process Options and Surcharges</h3>\n"
          << "<table><thead><tr><th>Code</th><th>Option</th><th>Layer</th><th>Subject</th>"
          << "<th>Drill / Pad (mm)</th><th>Overlap</th><th>Position (mm)</th></tr></thead><tbody>\n";
        for (const auto& s : fp_aud.surcharge_findings) {
            o << "<tr><td><code>" << html_escape(s.code) << "</code></td>"
              << "<td><code>" << html_escape(s.process_option) << "</code></td>"
              << "<td><code>" << html_escape(s.layer) << "</code></td>"
              << "<td><code>" << html_escape(s.subject) << "</code></td>"
              << "<td class=\"num\">" << html_num(s.drill_um / 1000.0, 3) << " / "
              << html_num(s.pad_um / 1000.0, 3) << "</td>"
              << "<td><code>" << html_escape(s.overlap_target.empty() ? "-" : s.overlap_target) << "</code></td>"
              << "<td class=\"num\">(" << html_num(s.x_um / 1000.0, 3) << ", "
              << html_num(s.y_um / 1000.0, 3) << ")</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (!fp_aud.via_protection_findings.empty()) {
        o << "<h3>Via Protection</h3>\n"
          << "<table><thead><tr><th>Code</th><th>Type</th><th>Subject</th><th>Overlap</th>"
          << "<th>Message</th></tr></thead><tbody>\n";
        for (const auto& f : fp_aud.via_protection_findings) {
            o << "<tr><td><code>" << html_escape(f.code) << "</code></td>"
              << "<td><code>" << html_escape(f.type) << "</code></td>"
              << "<td><code>" << html_escape(f.subject) << "</code></td>"
              << "<td><code>" << html_escape(f.overlap_target.empty() ? "-" : f.overlap_target) << "</code></td>"
              << "<td>" << html_escape(f.message) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }
    if (fp_aud.hard_limit_findings.empty() && fp_aud.surcharge_findings.empty() &&
        fp_aud.via_protection_findings.empty()) {
        o << "<p class=\"empty\">No hard limits or process surcharges triggered for the checks that this audit made.</p>\n";
    }
    o << "</div>\n";

    // 7. Teardrop Telemetry
    o << "<h2>Teardrop Telemetry</h2>\n<div class=\"panel\">\n";
    if (!res.teardrops) {
        o << "<p class=\"empty\">No teardrop edits applied.</p>\n";
    } else {
        const auto& td = *res.teardrops;
        const auto gen = sorted_generated_teardrops(td.generated);
        const auto skp = sorted_skipped_teardrops(td.skipped);
        o << "<p class=\"meta\">Evaluated " << td.junctions_evaluated
          << " junctions &middot; Generated " << td.teardrops_generated
          << " (" << td.pad_teardrops_generated << " pad, " << td.via_teardrops_generated
          << " via) &middot; Param blocks updated: " << td.pad_param_blocks_updated << " pad, "
          << td.via_param_blocks_updated << " via &middot; Skipped: " << td.skipped_for_clearance
          << " clearance, " << td.skipped_by_filter_ratio << " filter, " << td.skipped_too_short
          << " short, " << td.skipped_existing << " existing, " << td.skipped_disabled << " disabled.</p>\n";

        if (!gen.empty()) {
            o << "<h3>Generated Teardrops</h3>\n"
              << "<table><thead><tr><th>Anchor</th><th>Ref:Pad</th><th>Net</th><th>Layer</th>"
              << "<th>Position (mm)</th><th>Length (mm)</th><th>Base Width (mm)</th><th>UUID</th></tr></thead><tbody>\n";
            for (const auto& g : gen) {
                const std::string ref_pad = g.footprint_ref.empty() ? "-" : (g.footprint_ref + ":" + g.pad_number);
                o << "<tr><td>" << html_escape(teardrop_anchor_kind_name(g.anchor_kind)) << "</td>"
                  << "<td><code>" << html_escape(ref_pad) << "</code></td>"
                  << "<td><code>" << html_escape(g.net_name) << "</code></td>"
                  << "<td><code>" << html_escape(g.layer) << "</code></td>"
                  << "<td class=\"num\">(" << html_num(g.anchor_pos_um.x / 1000.0, 3) << ", "
                  << html_num(g.anchor_pos_um.y / 1000.0, 3) << ")</td>"
                  << "<td class=\"num\">" << html_num(g.length_um / 1000.0, 3) << "</td>"
                  << "<td class=\"num\">" << html_num(g.base_width_um / 1000.0, 3) << "</td>"
                  << "<td><code>" << html_escape(g.zone_uuid) << "</code></td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
        if (!skp.empty()) {
            o << "<h3>Skipped Junctions</h3>\n"
              << "<table><thead><tr><th>Reason</th><th>Anchor</th><th>Ref:Pad</th><th>Net</th>"
              << "<th>Layer</th><th>Req / Obs Clr (mm)</th><th>Detail</th></tr></thead><tbody>\n";
            for (const auto& s : skp) {
                const std::string ref_pad = s.footprint_ref.empty() ? "-" : (s.footprint_ref + ":" + s.pad_number);
                o << "<tr><td><code>" << html_escape(teardrop_skip_reason_name(s.reason)) << "</code></td>"
                  << "<td>" << html_escape(teardrop_anchor_kind_name(s.anchor_kind)) << "</td>"
                  << "<td><code>" << html_escape(ref_pad) << "</code></td>"
                  << "<td><code>" << html_escape(s.net_name) << "</code></td>"
                  << "<td><code>" << html_escape(s.layer) << "</code></td>"
                  << "<td class=\"num\">" << html_num(s.required_clearance_um / 1000.0, 3) << " / "
                  << html_num(s.observed_clearance_um / 1000.0, 3) << "</td>"
                  << "<td>" << html_escape(s.detail) << "</td></tr>\n";
            }
            o << "</tbody></table>\n";
        }
    }
    o << "</div>\n</div>\n</body>\n</html>\n";
    return o.str();
}

}  // namespace kr
