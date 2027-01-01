// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::detail {

inline bool is_ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// ---------------------------------------------------------------------------
// Strict RFC-8259 JSON parser (rejects NaN/Inf, duplicate keys, trailing data)
// ---------------------------------------------------------------------------

struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool bool_val = false;
    double num_val = 0.0;
    bool is_int = false;
    long long int_val = 0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::map<std::string, JsonValue> obj_val;
    std::size_t byte_start = 0;
    std::size_t byte_end = 0;
};

class StrictJsonParser {
public:
    explicit StrictJsonParser(std::string_view text) : text_(text) {}

    bool parse(JsonValue& out, std::string& error) {
        skip_ws();
        if (!parse_value(out, 0, error)) return false;
        skip_ws();
        if (pos_ != text_.size()) {
            error = "unexpected trailing characters at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxDepth = 64;
    std::string_view text_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < text_.size() && is_ascii_space(text_[pos_])) ++pos_;
    }

    bool parse_value(JsonValue& out, int depth, std::string& error) {
        if (!parse_token(out, depth, error)) return false;
        out.byte_end = pos_;
        return true;
    }

    bool parse_token(JsonValue& out, int depth, std::string& error) {
        if (depth > kMaxDepth) {
            error = "JSON nesting depth exceeded";
            return false;
        }
        skip_ws();
        if (pos_ >= text_.size()) {
            error = "unexpected end of JSON input";
            return false;
        }
        out.byte_start = pos_;
        const char c = text_[pos_];
        if (c == '{') return parse_object(out, depth + 1, error);
        if (c == '[') return parse_array(out, depth + 1, error);
        if (c == '"') {
            out.kind = JsonValue::Kind::String;
            return parse_string(out.str_val, error);
        }
        if (c == 't' && text_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.kind = JsonValue::Kind::Bool;
            out.bool_val = true;
            return true;
        }
        if (c == 'f' && text_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.kind = JsonValue::Kind::Bool;
            out.bool_val = false;
            return true;
        }
        if (c == 'n' && text_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.kind = JsonValue::Kind::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(out, error);
        }
        error = std::string("invalid JSON token starting with '") + c + "' at byte " + std::to_string(pos_);
        return false;
    }

    bool parse_object(JsonValue& out, int depth, std::string& error) {
        out.kind = JsonValue::Kind::Object;
        out.obj_val.clear();
        ++pos_;  // '{'
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                error = "expected string key in JSON object at byte " + std::to_string(pos_);
                return false;
            }
            std::string key;
            if (!parse_string(key, error)) return false;
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                error = "expected ':' after JSON key '" + key + "'";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, depth, error)) return false;
            auto [it, inserted] = out.obj_val.emplace(std::move(key), std::move(val));
            if (!inserted) {
                error = "duplicate JSON key '" + it->first + "'";
                return false;
            }
            skip_ws();
            if (pos_ >= text_.size()) {
                error = "unterminated JSON object";
                return false;
            }
            if (text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (text_[pos_] != ',') {
                error = "expected ',' or '}' in JSON object at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    bool parse_array(JsonValue& out, int depth, std::string& error) {
        out.kind = JsonValue::Kind::Array;
        out.arr_val.clear();
        ++pos_;  // '['
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            JsonValue elem;
            if (!parse_value(elem, depth, error)) return false;
            out.arr_val.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= text_.size()) {
                error = "unterminated JSON array";
                return false;
            }
            if (text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (text_[pos_] != ',') {
                error = "expected ',' or ']' in JSON array at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    static bool decode_hex4(std::string_view sv, std::uint32_t& out) {
        if (sv.size() != 4) return false;
        std::uint32_t v = 0;
        for (char c : sv) {
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(10 + c - 'A');
            else return false;
        }
        out = v;
        return true;
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parse_string(std::string& out, std::string& error) {
        out.clear();
        ++pos_;  // '"'
        while (pos_ < text_.size()) {
            const unsigned char uc = static_cast<unsigned char>(text_[pos_++]);
            if (uc == '"') return true;
            if (uc < 0x20u) {
                error = "unescaped control character in JSON string";
                return false;
            }
            if (uc != '\\') {
                out.push_back(static_cast<char>(uc));
                continue;
            }
            if (pos_ >= text_.size()) {
                error = "unterminated escape in JSON string";
                return false;
            }
            const char e = text_[pos_++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > text_.size()) {
                        error = "truncated \\u escape in JSON string";
                        return false;
                    }
                    std::uint32_t cp = 0;
                    if (!decode_hex4(text_.substr(pos_, 4), cp)) {
                        error = "invalid hex digits in \\u escape";
                        return false;
                    }
                    pos_ += 4;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 6 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                            error = "unpaired high surrogate in JSON string";
                            return false;
                        }
                        std::uint32_t low = 0;
                        if (!decode_hex4(text_.substr(pos_ + 2, 4), low) || low < 0xDC00u || low > 0xDFFFu) {
                            error = "invalid low surrogate in JSON string";
                            return false;
                        }
                        pos_ += 6;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        error = "unpaired low surrogate in JSON string";
                        return false;
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    error = std::string("invalid JSON escape '\\") + e + "'";
                    return false;
            }
        }
        error = "unterminated JSON string";
        return false;
    }

    bool parse_number(JsonValue& out, std::string& error) {
        const std::size_t start = pos_;
        if (text_[pos_] == '-') ++pos_;
        if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
            error = "invalid JSON number at byte " + std::to_string(start);
            return false;
        }
        if (text_[pos_] == '0') {
            ++pos_;
            if (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
                error = "leading zero in JSON number at byte " + std::to_string(start);
                return false;
            }
        } else {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        bool has_frac_or_exp = false;
        if (pos_ < text_.size() && text_[pos_] == '.') {
            has_frac_or_exp = true;
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                error = "expected fractional digits in JSON number at byte " + std::to_string(start);
                return false;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            has_frac_or_exp = true;
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                error = "expected exponent digits in JSON number at byte " + std::to_string(start);
                return false;
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }

        const std::string_view token = text_.substr(start, pos_ - start);
        double val = 0.0;
        const auto res = kr::from_chars_double(token.data(), token.data() + token.size(), val);
        if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || !std::isfinite(val)) {
            error = "non-finite or out-of-range JSON number '" + std::string(token) + "'";
            return false;
        }
        out.kind = JsonValue::Kind::Number;
        out.num_val = (val == 0.0) ? 0.0 : val;
        out.is_int = false;
        out.int_val = 0;
        if (!has_frac_or_exp) {
            long long iv = 0;
            const auto ires = std::from_chars(token.data(), token.data() + token.size(), iv);
            if (ires.ec == std::errc{} && ires.ptr == token.data() + token.size()) {
                out.is_int = true;
                out.int_val = iv;
            }
        }
        return true;
    }
};

}  // namespace kr::detail
