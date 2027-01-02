// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/analog_ic_layout.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

namespace kr::analog_ic_layout {
namespace {

using kr::detail::JsonValue;
using kr::detail::StrictJsonParser;

struct Mat2 {
    int a = 1;
    int b = 0;
    int c = 0;
    int d = 1;

    bool operator==(const Mat2& o) const = default;
};

Mat2 orientation_matrix(Orientation o) {
    switch (o) {
        case Orientation::R0: return {1, 0, 0, 1};
        case Orientation::R90: return {0, -1, 1, 0};
        case Orientation::R180: return {-1, 0, 0, -1};
        case Orientation::R270: return {0, 1, -1, 0};
        case Orientation::MX: return {1, 0, 0, -1};
        case Orientation::MXR90: return {0, 1, 1, 0};
        case Orientation::MY: return {-1, 0, 0, 1};
        case Orientation::MYR90: return {0, -1, -1, 0};
    }
    return {1, 0, 0, 1};
}

Mat2 mat_mul(Mat2 lhs, Mat2 rhs) {
    return {
        lhs.a * rhs.a + lhs.b * rhs.c,
        lhs.a * rhs.b + lhs.b * rhs.d,
        lhs.c * rhs.a + lhs.d * rhs.c,
        lhs.c * rhs.b + lhs.d * rhs.d,
    };
}

Orientation matrix_to_orientation(Mat2 m) {
    static constexpr std::array<Orientation, 8> kAll = {
        Orientation::R0,   Orientation::R90,  Orientation::R180, Orientation::R270,
        Orientation::MX,   Orientation::MXR90, Orientation::MY,  Orientation::MYR90,
    };
    for (Orientation o : kAll) {
        if (orientation_matrix(o) == m) return o;
    }
    return Orientation::R0;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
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

std::string json_string(std::string_view s) {
    return "\"" + json_escape(s) + "\"";
}

bool has_remote_scheme(std::string_view path) {
    const std::string lower = to_lower_ascii(path);
    return lower.starts_with("http://") || lower.starts_with("https://") ||
           lower.starts_with("ftp://") || lower.starts_with("s3://") ||
           lower.starts_with("file://") || lower.starts_with("ssh://");
}

std::int64_t ceil_to_grid(std::int64_t value, std::int64_t step) {
    if (step <= 1) return value;
    if (value >= 0) {
        return ((value + step - 1) / step) * step;
    }
    return (value / step) * step;
}

std::int64_t ceil_to_even_grid(std::int64_t value, std::int64_t step) {
    const std::int64_t even_step = std::max<std::int64_t>(2, step * 2);
    return ceil_to_grid(value, even_step);
}

std::int64_t nm_to_dbu_snapped(double nm, std::int64_t dbu_per_um, std::int64_t grid_step_dbu) {
    const double raw = nm * static_cast<double>(dbu_per_um) / 1000.0;
    const std::int64_t rounded = static_cast<std::int64_t>(std::llround(raw));
    return snap_to_grid(rounded, grid_step_dbu);
}

std::int64_t expected_pdk_grid_step_dbu(const kr::pdk::GridSpec& grid) {
    if (grid.dbu_per_um <= 0 || grid.manufacturing_grid_nm <= 0.0) return 0;
    const double raw = grid.manufacturing_grid_nm * static_cast<double>(grid.dbu_per_um) / 1000.0;
    const std::int64_t step = static_cast<std::int64_t>(std::llround(raw));
    return std::max<std::int64_t>(1, step);
}

// ---------------------------------------------------------------------------
// Strict JSON field helpers
// ---------------------------------------------------------------------------

const JsonValue* find_field(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    const auto it = obj.obj_val.find(key);
    return (it == obj.obj_val.end()) ? nullptr : &it->second;
}

bool check_allowed_keys(const JsonValue& obj,
                        const std::set<std::string>& allowed,
                        const std::string& ctx,
                        std::string& err) {
    if (obj.kind != JsonValue::Kind::Object) {
        err = ctx + " must be a JSON object";
        return false;
    }
    for (const auto& [k, _] : obj.obj_val) {
        if (!allowed.contains(k)) {
            err = "unexpected key '" + k + "' in " + ctx;
            return false;
        }
    }
    return true;
}

bool get_required_string(const JsonValue& obj, const std::string& key, std::string& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::String) {
        err = "missing or non-string required field '" + key + "'";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_optional_string(const JsonValue& obj, const std::string& key, std::string& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::String) {
        err = "field '" + key + "' must be a string";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_required_i64(const JsonValue& obj, const std::string& key, std::int64_t& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::Number || !v->is_int) {
        err = "missing or non-integer required field '" + key + "'";
        return false;
    }
    out = static_cast<std::int64_t>(v->int_val);
    return true;
}

bool get_optional_i64(const JsonValue& obj, const std::string& key, std::int64_t& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::Number || !v->is_int) {
        err = "field '" + key + "' must be an integer";
        return false;
    }
    out = static_cast<std::int64_t>(v->int_val);
    return true;
}

bool get_optional_int(const JsonValue& obj, const std::string& key, int& out, std::string& err) {
    std::int64_t v = out;
    if (!get_optional_i64(obj, key, v, err)) return false;
    if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max()) {
        err = "field '" + key + "' integer out of range";
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool get_optional_bool(const JsonValue& obj, const std::string& key, bool& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::Bool) {
        err = "field '" + key + "' must be a boolean";
        return false;
    }
    out = v->bool_val;
    return true;
}

bool get_string_array(const JsonValue& obj,
                      const std::string& key,
                      std::vector<std::string>& out,
                      std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::Array) {
        err = "field '" + key + "' must be an array";
        return false;
    }
    out.clear();
    out.reserve(v->arr_val.size());
    for (const auto& elem : v->arr_val) {
        if (elem.kind != JsonValue::Kind::String) {
            err = "elements of '" + key + "' must be strings";
            return false;
        }
        out.push_back(elem.str_val);
    }
    return true;
}

bool get_string_map(const JsonValue& obj,
                    const std::string& key,
                    std::map<std::string, std::string>& out,
                    std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::Object) {
        err = "field '" + key + "' must be an object";
        return false;
    }
    out.clear();
    for (const auto& [k, val] : v->obj_val) {
        if (val.kind != JsonValue::Kind::String) {
            err = "values in '" + key + "' must be strings";
            return false;
        }
        out[k] = val.str_val;
    }
    return true;
}

// ---------------------------------------------------------------------------
// JSON serialization helpers
// ---------------------------------------------------------------------------

void write_point(std::ostringstream& oss, PointDbu p) {
    oss << "{\"x\": " << p.x << ", \"y\": " << p.y << "}";
}

void write_rect(std::ostringstream& oss, const RectDbu& r) {
    oss << "{\"x1\": " << r.x1 << ", \"y1\": " << r.y1
        << ", \"x2\": " << r.x2 << ", \"y2\": " << r.y2 << "}";
}

void write_transform(std::ostringstream& oss, const TransformDbu& tf) {
    oss << "{\"x_dbu\": " << tf.x_dbu << ", \"y_dbu\": " << tf.y_dbu
        << ", \"orientation\": " << json_string(orientation_label(tf.orientation)) << "}";
}

void write_layer_purpose(std::ostringstream& oss, const LayerPurposeRef& lp) {
    oss << "{\"layer\": " << json_string(lp.layer)
        << ", \"purpose\": " << json_string(lp.purpose) << "}";
}

void write_shape(std::ostringstream& oss, const LayoutShape& s) {
    oss << "{\"id\": " << json_string(s.id)
        << ", \"net\": " << json_string(s.net)
        << ", \"layer_purpose\": ";
    write_layer_purpose(oss, s.layer_purpose);
    oss << ", \"bbox\": ";
    write_rect(oss, s.bbox);
    oss << ", \"role\": " << json_string(s.role) << "}";
}

void write_terminal(std::ostringstream& oss, const LayoutTerminal& t) {
    oss << "{\"name\": " << json_string(t.name)
        << ", \"net\": " << json_string(t.net)
        << ", \"layer_purpose\": ";
    write_layer_purpose(oss, t.layer_purpose);
    oss << ", \"bbox\": ";
    write_rect(oss, t.bbox);
    oss << ", \"is_port\": " << (t.is_port ? "true" : "false") << "}";
}

void write_string_list(std::ostringstream& oss, const std::vector<std::string>& items) {
    oss << "[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) oss << ", ";
        oss << json_string(items[i]);
    }
    oss << "]";
}

// ---------------------------------------------------------------------------
// JSON parsing helpers for layout IR sub-objects
// ---------------------------------------------------------------------------

bool parse_point(const JsonValue& v, PointDbu& out, std::string& err) {
    static const std::set<std::string> kKeys = {"x", "y"};
    if (!check_allowed_keys(v, kKeys, "point", err)) return false;
    return get_required_i64(v, "x", out.x, err) && get_required_i64(v, "y", out.y, err);
}

bool parse_rect(const JsonValue& v, RectDbu& out, std::string& err) {
    static const std::set<std::string> kKeys = {"x1", "y1", "x2", "y2"};
    if (!check_allowed_keys(v, kKeys, "rect", err)) return false;
    return get_required_i64(v, "x1", out.x1, err) &&
           get_required_i64(v, "y1", out.y1, err) &&
           get_required_i64(v, "x2", out.x2, err) &&
           get_required_i64(v, "y2", out.y2, err);
}

bool parse_transform(const JsonValue& v, TransformDbu& out, std::string& err) {
    static const std::set<std::string> kKeys = {"x_dbu", "y_dbu", "orientation"};
    if (!check_allowed_keys(v, kKeys, "transform", err)) return false;
    if (!get_required_i64(v, "x_dbu", out.x_dbu, err)) return false;
    if (!get_required_i64(v, "y_dbu", out.y_dbu, err)) return false;
    std::string ori_s;
    if (!get_required_string(v, "orientation", ori_s, err)) return false;
    const auto parsed = parse_orientation(ori_s);
    if (!parsed) {
        err = "invalid orientation '" + ori_s + "'";
        return false;
    }
    out.orientation = *parsed;
    return true;
}

bool parse_layer_purpose(const JsonValue& v, LayerPurposeRef& out, std::string& err) {
    static const std::set<std::string> kKeys = {"layer", "purpose"};
    if (!check_allowed_keys(v, kKeys, "layer_purpose", err)) return false;
    if (!get_required_string(v, "layer", out.layer, err)) return false;
    if (!get_optional_string(v, "purpose", out.purpose, err)) return false;
    return true;
}

bool parse_shape(const JsonValue& v, LayoutShape& out, std::string& err) {
    static const std::set<std::string> kKeys = {"id", "net", "layer_purpose", "bbox", "role"};
    if (!check_allowed_keys(v, kKeys, "shape", err)) return false;
    if (!get_required_string(v, "id", out.id, err)) return false;
    if (!get_optional_string(v, "net", out.net, err)) return false;
    const auto* lp_v = find_field(v, "layer_purpose");
    if (!lp_v || !parse_layer_purpose(*lp_v, out.layer_purpose, err)) {
        if (err.empty()) err = "missing 'layer_purpose' in shape";
        return false;
    }
    const auto* bb_v = find_field(v, "bbox");
    if (!bb_v || !parse_rect(*bb_v, out.bbox, err)) {
        if (err.empty()) err = "missing 'bbox' in shape";
        return false;
    }
    if (!get_optional_string(v, "role", out.role, err)) return false;
    return true;
}

bool parse_terminal(const JsonValue& v, LayoutTerminal& out, std::string& err) {
    static const std::set<std::string> kKeys = {"name", "net", "layer_purpose", "bbox", "is_port"};
    if (!check_allowed_keys(v, kKeys, "terminal", err)) return false;
    if (!get_required_string(v, "name", out.name, err)) return false;
    if (!get_optional_string(v, "net", out.net, err)) return false;
    const auto* lp_v = find_field(v, "layer_purpose");
    if (!lp_v || !parse_layer_purpose(*lp_v, out.layer_purpose, err)) {
        if (err.empty()) err = "missing 'layer_purpose' in terminal";
        return false;
    }
    const auto* bb_v = find_field(v, "bbox");
    if (!bb_v || !parse_rect(*bb_v, out.bbox, err)) {
        if (err.empty()) err = "missing 'bbox' in terminal";
        return false;
    }
    if (!get_optional_bool(v, "is_port", out.is_port, err)) return false;
    return true;
}

// ---------------------------------------------------------------------------
// PDK stack & device helpers
// ---------------------------------------------------------------------------

struct PdkLayerInfo {
    std::string layer;
    std::string purpose;
    int gds_layer = -1;
    int gds_datatype = -1;
    std::optional<int> metal_level;
    std::int64_t min_width_dbu = 0;
    std::int64_t min_spacing_dbu = 0;
};

struct PdkStackContext {
    std::int64_t dbu_per_um = 1000;
    std::int64_t grid_step_dbu = 5;
    std::map<LayerPurposeRef, PdkLayerInfo> layers;
    std::map<int, LayerPurposeRef> metal_by_level;
    std::optional<LayerPurposeRef> poly_layer;
    std::map<std::string, std::string> device_to_pcell;
};

PdkStackContext build_pdk_stack(const kr::pdk::PdkManifest& manifest) {
    PdkStackContext ctx;
    ctx.dbu_per_um = manifest.grid.dbu_per_um > 0 ? manifest.grid.dbu_per_um : 1000;
    ctx.grid_step_dbu = std::max<std::int64_t>(1, expected_pdk_grid_step_dbu(manifest.grid));

    for (const auto& lp : manifest.layer_purposes) {
        LayerPurposeRef ref{lp.name, lp.purpose};
        PdkLayerInfo info;
        info.layer = lp.name;
        info.purpose = lp.purpose;
        info.gds_layer = lp.gds_layer;
        info.gds_datatype = lp.gds_datatype;
        info.metal_level = lp.metal_level;
        if (lp.min_width_nm.has_value()) {
            info.min_width_dbu = ceil_to_grid(
                static_cast<std::int64_t>(std::llround(*lp.min_width_nm * ctx.dbu_per_um / 1000.0)),
                ctx.grid_step_dbu);
        }
        if (lp.min_spacing_nm.has_value()) {
            info.min_spacing_dbu = ceil_to_grid(
                static_cast<std::int64_t>(std::llround(*lp.min_spacing_nm * ctx.dbu_per_um / 1000.0)),
                ctx.grid_step_dbu);
        }
        ctx.layers[ref] = info;
        if (lp.metal_level.has_value() && !ctx.metal_by_level.contains(*lp.metal_level)) {
            ctx.metal_by_level[*lp.metal_level] = ref;
        }
        if (!ctx.poly_layer.has_value() && to_lower_ascii(lp.name).find("poly") != std::string::npos) {
            ctx.poly_layer = ref;
        }
    }

    for (const auto& pc : manifest.pcells) {
        ctx.device_to_pcell[pc.device] = pc.name;
    }
    return ctx;
}

std::int64_t layer_min_width(const PdkStackContext& ctx, const LayerPurposeRef& ref, std::int64_t fallback) {
    const auto it = ctx.layers.find(ref);
    if (it != ctx.layers.end() && it->second.min_width_dbu > 0) {
        return it->second.min_width_dbu;
    }
    return ceil_to_grid(fallback, ctx.grid_step_dbu);
}

std::int64_t layer_min_spacing(const PdkStackContext& ctx, const LayerPurposeRef& ref, std::int64_t fallback) {
    const auto it = ctx.layers.find(ref);
    if (it != ctx.layers.end() && it->second.min_spacing_dbu > 0) {
        return it->second.min_spacing_dbu;
    }
    return ceil_to_grid(fallback, ctx.grid_step_dbu);
}

bool is_mosfet(kr::analog_ic::DeviceCategory cat) {
    return cat == kr::analog_ic::DeviceCategory::MosfetN ||
           cat == kr::analog_ic::DeviceCategory::MosfetP;
}

std::string find_bulk_net(const kr::analog_ic::FlattenedDevice& dev) {
    for (const auto& t : dev.terminals) {
        const std::string low = to_lower_ascii(t.terminal);
        if (low == "b" || low == "bulk" || low == "body" || low == "sub") {
            return t.net;
        }
    }
    return dev.category == kr::analog_ic::DeviceCategory::MosfetP ? "VDD" : "VSS";
}

// Build a deterministic on-grid unit PlacedDevice with local shapes and terminals.
// Guarantees local_bbox has origin (0, 0) and width/height divisible by 2*grid_step_dbu
// so transformed centers and mirrored placements stay strictly on-grid.
PlacedDevice build_device_unit(const kr::analog_ic::FlattenedDevice& fdev,
                               const std::string& instance_id,
                               DeviceRole role,
                               int unit_nf,
                               int unit_m,
                               const PdkStackContext& stack,
                               const std::string& dummy_tie_net) {
    const std::int64_t g = stack.grid_step_dbu;
    const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                     ? stack.metal_by_level.at(1)
                                     : stack.metal_by_level.begin()->second;
    const LayerPurposeRef poly = stack.poly_layer.value_or(met1);

    const std::int64_t met1_w = layer_min_width(stack, met1, 250);
    const std::int64_t met1_s = layer_min_spacing(stack, met1, 250);
    const std::int64_t poly_w = layer_min_width(stack, poly, 180);

    PlacedDevice pd;
    pd.instance_id = instance_id;
    pd.role = role;
    if (role == DeviceRole::Active) {
        pd.schematic_uid_path = fdev.stable_uid_path;
        pd.schematic_hier_path = fdev.hierarchical_path;
    } else {
        pd.dummy_tie_net = dummy_tie_net;
    }
    pd.device_name = fdev.device_name;
    if (const auto pit = stack.device_to_pcell.find(fdev.device_name); pit != stack.device_to_pcell.end()) {
        pd.pcell_name = pit->second;
    } else {
        pd.pcell_name = fdev.device_name;
    }

    const std::int64_t raw_w_dbu = fdev.params.has_w
                                       ? nm_to_dbu_snapped(fdev.params.w_nm, stack.dbu_per_um, g)
                                       : ceil_to_grid(1000, g);
    const std::int64_t raw_l_dbu = fdev.params.has_l
                                       ? nm_to_dbu_snapped(fdev.params.l_nm, stack.dbu_per_um, g)
                                       : poly_w;
    pd.w_dbu = std::max(met1_w, raw_w_dbu);
    pd.l_dbu = std::max(poly_w, raw_l_dbu);
    pd.nf = std::max(1, unit_nf);
    pd.m_units = std::max(1, unit_m);

    const std::int64_t pad_w = ceil_to_even_grid(std::max<std::int64_t>(met1_w, 300), g);
    const std::int64_t pad_h = ceil_to_even_grid(std::max<std::int64_t>(met1_w, 300), g);
    const std::int64_t pitch_x = ceil_to_even_grid(pad_w + std::max(pd.l_dbu, met1_s) + met1_s, g);
    const std::int64_t body_h = ceil_to_even_grid(std::min<std::int64_t>(pd.w_dbu, 4000), g);
    const std::int64_t poly_ext = ceil_to_grid(std::max<std::int64_t>(200, met1_s), g);

    if (is_mosfet(fdev.category)) {
        const std::int64_t num_sd = static_cast<std::int64_t>(pd.nf) + 1;
        const std::int64_t total_w = ceil_to_even_grid(num_sd * pitch_x + pad_w, g);
        const std::int64_t y_gate_bot = pad_h + met1_s;
        const std::int64_t y_chan_bot = y_gate_bot + pad_h + poly_ext;
        const std::int64_t y_chan_top = y_chan_bot + body_h;
        const std::int64_t y_bulk_bot = y_chan_top + poly_ext;
        const std::int64_t total_h = ceil_to_even_grid(y_bulk_bot + pad_h + met1_s, g);
        pd.local_bbox = {0, 0, total_w, total_h};

        // Gate fingers on poly/drawing
        for (int f = 0; f < pd.nf; ++f) {
            const std::int64_t gx1 = snap_to_grid(pad_w + static_cast<std::int64_t>(f) * pitch_x +
                                                  (pitch_x - pd.l_dbu) / 2, g);
            LayoutShape gate;
            gate.id = instance_id + "_gate_" + std::to_string(f);
            gate.net = (role == DeviceRole::Active) ? fdev.terminals[1].net : dummy_tie_net;
            gate.layer_purpose = poly;
            gate.bbox = {gx1, y_gate_bot, gx1 + pd.l_dbu, y_chan_top + poly_ext};
            gate.role = (role == DeviceRole::Active) ? "gate" : "dummy_gate";
            pd.shapes.push_back(std::move(gate));
        }

        // Gate strap connecting all fingers on poly/drawing
        const std::int64_t gstrap_x1 = pad_w;
        const std::int64_t gstrap_x2 = std::max(gstrap_x1 + pad_w,
                                                pad_w + static_cast<std::int64_t>(pd.nf) * pitch_x);
        LayoutShape gstrap;
        gstrap.id = instance_id + "_gate_strap";
        gstrap.net = (role == DeviceRole::Active) ? fdev.terminals[1].net : dummy_tie_net;
        gstrap.layer_purpose = poly;
        gstrap.bbox = {gstrap_x1, y_gate_bot, gstrap_x2, y_gate_bot + pad_h};
        gstrap.role = (role == DeviceRole::Active) ? "gate_strap" : "dummy_gate";
        pd.shapes.push_back(std::move(gstrap));

        // Terminal pads for canonical MOSFET terminals (D, G, S, B)
        for (const auto& t : fdev.terminals) {
            const std::string tnet = (role == DeviceRole::Active) ? t.net : dummy_tie_net;
            const std::string low = to_lower_ascii(t.terminal);
            LayoutTerminal lt;
            lt.name = t.terminal;
            lt.net = tnet;
            lt.is_port = false;
            if (low == "g") {
                lt.layer_purpose = poly;
                lt.bbox = {gstrap_x1, y_gate_bot, gstrap_x1 + pad_w, y_gate_bot + pad_h};
            } else if (low == "d") {
                const std::int64_t dx1 = snap_to_grid(pad_w + pitch_x, g);
                lt.layer_purpose = met1;
                lt.bbox = {dx1, y_chan_bot, dx1 + pad_w, y_chan_bot + pad_h};
            } else if (low == "s") {
                const std::int64_t sx1 = pad_w;
                lt.layer_purpose = met1;
                lt.bbox = {sx1, y_chan_bot, sx1 + pad_w, y_chan_bot + pad_h};
            } else {
                // Bulk terminal pad at top of cell
                lt.layer_purpose = met1;
                lt.bbox = {pad_w, y_bulk_bot, pad_w + pad_w, y_bulk_bot + pad_h};
            }
            LayoutShape pad_shape;
            pad_shape.id = instance_id + "_pad_" + t.terminal;
            pad_shape.net = tnet;
            pad_shape.layer_purpose = lt.layer_purpose;
            pad_shape.bbox = lt.bbox;
            pad_shape.role = "terminal_pad";
            pd.shapes.push_back(std::move(pad_shape));
            pd.terminals.push_back(std::move(lt));
        }
    } else {
        // Passive / generic PDK device (res_poly, cap_mim, etc.)
        const std::size_t nterms = std::max<std::size_t>(2, fdev.terminals.size());
        const std::int64_t total_w = ceil_to_even_grid(
            static_cast<std::int64_t>(nterms) * (pad_w + met1_s) + 2 * pad_w, g);
        const std::int64_t total_h = ceil_to_even_grid(body_h + 2 * pad_h + 2 * met1_s, g);
        pd.local_bbox = {0, 0, total_w, total_h};

        LayoutShape body;
        body.id = instance_id + "_body";
        body.net = "";
        body.layer_purpose = (fdev.category == kr::analog_ic::DeviceCategory::Resistor) ? poly : met1;
        body.bbox = {pad_w, pad_h + met1_s, total_w - pad_w, total_h - pad_h - met1_s};
        body.role = "device_body";
        pd.shapes.push_back(std::move(body));

        for (std::size_t idx = 0; idx < fdev.terminals.size(); ++idx) {
            const auto& t = fdev.terminals[idx];
            const std::string tnet = (role == DeviceRole::Active) ? t.net : dummy_tie_net;
            const std::int64_t tx1 = snap_to_grid(
                pad_w + static_cast<std::int64_t>(idx) * (pad_w + met1_s), g);
            LayoutTerminal lt;
            lt.name = t.terminal;
            lt.net = tnet;
            lt.layer_purpose = met1;
            lt.bbox = {tx1, pad_h, tx1 + pad_w, pad_h + pad_h};
            lt.is_port = false;

            LayoutShape pad_shape;
            pad_shape.id = instance_id + "_pad_" + t.terminal;
            pad_shape.net = tnet;
            pad_shape.layer_purpose = met1;
            pad_shape.bbox = lt.bbox;
            pad_shape.role = "terminal_pad";
            pd.shapes.push_back(std::move(pad_shape));
            pd.terminals.push_back(std::move(lt));
        }
    }

    return pd;
}

void add_contacts_for_device(LayoutCell& cell,
                             const PlacedDevice& dev,
                             kr::analog_ic::DeviceCategory cat,
                             const PdkStackContext& stack,
                             int& contact_seq) {
    if (dev.role != DeviceRole::Active) return;
    const std::int64_t g = stack.grid_step_dbu;
    const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                     ? stack.metal_by_level.at(1)
                                     : stack.metal_by_level.begin()->second;
    const std::int64_t cut_sz = ceil_to_even_grid(std::max<std::int64_t>(160, g * 2), g);

    for (const auto& term : dev.terminals) {
        if (term.net.empty()) continue;
        const RectDbu world_bb = apply_transform(dev.transform, term.bbox);
        const PointDbu ctr = {snap_to_grid(world_bb.center_x2() / 2, g),
                              snap_to_grid(world_bb.center_y2() / 2, g)};
        const std::string low = to_lower_ascii(term.name);

        ContactVia cv;
        cv.id = "ct_" + std::to_string(++contact_seq);
        cv.net = term.net;
        cv.target_instance_id = dev.instance_id;
        cv.target_terminal = term.name;
        cv.top_layer = met1;
        cv.center = ctr;
        cv.cut_width_dbu = cut_sz;
        cv.cut_height_dbu = cut_sz;
        cv.rows = 1;
        cv.cols = 1;
        cv.pitch_x_dbu = cut_sz * 2;
        cv.pitch_y_dbu = cut_sz * 2;

        if (low == "g") {
            cv.kind = ContactKind::GateContact;
            cv.bottom_layer = term.layer_purpose;  // poly/drawing
        } else if (low == "b" || low == "bulk" || low == "body" || low == "sub") {
            cv.kind = (cat == kr::analog_ic::DeviceCategory::MosfetP)
                          ? ContactKind::WellTie
                          : ContactKind::SubstrateTie;
            cv.bottom_layer = {};
        } else {
            cv.kind = ContactKind::DeviceContact;
            cv.bottom_layer = {};
        }
        cell.contacts_vias.push_back(std::move(cv));
    }
}

void add_guard_ring_for_group(LayoutCell& cell,
                              const std::string& id,
                              WellTieKind kind,
                              const std::string& net,
                              const RectDbu& inner_bbox,
                              const std::vector<std::string>& enclosed_instances,
                              const PdkStackContext& stack,
                              int& contact_seq) {
    const std::int64_t g = stack.grid_step_dbu;
    const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                     ? stack.metal_by_level.at(1)
                                     : stack.metal_by_level.begin()->second;
    const std::int64_t met1_w = layer_min_width(stack, met1, 250);
    const std::int64_t met1_s = layer_min_spacing(stack, met1, 250);
    const std::int64_t ring_w = ceil_to_even_grid(std::max<std::int64_t>(met1_w, 400), g);
    const std::int64_t margin = ceil_to_even_grid(std::max<std::int64_t>(met1_s * 2, 600), g);
    const std::int64_t cut_sz = ceil_to_even_grid(std::max<std::int64_t>(160, g * 2), g);

    const RectDbu outer = {
        snap_to_grid(inner_bbox.x1 - margin - ring_w, g),
        snap_to_grid(inner_bbox.y1 - margin - ring_w, g),
        snap_to_grid(inner_bbox.x2 + margin + ring_w, g),
        snap_to_grid(inner_bbox.y2 + margin + ring_w, g),
    };

    GuardRing gr;
    gr.id = id;
    gr.kind = kind;
    gr.net = net;
    gr.ring_layer = met1;
    gr.outer_bbox = outer;
    gr.ring_width_dbu = ring_w;
    gr.enclosed_instances = enclosed_instances;

    // Four symmetric perimeter contacts (bottom, top, left, right)
    const std::int64_t mid_x = snap_to_grid(outer.center_x2() / 2, g);
    const std::int64_t mid_y = snap_to_grid(outer.center_y2() / 2, g);
    const std::array<PointDbu, 4> pts = {{
        {mid_x, snap_to_grid(outer.y1 + ring_w / 2, g)},
        {mid_x, snap_to_grid(outer.y2 - ring_w / 2, g)},
        {snap_to_grid(outer.x1 + ring_w / 2, g), mid_y},
        {snap_to_grid(outer.x2 - ring_w / 2, g), mid_y},
    }};
    for (const PointDbu& pt : pts) {
        ContactVia cv;
        cv.id = "gr_ct_" + std::to_string(++contact_seq);
        cv.kind = (kind == WellTieKind::NwellTap) ? ContactKind::WellTie : ContactKind::SubstrateTie;
        cv.net = net;
        cv.target_instance_id = id;
        cv.target_terminal = "RING";
        cv.top_layer = met1;
        cv.center = pt;
        cv.cut_width_dbu = cut_sz;
        cv.cut_height_dbu = cut_sz;
        cv.rows = 1;
        cv.cols = 1;
        cv.pitch_x_dbu = cut_sz * 2;
        cv.pitch_y_dbu = cut_sz * 2;
        gr.contact_ids.push_back(cv.id);
        cell.contacts_vias.push_back(std::move(cv));
    }

    // Add 4 metal strap shapes forming the continuous ring
    const std::array<std::pair<std::string, RectDbu>, 4> bars = {{
        {"bot", {outer.x1, outer.y1, outer.x2, outer.y1 + ring_w}},
        {"top", {outer.x1, outer.y2 - ring_w, outer.x2, outer.y2}},
        {"left", {outer.x1, outer.y1 + ring_w, outer.x1 + ring_w, outer.y2 - ring_w}},
        {"right", {outer.x2 - ring_w, outer.y1 + ring_w, outer.x2, outer.y2 - ring_w}},
    }};
    for (const auto& [side, bb] : bars) {
        LayoutShape sh;
        sh.id = id + "_" + side;
        sh.net = net;
        sh.layer_purpose = met1;
        sh.bbox = bb;
        sh.role = "guard_ring";
        cell.shapes.push_back(std::move(sh));
    }

    cell.guard_rings.push_back(std::move(gr));
}

void add_well_tie_tap(LayoutCell& cell,
                      const std::string& id,
                      WellTieKind kind,
                      const std::string& net,
                      PointDbu origin,
                      const PdkStackContext& stack,
                      int& contact_seq) {
    const std::int64_t g = stack.grid_step_dbu;
    const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                     ? stack.metal_by_level.at(1)
                                     : stack.metal_by_level.begin()->second;
    const std::int64_t met1_w = layer_min_width(stack, met1, 250);
    const std::int64_t w = ceil_to_even_grid(std::max<std::int64_t>(met1_w * 2, 600), g);
    const std::int64_t h = ceil_to_even_grid(std::max<std::int64_t>(met1_w * 2, 600), g);
    const std::int64_t cut_sz = ceil_to_even_grid(std::max<std::int64_t>(160, g * 2), g);

    const std::int64_t ox = snap_to_grid(origin.x, g);
    const std::int64_t oy = snap_to_grid(origin.y, g);
    const RectDbu bb = {ox, oy, ox + w, oy + h};

    WellTie wt;
    wt.id = id;
    wt.kind = kind;
    wt.net = net;
    wt.strap_layer = met1;
    wt.bbox = bb;

    ContactVia cv;
    cv.id = "wt_ct_" + std::to_string(++contact_seq);
    cv.kind = (kind == WellTieKind::NwellTap) ? ContactKind::WellTie : ContactKind::SubstrateTie;
    cv.net = net;
    cv.target_instance_id = id;
    cv.target_terminal = "TIE";
    cv.top_layer = met1;
    cv.center = {snap_to_grid(bb.center_x2() / 2, g), snap_to_grid(bb.center_y2() / 2, g)};
    cv.cut_width_dbu = cut_sz;
    cv.cut_height_dbu = cut_sz;
    cv.rows = 1;
    cv.cols = 2;
    cv.pitch_x_dbu = cut_sz * 2;
    cv.pitch_y_dbu = cut_sz * 2;
    wt.contact_ids.push_back(cv.id);

    LayoutShape strap;
    strap.id = id + "_strap";
    strap.net = net;
    strap.layer_purpose = met1;
    strap.bbox = bb;
    strap.role = "well_tie";

    cell.contacts_vias.push_back(std::move(cv));
    cell.shapes.push_back(std::move(strap));
    cell.well_ties.push_back(std::move(wt));
}

// Compute tight bounding box of all existing geometry in a cell
RectDbu compute_cell_bbox(const LayoutCell& cell, std::int64_t grid_step_dbu) {
    bool has = false;
    RectDbu bb{};
    auto expand = [&](const RectDbu& r) {
        if (!has) {
            bb = r;
            has = true;
        } else {
            bb.x1 = std::min(bb.x1, r.x1);
            bb.y1 = std::min(bb.y1, r.y1);
            bb.x2 = std::max(bb.x2, r.x2);
            bb.y2 = std::max(bb.y2, r.y2);
        }
    };
    for (const auto& d : cell.devices) expand(apply_transform(d.transform, d.local_bbox));
    for (const auto& wt : cell.well_ties) expand(wt.bbox);
    for (const auto& gr : cell.guard_rings) expand(gr.outer_bbox);
    for (const auto& sh : cell.shapes) expand(sh.bbox);
    for (const auto& pt : cell.ports) expand(pt.bbox);
    for (const auto& rt : cell.routes) {
        const std::int64_t hw = rt.width_dbu / 2;
        expand({std::min(rt.p1.x, rt.p2.x) - hw, std::min(rt.p1.y, rt.p2.y) - hw,
                std::max(rt.p1.x, rt.p2.x) + hw, std::max(rt.p1.y, rt.p2.y) + hw});
    }
    if (!has) {
        const std::int64_t sz = ceil_to_even_grid(1000, grid_step_dbu);
        return {0, 0, sz, sz};
    }
    return {snap_to_grid(bb.x1, grid_step_dbu), snap_to_grid(bb.y1, grid_step_dbu),
            snap_to_grid(bb.x2, grid_step_dbu), snap_to_grid(bb.y2, grid_step_dbu)};
}

// Deterministic multi-layer Manhattan router for a LayoutCell
void route_cell_nets(LayoutCell& cell,
                     const std::set<std::string>& export_ports,
                     const PdkStackContext& stack,
                     int& route_seq,
                     int& via_seq) {
    const std::int64_t g = stack.grid_step_dbu;
    const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                     ? stack.metal_by_level.at(1)
                                     : stack.metal_by_level.begin()->second;
    const LayerPurposeRef met2 = stack.metal_by_level.contains(2)
                                     ? stack.metal_by_level.at(2)
                                     : met1;
    const LayerPurposeRef met3 = stack.metal_by_level.contains(3)
                                     ? stack.metal_by_level.at(3)
                                     : met2;
    const bool has_met2 = (met2 != met1);
    const bool has_met3 = (met3 != met2);

    const std::int64_t w_m1 = ceil_to_even_grid(layer_min_width(stack, met1, 250), g);
    const std::int64_t w_m2 = ceil_to_even_grid(layer_min_width(stack, met2, 300), g);
    const std::int64_t w_m3 = ceil_to_even_grid(layer_min_width(stack, met3, 300), g);
    const std::int64_t pitch_y = ceil_to_even_grid(
        w_m2 + layer_min_spacing(stack, met2, 300) + w_m1, g);
    const std::int64_t cut_sz = ceil_to_even_grid(std::max<std::int64_t>(200, g * 2), g);

    // Collect pin anchor points per net from active device contacts & well/guard contacts
    std::map<std::string, std::vector<PointDbu>> net_pins;
    for (const auto& cv : cell.contacts_vias) {
        if (cv.net.empty() || cv.kind == ContactKind::Via) continue;
        net_pins[cv.net].push_back(cv.center);
    }

    // Deduplicate and sort pin points deterministically
    for (auto& [_, pts] : net_pins) {
        std::sort(pts.begin(), pts.end());
        pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    }

    const RectDbu base_bb = compute_cell_bbox(cell, g);
    std::int64_t next_trunk_y = snap_to_grid(base_bb.y2 + pitch_y, g);

    auto add_via = [&](const std::string& net,
                       const LayerPurposeRef& bot,
                       const LayerPurposeRef& top,
                       PointDbu pt) {
        if (bot == top) return;
        ContactVia v;
        v.id = "via_" + std::to_string(++via_seq);
        v.kind = ContactKind::Via;
        v.net = net;
        v.bottom_layer = bot;
        v.top_layer = top;
        v.center = pt;
        v.cut_width_dbu = cut_sz;
        v.cut_height_dbu = cut_sz;
        v.rows = 1;
        v.cols = 1;
        v.pitch_x_dbu = cut_sz * 2;
        v.pitch_y_dbu = cut_sz * 2;
        cell.contacts_vias.push_back(std::move(v));
    };

    for (const auto& [net, pts] : net_pins) {
        const bool is_port = export_ports.contains(net);
        if (pts.size() < 2 && !is_port) continue;

        const bool use_m3_trunk = has_met3 && (net == "VDD" || net == "VSS");
        const LayerPurposeRef trunk_layer = use_m3_trunk ? met3 : met1;
        const std::int64_t trunk_w = use_m3_trunk ? w_m3 : w_m1;

        std::int64_t min_x = pts.front().x;
        std::int64_t max_x = pts.front().x;
        for (const auto& pt : pts) {
            min_x = std::min(min_x, pt.x);
            max_x = std::max(max_x, pt.x);
        }
        if (min_x == max_x) {
            max_x = snap_to_grid(min_x + std::max<std::int64_t>(trunk_w * 2, 600), g);
        }

        const std::int64_t trunk_y = next_trunk_y;
        next_trunk_y = snap_to_grid(next_trunk_y + pitch_y, g);

        // Horizontal trunk on met1 (or met3 for power rails)
        RouteSegment trunk;
        trunk.id = "rt_" + std::to_string(++route_seq);
        trunk.net = net;
        trunk.layer_purpose = trunk_layer;
        trunk.p1 = {min_x, trunk_y};
        trunk.p2 = {max_x, trunk_y};
        trunk.width_dbu = trunk_w;
        cell.routes.push_back(std::move(trunk));

        // Vertical branches on met2 from each pin up to trunk_y
        for (const auto& pt : pts) {
            if (has_met2) {
                add_via(net, met1, met2, pt);
            }
            if (pt.y != trunk_y) {
                RouteSegment br;
                br.id = "rt_" + std::to_string(++route_seq);
                br.net = net;
                br.layer_purpose = met2;
                br.p1 = pt;
                br.p2 = {pt.x, trunk_y};
                br.width_dbu = w_m2;
                cell.routes.push_back(std::move(br));
            }
            if (use_m3_trunk) {
                add_via(net, met2, met3, {pt.x, trunk_y});
            } else if (has_met2) {
                add_via(net, met1, met2, {pt.x, trunk_y});
            }
        }

        if (is_port) {
            const std::int64_t port_w = ceil_to_even_grid(std::max<std::int64_t>(trunk_w, 400), g);
            const std::int64_t px = snap_to_grid((min_x + max_x) / 2, g);
            LayoutTerminal port;
            port.name = net;
            port.net = net;
            port.layer_purpose = trunk_layer;
            port.bbox = {px - port_w / 2, trunk_y - port_w / 2,
                         px + port_w / 2, trunk_y + port_w / 2};
            port.is_port = true;
            cell.ports.push_back(std::move(port));
        }
    }
}

// ---------------------------------------------------------------------------
// Comparison helpers
// ---------------------------------------------------------------------------

void diff_append(std::vector<std::string>& diffs, const std::string& msg) {
    diffs.push_back(msg);
}

template <typename T, typename KeyFn, typename CmpFn>
void compare_keyed_lists(const std::vector<T>& lhs,
                         const std::vector<T>& rhs,
                         const std::string& ctx,
                         KeyFn key_fn,
                         CmpFn cmp_fn,
                         std::vector<std::string>& diffs) {
    std::map<std::string, const T*> lm;
    std::map<std::string, const T*> rm;
    for (const auto& item : lhs) lm[key_fn(item)] = &item;
    for (const auto& item : rhs) rm[key_fn(item)] = &item;
    for (const auto& [k, lv] : lm) {
        const auto rit = rm.find(k);
        if (rit == rm.end()) {
            diff_append(diffs, ctx + ": missing '" + k + "' in rhs");
            continue;
        }
        cmp_fn(ctx + "/" + k, *lv, *rit->second, diffs);
    }
    for (const auto& [k, _] : rm) {
        if (!lm.contains(k)) {
            diff_append(diffs, ctx + ": extra '" + k + "' in rhs");
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public enum labels and parsers
// ---------------------------------------------------------------------------

const char* orientation_label(Orientation orientation) {
    switch (orientation) {
        case Orientation::R0: return "R0";
        case Orientation::R90: return "R90";
        case Orientation::R180: return "R180";
        case Orientation::R270: return "R270";
        case Orientation::MX: return "MX";
        case Orientation::MXR90: return "MXR90";
        case Orientation::MY: return "MY";
        case Orientation::MYR90: return "MYR90";
    }
    return "R0";
}

const char* device_role_label(DeviceRole role) {
    switch (role) {
        case DeviceRole::Active: return "active";
        case DeviceRole::Dummy: return "dummy";
    }
    return "active";
}

const char* contact_kind_label(ContactKind kind) {
    switch (kind) {
        case ContactKind::DeviceContact: return "device_contact";
        case ContactKind::GateContact: return "gate_contact";
        case ContactKind::SubstrateTie: return "substrate_tie";
        case ContactKind::WellTie: return "well_tie";
        case ContactKind::Via: return "via";
    }
    return "device_contact";
}

const char* well_tie_kind_label(WellTieKind kind) {
    switch (kind) {
        case WellTieKind::SubstratePsub: return "substrate_psub";
        case WellTieKind::NwellTap: return "nwell_tap";
    }
    return "substrate_psub";
}

const char* symmetry_axis_label(SymmetryAxis axis) {
    switch (axis) {
        case SymmetryAxis::Vertical: return "vertical";
        case SymmetryAxis::Horizontal: return "horizontal";
    }
    return "vertical";
}

const char* matching_pattern_label(MatchingPattern pattern) {
    switch (pattern) {
        case MatchingPattern::AxialSymmetry: return "axial_symmetry";
        case MatchingPattern::CommonCentroid1D: return "common_centroid_1d";
        case MatchingPattern::CommonCentroid2D: return "common_centroid_2d";
        case MatchingPattern::Interdigitated: return "interdigitated";
    }
    return "common_centroid_2d";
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
        case FindingCode::SchemaInvalid: return "analog_layout.schema_invalid";
        case FindingCode::PdkUnavailable: return "analog_layout.pdk_unavailable";
        case FindingCode::SchematicRevisionDrift: return "analog_layout.schematic_revision_drift";
        case FindingCode::UnmatchedInstance: return "analog_layout.unmatched_instance";
        case FindingCode::OmittedContactVia: return "analog_layout.omitted_contact_via";
        case FindingCode::SymmetryViolation: return "analog_layout.symmetry_violation";
        case FindingCode::CommonCentroidImbalance: return "analog_layout.common_centroid_imbalance";
        case FindingCode::OffGridShape: return "analog_layout.off_grid_shape";
        case FindingCode::InvalidLayerPurpose: return "analog_layout.invalid_layer_purpose";
        case FindingCode::MissingWellTieOrGuardRing: return "analog_layout.missing_well_tie_or_guard_ring";
        case FindingCode::HierarchyError: return "analog_layout.hierarchy_error";
        case FindingCode::RoutingError: return "analog_layout.routing_error";
    }
    return "analog_layout.schema_invalid";
}

std::optional<Orientation> parse_orientation(std::string_view s) {
    if (s == "R0") return Orientation::R0;
    if (s == "R90") return Orientation::R90;
    if (s == "R180") return Orientation::R180;
    if (s == "R270") return Orientation::R270;
    if (s == "MX") return Orientation::MX;
    if (s == "MXR90") return Orientation::MXR90;
    if (s == "MY") return Orientation::MY;
    if (s == "MYR90") return Orientation::MYR90;
    return std::nullopt;
}

std::optional<DeviceRole> parse_device_role(std::string_view s) {
    if (s == "active") return DeviceRole::Active;
    if (s == "dummy") return DeviceRole::Dummy;
    return std::nullopt;
}

std::optional<ContactKind> parse_contact_kind(std::string_view s) {
    if (s == "device_contact") return ContactKind::DeviceContact;
    if (s == "gate_contact") return ContactKind::GateContact;
    if (s == "substrate_tie") return ContactKind::SubstrateTie;
    if (s == "well_tie") return ContactKind::WellTie;
    if (s == "via") return ContactKind::Via;
    return std::nullopt;
}

std::optional<WellTieKind> parse_well_tie_kind(std::string_view s) {
    if (s == "substrate_psub") return WellTieKind::SubstratePsub;
    if (s == "nwell_tap") return WellTieKind::NwellTap;
    return std::nullopt;
}

std::optional<SymmetryAxis> parse_symmetry_axis(std::string_view s) {
    if (s == "vertical") return SymmetryAxis::Vertical;
    if (s == "horizontal") return SymmetryAxis::Horizontal;
    return std::nullopt;
}

std::optional<MatchingPattern> parse_matching_pattern(std::string_view s) {
    if (s == "axial_symmetry") return MatchingPattern::AxialSymmetry;
    if (s == "common_centroid_1d") return MatchingPattern::CommonCentroid1D;
    if (s == "common_centroid_2d") return MatchingPattern::CommonCentroid2D;
    if (s == "interdigitated") return MatchingPattern::Interdigitated;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Exact integer DBU geometry & transforms
// ---------------------------------------------------------------------------

PointDbu apply_transform(const TransformDbu& tf, PointDbu p) {
    const Mat2 m = orientation_matrix(tf.orientation);
    return {
        tf.x_dbu + static_cast<std::int64_t>(m.a) * p.x + static_cast<std::int64_t>(m.b) * p.y,
        tf.y_dbu + static_cast<std::int64_t>(m.c) * p.x + static_cast<std::int64_t>(m.d) * p.y,
    };
}

RectDbu apply_transform(const TransformDbu& tf, const RectDbu& r) {
    const PointDbu p1 = apply_transform(tf, PointDbu{r.x1, r.y1});
    const PointDbu p2 = apply_transform(tf, PointDbu{r.x2, r.y2});
    return {
        std::min(p1.x, p2.x),
        std::min(p1.y, p2.y),
        std::max(p1.x, p2.x),
        std::max(p1.y, p2.y),
    };
}

TransformDbu compose_transform(const TransformDbu& parent, const TransformDbu& child) {
    const PointDbu origin = apply_transform(parent, PointDbu{child.x_dbu, child.y_dbu});
    const Mat2 prod = mat_mul(orientation_matrix(parent.orientation),
                              orientation_matrix(child.orientation));
    return {origin.x, origin.y, matrix_to_orientation(prod)};
}

Orientation mirror_orientation(Orientation o, SymmetryAxis axis) {
    const Mat2 mirror = (axis == SymmetryAxis::Vertical)
                            ? orientation_matrix(Orientation::MY)
                            : orientation_matrix(Orientation::MX);
    return matrix_to_orientation(mat_mul(mirror, orientation_matrix(o)));
}

bool is_on_grid(std::int64_t coord_dbu, std::int64_t grid_step_dbu) {
    return grid_step_dbu > 0 && (coord_dbu % grid_step_dbu == 0);
}

std::int64_t snap_to_grid(std::int64_t coord_dbu, std::int64_t grid_step_dbu) {
    if (grid_step_dbu <= 1) return coord_dbu;
    const std::int64_t rem = coord_dbu % grid_step_dbu;
    if (rem == 0) return coord_dbu;
    const std::int64_t abs_rem = std::llabs(rem);
    const std::int64_t base = coord_dbu - rem;
    if (abs_rem * 2 >= grid_step_dbu) {
        return (coord_dbu >= 0) ? (base + grid_step_dbu) : (base - grid_step_dbu);
    }
    return base;
}

// ---------------------------------------------------------------------------
// Result JSON formatters
// ---------------------------------------------------------------------------

bool LayoutCheckResult::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const LayoutFinding& f) { return f.code == code; });
}

std::string LayoutCheckResult::json() const {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema\": \"kr.analog-ic-layout-check.v1\",\n";
    oss << "  \"valid\": " << (valid ? "true" : "false") << ",\n";
    oss << "  \"redacted\": " << (redacted ? "true" : "false") << ",\n";
    oss << "  \"layout_sha256\": " << json_string(layout_sha256) << ",\n";
    oss << "  \"schematic_revision_sha256\": " << json_string(schematic_revision_sha256) << ",\n";
    oss << "  \"expected_schematic_revision_sha256\": "
        << json_string(expected_schematic_revision_sha256) << ",\n";
    oss << "  \"pdk_id\": " << json_string(redacted ? "[REDACTED]" : pdk_id) << ",\n";
    oss << "  \"pdk_fingerprint_sha256\": " << json_string(pdk_fingerprint_sha256) << ",\n";
    oss << "  \"cell_count\": " << cell_count << ",\n";
    oss << "  \"active_device_count\": " << active_device_count << ",\n";
    oss << "  \"dummy_device_count\": " << dummy_device_count << ",\n";
    oss << "  \"contact_via_count\": " << contact_via_count << ",\n";
    oss << "  \"route_segment_count\": " << route_segment_count << ",\n";
    oss << "  \"matching_group_count\": " << matching_group_count << ",\n";
    oss << "  \"findings\": [";
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i) oss << ",";
        const auto& f = findings[i];
        oss << "\n    {\"code\": " << json_string(finding_code_name(f.code))
            << ", \"severity\": " << json_string(finding_severity_label(f.severity))
            << ", \"cell\": " << json_string(f.cell)
            << ", \"instance_path\": " << json_string(f.instance_path)
            << ", \"subject\": " << json_string(f.subject)
            << ", \"message\": " << json_string(f.message) << "}";
    }
    if (!findings.empty()) oss << "\n  ";
    oss << "]\n}\n";
    return oss.str();
}

std::string LayoutComparison::json() const {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema\": \"kr.analog-ic-layout-compare.v1\",\n";
    oss << "  \"equivalent\": " << (equivalent ? "true" : "false") << ",\n";
    oss << "  \"lhs_sha256\": " << json_string(lhs_sha256) << ",\n";
    oss << "  \"rhs_sha256\": " << json_string(rhs_sha256) << ",\n";
    oss << "  \"differences\": [";
    for (std::size_t i = 0; i < differences.size(); ++i) {
        if (i) oss << ",";
        oss << "\n    " << json_string(differences[i]);
    }
    if (!differences.empty()) oss << "\n  ";
    oss << "]\n}\n";
    return oss.str();
}

// ---------------------------------------------------------------------------
// Canonical deterministic RFC-8259 JSON serialization & parsing
// ---------------------------------------------------------------------------

std::string serialize_layout_json(const AnalogIcLayout& layout) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema\": " << json_string(layout.schema.empty() ? std::string(kLayoutSchema) : layout.schema) << ",\n";
    oss << "  \"name\": " << json_string(layout.name) << ",\n";
    oss << "  \"pdk_id\": " << json_string(layout.pdk_id) << ",\n";
    if (!layout.pdk_manifest.empty()) {
        oss << "  \"pdk_manifest\": " << json_string(layout.pdk_manifest) << ",\n";
    }
    if (!layout.schematic_path.empty()) {
        oss << "  \"schematic_path\": " << json_string(layout.schematic_path) << ",\n";
    }
    oss << "  \"schematic_name\": " << json_string(layout.schematic_name) << ",\n";
    oss << "  \"schematic_revision_sha256\": " << json_string(layout.schematic_revision_sha256) << ",\n";
    oss << "  \"dbu_per_um\": " << layout.dbu_per_um << ",\n";
    oss << "  \"grid_step_dbu\": " << layout.grid_step_dbu << ",\n";
    oss << "  \"top_cell\": " << json_string(layout.top_cell) << ",\n";

    oss << "  \"revision_history\": [";
    for (std::size_t i = 0; i < layout.revision_history.size(); ++i) {
        if (i) oss << ",";
        const auto& r = layout.revision_history[i];
        oss << "\n    {\"layout_revision\": " << r.layout_revision
            << ", \"schematic_revision_sha256\": " << json_string(r.schematic_revision_sha256)
            << ", \"parent_layout_sha256\": " << json_string(r.parent_layout_sha256)
            << ", \"change_summary\": " << json_string(r.change_summary) << "}";
    }
    if (!layout.revision_history.empty()) oss << "\n  ";
    oss << "],\n";

    oss << "  \"cells\": [";
    for (std::size_t ci = 0; ci < layout.cells.size(); ++ci) {
        if (ci) oss << ",";
        const auto& cell = layout.cells[ci];
        oss << "\n    {\n";
        oss << "      \"name\": " << json_string(cell.name) << ",\n";
        oss << "      \"boundary\": ";
        write_rect(oss, cell.boundary);
        oss << ",\n";

        oss << "      \"ports\": [";
        for (std::size_t i = 0; i < cell.ports.size(); ++i) {
            if (i) oss << ",";
            oss << "\n        ";
            write_terminal(oss, cell.ports[i]);
        }
        if (!cell.ports.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"devices\": [";
        for (std::size_t di = 0; di < cell.devices.size(); ++di) {
            if (di) oss << ",";
            const auto& d = cell.devices[di];
            oss << "\n        {\n";
            oss << "          \"instance_id\": " << json_string(d.instance_id) << ",\n";
            oss << "          \"role\": " << json_string(device_role_label(d.role)) << ",\n";
            oss << "          \"schematic_uid_path\": " << json_string(d.schematic_uid_path) << ",\n";
            oss << "          \"schematic_hier_path\": " << json_string(d.schematic_hier_path) << ",\n";
            oss << "          \"device_name\": " << json_string(d.device_name) << ",\n";
            oss << "          \"pcell_name\": " << json_string(d.pcell_name) << ",\n";
            oss << "          \"w_dbu\": " << d.w_dbu << ",\n";
            oss << "          \"l_dbu\": " << d.l_dbu << ",\n";
            oss << "          \"nf\": " << d.nf << ",\n";
            oss << "          \"m_units\": " << d.m_units << ",\n";
            oss << "          \"transform\": ";
            write_transform(oss, d.transform);
            oss << ",\n";
            oss << "          \"local_bbox\": ";
            write_rect(oss, d.local_bbox);
            oss << ",\n";
            oss << "          \"dummy_tie_net\": " << json_string(d.dummy_tie_net) << ",\n";
            oss << "          \"terminals\": [";
            for (std::size_t ti = 0; ti < d.terminals.size(); ++ti) {
                if (ti) oss << ",";
                oss << "\n            ";
                write_terminal(oss, d.terminals[ti]);
            }
            if (!d.terminals.empty()) oss << "\n          ";
            oss << "],\n";
            oss << "          \"shapes\": [";
            for (std::size_t si = 0; si < d.shapes.size(); ++si) {
                if (si) oss << ",";
                oss << "\n            ";
                write_shape(oss, d.shapes[si]);
            }
            if (!d.shapes.empty()) oss << "\n          ";
            oss << "]\n";
            oss << "        }";
        }
        if (!cell.devices.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"subcells\": [";
        for (std::size_t si = 0; si < cell.subcells.size(); ++si) {
            if (si) oss << ",";
            const auto& sc = cell.subcells[si];
            oss << "\n        {\"instance_id\": " << json_string(sc.instance_id)
                << ", \"cell_name\": " << json_string(sc.cell_name)
                << ", \"transform\": ";
            write_transform(oss, sc.transform);
            oss << ", \"net_map\": {";
            bool first_nm = true;
            for (const auto& [k, v] : sc.net_map) {
                if (!first_nm) oss << ", ";
                first_nm = false;
                oss << json_string(k) << ": " << json_string(v);
            }
            oss << "}}";
        }
        if (!cell.subcells.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"well_ties\": [";
        for (std::size_t i = 0; i < cell.well_ties.size(); ++i) {
            if (i) oss << ",";
            const auto& wt = cell.well_ties[i];
            oss << "\n        {\"id\": " << json_string(wt.id)
                << ", \"kind\": " << json_string(well_tie_kind_label(wt.kind))
                << ", \"net\": " << json_string(wt.net)
                << ", \"strap_layer\": ";
            write_layer_purpose(oss, wt.strap_layer);
            oss << ", \"bbox\": ";
            write_rect(oss, wt.bbox);
            oss << ", \"contact_ids\": ";
            write_string_list(oss, wt.contact_ids);
            oss << "}";
        }
        if (!cell.well_ties.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"guard_rings\": [";
        for (std::size_t i = 0; i < cell.guard_rings.size(); ++i) {
            if (i) oss << ",";
            const auto& gr = cell.guard_rings[i];
            oss << "\n        {\"id\": " << json_string(gr.id)
                << ", \"kind\": " << json_string(well_tie_kind_label(gr.kind))
                << ", \"net\": " << json_string(gr.net)
                << ", \"ring_layer\": ";
            write_layer_purpose(oss, gr.ring_layer);
            oss << ", \"outer_bbox\": ";
            write_rect(oss, gr.outer_bbox);
            oss << ", \"ring_width_dbu\": " << gr.ring_width_dbu
                << ", \"enclosed_instances\": ";
            write_string_list(oss, gr.enclosed_instances);
            oss << ", \"contact_ids\": ";
            write_string_list(oss, gr.contact_ids);
            oss << "}";
        }
        if (!cell.guard_rings.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"contacts_vias\": [";
        for (std::size_t i = 0; i < cell.contacts_vias.size(); ++i) {
            if (i) oss << ",";
            const auto& cv = cell.contacts_vias[i];
            oss << "\n        {\"id\": " << json_string(cv.id)
                << ", \"kind\": " << json_string(contact_kind_label(cv.kind))
                << ", \"net\": " << json_string(cv.net)
                << ", \"target_instance_id\": " << json_string(cv.target_instance_id)
                << ", \"target_terminal\": " << json_string(cv.target_terminal)
                << ", \"bottom_layer\": ";
            write_layer_purpose(oss, cv.bottom_layer);
            oss << ", \"top_layer\": ";
            write_layer_purpose(oss, cv.top_layer);
            oss << ", \"center\": ";
            write_point(oss, cv.center);
            oss << ", \"cut_width_dbu\": " << cv.cut_width_dbu
                << ", \"cut_height_dbu\": " << cv.cut_height_dbu
                << ", \"rows\": " << cv.rows
                << ", \"cols\": " << cv.cols
                << ", \"pitch_x_dbu\": " << cv.pitch_x_dbu
                << ", \"pitch_y_dbu\": " << cv.pitch_y_dbu << "}";
        }
        if (!cell.contacts_vias.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"routes\": [";
        for (std::size_t i = 0; i < cell.routes.size(); ++i) {
            if (i) oss << ",";
            const auto& rt = cell.routes[i];
            oss << "\n        {\"id\": " << json_string(rt.id)
                << ", \"net\": " << json_string(rt.net)
                << ", \"layer_purpose\": ";
            write_layer_purpose(oss, rt.layer_purpose);
            oss << ", \"p1\": ";
            write_point(oss, rt.p1);
            oss << ", \"p2\": ";
            write_point(oss, rt.p2);
            oss << ", \"width_dbu\": " << rt.width_dbu
                << ", \"symmetric_mate\": " << (rt.symmetric_mate ? "true" : "false") << "}";
        }
        if (!cell.routes.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"shapes\": [";
        for (std::size_t i = 0; i < cell.shapes.size(); ++i) {
            if (i) oss << ",";
            oss << "\n        ";
            write_shape(oss, cell.shapes[i]);
        }
        if (!cell.shapes.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"matching_groups\": [";
        for (std::size_t i = 0; i < cell.matching_groups.size(); ++i) {
            if (i) oss << ",";
            const auto& mg = cell.matching_groups[i];
            oss << "\n        {\"name\": " << json_string(mg.name)
                << ", \"pattern\": " << json_string(matching_pattern_label(mg.pattern))
                << ", \"axis\": " << json_string(symmetry_axis_label(mg.axis))
                << ", \"axis_coord_dbu\": " << mg.axis_coord_dbu
                << ", \"array_pattern\": " << json_string(mg.array_pattern)
                << ", \"member_schematic_uids\": ";
            write_string_list(oss, mg.member_schematic_uids);
            oss << ", \"member_instances\": {";
            bool first_mi = true;
            for (const auto& [uid, insts] : mg.member_instances) {
                if (!first_mi) oss << ", ";
                first_mi = false;
                oss << json_string(uid) << ": ";
                write_string_list(oss, insts);
            }
            oss << "}, \"dummy_instances\": ";
            write_string_list(oss, mg.dummy_instances);
            oss << ", \"require_dummies\": " << (mg.require_dummies ? "true" : "false")
                << ", \"require_guard_ring\": " << (mg.require_guard_ring ? "true" : "false")
                << ", \"max_centroid_error_dbu\": " << mg.max_centroid_error_dbu << "}";
        }
        if (!cell.matching_groups.empty()) oss << "\n      ";
        oss << "]\n";
        oss << "    }";
    }
    if (!layout.cells.empty()) oss << "\n  ";
    oss << "]\n";
    oss << "}\n";
    return oss.str();
}

std::string compute_layout_sha256(const AnalogIcLayout& layout) {
    return kr::input_sha256(serialize_layout_json(layout));
}

LayoutParseResult parse_layout_json(std::string_view json_text) {
    LayoutParseResult res;
    auto fail = [&](std::string subject, std::string msg) -> LayoutParseResult {
        res.ok = false;
        res.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "",
            std::move(subject), std::move(msg)});
        return res;
    };

    if (json_text.size() > kMaxLayoutBytes) {
        return fail("size", "layout JSON exceeds maximum allowed size");
    }

    JsonValue root;
    std::string perr;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, perr)) {
        return fail("json", "JSON parse error: " + perr);
    }

    static const std::set<std::string> kRootKeys = {
        "schema", "name", "pdk_id", "pdk_manifest", "schematic_path", "schematic_name",
        "schematic_revision_sha256", "dbu_per_um", "grid_step_dbu", "top_cell",
        "revision_history", "cells",
    };
    if (!check_allowed_keys(root, kRootKeys, "layout root", perr)) {
        return fail("root", perr);
    }

    AnalogIcLayout lay;
    if (!get_required_string(root, "schema", lay.schema, perr)) return fail("schema", perr);
    if (lay.schema != kLayoutSchema) {
        return fail("schema", "unsupported schema '" + lay.schema + "'");
    }
    if (!get_optional_string(root, "name", lay.name, perr)) return fail("name", perr);
    if (!get_required_string(root, "pdk_id", lay.pdk_id, perr)) return fail("pdk_id", perr);
    if (!get_optional_string(root, "pdk_manifest", lay.pdk_manifest, perr)) {
        return fail("pdk_manifest", perr);
    }
    if (!get_optional_string(root, "schematic_path", lay.schematic_path, perr)) {
        return fail("schematic_path", perr);
    }
    if (!get_optional_string(root, "schematic_name", lay.schematic_name, perr)) {
        return fail("schematic_name", perr);
    }
    if (!get_required_string(root, "schematic_revision_sha256", lay.schematic_revision_sha256, perr)) {
        return fail("schematic_revision_sha256", perr);
    }
    if (!get_required_i64(root, "dbu_per_um", lay.dbu_per_um, perr)) return fail("dbu_per_um", perr);
    if (!get_required_i64(root, "grid_step_dbu", lay.grid_step_dbu, perr)) {
        return fail("grid_step_dbu", perr);
    }
    if (!get_required_string(root, "top_cell", lay.top_cell, perr)) return fail("top_cell", perr);

    // Revision history
    if (const auto* rh_v = find_field(root, "revision_history")) {
        if (rh_v->kind != JsonValue::Kind::Array) {
            return fail("revision_history", "'revision_history' must be an array");
        }
        static const std::set<std::string> kRevKeys = {
            "layout_revision", "schematic_revision_sha256", "parent_layout_sha256", "change_summary"};
        for (const auto& elem : rh_v->arr_val) {
            if (!check_allowed_keys(elem, kRevKeys, "revision_record", perr)) {
                return fail("revision_history", perr);
            }
            RevisionRecord rr;
            std::int64_t rev_num = 1;
            if (!get_required_i64(elem, "layout_revision", rev_num, perr) || rev_num < 1) {
                return fail("revision_history", "invalid 'layout_revision'");
            }
            rr.layout_revision = static_cast<std::uint64_t>(rev_num);
            if (!get_required_string(elem, "schematic_revision_sha256", rr.schematic_revision_sha256, perr)) {
                return fail("revision_history", perr);
            }
            if (!get_optional_string(elem, "parent_layout_sha256", rr.parent_layout_sha256, perr)) {
                return fail("revision_history", perr);
            }
            if (!get_optional_string(elem, "change_summary", rr.change_summary, perr)) {
                return fail("revision_history", perr);
            }
            lay.revision_history.push_back(std::move(rr));
        }
    }

    // Cells
    const auto* cells_v = find_field(root, "cells");
    if (!cells_v || cells_v->kind != JsonValue::Kind::Array) {
        return fail("cells", "missing required array field 'cells'");
    }

    static const std::set<std::string> kCellKeys = {
        "name", "boundary", "ports", "devices", "subcells", "well_ties",
        "guard_rings", "contacts_vias", "routes", "shapes", "matching_groups",
    };
    static const std::set<std::string> kDevKeys = {
        "instance_id", "role", "schematic_uid_path", "schematic_hier_path", "device_name",
        "pcell_name", "w_dbu", "l_dbu", "nf", "m_units", "transform", "local_bbox",
        "dummy_tie_net", "terminals", "shapes",
    };
    static const std::set<std::string> kSubKeys = {"instance_id", "cell_name", "transform", "net_map"};
    static const std::set<std::string> kWtKeys = {"id", "kind", "net", "strap_layer", "bbox", "contact_ids"};
    static const std::set<std::string> kGrKeys = {
        "id", "kind", "net", "ring_layer", "outer_bbox", "ring_width_dbu",
        "enclosed_instances", "contact_ids"};
    static const std::set<std::string> kCvKeys = {
        "id", "kind", "net", "target_instance_id", "target_terminal", "bottom_layer",
        "top_layer", "center", "cut_width_dbu", "cut_height_dbu", "rows", "cols",
        "pitch_x_dbu", "pitch_y_dbu"};
    static const std::set<std::string> kRtKeys = {
        "id", "net", "layer_purpose", "p1", "p2", "width_dbu", "symmetric_mate"};
    static const std::set<std::string> kMgKeys = {
        "name", "pattern", "axis", "axis_coord_dbu", "array_pattern", "member_schematic_uids",
        "member_instances", "dummy_instances", "require_dummies", "require_guard_ring",
        "max_centroid_error_dbu"};

    for (const auto& cv_obj : cells_v->arr_val) {
        if (!check_allowed_keys(cv_obj, kCellKeys, "cell", perr)) return fail("cells", perr);
        LayoutCell cell;
        if (!get_required_string(cv_obj, "name", cell.name, perr)) return fail("cells", perr);
        if (const auto* bb = find_field(cv_obj, "boundary")) {
            if (!parse_rect(*bb, cell.boundary, perr)) return fail("boundary", perr);
        }

        if (const auto* ports_v = find_field(cv_obj, "ports")) {
            if (ports_v->kind != JsonValue::Kind::Array) return fail("ports", "'ports' must be an array");
            for (const auto& pe : ports_v->arr_val) {
                LayoutTerminal lt;
                if (!parse_terminal(pe, lt, perr)) return fail("ports", perr);
                cell.ports.push_back(std::move(lt));
            }
        }

        if (const auto* devs_v = find_field(cv_obj, "devices")) {
            if (devs_v->kind != JsonValue::Kind::Array) return fail("devices", "'devices' must be an array");
            for (const auto& de : devs_v->arr_val) {
                if (!check_allowed_keys(de, kDevKeys, "device", perr)) return fail("devices", perr);
                PlacedDevice pd;
                if (!get_required_string(de, "instance_id", pd.instance_id, perr)) return fail("devices", perr);
                std::string role_s;
                if (!get_required_string(de, "role", role_s, perr)) return fail("devices", perr);
                const auto parsed_role = parse_device_role(role_s);
                if (!parsed_role) return fail("devices", "invalid device role '" + role_s + "'");
                pd.role = *parsed_role;
                if (!get_optional_string(de, "schematic_uid_path", pd.schematic_uid_path, perr)) {
                    return fail("devices", perr);
                }
                if (!get_optional_string(de, "schematic_hier_path", pd.schematic_hier_path, perr)) {
                    return fail("devices", perr);
                }
                if (!get_required_string(de, "device_name", pd.device_name, perr)) return fail("devices", perr);
                if (!get_optional_string(de, "pcell_name", pd.pcell_name, perr)) return fail("devices", perr);
                if (!get_required_i64(de, "w_dbu", pd.w_dbu, perr)) return fail("devices", perr);
                if (!get_required_i64(de, "l_dbu", pd.l_dbu, perr)) return fail("devices", perr);
                if (!get_optional_int(de, "nf", pd.nf, perr)) return fail("devices", perr);
                if (!get_optional_int(de, "m_units", pd.m_units, perr)) return fail("devices", perr);
                const auto* tf_v = find_field(de, "transform");
                if (!tf_v || !parse_transform(*tf_v, pd.transform, perr)) {
                    return fail("devices", perr.empty() ? "missing 'transform'" : perr);
                }
                const auto* lbb_v = find_field(de, "local_bbox");
                if (!lbb_v || !parse_rect(*lbb_v, pd.local_bbox, perr)) {
                    return fail("devices", perr.empty() ? "missing 'local_bbox'" : perr);
                }
                if (!get_optional_string(de, "dummy_tie_net", pd.dummy_tie_net, perr)) {
                    return fail("devices", perr);
                }
                if (const auto* tv = find_field(de, "terminals")) {
                    if (tv->kind != JsonValue::Kind::Array) return fail("terminals", "'terminals' must be an array");
                    for (const auto& te : tv->arr_val) {
                        LayoutTerminal lt;
                        if (!parse_terminal(te, lt, perr)) return fail("terminals", perr);
                        pd.terminals.push_back(std::move(lt));
                    }
                }
                if (const auto* sv = find_field(de, "shapes")) {
                    if (sv->kind != JsonValue::Kind::Array) return fail("shapes", "'shapes' must be an array");
                    for (const auto& se : sv->arr_val) {
                        LayoutShape sh;
                        if (!parse_shape(se, sh, perr)) return fail("shapes", perr);
                        pd.shapes.push_back(std::move(sh));
                    }
                }
                cell.devices.push_back(std::move(pd));
            }
        }

        if (const auto* subs_v = find_field(cv_obj, "subcells")) {
            if (subs_v->kind != JsonValue::Kind::Array) return fail("subcells", "'subcells' must be an array");
            for (const auto& se : subs_v->arr_val) {
                if (!check_allowed_keys(se, kSubKeys, "subcell", perr)) return fail("subcells", perr);
                PlacedSubcell sc;
                if (!get_required_string(se, "instance_id", sc.instance_id, perr)) return fail("subcells", perr);
                if (!get_required_string(se, "cell_name", sc.cell_name, perr)) return fail("subcells", perr);
                const auto* tf_v = find_field(se, "transform");
                if (!tf_v || !parse_transform(*tf_v, sc.transform, perr)) {
                    return fail("subcells", perr.empty() ? "missing 'transform'" : perr);
                }
                if (!get_string_map(se, "net_map", sc.net_map, perr)) return fail("subcells", perr);
                cell.subcells.push_back(std::move(sc));
            }
        }

        if (const auto* wts_v = find_field(cv_obj, "well_ties")) {
            if (wts_v->kind != JsonValue::Kind::Array) return fail("well_ties", "'well_ties' must be an array");
            for (const auto& we : wts_v->arr_val) {
                if (!check_allowed_keys(we, kWtKeys, "well_tie", perr)) return fail("well_ties", perr);
                WellTie wt;
                if (!get_required_string(we, "id", wt.id, perr)) return fail("well_ties", perr);
                std::string kind_s;
                if (!get_required_string(we, "kind", kind_s, perr)) return fail("well_ties", perr);
                const auto pk = parse_well_tie_kind(kind_s);
                if (!pk) return fail("well_ties", "invalid well_tie kind '" + kind_s + "'");
                wt.kind = *pk;
                if (!get_required_string(we, "net", wt.net, perr)) return fail("well_ties", perr);
                const auto* sl = find_field(we, "strap_layer");
                if (!sl || !parse_layer_purpose(*sl, wt.strap_layer, perr)) {
                    return fail("well_ties", perr.empty() ? "missing 'strap_layer'" : perr);
                }
                const auto* bb = find_field(we, "bbox");
                if (!bb || !parse_rect(*bb, wt.bbox, perr)) {
                    return fail("well_ties", perr.empty() ? "missing 'bbox'" : perr);
                }
                if (!get_string_array(we, "contact_ids", wt.contact_ids, perr)) return fail("well_ties", perr);
                cell.well_ties.push_back(std::move(wt));
            }
        }

        if (const auto* grs_v = find_field(cv_obj, "guard_rings")) {
            if (grs_v->kind != JsonValue::Kind::Array) {
                return fail("guard_rings", "'guard_rings' must be an array");
            }
            for (const auto& ge : grs_v->arr_val) {
                if (!check_allowed_keys(ge, kGrKeys, "guard_ring", perr)) return fail("guard_rings", perr);
                GuardRing gr;
                if (!get_required_string(ge, "id", gr.id, perr)) return fail("guard_rings", perr);
                std::string kind_s;
                if (!get_required_string(ge, "kind", kind_s, perr)) return fail("guard_rings", perr);
                const auto pk = parse_well_tie_kind(kind_s);
                if (!pk) return fail("guard_rings", "invalid guard_ring kind '" + kind_s + "'");
                gr.kind = *pk;
                if (!get_required_string(ge, "net", gr.net, perr)) return fail("guard_rings", perr);
                const auto* rl = find_field(ge, "ring_layer");
                if (!rl || !parse_layer_purpose(*rl, gr.ring_layer, perr)) {
                    return fail("guard_rings", perr.empty() ? "missing 'ring_layer'" : perr);
                }
                const auto* ob = find_field(ge, "outer_bbox");
                if (!ob || !parse_rect(*ob, gr.outer_bbox, perr)) {
                    return fail("guard_rings", perr.empty() ? "missing 'outer_bbox'" : perr);
                }
                if (!get_required_i64(ge, "ring_width_dbu", gr.ring_width_dbu, perr)) {
                    return fail("guard_rings", perr);
                }
                if (!get_string_array(ge, "enclosed_instances", gr.enclosed_instances, perr)) {
                    return fail("guard_rings", perr);
                }
                if (!get_string_array(ge, "contact_ids", gr.contact_ids, perr)) {
                    return fail("guard_rings", perr);
                }
                cell.guard_rings.push_back(std::move(gr));
            }
        }

        if (const auto* cvs_v = find_field(cv_obj, "contacts_vias")) {
            if (cvs_v->kind != JsonValue::Kind::Array) {
                return fail("contacts_vias", "'contacts_vias' must be an array");
            }
            for (const auto& ce : cvs_v->arr_val) {
                if (!check_allowed_keys(ce, kCvKeys, "contact_via", perr)) return fail("contacts_vias", perr);
                ContactVia cv;
                if (!get_required_string(ce, "id", cv.id, perr)) return fail("contacts_vias", perr);
                std::string kind_s;
                if (!get_required_string(ce, "kind", kind_s, perr)) return fail("contacts_vias", perr);
                const auto pk = parse_contact_kind(kind_s);
                if (!pk) return fail("contacts_vias", "invalid contact kind '" + kind_s + "'");
                cv.kind = *pk;
                if (!get_optional_string(ce, "net", cv.net, perr)) return fail("contacts_vias", perr);
                if (!get_optional_string(ce, "target_instance_id", cv.target_instance_id, perr)) {
                    return fail("contacts_vias", perr);
                }
                if (!get_optional_string(ce, "target_terminal", cv.target_terminal, perr)) {
                    return fail("contacts_vias", perr);
                }
                if (const auto* bl = find_field(ce, "bottom_layer")) {
                    if (!parse_layer_purpose(*bl, cv.bottom_layer, perr)) return fail("contacts_vias", perr);
                }
                const auto* tl = find_field(ce, "top_layer");
                if (!tl || !parse_layer_purpose(*tl, cv.top_layer, perr)) {
                    return fail("contacts_vias", perr.empty() ? "missing 'top_layer'" : perr);
                }
                const auto* ctr = find_field(ce, "center");
                if (!ctr || !parse_point(*ctr, cv.center, perr)) {
                    return fail("contacts_vias", perr.empty() ? "missing 'center'" : perr);
                }
                if (!get_required_i64(ce, "cut_width_dbu", cv.cut_width_dbu, perr)) {
                    return fail("contacts_vias", perr);
                }
                if (!get_required_i64(ce, "cut_height_dbu", cv.cut_height_dbu, perr)) {
                    return fail("contacts_vias", perr);
                }
                if (!get_optional_int(ce, "rows", cv.rows, perr)) return fail("contacts_vias", perr);
                if (!get_optional_int(ce, "cols", cv.cols, perr)) return fail("contacts_vias", perr);
                if (!get_optional_i64(ce, "pitch_x_dbu", cv.pitch_x_dbu, perr)) {
                    return fail("contacts_vias", perr);
                }
                if (!get_optional_i64(ce, "pitch_y_dbu", cv.pitch_y_dbu, perr)) {
                    return fail("contacts_vias", perr);
                }
                cell.contacts_vias.push_back(std::move(cv));
            }
        }

        if (const auto* rts_v = find_field(cv_obj, "routes")) {
            if (rts_v->kind != JsonValue::Kind::Array) return fail("routes", "'routes' must be an array");
            for (const auto& re : rts_v->arr_val) {
                if (!check_allowed_keys(re, kRtKeys, "route", perr)) return fail("routes", perr);
                RouteSegment rt;
                if (!get_required_string(re, "id", rt.id, perr)) return fail("routes", perr);
                if (!get_required_string(re, "net", rt.net, perr)) return fail("routes", perr);
                const auto* lp = find_field(re, "layer_purpose");
                if (!lp || !parse_layer_purpose(*lp, rt.layer_purpose, perr)) {
                    return fail("routes", perr.empty() ? "missing 'layer_purpose'" : perr);
                }
                const auto* p1 = find_field(re, "p1");
                if (!p1 || !parse_point(*p1, rt.p1, perr)) {
                    return fail("routes", perr.empty() ? "missing 'p1'" : perr);
                }
                const auto* p2 = find_field(re, "p2");
                if (!p2 || !parse_point(*p2, rt.p2, perr)) {
                    return fail("routes", perr.empty() ? "missing 'p2'" : perr);
                }
                if (!get_required_i64(re, "width_dbu", rt.width_dbu, perr)) return fail("routes", perr);
                if (!get_optional_bool(re, "symmetric_mate", rt.symmetric_mate, perr)) {
                    return fail("routes", perr);
                }
                cell.routes.push_back(std::move(rt));
            }
        }

        if (const auto* shs_v = find_field(cv_obj, "shapes")) {
            if (shs_v->kind != JsonValue::Kind::Array) return fail("shapes", "'shapes' must be an array");
            for (const auto& se : shs_v->arr_val) {
                LayoutShape sh;
                if (!parse_shape(se, sh, perr)) return fail("shapes", perr);
                cell.shapes.push_back(std::move(sh));
            }
        }

        if (const auto* mgs_v = find_field(cv_obj, "matching_groups")) {
            if (mgs_v->kind != JsonValue::Kind::Array) {
                return fail("matching_groups", "'matching_groups' must be an array");
            }
            for (const auto& me : mgs_v->arr_val) {
                if (!check_allowed_keys(me, kMgKeys, "matching_group", perr)) {
                    return fail("matching_groups", perr);
                }
                MatchingGroup mg;
                if (!get_required_string(me, "name", mg.name, perr)) return fail("matching_groups", perr);
                std::string pat_s;
                if (!get_required_string(me, "pattern", pat_s, perr)) return fail("matching_groups", perr);
                const auto pp = parse_matching_pattern(pat_s);
                if (!pp) return fail("matching_groups", "invalid matching pattern '" + pat_s + "'");
                mg.pattern = *pp;
                std::string ax_s;
                if (!get_required_string(me, "axis", ax_s, perr)) return fail("matching_groups", perr);
                const auto pa = parse_symmetry_axis(ax_s);
                if (!pa) return fail("matching_groups", "invalid symmetry axis '" + ax_s + "'");
                mg.axis = *pa;
                if (!get_required_i64(me, "axis_coord_dbu", mg.axis_coord_dbu, perr)) {
                    return fail("matching_groups", perr);
                }
                if (!get_optional_string(me, "array_pattern", mg.array_pattern, perr)) {
                    return fail("matching_groups", perr);
                }
                if (!get_string_array(me, "member_schematic_uids", mg.member_schematic_uids, perr)) {
                    return fail("matching_groups", perr);
                }
                if (const auto* mi = find_field(me, "member_instances")) {
                    if (mi->kind != JsonValue::Kind::Object) {
                        return fail("matching_groups", "'member_instances' must be an object");
                    }
                    for (const auto& [uid, arr] : mi->obj_val) {
                        if (arr.kind != JsonValue::Kind::Array) {
                            return fail("matching_groups", "member_instances values must be string arrays");
                        }
                        std::vector<std::string> ids;
                        for (const auto& item : arr.arr_val) {
                            if (item.kind != JsonValue::Kind::String) {
                                return fail("matching_groups", "member_instances elements must be strings");
                            }
                            ids.push_back(item.str_val);
                        }
                        mg.member_instances[uid] = std::move(ids);
                    }
                }
                if (!get_string_array(me, "dummy_instances", mg.dummy_instances, perr)) {
                    return fail("matching_groups", perr);
                }
                if (!get_optional_bool(me, "require_dummies", mg.require_dummies, perr)) {
                    return fail("matching_groups", perr);
                }
                if (!get_optional_bool(me, "require_guard_ring", mg.require_guard_ring, perr)) {
                    return fail("matching_groups", perr);
                }
                if (!get_optional_i64(me, "max_centroid_error_dbu", mg.max_centroid_error_dbu, perr)) {
                    return fail("matching_groups", perr);
                }
                cell.matching_groups.push_back(std::move(mg));
            }
        }

        lay.cells.push_back(std::move(cell));
    }

    res.ok = true;
    res.layout_sha256 = compute_layout_sha256(lay);
    res.layout = std::move(lay);
    return res;
}

LayoutParseResult read_layout_file(const std::filesystem::path& path) {
    LayoutParseResult res;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        res.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "file",
            "layout file does not exist or is not a regular file"});
        return res;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz > kMaxLayoutBytes) {
        res.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "file",
            "layout file unreadable or exceeds maximum size"});
        return res;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        res.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "file",
            "unable to open layout file for reading"});
        return res;
    }
    std::string content(static_cast<std::size_t>(sz), '\0');
    if (sz > 0 && !ifs.read(content.data(), static_cast<std::streamsize>(sz))) {
        res.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "file",
            "failed reading layout file bytes"});
        return res;
    }
    return parse_layout_json(content);
}

bool write_layout_file(const std::filesystem::path& path,
                       const AnalogIcLayout& layout,
                       std::string* error_out) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    const std::string data = serialize_layout_json(layout);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (error_out) *error_out = "failed to open output layout file for writing";
        return false;
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!ofs) {
        if (error_out) *error_out = "failed writing layout JSON bytes";
        return false;
    }
    return true;
}

AnalogIcLayout record_layout_revision(const AnalogIcLayout& previous_layout,
                                      AnalogIcLayout updated_layout,
                                      std::string_view change_summary) {
    const std::string prev_sha = compute_layout_sha256(previous_layout);
    std::uint64_t next_rev = 1;
    for (const auto& rec : previous_layout.revision_history) {
        next_rev = std::max(next_rev, rec.layout_revision + 1);
    }
    updated_layout.revision_history = previous_layout.revision_history;
    updated_layout.revision_history.push_back(RevisionRecord{
        next_rev,
        updated_layout.schematic_revision_sha256,
        prev_sha,
        std::string(change_summary),
    });
    return updated_layout;
}

// ---------------------------------------------------------------------------
// Deterministic Analog IC Cell Place & Route Engine
// ---------------------------------------------------------------------------

PlaceAndRouteResult place_and_route_analog_cell(const kr::analog_ic::AnalogIcSchematic& schematic,
                                                const kr::pdk::PdkRegistry& registry,
                                                const PlaceAndRouteOptions& options) {
    PlaceAndRouteResult out;

    const auto pdk_opt = registry.find(schematic.pdk_id);
    if (!pdk_opt || !pdk_opt->validation.valid ||
        !pdk_opt->validation.stage_available(kr::pdk::DesignStage::Layout)) {
        out.check.valid = false;
        out.check.redacted = pdk_opt ? pdk_opt->validation.redacted : false;
        out.check.findings.push_back(LayoutFinding{
            FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "pdk",
            "bound PDK is unavailable, invalid, or lacks layout stage authorization"});
        return out;
    }

    kr::analog_ic::NetlistExportOptions exp_opts;
    exp_opts.check.require_simulation_stage = false;
    exp_opts.check.require_lvs_stage = false;
    const auto exported = kr::analog_ic::export_dual_netlists(schematic, registry, exp_opts);
    if (!exported.ok) {
        out.check.valid = false;
        out.check.redacted = pdk_opt->validation.redacted;
        std::string detail = "bound schematic failed pre-layout validation";
        if (!exported.check.findings.empty()) {
            detail += ": " + exported.check.findings.front().message;
        }
        out.check.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schematic",
            std::move(detail)});
        return out;
    }

    const PdkStackContext stack = build_pdk_stack(pdk_opt->validation.manifest);
    if (stack.metal_by_level.empty()) {
        out.check.valid = false;
        out.check.findings.push_back(LayoutFinding{
            FindingCode::InvalidLayerPurpose, FindingSeverity::Error, "", "", "layers",
            "bound PDK declares no metal layers for layout routing"});
        return out;
    }

    const std::int64_t g = stack.grid_step_dbu;
    const std::int64_t unit_sp = ceil_to_even_grid(std::max<std::int64_t>(options.unit_spacing_dbu, 500), g);
    const std::int64_t row_sp = ceil_to_even_grid(std::max<std::int64_t>(options.row_spacing_dbu, 1000), g);

    AnalogIcLayout lay;
    lay.schema = std::string(kLayoutSchema);
    lay.name = options.layout_name.empty() ? (schematic.name + "_layout") : options.layout_name;
    lay.pdk_id = schematic.pdk_id;
    lay.schematic_name = schematic.name;
    lay.schematic_revision_sha256 = exported.revision_sha256;
    lay.dbu_per_um = stack.dbu_per_um;
    lay.grid_step_dbu = g;
    lay.top_cell = options.top_cell_override.empty() ? schematic.top_cell : options.top_cell_override;

    // Index flattened schematic devices by both stable_uid_path and hierarchical_path
    std::map<std::string, const kr::analog_ic::FlattenedDevice*> by_uid;
    std::map<std::string, const kr::analog_ic::FlattenedDevice*> by_hier;
    for (const auto& fd : exported.connectivity.devices) {
        by_uid[fd.stable_uid_path] = &fd;
        by_hier[fd.hierarchical_path] = &fd;
    }

    // Group devices into layout cells (subcell per top-level schematic subcell instance if hierarchical)
    struct CellBucket {
        std::string cell_name;
        std::string subcell_inst_id;
        std::vector<const kr::analog_ic::FlattenedDevice*> devices;
    };
    std::map<std::string, CellBucket> sub_buckets;
    std::vector<const kr::analog_ic::FlattenedDevice*> top_devices;

    for (const auto& fd : exported.connectivity.devices) {
        // hierarchical_path looks like "/X_DIFF/M_INP" or "/R_BIAS"
        std::string_view hp = fd.hierarchical_path;
        if (!hp.empty() && hp.front() == '/') hp.remove_prefix(1);
        const std::size_t slash = hp.find('/');
        if (options.create_subcell_hierarchy && slash != std::string_view::npos) {
            const std::string sub_inst(hp.substr(0, slash));
            auto& b = sub_buckets[sub_inst];
            if (b.cell_name.empty()) {
                b.subcell_inst_id = sub_inst;
                b.cell_name = fd.cell_name + "_" + sub_inst;
            }
            b.devices.push_back(&fd);
        } else {
            top_devices.push_back(&fd);
        }
    }

    // Helper to resolve matching constraints belonging to a given set of devices
    auto build_single_cell = [&](const std::string& cell_name,
                                 const std::vector<const kr::analog_ic::FlattenedDevice*>& devs,
                                 const std::set<std::string>& export_ports) -> LayoutCell {
        LayoutCell cell;
        cell.name = cell_name;

        std::set<std::string> cell_uids;
        for (const auto* d : devs) cell_uids.insert(d->stable_uid_path);

        std::set<std::string> placed_uids;
        int contact_seq = 0;
        int route_seq = 0;
        int via_seq = 0;
        int gr_seq = 0;
        int wt_seq = 0;
        std::int64_t cursor_y = 0;

        // 1. Place matching constraint groups belonging to this cell
        for (const auto& mc : options.matching_constraints) {
            std::vector<const kr::analog_ic::FlattenedDevice*> members;
            for (const auto& target : mc.schematic_targets) {
                const kr::analog_ic::FlattenedDevice* fd = nullptr;
                if (const auto it = by_uid.find(target); it != by_uid.end()) fd = it->second;
                else if (const auto it2 = by_hier.find(target); it2 != by_hier.end()) fd = it2->second;
                if (fd && cell_uids.contains(fd->stable_uid_path) &&
                    !placed_uids.contains(fd->stable_uid_path)) {
                    members.push_back(fd);
                }
            }
            if (members.size() < 2) continue;

            // Compute total fingers per member and choose unit finger count
            std::vector<int> total_fingers;
            int min_tf = std::numeric_limits<int>::max();
            for (const auto* m : members) {
                const int tf = std::max(1, m->params.nf * m->params.m);
                total_fingers.push_back(tf);
                min_tf = std::min(min_tf, tf);
            }

            const std::string bulk_net = mc.guard_ring_net.empty()
                                             ? find_bulk_net(*members.front())
                                             : mc.guard_ring_net;
            const WellTieKind well_kind =
                (members.front()->category == kr::analog_ic::DeviceCategory::MosfetP)
                    ? WellTieKind::NwellTap
                    : WellTieKind::SubstratePsub;

            // Decide 2D grid of member indices: pattern_grid[row][col] = member index (0..members.size()-1)
            std::vector<std::vector<std::size_t>> grid;
            std::vector<int> unit_nf_per_member(members.size(), 1);
            std::string array_pattern;

            if (mc.pattern == MatchingPattern::CommonCentroid2D && members.size() == 2) {
                // 2x2 AB|BA common centroid (each member placed twice)
                const int u0 = std::max(1, total_fingers[0] / 2);
                const int u1 = std::max(1, total_fingers[1] / 2);
                unit_nf_per_member[0] = u0;
                unit_nf_per_member[1] = u1;
                grid = {{0, 1}, {1, 0}};
                array_pattern = "AB|BA";
            } else if (mc.pattern == MatchingPattern::CommonCentroid1D && members.size() == 2) {
                if (total_fingers[0] == total_fingers[1] && total_fingers[0] >= 2) {
                    // ABBA 1D common centroid
                    unit_nf_per_member[0] = total_fingers[0] / 2;
                    unit_nf_per_member[1] = total_fingers[1] / 2;
                    grid = {{0, 1, 1, 0}};
                    array_pattern = "ABBA";
                } else if (total_fingers[1] == 2 * total_fingers[0]) {
                    // 1:2 current mirror BAB common centroid
                    unit_nf_per_member[0] = total_fingers[0];
                    unit_nf_per_member[1] = total_fingers[0];
                    grid = {{1, 0, 1}};
                    array_pattern = "BAB";
                } else if (total_fingers[0] == 2 * total_fingers[1]) {
                    // 2:1 current mirror ABA common centroid
                    unit_nf_per_member[0] = total_fingers[1];
                    unit_nf_per_member[1] = total_fingers[1];
                    grid = {{0, 1, 0}};
                    array_pattern = "ABA";
                } else {
                    // General 1D palindrome ABBA with unit_nf = 1 (adjust remaining on units)
                    unit_nf_per_member[0] = std::max(1, total_fingers[0] / 2);
                    unit_nf_per_member[1] = std::max(1, total_fingers[1] / 2);
                    grid = {{0, 1, 1, 0}};
                    array_pattern = "ABBA";
                }
            } else if (mc.pattern == MatchingPattern::AxialSymmetry && members.size() == 2) {
                unit_nf_per_member[0] = total_fingers[0];
                unit_nf_per_member[1] = total_fingers[1];
                if (mc.axis == SymmetryAxis::Vertical) {
                    grid = {{0, 1}};
                } else {
                    grid = {{0}, {1}};
                }
                array_pattern = "A|B";
            } else {
                // Interdigitated ABAB...
                const int reps = std::max(1, std::min(min_tf, 2));
                std::vector<std::size_t> row;
                for (int r = 0; r < reps; ++r) {
                    for (std::size_t mi = 0; mi < members.size(); ++mi) {
                        row.push_back(mi);
                        unit_nf_per_member[mi] = std::max(1, total_fingers[mi] / reps);
                        array_pattern.push_back(static_cast<char>('A' + (mi % 26)));
                    }
                }
                grid = {row};
            }

            // Build prototype unit for uniform cell sizing
            const PlacedDevice proto = build_device_unit(
                *members.front(), "proto", DeviceRole::Active, unit_nf_per_member[0], 1, stack, bulk_net);
            const std::int64_t cell_w = proto.local_bbox.width();
            const std::int64_t cell_h = proto.local_bbox.height();
            const std::int64_t pitch_x = ceil_to_even_grid(cell_w + unit_sp, g);
            const std::int64_t pitch_y = ceil_to_even_grid(cell_h + row_sp, g);

            const std::size_t n_rows = grid.size();
            const std::size_t n_cols = grid.front().size();
            const std::size_t pad_cols = mc.add_dummies ? 1 : 0;
            const std::size_t total_cols = n_cols + 2 * pad_cols;

            // Compute exact symmetry axis coordinate on the PDK grid
            const std::int64_t array_w =
                static_cast<std::int64_t>(total_cols - 1) * pitch_x + cell_w;
            const std::int64_t array_h =
                static_cast<std::int64_t>(n_rows - 1) * pitch_y + cell_h;
            const std::int64_t base_x = ceil_to_even_grid(2000, g);
            const std::int64_t base_y = ceil_to_even_grid(cursor_y + 2000, g);

            const std::int64_t axis_x = snap_to_grid(base_x + array_w / 2, g);
            const std::int64_t axis_y = snap_to_grid(base_y + array_h / 2, g);

            MatchingGroup mg;
            mg.name = mc.name.empty() ? ("match_" + std::to_string(cell.matching_groups.size() + 1)) : mc.name;
            mg.pattern = mc.pattern;
            mg.axis = mc.axis;
            mg.axis_coord_dbu = (mc.axis == SymmetryAxis::Vertical) ? axis_x : axis_y;
            mg.array_pattern = array_pattern;
            mg.require_dummies = mc.add_dummies;
            mg.require_guard_ring = mc.add_guard_ring && options.add_guard_rings;
            mg.max_centroid_error_dbu = 0;
            for (const auto* m : members) {
                mg.member_schematic_uids.push_back(m->stable_uid_path);
                placed_uids.insert(m->stable_uid_path);
            }

            // Track remaining fingers per member so exact sum(nf * m_units) matches schematic
            std::vector<int> units_per_member(members.size(), 0);
            for (const auto& row : grid) {
                for (std::size_t mi : row) ++units_per_member[mi];
            }
            std::vector<int> seen_per_member(members.size(), 0);
            std::vector<int> allocated_fingers(members.size(), 0);
            std::vector<std::string> enclosed;

            bool has_group_bb = false;
            RectDbu group_bb{};
            auto expand_group = [&](const RectDbu& r) {
                if (!has_group_bb) {
                    group_bb = r;
                    has_group_bb = true;
                } else {
                    group_bb.x1 = std::min(group_bb.x1, r.x1);
                    group_bb.y1 = std::min(group_bb.y1, r.y1);
                    group_bb.x2 = std::max(group_bb.x2, r.x2);
                    group_bb.y2 = std::max(group_bb.y2, r.y2);
                }
            };

            for (std::size_t r = 0; r < n_rows; ++r) {
                const std::int64_t y_slot = base_y + static_cast<std::int64_t>(r) * pitch_y;
                const bool top_half_h = (mc.axis == SymmetryAxis::Horizontal) && (r * 2 + 1 > n_rows);

                // Optional left dummy
                if (mc.add_dummies) {
                    const std::string did = mg.name + "_DUM_L_r" + std::to_string(r);
                    PlacedDevice dum = build_device_unit(
                        *members.front(), did, DeviceRole::Dummy, unit_nf_per_member[0], 1, stack, bulk_net);
                    dum.transform = {base_x, y_slot, top_half_h ? Orientation::MX : Orientation::R0};
                    if (top_half_h) dum.transform.y_dbu = y_slot + dum.local_bbox.height();
                    expand_group(apply_transform(dum.transform, dum.local_bbox));
                    mg.dummy_instances.push_back(did);
                    enclosed.push_back(did);
                    cell.devices.push_back(std::move(dum));
                }

                // Active units in row
                for (std::size_t c = 0; c < n_cols; ++c) {
                    const std::size_t mi = grid[r][c];
                    const auto* fdev = members[mi];
                    const int idx = seen_per_member[mi]++;
                    int this_nf = unit_nf_per_member[mi];
                    if (idx + 1 == units_per_member[mi]) {
                        const int rem = total_fingers[mi] - allocated_fingers[mi];
                        if (rem >= 1) this_nf = rem;
                    }
                    allocated_fingers[mi] += this_nf;

                    const std::int64_t x_slot =
                        base_x + static_cast<std::int64_t>(c + pad_cols) * pitch_x;
                    const std::string uid_inst = fdev->instance_id + "_u" + std::to_string(idx);
                    PlacedDevice pd = build_device_unit(
                        *fdev, uid_inst, DeviceRole::Active, this_nf, 1, stack, bulk_net);

                    // Compute mirror orientation for exact axial symmetry
                    const bool right_half_v =
                        (mc.axis == SymmetryAxis::Vertical) && (2 * c + 1 > n_cols);
                    Orientation ori = Orientation::R0;
                    if (right_half_v) ori = Orientation::MY;
                    else if (top_half_h) ori = Orientation::MX;

                    // Position so transformed bbox lands exactly on [x_slot, x_slot + cell_w] x [y_slot, y_slot + cell_h]
                    const std::int64_t w = pd.local_bbox.width();
                    const std::int64_t h = pd.local_bbox.height();
                    const std::int64_t cx_slot = x_slot + cell_w / 2;
                    const std::int64_t cy_slot = y_slot + cell_h / 2;
                    const std::int64_t tx = (ori == Orientation::MY)
                                                ? snap_to_grid(cx_slot + w / 2, g)
                                                : snap_to_grid(cx_slot - w / 2, g);
                    const std::int64_t ty = (ori == Orientation::MX)
                                                ? snap_to_grid(cy_slot + h / 2, g)
                                                : snap_to_grid(cy_slot - h / 2, g);
                    pd.transform = {tx, ty, ori};

                    expand_group(apply_transform(pd.transform, pd.local_bbox));
                    add_contacts_for_device(cell, pd, fdev->category, stack, contact_seq);
                    mg.member_instances[fdev->stable_uid_path].push_back(uid_inst);
                    enclosed.push_back(uid_inst);
                    cell.devices.push_back(std::move(pd));
                }

                // Optional right dummy
                if (mc.add_dummies) {
                    const std::string did = mg.name + "_DUM_R_r" + std::to_string(r);
                    PlacedDevice dum = build_device_unit(
                        *members.front(), did, DeviceRole::Dummy, unit_nf_per_member[0], 1, stack, bulk_net);
                    const std::int64_t x_slot =
                        base_x + static_cast<std::int64_t>(n_cols + pad_cols) * pitch_x;
                    if (mc.axis == SymmetryAxis::Vertical) {
                        dum.transform = {snap_to_grid(x_slot + dum.local_bbox.width(), g),
                                         y_slot, Orientation::MY};
                    } else {
                        dum.transform = {x_slot,
                                         top_half_h ? (y_slot + dum.local_bbox.height()) : y_slot,
                                         top_half_h ? Orientation::MX : Orientation::R0};
                    }
                    expand_group(apply_transform(dum.transform, dum.local_bbox));
                    mg.dummy_instances.push_back(did);
                    enclosed.push_back(did);
                    cell.devices.push_back(std::move(dum));
                }
            }

            if (mg.require_guard_ring && has_group_bb) {
                const std::string gr_id = "GR_" + mg.name + "_" + std::to_string(++gr_seq);
                add_guard_ring_for_group(cell, gr_id, well_kind, bulk_net, group_bb, enclosed,
                                         stack, contact_seq);
                cursor_y = cell.guard_rings.back().outer_bbox.y2 + row_sp;
            } else if (has_group_bb) {
                cursor_y = group_bb.y2 + row_sp;
            }
            cell.matching_groups.push_back(std::move(mg));
        }

        // 2. Place any remaining non-grouped devices in a clean row
        std::int64_t row_x = ceil_to_even_grid(2000, g);
        std::int64_t row_max_h = 0;
        for (const auto* fdev : devs) {
            if (placed_uids.contains(fdev->stable_uid_path)) continue;
            PlacedDevice pd = build_device_unit(
                *fdev, fdev->instance_id, DeviceRole::Active,
                fdev->params.nf, fdev->params.m, stack, "");
            pd.transform = {row_x, ceil_to_even_grid(cursor_y + 1000, g), Orientation::R0};
            const RectDbu wb = apply_transform(pd.transform, pd.local_bbox);
            add_contacts_for_device(cell, pd, fdev->category, stack, contact_seq);
            row_x = ceil_to_even_grid(wb.x2 + unit_sp, g);
            row_max_h = std::max(row_max_h, wb.height());
            cell.devices.push_back(std::move(pd));
        }
        if (row_max_h > 0) cursor_y += row_max_h + row_sp + 1000;

        // 3. Ensure explicit well/substrate ties for every MOSFET bulk domain in this cell
        if (options.add_well_ties) {
            std::set<std::string> nmos_bulks;
            std::set<std::string> pmos_bulks;
            for (const auto* fdev : devs) {
                if (fdev->category == kr::analog_ic::DeviceCategory::MosfetN) {
                    nmos_bulks.insert(find_bulk_net(*fdev));
                } else if (fdev->category == kr::analog_ic::DeviceCategory::MosfetP) {
                    pmos_bulks.insert(find_bulk_net(*fdev));
                }
            }
            std::int64_t tie_x = ceil_to_even_grid(2000, g);
            const std::int64_t tie_y = ceil_to_even_grid(cursor_y + 1000, g);
            for (const auto& bnet : nmos_bulks) {
                add_well_tie_tap(cell, "WT_PSUB_" + std::to_string(++wt_seq),
                                 WellTieKind::SubstratePsub, bnet, {tie_x, tie_y}, stack, contact_seq);
                tie_x = ceil_to_even_grid(cell.well_ties.back().bbox.x2 + unit_sp, g);
            }
            for (const auto& bnet : pmos_bulks) {
                add_well_tie_tap(cell, "WT_NWELL_" + std::to_string(++wt_seq),
                                 WellTieKind::NwellTap, bnet, {tie_x, tie_y}, stack, contact_seq);
                tie_x = ceil_to_even_grid(cell.well_ties.back().bbox.x2 + unit_sp, g);
            }
        }

        // 4. Route multi-layer Manhattan interconnects and create cell ports
        if (options.route_nets) {
            route_cell_nets(cell, export_ports, stack, route_seq, via_seq);
        }

        cell.boundary = compute_cell_bbox(cell, g);
        return cell;
    };

    // Determine nets that cross subcell boundaries so subcells expose them as ports
    std::map<std::string, std::set<std::string>> net_to_buckets;
    for (const auto& [sub_id, bucket] : sub_buckets) {
        for (const auto* fd : bucket.devices) {
            for (const auto& t : fd->terminals) {
                if (!t.net.empty()) net_to_buckets[t.net].insert(sub_id);
            }
        }
    }
    for (const auto* fd : top_devices) {
        for (const auto& t : fd->terminals) {
            if (!t.net.empty()) net_to_buckets[t.net].insert("__TOP__");
        }
    }
    std::set<std::string> top_port_set(exported.connectivity.top_ports.begin(),
                                       exported.connectivity.top_ports.end());
    for (const auto& sr : exported.connectivity.supplies) top_port_set.insert(sr.name);

    // Build all child layout cells
    std::map<std::string, LayoutCell> built_subcells;
    for (const auto& [sub_id, bucket] : sub_buckets) {
        std::set<std::string> sub_ports;
        for (const auto* fd : bucket.devices) {
            for (const auto& t : fd->terminals) {
                if (t.net.empty()) continue;
                if (top_port_set.contains(t.net) || net_to_buckets[t.net].size() > 1) {
                    sub_ports.insert(t.net);
                }
            }
        }
        LayoutCell sc = build_single_cell(bucket.cell_name, bucket.devices, sub_ports);
        built_subcells[sub_id] = sc;
        lay.cells.push_back(std::move(sc));
    }

    // Build top cell containing top-level devices + PlacedSubcell instances + top-level routing
    LayoutCell top_cell = build_single_cell(lay.top_cell, top_devices, top_port_set);

    const RectDbu top_dev_bb = compute_cell_bbox(top_cell, g);
    std::int64_t sub_x = ceil_to_even_grid(2000, g);
    const std::int64_t sub_y = ceil_to_even_grid(top_dev_bb.y2 + row_sp * 2, g);

    int top_route_seq = static_cast<int>(top_cell.routes.size()) + 1000;
    int top_via_seq = static_cast<int>(top_cell.contacts_vias.size()) + 1000;

    // Place each subcell cleanly on-grid and collect top-level inter-subcell pin anchors
    std::map<std::string, std::vector<PointDbu>> top_inter_pins;
    for (const auto& pt : top_cell.ports) {
        top_inter_pins[pt.net].push_back({snap_to_grid(pt.bbox.center_x2() / 2, g),
                                          snap_to_grid(pt.bbox.center_y2() / 2, g)});
    }

    for (const auto& [sub_id, sc] : built_subcells) {
        PlacedSubcell psc;
        psc.instance_id = sub_id;
        psc.cell_name = sc.name;
        psc.transform = {snap_to_grid(sub_x - sc.boundary.x1, g),
                         snap_to_grid(sub_y - sc.boundary.y1, g), Orientation::R0};
        for (const auto& port : sc.ports) {
            psc.net_map[port.name] = port.net;
            const RectDbu wb = apply_transform(psc.transform, port.bbox);
            top_inter_pins[port.net].push_back({snap_to_grid(wb.center_x2() / 2, g),
                                                snap_to_grid(wb.center_y2() / 2, g)});
        }
        const RectDbu placed_bb = apply_transform(psc.transform, sc.boundary);
        sub_x = ceil_to_even_grid(placed_bb.x2 + unit_sp * 2, g);
        top_cell.subcells.push_back(std::move(psc));
    }

    // Route top-level inter-subcell connections on met2/met3
    if (options.route_nets && !top_cell.subcells.empty()) {
        const LayerPurposeRef met1 = stack.metal_by_level.contains(1)
                                         ? stack.metal_by_level.at(1)
                                         : stack.metal_by_level.begin()->second;
        const LayerPurposeRef met2 = stack.metal_by_level.contains(2)
                                         ? stack.metal_by_level.at(2)
                                         : met1;
        const LayerPurposeRef met3 = stack.metal_by_level.contains(3)
                                         ? stack.metal_by_level.at(3)
                                         : met2;
        const std::int64_t w_m2 = ceil_to_even_grid(layer_min_width(stack, met2, 300), g);
        const std::int64_t w_m3 = ceil_to_even_grid(layer_min_width(stack, met3, 300), g);
        const std::int64_t pitch_y = ceil_to_even_grid(
            w_m3 + layer_min_spacing(stack, met3, 300) + w_m2, g);
        const std::int64_t cut_sz = ceil_to_even_grid(std::max<std::int64_t>(200, g * 2), g);

        std::int64_t top_y = sub_y;
        for (const auto& [sub_id, sc] : built_subcells) {
            (void)sub_id;
            top_y = std::max(top_y, sub_y + sc.boundary.height());
        }
        std::int64_t trunk_y = ceil_to_even_grid(top_y + pitch_y * 2, g);

        for (auto& [net, pts] : top_inter_pins) {
            std::sort(pts.begin(), pts.end());
            pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
            if (pts.size() < 2) continue;

            std::int64_t min_x = pts.front().x;
            std::int64_t max_x = pts.front().x;
            for (const auto& pt : pts) {
                min_x = std::min(min_x, pt.x);
                max_x = std::max(max_x, pt.x);
            }
            if (min_x == max_x) continue;

            RouteSegment trunk;
            trunk.id = "top_rt_" + std::to_string(++top_route_seq);
            trunk.net = net;
            trunk.layer_purpose = met3;
            trunk.p1 = {min_x, trunk_y};
            trunk.p2 = {max_x, trunk_y};
            trunk.width_dbu = w_m3;
            top_cell.routes.push_back(std::move(trunk));

            for (const auto& pt : pts) {
                if (pt.y != trunk_y) {
                    RouteSegment br;
                    br.id = "top_rt_" + std::to_string(++top_route_seq);
                    br.net = net;
                    br.layer_purpose = met2;
                    br.p1 = pt;
                    br.p2 = {pt.x, trunk_y};
                    br.width_dbu = w_m2;
                    top_cell.routes.push_back(std::move(br));
                }
                if (met3 != met2) {
                    ContactVia v;
                    v.id = "top_via_" + std::to_string(++top_via_seq);
                    v.kind = ContactKind::Via;
                    v.net = net;
                    v.bottom_layer = met2;
                    v.top_layer = met3;
                    v.center = {pt.x, trunk_y};
                    v.cut_width_dbu = cut_sz;
                    v.cut_height_dbu = cut_sz;
                    v.rows = 1;
                    v.cols = 1;
                    v.pitch_x_dbu = cut_sz * 2;
                    v.pitch_y_dbu = cut_sz * 2;
                    top_cell.contacts_vias.push_back(std::move(v));
                }
            }
            trunk_y = snap_to_grid(trunk_y + pitch_y, g);
        }
    }

    // Expand top boundary to include all placed subcells
    RectDbu final_top_bb = compute_cell_bbox(top_cell, g);
    for (const auto& psc : top_cell.subcells) {
        const auto it = std::find_if(lay.cells.begin(), lay.cells.end(),
                                     [&](const LayoutCell& c) { return c.name == psc.cell_name; });
        if (it != lay.cells.end()) {
            const RectDbu sb = apply_transform(psc.transform, it->boundary);
            final_top_bb.x1 = std::min(final_top_bb.x1, sb.x1);
            final_top_bb.y1 = std::min(final_top_bb.y1, sb.y1);
            final_top_bb.x2 = std::max(final_top_bb.x2, sb.x2);
            final_top_bb.y2 = std::max(final_top_bb.y2, sb.y2);
        }
    }
    top_cell.boundary = {snap_to_grid(final_top_bb.x1, g), snap_to_grid(final_top_bb.y1, g),
                         snap_to_grid(final_top_bb.x2, g), snap_to_grid(final_top_bb.y2, g)};
    lay.cells.push_back(std::move(top_cell));

    lay.revision_history.push_back(RevisionRecord{
        1,
        lay.schematic_revision_sha256,
        "",
        options.change_summary,
    });

    out.layout_sha256 = compute_layout_sha256(lay);
    out.check = check_analog_ic_layout(lay, schematic, registry);
    out.ok = out.check.valid;
    out.layout = std::move(lay);
    return out;
}

// ---------------------------------------------------------------------------
// Comprehensive Layout Verification Checker
// ---------------------------------------------------------------------------

LayoutCheckResult check_analog_ic_layout(const AnalogIcLayout& layout,
                                         const kr::analog_ic::AnalogIcSchematic& schematic,
                                         const kr::pdk::PdkRegistry& registry,
                                         const LayoutCheckOptions& options) {
    LayoutCheckResult res;
    res.layout_sha256 = compute_layout_sha256(layout);
    res.schematic_revision_sha256 = layout.schematic_revision_sha256;
    res.expected_schematic_revision_sha256 = kr::analog_ic::compute_revision_sha256(schematic);
    res.pdk_id = layout.pdk_id;
    res.cell_count = layout.cells.size();

    auto add_finding = [&](FindingCode code,
                           FindingSeverity sev,
                           std::string cell,
                           std::string inst,
                           std::string subj,
                           std::string msg) {
        res.findings.push_back(LayoutFinding{
            code, sev, std::move(cell), std::move(inst), std::move(subj), std::move(msg)});
    };

    if (layout.schema != kLayoutSchema) {
        add_finding(FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schema",
                    "unsupported layout schema '" + layout.schema + "'");
    }
    if (layout.top_cell.empty()) {
        add_finding(FindingCode::HierarchyError, FindingSeverity::Error, "", "", "top_cell",
                    "layout top_cell must not be empty");
    }
    if (layout.dbu_per_um <= 0 || layout.grid_step_dbu <= 0) {
        add_finding(FindingCode::OffGridShape, FindingSeverity::Error, "", "", "grid",
                    "dbu_per_um and grid_step_dbu must be positive integers");
    }

    // 1. PDK availability, redaction, and grid alignment
    const auto pdk_opt = registry.find(layout.pdk_id);
    if (!pdk_opt || !pdk_opt->validation.valid) {
        res.redacted = pdk_opt ? pdk_opt->validation.redacted : false;
        add_finding(FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "pdk",
                    "bound PDK is unregistered or failed offline validation");
        res.valid = false;
        return res;
    }

    const auto& pdk = *pdk_opt;
    res.redacted = pdk.validation.redacted;
    res.pdk_fingerprint_sha256 = pdk.validation.kit_fingerprint_sha256;
    if (options.require_layout_stage &&
        !pdk.validation.stage_available(kr::pdk::DesignStage::Layout)) {
        add_finding(FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "layout_stage",
                    "bound PDK does not authorize the layout design stage");
    }

    const PdkStackContext stack = build_pdk_stack(pdk.validation.manifest);
    const std::int64_t pdk_step = expected_pdk_grid_step_dbu(pdk.validation.manifest.grid);
    if (layout.dbu_per_um != pdk.validation.manifest.grid.dbu_per_um ||
        (pdk_step > 0 && (layout.grid_step_dbu <= 0 || layout.grid_step_dbu % pdk_step != 0))) {
        add_finding(FindingCode::OffGridShape, FindingSeverity::Error, "", "", "grid",
                    "layout DBU or grid step does not align with PDK manufacturing grid");
    }
    const std::int64_t g = std::max<std::int64_t>(1, pdk_step > 0 ? pdk_step : layout.grid_step_dbu);

    // 2. Schematic revision drift check & flattened schematic connectivity
    if (options.require_schematic_revision_match &&
        layout.schematic_revision_sha256 != res.expected_schematic_revision_sha256) {
        add_finding(FindingCode::SchematicRevisionDrift, FindingSeverity::Error, "", "",
                    "schematic_revision_sha256",
                    "layout schematic_revision_sha256 differs from current schematic revision");
    }

    kr::analog_ic::NetlistExportOptions exp_opts;
    exp_opts.check.require_simulation_stage = false;
    exp_opts.check.require_lvs_stage = false;
    const auto schem_export = kr::analog_ic::export_dual_netlists(schematic, registry, exp_opts);
    const auto pdk_dev_catalog = kr::analog_ic::load_pdk_device_catalog(pdk);

    // 3. Cell table & hierarchy cycle check
    std::map<std::string, const LayoutCell*> cell_map;
    for (const auto& cell : layout.cells) {
        if (cell.name.empty()) {
            add_finding(FindingCode::HierarchyError, FindingSeverity::Error, "", "", "cell",
                        "layout cell has empty name");
            continue;
        }
        if (cell_map.contains(cell.name)) {
            add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cell.name, "", "cell",
                        "duplicate layout cell name '" + cell.name + "'");
            continue;
        }
        cell_map[cell.name] = &cell;
    }

    if (!cell_map.contains(layout.top_cell)) {
        add_finding(FindingCode::HierarchyError, FindingSeverity::Error, layout.top_cell, "", "top_cell",
                    "top_cell '" + layout.top_cell + "' not found in layout cells");
        res.valid = false;
        return res;
    }

    // DFS hierarchy traversal for cycle detection & active device collection
    struct FlattenedPlaced {
        std::string cell_name;
        std::string instance_path;
        const PlacedDevice* dev = nullptr;
    };
    std::vector<FlattenedPlaced> flat_active;
    std::set<std::string> visited_cells;
    std::set<std::string> on_stack;

    auto traverse = [&](auto&& self, const std::string& cname, const std::string& prefix) -> void {
        if (on_stack.contains(cname)) {
            add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cname, prefix, "cycle",
                        "cyclic subcell instantiation involving '" + cname + "'");
            return;
        }
        const auto it = cell_map.find(cname);
        if (it == cell_map.end()) {
            add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cname, prefix, "subcell",
                        "referenced subcell '" + cname + "' does not exist");
            return;
        }
        on_stack.insert(cname);
        visited_cells.insert(cname);
        const LayoutCell& cell = *it->second;
        for (const auto& d : cell.devices) {
            if (d.role == DeviceRole::Active) {
                flat_active.push_back({cname, prefix + "/" + d.instance_id, &d});
            }
        }
        for (const auto& sc : cell.subcells) {
            self(self, sc.cell_name, prefix + "/" + sc.instance_id);
        }
        on_stack.erase(cname);
    };
    traverse(traverse, layout.top_cell, "");

    // Helper lambdas for grid and layer validation
    auto check_coord = [&](const std::string& cell, const std::string& inst,
                           const std::string& subj, std::int64_t v) {
        if (!is_on_grid(v, g)) {
            add_finding(FindingCode::OffGridShape, FindingSeverity::Error, cell, inst, subj,
                        "coordinate " + std::to_string(v) + " DBU is off PDK grid step " +
                            std::to_string(g) + " DBU");
        }
    };
    auto check_point_grid = [&](const std::string& cell, const std::string& inst,
                                const std::string& subj, PointDbu p) {
        if (!is_on_grid(p.x, g) || !is_on_grid(p.y, g)) {
            add_finding(FindingCode::OffGridShape, FindingSeverity::Error, cell, inst, subj,
                        "point (" + std::to_string(p.x) + "," + std::to_string(p.y) +
                            ") is off PDK grid step " + std::to_string(g) + " DBU");
        }
    };
    auto check_rect_grid = [&](const std::string& cell, const std::string& inst,
                               const std::string& subj, const RectDbu& r) {
        if (!r.valid()) {
            add_finding(FindingCode::OffGridShape, FindingSeverity::Error, cell, inst, subj,
                        "degenerate or inverted bounding box");
            return;
        }
        if (!is_on_grid(r.x1, g) || !is_on_grid(r.y1, g) ||
            !is_on_grid(r.x2, g) || !is_on_grid(r.y2, g)) {
            add_finding(FindingCode::OffGridShape, FindingSeverity::Error, cell, inst, subj,
                        "bounding box is off PDK grid step " + std::to_string(g) + " DBU");
        }
    };
    auto check_layer = [&](const std::string& cell, const std::string& inst,
                           const std::string& subj, const LayerPurposeRef& lp,
                           std::optional<std::int64_t> width_dbu = std::nullopt) -> const PdkLayerInfo* {
        const auto lit = stack.layers.find(lp);
        if (lit == stack.layers.end()) {
            add_finding(FindingCode::InvalidLayerPurpose, FindingSeverity::Error, cell, inst, subj,
                        "layer/purpose '" + lp.layer + "/" + lp.purpose +
                            "' is not declared in the bound PDK");
            return nullptr;
        }
        if (options.check_min_width && width_dbu.has_value() &&
            lit->second.min_width_dbu > 0 && *width_dbu < lit->second.min_width_dbu) {
            add_finding(FindingCode::InvalidLayerPurpose, FindingSeverity::Error, cell, inst, subj,
                        "width " + std::to_string(*width_dbu) + " DBU is below PDK min width " +
                            std::to_string(lit->second.min_width_dbu) + " DBU on '" + lp.layer + "'");
        }
        return &lit->second;
    };

    // 4. Per-cell checks
    for (const auto& cell : layout.cells) {
        check_rect_grid(cell.name, "", "boundary", cell.boundary);

        std::set<std::string> dev_ids;
        std::map<std::string, const PlacedDevice*> dev_map;
        for (const auto& d : cell.devices) {
            if (d.role == DeviceRole::Active) ++res.active_device_count;
            else ++res.dummy_device_count;

            if (d.instance_id.empty() || !dev_ids.insert(d.instance_id).second) {
                add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                            d.instance_id, "device", "empty or duplicate device instance_id");
            }
            dev_map[d.instance_id] = &d;

            check_point_grid(cell.name, d.instance_id, "transform",
                             {d.transform.x_dbu, d.transform.y_dbu});
            check_coord(cell.name, d.instance_id, "w_dbu", d.w_dbu);
            check_coord(cell.name, d.instance_id, "l_dbu", d.l_dbu);
            check_rect_grid(cell.name, d.instance_id, "local_bbox", d.local_bbox);

            for (const auto& sh : d.shapes) {
                check_rect_grid(cell.name, d.instance_id, "shape:" + sh.id, sh.bbox);
                const std::int64_t min_dim = std::min(sh.bbox.width(), sh.bbox.height());
                check_layer(cell.name, d.instance_id, "shape:" + sh.id, sh.layer_purpose, min_dim);
            }
            for (const auto& t : d.terminals) {
                check_rect_grid(cell.name, d.instance_id, "terminal:" + t.name, t.bbox);
                const std::int64_t min_dim = std::min(t.bbox.width(), t.bbox.height());
                check_layer(cell.name, d.instance_id, "terminal:" + t.name, t.layer_purpose, min_dim);
            }
        }

        std::set<std::string> sub_ids;
        for (const auto& sc : cell.subcells) {
            if (sc.instance_id.empty() || !sub_ids.insert(sc.instance_id).second) {
                add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                            sc.instance_id, "subcell", "empty or duplicate subcell instance_id");
            }
            check_point_grid(cell.name, sc.instance_id, "transform",
                             {sc.transform.x_dbu, sc.transform.y_dbu});
        }

        for (const auto& pt : cell.ports) {
            check_rect_grid(cell.name, "", "port:" + pt.name, pt.bbox);
            const std::int64_t min_dim = std::min(pt.bbox.width(), pt.bbox.height());
            check_layer(cell.name, "", "port:" + pt.name, pt.layer_purpose, min_dim);
        }

        for (const auto& sh : cell.shapes) {
            check_rect_grid(cell.name, "", "shape:" + sh.id, sh.bbox);
            const std::int64_t min_dim = std::min(sh.bbox.width(), sh.bbox.height());
            check_layer(cell.name, "", "shape:" + sh.id, sh.layer_purpose, min_dim);
        }

        // Contacts & vias
        std::map<std::string, const ContactVia*> cv_map;
        std::map<std::pair<std::string, std::string>, std::vector<const ContactVia*>> dev_term_contacts;
        // net -> set of unordered metal level pairs connected by vias
        std::map<std::string, std::set<std::pair<int, int>>> net_via_levels;

        for (const auto& cv : cell.contacts_vias) {
            ++res.contact_via_count;
            if (cv.id.empty() || cv_map.contains(cv.id)) {
                add_finding(FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                            cv.id, "contact_via", "empty or duplicate contact/via id");
            }
            cv_map[cv.id] = &cv;

            check_point_grid(cell.name, cv.id, "center", cv.center);
            check_coord(cell.name, cv.id, "cut_width_dbu", cv.cut_width_dbu);
            check_coord(cell.name, cv.id, "cut_height_dbu", cv.cut_height_dbu);
            if (cv.cut_width_dbu <= 0 || cv.cut_height_dbu <= 0 || cv.rows < 1 || cv.cols < 1) {
                add_finding(FindingCode::OmittedContactVia, FindingSeverity::Error, cell.name,
                            cv.id, "contact_via", "invalid contact/via dimensions or array count");
            }
            if (cv.pitch_x_dbu > 0) check_coord(cell.name, cv.id, "pitch_x_dbu", cv.pitch_x_dbu);
            if (cv.pitch_y_dbu > 0) check_coord(cell.name, cv.id, "pitch_y_dbu", cv.pitch_y_dbu);

            const PdkLayerInfo* top_info = check_layer(cell.name, cv.id, "top_layer", cv.top_layer);
            const PdkLayerInfo* bot_info = nullptr;
            if (!cv.bottom_layer.empty()) {
                bot_info = check_layer(cell.name, cv.id, "bottom_layer", cv.bottom_layer);
            }

            if (cv.kind == ContactKind::Via) {
                if (cv.bottom_layer.empty() || !bot_info || !top_info ||
                    !bot_info->metal_level.has_value() || !top_info->metal_level.has_value() ||
                    std::abs(*top_info->metal_level - *bot_info->metal_level) != 1) {
                    add_finding(FindingCode::InvalidLayerPurpose, FindingSeverity::Error, cell.name,
                                cv.id, "via_layers",
                                "via must connect two adjacent PDK metal layers");
                } else {
                    const int lo = std::min(*bot_info->metal_level, *top_info->metal_level);
                    const int hi = std::max(*bot_info->metal_level, *top_info->metal_level);
                    net_via_levels[cv.net].insert({lo, hi});
                }
            }

            if (!cv.target_instance_id.empty() && !cv.target_terminal.empty()) {
                dev_term_contacts[{cv.target_instance_id, cv.target_terminal}].push_back(&cv);
            }
        }

        // Verify every active device terminal has a valid contact
        if (options.require_contacts_and_vias) {
            for (const auto& d : cell.devices) {
                if (d.role != DeviceRole::Active) continue;
                for (const auto& t : d.terminals) {
                    if (t.net.empty()) continue;
                    const RectDbu world_bb = apply_transform(d.transform, t.bbox);
                    bool found_contact = false;
                    if (const auto it = dev_term_contacts.find({d.instance_id, t.name});
                        it != dev_term_contacts.end()) {
                        for (const auto* cv : it->second) {
                            if (cv->net == t.net && world_bb.contains(cv->center)) {
                                found_contact = true;
                                break;
                            }
                        }
                    }
                    if (!found_contact) {
                        for (const auto& cv : cell.contacts_vias) {
                            if (cv.kind != ContactKind::Via && cv.net == t.net &&
                                world_bb.contains(cv.center)) {
                                found_contact = true;
                                break;
                            }
                        }
                    }
                    if (!found_contact) {
                        add_finding(FindingCode::OmittedContactVia, FindingSeverity::Error,
                                    cell.name, d.instance_id, "terminal:" + t.name,
                                    "missing contact on active device terminal '" + t.name +
                                        "' (net '" + t.net + "')");
                    }
                }
            }
        }

        // Routes: grid, layer/purpose, Manhattan orthogonality, and multi-layer via continuity
        std::map<std::string, std::set<int>> net_route_levels;
        for (const auto& rt : cell.routes) {
            ++res.route_segment_count;
            check_point_grid(cell.name, rt.id, "p1", rt.p1);
            check_point_grid(cell.name, rt.id, "p2", rt.p2);
            check_coord(cell.name, rt.id, "width_dbu", rt.width_dbu);

            if (rt.net.empty()) {
                add_finding(FindingCode::RoutingError, FindingSeverity::Error, cell.name, rt.id,
                            "route", "route segment has empty net name");
            }
            if (rt.width_dbu <= 0) {
                add_finding(FindingCode::RoutingError, FindingSeverity::Error, cell.name, rt.id,
                            "route", "route segment width must be positive");
            }
            if (rt.p1.x != rt.p2.x && rt.p1.y != rt.p2.y) {
                add_finding(FindingCode::RoutingError, FindingSeverity::Error, cell.name, rt.id,
                            "route", "non-Manhattan route segment rejected");
            }
            const PdkLayerInfo* linfo = check_layer(cell.name, rt.id, "route_layer",
                                                    rt.layer_purpose, rt.width_dbu);
            if (linfo && linfo->metal_level.has_value()) {
                net_route_levels[rt.net].insert(*linfo->metal_level);
            }
        }

        if (options.require_contacts_and_vias) {
            for (const auto& [net, levels] : net_route_levels) {
                if (levels.size() < 2) continue;
                const int min_l = *levels.begin();
                const int max_l = *levels.rbegin();
                const auto vit = net_via_levels.find(net);
                for (int lv = min_l; lv < max_l; ++lv) {
                    if (vit == net_via_levels.end() || !vit->second.contains({lv, lv + 1})) {
                        add_finding(FindingCode::OmittedContactVia, FindingSeverity::Error,
                                    cell.name, "", "net:" + net,
                                    "multi-layer routed net '" + net +
                                        "' is missing a via between metal levels " +
                                        std::to_string(lv) + " and " + std::to_string(lv + 1));
                    }
                }
            }
        }

        // Well ties & guard rings
        std::set<std::string> psub_tie_nets;
        std::set<std::string> nwell_tie_nets;

        for (const auto& wt : cell.well_ties) {
            check_rect_grid(cell.name, wt.id, "bbox", wt.bbox);
            const std::int64_t min_dim = std::min(wt.bbox.width(), wt.bbox.height());
            check_layer(cell.name, wt.id, "strap_layer", wt.strap_layer, min_dim);
            bool valid_contacts = !wt.contact_ids.empty();
            for (const auto& cid : wt.contact_ids) {
                const auto cit = cv_map.find(cid);
                if (cit == cv_map.end() || cit->second->net != wt.net ||
                    !wt.bbox.contains(cit->second->center)) {
                    valid_contacts = false;
                }
            }
            if (options.require_contacts_and_vias && !valid_contacts) {
                add_finding(FindingCode::OmittedContactVia, FindingSeverity::Error, cell.name,
                            wt.id, "well_tie", "well tie lacks valid tied contacts inside strap bbox");
            }
            if (valid_contacts) {
                if (wt.kind == WellTieKind::SubstratePsub) psub_tie_nets.insert(wt.net);
                else nwell_tie_nets.insert(wt.net);
            }
        }

        for (const auto& gr : cell.guard_rings) {
            check_rect_grid(cell.name, gr.id, "outer_bbox", gr.outer_bbox);
            check_coord(cell.name, gr.id, "ring_width_dbu", gr.ring_width_dbu);
            check_layer(cell.name, gr.id, "ring_layer", gr.ring_layer, gr.ring_width_dbu);
            bool valid_contacts = !gr.contact_ids.empty();
            for (const auto& cid : gr.contact_ids) {
                const auto cit = cv_map.find(cid);
                if (cit == cv_map.end() || cit->second->net != gr.net ||
                    !gr.outer_bbox.contains(cit->second->center)) {
                    valid_contacts = false;
                }
            }
            if (options.require_contacts_and_vias && !valid_contacts) {
                add_finding(FindingCode::OmittedContactVia, FindingSeverity::Error, cell.name,
                            gr.id, "guard_ring", "guard ring lacks valid perimeter contacts");
            }
            if (valid_contacts) {
                if (gr.kind == WellTieKind::SubstratePsub) psub_tie_nets.insert(gr.net);
                else nwell_tie_nets.insert(gr.net);
            }
        }

        if (options.require_well_ties) {
            std::set<std::string> req_psub;
            std::set<std::string> req_nwell;
            for (const auto& d : cell.devices) {
                if (d.role != DeviceRole::Active) continue;
                const auto dit = pdk_dev_catalog.find(d.device_name);
                if (dit == pdk_dev_catalog.end()) continue;
                std::string bnet;
                for (const auto& t : d.terminals) {
                    const std::string low = to_lower_ascii(t.name);
                    if (low == "b" || low == "bulk" || low == "body" || low == "sub") {
                        bnet = t.net;
                        break;
                    }
                }
                if (bnet.empty()) continue;
                if (dit->second.category == kr::analog_ic::DeviceCategory::MosfetN) {
                    req_psub.insert(bnet);
                } else if (dit->second.category == kr::analog_ic::DeviceCategory::MosfetP) {
                    req_nwell.insert(bnet);
                }
            }
            for (const auto& bnet : req_psub) {
                if (!psub_tie_nets.contains(bnet)) {
                    add_finding(FindingCode::MissingWellTieOrGuardRing, FindingSeverity::Error,
                                cell.name, "", "substrate_tie:" + bnet,
                                "cell with NMOS devices lacks a P-substrate well tie or guard ring on '" +
                                    bnet + "'");
                }
            }
            for (const auto& bnet : req_nwell) {
                if (!nwell_tie_nets.contains(bnet)) {
                    add_finding(FindingCode::MissingWellTieOrGuardRing, FindingSeverity::Error,
                                cell.name, "", "nwell_tie:" + bnet,
                                "cell with PMOS devices lacks an N-well tie or guard ring on '" +
                                    bnet + "'");
                }
            }
        }

        // Matching groups: symmetry, common-centroid balance, dummies, guard ring
        for (const auto& mg : cell.matching_groups) {
            ++res.matching_group_count;
            check_coord(cell.name, mg.name, "axis_coord_dbu", mg.axis_coord_dbu);

            if (mg.require_dummies) {
                if (mg.dummy_instances.empty()) {
                    add_finding(FindingCode::CommonCentroidImbalance, FindingSeverity::Error,
                                cell.name, mg.name, "dummies",
                                "matching group requires flanking dummy devices but none are present");
                } else {
                    for (const auto& did : mg.dummy_instances) {
                        const auto dit = dev_map.find(did);
                        if (dit == dev_map.end() || dit->second->role != DeviceRole::Dummy) {
                            add_finding(FindingCode::CommonCentroidImbalance, FindingSeverity::Error,
                                        cell.name, mg.name, "dummy:" + did,
                                        "dummy instance '" + did + "' missing or not marked dummy");
                        }
                    }
                }
            }

            struct MemberUnit {
                const PlacedDevice* dev = nullptr;
                RectDbu world_bb;
            };
            std::vector<std::pair<std::string, std::vector<MemberUnit>>> groups;
            std::vector<MemberUnit> all_units;
            std::string expected_bulk_net;

            for (const auto& uid : mg.member_schematic_uids) {
                const auto mit = mg.member_instances.find(uid);
                std::vector<MemberUnit> units;
                if (mit != mg.member_instances.end()) {
                    for (const auto& iid : mit->second) {
                        const auto dit = dev_map.find(iid);
                        if (dit == dev_map.end()) {
                            add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error,
                                        cell.name, mg.name, "member:" + iid,
                                        "matching group references unknown instance '" + iid + "'");
                            continue;
                        }
                        MemberUnit u{dit->second, apply_transform(dit->second->transform, dit->second->local_bbox)};
                        if (expected_bulk_net.empty()) {
                            for (const auto& t : dit->second->terminals) {
                                const std::string low = to_lower_ascii(t.name);
                                if (low == "b" || low == "bulk" || low == "body" || low == "sub") {
                                    expected_bulk_net = t.net;
                                    break;
                                }
                            }
                        }
                        units.push_back(u);
                        all_units.push_back(u);
                    }
                }
                if (units.empty()) {
                    add_finding(FindingCode::CommonCentroidImbalance, FindingSeverity::Error,
                                cell.name, mg.name, "member_uid:" + uid,
                                "matching group member has no placed layout instances");
                }
                groups.push_back({uid, std::move(units)});
            }

            if (mg.require_guard_ring && options.require_guard_rings_for_matching) {
                bool enclosed_ok = false;
                for (const auto& gr : cell.guard_rings) {
                    if (!expected_bulk_net.empty() && gr.net != expected_bulk_net) continue;
                    if (gr.contact_ids.empty()) continue;
                    bool covers_all = !all_units.empty();
                    for (const auto& u : all_units) {
                        if (!gr.outer_bbox.contains(u.world_bb)) {
                            covers_all = false;
                            break;
                        }
                    }
                    if (covers_all) {
                        enclosed_ok = true;
                        break;
                    }
                }
                if (!enclosed_ok) {
                    add_finding(FindingCode::MissingWellTieOrGuardRing, FindingSeverity::Error,
                                cell.name, mg.name, "guard_ring",
                                "matching group requires an enclosing guard ring tied to bulk net");
                }
            }

            // Common-centroid & interdigitated centroid balance check (exact integer math)
            if (mg.pattern == MatchingPattern::CommonCentroid1D ||
                mg.pattern == MatchingPattern::CommonCentroid2D) {
                std::vector<std::tuple<std::string, std::int64_t, std::int64_t, std::int64_t>> centroids;
                std::set<std::int64_t> distinct_y2;
                for (const auto& [uid, units] : groups) {
                    if (units.empty()) continue;
                    std::int64_t sum_x2 = 0;
                    std::int64_t sum_y2 = 0;
                    for (const auto& u : units) {
                        sum_x2 += u.world_bb.center_x2();
                        sum_y2 += u.world_bb.center_y2();
                        distinct_y2.insert(u.world_bb.center_y2());
                    }
                    centroids.emplace_back(uid, sum_x2, sum_y2, static_cast<std::int64_t>(units.size()));
                }
                if (mg.pattern == MatchingPattern::CommonCentroid2D && distinct_y2.size() < 2) {
                    add_finding(FindingCode::CommonCentroidImbalance, FindingSeverity::Error,
                                cell.name, mg.name, "2d_distribution",
                                "2D common-centroid matching group must span at least two rows");
                }
                if (centroids.size() >= 2) {
                    const auto& [ref_uid, rx, ry, rk] = centroids.front();
                    (void)ref_uid;
                    for (std::size_t i = 1; i < centroids.size(); ++i) {
                        const auto& [uid, cx, cy, ck] = centroids[i];
                        const std::int64_t dx = std::llabs(cx * rk - rx * ck);
                        const std::int64_t dy = std::llabs(cy * rk - ry * ck);
                        const std::int64_t tol = 2 * std::max<std::int64_t>(0, mg.max_centroid_error_dbu) * rk * ck;
                        if (dx > tol || dy > tol) {
                            add_finding(FindingCode::CommonCentroidImbalance, FindingSeverity::Error,
                                        cell.name, mg.name, "centroid:" + uid,
                                        "common-centroid imbalance detected between matched members");
                        }
                    }
                }
            }

            // Axial symmetry check (both AxialSymmetry and symmetric common-centroid patterns)
            if (mg.pattern == MatchingPattern::AxialSymmetry ||
                mg.pattern == MatchingPattern::CommonCentroid1D ||
                mg.pattern == MatchingPattern::CommonCentroid2D) {
                for (const auto& u : all_units) {
                    const std::int64_t u_cx2 = u.world_bb.center_x2();
                    const std::int64_t u_cy2 = u.world_bb.center_y2();
                    const bool on_axis = (mg.axis == SymmetryAxis::Vertical)
                                             ? (u_cx2 == 2 * mg.axis_coord_dbu)
                                             : (u_cy2 == 2 * mg.axis_coord_dbu);
                    if (on_axis) continue;

                    const std::int64_t expect_cx2 = (mg.axis == SymmetryAxis::Vertical)
                                                        ? (4 * mg.axis_coord_dbu - u_cx2)
                                                        : u_cx2;
                    const std::int64_t expect_cy2 = (mg.axis == SymmetryAxis::Horizontal)
                                                        ? (4 * mg.axis_coord_dbu - u_cy2)
                                                        : u_cy2;
                    const Orientation expect_ori = mirror_orientation(u.dev->transform.orientation, mg.axis);

                    bool found_mate = false;
                    for (const auto& v : all_units) {
                        if (v.dev->instance_id == u.dev->instance_id) continue;
                        if (v.world_bb.center_x2() == expect_cx2 &&
                            v.world_bb.center_y2() == expect_cy2 &&
                            v.dev->transform.orientation == expect_ori &&
                            v.dev->w_dbu == u.dev->w_dbu &&
                            v.dev->l_dbu == u.dev->l_dbu &&
                            v.dev->nf == u.dev->nf) {
                            found_mate = true;
                            break;
                        }
                    }
                    if (!found_mate) {
                        add_finding(FindingCode::SymmetryViolation, FindingSeverity::Error,
                                    cell.name, u.dev->instance_id, "symmetry:" + mg.name,
                                    "broken axial symmetry for '" + u.dev->instance_id +
                                        "' across " + symmetry_axis_label(mg.axis) + " axis");
                    }
                }
            }
        }
    }

    // 5. Schematic <-> Layout instance matching via stable_uid_path
    if (schem_export.ok) {
        std::map<std::string, const kr::analog_ic::FlattenedDevice*> schem_by_uid;
        for (const auto& fd : schem_export.connectivity.devices) {
            schem_by_uid[fd.stable_uid_path] = &fd;
        }

        std::map<std::string, std::vector<const FlattenedPlaced*>> lay_by_uid;
        for (const auto& fp : flat_active) {
            if (fp.dev->schematic_uid_path.empty()) {
                add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error,
                            fp.cell_name, fp.instance_path, "schematic_uid_path",
                            "active layout device has empty schematic_uid_path");
                continue;
            }
            lay_by_uid[fp.dev->schematic_uid_path].push_back(&fp);
        }

        for (const auto& [uid, sdev] : schem_by_uid) {
            const auto lit = lay_by_uid.find(uid);
            if (lit == lay_by_uid.end() || lit->second.empty()) {
                add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error, "",
                            sdev->hierarchical_path, "schematic_uid:" + uid,
                            "schematic instance '" + sdev->hierarchical_path +
                                "' has no bound active device in layout");
                continue;
            }
            int total_fingers = 0;
            const std::int64_t expected_l = sdev->params.has_l
                                                ? nm_to_dbu_snapped(sdev->params.l_nm, stack.dbu_per_um, g)
                                                : 0;
            for (const auto* fp : lit->second) {
                if (fp->dev->device_name != sdev->device_name) {
                    add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error,
                                fp->cell_name, fp->instance_path, "device_name",
                                "layout device '" + fp->dev->device_name +
                                    "' does not match schematic device '" + sdev->device_name + "'");
                }
                if (sdev->params.has_l && expected_l > 0 && fp->dev->l_dbu != expected_l) {
                    add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error,
                                fp->cell_name, fp->instance_path, "l_dbu",
                                "layout length " + std::to_string(fp->dev->l_dbu) +
                                    " DBU disagrees with schematic L " + std::to_string(expected_l) + " DBU");
                }
                total_fingers += std::max(1, fp->dev->nf) * std::max(1, fp->dev->m_units);
            }
            const int expected_fingers = std::max(1, sdev->params.nf) * std::max(1, sdev->params.m);
            if (total_fingers != expected_fingers) {
                add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error, "",
                            sdev->hierarchical_path, "multiplicity",
                            "layout total fingers/multiplicity (" + std::to_string(total_fingers) +
                                ") disagrees with schematic (" + std::to_string(expected_fingers) + ")");
            }
        }

        for (const auto& [uid, fps] : lay_by_uid) {
            if (!schem_by_uid.contains(uid)) {
                for (const auto* fp : fps) {
                    add_finding(FindingCode::UnmatchedInstance, FindingSeverity::Error,
                                fp->cell_name, fp->instance_path, "extra_device:" + uid,
                                "active layout device binds to unknown schematic_uid_path '" + uid + "'");
                }
            }
        }
    }

    res.valid = std::none_of(res.findings.begin(), res.findings.end(),
                             [](const LayoutFinding& f) { return f.severity == FindingSeverity::Error; });
    return res;
}

// ---------------------------------------------------------------------------
// Deterministic geometry, transform, terminal, and hierarchy comparator
// ---------------------------------------------------------------------------

LayoutComparison compare_layouts(const AnalogIcLayout& lhs, const AnalogIcLayout& rhs) {
    LayoutComparison cmp;
    cmp.lhs_sha256 = compute_layout_sha256(lhs);
    cmp.rhs_sha256 = compute_layout_sha256(rhs);

    if (lhs.schema != rhs.schema) diff_append(cmp.differences, "schema mismatch");
    if (lhs.name != rhs.name) diff_append(cmp.differences, "name mismatch");
    if (lhs.pdk_id != rhs.pdk_id) diff_append(cmp.differences, "pdk_id mismatch");
    if (lhs.schematic_revision_sha256 != rhs.schematic_revision_sha256) {
        diff_append(cmp.differences, "schematic_revision_sha256 mismatch");
    }
    if (lhs.dbu_per_um != rhs.dbu_per_um || lhs.grid_step_dbu != rhs.grid_step_dbu) {
        diff_append(cmp.differences, "grid specification mismatch");
    }
    if (lhs.top_cell != rhs.top_cell) diff_append(cmp.differences, "top_cell mismatch");

    compare_keyed_lists(
        lhs.cells, rhs.cells, "cells",
        [](const LayoutCell& c) { return c.name; },
        [](const std::string& ctx, const LayoutCell& a, const LayoutCell& b,
           std::vector<std::string>& diffs) {
            if (a.boundary != b.boundary) diff_append(diffs, ctx + ": boundary mismatch");
            compare_keyed_lists(
                a.ports, b.ports, ctx + "/ports",
                [](const LayoutTerminal& t) { return t.name; },
                [](const std::string& pctx, const LayoutTerminal& ta, const LayoutTerminal& tb,
                   std::vector<std::string>& d) {
                    if (ta != tb) diff_append(d, pctx + ": port geometry/net/layer mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.devices, b.devices, ctx + "/devices",
                [](const PlacedDevice& pd) { return pd.instance_id; },
                [](const std::string& dctx, const PlacedDevice& da, const PlacedDevice& db,
                   std::vector<std::string>& d) {
                    if (da.role != db.role || da.schematic_uid_path != db.schematic_uid_path ||
                        da.device_name != db.device_name || da.pcell_name != db.pcell_name) {
                        diff_append(d, dctx + ": device binding/role mismatch");
                    }
                    if (da.w_dbu != db.w_dbu || da.l_dbu != db.l_dbu ||
                        da.nf != db.nf || da.m_units != db.m_units) {
                        diff_append(d, dctx + ": device parameter mismatch");
                    }
                    if (da.transform != db.transform) diff_append(d, dctx + ": transform mismatch");
                    if (da.local_bbox != db.local_bbox) diff_append(d, dctx + ": local_bbox mismatch");
                    if (da.terminals != db.terminals) diff_append(d, dctx + ": terminals mismatch");
                    if (da.shapes != db.shapes) diff_append(d, dctx + ": shapes mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.subcells, b.subcells, ctx + "/subcells",
                [](const PlacedSubcell& sc) { return sc.instance_id; },
                [](const std::string& sctx, const PlacedSubcell& sa, const PlacedSubcell& sb,
                   std::vector<std::string>& d) {
                    if (sa != sb) diff_append(d, sctx + ": subcell hierarchy/transform mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.contacts_vias, b.contacts_vias, ctx + "/contacts_vias",
                [](const ContactVia& cv) { return cv.id; },
                [](const std::string& cctx, const ContactVia& ca, const ContactVia& cb,
                   std::vector<std::string>& d) {
                    if (ca != cb) diff_append(d, cctx + ": contact/via mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.routes, b.routes, ctx + "/routes",
                [](const RouteSegment& rt) { return rt.id; },
                [](const std::string& rctx, const RouteSegment& ra, const RouteSegment& rb,
                   std::vector<std::string>& d) {
                    if (ra != rb) diff_append(d, rctx + ": route segment mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.shapes, b.shapes, ctx + "/shapes",
                [](const LayoutShape& sh) { return sh.id; },
                [](const std::string& shctx, const LayoutShape& sa, const LayoutShape& sb,
                   std::vector<std::string>& d) {
                    if (sa != sb) diff_append(d, shctx + ": shape mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.well_ties, b.well_ties, ctx + "/well_ties",
                [](const WellTie& wt) { return wt.id; },
                [](const std::string& wctx, const WellTie& wa, const WellTie& wb,
                   std::vector<std::string>& d) {
                    if (wa != wb) diff_append(d, wctx + ": well_tie mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.guard_rings, b.guard_rings, ctx + "/guard_rings",
                [](const GuardRing& gr) { return gr.id; },
                [](const std::string& gctx, const GuardRing& ga, const GuardRing& gb,
                   std::vector<std::string>& d) {
                    if (ga != gb) diff_append(d, gctx + ": guard_ring mismatch");
                },
                diffs);
            compare_keyed_lists(
                a.matching_groups, b.matching_groups, ctx + "/matching_groups",
                [](const MatchingGroup& mg) { return mg.name; },
                [](const std::string& mctx, const MatchingGroup& ma, const MatchingGroup& mb,
                   std::vector<std::string>& d) {
                    if (ma != mb) diff_append(d, mctx + ": matching_group mismatch");
                },
                diffs);
        },
        cmp.differences);

    cmp.equivalent = cmp.differences.empty();
    return cmp;
}

// ---------------------------------------------------------------------------
// Standalone offline file check (CLI --check-analog-layout)
// ---------------------------------------------------------------------------

LayoutCheckResult check_layout_file(const std::filesystem::path& layout_path,
                                    const LayoutCheckOptions& options) {
    const LayoutParseResult parsed = read_layout_file(layout_path);
    if (!parsed.ok) {
        LayoutCheckResult out;
        out.valid = false;
        out.findings = parsed.findings;
        return out;
    }

    const AnalogIcLayout& lay = parsed.layout;
    const std::filesystem::path base_dir = layout_path.parent_path();

    kr::pdk::PdkRegistry registry;
    if (!lay.pdk_manifest.empty()) {
        if (has_remote_scheme(lay.pdk_manifest)) {
            LayoutCheckResult out;
            out.valid = false;
            out.layout_sha256 = parsed.layout_sha256;
            out.findings.push_back(LayoutFinding{
                FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "pdk_manifest",
                "remote URI rejected for local-only PDK manifest path"});
            return out;
        }
        (void)registry.register_pdk(base_dir / lay.pdk_manifest);
    }

    if (lay.schematic_path.empty()) {
        LayoutCheckResult out;
        out.valid = false;
        out.layout_sha256 = parsed.layout_sha256;
        out.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schematic_path",
            "layout JSON must declare local 'schematic_path' for standalone verification"});
        return out;
    }
    if (has_remote_scheme(lay.schematic_path)) {
        LayoutCheckResult out;
        out.valid = false;
        out.layout_sha256 = parsed.layout_sha256;
        out.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schematic_path",
            "remote URI rejected for local-only schematic path"});
        return out;
    }

    const auto schem_parsed = kr::analog_ic::read_schematic_file(base_dir / lay.schematic_path);
    if (!schem_parsed.ok) {
        LayoutCheckResult out;
        out.valid = false;
        out.layout_sha256 = parsed.layout_sha256;
        out.findings.push_back(LayoutFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schematic_path",
            "failed to read or parse bound local schematic file"});
        return out;
    }

    return check_analog_ic_layout(lay, schem_parsed.schematic, registry, options);
}

}  // namespace kr::analog_ic_layout
