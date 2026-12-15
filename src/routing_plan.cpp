// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/routing_plan.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <utility>

#include "kr/power_planes.hpp"

namespace kr {

// ---------------------------------------------------------------------------
// Enum conversions
// ---------------------------------------------------------------------------

const char* plan_stage_kind_name(PlanStageKind kind) {
    switch (kind) {
        case PlanStageKind::AutoPlanes:
            return "auto_planes";
        case PlanStageKind::Escape:
            return "escape";
        case PlanStageKind::DiffPairs:
            return "diff_pairs";
        case PlanStageKind::Route:
            return "route";
        case PlanStageKind::LengthMatch:
            return "length_match";
        case PlanStageKind::CleanupHygiene:
            return "cleanup_hygiene";
        case PlanStageKind::Verify:
            return "verify";
    }
    return "route";
}

std::optional<PlanStageKind> parse_plan_stage_kind(std::string_view name) {
    if (name == "auto_planes") return PlanStageKind::AutoPlanes;
    if (name == "escape") return PlanStageKind::Escape;
    if (name == "diff_pairs") return PlanStageKind::DiffPairs;
    if (name == "route") return PlanStageKind::Route;
    if (name == "length_match") return PlanStageKind::LengthMatch;
    if (name == "cleanup_hygiene") return PlanStageKind::CleanupHygiene;
    if (name == "verify") return PlanStageKind::Verify;
    return std::nullopt;
}

const char* diff_pair_stage_mode_name(DiffPairStageMode mode) {
    switch (mode) {
        case DiffPairStageMode::Joint:
            return "joint";
        case DiffPairStageMode::LeadAndFollow:
            return "lead_and_follow";
    }
    return "joint";
}

std::optional<DiffPairStageMode> parse_diff_pair_stage_mode(std::string_view name) {
    if (name == "joint") return DiffPairStageMode::Joint;
    if (name == "lead_and_follow") return DiffPairStageMode::LeadAndFollow;
    return std::nullopt;
}

const char* incremental_mode_name(IncrementalMode mode) {
    switch (mode) {
        case IncrementalMode::Auto:
            return "auto";
        case IncrementalMode::Off:
            return "off";
        case IncrementalMode::On:
            return "on";
    }
    return "auto";
}

std::optional<IncrementalMode> parse_incremental_mode(std::string_view name) {
    if (name == "auto") return IncrementalMode::Auto;
    if (name == "off") return IncrementalMode::Off;
    if (name == "on") return IncrementalMode::On;
    return std::nullopt;
}

const char* plan_verdict_name(PlanVerdict verdict) {
    switch (verdict) {
        case PlanVerdict::CompleteClean:
            return "complete-clean";
        case PlanVerdict::CompleteEscalated:
            return "complete-escalated";
        case PlanVerdict::Incomplete:
            return "incomplete";
        case PlanVerdict::DrcFailed:
            return "drc-failed";
    }
    return "incomplete";
}

PlanStageParams default_stage_params(PlanStageKind kind) {
    switch (kind) {
        case PlanStageKind::AutoPlanes:
            return AutoPlanesStageParams{};
        case PlanStageKind::Escape:
            return EscapeStageParams{};
        case PlanStageKind::DiffPairs:
            return DiffPairsStageParams{};
        case PlanStageKind::Route:
            return RouteStageParams{};
        case PlanStageKind::LengthMatch:
            return LengthMatchStageParams{};
        case PlanStageKind::CleanupHygiene:
            return CleanupHygieneStageParams{};
        case PlanStageKind::Verify:
            return VerifyStageParams{};
    }
    return RouteStageParams{};
}

std::string PlanValidationError::format() const {
    std::ostringstream os;
    if (!path.empty()) os << path << ": ";
    os << message;
    if (line > 0) os << " (line " << line << ", col " << column << ")";
    return os.str();
}

namespace {

// ---------------------------------------------------------------------------
// Formatting helpers (locale-independent, canonical)
// ---------------------------------------------------------------------------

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
    if (v == 0.0) v = 0.0;  // normalize -0.0
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15) << v;
    std::string s = os.str();
    if (s == "-0") s = "0";
    return s;
}

std::string indent_str(int depth) {
    return std::string(static_cast<std::size_t>(depth * 2), ' ');
}

void write_string_array(std::ostringstream& os, const std::vector<std::string>& items) {
    os << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) os << ", ";
        os << json_escape(items[i]);
    }
    os << ']';
}

std::string join_path(const std::string& base, std::string_view key) {
    if (base.empty() || base == "$") return std::string(key);
    return base + "." + std::string(key);
}

std::string index_path(const std::string& base, std::size_t idx) {
    return base + "[" + std::to_string(idx) + "]";
}

// ---------------------------------------------------------------------------
// Strict self-contained RFC 8259 JSON parser
// ---------------------------------------------------------------------------

constexpr int kMaxJsonDepth = 64;

struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };

    Kind kind = Kind::Null;
    bool bool_val = false;
    double num_val = 0.0;
    bool is_int = false;
    long long int_val = 0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::vector<std::string> obj_keys;
    std::vector<JsonValue> obj_vals;
    std::size_t line = 1;
    std::size_t col = 1;
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : in_(input) {}

    bool parse(JsonValue& out, std::vector<PlanValidationError>& errors) {
        skip_ws();
        if (eof()) {
            add_error("$", "empty JSON input", errors);
            return false;
        }
        if (!parse_value(out, "$", 0, errors)) return false;
        skip_ws();
        if (!eof()) {
            add_error("$", "unexpected trailing characters after JSON document", errors);
            return false;
        }
        return true;
    }

private:
    std::string_view in_;
    std::size_t pos_ = 0;
    std::size_t line_ = 1;
    std::size_t col_ = 1;

    bool eof() const { return pos_ >= in_.size(); }
    char peek() const { return in_[pos_]; }

    char advance() {
        char c = in_[pos_++];
        if (c == '\n') {
            ++line_;
            col_ = 1;
        } else {
            ++col_;
        }
        return c;
    }

    void skip_ws() {
        while (!eof()) {
            char c = peek();
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                advance();
            } else {
                break;
            }
        }
    }

    void add_error(const std::string& path, std::string msg, std::vector<PlanValidationError>& errors) const {
        errors.push_back({path, std::move(msg), line_, col_});
    }

    static bool is_digit(char c) { return c >= '0' && c <= '9'; }

    static int hex_val(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    }

    static void append_utf8(std::string& dst, std::uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            dst.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parse_hex4(std::uint32_t& out, const std::string& path, std::vector<PlanValidationError>& errors) {
        out = 0;
        for (int i = 0; i < 4; ++i) {
            if (eof()) {
                add_error(path, "incomplete \\u escape in string", errors);
                return false;
            }
            int d = hex_val(advance());
            if (d < 0) {
                add_error(path, "invalid hex digit in \\u escape", errors);
                return false;
            }
            out = (out << 4) | static_cast<std::uint32_t>(d);
        }
        return true;
    }

    bool parse_string(std::string& out, const std::string& path, std::vector<PlanValidationError>& errors) {
        out.clear();
        advance();  // consume '"'
        while (!eof()) {
            char c = advance();
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) {
                add_error(path, "unescaped control character in string", errors);
                return false;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (eof()) {
                add_error(path, "unterminated escape sequence in string", errors);
                return false;
            }
            char esc = advance();
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parse_hex4(cp, path, errors)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > in_.size() || in_[pos_] != '\\' || in_[pos_ + 1] != 'u') {
                            add_error(path, "unpaired high surrogate in \\u escape", errors);
                            return false;
                        }
                        advance();
                        advance();
                        std::uint32_t lo = 0;
                        if (!parse_hex4(lo, path, errors)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) {
                            add_error(path, "invalid low surrogate in \\u escape", errors);
                            return false;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        add_error(path, "unpaired low surrogate in \\u escape", errors);
                        return false;
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    add_error(path, "invalid escape sequence in string", errors);
                    return false;
            }
        }
        add_error(path, "unterminated string literal", errors);
        return false;
    }

    bool parse_number(JsonValue& out, const std::string& path, std::vector<PlanValidationError>& errors) {
        const std::size_t start = pos_;
        if (peek() == '-') advance();
        if (eof() || !is_digit(peek())) {
            add_error(path, "invalid number literal", errors);
            return false;
        }
        if (peek() == '0') {
            advance();
            if (!eof() && is_digit(peek())) {
                add_error(path, "leading zero in number literal", errors);
                return false;
            }
        } else {
            while (!eof() && is_digit(peek())) advance();
        }
        bool has_frac_or_exp = false;
        if (!eof() && peek() == '.') {
            has_frac_or_exp = true;
            advance();
            if (eof() || !is_digit(peek())) {
                add_error(path, "missing digits after decimal point", errors);
                return false;
            }
            while (!eof() && is_digit(peek())) advance();
        }
        if (!eof() && (peek() == 'e' || peek() == 'E')) {
            has_frac_or_exp = true;
            advance();
            if (!eof() && (peek() == '+' || peek() == '-')) advance();
            if (eof() || !is_digit(peek())) {
                add_error(path, "missing digits in exponent", errors);
                return false;
            }
            while (!eof() && is_digit(peek())) advance();
        }
        const std::string token(in_.substr(start, pos_ - start));
        std::istringstream iss(token);
        iss.imbue(std::locale::classic());
        double dv = 0.0;
        iss >> dv;
        if (iss.fail() || !iss.eof() || !std::isfinite(dv)) {
            add_error(path, "number out of representable range", errors);
            return false;
        }
        out.kind = JsonValue::Kind::Number;
        out.num_val = (dv == 0.0) ? 0.0 : dv;
        out.is_int = false;
        if (!has_frac_or_exp) {
            std::istringstream iiss(token);
            iiss.imbue(std::locale::classic());
            long long iv = 0;
            iiss >> iv;
            if (!iiss.fail() && iiss.eof()) {
                out.is_int = true;
                out.int_val = iv;
            }
        }
        return true;
    }

    bool match_literal(std::string_view lit) {
        if (in_.substr(pos_, lit.size()) != lit) return false;
        for (std::size_t i = 0; i < lit.size(); ++i) advance();
        return true;
    }

    bool parse_value(JsonValue& out, const std::string& path, int depth, std::vector<PlanValidationError>& errors) {
        if (depth > kMaxJsonDepth) {
            add_error(path, "maximum JSON nesting depth exceeded", errors);
            return false;
        }
        skip_ws();
        if (eof()) {
            add_error(path, "unexpected end of JSON input", errors);
            return false;
        }
        out = JsonValue{};
        out.line = line_;
        out.col = col_;
        char c = peek();
        if (c == '{') {
            out.kind = JsonValue::Kind::Object;
            advance();
            skip_ws();
            if (!eof() && peek() == '}') {
                advance();
                return true;
            }
            std::set<std::string> seen_keys;
            while (true) {
                skip_ws();
                if (eof() || peek() != '"') {
                    add_error(path, "expected quoted object key", errors);
                    return false;
                }
                std::string key;
                if (!parse_string(key, path, errors)) return false;
                const std::string child_path = join_path(path, key);
                if (!seen_keys.insert(key).second) {
                    add_error(child_path, "duplicate key '" + key + "' in JSON object", errors);
                    return false;
                }
                skip_ws();
                if (eof() || peek() != ':') {
                    add_error(child_path, "expected ':' after object key", errors);
                    return false;
                }
                advance();
                JsonValue val;
                if (!parse_value(val, child_path, depth + 1, errors)) return false;
                out.obj_keys.push_back(std::move(key));
                out.obj_vals.push_back(std::move(val));
                skip_ws();
                if (eof()) {
                    add_error(path, "unterminated JSON object", errors);
                    return false;
                }
                if (peek() == '}') {
                    advance();
                    return true;
                }
                if (peek() != ',') {
                    add_error(path, "expected ',' or '}' in JSON object", errors);
                    return false;
                }
                advance();
            }
        }
        if (c == '[') {
            out.kind = JsonValue::Kind::Array;
            advance();
            skip_ws();
            if (!eof() && peek() == ']') {
                advance();
                return true;
            }
            std::size_t idx = 0;
            while (true) {
                JsonValue elem;
                if (!parse_value(elem, index_path(path, idx), depth + 1, errors)) return false;
                out.arr_val.push_back(std::move(elem));
                ++idx;
                skip_ws();
                if (eof()) {
                    add_error(path, "unterminated JSON array", errors);
                    return false;
                }
                if (peek() == ']') {
                    advance();
                    return true;
                }
                if (peek() != ',') {
                    add_error(path, "expected ',' or ']' in JSON array", errors);
                    return false;
                }
                advance();
            }
        }
        if (c == '"') {
            out.kind = JsonValue::Kind::String;
            return parse_string(out.str_val, path, errors);
        }
        if (c == '-' || is_digit(c)) {
            return parse_number(out, path, errors);
        }
        if (c == 't' && match_literal("true")) {
            out.kind = JsonValue::Kind::Bool;
            out.bool_val = true;
            return true;
        }
        if (c == 'f' && match_literal("false")) {
            out.kind = JsonValue::Kind::Bool;
            out.bool_val = false;
            return true;
        }
        if (c == 'n' && match_literal("null")) {
            out.kind = JsonValue::Kind::Null;
            return true;
        }
        add_error(path, std::string("unexpected token starting with '") + c + "'", errors);
        return false;
    }
};

// ---------------------------------------------------------------------------
// Schema parsing helpers
// ---------------------------------------------------------------------------

void push_err(std::vector<PlanValidationError>& errors, const std::string& path, std::string msg,
              const JsonValue* node = nullptr) {
    errors.push_back({path, std::move(msg), node ? node->line : 0, node ? node->col : 0});
}

bool read_bool(const JsonValue& v, const std::string& path, bool& out, std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Bool) {
        push_err(errors, path, "expected boolean", &v);
        return false;
    }
    out = v.bool_val;
    return true;
}

bool read_int(const JsonValue& v, const std::string& path, int& out, std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Number || !v.is_int ||
        v.int_val < std::numeric_limits<int>::min() || v.int_val > std::numeric_limits<int>::max()) {
        push_err(errors, path, "expected integer", &v);
        return false;
    }
    out = static_cast<int>(v.int_val);
    return true;
}

bool read_double(const JsonValue& v, const std::string& path, double& out, std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Number || !std::isfinite(v.num_val)) {
        push_err(errors, path, "expected finite number", &v);
        return false;
    }
    out = v.num_val;
    return true;
}

bool read_opt_double(const JsonValue& v, const std::string& path, std::optional<double>& out,
                     std::vector<PlanValidationError>& errors) {
    if (v.kind == JsonValue::Kind::Null) {
        out = std::nullopt;
        return true;
    }
    double dv = 0.0;
    if (!read_double(v, path, dv, errors)) return false;
    out = dv;
    return true;
}

bool read_string(const JsonValue& v, const std::string& path, std::string& out,
                 std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::String) {
        push_err(errors, path, "expected string", &v);
        return false;
    }
    out = v.str_val;
    return true;
}

bool read_string_array(const JsonValue& v, const std::string& path, std::vector<std::string>& out,
                       std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Array) {
        push_err(errors, path, "expected array of strings", &v);
        return false;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    bool ok = true;
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        std::string s;
        if (!read_string(v.arr_val[i], index_path(path, i), s, errors)) {
            ok = false;
        } else {
            out.push_back(std::move(s));
        }
    }
    return ok;
}

void parse_auto_planes_params(const JsonValue& obj, const std::string& path, AutoPlanesStageParams& out,
                              std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "plane_specs") {
            read_string_array(v, kp, out.plane_specs, errors);
        } else if (k == "plane_share_um") {
            read_double(v, kp, out.plane_share_um, errors);
        } else if (k == "solid_nets") {
            read_string_array(v, kp, out.solid_nets, errors);
        } else if (k == "allow_split_planes") {
            read_bool(v, kp, out.allow_split_planes, errors);
        } else if (k == "auto_detect") {
            read_bool(v, kp, out.auto_detect, errors);
        } else {
            push_err(errors, kp, "unknown auto_planes parameter '" + k + "'", &v);
        }
    }
}

void parse_escape_params(const JsonValue& obj, const std::string& path, EscapeStageParams& out,
                         std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "escape_planner") {
            read_bool(v, kp, out.escape_planner, errors);
        } else if (k == "escape_lanes") {
            read_bool(v, kp, out.escape_lanes, errors);
        } else if (k == "target_refs") {
            read_string_array(v, kp, out.target_refs, errors);
        } else if (k == "target_classes") {
            read_string_array(v, kp, out.target_classes, errors);
        } else {
            push_err(errors, kp, "unknown escape parameter '" + k + "'", &v);
        }
    }
}

void parse_diff_pairs_params(const JsonValue& obj, const std::string& path, DiffPairsStageParams& out,
                             std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "mode") {
            std::string s;
            if (read_string(v, kp, s, errors)) {
                auto parsed = parse_diff_pair_stage_mode(s);
                if (!parsed) {
                    push_err(errors, kp, "unknown diff_pairs mode '" + s + "' (expected 'joint' or 'lead_and_follow')", &v);
                } else {
                    out.mode = *parsed;
                }
            }
        } else if (k == "pair_rules") {
            if (v.kind != JsonValue::Kind::Array) {
                push_err(errors, kp, "expected array of pair rule objects", &v);
                continue;
            }
            out.pair_rules.clear();
            for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
                const std::string rp = index_path(kp, i);
                const JsonValue& rv = v.arr_val[i];
                if (rv.kind != JsonValue::Kind::Object) {
                    push_err(errors, rp, "expected pair rule object", &rv);
                    continue;
                }
                DiffPairRuleSpec rule;
                for (std::size_t ri = 0; ri < rv.obj_keys.size(); ++ri) {
                    const std::string& rk = rv.obj_keys[ri];
                    const JsonValue& rval = rv.obj_vals[ri];
                    const std::string rkp = join_path(rp, rk);
                    if (rk == "name") {
                        read_string(rval, rkp, rule.name, errors);
                    } else if (rk == "width_um") {
                        read_double(rval, rkp, rule.width_um, errors);
                    } else if (rk == "gap_um") {
                        read_double(rval, rkp, rule.gap_um, errors);
                    } else if (rk == "skew_budget_mm") {
                        read_opt_double(rval, rkp, rule.skew_budget_mm, errors);
                    } else if (rk == "skew_budget_ps") {
                        read_opt_double(rval, rkp, rule.skew_budget_ps, errors);
                    } else {
                        push_err(errors, rkp, "unknown pair_rule parameter '" + rk + "'", &rval);
                    }
                }
                out.pair_rules.push_back(std::move(rule));
            }
        } else if (k == "skew_budget_mm") {
            read_opt_double(v, kp, out.skew_budget_mm, errors);
        } else if (k == "skew_budget_ps") {
            read_opt_double(v, kp, out.skew_budget_ps, errors);
        } else {
            push_err(errors, kp, "unknown diff_pairs parameter '" + k + "'", &v);
        }
    }
}

void parse_route_params(const JsonValue& obj, const std::string& path, RouteStageParams& out,
                        std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "wide_batch") {
            read_bool(v, kp, out.wide_batch, errors);
        } else if (k == "parallel_astar") {
            read_bool(v, kp, out.parallel_astar, errors);
        } else if (k == "global_route") {
            read_bool(v, kp, out.global_route, errors);
        } else if (k == "portfolio") {
            read_int(v, kp, out.portfolio, errors);
        } else if (k == "threads") {
            read_int(v, kp, out.threads, errors);
        } else if (k == "max_iterations") {
            read_int(v, kp, out.max_iterations, errors);
        } else if (k == "net_patterns") {
            read_string_array(v, kp, out.net_patterns, errors);
        } else if (k == "protect_nets") {
            read_string_array(v, kp, out.protect_nets, errors);
        } else if (k == "incremental") {
            std::string s;
            if (read_string(v, kp, s, errors)) {
                auto parsed = parse_incremental_mode(s);
                if (!parsed) {
                    push_err(errors, kp, "unknown incremental mode '" + s + "' (expected 'auto', 'off', or 'on')", &v);
                } else {
                    out.incremental = *parsed;
                }
            }
        } else {
            push_err(errors, kp, "unknown route parameter '" + k + "'", &v);
        }
    }
}

void parse_length_match_params(const JsonValue& obj, const std::string& path, LengthMatchStageParams& out,
                               std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "time_matching") {
            read_bool(v, kp, out.time_matching, errors);
        } else if (k == "tolerance_mm") {
            read_opt_double(v, kp, out.tolerance_mm, errors);
        } else if (k == "tolerance_ps") {
            read_opt_double(v, kp, out.tolerance_ps, errors);
        } else if (k == "groups") {
            if (v.kind != JsonValue::Kind::Array) {
                push_err(errors, kp, "expected array of length-match group objects", &v);
                continue;
            }
            out.groups.clear();
            for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
                const std::string gp = index_path(kp, i);
                const JsonValue& gv = v.arr_val[i];
                if (gv.kind != JsonValue::Kind::Object) {
                    push_err(errors, gp, "expected length-match group object", &gv);
                    continue;
                }
                LengthMatchGroupSpec group;
                for (std::size_t gi = 0; gi < gv.obj_keys.size(); ++gi) {
                    const std::string& gk = gv.obj_keys[gi];
                    const JsonValue& gval = gv.obj_vals[gi];
                    const std::string gkp = join_path(gp, gk);
                    if (gk == "name") {
                        read_string(gval, gkp, group.name, errors);
                    } else if (gk == "net_patterns") {
                        read_string_array(gval, gkp, group.net_patterns, errors);
                    } else if (gk == "target_mm") {
                        read_opt_double(gval, gkp, group.target_mm, errors);
                    } else if (gk == "target_ps") {
                        read_opt_double(gval, gkp, group.target_ps, errors);
                    } else if (gk == "tolerance_mm") {
                        read_opt_double(gval, gkp, group.tolerance_mm, errors);
                    } else if (gk == "tolerance_ps") {
                        read_opt_double(gval, gkp, group.tolerance_ps, errors);
                    } else {
                        push_err(errors, gkp, "unknown length_match group parameter '" + gk + "'", &gval);
                    }
                }
                out.groups.push_back(std::move(group));
            }
        } else {
            push_err(errors, kp, "unknown length_match parameter '" + k + "'", &v);
        }
    }
}

void parse_cleanup_hygiene_params(const JsonValue& obj, const std::string& path, CleanupHygieneStageParams& out,
                                  std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "cleanup") {
            read_bool(v, kp, out.cleanup, errors);
        } else if (k == "via_reduce") {
            read_bool(v, kp, out.via_reduce, errors);
        } else if (k == "teardrops") {
            read_bool(v, kp, out.teardrops, errors);
        } else if (k == "drop_dangling") {
            read_bool(v, kp, out.drop_dangling, errors);
        } else {
            push_err(errors, kp, "unknown cleanup_hygiene parameter '" + k + "'", &v);
        }
    }
}

void parse_verify_params(const JsonValue& obj, const std::string& path, VerifyStageParams& out,
                         std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "require_zero_drc") {
            read_bool(v, kp, out.require_zero_drc, errors);
        } else if (k == "min_routed_ratio") {
            read_double(v, kp, out.min_routed_ratio, errors);
        } else if (k == "refill_zones") {
            read_bool(v, kp, out.refill_zones, errors);
        } else {
            push_err(errors, kp, "unknown verify parameter '" + k + "'", &v);
        }
    }
}

void check_non_empty_strings(const std::vector<std::string>& items, const std::string& path,
                             std::vector<PlanValidationError>& errors) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].empty()) {
            push_err(errors, index_path(path, i), "must be a non-empty string");
        }
    }
}

void check_non_negative_opt(const std::optional<double>& v, const std::string& path,
                            std::vector<PlanValidationError>& errors) {
    if (v && (!std::isfinite(*v) || *v < 0.0)) {
        push_err(errors, path, "must be a finite non-negative number");
    }
}

void check_positive_opt(const std::optional<double>& v, const std::string& path,
                        std::vector<PlanValidationError>& errors) {
    if (v && (!std::isfinite(*v) || *v <= 0.0)) {
        push_err(errors, path, "must be a finite positive number");
    }
}

// ---------------------------------------------------------------------------
// Built-in stage adapters and metrics helpers
// ---------------------------------------------------------------------------

int board_on_board_connections(const Board& board) {
    int total = 0;
    for (const Net& net : board.nets) {
        int on_board = 0;
        for (int pi : net.pads) {
            if (pi >= 0 && pi < static_cast<int>(board.pads.size()) &&
                board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                ++on_board;
            }
        }
        if (on_board >= 2) total += on_board - 1;
    }
    return total;
}

void expand_net_patterns(const Board& board, const std::vector<std::string>& patterns,
                         std::vector<std::string>& out) {
    std::set<std::string> seen(out.begin(), out.end());
    for (const std::string& pat : patterns) {
        bool matched_any = false;
        for (const Net& net : board.nets) {
            if (glob_match(pat, net.name)) {
                matched_any = true;
                if (seen.insert(net.name).second) out.push_back(net.name);
            }
        }
        if (!matched_any && seen.insert(pat).second) {
            out.push_back(pat);
        }
    }
}

PlanStageOutcome run_builtin_stage(const PlanStage& stage, PlanStageContext& ctx,
                                   const RoutingPlanRunnerOptions& runner_opt) {
    PlanStageOutcome out;
    switch (stage.kind) {
        case PlanStageKind::AutoPlanes: {
            const auto& p = std::get<AutoPlanesStageParams>(stage.params);
            ctx.options.plane_specs = p.plane_specs;
            ctx.options.plane_share_um = p.plane_share_um;
            ctx.options.plane_solid_nets = p.solid_nets;
            ctx.options.auto_planes = p.auto_detect && p.plane_specs.empty();
            PowerPlanePlanReport plan_report = plan_power_planes(ctx.board, ctx.options);
            if (!p.allow_split_planes) {
                auto& zones = plan_report.zones;
                zones.erase(std::remove_if(zones.begin(), zones.end(),
                                           [](const PlannedPlaneZone& z) { return z.topology == PlaneTopology::Split; }),
                            zones.end());
            }
            ctx.result.power_planes = std::move(plan_report);
            std::ostringstream note;
            note << "planned " << ctx.result.power_planes.zones.size() << " power plane zone(s)";
            if (!p.allow_split_planes) note << " (split planes disabled)";
            out.note = note.str();
            break;
        }
        case PlanStageKind::Escape: {
            const auto& p = std::get<EscapeStageParams>(stage.params);
            ctx.options.escape_planner = p.escape_planner;
            std::ostringstream note;
            note << "escape_planner=" << (p.escape_planner ? "on" : "off")
                 << ", escape_lanes=" << (p.escape_lanes ? "on" : "off");
            if (!p.target_refs.empty()) note << ", target_refs=" << p.target_refs.size();
            if (!p.target_classes.empty()) note << ", target_classes=" << p.target_classes.size();
            out.note = note.str();
            break;
        }
        case PlanStageKind::DiffPairs: {
            const auto& p = std::get<DiffPairsStageParams>(stage.params);
            std::ostringstream note;
            note << "mode=" << diff_pair_stage_mode_name(p.mode)
                 << ", pair_rules=" << p.pair_rules.size();
            out.note = note.str();
            break;
        }
        case PlanStageKind::Route: {
            const auto& p = std::get<RouteStageParams>(stage.params);
            ctx.options.wide_batch = p.wide_batch;
            ctx.options.parallel_astar = p.parallel_astar;
            ctx.options.global_route = p.global_route;
            ctx.options.portfolio = p.portfolio;
            ctx.options.threads = runner_opt.threads_override.value_or(p.threads);
            ctx.options.max_iterations = p.max_iterations;
            ctx.options.incremental =
                (p.incremental == IncrementalMode::Auto ? -1 : (p.incremental == IncrementalMode::On ? 1 : 0));
            ctx.options.only_nets.clear();
            if (!p.net_patterns.empty()) {
                expand_net_patterns(ctx.board, p.net_patterns, ctx.options.only_nets);
            }
            ctx.options.skip_nets = runner_opt.base_options.skip_nets;
            if (!p.protect_nets.empty()) {
                expand_net_patterns(ctx.board, p.protect_nets, ctx.options.skip_nets);
            }

            RouteResult routed = route_board(ctx.board, ctx.options);
            out.expansions = routed.expansions;
            out.searches = routed.searches;
            out.escalated = (p.portfolio > 1 && routed.portfolio.winner_index > 0);
            std::ostringstream note;
            note << "routed " << routed.connections_routed << "/" << routed.connections
                 << " connections (" << routed.expansions << " expansions)";
            if (p.portfolio > 1) note << ", portfolio winner=" << routed.portfolio.winner_label;
            out.note = note.str();
            ctx.result = std::move(routed);
            ctx.has_routed = true;
            break;
        }
        case PlanStageKind::LengthMatch: {
            const auto& p = std::get<LengthMatchStageParams>(stage.params);
            std::ostringstream note;
            note << "time_matching=" << (p.time_matching ? "on" : "off")
                 << ", groups=" << p.groups.size();
            out.note = note.str();
            break;
        }
        case PlanStageKind::CleanupHygiene: {
            const auto& p = std::get<CleanupHygieneStageParams>(stage.params);
            const bool already_cleaned = ctx.has_routed && ctx.options.cleanup;
            ctx.options.cleanup = p.cleanup;
            ctx.options.drop_dangling = p.drop_dangling;
            if (ctx.has_routed && p.cleanup && !already_cleaned) {
                RouteResult cleaned = route_board(ctx.board, ctx.options);
                out.expansions = cleaned.expansions;
                out.searches = cleaned.searches;
                ctx.result = std::move(cleaned);
                out.note = "applied cleanup pass";
            } else {
                std::ostringstream note;
                note << "cleanup=" << (p.cleanup ? "on" : "off")
                     << ", via_reduce=" << (p.via_reduce ? "on" : "off")
                     << ", teardrops=" << (p.teardrops ? "on" : "off")
                     << ", drop_dangling=" << (p.drop_dangling ? "on" : "off");
                out.note = note.str();
            }
            break;
        }
        case PlanStageKind::Verify: {
            const auto& p = std::get<VerifyStageParams>(stage.params);
            std::vector<Violation> violations;
            const StageMetrics m = compute_stage_metrics(ctx.board, ctx.result, ctx.options, &violations);
            std::vector<std::string> failures;
            if (p.require_zero_drc && m.drc_violations > 0) {
                failures.push_back("DRC violations: " + std::to_string(m.drc_violations));
            }
            const double ratio =
                (m.connections > 0) ? (static_cast<double>(m.connections_routed) / m.connections) : 1.0;
            if (ratio + 1e-12 < p.min_routed_ratio) {
                std::ostringstream rs;
                rs.imbue(std::locale::classic());
                rs << "routed ratio " << std::fixed << std::setprecision(4) << ratio
                   << " below required " << p.min_routed_ratio;
                failures.push_back(rs.str());
            }
            if (!failures.empty()) {
                out.ok = false;
                for (std::size_t i = 0; i < failures.size(); ++i) {
                    if (i > 0) out.error += "; ";
                    out.error += failures[i];
                }
            }
            std::ostringstream note;
            note << "verified: " << m.drc_violations << " DRC violations, "
                 << m.connections_routed << "/" << m.connections << " routed";
            if (p.refill_zones) note << ", refill_zones=requested";
            out.note = note.str();
            break;
        }
    }
    return out;
}

void write_metrics_json(std::ostringstream& os, const StageMetrics& m, int depth) {
    const std::string ind = indent_str(depth);
    const std::string inner = indent_str(depth + 1);
    os << "{\n";
    os << inner << "\"drc_violations\": " << m.drc_violations << ",\n";
    os << inner << "\"connections\": " << m.connections << ",\n";
    os << inner << "\"connections_routed\": " << m.connections_routed << ",\n";
    os << inner << "\"unrouted_connections\": " << m.unrouted_connections << ",\n";
    os << inner << "\"vias\": " << m.vias << ",\n";
    os << inner << "\"track_mm\": " << json_double(m.track_mm) << ",\n";
    os << inner << "\"track_um_quantized\": " << m.track_um_quantized << "\n";
    os << ind << "}";
}

}  // namespace

// ---------------------------------------------------------------------------
// Schema validation
// ---------------------------------------------------------------------------

std::vector<PlanValidationError> validate_routing_plan(const RoutingPlan& plan) {
    std::vector<PlanValidationError> errors;
    if (plan.schema_version != kRoutingPlanSchemaVersion) {
        push_err(errors, "schema_version",
                 "unsupported schema_version " + std::to_string(plan.schema_version) +
                     " (expected " + std::to_string(kRoutingPlanSchemaVersion) + ")");
    }
    if (plan.stages.empty()) {
        push_err(errors, "stages", "plan must contain at least one stage");
        return errors;
    }
    std::set<std::string> seen_ids;
    for (std::size_t i = 0; i < plan.stages.size(); ++i) {
        const PlanStage& st = plan.stages[i];
        const std::string sp = index_path("stages", i);
        if (st.id.empty()) {
            push_err(errors, join_path(sp, "id"), "stage id must be non-empty");
        } else if (!seen_ids.insert(st.id).second) {
            push_err(errors, join_path(sp, "id"), "duplicate stage id '" + st.id + "'");
        }
        if (static_cast<int>(st.params.index()) != static_cast<int>(st.kind)) {
            push_err(errors, join_path(sp, "params"), "stage params variant does not match stage kind");
            continue;
        }
        const std::string pp = join_path(sp, "params");
        switch (st.kind) {
            case PlanStageKind::AutoPlanes: {
                const auto& p = std::get<AutoPlanesStageParams>(st.params);
                for (std::size_t k = 0; k < p.plane_specs.size(); ++k) {
                    PlaneSpec parsed;
                    std::string err;
                    if (!parse_plane_spec(p.plane_specs[k], parsed, err)) {
                        push_err(errors, index_path(join_path(pp, "plane_specs"), k), err);
                    }
                }
                if (!std::isfinite(p.plane_share_um) || !valid_length_um(p.plane_share_um)) {
                    push_err(errors, join_path(pp, "plane_share_um"),
                             "plane_share_um must be finite and within [0, kMaxLengthUm]");
                }
                check_non_empty_strings(p.solid_nets, join_path(pp, "solid_nets"), errors);
                break;
            }
            case PlanStageKind::Escape: {
                const auto& p = std::get<EscapeStageParams>(st.params);
                check_non_empty_strings(p.target_refs, join_path(pp, "target_refs"), errors);
                check_non_empty_strings(p.target_classes, join_path(pp, "target_classes"), errors);
                break;
            }
            case PlanStageKind::DiffPairs: {
                const auto& p = std::get<DiffPairsStageParams>(st.params);
                check_non_negative_opt(p.skew_budget_mm, join_path(pp, "skew_budget_mm"), errors);
                check_non_negative_opt(p.skew_budget_ps, join_path(pp, "skew_budget_ps"), errors);
                std::set<std::string> rule_names;
                for (std::size_t k = 0; k < p.pair_rules.size(); ++k) {
                    const auto& r = p.pair_rules[k];
                    const std::string rp = index_path(join_path(pp, "pair_rules"), k);
                    if (r.name.empty()) {
                        push_err(errors, join_path(rp, "name"), "pair rule name must be non-empty");
                    } else if (!rule_names.insert(r.name).second) {
                        push_err(errors, join_path(rp, "name"), "duplicate pair rule name '" + r.name + "'");
                    }
                    if (!std::isfinite(r.width_um) || !valid_length_um(r.width_um)) {
                        push_err(errors, join_path(rp, "width_um"), "width_um must be finite and within [0, kMaxLengthUm]");
                    }
                    if (!std::isfinite(r.gap_um) || !valid_length_um(r.gap_um)) {
                        push_err(errors, join_path(rp, "gap_um"), "gap_um must be finite and within [0, kMaxLengthUm]");
                    }
                    check_non_negative_opt(r.skew_budget_mm, join_path(rp, "skew_budget_mm"), errors);
                    check_non_negative_opt(r.skew_budget_ps, join_path(rp, "skew_budget_ps"), errors);
                }
                break;
            }
            case PlanStageKind::Route: {
                const auto& p = std::get<RouteStageParams>(st.params);
                if (p.portfolio < 1 || p.portfolio > 16) {
                    push_err(errors, join_path(pp, "portfolio"), "portfolio must be in range [1, 16]");
                }
                if (p.threads < 0 || p.threads > 256) {
                    push_err(errors, join_path(pp, "threads"), "threads must be in range [0, 256]");
                }
                if (p.max_iterations < 1 || p.max_iterations > 10000) {
                    push_err(errors, join_path(pp, "max_iterations"), "max_iterations must be in range [1, 10000]");
                }
                check_non_empty_strings(p.net_patterns, join_path(pp, "net_patterns"), errors);
                check_non_empty_strings(p.protect_nets, join_path(pp, "protect_nets"), errors);
                break;
            }
            case PlanStageKind::LengthMatch: {
                const auto& p = std::get<LengthMatchStageParams>(st.params);
                check_non_negative_opt(p.tolerance_mm, join_path(pp, "tolerance_mm"), errors);
                check_non_negative_opt(p.tolerance_ps, join_path(pp, "tolerance_ps"), errors);
                std::set<std::string> group_names;
                for (std::size_t k = 0; k < p.groups.size(); ++k) {
                    const auto& g = p.groups[k];
                    const std::string gp = index_path(join_path(pp, "groups"), k);
                    if (g.name.empty()) {
                        push_err(errors, join_path(gp, "name"), "group name must be non-empty");
                    } else if (!group_names.insert(g.name).second) {
                        push_err(errors, join_path(gp, "name"), "duplicate group name '" + g.name + "'");
                    }
                    if (g.net_patterns.empty()) {
                        push_err(errors, join_path(gp, "net_patterns"), "group must declare at least one net pattern");
                    } else {
                        check_non_empty_strings(g.net_patterns, join_path(gp, "net_patterns"), errors);
                    }
                    check_positive_opt(g.target_mm, join_path(gp, "target_mm"), errors);
                    check_positive_opt(g.target_ps, join_path(gp, "target_ps"), errors);
                    check_non_negative_opt(g.tolerance_mm, join_path(gp, "tolerance_mm"), errors);
                    check_non_negative_opt(g.tolerance_ps, join_path(gp, "tolerance_ps"), errors);
                }
                break;
            }
            case PlanStageKind::CleanupHygiene:
                break;
            case PlanStageKind::Verify: {
                const auto& p = std::get<VerifyStageParams>(st.params);
                if (!std::isfinite(p.min_routed_ratio) || p.min_routed_ratio < 0.0 || p.min_routed_ratio > 1.0) {
                    push_err(errors, join_path(pp, "min_routed_ratio"), "min_routed_ratio must be within [0.0, 1.0]");
                }
                break;
            }
        }
    }
    return errors;
}

// ---------------------------------------------------------------------------
// Strict JSON plan parser
// ---------------------------------------------------------------------------

PlanParseResult parse_routing_plan_json(std::string_view json_text) {
    PlanParseResult res;
    JsonValue root;
    JsonParser parser(json_text);
    if (!parser.parse(root, res.errors)) {
        res.ok = false;
        return res;
    }
    if (root.kind != JsonValue::Kind::Object) {
        push_err(res.errors, "$", "routing plan root must be a JSON object", &root);
        res.ok = false;
        return res;
    }

    bool has_schema_version = false;
    bool has_stages = false;
    const JsonValue* stages_val = nullptr;

    for (std::size_t oi = 0; oi < root.obj_keys.size(); ++oi) {
        const std::string& k = root.obj_keys[oi];
        const JsonValue& v = root.obj_vals[oi];
        if (k == "schema_version") {
            has_schema_version = true;
            read_int(v, "schema_version", res.plan.schema_version, res.errors);
        } else if (k == "name") {
            read_string(v, "name", res.plan.name, res.errors);
        } else if (k == "description") {
            read_string(v, "description", res.plan.description, res.errors);
        } else if (k == "fail_fast") {
            read_bool(v, "fail_fast", res.plan.fail_fast, res.errors);
        } else if (k == "stages") {
            has_stages = true;
            stages_val = &v;
        } else {
            push_err(res.errors, k, "unknown top-level key '" + k + "'", &v);
        }
    }

    if (!has_schema_version) {
        push_err(res.errors, "schema_version", "missing required field 'schema_version'", &root);
    }
    if (!has_stages) {
        push_err(res.errors, "stages", "missing required field 'stages'", &root);
    } else if (stages_val->kind != JsonValue::Kind::Array) {
        push_err(res.errors, "stages", "expected array of stage objects", stages_val);
    } else {
        for (std::size_t i = 0; i < stages_val->arr_val.size(); ++i) {
            const std::string sp = index_path("stages", i);
            const JsonValue& sv = stages_val->arr_val[i];
            if (sv.kind != JsonValue::Kind::Object) {
                push_err(res.errors, sp, "expected stage object", &sv);
                continue;
            }
            PlanStage st;
            bool has_stage_kind = false;
            bool kind_valid = false;
            bool has_id = false;
            const JsonValue* params_val = nullptr;

            for (std::size_t si = 0; si < sv.obj_keys.size(); ++si) {
                const std::string& sk = sv.obj_keys[si];
                const JsonValue& sval = sv.obj_vals[si];
                const std::string skp = join_path(sp, sk);
                if (sk == "stage") {
                    has_stage_kind = true;
                    std::string sname;
                    if (read_string(sval, skp, sname, res.errors)) {
                        if (sname.empty()) {
                            push_err(res.errors, skp, "stage name must not be empty", &sval);
                        } else if (auto parsed = parse_plan_stage_kind(sname)) {
                            st.kind = *parsed;
                            st.params = default_stage_params(*parsed);
                            kind_valid = true;
                        } else {
                            push_err(res.errors, skp, "unknown stage '" + sname + "'", &sval);
                        }
                    }
                } else if (sk == "id") {
                    has_id = true;
                    read_string(sval, skp, st.id, res.errors);
                } else if (sk == "enabled") {
                    read_bool(sval, skp, st.enabled, res.errors);
                } else if (sk == "rollback_on_regression") {
                    read_bool(sval, skp, st.rollback_on_regression, res.errors);
                } else if (sk == "strict_objective") {
                    read_bool(sval, skp, st.strict_objective, res.errors);
                } else if (sk == "params") {
                    params_val = &sval;
                } else {
                    push_err(res.errors, skp, "unknown stage key '" + sk + "'", &sval);
                }
            }

            if (!has_stage_kind) {
                push_err(res.errors, join_path(sp, "stage"), "missing required field 'stage'", &sv);
            }
            if (!has_id && kind_valid) {
                st.id = plan_stage_kind_name(st.kind);
            }
            if (params_val != nullptr) {
                const std::string pp = join_path(sp, "params");
                if (params_val->kind != JsonValue::Kind::Object) {
                    push_err(res.errors, pp, "expected params object", params_val);
                } else if (kind_valid) {
                    switch (st.kind) {
                        case PlanStageKind::AutoPlanes:
                            parse_auto_planes_params(*params_val, pp, std::get<AutoPlanesStageParams>(st.params), res.errors);
                            break;
                        case PlanStageKind::Escape:
                            parse_escape_params(*params_val, pp, std::get<EscapeStageParams>(st.params), res.errors);
                            break;
                        case PlanStageKind::DiffPairs:
                            parse_diff_pairs_params(*params_val, pp, std::get<DiffPairsStageParams>(st.params), res.errors);
                            break;
                        case PlanStageKind::Route:
                            parse_route_params(*params_val, pp, std::get<RouteStageParams>(st.params), res.errors);
                            break;
                        case PlanStageKind::LengthMatch:
                            parse_length_match_params(*params_val, pp, std::get<LengthMatchStageParams>(st.params), res.errors);
                            break;
                        case PlanStageKind::CleanupHygiene:
                            parse_cleanup_hygiene_params(*params_val, pp, std::get<CleanupHygieneStageParams>(st.params),
                                                         res.errors);
                            break;
                        case PlanStageKind::Verify:
                            parse_verify_params(*params_val, pp, std::get<VerifyStageParams>(st.params), res.errors);
                            break;
                    }
                }
            }
            res.plan.stages.push_back(std::move(st));
        }
    }

    if (res.errors.empty()) {
        auto val_errors = validate_routing_plan(res.plan);
        res.errors.insert(res.errors.end(), val_errors.begin(), val_errors.end());
    }
    res.ok = res.errors.empty();
    return res;
}

// ---------------------------------------------------------------------------
// Canonical JSON plan serializer
// ---------------------------------------------------------------------------

std::string serialize_routing_plan_json(const RoutingPlan& plan) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << plan.schema_version << ",\n";
    os << "  \"name\": " << json_escape(plan.name) << ",\n";
    os << "  \"description\": " << json_escape(plan.description) << ",\n";
    os << "  \"fail_fast\": " << (plan.fail_fast ? "true" : "false") << ",\n";
    os << "  \"stages\": [";
    if (!plan.stages.empty()) os << "\n";
    for (std::size_t i = 0; i < plan.stages.size(); ++i) {
        const PlanStage& st = plan.stages[i];
        os << "    {\n";
        os << "      \"id\": " << json_escape(st.id) << ",\n";
        os << "      \"stage\": " << json_escape(plan_stage_kind_name(st.kind)) << ",\n";
        os << "      \"enabled\": " << (st.enabled ? "true" : "false") << ",\n";
        os << "      \"rollback_on_regression\": " << (st.rollback_on_regression ? "true" : "false") << ",\n";
        os << "      \"strict_objective\": " << (st.strict_objective ? "true" : "false") << ",\n";
        os << "      \"params\": {\n";
        switch (st.kind) {
            case PlanStageKind::AutoPlanes: {
                const auto& p = std::get<AutoPlanesStageParams>(st.params);
                os << "        \"plane_specs\": ";
                write_string_array(os, p.plane_specs);
                os << ",\n";
                os << "        \"plane_share_um\": " << json_double(p.plane_share_um) << ",\n";
                os << "        \"solid_nets\": ";
                write_string_array(os, p.solid_nets);
                os << ",\n";
                os << "        \"allow_split_planes\": " << (p.allow_split_planes ? "true" : "false") << ",\n";
                os << "        \"auto_detect\": " << (p.auto_detect ? "true" : "false") << "\n";
                break;
            }
            case PlanStageKind::Escape: {
                const auto& p = std::get<EscapeStageParams>(st.params);
                os << "        \"escape_planner\": " << (p.escape_planner ? "true" : "false") << ",\n";
                os << "        \"escape_lanes\": " << (p.escape_lanes ? "true" : "false") << ",\n";
                os << "        \"target_refs\": ";
                write_string_array(os, p.target_refs);
                os << ",\n";
                os << "        \"target_classes\": ";
                write_string_array(os, p.target_classes);
                os << "\n";
                break;
            }
            case PlanStageKind::DiffPairs: {
                const auto& p = std::get<DiffPairsStageParams>(st.params);
                os << "        \"mode\": " << json_escape(diff_pair_stage_mode_name(p.mode)) << ",\n";
                os << "        \"pair_rules\": [";
                if (!p.pair_rules.empty()) os << "\n";
                for (std::size_t k = 0; k < p.pair_rules.size(); ++k) {
                    const auto& r = p.pair_rules[k];
                    os << "          {\n";
                    os << "            \"name\": " << json_escape(r.name) << ",\n";
                    os << "            \"width_um\": " << json_double(r.width_um) << ",\n";
                    os << "            \"gap_um\": " << json_double(r.gap_um);
                    if (r.skew_budget_mm) os << ",\n            \"skew_budget_mm\": " << json_double(*r.skew_budget_mm);
                    if (r.skew_budget_ps) os << ",\n            \"skew_budget_ps\": " << json_double(*r.skew_budget_ps);
                    os << "\n          }" << (k + 1 < p.pair_rules.size() ? ",\n" : "\n");
                }
                os << (p.pair_rules.empty() ? "]" : "        ]");
                if (p.skew_budget_mm) os << ",\n        \"skew_budget_mm\": " << json_double(*p.skew_budget_mm);
                if (p.skew_budget_ps) os << ",\n        \"skew_budget_ps\": " << json_double(*p.skew_budget_ps);
                os << "\n";
                break;
            }
            case PlanStageKind::Route: {
                const auto& p = std::get<RouteStageParams>(st.params);
                os << "        \"wide_batch\": " << (p.wide_batch ? "true" : "false") << ",\n";
                os << "        \"parallel_astar\": " << (p.parallel_astar ? "true" : "false") << ",\n";
                os << "        \"global_route\": " << (p.global_route ? "true" : "false") << ",\n";
                os << "        \"portfolio\": " << p.portfolio << ",\n";
                os << "        \"threads\": " << p.threads << ",\n";
                os << "        \"max_iterations\": " << p.max_iterations << ",\n";
                os << "        \"net_patterns\": ";
                write_string_array(os, p.net_patterns);
                os << ",\n";
                os << "        \"protect_nets\": ";
                write_string_array(os, p.protect_nets);
                os << ",\n";
                os << "        \"incremental\": " << json_escape(incremental_mode_name(p.incremental)) << "\n";
                break;
            }
            case PlanStageKind::LengthMatch: {
                const auto& p = std::get<LengthMatchStageParams>(st.params);
                os << "        \"time_matching\": " << (p.time_matching ? "true" : "false");
                if (p.tolerance_mm) os << ",\n        \"tolerance_mm\": " << json_double(*p.tolerance_mm);
                if (p.tolerance_ps) os << ",\n        \"tolerance_ps\": " << json_double(*p.tolerance_ps);
                os << ",\n        \"groups\": [";
                if (!p.groups.empty()) os << "\n";
                for (std::size_t k = 0; k < p.groups.size(); ++k) {
                    const auto& g = p.groups[k];
                    os << "          {\n";
                    os << "            \"name\": " << json_escape(g.name) << ",\n";
                    os << "            \"net_patterns\": ";
                    write_string_array(os, g.net_patterns);
                    if (g.target_mm) os << ",\n            \"target_mm\": " << json_double(*g.target_mm);
                    if (g.target_ps) os << ",\n            \"target_ps\": " << json_double(*g.target_ps);
                    if (g.tolerance_mm) os << ",\n            \"tolerance_mm\": " << json_double(*g.tolerance_mm);
                    if (g.tolerance_ps) os << ",\n            \"tolerance_ps\": " << json_double(*g.tolerance_ps);
                    os << "\n          }" << (k + 1 < p.groups.size() ? ",\n" : "\n");
                }
                os << (p.groups.empty() ? "]\n" : "        ]\n");
                break;
            }
            case PlanStageKind::CleanupHygiene: {
                const auto& p = std::get<CleanupHygieneStageParams>(st.params);
                os << "        \"cleanup\": " << (p.cleanup ? "true" : "false") << ",\n";
                os << "        \"via_reduce\": " << (p.via_reduce ? "true" : "false") << ",\n";
                os << "        \"teardrops\": " << (p.teardrops ? "true" : "false") << ",\n";
                os << "        \"drop_dangling\": " << (p.drop_dangling ? "true" : "false") << "\n";
                break;
            }
            case PlanStageKind::Verify: {
                const auto& p = std::get<VerifyStageParams>(st.params);
                os << "        \"require_zero_drc\": " << (p.require_zero_drc ? "true" : "false") << ",\n";
                os << "        \"min_routed_ratio\": " << json_double(p.min_routed_ratio) << ",\n";
                os << "        \"refill_zones\": " << (p.refill_zones ? "true" : "false") << "\n";
                break;
            }
        }
        os << "      }\n";
        os << "    }" << (i + 1 < plan.stages.size() ? ",\n" : "\n");
    }
    os << (plan.stages.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

// ---------------------------------------------------------------------------
// Helper presets
// ---------------------------------------------------------------------------

RoutingPlan make_default_autoroute_plan() {
    RoutingPlan plan;
    plan.schema_version = kRoutingPlanSchemaVersion;
    plan.name = "default-autoroute";
    plan.description = "Standard safe whole-board routing pipeline (route -> cleanup_hygiene -> verify)";

    PlanStage route;
    route.id = "route";
    route.kind = PlanStageKind::Route;
    route.enabled = true;
    route.rollback_on_regression = true;
    route.params = RouteStageParams{};

    PlanStage cleanup;
    cleanup.id = "cleanup_hygiene";
    cleanup.kind = PlanStageKind::CleanupHygiene;
    cleanup.enabled = true;
    cleanup.rollback_on_regression = true;
    cleanup.strict_objective = true;
    cleanup.params = CleanupHygieneStageParams{};

    PlanStage verify;
    verify.id = "verify";
    verify.kind = PlanStageKind::Verify;
    verify.enabled = true;
    verify.rollback_on_regression = false;
    verify.params = VerifyStageParams{};

    plan.stages = {std::move(route), std::move(cleanup), std::move(verify)};
    return plan;
}

RoutingPlan make_power_plane_autoroute_plan(std::vector<std::string> plane_specs, double plane_share_um,
                                            std::vector<std::string> solid_nets, bool allow_split_planes) {
    RoutingPlan plan;
    plan.schema_version = kRoutingPlanSchemaVersion;
    plan.name = "power-plane-autoroute";
    plan.description = "Power-plane whole-board routing pipeline (auto_planes -> route -> verify)";

    AutoPlanesStageParams ap;
    ap.plane_specs = std::move(plane_specs);
    ap.plane_share_um = plane_share_um;
    ap.solid_nets = std::move(solid_nets);
    ap.allow_split_planes = allow_split_planes;
    ap.auto_detect = ap.plane_specs.empty();

    PlanStage planes;
    planes.id = "auto_planes";
    planes.kind = PlanStageKind::AutoPlanes;
    planes.enabled = true;
    planes.rollback_on_regression = true;
    planes.params = std::move(ap);

    PlanStage route;
    route.id = "route";
    route.kind = PlanStageKind::Route;
    route.enabled = true;
    route.rollback_on_regression = true;
    route.params = RouteStageParams{};

    VerifyStageParams vp;
    vp.require_zero_drc = true;
    vp.min_routed_ratio = 1.0;
    vp.refill_zones = true;

    PlanStage verify;
    verify.id = "verify";
    verify.kind = PlanStageKind::Verify;
    verify.enabled = true;
    verify.rollback_on_regression = false;
    verify.params = vp;

    plan.stages = {std::move(planes), std::move(route), std::move(verify)};
    return plan;
}

// ---------------------------------------------------------------------------
// Metrics computation and pipeline orchestrator
// ---------------------------------------------------------------------------

StageMetrics compute_stage_metrics(const Board& board, const RouteResult& result, const RouterOptions& verify_opt,
                                   std::vector<Violation>* out_violations) {
    StageMetrics m;
    std::vector<Violation> violations = verify_routes(board, result, verify_opt);
    m.drc_violations = static_cast<int>(violations.size());
    if (out_violations) *out_violations = std::move(violations);

    if (result.nets.empty()) {
        m.connections = board_on_board_connections(board);
        m.connections_routed = 0;
    } else {
        m.connections = result.connections;
        m.connections_routed = result.connections_routed;
    }
    m.unrouted_connections = std::max(0, m.connections - m.connections_routed);

    double total_um = 0.0;
    int total_vias = 0;
    for (const NetRoute& nr : result.nets) {
        total_vias += static_cast<int>(nr.vias.size());
        for (const RoutedWire& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                total_um += norm(w.pts[k + 1] - w.pts[k]);
            }
        }
    }
    m.vias = total_vias;
    m.track_mm = total_um / 1000.0;
    m.track_um_quantized = std::llround(total_um);
    return m;
}

RoutingPlanRunner::RoutingPlanRunner(RoutingPlanRunnerOptions options) : options_(std::move(options)) {}

void RoutingPlanRunner::set_stage_handler(PlanStageKind kind, PlanStageHandler handler) {
    for (auto& [k, h] : kind_handlers_) {
        if (k == kind) {
            h = std::move(handler);
            return;
        }
    }
    kind_handlers_.emplace_back(kind, std::move(handler));
}

void RoutingPlanRunner::set_stage_id_handler(std::string stage_id, PlanStageHandler handler) {
    for (auto& [id, h] : id_handlers_) {
        if (id == stage_id) {
            h = std::move(handler);
            return;
        }
    }
    id_handlers_.emplace_back(std::move(stage_id), std::move(handler));
}

PlanExecutionReport RoutingPlanRunner::run(const Board& board, const RoutingPlan& plan) const {
    const auto t_start = std::chrono::steady_clock::now();
    PlanExecutionReport report;
    report.schema_version = kPlanReportSchemaVersion;
    report.plan_name = plan.name;
    report.validation_errors = validate_routing_plan(plan);
    if (!report.validation_errors.empty()) {
        report.verdict = PlanVerdict::Incomplete;
        report.ok = false;
        report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        return report;
    }

    RouterOptions active_options = options_.base_options;
    RouteResult active_result;
    bool has_routed = false;
    std::vector<Violation> current_violations;
    StageMetrics current_metrics = compute_stage_metrics(board, active_result, active_options, &current_violations);

    bool any_rolled_back = false;
    bool any_escalated = false;
    bool verify_failed = false;
    bool halted_fast = false;
    double required_min_routed_ratio = 1.0;

    auto find_handler = [&](const PlanStage& st) -> const PlanStageHandler* {
        for (const auto& [id, h] : id_handlers_) {
            if (id == st.id && h) return &h;
        }
        for (const auto& [k, h] : kind_handlers_) {
            if (k == st.kind && h) return &h;
        }
        return nullptr;
    };

    for (std::size_t i = 0; i < plan.stages.size(); ++i) {
        const PlanStage& st = plan.stages[i];
        StageExecutionReport srep;
        srep.index = static_cast<int>(i);
        srep.id = st.id;
        srep.kind = st.kind;
        srep.enabled = st.enabled;
        srep.rollback_on_regression = st.rollback_on_regression;
        srep.strict_objective = st.strict_objective;
        srep.before = current_metrics;

        if (!st.enabled || halted_fast) {
            srep.skipped = true;
            srep.executed = false;
            srep.after = current_metrics;
            srep.kept = current_metrics;
            srep.note = halted_fast ? "skipped due to fail_fast" : "disabled";
            ++report.stages_skipped;
            report.stages.push_back(std::move(srep));
            continue;
        }

        if (st.kind == PlanStageKind::Verify) {
            const auto& vp = std::get<VerifyStageParams>(st.params);
            required_min_routed_ratio = std::max(required_min_routed_ratio, vp.min_routed_ratio);
        }

        RouteResult snapshot_result = active_result;
        RouterOptions snapshot_options = active_options;
        const bool snapshot_has_routed = has_routed;

        PlanStageContext ctx{board, active_options, active_result, has_routed, static_cast<int>(i)};
        const auto st_start = std::chrono::steady_clock::now();
        PlanStageOutcome outcome;
        if (const PlanStageHandler* handler = find_handler(st)) {
            outcome = (*handler)(st, ctx);
        } else {
            outcome = run_builtin_stage(st, ctx, options_);
        }
        const double st_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - st_start).count();
        has_routed = ctx.has_routed;

        std::vector<Violation> after_violations;
        StageMetrics after_metrics = compute_stage_metrics(board, active_result, active_options, &after_violations);
        if (outcome.drc_violations_override) {
            after_metrics.drc_violations = *outcome.drc_violations_override;
        }

        srep.executed = true;
        srep.ok = outcome.ok;
        srep.escalated = outcome.escalated;
        srep.expansions = outcome.expansions;
        srep.searches = outcome.searches;
        srep.seconds = st_seconds;
        srep.after = after_metrics;
        srep.note = outcome.note;
        srep.error = outcome.error;

        std::string rollback_reason;
        if (st.rollback_on_regression) {
            if (!outcome.ok) {
                rollback_reason = outcome.error.empty() ? "stage returned failure" : ("stage failed: " + outcome.error);
            } else if (after_metrics.drc_violations > srep.before.drc_violations) {
                rollback_reason = "DRC violations increased (" + std::to_string(srep.before.drc_violations) + " -> " +
                                  std::to_string(after_metrics.drc_violations) + ")";
            } else if (after_metrics.unrouted_connections > srep.before.unrouted_connections ||
                       after_metrics.connections_routed < srep.before.connections_routed) {
                rollback_reason = "unrouted connections increased (" +
                                  std::to_string(srep.before.unrouted_connections) + " -> " +
                                  std::to_string(after_metrics.unrouted_connections) + ")";
            } else if (st.strict_objective && after_metrics.drc_violations == srep.before.drc_violations &&
                       after_metrics.unrouted_connections == srep.before.unrouted_connections) {
                if (after_metrics.vias > srep.before.vias) {
                    rollback_reason = "strict objective regressed: vias increased (" +
                                      std::to_string(srep.before.vias) + " -> " +
                                      std::to_string(after_metrics.vias) + ")";
                } else if (after_metrics.vias == srep.before.vias &&
                           after_metrics.track_um_quantized > srep.before.track_um_quantized) {
                    rollback_reason = "strict objective regressed: track length increased (" +
                                      std::to_string(srep.before.track_um_quantized) + " um -> " +
                                      std::to_string(after_metrics.track_um_quantized) + " um)";
                }
            }
        }

        if (!rollback_reason.empty()) {
            active_result = std::move(snapshot_result);
            active_options = std::move(snapshot_options);
            has_routed = snapshot_has_routed;
            srep.rolled_back = true;
            srep.rollback_reason = std::move(rollback_reason);
            srep.kept = srep.before;
            any_rolled_back = true;
            ++report.stages_rolled_back;
            if (plan.fail_fast) halted_fast = true;
        } else {
            current_metrics = after_metrics;
            current_violations = std::move(after_violations);
            srep.kept = after_metrics;
            if (outcome.escalated) any_escalated = true;
            if (st.kind == PlanStageKind::Verify && !outcome.ok) verify_failed = true;
            if (!outcome.ok && plan.fail_fast) halted_fast = true;
        }

        srep.delta_drc = srep.kept.drc_violations - srep.before.drc_violations;
        srep.delta_unrouted = srep.kept.unrouted_connections - srep.before.unrouted_connections;
        srep.delta_vias = srep.kept.vias - srep.before.vias;
        srep.delta_track_um = srep.kept.track_um_quantized - srep.before.track_um_quantized;

        report.total_expansions += srep.expansions;
        report.total_searches += srep.searches;
        ++report.stages_executed;
        report.stages.push_back(std::move(srep));
    }

    report.final_metrics = current_metrics;
    report.result = std::move(active_result);
    report.violations = std::move(current_violations);

    const double routed_ratio =
        (current_metrics.connections > 0)
            ? (static_cast<double>(current_metrics.connections_routed) / current_metrics.connections)
            : 1.0;

    if (current_metrics.drc_violations > 0) {
        report.verdict = PlanVerdict::DrcFailed;
    } else if (current_metrics.unrouted_connections > 0 || board.connections_not_attempted > 0 || verify_failed ||
               routed_ratio + 1e-12 < required_min_routed_ratio) {
        report.verdict = PlanVerdict::Incomplete;
    } else if (any_rolled_back || any_escalated) {
        report.verdict = PlanVerdict::CompleteEscalated;
    } else {
        report.verdict = PlanVerdict::CompleteClean;
    }

    report.ok = (report.verdict == PlanVerdict::CompleteClean || report.verdict == PlanVerdict::CompleteEscalated);
    report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    return report;
}

PlanExecutionReport RoutingPlanRunner::run_json(const Board& board, std::string_view json_text) const {
    PlanParseResult parsed = parse_routing_plan_json(json_text);
    if (!parsed.ok) {
        PlanExecutionReport report;
        report.schema_version = kPlanReportSchemaVersion;
        report.verdict = PlanVerdict::Incomplete;
        report.ok = false;
        report.validation_errors = std::move(parsed.errors);
        return report;
    }
    return run(board, parsed.plan);
}

// ---------------------------------------------------------------------------
// Canonical execution report JSON serializer
// ---------------------------------------------------------------------------

std::string format_plan_report_json(const PlanExecutionReport& report, bool include_timing) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << report.schema_version << ",\n";
    os << "  \"plan_name\": " << json_escape(report.plan_name) << ",\n";
    os << "  \"verdict\": " << json_escape(plan_verdict_name(report.verdict)) << ",\n";
    os << "  \"ok\": " << (report.ok ? "true" : "false") << ",\n";
    os << "  \"total_expansions\": " << report.total_expansions << ",\n";
    os << "  \"total_searches\": " << report.total_searches << ",\n";
    if (include_timing) {
        os << "  \"total_seconds\": " << json_double(report.total_seconds) << ",\n";
    }
    os << "  \"stages_executed\": " << report.stages_executed << ",\n";
    os << "  \"stages_skipped\": " << report.stages_skipped << ",\n";
    os << "  \"stages_rolled_back\": " << report.stages_rolled_back << ",\n";
    os << "  \"final_metrics\": ";
    write_metrics_json(os, report.final_metrics, 1);
    os << ",\n";

    os << "  \"validation_errors\": [";
    if (!report.validation_errors.empty()) os << "\n";
    for (std::size_t i = 0; i < report.validation_errors.size(); ++i) {
        const auto& e = report.validation_errors[i];
        os << "    {\"path\": " << json_escape(e.path) << ", \"message\": " << json_escape(e.message)
           << ", \"line\": " << e.line << ", \"column\": " << e.column << "}"
           << (i + 1 < report.validation_errors.size() ? ",\n" : "\n");
    }
    os << (report.validation_errors.empty() ? "],\n" : "  ],\n");

    os << "  \"stages\": [";
    if (!report.stages.empty()) os << "\n";
    for (std::size_t i = 0; i < report.stages.size(); ++i) {
        const auto& s = report.stages[i];
        os << "    {\n";
        os << "      \"index\": " << s.index << ",\n";
        os << "      \"id\": " << json_escape(s.id) << ",\n";
        os << "      \"stage\": " << json_escape(plan_stage_kind_name(s.kind)) << ",\n";
        os << "      \"enabled\": " << (s.enabled ? "true" : "false") << ",\n";
        os << "      \"executed\": " << (s.executed ? "true" : "false") << ",\n";
        os << "      \"skipped\": " << (s.skipped ? "true" : "false") << ",\n";
        os << "      \"ok\": " << (s.ok ? "true" : "false") << ",\n";
        os << "      \"escalated\": " << (s.escalated ? "true" : "false") << ",\n";
        os << "      \"rollback_on_regression\": " << (s.rollback_on_regression ? "true" : "false") << ",\n";
        os << "      \"strict_objective\": " << (s.strict_objective ? "true" : "false") << ",\n";
        os << "      \"rolled_back\": " << (s.rolled_back ? "true" : "false") << ",\n";
        os << "      \"rollback_reason\": " << json_escape(s.rollback_reason) << ",\n";
        os << "      \"expansions\": " << s.expansions << ",\n";
        os << "      \"searches\": " << s.searches << ",\n";
        if (include_timing) {
            os << "      \"seconds\": " << json_double(s.seconds) << ",\n";
        }
        os << "      \"before\": ";
        write_metrics_json(os, s.before, 3);
        os << ",\n";
        os << "      \"after\": ";
        write_metrics_json(os, s.after, 3);
        os << ",\n";
        os << "      \"kept\": ";
        write_metrics_json(os, s.kept, 3);
        os << ",\n";
        os << "      \"delta_drc\": " << s.delta_drc << ",\n";
        os << "      \"delta_unrouted\": " << s.delta_unrouted << ",\n";
        os << "      \"delta_vias\": " << s.delta_vias << ",\n";
        os << "      \"delta_track_um\": " << s.delta_track_um << ",\n";
        os << "      \"note\": " << json_escape(s.note) << ",\n";
        os << "      \"error\": " << json_escape(s.error) << "\n";
        os << "    }" << (i + 1 < report.stages.size() ? ",\n" : "\n");
    }
    os << (report.stages.empty() ? "]\n" : "  ]\n");
    os << "}\n";
    return os.str();
}

}  // namespace kr
