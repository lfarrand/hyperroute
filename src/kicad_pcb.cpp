// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad_pcb.hpp"
#include "kr/hr_format.hpp"
#include "kr/kicad11_schema_preserve.hpp"
#include "native_records.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>

#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/placement_rules.hpp"
#include "kr/layout_checks.hpp"
#include "kr/via_spans.hpp"

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kConnectTolUm = 1.0;
constexpr double kEpsUm = 1e-6;
constexpr int kMaxDepth = 512;
const std::string kEmptyString;

bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && is_ws(s[a])) ++a;
    std::size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

std::string format_clean_double(double v, int decimals = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

std::string format_mm(double um) { return format_clean_double(um / 1000.0, 6); }
std::string format_um(double um) { return format_clean_double(um, 3); }

std::uint64_t mix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

std::string deterministic_uuid(std::string_view seed) {
    std::uint64_t h1 = 0x243f6a8885a308d3ULL;
    std::uint64_t h2 = 0x13198a2e03707344ULL;
    for (unsigned char c : seed) {
        h1 = mix64(h1 ^ static_cast<std::uint64_t>(c));
        h2 = mix64(h2 ^ (static_cast<std::uint64_t>(c) << 8) ^ h1);
    }
    // RFC-4122 version 4 / variant 1 bit pattern, deterministic from seed.
    h1 = (h1 & 0xffffffffffff0fffULL) | 0x0000000000004000ULL;
    h2 = (h2 & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                  static_cast<unsigned>((h1 >> 32) & 0xffffffffU),
                  static_cast<unsigned>((h1 >> 16) & 0xffffU),
                  static_cast<unsigned>(h1 & 0xffffU),
                  static_cast<unsigned>((h2 >> 48) & 0xffffU),
                  static_cast<unsigned long long>(h2 & 0xffffffffffffULL));
    return std::string(buf);
}

// Compact portable SHA-1 for RFC-4122 UUIDv5 (deterministic across all platforms).
std::array<std::uint8_t, 20> sha1_digest(const std::uint8_t* data, std::size_t len) {
    auto rotl32 = [](std::uint32_t v, unsigned s) -> std::uint32_t { return (v << s) | (v >> (32u - s)); };
    std::uint32_t h0 = 0x67452301U;
    std::uint32_t h1 = 0xEFCDAB89U;
    std::uint32_t h2 = 0x98BADCFEU;
    std::uint32_t h3 = 0x10325476U;
    std::uint32_t h4 = 0xC3D2E1F0U;

    const std::uint64_t bit_len = static_cast<std::uint64_t>(len) * 8ULL;
    std::vector<std::uint8_t> msg(data, data + len);
    msg.push_back(0x80);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));

    std::uint32_t w[80];
    for (std::size_t off = 0; off < msg.size(); off += 64u) {
        for (int i = 0; i < 16; ++i) {
            const std::size_t b = off + static_cast<std::size_t>(i) * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[b]) << 24) |
                   (static_cast<std::uint32_t>(msg[b + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[b + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[b + 3]);
        }
        for (int i = 16; i < 80; ++i) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const std::uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = tmp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }
    std::array<std::uint8_t, 20> digest{};
    const std::uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        digest[static_cast<std::size_t>(i) * 4u + 0u] = static_cast<std::uint8_t>((hs[i] >> 24) & 0xFFu);
        digest[static_cast<std::size_t>(i) * 4u + 1u] = static_cast<std::uint8_t>((hs[i] >> 16) & 0xFFu);
        digest[static_cast<std::size_t>(i) * 4u + 2u] = static_cast<std::uint8_t>((hs[i] >> 8) & 0xFFu);
        digest[static_cast<std::size_t>(i) * 4u + 3u] = static_cast<std::uint8_t>(hs[i] & 0xFFu);
    }
    return digest;
}

std::string uuid_v5_from_name(std::string_view name) {
    // Fixed HyperRoute zone namespace UUID: 6ba7b810-9dad-11d1-80b4-00c04fd430c8 (DNS namespace)
    static constexpr std::uint8_t kNs[16] = {
        0x6b, 0xa7, 0xb8, 0x10, 0x9d, 0xad, 0x11, 0xd1,
        0x80, 0xb4, 0x00, 0xc0, 0x4f, 0xd4, 0x30, 0xc8,
    };
    std::vector<std::uint8_t> buf;
    buf.reserve(16 + name.size());
    buf.insert(buf.end(), std::begin(kNs), std::end(kNs));
    for (char c : name) buf.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(c)));
    auto d = sha1_digest(buf.data(), buf.size());
    d[6] = static_cast<std::uint8_t>((d[6] & 0x0Fu) | 0x50u);  // version 5
    d[8] = static_cast<std::uint8_t>((d[8] & 0x3Fu) | 0x80u);  // RFC-4122 variant 1
    char out[40];
    std::snprintf(out, sizeof(out),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                  d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
    return std::string(out);
}

// KiCad board-frame rotation (+X right, +Y down, positive angle is CCW on screen: +X -> -Y).
Vec2 kicad_rotate_point(Vec2 p, double deg) {
    double rem = std::fmod(deg, 360.0);
    if (rem < 0.0) rem += 360.0;
    auto near_deg = [&](double target) { return std::abs(rem - target) < 1e-9 || std::abs(rem - (target + 360.0)) < 1e-9; };
    if (near_deg(0.0)) return p;
    if (near_deg(90.0)) return {p.y, -p.x};
    if (near_deg(180.0)) return {-p.x, -p.y};
    if (near_deg(270.0)) return {-p.y, p.x};
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

// ---------------------------------------------------------------------------
// KiCad S-expression reader with exact byte spans
// ---------------------------------------------------------------------------

class KiCadSExprReader {
public:
    explicit KiCadSExprReader(std::string_view text)
        : text_(text), record_limit_(kicad_record_limit(text.size())), nodes_left_(record_limit_) {}

    KiCadSExpr single_atom(int& line) {
        if (text_.empty() || text_.front() == '#') throw HrError("hr.atom: expected token");
        line_ = line;
        auto atom = read_atom();
        if (pos_ != text_.size()) throw HrError("hr.atom: invalid token boundary");
        line = line_;
        return atom;
    }

    void reject_nul() const {
        if (const std::size_t nul = text_.find('\0'); nul != std::string_view::npos) {
            int ln = 1;
            for (std::size_t i = 0; i < nul; ++i) {
                if (text_[i] == '\n') ++ln;
            }
            throw ParseError("unexpected NUL byte in KiCad S-expression", ln);
        }
    }

    KiCadSExpr read_one(bool for_export = false) {
        for_export_ = for_export;
        reject_nul();
        skip_ws_and_comments();
        if (pos_ >= text_.size()) throw ParseError("empty KiCad S-expression input", line_);
        if (text_[pos_] != '(') throw ParseError("expected '(' at start of KiCad S-expression", line_);
        KiCadSExpr root = read_list();
        skip_ws_and_comments();
        if (pos_ < text_.size()) throw ParseError("unexpected trailing data after KiCad S-expression", line_);
        return root;
    }

    std::vector<KiCadSExpr> read_many() {
        reject_nul();
        std::vector<KiCadSExpr> out;
        for (;;) {
            skip_ws_and_comments();
            if (pos_ >= text_.size()) break;
            if (text_[pos_] != '(') throw ParseError("expected '(' at top level", line_);
            out.push_back(read_list());
        }
        return out;
    }

private:
    std::string_view text_;
    bool for_export_ = false;
    std::size_t pos_ = 0;
    int line_ = 1;
    int depth_ = 0;
    std::size_t record_limit_;
    std::size_t nodes_left_;

    void skip_ws_and_comments() {
        while (pos_ < text_.size()) {
            char c = text_[pos_];
            if (is_ws(c)) {
                if (for_export_ && (c == '\f' || c == '\v'))
                    throw ParseError("invalid control character in KiCad export", line_);
                if (c == '\n') ++line_;
                ++pos_;
            } else if (c == '#') {
                // KiCad 10 starts a comment at the first nonblank character
                // of a line. Only LF starts a new line.
                if (for_export_ && pos_) {
                    const auto before = text_.find_last_not_of(" \t\r", pos_ - 1);
                    if (before != std::string_view::npos && text_[before] != '\n') break;
                }
                while (pos_ < text_.size() && text_[pos_] != '\n') ++pos_;
            } else {
                break;
            }
        }
    }

    KiCadSExpr read_list() {
        if (++depth_ > kMaxDepth) throw ParseError("KiCad S-expression nesting too deep", line_);
        KiCadSExpr node;
        node.is_list = true;
        node.line = line_;
        node.byte_start = pos_;
        ++pos_;  // consume '('
        for (;;) {
            skip_ws_and_comments();
            if (pos_ >= text_.size()) {
                throw ParseError("unterminated list opened on line " + std::to_string(node.line), line_);
            }
            char c = text_[pos_];
            if (c == ')') {
                ++pos_;
                node.byte_end = pos_;
                --depth_;
                return node;
            }
            if (!nodes_left_) {
                throw ParseError("input.limit: more than " + std::to_string(record_limit_) +
                                     " records in a KiCad file of " + std::to_string(text_.size()) + " bytes",
                                 line_);
            }
            --nodes_left_;
            if (c == '(') {
                node.items.push_back(read_list());
            } else {
                node.items.push_back(read_atom());
            }
        }
    }

    KiCadSExpr read_atom() {
        KiCadSExpr node;
        node.line = line_;
        node.byte_start = pos_;
        if (text_[pos_] == '"') {
            node.quoted = true;
            ++pos_;
            std::string val;
            while (pos_ < text_.size() && text_[pos_] != '"') {
                char c = text_[pos_++];
                if (for_export_ && (c == '\n' || c == '\r' ||
                    (c == '\\' && pos_ < text_.size() && (text_[pos_] == '\n' || text_[pos_] == '\r'))))
                    throw ParseError("line end in quoted KiCad string", line_);
                if (c == '\\') {
                    if (pos_ >= text_.size()) throw ParseError("unterminated escape sequence", line_);
                    char e = text_[pos_++];
                    switch (e) {
                        case '"': val.push_back('"'); break;
                        case '\\': val.push_back('\\'); break;
                        case 'n': val.push_back('\n'); break;
                        case 'r': val.push_back('\r'); break;
                        case 't': val.push_back('\t'); break;
                        default: val.push_back(e); break;
                    }
                } else {
                    if (c == '\n') ++line_;
                    val.push_back(c);
                }
            }
            if (pos_ >= text_.size()) throw ParseError("unterminated quoted string", node.line);
            ++pos_;  // consume closing '"'
            node.byte_end = pos_;
            node.atom = std::move(val);
            return node;
        }
        std::size_t start = pos_;
        while (pos_ < text_.size() && !is_ws(text_[pos_]) && text_[pos_] != '(' && text_[pos_] != ')') {
            if (for_export_) {
                // A bar delimits embedded data in recent board formats.
                if (text_[pos_] == '|') {
                    if (pos_ == start) ++pos_;
                    break;
                }
                if (text_[pos_] == '"' || static_cast<unsigned char>(text_[pos_]) < 32 || text_[pos_] == '\x7f')
                    throw ParseError("invalid character in unquoted KiCad atom", line_);
            }
            ++pos_;
        }
        node.byte_end = pos_;
        node.atom = std::string(text_.substr(start, pos_ - start));
        return node;
    }
};

// ---------------------------------------------------------------------------
// Minimal self-contained JSON parser for .kicad_pro
// ---------------------------------------------------------------------------

struct JsonVal {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;
    int line = 0;

    const JsonVal* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    bool as_double(double& out) const {
        if (type != Type::Number) return false;
        out = nval;
        return true;
    }
    bool as_bool(bool& out) const {
        if (type != Type::Bool) return false;
        out = bval;
        return true;
    }
    bool as_string(std::string& out) const {
        if (type != Type::String) return false;
        out = sval;
        return true;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view text) : text_(text) {}

    JsonVal parse() {
        skip_ws();
        JsonVal v = read_value();
        skip_ws();
        if (pos_ < text_.size()) throw ParseError("unexpected trailing data in JSON", line_);
        return v;
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
    int line_ = 1;
    int depth_ = 0;

    void skip_ws() {
        while (pos_ < text_.size() && is_ws(text_[pos_])) {
            if (text_[pos_] == '\n') ++line_;
            ++pos_;
        }
    }

    JsonVal read_value() {
        skip_ws();
        if (pos_ >= text_.size()) throw ParseError("unexpected end of JSON", line_);
        if (++depth_ > kMaxDepth) throw ParseError("JSON nesting too deep", line_);
        struct Guard {
            int& d;
            ~Guard() { --d; }
        } guard{depth_};

        char c = text_[pos_];
        if (c == '{') return read_object();
        if (c == '[') return read_array();
        if (c == '"') {
            JsonVal v;
            v.type = JsonVal::Type::String;
            v.sval = read_string();
            return v;
        }
        if (c == 't' && text_.substr(pos_, 4) == "true") {
            pos_ += 4;
            JsonVal v;
            v.type = JsonVal::Type::Bool;
            v.bval = true;
            return v;
        }
        if (c == 'f' && text_.substr(pos_, 5) == "false") {
            pos_ += 5;
            JsonVal v;
            v.type = JsonVal::Type::Bool;
            v.bval = false;
            return v;
        }
        if (c == 'n' && text_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JsonVal{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) return read_number();
        throw ParseError(std::string("unexpected token in JSON: '") + c + "'", line_);
    }

    static void append_utf8(std::string& out, std::uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    std::uint32_t read_hex4() {
        if (pos_ + 4 > text_.size()) throw ParseError("truncated \\uXXXX escape in JSON", line_);
        std::uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = text_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<std::uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') val |= static_cast<std::uint32_t>(10 + c - 'A');
            else throw ParseError("invalid hex digit in \\uXXXX escape", line_);
        }
        return val;
    }

    std::string read_string() {
        ++pos_;  // '"'
        std::string out;
        while (pos_ < text_.size() && text_[pos_] != '"') {
            char c = text_[pos_++];
            if (c == '\\') {
                if (pos_ >= text_.size()) throw ParseError("unterminated JSON string escape", line_);
                char e = text_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': append_utf8(out, read_hex4()); break;
                    default: throw ParseError("unknown JSON escape", line_);
                }
            } else {
                if (c == '\n') ++line_;
                out.push_back(c);
            }
        }
        if (pos_ >= text_.size()) throw ParseError("unterminated JSON string", line_);
        ++pos_;  // '"'
        return out;
    }

    JsonVal read_number() {
        std::size_t start = pos_;
        if (text_[pos_] == '-') ++pos_;
        while (pos_ < text_.size() &&
               (std::isdigit(static_cast<unsigned char>(text_[pos_])) || text_[pos_] == '.' ||
                text_[pos_] == 'e' || text_[pos_] == 'E' || text_[pos_] == '+' || text_[pos_] == '-')) {
            ++pos_;
        }
        double v = 0.0;
        if (!parse_number(text_.substr(start, pos_ - start), v)) {
            throw ParseError("invalid JSON number", line_);
        }
        JsonVal j;
        j.type = JsonVal::Type::Number;
        j.line = line_;
        j.nval = v;
        return j;
    }

    JsonVal read_array() {
        ++pos_;  // '['
        JsonVal j;
        j.type = JsonVal::Type::Array;
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return j;
        }
        for (;;) {
            j.arr.push_back(read_value());
            skip_ws();
            if (pos_ >= text_.size()) throw ParseError("unterminated JSON array", line_);
            if (text_[pos_] == ']') {
                ++pos_;
                return j;
            }
            if (text_[pos_] != ',') throw ParseError("expected ',' or ']' in JSON array", line_);
            ++pos_;
        }
    }

    JsonVal read_object() {
        ++pos_;  // '{'
        JsonVal j;
        j.type = JsonVal::Type::Object;
        j.line = line_;
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return j;
        }
        for (;;) {
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                throw ParseError("expected string key in JSON object", line_);
            }
            std::string key = read_string();
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                throw ParseError("expected ':' after JSON object key", line_);
            }
            ++pos_;
            j.obj[std::move(key)] = read_value();
            skip_ws();
            if (pos_ >= text_.size()) throw ParseError("unterminated JSON object", line_);
            if (text_[pos_] == '}') {
                ++pos_;
                return j;
            }
            if (text_[pos_] != ',') throw ParseError("expected ',' or '}' in JSON object", line_);
            ++pos_;
        }
    }
};

// ---------------------------------------------------------------------------
// Parsing helpers for KiCad PCB & DRU
// ---------------------------------------------------------------------------

bool parse_yes_no(const std::string& s, bool& out) {
    if (s == "yes" || s == "true") {
        out = true;
        return true;
    }
    if (s == "no" || s == "false") {
        out = false;
        return true;
    }
    return false;
}

bool parse_dru_length_um(std::string_view raw, double& out_um) {
    std::string s = trim_ascii(raw);
    if (s.empty()) return false;
    std::string lower = to_lower_ascii(s);
    struct UnitSuffix {
        const char* suffix;
        double scale;
    };
    static constexpr UnitSuffix kUnits[] = {
        {"mm", 1000.0}, {"um", 1.0}, {"cm", 10000.0}, {"mil", 25.4}, {"th", 25.4}, {"in", 25400.0},
    };
    for (const auto& u : kUnits) {
        std::string_view suf(u.suffix);
        if (lower.size() > suf.size() && lower.substr(lower.size() - suf.size()) == suf) {
            double v = 0.0;
            if (!parse_number(std::string_view(s).substr(0, s.size() - suf.size()), v)) return false;
            out_um = v * u.scale;
            return true;
        }
    }
    double v = 0.0;
    if (!parse_number(s, v)) return false;
    out_um = v * 1000.0;  // KiCad bare numbers are mm
    return true;
}

bool parse_dru_time_ps(std::string_view raw, double& out_ps) {
    std::string s = trim_ascii(raw);
    if (s.empty()) return false;
    std::string lower = to_lower_ascii(s);
    struct UnitSuffix {
        const char* suffix;
        double scale;
    };
    static constexpr UnitSuffix kUnits[] = {
        {"fs", 0.001}, {"ps", 1.0}, {"ns", 1000.0}, {"us", 1e6}, {"ms", 1e9}, {"s", 1e12},
    };
    for (const auto& u : kUnits) {
        std::string_view suf(u.suffix);
        if (lower.size() > suf.size() && lower.substr(lower.size() - suf.size()) == suf) {
            double v = 0.0;
            if (!parse_number(std::string_view(s).substr(0, s.size() - suf.size()), v)) return false;
            out_ps = v * u.scale;
            return true;
        }
    }
    return false;
}

bool ends_with(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}

bool starts_with(std::string_view s, std::string_view pre) {
    return s.size() >= pre.size() && s.substr(0, pre.size()) == pre;
}

KiCadLayerKind layer_kind_from_raw(std::string_view raw_type) {
    if (raw_type == "signal") return KiCadLayerKind::Signal;
    if (raw_type == "power") return KiCadLayerKind::Power;
    if (raw_type == "mixed") return KiCadLayerKind::Mixed;
    if (raw_type == "jumper") return KiCadLayerKind::Jumper;
    return KiCadLayerKind::User;
}

bool is_copper_layer_wildcard(std::string_view name) {
    return name == "F&B.Cu" || name.find('*') != std::string_view::npos ||
           name.find('?') != std::string_view::npos;
}

std::vector<std::string> expand_pad_copper_layers(const KiCadSExpr* layers_node,
                                                  const std::vector<std::string>& board_copper) {
    std::vector<std::string> out;
    if (!layers_node) return out;
    auto add_unique = [&](const std::string& l) {
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    auto is_board_copper = [&](std::string_view name) {
        return std::find(board_copper.begin(), board_copper.end(), name) != board_copper.end();
    };
    for (std::size_t i = 1; i < layers_node->size(); ++i) {
        if (layers_node->items[i].is_list) continue;
        const std::string& tok = layers_node->items[i].atom;
        if (tok == "*.Cu") {
            for (const auto& c : board_copper) add_unique(c);
        } else if (tok == "F&B.Cu") {
            if (is_board_copper("F.Cu")) add_unique("F.Cu");
            if (is_board_copper("B.Cu")) add_unique("B.Cu");
        } else if (tok == "*In.Cu") {  // KiCad's name for the inner copper layers
            for (const auto& c : board_copper) {
                if (c != "F.Cu" && c != "B.Cu") add_unique(c);
            }
        } else if (tok.find('*') != std::string::npos || tok.find('?') != std::string::npos) {
            for (const auto& c : board_copper) {
                if (glob_match(tok, c)) add_unique(c);
            }
        } else if (is_board_copper(tok) || ends_with(tok, ".Cu")) {
            add_unique(tok);
        }
    }
    return out;
}

std::vector<std::string> expand_via_span(const std::string& start_layer, const std::string& end_layer,
                                         const std::vector<std::string>& board_copper) {
    std::vector<std::string> span;
    auto it_a = std::find(board_copper.begin(), board_copper.end(), start_layer);
    auto it_b = std::find(board_copper.begin(), board_copper.end(), end_layer);
    if (it_a != board_copper.end() && it_b != board_copper.end()) {
        std::size_t ia = static_cast<std::size_t>(it_a - board_copper.begin());
        std::size_t ib = static_cast<std::size_t>(it_b - board_copper.begin());
        if (ia > ib) std::swap(ia, ib);
        for (std::size_t i = ia; i <= ib; ++i) span.push_back(board_copper[i]);
    } else {
        if (!start_layer.empty()) span.push_back(start_layer);
        if (!end_layer.empty() && end_layer != start_layer) span.push_back(end_layer);
    }
    return span;
}

std::string read_uuid_from_node(const KiCadSExpr& node) {
    if (const auto* u = node.find("uuid"); u && u->size() >= 2 && !u->items[1].is_list) {
        return u->items[1].atom;
    }
    if (const auto* t = node.find("tstamp"); t && t->size() >= 2 && !t->items[1].is_list) {
        return t->items[1].atom;
    }
    return {};
}

bool node_has_flag(const KiCadSExpr& node, std::string_view key) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        if (!node.items[i].is_list && !node.items[i].quoted && node.items[i].atom == key) return true;
        if (node.items[i].is_list && node.items[i].head() == key) {
            if (node.items[i].size() == 1) return true;
            if (node.items[i].size() >= 2 && !node.items[i].items[1].is_list) {
                bool b = false;
                if (parse_yes_no(node.items[i].items[1].atom, b)) return b;
            }
        }
    }
    return false;
}

// Read (tenting front back) or (tenting (front yes) (back none)). A face without a yes or no
// value keeps its state.
void read_via_faces(const KiCadSExpr& node, ViaFeature& front, ViaFeature& back) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        const KiCadSExpr& face = node.items[i];
        bool on = true;
        if (face.is_list && (face.size() < 2 || face.items[1].is_list || !parse_yes_no(face.items[1].atom, on)))
            continue;
        const std::string& name = face.is_list ? face.head() : face.atom;
        if (name == "front") front = on ? ViaFeature::Yes : ViaFeature::No;
        else if (name == "back") back = on ? ViaFeature::Yes : ViaFeature::No;
    }
}

void read_via_flag(const KiCadSExpr& node, ViaFeature& flag) {
    bool on = true;
    if (node.size() >= 2 && (node.items[1].is_list || !parse_yes_no(node.items[1].atom, on))) return;
    flag = on ? ViaFeature::Yes : ViaFeature::No;
}

ViaProtection read_via_protection(const KiCadSExpr& item, const std::string& text, std::string& raw) {
    ViaProtection p;
    for (std::size_t i = 1; i < item.size(); ++i) {
        const KiCadSExpr& node = item.items[i];
        if (!node.is_list) continue;
        const std::string& key = node.head();
        if (key == "tenting") read_via_faces(node, p.tent_front, p.tent_back);
        else if (key == "covering") read_via_faces(node, p.cover_front, p.cover_back);
        else if (key == "plugging") read_via_faces(node, p.plug_front, p.plug_back);
        else if (key == "capping") read_via_flag(node, p.capped);
        else if (key == "filling") read_via_flag(node, p.filled);
        else continue;
        if (node.byte_end > node.byte_start && node.byte_end <= text.size()) {
            if (!raw.empty()) raw += ' ';
            raw += text.substr(node.byte_start, node.byte_end - node.byte_start);
        }
    }
    return p;
}

// First file version in which a via can take covering, plugging, capping and filling from the
// board. KiCad 10.0.9 tents both faces by default across all versions (4..20260206) and reads
// covering, plugging, capping and filling of an older unstated via as "no".
constexpr int kViaCoveringVersion = 20250228;

void read_board_via_defaults(const KiCadSExpr& setup, int version, ViaProtection& d) {
    // KiCad 10.0.9 applies (tenting ...) and (pcbplotparams (viasonmask ...)) in document order,
    // so the later entry wins for both faces.
    for (std::size_t i = 1; i < setup.size(); ++i) {
        const KiCadSExpr& child = setup.items[i];
        if (!child.is_list) continue;
        const std::string& key = child.head();
        if (key == "tenting") {
            d.tent_front = d.tent_back = ViaFeature::No;
            read_via_faces(child, d.tent_front, d.tent_back);
        } else if (key == "pcbplotparams") {
            if (const auto* vm = child.find("viasonmask"); vm && vm->size() >= 2 && !vm->items[1].is_list) {
                bool on_mask = false;
                if (parse_yes_no(vm->items[1].atom, on_mask)) {
                    d.tent_front = d.tent_back = on_mask ? ViaFeature::No : ViaFeature::Yes;
                }
            }
        } else if (version >= kViaCoveringVersion) {
            if (key == "covering") {
                d.cover_front = d.cover_back = ViaFeature::No;
                read_via_faces(child, d.cover_front, d.cover_back);
            } else if (key == "plugging") {
                d.plug_front = d.plug_back = ViaFeature::No;
                read_via_faces(child, d.plug_front, d.plug_back);
            } else if (key == "capping") {
                read_via_flag(child, d.capped);
            } else if (key == "filling") {
                read_via_flag(child, d.filled);
            }
        }
    }
}

// Finds a via by net, place and layer pair. A DSN export can move a coordinate by 0.5 um and the
// session rounds it again, so the tolerance is 1 um. The 1 um cell makes a 3x3 probe exact.
class ViaPlaceIndex {
public:
    void add(const KiCadVia& via) {
        if (std::isfinite(via.position_um.x) && std::isfinite(via.position_um.y))
            cells_[key(via, 0, 0)].push_back(&via);
    }
    const KiCadVia* find(const KiCadVia& via) const {
        if (cells_.empty() || !std::isfinite(via.position_um.x) || !std::isfinite(via.position_um.y)) return nullptr;
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                const auto it = cells_.find(key(via, dx, dy));
                if (it == cells_.end()) continue;
                for (const KiCadVia* c : it->second)
                    if (same_place(*c, via)) return c;
            }
        }
        return nullptr;
    }

private:
    using Key = std::tuple<std::string, double, double>;
    static Key key(const KiCadVia& via, int dx, int dy) {
        return {via.net_name, std::floor(via.position_um.x) + dx, std::floor(via.position_um.y) + dy};
    }
    static bool same_place(const KiCadVia& a, const KiCadVia& b) {
        constexpr double kTolUm = 1.0;
        return std::abs(a.position_um.x - b.position_um.x) <= kTolUm &&
               std::abs(a.position_um.y - b.position_um.y) <= kTolUm &&
               ((a.start_layer == b.start_layer && a.end_layer == b.end_layer) ||
                (a.start_layer == b.end_layer && a.end_layer == b.start_layer));
    }
    std::map<Key, std::vector<const KiCadVia*>> cells_;
};

bool node_is_locked(const KiCadSExpr& node) {
    return node_has_flag(node, "locked");
}

void resolve_net_ref(const KiCadSExpr* net_node, const KiCadSExpr* net_name_node,
                     const std::map<int, std::string>& id_to_name,
                     const std::map<std::string, int>& name_to_id,
                     int& out_id, std::string& out_name, bool& saw_named_only) {
    out_id = -1;
    out_name.clear();
    if (net_node && net_node->size() >= 2 && !net_node->items[1].is_list) {
        double num = 0.0;
        if (!net_node->items[1].quoted && parse_number(net_node->items[1].atom, num)) {
            out_id = static_cast<int>(std::llround(num));
            if (net_node->size() >= 3 && !net_node->items[2].is_list) {
                out_name = net_node->items[2].atom;
            } else {
                auto it = id_to_name.find(out_id);
                if (it != id_to_name.end()) out_name = it->second;
            }
        } else {
            // KiCad 10 named net reference: (net "NET_NAME")
            out_name = net_node->items[1].atom;
            saw_named_only = true;
            auto it = name_to_id.find(out_name);
            if (it != name_to_id.end()) out_id = it->second;
        }
    }
    if (out_name.empty() && net_name_node && net_name_node->size() >= 2 && !net_name_node->items[1].is_list) {
        out_name = net_name_node->items[1].atom;
    }
}

void detect_formatting(const std::string& raw, const KiCadSExpr& root,
                       std::string& newline, std::string& indent) {
    newline = (raw.find("\r\n") != std::string::npos) ? "\r\n" : "\n";
    indent = "\t";
    for (std::size_t i = 1; i < root.size(); ++i) {
        const std::size_t pos = root.items[i].byte_start;
        std::size_t line_start = raw.rfind('\n', pos);
        line_start = (line_start == std::string::npos) ? 0 : line_start + 1;
        if (pos > line_start) {
            std::string prefix = raw.substr(line_start, pos - line_start);
            bool all_ws = true;
            for (char c : prefix) {
                if (c != ' ' && c != '\t') {
                    all_ws = false;
                    break;
                }
            }
            if (all_ws && !prefix.empty()) {
                indent = prefix;
                break;
            }
        }
    }
}

std::string format_segment_sexpr(const KiCadSegment& seg, std::size_t emit_index,
                                 const std::string& ind, const std::string& nl,
                                 bool uses_named_nets, int net_id, const Vec2* mid = nullptr) {
    std::string uuid = seg.uuid;
    if (uuid.empty()) {
        std::ostringstream seed;
        if (mid) seed << "arc|" << format_mm(mid->x) << "," << format_mm(mid->y) << "|";
        seed << "seg|" << emit_index << "|" << seg.net_name << "|" << seg.layer << "|"
             << format_mm(seg.start_um.x) << "," << format_mm(seg.start_um.y) << "|"
             << format_mm(seg.end_um.x) << "," << format_mm(seg.end_um.y) << "|"
             << format_mm(seg.width_um);
        uuid = deterministic_uuid(seed.str());
    }
    std::string ind2 = ind + ind;
    std::ostringstream os;
    os << ind << (mid ? "(arc" : "(segment") << nl;
    os << ind2 << "(start " << format_mm(seg.start_um.x) << " " << format_mm(seg.start_um.y) << ")" << nl;
    if (mid) os << ind2 << "(mid " << format_mm(mid->x) << " " << format_mm(mid->y) << ")" << nl;
    os << ind2 << "(end " << format_mm(seg.end_um.x) << " " << format_mm(seg.end_um.y) << ")" << nl;
    os << ind2 << "(width " << format_mm(seg.width_um) << ")" << nl;
    os << ind2 << "(layer " << quote_kicad_string(seg.layer) << ")" << nl;
    if (seg.locked) os << ind2 << "(locked yes)" << nl;
    if (uses_named_nets) {
        os << ind2 << "(net " << quote_kicad_string(seg.net_name) << ")" << nl;
    } else {
        os << ind2 << "(net " << net_id << ")" << nl;
    }
    os << ind2 << "(uuid " << quote_kicad_string(uuid) << ")" << nl;
    os << ind << ")";
    return os.str();
}

std::string format_via_sexpr(const KiCadVia& via, std::size_t emit_index, const std::string& ind,
                             const std::string& nl, bool uses_named_nets, int net_id) {
    std::string uuid = via.uuid;
    if (uuid.empty()) {
        std::ostringstream seed;
        seed << "via|" << emit_index << "|" << via.net_name << "|" << via.start_layer << "|"
             << via.end_layer << "|" << format_mm(via.position_um.x) << ","
             << format_mm(via.position_um.y) << "|" << format_mm(via.size_um) << ":"
             << format_mm(via.drill_um);
        uuid = deterministic_uuid(seed.str());
    }
    std::string ind2 = ind + ind;
    std::ostringstream os;
    os << ind << "(via";
    if (via.via_type == "blind" || via.via_type == "buried") os << " blind";
    else if (via.via_type == "micro") os << " micro";
    os << nl;
    os << ind2 << "(at " << format_mm(via.position_um.x) << " " << format_mm(via.position_um.y) << ")" << nl;
    os << ind2 << "(size " << format_mm(via.size_um) << ")" << nl;
    os << ind2 << "(drill " << format_mm(via.drill_um) << ")" << nl;
    os << ind2 << "(layers " << quote_kicad_string(via.start_layer) << " "
       << quote_kicad_string(via.end_layer) << ")" << nl;
    if (via.remove_unused_layers) os << ind2 << "(remove_unused_layers yes)" << nl;
    if (via.keep_end_layers) os << ind2 << "(keep_end_layers yes)" << nl;
    if (!via.protection_raw.empty()) {
        os << ind2 << via.protection_raw << nl;
    } else {
        const ViaProtection& p = via.protection;
        const auto word = [](ViaFeature f) {
            return f == ViaFeature::Yes ? "yes" : f == ViaFeature::No ? "no" : "none";
        };
        const auto faces = [&](const char* key, ViaFeature front, ViaFeature back) {
            if (front == ViaFeature::FromBoard && back == ViaFeature::FromBoard) return;
            os << ind2 << "(" << key << " (front " << word(front) << ") (back " << word(back) << "))" << nl;
        };
        faces("tenting", p.tent_front, p.tent_back);
        faces("covering", p.cover_front, p.cover_back);
        faces("plugging", p.plug_front, p.plug_back);
        if (p.capped != ViaFeature::FromBoard) os << ind2 << "(capping " << word(p.capped) << ")" << nl;
        if (p.filled != ViaFeature::FromBoard) os << ind2 << "(filling " << word(p.filled) << ")" << nl;
    }
    if (!via.backdrill_start_layer.empty() && !via.backdrill_end_layer.empty()) {
        os << ind2 << "(backdrill";
        if (via.backdrill_size_um > 0.0) os << " (size " << format_mm(via.backdrill_size_um) << ")";
        os << " (layers " << quote_kicad_string(via.backdrill_start_layer) << " "
           << quote_kicad_string(via.backdrill_end_layer) << "))" << nl;
    }
    if (via.has_tertiary_drill()) {
        os << ind2 << "(tertiary_drill (size " << format_mm(via.tertiary_drill_size_um) << ") (layers "
           << quote_kicad_string(via.tertiary_drill_start_layer) << " "
           << quote_kicad_string(via.tertiary_drill_end_layer) << "))" << nl;
    }
    if (via.free) os << ind2 << "(free yes)" << nl;
    if (via.locked) os << ind2 << "(locked yes)" << nl;
    if (!via.padstack_raw.empty()) os << ind2 << via.padstack_raw << nl;
    if (uses_named_nets) {
        os << ind2 << "(net " << quote_kicad_string(via.net_name) << ")" << nl;
    } else {
        os << ind2 << "(net " << net_id << ")" << nl;
    }
    os << ind2 << "(uuid " << quote_kicad_string(uuid) << ")" << nl;
    os << ind << ")";
    return os.str();
}

std::string format_property_sexpr(const KiCadBoardProperty& prop, const std::string& ind) {
    return ind + "(property " + quote_kicad_string(prop.key) + " " + quote_kicad_string(prop.value) + ")";
}

// ---------------------------------------------------------------------------
// .kicad_dru condition expression evaluator (three-valued logic)
// ---------------------------------------------------------------------------

enum class Tri { False, True, Unknown };

Tri tri_not(Tri v) {
    if (v == Tri::True) return Tri::False;
    if (v == Tri::False) return Tri::True;
    return Tri::Unknown;
}

Tri tri_and(Tri a, Tri b) {
    if (a == Tri::False || b == Tri::False) return Tri::False;
    if (a == Tri::True && b == Tri::True) return Tri::True;
    return Tri::Unknown;
}

Tri tri_or(Tri a, Tri b) {
    if (a == Tri::True || b == Tri::True) return Tri::True;
    if (a == Tri::False && b == Tri::False) return Tri::False;
    return Tri::Unknown;
}

bool matches_copper_name(const KiCadPcb& pcb, const std::string& pattern, std::string_view name) {
    const auto* layer = pcb.find_layer(name);
    return glob_match(pattern, std::string(name), true) ||
           (layer && !layer->user_name.empty() && glob_match(pattern, layer->user_name, true));
}

struct DruEvalContext {
    explicit DruEvalContext(const KiCadPcb& board) : pcb(board) {}
    const KiCadPcb& pcb;
    std::string net_name;
    std::vector<std::string> net_classes;
    std::string pair_name;
    std::string net_p;
    std::string net_n;
    std::string layer;               // empty = board-wide
    std::vector<std::string> candidate_layers;
    std::string object_type = "Track";
    std::string peer_type = "Track";
    bool is_diff_pair = true;
};

struct DruToken {
    enum class Kind { End, Ident, String, LParen, RParen, And, Or, Not, Eq, Neq, Comma };
    Kind kind = Kind::End;
    std::string text;
};

std::vector<DruToken> tokenize_dru_condition(std::string_view cond) {
    std::vector<DruToken> toks;
    std::size_t i = 0;
    while (i < cond.size()) {
        char c = cond[i];
        if (is_ws(c)) {
            ++i;
            continue;
        }
        if (c == '(') {
            toks.push_back({DruToken::Kind::LParen, "("});
            ++i;
        } else if (c == ')') {
            toks.push_back({DruToken::Kind::RParen, ")"});
            ++i;
        } else if (c == ',') {
            toks.push_back({DruToken::Kind::Comma, ","});
            ++i;
        } else if (c == '&' && i + 1 < cond.size() && cond[i + 1] == '&') {
            toks.push_back({DruToken::Kind::And, "&&"});
            i += 2;
        } else if (c == '|' && i + 1 < cond.size() && cond[i + 1] == '|') {
            toks.push_back({DruToken::Kind::Or, "||"});
            i += 2;
        } else if (c == '=' && i + 1 < cond.size() && cond[i + 1] == '=') {
            toks.push_back({DruToken::Kind::Eq, "=="});
            i += 2;
        } else if (c == '!' && i + 1 < cond.size() && cond[i + 1] == '=') {
            toks.push_back({DruToken::Kind::Neq, "!="});
            i += 2;
        } else if (c == '!') {
            toks.push_back({DruToken::Kind::Not, "!"});
            ++i;
        } else if (c == '\'' || c == '"') {
            char q = c;
            ++i;
            std::string val;
            while (i < cond.size() && cond[i] != q) {
                if (cond[i] == '\\' && i + 1 < cond.size()) {
                    ++i;
                }
                val.push_back(cond[i++]);
            }
            if (i < cond.size()) ++i;
            toks.push_back({DruToken::Kind::String, std::move(val)});
        } else {
            std::size_t start = i;
            while (i < cond.size() && !is_ws(cond[i]) && cond[i] != '(' && cond[i] != ')' &&
                   cond[i] != ',' && cond[i] != '&' && cond[i] != '|' && cond[i] != '=' &&
                   cond[i] != '!' && cond[i] != '\'' && cond[i] != '"') {
                ++i;
            }
            toks.push_back({DruToken::Kind::Ident, std::string(cond.substr(start, i - start))});
        }
    }
    toks.push_back({DruToken::Kind::End, ""});
    return toks;
}

class DruConditionEval {
public:
    DruConditionEval(const std::vector<DruToken>& toks, const DruEvalContext& ctx)
        : toks_(toks), ctx_(ctx) {}

    Tri eval() {
        if (peek().kind == DruToken::Kind::End) return Tri::True;
        Tri v = parse_or();
        if (peek().kind != DruToken::Kind::End) return Tri::Unknown;
        return v;
    }

private:
    const std::vector<DruToken>& toks_;
    const DruEvalContext& ctx_;
    std::size_t idx_ = 0;

    const DruToken& peek() const { return toks_[idx_]; }
    const DruToken& take() { return toks_[idx_++]; }

    Tri parse_or() {
        Tri left = parse_and();
        while (peek().kind == DruToken::Kind::Or) {
            take();
            Tri right = parse_and();
            left = tri_or(left, right);
        }
        return left;
    }

    Tri parse_and() {
        Tri left = parse_unary();
        while (peek().kind == DruToken::Kind::And) {
            take();
            Tri right = parse_unary();
            left = tri_and(left, right);
        }
        return left;
    }

    Tri parse_unary() {
        if (peek().kind == DruToken::Kind::Not) {
            take();
            return tri_not(parse_unary());
        }
        if (peek().kind == DruToken::Kind::LParen) {
            take();
            Tri v = parse_or();
            if (peek().kind == DruToken::Kind::RParen) take();
            return v;
        }
        return parse_predicate();
    }

    bool matches_netclass(const std::string& pattern) const {
        for (const auto& cls : ctx_.net_classes) {
            if (class_matches(pattern, cls)) return true;
        }
        return false;
    }

    bool matches_layer(const std::string& pattern) const {
        if (!ctx_.layer.empty()) return matches_copper_name(ctx_.pcb, pattern, ctx_.layer);
        for (const auto& l : ctx_.candidate_layers) {
            if (matches_copper_name(ctx_.pcb, pattern, l)) return true;
        }
        return false;
    }

    Tri eval_compare(const std::string& lhs, bool is_eq, const std::string& rhs_val, bool rhs_is_ident) const {
        std::string key = to_lower_ascii(lhs);
        if (rhs_is_ident) {
            std::string rkey = to_lower_ascii(rhs_val);
            // e.g. A.Layer == B.Layer -> true when comparing pair legs on same layer
            if ((key == "a.layer" && rkey == "b.layer") || (key == "b.layer" && rkey == "a.layer")) {
                return is_eq ? Tri::True : Tri::False;
            }
            if ((key == "a.netclass" && rkey == "b.netclass") || (key == "a.netname" && rkey == "b.netname")) {
                return Tri::Unknown;
            }
        }
        if (key == "a.netclass") {
            bool m = matches_netclass(rhs_val);
            return (is_eq ? m : !m) ? Tri::True : Tri::False;
        }
        if (key == "a.netname") {
            bool m = glob_match(rhs_val, ctx_.net_name);
            return (is_eq ? m : !m) ? Tri::True : Tri::False;
        }
        if (key == "a.layer") {
            bool m = matches_layer(rhs_val);
            return (is_eq ? m : !m) ? Tri::True : Tri::False;
        }
        if (key == "a.type") {
            bool m = glob_match(rhs_val, ctx_.object_type);
            return (is_eq ? m : !m) ? Tri::True : Tri::False;
        }
        if (key == "b.type") {
            bool m = glob_match(rhs_val, ctx_.peer_type);
            return (is_eq ? m : !m) ? Tri::True : Tri::False;
        }
        if (key == "b.netclass") {
            // Foreign nets exist on the board, so B.NetClass != X holds against foreign nets.
            if (!is_eq) return Tri::True;
            return Tri::Unknown;
        }
        if (key == "b.netname") {
            if (!is_eq) return Tri::True;
            return Tri::Unknown;
        }
        return Tri::Unknown;
    }

    Tri parse_predicate() {
        if (peek().kind != DruToken::Kind::Ident && peek().kind != DruToken::Kind::String) {
            return Tri::Unknown;
        }
        DruToken lhs = take();
        // Function call syntax: e.g. A.inDiffPair('*') or A.intersectsArea('foo')
        if (lhs.kind == DruToken::Kind::Ident && peek().kind == DruToken::Kind::LParen) {
            take();  // '('
            std::vector<std::string> args;
            while (peek().kind != DruToken::Kind::RParen && peek().kind != DruToken::Kind::End) {
                if (peek().kind == DruToken::Kind::String || peek().kind == DruToken::Kind::Ident) {
                    args.push_back(take().text);
                } else {
                    take();
                }
                if (peek().kind == DruToken::Kind::Comma) take();
            }
            if (peek().kind == DruToken::Kind::RParen) take();
            std::string fn = to_lower_ascii(lhs.text);
            if (fn == "a.indiffpair" || fn == "ab.indiffpair") {
                if (!ctx_.is_diff_pair) return Tri::False;
                if (args.empty() || args[0] == "*") return Tri::True;
                const std::string& pat = args[0];
                bool m = (!ctx_.pair_name.empty() && glob_match(pat, ctx_.pair_name)) ||
                         (!ctx_.net_p.empty() && glob_match(pat, ctx_.net_p)) ||
                         (!ctx_.net_n.empty() && glob_match(pat, ctx_.net_n));
                return m ? Tri::True : Tri::False;
            }
            return Tri::Unknown;
        }
        if (peek().kind == DruToken::Kind::Eq || peek().kind == DruToken::Kind::Neq) {
            bool is_eq = (take().kind == DruToken::Kind::Eq);
            if (peek().kind == DruToken::Kind::String || peek().kind == DruToken::Kind::Ident) {
                DruToken rhs = take();
                return eval_compare(lhs.text, is_eq, rhs.text, rhs.kind == DruToken::Kind::Ident);
            }
            return Tri::Unknown;
        }
        return Tri::Unknown;
    }
};

enum class LayerFilterScope { None, Partial, All };

LayerFilterScope layer_filter_scope(const KiCadPcb& pcb, std::string_view filter,
                                    std::string_view layer,
                                    const std::vector<std::string>& allowed_layers) {
    if (filter.empty()) return LayerFilterScope::All;
    auto check_one = [&](std::string_view l) -> bool {
        if (filter == "outer") return pcb.is_outer_copper_layer(l);
        if (filter == "inner") return pcb.is_inner_copper_layer(l);
        return matches_copper_name(pcb, std::string(filter), l);
    };
    if (!layer.empty()) return check_one(layer) ? LayerFilterScope::All : LayerFilterScope::None;
    const std::vector<std::string> copper = allowed_layers.empty() ? pcb.copper_layer_names() : allowed_layers;
    if (copper.empty()) return LayerFilterScope::None;
    std::size_t hits = 0;
    for (const auto& l : copper) {
        if (check_one(l)) ++hits;
    }
    if (hits == 0) return LayerFilterScope::None;
    if (hits == copper.size()) return LayerFilterScope::All;
    return LayerFilterScope::Partial;
}

// ---------------------------------------------------------------------------
// Exact segment-vs-polygon interval decomposition for reference copper & gaps
// ---------------------------------------------------------------------------

void collect_segment_polygon_cuts(Vec2 a, Vec2 b, const std::vector<Vec2>& poly,
                                  std::vector<double>& cuts) {
    if (poly.size() < 3) return;
    const Vec2 d = b - a;
    const double d2 = dot(d, d);
    if (d2 < 1e-18) return;
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec2 p = poly[i];
        const Vec2 q = poly[(i + 1) % n];
        const Vec2 e = q - p;
        const double denom = cross(d, e);
        const Vec2 ap = p - a;
        if (std::abs(denom) > 1e-12) {
            const double t = cross(ap, e) / denom;
            const double u = cross(ap, d) / denom;
            if (t >= -1e-9 && t <= 1.0 + 1e-9 && u >= -1e-9 && u <= 1.0 + 1e-9) {
                cuts.push_back(std::clamp(t, 0.0, 1.0));
            }
        } else if (std::abs(cross(ap, d)) <= 1e-9 * std::sqrt(d2)) {
            // Collinear edge: project endpoints onto segment parameter t.
            const double t0 = dot(p - a, d) / d2;
            const double t1 = dot(q - a, d) / d2;
            if (t0 >= 0.0 && t0 <= 1.0) cuts.push_back(t0);
            if (t1 >= 0.0 && t1 <= 1.0) cuts.push_back(t1);
        }
    }
}

bool pad_matches_endpoint_spec(const KiCadPad& pad, const DiffPairEndpoint& ep) {
    if (!ep.pad_uuid.empty() && !pad.uuid.empty()) return pad.uuid == ep.pad_uuid;
    if (!ep.footprint_ref.empty() && !ep.pad_number.empty()) {
        return pad.footprint_ref == ep.footprint_ref && pad.pad_number == ep.pad_number;
    }
    return false;
}

DiffPairEndpoint endpoint_from_pad(const KiCadPad& pad, const std::optional<DiffPairEndpoint>& existing) {
    DiffPairEndpoint ep;
    ep.footprint_ref = pad.footprint_ref;
    ep.pad_number = pad.pad_number;
    ep.pad_uuid = pad.uuid;
    ep.position_um = pad.position_um;
    ep.layers = pad.copper_layers;
    ep.package_length_um = (existing && existing->package_length_um) ? existing->package_length_um : pad.package_length_um;
    ep.package_delay_ps = (existing && existing->package_delay_ps) ? existing->package_delay_ps : pad.package_delay_ps;
    return ep;
}

std::string pair_property_key(std::string_view pair_name) {
    return "hyperroute.diff_pair." + std::string(pair_name);
}

bool via_transition_permitted(const KiCadVia& via, const std::string& from_layer,
                              const std::string& to_layer, const DiffPairIntent& intent,
                              const KiCadDesignRules* rules, std::string& note) {
    if (rules) {
        if ((via.via_type == "blind" || via.via_type == "buried") &&
            rules->board_rules.allow_blind_buried_vias == false) {
            note = "blind/buried via transition disallowed by board rules";
            return false;
        }
        if (via.via_type == "micro" && rules->board_rules.allow_microvias.has_value() &&
            !*rules->board_rules.allow_microvias) {
            note = "microvia transition disallowed by board rules";
            return false;
        }
    }
    if (intent.permitted_transitions.empty()) return true;
    for (const auto& pt : intent.permitted_transitions) {
        const bool same_layers = (pt.from_layer == from_layer && pt.to_layer == to_layer) ||
                                 (pt.from_layer == to_layer && pt.to_layer == from_layer);
        const bool same_type = pt.via_type.empty() || pt.via_type == via.via_type;
        if (same_layers && same_type) return true;
    }
    note = "layer transition " + from_layer + " -> " + to_layer + " (" + via.via_type +
           ") is not in permitted_transitions";
    return false;
}

std::optional<double> compute_via_barrel_length_um(const KiCadStackup& stackup,
                                                   std::string_view from_layer,
                                                   std::string_view to_layer) {
    if (!stackup.has_stackup) return std::nullopt;
    const auto* ca = stackup.find_copper(from_layer);
    const auto* cb = stackup.find_copper(to_layer);
    if (!ca || !cb || ca->stackup_index < 0 || cb->stackup_index < 0) return std::nullopt;
    if (ca->stackup_index == cb->stackup_index) return 0.0;
    int lo = std::min(ca->stackup_index, cb->stackup_index);
    int hi = std::max(ca->stackup_index, cb->stackup_index);
    if (!ca->thickness_um || !cb->thickness_um || *ca->thickness_um <= 0.0 || *cb->thickness_um <= 0.0) {
        return std::nullopt;
    }
    double total = 0.5 * (*ca->thickness_um + *cb->thickness_um);
    int die_count = 0;
    for (const auto& d : stackup.dielectrics) {
        if (d.stackup_index > lo && d.stackup_index < hi) {
            if (!d.thickness_um || *d.thickness_um <= 0.0) return std::nullopt;
            total += *d.thickness_um;
            ++die_count;
        }
    }
    if (die_count == 0) return std::nullopt;
    for (const auto& c : stackup.copper_layers) {
        if (c.stackup_index > lo && c.stackup_index < hi) {
            if (!c.thickness_um || *c.thickness_um <= 0.0) return std::nullopt;
            total += *c.thickness_um;
        }
    }
    return total;
}

}  // namespace

// ---------------------------------------------------------------------------
// KiCadSExpr methods & parsers
// ---------------------------------------------------------------------------

const std::string& KiCadSExpr::head() const {
    if (!is_list || items.empty() || items[0].is_list) return kEmptyString;
    return items[0].atom;
}

const KiCadSExpr* KiCadSExpr::find(std::string_view key) const {
    for (const auto& c : items) {
        if (c.is_list && c.head() == key) return &c;
    }
    return nullptr;
}

std::vector<const KiCadSExpr*> KiCadSExpr::find_all(std::string_view key) const {
    std::vector<const KiCadSExpr*> out;
    for (const auto& c : items) {
        if (c.is_list && c.head() == key) out.push_back(&c);
    }
    return out;
}

const std::string& KiCadSExpr::atom_at(std::size_t i) const {
    if (i >= items.size()) {
        throw ParseError("'" + head() + "' is missing item " + std::to_string(i), line);
    }
    if (items[i].is_list) {
        throw ParseError("'" + head() + "' item " + std::to_string(i) + " should be an atom", items[i].line);
    }
    return items[i].atom;
}

double KiCadSExpr::number_at(std::size_t i) const {
    const std::string& s = atom_at(i);
    double v = 0.0;
    if (!parse_number(s, v)) {
        throw ParseError("'" + head() + "' expected a number, got '" + s + "'", items[i].line);
    }
    return v;
}

std::size_t kicad_record_limit(std::size_t bytes) {
    // KiCad 10 writes approximately 7 bytes for each record. A file with less than 3 is not a board.
    return std::clamp<std::size_t>(bytes / 3, 4'000'000, 16'000'000);
}

KiCadSExpr parse_kicad_sexpr(std::string_view text) { return KiCadSExprReader(text).read_one(); }

KiCadSExpr parse_kicad_for_export(std::string_view text) {
    return KiCadSExprReader(text).read_one(true);
}

std::vector<KiCadSExpr> parse_kicad_sexpr_list(std::string_view text) {
    return KiCadSExprReader(text).read_many();
}

std::string quote_kicad_string(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

// ---------------------------------------------------------------------------
// KiCadStackup helpers
// ---------------------------------------------------------------------------

double apply_solder_mask_er_shift(double er_eff, double er_sub, double h,
                                  double mask_t, double mask_er) {
    const double delta = 0.25 * (mask_er - 1.0) * (1.0 - std::exp(-4.6 * mask_t / h));
    return std::clamp(er_eff + delta, 1.0, std::max(er_sub, mask_er));
}

const StackupCopperLayer* KiCadStackup::find_copper(std::string_view canonical_name) const {
    for (const auto& c : copper_layers) {
        if (c.canonical_name == canonical_name) return &c;
    }
    return nullptr;
}

std::vector<const StackupDielectricLayer*> KiCadStackup::dielectrics_between(
    std::string_view layer_a, std::string_view layer_b) const {
    std::vector<const StackupDielectricLayer*> out;
    if (!has_stackup) return out;
    const auto* ca = find_copper(layer_a);
    const auto* cb = find_copper(layer_b);
    if (!ca || !cb || ca->stackup_index < 0 || cb->stackup_index < 0) return out;
    int lo = std::min(ca->stackup_index, cb->stackup_index);
    int hi = std::max(ca->stackup_index, cb->stackup_index);
    for (const auto& d : dielectrics) {
        if (d.stackup_index > lo && d.stackup_index < hi) out.push_back(&d);
    }
    return out;
}

std::pair<std::string, std::string> KiCadStackup::adjacent_copper_layers(
    std::string_view layer_name) const {
    for (std::size_t i = 0; i < copper_layers.size(); ++i) {
        if (copper_layers[i].canonical_name == layer_name) {
            std::string above = (i > 0) ? copper_layers[i - 1].canonical_name : "";
            std::string below = (i + 1 < copper_layers.size()) ? copper_layers[i + 1].canonical_name : "";
            return {above, below};
        }
    }
    return {"", ""};
}

// ---------------------------------------------------------------------------
// KiCadPad / KiCadVia helpers
// ---------------------------------------------------------------------------

bool KiCadPad::on_layer(std::string_view layer) const {
    return std::find(copper_layers.begin(), copper_layers.end(), layer) != copper_layers.end();
}

bool KiCadPad::has_mask_layer(std::string_view layer) const {
    return std::find(mask_layers.begin(), mask_layers.end(), layer) != mask_layers.end();
}

Shape KiCadPad::copper_shape_world() const {
    const Vec2 center = position_um + kicad_rotate_point(drill_offset_um, rotation_deg);
    const double hx = std::max(0.0, size_um.x * 0.5);
    const double hy = std::max(0.0, size_um.y * 0.5);
    if (pad_shape == "circle") {
        return Shape::circle(center, std::max(hx, hy));
    }
    if (pad_shape == "oval") {
        const double r = std::min(hx, hy);
        const double half_span = std::max(hx, hy) - r;
        if (half_span <= 1e-6) return Shape::circle(center, r);
        Vec2 axis = (hx >= hy) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
        Vec2 d = kicad_rotate_point(axis, rotation_deg);
        return Shape::capsule(center - d, center + d, r);
    }
    // rect, roundrect, trapezoid, custom: bounding rectangle rotated in KiCad board frame.
    std::vector<Vec2> corners = {
        center + kicad_rotate_point({-hx, -hy}, rotation_deg),
        center + kicad_rotate_point({hx, -hy}, rotation_deg),
        center + kicad_rotate_point({hx, hy}, rotation_deg),
        center + kicad_rotate_point({-hx, hy}, rotation_deg),
    };
    return Shape::polygon(std::move(corners));
}

std::optional<Shape> KiCadPad::hole_shape_world() const {
    const double dx = drill_size_um.x > 0.0 ? drill_size_um.x : drill_um;
    const double dy = drill_size_um.y > 0.0 ? drill_size_um.y : dx;
    if (!(dx > 0.0) && !(dy > 0.0)) return std::nullopt;
    const double w = dx > 0.0 ? dx : dy;
    const double h = dy > 0.0 ? dy : dx;
    if (!drill_is_oval || std::abs(w - h) <= 1e-6) {
        return Shape::capsule(position_um, position_um, std::max(w, h) * 0.5);
    }
    const double r = std::min(w, h) * 0.5;
    const double half_span = std::max(w, h) * 0.5 - r;
    const Vec2 axis = (w >= h) ? Vec2{half_span, 0.0} : Vec2{0.0, half_span};
    const Vec2 d = kicad_rotate_point(axis, rotation_deg);
    return Shape::capsule(position_um - d, position_um + d, r);
}

std::optional<double> KiCadPad::effective_clearance_um(const KiCadFootprint& fp) const {
    if (clearance_um && *clearance_um > 0.0) return clearance_um;
    if (fp.clearance_um && *fp.clearance_um > 0.0) return fp.clearance_um;
    return std::nullopt;
}

std::optional<double> KiCadPad::effective_solder_mask_margin_um(const KiCadFootprint& fp) const {
    if (solder_mask_margin_um) return solder_mask_margin_um;
    if (fp.solder_mask_margin_um) return fp.solder_mask_margin_um;
    return std::nullopt;
}

namespace {
struct ArcGeometry {
    Vec2 offset;  // Circle center relative to the start point.
    double radius = 0.0;
    double sweep = 0.0;

    Vec2 point_at(const KiCadArc& arc, double t) const {
        if (t == 0.0) return arc.start_um;
        if (t == 1.0) return arc.end_um;
        if (radius == 0.0) return arc.start_um + (arc.end_um - arc.start_um) * t;
        const double theta = sweep * t;
        const double half = std::sin(theta / 2.0);
        return arc.start_um + offset * (2.0 * half * half) + Vec2{offset.y, -offset.x} * std::sin(theta);
    }

    double nearest_fraction(const KiCadArc& arc, Vec2 p) const {
        const Vec2 a = p - arc.start_um;
        if (radius == 0.0) {
            const Vec2 d = arc.end_um - arc.start_um;
            return dot(d, d) > 0 ? std::clamp(dot(a, d) / dot(d, d), 0.0, 1.0) : 0.0;
        }
        // Measure the angle in the direction of the sweep. The sweep can exceed 180 degrees.
        double angle = std::atan2(cross(a, offset), dot(offset, offset - a));
        if (angle * sweep < 0) angle += std::copysign(2.0 * kPi, sweep);
        const double t = angle / sweep;
        if (t <= 1.0) return t;
        return norm(a) <= norm(p - arc.end_um) ? 0.0 : 1.0;
    }
};

ArcGeometry arc_geometry(const KiCadArc& arc) {
    const Vec2 a = arc.mid_um - arc.start_um;
    const Vec2 b = arc.end_um - arc.start_um;
    const double d = 2.0 * cross(a, b);
    if (d == 0.0) return {};  // collinear points have only the straight chord
    const Vec2 c{(dot(a, a) * b.y - dot(b, b) * a.y) / d,
                 (dot(b, b) * a.x - dot(a, a) * b.x) / d};
    const double r = norm(c);
    // Twice the signed angle gives the sweep through the middle point.
    const double sweep = 2.0 * std::atan2(cross(a, b), dot(a, b - a));
    if (!std::isfinite(r) || !std::isfinite(sweep)) throw std::invalid_argument("invalid copper arc");
    return {c, r, sweep};
}
}  // namespace

Vec2 KiCadArc::point_at(double fraction) const {
    return arc_geometry(*this).point_at(*this, fraction);
}

double KiCadArc::edge_intersections(Vec2 a, Vec2 b, std::vector<double>& fractions, Vec2* closest) const {
    const auto g = arc_geometry(*this);
    const Vec2 edge = b - a;
    const double len = norm(edge);
    double gap = dist_point_segment(start_um, a, b);
    if (closest) *closest = start_um;
    auto consider = [&](Vec2 pt) {
        const double distance = dist_point_segment(pt, a, b);
        if (distance < gap) {
            gap = distance;
            if (closest) *closest = pt;
        }
    };
    consider(end_um);
    consider(g.point_at(*this, g.nearest_fraction(*this, a)));
    if (len == 0) return gap;
    consider(g.point_at(*this, g.nearest_fraction(*this, b)));
    if (g.radius == 0) {
        const Vec2 d = end_um - start_um;
        const double det = cross(d, edge);
        if (det != 0 && segments_intersect(start_um, end_um, a, b)) {
            const double t = std::clamp(cross(a - start_um, edge) / det, 0.0, 1.0);
            fractions.push_back(t);
            if (closest) *closest = g.point_at(*this, t);
            return 0;
        }
        return gap;
    }
    const Vec2 unit = edge * (1.0 / len);
    const Vec2 center = start_um + g.offset;
    const double along = dot(center - a, unit);
    const double h = std::abs(cross(center - a, unit));
    // An interior minimum lies on a normal to the edge or at an intersection.
    if (along >= 0 && along <= len)
        consider(g.point_at(*this, g.nearest_fraction(*this, a + unit * along)));
    if (h <= g.radius) {
        const double dx = std::sqrt((g.radius - h) * (g.radius + h));
        for (double x : {along - dx, along + dx}) {
            if (x < -kZeroGap || x > len + kZeroGap) continue;
            const Vec2 pt = a + unit * x;
            const double t = g.nearest_fraction(*this, pt);
            if (norm(g.point_at(*this, t) - pt) <= kZeroGap) {
                fractions.push_back(t);
                if (closest) *closest = pt;
                gap = 0;
            }
        }
    }
    return gap;
}

double KiCadArc::length_um() const {
    const auto g = arc_geometry(*this);
    return g.radius > 0.0 ? g.radius * std::abs(g.sweep) : KiCadSegment::length_um();
}

double KiCadArc::distance_um(Vec2 point) const {
    const auto g = arc_geometry(*this);
    return norm(point - g.point_at(*this, g.nearest_fraction(*this, point)));
}

double KiCadArc::arc_distance_um(const KiCadArc& other) const {
    const auto g = arc_geometry(*this), h = arc_geometry(other);
    std::vector<double> crossings;
    if (g.radius == 0.0) return other.edge_intersections(start_um, end_um, crossings);
    if (h.radius == 0.0) return edge_intersections(other.start_um, other.end_um, crossings);
    double gap = std::min({distance_um(other.start_um), distance_um(other.end_um),
                           other.distance_um(start_um), other.distance_um(end_um)});
    const Vec2 center = start_um + g.offset;
    const Vec2 between = other.start_um + h.offset - center;
    const double d = norm(between);
    if (d == 0.0) return gap;  // concentric arcs: an end gives the minimum
    // An interior minimum lies on the line through the centers or at a crossing of the circles.
    const Vec2 along = between * (1.0 / d);
    const Vec2 across{-along.y, along.x};
    auto consider = [&](double x, double y) {
        const Vec2 p = center + along * x + across * y;
        if (distance_um(p) <= kZeroGap) gap = std::min(gap, other.distance_um(p));
    };
    consider(g.radius, 0.0);
    consider(-g.radius, 0.0);
    const double x = 0.5 * (d + (g.radius - h.radius) * (g.radius + h.radius) / d);
    if (std::abs(x) <= g.radius) {
        const double y = std::sqrt((g.radius - x) * (g.radius + x));
        consider(x, y);
        consider(x, -y);
    }
    return gap;
}

double KiCadArc::distance_to_shape_um(const Shape& shape) const {
    auto dist_to_solid = [&](const Shape& solid) -> double {
        switch (solid.kind) {
            case Shape::Kind::Circle:
                return std::max(0.0, distance_um(solid.a) - solid.r);
            case Shape::Kind::Capsule: {
                std::vector<double> crossings;
                return std::max(0.0, edge_intersections(solid.a, solid.b, crossings) - solid.r);
            }
            case Shape::Kind::Polygon: {
                const std::size_t n = solid.pts.size();
                if (n == 0) return std::numeric_limits<double>::infinity();
                if (n == 1) return distance_um(solid.pts[0]);
                if (n >= 3 && point_in_polygon(start_um, solid.pts)) return 0.0;
                double best = std::numeric_limits<double>::infinity();
                std::vector<double> crossings;
                const std::size_t edges = (n == 2) ? 1 : n;
                for (std::size_t i = 0; i < edges; ++i) {
                    crossings.clear();
                    best = std::min(best, edge_intersections(solid.pts[i], solid.pts[(i + 1) % n], crossings));
                    if (best <= 0.0) return 0.0;
                }
                return best;
            }
        }
        return std::numeric_limits<double>::infinity();
    };

    if (shape.holes.empty()) return dist_to_solid(shape);
    if (point_in_shape(start_um, shape) || point_in_shape(end_um, shape)) return 0.0;

    // For a shape with holes, collect exact crossings with polygon boundaries to check interior spans.
    std::vector<double> cuts = {0.0, 1.0};
    auto collect_poly_cuts = [&](const Shape& poly) {
        if (poly.kind != Shape::Kind::Polygon || poly.pts.size() < 2) return;
        const std::size_t n = poly.pts.size();
        const std::size_t edges = (n == 2) ? 1 : n;
        for (std::size_t i = 0; i < edges; ++i) {
            edge_intersections(poly.pts[i], poly.pts[(i + 1) % n], cuts);
        }
    };
    collect_poly_cuts(shape);
    for (const auto& h : shape.holes) collect_poly_cuts(h);
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double mid = 0.5 * (cuts[i] + cuts[i + 1]);
        if (point_in_shape(point_at(mid), shape)) return 0.0;
    }

    // Arc never enters the punctured shape; nearest boundary is either the outer rim or a hole rim.
    Shape outer = shape;
    outer.holes.clear();
    if (!point_in_shape(start_um, outer)) return dist_to_solid(outer);
    double best = std::numeric_limits<double>::infinity();
    for (const auto& h : shape.holes) {
        if (h.kind == Shape::Kind::Polygon) {
            const std::size_t n = h.pts.size();
            const std::size_t edges = (n == 2) ? 1 : n;
            std::vector<double> crossings;
            for (std::size_t i = 0; i < edges; ++i) {
                crossings.clear();
                best = std::min(best, edge_intersections(h.pts[i], h.pts[(i + 1) % n], crossings));
            }
        } else if (h.kind == Shape::Kind::Circle) {
            // Distance to the circle rim when the arc lies inside the hole.
            const auto g = arc_geometry(*this);
            auto consider_pt = [&](Vec2 p) { best = std::min(best, std::abs(norm(p - h.a) - h.r)); };
            consider_pt(start_um);
            consider_pt(end_um);
            if (g.radius > 0.0) {
                const Vec2 c = start_um + g.offset;
                const Vec2 dv = c - h.a;
                const double d = norm(dv);
                if (d > kZeroGap) {
                    const Vec2 u = dv * (1.0 / d);
                    for (double sgn : {1.0, -1.0}) {
                        const Vec2 p = c + u * (sgn * g.radius);
                        if (distance_um(p) <= kZeroGap) consider_pt(p);
                    }
                }
            }
        } else {
            best = std::min(best, dist_point_shape(start_um, shape));
            best = std::min(best, dist_point_shape(end_um, shape));
        }
    }
    return best;
}

std::vector<Vec2> KiCadArc::probe_points_um(Vec2 point, double reach_um) const {
    const auto g = arc_geometry(*this);
    const double length = g.radius > 0.0 ? g.radius * std::abs(g.sweep) : KiCadSegment::length_um();
    if (length <= 0.0 || reach_um <= 0.0) return {};
    const double at = g.nearest_fraction(*this, point);
    const double step = reach_um / length;
    std::vector<Vec2> points;
    if (at > 0.0) points.push_back(g.point_at(*this, std::max(0.0, at - step)));
    if (at < 1.0) points.push_back(g.point_at(*this, std::min(1.0, at + step)));
    return points;
}

namespace {
std::vector<KiCadSegment> arc_chords(const KiCadArc& arc, double from, double to, bool enclose_copper) {
    const auto g = arc_geometry(arc);
    KiCadSegment chord = arc;
    chord.start_um = g.point_at(arc, from);
    chord.end_um = g.point_at(arc, to);
    if (g.radius == 0.0) return {chord};
    const double sweep = g.sweep * (to - from);
    const int count = arc_chord_count(g.radius, sweep, kArcChordErrorUm, 2);
    if (enclose_copper) chord.width_um += 2.0 * arc_chord_error(g.radius, sweep, count);
    std::vector<KiCadSegment> out;
    out.reserve(count);
    for (int i = 1; i <= count; ++i) {
        chord.end_um = g.point_at(arc, i == count ? to : from + (to - from) * i / count);
        out.push_back(chord);
        chord.start_um = chord.end_um;
    }
    return out;
}
}  // namespace

std::vector<KiCadSegment> KiCadArc::chords(bool enclose_copper) const {
    return arc_chords(*this, 0.0, 1.0, enclose_copper);
}

void append_rounded_rect_shapes(Vec2 center, Vec2 size_um, double radius_um, double rotation_deg,
                                std::vector<Shape>& out) {
    const double hx = size_um.x / 2;
    const double x = std::max(0.0, hx - radius_um);
    const double y = std::max(0.0, size_um.y / 2 - radius_um);
    auto world = [&](double px, double py) { return center + kicad_rotate_point({px, py}, rotation_deg); };
    // Two capsules make the round corners. The rectangle fills the space between them.
    out.push_back(Shape::capsule(world(-x, y), world(x, y), radius_um));
    if (y <= kZeroGap) return;
    out.push_back(Shape::capsule(world(-x, -y), world(x, -y), radius_um));
    out.push_back(Shape::polygon({world(-hx, -y), world(hx, -y), world(hx, y), world(-hx, y)}));
}

bool KiCadVia::spans_layer(std::string_view layer) const {
    return std::find(span_layers.begin(), span_layers.end(), layer) != span_layers.end();
}

// ---------------------------------------------------------------------------
// KiCadPcb queries & lossless reader / writer
// ---------------------------------------------------------------------------

namespace {

// Match KiCad's copper stack order: F.Cu, inner copper ordered by declared
// KiCad layer ID (with canonical In1.Cu..InN.Cu name as tie-breaker), B.Cu.
std::tuple<int, int, int> copper_layer_rank(const KiCadLayer& layer) {
    const std::string_view name = layer.canonical_name;
    if (name == "F.Cu") return {0, 0, 0};
    if (name == "B.Cu") return {2, 0, 0};
    int name_rank = std::numeric_limits<int>::max();
    if (name.size() > 5 && name.starts_with("In") && name.ends_with(".Cu")) {
        const std::string_view num = name.substr(2, name.size() - 5);
        int n = 0;
        const auto* end = num.data() + num.size();
        const auto [ptr, ec] = std::from_chars(num.data(), end, n);
        if (ec == std::errc{} && ptr == end && n >= 0) name_rank = n;
    }
    const int id_rank = layer.id >= 0 ? layer.id : std::numeric_limits<int>::max();
    return {1, id_rank, name_rank};
}

}  // namespace

const KiCadLayer* KiCadPcb::find_layer(std::string_view canonical_name) const {
    for (const auto& l : layers) {
        if (l.canonical_name == canonical_name) return &l;
    }
    return nullptr;
}

std::string KiCadPcb::canonical_copper_layer(int index, const std::string& name) const {
    // A DSN display name can equal another layer's canonical name.
    // Native records pass index -1 and always prefer canonical names.
    const KiCadLayer* canonical = nullptr;
    const KiCadLayer* exported = nullptr;
    const KiCadLayer* alias = nullptr;
    const KiCadLayer* position = nullptr;
    for (const auto& layer : layers) {
        if (!layer.is_copper) continue;
        const bool at_index = index >= 0 && layer.copper_order == index;
        if (at_index) position = &layer;
        const bool is_canonical = !name.empty() && layer.canonical_name == name;
        const bool is_alias = !name.empty() && layer.user_name == name;
        if (at_index && (is_alias || is_canonical)) return layer.canonical_name;
        if (is_canonical) canonical = &layer;
        if (is_alias && !alias) alias = &layer;
        if (!name.empty()) {
            const std::string& dsn_name = layer.user_name.empty() ? layer.canonical_name : layer.user_name;
            if (dsn_name == name && !exported) exported = &layer;
        }
    }
    if (index < 0) {
        if (canonical) return canonical->canonical_name;
        if (alias) return alias->canonical_name;
        return name;
    }
    if (exported) return exported->canonical_name;
    if (canonical) return canonical->canonical_name;
    if (position) return position->canonical_name;
    return name;
}

const KiCadLayer* KiCadPcb::find_layer_by_id(int id) const {
    for (const auto& l : layers) {
        if (l.id == id) return &l;
    }
    return nullptr;
}

std::vector<std::string> KiCadPcb::copper_layer_names() const {
    std::vector<const KiCadLayer*> copper;
    for (const auto& l : layers) {
        if (l.is_copper) copper.push_back(&l);
    }
    std::stable_sort(copper.begin(), copper.end(), [](const KiCadLayer* a, const KiCadLayer* b) {
        const bool a_has = a->copper_order >= 0;
        const bool b_has = b->copper_order >= 0;
        if (a_has != b_has) return a_has;
        if (a_has && a->copper_order != b->copper_order) return a->copper_order < b->copper_order;
        return copper_layer_rank(*a) < copper_layer_rank(*b);
    });
    std::vector<std::string> out;
    out.reserve(copper.size());
    for (const auto* l : copper) out.push_back(l->canonical_name);
    return out;
}

bool KiCadPcb::is_outer_copper_layer(std::string_view canonical_name) const {
    const auto copper = copper_layer_names();
    if (copper.empty()) return false;
    return canonical_name == copper.front() || canonical_name == copper.back();
}

bool KiCadPcb::is_inner_copper_layer(std::string_view canonical_name) const {
    const auto copper = copper_layer_names();
    if (copper.size() < 3) return false;
    for (std::size_t i = 1; i + 1 < copper.size(); ++i) {
        if (copper[i] == canonical_name) return true;
    }
    return false;
}

const KiCadNet* KiCadPcb::find_net(std::string_view name) const {
    for (const auto& n : nets) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

const KiCadNet* KiCadPcb::find_net_by_id(int id) const {
    for (const auto& n : nets) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

const KiCadFootprint* KiCadPcb::find_footprint(std::string_view ref) const {
    for (const auto& fp : footprints) {
        if (fp.reference == ref) return &fp;
    }
    return nullptr;
}

const KiCadPad* KiCadPcb::find_pad(std::string_view footprint_ref, std::string_view pad_number) const {
    const auto* fp = find_footprint(footprint_ref);
    if (!fp) return nullptr;
    for (const auto& p : fp->pads) {
        if (p.pad_number == pad_number) return &p;
    }
    return nullptr;
}

const KiCadPad* KiCadPcb::find_pad_by_uuid(std::string_view uuid) const {
    if (uuid.empty()) return nullptr;
    for (const auto& fp : footprints) {
        for (const auto& p : fp.pads) {
            if (p.uuid == uuid) return &p;
        }
    }
    return nullptr;
}

std::vector<const KiCadPad*> KiCadPcb::pads_on_net(std::string_view net_name) const {
    std::vector<const KiCadPad*> out;
    for (const auto& fp : footprints) {
        for (const auto& p : fp.pads) {
            if (p.net_name == net_name) out.push_back(&p);
        }
    }
    return out;
}

std::vector<const KiCadSegment*> KiCadPcb::segments_on_net(std::string_view net_name) const {
    std::vector<const KiCadSegment*> out;
    for (const auto& s : segments) {
        if (s.net_name == net_name) out.push_back(&s);
    }
    return out;
}

std::vector<const KiCadArc*> KiCadPcb::arcs_on_net(std::string_view net_name) const {
    std::vector<const KiCadArc*> out;
    for (const auto& arc : arcs) {
        if (arc.net_name == net_name) out.push_back(&arc);
    }
    return out;
}

std::vector<const KiCadVia*> KiCadPcb::vias_on_net(std::string_view net_name) const {
    std::vector<const KiCadVia*> out;
    for (const auto& v : vias) {
        if (v.net_name == net_name) out.push_back(&v);
    }
    return out;
}

std::vector<const KiCadFilledPolygon*> KiCadPcb::filled_polygons_on_layer(
    std::string_view layer, std::string_view net_filter) const {
    std::vector<const KiCadFilledPolygon*> out;
    for (const auto& z : zones) {
        if (z.is_keepout) continue;
        if (!net_filter.empty() && z.net_name != net_filter) continue;
        for (const auto& fp : z.filled_polygons) {
            if (fp.layer == layer) out.push_back(&fp);
        }
    }
    return out;
}

namespace {

int board_version(const KiCadSExpr& field, UnknownBoardToken policy) {
    if (field.size() != 2 || field.items[1].is_list || field.items[1].quoted) {
        throw ParseError("invalid board version", field.line);
    }
    const auto& text = field.items[1].atom;
    int version = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, version);
    if (result.ptr != end || result.ec == std::errc::invalid_argument || version < 0) {
        throw ParseError("invalid board version '" + text + "'", field.line);
    }
    if (result.ec == std::errc{} && detail::preview_version(version, policy)) return version;
    if (result.ec == std::errc{} && version == kKiCad1099NightlyBoardVersion) {
        throw ParseError(
            "unsupported board version " + text + " (KiCad 10.99 nightly or 11.0.0-rc1; maximum " +
            std::to_string(kMaxSupportedKiCadPcbVersion) +
            "); convert the file with kicad-cli pcb downgrade",
            field.line);
    }
    if (result.ec == std::errc::result_out_of_range || version > kMaxSupportedKiCadPcbVersion) {
        throw ParseError(
            "unsupported board version " + text + " (maximum " +
            std::to_string(kMaxSupportedKiCadPcbVersion) +
            "); convert the file with kicad-cli pcb downgrade",
            field.line);
    }
    return version;
}

// These are board records, including records that the writer preserves verbatim.
// A nested property or metadata field is not a new board record.
void check_board_records(const KiCadSExpr& root, UnknownBoardToken policy) {
    static constexpr std::string_view records[] = {
        "version", "generator", "generator_version", "host", "general", "paper", "page", "title_block",
        "layers", "setup", "property", "net", "net_class", "footprint", "module", "segment", "arc",
        "via", "zone", "group", "gr_line", "gr_rect", "gr_circle", "gr_arc", "gr_poly", "gr_curve",
        "gr_text", "gr_text_box", "dimension", "target", "image", "table", "generated", "variants",
        "embedded_fonts", "embedded_files",
    };
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto& item = root.items[i];
        if (!item.is_list || item.head().empty() || item.items[0].quoted) {
            throw ParseError("invalid board token '" + (item.is_list ? item.head() : item.atom) + "'", item.line);
        }
        if (policy != UnknownBoardToken::Preserve &&
            !(policy == UnknownBoardToken::Preview && detail::preview_record(item.head())) &&
            std::find(std::begin(records), std::end(records), item.head()) == std::end(records)) {
            throw ParseError("unknown board token '" + item.head() + "'", item.line);
        }
    }
}

}  // namespace

KiCadSExpr detail::native_atom(std::string_view spelling, int& line) {
    return KiCadSExprReader(spelling).single_atom(line);
}

KiCadPcb read_kicad_pcb(std::string_view text, UnknownBoardToken policy) {
    if (text.starts_with(hr_magic)) return read_hr_bytes(text, {}, policy);
    KiCadPcb pcb;
    pcb.raw_text.assign(text.data(), text.size());
    pcb.root = parse_kicad_sexpr(pcb.raw_text);
    return detail::board_from_records(std::move(pcb), policy);
}

KiCadPcb detail::board_from_records(KiCadPcb pcb, UnknownBoardToken policy) {
    if (pcb.root.head() != "kicad_pcb") {
        throw ParseError("expected top-level (kicad_pcb ...), got '(" + pcb.root.head() + "...)'",
                         pcb.root.line);
    }
    detect_formatting(pcb.raw_text, pcb.root, pcb.newline, pcb.indent);

    const auto versions = pcb.root.find_all("version");
    if (versions.size() > 1) {
        throw ParseError("duplicate board version", versions[1]->line);
    }
    if (!versions.empty()) pcb.format_version = board_version(*versions.front(), policy);
    check_board_records(pcb.root, policy);
    inspect_preview(pcb, policy);
    if (const auto* gen = pcb.root.find("generator"); gen && gen->size() >= 2 && !gen->items[1].is_list) {
        pcb.generator = gen->items[1].atom;
    }
    if (const auto* gv = pcb.root.find("generator_version"); gv && gv->size() >= 2 && !gv->items[1].is_list) {
        pcb.generator_version = gv->items[1].atom;
    }
    if (const auto* general = pcb.root.find("general")) {
        if (const auto* th = general->find("thickness"); th && th->size() >= 2) {
            pcb.stackup.board_thickness_um = th->number_at(1) * 1000.0;
        }
    }

    // Parse layers. Keep file order in pcb.layers and assign copper_order
    // in KiCad's canonical stack order (F.Cu, In1.Cu..InN.Cu, B.Cu).
    if (const auto* layers_node = pcb.root.find("layers")) {
        std::vector<std::size_t> copper_indices;
        for (std::size_t i = 1; i < layers_node->size(); ++i) {
            const auto& ln = layers_node->items[i];
            if (!ln.is_list || ln.size() < 3) continue;
            KiCadLayer l;
            l.id = static_cast<int>(std::llround(ln.number_at(0)));
            l.canonical_name = ln.atom_at(1);
            l.raw_type = ln.atom_at(2);
            if (ln.size() >= 4 && !ln.items[3].is_list) l.user_name = ln.items[3].atom;
            l.is_copper = ends_with(l.canonical_name, ".Cu") && !is_copper_layer_wildcard(l.canonical_name);
            l.kind = l.is_copper ? layer_kind_from_raw(l.raw_type) : KiCadLayerKind::User;
            if (l.is_copper) copper_indices.push_back(pcb.layers.size());
            pcb.layers.push_back(std::move(l));
        }
        std::stable_sort(copper_indices.begin(), copper_indices.end(), [&](std::size_t a, std::size_t b) {
            return copper_layer_rank(pcb.layers[a]) < copper_layer_rank(pcb.layers[b]);
        });
        for (std::size_t order = 0; order < copper_indices.size(); ++order) {
            pcb.layers[copper_indices[order]].copper_order = static_cast<int>(order);
        }
    }
    const std::vector<std::string> board_copper = pcb.copper_layer_names();

    // Parse stackup and solder-mask setup defaults
    if (const auto* setup = pcb.root.find("setup")) {
        read_board_via_defaults(*setup, pcb.format_version, pcb.via_defaults);
        if (const auto* ptm = setup->find("pad_to_mask_clearance");
            ptm && ptm->size() >= 2 && !ptm->items[1].is_list) {
            double mm = 0.0;
            if (parse_number(ptm->items[1].atom, mm) && std::isfinite(mm)) {
                pcb.pad_to_mask_clearance_um = mm * 1000.0;
            }
        }
        if (const auto* smw = setup->find("solder_mask_min_width");
            smw && smw->size() >= 2 && !smw->items[1].is_list) {
            double mm = 0.0;
            if (parse_number(smw->items[1].atom, mm) && std::isfinite(mm) && mm >= 0.0) {
                pcb.solder_mask_min_width_um = mm * 1000.0;
            }
        }
        if (const auto* smc = setup->find("solder_mask_to_copper_clearance");
            smc && smc->size() >= 2 && !smc->items[1].is_list) {
            double mm = 0.0;
            if (parse_number(smc->items[1].atom, mm) && std::isfinite(mm) && mm >= 0.0) {
                pcb.solder_mask_to_copper_clearance_um = mm * 1000.0;
            }
        }
        if (const auto* st = setup->find("stackup")) {
            pcb.stackup.has_stackup = true;
            if (const auto* cf = st->find("copper_finish"); cf && cf->size() >= 2 && !cf->items[1].is_list) {
                pcb.stackup.copper_finish = cf->items[1].atom;
            }
            if (const auto* dc = st->find("dielectric_constraints"); dc && dc->size() >= 2 && !dc->items[1].is_list) {
                bool b = false;
                if (parse_yes_no(dc->items[1].atom, b)) pcb.stackup.dielectric_constraints = b;
            }
            int stack_idx = 0;
            for (std::size_t i = 1; i < st->size(); ++i) {
                const auto& entry = st->items[i];
                if (!entry.is_list || entry.head() != "layer" || entry.size() < 2) continue;
                const std::string lname = entry.atom_at(1);
                std::string ltype;
                if (const auto* tn = entry.find("type"); tn && tn->size() >= 2 && !tn->items[1].is_list) {
                    ltype = tn->items[1].atom;
                }
                const std::string ltype_low = to_lower_ascii(ltype);
                const KiCadLayer* board_layer = pcb.find_layer(lname);
                const bool is_copper = (ltype_low == "copper") || (board_layer && board_layer->is_copper);
                const bool is_mask = (ltype_low.find("mask") != std::string::npos) ||
                                     lname == "F.Mask" || lname == "B.Mask";
                const bool is_dielectric = (ltype_low == "core" || ltype_low == "prepreg" ||
                                            ltype_low == "dielectric" || starts_with(to_lower_ascii(lname), "dielectric"));

                if (is_copper) {
                    StackupCopperLayer cl;
                    cl.stackup_index = stack_idx++;
                    cl.canonical_name = lname;
                    cl.type = ltype.empty() ? "copper" : ltype;
                    if (board_layer) {
                        cl.layer_id = board_layer->id;
                        cl.copper_order = board_layer->copper_order;
                    }
                    if (const auto* th = entry.find("thickness"); th && th->size() >= 2) {
                        cl.thickness_um = th->number_at(1) * 1000.0;
                    }
                    pcb.stackup.copper_layers.push_back(std::move(cl));
                } else if (is_mask) {
                    StackupMaskLayer ml;
                    ml.stackup_index = stack_idx++;
                    ml.name = lname;
                    ml.type = ltype;
                    if (const auto* th = entry.find("thickness"); th && th->size() >= 2) {
                        ml.thickness_um = th->number_at(1) * 1000.0;
                    }
                    if (const auto* m = entry.find("material"); m && m->size() >= 2 && !m->items[1].is_list) {
                        ml.material = m->items[1].atom;
                    }
                    if (const auto* er = entry.find("epsilon_r"); er && er->size() >= 2) {
                        ml.epsilon_r = er->number_at(1);
                    }
                    if (const auto* lt = entry.find("loss_tangent"); lt && lt->size() >= 2) {
                        ml.loss_tangent = lt->number_at(1);
                    }
                    pcb.stackup.solder_masks.push_back(std::move(ml));
                } else if (is_dielectric) {
                    // Handle multi-ply dielectrics separated by bare `addsublayer` atoms.
                    StackupDielectricLayer dl;
                    dl.stackup_index = stack_idx++;
                    dl.sublayer_index = 0;
                    dl.name = lname;
                    dl.type = ltype;
                    for (std::size_t k = 2; k < entry.size(); ++k) {
                        const auto& sub = entry.items[k];
                        if (!sub.is_list && sub.atom == "addsublayer") {
                            pcb.stackup.dielectrics.push_back(dl);
                            StackupDielectricLayer next;
                            next.stackup_index = dl.stackup_index;
                            next.sublayer_index = dl.sublayer_index + 1;
                            next.name = dl.name;
                            next.type = dl.type;
                            dl = std::move(next);
                            continue;
                        }
                        if (!sub.is_list || sub.size() < 2) continue;
                        const std::string& sk = sub.head();
                        if (sk == "thickness") dl.thickness_um = sub.number_at(1) * 1000.0;
                        else if (sk == "epsilon_r") dl.epsilon_r = sub.number_at(1);
                        else if (sk == "loss_tangent") dl.loss_tangent = sub.number_at(1);
                        else if (sk == "material" && !sub.items[1].is_list) dl.material = sub.items[1].atom;
                    }
                    pcb.stackup.dielectrics.push_back(std::move(dl));
                } else {
                    ++stack_idx;
                }
            }
            // Populate upper/lower adjacent copper layers for every dielectric ply.
            for (auto& dl : pcb.stackup.dielectrics) {
                int best_above = -1;
                int best_below = std::numeric_limits<int>::max();
                for (const auto& cl : pcb.stackup.copper_layers) {
                    if (cl.stackup_index < dl.stackup_index && cl.stackup_index > best_above) {
                        best_above = cl.stackup_index;
                        dl.upper_copper_layer = cl.canonical_name;
                    }
                    if (cl.stackup_index > dl.stackup_index && cl.stackup_index < best_below) {
                        best_below = cl.stackup_index;
                        dl.lower_copper_layer = cl.canonical_name;
                    }
                }
            }
        }
    }

    // Compute explicit stackup missing_fields (never silently guessed).
    if (!pcb.stackup.has_stackup) {
        pcb.stackup.missing_fields.push_back("stackup section missing");
    } else {
        for (const auto& cname : board_copper) {
            const auto* cl = pcb.stackup.find_copper(cname);
            if (!cl) {
                pcb.stackup.missing_fields.push_back("copper layer '" + cname + "' missing from stackup");
            } else if (!cl->thickness_um || *cl->thickness_um <= 0.0) {
                pcb.stackup.missing_fields.push_back("copper layer '" + cname + "' thickness_um missing");
            }
        }
        for (std::size_t i = 0; i + 1 < pcb.stackup.copper_layers.size(); ++i) {
            const auto& a = pcb.stackup.copper_layers[i].canonical_name;
            const auto& b = pcb.stackup.copper_layers[i + 1].canonical_name;
            if (pcb.stackup.dielectrics_between(a, b).empty()) {
                pcb.stackup.missing_fields.push_back("dielectric missing between '" + a + "' and '" + b + "'");
            }
        }
        for (const auto& dl : pcb.stackup.dielectrics) {
            std::string label = dl.name;
            if (dl.sublayer_index > 0) label += " (sublayer " + std::to_string(dl.sublayer_index) + ")";
            if (!dl.thickness_um || *dl.thickness_um <= 0.0) {
                pcb.stackup.missing_fields.push_back("dielectric '" + label + "' thickness_um missing");
            }
            if (!dl.epsilon_r || *dl.epsilon_r < 1.0) {
                pcb.stackup.missing_fields.push_back("dielectric '" + label + "' epsilon_r missing");
            }
        }
    }

    // Pass 1 over top-level items: collect explicit (net <id> "<name>") table and properties.
    std::map<int, std::string> id_to_name;
    std::map<std::string, int> name_to_id;
    bool has_numeric_net_table = false;
    std::int64_t next_synthetic_net_id = 1;

    auto ensure_net = [&](int& nid, const std::string& nname) {
        if (nname.empty()) return;
        auto it = name_to_id.find(nname);
        if (it != name_to_id.end()) {
            if (nid < 0) nid = it->second;
            return;
        }
        if (nid < 0) {
            if (next_synthetic_net_id > std::numeric_limits<int>::max()) {
                throw ParseError("net id space exhausted", pcb.root.line);
            }
            nid = static_cast<int>(next_synthetic_net_id++);
        } else {
            next_synthetic_net_id = std::max(next_synthetic_net_id, std::int64_t{nid} + 1);
        }
        id_to_name[nid] = nname;
        name_to_id[nname] = nid;
        pcb.nets.push_back({nid, nname});
    };

    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        const std::string& h = item.head();
        if (h == "net" && item.size() >= 3 && !item.items[1].is_list && !item.items[2].is_list) {
            double num = 0.0;
            if (parse_number(item.items[1].atom, num)) {
                has_numeric_net_table = true;
                int id = static_cast<int>(std::llround(num));
                std::string name = item.items[2].atom;
                id_to_name[id] = name;
                if (!name.empty()) name_to_id[name] = id;
                next_synthetic_net_id = std::max(next_synthetic_net_id, std::int64_t{id} + 1);
                pcb.nets.push_back({id, std::move(name)});
            }
        } else if (h == "property" && item.size() >= 3 && !item.items[1].is_list && !item.items[2].is_list) {
            KiCadBoardProperty prop;
            prop.key = item.items[1].atom;
            prop.value = item.items[2].atom;
            prop.top_level_index = idx;
            prop.byte_start = item.byte_start;
            prop.byte_end = item.byte_end;
            pcb.properties.push_back(std::move(prop));
        }
    }

    // Pass 2 over top-level items: footprints, segments, vias, zones.
    bool saw_named_only = false;
    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        const std::string& h = item.head();

        if (h == "footprint" || h == "module") {
            KiCadFootprint fp;
            fp.top_level_index = idx;
            fp.byte_start = item.byte_start;
            fp.byte_end = item.byte_end;
            if (item.size() >= 2 && !item.items[1].is_list) fp.library_id = item.items[1].atom;
            if (const auto* ln = item.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
                fp.layer = ln->items[1].atom;
            }
            if (const auto* at = item.find("at"); at && at->size() >= 3) {
                fp.position_um = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                if (at->size() >= 4 && !at->items[3].is_list) {
                    double rot = 0.0;
                    if (parse_number(at->items[3].atom, rot)) fp.rotation_deg = rot;
                }
            }
            fp.uuid = read_uuid_from_node(item);
            fp.locked = node_is_locked(item);
            if (const auto* clr = item.find("clearance"); clr && clr->size() >= 2 && !clr->items[1].is_list) {
                double mm = 0.0;
                if (parse_number(clr->items[1].atom, mm) && mm > 0.0) fp.clearance_um = mm * 1000.0;
            }
            if (const auto* smm = item.find("solder_mask_margin"); smm && smm->size() >= 2 && !smm->items[1].is_list) {
                double mm = 0.0;
                if (parse_number(smm->items[1].atom, mm) && std::isfinite(mm)) fp.solder_mask_margin_um = mm * 1000.0;
            }
            if (const auto* attr = item.find("attr")) {
                for (std::size_t ai = 1; ai < attr->size(); ++ai) {
                    if (attr->items[ai].is_list) continue;
                    const std::string& tok = attr->items[ai].atom;
                    if (tok == "dnp") fp.dnp = true;
                    else if (tok == "exclude_from_bom") fp.exclude_from_bom = true;
                    else if (tok == "allow_soldermask_bridges") fp.allow_soldermask_bridges = true;
                }
            }
            if (node_has_flag(item, "allow_soldermask_bridges")) fp.allow_soldermask_bridges = true;
            // Reference, Value, MPN, and DNP: KiCad 8-10 (property ...) or KiCad 6-7 (fp_text ...)
            std::string fallback_mpn;
            for (const auto* pn : item.find_all("property")) {
                if (pn->size() >= 3 && !pn->items[1].is_list && !pn->items[2].is_list) {
                    const std::string& pk = pn->items[1].atom;
                    const std::string& pv = pn->items[2].atom;
                    if (pk == "Reference" && fp.reference.empty()) {
                        fp.reference = pv;
                    } else if (pk == "Value" && fp.value.empty()) {
                        fp.value = pv;
                    } else if ((pk == "MPN" || pk == "mpn") && fp.mpn.empty()) {
                        fp.mpn = pv;
                    } else if (fallback_mpn.empty() && !pv.empty() &&
                               (pk == "Manufacturer_Part_Number" || pk == "Manufacturer Part Number" ||
                                pk == "Mfr_Part_Number" || pk == "Mfr Part Number" ||
                                pk == "PartNumber" || pk == "Part Number")) {
                        fallback_mpn = pv;
                    } else if (pk == "dnp" || pk == "DNP") {
                        if (pv == "yes" || pv == "true" || pv == "1" || pv == "YES" || pv == "TRUE") {
                            fp.dnp = true;
                        }
                    }
                }
            }
            if (fp.mpn.empty() && !fallback_mpn.empty()) fp.mpn = std::move(fallback_mpn);
            for (const auto* ft : item.find_all("fp_text")) {
                if (ft->size() >= 3 && !ft->items[1].is_list && !ft->items[2].is_list) {
                    if (ft->items[1].atom == "reference" && fp.reference.empty()) {
                        fp.reference = ft->items[2].atom;
                    } else if (ft->items[1].atom == "value" && fp.value.empty()) {
                        fp.value = ft->items[2].atom;
                    }
                }
            }

            // Pads
            for (const auto* padn : item.find_all("pad")) {
                if (padn->size() < 4) continue;
                KiCadPad pad;
                pad.footprint_ref = fp.reference;
                pad.pad_number = padn->atom_at(1);
                pad.pad_type = padn->atom_at(2);
                pad.pad_shape = padn->atom_at(3);
                pad.uuid = read_uuid_from_node(*padn);
                pad.locked = node_is_locked(*padn);
                pad.byte_start = padn->byte_start;
                pad.byte_end = padn->byte_end;
                if (const auto* zc = padn->find("zone_connect")) {
                    pad.zone_connect_start = zc->byte_start;
                    pad.zone_connect_end = zc->byte_end;
                    if (zc->size() >= 2 && !zc->items[1].is_list) {
                        double zv = 0.0;
                        if (parse_number(zc->items[1].atom, zv)) {
                            pad.zone_connect = static_cast<int>(std::llround(zv));
                        }
                    }
                }
                if (const auto* tg = padn->find("thermal_gap")) {
                    pad.thermal_gap_start = tg->byte_start;
                    pad.thermal_gap_end = tg->byte_end;
                    double gv = 0.0;
                    if (tg->size() >= 2 && !tg->items[1].is_list && parse_number(tg->items[1].atom, gv)) {
                        pad.thermal_gap_um = gv * 1000.0;
                    }
                }
                if (const auto* tb = padn->find("thermal_bridge_width")) {
                    pad.thermal_bridge_start = tb->byte_start;
                    pad.thermal_bridge_end = tb->byte_end;
                    double wv = 0.0;
                    if (tb->size() >= 2 && !tb->items[1].is_list && parse_number(tb->items[1].atom, wv)) {
                        pad.thermal_bridge_width_um = wv * 1000.0;
                    }
                }
                if (const auto* at = padn->find("at"); at && at->size() >= 3) {
                    pad.local_position_um = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                    if (at->size() >= 4 && !at->items[3].is_list) {
                        double rot = 0.0;
                        if (parse_number(at->items[3].atom, rot)) pad.rotation_deg = rot;
                    }
                }
                pad.position_um = fp.position_um + kicad_rotate_point(pad.local_position_um, fp.rotation_deg);
                if (const auto* sz = padn->find("size"); sz && sz->size() >= 3) {
                    pad.size_um = {sz->number_at(1) * 1000.0, sz->number_at(2) * 1000.0};
                }
                if (const auto* rr = padn->find("roundrect_rratio"); rr && rr->size() >= 2 && !rr->items[1].is_list) {
                    double rv = 0.0;
                    if (parse_number(rr->items[1].atom, rv) && rv >= 0.0) pad.roundrect_rratio = rv;
                }
                if (const auto* clr = padn->find("clearance"); clr && clr->size() >= 2 && !clr->items[1].is_list) {
                    double mm = 0.0;
                    if (parse_number(clr->items[1].atom, mm) && mm > 0.0) pad.clearance_um = mm * 1000.0;
                }
                if (const auto* smm = padn->find("solder_mask_margin"); smm && smm->size() >= 2 && !smm->items[1].is_list) {
                    double mm = 0.0;
                    if (parse_number(smm->items[1].atom, mm) && std::isfinite(mm)) pad.solder_mask_margin_um = mm * 1000.0;
                }
                if (const auto* prop = padn->find("property"); prop && prop->size() >= 2 && !prop->items[1].is_list) {
                    pad.pad_property = prop->items[1].atom;
                }
                if (const auto* dr = padn->find("drill"); dr && dr->size() >= 2) {
                    std::vector<double> dims;
                    for (std::size_t k = 1; k < dr->size(); ++k) {
                        if (!dr->items[k].is_list) {
                            if (dr->items[k].atom == "oval") {
                                pad.drill_is_oval = true;
                                continue;
                            }
                            double dv = 0.0;
                            if (parse_number(dr->items[k].atom, dv)) {
                                dims.push_back(dv * 1000.0);
                            }
                        }
                    }
                    if (!dims.empty()) {
                        const double dx = dims[0];
                        const double dy = (dims.size() >= 2) ? dims[1] : dx;
                        pad.drill_um = dx;
                        pad.drill_size_um = {dx, dy};
                    }
                    if (const auto* off = dr->find("offset"); off && off->size() >= 3) {
                        pad.drill_offset_um = {off->number_at(1) * 1000.0, off->number_at(2) * 1000.0};
                    }
                }
                const auto* pad_layers = padn->find("layers");
                pad.has_layer_list = pad_layers != nullptr;
                pad.copper_layers = expand_pad_copper_layers(pad_layers, board_copper);
                if (pad_layers) {
                    bool f_mask = false;
                    bool b_mask = false;
                    for (std::size_t li = 1; li < pad_layers->size(); ++li) {
                        if (pad_layers->items[li].is_list) continue;
                        const std::string& tok = pad_layers->items[li].atom;
                        if (tok == "F.Mask") f_mask = true;
                        else if (tok == "B.Mask") b_mask = true;
                        else if (tok == "*.Mask" || tok == "F&B.Mask") {
                            f_mask = true;
                            b_mask = true;
                        }
                    }
                    if (f_mask) pad.mask_layers.push_back("F.Mask");
                    if (b_mask) pad.mask_layers.push_back("B.Mask");
                }
                resolve_net_ref(padn->find("net"), nullptr, id_to_name, name_to_id,
                                pad.net_id, pad.net_name, saw_named_only);
                ensure_net(pad.net_id, pad.net_name);

                if (const auto* dl = padn->find("die_length"); dl && dl->size() >= 2) {
                    pad.package_length_um = dl->number_at(1) * 1000.0;
                }
                if (const auto* dd = padn->find("die_delay"); dd && dd->size() >= 2) {
                    pad.package_delay_ps = dd->number_at(1);
                }
                if (const auto* pf = padn->find("pinfunction"); pf && pf->size() >= 2 && !pf->items[1].is_list) {
                    pad.pin_function = pf->items[1].atom;
                }
                if (const auto* pt = padn->find("pintype"); pt && pt->size() >= 2 && !pt->items[1].is_list) {
                    pad.pin_type = pt->items[1].atom;
                }
                fp.pads.push_back(std::move(pad));
            }
            pcb.footprints.push_back(std::move(fp));
        } else if (h == "segment" || h == "arc") {
            KiCadArc seg;
            seg.top_level_index = idx;
            seg.byte_start = item.byte_start;
            seg.byte_end = item.byte_end;
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && st->size() >= 3) {
                seg.start_um = {st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
            }
            if (en && en->size() >= 3) {
                seg.end_um = {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
            }
            if (const auto* w = item.find("width"); w && w->size() >= 2) {
                seg.width_um = w->number_at(1) * 1000.0;
            }
            if (const auto* l = item.find("layer"); l && l->size() >= 2 && !l->items[1].is_list) {
                seg.layer = l->items[1].atom;
            }
            seg.uuid = read_uuid_from_node(item);
            seg.locked = node_is_locked(item);
            resolve_net_ref(item.find("net"), nullptr, id_to_name, name_to_id,
                            seg.net_id, seg.net_name, saw_named_only);
            ensure_net(seg.net_id, seg.net_name);
            if (h == "arc") {
                const auto* mid = item.find("mid");
                if (!st || st->size() < 3 || !mid || mid->size() < 3 || !en || en->size() < 3 ||
                    seg.layer.empty() || !(seg.width_um > 0.0)) {
                    throw std::invalid_argument("incomplete KiCad copper arc");
                }
                seg.mid_um = {mid->number_at(1) * 1000.0, mid->number_at(2) * 1000.0};
                pcb.arcs.push_back(std::move(seg));
            } else {
                pcb.segments.push_back(std::move(seg));
            }
        } else if (h == "via") {
            KiCadVia via;
            via.top_level_index = idx;
            via.byte_start = item.byte_start;
            via.byte_end = item.byte_end;
            for (std::size_t k = 1; k < item.size(); ++k) {
                if (!item.items[k].is_list) {
                    const auto& type = item.items[k].atom;
                    if (type == "blind" || type == "buried" || type == "micro") {
                        via.via_type = type;
                    }
                }
            }
            if (const auto* at = item.find("at"); at && at->size() >= 3) {
                via.position_um = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
            }
            if (const auto* sz = item.find("size"); sz && sz->size() >= 2) {
                via.size_um = sz->number_at(1) * 1000.0;
            }
            if (const auto* dr = item.find("drill"); dr && dr->size() >= 2) {
                via.drill_um = dr->number_at(1) * 1000.0;
            }
            if (const auto* ls = item.find("layers"); ls && ls->size() >= 3) {
                via.start_layer = ls->atom_at(1);
                via.end_layer = ls->atom_at(2);
                via.span_layers = expand_via_span(via.start_layer, via.end_layer, board_copper);
            }
            via.uuid = read_uuid_from_node(item);
            via.locked = node_is_locked(item);
            via.free = node_has_flag(item, "free");
            via.remove_unused_layers = node_has_flag(item, "remove_unused_layers");
            via.keep_end_layers = node_has_flag(item, "keep_end_layers");
            via.protection = read_via_protection(item, pcb.raw_text, via.protection_raw);
            for (const auto& op : item.items)
                if (op.head() == "backdrill" || op.head() == "tertiary_drill") via.read_drill(op);
            if (!via.backdrill_start_layer.empty() || via.has_tertiary_drill()) via.apply_drill_span(board_copper);
            if (const auto* ps = item.find("padstack");
                ps && ps->byte_end > ps->byte_start && ps->byte_end <= pcb.raw_text.size()) {
                via.padstack_raw = pcb.raw_text.substr(ps->byte_start, ps->byte_end - ps->byte_start);
            }
            resolve_net_ref(item.find("net"), nullptr, id_to_name, name_to_id,
                            via.net_id, via.net_name, saw_named_only);
            ensure_net(via.net_id, via.net_name);
            pcb.vias.push_back(std::move(via));
        } else if (h == "zone") {
            KiCadZone z;
            z.top_level_index = idx;
            z.byte_start = item.byte_start;
            z.byte_end = item.byte_end;
            z.uuid = read_uuid_from_node(item);
            z.is_keepout = (item.find("keepout") != nullptr);
            if (const auto* nm = item.find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list) {
                z.name = nm->items[1].atom;
            }
            resolve_net_ref(item.find("net"), item.find("net_name"), id_to_name, name_to_id,
                            z.net_id, z.net_name, saw_named_only);
            ensure_net(z.net_id, z.net_name);
            if (const auto* ln = item.find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
                const auto expanded = expand_pad_copper_layers(ln, board_copper);
                if (!expanded.empty()) {
                    for (const auto& c : expanded) {
                        if (std::find(z.layers.begin(), z.layers.end(), c) == z.layers.end()) {
                            z.layers.push_back(c);
                        }
                    }
                } else {
                    z.layers.push_back(ln->items[1].atom);
                }
            }
            if (const auto* lns = item.find("layers")) {
                for (const auto& c : expand_pad_copper_layers(lns, board_copper)) {
                    if (std::find(z.layers.begin(), z.layers.end(), c) == z.layers.end()) {
                        z.layers.push_back(c);
                    }
                }
            }
            if (const auto* pr = item.find("priority"); pr && pr->size() >= 2 && !pr->items[1].is_list) {
                double pv = 0.0;
                if (parse_number(pr->items[1].atom, pv)) z.priority = static_cast<int>(std::llround(pv));
            }
            if (const auto* ha = item.find("hatch"); ha && ha->size() >= 3 && !ha->items[2].is_list) {
                double hv = 0.0;
                if (parse_number(ha->items[2].atom, hv) && hv > 0.0) z.hatch_pitch_um = hv * 1000.0;
            }
            if (const auto* cp = item.find("connect_pads")) {
                z.connect_pads_mode = "thermal";
                auto apply_cp_mode = [&](const std::string& mode) {
                    if (mode == "yes" || mode == "solid") {
                        z.connect_pads_mode = "yes";
                    } else if (mode == "no" || mode == "thru_hole_only") {
                        z.connect_pads_mode = mode;
                    }
                };
                if (cp->size() >= 2 && !cp->items[1].is_list) {
                    apply_cp_mode(cp->items[1].atom);
                } else if (const auto* md = cp->find("mode"); md && md->size() >= 2 && !md->items[1].is_list) {
                    apply_cp_mode(md->items[1].atom);
                }
                if (const auto* cl = cp->find("clearance"); cl && cl->size() >= 2 && !cl->items[1].is_list) {
                    double cv = 0.0;
                    if (parse_number(cl->items[1].atom, cv)) z.clearance_um = cv * 1000.0;
                }
            }
            if (const auto* mt = item.find("min_thickness"); mt && mt->size() >= 2 && !mt->items[1].is_list) {
                double mv = 0.0;
                if (parse_number(mt->items[1].atom, mv)) z.min_thickness_um = mv * 1000.0;
            }
            if (const auto* fl = item.find("fill")) {
                if (const auto* tg = fl->find("thermal_gap"); tg && tg->size() >= 2 && !tg->items[1].is_list) {
                    double gv = 0.0;
                    if (parse_number(tg->items[1].atom, gv)) z.thermal_gap_um = gv * 1000.0;
                }
                if (const auto* tb = fl->find("thermal_bridge_width"); tb && tb->size() >= 2 && !tb->items[1].is_list) {
                    double wv = 0.0;
                    if (parse_number(tb->items[1].atom, wv)) z.thermal_bridge_width_um = wv * 1000.0;
                }
                if (const auto* irm = fl->find("island_removal_mode"); irm && irm->size() >= 2 && !irm->items[1].is_list) {
                    double iv = 0.0;
                    if (parse_number(irm->items[1].atom, iv)) z.island_removal_mode = static_cast<int>(std::llround(iv));
                }
            }
            auto rings = read_zone_rings(item);
            z.outline_um = std::move(rings.outline_um);
            z.cutouts_um = std::move(rings.cutouts_um);
            for (const auto* fp_node : item.find_all("filled_polygon")) {
                KiCadFilledPolygon fp;
                fp.net_name = z.net_name;
                fp.zone_uuid = z.uuid;
                if (const auto* ln = fp_node->find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
                    fp.layer = ln->items[1].atom;
                } else if (!z.layers.empty()) {
                    fp.layer = z.layers[0];
                }
                fp.is_island = (fp_node->find("island") != nullptr);
                if (const auto* pts = fp_node->find("pts")) {
                    for (std::size_t k = 1; k < pts->size(); ++k) {
                        const auto& pt = pts->items[k];
                        if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                            Vec2 p{pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0};
                            fp.bbox_um.add(p);
                            fp.pts_um.push_back(p);
                        }
                    }
                }
                if (fp.pts_um.size() >= 3) z.filled_polygons.push_back(std::move(fp));
            }
            pcb.zones.push_back(std::move(z));
        }
    }

    pcb.uses_named_nets = saw_named_only || (!has_numeric_net_table && pcb.format_version >= 20260000);
    return pcb;
}

KiCadPcb read_kicad_pcb_file(const std::string& path) { return read_kicad_pcb(read_file(path)); }

namespace {
using Node = KiCadSExpr;

std::vector<std::string> stack_names(int n) {
    std::vector<std::string> result{"F.Cu"};
    for (int i = 1; i <= n - 2; ++i) result.push_back("In" + std::to_string(i) + ".Cu");
    result.push_back("B.Cu");
    return result;
}

bool contains(const std::vector<std::string> &layers, const std::string &name) {
    return std::find(layers.begin(), layers.end(), name) != layers.end();
}

std::string occupied(const Node &node, const std::set<std::string> &changed, bool adding) {
    for (const auto &child : node.items) {
        if (!child.is_list || child.head() == "stackup") continue;
        if (child.head() == "layer" || child.head() == "layers" || child.head() == "zone_layer_connections" ||
            child.head() == "layer_set") {
            for (const auto &value : child.items) {
                // Through pads follow the stack. A keepout can cover new layers.
                const bool through = node.head() == "pad" && node.size() > 2 &&
                                     (node.items[2].atom == "thru_hole" || node.items[2].atom == "np_thru_hole");
                const bool keepout = adding && node.head() == "zone" && node.find("keepout");
                if (changed.contains(value.atom) || (!keepout && (value.atom == "In*.Cu" ||
                    (value.atom == "*.Cu" && !through))))
                    return node.head() + " occupies " + value.atom;
            }
        }
        if (auto why = occupied(child, changed, adding); !why.empty()) return why;
    }
    return {};
}

LayerEdit safety(const KiCadPcb &pcb, const ApprovedStack &stack, const LayerConstraints &rules,
                 const std::vector<std::string> &target, const std::set<std::string> &removed) {
    for (const auto &plane : rules.reference_planes)
        if (!contains(target, plane)) return {EditError::ReferencePlane, "required reference plane " + plane, {}};
    if ((pcb.stackup.dielectric_constraints.value_or(false) && rules.impedance_profile.empty()) ||
        rules.impedance_profile != stack.impedance_profile)
        return {EditError::Impedance, "changed impedance target", {}};
    const bool adding = target.size() > pcb.copper_layer_names().size();
    if (adding || !removed.empty()) {
        auto referenced = removed;
        if (adding) {
            for (const auto &name : target)
                if (!pcb.find_layer(name)) referenced.insert(name);
        }
        for (const auto &layer : pcb.layers)
            if (removed.contains(layer.canonical_name)) {
                if (layer.kind != KiCadLayerKind::Signal)
                    return {EditError::ReferencePlane, "protected layer " + layer.canonical_name, {}};
                if (!layer.user_name.empty()) referenced.insert(layer.user_name);
            }
        for (const auto &obj : pcb.root.items) {
            if (obj.head() == "layers") continue;
            if (auto why = occupied(obj, referenced, adding); !why.empty()) return {EditError::LayerOccupied, why, {}};
        }
    }
    for (const auto &via : pcb.vias) {
        const auto &a = via.start_layer;
        const auto &b = via.end_layer;
        const auto span = a + " to " + b;
        if (!via.backdrill_start_layer.empty() || via.has_tertiary_drill() || !via.padstack_raw.empty())
            return {EditError::ViaSpan, "cannot qualify a custom via span", {}};
        if (via.locked)
            for (const auto &layer : removed)
                if (via.spans_layer(layer)) return {EditError::LayerOccupied, "locked via spans " + layer, {}};
        if (via.via_type == "through" && ((a == "F.Cu" && b == "B.Cu") || (b == "F.Cu" && a == "B.Cu"))) continue;
        const auto ai = std::find(target.begin(), target.end(), a);
        const auto bi = std::find(target.begin(), target.end(), b);
        if (via.via_type == "through" || ai == target.end() || bi == target.end() || ai == bi ||
            (via.via_type == "micro" && std::abs(ai - bi) != 1) ||
            (!stack.allowed_blind_spans.contains({a, b}) && !stack.allowed_blind_spans.contains({b, a})))
            return {EditError::ViaSpan, "prohibited blind/buried via span " + span, {}};
    }
    return {};
}

struct LayerPatch {
    std::size_t begin, end;
    std::string bytes;
};

std::vector<std::string> core_layers(const ApprovedStack &stack, const std::vector<std::string> &target) {
    const auto root = parse_kicad_sexpr(stack.stackup);
    if (root.head() != "stackup" || root.size() != 2 * target.size()) return {};
    std::vector<std::string> result;
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto &node = root.items[i];
        const bool copper = i % 2;
        const auto expected = copper ? target[i / 2] : "dielectric " + std::to_string(i / 2);
        // Accept one physical ply per gap. Reject duplicate and unknown fields.
        std::set<std::string> seen;
        for (std::size_t j = 2; j < node.size(); ++j) {
            const auto &field = node.items[j];
            const auto &key = field.head();
            if (field.size() != 2 || !seen.insert(key).second) return {};
            if (key == "type" || key == "thickness") continue;
            if (copper) return {};
            if (key == "material") continue;
            if (key != "epsilon_r" && key != "loss_tangent") return {};
            const double value = field.number_at(1);
            if (!std::isfinite(value) || value < (key == "epsilon_r" ? 1.0 : 0.0)) return {};
        }
        const auto *type = node.find("type");
        const auto *material = node.find("material");
        const auto *thickness = node.find("thickness");
        if (node.head() != "layer" || node.atom_at(1) != expected || !type || !thickness ||
            !(thickness->number_at(1) > 0) || !std::isfinite(thickness->number_at(1)))
            return {};
        if (copper ? type->atom_at(1) != "copper"
                   : (!material || trim_ascii(material->atom_at(1)).empty() || material->atom_at(1) == "Not specified" ||
                      (type->atom_at(1) != "core" && type->atom_at(1) != "prepreg")))
            return {};
        result.push_back(stack.stackup.substr(node.byte_start, node.byte_end - node.byte_start));
    }
    return result;
}

// Keep trivia between records even on a reduction. Never reserialize the enclosing setup.
void patch_core(const KiCadPcb &pcb, const Node &setup, const ApprovedStack &stack,
                const std::vector<std::string> &core, std::vector<LayerPatch> &edits) {
    const auto *old = setup.find("stackup");
    if (!old) {
        edits.push_back(
            {setup.byte_end - 1, setup.byte_end - 1, pcb.newline + pcb.indent + pcb.indent + stack.stackup});
        return;
    }
    std::size_t index = 0;
    auto insertion = old->byte_end - 1;
    for (const auto *layer : old->find_all("layer")) {
        const auto &name = layer->atom_at(1);
        if (!name.ends_with(".Cu") && !name.starts_with("dielectric ")) continue;
        edits.push_back({layer->byte_start, layer->byte_end, index < core.size() ? core[index] : ""});
        insertion = layer->byte_end;
        ++index;
    }
    std::string extra;
    for (; index < core.size(); ++index) extra += pcb.newline + pcb.indent + pcb.indent + pcb.indent + core[index];
    if (!extra.empty()) edits.push_back({insertion, insertion, extra});
}

}  // namespace

LayerEdit edit_copper_layers(const KiCadPcb &pcb, const ApprovedStack &stack, const LayerConstraints &rules) {
    const int count = stack.copper_layers;
    if (count < 2 || count > 32 || count % 2)
        return {EditError::InvalidCount, "expected even copper count in [2,32]", {}};
    const auto old = pcb.copper_layer_names(), target = stack_names(count);
    const auto *table = pcb.root.find("layers");
    const auto *setup = pcb.root.find("setup");
    const LayerEdit invalid{
        EditError::InvalidStackup, "missing or inconsistent approved stackup or layer table", {}};
    if (!table || !setup || pcb.root.find_all("layers").size() != 1 || pcb.root.find_all("setup").size() != 1 ||
        setup->find_all("stackup").size() > 1 || old.size() > 32 || old.size() % 2 ||
        old != stack_names(static_cast<int>(old.size())))
        return invalid;
    std::set<int> ids;
    std::size_t pos = 0;
    for (const auto &layer : pcb.layers) {
        if (!ids.insert(layer.id).second ||
            (!layer.user_name.empty() && layer.user_name != layer.canonical_name && contains(target, layer.user_name)))
            return invalid;
        if (!layer.is_copper) continue;
        if (layer.canonical_name != old[pos] ||
            layer.id != (pos == 0 ? 0 : pos + 1 == old.size() ? 2 : 2 * static_cast<int>(pos) + 2))
            return invalid;
        ++pos;
    }
    for (int i = static_cast<int>(old.size()) - 1; i <= count - 2; ++i)
        if (ids.contains(2 * i + 2)) return invalid;
    if (pcb.stackup.has_stackup) {
        const auto *prior = setup->find("stackup");
        if (prior->find_all("dielectric_constraints").size() > 1 ||
            (prior->find("dielectric_constraints") && !pcb.stackup.dielectric_constraints.has_value()) ||
            pcb.stackup.copper_layers.size() != old.size()) return invalid;
        for (std::size_t i = 0; i < old.size(); ++i)
            if (pcb.stackup.copper_layers[i].canonical_name != old[i]) return invalid;
    }
    std::set<std::string> removed;
    for (const auto &name : old)
        if (!contains(target, name)) removed.insert(name);
    auto refusal = safety(pcb, stack, rules, target, removed);
    if (refusal.error != EditError::None) return refusal;
    try {
        const auto core = core_layers(stack, target);
        if (core.empty()) return invalid;
        if (const auto *prior = setup->find("stackup")) {
            for (const auto *layer : prior->find_all("layer")) {
                const auto &name = layer->atom_at(1);
                if (!name.ends_with(".Cu") && !name.starts_with("dielectric ")) continue;
                if (const auto *t = layer->find("thickness"); t && t->size() > 2)
                    return {EditError::InvalidStackup, "locked thickness", {}};
            }
        }
        std::vector<LayerPatch> edits;
        for (const auto &node : table->items) {
            if (!node.is_list) continue;
            const auto &name = node.atom_at(1);
            if (removed.contains(name)) edits.push_back({node.byte_start, node.byte_end, {}});
            if (name == "B.Cu") {
                std::string extra;
                for (int i = static_cast<int>(old.size()) - 1; i <= count - 2; ++i)
                    extra += "(" + std::to_string(2 * i + 2) + " " + quote_kicad_string(target[i]) + " signal)" +
                             pcb.newline + pcb.indent + pcb.indent;
                if (!extra.empty()) edits.push_back({node.byte_start, node.byte_start, extra});
            }
        }
        patch_core(pcb, *setup, stack, core, edits);
        std::sort(edits.begin(), edits.end(), [](const LayerPatch &a, const LayerPatch &b) { return a.begin > b.begin; });
        auto result = pcb.raw_text;
        for (const auto &e : edits) result.replace(e.begin, e.end - e.begin, e.bytes);
        const auto check = read_kicad_pcb(result);
        if (check.copper_layer_names() != target || check.stackup.copper_layers.size() != target.size())
            return invalid;
        // Keep the declared board thickness. Templates cannot silently
        // change it, including the solder masks already on the board.
        double thickness = 0;
        for (const auto &layer : check.stackup.copper_layers) thickness += layer.thickness_um.value_or(0);
        for (const auto &layer : check.stackup.dielectrics) thickness += layer.thickness_um.value_or(0);
        for (const auto &layer : check.stackup.solder_masks) thickness += layer.thickness_um.value_or(0);
        if (check.stackup.board_thickness_um && std::abs(*check.stackup.board_thickness_um - thickness) > 0.05)
            return {EditError::InvalidStackup, "approved stack thickness differs from board thickness", {}};
        for (int i = 0; i < count; ++i) {
            const auto *layer = check.find_layer(target[i]);
            if (!layer || check.stackup.copper_layers[i].canonical_name != target[i]) return invalid;
        }
        return {EditError::None, {}, std::move(result)};
    } catch (const ParseError &) {
        return invalid;
    }
}

namespace {

// Sort independent fields, but keep the coordinate pairs and the path through a polygon in order.
// The caller supplies the resolved net name. KiCad can rewrite IDs and cached fills on save.
std::string fact_geometry(const KiCadSExpr& node) {
    std::string result = "(" + node.head();
    std::vector<std::string> fields;
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& child = node.items[i];
        if (!child.is_list) {
            if (node.head() == "layers") fields.push_back(quote_kicad_string(child.atom));
            else result += " " + quote_kicad_string(child.atom);
            continue;
        }
        const auto& key = child.head();
        if (key == "uuid" || key == "tstamp" || key == "net" || key == "net_name" ||
            key == "filled_polygon" || key == "fill_segments") continue;
        fields.push_back(fact_geometry(child));
    }
    if (node.head() != "pts") std::sort(fields.begin(), fields.end());
    for (const auto& field : fields) result += " " + field;
    return result + ")";
}

std::string fact_digest(std::vector<std::string>& records) {
    std::sort(records.begin(), records.end());
    std::string data;
    for (const auto& record : records) data += record + "\n";
    const auto bytes = sha1_digest(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

}  // namespace

std::string board_facts(const KiCadPcb& pcb) {
    std::vector<std::string> outline, layers, footprints, zones;
    for (const auto& item : pcb.root.items) {
        if (!item.head().starts_with("gr_")) continue;
        const auto* layer = item.find("layer");
        if (layer && layer->size() > 1 && layer->atom_at(1) == "Edge.Cuts")
            outline.push_back(fact_geometry(item));
    }
    for (const auto& layer : pcb.layers) {
        if (layer.is_copper)
            layers.push_back(quote_kicad_string(layer.canonical_name) + " " + quote_kicad_string(layer.raw_type));
    }
    for (const auto& fp : pcb.footprints) {
        footprints.push_back("footprint " + quote_kicad_string(fp.reference) + " " +
            quote_kicad_string(fp.library_id) + " " + quote_kicad_string(fp.value) + " " +
            quote_kicad_string(fp.layer) + " at_mm=" + format_mm(fp.position_um.x) + "," +
            format_mm(fp.position_um.y) + " deg=" + format_clean_double(fp.rotation_deg) +
            (fp.locked ? " locked" : ""));
        std::vector<std::string> pads;
        for (const auto& pad : fp.pads)
            pads.push_back(quote_kicad_string(pad.pad_number) + ":" + quote_kicad_string(pad.net_name));
        std::sort(pads.begin(), pads.end());
        for (std::size_t i = 0; i < pads.size(); ++i)
            footprints.back() += (i == 0 ? " pads=" : ",") + pads[i];
        // Footprint rule areas are children of the footprint, outside pcb.zones.
        for (const auto* zone : pcb.root.items.at(fp.top_level_index).find_all("zone")) {
            const auto* name = zone->find("name");
            const auto label = name && name->size() > 1 ? name->atom_at(1) : std::string{};
            std::vector<std::string> shape{fact_geometry(*zone)};
            zones.push_back("zone " + quote_kicad_string(label) + " footprint=" +
                            quote_kicad_string(fp.reference) + (zone->find("keepout") ? " keepout" : "") +
                            " sha1=" + fact_digest(shape));
        }
    }
    std::map<std::string, std::vector<std::string>> copper;
    for (const auto& net : pcb.nets)
        if (!net.name.empty()) copper.try_emplace(net.name);
    auto collect = [&](const auto& items) {
        for (const auto& item : items)
            copper[item.net_name].push_back(fact_geometry(pcb.root.items.at(item.top_level_index)));
    };
    collect(pcb.segments);
    collect(pcb.arcs);
    collect(pcb.vias);
    for (const auto& zone : pcb.zones) {
        std::vector<std::string> shape{fact_geometry(pcb.root.items.at(zone.top_level_index))};
        zones.push_back("zone " + quote_kicad_string(zone.name) + " net=" + quote_kicad_string(zone.net_name) +
                        (zone.is_keepout ? " keepout" : "") + " sha1=" + fact_digest(shape));
    }

    std::string result = "outline items=" + std::to_string(outline.size()) + " sha1=" + fact_digest(outline) +
                         "\ncopper-layers";
    std::sort(layers.begin(), layers.end());
    for (const auto& layer : layers) result += " " + layer;
    result += "\n";
    std::sort(footprints.begin(), footprints.end());
    for (const auto& row : footprints) result += row + "\n";
    for (auto& [name, items] : copper)
        result += "net " + quote_kicad_string(name) + " items=" + std::to_string(items.size()) +
                  " sha1=" + fact_digest(items) + "\n";
    std::sort(zones.begin(), zones.end());
    for (const auto& row : zones) result += row + "\n";
    return result;
}

std::string KiCadPcb::write_with_edits(const KiCadEditSet& edits) const {
    if (edits.empty()) return raw_text;
    if (edits.enforce_min_clearance_um && *edits.enforce_min_clearance_um > 0.0) {
        const KiCadClearanceCheckResult chk =
            check_kicad_edit_clearance_preservation(*this, edits, *edits.enforce_min_clearance_um);
        if (!chk.ok) throw std::invalid_argument("output.clearance_broken: " + chk.reason);
    }

    struct Patch {
        std::size_t start = 0;
        std::size_t end = 0;
        std::string replacement;
    };
    std::vector<Patch> patches;
    std::set<std::size_t> touched_indices;

    // 1. Removals
    for (std::size_t idx : edits.remove_top_level_indices) {
        if (idx == 0 || idx >= root.items.size()) {
            throw std::invalid_argument("remove_top_level_indices out of range: " + std::to_string(idx));
        }
        if (!touched_indices.insert(idx).second) continue;
        std::size_t s = root.items[idx].byte_start;
        std::size_t e = root.items[idx].byte_end;
        // Trim leading horizontal whitespace on the same line if at start of line.
        std::size_t ls = s;
        while (ls > 0 && (raw_text[ls - 1] == ' ' || raw_text[ls - 1] == '\t')) --ls;
        const bool at_line_start = (ls == 0 || raw_text[ls - 1] == '\n');
        // Trim trailing horizontal whitespace + one newline if at end of line.
        std::size_t le = e;
        while (le < raw_text.size() && (raw_text[le] == ' ' || raw_text[le] == '\t')) ++le;
        bool at_line_end = false;
        if (le + 1 < raw_text.size() && raw_text[le] == '\r' && raw_text[le + 1] == '\n') {
            le += 2;
            at_line_end = true;
        } else if (le < raw_text.size() && raw_text[le] == '\n') {
            le += 1;
            at_line_end = true;
        }
        if (at_line_start && at_line_end) {
            s = ls;
            e = le;
        }
        patches.push_back({s, e, ""});
    }

    // 2. Explicit in-place replacements
    for (const auto& [idx, rep] : edits.replace_top_level_raw) {
        if (idx == 0 || idx >= root.items.size()) {
            throw std::invalid_argument("replace_top_level_raw out of range: " + std::to_string(idx));
        }
        if (!touched_indices.insert(idx).second) {
            throw std::invalid_argument("conflicting edit on top-level index " + std::to_string(idx));
        }
        patches.push_back({root.items[idx].byte_start, root.items[idx].byte_end, rep});
    }

    // 2b. Per-pad lossless (zone_connect <mode>) overrides (e.g. starved-thermal solid upgrade).
    if (!edits.set_pad_zone_connect.empty()) {
        auto strip_dsn_alias = [](std::string_view s) -> std::string_view {
            const std::size_t at = s.rfind('@');
            if (at == std::string_view::npos || at == 0 || at + 1 >= s.size()) return s;
            for (std::size_t i = at + 1; i < s.size(); ++i) {
                if (s[i] < '0' || s[i] > '9') return s;
            }
            return s.substr(0, at);
        };
        std::set<std::size_t> patched_pad_starts;
        for (const auto& pe : edits.set_pad_zone_connect) {
            const std::string zc_expr = "(zone_connect " + std::to_string(pe.zone_connect) + ")";
            const std::string_view base_num = strip_dsn_alias(pe.pad_number);
            std::vector<const KiCadPad*> cands;
            for (const auto& fp : footprints) {
                if (fp.reference != pe.footprint_ref) continue;
                if (touched_indices.count(fp.top_level_index)) continue;
                for (const auto& pad : fp.pads) {
                    if (pad.pad_number != pe.pad_number && pad.pad_number != base_num) continue;
                    if (pad.byte_end <= pad.byte_start || pad.byte_end > raw_text.size()) continue;
                    cands.push_back(&pad);
                }
            }
            const KiCadPad* target = nullptr;
            if (pe.position_um.has_value()) {
                double best_d = 150.0;  // 150 um tolerance between DSN & native world pad coords
                for (const KiCadPad* pad : cands) {
                    const double d = norm(pad->position_um - *pe.position_um);
                    if (d <= best_d) {
                        best_d = d;
                        target = pad;
                    }
                }
            } else if (cands.size() == 1) {
                target = cands.front();
            } else if (cands.size() > 1) {
                throw std::invalid_argument("ambiguous pad zone_connect override for " + pe.footprint_ref + "-" +
                                            pe.pad_number + " (" + std::to_string(cands.size()) +
                                            " matching physical pads; supply position_um to disambiguate)");
            }
            if (!target) {
                throw std::invalid_argument("unmatched pad zone_connect override for " + pe.footprint_ref + "-" +
                                            pe.pad_number);
            }
            if (!patched_pad_starts.insert(target->byte_start).second) continue;
            if (target->zone_connect_end > target->zone_connect_start &&
                target->zone_connect_end <= target->byte_end) {
                patches.push_back({target->zone_connect_start, target->zone_connect_end, zc_expr});
            } else {
                const std::size_t ins = target->byte_end - 1;  // right before closing ')'
                patches.push_back({ins, ins, " " + zc_expr});
            }
        }
    }

    // 2c. Per-pad lossless (thermal_gap <mm>) / (thermal_bridge_width <mm>) overrides.
    if (!edits.set_pad_thermal_relief.empty()) {
        auto strip_dsn_alias = [](std::string_view s) -> std::string_view {
            const std::size_t at = s.rfind('@');
            if (at == std::string_view::npos || at == 0 || at + 1 >= s.size()) return s;
            for (std::size_t i = at + 1; i < s.size(); ++i) {
                if (s[i] < '0' || s[i] > '9') return s;
            }
            return s.substr(0, at);
        };
        std::set<std::size_t> patched_thermal_starts;
        for (const auto& te : edits.set_pad_thermal_relief) {
            if (!te.thermal_gap_um.has_value() && !te.thermal_bridge_width_um.has_value()) continue;
            const std::string_view base_num = strip_dsn_alias(te.pad_number);
            std::vector<const KiCadPad*> cands;
            for (const auto& fp : footprints) {
                if (fp.reference != te.footprint_ref) continue;
                if (touched_indices.count(fp.top_level_index)) continue;
                for (const auto& pad : fp.pads) {
                    if (pad.pad_number != te.pad_number && pad.pad_number != base_num) continue;
                    if (pad.byte_end <= pad.byte_start || pad.byte_end > raw_text.size()) continue;
                    cands.push_back(&pad);
                }
            }
            const KiCadPad* target = nullptr;
            if (te.position_um.has_value()) {
                double best_d = 150.0;
                for (const KiCadPad* pad : cands) {
                    const double d = norm(pad->position_um - *te.position_um);
                    if (d <= best_d) {
                        best_d = d;
                        target = pad;
                    }
                }
            } else if (cands.size() == 1) {
                target = cands.front();
            } else if (cands.size() > 1) {
                throw std::invalid_argument("ambiguous pad thermal_relief override for " + te.footprint_ref + "-" +
                                            te.pad_number);
            }
            if (!target) {
                throw std::invalid_argument("unmatched pad thermal_relief override for " + te.footprint_ref + "-" +
                                            te.pad_number);
            }
            if (!patched_thermal_starts.insert(target->byte_start).second) continue;

            std::string tail_insert;
            if (te.thermal_gap_um.has_value() && std::isfinite(*te.thermal_gap_um) && *te.thermal_gap_um > 0.0) {
                const std::string expr = "(thermal_gap " + format_mm(*te.thermal_gap_um) + ")";
                if (target->thermal_gap_end > target->thermal_gap_start &&
                    target->thermal_gap_end <= target->byte_end) {
                    patches.push_back({target->thermal_gap_start, target->thermal_gap_end, expr});
                } else {
                    tail_insert += " " + expr;
                }
            }
            if (te.thermal_bridge_width_um.has_value() && std::isfinite(*te.thermal_bridge_width_um) &&
                *te.thermal_bridge_width_um > 0.0) {
                const std::string expr = "(thermal_bridge_width " + format_mm(*te.thermal_bridge_width_um) + ")";
                if (target->thermal_bridge_end > target->thermal_bridge_start &&
                    target->thermal_bridge_end <= target->byte_end) {
                    patches.push_back({target->thermal_bridge_start, target->thermal_bridge_end, expr});
                } else {
                    tail_insert += " " + expr;
                }
            }
            if (!tail_insert.empty()) {
                const std::size_t ins = target->byte_end - 1;
                patches.push_back({ins, ins, tail_insert});
            }
        }
    }

    // 3. Upsert properties (deduplicated by key, last wins; in-place when key exists, append when new)
    std::vector<KiCadBoardProperty> dedup_props;
    for (const auto& prop : edits.upsert_properties) {
        auto it = std::find_if(dedup_props.begin(), dedup_props.end(),
                               [&](const KiCadBoardProperty& p) { return p.key == prop.key; });
        if (it != dedup_props.end()) *it = prop;
        else dedup_props.push_back(prop);
    }
    std::vector<std::string> append_blocks;
    for (const auto& prop : dedup_props) {
        const KiCadBoardProperty* existing = nullptr;
        for (const auto& p : properties) {
            if (p.key == prop.key) {
                existing = &p;
                break;
            }
        }
        if (existing && touched_indices.find(existing->top_level_index) == touched_indices.end()) {
            touched_indices.insert(existing->top_level_index);
            const std::string rep = "(property " + quote_kicad_string(prop.key) + " " +
                                    quote_kicad_string(prop.value) + ")";
            patches.push_back({existing->byte_start, existing->byte_end, rep});
        } else {
            append_blocks.push_back(format_property_sexpr(prop, indent));
        }
    }

    // 4. Net-table synthesis if numeric-net board receives copper on a brand-new net
    std::map<std::string, int> net_ids;
    int max_net_id = 0;
    for (const auto& n : nets) {
        if (!n.name.empty()) net_ids[n.name] = n.id;
        max_net_id = std::max(max_net_id, n.id);
    }
    std::vector<KiCadNet> new_nets;
    auto resolve_write_net = [&](const std::string& name, int explicit_id) -> int {
        if (uses_named_nets) return -1;
        if (explicit_id >= 0) return explicit_id;
        auto it = net_ids.find(name);
        if (it != net_ids.end()) return it->second;
        if (max_net_id == std::numeric_limits<int>::max()) {
            throw std::invalid_argument("net id space exhausted");
        }
        int id = ++max_net_id;
        net_ids[name] = id;
        new_nets.push_back({id, name});
        return id;
    };

    for (std::size_t i = 0; i < edits.add_segments.size(); ++i) {
        const auto& seg = edits.add_segments[i];
        int nid = resolve_write_net(seg.net_name, seg.net_id);
        append_blocks.push_back(format_segment_sexpr(seg, i, indent, newline, uses_named_nets, nid));
    }
    for (std::size_t i = 0; i < edits.add_arcs.size(); ++i) {
        const auto& arc = edits.add_arcs[i];
        const int nid = resolve_write_net(arc.net_name, arc.net_id);
        append_blocks.push_back(format_segment_sexpr(arc, i, indent, newline, uses_named_nets, nid, &arc.mid_um));
    }
    ViaPlaceIndex removed_vias;
    std::set<std::string> drilled_ids;
    if (!edits.add_vias.empty()) {
        const std::set<std::size_t> removed(edits.remove_top_level_indices.begin(),
                                            edits.remove_top_level_indices.end());
        for (const KiCadVia& via : vias) {
            if (!removed.count(via.top_level_index)) continue;
            if (!via.protection_raw.empty() || via.has_tertiary_drill()) removed_vias.add(via);
            if (via.has_tertiary_drill() && !via.uuid.empty()) drilled_ids.insert(via.uuid);
        }
    }
    for (std::size_t i = 0; i < edits.add_vias.size(); ++i) {
        KiCadVia via = edits.add_vias[i];
        const auto* old = removed_vias.find(via);
        if (old && via.protection_raw.empty() && !via.protection.stated()) via.protection_raw = old->protection_raw;
        if (via.has_tertiary_drill()) {
            via.drill_geometry(copper_layer_names());
        } else if (drilled_ids.contains(via.uuid) || (old && old->has_tertiary_drill()) ||
                   (via.top_level_index < root.size() && root.items[via.top_level_index].find("tertiary_drill"))) {
            throw std::invalid_argument("via replacement loses a drill operation");
        }
        int nid = resolve_write_net(via.net_name, via.net_id);
        append_blocks.push_back(format_via_sexpr(via, i, indent, newline, uses_named_nets, nid));
    }
    for (std::size_t i = 0; i < edits.add_zones.size(); ++i) {
        const auto& zone = edits.add_zones[i];
        int nid = resolve_write_net(zone.net_name, zone.net_id);
        append_blocks.push_back(format_kicad_zone(zone, i, uses_named_nets, nid, indent, newline));
    }
    for (const auto& raw_elem : edits.append_raw_elements) {
        append_blocks.push_back(raw_elem);
    }

    if (!new_nets.empty()) {
        std::size_t net_insert_pos = root.byte_end > 0 ? root.byte_end - 1 : raw_text.size();
        bool found_net = false;
        for (std::size_t idx = root.items.size(); idx-- > 1;) {
            if (root.items[idx].is_list && root.items[idx].head() == "net") {
                net_insert_pos = root.items[idx].byte_end;
                found_net = true;
                break;
            }
        }
        if (!found_net) {
            for (std::size_t idx = root.items.size(); idx-- > 1;) {
                if (root.items[idx].is_list &&
                    (root.items[idx].head() == "setup" || root.items[idx].head() == "layers")) {
                    net_insert_pos = root.items[idx].byte_end;
                    break;
                }
            }
        }
        std::string block;
        for (const auto& nn : new_nets) {
            block += newline + indent + "(net " + std::to_string(nn.id) + " " +
                     quote_kicad_string(nn.name) + ")";
        }
        patches.push_back({net_insert_pos, net_insert_pos, std::move(block)});
    }

    if (!append_blocks.empty()) {
        // Insert before (embedded_fonts ...) if present, else right before closing ')'.
        std::size_t insert_pos = root.byte_end > 0 ? root.byte_end - 1 : raw_text.size();
        for (std::size_t idx = 1; idx < root.items.size(); ++idx) {
            if (root.items[idx].is_list && root.items[idx].head() == "embedded_fonts") {
                std::size_t ls = root.items[idx].byte_start;
                while (ls > 0 && (raw_text[ls - 1] == ' ' || raw_text[ls - 1] == '\t')) --ls;
                insert_pos = ls;
                break;
            }
        }
        std::string block;
        const bool needs_leading_nl = (insert_pos > 0 && raw_text[insert_pos - 1] != '\n');
        if (needs_leading_nl) block += newline;
        for (const auto& b : append_blocks) {
            block += b + newline;
        }
        patches.push_back({insert_pos, insert_pos, std::move(block)});
    }

    std::stable_sort(patches.begin(), patches.end(), [](const Patch& a, const Patch& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end < b.end;
    });
    for (std::size_t i = 1; i < patches.size(); ++i) {
        if (patches[i].start < patches[i - 1].end) {
            throw std::invalid_argument("overlapping byte-span patches in KiCadEditSet");
        }
    }

    std::string out;
    out.reserve(raw_text.size() + 256);
    std::size_t cursor = 0;
    for (const auto& p : patches) {
        out.append(raw_text, cursor, p.start - cursor);
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(raw_text, cursor, raw_text.size() - cursor);
    if (preview) detail::check_preview_output(*this, out);
    return out;
}

void write_kicad_pcb_file(const std::string& path, const KiCadPcb& pcb, const KiCadEditSet& edits) {
    const std::string bytes = pcb.write_with_edits(edits);
    std::ofstream os(path, std::ios::binary | std::ios::trunc);
    if (!os) throw std::runtime_error("cannot open file for writing: " + path);
    os.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!os) throw std::runtime_error("failed writing file: " + path);
}

KiCadClearanceCheckResult check_kicad_edit_clearance_preservation(const KiCadPcb& pcb, const KiCadEditSet& edits,
                                                                  double min_clearance_um) {
    KiCadClearanceCheckResult res;
    if (!(min_clearance_um > 0.0) || !std::isfinite(min_clearance_um)) return res;
    if (edits.add_segments.empty() && edits.add_arcs.empty() && edits.add_vias.empty()) return res;

    auto round_kicad = [](double um) -> double {
        const std::string s = format_mm(um);
        double mm = 0.0;
        const auto parsed = kr::from_chars_double(s.data(), s.data() + s.size(), mm);
        if (parsed.ec == std::errc{}) return mm * 1000.0;
        return std::round(um * 1000.0) / 1000.0;
    };
    auto round_pt = [&](Vec2 p) -> Vec2 { return {round_kicad(p.x), round_kicad(p.y)}; };
    auto to_pm = [](double um) -> std::int64_t { return static_cast<std::int64_t>(std::llround(um * 1e6)); };
    auto to_pm_pt = [&](Vec2 p) -> exact::Point { return {to_pm(p.x), to_pm(p.y)}; };
    auto valid_pm = [](double um) -> bool { return std::isfinite(um) && std::abs(um) <= 1e9; };

    auto exact_segs_clear = [&](Vec2 a, Vec2 b, double wa, Vec2 c, Vec2 d, double wb) -> bool {
        if (!valid_pm(a.x) || !valid_pm(a.y) || !valid_pm(b.x) || !valid_pm(b.y) ||
            !valid_pm(c.x) || !valid_pm(c.y) || !valid_pm(d.x) || !valid_pm(d.y)) {
            return dist_shape_shape(Shape::capsule(a, b, wa * 0.5), Shape::capsule(c, d, wb * 0.5)) >= min_clearance_um;
        }
        const exact::Point pa = to_pm_pt(a), pb = to_pm_pt(b), pc = to_pm_pt(c), pd = to_pm_pt(d);
        if (exact::crossing(pa, pb, pc, pd) != exact::Crossing::Apart) return false;
        const std::int64_t r_pm = to_pm(0.5 * (wa + wb) + min_clearance_um);
        if (r_pm <= 0) return true;
        if (exact::contact(pa, pb, pc, r_pm) == exact::Contact::Inside) return false;
        if (exact::contact(pa, pb, pd, r_pm) == exact::Contact::Inside) return false;
        if (exact::contact(pc, pd, pa, r_pm) == exact::Contact::Inside) return false;
        if (exact::contact(pc, pd, pb, r_pm) == exact::Contact::Inside) return false;
        return true;
    };
    auto exact_seg_circle_clear = [&](Vec2 a, Vec2 b, double wa, Vec2 c, double rc) -> bool {
        if (!valid_pm(a.x) || !valid_pm(a.y) || !valid_pm(b.x) || !valid_pm(b.y) ||
            !valid_pm(c.x) || !valid_pm(c.y)) {
            return dist_shape_shape(Shape::capsule(a, b, wa * 0.5), Shape::circle(c, rc)) >= min_clearance_um;
        }
        const std::int64_t r_pm = to_pm(0.5 * wa + rc + min_clearance_um);
        if (r_pm <= 0) return true;
        return exact::contact(to_pm_pt(a), to_pm_pt(b), to_pm_pt(c), r_pm) != exact::Contact::Inside;
    };
    auto arc_to_shape_gap = [](const KiCadArc& arc, const Shape& s) -> double {
        const double hr = arc.width_um * 0.5;
        if (s.kind == Shape::Kind::Circle) return std::max(0.0, arc.distance_um(s.a) - hr - s.r);
        if (s.kind == Shape::Kind::Capsule) {
            std::vector<double> crossings;
            return std::max(0.0, arc.edge_intersections(s.a, s.b, crossings) - hr - s.r);
        }
        if (s.kind == Shape::Kind::Polygon && !s.pts.empty()) {
            if (point_in_polygon(arc.start_um, s.pts) || point_in_polygon(arc.mid_um, s.pts) ||
                point_in_polygon(arc.end_um, s.pts)) {
                return 0.0;
            }
            double d = 1e300;
            std::vector<double> crossings;
            for (std::size_t i = 0; i < s.pts.size(); ++i) {
                d = std::min(d, arc.edge_intersections(s.pts[i], s.pts[(i + 1) % s.pts.size()], crossings));
            }
            return std::max(0.0, d - hr);
        }
        return 1e300;
    };

    struct Item {
        enum class Kind { Segment, Arc, Circle, ShapeOnly };
        Kind kind = Kind::Segment;
        std::string net;
        std::string layer;
        bool unchanged = true;
        Vec2 a{}, b{};
        double width = 0.0;
        double radius = 0.0;
        Shape src_shape;
        KiCadArc src_arc;
        Vec2 qa{}, qb{};
        double qwidth = 0.0;
        double qradius = 0.0;
        Shape out_shape;
        KiCadArc out_arc;
        Box bbox{};
    };

    std::set<std::size_t> removed(edits.remove_top_level_indices.begin(), edits.remove_top_level_indices.end());
    std::vector<Item> items;
    bool any_changed = false;

    auto add_seg = [&](const KiCadSegment& seg, bool is_new) {
        if (!(seg.width_um > 0.0) || seg.layer.empty()) return;
        Item it;
        it.kind = Item::Kind::Segment;
        it.net = seg.net_name;
        it.layer = seg.layer;
        it.a = seg.start_um;
        it.b = seg.end_um;
        it.width = seg.width_um;
        it.src_shape = Shape::capsule(it.a, it.b, it.width * 0.5);
        it.qa = is_new ? round_pt(it.a) : it.a;
        it.qb = is_new ? round_pt(it.b) : it.b;
        it.qwidth = is_new ? round_kicad(it.width) : it.width;
        it.out_shape = Shape::capsule(it.qa, it.qb, it.qwidth * 0.5);
        it.unchanged = !is_new || (to_pm(it.a.x) == to_pm(it.qa.x) && to_pm(it.a.y) == to_pm(it.qa.y) &&
                                   to_pm(it.b.x) == to_pm(it.qb.x) && to_pm(it.b.y) == to_pm(it.qb.y) &&
                                   to_pm(it.width) == to_pm(it.qwidth));
        if (!it.unchanged) any_changed = true;
        const Box sb = it.src_shape.bbox(), ob = it.out_shape.bbox();
        it.bbox = {std::min(sb.x0, ob.x0), std::min(sb.y0, ob.y0), std::max(sb.x1, ob.x1), std::max(sb.y1, ob.y1)};
        items.push_back(std::move(it));
    };

    auto add_arc = [&](const KiCadArc& arc, bool is_new) {
        if (!(arc.width_um > 0.0) || arc.layer.empty()) return;
        Item it;
        it.kind = Item::Kind::Arc;
        it.net = arc.net_name;
        it.layer = arc.layer;
        it.src_arc = arc;
        it.out_arc = arc;
        if (is_new) {
            it.out_arc.start_um = round_pt(arc.start_um);
            it.out_arc.mid_um = round_pt(arc.mid_um);
            it.out_arc.end_um = round_pt(arc.end_um);
            it.out_arc.width_um = round_kicad(arc.width_um);
        }
        it.unchanged = !is_new || (to_pm(arc.start_um.x) == to_pm(it.out_arc.start_um.x) &&
                                   to_pm(arc.start_um.y) == to_pm(it.out_arc.start_um.y) &&
                                   to_pm(arc.mid_um.x) == to_pm(it.out_arc.mid_um.x) &&
                                   to_pm(arc.mid_um.y) == to_pm(it.out_arc.mid_um.y) &&
                                   to_pm(arc.end_um.x) == to_pm(it.out_arc.end_um.x) &&
                                   to_pm(arc.end_um.y) == to_pm(it.out_arc.end_um.y) &&
                                   to_pm(arc.width_um) == to_pm(it.out_arc.width_um));
        if (!it.unchanged) any_changed = true;
        Box bb;
        bool has_bb = false;
        for (const auto& c : it.src_arc.chords(true)) {
            const Box cb = Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5).bbox();
            if (!has_bb) {
                bb = cb;
                has_bb = true;
            } else {
                bb = {std::min(bb.x0, cb.x0), std::min(bb.y0, cb.y0), std::max(bb.x1, cb.x1), std::max(bb.y1, cb.y1)};
            }
        }
        if (!has_bb) return;
        it.bbox = bb.inflated(1.0);
        items.push_back(std::move(it));
    };

    auto add_via = [&](const KiCadVia& via, bool is_new) {
        if (!(via.size_um > 0.0)) return;
        std::vector<std::string> vlayers = via.span_layers;
        if (is_new && via.has_tertiary_drill()) {
            const auto copper = pcb.copper_layer_names();
            const auto span = via.drill_geometry(copper).second;
            vlayers.assign(copper.begin() + span.from, copper.begin() + span.to + 1);
        }
        if (vlayers.empty()) {
            if (!via.start_layer.empty()) vlayers.push_back(via.start_layer);
            if (!via.end_layer.empty() && via.end_layer != via.start_layer) vlayers.push_back(via.end_layer);
        }
        const Vec2 qp = is_new ? round_pt(via.position_um) : via.position_um;
        const double qs = is_new ? round_kicad(via.size_um) : via.size_um;
        const bool unch = !is_new || (to_pm(via.position_um.x) == to_pm(qp.x) &&
                                      to_pm(via.position_um.y) == to_pm(qp.y) &&
                                      to_pm(via.size_um) == to_pm(qs));
        if (!unch) any_changed = true;
        for (const auto& lname : vlayers) {
            Item it;
            it.kind = Item::Kind::Circle;
            it.net = via.net_name;
            it.layer = lname;
            it.unchanged = unch;
            it.a = via.position_um;
            it.radius = via.size_um * 0.5;
            it.src_shape = Shape::circle(it.a, it.radius);
            it.qa = qp;
            it.qradius = qs * 0.5;
            it.out_shape = Shape::circle(it.qa, it.qradius);
            const Box sb = it.src_shape.bbox(), ob = it.out_shape.bbox();
            it.bbox = {std::min(sb.x0, ob.x0), std::min(sb.y0, ob.y0), std::max(sb.x1, ob.x1), std::max(sb.y1, ob.y1)};
            items.push_back(std::move(it));
        }
    };

    for (const auto& s : edits.add_segments) add_seg(s, true);
    for (const auto& a : edits.add_arcs) add_arc(a, true);
    for (const auto& v : edits.add_vias) add_via(v, true);
    if (!any_changed) return res;

    for (const auto& s : pcb.segments)
        if (removed.count(s.top_level_index) == 0) add_seg(s, false);
    for (const auto& a : pcb.arcs)
        if (removed.count(a.top_level_index) == 0) add_arc(a, false);
    for (const auto& v : pcb.vias)
        if (removed.count(v.top_level_index) == 0) add_via(v, false);
    for (const auto& fp : pcb.footprints) {
        if (removed.count(fp.top_level_index) != 0) continue;
        for (const auto& pad : fp.pads) {
            const Shape ps = pad.copper_shape_world();
            for (const auto& lname : pad.copper_layers) {
                Item it;
                it.kind = (ps.kind == Shape::Kind::Circle) ? Item::Kind::Circle : Item::Kind::ShapeOnly;
                it.net = pad.net_name;
                it.layer = lname;
                it.unchanged = true;
                it.src_shape = it.out_shape = ps;
                if (ps.kind == Shape::Kind::Circle) {
                    it.a = it.qa = ps.a;
                    it.radius = it.qradius = ps.r;
                }
                it.bbox = ps.bbox();
                items.push_back(std::move(it));
            }
        }
    }

    auto pair_gap = [&](const Item& x, const Item& y, bool use_out) -> double {
        if (x.kind == Item::Kind::Arc && y.kind == Item::Kind::Arc) {
            const KiCadArc& ax = use_out ? x.out_arc : x.src_arc;
            const KiCadArc& ay = use_out ? y.out_arc : y.src_arc;
            return std::max(0.0, ax.arc_distance_um(ay) - 0.5 * (ax.width_um + ay.width_um));
        }
        if (x.kind == Item::Kind::Arc) {
            return arc_to_shape_gap(use_out ? x.out_arc : x.src_arc, use_out ? y.out_shape : y.src_shape);
        }
        if (y.kind == Item::Kind::Arc) {
            return arc_to_shape_gap(use_out ? y.out_arc : y.src_arc, use_out ? x.out_shape : x.src_shape);
        }
        return dist_shape_shape(use_out ? x.out_shape : x.src_shape, use_out ? y.out_shape : y.src_shape);
    };

    auto pair_clear = [&](const Item& x, const Item& y, bool use_out) -> bool {
        if (x.kind == Item::Kind::Segment && y.kind == Item::Kind::Segment) {
            return use_out ? exact_segs_clear(x.qa, x.qb, x.qwidth, y.qa, y.qb, y.qwidth)
                           : exact_segs_clear(x.a, x.b, x.width, y.a, y.b, y.width);
        }
        if (x.kind == Item::Kind::Segment && y.kind == Item::Kind::Circle) {
            return use_out ? exact_seg_circle_clear(x.qa, x.qb, x.qwidth, y.qa, y.qradius)
                           : exact_seg_circle_clear(x.a, x.b, x.width, y.a, y.radius);
        }
        if (x.kind == Item::Kind::Circle && y.kind == Item::Kind::Segment) {
            return use_out ? exact_seg_circle_clear(y.qa, y.qb, y.qwidth, x.qa, x.qradius)
                           : exact_seg_circle_clear(y.a, y.b, y.width, x.a, x.radius);
        }
        return pair_gap(x, y, use_out) >= min_clearance_um - 1e-9;
    };

    auto hash_cell = [](std::int64_t cx, std::int64_t cy) -> uint64_t {
        uint64_t h = 0xcbf29ce484222325ULL;
        h ^= static_cast<uint64_t>(cx) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<uint64_t>(cy) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        return h;
    };

    constexpr double kCellUm = 2000.0;
    constexpr std::int64_t kMaxCells = 64;
    std::unordered_map<uint64_t, std::vector<std::size_t>> grid;
    std::vector<std::size_t> large_items;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const Box& bb = items[i].bbox;
        const double fx0 = std::floor(bb.x0 / kCellUm), fx1 = std::floor(bb.x1 / kCellUm);
        const double fy0 = std::floor(bb.y0 / kCellUm), fy1 = std::floor(bb.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > static_cast<double>(kMaxCells) ||
            fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            large_items.push_back(i);
            continue;
        }
        for (auto cx = static_cast<std::int64_t>(fx0); cx <= static_cast<std::int64_t>(fx1); ++cx)
            for (auto cy = static_cast<std::int64_t>(fy0); cy <= static_cast<std::int64_t>(fy1); ++cy)
                grid[hash_cell(cx, cy)].push_back(i);
    }

    auto test_pair = [&](std::size_t i, std::size_t j) {
        const Item& x = items[i];
        const Item& y = items[j];
        if (x.unchanged && y.unchanged) return;
        if (x.layer != y.layer) return;
        if (!x.net.empty() && x.net == y.net) return;
        if (x.net.empty() && y.net.empty()) return;
        const Box xb = x.bbox.inflated(min_clearance_um + 1.0);
        if (xb.x1 < y.bbox.x0 || y.bbox.x1 < xb.x0 || xb.y1 < y.bbox.y0 || y.bbox.y1 < xb.y0) return;

        if (!pair_clear(x, y, false)) return;
        if (pair_clear(x, y, true)) return;

        const double src_gap = pair_gap(x, y, false);
        const double out_gap = pair_gap(x, y, true);
        const double shortfall = min_clearance_um - out_gap;
        const double prev_shortfall = res.ok ? -1.0 : (res.required_clearance_um - res.worst_output_gap_um);
        if (res.ok || shortfall > prev_shortfall) {
            res.ok = false;
            res.worst_source_gap_um = src_gap;
            res.worst_output_gap_um = out_gap;
            res.required_clearance_um = min_clearance_um;
            std::ostringstream ss;
            ss << std::fixed << std::setprecision(6) << "KiCad PCB 1 nm rounding breaks clearance between '"
               << (x.net.empty() ? std::string("<pad>") : x.net) << "' and '"
               << (y.net.empty() ? std::string("<pad>") : y.net) << "' on " << x.layer << " (source " << src_gap
               << " um >= " << min_clearance_um << " um, output " << out_gap << " um)";
            res.reason = ss.str();
        }
    };

    std::vector<std::uint32_t> visited(items.size(), 0);
    std::uint32_t stamp = 0;
    const double query_pad = min_clearance_um + 2.0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].unchanged) continue;
        if (++stamp == 0) {
            std::fill(visited.begin(), visited.end(), 0u);
            stamp = 1;
        }
        visited[i] = stamp;
        const Box q = items[i].bbox.inflated(query_pad);
        const double fx0 = std::floor(q.x0 / kCellUm), fx1 = std::floor(q.x1 / kCellUm);
        const double fy0 = std::floor(q.y0 / kCellUm), fy1 = std::floor(q.y1 / kCellUm);
        const double span_cells = (fx1 - fx0 + 1.0) * (fy1 - fy0 + 1.0);
        if (!std::isfinite(span_cells) || span_cells > 1024.0 || fx0 < -2e9 || fx1 > 2e9 || fy0 < -2e9 || fy1 > 2e9) {
            for (std::size_t j = 0; j < items.size(); ++j) {
                if (j == i || (!items[j].unchanged && j < i)) continue;
                test_pair(i, j);
            }
            continue;
        }
        for (std::size_t j : large_items) {
            if (visited[j] == stamp) continue;
            visited[j] = stamp;
            if (!items[j].unchanged && j < i) continue;
            test_pair(i, j);
        }
        for (auto cx = static_cast<std::int64_t>(fx0); cx <= static_cast<std::int64_t>(fx1); ++cx) {
            for (auto cy = static_cast<std::int64_t>(fy0); cy <= static_cast<std::int64_t>(fy1); ++cy) {
                auto it = grid.find(hash_cell(cx, cy));
                if (it == grid.end()) continue;
                for (std::size_t j : it->second) {
                    if (visited[j] == stamp) continue;
                    visited[j] = stamp;
                    if (!items[j].unchanged && j < i) continue;
                    test_pair(i, j);
                }
            }
        }
    }
    return res;
}

KiCadZoneRings read_zone_rings(const KiCadSExpr& zone_node) {
    // The points in the file select the outline, and not the ring that this function makes from them.
    const auto is_point = [](const KiCadSExpr& n) { return n.is_list && (n.head() == "xy" || n.head() == "arc"); };
    const auto zone_point = [](const KiCadSExpr* n, int line) -> Vec2 {
        if (!n || n->size() < 3) throw ParseError("incomplete point in a KiCad zone polygon", line);
        return {n->number_at(1) * 1000.0, n->number_at(2) * 1000.0};
    };
    KiCadZoneRings rings;
    bool have_outline = false;
    for (const auto* polygon : zone_node.find_all("polygon")) {
        const auto* pts = polygon->find("pts");
        if (!pts || std::none_of(pts->items.begin(), pts->items.end(), is_point)) continue;
        std::vector<Vec2> ring;
        for (std::size_t k = 1; k < pts->size(); ++k) {
            const auto& pt = pts->items[k];
            if (!is_point(pt)) continue;
            if (pt.head() == "xy") {
                if (have_outline || pt.size() >= 3) ring.push_back(zone_point(&pt, pt.line));
            } else {
                // Like the Python reader, ignore an incomplete outline arc but reject a broken cutout.
                if (!have_outline && (!pt.find("start") || !pt.find("mid") || !pt.find("end"))) continue;
                KiCadArc arc;
                arc.start_um = zone_point(pt.find("start"), pt.line);
                arc.mid_um = zone_point(pt.find("mid"), pt.line);
                arc.end_um = zone_point(pt.find("end"), pt.line);
                if (have_outline || ring.empty() || norm(ring.back() - arc.start_um) > kZeroGap)
                    ring.push_back(arc.start_um);
                for (const auto& chord : arc.chords()) ring.push_back(chord.end_um);
            }
        }
        if (!have_outline) rings.outline_um = std::move(ring);
        else if (ring.size() >= 3) rings.cutouts_um.push_back(std::move(ring));
        have_outline = true;
    }
    return rings;
}

std::string deterministic_zone_uuid(std::string_view net_name, std::string_view layer_spec, std::size_t index) {
    std::ostringstream seed;
    seed << "hyperroute:zone|" << net_name << "|" << layer_spec << "|" << index;
    return uuid_v5_from_name(seed.str());
}

bool KiCadZone::on_layer(std::string_view layer) const {
    return std::find(layers.begin(), layers.end(), layer) != layers.end();
}

std::string format_kicad_zone(const KiCadZone& zone, std::size_t emit_index,
                              bool uses_named_nets, int net_id,
                              std::string_view indent, std::string_view newline) {
    std::string layer_spec;
    for (std::size_t i = 0; i < zone.layers.size(); ++i) {
        if (i > 0) layer_spec.push_back(',');
        layer_spec += zone.layers[i];
    }
    const std::string uuid = zone.uuid.empty()
                                 ? deterministic_zone_uuid(zone.net_name, layer_spec, emit_index)
                                 : zone.uuid;
    const std::string ind(indent);
    const std::string ind2 = ind + ind;
    const std::string ind3 = ind2 + ind;
    const std::string ind4 = ind3 + ind;
    const std::string nl(newline);
    const int emit_net_id = (net_id >= 0) ? net_id : std::max(0, zone.net_id);

    std::ostringstream os;
    os << ind << "(zone" << nl;
    if (uses_named_nets) {
        os << ind2 << "(net " << quote_kicad_string(zone.net_name) << ")" << nl;
    } else {
        os << ind2 << "(net " << emit_net_id << ")" << nl;
        os << ind2 << "(net_name " << quote_kicad_string(zone.net_name) << ")" << nl;
    }
    if (zone.layers.size() == 1) {
        os << ind2 << "(layer " << quote_kicad_string(zone.layers[0]) << ")" << nl;
    } else if (zone.layers.size() > 1) {
        os << ind2 << "(layers";
        for (const auto& l : zone.layers) os << " " << quote_kicad_string(l);
        os << ")" << nl;
    }
    os << ind2 << "(uuid " << quote_kicad_string(uuid) << ")" << nl;
    if (!zone.name.empty()) {
        os << ind2 << "(name " << quote_kicad_string(zone.name) << ")" << nl;
    }
    const double hatch_um = zone.hatch_pitch_um > 0.0 ? zone.hatch_pitch_um : 500.0;
    os << ind2 << "(hatch edge " << format_mm(hatch_um) << ")" << nl;
    os << ind2 << "(priority " << zone.priority << ")" << nl;
    os << ind2 << "(connect_pads";
    if (zone.connect_pads_mode == "yes" || zone.connect_pads_mode == "no" ||
        zone.connect_pads_mode == "thru_hole_only") {
        os << " " << zone.connect_pads_mode;
    }
    os << nl;
    os << ind3 << "(clearance " << format_mm(std::max(0.0, zone.clearance_um)) << ")" << nl;
    os << ind2 << ")" << nl;
    os << ind2 << "(min_thickness " << format_mm(std::max(10.0, zone.min_thickness_um)) << ")" << nl;
    os << ind2 << "(filled_areas_thickness no)" << nl;
    os << ind2 << "(fill" << nl;
    os << ind3 << "(thermal_gap " << format_mm(std::max(0.0, zone.thermal_gap_um)) << ")" << nl;
    os << ind3 << "(thermal_bridge_width " << format_mm(std::max(10.0, zone.thermal_bridge_width_um)) << ")" << nl;
    os << ind3 << "(island_removal_mode " << std::clamp(zone.island_removal_mode, 0, 2) << ")" << nl;
    os << ind2 << ")" << nl;
    auto write_ring = [&](const std::vector<Vec2>& ring) {
        os << ind2 << "(polygon" << nl;
        os << ind3 << "(pts";
        if (!ring.empty()) {
            os << nl << ind4;
            for (std::size_t i = 0; i < ring.size(); ++i) {
                if (i > 0) {
                    if ((i % 4u) == 0u) os << nl << ind4;
                    else os << " ";
                }
                os << "(xy " << format_mm(ring[i].x) << " " << format_mm(ring[i].y) << ")";
            }
            os << nl << ind3;
        }
        os << ")" << nl;
        os << ind2 << ")" << nl;
    };
    write_ring(zone.outline_um);
    for (const auto& ring : zone.cutouts_um) write_ring(ring);
    for (const auto& fp : zone.filled_polygons) {
        if (fp.pts_um.size() < 3) continue;
        const std::string& flayer = !fp.layer.empty()
                                        ? fp.layer
                                        : (!zone.layers.empty() ? zone.layers[0] : std::string("F.Cu"));
        os << ind2 << "(filled_polygon" << nl;
        os << ind3 << "(layer " << quote_kicad_string(flayer) << ")" << nl;
        if (fp.is_island) os << ind3 << "(island)" << nl;
        os << ind3 << "(pts" << nl << ind4;
        for (std::size_t i = 0; i < fp.pts_um.size(); ++i) {
            if (i > 0) {
                if ((i % 4u) == 0u) os << nl << ind4;
                else os << " ";
            }
            os << "(xy " << format_mm(fp.pts_um[i].x) << " " << format_mm(fp.pts_um[i].y) << ")";
        }
        os << nl << ind3 << ")" << nl;
        os << ind2 << ")" << nl;
    }
    os << ind << ")";
    return os.str();
}

// ---------------------------------------------------------------------------
// Project (.kicad_pro) and custom (.kicad_dru) design rules
// ---------------------------------------------------------------------------

const KiCadNetClass* KiCadDesignRules::find_net_class(std::string_view name) const {
    for (const auto& c : net_classes) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

std::vector<std::string> KiCadDesignRules::net_classes_for_net(std::string_view net_name) const {
    std::vector<std::string> found;
    auto add_unique = [&](const std::string& cls) {
        if (!cls.empty() && std::find(found.begin(), found.end(), cls) == found.end()) {
            found.push_back(cls);
        }
    };
    for (const auto& [net, classes] : netclass_assignments) {
        if (net == net_name) {
            for (const auto& c : classes) add_unique(c);
        }
    }
    for (const auto& p : netclass_patterns) {
        if (glob_match(p.pattern, std::string(net_name))) add_unique(p.netclass);
    }
    if (found.empty() && find_net_class("Default") != nullptr) {
        found.push_back("Default");
    }
    std::sort(found.begin(), found.end(), [&](const std::string& a, const std::string& b) {
        const auto* ca = find_net_class(a);
        const auto* cb = find_net_class(b);
        const int pa = ca ? ca->priority : 2147483647;
        const int pb = cb ? cb->priority : 2147483647;
        if (pa != pb) return pa < pb;
        return a < b;
    });
    return found;
}

KiCadDesignRules parse_kicad_project_rules(std::string_view json_text) {
    KiCadDesignRules rules;
    JsonVal root = JsonParser(json_text).parse();
    auto read_opt_mm = [](const JsonVal* obj, const char* key, std::optional<double>& dst) {
        if (!obj) return;
        double mm = 0.0;
        if (const auto* v = obj->get(key); v && v->as_double(mm)) {
            dst = mm * 1000.0;
        }
    };
    auto read_opt_bool = [](const JsonVal* obj, const char* key, std::optional<bool>& dst) {
        if (!obj) return;
        bool b = false;
        if (const auto* v = obj->get(key); v && v->as_bool(b)) dst = b;
    };

    if (const auto* board = root.get("board")) {
        if (const auto* ds = board->get("design_settings")) {
            if (const auto* r = ds->get("rules")) {
                for (const std::string key : {"min_clearance", "min_track_width"})
                    if (const auto* v = r->get(key)) rules.project_lines.emplace_back("board_rules." + key, v->line);
                read_opt_mm(r, "min_track_width", rules.board_rules.min_track_width_um);
                read_opt_mm(r, "min_clearance", rules.board_rules.min_clearance_um);
                read_opt_mm(r, "min_via_diameter", rules.board_rules.min_via_diameter_um);
                // KiCad writes min_through_hole_diameter and does not read min_via_drill.
                read_opt_mm(r, "min_via_drill", rules.board_rules.min_via_drill_um);
                read_opt_mm(r, "min_through_hole_diameter", rules.board_rules.min_via_drill_um);
                read_opt_mm(r, "min_via_annular_width", rules.board_rules.min_via_annular_width_um);
                read_opt_mm(r, "min_microvia_diameter", rules.board_rules.min_microvia_diameter_um);
                read_opt_mm(r, "min_microvia_drill", rules.board_rules.min_microvia_drill_um);
                read_opt_mm(r, "min_hole_clearance", rules.board_rules.min_hole_clearance_um);
                read_opt_mm(r, "min_hole_to_hole", rules.board_rules.min_hole_to_hole_um);
                read_opt_mm(r, "min_copper_edge_clearance", rules.board_rules.min_copper_edge_clearance_um);
                read_opt_bool(r, "allow_blind_buried_vias", rules.board_rules.allow_blind_buried_vias);
                read_opt_bool(r, "allow_microvias", rules.board_rules.allow_microvias);
                read_opt_bool(r, "use_height_for_length_calcs", rules.board_rules.use_height_for_length_calcs);
            }
            if (const auto* dpd = ds->get("diff_pair_dimensions"); dpd && dpd->type == JsonVal::Type::Array) {
                for (const auto& entry : dpd->arr) {
                    KiCadDiffPairDimension dim;
                    double v = 0.0;
                    if (const auto* w = entry.get("width"); w && w->as_double(v)) dim.width_um = v * 1000.0;
                    if (const auto* g = entry.get("gap"); g && g->as_double(v)) dim.gap_um = v * 1000.0;
                    if (const auto* vg = entry.get("via_gap"); vg && vg->as_double(v)) dim.via_gap_um = v * 1000.0;
                    if (dim.width_um > 0.0 || dim.gap_um > 0.0 || dim.via_gap_um > 0.0) {
                        rules.diff_pair_dimensions.push_back(dim);
                    }
                }
            }
        }
    }

    if (const auto* cs = root.get("component_class_settings")) {
        if (const auto* sheets = cs->get("sheet_component_classes")) {
            if (const auto* on = sheets->get("enabled")) on->as_bool(rules.sheet_component_classes);
        }
        if (const auto* added = cs->get("assignments"); added && added->type == JsonVal::Type::Array) {
            for (const auto& entry : added->arr) {
                std::string name;
                if (const auto* v = entry.get("component_class"); v && v->as_string(name) && !name.empty()) {
                    rules.project_component_classes.push_back(name);
                }
            }
        }
    }

    if (const auto* ns = root.get("net_settings")) {
        // Before version 3 KiCad replaces the pattern list with members in class order.
        const auto* meta = ns->get("meta");
        const auto* version = meta ? meta->get("version") : nullptr;
        double schema = 0;
        const bool legacy = version && version->as_double(schema) && (schema == 0 || schema == 1 || schema == 2);
        if (const auto* classes = ns->get("classes"); classes && classes->type == JsonVal::Type::Array) {
            for (const auto& c : classes->arr) {
                KiCadNetClass nc;
                if (const auto* nm = c.get("name")) nm->as_string(nc.name);
                double p = 2147483647.0;
                if (const auto* pr = c.get("priority"); pr && pr->as_double(p)) {
                    nc.priority = static_cast<int>(std::llround(p));
                }
                if (legacy && !nc.name.empty() && nc.name != "Default") {
                    nc.priority = static_cast<int>(rules.net_classes.size());
                    if (const auto* nets = c.get("nets"); nets && nets->type == JsonVal::Type::Array) {
                        for (const auto& net : nets->arr) {
                            if (net.type == JsonVal::Type::String && !net.sval.empty())
                                rules.netclass_patterns.push_back({net.sval, nc.name});
                        }
                    }
                }
                read_opt_mm(&c, "clearance", nc.clearance_um);
                read_opt_mm(&c, "track_width", nc.track_width_um);
                read_opt_mm(&c, "via_diameter", nc.via_diameter_um);
                read_opt_mm(&c, "via_drill", nc.via_drill_um);
                read_opt_mm(&c, "microvia_diameter", nc.microvia_diameter_um);
                read_opt_mm(&c, "microvia_drill", nc.microvia_drill_um);
                read_opt_mm(&c, "diff_pair_width", nc.diff_pair_width_um);
                read_opt_mm(&c, "diff_pair_gap", nc.diff_pair_gap_um);
                read_opt_mm(&c, "diff_pair_via_gap", nc.diff_pair_via_gap_um);
                if (const auto* tp = c.get("tuning_profile")) tp->as_string(nc.tuning_profile);
                if (!nc.name.empty()) {
                    rules.project_lines.emplace_back("net_class:" + nc.name, c.line);
                    rules.net_classes.push_back(std::move(nc));
                }
            }
        }
        if (const auto* pats = ns->get("netclass_patterns"); !legacy && pats && pats->type == JsonVal::Type::Array) {
            for (const auto& p : pats->arr) {
                KiCadNetClassPattern pat;
                if (const auto* s = p.get("pattern")) s->as_string(pat.pattern);
                if (const auto* c = p.get("netclass")) c->as_string(pat.netclass);
                if (!pat.pattern.empty() && !pat.netclass.empty()) {
                    rules.netclass_patterns.push_back(std::move(pat));
                }
            }
        }
        if (const auto* asg = ns->get("netclass_assignments"); asg && asg->type == JsonVal::Type::Object) {
            for (const auto& [net, val] : asg->obj) {
                std::vector<std::string> cls;
                if (val.type == JsonVal::Type::String) {
                    cls.push_back(val.sval);
                } else if (val.type == JsonVal::Type::Array) {
                    for (const auto& e : val.arr) {
                        if (e.type == JsonVal::Type::String) cls.push_back(e.sval);
                    }
                }
                if (!cls.empty()) rules.netclass_assignments.push_back({net, std::move(cls)});
            }
        }
    }
    return rules;
}

std::vector<KiCadDruRule> parse_kicad_dru_rules(std::string_view dru_text,
                                                std::vector<std::string>* warnings) {
    std::vector<KiCadDruRule> out;
    auto forms = parse_kicad_sexpr_list(dru_text);
    for (const auto& form : forms) {
        if (!form.is_list || form.head() != "rule" || form.size() < 2) continue;
        KiCadDruRule rule;
        rule.name = form.atom_at(1);
        rule.source_line = form.line;
        if (const auto* lf = form.find("layer"); lf && (lf->size() == 1 ||
            (!lf->items[1].is_list && lf->items[1].atom.empty()))) continue;
        if (const auto* lf = form.find("layer"); lf && lf->size() >= 2 && !lf->items[1].is_list) {
            rule.layer_filter = lf->items[1].atom;
            if (lf->items[1].quoted && (rule.layer_filter == "outer" || rule.layer_filter == "inner")) continue;
        }
        if (const auto* cond = form.find("condition"); cond && cond->size() >= 2 && !cond->items[1].is_list) {
            rule.condition = cond->items[1].atom;
        }
        if (const auto* sev = form.find("severity"); sev && sev->size() >= 2 && !sev->items[1].is_list) {
            rule.severity = sev->items[1].atom;
        }
        for (const auto* con : form.find_all("constraint")) {
            if (con->size() < 2 || con->items[1].is_list) continue;
            KiCadDruConstraint c;
            c.kind = con->items[1].atom;
            for (std::size_t k = 2; k < con->size(); ++k) {
                const auto& b = con->items[k];
                if (!b.is_list || b.size() < 2 || b.items[1].is_list) continue;
                const std::string& bk = b.head();
                const std::string& bv = b.items[1].atom;
                double ps = 0.0;
                double um = 0.0;
                if (parse_dru_time_ps(bv, ps)) {
                    if (bk == "min") c.min_ps = ps;
                    else if (bk == "opt") c.opt_ps = ps;
                    else if (bk == "max") c.max_ps = ps;
                } else if (parse_dru_length_um(bv, um)) {
                    if (bk == "min") c.min_um = um;
                    else if (bk == "opt") c.opt_um = um;
                    else if (bk == "max") c.max_um = um;
                } else if (warnings) {
                    warnings->push_back("rule '" + rule.name + "': unrecognized value '" + bv + "' in " + c.kind);
                }
            }
            rule.constraints.push_back(std::move(c));
        }
        out.push_back(std::move(rule));
    }
    return out;
}

static std::optional<std::string> read_companion(const std::filesystem::path& project) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::symlink_status(project, ec).type() == fs::file_type::not_found) return std::nullopt;
    const auto type = fs::status(project, ec).type();
    if (type == fs::file_type::directory)
        throw std::runtime_error("cannot read '" + project.string() + "': it is a directory");
    if (type != fs::file_type::regular)
        throw std::runtime_error("cannot read '" + project.string() + "': " +
                                 (ec ? ec.message() : "the path is not a regular file"));
    return read_file(project.string());
}

std::optional<std::string> load_companion_project(const std::string& pcb_path) {
    return read_companion(std::filesystem::path(pcb_path).replace_extension(".kicad_pro"));
}

KiCadDesignRules load_kicad_design_rules(const std::string& pcb_path) {
    KiCadDesignRules rules;
    const auto project = load_companion_project(pcb_path);
    if (project) rules = parse_kicad_project_rules(*project);
    rules.source_stem = std::filesystem::path(pcb_path).stem().string();
    const std::string dru = load_companion_dru_text(pcb_path, &rules.constraint_set_lines);
    rules.rule_waivers_json = read_companion(std::filesystem::path(pcb_path).replace_extension(".kr_waivers.json"));
    if (rules.rule_waivers_json) {
        auto digest = [](const std::optional<std::string>& file) {
            return file ? compute_board_digest_sha256(*file) : "-";
        };
        const auto native = read_companion(std::filesystem::path(pcb_path).replace_extension(".kicad_dru"));
        const auto sets = read_companion(std::filesystem::path(pcb_path).replace_extension(".kr_cset.json"));
        rules.project_revision = compute_board_digest_sha256(digest(project) + digest(native) + digest(sets));
        rules.rule_revision = compute_board_digest_sha256(dru);
    }
    rules.custom_rules = parse_kicad_dru_rules(dru, &rules.warnings);
    rules.placement_rules = parse_placement_rules(dru);
    return rules;
}

// ---------------------------------------------------------------------------
// Differential pair discovery, endpoint resolution, and lossless metadata
// ---------------------------------------------------------------------------

std::vector<DiffPairIntent> discover_diff_pairs_by_name(const KiCadPcb& pcb) {
    struct Convention {
        const char* label;
        const char* pos;
        const char* neg;
    };
    static constexpr Convention kConventions[] = {
        {"+/-", "+", "-"},
        {"_P/_N", "_P", "_N"},
        {"_p/_n", "_p", "_n"},
        {"_POS/_NEG", "_POS", "_NEG"},
        {"_pos/_neg", "_pos", "_neg"},
        {"_DP/_DN", "_DP", "_DN"},
        {"DP/DM", "DP", "DM"},
        {"_T/_C", "_T", "_C"},
        {"_t/_c", "_t", "_c"},
        {"P/N", "P", "N"},
    };

    std::set<std::string> net_names;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) net_names.insert(n.name);
    }

    std::set<std::string> claimed;
    std::vector<DiffPairIntent> pairs;

    for (const auto& conv : kConventions) {
        const std::string_view pos(conv.pos);
        const std::string_view neg(conv.neg);
        for (const auto& name : net_names) {
            if (claimed.count(name) || name.size() <= pos.size()) continue;
            if (!ends_with(name, pos)) continue;
            const std::string base = name.substr(0, name.size() - pos.size());
            if (base.empty()) continue;
            // For single-letter "P"/"N", require preceding char to be alphanumeric/digit and avoid
            // matching words ending in "P" unless the base looks like a signal stem (e.g., SCKP/SCKN).
            if (pos == "P" && base.size() < 2) continue;
            const std::string mate = base + std::string(neg);
            if (!net_names.count(mate) || claimed.count(mate)) continue;

            claimed.insert(name);
            claimed.insert(mate);

            DiffPairIntent intent;
            intent.name = base;
            intent.net_p = name;
            intent.net_n = mate;
            intent.identity_source = PairIdentitySource::NamingConvention;
            intent.naming_convention = conv.label;

            // Populate endpoints automatically only when each net has unambiguously 2 pads.
            const auto pads_p = pcb.pads_on_net(name);
            const auto pads_n = pcb.pads_on_net(mate);
            if (pads_p.size() == 2 && pads_n.size() == 2) {
                intent.source_p = endpoint_from_pad(*pads_p[0], std::nullopt);
                intent.load_p = endpoint_from_pad(*pads_p[1], std::nullopt);
                // Match N source to same footprint as P source when possible.
                if (pads_n[1]->footprint_ref == pads_p[0]->footprint_ref &&
                    pads_n[0]->footprint_ref != pads_p[0]->footprint_ref) {
                    intent.source_n = endpoint_from_pad(*pads_n[1], std::nullopt);
                    intent.load_n = endpoint_from_pad(*pads_n[0], std::nullopt);
                } else {
                    intent.source_n = endpoint_from_pad(*pads_n[0], std::nullopt);
                    intent.load_n = endpoint_from_pad(*pads_n[1], std::nullopt);
                }
            }
            pairs.push_back(std::move(intent));
        }
    }

    std::sort(pairs.begin(), pairs.end(), [](const DiffPairIntent& a, const DiffPairIntent& b) {
        return a.name < b.name;
    });
    return pairs;
}

bool resolve_pair_endpoints(const KiCadPcb& pcb, DiffPairIntent& intent,
                            std::vector<std::string>* errors) {
    bool ok = true;
    auto resolve_leg = [&](const std::string& leg_label, const std::string& net_name,
                           std::optional<DiffPairEndpoint>& src,
                           std::optional<DiffPairEndpoint>& dst) {
        const auto pads = pcb.pads_on_net(net_name);
        if (pads.empty()) {
            if (errors) errors->push_back("leg " + leg_label + " net '" + net_name + "' has no pads on board");
            ok = false;
            return;
        }
        auto resolve_one = [&](const char* role, std::optional<DiffPairEndpoint>& ep) -> const KiCadPad* {
            if (!ep) return nullptr;
            for (const auto* p : pads) {
                if (pad_matches_endpoint_spec(*p, *ep)) {
                    ep = endpoint_from_pad(*p, ep);
                    return p;
                }
            }
            if (errors) {
                errors->push_back("leg " + leg_label + " " + role + " pad (" + ep->footprint_ref +
                                  ":" + ep->pad_number + ") not found on net '" + net_name + "'");
            }
            ok = false;
            return nullptr;
        };

        const KiCadPad* p_src = resolve_one("source", src);
        const KiCadPad* p_dst = resolve_one("load", dst);
        if (!src && !dst) {
            if (pads.size() == 2) {
                src = endpoint_from_pad(*pads[0], std::nullopt);
                dst = endpoint_from_pad(*pads[1], std::nullopt);
            } else {
                if (errors) {
                    errors->push_back("leg " + leg_label + " net '" + net_name + "' has " +
                                      std::to_string(pads.size()) +
                                      " pads; explicit source and load endpoints are required");
                }
                ok = false;
            }
        } else if (!src && p_dst && pads.size() == 2) {
            const KiCadPad* other = (pads[0] == p_dst) ? pads[1] : pads[0];
            src = endpoint_from_pad(*other, std::nullopt);
        } else if (!dst && p_src && pads.size() == 2) {
            const KiCadPad* other = (pads[0] == p_src) ? pads[1] : pads[0];
            dst = endpoint_from_pad(*other, std::nullopt);
        } else if (!src || !dst) {
            if (errors) {
                errors->push_back("leg " + leg_label + " net '" + net_name +
                                  "' is missing explicit source or load endpoint");
            }
            ok = false;
        }
    };

    resolve_leg("P", intent.net_p, intent.source_p, intent.load_p);
    resolve_leg("N", intent.net_n, intent.source_n, intent.load_n);
    return ok;
}

KiCadBoardProperty encode_pair_intent_property(const DiffPairIntent& intent) {
    std::ostringstream os;
    os << "(hr_diff_pair (version 1)";
    os << " (name " << quote_kicad_string(intent.name) << ")";
    os << " (net_p " << quote_kicad_string(intent.net_p) << ")";
    os << " (net_n " << quote_kicad_string(intent.net_n) << ")";
    os << " (identity_source "
       << (intent.identity_source == PairIdentitySource::Explicit ? "explicit" : "naming_convention") << ")";
    if (!intent.naming_convention.empty()) {
        os << " (naming_convention " << quote_kicad_string(intent.naming_convention) << ")";
    }

    auto write_ep = [&](const char* tag, const std::optional<DiffPairEndpoint>& ep) {
        if (!ep) return;
        os << " (" << tag << " (ref " << quote_kicad_string(ep->footprint_ref) << ") (pad "
           << quote_kicad_string(ep->pad_number) << ")";
        if (!ep->pad_uuid.empty()) os << " (uuid " << quote_kicad_string(ep->pad_uuid) << ")";
        if (ep->package_length_um) os << " (package_length_um " << format_um(*ep->package_length_um) << ")";
        if (ep->package_delay_ps) os << " (package_delay_ps " << format_clean_double(*ep->package_delay_ps, 4) << ")";
        os << ")";
    };
    write_ep("source_p", intent.source_p);
    write_ep("load_p", intent.load_p);
    write_ep("source_n", intent.source_n);
    write_ep("load_n", intent.load_n);

    if (intent.preferred_width_um) os << " (preferred_width_um " << format_um(*intent.preferred_width_um) << ")";
    if (intent.preferred_gap_um) os << " (preferred_gap_um " << format_um(*intent.preferred_gap_um) << ")";
    if (intent.preferred_via_gap_um) os << " (preferred_via_gap_um " << format_um(*intent.preferred_via_gap_um) << ")";
    if (intent.max_width_um) os << " (max_width_um " << format_um(*intent.max_width_um) << ")";
    if (intent.max_gap_um) os << " (max_gap_um " << format_um(*intent.max_gap_um) << ")";
    if (intent.strict_preference) os << " (strict_preference yes)";

    if (!intent.allowed_layers.empty()) {
        os << " (allowed_layers";
        for (const auto& l : intent.allowed_layers) os << " " << quote_kicad_string(l);
        os << ")";
    }
    for (const auto& pt : intent.permitted_transitions) {
        os << " (permitted_transition (from " << quote_kicad_string(pt.from_layer) << ") (to "
           << quote_kicad_string(pt.to_layer) << ") (type " << quote_kicad_string(pt.via_type) << ")";
        if (pt.diameter_um) os << " (diameter_um " << format_um(*pt.diameter_um) << ")";
        if (pt.drill_um) os << " (drill_um " << format_um(*pt.drill_um) << ")";
        os << ")";
    }
    if (!intent.reference_layers.empty()) {
        os << " (reference_layers";
        for (const auto& l : intent.reference_layers) os << " " << quote_kicad_string(l);
        os << ")";
    }
    if (!intent.reference_nets.empty()) {
        os << " (reference_nets";
        for (const auto& n : intent.reference_nets) os << " " << quote_kicad_string(n);
        os << ")";
    }
    if (intent.budgets.diff_impedance_ohm) {
        os << " (diff_impedance_ohm " << format_clean_double(*intent.budgets.diff_impedance_ohm, 4) << ")";
    }
    if (intent.budgets.diff_impedance_tolerance_ohm) {
        os << " (diff_impedance_tolerance_ohm "
           << format_clean_double(*intent.budgets.diff_impedance_tolerance_ohm, 4) << ")";
    }
    if (intent.budgets.skew_limit_ps) {
        os << " (skew_limit_ps " << format_clean_double(*intent.budgets.skew_limit_ps, 4) << ")";
    }
    if (intent.budgets.skew_limit_um) {
        os << " (skew_limit_um " << format_um(*intent.budgets.skew_limit_um) << ")";
    }
    if (intent.budgets.uncoupled_length_limit_um) {
        os << " (uncoupled_length_limit_um " << format_um(*intent.budgets.uncoupled_length_limit_um) << ")";
    }
    if (intent.budgets.edge_rate_ps) {
        os << " (edge_rate_ps " << format_clean_double(*intent.budgets.edge_rate_ps, 4) << ")";
    }
    if (intent.trunk_limits.trunk_width_um) {
        os << " (trunk_width_um " << format_um(*intent.trunk_limits.trunk_width_um) << ")";
    }
    if (intent.trunk_limits.trunk_gap_um) {
        os << " (trunk_gap_um " << format_um(*intent.trunk_limits.trunk_gap_um) << ")";
    }
    if (intent.trunk_limits.breakout_width_um) {
        os << " (breakout_width_um " << format_um(*intent.trunk_limits.breakout_width_um) << ")";
    }
    if (intent.trunk_limits.max_breakout_um) {
        os << " (max_breakout_um " << format_um(*intent.trunk_limits.max_breakout_um) << ")";
    }
    if (intent.trunk_limits.max_leg_length_um) {
        os << " (max_leg_length_um " << format_um(*intent.trunk_limits.max_leg_length_um) << ")";
    }
    if (intent.trunk_limits.narrow_leg_layers_specified) {
        os << " (narrow_leg_layers";
        for (const auto& l : intent.trunk_limits.narrow_leg_layers) os << " " << quote_kicad_string(l);
        os << ")";
    }
    if (intent.trunk_limits.max_narrow_share) {
        os << " (max_narrow_share " << format_clean_double(*intent.trunk_limits.max_narrow_share, 6) << ")";
    }
    os << ")";

    KiCadBoardProperty prop;
    prop.key = pair_property_key(intent.name);
    prop.value = os.str();
    return prop;
}

std::optional<DiffPairIntent> decode_pair_intent_property(const KiCadBoardProperty& prop,
                                                          std::string* error) {
    if (!starts_with(prop.key, "hyperroute.diff_pair.")) return std::nullopt;
    try {
        KiCadSExpr root = parse_kicad_sexpr(prop.value);
        if (root.head() != "hr_diff_pair") {
            if (error) *error = "property '" + prop.key + "' does not start with (hr_diff_pair ...)";
            return std::nullopt;
        }
        DiffPairIntent out;
        if (const auto* n = root.find("name"); n && n->size() >= 2) out.name = n->atom_at(1);
        if (const auto* p = root.find("net_p"); p && p->size() >= 2) out.net_p = p->atom_at(1);
        if (const auto* n = root.find("net_n"); n && n->size() >= 2) out.net_n = n->atom_at(1);
        if (const auto* src = root.find("identity_source"); src && src->size() >= 2) {
            out.identity_source = (src->atom_at(1) == "naming_convention")
                                      ? PairIdentitySource::NamingConvention
                                      : PairIdentitySource::Explicit;
        }
        if (const auto* nc = root.find("naming_convention"); nc && nc->size() >= 2) {
            out.naming_convention = nc->atom_at(1);
        }

        auto read_ep = [&](const char* tag, std::optional<DiffPairEndpoint>& dst) {
            const auto* n = root.find(tag);
            if (!n) return;
            DiffPairEndpoint ep;
            if (const auto* r = n->find("ref"); r && r->size() >= 2) ep.footprint_ref = r->atom_at(1);
            if (const auto* p = n->find("pad"); p && p->size() >= 2) ep.pad_number = p->atom_at(1);
            if (const auto* u = n->find("uuid"); u && u->size() >= 2) ep.pad_uuid = u->atom_at(1);
            if (const auto* pl = n->find("package_length_um"); pl && pl->size() >= 2) {
                ep.package_length_um = pl->number_at(1);
            }
            if (const auto* pd = n->find("package_delay_ps"); pd && pd->size() >= 2) {
                ep.package_delay_ps = pd->number_at(1);
            }
            dst = std::move(ep);
        };
        read_ep("source_p", out.source_p);
        read_ep("load_p", out.load_p);
        read_ep("source_n", out.source_n);
        read_ep("load_n", out.load_n);

        auto read_opt = [&](const char* tag, std::optional<double>& dst) {
            if (const auto* n = root.find(tag); n && n->size() >= 2) dst = n->number_at(1);
        };
        read_opt("preferred_width_um", out.preferred_width_um);
        read_opt("preferred_gap_um", out.preferred_gap_um);
        read_opt("preferred_via_gap_um", out.preferred_via_gap_um);
        read_opt("max_width_um", out.max_width_um);
        read_opt("max_gap_um", out.max_gap_um);
        if (const auto* sp = root.find("strict_preference"); sp && sp->size() >= 2) {
            parse_yes_no(sp->atom_at(1), out.strict_preference);
        }
        if (const auto* al = root.find("allowed_layers")) {
            for (std::size_t i = 1; i < al->size(); ++i) out.allowed_layers.push_back(al->atom_at(i));
        }
        for (const auto* pt_node : root.find_all("permitted_transition")) {
            PermittedViaTransition pt;
            if (const auto* f = pt_node->find("from"); f && f->size() >= 2) pt.from_layer = f->atom_at(1);
            if (const auto* t = pt_node->find("to"); t && t->size() >= 2) pt.to_layer = t->atom_at(1);
            if (const auto* ty = pt_node->find("type"); ty && ty->size() >= 2) pt.via_type = ty->atom_at(1);
            if (const auto* d = pt_node->find("diameter_um"); d && d->size() >= 2) pt.diameter_um = d->number_at(1);
            if (const auto* dr = pt_node->find("drill_um"); dr && dr->size() >= 2) pt.drill_um = dr->number_at(1);
            out.permitted_transitions.push_back(std::move(pt));
        }
        if (const auto* rl = root.find("reference_layers")) {
            for (std::size_t i = 1; i < rl->size(); ++i) out.reference_layers.push_back(rl->atom_at(i));
            if (!out.reference_layers.empty()) out.reference_source = ReferenceLayerSource::Explicit;
        }
        if (const auto* rn = root.find("reference_nets")) {
            for (std::size_t i = 1; i < rn->size(); ++i) out.reference_nets.push_back(rn->atom_at(i));
        }
        read_opt("diff_impedance_ohm", out.budgets.diff_impedance_ohm);
        read_opt("diff_impedance_tolerance_ohm", out.budgets.diff_impedance_tolerance_ohm);
        read_opt("skew_limit_ps", out.budgets.skew_limit_ps);
        read_opt("skew_limit_um", out.budgets.skew_limit_um);
        read_opt("uncoupled_length_limit_um", out.budgets.uncoupled_length_limit_um);
        read_opt("edge_rate_ps", out.budgets.edge_rate_ps);
        read_opt("trunk_width_um", out.trunk_limits.trunk_width_um);
        read_opt("trunk_gap_um", out.trunk_limits.trunk_gap_um);
        read_opt("breakout_width_um", out.trunk_limits.breakout_width_um);
        read_opt("max_breakout_um", out.trunk_limits.max_breakout_um);
        read_opt("max_leg_length_um", out.trunk_limits.max_leg_length_um);
        read_opt("max_narrow_share", out.trunk_limits.max_narrow_share);
        if (const auto* nll = root.find("narrow_leg_layers")) {
            out.trunk_limits.narrow_leg_layers_specified = true;
            for (std::size_t i = 1; i < nll->size(); ++i) {
                out.trunk_limits.narrow_leg_layers.push_back(nll->atom_at(i));
            }
        }
        return out;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return std::nullopt;
    }
}

std::vector<DiffPairIntent> read_pair_intents_from_pcb(const KiCadPcb& pcb,
                                                       std::vector<std::string>* warnings) {
    std::vector<DiffPairIntent> out;
    for (const auto& prop : pcb.properties) {
        if (!starts_with(prop.key, "hyperroute.diff_pair.")) continue;
        std::string err;
        auto intent = decode_pair_intent_property(prop, &err);
        if (intent) {
            resolve_pair_endpoints(pcb, *intent, nullptr);
            out.push_back(std::move(*intent));
        } else if (warnings) {
            warnings->push_back("failed to decode property '" + prop.key + "': " + err);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Rule & floor resolution (before search)
// ---------------------------------------------------------------------------

ResolvedPairRules resolve_diff_pair_rules(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                          const KiCadDesignRules& rules, std::string_view layer) {
    ResolvedPairRules res;
    res.layer = std::string(layer);

    const std::vector<std::string> candidate_layers =
        !layer.empty() ? std::vector<std::string>{std::string(layer)}
                       : (intent.allowed_layers.empty() ? pcb.copper_layer_names() : intent.allowed_layers);

    auto resolve_leg = [&](const std::string& net_name, ResolvedLegRules& leg) {
        leg.net_name = net_name;
        leg.net_classes = rules.net_classes_for_net(net_name);

        // Track floor, requested/nominal, and ceiling with provenance.
        double w_floor = 0.0;
        std::string w_floor_src;
        std::optional<double> w_ceil;
        std::string w_ceil_src;
        std::optional<double> w_req;
        std::string w_req_src;

        double c_floor = 0.0;
        std::string c_floor_src;
        std::optional<double> c_ceil;
        std::string c_ceil_src;

        double g_floor = 0.0;
        std::string g_floor_src;
        std::optional<double> g_ceil;
        std::string g_ceil_src;
        std::optional<double> g_req;
        std::string g_req_src;

        auto raise_floor = [](double& cur, std::string& cur_src, double v, const std::string& src) {
            if (v > cur + kEpsUm) {
                cur = v;
                cur_src = src;
            }
        };
        auto tighten_ceil = [](std::optional<double>& cur, std::string& cur_src, double v, const std::string& src) {
            if (!cur || v < *cur - kEpsUm) {
                cur = v;
                cur_src = src;
            }
        };

        // 1. Pair intent preferences and hard limits
        if (intent.trunk_limits.trunk_width_um) {
            w_req = *intent.trunk_limits.trunk_width_um;
            w_req_src = "pair trunk width";
        } else if (intent.preferred_width_um) {
            w_req = *intent.preferred_width_um;
            w_req_src = "pair preference";
        }
        if (intent.trunk_limits.trunk_gap_um) {
            g_req = *intent.trunk_limits.trunk_gap_um;
            g_req_src = "pair trunk gap";
        } else if (intent.preferred_gap_um) {
            g_req = *intent.preferred_gap_um;
            g_req_src = "pair preference";
        }
        if (intent.max_width_um) {
            tighten_ceil(w_ceil, w_ceil_src, *intent.max_width_um, "pair hard limit (max_width)");
        }
        if (intent.max_gap_um) {
            tighten_ceil(g_ceil, g_ceil_src, *intent.max_gap_um, "pair hard limit (max_gap)");
        }

        // 2. Board-wide minimums from .kicad_pro
        if (rules.board_rules.min_track_width_um && *rules.board_rules.min_track_width_um > 0.0) {
            raise_floor(w_floor, w_floor_src, *rules.board_rules.min_track_width_um,
                        "board minimum (min_track_width)");
        }
        if (rules.board_rules.min_clearance_um && *rules.board_rules.min_clearance_um > 0.0) {
            raise_floor(c_floor, c_floor_src, *rules.board_rules.min_clearance_um,
                        "board minimum (min_clearance)");
            raise_floor(g_floor, g_floor_src, *rules.board_rules.min_clearance_um,
                        "board minimum (min_clearance)");
        }

        // 3. Net-class rules (priority ordered; clearances always tighten floors; diff_pair widths/gaps
        //    provide class defaults when no explicit pair preference was given)
        for (const auto& cls_name : leg.net_classes) {
            const auto* nc = rules.find_net_class(cls_name);
            if (!nc) continue;
            if (nc->clearance_um && *nc->clearance_um > 0.0) {
                raise_floor(c_floor, c_floor_src, *nc->clearance_um, "net class '" + cls_name + "' (clearance)");
                raise_floor(g_floor, g_floor_src, *nc->clearance_um, "net class '" + cls_name + "' (clearance)");
            }
            if (!w_req) {
                if (nc->diff_pair_width_um && *nc->diff_pair_width_um > 0.0) {
                    w_req = *nc->diff_pair_width_um;
                    w_req_src = "net class '" + cls_name + "' (diff_pair_width)";
                } else if (nc->track_width_um && *nc->track_width_um > 0.0) {
                    w_req = *nc->track_width_um;
                    w_req_src = "net class '" + cls_name + "' (track_width)";
                }
            }
            if (!g_req && nc->diff_pair_gap_um && *nc->diff_pair_gap_um > 0.0) {
                g_req = *nc->diff_pair_gap_um;
                g_req_src = "net class '" + cls_name + "' (diff_pair_gap)";
            }
        }
        if (!rules.diff_pair_dimensions.empty()) {
            const auto& d0 = rules.diff_pair_dimensions[0];
            if (!w_req && d0.width_um > 0.0) {
                w_req = d0.width_um;
                w_req_src = "project diff_pair_dimensions (width)";
            }
            if (!g_req && d0.gap_um > 0.0) {
                g_req = d0.gap_um;
                g_req_src = "project diff_pair_dimensions (gap)";
            }
        }

        // 4. Structured per-layer constraints
        for (const auto& lc : rules.layer_constraints) {
            const LayerFilterScope scope = layer_filter_scope(pcb, lc.layer_pattern, layer, candidate_layers);
            if (scope == LayerFilterScope::None) continue;
            if (!lc.net_pattern.empty() && !glob_match(lc.net_pattern, net_name)) continue;
            if (!lc.net_class_pattern.empty()) {
                bool any_cls = false;
                for (const auto& cn : leg.net_classes) {
                    if (class_matches(lc.net_class_pattern, cn)) {
                        any_cls = true;
                        break;
                    }
                }
                if (!any_cls) continue;
            }
            const std::string label = lc.name.empty() ? ("layer '" + lc.layer_pattern + "'") : lc.name;
            if (scope == LayerFilterScope::Partial) {
                res.notes.push_back("layer rule '" + label + "' applies only to layer filter '" +
                                    lc.layer_pattern + "'; resolve per layer for layer-specific limits");
                continue;
            }
            if (lc.min_width_um && *lc.min_width_um > 0.0) {
                raise_floor(w_floor, w_floor_src, *lc.min_width_um, "layer rule '" + label + "' (min_width)");
            }
            if (lc.max_width_um) {
                tighten_ceil(w_ceil, w_ceil_src, *lc.max_width_um, "layer rule '" + label + "' (max_width)");
            }
            if (!w_req && lc.opt_width_um && *lc.opt_width_um > 0.0) {
                w_req = *lc.opt_width_um;
                w_req_src = "layer rule '" + label + "' (opt_width)";
            }
            if (lc.min_clearance_um && *lc.min_clearance_um > 0.0) {
                raise_floor(c_floor, c_floor_src, *lc.min_clearance_um, "layer rule '" + label + "' (min_clearance)");
                raise_floor(g_floor, g_floor_src, *lc.min_clearance_um, "layer rule '" + label + "' (min_clearance)");
            }
            if (lc.min_gap_um && *lc.min_gap_um > 0.0) {
                raise_floor(g_floor, g_floor_src, *lc.min_gap_um, "layer rule '" + label + "' (min_gap)");
            }
            if (lc.max_gap_um) {
                tighten_ceil(g_ceil, g_ceil_src, *lc.max_gap_um, "layer rule '" + label + "' (max_gap)");
            }
            if (!g_req && lc.opt_gap_um && *lc.opt_gap_um > 0.0) {
                g_req = *lc.opt_gap_um;
                g_req_src = "layer rule '" + label + "' (opt_gap)";
            }
        }

        // 5. Custom .kicad_dru rules
        DruEvalContext ctx{pcb};
        ctx.net_name = net_name;
        ctx.net_classes = leg.net_classes;
        ctx.pair_name = intent.name;
        ctx.net_p = intent.net_p;
        ctx.net_n = intent.net_n;
        ctx.layer = std::string(layer);
        ctx.candidate_layers = candidate_layers;
        ctx.object_type = "Track";
        ctx.peer_type = "Track";
        ctx.is_diff_pair = true;

        for (const auto& dr : rules.custom_rules) {
            if (dr.severity == "ignore") continue;
            const LayerFilterScope scope = layer_filter_scope(pcb, dr.layer_filter, layer, candidate_layers);
            if (scope == LayerFilterScope::None) continue;
            const auto toks = tokenize_dru_condition(dr.condition);
            const Tri match = DruConditionEval(toks, ctx).eval();
            if (match == Tri::False) continue;
            if (match == Tri::Unknown) {
                res.notes.push_back("custom rule '" + dr.name + "' condition '" + dr.condition +
                                    "' could not be resolved statically for net '" + net_name + "'");
                continue;
            }
            if (scope == LayerFilterScope::Partial) {
                res.notes.push_back("custom rule '" + dr.name + "' is scoped to layer '" +
                                    dr.layer_filter + "'; resolve per layer for layer-specific limits");
                continue;
            }
            for (const auto& c : dr.constraints) {
                if (c.kind == "track_width") {
                    if (c.min_um && *c.min_um > 0.0) {
                        raise_floor(w_floor, w_floor_src, *c.min_um,
                                    "custom rule '" + dr.name + "' (track_width min)");
                    }
                    if (c.max_um) {
                        tighten_ceil(w_ceil, w_ceil_src, *c.max_um,
                                     "custom rule '" + dr.name + "' (track_width max)");
                    }
                    if (!w_req && c.opt_um && *c.opt_um > 0.0) {
                        w_req = *c.opt_um;
                        w_req_src = "custom rule '" + dr.name + "' (track_width opt)";
                    }
                } else if (c.kind == "diff_pair_gap") {
                    if (c.min_um && *c.min_um > 0.0) {
                        raise_floor(g_floor, g_floor_src, *c.min_um,
                                    "custom rule '" + dr.name + "' (diff_pair_gap min)");
                    }
                    if (c.max_um) {
                        tighten_ceil(g_ceil, g_ceil_src, *c.max_um,
                                     "custom rule '" + dr.name + "' (diff_pair_gap max)");
                    }
                    if (!g_req && c.opt_um && *c.opt_um > 0.0) {
                        g_req = *c.opt_um;
                        g_req_src = "custom rule '" + dr.name + "' (diff_pair_gap opt)";
                    }
                } else if (c.kind == "clearance") {
                    if (c.min_um && *c.min_um > 0.0) {
                        raise_floor(c_floor, c_floor_src, *c.min_um,
                                    "custom rule '" + dr.name + "' (clearance min)");
                        raise_floor(g_floor, g_floor_src, *c.min_um,
                                    "custom rule '" + dr.name + "' (clearance min)");
                    }
                    if (c.max_um) {
                        tighten_ceil(c_ceil, c_ceil_src, *c.max_um,
                                     "custom rule '" + dr.name + "' (clearance max)");
                    }
                }
            }
        }

        auto finalize_dim = [&](const char* dim_name, ResolvedRuleValue& dst,
                                std::optional<double> req, const std::string& req_src,
                                double floor_v, const std::string& floor_src,
                                std::optional<double> ceil_v, const std::string& ceil_src) {
            dst.requested_um = req;
            dst.floor_um = floor_v;
            dst.floor_source = floor_src;
            dst.ceiling_um = ceil_v;
            dst.ceiling_source = ceil_src;
            if (req) {
                dst.effective_um = *req;
                dst.source = req_src;
            } else {
                dst.effective_um = floor_v;
                dst.source = floor_src;
            }
            if (floor_v > dst.effective_um + kEpsUm) {
                if (intent.strict_preference && req) {
                    res.ok = false;
                    res.hard_limit_conflicts.push_back(
                        std::string("leg '") + net_name + "' requested " + dim_name + " " +
                        format_um(*req) + " um (" + req_src + ") violates floor " +
                        format_um(floor_v) + " um (" + floor_src + ") under strict preference");
                } else {
                    res.notes.push_back(std::string("leg '") + net_name + "' " + dim_name + " raised from " +
                                        format_um(dst.effective_um) + " um (" + dst.source + ") to " +
                                        format_um(floor_v) + " um by " + floor_src);
                }
                dst.effective_um = floor_v;
                dst.source = floor_src;
                dst.raised_by_floor = true;
            }
            if (ceil_v && floor_v > *ceil_v + kEpsUm) {
                res.ok = false;
                res.hard_limit_conflicts.push_back(
                    std::string("incompatible ") + dim_name + " hard limits on leg '" + net_name +
                    "': minimum floor " + format_um(floor_v) + " um (" + floor_src +
                    ") exceeds hard maximum " + format_um(*ceil_v) + " um (" + ceil_src + ")");
            } else if (ceil_v && dst.effective_um > *ceil_v + kEpsUm) {
                if (intent.strict_preference && req) {
                    res.ok = false;
                    res.hard_limit_conflicts.push_back(
                        std::string("leg '") + net_name + "' requested " + dim_name + " " +
                        format_um(*req) + " um exceeds hard maximum " + format_um(*ceil_v) +
                        " um (" + ceil_src + ") under strict preference");
                } else {
                    res.notes.push_back(std::string("leg '") + net_name + "' " + dim_name + " clamped from " +
                                        format_um(dst.effective_um) + " um to hard maximum " +
                                        format_um(*ceil_v) + " um (" + ceil_src + ")");
                    dst.effective_um = *ceil_v;
                    dst.source = ceil_src;
                }
            }
        };

        finalize_dim("width", leg.width, w_req, w_req_src, w_floor, w_floor_src, w_ceil, w_ceil_src);
        finalize_dim("clearance", leg.clearance, std::nullopt, "", c_floor, c_floor_src, c_ceil, c_ceil_src);
        finalize_dim("gap", leg.gap, g_req, g_req_src, g_floor, g_floor_src, g_ceil, g_ceil_src);
    };

    resolve_leg(intent.net_p, res.leg_p);
    resolve_leg(intent.net_n, res.leg_n);

    // Unify P and N into a single symmetric pair geometry that satisfies BOTH legs.
    auto unify = [&](const char* dim_name, const ResolvedRuleValue& a, const ResolvedRuleValue& b,
                     double& eff, std::string& src, bool& raised) {
        if (b.effective_um > a.effective_um + kEpsUm) {
            eff = b.effective_um;
            src = b.source;
            raised = b.raised_by_floor || (a.requested_um && eff > *a.requested_um + kEpsUm);
        } else {
            eff = a.effective_um;
            src = a.source;
            raised = a.raised_by_floor || (b.requested_um && eff > *b.requested_um + kEpsUm);
        }
        // Check cross-leg hard maximum conflicts (e.g., leg P floor > leg N ceiling).
        if (a.ceiling_um && eff > *a.ceiling_um + kEpsUm) {
            res.ok = false;
            res.hard_limit_conflicts.push_back(
                std::string("cross-leg ") + dim_name + " conflict: unified " + format_um(eff) +
                " um (" + src + ") exceeds leg '" + intent.net_p + "' hard maximum " +
                format_um(*a.ceiling_um) + " um (" + a.ceiling_source + ")");
        }
        if (b.ceiling_um && eff > *b.ceiling_um + kEpsUm) {
            res.ok = false;
            res.hard_limit_conflicts.push_back(
                std::string("cross-leg ") + dim_name + " conflict: unified " + format_um(eff) +
                " um (" + src + ") exceeds leg '" + intent.net_n + "' hard maximum " +
                format_um(*b.ceiling_um) + " um (" + b.ceiling_source + ")");
        }
    };

    bool dummy_c_raised = false;
    unify("width", res.leg_p.width, res.leg_n.width, res.effective_width_um, res.width_source,
          res.width_raised_by_floor);
    unify("gap", res.leg_p.gap, res.leg_n.gap, res.effective_gap_um, res.gap_source,
          res.gap_raised_by_floor);
    unify("clearance", res.leg_p.clearance, res.leg_n.clearance, res.effective_clearance_um,
          res.clearance_source, dummy_c_raised);

    if (res.effective_width_um <= kEpsUm) {
        res.ok = false;
        res.hard_limit_conflicts.push_back(
            "effective pair width is zero/unspecified; supply preferred_width_um or board/class width rule");
    }
    return res;
}

// ---------------------------------------------------------------------------
// Read-only routed differential pair inspector (input for item 58)
// ---------------------------------------------------------------------------

namespace {

struct SubSegment {
    Vec2 a;
    Vec2 b;
    double width_um = 0.0;
    std::string layer;
    std::string uuid;
    std::size_t orig_index = 0;
    const KiCadArc* arc = nullptr;
    double from = 0.0;
    double to = 1.0;
};

struct GraphVertex {
    std::string layer;
    Vec2 pos;
};

struct GraphEdge {
    int to = -1;
    double cost = 0.0;
    bool is_via = false;
    int subseg_index = -1;
    int via_index = -1;
};

void trace_leg_copper(const KiCadPcb& pcb, const DiffPairIntent& intent,
                      const KiCadDesignRules* rules, const std::string& leg_label,
                      const std::string& net_name,
                      const std::optional<DiffPairEndpoint>& source_ep,
                      const std::optional<DiffPairEndpoint>& load_ep,
                      RoutedPairLeg& out) {
    out.leg = leg_label;
    out.net_name = net_name;
    out.source_pad = source_ep;
    out.load_pad = load_ep;

    if (!source_ep || !load_ep) {
        out.errors.push_back("leg " + leg_label + " missing resolved source or load endpoint");
        return;
    }

    const KiCadPad* src_pad = pcb.find_pad_by_uuid(source_ep->pad_uuid);
    if (!src_pad) src_pad = pcb.find_pad(source_ep->footprint_ref, source_ep->pad_number);
    const KiCadPad* dst_pad = pcb.find_pad_by_uuid(load_ep->pad_uuid);
    if (!dst_pad) dst_pad = pcb.find_pad(load_ep->footprint_ref, load_ep->pad_number);
    if (!src_pad || !dst_pad) {
        out.errors.push_back("leg " + leg_label + " source or load pad missing from board");
        return;
    }

    const auto net_segs = pcb.segments_on_net(net_name);
    const auto net_vias = pcb.vias_on_net(net_name);
    const auto net_arcs = pcb.arcs_on_net(net_name);
    if (net_segs.empty() && net_arcs.empty() && net_vias.empty()) {
        out.errors.push_back("leg " + leg_label + " net '" + net_name + "' has no routed copper");
        return;
    }

    // Subdivide segments deterministically at any interior T-junction (other segment endpoints,
    // via centers, or pad centers on the same layer).
    std::vector<SubSegment> subsegs;
    for (std::size_t si = 0; si < net_segs.size(); ++si) {
        const auto* seg = net_segs[si];
        const Vec2 d = seg->end_um - seg->start_um;
        const double len = norm(d);
        if (len < 1e-6) continue;
        const double d2 = dot(d, d);
        std::vector<double> cuts = {0.0, 1.0};

        auto maybe_cut = [&](Vec2 p) {
            if (dist_point_segment(p, seg->start_um, seg->end_um) > kConnectTolUm) return;
            const double t = dot(p - seg->start_um, d) / d2;
            if (t > 1e-4 && t < 1.0 - 1e-4) cuts.push_back(t);
        };
        for (std::size_t oj = 0; oj < net_segs.size(); ++oj) {
            if (oj == si || net_segs[oj]->layer != seg->layer) continue;
            maybe_cut(net_segs[oj]->start_um);
            maybe_cut(net_segs[oj]->end_um);
        }
        for (const auto* v : net_vias) {
            if (v->spans_layer(seg->layer)) maybe_cut(v->position_um);
        }
        for (const auto* arc : net_arcs) {
            if (arc->layer != seg->layer) continue;
            maybe_cut(arc->start_um);
            maybe_cut(arc->end_um);
        }
        if (src_pad->on_layer(seg->layer)) maybe_cut(src_pad->position_um);
        if (dst_pad->on_layer(seg->layer)) maybe_cut(dst_pad->position_um);

        std::sort(cuts.begin(), cuts.end());
        std::vector<double> uniq;
        for (double t : cuts) {
            if (uniq.empty() || (t - uniq.back()) * len > 1e-3) uniq.push_back(t);
        }
        for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
            SubSegment ss;
            ss.a = seg->start_um + d * uniq[k];
            ss.b = seg->start_um + d * uniq[k + 1];
            ss.width_um = seg->width_um;
            ss.layer = seg->layer;
            ss.uuid = seg->uuid;
            ss.orig_index = si;
            subsegs.push_back(std::move(ss));
        }
    }

    // Split only at contacts. Chord vertices inside pads must not shorten a path.
    for (std::size_t i = 0; i < net_arcs.size(); ++i) {
        const auto* arc = net_arcs[i];
        const auto g = arc_geometry(*arc);
        std::vector<double> cuts = {0.0, 1.0};
        auto maybe_cut = [&](Vec2 p) {
            const double t = g.nearest_fraction(*arc, p);
            if (t > 0 && t < 1 && norm(g.point_at(*arc, t) - p) <= kConnectTolUm) cuts.push_back(t);
        };
        for (const auto* seg : net_segs) {
            if (seg->layer != arc->layer) continue;
            maybe_cut(seg->start_um);
            maybe_cut(seg->end_um);
        }
        for (const auto* other : net_arcs) {
            if (other == arc || other->layer != arc->layer) continue;
            maybe_cut(other->start_um);
            maybe_cut(other->end_um);
        }
        for (const auto* via : net_vias) {
            if (via->spans_layer(arc->layer)) maybe_cut(via->position_um);
        }
        if (src_pad->on_layer(arc->layer)) maybe_cut(src_pad->position_um);
        if (dst_pad->on_layer(arc->layer)) maybe_cut(dst_pad->position_um);
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
        for (std::size_t k = 1; k < cuts.size(); ++k) {
            const double a = cuts[k - 1], b = cuts[k];
            subsegs.push_back({g.point_at(*arc, a), g.point_at(*arc, b), arc->width_um, arc->layer,
                               arc->uuid, net_segs.size() + i, arc, a, b});
        }
    }

    // Build deterministic vertex cluster table: node 0 = SOURCE, node 1 = LOAD, >=2 = copper vertices.
    std::vector<GraphVertex> verts;
    verts.push_back({"", src_pad->position_um});  // 0: SOURCE
    verts.push_back({"", dst_pad->position_um});  // 1: LOAD

    auto intern_vertex = [&](const std::string& layer, Vec2 pos) -> int {
        for (std::size_t i = 2; i < verts.size(); ++i) {
            if (verts[i].layer == layer && norm(verts[i].pos - pos) <= kConnectTolUm) {
                return static_cast<int>(i);
            }
        }
        verts.push_back({layer, pos});
        return static_cast<int>(verts.size() - 1);
    };

    std::vector<std::pair<int, int>> subseg_nodes;
    subseg_nodes.reserve(subsegs.size());
    for (const auto& ss : subsegs) {
        int u = intern_vertex(ss.layer, ss.a);
        int v = intern_vertex(ss.layer, ss.b);
        subseg_nodes.push_back({u, v});
    }

    // Ensure every via has a vertex on each layer it spans (snapping to existing segment endpoints
    // within via radius if close, or creating a via vertex on that layer).
    std::vector<std::vector<int>> via_layer_nodes(net_vias.size());
    for (std::size_t vi = 0; vi < net_vias.size(); ++vi) {
        const auto* via = net_vias[vi];
        for (const auto& l : via->span_layers) {
            int node = intern_vertex(l, via->position_um);
            via_layer_nodes[vi].push_back(node);
        }
    }

    std::vector<std::vector<GraphEdge>> adj(verts.size());
    auto add_undirected = [&](int u, int v, double cost, bool is_via, int sidx, int vidx) {
        if (u == v) return;
        adj[u].push_back({v, cost, is_via, sidx, vidx});
        adj[v].push_back({u, cost, is_via, sidx, vidx});
    };

    for (std::size_t i = 0; i < subsegs.size(); ++i) {
        const auto& ss = subsegs[i];
        const double len = ss.arc ? ss.arc->length_um() * (ss.to - ss.from) : norm(ss.b - ss.a);
        add_undirected(subseg_nodes[i].first, subseg_nodes[i].second, len, false,
                       static_cast<int>(i), -1);
    }

    // Connect vias across all layers in their span, plus any same-layer vertex inside the via pad.
    for (std::size_t vi = 0; vi < net_vias.size(); ++vi) {
        const auto* via = net_vias[vi];
        const double attach_r = std::max(kConnectTolUm, via->size_um * 0.5);
        const auto& lnodes = via_layer_nodes[vi];
        for (std::size_t a = 0; a < lnodes.size(); ++a) {
            // Connect any copper vertex landing inside the via annular ring on the same layer.
            for (std::size_t k = 2; k < verts.size(); ++k) {
                if (static_cast<int>(k) != lnodes[a] && verts[k].layer == verts[lnodes[a]].layer &&
                    norm(verts[k].pos - via->position_um) <= attach_r + kEpsUm) {
                    add_undirected(lnodes[a], static_cast<int>(k), norm(verts[k].pos - via->position_um),
                                   false, -1, static_cast<int>(vi));
                }
            }
            for (std::size_t b = a + 1; b < lnodes.size(); ++b) {
                add_undirected(lnodes[a], lnodes[b], 1e-3, true, -1, static_cast<int>(vi));
            }
        }
    }

    // Connect SOURCE (0) and LOAD (1) to vertices touching each pad's copper shape on valid layers.
    const Shape src_shape = src_pad->copper_shape_world();
    const Shape dst_shape = dst_pad->copper_shape_world();
    for (std::size_t k = 2; k < verts.size(); ++k) {
        if (src_pad->on_layer(verts[k].layer) &&
            dist_point_shape(verts[k].pos, src_shape) <= kConnectTolUm) {
            adj[0].push_back({static_cast<int>(k), 0.0, false, -1, -1});
        }
        if (dst_pad->on_layer(verts[k].layer) &&
            dist_point_shape(verts[k].pos, dst_shape) <= kConnectTolUm) {
            adj[k].push_back({1, 0.0, false, -1, -1});
        }
    }

    // Deterministic Dijkstra from SOURCE (0) to LOAD (1).
    const std::size_t N = verts.size();
    std::vector<double> dist(N, std::numeric_limits<double>::infinity());
    std::vector<int> prev_node(N, -1);
    std::vector<GraphEdge> prev_edge(N);
    using QItem = std::tuple<double, int, int>;  // (dist, hops, node)
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[0] = 0.0;
    pq.push({0.0, 0, 0});

    while (!pq.empty()) {
        auto [d, hops, u] = pq.top();
        pq.pop();
        if (d > dist[u] + 1e-9) continue;
        if (u == 1) break;
        for (const auto& e : adj[u]) {
            const double nd = d + e.cost;
            if (nd + 1e-9 < dist[e.to]) {
                dist[e.to] = nd;
                prev_node[e.to] = u;
                prev_edge[e.to] = e;
                pq.push({nd, hops + 1, e.to});
            }
        }
    }

    if (!std::isfinite(dist[1])) {
        out.errors.push_back("leg " + leg_label + " net '" + net_name + "' has no continuous copper path from " +
                             source_ep->footprint_ref + ":" + source_ep->pad_number + " to " +
                             load_ep->footprint_ref + ":" + load_ep->pad_number);
        return;
    }

    // Reconstruct ordered edge sequence from SOURCE to LOAD.
    std::vector<std::pair<int, GraphEdge>> path;
    for (int cur = 1; cur != 0; cur = prev_node[cur]) {
        path.push_back({prev_node[cur], prev_edge[cur]});
    }
    std::reverse(path.begin(), path.end());

    std::set<std::size_t> used_orig_segs;
    std::set<int> used_vias;
    double running_dist = 0.0;

    for (const auto& [u, edge] : path) {
        if (edge.subseg_index >= 0) {
            const auto& ss = subsegs[static_cast<std::size_t>(edge.subseg_index)];
            used_orig_segs.insert(ss.orig_index);
            const bool reverse = norm(verts[u].pos - ss.b) < norm(verts[u].pos - ss.a);
            auto add_span = [&](Vec2 a, Vec2 b, double length) {
                RoutedSpan sp;
                sp.leg = leg_label;
                sp.span_index = static_cast<int>(out.spans.size());
                sp.start_um = reverse ? b : a;
                sp.end_um = reverse ? a : b;
                sp.width_um = ss.width_um;
                sp.length_um = length;
                sp.start_dist_um = running_dist;
                running_dist += length;
                sp.end_dist_um = running_dist;
                sp.layer = ss.layer;
                sp.segment_uuid = ss.uuid;
                sp.arc_chord = ss.arc != nullptr;
                out.spans.push_back(std::move(sp));
            };
            if (ss.arc) {
                auto chords = arc_chords(*ss.arc, ss.from, ss.to, false);
                if (reverse) std::reverse(chords.begin(), chords.end());
                for (const auto& chord : chords) {
                    add_span(chord.start_um, chord.end_um, edge.cost / chords.size());
                }
            } else {
                add_span(ss.a, ss.b, edge.cost);
            }
        } else if (edge.is_via && edge.via_index >= 0) {
            const auto* via = net_vias[static_cast<std::size_t>(edge.via_index)];
            used_vias.insert(edge.via_index);
            const std::string& from_layer = verts[u].layer;
            const std::string& to_layer = verts[edge.to].layer;
            if (from_layer != to_layer) {
                RoutedViaTransition vt;
                vt.leg = leg_label;
                vt.position_um = via->position_um;
                vt.size_um = via->size_um;
                vt.drill_um = via->drill_um;
                vt.via_type = via->via_type;
                vt.from_layer = from_layer;
                vt.to_layer = to_layer;
                vt.span_layers = via->span_layers;
                vt.dist_along_leg_um = running_dist;
                vt.barrel_length_um = compute_via_barrel_length_um(pcb.stackup, from_layer, to_layer);
                vt.via_uuid = via->uuid;
                vt.transition_permitted =
                    via_transition_permitted(*via, from_layer, to_layer, intent, rules, vt.transition_note);
                out.vias.push_back(std::move(vt));
            }
        }
    }

    out.complete = true;
    out.copper_length_um = running_dist;
    out.unused_segment_count = static_cast<int>(net_segs.size() + net_arcs.size() - used_orig_segs.size());
    out.unused_via_count = static_cast<int>(net_vias.size() - used_vias.size());
    out.has_branches = (out.unused_segment_count > 0 || out.unused_via_count > 0);
}

std::pair<std::string, std::string> adjacent_copper_by_board_layers(const KiCadPcb& pcb,
                                                                    std::string_view layer) {
    if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
        auto adj = pcb.stackup.adjacent_copper_layers(layer);
        if (!adj.first.empty() || !adj.second.empty()) return adj;
    }
    const auto copper = pcb.copper_layer_names();
    for (std::size_t i = 0; i < copper.size(); ++i) {
        if (copper[i] == layer) {
            std::string above = (i > 0) ? copper[i - 1] : "";
            std::string below = (i + 1 < copper.size()) ? copper[i + 1] : "";
            return {above, below};
        }
    }
    return {"", ""};
}

void evaluate_span_reference_and_model(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                       RoutedSpan& span, std::vector<ReferencePlaneGap>& leg_gaps) {
    auto add_issue = [&](ElectricalIssueKind kind, const std::string& ref_layer,
                         const std::string& input, const std::string& reason) {
        span.electrical_issues.push_back(
            {kind, span.leg, span.span_index, span.layer, ref_layer, input, reason});
    };

    if (span.width_um <= kEpsUm) {
        add_issue(ElectricalIssueKind::MissingTrackWidth, "", "track_width_um",
                  "span " + std::to_string(span.span_index) + " on " + span.layer +
                      " has non-positive track width");
    }

    const auto [adj_above, adj_below] = adjacent_copper_by_board_layers(pcb, span.layer);
    std::vector<std::string> adjacent_refs;
    if (!adj_above.empty()) adjacent_refs.push_back(adj_above);
    if (!adj_below.empty()) adjacent_refs.push_back(adj_below);

    // Choose active reference layer(s) for this span.
    bool non_adjacent_declared_ref = false;
    if (!intent.reference_layers.empty()) {
        for (const auto& rl : intent.reference_layers) {
            if (rl == adj_above || rl == adj_below) span.reference_layers.push_back(rl);
        }
        if (span.reference_layers.empty()) {
            // Caller explicitly declared reference layers, none adjacent to this signal layer.
            for (const auto& rl : intent.reference_layers) {
                if (rl != span.layer) span.reference_layers.push_back(rl);
            }
            if (!span.reference_layers.empty()) non_adjacent_declared_ref = true;
        }
    } else {
        span.reference_layers = adjacent_refs;
    }

    // Topology classification
    if (pcb.is_outer_copper_layer(span.layer) && span.reference_layers.size() == 1 &&
        !non_adjacent_declared_ref) {
        span.topology = "microstrip";
    } else if (pcb.is_inner_copper_layer(span.layer) && span.reference_layers.size() == 2 &&
               !non_adjacent_declared_ref) {
        span.topology = "stripline";
    } else {
        span.topology = "unknown";
    }

    // Evaluate filled reference copper & exact gap intervals on each active reference layer.
    // This runs unconditionally even when stackup / dielectric data is missing so geometric
    // reference-plane gap detection is always preserved!
    if (span.reference_layers.empty()) {
        add_issue(ElectricalIssueKind::MissingReferenceLayer, "", "reference_layer",
                  "span " + std::to_string(span.span_index) + " on " + span.layer +
                      " has no adjacent or declared reference copper layer");
    }

    for (const auto& ref_layer : span.reference_layers) {
        std::vector<const KiCadFilledPolygon*> candidates;
        for (const auto* poly : pcb.filled_polygons_on_layer(ref_layer)) {
            if (poly->net_name == intent.net_p || poly->net_name == intent.net_n) continue;
            if (!intent.reference_nets.empty() &&
                std::find(intent.reference_nets.begin(), intent.reference_nets.end(), poly->net_name) ==
                    intent.reference_nets.end()) {
                continue;
            }
            candidates.push_back(poly);
        }

        if (candidates.empty()) {
            ReferencePlaneGap gap;
            gap.leg = span.leg;
            gap.span_index = span.span_index;
            gap.signal_layer = span.layer;
            gap.reference_layer = ref_layer;
            gap.start_um = span.start_um;
            gap.end_um = span.end_um;
            gap.start_dist_um = span.start_dist_um;
            gap.end_dist_um = span.end_dist_um;
            gap.gap_length_um = span.length_um;
            gap.reason = "no filled reference copper on " + ref_layer + " under span " +
                         std::to_string(span.span_index);
            span.reference_gaps.push_back(gap);
            leg_gaps.push_back(std::move(gap));
            add_issue(ElectricalIssueKind::MissingReferenceCopper, ref_layer, "filled_reference_copper",
                      "no filled reference copper on " + ref_layer + " under span " +
                          std::to_string(span.span_index) + " (" + span.layer + ")");
            continue;
        }

        const Vec2 a = span.start_um;
        const Vec2 b = span.end_um;
        const Vec2 d = b - a;
        const Box seg_bb = Shape::capsule(a, b, 1.0).bbox();

        std::vector<double> cuts = {0.0, 1.0};
        for (const auto* poly : candidates) {
            if (poly->bbox_um.x1 < seg_bb.x0 || poly->bbox_um.x0 > seg_bb.x1 ||
                poly->bbox_um.y1 < seg_bb.y0 || poly->bbox_um.y0 > seg_bb.y1) {
                continue;
            }
            collect_segment_polygon_cuts(a, b, poly->pts_um, cuts);
        }
        std::sort(cuts.begin(), cuts.end());
        std::vector<double> uniq;
        for (double t : cuts) {
            if (uniq.empty() || t - uniq.back() > 1e-9) uniq.push_back(t);
        }

        struct Elementary {
            double t0 = 0.0;
            double t1 = 0.0;
            bool covered = false;
            bool multi_net = false;
            std::string net;
            std::string zone_uuid;
        };
        std::vector<Elementary> elems;
        std::set<std::string> distinct_nets_seen;
        bool saw_overlapping_nets = false;

        for (std::size_t i = 0; i + 1 < uniq.size(); ++i) {
            const double t0 = uniq[i];
            const double t1 = uniq[i + 1];
            if ((t1 - t0) * span.length_um <= 1e-3) continue;
            const Vec2 mid = a + d * (0.5 * (t0 + t1));
            std::set<std::string> nets_here;
            std::string first_zone_uuid;
            for (const auto* poly : candidates) {
                if (!poly->bbox_um.inflated(1e-3).contains(mid)) continue;
                if (point_in_polygon(mid, poly->pts_um)) {
                    nets_here.insert(poly->net_name);
                    if (first_zone_uuid.empty()) first_zone_uuid = poly->zone_uuid;
                }
            }
            Elementary el;
            el.t0 = t0;
            el.t1 = t1;
            if (!nets_here.empty()) {
                el.covered = true;
                el.net = *nets_here.begin();
                el.zone_uuid = first_zone_uuid;
                for (const auto& n : nets_here) distinct_nets_seen.insert(n);
                if (nets_here.size() > 1) {
                    el.multi_net = true;
                    saw_overlapping_nets = true;
                }
            }
            // Merge with previous elementary interval if identical state & net.
            if (!elems.empty() && elems.back().covered == el.covered &&
                elems.back().net == el.net && elems.back().multi_net == el.multi_net) {
                elems.back().t1 = el.t1;
            } else {
                elems.push_back(std::move(el));
            }
        }

        for (const auto& el : elems) {
            const Vec2 p0 = a + d * el.t0;
            const Vec2 p1 = a + d * el.t1;
            const double d0 = span.start_dist_um + el.t0 * span.length_um;
            const double d1 = span.start_dist_um + el.t1 * span.length_um;
            const double seg_len = d1 - d0;
            if (el.covered) {
                ReferenceCopperSpan rc;
                rc.reference_layer = ref_layer;
                rc.reference_net = el.net;
                rc.zone_uuid = el.zone_uuid;
                rc.start_um = p0;
                rc.end_um = p1;
                rc.start_dist_um = d0;
                rc.end_dist_um = d1;
                rc.length_um = seg_len;
                span.reference_coverage.push_back(std::move(rc));
            } else {
                ReferencePlaneGap gap;
                gap.leg = span.leg;
                gap.span_index = span.span_index;
                gap.signal_layer = span.layer;
                gap.reference_layer = ref_layer;
                gap.start_um = p0;
                gap.end_um = p1;
                gap.start_dist_um = d0;
                gap.end_dist_um = d1;
                gap.gap_length_um = seg_len;
                gap.reason = "span " + std::to_string(span.span_index) + " (" + span.layer +
                             ") crosses a " + format_um(seg_len) + " um gap in filled reference copper on " +
                             ref_layer;
                span.reference_gaps.push_back(gap);
                leg_gaps.push_back(gap);
                add_issue(ElectricalIssueKind::ReferencePlaneGap, ref_layer, "reference_plane_continuity",
                          gap.reason);
            }
        }

        if (saw_overlapping_nets || distinct_nets_seen.size() > 1) {
            std::string net_list;
            for (const auto& n : distinct_nets_seen) {
                if (!net_list.empty()) net_list += ", ";
                net_list += "'" + n + "'";
            }
            add_issue(ElectricalIssueKind::SplitOrAmbiguousReference, ref_layer, "reference_net_continuity",
                      "span " + std::to_string(span.span_index) + " (" + span.layer +
                          ") crosses multiple reference nets on " + ref_layer + " (" + net_list + ")");
        }
    }

    // Validate stackup and dielectric inputs for electrical modeling on this span.
    if (!pcb.stackup.has_stackup) {
        add_issue(ElectricalIssueKind::MissingStackup, "", "stackup",
                  "stackup missing in board file; cannot evaluate electrical model on span " +
                      std::to_string(span.span_index) + " (" + span.layer + ")");
    } else {
        const auto* sig_cu = pcb.stackup.find_copper(span.layer);
        if (!sig_cu || !sig_cu->thickness_um || *sig_cu->thickness_um <= 0.0) {
            add_issue(ElectricalIssueKind::MissingCopperThickness, "", "copper_thickness_um",
                      "copper thickness missing for signal layer '" + span.layer + "' on span " +
                          std::to_string(span.span_index));
        }

        if (non_adjacent_declared_ref) {
            add_issue(ElectricalIssueKind::UnsupportedStackupGeometry, span.reference_layers[0],
                      "reference_layer_adjacency",
                      "declared reference layer '" + span.reference_layers[0] +
                          "' is not stackup-adjacent to signal layer '" + span.layer + "' on span " +
                          std::to_string(span.span_index));
        } else if (pcb.is_inner_copper_layer(span.layer) && span.reference_layers.size() != 2) {
            add_issue(ElectricalIssueKind::UnsupportedStackupGeometry,
                      span.reference_layers.empty() ? "" : span.reference_layers[0],
                      "stripline_reference_layers",
                      "inner signal layer '" + span.layer + "' on span " +
                          std::to_string(span.span_index) + " requires two adjacent reference layers (found " +
                          std::to_string(span.reference_layers.size()) + ")");
        }

        for (const auto& ref_layer : span.reference_layers) {
            const auto dies = pcb.stackup.dielectrics_between(span.layer, ref_layer);
            if (dies.empty()) {
                add_issue(ElectricalIssueKind::MissingDielectricLayer, ref_layer, "dielectric_layer",
                          "no dielectric layer in stackup between '" + span.layer + "' and '" + ref_layer +
                              "' on span " + std::to_string(span.span_index));
                continue;
            }
            std::optional<double> first_er;
            bool mixed_er = false;
            for (const auto* dl : dies) {
                if (!dl->thickness_um) {
                    add_issue(ElectricalIssueKind::MissingDielectricThickness, ref_layer,
                              "dielectric.thickness_um",
                              "dielectric '" + dl->name + "' between '" + span.layer + "' and '" + ref_layer +
                                  "' is missing thickness_um on span " + std::to_string(span.span_index));
                } else if (*dl->thickness_um <= 0.0) {
                    add_issue(ElectricalIssueKind::InvalidDielectricValue, ref_layer,
                              "dielectric.thickness_um",
                              "dielectric '" + dl->name + "' has non-positive thickness_um on span " +
                                  std::to_string(span.span_index));
                }
                if (!dl->epsilon_r) {
                    add_issue(ElectricalIssueKind::MissingDielectricEpsilonR, ref_layer,
                              "dielectric.epsilon_r",
                              "dielectric '" + dl->name + "' between '" + span.layer + "' and '" + ref_layer +
                                  "' is missing epsilon_r on span " + std::to_string(span.span_index));
                } else if (*dl->epsilon_r < 1.0) {
                    add_issue(ElectricalIssueKind::InvalidDielectricValue, ref_layer,
                              "dielectric.epsilon_r",
                              "dielectric '" + dl->name + "' has invalid epsilon_r < 1.0 on span " +
                                  std::to_string(span.span_index));
                } else {
                    if (!first_er) first_er = *dl->epsilon_r;
                    else if (std::abs(*dl->epsilon_r - *first_er) > 0.25) mixed_er = true;
                }
            }
            if (mixed_er) {
                add_issue(ElectricalIssueKind::UnsupportedStackupGeometry, ref_layer,
                          "composite_dielectric_epsilon_r",
                          "heterogeneous multi-ply dielectric between '" + span.layer + "' and '" +
                              ref_layer + "' (epsilon_r varies by > 0.25 across plies) is ambiguous for a "
                              "single-Er model on span " + std::to_string(span.span_index));
            }
        }
    }

    span.electrical_model_ready = span.electrical_issues.empty();
}

}  // namespace

std::vector<std::string> verify_routed_legs_meet_floor(const RoutedPairView& view,
                                                       const ResolvedPairRules& resolved) {
    std::vector<std::string> violations;
    auto check_leg = [&](const RoutedPairLeg& leg, const ResolvedLegRules& lr) {
        const double min_legal = lr.width.floor_um;
        if (min_legal <= kEpsUm) return;
        const std::string& src = lr.width.floor_source.empty() ? lr.width.source : lr.width.floor_source;
        for (const auto& sp : leg.spans) {
            if (!resolved.layer.empty() && sp.layer != resolved.layer) continue;
            if (sp.width_um + kEpsUm < min_legal) {
                violations.push_back("leg " + leg.leg + " span " + std::to_string(sp.span_index) +
                                     " on " + sp.layer + " has width " + format_um(sp.width_um) +
                                     " um below floor " + format_um(min_legal) + " um (" + src + ")");
            }
        }
    };
    check_leg(view.leg_p, resolved.leg_p);
    check_leg(view.leg_n, resolved.leg_n);
    return violations;
}

RoutedPairView inspect_routed_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                        const KiCadDesignRules* rules) {
    RoutedPairView view;
    view.intent = intent;
    view.stackup = pcb.stackup;

    std::vector<std::string> ep_errors;
    resolve_pair_endpoints(pcb, view.intent, &ep_errors);
    for (const auto& e : ep_errors) {
        if (starts_with(e, "leg N")) view.leg_n.errors.push_back(e);
        else view.leg_p.errors.push_back(e);
    }

    // Record inferred reference layer source when not explicitly supplied.
    if (view.intent.reference_layers.empty()) {
        view.intent.reference_source = pcb.stackup.has_stackup
                                           ? ReferenceLayerSource::StackupAdjacent
                                           : ReferenceLayerSource::FilledZoneCopper;
    } else if (view.intent.reference_source == ReferenceLayerSource::None) {
        view.intent.reference_source = ReferenceLayerSource::Explicit;
    }

    if (rules) {
        view.resolved_rules = resolve_diff_pair_rules(pcb, view.intent, *rules);
    }

    trace_leg_copper(pcb, view.intent, rules, "P", view.intent.net_p, view.intent.source_p,
                     view.intent.load_p, view.leg_p);
    trace_leg_copper(pcb, view.intent, rules, "N", view.intent.net_n, view.intent.source_n,
                     view.intent.load_n, view.leg_n);

    for (auto& sp : view.leg_p.spans) {
        evaluate_span_reference_and_model(pcb, view.intent, sp, view.leg_p.reference_gaps);
        for (const auto& iss : sp.electrical_issues) view.electrical_issues.push_back(iss);
    }
    for (auto& sp : view.leg_n.spans) {
        evaluate_span_reference_and_model(pcb, view.intent, sp, view.leg_n.reference_gaps);
        for (const auto& iss : sp.electrical_issues) view.electrical_issues.push_back(iss);
    }

    view.geometry_complete = view.leg_p.complete && view.leg_n.complete;

    if (!view.geometry_complete) {
        for (const auto& e : view.leg_p.errors) view.refusal_reasons.push_back(e);
        for (const auto& e : view.leg_n.errors) view.refusal_reasons.push_back(e);
    }
    for (const auto& iss : view.electrical_issues) {
        view.refusal_reasons.push_back(iss.reason);
    }

    if (rules) {
        // Check each routed layer against its exact layer-resolved floor so per-layer
        // rules are enforced accurately on every span.
        std::set<std::string> routed_layers;
        for (const auto& sp : view.leg_p.spans) routed_layers.insert(sp.layer);
        for (const auto& sp : view.leg_n.spans) routed_layers.insert(sp.layer);
        if (routed_layers.empty() && view.resolved_rules) {
            view.rule_violations = verify_routed_legs_meet_floor(view, *view.resolved_rules);
        } else {
            for (const auto& rl : routed_layers) {
                ResolvedPairRules layer_res = resolve_diff_pair_rules(pcb, view.intent, *rules, rl);
                auto v = verify_routed_legs_meet_floor(view, layer_res);
                view.rule_violations.insert(view.rule_violations.end(), v.begin(), v.end());
            }
        }
    }

    view.electrical_model_ready = view.geometry_complete && view.electrical_issues.empty();
    return view;
}

RoutedPairView inspect_routed_diff_pair_file(const std::string& pcb_path,
                                             const DiffPairIntent& intent,
                                             bool load_companion_rules) {
    KiCadPcb pcb = read_kicad_pcb_file(pcb_path);
    if (load_companion_rules) {
        KiCadDesignRules rules = load_kicad_design_rules(pcb_path);
        return inspect_routed_diff_pair(pcb, intent, &rules);
    }
    return inspect_routed_diff_pair(pcb, intent, nullptr);
}

namespace {

ViaProtectionFinding via_protection_finding(const KiCadPcb& pcb, const KiCadVia& via, const std::string& reason) {
    ViaProtectionFinding f;
    f.net_name = via.net_name;
    f.position_um = via.position_um;
    f.type = via_protection_label(pcb.effective_protection(via));
    f.message = "via on net '" + via.net_name + "' at (" + format_mm(via.position_um.x) + ", " +
                format_mm(via.position_um.y) + ") mm with protection type " + f.type + ": " + reason;
    return f;
}

std::vector<const KiCadVia*> vias_with_own_protection(const KiCadPcb& pcb) {
    std::vector<const KiCadVia*> out;
    for (const KiCadVia& via : pcb.vias)
        if (pcb.effective_protection(via) != pcb.via_defaults) out.push_back(&via);
    return out;
}

}  // namespace

std::vector<ViaProtectionFinding> lost_via_protection(const KiCadPcb& before, std::string_view after_text) {
    std::vector<ViaProtectionFinding> out;
    const auto own = vias_with_own_protection(before);
    if (own.empty()) return out;
    const KiCadPcb after = read_kicad_pcb(after_text);
    ViaPlaceIndex index;
    for (const KiCadVia& via : after.vias) index.add(via);
    for (const KiCadVia* via : own) {
        const KiCadVia* kept = index.find(*via);
        if (kept && after.effective_protection(*kept) == before.effective_protection(*via)) continue;
        auto f = via_protection_finding(before, *via, kept ? "the output board gives this via another type"
                                                           : "the output board has no via at this place");
        f.code = "via_protection_dropped";
        out.push_back(std::move(f));
    }
    return out;
}

std::vector<ViaProtectionFinding> uncarried_via_protection(const KiCadPcb& pcb, std::string_view format) {
    std::vector<ViaProtectionFinding> out;
    for (const KiCadVia* via : vias_with_own_protection(pcb)) {
        auto f = via_protection_finding(pcb, *via, std::string(format) + " has no field for the type");
        f.code = "via_protection_not_carried";
        out.push_back(std::move(f));
    }
    return out;
}

KiCadVia make_kicad_via(const Board& board, int net, int padstack_index, Vec2 pos_um, bool flip_y,
                        const KiCadPcb* target_pcb) {
    KiCadVia v;
    v.position_um = {pos_um.x, flip_y ? -pos_um.y : pos_um.y};
    if (net >= 0 && static_cast<std::size_t>(net) < board.nets.size()) {
        v.net_name = board.nets[static_cast<std::size_t>(net)].name;
    }
    const int nl = static_cast<int>(board.layers.size());
    auto canonical_layer = [&](int index) -> std::string {
        if (index < 0 || index >= nl) return {};
        const auto& name = board.layers[static_cast<std::size_t>(index)].name;
        return target_pcb ? target_pcb->canonical_copper_layer(index, name) : name;
    };

    if (padstack_index < 0 || static_cast<std::size_t>(padstack_index) >= board.vias.size()) {
        throw std::invalid_argument("make_kicad_via: invalid padstack index " + std::to_string(padstack_index));
    }
    const ViaPadstack& vp = board.vias[static_cast<std::size_t>(padstack_index)];
    if (vp.diameter <= 0.0 || !std::isfinite(vp.diameter)) {
        throw std::invalid_argument("make_kicad_via: padstack '" + vp.name + "' has non-positive diameter");
    }
    v.size_um = vp.diameter;
    // Resolve unknown drill (drill == 0 from DSN without encoded drill) using the CLI fallback
    // while keeping drill strictly below copper diameter for fine micro-vias.
    v.drill_um = vp.drill > 0.0 ? vp.drill : std::min(vp.diameter * 0.75, std::max(150.0, vp.diameter * 0.5));
    if (vp.plugged_or_capped) {
        v.protection.filled = ViaFeature::Yes;
        v.protection.capped = ViaFeature::Yes;
    }
    const LayerSpan sp = resolve_via_span(vp, nl);
    if (vp.kind == ViaKind::Micro) {
        v.via_type = "micro";
    } else if (vp.kind == ViaKind::Blind || vp.kind == ViaKind::Buried ||
               (sp.valid(nl) && !sp.is_full_through(nl))) {
        v.via_type = "blind";
    } else {
        v.via_type = "through";
    }
    LayerSpan eff = sp;
    if (vp.has_tertiary()) {
        eff = vp.two_face_span(sp, nl);
        if (!eff.valid(nl) || vp.backdrill_diameter < v.drill_um || vp.tertiary_diameter < v.drill_um)
            throw std::invalid_argument("make_kicad_via: invalid two-face backdrill");
        v.backdrill_start_layer = canonical_layer(vp.backdrill_from);
        v.backdrill_end_layer = canonical_layer(vp.backdrill_to);
        v.backdrill_size_um = vp.backdrill_diameter;
        v.tertiary_drill_start_layer = canonical_layer(vp.tertiary_from);
        v.tertiary_drill_end_layer = canonical_layer(vp.tertiary_to);
        v.tertiary_drill_size_um = vp.tertiary_diameter;
    } else if (vp.backdrill_from >= 0 || vp.backdrill_to >= 0) {
        const LayerSpan bd = normalize_span(vp.backdrill_from, vp.backdrill_to);
        const bool valid_bd = sp.valid(nl) && bd.valid(nl) && bd.from >= sp.from && bd.to <= sp.to &&
                              (bd.from == sp.from || bd.to == sp.to) && !(bd.from == sp.from && bd.to == sp.to);
        if (!valid_bd) {
            throw std::invalid_argument("make_kicad_via: padstack '" + vp.name + "' has invalid backdrill span");
        }
        v.backdrill_start_layer = canonical_layer(bd.from);
        v.backdrill_end_layer = canonical_layer(bd.to);
        v.backdrill_size_um = vp.backdrill_diameter;
        eff = (bd.from == sp.from) ? LayerSpan{bd.to + 1, sp.to} : LayerSpan{sp.from, bd.from - 1};
    }
    if (sp.valid(nl)) {
        v.start_layer = canonical_layer(sp.from);
        v.end_layer = canonical_layer(sp.to);
        const LayerSpan cu = eff.valid(nl) ? eff : sp;
        for (int l = cu.from; l <= cu.to; ++l) {
            v.span_layers.push_back(canonical_layer(l));
        }
    }
    if (v.start_layer.empty() && nl > 0) {
        v.start_layer = canonical_layer(0);
        v.end_layer = canonical_layer(nl - 1);
        for (int l = 0; l < nl; ++l) v.span_layers.push_back(canonical_layer(l));
    }
    return v;
}

namespace {

struct NamedKiCadZoneRef {
    std::string name;
    std::vector<std::string> layers;
    std::vector<Vec2> outline_um;
    std::vector<std::vector<Vec2>> cutouts_um;
};

std::vector<NamedKiCadZoneRef> collect_named_kicad_zones(const KiCadPcb& pcb) {
    std::vector<NamedKiCadZoneRef> out;
    const auto board_copper = pcb.copper_layer_names();
    for (const auto& z : pcb.zones) {
        if (!z.name.empty()) {
            out.push_back({z.name, z.layers, z.outline_um, z.cutouts_um});
        }
    }
    if (pcb.root.is_list) {
        for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
            const auto& item = pcb.root.items[idx];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h != "footprint" && h != "module") continue;
            for (const auto* zn : item.find_all("zone")) {
                std::string name;
                if (const auto* nm = zn->find("name"); nm && nm->size() >= 2 && !nm->items[1].is_list) {
                    name = nm->items[1].atom;
                }
                if (name.empty()) continue;
                NamedKiCadZoneRef ref;
                ref.name = std::move(name);
                if (const auto* ln = zn->find("layer"); ln && ln->size() >= 2 && !ln->items[1].is_list) {
                    const auto expanded = expand_pad_copper_layers(ln, board_copper);
                    if (!expanded.empty()) {
                        for (const auto& c : expanded) {
                            if (std::find(ref.layers.begin(), ref.layers.end(), c) == ref.layers.end())
                                ref.layers.push_back(c);
                        }
                    } else {
                        ref.layers.push_back(ln->items[1].atom);
                    }
                }
                if (const auto* lns = zn->find("layers")) {
                    for (const auto& c : expand_pad_copper_layers(lns, board_copper)) {
                        if (std::find(ref.layers.begin(), ref.layers.end(), c) == ref.layers.end())
                            ref.layers.push_back(c);
                    }
                }
                auto rings = read_zone_rings(*zn);
                ref.outline_um = std::move(rings.outline_um);
                ref.cutouts_um = std::move(rings.cutouts_um);
                out.push_back(std::move(ref));
            }
        }
    }
    return out;
}

bool rings_approx_equal(const std::vector<Vec2>& a, const std::vector<Vec2>& b, double tol_um = 2.0) {
    auto trim = [](const std::vector<Vec2>& r) -> std::size_t {
        std::size_t n = r.size();
        if (n >= 2 && norm(r.front() - r.back()) <= 1e-3) --n;
        return n;
    };
    const std::size_t na = trim(a);
    const std::size_t nb = trim(b);
    if (na != nb || na < 3) return false;
    for (std::size_t off = 0; off < na; ++off) {
        bool fwd = true;
        for (std::size_t i = 0; i < na; ++i) {
            if (norm(a[i] - b[(off + i) % na]) > tol_um) {
                fwd = false;
                break;
            }
        }
        if (fwd) return true;
        bool rev = true;
        for (std::size_t i = 0; i < na; ++i) {
            if (norm(a[i] - b[(off + na - i) % na]) > tol_um) {
                rev = false;
                break;
            }
        }
        if (rev) return true;
    }
    return false;
}

bool shape_matches_polygon(const Shape& s, const std::vector<Vec2>& outline,
                           const std::vector<std::vector<Vec2>>& cutouts) {
    if (s.kind != Shape::Kind::Polygon) return false;
    if (!rings_approx_equal(s.pts, outline)) return false;
    if (s.holes.size() != cutouts.size()) return false;
    std::vector<bool> used(cutouts.size(), false);
    for (const auto& h : s.holes) {
        if (h.kind != Shape::Kind::Polygon) return false;
        bool matched = false;
        for (std::size_t i = 0; i < cutouts.size(); ++i) {
            if (!used[i] && rings_approx_equal(h.pts, cutouts[i])) {
                used[i] = true;
                matched = true;
                break;
            }
        }
        if (!matched) return false;
    }
    return true;
}

std::vector<int> resolve_board_layers(const Board& board, const KiCadPcb& pcb,
                                      const std::vector<std::string>& layer_names) {
    std::vector<int> out;
    auto push_unique = [&](int li) {
        if (li >= 0 && li < static_cast<int>(board.layers.size()) &&
            std::find(out.begin(), out.end(), li) == out.end()) {
            out.push_back(li);
        }
    };
    const int nl = static_cast<int>(board.layers.size());
    if (layer_names.empty()) {
        for (int l = 0; l < nl; ++l) push_unique(l);
        return out;
    }
    for (const auto& ln : layer_names) {
        if (ln == "*.Cu" || ln == "*" || ln == "all") {
            for (int l = 0; l < nl; ++l) push_unique(l);
            continue;
        }
        if (ln == "F&B.Cu") {
            if (nl > 0) push_unique(0);
            if (nl > 1) push_unique(nl - 1);
            continue;
        }
        int li = board.layer_index(ln);
        if (li < 0) {
            if (const auto* kl = pcb.find_layer(ln); kl && !kl->user_name.empty()) {
                li = board.layer_index(kl->user_name);
            }
        }
        if (li >= 0) push_unique(li);
    }
    return out;
}

}  // namespace

bool kicad_pcb_has_zone_named(const KiCadPcb& pcb, std::string_view zone_name) {
    if (zone_name.empty()) return false;
    for (const auto& z : collect_named_kicad_zones(pcb)) {
        if (z.name == zone_name) return true;
    }
    return false;
}

void apply_protected_areas(Board& board, const std::vector<ProtectedArea>& areas, const KiCadPcb& pcb) {
    if (areas.empty()) return;
    const auto pcb_zones = collect_named_kicad_zones(pcb);

    struct PendingZone {
        std::string name;
        int net = -1;
        int layer = -1;
        std::vector<Vec2> outline_dsn;
        std::vector<std::vector<Vec2>> cutouts_dsn;
    };
    std::map<std::string, int> resolved;
    std::vector<PendingZone> pending;

    for (const auto& area : areas) {
        if (area.zone.empty()) throw std::invalid_argument("protected area zone name must not be empty");
        if (area.net.empty()) throw std::invalid_argument("protected area '" + area.zone + "': net name must not be empty");
        const int ni = board.net_index(area.net);
        if (ni < 0) throw std::invalid_argument("protected area '" + area.zone + "': unknown net '" + area.net + "'");
        auto [it, inserted] = resolved.emplace(area.zone, ni);
        if (!inserted) {
            if (it->second != ni) {
                throw std::invalid_argument("protected area '" + area.zone + "' permits conflicting nets '" +
                                            board.nets[static_cast<std::size_t>(it->second)].name + "' and '" +
                                            area.net + "'");
            }
            continue;
        }

        bool found_pcb = false;
        bool added_pcb_geometry = false;
        for (const auto& z : pcb_zones) {
            if (z.name != area.zone) continue;
            found_pcb = true;
            if (z.outline_um.size() < 3) continue;
            const auto layers = resolve_board_layers(board, pcb, z.layers);
            if (layers.empty()) continue;
            std::vector<Vec2> outline_dsn;
            outline_dsn.reserve(z.outline_um.size());
            for (const Vec2& p : z.outline_um) outline_dsn.push_back({p.x, -p.y});
            std::vector<std::vector<Vec2>> cutouts_dsn;
            cutouts_dsn.reserve(z.cutouts_um.size());
            for (const auto& c : z.cutouts_um) {
                if (c.size() < 3) continue;
                std::vector<Vec2> ring;
                ring.reserve(c.size());
                for (const Vec2& p : c) ring.push_back({p.x, -p.y});
                cutouts_dsn.push_back(std::move(ring));
            }
            for (int li : layers) {
                pending.push_back({area.zone, ni, li, outline_dsn, cutouts_dsn});
                added_pcb_geometry = true;
            }
        }

        bool found_dsn = false;
        for (const auto& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::Mask && ko.name == area.zone) {
                found_dsn = true;
                break;
            }
        }
        if (!found_pcb && !found_dsn) {
            throw std::invalid_argument("unknown zone '" + area.zone + "'");
        }
        if (found_pcb && !added_pcb_geometry && !found_dsn) {
            throw std::invalid_argument("zone '" + area.zone + "' has no valid copper area on this board");
        }
    }

    for (auto& ko : board.keepouts) {
        if (ko.kind == Keepout::Kind::Mask) continue;
        auto it = resolved.find(ko.name);
        if (it == resolved.end()) continue;
        ko.kind = Keepout::Kind::All;
        ko.allowed_net = it->second;
    }

    for (auto& pz : pending) {
        bool already_named = false;
        for (const auto& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::Mask && ko.name == pz.name && (ko.layer < 0 || ko.layer == pz.layer) &&
                shape_matches_polygon(ko.shape, pz.outline_dsn, pz.cutouts_dsn)) {
                already_named = true;
                break;
            }
        }
        if (already_named) continue;

        bool matched_unnamed = false;
        for (auto& ko : board.keepouts) {
            if (ko.kind != Keepout::Kind::Mask && ko.name.empty() && ko.allowed_net == -1 && ko.layer == pz.layer &&
                shape_matches_polygon(ko.shape, pz.outline_dsn, pz.cutouts_dsn)) {
                ko.kind = Keepout::Kind::All;
                ko.allowed_net = pz.net;
                ko.name = pz.name;
                matched_unnamed = true;
                break;
            }
        }
        if (matched_unnamed) continue;

        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = pz.layer;
        ko.shape = Shape::polygon(pz.outline_dsn, pz.cutouts_dsn);
        ko.allowed_net = pz.net;
        ko.name = pz.name;
        board.keepouts.push_back(std::move(ko));
    }
}

}  // namespace kr
