// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "board_shapes.hpp"
#include "kr/finding_witness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

#include "kr/board_audit.hpp"
#include "kr/teardrops.hpp"
#include "kr/via_spans.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kBoundaryTolUm = 1.5;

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

std::uint64_t fnv1a_update(std::uint64_t h, std::string_view data) {
    for (unsigned char c : data) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string fnv1a_hex(std::string_view data) {
    const std::uint64_t h = fnv1a_update(14695981039346656037ULL, data);
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

std::int64_t quantize_q6(double v) {
    if (!std::isfinite(v)) return 0;
    const double scaled = v * 1e6;
    if (scaled >= static_cast<double>(std::numeric_limits<std::int64_t>::max() / 2)) {
        return std::numeric_limits<std::int64_t>::max() / 2;
    }
    if (scaled <= static_cast<double>(std::numeric_limits<std::int64_t>::min() / 2)) {
        return std::numeric_limits<std::int64_t>::min() / 2;
    }
    const auto q = static_cast<std::int64_t>(std::llround(scaled));
    return q == 0 ? 0 : q;
}

Vec2 kicad_rotate_vec(Vec2 p, double deg) {
    if (std::abs(deg) <= 1e-9) return p;
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

std::vector<Vec2> sample_arc_chord_pts(Vec2 a, Vec2 mid, Vec2 b) {
    const Vec2 u = mid - a;
    const Vec2 v = b - a;
    const double det = 2.0 * cross(u, v);
    if (std::abs(det) <= 1e-9) {
        return {a, b};
    }
    const Vec2 c{
        a.x + (dot(u, u) * v.y - dot(v, v) * u.y) / det,
        a.y + (dot(v, v) * u.x - dot(u, u) * v.x) / det,
    };
    const double r = norm(a - c);
    if (!(r > 1e-6)) return {a, b};

    const double ang_a = std::atan2(a.y - c.y, a.x - c.x);
    const double ang_m = std::atan2(mid.y - c.y, mid.x - c.x);
    const double ang_b = std::atan2(b.y - c.y, b.x - c.x);

    auto norm_pos = [](double d) {
        while (d < 0.0) d += 2.0 * kPi;
        while (d >= 2.0 * kPi) d -= 2.0 * kPi;
        return d;
    };
    const double ccw_am = norm_pos(ang_m - ang_a);
    const double ccw_ab = norm_pos(ang_b - ang_a);
    double sweep = (ccw_am <= ccw_ab) ? ccw_ab : (ccw_ab - 2.0 * kPi);
    const int steps = arc_chord_count(r, sweep, kArcChordErrorUm,
                                      std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 12.0)))));

    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(steps) + 1);
    for (int k = 0; k <= steps; ++k) {
        const double t = static_cast<double>(k) / static_cast<double>(steps);
        const double ang = ang_a + sweep * t;
        pts.push_back({c.x + r * std::cos(ang), c.y + r * std::sin(ang)});
    }
    pts.front() = a;
    pts.back() = b;
    return pts;
}

struct BuiltOutlineLoop {
    std::vector<detail::BoardEdge> edges;
    std::vector<Vec2> polygon;
    bool is_cutout = false;
};

std::vector<BuiltOutlineLoop> build_outline_loops_local(const std::vector<detail::BoardEdge>& edges) {
    auto key = [](Vec2 v) {
        return std::pair<std::int64_t, std::int64_t>{quantize_um_to_nm(v.x), quantize_um_to_nm(v.y)};
    };
    std::map<std::pair<std::int64_t, std::int64_t>, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        at[key(edges[i].a)].push_back(i);
        at[key(edges[i].b)].push_back(i);
    }
    std::vector<bool> used(edges.size(), false);
    std::vector<BuiltOutlineLoop> loops;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (used[i]) continue;
        BuiltOutlineLoop loop;
        auto cursor = key(edges[i].a);
        std::size_t j = i;
        while (!used[j]) {
            used[j] = true;
            detail::BoardEdge e = edges[j];
            if (key(e.a) != cursor) std::swap(e.a, e.b);
            cursor = key(e.b);
            const auto& next = at.at(cursor);
            if (next.size() != 2 || key(e.a) == cursor) break;
            if (e.mid) {
                if (std::abs(cross(*e.mid - e.a, e.b - e.a)) <= 1e-12) break;
                const auto pts = sample_arc_chord_pts(e.a, *e.mid, e.b);
                if (pts.size() < 3) break;
                loop.polygon.insert(loop.polygon.end(), pts.begin(), pts.end() - 1);
            } else {
                loop.polygon.push_back(e.a);
            }
            loop.edges.push_back(e);
            j = (next.front() == j) ? next.back() : next.front();
        }
        if (j == i && cursor == key(edges[i].a) && loop.polygon.size() >= 3) {
            double area = 0.0;
            for (std::size_t k = 0; k < loop.polygon.size(); ++k) {
                area += cross(loop.polygon[k] - loop.polygon.front(),
                              loop.polygon[(k + 1) % loop.polygon.size()] - loop.polygon.front());
            }
            if (std::abs(area) > 1e-6) {
                loops.push_back(std::move(loop));
            }
        }
    }
    for (std::size_t i = 0; i < loops.size(); ++i) {
        int depth = 0;
        for (std::size_t k = 0; k < loops.size(); ++k) {
            if (k != i && point_in_polygon(loops[i].polygon.front(), loops[k].polygon)) {
                ++depth;
            }
        }
        loops[i].is_cutout = (depth % 2) == 1;
    }
    return loops;
}

bool point_on_polygon_boundary(Vec2 p, const std::vector<Vec2>& poly, double tol_um) {
    if (poly.size() < 2) return false;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        if (dist_point_segment(p, poly[i], poly[(i + 1) % poly.size()]) <= tol_um) {
            return true;
        }
    }
    return false;
}

std::string compute_object_fingerprint(const BoardGeometryObject& obj) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << obj.object_id << "|" << obj.object_type << "|" << obj.layer << "|" << obj.layer_span
      << "|" << obj.net_name << "|" << obj.reference
      << "|" << quantize_um_to_nm(obj.pos_um.x) << "," << quantize_um_to_nm(obj.pos_um.y);
    if (obj.end_um) {
        o << "-" << quantize_um_to_nm(obj.end_um->x) << "," << quantize_um_to_nm(obj.end_um->y);
    }
    o << "|w" << quantize_um_to_nm(obj.width_um)
      << "|h" << quantize_um_to_nm(obj.height_um)
      << "|d" << quantize_um_to_nm(obj.diameter_um)
      << "|r" << quantize_um_to_nm(obj.radius_um);
    for (const auto& l : obj.layers) {
        o << "|L:" << l;
    }
    return fnv1a_hex(o.str());
}

std::vector<std::string> normalize_layer_list(const std::vector<std::string>& layers,
                                              const std::vector<std::string>& board_copper_layers) {
    std::vector<std::string> uniq;
    for (const auto& l : layers) {
        if (l.empty()) continue;
        if (std::find(uniq.begin(), uniq.end(), l) == uniq.end()) {
            uniq.push_back(l);
        }
    }
    auto rank = [&](const std::string& name) -> std::pair<int, std::string> {
        const auto it = std::find(board_copper_layers.begin(), board_copper_layers.end(), name);
        if (it != board_copper_layers.end()) {
            return {static_cast<int>(it - board_copper_layers.begin()), name};
        }
        return {100000, name};
    };
    std::sort(uniq.begin(), uniq.end(), [&](const std::string& a, const std::string& b) {
        return rank(a) < rank(b);
    });
    return uniq;
}

std::vector<std::string> pad_layers_for_id(const KiCadPad& pad,
                                           const std::vector<std::string>& board_copper_layers) {
    if (!pad.copper_layers.empty()) {
        return normalize_layer_list(pad.copper_layers, board_copper_layers);
    }
    if (pad.pad_type == "np_thru_hole" || pad.pad_type == "thru_hole") {
        if (!board_copper_layers.empty()) {
            return board_copper_layers;
        }
        return {"F.Cu", "B.Cu"};
    }
    return {"F.Cu"};
}

std::vector<std::string> via_layers_for_id(const KiCadVia& via,
                                           const std::vector<std::string>& board_copper_layers) {
    if (!via.span_layers.empty()) {
        return normalize_layer_list(via.span_layers, board_copper_layers);
    }
    std::vector<std::string> endpoints;
    if (!via.start_layer.empty()) endpoints.push_back(via.start_layer);
    if (!via.end_layer.empty()) endpoints.push_back(via.end_layer);
    return normalize_layer_list(endpoints, board_copper_layers);
}

WitnessSeverity parse_severity(std::string_view s) {
    if (s == "error" || s == "critical") return WitnessSeverity::Error;
    if (s == "major") return WitnessSeverity::Major;
    if (s == "warning" || s == "minor") return WitnessSeverity::Warning;
    if (s == "advisory") return WitnessSeverity::Advisory;
    return WitnessSeverity::Info;
}

bool contains_string(const std::vector<std::string>& vec, std::string_view needle) {
    for (const auto& s : vec) {
        if (s == needle) return true;
    }
    return false;
}

void write_string_array(std::ostringstream& o, const std::vector<std::string>& vals) {
    o << "[";
    for (std::size_t i = 0; i < vals.size(); ++i) {
        if (i) o << ",";
        o << json_escape(vals[i]);
    }
    o << "]";
}

void write_witness_json(std::ostringstream& o, const FindingWitness& w) {
    o << "{"
      << "\"category\":" << json_escape(w.category) << ","
      << "\"expected_geometry_fingerprint\":"
      << (w.expected_geometry_fingerprint.empty() ? "null" : json_escape(w.expected_geometry_fingerprint)) << ","
      << "\"geometry_state\":" << json_escape(witness_geometry_state_str(w.geometry_state)) << ","
      << "\"highlight_allowed\":" << (w.highlight_allowed ? "true" : "false") << ","
      << "\"is_primary_witness\":" << (w.is_primary_witness ? "true" : "false") << ","
      << "\"layer\":" << json_escape(w.layer) << ","
      << "\"layer_span\":" << json_escape(w.layer_span) << ","
      << "\"layers\":";
    write_string_array(o, w.layers);
    o << ",\"limit_value\":" << json_opt_num(w.limit_value, 1.0, 6)
      << ",\"location_mm\":[" << json_num(w.location_um.x / 1000.0, 6) << ","
      << json_num(w.location_um.y / 1000.0, 6) << "]"
      << ",\"location_um\":[" << json_num(w.location_um.x, 3) << ","
      << json_num(w.location_um.y, 3) << "]"
      << ",\"measured_value\":" << json_opt_num(w.measured_value, 1.0, 6)
      << ",\"message\":" << json_escape(w.message)
      << ",\"net_name\":" << json_escape(w.net_name)
      << ",\"object_id\":" << json_escape(w.object_id);
    if (!w.path_um.empty()) {
        o << ",\"path_mm\":[";
        for (std::size_t pi = 0; pi < w.path_um.size(); ++pi) {
            if (pi) o << ",";
            o << "{\"layer\":"
              << json_escape(pi < w.path_layers.size() ? w.path_layers[pi] : w.layer)
              << ",\"x_mm\":" << json_num(w.path_um[pi].x / 1000.0, 6)
              << ",\"y_mm\":" << json_num(w.path_um[pi].y / 1000.0, 6) << "}";
        }
        o << "]";
    }
    o << ",\"reference\":" << json_escape(w.reference)
      << ",\"rule_id\":" << json_escape(w.rule_id)
      << ",\"severity\":" << json_escape(witness_severity_str(w.severity))
      << ",\"tie_count\":" << w.tie_count
      << ",\"tie_group_key\":" << json_escape(w.tie_group_key)
      << ",\"tie_rank\":" << w.tie_rank
      << ",\"unavailable_reason\":"
      << (w.unavailable_reason.empty() ? "null" : json_escape(w.unavailable_reason))
      << ",\"units\":" << json_escape(w.units)
      << ",\"witness_id\":" << json_escape(w.witness_id)
      << "}";
}

void write_obligation_json(std::ostringstream& o, const ElectricalIntentObligation& ob) {
    o << "{"
      << "\"domain\":" << json_escape(electrical_intent_domain_str(ob.domain)) << ","
      << "\"expected_geometry_fingerprint\":"
      << (ob.expected_geometry_fingerprint.empty() ? "null" : json_escape(ob.expected_geometry_fingerprint)) << ","
      << "\"geometry_state\":" << json_escape(witness_geometry_state_str(ob.geometry_state)) << ","
      << "\"highlight_allowed\":" << (ob.highlight_allowed ? "true" : "false") << ","
      << "\"layer\":" << json_escape(ob.layer) << ","
      << "\"layer_span\":" << json_escape(ob.layer_span) << ","
      << "\"layers\":";
    write_string_array(o, ob.layers);
    o << ",\"limit_value\":" << json_opt_num(ob.limit_value, 1.0, 6)
      << ",\"location_mm\":[" << json_num(ob.location_um.x / 1000.0, 6) << ","
      << json_num(ob.location_um.y / 1000.0, 6) << "]"
      << ",\"location_um\":[" << json_num(ob.location_um.x, 3) << ","
      << json_num(ob.location_um.y, 3) << "]"
      << ",\"measured_value\":" << json_opt_num(ob.measured_value, 1.0, 6)
      << ",\"message\":" << json_escape(ob.message)
      << ",\"missing_assumptions\":";
    write_string_array(o, ob.missing_assumptions);
    o << ",\"net_name\":" << json_escape(ob.net_name)
      << ",\"object_id\":" << json_escape(ob.object_id)
      << ",\"obligation_id\":" << json_escape(ob.obligation_id)
      << ",\"reference\":" << json_escape(ob.reference)
      << ",\"rule_id\":" << json_escape(ob.rule_id)
      << ",\"status\":" << json_escape(obligation_status_str(ob.status))
      << ",\"unavailable_reason\":"
      << (ob.unavailable_reason.empty() ? "null" : json_escape(ob.unavailable_reason))
      << ",\"units\":" << json_escape(ob.units)
      << "}";
}

std::string pad_oval_dims_and_id(const KiCadPcb& pcb,
                                 const KiCadFootprint& fp,
                                 std::size_t pad_index,
                                 const std::vector<std::string>& board_copper_layers,
                                 double& out_d1,
                                 double& out_d2,
                                 std::vector<std::string>& out_layers,
                                 std::string& out_span) {
    const KiCadPad& pad = fp.pads[pad_index];
    out_d1 = pad.drill_um;
    out_d2 = 0.0;
    if (fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()) {
        const auto pad_nodes = pcb.root.items[fp.top_level_index].find_all("pad");
        if (pad_index < pad_nodes.size()) {
            if (const auto* dr = pad_nodes[pad_index]->find("drill"); dr && dr->size() >= 2) {
                int num_found = 0;
                for (std::size_t k = 1; k < dr->size(); ++k) {
                    if (!dr->items[k].is_list) {
                        const std::string& tok = dr->items[k].atom;
                        if (tok == "oval") continue;
                        char* endp = nullptr;
                        const double val = std::strtod(tok.c_str(), &endp);
                        if (endp && *endp == '\0' && std::isfinite(val)) {
                            if (num_found == 0) out_d1 = val * 1000.0;
                            else if (num_found == 1) out_d2 = val * 1000.0;
                            ++num_found;
                        }
                    }
                }
            }
        }
    }
    out_layers = pad_layers_for_id(pad, board_copper_layers);
    out_span = canonical_layer_span(out_layers, board_copper_layers);
    return make_pad_object_id(out_span, fp.reference, pad.pad_number, pad.position_um, out_d1, out_d2);
}

void link_witness_to_geometry(FindingWitness& w, const BoardGeometrySnapshot& geom) {
    if (!w.unavailable_reason.empty() && !w.measured_value.has_value()) {
        w.geometry_state = (w.unavailable_reason == "probe_outside_board_outline")
                               ? WitnessGeometryState::OffBoard
                               : WitnessGeometryState::Unavailable;
        w.highlight_allowed = false;
        w.expected_geometry_fingerprint.clear();
        return;
    }
    if (geom.has_closed_outline && !point_on_board_outline(geom, w.location_um)) {
        w.geometry_state = WitnessGeometryState::OffBoard;
        w.highlight_allowed = false;
        w.expected_geometry_fingerprint.clear();
        if (w.unavailable_reason.empty()) {
            w.unavailable_reason = "feature_outside_board_outline";
        }
        return;
    }
    const BoardGeometryObject* obj = geom.find_object(w.object_id);
    if (!obj) {
        w.geometry_state = WitnessGeometryState::Missing;
        w.highlight_allowed = false;
        w.expected_geometry_fingerprint.clear();
        if (w.unavailable_reason.empty()) {
            w.unavailable_reason = "missing_target_geometry";
        }
        return;
    }
    const bool layer_matches =
        w.layer.empty() || obj->layer == w.layer || contains_string(obj->layers, w.layer);
    if (!layer_matches) {
        w.geometry_state = WitnessGeometryState::Stale;
        w.highlight_allowed = false;
        w.expected_geometry_fingerprint.clear();
        if (w.unavailable_reason.empty()) {
            w.unavailable_reason = "layer_geometry_mismatch";
        }
        return;
    }
    w.expected_geometry_fingerprint = obj->geometry_fingerprint;
    w.geometry_state = WitnessGeometryState::Linked;
    w.highlight_allowed = true;
}

void link_obligation_to_geometry(ElectricalIntentObligation& ob, const BoardGeometrySnapshot& geom) {
    if (ob.status == ObligationStatus::Unassessed || ob.object_id.empty() ||
        ob.object_id.rfind("board|", 0) == 0) {
        ob.geometry_state = WitnessGeometryState::Unavailable;
        ob.highlight_allowed = false;
        ob.expected_geometry_fingerprint.clear();
        return;
    }
    if (geom.has_closed_outline && !point_on_board_outline(geom, ob.location_um)) {
        ob.geometry_state = WitnessGeometryState::OffBoard;
        ob.highlight_allowed = false;
        ob.expected_geometry_fingerprint.clear();
        if (ob.unavailable_reason.empty()) {
            ob.unavailable_reason = "feature_outside_board_outline";
        }
        return;
    }
    const BoardGeometryObject* obj = geom.find_object(ob.object_id);
    if (!obj) {
        ob.geometry_state = WitnessGeometryState::Missing;
        ob.highlight_allowed = false;
        ob.expected_geometry_fingerprint.clear();
        if (ob.unavailable_reason.empty()) {
            ob.unavailable_reason = "missing_target_geometry";
        }
        return;
    }
    const bool layer_matches =
        ob.layer.empty() || obj->layer == ob.layer || contains_string(obj->layers, ob.layer);
    if (!layer_matches) {
        ob.geometry_state = WitnessGeometryState::Stale;
        ob.highlight_allowed = false;
        ob.expected_geometry_fingerprint.clear();
        if (ob.unavailable_reason.empty()) {
            ob.unavailable_reason = "layer_geometry_mismatch";
        }
        return;
    }
    ob.expected_geometry_fingerprint = obj->geometry_fingerprint;
    ob.geometry_state = WitnessGeometryState::Linked;
    ob.highlight_allowed = true;
}

std::vector<const BoardGeometryObject*> find_net_copper_objects(const BoardGeometrySnapshot& geom,
                                                                std::string_view net_name,
                                                                std::string_view required_layer = {}) {
    std::vector<const BoardGeometryObject*> out;
    for (const auto& obj : geom.objects) {
        if (obj.net_name != net_name) continue;
        if (obj.object_type != "track" && obj.object_type != "pad" && obj.object_type != "via") continue;
        if (!required_layer.empty() && obj.layer != required_layer &&
            !contains_string(obj.layers, required_layer)) {
            continue;
        }
        out.push_back(&obj);
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum labels and canonical ID builders
// ---------------------------------------------------------------------------

const char* witness_severity_str(WitnessSeverity severity) {
    switch (severity) {
        case WitnessSeverity::Error:    return "error";
        case WitnessSeverity::Major:    return "major";
        case WitnessSeverity::Warning:  return "warning";
        case WitnessSeverity::Advisory: return "advisory";
        case WitnessSeverity::Info:     return "info";
    }
    return "info";
}

const char* witness_geometry_state_str(WitnessGeometryState state) {
    switch (state) {
        case WitnessGeometryState::Linked:      return "linked";
        case WitnessGeometryState::Stale:       return "stale";
        case WitnessGeometryState::Missing:     return "missing";
        case WitnessGeometryState::OffBoard:    return "off_board";
        case WitnessGeometryState::Unavailable: return "unavailable";
    }
    return "unavailable";
}

const char* obligation_status_str(ObligationStatus status) {
    switch (status) {
        case ObligationStatus::Verified:   return "verified";
        case ObligationStatus::Violated:   return "violated";
        case ObligationStatus::Unassessed: return "unassessed";
    }
    return "unassessed";
}

const char* electrical_intent_domain_str(ElectricalIntentDomain domain) {
    switch (domain) {
        case ElectricalIntentDomain::PowerStageBridge: return "power_stage_bridge";
        case ElectricalIntentDomain::GateReturnLoop:   return "gate_return_loop";
        case ElectricalIntentDomain::KelvinSenseTap:   return "kelvin_sense_tap";
        case ElectricalIntentDomain::CommutationLoop:  return "commutation_loop";
        case ElectricalIntentDomain::ThermalDcSignoff: return "thermal_dc_signoff";
    }
    return "thermal_dc_signoff";
}

const char* electrical_intent_rule_id(ElectricalIntentDomain domain) {
    switch (domain) {
        case ElectricalIntentDomain::PowerStageBridge: return "electrical-intent.power-stage-bridge";
        case ElectricalIntentDomain::GateReturnLoop:   return "electrical-intent.gate-return-loop";
        case ElectricalIntentDomain::KelvinSenseTap:   return "electrical-intent.kelvin-sense-tap";
        case ElectricalIntentDomain::CommutationLoop:  return "electrical-intent.commutation-loop";
        case ElectricalIntentDomain::ThermalDcSignoff: return "electrical-intent.thermal-dc-signoff";
    }
    return "electrical-intent.thermal-dc-signoff";
}

std::int64_t quantize_um_to_nm(double value_um) {
    if (!std::isfinite(value_um)) return 0;
    const auto q = static_cast<std::int64_t>(std::llround(value_um * 1000.0));
    return q == 0 ? 0 : q;
}

std::string canonical_layer_span(const std::vector<std::string>& layers,
                                 const std::vector<std::string>& board_copper_layers) {
    const auto norm_layers = normalize_layer_list(layers, board_copper_layers);
    if (norm_layers.empty()) return "unknown";
    if (norm_layers.size() == 1) return norm_layers.front();
    return norm_layers.front() + ".." + norm_layers.back();
}

std::string make_pad_object_id(std::string_view layer_span,
                               std::string_view footprint_ref,
                               std::string_view pad_number,
                               Vec2 pos_um,
                               double drill_primary_um,
                               double drill_secondary_um) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "pad|" << (layer_span.empty() ? std::string_view("unknown") : layer_span)
      << "|" << footprint_ref << ":" << pad_number
      << "@" << quantize_um_to_nm(pos_um.x) << "," << quantize_um_to_nm(pos_um.y)
      << "|d" << quantize_um_to_nm(drill_primary_um) << "x" << quantize_um_to_nm(drill_secondary_um);
    return o.str();
}

std::string make_via_object_id(std::string_view layer_span,
                               std::string_view net_name,
                               Vec2 pos_um,
                               double drill_um,
                               double size_um) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "via|" << (layer_span.empty() ? std::string_view("unknown") : layer_span)
      << "|" << net_name
      << "@" << quantize_um_to_nm(pos_um.x) << "," << quantize_um_to_nm(pos_um.y)
      << "|d" << quantize_um_to_nm(drill_um) << "s" << quantize_um_to_nm(size_um);
    return o.str();
}

std::string make_track_object_id(std::string_view layer,
                                 std::string_view net_name,
                                 Vec2 start_um,
                                 Vec2 end_um,
                                 double width_um) {
    auto ax = quantize_um_to_nm(start_um.x);
    auto ay = quantize_um_to_nm(start_um.y);
    auto bx = quantize_um_to_nm(end_um.x);
    auto by = quantize_um_to_nm(end_um.y);
    if (std::tie(bx, by) < std::tie(ax, ay)) {
        std::swap(ax, bx);
        std::swap(ay, by);
    }
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "track|" << (layer.empty() ? std::string_view("unknown") : layer)
      << "|" << net_name
      << "@" << ax << "," << ay << "-" << bx << "," << by
      << "|w" << quantize_um_to_nm(width_um);
    return o.str();
}

std::string make_outline_corner_object_id(std::string_view source_kind,
                                          std::string_view layer,
                                          Vec2 pos_um,
                                          double radius_um,
                                          std::string_view reference) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "corner|" << (layer.empty() ? std::string_view("Edge.Cuts") : layer)
      << "|" << (source_kind.empty() ? std::string_view("outline_corner") : source_kind);
    if (!reference.empty()) {
        o << "|" << reference;
    }
    o << "@" << quantize_um_to_nm(pos_um.x) << "," << quantize_um_to_nm(pos_um.y)
      << "|r" << quantize_um_to_nm(radius_um);
    return o.str();
}

std::string make_feature_object_id(std::string_view object_type,
                                   std::string_view layer,
                                   std::string_view net_name,
                                   std::string_view reference,
                                   Vec2 pos_um,
                                   std::optional<Vec2> end_um) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << (object_type.empty() ? std::string_view("feature") : object_type)
      << "|" << (layer.empty() ? std::string_view("unknown") : layer)
      << "|" << net_name << "|" << reference;
    if (end_um) {
        auto ax = quantize_um_to_nm(pos_um.x);
        auto ay = quantize_um_to_nm(pos_um.y);
        auto bx = quantize_um_to_nm(end_um->x);
        auto by = quantize_um_to_nm(end_um->y);
        if (std::tie(bx, by) < std::tie(ax, ay)) {
            std::swap(ax, bx);
            std::swap(ay, by);
        }
        o << "@" << ax << "," << ay << "-" << bx << "," << by;
    } else {
        o << "@" << quantize_um_to_nm(pos_um.x) << "," << quantize_um_to_nm(pos_um.y);
    }
    return o.str();
}

std::string make_assembly_object_id(const KiCadFootprint& fp, std::string_view path) {
    return make_feature_object_id("footprint", fp.layer, "", fp.reference, fp.position_um) +
           "|" + fp.uuid + "|" + std::string(path);
}

std::string make_board_scope_object_id(std::string_view scope_name) {
    return "board|" + std::string(scope_name);
}

// ---------------------------------------------------------------------------
// BoardGeometrySnapshot & Lookup
// ---------------------------------------------------------------------------

const BoardGeometryObject* BoardGeometrySnapshot::find_object(std::string_view object_id) const {
    const auto it = std::lower_bound(
        objects.begin(), objects.end(), object_id,
        [](const BoardGeometryObject& obj, std::string_view key) { return obj.object_id < key; });
    if (it != objects.end() && it->object_id == object_id) {
        return &(*it);
    }
    return nullptr;
}

const FindingWitness* FindingWitnessBundle::find_witness(std::string_view witness_id) const {
    for (const auto& w : witnesses) {
        if (w.witness_id == witness_id) return &w;
    }
    return nullptr;
}

const ElectricalIntentObligation* FindingWitnessBundle::find_obligation(
    std::string_view obligation_id) const {
    for (const auto& ob : obligations) {
        if (ob.obligation_id == obligation_id) return &ob;
    }
    return nullptr;
}

bool point_on_board_outline(const BoardGeometrySnapshot& geom, Vec2 pos_um) {
    if (!geom.has_closed_outline || geom.outlines.empty()) {
        return true;
    }
    bool in_outer = false;
    for (const auto& c : geom.outlines) {
        if (c.is_cutout) continue;
        if (point_in_polygon(pos_um, c.polygon_um) ||
            point_on_polygon_boundary(pos_um, c.polygon_um, kBoundaryTolUm)) {
            in_outer = true;
            break;
        }
    }
    if (!in_outer) return false;
    for (const auto& c : geom.outlines) {
        if (!c.is_cutout) continue;
        if (point_on_polygon_boundary(pos_um, c.polygon_um, kBoundaryTolUm)) {
            return true;  // Corner or edge on cutout boundary is valid outline geometry.
        }
        if (point_in_polygon(pos_um, c.polygon_um)) {
            return false;
        }
    }
    return true;
}

BoardGeometrySnapshot build_board_geometry_snapshot(const KiCadPcb& pcb,
                                                    bool include_assembly,
                                                    bool include_zones) {
    BoardGeometrySnapshot snap;
    const auto board_copper = pcb.copper_layer_names();
    snap.layers = board_copper;
    if (std::find(snap.layers.begin(), snap.layers.end(), "Edge.Cuts") == snap.layers.end()) {
        snap.layers.push_back("Edge.Cuts");
    }

    auto register_layer = [&](const std::string& l) {
        if (l.empty()) return;
        if (std::find(snap.layers.begin(), snap.layers.end(), l) == snap.layers.end()) {
            snap.layers.push_back(l);
        }
    };

    auto add_obj = [&](BoardGeometryObject obj) {
        obj.geometry_fingerprint = compute_object_fingerprint(obj);
        snap.bounds_um.add(obj.pos_um);
        if (obj.end_um) snap.bounds_um.add(*obj.end_um);
        for (const auto& l : obj.layers) register_layer(l);
        register_layer(obj.layer);
        snap.objects.push_back(std::move(obj));
    };

    // 1. Closed Edge.Cuts outlines, cutouts, and concave corner vertices/arcs.
    std::vector<Box> skipped;
    const auto edges = detail::board_edges(pcb, skipped, kArcChordErrorUm);
    snap.notes = detail::outline_notes(skipped);
    const auto loops = build_outline_loops_local(edges);
    snap.has_closed_outline = !loops.empty();
    for (const auto& loop : loops) {
        OutlineContourGeom cg;
        cg.polygon_um = loop.polygon;
        cg.is_cutout = loop.is_cutout;
        for (const auto& p : loop.polygon) snap.bounds_um.add(p);
        snap.outlines.push_back(std::move(cg));

        double area = 0.0;
        for (std::size_t i = 0; i < loop.polygon.size(); ++i) {
            area += cross(loop.polygon[i] - loop.polygon.front(),
                          loop.polygon[(i + 1) % loop.polygon.size()] - loop.polygon.front());
        }
        bool positive = area > 0.0;
        if (loop.is_cutout) positive = !positive;
        const double side = positive ? 1.0 : -1.0;

        if (!loop.edges.empty()) {
            const auto* prev = &loop.edges.back();
            for (const auto& edge : loop.edges) {
                const Vec2 u = prev->outgoing();
                const Vec2 v = edge.incoming();
                // Two chords of a curve make no corner.
                if (!(edge.curve && prev->curve) && side * cross(u, v) < -1e-4 * norm(u) * norm(v)) {
                    BoardGeometryObject obj;
                    obj.object_type = "outline_corner";
                    obj.layer = "Edge.Cuts";
                    obj.layer_span = "Edge.Cuts";
                    obj.layers = {"Edge.Cuts"};
                    obj.pos_um = edge.a;
                    obj.radius_um = 0.0;
                    obj.object_id = make_outline_corner_object_id("outline_corner", "Edge.Cuts", edge.a, 0.0);
                    add_obj(std::move(obj));
                }
                if (edge.mid && side * cross(*edge.mid - edge.a, edge.b - edge.a) < 0.0) {
                    const double rad = norm(v);
                    BoardGeometryObject obj;
                    obj.object_type = "outline_arc";
                    obj.layer = "Edge.Cuts";
                    obj.layer_span = "Edge.Cuts";
                    obj.layers = {"Edge.Cuts"};
                    obj.pos_um = *edge.mid;
                    obj.radius_um = rad;
                    obj.object_id = make_outline_corner_object_id("outline_arc", "Edge.Cuts", *edge.mid, rad);
                    add_obj(std::move(obj));
                }
                prev = &edge;
            }
        }
    }

    // Canonicalize outlines order so geometry_digest is independent of file order.
    std::sort(snap.outlines.begin(), snap.outlines.end(),
              [](const OutlineContourGeom& a, const OutlineContourGeom& b) {
                  auto first_pt = [](const OutlineContourGeom& g) -> std::pair<std::int64_t, std::int64_t> {
                      if (g.polygon_um.empty()) return {0, 0};
                      std::pair<std::int64_t, std::int64_t> best{quantize_um_to_nm(g.polygon_um[0].x),
                                                                quantize_um_to_nm(g.polygon_um[0].y)};
                      for (const auto& p : g.polygon_um) {
                          const std::pair<std::int64_t, std::int64_t> cur{quantize_um_to_nm(p.x),
                                                                         quantize_um_to_nm(p.y)};
                          if (cur < best) best = cur;
                      }
                      return best;
                  };
                  return std::tuple{a.is_cutout, a.polygon_um.size(), first_pt(a)} <
                         std::tuple{b.is_cutout, b.polygon_um.size(), first_pt(b)};
              });

    // 2. Footprint pads (and oval slot inside-corner ends).
    for (const auto& fp : pcb.footprints) {
        const auto* node = pcb.root.is_list && fp.top_level_index > 0 && fp.top_level_index < pcb.root.size()
                               ? &pcb.root.items[fp.top_level_index] : nullptr;
        if (include_assembly) {
            const auto* path = node ? node->find("path") : nullptr;
            BoardGeometryObject obj;
            obj.object_id = make_assembly_object_id(fp, path ? path->atom_at(1) : "");
            obj.object_type = "footprint";
            obj.layer = obj.layer_span = fp.layer;
            obj.layers = {fp.layer};
            obj.reference = fp.reference;
            obj.pos_um = fp.position_um;
            add_obj(std::move(obj));
        }
        std::vector<const KiCadSExpr*> pad_nodes;
        if (node) pad_nodes = node->find_all("pad");
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const KiCadPad& pad = fp.pads[pi];
            double d1 = 0.0;
            double d2 = 0.0;
            std::vector<std::string> pad_layers;
            std::string span;
            const std::string pid = pad_oval_dims_and_id(pcb, fp, pi, board_copper, d1, d2, pad_layers, span);

            BoardGeometryObject obj;
            obj.object_id = pid;
            obj.object_type = "pad";
            obj.layer = pad_layers.empty() ? "F.Cu" : pad_layers.front();
            obj.layer_span = span;
            obj.layers = pad_layers;
            obj.net_name = pad.net_name;
            obj.reference = fp.reference + ":" + pad.pad_number;
            obj.pos_um = pad.position_um;
            obj.width_um = pad.size_um.x;
            obj.height_um = pad.size_um.y;
            obj.diameter_um = d1;
            add_obj(std::move(obj));

            // Oval pad drill slot inside radii match audit_inside_corners().
            if (pi < pad_nodes.size()) {
                const auto* drill = pad_nodes[pi]->find("drill");
                if (drill && drill->size() >= 4 && drill->atom_at(1) == "oval") {
                    const double w = drill->number_at(2) * 1000.0;
                    const double h = drill->number_at(3) * 1000.0;
                    if (w != h && std::min(w, h) > 0.0) {
                        const double slot_r = std::min(w, h) * 0.5;
                        const Vec2 axis = kicad_rotate_vec(w > h ? Vec2{w * 0.5, 0.0} : Vec2{0.0, h * 0.5},
                                                           pad.rotation_deg);
                        const std::string ref_pad = fp.reference + ":" + pad.pad_number;
                        for (const Vec2 pt : {pad.position_um - axis, pad.position_um + axis}) {
                            BoardGeometryObject slot_obj;
                            slot_obj.object_type = "oval_slot";
                            slot_obj.layer = "Edge.Cuts";
                            slot_obj.layer_span = "Edge.Cuts";
                            slot_obj.layers = {"Edge.Cuts"};
                            slot_obj.reference = ref_pad;
                            slot_obj.pos_um = pt;
                            slot_obj.radius_um = slot_r;
                            slot_obj.object_id = make_outline_corner_object_id(
                                "oval_slot", "Edge.Cuts", pt, slot_r, ref_pad);
                            add_obj(std::move(slot_obj));
                        }
                    }
                }
            }
        }
    }

    // 3. Vias.
    for (const auto& via : pcb.vias) {
        const auto vlayers = via_layers_for_id(via, board_copper);
        const std::string span = canonical_layer_span(vlayers, board_copper);
        BoardGeometryObject obj;
        obj.object_type = "via";
        obj.layer = vlayers.empty() ? "F.Cu" : vlayers.front();
        obj.layer_span = span;
        obj.layers = vlayers;
        obj.net_name = via.net_name;
        obj.pos_um = via.position_um;
        obj.diameter_um = via.drill_um;
        obj.width_um = via.size_um;
        obj.object_id = make_via_object_id(span, via.net_name, via.position_um, via.drill_um, via.size_um);
        add_obj(std::move(obj));
    }

    // 4. Straight copper segments and routed copper arc chords.
    auto add_segment = [&](const KiCadSegment& seg) {
        BoardGeometryObject obj;
        obj.object_type = "track";
        obj.layer = seg.layer;
        obj.layer_span = seg.layer;
        obj.layers = {seg.layer};
        obj.net_name = seg.net_name;
        obj.pos_um = seg.start_um;
        obj.end_um = seg.end_um;
        obj.width_um = seg.width_um;
        obj.object_id = make_track_object_id(seg.layer, seg.net_name, seg.start_um, seg.end_um, seg.width_um);
        add_obj(std::move(obj));
    };
    for (const auto& seg : pcb.segments) {
        add_segment(seg);
    }
    for (const auto& arc : pcb.arcs) {
        BoardGeometryObject obj;
        obj.object_type = "track";
        obj.layer = arc.layer;
        obj.layer_span = arc.layer;
        obj.layers = {arc.layer};
        obj.net_name = arc.net_name;
        obj.pos_um = arc.start_um;
        obj.end_um = arc.end_um;
        obj.width_um = arc.width_um;
        obj.object_id = make_track_object_id(arc.layer, arc.net_name, arc.start_um, arc.end_um, arc.width_um);
        add_obj(std::move(obj));
    }

    // 5. Filled copper zones (registered on demand for zone-to-zone insulation witnesses).
    if (include_zones) {
        for (const auto& zone : pcb.zones) {
            if (zone.is_keepout) continue;
            for (const auto& fill : zone.filled_polygons) {
                if (fill.pts_um.size() < 3) continue;
                Box b;
                for (const Vec2 p : fill.pts_um) b.add(p);
                if (b.empty()) continue;
                const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
                BoardGeometryObject obj;
                obj.object_type = "zone";
                obj.layer = fill.layer;
                obj.layer_span = fill.layer;
                obj.layers = {fill.layer};
                obj.net_name = zone.net_name;
                obj.reference = zone.name.empty() ? zone.net_name : zone.name;
                obj.pos_um = center;
                obj.width_um = std::max(0.0, b.x1 - b.x0);
                obj.height_um = std::max(0.0, b.y1 - b.y0);
                obj.object_id = make_feature_object_id("zone", fill.layer, zone.net_name, obj.reference, center);
                snap.bounds_um.add(b);
                add_obj(std::move(obj));
            }
        }
    }

    // Deduplicate and sort canonically by object_id (invariant under input reordering).
    std::sort(snap.objects.begin(), snap.objects.end(),
              [](const BoardGeometryObject& a, const BoardGeometryObject& b) {
                  return std::tie(a.object_id, a.geometry_fingerprint) <
                         std::tie(b.object_id, b.geometry_fingerprint);
              });
    snap.objects.erase(
        std::unique(snap.objects.begin(), snap.objects.end(),
                    [](const BoardGeometryObject& a, const BoardGeometryObject& b) {
                        return a.object_id == b.object_id;
                    }),
        snap.objects.end());

    // Compute board geometry digest strictly from canonical sorted objects and outlines.
    std::ostringstream digest_buf;
    digest_buf.imbue(std::locale::classic());
    digest_buf << "v1|outlines=" << snap.outlines.size();
    for (const auto& c : snap.outlines) {
        digest_buf << "|c" << (c.is_cutout ? 1 : 0) << ":" << c.polygon_um.size();
        // Order-invariant perimeter point set summary for outline digest.
        std::vector<std::pair<std::int64_t, std::int64_t>> pts;
        pts.reserve(c.polygon_um.size());
        for (const auto& p : c.polygon_um) {
            pts.emplace_back(quantize_um_to_nm(p.x), quantize_um_to_nm(p.y));
        }
        std::sort(pts.begin(), pts.end());
        for (const auto& [qx, qy] : pts) {
            digest_buf << "(" << qx << "," << qy << ")";
        }
    }
    digest_buf << "|objects=" << snap.objects.size();
    for (const auto& obj : snap.objects) {
        digest_buf << "|" << obj.object_id << "=" << obj.geometry_fingerprint;
    }
    snap.geometry_digest = fnv1a_hex(digest_buf.str());
    return snap;
}

// ---------------------------------------------------------------------------
// Off-board & layer probe helper
// ---------------------------------------------------------------------------

FindingWitness probe_board_location(const KiCadPcb& pcb,
                                    const BoardGeometrySnapshot& geom,
                                    const BoardProbeQuery& query) {
    (void)pcb;
    FindingWitness w;
    w.rule_id = "board-probe.location";
    w.category = "probe";
    w.severity = WitnessSeverity::Info;
    w.layer = query.layer.empty() ? "F.Cu" : query.layer;
    w.layer_span = w.layer;
    w.layers = {w.layer};
    w.location_um = query.pos_um;
    w.units = "mm";
    w.reference = query.label;
    w.object_id = make_feature_object_id("probe", w.layer, "", query.label, query.pos_um);
    w.witness_id = w.rule_id + "|" + w.object_id;

    if (geom.has_closed_outline && !point_on_board_outline(geom, query.pos_um)) {
        w.measured_value = std::nullopt;
        w.unavailable_reason = "probe_outside_board_outline";
        w.geometry_state = WitnessGeometryState::OffBoard;
        w.highlight_allowed = false;
        w.message = "Probe location lies outside the closed board outline.";
        return w;
    }

    // Locate the closest geometry object on the requested layer (if any).
    const BoardGeometryObject* best_obj = nullptr;
    double best_dist = std::numeric_limits<double>::infinity();
    for (const auto& obj : geom.objects) {
        if (obj.layer != w.layer && !contains_string(obj.layers, w.layer)) continue;
        double d = norm(obj.pos_um - query.pos_um);
        if (obj.end_um) {
            d = dist_point_segment(query.pos_um, obj.pos_um, *obj.end_um);
        }
        if (d + 1e-9 < best_dist ||
            (std::abs(d - best_dist) <= 1e-9 && (!best_obj || obj.object_id < best_obj->object_id))) {
            best_dist = d;
            best_obj = &obj;
        }
    }

    if (!best_obj) {
        w.measured_value = std::nullopt;
        w.unavailable_reason = "no_object_on_requested_layer";
        w.geometry_state = WitnessGeometryState::Missing;
        w.highlight_allowed = false;
        w.message = "No board object exists on the requested layer.";
        return w;
    }

    w.object_id = best_obj->object_id;
    w.witness_id = w.rule_id + "|" + w.object_id;
    w.layer_span = best_obj->layer_span;
    w.layers = best_obj->layers;
    w.measured_value = best_dist / 1000.0;
    w.expected_geometry_fingerprint = best_obj->geometry_fingerprint;
    w.geometry_state = WitnessGeometryState::Linked;
    w.highlight_allowed = true;
    w.net_name = best_obj->net_name;
    w.message = "Matched nearest object on requested layer.";
    return w;
}

// ---------------------------------------------------------------------------
// Electrical-intent obligation evaluator (item 170 contract extension)
// ---------------------------------------------------------------------------

namespace {

std::vector<ElectricalIntentObligation> evaluate_electrical_intent_obligations(
    const KiCadPcb& pcb,
    const BoardGeometrySnapshot& geom,
    const ElectricalIntentInputs& inputs) {
    auto out = inputs.solver_results;
    const auto has_result = [&](ElectricalIntentDomain domain) {
        return std::any_of(inputs.solver_results.begin(), inputs.solver_results.end(),
                           [domain](const auto& row) { return row.domain == domain; });
    };

    // 1. Power-stage bridges (Item 192)
    if (inputs.power_bridges.empty() && !has_result(ElectricalIntentDomain::PowerStageBridge)) {
        ElectricalIntentObligation ob;
        ob.domain = ElectricalIntentDomain::PowerStageBridge;
        ob.rule_id = "electrical-intent.power-stage-bridge";
        ob.obligation_id = ob.rule_id + "|board|power_stage_bridge";
        ob.status = ObligationStatus::Unassessed;
        ob.object_id = make_board_scope_object_id("power_stage_bridge");
        ob.layer = "board";
        ob.layer_span = "board";
        ob.units = "mm";
        ob.unavailable_reason = "missing_electrical_intent_inputs";
        ob.missing_assumptions = {"operating_current_loads", "power_stage_bridge_contracts"};
        ob.geometry_state = WitnessGeometryState::Unavailable;
        ob.highlight_allowed = false;
        ob.message = "Power-stage polygon bridge contract not supplied; clean DRC does not verify bridge ampacity.";
        out.push_back(std::move(ob));
    } else {
        auto contracts = inputs.power_bridges;
        std::sort(contracts.begin(), contracts.end(), [](const PowerBridgeContract& a, const PowerBridgeContract& b) {
            return std::tie(a.net_name, a.layer, a.contract_id, a.min_width_mm) <
                   std::tie(b.net_name, b.layer, b.contract_id, b.min_width_mm);
        });
        for (const auto& c : contracts) {
            ElectricalIntentObligation ob;
            ob.domain = ElectricalIntentDomain::PowerStageBridge;
            ob.rule_id = "electrical-intent.power-stage-bridge";
            ob.net_name = c.net_name;
            ob.reference = c.contract_id;
            ob.units = "mm";
            ob.limit_value = c.min_width_mm > 0.0 ? std::optional<double>(c.min_width_mm) : std::nullopt;
            const auto objs = find_net_copper_objects(geom, c.net_name, c.layer);
            const BoardGeometryObject* min_track = nullptr;
            for (const auto* obj : objs) {
                if (obj->object_type != "track") continue;
                if (!min_track || obj->width_um < min_track->width_um - 1e-9 ||
                    (std::abs(obj->width_um - min_track->width_um) <= 1e-9 &&
                     obj->object_id < min_track->object_id)) {
                    min_track = obj;
                }
            }
            if (!c.current_load_known || !(c.min_width_mm > 0.0)) {
                ob.status = ObligationStatus::Unassessed;
                ob.object_id = min_track ? min_track->object_id : make_board_scope_object_id("power_stage_bridge:" + c.net_name);
                ob.layer = min_track ? min_track->layer : (c.layer.empty() ? "board" : c.layer);
                ob.layer_span = min_track ? min_track->layer_span : ob.layer;
                ob.layers = min_track ? min_track->layers : std::vector<std::string>{};
                ob.location_um = min_track ? min_track->pos_um : Vec2{0.0, 0.0};
                ob.unavailable_reason = "missing_bridge_assumptions";
                if (!c.current_load_known) ob.missing_assumptions.push_back("operating_current_loads");
                if (!(c.min_width_mm > 0.0)) ob.missing_assumptions.push_back("min_bridge_width_mm");
                ob.message = "Power-stage bridge obligation requires known operating current and minimum bridge width.";
            } else if (!min_track) {
                ob.status = ObligationStatus::Violated;
                ob.object_id = make_board_scope_object_id("power_stage_bridge:" + c.net_name);
                ob.layer = c.layer.empty() ? "board" : c.layer;
                ob.layer_span = ob.layer;
                ob.measured_value = 0.0;
                ob.unavailable_reason = "missing_target_geometry";
                ob.message = "No copper bridge segment found on net " + c.net_name + ".";
            } else {
                ob.object_id = min_track->object_id;
                ob.layer = min_track->layer;
                ob.layer_span = min_track->layer_span;
                ob.layers = min_track->layers;
                ob.location_um = min_track->pos_um;
                ob.end_um = min_track->end_um;
                const double width_mm = min_track->width_um / 1000.0;
                ob.measured_value = width_mm;
                if (width_mm + 1e-9 >= c.min_width_mm) {
                    ob.status = ObligationStatus::Verified;
                    ob.message = "Power-stage bridge copper width meets contract minimum.";
                } else {
                    ob.status = ObligationStatus::Violated;
                    ob.message = "Power-stage bridge copper width is below contract minimum.";
                }
            }
            ob.obligation_id = ob.rule_id + "|" + (c.contract_id.empty() ? std::string() : (c.contract_id + "|")) + ob.object_id;
            link_obligation_to_geometry(ob, geom);
            out.push_back(std::move(ob));
        }
    }

    // 2. Gate-drive and switching-return loops (Item 193)
    if (inputs.gate_returns.empty() && !has_result(ElectricalIntentDomain::GateReturnLoop)) {
        ElectricalIntentObligation ob;
        ob.domain = ElectricalIntentDomain::GateReturnLoop;
        ob.rule_id = "electrical-intent.gate-return-loop";
        ob.obligation_id = ob.rule_id + "|board|gate_return_loop";
        ob.status = ObligationStatus::Unassessed;
        ob.object_id = make_board_scope_object_id("gate_return_loop");
        ob.layer = "board";
        ob.layer_span = "board";
        ob.units = "mm";
        ob.unavailable_reason = "missing_electrical_intent_inputs";
        ob.missing_assumptions = {"gate_return_pair_contracts", "switching_frequency_and_rise_time"};
        ob.geometry_state = WitnessGeometryState::Unavailable;
        ob.highlight_allowed = false;
        ob.message = "Gate-return loop contract not supplied; clean DRC does not verify gate loop routing.";
        out.push_back(std::move(ob));
    } else {
        auto contracts = inputs.gate_returns;
        std::sort(contracts.begin(), contracts.end(), [](const GateReturnContract& a, const GateReturnContract& b) {
            return std::tie(a.gate_net, a.return_net, a.contract_id) <
                   std::tie(b.gate_net, b.return_net, b.contract_id);
        });
        for (const auto& c : contracts) {
            ElectricalIntentObligation ob;
            ob.domain = ElectricalIntentDomain::GateReturnLoop;
            ob.rule_id = "electrical-intent.gate-return-loop";
            ob.net_name = c.gate_net;
            ob.reference = c.contract_id;
            ob.units = "mm";
            ob.limit_value = c.max_length_mm > 0.0 ? std::optional<double>(c.max_length_mm) : std::nullopt;
            const auto gate_objs = find_net_copper_objects(geom, c.gate_net);
            const auto ret_objs = find_net_copper_objects(geom, c.return_net);
            const BoardGeometryObject* rep = nullptr;
            double total_len_mm = 0.0;
            for (const auto* obj : gate_objs) {
                if (obj->object_type != "track" || !obj->end_um) continue;
                total_len_mm += norm(*obj->end_um - obj->pos_um) / 1000.0;
                if (!rep || obj->object_id < rep->object_id) rep = obj;
            }
            if (!(c.max_length_mm > 0.0) || c.gate_net.empty() || c.return_net.empty()) {
                ob.status = ObligationStatus::Unassessed;
                ob.object_id = make_board_scope_object_id("gate_return_loop:" + c.gate_net);
                ob.layer = "board";
                ob.layer_span = "board";
                ob.unavailable_reason = "missing_gate_return_assumptions";
                ob.missing_assumptions = {"gate_return_pair_contracts"};
                ob.message = "Gate-return contract is incomplete.";
            } else if (!rep || ret_objs.empty()) {
                ob.status = ObligationStatus::Violated;
                ob.object_id = rep ? rep->object_id : make_board_scope_object_id("gate_return_loop:" + c.gate_net);
                ob.layer = rep ? rep->layer : "board";
                ob.layer_span = rep ? rep->layer_span : "board";
                ob.layers = rep ? rep->layers : std::vector<std::string>{};
                ob.location_um = rep ? rep->pos_um : Vec2{0.0, 0.0};
                ob.measured_value = total_len_mm;
                ob.message = "Missing gate or return copper for gate-return loop contract.";
            } else {
                ob.object_id = rep->object_id;
                ob.layer = rep->layer;
                ob.layer_span = rep->layer_span;
                ob.layers = rep->layers;
                ob.location_um = rep->pos_um;
                ob.end_um = rep->end_um;
                ob.measured_value = total_len_mm;
                if (total_len_mm <= c.max_length_mm + 1e-9) {
                    ob.status = ObligationStatus::Verified;
                    ob.message = "Gate-return loop routed length meets contract limit.";
                } else {
                    ob.status = ObligationStatus::Violated;
                    ob.message = "Gate-return loop routed length exceeds contract limit.";
                }
            }
            ob.obligation_id = ob.rule_id + "|" + (c.contract_id.empty() ? std::string() : (c.contract_id + "|")) + ob.object_id;
            link_obligation_to_geometry(ob, geom);
            out.push_back(std::move(ob));
        }
    }

    // 3. Kelvin sense taps (Item 194)
    if (inputs.kelvin_senses.empty() && !has_result(ElectricalIntentDomain::KelvinSenseTap)) {
        ElectricalIntentObligation ob;
        ob.domain = ElectricalIntentDomain::KelvinSenseTap;
        ob.rule_id = "electrical-intent.kelvin-sense-tap";
        ob.obligation_id = ob.rule_id + "|board|kelvin_sense_tap";
        ob.status = ObligationStatus::Unassessed;
        ob.object_id = make_board_scope_object_id("kelvin_sense_tap");
        ob.layer = "board";
        ob.layer_span = "board";
        ob.units = "mm";
        ob.unavailable_reason = "missing_electrical_intent_inputs";
        ob.missing_assumptions = {"kelvin_sense_tap_contracts", "quiet_zone_boundary"};
        ob.geometry_state = WitnessGeometryState::Unavailable;
        ob.highlight_allowed = false;
        ob.message = "Kelvin sense-tap contract not supplied; clean DRC does not verify sense-tap branch location.";
        out.push_back(std::move(ob));
    } else {
        auto contracts = inputs.kelvin_senses;
        std::sort(contracts.begin(), contracts.end(), [](const KelvinSenseContract& a, const KelvinSenseContract& b) {
            return std::tie(a.sense_net, a.tap_ref, a.tap_pad, a.contract_id) <
                   std::tie(b.sense_net, b.tap_ref, b.tap_pad, b.contract_id);
        });
        for (const auto& c : contracts) {
            ElectricalIntentObligation ob;
            ob.domain = ElectricalIntentDomain::KelvinSenseTap;
            ob.rule_id = "electrical-intent.kelvin-sense-tap";
            ob.net_name = c.sense_net;
            ob.reference = c.tap_ref + ":" + c.tap_pad;
            ob.units = "mm";
            ob.limit_value = c.max_tap_distance_mm > 0.0 ? std::optional<double>(c.max_tap_distance_mm) : std::nullopt;
            const BoardGeometryObject* tap_pad = nullptr;
            for (const auto& obj : geom.objects) {
                if (obj.object_type == "pad" && obj.reference == ob.reference) {
                    tap_pad = &obj;
                    break;
                }
            }
            const auto raw_sense_objs = find_net_copper_objects(geom, c.sense_net);
            std::vector<const BoardGeometryObject*> sense_objs;
            for (const auto* s : raw_sense_objs) {
                if (tap_pad && s->object_id == tap_pad->object_id) continue;
                if (s->object_type == "track" || s->object_type == "via") {
                    sense_objs.push_back(s);
                }
            }
            if (!(c.max_tap_distance_mm > 0.0) || c.sense_net.empty() || c.tap_ref.empty()) {
                ob.status = ObligationStatus::Unassessed;
                ob.object_id = make_board_scope_object_id("kelvin_sense_tap:" + c.sense_net);
                ob.layer = "board";
                ob.layer_span = "board";
                ob.unavailable_reason = "missing_kelvin_assumptions";
                ob.missing_assumptions = {"kelvin_sense_tap_contracts"};
                ob.message = "Kelvin sense-tap contract is incomplete.";
            } else if (!tap_pad || sense_objs.empty()) {
                ob.status = ObligationStatus::Violated;
                ob.object_id = tap_pad ? tap_pad->object_id : make_board_scope_object_id("kelvin_sense_tap:" + c.sense_net);
                ob.layer = tap_pad ? tap_pad->layer : "board";
                ob.layer_span = tap_pad ? tap_pad->layer_span : "board";
                ob.layers = tap_pad ? tap_pad->layers : std::vector<std::string>{};
                ob.location_um = tap_pad ? tap_pad->pos_um : Vec2{0.0, 0.0};
                ob.unavailable_reason = tap_pad ? "" : "missing_target_geometry";
                ob.message = "Target tap pad or sense-net copper is absent.";
            } else {
                double best_mm = std::numeric_limits<double>::infinity();
                for (const auto* s : sense_objs) {
                    const double d_um = s->end_um ? dist_point_segment(tap_pad->pos_um, s->pos_um, *s->end_um)
                                                  : norm(tap_pad->pos_um - s->pos_um);
                    best_mm = std::min(best_mm, d_um / 1000.0);
                }
                ob.object_id = tap_pad->object_id;
                ob.layer = tap_pad->layer;
                ob.layer_span = tap_pad->layer_span;
                ob.layers = tap_pad->layers;
                ob.location_um = tap_pad->pos_um;
                ob.measured_value = best_mm;
                if (best_mm <= c.max_tap_distance_mm + 1e-9) {
                    ob.status = ObligationStatus::Verified;
                    ob.message = "Kelvin sense copper taps within contract distance of target pad.";
                } else {
                    ob.status = ObligationStatus::Violated;
                    ob.message = "Kelvin sense tap distance exceeds contract limit.";
                }
            }
            ob.obligation_id = ob.rule_id + "|" + (c.contract_id.empty() ? std::string() : (c.contract_id + "|")) + ob.object_id;
            link_obligation_to_geometry(ob, geom);
            out.push_back(std::move(ob));
        }
    }

    // 4. Switching commutation loops (Item 196)
    if (inputs.commutation_loops.empty() && !has_result(ElectricalIntentDomain::CommutationLoop)) {
        ElectricalIntentObligation ob;
        ob.domain = ElectricalIntentDomain::CommutationLoop;
        ob.rule_id = "electrical-intent.commutation-loop";
        ob.obligation_id = ob.rule_id + "|board|commutation_loop";
        ob.status = ObligationStatus::Unassessed;
        ob.object_id = make_board_scope_object_id("commutation_loop");
        ob.layer = "board";
        ob.layer_span = "board";
        ob.units = "nH";
        ob.unavailable_reason = "missing_inductance_model_and_contracts";
        ob.missing_assumptions = {"calibrated_partial_inductance_model", "commutation_loop_contracts"};
        ob.geometry_state = WitnessGeometryState::Unavailable;
        ob.highlight_allowed = false;
        ob.message = "Commutation-loop inductance was not run; clean DRC never implies inductance sign-off.";
        out.push_back(std::move(ob));
    } else {
        auto contracts = inputs.commutation_loops;
        std::sort(contracts.begin(), contracts.end(),
                  [](const CommutationLoopContract& a, const CommutationLoopContract& b) {
                      return std::tie(a.switch_net, a.return_net, a.contract_id) <
                             std::tie(b.switch_net, b.return_net, b.contract_id);
                  });
        for (const auto& c : contracts) {
            ElectricalIntentObligation ob;
            ob.domain = ElectricalIntentDomain::CommutationLoop;
            ob.rule_id = "electrical-intent.commutation-loop";
            ob.net_name = c.switch_net;
            ob.reference = c.contract_id;
            ob.units = "nH";
            ob.limit_value = c.max_inductance_nh > 0.0 ? std::optional<double>(c.max_inductance_nh) : std::nullopt;
            const auto sw_objs = find_net_copper_objects(geom, c.switch_net);
            const BoardGeometryObject* rep = sw_objs.empty() ? nullptr : sw_objs.front();
            if (!c.calibrated_inductance_nh.has_value() || !(c.max_inductance_nh > 0.0)) {
                ob.status = ObligationStatus::Unassessed;
                ob.object_id = rep ? rep->object_id : make_board_scope_object_id("commutation_loop:" + c.switch_net);
                ob.layer = rep ? rep->layer : "board";
                ob.layer_span = rep ? rep->layer_span : "board";
                ob.layers = rep ? rep->layers : std::vector<std::string>{};
                ob.location_um = rep ? rep->pos_um : Vec2{0.0, 0.0};
                ob.unavailable_reason = "missing_calibrated_inductance";
                if (!c.calibrated_inductance_nh.has_value()) {
                    ob.missing_assumptions.push_back("calibrated_partial_inductance_model");
                }
                if (!(c.max_inductance_nh > 0.0)) {
                    ob.missing_assumptions.push_back("max_inductance_nh");
                }
                ob.message = "Commutation-loop obligation remains unassessed without calibrated partial inductance.";
            } else {
                ob.object_id = rep ? rep->object_id : make_board_scope_object_id("commutation_loop:" + c.switch_net);
                ob.layer = rep ? rep->layer : "board";
                ob.layer_span = rep ? rep->layer_span : "board";
                ob.layers = rep ? rep->layers : std::vector<std::string>{};
                ob.location_um = rep ? rep->pos_um : Vec2{0.0, 0.0};
                ob.end_um = rep ? rep->end_um : std::nullopt;
                ob.measured_value = *c.calibrated_inductance_nh;
                if (*c.calibrated_inductance_nh <= c.max_inductance_nh + 1e-9) {
                    ob.status = ObligationStatus::Verified;
                    ob.message = "Calibrated commutation-loop partial inductance meets contract limit.";
                } else {
                    ob.status = ObligationStatus::Violated;
                    ob.message = "Calibrated commutation-loop partial inductance exceeds contract limit.";
                }
            }
            ob.obligation_id = ob.rule_id + "|" + (c.contract_id.empty() ? std::string() : (c.contract_id + "|")) + ob.object_id;
            link_obligation_to_geometry(ob, geom);
            out.push_back(std::move(ob));
        }
    }

    // 5. Thermal / DC sign-off
    {
        ElectricalIntentObligation ob;
        ob.domain = ElectricalIntentDomain::ThermalDcSignoff;
        ob.rule_id = "electrical-intent.thermal-dc-signoff";
        ob.object_id = make_board_scope_object_id("thermal_dc_signoff");
        ob.obligation_id = ob.rule_id + "|" + ob.object_id;
        ob.layer = "board";
        ob.layer_span = "board";
        ob.units = "C";

        std::vector<std::string> missing;
        if (!pcb.stackup.has_stackup) missing.push_back("stackup_copper_thickness");
        if (!inputs.thermal_dc.has_value()) {
            missing.push_back("ambient_and_cooling_boundary");
            missing.push_back("operating_dc_loads");
            missing.push_back("thermal_dc_solve_result");
        } else {
            const auto& td = *inputs.thermal_dc;
            if (!td.loads_supplied) missing.push_back("operating_dc_loads");
            if (!td.ambient_supplied) missing.push_back("ambient_and_cooling_boundary");
            if (!td.measured_temp_rise_c.has_value() || !td.max_temp_rise_c.has_value()) {
                missing.push_back("thermal_dc_solve_result");
            }
            if (!td.measured_ir_drop_mv.has_value() || !td.max_ir_drop_mv.has_value()) {
                missing.push_back("dc_ir_drop_solve_result");
            }
        }
        std::sort(missing.begin(), missing.end());
        missing.erase(std::unique(missing.begin(), missing.end()), missing.end());

        if (!missing.empty()) {
            ob.status = ObligationStatus::Unassessed;
            ob.unavailable_reason = "thermal_dc_signoff_not_run";
            ob.missing_assumptions = std::move(missing);
            ob.geometry_state = WitnessGeometryState::Unavailable;
            ob.highlight_allowed = false;
            ob.message = "Thermal and DC sign-off is unassessed; clean DRC never implies thermal or IR-drop pass.";
        } else {
            const auto& td = *inputs.thermal_dc;
            ob.measured_value = *td.measured_temp_rise_c;
            ob.limit_value = *td.max_temp_rise_c;
            const bool temp_ok = *td.measured_temp_rise_c <= *td.max_temp_rise_c + 1e-9;
            const bool ir_ok = *td.measured_ir_drop_mv <= *td.max_ir_drop_mv + 1e-9;
            if (temp_ok && ir_ok) {
                ob.status = ObligationStatus::Verified;
                ob.message = "Thermal temperature rise and DC IR drop meet sign-off limits.";
            } else {
                ob.status = ObligationStatus::Violated;
                ob.message = !temp_ok ? "Thermal temperature rise exceeds sign-off limit."
                                      : "DC IR drop exceeds sign-off limit.";
            }
            // Link to first copper object on board if present for board-wide thermal sign-off.
            for (const auto& obj : geom.objects) {
                if (obj.object_type == "pad" || obj.object_type == "track") {
                    ob.object_id = obj.object_id;
                    ob.layer = obj.layer;
                    ob.layer_span = obj.layer_span;
                    ob.layers = obj.layers;
                    ob.location_um = obj.pos_um;
                    ob.obligation_id = ob.rule_id + "|" + ob.object_id;
                    break;
                }
            }
            link_obligation_to_geometry(ob, geom);
        }
        out.push_back(std::move(ob));
    }

    std::sort(out.begin(), out.end(), [](const ElectricalIntentObligation& a, const ElectricalIntentObligation& b) {
        return std::tie(a.domain, a.obligation_id) < std::tie(b.domain, b.obligation_id);
    });
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Complete witness bundle construction, canonical ordering & tie retention
// ---------------------------------------------------------------------------

FindingWitnessBundle build_finding_witness_bundle(const KiCadPcb& pcb,
                                                  const BoardAuditReport& board_audit,
                                                  const FabDrillAuditReport* fab_drills,
                                                  const DecouplingAuditReport* decoupling,
                                                  const FindingWitnessOptions& opt) {
    FindingWitnessBundle bundle;
    bundle.schema_version = kFindingWitnessSchemaVersion;
    bundle.clean_drc_implies_electrical_signoff = false;
    bundle.geometry = build_board_geometry_snapshot(pcb,
                                                    board_audit.assembly_variant.has_value(),
                                                    !board_audit.insulation.empty());
    bundle.board_geometry_digest = bundle.geometry.geometry_digest;

    const auto board_copper = pcb.copper_layer_names();

    auto push_witness = [&](FindingWitness w) {
        if (w.witness_id.empty()) {
            w.witness_id = w.rule_id + "|" + w.object_id;
        }
        link_witness_to_geometry(w, bundle.geometry);
        bundle.witnesses.push_back(std::move(w));
    };

    auto assembly_witness = [&](const auto& issue, const char* code) {
        FindingWitness w;
        w.category = "assembly";
        w.rule_id = code;
        w.reference = issue.reference;
        w.object_id = issue.object_id;
        w.message = issue.message;
        w.witness_id = w.rule_id + "|" + w.object_id + "|" + std::to_string(issue.row) + "|" + w.message;
        if (const auto* obj = bundle.geometry.find_object(w.object_id)) {
            w.layer = w.layer_span = obj->layer;
            w.layers = obj->layers;
            w.location_um = obj->pos_um;
        } else {
            w.unavailable_reason = "no_unique_footprint";
        }
        return w;
    };
    if (board_audit.assembly_variant) {
        for (const auto& issue : board_audit.assembly_variant->findings)
            push_witness(assembly_witness(issue, assembly_issue_code_name(issue.issue)));
    }
    if (board_audit.pick_and_place) {
        for (const auto& issue : board_audit.pick_and_place->findings) {
            auto w = assembly_witness(issue, position_issue_code_name(issue.issue));
            w.measured_value = issue.error;
            w.limit_value = issue.limit;
            w.units = issue.units;
            push_witness(std::move(w));
        }
    }

    // 1. Inside-corner fabrication findings (Item 158)
    for (const auto& f : board_audit.inside_corners.findings) {
        FindingWitness w;
        w.rule_id = "fab-rules.min-inside-radius";
        w.category = "fabrication";
        w.severity = WitnessSeverity::Advisory;
        w.layer = f.layer.empty() ? "Edge.Cuts" : f.layer;
        w.layer_span = w.layer;
        w.layers = {w.layer};
        w.location_um = f.position_um;
        w.measured_value = f.radius_um / 1000.0;
        w.limit_value = board_audit.inside_corners.min_radius_um / 1000.0;
        w.units = "mm";
        w.exceedance_q6 = quantize_q6(*w.limit_value - *w.measured_value);
        w.reference = f.reference;
        w.object_id = f.object_id.empty()
                          ? make_outline_corner_object_id(f.source_kind, w.layer, f.position_um,
                                                          f.radius_um, f.reference)
                          : f.object_id;
        w.message = "Inside corner radius is below the minimum fabrication limit.";
        push_witness(std::move(w));
    }
    if (board_audit.inside_corners.contours == 0 && board_audit.inside_corners.checked == 0) {
        FindingWitness w;
        w.rule_id = "fab-rules.min-inside-radius";
        w.category = "fabrication";
        w.severity = WitnessSeverity::Info;
        w.layer = "Edge.Cuts";
        w.layer_span = "Edge.Cuts";
        w.layers = {"Edge.Cuts"};
        w.object_id = make_board_scope_object_id("missing_outline");
        w.measured_value = std::nullopt;
        w.limit_value = board_audit.inside_corners.min_radius_um / 1000.0;
        w.units = "mm";
        w.unavailable_reason = "missing_board_outline";
        w.message = "Inside corner radius check did not run because the board has no closed Edge.Cuts outline.";
        push_witness(std::move(w));
    }

    // 2. Drill diameter and drill aspect-ratio fabrication findings (Item 158)
    if (fab_drills) {
        for (const auto& v : fab_drills->violations) {
            FindingWitness w;
            w.rule_id = v.rule_id;
            w.category = "fabrication";
            w.severity = parse_severity(v.severity);
            std::vector<std::string> dlayers = board_copper.empty()
                                                   ? std::vector<std::string>{"F.Cu", "B.Cu"}
                                                   : board_copper;
            if (v.entity_kind == DrillEntityKind::Via) {
                for (const auto& via : pcb.vias) {
                    if (quantize_um_to_nm(via.position_um.x) == quantize_um_to_nm(v.position_um.x) &&
                        quantize_um_to_nm(via.position_um.y) == quantize_um_to_nm(v.position_um.y) &&
                        quantize_um_to_nm(via.drill_um) == quantize_um_to_nm(v.drill_um)) {
                        dlayers = via_layers_for_id(via, board_copper);
                        w.object_id = make_via_object_id(canonical_layer_span(dlayers, board_copper),
                                                         via.net_name, via.position_um, via.drill_um, via.size_um);
                        break;
                    }
                }
            }
            w.layers = normalize_layer_list(dlayers, board_copper);
            w.layer = w.layers.empty() ? "F.Cu" : w.layers.front();
            w.layer_span = canonical_layer_span(w.layers, board_copper);
            if (w.object_id.empty()) {
                if (v.entity_kind == DrillEntityKind::Via) {
                    w.object_id = make_via_object_id(w.layer_span, v.net_name, v.position_um, v.drill_um, 0.0);
                } else {
                    w.object_id = make_pad_object_id(w.layer_span, v.footprint_ref, v.pad_number,
                                                     v.position_um, v.drill_um, v.drill_secondary_um);
                }
            }
            w.location_um = v.position_um;
            w.measured_value = v.drill_um / 1000.0;
            w.limit_value = v.limit_um / 1000.0;
            w.units = "mm";
            w.exceedance_q6 = (v.limit_kind == DrillLimitKind::BelowMinDrill)
                                  ? quantize_q6(*w.limit_value - *w.measured_value)
                                  : quantize_q6(*w.measured_value - *w.limit_value);
            w.net_name = v.net_name;
            w.reference = v.footprint_ref.empty() ? "" : (v.footprint_ref + ":" + v.pad_number);
            w.message = v.message;
            push_witness(std::move(w));
        }

        for (const auto& a : fab_drills->aspect_findings) {
            FindingWitness w;
            w.rule_id = "fab-rules.max-drill-aspect";
            w.category = "fabrication";
            w.severity = WitnessSeverity::Advisory;
            w.layer_span = a.layer_span.empty() ? canonical_layer_span(board_copper, board_copper) : a.layer_span;
            if (const BoardGeometryObject* obj = bundle.geometry.find_object(a.object_id)) {
                w.layer = obj->layer;
                w.layer_span = obj->layer_span;
                w.layers = obj->layers;
            } else {
                const auto dots = w.layer_span.find("..");
                w.layer = (dots == std::string::npos) ? w.layer_span : w.layer_span.substr(0, dots);
                w.layers = {w.layer};
            }
            w.object_id = a.object_id.empty()
                              ? ((a.kind == DrillEntityKind::Via)
                                     ? make_via_object_id(w.layer_span, a.net_name, a.position_um, a.diameter_um, 0.0)
                                     : make_pad_object_id(w.layer_span, a.footprint_ref, a.pad_number,
                                                          a.position_um, a.diameter_um, a.drill_secondary_um))
                              : a.object_id;
            w.location_um = a.position_um;
            w.measured_value = a.ratio;
            w.limit_value = fab_drills->options.max_aspect_ratio;
            w.units = "ratio";
            w.exceedance_q6 = quantize_q6(a.ratio - fab_drills->options.max_aspect_ratio);
            w.net_name = a.net_name;
            w.reference = a.footprint_ref.empty() ? "" : (a.footprint_ref + ":" + a.pad_number);
            w.message = "Drill depth-to-diameter aspect ratio exceeds fabrication limit.";
            push_witness(std::move(w));
        }

        // Unavailable drill aspect entries (missing stackup or incomplete partial via span).
        for (const auto& u : fab_drills->aspect_unavailable) {
            FindingWitness w;
            w.rule_id = "fab-rules.max-drill-aspect";
            w.category = "fabrication";
            w.severity = WitnessSeverity::Info;
            w.layer_span = u.layer_span.empty() ? "board" : u.layer_span;
            const auto dots = w.layer_span.find("..");
            w.layer = (dots == std::string::npos) ? w.layer_span : w.layer_span.substr(0, dots);
            w.layers = {w.layer};
            w.object_id = u.object_id.empty() ? make_board_scope_object_id("missing_stackup") : u.object_id;
            w.location_um = u.position_um;
            w.measured_value = std::nullopt;
            w.limit_value = fab_drills->options.max_aspect_ratio;
            w.units = "ratio";
            w.unavailable_reason = u.reason.empty() ? "missing_stackup_thickness" : u.reason;
            w.net_name = u.net_name;
            w.reference = u.footprint_ref.empty() ? "" : (u.footprint_ref + ":" + u.pad_number);
            w.message = "Drill aspect ratio is unavailable because stackup thickness data is missing.";
            push_witness(std::move(w));
        }
    }

    // 3. Hygiene findings (layer-scoped canonical object IDs)
    for (const auto& h : board_audit.hygiene.findings) {
        FindingWitness w;
        w.rule_id = hygiene_kind_name(h.kind);
        w.category = "hygiene";
        w.severity = parse_severity(h.severity);
        w.layer = h.layer.empty() ? "F.Cu" : h.layer;
        w.layer_span = w.layer;
        w.layers = {w.layer};
        w.location_um = h.pos_um;
        w.end_um = h.end_um;
        w.measured_value = h.measured_value;
        w.limit_value = h.threshold_value;
        w.units = (h.kind == HygieneKind::AcuteAcidTrap || h.kind == HygieneKind::AwkwardPadEntry)
                      ? "deg"
                      : ((h.kind == HygieneKind::DanglingVia) ? "count" : "um");
        if (w.measured_value && w.limit_value) {
            const bool lower_bound = (h.kind == HygieneKind::AcuteAcidTrap ||
                                      h.kind == HygieneKind::MountingHoleClearance ||
                                      h.kind == HygieneKind::FiducialClearance ||
                                      h.kind == HygieneKind::SolderMaskHazard ||
                                      h.kind == HygieneKind::SilkscreenHazard);
            w.exceedance_q6 = lower_bound ? quantize_q6(*w.limit_value - *w.measured_value)
                                          : quantize_q6(*w.measured_value - *w.limit_value);
        }
        w.net_name = h.net_name;
        w.reference = h.reference;
        w.message = h.reason;

        // Match exact canonical board object on the same layer whenever possible.
        std::string matched_id;
        if (h.start_um && h.end_um) {
            for (const auto& obj : bundle.geometry.objects) {
                if (obj.object_type != "track" || obj.layer != w.layer || obj.net_name != h.net_name ||
                    !obj.end_um) {
                    continue;
                }
                const bool fwd = norm(obj.pos_um - *h.start_um) <= 2.0 && norm(*obj.end_um - *h.end_um) <= 2.0;
                const bool rev = norm(obj.pos_um - *h.end_um) <= 2.0 && norm(*obj.end_um - *h.start_um) <= 2.0;
                if (fwd || rev) {
                    matched_id = obj.object_id;
                    break;
                }
            }
        }
        if (h.kind == HygieneKind::PourIntrusion && !h.start_um && h.element_index < pcb.vias.size()) {
            const auto& via = pcb.vias[h.element_index];
            if (via.spans_layer(w.layer) && via.net_name == h.net_name && norm(via.position_um - h.pos_um) <= kZeroGap) {
                w.layers = via_layers_for_id(via, board_copper);
                w.layer_span = canonical_layer_span(w.layers, board_copper);
                matched_id = make_via_object_id(w.layer_span, via.net_name, via.position_um, via.drill_um, via.size_um);
            }
        }
        if (matched_id.empty() && h.kind == HygieneKind::DanglingVia) {
            for (const auto& obj : bundle.geometry.objects) {
                if (obj.object_type == "via" && norm(obj.pos_um - h.pos_um) <= 2.0 &&
                    (obj.net_name == h.net_name || h.net_name.empty())) {
                    matched_id = obj.object_id;
                    w.layer = obj.layer;
                    w.layer_span = obj.layer_span;
                    w.layers = obj.layers;
                    break;
                }
            }
        }
        if (matched_id.empty()) {
            // Try matching a track or pad on the exact same layer at pos_um.
            for (const auto& obj : bundle.geometry.objects) {
                if (obj.layer != w.layer && !contains_string(obj.layers, w.layer)) continue;
                if (obj.object_type == "track" && obj.end_um &&
                    (obj.net_name == h.net_name || h.net_name.empty()) &&
                    dist_point_segment(h.pos_um, obj.pos_um, *obj.end_um) <= 2.0) {
                    matched_id = obj.object_id;
                    break;
                }
                if (obj.object_type == "pad" && norm(obj.pos_um - h.pos_um) <= 2.0 &&
                    (h.reference.empty() || obj.reference == h.reference)) {
                    matched_id = obj.object_id;
                    break;
                }
            }
        }
        w.object_id = matched_id.empty()
                          ? make_feature_object_id(w.rule_id, w.layer, h.net_name, h.reference,
                                                   h.start_um.value_or(h.pos_um), h.end_um)
                          : matched_id;
        // One object can enter several zones or layers. Preserve each marker.
        if (h.kind == HygieneKind::PourIntrusion)
            w.witness_id = w.rule_id + "|" + w.object_id + "|" + w.layer + "|" + h.reference;
        push_witness(std::move(w));
    }

    // 4. Signal integrity findings
    for (const auto& d : board_audit.si.impedance_deviations) {
        FindingWitness w;
        w.rule_id = "si.impedance-deviation";
        w.category = "signal_integrity";
        w.severity = WitnessSeverity::Warning;
        w.layer = d.layer;
        w.layer_span = d.layer;
        w.layers = {d.layer};
        w.location_um = d.start_um;
        w.end_um = d.end_um;
        w.measured_value = d.measured_ohm;
        w.limit_value = d.target_ohm;
        w.units = "ohm";
        w.exceedance_q6 = quantize_q6(std::abs(d.deviation_ohm) - d.tolerance_ohm);
        w.net_name = d.net_name;
        w.object_id = make_track_object_id(d.layer, d.net_name, d.start_um, d.end_um, d.width_um);
        w.message = d.reason;
        push_witness(std::move(w));
    }
    for (const auto& s : board_audit.si.reference_splits) {
        FindingWitness w;
        w.rule_id = reference_split_kind_name(s.kind);
        w.category = "signal_integrity";
        w.severity = WitnessSeverity::Warning;
        w.layer = s.signal_layer;
        w.layer_span = s.signal_layer + ".." + s.reference_layer;
        w.layers = normalize_layer_list({s.signal_layer, s.reference_layer}, board_copper);
        w.location_um = s.start_um;
        w.end_um = s.end_um;
        w.measured_value = s.gap_length_um / 1000.0;
        w.units = "mm";
        w.exceedance_q6 = quantize_q6(s.gap_length_um / 1000.0);
        w.net_name = s.net_name;
        std::string matched_id;
        for (const auto& obj : bundle.geometry.objects) {
            if (obj.object_type == "track" && obj.layer == s.signal_layer && obj.net_name == s.net_name &&
                obj.end_um && dist_point_segment(s.start_um, obj.pos_um, *obj.end_um) <= 2.0) {
                matched_id = obj.object_id;
                break;
            }
        }
        w.object_id = matched_id.empty()
                          ? make_feature_object_id("ref_split", s.signal_layer, s.net_name,
                                                   s.reference_layer, s.start_um, s.end_um)
                          : matched_id;
        w.message = s.reason;
        push_witness(std::move(w));
    }
    for (const auto& r : board_audit.si.return_via_findings) {
        FindingWitness w;
        w.rule_id = "si.return-via-proximity";
        w.category = "signal_integrity";
        w.severity = WitnessSeverity::Warning;
        w.layers = normalize_layer_list({r.from_layer, r.to_layer}, board_copper);
        w.layer = w.layers.empty() ? r.from_layer : w.layers.front();
        w.layer_span = canonical_layer_span(w.layers, board_copper);
        w.location_um = r.via_pos_um;
        w.measured_value = r.nearest_return_via_um ? std::optional<double>(*r.nearest_return_via_um / 1000.0)
                                                   : std::nullopt;
        w.limit_value = r.max_allowed_um / 1000.0;
        w.units = "mm";
        if (w.measured_value) {
            w.exceedance_q6 = quantize_q6(*w.measured_value - *w.limit_value);
        } else {
            w.unavailable_reason = "no_return_via_found";
        }
        w.net_name = r.net_name;
        std::string matched_id;
        for (const auto& obj : bundle.geometry.objects) {
            if (obj.object_type == "via" && norm(obj.pos_um - r.via_pos_um) <= 2.0 &&
                obj.net_name == r.net_name) {
                matched_id = obj.object_id;
                break;
            }
        }
        w.object_id = matched_id.empty()
                          ? make_via_object_id(w.layer_span, r.net_name, r.via_pos_um, 0.0, 0.0)
                          : matched_id;
        w.message = r.reason;
        push_witness(std::move(w));
    }
    for (const auto& e : board_audit.signal_boundaries.edge_findings) {
        FindingWitness w;
        w.rule_id = signal_edge_code_name(e.kind);
        w.category = "signal_integrity";
        w.severity = WitnessSeverity::Warning;
        w.layer = e.signal_layer;
        const std::string other_layer = (e.kind == SignalEdgeKind::PlaneEdge) ? e.reference_layer : "Edge.Cuts";
        w.layer_span = e.signal_layer + ".." + other_layer;
        w.layers = normalize_layer_list({e.signal_layer, other_layer}, board_copper);
        w.location_um = e.worst_pos_um;
        w.end_um = e.worst_edge_pos_um;
        w.measured_value = e.min_distance_h;
        w.limit_value = e.limit_h;
        w.units = "H";
        w.exceedance_q6 = quantize_q6(std::max(0.0, e.limit_h - e.min_distance_h));
        w.net_name = e.net_name;
        w.object_id = make_feature_object_id(
            e.kind == SignalEdgeKind::PlaneEdge ? "plane_edge" : "board_edge",
            e.signal_layer, e.net_name, other_layer, e.worst_pos_um, e.worst_edge_pos_um);
        w.message = e.reason;
        push_witness(std::move(w));
    }
    for (const auto& r : board_audit.signal_boundaries.foreign_region_findings) {
        FindingWitness w;
        w.rule_id = foreign_region_code_name();
        w.category = "signal_integrity";
        w.severity = WitnessSeverity::Advisory;
        w.layers = normalize_layer_list(r.layers, board_copper);
        w.layer = w.layers.empty() ? (r.layers.empty() ? "" : r.layers.front()) : w.layers.front();
        w.layer_span = canonical_layer_span(w.layers, board_copper);
        w.location_um = r.sample_pos_um;
        w.end_um = r.sample_end_um;
        w.measured_value = r.length_inside_um / 1000.0;
        w.units = "mm";
        w.exceedance_q6 = quantize_q6(r.length_inside_um / 1000.0);
        w.net_name = r.net_name;
        w.reference = r.region_name;
        w.object_id = make_feature_object_id("foreign_region", w.layer, r.net_name, r.region_name,
                                             r.sample_pos_um, r.sample_end_um);
        w.message = r.reason;
        push_witness(std::move(w));
    }

    // 5. Decoupling findings
    if (decoupling) {
        for (const auto& df : decoupling->findings) {
            FindingWitness w;
            w.rule_id = df.rule_id;
            w.category = "decoupling";
            w.severity = parse_severity(df.severity);
            w.location_um = df.pin_pos_um;
            w.net_name = df.net_name;
            w.reference = df.ic_ref + ":" + df.pin_number;
            w.limit_value = df.threshold_um / 1000.0;
            w.units = "mm";
            if (df.routed_distance_um) {
                w.measured_value = *df.routed_distance_um / 1000.0;
                w.exceedance_q6 = quantize_q6(*w.measured_value - *w.limit_value);
            } else if (df.euclidean_distance_um) {
                w.measured_value = *df.euclidean_distance_um / 1000.0;
                w.exceedance_q6 = quantize_q6(*w.measured_value - *w.limit_value);
            }
            const BoardGeometryObject* pad_obj = nullptr;
            for (const auto& obj : bundle.geometry.objects) {
                if (obj.object_type == "pad" && obj.reference == w.reference &&
                    norm(obj.pos_um - df.pin_pos_um) <= 2.0) {
                    pad_obj = &obj;
                    break;
                }
            }
            if (pad_obj) {
                w.object_id = pad_obj->object_id;
                w.layer = pad_obj->layer;
                w.layer_span = pad_obj->layer_span;
                w.layers = pad_obj->layers;
            } else {
                w.layer = "F.Cu";
                w.layer_span = "F.Cu";
                w.layers = {"F.Cu"};
                w.object_id = make_pad_object_id("F.Cu", df.ic_ref, df.pin_number, df.pin_pos_um);
            }
            w.message = df.message;
            push_witness(std::move(w));
        }
    }

    // 5b. Input capacitors of step-down converters (Item 380)
    for (const auto& loop : board_audit.commutation_loops.loops) {
        const InputCapacitorCheck& ic = loop.input_capacitor;
        if (ic.state != InputCapacitorState::Warning) continue;
        FindingWitness w;
        w.rule_id = ic.code;
        w.category = "converter";
        w.severity = WitnessSeverity::Warning;
        w.location_um = ic.input_pad_pos_um;
        w.net_name = loop.supply_net;
        w.reference = ic.converter_ref + ":" + ic.input_pad;
        w.limit_value = ic.limit_mm;
        w.units = "mm";
        if (ic.capacitor && ic.capacitor->path_mm) {
            w.measured_value = *ic.capacitor->path_mm;
            w.exceedance_q6 = quantize_q6(*w.measured_value - *w.limit_value);
        } else {
            w.unavailable_reason = ic.capacitor ? "no_copper_path" : "no_input_capacitor";
        }
        w.layer = w.layer_span = ic.input_pad_layer;
        w.layers = {ic.input_pad_layer};
        w.object_id = make_pad_object_id(w.layer_span, ic.converter_ref, ic.input_pad, ic.input_pad_pos_um);
        for (const auto& obj : bundle.geometry.objects) {
            if (obj.object_type == "pad" && obj.reference == w.reference &&
                norm(obj.pos_um - ic.input_pad_pos_um) <= 2.0) {
                w.object_id = obj.object_id;
                w.layer = obj.layer;
                w.layer_span = obj.layer_span;
                w.layers = obj.layers;
                break;
            }
        }
        // Two stages can share one input pad.
        w.witness_id = w.rule_id + "|" + w.object_id + "|" + loop.name;
        w.message = ic.message;
        push_witness(std::move(w));
    }

    // 5c. Insulation failures with air or surface witness paths (Items 246 and 247)
    for (const auto& pair : board_audit.insulation.pairs) {
        for (const auto& check : pair.checks) {
            if (check.result != InsulationResult::Fail || !check.finding) continue;
            FindingWitness w;
            w.rule_id = insulation_finding_kind_name(*check.finding);
            w.category = "insulation";
            w.severity = WitnessSeverity::Error;
            w.measured_value = check.measured_mm;
            w.limit_value = check.required_mm;
            w.units = "mm";
            if (w.measured_value && w.limit_value) {
                w.exceedance_q6 = quantize_q6(*w.limit_value - *w.measured_value);
            }
            w.reference = pair.a + " / " + pair.b;
            for (const auto& r : check.reasons) w.message += (w.message.empty() ? "" : " ") + r;
            for (const auto& pt : check.witness_path) {
                w.path_um.push_back(pt.pos_um);
                w.path_layers.push_back(pt.layer);
                if (!pt.layer.empty() && !contains_string(w.layers, pt.layer)) {
                    w.layers.push_back(pt.layer);
                }
            }
            w.layers = normalize_layer_list(w.layers, board_copper);
            if (w.layers.empty()) w.layers = {"F.Cu"};
            w.layer = !w.path_layers.empty() ? w.path_layers.front() : w.layers.front();
            w.layer_span = canonical_layer_span(w.layers, board_copper);
            if (!w.path_um.empty()) {
                w.location_um = w.path_um.front();
                if (w.path_um.size() >= 2) w.end_um = w.path_um.back();
            }

            // Link witness to the nearest copper geometry object (pad, track, via or filled zone)
            // at the path start (or end).
            const BoardGeometryObject* linked = nullptr;
            double best_d = std::numeric_limits<double>::infinity();
            const std::string end_layer = !w.path_layers.empty() ? w.path_layers.back() : w.layer;
            const std::pair<Vec2, std::string> anchors[2] = {
                {w.location_um, w.layer},
                {w.end_um.value_or(w.location_um), end_layer},
            };
            auto zone_anchor_dist = [&](const BoardGeometryObject& obj, Vec2 anchor) {
                double d = norm(anchor - obj.pos_um);
                for (const auto& zone : pcb.zones) {
                    if (zone.is_keepout || zone.net_name != obj.net_name) continue;
                    const std::string ref = zone.name.empty() ? zone.net_name : zone.name;
                    if (ref != obj.reference) continue;
                    for (const auto& fill : zone.filled_polygons) {
                        if (fill.layer != obj.layer || fill.pts_um.size() < 3) continue;
                        Box b;
                        for (const Vec2 p : fill.pts_um) b.add(p);
                        const Vec2 center{0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
                        if (make_feature_object_id("zone", fill.layer, zone.net_name, ref, center) != obj.object_id) {
                            continue;
                        }
                        if (point_in_polygon(anchor, fill.pts_um)) return 0.0;
                        d = std::min(d, dist_point_polyline_closed(anchor, fill.pts_um));
                    }
                }
                return d;
            };
            for (const auto& [anchor, alayer] : anchors) {
                for (const auto& obj : bundle.geometry.objects) {
                    if (obj.object_type != "pad" && obj.object_type != "track" && obj.object_type != "via" &&
                        obj.object_type != "zone") {
                        continue;
                    }
                    if (obj.layer != alayer && !contains_string(obj.layers, alayer)) continue;
                    const double d = (obj.object_type == "zone")
                                         ? zone_anchor_dist(obj, anchor)
                                         : (obj.end_um ? dist_point_segment(anchor, obj.pos_um, *obj.end_um)
                                                       : norm(anchor - obj.pos_um));
                    if (d < best_d) {
                        best_d = d;
                        linked = &obj;
                    }
                }
                if (linked) {
                    if (alayer != w.layer) {
                        w.layer = alayer;
                        w.location_um = anchor;
                    }
                    break;
                }
            }
            if (linked) {
                w.object_id = linked->object_id;
            } else {
                w.object_id = make_board_scope_object_id("insulation:" + pair.a + ":" + pair.b);
            }
            w.witness_id = w.rule_id + "|" + pair.a + "|" + pair.b + "|" + w.object_id;
            push_witness(std::move(w));
        }
    }

    // 6. Explicit board probes (including off-board probes)
    for (const auto& q : opt.probes) {
        bundle.witnesses.push_back(probe_board_location(pcb, bundle.geometry, q));
    }

    // Deduplicate witnesses by witness_id (keep canonical deterministic record).
    std::sort(bundle.witnesses.begin(), bundle.witnesses.end(),
              [](const FindingWitness& a, const FindingWitness& b) {
                  return std::tuple{static_cast<int>(a.severity), -a.exceedance_q6,
                                    a.object_id, a.rule_id, a.witness_id} <
                         std::tuple{static_cast<int>(b.severity), -b.exceedance_q6,
                                    b.object_id, b.rule_id, b.witness_id};
              });
    bundle.witnesses.erase(
        std::unique(bundle.witnesses.begin(), bundle.witnesses.end(),
                    [](const FindingWitness& a, const FindingWitness& b) {
                        return a.witness_id == b.witness_id;
                    }),
        bundle.witnesses.end());

    // Group tied findings (same rule_id, severity, and quantized measured value) and retain ALL.
    std::map<std::string, std::vector<std::size_t>> tie_groups;
    for (std::size_t i = 0; i < bundle.witnesses.size(); ++i) {
        auto& w = bundle.witnesses[i];
        std::ostringstream key;
        key.imbue(std::locale::classic());
        key << w.rule_id << "|" << witness_severity_str(w.severity) << "|";
        if (w.measured_value) key << quantize_q6(*w.measured_value);
        else key << "unavail:" << w.unavailable_reason;
        w.tie_group_key = key.str();
        tie_groups[w.tie_group_key].push_back(i);
    }
    for (const auto& [k, indices] : tie_groups) {
        (void)k;
        const int total = static_cast<int>(indices.size());
        for (int rank = 0; rank < total; ++rank) {
            auto& w = bundle.witnesses[indices[static_cast<std::size_t>(rank)]];
            w.tie_rank = rank;
            w.tie_count = total;
        }
    }

    if (!bundle.witnesses.empty()) {
        bundle.witnesses.front().is_primary_witness = true;
        bundle.primary_witness_id = bundle.witnesses.front().witness_id;
    }

    // 7. Electrical-intent contract obligations (item 170 contract extension)
    auto inputs = opt.electrical_intent;
    inputs.add_solver_results(board_audit);
    bundle.obligations = evaluate_electrical_intent_obligations(pcb, bundle.geometry, inputs);
    return bundle;
}

// ---------------------------------------------------------------------------
// Stale / missing geometry re-validation and selection resolution
// ---------------------------------------------------------------------------

void revalidate_witness_bundle_geometry(FindingWitnessBundle& bundle,
                                        const BoardGeometrySnapshot& current_geometry) {
    const bool digest_changed = (bundle.board_geometry_digest != current_geometry.geometry_digest);
    bundle.geometry = current_geometry;

    for (auto& w : bundle.witnesses) {
        if (w.geometry_state == WitnessGeometryState::OffBoard ||
            w.geometry_state == WitnessGeometryState::Unavailable) {
            w.highlight_allowed = false;
            continue;
        }
        const BoardGeometryObject* obj = current_geometry.find_object(w.object_id);
        if (!obj) {
            w.geometry_state = WitnessGeometryState::Missing;
            w.highlight_allowed = false;
            w.unavailable_reason = "missing_target_geometry";
            continue;
        }
        const bool layer_ok = w.layer.empty() || obj->layer == w.layer || contains_string(obj->layers, w.layer);
        const bool fp_ok = !w.expected_geometry_fingerprint.empty() &&
                           obj->geometry_fingerprint == w.expected_geometry_fingerprint;
        if (digest_changed || !layer_ok || !fp_ok) {
            w.geometry_state = WitnessGeometryState::Stale;
            w.highlight_allowed = false;
            w.unavailable_reason = "stale_geometry_mismatch";
            continue;
        }
        w.geometry_state = WitnessGeometryState::Linked;
        w.highlight_allowed = true;
    }

    for (auto& ob : bundle.obligations) {
        if (ob.status == ObligationStatus::Unassessed ||
            ob.geometry_state == WitnessGeometryState::OffBoard ||
            ob.geometry_state == WitnessGeometryState::Unavailable) {
            ob.highlight_allowed = false;
            continue;
        }
        const BoardGeometryObject* obj = current_geometry.find_object(ob.object_id);
        if (!obj) {
            ob.geometry_state = WitnessGeometryState::Missing;
            ob.highlight_allowed = false;
            ob.unavailable_reason = "missing_target_geometry";
            continue;
        }
        const bool layer_ok = ob.layer.empty() || obj->layer == ob.layer || contains_string(obj->layers, ob.layer);
        const bool fp_ok = !ob.expected_geometry_fingerprint.empty() &&
                           obj->geometry_fingerprint == ob.expected_geometry_fingerprint;
        if (digest_changed || !layer_ok || !fp_ok) {
            ob.geometry_state = WitnessGeometryState::Stale;
            ob.highlight_allowed = false;
            ob.unavailable_reason = "stale_geometry_mismatch";
            continue;
        }
        ob.geometry_state = WitnessGeometryState::Linked;
        ob.highlight_allowed = true;
    }
}

WitnessSelectionResult resolve_witness_selection(const FindingWitnessBundle& bundle,
                                                 std::string_view target_id,
                                                 const WitnessUiState& ui_state) {
    WitnessSelectionResult sel;
    sel.witness_id = std::string(target_id);

    if (const FindingWitness* w = bundle.find_witness(target_id)) {
        sel.found = true;
        sel.is_obligation = false;
        sel.rule_id = w->rule_id;
        sel.layer_span = w->layer_span;
        sel.location_um = w->location_um;
        sel.geometry_state = w->geometry_state;
        sel.visually_hidden = contains_string(ui_state.dismissed_witness_ids, w->witness_id) ||
                              contains_string(ui_state.hidden_categories, w->category);

        const BoardGeometryObject* obj = bundle.geometry.find_object(w->object_id);
        const bool fp_ok = obj && !w->expected_geometry_fingerprint.empty() &&
                           obj->geometry_fingerprint == w->expected_geometry_fingerprint;
        const bool layer_ok = obj && (w->layer.empty() || obj->layer == w->layer ||
                                      contains_string(obj->layers, w->layer));
        const bool digest_ok = !bundle.board_geometry_digest.empty() &&
                               bundle.board_geometry_digest == bundle.geometry.geometry_digest;

        if (!w->highlight_allowed || w->geometry_state != WitnessGeometryState::Linked ||
            !obj || !fp_ok || !layer_ok || !digest_ok) {
            sel.highlight_allowed = false;
            sel.object_id.clear();
            sel.layer.clear();
            sel.highlighted_layers.clear();
            sel.refusal_reason = !w->unavailable_reason.empty()
                                     ? w->unavailable_reason
                                     : (!obj ? "missing_target_geometry" : "stale_geometry_mismatch");
            return sel;
        }

        sel.highlight_allowed = true;
        sel.object_id = obj->object_id;
        sel.layer = w->layer.empty() ? obj->layer : w->layer;
        sel.highlighted_layers = w->layers.empty() ? obj->layers : w->layers;
        return sel;
    }

    if (const ElectricalIntentObligation* ob = bundle.find_obligation(target_id)) {
        sel.found = true;
        sel.is_obligation = true;
        sel.rule_id = ob->rule_id;
        sel.layer_span = ob->layer_span;
        sel.location_um = ob->location_um;
        sel.geometry_state = ob->geometry_state;
        sel.visually_hidden = contains_string(ui_state.dismissed_witness_ids, ob->obligation_id) ||
                              contains_string(ui_state.hidden_categories, "electrical_intent");

        const BoardGeometryObject* obj = bundle.geometry.find_object(ob->object_id);
        const bool fp_ok = obj && !ob->expected_geometry_fingerprint.empty() &&
                           obj->geometry_fingerprint == ob->expected_geometry_fingerprint;
        const bool layer_ok = obj && (ob->layer.empty() || obj->layer == ob->layer ||
                                      contains_string(obj->layers, ob->layer));
        const bool digest_ok = !bundle.board_geometry_digest.empty() &&
                               bundle.board_geometry_digest == bundle.geometry.geometry_digest;

        if (!ob->highlight_allowed || ob->geometry_state != WitnessGeometryState::Linked ||
            !obj || !fp_ok || !layer_ok || !digest_ok) {
            sel.highlight_allowed = false;
            sel.object_id.clear();
            sel.layer.clear();
            sel.highlighted_layers.clear();
            sel.refusal_reason = !ob->unavailable_reason.empty()
                                     ? ob->unavailable_reason
                                     : (!obj ? "missing_target_geometry" : "stale_geometry_mismatch");
            return sel;
        }

        sel.highlight_allowed = true;
        sel.object_id = obj->object_id;
        sel.layer = ob->layer.empty() ? obj->layer : ob->layer;
        sel.highlighted_layers = ob->layers.empty() ? obj->layers : ob->layers;
        return sel;
    }

    sel.found = false;
    sel.highlight_allowed = false;
    sel.geometry_state = WitnessGeometryState::Missing;
    sel.refusal_reason = "unknown_witness_id";
    return sel;
}

EligibilityWithUiState evaluate_eligibility_with_ui_state(const BoardVerdictReport& verdict,
                                                          const FindingWitnessBundle& bundle,
                                                          const WitnessUiState& ui_state) {
    EligibilityWithUiState out;
    out.verdict = verdict.verdict;
    out.verdict_name = verdict.verdict_name.empty()
                           ? std::string(board_verdict_name(verdict.verdict))
                           : verdict.verdict_name;
    out.exit_code = verdict.exit_code;
    out.eligible = (verdict.verdict == BoardVerdict::CompleteClean ||
                    verdict.verdict == BoardVerdict::CompleteEscalated) &&
                   verdict.exit_code == 0;
    out.total_findings = static_cast<int>(bundle.witnesses.size());
    out.active_findings = out.total_findings;  // Dismissal is visual only and never suppresses findings.
    out.ui_state_mutated_eligibility = false;

    for (const auto& w : bundle.witnesses) {
        if (contains_string(ui_state.dismissed_witness_ids, w.witness_id) ||
            contains_string(ui_state.hidden_categories, w.category)) {
            ++out.visually_hidden_findings;
        }
    }
    for (const auto& ob : bundle.obligations) {
        if (ob.status == ObligationStatus::Verified) ++out.verified_obligations;
        else if (ob.status == ObligationStatus::Violated) ++out.violated_obligations;
        else ++out.unassessed_obligations;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Deterministic schema_version = 1 JSON serializer
// ---------------------------------------------------------------------------

std::string format_finding_witness_bundle_json(const FindingWitnessBundle& bundle) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    int verified_cnt = 0;
    int violated_cnt = 0;
    int unassessed_cnt = 0;
    for (const auto& ob : bundle.obligations) {
        if (ob.status == ObligationStatus::Verified) ++verified_cnt;
        else if (ob.status == ObligationStatus::Violated) ++violated_cnt;
        else ++unassessed_cnt;
    }

    o << "{\n";
    o << "    \"board_geometry_digest\": " << json_escape(bundle.board_geometry_digest) << ",\n";
    o << "    \"clean_drc_implies_electrical_signoff\": "
      << (bundle.clean_drc_implies_electrical_signoff ? "true" : "false") << ",\n";
    o << "    \"electrical_intent_obligations\": [";
    for (std::size_t i = 0; i < bundle.obligations.size(); ++i) {
        if (i) o << ",";
        o << "\n      ";
        write_obligation_json(o, bundle.obligations[i]);
    }
    if (!bundle.obligations.empty()) o << "\n    ";
    o << "],\n";
    o << "    \"geometry_object_count\": " << bundle.geometry.objects.size() << ",\n";
    o << "    \"has_closed_outline\": " << (bundle.geometry.has_closed_outline ? "true" : "false") << ",\n";
    o << "    \"obligation_summary\": {"
      << "\"unassessed\":" << unassessed_cnt << ","
      << "\"verified\":" << verified_cnt << ","
      << "\"violated\":" << violated_cnt
      << "},\n";
    for (const auto& note : bundle.geometry.notes) o << "    \"outline_note\": " << json_escape(note) << ",\n";
    o << "    \"primary_witness_id\": "
      << (bundle.primary_witness_id.empty() ? "null" : json_escape(bundle.primary_witness_id)) << ",\n";
    o << "    \"schema_version\": " << bundle.schema_version << ",\n";
    o << "    \"ui_dismissal_policy\": \"visual_only_eligibility_unchanged\",\n";
    o << "    \"witnesses\": [";
    for (std::size_t i = 0; i < bundle.witnesses.size(); ++i) {
        if (i) o << ",";
        o << "\n      ";
        write_witness_json(o, bundle.witnesses[i]);
    }
    if (!bundle.witnesses.empty()) o << "\n    ";
    o << "]\n";
    o << "  }";
    return o.str();
}

// ---------------------------------------------------------------------------
// Self-contained zero-script HTML5 + SVG + CSS witness locator section
// ---------------------------------------------------------------------------

std::string render_finding_witness_html_section(const FindingWitnessBundle& bundle,
                                                const BoardVerdictReport* verdict) {
    std::ostringstream o;
    o.imbue(std::locale::classic());

    // Build stable index maps for geometry objects and layers so CSS rules use safe integers.
    std::map<std::string, std::size_t> obj_index_by_id;
    for (std::size_t i = 0; i < bundle.geometry.objects.size(); ++i) {
        obj_index_by_id.emplace(bundle.geometry.objects[i].object_id, i);
    }
    std::map<std::string, std::size_t> layer_index_by_name;
    for (std::size_t i = 0; i < bundle.geometry.layers.size(); ++i) {
        layer_index_by_name.emplace(bundle.geometry.layers[i], i);
    }

    struct SelectableRow {
        std::size_t sel_idx = 0;
        bool is_obligation = false;
        std::string id;
        std::string object_id;
        std::string rule_id;
        std::string status_label;
        std::string layer;
        std::string layer_span;
        std::vector<std::string> layers;
        Vec2 location_um;
        std::vector<Vec2> path_um;
        std::vector<std::string> path_layers;
        std::optional<double> measured_value;
        std::optional<double> limit_value;
        std::string units;
        std::string unavailable_reason;
        std::vector<std::string> missing_assumptions;
        WitnessGeometryState geom_state = WitnessGeometryState::Unavailable;
        bool highlight_allowed = false;
        bool is_primary = false;
        int tie_rank = 0;
        int tie_count = 1;
        std::string message;
    };

    std::vector<SelectableRow> rows;
    rows.reserve(bundle.witnesses.size() + bundle.obligations.size());
    for (const auto& w : bundle.witnesses) {
        SelectableRow r;
        r.sel_idx = rows.size();
        r.is_obligation = false;
        r.id = w.witness_id;
        r.object_id = w.object_id;
        r.rule_id = w.rule_id;
        r.status_label = witness_severity_str(w.severity);
        r.layer = w.layer;
        r.layer_span = w.layer_span;
        r.layers = w.layers;
        r.location_um = w.location_um;
        r.path_um = w.path_um;
        r.path_layers = w.path_layers;
        r.measured_value = w.measured_value;
        r.limit_value = w.limit_value;
        r.units = w.units;
        r.unavailable_reason = w.unavailable_reason;
        r.geom_state = w.geometry_state;
        r.highlight_allowed = w.highlight_allowed;
        r.is_primary = w.is_primary_witness;
        r.tie_rank = w.tie_rank;
        r.tie_count = w.tie_count;
        r.message = w.message;
        rows.push_back(std::move(r));
    }
    for (const auto& ob : bundle.obligations) {
        SelectableRow r;
        r.sel_idx = rows.size();
        r.is_obligation = true;
        r.id = ob.obligation_id;
        r.object_id = ob.object_id;
        r.rule_id = ob.rule_id;
        r.status_label = obligation_status_str(ob.status);
        r.layer = ob.layer;
        r.layer_span = ob.layer_span;
        r.layers = ob.layers;
        r.location_um = ob.location_um;
        r.measured_value = ob.measured_value;
        r.limit_value = ob.limit_value;
        r.units = ob.units;
        r.unavailable_reason = ob.unavailable_reason;
        r.missing_assumptions = ob.missing_assumptions;
        r.geom_state = ob.geometry_state;
        r.highlight_allowed = ob.highlight_allowed;
        r.is_primary = false;
        r.message = ob.message;
        rows.push_back(std::move(r));
    }

    // Choose initial checked radio: primary witness if present, else first row.
    std::size_t default_checked = 0;
    for (const auto& r : rows) {
        if (r.is_primary) {
            default_checked = r.sel_idx;
            break;
        }
    }

    // Inline pure CSS rules for row selection, layer dimming/emphasis, object highlight,
    // and visual-only row hide toggles (zero script tags).
    o << "<style>\n"
      << ".hr-w-scope{margin-bottom:18px;}\n"
      << ".hr-w-sel-input,.hr-w-hide-input{position:absolute;opacity:0;pointer-events:none;}\n"
      << ".hr-w-grid{display:grid;grid-template-columns:minmax(280px,420px) 1fr;gap:14px;align-items:start;}\n"
      << "@media (max-width:900px){.hr-w-grid{grid-template-columns:1fr;}}\n"
      << ".hr-w-svg{width:100%;height:auto;max-height:360px;background:#0b1220;border-radius:6px;border:1px solid var(--border);}\n"
      << ".hr-layer{opacity:0.30;transition:opacity 120ms ease;}\n"
      << ".hr-layer-outline{opacity:0.85;}\n"
      << ".hr-geom{stroke-opacity:0.85;fill-opacity:0.65;}\n"
      << ".hr-w-marker{display:none;}\n"
      << ".hr-w-detail{display:none;padding:10px 12px;border:1px solid var(--border);border-radius:6px;margin-top:8px;font-size:0.84rem;background:var(--head);}\n"
      << ".hr-w-btn{display:inline-block;padding:2px 8px;border:1px solid var(--border);border-radius:4px;cursor:pointer;font-size:0.78rem;user-select:none;}\n"
      << ".hr-w-btn:hover{border-color:var(--accent);color:var(--accent);}\n"
      << ".hr-w-note{font-size:0.82rem;color:var(--muted);margin:6px 0 10px 0;}\n";

    for (const auto& r : rows) {
        const std::size_t idx = r.sel_idx;
        // Show detail card and highlight table row when radio idx is checked.
        o << "#hr-w-sel-" << idx << ":checked ~ .hr-w-grid .hr-w-detail[data-sel-idx=\"" << idx << "\"]{display:block;}\n";
        o << "#hr-w-sel-" << idx << ":checked ~ .hr-w-tables tr[data-sel-idx=\"" << idx << "\"]{outline:2px solid var(--accent);background:var(--head);}\n";
        // Only emit SVG layer/object highlight rules when geometry is verified Linked!
        if (r.highlight_allowed && r.geom_state == WitnessGeometryState::Linked) {
            const auto oit = obj_index_by_id.find(r.object_id);
            if (oit != obj_index_by_id.end()) {
                o << "#hr-w-sel-" << idx << ":checked ~ .hr-w-grid .hr-geom[data-geom-idx=\""
                  << oit->second << "\"]{stroke:#facc15;stroke-width:4;fill:#facc15;fill-opacity:0.95;opacity:1;}\n";
                o << "#hr-w-sel-" << idx << ":checked ~ .hr-w-grid .hr-w-marker[data-sel-idx=\""
                  << idx << "\"]{display:inline;}\n";
                auto emit_layer_rule = [&](const std::string& lname) {
                    const auto lit = layer_index_by_name.find(lname);
                    if (lit != layer_index_by_name.end()) {
                        o << "#hr-w-sel-" << idx << ":checked ~ .hr-w-grid .hr-layer[data-layer-idx=\""
                          << lit->second << "\"]{opacity:1;}\n";
                    }
                };
                if (!r.layers.empty()) {
                    for (const auto& ln : r.layers) emit_layer_rule(ln);
                } else if (!r.layer.empty()) {
                    emit_layer_rule(r.layer);
                }
            }
        }
        // Purely visual hide/dismiss rule (never touches verdict or eligibility).
        o << "#hr-w-hide-" << idx << ":checked ~ .hr-w-tables tr[data-sel-idx=\"" << idx
          << "\"]{opacity:0.35;text-decoration:line-through;}\n";
    }
    o << "</style>\n";

    o << "<h2>Board Finding Locations &amp; Electrical-Intent Obligations</h2>\n"
      << "<div class=\"panel hr-w-scope\" data-geometry-digest=\"" << html_escape(bundle.board_geometry_digest)
      << "\" data-clean-drc-implies-electrical-signoff=\"false\" data-ui-dismissal-policy=\"visual_only_eligibility_unchanged\">\n";

    if (verdict) {
        const std::string vname = verdict->verdict_name.empty()
                                      ? std::string(board_verdict_name(verdict->verdict))
                                      : verdict->verdict_name;
        o << "<div class=\"hr-w-note\" data-eligibility-verdict=\"" << html_escape(vname)
          << "\" data-eligibility-exit-code=\"" << verdict->exit_code << "\">"
          << "Board geometry digest: <code>" << html_escape(bundle.board_geometry_digest)
          << "</code> &middot; Eligibility verdict: <code>" << html_escape(vname)
          << "</code> (exit <code>" << verdict->exit_code << "</code>). "
          << "Visual hide controls change display only. Board verdict and eligibility remain unchanged. "
          << "Clean DRC does not imply thermal or inductance sign-off."
          << "</div>\n";
    }

    // Hidden radio and checkbox inputs drive pure CSS state.
    for (const auto& r : rows) {
        o << "<input type=\"radio\" class=\"hr-w-sel-input\" name=\"hr-witness-select\" id=\"hr-w-sel-"
          << r.sel_idx << "\"" << (r.sel_idx == default_checked ? " checked" : "") << ">\n";
        o << "<input type=\"checkbox\" class=\"hr-w-hide-input\" id=\"hr-w-hide-" << r.sel_idx << "\">\n";
    }

    // Compute SVG viewBox from geometry bounds (in mm).
    double min_x = 0.0, min_y = 0.0, max_x = 20.0, max_y = 20.0;
    if (!bundle.geometry.bounds_um.empty()) {
        min_x = bundle.geometry.bounds_um.x0 / 1000.0;
        min_y = bundle.geometry.bounds_um.y0 / 1000.0;
        max_x = bundle.geometry.bounds_um.x1 / 1000.0;
        max_y = bundle.geometry.bounds_um.y1 / 1000.0;
    }
    const double span_x = std::max(1.0, max_x - min_x);
    const double span_y = std::max(1.0, max_y - min_y);
    const double pad = std::max(1.0, 0.1 * std::max(span_x, span_y));
    const double vb_x = min_x - pad;
    const double vb_y = min_y - pad;
    const double vb_w = span_x + 2.0 * pad;
    const double vb_h = span_y + 2.0 * pad;
    const double marker_r = std::max(0.35, 0.025 * std::max(span_x, span_y));

    for (const auto& note : bundle.geometry.notes) o << "<p class=\"hr-w-note\">" << html_escape(note) << "</p>\n";
    o << "<div class=\"hr-w-grid\">\n<div class=\"hr-w-viewer\">\n";
    o << "<svg class=\"hr-w-svg\" viewBox=\"" << html_num(vb_x, 3) << " " << html_num(vb_y, 3)
      << " " << html_num(vb_w, 3) << " " << html_num(vb_h, 3)
      << "\" data-geometry-digest=\"" << html_escape(bundle.board_geometry_digest) << "\">\n";

    // Outline layer
    const auto outline_lit = layer_index_by_name.find("Edge.Cuts");
    const std::size_t outline_lidx = (outline_lit != layer_index_by_name.end()) ? outline_lit->second : 0;
    o << "<g class=\"hr-layer hr-layer-outline\" data-layer=\"Edge.Cuts\" data-layer-idx=\"" << outline_lidx << "\">\n";
    for (const auto& c : bundle.geometry.outlines) {
        if (c.polygon_um.size() < 3) continue;
        o << "<polygon points=\"";
        for (std::size_t i = 0; i < c.polygon_um.size(); ++i) {
            if (i) o << " ";
            o << html_num(c.polygon_um[i].x / 1000.0, 4) << "," << html_num(c.polygon_um[i].y / 1000.0, 4);
        }
        o << "\" fill=\"" << (c.is_cutout ? "#0b1220" : "#1e293b")
          << "\" stroke=\"#eab308\" stroke-width=\"" << html_num(std::max(0.08, marker_r * 0.25), 3) << "\"/>\n";
    }
    o << "</g>\n";

    // Per-layer geometry objects
    static const char* kPalette[] = {"#ef4444", "#3b82f6", "#22c55e", "#a855f7", "#f97316", "#06b6d4"};
    for (std::size_t li = 0; li < bundle.geometry.layers.size(); ++li) {
        const std::string& lname = bundle.geometry.layers[li];
        const char* color = (lname == "Edge.Cuts") ? "#eab308" : kPalette[li % 6];
        o << "<g class=\"hr-layer\" data-layer=\"" << html_escape(lname) << "\" data-layer-idx=\"" << li << "\">\n";
        for (std::size_t oi = 0; oi < bundle.geometry.objects.size(); ++oi) {
            const auto& obj = bundle.geometry.objects[oi];
            if (obj.layer != lname && !contains_string(obj.layers, lname)) continue;
            if (obj.object_type == "track" && obj.end_um) {
                o << "<line class=\"hr-geom\" data-geom-idx=\"" << oi
                  << "\" data-object-id=\"" << html_escape(obj.object_id)
                  << "\" data-layer=\"" << html_escape(lname)
                  << "\" x1=\"" << html_num(obj.pos_um.x / 1000.0, 4)
                  << "\" y1=\"" << html_num(obj.pos_um.y / 1000.0, 4)
                  << "\" x2=\"" << html_num(obj.end_um->x / 1000.0, 4)
                  << "\" y2=\"" << html_num(obj.end_um->y / 1000.0, 4)
                  << "\" stroke=\"" << color << "\" stroke-width=\""
                  << html_num(std::max(0.15, obj.width_um / 1000.0), 3) << "\" stroke-linecap=\"round\"/>\n";
            } else if (obj.object_type == "zone") {
                const double w_mm = std::max(0.2, obj.width_um / 1000.0);
                const double h_mm = std::max(0.2, obj.height_um / 1000.0);
                o << "<rect class=\"hr-geom\" data-geom-idx=\"" << oi
                  << "\" data-object-id=\"" << html_escape(obj.object_id)
                  << "\" data-layer=\"" << html_escape(lname)
                  << "\" x=\"" << html_num(obj.pos_um.x / 1000.0 - 0.5 * w_mm, 4)
                  << "\" y=\"" << html_num(obj.pos_um.y / 1000.0 - 0.5 * h_mm, 4)
                  << "\" width=\"" << html_num(w_mm, 4)
                  << "\" height=\"" << html_num(h_mm, 4)
                  << "\" fill=\"" << color << "\" stroke=\"" << color << "\" stroke-width=\"0.08\"/>\n";
            } else {
                const double r = std::max(0.2, std::max(obj.diameter_um, obj.width_um) / 2000.0);
                o << "<circle class=\"hr-geom\" data-geom-idx=\"" << oi
                  << "\" data-object-id=\"" << html_escape(obj.object_id)
                  << "\" data-layer=\"" << html_escape(lname)
                  << "\" cx=\"" << html_num(obj.pos_um.x / 1000.0, 4)
                  << "\" cy=\"" << html_num(obj.pos_um.y / 1000.0, 4)
                  << "\" r=\"" << html_num(r, 3)
                  << "\" fill=\"" << color << "\" stroke=\"" << color << "\" stroke-width=\"0.08\"/>\n";
            }
        }
        o << "</g>\n";
    }

    // Highlight markers emitted ONLY for verified Linked witnesses/obligations!
    o << "<g class=\"hr-w-markers\">\n";
    for (const auto& r : rows) {
        if (!r.highlight_allowed || r.geom_state != WitnessGeometryState::Linked) continue;
        if (obj_index_by_id.find(r.object_id) == obj_index_by_id.end()) continue;
        o << "<g class=\"hr-w-marker\" data-sel-idx=\"" << r.sel_idx
          << "\" data-witness-id=\"" << html_escape(r.id)
          << "\" data-object-id=\"" << html_escape(r.object_id)
          << "\" data-layer=\"" << html_escape(r.layer) << "\">";
        if (r.path_um.size() >= 2) {
            const bool is_clearance = (r.rule_id == "insulation.clearance-low");
            o << "<polyline class=\"hr-w-path\" data-rule-id=\"" << html_escape(r.rule_id) << "\" points=\"";
            for (std::size_t pi = 0; pi < r.path_um.size(); ++pi) {
                if (pi) o << " ";
                o << html_num(r.path_um[pi].x / 1000.0, 4) << "," << html_num(r.path_um[pi].y / 1000.0, 4);
            }
            o << "\" fill=\"none\" stroke=\"" << (is_clearance ? "#facc15" : "#f97316")
              << "\" stroke-width=\"" << html_num(std::max(0.15, marker_r * 0.45), 3)
              << "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"";
            if (is_clearance) o << " stroke-dasharray=\"0.4 0.3\"";
            o << "/>";
            for (std::size_t pi = 0; pi < r.path_um.size(); ++pi) {
                const bool endpoint = (pi == 0 || pi + 1 == r.path_um.size());
                o << "<circle cx=\"" << html_num(r.path_um[pi].x / 1000.0, 4)
                  << "\" cy=\"" << html_num(r.path_um[pi].y / 1000.0, 4)
                  << "\" r=\"" << html_num(endpoint ? marker_r * 0.55 : marker_r * 0.30, 3)
                  << "\" fill=\"" << (is_clearance ? "#facc15" : "#f97316") << "\"/>";
            }
        }
        o << "<circle cx=\"" << html_num(r.location_um.x / 1000.0, 4)
          << "\" cy=\"" << html_num(r.location_um.y / 1000.0, 4)
          << "\" r=\"" << html_num(marker_r * 1.6, 3)
          << "\" fill=\"none\" stroke=\"#facc15\" stroke-width=\"" << html_num(marker_r * 0.35, 3) << "\"/>"
          << "</g>\n";
    }
    o << "</g>\n</svg>\n";

    // Selected-row detail panels
    for (const auto& r : rows) {
        o << "<div class=\"hr-w-detail\" data-sel-idx=\"" << r.sel_idx
          << "\" data-witness-id=\"" << html_escape(r.id)
          << "\" data-object-id=\"" << html_escape(r.object_id)
          << "\" data-layer=\"" << html_escape(r.layer)
          << "\" data-rule-id=\"" << html_escape(r.rule_id)
          << "\" data-geometry-state=\"" << html_escape(witness_geometry_state_str(r.geom_state))
          << "\" data-highlight-allowed=\"" << (r.highlight_allowed ? "true" : "false") << "\">";
        o << "<strong><code>" << html_escape(r.rule_id) << "</code></strong> ("
          << html_escape(r.status_label) << ")<br>"
          << "Object: <code>" << html_escape(r.object_id) << "</code> &middot; Layer/Span: <code>"
          << html_escape(r.layer_span) << "</code><br>"
          << "Location: (" << html_num(r.location_um.x / 1000.0, 4) << ", "
          << html_num(r.location_um.y / 1000.0, 4) << ") mm";
        if (r.measured_value) {
            o << " &middot; Measured: <code>" << html_num(*r.measured_value, 4)
              << (r.units.empty() ? "" : (" " + html_escape(r.units))) << "</code>";
        } else {
            o << " &middot; Measured: <code>unavailable</code>";
        }
        if (r.limit_value) {
            o << " &middot; Limit: <code>" << html_num(*r.limit_value, 4)
              << (r.units.empty() ? "" : (" " + html_escape(r.units))) << "</code>";
        }
        if (!r.highlight_allowed) {
            o << "<br><strong>Highlight refused:</strong> <code>"
              << html_escape(r.unavailable_reason.empty() ? witness_geometry_state_str(r.geom_state)
                                                          : r.unavailable_reason)
              << "</code>";
        }
        if (!r.missing_assumptions.empty()) {
            o << "<br>Missing assumptions: ";
            for (std::size_t i = 0; i < r.missing_assumptions.size(); ++i) {
                if (i) o << ", ";
                o << "<code>" << html_escape(r.missing_assumptions[i]) << "</code>";
            }
        }
        o << "</div>\n";
    }
    o << "</div>\n";  // .hr-w-viewer

    // Summary sidebar
    o << "<div class=\"hr-w-summary\">\n"
      << "<p class=\"meta\">Primary witness: <code>"
      << html_escape(bundle.primary_witness_id.empty() ? "none" : bundle.primary_witness_id)
      << "</code> &middot; Linked objects: " << bundle.geometry.objects.size() << "</p>\n"
      << "<p class=\"meta\">Select any finding or electrical-intent row below to highlight its exact feature on its layer. "
      << "Rows with stale, missing, off-board, or unassessed geometry refuse highlight.</p>\n"
      << "</div>\n</div>\n";  // .hr-w-grid

    // Tables wrapper (sibling of radios and checkboxes!)
    o << "<div class=\"hr-w-tables\">\n";

    // Finding witnesses table
    o << "<h3>Object-Linked Findings</h3>\n";
    if (bundle.witnesses.empty()) {
        o << "<p class=\"empty\">No fabrication or board-audit finding witnesses.</p>\n";
    } else {
        o << "<table><thead><tr><th>Select</th><th>Rule</th><th>Severity</th><th>Object ID</th>"
          << "<th>Layer / Span</th><th>Location (mm)</th><th>Measured / Limit</th>"
          << "<th>State</th><th>Visual</th></tr></thead><tbody>\n";
        for (const auto& r : rows) {
            if (r.is_obligation) continue;
            o << "<tr class=\"hr-w-row\" data-sel-idx=\"" << r.sel_idx
              << "\" data-witness-id=\"" << html_escape(r.id)
              << "\" data-object-id=\"" << html_escape(r.object_id)
              << "\" data-layer=\"" << html_escape(r.layer)
              << "\" data-layer-span=\"" << html_escape(r.layer_span)
              << "\" data-rule-id=\"" << html_escape(r.rule_id)
              << "\" data-geometry-state=\"" << html_escape(witness_geometry_state_str(r.geom_state))
              << "\" data-highlight-allowed=\"" << (r.highlight_allowed ? "true" : "false")
              << "\" data-primary=\"" << (r.is_primary ? "true" : "false") << "\">"
              << "<td><label class=\"hr-w-btn\" for=\"hr-w-sel-" << r.sel_idx << "\">"
              << (r.is_primary ? "Primary" : "Select") << "</label></td>"
              << "<td><code>" << html_escape(r.rule_id) << "</code></td>"
              << "<td>" << html_escape(r.status_label) << "</td>"
              << "<td><code>" << html_escape(r.object_id) << "</code></td>"
              << "<td><code>" << html_escape(r.layer_span) << "</code></td>"
              << "<td class=\"num\">(" << html_num(r.location_um.x / 1000.0, 4) << ", "
              << html_num(r.location_um.y / 1000.0, 4) << ")</td>"
              << "<td class=\"num\">";
            if (r.measured_value) {
                o << html_num(*r.measured_value, 4);
            } else {
                o << "unavailable";
            }
            if (r.limit_value) {
                o << " / " << html_num(*r.limit_value, 4);
            }
            if (!r.units.empty()) {
                o << " " << html_escape(r.units);
            }
            o << "</td><td><code>" << html_escape(witness_geometry_state_str(r.geom_state)) << "</code>";
            if (!r.unavailable_reason.empty()) {
                o << " (" << html_escape(r.unavailable_reason) << ")";
            }
            if (r.tie_count > 1) {
                o << " [tie " << (r.tie_rank + 1) << "/" << r.tie_count << "]";
            }
            o << "</td><td><label class=\"hr-w-btn\" for=\"hr-w-hide-" << r.sel_idx << "\">Hide</label></td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    // Electrical-intent obligations table
    o << "<h3>Electrical-Intent Contract Obligations</h3>\n";
    if (bundle.obligations.empty()) {
        o << "<p class=\"empty\">No electrical-intent obligations recorded.</p>\n";
    } else {
        o << "<table><thead><tr><th>Select</th><th>Rule</th><th>Status</th><th>Object ID</th>"
          << "<th>Layer / Span</th><th>Measured / Limit</th><th>Missing Assumptions / Reason</th>"
          << "<th>Visual</th></tr></thead><tbody>\n";
        for (const auto& r : rows) {
            if (!r.is_obligation) continue;
            const char* pill = (r.status_label == "verified")
                                   ? "pill-ok"
                                   : ((r.status_label == "violated") ? "pill-err" : "pill-warn");
            o << "<tr class=\"hr-w-row hr-w-ob-row\" data-sel-idx=\"" << r.sel_idx
              << "\" data-obligation-id=\"" << html_escape(r.id)
              << "\" data-object-id=\"" << html_escape(r.object_id)
              << "\" data-layer=\"" << html_escape(r.layer)
              << "\" data-rule-id=\"" << html_escape(r.rule_id)
              << "\" data-obligation-status=\"" << html_escape(r.status_label)
              << "\" data-geometry-state=\"" << html_escape(witness_geometry_state_str(r.geom_state))
              << "\" data-highlight-allowed=\"" << (r.highlight_allowed ? "true" : "false") << "\">"
              << "<td><label class=\"hr-w-btn\" for=\"hr-w-sel-" << r.sel_idx << "\">Select</label></td>"
              << "<td><code>" << html_escape(r.rule_id) << "</code></td>"
              << "<td><span class=\"pill " << pill << "\">" << html_escape(r.status_label) << "</span></td>"
              << "<td><code>" << html_escape(r.object_id) << "</code></td>"
              << "<td><code>" << html_escape(r.layer_span) << "</code></td>"
              << "<td class=\"num\">";
            if (r.measured_value) o << html_num(*r.measured_value, 4);
            else o << "unassessed";
            if (r.limit_value) o << " / " << html_num(*r.limit_value, 4);
            if (!r.units.empty()) o << " " << html_escape(r.units);
            o << "</td><td>";
            if (!r.missing_assumptions.empty()) {
                for (std::size_t i = 0; i < r.missing_assumptions.size(); ++i) {
                    if (i) o << ", ";
                    o << "<code>" << html_escape(r.missing_assumptions[i]) << "</code>";
                }
            } else if (!r.unavailable_reason.empty()) {
                o << "<code>" << html_escape(r.unavailable_reason) << "</code>";
            } else {
                o << html_escape(r.message);
            }
            o << "</td><td><label class=\"hr-w-btn\" for=\"hr-w-hide-" << r.sel_idx << "\">Hide</label></td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    o << "</div>\n</div>\n";  // .hr-w-tables, .hr-w-scope
    return o.str();
}

}  // namespace kr
