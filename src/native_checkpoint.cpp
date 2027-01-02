// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Stage-boundary checkpoints and verified resume for native routing plans (plan item 369).
#include "native_checkpoint.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"
#include "kr/hr_format.hpp"
#include "kr/dsn_reader.hpp"
#include "strict_json.hpp"

namespace kr {

namespace {

namespace fs = std::filesystem;
using detail::JsonValue;

std::string json_escape(std::string_view s) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            os << '\\' << static_cast<char>(c);
        } else if (c == '\b') {
            os << "\\b";
        } else if (c == '\f') {
            os << "\\f";
        } else if (c == '\n') {
            os << "\\n";
        } else if (c == '\r') {
            os << "\\r";
        } else if (c == '\t') {
            os << "\\t";
        } else if (c < 0x20) {
            os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            os << static_cast<char>(c);
        }
    }
    os << '"';
    return os.str();
}

std::string json_double(double v) {
    if (!std::isfinite(v)) return "null";
    if (v == 0.0) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10) << v;
    std::string s = os.str();
    if (s == "-0") s = "0";
    return s;
}

void write_string_array(std::ostringstream& os, const std::vector<std::string>& items) {
    os << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) os << ", ";
        os << json_escape(items[i]);
    }
    os << ']';
}

void write_int_array(std::ostringstream& os, const std::vector<int>& items) {
    os << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) os << ", ";
        os << items[i];
    }
    os << ']';
}

void write_u8_array(std::ostringstream& os, const std::vector<uint8_t>& items) {
    os << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i) os << ", ";
        os << static_cast<int>(items[i]);
    }
    os << ']';
}

void write_vec2(std::ostringstream& os, Vec2 p) {
    os << '[' << json_double(p.x) << ", " << json_double(p.y) << ']';
}

void write_vec2_array(std::ostringstream& os, const std::vector<Vec2>& pts) {
    os << '[';
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (i) os << ", ";
        write_vec2(os, pts[i]);
    }
    os << ']';
}

const char* search_contract_label(SearchContract c) {
    if (c == SearchContract::Index) return "index";
    if (c == SearchContract::Straight) return "straight";
    return "off";
}

const char* pin_order_label(PinOrder p) {
    if (p == PinOrder::Farthest) return "farthest";
    if (p == PinOrder::Dsn) return "dsn";
    return "prim";
}

const char* escalation_mode_label(EscalationMode m) {
    return m == EscalationMode::Disclosed ? "disclosed" : "strict";
}

const char* guide_mode_label(GuideCorridorMode m) {
    return m == GuideCorridorMode::Hard ? "hard" : "soft";
}

std::string format_json_value_compact(const JsonValue& v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    if (v.kind == JsonValue::Kind::Bool) return v.bool_val ? "true" : "false";
    if (v.kind == JsonValue::Kind::Number) return v.is_int ? std::to_string(v.int_val) : json_double(v.num_val);
    if (v.kind == JsonValue::Kind::String) return json_escape(v.str_val);
    if (v.kind == JsonValue::Kind::Array) {
        os << '[';
        for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
            if (i) os << ", ";
            os << format_json_value_compact(v.arr_val[i]);
        }
        os << ']';
        return os.str();
    }
    if (v.kind == JsonValue::Kind::Object) {
        os << '{';
        bool first = true;
        for (const auto& [k, val] : v.obj_val) {
            if (!first) os << ", ";
            first = false;
            os << json_escape(k) << ": " << format_json_value_compact(val);
        }
        os << '}';
        return os.str();
    }
    return "null";
}

bool json_values_equal(const JsonValue& a, const JsonValue& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == JsonValue::Kind::Null) return true;
    if (a.kind == JsonValue::Kind::Bool) return a.bool_val == b.bool_val;
    if (a.kind == JsonValue::Kind::Number) {
        return (a.is_int && b.is_int) ? (a.int_val == b.int_val) : (a.num_val == b.num_val);
    }
    if (a.kind == JsonValue::Kind::String) return a.str_val == b.str_val;
    if (a.kind == JsonValue::Kind::Array) {
        if (a.arr_val.size() != b.arr_val.size()) return false;
        for (std::size_t i = 0; i < a.arr_val.size(); ++i) {
            if (!json_values_equal(a.arr_val[i], b.arr_val[i])) return false;
        }
        return true;
    }
    if (a.obj_val.size() != b.obj_val.size()) return false;
    for (const auto& [k, v] : a.obj_val) {
        const auto it = b.obj_val.find(k);
        if (it == b.obj_val.end() || !json_values_equal(v, it->second)) return false;
    }
    return true;
}

bool is_valid_sha256_hex(std::string_view s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

// Strict JSON extraction helpers.
const JsonValue* req_field(const JsonValue& obj, const std::string& key, const std::string& path,
                           std::string& error) {
    const auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) {
        error = "Missing required field '" + path + "." + key + "' in checkpoint JSON.";
        return nullptr;
    }
    return &it->second;
}

bool check_only_keys(const JsonValue& obj, const std::set<std::string>& allowed, const std::string& path,
                     std::string& error) {
    for (const auto& [k, _] : obj.obj_val) {
        if (!allowed.count(k)) {
            error = "Unknown key '" + path + "." + k + "' in checkpoint JSON.";
            return false;
        }
    }
    return true;
}

bool read_bool(const JsonValue& v, const std::string& path, bool& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Bool) {
        error = "Expected boolean at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out = v.bool_val;
    return true;
}

bool read_ll(const JsonValue& v, const std::string& path, long long& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Number || !v.is_int) {
        error = "Expected integer at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out = v.int_val;
    return true;
}

bool read_int(const JsonValue& v, const std::string& path, int& out, std::string& error) {
    long long lv = 0;
    if (!read_ll(v, path, lv, error)) return false;
    if (lv < std::numeric_limits<int>::min() || lv > std::numeric_limits<int>::max()) {
        error = "Integer out of range at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out = static_cast<int>(lv);
    return true;
}

bool read_double(const JsonValue& v, const std::string& path, double& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Number || !std::isfinite(v.num_val)) {
        error = "Expected finite number at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out = v.num_val;
    return true;
}

bool read_string(const JsonValue& v, const std::string& path, std::string& out, std::string& error) {
    if (v.kind != JsonValue::Kind::String) {
        error = "Expected string at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out = v.str_val;
    return true;
}

bool read_string_array(const JsonValue& v, const std::string& path, std::vector<std::string>& out,
                       std::string& error) {
    if (v.kind != JsonValue::Kind::Array) {
        error = "Expected array of strings at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        std::string s;
        if (!read_string(v.arr_val[i], path + "[" + std::to_string(i) + "]", s, error)) return false;
        out.push_back(std::move(s));
    }
    return true;
}

bool read_int_array(const JsonValue& v, const std::string& path, std::vector<int>& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Array) {
        error = "Expected array of integers at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        int val = 0;
        if (!read_int(v.arr_val[i], path + "[" + std::to_string(i) + "]", val, error)) return false;
        out.push_back(val);
    }
    return true;
}

bool read_u8_array(const JsonValue& v, const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Array) {
        error = "Expected array of 0/1 flags at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        int val = 0;
        if (!read_int(v.arr_val[i], path + "[" + std::to_string(i) + "]", val, error)) return false;
        if (val < 0 || val > 255) {
            error = "Byte value out of range at '" + path + "[" + std::to_string(i) + "]' in checkpoint JSON.";
            return false;
        }
        out.push_back(static_cast<uint8_t>(val));
    }
    return true;
}

bool read_vec2(const JsonValue& v, const std::string& path, Vec2& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Array || v.arr_val.size() != 2) {
        error = "Expected [x, y] coordinate pair at '" + path + "' in checkpoint JSON.";
        return false;
    }
    return read_double(v.arr_val[0], path + "[0]", out.x, error) &&
           read_double(v.arr_val[1], path + "[1]", out.y, error);
}

bool read_vec2_array(const JsonValue& v, const std::string& path, std::vector<Vec2>& out, std::string& error) {
    if (v.kind != JsonValue::Kind::Array) {
        error = "Expected coordinate array at '" + path + "' in checkpoint JSON.";
        return false;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        Vec2 p;
        if (!read_vec2(v.arr_val[i], path + "[" + std::to_string(i) + "]", p, error)) return false;
        out.push_back(p);
    }
    return true;
}

void write_stage_metrics_json(std::ostringstream& os, const StageMetrics& m) {
    os << "{\"drc_violations\": " << m.drc_violations
       << ", \"connections\": " << m.connections
       << ", \"connections_routed\": " << m.connections_routed
       << ", \"unrouted_connections\": " << m.unrouted_connections
       << ", \"vias\": " << m.vias
       << ", \"track_mm\": " << json_double(m.track_mm)
       << ", \"track_um_quantized\": " << m.track_um_quantized << "}";
}

bool parse_stage_metrics_json(const JsonValue& v, const std::string& path, StageMetrics& m, std::string& error) {
    if (v.kind != JsonValue::Kind::Object) {
        error = "Expected metrics object at '" + path + "' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "drc_violations", "connections", "connections_routed", "unrouted_connections",
        "vias", "track_mm", "track_um_quantized",
    };
    if (!check_only_keys(v, kKeys, path, error)) return false;
    const JsonValue* f = nullptr;
    if (!(f = req_field(v, "drc_violations", path, error)) || !read_int(*f, path + ".drc_violations", m.drc_violations, error)) return false;
    if (!(f = req_field(v, "connections", path, error)) || !read_int(*f, path + ".connections", m.connections, error)) return false;
    if (!(f = req_field(v, "connections_routed", path, error)) || !read_int(*f, path + ".connections_routed", m.connections_routed, error)) return false;
    if (!(f = req_field(v, "unrouted_connections", path, error)) || !read_int(*f, path + ".unrouted_connections", m.unrouted_connections, error)) return false;
    if (!(f = req_field(v, "vias", path, error)) || !read_int(*f, path + ".vias", m.vias, error)) return false;
    if (!(f = req_field(v, "track_mm", path, error)) || !read_double(*f, path + ".track_mm", m.track_mm, error)) return false;
    if (!(f = req_field(v, "track_um_quantized", path, error)) || !read_ll(*f, path + ".track_um_quantized", m.track_um_quantized, error)) return false;
    return true;
}

void write_stage_report_json(std::ostringstream& os, const StageExecutionReport& s) {
    os << "{\"index\": " << s.index
       << ", \"id\": " << json_escape(s.id)
       << ", \"stage\": " << json_escape(plan_stage_kind_name(s.kind))
       << ", \"enabled\": " << (s.enabled ? "true" : "false")
       << ", \"executed\": " << (s.executed ? "true" : "false")
       << ", \"skipped\": " << (s.skipped ? "true" : "false")
       << ", \"ok\": " << (s.ok ? "true" : "false")
       << ", \"escalated\": " << (s.escalated ? "true" : "false")
       << ", \"stopped_early\": " << (s.stopped_early ? "true" : "false")
       << ", \"rollback_on_regression\": " << (s.rollback_on_regression ? "true" : "false")
       << ", \"strict_objective\": " << (s.strict_objective ? "true" : "false")
       << ", \"rolled_back\": " << (s.rolled_back ? "true" : "false")
       << ", \"rollback_reason\": " << json_escape(s.rollback_reason)
       << ", \"expansions\": " << s.expansions
       << ", \"searches\": " << s.searches
       << ", \"seconds\": " << json_double(s.seconds)
       << ", \"before\": ";
    write_stage_metrics_json(os, s.before);
    os << ", \"after\": ";
    write_stage_metrics_json(os, s.after);
    os << ", \"kept\": ";
    write_stage_metrics_json(os, s.kept);
    os << ", \"delta_drc\": " << s.delta_drc
       << ", \"delta_unrouted\": " << s.delta_unrouted
       << ", \"delta_vias\": " << s.delta_vias
       << ", \"delta_track_um\": " << s.delta_track_um
       << ", \"note\": " << json_escape(s.note)
       << ", \"error\": " << json_escape(s.error)
       << ", \"partial\": " << (s.partial ? "true" : "false")
       << ", \"pairs\": [";
    for (std::size_t i = 0; i < s.pairs.size(); ++i) {
        if (i) os << ", ";
        const auto& p = s.pairs[i];
        os << "{\"name\": " << json_escape(p.name)
           << ", \"net_p\": " << json_escape(p.net_p)
           << ", \"net_n\": " << json_escape(p.net_n)
           << ", \"ok\": " << (p.ok ? "true" : "false")
           << ", \"reason\": " << json_escape(p.reason);
        if (!p.length_by_width_layer.empty()) {
            os << ", \"length_by_width_layer\": [";
            for (std::size_t k = 0; k < p.length_by_width_layer.size(); ++k) {
                if (k) os << ", ";
                const auto& wl = p.length_by_width_layer[k];
                os << "{\"layer\": " << json_escape(wl.layer)
                   << ", \"width_um\": " << json_double(wl.width_um)
                   << ", \"leg_p_length_mm\": " << json_double(wl.leg_p_length_mm)
                   << ", \"leg_n_length_mm\": " << json_double(wl.leg_n_length_mm)
                   << ", \"total_length_mm\": " << json_double(wl.total_length_mm)
                   << ", \"narrow\": " << (wl.narrow ? "true" : "false") << "}";
            }
            os << "]";
        }
        os << "}";
    }
    os << "]";
    if (!s.shortfalls.empty()) os << ", \"shortfalls\": " << detail::track_shortfalls_json(s.shortfalls);
    os << ", \"violations\": [";
    for (std::size_t i = 0; i < s.violations.size(); ++i) {
        if (i) os << ", ";
        const auto& v = s.violations[i];
        os << "{\"type\": " << json_escape(v.type)
           << ", \"net\": " << json_escape(v.net)
           << ", \"other\": " << json_escape(v.other)
           << ", \"layer\": " << json_escape(v.layer)
           << ", \"where\": ";
        write_vec2(os, v.where);
        os << "}";
    }
    os << "]}";
}

bool parse_stage_report_json(const JsonValue& v, const std::string& path, StageExecutionReport& s,
                             std::string& error) {
    if (v.kind != JsonValue::Kind::Object) {
        error = "Expected stage report object at '" + path + "' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "index", "id", "stage", "enabled", "executed", "skipped", "ok", "escalated", "stopped_early",
        "rollback_on_regression", "strict_objective", "rolled_back", "rollback_reason", "expansions",
        "searches", "seconds", "before", "after", "kept", "delta_drc", "delta_unrouted", "delta_vias",
        "delta_track_um", "note", "error", "partial", "pairs", "violations", "shortfalls",
    };
    if (!check_only_keys(v, kKeys, path, error)) return false;
    const JsonValue* f = nullptr;
    if (!(f = req_field(v, "index", path, error)) || !read_int(*f, path + ".index", s.index, error)) return false;
    if (!(f = req_field(v, "id", path, error)) || !read_string(*f, path + ".id", s.id, error)) return false;
    std::string kind_str;
    if (!(f = req_field(v, "stage", path, error)) || !read_string(*f, path + ".stage", kind_str, error)) return false;
    const auto kind = parse_plan_stage_kind(kind_str);
    if (!kind) {
        error = "Unknown stage kind '" + kind_str + "' at '" + path + ".stage' in checkpoint JSON.";
        return false;
    }
    s.kind = *kind;
    if (!(f = req_field(v, "enabled", path, error)) || !read_bool(*f, path + ".enabled", s.enabled, error)) return false;
    if (!(f = req_field(v, "executed", path, error)) || !read_bool(*f, path + ".executed", s.executed, error)) return false;
    if (!(f = req_field(v, "skipped", path, error)) || !read_bool(*f, path + ".skipped", s.skipped, error)) return false;
    if (!(f = req_field(v, "ok", path, error)) || !read_bool(*f, path + ".ok", s.ok, error)) return false;
    if (!(f = req_field(v, "escalated", path, error)) || !read_bool(*f, path + ".escalated", s.escalated, error)) return false;
    if (!(f = req_field(v, "stopped_early", path, error)) || !read_bool(*f, path + ".stopped_early", s.stopped_early, error)) return false;
    if (!(f = req_field(v, "rollback_on_regression", path, error)) || !read_bool(*f, path + ".rollback_on_regression", s.rollback_on_regression, error)) return false;
    if (!(f = req_field(v, "strict_objective", path, error)) || !read_bool(*f, path + ".strict_objective", s.strict_objective, error)) return false;
    if (!(f = req_field(v, "rolled_back", path, error)) || !read_bool(*f, path + ".rolled_back", s.rolled_back, error)) return false;
    if (!(f = req_field(v, "rollback_reason", path, error)) || !read_string(*f, path + ".rollback_reason", s.rollback_reason, error)) return false;
    if (!(f = req_field(v, "expansions", path, error)) || !read_ll(*f, path + ".expansions", s.expansions, error)) return false;
    if (!(f = req_field(v, "searches", path, error)) || !read_ll(*f, path + ".searches", s.searches, error)) return false;
    if (!(f = req_field(v, "seconds", path, error)) || !read_double(*f, path + ".seconds", s.seconds, error)) return false;
    if (!(f = req_field(v, "before", path, error)) || !parse_stage_metrics_json(*f, path + ".before", s.before, error)) return false;
    if (!(f = req_field(v, "after", path, error)) || !parse_stage_metrics_json(*f, path + ".after", s.after, error)) return false;
    if (!(f = req_field(v, "kept", path, error)) || !parse_stage_metrics_json(*f, path + ".kept", s.kept, error)) return false;
    if (!(f = req_field(v, "delta_drc", path, error)) || !read_int(*f, path + ".delta_drc", s.delta_drc, error)) return false;
    if (!(f = req_field(v, "delta_unrouted", path, error)) || !read_int(*f, path + ".delta_unrouted", s.delta_unrouted, error)) return false;
    if (!(f = req_field(v, "delta_vias", path, error)) || !read_int(*f, path + ".delta_vias", s.delta_vias, error)) return false;
    if (!(f = req_field(v, "delta_track_um", path, error)) || !read_ll(*f, path + ".delta_track_um", s.delta_track_um, error)) return false;
    if (!(f = req_field(v, "note", path, error)) || !read_string(*f, path + ".note", s.note, error)) return false;
    if (!(f = req_field(v, "error", path, error)) || !read_string(*f, path + ".error", s.error, error)) return false;
    if (!(f = req_field(v, "partial", path, error)) || !read_bool(*f, path + ".partial", s.partial, error)) return false;

    const JsonValue* pairs = req_field(v, "pairs", path, error);
    if (!pairs || pairs->kind != JsonValue::Kind::Array) {
        if (!error.size()) error = "Expected array at '" + path + ".pairs' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kPairKeys = {"name", "net_p", "net_n", "ok", "reason", "length_by_width_layer"};
    static const std::set<std::string> kWlKeys = {"layer", "width_um", "leg_p_length_mm", "leg_n_length_mm",
                                                  "total_length_mm", "narrow"};
    for (std::size_t i = 0; i < pairs->arr_val.size(); ++i) {
        const std::string pp = path + ".pairs[" + std::to_string(i) + "]";
        const auto& pv = pairs->arr_val[i];
        if (pv.kind != JsonValue::Kind::Object || !check_only_keys(pv, kPairKeys, pp, error)) {
            if (error.empty()) error = "Expected pair object at '" + pp + "' in checkpoint JSON.";
            return false;
        }
        StagePair sp;
        if (!(f = req_field(pv, "name", pp, error)) || !read_string(*f, pp + ".name", sp.name, error)) return false;
        if (!(f = req_field(pv, "net_p", pp, error)) || !read_string(*f, pp + ".net_p", sp.net_p, error)) return false;
        if (!(f = req_field(pv, "net_n", pp, error)) || !read_string(*f, pp + ".net_n", sp.net_n, error)) return false;
        if (!(f = req_field(pv, "ok", pp, error)) || !read_bool(*f, pp + ".ok", sp.ok, error)) return false;
        if (!(f = req_field(pv, "reason", pp, error)) || !read_string(*f, pp + ".reason", sp.reason, error)) return false;
        if (const auto wlit = pv.obj_val.find("length_by_width_layer"); wlit != pv.obj_val.end()) {
            const std::string wlp = pp + ".length_by_width_layer";
            if (wlit->second.kind != JsonValue::Kind::Array) {
                error = "Expected array at '" + wlp + "' in checkpoint JSON.";
                return false;
            }
            for (std::size_t k = 0; k < wlit->second.arr_val.size(); ++k) {
                const std::string itemp = wlp + "[" + std::to_string(k) + "]";
                const auto& wv = wlit->second.arr_val[k];
                if (wv.kind != JsonValue::Kind::Object || !check_only_keys(wv, kWlKeys, itemp, error)) {
                    if (error.empty()) error = "Expected object at '" + itemp + "' in checkpoint JSON.";
                    return false;
                }
                StagePairWidthLayer wl;
                if (!(f = req_field(wv, "layer", itemp, error)) || !read_string(*f, itemp + ".layer", wl.layer, error)) return false;
                if (!(f = req_field(wv, "width_um", itemp, error)) || !read_double(*f, itemp + ".width_um", wl.width_um, error)) return false;
                if (!(f = req_field(wv, "leg_p_length_mm", itemp, error)) || !read_double(*f, itemp + ".leg_p_length_mm", wl.leg_p_length_mm, error)) return false;
                if (!(f = req_field(wv, "leg_n_length_mm", itemp, error)) || !read_double(*f, itemp + ".leg_n_length_mm", wl.leg_n_length_mm, error)) return false;
                if (!(f = req_field(wv, "total_length_mm", itemp, error)) || !read_double(*f, itemp + ".total_length_mm", wl.total_length_mm, error)) return false;
                if (!(f = req_field(wv, "narrow", itemp, error)) || !read_bool(*f, itemp + ".narrow", wl.narrow, error)) return false;
                sp.length_by_width_layer.push_back(std::move(wl));
            }
        }
        s.pairs.push_back(std::move(sp));
    }

    if (const auto it = v.obj_val.find("shortfalls"); it != v.obj_val.end()) {
        const auto& rows = it->second;
        if (rows.kind != JsonValue::Kind::Array) {
            error = "Expected an array at " + path + ".shortfalls";
            return false;
        }
        static const std::set<std::string> keys = {"rule", "kind", "net", "other", "layer", "start_um", "end_um",
                                                   "length_um", "minimum_um", "nominal_um", "actual_um"};
        for (std::size_t i = 0; i < rows.arr_val.size(); ++i) {
            const auto& row = rows.arr_val[i];
            const auto at = path + ".shortfalls[" + std::to_string(i) + "]";
            if (!check_only_keys(row, keys, at, error)) return false;
            TrackShortfall t{};
            double length = 0;
            auto field = [&](const char* key, auto& dest, auto read) {
                const auto* value = req_field(row, key, at, error);
                return value && read(*value, at + "." + key, dest, error);
            };
            if (!field("rule", t.rule, read_string) || !field("kind", t.kind, read_string) ||
                !field("net", t.net, read_string) || !field("other", t.other, read_string) ||
                !field("layer", t.layer, read_string) || !field("start_um", t.start, read_vec2) ||
                !field("end_um", t.end, read_vec2) || !field("length_um", length, read_double) ||
                !field("minimum_um", t.minimum_um, read_double) || !field("nominal_um", t.nominal_um, read_double) ||
                !field("actual_um", t.actual_um, read_double)) return false;
            if (length <= 0 || std::abs(length - norm(t.end - t.start)) > kZeroGap) {
                error = "Invalid length at " + at;
                return false;
            }
            const bool width = t.kind == "width";
            if ((!width && t.kind != "pair" && t.kind != "edge" && t.kind != "part") ||
                t.rule.empty() || t.layer.empty() || width != t.other.empty() ||
                t.minimum_um <= 0 || !valid_length_um(t.nominal_um) ||
                t.actual_um + kZeroGap < t.minimum_um || t.actual_um >= t.nominal_um) {
                error = "Invalid track shortfall at " + at;
                return false;
            }
            s.shortfalls.push_back(std::move(t));
        }
    }

    const JsonValue* viols = req_field(v, "violations", path, error);
    if (!viols || viols->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".violations' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kViolKeys = {"type", "net", "other", "layer", "where"};
    for (std::size_t i = 0; i < viols->arr_val.size(); ++i) {
        const std::string vp = path + ".violations[" + std::to_string(i) + "]";
        const auto& vv = viols->arr_val[i];
        if (vv.kind != JsonValue::Kind::Object || !check_only_keys(vv, kViolKeys, vp, error)) {
            if (error.empty()) error = "Expected violation object at '" + vp + "' in checkpoint JSON.";
            return false;
        }
        StageViolation sv;
        if (!(f = req_field(vv, "type", vp, error)) || !read_string(*f, vp + ".type", sv.type, error)) return false;
        if (!(f = req_field(vv, "net", vp, error)) || !read_string(*f, vp + ".net", sv.net, error)) return false;
        if (!(f = req_field(vv, "other", vp, error)) || !read_string(*f, vp + ".other", sv.other, error)) return false;
        if (!(f = req_field(vv, "layer", vp, error)) || !read_string(*f, vp + ".layer", sv.layer, error)) return false;
        if (!(f = req_field(vv, "where", vp, error)) || !read_vec2(*f, vp + ".where", sv.where, error)) return false;
        s.violations.push_back(std::move(sv));
    }
    return true;
}

void write_power_planes_json(std::ostringstream& os, const PowerPlanePlanReport& pp) {
    if (!pp.enabled && pp.zones.empty() && pp.solid_pad_overrides.empty() && pp.thermal_pad_overrides.empty() &&
        pp.notes.empty()) {
        os << "null";
        return;
    }
    os << "{\"enabled\": " << (pp.enabled ? "true" : "false")
       << ", \"stitching_vias_placed\": " << pp.stitching_vias_placed
       << ", \"return_vias_placed\": " << pp.return_vias_placed
       << ", \"islands_detected\": " << pp.islands_detected
       << ", \"islands_stitched\": " << pp.islands_stitched
       << ", \"islands_remaining\": " << pp.islands_remaining
       << ", \"bridge_vias_placed\": " << pp.bridge_vias_placed
       << ", \"bridge_wires_placed\": " << pp.bridge_wires_placed
       << ", \"bridge_channels_detected\": " << pp.bridge_channels_detected
       << ", \"starved_thermals_detected\": " << pp.starved_thermals_detected
       << ", \"starved_thermals_relaxed\": " << pp.starved_thermals_relaxed
       << ", \"starved_thermals_upgraded\": " << pp.starved_thermals_upgraded
       << ", \"auto_outer_rollback\": " << (pp.auto_outer_rollback ? "true" : "false")
       << ", \"zones\": [";
    for (std::size_t i = 0; i < pp.zones.size(); ++i) {
        if (i) os << ", ";
        const auto& z = pp.zones[i];
        os << "{\"net\": " << z.net
           << ", \"net_name\": " << json_escape(z.net_name)
           << ", \"layer\": " << z.layer
           << ", \"layer_name\": " << json_escape(z.layer_name)
           << ", \"topology\": " << static_cast<int>(z.topology)
           << ", \"priority\": " << z.priority
           << ", \"clearance_um\": " << json_double(z.clearance_um)
           << ", \"min_thickness_um\": " << json_double(z.min_thickness_um)
           << ", \"thermal_gap_um\": " << json_double(z.thermal_gap_um)
           << ", \"thermal_bridge_width_um\": " << json_double(z.thermal_bridge_width_um)
           << ", \"connect_pads_mode\": " << json_escape(z.connect_pads_mode)
           << ", \"copper_thickness_um\": " << json_double(z.copper_thickness_um)
           << ", \"copper_thickness_source\": " << json_escape(z.copper_thickness_source)
           << ", \"outline_dsn\": ";
        write_vec2_array(os, z.outline_dsn);
        os << ", \"area_mm2\": " << json_double(z.area_mm2)
           << ", \"auto_outer_pour\": " << (z.auto_outer_pour ? "true" : "false")
           << ", \"zone_name\": " << json_escape(z.zone_name)
           << ", \"family_id\": " << json_escape(z.family_id)
           << ", \"layers\": ";
        write_int_array(os, z.layers);
        os << ", \"layer_names\": ";
        write_string_array(os, z.layer_names);
        os << "}";
    }
    os << "], \"solid_pad_overrides\": [";
    for (std::size_t i = 0; i < pp.solid_pad_overrides.size(); ++i) {
        if (i) os << ", ";
        const auto& s = pp.solid_pad_overrides[i];
        os << "{\"ref\": " << json_escape(s.ref) << ", \"pin\": " << json_escape(s.pin)
           << ", \"net_name\": " << json_escape(s.net_name) << ", \"layer_name\": " << json_escape(s.layer_name)
           << ", \"valid_spokes\": " << s.valid_spokes << ", \"pos_dsn\": ";
        write_vec2(os, s.pos_dsn);
        os << "}";
    }
    os << "], \"thermal_pad_overrides\": [";
    for (std::size_t i = 0; i < pp.thermal_pad_overrides.size(); ++i) {
        if (i) os << ", ";
        const auto& t = pp.thermal_pad_overrides[i];
        os << "{\"ref\": " << json_escape(t.ref) << ", \"pin\": " << json_escape(t.pin)
           << ", \"net_name\": " << json_escape(t.net_name) << ", \"layer_name\": " << json_escape(t.layer_name)
           << ", \"thermal_gap_um\": " << json_double(t.thermal_gap_um)
           << ", \"thermal_bridge_width_um\": " << json_double(t.thermal_bridge_width_um)
           << ", \"valid_spokes_before\": " << t.valid_spokes_before
           << ", \"valid_spokes_after\": " << t.valid_spokes_after
           << ", \"pos_dsn\": ";
        write_vec2(os, t.pos_dsn);
        os << "}";
    }
    os << "], \"notes\": ";
    write_string_array(os, pp.notes);
    os << "}";
}

bool parse_power_planes_json(const JsonValue& v, const std::string& path, PowerPlanePlanReport& pp,
                             std::string& error) {
    pp = PowerPlanePlanReport{};
    if (v.kind == JsonValue::Kind::Null) return true;
    if (v.kind != JsonValue::Kind::Object) {
        error = "Expected null or object at '" + path + "' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "enabled", "stitching_vias_placed", "return_vias_placed", "islands_detected", "islands_stitched",
        "islands_remaining", "bridge_vias_placed", "bridge_wires_placed", "bridge_channels_detected",
        "starved_thermals_detected", "starved_thermals_relaxed", "starved_thermals_upgraded",
        "auto_outer_rollback", "zones", "solid_pad_overrides", "thermal_pad_overrides", "notes",
    };
    if (!check_only_keys(v, kKeys, path, error)) return false;
    const JsonValue* f = nullptr;
    if (!(f = req_field(v, "enabled", path, error)) || !read_bool(*f, path + ".enabled", pp.enabled, error)) return false;
    if (!(f = req_field(v, "stitching_vias_placed", path, error)) || !read_int(*f, path + ".stitching_vias_placed", pp.stitching_vias_placed, error)) return false;
    if (!(f = req_field(v, "return_vias_placed", path, error)) || !read_int(*f, path + ".return_vias_placed", pp.return_vias_placed, error)) return false;
    if (!(f = req_field(v, "islands_detected", path, error)) || !read_int(*f, path + ".islands_detected", pp.islands_detected, error)) return false;
    if (!(f = req_field(v, "islands_stitched", path, error)) || !read_int(*f, path + ".islands_stitched", pp.islands_stitched, error)) return false;
    if (!(f = req_field(v, "islands_remaining", path, error)) || !read_int(*f, path + ".islands_remaining", pp.islands_remaining, error)) return false;
    if (!(f = req_field(v, "bridge_vias_placed", path, error)) || !read_int(*f, path + ".bridge_vias_placed", pp.bridge_vias_placed, error)) return false;
    if (!(f = req_field(v, "bridge_wires_placed", path, error)) || !read_int(*f, path + ".bridge_wires_placed", pp.bridge_wires_placed, error)) return false;
    if (!(f = req_field(v, "bridge_channels_detected", path, error)) || !read_int(*f, path + ".bridge_channels_detected", pp.bridge_channels_detected, error)) return false;
    if (!(f = req_field(v, "starved_thermals_detected", path, error)) || !read_int(*f, path + ".starved_thermals_detected", pp.starved_thermals_detected, error)) return false;
    if (!(f = req_field(v, "starved_thermals_relaxed", path, error)) || !read_int(*f, path + ".starved_thermals_relaxed", pp.starved_thermals_relaxed, error)) return false;
    if (!(f = req_field(v, "starved_thermals_upgraded", path, error)) || !read_int(*f, path + ".starved_thermals_upgraded", pp.starved_thermals_upgraded, error)) return false;
    if (!(f = req_field(v, "auto_outer_rollback", path, error)) || !read_bool(*f, path + ".auto_outer_rollback", pp.auto_outer_rollback, error)) return false;
    if (!(f = req_field(v, "notes", path, error)) || !read_string_array(*f, path + ".notes", pp.notes, error)) return false;

    const JsonValue* zones = req_field(v, "zones", path, error);
    if (!zones || zones->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".zones' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kZoneKeys = {
        "net", "net_name", "layer", "layer_name", "topology", "priority", "clearance_um", "min_thickness_um",
        "thermal_gap_um", "thermal_bridge_width_um", "connect_pads_mode", "copper_thickness_um",
        "copper_thickness_source", "outline_dsn", "area_mm2", "auto_outer_pour", "zone_name", "family_id",
        "layers", "layer_names",
    };
    for (std::size_t i = 0; i < zones->arr_val.size(); ++i) {
        const std::string zp = path + ".zones[" + std::to_string(i) + "]";
        const auto& zv = zones->arr_val[i];
        if (zv.kind != JsonValue::Kind::Object || !check_only_keys(zv, kZoneKeys, zp, error)) {
            if (error.empty()) error = "Expected zone object at '" + zp + "' in checkpoint JSON.";
            return false;
        }
        PlannedPlaneZone z;
        int topo = 0;
        if (!(f = req_field(zv, "net", zp, error)) || !read_int(*f, zp + ".net", z.net, error)) return false;
        if (!(f = req_field(zv, "net_name", zp, error)) || !read_string(*f, zp + ".net_name", z.net_name, error)) return false;
        if (!(f = req_field(zv, "layer", zp, error)) || !read_int(*f, zp + ".layer", z.layer, error)) return false;
        if (!(f = req_field(zv, "layer_name", zp, error)) || !read_string(*f, zp + ".layer_name", z.layer_name, error)) return false;
        if (!(f = req_field(zv, "topology", zp, error)) || !read_int(*f, zp + ".topology", topo, error)) return false;
        if (topo < 0 || topo > 2) {
            error = "Invalid plane topology at '" + zp + ".topology' in checkpoint JSON.";
            return false;
        }
        z.topology = static_cast<PlaneTopology>(topo);
        if (!(f = req_field(zv, "priority", zp, error)) || !read_int(*f, zp + ".priority", z.priority, error)) return false;
        if (!(f = req_field(zv, "clearance_um", zp, error)) || !read_double(*f, zp + ".clearance_um", z.clearance_um, error)) return false;
        if (!(f = req_field(zv, "min_thickness_um", zp, error)) || !read_double(*f, zp + ".min_thickness_um", z.min_thickness_um, error)) return false;
        if (!(f = req_field(zv, "thermal_gap_um", zp, error)) || !read_double(*f, zp + ".thermal_gap_um", z.thermal_gap_um, error)) return false;
        if (!(f = req_field(zv, "thermal_bridge_width_um", zp, error)) || !read_double(*f, zp + ".thermal_bridge_width_um", z.thermal_bridge_width_um, error)) return false;
        if (!(f = req_field(zv, "connect_pads_mode", zp, error)) || !read_string(*f, zp + ".connect_pads_mode", z.connect_pads_mode, error)) return false;
        if (!(f = req_field(zv, "copper_thickness_um", zp, error)) || !read_double(*f, zp + ".copper_thickness_um", z.copper_thickness_um, error)) return false;
        if (!(f = req_field(zv, "copper_thickness_source", zp, error)) || !read_string(*f, zp + ".copper_thickness_source", z.copper_thickness_source, error)) return false;
        if (!(f = req_field(zv, "outline_dsn", zp, error)) || !read_vec2_array(*f, zp + ".outline_dsn", z.outline_dsn, error)) return false;
        if (!(f = req_field(zv, "area_mm2", zp, error)) || !read_double(*f, zp + ".area_mm2", z.area_mm2, error)) return false;
        if (!(f = req_field(zv, "auto_outer_pour", zp, error)) || !read_bool(*f, zp + ".auto_outer_pour", z.auto_outer_pour, error)) return false;
        if (!(f = req_field(zv, "zone_name", zp, error)) || !read_string(*f, zp + ".zone_name", z.zone_name, error)) return false;
        if (!(f = req_field(zv, "family_id", zp, error)) || !read_string(*f, zp + ".family_id", z.family_id, error)) return false;
        if (!(f = req_field(zv, "layers", zp, error)) || !read_int_array(*f, zp + ".layers", z.layers, error)) return false;
        if (!(f = req_field(zv, "layer_names", zp, error)) || !read_string_array(*f, zp + ".layer_names", z.layer_names, error)) return false;
        pp.zones.push_back(std::move(z));
    }

    const JsonValue* solids = req_field(v, "solid_pad_overrides", path, error);
    if (!solids || solids->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".solid_pad_overrides' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kSolidKeys = {"ref", "pin", "net_name", "layer_name", "valid_spokes", "pos_dsn"};
    for (std::size_t i = 0; i < solids->arr_val.size(); ++i) {
        const std::string sp = path + ".solid_pad_overrides[" + std::to_string(i) + "]";
        const auto& sv = solids->arr_val[i];
        if (sv.kind != JsonValue::Kind::Object || !check_only_keys(sv, kSolidKeys, sp, error)) {
            if (error.empty()) error = "Expected override object at '" + sp + "' in checkpoint JSON.";
            return false;
        }
        SolidConnectPadOverride s;
        if (!(f = req_field(sv, "ref", sp, error)) || !read_string(*f, sp + ".ref", s.ref, error)) return false;
        if (!(f = req_field(sv, "pin", sp, error)) || !read_string(*f, sp + ".pin", s.pin, error)) return false;
        if (!(f = req_field(sv, "net_name", sp, error)) || !read_string(*f, sp + ".net_name", s.net_name, error)) return false;
        if (!(f = req_field(sv, "layer_name", sp, error)) || !read_string(*f, sp + ".layer_name", s.layer_name, error)) return false;
        if (!(f = req_field(sv, "valid_spokes", sp, error)) || !read_int(*f, sp + ".valid_spokes", s.valid_spokes, error)) return false;
        if (!(f = req_field(sv, "pos_dsn", sp, error)) || !read_vec2(*f, sp + ".pos_dsn", s.pos_dsn, error)) return false;
        pp.solid_pad_overrides.push_back(std::move(s));
    }

    const JsonValue* thermals = req_field(v, "thermal_pad_overrides", path, error);
    if (!thermals || thermals->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".thermal_pad_overrides' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kThermKeys = {
        "ref", "pin", "net_name", "layer_name", "thermal_gap_um", "thermal_bridge_width_um",
        "valid_spokes_before", "valid_spokes_after", "pos_dsn",
    };
    for (std::size_t i = 0; i < thermals->arr_val.size(); ++i) {
        const std::string tp = path + ".thermal_pad_overrides[" + std::to_string(i) + "]";
        const auto& tv = thermals->arr_val[i];
        if (tv.kind != JsonValue::Kind::Object || !check_only_keys(tv, kThermKeys, tp, error)) {
            if (error.empty()) error = "Expected override object at '" + tp + "' in checkpoint JSON.";
            return false;
        }
        ThermalReliefPadOverride t;
        if (!(f = req_field(tv, "ref", tp, error)) || !read_string(*f, tp + ".ref", t.ref, error)) return false;
        if (!(f = req_field(tv, "pin", tp, error)) || !read_string(*f, tp + ".pin", t.pin, error)) return false;
        if (!(f = req_field(tv, "net_name", tp, error)) || !read_string(*f, tp + ".net_name", t.net_name, error)) return false;
        if (!(f = req_field(tv, "layer_name", tp, error)) || !read_string(*f, tp + ".layer_name", t.layer_name, error)) return false;
        if (!(f = req_field(tv, "thermal_gap_um", tp, error)) || !read_double(*f, tp + ".thermal_gap_um", t.thermal_gap_um, error)) return false;
        if (!(f = req_field(tv, "thermal_bridge_width_um", tp, error)) || !read_double(*f, tp + ".thermal_bridge_width_um", t.thermal_bridge_width_um, error)) return false;
        if (!(f = req_field(tv, "valid_spokes_before", tp, error)) || !read_int(*f, tp + ".valid_spokes_before", t.valid_spokes_before, error)) return false;
        if (!(f = req_field(tv, "valid_spokes_after", tp, error)) || !read_int(*f, tp + ".valid_spokes_after", t.valid_spokes_after, error)) return false;
        if (!(f = req_field(tv, "pos_dsn", tp, error)) || !read_vec2(*f, tp + ".pos_dsn", t.pos_dsn, error)) return false;
        pp.thermal_pad_overrides.push_back(std::move(t));
    }
    return true;
}

// A checkpoint from a run without recovery has no recovery counters.
template <typename Stats, typename F>
void recovery_fields(Stats& counts, F field) {
    field("nets_checked", counts.nets_checked);
    if constexpr (requires { counts.attempts; }) {
        field("attempts", counts.attempts);
        field("direct_hits", counts.direct_hits);
        field("search_hits", counts.search_hits);
    } else {
        field("gnd_segments_tested", counts.gnd_segments_tested);
        field("signal_routes_found", counts.signal_routes_found);
        field("gnd_reroutes_found", counts.gnd_reroutes_found);
    }
    field("vias_added", counts.vias_added);
    field("connections_gained", counts.connections_gained);
    field("gate_accepted", counts.gate_accepted);
    field("gate_rejected", counts.gate_rejected);
    field("expansions", counts.expansions);
}

template <typename Stats>
void write_recovery_counts(std::ostringstream& os, const char* key, const Stats& counts) {
    if (counts == Stats{}) return;
    os << ", " << json_escape(key) << ": {";
    bool first = true;
    recovery_fields(counts, [&](const char* name, auto value) {
        if (!first) os << ", ";
        first = false;
        os << json_escape(name) << ": " << value;
    });
    os << "}";
}

template <typename Stats>
bool read_recovery_counts(const JsonValue& obj, const char* key, const std::string& path, Stats& counts,
                          std::string& error) {
    const auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) return true;
    const auto& value = it->second;
    const auto prefix = path + "." + key;
    if (value.kind != JsonValue::Kind::Object) {
        error = "Expected recovery counts at '" + prefix + "' in checkpoint JSON.";
        return false;
    }
    std::set<std::string> keys;
    bool ok = true;
    recovery_fields(counts, [&](const char* name, auto& count) {
        if (!ok) return;
        keys.insert(name);
        const auto* field = req_field(value, name, prefix, error);
        if constexpr (std::is_same_v<decltype(count), int&>)
            ok = field && read_int(*field, prefix + "." + name, count, error);
        else
            ok = field && read_ll(*field, prefix + "." + name, count, error);
    });
    return ok && check_only_keys(value, keys, prefix, error);
}

void write_route_result_json(std::ostringstream& os, const RouteResult& r) {
    os << "{\"nets\": [";
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        if (i) os << ", ";
        const auto& nr = r.nets[i];
        os << "{\"wires\": [";
        for (std::size_t wi = 0; wi < nr.wires.size(); ++wi) {
            if (wi) os << ", ";
            const auto& w = nr.wires[wi];
            os << "{\"layer\": " << w.layer << ", \"width\": " << json_double(w.width) << ", \"pts\": ";
            write_vec2_array(os, w.pts);
            os << "}";
        }
        os << "], \"vias\": [";
        for (std::size_t vi = 0; vi < nr.vias.size(); ++vi) {
            if (vi) os << ", ";
            const auto& v = nr.vias[vi];
            os << "{\"padstack\": " << v.padstack << ", \"pos\": ";
            write_vec2(os, v.pos);
            os << "}";
        }
        os << "], \"connections\": " << nr.connections
           << ", \"connections_routed\": " << nr.connections_routed
           << ", \"connections_off_board\": " << nr.connections_off_board
           << ", \"connections_existing\": " << nr.connections_existing
           << ", \"fanout\": " << (nr.fanout ? "true" : "false")
           << ", \"fanout_pads\": ";
        write_u8_array(os, nr.fanout_pads);
        os << ", \"issues\": ";
        write_string_array(os, nr.issues);
        os << "}";
    }
    os << "], \"grid_um\": " << json_double(r.grid_um)
       << ", \"grid_nx\": " << r.grid_nx
       << ", \"grid_ny\": " << r.grid_ny
       << ", \"iterations\": " << r.iterations
       << ", \"nets_to_route\": " << r.nets_to_route
       << ", \"nets_complete\": " << r.nets_complete
       << ", \"connections\": " << r.connections
       << ", \"connections_routed\": " << r.connections_routed
       << ", \"connections_off_board\": " << r.connections_off_board
       << ", \"nets_dropped_by_verifier\": " << r.nets_dropped_by_verifier
       << ", \"nets_skipped\": " << r.nets_skipped
       << ", \"connections_existing\": " << r.connections_existing
       << ", \"nets_not_selected\": " << r.nets_not_selected
       << ", \"fixed_wire_removed\": ";
    write_u8_array(os, r.fixed_wire_removed);
    os << ", \"fixed_via_removed\": ";
    write_u8_array(os, r.fixed_via_removed);
    os << ", \"fixed_wire_kept_parts\": [";
    for (std::size_t i = 0; i < r.fixed_wire_kept_parts.size(); ++i) {
        if (i) os << ", ";
        const auto& [idx, fw] = r.fixed_wire_kept_parts[i];
        os << "{\"index\": " << idx << ", \"net\": " << fw.net << ", \"layer\": " << fw.layer
           << ", \"width\": " << json_double(fw.width) << ", \"locked\": " << (fw.locked ? "true" : "false")
           << ", \"pts\": ";
        write_vec2_array(os, fw.pts);
        os << "}";
    }
    os << "], \"removed_copper\": [";
    for (std::size_t i = 0; i < r.removed_copper.size(); ++i) {
        if (i) os << ", ";
        const auto& rc = r.removed_copper[i];
        os << "{\"net\": " << rc.net << ", \"why\": " << json_escape(rc.why)
           << ", \"segments\": " << rc.segments << ", \"vias\": " << rc.vias
           << ", \"length_um\": " << json_double(rc.length_um) << "}";
    }
    os << "], \"expansions\": " << r.expansions
       << ", \"searches\": " << r.searches
       << ", \"stopped_early\": " << (r.stopped_early ? "true" : "false")
       << ", \"notes\": ";
    write_string_array(os, r.notes);
    write_recovery_counts(os, "clear_path_recovery", r.clear_path_recovery);
    write_recovery_counts(os, "gnd_conegotiate", r.gnd_conegotiate);
    os << ", \"conflict_repair\": {\"probes\": " << r.conflict_repair.probes
       << ", \"zones\": " << r.conflict_repair.zones
       << ", \"candidates\": " << r.conflict_repair.candidates
       << ", \"cores\": " << r.conflict_repair.cores
       << ", \"rejected\": " << r.conflict_repair.rejected
       << ", \"commits\": " << r.conflict_repair.commits
       << ", \"gained\": " << r.conflict_repair.gained
       << ", \"decisions\": " << r.conflict_repair.decisions
       << ", \"expansions\": " << r.conflict_repair.expansions << "}"
       << ", \"used_fab_floor_escalation\": " << (r.used_fab_floor_escalation ? "true" : "false")
       << ", \"escalated_nets\": ";
    write_string_array(os, r.escalated_nets);
    os << ", \"escalation_report_json\": " << json_escape(r.escalation_report_json)
       << ", \"power_planes\": ";
    write_power_planes_json(os, r.power_planes);
    os << "}";
}

bool parse_route_result_json(const JsonValue& v, const Board& board, const std::string& path, RouteResult& r,
                             std::string& error) {
    r = RouteResult{};
    if (v.kind != JsonValue::Kind::Object) {
        error = "Expected result object at '" + path + "' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "nets", "grid_um", "grid_nx", "grid_ny", "iterations", "nets_to_route", "nets_complete",
        "connections", "connections_routed", "connections_off_board", "nets_dropped_by_verifier",
        "nets_skipped", "connections_existing", "nets_not_selected", "fixed_wire_removed",
        "fixed_via_removed", "fixed_wire_kept_parts", "removed_copper", "expansions", "searches",
        "stopped_early", "notes", "clear_path_recovery", "gnd_conegotiate", "conflict_repair", "used_fab_floor_escalation",
        "escalated_nets", "escalation_report_json", "power_planes",
    };
    if (!check_only_keys(v, kKeys, path, error)) return false;
    const JsonValue* f = nullptr;

    const JsonValue* nets = req_field(v, "nets", path, error);
    if (!nets || nets->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".nets' in checkpoint JSON.";
        return false;
    }
    if (!nets->arr_val.empty() && nets->arr_val.size() != board.nets.size()) {
        error = "Checkpoint net count (" + std::to_string(nets->arr_val.size()) +
                ") does not match board net count (" + std::to_string(board.nets.size()) + ").";
        return false;
    }
    static const std::set<std::string> kNetKeys = {
        "wires", "vias", "connections", "connections_routed", "connections_off_board",
        "connections_existing", "fanout", "fanout_pads", "issues",
    };
    static const std::set<std::string> kWireKeys = {"layer", "width", "pts"};
    static const std::set<std::string> kViaKeys = {"padstack", "pos"};
    r.nets.reserve(nets->arr_val.size());
    for (std::size_t ni = 0; ni < nets->arr_val.size(); ++ni) {
        const std::string np = path + ".nets[" + std::to_string(ni) + "]";
        const auto& nv = nets->arr_val[ni];
        if (nv.kind != JsonValue::Kind::Object || !check_only_keys(nv, kNetKeys, np, error)) {
            if (error.empty()) error = "Expected net object at '" + np + "' in checkpoint JSON.";
            return false;
        }
        NetRoute nr;
        const JsonValue* wires = req_field(nv, "wires", np, error);
        if (!wires || wires->kind != JsonValue::Kind::Array) {
            if (error.empty()) error = "Expected array at '" + np + ".wires' in checkpoint JSON.";
            return false;
        }
        for (std::size_t wi = 0; wi < wires->arr_val.size(); ++wi) {
            const std::string wp = np + ".wires[" + std::to_string(wi) + "]";
            const auto& wv = wires->arr_val[wi];
            if (wv.kind != JsonValue::Kind::Object || !check_only_keys(wv, kWireKeys, wp, error)) {
                if (error.empty()) error = "Expected wire object at '" + wp + "' in checkpoint JSON.";
                return false;
            }
            RoutedWire w;
            if (!(f = req_field(wv, "layer", wp, error)) || !read_int(*f, wp + ".layer", w.layer, error)) return false;
            if (w.layer < 0 || static_cast<std::size_t>(w.layer) >= board.layers.size()) {
                error = "Wire layer index out of range at '" + wp + ".layer' in checkpoint JSON.";
                return false;
            }
            if (!(f = req_field(wv, "width", wp, error)) || !read_double(*f, wp + ".width", w.width, error)) return false;
            if (w.width <= 0.0) {
                error = "Wire width must be positive at '" + wp + ".width' in checkpoint JSON.";
                return false;
            }
            if (!(f = req_field(wv, "pts", wp, error)) || !read_vec2_array(*f, wp + ".pts", w.pts, error)) return false;
            if (w.pts.size() < 2) {
                error = "Wire must have at least 2 points at '" + wp + ".pts' in checkpoint JSON.";
                return false;
            }
            nr.wires.push_back(std::move(w));
        }

        const JsonValue* vias = req_field(nv, "vias", np, error);
        if (!vias || vias->kind != JsonValue::Kind::Array) {
            if (error.empty()) error = "Expected array at '" + np + ".vias' in checkpoint JSON.";
            return false;
        }
        for (std::size_t vi = 0; vi < vias->arr_val.size(); ++vi) {
            const std::string vp = np + ".vias[" + std::to_string(vi) + "]";
            const auto& vv = vias->arr_val[vi];
            if (vv.kind != JsonValue::Kind::Object || !check_only_keys(vv, kViaKeys, vp, error)) {
                if (error.empty()) error = "Expected via object at '" + vp + "' in checkpoint JSON.";
                return false;
            }
            RoutedVia via;
            if (!(f = req_field(vv, "padstack", vp, error)) || !read_int(*f, vp + ".padstack", via.padstack, error)) return false;
            if (via.padstack < 0 || static_cast<std::size_t>(via.padstack) >= board.vias.size()) {
                error = "Via padstack index out of range at '" + vp + ".padstack' in checkpoint JSON.";
                return false;
            }
            if (!(f = req_field(vv, "pos", vp, error)) || !read_vec2(*f, vp + ".pos", via.pos, error)) return false;
            nr.vias.push_back(via);
        }

        if (!(f = req_field(nv, "connections", np, error)) || !read_int(*f, np + ".connections", nr.connections, error)) return false;
        if (!(f = req_field(nv, "connections_routed", np, error)) || !read_int(*f, np + ".connections_routed", nr.connections_routed, error)) return false;
        if (!(f = req_field(nv, "connections_off_board", np, error)) || !read_int(*f, np + ".connections_off_board", nr.connections_off_board, error)) return false;
        if (!(f = req_field(nv, "connections_existing", np, error)) || !read_int(*f, np + ".connections_existing", nr.connections_existing, error)) return false;
        if (!(f = req_field(nv, "fanout", np, error)) || !read_bool(*f, np + ".fanout", nr.fanout, error)) return false;
        if (!(f = req_field(nv, "fanout_pads", np, error)) || !read_u8_array(*f, np + ".fanout_pads", nr.fanout_pads, error)) return false;
        if (!(f = req_field(nv, "issues", np, error)) || !read_string_array(*f, np + ".issues", nr.issues, error)) return false;
        r.nets.push_back(std::move(nr));
    }

    if (!(f = req_field(v, "grid_um", path, error)) || !read_double(*f, path + ".grid_um", r.grid_um, error)) return false;
    if (!(f = req_field(v, "grid_nx", path, error)) || !read_int(*f, path + ".grid_nx", r.grid_nx, error)) return false;
    if (!(f = req_field(v, "grid_ny", path, error)) || !read_int(*f, path + ".grid_ny", r.grid_ny, error)) return false;
    if (!(f = req_field(v, "iterations", path, error)) || !read_int(*f, path + ".iterations", r.iterations, error)) return false;
    if (!(f = req_field(v, "nets_to_route", path, error)) || !read_int(*f, path + ".nets_to_route", r.nets_to_route, error)) return false;
    if (!(f = req_field(v, "nets_complete", path, error)) || !read_int(*f, path + ".nets_complete", r.nets_complete, error)) return false;
    if (!(f = req_field(v, "connections", path, error)) || !read_int(*f, path + ".connections", r.connections, error)) return false;
    if (!(f = req_field(v, "connections_routed", path, error)) || !read_int(*f, path + ".connections_routed", r.connections_routed, error)) return false;
    if (!(f = req_field(v, "connections_off_board", path, error)) || !read_int(*f, path + ".connections_off_board", r.connections_off_board, error)) return false;
    if (!(f = req_field(v, "nets_dropped_by_verifier", path, error)) || !read_int(*f, path + ".nets_dropped_by_verifier", r.nets_dropped_by_verifier, error)) return false;
    if (!(f = req_field(v, "nets_skipped", path, error)) || !read_int(*f, path + ".nets_skipped", r.nets_skipped, error)) return false;
    if (!(f = req_field(v, "connections_existing", path, error)) || !read_int(*f, path + ".connections_existing", r.connections_existing, error)) return false;
    if (!(f = req_field(v, "nets_not_selected", path, error)) || !read_int(*f, path + ".nets_not_selected", r.nets_not_selected, error)) return false;
    if (!(f = req_field(v, "fixed_wire_removed", path, error)) || !read_u8_array(*f, path + ".fixed_wire_removed", r.fixed_wire_removed, error)) return false;
    if (!r.fixed_wire_removed.empty() && r.fixed_wire_removed.size() != board.fixed_wires.size()) {
        error = "Checkpoint fixed_wire_removed length does not match board fixed wires.";
        return false;
    }
    if (!(f = req_field(v, "fixed_via_removed", path, error)) || !read_u8_array(*f, path + ".fixed_via_removed", r.fixed_via_removed, error)) return false;
    if (!r.fixed_via_removed.empty() && r.fixed_via_removed.size() != board.fixed_vias.size()) {
        error = "Checkpoint fixed_via_removed length does not match board fixed vias.";
        return false;
    }

    const JsonValue* kept = req_field(v, "fixed_wire_kept_parts", path, error);
    if (!kept || kept->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".fixed_wire_kept_parts' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeptKeys = {"index", "net", "layer", "width", "locked", "pts"};
    for (std::size_t i = 0; i < kept->arr_val.size(); ++i) {
        const std::string kp = path + ".fixed_wire_kept_parts[" + std::to_string(i) + "]";
        const auto& kv = kept->arr_val[i];
        if (kv.kind != JsonValue::Kind::Object || !check_only_keys(kv, kKeptKeys, kp, error)) {
            if (error.empty()) error = "Expected kept-part object at '" + kp + "' in checkpoint JSON.";
            return false;
        }
        int idx = 0;
        FixedWire fw;
        if (!(f = req_field(kv, "index", kp, error)) || !read_int(*f, kp + ".index", idx, error)) return false;
        if (!(f = req_field(kv, "net", kp, error)) || !read_int(*f, kp + ".net", fw.net, error)) return false;
        if (!(f = req_field(kv, "layer", kp, error)) || !read_int(*f, kp + ".layer", fw.layer, error)) return false;
        if (!(f = req_field(kv, "width", kp, error)) || !read_double(*f, kp + ".width", fw.width, error)) return false;
        if (!(f = req_field(kv, "locked", kp, error)) || !read_bool(*f, kp + ".locked", fw.locked, error)) return false;
        if (!(f = req_field(kv, "pts", kp, error)) || !read_vec2_array(*f, kp + ".pts", fw.pts, error)) return false;
        r.fixed_wire_kept_parts.emplace_back(idx, std::move(fw));
    }

    const JsonValue* rem = req_field(v, "removed_copper", path, error);
    if (!rem || rem->kind != JsonValue::Kind::Array) {
        if (error.empty()) error = "Expected array at '" + path + ".removed_copper' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kRemKeys = {"net", "why", "segments", "vias", "length_um"};
    for (std::size_t i = 0; i < rem->arr_val.size(); ++i) {
        const std::string rp = path + ".removed_copper[" + std::to_string(i) + "]";
        const auto& rv = rem->arr_val[i];
        if (rv.kind != JsonValue::Kind::Object || !check_only_keys(rv, kRemKeys, rp, error)) {
            if (error.empty()) error = "Expected removed-copper object at '" + rp + "' in checkpoint JSON.";
            return false;
        }
        RemovedCopper rc;
        if (!(f = req_field(rv, "net", rp, error)) || !read_int(*f, rp + ".net", rc.net, error)) return false;
        if (!(f = req_field(rv, "why", rp, error)) || !read_string(*f, rp + ".why", rc.why, error)) return false;
        if (!(f = req_field(rv, "segments", rp, error)) || !read_int(*f, rp + ".segments", rc.segments, error)) return false;
        if (!(f = req_field(rv, "vias", rp, error)) || !read_int(*f, rp + ".vias", rc.vias, error)) return false;
        if (!(f = req_field(rv, "length_um", rp, error)) || !read_double(*f, rp + ".length_um", rc.length_um, error)) return false;
        r.removed_copper.push_back(std::move(rc));
    }

    if (!(f = req_field(v, "expansions", path, error)) || !read_ll(*f, path + ".expansions", r.expansions, error)) return false;
    if (!(f = req_field(v, "searches", path, error)) || !read_ll(*f, path + ".searches", r.searches, error)) return false;
    if (!(f = req_field(v, "stopped_early", path, error)) || !read_bool(*f, path + ".stopped_early", r.stopped_early, error)) return false;
    if (!(f = req_field(v, "notes", path, error)) || !read_string_array(*f, path + ".notes", r.notes, error)) return false;

    if (!read_recovery_counts(v, "clear_path_recovery", path, r.clear_path_recovery, error) ||
        !read_recovery_counts(v, "gnd_conegotiate", path, r.gnd_conegotiate, error)) return false;
    const JsonValue* cr = req_field(v, "conflict_repair", path, error);
    if (!cr || cr->kind != JsonValue::Kind::Object) {
        if (error.empty()) error = "Expected object at '" + path + ".conflict_repair' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kCrKeys = {
        "probes", "zones", "candidates", "cores", "rejected", "commits", "gained", "decisions", "expansions",
    };
    if (!check_only_keys(*cr, kCrKeys, path + ".conflict_repair", error)) return false;
    if (!(f = req_field(*cr, "probes", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.probes", r.conflict_repair.probes, error)) return false;
    if (!(f = req_field(*cr, "zones", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.zones", r.conflict_repair.zones, error)) return false;
    if (!(f = req_field(*cr, "candidates", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.candidates", r.conflict_repair.candidates, error)) return false;
    if (!(f = req_field(*cr, "cores", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.cores", r.conflict_repair.cores, error)) return false;
    if (!(f = req_field(*cr, "rejected", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.rejected", r.conflict_repair.rejected, error)) return false;
    if (!(f = req_field(*cr, "commits", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.commits", r.conflict_repair.commits, error)) return false;
    if (!(f = req_field(*cr, "gained", path + ".conflict_repair", error)) || !read_int(*f, path + ".conflict_repair.gained", r.conflict_repair.gained, error)) return false;
    if (!(f = req_field(*cr, "decisions", path + ".conflict_repair", error)) || !read_ll(*f, path + ".conflict_repair.decisions", r.conflict_repair.decisions, error)) return false;
    if (!(f = req_field(*cr, "expansions", path + ".conflict_repair", error)) || !read_ll(*f, path + ".conflict_repair.expansions", r.conflict_repair.expansions, error)) return false;

    if (!(f = req_field(v, "used_fab_floor_escalation", path, error)) || !read_bool(*f, path + ".used_fab_floor_escalation", r.used_fab_floor_escalation, error)) return false;
    if (!(f = req_field(v, "escalated_nets", path, error)) || !read_string_array(*f, path + ".escalated_nets", r.escalated_nets, error)) return false;
    if (!(f = req_field(v, "escalation_report_json", path, error)) || !read_string(*f, path + ".escalation_report_json", r.escalation_report_json, error)) return false;
    if (!(f = req_field(v, "power_planes", path, error)) || !parse_power_planes_json(*f, path + ".power_planes", r.power_planes, error)) return false;
    return true;
}

void write_options_state_json(std::ostringstream& os, const NativeCheckpointOptionsState& s) {
    os << "{\"escape_planner\": " << (s.escape_planner ? "true" : "false")
       << ", \"escape_lanes\": " << (s.escape_lanes ? "true" : "false")
       << ", \"cleanup\": " << (s.cleanup ? "true" : "false")
       << ", \"drop_dangling\": " << (s.drop_dangling ? "true" : "false")
       << ", \"wide_batch\": " << (s.wide_batch ? "true" : "false")
       << ", \"parallel_astar\": " << (s.parallel_astar ? "true" : "false")
       << ", \"global_route\": " << (s.global_route ? "true" : "false")
       << ", \"portfolio\": " << s.portfolio
       << ", \"max_iterations\": " << s.max_iterations
       << ", \"incremental\": " << s.incremental
       << ", \"auto_planes\": " << (s.auto_planes ? "true" : "false")
       << ", \"power_stage_pours\": " << (s.power_stage_pours ? "true" : "false")
       << ", \"allow_split_planes\": " << (s.allow_split_planes ? "true" : "false")
       << ", \"plane_share_um\": " << json_double(s.plane_share_um)
       << ", \"stitch_spacing_mm\": " << json_double(s.stitch_spacing_mm)
       << ", \"plane_specs\": ";
    write_string_array(os, s.plane_specs);
    os << ", \"plane_solid_nets\": ";
    write_string_array(os, s.plane_solid_nets);
    os << ", \"only_nets\": ";
    write_string_array(os, s.only_nets);
    os << ", \"only_parts\": ";
    write_string_array(os, s.only_parts);
    os << ", \"reroute_nets\": ";
    write_string_array(os, s.reroute_nets);
    os << ", \"skip_nets\": ";
    write_string_array(os, s.skip_nets);
    os << ", \"net_current_nets\": ";
    write_string_array(os, s.net_current_nets);
    os << "}";
}

bool parse_options_state_json(const JsonValue& v, const std::string& path, NativeCheckpointOptionsState& s,
                              std::string& error) {
    if (v.kind != JsonValue::Kind::Object) {
        error = "Expected options_state object at '" + path + "' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kKeys = {
        "escape_planner", "escape_lanes", "cleanup", "drop_dangling", "wide_batch", "parallel_astar",
        "global_route", "portfolio", "max_iterations", "incremental", "auto_planes", "power_stage_pours",
        "allow_split_planes", "plane_share_um", "stitch_spacing_mm", "plane_specs", "plane_solid_nets",
        "only_nets", "only_parts", "reroute_nets", "skip_nets", "net_current_nets",
    };
    if (!check_only_keys(v, kKeys, path, error)) return false;
    const JsonValue* f = nullptr;
    if (!(f = req_field(v, "escape_planner", path, error)) || !read_bool(*f, path + ".escape_planner", s.escape_planner, error)) return false;
    if (!(f = req_field(v, "escape_lanes", path, error)) || !read_bool(*f, path + ".escape_lanes", s.escape_lanes, error)) return false;
    if (!(f = req_field(v, "cleanup", path, error)) || !read_bool(*f, path + ".cleanup", s.cleanup, error)) return false;
    if (!(f = req_field(v, "drop_dangling", path, error)) || !read_bool(*f, path + ".drop_dangling", s.drop_dangling, error)) return false;
    if (!(f = req_field(v, "wide_batch", path, error)) || !read_bool(*f, path + ".wide_batch", s.wide_batch, error)) return false;
    if (!(f = req_field(v, "parallel_astar", path, error)) || !read_bool(*f, path + ".parallel_astar", s.parallel_astar, error)) return false;
    if (!(f = req_field(v, "global_route", path, error)) || !read_bool(*f, path + ".global_route", s.global_route, error)) return false;
    if (!(f = req_field(v, "portfolio", path, error)) || !read_int(*f, path + ".portfolio", s.portfolio, error)) return false;
    if (!(f = req_field(v, "max_iterations", path, error)) || !read_int(*f, path + ".max_iterations", s.max_iterations, error)) return false;
    if (!(f = req_field(v, "incremental", path, error)) || !read_int(*f, path + ".incremental", s.incremental, error)) return false;
    if (!(f = req_field(v, "auto_planes", path, error)) || !read_bool(*f, path + ".auto_planes", s.auto_planes, error)) return false;
    if (!(f = req_field(v, "power_stage_pours", path, error)) || !read_bool(*f, path + ".power_stage_pours", s.power_stage_pours, error)) return false;
    if (!(f = req_field(v, "allow_split_planes", path, error)) || !read_bool(*f, path + ".allow_split_planes", s.allow_split_planes, error)) return false;
    if (!(f = req_field(v, "plane_share_um", path, error)) || !read_double(*f, path + ".plane_share_um", s.plane_share_um, error)) return false;
    if (!(f = req_field(v, "stitch_spacing_mm", path, error)) || !read_double(*f, path + ".stitch_spacing_mm", s.stitch_spacing_mm, error)) return false;
    if (!(f = req_field(v, "plane_specs", path, error)) || !read_string_array(*f, path + ".plane_specs", s.plane_specs, error)) return false;
    if (!(f = req_field(v, "plane_solid_nets", path, error)) || !read_string_array(*f, path + ".plane_solid_nets", s.plane_solid_nets, error)) return false;
    if (!(f = req_field(v, "only_nets", path, error)) || !read_string_array(*f, path + ".only_nets", s.only_nets, error)) return false;
    if (!(f = req_field(v, "only_parts", path, error)) || !read_string_array(*f, path + ".only_parts", s.only_parts, error)) return false;
    if (!(f = req_field(v, "reroute_nets", path, error)) || !read_string_array(*f, path + ".reroute_nets", s.reroute_nets, error)) return false;
    if (!(f = req_field(v, "skip_nets", path, error)) || !read_string_array(*f, path + ".skip_nets", s.skip_nets, error)) return false;
    if (!(f = req_field(v, "net_current_nets", path, error)) || !read_string_array(*f, path + ".net_current_nets", s.net_current_nets, error)) return false;
    return true;
}

}  // namespace

fs::path default_native_checkpoint_path(const fs::path& pcb_out_path) {
    fs::path p = pcb_out_path;
    p += ".checkpoint.json";
    return p;
}

NativeCheckpointOptionsState capture_checkpoint_options_state(const RouterOptions& opt) {
    NativeCheckpointOptionsState s;
    s.escape_planner = opt.escape_planner;
    s.escape_lanes = opt.escape_lanes;
    s.cleanup = opt.cleanup;
    s.drop_dangling = opt.drop_dangling;
    s.wide_batch = opt.wide_batch;
    s.parallel_astar = opt.parallel_astar;
    s.global_route = opt.global_route;
    s.portfolio = opt.portfolio;
    s.max_iterations = opt.max_iterations;
    s.incremental = opt.incremental;
    s.auto_planes = opt.auto_planes;
    s.power_stage_pours = opt.power_stage_pours;
    s.allow_split_planes = opt.allow_split_planes;
    s.plane_share_um = opt.plane_share_um;
    s.stitch_spacing_mm = opt.stitch_spacing_mm;
    s.plane_specs = opt.plane_specs;
    s.plane_solid_nets = opt.plane_solid_nets;
    s.only_nets = opt.only_nets;
    s.only_parts = opt.only_parts;
    s.reroute_nets = opt.reroute_nets;
    s.skip_nets = opt.skip_nets;
    s.net_current_nets.reserve(opt.net_currents.size());
    for (const auto& nc : opt.net_currents) s.net_current_nets.push_back(nc.net);
    return s;
}

void apply_checkpoint_options_state(const NativeCheckpointOptionsState& s, RouterOptions& opt) {
    opt.escape_planner = s.escape_planner;
    opt.escape_lanes = s.escape_lanes;
    opt.cleanup = s.cleanup;
    opt.drop_dangling = s.drop_dangling;
    opt.wide_batch = s.wide_batch;
    opt.parallel_astar = s.parallel_astar;
    opt.global_route = s.global_route;
    opt.portfolio = s.portfolio;
    opt.max_iterations = s.max_iterations;
    opt.incremental = s.incremental;
    opt.auto_planes = s.auto_planes;
    opt.power_stage_pours = s.power_stage_pours;
    opt.allow_split_planes = s.allow_split_planes;
    opt.plane_share_um = s.plane_share_um;
    opt.stitch_spacing_mm = s.stitch_spacing_mm;
    opt.plane_specs = s.plane_specs;
    opt.plane_solid_nets = s.plane_solid_nets;
    opt.only_nets = s.only_nets;
    opt.only_parts = s.only_parts;
    opt.reroute_nets = s.reroute_nets;
    opt.skip_nets = s.skip_nets;
    if (!opt.net_currents.empty()) {
        const std::set<std::string> keep(s.net_current_nets.begin(), s.net_current_nets.end());
        opt.net_currents.erase(
            std::remove_if(opt.net_currents.begin(), opt.net_currents.end(),
                           [&](const NetCurrentSpec& nc) { return !keep.count(nc.net); }),
            opt.net_currents.end());
    }
}

std::string canonical_checkpoint_plan_json(const RoutingPlan& plan) {
    RoutingPlan norm = plan;
    if (norm.fab_tier && *norm.fab_tier == FabTier::None) norm.fab_tier.reset();
    for (PlanStage& st : norm.stages) {
        if (auto* rp = std::get_if<RouteStageParams>(&st.params)) {
            rp->threads = 0;
        }
    }
    return serialize_routing_plan_json(norm);
}

std::string build_native_checkpoint_options_json(const RouterOptions& opt,
                                                 const NativeCheckpointOptionContext& ctx) {
    auto sorted_copy = [](std::vector<std::string> items) {
        std::sort(items.begin(), items.end());
        return items;
    };
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{";
    if (ctx.diff_staggered_crossover) os << "\"diff_staggered_crossover\": true,";
    if (ctx.diff_escape_guard) os << "\"diff_escape_guard\": true,";
    os << "\"add_teardrops\": " << (ctx.add_teardrops ? "true" : "false");
    os << ", \"allow_partial_vias\": " << (opt.allow_partial_vias ? "true" : "false");
    os << ", \"allow_split_planes\": " << (opt.allow_split_planes ? "true" : "false");
    if (opt.topological_cdt) os << ", \"topological_cdt\": true";
    if (opt.tangent_paths) os << ", \"tangent_paths\": true";
    os << ", \"arc_fillets\": " << (opt.arc_fillets ? "true" : "false");
    os << ", \"astar_weight\": " << json_double(opt.astar_weight);
    os << ", \"auto_planes\": " << (opt.auto_planes ? "true" : "false");
    os << ", \"auto_stitch_pitch\": " << (opt.auto_stitch_pitch ? "true" : "false");
    os << ", \"autoroute\": " << (ctx.autoroute ? "true" : "false");
    os << ", \"batch_size\": " << opt.batch_size;
    os << ", \"bend_cost\": " << json_double(opt.bend_cost);
    os << ", \"bus_corridors\": " << (opt.bus_corridors ? "true" : "false");
    os << ", \"bus_lane_orders\": " << (opt.bus_lane_orders ? "true" : "false");
    os << ", \"c10_pad_recovery\": " << (opt.c10_pad_recovery ? "true" : "false");
    os << ", \"clamp_net_class_min\": " << (ctx.clamp_net_class_min ? "true" : "false");
    os << ", \"cleanup\": " << (opt.cleanup ? "true" : "false");
    os << ", \"clearance_margin_um\": " << json_double(opt.clearance_margin_um);
    os << ", \"conflict_repair\": " << (opt.conflict_repair ? "true" : "false");
    // Keep the previous hash when both recovery passes are off.
    if (opt.post_smooth_recovery) os << ", \"post_smooth_recovery\": true";
    if (opt.gnd_conegotiate) os << ", \"gnd_conegotiate\": true";
    os << ", \"core_grow\": " << (opt.core_grow ? "true" : "false");
    os << ", \"convergence\": {"
       << "\"big_partial\": " << opt.convergence.big_partial
       << ", \"conflict_order\": " << (opt.convergence.conflict_order ? "true" : "false")
       << ", \"endgame_handoff\": " << opt.convergence.endgame_handoff
       << ", \"history_decay\": " << (opt.convergence.history_decay ? "true" : "false")
       << ", \"history_spread\": " << (opt.convergence.history_spread ? "true" : "false")
       << ", \"soft_margin\": " << (opt.convergence.soft_margin ? "true" : "false")
       << ", \"tail_partial\": " << opt.convergence.tail_partial
       << ", \"two_phase\": " << (opt.convergence.two_phase ? "true" : "false") << "}";
    os << ", \"detour_ratio\": " << json_double(opt.detour_ratio);
    os << ", \"detour_retry\": " << (opt.detour_retry ? "true" : "false");
    os << ", \"detour_vias\": " << opt.detour_vias;
    os << ", \"drop_dangling\": " << (opt.drop_dangling ? "true" : "false");
    os << ", \"edge_clearance_um\": " << json_double(opt.edge_clearance_um);
    os << ", \"edge_pad_windows\": " << (opt.edge_pad_windows ? "true" : "false");
    os << ", \"escalation_fab_tier\": " << json_escape(fab_tier_name(opt.escalation.fab_tier));
    os << ", \"escalation_mode\": " << json_escape(escalation_mode_label(opt.escalation.mode));
    os << ", \"escape_lanes\": " << (opt.escape_lanes ? "true" : "false");
    os << ", \"escape_planner\": " << (opt.escape_planner ? "true" : "false");
    os << ", \"fab_profile\": " << json_escape(ctx.fab_profile);
    os << ", \"first_pass_at_once\": " << (opt.first_pass_at_once ? "true" : "false");
    os << ", \"global_route\": " << (opt.global_route ? "true" : "false");
    // Keep the original checkpoint hash when the option is off.
    if (opt.gpu_escape_macros) os << ", \"gpu_escape_macros\": true";
    if (opt.gpu_mis_advisory) {
        os << ", \"gpu_mis_advisory\": true, \"gpu_mis_min_candidates\": " << opt.gpu_mis_min_candidates;
    }
    os << ", \"grid_um\": " << json_double(opt.grid_um);
    os << ", \"guide_layers\": ";
    write_string_array(os, sorted_copy(ctx.guide_layers));
    os << ", \"guide_mode\": " << json_escape(guide_mode_label(opt.guide_options.mode));
    os << ", \"hist_increment\": " << json_double(opt.hist_increment);
    os << ", \"hole_clearance_um\": " << json_double(opt.hole_clearance_um);
    os << ", \"hole_to_hole_um\": " << json_double(opt.hole_to_hole_um);
    os << ", \"incremental\": " << opt.incremental;
    os << ", \"keep_away_rules\": [";
    for (std::size_t i = 0; i < opt.keep_away_rules.size(); ++i) {
        if (i) os << ", ";
        const auto& k = opt.keep_away_rules[i];
        os << "{\"name\": " << json_escape(k.name)
           << ", \"a_kind\": " << static_cast<int>(k.group_a.kind)
           << ", \"a_pattern\": " << json_escape(k.group_a.pattern)
           << ", \"b_kind\": " << static_cast<int>(k.group_b.kind)
           << ", \"b_pattern\": " << json_escape(k.group_b.pattern)
           << ", \"min_clearance_um\": " << json_double(k.min_clearance_um)
           << ", \"soft_distance_um\": " << json_double(k.soft_distance_um)
           << ", \"soft_cost_penalty\": " << json_double(k.soft_cost_penalty) << "}";
    }
    os << "]";
    os << ", \"layer_cost_multipliers\": [";
    for (std::size_t i = 0; i < opt.layer_cost_multipliers.size(); ++i) {
        if (i) os << ", ";
        os << "{\"layer\": " << json_escape(opt.layer_cost_multipliers[i].layer_name)
           << ", \"multiplier\": " << json_double(opt.layer_cost_multipliers[i].multiplier) << "}";
    }
    os << "]";
    if (opt.router_profile) os << ", \"router_profile\": " << opt.router_profile->json();
    os << ", \"layer_direction_cost\": " << json_double(opt.layer_direction_cost);
    os << ", \"max_expansions\": " << opt.max_expansions;
    os << ", \"max_iterations\": " << opt.max_iterations;
    os << ", \"min_clearance_um\": " << json_double(opt.min_clearance_um);
    os << ", \"native_plan\": " << (ctx.native_plan ? "true" : "false");
    os << ", \"neckdown_um\": " << json_double(opt.neckdown_um);
    {
        std::vector<NetCurrentSpec> sorted_currents = opt.net_currents;
        std::sort(sorted_currents.begin(), sorted_currents.end(),
                  [](const NetCurrentSpec& a, const NetCurrentSpec& b) {
                      if (a.net != b.net) return a.net < b.net;
                      if (a.from_pin != b.from_pin) return a.from_pin < b.from_pin;
                      if (a.to_pin != b.to_pin) return a.to_pin < b.to_pin;
                      if (a.current_a != b.current_a) return a.current_a < b.current_a;
                      if (a.temp_rise_c != b.temp_rise_c) return a.temp_rise_c < b.temp_rise_c;
                      return a.ambient_temp_c < b.ambient_temp_c;
                  });
        os << ", \"net_currents\": [";
        for (std::size_t i = 0; i < sorted_currents.size(); ++i) {
            if (i) os << ", ";
            const auto& nc = sorted_currents[i];
            os << "{\"ambient_temp_c\": " << json_double(nc.ambient_temp_c)
               << ", \"current_a\": " << json_double(nc.current_a)
               << ", \"from_pin\": " << json_escape(nc.from_pin)
               << ", \"net\": " << json_escape(nc.net)
               << ", \"temp_rise_c\": " << json_double(nc.temp_rise_c)
               << ", \"to_pin\": " << json_escape(nc.to_pin) << "}";
        }
        os << "]";
    }
    os << ", \"net_layer_restrictions\": [";
    for (std::size_t i = 0; i < opt.net_layer_restrictions.size(); ++i) {
        if (i) os << ", ";
        const auto& r = opt.net_layer_restrictions[i];
        os << "{\"target\": " << static_cast<int>(r.target)
           << ", \"pattern\": " << json_escape(r.pattern)
           << ", \"allowed_layers\": ";
        write_string_array(os, r.allowed_layers);
        os << "}";
    }
    os << "]";
    os << ", \"no_neckdown_classes\": ";
    write_string_array(os, opt.no_neckdown_classes);
    if (opt.protect_outer_power_layers) os << ", \"protect_outer_power_layers\": true";
    if (!opt.power_layer_allowlist.empty()) {
        os << ", \"power_layer_allowlist\": ";
        write_string_array(os, sorted_copy(opt.power_layer_allowlist));
    }
    os << ", \"normalize_existing\": " << (ctx.normalize_existing ? "true" : "false");
    os << ", \"obstacle_zones\": " << (opt.obstacle_zones ? "true" : "false");
    os << ", \"only_nets\": ";
    write_string_array(os, sorted_copy(opt.only_nets));
    os << ", \"only_parts\": ";
    write_string_array(os, sorted_copy(opt.only_parts));
    os << ", \"parallel_astar\": " << (opt.parallel_astar ? "true" : "false");
    os << ", \"parallel_endgame\": " << (opt.parallel_endgame ? "true" : "false");
    os << ", \"partial_negotiation\": " << (opt.partial_negotiation ? "true" : "false");
    os << ", \"pass_rollback\": " << (opt.pass_rollback ? "true" : "false");
    os << ", \"pin_order\": " << json_escape(pin_order_label(opt.pin_order));
    os << ", \"plane_fanout_um\": " << json_double(opt.plane_fanout_um);
    os << ", \"plane_share_um\": " << json_double(opt.plane_share_um);
    os << ", \"plane_solid_nets\": ";
    write_string_array(os, sorted_copy(opt.plane_solid_nets));
    os << ", \"plane_specs\": ";
    write_string_array(os, opt.plane_specs);
    os << ", \"plane_thru_hole_only\": " << (opt.plane_thru_hole_only ? "true" : "false");
    os << ", \"portfolio\": " << opt.portfolio;
    os << ", \"pour_layer_cost\": " << (ctx.pour_layer_cost ? "true" : "false");
    os << ", \"power_stage_pours\": " << (opt.power_stage_pours ? "true" : "false");
    os << ", \"power_width_fallback\": " << (opt.power_width_fallback ? "true" : "false");
    os << ", \"pres_growth\": " << json_double(opt.pres_growth);
    os << ", \"protected_nets\": ";
    write_string_array(os, sorted_copy(opt.protected_nets));
    os << ", \"prune_unroutable\": " << (opt.prune_unroutable ? "true" : "false");
    os << ", \"qfn_underpad_escape\": " << (opt.qfn_underpad_escape ? "true" : "false");
    os << ", \"repair_bar_locked\": " << (opt.repair_bar_locked ? "true" : "false");
    os << ", \"repair_hygiene\": " << (ctx.repair_hygiene ? "true" : "false");
    os << ", \"repair_rounds\": " << opt.repair_rounds;
    os << ", \"reroute_nets\": ";
    write_string_array(os, sorted_copy(opt.reroute_nets));
    os << ", \"rnd_decompose\": " << (opt.rnd_decompose ? "true" : "false");
    os << ", \"route_tidy\": " << (opt.route_tidy ? "true" : "false");
    os << ", \"routed_margin_um\": " << json_double(opt.routed_margin_um);
    os << ", \"rule_floors\": [";
    for (std::size_t i = 0; i < ctx.rule_floors.size(); ++i) {
        if (i) os << ", ";
        const auto& rf = ctx.rule_floors[i];
        os << "{\"target\": " << static_cast<int>(rf.target)
           << ", \"pattern\": " << json_escape(rf.pattern)
           << ", \"width\": " << json_double(rf.width)
           << ", \"clearance\": " << json_double(rf.clearance) << "}";
    }
    os << "]";
    os << ", \"search_contract\": " << json_escape(search_contract_label(opt.search_contract));
    os << ", \"skip_nets\": ";
    write_string_array(os, sorted_copy(opt.skip_nets));
    os << ", \"snapshot_apart\": " << opt.snapshot_apart;
    os << ", \"snapshot_batch\": " << opt.snapshot_batch;
    os << ", \"snapshot_halve_every\": " << opt.snapshot_halve_every;
    os << ", \"stall_iterations\": " << opt.stall_iterations;
    os << ", \"stitch_spacing_mm\": " << json_double(opt.stitch_spacing_mm);
    os << ", \"stop_on_ignored_rule\": " << (ctx.stop_on_ignored_rule ? "true" : "false");
    os << ", \"temp_rise_c\": " << json_double(opt.temp_rise_c);
    os << ", \"use_route_via_reduction\": " << (ctx.use_route_via_reduction ? "true" : "false");
    os << ", \"via_cost\": " << json_double(opt.via_cost);
    os << ", \"via_spans\": ";
    write_string_array(os, ctx.via_spans);
    os << ", \"wide_batch\": " << (opt.wide_batch ? "true" : "false");
    os << ", \"widen_kept\": [";
    for (std::size_t i = 0; i < opt.widen_kept.size(); ++i) {
        if (i) os << ", ";
        os << "{\"net\": " << json_escape(opt.widen_kept[i].net)
           << ", \"target_width_um\": " << json_double(opt.widen_kept[i].target_width_um) << "}";
    }
    os << "]";
    os << ", \"yield_stop_exp_per_cleared\": " << opt.yield_stop_exp_per_cleared;
    os << "}";
    return os.str();
}

std::string serialize_native_checkpoint_json(const NativeCheckpointInputs& inputs,
                                             const std::string& canonical_options_json,
                                             const std::string& options_sha256,
                                             const std::string& checkpoint_pcb_file,
                                             const std::string& checkpoint_pcb_sha256,
                                             const NativeCheckpointRunnerState& state) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << kNativePlanCheckpointSchemaVersion << ",\n";
    os << "  \"kind\": " << json_escape(kNativePlanCheckpointKind) << ",\n";
    os << "  \"checkpoint_pcb_file\": " << json_escape(checkpoint_pcb_file) << ",\n";
    os << "  \"checkpoint_pcb_sha256\": " << json_escape(checkpoint_pcb_sha256) << ",\n";
    os << "  \"next_stage_index\": " << state.next_stage_index << ",\n";
    os << "  \"total_stages\": " << state.total_stages << ",\n";
    os << "  \"plan_name\": " << json_escape(state.plan_name) << ",\n";
    os << "  \"inputs\": {\n";
    os << "    \"dsn_sha256\": " << json_escape(inputs.dsn_sha256) << ",\n";
    os << "    \"pcb_in_sha256\": " << json_escape(inputs.pcb_in_sha256) << ",\n";
    os << "    \"kicad_pro_present\": " << (inputs.kicad_pro_present ? "true" : "false") << ",\n";
    os << "    \"kicad_pro_sha256\": " << json_escape(inputs.kicad_pro_sha256) << ",\n";
    os << "    \"kicad_dru_present\": " << (inputs.kicad_dru_present ? "true" : "false") << ",\n";
    os << "    \"kicad_dru_sha256\": " << json_escape(inputs.kicad_dru_sha256) << ",\n";
    os << "    \"plan_file_present\": " << (inputs.plan_file_present ? "true" : "false") << ",\n";
    os << "    \"plan_json_sha256\": " << json_escape(inputs.plan_json_sha256) << ",\n";
    os << "    \"plan_canonical_sha256\": " << json_escape(inputs.plan_canonical_sha256) << ",\n";
    os << "    \"companion_files\": {";
    {
        bool first = true;
        for (const auto& [role, digest] : inputs.companion_files) {
            if (!first) os << ", ";
            first = false;
            os << json_escape(role) << ": " << json_escape(digest);
        }
    }
    os << "}\n";
    os << "  },\n";
    os << "  \"options_sha256\": " << json_escape(options_sha256) << ",\n";
    os << "  \"options\": " << canonical_options_json << ",\n";
    os << "  \"summary\": {\n";
    os << "    \"stages_executed\": " << state.stages_executed << ",\n";
    os << "    \"stages_skipped\": " << state.stages_skipped << ",\n";
    os << "    \"stages_rolled_back\": " << state.stages_rolled_back << ",\n";
    os << "    \"total_expansions\": " << state.total_expansions << ",\n";
    os << "    \"total_searches\": " << state.total_searches << "\n";
    os << "  },\n";
    os << "  \"stages\": [";
    for (std::size_t i = 0; i < state.stages.size(); ++i) {
        if (i) os << ",";
        os << "\n    ";
        write_stage_report_json(os, state.stages[i]);
    }
    os << (state.stages.empty() ? "],\n" : "\n  ],\n");
    os << "  \"runner_state\": {\n";
    os << "    \"has_routed\": " << (state.has_routed ? "true" : "false") << ",\n";
    os << "    \"via_pass\": " << (state.via_pass ? "true" : "false") << ",\n";
    os << "    \"protected_nets\": ";
    write_string_array(os, std::vector<std::string>(state.protected_nets.begin(), state.protected_nets.end()));
    os << ",\n";
    os << "    \"selected_nets\": ";
    write_string_array(os, std::vector<std::string>(state.selected_nets.begin(), state.selected_nets.end()));
    os << ",\n";
    os << "    \"any_rolled_back\": " << (state.any_rolled_back ? "true" : "false") << ",\n";
    os << "    \"any_escalated\": " << (state.any_escalated ? "true" : "false") << ",\n";
    os << "    \"any_stopped_early\": " << (state.any_stopped_early ? "true" : "false") << ",\n";
    os << "    \"any_verify_failed\": " << (state.any_verify_failed ? "true" : "false") << ",\n";
    os << "    \"any_stage_failed_unrecovered\": " << (state.any_stage_failed_unrecovered ? "true" : "false") << ",\n";
    os << "    \"aborted_early\": " << (state.aborted_early ? "true" : "false") << ",\n";
    os << "    \"halted_fast\": " << (state.halted_fast ? "true" : "false") << ",\n";
    os << "    \"required_min_routed_ratio\": " << json_double(state.required_min_routed_ratio) << ",\n";
    os << "    \"active_options_state\": ";
    write_options_state_json(os, state.active_options_state);
    os << ",\n";
    os << "    \"result\": ";
    write_route_result_json(os, state.result);
    os << "\n  }\n";
    os << "}\n";
    return os.str();
}

bool write_native_plan_checkpoint(const NativePlanCheckpointConfig& cfg,
                                  const NativeCheckpointRunnerState& state,
                                  std::string& error) {
    error.clear();
    if (cfg.pcb_out_path.empty() || cfg.state_json_path.empty()) {
        error = "Checkpoint output paths are empty.";
        return false;
    }
    // Step 1: atomically write the updated native .kicad_pcb board file with durable sync.
    std::string io_err;
    if (detect_board_format(cfg.pcb_out_path) == BoardFormatKind::HyperRouteHr) {
        try {
            write_hr_file(cfg.pcb_out_path, read_kicad_pcb(state.native_pcb_text));
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    } else if (!write_file_atomic(cfg.pcb_out_path, state.native_pcb_text, &io_err, nullptr, /*durable_sync=*/true)) {
        error = "Cannot write checkpoint board '" + cfg.pcb_out_path.string() + "': " + io_err;
        return false;
    }
    const std::string pcb_sha = input_sha256(state.native_pcb_text);
    std::string pcb_rel = cfg.pcb_out_path.filename().string();
    std::error_code ec;
    const fs::path json_dir = cfg.state_json_path.parent_path();
    const fs::path pcb_dir = cfg.pcb_out_path.parent_path();
    if (json_dir != pcb_dir) {
        const fs::path rel = fs::relative(cfg.pcb_out_path, json_dir.empty() ? fs::path(".") : json_dir, ec);
        pcb_rel = (!ec && !rel.empty()) ? rel.generic_string() : cfg.pcb_out_path.string();
    }
    // Step 2: atomically write the versioned JSON checkpoint state file with durable sync.
    const std::string json_text = serialize_native_checkpoint_json(
        cfg.inputs, cfg.canonical_options_json, cfg.options_sha256, pcb_rel, pcb_sha, state);
    if (!write_file_atomic(cfg.state_json_path, json_text, &io_err, nullptr, /*durable_sync=*/true)) {
        error = "Cannot write checkpoint state '" + cfg.state_json_path.string() + "': " + io_err;
        return false;
    }
    return true;
}

bool update_native_checkpoint_pcb_sha256(const fs::path& state_json_path,
                                         const std::string& pcb_bytes,
                                         std::string& error) {
    error.clear();
    if (state_json_path.empty()) {
        error = "Checkpoint state path is empty.";
        return false;
    }
    std::string content;
    try {
        content = read_file(state_json_path.string());
    } catch (const std::exception& e) {
        error = "Cannot read checkpoint state '" + state_json_path.string() + "': " + e.what();
        return false;
    }
    static constexpr std::string_view kKey = "\n  \"checkpoint_pcb_sha256\": \"";
    const std::size_t pos = content.find(kKey);
    if (pos == std::string::npos) {
        error = "Checkpoint state '" + state_json_path.string() + "' is missing checkpoint_pcb_sha256.";
        return false;
    }
    const std::size_t hex_pos = pos + kKey.size();
    if (hex_pos + 64 >= content.size() || content[hex_pos + 64] != '"' ||
        !is_valid_sha256_hex(std::string_view(content).substr(hex_pos, 64))) {
        error = "Checkpoint state '" + state_json_path.string() + "' has an invalid checkpoint_pcb_sha256 field.";
        return false;
    }
    const std::string new_sha = input_sha256(pcb_bytes);
    content.replace(hex_pos, 64, new_sha);
    std::string io_err;
    if (!write_file_atomic(state_json_path, content, &io_err, nullptr, /*durable_sync=*/true)) {
        error = "Cannot write checkpoint state '" + state_json_path.string() + "': " + io_err;
        return false;
    }
    return true;
}

bool load_and_verify_native_checkpoint(const fs::path& checkpoint_json_path,
                                       const Board& board,
                                       const RoutingPlan& plan,
                                       const NativeCheckpointInputs& current_inputs,
                                       const std::string& current_options_json,
                                       NativeCheckpointRunnerState& out_state,
                                       std::string& out_error) {
    out_state = NativeCheckpointRunnerState{};
    out_error.clear();

    std::string raw_json;
    try {
        raw_json = read_file(checkpoint_json_path.string());
    } catch (const std::exception& e) {
        out_error = "Cannot read checkpoint file '" + checkpoint_json_path.string() + "': " + e.what();
        return false;
    }

    JsonValue root;
    std::string parse_err;
    if (!detail::StrictJsonParser(raw_json).parse(root, parse_err)) {
        out_error = "Checkpoint file '" + checkpoint_json_path.string() + "' has invalid JSON: " + parse_err;
        return false;
    }
    if (root.kind != JsonValue::Kind::Object) {
        out_error = "Checkpoint file '" + checkpoint_json_path.string() + "' must contain a JSON object.";
        return false;
    }

    static const std::set<std::string> kTopKeys = {
        "schema_version", "kind", "checkpoint_pcb_file", "checkpoint_pcb_sha256", "next_stage_index",
        "total_stages", "plan_name", "inputs", "options_sha256", "options", "summary", "stages", "runner_state",
    };
    if (!check_only_keys(root, kTopKeys, "$", out_error)) return false;

    const JsonValue* f = nullptr;
    int schema_version = 0;
    if (!(f = req_field(root, "schema_version", "$", out_error)) ||
        !read_int(*f, "$.schema_version", schema_version, out_error))
        return false;
    if (schema_version != kNativePlanCheckpointSchemaVersion) {
        out_error = "Unsupported checkpoint schema_version " + std::to_string(schema_version) +
                    " (expected " + std::to_string(kNativePlanCheckpointSchemaVersion) + ").";
        return false;
    }

    std::string kind;
    if (!(f = req_field(root, "kind", "$", out_error)) || !read_string(*f, "$.kind", kind, out_error)) return false;
    if (kind != kNativePlanCheckpointKind) {
        out_error = "Invalid checkpoint kind '" + kind + "' (expected '" + std::string(kNativePlanCheckpointKind) + "').";
        return false;
    }

    std::string checkpoint_pcb_file;
    std::string checkpoint_pcb_sha256;
    if (!(f = req_field(root, "checkpoint_pcb_file", "$", out_error)) ||
        !read_string(*f, "$.checkpoint_pcb_file", checkpoint_pcb_file, out_error))
        return false;
    if (checkpoint_pcb_file.empty()) {
        out_error = "Checkpoint field 'checkpoint_pcb_file' is empty.";
        return false;
    }
    if (!(f = req_field(root, "checkpoint_pcb_sha256", "$", out_error)) ||
        !read_string(*f, "$.checkpoint_pcb_sha256", checkpoint_pcb_sha256, out_error))
        return false;
    if (!is_valid_sha256_hex(checkpoint_pcb_sha256)) {
        out_error = "Checkpoint field 'checkpoint_pcb_sha256' is not a valid SHA-256 hex digest.";
        return false;
    }

    if (!(f = req_field(root, "next_stage_index", "$", out_error)) ||
        !read_int(*f, "$.next_stage_index", out_state.next_stage_index, out_error))
        return false;
    if (!(f = req_field(root, "total_stages", "$", out_error)) ||
        !read_int(*f, "$.total_stages", out_state.total_stages, out_error))
        return false;
    if (!(f = req_field(root, "plan_name", "$", out_error)) ||
        !read_string(*f, "$.plan_name", out_state.plan_name, out_error))
        return false;

    // 1. Verify ALL input file SHA-256 digests and companion presence flags.
    const JsonValue* inputs_obj = req_field(root, "inputs", "$", out_error);
    if (!inputs_obj || inputs_obj->kind != JsonValue::Kind::Object) {
        if (out_error.empty()) out_error = "Expected object at '$.inputs' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kInputKeys = {
        "dsn_sha256", "pcb_in_sha256", "kicad_pro_present", "kicad_pro_sha256", "kicad_dru_present",
        "kicad_dru_sha256", "plan_file_present", "plan_json_sha256", "plan_canonical_sha256", "companion_files",
    };
    if (!check_only_keys(*inputs_obj, kInputKeys, "$.inputs", out_error)) return false;

    NativeCheckpointInputs saved_inputs;
    if (!(f = req_field(*inputs_obj, "dsn_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.dsn_sha256", saved_inputs.dsn_sha256, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "pcb_in_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.pcb_in_sha256", saved_inputs.pcb_in_sha256, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "kicad_pro_present", "$.inputs", out_error)) ||
        !read_bool(*f, "$.inputs.kicad_pro_present", saved_inputs.kicad_pro_present, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "kicad_pro_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.kicad_pro_sha256", saved_inputs.kicad_pro_sha256, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "kicad_dru_present", "$.inputs", out_error)) ||
        !read_bool(*f, "$.inputs.kicad_dru_present", saved_inputs.kicad_dru_present, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "kicad_dru_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.kicad_dru_sha256", saved_inputs.kicad_dru_sha256, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "plan_file_present", "$.inputs", out_error)) ||
        !read_bool(*f, "$.inputs.plan_file_present", saved_inputs.plan_file_present, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "plan_json_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.plan_json_sha256", saved_inputs.plan_json_sha256, out_error))
        return false;
    if (!(f = req_field(*inputs_obj, "plan_canonical_sha256", "$.inputs", out_error)) ||
        !read_string(*f, "$.inputs.plan_canonical_sha256", saved_inputs.plan_canonical_sha256, out_error))
        return false;

    const JsonValue* comp_obj = req_field(*inputs_obj, "companion_files", "$.inputs", out_error);
    if (!comp_obj || comp_obj->kind != JsonValue::Kind::Object) {
        if (out_error.empty()) out_error = "Expected object at '$.inputs.companion_files' in checkpoint JSON.";
        return false;
    }
    for (const auto& [role, val] : comp_obj->obj_val) {
        std::string digest;
        if (!read_string(val, "$.inputs.companion_files." + role, digest, out_error)) return false;
        saved_inputs.companion_files.emplace(role, std::move(digest));
    }

    if (saved_inputs.dsn_sha256 != current_inputs.dsn_sha256) {
        out_error = "Input DSN file changed since the checkpoint (checkpoint SHA-256 " +
                    saved_inputs.dsn_sha256 + ", current " + current_inputs.dsn_sha256 + ").";
        return false;
    }
    if (saved_inputs.pcb_in_sha256 != current_inputs.pcb_in_sha256) {
        out_error = "Input .kicad_pcb file changed since the checkpoint (checkpoint SHA-256 " +
                    saved_inputs.pcb_in_sha256 + ", current " + current_inputs.pcb_in_sha256 + ").";
        return false;
    }
    if (saved_inputs.kicad_pro_present != current_inputs.kicad_pro_present ||
        saved_inputs.kicad_pro_sha256 != current_inputs.kicad_pro_sha256) {
        out_error = "Companion .kicad_pro file changed since the checkpoint (checkpoint present=" +
                    std::string(saved_inputs.kicad_pro_present ? "true" : "false") + ", current present=" +
                    std::string(current_inputs.kicad_pro_present ? "true" : "false") + ").";
        return false;
    }
    if (saved_inputs.kicad_dru_present != current_inputs.kicad_dru_present ||
        saved_inputs.kicad_dru_sha256 != current_inputs.kicad_dru_sha256) {
        out_error = "Companion .kicad_dru file changed since the checkpoint (checkpoint present=" +
                    std::string(saved_inputs.kicad_dru_present ? "true" : "false") + ", current present=" +
                    std::string(current_inputs.kicad_dru_present ? "true" : "false") + ").";
        return false;
    }
    if (saved_inputs.plan_file_present != current_inputs.plan_file_present ||
        saved_inputs.plan_json_sha256 != current_inputs.plan_json_sha256) {
        out_error = "Routing plan JSON changed since the checkpoint (checkpoint SHA-256 " +
                    saved_inputs.plan_json_sha256 + ", current " + current_inputs.plan_json_sha256 + ").";
        return false;
    }
    if (saved_inputs.plan_canonical_sha256 != current_inputs.plan_canonical_sha256) {
        out_error = "Canonical routing plan changed since the checkpoint (checkpoint SHA-256 " +
                    saved_inputs.plan_canonical_sha256 + ", current " + current_inputs.plan_canonical_sha256 + ").";
        return false;
    }
    for (const auto& [role, digest] : saved_inputs.companion_files) {
        const auto it = current_inputs.companion_files.find(role);
        if (it == current_inputs.companion_files.end()) {
            out_error = "Companion input '" + role + "' was present at the checkpoint and is missing now.";
            return false;
        }
        if (it->second != digest) {
            out_error = "Companion input '" + role + "' changed since the checkpoint.";
            return false;
        }
    }
    for (const auto& [role, _] : current_inputs.companion_files) {
        if (!saved_inputs.companion_files.count(role)) {
            out_error = "Companion input '" + role + "' was added since the checkpoint.";
            return false;
        }
    }

    // 2. Verify canonicalized options field-by-field and by SHA-256 digest.
    std::string saved_opt_sha;
    if (!(f = req_field(root, "options_sha256", "$", out_error)) ||
        !read_string(*f, "$.options_sha256", saved_opt_sha, out_error))
        return false;
    if (!is_valid_sha256_hex(saved_opt_sha)) {
        out_error = "Checkpoint field 'options_sha256' is not a valid SHA-256 hex digest.";
        return false;
    }
    const JsonValue* saved_opts = req_field(root, "options", "$", out_error);
    if (!saved_opts || saved_opts->kind != JsonValue::Kind::Object) {
        if (out_error.empty()) out_error = "Expected object at '$.options' in checkpoint JSON.";
        return false;
    }
    JsonValue cur_opts;
    if (!detail::StrictJsonParser(current_options_json).parse(cur_opts, parse_err) ||
        cur_opts.kind != JsonValue::Kind::Object) {
        out_error = "Internal error: cannot parse current options JSON: " + parse_err;
        return false;
    }
    for (const auto& [k, cur_val] : cur_opts.obj_val) {
        const auto it = saved_opts->obj_val.find(k);
        if (it == saved_opts->obj_val.end()) {
            out_error = "Checkpoint options object is missing key '" + k + "'.";
            return false;
        }
        if (!json_values_equal(it->second, cur_val)) {
            out_error = "Option '" + k + "' changed since the checkpoint (checkpoint=" +
                        format_json_value_compact(it->second) + ", current=" +
                        format_json_value_compact(cur_val) + ").";
            return false;
        }
    }
    for (const auto& [k, _] : saved_opts->obj_val) {
        if (!cur_opts.obj_val.count(k)) {
            out_error = "Checkpoint options object has unknown key '" + k + "'.";
            return false;
        }
    }
    const std::string cur_opt_sha = input_sha256(current_options_json);
    if (saved_opt_sha != cur_opt_sha) {
        out_error = "Option SHA-256 digest in checkpoint does not match the recorded options (checkpoint " +
                    saved_opt_sha + ", current " + cur_opt_sha + ").";
        return false;
    }

    // 3. Verify plan stage bounds and read per-stage reports.
    if (out_state.total_stages != static_cast<int>(plan.stages.size())) {
        out_error = "Checkpoint stage count (" + std::to_string(out_state.total_stages) +
                    ") does not match plan stage count (" + std::to_string(plan.stages.size()) + ").";
        return false;
    }
    if (out_state.next_stage_index < 0 || out_state.next_stage_index > out_state.total_stages) {
        out_error = "Checkpoint next_stage_index (" + std::to_string(out_state.next_stage_index) +
                    ") is out of range [0.." + std::to_string(out_state.total_stages) + "].";
        return false;
    }

    const JsonValue* sum_obj = req_field(root, "summary", "$", out_error);
    if (!sum_obj || sum_obj->kind != JsonValue::Kind::Object) {
        if (out_error.empty()) out_error = "Expected object at '$.summary' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kSumKeys = {
        "stages_executed", "stages_skipped", "stages_rolled_back", "total_expansions", "total_searches",
    };
    if (!check_only_keys(*sum_obj, kSumKeys, "$.summary", out_error)) return false;
    if (!(f = req_field(*sum_obj, "stages_executed", "$.summary", out_error)) ||
        !read_int(*f, "$.summary.stages_executed", out_state.stages_executed, out_error))
        return false;
    if (!(f = req_field(*sum_obj, "stages_skipped", "$.summary", out_error)) ||
        !read_int(*f, "$.summary.stages_skipped", out_state.stages_skipped, out_error))
        return false;
    if (!(f = req_field(*sum_obj, "stages_rolled_back", "$.summary", out_error)) ||
        !read_int(*f, "$.summary.stages_rolled_back", out_state.stages_rolled_back, out_error))
        return false;
    if (!(f = req_field(*sum_obj, "total_expansions", "$.summary", out_error)) ||
        !read_ll(*f, "$.summary.total_expansions", out_state.total_expansions, out_error))
        return false;
    if (!(f = req_field(*sum_obj, "total_searches", "$.summary", out_error)) ||
        !read_ll(*f, "$.summary.total_searches", out_state.total_searches, out_error))
        return false;

    const JsonValue* stages_arr = req_field(root, "stages", "$", out_error);
    if (!stages_arr || stages_arr->kind != JsonValue::Kind::Array) {
        if (out_error.empty()) out_error = "Expected array at '$.stages' in checkpoint JSON.";
        return false;
    }
    if (static_cast<int>(stages_arr->arr_val.size()) != out_state.next_stage_index) {
        out_error = "Checkpoint completed stage count (" + std::to_string(stages_arr->arr_val.size()) +
                    ") does not match next_stage_index (" + std::to_string(out_state.next_stage_index) + ").";
        return false;
    }
    out_state.stages.reserve(stages_arr->arr_val.size());
    for (std::size_t i = 0; i < stages_arr->arr_val.size(); ++i) {
        StageExecutionReport srep;
        if (!parse_stage_report_json(stages_arr->arr_val[i], "$.stages[" + std::to_string(i) + "]", srep, out_error)) {
            return false;
        }
        if (srep.index != static_cast<int>(i) || srep.id != plan.stages[i].id || srep.kind != plan.stages[i].kind) {
            out_error = "Checkpoint stage " + std::to_string(i) + " ('" + srep.id +
                        "') does not match plan stage '" + plan.stages[i].id + "'.";
            return false;
        }
        out_state.stages.push_back(std::move(srep));
    }

    // 4. Parse runner_state.
    const JsonValue* rs = req_field(root, "runner_state", "$", out_error);
    if (!rs || rs->kind != JsonValue::Kind::Object) {
        if (out_error.empty()) out_error = "Expected object at '$.runner_state' in checkpoint JSON.";
        return false;
    }
    static const std::set<std::string> kRsKeys = {
        "has_routed", "via_pass", "protected_nets", "selected_nets", "any_rolled_back", "any_escalated", "any_stopped_early",
        "any_verify_failed", "any_stage_failed_unrecovered", "aborted_early", "halted_fast",
        "required_min_routed_ratio", "active_options_state", "result",
    };
    if (!check_only_keys(*rs, kRsKeys, "$.runner_state", out_error)) return false;
    if (!(f = req_field(*rs, "has_routed", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.has_routed", out_state.has_routed, out_error))
        return false;
    if (!(f = req_field(*rs, "via_pass", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.via_pass", out_state.via_pass, out_error))
        return false;
    std::vector<std::string> prot_vec;
    if (!(f = req_field(*rs, "protected_nets", "$.runner_state", out_error)) ||
        !read_string_array(*f, "$.runner_state.protected_nets", prot_vec, out_error))
        return false;
    out_state.protected_nets.insert(prot_vec.begin(), prot_vec.end());
    if (const auto sit = rs->obj_val.find("selected_nets"); sit != rs->obj_val.end()) {
        std::vector<std::string> sel_vec;
        if (!read_string_array(sit->second, "$.runner_state.selected_nets", sel_vec, out_error)) return false;
        out_state.selected_nets.insert(sel_vec.begin(), sel_vec.end());
    }
    if (!(f = req_field(*rs, "any_rolled_back", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.any_rolled_back", out_state.any_rolled_back, out_error))
        return false;
    if (!(f = req_field(*rs, "any_escalated", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.any_escalated", out_state.any_escalated, out_error))
        return false;
    if (!(f = req_field(*rs, "any_stopped_early", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.any_stopped_early", out_state.any_stopped_early, out_error))
        return false;
    if (!(f = req_field(*rs, "any_verify_failed", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.any_verify_failed", out_state.any_verify_failed, out_error))
        return false;
    if (!(f = req_field(*rs, "any_stage_failed_unrecovered", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.any_stage_failed_unrecovered", out_state.any_stage_failed_unrecovered, out_error))
        return false;
    if (!(f = req_field(*rs, "aborted_early", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.aborted_early", out_state.aborted_early, out_error))
        return false;
    if (!(f = req_field(*rs, "halted_fast", "$.runner_state", out_error)) ||
        !read_bool(*f, "$.runner_state.halted_fast", out_state.halted_fast, out_error))
        return false;
    if (!(f = req_field(*rs, "required_min_routed_ratio", "$.runner_state", out_error)) ||
        !read_double(*f, "$.runner_state.required_min_routed_ratio", out_state.required_min_routed_ratio, out_error))
        return false;
    if (!(f = req_field(*rs, "active_options_state", "$.runner_state", out_error)) ||
        !parse_options_state_json(*f, "$.runner_state.active_options_state", out_state.active_options_state, out_error))
        return false;
    if (!(f = req_field(*rs, "result", "$.runner_state", out_error)) ||
        !parse_route_result_json(*f, board, "$.runner_state.result", out_state.result, out_error))
        return false;

    // 5. Read and verify the companion checkpoint .kicad_pcb file against its SHA-256 digest.
    fs::path pcb_path(checkpoint_pcb_file);
    if (pcb_path.is_relative()) {
        const fs::path base_dir = checkpoint_json_path.parent_path();
        if (!base_dir.empty()) pcb_path = base_dir / pcb_path;
    }
    try {
        out_state.native_pcb_text = read_file(pcb_path.string());
        if (out_state.native_pcb_text.starts_with(hr_magic))
            out_state.native_pcb_text = read_hr_bytes(out_state.native_pcb_text).raw_text;
    } catch (const std::exception& e) {
        out_error = "Cannot read checkpoint board '" + pcb_path.string() + "': " + e.what();
        return false;
    }
    const std::string actual_pcb_sha = input_sha256(out_state.native_pcb_text);
    if (actual_pcb_sha != checkpoint_pcb_sha256) {
        out_error = "Checkpoint board '" + pcb_path.string() + "' does not match its recorded SHA-256 (expected " +
                    checkpoint_pcb_sha256 + ", got " + actual_pcb_sha + ").";
        return false;
    }
    return true;
}

}  // namespace kr
