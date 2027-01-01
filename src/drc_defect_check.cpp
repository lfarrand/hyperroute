// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/drc_defect_check.hpp"

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "kr/board_input.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_document.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/local_clearance.hpp"
#include "kr/native_board_model.hpp"
#include "kr/router.hpp"
#include "kr/zone_refiller.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {

std::string json_str(std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 2);
    out += '"';
    for (const char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += ch;
        } else if (ch == '\n') {
            out += "\\n";
        } else if (ch == '\r') {
            out += "\\r";
        } else if (ch == '\t') {
            out += "\\t";
        } else if (u < 0x20) {
            out += "\\u00";
            out += kHex[(u >> 4) & 0xF];
            out += kHex[u & 0xF];
        } else {
            out += ch;
        }
    }
    out += '"';
    return out;
}

std::string fmt_mm(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(6) << v;
    std::string s = oss.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

std::string strip_id_prefix(const std::string& id) {
    constexpr std::string_view kUuid = "uuid:";
    if (id.starts_with(kUuid)) return id.substr(kUuid.size());
    return id;
}

struct ProjectMaskSettings {
    std::optional<double> min_width_um;
    bool ignore_bridge = false;
};

ProjectMaskSettings parse_project_mask_settings(std::string_view project_text) {
    ProjectMaskSettings out;
    detail::JsonValue root;
    std::string err;
    if (!detail::StrictJsonParser(project_text).parse(root, err) ||
        root.kind != detail::JsonValue::Kind::Object) {
        return out;
    }
    const detail::JsonValue* cur = &root;
    for (const char* key : {"board", "design_settings"}) {
        const auto it = cur->obj_val.find(key);
        if (it == cur->obj_val.end() || it->second.kind != detail::JsonValue::Kind::Object) return out;
        cur = &it->second;
    }
    auto lookup = [&](const char* group, const char* key) -> const detail::JsonValue* {
        const auto git = cur->obj_val.find(group);
        if (git == cur->obj_val.end() || git->second.kind != detail::JsonValue::Kind::Object) return nullptr;
        const auto fit = git->second.obj_val.find(key);
        return fit == git->second.obj_val.end() ? nullptr : &fit->second;
    };
    if (const auto* w = lookup("rules", "solder_mask_min_width");
        w && w->kind == detail::JsonValue::Kind::Number && std::isfinite(w->num_val) && w->num_val >= 0.0) {
        out.min_width_um = w->num_val * 1000.0;
    }
    if (const auto* sev = lookup("rule_severities", "solder_mask_bridge");
        sev && sev->kind == detail::JsonValue::Kind::String && sev->str_val == "ignore") {
        out.ignore_bridge = true;
    }
    return out;
}

struct Dsu {
    std::vector<int> parent;
    explicit Dsu(std::size_t n) : parent(n) {
        for (std::size_t i = 0; i < n; ++i) parent[i] = static_cast<int>(i);
    }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            int& p = parent[static_cast<std::size_t>(x)];
            p = parent[static_cast<std::size_t>(p)];
            x = p;
        }
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(b)] = a;
    }
};

bool boxes_touch(const Box& a, const Box& b, double pad = 1e-3) {
    return !a.empty() && !b.empty() &&
           a.x1 + pad >= b.x0 && b.x1 + pad >= a.x0 &&
           a.y1 + pad >= b.y0 && b.y1 + pad >= a.y0;
}

double shapes_distance(const std::vector<Shape>& a, const std::vector<Shape>& b) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& sa : a) {
        for (const auto& sb : b) {
            best = std::min(best, dist_shape_shape(sa, sb));
            if (best <= 0.0) return 0.0;
        }
    }
    return best;
}

bool shapes_touch_any(const std::vector<Shape>& a, const std::vector<Shape>& b) {
    for (const auto& sa : a) {
        for (const auto& sb : b) {
            if (shapes_connect(sa, sb)) return true;
        }
    }
    return false;
}

struct ConnNode {
    std::string uuid;
    std::string description;
    Vec2 origin_um;
    std::set<std::string> layers;
    std::vector<Shape> shapes;
    Box bbox;
    bool is_zone = false;
    const KiCadZone* zone_ptr = nullptr;
};

void compute_connectivity_opens(const KiCadPcb& pcb,
                                const std::map<const KiCadPad*, detail::ExactPadGeom>& exact_pads,
                                std::vector<PhysicalDrcRow>& out_opens) {
    std::map<std::string, std::vector<ConnNode>> by_net;

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            ConnNode node;
            node.uuid = pad.uuid;
            node.description = "Pad " + pad.pad_number + " [" + pad.net_name + "] of " + fp.reference;
            node.origin_um = pad.position_um;
            for (const auto& l : pad.copper_layers) node.layers.insert(l);
            if (const auto it = exact_pads.find(&pad); it != exact_pads.end() && !it->second.shapes.empty()) {
                node.shapes = it->second.shapes;
                node.bbox = it->second.bbox;
            } else {
                Shape sh = pad.copper_shape_world();
                node.bbox = sh.bbox();
                node.shapes.push_back(std::move(sh));
            }
            by_net[pad.net_name].push_back(std::move(node));
        }
    }

    for (const auto& seg : pcb.segments) {
        if (seg.net_name.empty()) continue;
        ConnNode node;
        node.uuid = seg.uuid;
        node.description = "Track [" + seg.net_name + "] on " + seg.layer;
        node.origin_um = seg.start_um;
        node.layers.insert(seg.layer);
        Shape sh = Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5);
        node.bbox = sh.bbox();
        node.shapes.push_back(std::move(sh));
        by_net[seg.net_name].push_back(std::move(node));
    }

    for (const auto& arc : pcb.arcs) {
        if (arc.net_name.empty()) continue;
        ConnNode node;
        node.uuid = arc.uuid;
        node.description = "Arc [" + arc.net_name + "] on " + arc.layer;
        node.origin_um = arc.start_um;
        node.layers.insert(arc.layer);
        for (const auto& ch : arc.chords(false)) {
            Shape sh = Shape::capsule(ch.start_um, ch.end_um, ch.width_um * 0.5);
            node.bbox.add(sh.bbox());
            node.shapes.push_back(std::move(sh));
        }
        by_net[arc.net_name].push_back(std::move(node));
    }

    for (const auto& via : pcb.vias) {
        if (via.net_name.empty() || via.span_layers.empty()) continue;
        ConnNode node;
        node.uuid = via.uuid;
        node.description = "Via [" + via.net_name + "]";
        node.origin_um = via.position_um;
        for (const auto& l : via.span_layers) node.layers.insert(l);
        Shape sh = Shape::circle(via.position_um, via.size_um * 0.5);
        node.bbox = sh.bbox();
        node.shapes.push_back(std::move(sh));
        by_net[via.net_name].push_back(std::move(node));
    }

    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout || zone.net_name.empty()) continue;
        for (const auto& fill : zone.filled_polygons) {
            if (fill.pts_um.size() < 3) continue;
            ConnNode node;
            node.uuid = zone.uuid;
            node.description = "Zone [" + zone.net_name + "] on " + fill.layer;
            node.origin_um = fill.pts_um.front();
            node.layers.insert(fill.layer);
            Shape sh = Shape::polygon(fill.pts_um);
            node.bbox = sh.bbox();
            node.shapes.push_back(std::move(sh));
            node.is_zone = true;
            node.zone_ptr = &zone;
            by_net[zone.net_name].push_back(std::move(node));
        }
    }

    for (const auto& [net_name, nodes] : by_net) {
        if (nodes.size() < 2) continue;
        Dsu dsu(nodes.size());
        auto share_layer = [](const std::set<std::string>& a, const std::set<std::string>& b) {
            for (const auto& l : a) {
                if (b.contains(l)) return true;
            }
            return false;
        };
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            for (std::size_t j = i + 1; j < nodes.size(); ++j) {
                if (dsu.find(static_cast<int>(i)) == dsu.find(static_cast<int>(j))) continue;
                if (!share_layer(nodes[i].layers, nodes[j].layers)) continue;
                if (!boxes_touch(nodes[i].bbox, nodes[j].bbox, 1.0)) continue;
                if (shapes_touch_any(nodes[i].shapes, nodes[j].shapes)) {
                    dsu.unite(static_cast<int>(i), static_cast<int>(j));
                }
            }
        }

        std::map<int, std::vector<std::size_t>> comps_map;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].is_zone) {
                comps_map[dsu.find(static_cast<int>(i))].push_back(i);
            }
        }
        if (comps_map.size() < 2) continue;

        std::vector<std::vector<std::size_t>> comps;
        comps.reserve(comps_map.size());
        for (auto& [root, members] : comps_map) {
            (void)root;
            comps.push_back(std::move(members));
        }

        // Build deterministic Prim MST across active components using minimum copper distance.
        const std::size_t m = comps.size();
        std::vector<bool> in_tree(m, false);
        in_tree[0] = true;
        for (std::size_t step = 1; step < m; ++step) {
            double best_d = std::numeric_limits<double>::infinity();
            std::size_t best_comp = 0;
            std::size_t best_u = 0;
            std::size_t best_v = 0;
            for (std::size_t a = 0; a < m; ++a) {
                if (!in_tree[a]) continue;
                for (std::size_t b = 0; b < m; ++b) {
                    if (in_tree[b]) continue;
                    for (std::size_t ui : comps[a]) {
                        for (std::size_t vi : comps[b]) {
                            const double d = shapes_distance(nodes[ui].shapes, nodes[vi].shapes);
                            const bool better =
                                (d + 1e-6 < best_d) ||
                                (std::abs(d - best_d) <= 1e-6 &&
                                 std::tie(nodes[ui].uuid, nodes[vi].uuid) <
                                     std::tie(nodes[best_u].uuid, nodes[best_v].uuid));
                            if (better) {
                                best_d = d;
                                best_comp = b;
                                best_u = ui;
                                best_v = vi;
                            }
                        }
                    }
                }
            }
            in_tree[best_comp] = true;
            PhysicalDrcRow row;
            row.drc_type = "unconnected_items";
            row.severity = "error";
            row.source = "connectivity";
            row.detail = "disconnected copper on net " + net_name;
            const auto& na = nodes[best_u];
            const auto& nb = nodes[best_v];
            row.items.push_back({na.uuid, na.description, na.origin_um.x / 1000.0, na.origin_um.y / 1000.0});
            row.items.push_back({nb.uuid, nb.description, nb.origin_um.x / 1000.0, nb.origin_um.y / 1000.0});
            out_opens.push_back(std::move(row));
        }
    }
}

void check_refilled_zone_clearances(
    const KiCadPcb& pcb,
    const DruRuleEngine& engine,
    const std::map<const KiCadPad*, detail::ExactPadGeom>& exact_pads,
    std::vector<PhysicalDrcRow>& out_violations) {
    struct ForeignCopper {
        std::string uuid;
        std::string net;
        std::string desc;
        Vec2 origin_um;
        DruItemType type = DruItemType::Track;
        std::uint64_t layer_mask = 0;
        std::string layer;
        std::vector<Shape> shapes;
        Box bbox;
        std::optional<std::pair<Vec2, Vec2>> seg;
        std::string pad_uuid;
        std::string fp_ref;
    };

    auto layer_mask = [&](const std::vector<std::string>& layers) {
        std::uint64_t mask = 0;
        for (const auto& l : layers) {
            const int idx = engine.layer_index(l);
            if (idx >= 0 && idx < 64) mask |= (std::uint64_t{1} << idx);
        }
        return mask;
    };

    std::map<std::string, std::vector<ForeignCopper>> by_layer;
    for (const auto& s : pcb.segments) {
        ForeignCopper c;
        c.uuid = s.uuid;
        c.net = s.net_name;
        c.desc = "Track [" + s.net_name + "] on " + s.layer;
        c.origin_um = s.start_um;
        c.type = DruItemType::Track;
        c.layer_mask = layer_mask({s.layer});
        c.layer = s.layer;
        c.shapes.push_back(Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5));
        c.bbox = c.shapes.front().bbox();
        c.seg = std::pair{s.start_um, s.end_um};
        by_layer[s.layer].push_back(std::move(c));
    }
    for (const auto& a : pcb.arcs) {
        ForeignCopper c;
        c.uuid = a.uuid;
        c.net = a.net_name;
        c.desc = "Arc [" + a.net_name + "] on " + a.layer;
        c.origin_um = a.start_um;
        c.type = DruItemType::Track;
        c.layer_mask = layer_mask({a.layer});
        c.layer = a.layer;
        for (const auto& ch : a.chords(false)) {
            Shape sh = Shape::capsule(ch.start_um, ch.end_um, ch.width_um * 0.5);
            c.bbox.add(sh.bbox());
            c.shapes.push_back(std::move(sh));
        }
        c.seg = std::pair{a.start_um, a.end_um};
        by_layer[a.layer].push_back(std::move(c));
    }
    for (const auto& v : pcb.vias) {
        const std::uint64_t mask = layer_mask(v.span_layers);
        const Shape sh = Shape::circle(v.position_um, v.size_um * 0.5);
        const Box bb = sh.bbox();
        for (const auto& l : v.span_layers) {
            ForeignCopper c;
            c.uuid = v.uuid;
            c.net = v.net_name;
            c.desc = "Via [" + v.net_name + "]";
            c.origin_um = v.position_um;
            c.type = DruItemType::Via;
            c.layer_mask = mask;
            c.layer = l;
            c.shapes.push_back(sh);
            c.bbox = bb;
            by_layer[l].push_back(std::move(c));
        }
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            const std::uint64_t mask = layer_mask(pad.copper_layers);
            std::vector<Shape> shapes;
            Box bb;
            if (const auto it = exact_pads.find(&pad); it != exact_pads.end() && !it->second.shapes.empty()) {
                shapes = it->second.shapes;
                bb = it->second.bbox;
            } else {
                Shape sh = pad.copper_shape_world();
                bb = sh.bbox();
                shapes.push_back(std::move(sh));
            }
            for (const auto& l : pad.copper_layers) {
                ForeignCopper c;
                c.uuid = pad.uuid;
                c.net = pad.net_name;
                c.desc = "Pad " + pad.pad_number + " [" + pad.net_name + "] of " + fp.reference;
                c.origin_um = pad.position_um;
                c.type = pad.pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad;
                c.layer_mask = mask;
                c.layer = l;
                c.shapes = shapes;
                c.bbox = bb;
                c.pad_uuid = pad.uuid;
                c.fp_ref = fp.reference;
                by_layer[l].push_back(std::move(c));
            }
        }
    }

    const double bound = engine.pair_clearance_bound_um();
    for (const auto& zone : pcb.zones) {
        if (zone.is_keepout) continue;
        for (const auto& fill : zone.filled_polygons) {
            if (fill.pts_um.size() < 3) continue;
            const auto lit = by_layer.find(fill.layer);
            if (lit == by_layer.end()) continue;
            const Shape zshape = Shape::polygon(fill.pts_um);
            const Box zbox = zshape.bbox();
            const double reach = std::max(bound, zone.clearance_um) + 1.0;
            const int lidx = engine.layer_index(fill.layer);
            const std::uint64_t zmask = (lidx >= 0 && lidx < 64) ? (std::uint64_t{1} << lidx) : 0;
            const Vec2 zorigin = fill.pts_um.front();
            for (const auto& other : lit->second) {
                if (!zone.net_name.empty() && other.net == zone.net_name) continue;
                if (!boxes_touch(zbox, other.bbox, reach)) continue;
                ClearanceQuery q;
                q.layer_idx = lidx;
                q.net_a = engine.net_index(zone.net_name);
                q.net_b = engine.net_index(other.net);
                q.type_a = DruItemType::Zone;
                q.type_b = other.type;
                q.layer_mask_a = zmask;
                q.layer_mask_b = other.layer_mask;
                q.point_um = zorigin;
                q.pad_uuid_b = other.pad_uuid;
                q.footprint_ref_b = other.fp_ref;
                q.segment_b_um = other.seg;
                if (!q.segment_b_um) q.point_b_um = other.origin_um;
                const auto rule = engine.query_clearance(q);
                const double limit = std::max(rule.effective_um, zone.clearance_um);
                const double actual = shapes_distance({zshape}, other.shapes);
                if (actual > kZeroGap && actual >= limit - 0.001) continue;
                PhysicalDrcRow row;
                row.drc_type = actual <= kZeroGap ? "shorting_items" : "clearance";
                row.severity = "error";
                row.layer = fill.layer;
                row.source = "refilled_zone";
                row.detail = "zone clearance " + fmt_mm(actual / 1000.0) + " mm < " + fmt_mm(limit / 1000.0) + " mm";
                row.items.push_back({zone.uuid, "Zone [" + zone.net_name + "] on " + fill.layer,
                                     zorigin.x / 1000.0, zorigin.y / 1000.0});
                row.items.push_back({other.uuid, other.desc,
                                     other.origin_um.x / 1000.0, other.origin_um.y / 1000.0});
                out_violations.push_back(std::move(row));
            }
        }
    }
}

}  // namespace

PhysicalDrcReport check_board_physical_drc(
    std::string_view pcb_text,
    std::optional<std::string_view> project_text,
    std::optional<std::string_view> dru_text) {
    PhysicalDrcReport report;
    KiCadPcb pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
    KiCadDesignRules rules;
    ProjectMaskSettings mask_settings;
    if (project_text && !project_text->empty()) {
        rules = parse_kicad_project_rules(*project_text);
        mask_settings = parse_project_mask_settings(*project_text);
    }
    if (dru_text && !dru_text->empty()) {
        rules.custom_rules = parse_kicad_dru_rules(*dru_text, &rules.warnings);
    }

    // 1. Refill copper zones in-memory with Item 848 integer-nm KiCad-10-parity refiller.
    const bool has_copper_zones = std::any_of(pcb.zones.begin(), pcb.zones.end(), [](const KiCadZone& z) {
        return !z.is_keepout && !z.net_name.empty() && z.outline_um.size() >= 3;
    });
    if (has_copper_zones) {
        try {
            auto trial = kr::zone::trial_board(pcb, rules);
            if (!trial.zones.empty()) {
                const auto fills = kr::zone::refill_zones(trial, 1);
                kr::zone::apply_fills(pcb, trial, fills);
                report.zones_refilled = true;
            }
        } catch (const std::exception& exc) {
            report.problems.push_back(std::string("zone refill: ") + exc.what());
        }
    }

    const auto exact_pads = detail::exact_pad_geometry(pcb);

    // Build lookup maps for object positions and segment endpoints by UUID.
    std::map<std::string, Vec2> item_origin;
    std::map<std::string, std::pair<Vec2, Vec2>> seg_by_uuid;
    std::set<std::string> zone_uuids;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (!p.uuid.empty()) item_origin.emplace(p.uuid, p.position_um);
        }
    }
    for (const auto& s : pcb.segments) {
        if (!s.uuid.empty()) {
            item_origin.emplace(s.uuid, s.start_um);
            seg_by_uuid.emplace(s.uuid, std::pair{s.start_um, s.end_um});
        }
    }
    for (const auto& a : pcb.arcs) {
        if (!a.uuid.empty()) item_origin.emplace(a.uuid, a.start_um);
    }
    for (const auto& v : pcb.vias) {
        if (!v.uuid.empty()) item_origin.emplace(v.uuid, v.position_um);
    }
    for (const auto& z : pcb.zones) {
        if (!z.uuid.empty()) zone_uuids.insert(z.uuid);
    }

    // 2. Copper clearance & shorts via complete_clearance() + refilled zones.
    auto design = std::make_shared<GuiDesign>();
    design->board = std::string(pcb_text);
    if (project_text) design->project = std::string(*project_text);
    if (dru_text) design->rules = std::string(*dru_text);
    const auto index_node = [&](const KiCadSExpr& node) {
        if (const auto* uuid = node.find("uuid"); uuid && uuid->size() >= 2) {
            design->object_keys.emplace(node.byte_start, "uuid:" + uuid->atom_at(1));
        } else if (const auto* ts = node.find("tstamp"); ts && ts->size() >= 2) {
            design->object_keys.emplace(node.byte_start, "uuid:" + ts->atom_at(1));
        }
    };
    for (const auto& node : pcb.root.items) {
        if (!node.is_list) continue;
        index_node(node);
        for (const auto* pad : node.find_all("pad")) index_node(*pad);
    }
    const ClearanceReport clr = complete_clearance(GuiSnapshot{1, design});
    for (const auto& p : clr.problems) report.problems.push_back(p);
    for (const auto& f : clr.findings) {
        const std::string ua = strip_id_prefix(f.sides[0].object);
        const std::string ub = strip_id_prefix(f.sides[1].object);
        if (report.zones_refilled && (zone_uuids.contains(ua) || zone_uuids.contains(ub))) {
            continue;  // Replaced below by refilled-zone clearances.
        }
        std::string kind = "clearance";
        if (f.actual_um <= kZeroGap) {
            const auto sa = seg_by_uuid.find(ua);
            const auto sb = seg_by_uuid.find(ub);
            if (sa != seg_by_uuid.end() && sb != seg_by_uuid.end() &&
                segments_intersect(sa->second.first, sa->second.second, sb->second.first, sb->second.second)) {
                kind = "tracks_crossing";
            } else {
                kind = "shorting_items";
            }
        }
        PhysicalDrcRow row;
        row.drc_type = std::move(kind);
        row.severity = "error";
        row.layer = f.layer;
        row.source = "local_clearance";
        row.detail = f.rule + " (" + fmt_mm(f.actual_um / 1000.0) + " mm < " + fmt_mm(f.limit_um / 1000.0) + " mm)";
        for (const auto& side : f.sides) {
            row.items.push_back({strip_id_prefix(side.object), side.net, side.x_um / 1000.0, side.y_um / 1000.0});
        }
        report.violations.push_back(std::move(row));
    }

    if (report.zones_refilled) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = dru_text ? std::string(*dru_text) : std::string();
        cfg.default_clearance_um = Board{}.default_clearance;
        const DruRuleEngine engine = DruRuleEngine::compile(pcb, rules, cfg);
        check_refilled_zone_clearances(pcb, engine, exact_pads, report.violations);
    }

    // 3. Cross-check routed copper through kr::verify_routes() when native board model applies.
    if (pcb.arcs.empty()) {
        try {
            auto input = read_kicad_input(pcb_text, "<memory>.kicad_pcb");
            auto model = make_native_board_for_routing(
                std::move(input), rules, dru_text ? std::string(*dru_text) : std::string());
            RouteResult route;
            route.nets.resize(model.board.nets.size());
            for (const auto& w : model.board.fixed_wires) {
                if (w.net >= 0 && static_cast<std::size_t>(w.net) < route.nets.size()) {
                    route.nets[static_cast<std::size_t>(w.net)].wires.push_back({w.layer, w.width, w.pts});
                }
            }
            for (const auto& v : model.board.fixed_vias) {
                if (v.net >= 0 && static_cast<std::size_t>(v.net) < route.nets.size()) {
                    route.nets[static_cast<std::size_t>(v.net)].vias.push_back({v.padstack, v.pos});
                }
            }
            model.board.fixed_wires.clear();
            model.board.fixed_vias.clear();
            const auto vr = verify_routes(model.board, route, model.options());
            report.verify_routes_ran = true;
            report.verify_routes_violations = vr.size();
            for (const auto& v : vr) {
                if (v.net_a != v.net_b) ++report.verify_routes_foreign_violations;
            }
        } catch (const std::invalid_argument&) {
            // Board without closed outline or with unsupported native-routing feature;
            // complete_clearance + hygiene + connectivity still evaluate the board.
        }
    }

    // 4. Physical net connectivity (opens and padless copper islands).
    compute_connectivity_opens(pcb, exact_pads, report.unconnected_items);

    // 5. Dangling tracks, dangling vias, and solder-mask bridges via audit_board_hygiene().
    HygieneAuditOptions hopt;
    hopt.use_board_mask_min_width = true;
    hopt.board_solder_mask_min_width_um = mask_settings.min_width_um;
    hopt.ignore_solder_mask_bridge = mask_settings.ignore_bridge;
    hopt.check_silkscreen_text_height = false;
    hopt.check_silkscreen_line_width = false;
    hopt.check_silkscreen_under_body = false;
    hopt.check_silkscreen_reading_directions = false;
    const HygieneAuditReport hygiene = audit_board_hygiene(pcb, &rules, hopt);

    auto emit_origin = [&](const std::string& uid, Vec2 fallback) {
        const auto it = item_origin.find(uid);
        const Vec2 p = it != item_origin.end() ? it->second : fallback;
        return std::pair{p.x / 1000.0, p.y / 1000.0};
    };

    std::set<std::string> emitted_dangling_tracks;
    for (const auto& f : hygiene.findings) {
        if (f.kind == HygieneKind::OrphanStub) {
            if (!f.element_uuid.empty() && !emitted_dangling_tracks.insert(f.element_uuid).second) {
                continue;  // KiCad reports one track_dangling finding per dangling track.
            }
            const auto [x_mm, y_mm] = emit_origin(f.element_uuid, f.start_um.value_or(f.pos_um));
            PhysicalDrcRow row;
            row.drc_type = "track_dangling";
            row.severity = "warning";
            row.layer = f.layer;
            row.source = "hygiene_audit";
            row.detail = f.reason;
            row.items.push_back({f.element_uuid, "Track [" + f.net_name + "] on " + f.layer, x_mm, y_mm});
            report.violations.push_back(std::move(row));
        } else if (f.kind == HygieneKind::DanglingVia) {
            const auto [x_mm, y_mm] = emit_origin(f.element_uuid, f.pos_um);
            PhysicalDrcRow row;
            row.drc_type = "via_dangling";
            row.severity = "warning";
            row.layer = f.layer;
            row.source = "hygiene_audit";
            row.detail = f.reason;
            row.items.push_back({f.element_uuid, "Via [" + f.net_name + "]", x_mm, y_mm});
            report.violations.push_back(std::move(row));
        } else if (f.kind == HygieneKind::SolderMaskHazard) {
            PhysicalDrcRow row;
            row.drc_type = "solder_mask_bridge";
            row.severity = "error";
            row.layer = f.layer;
            row.source = "hygiene_audit";
            row.detail = f.reason;
            if (!f.element_uuid.empty()) {
                const auto [xa, ya] = emit_origin(f.element_uuid, f.pos_um);
                row.items.push_back({f.element_uuid, f.reference, xa, ya});
            }
            if (!f.partner_uuid.empty()) {
                const auto [xb, yb] = emit_origin(f.partner_uuid, f.pos_um);
                row.items.push_back({f.partner_uuid, f.reference, xb, yb});
            }
            if (row.items.empty()) {
                row.items.push_back({"", f.reference, f.pos_um.x / 1000.0, f.pos_um.y / 1000.0});
            }
            report.violations.push_back(std::move(row));
        }
    }

    auto sort_rows = [](std::vector<PhysicalDrcRow>& rows) {
        std::sort(rows.begin(), rows.end(), [](const PhysicalDrcRow& a, const PhysicalDrcRow& b) {
            auto key = [](const PhysicalDrcRow& r) {
                std::string u0 = r.items.empty() ? "" : r.items[0].uuid;
                std::string u1 = r.items.size() > 1 ? r.items[1].uuid : "";
                return std::tuple{r.drc_type, r.severity, r.layer, u0, u1, r.detail};
            };
            return key(a) < key(b);
        });
    };
    sort_rows(report.violations);
    sort_rows(report.unconnected_items);
    report.ok = report.problems.empty();
    return report;
}

PhysicalDrcReport check_board_physical_drc_file(const std::string& pcb_path) {
    const std::string pcb_text = read_file(pcb_path);
    const auto project = load_companion_project(pcb_path);
    const std::string dru = load_companion_dru_text(pcb_path);
    return check_board_physical_drc(
        pcb_text,
        project ? std::optional<std::string_view>(*project) : std::nullopt,
        dru.empty() ? std::nullopt : std::optional<std::string_view>(dru));
}

std::string physical_drc_report_to_json(const PhysicalDrcReport& report) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    auto write_rows = [&](const std::vector<PhysicalDrcRow>& rows) {
        oss << '[';
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (i > 0) oss << ',';
            const auto& r = rows[i];
            oss << "{\"type\":" << json_str(r.drc_type)
                << ",\"severity\":" << json_str(r.severity)
                << ",\"layer\":" << json_str(r.layer)
                << ",\"source\":" << json_str(r.source)
                << ",\"detail\":" << json_str(r.detail)
                << ",\"items\":[";
            for (std::size_t j = 0; j < r.items.size(); ++j) {
                if (j > 0) oss << ',';
                const auto& it = r.items[j];
                oss << "{\"uuid\":" << json_str(it.uuid)
                    << ",\"description\":" << json_str(it.description)
                    << ",\"pos\":{\"x\":" << fmt_mm(it.x_mm)
                    << ",\"y\":" << fmt_mm(it.y_mm) << "}}";
            }
            oss << "]}";
        }
        oss << ']';
    };

    oss << "{\"schema_version\":1"
        << ",\"coordinate_units\":\"mm\""
        << ",\"ok\":" << (report.ok ? "true" : "false")
        << ",\"zones_refilled\":" << (report.zones_refilled ? "true" : "false")
        << ",\"verify_routes_ran\":" << (report.verify_routes_ran ? "true" : "false")
        << ",\"verify_routes_violations\":" << report.verify_routes_violations
        << ",\"verify_routes_foreign_violations\":" << report.verify_routes_foreign_violations
        << ",\"problems\":[";
    for (std::size_t i = 0; i < report.problems.size(); ++i) {
        if (i > 0) oss << ',';
        oss << json_str(report.problems[i]);
    }
    oss << "],\"violations\":";
    write_rows(report.violations);
    oss << ",\"unconnected_items\":";
    write_rows(report.unconnected_items);
    oss << "}";
    return oss.str();
}

}  // namespace kr
