// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/audit_report.hpp"

#include <algorithm>
#include <charconv>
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

#include "kr/dru_rules.hpp"
#include "kr/geometry.hpp"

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

// ---------------------------------------------------------------------------
// Routed copper `(arc ...)` extraction (matches src/board_audit.cpp)
// ---------------------------------------------------------------------------

Vec2 parse_xy_mm(const KiCadSExpr* node) {
    if (!node || node->size() < 3) return {0.0, 0.0};
    return {node->number_at(1) * 1000.0, node->number_at(2) * 1000.0};
}

std::vector<Vec2> sample_arc_points(Vec2 p0, Vec2 pm, Vec2 p1, double max_sagitta_um) {
    const double d = 2.0 * (p0.x * (pm.y - p1.y) + pm.x * (p1.y - p0.y) + p1.x * (p0.y - pm.y));
    if (std::abs(d) < 1e-9) return {p0, p1};
    const double p0_2 = p0.x * p0.x + p0.y * p0.y;
    const double pm_2 = pm.x * pm.x + pm.y * pm.y;
    const double p1_2 = p1.x * p1.x + p1.y * p1.y;
    const Vec2 center{
        (p0_2 * (pm.y - p1.y) + pm_2 * (p1.y - p0.y) + p1_2 * (p0.y - pm.y)) / d,
        (p0_2 * (p1.x - pm.x) + pm_2 * (p0.x - p1.x) + p1_2 * (pm.x - p0.x)) / d,
    };
    const double rad = norm(p0 - center);
    if (!std::isfinite(rad) || rad <= kConnectTolUm || rad > 1e7) return {p0, p1};

    auto norm_pos_angle = [](double a) {
        double r = std::fmod(a, 2.0 * kPi);
        if (r < 0.0) r += 2.0 * kPi;
        return r;
    };
    const double a0 = std::atan2(p0.y - center.y, p0.x - center.x);
    const double am = std::atan2(pm.y - center.y, pm.x - center.x);
    const double a1 = std::atan2(p1.y - center.y, p1.x - center.x);
    const double dm_ccw = norm_pos_angle(am - a0);
    const double d1_ccw = norm_pos_angle(a1 - a0);
    const double sweep = (dm_ccw <= d1_ccw) ? d1_ccw : -(2.0 * kPi - d1_ccw);
    const double abs_sweep = std::abs(sweep);
    if (abs_sweep <= 1e-9) return {p0, p1};

    const double cos_half = std::clamp(1.0 - max_sagitta_um / rad, -1.0, 1.0);
    const double max_step = std::max(1e-3, 2.0 * std::acos(cos_half));
    const int n_steps = std::clamp(static_cast<int>(std::ceil(abs_sweep / max_step)), 2, 128);
    const double step = sweep / static_cast<double>(n_steps);

    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(n_steps) + 1);
    pts.push_back(p0);
    for (int i = 1; i <= n_steps; ++i) {
        pts.push_back((i == n_steps)
                          ? p1
                          : Vec2{center.x + rad * std::cos(a0 + step * static_cast<double>(i)),
                                 center.y + rad * std::sin(a0 + step * static_cast<double>(i))});
    }
    return pts;
}

std::vector<KiCadSegment> extract_routed_arc_segments(const KiCadPcb& pcb) {
    std::vector<KiCadSegment> out;
    if (!pcb.root.is_list) return out;

    std::map<int, std::string> net_by_id;
    for (const auto& n : pcb.nets) {
        net_by_id[n.id] = n.name;
    }

    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        const KiCadSExpr& item = pcb.root.items[i];
        if (!item.is_list || item.head() != "arc") continue;
        const auto* st = item.find("start");
        const auto* md = item.find("mid");
        const auto* en = item.find("end");
        const auto* wnode = item.find("width");
        const auto* lnode = item.find("layer");
        if (!st || !en || !wnode || !lnode || wnode->size() < 2 || lnode->size() < 2) continue;

        const double width_um = wnode->number_at(1) * 1000.0;
        if (!std::isfinite(width_um) || width_um <= 0.0) continue;
        const std::string layer = lnode->atom_at(1);

        int net_id = 0;
        std::string net_name;
        if (const auto* nnode = item.find("net"); nnode && nnode->size() >= 2) {
            const std::string raw = nnode->atom_at(1);
            if (!raw.empty()) {
                int parsed_id = 0;
                const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), parsed_id);
                if (ec == std::errc{} && ptr == raw.data() + raw.size()) {
                    net_id = parsed_id;
                    auto it = net_by_id.find(parsed_id);
                    if (it != net_by_id.end()) net_name = it->second;
                } else {
                    net_name = raw;
                }
            }
        }
        std::string uuid;
        if (const auto* unode = item.find("uuid"); unode && unode->size() >= 2) {
            uuid = unode->atom_at(1);
        } else if (const auto* tnode = item.find("tstamp"); tnode && tnode->size() >= 2) {
            uuid = tnode->atom_at(1);
        }

        const Vec2 p0 = parse_xy_mm(st);
        const Vec2 p1 = parse_xy_mm(en);
        const std::vector<Vec2> pts = md ? sample_arc_points(p0, parse_xy_mm(md), p1, 2.0)
                                         : std::vector<Vec2>{p0, p1};
        for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
            if (norm(pts[k + 1] - pts[k]) <= kConnectTolUm) continue;
            KiCadSegment seg;
            seg.start_um = pts[k];
            seg.end_um = pts[k + 1];
            seg.width_um = width_um;
            seg.layer = layer;
            seg.net_id = net_id;
            seg.net_name = net_name;
            seg.uuid = uuid;
            seg.top_level_index = i;
            out.push_back(std::move(seg));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Candidate-specific DRU & copper violation checks for ImprovementGate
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

void evaluate_candidate_dru_violations(const KiCadPcb& pcb,
                                       const KiCadDesignRules* rules,
                                       const UnifiedAuditOptions& opt,
                                       const std::vector<KiCadSegment>& arc_segs,
                                       BoardGrade& grade) {
    const KiCadDesignRules empty_rules;
    const KiCadDesignRules& eff_rules = rules ? *rules : empty_rules;
    DruEngineConfig cfg;
    cfg.raw_dru_text = opt.raw_dru_text;
    const DruRuleEngine eng = DruRuleEngine::compile(pcb, eff_rules, cfg);

    std::set<std::string> viol_set;
    auto add_viol = [&](std::string id) { viol_set.insert(std::move(id)); };

    if (!eng.ok()) {
        for (const auto& e : eng.errors()) {
            add_viol("dru:compile_error:" + e);
        }
    }

    // 1. Check non-keepout zones (including generated teardrop zones) against DRU disallow
    //    rules, keepouts, and (for teardrop zones) foreign copper clearance.
    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const KiCadZone& z = pcb.zones[zi];
        if (z.is_keepout) continue;
        const std::string zkey = stable_entity_key(z.uuid, zi);
        const int ni = eng.net_index(z.net_name);
        const bool is_td = zone_is_teardrop(pcb, z);

        struct ZonePolyRef {
            std::string layer;
            const std::vector<Vec2>* pts = nullptr;
        };
        std::vector<ZonePolyRef> polys;
        if (!z.filled_polygons.empty()) {
            for (const auto& fp : z.filled_polygons) {
                if (fp.pts_um.size() >= 3) polys.push_back({fp.layer, &fp.pts_um});
            }
        } else if (z.outline_um.size() >= 3) {
            for (const auto& l : expand_zone_layers(pcb, z.layers)) {
                polys.push_back({l, &z.outline_um});
            }
        }

        for (const auto& zp : polys) {
            const int li = eng.layer_index(zp.layer);
            const auto& pts = *zp.pts;
            Vec2 centroid{0.0, 0.0};
            for (const auto& p : pts) centroid = centroid + p;
            centroid = centroid * (1.0 / static_cast<double>(pts.size()));

            if (const DisallowCheck dc = eng.query_disallow(DruItemType::Zone, ni, li, centroid);
                dc.disallowed) {
                add_viol("dru:disallow:zone:" + dc.rule_name + ":" + z.net_name + ":" + zp.layer + ":" + zkey);
            }
            for (std::size_t k = 0; k < pts.size(); ++k) {
                const Vec2 a = pts[k];
                const Vec2 b = pts[(k + 1) % pts.size()];
                if (const DisallowCheck dc = eng.query_disallow(DruItemType::Zone, ni, li, a, std::make_pair(a, b));
                    dc.disallowed) {
                    add_viol("dru:disallow:zone:" + dc.rule_name + ":" + z.net_name + ":" + zp.layer + ":" + zkey);
                }
                std::string blocking;
                if (eng.is_segment_blocked_by_keepout(a, b, 0.0, 0.0, li, KeepoutQueryKind::CopperPour, ni,
                                                      &blocking)) {
                    add_viol("dru:keepout:zone:" + blocking + ":" + z.net_name + ":" + zp.layer + ":" + zkey);
                }
            }

            // Clearance guard for teardrop zones against foreign pads/tracks/vias on the same layer.
            if (is_td) {
                const Shape zshape = Shape::polygon(pts);
                const Box zbox = zshape.bbox();
                for (const auto& fp : pcb.footprints) {
                    for (const auto& pad : fp.pads) {
                        if (pad.pad_type == "np_thru_hole" || !pad.on_layer(zp.layer)) continue;
                        if (!z.net_name.empty() && pad.net_name == z.net_name) continue;
                        ClearanceQuery cq;
                        cq.net_a = ni;
                        cq.net_b = eng.net_index(pad.net_name);
                        cq.layer_idx = li;
                        cq.type_a = DruItemType::Zone;
                        cq.type_b = DruItemType::Pad;
                        cq.point_um = centroid;
                        cq.point_b_um = pad.position_um;
                        cq.pad_uuid_b = pad.uuid;
                        cq.footprint_ref_b = fp.reference;
                        const double req = eng.query_clearance(cq).effective_um;
                        if (req <= 0.0) continue;
                        const Shape psh = pad.copper_shape_world();
                        if (!boxes_overlap(zbox, psh.bbox(), req)) continue;
                        if (dist_shape_shape(zshape, psh) + kConnectTolUm < req) {
                            add_viol("dru:clearance:teardrop_pad:" + zkey + ":" + fp.reference + ":" + pad.pad_number);
                        }
                    }
                }
                auto check_foreign_seg = [&](const KiCadSegment& seg, std::size_t si) {
                    if (seg.layer != zp.layer) return;
                    if (!z.net_name.empty() && seg.net_name == z.net_name) return;
                    ClearanceQuery cq;
                    cq.net_a = ni;
                    cq.net_b = eng.net_index(seg.net_name);
                    cq.layer_idx = li;
                    cq.type_a = DruItemType::Zone;
                    cq.type_b = DruItemType::Track;
                    cq.point_um = centroid;
                    cq.segment_b_um = std::make_pair(seg.start_um, seg.end_um);
                    const double req = eng.query_clearance(cq).effective_um;
                    if (req <= 0.0) return;
                    Box sb;
                    sb.add(seg.start_um);
                    sb.add(seg.end_um);
                    if (!boxes_overlap(zbox, sb.inflated(0.5 * seg.width_um), req)) return;
                    const double gap = dist_segment_shape(seg.start_um, seg.end_um, zshape) - 0.5 * seg.width_um;
                    if (gap + kConnectTolUm < req) {
                        add_viol("dru:clearance:teardrop_track:" + zkey + ":" + stable_entity_key(seg.uuid, si));
                    }
                };
                for (std::size_t si = 0; si < pcb.segments.size(); ++si) check_foreign_seg(pcb.segments[si], si);
                for (std::size_t si = 0; si < arc_segs.size(); ++si) check_foreign_seg(arc_segs[si], si);
            }
        }
    }

    // 2. Check tracks (segments + routed arcs) against DRU disallow rules and keepouts.
    auto check_track_dru = [&](const KiCadSegment& s, std::size_t idx, const char* tag) {
        const int li = eng.layer_index(s.layer);
        const int ni = eng.net_index(s.net_name);
        const Vec2 mid = (s.start_um + s.end_um) * 0.5;
        const std::string skey = stable_entity_key(s.uuid, idx);
        if (const DisallowCheck dc = eng.query_disallow(DruItemType::Track, ni, li, mid,
                                                        std::make_pair(s.start_um, s.end_um));
            dc.disallowed) {
            add_viol(std::string("dru:disallow:") + tag + ":" + dc.rule_name + ":" + s.net_name + ":" + s.layer + ":" +
                     skey);
        }
        std::string blocking;
        if (eng.is_segment_blocked_by_keepout(s.start_um, s.end_um, 0.5 * s.width_um, 0.0, li,
                                              KeepoutQueryKind::Track, ni, &blocking)) {
            add_viol(std::string("dru:keepout:") + tag + ":" + blocking + ":" + s.net_name + ":" + s.layer + ":" +
                     skey);
        }
    };
    for (std::size_t i = 0; i < pcb.segments.size(); ++i) check_track_dru(pcb.segments[i], i, "track");
    for (std::size_t i = 0; i < arc_segs.size(); ++i) check_track_dru(arc_segs[i], i, "arc");

    // 3. Check vias against DRU disallow rules and keepouts.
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
        if (const DisallowCheck dc = eng.query_disallow(DruItemType::Via, ni, first_li, v.position_um,
                                                        std::nullopt, {}, span_mask);
            dc.disallowed) {
            add_viol("dru:disallow:via:" + dc.rule_name + ":" + v.net_name + ":" + vkey);
        }
        std::string blocking;
        if (eng.is_via_blocked_by_keepout(v.position_um, 0.5 * v.size_um, 0.0, span_mask, ni, &blocking)) {
            add_viol("dru:keepout:via:" + blocking + ":" + v.net_name + ":" + vkey);
        }
    }

    for (const auto& vid : viol_set) {
        ++grade.drc_violations;
        grade.violation_ids.push_back(vid);
    }
}

// ---------------------------------------------------------------------------
// Disjoint-set union for pad-to-pad connectivity grading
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

void accumulate_net_connectivity(const std::string& net_name,
                                 const NetCopperGroup& grp,
                                 BoardGrade& grade) {
    const std::size_t n_pads = grp.pads.size();
    if (n_pads < 2) return;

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

    std::vector<Shape> pad_shapes;
    std::vector<Box> pad_boxes;
    pad_shapes.reserve(n_pads);
    pad_boxes.reserve(n_pads);
    for (const KiCadPad* p : pads) {
        Shape sh = p->copper_shape_world();
        pad_boxes.push_back(sh.bbox());
        pad_shapes.push_back(std::move(sh));
    }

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

    // Pad <-> Pad
    for (std::size_t i = 0; i < n_pads; ++i) {
        for (std::size_t j = i + 1; j < n_pads; ++j) {
            if (!boxes_overlap(pad_boxes[i], pad_boxes[j], kConnectTolUm)) continue;
            if (!pads_share_copper_layer(*pads[i], *pads[j])) continue;
            if (dist_shape_shape(pad_shapes[i], pad_shapes[j]) <= kConnectTolUm) {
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
        for (std::size_t si = 0; si < n_segs; ++si) {
            const KiCadSegment* s = grp.segs[si];
            if (!p->on_layer(s->layer)) continue;
            if (!boxes_overlap(pad_boxes[pi], seg_boxes[si], kConnectTolUm)) continue;
            if (dist_segment_shape(s->start_um, s->end_um, pad_shapes[pi]) <=
                0.5 * s->width_um + kConnectTolUm) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_seg + si));
            }
        }
        for (std::size_t vi = 0; vi < n_vias; ++vi) {
            const KiCadVia* v = grp.vias[vi];
            const double vr = 0.5 * v->size_um;
            Box vb;
            vb.add(v->position_um);
            if (!boxes_overlap(pad_boxes[pi], vb.inflated(vr), kConnectTolUm)) continue;
            bool shared = false;
            for (const auto& l : v->span_layers) {
                if (p->on_layer(l)) {
                    shared = true;
                    break;
                }
            }
            if (shared && dist_point_shape(v->position_um, pad_shapes[pi]) <= vr + kConnectTolUm) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_via + vi));
            }
        }
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (!p->on_layer(grp.zones[zi]->layer)) continue;
            if (!boxes_overlap(pad_boxes[pi], zone_boxes[zi], kConnectTolUm)) continue;
            if (dist_shape_shape(pad_shapes[pi], zone_shapes[zi]) <= kConnectTolUm) {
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

    std::vector<int> pad_roots(n_pads);
    std::set<int> unique_roots;
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        pad_roots[pi] = dsu.find(static_cast<int>(pi));
        unique_roots.insert(pad_roots[pi]);
    }
    const int net_total = static_cast<int>(n_pads - 1);
    const int net_unrouted = static_cast<int>(unique_roots.size() - 1);
    grade.total_connections += net_total;
    grade.unrouted_connections += net_unrouted;
    grade.routed_connections += (net_total - net_unrouted);

    // Strictly monotonic connected-pair identities: the candidate pair set E(G)
    // depends ONLY on the invariant pad count `n_pads` (never on component sizes),
    // so merging or growing any component (e.g., 16 -> 17 pads) can only ADD pair
    // identities and NEVER drop existing ones.
    //  * For n_pads <= 256: complete graph K_N (exact partition refinement check).
    //  * For n_pads > 256: deterministic O(N log N) power-of-two stride + star graph.
    std::vector<std::string> pad_ids(n_pads);
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        pad_ids[pi] = canonical_pad_id(*pads[pi], pi);
    }
    if (n_pads <= 256) {
        for (std::size_t i = 0; i < n_pads; ++i) {
            for (std::size_t j = i + 1; j < n_pads; ++j) {
                if (pad_roots[i] == pad_roots[j]) {
                    grade.connected_pair_ids.push_back(net_name + ":" + pad_ids[i] + "<->" + pad_ids[j]);
                }
            }
        }
    } else {
        for (std::size_t i = 0; i < n_pads; ++i) {
            if (i > 0 && pad_roots[0] == pad_roots[i]) {
                grade.connected_pair_ids.push_back(net_name + ":" + pad_ids[0] + "<->" + pad_ids[i]);
            }
            for (std::size_t stride = 1; i + stride < n_pads; stride <<= 1) {
                const std::size_t j = i + stride;
                if (i == 0 && j > 0) continue;  // already emitted by star above
                if (pad_roots[i] == pad_roots[j]) {
                    grade.connected_pair_ids.push_back(net_name + ":" + pad_ids[i] + "<->" + pad_ids[j]);
                }
            }
        }
    }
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

// ---------------------------------------------------------------------------
// Public API: Grading & Unified Pipeline
// ---------------------------------------------------------------------------

BoardGrade grade_kicad_pcb(const KiCadPcb& pcb,
                           const KiCadDesignRules* rules,
                           const UnifiedAuditOptions& opt) {
    BoardGrade g;
    const SiAuditReport si = pcb_has_teardrop_zones(pcb)
                                 ? audit_board_signal_integrity(pcb_without_teardrop_zones(pcb), rules, opt.board_audit.si)
                                 : audit_board_signal_integrity(pcb, rules, opt.board_audit.si);
    const HygieneAuditReport hy = audit_board_hygiene(pcb, rules, opt.board_audit.hygiene);
    const std::vector<KiCadSegment> arc_segs = extract_routed_arc_segments(pcb);

    g.via_count = static_cast<int>(pcb.vias.size());
    double wl_um = 0.0;
    for (const auto& s : pcb.segments) wl_um += s.length_um();
    for (const auto& s : arc_segs) wl_um += s.length_um();
    g.total_wirelength_um = wl_um;
    g.hygiene_findings = hy.counts.total();
    g.si_findings = static_cast<int>(si.impedance_deviations.size() +
                                     si.reference_splits.size() +
                                     si.return_via_findings.size());
    g.objective_score = compute_board_objective(pcb, &si, &hy);

    if (opt.board_audit.verdict_input) {
        g.drc_violations += std::max(0, opt.board_audit.verdict_input->drc_violations);
    }
    // Evaluate candidate-specific DRU / keepout / teardrop-clearance violations with stable IDs.
    evaluate_candidate_dru_violations(pcb, rules, opt, arc_segs, g);

    if (opt.strict_fab_drills) {
        const FabDrillAuditReport fd = audit_fab_drills(pcb, opt.fab_drills);
        for (const auto& v : fd.violations) {
            ++g.drc_violations;
            g.violation_ids.push_back(v.rule_id + ":" + v.footprint_ref + ":" + v.pad_number);
        }
    }
    if (opt.strict_decoupling) {
        const DecouplingAuditReport dc = audit_decoupling_proximity(pcb, opt.decoupling);
        for (const auto& f : dc.findings) {
            ++g.drc_violations;
            g.violation_ids.push_back(f.rule_id + ":" + f.ic_ref + ":" + f.pin_number);
        }
    }

    // Group pads, segments, routed arcs, vias, and filled zones by net for connectivity grading.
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
    for (const auto& [net_name, grp] : by_net) {
        accumulate_net_connectivity(net_name, grp, g);
    }
    std::sort(g.violation_ids.begin(), g.violation_ids.end());
    std::sort(g.connected_pair_ids.begin(), g.connected_pair_ids.end());
    return g;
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
    auto grade_fn = [&](const AuditPcbState& st) {
        return grade_kicad_pcb(st.pcb, rules, opt);
    };

    if (opt.apply_hygiene_repairs) {
        ImprovementGate gate(opt.gate_policy);
        HygieneRepairResult candidate_hr;
        bool step_had_edits = false;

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
            },
            grade_fn);

        if (candidate_hr.refused) {
            rec.reason = "refused: " + candidate_hr.refusal_reason;
            res.hygiene_repair = std::move(candidate_hr);
        } else if (!step_had_edits && !rec.accepted) {
            rec.reason = "no-op: no safe hygiene repairs required";
            res.hygiene_repair = std::move(candidate_hr);
        } else if (rec.accepted && !rec.rolled_back) {
            res.hygiene_repair = std::move(candidate_hr);
        }
        res.gate_history.push_back(std::move(rec));
    }

    if (opt.apply_teardrops) {
        // Teardrops are clearance-verified additive copper enhancements that do not
        // shorten wirelength or remove vias; their gate invariant is non-regression
        // (zero new DRU/clearance violations, zero lost connections, non-worsening objective).
        GatePolicy td_policy = opt.gate_policy;
        td_policy.allow_equal_objective = true;
        ImprovementGate gate(td_policy);
        TeardropPlanResult candidate_td;
        bool step_had_edits = false;

        GateDecisionRecord rec = gate.run_step(
            "add_teardrops",
            state,
            [&](AuditPcbState& st) {
                std::string next_text = apply_teardrops_to_pcb_text(st.pcb, opt.teardrops, rules, &candidate_td);
                step_had_edits = !next_text.empty() && next_text != st.pcb_text;
                if (step_had_edits) {
                    st.pcb = read_kicad_pcb(next_text);
                    st.pcb_text = std::move(next_text);
                    st.modified = true;
                }
            },
            grade_fn);

        if (rec.accepted && !rec.rolled_back) {
            if (!step_had_edits) {
                rec.reason = "no-op: no teardrop edits applied";
            }
            res.teardrops = std::move(candidate_td);
        }
        res.gate_history.push_back(std::move(rec));
    }

    // Re-run all read-only audits on the exact winning PCB so every report field
    // matches the written copper. Exclude teardrop copper fillets from SI reference-plane
    // zones so tiny GND/power teardrops do not register as split reference planes.
    res.board_audit = audit_board(state.pcb, rules, opt.board_audit);
    if (pcb_has_teardrop_zones(state.pcb)) {
        res.board_audit.si =
            audit_board_signal_integrity(pcb_without_teardrop_zones(state.pcb), rules, opt.board_audit.si);
    }
    res.fab_drills = audit_fab_drills(state.pcb, opt.fab_drills);
    res.decoupling = audit_decoupling_proximity(state.pcb, opt.decoupling);

    const BoardGrade final_grade = grade_kicad_pcb(state.pcb, rules, opt);

    BoardVerdictInput vi;
    if (opt.board_audit.verdict_input.has_value()) {
        vi = *opt.board_audit.verdict_input;
        // Include any candidate-specific DRU/strict violations beyond caller baseline.
        vi.drc_violations = std::max(vi.drc_violations, final_grade.drc_violations);
    } else {
        vi.total_connections = final_grade.total_connections;
        vi.routed_connections = final_grade.routed_connections;
        vi.unrouted_connections = final_grade.unrouted_connections;
        vi.drc_violations = final_grade.drc_violations;
    }
    res.verdict = classify_board_verdict(vi);

    if (!res.fab_drills.violations.empty()) {
        res.verdict.reasons.push_back("fab_drill_violations=" +
                                      std::to_string(res.fab_drills.violations.size()));
    }
    if (!res.decoupling.findings.empty()) {
        res.verdict.reasons.push_back("decoupling_findings=" +
                                      std::to_string(res.decoupling.findings.size()));
    }
    if (res.board_audit.hygiene.counts.total() > 0) {
        res.verdict.reasons.push_back("hygiene_findings=" +
                                      std::to_string(res.board_audit.hygiene.counts.total()));
    }
    const std::size_t si_total = res.board_audit.si.impedance_deviations.size() +
                                 res.board_audit.si.reference_splits.size() +
                                 res.board_audit.si.return_via_findings.size();
    if (si_total > 0) {
        res.verdict.reasons.push_back("si_findings=" + std::to_string(si_total));
    }

    res.pcb_modified = state.modified;
    res.read_only = !state.modified;
    if (state.modified) {
        res.updated_pcb_text = std::move(state.pcb_text);
    }

    res.board_audit.read_only = res.read_only;
    res.board_audit.gate_history = res.gate_history;
    res.board_audit.verdict = res.verdict;
    return res;
}

// ---------------------------------------------------------------------------
// Public API: Deterministic schema_version = 1 JSON Serializer
// ---------------------------------------------------------------------------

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
    o << "  \"board_name\": " << json_escape(res.board_name) << ",\n";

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
      << "\"silkscreen_hazards\":" << hc.silkscreen_hazards << ","
      << "\"soft_sliver_joints\":" << hc.soft_sliver_joints << ","
      << "\"solder_mask_hazards\":" << hc.solder_mask_hazards << ","
      << "\"total\":" << hc.total()
      << "},\n";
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

    o << "  \"pcb_modified\": " << (res.pcb_modified ? "true" : "false") << ",\n";
    o << "  \"read_only\": " << (res.read_only ? "true" : "false") << ",\n";
    o << "  \"schema_version\": " << res.schema_version << ",\n";

    // signal_integrity
    o << "  \"signal_integrity\": {\n";
    o << "    \"audited_net_count\": " << res.board_audit.si.audited_net_count << ",\n";
    o << "    \"audited_segment_count\": " << res.board_audit.si.audited_segment_count << ",\n";
    o << "    \"audited_transition_count\": " << res.board_audit.si.audited_transition_count << ",\n";
    o << "    \"check_impedance\": " << json_escape(check_status_name(res.board_audit.si.check_impedance)) << ",\n";
    o << "    \"check_reference_planes\": "
      << json_escape(check_status_name(res.board_audit.si.check_reference_planes)) << ",\n";
    o << "    \"check_return_vias\": "
      << json_escape(check_status_name(res.board_audit.si.check_return_vias)) << ",\n";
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

    // verdict
    const auto& v = res.verdict;
    const std::string vname = v.verdict_name.empty() ? std::string(board_verdict_name(v.verdict)) : v.verdict_name;
    o << "  \"verdict\": {\n";
    o << "    \"exit_code\": " << v.exit_code << ",\n";
    o << "    \"exit_code_policy\": " << json_escape(v.exit_code_policy) << ",\n";
    o << "    \"reasons\": ";
    write_string_array_json(o, v.reasons);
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
    const std::size_t si_total = imp_devs.size() + ref_splits.size() + ret_vias.size();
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
      << "--head:#eef2f7;--accent:#2563eb;--ok:#15803d;--ok-bg:#dcfce7;--warn:#a16207;"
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
      << "</style>\n</head>\n<body>\n<div class=\"wrap\">\n";

    // Header + Verdict
    o << "<header>\n<div>\n<h1>" << html_escape(title) << "</h1>\n"
      << "<div class=\"meta\">Schema v" << res.schema_version
      << " &middot; Mode: " << (res.read_only ? "Read-only" : "Modified (gated)")
      << " &middot; Exit code: <code>" << res.verdict.exit_code << "</code></div>\n"
      << "<div class=\"meta\">" << html_escape(res.verdict.summary) << "</div>\n";
    if (!res.verdict.reasons.empty()) {
        o << "<div class=\"meta\">Reasons: ";
        for (std::size_t i = 0; i < res.verdict.reasons.size(); ++i) {
            if (i) o << ", ";
            o << "<code>" << html_escape(res.verdict.reasons[i]) << "</code>";
        }
        o << "</div>\n";
    }
    o << "</div>\n<div><span class=\"badge " << verdict_badge_class(res.verdict.verdict) << "\">"
      << html_escape(vname) << "</span></div>\n</header>\n";

    // Summary Cards
    o << "<section class=\"cards\">\n";
    o << "<div class=\"card\"><div class=\"k\">Stackup Layers</div><div class=\"v\">"
      << stackup_ready << "/" << res.board_audit.stackup_impedances.size()
      << "</div><div class=\"s\">Impedance-ready copper layers</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">SI Findings</div><div class=\"v\">"
      << si_total << "</div><div class=\"s\">Imp " << imp_devs.size()
      << " &middot; Splits " << ref_splits.size() << " &middot; RetVia " << ret_vias.size() << "</div></div>\n";

    o << "<div class=\"card\"><div class=\"k\">Hygiene Hazards</div><div class=\"v\">"
      << hy_total << "</div><div class=\"s\">Stubs " << res.board_audit.hygiene.counts.orphan_stubs
      << " &middot; Vias " << res.board_audit.hygiene.counts.dangling_vias
      << " &middot; Acid " << res.board_audit.hygiene.counts.acute_acid_traps << "</div></div>\n";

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

    // 3. Signal Integrity Findings
    o << "<h2>Signal Integrity Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Checks: Impedance=<code>" << html_escape(check_status_name(res.board_audit.si.check_impedance))
      << "</code>, Reference Planes=<code>" << html_escape(check_status_name(res.board_audit.si.check_reference_planes))
      << "</code>, Return Vias=<code>" << html_escape(check_status_name(res.board_audit.si.check_return_vias))
      << "</code> &middot; Audited " << res.board_audit.si.audited_net_count << " nets, "
      << res.board_audit.si.audited_segment_count << " segments, "
      << res.board_audit.si.audited_transition_count << " transitions.</p>\n";

    if (!imp_unavail.empty()) {
        o << "<h3>Impedance Model Notes</h3><ul>\n";
        for (const auto& r : imp_unavail) o << "<li>" << html_escape(r) << "</li>\n";
        o << "</ul>\n";
    }

    if (imp_devs.empty() && ref_splits.empty() && ret_vias.empty()) {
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
    o << "</div>\n";

    // 4. Hygiene Hazards & Repairs
    o << "<h2>Hygiene &amp; Manufacturing Audit</h2>\n<div class=\"panel\">\n";
    if (res.hygiene_repair) {
        const auto& hr = *res.hygiene_repair;
        o << "<p class=\"meta\">Hygiene repair: "
          << (hr.refused ? ("REFUSED (" + html_escape(hr.refusal_reason) + ")")
                         : ("removed " + std::to_string(hr.removed_stub_segments) + " stub(s), " +
                            std::to_string(hr.removed_dangling_vias) + " dangling via(s), skipped " +
                            std::to_string(hr.skipped_locked_elements) + " locked"))
          << "</p>\n";
    }
    if (hy_findings.empty()) {
        o << "<p class=\"empty\">No hygiene hazards detected.</p>\n";
    } else {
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

    // 5. Fab Drill Violations
    o << "<h2>Fab Drill Audit</h2>\n<div class=\"panel\">\n"
      << "<p class=\"meta\">Limits: [" << html_num(res.fab_drills.options.min_drill_um / 1000.0, 3)
      << " mm, " << html_num(res.fab_drills.options.max_drill_um / 1000.0, 3)
      << " mm] &middot; Checked: " << res.fab_drills.total_drills_checked
      << " (" << res.fab_drills.pth_pad_drills_checked << " PTH, "
      << res.fab_drills.npth_pad_drills_checked << " NPTH, "
      << res.fab_drills.via_drills_checked << " vias)</p>\n";
    if (fab_viols.empty()) {
        o << "<p class=\"empty\">All drills are within fabrication limits.</p>\n";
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
