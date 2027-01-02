// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/analog_ic_schematic.hpp"

#include "kr/input_sha256.hpp"
#include "kr/portable_from_chars.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <system_error>

namespace kr::analog_ic {
namespace {

using kr::detail::JsonValue;
using kr::detail::StrictJsonParser;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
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

std::string format_double(double v) {
    if (!std::isfinite(v) || v == 0.0) return "0";
    std::ostringstream oss;
    oss << std::setprecision(12) << v;
    return oss.str();
}

bool is_valid_identifier(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) {
        const bool ok = std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' ||
                        c == '.' || c == '$' || c == '[' || c == ']';
        if (!ok) return false;
    }
    return true;
}

bool is_valid_param_name(std::string_view s) {
    if (s.empty()) return false;
    if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    }
    return true;
}

bool is_valid_supply_role(std::string_view role) {
    return role == "power" || role == "ground" || role == "bias" || role == "substrate";
}

bool is_bulk_terminal_name(std::string_view term) {
    const std::string up = to_upper_ascii(term);
    return up == "B" || up == "BULK" || up == "BODY" || up == "SUB" || up == "SUBSTRATE";
}

bool is_explicitly_floating_net_name(std::string_view net) {
    if (net.empty()) return true;
    const std::string up = to_upper_ascii(net);
    return up == "NC" || up == "NO_CONNECT" || up == "UNCONNECTED" || up == "FLOAT" ||
           up == "FLOATING" || up == "OPEN";
}

bool is_integer_multiple(double value, double step) {
    if (!std::isfinite(value) || !std::isfinite(step) || value <= 0.0 || step <= 0.0) return false;
    const double ratio = value / step;
    if (!std::isfinite(ratio) || ratio < 1.0 - 1e-6) return false;
    return std::abs(ratio - std::round(ratio)) <= 1e-6;
}

double to_nanometres(double value, LengthUnit unit, std::int64_t dbu_per_um) {
    switch (unit) {
        case LengthUnit::Nm: return value;
        case LengthUnit::Um: return value * 1000.0;
        case LengthUnit::Dbu:
            return (dbu_per_um > 0) ? (value * 1000.0 / static_cast<double>(dbu_per_um)) : 0.0;
    }
    return 0.0;
}

std::string format_spice_dimension(double value_in_unit, double value_nm, LengthUnit unit) {
    switch (unit) {
        case LengthUnit::Um: return format_double(value_in_unit) + "u";
        case LengthUnit::Nm: return format_double(value_in_unit) + "n";
        case LengthUnit::Dbu: return format_double(value_nm) + "n";
    }
    return format_double(value_nm) + "n";
}

bool has_remote_scheme(std::string_view p) {
    if (p.find("://") != std::string_view::npos) return true;
    const auto colon = p.find(':');
    if (colon != std::string_view::npos && colon >= 2) {
        const std::string scheme = to_lower_ascii(p.substr(0, colon));
        if (scheme == "http" || scheme == "https" || scheme == "ftp" || scheme == "ftps" ||
            scheme == "s3" || scheme == "gs" || scheme == "ssh" || scheme == "file") {
            return true;
        }
    }
    return false;
}

bool read_bounded_file(const std::filesystem::path& path, std::uint64_t max_bytes,
                       std::string& out_bytes, std::string& out_error) {
    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::exists(st)) {
        out_error = "file does not exist";
        return false;
    }
    if (!std::filesystem::is_regular_file(st)) {
        out_error = "path is not a regular file";
        return false;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        out_error = "unable to stat file size";
        return false;
    }
    if (sz > max_bytes) {
        out_error = "file exceeds maximum size limit";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        out_error = "unable to open file";
        return false;
    }
    out_bytes.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(out_bytes.data(), static_cast<std::streamsize>(sz));
        if (!ifs || static_cast<std::uint64_t>(ifs.gcount()) != sz) {
            out_error = "short read on file";
            return false;
        }
    }
    return true;
}

const JsonValue* find_field(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    const auto it = obj.obj_val.find(key);
    return (it == obj.obj_val.end()) ? nullptr : &it->second;
}

bool check_allowed_keys(const JsonValue& obj, const std::set<std::string>& allowed,
                        std::string_view context, std::string& err) {
    if (obj.kind != JsonValue::Kind::Object) {
        err = std::string(context) + " must be a JSON object";
        return false;
    }
    for (const auto& [k, _] : obj.obj_val) {
        if (!allowed.contains(k)) {
            err = "unknown field '" + k + "' in " + std::string(context);
            return false;
        }
    }
    return true;
}

bool get_required_string(const JsonValue& obj, const std::string& key, std::string& out,
                         std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::String || v->str_val.empty()) {
        err = "missing or invalid non-empty string field '" + key + "'";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_optional_string(const JsonValue& obj, const std::string& key, std::string& out,
                         std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::String) {
        err = "field '" + key + "' must be a string";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_string_map(const JsonValue& obj, const std::string& key,
                    std::map<std::string, std::string>& out, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::Object) {
        err = "field '" + key + "' must be a JSON object";
        return false;
    }
    out.clear();
    for (const auto& [k, val] : v->obj_val) {
        if (val.kind == JsonValue::Kind::String) {
            out[k] = val.str_val;
        } else if (val.kind == JsonValue::Kind::Number) {
            out[k] = val.is_int ? std::to_string(val.int_val) : format_double(val.num_val);
        } else {
            err = "parameter '" + k + "' in '" + key + "' must be a string or number";
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Hierarchical parameter expansion (${PARAM}) + safe arithmetic evaluator
// ---------------------------------------------------------------------------

bool expand_param_string(std::string_view input,
                         const std::map<std::string, std::string>& env,
                         std::set<std::string>& active,
                         std::string& out,
                         std::string& err,
                         int depth = 0) {
    if (depth > 64) {
        err = "parameter expansion nesting depth exceeded";
        return false;
    }
    out.clear();
    std::size_t pos = 0;
    while (pos < input.size()) {
        const auto start = input.find("${", pos);
        if (start == std::string_view::npos) {
            out.append(input.substr(pos));
            break;
        }
        out.append(input.substr(pos, start - pos));
        const auto end = input.find('}', start + 2);
        if (end == std::string_view::npos) {
            err = "unterminated '${' parameter reference";
            return false;
        }
        const std::string key(input.substr(start + 2, end - (start + 2)));
        if (!is_valid_param_name(key)) {
            err = "malformed parameter name '" + key + "'";
            return false;
        }
        const auto it = env.find(key);
        if (it == env.end()) {
            err = "undefined hierarchical parameter '" + key + "'";
            return false;
        }
        if (!active.insert(key).second) {
            err = "cyclic hierarchical parameter '" + key + "'";
            return false;
        }
        std::string expanded;
        if (!expand_param_string(it->second, env, active, expanded, err, depth + 1)) {
            return false;
        }
        active.erase(key);
        if (out.size() + expanded.size() > 65536) {
            err = "parameter expansion exceeded size limit";
            return false;
        }
        out += "(" + expanded + ")";
        pos = end + 1;
    }
    return true;
}

bool expand_param_text_plain(std::string_view input,
                             const std::map<std::string, std::string>& env,
                             std::set<std::string>& active,
                             std::string& out,
                             std::string& err,
                             int depth = 0) {
    if (depth > 64) {
        err = "parameter expansion nesting depth exceeded";
        return false;
    }
    out.clear();
    std::size_t pos = 0;
    while (pos < input.size()) {
        const auto start = input.find("${", pos);
        if (start == std::string_view::npos) {
            out.append(input.substr(pos));
            break;
        }
        out.append(input.substr(pos, start - pos));
        const auto end = input.find('}', start + 2);
        if (end == std::string_view::npos) {
            err = "unterminated '${' parameter reference";
            return false;
        }
        const std::string key(input.substr(start + 2, end - (start + 2)));
        if (!is_valid_param_name(key)) {
            err = "malformed parameter name '" + key + "'";
            return false;
        }
        const auto it = env.find(key);
        if (it == env.end()) {
            err = "undefined hierarchical parameter '" + key + "'";
            return false;
        }
        if (!active.insert(key).second) {
            err = "cyclic hierarchical parameter '" + key + "'";
            return false;
        }
        std::string expanded;
        if (!expand_param_text_plain(it->second, env, active, expanded, err, depth + 1)) {
            return false;
        }
        active.erase(key);
        if (out.size() + expanded.size() > 65536) {
            err = "parameter expansion exceeded size limit";
            return false;
        }
        out += expanded;
        pos = end + 1;
    }
    return true;
}

class ExprEvaluator {
public:
    explicit ExprEvaluator(std::string_view text) : s_(text) {}

    bool evaluate(double& out, std::string& err) {
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "empty numeric expression";
            return false;
        }
        if (!parse_add_sub(out, 0, err)) return false;
        skip_ws();
        if (pos_ != s_.size()) {
            err = "unexpected trailing token in expression near '" +
                  std::string(s_.substr(pos_, std::min<std::size_t>(16, s_.size() - pos_))) + "'";
            return false;
        }
        if (!std::isfinite(out)) {
            err = "non-finite expression result";
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxDepth = 64;
    std::string_view s_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool parse_add_sub(double& out, int depth, std::string& err) {
        if (!parse_mul_div(out, depth, err)) return false;
        for (;;) {
            skip_ws();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '+' && op != '-') break;
            ++pos_;
            double rhs = 0.0;
            if (!parse_mul_div(rhs, depth, err)) return false;
            out = (op == '+') ? (out + rhs) : (out - rhs);
        }
        return true;
    }

    bool parse_mul_div(double& out, int depth, std::string& err) {
        if (!parse_unary(out, depth, err)) return false;
        for (;;) {
            skip_ws();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '*' && op != '/') break;
            ++pos_;
            double rhs = 0.0;
            if (!parse_unary(rhs, depth, err)) return false;
            if (op == '*') {
                out *= rhs;
            } else {
                if (rhs == 0.0) {
                    err = "division by zero in parameter expression";
                    return false;
                }
                out /= rhs;
            }
        }
        return true;
    }

    bool parse_unary(double& out, int depth, std::string& err) {
        if (depth > kMaxDepth) {
            err = "expression nesting depth exceeded";
            return false;
        }
        skip_ws();
        if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
            const char op = s_[pos_++];
            if (!parse_unary(out, depth + 1, err)) return false;
            if (op == '-') out = -out;
            return true;
        }
        return parse_primary(out, depth + 1, err);
    }

    bool parse_primary(double& out, int depth, std::string& err) {
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "unexpected end of numeric expression";
            return false;
        }
        if (s_[pos_] == '(') {
            ++pos_;
            if (!parse_add_sub(out, depth + 1, err)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ')') {
                err = "missing closing ')' in expression";
                return false;
            }
            ++pos_;
            return true;
        }
        const std::size_t start = pos_;
        bool has_digit = false;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            has_digit = true;
            ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                has_digit = true;
                ++pos_;
            }
        }
        if (!has_digit) {
            err = "expected number in expression near '" +
                  std::string(s_.substr(start, std::min<std::size_t>(16, s_.size() - start))) + "'";
            return false;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            const std::size_t exp_pos = pos_++;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            const std::size_t digit_start = pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
            if (pos_ == digit_start) {
                pos_ = exp_pos;
            }
        }
        const std::string_view token = s_.substr(start, pos_ - start);
        double val = 0.0;
        const auto res = kr::from_chars_double(token.data(), token.data() + token.size(), val);
        if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || !std::isfinite(val)) {
            err = "invalid numeric literal '" + std::string(token) + "'";
            return false;
        }
        out = val;
        return true;
    }
};

bool evaluate_numeric_expression(std::string_view expr,
                                 const std::map<std::string, std::string>& env,
                                 double& out,
                                 std::string& err) {
    std::set<std::string> active;
    std::string expanded;
    if (!expand_param_string(expr, env, active, expanded, err)) return false;
    ExprEvaluator eval(expanded);
    return eval.evaluate(out, err);
}

// ---------------------------------------------------------------------------
// Offline PDK model card parser (extracts .model and .subckt names + .lib)
// ---------------------------------------------------------------------------

struct CornerModelIndex {
    bool found_corner = false;
    bool asset_verified = false;
    std::string corner_name;
    std::string section;
    std::string asset_relative_path;
    std::string asset_redacted_handle;
    bool asset_restricted = false;
    double temp_c = 27.0;
    double vdd_v = 0.0;
    std::set<std::string> model_names_lower;
    std::set<std::string> subckt_names_lower;
    std::set<std::string> lib_sections_lower;
};

CornerModelIndex load_corner_model_index(const kr::pdk::RegisteredPdk& pdk,
                                         std::string_view corner_name) {
    CornerModelIndex idx;
    const auto& m = pdk.validation.manifest;
    const kr::pdk::ModelCornerSpec* corner = nullptr;
    for (const auto& mc : m.model_corners) {
        if (mc.name == corner_name) {
            corner = &mc;
            break;
        }
    }
    if (!corner) return idx;
    idx.found_corner = true;
    idx.corner_name = corner->name;
    idx.section = corner->section;
    idx.temp_c = corner->temp_c;
    idx.vdd_v = corner->vdd_v;

    const kr::pdk::AssetCheckResult* asset_res = nullptr;
    for (const auto& ar : pdk.validation.asset_results) {
        if (ar.asset_id == corner->asset_id) {
            asset_res = &ar;
            break;
        }
    }
    if (!asset_res || asset_res->status != kr::pdk::AssetCheckStatus::Verified) {
        return idx;
    }
    idx.asset_verified = true;
    idx.asset_relative_path = asset_res->relative_path;
    idx.asset_redacted_handle = asset_res->redacted_handle;
    idx.asset_restricted = asset_res->restricted || m.is_restricted();

    const std::filesystem::path model_path =
        pdk.manifest_path.parent_path() / asset_res->relative_path;
    std::string content;
    std::string read_err;
    if (!read_bounded_file(model_path, kr::pdk::kMaxAssetBytes, content, read_err)) {
        idx.asset_verified = false;
        return idx;
    }

    std::istringstream iss(content);
    std::string line;
    while (std::getline(iss, line)) {
        std::size_t first = 0;
        while (first < line.size() &&
               (line[first] == ' ' || line[first] == '\t' || line[first] == '\r')) {
            ++first;
        }
        if (first >= line.size() || line[first] == '*') continue;
        std::istringstream lss(line.substr(first));
        std::string kw;
        std::string name;
        if (!(lss >> kw)) continue;
        const std::string kw_l = to_lower_ascii(kw);
        if (kw_l == ".model") {
            if (lss >> name) idx.model_names_lower.insert(to_lower_ascii(name));
        } else if (kw_l == ".subckt") {
            if (lss >> name) idx.subckt_names_lower.insert(to_lower_ascii(name));
        } else if (kw_l == ".lib") {
            if (lss >> name) idx.lib_sections_lower.insert(to_lower_ascii(name));
        }
    }
    return idx;
}

// ---------------------------------------------------------------------------
// SPICE card naming and formatting helpers
// ---------------------------------------------------------------------------

char spice_prefix_for_category(DeviceCategory cat) {
    switch (cat) {
        case DeviceCategory::MosfetN:
        case DeviceCategory::MosfetP: return 'M';
        case DeviceCategory::Resistor: return 'R';
        case DeviceCategory::Capacitor: return 'C';
        case DeviceCategory::Inductor: return 'L';
        case DeviceCategory::Diode: return 'D';
        case DeviceCategory::BjtNpn:
        case DeviceCategory::BjtPnp: return 'Q';
        case DeviceCategory::Subcircuit: return 'X';
    }
    return 'X';
}

std::string format_spice_instance_name(char prefix, std::string_view instance_id) {
    if (!instance_id.empty() &&
        std::toupper(static_cast<unsigned char>(instance_id[0])) ==
            static_cast<unsigned char>(prefix)) {
        return std::string(instance_id);
    }
    return std::string(1, prefix) + std::string(instance_id);
}

std::string format_device_card(const std::string& instance_id,
                               const std::string& stable_uid,
                               DeviceCategory category,
                               const std::vector<TerminalConnection>& terminals,
                               const std::string& model_name,
                               const ResolvedDeviceParameters& params,
                               bool include_uid_comment) {
    const char prefix = spice_prefix_for_category(category);
    std::ostringstream oss;
    if (include_uid_comment) {
        oss << "* uid=" << stable_uid << "\n";
    }
    oss << format_spice_instance_name(prefix, instance_id);
    for (const auto& tc : terminals) {
        oss << " " << tc.net;
    }

    const auto unit = parse_length_unit(params.unit).value_or(LengthUnit::Um);

    if (category == DeviceCategory::MosfetN || category == DeviceCategory::MosfetP) {
        oss << " " << model_name;
        if (params.has_w) {
            oss << " W=" << format_spice_dimension(params.w_in_unit, params.w_nm, unit);
        }
        if (params.has_l) {
            oss << " L=" << format_spice_dimension(params.l_in_unit, params.l_nm, unit);
        }
        oss << " nf=" << params.nf << " m=" << params.m;
        for (const auto& [k, v] : params.extra_params) {
            oss << " " << k << "=" << v;
        }
    } else if (category == DeviceCategory::Resistor) {
        const auto rit = params.extra_params.find("r");
        if (rit != params.extra_params.end()) {
            oss << " " << rit->second;
        } else {
            oss << " " << model_name;
        }
        if (params.has_w) {
            oss << " W=" << format_spice_dimension(params.w_in_unit, params.w_nm, unit);
        }
        if (params.has_l) {
            oss << " L=" << format_spice_dimension(params.l_in_unit, params.l_nm, unit);
        }
        if (params.m != 1) oss << " m=" << params.m;
        for (const auto& [k, v] : params.extra_params) {
            if (k == "r") continue;
            oss << " " << k << "=" << v;
        }
    } else if (category == DeviceCategory::Capacitor) {
        const auto cit = params.extra_params.find("c");
        if (cit != params.extra_params.end()) {
            oss << " " << cit->second;
        } else {
            oss << " " << model_name;
        }
        if (params.has_w) {
            oss << " W=" << format_spice_dimension(params.w_in_unit, params.w_nm, unit);
        }
        if (params.has_l) {
            oss << " L=" << format_spice_dimension(params.l_in_unit, params.l_nm, unit);
        }
        if (params.m != 1) oss << " m=" << params.m;
        for (const auto& [k, v] : params.extra_params) {
            if (k == "c") continue;
            oss << " " << k << "=" << v;
        }
    } else {
        oss << " " << model_name;
        if (params.has_w) {
            oss << " W=" << format_spice_dimension(params.w_in_unit, params.w_nm, unit);
        }
        if (params.has_l) {
            oss << " L=" << format_spice_dimension(params.l_in_unit, params.l_nm, unit);
        }
        if (params.nf != 1) oss << " nf=" << params.nf;
        if (params.m != 1) oss << " m=" << params.m;
        for (const auto& [k, v] : params.extra_params) {
            oss << " " << k << "=" << v;
        }
    }
    return oss.str();
}

// ---------------------------------------------------------------------------
// Unified schematic analysis (validation + flattening + specialization)
// ---------------------------------------------------------------------------

struct SpecializedDevice {
    std::string instance_id;
    std::string stable_uid;
    std::string device_name;
    std::string model_name;
    DeviceCategory category = DeviceCategory::Subcircuit;
    std::vector<TerminalConnection> terminals;
    ResolvedDeviceParameters params;
};

struct SpecializedSubcellCall {
    std::string instance_id;
    std::string stable_uid;
    std::string specialized_cell_name;
    std::vector<TerminalConnection> port_connections;
};

struct SpecializedCell {
    std::string original_cell_name;
    std::string emitted_name;
    std::vector<std::string> ports;
    std::map<std::string, std::string> resolved_params;
    std::vector<SpecializedDevice> devices;
    std::vector<SpecializedSubcellCall> subcells;
};

struct AnalysisState {
    SchematicCheckResult check;
    ConnectivityGraph connectivity;
    CornerModelIndex corner;
    std::map<std::string, PdkDeviceDescriptor> catalog;
    std::vector<SpecializedCell> topo_cells;  // Bottom-up order (dependencies before parents)
    std::string top_emitted_cell_name;
    bool pdk_restricted = false;
    std::string pdk_foundry;
    std::string pdk_process;
    std::string pdk_revision;
    std::string pdk_metal_stack;
};

void add_finding(SchematicCheckResult& res, FindingCode code, FindingSeverity sev,
                 std::string cell, std::string instance_path, std::string subject,
                 std::string message) {
    res.findings.push_back(SchematicFinding{
        code, sev, std::move(cell), std::move(instance_path), std::move(subject),
        std::move(message)});
}

std::string make_param_signature(const std::string& cell_name,
                                 const std::map<std::string, std::string>& env) {
    std::ostringstream oss;
    oss << cell_name << "|";
    for (const auto& [k, v] : env) {
        oss << k << "=" << v << ";";
    }
    return oss.str();
}

AnalysisState analyze_schematic(const AnalogIcSchematic& schematic,
                                const kr::pdk::PdkRegistry& registry,
                                const CheckOptions& options) {
    AnalysisState state;
    const std::string rev = compute_revision_sha256(schematic);
    state.check.revision_sha256 = rev;
    state.check.pdk_id = schematic.pdk_id;
    state.check.model_corner = schematic.model_corner;
    state.check.cell_count = schematic.cells.size();
    state.connectivity.revision_sha256 = rev;
    state.connectivity.top_cell = schematic.top_cell;
    state.connectivity.supplies = schematic.supplies;

    auto& findings = state.check;

    // 1. Validate top-level schematic schema & length unit
    if (schematic.schema != kSchematicSchema) {
        add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "schema",
                    "unsupported schematic schema '" + schematic.schema + "' (expected '" +
                        std::string(kSchematicSchema) + "')");
    }
    if (schematic.pdk_id.empty()) {
        add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "pdk_id",
                    "schematic must declare a non-empty pdk_id");
    }
    if (schematic.top_cell.empty()) {
        add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, "", "",
                    "top_cell", "schematic must declare a non-empty top_cell");
    }
    const auto top_unit = parse_length_unit(schematic.length_unit);
    if (!top_unit) {
        add_finding(findings, FindingCode::InvalidUnit, FindingSeverity::Error, "", "",
                    "length_unit",
                    "unsupported IC length unit '" + schematic.length_unit +
                        "' (expected 'nm', 'um', or 'dbu')");
    }

    // Validate supply rails
    std::set<std::string> supply_names;
    std::set<std::string> global_supply_names;
    for (const auto& sup : schematic.supplies) {
        if (!is_valid_identifier(sup.name)) {
            add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, "", "",
                        sup.name, "invalid supply rail name");
            continue;
        }
        if (!supply_names.insert(sup.name).second) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, "", "",
                        sup.name, "duplicate supply rail '" + sup.name + "'");
        }
        if (!is_valid_supply_role(sup.role)) {
            add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, "", "",
                        sup.name, "invalid supply rail role '" + sup.role + "'");
        }
        if (!std::isfinite(sup.nominal_v)) {
            add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, "", "",
                        sup.name, "non-finite nominal voltage on supply rail '" + sup.name + "'");
        }
        if (sup.global) global_supply_names.insert(sup.name);
    }

    // 2. Bind to registered PDK offline
    const auto reg_opt = registry.find(schematic.pdk_id);
    if (!reg_opt.has_value()) {
        add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                    schematic.pdk_id,
                    "PDK '" + schematic.pdk_id + "' is not registered in PdkRegistry");
    }

    std::int64_t pdk_dbu_per_um = 1000;
    double pdk_grid_nm = 0.0;

    if (reg_opt.has_value()) {
        const auto& reg = *reg_opt;
        state.pdk_restricted = reg.validation.manifest.is_restricted();
        state.check.redacted = state.pdk_restricted || reg.validation.redacted;
        state.check.pdk_fingerprint_sha256 = reg.validation.kit_fingerprint_sha256;
        if (state.pdk_restricted) {
            state.check.pdk_id = "[REDACTED]";
        } else {
            state.pdk_foundry = reg.validation.manifest.identity.foundry;
            state.pdk_process = reg.validation.manifest.identity.process;
            state.pdk_revision = reg.validation.manifest.identity.revision;
            state.pdk_metal_stack = reg.validation.manifest.identity.metal_stack;
        }

        if (!reg.validation.valid) {
            add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                        state.check.pdk_id, "registered PDK failed offline validation");
        }
        if (!reg.validation.stage_available(kr::pdk::DesignStage::Schematic)) {
            add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                        state.check.pdk_id, "PDK 'schematic' stage is unavailable");
        }
        if (options.require_simulation_stage &&
            !reg.validation.stage_available(kr::pdk::DesignStage::Simulation)) {
            add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                        state.check.pdk_id, "PDK 'simulation' stage is unavailable");
        }
        if (options.require_lvs_stage &&
            !reg.validation.stage_available(kr::pdk::DesignStage::Lvs)) {
            add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                        state.check.pdk_id, "PDK 'lvs' stage is unavailable");
        }

        pdk_dbu_per_um = reg.validation.manifest.grid.dbu_per_um;
        pdk_grid_nm = reg.validation.manifest.grid.manufacturing_grid_nm;
        if (pdk_dbu_per_um <= 0 || pdk_grid_nm <= 0.0) {
            add_finding(findings, FindingCode::PdkUnavailable, FindingSeverity::Error, "", "",
                        state.check.pdk_id, "PDK has invalid manufacturing grid or DBU resolution");
        }

        state.catalog = load_pdk_device_catalog(reg, &findings.findings);
        state.corner = load_corner_model_index(reg, schematic.model_corner);
        if (!state.corner.found_corner) {
            add_finding(findings, FindingCode::MissingModel, FindingSeverity::Error, "", "",
                        schematic.model_corner,
                        "model corner '" + schematic.model_corner +
                            "' is not declared in bound PDK");
        } else if (!state.corner.asset_verified) {
            add_finding(findings, FindingCode::MissingModel, FindingSeverity::Error, "", "",
                        schematic.model_corner,
                        "model card asset for corner '" + schematic.model_corner +
                            "' is missing or unverified");
        } else if (!state.corner.section.empty() && !state.corner.lib_sections_lower.empty() &&
                   !state.corner.lib_sections_lower.contains(
                       to_lower_ascii(state.corner.section))) {
            add_finding(findings, FindingCode::MissingModel, FindingSeverity::Error, "", "",
                        schematic.model_corner,
                        "model corner section '" + state.corner.section +
                            "' not found in corner model card");
        }
    }

    // 3. Index cells and validate cell-local structural uniqueness
    std::map<std::string, const SchematicCell*> cell_map;
    for (const auto& cell : schematic.cells) {
        if (!is_valid_identifier(cell.name)) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                        "", cell.name, "invalid cell name");
            continue;
        }
        if (!cell_map.emplace(cell.name, &cell).second) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                        "", cell.name, "duplicate cell definition '" + cell.name + "'");
            continue;
        }
        std::set<std::string> seen_ports;
        for (const auto& p : cell.ports) {
            if (!is_valid_identifier(p)) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, "", p, "invalid port name '" + p + "'");
            } else if (!seen_ports.insert(p).second) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, "", p, "duplicate port '" + p + "' in cell '" + cell.name + "'");
            }
        }
        std::set<std::string> seen_inst;
        for (const auto& d : cell.devices) {
            if (!is_valid_identifier(d.instance_id)) {
                add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, cell.name,
                            "", d.instance_id, "invalid device instance_id");
            } else if (!seen_inst.insert(d.instance_id).second) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, "/" + d.instance_id, d.instance_id,
                            "duplicate instance_id '" + d.instance_id + "' in cell '" + cell.name +
                                "'");
            }
        }
        for (const auto& sc : cell.subcells) {
            if (!is_valid_identifier(sc.instance_id)) {
                add_finding(findings, FindingCode::SchemaInvalid, FindingSeverity::Error, cell.name,
                            "", sc.instance_id, "invalid subcell instance_id");
            } else if (!seen_inst.insert(sc.instance_id).second) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, "/" + sc.instance_id, sc.instance_id,
                            "duplicate instance_id '" + sc.instance_id + "' in cell '" + cell.name +
                                "'");
            }
        }
    }

    const auto top_it = cell_map.find(schematic.top_cell);
    if (top_it == cell_map.end()) {
        if (!schematic.top_cell.empty()) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                        schematic.top_cell, "", schematic.top_cell,
                        "top_cell '" + schematic.top_cell + "' not found in schematic cells");
        }
        findings.valid = findings.findings.empty();
        return state;
    }
    state.connectivity.top_ports = top_it->second->ports;

    // 4. Recursive hierarchical elaboration, parameter resolution, ERC, and specialization
    std::map<std::string, std::string> sig_to_emitted_name;
    std::map<std::string, int> cell_spec_counts;
    std::set<std::string> emitted_sigs;
    std::set<std::string> active_cells;

    struct BulkRecord {
        std::string hierarchical_path;
        std::string cell_name;
        std::string terminal;
        std::string resolved_net;
    };
    std::vector<BulkRecord> bulk_records;
    std::set<std::string> non_bulk_connected_nets;
    std::set<std::string> top_port_set(top_it->second->ports.begin(), top_it->second->ports.end());

    auto resolve_net = [&](const std::string& local_net,
                           const std::string& hier_prefix,
                           const std::map<std::string, std::string>& port_bindings) -> std::string {
        if (local_net.empty()) return "";
        const auto pit = port_bindings.find(local_net);
        if (pit != port_bindings.end()) return pit->second;
        if (global_supply_names.contains(local_net)) return local_net;
        if (hier_prefix.empty()) return local_net;
        return hier_prefix + "/" + local_net;
    };

    auto elaborate = [&](auto& self,
                         const SchematicCell& cell,
                         const std::string& hier_prefix,
                         const std::string& uid_prefix,
                         const std::map<std::string, std::string>& port_bindings,
                         const std::map<std::string, std::string>& parent_env,
                         const std::map<std::string, std::string>& overrides,
                         int depth) -> std::string {
        if (depth > 64) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                        hier_prefix, cell.name, "hierarchy nesting depth exceeded");
            return cell.name;
        }
        if (!active_cells.insert(cell.name).second) {
            add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error, cell.name,
                        hier_prefix, cell.name,
                        "cyclic hierarchy detected involving cell '" + cell.name + "'");
            return cell.name;
        }

        // Build effective hierarchical parameter environment:
        // global_params -> cell.default_params -> parent_env -> instance overrides
        std::map<std::string, std::string> env = schematic.global_params;
        for (const auto& [k, v] : cell.default_params) env[k] = v;
        for (const auto& [k, v] : parent_env) {
            if (!cell.default_params.contains(k)) env[k] = v;
        }
        // Resolve override expressions against the parent environment before applying to child.
        for (const auto& [k, raw_v] : overrides) {
            std::set<std::string> act;
            std::string exp_v;
            std::string perr;
            if (!expand_param_text_plain(raw_v, parent_env, act, exp_v, perr)) {
                add_finding(findings, FindingCode::InvalidParameter, FindingSeverity::Error,
                            cell.name, hier_prefix, k,
                            "failed to expand override parameter '" + k + "': " + perr);
                env[k] = raw_v;
            } else {
                env[k] = exp_v;
            }
        }

        // Choose deterministic emitted subckt name for this (cell, effective_env) specialization
        std::map<std::string, std::string> cell_param_snapshot;
        for (const auto& [k, _] : cell.default_params) cell_param_snapshot[k] = env[k];
        for (const auto& [k, _] : overrides) cell_param_snapshot[k] = env[k];
        const std::string sig = make_param_signature(cell.name, env);
        std::string emitted_name;
        const auto sit = sig_to_emitted_name.find(sig);
        if (sit != sig_to_emitted_name.end()) {
            emitted_name = sit->second;
        } else {
            const int idx = cell_spec_counts[cell.name]++;
            if (idx == 0) {
                emitted_name = cell.name;
            } else {
                emitted_name = cell.name + "__p" + kr::input_sha256(sig).substr(0, 8);
            }
            sig_to_emitted_name[sig] = emitted_name;
        }

        SpecializedCell spec_cell;
        spec_cell.original_cell_name = cell.name;
        spec_cell.emitted_name = emitted_name;
        spec_cell.ports = cell.ports;
        spec_cell.resolved_params = cell_param_snapshot;

        // Elaborate subcells first (bottom-up topological order)
        for (const auto& sc : cell.subcells) {
            const std::string sc_hier = hier_prefix + "/" + sc.instance_id;
            const std::string sc_uid =
                sc.stable_uid.empty() ? derive_stable_instance_uid(cell.name, sc.instance_id)
                                      : sc.stable_uid;
            const std::string sc_uid_path = uid_prefix.empty() ? sc_uid : (uid_prefix + "/" + sc_uid);

            const auto child_it = cell_map.find(sc.cell_name);
            if (child_it == cell_map.end()) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, sc_hier, sc.cell_name,
                            "subcell '" + sc.cell_name + "' is not defined");
                continue;
            }
            const SchematicCell& child = *child_it->second;

            // Validate subcell port connections match child cell ports in exact order
            if (sc.port_connections.size() != child.ports.size()) {
                add_finding(findings, FindingCode::HierarchyError, FindingSeverity::Error,
                            cell.name, sc_hier, sc.cell_name,
                            "subcell '" + sc.instance_id + "' connects " +
                                std::to_string(sc.port_connections.size()) + " port(s), expected " +
                                std::to_string(child.ports.size()) + " for cell '" + child.name +
                                "'");
            }
            std::map<std::string, std::string> child_port_bindings;
            const std::size_t n_check = std::min(sc.port_connections.size(), child.ports.size());
            for (std::size_t i = 0; i < n_check; ++i) {
                const auto& pc = sc.port_connections[i];
                if (pc.terminal != child.ports[i]) {
                    add_finding(findings, FindingCode::WrongTerminalOrder, FindingSeverity::Error,
                                cell.name, sc_hier, pc.terminal,
                                "subcell '" + sc.instance_id + "' port #" + std::to_string(i) +
                                    " is '" + pc.terminal + "', expected '" + child.ports[i] + "'");
                }
                if (pc.net.empty()) {
                    add_finding(findings, FindingCode::UnconnectedTerminal, FindingSeverity::Error,
                                cell.name, sc_hier, pc.terminal,
                                "subcell '" + sc.instance_id + "' port '" + pc.terminal +
                                    "' is unconnected");
                } else {
                    child_port_bindings[child.ports[i]] =
                        resolve_net(pc.net, hier_prefix, port_bindings);
                }
            }

            const std::string child_emitted =
                self(self, child, sc_hier, sc_uid_path, child_port_bindings, env,
                     sc.param_overrides, depth + 1);

            spec_cell.subcells.push_back(SpecializedSubcellCall{
                sc.instance_id, sc_uid, child_emitted, sc.port_connections});
        }

        // Elaborate PDK device instances
        for (const auto& dev : cell.devices) {
            const std::string dev_hier = hier_prefix + "/" + dev.instance_id;
            const std::string dev_uid =
                dev.stable_uid.empty() ? derive_stable_instance_uid(cell.name, dev.instance_id)
                                       : dev.stable_uid;
            const std::string dev_uid_path =
                uid_prefix.empty() ? dev_uid : (uid_prefix + "/" + dev_uid);

            // Check PDK device existence
            const auto cat_it = state.catalog.find(dev.device_name);
            if (cat_it == state.catalog.end()) {
                add_finding(findings, FindingCode::UnknownDevice, FindingSeverity::Error, cell.name,
                            dev_hier, dev.device_name,
                            "device '" + dev.device_name + "' is not registered in bound PDK");
                continue;
            }
            const PdkDeviceDescriptor& desc = cat_it->second;
            const std::string model_name =
                dev.model_override.empty() ? dev.device_name : dev.model_override;
            const std::string model_lower = to_lower_ascii(model_name);

            // Check model presence in selected corner
            const bool model_present = state.corner.model_names_lower.contains(model_lower) ||
                                       state.corner.subckt_names_lower.contains(model_lower);
            const bool passive_has_value =
                (desc.category == DeviceCategory::Resistor &&
                 dev.params.extra_params.contains("r")) ||
                (desc.category == DeviceCategory::Capacitor &&
                 dev.params.extra_params.contains("c")) ||
                (desc.category == DeviceCategory::Inductor &&
                 dev.params.extra_params.contains("l"));
            const bool needs_model = desc.requires_model || !dev.model_override.empty() ||
                                     options.require_models_for_passives || !passive_has_value;
            if (state.corner.found_corner && state.corner.asset_verified && needs_model &&
                !model_present) {
                add_finding(findings, FindingCode::MissingModel, FindingSeverity::Error, cell.name,
                            dev_hier, model_name,
                            "model '" + model_name + "' for device '" + dev.device_name +
                                "' is missing from PDK corner '" + schematic.model_corner + "'");
            }

            // Check terminal count, canonical terminal order, duplicates, unconnected pins, and bulk
            std::set<std::string> canonical_set(desc.terminals.begin(), desc.terminals.end());
            std::set<std::string> seen_terms;
            bool bulk_present = false;
            std::string bulk_term_name =
                desc.bulk_terminal_index.has_value() ? desc.terminals[*desc.bulk_terminal_index]
                                                     : std::string{};
            std::string bulk_local_net;

            bool order_mismatch = (dev.terminals.size() != desc.terminals.size());
            for (std::size_t i = 0; i < dev.terminals.size(); ++i) {
                const auto& tc = dev.terminals[i];
                if (!seen_terms.insert(tc.terminal).second) {
                    order_mismatch = true;
                    add_finding(findings, FindingCode::WrongTerminalOrder, FindingSeverity::Error,
                                cell.name, dev_hier, tc.terminal,
                                "duplicate terminal '" + tc.terminal + "' on instance '" +
                                    dev.instance_id + "'");
                }
                if (!canonical_set.contains(tc.terminal)) {
                    order_mismatch = true;
                    add_finding(findings, FindingCode::WrongTerminalOrder, FindingSeverity::Error,
                                cell.name, dev_hier, tc.terminal,
                                "unknown terminal '" + tc.terminal + "' for PDK device '" +
                                    dev.device_name + "'");
                }
                if (i < desc.terminals.size() && tc.terminal != desc.terminals[i]) {
                    order_mismatch = true;
                }
                if (desc.bulk_terminal_index.has_value() && tc.terminal == bulk_term_name) {
                    bulk_present = true;
                    bulk_local_net = tc.net;
                } else if (tc.net.empty()) {
                    add_finding(findings, FindingCode::UnconnectedTerminal, FindingSeverity::Error,
                                cell.name, dev_hier, tc.terminal,
                                "terminal '" + tc.terminal + "' of '" + dev.instance_id +
                                    "' is unconnected");
                }
            }

            // Detect omitted or empty/floating bulk directly
            if (desc.bulk_terminal_index.has_value()) {
                if (!bulk_present) {
                    add_finding(findings, FindingCode::FloatingBulk, FindingSeverity::Error,
                                cell.name, dev_hier, bulk_term_name,
                                "bulk terminal '" + bulk_term_name + "' is omitted on '" +
                                    dev.instance_id + "'");
                } else if (is_explicitly_floating_net_name(bulk_local_net)) {
                    add_finding(findings, FindingCode::FloatingBulk, FindingSeverity::Error,
                                cell.name, dev_hier, bulk_term_name,
                                "bulk terminal '" + bulk_term_name + "' on '" + dev.instance_id +
                                    "' is unconnected/floating");
                }
            }

            if (order_mismatch) {
                std::ostringstream exp_s, got_s;
                for (std::size_t i = 0; i < desc.terminals.size(); ++i) {
                    if (i) exp_s << "/";
                    exp_s << desc.terminals[i];
                }
                for (std::size_t i = 0; i < dev.terminals.size(); ++i) {
                    if (i) got_s << "/";
                    got_s << dev.terminals[i].terminal;
                }
                add_finding(findings, FindingCode::WrongTerminalOrder, FindingSeverity::Error,
                            cell.name, dev_hier, dev.device_name,
                            "terminal order '" + got_s.str() + "' does not match PDK canonical '" +
                                exp_s.str() + "' for '" + dev.device_name + "'");
            }

            // Resolve device unit and dimensional parameters (W, L, nf, m, extra_params)
            ResolvedDeviceParameters resolved;
            resolved.unit = dev.params.unit.empty() ? schematic.length_unit : dev.params.unit;
            const auto dev_unit = parse_length_unit(resolved.unit);
            if (!dev_unit) {
                add_finding(findings, FindingCode::InvalidUnit, FindingSeverity::Error, cell.name,
                            dev_hier, resolved.unit,
                            "invalid device length unit '" + resolved.unit + "' on '" +
                                dev.instance_id + "'");
            }

            auto resolve_dim = [&](std::string_view pname,
                                   const std::optional<double>& lit,
                                   const std::string& expr,
                                   double min_nm,
                                   double max_nm,
                                   bool required,
                                   bool& has_out,
                                   double& val_unit_out,
                                   double& val_nm_out) {
                has_out = false;
                double val = 0.0;
                if (!expr.empty()) {
                    std::string perr;
                    if (!evaluate_numeric_expression(expr, env, val, perr)) {
                        add_finding(findings, FindingCode::InvalidParameter, FindingSeverity::Error,
                                    cell.name, dev_hier, std::string(pname),
                                    "failed to evaluate '" + std::string(pname) + "' expression '" +
                                        expr + "': " + perr);
                        return;
                    }
                    has_out = true;
                } else if (lit.has_value()) {
                    val = *lit;
                    has_out = true;
                } else if (required) {
                    add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                cell.name, dev_hier, std::string(pname),
                                "missing required dimension '" + std::string(pname) + "' on '" +
                                    dev.instance_id + "'");
                    return;
                } else {
                    return;
                }

                if (!std::isfinite(val) || val <= 0.0) {
                    add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                cell.name, dev_hier, std::string(pname),
                                "dimension '" + std::string(pname) + "' must be finite and > 0 (got " +
                                    format_double(val) + ")");
                    return;
                }
                val_unit_out = val;
                if (!dev_unit.has_value() || pdk_dbu_per_um <= 0) return;

                const double nm = to_nanometres(val, *dev_unit, pdk_dbu_per_um);
                val_nm_out = nm;

                const double grid_nm = (desc.grid_snap_nm > 0.0) ? desc.grid_snap_nm : pdk_grid_nm;
                if (grid_nm > 0.0 && !is_integer_multiple(nm, grid_nm)) {
                    add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                cell.name, dev_hier, std::string(pname),
                                "dimension '" + std::string(pname) + "' (" + format_double(nm) +
                                    " nm) is off PDK manufacturing grid (" +
                                    format_double(grid_nm) + " nm)");
                }
                if (min_nm > 0.0 && nm + 1e-6 < min_nm) {
                    add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                cell.name, dev_hier, std::string(pname),
                                "dimension '" + std::string(pname) + "' (" + format_double(nm) +
                                    " nm) is below PDK minimum (" + format_double(min_nm) + " nm)");
                }
                const double eff_max =
                    (max_nm > 0.0) ? max_nm : options.default_max_dimension_nm;
                if (eff_max > 0.0 && nm - 1e-6 > eff_max) {
                    add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                cell.name, dev_hier, std::string(pname),
                                "dimension '" + std::string(pname) + "' (" + format_double(nm) +
                                    " nm) exceeds maximum bound (" + format_double(eff_max) +
                                    " nm)");
                }
            };

            resolve_dim("W", dev.params.w, dev.params.w_expr, desc.min_w_nm, desc.max_w_nm,
                        desc.requires_dimensions, resolved.has_w, resolved.w_in_unit,
                        resolved.w_nm);
            resolve_dim("L", dev.params.l, dev.params.l_expr, desc.min_l_nm, desc.max_l_nm,
                        desc.requires_dimensions, resolved.has_l, resolved.l_in_unit,
                        resolved.l_nm);

            auto resolve_pos_int = [&](std::string_view pname,
                                       const std::optional<int>& lit,
                                       const std::string& expr,
                                       int& out_val) {
                out_val = 1;
                if (!expr.empty()) {
                    double v = 0.0;
                    std::string perr;
                    if (!evaluate_numeric_expression(expr, env, v, perr)) {
                        add_finding(findings, FindingCode::InvalidParameter, FindingSeverity::Error,
                                    cell.name, dev_hier, std::string(pname),
                                    "failed to evaluate '" + std::string(pname) + "': " + perr);
                        return;
                    }
                    if (!std::isfinite(v) || v < 1.0 - 1e-6 ||
                        std::abs(v - std::round(v)) > 1e-6 || v > 1e6) {
                        add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                    cell.name, dev_hier, std::string(pname),
                                    "parameter '" + std::string(pname) +
                                        "' must be a positive integer >= 1 (got " +
                                        format_double(v) + ")");
                        return;
                    }
                    out_val = static_cast<int>(std::llround(v));
                } else if (lit.has_value()) {
                    if (*lit < 1) {
                        add_finding(findings, FindingCode::InvalidDimension, FindingSeverity::Error,
                                    cell.name, dev_hier, std::string(pname),
                                    "parameter '" + std::string(pname) +
                                        "' must be >= 1 (got " + std::to_string(*lit) + ")");
                        return;
                    }
                    out_val = *lit;
                }
            };

            resolve_pos_int("nf", dev.params.nf, dev.params.nf_expr, resolved.nf);
            resolve_pos_int("m", dev.params.m, dev.params.m_expr, resolved.m);

            for (const auto& [ek, ev] : dev.params.extra_params) {
                std::set<std::string> act;
                std::string exp_val;
                std::string perr;
                if (!expand_param_text_plain(ev, env, act, exp_val, perr)) {
                    add_finding(findings, FindingCode::InvalidParameter, FindingSeverity::Error,
                                cell.name, dev_hier, ek,
                                "failed to expand extra parameter '" + ek + "': " + perr);
                } else {
                    resolved.extra_params[ek] = exp_val;
                }
            }

            // Build flattened device record & track bulk vs non-bulk connectivity
            FlattenedDevice flat;
            flat.hierarchical_path = dev_hier;
            flat.stable_uid_path = dev_uid_path;
            flat.cell_name = cell.name;
            flat.instance_id = dev.instance_id;
            flat.device_name = dev.device_name;
            flat.model_name = model_name;
            flat.category = desc.category;
            flat.params = resolved;
            flat.terminals.reserve(dev.terminals.size());

            for (const auto& tc : dev.terminals) {
                const std::string resolved_net = resolve_net(tc.net, hier_prefix, port_bindings);
                flat.terminals.push_back(TerminalConnection{tc.terminal, resolved_net});
                if (!resolved_net.empty()) {
                    state.connectivity.net_pins[resolved_net].emplace_back(dev_hier, tc.terminal);
                    if (desc.bulk_terminal_index.has_value() && tc.terminal == bulk_term_name) {
                        if (!is_explicitly_floating_net_name(tc.net)) {
                            bulk_records.push_back(
                                BulkRecord{dev_hier, cell.name, tc.terminal, resolved_net});
                        }
                    } else {
                        non_bulk_connected_nets.insert(resolved_net);
                    }
                }
            }

            state.connectivity.devices.push_back(std::move(flat));
            spec_cell.devices.push_back(SpecializedDevice{
                dev.instance_id, dev_uid, dev.device_name, model_name, desc.category,
                dev.terminals, std::move(resolved)});
        }

        if (emitted_sigs.insert(sig).second) {
            state.topo_cells.push_back(std::move(spec_cell));
        }
        active_cells.erase(cell.name);
        return emitted_name;
    };

    std::map<std::string, std::string> top_port_bindings;
    for (const auto& p : top_it->second->ports) top_port_bindings[p] = p;

    state.top_emitted_cell_name =
        elaborate(elaborate, *top_it->second, "", "", top_port_bindings, schematic.global_params,
                  {}, 0);

    // 5. Post-flattening floating bulk check:
    // A bulk net must connect to a declared supply rail, a top-cell port, or at least one
    // non-bulk terminal (e.g., source-tied body). Otherwise the well/substrate net is floating.
    for (const auto& br : bulk_records) {
        const bool anchored = supply_names.contains(br.resolved_net) ||
                              top_port_set.contains(br.resolved_net) ||
                              non_bulk_connected_nets.contains(br.resolved_net);
        if (!anchored) {
            add_finding(findings, FindingCode::FloatingBulk, FindingSeverity::Error, br.cell_name,
                        br.hierarchical_path, br.terminal,
                        "bulk terminal '" + br.terminal + "' connects to floating net '" +
                            br.resolved_net + "' (no supply rail, top port, or source/active tie)");
        }
    }

    // 6. Deterministically sort connectivity graph
    std::sort(state.connectivity.devices.begin(), state.connectivity.devices.end(),
              [](const FlattenedDevice& a, const FlattenedDevice& b) {
                  return a.hierarchical_path < b.hierarchical_path;
              });
    for (auto& [_, pins] : state.connectivity.net_pins) {
        std::sort(pins.begin(), pins.end());
    }

    state.check.flattened_device_count = state.connectivity.devices.size();
    state.check.net_count = state.connectivity.net_pins.size();
    state.check.valid = std::none_of(
        state.check.findings.begin(), state.check.findings.end(),
        [](const SchematicFinding& f) { return f.severity == FindingSeverity::Error; });
    return state;
}

std::string format_findings_json(const std::vector<SchematicFinding>& findings) {
    std::ostringstream oss;
    oss << "[";
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i) oss << ",";
        const auto& f = findings[i];
        oss << "{\"code\":" << json_string(finding_code_name(f.code))
            << ",\"severity\":" << json_string(finding_severity_label(f.severity))
            << ",\"cell\":" << json_string(f.cell)
            << ",\"instance_path\":" << json_string(f.instance_path)
            << ",\"subject\":" << json_string(f.subject)
            << ",\"message\":" << json_string(f.message) << "}";
    }
    oss << "]";
    return oss.str();
}

}  // namespace

const char* length_unit_label(LengthUnit unit) {
    switch (unit) {
        case LengthUnit::Nm: return "nm";
        case LengthUnit::Um: return "um";
        case LengthUnit::Dbu: return "dbu";
    }
    return "um";
}

const char* device_category_label(DeviceCategory category) {
    switch (category) {
        case DeviceCategory::MosfetN: return "mosfet_n";
        case DeviceCategory::MosfetP: return "mosfet_p";
        case DeviceCategory::Resistor: return "resistor";
        case DeviceCategory::Capacitor: return "capacitor";
        case DeviceCategory::Inductor: return "inductor";
        case DeviceCategory::Diode: return "diode";
        case DeviceCategory::BjtNpn: return "bjt_npn";
        case DeviceCategory::BjtPnp: return "bjt_pnp";
        case DeviceCategory::Subcircuit: return "subcircuit";
    }
    return "subcircuit";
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
        case FindingCode::SchemaInvalid: return "analog_ic.schema_invalid";
        case FindingCode::PdkUnavailable: return "analog_ic.pdk_unavailable";
        case FindingCode::UnknownDevice: return "analog_ic.unknown_device";
        case FindingCode::MissingModel: return "analog_ic.missing_model";
        case FindingCode::WrongTerminalOrder: return "analog_ic.wrong_terminal_order";
        case FindingCode::FloatingBulk: return "analog_ic.floating_bulk";
        case FindingCode::UnconnectedTerminal: return "analog_ic.unconnected_terminal";
        case FindingCode::InvalidDimension: return "analog_ic.invalid_dimension";
        case FindingCode::InvalidUnit: return "analog_ic.invalid_unit";
        case FindingCode::InvalidParameter: return "analog_ic.invalid_parameter";
        case FindingCode::HierarchyError: return "analog_ic.hierarchy_error";
    }
    return "analog_ic.schema_invalid";
}

std::optional<LengthUnit> parse_length_unit(std::string_view s) {
    if (s == "nm") return LengthUnit::Nm;
    if (s == "um") return LengthUnit::Um;
    if (s == "dbu") return LengthUnit::Dbu;
    return std::nullopt;
}

std::optional<DeviceCategory> parse_device_category(std::string_view s) {
    if (s == "mosfet_n" || s == "nmos") return DeviceCategory::MosfetN;
    if (s == "mosfet_p" || s == "pmos") return DeviceCategory::MosfetP;
    if (s == "resistor" || s == "res") return DeviceCategory::Resistor;
    if (s == "capacitor" || s == "cap") return DeviceCategory::Capacitor;
    if (s == "inductor" || s == "ind") return DeviceCategory::Inductor;
    if (s == "diode") return DeviceCategory::Diode;
    if (s == "bjt_npn" || s == "npn") return DeviceCategory::BjtNpn;
    if (s == "bjt_pnp" || s == "pnp") return DeviceCategory::BjtPnp;
    if (s == "subcircuit" || s == "subckt") return DeviceCategory::Subcircuit;
    return std::nullopt;
}

std::string derive_stable_instance_uid(std::string_view cell_name, std::string_view instance_id) {
    const std::string key =
        "kr.analog_ic.uid.v1:" + std::string(cell_name) + ":" + std::string(instance_id);
    const std::string h = kr::input_sha256(key);
    return "uid-" + h.substr(0, 16);
}

bool SchematicCheckResult::has_finding(FindingCode code) const {
    for (const auto& f : findings) {
        if (f.code == code) return true;
    }
    return false;
}

std::string SchematicCheckResult::json() const {
    std::ostringstream oss;
    oss << "{";
    oss << "\"schema\":\"kr.analog-ic-check.v1\"";
    oss << ",\"valid\":" << (valid ? "true" : "false");
    oss << ",\"redacted\":" << (redacted ? "true" : "false");
    oss << ",\"revision_sha256\":" << json_string(revision_sha256);
    oss << ",\"pdk_id\":" << json_string(pdk_id);
    oss << ",\"pdk_fingerprint_sha256\":" << json_string(pdk_fingerprint_sha256);
    oss << ",\"model_corner\":" << json_string(model_corner);
    oss << ",\"cell_count\":" << cell_count;
    oss << ",\"flattened_device_count\":" << flattened_device_count;
    oss << ",\"net_count\":" << net_count;
    oss << ",\"findings\":" << format_findings_json(findings);
    oss << "}";
    return oss.str();
}

std::string DualNetlistExport::json() const {
    std::ostringstream oss;
    oss << "{";
    oss << "\"schema\":\"kr.analog-ic-export.v1\"";
    oss << ",\"ok\":" << (ok ? "true" : "false");
    oss << ",\"redacted\":" << (redacted ? "true" : "false");
    oss << ",\"revision_sha256\":" << json_string(revision_sha256);
    oss << ",\"pdk_id\":" << json_string(pdk_id);
    oss << ",\"pdk_fingerprint_sha256\":" << json_string(pdk_fingerprint_sha256);
    oss << ",\"model_corner\":" << json_string(model_corner);
    oss << ",\"spice_sha256\":" << json_string(spice_sha256);
    oss << ",\"lvs_sha256\":" << json_string(lvs_sha256);
    oss << ",\"flattened_device_count\":" << connectivity.devices.size();
    oss << ",\"net_count\":" << connectivity.net_pins.size();
    oss << ",\"findings\":" << format_findings_json(check.findings);
    oss << "}";
    return oss.str();
}

std::string ReferenceComparison::json() const {
    std::ostringstream oss;
    oss << "{\"schema\":\"kr.analog-ic-compare.v1\"";
    oss << ",\"equivalent\":" << (equivalent ? "true" : "false");
    oss << ",\"differences\":[";
    for (std::size_t i = 0; i < differences.size(); ++i) {
        if (i) oss << ",";
        oss << json_string(differences[i]);
    }
    oss << "]}";
    return oss.str();
}

std::string serialize_schematic_json(const AnalogIcSchematic& schematic) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema\": " << json_string(schematic.schema.empty() ? kSchematicSchema
                                                                    : std::string_view(schematic.schema))
        << ",\n";
    oss << "  \"name\": " << json_string(schematic.name) << ",\n";
    oss << "  \"pdk_id\": " << json_string(schematic.pdk_id) << ",\n";
    if (!schematic.pdk_manifest.empty()) {
        oss << "  \"pdk_manifest\": " << json_string(schematic.pdk_manifest) << ",\n";
    }
    oss << "  \"model_corner\": " << json_string(schematic.model_corner) << ",\n";
    oss << "  \"length_unit\": " << json_string(schematic.length_unit) << ",\n";
    oss << "  \"top_cell\": " << json_string(schematic.top_cell) << ",\n";

    oss << "  \"global_params\": {";
    bool first = true;
    for (const auto& [k, v] : schematic.global_params) {
        if (!first) oss << ", ";
        first = false;
        oss << json_string(k) << ": " << json_string(v);
    }
    oss << "},\n";

    oss << "  \"supplies\": [";
    for (std::size_t i = 0; i < schematic.supplies.size(); ++i) {
        if (i) oss << ",";
        const auto& s = schematic.supplies[i];
        oss << "\n    {\"name\": " << json_string(s.name)
            << ", \"role\": " << json_string(s.role)
            << ", \"nominal_v\": " << format_double(s.nominal_v)
            << ", \"global\": " << (s.global ? "true" : "false") << "}";
    }
    if (!schematic.supplies.empty()) oss << "\n  ";
    oss << "],\n";

    oss << "  \"cells\": [";
    for (std::size_t ci = 0; ci < schematic.cells.size(); ++ci) {
        if (ci) oss << ",";
        const auto& cell = schematic.cells[ci];
        oss << "\n    {\n";
        oss << "      \"name\": " << json_string(cell.name) << ",\n";
        oss << "      \"ports\": [";
        for (std::size_t pi = 0; pi < cell.ports.size(); ++pi) {
            if (pi) oss << ", ";
            oss << json_string(cell.ports[pi]);
        }
        oss << "],\n";

        oss << "      \"default_params\": {";
        bool fp = true;
        for (const auto& [k, v] : cell.default_params) {
            if (!fp) oss << ", ";
            fp = false;
            oss << json_string(k) << ": " << json_string(v);
        }
        oss << "},\n";

        oss << "      \"local_nets\": [";
        for (std::size_t ni = 0; ni < cell.local_nets.size(); ++ni) {
            if (ni) oss << ", ";
            oss << json_string(cell.local_nets[ni]);
        }
        oss << "],\n";

        oss << "      \"devices\": [";
        for (std::size_t di = 0; di < cell.devices.size(); ++di) {
            if (di) oss << ",";
            const auto& d = cell.devices[di];
            const std::string uid =
                d.stable_uid.empty() ? derive_stable_instance_uid(cell.name, d.instance_id)
                                     : d.stable_uid;
            oss << "\n        {\n";
            oss << "          \"instance_id\": " << json_string(d.instance_id) << ",\n";
            oss << "          \"stable_uid\": " << json_string(uid) << ",\n";
            oss << "          \"device_name\": " << json_string(d.device_name) << ",\n";
            if (!d.model_override.empty()) {
                oss << "          \"model_override\": " << json_string(d.model_override) << ",\n";
            }
            oss << "          \"terminals\": [";
            for (std::size_t ti = 0; ti < d.terminals.size(); ++ti) {
                if (ti) oss << ", ";
                oss << "{\"terminal\": " << json_string(d.terminals[ti].terminal)
                    << ", \"net\": " << json_string(d.terminals[ti].net) << "}";
            }
            oss << "],\n";

            oss << "          \"params\": {";
            bool dp = false;
            auto sep = [&]() {
                if (dp) oss << ", ";
                dp = true;
            };
            if (!d.params.unit.empty()) {
                sep();
                oss << "\"unit\": " << json_string(d.params.unit);
            }
            if (!d.params.w_expr.empty()) {
                sep();
                oss << "\"w\": " << json_string(d.params.w_expr);
            } else if (d.params.w.has_value()) {
                sep();
                oss << "\"w\": " << format_double(*d.params.w);
            }
            if (!d.params.l_expr.empty()) {
                sep();
                oss << "\"l\": " << json_string(d.params.l_expr);
            } else if (d.params.l.has_value()) {
                sep();
                oss << "\"l\": " << format_double(*d.params.l);
            }
            if (!d.params.nf_expr.empty()) {
                sep();
                oss << "\"nf\": " << json_string(d.params.nf_expr);
            } else if (d.params.nf.has_value()) {
                sep();
                oss << "\"nf\": " << *d.params.nf;
            }
            if (!d.params.m_expr.empty()) {
                sep();
                oss << "\"m\": " << json_string(d.params.m_expr);
            } else if (d.params.m.has_value()) {
                sep();
                oss << "\"m\": " << *d.params.m;
            }
            if (!d.params.extra_params.empty()) {
                sep();
                oss << "\"extra\": {";
                bool ep = true;
                for (const auto& [ek, ev] : d.params.extra_params) {
                    if (!ep) oss << ", ";
                    ep = false;
                    oss << json_string(ek) << ": " << json_string(ev);
                }
                oss << "}";
            }
            oss << "}";
            if (d.x_um.has_value()) {
                oss << ",\n          \"x_um\": " << format_double(*d.x_um);
            }
            if (d.y_um.has_value()) {
                oss << ",\n          \"y_um\": " << format_double(*d.y_um);
            }
            oss << "\n        }";
        }
        if (!cell.devices.empty()) oss << "\n      ";
        oss << "],\n";

        oss << "      \"subcells\": [";
        for (std::size_t si = 0; si < cell.subcells.size(); ++si) {
            if (si) oss << ",";
            const auto& sc = cell.subcells[si];
            const std::string uid =
                sc.stable_uid.empty() ? derive_stable_instance_uid(cell.name, sc.instance_id)
                                      : sc.stable_uid;
            oss << "\n        {\n";
            oss << "          \"instance_id\": " << json_string(sc.instance_id) << ",\n";
            oss << "          \"stable_uid\": " << json_string(uid) << ",\n";
            oss << "          \"cell_name\": " << json_string(sc.cell_name) << ",\n";
            oss << "          \"port_connections\": [";
            for (std::size_t ti = 0; ti < sc.port_connections.size(); ++ti) {
                if (ti) oss << ", ";
                oss << "{\"terminal\": " << json_string(sc.port_connections[ti].terminal)
                    << ", \"net\": " << json_string(sc.port_connections[ti].net) << "}";
            }
            oss << "],\n";
            oss << "          \"param_overrides\": {";
            bool po = true;
            for (const auto& [k, v] : sc.param_overrides) {
                if (!po) oss << ", ";
                po = false;
                oss << json_string(k) << ": " << json_string(v);
            }
            oss << "}";
            if (sc.x_um.has_value()) {
                oss << ",\n          \"x_um\": " << format_double(*sc.x_um);
            }
            if (sc.y_um.has_value()) {
                oss << ",\n          \"y_um\": " << format_double(*sc.y_um);
            }
            oss << "\n        }";
        }
        if (!cell.subcells.empty()) oss << "\n      ";
        oss << "]\n";
        oss << "    }";
    }
    if (!schematic.cells.empty()) oss << "\n  ";
    oss << "],\n";

    oss << "  \"sim_directives\": [";
    for (std::size_t i = 0; i < schematic.sim_directives.size(); ++i) {
        if (i) oss << ", ";
        oss << json_string(schematic.sim_directives[i]);
    }
    oss << "]\n";
    oss << "}\n";
    return oss.str();
}

std::string compute_revision_sha256(const AnalogIcSchematic& schematic) {
    return kr::input_sha256(serialize_schematic_json(schematic));
}

ParseResult parse_schematic_json(std::string_view json_text) {
    ParseResult res;
    auto fail = [&](std::string subject, std::string msg) -> ParseResult {
        res.ok = false;
        res.findings.push_back(SchematicFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", std::move(subject),
            std::move(msg)});
        return res;
    };

    JsonValue root;
    std::string perr;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, perr)) {
        return fail("json", "JSON parse error: " + perr);
    }

    static const std::set<std::string> kRootKeys = {
        "schema", "name", "pdk_id", "pdk_manifest", "model_corner", "length_unit",
        "top_cell", "global_params", "supplies", "cells", "sim_directives",
    };
    if (!check_allowed_keys(root, kRootKeys, "schematic root", perr)) {
        return fail("root", perr);
    }

    AnalogIcSchematic s;
    if (!get_required_string(root, "schema", s.schema, perr)) return fail("schema", perr);
    if (s.schema != kSchematicSchema) {
        return fail("schema", "unsupported schema '" + s.schema + "'");
    }
    if (!get_optional_string(root, "name", s.name, perr)) return fail("name", perr);
    if (!get_required_string(root, "pdk_id", s.pdk_id, perr)) return fail("pdk_id", perr);
    if (!get_optional_string(root, "pdk_manifest", s.pdk_manifest, perr)) {
        return fail("pdk_manifest", perr);
    }
    if (!get_optional_string(root, "model_corner", s.model_corner, perr)) {
        return fail("model_corner", perr);
    }
    if (s.model_corner.empty()) s.model_corner = "tt";
    if (!get_optional_string(root, "length_unit", s.length_unit, perr)) {
        return fail("length_unit", perr);
    }
    if (s.length_unit.empty()) s.length_unit = "um";
    if (!get_required_string(root, "top_cell", s.top_cell, perr)) return fail("top_cell", perr);
    if (!get_string_map(root, "global_params", s.global_params, perr)) {
        return fail("global_params", perr);
    }

    // Parse supplies
    if (const auto* sup_v = find_field(root, "supplies")) {
        if (sup_v->kind != JsonValue::Kind::Array) {
            return fail("supplies", "field 'supplies' must be an array");
        }
        static const std::set<std::string> kSupKeys = {"name", "role", "nominal_v", "global"};
        for (const auto& elem : sup_v->arr_val) {
            if (!check_allowed_keys(elem, kSupKeys, "supply", perr)) return fail("supplies", perr);
            SupplyRail sr;
            if (!get_required_string(elem, "name", sr.name, perr)) return fail("supplies", perr);
            if (!get_optional_string(elem, "role", sr.role, perr)) return fail("supplies", perr);
            if (sr.role.empty()) sr.role = "power";
            if (const auto* nv = find_field(elem, "nominal_v")) {
                if (nv->kind != JsonValue::Kind::Number) {
                    return fail("supplies", "supply 'nominal_v' must be a number");
                }
                sr.nominal_v = nv->num_val;
            }
            if (const auto* gv = find_field(elem, "global")) {
                if (gv->kind != JsonValue::Kind::Bool) {
                    return fail("supplies", "supply 'global' must be a boolean");
                }
                sr.global = gv->bool_val;
            }
            s.supplies.push_back(std::move(sr));
        }
    }

    // Parse cells
    const auto* cells_v = find_field(root, "cells");
    if (!cells_v || cells_v->kind != JsonValue::Kind::Array) {
        return fail("cells", "missing required array field 'cells'");
    }

    static const std::set<std::string> kCellKeys = {
        "name", "ports", "default_params", "local_nets", "devices", "subcells",
    };
    static const std::set<std::string> kTermKeys = {"terminal", "net"};
    static const std::set<std::string> kDevKeys = {
        "instance_id", "stable_uid", "device_name", "model_override",
        "terminals", "params", "x_um", "y_um",
    };
    static const std::set<std::string> kParamKeys = {"unit", "w", "l", "nf", "m", "extra"};
    static const std::set<std::string> kSubKeys = {
        "instance_id", "stable_uid", "cell_name", "port_connections",
        "param_overrides", "x_um", "y_um",
    };

    auto parse_terminals = [&](const JsonValue& arr_v, std::vector<TerminalConnection>& out,
                               const char* field_name) -> bool {
        if (arr_v.kind != JsonValue::Kind::Array) {
            perr = std::string("field '") + field_name + "' must be an array";
            return false;
        }
        out.clear();
        for (const auto& te : arr_v.arr_val) {
            if (!check_allowed_keys(te, kTermKeys, field_name, perr)) return false;
            TerminalConnection tc;
            if (!get_required_string(te, "terminal", tc.terminal, perr)) return false;
            if (!get_optional_string(te, "net", tc.net, perr)) return false;
            out.push_back(std::move(tc));
        }
        return true;
    };

    for (const auto& ce : cells_v->arr_val) {
        if (!check_allowed_keys(ce, kCellKeys, "cell", perr)) return fail("cells", perr);
        SchematicCell cell;
        if (!get_required_string(ce, "name", cell.name, perr)) return fail("cells", perr);
        if (const auto* pv = find_field(ce, "ports")) {
            if (pv->kind != JsonValue::Kind::Array) {
                return fail("ports", "cell 'ports' must be an array");
            }
            for (const auto& pe : pv->arr_val) {
                if (pe.kind != JsonValue::Kind::String || pe.str_val.empty()) {
                    return fail("ports", "cell port names must be non-empty strings");
                }
                cell.ports.push_back(pe.str_val);
            }
        }
        if (!get_string_map(ce, "default_params", cell.default_params, perr)) {
            return fail("default_params", perr);
        }
        if (const auto* lv = find_field(ce, "local_nets")) {
            if (lv->kind != JsonValue::Kind::Array) {
                return fail("local_nets", "cell 'local_nets' must be an array");
            }
            for (const auto& le : lv->arr_val) {
                if (le.kind != JsonValue::Kind::String || le.str_val.empty()) {
                    return fail("local_nets", "local net names must be non-empty strings");
                }
                cell.local_nets.push_back(le.str_val);
            }
        }

        if (const auto* dv = find_field(ce, "devices")) {
            if (dv->kind != JsonValue::Kind::Array) {
                return fail("devices", "cell 'devices' must be an array");
            }
            for (const auto& de : dv->arr_val) {
                if (!check_allowed_keys(de, kDevKeys, "device", perr)) return fail("devices", perr);
                DeviceInstance dev;
                if (!get_required_string(de, "instance_id", dev.instance_id, perr)) {
                    return fail("devices", perr);
                }
                if (!get_optional_string(de, "stable_uid", dev.stable_uid, perr)) {
                    return fail("devices", perr);
                }
                if (dev.stable_uid.empty()) {
                    dev.stable_uid = derive_stable_instance_uid(cell.name, dev.instance_id);
                }
                if (!get_required_string(de, "device_name", dev.device_name, perr)) {
                    return fail("devices", perr);
                }
                if (!get_optional_string(de, "model_override", dev.model_override, perr)) {
                    return fail("devices", perr);
                }
                const auto* tv = find_field(de, "terminals");
                if (!tv || !parse_terminals(*tv, dev.terminals, "terminals")) {
                    return fail("terminals", perr.empty() ? "missing 'terminals' array" : perr);
                }
                if (const auto* pmv = find_field(de, "params")) {
                    if (!check_allowed_keys(*pmv, kParamKeys, "device params", perr)) {
                        return fail("params", perr);
                    }
                    if (!get_optional_string(*pmv, "unit", dev.params.unit, perr)) {
                        return fail("params", perr);
                    }
                    if (const auto* wv = find_field(*pmv, "w")) {
                        if (wv->kind == JsonValue::Kind::Number) dev.params.w = wv->num_val;
                        else if (wv->kind == JsonValue::Kind::String) dev.params.w_expr = wv->str_val;
                        else return fail("params", "device param 'w' must be a number or string");
                    }
                    if (const auto* lval = find_field(*pmv, "l")) {
                        if (lval->kind == JsonValue::Kind::Number) dev.params.l = lval->num_val;
                        else if (lval->kind == JsonValue::Kind::String) dev.params.l_expr = lval->str_val;
                        else return fail("params", "device param 'l' must be a number or string");
                    }
                    if (const auto* nfv = find_field(*pmv, "nf")) {
                        if (nfv->kind == JsonValue::Kind::Number && nfv->is_int) {
                            if (nfv->int_val < std::numeric_limits<int>::min() ||
                                nfv->int_val > std::numeric_limits<int>::max()) {
                                return fail("params", "device param 'nf' out of 32-bit integer range");
                            }
                            dev.params.nf = static_cast<int>(nfv->int_val);
                        } else if (nfv->kind == JsonValue::Kind::String) {
                            dev.params.nf_expr = nfv->str_val;
                        } else {
                            return fail("params", "device param 'nf' must be an integer or string");
                        }
                    }
                    if (const auto* mv = find_field(*pmv, "m")) {
                        if (mv->kind == JsonValue::Kind::Number && mv->is_int) {
                            if (mv->int_val < std::numeric_limits<int>::min() ||
                                mv->int_val > std::numeric_limits<int>::max()) {
                                return fail("params", "device param 'm' out of 32-bit integer range");
                            }
                            dev.params.m = static_cast<int>(mv->int_val);
                        } else if (mv->kind == JsonValue::Kind::String) {
                            dev.params.m_expr = mv->str_val;
                        } else {
                            return fail("params", "device param 'm' must be an integer or string");
                        }
                    }
                    if (!get_string_map(*pmv, "extra", dev.params.extra_params, perr)) {
                        return fail("params", perr);
                    }
                }
                if (const auto* xv = find_field(de, "x_um")) {
                    if (xv->kind != JsonValue::Kind::Number) return fail("x_um", "x_um must be a number");
                    dev.x_um = xv->num_val;
                }
                if (const auto* yv = find_field(de, "y_um")) {
                    if (yv->kind != JsonValue::Kind::Number) return fail("y_um", "y_um must be a number");
                    dev.y_um = yv->num_val;
                }
                cell.devices.push_back(std::move(dev));
            }
        }

        if (const auto* sv = find_field(ce, "subcells")) {
            if (sv->kind != JsonValue::Kind::Array) {
                return fail("subcells", "cell 'subcells' must be an array");
            }
            for (const auto& se : sv->arr_val) {
                if (!check_allowed_keys(se, kSubKeys, "subcell", perr)) return fail("subcells", perr);
                SubcellInstance sc;
                if (!get_required_string(se, "instance_id", sc.instance_id, perr)) {
                    return fail("subcells", perr);
                }
                if (!get_optional_string(se, "stable_uid", sc.stable_uid, perr)) {
                    return fail("subcells", perr);
                }
                if (sc.stable_uid.empty()) {
                    sc.stable_uid = derive_stable_instance_uid(cell.name, sc.instance_id);
                }
                if (!get_required_string(se, "cell_name", sc.cell_name, perr)) {
                    return fail("subcells", perr);
                }
                if (const auto* pcv = find_field(se, "port_connections")) {
                    if (!parse_terminals(*pcv, sc.port_connections, "port_connections")) {
                        return fail("port_connections", perr);
                    }
                }
                if (!get_string_map(se, "param_overrides", sc.param_overrides, perr)) {
                    return fail("param_overrides", perr);
                }
                if (const auto* xv = find_field(se, "x_um")) {
                    if (xv->kind != JsonValue::Kind::Number) return fail("x_um", "x_um must be a number");
                    sc.x_um = xv->num_val;
                }
                if (const auto* yv = find_field(se, "y_um")) {
                    if (yv->kind != JsonValue::Kind::Number) return fail("y_um", "y_um must be a number");
                    sc.y_um = yv->num_val;
                }
                cell.subcells.push_back(std::move(sc));
            }
        }
        s.cells.push_back(std::move(cell));
    }

    if (const auto* sdv = find_field(root, "sim_directives")) {
        if (sdv->kind != JsonValue::Kind::Array) {
            return fail("sim_directives", "field 'sim_directives' must be an array");
        }
        for (const auto& elem : sdv->arr_val) {
            if (elem.kind != JsonValue::Kind::String) {
                return fail("sim_directives", "sim_directives entries must be strings");
            }
            s.sim_directives.push_back(elem.str_val);
        }
    }

    res.ok = true;
    res.revision_sha256 = compute_revision_sha256(s);
    res.schematic = std::move(s);
    return res;
}

ParseResult read_schematic_file(const std::filesystem::path& path) {
    ParseResult res;
    std::string bytes;
    std::string err;
    if (!read_bounded_file(path, kMaxSchematicBytes, bytes, err)) {
        res.ok = false;
        res.findings.push_back(SchematicFinding{
            FindingCode::SchemaInvalid, FindingSeverity::Error, "", "", "file",
            "unable to read schematic file: " + err});
        return res;
    }
    return parse_schematic_json(bytes);
}

std::map<std::string, PdkDeviceDescriptor> load_pdk_device_catalog(
    const kr::pdk::RegisteredPdk& pdk,
    std::vector<SchematicFinding>* out_findings) {
    std::map<std::string, PdkDeviceDescriptor> catalog;
    const auto& m = pdk.validation.manifest;

    // Extract poly minimum width from PDK layer_purposes as MOSFET gate length floor
    double poly_min_width_nm = 0.0;
    for (const auto& lp : m.layer_purposes) {
        if (to_lower_ascii(lp.name) == "poly" && lp.min_width_nm.has_value() &&
            *lp.min_width_nm > 0.0) {
            poly_min_width_nm = *lp.min_width_nm;
            break;
        }
    }

    const double base_grid_nm = m.grid.manufacturing_grid_nm;

    // Seed catalog from device_libraries
    for (const auto& dl : m.device_libraries) {
        for (const auto& dev_name : dl.devices) {
            auto& desc = catalog[dev_name];
            desc.name = dev_name;
            desc.grid_snap_nm = base_grid_nm;
        }
    }

    // Bind canonical terminal ordering from manifest.symbols
    for (const auto& sym : m.symbols) {
        auto& desc = catalog[sym.device];
        desc.name = sym.device;
        desc.terminals = sym.pins;
        if (desc.grid_snap_nm <= 0.0) desc.grid_snap_nm = base_grid_nm;
    }

    // Bind PCell grid snap
    for (const auto& pc : m.pcells) {
        auto it = catalog.find(pc.device);
        if (it != catalog.end() && pc.grid_snap_nm > 0.0) {
            it->second.grid_snap_nm = pc.grid_snap_nm;
        }
    }

    // Enrich with local verified device_library JSON assets (types, terminals, optional bounds)
    std::map<std::string, const kr::pdk::AssetCheckResult*> asset_by_id;
    for (const auto& ar : pdk.validation.asset_results) {
        asset_by_id[ar.asset_id] = &ar;
    }

    for (const auto& dl : m.device_libraries) {
        const auto ait = asset_by_id.find(dl.asset_id);
        if (ait == asset_by_id.end() ||
            ait->second->status != kr::pdk::AssetCheckStatus::Verified) {
            continue;
        }
        const std::filesystem::path dev_lib_path =
            pdk.manifest_path.parent_path() / ait->second->relative_path;
        std::string content;
        std::string rerr;
        if (!read_bounded_file(dev_lib_path, kr::pdk::kMaxAssetBytes, content, rerr)) {
            if (out_findings) {
                out_findings->push_back(SchematicFinding{
                    FindingCode::PdkUnavailable, FindingSeverity::Warning, "", "", dl.name,
                    "unable to read device library file"});
            }
            continue;
        }
        JsonValue root;
        std::string jerr;
        StrictJsonParser parser(content);
        if (!parser.parse(root, jerr)) continue;
        const auto* devs = find_field(root, "devices");
        if (!devs || devs->kind != JsonValue::Kind::Array) continue;
        for (const auto& de : devs->arr_val) {
            if (de.kind != JsonValue::Kind::Object) continue;
            std::string dname;
            std::string tmp_err;
            if (!get_required_string(de, "name", dname, tmp_err)) continue;
            auto it = catalog.find(dname);
            if (it == catalog.end()) continue;
            auto& desc = it->second;

            std::string dtype;
            if (get_optional_string(de, "type", dtype, tmp_err) && !dtype.empty()) {
                if (const auto cat = parse_device_category(dtype)) {
                    desc.category = *cat;
                }
            }
            if (desc.terminals.empty()) {
                if (const auto* tv = find_field(de, "terminals");
                    tv && tv->kind == JsonValue::Kind::Array) {
                    for (const auto& t : tv->arr_val) {
                        if (t.kind == JsonValue::Kind::String && !t.str_val.empty()) {
                            desc.terminals.push_back(t.str_val);
                        }
                    }
                }
            }
            if (const auto* v = find_field(de, "min_w_nm"); v && v->kind == JsonValue::Kind::Number) {
                desc.min_w_nm = v->num_val;
            }
            if (const auto* v = find_field(de, "max_w_nm"); v && v->kind == JsonValue::Kind::Number) {
                desc.max_w_nm = v->num_val;
            }
            if (const auto* v = find_field(de, "min_l_nm"); v && v->kind == JsonValue::Kind::Number) {
                desc.min_l_nm = v->num_val;
            }
            if (const auto* v = find_field(de, "max_l_nm"); v && v->kind == JsonValue::Kind::Number) {
                desc.max_l_nm = v->num_val;
            }
        }
    }

    // Finalize defaults (category inference if device lib was non-JSON, bulk index, MOSFET bounds)
    for (auto& [dname, desc] : catalog) {
        if (desc.category == DeviceCategory::Subcircuit) {
            const std::string low = to_lower_ascii(dname);
            if (low.find("nmos") != std::string::npos || low.find("nfet") != std::string::npos) {
                desc.category = DeviceCategory::MosfetN;
            } else if (low.find("pmos") != std::string::npos ||
                       low.find("pfet") != std::string::npos) {
                desc.category = DeviceCategory::MosfetP;
            } else if (low.find("res") != std::string::npos) {
                desc.category = DeviceCategory::Resistor;
            } else if (low.find("cap") != std::string::npos) {
                desc.category = DeviceCategory::Capacitor;
            }
        }
        for (std::size_t i = 0; i < desc.terminals.size(); ++i) {
            if (is_bulk_terminal_name(desc.terminals[i])) {
                desc.bulk_terminal_index = i;
                break;
            }
        }
        const bool is_mos = (desc.category == DeviceCategory::MosfetN ||
                             desc.category == DeviceCategory::MosfetP);
        desc.requires_dimensions = is_mos;
        desc.requires_model = is_mos || desc.category == DeviceCategory::BjtNpn ||
                              desc.category == DeviceCategory::BjtPnp ||
                              desc.category == DeviceCategory::Diode;
        if (is_mos) {
            if (desc.min_l_nm <= 0.0) {
                desc.min_l_nm = (poly_min_width_nm > 0.0) ? poly_min_width_nm : base_grid_nm;
            }
            if (desc.min_w_nm <= 0.0) {
                desc.min_w_nm = (poly_min_width_nm > 0.0) ? poly_min_width_nm : base_grid_nm;
            }
        }
    }

    return catalog;
}

SchematicCheckResult check_analog_ic_schematic(const AnalogIcSchematic& schematic,
                                               const kr::pdk::PdkRegistry& registry,
                                               const CheckOptions& options) {
    return analyze_schematic(schematic, registry, options).check;
}

DualNetlistExport export_dual_netlists(const AnalogIcSchematic& schematic,
                                       const kr::pdk::PdkRegistry& registry,
                                       const NetlistExportOptions& options) {
    AnalysisState state = analyze_schematic(schematic, registry, options.check);
    DualNetlistExport out;
    out.redacted = state.check.redacted;
    out.revision_sha256 = state.check.revision_sha256;
    out.pdk_id = state.check.pdk_id;
    out.pdk_fingerprint_sha256 = state.check.pdk_fingerprint_sha256;
    out.model_corner = state.check.model_corner;
    out.check = state.check;
    out.connectivity = std::move(state.connectivity);

    if (!state.check.valid && !options.allow_export_with_errors) {
        out.ok = false;
        return out;
    }

    std::vector<std::string> global_supplies;
    for (const auto& s : schematic.supplies) {
        if (s.global) global_supplies.push_back(s.name);
    }

    auto emit_subckt = [](std::ostringstream& oss, const SpecializedCell& sc) {
        oss << ".SUBCKT " << sc.emitted_name;
        for (const auto& p : sc.ports) oss << " " << p;
        oss << "\n";
        if (sc.emitted_name != sc.original_cell_name) {
            oss << "* Specialization-Of: " << sc.original_cell_name << "\n";
        }
        if (!sc.resolved_params.empty()) {
            oss << "* Params:";
            for (const auto& [k, v] : sc.resolved_params) oss << " " << k << "=" << v;
            oss << "\n";
        }
        for (const auto& dev : sc.devices) {
            oss << format_device_card(dev.instance_id, dev.stable_uid, dev.category, dev.terminals,
                                      dev.model_name, dev.params, true)
                << "\n";
        }
        for (const auto& sub : sc.subcells) {
            oss << "* uid=" << sub.stable_uid << "\n";
            oss << format_spice_instance_name('X', sub.instance_id);
            for (const auto& pc : sub.port_connections) oss << " " << pc.net;
            oss << " " << sub.specialized_cell_name << "\n";
        }
        oss << ".ENDS " << sc.emitted_name << "\n\n";
    };

    // -----------------------------------------------------------------------
    // 1. Simulator (SPICE/ngspice) netlist from this exact single revision
    // -----------------------------------------------------------------------
    {
        std::ostringstream oss;
        oss << "* HyperRoute Analog IC Simulator Netlist (SPICE/ngspice)\n";
        oss << "* Schematic: " << schematic.name << "\n";
        oss << "* Revision-SHA256: " << out.revision_sha256 << "\n";
        oss << "* PDK-ID: " << out.pdk_id << "\n";
        oss << "* PDK-Fingerprint-SHA256: " << out.pdk_fingerprint_sha256 << "\n";
        if (!state.pdk_restricted && !state.pdk_foundry.empty()) {
            oss << "* PDK-Identity: " << state.pdk_foundry << "/" << state.pdk_process << "/"
                << state.pdk_revision << "/" << state.pdk_metal_stack << "\n";
        }
        oss << "* Corner: " << out.model_corner << "\n";
        oss << "* Top-Cell: " << schematic.top_cell << "\n\n";

        if (options.include_lib_directive && state.corner.found_corner &&
            state.corner.asset_verified) {
            if (state.corner.asset_restricted) {
                oss << "* [REDACTED-PDK-MODEL] handle=" << state.corner.asset_redacted_handle
                    << " corner=" << state.corner.corner_name << "\n";
            } else {
                oss << ".lib \"" << state.corner.asset_relative_path << "\"";
                if (!state.corner.section.empty()) oss << " " << state.corner.section;
                oss << "\n";
            }
            oss << ".temp " << format_double(state.corner.temp_c) << "\n\n";
        }

        if (options.emit_global_supplies && !global_supplies.empty()) {
            oss << ".GLOBAL";
            for (const auto& g : global_supplies) oss << " " << g;
            oss << "\n\n";
        }

        if (options.flatten_spice) {
            for (const auto& fd : out.connectivity.devices) {
                std::string flat_id = fd.hierarchical_path;
                if (!flat_id.empty() && flat_id.front() == '/') flat_id.erase(flat_id.begin());
                std::replace(flat_id.begin(), flat_id.end(), '/', '_');
                oss << format_device_card(flat_id, fd.stable_uid_path, fd.category, fd.terminals,
                                          fd.model_name, fd.params, true)
                    << "\n";
            }
            oss << "\n";
        } else if (out.connectivity.top_ports.empty()) {
            for (const auto& sc : state.topo_cells) {
                if (sc.emitted_name == state.top_emitted_cell_name) {
                    for (const auto& dev : sc.devices) {
                        oss << format_device_card(dev.instance_id, dev.stable_uid, dev.category,
                                                  dev.terminals, dev.model_name, dev.params, true)
                            << "\n";
                    }
                    for (const auto& sub : sc.subcells) {
                        oss << "* uid=" << sub.stable_uid << "\n";
                        oss << format_spice_instance_name('X', sub.instance_id);
                        for (const auto& pc : sub.port_connections) oss << " " << pc.net;
                        oss << " " << sub.specialized_cell_name << "\n";
                    }
                    oss << "\n";
                } else {
                    emit_subckt(oss, sc);
                }
            }
        } else {
            for (const auto& sc : state.topo_cells) {
                emit_subckt(oss, sc);
            }
            // Instantiate top cell for simulation
            oss << "X_TOP";
            for (const auto& p : out.connectivity.top_ports) oss << " " << p;
            oss << " " << state.top_emitted_cell_name << "\n\n";
        }

        for (const auto& dir : schematic.sim_directives) {
            oss << dir << "\n";
        }
        if (!schematic.sim_directives.empty()) oss << "\n";
        oss << ".end\n";

        out.spice_netlist = oss.str();
        out.spice_sha256 = kr::input_sha256(out.spice_netlist);
    }

    // -----------------------------------------------------------------------
    // 2. Layout-comparison (LVS) netlist from the exact same single revision
    // -----------------------------------------------------------------------
    {
        std::ostringstream oss;
        oss << "* HyperRoute Analog IC LVS Reference Netlist\n";
        oss << "* Schematic: " << schematic.name << "\n";
        oss << "* Revision-SHA256: " << out.revision_sha256 << "\n";
        oss << "* PDK-ID: " << out.pdk_id << "\n";
        oss << "* PDK-Fingerprint-SHA256: " << out.pdk_fingerprint_sha256 << "\n";
        if (!state.pdk_restricted && !state.pdk_foundry.empty()) {
            oss << "* PDK-Identity: " << state.pdk_foundry << "/" << state.pdk_process << "/"
                << state.pdk_revision << "/" << state.pdk_metal_stack << "\n";
        }
        oss << "* Top-Cell: " << schematic.top_cell << "\n\n";

        if (options.emit_global_supplies && !global_supplies.empty()) {
            oss << ".GLOBAL";
            for (const auto& g : global_supplies) oss << " " << g;
            oss << "\n\n";
        }

        if (options.flatten_lvs) {
            oss << ".SUBCKT " << schematic.top_cell;
            for (const auto& p : out.connectivity.top_ports) oss << " " << p;
            oss << "\n";
            for (const auto& fd : out.connectivity.devices) {
                std::string flat_id = fd.hierarchical_path;
                if (!flat_id.empty() && flat_id.front() == '/') flat_id.erase(flat_id.begin());
                std::replace(flat_id.begin(), flat_id.end(), '/', '_');
                oss << format_device_card(flat_id, fd.stable_uid_path, fd.category, fd.terminals,
                                          fd.model_name, fd.params, true)
                    << "\n";
            }
            oss << ".ENDS " << schematic.top_cell << "\n";
        } else {
            for (const auto& sc : state.topo_cells) {
                emit_subckt(oss, sc);
            }
        }

        out.lvs_netlist = oss.str();
        out.lvs_sha256 = kr::input_sha256(out.lvs_netlist);
    }

    out.ok = true;
    return out;
}

ReferenceComparison compare_connectivity_and_params(const ConnectivityGraph& candidate,
                                                    const ConnectivityGraph& reference,
                                                    double param_rel_tol) {
    ReferenceComparison cmp;
    if (candidate.top_cell != reference.top_cell) {
        cmp.differences.push_back("top_cell mismatch: candidate='" + candidate.top_cell +
                                  "' reference='" + reference.top_cell + "'");
    }
    if (candidate.top_ports != reference.top_ports) {
        cmp.differences.push_back("top_ports mismatch");
    }

    std::map<std::string, const FlattenedDevice*> cand_map;
    std::map<std::string, const FlattenedDevice*> ref_map;
    for (const auto& d : candidate.devices) cand_map[d.hierarchical_path] = &d;
    for (const auto& d : reference.devices) ref_map[d.hierarchical_path] = &d;

    for (const auto& [path, rd] : ref_map) {
        const auto cit = cand_map.find(path);
        if (cit == cand_map.end()) {
            cmp.differences.push_back("missing device '" + path + "'");
            continue;
        }
        const FlattenedDevice& cd = *cit->second;
        if (cd.device_name != rd->device_name) {
            cmp.differences.push_back(path + ": device_name mismatch ('" + cd.device_name +
                                      "' vs '" + rd->device_name + "')");
        }
        if (cd.model_name != rd->model_name) {
            cmp.differences.push_back(path + ": model_name mismatch ('" + cd.model_name +
                                      "' vs '" + rd->model_name + "')");
        }
        if (cd.terminals.size() != rd->terminals.size()) {
            cmp.differences.push_back(path + ": terminal count mismatch (" +
                                      std::to_string(cd.terminals.size()) + " vs " +
                                      std::to_string(rd->terminals.size()) + ")");
        } else {
            for (std::size_t i = 0; i < cd.terminals.size(); ++i) {
                if (cd.terminals[i].terminal != rd->terminals[i].terminal ||
                    cd.terminals[i].net != rd->terminals[i].net) {
                    cmp.differences.push_back(
                        path + ": terminal #" + std::to_string(i) + " mismatch (" +
                        cd.terminals[i].terminal + "=" + cd.terminals[i].net + " vs " +
                        rd->terminals[i].terminal + "=" + rd->terminals[i].net + ")");
                }
            }
        }
        auto near_eq = [param_rel_tol](double a, double b) {
            const double scale = std::max({1.0, std::abs(a), std::abs(b)});
            return std::abs(a - b) <= param_rel_tol * scale;
        };
        if (cd.params.has_w != rd->params.has_w ||
            (cd.params.has_w && !near_eq(cd.params.w_nm, rd->params.w_nm))) {
            cmp.differences.push_back(path + ": W mismatch (" + format_double(cd.params.w_nm) +
                                      " nm vs " + format_double(rd->params.w_nm) + " nm)");
        }
        if (cd.params.has_l != rd->params.has_l ||
            (cd.params.has_l && !near_eq(cd.params.l_nm, rd->params.l_nm))) {
            cmp.differences.push_back(path + ": L mismatch (" + format_double(cd.params.l_nm) +
                                      " nm vs " + format_double(rd->params.l_nm) + " nm)");
        }
        if (cd.params.nf != rd->params.nf) {
            cmp.differences.push_back(path + ": nf mismatch (" + std::to_string(cd.params.nf) +
                                      " vs " + std::to_string(rd->params.nf) + ")");
        }
        if (cd.params.m != rd->params.m) {
            cmp.differences.push_back(path + ": m mismatch (" + std::to_string(cd.params.m) +
                                      " vs " + std::to_string(rd->params.m) + ")");
        }
        if (cd.params.extra_params != rd->params.extra_params) {
            cmp.differences.push_back(path + ": extra_params mismatch");
        }
    }
    for (const auto& [path, _] : cand_map) {
        if (!ref_map.contains(path)) {
            cmp.differences.push_back("unexpected extra device '" + path + "'");
        }
    }

    if (candidate.net_pins != reference.net_pins) {
        cmp.differences.push_back("net_pins incidence table mismatch");
    }

    cmp.equivalent = cmp.differences.empty();
    return cmp;
}

DualNetlistExport check_and_export_schematic_file(const std::filesystem::path& schematic_path,
                                                  const NetlistExportOptions& options) {
    const ParseResult parsed = read_schematic_file(schematic_path);
    DualNetlistExport out;
    if (!parsed.ok) {
        out.ok = false;
        out.check.valid = false;
        out.check.findings = parsed.findings;
        return out;
    }

    kr::pdk::PdkRegistry registry;
    if (!parsed.schematic.pdk_manifest.empty()) {
        if (has_remote_scheme(parsed.schematic.pdk_manifest)) {
            out.ok = false;
            out.revision_sha256 = parsed.revision_sha256;
            out.check.revision_sha256 = parsed.revision_sha256;
            out.check.valid = false;
            out.check.findings.push_back(SchematicFinding{
                FindingCode::PdkUnavailable, FindingSeverity::Error, "", "", "pdk_manifest",
                "remote URI rejected for local-only PDK manifest path"});
            return out;
        }
        const std::filesystem::path manifest_path =
            schematic_path.parent_path() / parsed.schematic.pdk_manifest;
        (void)registry.register_pdk(manifest_path);
    }

    return export_dual_netlists(parsed.schematic, registry, options);
}

}  // namespace kr::analog_ic
