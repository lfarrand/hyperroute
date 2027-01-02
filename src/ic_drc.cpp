// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ic_drc.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace kr::ic_drc {
namespace {

using kr::detail::JsonValue;
using kr::detail::StrictJsonParser;
using kr::ic_stream::DownstreamAuditEnvelope;
using kr::ic_stream::DownstreamStage;
using kr::ic_stream::PathEndType;
using kr::ic_stream::StreamArrayRef;
using kr::ic_stream::StreamAuditRecord;
using kr::ic_stream::StreamCell;
using kr::ic_stream::StreamFormat;
using kr::ic_stream::StreamLibrary;
using kr::ic_stream::StreamPath;
using kr::ic_stream::StreamPoint;
using kr::ic_stream::StreamPolygon;
using kr::ic_stream::StreamTransform;

// ---------------------------------------------------------------------------
// Small string, JSON & file helpers
// ---------------------------------------------------------------------------

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::vector<std::string> split_ws(std::string_view line) {
    std::vector<std::string> toks;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= line.size()) break;
        std::size_t j = i;
        while (j < line.size() && !std::isspace(static_cast<unsigned char>(line[j]))) ++j;
        toks.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return toks;
}

bool has_remote_scheme(std::string_view path) {
    const std::string low = to_lower_ascii(path);
    return low.starts_with("http://") || low.starts_with("https://") ||
           low.starts_with("ftp://") || low.starts_with("s3://") ||
           low.starts_with("file://") || low.starts_with("ssh://");
}

bool is_valid_sha256_hex(std::string_view s) {
    if (s.size() != 64) return false;
    for (char ch : s) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

bool is_valid_iso_utc(std::string_view s) {
    // Accept YYYY-MM-DD or YYYY-MM-DDTHH:MM:SSZ
    if (s.size() != 10 && s.size() != 20) return false;
    auto is_dig = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
        if (!is_dig(s[i])) return false;
    }
    if (s[4] != '-' || s[7] != '-') return false;
    if (s.size() == 20) {
        if (s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z') return false;
        for (std::size_t i : {11u, 12u, 14u, 15u, 17u, 18u}) {
            if (!is_dig(s[i])) return false;
        }
    }
    return true;
}

std::string normalize_utc_comparable(std::string_view s) {
    if (s.size() == 10) return std::string(s) + "T23:59:59Z";
    return std::string(s);
}

DrcFinding make_diag(FindingCode code,
                     std::string msg,
                     std::string deck_rule_id = "",
                     std::string cell = "",
                     RuleClass rule_class = RuleClass::Unsupported,
                     std::string layer_name = "") {
    DrcFinding f;
    f.code = code;
    f.severity = FindingSeverity::Error;
    f.deck_rule_id = std::move(deck_rule_id);
    f.rule_class = rule_class;
    f.cell = std::move(cell);
    f.layer_name = std::move(layer_name);
    f.message = std::move(msg);
    return f;
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xFu]);
                    out.push_back(kHex[c & 0xFu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string json_str(std::string_view s) {
    return "\"" + json_escape(s) + "\"";
}

std::string json_double(double v) {
    if (!std::isfinite(v)) return "0";
    std::ostringstream oss;
    oss << std::setprecision(12) << v;
    return oss.str();
}

void write_dbu_box_json(std::ostringstream& oss, const DbuBox& b) {
    oss << "{\"x1\":" << b.x1 << ",\"y1\":" << b.y1
        << ",\"x2\":" << b.x2 << ",\"y2\":" << b.y2 << "}";
}

void write_um_box_json(std::ostringstream& oss, const UmBox& b) {
    oss << "{\"x1\":" << json_double(b.x1) << ",\"y1\":" << json_double(b.y1)
        << ",\"x2\":" << json_double(b.x2) << ",\"y2\":" << json_double(b.y2) << "}";
}

void write_finding_json(std::ostringstream& oss, const DrcFinding& f) {
    oss << "{\"code\":" << json_str(finding_code_name(f.code))
        << ",\"severity\":" << json_str(finding_severity_label(f.severity))
        << ",\"deck_rule_id\":" << json_str(f.deck_rule_id)
        << ",\"rule_class\":" << json_str(rule_class_label(f.rule_class))
        << ",\"cell\":" << json_str(f.cell)
        << ",\"instance_path\":" << json_str(f.instance_path)
        << ",\"layer_name\":" << json_str(f.layer_name)
        << ",\"gds_layer\":" << f.gds_layer
        << ",\"gds_datatype\":" << f.gds_datatype
        << ",\"secondary_layer_name\":" << json_str(f.secondary_layer_name)
        << ",\"secondary_gds_layer\":" << f.secondary_gds_layer
        << ",\"secondary_gds_datatype\":" << f.secondary_gds_datatype
        << ",\"witness_dbu\":";
    write_dbu_box_json(oss, f.witness_dbu);
    oss << ",\"witness_um\":";
    write_um_box_json(oss, f.witness_um);
    oss << ",\"measured_value\":" << json_double(f.measured_value)
        << ",\"limit_value\":" << json_double(f.limit_value)
        << ",\"value_unit\":" << json_str(f.value_unit)
        << ",\"requires_final_fill\":" << (f.requires_final_fill ? "true" : "false")
        << ",\"waived\":" << (f.waived ? "true" : "false")
        << ",\"waiver_id\":" << json_str(f.waiver_id)
        << ",\"message\":" << json_str(f.message) << "}";
}

bool read_file_bytes(const std::filesystem::path& path,
                     std::uint64_t max_bytes,
                     std::string& out,
                     std::string& err) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        err = "file does not exist: " + path.string();
        return false;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        err = "unable to stat file: " + path.string();
        return false;
    }
    if (sz > max_bytes) {
        err = "file exceeds maximum allowed size";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        err = "unable to open file for reading: " + path.string();
        return false;
    }
    out.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(out.data(), static_cast<std::streamsize>(sz));
        if (!ifs) {
            err = "failed to read file bytes: " + path.string();
            return false;
        }
    }
    return true;
}

bool parse_double_strict(std::string_view tok, double& out) {
    if (tok.empty()) return false;
    std::string s(tok);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool parse_i32_strict(std::string_view tok, std::int32_t& out) {
    if (tok.empty()) return false;
    std::string s(tok);
    char* end = nullptr;
    const long long v = std::strtoll(s.c_str(), &end, 10);
    if (end != s.c_str() + s.size()) return false;
    if (v < std::numeric_limits<std::int32_t>::min() ||
        v > std::numeric_limits<std::int32_t>::max()) {
        return false;
    }
    out = static_cast<std::int32_t>(v);
    return true;
}

const JsonValue* get_field(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    auto it = obj.obj_val.find(key);
    return (it == obj.obj_val.end()) ? nullptr : &it->second;
}

bool get_req_string(const JsonValue& obj, const std::string& key, std::string& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::String) return false;
    out = v->str_val;
    return true;
}

bool get_opt_string(const JsonValue& obj, const std::string& key, std::string& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind == JsonValue::Kind::Null) return true;
    if (v->kind != JsonValue::Kind::String) return false;
    out = v->str_val;
    return true;
}

bool get_opt_double(const JsonValue& obj, const std::string& key, double& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind == JsonValue::Kind::Null) return true;
    if (v->kind != JsonValue::Kind::Number) return false;
    out = v->num_val;
    return true;
}

bool get_opt_bool(const JsonValue& obj, const std::string& key, bool& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind == JsonValue::Kind::Null) return true;
    if (v->kind != JsonValue::Kind::Bool) return false;
    out = v->bool_val;
    return true;
}

bool get_opt_i64(const JsonValue& obj, const std::string& key, std::int64_t& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind == JsonValue::Kind::Null) return true;
    if (v->kind != JsonValue::Kind::Number || !v->is_int) return false;
    out = static_cast<std::int64_t>(v->int_val);
    return true;
}

bool parse_dbu_box_json(const JsonValue& v, DbuBox& out) {
    if (v.kind != JsonValue::Kind::Object) return false;
    std::int64_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    const JsonValue* jx1 = get_field(v, "x1");
    const JsonValue* jy1 = get_field(v, "y1");
    const JsonValue* jx2 = get_field(v, "x2");
    const JsonValue* jy2 = get_field(v, "y2");
    if (!jx1 || !jy1 || !jx2 || !jy2 ||
        jx1->kind != JsonValue::Kind::Number || !jx1->is_int ||
        jy1->kind != JsonValue::Kind::Number || !jy1->is_int ||
        jx2->kind != JsonValue::Kind::Number || !jx2->is_int ||
        jy2->kind != JsonValue::Kind::Number || !jy2->is_int) {
        return false;
    }
    x1 = static_cast<std::int64_t>(jx1->int_val);
    y1 = static_cast<std::int64_t>(jy1->int_val);
    x2 = static_cast<std::int64_t>(jx2->int_val);
    y2 = static_cast<std::int64_t>(jy2->int_val);
    out = {std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2)};
    return true;
}

// ---------------------------------------------------------------------------
// Geometry & Slab Union Engine (exact integer DBU)
// ---------------------------------------------------------------------------

struct Affine2D {
    double a = 1.0, b = 0.0, tx = 0.0;
    double c = 0.0, d = 1.0, ty = 0.0;

    static Affine2D from_stream_transform(const StreamTransform& tf) {
        double ang = std::fmod(tf.angle_deg, 360.0);
        if (ang < 0.0) ang += 360.0;
        double ca = 1.0, sa = 0.0;
        if (std::fabs(ang - 0.0) < 1e-9 || std::fabs(ang - 360.0) < 1e-9) {
            ca = 1.0; sa = 0.0;
        } else if (std::fabs(ang - 90.0) < 1e-9) {
            ca = 0.0; sa = 1.0;
        } else if (std::fabs(ang - 180.0) < 1e-9) {
            ca = -1.0; sa = 0.0;
        } else if (std::fabs(ang - 270.0) < 1e-9) {
            ca = 0.0; sa = -1.0;
        } else {
            const double rad = ang * (3.14159265358979323846 / 180.0);
            ca = std::cos(rad);
            sa = std::sin(rad);
        }
        const double m = tf.magnification;
        const double sy = tf.mirror_x ? -m : m;
        Affine2D out;
        out.a = ca * m;
        out.b = -sa * sy;
        out.tx = static_cast<double>(tf.x_dbu);
        out.c = sa * m;
        out.d = ca * sy;
        out.ty = static_cast<double>(tf.y_dbu);
        return out;
    }

    Affine2D compose(const Affine2D& child) const {
        Affine2D r;
        r.a = a * child.a + b * child.c;
        r.b = a * child.b + b * child.d;
        r.tx = a * child.tx + b * child.ty + tx;
        r.c = c * child.a + d * child.c;
        r.d = c * child.b + d * child.d;
        r.ty = c * child.tx + d * child.ty + ty;
        return r;
    }

    StreamPoint apply(StreamPoint p) const {
        const double rx = a * static_cast<double>(p.x) + b * static_cast<double>(p.y) + tx;
        const double ry = c * static_cast<double>(p.x) + d * static_cast<double>(p.y) + ty;
        return {static_cast<std::int64_t>(std::llround(rx)),
                static_cast<std::int64_t>(std::llround(ry))};
    }

    double scale_factor() const {
        return std::hypot(a, c);
    }
};

struct FlatRect {
    DbuBox box;
    std::string cell;
    std::string instance_path;
};

using LayerKey = std::pair<std::int32_t, std::int32_t>;

void decompose_polygon_to_rects(const std::vector<StreamPoint>& raw_pts,
                                const std::string& cell,
                                const std::string& inst_path,
                                std::vector<FlatRect>& out) {
    std::vector<StreamPoint> pts = raw_pts;
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    if (pts.size() < 3) return;

    std::int64_t min_x = pts[0].x, max_x = pts[0].x;
    std::int64_t min_y = pts[0].y, max_y = pts[0].y;
    bool all_orthogonal = true;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const auto& p = pts[i];
        const auto& q = pts[(i + 1) % pts.size()];
        min_x = std::min(min_x, p.x);
        max_x = std::max(max_x, p.x);
        min_y = std::min(min_y, p.y);
        max_y = std::max(max_y, p.y);
        if (p.x != q.x && p.y != q.y) all_orthogonal = false;
    }
    if (max_x <= min_x || max_y <= min_y) return;

    if (!all_orthogonal || pts.size() == 4) {
        out.push_back({{min_x, min_y, max_x, max_y}, cell, inst_path});
        return;
    }

    // Exact Y-scanline decomposition for arbitrary orthogonal polygons (L, U, T, rings).
    std::vector<std::int64_t> ys;
    ys.reserve(pts.size());
    for (const auto& p : pts) ys.push_back(p.y);
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());

    for (std::size_t yi = 0; yi + 1 < ys.size(); ++yi) {
        const std::int64_t y1 = ys[yi];
        const std::int64_t y2 = ys[yi + 1];
        if (y2 <= y1) continue;
        std::vector<std::int64_t> xs;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto& p = pts[i];
            const auto& q = pts[(i + 1) % pts.size()];
            if (p.x == q.x) {
                const std::int64_t ey1 = std::min(p.y, q.y);
                const std::int64_t ey2 = std::max(p.y, q.y);
                if (ey1 <= y1 && ey2 >= y2) {
                    xs.push_back(p.x);
                }
            }
        }
        std::sort(xs.begin(), xs.end());
        for (std::size_t k = 0; k + 1 < xs.size(); k += 2) {
            if (xs[k + 1] > xs[k]) {
                out.push_back({{xs[k], y1, xs[k + 1], y2}, cell, inst_path});
            }
        }
    }
}

void decompose_path_to_rects(const StreamPath& path,
                             const Affine2D& tf,
                             const std::string& cell,
                             const std::string& inst_path,
                             std::vector<FlatRect>& out) {
    if (path.points.size() < 2 || path.width_dbu <= 0) return;
    const std::int64_t w = static_cast<std::int64_t>(
        std::llround(static_cast<double>(path.width_dbu) * tf.scale_factor()));
    if (w <= 0) return;
    const std::int64_t hw = w / 2;
    const std::int64_t hw_hi = w - hw;
    const bool flush = (path.end_type == PathEndType::Flush);

    std::vector<StreamPoint> pts;
    pts.reserve(path.points.size());
    for (const auto& p : path.points) pts.push_back(tf.apply(p));

    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        const auto a = pts[i];
        const auto b = pts[i + 1];
        const bool first_seg = (i == 0);
        const bool last_seg = (i + 2 == pts.size());
        const std::int64_t ext_start = (first_seg && flush) ? 0 : hw;
        const std::int64_t ext_end = (last_seg && flush) ? 0 : hw_hi;
        if (a.y == b.y) {
            const std::int64_t lo = std::min(a.x, b.x) - ((a.x <= b.x) ? ext_start : ext_end);
            const std::int64_t hi = std::max(a.x, b.x) + ((a.x <= b.x) ? ext_end : ext_start);
            if (hi > lo) out.push_back({{lo, a.y - hw, hi, a.y + hw_hi}, cell, inst_path});
        } else if (a.x == b.x) {
            const std::int64_t lo = std::min(a.y, b.y) - ((a.y <= b.y) ? ext_start : ext_end);
            const std::int64_t hi = std::max(a.y, b.y) + ((a.y <= b.y) ? ext_end : ext_start);
            if (hi > lo) out.push_back({{a.x - hw, lo, a.x + hw_hi, hi}, cell, inst_path});
        } else {
            const std::int64_t x1 = std::min(a.x, b.x) - hw;
            const std::int64_t x2 = std::max(a.x, b.x) + hw_hi;
            const std::int64_t y1 = std::min(a.y, b.y) - hw;
            const std::int64_t y2 = std::max(a.y, b.y) + hw_hi;
            out.push_back({{x1, y1, x2, y2}, cell, inst_path});
        }
    }
}

struct FlatDesign {
    std::string top_cell;
    std::int64_t dbu_per_um = 1000;
    std::map<LayerKey, std::vector<FlatRect>> layers;
    DbuBox overall_bbox;
    bool has_shapes = false;
};

void flatten_cell_recursive(const StreamCell& cell,
                            const std::map<std::string, const StreamCell*>& cell_map,
                            const Affine2D& tf,
                            const std::string& inst_path,
                            int depth,
                            FlatDesign& out) {
    if (depth > 64) return;
    for (const auto& poly : cell.polygons) {
        std::vector<StreamPoint> xpts;
        xpts.reserve(poly.points.size());
        for (const auto& p : poly.points) xpts.push_back(tf.apply(p));
        decompose_polygon_to_rects(xpts, cell.name, inst_path,
                                   out.layers[{poly.layer, poly.datatype}]);
    }
    for (const auto& path : cell.paths) {
        decompose_path_to_rects(path, tf, cell.name, inst_path,
                                out.layers[{path.layer, path.datatype}]);
    }
    std::size_t sref_idx = 0;
    for (const auto& inst : cell.instances) {
        auto it = cell_map.find(inst.cell_name);
        if (it == cell_map.end()) continue;
        const Affine2D child_tf = tf.compose(Affine2D::from_stream_transform(inst.transform));
        const std::string child_path =
            inst_path + "/" + inst.cell_name + "[" + std::to_string(sref_idx++) + "]";
        flatten_cell_recursive(*it->second, cell_map, child_tf, child_path, depth + 1, out);
    }
    std::size_t aref_idx = 0;
    for (const auto& arr : cell.arrays) {
        auto it = cell_map.find(arr.cell_name);
        if (it == cell_map.end()) continue;
        for (std::int32_t c = 0; c < arr.cols; ++c) {
            for (std::int32_t r = 0; r < arr.rows; ++r) {
                StreamTransform elem = arr.transform;
                elem.x_dbu += static_cast<std::int64_t>(c) * arr.col_step_x_dbu +
                              static_cast<std::int64_t>(r) * arr.row_step_x_dbu;
                elem.y_dbu += static_cast<std::int64_t>(c) * arr.col_step_y_dbu +
                              static_cast<std::int64_t>(r) * arr.row_step_y_dbu;
                const Affine2D child_tf = tf.compose(Affine2D::from_stream_transform(elem));
                const std::string child_path = inst_path + "/" + arr.cell_name + "[" +
                                               std::to_string(aref_idx) + ":" + std::to_string(c) +
                                               "," + std::to_string(r) + "]";
                flatten_cell_recursive(*it->second, cell_map, child_tf, child_path, depth + 1, out);
            }
        }
        ++aref_idx;
    }
}

struct SlabStrip {
    std::int64_t c1 = 0;
    std::int64_t c2 = 0;
    struct Interval {
        std::int64_t lo = 0;
        std::int64_t hi = 0;
        std::string cell;
        std::string instance_path;
    };
    std::vector<Interval> intervals;
};

struct SlabLayer {
    std::vector<SlabStrip> y_strips;  // c1..c2 = y1..y2, lo..hi = x1..x2
    std::vector<SlabStrip> x_strips;  // c1..c2 = x1..x2, lo..hi = y1..y2
    std::vector<FlatRect> y_slabs;    // flattened disjoint horizontal slabs
};

SlabLayer build_slab_layer(const std::vector<FlatRect>& rects) {
    SlabLayer out;
    if (rects.empty()) return out;

    std::vector<std::int64_t> ys;
    std::vector<std::int64_t> xs;
    ys.reserve(rects.size() * 2);
    xs.reserve(rects.size() * 2);
    for (const auto& r : rects) {
        if (!r.box.non_empty()) continue;
        ys.push_back(r.box.y1);
        ys.push_back(r.box.y2);
        xs.push_back(r.box.x1);
        xs.push_back(r.box.x2);
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    std::sort(xs.begin(), xs.end());
    xs.erase(std::unique(xs.begin(), xs.end()), xs.end());

    // Build merged Y-strips
    for (std::size_t i = 0; i + 1 < ys.size(); ++i) {
        const std::int64_t y1 = ys[i];
        const std::int64_t y2 = ys[i + 1];
        if (y2 <= y1) continue;
        std::vector<SlabStrip::Interval> raw;
        for (const auto& r : rects) {
            if (r.box.y1 <= y1 && r.box.y2 >= y2 && r.box.x2 > r.box.x1) {
                raw.push_back({r.box.x1, r.box.x2, r.cell, r.instance_path});
            }
        }
        if (raw.empty()) continue;
        std::sort(raw.begin(), raw.end(), [](const auto& a, const auto& b) {
            return (a.lo != b.lo) ? (a.lo < b.lo) : (a.hi < b.hi);
        });
        SlabStrip strip{y1, y2, {}};
        for (const auto& iv : raw) {
            if (strip.intervals.empty() || iv.lo > strip.intervals.back().hi) {
                strip.intervals.push_back(iv);
            } else if (iv.hi > strip.intervals.back().hi) {
                strip.intervals.back().hi = iv.hi;
            }
        }
        for (const auto& iv : strip.intervals) {
            out.y_slabs.push_back({{iv.lo, y1, iv.hi, y2}, iv.cell, iv.instance_path});
        }
        out.y_strips.push_back(std::move(strip));
    }

    // Build merged X-strips
    for (std::size_t i = 0; i + 1 < xs.size(); ++i) {
        const std::int64_t x1 = xs[i];
        const std::int64_t x2 = xs[i + 1];
        if (x2 <= x1) continue;
        std::vector<SlabStrip::Interval> raw;
        for (const auto& r : rects) {
            if (r.box.x1 <= x1 && r.box.x2 >= x2 && r.box.y2 > r.box.y1) {
                raw.push_back({r.box.y1, r.box.y2, r.cell, r.instance_path});
            }
        }
        if (raw.empty()) continue;
        std::sort(raw.begin(), raw.end(), [](const auto& a, const auto& b) {
            return (a.lo != b.lo) ? (a.lo < b.lo) : (a.hi < b.hi);
        });
        SlabStrip strip{x1, x2, {}};
        for (const auto& iv : raw) {
            if (strip.intervals.empty() || iv.lo > strip.intervals.back().hi) {
                strip.intervals.push_back(iv);
            } else if (iv.hi > strip.intervals.back().hi) {
                strip.intervals.back().hi = iv.hi;
            }
        }
        out.x_strips.push_back(std::move(strip));
    }

    return out;
}

__int128 box_area(const DbuBox& b) {
    if (b.x2 <= b.x1 || b.y2 <= b.y1) return 0;
    return static_cast<__int128>(b.x2 - b.x1) * static_cast<__int128>(b.y2 - b.y1);
}

__int128 area_intersect_box(const DbuBox& query, const SlabLayer& layer) {
    if (!query.non_empty() || layer.y_strips.empty()) return 0;
    __int128 total = 0;
    for (const auto& strip : layer.y_strips) {
        if (strip.c2 <= query.y1) continue;
        if (strip.c1 >= query.y2) break;
        const std::int64_t iy1 = std::max(strip.c1, query.y1);
        const std::int64_t iy2 = std::min(strip.c2, query.y2);
        const std::int64_t dy = iy2 - iy1;
        if (dy <= 0) continue;
        for (const auto& iv : strip.intervals) {
            if (iv.hi <= query.x1) continue;
            if (iv.lo >= query.x2) break;
            const std::int64_t ix1 = std::max(iv.lo, query.x1);
            const std::int64_t ix2 = std::min(iv.hi, query.x2);
            if (ix2 > ix1) {
                total += static_cast<__int128>(ix2 - ix1) * static_cast<__int128>(dy);
            }
        }
    }
    return total;
}

std::vector<FlatRect> intersect_slabs(const SlabLayer& a, const SlabLayer& b) {
    std::vector<FlatRect> out;
    for (const auto& ra : a.y_slabs) {
        for (const auto& rb : b.y_slabs) {
            const std::int64_t ix1 = std::max(ra.box.x1, rb.box.x1);
            const std::int64_t iy1 = std::max(ra.box.y1, rb.box.y1);
            const std::int64_t ix2 = std::min(ra.box.x2, rb.box.x2);
            const std::int64_t iy2 = std::min(ra.box.y2, rb.box.y2);
            if (ix2 > ix1 && iy2 > iy1) {
                out.push_back({{ix1, iy1, ix2, iy2}, ra.cell, ra.instance_path});
            }
        }
    }
    return out;
}

double rect_euclidean_distance_dbu(const DbuBox& a, const DbuBox& b) {
    std::int64_t dx = 0;
    if (a.x2 < b.x1) dx = b.x1 - a.x2;
    else if (b.x2 < a.x1) dx = a.x1 - b.x2;
    std::int64_t dy = 0;
    if (a.y2 < b.y1) dy = b.y1 - a.y2;
    else if (b.y2 < a.y1) dy = a.y1 - b.y2;
    return std::hypot(static_cast<double>(dx), static_cast<double>(dy));
}

DbuBox spacing_witness_box(const DbuBox& a, const DbuBox& b) {
    std::int64_t x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    if (a.x2 < b.x1) {
        x1 = a.x2; x2 = b.x1;
    } else if (b.x2 < a.x1) {
        x1 = b.x2; x2 = a.x1;
    } else {
        x1 = std::max(a.x1, b.x1);
        x2 = std::min(a.x2, b.x2);
    }
    if (a.y2 < b.y1) {
        y1 = a.y2; y2 = b.y1;
    } else if (b.y2 < a.y1) {
        y1 = b.y2; y2 = a.y1;
    } else {
        y1 = std::max(a.y1, b.y1);
        y2 = std::min(a.y2, b.y2);
    }
    return {std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2)};
}

struct DisjointSet {
    std::vector<std::size_t> parent;
    explicit DisjointSet(std::size_t n) : parent(n) {
        std::iota(parent.begin(), parent.end(), 0);
    }
    std::size_t find(std::size_t x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    }
    void unite(std::size_t a, std::size_t b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[a] = b;
    }
};

std::vector<std::size_t> connected_components(const std::vector<FlatRect>& rects) {
    DisjointSet dsu(rects.size());
    for (std::size_t i = 0; i < rects.size(); ++i) {
        for (std::size_t j = i + 1; j < rects.size(); ++j) {
            if (rects[i].box.intersects(rects[j].box)) {
                dsu.unite(i, j);
            }
        }
    }
    std::vector<std::size_t> comp(rects.size());
    for (std::size_t i = 0; i < rects.size(); ++i) comp[i] = dsu.find(i);
    return comp;
}

// Coalesce touching/overlapping findings for the same rule & cell into clean witness regions.
void coalesce_findings(std::vector<DrcFinding>& findings,
                       std::int64_t dbu_per_um,
                       bool keep_min_measured) {
    if (findings.size() <= 1) return;
    std::vector<DrcFinding> merged;
    for (const auto& f : findings) {
        bool combined = false;
        for (auto& m : merged) {
            if (m.code == f.code && m.deck_rule_id == f.deck_rule_id &&
                m.cell == f.cell && m.gds_layer == f.gds_layer &&
                m.gds_datatype == f.gds_datatype &&
                m.witness_dbu.intersects(f.witness_dbu)) {
                m.witness_dbu.x1 = std::min(m.witness_dbu.x1, f.witness_dbu.x1);
                m.witness_dbu.y1 = std::min(m.witness_dbu.y1, f.witness_dbu.y1);
                m.witness_dbu.x2 = std::max(m.witness_dbu.x2, f.witness_dbu.x2);
                m.witness_dbu.y2 = std::max(m.witness_dbu.y2, f.witness_dbu.y2);
                m.witness_um = dbu_box_to_um(m.witness_dbu, dbu_per_um);
                if (keep_min_measured) {
                    if (f.measured_value < m.measured_value) {
                        m.measured_value = f.measured_value;
                        m.message = f.message;
                    }
                } else {
                    if (f.measured_value > m.measured_value) {
                        m.measured_value = f.measured_value;
                        m.message = f.message;
                    }
                }
                combined = true;
                break;
            }
        }
        if (!combined) merged.push_back(f);
    }
    findings = std::move(merged);
}

// Measure exact continuous coverage of outer layer extending outward from side of inner_box.
// side: 0=left, 1=right, 2=bottom, 3=top.
std::int64_t measure_enclosure_margin_dbu(const DbuBox& inner,
                                          int side,
                                          std::int64_t max_check,
                                          const SlabLayer& outer) {
    if (max_check <= 0) return 0;
    auto is_covered = [&](std::int64_t d) -> bool {
        if (d <= 0) return true;
        DbuBox strip;
        switch (side) {
            case 0: strip = {inner.x1 - d, inner.y1, inner.x1, inner.y2}; break;
            case 1: strip = {inner.x2, inner.y1, inner.x2 + d, inner.y2}; break;
            case 2: strip = {inner.x1, inner.y1 - d, inner.x2, inner.y1}; break;
            default: strip = {inner.x1, inner.y2, inner.x2, inner.y2 + d}; break;
        }
        return area_intersect_box(strip, outer) == box_area(strip);
    };
    if (is_covered(max_check)) return max_check;
    std::int64_t lo = 0, hi = max_check;
    while (lo < hi) {
        const std::int64_t mid = lo + (hi - lo + 1) / 2;
        if (is_covered(mid)) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

// ---------------------------------------------------------------------------
// Canonical serialization helpers for hashes & report JSON
// ---------------------------------------------------------------------------

std::string serialize_deck_canonical(const DrcDeck& d) {
    std::ostringstream oss;
    oss << "{\"schema\":" << json_str(d.schema)
        << ",\"name\":" << json_str(d.name)
        << ",\"version\":" << json_str(d.version)
        << ",\"pdk_id\":" << json_str(d.pdk_id)
        << ",\"metal_stack\":" << json_str(d.metal_stack)
        << ",\"unit\":" << json_str(d.unit)
        << ",\"manufacturing_grid_um\":" << json_double(d.manufacturing_grid_um)
        << ",\"layers\":[";
    for (std::size_t i = 0; i < d.layers.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":" << json_str(d.layers[i].name)
            << ",\"gds_layer\":" << d.layers[i].gds_layer
            << ",\"gds_datatype\":" << d.layers[i].gds_datatype << "}";
    }
    oss << "],\"rules\":[";
    for (std::size_t i = 0; i < d.rules.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& r = d.rules[i];
        oss << "{\"id\":" << json_str(r.id)
            << ",\"rule_class\":" << json_str(rule_class_label(r.rule_class))
            << ",\"layer\":" << json_str(r.layer)
            << ",\"secondary_layer\":" << json_str(r.secondary_layer)
            << ",\"tertiary_layer\":" << json_str(r.tertiary_layer)
            << ",\"contact_layer\":" << json_str(r.contact_layer)
            << ",\"well_kind\":" << json_str(well_latchup_kind_label(r.well_kind))
            << ",\"value_um\":" << json_double(r.value_um)
            << ",\"allow_overlap\":" << (r.allow_overlap ? "true" : "false")
            << ",\"only_overlapping\":" << (r.only_overlapping ? "true" : "false")
            << ",\"min_density_pct\":" << json_double(r.min_density_pct)
            << ",\"max_density_pct\":" << json_double(r.max_density_pct)
            << ",\"window_um\":" << json_double(r.window_um)
            << ",\"step_um\":" << json_double(r.step_um)
            << ",\"max_antenna_ratio\":" << json_double(r.max_antenna_ratio)
            << ",\"requires_final_fill\":" << (r.requires_final_fill ? "true" : "false")
            << ",\"required\":" << (r.required ? "true" : "false")
            << ",\"unsupported_token\":" << json_str(r.unsupported_token) << "}";
    }
    oss << "]}";
    return oss.str();
}

std::string serialize_report_payload(const DrcReport& r, bool include_self_hash) {
    std::ostringstream oss;
    oss << "{\"schema\":" << json_str(r.schema)
        << ",\"status\":" << json_str(qualification_status_label(r.status))
        << ",\"qualified\":" << (r.qualified ? "true" : "false")
        << ",\"run_complete\":" << (r.run_complete ? "true" : "false")
        << ",\"report_capped\":" << (r.report_capped ? "true" : "false")
        << ",\"has_unsupported_rules\":" << (r.has_unsupported_rules ? "true" : "false")
        << ",\"stream_binding_verified\":" << (r.stream_binding_verified ? "true" : "false")
        << ",\"requires_final_fill\":" << (r.requires_final_fill ? "true" : "false")
        << ",\"qualification_blockers\":[";
    for (std::size_t i = 0; i < r.qualification_blockers.size(); ++i) {
        if (i > 0) oss << ",";
        oss << json_str(r.qualification_blockers[i]);
    }
    oss << "],\"stream_format\":" << json_str(kr::ic_stream::stream_format_label(r.stream_format))
        << ",\"stream_sha256\":" << json_str(r.stream_sha256)
        << ",\"stream_bytes\":" << r.stream_bytes
        << ",\"top_cell\":" << json_str(r.top_cell)
        << ",\"dbu_per_um\":" << r.dbu_per_um
        << ",\"pdk_id\":" << json_str(r.pdk_id)
        << ",\"pdk_fingerprint_sha256\":" << json_str(r.pdk_fingerprint_sha256)
        << ",\"deck_name\":" << json_str(r.deck_name)
        << ",\"deck_version\":" << json_str(r.deck_version)
        << ",\"deck_sha256\":" << json_str(r.deck_sha256)
        << ",\"checker_tool\":" << json_str(r.checker_tool)
        << ",\"checker_version\":" << json_str(r.checker_version)
        << ",\"rules_total\":" << r.rules_total
        << ",\"rules_supported\":" << r.rules_supported
        << ",\"rules_checked\":" << r.rules_checked
        << ",\"rules_unsupported\":" << r.rules_unsupported
        << ",\"rules_excluded\":" << r.rules_excluded
        << ",\"total_raw_violations\":" << r.total_raw_violations
        << ",\"unwaived_error_count\":" << r.unwaived_error_count
        << ",\"waived_finding_count\":" << r.waived_finding_count
        << ",\"warning_count\":" << r.warning_count
        << ",\"pending_final_fill_count\":" << r.pending_final_fill_count
        << ",\"rule_coverage\":[";
    for (std::size_t i = 0; i < r.rule_coverage.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& rc = r.rule_coverage[i];
        oss << "{\"deck_rule_id\":" << json_str(rc.deck_rule_id)
            << ",\"rule_class\":" << json_str(rule_class_label(rc.rule_class))
            << ",\"supported\":" << (rc.supported ? "true" : "false")
            << ",\"checked\":" << (rc.checked ? "true" : "false")
            << ",\"excluded\":" << (rc.excluded ? "true" : "false")
            << ",\"requires_final_fill\":" << (rc.requires_final_fill ? "true" : "false")
            << ",\"violation_count\":" << rc.violation_count
            << ",\"waived_count\":" << rc.waived_count
            << ",\"status\":" << json_str(rc.status) << "}";
    }
    oss << "],\"exclusions\":[";
    for (std::size_t i = 0; i < r.exclusions.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& ex = r.exclusions[i];
        oss << "{\"exclusion_id\":" << json_str(ex.exclusion_id)
            << ",\"rule_id\":" << json_str(ex.rule_id)
            << ",\"cell\":" << json_str(ex.cell)
            << ",\"region_dbu\":";
        if (ex.region_dbu.has_value()) write_dbu_box_json(oss, *ex.region_dbu);
        else oss << "null";
        oss << ",\"reason\":" << json_str(ex.reason) << "}";
    }
    oss << "],\"waiver_audit\":[";
    for (std::size_t i = 0; i < r.waiver_audit.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& wa = r.waiver_audit[i];
        oss << "{\"waiver_id\":" << json_str(wa.waiver_id)
            << ",\"rule_id\":" << json_str(wa.rule_id)
            << ",\"cell\":" << json_str(wa.cell)
            << ",\"reason\":" << json_str(wa.reason)
            << ",\"signer\":" << json_str(wa.signer)
            << ",\"provenance\":" << json_str(wa.provenance)
            << ",\"expires_utc\":" << json_str(wa.expires_utc)
            << ",\"approved\":" << (wa.approved ? "true" : "false")
            << ",\"expired\":" << (wa.expired ? "true" : "false")
            << ",\"valid\":" << (wa.valid ? "true" : "false")
            << ",\"matched_finding_count\":" << wa.matched_finding_count
            << ",\"waiver_sha256\":" << json_str(wa.waiver_sha256)
            << ",\"status\":" << json_str(wa.status) << "}";
    }
    oss << "],\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i) {
        if (i > 0) oss << ",";
        write_finding_json(oss, r.findings[i]);
    }
    oss << "],\"waived_findings\":[";
    for (std::size_t i = 0; i < r.waived_findings.size(); ++i) {
        if (i > 0) oss << ",";
        write_finding_json(oss, r.waived_findings[i]);
    }
    oss << "],\"downstream_audit\":" << r.downstream_audit.json();
    if (include_self_hash) {
        oss << ",\"report_sha256\":" << json_str(r.report_sha256);
    }
    oss << "}";
    return oss.str();
}

void finalize_report(DrcReport& report, const DrcOptions& options) {
    report.qualification_blockers.clear();
    if (!report.stream_binding_verified) {
        report.qualification_blockers.push_back("stream_binding_mismatch");
    }
    if (!report.run_complete) {
        report.qualification_blockers.push_back("incomplete_run");
    }
    if (report.has_unsupported_rules) {
        report.qualification_blockers.push_back("unsupported_rules");
    }
    if (report.report_capped) {
        report.qualification_blockers.push_back("report_capped");
    }

    report.unwaived_error_count = 0;
    report.warning_count = 0;
    report.pending_final_fill_count = 0;
    for (const auto& f : report.findings) {
        if (!f.waived && f.severity == FindingSeverity::Error) {
            ++report.unwaived_error_count;
            if (f.requires_final_fill) ++report.pending_final_fill_count;
        } else if (!f.waived && f.severity == FindingSeverity::Warning) {
            ++report.warning_count;
        }
    }
    report.waived_finding_count = report.waived_findings.size();
    report.requires_final_fill = (report.pending_final_fill_count > 0);
    if (report.unwaived_error_count > 0) {
        report.qualification_blockers.push_back("unwaived_errors");
    }
    if (report.requires_final_fill) {
        report.qualification_blockers.push_back("requires_final_fill");
    }

    report.qualified = report.qualification_blockers.empty();
    if (report.qualified) {
        report.status = QualificationStatus::Qualified;
    } else if (!report.stream_binding_verified || !report.run_complete ||
               report.has_unsupported_rules || report.report_capped) {
        report.status = QualificationStatus::Blocked;
    } else {
        report.status = QualificationStatus::Failed;
    }

    // Bind cryptographic DownstreamAuditEnvelope from Item 1077
    StreamAuditRecord base_audit;
    if (options.expected_stream_audit.has_value()) {
        base_audit = *options.expected_stream_audit;
    } else {
        base_audit.format = report.stream_format;
        base_audit.stream_sha256 = report.stream_sha256;
        base_audit.stream_bytes = report.stream_bytes;
        base_audit.pdk_id = report.pdk_id;
        base_audit.pdk_fingerprint_sha256 = report.pdk_fingerprint_sha256;
        base_audit.top_cell = report.top_cell;
        base_audit.dbu_per_um = report.dbu_per_um;
        base_audit.verified = report.stream_binding_verified;
    }
    // Always record the actual checked stream bytes/hash on the envelope if no audit record override
    if (!report.stream_binding_verified && !report.stream_sha256.empty()) {
        base_audit.stream_sha256 = report.stream_sha256;
        base_audit.stream_bytes = report.stream_bytes;
    }

    std::ostringstream sum;
    sum << qualification_status_label(report.status)
        << ": errors=" << report.unwaived_error_count
        << " waived=" << report.waived_finding_count
        << " rules_checked=" << report.rules_checked << "/" << report.rules_total;
    if (report.requires_final_fill) sum << " requires_final_fill=true";
    if (report.report_capped) sum << " capped=true";
    if (report.has_unsupported_rules) sum << " unsupported_rules=" << report.rules_unsupported;

    report.downstream_audit = kr::ic_stream::bind_downstream_audit(
        base_audit, DownstreamStage::Drc, report.checker_tool, report.checker_version,
        report.deck_sha256, report.qualified, sum.str());
    report.report_sha256 =
        kr::input_sha256(serialize_report_payload(report, /*include_self_hash=*/false));
}

// ---------------------------------------------------------------------------
// Text & JSON DRC deck parsers
// ---------------------------------------------------------------------------

DeckParseResult parse_json_drc_deck(std::string_view text, std::string_view source_name) {
    DeckParseResult out;
    auto fail = [&](std::string msg) {
        out.findings.push_back(make_diag(FindingCode::DeckInvalid, std::move(msg)));
        return out;
    };
    StrictJsonParser parser(text);
    JsonValue root;
    std::string perr;
    if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
        return fail("invalid JSON DRC deck syntax: " + perr);
    }

    DrcDeck d;
    d.source_path = std::string(source_name);
    d.deck_sha256 = kr::input_sha256(text);
    if (!get_req_string(root, "schema", d.schema) || d.schema != kDrcDeckSchema ||
        !get_req_string(root, "name", d.name) || d.name.empty()) {
        return fail("JSON DRC deck requires schema 'kr.ic-drc-deck.v1' and non-empty name");
    }
    (void)get_opt_string(root, "version", d.version);
    (void)get_opt_string(root, "pdk_id", d.pdk_id);
    (void)get_opt_string(root, "metal_stack", d.metal_stack);
    (void)get_opt_string(root, "unit", d.unit);
    (void)get_opt_double(root, "manufacturing_grid_um", d.manufacturing_grid_um);
    const double unit_scale = (to_lower_ascii(d.unit) == "nm") ? 1e-3 : 1.0;

    if (const JsonValue* jlayers = get_field(root, "layers")) {
        if (jlayers->kind != JsonValue::Kind::Array) return fail("deck 'layers' must be an array");
        for (const auto& jl : jlayers->arr_val) {
            DrcLayerDef ld;
            std::int64_t gl = -1, gd = 0;
            if (jl.kind != JsonValue::Kind::Object ||
                !get_req_string(jl, "name", ld.name) || ld.name.empty() ||
                !get_opt_i64(jl, "gds_layer", gl) || gl < 0 ||
                !get_opt_i64(jl, "gds_datatype", gd) || gd < 0) {
                return fail("invalid layer entry in JSON DRC deck");
            }
            ld.gds_layer = static_cast<std::int32_t>(gl);
            ld.gds_datatype = static_cast<std::int32_t>(gd);
            d.layers.push_back(std::move(ld));
        }
    }

    const JsonValue* jrules = get_field(root, "rules");
    if (!jrules || jrules->kind != JsonValue::Kind::Array || jrules->arr_val.empty()) {
        return fail("JSON DRC deck requires non-empty 'rules' array");
    }

    for (const auto& jr : jrules->arr_val) {
        if (jr.kind != JsonValue::Kind::Object) return fail("rule entry must be an object");
        DrcRule rule;
        std::string cls_str;
        if (!get_req_string(jr, "id", rule.id) || rule.id.empty() ||
            !get_req_string(jr, "rule_class", cls_str)) {
            return fail("each DRC rule requires 'id' and 'rule_class'");
        }
        (void)get_opt_string(jr, "description", rule.description);
        (void)get_opt_string(jr, "layer", rule.layer);
        (void)get_opt_string(jr, "secondary_layer", rule.secondary_layer);
        (void)get_opt_string(jr, "tertiary_layer", rule.tertiary_layer);
        (void)get_opt_string(jr, "contact_layer", rule.contact_layer);
        (void)get_opt_string(jr, "diode_layer", rule.diode_layer);
        (void)get_opt_bool(jr, "allow_overlap", rule.allow_overlap);
        (void)get_opt_bool(jr, "only_overlapping", rule.only_overlapping);
        (void)get_opt_bool(jr, "requires_final_fill", rule.requires_final_fill);
        (void)get_opt_bool(jr, "required", rule.required);

        double val = 0.0;
        if (get_field(jr, "value_um") != nullptr) {
            (void)get_opt_double(jr, "value_um", val);
            rule.value_um = val;
        } else if (get_field(jr, "value") != nullptr) {
            (void)get_opt_double(jr, "value", val);
            rule.value_um = val * unit_scale;
        }
        (void)get_opt_double(jr, "min_density_pct", rule.min_density_pct);
        (void)get_opt_double(jr, "max_density_pct", rule.max_density_pct);
        (void)get_opt_double(jr, "window_um", rule.window_um);
        (void)get_opt_double(jr, "step_um", rule.step_um);
        (void)get_opt_double(jr, "max_antenna_ratio", rule.max_antenna_ratio);

        std::string wk_str;
        if (get_opt_string(jr, "well_kind", wk_str) && !wk_str.empty()) {
            if (const auto wk = parse_well_latchup_kind(wk_str)) rule.well_kind = *wk;
        }
        auto read_str_arr = [&](const std::string& k, std::vector<std::string>& dst) {
            if (const JsonValue* arr = get_field(jr, k); arr && arr->kind == JsonValue::Kind::Array) {
                for (const auto& s : arr->arr_val) {
                    if (s.kind == JsonValue::Kind::String) dst.push_back(s.str_val);
                }
            }
        };
        read_str_arr("cumulative_metal_layers", rule.cumulative_metal_layers);
        read_str_arr("cumulative_via_layers", rule.cumulative_via_layers);

        const auto parsed_cls = parse_rule_class(cls_str);
        if (!parsed_cls.has_value() || *parsed_cls == RuleClass::Unsupported) {
            rule.rule_class = RuleClass::Unsupported;
            rule.unsupported_token = cls_str;
        } else {
            rule.rule_class = *parsed_cls;
        }
        d.rules.push_back(std::move(rule));
    }

    out.deck = std::move(d);
    out.ok = true;
    return out;
}

DeckParseResult parse_text_drc_deck(std::string_view text, std::string_view source_name) {
    DeckParseResult out;
    auto fail = [&](std::string msg, std::string rid = "") {
        out.findings.push_back(make_diag(FindingCode::DeckInvalid, std::move(msg), std::move(rid)));
        return out;
    };
    DrcDeck d;
    d.source_path = std::string(source_name);
    d.name = source_name.empty() ? "inline_drc_deck"
                                 : std::filesystem::path(source_name).stem().string();
    d.deck_sha256 = kr::input_sha256(text);
    double unit_scale = 1.0;

    std::istringstream iss{std::string(text)};
    std::string raw_line;
    std::size_t line_no = 0;
    while (std::getline(iss, raw_line)) {
        ++line_no;
        const std::size_t hash = raw_line.find('#');
        const std::string clean = trim_ascii(hash == std::string::npos ? std::string_view(raw_line)
                                                                       : std::string_view(raw_line).substr(0, hash));
        if (clean.empty()) continue;
        const auto toks = split_ws(clean);
        const std::string kw = to_lower_ascii(toks[0]);

        if (kw == "unit" && toks.size() >= 2) {
            d.unit = to_lower_ascii(toks[1]);
            unit_scale = (d.unit == "nm") ? 1e-3 : 1.0;
        } else if (kw == "grid" && toks.size() >= 2) {
            double g = 0.0;
            if (!parse_double_strict(toks[1], g) || g <= 0.0) {
                return fail("invalid GRID value at line " + std::to_string(line_no));
            }
            d.manufacturing_grid_um = g * unit_scale;
        } else if (kw == "version" && toks.size() >= 2) {
            d.version = toks[1];
        } else if (kw == "name" && toks.size() >= 2) {
            d.name = toks[1];
        } else if (kw == "pdk" && toks.size() >= 2) {
            d.pdk_id = toks[1];
        } else if (kw == "metal_stack" && toks.size() >= 2) {
            d.metal_stack = toks[1];
        } else if (kw == "layer" && toks.size() >= 4) {
            std::int32_t gl = -1, gd = -1;
            if (!parse_i32_strict(toks[2], gl) || !parse_i32_strict(toks[3], gd) || gl < 0 || gd < 0) {
                return fail("invalid LAYER definition at line " + std::to_string(line_no));
            }
            d.layers.push_back({toks[1], gl, gd});
        } else if (kw == "rule" && toks.size() >= 3) {
            DrcRule r;
            if (toks.size() == 3 && toks[1].find('.') != std::string::npos) {
                const std::size_t dot = toks[1].find('.');
                const std::string lname = toks[1].substr(0, dot);
                const std::string rkind = to_lower_ascii(toks[1].substr(dot + 1));
                double val = 0.0;
                if (!parse_double_strict(toks[2], val)) {
                    return fail("invalid numeric value for rule " + toks[1]);
                }
                r.id = toks[1];
                r.layer = lname;
                r.value_um = val * unit_scale;
                if (rkind == "min_width") r.rule_class = RuleClass::MinWidth;
                else if (rkind == "min_space" || rkind == "min_spacing") r.rule_class = RuleClass::MinSpacing;
                else {
                    r.rule_class = RuleClass::Unsupported;
                    r.unsupported_token = rkind;
                }
                d.rules.push_back(std::move(r));
                continue;
            }

            r.id = toks[1];
            const std::string kind = to_lower_ascii(toks[2]);
            if ((kind == "min_width" || kind == "min_space" || kind == "min_spacing" ||
                 kind == "well_min_width" || kind == "well_space") && toks.size() >= 5) {
                double val = 0.0;
                if (!parse_double_strict(toks[4], val)) return fail("invalid numeric limit for rule " + r.id, r.id);
                r.layer = toks[3];
                r.value_um = val * unit_scale;
                if (kind == "min_width") r.rule_class = RuleClass::MinWidth;
                else if (kind == "min_space" || kind == "min_spacing") r.rule_class = RuleClass::MinSpacing;
                else {
                    r.rule_class = RuleClass::WellLatchup;
                    r.well_kind = (kind == "well_min_width") ? WellLatchupKind::WellMinWidth
                                                             : WellLatchupKind::WellSpacing;
                }
            } else if ((kind == "min_space_cross" || kind == "min_spacing_cross" ||
                        kind == "enclosure" || kind == "gate_extension") && toks.size() >= 6) {
                double val = 0.0;
                if (!parse_double_strict(toks[5], val)) return fail("invalid numeric limit for rule " + r.id, r.id);
                r.layer = toks[3];
                r.secondary_layer = toks[4];
                r.value_um = val * unit_scale;
                if (kind == "min_space_cross" || kind == "min_spacing_cross") {
                    r.rule_class = RuleClass::MinSpacingCross;
                    for (std::size_t k = 6; k < toks.size(); ++k) {
                        if (to_lower_ascii(toks[k]) == "allow_overlap") r.allow_overlap = true;
                    }
                } else if (kind == "enclosure") {
                    r.rule_class = RuleClass::Enclosure;
                    for (std::size_t k = 6; k < toks.size(); ++k) {
                        if (to_lower_ascii(toks[k]) == "only_overlapping") r.only_overlapping = true;
                    }
                } else {
                    r.rule_class = RuleClass::GateExtension;
                }
            } else if (kind == "well_tap_distance" && toks.size() >= 7) {
                double val = 0.0;
                if (!parse_double_strict(toks[6], val)) return fail("invalid distance for well_tap_distance rule " + r.id, r.id);
                r.rule_class = RuleClass::WellLatchup;
                r.well_kind = WellLatchupKind::WellTapDistance;
                r.layer = toks[3];
                r.secondary_layer = toks[4];
                r.tertiary_layer = toks[5];
                r.value_um = val * unit_scale;
            } else if (kind == "density" && toks.size() >= 8) {
                double mn = 0.0, mx = 100.0, win = 10.0, step = 5.0;
                if (!parse_double_strict(toks[4], mn) || !parse_double_strict(toks[5], mx) ||
                    !parse_double_strict(toks[6], win) || !parse_double_strict(toks[7], step)) {
                    return fail("invalid parameters for density rule " + r.id, r.id);
                }
                r.rule_class = RuleClass::Density;
                r.layer = toks[3];
                r.min_density_pct = mn;
                r.max_density_pct = mx;
                r.window_um = win * unit_scale;
                r.step_um = step * unit_scale;
                r.requires_final_fill = true;
                for (std::size_t k = 8; k < toks.size(); ++k) {
                    const std::string opt = to_lower_ascii(toks[k]);
                    if (opt == "requires_final_fill=false") r.requires_final_fill = false;
                    else if (opt == "requires_final_fill=true") r.requires_final_fill = true;
                }
            } else if (kind == "antenna" && toks.size() >= 8) {
                double ratio = 0.0;
                if (!parse_double_strict(toks[7], ratio)) return fail("invalid ratio for antenna rule " + r.id, r.id);
                r.rule_class = RuleClass::Antenna;
                r.layer = toks[3];
                r.secondary_layer = toks[4];
                r.tertiary_layer = toks[5];
                r.contact_layer = toks[6];
                r.max_antenna_ratio = ratio;
            } else {
                r.rule_class = RuleClass::Unsupported;
                r.unsupported_token = kind;
            }
            d.rules.push_back(std::move(r));
        } else {
            return fail("unrecognized deck directive at line " + std::to_string(line_no) + ": " + toks[0]);
        }
    }

    if (d.rules.empty()) return fail("DRC deck contains zero rules");

    out.deck = std::move(d);
    out.ok = true;
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum labels & parsers
// ---------------------------------------------------------------------------

const char* rule_class_label(RuleClass rc) {
    switch (rc) {
        case RuleClass::MinWidth: return "min_width";
        case RuleClass::MinSpacing: return "min_spacing";
        case RuleClass::MinSpacingCross: return "min_spacing_cross";
        case RuleClass::Enclosure: return "enclosure";
        case RuleClass::GateExtension: return "gate_extension";
        case RuleClass::WellLatchup: return "well_latchup";
        case RuleClass::Density: return "density";
        case RuleClass::Antenna: return "antenna";
        case RuleClass::Unsupported: return "unsupported";
    }
    return "unsupported";
}

const char* well_latchup_kind_label(WellLatchupKind kind) {
    switch (kind) {
        case WellLatchupKind::WellMinWidth: return "well_min_width";
        case WellLatchupKind::WellSpacing: return "well_spacing";
        case WellLatchupKind::WellTapDistance: return "well_tap_distance";
    }
    return "well_min_width";
}

const char* qualification_status_label(QualificationStatus status) {
    switch (status) {
        case QualificationStatus::Qualified: return "pass";
        case QualificationStatus::Failed: return "fail";
        case QualificationStatus::Blocked: return "blocked";
    }
    return "blocked";
}

const char* finding_severity_label(FindingSeverity severity) {
    switch (severity) {
        case FindingSeverity::Error: return "error";
        case FindingSeverity::Warning: return "warning";
    }
    return "error";
}

const char* finding_code_name(FindingCode code) {
    switch (code) {
        case FindingCode::SchemaInvalid: return "ic_drc.schema_invalid";
        case FindingCode::PdkUnavailable: return "ic_drc.pdk_unavailable";
        case FindingCode::StreamBindingMismatch: return "ic_drc.stream_binding_mismatch";
        case FindingCode::DeckInvalid: return "ic_drc.deck_invalid";
        case FindingCode::UnsupportedRule: return "ic_drc.unsupported_rule";
        case FindingCode::ReportCapped: return "ic_drc.report_capped";
        case FindingCode::IncompleteRun: return "ic_drc.incomplete_run";
        case FindingCode::MinWidth: return "ic_drc.min_width";
        case FindingCode::MinSpacing: return "ic_drc.min_spacing";
        case FindingCode::MinSpacingCross: return "ic_drc.min_spacing_cross";
        case FindingCode::Enclosure: return "ic_drc.enclosure";
        case FindingCode::GateExtension: return "ic_drc.gate_extension";
        case FindingCode::WellLatchup: return "ic_drc.well_latchup";
        case FindingCode::Density: return "ic_drc.density";
        case FindingCode::Antenna: return "ic_drc.antenna";
        case FindingCode::WaiverInvalid: return "ic_drc.waiver_invalid";
        case FindingCode::IoError: return "ic_drc.io_error";
    }
    return "ic_drc.schema_invalid";
}

std::optional<RuleClass> parse_rule_class(std::string_view s) {
    const std::string low = to_lower_ascii(s);
    if (low == "min_width") return RuleClass::MinWidth;
    if (low == "min_spacing" || low == "min_space") return RuleClass::MinSpacing;
    if (low == "min_spacing_cross" || low == "min_space_cross") return RuleClass::MinSpacingCross;
    if (low == "enclosure") return RuleClass::Enclosure;
    if (low == "gate_extension") return RuleClass::GateExtension;
    if (low == "well_latchup") return RuleClass::WellLatchup;
    if (low == "density") return RuleClass::Density;
    if (low == "antenna") return RuleClass::Antenna;
    if (low == "unsupported") return RuleClass::Unsupported;
    return std::nullopt;
}

std::optional<WellLatchupKind> parse_well_latchup_kind(std::string_view s) {
    const std::string low = to_lower_ascii(s);
    if (low == "well_min_width") return WellLatchupKind::WellMinWidth;
    if (low == "well_spacing" || low == "well_space") return WellLatchupKind::WellSpacing;
    if (low == "well_tap_distance") return WellLatchupKind::WellTapDistance;
    return std::nullopt;
}

UmBox dbu_box_to_um(const DbuBox& box, std::int64_t dbu_per_um) {
    const double inv = (dbu_per_um > 0) ? (1.0 / static_cast<double>(dbu_per_um)) : 1e-3;
    return {static_cast<double>(box.x1) * inv, static_cast<double>(box.y1) * inv,
            static_cast<double>(box.x2) * inv, static_cast<double>(box.y2) * inv};
}

// ---------------------------------------------------------------------------
// Hash helpers & Deck parsing
// ---------------------------------------------------------------------------

std::string compute_deck_sha256(const DrcDeck& deck) {
    if (is_valid_sha256_hex(deck.deck_sha256)) return deck.deck_sha256;
    return kr::input_sha256(serialize_deck_canonical(deck));
}

std::string compute_waiver_sha256(const DrcWaiver& w) {
    std::ostringstream oss;
    oss << "{\"schema\":" << json_str(kDrcWaiverSchema)
        << ",\"waiver_id\":" << json_str(w.waiver_id)
        << ",\"rule_id\":" << json_str(w.rule_id)
        << ",\"cell\":" << json_str(w.cell)
        << ",\"gds_layer\":" << (w.gds_layer.has_value() ? std::to_string(*w.gds_layer) : "null")
        << ",\"gds_datatype\":"
        << (w.gds_datatype.has_value() ? std::to_string(*w.gds_datatype) : "null")
        << ",\"witness_dbu\":";
    if (w.witness_dbu.has_value()) write_dbu_box_json(oss, *w.witness_dbu);
    else oss << "null";
    oss << ",\"reason\":" << json_str(w.reason)
        << ",\"signer\":" << json_str(w.signer)
        << ",\"provenance\":" << json_str(w.provenance)
        << ",\"expires_utc\":" << json_str(w.expires_utc)
        << ",\"approved\":" << (w.approved ? "true" : "false") << "}";
    return kr::input_sha256(oss.str());
}

DeckParseResult parse_drc_deck(std::string_view text, std::string_view source_name) {
    const std::string trimmed = trim_ascii(text);
    if (trimmed.empty()) {
        DeckParseResult out;
        out.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                {}, {}, 0.0, 0.0, "", false, false, "", "DRC deck is empty"});
        return out;
    }
    if (trimmed.front() == '{') {
        return parse_json_drc_deck(text, source_name);
    }
    return parse_text_drc_deck(text, source_name);
}

DeckParseResult read_drc_deck_file(const std::filesystem::path& path) {
    DeckParseResult out;
    std::string text;
    std::string err;
    if (!read_file_bytes(path, kMaxDeckBytes, text, err)) {
        out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                {}, {}, 0.0, 0.0, "", false, false, "", err});
        return out;
    }
    return parse_drc_deck(text, path.string());
}

// ---------------------------------------------------------------------------
// Core Stream-Bound IC DRC Execution
// ---------------------------------------------------------------------------

DrcReport run_ic_drc_bytes(std::string_view stream_bytes,
                           const DrcDeck& deck,
                           const DrcOptions& options,
                           const kr::pdk::PdkRegistry* registry) {
    DrcReport report;
    report.stream_sha256 = kr::input_sha256(stream_bytes);
    report.stream_bytes = stream_bytes.size();
    report.deck_name = deck.name;
    report.deck_version = deck.version;
    report.deck_sha256 = compute_deck_sha256(deck);
    report.pdk_id = deck.pdk_id;
    report.exclusions = options.exclusions;
    report.rules_total = deck.rules.size();

    // 1. Cryptographic stream_sha256 binding check (fail closed on any mismatch)
    report.stream_binding_verified = true;
    if (options.expected_stream_audit.has_value()) {
        const auto bind_res =
            kr::ic_stream::verify_stream_audit_binding(*options.expected_stream_audit, stream_bytes);
        if (!bind_res.valid) {
            report.stream_binding_verified = false;
            report.findings.push_back(
                {FindingCode::StreamBindingMismatch, FindingSeverity::Error, "",
                 RuleClass::Unsupported, options.expected_stream_audit->top_cell, "", "", -1, -1,
                 "", -1, -1, {}, {}, 0.0, 0.0, "", false, false, "",
                 "stream bytes failed cryptographic verification against expected StreamAuditRecord "
                 "(expected " + options.expected_stream_audit->stream_sha256 + ", actual " +
                     report.stream_sha256 + ")"});
        }
        if (report.pdk_id.empty()) report.pdk_id = options.expected_stream_audit->pdk_id;
        if (report.pdk_fingerprint_sha256.empty()) {
            report.pdk_fingerprint_sha256 = options.expected_stream_audit->pdk_fingerprint_sha256;
        }
    }
    if (options.expected_stream_sha256.has_value() &&
        *options.expected_stream_sha256 != report.stream_sha256) {
        report.stream_binding_verified = false;
        report.findings.push_back(
            {FindingCode::StreamBindingMismatch, FindingSeverity::Error, "",
             RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1, {}, {}, 0.0, 0.0, "",
             false, false, "",
             "stream_sha256 mismatch (expected " + *options.expected_stream_sha256 + ", actual " +
                 report.stream_sha256 + ")"});
    }
    if (!report.stream_binding_verified) {
        report.run_complete = false;
        finalize_report(report, options);
        return report;
    }

    // 2. Validate PDK if registry & pdk_id supplied, and build unified layer lookup table
    std::map<std::string, LayerKey> layer_map;
    if (registry != nullptr && !report.pdk_id.empty()) {
        const auto pdk_opt = registry->find(report.pdk_id);
        if (!pdk_opt.has_value() || !pdk_opt->validation.valid) {
            report.run_complete = false;
            report.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "PDK '" + report.pdk_id + "' is unavailable or invalid"});
            finalize_report(report, options);
            return report;
        }
        report.pdk_fingerprint_sha256 = pdk_opt->validation.kit_fingerprint_sha256;
        if (options.require_drc_stage &&
            !pdk_opt->validation.stage_available(kr::pdk::DesignStage::Drc)) {
            report.run_complete = false;
            report.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "PDK '" + report.pdk_id + "' does not authorize 'drc' stage"});
            finalize_report(report, options);
            return report;
        }
        for (const auto& lp : pdk_opt->validation.manifest.layer_purposes) {
            if (lp.purpose == "drawing" && lp.gds_layer >= 0 && lp.gds_datatype >= 0) {
                layer_map[to_lower_ascii(lp.name)] = {lp.gds_layer, lp.gds_datatype};
            }
        }
    }
    // Deck explicit layer definitions overlay / augment PDK layers
    for (const auto& ld : deck.layers) {
        if (!ld.name.empty() && ld.gds_layer >= 0 && ld.gds_datatype >= 0) {
            layer_map[to_lower_ascii(ld.name)] = {ld.gds_layer, ld.gds_datatype};
        }
    }

    if (deck.rules.empty()) {
        report.run_complete = false;
        report.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "DRC deck has no rules to execute"});
        finalize_report(report, options);
        return report;
    }

    // 3. Parse binary GDSII / OASIS stream directly
    const auto detected_fmt =
        options.expected_format.has_value()
            ? options.expected_format
            : kr::ic_stream::detect_stream_format(stream_bytes);
    const auto rd = kr::ic_stream::read_stream_bytes(stream_bytes, detected_fmt);
    if (!rd.ok) {
        report.run_complete = false;
        std::string reason = rd.findings.empty() ? "failed to read layout stream"
                                                 : rd.findings.front().message;
        report.findings.push_back({FindingCode::IncompleteRun, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "stream parse failed before DRC execution: " + reason});
        finalize_report(report, options);
        return report;
    }
    report.stream_format = rd.format;
    report.dbu_per_um = rd.library.dbu_per_um;

    // 4. Resolve top cell & flatten hierarchy with exact cell provenance
    std::map<std::string, const StreamCell*> cell_map;
    for (const auto& c : rd.library.cells) cell_map[c.name] = &c;
    const std::string top_name =
        !options.top_cell_override.empty() ? options.top_cell_override : rd.library.top_cell;
    auto top_it = cell_map.find(top_name);
    if (top_name.empty() || top_it == cell_map.end()) {
        report.run_complete = false;
        report.findings.push_back({FindingCode::IncompleteRun, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, top_name, "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "selected top cell '" + top_name + "' not found in stream"});
        finalize_report(report, options);
        return report;
    }
    report.top_cell = top_name;

    if (options.simulate_incomplete_run) {
        report.run_complete = false;
        report.findings.push_back({FindingCode::IncompleteRun, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, top_name, "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "DRC run terminated before completing all required rules"});
        finalize_report(report, options);
        return report;
    }

    FlatDesign flat;
    flat.top_cell = top_name;
    flat.dbu_per_um = rd.library.dbu_per_um;
    flatten_cell_recursive(*top_it->second, cell_map, Affine2D{}, top_name, 0, flat);
    for (const auto& [lk, rects] : flat.layers) {
        for (const auto& r : rects) {
            if (!flat.has_shapes) {
                flat.overall_bbox = r.box;
                flat.has_shapes = true;
            } else {
                flat.overall_bbox.x1 = std::min(flat.overall_bbox.x1, r.box.x1);
                flat.overall_bbox.y1 = std::min(flat.overall_bbox.y1, r.box.y1);
                flat.overall_bbox.x2 = std::max(flat.overall_bbox.x2, r.box.x2);
                flat.overall_bbox.y2 = std::max(flat.overall_bbox.y2, r.box.y2);
            }
        }
    }

    // Lazily cached SlabLayer per GDS (layer, datatype)
    std::map<LayerKey, SlabLayer> slab_cache;
    auto get_slabs = [&](LayerKey lk) -> const SlabLayer& {
        auto it = slab_cache.find(lk);
        if (it != slab_cache.end()) return it->second;
        auto fit = flat.layers.find(lk);
        if (fit == flat.layers.end()) {
            return slab_cache.emplace(lk, SlabLayer{}).first->second;
        }
        return slab_cache.emplace(lk, build_slab_layer(fit->second)).first->second;
    };

    auto resolve_layer = [&](std::string_view name, LayerKey& out_lk) -> bool {
        if (name.empty()) return false;
        const std::string low = to_lower_ascii(name);
        auto it = layer_map.find(low);
        if (it != layer_map.end()) {
            out_lk = it->second;
            return true;
        }
        // Also accept explicit "layer:datatype" or "layer/datatype" notation
        const std::size_t sep = low.find_first_of(":/");
        if (sep != std::string::npos) {
            std::int32_t gl = -1, gd = -1;
            if (parse_i32_strict(low.substr(0, sep), gl) &&
                parse_i32_strict(low.substr(sep + 1), gd) && gl >= 0 && gd >= 0) {
                out_lk = {gl, gd};
                return true;
            }
        }
        return false;
    };

    // 5. Validate all configured waivers up front and build audit trail
    const std::string as_of_cmp = normalize_utc_comparable(
        is_valid_iso_utc(options.as_of_utc) ? std::string_view(options.as_of_utc)
                                            : std::string_view("2027-01-01T00:00:00Z"));
    struct ActiveWaiver {
        DrcWaiver spec;
        std::size_t audit_index = 0;
    };
    std::vector<ActiveWaiver> active_waivers;

    for (const auto& w : options.waivers) {
        WaiverAuditEntry entry;
        entry.waiver_id = w.waiver_id;
        entry.rule_id = w.rule_id;
        entry.cell = w.cell;
        entry.reason = w.reason;
        entry.signer = w.signer;
        entry.provenance = w.provenance;
        entry.expires_utc = w.expires_utc;
        entry.approved = w.approved;
        entry.waiver_sha256 = compute_waiver_sha256(w);

        const bool complete = !w.waiver_id.empty() && !w.rule_id.empty() && !w.cell.empty() &&
                              !w.reason.empty() && !w.signer.empty() && !w.provenance.empty() &&
                              is_valid_iso_utc(w.expires_utc);
        if (!complete) {
            entry.valid = false;
            entry.status = "rejected_incomplete";
            report.findings.push_back(
                {FindingCode::WaiverInvalid, FindingSeverity::Error, w.rule_id,
                 RuleClass::Unsupported, w.cell, "", "", -1, -1, "", -1, -1, {}, {}, 0.0, 0.0,
                 "", false, false, w.waiver_id,
                 "waiver '" + w.waiver_id +
                     "' missing required provenance, signer, reason, cell, rule_id, or valid ISO-8601 UTC expiry"});
        } else if (!w.approved) {
            entry.valid = false;
            entry.status = "rejected_unapproved";
            report.findings.push_back(
                {FindingCode::WaiverInvalid, FindingSeverity::Error, w.rule_id,
                 RuleClass::Unsupported, w.cell, "", "", -1, -1, "", -1, -1, {}, {}, 0.0, 0.0,
                 "", false, false, w.waiver_id,
                 "waiver '" + w.waiver_id + "' is not approved and cannot suppress findings"});
        } else if (normalize_utc_comparable(w.expires_utc) < as_of_cmp) {
            entry.expired = true;
            entry.valid = false;
            entry.status = "rejected_expired";
            report.findings.push_back(
                {FindingCode::WaiverInvalid, FindingSeverity::Error, w.rule_id,
                 RuleClass::Unsupported, w.cell, "", "", -1, -1, "", -1, -1, {}, {}, 0.0, 0.0,
                 "", false, false, w.waiver_id,
                 "waiver '" + w.waiver_id + "' expired on " + w.expires_utc});
        } else {
            entry.valid = true;
            entry.status = "unused";
            active_waivers.push_back({w, report.waiver_audit.size()});
        }
        report.waiver_audit.push_back(std::move(entry));
    }

    auto is_rule_globally_excluded = [&](std::string_view rid) -> bool {
        for (const auto& ex : options.exclusions) {
            if (ex.rule_id == rid && ex.cell.empty() && !ex.region_dbu.has_value()) return true;
        }
        return false;
    };

    auto is_finding_excluded = [&](const DrcFinding& f) -> bool {
        for (const auto& ex : options.exclusions) {
            if (!ex.rule_id.empty() && ex.rule_id != f.deck_rule_id) continue;
            if (!ex.cell.empty() && ex.cell != f.cell) continue;
            if (ex.region_dbu.has_value() && !ex.region_dbu->intersects(f.witness_dbu)) continue;
            return true;
        }
        return false;
    };

    // 6. Execute every rule in the deck
    const std::int64_t dbu = flat.dbu_per_um;
    const double inv_dbu = 1.0 / static_cast<double>(dbu);
    std::vector<DrcFinding> geometric_findings;

    auto record_unmapped_rule = [&](RuleCoverageEntry& cov, const DrcRule& rule, std::string msg) {
        cov.supported = false;
        cov.status = "unsupported";
        ++report.rules_unsupported;
        --report.rules_supported;
        report.has_unsupported_rules = true;
        report.findings.push_back(
            make_diag(FindingCode::UnsupportedRule, std::move(msg), rule.id, top_name,
                      rule.rule_class, rule.layer));
        report.rule_coverage.push_back(std::move(cov));
    };

    for (const auto& rule : deck.rules) {
        RuleCoverageEntry cov;
        cov.deck_rule_id = rule.id;
        cov.rule_class = rule.rule_class;
        cov.requires_final_fill = rule.requires_final_fill;

        if (is_rule_globally_excluded(rule.id)) {
            cov.supported = (rule.rule_class != RuleClass::Unsupported);
            cov.excluded = true;
            cov.checked = false;
            cov.status = "excluded";
            ++report.rules_excluded;
            if (cov.supported) ++report.rules_supported;
            report.rule_coverage.push_back(std::move(cov));
            continue;
        }

        if (rule.rule_class == RuleClass::Unsupported) {
            cov.supported = false;
            cov.checked = false;
            cov.status = "unsupported";
            ++report.rules_unsupported;
            if (rule.required) {
                report.has_unsupported_rules = true;
                report.findings.push_back(make_diag(
                    FindingCode::UnsupportedRule,
                    "required deck rule '" + rule.id + "' uses unsupported construct '" +
                        rule.unsupported_token + "' (fail-closed qualification block)",
                    rule.id, top_name, RuleClass::Unsupported, rule.layer));
            }
            report.rule_coverage.push_back(std::move(cov));
            continue;
        }

        ++report.rules_supported;
        std::vector<DrcFinding> rule_findings;
        const std::int64_t limit_dbu = static_cast<std::int64_t>(std::llround(rule.value_um * dbu));

        if (rule.rule_class == RuleClass::MinWidth ||
            (rule.rule_class == RuleClass::WellLatchup &&
             rule.well_kind == WellLatchupKind::WellMinWidth)) {
            LayerKey lk{};
            if (!resolve_layer(rule.layer, lk)) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped layer '" +
                                         rule.layer + "'");
                continue;
            }
            const auto& slabs = get_slabs(lk);
            const FindingCode fc = (rule.rule_class == RuleClass::MinWidth)
                                       ? FindingCode::MinWidth
                                       : FindingCode::WellLatchup;
            for (const auto& strip : slabs.y_strips) {
                for (const auto& iv : strip.intervals) {
                    const std::int64_t w = iv.hi - iv.lo;
                    if (w < limit_dbu) {
                        const DbuBox wb{iv.lo, strip.c1, iv.hi, strip.c2};
                        const double m_um = static_cast<double>(w) * inv_dbu;
                        rule_findings.push_back(
                            {fc, FindingSeverity::Error, rule.id, rule.rule_class, iv.cell,
                             iv.instance_path, rule.layer, lk.first, lk.second, "", -1, -1, wb,
                             dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um", false, false, "",
                             rule.id + ": " + rule.layer + " width " + json_double(m_um) +
                                 " um < min " + json_double(rule.value_um) + " um"});
                    }
                }
            }
            for (const auto& strip : slabs.x_strips) {
                for (const auto& iv : strip.intervals) {
                    const std::int64_t h = iv.hi - iv.lo;
                    if (h < limit_dbu) {
                        const DbuBox wb{strip.c1, iv.lo, strip.c2, iv.hi};
                        const double m_um = static_cast<double>(h) * inv_dbu;
                        rule_findings.push_back(
                            {fc, FindingSeverity::Error, rule.id, rule.rule_class, iv.cell,
                             iv.instance_path, rule.layer, lk.first, lk.second, "", -1, -1, wb,
                             dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um", false, false, "",
                             rule.id + ": " + rule.layer + " width " + json_double(m_um) +
                                 " um < min " + json_double(rule.value_um) + " um"});
                    }
                }
            }
            coalesce_findings(rule_findings, dbu, /*keep_min_measured=*/true);
        } else if (rule.rule_class == RuleClass::MinSpacing ||
                   (rule.rule_class == RuleClass::WellLatchup &&
                    rule.well_kind == WellLatchupKind::WellSpacing)) {
            LayerKey lk{};
            if (!resolve_layer(rule.layer, lk)) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped layer '" +
                                         rule.layer + "'");
                continue;
            }
            const auto& slabs = get_slabs(lk);
            const FindingCode fc = (rule.rule_class == RuleClass::MinSpacing)
                                       ? FindingCode::MinSpacing
                                       : FindingCode::WellLatchup;
            for (const auto& strip : slabs.y_strips) {
                for (std::size_t i = 0; i + 1 < strip.intervals.size(); ++i) {
                    const auto& a = strip.intervals[i];
                    const auto& b = strip.intervals[i + 1];
                    const std::int64_t gap = b.lo - a.hi;
                    if (gap > 0 && gap < limit_dbu) {
                        const DbuBox wb{a.hi, strip.c1, b.lo, strip.c2};
                        const double m_um = static_cast<double>(gap) * inv_dbu;
                        const std::string c = (a.cell == b.cell) ? a.cell : top_name;
                        rule_findings.push_back(
                            {fc, FindingSeverity::Error, rule.id, rule.rule_class, c,
                             a.instance_path, rule.layer, lk.first, lk.second, "", -1, -1, wb,
                             dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um", false, false, "",
                             rule.id + ": " + rule.layer + " spacing " + json_double(m_um) +
                                 " um < min " + json_double(rule.value_um) + " um"});
                    }
                }
            }
            for (const auto& strip : slabs.x_strips) {
                for (std::size_t i = 0; i + 1 < strip.intervals.size(); ++i) {
                    const auto& a = strip.intervals[i];
                    const auto& b = strip.intervals[i + 1];
                    const std::int64_t gap = b.lo - a.hi;
                    if (gap > 0 && gap < limit_dbu) {
                        const DbuBox wb{strip.c1, a.hi, strip.c2, b.lo};
                        const double m_um = static_cast<double>(gap) * inv_dbu;
                        const std::string c = (a.cell == b.cell) ? a.cell : top_name;
                        rule_findings.push_back(
                            {fc, FindingSeverity::Error, rule.id, rule.rule_class, c,
                             a.instance_path, rule.layer, lk.first, lk.second, "", -1, -1, wb,
                             dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um", false, false, "",
                             rule.id + ": " + rule.layer + " spacing " + json_double(m_um) +
                                 " um < min " + json_double(rule.value_um) + " um"});
                    }
                }
            }
            const auto& y_slabs = slabs.y_slabs;
            if (y_slabs.size() >= 2) {
                const auto comps = connected_components(y_slabs);
                for (std::size_t i = 0; i < y_slabs.size(); ++i) {
                    for (std::size_t j = i + 1; j < y_slabs.size(); ++j) {
                        if (comps[i] == comps[j]) continue;
                        const auto& a = y_slabs[i].box;
                        const auto& b = y_slabs[j].box;
                        const bool sep_x = (a.x2 < b.x1 || b.x2 < a.x1);
                        const bool sep_y = (a.y2 < b.y1 || b.y2 < a.y1);
                        if (!sep_x || !sep_y) continue;
                        const double dist = rect_euclidean_distance_dbu(a, b);
                        if (dist > 0.0 && dist < static_cast<double>(limit_dbu) - 1e-9) {
                            const DbuBox wb = spacing_witness_box(a, b);
                            const double m_um = dist * inv_dbu;
                            const std::string c =
                                (y_slabs[i].cell == y_slabs[j].cell) ? y_slabs[i].cell : top_name;
                            rule_findings.push_back(
                                {fc, FindingSeverity::Error, rule.id, rule.rule_class, c,
                                 y_slabs[i].instance_path, rule.layer, lk.first, lk.second, "",
                                 -1, -1, wb, dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um",
                                 false, false, "",
                                 rule.id + ": " + rule.layer + " diagonal spacing " +
                                     json_double(m_um) + " um < min " +
                                     json_double(rule.value_um) + " um"});
                        }
                    }
                }
            }
            coalesce_findings(rule_findings, dbu, /*keep_min_measured=*/true);
        } else if (rule.rule_class == RuleClass::MinSpacingCross) {
            LayerKey lk1{}, lk2{};
            if (!resolve_layer(rule.layer, lk1) || !resolve_layer(rule.secondary_layer, lk2)) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped layer(s)");
                continue;
            }
            const auto& sa = get_slabs(lk1).y_slabs;
            const auto& sb = get_slabs(lk2).y_slabs;
            for (const auto& ra : sa) {
                for (const auto& rb : sb) {
                    const double dist = rect_euclidean_distance_dbu(ra.box, rb.box);
                    if (rule.allow_overlap && dist <= 1e-9) continue;
                    if (dist < static_cast<double>(limit_dbu) - 1e-9) {
                        const DbuBox wb = spacing_witness_box(ra.box, rb.box);
                        const double m_um = dist * inv_dbu;
                        const std::string c = (ra.cell == rb.cell) ? ra.cell : top_name;
                        rule_findings.push_back(
                            {FindingCode::MinSpacingCross, FindingSeverity::Error, rule.id,
                             rule.rule_class, c, ra.instance_path, rule.layer, lk1.first,
                             lk1.second, rule.secondary_layer, lk2.first, lk2.second, wb,
                             dbu_box_to_um(wb, dbu), m_um, rule.value_um, "um", false, false, "",
                             rule.id + ": " + rule.layer + "-to-" + rule.secondary_layer +
                                 " spacing " + json_double(m_um) + " um < min " +
                                 json_double(rule.value_um) + " um"});
                    }
                }
            }
            coalesce_findings(rule_findings, dbu, /*keep_min_measured=*/true);
        } else if (rule.rule_class == RuleClass::Enclosure) {
            LayerKey lk_out{}, lk_in{};
            if (!resolve_layer(rule.layer, lk_out) || !resolve_layer(rule.secondary_layer, lk_in)) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped enclosure layer(s)");
                continue;
            }
            const auto& outer_slabs = get_slabs(lk_out);
            const auto& inner_slabs = get_slabs(lk_in);
            for (const auto& inner : inner_slabs.y_slabs) {
                const __int128 ov = area_intersect_box(inner.box, outer_slabs);
                if (ov == 0) {
                    if (rule.only_overlapping) continue;
                    rule_findings.push_back(
                        {FindingCode::Enclosure, FindingSeverity::Error, rule.id, rule.rule_class,
                         inner.cell, inner.instance_path, rule.layer, lk_out.first, lk_out.second,
                         rule.secondary_layer, lk_in.first, lk_in.second, inner.box,
                         dbu_box_to_um(inner.box, dbu), 0.0, rule.value_um, "um", false, false, "",
                         rule.id + ": " + rule.secondary_layer + " not enclosed by " + rule.layer +
                             " (measured 0 um < min " + json_double(rule.value_um) + " um)"});
                    continue;
                }
                const DbuBox req{inner.box.x1 - limit_dbu, inner.box.y1 - limit_dbu,
                                 inner.box.x2 + limit_dbu, inner.box.y2 + limit_dbu};
                if (area_intersect_box(req, outer_slabs) < box_area(req)) {
                    std::int64_t min_m = limit_dbu;
                    if (ov < box_area(inner.box)) {
                        min_m = 0;
                    } else {
                        for (int side = 0; side < 4; ++side) {
                            min_m = std::min(min_m, measure_enclosure_margin_dbu(
                                                        inner.box, side, limit_dbu, outer_slabs));
                        }
                    }
                    const double m_um = static_cast<double>(min_m) * inv_dbu;
                    rule_findings.push_back(
                        {FindingCode::Enclosure, FindingSeverity::Error, rule.id, rule.rule_class,
                         inner.cell, inner.instance_path, rule.layer, lk_out.first, lk_out.second,
                         rule.secondary_layer, lk_in.first, lk_in.second, inner.box,
                         dbu_box_to_um(inner.box, dbu), m_um, rule.value_um, "um", false, false, "",
                         rule.id + ": " + rule.layer + " enclosure of " + rule.secondary_layer +
                             " is " + json_double(m_um) + " um < min " +
                             json_double(rule.value_um) + " um"});
                }
            }
            coalesce_findings(rule_findings, dbu, /*keep_min_measured=*/true);
        } else if (rule.rule_class == RuleClass::GateExtension) {
            LayerKey lk_poly{}, lk_act{};
            if (!resolve_layer(rule.layer, lk_poly) ||
                !resolve_layer(rule.secondary_layer, lk_act)) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped gate/active layer(s)");
                continue;
            }
            const auto& poly_slabs = get_slabs(lk_poly);
            const auto& act_slabs = get_slabs(lk_act);
            const auto raw_gates = intersect_slabs(poly_slabs, act_slabs);
            const auto gcomps = connected_components(raw_gates);
            std::map<std::size_t, FlatRect> merged_gates;
            for (std::size_t i = 0; i < raw_gates.size(); ++i) {
                auto it = merged_gates.find(gcomps[i]);
                if (it == merged_gates.end()) {
                    merged_gates.emplace(gcomps[i], raw_gates[i]);
                } else {
                    it->second.box.x1 = std::min(it->second.box.x1, raw_gates[i].box.x1);
                    it->second.box.y1 = std::min(it->second.box.y1, raw_gates[i].box.y1);
                    it->second.box.x2 = std::max(it->second.box.x2, raw_gates[i].box.x2);
                    it->second.box.y2 = std::max(it->second.box.y2, raw_gates[i].box.y2);
                }
            }
            for (const auto& [_, gate] : merged_gates) {
                const DbuBox& g = gate.box;
                const DbuBox probes[4] = {
                    {g.x1 - 1, g.y1, g.x1, g.y2},
                    {g.x2, g.y1, g.x2 + 1, g.y2},
                    {g.x1, g.y1 - 1, g.x2, g.y1},
                    {g.x1, g.y2, g.x2, g.y2 + 1},
                };
                std::int64_t worst_ext = limit_dbu;
                bool violated = false;
                for (int side = 0; side < 4; ++side) {
                    if (area_intersect_box(probes[side], act_slabs) > 0) continue;
                    const std::int64_t ext =
                        measure_enclosure_margin_dbu(g, side, limit_dbu, poly_slabs);
                    if (ext < limit_dbu) {
                        violated = true;
                        worst_ext = std::min(worst_ext, ext);
                    }
                }
                if (violated) {
                    const double m_um = static_cast<double>(worst_ext) * inv_dbu;
                    rule_findings.push_back(
                        {FindingCode::GateExtension, FindingSeverity::Error, rule.id,
                         rule.rule_class, gate.cell, gate.instance_path, rule.layer, lk_poly.first,
                         lk_poly.second, rule.secondary_layer, lk_act.first, lk_act.second, g,
                         dbu_box_to_um(g, dbu), m_um, rule.value_um, "um", false, false, "",
                         rule.id + ": " + rule.layer + " gate endcap extension past " +
                             rule.secondary_layer + " is " + json_double(m_um) + " um < min " +
                             json_double(rule.value_um) + " um"});
                }
            }
        } else if (rule.rule_class == RuleClass::WellLatchup &&
                   rule.well_kind == WellLatchupKind::WellTapDistance) {
            LayerKey lk_act{}, lk_tap{}, lk_well{};
            const bool has_well = !rule.layer.empty() && to_lower_ascii(rule.layer) != "substrate" &&
                                  to_lower_ascii(rule.layer) != "psub";
            if (!resolve_layer(rule.secondary_layer, lk_act) ||
                !resolve_layer(rule.tertiary_layer, lk_tap) ||
                (has_well && !resolve_layer(rule.layer, lk_well))) {
                record_unmapped_rule(cov, rule,
                                     "rule '" + rule.id + "' references unmapped well/active/tap layer(s)");
                continue;
            }
            const auto& act_slabs = get_slabs(lk_act).y_slabs;
            const auto& tap_slabs = get_slabs(lk_tap).y_slabs;
            const SlabLayer* well_ptr = has_well ? &get_slabs(lk_well) : nullptr;

            const auto acomps = connected_components(act_slabs);
            std::map<std::size_t, FlatRect> act_islands;
            for (std::size_t i = 0; i < act_slabs.size(); ++i) {
                if (well_ptr != nullptr && area_intersect_box(act_slabs[i].box, *well_ptr) == 0) {
                    continue;
                }
                auto it = act_islands.find(acomps[i]);
                if (it == act_islands.end()) {
                    act_islands.emplace(acomps[i], act_slabs[i]);
                } else {
                    it->second.box.x1 = std::min(it->second.box.x1, act_slabs[i].box.x1);
                    it->second.box.y1 = std::min(it->second.box.y1, act_slabs[i].box.y1);
                    it->second.box.x2 = std::max(it->second.box.x2, act_slabs[i].box.x2);
                    it->second.box.y2 = std::max(it->second.box.y2, act_slabs[i].box.y2);
                }
            }

            std::vector<DbuBox> valid_taps;
            for (const auto& t : tap_slabs) {
                if (well_ptr == nullptr || area_intersect_box(t.box, *well_ptr) > 0) {
                    valid_taps.push_back(t.box);
                }
            }

            for (const auto& [_, island] : act_islands) {
                double best_dist = std::numeric_limits<double>::infinity();
                for (const auto& tb : valid_taps) {
                    best_dist = std::min(best_dist, rect_euclidean_distance_dbu(island.box, tb));
                }
                if (!std::isfinite(best_dist) ||
                    best_dist > static_cast<double>(limit_dbu) + 1e-9) {
                    const double m_um =
                        std::isfinite(best_dist) ? (best_dist * inv_dbu) : -1.0;
                    const std::string msg =
                        std::isfinite(best_dist)
                            ? (rule.id + ": latch-up well tap distance " + json_double(m_um) +
                               " um > max " + json_double(rule.value_um) + " um")
                            : (rule.id + ": latch-up missing well/substrate tap on " +
                               rule.tertiary_layer + " (max " + json_double(rule.value_um) + " um)");
                    rule_findings.push_back(
                        {FindingCode::WellLatchup, FindingSeverity::Error, rule.id,
                         rule.rule_class, island.cell, island.instance_path,
                         has_well ? rule.layer : rule.secondary_layer,
                         has_well ? lk_well.first : lk_act.first,
                         has_well ? lk_well.second : lk_act.second, rule.tertiary_layer,
                         lk_tap.first, lk_tap.second, island.box, dbu_box_to_um(island.box, dbu),
                         m_um, rule.value_um, "um", false, false, "", msg});
                }
            }
        } else if (rule.rule_class == RuleClass::Density) {
            LayerKey lk{};
            if (!resolve_layer(rule.layer, lk)) {
                record_unmapped_rule(cov, rule,
                                     "density rule '" + rule.id + "' references unmapped layer '" +
                                         rule.layer + "'");
                continue;
            }
            if (flat.has_shapes && flat.overall_bbox.non_empty()) {
                const auto& slabs = get_slabs(lk);
                const std::int64_t win_dbu =
                    std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(rule.window_um * dbu)));
                const std::int64_t step_dbu =
                    std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(rule.step_um * dbu)));

                auto build_spans = [](std::int64_t lo, std::int64_t hi, std::int64_t w,
                                      std::int64_t st) {
                    std::vector<std::pair<std::int64_t, std::int64_t>> spans;
                    if (hi - lo <= w) {
                        spans.emplace_back(lo, hi);
                        return spans;
                    }
                    for (std::int64_t p = lo; p + w <= hi; p += st) {
                        spans.emplace_back(p, p + w);
                    }
                    if (spans.empty() || spans.back().second < hi) {
                        spans.emplace_back(hi - w, hi);
                    }
                    return spans;
                };

                const auto x_spans =
                    build_spans(flat.overall_bbox.x1, flat.overall_bbox.x2, win_dbu, step_dbu);
                const auto y_spans =
                    build_spans(flat.overall_bbox.y1, flat.overall_bbox.y2, win_dbu, step_dbu);

                for (const auto& [wy1, wy2] : y_spans) {
                    for (const auto& [wx1, wx2] : x_spans) {
                        const DbuBox wb{wx1, wy1, wx2, wy2};
                        const __int128 wa = box_area(wb);
                        if (wa <= 0) continue;
                        const __int128 cov_area = area_intersect_box(wb, slabs);
                        const double pct =
                            100.0 * static_cast<double>(cov_area) / static_cast<double>(wa);
                        if (pct < rule.min_density_pct - 1e-9 ||
                            pct > rule.max_density_pct + 1e-9) {
                            const bool low = (pct < rule.min_density_pct - 1e-9);
                            const double lim = low ? rule.min_density_pct : rule.max_density_pct;
                            std::string msg =
                                rule.id + ": " + rule.layer + " density " + json_double(pct) +
                                "% " + (low ? "< min " : "> max ") + json_double(lim) + "%";
                            if (rule.requires_final_fill) msg += " (requires final metal/poly fill)";
                            rule_findings.push_back(
                                {FindingCode::Density, FindingSeverity::Error, rule.id,
                                 rule.rule_class, top_name, top_name, rule.layer, lk.first,
                                 lk.second, "", -1, -1, wb, dbu_box_to_um(wb, dbu), pct, lim,
                                 "pct", rule.requires_final_fill, false, "", msg});
                        }
                    }
                }
            }
        } else if (rule.rule_class == RuleClass::Antenna) {
            LayerKey lk_met{}, lk_gate{}, lk_cont{}, lk_act{}, lk_diode{};
            const bool has_act = !rule.tertiary_layer.empty() &&
                                 to_lower_ascii(rule.tertiary_layer) != "none";
            const bool has_diode = !rule.diode_layer.empty();
            bool ok_layers = resolve_layer(rule.layer, lk_met) &&
                             resolve_layer(rule.secondary_layer, lk_gate) &&
                             resolve_layer(rule.contact_layer, lk_cont) &&
                             (!has_act || resolve_layer(rule.tertiary_layer, lk_act)) &&
                             (!has_diode || resolve_layer(rule.diode_layer, lk_diode));
            std::vector<LayerKey> cum_metals;
            std::vector<LayerKey> cum_vias;
            for (const auto& ml : rule.cumulative_metal_layers) {
                LayerKey k{};
                if (!resolve_layer(ml, k)) ok_layers = false;
                else cum_metals.push_back(k);
            }
            for (const auto& vl : rule.cumulative_via_layers) {
                LayerKey k{};
                if (!resolve_layer(vl, k)) ok_layers = false;
                else cum_vias.push_back(k);
            }
            if (!ok_layers) {
                record_unmapped_rule(cov, rule,
                                     "antenna rule '" + rule.id + "' references unmapped layer(s)");
                continue;
            }

            // Build unified stack-aware connectivity graph:
            //   level 0: Poly (+ GateOxide, Diode)
            //   level 1..K: cumulative_metal_layers (bottom to top), level K+1: TargetMetal
            //   contact_layer bridges level 0 <-> 1; cumulative_via_layers[i] bridges level (i+1) <-> (i+2).
            enum class NodeKind { TargetMetal, CumMetal, ViaBridge, Poly, GateOxide, Diode };
            struct AntNode {
                NodeKind kind;
                FlatRect rect;
                int level = 0;      // metal/poly stack level
                int bridge_lo = -1; // for ViaBridge: connects bridge_lo <-> bridge_hi
                int bridge_hi = -1;
            };
            std::vector<AntNode> nodes;
            const int target_level = static_cast<int>(cum_metals.size()) + 1;
            for (const auto& r : get_slabs(lk_met).y_slabs) {
                nodes.push_back({NodeKind::TargetMetal, r, target_level, -1, -1});
            }
            for (std::size_t ci = 0; ci < cum_metals.size(); ++ci) {
                const int lv = static_cast<int>(ci) + 1;
                for (const auto& r : get_slabs(cum_metals[ci]).y_slabs) {
                    nodes.push_back({NodeKind::CumMetal, r, lv, -1, -1});
                }
            }
            for (const auto& r : get_slabs(lk_cont).y_slabs) {
                nodes.push_back({NodeKind::ViaBridge, r, -1, 0, 1});
            }
            for (std::size_t vi = 0; vi < cum_vias.size(); ++vi) {
                const int lo = static_cast<int>(vi) + 1;
                const int hi = std::min(lo + 1, target_level);
                for (const auto& r : get_slabs(cum_vias[vi]).y_slabs) {
                    nodes.push_back({NodeKind::ViaBridge, r, -1, lo, hi});
                }
            }
            for (const auto& r : get_slabs(lk_gate).y_slabs) {
                nodes.push_back({NodeKind::Poly, r, 0, -1, -1});
            }

            const std::vector<FlatRect> gate_ox =
                has_act ? intersect_slabs(get_slabs(lk_gate), get_slabs(lk_act))
                        : get_slabs(lk_gate).y_slabs;
            for (const auto& r : gate_ox) {
                nodes.push_back({NodeKind::GateOxide, r, 0, -1, -1});
            }
            if (has_diode) {
                for (const auto& r : get_slabs(lk_diode).y_slabs) {
                    nodes.push_back({NodeKind::Diode, r, 0, -1, -1});
                }
            }

            DisjointSet dsu(nodes.size());
            auto can_connect = [](const AntNode& a, const AntNode& b) -> bool {
                if (a.kind == b.kind && a.kind != NodeKind::ViaBridge && a.level == b.level) {
                    return true;
                }
                if (a.kind == NodeKind::ViaBridge || b.kind == NodeKind::ViaBridge) {
                    const AntNode& v = (a.kind == NodeKind::ViaBridge) ? a : b;
                    const AntNode& o = (a.kind == NodeKind::ViaBridge) ? b : a;
                    if (o.kind == NodeKind::ViaBridge || o.kind == NodeKind::GateOxide) return false;
                    return o.level == v.bridge_lo || o.level == v.bridge_hi;
                }
                if ((a.kind == NodeKind::Poly && b.kind == NodeKind::GateOxide) ||
                    (b.kind == NodeKind::Poly && a.kind == NodeKind::GateOxide)) {
                    return true;
                }
                return false;
            };
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                for (std::size_t j = i + 1; j < nodes.size(); ++j) {
                    if (can_connect(nodes[i], nodes[j]) &&
                        nodes[i].rect.box.intersects(nodes[j].rect.box)) {
                        dsu.unite(i, j);
                    }
                }
            }

            struct IslandStats {
                __int128 metal_area = 0;
                __int128 gate_area = 0;
                bool has_target_metal = false;
                bool has_diode = false;
                bool has_box = false;
                DbuBox bbox;
                std::string cell;
                std::string instance_path;
            };
            std::map<std::size_t, IslandStats> islands;
            for (std::size_t i = 0; i < nodes.size(); ++i) {
                const std::size_t root = dsu.find(i);
                auto& st = islands[root];
                const auto& nd = nodes[i];
                if (nd.kind == NodeKind::TargetMetal || nd.kind == NodeKind::CumMetal) {
                    st.metal_area += box_area(nd.rect.box);
                    if (nd.kind == NodeKind::TargetMetal) {
                        st.has_target_metal = true;
                        if (!st.has_box) {
                            st.bbox = nd.rect.box;
                            st.has_box = true;
                            st.cell = nd.rect.cell;
                            st.instance_path = nd.rect.instance_path;
                        } else {
                            st.bbox.x1 = std::min(st.bbox.x1, nd.rect.box.x1);
                            st.bbox.y1 = std::min(st.bbox.y1, nd.rect.box.y1);
                            st.bbox.x2 = std::max(st.bbox.x2, nd.rect.box.x2);
                            st.bbox.y2 = std::max(st.bbox.y2, nd.rect.box.y2);
                            if (st.cell != nd.rect.cell) st.cell = top_name;
                        }
                    }
                } else if (nd.kind == NodeKind::GateOxide) {
                    st.gate_area += box_area(nd.rect.box);
                } else if (nd.kind == NodeKind::Diode) {
                    st.has_diode = true;
                }
            }

            for (const auto& [_, st] : islands) {
                if (!st.has_target_metal || st.gate_area <= 0 || st.has_diode) continue;
                const double ratio =
                    static_cast<double>(st.metal_area) / static_cast<double>(st.gate_area);
                if (ratio > rule.max_antenna_ratio + 1e-9) {
                    rule_findings.push_back(
                        {FindingCode::Antenna, FindingSeverity::Error, rule.id, rule.rule_class,
                         st.cell, st.instance_path, rule.layer, lk_met.first, lk_met.second,
                         rule.secondary_layer, lk_gate.first, lk_gate.second, st.bbox,
                         dbu_box_to_um(st.bbox, dbu), ratio, rule.max_antenna_ratio, "ratio",
                         false, false, "",
                         rule.id + ": " + rule.layer + " antenna ratio " + json_double(ratio) +
                             " > max " + json_double(rule.max_antenna_ratio)});
                }
            }
        }

        cov.checked = true;
        ++report.rules_checked;

        // Deterministic sort of rule_findings before exclusion & waiver matching
        std::sort(rule_findings.begin(), rule_findings.end(),
                  [](const DrcFinding& a, const DrcFinding& b) {
                      return std::tie(a.cell, a.witness_dbu.x1, a.witness_dbu.y1,
                                      a.witness_dbu.x2, a.witness_dbu.y2, a.gds_layer) <
                             std::tie(b.cell, b.witness_dbu.x1, b.witness_dbu.y1,
                                      b.witness_dbu.x2, b.witness_dbu.y2, b.gds_layer);
                  });

        for (auto& f : rule_findings) {
            if (is_finding_excluded(f)) continue;
            ++report.total_raw_violations;
            ++cov.violation_count;

            // Check approved, unexpired waivers
            bool matched_waiver = false;
            for (const auto& aw : active_waivers) {
                const auto& ws = aw.spec;
                if (ws.rule_id != f.deck_rule_id) continue;
                if (ws.cell != f.cell) continue;
                if (ws.gds_layer.has_value() && *ws.gds_layer != f.gds_layer) continue;
                if (ws.gds_datatype.has_value() && *ws.gds_datatype != f.gds_datatype) continue;
                if (ws.witness_dbu.has_value() && !ws.witness_dbu->intersects(f.witness_dbu)) {
                    continue;
                }
                f.waived = true;
                f.waiver_id = ws.waiver_id;
                report.waived_findings.push_back(f);
                auto& ae = report.waiver_audit[aw.audit_index];
                ++ae.matched_finding_count;
                ae.status = "applied";
                ++cov.waived_count;
                matched_waiver = true;
                break;
            }
            if (!matched_waiver) {
                geometric_findings.push_back(std::move(f));
            }
        }

        if (cov.violation_count == 0) cov.status = "pass";
        else if (cov.waived_count == cov.violation_count) cov.status = "waived";
        else cov.status = "fail";
        report.rule_coverage.push_back(std::move(cov));
    }

    // 7. Apply optional findings cap (FAIL-CLOSED: capped report blocks qualification!)
    if (options.max_findings > 0 && geometric_findings.size() > options.max_findings) {
        const std::size_t total_unwaived = geometric_findings.size();
        geometric_findings.resize(options.max_findings);
        report.report_capped = true;
        report.findings.push_back(
            {FindingCode::ReportCapped, FindingSeverity::Error, "", RuleClass::Unsupported,
             top_name, "", "", -1, -1, "", -1, -1, {}, {},
             static_cast<double>(total_unwaived), static_cast<double>(options.max_findings),
             "count", false, false, "",
             "DRC report capped at " + std::to_string(options.max_findings) + " findings (" +
                 std::to_string(total_unwaived) +
                 " unwaived violations found); capped reports cannot qualify layout"});
    }

    for (auto& gf : geometric_findings) report.findings.push_back(std::move(gf));
    report.run_complete = true;
    finalize_report(report, options);
    return report;
}

DrcReport run_ic_drc_file(const std::filesystem::path& stream_path,
                          const DrcDeck& deck,
                          const DrcOptions& options,
                          const kr::pdk::PdkRegistry* registry) {
    std::string bytes;
    std::string err;
    if (!read_file_bytes(stream_path, kr::ic_stream::kMaxStreamBytes, bytes, err)) {
        DrcReport report;
        report.deck_name = deck.name;
        report.deck_version = deck.version;
        report.deck_sha256 = compute_deck_sha256(deck);
        report.pdk_id = deck.pdk_id;
        report.rules_total = deck.rules.size();
        report.run_complete = false;
        report.stream_binding_verified = false;
        report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "", err});
        finalize_report(report, options);
        return report;
    }
    DrcOptions opts = options;
    if (!opts.expected_format.has_value()) {
        opts.expected_format = kr::ic_stream::detect_stream_format(bytes, stream_path);
    }
    auto report = run_ic_drc_bytes(bytes, deck, opts, registry);
    if (report.downstream_audit.stream_path.empty()) {
        report.downstream_audit.stream_path = stream_path.filename().string();
        report.downstream_audit.envelope_sha256.clear();
        const std::string env_json =
            kr::ic_stream::serialize_downstream_audit_json(report.downstream_audit);
        const auto ep = kr::ic_stream::parse_downstream_audit_json(env_json);
        if (ep.ok) report.downstream_audit = ep.envelope;
        report.report_sha256 =
            kr::input_sha256(serialize_report_payload(report, /*include_self_hash=*/false));
    }
    return report;
}

DrcReport run_ic_drc_with_pdk(std::string_view stream_bytes,
                              const kr::pdk::PdkRegistry& registry,
                              std::string_view pdk_id,
                              const DrcOptions& options,
                              std::string_view deck_name_override) {
    const auto pdk_opt = registry.find(pdk_id);
    if (!pdk_opt.has_value() || !pdk_opt->validation.valid) {
        DrcReport report;
        report.pdk_id = std::string(pdk_id);
        report.stream_sha256 = kr::input_sha256(stream_bytes);
        report.stream_bytes = stream_bytes.size();
        report.run_complete = false;
        report.stream_binding_verified = false;
        report.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "PDK '" + std::string(pdk_id) + "' not registered or invalid"});
        finalize_report(report, options);
        return report;
    }

    const auto& manifest = pdk_opt->validation.manifest;
    const kr::pdk::RuleDeckSpec* selected = nullptr;
    for (const auto& rd : manifest.rule_decks) {
        if (rd.kind != kr::pdk::RuleDeckKind::Drc) continue;
        if (!deck_name_override.empty() && rd.name != deck_name_override) continue;
        selected = &rd;
        break;
    }
    if (selected == nullptr) {
        DrcReport report;
        report.pdk_id = manifest.identity.pdk_id;
        report.pdk_fingerprint_sha256 = pdk_opt->validation.kit_fingerprint_sha256;
        report.stream_sha256 = kr::input_sha256(stream_bytes);
        report.stream_bytes = stream_bytes.size();
        report.run_complete = false;
        report.stream_binding_verified = true;
        report.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "PDK manifest defines no matching DRC rule deck"});
        finalize_report(report, options);
        return report;
    }

    const kr::pdk::PdkAsset* deck_asset = nullptr;
    for (const auto& a : manifest.assets) {
        if (a.id == selected->asset_id) {
            deck_asset = &a;
            break;
        }
    }
    if (deck_asset == nullptr) {
        DrcReport report;
        report.pdk_id = manifest.identity.pdk_id;
        report.pdk_fingerprint_sha256 = pdk_opt->validation.kit_fingerprint_sha256;
        report.stream_sha256 = kr::input_sha256(stream_bytes);
        report.stream_bytes = stream_bytes.size();
        report.run_complete = false;
        report.stream_binding_verified = true;
        report.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "DRC rule deck asset '" + selected->asset_id + "' not found"});
        finalize_report(report, options);
        return report;
    }

    const std::filesystem::path deck_path =
        pdk_opt->manifest_path.parent_path() / deck_asset->relative_path;
    auto parsed = read_drc_deck_file(deck_path);
    if (!parsed.ok) {
        DrcReport report;
        report.pdk_id = manifest.identity.pdk_id;
        report.pdk_fingerprint_sha256 = pdk_opt->validation.kit_fingerprint_sha256;
        report.stream_sha256 = kr::input_sha256(stream_bytes);
        report.stream_bytes = stream_bytes.size();
        report.run_complete = false;
        report.stream_binding_verified = true;
        report.findings = std::move(parsed.findings);
        finalize_report(report, options);
        return report;
    }

    // Verify deck SHA-256 matches PDK manifest asset digest
    if (!deck_asset->sha256.empty() && parsed.deck.deck_sha256 != deck_asset->sha256) {
        DrcReport report;
        report.pdk_id = manifest.identity.pdk_id;
        report.pdk_fingerprint_sha256 = pdk_opt->validation.kit_fingerprint_sha256;
        report.stream_sha256 = kr::input_sha256(stream_bytes);
        report.stream_bytes = stream_bytes.size();
        report.deck_name = selected->name;
        report.deck_sha256 = parsed.deck.deck_sha256;
        report.run_complete = false;
        report.stream_binding_verified = true;
        report.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "DRC deck SHA-256 disagrees with PDK manifest asset checksum"});
        finalize_report(report, options);
        return report;
    }

    parsed.deck.name = selected->name;
    parsed.deck.version = selected->revision;
    parsed.deck.pdk_id = manifest.identity.pdk_id;
    parsed.deck.metal_stack = selected->metal_stack;
    return run_ic_drc_bytes(stream_bytes, parsed.deck, options, &registry);
}

kr::ic_stream::AuditVerifyResult verify_drc_report_stream_binding(
    const DrcReport& report,
    std::string_view stream_bytes,
    const StreamAuditRecord* expected_stream_audit) {
    auto res = kr::ic_stream::verify_downstream_audit_binding(report.downstream_audit, stream_bytes,
                                                              expected_stream_audit);
    if (!res.valid) return res;
    if (report.stream_sha256 != res.actual_stream_sha256 ||
        report.stream_bytes != stream_bytes.size() ||
        report.downstream_audit.rule_deck_sha256 != report.deck_sha256 ||
        report.downstream_audit.passed != report.qualified) {
        res.valid = false;
        res.findings.push_back({kr::ic_stream::FindingCode::AuditBindingMismatch,
                                kr::ic_stream::FindingSeverity::Error, report.top_cell,
                                "drc_report",
                                "DRC report metadata disagrees with downstream audit envelope or stream bytes"});
    }
    return res;
}

// ---------------------------------------------------------------------------
// DrcReport methods
// ---------------------------------------------------------------------------

bool DrcReport::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const DrcFinding& f) { return f.code == code; });
}

std::string DrcReport::json() const {
    return serialize_report_payload(*this, /*include_self_hash=*/true);
}

// ---------------------------------------------------------------------------
// Standalone offline CLI entrypoint (--ic-drc FILE)
// ---------------------------------------------------------------------------

DrcReport run_ic_drc_job_file(const std::filesystem::path& job_path) {
    DrcReport report;
    std::string text;
    std::string io_err;
    if (!read_file_bytes(job_path, kMaxDeckBytes, text, io_err)) {
        report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "", io_err});
        finalize_report(report, {});
        return report;
    }

    StrictJsonParser parser(text);
    JsonValue root;
    std::string perr;
    if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
        report.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "invalid JSON in DRC job file: " + perr});
        finalize_report(report, {});
        return report;
    }

    std::string schema;
    std::string stream_rel;
    if (!get_req_string(root, "schema", schema) || schema != kDrcJobSchema ||
        !get_req_string(root, "stream_path", stream_rel) || stream_rel.empty() ||
        has_remote_scheme(stream_rel)) {
        report.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "kr.ic-drc-job.v1 requires valid local stream_path"});
        finalize_report(report, {});
        return report;
    }

    const std::filesystem::path base_dir = job_path.parent_path();
    std::string audit_rel, deck_rel, pdk_rel, pdk_id_ovr, fmt_str, exp_sha;
    std::string report_out_rel, downstream_out_rel;
    DrcOptions opts;

    (void)get_opt_string(root, "stream_audit_path", audit_rel);
    (void)get_opt_string(root, "deck_path", deck_rel);
    (void)get_opt_string(root, "pdk_manifest", pdk_rel);
    (void)get_opt_string(root, "pdk_id", pdk_id_ovr);
    (void)get_opt_string(root, "format", fmt_str);
    (void)get_opt_string(root, "expected_stream_sha256", exp_sha);
    (void)get_opt_string(root, "top_cell", opts.top_cell_override);
    (void)get_opt_string(root, "as_of_utc", opts.as_of_utc);
    (void)get_opt_bool(root, "require_drc_stage", opts.require_drc_stage);
    (void)get_opt_bool(root, "simulate_incomplete_run", opts.simulate_incomplete_run);
    (void)get_opt_string(root, "report_output_path", report_out_rel);
    (void)get_opt_string(root, "downstream_audit_output_path", downstream_out_rel);

    for (const auto& p : {audit_rel, deck_rel, pdk_rel, report_out_rel, downstream_out_rel}) {
        if (!p.empty() && has_remote_scheme(p)) {
            report.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "remote URI rejected in DRC job file"});
            finalize_report(report, opts);
            return report;
        }
    }

    if (!fmt_str.empty()) {
        const auto fmt = kr::ic_stream::parse_stream_format(fmt_str);
        if (!fmt.has_value()) {
            report.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "unknown stream format: " + fmt_str});
            finalize_report(report, opts);
            return report;
        }
        opts.expected_format = *fmt;
    }
    if (!exp_sha.empty()) opts.expected_stream_sha256 = exp_sha;

    std::int64_t mf = 0;
    if (get_opt_i64(root, "max_findings", mf) && mf > 0) {
        opts.max_findings = static_cast<std::size_t>(mf);
    }

    if (!audit_rel.empty()) {
        std::string atext, aerr;
        if (!read_file_bytes(base_dir / audit_rel, kMaxDeckBytes, atext, aerr)) {
            report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "", aerr});
            finalize_report(report, opts);
            return report;
        }
        const auto ap = kr::ic_stream::parse_audit_record_json(atext);
        if (!ap.ok) {
            report.findings.push_back({FindingCode::StreamBindingMismatch, FindingSeverity::Error,
                                       "", RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "failed to parse stream_audit_path as kr.ic-stream-audit.v1"});
            finalize_report(report, opts);
            return report;
        }
        opts.expected_stream_audit = ap.record;
    }

    if (const JsonValue* jex = get_field(root, "exclusions")) {
        if (jex->kind == JsonValue::Kind::Array) {
            for (const auto& item : jex->arr_val) {
                if (item.kind != JsonValue::Kind::Object) continue;
                DrcExclusion ex;
                (void)get_opt_string(item, "exclusion_id", ex.exclusion_id);
                (void)get_opt_string(item, "rule_id", ex.rule_id);
                (void)get_opt_string(item, "cell", ex.cell);
                (void)get_opt_string(item, "reason", ex.reason);
                if (const JsonValue* rb = get_field(item, "region_dbu")) {
                    DbuBox b;
                    if (parse_dbu_box_json(*rb, b)) ex.region_dbu = b;
                }
                opts.exclusions.push_back(std::move(ex));
            }
        }
    }

    if (const JsonValue* jw = get_field(root, "waivers")) {
        if (jw->kind == JsonValue::Kind::Array) {
            for (const auto& item : jw->arr_val) {
                if (item.kind != JsonValue::Kind::Object) continue;
                DrcWaiver w;
                (void)get_opt_string(item, "waiver_id", w.waiver_id);
                (void)get_opt_string(item, "rule_id", w.rule_id);
                (void)get_opt_string(item, "cell", w.cell);
                (void)get_opt_string(item, "reason", w.reason);
                (void)get_opt_string(item, "signer", w.signer);
                (void)get_opt_string(item, "provenance", w.provenance);
                (void)get_opt_string(item, "expires_utc", w.expires_utc);
                (void)get_opt_bool(item, "approved", w.approved);
                std::int64_t gl = -1, gd = -1;
                if (get_field(item, "gds_layer") && get_opt_i64(item, "gds_layer", gl) && gl >= 0) {
                    w.gds_layer = static_cast<std::int32_t>(gl);
                }
                if (get_field(item, "gds_datatype") && get_opt_i64(item, "gds_datatype", gd) && gd >= 0) {
                    w.gds_datatype = static_cast<std::int32_t>(gd);
                }
                if (const JsonValue* wb = get_field(item, "witness_dbu")) {
                    DbuBox b;
                    if (parse_dbu_box_json(*wb, b)) w.witness_dbu = b;
                }
                opts.waivers.push_back(std::move(w));
            }
        }
    }

    kr::pdk::PdkRegistry reg;
    const kr::pdk::PdkRegistry* reg_ptr = nullptr;
    std::string registered_pdk_id;
    if (!pdk_rel.empty()) {
        const auto pdk_val = reg.register_pdk(base_dir / pdk_rel);
        if (!pdk_val.valid) {
            report.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "",
                                       "failed to validate local PDK manifest: " + pdk_rel});
            finalize_report(report, opts);
            return report;
        }
        reg_ptr = &reg;
        registered_pdk_id = pdk_val.manifest.identity.pdk_id;
    }

    std::string stream_bytes;
    std::string serr;
    const std::filesystem::path stream_full = base_dir / stream_rel;
    if (!read_file_bytes(stream_full, kr::ic_stream::kMaxStreamBytes, stream_bytes, serr)) {
        report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "", serr});
        finalize_report(report, opts);
        return report;
    }
    if (!opts.expected_format.has_value()) {
        opts.expected_format = kr::ic_stream::detect_stream_format(stream_bytes, stream_full);
    }

    if (!deck_rel.empty()) {
        auto parsed_deck = read_drc_deck_file(base_dir / deck_rel);
        if (!parsed_deck.ok) {
            report.findings = std::move(parsed_deck.findings);
            finalize_report(report, opts);
            return report;
        }
        if (parsed_deck.deck.pdk_id.empty()) {
            parsed_deck.deck.pdk_id = pdk_id_ovr.empty() ? registered_pdk_id : pdk_id_ovr;
        }
        report = run_ic_drc_bytes(stream_bytes, parsed_deck.deck, opts, reg_ptr);
    } else if (reg_ptr != nullptr) {
        const std::string use_pdk = pdk_id_ovr.empty() ? registered_pdk_id : pdk_id_ovr;
        report = run_ic_drc_with_pdk(stream_bytes, *reg_ptr, use_pdk, opts);
    } else {
        report.findings.push_back({FindingCode::DeckInvalid, FindingSeverity::Error, "",
                                   RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                   {}, {}, 0.0, 0.0, "", false, false, "",
                                   "kr.ic-drc-job.v1 requires either deck_path or pdk_manifest"});
        finalize_report(report, opts);
        return report;
    }

    // Set stream_path in downstream audit envelope & recompute hashes cleanly
    if (report.downstream_audit.stream_path.empty()) {
        report.downstream_audit.stream_path = stream_rel;
        report.downstream_audit.envelope_sha256.clear();
        const std::string env_json =
            kr::ic_stream::serialize_downstream_audit_json(report.downstream_audit);
        const auto ep = kr::ic_stream::parse_downstream_audit_json(env_json);
        if (ep.ok) report.downstream_audit = ep.envelope;
        report.report_sha256 =
            kr::input_sha256(serialize_report_payload(report, /*include_self_hash=*/false));
    }

    if (!report_out_rel.empty()) {
        std::string werr;
        if (!kr::ic_stream::write_stream_file(base_dir / report_out_rel, report.json() + "\n",
                                              &werr)) {
            report.qualified = false;
            report.status = QualificationStatus::Blocked;
            report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "", werr});
        }
    }
    if (!downstream_out_rel.empty()) {
        std::string werr;
        if (!kr::ic_stream::write_stream_file(base_dir / downstream_out_rel,
                                              report.downstream_audit.json() + "\n", &werr)) {
            report.qualified = false;
            report.status = QualificationStatus::Blocked;
            report.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                       RuleClass::Unsupported, "", "", "", -1, -1, "", -1, -1,
                                       {}, {}, 0.0, 0.0, "", false, false, "", werr});
        }
    }

    return report;
}

}  // namespace kr::ic_drc
