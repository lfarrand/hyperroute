// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/routing_plan.hpp"
#include "kr/teardrops_parity.hpp"
#include "kr/layout_checks.hpp"
#include "kr/version.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <initializer_list>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "existing.hpp"
#include "native_checkpoint.hpp"
#include "native_plan.hpp"
#include "kr/board_input.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/bus_router.hpp"
#include "kr/cli.hpp"
#include "kr/power_planes.hpp"
#include "kr/via_spans.hpp"
#include "name_hint.hpp"
#include "obstacles.hpp"
#include "pin_audit.hpp"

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
    return detail::single_line(os.str());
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
    os << std::setprecision(std::numeric_limits<double>::max_digits10) << v;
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
    std::string_view source;  // Original field bytes for nested strict schemas.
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
                const unsigned char b0 = static_cast<unsigned char>(c);
                if (b0 < 0x80) {
                    out.push_back(c);
                    continue;
                }
                auto read_cont = [&](unsigned char& dst, unsigned char lo, unsigned char hi) -> bool {
                    if (eof()) {
                        add_error(path, "truncated UTF-8 sequence in string", errors);
                        return false;
                    }
                    const unsigned char b = static_cast<unsigned char>(advance());
                    if (b < lo || b > hi) {
                        add_error(path, "invalid UTF-8 byte sequence in string", errors);
                        return false;
                    }
                    dst = b;
                    return true;
                };
                if (b0 >= 0xC2 && b0 <= 0xDF) {
                    unsigned char b1 = 0;
                    if (!read_cont(b1, 0x80, 0xBF)) return false;
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                } else if (b0 >= 0xE0 && b0 <= 0xEF) {
                    const unsigned char lo1 = (b0 == 0xE0) ? 0xA0 : 0x80;
                    const unsigned char hi1 = (b0 == 0xED) ? 0x9F : 0xBF;
                    unsigned char b1 = 0, b2 = 0;
                    if (!read_cont(b1, lo1, hi1) || !read_cont(b2, 0x80, 0xBF)) return false;
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                } else if (b0 >= 0xF0 && b0 <= 0xF4) {
                    const unsigned char lo1 = (b0 == 0xF0) ? 0x90 : 0x80;
                    const unsigned char hi1 = (b0 == 0xF4) ? 0x8F : 0xBF;
                    unsigned char b1 = 0, b2 = 0, b3 = 0;
                    if (!read_cont(b1, lo1, hi1) || !read_cont(b2, 0x80, 0xBF) || !read_cont(b3, 0x80, 0xBF))
                        return false;
                    out.push_back(static_cast<char>(b0));
                    out.push_back(static_cast<char>(b1));
                    out.push_back(static_cast<char>(b2));
                    out.push_back(static_cast<char>(b3));
                } else {
                    add_error(path, "invalid UTF-8 lead byte in string", errors);
                    return false;
                }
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
                const auto start = pos_;
                if (!parse_value(val, child_path, depth + 1, errors)) return false;
                val.source = in_.substr(start, pos_ - start);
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
        const unsigned char ub = static_cast<unsigned char>(c);
        std::ostringstream tok;
        tok.imbue(std::locale::classic());
        if (ub >= 0x20 && ub <= 0x7E) {
            tok << "unexpected token starting with '" << c << "'";
        } else {
            tok << "unexpected token starting with byte 0x" << std::uppercase << std::hex << std::setw(2)
                << std::setfill('0') << static_cast<int>(ub);
        }
        add_error(path, tok.str(), errors);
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

void push_unknown_key(std::vector<PlanValidationError>& errors, const std::string& path, const JsonValue& node,
                      std::string_view field, const std::string& key, std::initializer_list<std::string_view> names,
                      std::string_view context = {}) {
    push_err(errors, path, "unknown " + std::string(field) + " '" + detail::single_line(key) + "'" +
                           std::string(context) + detail::key_hint(key, names), &node);
    errors.back().unknown_key = true;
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

void parse_pin_constraints(const JsonValue& array, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (array.kind != Kind::Array) {
        push_err(errors, "pin_constraints", "expected an array", &array);
        return;
    }
    for (const auto& obj : array.arr_val) {
        const auto path = index_path("pin_constraints", plan.pin_constraints.size());
        auto& c = plan.pin_constraints.emplace_back();
        if (obj.kind != Kind::Object) {
            push_err(errors, path, "expected a constraint object", &obj);
            continue;
        }
        for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
            const auto& key = obj.obj_keys[i];
            const auto& v = obj.obj_vals[i];
            const auto kp = join_path(path, key);
            if ((key == "net" || key == "class" || key == "hub") && v.kind == Kind::String &&
                v.str_val.find_first_not_of(" \t\r\n") == std::string::npos) {
                push_err(errors, kp, "expected a non-empty name", &v);
                continue;
            }
            if (key == "net") read_string(v, kp, c.net, errors);
            else if (key == "class") read_string(v, kp, c.class_name, errors);
            else if (key == "topology") read_string(v, kp, c.topology, errors);
            else if (key == "hub") read_string(v, kp, c.hub, errors);
            else if (key == "order") read_string_array(v, kp, c.order, errors);
            else if (key == "max_stub_mm") {
                double n = 0;
                if (read_double(v, kp, n, errors)) c.max_stub_mm = n;
            } else if (key == "delays") {
                if (v.kind != Kind::Array) {
                    push_err(errors, kp, "expected an array", &v);
                    continue;
                }
                for (const auto& entry : v.arr_val) {
                    const auto dp = index_path(kp, c.delays.size());
                    auto& d = c.delays.emplace_back();
                    if (entry.kind != Kind::Object) {
                        push_err(errors, dp, "expected a delay window", &entry);
                        continue;
                    }
                    bool has_min = false, has_max = false;
                    for (std::size_t j = 0; j < entry.obj_keys.size(); ++j) {
                        const auto& k = entry.obj_keys[j];
                        const auto& value = entry.obj_vals[j];
                        const auto field = join_path(dp, k);
                        if (k == "from") read_string(value, field, d.from, errors);
                        else if (k == "to") read_string(value, field, d.to, errors);
                        else if (k == "min_ps") has_min = read_double(value, field, d.min_ps, errors);
                        else if (k == "max_ps") has_max = read_double(value, field, d.max_ps, errors);
                        else push_unknown_key(errors, field, value, "delay field", k,
                                              {"from", "to", "min_ps", "max_ps"});
                    }
                    if (!has_min || !has_max) push_err(errors, dp, "specify min_ps and max_ps", &entry);
                }
            } else push_unknown_key(errors, kp, v, "constraint field", key,
                                    {"net", "class", "topology", "hub", "order", "max_stub_mm", "delays"});
        }
    }
}

void validate_pin_constraints(const RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    std::set<std::pair<std::string, std::string>> targets;
    for (std::size_t i = 0; i < plan.pin_constraints.size(); ++i) {
        const auto& c = plan.pin_constraints[i];
        const auto path = index_path("pin_constraints", i);
        const auto name = c.net.empty() ? "class " + c.class_name : "net " + c.net;
        auto reject = [&](const std::string& msg) { push_err(errors, path, name + ": " + msg); };
        if (c.net.empty() == c.class_name.empty()) reject("specify one net or class");
        if (!targets.emplace(c.net, c.class_name).second) reject("duplicate constraint");
        const std::set<std::string> pins(c.order.begin(), c.order.end());
        if (c.topology == "star") {
            if (c.hub.empty() || !pins.empty()) reject("a star requires a hub and no order");
        } else if (c.topology == "chain" || c.topology == "tee") {
            if (!c.hub.empty() || pins.size() != c.order.size() || pins.count("") || pins.size() < 2)
                reject("specify distinct pins in order and no hub");
            if (c.topology == "tee" && pins.size() != 3) reject("a tee requires a source and two loads");
        } else reject("specify chain, star or tee");
        if (c.max_stub_mm && (!std::isfinite(*c.max_stub_mm) || *c.max_stub_mm < 0))
            reject("max_stub_mm must be finite and non-negative");
        std::set<std::pair<std::string, std::string>> pairs;
        for (std::size_t j = 0; j < c.delays.size(); ++j) {
            const auto& d = c.delays[j];
            if (d.from.empty() || d.to.empty() || d.from == d.to ||
                (!pins.empty() && (!pins.count(d.from) || !pins.count(d.to))) ||
                !pairs.insert(std::minmax(d.from, d.to)).second ||
                !std::isfinite(d.min_ps) || !std::isfinite(d.max_ps) || d.min_ps < 0 || d.max_ps < d.min_ps)
                push_err(errors, index_path(path + ".delays", j), name + ": invalid or duplicate pin pair or delay window");
        }
    }
}

void parse_sense_taps(const JsonValue& array, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (array.kind != Kind::Array) {
        push_err(errors, "sense_taps", "expected an array", &array);
        return;
    }
    for (const auto& obj : array.arr_val) {
        const auto path = index_path("sense_taps", plan.sense_taps.size());
        auto& st = plan.sense_taps.emplace_back();
        if (obj.kind != Kind::Object) {
            push_err(errors, path, "expected a sense_tap object", &obj);
            continue;
        }
        for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
            const auto& key = obj.obj_keys[i];
            const auto& v = obj.obj_vals[i];
            const auto kp = join_path(path, key);
            if (key == "name") read_string(v, kp, st.name, errors);
            else if (key == "net") read_string(v, kp, st.net, errors);
            else if (key == "sense_pin") read_string(v, kp, st.sense_pin, errors);
            else if (key == "allowed_tap_pads") read_string_array(v, kp, st.allowed_tap_pads, errors);
            else if (key == "forbidden_shared_load_pads")
                read_string_array(v, kp, st.forbidden_shared_load_pads, errors);
            else if (key == "tap_radius_um") read_double(v, kp, st.tap_radius_um, errors);
            else if (key == "quiet_sense_nets") read_string_array(v, kp, st.quiet_sense_nets, errors);
            else if (key == "quiet_keep_away") {
                if (v.kind != Kind::Array) {
                    push_err(errors, kp, "expected an array", &v);
                    continue;
                }
                for (const auto& entry : v.arr_val) {
                    const auto qp = index_path(kp, st.quiet_keep_away.size());
                    auto& q = st.quiet_keep_away.emplace_back();
                    if (entry.kind != Kind::Object) {
                        push_err(errors, qp, "expected a quiet_keep_away object", &entry);
                        continue;
                    }
                    for (std::size_t j = 0; j < entry.obj_keys.size(); ++j) {
                        const auto& qk = entry.obj_keys[j];
                        const auto& qv = entry.obj_vals[j];
                        const auto field = join_path(qp, qk);
                        if (qk == "net") read_string(qv, field, q.net, errors);
                        else if (qk == "zone_name") read_string(qv, field, q.zone_name, errors);
                        else if (qk == "min_clearance_um") read_double(qv, field, q.min_clearance_um, errors);
                        else if (qk == "adjacent_layer_guard") read_bool(qv, field, q.adjacent_layer_guard, errors);
                        else if (qk == "all_layers_projection") read_bool(qv, field, q.all_layers_projection, errors);
                        else if (qk == "hard") read_bool(qv, field, q.hard, errors);
                        else if (qk == "soft_penalty") read_double(qv, field, q.soft_penalty, errors);
                        else push_unknown_key(errors, field, qv, "quiet_keep_away field", qk,
                                              {"net", "zone_name", "min_clearance_um", "adjacent_layer_guard",
                                               "all_layers_projection", "hard", "soft_penalty"});
                    }
                }
            } else {
                push_unknown_key(errors, kp, v, "sense_tap field", key,
                                 {"name", "net", "sense_pin", "allowed_tap_pads", "forbidden_shared_load_pads",
                                  "tap_radius_um", "quiet_sense_nets", "quiet_keep_away"});
            }
        }
    }
}

void parse_diff_channel_object(const JsonValue& obj, const std::string& path, DiffChannelSpec& ch,
                               std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (obj.kind != Kind::Object) {
        push_err(errors, path, "expected a channel object", &obj);
        return;
    }
    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const auto& k = obj.obj_keys[i];
        const auto& v = obj.obj_vals[i];
        const auto kp = join_path(path, k);
        if (k == "name") read_string(v, kp, ch.name, errors);
        else if (k == "net_class") read_string(v, kp, ch.net_class, errors);
        else if (k == "skew_budget_mm") read_opt_double(v, kp, ch.skew_budget_mm, errors);
        else if (k == "skew_budget_ps") read_opt_double(v, kp, ch.skew_budget_ps, errors);
        else if (k == "max_via_asymmetry") read_int(v, kp, ch.max_via_asymmetry, errors);
        else if (k == "max_stub_mm") read_double(v, kp, ch.max_stub_mm, errors);
        else if (k == "uncoupled_launch_limit_mm") read_double(v, kp, ch.uncoupled_launch_limit_mm, errors);
        else if (k == "target_impedance_ohm") read_opt_double(v, kp, ch.target_impedance_ohm, errors);
        else if (k == "impedance_tolerance_ohm") read_opt_double(v, kp, ch.impedance_tolerance_ohm, errors);
        else if (k == "coupled_width_um") read_opt_double(v, kp, ch.coupled_width_um, errors);
        else if (k == "coupled_gap_um") read_opt_double(v, kp, ch.coupled_gap_um, errors);
        else if (k == "gap_tolerance_um") read_double(v, kp, ch.gap_tolerance_um, errors);
        else if (k == "min_ref_coverage_pct") read_double(v, kp, ch.min_ref_coverage_pct, errors);
        else if (k == "allow_polarity_inversion") read_bool(v, kp, ch.allow_polarity_inversion, errors);
        else if (k == "source_package_delay_p_ps") read_opt_double(v, kp, ch.source_package_delay_p_ps, errors);
        else if (k == "source_package_delay_n_ps") read_opt_double(v, kp, ch.source_package_delay_n_ps, errors);
        else if (k == "load_package_delay_p_ps") read_opt_double(v, kp, ch.load_package_delay_p_ps, errors);
        else if (k == "load_package_delay_n_ps") read_opt_double(v, kp, ch.load_package_delay_n_ps, errors);
        else if (k == "legs") {
            if (v.kind != Kind::Array) {
                push_err(errors, kp, "expected an array of legs", &v);
                continue;
            }
            for (const auto& lv : v.arr_val) {
                const auto lp = index_path(kp, ch.legs.size());
                auto& leg = ch.legs.emplace_back();
                if (lv.kind != Kind::Object) {
                    push_err(errors, lp, "expected a leg object", &lv);
                    continue;
                }
                for (std::size_t j = 0; j < lv.obj_keys.size(); ++j) {
                    const auto& lk = lv.obj_keys[j];
                    const auto& lval = lv.obj_vals[j];
                    const auto lkp = join_path(lp, lk);
                    if (lk == "id") read_string(lval, lkp, leg.id, errors);
                    else if (lk == "net_p") read_string(lval, lkp, leg.net_p, errors);
                    else if (lk == "net_n") read_string(lval, lkp, leg.net_n, errors);
                    else if (lk == "source_p") read_string(lval, lkp, leg.source_p, errors);
                    else if (lk == "load_p") read_string(lval, lkp, leg.load_p, errors);
                    else if (lk == "source_n") read_string(lval, lkp, leg.source_n, errors);
                    else if (lk == "load_n") read_string(lval, lkp, leg.load_n, errors);
                    else if (lk == "esd_pads_p") read_string_array(lval, lkp, leg.esd_pads_p, errors);
                    else if (lk == "esd_pads_n") read_string_array(lval, lkp, leg.esd_pads_n, errors);
                    else push_unknown_key(errors, lkp, lval, "channel leg field", lk,
                                          {"id", "net_p", "net_n", "source_p", "load_p", "source_n", "load_n",
                                           "esd_pads_p", "esd_pads_n"});
                }
            }
        } else if (k == "series_components") {
            if (v.kind != Kind::Array) {
                push_err(errors, kp, "expected an array of series components", &v);
                continue;
            }
            for (const auto& sv : v.arr_val) {
                const auto sp = index_path(kp, ch.series_components.size());
                auto& sc = ch.series_components.emplace_back();
                if (sv.kind != Kind::Object) {
                    push_err(errors, sp, "expected a series component object", &sv);
                    continue;
                }
                for (std::size_t j = 0; j < sv.obj_keys.size(); ++j) {
                    const auto& sk = sv.obj_keys[j];
                    const auto& sval = sv.obj_vals[j];
                    const auto skp = join_path(sp, sk);
                    if (sk == "id") read_string(sval, skp, sc.id, errors);
                    else if (sk == "kind") read_string(sval, skp, sc.kind, errors);
                    else if (sk == "p_in") read_string(sval, skp, sc.p_in, errors);
                    else if (sk == "p_out") read_string(sval, skp, sc.p_out, errors);
                    else if (sk == "n_in") read_string(sval, skp, sc.n_in, errors);
                    else if (sk == "n_out") read_string(sval, skp, sc.n_out, errors);
                    else if (sk == "package_delay_p_ps") read_opt_double(sval, skp, sc.package_delay_p_ps, errors);
                    else if (sk == "package_delay_n_ps") read_opt_double(sval, skp, sc.package_delay_n_ps, errors);
                    else push_unknown_key(errors, skp, sval, "series component field", sk,
                                          {"id", "kind", "p_in", "p_out", "n_in", "n_out",
                                           "package_delay_p_ps", "package_delay_n_ps"});
                }
            }
        } else if (k == "mux_states") {
            if (v.kind != Kind::Array) {
                push_err(errors, kp, "expected an array of mux states", &v);
                continue;
            }
            for (const auto& mv : v.arr_val) {
                const auto mp = index_path(kp, ch.mux_states.size());
                auto& ms = ch.mux_states.emplace_back();
                if (mv.kind != Kind::Object) {
                    push_err(errors, mp, "expected a mux state object", &mv);
                    continue;
                }
                for (std::size_t j = 0; j < mv.obj_keys.size(); ++j) {
                    const auto& mk = mv.obj_keys[j];
                    const auto& mval = mv.obj_vals[j];
                    const auto mkp = join_path(mp, mk);
                    if (mk == "state") read_string(mval, mkp, ms.state, errors);
                    else if (mk == "leg_ids") read_string_array(mval, mkp, ms.leg_ids, errors);
                    else if (mk == "mux_mappings") {
                        if (mval.kind != Kind::Array) {
                            push_err(errors, mkp, "expected an array of mux mappings", &mval);
                            continue;
                        }
                        for (const auto& bv : mval.arr_val) {
                            const auto bp = index_path(mkp, ms.mux_mappings.size());
                            auto& mm = ms.mux_mappings.emplace_back();
                            if (bv.kind != Kind::Object) {
                                push_err(errors, bp, "expected a mux mapping object", &bv);
                                continue;
                            }
                            for (std::size_t r = 0; r < bv.obj_keys.size(); ++r) {
                                const auto& bk = bv.obj_keys[r];
                                const auto& bval = bv.obj_vals[r];
                                const auto bkp = join_path(bp, bk);
                                if (bk == "ref") read_string(bval, bkp, mm.ref, errors);
                                else if (bk == "p_in") read_string(bval, bkp, mm.p_in, errors);
                                else if (bk == "p_out") read_string(bval, bkp, mm.p_out, errors);
                                else if (bk == "n_in") read_string(bval, bkp, mm.n_in, errors);
                                else if (bk == "n_out") read_string(bval, bkp, mm.n_out, errors);
                                else if (bk == "polarity_inverted") read_bool(bval, bkp, mm.polarity_inverted, errors);
                                else if (bk == "package_delay_p_ps") read_opt_double(bval, bkp, mm.package_delay_p_ps, errors);
                                else if (bk == "package_delay_n_ps") read_opt_double(bval, bkp, mm.package_delay_n_ps, errors);
                                else push_unknown_key(errors, bkp, bval, "mux mapping field", bk,
                                                      {"ref", "p_in", "p_out", "n_in", "n_out", "polarity_inverted",
                                                       "package_delay_p_ps", "package_delay_n_ps"});
                            }
                        }
                    } else push_unknown_key(errors, mkp, mval, "mux state field", mk,
                                            {"state", "leg_ids", "mux_mappings"});
                }
            }
        } else {
            push_unknown_key(errors, kp, v, "channel field", k,
                             {"name", "net_class", "skew_budget_mm", "skew_budget_ps", "max_via_asymmetry",
                              "max_stub_mm", "uncoupled_launch_limit_mm", "target_impedance_ohm",
                              "impedance_tolerance_ohm", "coupled_width_um", "coupled_gap_um", "gap_tolerance_um",
                              "min_ref_coverage_pct", "allow_polarity_inversion", "source_package_delay_p_ps",
                              "source_package_delay_n_ps", "load_package_delay_p_ps", "load_package_delay_n_ps",
                              "legs", "series_components", "mux_states"});
        }
    }
}

void parse_channels(const JsonValue& array, std::vector<DiffChannelSpec>& out,
                    std::vector<PlanValidationError>& errors) {
    if (array.kind != JsonValue::Kind::Array) {
        push_err(errors, "channels", "expected an array", &array);
        return;
    }
    for (const auto& obj : array.arr_val) {
        const auto path = index_path("channels", out.size());
        auto& ch = out.emplace_back();
        parse_diff_channel_object(obj, path, ch, errors);
    }
}

void validate_channels(const std::vector<DiffChannelSpec>& channels, std::vector<PlanValidationError>& errors) {
    auto valid_pin = [](const std::string& s) {
        if (s.empty()) return false;
        std::size_t pos = s.find('.');
        if (pos == std::string::npos) pos = s.find(':');
        if (pos == std::string::npos) pos = s.rfind('-');
        return pos != std::string::npos && pos > 0 && pos + 1 < s.size();
    };
    std::set<std::string> channel_names;
    for (std::size_t i = 0; i < channels.size(); ++i) {
        const auto& ch = channels[i];
        const auto path = index_path("channels", i);
        if (ch.name.empty()) {
            push_err(errors, join_path(path, "name"), "channel name must not be empty");
        } else if (!channel_names.insert(ch.name).second) {
            push_err(errors, join_path(path, "name"), "duplicate channel name '" + ch.name + "'");
        }
        if (ch.skew_budget_mm && (!std::isfinite(*ch.skew_budget_mm) || *ch.skew_budget_mm < 0.0))
            push_err(errors, join_path(path, "skew_budget_mm"), "skew_budget_mm must be finite and >= 0");
        if (ch.skew_budget_ps && (!std::isfinite(*ch.skew_budget_ps) || *ch.skew_budget_ps < 0.0))
            push_err(errors, join_path(path, "skew_budget_ps"), "skew_budget_ps must be finite and >= 0");
        if (ch.max_via_asymmetry < 0)
            push_err(errors, join_path(path, "max_via_asymmetry"), "max_via_asymmetry must be >= 0");
        if (!std::isfinite(ch.max_stub_mm) || ch.max_stub_mm < 0.0)
            push_err(errors, join_path(path, "max_stub_mm"), "max_stub_mm must be finite and >= 0");
        if (!std::isfinite(ch.uncoupled_launch_limit_mm) || ch.uncoupled_launch_limit_mm < 0.0)
            push_err(errors, join_path(path, "uncoupled_launch_limit_mm"),
                     "uncoupled_launch_limit_mm must be finite and >= 0");
        if (ch.target_impedance_ohm && (!std::isfinite(*ch.target_impedance_ohm) || *ch.target_impedance_ohm <= 0.0))
            push_err(errors, join_path(path, "target_impedance_ohm"), "target_impedance_ohm must be finite and > 0");
        if (ch.impedance_tolerance_ohm &&
            (!std::isfinite(*ch.impedance_tolerance_ohm) || *ch.impedance_tolerance_ohm <= 0.0))
            push_err(errors, join_path(path, "impedance_tolerance_ohm"),
                     "impedance_tolerance_ohm must be finite and > 0");
        if (ch.coupled_width_um && (!std::isfinite(*ch.coupled_width_um) || *ch.coupled_width_um <= 0.0))
            push_err(errors, join_path(path, "coupled_width_um"), "coupled_width_um must be finite and > 0");
        if (ch.coupled_gap_um && (!std::isfinite(*ch.coupled_gap_um) || *ch.coupled_gap_um <= 0.0))
            push_err(errors, join_path(path, "coupled_gap_um"), "coupled_gap_um must be finite and > 0");
        if (!std::isfinite(ch.gap_tolerance_um) || ch.gap_tolerance_um <= 0.0)
            push_err(errors, join_path(path, "gap_tolerance_um"), "gap_tolerance_um must be finite and > 0");
        if (!std::isfinite(ch.min_ref_coverage_pct) || ch.min_ref_coverage_pct < 0.0 ||
            ch.min_ref_coverage_pct > 100.0)
            push_err(errors, join_path(path, "min_ref_coverage_pct"), "min_ref_coverage_pct must be in [0, 100]");
        if (ch.legs.empty()) {
            push_err(errors, join_path(path, "legs"), "channel must define at least one leg");
            continue;
        }
        std::set<std::string> leg_ids;
        for (std::size_t li = 0; li < ch.legs.size(); ++li) {
            const auto& l = ch.legs[li];
            const auto lp = index_path(join_path(path, "legs"), li);
            if (l.id.empty()) push_err(errors, join_path(lp, "id"), "leg id must not be empty");
            else if (!leg_ids.insert(l.id).second)
                push_err(errors, join_path(lp, "id"), "duplicate leg id '" + l.id + "'");
            if (!valid_pin(l.source_p)) push_err(errors, join_path(lp, "source_p"), "invalid pin reference");
            if (!valid_pin(l.load_p)) push_err(errors, join_path(lp, "load_p"), "invalid pin reference");
            if (!valid_pin(l.source_n)) push_err(errors, join_path(lp, "source_n"), "invalid pin reference");
            if (!valid_pin(l.load_n)) push_err(errors, join_path(lp, "load_n"), "invalid pin reference");
        }
        for (std::size_t si = 0; si < ch.series_components.size(); ++si) {
            const auto& sc = ch.series_components[si];
            const auto sp = index_path(join_path(path, "series_components"), si);
            if (sc.kind != "series_passive" && sc.kind != "common_mode_choke" && sc.kind != "esd_inline") {
                push_err(errors, join_path(sp, "kind"),
                         "expected series_passive, common_mode_choke or esd_inline");
            }
            if (!valid_pin(sc.p_in) || !valid_pin(sc.p_out) || !valid_pin(sc.n_in) || !valid_pin(sc.n_out)) {
                push_err(errors, sp, "series component requires valid p_in, p_out, n_in and n_out pins");
            }
        }
        std::set<std::string> state_names;
        for (std::size_t mi = 0; mi < ch.mux_states.size(); ++mi) {
            const auto& ms = ch.mux_states[mi];
            const auto mp = index_path(join_path(path, "mux_states"), mi);
            if (ms.state.empty()) push_err(errors, join_path(mp, "state"), "mux state name must not be empty");
            else if (!state_names.insert(ms.state).second)
                push_err(errors, join_path(mp, "state"), "duplicate mux state '" + ms.state + "'");
            if (ms.leg_ids.empty()) push_err(errors, join_path(mp, "leg_ids"), "mux state requires at least one leg");
            for (const auto& lid : ms.leg_ids) {
                if (!leg_ids.count(lid)) {
                    push_err(errors, join_path(mp, "leg_ids"), "unknown leg id '" + lid + "'");
                }
            }
            for (std::size_t bi = 0; bi < ms.mux_mappings.size(); ++bi) {
                const auto& mm = ms.mux_mappings[bi];
                const auto bp = index_path(join_path(mp, "mux_mappings"), bi);
                if (!valid_pin(mm.p_in) || !valid_pin(mm.p_out) || !valid_pin(mm.n_in) || !valid_pin(mm.n_out)) {
                    push_err(errors, bp, "mux mapping requires valid p_in, p_out, n_in and n_out pins");
                }
            }
        }
    }
}

void parse_zone_families(const JsonValue& array, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (array.kind != Kind::Array) {
        push_err(errors, "zone_families", "expected an array", &array);
        return;
    }
    for (const auto& fobj : array.arr_val) {
        const auto fpath = index_path("zone_families", plan.zone_families.size());
        auto& fam = plan.zone_families.emplace_back();
        if (fobj.kind != Kind::Object) {
            push_err(errors, fpath, "expected a zone family object", &fobj);
            continue;
        }
        for (std::size_t fi = 0; fi < fobj.obj_keys.size(); ++fi) {
            const auto& fk = fobj.obj_keys[fi];
            const auto& fv = fobj.obj_vals[fi];
            const auto fkp = join_path(fpath, fk);
            if (fk == "id") {
                read_string(fv, fkp, fam.id, errors);
            } else if (fk == "emit_multilayer") {
                read_bool(fv, fkp, fam.emit_multilayer, errors);
            } else if (fk == "default_min_neck_um") {
                read_double(fv, fkp, fam.default_min_neck_um, errors);
            } else if (fk == "members") {
                if (fv.kind != Kind::Array) {
                    push_err(errors, fkp, "expected an array of zone family members", &fv);
                    continue;
                }
                for (const auto& mobj : fv.arr_val) {
                    const auto mpath = index_path(fkp, fam.members.size());
                    auto& mem = fam.members.emplace_back();
                    if (mobj.kind != Kind::Object) {
                        push_err(errors, mpath, "expected a zone family member object", &mobj);
                        continue;
                    }
                    for (std::size_t mi = 0; mi < mobj.obj_keys.size(); ++mi) {
                        const auto& mk = mobj.obj_keys[mi];
                        const auto& mv = mobj.obj_vals[mi];
                        const auto mkp = join_path(mpath, mk);
                        if (mk == "name") {
                            read_string(mv, mkp, mem.name, errors);
                        } else if (mk == "net") {
                            read_string(mv, mkp, mem.net, errors);
                        } else if (mk == "role") {
                            std::string role_s;
                            if (read_string(mv, mkp, role_s, errors)) {
                                if (auto parsed_role = parse_power_stage_role(role_s)) {
                                    mem.role = *parsed_role;
                                } else {
                                    push_err(errors, mkp, "unknown power-stage role '" + role_s + "'", &mv);
                                }
                            }
                        } else if (mk == "layers") {
                            read_string_array(mv, mkp, mem.layers, errors);
                        } else if (mk == "required_pads") {
                            read_string_array(mv, mkp, mem.required_pads, errors);
                        } else if (mk == "connect_pads") {
                            read_string(mv, mkp, mem.connect_pads_mode, errors);
                        } else if (mk == "priority") {
                            read_int(mv, mkp, mem.priority, errors);
                        } else if (mk == "clearance_um") {
                            read_double(mv, mkp, mem.clearance_um, errors);
                        } else if (mk == "min_thickness_um") {
                            read_double(mv, mkp, mem.min_thickness_um, errors);
                        } else if (mk == "min_neck_um") {
                            read_double(mv, mkp, mem.min_neck_um, errors);
                        } else if (mk == "pad_margin_um") {
                            read_double(mv, mkp, mem.pad_margin_um, errors);
                        } else if (mk == "whole_board") {
                            read_bool(mv, mkp, mem.whole_board, errors);
                        } else if (mk == "max_load_vias") {
                            int v_lim = 0;
                            if (read_int(mv, mkp, v_lim, errors)) mem.max_load_vias = v_lim;
                        } else if (mk == "parallel_transfer") {
                            if (mv.kind != Kind::Object) {
                                push_err(errors, mkp, "expected a parallel_transfer object", &mv);
                                continue;
                            }
                            ParallelTransferSpec pt;
                            for (std::size_t pi = 0; pi < mv.obj_keys.size(); ++pi) {
                                const auto& pk = mv.obj_keys[pi];
                                const auto& pv = mv.obj_vals[pi];
                                const auto pkp = join_path(mkp, pk);
                                if (pk == "target_zone_name") read_string(pv, pkp, pt.target_zone_name, errors);
                                else if (pk == "target_layers") read_string_array(pv, pkp, pt.target_layers, errors);
                                else if (pk == "anchor_pad") read_string(pv, pkp, pt.anchor_pad, errors);
                                else if (pk == "declared_current_a") read_double(pv, pkp, pt.declared_current_a, errors);
                                else if (pk == "temp_rise_c") read_double(pv, pkp, pt.temp_rise_c, errors);
                                else if (pk == "via_diameter_um") read_double(pv, pkp, pt.via_diameter_um, errors);
                                else if (pk == "via_drill_um") read_double(pv, pkp, pt.via_drill_um, errors);
                                else if (pk == "via_plating_um") read_double(pv, pkp, pt.via_plating_um, errors);
                                else if (pk == "via_pitch_um") read_double(pv, pkp, pt.via_pitch_um, errors);
                                else if (pk == "min_vias") read_int(pv, pkp, pt.min_vias, errors);
                                else if (pk == "parallel_sharing_factor") read_double(pv, pkp, pt.parallel_sharing_factor, errors);
                                else push_unknown_key(errors, pkp, pv, "parallel_transfer field", pk,
                                                      {"target_zone_name", "target_layers", "anchor_pad",
                                                       "declared_current_a", "temp_rise_c", "via_diameter_um",
                                                       "via_drill_um", "via_plating_um", "via_pitch_um", "min_vias",
                                                       "parallel_sharing_factor"});
                            }
                            mem.parallel_transfer = std::move(pt);
                        } else {
                            push_unknown_key(errors, mkp, mv, "zone family member field", mk,
                                             {"name", "net", "role", "layers", "required_pads", "connect_pads",
                                              "priority", "clearance_um", "min_thickness_um", "min_neck_um",
                                              "pad_margin_um", "whole_board", "max_load_vias", "parallel_transfer"});
                        }
                    }
                }
            } else {
                push_unknown_key(errors, fkp, fv, "zone family field", fk,
                                 {"id", "emit_multilayer", "default_min_neck_um", "members"});
            }
        }
    }
}

// A list of string pairs, such as [["1", "15"]].
void parse_string_pairs(const JsonValue& array, const std::string& path,
                        std::vector<std::pair<std::string, std::string>>& out, std::vector<PlanValidationError>& errors) {
    if (array.kind != JsonValue::Kind::Array) {
        push_err(errors, path, "expected an array of pairs", &array);
        return;
    }
    for (std::size_t i = 0; i < array.arr_val.size(); ++i) {
        const JsonValue& v = array.arr_val[i];
        std::vector<std::string> names;
        if (!read_string_array(v, index_path(path, i), names, errors)) continue;
        if (names.size() == 2) out.emplace_back(names[0], names[1]);
        else push_err(errors, index_path(path, i), "expected two names", &v);
    }
}

// Call `read(key, value, key path)` for each field. It returns false for an unknown key.
template <typename Read>
void parse_object_array(const JsonValue& array, const std::string& path, std::string_view what,
                        std::initializer_list<std::string_view> keys, std::vector<PlanValidationError>& errors,
                        Read read) {
    if (array.kind != JsonValue::Kind::Array) {
        push_err(errors, path, "expected an array", &array);
        return;
    }
    for (std::size_t i = 0; i < array.arr_val.size(); ++i) {
        const JsonValue& obj = array.arr_val[i];
        const auto item_path = index_path(path, i);
        if (obj.kind != JsonValue::Kind::Object) {
            push_err(errors, item_path, "expected a " + std::string(what) + " object", &obj);
            continue;
        }
        const auto field = read();
        for (std::size_t k = 0; k < obj.obj_keys.size(); ++k) {
            const auto kp = join_path(item_path, obj.obj_keys[k]);
            if (!field(obj.obj_keys[k], obj.obj_vals[k], kp))
                push_unknown_key(errors, kp, obj.obj_vals[k], std::string(what) + " field", obj.obj_keys[k], keys);
        }
    }
}

void parse_protection_checks(const JsonValue& array, std::vector<ProtectionCheckSpec>& out,
                             std::vector<PlanValidationError>& errors) {
    const auto read_switches = [&](const JsonValue& v, const std::string& path, std::vector<ProtectionSwitchSpec>& to) {
        parse_object_array(v, path, "protection switch", {"ref", "pairs", "source"}, errors, [&] {
            to.emplace_back();
            return [&](const std::string& key, const JsonValue& value, const std::string& kp) {
                if (key == "ref") read_string(value, kp, to.back().ref, errors);
                else if (key == "pairs") parse_string_pairs(value, kp, to.back().pairs, errors);
                else if (key == "source") read_string(value, kp, to.back().source, errors);
                else return false;
                return true;
            };
        });
    };
    const auto read_parts = [&](const JsonValue& v, const std::string& path, std::vector<ProtectionPartSpec>& to) {
        parse_object_array(v, path, "protection part", {"ref", "kind", "pairs", "source"}, errors, [&] {
            to.emplace_back();
            return [&](const std::string& key, const JsonValue& value, const std::string& kp) {
                if (key == "ref") read_string(value, kp, to.back().ref, errors);
                else if (key == "kind") read_string(value, kp, to.back().kind, errors);
                else if (key == "pairs") parse_string_pairs(value, kp, to.back().pairs, errors);
                else if (key == "source") read_string(value, kp, to.back().source, errors);
                else return false;
                return true;
            };
        });
    };
    const auto read_states = [&](const JsonValue& v, const std::string& path, std::vector<ProtectionStateSpec>& to) {
        parse_object_array(v, path, "protection state", {"state", "exposed", "protected", "switches", "required"}, errors, [&] {
            to.emplace_back();
            return [&](const std::string& key, const JsonValue& value, const std::string& kp) {
                if (key == "state") read_string(value, kp, to.back().state, errors);
                else if (key == "exposed") read_string_array(value, kp, to.back().exposed, errors);
                else if (key == "protected") read_string_array(value, kp, to.back().protected_pins, errors);
                else if (key == "switches") read_switches(value, kp, to.back().switches);
                else if (key == "required") parse_string_pairs(value, kp, to.back().required, errors);
                else return false;
                return true;
            };
        });
    };
    parse_object_array(array, "protection_checks", "protection check", {"name", "source", "parts", "states"}, errors, [&] {
        out.emplace_back();
        return [&](const std::string& key, const JsonValue& value, const std::string& kp) {
            if (key == "name") read_string(value, kp, out.back().name, errors);
            else if (key == "source") read_string(value, kp, out.back().source, errors);
            else if (key == "parts") read_parts(value, kp, out.back().parts);
            else if (key == "states") read_states(value, kp, out.back().states);
            else return false;
            return true;
        };
    });
}

void parse_rail_voltages(const JsonValue& obj, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    if (obj.kind != JsonValue::Kind::Object) {
        push_err(errors, "rail_voltages", "expected an object mapping net names to voltage records", &obj);
        return;
    }
    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const std::string& net = obj.obj_keys[i];
        const JsonValue& val = obj.obj_vals[i];
        const std::string np = join_path("rail_voltages", net);
        if (net.empty()) {
            push_err(errors, "rail_voltages", "net name must not be empty", &val);
            continue;
        }
        if (val.kind != JsonValue::Kind::Object) {
            push_err(errors, np, "expected an object with voltage_v and optional source", &val);
            continue;
        }
        PassiveRailVoltage rv;
        bool has_v = false;
        for (std::size_t j = 0; j < val.obj_keys.size(); ++j) {
            const std::string& k = val.obj_keys[j];
            const JsonValue& fv = val.obj_vals[j];
            const std::string fp = join_path(np, k);
            if (k == "voltage_v") has_v = read_double(fv, fp, rv.voltage_v, errors);
            else if (k == "source") read_string(fv, fp, rv.source, errors);
            else push_unknown_key(errors, fp, fv, "rail_voltages field", k, {"voltage_v", "source"});
        }
        if (!has_v) push_err(errors, np, "missing required field 'voltage_v'", &val);
        plan.rail_voltages[net] = std::move(rv);
    }
}

void parse_passive_margins(const JsonValue& obj, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    if (obj.kind != JsonValue::Kind::Object) {
        push_err(errors, "passive_margins", "expected an object with per-class margin factors", &obj);
        return;
    }
    PassiveMarginPlanConfig cfg;
    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const std::string& k = obj.obj_keys[i];
        const JsonValue& v = obj.obj_vals[i];
        const std::string kp = join_path("passive_margins", k);
        double d = 0.0;
        if (k == "capacitor_voltage_margin") {
            if (read_double(v, kp, d, errors)) cfg.capacitor_voltage_margin = d;
        } else if (k == "resistor_power_margin") {
            if (read_double(v, kp, d, errors)) cfg.resistor_power_margin = d;
        } else if (k == "inductor_current_margin") {
            if (read_double(v, kp, d, errors)) cfg.inductor_current_margin = d;
        } else {
            push_unknown_key(errors, kp, v, "passive_margins field", k,
                             {"capacitor_voltage_margin", "resistor_power_margin", "inductor_current_margin"});
        }
    }
    plan.passive_margins = cfg;
}

void validate_passive_plan_fields(const RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    for (const auto& [net, rv] : plan.rail_voltages) {
        const std::string np = join_path("rail_voltages", net);
        if (net.empty()) push_err(errors, "rail_voltages", "net name must not be empty");
        if (!std::isfinite(rv.voltage_v)) {
            push_err(errors, join_path(np, "voltage_v"), "voltage_v must be finite");
        }
    }
    if (plan.passive_margins) {
        const auto check = [&](const std::optional<double>& m, const char* name) {
            if (m && (!std::isfinite(*m) || *m < 1.0)) {
                push_err(errors, join_path("passive_margins", name),
                         std::string(name) + " must be finite and >= 1.0");
            }
        };
        check(plan.passive_margins->capacitor_voltage_margin, "capacitor_voltage_margin");
        check(plan.passive_margins->resistor_power_margin, "resistor_power_margin");
        check(plan.passive_margins->inductor_current_margin, "inductor_current_margin");
    }
}

void parse_pdn_rails(const JsonValue& arr, std::vector<PdnRailTargetSpec>& out,
                     std::vector<PlanValidationError>& errors) {
    if (arr.kind != JsonValue::Kind::Array) {
        push_err(errors, "pdn_rails", "expected an array of PDN rail objects", &arr);
        return;
    }
    for (std::size_t i = 0; i < arr.arr_val.size(); ++i) {
        const JsonValue& item = arr.arr_val[i];
        const std::string ip = index_path("pdn_rails", i);
        if (item.kind != JsonValue::Kind::Object) {
            push_err(errors, ip, "expected a PDN rail object", &item);
            continue;
        }
        PdnRailTargetSpec spec;
        bool has_net = false;
        for (std::size_t j = 0; j < item.obj_keys.size(); ++j) {
            const std::string& k = item.obj_keys[j];
            const JsonValue& v = item.obj_vals[j];
            const std::string fp = join_path(ip, k);
            double d = 0.0;
            if (k == "net") {
                has_net = read_string(v, fp, spec.net_name, errors);
            } else if (k == "voltage_v") {
                if (read_double(v, fp, d, errors)) spec.voltage_v = d;
            } else if (k == "ripple_fraction") {
                if (read_double(v, fp, d, errors)) spec.ripple_fraction = d;
            } else if (k == "current_step_a") {
                if (read_double(v, fp, d, errors)) spec.current_step_a = d;
            } else if (k == "vrm_r_ohm") {
                if (read_double(v, fp, d, errors)) spec.vrm_r_ohm = d;
            } else if (k == "vrm_l_nh") {
                if (read_double(v, fp, d, errors)) spec.vrm_l_h = d * 1e-9;
            } else {
                push_unknown_key(errors, fp, v, "pdn_rails field", k,
                                 {"net", "voltage_v", "ripple_fraction", "current_step_a", "vrm_r_ohm", "vrm_l_nh"});
            }
        }
        if (!has_net || spec.net_name.empty()) {
            push_err(errors, join_path(ip, "net"), "missing required non-empty field 'net'", &item);
        }
        out.push_back(std::move(spec));
    }
}

void validate_pdn_rails(const std::vector<PdnRailTargetSpec>& rails, std::vector<PlanValidationError>& errors) {
    for (std::size_t i = 0; i < rails.size(); ++i) {
        const auto& r = rails[i];
        const std::string ip = index_path("pdn_rails", i);
        if (r.net_name.empty()) push_err(errors, join_path(ip, "net"), "net must not be empty");
        if (r.voltage_v && (!std::isfinite(*r.voltage_v) || *r.voltage_v <= 0.0)) {
            push_err(errors, join_path(ip, "voltage_v"), "voltage_v must be finite and > 0");
        }
        if (r.ripple_fraction &&
            (!std::isfinite(*r.ripple_fraction) || *r.ripple_fraction <= 0.0 || *r.ripple_fraction >= 1.0)) {
            push_err(errors, join_path(ip, "ripple_fraction"), "ripple_fraction must be in (0, 1)");
        }
        if (r.current_step_a && (!std::isfinite(*r.current_step_a) || *r.current_step_a <= 0.0)) {
            push_err(errors, join_path(ip, "current_step_a"), "current_step_a must be finite and > 0");
        }
        if (r.vrm_r_ohm && (!std::isfinite(*r.vrm_r_ohm) || *r.vrm_r_ohm < 0.0)) {
            push_err(errors, join_path(ip, "vrm_r_ohm"), "vrm_r_ohm must be finite and >= 0");
        }
        if (r.vrm_l_h && (!std::isfinite(*r.vrm_l_h) || *r.vrm_l_h < 0.0)) {
            push_err(errors, join_path(ip, "vrm_l_nh"), "vrm_l_nh must be finite and >= 0");
        }
    }
}

void parse_pad_vias(const JsonValue& obj, std::optional<PadViaArrayConfig>& out,
                    std::vector<PlanValidationError>& errors) {
    if (obj.kind != JsonValue::Kind::Object) {
        push_err(errors, "pad_vias", "expected an object", &obj);
        return;
    }
    PadViaArrayConfig cfg;
    cfg.enabled = true;  // Explicit top-level "pad_vias" object defaults to enabled unless set false.
    const auto parse_rule = [&](const JsonValue& arr, const std::string& path) {
        parse_object_array(
            arr, path, "pad_vias rule",
            {"net", "ref", "pin", "enabled", "min_short_side_mm", "pitch_mm", "via_diameter_mm",
             "drill_mm", "plating_um", "edge_inset_mm", "span", "vippo_mode", "copper_filled_vippo",
             "target_current_a", "delta_t_c", "ambient_c", "target_layers"},
            errors, [&] {
                cfg.rules.emplace_back();
                return [&](const std::string& key, const JsonValue& val, const std::string& kp) {
                    auto& r = cfg.rules.back();
                    double dv = 0.0;
                    bool bv = false;
                    std::string sv;
                    if (key == "net") read_string(val, kp, r.net, errors);
                    else if (key == "ref") read_string(val, kp, r.ref, errors);
                    else if (key == "pin") read_string(val, kp, r.pin, errors);
                    else if (key == "enabled") read_bool(val, kp, r.enabled, errors);
                    else if (key == "min_short_side_mm") {
                        if (read_double(val, kp, dv, errors)) r.min_short_side_mm = dv;
                    } else if (key == "pitch_mm") {
                        if (read_double(val, kp, dv, errors)) r.pitch_mm = dv;
                    } else if (key == "via_diameter_mm") {
                        if (read_double(val, kp, dv, errors)) r.via_diameter_mm = dv;
                    } else if (key == "drill_mm") {
                        if (read_double(val, kp, dv, errors)) r.drill_mm = dv;
                    } else if (key == "plating_um") {
                        if (read_double(val, kp, dv, errors)) r.plating_um = dv;
                    } else if (key == "edge_inset_mm") {
                        if (read_double(val, kp, dv, errors)) r.edge_inset_mm = dv;
                    } else if (key == "span") {
                        if (read_string(val, kp, sv, errors)) r.span = sv;
                    } else if (key == "vippo_mode") {
                        if (read_string(val, kp, sv, errors)) {
                            if (const auto m = parse_vippo_mode(sv)) r.vippo_mode = *m;
                            else push_err(errors, kp,
                                          "invalid vippo_mode '" + sv +
                                              "' (expected 'open_hole_disclosed' or 'filled_and_capped_vippo')",
                                          &val);
                        }
                    } else if (key == "copper_filled_vippo") {
                        if (read_bool(val, kp, bv, errors)) r.copper_filled_vippo = bv;
                    } else if (key == "target_current_a") {
                        if (read_double(val, kp, dv, errors)) r.target_current_a = dv;
                    } else if (key == "delta_t_c") {
                        if (read_double(val, kp, dv, errors)) r.delta_t_c = dv;
                    } else if (key == "ambient_c") {
                        if (read_double(val, kp, dv, errors)) r.ambient_c = dv;
                    } else if (key == "target_layers") {
                        read_string_array(val, kp, r.target_layers, errors);
                    } else {
                        return false;
                    }
                    return true;
                };
            });
    };

    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const std::string& k = obj.obj_keys[i];
        const JsonValue& v = obj.obj_vals[i];
        const std::string kp = join_path("pad_vias", k);
        std::string sv;
        if (k == "enabled") read_bool(v, kp, cfg.enabled, errors);
        else if (k == "min_short_side_mm") read_double(v, kp, cfg.min_short_side_mm, errors);
        else if (k == "pitch_mm") read_double(v, kp, cfg.pitch_mm, errors);
        else if (k == "via_diameter_mm") read_double(v, kp, cfg.via_diameter_mm, errors);
        else if (k == "drill_mm") read_double(v, kp, cfg.drill_mm, errors);
        else if (k == "plating_um") read_double(v, kp, cfg.plating_um, errors);
        else if (k == "edge_inset_mm") read_double(v, kp, cfg.edge_inset_mm, errors);
        else if (k == "span") read_string(v, kp, cfg.span, errors);
        else if (k == "vippo_mode") {
            if (read_string(v, kp, sv, errors)) {
                if (const auto m = parse_vippo_mode(sv)) cfg.vippo_mode = *m;
                else push_err(errors, kp,
                              "invalid vippo_mode '" + sv +
                                  "' (expected 'open_hole_disclosed' or 'filled_and_capped_vippo')",
                              &v);
            }
        } else if (k == "copper_filled_vippo") read_bool(v, kp, cfg.copper_filled_vippo, errors);
        else if (k == "delta_t_c") read_double(v, kp, cfg.delta_t_c, errors);
        else if (k == "ambient_c") read_double(v, kp, cfg.ambient_c, errors);
        else if (k == "parallel_sharing_factor") read_double(v, kp, cfg.parallel_sharing_factor, errors);
        else if (k == "require_target_plane") read_bool(v, kp, cfg.require_target_plane, errors);
        else if (k == "include_plane_nets") read_bool(v, kp, cfg.include_plane_nets, errors);
        else if (k == "nets") read_string_array(v, kp, cfg.nets, errors);
        else if (k == "rules") parse_rule(v, kp);
        else push_unknown_key(
            errors, kp, v, "pad_vias field", k,
            {"enabled", "min_short_side_mm", "pitch_mm", "via_diameter_mm", "drill_mm", "plating_um",
             "edge_inset_mm", "span", "vippo_mode", "copper_filled_vippo", "delta_t_c", "ambient_c",
             "parallel_sharing_factor", "require_target_plane", "include_plane_nets", "nets", "rules"});
    }
    out = std::move(cfg);
}

void validate_pad_vias(const std::optional<PadViaArrayConfig>& opt, std::vector<PlanValidationError>& errors) {
    if (!opt) return;
    const PadViaArrayConfig& cfg = *opt;
    auto check_pos = [&](const std::string& path, double v, double lo, double hi) {
        if (!std::isfinite(v) || v < lo || v > hi) {
            push_err(errors, path, "must be finite and in [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
        }
    };
    check_pos("pad_vias.min_short_side_mm", cfg.min_short_side_mm, 0.2, 1000.0);
    check_pos("pad_vias.pitch_mm", cfg.pitch_mm, 0.2, 100.0);
    check_pos("pad_vias.via_diameter_mm", cfg.via_diameter_mm, 0.0, 20.0);
    check_pos("pad_vias.drill_mm", cfg.drill_mm, 0.0, 20.0);
    if (cfg.via_diameter_mm > 0.0 && cfg.drill_mm > 0.0 && cfg.via_diameter_mm <= cfg.drill_mm) {
        push_err(errors, "pad_vias.via_diameter_mm", "via_diameter_mm must exceed drill_mm");
    }
    check_pos("pad_vias.plating_um", cfg.plating_um, 5.0, 100.0);
    check_pos("pad_vias.edge_inset_mm", cfg.edge_inset_mm, 0.0, 50.0);
    check_pos("pad_vias.delta_t_c", cfg.delta_t_c, 1.0, 100.0);
    check_pos("pad_vias.ambient_c", cfg.ambient_c, -40.0, 125.0);
    if (!std::isfinite(cfg.parallel_sharing_factor) || cfg.parallel_sharing_factor <= 0.0 ||
        cfg.parallel_sharing_factor > 1.0) {
        push_err(errors, "pad_vias.parallel_sharing_factor", "must be finite and in (0, 1]");
    }
    for (std::size_t i = 0; i < cfg.nets.size(); ++i) {
        if (cfg.nets[i].empty()) push_err(errors, index_path("pad_vias.nets", i), "must not be empty");
    }
    for (std::size_t i = 0; i < cfg.rules.size(); ++i) {
        const PadViaRule& r = cfg.rules[i];
        const std::string rp = index_path("pad_vias.rules", i);
        if (r.min_short_side_mm) check_pos(join_path(rp, "min_short_side_mm"), *r.min_short_side_mm, 0.2, 1000.0);
        if (r.pitch_mm) check_pos(join_path(rp, "pitch_mm"), *r.pitch_mm, 0.2, 100.0);
        if (r.via_diameter_mm) check_pos(join_path(rp, "via_diameter_mm"), *r.via_diameter_mm, 0.0, 20.0);
        if (r.drill_mm) check_pos(join_path(rp, "drill_mm"), *r.drill_mm, 0.0, 20.0);
        if (r.via_diameter_mm && r.drill_mm && *r.via_diameter_mm > 0.0 && *r.drill_mm > 0.0 &&
            *r.via_diameter_mm <= *r.drill_mm) {
            push_err(errors, join_path(rp, "via_diameter_mm"), "via_diameter_mm must exceed drill_mm");
        }
        if (r.plating_um) check_pos(join_path(rp, "plating_um"), *r.plating_um, 5.0, 100.0);
        if (r.edge_inset_mm) check_pos(join_path(rp, "edge_inset_mm"), *r.edge_inset_mm, 0.0, 50.0);
        if (r.target_current_a) check_pos(join_path(rp, "target_current_a"), *r.target_current_a, 0.0, 500.0);
        if (r.delta_t_c) check_pos(join_path(rp, "delta_t_c"), *r.delta_t_c, 1.0, 100.0);
        if (r.ambient_c) check_pos(join_path(rp, "ambient_c"), *r.ambient_c, -40.0, 125.0);
    }
}

void parse_ground_joins(const JsonValue& obj, std::optional<GroundJoinSpec>& out,
                        std::vector<PlanValidationError>& errors) {
    if (obj.kind != JsonValue::Kind::Object) {
        push_err(errors, "ground_joins", "expected an object", &obj);
        return;
    }
    GroundJoinSpec spec;
    const auto read_permitted = [&](const JsonValue& v, const std::string& path) {
        parse_object_array(v, path, "permitted ground join",
                           {"net_a", "net_b", "expected_count", "allowed_parts", "allowed_kinds"}, errors, [&] {
                               spec.permitted_joins.emplace_back();
                               return [&](const std::string& key, const JsonValue& val, const std::string& kp) {
                                   auto& pj = spec.permitted_joins.back();
                                   if (key == "net_a") read_string(val, kp, pj.net_a, errors);
                                   else if (key == "net_b") read_string(val, kp, pj.net_b, errors);
                                   else if (key == "expected_count") read_int(val, kp, pj.expected_count, errors);
                                   else if (key == "allowed_parts") read_string_array(val, kp, pj.allowed_parts, errors);
                                   else if (key == "allowed_kinds") read_string_array(val, kp, pj.allowed_kinds, errors);
                                   else return false;
                                   return true;
                               };
                           });
    };
    const auto read_parts = [&](const JsonValue& v, const std::string& path) {
        parse_object_array(v, path, "ground join part",
                           {"ref", "kind", "impedance_ohm", "pairs", "shield", "source"}, errors, [&] {
                               spec.parts.emplace_back();
                               return [&](const std::string& key, const JsonValue& val, const std::string& kp) {
                                   auto& p = spec.parts.back();
                                   if (key == "ref") read_string(val, kp, p.ref, errors);
                                   else if (key == "kind") read_string(val, kp, p.kind, errors);
                                   else if (key == "impedance_ohm") {
                                       double ohm = 0.0;
                                       if (read_double(val, kp, ohm, errors)) p.impedance_ohm = ohm;
                                   } else if (key == "pairs") parse_string_pairs(val, kp, p.pairs, errors);
                                   else if (key == "shield") read_string(val, kp, p.shield, errors);
                                   else if (key == "source") read_string(val, kp, p.source, errors);
                                   else return false;
                                   return true;
                               };
                           });
    };
    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const std::string& k = obj.obj_keys[i];
        const JsonValue& v = obj.obj_vals[i];
        const std::string kp = join_path("ground_joins", k);
        if (k == "ground_nets") read_string_array(v, kp, spec.ground_nets, errors);
        else if (k == "max_join_impedance_ohm") read_double(v, kp, spec.max_join_impedance_ohm, errors);
        else if (k == "permitted_joins") read_permitted(v, kp);
        else if (k == "parts") read_parts(v, kp);
        else push_unknown_key(errors, kp, v, "ground_joins field", k,
                              {"ground_nets", "max_join_impedance_ohm", "permitted_joins", "parts"});
    }
    out = std::move(spec);
}

void validate_ground_joins(const std::optional<GroundJoinSpec>& opt, std::vector<PlanValidationError>& errors) {
    if (!opt) return;
    const auto& spec = *opt;
    std::set<std::string> ground_set;
    if (spec.ground_nets.size() < 2) {
        push_err(errors, "ground_joins.ground_nets", "at least two ground nets are required");
    }
    for (std::size_t i = 0; i < spec.ground_nets.size(); ++i) {
        const std::string& g = spec.ground_nets[i];
        const std::string gp = index_path("ground_joins.ground_nets", i);
        if (g.empty()) push_err(errors, gp, "ground net name must not be empty");
        else if (!ground_set.insert(g).second) push_err(errors, gp, "duplicate ground net '" + g + "'");
    }
    if (!std::isfinite(spec.max_join_impedance_ohm) || spec.max_join_impedance_ohm < 0.0) {
        push_err(errors, "ground_joins.max_join_impedance_ohm", "must be a finite number >= 0");
    }
    static const std::set<std::string> kAllowedJoinKinds = {
        "net_tie", "low_impedance_part", "resistor", "ferrite", "jumper", "mounting_hole", "copper_short"};
    std::set<std::pair<std::string, std::string>> seen_pairs;
    for (std::size_t i = 0; i < spec.permitted_joins.size(); ++i) {
        const auto& pj = spec.permitted_joins[i];
        const std::string pp = index_path("ground_joins.permitted_joins", i);
        if (pj.net_a.empty()) push_err(errors, join_path(pp, "net_a"), "net_a must not be empty");
        else if (!ground_set.empty() && !ground_set.count(pj.net_a))
            push_err(errors, join_path(pp, "net_a"), "'" + pj.net_a + "' is not in ground_nets");
        if (pj.net_b.empty()) push_err(errors, join_path(pp, "net_b"), "net_b must not be empty");
        else if (!ground_set.empty() && !ground_set.count(pj.net_b))
            push_err(errors, join_path(pp, "net_b"), "'" + pj.net_b + "' is not in ground_nets");
        if (!pj.net_a.empty() && pj.net_a == pj.net_b)
            push_err(errors, join_path(pp, "net_b"), "net_b must differ from net_a");
        if (!pj.net_a.empty() && !pj.net_b.empty() && pj.net_a != pj.net_b) {
            const auto pair = std::minmax(pj.net_a, pj.net_b);
            if (!seen_pairs.insert(pair).second)
                push_err(errors, pp, "duplicate permitted_joins entry for '" + pair.first + "' and '" + pair.second + "'");
        }
        if (pj.expected_count < 0)
            push_err(errors, join_path(pp, "expected_count"), "expected_count must be >= 0");
        for (std::size_t k = 0; k < pj.allowed_parts.size(); ++k) {
            if (pj.allowed_parts[k].empty())
                push_err(errors, index_path(join_path(pp, "allowed_parts"), k), "part reference must not be empty");
        }
        for (std::size_t k = 0; k < pj.allowed_kinds.size(); ++k) {
            if (!kAllowedJoinKinds.count(pj.allowed_kinds[k]))
                push_err(errors, index_path(join_path(pp, "allowed_kinds"), k),
                         "expected net_tie, low_impedance_part, resistor, ferrite, jumper, mounting_hole or copper_short");
        }
    }
    static const std::set<std::string> kPartKinds = {
        "resistor", "ferrite", "net_tie", "mounting_hole", "jumper", "capacitor", "isolated"};
    std::set<std::string> part_refs;
    for (std::size_t i = 0; i < spec.parts.size(); ++i) {
        const auto& p = spec.parts[i];
        const std::string pp = index_path("ground_joins.parts", i);
        if (p.ref.empty()) push_err(errors, join_path(pp, "ref"), "ref must not be empty");
        else if (!part_refs.insert(p.ref).second)
            push_err(errors, join_path(pp, "ref"), "duplicate ref '" + p.ref + "'");
        if (!kPartKinds.count(p.kind)) {
            push_err(errors, join_path(pp, "kind"),
                     "expected resistor, ferrite, net_tie, mounting_hole, jumper, capacitor or isolated");
        } else if ((p.kind == "isolated" || p.kind == "capacitor") && !p.pairs.empty()) {
            push_err(errors, join_path(pp, "pairs"), "an isolated or capacitor part has no pairs");
        }
        if (p.impedance_ohm && (!std::isfinite(*p.impedance_ohm) || *p.impedance_ohm < 0.0)) {
            push_err(errors, join_path(pp, "impedance_ohm"), "impedance_ohm must be a finite number >= 0");
        }
        for (std::size_t k = 0; k < p.pairs.size(); ++k) {
            if (p.pairs[k].first.empty() || p.pairs[k].second.empty() || p.pairs[k].first == p.pairs[k].second)
                push_err(errors, index_path(join_path(pp, "pairs"), k), "expected two different pad names");
        }
    }
}

void parse_copper_overlap(const JsonValue& v, CopperOverlapSpec& out,
                          std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Object) {
        push_err(errors, "copper_overlap", "expected copper_overlap object", &v);
        return;
    }
    out = CopperOverlapSpec{};
    for (std::size_t oi = 0; oi < v.obj_keys.size(); ++oi) {
        const std::string& k = v.obj_keys[oi];
        const JsonValue& val = v.obj_vals[oi];
        const std::string kp = join_path("copper_overlap", k);
        if (k == "nets") {
            if (val.kind != JsonValue::Kind::Object) {
                push_err(errors, kp, "expected object mapping net names to roles", &val);
                continue;
            }
            for (std::size_t ni = 0; ni < val.obj_keys.size(); ++ni) {
                const std::string& net = val.obj_keys[ni];
                const JsonValue& rv = val.obj_vals[ni];
                const std::string np = join_path(kp, net);
                std::string role_str;
                if (!read_string(rv, np, role_str, errors)) continue;
                const auto role = parse_copper_overlap_role(role_str);
                if (!role) {
                    push_err(errors, np,
                             "unknown role '" + role_str + "' (expected switching, quiet, or driven_shield)", &rv);
                    continue;
                }
                out.nets[net] = *role;
            }
        } else if (k == "pairs") {
            if (val.kind != JsonValue::Kind::Array) {
                push_err(errors, kp, "expected array of net pair limits", &val);
                continue;
            }
            for (std::size_t pi = 0; pi < val.arr_val.size(); ++pi) {
                const JsonValue& item = val.arr_val[pi];
                const std::string pp = index_path(kp, pi);
                if (item.kind != JsonValue::Kind::Object) {
                    push_err(errors, pp, "expected net pair object", &item);
                    continue;
                }
                CopperOverlapPairSpec pair;
                bool has_between = false;
                bool has_limit = false;
                for (std::size_t fi = 0; fi < item.obj_keys.size(); ++fi) {
                    const std::string& fk = item.obj_keys[fi];
                    const JsonValue& fv = item.obj_vals[fi];
                    const std::string fp = join_path(pp, fk);
                    if (fk == "between") {
                        has_between = true;
                        if (fv.kind != JsonValue::Kind::Array || fv.arr_val.size() != 2) {
                            push_err(errors, fp, "expected array of two net names", &fv);
                        } else {
                            read_string(fv.arr_val[0], index_path(fp, 0), pair.net_a, errors);
                            read_string(fv.arr_val[1], index_path(fp, 1), pair.net_b, errors);
                            if (pair.net_b < pair.net_a) std::swap(pair.net_a, pair.net_b);
                        }
                    } else if (fk == "max_capacitance_pf") {
                        has_limit = true;
                        read_double(fv, fp, pair.max_capacitance_pf, errors);
                    } else {
                        push_unknown_key(errors, fp, fv, "copper_overlap pair key", fk,
                                         {"between", "max_capacitance_pf"});
                    }
                }
                if (!has_between) push_err(errors, join_path(pp, "between"), "missing required field 'between'", &item);
                if (!has_limit)
                    push_err(errors, join_path(pp, "max_capacitance_pf"),
                             "missing required field 'max_capacitance_pf'", &item);
                out.pairs.push_back(std::move(pair));
            }
        } else {
            push_unknown_key(errors, kp, val, "copper_overlap key", k, {"nets", "pairs"});
        }
    }
}

void validate_copper_overlap(const CopperOverlapSpec& spec,
                             std::vector<PlanValidationError>& errors) {
    for (const auto& [net, role] : spec.nets) {
        (void)role;
        if (net.empty()) push_err(errors, "copper_overlap.nets", "net name must not be empty");
    }
    std::set<std::pair<std::string, std::string>> seen;
    for (std::size_t i = 0; i < spec.pairs.size(); ++i) {
        const auto& p = spec.pairs[i];
        const std::string pp = index_path("copper_overlap.pairs", i);
        if (p.net_a.empty() || p.net_b.empty())
            push_err(errors, join_path(pp, "between"), "pair nets must not be empty");
        else if (p.net_a == p.net_b)
            push_err(errors, join_path(pp, "between"), "pair requires two different nets");
        else {
            const auto key = p.net_a < p.net_b ? std::make_pair(p.net_a, p.net_b)
                                               : std::make_pair(p.net_b, p.net_a);
            if (!seen.insert(key).second)
                push_err(errors, join_path(pp, "between"),
                         "duplicate capacitance limit for '" + key.first + "' / '" + key.second + "'");
        }
        if (!std::isfinite(p.max_capacitance_pf) || p.max_capacitance_pf <= 0.0)
            push_err(errors, join_path(pp, "max_capacitance_pf"), "max_capacitance_pf must be positive");
    }
}

void validate_protection_checks(const std::vector<ProtectionCheckSpec>& checks,
                                std::vector<PlanValidationError>& errors) {
    const auto need = [&](const std::string& text, const std::string& path, std::string_view key) {
        if (text.empty()) push_err(errors, join_path(path, key), std::string(key) + " must not be empty");
    };
    const auto need_unique = [&](const std::string& text, std::set<std::string>& seen, const std::string& path,
                                 std::string_view key) {
        need(text, path, key);
        if (!text.empty() && !seen.insert(text).second)
            push_err(errors, join_path(path, key), "duplicate " + std::string(key) + " '" + text + "'");
    };
    const auto check_pairs = [&](const std::vector<ProtectionPadPair>& pairs, const std::string& path) {
        for (std::size_t i = 0; i < pairs.size(); ++i)
            if (pairs[i].first.empty() || pairs[i].second.empty() || pairs[i].first == pairs[i].second)
                push_err(errors, index_path(join_path(path, "pairs"), i), "expected two different pad names");
    };
    // Read the pins in the form "REF.PIN".
    const auto pin_set = [&](const std::vector<std::string>& pins, const std::string& path, std::string_view key) {
        std::set<std::string> out;
        const auto pins_path = join_path(path, key);
        if (pins.empty()) push_err(errors, pins_path, "at least one pin is required");
        for (std::size_t i = 0; i < pins.size(); ++i) {
            std::string ref, pin;
            if (!split_protection_pin(pins[i], ref, pin)) push_err(errors, index_path(pins_path, i), "invalid pin reference");
            else if (!out.insert(ref + "." + pin).second) push_err(errors, index_path(pins_path, i), "duplicate pin");
        }
        return out;
    };
    std::set<std::string> names;
    for (std::size_t c = 0; c < checks.size(); ++c) {
        const auto& check = checks[c];
        const auto path = index_path("protection_checks", c);
        need_unique(check.name, names, path, "name");
        need(check.source, path, "source");
        std::set<std::string> part_refs;
        for (std::size_t i = 0; i < check.parts.size(); ++i) {
            const auto& part = check.parts[i];
            const auto pp = index_path(join_path(path, "parts"), i);
            need_unique(part.ref, part_refs, pp, "ref");
            need(part.source, pp, "source");
            check_pairs(part.pairs, pp);
            if (part.kind != "series" && part.kind != "shunt" && part.kind != "isolated")
                push_err(errors, join_path(pp, "kind"), "expected series, shunt or isolated");
            else if (part.kind == "isolated" && !part.pairs.empty())
                push_err(errors, join_path(pp, "pairs"), "an isolated part has no pairs");
        }
        if (check.states.empty()) push_err(errors, join_path(path, "states"), "at least one state is required");
        std::set<std::string> state_names;
        for (std::size_t s = 0; s < check.states.size(); ++s) {
            const auto& state = check.states[s];
            const auto sp = index_path(join_path(path, "states"), s);
            need_unique(state.state, state_names, sp, "state");
            const auto exposed = pin_set(state.exposed, sp, "exposed");
            const auto guarded = pin_set(state.protected_pins, sp, "protected");
            for (const auto& pin : exposed)
                if (guarded.count(pin)) push_err(errors, sp, "pin '" + pin + "' is exposed and protected");
            std::set<std::string> switch_refs;
            for (std::size_t i = 0; i < state.switches.size(); ++i) {
                const auto& sw = state.switches[i];
                const auto wp = index_path(join_path(sp, "switches"), i);
                need_unique(sw.ref, switch_refs, wp, "ref");
                need(sw.source, wp, "source");
                check_pairs(sw.pairs, wp);
                if (part_refs.count(sw.ref)) push_err(errors, join_path(wp, "ref"), "'" + sw.ref + "' is also in parts");
            }
            for (std::size_t i = 0; i < state.required.size(); ++i) {
                const auto rp = index_path(join_path(sp, "required"), i);
                std::string from_ref, from_pin, to_ref, to_pin;
                if (!split_protection_pin(state.required[i].first, from_ref, from_pin) ||
                    !exposed.count(from_ref + "." + from_pin))
                    push_err(errors, rp, "the first pin must be in exposed");
                if (!split_protection_pin(state.required[i].second, to_ref, to_pin) ||
                    !guarded.count(to_ref + "." + to_pin))
                    push_err(errors, rp, "the second pin must be in protected");
            }
        }
    }
}

void parse_parallel_runs(const JsonValue& obj, ParallelRunSpec& out, std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (obj.kind != Kind::Object) {
        push_err(errors, "parallel_runs", "expected an object", &obj);
        return;
    }
    for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
        const std::string& k = obj.obj_keys[i];
        const JsonValue& v = obj.obj_vals[i];
        const std::string kp = join_path("parallel_runs", k);
        if (k == "aggressors") {
            read_string_array(v, kp, out.aggressors, errors);
        } else if (k == "victims") {
            read_string_array(v, kp, out.victims, errors);
        } else if (k == "permitted_groups") {
            parse_object_array(v, kp, "permitted group", {"name", "net_patterns"}, errors, [&] {
                out.permitted_groups.emplace_back();
                return [&](const std::string& gk, const JsonValue& gv, const std::string& gkp) {
                    if (gk == "name") read_string(gv, gkp, out.permitted_groups.back().name, errors);
                    else if (gk == "net_patterns")
                        read_string_array(gv, gkp, out.permitted_groups.back().net_patterns, errors);
                    else return false;
                    return true;
                };
            });
        } else if (k == "class_rules") {
            parse_object_array(v, kp, "class parallel rule", {"net_class", "limits"}, errors, [&] {
                out.class_rules.emplace_back();
                return [&](const std::string& ck, const JsonValue& cv, const std::string& ckp) {
                    if (ck == "net_class") {
                        read_string(cv, ckp, out.class_rules.back().net_class, errors);
                    } else if (ck == "limits") {
                        parse_object_array(cv, ckp, "parallel gap limit", {"max_gap_mm", "max_length_mm"}, errors, [&] {
                            out.class_rules.back().limits.emplace_back();
                            return [&](const std::string& lk, const JsonValue& lv, const std::string& lkp) {
                                double d = 0.0;
                                if (lk == "max_gap_mm") {
                                    if (read_double(lv, lkp, d, errors))
                                        out.class_rules.back().limits.back().max_gap_um = d * 1000.0;
                                } else if (lk == "max_length_mm") {
                                    if (read_double(lv, lkp, d, errors))
                                        out.class_rules.back().limits.back().max_length_um = d * 1000.0;
                                } else {
                                    return false;
                                }
                                return true;
                            };
                        });
                    } else {
                        return false;
                    }
                    return true;
                };
            });
        } else if (k == "max_length_mm") {
            double d = 0.0;
            if (read_double(v, kp, d, errors)) out.max_length_mm = d;
        } else if (k == "max_gap_mm") {
            double d = 0.0;
            if (read_double(v, kp, d, errors)) out.max_gap_mm = d;
        } else if (k == "max_backward_coupling") {
            double d = 0.0;
            if (read_double(v, kp, d, errors)) out.max_backward_coupling = d;
        } else if (k == "exempt_diff_pairs") {
            read_bool(v, kp, out.exempt_diff_pairs, errors);
        } else if (k == "exempt_length_groups") {
            read_bool(v, kp, out.exempt_length_groups, errors);
        } else {
            push_unknown_key(errors, kp, v, "parallel_runs key", k,
                             {"aggressors", "victims", "permitted_groups", "class_rules",
                              "max_length_mm", "max_gap_mm", "max_backward_coupling",
                              "exempt_diff_pairs", "exempt_length_groups"});
        }
    }
}

void validate_parallel_runs(const ParallelRunSpec& spec, std::vector<PlanValidationError>& errors) {
    auto check_non_empty = [&](const std::vector<std::string>& items, const std::string& path) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].empty()) push_err(errors, index_path(path, i), "expected a non-empty string");
        }
    };
    check_non_empty(spec.aggressors, "parallel_runs.aggressors");
    check_non_empty(spec.victims, "parallel_runs.victims");
    std::set<std::string> group_names;
    for (std::size_t i = 0; i < spec.permitted_groups.size(); ++i) {
        const auto& g = spec.permitted_groups[i];
        const std::string gp = index_path("parallel_runs.permitted_groups", i);
        if (g.name.empty()) {
            push_err(errors, join_path(gp, "name"), "group name must not be empty");
        } else if (!group_names.insert(g.name).second) {
            push_err(errors, join_path(gp, "name"), "duplicate group name '" + g.name + "'");
        }
        if (g.net_patterns.empty()) {
            push_err(errors, join_path(gp, "net_patterns"), "net_patterns must not be empty");
        } else {
            check_non_empty(g.net_patterns, join_path(gp, "net_patterns"));
        }
    }
    for (std::size_t i = 0; i < spec.class_rules.size(); ++i) {
        const auto& cr = spec.class_rules[i];
        const std::string cp = index_path("parallel_runs.class_rules", i);
        if (cr.net_class.empty()) {
            push_err(errors, join_path(cp, "net_class"), "net_class must not be empty");
        }
        if (cr.limits.empty()) {
            push_err(errors, join_path(cp, "limits"), "at least one (max_gap_mm, max_length_mm) pair is required");
        } else if (cr.limits.size() > kMaxParallelGapPairs) {
            push_err(errors, join_path(cp, "limits"),
                     "at most " + std::to_string(kMaxParallelGapPairs) + " (gap, length) pairs per net class");
        }
        for (std::size_t j = 0; j < cr.limits.size(); ++j) {
            const auto& lim = cr.limits[j];
            const std::string lp = index_path(join_path(cp, "limits"), j);
            if (!std::isfinite(lim.max_gap_um) || lim.max_gap_um < 0.0) {
                push_err(errors, join_path(lp, "max_gap_mm"), "max_gap_mm must be finite and >= 0");
            }
            if (!std::isfinite(lim.max_length_um) || lim.max_length_um <= 0.0) {
                push_err(errors, join_path(lp, "max_length_mm"), "max_length_mm must be finite and > 0");
            }
        }
    }
    if (spec.max_length_mm && (!std::isfinite(*spec.max_length_mm) || *spec.max_length_mm <= 0.0)) {
        push_err(errors, "parallel_runs.max_length_mm", "max_length_mm must be finite and > 0");
    }
    if (spec.max_gap_mm && (!std::isfinite(*spec.max_gap_mm) || *spec.max_gap_mm < 0.0)) {
        push_err(errors, "parallel_runs.max_gap_mm", "max_gap_mm must be finite and >= 0");
    }
    if (spec.max_backward_coupling &&
        (!std::isfinite(*spec.max_backward_coupling) || *spec.max_backward_coupling <= 0.0 ||
         *spec.max_backward_coupling > 0.5)) {
        push_err(errors, "parallel_runs.max_backward_coupling",
                 "max_backward_coupling must be finite and within (0, 0.5]");
    }
}

void parse_xsignal_budget(const JsonValue& v, const std::string& path, XSignalBudget& out,
                          std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Object) {
        push_err(errors, path, "expected budget object", &v);
        return;
    }
    for (std::size_t i = 0; i < v.obj_keys.size(); ++i) {
        const auto& k = v.obj_keys[i];
        const auto& fv = v.obj_vals[i];
        const auto kp = join_path(path, k);
        if (k == "min_length_mm") read_opt_double(fv, kp, out.min_length_mm, errors);
        else if (k == "max_length_mm") read_opt_double(fv, kp, out.max_length_mm, errors);
        else if (k == "min_delay_ps") read_opt_double(fv, kp, out.min_delay_ps, errors);
        else if (k == "max_delay_ps") read_opt_double(fv, kp, out.max_delay_ps, errors);
        else if (k == "group_tolerance_mm") read_opt_double(fv, kp, out.group_tolerance_mm, errors);
        else if (k == "group_tolerance_ps") read_opt_double(fv, kp, out.group_tolerance_ps, errors);
        else if (k == "intra_pair_skew_mm") read_opt_double(fv, kp, out.intra_pair_skew_mm, errors);
        else if (k == "intra_pair_skew_ps") read_opt_double(fv, kp, out.intra_pair_skew_ps, errors);
        else {
            push_unknown_key(errors, kp, fv, "xSignal budget key", k,
                             {"min_length_mm", "max_length_mm", "min_delay_ps", "max_delay_ps",
                              "group_tolerance_mm", "group_tolerance_ps", "intra_pair_skew_mm", "intra_pair_skew_ps"});
        }
    }
}

void parse_xsignals_array(const JsonValue& arr, std::vector<XSignalSpec>& out,
                          std::vector<PlanValidationError>& errors) {
    if (arr.kind != JsonValue::Kind::Array) {
        push_err(errors, "xsignals", "expected array", &arr);
        return;
    }
    for (std::size_t i = 0; i < arr.arr_val.size(); ++i) {
        const auto& obj = arr.arr_val[i];
        const auto path = index_path("xsignals", i);
        auto& xs = out.emplace_back();
        if (obj.kind != JsonValue::Kind::Object) {
            push_err(errors, path, "expected xSignal object", &obj);
            continue;
        }
        for (std::size_t j = 0; j < obj.obj_keys.size(); ++j) {
            const auto& k = obj.obj_keys[j];
            const auto& v = obj.obj_vals[j];
            const auto kp = join_path(path, k);
            if (k == "name") read_string(v, kp, xs.name, errors);
            else if (k == "class" || k == "class_name") read_string(v, kp, xs.class_name, errors);
            else if (k == "group" || k == "group_name") read_string(v, kp, xs.group_name, errors);
            else if (k == "start_pin") read_string(v, kp, xs.start_pin, errors);
            else if (k == "end_pin") read_string(v, kp, xs.end_pin, errors);
            else if (k == "diff_pair_name") read_string(v, kp, xs.diff_pair_name, errors);
            else if (k == "mate_xsignal") read_string(v, kp, xs.mate_xsignal, errors);
            else if (k == "polarity") {
                std::string pol_s;
                if (read_string(v, kp, pol_s, errors)) {
                    auto pol = parse_xsignal_polarity(pol_s);
                    if (!pol) push_err(errors, kp, "invalid polarity '" + pol_s + "'", &v);
                    else xs.polarity = *pol;
                }
            } else if (k == "start_package_delay_ps") {
                read_opt_double(v, kp, xs.start_package_delay_ps, errors);
            } else if (k == "end_package_delay_ps") {
                read_opt_double(v, kp, xs.end_package_delay_ps, errors);
            } else if (k == "budget") {
                parse_xsignal_budget(v, kp, xs.budget, errors);
            } else if (k == "series_components") {
                if (v.kind != JsonValue::Kind::Array) {
                    push_err(errors, kp, "expected array", &v);
                    continue;
                }
                for (std::size_t si = 0; si < v.arr_val.size(); ++si) {
                    const auto& scv = v.arr_val[si];
                    const auto sp = index_path(kp, si);
                    auto& sc = xs.series_components.emplace_back();
                    if (scv.kind == JsonValue::Kind::String) {
                        sc.ref = scv.str_val;
                        continue;
                    }
                    if (scv.kind != JsonValue::Kind::Object) {
                        push_err(errors, sp, "expected series component object", &scv);
                        continue;
                    }
                    for (std::size_t sj = 0; sj < scv.obj_keys.size(); ++sj) {
                        const auto& sk = scv.obj_keys[sj];
                        const auto& sv = scv.obj_vals[sj];
                        const auto skp = join_path(sp, sk);
                        if (sk == "ref") read_string(sv, skp, sc.ref, errors);
                        else if (sk == "kind") read_string(sv, skp, sc.kind, errors);
                        else if (sk == "in_pin") read_string(sv, skp, sc.in_pin, errors);
                        else if (sk == "out_pin") read_string(sv, skp, sc.out_pin, errors);
                        else if (sk == "propagation_delay_ps") read_opt_double(sv, skp, sc.propagation_delay_ps, errors);
                        else push_unknown_key(errors, skp, sv, "series component key", sk,
                                              {"ref", "kind", "in_pin", "out_pin", "propagation_delay_ps"});
                    }
                }
            } else {
                push_unknown_key(errors, kp, v, "xSignal key", k,
                                 {"name", "class_name", "group_name", "start_pin", "end_pin", "series_components",
                                  "diff_pair_name", "polarity", "mate_xsignal", "start_package_delay_ps",
                                  "end_package_delay_ps", "budget"});
            }
        }
    }
}

void parse_xsignal_groups_array(const JsonValue& arr, std::vector<XSignalGroupSpec>& out,
                                std::vector<PlanValidationError>& errors) {
    if (arr.kind != JsonValue::Kind::Array) {
        push_err(errors, "xsignal_groups", "expected array", &arr);
        return;
    }
    for (std::size_t i = 0; i < arr.arr_val.size(); ++i) {
        const auto& obj = arr.arr_val[i];
        const auto path = index_path("xsignal_groups", i);
        auto& g = out.emplace_back();
        if (obj.kind != JsonValue::Kind::Object) {
            push_err(errors, path, "expected xSignal group object", &obj);
            continue;
        }
        for (std::size_t j = 0; j < obj.obj_keys.size(); ++j) {
            const auto& k = obj.obj_keys[j];
            const auto& v = obj.obj_vals[j];
            const auto kp = join_path(path, k);
            if (k == "name") read_string(v, kp, g.name, errors);
            else if (k == "class" || k == "class_name") read_string(v, kp, g.class_name, errors);
            else if (k == "xsignals" || k == "xsignal_names") read_string_array(v, kp, g.xsignal_names, errors);
            else if (k == "target_length_mm") read_opt_double(v, kp, g.target_length_mm, errors);
            else if (k == "target_delay_ps") read_opt_double(v, kp, g.target_delay_ps, errors);
            else if (k == "tolerance_mm") read_opt_double(v, kp, g.tolerance_mm, errors);
            else if (k == "tolerance_ps") read_opt_double(v, kp, g.tolerance_ps, errors);
            else if (k == "intra_pair_skew_mm") read_opt_double(v, kp, g.intra_pair_skew_mm, errors);
            else if (k == "intra_pair_skew_ps") read_opt_double(v, kp, g.intra_pair_skew_ps, errors);
            else if (k == "time_matching") read_bool(v, kp, g.time_matching, errors);
            else push_unknown_key(errors, kp, v, "xSignal group key", k,
                                  {"name", "class_name", "xsignal_names", "target_length_mm", "target_delay_ps",
                                   "tolerance_mm", "tolerance_ps", "intra_pair_skew_mm", "intra_pair_skew_ps",
                                   "time_matching"});
        }
    }
}

void parse_xsignal_discoveries_array(const JsonValue& arr, std::vector<XSignalDiscoverySpec>& out,
                                     std::vector<PlanValidationError>& errors) {
    if (arr.kind != JsonValue::Kind::Array) {
        push_err(errors, "xsignal_discoveries", "expected array", &arr);
        return;
    }
    for (std::size_t i = 0; i < arr.arr_val.size(); ++i) {
        const auto& obj = arr.arr_val[i];
        const auto path = index_path("xsignal_discoveries", i);
        auto& d = out.emplace_back();
        if (obj.kind != JsonValue::Kind::Object) {
            push_err(errors, path, "expected xSignal discovery object", &obj);
            continue;
        }
        for (std::size_t j = 0; j < obj.obj_keys.size(); ++j) {
            const auto& k = obj.obj_keys[j];
            const auto& v = obj.obj_vals[j];
            const auto kp = join_path(path, k);
            if (k == "name_prefix") read_string(v, kp, d.name_prefix, errors);
            else if (k == "class" || k == "class_name") read_string(v, kp, d.class_name, errors);
            else if (k == "group" || k == "group_name") read_string(v, kp, d.group_name, errors);
            else if (k == "source_component") read_string(v, kp, d.source_component, errors);
            else if (k == "destination_component") read_string(v, kp, d.destination_component, errors);
            else if (k == "source_pins") read_string_array(v, kp, d.source_pins, errors);
            else if (k == "destination_pins") read_string_array(v, kp, d.destination_pins, errors);
            else if (k == "discover_diff_pairs") read_bool(v, kp, d.discover_diff_pairs, errors);
            else if (k == "max_series_hops") read_int(v, kp, d.max_series_hops, errors);
            else if (k == "budget") parse_xsignal_budget(v, kp, d.budget, errors);
            else if (k == "component_delays_ps" || k == "package_delays_ps") {
                if (v.kind != JsonValue::Kind::Object) {
                    push_err(errors, kp, "expected object", &v);
                    continue;
                }
                auto& dst = (k == "component_delays_ps") ? d.component_delays_ps : d.package_delays_ps;
                for (std::size_t mi = 0; mi < v.obj_keys.size(); ++mi) {
                    double dv = 0.0;
                    if (read_double(v.obj_vals[mi], join_path(kp, v.obj_keys[mi]), dv, errors)) {
                        dst[v.obj_keys[mi]] = dv;
                    }
                }
            } else {
                push_unknown_key(errors, kp, v, "xSignal discovery key", k,
                                 {"name_prefix", "class_name", "group_name", "source_component",
                                  "destination_component", "source_pins", "destination_pins",
                                  "component_delays_ps", "package_delays_ps", "budget",
                                  "discover_diff_pairs", "max_series_hops"});
            }
        }
    }
}

void validate_xsignals(const RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    auto check_nonneg = [&](const std::optional<double>& v, const std::string& p) {
        if (v && (!std::isfinite(*v) || *v < 0.0)) push_err(errors, p, "must be finite and >= 0");
    };
    auto check_budget = [&](const XSignalBudget& b, const std::string& p) {
        check_nonneg(b.min_length_mm, join_path(p, "min_length_mm"));
        check_nonneg(b.max_length_mm, join_path(p, "max_length_mm"));
        check_nonneg(b.min_delay_ps, join_path(p, "min_delay_ps"));
        check_nonneg(b.max_delay_ps, join_path(p, "max_delay_ps"));
        check_nonneg(b.group_tolerance_mm, join_path(p, "group_tolerance_mm"));
        check_nonneg(b.group_tolerance_ps, join_path(p, "group_tolerance_ps"));
        check_nonneg(b.intra_pair_skew_mm, join_path(p, "intra_pair_skew_mm"));
        check_nonneg(b.intra_pair_skew_ps, join_path(p, "intra_pair_skew_ps"));
        if (b.min_length_mm && b.max_length_mm && *b.min_length_mm > *b.max_length_mm) {
            push_err(errors, p, "min_length_mm must not exceed max_length_mm");
        }
        if (b.min_delay_ps && b.max_delay_ps && *b.min_delay_ps > *b.max_delay_ps) {
            push_err(errors, p, "min_delay_ps must not exceed max_delay_ps");
        }
    };
    std::set<std::string> xs_names;
    for (std::size_t i = 0; i < plan.xsignals.size(); ++i) {
        const auto& xs = plan.xsignals[i];
        const auto p = index_path("xsignals", i);
        if (xs.name.empty()) push_err(errors, join_path(p, "name"), "xSignal name must not be empty");
        else if (!xs_names.insert(xs.name).second) {
            push_err(errors, join_path(p, "name"), "duplicate xSignal name '" + xs.name + "'");
        }
        if (xs.start_pin.empty()) push_err(errors, join_path(p, "start_pin"), "start_pin must not be empty");
        if (xs.end_pin.empty()) push_err(errors, join_path(p, "end_pin"), "end_pin must not be empty");
        check_nonneg(xs.start_package_delay_ps, join_path(p, "start_package_delay_ps"));
        check_nonneg(xs.end_package_delay_ps, join_path(p, "end_package_delay_ps"));
        for (std::size_t si = 0; si < xs.series_components.size(); ++si) {
            const auto sp = index_path(join_path(p, "series_components"), si);
            if (xs.series_components[si].ref.empty()) {
                push_err(errors, join_path(sp, "ref"), "series component ref must not be empty");
            }
            check_nonneg(xs.series_components[si].propagation_delay_ps, join_path(sp, "propagation_delay_ps"));
        }
        check_budget(xs.budget, join_path(p, "budget"));
    }
    std::set<std::string> grp_names;
    for (std::size_t i = 0; i < plan.xsignal_groups.size(); ++i) {
        const auto& g = plan.xsignal_groups[i];
        const auto p = index_path("xsignal_groups", i);
        if (g.name.empty()) push_err(errors, join_path(p, "name"), "group name must not be empty");
        else if (!grp_names.insert(g.name).second) {
            push_err(errors, join_path(p, "name"), "duplicate xSignal group '" + g.name + "'");
        }
        check_nonneg(g.target_length_mm, join_path(p, "target_length_mm"));
        check_nonneg(g.target_delay_ps, join_path(p, "target_delay_ps"));
        check_nonneg(g.tolerance_mm, join_path(p, "tolerance_mm"));
        check_nonneg(g.tolerance_ps, join_path(p, "tolerance_ps"));
        check_nonneg(g.intra_pair_skew_mm, join_path(p, "intra_pair_skew_mm"));
        check_nonneg(g.intra_pair_skew_ps, join_path(p, "intra_pair_skew_ps"));
    }
    for (std::size_t i = 0; i < plan.xsignal_discoveries.size(); ++i) {
        const auto& d = plan.xsignal_discoveries[i];
        const auto p = index_path("xsignal_discoveries", i);
        if (d.source_component.empty() && d.source_pins.empty()) {
            push_err(errors, p, "specify source_component or source_pins");
        }
        if (d.destination_component.empty() && d.destination_pins.empty()) {
            push_err(errors, p, "specify destination_component or destination_pins");
        }
        if (d.max_series_hops < 0 || d.max_series_hops > 32) {
            push_err(errors, join_path(p, "max_series_hops"), "max_series_hops must be in [0, 32]");
        }
        for (const auto& [ref, delay] : d.component_delays_ps)
            check_nonneg(delay, join_path(join_path(p, "component_delays_ps"), ref));
        for (const auto& [pin, delay] : d.package_delays_ps)
            check_nonneg(delay, join_path(join_path(p, "package_delays_ps"), pin));
        check_budget(d.budget, join_path(p, "budget"));
    }
}

void parse_decoupling_loops(const JsonValue& array, RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    using Kind = JsonValue::Kind;
    if (array.kind != Kind::Array) {
        push_err(errors, "decoupling_loops", "expected an array", &array);
        return;
    }
    for (const auto& obj : array.arr_val) {
        const auto path = index_path("decoupling_loops", plan.decoupling_loops.size());
        auto& dl = plan.decoupling_loops.emplace_back();
        if (obj.kind != Kind::Object) {
            push_err(errors, path, "expected a decoupling_loop object", &obj);
            continue;
        }
        for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
            const auto& key = obj.obj_keys[i];
            const auto& v = obj.obj_vals[i];
            const auto kp = join_path(path, key);
            if (key == "name") read_string(v, kp, dl.name, errors);
            else if (key == "role") read_string(v, kp, dl.role, errors);
            else if (key == "ic_supply_pin") read_string(v, kp, dl.ic_supply_pin, errors);
            else if (key == "cap_supply_pad") read_string(v, kp, dl.cap_supply_pad, errors);
            else if (key == "cap_return_pad") read_string(v, kp, dl.cap_return_pad, errors);
            else if (key == "ic_return_pin") read_string(v, kp, dl.ic_return_pin, errors);
            else if (key == "max_loop_mm") read_double(v, kp, dl.max_loop_mm, errors);
            else if (key == "reserve_before_routing") read_bool(v, kp, dl.reserve_before_routing, errors);
            else if (key == "max_detour_ratio") {
                double r = 0.0;
                if (read_double(v, kp, r, errors)) dl.max_detour_ratio = r;
            } else {
                push_unknown_key(errors, kp, v, "decoupling_loop field", key,
                                 {"name", "role", "ic_supply_pin", "cap_supply_pad", "cap_return_pad",
                                  "ic_return_pin", "max_loop_mm", "max_detour_ratio", "reserve_before_routing"});
            }
        }
    }
}

void check_non_empty_strings(const std::vector<std::string>& items, const std::string& path,
                             std::vector<PlanValidationError>& errors);

void parse_protected_areas(const JsonValue& v, std::vector<ProtectedArea>& out,
                           std::vector<PlanValidationError>& errors) {
    out.clear();
    if (v.kind != JsonValue::Kind::Array) {
        push_err(errors, "protected_areas", "expected array of protected area objects", &v);
        return;
    }
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        const std::string ap = index_path("protected_areas", i);
        const JsonValue& av = v.arr_val[i];
        if (av.kind != JsonValue::Kind::Object) {
            push_err(errors, ap, "expected protected area object", &av);
            continue;
        }
        ProtectedArea area;
        for (std::size_t oi = 0; oi < av.obj_keys.size(); ++oi) {
            const std::string& k = av.obj_keys[oi];
            const JsonValue& val = av.obj_vals[oi];
            const std::string kp = join_path(ap, k);
            if (k == "zone") {
                read_string(val, kp, area.zone, errors);
            } else if (k == "net") {
                read_string(val, kp, area.net, errors);
            } else {
                push_unknown_key(errors, kp, val, "protected_areas entry", k, {"zone", "net"});
            }
        }
        out.push_back(std::move(area));
    }
}

void validate_protected_areas(const std::vector<ProtectedArea>& areas, std::vector<PlanValidationError>& errors) {
    std::map<std::string, std::string> by_zone;
    for (std::size_t i = 0; i < areas.size(); ++i) {
        const auto& area = areas[i];
        const std::string ap = index_path("protected_areas", i);
        if (area.zone.empty()) push_err(errors, join_path(ap, "zone"), "zone must not be empty");
        if (area.net.empty()) push_err(errors, join_path(ap, "net"), "net must not be empty");
        if (!area.zone.empty() && !area.net.empty()) {
            auto [it, inserted] = by_zone.emplace(area.zone, area.net);
            if (!inserted && it->second != area.net) {
                push_err(errors, join_path(ap, "net"),
                         "zone '" + area.zone + "' permits conflicting nets '" + it->second + "' and '" + area.net + "'");
            }
        }
    }
}

void validate_zone_families(const RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    std::set<std::string> seen_fam_ids;
    for (std::size_t fi = 0; fi < plan.zone_families.size(); ++fi) {
        const auto& fam = plan.zone_families[fi];
        const auto fpath = index_path("zone_families", fi);
        if (fam.id.empty()) {
            push_err(errors, join_path(fpath, "id"), "zone family id must be non-empty");
        } else if (!seen_fam_ids.insert(fam.id).second) {
            push_err(errors, join_path(fpath, "id"), "duplicate zone family id '" + fam.id + "'");
        }
        if (!std::isfinite(fam.default_min_neck_um) || fam.default_min_neck_um <= 0.0) {
            push_err(errors, join_path(fpath, "default_min_neck_um"), "default_min_neck_um must be positive");
        }
        if (fam.members.empty()) {
            push_err(errors, join_path(fpath, "members"), "zone family must contain at least one member");
            continue;
        }
        std::set<std::string> seen_mem_names;
        for (std::size_t mi = 0; mi < fam.members.size(); ++mi) {
            const auto& mem = fam.members[mi];
            const auto mpath = index_path(join_path(fpath, "members"), mi);
            if (mem.name.empty()) {
                push_err(errors, join_path(mpath, "name"), "member name must be non-empty");
            } else if (!seen_mem_names.insert(mem.name).second) {
                push_err(errors, join_path(mpath, "name"), "duplicate member name '" + mem.name + "'");
            }
            if (mem.net.empty()) {
                push_err(errors, join_path(mpath, "net"), "member net must be non-empty");
            }
            if (mem.layers.empty()) {
                push_err(errors, join_path(mpath, "layers"), "member layers must be non-empty");
            } else {
                check_non_empty_strings(mem.layers, join_path(mpath, "layers"), errors);
            }
            check_non_empty_strings(mem.required_pads, join_path(mpath, "required_pads"), errors);
            if (mem.connect_pads_mode != "yes" && mem.connect_pads_mode != "thermal" &&
                mem.connect_pads_mode != "thru_hole_only") {
                push_err(errors, join_path(mpath, "connect_pads"),
                         "connect_pads must be 'yes', 'thermal', or 'thru_hole_only'");
            }
            if (mem.priority < 0 || mem.priority > 100) {
                push_err(errors, join_path(mpath, "priority"), "priority must be within [0, 100]");
            }
            if (!std::isfinite(mem.clearance_um) || mem.clearance_um < 0.0) {
                push_err(errors, join_path(mpath, "clearance_um"), "clearance_um must be finite and non-negative");
            }
            if (!std::isfinite(mem.min_thickness_um) || mem.min_thickness_um <= 0.0) {
                push_err(errors, join_path(mpath, "min_thickness_um"), "min_thickness_um must be positive");
            }
            if (!std::isfinite(mem.min_neck_um) || mem.min_neck_um < 0.0) {
                push_err(errors, join_path(mpath, "min_neck_um"), "min_neck_um must be finite and non-negative");
            }
            if (!std::isfinite(mem.pad_margin_um) || mem.pad_margin_um < 0.0) {
                push_err(errors, join_path(mpath, "pad_margin_um"), "pad_margin_um must be finite and non-negative");
            }
            if (mem.max_load_vias && *mem.max_load_vias < 0) {
                push_err(errors, join_path(mpath, "max_load_vias"), "max_load_vias must be non-negative");
            }
            if (mem.parallel_transfer) {
                const auto& pt = *mem.parallel_transfer;
                const auto ppath = join_path(mpath, "parallel_transfer");
                if (pt.target_zone_name.empty()) {
                    push_err(errors, join_path(ppath, "target_zone_name"), "target_zone_name must be non-empty");
                }
                if (pt.target_layers.empty()) {
                    push_err(errors, join_path(ppath, "target_layers"), "target_layers must be non-empty");
                } else {
                    check_non_empty_strings(pt.target_layers, join_path(ppath, "target_layers"), errors);
                }
                if (pt.anchor_pad.empty()) {
                    push_err(errors, join_path(ppath, "anchor_pad"), "anchor_pad must be non-empty");
                }
                if (!std::isfinite(pt.declared_current_a) || pt.declared_current_a < 0.0) {
                    push_err(errors, join_path(ppath, "declared_current_a"), "declared_current_a must be >= 0");
                }
                if (!std::isfinite(pt.temp_rise_c) || pt.temp_rise_c <= 0.0) {
                    push_err(errors, join_path(ppath, "temp_rise_c"), "temp_rise_c must be > 0");
                }
                if (!std::isfinite(pt.via_diameter_um) || pt.via_diameter_um <= 0.0 ||
                    !std::isfinite(pt.via_drill_um) || pt.via_drill_um <= 0.0 ||
                    pt.via_drill_um >= pt.via_diameter_um) {
                    push_err(errors, join_path(ppath, "via_drill_um"), "require 0 < via_drill_um < via_diameter_um");
                }
                if (!std::isfinite(pt.via_plating_um) || pt.via_plating_um <= 0.0) {
                    push_err(errors, join_path(ppath, "via_plating_um"), "via_plating_um must be > 0");
                }
                if (!std::isfinite(pt.via_pitch_um) || pt.via_pitch_um <= 0.0) {
                    push_err(errors, join_path(ppath, "via_pitch_um"), "via_pitch_um must be > 0");
                }
                if (pt.min_vias < 0) {
                    push_err(errors, join_path(ppath, "min_vias"), "min_vias must be >= 0");
                }
                if (!std::isfinite(pt.parallel_sharing_factor) ||
                    pt.parallel_sharing_factor <= 0.0 || pt.parallel_sharing_factor > 1.0) {
                    push_err(errors, join_path(ppath, "parallel_sharing_factor"),
                             "parallel_sharing_factor must be in (0, 1]");
                }
            }
        }
        auto rank_of = [](PowerStageRole r) -> int {
            if (r == PowerStageRole::SwitchNode) return 3;
            if (r == PowerStageRole::InputBus || r == PowerStageRole::OutputBus) return 2;
            if (r == PowerStageRole::GroundPlane) return 1;
            return 0;
        };
        for (std::size_t a = 0; a < fam.members.size(); ++a) {
            for (std::size_t b = a + 1; b < fam.members.size(); ++b) {
                const int ra = rank_of(fam.members[a].role);
                const int rb = rank_of(fam.members[b].role);
                if (ra == 0 || rb == 0 || ra == rb) continue;
                bool shared = false;
                for (const auto& la : fam.members[a].layers) {
                    if (std::find(fam.members[b].layers.begin(), fam.members[b].layers.end(), la) !=
                        fam.members[b].layers.end()) {
                        shared = true;
                        break;
                    }
                }
                if (!shared) continue;
                const bool bad = (ra > rb) ? (fam.members[a].priority <= fam.members[b].priority)
                                           : (fam.members[b].priority <= fam.members[a].priority);
                if (bad) {
                    push_err(errors, join_path(fpath, "members"),
                             "member priorities must satisfy switch_node > input_bus/output_bus > ground_plane on shared layers");
                }
            }
        }
    }
}

void validate_sense_taps(const RoutingPlan& plan, std::vector<PlanValidationError>& errors) {
    auto valid_pad = [](const std::string& p) {
        std::string r, pin;
        return split_pad_spec(p, r, pin);
    };
    for (std::size_t i = 0; i < plan.sense_taps.size(); ++i) {
        const auto& st = plan.sense_taps[i];
        const auto path = index_path("sense_taps", i);
        if (!valid_pad(st.sense_pin))
            push_err(errors, join_path(path, "sense_pin"), "sense_pin must use REF:PIN or REF-PIN format");
        if (st.allowed_tap_pads.empty() && st.quiet_keep_away.empty())
            push_err(errors, path, "specify at least one allowed_tap_pads or quiet_keep_away rule");
        if (!std::isfinite(st.tap_radius_um) || st.tap_radius_um <= 0.0)
            push_err(errors, join_path(path, "tap_radius_um"), "tap_radius_um must be finite and > 0");

        std::set<std::string> allowed_set;
        for (std::size_t j = 0; j < st.allowed_tap_pads.size(); ++j) {
            const auto& pad = st.allowed_tap_pads[j];
            const auto ap = index_path(join_path(path, "allowed_tap_pads"), j);
            if (!valid_pad(pad)) push_err(errors, ap, "pad must use REF:PIN or REF-PIN format");
            else if (pad == st.sense_pin) push_err(errors, ap, "allowed_tap_pad cannot equal sense_pin");
            else if (!allowed_set.insert(pad).second) push_err(errors, ap, "duplicate allowed_tap_pad");
        }
        std::set<std::string> forbidden_set;
        for (std::size_t j = 0; j < st.forbidden_shared_load_pads.size(); ++j) {
            const auto& pad = st.forbidden_shared_load_pads[j];
            const auto fp = index_path(join_path(path, "forbidden_shared_load_pads"), j);
            if (!valid_pad(pad)) push_err(errors, fp, "pad must use REF:PIN or REF-PIN format");
            else if (pad == st.sense_pin) push_err(errors, fp, "forbidden pad cannot equal sense_pin");
            else if (allowed_set.count(pad)) push_err(errors, fp, "pad cannot be both allowed and forbidden");
            else if (!forbidden_set.insert(pad).second) push_err(errors, fp, "duplicate forbidden pad");
        }
        for (std::size_t j = 0; j < st.quiet_keep_away.size(); ++j) {
            const auto& q = st.quiet_keep_away[j];
            const auto qp = index_path(join_path(path, "quiet_keep_away"), j);
            if (q.net.empty() && q.zone_name.empty())
                push_err(errors, qp, "quiet_keep_away requires net or zone_name");
            if (!std::isfinite(q.min_clearance_um) || q.min_clearance_um <= 0.0)
                push_err(errors, join_path(qp, "min_clearance_um"), "min_clearance_um must be finite and > 0");
            if (!std::isfinite(q.soft_penalty) || q.soft_penalty < 0.0)
                push_err(errors, join_path(qp, "soft_penalty"), "soft_penalty must be finite and >= 0");
        }
    }
    for (std::size_t i = 0; i < plan.decoupling_loops.size(); ++i) {
        const auto& dl = plan.decoupling_loops[i];
        const auto path = index_path("decoupling_loops", i);
        if (!valid_pad(dl.ic_supply_pin))
            push_err(errors, join_path(path, "ic_supply_pin"), "ic_supply_pin must use REF:PIN or REF-PIN format");
        if (!valid_pad(dl.cap_supply_pad))
            push_err(errors, join_path(path, "cap_supply_pad"), "cap_supply_pad must use REF:PIN or REF-PIN format");
        if (!valid_pad(dl.cap_return_pad))
            push_err(errors, join_path(path, "cap_return_pad"), "cap_return_pad must use REF:PIN or REF-PIN format");
        if (!valid_pad(dl.ic_return_pin))
            push_err(errors, join_path(path, "ic_return_pin"), "ic_return_pin must use REF:PIN or REF-PIN format");
        if (!std::isfinite(dl.max_loop_mm) || dl.max_loop_mm <= 0.0)
            push_err(errors, join_path(path, "max_loop_mm"), "max_loop_mm must be finite and > 0");
        if (dl.max_detour_ratio && (!std::isfinite(*dl.max_detour_ratio) || *dl.max_detour_ratio <= 0.0))
            push_err(errors, join_path(path, "max_detour_ratio"), "max_detour_ratio must be finite and > 0");
    }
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
        } else if (k == "power_stage_pours") {
            read_bool(v, kp, out.power_stage_pours, errors);
        } else {
            push_unknown_key(errors, kp, v, "auto_planes parameter", k,
                             {"plane_specs", "plane_share_um", "solid_nets", "allow_split_planes", "auto_detect",
                              "power_stage_pours"});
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
            push_unknown_key(errors, kp, v, "escape parameter", k,
                             {"escape_planner", "escape_lanes", "target_refs", "target_classes"});
        }
    }
}

void read_pair_path(const JsonValue& v, const std::string& path, std::vector<std::array<std::string, 2>>& out,
                    std::vector<PlanValidationError>& errors) {
    out.clear();
    if (v.kind != JsonValue::Kind::Array || v.arr_val.size() < 2) {
        push_err(errors, path, "expected an array of 2 or more [P pad, N pad] entries, from the source to the load", &v);
        return;
    }
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        const std::string ip = index_path(path, i);
        std::vector<std::string> pads;
        read_string_array(v.arr_val[i], ip, pads, errors);
        if (pads.size() != 2 || pads[0].empty() || pads[1].empty())
            push_err(errors, ip, "expected [P pad, N pad], for example [\"U1-1\", \"U1-2\"]", &v.arr_val[i]);
        else
            out.push_back({pads[0], pads[1]});
    }
}

bool read_opt_string_array(const JsonValue& v, const std::string& path,
                           std::optional<std::vector<std::string>>& out,
                           std::vector<PlanValidationError>& errors) {
    if (v.kind == JsonValue::Kind::Null) {
        out = std::nullopt;
        return true;
    }
    std::vector<std::string> arr;
    if (!read_string_array(v, path, arr, errors)) return false;
    out = std::move(arr);
    return true;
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
                    } else if (rk == "path") {
                        read_pair_path(rval, rkp, rule.path, errors);
                    } else if (rk == "trunk_width_um") {
                        read_opt_double(rval, rkp, rule.trunk_width_um, errors);
                    } else if (rk == "trunk_gap_um") {
                        read_opt_double(rval, rkp, rule.trunk_gap_um, errors);
                    } else if (rk == "breakout_width_um") {
                        read_opt_double(rval, rkp, rule.breakout_width_um, errors);
                    } else if (rk == "max_breakout_mm") {
                        read_opt_double(rval, rkp, rule.max_breakout_mm, errors);
                    } else if (rk == "max_leg_length_mm") {
                        read_opt_double(rval, rkp, rule.max_leg_length_mm, errors);
                    } else if (rk == "narrow_leg_layers") {
                        read_opt_string_array(rval, rkp, rule.narrow_leg_layers, errors);
                    } else if (rk == "max_narrow_share") {
                        read_opt_double(rval, rkp, rule.max_narrow_share, errors);
                    } else if (rk == "uncoupled_length_limit_mm") {
                        read_opt_double(rval, rkp, rule.uncoupled_length_limit_mm, errors);
                    } else {
                        push_unknown_key(errors, rkp, rval, "pair_rule parameter", rk,
                                         {"name", "width_um", "gap_um", "skew_budget_mm", "skew_budget_ps", "path",
                                          "trunk_width_um", "trunk_gap_um", "breakout_width_um", "max_breakout_mm",
                                          "max_leg_length_mm", "narrow_leg_layers", "max_narrow_share",
                                          "uncoupled_length_limit_mm"});
                    }
                }
                out.pair_rules.push_back(std::move(rule));
            }
        } else if (k == "skew_budget_mm") {
            read_opt_double(v, kp, out.skew_budget_mm, errors);
        } else if (k == "skew_budget_ps") {
            read_opt_double(v, kp, out.skew_budget_ps, errors);
        } else if (k == "max_breakout_mm") {
            read_opt_double(v, kp, out.max_breakout_mm, errors);
        } else if (k == "max_leg_length_mm") {
            read_opt_double(v, kp, out.max_leg_length_mm, errors);
        } else if (k == "narrow_leg_layers") {
            read_opt_string_array(v, kp, out.narrow_leg_layers, errors);
        } else if (k == "max_narrow_share") {
            read_opt_double(v, kp, out.max_narrow_share, errors);
        } else if (k == "uncoupled_length_limit_mm") {
            read_opt_double(v, kp, out.uncoupled_length_limit_mm, errors);
        } else {
            push_unknown_key(errors, kp, v, "diff_pairs parameter", k,
                             {"mode", "pair_rules", "skew_budget_mm", "skew_budget_ps", "max_breakout_mm",
                              "max_leg_length_mm", "narrow_leg_layers", "max_narrow_share",
                              "uncoupled_length_limit_mm"});
        }
    }
}


void parse_gate_loop_pin_ref(const JsonValue& v, const std::string& path, GateLoopPinRef& out,
                             std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Object) {
        push_err(errors, path, "expected pad reference object", &v);
        return;
    }
    for (std::size_t oi = 0; oi < v.obj_keys.size(); ++oi) {
        const std::string& k = v.obj_keys[oi];
        const JsonValue& val = v.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "ref") {
            read_string(val, kp, out.ref, errors);
        } else if (k == "pin") {
            read_string(val, kp, out.pin, errors);
        } else {
            push_unknown_key(errors, kp, val, "gate-loop pad key", k, {"ref", "pin"});
        }
    }
}

void parse_gate_loops_array(const JsonValue& v, const std::string& path,
                            std::vector<GateLoopSpec>& out,
                            std::vector<PlanValidationError>& errors) {
    if (v.kind != JsonValue::Kind::Array) {
        push_err(errors, path, "expected array of gate_loop objects", &v);
        return;
    }
    out.clear();
    out.reserve(v.arr_val.size());
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        const std::string ip = index_path(path, i);
        const JsonValue& item = v.arr_val[i];
        if (item.kind != JsonValue::Kind::Object) {
            push_err(errors, ip, "expected gate_loop object", &item);
            continue;
        }
        GateLoopSpec spec;
        for (std::size_t oi = 0; oi < item.obj_keys.size(); ++oi) {
            const std::string& k = item.obj_keys[oi];
            const JsonValue& val = item.obj_vals[oi];
            const std::string kp = join_path(ip, k);
            if (k == "name") {
                read_string(val, kp, spec.name, errors);
            } else if (k == "drive_net") {
                read_string(val, kp, spec.drive_net, errors);
            } else if (k == "gate_net") {
                read_string(val, kp, spec.gate_net, errors);
            } else if (k == "series_resistor_ref") {
                read_string(val, kp, spec.series_resistor_ref, errors);
            } else if (k == "return_net") {
                read_string(val, kp, spec.return_net, errors);
            } else if (k == "driver_pad") {
                parse_gate_loop_pin_ref(val, kp, spec.driver_pad, errors);
            } else if (k == "gate_pad") {
                parse_gate_loop_pin_ref(val, kp, spec.gate_pad, errors);
            } else if (k == "source_pad") {
                parse_gate_loop_pin_ref(val, kp, spec.source_pad, errors);
            } else if (k == "driver_return_pad") {
                parse_gate_loop_pin_ref(val, kp, spec.driver_return_pad, errors);
            } else if (k == "max_separation_um") {
                read_double(val, kp, spec.max_separation_um, errors);
            } else if (k == "same_layer_only") {
                read_bool(val, kp, spec.same_layer_only, errors);
            } else if (k == "endpoint_return_via_radius_um") {
                read_double(val, kp, spec.endpoint_return_via_radius_um, errors);
            } else if (k == "max_loop_area_mm2") {
                read_double(val, kp, spec.max_loop_area_mm2, errors);
            } else {
                push_unknown_key(errors, kp, val, "gate_loop parameter", k,
                                 {"name", "drive_net", "gate_net", "series_resistor_ref", "return_net",
                                  "driver_pad", "gate_pad", "source_pad", "driver_return_pad",
                                  "max_separation_um", "same_layer_only", "endpoint_return_via_radius_um",
                                  "max_loop_area_mm2"});
            }
        }
        out.push_back(std::move(spec));
    }
}

void write_gate_loop_pin_json(std::ostringstream& os, const GateLoopPinRef& pin) {
    os << "{\"ref\": " << json_escape(pin.ref) << ", \"pin\": " << json_escape(pin.pin) << "}";
}

void read_track_targets(const JsonValue& array, const std::string& path, RouteStageParams& out,
                        std::vector<PlanValidationError>& errors) {
    if (array.kind != JsonValue::Kind::Array) {
        push_err(errors, path, "expected an array", &array);
        return;
    }
    for (const auto& obj : array.arr_val) {
        const auto at = index_path(path, out.track_targets.size());
        auto& t = out.track_targets.emplace_back();
        if (obj.kind != JsonValue::Kind::Object) {
            push_err(errors, at, "expected a track target", &obj);
            continue;
        }
        for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
            const auto& k = obj.obj_keys[i];
            const auto& v = obj.obj_vals[i];
            const auto kp = join_path(at, k);
            if (k == "minimum_um") read_double(v, kp, t.minimum_um, errors);
            else if (k == "nominal_um") read_double(v, kp, t.nominal_um, errors);
            else if (k == "name") read_string(v, kp, t.name, errors);
            else if (k == "kind") read_string(v, kp, t.kind, errors);
            else if (k == "class") read_string(v, kp, t.net_class, errors);
            else if (k == "other_class") read_string(v, kp, t.other_class, errors);
            else if (k == "part") read_string(v, kp, t.part, errors);
            else if (k == "layer") read_string(v, kp, t.layer, errors);
            else if (k == "area") read_string(v, kp, t.area, errors);
            else push_unknown_key(errors, kp, v, "track target", k,
                                  {"name", "kind", "minimum_um", "nominal_um", "class", "other_class", "part", "layer", "area"});
            if (v.kind == JsonValue::Kind::String && v.str_val.find_first_not_of(" \t\r\n") == std::string::npos)
                push_err(errors, kp, "expected a non-empty name", &v);
        }
    }
}

void check_track_targets(const RouteStageParams& route, const std::string& path,
                         std::vector<PlanValidationError>& errors) {
    std::set<std::string> names;
    for (std::size_t i = 0; i < route.track_targets.size(); ++i) {
        const auto at = index_path(join_path(path, "track_targets"), i);
        const auto& t = route.track_targets[i];
        if (t.name.empty() || !names.insert(t.name).second)
            push_err(errors, at + ".name", "each track target needs a unique name");
        if (!valid_length_um(t.minimum_um) || t.minimum_um <= 0)
            push_err(errors, at + ".minimum_um", "expected a positive length");
        if (!valid_length_um(t.nominal_um) || t.nominal_um <= 0 || t.nominal_um < t.minimum_um)
            push_err(errors, at + ".nominal_um", "expected a positive length at or above the minimum");
        if (t.kind != "width" && t.kind != "pair" && t.kind != "part" && t.kind != "edge")
            push_err(errors, at + ".kind", "expected width, pair, part or edge");
        if ((t.kind == "width" || t.kind == "pair") != !t.net_class.empty())
            push_err(errors, at + ".class", "only width and pair targets require a class");
        if ((t.kind == "pair") != !t.other_class.empty())
            push_err(errors, at + ".other_class", "only a pair target requires another class");
        if ((t.kind == "part") != !t.part.empty())
            push_err(errors, at + ".part", "only a part target requires a reference");
        if (t.kind != "width" && (!t.layer.empty() || !t.area.empty()))
            push_err(errors, at, "only a width target can specify a layer or a rule area");
    }
}

void write_track_targets(std::ostringstream& os, const RouteStageParams& p) {
    if (p.track_targets.empty()) return;
    os << "        \"track_targets\": [";
    for (std::size_t i = 0; i < p.track_targets.size(); ++i) {
        const auto& t = p.track_targets[i];
        os << (i ? ", " : "") << "{\"name\": " << json_escape(t.name) << ", \"kind\": " << json_escape(t.kind)
           << ", \"minimum_um\": " << json_double(t.minimum_um) << ", \"nominal_um\": " << json_double(t.nominal_um);
        if (!t.net_class.empty()) os << ", \"class\": " << json_escape(t.net_class);
        if (!t.other_class.empty()) os << ", \"other_class\": " << json_escape(t.other_class);
        if (!t.part.empty()) os << ", \"part\": " << json_escape(t.part);
        if (!t.layer.empty()) os << ", \"layer\": " << json_escape(t.layer);
        if (!t.area.empty()) os << ", \"area\": " << json_escape(t.area);
        os << "}";
    }
    os << "],\n";
}

void read_clearance_scale(const JsonValue& v, const std::string& path, RouteStageParams& out,
                          std::vector<PlanValidationError>& errors) {
    double scale = 0;
    if (!read_double(v, path, scale, errors)) return;
    if (scale < 1.0) {
        push_err(errors, path, "clearance_scale must be at least 1", &v);
        return;
    }
    out.clearance_scale = scale;
}

void parse_route_params(const JsonValue& obj, const std::string& path, RouteStageParams& out,
                        std::vector<PlanValidationError>& errors) {
    for (std::size_t oi = 0; oi < obj.obj_keys.size(); ++oi) {
        const std::string& k = obj.obj_keys[oi];
        const JsonValue& v = obj.obj_vals[oi];
        const std::string kp = join_path(path, k);
        if (k == "wide_batch") {
            if (read_bool(v, kp, out.wide_batch, errors)) out.wide_batch_explicit = true;
        } else if (k == "parallel_astar") {
            read_bool(v, kp, out.parallel_astar, errors);
        } else if (k == "global_route") {
            read_bool(v, kp, out.global_route, errors);
        } else if (k == "bus_corridors") {
            read_bool(v, kp, out.bus_corridors, errors);
        } else if (k == "guide_layers") {
            read_string_array(v, kp, out.guide_layers, errors);
        } else if (k == "guide_mode") {
            read_string(v, kp, out.guide_mode, errors);
        } else if (k == "place_mode") {
            read_string(v, kp, out.place_mode, errors);
        } else if (k == "place_rounds") {
            read_int(v, kp, out.place_rounds, errors);
        } else if (k == "floorplan") {
            read_string(v, kp, out.floorplan, errors);
        } else if (k == "portfolio") {
            read_int(v, kp, out.portfolio, errors);
        } else if (k == "threads") {
            read_int(v, kp, out.threads, errors);
        } else if (k == "max_iterations") {
            if (read_int(v, kp, out.max_iterations, errors)) out.max_iterations_explicit = true;
        } else if (k == "track_targets") {
            read_track_targets(v, kp, out, errors);
        } else if (k == "clearance_scale") {
            read_clearance_scale(v, kp, out, errors);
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
            push_unknown_key(errors, kp, v, "route parameter", k,
                             {"wide_batch", "parallel_astar", "global_route", "portfolio",
                              "bus_corridors", "guide_layers", "guide_mode", "place_mode", "place_rounds", "floorplan", "threads",
                              "max_iterations", "track_targets", "clearance_scale", "net_patterns", "protect_nets", "incremental"});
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
                PlanLengthMatchGroupSpec group;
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
                    } else if (gk == "driver") {
                        read_string(gval, gkp, group.driver, errors);
                    } else if (gk == "receivers") {
                        read_string_array(gval, gkp, group.receivers, errors);
                    } else if (gk == "max_diff_mm") {
                        read_opt_double(gval, gkp, group.max_diff_mm, errors);
                    } else if (gk == "max_diff_ps") {
                        read_opt_double(gval, gkp, group.max_diff_ps, errors);
                    } else {
                        push_unknown_key(errors, gkp, gval, "length_match group parameter", gk,
                                         {"name", "net_patterns", "target_mm", "target_ps", "tolerance_mm",
                                          "tolerance_ps", "driver", "receivers", "max_diff_mm", "max_diff_ps"});
                    }
                }
                out.groups.push_back(std::move(group));
            }
        } else {
            push_unknown_key(errors, kp, v, "length_match parameter", k,
                             {"time_matching", "tolerance_mm", "tolerance_ps", "groups"});
        }
    }
}

void read_teardrop_settings(const JsonValue& value, const std::string& path, std::string& text,
                            std::vector<PlanValidationError>& errors) {
    if (value.kind == JsonValue::Kind::Object) {
        // Normalize the object to the same setting list used by the IPC plugin.
        for (std::size_t i = 0; i < value.obj_keys.size(); ++i) {
            const auto& key = value.obj_keys[i];
            const auto& field = value.obj_vals[i];
            const auto invalid = [&] { push_err(errors, join_path(path, key), "Invalid teardrop value", &field); };
            if (key.find_first_of(",=") != std::string::npos) return invalid();
            if (!text.empty()) text += ",";
            text += key + "=";
            auto append = [&](const JsonValue& part) {
                if (part.kind == JsonValue::Kind::Bool) text += part.bool_val ? "yes" : "no";
                else if (part.kind == JsonValue::Kind::Number) text += json_double(part.num_val);
                else if (part.kind == JsonValue::Kind::String && part.str_val.find(',') == std::string::npos)
                    text += part.str_val;
                else return false;
                return true;
            };
            if (field.kind == JsonValue::Kind::Array) {
                for (std::size_t j = 0; j < field.arr_val.size(); ++j) {
                    if (j) text += key == "region_bbox_um" ? ":" : ";";
                    if (!append(field.arr_val[j])) return invalid();
                }
            } else if (!append(field)) return invalid();
        }
    } else if (!read_string(value, path, text, errors)) return;
    try {
        parse_teardrop_options(text);
    } catch (const std::invalid_argument& e) {
        push_err(errors, path, e.what(), &value);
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
        } else if (k == "teardrop_options") {
            read_teardrop_settings(v, kp, out.teardrop_options, errors);
        } else if (k == "drop_dangling") {
            read_bool(v, kp, out.drop_dangling, errors);
        } else {
            push_unknown_key(errors, kp, v, "cleanup_hygiene parameter", k,
                             {"cleanup", "via_reduce", "teardrops", "teardrop_options", "drop_dangling"});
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
        } else if (k == "decoupling_mm_by_class") {
            if (v.kind != JsonValue::Kind::Object) {
                push_err(errors, kp, "Specify an object with a distance for each net class.", &v);
                continue;
            }
            for (std::size_t i = 0; i < v.obj_keys.size(); ++i) {
                const auto& cls = v.obj_keys[i];
                double mm;
                if (read_double(v.obj_vals[i], join_path(kp, cls), mm, errors))
                    out.decoupling_mm_by_class.emplace(cls, mm);
            }
        } else {
            push_unknown_key(errors, kp, v, "verify parameter", k,
                             {"require_zero_drc", "min_routed_ratio", "refill_zones", "decoupling_mm_by_class"});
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
// Built-in stage adapters, connectivity, and existing-copper helpers
// ---------------------------------------------------------------------------

void expand_net_patterns(const Board& board, const std::vector<std::string>& patterns,
                         std::vector<std::string>& out, bool include_unmatched = true) {
    std::set<std::string> seen(out.begin(), out.end());
    for (const std::string& pat : patterns) {
        bool matched_any = false;
        for (const Net& net : board.nets) {
            if (glob_match(pat, net.name)) {
                matched_any = true;
                if (seen.insert(net.name).second) out.push_back(net.name);
            }
        }
        if (include_unmatched && !matched_any && seen.insert(pat).second) {
            out.push_back(pat);
        }
    }
}

LayerSpan resolved_fixed_via_span(const Board& board, const FixedVia& fv) {
    const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
    const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
    return has_override && !vp.has_tertiary() ? resolve_via_span(board, fv) : effective_via_span(board, fv);
}

// The route verifier compares new copper with pads. Check each pair of static pads once.
std::vector<Violation> check_pad_pairs(const Board& board, const RouterOptions& raw) {
    std::vector<Violation> out;
    const auto policy = detail::PolicyContext::build(board, raw);
    std::vector<Box> boxes;
    for (const Pad& pad : board.pads) {
        Box box;
        for (const auto& c : pad.copper) box.add(c.shape.bbox());
        const double clearance = std::max({detail::net_clearance(board, pad.net, raw),
                                           policy.global_max_hard_ka, policy.global_max_dru_clearance, kZeroGap});
        boxes.push_back(box.inflated(clearance));
    }
    detail::SpatialIndex index;
    index.build(boxes, 2000.0);
    for (std::size_t i = 0; i < board.pads.size(); ++i) {
        const Pad& a = board.pads[i];
        index.query(boxes[i], [&](int other) {
            if (static_cast<std::size_t>(other) <= i) return;
            const Pad& b = board.pads[other];
            if (a.net >= 0 && a.net == b.net) return;
            const double base = std::max(detail::net_clearance(board, a.net, raw),
                                         detail::net_clearance(board, b.net, raw));
            for (const auto& x : a.copper) {
                for (const auto& y : b.copper) {
                    if (x.layer >= 0 && y.layer >= 0 && x.layer != y.layer) continue;
                    const int layer = std::max(x.layer, y.layer);
                    const double need = policy.effective_pair_clearance_span(
                        a.net, b.net, std::max(0, layer), layer < 0 ? static_cast<int>(board.layers.size()) - 1 : layer,
                        x.shape, y.shape, base, 0.0, x.layer < 0 ? DruItemType::PTH : DruItemType::Pad,
                        y.layer < 0 ? DruItemType::PTH : DruItemType::Pad);
                    const double gap = dist_shape_shape(x.shape, y.shape);
                    if (gap <= kZeroGap || gap < need - 1e-3) {
                        out.push_back({"pad clearance between " + a.ref + "." + a.pin + " and " + b.ref + "." + b.pin,
                                       a.net, b.net, a.pos});
                        return;
                    }
                }
            }
        });
    }
    return out;
}

std::vector<Violation> check_retained_existing_violations(const Board& board, const RouteResult& result,
                                                        const RouterOptions& verify_opt) {
    Board written = detail::board_as_written(board, result);
    RouterOptions raw = verify_opt;
    raw.clearance_margin_um = 0.0;
    raw.routed_margin_um = 0.0;
    auto out = check_pad_pairs(board, raw);
    if (written.fixed_wires.empty() && written.fixed_vias.empty()) return out;

    // Check retained existing copper using the span-aware verify_routes() path by promoting
    // retained net-owned fixed wires (>= 2 pts, matching write_ses) and fixed vias (preserving
    // per-via span overrides and backdrilled effective copper spans) into a temporary RouteResult.
    Board base = written;
    base.fixed_wires.clear();
    base.fixed_vias.clear();
    // verify_routes(board, result, verify_opt) already checks board.via_span_rules on the real
    // fixed vias; clear via_span_rules here so synthetic effective-span clones check copper/drill
    // clearance without double-reporting or flagging synthetic Blind clones as forbidden drill pairs.
    base.via_span_rules = ViaSpanRules{};

    RouteResult existing_as_routed;
    existing_as_routed.nets.resize(base.nets.size());
    bool any_item = false;

    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.pts.size() < 2) continue;  // write_ses omits fixed paths with fewer than 2 points
        if (fw.net < 0 || fw.net >= static_cast<int>(base.nets.size())) {
            base.fixed_wires.push_back(fw);
            continue;
        }
        RoutedWire rw;
        rw.layer = fw.layer;
        rw.width = fw.width;
        rw.pts = fw.pts;
        existing_as_routed.nets[static_cast<std::size_t>(fw.net)].wires.push_back(std::move(rw));
        any_item = true;
    }

    struct BackdrilledCheck {
        int net = -1;
        Vec2 pos;
        double drill = 0.0;
        LayerSpan raw_span{-1, -1};
        LayerSpan eff_span{-1, -1};
    };
    std::vector<BackdrilledCheck> backdrilled_vias;

    for (const FixedVia& fv : written.fixed_vias) {
        if (fv.net < 0 || fv.net >= static_cast<int>(base.nets.size()) || fv.padstack < 0 ||
            fv.padstack >= static_cast<int>(written.vias.size())) {
            base.fixed_vias.push_back(fv);
            continue;
        }
        int padstack_idx = fv.padstack;
        const bool has_override = fv.layer_from >= 0 || fv.layer_to >= 0 || fv.kind != ViaKind::Through;
        if (written.vias[static_cast<std::size_t>(fv.padstack)].has_tertiary()) {
            // The verifier needs both tools and the plated interval on the original padstack.
            base.via_span_rules.backdrill_allowed = true;
        } else if (has_override) {
            ViaPadstack vp = written.vias[static_cast<std::size_t>(fv.padstack)];
            const LayerSpan fspan = resolve_via_span(written, fv);
            vp.layer_from = fspan.from;
            vp.layer_to = fspan.to;
            vp.top = fspan.from;
            vp.bot = fspan.to;
            vp.kind = resolve_via_kind(written, fv);
            // Instance override supersedes padstack backdrill metadata.
            vp.backdrill_from = -1;
            vp.backdrill_to = -1;
            padstack_idx = static_cast<int>(base.vias.size());
            base.vias.push_back(std::move(vp));
        } else {
            const ViaPadstack& orig_vp = written.vias[static_cast<std::size_t>(fv.padstack)];
            const LayerSpan raw_span = resolve_via_span(written, orig_vp);
            const LayerSpan eff_span = effective_via_span(written, orig_vp);
            if (eff_span != raw_span && eff_span.well_formed()) {
                // Verify copper against the effective backdrilled span while checking drill
                // clearances separately on the backdrilled-away layers (raw_span \ eff_span).
                ViaPadstack vp = orig_vp;
                vp.layer_from = eff_span.from;
                vp.layer_to = eff_span.to;
                vp.top = eff_span.from;
                vp.bot = eff_span.to;
                vp.backdrill_from = -1;
                vp.backdrill_to = -1;
                const int nl = static_cast<int>(written.layers.size());
                if (eff_span.from == 0 && eff_span.to == nl - 1) {
                    vp.kind = ViaKind::Through;
                } else if (eff_span.from == 0 || eff_span.to == nl - 1) {
                    vp.kind = ViaKind::Blind;
                } else {
                    vp.kind = ViaKind::Buried;
                }
                padstack_idx = static_cast<int>(base.vias.size());
                base.vias.push_back(std::move(vp));
                if (orig_vp.drill > 0.0) {
                    backdrilled_vias.push_back({fv.net, fv.pos, orig_vp.drill, raw_span, eff_span});
                }
            }
        }
        existing_as_routed.nets[static_cast<std::size_t>(fv.net)].vias.push_back({padstack_idx, fv.pos});
        any_item = true;
    }

    if (!any_item) return out;
    const auto fixed = verify_routes(base, existing_as_routed, raw);
    out.insert(out.end(), fixed.begin(), fixed.end());

    // Check drill clearance on backdrilled-away layers (raw_span \ eff_span) against foreign pads
    // and wires so removed copper never triggers false shorts while drill rules remain enforced.
    constexpr double kTol = 1e-3;
    for (const BackdrilledCheck& bd : backdrilled_vias) {
        const double drill_need = bd.drill / 2.0 + raw.hole_clearance_um - kTol;
        auto in_removed_layers = [&](int layer) -> bool {
            if (layer < 0) return true;
            return bd.raw_span.contains(layer) && !bd.eff_span.contains(layer);
        };
        for (const Pad& pad : written.pads) {
            if (pad.net == bd.net && pad.net >= 0) continue;
            for (const LayerShape& cs : pad.copper) {
                if (!in_removed_layers(cs.layer)) continue;
                if (dist_point_shape(bd.pos, cs.shape) < drill_need) {
                    out.push_back({"backdrilled via hole too close to copper", bd.net, pad.net, bd.pos});
                    break;
                }
            }
        }
        for (const FixedWire& fw : written.fixed_wires) {
            if (fw.pts.size() < 2 || (fw.net == bd.net && fw.net >= 0) || !in_removed_layers(fw.layer)) continue;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                if (dist_point_shape(bd.pos, Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width / 2.0)) < drill_need) {
                    out.push_back({"backdrilled via hole too close to wire", bd.net, fw.net, bd.pos});
                    break;
                }
            }
        }
    }
    return out;
}

struct CopperItem {
    LayerSpan span{-1, -1};  // {-1, -1} means all layers
    Shape shape;
    Box box;
    int pad = -1;  // 0..P-1 for on-board pads of this net, else -1
};

// Return the point on `shape` closest to `target` (exact for Circle/Capsule, vertex/edge projection
// for Polygon). Used to verify an obstacle-clear line from an item to a sampled filled cell centre.
Vec2 closest_point_on_shape(Vec2 target, const Shape& shape) {
    if (dist_point_shape(target, shape) <= kZeroGap) return target;
    switch (shape.kind) {
        case Shape::Kind::Circle: {
            const Vec2 d = target - shape.a;
            const double len = norm(d);
            if (len <= kZeroGap) return shape.a;
            return shape.a + d * (std::min(len, shape.r) / len);
        }
        case Shape::Kind::Capsule: {
            const Vec2 ab = shape.b - shape.a;
            const double ab2 = ab.x * ab.x + ab.y * ab.y;
            double t = 0.0;
            if (ab2 > 0.0) {
                t = std::clamp(((target.x - shape.a.x) * ab.x + (target.y - shape.a.y) * ab.y) / ab2, 0.0, 1.0);
            }
            const Vec2 spine = shape.a + ab * t;
            const Vec2 d = target - spine;
            const double len = norm(d);
            if (len <= kZeroGap) return spine;
            return spine + d * (std::min(len, shape.r) / len);
        }
        case Shape::Kind::Polygon: {
            if (shape.pts.empty()) return target;
            Vec2 best = shape.pts[0];
            double best_d2 = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < shape.pts.size(); ++i) {
                const Vec2 a = shape.pts[i];
                const Vec2 b = shape.pts[(i + 1) % shape.pts.size()];
                const Vec2 ab = b - a;
                const double ab2 = ab.x * ab.x + ab.y * ab.y;
                double t = 0.0;
                if (ab2 > 0.0) {
                    t = std::clamp(((target.x - a.x) * ab.x + (target.y - a.y) * ab.y) / ab2, 0.0, 1.0);
                }
                const Vec2 p = a + ab * t;
                const Vec2 d = target - p;
                const double d2 = d.x * d.x + d.y * d.y;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best = p;
                }
            }
            return best;
        }
    }
    return target;
}

// Check each interval between boundary crossings. A notch can fit between two samples.
bool inside_zone_edge(Vec2 a, Vec2 b, const Shape& zone, const Board& board) {
    std::vector<double> cuts;
    auto split = [&](const std::vector<Vec2>& ring) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            if (!segments_intersect(a, b, ring[i], ring[(i + 1) % ring.size()])) continue;
            // Both endpoints can lie on the rim of a notch. Check the interval
            // between them even if the segment has no interior crossing.
            if (cuts.empty()) cuts = {0, 1};
            detail::split_round_boundary(a, b, Shape::polygon(ring), cuts);
            break;
        }
    };
    split(zone.pts);
    for (const auto& ring : board.boundaries) split(ring);
    if (cuts.empty()) return true;  // Both endpoints passed the point check.
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 1; i < cuts.size(); ++i) {
        if (cuts[i] == cuts[i - 1]) continue;
        const Vec2 p = a + (b - a) * ((cuts[i - 1] + cuts[i]) / 2);
        if (dist_point_shape(p, zone) > kZeroGap || (!board.boundaries.empty() && !board.inside_outline(p)))
            return false;
    }
    return true;
}

struct ZoneFill {
    int layer;
    Shape polygon;
    double clearance;
    double thickness;
    const PlannedPlaneZone* plan = nullptr;

    double step() const {
        const Box b = polygon.bbox();
        return std::max({100.0, thickness, (b.x1 - b.x0) / 160, (b.y1 - b.y0) / 160});
    }
};

// A contact point has its own union-find entry. Only the two flood fills can join it
// to copper. An overlap of outlines alone gives no connection through a window or a keepout.
void add_zone_contacts(const ZoneFill& a, const ZoneFill& b, std::vector<CopperItem>& items) {
    if (a.layer != b.layer) return;
    const Box x = a.polygon.bbox(), y = b.polygon.bbox();
    const Box overlap{std::max(x.x0, y.x0), std::max(x.y0, y.y0), std::min(x.x1, y.x1), std::min(x.y1, y.y1)};
    if (overlap.empty()) return;
    auto contact = [&](Vec2 p) {
        if (dist_point_shape(p, a.polygon) > kZeroGap || dist_point_shape(p, b.polygon) > kZeroGap) return;
        items.push_back({{a.layer, a.layer}, Shape::circle(p, 0), {p.x, p.y, p.x, p.y}});
    };
    contact({(overlap.x0 + overlap.x1) / 2, (overlap.y0 + overlap.y1) / 2});
    const double step = std::min(a.step(), b.step());
    auto edges = [&](const Shape& from, const Shape& to) {
        for (std::size_t i = 0; i < from.pts.size(); ++i) {
            const Vec2 u = from.pts[i], v = from.pts[(i + 1) % from.pts.size()];
            std::vector<double> cuts{0, 1};
            detail::split_round_boundary(u, v, to, cuts);
            for (const auto& hole : from.holes) detail::split_round_boundary(u, v, hole, cuts);
            for (const auto& hole : to.holes) detail::split_round_boundary(u, v, hole, cuts);
            std::sort(cuts.begin(), cuts.end());
            for (std::size_t k = 1; k < cuts.size(); ++k) {
                if (cuts[k] == cuts[k - 1]) continue;
                contact(u + (v - u) * cuts[k]);
                // A keepout can cover the midpoint of a common edge. Sample the
                // rest of the edge at the resolution of the finer fill.
                const Vec2 start = u + (v - u) * cuts[k - 1];
                const Vec2 delta = (v - u) * (cuts[k] - cuts[k - 1]);
                if (dist_point_shape(start + delta * 0.5, to) > kZeroGap) continue;
                const int n = std::max(1, static_cast<int>(std::ceil(norm(delta) / step)));
                for (int j = 0; j < n; ++j) contact(start + delta * ((j + 0.5) / n));
            }
        }
    };
    edges(a.polygon, b.polygon);
    edges(b.polygon, a.polygon);
}

// Flood-fill a plane/zone polygon on `zone_layer` after subtracting cutouts, window holes,
// blocking copper keepouts, and foreign copper inflated by `clearance_um` (accelerated with a
// SpatialIndex), uniting items of net `ni` only when an obstacle-clear path joins the item to the
// same connected filled copper island.
template <typename FindFn, typename UniteFn>
void unite_zone_components(const Board& board, const Board& written, const RouteResult& result,
                           std::size_t ni, const ZoneFill& zone, const std::vector<CopperItem>& items,
                           FindFn&& find, UniteFn&& unite) {
    const int zone_layer = zone.layer;
    const Shape& zone_poly = zone.polygon;
    const auto* plan = zone.plan;
    if (zone_poly.pts.size() < 3 || zone_layer < 0 || zone_layer >= static_cast<int>(board.layers.size())) return;
    const Box zb = zone_poly.bbox();
    if (zb.x0 >= zb.x1 || zb.y0 >= zb.y1) return;

    const LayerSpan zspan{zone_layer, zone_layer};
    // Fast skip: if fewer than two distinct union-find components overlap this zone's bbox on
    // `zone_layer`, the zone cannot unite any new components.
    int first_root = -1;
    bool has_two_components = false;
    std::vector<std::size_t> candidate_items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (!spans_overlap(items[i].span, zspan)) continue;
        const Box ib = items[i].box.inflated(kZeroGap);
        if (ib.x1 < zb.x0 || zb.x1 < ib.x0 || ib.y1 < zb.y0 || zb.y1 < ib.y0) continue;
        candidate_items.push_back(i);
        const int r = find(static_cast<int>(i));
        if (first_root < 0) first_root = r;
        else if (r != first_root) has_two_components = true;
    }
    if (!has_two_components) return;

    const double clr = std::max(0.0, zone.clearance);

    struct ZoneObs {
        Shape shape;
        double clearance = 0.0;
    };
    std::vector<ZoneObs> obs;
    std::vector<Box> obs_boxes;
    auto add_obs = [&](const Shape& s, double item_clr) {
        const Box b = s.bbox().inflated(item_clr + 1.0);
        if (b.x1 < zb.x0 || zb.x1 < b.x0 || b.y1 < zb.y0 || zb.y1 < b.y0) return;
        obs.push_back({s, item_clr});
        obs_boxes.push_back(b);
    };

    for (const Shape& hole : zone_poly.holes) add_obs(hole, 0.0);
    for (const Shape& cut : board.cutouts) add_obs(cut, clr);
    for (const Keepout& ko : board.keepouts) {
        if (ko.kind != Keepout::Kind::All && ko.kind != Keepout::Kind::Wire) continue;
        if (ko.allowed_net == static_cast<int>(ni)) continue;
        if (ko.layer >= 0 && ko.layer != zone_layer) continue;
        add_obs(ko.shape, clr);
    }
    for (const Pad& pad : board.pads) {
        double gap = clr;
        if (pad.net == static_cast<int>(ni)) {
            // Without a refill, no spoke can prove contact across the thermal gap.
            if (!plan || plan->connect_pads_mode == "yes") continue;
            if (plan->connect_pads_mode == "thru_hole_only" &&
                std::all_of(pad.copper.begin(), pad.copper.end(),
                            [&](const LayerShape& cs) { return cs.layer == zone_layer; })) continue;
            gap = plan->thermal_gap_um;
        }
        for (const LayerShape& cs : pad.copper) {
            if (cs.layer < 0 || cs.layer == zone_layer) add_obs(cs.shape, gap);
        }
    }
    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.net == static_cast<int>(ni) || fw.layer != zone_layer || fw.pts.size() < 2) continue;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            add_obs(Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width / 2.0), clr);
        }
    }
    for (const FixedVia& fv : written.fixed_vias) {
        if (fv.net == static_cast<int>(ni) || fv.padstack < 0 ||
            fv.padstack >= static_cast<int>(board.vias.size())) {
            continue;
        }
        if (!spans_overlap(resolved_fixed_via_span(board, fv), zspan)) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        add_obs(Shape::circle(fv.pos, vp.diameter / 2.0), clr);
    }
    for (std::size_t oi = 0; oi < result.nets.size() && oi < board.nets.size(); ++oi) {
        if (oi == ni) continue;
        for (const RoutedWire& rw : result.nets[oi].wires) {
            if (rw.layer != zone_layer || rw.pts.size() < 2) continue;
            for (std::size_t k = 0; k + 1 < rw.pts.size(); ++k) {
                add_obs(Shape::capsule(rw.pts[k], rw.pts[k + 1], rw.width / 2.0), clr);
            }
        }
        for (const RoutedVia& rv : result.nets[oi].vias) {
            if (rv.padstack < 0 || rv.padstack >= static_cast<int>(board.vias.size())) continue;
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(rv.padstack)];
            if (!spans_overlap(effective_via_span(board, vp), zspan)) continue;
            add_obs(Shape::circle(rv.pos, vp.diameter / 2.0), clr);
        }
    }

    detail::SpatialIndex oidx;
    if (!obs_boxes.empty()) {
        oidx.build(obs_boxes, 2000.0);
    }

    const double w = zb.x1 - zb.x0;
    const double h = zb.y1 - zb.y0;
    const double step = zone.step();
    const int nx = std::max(1, std::min(160, static_cast<int>(std::ceil(w / step))));
    const int ny = std::max(1, std::min(160, static_cast<int>(std::ceil(h / step))));
    const double dx = w / nx;
    const double dy = h / ny;

    auto cell_center = [&](int ix, int iy) -> Vec2 {
        return {zb.x0 + (ix + 0.5) * dx, zb.y0 + (iy + 0.5) * dy};
    };

    auto blocks = [](double distance, double clearance) {
        return distance <= kZeroGap || distance <= clearance - kZeroGap;
    };
    auto point_clear = [&](Vec2 p) -> bool {
        if (dist_point_shape(p, zone_poly) > kZeroGap) return false;
        if (!board.boundaries.empty() && !board.inside_outline(p)) return false;
        if (obs.empty()) return true;
        bool blocked = false;
        oidx.query(Box{p.x, p.y, p.x, p.y}, [&](int idx) {
            if (blocked) return;
            const ZoneObs& o = obs[static_cast<std::size_t>(idx)];
            if (blocks(dist_point_shape(p, o.shape), o.clearance)) blocked = true;
        });
        return !blocked;
    };

    auto edge_clear = [&](Vec2 a, Vec2 b) -> bool {
        if (!inside_zone_edge(a, b, zone_poly, board)) return false;
        if (obs.empty()) return true;
        const Shape seg = Shape::capsule(a, b, 0.0);
        const Box sb = seg.bbox();
        bool blocked = false;
        oidx.query(sb, [&](int idx) {
            if (blocked) return;
            const ZoneObs& o = obs[static_cast<std::size_t>(idx)];
            if (blocks(dist_segment_shape(a, b, o.shape), o.clearance)) blocked = true;
        });
        return !blocked;
    };

    const std::size_t ncells = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    std::vector<uint8_t> filled(ncells, 0);
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = 0; ix < nx; ++ix) {
            filled[static_cast<std::size_t>(iy * nx + ix)] = point_clear(cell_center(ix, iy));
        }
    }

    std::vector<int> comp(ncells, -1);
    int num_comps = 0;
    std::queue<std::pair<int, int>> q;
    const int dir_x[4] = {1, -1, 0, 0};
    const int dir_y[4] = {0, 0, 1, -1};
    for (int iy = 0; iy < ny; ++iy) {
        for (int ix = 0; ix < nx; ++ix) {
            const std::size_t idx =
                static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(ix);
            if (!filled[idx] || comp[idx] >= 0) continue;
            const int cid = num_comps++;
            comp[idx] = cid;
            q.push({ix, iy});
            while (!q.empty()) {
                const auto [cx, cy] = q.front();
                q.pop();
                const Vec2 pc = cell_center(cx, cy);
                for (int d = 0; d < 4; ++d) {
                    const int tx = cx + dir_x[d];
                    const int ty = cy + dir_y[d];
                    if (tx < 0 || tx >= nx || ty < 0 || ty >= ny) continue;
                    const std::size_t tidx =
                        static_cast<std::size_t>(ty) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(tx);
                    if (!filled[tidx] || comp[tidx] >= 0) continue;
                    if (!edge_clear(pc, cell_center(tx, ty))) continue;
                    comp[tidx] = cid;
                    q.push({tx, ty});
                }
            }
        }
    }
    if (num_comps == 0) return;

    std::vector<int> comp_first_item(static_cast<std::size_t>(num_comps), -1);
    for (const std::size_t i : candidate_items) {
        const Box ib = items[i].box.inflated(kZeroGap);
        const int ix0 = std::max(0, static_cast<int>(std::floor((ib.x0 - zb.x0) / dx)));
        const int ix1 = std::min(nx - 1, static_cast<int>(std::floor((ib.x1 - zb.x0) / dx)));
        const int iy0 = std::max(0, static_cast<int>(std::floor((ib.y0 - zb.y0) / dy)));
        const int iy1 = std::min(ny - 1, static_cast<int>(std::floor((ib.y1 - zb.y0) / dy)));
        for (int iy = iy0; iy <= iy1; ++iy) {
            for (int ix = ix0; ix <= ix1; ++ix) {
                const std::size_t cidx =
                    static_cast<std::size_t>(iy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(ix);
                const int cid = comp[cidx];
                if (cid < 0) continue;
                const Shape cell_rect =
                    Shape::rect(zb.x0 + ix * dx, zb.y0 + iy * dy, zb.x0 + (ix + 1) * dx, zb.y0 + (iy + 1) * dy);
                if (dist_shape_shape(cell_rect, items[i].shape) > kZeroGap) continue;
                const Vec2 pc = cell_center(ix, iy);
                // Require an obstacle-clear line from the closest contact point on the item to the
                // verified cell centre so a thin keepout inside a coarse cell cannot bridge islands.
                const Vec2 contact = closest_point_on_shape(pc, items[i].shape);
                if (!point_clear(contact) || !edge_clear(contact, pc)) continue;
                if (comp_first_item[static_cast<std::size_t>(cid)] < 0) {
                    comp_first_item[static_cast<std::size_t>(cid)] = static_cast<int>(i);
                } else {
                    unite(static_cast<int>(i), comp_first_item[static_cast<std::size_t>(cid)]);
                }
            }
        }
    }
}

std::pair<int, int> measure_board_connectivity(const Board& board, const RouteResult& result,
                                               std::vector<int>* per_net_conn = nullptr,
                                               std::vector<int>* per_net_routed = nullptr,
                                               std::vector<int>* pad_groups = nullptr,
                                               const std::set<int>* only_nets = nullptr,
                                               bool estimate = true, const KiCadPcb* refill = nullptr) {
    const Board written = detail::board_as_written(board, result);
    const std::size_t n_nets = board.nets.size();
    if (per_net_conn) per_net_conn->assign(n_nets, 0);
    if (per_net_routed) per_net_routed->assign(n_nets, 0);
    if (pad_groups) pad_groups->assign(board.pads.size(), -1);
    int group_base = 0;  // Item numbers start again for each net. Pad groups must not.

    auto layer_span = [](int layer) -> LayerSpan {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };

    int total_conn = 0;
    int total_routed = 0;

    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        if (only_nets && only_nets->count(static_cast<int>(ni)) == 0) continue;
        const Net& net = board.nets[ni];
        std::vector<int> on_board_pads;
        on_board_pads.reserve(net.pads.size());
        for (int pi : net.pads) {
            if (pi >= 0 && pi < static_cast<int>(board.pads.size()) &&
                board.pad_place(board.pads[static_cast<std::size_t>(pi)]) == PadPlace::OnBoard) {
                on_board_pads.push_back(pi);
            }
        }
        if (on_board_pads.size() < 2) continue;

        const int net_conn = static_cast<int>(on_board_pads.size()) - 1;
        std::vector<CopperItem> items;
        auto push_item = [&](LayerSpan span, Shape shape, int pad_idx) {
            Box b = shape.bbox();
            items.push_back({span, std::move(shape), b, pad_idx});
        };

        for (std::size_t pk = 0; pk < on_board_pads.size(); ++pk) {
            const Pad& pad = board.pads[static_cast<std::size_t>(on_board_pads[pk])];
            for (const LayerShape& cs : pad.copper) {
                push_item(layer_span(cs.layer), cs.shape, static_cast<int>(pk));
            }
        }

        if (ni < result.nets.size()) {
            const NetRoute& nr = result.nets[ni];
            for (const RoutedWire& w : nr.wires) {
                if (w.pts.size() < 2) continue;
                for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                    push_item(layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2.0), -1);
                }
            }
            for (const RoutedVia& v : nr.vias) {
                if (v.padstack < 0 || v.padstack >= static_cast<int>(board.vias.size())) continue;
                const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
                push_item(effective_via_span(board, vp), Shape::circle(v.pos, vp.diameter / 2.0), -1);
            }
        }

        for (const FixedWire& fw : written.fixed_wires) {
            if (fw.net != static_cast<int>(ni) || fw.pts.size() < 2) continue;
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                push_item(layer_span(fw.layer), Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width / 2.0), -1);
            }
        }
        for (const FixedVia& fv : written.fixed_vias) {
            if (fv.net != static_cast<int>(ni) || fv.padstack < 0 ||
                fv.padstack >= static_cast<int>(board.vias.size())) {
                continue;
            }
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
            push_item(resolved_fixed_via_span(board, fv), Shape::circle(fv.pos, vp.diameter / 2.0), -1);
        }

        // Each filled polygon is a separate conductor. A zone can have many islands.
        if (refill) {
            for (const auto& zone : refill->zones) {
                if (zone.is_keepout || zone.net_name != net.name) continue;
                for (const auto& polygon : zone.filled_polygons) {
                    const auto* layer = refill->find_layer(polygon.layer);
                    if (!layer || layer->copper_order < 0 || polygon.pts_um.size() < 3) continue;
                    auto points = polygon.pts_um;
                    for (auto& point : points) point.y = -point.y;
                    push_item(layer_span(layer->copper_order), Shape::polygon(std::move(points)), -1);
                }
            }
        }

        std::vector<int> parent(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) parent[i] = static_cast<int>(i);
        auto find = [&](int x) {
            int r = x;
            while (parent[static_cast<std::size_t>(r)] != r) r = parent[static_cast<std::size_t>(r)];
            while (parent[static_cast<std::size_t>(x)] != r) {
                int nxt = parent[static_cast<std::size_t>(x)];
                parent[static_cast<std::size_t>(x)] = r;
                x = nxt;
            }
            return r;
        };
        auto unite = [&](int a, int b) {
            int ra = find(a), rb = find(b);
            if (ra != rb) parent[static_cast<std::size_t>(ra)] = rb;
        };

        std::vector<int> first_pad_item(on_board_pads.size(), -1);
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].pad < 0) continue;
            const std::size_t pk = static_cast<std::size_t>(items[i].pad);
            if (first_pad_item[pk] < 0) {
                first_pad_item[pk] = static_cast<int>(i);
            } else {
                unite(static_cast<int>(i), first_pad_item[pk]);
            }
        }

        std::vector<Box> boxes;
        boxes.reserve(items.size());
        for (const auto& item : items) boxes.push_back(item.box);
        detail::SpatialIndex index;
        index.build(boxes, 2000.0);
        for (std::size_t i = 0; i < items.size(); ++i) {
            index.query(items[i].box.inflated(kZeroGap), [&](int j) {
                if (j <= static_cast<int>(i) || !spans_overlap(items[i].span, items[j].span)) return;
                if (find(static_cast<int>(i)) == find(j)) return;
                if (estimate ? dist_shape_shape(items[i].shape, items[j].shape) <= kZeroGap
                             : shapes_connect(items[i].shape, items[j].shape)) {
                    unite(static_cast<int>(i), j);
                }
            });
        }

        if (estimate) {
            std::vector<ZoneFill> zones;
            const double net_clr = net.clearance > 0.0 ? net.clearance : board.default_clearance;
            for (const Plane& pl : board.planes) {
                if (pl.net != static_cast<int>(ni) || pl.outline.size() < 3) continue;
                Shape s = Shape::polygon(pl.outline);
                for (const auto& win : pl.windows) {
                    if (win.size() >= 3) s.holes.push_back(Shape::polygon(win));
                }
                zones.push_back({pl.layer, std::move(s), net_clr, 200.0});
            }
            for (const PlannedPlaneZone& pz : result.power_planes.zones) {
                if (pz.net != static_cast<int>(ni) || pz.outline_dsn.size() < 3) continue;
                auto add_layer = [&](int layer) {
                    zones.push_back({layer, Shape::polygon(pz.outline_dsn), pz.clearance_um, pz.min_thickness_um, &pz});
                };
                if (pz.layers.empty()) add_layer(pz.layer);
                else for (int layer : pz.layers) add_layer(layer);
            }
            if (zones.size() > 1) {
                boxes.clear();
                for (const auto& zone : zones) boxes.push_back(zone.polygon.bbox());
                index.build(boxes, 2000.0);
                for (std::size_t i = 0; i < zones.size(); ++i) {
                    index.query(boxes[i], [&](int j) {
                        if (j < static_cast<int>(i)) add_zone_contacts(zones[i], zones[j], items);
                    });
                }
            }
            while (parent.size() < items.size()) parent.push_back(static_cast<int>(parent.size()));
            for (const auto& zone : zones)
                unite_zone_components(board, written, result, ni, zone, items, find, unite);
        }

        if (pad_groups) {
            for (std::size_t pk = 0; pk < on_board_pads.size(); ++pk) {
                const int item = first_pad_item[pk];
                (*pad_groups)[static_cast<std::size_t>(on_board_pads[pk])] =
                    group_base + (item < 0 ? static_cast<int>(items.size() + pk) : find(item));
            }
            group_base += static_cast<int>(items.size() + on_board_pads.size());
        }

        std::set<int> roots;
        int isolated_pads = 0;
        for (std::size_t pk = 0; pk < on_board_pads.size(); ++pk) {
            if (first_pad_item[pk] < 0) {
                ++isolated_pads;
            } else {
                roots.insert(find(first_pad_item[pk]));
            }
        }
        const int components = static_cast<int>(roots.size()) + isolated_pads;
        const int net_routed = std::max(0, static_cast<int>(on_board_pads.size()) - components);

        total_conn += net_conn;
        total_routed += net_routed;
        if (per_net_conn) (*per_net_conn)[ni] = net_conn;
        if (per_net_routed) (*per_net_routed)[ni] = net_routed;
    }

    return {total_conn, total_routed};
}

// Build a working board containing kept original fixed copper (recording index mappings back to
// `original`), plus optionally promoted routed copper from `current` as additional fixed copper.
struct WorkingBoardMap {
    Board working;
    // For working.fixed_wires[0 .. orig_wire_prefix - 1]: original wire index in `original.fixed_wires`
    std::vector<int> wire_orig_idx;
    std::vector<bool> wire_is_kept_part;
    std::size_t orig_wire_prefix = 0;
    // For working.fixed_vias[0 .. orig_via_prefix - 1]: original via index in `original.fixed_vias`
    std::vector<int> via_orig_idx;
    std::size_t orig_via_prefix = 0;
};

WorkingBoardMap build_working_board(const Board& original, const RouteResult& current,
                                    const std::vector<uint8_t>& promote_routed_net) {
    WorkingBoardMap map;
    map.working = original;
    map.working.fixed_wires.clear();
    map.working.fixed_vias.clear();

    for (std::size_t i = 0; i < original.fixed_wires.size(); ++i) {
        const bool removed = i < current.fixed_wire_removed.size() && current.fixed_wire_removed[i] != 0;
        if (!removed) {
            map.working.fixed_wires.push_back(original.fixed_wires[i]);
            map.wire_orig_idx.push_back(static_cast<int>(i));
            map.wire_is_kept_part.push_back(false);
            continue;
        }
        for (const auto& [src, part] : current.fixed_wire_kept_parts) {
            if (src == static_cast<int>(i)) {
                map.working.fixed_wires.push_back(part);
                map.wire_orig_idx.push_back(static_cast<int>(i));
                map.wire_is_kept_part.push_back(true);
            }
        }
    }
    map.orig_wire_prefix = map.working.fixed_wires.size();

    for (std::size_t i = 0; i < original.fixed_vias.size(); ++i) {
        const bool removed = i < current.fixed_via_removed.size() && current.fixed_via_removed[i] != 0;
        if (!removed) {
            map.working.fixed_vias.push_back(original.fixed_vias[i]);
            map.via_orig_idx.push_back(static_cast<int>(i));
        }
    }
    map.orig_via_prefix = map.working.fixed_vias.size();

    for (std::size_t ni = 0; ni < current.nets.size() && ni < original.nets.size(); ++ni) {
        if (ni < promote_routed_net.size() && !promote_routed_net[ni]) continue;
        for (const RoutedWire& w : current.nets[ni].wires) {
            map.working.fixed_wires.push_back({static_cast<int>(ni), w.layer, w.width, w.pts});
        }
        for (const RoutedVia& v : current.nets[ni].vias) {
            map.working.fixed_vias.push_back({static_cast<int>(ni), v.padstack, v.pos});
        }
    }
    return map;
}

void merge_working_removals(const Board& original, const WorkingBoardMap& map, const RouteResult& step,
                            RouteResult& dst) {
    bool any_wire_rem = false;
    for (std::size_t wi = 0; wi < map.orig_wire_prefix && wi < step.fixed_wire_removed.size(); ++wi) {
        if (step.fixed_wire_removed[wi]) {
            any_wire_rem = true;
            break;
        }
    }
    bool any_via_rem = false;
    for (std::size_t vi = 0; vi < map.orig_via_prefix && vi < step.fixed_via_removed.size(); ++vi) {
        if (step.fixed_via_removed[vi]) {
            any_via_rem = true;
            break;
        }
    }
    if (!any_wire_rem && !any_via_rem) return;

    if (dst.fixed_wire_removed.empty()) dst.fixed_wire_removed.assign(original.fixed_wires.size(), 0);
    if (dst.fixed_via_removed.empty()) dst.fixed_via_removed.assign(original.fixed_vias.size(), 0);

    std::vector<std::pair<int, FixedWire>> new_kept_parts;
    for (std::size_t wi = 0; wi < map.orig_wire_prefix; ++wi) {
        const int orig_i = map.wire_orig_idx[wi];
        const bool step_rem = wi < step.fixed_wire_removed.size() && step.fixed_wire_removed[wi] != 0;
        if (!step_rem) {
            if (map.wire_is_kept_part[wi]) {
                new_kept_parts.push_back({orig_i, map.working.fixed_wires[wi]});
            }
            continue;
        }
        dst.fixed_wire_removed[static_cast<std::size_t>(orig_i)] = 1;
        for (const auto& [src, part] : step.fixed_wire_kept_parts) {
            if (src == static_cast<int>(wi)) {
                new_kept_parts.push_back({orig_i, part});
            }
        }
    }
    dst.fixed_wire_kept_parts = std::move(new_kept_parts);

    for (std::size_t vi = 0; vi < map.orig_via_prefix && vi < step.fixed_via_removed.size(); ++vi) {
        if (step.fixed_via_removed[vi]) {
            dst.fixed_via_removed[static_cast<std::size_t>(map.via_orig_idx[vi])] = 1;
        }
    }

    for (const RemovedCopper& rc : step.removed_copper) {
        bool merged = false;
        for (RemovedCopper& existing : dst.removed_copper) {
            if (existing.net == rc.net && existing.why == rc.why) {
                existing.segments += rc.segments;
                existing.vias += rc.vias;
                existing.length_um += rc.length_um;
                merged = true;
                break;
            }
        }
        if (!merged) dst.removed_copper.push_back(rc);
    }
}

int prune_dangling_existing_copper(const Board& board, RouteResult& result,
                                   const std::set<std::string>& protected_nets) {
    if (board.fixed_wires.empty() && board.fixed_vias.empty()) return 0;

    // Promote all accepted routed copper onto `working` so existing copper connected to routed
    // tracks is preserved, while truly dangling original existing copper is pruned cleanly.
    std::vector<uint8_t> promote_all(board.nets.size(), 1);
    WorkingBoardMap map = build_working_board(board, result, promote_all);
    if (map.orig_wire_prefix == 0 && map.orig_via_prefix == 0) return 0;

    std::vector<uint8_t> prune(board.nets.size(), 1);
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (protected_nets.count(board.nets[ni].name)) prune[ni] = 0;
    }

    detail::ExistingCopper ec = detail::analyse_existing(map.working, {}, prune);
    // Restrict removals strictly to the original existing-copper prefix (never prune routed wires).
    for (std::size_t s = 0; s < ec.segs.size(); ++s) {
        if (ec.segs[s].wire >= static_cast<int>(map.orig_wire_prefix)) {
            ec.seg_removed[s] = detail::Removal::Kept;
        }
    }
    for (std::size_t v = map.orig_via_prefix; v < ec.via_removed.size(); ++v) {
        ec.via_removed[v] = detail::Removal::Kept;
    }

    RouteResult tmp_step;
    std::vector<FixedWire> tmp_wires;
    std::vector<FixedVia> tmp_vias;
    detail::apply_removals(map.working, ec, tmp_wires, tmp_vias, tmp_step);
    merge_working_removals(board, map, tmp_step, result);

    int removed_items = 0;
    for (const RemovedCopper& rc : tmp_step.removed_copper) {
        removed_items += rc.segments + rc.vias;
    }
    return removed_items;
}

// A part selects all its nets. Explicit reroutes are always in the selection.
void mark_selected_nets(const Board& board, const RouterOptions& options, std::vector<uint8_t>& selected) {
    if (options.only_nets.empty() && options.only_parts.empty()) {
        std::fill(selected.begin(), selected.end(), uint8_t{1});
        return;
    }
    for (const auto* names : {&options.only_nets, &options.reroute_nets}) {
        for (const auto& name : *names) {
            const int net = board.net_index(name);
            if (net >= 0) selected[static_cast<std::size_t>(net)] = 1;
        }
    }
    if (options.only_parts.empty()) return;
    const std::set<std::string> parts(options.only_parts.begin(), options.only_parts.end());
    for (const Pad& pad : board.pads) {
        if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < selected.size() && parts.count(pad.ref))
            selected[static_cast<std::size_t>(pad.net)] = 1;
    }
}

// The job retains copper from every accepted route, but the first route supplied the notes.
void report_selection(const Board& board, const RouterOptions& options, const std::vector<uint8_t>& selected,
                      RouteResult& result) {
    const std::set<std::string> skipped(options.skip_nets.begin(), options.skip_nets.end());
    result.nets_not_selected = 0;
    result.nets_skipped = 0;
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        if (!selected[i]) {
            if (board.nets[i].pads.size() >= 2) ++result.nets_not_selected;
        } else if (result.nets[i].connections > 0 && skipped.count(board.nets[i].name)) {
            ++result.nets_skipped;
        }
    }
    const std::string left = " nets not selected (--only-nets, --only-parts): left as they are";
    const std::string skip = " nets skipped as requested (left to copper pours)";
    std::erase_if(result.notes, [&](const auto& note) { return note.ends_with(left) || note.ends_with(skip); });
    if (result.nets_not_selected) result.notes.push_back(std::to_string(result.nets_not_selected) + left);
    if (result.nets_skipped) result.notes.push_back(std::to_string(result.nets_skipped) + skip);
}

void sync_result_connectivity_counts(const Board& board, RouteResult& result) {
    result.nets.resize(board.nets.size());
    std::vector<int> per_conn;
    std::vector<int> per_routed;
    const auto [tot_conn, tot_routed] = measure_board_connectivity(board, result, &per_conn, &per_routed);
    result.connections = tot_conn;
    result.connections_routed = tot_routed;
    int nets_to_route = 0;
    int nets_complete = 0;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        result.nets[ni].connections = per_conn[ni];
        result.nets[ni].connections_routed = per_routed[ni];
        if (per_conn[ni] > 0) {
            ++nets_to_route;
            if (per_routed[ni] >= per_conn[ni]) ++nets_complete;
        }
    }
    result.nets_to_route = nets_to_route;
    result.nets_complete = nets_complete;
}

bool any_routed_copper(const RouteResult& result) {
    for (const NetRoute& nr : result.nets) {
        if (!nr.wires.empty() || !nr.vias.empty()) return true;
    }
    return false;
}

bool has_prior_route_state(const PlanStageContext& ctx) {
    if (ctx.has_routed || any_routed_copper(ctx.result) || !ctx.result.removed_copper.empty()) return true;
    for (uint8_t rem : ctx.result.fixed_wire_removed) {
        if (rem != 0) return true;
    }
    for (uint8_t rem : ctx.result.fixed_via_removed) {
        if (rem != 0) return true;
    }
    return false;
}

void merge_escape_lanes(EscapeLaneReport& dst, const EscapeLaneReport& step) {
    if (!step.enabled) return;

    // A route stage inspects even the parts outside its selection. Keep one
    // plan per part. A skipped inspection must not replace an earlier plan.
    std::map<std::string, const EscapeLaneRegionReport*> parts;
    for (const auto& r : dst.regions) parts.emplace(r.ref, &r);
    for (const auto& r : step.regions) {
        auto [it, added] = parts.emplace(r.ref, &r);
        if (!added && r.kind != EscapeRegionKind::IrregularSkipped &&
            (r.pads_escaped > 0 || it->second->pads_escaped == 0))
            it->second = &r;
    }

    EscapeLaneReport merged;
    merged.enabled = true;
    merged.topology_first = step.topology_first;
    std::set<int> layers;
    for (const auto& [ref, r] : parts) {
        merged.regions.push_back(*r);
        if (r->kind == EscapeRegionKind::BgaArray) ++merged.regions_bga;
        else if (r->kind == EscapeRegionKind::ConnectorBus) ++merged.regions_connector;
        else ++merged.regions_irregular_skipped;
        merged.pads_escaped += r->pads_escaped;
        merged.pads_used += r->pads_used;
        merged.escape_vias += r->escape_vias;
        merged.escape_vias_used += r->escape_vias_used;
        merged.bus_inversions_before += r->bus_inversions_before;
        merged.bus_inversions_after += r->bus_inversions_after;
        layers.insert(r->layers_used.begin(), r->layers_used.end());
    }
    merged.layers_used.assign(layers.begin(), layers.end());
    dst = std::move(merged);
}

// Each route stage adds its work even when the solver finds no solution.
// A stage rollback restores these counters with the rest of the route result.
void add_conflict_repair(ConflictRepairStats& total, const ConflictRepairStats& step) {
    total.probes += step.probes;
    total.zones += step.zones;
    total.candidates += step.candidates;
    total.cores += step.cores;
    total.rejected += step.rejected;
    total.commits += step.commits;
    total.gained += step.gained;
    total.decisions += step.decisions;
    total.expansions += step.expansions;
}

void add_recovery_counts(RouteResult& total, const RouteResult& step) {
    total.clear_path_recovery.nets_checked += step.clear_path_recovery.nets_checked;
    total.clear_path_recovery.attempts += step.clear_path_recovery.attempts;
    total.clear_path_recovery.direct_hits += step.clear_path_recovery.direct_hits;
    total.clear_path_recovery.search_hits += step.clear_path_recovery.search_hits;
    total.clear_path_recovery.vias_added += step.clear_path_recovery.vias_added;
    total.clear_path_recovery.connections_gained += step.clear_path_recovery.connections_gained;
    total.clear_path_recovery.gate_accepted += step.clear_path_recovery.gate_accepted;
    total.clear_path_recovery.gate_rejected += step.clear_path_recovery.gate_rejected;
    total.clear_path_recovery.expansions += step.clear_path_recovery.expansions;
    total.gnd_conegotiate.nets_checked += step.gnd_conegotiate.nets_checked;
    total.gnd_conegotiate.gnd_segments_tested += step.gnd_conegotiate.gnd_segments_tested;
    total.gnd_conegotiate.signal_routes_found += step.gnd_conegotiate.signal_routes_found;
    total.gnd_conegotiate.gnd_reroutes_found += step.gnd_conegotiate.gnd_reroutes_found;
    total.gnd_conegotiate.vias_added += step.gnd_conegotiate.vias_added;
    total.gnd_conegotiate.connections_gained += step.gnd_conegotiate.connections_gained;
    total.gnd_conegotiate.gate_accepted += step.gnd_conegotiate.gate_accepted;
    total.gnd_conegotiate.gate_rejected += step.gnd_conegotiate.gate_rejected;
    total.gnd_conegotiate.expansions += step.gnd_conegotiate.expansions;
}

void add_core_grow(CoreGrowStats& total, const CoreGrowStats& step) {
    total.open_checked += step.open_checked;
    total.initial_cores += step.initial_cores;
    total.sat += step.sat;
    total.limit += step.limit;
    total.bare_board_no_path += step.bare_board_no_path;
    total.commits += step.commits;
    total.rollbacks += step.rollbacks;
    total.gained += step.gained;
    total.solver_conflicts += step.solver_conflicts;
    total.solver_decisions += step.solver_decisions;
    total.expansions += step.expansions;
    total.entries.insert(total.entries.end(), step.entries.begin(), step.entries.end());
}

void merge_power_planes(PowerPlanePlanReport& dst, const PowerPlanePlanReport& step,
                        const std::set<std::string>& protected_nets, const std::vector<uint8_t>& selected_mask) {
    if (!step.enabled && step.zones.empty() && step.notes.empty()) return;
    dst.enabled = dst.enabled || step.enabled;
    dst.stitching_vias_placed += step.stitching_vias_placed;
    dst.return_vias_placed += step.return_vias_placed;

    auto selected = [&](const PlannedPlaneZone& z) {
        return !protected_nets.count(z.net_name) && z.net >= 0 &&
               static_cast<std::size_t>(z.net) < selected_mask.size() && selected_mask[z.net];
    };
    std::set<int> replaced;
    for (const auto& zone : step.zones)
        if (selected(zone)) replaced.insert(zone.net);
    std::erase_if(dst.zones, [&](const auto& zone) { return replaced.count(zone.net); });
    for (const auto& zone : step.zones)
        if (selected(zone)) dst.zones.push_back(zone);

    std::set<std::string> seen_notes(dst.notes.begin(), dst.notes.end());
    for (const std::string& note : step.notes) {
        if (seen_notes.insert(note).second) dst.notes.push_back(note);
    }
}

// GridRouter installs the planes it plans itself. Restore the accepted planes that
// this stage will not plan, including their inner-layer track exclusions.
void promote_planes(Board& board, const PowerPlanePlanReport& accepted, const RouterOptions& options) {
    if (accepted.zones.empty()) return;
    const auto next = plan_power_planes(board, options);
    for (const auto& zone : accepted.zones) {
        if (zone.outline_dsn.size() < 3) continue;
        const auto promote = [&](int layer) {
            const int last = static_cast<int>(board.layers.size()) - 1;
            if (layer < 0 || layer > last) return;
            if (std::any_of(next.zones.begin(), next.zones.end(), [&](const auto& z) {
                    return z.net == zone.net && (z.layers.empty() ? z.layer == layer :
                        std::find(z.layers.begin(), z.layers.end(), layer) != z.layers.end());
                })) return;
            board.planes.push_back({zone.net, layer, zone.outline_dsn, {}, true});
            if (layer == 0 || layer == last || zone.topology != PlaneTopology::Whole) return;
            for (const auto& pad : board.pads) {
                if (pad.net >= 0 && pad.net != zone.net && !pad.copper.empty() &&
                    std::all_of(pad.copper.begin(), pad.copper.end(),
                                [&](const auto& c) { return c.layer == layer; })) return;
            }
            Keepout ko;
            ko.kind = Keepout::Kind::Wire;
            ko.layer = layer;
            ko.shape = Shape::polygon(zone.outline_dsn);
            ko.name = "power_plane_" + board.layers[layer].name + "_" + zone.net_name;
            board.keepouts.push_back(std::move(ko));
        };
        if (zone.layers.empty()) promote(zone.layer);
        else for (int layer : zone.layers) promote(layer);
    }
}

struct ViolationKey {
    int net_a = -1;
    int net_b = -1;
    long long x_q = 0;
    long long y_q = 0;
    std::string what;

    bool operator<(const ViolationKey& o) const {
        if (net_a != o.net_a) return net_a < o.net_a;
        if (net_b != o.net_b) return net_b < o.net_b;
        if (x_q != o.x_q) return x_q < o.x_q;
        if (y_q != o.y_q) return y_q < o.y_q;
        return what < o.what;
    }
};

ViolationKey make_violation_key(const Violation& v) {
    int a = v.net_a;
    int b = v.net_b;
    if (a > b) std::swap(a, b);
    // The verifier prints the measured gap before the rule limit. Only the gap
    // can drift for the same violation. Keep the complete message in the report.
    std::string what = v.what;
    for (std::string_view prefix : {"clearance ", "arc clearance ", "arc-to-arc clearance "}) {
        if (!what.starts_with(prefix)) continue;
        const auto end = what.find_first_not_of("0123456789.+-eE", prefix.size());
        if (end != std::string::npos && what.compare(end, 6, " um < ") == 0)
            what.erase(prefix.size(), end - prefix.size());
        break;
    }
    return {a, b, std::llround(v.where.x * 100.0), std::llround(v.where.y * 100.0), std::move(what)};
}

// Apply the scale to the copper rule before the router adds its safety margins.
// The 500 um limit applies only to the increase. Keep larger rules intact.
RouteResult route_with_scale(const Board& board, const RouterOptions& opt, const RouteStageParams& params,
                             std::vector<TrackShortfall>& shortfalls) {
    auto route = [&](const Board& b) {
        if (params.track_targets.empty()) return route_board(b, opt);
        return detail::route_with_targets(b, opt, params.track_targets, shortfalls);
    };
    if (!params.clearance_scale || *params.clearance_scale == 1.0) return route(board);
    const double scale = *params.clearance_scale;
    auto scaled = [scale](double rule) {
        if (rule <= 0 || rule >= 500.0) return rule;
        return rule >= 500.0 / scale ? 500.0 : rule * scale;
    };
    Board stage = board;
    stage.default_clearance = scaled(std::max(board.default_clearance, opt.min_clearance_um));
    for (Net& net : stage.nets) net.clearance = scaled(std::max(net.clearance, opt.min_clearance_um));
    return route(stage);
}

PlanStageOutcome run_builtin_stage(const PlanStage& stage, PlanStageContext& ctx,
                                   const RoutingPlanRunnerOptions& runner_opt,
                                   std::set<std::string>& protected_nets, bool& via_pass,
                                   std::vector<uint8_t>& selected_mask) {
    PlanStageOutcome out;
    auto ran_via_pass = [](const RouteResult& result) {
        return std::any_of(result.phases.begin(), result.phases.end(),
                           [](const PhaseProfile& p) { return p.name == "layer-change reroute"; });
    };
    switch (stage.kind) {
        case PlanStageKind::AutoPlanes: {
            const auto& p = std::get<AutoPlanesStageParams>(stage.params);
            std::vector<std::string> unresolved;
            for (const std::string& raw : p.plane_specs) {
                PlaneSpec ps;
                std::string perr;
                if (!parse_plane_spec(raw, ps, perr)) {
                    unresolved.push_back(perr);
                    continue;
                }
                if (ctx.board.net_index(ps.net_name) < 0) {
                    unresolved.push_back("unresolved plane net '" + ps.net_name + "' in spec '" + raw + "'");
                }
                if (ctx.board.layer_index(ps.layer_name) < 0) {
                    unresolved.push_back("unresolved plane layer '" + ps.layer_name + "' in spec '" + raw + "'");
                }
            }
            ctx.options.protected_nets.assign(protected_nets.begin(), protected_nets.end());
            ctx.options.plane_specs = p.plane_specs;
            ctx.options.plane_share_um = p.plane_share_um;
            ctx.options.plane_solid_nets = p.solid_nets;
            ctx.options.allow_split_planes = p.allow_split_planes;
            ctx.options.auto_planes = p.auto_detect && p.plane_specs.empty();
            ctx.options.power_stage_pours = ctx.options.power_stage_pours || p.power_stage_pours;
            PowerPlanePlanReport plan_report = plan_power_planes(ctx.board, ctx.options);
            std::ostringstream note;
            note << "planned " << plan_report.zones.size() << " power plane zone(s)";
            if (!plan_report.notes.empty()) {
                note << "; diagnostics: ";
                for (std::size_t i = 0; i < plan_report.notes.size(); ++i) {
                    if (i > 0) note << "; ";
                    note << plan_report.notes[i];
                }
            }
            if (ctx.result.power_planes.zones.empty() && protected_nets.empty())
                ctx.result.power_planes = std::move(plan_report);
            else
                merge_power_planes(ctx.result.power_planes, plan_report, protected_nets,
                                   std::vector<uint8_t>(ctx.board.nets.size(), 1));
            out.note = note.str();
            if (!unresolved.empty()) {
                out.ok = false;
                for (std::size_t i = 0; i < unresolved.size(); ++i) {
                    if (i > 0) out.error += "; ";
                    out.error += unresolved[i];
                }
            }
            break;
        }
        case PlanStageKind::Escape: {
            const auto& p = std::get<EscapeStageParams>(stage.params);
            ctx.options.escape_planner = p.escape_planner;
            out.note = std::string("escape_planner=") + (p.escape_planner ? "on" : "off");
            if (p.escape_lanes) {
                ctx.options.escape_lanes = true;
                out.note += ", escape_lanes=on";
            }
            break;
        }
        case PlanStageKind::DiffPairs:
            break;  // The native adapter runs after this switch.
        case PlanStageKind::Route: {
            const auto& p = std::get<RouteStageParams>(stage.params);
            // Expand and accumulate protected nets so no mutating operation touches them.
            if (!p.protect_nets.empty()) {
                std::vector<std::string> expanded_prot;
                expand_net_patterns(ctx.board, p.protect_nets, expanded_prot, /*include_unmatched=*/false);
                protected_nets.insert(expanded_prot.begin(), expanded_prot.end());
            }

            via_pass = false;
            RouterOptions stage_opt = ctx.options;
            if (p.wide_batch_explicit || p.wide_batch) stage_opt.wide_batch = p.wide_batch;
            stage_opt.parallel_astar = p.parallel_astar;
            stage_opt.global_route = p.global_route;
            if (p.bus_corridors) stage_opt.bus_corridors = true;
            if (!p.guide_layers.empty()) {
                const auto* pcb = runner_opt.native ? &runner_opt.native->pcb : runner_opt.guide_board;
                if (!pcb) throw std::invalid_argument("Route guide layers require --pcb-in");
                GuideParseOptions gopt;
                gopt.layers = p.guide_layers;
                auto guides = parse_user_guide_polylines(pcb->raw_text, gopt);
                match_guides_to_pcb(guides, *pcb);
                stage_opt.guide_polylines = transform_guides_kicad_to_board(guides, true);
                stage_opt.guide_options.mode =
                    p.guide_mode == "hard" ? GuideCorridorMode::Hard : GuideCorridorMode::Soft;
            }
            stage_opt.portfolio = p.portfolio;
            stage_opt.threads = runner_opt.threads_override.value_or(p.threads);
            if (p.max_iterations_explicit || p.max_iterations != 40) stage_opt.max_iterations = p.max_iterations;
            stage_opt.incremental =
                (p.incremental == IncrementalMode::Auto ? -1 : (p.incremental == IncrementalMode::On ? 1 : 0));

            // Remove protected nets from reroute_nets, net_currents, and plane_specs so GridRouter
            // cannot rip up, parallel-via-size, or fan out protected nets.
            stage_opt.reroute_nets.clear();
            for (const std::string& rn : runner_opt.base_options.reroute_nets) {
                if (!protected_nets.count(rn)) stage_opt.reroute_nets.push_back(rn);
            }
            if (!protected_nets.empty() && !stage_opt.net_currents.empty()) {
                stage_opt.net_currents.erase(
                    std::remove_if(stage_opt.net_currents.begin(), stage_opt.net_currents.end(),
                                   [&](const NetCurrentSpec& nc) { return protected_nets.count(nc.net) > 0; }),
                    stage_opt.net_currents.end());
            }
            if (!protected_nets.empty() && !stage_opt.plane_specs.empty()) {
                std::vector<std::string> kept_specs;
                for (const std::string& raw : stage_opt.plane_specs) {
                    PlaneSpec ps;
                    std::string err;
                    if (parse_plane_spec(raw, ps, err) && protected_nets.count(ps.net_name)) continue;
                    kept_specs.push_back(raw);
                }
                stage_opt.plane_specs = std::move(kept_specs);
            }
            stage_opt.protected_nets.assign(protected_nets.begin(), protected_nets.end());
            // Protect multi-layer plane nets in protected_nets from stitch_spacing_mm via placement.
            if (!protected_nets.empty() && stage_opt.stitch_spacing_mm > 0.0 &&
                std::isfinite(stage_opt.stitch_spacing_mm)) {
                std::map<int, std::set<int>> plane_layers_by_net;
                for (const Plane& pl : ctx.board.planes) {
                    if (pl.net >= 0 && pl.net < static_cast<int>(ctx.board.nets.size()) && pl.layer >= 0 &&
                        pl.outline.size() >= 3) {
                        plane_layers_by_net[pl.net].insert(pl.layer);
                    }
                }
                if (stage_opt.auto_planes || !stage_opt.plane_specs.empty()) {
                    const PowerPlanePlanReport probe = plan_power_planes(ctx.board, stage_opt);
                    for (const PlannedPlaneZone& z : probe.zones) {
                        if (z.net >= 0 && z.layer >= 0 && z.outline_dsn.size() >= 3) {
                            plane_layers_by_net[z.net].insert(z.layer);
                        }
                    }
                }
                std::string protected_multi_net;
                bool other_multi_net = false;
                for (const auto& [ni, layers] : plane_layers_by_net) {
                    if (layers.size() < 2) continue;
                    const std::string& nname = ctx.board.nets[static_cast<std::size_t>(ni)].name;
                    if (protected_nets.count(nname) > 0) {
                        if (protected_multi_net.empty()) protected_multi_net = nname;
                    } else {
                        other_multi_net = true;
                    }
                }
                if (!protected_multi_net.empty()) {
                    if (!other_multi_net) {
                        stage_opt.stitch_spacing_mm = 0.0;
                    } else {
                        out.ok = false;
                        out.error = "stitch_spacing_mm cannot be enforced without mutating protected multi-layer "
                                    "plane net '" +
                                    protected_multi_net + "'";
                        break;
                    }
                }
            }

            // Build explicit selection set whenever net_patterns or protect_nets is active so
            // protected nets are marked not_selected (exempt from routing, fan-out, and pruning).
            // Always union non-protected reroute_nets into selected_names/selected_mask so
            // GridRouter's routing set matches the runner's empty-selection guard and merge mask.
            const bool filter_active = !p.net_patterns.empty() || !protected_nets.empty();
            std::vector<std::string> selected_names;
            selected_mask.assign(ctx.board.nets.size(), 0);
            if (filter_active) {
                if (!p.net_patterns.empty()) {
                    expand_net_patterns(ctx.board, p.net_patterns, selected_names, /*include_unmatched=*/false);
                } else if (!runner_opt.base_options.only_nets.empty() || !runner_opt.base_options.only_parts.empty()) {
                    std::set<std::string> base_sel(runner_opt.base_options.only_nets.begin(),
                                                   runner_opt.base_options.only_nets.end());
                    std::set<std::string> part_refs(runner_opt.base_options.only_parts.begin(),
                                                    runner_opt.base_options.only_parts.end());
                    for (const Pad& pad : ctx.board.pads) {
                        if (pad.net >= 0 && pad.net < static_cast<int>(ctx.board.nets.size()) &&
                            part_refs.count(pad.ref) > 0) {
                            base_sel.insert(ctx.board.nets[static_cast<std::size_t>(pad.net)].name);
                        }
                    }
                    for (const Net& net : ctx.board.nets) {
                        if (base_sel.count(net.name) > 0) selected_names.push_back(net.name);
                    }
                } else {
                    for (const Net& net : ctx.board.nets) selected_names.push_back(net.name);
                }
                selected_names.erase(
                    std::remove_if(selected_names.begin(), selected_names.end(),
                                   [&](const std::string& n) { return protected_nets.count(n) > 0; }),
                    selected_names.end());
                std::set<std::string> sel_seen(selected_names.begin(), selected_names.end());
                for (const std::string& rn : stage_opt.reroute_nets) {
                    const int idx = ctx.board.net_index(rn);
                    if (idx >= 0 && !protected_nets.count(rn) && sel_seen.insert(rn).second) {
                        selected_names.push_back(rn);
                    }
                }
                for (const std::string& name : selected_names) {
                    const int idx = ctx.board.net_index(name);
                    if (idx >= 0) selected_mask[static_cast<std::size_t>(idx)] = 1;
                }
                stage_opt.only_nets = selected_names;
                stage_opt.only_parts.clear();
            } else {
                stage_opt.only_nets = runner_opt.base_options.only_nets;
                stage_opt.only_parts = runner_opt.base_options.only_parts;
                mark_selected_nets(ctx.board, stage_opt, selected_mask);
            }
            stage_opt.skip_nets = runner_opt.base_options.skip_nets;

            if (filter_active && selected_names.empty()) {
                ctx.result.nets.resize(ctx.board.nets.size());
                sync_result_connectivity_counts(ctx.board, ctx.result);
                ctx.has_routed = true;
                out.note = "0 nets selected after net_patterns/protect_nets filtering";
                break;
            }

            if (!has_prior_route_state(ctx)) {
                PowerPlanePlanReport prev_planes = std::move(ctx.result.power_planes);
                std::optional<Board> working;
                if (!prev_planes.zones.empty()) {
                    working = ctx.board;
                    promote_planes(*working, prev_planes, stage_opt);
                }
                RouteResult routed = route_with_scale(working ? *working : ctx.board, stage_opt, p, out.shortfalls);
                via_pass = ran_via_pass(routed);
                out.expansions = routed.expansions;
                out.searches = routed.searches;
                out.escalated = routed.used_fab_floor_escalation ||
                                (p.portfolio > 1 && routed.portfolio.winner_index > 0);
                out.stopped_early = routed.stopped_early;
                out.time_limit_phase = routed.time_limit_phase;
                std::ostringstream note;
                note << "routed " << routed.connections_routed << "/" << routed.connections
                     << " connections (" << routed.expansions << " expansions)";
                if (p.portfolio > 1) note << ", portfolio winner=" << routed.portfolio.winner_label;
                if (routed.stopped_early) note << ", stopped_early=true";
                out.note = note.str();
                if (prev_planes.enabled || !prev_planes.zones.empty()) {
                    merge_power_planes(prev_planes, routed.power_planes, protected_nets, selected_mask);
                    routed.power_planes = std::move(prev_planes);
                }
                ctx.result = std::move(routed);
                ctx.options = stage_opt;
                ctx.has_routed = true;
            } else {
                // Subsequent route stage (or after prior removals/custom copper): promote accepted
                // copper onto a working board so earlier copper and removals remain preserved.
                std::set<std::string> reroute_set(stage_opt.reroute_nets.begin(), stage_opt.reroute_nets.end());
                std::vector<uint8_t> promote_routed(ctx.board.nets.size(), 1);
                for (std::size_t ni = 0; ni < ctx.board.nets.size(); ++ni) {
                    if (selected_mask[ni] &&
                        (p.incremental == IncrementalMode::Off || reroute_set.count(ctx.board.nets[ni].name))) {
                        promote_routed[ni] = 0;
                    }
                }
                WorkingBoardMap wmap = build_working_board(ctx.board, ctx.result, promote_routed);
                RouterOptions working_opt = stage_opt;
                working_opt.incremental = (p.incremental == IncrementalMode::Off) ? 0 : 1;
                working_opt.drop_dangling = false;

                promote_planes(wmap.working, ctx.result.power_planes, working_opt);
                RouteResult step = route_with_scale(wmap.working, working_opt, p, out.shortfalls);
                via_pass = ran_via_pass(step);
                out.expansions = step.expansions;
                out.searches = step.searches;
                out.escalated = (p.portfolio > 1 && step.portfolio.winner_index > 0);
                out.stopped_early = step.stopped_early;
                out.time_limit_phase = step.time_limit_phase;

                ctx.result.nets.resize(ctx.board.nets.size());
                for (std::size_t ni = 0; ni < ctx.board.nets.size(); ++ni) {
                    if (!selected_mask[ni] || ni >= step.nets.size()) continue;
                    if (promote_routed[ni]) {
                        auto& dst_nr = ctx.result.nets[ni];
                        const auto& src_nr = step.nets[ni];
                        dst_nr.wires.insert(dst_nr.wires.end(), src_nr.wires.begin(), src_nr.wires.end());
                        dst_nr.vias.insert(dst_nr.vias.end(), src_nr.vias.begin(), src_nr.vias.end());
                    } else {
                        ctx.result.nets[ni] = step.nets[ni];
                    }
                }
                merge_escape_lanes(ctx.result.escape_lanes, step.escape_lanes);
                merge_power_planes(ctx.result.power_planes, step.power_planes, protected_nets, selected_mask);
                merge_working_removals(ctx.board, wmap, step, ctx.result);
                ctx.result.expansions += step.expansions;
                ctx.result.searches += step.searches;
                add_conflict_repair(ctx.result.conflict_repair, step.conflict_repair);
                add_core_grow(ctx.result.core_grow, step.core_grow);
                auto& local = ctx.result.local_blocker_repair;
                const auto& added = step.local_blocker_repair;
                local.attempts += added.attempts;
                local.verified_recoveries += added.verified_recoveries;
                local.rollbacks += added.rollbacks;
                local.expansions += added.expansions;
                local.pads.insert(local.pads.end(), added.pads.begin(), added.pads.end());
                add_recovery_counts(ctx.result, step);
                ctx.result.stopped_early = ctx.result.stopped_early || step.stopped_early;
                if (ctx.result.time_limit_phase.empty() && !step.time_limit_phase.empty())
                    ctx.result.time_limit_phase = step.time_limit_phase;
                sync_result_connectivity_counts(ctx.board, ctx.result);
                ctx.options = stage_opt;
                ctx.has_routed = true;

                std::ostringstream note;
                note << "merged sequential route: " << ctx.result.connections_routed << "/"
                     << ctx.result.connections << " board connections (" << step.expansions << " expansions)";
                if (step.stopped_early) note << ", stopped_early=true";
                out.note = note.str();
            }
            break;
        }
        case PlanStageKind::LengthMatch:
            break;  // The native adapter runs after this switch.
        case PlanStageKind::CleanupHygiene: {
            const auto& p = std::get<CleanupHygieneStageParams>(stage.params);
            if (p.via_reduce && !via_pass) {
                out.ok = false;
                out.error = "The last accepted route did not run via reduction.";
                break;
            }
            ctx.options.cleanup = p.cleanup;
            ctx.options.drop_dangling = p.drop_dangling;

            int dangling_removed = 0;
            if (p.drop_dangling) {
                dangling_removed = prune_dangling_existing_copper(ctx.board, ctx.result, protected_nets);
            }
            int wires_pulled = 0;
            if ((ctx.has_routed || any_routed_copper(ctx.result)) && p.cleanup) {
                std::function<bool()> pull_stop;
                if (ctx.options.time_limit_s > 0.0 || ctx.options.cancel) {
                    pull_stop = [&ctx]() {
                        return detail::router_time_expired(ctx.options) || (ctx.options.cancel && ctx.options.cancel());
                    };
                }
                Board pull_board = detail::board_as_written(ctx.board, ctx.result);
                if (protected_nets.empty()) {
                    wires_pulled = detail::pull_tight(pull_board, ctx.result, detail::with_margin(ctx.options),
                                                      nullptr, pull_stop);
                } else {
                    // Promote protected nets' routed copper into pull_board's fixed obstacles so
                    // pull_tight cannot reshape protected nets while still checking exact clearance
                    // against their unchanged copper.
                    RouteResult pull_res = ctx.result;
                    for (std::size_t ni = 0; ni < ctx.board.nets.size() && ni < pull_res.nets.size(); ++ni) {
                        if (!protected_nets.count(ctx.board.nets[ni].name)) continue;
                        for (const RoutedWire& rw : pull_res.nets[ni].wires) {
                            pull_board.fixed_wires.push_back({static_cast<int>(ni), rw.layer, rw.width, rw.pts});
                        }
                        for (const RoutedVia& rv : pull_res.nets[ni].vias) {
                            pull_board.fixed_vias.push_back({static_cast<int>(ni), rv.padstack, rv.pos});
                        }
                        pull_res.nets[ni].wires.clear();
                        pull_res.nets[ni].vias.clear();
                    }
                    wires_pulled = detail::pull_tight(pull_board, pull_res, detail::with_margin(ctx.options),
                                                      nullptr, pull_stop);
                    for (std::size_t ni = 0; ni < ctx.board.nets.size() && ni < pull_res.nets.size(); ++ni) {
                        if (protected_nets.count(ctx.board.nets[ni].name)) continue;
                        ctx.result.nets[ni].wires = std::move(pull_res.nets[ni].wires);
                        ctx.result.nets[ni].vias = std::move(pull_res.nets[ni].vias);
                    }
                }
                if (detail::router_time_expired(ctx.options)) {
                    out.stopped_early = true;
                    if (out.time_limit_phase.empty()) out.time_limit_phase = stage.id;
                }
            }
            std::ostringstream note;
            note << "cleanup=" << (p.cleanup ? "on" : "off")
                 << ", wires_pulled=" << wires_pulled
                 << ", drop_dangling=" << (p.drop_dangling ? "on" : "off");
            if (p.via_reduce) note << ", via reduction ran in the route stage";
            if (p.drop_dangling) note << " (removed=" << dangling_removed << ")";
            out.note = note.str();
            break;
        }
        case PlanStageKind::Verify: {
            const auto& p = std::get<VerifyStageParams>(stage.params);
            std::vector<Violation> violations;
            const StageMetrics m = compute_stage_metrics(ctx.board, ctx.result, ctx.options, &violations, ctx.skipped);
            std::vector<std::string> failures;
            if (p.require_zero_drc && m.drc_violations > 0) {
                failures.push_back("DRC violations: " + std::to_string(m.drc_violations));
            }
            const double ratio =
                (m.connections > 0) ? (static_cast<double>(m.connections_routed) / m.connections) : 1.0;
            // The final check decides the ratio for pours. An outline can also miss a real connection.
            const bool estimate = detail::has_skipped_pour(ctx.board, ctx.options, ctx.result);
            int pending = 0;
            if (estimate && ratio + 1e-12 < p.min_routed_ratio) {
                for (const auto& item : detail::skipped_net_counts(ctx.board, ctx.options, ctx.result))
                    if (item.pour) pending += std::max(0, item.open - item.pour->estimated);
            }
            if (m.connections > 0 && m.connections_routed + pending + 1e-12 < p.min_routed_ratio * m.connections) {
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
            note << (estimate ? "pour estimate: " : "verified: ") << m.drc_violations << " DRC violations, "
                 << m.connections_routed << "/" << m.connections << " routed";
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

// A pre-route uses the same strict JSON reader as a routing plan. Keep the path
// with each value so a bad coordinate or clearance names the point to correct.
struct ManualValue {
    const JsonValue& value;
    std::string path;

    [[noreturn]] void fail(const std::string& message) const {
        throw std::invalid_argument(path + ": " + message);
    }

    void fields(std::initializer_list<std::string_view> names) const {
        if (value.kind != JsonValue::Kind::Object) fail("Expected an object.");
        for (const auto& key : value.obj_keys)
            if (std::find(names.begin(), names.end(), key) == names.end())
                throw std::invalid_argument(path + "." + key + ": Unknown field.");
    }

    ManualValue field(const std::string& name) const {
        const auto key = std::find(value.obj_keys.begin(), value.obj_keys.end(), name);
        const auto child = path + "." + name;
        if (key == value.obj_keys.end()) throw std::invalid_argument(child + ": Missing field.");
        return {value.obj_vals[static_cast<std::size_t>(key - value.obj_keys.begin())], child};
    }

    std::size_t size() const {
        if (value.kind != JsonValue::Kind::Array) fail("Expected an array.");
        return value.arr_val.size();
    }

    ManualValue at(std::size_t i) const { return {value.arr_val.at(i), index_path(path, i)}; }

    const std::string& name() const {
        if (value.kind != JsonValue::Kind::String || value.str_val.empty()) fail("Expected a name.");
        return value.str_val;
    }

    double length(double scale) const {
        const double n = value.num_val;
        const double ticks = n * scale;
        if (value.kind != JsonValue::Kind::Number || !std::isfinite(ticks) || !(scale > 0) ||
            !valid_length_um(std::abs(n)) || std::abs(ticks) > 9e15 || std::abs(ticks - std::round(ticks)) > 1e-6)
            fail("Use a finite value in micrometres at the session resolution.");
        return std::round(ticks) / scale;
    }

    Vec2 point(double scale) const {
        if (size() != 2) fail("Expected [x, y].");
        return {at(0).length(scale), at(1).length(scale)};
    }
};

}  // namespace

void detail::apply_preroute_json(Board& board, std::string_view json, const RouterOptions& opt) {
    JsonValue root;
    std::vector<PlanValidationError> errors;
    if (!JsonParser(json).parse(root, errors)) {
        const auto& e = errors.front();
        throw std::invalid_argument((e.path == "$" ? "$" : "$." + e.path) + ": " + e.message);
    }
    const ManualValue doc{root, "$"};
    doc.fields({"schema_version", "paths", "vias"});
    const auto version = doc.field("schema_version");
    if (!version.value.is_int || version.value.int_val != 1) version.fail("Use schema version 1.");
    const auto paths = doc.field("paths");
    const auto vias = doc.field("vias");
    if (paths.size() == 0 && vias.size() == 0) doc.fail("Supply at least one path or via.");

    // Each accepted item becomes a fixed obstacle for the next check. Commit
    // the additions together only after the last check succeeds.
    Board work = board;
    const double scale = board.units_per_um();
    auto net_of = [&](const ManualValue& item) {
        const auto lock = item.field("locked");
        if (lock.value.kind != JsonValue::Kind::Bool || !lock.value.bool_val) lock.fail("Set locked to true.");
        const auto net = item.field("net");
        const int id = board.net_index(net.name());
        if (id < 0) net.fail("Unknown net.");
        if (std::find(opt.protected_nets.begin(), opt.protected_nets.end(), net.name()) != opt.protected_nets.end())
            net.fail("The net is protected.");
        return id;
    };
    RouteResult probe;
    probe.nets.resize(board.nets.size());
    auto check = [&](const ManualValue& source) {
        const auto violations = verify_routes(work, probe, opt);
        if (!violations.empty()) source.fail(violations.front().what);
    };
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto path = paths.at(i);
        path.fields({"net", "layer", "width_um", "points", "locked"});
        const int net = net_of(path);
        const auto layer = path.field("layer");
        const int li = board.layer_index(layer.name());
        if (li < 0) layer.fail("Unknown copper layer.");
        const auto width = path.field("width_um");
        const double w = width.length(scale);
        if (w <= 0 || w < board.nets[net].min_width) width.fail("Use a positive width at or above the rule floor.");
        const auto points = path.field("points");
        if (points.size() < 2) points.fail("Supply at least two points.");
        FixedWire wire{net, li, w, {points.at(0).point(scale)}, true};
        for (std::size_t k = 1; k < points.size(); ++k) {
            const auto end = points.at(k);
            const Vec2 a = wire.pts.back(), b = end.point(scale);
            if (a.x == b.x && a.y == b.y) end.fail("The segment has zero length.");
            probe.nets[net].wires.push_back({li, w, {a, b}});
            check(end);
            probe.nets[net].wires.clear();
            wire.pts.push_back(b);
        }
        work.fixed_wires.push_back(std::move(wire));
    }
    for (std::size_t i = 0; i < vias.size(); ++i) {
        const auto via = vias.at(i);
        via.fields({"net", "padstack", "at", "locked"});
        const int net = net_of(via);
        const auto stack = via.field("padstack");
        const auto& name = stack.name();
        const auto ps = std::find_if(board.vias.begin(), board.vias.end(),
                                     [&](const ViaPadstack& v) { return v.name == name; });
        const int nl = static_cast<int>(board.layers.size());
        const auto span = ps == board.vias.end() ? LayerSpan{} : resolve_via_span(*ps, nl);
        if (!span.valid(nl) || span.layer_step() == 0 || !(ps->drill > 0 && ps->diameter > ps->drill))
            stack.fail("Use a via padstack with a valid layer span, drill and copper ring.");
        const int id = static_cast<int>(ps - board.vias.begin());
        const Vec2 at = via.field("at").point(scale);
        probe.nets[net].vias.push_back({id, at});
        check(via);
        probe.nets[net].vias.clear();
        FixedVia fixed{net, id, at};
        fixed.locked = true;
        work.fixed_vias.push_back(fixed);
    }
    board.fixed_wires = std::move(work.fixed_wires);
    board.fixed_vias = std::move(work.fixed_vias);
}

// ---------------------------------------------------------------------------
// Schema validation
// ---------------------------------------------------------------------------

std::vector<PlanValidationError> validate_routing_plan(const RoutingPlan& plan) {
    std::vector<PlanValidationError> errors;
    validate_pin_constraints(plan, errors);
    validate_sense_taps(plan, errors);
    validate_channels(plan.channels, errors);
    validate_protection_checks(plan.protection_checks, errors);
    validate_passive_plan_fields(plan, errors);
    validate_pdn_rails(plan.pdn_rails, errors);
    validate_ground_joins(plan.ground_joins, errors);
    validate_copper_overlap(plan.copper_overlap, errors);
    validate_parallel_runs(plan.parallel_runs, errors);
    validate_xsignals(plan, errors);
    validate_zone_families(plan, errors);
    validate_pad_vias(plan.pad_vias, errors);
    validate_protected_areas(plan.protected_areas, errors);
    if (plan.schema_version != kRoutingPlanSchemaVersion) {
        push_err(errors, "schema_version",
                 "unsupported schema_version " + std::to_string(plan.schema_version) +
                     " (expected " + std::to_string(kRoutingPlanSchemaVersion) + ")");
    }
    if (plan.fab_tier == FabTier::Custom)
        push_err(errors, "fab_tier", "The plan requires a preset fab tier");
    for (std::size_t gi = 0; gi < plan.gate_loops.size(); ++gi) {
        const GateLoopSpec& gl = plan.gate_loops[gi];
        const std::string gp = index_path("gate_loops", gi);
        if (gl.drive_net.empty()) {
            push_err(errors, join_path(gp, "drive_net"), "drive_net must not be empty");
        }
        if (gl.return_net.empty()) {
            push_err(errors, join_path(gp, "return_net"), "return_net must not be empty");
        }
        if (!gl.drive_net.empty() && gl.drive_net == gl.return_net) {
            push_err(errors, join_path(gp, "return_net"), "return_net must differ from drive_net");
        }
        if (!gl.gate_net.empty() && gl.gate_net == gl.return_net) {
            push_err(errors, join_path(gp, "gate_net"), "gate_net must differ from return_net");
        }
        if (!std::isfinite(gl.max_separation_um) || gl.max_separation_um <= 0.0) {
            push_err(errors, join_path(gp, "max_separation_um"), "max_separation_um must be positive");
        }
        if (!std::isfinite(gl.endpoint_return_via_radius_um) || gl.endpoint_return_via_radius_um <= 0.0) {
            push_err(errors, join_path(gp, "endpoint_return_via_radius_um"),
                     "endpoint_return_via_radius_um must be positive");
        }
        if (!std::isfinite(gl.max_loop_area_mm2) || gl.max_loop_area_mm2 < 0.0) {
            push_err(errors, join_path(gp, "max_loop_area_mm2"), "max_loop_area_mm2 must be non-negative");
        }
    }
    for (std::size_t i = 0; i < plan.power_layer_allowlist.size(); ++i) {
        PlaneSpec grant;
        std::string error;
        if (!parse_plane_spec(plan.power_layer_allowlist[i], grant, error))
            push_err(errors, index_path("power_layer_allowlist", i), error);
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
                std::map<std::string, std::string> layer_nets;
                for (std::size_t k = 0; k < p.plane_specs.size(); ++k) {
                    PlaneSpec parsed;
                    std::string err;
                    if (!parse_plane_spec(p.plane_specs[k], parsed, err)) {
                        push_err(errors, index_path(join_path(pp, "plane_specs"), k), err);
                    } else if (!p.allow_split_planes &&
                               layer_nets.emplace(parsed.layer_name, parsed.net_name).first->second != parsed.net_name) {
                        push_err(errors, index_path(join_path(pp, "plane_specs"), k),
                                 "Use only one net per layer when allow_split_planes is false.");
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
                auto check_mm_limit = [&](const std::optional<double>& v, const std::string& path) {
                    if (!v) return;
                    if (!std::isfinite(*v) || *v < 0.0 || !valid_length_um(*v * 1000.0)) {
                        push_err(errors, path, "must be finite, non-negative, and within the board length limit");
                    }
                };
                auto check_share = [&](const std::optional<double>& v, const std::string& path) {
                    if (!v) return;
                    if (!std::isfinite(*v) || *v < 0.0 || *v > 1.0) {
                        push_err(errors, path, "max_narrow_share must be finite and within [0.0, 1.0]");
                    }
                };
                auto check_opt_layers = [&](const std::optional<std::vector<std::string>>& v, const std::string& path) {
                    if (!v) return;
                    check_non_empty_strings(*v, path, errors);
                };
                check_non_negative_opt(p.skew_budget_mm, join_path(pp, "skew_budget_mm"), errors);
                check_non_negative_opt(p.skew_budget_ps, join_path(pp, "skew_budget_ps"), errors);
                check_mm_limit(p.max_breakout_mm, join_path(pp, "max_breakout_mm"));
                check_mm_limit(p.max_leg_length_mm, join_path(pp, "max_leg_length_mm"));
                check_mm_limit(p.uncoupled_length_limit_mm, join_path(pp, "uncoupled_length_limit_mm"));
                check_share(p.max_narrow_share, join_path(pp, "max_narrow_share"));
                check_opt_layers(p.narrow_leg_layers, join_path(pp, "narrow_leg_layers"));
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
                    if (r.trunk_width_um) {
                        if (!std::isfinite(*r.trunk_width_um) || *r.trunk_width_um <= 0.0 ||
                            !valid_length_um(*r.trunk_width_um)) {
                            push_err(errors, join_path(rp, "trunk_width_um"),
                                     "trunk_width_um must be finite and within (0, kMaxLengthUm]");
                        } else if (r.width_um > 0.0 && std::abs(r.width_um - *r.trunk_width_um) > 1e-6) {
                            push_err(errors, join_path(rp, "trunk_width_um"),
                                     "width_um and trunk_width_um disagree; use trunk_width_um and breakout_width_um");
                        }
                    }
                    if (r.trunk_gap_um) {
                        if (!std::isfinite(*r.trunk_gap_um) || *r.trunk_gap_um <= 0.0 ||
                            !valid_length_um(*r.trunk_gap_um)) {
                            push_err(errors, join_path(rp, "trunk_gap_um"),
                                     "trunk_gap_um must be finite and within (0, kMaxLengthUm]");
                        } else if (r.gap_um > 0.0 && std::abs(r.gap_um - *r.trunk_gap_um) > 1e-6) {
                            push_err(errors, join_path(rp, "trunk_gap_um"),
                                     "gap_um and trunk_gap_um disagree; use trunk_gap_um");
                        }
                    }
                    if (r.breakout_width_um) {
                        if (!std::isfinite(*r.breakout_width_um) || *r.breakout_width_um <= 0.0 ||
                            !valid_length_um(*r.breakout_width_um)) {
                            push_err(errors, join_path(rp, "breakout_width_um"),
                                     "breakout_width_um must be finite and within (0, kMaxLengthUm]");
                        } else {
                            const double eff_tw = r.trunk_width_um ? *r.trunk_width_um : r.width_um;
                            if (eff_tw > 0.0 && *r.breakout_width_um > eff_tw + 1e-6) {
                                push_err(errors, join_path(rp, "breakout_width_um"),
                                         "breakout_width_um must not exceed trunk width");
                            }
                        }
                    }
                    check_non_negative_opt(r.skew_budget_mm, join_path(rp, "skew_budget_mm"), errors);
                    check_non_negative_opt(r.skew_budget_ps, join_path(rp, "skew_budget_ps"), errors);
                    check_mm_limit(r.max_breakout_mm, join_path(rp, "max_breakout_mm"));
                    check_mm_limit(r.max_leg_length_mm, join_path(rp, "max_leg_length_mm"));
                    check_mm_limit(r.uncoupled_length_limit_mm, join_path(rp, "uncoupled_length_limit_mm"));
                    check_share(r.max_narrow_share, join_path(rp, "max_narrow_share"));
                    check_opt_layers(r.narrow_leg_layers, join_path(rp, "narrow_leg_layers"));
                    if (r.path.size() == 1) push_err(errors, join_path(rp, "path"), "path must have a source and a load");
                    std::set<std::string> stops;
                    for (std::size_t j = 0; j < r.path.size(); ++j)
                        for (const auto& pad : r.path[j])
                            if (!stops.insert(pad).second)
                                push_err(errors, index_path(join_path(rp, "path"), j), "duplicate pad '" + pad + "'");
                }
                break;
            }
            case PlanStageKind::Route: {
                const auto& p = std::get<RouteStageParams>(st.params);
                if (p.guide_mode != "soft" && p.guide_mode != "hard") {
                    push_err(errors, join_path(pp, "guide_mode"),
                             "guide_mode must be 'soft' or 'hard' (got '" + p.guide_mode + "')");
                }
                for (std::size_t gi = 0; gi < p.guide_layers.size(); ++gi) {
                    if (!is_user_guide_layer(p.guide_layers[gi])) {
                        push_err(errors, index_path(join_path(pp, "guide_layers"), gi),
                                 "guide_layers entry must be a KiCad User.* layer (e.g. User.Drawings, User.1)");
                    }
                }
                if (p.place_mode != "off" && p.place_mode != "missing" && p.place_mode != "all") {
                    push_err(errors, join_path(pp, "place_mode"),
                             "place_mode must be 'off', 'missing', or 'all' (got '" + p.place_mode + "')");
                }
                if (p.place_rounds < 1 || p.place_rounds > 20) {
                    push_err(errors, join_path(pp, "place_rounds"), "place_rounds must be in range [1, 20]");
                }
                if (!p.floorplan.empty() && p.place_mode == "off") {
                    push_err(errors, join_path(pp, "floorplan"), "floorplan cannot be combined with place_mode='off'");
                }
                if (p.portfolio < 1 || p.portfolio > 16) {
                    push_err(errors, join_path(pp, "portfolio"), "portfolio must be in range [1, 16]");
                }
                if (p.threads < 0 || p.threads > 256) {
                    push_err(errors, join_path(pp, "threads"), "threads must be in range [0, 256]");
                }
                if (p.max_iterations < 1 || p.max_iterations > 10000) {
                    push_err(errors, join_path(pp, "max_iterations"), "max_iterations must be in range [1, 10000]");
                }
                check_track_targets(p, pp, errors);
                if (p.clearance_scale && (!std::isfinite(*p.clearance_scale) || *p.clearance_scale < 1.0)) {
                    push_err(errors, join_path(pp, "clearance_scale"), "clearance_scale must be finite and at least 1");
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
                    if (g.net_patterns.empty() && g.driver.empty()) {
                        push_err(errors, join_path(gp, "net_patterns"),
                                 "group must declare at least one net pattern or a driver pin");
                    } else if (!g.net_patterns.empty()) {
                        check_non_empty_strings(g.net_patterns, join_path(gp, "net_patterns"), errors);
                    }
                    if (!g.receivers.empty() && g.driver.empty()) {
                        push_err(errors, join_path(gp, "receivers"), "receivers requires driver");
                    }
                    if (!g.receivers.empty()) {
                        check_non_empty_strings(g.receivers, join_path(gp, "receivers"), errors);
                    }
                    check_positive_opt(g.target_mm, join_path(gp, "target_mm"), errors);
                    check_positive_opt(g.target_ps, join_path(gp, "target_ps"), errors);
                    check_non_negative_opt(g.tolerance_mm, join_path(gp, "tolerance_mm"), errors);
                    check_non_negative_opt(g.tolerance_ps, join_path(gp, "tolerance_ps"), errors);
                    check_non_negative_opt(g.max_diff_mm, join_path(gp, "max_diff_mm"), errors);
                    check_non_negative_opt(g.max_diff_ps, join_path(gp, "max_diff_ps"), errors);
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
                for (const auto& [cls, mm] : p.decoupling_mm_by_class) {
                    if (cls.find_first_not_of(" \t\r\n") == std::string::npos || !(mm > 0) || !valid_length_um(mm * 1000.0))
                        push_err(errors, join_path(join_path(pp, "decoupling_mm_by_class"), cls),
                                 "Specify a net class and a positive distance in mm within the board limit.");
                }
                break;
            }
        }
    }
    return errors;
}

// ---------------------------------------------------------------------------
// KiCad IPC plugin routing plan schema (kind = "hyperroute_routing_plan")
// ---------------------------------------------------------------------------

bool read_choice_str(const JsonValue& v, const std::string& path,
                     std::initializer_list<std::string_view> choices, std::string& out,
                     std::vector<PlanValidationError>& errors) {
    if (!read_string(v, path, out, errors)) return false;
    for (std::string_view c : choices) {
        if (out == c) return true;
    }
    push_err(errors, path, "invalid value '" + out + "'", &v);
    return false;
}

FabTier parse_fab_tier(const std::string& tier) {
    if (tier == "standard") return FabTier::Standard;
    if (tier == "advanced") return FabTier::Advanced;
    if (tier == "hdi") return FabTier::Hdi;
    return FabTier::None;
}

bool read_trimmed_non_empty_array(const JsonValue& v, const std::string& path, std::vector<std::string>& out,
                                  std::vector<PlanValidationError>& errors) {
    if (!read_string_array(v, path, out, errors)) return false;
    bool ok = true;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::string& s = out[i];
        const bool blank = s.find_first_not_of(" \t\r\n") == std::string::npos;
        if (blank || s.find('\n') != std::string::npos || s.find('\r') != std::string::npos) {
            push_err(errors, index_path(path, i), "must be a non-empty single-line string", &v);
            ok = false;
        }
    }
    return ok;
}

void parse_plugin_routing_plan_object(const JsonValue& root, PlanParseResult& res) {
    bool has_schema_version = false;
    bool has_gates = false;
    bool has_stages = false;
    const JsonValue* gates_val = nullptr;
    const JsonValue* stages_val = nullptr;
    const JsonValue* exec_val = nullptr;
    std::string preset = "standard";

    for (std::size_t oi = 0; oi < root.obj_keys.size(); ++oi) {
        const std::string& k = root.obj_keys[oi];
        const JsonValue& v = root.obj_vals[oi];
        if (k == "schema_version") {
            has_schema_version = true;
            read_int(v, "schema_version", res.plan.schema_version, res.errors);
        } else if (k == "kind") {
            // Already validated by caller to equal kPluginPlanKind.
        } else if (k == "pin_constraints") {
            parse_pin_constraints(v, res.plan, res.errors);
        } else if (k == "preset") {
            read_choice_str(v, "preset",
                            {"standard", "fast_wide_batch", "power_plane", "high_completeness_portfolio"}, preset,
                            res.errors);
        } else if (k == "gates") {
            has_gates = true;
            gates_val = &v;
        } else if (k == "stages") {
            has_stages = true;
            stages_val = &v;
        } else if (k == "execution") {
            exec_val = &v;
        } else {
            push_unknown_key(res.errors, k, v, "top-level key", k,
                             {"schema_version", "kind", "preset", "gates", "stages", "execution", "pin_constraints"}, " in plugin routing plan");
        }
    }

    if (!has_schema_version) {
        push_err(res.errors, "schema_version", "missing required field 'schema_version'", &root);
    }
    if (!has_gates) {
        push_err(res.errors, "gates", "missing required field 'gates'", &root);
    }
    if (!has_stages) {
        push_err(res.errors, "stages", "missing required field 'stages'", &root);
    }

    bool gate_single_verdict = false;
    bool gate_improvement = false;
    bool gate_rollback = false;
    bool gate_zero_new_drc = true;
    if (gates_val != nullptr) {
        if (gates_val->kind != JsonValue::Kind::Object) {
            push_err(res.errors, "gates", "expected gates object", gates_val);
        } else {
            for (std::size_t gi = 0; gi < gates_val->obj_keys.size(); ++gi) {
                const std::string& gk = gates_val->obj_keys[gi];
                const JsonValue& gv = gates_val->obj_vals[gi];
                const std::string gkp = join_path("gates", gk);
                if (gk == "single_verdict") {
                    read_bool(gv, gkp, gate_single_verdict, res.errors);
                } else if (gk == "improvement_gate") {
                    read_bool(gv, gkp, gate_improvement, res.errors);
                } else if (gk == "rollback_on_regression") {
                    read_bool(gv, gkp, gate_rollback, res.errors);
                } else if (gk == "zero_new_drc") {
                    if (read_bool(gv, gkp, gate_zero_new_drc, res.errors) && !gate_zero_new_drc) {
                        push_err(res.errors, gkp, "zero_new_drc gate must be true", &gv);
                    }
                } else {
                    push_unknown_key(res.errors, gkp, gv, "gates key", gk,
                                     {"single_verdict", "improvement_gate", "rollback_on_regression",
                                      "zero_new_drc"});
                }
            }
        }
    }

    if (exec_val != nullptr) {
        if (exec_val->kind != JsonValue::Kind::Object) {
            push_err(res.errors, "execution", "expected execution object", exec_val);
        } else {
            for (std::size_t ei = 0; ei < exec_val->obj_keys.size(); ++ei) {
                const std::string& ek = exec_val->obj_keys[ei];
                const JsonValue& ev = exec_val->obj_vals[ei];
                const std::string ekp = join_path("execution", ek);
                std::string s;
                bool b = false;
                int iv = 0;
                if (ek == "plan_path" || ek == "save_plan_path" || ek == "report_path") {
                    read_string(ev, ekp, s, res.errors);
                } else if (ek == "verbose") {
                    read_bool(ev, ekp, b, res.errors);
                } else if (ek == "max_log_lines") {
                    if (read_int(ev, ekp, iv, res.errors) && (iv < 10 || iv > 50000)) {
                        push_err(res.errors, ekp, "max_log_lines must be in range [10, 50000]", &ev);
                    }
                } else {
                    push_unknown_key(res.errors, ekp, ev, "execution key", ek,
                                     {"plan_path", "save_plan_path", "report_path", "verbose", "max_log_lines"});
                }
            }
        }
    }

    std::vector<std::string> rules_protect_nets;
    std::string protect_path;
    bool rules_enabled = false;
    bool route_drop_dangling = false;
    bool route_enabled_flag = false;
    bool matching_add_teardrops = false;
    std::string matching_drop_options;
    bool matching_enabled_flag = false;
    bool verify_refill = false;

    if (stages_val != nullptr) {
        if (stages_val->kind != JsonValue::Kind::Array || stages_val->arr_val.empty()) {
            push_err(res.errors, "stages", "stages must be a non-empty array of stage objects", stages_val);
        } else {
            std::set<std::string> seen_stage_ids;
            for (std::size_t i = 0; i < stages_val->arr_val.size(); ++i) {
                const std::string sp = index_path("stages", i);
                const JsonValue& sv = stages_val->arr_val[i];
                if (sv.kind != JsonValue::Kind::Object) {
                    push_err(res.errors, sp, "expected stage object", &sv);
                    continue;
                }
                std::string sid;
                bool has_id = false;
                bool has_enabled = false;
                bool st_enabled = false;
                const JsonValue* opts_val = nullptr;
                for (std::size_t si = 0; si < sv.obj_keys.size(); ++si) {
                    const std::string& sk = sv.obj_keys[si];
                    const JsonValue& sval = sv.obj_vals[si];
                    const std::string skp = join_path(sp, sk);
                    if (sk == "id") {
                        has_id = true;
                        if (read_choice_str(sval, skp,
                                            {"rules", "planes", "fanout", "differential", "route", "matching_audit"},
                                            sid, res.errors)) {
                            if (!seen_stage_ids.insert(sid).second) {
                                push_err(res.errors, skp, "duplicate stage id '" + sid + "'", &sval);
                            }
                        }
                    } else if (sk == "enabled") {
                        has_enabled = true;
                        read_bool(sval, skp, st_enabled, res.errors);
                    } else if (sk == "options") {
                        opts_val = &sval;
                    } else {
                        push_unknown_key(res.errors, skp, sval, "plugin stage key", sk,
                                         {"id", "enabled", "options"});
                    }
                }
                if (!has_id) push_err(res.errors, join_path(sp, "id"), "missing required field 'id'", &sv);
                if (!has_enabled) {
                    push_err(res.errors, join_path(sp, "enabled"), "missing required field 'enabled'", &sv);
                }
                if (opts_val == nullptr) {
                    push_err(res.errors, join_path(sp, "options"), "missing required field 'options'", &sv);
                    continue;
                }
                const std::string op = join_path(sp, "options");
                if (opts_val->kind != JsonValue::Kind::Object) {
                    push_err(res.errors, op, "expected options object", opts_val);
                    continue;
                }

                // Keep disabled tabs editable. Reject unsupported requests before the
                // conversion changes the stage indices or removes the original option.
                if (st_enabled) {
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const auto& key = opts_val->obj_keys[oi];
                        const auto& v = opts_val->obj_vals[oi];
                        bool unsupported = false;
                        if (sid == "rules") {
                            unsupported = ((key == "keep_away" || key == "obstacle_zones") && !v.arr_val.empty()) ||
                                          (key == "layer_cost_multipliers" && !v.obj_keys.empty()) ||
                                          (key == "neckdown_um" && v.num_val != 1000) ||
                                          (key == "clearance_margin_um" && v.num_val != 10);
                        } else if (sid == "planes") {
                            unsupported = (key == "net_currents" && !v.arr_val.empty()) ||
                                          (key == "temp_rise_c" && v.num_val != 10) ||
                                          (key == "stitch_spacing_mm" && v.num_val > 0) ||
                                          (key == "starved_thermal_recovery" && v.bool_val);
                        } else if (sid == "fanout") {
                            unsupported = ((key == "bga_escape_mode" || key == "qfn_escape_mode") && v.str_val != "auto") ||
                                          (key == "via_span" && v.str_val != "through") ||
                                          (key == "via_span_layers" && !v.str_val.empty());
                        } else if (sid == "differential") {
                            unsupported = key == "target_impedance_ohm" || key == "impedance_tolerance_pct" ||
                                          (key == "return_via_check" && v.bool_val);
                        } else if (sid == "route") {
                            unsupported = ((key == "only_parts" || key == "reroute_nets" || key == "skip_nets") &&
                                           !v.arr_val.empty()) ||
                                          ((key == "time_limit_s" || key == "watchdog_s" || key == "live_port") && v.num_val > 0) ||
                                          (key == "live" && v.bool_val) ||
                                          ((key == "checkpoint" || key == "initial_session") && !v.str_val.empty()) ||
                                          (key == "incremental_scope" && v.str_val != "all");
                        } else if (sid == "matching_audit") {
                            unsupported = ((key == "impedance_audit" || key == "si_audit" || key == "hygiene_audit") &&
                                           v.bool_val) ||
                                          (key == "max_drill_mm" && v.num_val > 0) ||
                                          (key == "html_audit_report" && !v.str_val.empty()) ||
                                          (key == "html_selective_color" && !v.bool_val);
                        }
                        if (unsupported)
                            push_err(res.errors, join_path(op, key), "The routing plan cannot enforce this option.", &v);
                    }
                }
                if (sid == "rules") {
                    rules_enabled = st_enabled;
                    bool strict_sizes = true;
                    std::string fab_escalation = "none";
                    std::string tier = "none";
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        std::vector<std::string> sl;
                        double d = 0.0;
                        if (ok == "strict_sizes") {
                            read_bool(ov, okp, strict_sizes, res.errors);
                        } else if (ok == "no_neckdown_classes" && st_enabled) {
                            read_trimmed_non_empty_array(ov, okp, res.plan.no_neckdown_classes, res.errors);
                        } else if (ok == "no_neckdown_classes" || ok == "obstacle_zones") {
                            read_trimmed_non_empty_array(ov, okp, sl, res.errors);
                        } else if (ok == "keep_away") {
                            if (read_trimmed_non_empty_array(ov, okp, sl, res.errors)) {
                                for (std::size_t ki = 0; ki < sl.size(); ++ki) {
                                    const auto pos = sl[ki].find(':');
                                    if (pos == std::string::npos || pos == 0 || pos + 1 >= sl[ki].size()) {
                                        push_err(res.errors, index_path(okp, ki),
                                                 "keep_away must use GROUP_A:GROUP_B format", &ov);
                                    }
                                }
                            }
                        } else if (ok == "layer_cost_multipliers") {
                            if (ov.kind != JsonValue::Kind::Object) {
                                push_err(res.errors, okp, "expected object mapping layer name to positive number", &ov);
                            } else {
                                for (std::size_t li = 0; li < ov.obj_keys.size(); ++li) {
                                    double mv = 0.0;
                                    const std::string lkp = join_path(okp, ov.obj_keys[li]);
                                    if (read_double(ov.obj_vals[li], lkp, mv, res.errors) &&
                                        (!std::isfinite(mv) || mv <= 0.0)) {
                                        push_err(res.errors, lkp, "layer cost multiplier must be > 0", &ov.obj_vals[li]);
                                    }
                                }
                            }
                        } else if (ok == "protect_nets") {
                            protect_path = okp;
                            read_trimmed_non_empty_array(ov, okp, rules_protect_nets, res.errors);
                        } else if (ok == "fab_tier") {
                            read_choice_str(ov, okp, {"none", "standard", "advanced", "hdi"}, tier, res.errors);
                        } else if (ok == "fab_escalation") {
                            read_choice_str(ov, okp,
                                            {"none", "disclosed_stepdown"},
                                            fab_escalation, res.errors);
                        } else if (ok == "neckdown_um" || ok == "clearance_margin_um") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d < 0.0)) {
                                push_err(res.errors, okp, "must be a finite non-negative number", &ov);
                            }
                        } else {
                            push_unknown_key(res.errors, okp, ov, "rules option", ok,
                                             {"strict_sizes", "no_neckdown_classes", "obstacle_zones",
                                              "keep_away", "layer_cost_multipliers", "protect_nets", "fab_tier",
                                              "fab_escalation", "neckdown_um", "clearance_margin_um"});
                        }
                    }
                    if (st_enabled) {
                        if (strict_sizes != (tier == "none")) {
                            push_err(res.errors, join_path(op, "fab_tier"),
                                     "Use a specific fab tier only with strict_sizes=false", opts_val);
                        }
                        res.plan.fab_tier = parse_fab_tier(tier);
                    }
                    if (strict_sizes && fab_escalation != "none") {
                        push_err(res.errors, join_path(op, "fab_escalation"),
                                 "disclosed fab_escalation requires strict_sizes=false", opts_val);
                    }
                } else if (sid == "planes") {
                    AutoPlanesStageParams ap;
                    ap.auto_detect = false;
                    ap.allow_split_planes = true;
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        std::vector<std::string> sl;
                        bool b = false;
                        double d = 0.0;
                        if (ok == "auto_planes") {
                            read_bool(ov, okp, ap.auto_detect, res.errors);
                        } else if (ok == "planes") {
                            read_trimmed_non_empty_array(ov, okp, ap.plane_specs, res.errors);
                        } else if (ok == "plane_share_um") {
                            read_double(ov, okp, ap.plane_share_um, res.errors);
                        } else if (ok == "plane_solid_nets") {
                            read_trimmed_non_empty_array(ov, okp, ap.solid_nets, res.errors);
                        } else if (ok == "net_currents") {
                            read_trimmed_non_empty_array(ov, okp, sl, res.errors);
                        } else if (ok == "temp_rise_c") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d <= 0.0)) {
                                push_err(res.errors, okp, "temp_rise_c must be > 0", &ov);
                            }
                        } else if (ok == "stitch_spacing_mm") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d < 0.0)) {
                                push_err(res.errors, okp, "stitch_spacing_mm must be >= 0", &ov);
                            }
                        } else if (ok == "verify_refill" || ok == "starved_thermal_recovery") {
                            if (read_bool(ov, okp, b, res.errors) && ok == "verify_refill") verify_refill = st_enabled && b;
                        } else {
                            push_unknown_key(res.errors, okp, ov, "planes option", ok,
                                             {"auto_planes", "planes", "plane_share_um", "plane_solid_nets",
                                              "net_currents", "temp_rise_c", "stitch_spacing_mm", "verify_refill",
                                              "starved_thermal_recovery"});
                        }
                    }
                    PlanStage st;
                    st.id = "planes";
                    st.kind = PlanStageKind::AutoPlanes;
                    st.enabled = st_enabled;
                    st.rollback_on_regression = gate_rollback;
                    st.strict_objective = gate_improvement;
                    st.params = std::move(ap);
                    res.plan.stages.push_back(std::move(st));
                } else if (sid == "fanout") {
                    EscapeStageParams ep;
                    ep.escape_planner = false;
                    std::vector<std::string> bga_refs;
                    std::vector<std::string> qfn_refs;
                    std::string via_span = "through";
                    std::string via_span_layers;
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        std::string s;
                        if (ok == "escape_planner") {
                            read_bool(ov, okp, ep.escape_planner, res.errors);
                        } else if (ok == "escape_lanes") {
                            read_bool(ov, okp, ep.escape_lanes, res.errors);
                        } else if (ok == "bga_escape_mode") {
                            read_choice_str(ov, okp, {"off", "auto", "dogbone", "channel", "via_in_pad"}, s,
                                            res.errors);
                        } else if (ok == "qfn_escape_mode") {
                            read_choice_str(ov, okp, {"off", "auto", "straight", "fan45", "under_pad"}, s, res.errors);
                        } else if (ok == "bga_refs") {
                            read_trimmed_non_empty_array(ov, okp, bga_refs, res.errors);
                        } else if (ok == "qfn_refs") {
                            read_trimmed_non_empty_array(ov, okp, qfn_refs, res.errors);
                        } else if (ok == "via_span") {
                            read_choice_str(ov, okp, {"through", "blind", "buried", "micro", "custom"}, via_span,
                                            res.errors);
                        } else if (ok == "via_span_layers") {
                            read_string(ov, okp, via_span_layers, res.errors);
                        } else {
                            push_unknown_key(res.errors, okp, ov, "fanout option", ok,
                                             {"escape_planner", "escape_lanes", "bga_escape_mode",
                                              "qfn_escape_mode", "bga_refs", "qfn_refs", "via_span",
                                              "via_span_layers"});
                        }
                    }
                    if (via_span == "custom" && via_span_layers.empty()) {
                        push_err(res.errors, join_path(op, "via_span_layers"),
                                 "via_span_layers is required when via_span is 'custom'", opts_val);
                    }
                    ep.target_refs = std::move(bga_refs);
                    ep.target_refs.insert(ep.target_refs.end(), qfn_refs.begin(), qfn_refs.end());
                    PlanStage st;
                    st.id = "fanout";
                    st.kind = PlanStageKind::Escape;
                    st.enabled = st_enabled;
                    st.rollback_on_regression = gate_rollback;
                    st.strict_objective = gate_improvement;
                    st.params = std::move(ep);
                    res.plan.stages.push_back(std::move(st));
                } else if (sid == "differential") {
                    DiffPairsStageParams dp;
                    bool diff_opt_enabled = false;
                    std::vector<std::string> pairs;
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        double d = 0.0;
                        bool b = false;
                        if (ok == "enabled") {
                            read_bool(ov, okp, diff_opt_enabled, res.errors);
                        } else if (ok == "routing_mode") {
                            std::string s;
                            if (read_choice_str(ov, okp, {"joint", "lead_and_follow"}, s, res.errors)) {
                                dp.mode = *parse_diff_pair_stage_mode(s);
                            }
                        } else if (ok == "target_impedance_ohm") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d <= 0.0)) {
                                push_err(res.errors, okp, "target_impedance_ohm must be > 0", &ov);
                            }
                        } else if (ok == "impedance_tolerance_pct") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d < 0.0 || d > 50.0)) {
                                push_err(res.errors, okp, "impedance_tolerance_pct must be in [0, 50]", &ov);
                            }
                        } else if (ok == "max_skew_ps") {
                            read_opt_double(ov, okp, dp.skew_budget_ps, res.errors);
                        } else if (ok == "max_skew_mm") {
                            read_opt_double(ov, okp, dp.skew_budget_mm, res.errors);
                        } else if (ok == "return_via_check") {
                            read_bool(ov, okp, b, res.errors);
                        } else if (ok == "pairs") {
                            read_trimmed_non_empty_array(ov, okp, pairs, res.errors);
                        } else {
                            push_unknown_key(res.errors, okp, ov, "differential option", ok,
                                             {"enabled", "routing_mode", "target_impedance_ohm",
                                              "impedance_tolerance_pct", "max_skew_ps", "max_skew_mm",
                                              "return_via_check", "pairs"});
                        }
                    }
                    for (const std::string& pair_name : pairs) {
                        DiffPairRuleSpec r;
                        r.name = pair_name;
                        dp.pair_rules.push_back(std::move(r));
                    }
                    PlanStage st;
                    st.id = "differential";
                    st.kind = PlanStageKind::DiffPairs;
                    st.enabled = st_enabled && (diff_opt_enabled || !dp.pair_rules.empty());
                    st.rollback_on_regression = gate_rollback;
                    st.strict_objective = gate_improvement;
                    st.params = std::move(dp);
                    res.plan.stages.push_back(std::move(st));
                } else if (sid == "route") {
                    RouteStageParams rp;
                    bool inc_flag = true;
                    route_enabled_flag = st_enabled;
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        std::vector<std::string> sl;
                        std::string s;
                        bool b = false;
                        int iv = 0;
                        if (ok == "wide_batch") {
                            if (read_bool(ov, okp, rp.wide_batch, res.errors)) rp.wide_batch_explicit = true;
                        } else if (ok == "parallel_astar") {
                            read_bool(ov, okp, rp.parallel_astar, res.errors);
                        } else if (ok == "global_route") {
                            read_bool(ov, okp, rp.global_route, res.errors);
                        } else if (ok == "bus_corridors") {
                            read_bool(ov, okp, rp.bus_corridors, res.errors);
                        } else if (ok == "guide_layers") {
                            read_trimmed_non_empty_array(ov, okp, rp.guide_layers, res.errors);
                        } else if (ok == "guide_mode") {
                            read_choice_str(ov, okp, {"soft", "hard"}, rp.guide_mode, res.errors);
                        } else if (ok == "place_mode") {
                            read_choice_str(ov, okp, {"off", "missing", "all"}, rp.place_mode, res.errors);
                        } else if (ok == "place_rounds") {
                            read_int(ov, okp, rp.place_rounds, res.errors);
                        } else if (ok == "floorplan") {
                            read_string(ov, okp, rp.floorplan, res.errors);
                        } else if (ok == "portfolio") {
                            read_int(ov, okp, rp.portfolio, res.errors);
                        } else if (ok == "threads") {
                            read_int(ov, okp, rp.threads, res.errors);
                        } else if (ok == "max_iterations") {
                            if (read_int(ov, okp, rp.max_iterations, res.errors)) rp.max_iterations_explicit = true;
                        } else if (ok == "track_targets") {
                            read_track_targets(ov, okp, rp, res.errors);
                        } else if (ok == "clearance_scale") {
                            read_clearance_scale(ov, okp, rp, res.errors);
                        } else if (ok == "time_limit_s" || ok == "watchdog_s") {
                            if (read_int(ov, okp, iv, res.errors) && iv < 0) {
                                push_err(res.errors, okp, "must be >= 0", &ov);
                            }
                        } else if (ok == "live") {
                            read_bool(ov, okp, b, res.errors);
                        } else if (ok == "live_port") {
                            if (read_int(ov, okp, iv, res.errors) && (iv < 0 || iv > 65535)) {
                                push_err(res.errors, okp, "live_port must be in [0, 65535]", &ov);
                            }
                        } else if (ok == "checkpoint" || ok == "initial_session") {
                            read_string(ov, okp, s, res.errors);
                        } else if (ok == "incremental_scope") {
                            read_choice_str(ov, okp, {"all", "selected_nets", "selected_parts", "unrouted_only"}, s,
                                            res.errors);
                        } else if (ok == "incremental") {
                            read_bool(ov, okp, inc_flag, res.errors);
                        } else if (ok == "drop_dangling") {
                            read_bool(ov, okp, route_drop_dangling, res.errors);
                        } else if (ok == "only_nets") {
                            read_trimmed_non_empty_array(ov, okp, rp.net_patterns, res.errors);
                        } else if (ok == "only_parts" || ok == "reroute_nets" || ok == "skip_nets") {
                            read_trimmed_non_empty_array(ov, okp, sl, res.errors);
                        } else {
                            push_unknown_key(res.errors, okp, ov, "route option", ok,
                                             {"wide_batch", "parallel_astar", "global_route", "portfolio",
                                              "bus_corridors", "guide_layers", "guide_mode", "place_mode", "place_rounds", "floorplan",
                                              "threads", "max_iterations", "track_targets", "clearance_scale", "time_limit_s",
                                              "watchdog_s", "live", "live_port", "checkpoint", "initial_session",
                                              "incremental_scope", "incremental", "drop_dangling", "only_nets",
                                              "only_parts", "reroute_nets", "skip_nets"});
                        }
                    }
                    rp.incremental = inc_flag ? IncrementalMode::On : IncrementalMode::Off;
                    PlanStage st;
                    st.id = "route";
                    st.kind = PlanStageKind::Route;
                    st.enabled = st_enabled;
                    st.rollback_on_regression = gate_rollback;
                    st.strict_objective = gate_improvement;
                    st.params = std::move(rp);
                    res.plan.stages.push_back(std::move(st));
                } else if (sid == "matching_audit") {
                    LengthMatchStageParams lp;
                    bool match_lengths = false;
                    std::vector<std::string> lg;
                    matching_enabled_flag = st_enabled;
                    for (std::size_t oi = 0; oi < opts_val->obj_keys.size(); ++oi) {
                        const std::string& ok = opts_val->obj_keys[oi];
                        const JsonValue& ov = opts_val->obj_vals[oi];
                        const std::string okp = join_path(op, ok);
                        std::string s;
                        bool b = false;
                        double d = 0.0;
                        if (ok == "match_lengths") {
                            read_bool(ov, okp, match_lengths, res.errors);
                        } else if (ok == "time_matching") {
                            read_bool(ov, okp, lp.time_matching, res.errors);
                        } else if (ok == "length_groups") {
                            read_trimmed_non_empty_array(ov, okp, lg, res.errors);
                        } else if (ok == "impedance_audit" || ok == "si_audit" || ok == "hygiene_audit" ||
                                   ok == "html_selective_color") {
                            read_bool(ov, okp, b, res.errors);
                        } else if (ok == "add_teardrops") {
                            read_bool(ov, okp, matching_add_teardrops, res.errors);
                        } else if (ok == "teardrop_options") {
                            read_teardrop_settings(ov, okp, matching_drop_options, res.errors);
                        } else if (ok == "max_drill_mm") {
                            if (read_double(ov, okp, d, res.errors) && (!std::isfinite(d) || d < 0.0)) {
                                push_err(res.errors, okp, "max_drill_mm must be >= 0", &ov);
                            }
                        } else if (ok == "html_audit_report") {
                            read_string(ov, okp, s, res.errors);
                        } else {
                            push_unknown_key(res.errors, okp, ov, "matching_audit option", ok,
                                             {"match_lengths", "time_matching", "length_groups",
                                              "impedance_audit", "si_audit", "hygiene_audit",
                                              "html_selective_color", "add_teardrops", "teardrop_options", "max_drill_mm",
                                              "html_audit_report"});
                        }
                    }
                    for (std::size_t gi = 0; gi < lg.size(); ++gi) {
                        PlanLengthMatchGroupSpec g;
                        g.name = "group_" + std::to_string(gi + 1);
                        g.net_patterns = {lg[gi]};
                        lp.groups.push_back(std::move(g));
                    }
                    PlanStage st;
                    st.id = "matching_audit";
                    st.kind = PlanStageKind::LengthMatch;
                    st.enabled = st_enabled && (match_lengths || !lp.groups.empty() || lp.time_matching);
                    st.rollback_on_regression = gate_rollback;
                    st.strict_objective = gate_improvement;
                    st.params = std::move(lp);
                    res.plan.stages.push_back(std::move(st));
                }
            }
        }
    }

    if (rules_enabled && !rules_protect_nets.empty()) {
        if (!route_enabled_flag)
            push_err(res.errors, protect_path, "Net protection requires an enabled route stage.");
        for (PlanStage& st : res.plan.stages) {
            if (st.kind == PlanStageKind::Route) {
                auto& rp = std::get<RouteStageParams>(st.params);
                rp.protect_nets = rules_protect_nets;
            }
        }
    }
    if ((route_enabled_flag && route_drop_dangling) || (matching_enabled_flag && matching_add_teardrops)) {
        CleanupHygieneStageParams cp;
        cp.cleanup = true;
        cp.drop_dangling = route_enabled_flag && route_drop_dangling;
        cp.teardrops = matching_enabled_flag && matching_add_teardrops;
        cp.teardrop_options = matching_drop_options;
        PlanStage st;
        st.id = "cleanup_hygiene";
        st.kind = PlanStageKind::CleanupHygiene;
        st.enabled = true;
        st.rollback_on_regression = gate_rollback;
        st.strict_objective = gate_improvement;
        st.params = cp;
        res.plan.stages.push_back(std::move(st));
    }
    if (gate_zero_new_drc || gate_single_verdict || verify_refill || res.plan.stages.empty()) {
        VerifyStageParams vp;
        vp.require_zero_drc = true;
        vp.min_routed_ratio = 1.0;
        vp.refill_zones = verify_refill;
        PlanStage st;
        st.id = "verify";
        st.kind = PlanStageKind::Verify;
        st.enabled = true;
        st.rollback_on_regression = false;
        st.params = vp;
        res.plan.stages.push_back(std::move(st));
    }

    res.plan.name = preset;
    res.plan.description = "Imported from " + std::string(kPluginPlanKind) + " (preset=" + preset + ")";
    res.plan.fail_fast = false;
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

    // Check optional format discriminator "kind" to dispatch between pipeline plans
    // ("hyperroute_pipeline_plan" or omitted) and KiCad IPC plugin plans ("hyperroute_routing_plan").
    for (std::size_t oi = 0; oi < root.obj_keys.size(); ++oi) {
        if (root.obj_keys[oi] != "kind") continue;
        std::string kind_val;
        if (!read_string(root.obj_vals[oi], "kind", kind_val, res.errors)) {
            res.ok = false;
            return res;
        }
        if (kind_val == kPluginPlanKind) {
            parse_plugin_routing_plan_object(root, res);
            if (res.errors.empty()) {
                auto val_errors = validate_routing_plan(res.plan);
                res.errors.insert(res.errors.end(), val_errors.begin(), val_errors.end());
            }
            res.ok = res.errors.empty();
            return res;
        }
        if (kind_val != kPipelinePlanKind) {
            push_err(res.errors, "kind",
                     "unknown routing plan kind '" + kind_val + "' (expected '" + std::string(kPipelinePlanKind) +
                         "' or '" + std::string(kPluginPlanKind) + "')",
                     &root.obj_vals[oi]);
            res.ok = false;
            return res;
        }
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
        } else if (k == "kind") {
            // Already validated above.
        } else if (k == "name") {
            read_string(v, "name", res.plan.name, res.errors);
        } else if (k == "description") {
            read_string(v, "description", res.plan.description, res.errors);
        } else if (k == "fab_tier") {
            std::string tier;
            if (read_choice_str(v, k, {"none", "standard", "advanced", "hdi"}, tier, res.errors))
                res.plan.fab_tier = parse_fab_tier(tier);
        } else if (k == "pin_constraints") {
            parse_pin_constraints(v, res.plan, res.errors);
        } else if (k == "sense_taps") {
            parse_sense_taps(v, res.plan, res.errors);
        } else if (k == "decoupling_loops") {
            parse_decoupling_loops(v, res.plan, res.errors);
        } else if (k == "channels") {
            parse_channels(v, res.plan.channels, res.errors);
        } else if (k == "protection_checks") {
            parse_protection_checks(v, res.plan.protection_checks, res.errors);
        } else if (k == "rail_voltages") {
            parse_rail_voltages(v, res.plan, res.errors);
        } else if (k == "router_profile") {
            try {
                res.plan.router_profile = LayerDirectionProfile::project(v.source);
            } catch (const std::invalid_argument& e) {
                push_err(res.errors, k, e.what(), &v);
            }
        } else if (k == "passive_margins") {
            parse_passive_margins(v, res.plan, res.errors);
        } else if (k == "pdn_rails") {
            parse_pdn_rails(v, res.plan.pdn_rails, res.errors);
        } else if (k == "ground_joins") {
            parse_ground_joins(v, res.plan.ground_joins, res.errors);
        } else if (k == "copper_overlap") {
            parse_copper_overlap(v, res.plan.copper_overlap, res.errors);
        } else if (k == "parallel_runs") {
            parse_parallel_runs(v, res.plan.parallel_runs, res.errors);
        } else if (k == "xsignals") {
            parse_xsignals_array(v, res.plan.xsignals, res.errors);
        } else if (k == "xsignal_groups") {
            parse_xsignal_groups_array(v, res.plan.xsignal_groups, res.errors);
        } else if (k == "xsignal_discoveries") {
            parse_xsignal_discoveries_array(v, res.plan.xsignal_discoveries, res.errors);
        } else if (k == "zone_families") {
            parse_zone_families(v, res.plan, res.errors);
        } else if (k == "pad_vias") {
            parse_pad_vias(v, res.plan.pad_vias, res.errors);
        } else if (k == "protect_outer_power_layers") {
            read_bool(v, k, res.plan.protect_outer_power_layers, res.errors);
        } else if (k == "power_layer_allowlist") {
            read_trimmed_non_empty_array(v, k, res.plan.power_layer_allowlist, res.errors);
        } else if (k == "no_neckdown_classes") {
            read_trimmed_non_empty_array(v, k, res.plan.no_neckdown_classes, res.errors);
        } else if (k == "protected_areas") {
            parse_protected_areas(v, res.plan.protected_areas, res.errors);
        } else if (k == "gate_loops") {
            parse_gate_loops_array(v, k, res.plan.gate_loops, res.errors);
        } else if (k == "fail_fast") {
            read_bool(v, "fail_fast", res.plan.fail_fast, res.errors);
        } else if (k == "stages") {
            has_stages = true;
            stages_val = &v;
        } else {
            push_unknown_key(res.errors, k, v, "top-level key", k,
                             {"schema_version", "kind", "name", "description", "fab_tier", "pin_constraints",
                              "sense_taps", "decoupling_loops", "channels", "zone_families", "pad_vias",
                              "protect_outer_power_layers", "power_layer_allowlist",
                              "no_neckdown_classes", "protected_areas", "gate_loops", "protection_checks", "ground_joins",
                              "copper_overlap", "parallel_runs", "xsignals", "xsignal_groups", "xsignal_discoveries",
                              "rail_voltages", "passive_margins", "pdn_rails", "router_profile", "fail_fast", "stages"});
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
                    push_unknown_key(res.errors, skp, sval, "stage key", sk,
                                     {"stage", "id", "enabled", "rollback_on_regression", "strict_objective",
                                      "params"});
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

static void write_pin_constraints(std::ostringstream& os, const RoutingPlan& plan) {
    if (!plan.pin_constraints.empty()) {
        os << "  \"pin_constraints\": [\n";
        for (std::size_t i = 0; i < plan.pin_constraints.size(); ++i) {
            const auto& c = plan.pin_constraints[i];
            if (i) os << ",\n";
            os << "    {\"topology\": " << json_escape(c.topology);
            if (!c.net.empty()) os << ", \"net\": " << json_escape(c.net);
            else os << ", \"class\": " << json_escape(c.class_name);
            if (!c.hub.empty()) os << ", \"hub\": " << json_escape(c.hub);
            else {
                os << ", \"order\": ";
                write_string_array(os, c.order);
            }
            if (c.max_stub_mm) os << ", \"max_stub_mm\": " << json_double(*c.max_stub_mm);
            os << ", \"delays\": [";
            for (std::size_t j = 0; j < c.delays.size(); ++j) {
                const auto& d = c.delays[j];
                if (j) os << ", ";
                os << "{\"from\": " << json_escape(d.from) << ", \"to\": " << json_escape(d.to)
                   << ", \"min_ps\": " << json_double(d.min_ps) << ", \"max_ps\": " << json_double(d.max_ps) << "}";
            }
            os << "]}";
        }
        os << "\n  ],\n";
    }
}

std::string serialize_routing_plan_json(const RoutingPlan& plan) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << plan.schema_version << ",\n";
    os << "  \"kind\": " << json_escape(kPipelinePlanKind) << ",\n";
    os << "  \"name\": " << json_escape(plan.name) << ",\n";
    os << "  \"description\": " << json_escape(plan.description) << ",\n";
    os << "  \"fail_fast\": " << (plan.fail_fast ? "true" : "false") << ",\n";
    if (plan.fab_tier) os << "  \"fab_tier\": " << json_escape(fab_tier_name(*plan.fab_tier)) << ",\n";
    write_pin_constraints(os, plan);
    if (!plan.channels.empty()) {
        os << "  \"channels\": [\n";
        for (std::size_t i = 0; i < plan.channels.size(); ++i) {
            const auto& ch = plan.channels[i];
            if (i) os << ",\n";
            os << "    {\n";
            os << "      \"name\": " << json_escape(ch.name) << ",\n";
            if (!ch.net_class.empty()) os << "      \"net_class\": " << json_escape(ch.net_class) << ",\n";
            if (ch.skew_budget_mm) os << "      \"skew_budget_mm\": " << json_double(*ch.skew_budget_mm) << ",\n";
            if (ch.skew_budget_ps) os << "      \"skew_budget_ps\": " << json_double(*ch.skew_budget_ps) << ",\n";
            os << "      \"max_via_asymmetry\": " << ch.max_via_asymmetry << ",\n";
            os << "      \"max_stub_mm\": " << json_double(ch.max_stub_mm) << ",\n";
            os << "      \"uncoupled_launch_limit_mm\": " << json_double(ch.uncoupled_launch_limit_mm) << ",\n";
            if (ch.target_impedance_ohm)
                os << "      \"target_impedance_ohm\": " << json_double(*ch.target_impedance_ohm) << ",\n";
            if (ch.impedance_tolerance_ohm)
                os << "      \"impedance_tolerance_ohm\": " << json_double(*ch.impedance_tolerance_ohm) << ",\n";
            if (ch.coupled_width_um) os << "      \"coupled_width_um\": " << json_double(*ch.coupled_width_um) << ",\n";
            if (ch.coupled_gap_um) os << "      \"coupled_gap_um\": " << json_double(*ch.coupled_gap_um) << ",\n";
            os << "      \"gap_tolerance_um\": " << json_double(ch.gap_tolerance_um) << ",\n";
            os << "      \"min_ref_coverage_pct\": " << json_double(ch.min_ref_coverage_pct) << ",\n";
            os << "      \"allow_polarity_inversion\": " << (ch.allow_polarity_inversion ? "true" : "false") << ",\n";
            if (ch.source_package_delay_p_ps)
                os << "      \"source_package_delay_p_ps\": " << json_double(*ch.source_package_delay_p_ps) << ",\n";
            if (ch.source_package_delay_n_ps)
                os << "      \"source_package_delay_n_ps\": " << json_double(*ch.source_package_delay_n_ps) << ",\n";
            if (ch.load_package_delay_p_ps)
                os << "      \"load_package_delay_p_ps\": " << json_double(*ch.load_package_delay_p_ps) << ",\n";
            if (ch.load_package_delay_n_ps)
                os << "      \"load_package_delay_n_ps\": " << json_double(*ch.load_package_delay_n_ps) << ",\n";
            os << "      \"legs\": [";
            for (std::size_t li = 0; li < ch.legs.size(); ++li) {
                const auto& l = ch.legs[li];
                if (li) os << ",";
                os << "\n        {\"id\": " << json_escape(l.id)
                   << ", \"net_p\": " << json_escape(l.net_p)
                   << ", \"net_n\": " << json_escape(l.net_n)
                   << ", \"source_p\": " << json_escape(l.source_p)
                   << ", \"load_p\": " << json_escape(l.load_p)
                   << ", \"source_n\": " << json_escape(l.source_n)
                   << ", \"load_n\": " << json_escape(l.load_n);
                if (!l.esd_pads_p.empty()) {
                    os << ", \"esd_pads_p\": ";
                    write_string_array(os, l.esd_pads_p);
                }
                if (!l.esd_pads_n.empty()) {
                    os << ", \"esd_pads_n\": ";
                    write_string_array(os, l.esd_pads_n);
                }
                os << "}";
            }
            os << (ch.legs.empty() ? "]" : "\n      ]") << ",\n";
            os << "      \"series_components\": [";
            for (std::size_t si = 0; si < ch.series_components.size(); ++si) {
                const auto& sc = ch.series_components[si];
                if (si) os << ",";
                os << "\n        {\"id\": " << json_escape(sc.id)
                   << ", \"kind\": " << json_escape(sc.kind)
                   << ", \"p_in\": " << json_escape(sc.p_in)
                   << ", \"p_out\": " << json_escape(sc.p_out)
                   << ", \"n_in\": " << json_escape(sc.n_in)
                   << ", \"n_out\": " << json_escape(sc.n_out);
                if (sc.package_delay_p_ps)
                    os << ", \"package_delay_p_ps\": " << json_double(*sc.package_delay_p_ps);
                if (sc.package_delay_n_ps)
                    os << ", \"package_delay_n_ps\": " << json_double(*sc.package_delay_n_ps);
                os << "}";
            }
            os << (ch.series_components.empty() ? "]" : "\n      ]") << ",\n";
            os << "      \"mux_states\": [";
            for (std::size_t mi = 0; mi < ch.mux_states.size(); ++mi) {
                const auto& ms = ch.mux_states[mi];
                if (mi) os << ",";
                os << "\n        {\"state\": " << json_escape(ms.state) << ", \"leg_ids\": ";
                write_string_array(os, ms.leg_ids);
                os << ", \"mux_mappings\": [";
                for (std::size_t bi = 0; bi < ms.mux_mappings.size(); ++bi) {
                    const auto& mm = ms.mux_mappings[bi];
                    if (bi) os << ", ";
                    os << "{\"ref\": " << json_escape(mm.ref)
                       << ", \"p_in\": " << json_escape(mm.p_in)
                       << ", \"p_out\": " << json_escape(mm.p_out)
                       << ", \"n_in\": " << json_escape(mm.n_in)
                       << ", \"n_out\": " << json_escape(mm.n_out)
                       << ", \"polarity_inverted\": " << (mm.polarity_inverted ? "true" : "false");
                    if (mm.package_delay_p_ps)
                        os << ", \"package_delay_p_ps\": " << json_double(*mm.package_delay_p_ps);
                    if (mm.package_delay_n_ps)
                        os << ", \"package_delay_n_ps\": " << json_double(*mm.package_delay_n_ps);
                    os << "}";
                }
                os << "]}";
            }
            os << (ch.mux_states.empty() ? "]" : "\n      ]") << "\n";
            os << "    }";
        }
        os << "\n  ],\n";
    }
    if (plan.protect_outer_power_layers) os << "  \"protect_outer_power_layers\": true,\n";
    if (!plan.power_layer_allowlist.empty()) {
        os << "  \"power_layer_allowlist\": ";
        write_string_array(os, plan.power_layer_allowlist);
        os << ",\n";
    }
    if (!plan.no_neckdown_classes.empty()) {
        os << "  \"no_neckdown_classes\": ";
        write_string_array(os, plan.no_neckdown_classes);
        os << ",\n";
    }
    if (!plan.rail_voltages.empty()) {
        os << "  \"rail_voltages\": {\n";
        std::size_t rvi = 0;
        for (const auto& [net, rv] : plan.rail_voltages) {
            if (rvi++) os << ",\n";
            os << "    " << json_escape(net) << ": {\"voltage_v\": " << json_double(rv.voltage_v);
            if (!rv.source.empty()) os << ", \"source\": " << json_escape(rv.source);
            os << "}";
        }
        os << "\n  },\n";
    }
    if (plan.router_profile) os << "  \"router_profile\": " << plan.router_profile->json() << ",\n";
    if (plan.passive_margins) {
        const auto& pm = *plan.passive_margins;
        os << "  \"passive_margins\": {";
        bool first_pm = true;
        auto emit_pm = [&](const char* name, const std::optional<double>& v) {
            if (!v) return;
            if (!first_pm) os << ", ";
            first_pm = false;
            os << json_escape(name) << ": " << json_double(*v);
        };
        emit_pm("capacitor_voltage_margin", pm.capacitor_voltage_margin);
        emit_pm("resistor_power_margin", pm.resistor_power_margin);
        emit_pm("inductor_current_margin", pm.inductor_current_margin);
        os << "},\n";
    }
    if (!plan.pdn_rails.empty()) {
        os << "  \"pdn_rails\": [\n";
        for (std::size_t i = 0; i < plan.pdn_rails.size(); ++i) {
            const auto& r = plan.pdn_rails[i];
            if (i) os << ",\n";
            os << "    {\"net\": " << json_escape(r.net_name);
            if (r.voltage_v) os << ", \"voltage_v\": " << json_double(*r.voltage_v);
            if (r.ripple_fraction) os << ", \"ripple_fraction\": " << json_double(*r.ripple_fraction);
            if (r.current_step_a) os << ", \"current_step_a\": " << json_double(*r.current_step_a);
            if (r.vrm_r_ohm) os << ", \"vrm_r_ohm\": " << json_double(*r.vrm_r_ohm);
            if (r.vrm_l_h) os << ", \"vrm_l_nh\": " << json_double(*r.vrm_l_h * 1e9);
            os << "}";
        }
        os << "\n  ],\n";
    }
    if (!plan.protected_areas.empty()) {
        os << "  \"protected_areas\": [\n";
        for (std::size_t i = 0; i < plan.protected_areas.size(); ++i) {
            const auto& pa = plan.protected_areas[i];
            os << "    {\"zone\": " << json_escape(pa.zone) << ", \"net\": " << json_escape(pa.net) << "}"
               << (i + 1 < plan.protected_areas.size() ? ",\n" : "\n");
        }
        os << "  ],\n";
    }
    if (!plan.sense_taps.empty()) {
        os << "  \"sense_taps\": [\n";
        for (std::size_t i = 0; i < plan.sense_taps.size(); ++i) {
            const auto& st = plan.sense_taps[i];
            if (i) os << ",\n";
            os << "    {\"sense_pin\": " << json_escape(st.sense_pin);
            if (!st.name.empty()) os << ", \"name\": " << json_escape(st.name);
            if (!st.net.empty()) os << ", \"net\": " << json_escape(st.net);
            os << ", \"allowed_tap_pads\": ";
            write_string_array(os, st.allowed_tap_pads);
            os << ", \"forbidden_shared_load_pads\": ";
            write_string_array(os, st.forbidden_shared_load_pads);
            os << ", \"tap_radius_um\": " << json_double(st.tap_radius_um);
            if (!st.quiet_sense_nets.empty()) {
                os << ", \"quiet_sense_nets\": ";
                write_string_array(os, st.quiet_sense_nets);
            }
            os << ", \"quiet_keep_away\": [";
            for (std::size_t j = 0; j < st.quiet_keep_away.size(); ++j) {
                const auto& q = st.quiet_keep_away[j];
                if (j) os << ", ";
                os << "{\"min_clearance_um\": " << json_double(q.min_clearance_um)
                   << ", \"adjacent_layer_guard\": " << (q.adjacent_layer_guard ? "true" : "false")
                   << ", \"all_layers_projection\": " << (q.all_layers_projection ? "true" : "false")
                   << ", \"hard\": " << (q.hard ? "true" : "false")
                   << ", \"soft_penalty\": " << json_double(q.soft_penalty);
                if (!q.net.empty()) os << ", \"net\": " << json_escape(q.net);
                if (!q.zone_name.empty()) os << ", \"zone_name\": " << json_escape(q.zone_name);
                os << "}";
            }
            os << "]}";
        }
        os << "\n  ],\n";
    }
    if (!plan.decoupling_loops.empty()) {
        os << "  \"decoupling_loops\": [\n";
        for (std::size_t i = 0; i < plan.decoupling_loops.size(); ++i) {
            const auto& dl = plan.decoupling_loops[i];
            if (i) os << ",\n";
            os << "    {\"ic_supply_pin\": " << json_escape(dl.ic_supply_pin)
               << ", \"cap_supply_pad\": " << json_escape(dl.cap_supply_pad)
               << ", \"cap_return_pad\": " << json_escape(dl.cap_return_pad)
               << ", \"ic_return_pin\": " << json_escape(dl.ic_return_pin)
               << ", \"max_loop_mm\": " << json_double(dl.max_loop_mm);
            if (!dl.name.empty()) os << ", \"name\": " << json_escape(dl.name);
            if (!dl.role.empty()) os << ", \"role\": " << json_escape(dl.role);
            if (dl.max_detour_ratio) os << ", \"max_detour_ratio\": " << json_double(*dl.max_detour_ratio);
            if (dl.reserve_before_routing) os << ", \"reserve_before_routing\": true";
            os << "}";
        }
        os << "\n  ],\n";
    }
    if (!plan.protection_checks.empty()) {
        const auto list = [&](const auto& items, const auto& write) {
            os << "[";
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (i) os << ", ";
                write(items[i]);
            }
            os << "]";
        };
        const auto text = [&](const std::string& s) { os << json_escape(s); };
        const auto pair = [&](const std::pair<std::string, std::string>& p) {
            os << "[" << json_escape(p.first) << ", " << json_escape(p.second) << "]";
        };
        os << "  \"protection_checks\": ";
        list(plan.protection_checks, [&](const ProtectionCheckSpec& check) {
            os << "\n    {\"name\": " << json_escape(check.name) << ", \"source\": " << json_escape(check.source)
               << ", \"parts\": ";
            list(check.parts, [&](const ProtectionPartSpec& p) {
                os << "{\"ref\": " << json_escape(p.ref) << ", \"kind\": " << json_escape(p.kind) << ", \"pairs\": ";
                list(p.pairs, pair);
                os << ", \"source\": " << json_escape(p.source) << "}";
            });
            os << ", \"states\": ";
            list(check.states, [&](const ProtectionStateSpec& s) {
                os << "\n      {\"state\": " << json_escape(s.state) << ", \"exposed\": ";
                list(s.exposed, text);
                os << ", \"protected\": ";
                list(s.protected_pins, text);
                os << ", \"switches\": ";
                list(s.switches, [&](const ProtectionSwitchSpec& sw) {
                    os << "{\"ref\": " << json_escape(sw.ref) << ", \"pairs\": ";
                    list(sw.pairs, pair);
                    os << ", \"source\": " << json_escape(sw.source) << "}";
                });
                os << ", \"required\": ";
                list(s.required, pair);
                os << "}";
            });
            os << "}";
        });
        os << ",\n";
    }
    if (plan.pad_vias) {
        const PadViaArrayConfig& pv = *plan.pad_vias;
        os << "  \"pad_vias\": {"
           << "\"enabled\": " << (pv.enabled ? "true" : "false")
           << ", \"min_short_side_mm\": " << json_double(pv.min_short_side_mm)
           << ", \"pitch_mm\": " << json_double(pv.pitch_mm);
        if (pv.via_diameter_mm > 0.0) os << ", \"via_diameter_mm\": " << json_double(pv.via_diameter_mm);
        if (pv.drill_mm > 0.0) os << ", \"drill_mm\": " << json_double(pv.drill_mm);
        if (std::abs(pv.plating_um - kDefaultViaPlatingUm) > 1e-9)
            os << ", \"plating_um\": " << json_double(pv.plating_um);
        if (pv.edge_inset_mm > 0.0) os << ", \"edge_inset_mm\": " << json_double(pv.edge_inset_mm);
        if (!pv.span.empty() && pv.span != "through") os << ", \"span\": " << json_escape(pv.span);
        os << ", \"vippo_mode\": " << json_escape(vippo_mode_name(pv.vippo_mode));
        if (pv.copper_filled_vippo) os << ", \"copper_filled_vippo\": true";
        if (std::abs(pv.delta_t_c - kDefaultDeltaTC) > 1e-9) os << ", \"delta_t_c\": " << json_double(pv.delta_t_c);
        if (std::abs(pv.ambient_c - kDefaultAmbientTC) > 1e-9) os << ", \"ambient_c\": " << json_double(pv.ambient_c);
        if (std::abs(pv.parallel_sharing_factor - 0.75) > 1e-9)
            os << ", \"parallel_sharing_factor\": " << json_double(pv.parallel_sharing_factor);
        if (!pv.require_target_plane) os << ", \"require_target_plane\": false";
        if (!pv.include_plane_nets) os << ", \"include_plane_nets\": false";
        if (!pv.nets.empty()) {
            os << ", \"nets\": [";
            for (std::size_t i = 0; i < pv.nets.size(); ++i) os << (i ? ", " : "") << json_escape(pv.nets[i]);
            os << "]";
        }
        if (!pv.rules.empty()) {
            os << ", \"rules\": [";
            for (std::size_t i = 0; i < pv.rules.size(); ++i) {
                const PadViaRule& r = pv.rules[i];
                os << (i ? ", {" : "{");
                bool first = true;
                auto sep = [&]() {
                    if (!first) os << ", ";
                    first = false;
                };
                if (!r.net.empty()) { sep(); os << "\"net\": " << json_escape(r.net); }
                if (!r.ref.empty()) { sep(); os << "\"ref\": " << json_escape(r.ref); }
                if (!r.pin.empty()) { sep(); os << "\"pin\": " << json_escape(r.pin); }
                if (!r.enabled) { sep(); os << "\"enabled\": false"; }
                if (r.min_short_side_mm) { sep(); os << "\"min_short_side_mm\": " << json_double(*r.min_short_side_mm); }
                if (r.pitch_mm) { sep(); os << "\"pitch_mm\": " << json_double(*r.pitch_mm); }
                if (r.via_diameter_mm) { sep(); os << "\"via_diameter_mm\": " << json_double(*r.via_diameter_mm); }
                if (r.drill_mm) { sep(); os << "\"drill_mm\": " << json_double(*r.drill_mm); }
                if (r.plating_um) { sep(); os << "\"plating_um\": " << json_double(*r.plating_um); }
                if (r.edge_inset_mm) { sep(); os << "\"edge_inset_mm\": " << json_double(*r.edge_inset_mm); }
                if (r.span) { sep(); os << "\"span\": " << json_escape(*r.span); }
                if (r.vippo_mode) { sep(); os << "\"vippo_mode\": " << json_escape(vippo_mode_name(*r.vippo_mode)); }
                if (r.copper_filled_vippo) {
                    sep();
                    os << "\"copper_filled_vippo\": " << (*r.copper_filled_vippo ? "true" : "false");
                }
                if (r.target_current_a) { sep(); os << "\"target_current_a\": " << json_double(*r.target_current_a); }
                if (r.delta_t_c) { sep(); os << "\"delta_t_c\": " << json_double(*r.delta_t_c); }
                if (r.ambient_c) { sep(); os << "\"ambient_c\": " << json_double(*r.ambient_c); }
                if (!r.target_layers.empty()) {
                    sep();
                    os << "\"target_layers\": [";
                    for (std::size_t li = 0; li < r.target_layers.size(); ++li)
                        os << (li ? ", " : "") << json_escape(r.target_layers[li]);
                    os << "]";
                }
                os << "}";
            }
            os << "]";
        }
        os << "},\n";
    }
    if (plan.ground_joins) {
        const auto& gj = *plan.ground_joins;
        const auto list = [&](const auto& items, const auto& write) {
            os << "[";
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (i) os << ", ";
                write(items[i]);
            }
            os << "]";
        };
        const auto text = [&](const std::string& s) { os << json_escape(s); };
        const auto pair = [&](const std::pair<std::string, std::string>& p) {
            os << "[" << json_escape(p.first) << ", " << json_escape(p.second) << "]";
        };
        os << "  \"ground_joins\": {\"ground_nets\": ";
        list(gj.ground_nets, text);
        os << ", \"max_join_impedance_ohm\": " << json_double(gj.max_join_impedance_ohm);
        if (!gj.permitted_joins.empty()) {
            os << ", \"permitted_joins\": ";
            list(gj.permitted_joins, [&](const GroundJoinPermittedSpec& pj) {
                os << "{\"net_a\": " << json_escape(pj.net_a)
                   << ", \"net_b\": " << json_escape(pj.net_b)
                   << ", \"expected_count\": " << pj.expected_count;
                if (!pj.allowed_parts.empty()) {
                    os << ", \"allowed_parts\": ";
                    list(pj.allowed_parts, text);
                }
                if (!pj.allowed_kinds.empty()) {
                    os << ", \"allowed_kinds\": ";
                    list(pj.allowed_kinds, text);
                }
                os << "}";
            });
        }
        if (!gj.parts.empty()) {
            os << ", \"parts\": ";
            list(gj.parts, [&](const GroundJoinPartSpec& p) {
                os << "{\"ref\": " << json_escape(p.ref) << ", \"kind\": " << json_escape(p.kind);
                if (p.impedance_ohm) os << ", \"impedance_ohm\": " << json_double(*p.impedance_ohm);
                if (!p.pairs.empty()) {
                    os << ", \"pairs\": ";
                    list(p.pairs, pair);
                }
                if (!p.shield.empty()) os << ", \"shield\": " << json_escape(p.shield);
                if (!p.source.empty()) os << ", \"source\": " << json_escape(p.source);
                os << "}";
            });
        }
        os << "},\n";
    }
    if (!plan.copper_overlap.empty()) {
        os << "  \"copper_overlap\": {\n";
        os << "    \"nets\": {";
        bool first_net = true;
        for (const auto& [net, role] : plan.copper_overlap.nets) {
            if (!first_net) os << ", ";
            first_net = false;
            os << json_escape(net) << ": " << json_escape(copper_overlap_role_name(role));
        }
        os << "},\n";
        os << "    \"pairs\": [";
        for (std::size_t pi = 0; pi < plan.copper_overlap.pairs.size(); ++pi) {
            const auto& p = plan.copper_overlap.pairs[pi];
            if (pi > 0) os << ",";
            os << "\n      {\"between\": [" << json_escape(p.net_a) << ", " << json_escape(p.net_b)
               << "], \"max_capacitance_pf\": " << json_double(p.max_capacitance_pf) << "}";
        }
        os << (plan.copper_overlap.pairs.empty() ? "]" : "\n    ]") << "\n  },\n";
    }
    if (!plan.parallel_runs.empty()) {
        const auto& pr = plan.parallel_runs;
        os << "  \"parallel_runs\": {\n";
        bool need_comma = false;
        auto sep = [&]() {
            if (need_comma) os << ",\n";
            need_comma = true;
        };
        if (!pr.aggressors.empty()) {
            sep();
            os << "    \"aggressors\": ";
            write_string_array(os, pr.aggressors);
        }
        if (!pr.victims.empty()) {
            sep();
            os << "    \"victims\": ";
            write_string_array(os, pr.victims);
        }
        if (!pr.permitted_groups.empty()) {
            sep();
            os << "    \"permitted_groups\": [\n";
            for (std::size_t i = 0; i < pr.permitted_groups.size(); ++i) {
                os << "      {\"name\": " << json_escape(pr.permitted_groups[i].name) << ", \"net_patterns\": ";
                write_string_array(os, pr.permitted_groups[i].net_patterns);
                os << "}" << (i + 1 < pr.permitted_groups.size() ? "," : "") << "\n";
            }
            os << "    ]";
        }
        if (!pr.class_rules.empty()) {
            sep();
            os << "    \"class_rules\": [\n";
            for (std::size_t i = 0; i < pr.class_rules.size(); ++i) {
                const auto& cr = pr.class_rules[i];
                os << "      {\"net_class\": " << json_escape(cr.net_class) << ", \"limits\": [";
                for (std::size_t j = 0; j < cr.limits.size(); ++j) {
                    if (j) os << ", ";
                    os << "{\"max_gap_mm\": " << json_double(cr.limits[j].max_gap_um / 1000.0)
                       << ", \"max_length_mm\": " << json_double(cr.limits[j].max_length_um / 1000.0) << "}";
                }
                os << "]}" << (i + 1 < pr.class_rules.size() ? "," : "") << "\n";
            }
            os << "    ]";
        }
        if (pr.max_length_mm) {
            sep();
            os << "    \"max_length_mm\": " << json_double(*pr.max_length_mm);
        }
        if (pr.max_gap_mm) {
            sep();
            os << "    \"max_gap_mm\": " << json_double(*pr.max_gap_mm);
        }
        if (pr.max_backward_coupling) {
            sep();
            os << "    \"max_backward_coupling\": " << json_double(*pr.max_backward_coupling);
        }
        sep();
        os << "    \"exempt_diff_pairs\": " << (pr.exempt_diff_pairs ? "true" : "false");
        sep();
        os << "    \"exempt_length_groups\": " << (pr.exempt_length_groups ? "true" : "false") << "\n";
        os << "  },\n";
    }
    auto write_xbudget = [&](const XSignalBudget& b) {
        os << "{";
        bool first = true;
        auto put = [&](const char* key, const std::optional<double>& val) {
            if (!val) return;
            if (!first) os << ", ";
            first = false;
            os << "\"" << key << "\": " << json_double(*val);
        };
        put("min_length_mm", b.min_length_mm);
        put("max_length_mm", b.max_length_mm);
        put("min_delay_ps", b.min_delay_ps);
        put("max_delay_ps", b.max_delay_ps);
        put("group_tolerance_mm", b.group_tolerance_mm);
        put("group_tolerance_ps", b.group_tolerance_ps);
        put("intra_pair_skew_mm", b.intra_pair_skew_mm);
        put("intra_pair_skew_ps", b.intra_pair_skew_ps);
        os << "}";
    };
    if (!plan.xsignals.empty()) {
        os << "  \"xsignals\": [\n";
        for (std::size_t xi = 0; xi < plan.xsignals.size(); ++xi) {
            const auto& xs = plan.xsignals[xi];
            os << "    {\"name\": " << json_escape(xs.name);
            if (!xs.class_name.empty()) os << ", \"class_name\": " << json_escape(xs.class_name);
            if (!xs.group_name.empty()) os << ", \"group_name\": " << json_escape(xs.group_name);
            os << ", \"start_pin\": " << json_escape(xs.start_pin)
               << ", \"end_pin\": " << json_escape(xs.end_pin);
            if (!xs.diff_pair_name.empty()) os << ", \"diff_pair_name\": " << json_escape(xs.diff_pair_name);
            if (xs.polarity != XSignalPolarity::SingleEnded) {
                os << ", \"polarity\": " << json_escape(xsignal_polarity_name(xs.polarity));
            }
            if (!xs.mate_xsignal.empty()) os << ", \"mate_xsignal\": " << json_escape(xs.mate_xsignal);
            if (xs.start_package_delay_ps) os << ", \"start_package_delay_ps\": " << json_double(*xs.start_package_delay_ps);
            if (xs.end_package_delay_ps) os << ", \"end_package_delay_ps\": " << json_double(*xs.end_package_delay_ps);
            if (!xs.series_components.empty()) {
                os << ", \"series_components\": [";
                for (std::size_t si = 0; si < xs.series_components.size(); ++si) {
                    if (si) os << ", ";
                    const auto& sc = xs.series_components[si];
                    os << "{\"ref\": " << json_escape(sc.ref) << ", \"kind\": " << json_escape(sc.kind);
                    if (!sc.in_pin.empty()) os << ", \"in_pin\": " << json_escape(sc.in_pin);
                    if (!sc.out_pin.empty()) os << ", \"out_pin\": " << json_escape(sc.out_pin);
                    if (sc.propagation_delay_ps) {
                        os << ", \"propagation_delay_ps\": " << json_double(*sc.propagation_delay_ps);
                    }
                    os << "}";
                }
                os << "]";
            }
            if (!xs.budget.empty()) {
                os << ", \"budget\": ";
                write_xbudget(xs.budget);
            }
            os << "}" << (xi + 1 < plan.xsignals.size() ? "," : "") << "\n";
        }
        os << "  ],\n";
    }
    if (!plan.xsignal_groups.empty()) {
        os << "  \"xsignal_groups\": [\n";
        for (std::size_t gi = 0; gi < plan.xsignal_groups.size(); ++gi) {
            const auto& g = plan.xsignal_groups[gi];
            os << "    {\"name\": " << json_escape(g.name);
            if (!g.class_name.empty()) os << ", \"class_name\": " << json_escape(g.class_name);
            os << ", \"xsignal_names\": ";
            write_string_array(os, g.xsignal_names);
            if (g.target_length_mm) os << ", \"target_length_mm\": " << json_double(*g.target_length_mm);
            if (g.target_delay_ps) os << ", \"target_delay_ps\": " << json_double(*g.target_delay_ps);
            if (g.tolerance_mm) os << ", \"tolerance_mm\": " << json_double(*g.tolerance_mm);
            if (g.tolerance_ps) os << ", \"tolerance_ps\": " << json_double(*g.tolerance_ps);
            if (g.intra_pair_skew_mm) os << ", \"intra_pair_skew_mm\": " << json_double(*g.intra_pair_skew_mm);
            if (g.intra_pair_skew_ps) os << ", \"intra_pair_skew_ps\": " << json_double(*g.intra_pair_skew_ps);
            if (g.time_matching) os << ", \"time_matching\": true";
            os << "}" << (gi + 1 < plan.xsignal_groups.size() ? "," : "") << "\n";
        }
        os << "  ],\n";
    }
    if (!plan.xsignal_discoveries.empty()) {
        os << "  \"xsignal_discoveries\": [\n";
        for (std::size_t di = 0; di < plan.xsignal_discoveries.size(); ++di) {
            const auto& d = plan.xsignal_discoveries[di];
            os << "    {";
            bool df = true;
            auto dsep = [&]() {
                if (!df) os << ", ";
                df = false;
            };
            if (!d.name_prefix.empty()) { dsep(); os << "\"name_prefix\": " << json_escape(d.name_prefix); }
            if (!d.class_name.empty()) { dsep(); os << "\"class_name\": " << json_escape(d.class_name); }
            if (!d.group_name.empty()) { dsep(); os << "\"group_name\": " << json_escape(d.group_name); }
            if (!d.source_component.empty()) { dsep(); os << "\"source_component\": " << json_escape(d.source_component); }
            if (!d.destination_component.empty()) { dsep(); os << "\"destination_component\": " << json_escape(d.destination_component); }
            if (!d.source_pins.empty()) { dsep(); os << "\"source_pins\": "; write_string_array(os, d.source_pins); }
            if (!d.destination_pins.empty()) { dsep(); os << "\"destination_pins\": "; write_string_array(os, d.destination_pins); }
            if (!d.component_delays_ps.empty()) {
                dsep();
                os << "\"component_delays_ps\": {";
                bool cf = true;
                for (const auto& [ck, cv] : d.component_delays_ps) {
                    if (!cf) os << ", ";
                    cf = false;
                    os << json_escape(ck) << ": " << json_double(cv);
                }
                os << "}";
            }
            if (!d.package_delays_ps.empty()) {
                dsep();
                os << "\"package_delays_ps\": {";
                bool pf = true;
                for (const auto& [pk, pv] : d.package_delays_ps) {
                    if (!pf) os << ", ";
                    pf = false;
                    os << json_escape(pk) << ": " << json_double(pv);
                }
                os << "}";
            }
            if (!d.budget.empty()) { dsep(); os << "\"budget\": "; write_xbudget(d.budget); }
            if (!d.discover_diff_pairs) { dsep(); os << "\"discover_diff_pairs\": false"; }
            if (d.max_series_hops != 6) { dsep(); os << "\"max_series_hops\": " << d.max_series_hops; }
            os << "}" << (di + 1 < plan.xsignal_discoveries.size() ? "," : "") << "\n";
        }
        os << "  ],\n";
    }
    if (!plan.gate_loops.empty()) {
        os << "  \"gate_loops\": [\n";
        for (std::size_t gi = 0; gi < plan.gate_loops.size(); ++gi) {
            const GateLoopSpec& gl = plan.gate_loops[gi];
            os << "    {\n";
            if (!gl.name.empty()) os << "      \"name\": " << json_escape(gl.name) << ",\n";
            os << "      \"drive_net\": " << json_escape(gl.drive_net) << ",\n";
            if (!gl.gate_net.empty()) os << "      \"gate_net\": " << json_escape(gl.gate_net) << ",\n";
            if (!gl.series_resistor_ref.empty())
                os << "      \"series_resistor_ref\": " << json_escape(gl.series_resistor_ref) << ",\n";
            os << "      \"return_net\": " << json_escape(gl.return_net) << ",\n";
            if (!gl.driver_pad.empty()) {
                os << "      \"driver_pad\": "; write_gate_loop_pin_json(os, gl.driver_pad); os << ",\n";
            }
            if (!gl.gate_pad.empty()) {
                os << "      \"gate_pad\": "; write_gate_loop_pin_json(os, gl.gate_pad); os << ",\n";
            }
            if (!gl.source_pad.empty()) {
                os << "      \"source_pad\": "; write_gate_loop_pin_json(os, gl.source_pad); os << ",\n";
            }
            if (!gl.driver_return_pad.empty()) {
                os << "      \"driver_return_pad\": "; write_gate_loop_pin_json(os, gl.driver_return_pad); os << ",\n";
            }
            os << "      \"max_separation_um\": " << json_double(gl.max_separation_um) << ",\n";
            os << "      \"same_layer_only\": " << (gl.same_layer_only ? "true" : "false") << ",\n";
            os << "      \"endpoint_return_via_radius_um\": " << json_double(gl.endpoint_return_via_radius_um);
            if (gl.max_loop_area_mm2 > 0.0) {
                os << ",\n      \"max_loop_area_mm2\": " << json_double(gl.max_loop_area_mm2);
            }
            os << "\n    }" << (gi + 1 < plan.gate_loops.size() ? "," : "") << "\n";
        }
        os << "  ],\n";
    }
    if (!plan.zone_families.empty()) {
        os << "  \"zone_families\": [\n";
        for (std::size_t fi = 0; fi < plan.zone_families.size(); ++fi) {
            const auto& fam = plan.zone_families[fi];
            os << "    {\n";
            os << "      \"id\": " << json_escape(fam.id) << ",\n";
            os << "      \"emit_multilayer\": " << (fam.emit_multilayer ? "true" : "false") << ",\n";
            os << "      \"default_min_neck_um\": " << json_double(fam.default_min_neck_um) << ",\n";
            os << "      \"members\": [\n";
            for (std::size_t mi = 0; mi < fam.members.size(); ++mi) {
                const auto& m = fam.members[mi];
                os << "        {\n";
                os << "          \"name\": " << json_escape(m.name) << ",\n";
                os << "          \"net\": " << json_escape(m.net) << ",\n";
                os << "          \"role\": " << json_escape(power_stage_role_name(m.role)) << ",\n";
                os << "          \"layers\": ";
                write_string_array(os, m.layers);
                os << ",\n";
                if (!m.required_pads.empty()) {
                    os << "          \"required_pads\": ";
                    write_string_array(os, m.required_pads);
                    os << ",\n";
                }
                os << "          \"connect_pads\": " << json_escape(m.connect_pads_mode) << ",\n";
                os << "          \"priority\": " << m.priority << ",\n";
                os << "          \"clearance_um\": " << json_double(m.clearance_um) << ",\n";
                os << "          \"min_thickness_um\": " << json_double(m.min_thickness_um) << ",\n";
                os << "          \"min_neck_um\": " << json_double(m.min_neck_um) << ",\n";
                os << "          \"pad_margin_um\": " << json_double(m.pad_margin_um) << ",\n";
                if (m.max_load_vias) {
                    os << "          \"max_load_vias\": " << *m.max_load_vias << ",\n";
                }
                if (m.parallel_transfer) {
                    const auto& pt = *m.parallel_transfer;
                    os << "          \"parallel_transfer\": {\n";
                    os << "            \"target_zone_name\": " << json_escape(pt.target_zone_name) << ",\n";
                    os << "            \"target_layers\": ";
                    write_string_array(os, pt.target_layers);
                    os << ",\n";
                    os << "            \"anchor_pad\": " << json_escape(pt.anchor_pad) << ",\n";
                    os << "            \"declared_current_a\": " << json_double(pt.declared_current_a) << ",\n";
                    os << "            \"temp_rise_c\": " << json_double(pt.temp_rise_c) << ",\n";
                    os << "            \"via_diameter_um\": " << json_double(pt.via_diameter_um) << ",\n";
                    os << "            \"via_drill_um\": " << json_double(pt.via_drill_um) << ",\n";
                    os << "            \"via_plating_um\": " << json_double(pt.via_plating_um) << ",\n";
                    os << "            \"via_pitch_um\": " << json_double(pt.via_pitch_um) << ",\n";
                    os << "            \"min_vias\": " << pt.min_vias << ",\n";
                    os << "            \"parallel_sharing_factor\": " << json_double(pt.parallel_sharing_factor) << "\n";
                    os << "          },\n";
                }
                os << "          \"whole_board\": " << (m.whole_board ? "true" : "false") << "\n";
                os << "        }" << (mi + 1 < fam.members.size() ? ",\n" : "\n");
            }
            os << "      ]\n";
            os << "    }" << (fi + 1 < plan.zone_families.size() ? ",\n" : "\n");
        }
        os << "  ],\n";
    }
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
                if (p.power_stage_pours) {
                    os << "        \"auto_detect\": " << (p.auto_detect ? "true" : "false") << ",\n";
                    os << "        \"power_stage_pours\": true\n";
                } else {
                    os << "        \"auto_detect\": " << (p.auto_detect ? "true" : "false") << "\n";
                }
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
                    if (r.trunk_width_um) os << ",\n            \"trunk_width_um\": " << json_double(*r.trunk_width_um);
                    if (r.trunk_gap_um) os << ",\n            \"trunk_gap_um\": " << json_double(*r.trunk_gap_um);
                    if (r.breakout_width_um) os << ",\n            \"breakout_width_um\": " << json_double(*r.breakout_width_um);
                    if (r.max_breakout_mm) os << ",\n            \"max_breakout_mm\": " << json_double(*r.max_breakout_mm);
                    if (r.max_leg_length_mm) os << ",\n            \"max_leg_length_mm\": " << json_double(*r.max_leg_length_mm);
                    if (r.narrow_leg_layers) {
                        os << ",\n            \"narrow_leg_layers\": ";
                        write_string_array(os, *r.narrow_leg_layers);
                    }
                    if (r.max_narrow_share) os << ",\n            \"max_narrow_share\": " << json_double(*r.max_narrow_share);
                    if (r.uncoupled_length_limit_mm) {
                        os << ",\n            \"uncoupled_length_limit_mm\": " << json_double(*r.uncoupled_length_limit_mm);
                    }
                    for (std::size_t j = 0; j < r.path.size(); ++j)
                        os << (j ? ", [" : ",\n            \"path\": [[") << json_escape(r.path[j][0]) << ", "
                           << json_escape(r.path[j][1]) << (j + 1 < r.path.size() ? "]" : "]]");
                    os << "\n          }" << (k + 1 < p.pair_rules.size() ? ",\n" : "\n");
                }
                os << (p.pair_rules.empty() ? "]" : "        ]");
                if (p.skew_budget_mm) os << ",\n        \"skew_budget_mm\": " << json_double(*p.skew_budget_mm);
                if (p.skew_budget_ps) os << ",\n        \"skew_budget_ps\": " << json_double(*p.skew_budget_ps);
                if (p.max_breakout_mm) os << ",\n        \"max_breakout_mm\": " << json_double(*p.max_breakout_mm);
                if (p.max_leg_length_mm) os << ",\n        \"max_leg_length_mm\": " << json_double(*p.max_leg_length_mm);
                if (p.narrow_leg_layers) {
                    os << ",\n        \"narrow_leg_layers\": ";
                    write_string_array(os, *p.narrow_leg_layers);
                }
                if (p.max_narrow_share) os << ",\n        \"max_narrow_share\": " << json_double(*p.max_narrow_share);
                if (p.uncoupled_length_limit_mm) {
                    os << ",\n        \"uncoupled_length_limit_mm\": " << json_double(*p.uncoupled_length_limit_mm);
                }
                os << "\n";
                break;
            }
            case PlanStageKind::Route: {
                const auto& p = std::get<RouteStageParams>(st.params);
                os << "        \"wide_batch\": " << (p.wide_batch ? "true" : "false") << ",\n";
                os << "        \"parallel_astar\": " << (p.parallel_astar ? "true" : "false") << ",\n";
                os << "        \"global_route\": " << (p.global_route ? "true" : "false") << ",\n";
                if (p.bus_corridors) os << "        \"bus_corridors\": true,\n";
                if (!p.guide_layers.empty()) {
                    os << "        \"guide_layers\": ";
                    write_string_array(os, p.guide_layers);
                    os << ",\n";
                }
                if (p.guide_mode != "soft") os << "        \"guide_mode\": " << json_escape(p.guide_mode) << ",\n";
                if (p.place_mode != "off") os << "        \"place_mode\": " << json_escape(p.place_mode) << ",\n";
                if (p.place_rounds != 4) os << "        \"place_rounds\": " << p.place_rounds << ",\n";
                if (!p.floorplan.empty()) os << "        \"floorplan\": " << json_escape(p.floorplan) << ",\n";
                os << "        \"portfolio\": " << p.portfolio << ",\n";
                os << "        \"threads\": " << p.threads << ",\n";
                os << "        \"max_iterations\": " << p.max_iterations << ",\n";
                write_track_targets(os, p);
                if (p.clearance_scale)
                    os << "        \"clearance_scale\": " << json_double(*p.clearance_scale) << ",\n";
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
                    if (!g.driver.empty()) os << ",\n            \"driver\": " << json_escape(g.driver);
                    if (!g.receivers.empty()) {
                        os << ",\n            \"receivers\": ";
                        write_string_array(os, g.receivers);
                    }
                    if (g.max_diff_mm) os << ",\n            \"max_diff_mm\": " << json_double(*g.max_diff_mm);
                    if (g.max_diff_ps) os << ",\n            \"max_diff_ps\": " << json_double(*g.max_diff_ps);
                    os << "\n          }" << (k + 1 < p.groups.size() ? ",\n" : "\n");
                }
                os << (p.groups.empty() ? "]\n" : "        ]\n");
                break;
            }
            case PlanStageKind::CleanupHygiene: {
                const auto& p = std::get<CleanupHygieneStageParams>(st.params);
                os << "        \"cleanup\": " << (p.cleanup ? "true" : "false") << ",\n";
                os << "        \"via_reduce\": " << (p.via_reduce ? "true" : "false") << ",\n";
                if (!p.teardrop_options.empty())
                    os << "        \"teardrop_options\": " << json_escape(p.teardrop_options) << ",\n";
                os << "        \"teardrops\": " << (p.teardrops ? "true" : "false") << ",\n";
                os << "        \"drop_dangling\": " << (p.drop_dangling ? "true" : "false") << "\n";
                break;
            }
            case PlanStageKind::Verify: {
                const auto& p = std::get<VerifyStageParams>(st.params);
                os << "        \"require_zero_drc\": " << (p.require_zero_drc ? "true" : "false") << ",\n";
                os << "        \"min_routed_ratio\": " << json_double(p.min_routed_ratio) << ",\n";
                if (!p.decoupling_mm_by_class.empty()) {
                    os << "        \"decoupling_mm_by_class\": {";
                    const char* sep = "";
                    for (const auto& [cls, mm] : p.decoupling_mm_by_class) {
                        os << sep << json_escape(cls) << ": " << json_double(mm);
                        sep = ", ";
                    }
                    os << "},\n";
                }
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

std::string serialize_plugin_routing_plan_json(const RoutingPlan& plan, const RouterOptions& options) {
    if (options.router_profile)
        throw std::invalid_argument("the plugin plan cannot represent router_profile");
    if (options.protect_outer_power_layers)
        throw std::invalid_argument("the plugin plan cannot represent protect_outer_power_layers");
    if (options.reroute_box)
        throw std::invalid_argument("the plugin plan cannot represent reroute_box");
    return serialize_plugin_routing_plan_json(plan);
}

std::string serialize_plugin_routing_plan_json(const RoutingPlan& plan) {
    if (plan.router_profile)
        throw std::invalid_argument("the plugin plan cannot represent router_profile");
    if (plan.protect_outer_power_layers)
        throw std::invalid_argument("the plugin plan cannot represent protect_outer_power_layers");
    if (!plan.power_layer_allowlist.empty())
        throw std::invalid_argument("the plugin plan cannot represent power_layer_allowlist");
    if (!plan.gate_loops.empty())
        throw std::invalid_argument("the plugin plan cannot represent gate_loops");
    if (!plan.sense_taps.empty() || !plan.decoupling_loops.empty())
        throw std::invalid_argument("the plugin plan cannot represent sense_taps or decoupling_loops");
    if (!plan.channels.empty())
        throw std::invalid_argument("the plugin plan cannot represent channels");
    if (!plan.protection_checks.empty())
        throw std::invalid_argument("the plugin plan cannot represent protection_checks");
    if (plan.ground_joins)
        throw std::invalid_argument("the plugin plan cannot represent ground_joins");
    if (!plan.pdn_rails.empty())
        throw std::invalid_argument("the plugin plan cannot represent pdn_rails");
    if (!plan.xsignals.empty() || !plan.xsignal_groups.empty() || !plan.xsignal_discoveries.empty())
        throw std::invalid_argument("the plugin plan cannot represent xsignals, xsignal_groups or xsignal_discoveries");
    if (!plan.copper_overlap.empty())
        throw std::invalid_argument("the plugin plan cannot represent copper_overlap");
    if (!plan.parallel_runs.empty())
        throw std::invalid_argument("the plugin plan cannot represent parallel_runs");
    if (!plan.zone_families.empty())
        throw std::invalid_argument("the plugin plan cannot represent zone_families");
    if (plan.pad_vias)
        throw std::invalid_argument("the plugin plan cannot represent pad_vias");
    if (!plan.protected_areas.empty())
        throw std::invalid_argument("the plugin plan cannot represent protected_areas");
    AutoPlanesStageParams ap;
    ap.auto_detect = false;
    bool planes_enabled = false;
    EscapeStageParams ep;
    ep.escape_planner = false;
    bool fanout_enabled = false;
    DiffPairsStageParams dp;
    bool diff_enabled = false;
    RouteStageParams rp;
    bool route_enabled = false;
    LengthMatchStageParams lp;
    bool lm_enabled = false;
    CleanupHygieneStageParams cp;
    cp.cleanup = false;
    bool cleanup_enabled = false;
    bool single_verdict = false;
    bool verify_refill = false;
    bool improvement_gate = false;
    bool rollback_gate = false;

    // The plugin accepts native plan files, but its settings reject duplicate tab IDs.
    std::set<PlanStageKind> seen;
    for (const PlanStage& st : plan.stages) {
        if (!seen.insert(st.kind).second) return serialize_routing_plan_json(plan);
        if (st.kind != PlanStageKind::Verify && st.enabled) {
            if (st.rollback_on_regression) rollback_gate = true;
            if (st.strict_objective) improvement_gate = true;
        }
        switch (st.kind) {
            case PlanStageKind::AutoPlanes:
                if (!planes_enabled || st.enabled) {
                    ap = std::get<AutoPlanesStageParams>(st.params);
                    planes_enabled = planes_enabled || st.enabled;
                }
                break;
            case PlanStageKind::Escape:
                if (!fanout_enabled || st.enabled) {
                    ep = std::get<EscapeStageParams>(st.params);
                    fanout_enabled = fanout_enabled || st.enabled;
                }
                break;
            case PlanStageKind::DiffPairs:
                if (!diff_enabled || st.enabled) {
                    dp = std::get<DiffPairsStageParams>(st.params);
                    diff_enabled = diff_enabled || st.enabled;
                }
                break;
            case PlanStageKind::Route:
                if (!route_enabled || st.enabled) {
                    rp = std::get<RouteStageParams>(st.params);
                    route_enabled = route_enabled || st.enabled;
                }
                break;
            case PlanStageKind::LengthMatch:
                if (!lm_enabled || st.enabled) {
                    lp = std::get<LengthMatchStageParams>(st.params);
                    lm_enabled = lm_enabled || st.enabled;
                }
                break;
            case PlanStageKind::CleanupHygiene:
                if (!cleanup_enabled || st.enabled) {
                    cp = std::get<CleanupHygieneStageParams>(st.params);
                    cleanup_enabled = cleanup_enabled || st.enabled;
                }
                break;
            case PlanStageKind::Verify:
                if (st.enabled) {
                    single_verdict = true;
                    verify_refill = std::get<VerifyStageParams>(st.params).refill_zones;
                }
                break;
        }
    }

    std::string preset = "standard";
    if (planes_enabled) {
        preset = "power_plane";
    } else if (route_enabled && rp.portfolio > 1) {
        preset = "high_completeness_portfolio";
    } else if (route_enabled && rp.wide_batch) {
        preset = "fast_wide_batch";
    }

    std::vector<std::string> diff_pair_names;
    for (const DiffPairRuleSpec& r : dp.pair_rules) diff_pair_names.push_back(r.name);
    std::vector<std::string> length_group_strs;
    for (const PlanLengthMatchGroupSpec& g : lp.groups) {
        if (!g.driver.empty() || !g.receivers.empty() || g.max_diff_mm || g.max_diff_ps)
            throw std::invalid_argument("the plugin plan cannot represent driver-to-receiver length groups");
        if (!g.net_patterns.empty()) length_group_strs.push_back(g.net_patterns.front());
    }
    const FabTier tier = plan.fab_tier.value_or(FabTier::None);
    const bool rules_enabled = !rp.protect_nets.empty() || plan.fab_tier || !plan.no_neckdown_classes.empty();
    const bool match_audit_enabled = lm_enabled || (cleanup_enabled && cp.teardrops);

    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << plan.schema_version << ",\n";
    os << "  \"kind\": " << json_escape(kPluginPlanKind) << ",\n";
    write_pin_constraints(os, plan);
    os << "  \"preset\": " << json_escape(preset) << ",\n";
    os << "  \"gates\": {\n";
    os << "    \"single_verdict\": " << (single_verdict ? "true" : "false") << ",\n";
    os << "    \"improvement_gate\": " << (improvement_gate ? "true" : "false") << ",\n";
    os << "    \"rollback_on_regression\": " << (rollback_gate ? "true" : "false") << ",\n";
    os << "    \"zero_new_drc\": true\n";
    os << "  },\n";
    os << "  \"stages\": [\n";

    os << "    {\n";
    os << "      \"id\": \"rules\",\n";
    os << "      \"enabled\": " << (rules_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"strict_sizes\": " << (tier == FabTier::None ? "true" : "false") << ",\n";
    os << "        \"no_neckdown_classes\": ";
    write_string_array(os, plan.no_neckdown_classes);
    os << ",\n";
    os << "        \"keep_away\": [],\n";
    os << "        \"layer_cost_multipliers\": {},\n";
    os << "        \"protect_nets\": ";
    write_string_array(os, rp.protect_nets);
    os << ",\n";
    os << "        \"obstacle_zones\": [],\n";
    os << "        \"fab_tier\": " << json_escape(fab_tier_name(tier)) << ",\n";
    os << "        \"fab_escalation\": " << json_escape(tier == FabTier::None ? "none" : "disclosed_stepdown") << ",\n";
    os << "        \"neckdown_um\": 1000,\n";
    os << "        \"clearance_margin_um\": 10\n";
    os << "      }\n";
    os << "    },\n";

    os << "    {\n";
    os << "      \"id\": \"planes\",\n";
    os << "      \"enabled\": " << (planes_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"auto_planes\": " << ((planes_enabled && ap.auto_detect) ? "true" : "false") << ",\n";
    os << "        \"planes\": ";
    write_string_array(os, ap.plane_specs);
    os << ",\n";
    os << "        \"plane_share_um\": " << json_double(ap.plane_share_um) << ",\n";
    os << "        \"plane_solid_nets\": ";
    write_string_array(os, ap.solid_nets);
    os << ",\n";
    os << "        \"net_currents\": [],\n";
    os << "        \"temp_rise_c\": 10,\n";
    os << "        \"stitch_spacing_mm\": 0,\n";
    os << "        \"verify_refill\": " << (verify_refill ? "true" : "false") << ",\n";
    os << "        \"starved_thermal_recovery\": false\n";
    os << "      }\n";
    os << "    },\n";

    os << "    {\n";
    os << "      \"id\": \"fanout\",\n";
    os << "      \"enabled\": " << (fanout_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"escape_planner\": " << ((fanout_enabled && ep.escape_planner) ? "true" : "false") << ",\n";
    os << "        \"escape_lanes\": " << ((fanout_enabled && ep.escape_lanes) ? "true" : "false") << ",\n";
    os << "        \"bga_escape_mode\": \"auto\",\n";
    os << "        \"qfn_escape_mode\": \"auto\",\n";
    os << "        \"bga_refs\": ";
    write_string_array(os, ep.target_refs);
    os << ",\n";
    os << "        \"qfn_refs\": [],\n";
    os << "        \"via_span\": \"through\",\n";
    os << "        \"via_span_layers\": \"\"\n";
    os << "      }\n";
    os << "    },\n";

    os << "    {\n";
    os << "      \"id\": \"differential\",\n";
    os << "      \"enabled\": " << (diff_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"enabled\": " << (diff_enabled ? "true" : "false") << ",\n";
    os << "        \"routing_mode\": " << json_escape(diff_pair_stage_mode_name(dp.mode)) << ",\n";
    if (!diff_enabled) {
        os << "        \"target_impedance_ohm\": 90,\n";
        os << "        \"impedance_tolerance_pct\": 10,\n";
    }
    os << "        \"max_skew_ps\": " << json_double(dp.skew_budget_ps.value_or(5.0)) << ",\n";
    os << "        \"max_skew_mm\": " << json_double(dp.skew_budget_mm.value_or(0.5)) << ",\n";
    os << "        \"return_via_check\": false,\n";
    os << "        \"pairs\": ";
    write_string_array(os, diff_pair_names);
    os << "\n";
    os << "      }\n";
    os << "    },\n";

    os << "    {\n";
    os << "      \"id\": \"route\",\n";
    os << "      \"enabled\": " << (route_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"wide_batch\": " << (rp.wide_batch ? "true" : "false") << ",\n";
    os << "        \"parallel_astar\": " << (rp.parallel_astar ? "true" : "false") << ",\n";
    os << "        \"global_route\": " << (rp.global_route ? "true" : "false") << ",\n";
    os << "        \"bus_corridors\": " << (rp.bus_corridors ? "true" : "false") << ",\n";
    os << "        \"guide_layers\": ";
    write_string_array(os, rp.guide_layers);
    os << ",\n";
    os << "        \"guide_mode\": " << json_escape(rp.guide_mode) << ",\n";
    os << "        \"place_mode\": " << json_escape(rp.place_mode) << ",\n";
    os << "        \"place_rounds\": " << rp.place_rounds << ",\n";
    os << "        \"floorplan\": " << json_escape(rp.floorplan) << ",\n";
    os << "        \"portfolio\": " << rp.portfolio << ",\n";
    os << "        \"threads\": " << rp.threads << ",\n";
    os << "        \"max_iterations\": " << rp.max_iterations << ",\n";
    write_track_targets(os, rp);
    if (rp.clearance_scale)
        os << "        \"clearance_scale\": " << json_double(*rp.clearance_scale) << ",\n";
    os << "        \"time_limit_s\": 0,\n";
    os << "        \"live\": false,\n";
    os << "        \"live_port\": 0,\n";
    os << "        \"checkpoint\": \"\",\n";
    os << "        \"watchdog_s\": 0,\n";
    os << "        \"initial_session\": \"\",\n";
    os << "        \"incremental_scope\": \"all\",\n";
    os << "        \"incremental\": " << (rp.incremental != IncrementalMode::Off ? "true" : "false") << ",\n";
    os << "        \"drop_dangling\": " << ((cleanup_enabled && cp.drop_dangling) ? "true" : "false") << ",\n";
    os << "        \"only_nets\": ";
    write_string_array(os, rp.net_patterns);
    os << ",\n";
    os << "        \"only_parts\": [],\n";
    os << "        \"reroute_nets\": [],\n";
    os << "        \"skip_nets\": []\n";
    os << "      }\n";
    os << "    },\n";

    os << "    {\n";
    os << "      \"id\": \"matching_audit\",\n";
    os << "      \"enabled\": " << (match_audit_enabled ? "true" : "false") << ",\n";
    os << "      \"options\": {\n";
    os << "        \"match_lengths\": " << (lm_enabled ? "true" : "false") << ",\n";
    os << "        \"time_matching\": " << ((lm_enabled && lp.time_matching) ? "true" : "false") << ",\n";
    os << "        \"length_groups\": ";
    write_string_array(os, length_group_strs);
    os << ",\n";
    os << "        \"impedance_audit\": false,\n";
    os << "        \"si_audit\": false,\n";
    os << "        \"hygiene_audit\": false,\n";
    if (!cp.teardrop_options.empty())
        os << "        \"teardrop_options\": " << json_escape(cp.teardrop_options) << ",\n";
    os << "        \"add_teardrops\": " << ((cleanup_enabled && cp.teardrops) ? "true" : "false") << ",\n";
    os << "        \"max_drill_mm\": 0,\n";
    os << "        \"html_audit_report\": \"\",\n";
    os << "        \"html_selective_color\": true\n";
    os << "      }\n";
    os << "    }\n";

    os << "  ],\n";
    os << "  \"execution\": {\n";
    os << "    \"plan_path\": \"\",\n";
    os << "    \"save_plan_path\": \"\",\n";
    os << "    \"report_path\": \"\",\n";
    os << "    \"verbose\": false,\n";
    os << "    \"max_log_lines\": 500\n";
    os << "  }\n";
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
    vp.refill_zones = false;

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

std::vector<Violation> detail::new_violations(const std::vector<Violation>& before,
                                              const std::vector<Violation>& after) {
    std::map<ViolationKey, int> counts;
    for (const Violation& v : before) ++counts[make_violation_key(v)];
    std::vector<Violation> added;
    for (const Violation& v : after) {
        auto it = counts.find(make_violation_key(v));
        if (it != counts.end() && it->second > 0) {
            --it->second;
        } else {
            added.push_back(v);
        }
    }
    return added;
}

int detail::count_new_violations(const std::vector<Violation>& before, const std::vector<Violation>& after) {
    return static_cast<int>(new_violations(before, after).size());
}

std::vector<StageViolation> detail::describe_violations(const Board& board, const RouteResult& result,
                                                        const std::vector<Violation>& violations) {
    auto net_name = [&](int net) { return net >= 0 ? board.nets.at(net).name : std::string(); };
    std::vector<StageViolation> out;
    for (const Violation& v : violations) {
        // The position is on the copper of the first net. A position on a via has no single layer.
        int layer = v.clearance ? v.clearance->layer : -1;
        if (!v.clearance && v.net_a >= 0 && v.net_a < static_cast<int>(result.nets.size())) {
            const NetRoute& net = result.nets[v.net_a];
            const bool via = std::any_of(net.vias.begin(), net.vias.end(),
                                         [&](const RoutedVia& x) { return norm(x.pos - v.where) <= 1.0; });
            for (const RoutedWire& w : net.wires)
                for (std::size_t k = 1; k < w.pts.size() && !via && layer < 0; ++k)
                    if (dist_point_segment(v.where, w.pts[k - 1], w.pts[k]) <= w.width / 2 + 1.0) layer = w.layer;
        }
        out.push_back({v.what, net_name(v.net_a), net_name(v.net_b),
                       layer >= 0 ? board.layers.at(layer).name : "*.Cu", v.where});
    }
    return out;
}

std::vector<int> detail::joined_pad_groups(const Board& board, const RouteResult& result) {
    std::vector<int> groups;
    measure_board_connectivity(board, result, nullptr, nullptr, &groups);
    return groups;
}

namespace {
bool has_input_pour(const Board& board, int net) {
    return std::any_of(board.planes.begin(), board.planes.end(), [net](const Plane& p) { return p.net == net; });
}

// A generated plane gets vias for its net, so its open connections always count.
bool has_generated_plane(const RouteResult& result, int net) {
    return std::any_of(result.power_planes.zones.begin(), result.power_planes.zones.end(),
                       [&](const PlannedPlaneZone& zone) { return zone.net == net; });
}
}  // namespace

std::vector<int> detail::skipped_nets_without_pours(const Board& board, const RouterOptions& options) {
    std::vector<int> nets;
    for (const auto& name : options.skip_nets) {
        const int net = board.net_index(name);
        if (net >= 0 && !has_input_pour(board, net) && std::find(nets.begin(), nets.end(), net) == nets.end()) nets.push_back(net);
    }
    return nets;
}

bool detail::has_skipped_pour(const Board& board, const RouterOptions& options, const RouteResult& result) {
    for (const auto& name : options.skip_nets) {
        const int net = board.net_index(name);
        if (net >= 0 && (has_generated_plane(result, net) || has_input_pour(board, net))) return true;
    }
    return false;
}

std::vector<detail::SkippedNetCounts> detail::skipped_net_counts(const Board& board, const RouterOptions& options,
                                                                const RouteResult& result, const PourCheck* check) {
    std::vector<SkippedNetCounts> out;
    std::set<int> nets;
    for (const auto& name : options.skip_nets)
        if (const int net = board.net_index(name); net >= 0) nets.insert(net);
    if (nets.empty()) return out;
    std::optional<KiCadPcb> refill;
    if (check && !check->pcb_text.empty() && !check->opens.contains("")) refill = read_kicad_pcb(check->pcb_text);
    std::vector<int> conn, copper, existing, estimated, routed;
    measure_board_connectivity(board, result, &conn, &copper, nullptr, &nets, false);
    measure_board_connectivity(board, RouteResult{}, nullptr, &existing, nullptr, &nets, false, refill ? &*refill : nullptr);
    if (has_skipped_pour(board, options, result))
        measure_board_connectivity(board, result, nullptr, &estimated, nullptr, &nets);
    if (refill) measure_board_connectivity(board, result, nullptr, &routed, nullptr, &nets, false, &*refill);
    for (const int net : nets) {
        const auto index = static_cast<std::size_t>(net);
        const auto& name = board.nets[index].name;
        auto& counts = out.emplace_back();
        counts.net = net;
        counts.must_connect = has_input_pour(board, net) || has_generated_plane(result, net);
        counts.routed = copper[index];
        if (counts.must_connect) {
            if (refill) {
                const int opens = check->opens.contains(name) ? check->opens.at(name) : 0;
                counts.routed = std::min(routed[index], std::max(0, conn[index] - opens));
            }
            const int solid = std::min(copper[index], counts.routed);
            counts.pour = PourConnections{name, solid, std::max(0, estimated[index] - copper[index]),
                                          counts.routed - solid, refill.has_value()};
        }
        counts.existing = std::min(counts.routed, existing[index]);
        counts.open = conn[index] - counts.routed;
        if (counts.open > 0 && !counts.must_connect)
            counts.note = "Skipped net " + name + " has " + std::to_string(counts.open) + " open connection" +
                          (counts.open == 1 ? "" : "s") + ". The connection counts do not include " +
                          (counts.open == 1 ? "it." : "them.");
    }
    return out;
}

void detail::count_skipped_nets(const Board& board, const RouterOptions& options, RouteResult& result,
                                const PourCheck* check) {
    result.pour_connections.clear();
    for (const auto& item : skipped_net_counts(board, options, result, check)) {
        result.set_net_counts(item.net, item.routed + (item.must_connect ? item.open : 0), item.routed, item.existing);
        if (item.pour) result.pour_connections.push_back(*item.pour);
        if (!item.note.empty() && std::find(result.notes.begin(), result.notes.end(), item.note) == result.notes.end())
            result.notes.push_back(item.note);
    }
}

std::string pour_connections_json(const std::vector<PourConnections>& rows) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "[";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (i) os << ", ";
        os << "{\"net\": " << json_escape(row.net) << ", \"copper\": " << row.copper
           << ", \"estimated\": " << row.estimated << ", \"verified\": " << row.verified
           << ", \"refill_checked\": " << (row.refill_checked ? "true" : "false") << "}";
    }
    os << "]";
    return os.str();
}

StageMetrics compute_stage_metrics(const Board& board, const RouteResult& result, const RouterOptions& verify_opt,
                                   std::vector<Violation>* out_violations, const std::vector<std::string>& skipped) {
    StageMetrics m;
    std::vector<Violation> violations = verify_routes(board, result, verify_opt);
    std::vector<Violation> existing_viols = check_retained_existing_violations(board, result, verify_opt);
    violations.insert(violations.end(), existing_viols.begin(), existing_viols.end());
    m.drc_violations = static_cast<int>(violations.size());
    if (out_violations) *out_violations = std::move(violations);

    std::vector<int> conn, routed;
    auto [total_conn, total_routed] = measure_board_connectivity(board, result, &conn, &routed);
    for (const auto& name : skipped)
        if (const int net = board.net_index(name); net >= 0 && !has_generated_plane(result, net)) total_conn -= conn[net] - routed[net];
    m.connections = total_conn;
    m.connections_routed = total_routed;
    m.unrouted_connections = std::max(0, m.connections - m.connections_routed);

    const Board written = detail::board_as_written(board, result);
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
    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.net < 0) continue;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            total_um += norm(fw.pts[k + 1] - fw.pts[k]);
        }
    }
    for (const FixedVia& fv : written.fixed_vias) {
        if (fv.net < 0) continue;
        ++total_vias;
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

namespace {

// Copy the rules of the plan that apply to each stage and to the checks.
void add_plan_rules(const RoutingPlan& plan, RouterOptions& options) {
    if (plan.protect_outer_power_layers) options.protect_outer_power_layers = true;
    for (const auto& grant : plan.power_layer_allowlist) {
        auto& grants = options.power_layer_allowlist;
        if (std::find(grants.begin(), grants.end(), grant) == grants.end()) grants.push_back(grant);
    }
    for (const auto& fam : plan.zone_families) {
        options.zone_families.push_back(fam);
    }
    if (plan.pad_vias) {
        options.pad_via_config = *plan.pad_vias;
        options.pad_vias = plan.pad_vias->enabled;
    }
    for (const auto& pattern : plan.no_neckdown_classes) {
        auto& classes = options.no_neckdown_classes;
        if (std::find(classes.begin(), classes.end(), pattern) == classes.end()) classes.push_back(pattern);
    }
    for (const auto& area : plan.protected_areas) {
        auto& areas = options.protected_areas;
        if (std::find(areas.begin(), areas.end(), area) == areas.end()) areas.push_back(area);
    }
    if (!plan.sense_taps.empty()) {
        options.sense_taps = plan.sense_taps;
    }
    if (!plan.gate_loops.empty()) options.gate_loops = plan.gate_loops;
}

// The reservation obeys the net selection and the protected nets of the route stages.
RouterOptions bypass_options(const Board& board, const RoutingPlan& plan, const RouterOptions& base) {
    RouterOptions options = base;
    add_plan_rules(plan, options);
    std::vector<std::string> selected;
    bool all_filtered = true;
    for (const auto& stage : plan.stages) {
        const auto* route = std::get_if<RouteStageParams>(&stage.params);
        if (!stage.enabled || !route) continue;
        expand_net_patterns(board, route->protect_nets, options.protected_nets, /*include_unmatched=*/false);
        expand_net_patterns(board, route->net_patterns, selected);
        if (route->net_patterns.empty()) all_filtered = false;
    }
    if (all_filtered && !selected.empty()) {
        options.only_nets = std::move(selected);
        options.only_parts.clear();
    }
    return options;
}

// Give the cause if a trial fails a plan check that the best run passed.
std::string plan_regression(const PlanExecutionReport& best, const PlanExecutionReport& trial) {
    if (!trial.validation_errors.empty()) return trial.validation_errors.front().message;
    for (std::size_t i = 0; i < trial.stages.size(); ++i) {
        const auto& was = best.stages[i];
        const auto& now = trial.stages[i];
        if ((was.ok && !now.ok) || (!was.rolled_back && now.rolled_back) || (!was.skipped && now.skipped))
            return "Stage " + now.id + " fails in the trial";
    }
    for (std::size_t i = 0; i < trial.pin_audits.size(); ++i)
        if (trial.pin_audits[i].violations.size() > best.pin_audits[i].violations.size())
            return "The trial breaks a pin constraint on net " + trial.pin_audits[i].net;
    const auto taps = [](const PlanExecutionReport& r) {
        return r.sense_tap_audit.total_tap_violations() + r.sense_tap_audit.total_quiet_violations();
    };
    if (taps(trial) > taps(best)) return "The trial breaks a sense tap rule";
    if (trial.rule_checks.failed() && !best.rule_checks.failed()) return "The trial breaks a fab rule";
    return {};
}

}  // namespace

PlanExecutionReport RoutingPlanRunner::run(const Board& board, const RoutingPlan& plan) const {
    const auto t_start = detail::router_clock_now(options_.base_options);
    RoutingPlanRunner timed = *this;
    if (timed.options_.base_options.time_limit_s > 0.0 && !timed.options_.base_options.time_limit_start) {
        timed.options_.base_options.time_limit_start = t_start;
    }
    PlanExecutionReport report = timed.run_stages(board, plan, nullptr);
    if (!wants_bypass_reserve(plan.decoupling_loops) || !report.validation_errors.empty() ||
        report.stopped_early || detail::router_time_expired(timed.options_.base_options))
        return report;

    RoutingPlan trial_plan = plan;
    if (board.fixed_wires.empty() && board.fixed_vias.empty()) {
        // The held copper is the only fixed copper. The router must join it to the other pads.
        for (auto& stage : trial_plan.stages)
            if (auto* route = std::get_if<RouteStageParams>(&stage.params)) route->incremental = IncrementalMode::Auto;
    }
    RoutingPlanRunner runner = timed;
    runner.options_.base_options.live = false;
    runner.options_.base_options.live_view = nullptr;
    runner.options_.checkpoint = nullptr;

    PlanExecutionReport trial;
    BypassHooks hooks;
    hooks.route = [&](const BypassCopper& held, RouteResult& out) {
        trial = runner.run_stages(board, trial_plan, &held);
        out = trial.result;
        return plan_regression(report, trial);
    };
    hooks.keep = [&] {
        // The trial loop already updated report.result.
        trial.result = std::move(report.result);
        report = std::move(trial);
    };
    auto trials = run_bypass_trials(board, bypass_options(board, plan, options_.base_options), plan.decoupling_loops,
                                    report.result, hooks);
    report.bypass_trials = std::move(trials);
    report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
    return report;
}

PlanExecutionReport RoutingPlanRunner::run_stages(const Board& input, const RoutingPlan& plan,
                                                  const BypassCopper* held) const {
    const auto t_start = detail::router_clock_now(options_.base_options);
    Board work;
    bool using_work = false;
    if (held) {
        work = detail::board_with_held(input, *held);
        using_work = true;
    }
    PlanExecutionReport report;
    report.schema_version = kPlanReportSchemaVersion;
    report.plan_name = plan.name;
    report.validation_errors = validate_routing_plan(plan);
    RouterOptions active_options = options_.base_options;
    if (plan.router_profile) active_options.router_profile = plan.router_profile;
    if (active_options.router_profile) {
        try {
            active_options.router_profile->bind(input);
        } catch (const std::invalid_argument& e) {
            push_err(report.validation_errors, "router_profile", e.what());
        }
    }
    if (active_options.time_limit_s > 0.0 && !active_options.time_limit_start) {
        active_options.time_limit_start = t_start;
    }
    if (active_options.reroute_box)
        push_err(report.validation_errors, "reroute_box", "A box requires direct incremental routing.");
    if (plan.fab_tier) {
        auto& policy = active_options.escalation;
        if (policy.mode == EscalationMode::Disclosed && policy.fab_tier != *plan.fab_tier)
            push_err(report.validation_errors, "fab_tier", "The plan and the router specify different fab tiers");
        if (*plan.fab_tier != FabTier::None) {
            policy.mode = EscalationMode::Disclosed;
            policy.fab_tier = *plan.fab_tier;
            policy.max_step = EscalationStep::FabFloorStepDown;
        }
    }
    add_plan_rules(plan, active_options);
    if (!active_options.protected_areas.empty()) {
        if (!using_work) {
            work = input;
            using_work = true;
        }
        try {
            if (options_.native) {
                apply_protected_areas(work, active_options.protected_areas, options_.native->pcb);
            } else {
                apply_protected_areas(work, active_options.protected_areas);
            }
            active_options.protected_areas.clear();
        } catch (const std::exception& e) {
            push_err(report.validation_errors, "protected_areas", e.what());
        }
    }
    const Board& board = using_work ? work : input;
    const auto bound = detail::bind_pins(board, plan, active_options, report.validation_errors);
    // Stage handlers can replace the options. Audit against the original requirement.
    const auto pin_trees = active_options.pin_trees;
    if (wants_bypass_reserve(plan.decoupling_loops)) {
        if (needs_native_board(plan))
            push_err(report.validation_errors, "decoupling_loops",
                     "reserve_before_routing cannot run with a native stage.");
        // A checkpoint of the control could replace a kept trial.
        if (active_options.checkpoint || active_options.on_checkpoint || options_.checkpoint != nullptr)
            push_err(report.validation_errors, "decoupling_loops",
                     "reserve_before_routing cannot run with a checkpoint.");
    }
    // A second route stage can replace only part of a net. A single disclosure
    // cannot identify which copper each pass kept.
    if (active_options.escalation.mode == EscalationMode::Disclosed &&
        std::count_if(plan.stages.begin(), plan.stages.end(), [](const PlanStage& s) {
            return s.enabled && s.kind == PlanStageKind::Route;
        }) != 1)
        push_err(report.validation_errors, "stages", "A fab tier requires one enabled route stage");
    if (!report.validation_errors.empty()) {
        report.verdict = PlanVerdict::Incomplete;
        report.ok = false;
        report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        return report;
    }

    const auto* native = (needs_native_board(plan) || needs_zone_refill(plan)) ? options_.native : nullptr;
    if (native) {
        // Native stages can edit copper before a route or session write checks the DSN.
        require_routing_input(board);
        validate_native_plan(board, plan, *native, active_options.clearance_margin_um, report.validation_errors);
        if (!active_options.only_nets.empty() || !active_options.only_parts.empty() || !active_options.reroute_nets.empty() ||
            !active_options.net_currents.empty())
            push_err(report.validation_errors, "stages", "Native stages cannot use a CLI net selection or current sizing.");
        for (const auto& stage : plan.stages) {
            const auto* cleanup = std::get_if<CleanupHygieneStageParams>(&stage.params);
            if (stage.enabled && cleanup && cleanup->teardrops && !active_options.protected_nets.empty())
                push_err(report.validation_errors, "stages", "Teardrops cannot edit protected nets.");
        }
    }
    // A skipped net with a pour needs a check even if the user disables fanout vias.
    std::vector<std::string> skipped;
    for (const int net : detail::skipped_nets_without_pours(board, active_options))
        skipped.push_back(board.nets[static_cast<std::size_t>(net)].name);
    bool route_available = false;
    auto find_handler = [&](const PlanStage& st) -> const PlanStageHandler* {
        for (const auto& [id, h] : id_handlers_) {
            if (id == st.id && h) return &h;
        }
        for (const auto& [k, h] : kind_handlers_) {
            if (k == st.kind && h) return &h;
        }
        return nullptr;
    };

    // Pre-execution capability check: reject enabled stages or options that the built-in DSN
    // runner cannot enforce unless a custom handler is registered for that stage.
    for (std::size_t i = 0; i < plan.stages.size(); ++i) {
        const PlanStage& st = plan.stages[i];
        if (!st.enabled) continue;
        if (find_handler(st)) {
            if (native && st.kind != PlanStageKind::Route && st.kind != PlanStageKind::Verify)
                push_err(report.validation_errors, index_path("stages", i),
                         "A custom handler cannot replace a native board operation.");
            if (st.kind == PlanStageKind::Route) route_available = false;
            continue;
        }
        const std::string sp = index_path("stages", i);
        const std::string pp = join_path(sp, "params");
        switch (st.kind) {
            case PlanStageKind::AutoPlanes:
                break;
            case PlanStageKind::Escape: {
                const auto& p = std::get<EscapeStageParams>(st.params);
                if (!p.target_refs.empty()) {
                    push_err(report.validation_errors, join_path(pp, "target_refs"),
                             "escape target_refs requires a registered escape stage handler");
                }
                if (!p.target_classes.empty()) {
                    push_err(report.validation_errors, join_path(pp, "target_classes"),
                             "escape target_classes requires a registered escape stage handler");
                }
                if (p.escape_planner || p.escape_lanes) {
                    bool has_later_route = false;
                    for (std::size_t j = i + 1; j < plan.stages.size(); ++j) {
                        if (plan.stages[j].enabled && plan.stages[j].kind == PlanStageKind::Route) {
                            has_later_route = true;
                            break;
                        }
                    }
                    if (!has_later_route) {
                        push_err(report.validation_errors, p.escape_lanes ? join_path(pp, "escape_lanes") : sp,
                                 "built-in escape stage requires a later enabled route "
                                 "stage or a registered escape stage handler");
                    }
                }
                break;
            }
            case PlanStageKind::DiffPairs:
            case PlanStageKind::LengthMatch:
                if (!native)
                    push_err(report.validation_errors, sp, std::string(plan_stage_kind_name(st.kind)) +
                             " requires a native board or a registered custom stage handler");
                break;
            case PlanStageKind::Route:
                route_available = options_.use_route_via_reduction && active_options.cleanup;
                break;
            case PlanStageKind::CleanupHygiene: {
                const auto& p = std::get<CleanupHygieneStageParams>(st.params);
                if (p.teardrops && !native) {
                    push_err(report.validation_errors, join_path(pp, "teardrops"),
                             "teardrops=true requires a registered cleanup_hygiene stage handler");
                }
                if (p.via_reduce && !route_available) {
                    push_err(report.validation_errors, join_path(pp, "via_reduce"),
                             "via_reduce=true requires a preceding route with cleanup or a registered handler");
                }
                break;
            }
            case PlanStageKind::Verify: {
                const auto& p = std::get<VerifyStageParams>(st.params);
                if (p.refill_zones && !native) {
                    push_err(report.validation_errors, join_path(pp, "refill_zones"),
                             "refill_zones=true requires a native board or a zone refill backend. Register a verify stage handler.");
                }
                break;
            }
        }
    }
    if (!report.validation_errors.empty()) {
        report.verdict = PlanVerdict::Incomplete;
        report.ok = false;
        report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
        return report;
    }

    const NativePlanCheckpointConfig* ckpt_cfg = options_.checkpoint;
    if (native) report.native_pcb_text = native->pcb.raw_text;
    bool via_pass = false;
    RouteResult active_result;
    bool has_routed = false;
    std::set<std::string> protected_nets(active_options.protected_nets.begin(), active_options.protected_nets.end());
    std::vector<uint8_t> selected(board.nets.size(), 0);
    // A native plan can have no route stage. Only then does the job use the base selection.
    if (std::none_of(plan.stages.begin(), plan.stages.end(), [](const auto& stage) { return stage.kind == PlanStageKind::Route; })) {
        mark_selected_nets(board, active_options, selected);
        for (std::size_t i = 0; i < selected.size(); ++i)
            if (protected_nets.count(board.nets[i].name)) selected[i] = 0;
    }
    std::vector<Violation> current_violations;
    StageMetrics current_metrics;

    bool any_rolled_back = false;
    bool any_escalated = false;
    bool any_stopped_early = false;
    bool any_verify_failed = false;
    bool any_stage_failed_unrecovered = false;
    bool aborted_early = false;
    bool halted_fast = false;
    struct RefillSnapshot {
        std::string pcb;
        RouteResult result;
        RouterOptions options;
        std::set<std::string> protected_nets;
        std::vector<uint8_t> selected;
        StageMetrics metrics;
        std::vector<Violation> violations;
        bool has_routed;
        bool via_pass;
        detail::PourCheck check;
    };
    detail::PourCheck pour_check;
    std::optional<RefillSnapshot> last_pass;
    const VerifyStageParams* refill_params = nullptr;
    int refill_opens = -1;  // open connections after the last refill; negative without a refill
    bool cancelled = false;
    double required_min_routed_ratio = 1.0;
    std::size_t start_stage = 0;

    if (ckpt_cfg && ckpt_cfg->resume_state) {
        const NativeCheckpointRunnerState& rs = *ckpt_cfg->resume_state;
        start_stage = static_cast<std::size_t>(std::max(0, rs.next_stage_index));
        has_routed = rs.has_routed;
        via_pass = rs.via_pass;
        protected_nets = rs.protected_nets;
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            selected[ni] = rs.selected_nets.count(board.nets[ni].name) ? 1 : 0;
        }
        any_rolled_back = rs.any_rolled_back;
        any_escalated = rs.any_escalated;
        any_stopped_early = rs.any_stopped_early;
        any_verify_failed = rs.any_verify_failed;
        any_stage_failed_unrecovered = rs.any_stage_failed_unrecovered;
        aborted_early = rs.aborted_early;
        halted_fast = rs.halted_fast;
        required_min_routed_ratio = rs.required_min_routed_ratio;
        report.total_expansions = rs.total_expansions;
        report.total_searches = rs.total_searches;
        report.stages_executed = rs.stages_executed;
        report.stages_skipped = rs.stages_skipped;
        report.stages_rolled_back = rs.stages_rolled_back;
        report.stages = rs.stages;
        apply_checkpoint_options_state(rs.active_options_state, active_options);
        active_result = rs.result;
        if (native || !rs.native_pcb_text.empty()) report.native_pcb_text = rs.native_pcb_text;
        current_metrics = compute_stage_metrics(board, active_result, active_options, &current_violations, skipped);
        if (!report.stages.empty()) current_metrics = report.stages.back().kept;
    } else {
        current_metrics = compute_stage_metrics(board, active_result, active_options, &current_violations, skipped);
    }

    for (std::size_t i = start_stage; i < plan.stages.size(); ++i) {
        const PlanStage& st = plan.stages[i];
        if (ckpt_cfg && !halted_fast && st.enabled && active_options.cancel && active_options.cancel()) {
            aborted_early = true;
            any_stopped_early = true;
            cancelled = true;
            halted_fast = true;
        }
        StageExecutionReport srep;
        srep.index = static_cast<int>(i);
        srep.id = st.id;
        srep.kind = st.kind;
        srep.enabled = st.enabled;
        srep.rollback_on_regression = native || st.rollback_on_regression;
        srep.strict_objective = st.strict_objective;
        srep.before = current_metrics;

        if (!st.enabled || halted_fast) {
            if (st.enabled && halted_fast) aborted_early = true;
            srep.skipped = true;
            srep.executed = false;
            srep.after = current_metrics;
            srep.kept = current_metrics;
            srep.note = !st.enabled ? "disabled" : (cancelled ? "stopped early by cancel" : "skipped due to fail_fast");
            ++report.stages_skipped;
            report.stages.push_back(std::move(srep));
            continue;
        }
        if (st.kind != PlanStageKind::Verify && !(i == 0 && st.kind == PlanStageKind::DiffPairs) && detail::router_time_expired(active_options)) {
            srep.skipped = true;
            srep.executed = false;
            srep.stopped_early = true;
            srep.time_limit_phase = st.id;
            srep.after = current_metrics;
            srep.kept = current_metrics;
            srep.note = "skipped: time limit reached";
            any_stopped_early = true;
            active_result.stopped_early = true;
            if (report.time_limit_phase.empty()) report.time_limit_phase = st.id;
            if (active_result.time_limit_phase.empty()) active_result.time_limit_phase = st.id;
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
        std::set<std::string> snapshot_protected = protected_nets;

        PlanStageContext ctx{board, active_options, active_result, has_routed, static_cast<int>(i), skipped};
        const auto st_start = detail::router_clock_now(active_options);
        PlanStageOutcome outcome;
        std::string candidate = report.native_pcb_text;
        bool candidate_via_pass = via_pass;
        std::vector<uint8_t> stage_selection;
        const auto* handler = find_handler(st);
        const bool builtin_refill_verify =
            !handler && native && st.kind == PlanStageKind::Verify && std::get<VerifyStageParams>(st.params).refill_zones;
        if (handler) {
            outcome = (*handler)(st, ctx);
            if (st.kind == PlanStageKind::Route) {
                stage_selection.assign(board.nets.size(), 0);
                mark_selected_nets(board, ctx.options, stage_selection);
            }
        } else if (builtin_refill_verify) {
            try {
                refill_params = &std::get<VerifyStageParams>(st.params);
                verify_native_refill(*refill_params, ctx, *native, options_.kicad_cli_command, protected_nets,
                                     candidate, outcome);
            } catch (const std::exception& e) {
                outcome.ok = outcome.partial = false;
                outcome.error = e.what();
            }
        } else {
            try {
                outcome = run_builtin_stage(st, ctx, options_, protected_nets, candidate_via_pass, stage_selection);
            } catch (const detail::TrackTargetError& e) {
                outcome.ok = false;
                outcome.error = e.what();
            }
        }
        for (const auto& [ck, cv] : outcome.checker_versions) report.checker_versions[ck] = cv;
        if (native && outcome.ok && !builtin_refill_verify) {
            try {
                apply_native_stage(plan, st, ctx, *native, protected_nets, candidate, outcome);
                if (st.kind == PlanStageKind::DiffPairs || st.kind == PlanStageKind::LengthMatch) {
                    sync_result_connectivity_counts(board, active_result);
                    for (const auto& name : protected_nets) {
                        if (snapshot_protected.count(name)) continue;
                        const auto& net = active_result.nets.at(board.net_index(name));
                        if (net.connections_routed < net.connections) {
                            outcome.ok = outcome.partial = false;
                            outcome.error = "Incomplete native connection on " + name;
                            break;
                        }
                    }
                }
            } catch (const std::exception& e) {
                outcome.ok = outcome.partial = false;
                outcome.error = e.what();
            }
        }
        const double st_seconds =
            std::chrono::duration<double>(detail::router_clock_now(active_options) - st_start).count();
        has_routed = ctx.has_routed;

        std::vector<Violation> after_violations;
        StageMetrics after_metrics = compute_stage_metrics(board, active_result, active_options, &after_violations, skipped);
        if (outcome.drc_violations_override && *outcome.drc_violations_override > after_metrics.drc_violations) {
            after_metrics.drc_violations = *outcome.drc_violations_override;
        }
        if (outcome.unrouted_override) {
            const int open = std::max(0, *outcome.unrouted_override);
            after_metrics.unrouted_connections = open;
            after_metrics.connections_routed = std::max(0, after_metrics.connections - open);
        }

        const bool stage_stopped_early =
            outcome.stopped_early || (!snapshot_result.stopped_early && active_result.stopped_early);
        std::string stage_tl_phase = outcome.time_limit_phase;
        if (stage_tl_phase.empty() && !active_result.time_limit_phase.empty() &&
            snapshot_result.time_limit_phase.empty()) {
            stage_tl_phase = active_result.time_limit_phase;
        }
        srep.executed = true;
        srep.ok = outcome.ok;
        srep.escalated = outcome.escalated;
        srep.stopped_early = stage_stopped_early;
        srep.time_limit_phase = stage_tl_phase;
        // A rollback restores copper, but the interruption still applies to the run.
        if (stage_stopped_early) {
            any_stopped_early = true;
            if (report.time_limit_phase.empty()) report.time_limit_phase = stage_tl_phase;
        }
        srep.expansions = outcome.expansions;
        srep.searches = outcome.searches;
        srep.seconds = st_seconds;
        srep.after = after_metrics;
        srep.note = outcome.note;
        srep.error = outcome.error;

        if (st.kind == PlanStageKind::Verify && !outcome.ok) {
            any_verify_failed = true;
        }

        const auto new_violations = detail::new_violations(current_violations, after_violations);
        const int new_drc_count = static_cast<int>(new_violations.size());
        srep.partial = outcome.partial;
        srep.shortfalls = std::move(outcome.shortfalls);
        srep.pairs = std::move(outcome.pairs);
        srep.violations = std::move(outcome.violations);
        for (auto& v : detail::describe_violations(board, active_result, new_violations))
            srep.violations.push_back(std::move(v));
        std::string rollback_reason;
        if (srep.rollback_on_regression) {
            if (!outcome.ok && !outcome.partial) {
                rollback_reason = outcome.error.empty() ? "stage returned failure" : ("stage failed: " + outcome.error);
            } else if (after_metrics.drc_violations > srep.before.drc_violations) {
                rollback_reason = "DRC violations increased (" + std::to_string(srep.before.drc_violations) + " -> " +
                                  std::to_string(after_metrics.drc_violations) + ")";
            } else if (new_drc_count > 0) {
                rollback_reason = "new DRC violation(s) introduced (" + std::to_string(new_drc_count) +
                                  " new; count " + std::to_string(srep.before.drc_violations) + " -> " +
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

        const bool interrupted_mid_stage = stage_stopped_early && ckpt_cfg && ckpt_cfg->write_checkpoints;
        if (interrupted_mid_stage) {
            active_result = std::move(snapshot_result);
            active_options = std::move(snapshot_options);
            has_routed = snapshot_has_routed;
            protected_nets = std::move(snapshot_protected);
            srep.rolled_back = true;
            srep.rollback_reason = "stage stopped early before checkpoint";
            srep.kept = srep.before;
            aborted_early = true;
            cancelled = true;
            halted_fast = true;
        } else if (builtin_refill_verify && !outcome.ok) {
            any_stage_failed_unrecovered = true;
            if (last_pass) {
                report.native_pcb_text = last_pass->pcb;
                active_result = last_pass->result;
                active_options = last_pass->options;
                protected_nets = last_pass->protected_nets;
                selected = last_pass->selected;
                current_metrics = last_pass->metrics;
                current_violations = last_pass->violations;
                has_routed = last_pass->has_routed;
                via_pass = last_pass->via_pass;
                refill_opens = current_metrics.unrouted_connections;
                pour_check = last_pass->check;
            } else {
                active_result = std::move(snapshot_result);
                active_options = std::move(snapshot_options);
                has_routed = snapshot_has_routed;
                protected_nets = std::move(snapshot_protected);
                if (outcome.unrouted_override) {
                    refill_opens = outcome.unrouted_override.value_or(-1);
                    pour_check = std::move(outcome.pour_check);
                    current_metrics = after_metrics;
                }
            }
            srep.rolled_back = true;
            srep.rollback_reason = outcome.error.empty() ? "verify failed" : outcome.error;
            srep.kept = current_metrics;
            any_rolled_back = true;
            ++report.stages_rolled_back;
            if (plan.fail_fast) halted_fast = true;
        } else if (!rollback_reason.empty()) {
            if (native || (st.kind == PlanStageKind::CleanupHygiene &&
                           std::get<CleanupHygieneStageParams>(st.params).via_reduce))
                any_stage_failed_unrecovered = true;
            active_result = std::move(snapshot_result);
            active_options = std::move(snapshot_options);
            has_routed = snapshot_has_routed;
            protected_nets = std::move(snapshot_protected);
            srep.rolled_back = true;
            srep.rollback_reason = std::move(rollback_reason);
            srep.kept = srep.before;
            any_rolled_back = true;
            ++report.stages_rolled_back;
            if (plan.fail_fast) halted_fast = true;
        } else {
            // An explicit empty match contributes no nets. Protection added later cannot
            // undo a selection from an earlier stage whose copper we still keep.
            if (outcome.ok || outcome.partial) {
                for (std::size_t n = 0; n < stage_selection.size(); ++n)
                    if (stage_selection[n] && !protected_nets.count(board.nets[n].name)) selected[n] = 1;
            }
            report.native_pcb_text = std::move(candidate);
            via_pass = candidate_via_pass;
            current_metrics = after_metrics;
            current_violations = std::move(after_violations);
            srep.kept = after_metrics;
            if (builtin_refill_verify && outcome.ok) {
                refill_opens = outcome.unrouted_override.value_or(-1);
                pour_check = std::move(outcome.pour_check);
                last_pass.emplace(RefillSnapshot{report.native_pcb_text, active_result, active_options,
                                                 protected_nets, selected, current_metrics, current_violations,
                                                 has_routed, via_pass, pour_check});
            } else if (st.kind != PlanStageKind::Verify) {
                // A later routing stage can change the copper that KiCad checked.
                refill_opens = -1;
                pour_check = {};
            }
            if (outcome.escalated) any_escalated = true;
            if (stage_stopped_early) {
                active_result.stopped_early = true;
                if (active_result.time_limit_phase.empty() && !stage_tl_phase.empty())
                    active_result.time_limit_phase = stage_tl_phase;
            }
            if (!outcome.ok) {
                any_stage_failed_unrecovered = true;
                if (plan.fail_fast) halted_fast = true;
            }
        }

        srep.delta_drc = srep.kept.drc_violations - srep.before.drc_violations;
        srep.delta_unrouted = srep.kept.unrouted_connections - srep.before.unrouted_connections;
        srep.delta_vias = srep.kept.vias - srep.before.vias;
        srep.delta_track_um = srep.kept.track_um_quantized - srep.before.track_um_quantized;

        report.total_expansions += srep.expansions;
        report.total_searches += srep.searches;
        ++report.stages_executed;
        report.stages.push_back(std::move(srep));

        if (!interrupted_mid_stage && ckpt_cfg && ckpt_cfg->write_checkpoints) {
            NativeCheckpointRunnerState snap;
            snap.next_stage_index = static_cast<int>(i + 1);
            snap.total_stages = static_cast<int>(plan.stages.size());
            snap.plan_name = plan.name;
            snap.has_routed = has_routed;
            snap.via_pass = via_pass;
            snap.protected_nets = protected_nets;
            for (std::size_t ni = 0; ni < selected.size() && ni < board.nets.size(); ++ni) {
                if (selected[ni]) snap.selected_nets.insert(board.nets[ni].name);
            }
            snap.any_rolled_back = any_rolled_back;
            snap.any_escalated = any_escalated;
            snap.any_stopped_early = any_stopped_early;
            snap.any_verify_failed = any_verify_failed;
            snap.any_stage_failed_unrecovered = any_stage_failed_unrecovered;
            snap.aborted_early = aborted_early;
            snap.halted_fast = halted_fast;
            snap.required_min_routed_ratio = required_min_routed_ratio;
            snap.total_expansions = report.total_expansions;
            snap.total_searches = report.total_searches;
            snap.stages_executed = report.stages_executed;
            snap.stages_skipped = report.stages_skipped;
            snap.stages_rolled_back = report.stages_rolled_back;
            snap.stages = report.stages;
            snap.active_options_state = capture_checkpoint_options_state(active_options);
            snap.result = active_result;
            snap.native_pcb_text = ckpt_cfg->render_pcb
                                       ? ckpt_cfg->render_pcb(board, active_result, report.native_pcb_text)
                                       : report.native_pcb_text;
            std::string ckpt_err;
            if (!write_native_plan_checkpoint(*ckpt_cfg, snap, ckpt_err)) {
                throw std::runtime_error(ckpt_err);
            }
            ++ckpt_cfg->checkpoints_written;
            if (ckpt_cfg->on_stage_checkpointed) ckpt_cfg->on_stage_checkpointed(static_cast<int>(i));
        }
    }

    if (held) {
        if (auto error = detail::adopt_held(input, *held, active_result); !error.empty()) {
            push_err(report.validation_errors, "decoupling_loops", std::move(error));
            return report;
        }
        current_metrics = compute_stage_metrics(input, active_result, active_options, &current_violations, skipped);
    }
    const auto count_session = [&] {
        sync_result_connectivity_counts(input, active_result);
        report_selection(input, active_options, selected, active_result);
        const bool check_pours = detail::has_skipped_pour(input, active_options, active_result);
        if (check_pours && refill_opens < 0 && options_.native && (native || options_.render_for_pour_check) &&
            (!options_.native->pcb.zones.empty() || !active_result.power_planes.zones.empty())) {
            try {
                const auto& text = native ? report.native_pcb_text : options_.render_for_pour_check(active_result);
                pour_check = check_pour_connections(input, *options_.native, options_.kicad_cli_command, text, active_options.cancel);
                report.checker_versions["kicad-cli"] = pour_check.version;
            } catch (const std::exception& e) {
                active_result.notes.push_back(std::string("Cannot verify the pour connections. ") + e.what());
            }
        }
        detail::count_skipped_nets(input, active_options, active_result, &pour_check);
        return check_pours;
    };
    bool check_pours = count_session();
    if (options_.select_session_checkpoint && options_.select_session_checkpoint(active_result)) {
        // The earlier session can change the fill. Discard all evidence for the last stage.
        pour_check = {};
        refill_opens = -1;
        current_metrics = compute_stage_metrics(input, active_result, active_options, &current_violations, skipped);
        active_result.existing_violations = check_retained_existing_violations(input, active_result, active_options);
        if (native) {
            report.native_pcb_text = options_.render_for_pour_check(active_result);
            if (refill_params) {
                PlanStageContext ctx{input, active_options, active_result, has_routed, -1, skipped};
                PlanStageOutcome outcome;
                try {
                    verify_native_refill(*refill_params, ctx, *native, options_.kicad_cli_command, protected_nets,
                                         report.native_pcb_text, outcome, /*allow_repair=*/false);
                } catch (const std::exception& e) {
                    outcome.ok = false;
                    outcome.error = e.what();
                }
                if (!outcome.ok) {
                    any_verify_failed = true;
                    active_result.notes.push_back(outcome.error);
                }
                refill_opens = outcome.unrouted_override.value_or(-1);
                pour_check = std::move(outcome.pour_check);
                current_metrics.drc_violations =
                    std::max(current_metrics.drc_violations, outcome.drc_violations_override.value_or(0));
            }
        }
        check_pours = count_session();
    }
    if (native) {
        // Compare the outline estimate with bare copper. The verified count can include the rule areas.
        if (const auto pours = pours_with_rule_areas(native->pcb); refill_opens < 0 && !pours.empty()) {
            Board without = input;
            without.planes.clear();
            std::vector<int> estimated, routed;
            measure_board_connectivity(input, active_result, nullptr, &estimated);
            measure_board_connectivity(without, active_result, nullptr, &routed);
            for (const auto& [name, layer] : pours) {
                const int net = input.net_index(name);
                if (net < 0 || estimated[net] <= routed[net]) continue;
                active_result.notes.push_back("A rule area without copper fill covers a part of the pour of net " + name + " on " + layer +
                                              ". The outline estimate ignores this area.");
            }
        }
    }
    if (check_pours) {
        report.checked_pcb_text = std::move(pour_check.pcb_text);
        current_metrics.connections = active_result.connections;
        current_metrics.connections_routed = active_result.connections_routed;
        current_metrics.unrouted_connections = active_result.connections - active_result.connections_routed;
    }
    if (refill_opens >= 0) {
        const int open = check_pours ? std::max(refill_opens, current_metrics.unrouted_connections) : refill_opens;
        current_metrics.unrouted_connections = open;
        current_metrics.connections_routed = std::max(0, current_metrics.connections - open);
        active_result.connections_routed = std::max(0, active_result.connections - open);
    }
    report.stopped_early = active_result.stopped_early || any_stopped_early;
    active_result.stopped_early = report.stopped_early;
    if (report.time_limit_phase.empty() && !active_result.time_limit_phase.empty())
        report.time_limit_phase = active_result.time_limit_phase;
    if (active_result.time_limit_phase.empty() && !report.time_limit_phase.empty())
        active_result.time_limit_phase = report.time_limit_phase;
    report.final_metrics = current_metrics;
    report.result = std::move(active_result);
    report.violations = std::move(current_violations);

    const double routed_ratio =
        (current_metrics.connections > 0)
            ? (static_cast<double>(current_metrics.connections_routed) / current_metrics.connections)
            : 1.0;

    bool pin_failure = false;
    if (!bound.empty()) {
        const auto written = detail::board_as_written(input, report.result);
        const auto& stack = options_.base_options.stackup;
        const auto* physical = options_.native ? &options_.native->pcb.stackup : (stack ? &*stack : nullptr);
        detail::audit_pins(written, plan, bound, pin_trees, physical, report);
        for (const auto& audit : report.pin_audits)
            if (!audit.violations.empty()) pin_failure = true;
    }
    if (!plan.sense_taps.empty() || !plan.decoupling_loops.empty()) {
        const auto written = detail::board_as_written(input, report.result);
        report.sense_tap_audit =
            detail::audit_sense_taps_written(written, report.result, plan.sense_taps, plan.decoupling_loops);
    }
    report.rule_checks = check_fab_rules(input, report.result, active_options);
    if (current_metrics.drc_violations > 0 || report.rule_checks.failed() ||
        report.sense_tap_audit.total_tap_violations() > 0 || report.sense_tap_audit.total_quiet_violations() > 0) {
        report.verdict = PlanVerdict::DrcFailed;
    } else if (pin_failure || report.sense_tap_audit.total_decoupling_failures() > 0 || report.rule_checks.pending() ||
               current_metrics.unrouted_connections > 0 || board.connections_not_attempted > 0 ||
               any_verify_failed || any_stage_failed_unrecovered || aborted_early || report.stopped_early ||
               routed_ratio + 1e-12 < required_min_routed_ratio) {
        report.verdict = PlanVerdict::Incomplete;
    } else if (any_rolled_back || any_escalated) {
        report.verdict = PlanVerdict::CompleteEscalated;
    } else {
        report.verdict = PlanVerdict::CompleteClean;
    }

    report.ok = (report.verdict == PlanVerdict::CompleteClean || report.verdict == PlanVerdict::CompleteEscalated);
    report.total_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();

    if (!options_.input_board_bytes.empty()) {
        report.input_board_sha256 = compute_board_digest_sha256(options_.input_board_bytes);
    } else if (options_.native != nullptr && !options_.native->pcb.raw_text.empty()) {
        report.input_board_sha256 = compute_board_digest_sha256(options_.native->pcb.raw_text);
    } else {
        std::ostringstream bsig;
        bsig.imbue(std::locale::classic());
        bsig << board.name << "|" << board.layers.size() << "|" << board.nets.size() << "|" << board.pads.size();
        report.input_board_sha256 = compute_board_digest_sha256(bsig.str());
    }
    if (!report.native_pcb_text.empty()) {
        report.output_board_sha256 = compute_board_digest_sha256(report.native_pcb_text);
    } else {
        std::ostringstream rsig;
        rsig.imbue(std::locale::classic());
        rsig << report.input_board_sha256 << "|" << report.final_metrics.connections_routed << "|"
             << report.final_metrics.vias << "|" << report.final_metrics.track_um_quantized;
        report.output_board_sha256 = compute_board_digest_sha256(rsig.str());
    }
    report.benchmark_version =
        options_.benchmark_version.empty() ? "hyperroute-bench-v1" : options_.benchmark_version;
    report.fab_profile = !options_.fab_profile.empty()
                             ? options_.fab_profile
                             : default_fab_capability_profile(static_cast<int>(board.layers.size())).id;
    for (const auto& [ck, cv] : options_.checker_versions) {
        if (report.checker_versions.find(ck) == report.checker_versions.end()) report.checker_versions[ck] = cv;
    }
    if (report.checker_versions.find("hyperroute") == report.checker_versions.end()) {
        report.checker_versions["hyperroute"] = KR_VERSION;
    }
    report.build_commit = KR_BUILD_COMMIT;
    report.budget = options_.budget.empty()
                        ? ("max_iterations=" + std::to_string(options_.base_options.max_iterations) +
                           ";max_expansions=" + std::to_string(options_.base_options.max_expansions))
                        : options_.budget;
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

std::string detail::track_shortfalls_json(const std::vector<TrackShortfall>& shortfalls) {
    std::ostringstream os;
    os << "[";
    for (std::size_t i = 0; i < shortfalls.size(); ++i) {
        const auto& t = shortfalls[i];
        os << (i ? ", " : "") << "{\"rule\": " << json_escape(t.rule) << ", \"kind\": " << json_escape(t.kind)
           << ", \"net\": " << json_escape(t.net) << ", \"other\": " << json_escape(t.other)
           << ", \"layer\": " << json_escape(t.layer)
           << ", \"start_um\": [" << json_double(t.start.x) << ", " << json_double(t.start.y) << "]"
           << ", \"end_um\": [" << json_double(t.end.x) << ", " << json_double(t.end.y) << "]"
           << ", \"length_um\": " << json_double(norm(t.end - t.start))
           << ", \"minimum_um\": " << json_double(t.minimum_um)
           << ", \"nominal_um\": " << json_double(t.nominal_um)
           << ", \"actual_um\": " << json_double(t.actual_um) << "}";
    }
    os << "]";
    return os.str();
}

std::string format_plan_report_json(const PlanExecutionReport& report, bool include_timing) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n";
    os << "  \"schema_version\": " << report.schema_version << ",\n";
    os << "  \"plan_name\": " << json_escape(report.plan_name) << ",\n";
    os << "  \"input_board_sha256\": " << json_escape(report.input_board_sha256) << ",\n";
    os << "  \"output_board_sha256\": " << json_escape(report.output_board_sha256) << ",\n";
    os << "  \"provenance\": {"
       << "\"benchmark_version\": " << json_escape(report.benchmark_version) << ", "
       << "\"fab_profile\": " << json_escape(report.fab_profile) << ", "
       << "\"fab_profile_version\": ";
    if (auto profile = lookup_fab_capability_profile(report.fab_profile); profile && !report.fab_profile.empty())
        os << json_escape(profile->version);
    else os << "null";
    os << ", \"budget\": " << json_escape(report.budget) << ", "
       << "\"commit\": " << json_escape(report.build_commit.empty() ? std::string(KR_BUILD_COMMIT) : report.build_commit) << ", "
       << "\"checker_versions\": {";
    {
        std::size_t ci = 0;
        for (const auto& [ck, cv] : report.checker_versions) {
            if (ci++) os << ", ";
            os << json_escape(ck) << ": " << json_escape(cv);
        }
    }
    os << "}},\n";
    os << "  \"rule_checks\": " << report.rule_checks.to_json() << ",\n";
    os << "  \"verdict\": " << json_escape(plan_verdict_name(report.verdict)) << ",\n";
    if (report.rule_checks.pending()) {
        os << "  \"exit_code\": " << (report.verdict == PlanVerdict::DrcFailed ? kExitDrcFailed : kExitPartial)
           << ",\n";
    }
    os << "  \"ok\": " << (report.ok ? "true" : "false") << ",\n";
    os << "  \"stopped_early\": " << (report.stopped_early ? "true" : "false") << ",\n";
    os << "  \"time_limit_phase\": "
       << (report.time_limit_phase.empty() ? std::string("null") : json_escape(report.time_limit_phase)) << ",\n";
    os << "  \"total_expansions\": " << report.total_expansions << ",\n";
    os << "  \"total_searches\": " << report.total_searches << ",\n";
    if (include_timing) {
        os << "  \"total_seconds\": " << json_double(report.total_seconds) << ",\n";
    }
    os << "  \"stages_executed\": " << report.stages_executed << ",\n";
    os << "  \"stages_skipped\": " << report.stages_skipped << ",\n";
    os << "  \"stages_rolled_back\": " << report.stages_rolled_back << ",\n";
    if (!report.result.pour_connections.empty())
        os << "  \"pour_connections\": " << pour_connections_json(report.result.pour_connections) << ",\n";
    os << "  \"final_metrics\": ";
    write_metrics_json(os, report.final_metrics, 1);
    os << ",\n";

    if (!report.pin_audits.empty()) {
        os << "  \"pin_delay_layers\": [";
        for (std::size_t i = 0; i < report.pin_delay_layers.size(); ++i) {
            const auto& [layer, model] = report.pin_delay_layers[i];
            if (i) os << ", ";
            os << "{\"layer\": " << json_escape(layer) << ", \"model\": " << json_escape(model) << "}";
        }
        os << "],\n  \"pin_delay_warnings\": ";
        write_string_array(os, report.pin_delay_warnings);
        os << ",\n";
        os << "  \"pin_audits\": [\n";
        for (std::size_t i = 0; i < report.pin_audits.size(); ++i) {
            const auto& a = report.pin_audits[i];
            if (i) os << ",\n";
            os << "    {\"net\": " << json_escape(a.net) << ", \"delay_model\": "
               << json_escape(report.pin_delay_model)
               << ", \"violations\": ";
            write_string_array(os, a.violations);
            os << ", \"stubs\": [";
            for (std::size_t j = 0; j < a.stubs_mm.size(); ++j) {
                if (j) os << ", ";
                const auto& [pin, mm] = a.stubs_mm[j];
                os << "{\"pin\": " << json_escape(pin) << ", \"mm\": " << json_double(mm) << "}";
            }
            os << "], \"delays\": [";
            for (std::size_t j = 0; j < a.delays.size(); ++j) {
                if (j) os << ", ";
                const auto& d = a.delays[j];
                os << "{\"from\": " << json_escape(d.from) << ", \"to\": " << json_escape(d.to)
                   << ", \"ps\": " << json_double(d.ps) << "}";
            }
            os << "]}";
        }
        os << "\n  ],\n";
    }
    if (!report.sense_tap_audit.empty()) {
        os << "  \"sense_tap_audit\": " << format_sense_tap_audit_json(report.sense_tap_audit) << ",\n";
    }
    if (!report.bypass_trials.empty()) {
        os << "  \"bypass_trials\": " << format_bypass_trials_json(report.bypass_trials) << ",\n";
    }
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
        os << "      \"stopped_early\": " << (s.stopped_early ? "true" : "false") << ",\n";
        if (!s.time_limit_phase.empty()) {
            os << "      \"time_limit_phase\": " << json_escape(s.time_limit_phase) << ",\n";
        }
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
        os << "      \"error\": " << json_escape(s.error);
        if (s.partial) os << ",\n      \"partial\": true";
        const auto list = [&](const char* key, const auto& items, auto&& write) {
            if (items.empty()) return;
            os << ",\n      \"" << key << "\": [";
            for (std::size_t j = 0; j < items.size(); ++j) {
                os << (j ? ",\n        {" : "\n        {");
                write(items[j]);
                os << "}";
            }
            os << "\n      ]";
        };
        if (!s.shortfalls.empty()) {
            os << ",\n      \"width_reductions\": " << std::count_if(s.shortfalls.begin(), s.shortfalls.end(),
                [](const TrackShortfall& t) { return t.kind == "width"; });
            os << ",\n      \"shortfalls\": " << detail::track_shortfalls_json(s.shortfalls);
        }
        list("pairs", s.pairs, [&](const StagePair& p) {
            os << "\"name\": " << json_escape(p.name) << ", \"net_p\": " << json_escape(p.net_p) << ", \"net_n\": "
               << json_escape(p.net_n) << ", \"ok\": " << (p.ok ? "true" : "false") << ", \"reason\": "
               << json_escape(p.reason);
            if (!p.length_by_width_layer.empty()) {
                os << ", \"length_by_width_layer\": [";
                for (std::size_t k = 0; k < p.length_by_width_layer.size(); ++k) {
                    const auto& wl = p.length_by_width_layer[k];
                    os << (k ? ", " : "") << "{\"layer\": " << json_escape(wl.layer)
                       << ", \"width_um\": " << json_double(wl.width_um)
                       << ", \"leg_p_length_mm\": " << json_double(wl.leg_p_length_mm)
                       << ", \"leg_n_length_mm\": " << json_double(wl.leg_n_length_mm)
                       << ", \"total_length_mm\": " << json_double(wl.total_length_mm)
                       << ", \"narrow\": " << (wl.narrow ? "true" : "false") << "}";
                }
                os << "]";
            }
        });
        list("violations", s.violations, [&](const StageViolation& v) {
            os << "\"type\": " << json_escape(v.type) << ", \"net\": " << json_escape(v.net) << ", \"other\": "
               << json_escape(v.other) << ", \"layer\": " << json_escape(v.layer) << ", \"x_mm\": "
               << json_double(v.where.x / 1000.0) << ", \"y_mm\": " << json_double(v.where.y / 1000.0);
        });
        os << "\n";
        os << "    }" << (i + 1 < report.stages.size() ? ",\n" : "\n");
    }
    os << (report.stages.empty() ? "]" : "  ]");
    if (report.result.pad_vias.enabled) {
        os << ",\n  \"pad_vias\": " << format_pad_via_array_json(report.result.pad_vias);
    }
    os << "\n}\n";
    return os.str();
}

bool parse_diff_channel_specs_json(std::string_view json_text,
                                   std::vector<DiffChannelSpec>& out_channels,
                                   std::vector<std::string>& out_errors) {
    out_channels.clear();
    out_errors.clear();
    std::vector<PlanValidationError> val_errors;
    JsonValue root;
    JsonParser parser(json_text);
    if (!parser.parse(root, val_errors)) {
        for (const auto& e : val_errors) out_errors.push_back(e.format());
        return false;
    }
    if (root.kind != JsonValue::Kind::Object) {
        out_errors.push_back("$: expected a JSON object");
        return false;
    }
    auto find_key = [](const JsonValue& obj, std::string_view key) -> const JsonValue* {
        for (std::size_t i = 0; i < obj.obj_keys.size(); ++i) {
            if (obj.obj_keys[i] == key) return &obj.obj_vals[i];
        }
        return nullptr;
    };
    if (find_key(root, "stages") || find_key(root, "kind")) {
        const auto parsed = parse_routing_plan_json(json_text);
        if (!parsed.ok) {
            for (const auto& e : parsed.errors) out_errors.push_back(e.format());
            return false;
        }
        out_channels = parsed.plan.channels;
        return true;
    }
    if (const JsonValue* chs = find_key(root, "channels")) {
        for (std::size_t i = 0; i < root.obj_keys.size(); ++i) {
            const auto& k = root.obj_keys[i];
            const auto& v = root.obj_vals[i];
            if (k == "schema_version") {
                int sv = 0;
                if (read_int(v, "schema_version", sv, val_errors) && sv != kDiffChannelReportSchemaVersion) {
                    push_err(val_errors, "schema_version",
                             "unsupported schema_version " + std::to_string(sv), &v);
                }
            } else if (k == "channels") {
                parse_channels(*chs, out_channels, val_errors);
            } else {
                push_unknown_key(val_errors, k, v, "top-level key", k, {"schema_version", "channels"});
            }
        }
    } else {
        auto& single = out_channels.emplace_back();
        parse_diff_channel_object(root, "$", single, val_errors);
    }
    if (val_errors.empty()) validate_channels(out_channels, val_errors);
    if (!val_errors.empty()) {
        for (const auto& e : val_errors) out_errors.push_back(e.format());
        out_channels.clear();
        return false;
    }
    return true;
}

bool parse_decoupling_loops_json(std::string_view json_text, std::vector<DecouplingLoopSpec>& out_loops,
                                 std::vector<std::string>& out_errors) {
    out_loops.clear();
    out_errors.clear();
    std::vector<PlanValidationError> errors;
    RoutingPlan plan;
    JsonValue root;
    JsonParser parser(json_text);
    if (parser.parse(root, errors)) {
        const auto has = [&](const char* key) {
            return std::find(root.obj_keys.begin(), root.obj_keys.end(), key) != root.obj_keys.end();
        };
        if (has("stages") || has("kind")) {
            auto parsed = parse_routing_plan_json(json_text);
            errors = std::move(parsed.errors);
            plan.decoupling_loops = std::move(parsed.plan.decoupling_loops);
        } else if (!has("schema_version") || !has("decoupling_loops")) {
            push_err(errors, "$", "expected an object with schema_version and decoupling_loops", &root);
        } else {
            for (std::size_t i = 0; i < root.obj_keys.size(); ++i) {
                const auto& key = root.obj_keys[i];
                const auto& value = root.obj_vals[i];
                int version = 0;
                if (key == "decoupling_loops") {
                    parse_decoupling_loops(value, plan, errors);
                } else if (key != "schema_version") {
                    push_unknown_key(errors, key, value, "top-level key", key, {"schema_version", "decoupling_loops"});
                } else if (read_int(value, key, version, errors) && version != 1) {
                    push_err(errors, key, "unsupported schema_version " + std::to_string(version), &value);
                }
            }
            if (errors.empty()) validate_sense_taps(plan, errors);
        }
    }
    for (const auto& e : errors) out_errors.push_back(e.format());
    if (errors.empty()) out_loops = std::move(plan.decoupling_loops);
    return errors.empty();
}

}  // namespace kr
