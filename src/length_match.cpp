// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/length_match.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kr {

const char* length_match_mode_name(LengthMatchMode mode) {
    switch (mode) {
        case LengthMatchMode::Length: return "length";
        case LengthMatchMode::Time: return "time";
    }
    return "length";
}

const char* length_group_source_name(LengthGroupSource source) {
    switch (source) {
        case LengthGroupSource::Explicit: return "explicit";
        case LengthGroupSource::KiCadTuningProfile: return "kicad_tuning_profile";
        case LengthGroupSource::AutoDDR: return "auto_ddr";
        case LengthGroupSource::JsonConfig: return "json_config";
    }
    return "explicit";
}

const char* length_match_member_kind_name(LengthMatchMemberKind kind) {
    switch (kind) {
        case LengthMatchMemberKind::SingleEnded: return "single_ended";
        case LengthMatchMemberKind::DiffPair: return "diff_pair";
    }
    return "single_ended";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSqrt2 = 1.41421356237309504880;
constexpr double kEpsUm = 1e-6;
constexpr double kSpeedOfLightUmPerPs = 299.792458;  // c0 in um/ps
constexpr double kEta0Ohm = 376.730313668;
constexpr double kDefaultFr4MicrostripErEff = 3.25;
constexpr double kDefaultFr4StriplineErEff = 4.20;
constexpr double kDefaultCopperThicknessUm = 35.0;
constexpr double kDefaultBoardThicknessUm = 1600.0;

// KiCad 10 built-in board defaults when .kicad_pro omits them.
constexpr double kKiCadDefaultClearanceUm = 200.0;
constexpr double kKiCadDefaultMinHoleClearanceUm = 250.0;
constexpr double kKiCadDefaultMinEdgeClearanceUm = 500.0;

constexpr const char* kProtectedNetsPropertyKey = "hyperroute.length_matched_nets";

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string to_upper_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string trim_ws(std::string_view s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

bool glob_match_ci(std::string_view pattern, std::string_view text) {
    const std::string p = to_lower_ascii(pattern);
    const std::string t = to_lower_ascii(text);
    std::size_t pi = 0, ti = 0;
    std::size_t star_p = std::string::npos, star_t = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

std::string format_clean_num(double v, int decimals = 4) {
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

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "null";
    return format_clean_num(v, decimals);
}

std::string json_bool(bool b) { return b ? "true" : "false"; }

void push_unique(std::vector<std::string>& dst, const std::string& val) {
    if (val.empty()) return;
    if (std::find(dst.begin(), dst.end(), val) == dst.end()) dst.push_back(val);
}

// Deterministic UUID (FNV-1a 128-bit split, RFC 4122 v4 bits, matching kicad_pcb.cpp).
std::string deterministic_uuid(std::string_view seed) {
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 1099511628211ULL ^ 0x9e3779b97f4a7c15ULL;
    for (unsigned char c : seed) {
        h1 ^= c;
        h1 *= 1099511628211ULL;
        h2 ^= static_cast<std::uint64_t>(c) + 0x517cc1b727220a95ULL;
        h2 *= 1099511628211ULL;
    }
    h1 ^= h1 >> 33;
    h1 *= 0xff51afd7ed558ccdULL;
    h1 ^= h1 >> 33;
    h2 ^= h2 >> 33;
    h2 *= 0xc4ceb9fe1a85ec53ULL;
    h2 ^= h2 >> 33;
    h1 = (h1 & 0xffffffffffff0fffULL) | 0x0000000000004000ULL;
    h2 = (h2 & 0x3fffffffffffffffULL) | 0x8000000000000000ULL;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%08x-%04x-%04x-%04x-%012llx",
                  static_cast<unsigned>((h1 >> 32) & 0xffffffffu),
                  static_cast<unsigned>((h1 >> 16) & 0xffffu),
                  static_cast<unsigned>(h1 & 0xffffu),
                  static_cast<unsigned>((h2 >> 48) & 0xffffu),
                  static_cast<unsigned long long>(h2 & 0xffffffffffffULL));
    return std::string(buf);
}

double snap_tenth_um(double um) { return std::round(um * 10.0) / 10.0; }
Vec2 snap_pt(Vec2 p) { return {snap_tenth_um(p.x), snap_tenth_um(p.y)}; }
bool pts_near(Vec2 a, Vec2 b, double tol = 2.0) { return norm(a - b) <= tol; }

bool parse_double_strict(std::string_view s, double& out) {
    const std::string t = trim_ws(s);
    if (t.empty()) return false;
    std::size_t pos = 0;
    try {
        out = std::stod(t, &pos);
    } catch (...) {
        return false;
    }
    return pos == t.size() && std::isfinite(out);
}

// Parse a quantity with unit suffix: "0.25mm", "250um", "2.5ps", "0.01ns".
bool parse_length_or_time_value(std::string_view raw, double& value_um, double& value_ps, bool& is_time) {
    const std::string s = to_lower_ascii(trim_ws(raw));
    if (s.size() >= 2 && s.substr(s.size() - 2) == "ps") {
        double v = 0.0;
        if (!parse_double_strict(s.substr(0, s.size() - 2), v) || v < 0.0) return false;
        value_ps = v;
        is_time = true;
        return true;
    }
    if (s.size() >= 2 && s.substr(s.size() - 2) == "ns") {
        double v = 0.0;
        if (!parse_double_strict(s.substr(0, s.size() - 2), v) || v < 0.0) return false;
        value_ps = v * 1000.0;
        is_time = true;
        return true;
    }
    if (s.size() >= 2 && s.substr(s.size() - 2) == "mm") {
        double v = 0.0;
        if (!parse_double_strict(s.substr(0, s.size() - 2), v) || v < 0.0) return false;
        value_um = v * 1000.0;
        is_time = false;
        return true;
    }
    if (s.size() >= 2 && s.substr(s.size() - 2) == "um") {
        double v = 0.0;
        if (!parse_double_strict(s.substr(0, s.size() - 2), v) || v < 0.0) return false;
        value_um = v;
        is_time = false;
        return true;
    }
    double v = 0.0;
    if (!parse_double_strict(s, v) || v < 0.0) return false;
    value_um = v * 1000.0;  // bare number defaults to mm
    is_time = false;
    return true;
}

// ---------------------------------------------------------------------------
// Minimal deterministic JSON value parser (for JSON group configs & .kicad_pro)
// ---------------------------------------------------------------------------

struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<JsonValue> arr;
    std::map<std::string, JsonValue> obj;

    const JsonValue* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        auto it = obj.find(std::string(key));
        return it == obj.end() ? nullptr : &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view s) : s_(s) {}

    bool parse(JsonValue& out, std::string* err) {
        skip_ws();
        if (!parse_value(out, err)) return false;
        skip_ws();
        if (i_ != s_.size()) {
            if (err) *err = "unexpected trailing characters in JSON";
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    std::size_t i_ = 0;

    void skip_ws() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
    }

    bool parse_value(JsonValue& out, std::string* err) {
        skip_ws();
        if (i_ >= s_.size()) {
            if (err) *err = "unexpected end of JSON";
            return false;
        }
        const char c = s_[i_];
        if (c == '{') return parse_object(out, err);
        if (c == '[') return parse_array(out, err);
        if (c == '"') {
            out.kind = JsonValue::Kind::String;
            return parse_string(out.sval, err);
        }
        if (c == 't' && s_.substr(i_, 4) == "true") {
            out.kind = JsonValue::Kind::Bool;
            out.bval = true;
            i_ += 4;
            return true;
        }
        if (c == 'f' && s_.substr(i_, 5) == "false") {
            out.kind = JsonValue::Kind::Bool;
            out.bval = false;
            i_ += 5;
            return true;
        }
        if (c == 'n' && s_.substr(i_, 4) == "null") {
            out.kind = JsonValue::Kind::Null;
            i_ += 4;
            return true;
        }
        return parse_number(out, err);
    }

    bool parse_string(std::string& out, std::string* err) {
        if (i_ >= s_.size() || s_[i_] != '"') {
            if (err) *err = "expected '\"' in JSON string";
            return false;
        }
        ++i_;
        out.clear();
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i_ >= s_.size()) {
                    if (err) *err = "unterminated escape in JSON string";
                    return false;
                }
                const char e = s_[i_++];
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
                        if (i_ + 4 > s_.size()) {
                            if (err) *err = "truncated \\u escape in JSON string";
                            return false;
                        }
                        unsigned cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            const char h = s_[i_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else {
                                if (err) *err = "invalid hex digit in \\u escape";
                                return false;
                            }
                        }
                        out.push_back(cp < 0x80 ? static_cast<char>(cp) : '?');
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        if (err) *err = "unterminated JSON string";
        return false;
    }

    bool parse_number(JsonValue& out, std::string* err) {
        const std::size_t start = i_;
        if (i_ < s_.size() && s_[i_] == '-') ++i_;
        while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '.' ||
                                  s_[i_] == 'e' || s_[i_] == 'E' || s_[i_] == '+' || s_[i_] == '-')) {
            ++i_;
        }
        double v = 0.0;
        if (!parse_double_strict(s_.substr(start, i_ - start), v)) {
            if (err) *err = "invalid JSON number";
            return false;
        }
        out.kind = JsonValue::Kind::Number;
        out.nval = v;
        return true;
    }

    bool parse_array(JsonValue& out, std::string* err) {
        out.kind = JsonValue::Kind::Array;
        ++i_;  // '['
        skip_ws();
        if (i_ < s_.size() && s_[i_] == ']') {
            ++i_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err)) return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (i_ < s_.size() && s_[i_] == ',') {
                ++i_;
                continue;
            }
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
                return true;
            }
            if (err) *err = "expected ',' or ']' in JSON array";
            return false;
        }
    }

    bool parse_object(JsonValue& out, std::string* err) {
        out.kind = JsonValue::Kind::Object;
        ++i_;  // '{'
        skip_ws();
        if (i_ < s_.size() && s_[i_] == '}') {
            ++i_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (i_ >= s_.size() || s_[i_] != ':') {
                if (err) *err = "expected ':' in JSON object";
                return false;
            }
            ++i_;
            JsonValue val;
            if (!parse_value(val, err)) return false;
            out.obj[std::move(key)] = std::move(val);
            skip_ws();
            if (i_ < s_.size() && s_[i_] == ',') {
                ++i_;
                continue;
            }
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
                return true;
            }
            if (err) *err = "expected ',' or '}' in JSON object";
            return false;
        }
    }
};

// ---------------------------------------------------------------------------
// Power / ground / non-signal classification & series-component detection
// ---------------------------------------------------------------------------

std::pair<std::string, std::string> split_hierarchy(std::string_view net_name) {
    const std::size_t slash = net_name.rfind('/');
    if (slash == std::string_view::npos) return {"", std::string(net_name)};
    return {std::string(net_name.substr(0, slash)), std::string(net_name.substr(slash + 1))};
}

bool is_power_or_non_signal_net(std::string_view net_name) {
    if (net_name.empty()) return true;
    const std::string low = to_lower_ascii(net_name);
    if (low.rfind("unconnected-", 0) == 0) return true;
    const auto [sheet, base_raw] = split_hierarchy(net_name);
    const std::string u = to_upper_ascii(base_raw);
    if (u.empty()) return true;
    if (u == "GND" || u == "AGND" || u == "DGND" || u == "PGND" || u == "VSS" || u == "VCC" ||
        u == "VDD" || u == "VDDQ" || u == "VREF" || u == "SVREF" || u == "VTT" || u == "ZQ" ||
        u == "SZQ" || u == "NC") {
        return true;
    }
    if (u[0] == '+' || u[0] == '-') {
        if (u.find('V') != std::string::npos) return true;
    }
    auto has_token = [&](std::string_view tok) {
        return u.find(tok) != std::string::npos;
    };
    if (has_token("GND") || has_token("VCC") || has_token("VDD") || has_token("VSS") ||
        has_token("VREF") || has_token("_ZQ") || has_token("3V3") || has_token("5V0") ||
        has_token("1V8") || has_token("1V5") || has_token("1V2")) {
        return true;
    }
    return false;
}

bool is_series_passive_footprint(const KiCadFootprint& fp) {
    if (fp.pads.size() != 2) return false;
    const std::string ref = to_upper_ascii(trim_ws(fp.reference));
    if (ref.size() < 2) return false;
    bool prefix_ok = false;
    if ((ref[0] == 'R' || ref[0] == 'C' || ref[0] == 'L') &&
        std::isdigit(static_cast<unsigned char>(ref[1]))) {
        prefix_ok = true;
    } else if (ref.size() >= 3 && ref[0] == 'F' && ref[1] == 'B' &&
               std::isdigit(static_cast<unsigned char>(ref[2]))) {
        prefix_ok = true;
    }
    if (!prefix_ok) return false;

    const std::string& n0 = fp.pads[0].net_name;
    const std::string& n1 = fp.pads[1].net_name;
    if (n0.empty() || n1.empty() || n0 == n1) return false;
    if (is_power_or_non_signal_net(n0) || is_power_or_non_signal_net(n1)) return false;
    return true;
}

struct SeriesLink {
    std::string footprint_ref;
    std::string net_a;
    std::string net_b;
    Vec2 pad_a_pos;
    Vec2 pad_b_pos;
};

std::vector<SeriesLink> discover_series_links(const KiCadPcb& pcb) {
    std::vector<SeriesLink> links;
    for (const auto& fp : pcb.footprints) {
        if (!is_series_passive_footprint(fp)) continue;
        SeriesLink lk;
        lk.footprint_ref = fp.reference;
        lk.net_a = fp.pads[0].net_name;
        lk.net_b = fp.pads[1].net_name;
        lk.pad_a_pos = fp.pads[0].position_um;
        lk.pad_b_pos = fp.pads[1].position_um;
        links.push_back(std::move(lk));
    }
    std::sort(links.begin(), links.end(), [](const SeriesLink& a, const SeriesLink& b) {
        if (a.footprint_ref != b.footprint_ref) return a.footprint_ref < b.footprint_ref;
        if (a.net_a != b.net_a) return a.net_a < b.net_a;
        return a.net_b < b.net_b;
    });
    return links;
}

struct NetChainSpec {
    std::vector<std::string> net_names;
    std::vector<std::string> series_components;
    std::set<std::string> series_component_set;
};

NetChainSpec trace_net_chain(const std::string& seed_net, const std::vector<SeriesLink>& links,
                             bool enable_series) {
    NetChainSpec chain;
    if (!enable_series) {
        chain.net_names.push_back(seed_net);
        return chain;
    }
    std::set<std::string> visited_nets;
    std::set<std::string> used_refs;
    std::queue<std::string> q;
    visited_nets.insert(seed_net);
    q.push(seed_net);

    while (!q.empty()) {
        const std::string cur = q.front();
        q.pop();
        for (const auto& lk : links) {
            if (used_refs.count(lk.footprint_ref)) continue;
            if (lk.net_a == cur && !visited_nets.count(lk.net_b)) {
                used_refs.insert(lk.footprint_ref);
                visited_nets.insert(lk.net_b);
                q.push(lk.net_b);
            } else if (lk.net_b == cur && !visited_nets.count(lk.net_a)) {
                used_refs.insert(lk.footprint_ref);
                visited_nets.insert(lk.net_a);
                q.push(lk.net_a);
            }
        }
    }
    chain.net_names.assign(visited_nets.begin(), visited_nets.end());
    chain.series_components.assign(used_refs.begin(), used_refs.end());
    chain.series_component_set = std::move(used_refs);
    return chain;
}

// ---------------------------------------------------------------------------
// Differential pair naming helper (extends discover_diff_pairs_by_name for SDQS0P/N, SCKP/N)
// ---------------------------------------------------------------------------

struct PairKey {
    std::string base;
    bool is_pos = false;
};

std::optional<PairKey> split_diff_pair_suffix(std::string_view net_name) {
    if (net_name.size() < 2) return std::nullopt;
    const auto [sheet, base_raw] = split_hierarchy(net_name);
    if (base_raw.size() < 2) return std::nullopt;
    const std::string prefix = sheet.empty() ? "" : (sheet + "/");

    auto make_key = [&](std::string_view stem, bool pos) -> PairKey {
        return {prefix + std::string(stem), pos};
    };

    const char last = base_raw.back();
    if (last == '+' || last == '-') {
        return make_key(base_raw.substr(0, base_raw.size() - 1), last == '+');
    }
    const std::string up = to_upper_ascii(base_raw);
    if (up.size() >= 3) {
        const std::string tail2 = up.substr(up.size() - 2);
        if (tail2 == "_P" || tail2 == "-P") return make_key(base_raw.substr(0, base_raw.size() - 2), true);
        if (tail2 == "_N" || tail2 == "-N") return make_key(base_raw.substr(0, base_raw.size() - 2), false);
        if (tail2 == "_T" || tail2 == "-T") return make_key(base_raw.substr(0, base_raw.size() - 2), true);
        if (tail2 == "_C" || tail2 == "-C") return make_key(base_raw.substr(0, base_raw.size() - 2), false);
    }
    // Compact DDR suffixes like SDQS0P/SDQS0N, SCKP/SCKN, DQS0P/DQS0N, CK0P/CK0N.
    if (up.size() >= 4 && (up.back() == 'P' || up.back() == 'N')) {
        const std::string stem_up = up.substr(0, up.size() - 1);
        if (stem_up.find("DQS") != std::string::npos || stem_up.find("CK") != std::string::npos ||
            stem_up.find("CLK") != std::string::npos) {
            return make_key(base_raw.substr(0, base_raw.size() - 1), up.back() == 'P');
        }
    }
    return std::nullopt;
}

struct MatchedDiffPair {
    std::string name;
    std::string net_p;
    std::string net_n;
};

std::vector<MatchedDiffPair> discover_all_diff_pairs(const KiCadPcb& pcb) {
    std::map<std::string, MatchedDiffPair> by_name;
    // 1. Explicit board-property intents & built-in KiCad naming discovery.
    for (const auto& intent : read_pair_intents_from_pcb(pcb)) {
        if (!intent.net_p.empty() && !intent.net_n.empty()) {
            by_name[intent.name] = {intent.name, intent.net_p, intent.net_n};
        }
    }
    for (const auto& intent : discover_diff_pairs_by_name(pcb)) {
        if (!by_name.count(intent.name) && !intent.net_p.empty() && !intent.net_n.empty()) {
            by_name[intent.name] = {intent.name, intent.net_p, intent.net_n};
        }
    }
    // 2. Compact DDR strobe/clock pairs (SDQS0P/SDQS0N, SCKP/SCKN, _T/_C).
    std::map<std::string, std::pair<std::string, std::string>> compact;
    for (const auto& net : pcb.nets) {
        if (net.name.empty() || is_power_or_non_signal_net(net.name)) continue;
        const auto pk = split_diff_pair_suffix(net.name);
        if (!pk) continue;
        if (pk->is_pos) compact[pk->base].first = net.name;
        else compact[pk->base].second = net.name;
    }
    for (const auto& [base, pn] : compact) {
        if (!pn.first.empty() && !pn.second.empty() && !by_name.count(base)) {
            by_name[base] = {base, pn.first, pn.second};
        }
    }
    std::vector<MatchedDiffPair> out;
    out.reserve(by_name.size());
    for (auto& [_, p] : by_name) out.push_back(std::move(p));
    return out;
}

// ---------------------------------------------------------------------------
// Analytical propagation-delay model (microstrip vs stripline + via barrel)
// ---------------------------------------------------------------------------

double microstrip_effective_er(double w_um, double h_um, double t_um, double er) {
    const double u = std::max(1e-4, w_um / std::max(1.0, h_um));
    const double th = std::max(0.0, t_um / std::max(1.0, h_um));
    double du1 = 0.0;
    double dur = 0.0;
    if (th > 1e-9) {
        const double arg = std::sqrt(6.517 * u);
        const double coth_v = (arg < 20.0) ? (1.0 / std::tanh(arg)) : 1.0;
        constexpr double kEulerE = 2.71828182845904523536;
        du1 = (th / kPi) * std::log(1.0 + (4.0 * kEulerE) / (th * coth_v * coth_v));
        dur = 0.5 * (1.0 + 1.0 / std::cosh(std::sqrt(std::max(0.0, er - 1.0)))) * du1;
    }
    const double u1 = u + du1;
    const double ur = u + dur;
    const double ur2 = ur * ur;
    const double ur4 = ur2 * ur2;
    const double a = 1.0 + (1.0 / 49.0) * std::log((ur4 + (ur / 52.0) * (ur / 52.0)) / (ur4 + 0.432)) +
                     (1.0 / 18.7) * std::log(1.0 + std::pow(ur / 18.1, 3.0));
    const double b = 0.564 * std::pow((er - 0.9) / (er + 3.0), 0.053);
    const double er_eff_0 = 0.5 * (er + 1.0) + 0.5 * (er - 1.0) * std::pow(1.0 + 10.0 / ur, -a * b);

    auto z0_air = [](double ux) {
        const double f = 6.0 + (2.0 * kPi - 6.0) * std::exp(-std::pow(30.666 / ux, 0.7528));
        return (kEta0Ohm / (2.0 * kPi)) * std::log(f / ux + std::sqrt(1.0 + (2.0 / ux) * (2.0 / ux)));
    };
    const double z_a1 = z0_air(u1);
    const double z_ar = z0_air(ur);
    return std::clamp(er_eff_0 * (z_a1 / z_ar) * (z_a1 / z_ar), 1.0, er);
}

struct BoardDelayModel {
    std::vector<LayerDelayModel> layers;
    std::map<std::string, std::size_t> by_layer;
    std::string overall_status = "estimated";  // "hardware_calibrated", "stackup_calibrated", "estimated"
    std::vector<std::string> assumptions;
    std::optional<PairDelayCalibration> calibration;

    const LayerDelayModel* find(std::string_view layer) const {
        auto it = by_layer.find(std::string(layer));
        return it == by_layer.end() ? nullptr : &layers[it->second];
    }

    double ps_per_um(std::string_view layer) const {
        if (const auto* lm = find(layer)) return lm->ps_per_mm / 1000.0;
        return std::sqrt(kDefaultFr4StriplineErEff) / kSpeedOfLightUmPerPs;
    }
};

double median_track_width_on_layer(const KiCadPcb& pcb, std::string_view layer) {
    std::vector<double> ws;
    for (const auto& s : pcb.segments) {
        if (s.layer == layer && s.width_um > kEpsUm) ws.push_back(s.width_um);
    }
    if (ws.empty()) return 200.0;
    std::sort(ws.begin(), ws.end());
    return ws[ws.size() / 2];
}

BoardDelayModel build_board_delay_model(const KiCadPcb& pcb, const LengthMatchOptions& options) {
    BoardDelayModel model;
    if (options.calibration) {
        model.calibration = options.calibration;
    } else {
        model.calibration = read_layer_delay_calibration_from_pcb(pcb);
    }

    const auto copper_layers = pcb.copper_layer_names();
    int hw_cal_count = 0;
    int stackup_cal_count = 0;
    int est_count = 0;

    for (const auto& lname : copper_layers) {
        LayerDelayModel lm;
        lm.layer = lname;
        const bool is_outer = pcb.is_outer_copper_layer(lname);
        lm.topology = is_outer ? "microstrip" : "stripline";

        // 1. Hardware calibration takes precedence.
        const LayerDelayCalibration* hw = nullptr;
        if (model.calibration) {
            for (const auto& c : model.calibration->layers) {
                if (c.layer == lname && c.ps_per_mm > 0.0) {
                    hw = &c;
                    break;
                }
            }
        }
        if (hw) {
            lm.ps_per_mm = hw->ps_per_mm;
            const double n_eff = (hw->ps_per_mm / 1000.0) * kSpeedOfLightUmPerPs;
            lm.effective_er = std::max(1.0, n_eff * n_eff);
            lm.source = "hardware_calibrated";
            ++hw_cal_count;
            model.by_layer[lname] = model.layers.size();
            model.layers.push_back(std::move(lm));
            continue;
        }

        // 2. Stackup-calibrated analytical model (Hammerstad-Jensen microstrip / stripline).
        bool stackup_ok = false;
        if (pcb.stackup.has_stackup) {
            const auto adj = pcb.stackup.adjacent_copper_layers(lname);
            auto read_die = [&](const std::string& ref_layer, double& h_out, double& er_out) -> bool {
                if (ref_layer.empty()) return false;
                const auto dies = pcb.stackup.dielectrics_between(lname, ref_layer);
                if (dies.empty()) return false;
                double h_sum = 0.0;
                double er_num = 0.0;
                for (const auto* d : dies) {
                    if (!d->thickness_um || *d->thickness_um <= 0.0) return false;
                    if (!d->epsilon_r || *d->epsilon_r < 1.0) return false;
                    h_sum += *d->thickness_um;
                    er_num += (*d->thickness_um) * (*d->epsilon_r);
                }
                if (h_sum <= kEpsUm) return false;
                h_out = h_sum;
                er_out = er_num / h_sum;
                return true;
            };

            const auto* cu = pcb.stackup.find_copper(lname);
            double t_cu = kDefaultCopperThicknessUm;
            if (cu && cu->thickness_um && *cu->thickness_um > 0.0) {
                t_cu = *cu->thickness_um;
            } else {
                push_unique(model.assumptions,
                            "missing stackup copper thickness on " + lname + "; defaulted to 35 um");
            }

            if (is_outer) {
                const std::string& ref = !adj.second.empty() ? adj.second : adj.first;
                double h = 0.0, er = 1.0;
                if (read_die(ref, h, er)) {
                    const double w = median_track_width_on_layer(pcb, lname);
                    lm.effective_er = microstrip_effective_er(w, h, t_cu, er);
                    lm.ps_per_mm = 1000.0 * std::sqrt(lm.effective_er) / kSpeedOfLightUmPerPs;
                    lm.source = "stackup_calibrated";
                    stackup_ok = true;
                    ++stackup_cal_count;
                }
            } else {
                double h1 = 0.0, er1 = 1.0, h2 = 0.0, er2 = 1.0;
                const bool ok1 = read_die(adj.first, h1, er1);
                const bool ok2 = read_die(adj.second, h2, er2);
                if (ok1 && ok2) {
                    lm.effective_er = (h1 * er1 + h2 * er2) / (h1 + h2);
                    lm.ps_per_mm = 1000.0 * std::sqrt(lm.effective_er) / kSpeedOfLightUmPerPs;
                    lm.source = "stackup_calibrated";
                    stackup_ok = true;
                    ++stackup_cal_count;
                } else if (ok1 || ok2) {
                    lm.effective_er = ok1 ? er1 : er2;
                    lm.ps_per_mm = 1000.0 * std::sqrt(lm.effective_er) / kSpeedOfLightUmPerPs;
                    lm.source = "estimated";
                    stackup_ok = true;
                    ++est_count;
                    push_unique(model.assumptions,
                                "stripline layer '" + lname +
                                    "' missing one bounding dielectric in stackup; estimated from adjacent ply");
                }
            }
        }

        // 3. Clean FR4 fallback when stackup or dielectric epsilon_r is absent.
        if (!stackup_ok) {
            lm.effective_er = is_outer ? kDefaultFr4MicrostripErEff : kDefaultFr4StriplineErEff;
            lm.ps_per_mm = 1000.0 * std::sqrt(lm.effective_er) / kSpeedOfLightUmPerPs;
            lm.source = "estimated";
            ++est_count;
        }

        model.by_layer[lname] = model.layers.size();
        model.layers.push_back(std::move(lm));
    }

    if (hw_cal_count > 0 && stackup_cal_count == 0 && est_count == 0) {
        model.overall_status = "hardware_calibrated";
        push_unique(model.assumptions, "layer propagation delays sourced from hardware calibration table");
    } else if (stackup_cal_count > 0 && est_count == 0) {
        model.overall_status = "stackup_calibrated";
        push_unique(model.assumptions,
                    "stackup_calibrated analytical propagation model: Hammerstad-Jensen microstrip on outer "
                    "copper layers and dielectric-weighted stripline on inner copper layers");
    } else if (stackup_cal_count > 0 || hw_cal_count > 0) {
        model.overall_status = "estimated";
        push_unique(model.assumptions,
                    "partial stackup data: missing layer dielectrics fell back to FR4 defaults "
                    "(microstrip er_eff=3.25, stripline er_eff=4.20)");
    } else {
        model.overall_status = "estimated";
        push_unique(model.assumptions,
                    "board stackup missing or incomplete: estimated FR4 propagation delays "
                    "(outer microstrip er_eff=3.25 ~6.01 ps/mm, inner stripline er_eff=4.20 ~6.84 ps/mm)");
    }
    return model;
}

void compute_via_barrel_contribution(const KiCadPcb& pcb, const BoardDelayModel& model,
                                     std::string_view from_layer, std::string_view to_layer,
                                     double& length_um_out, double& delay_ps_out,
                                     std::vector<std::string>& assumptions) {
    length_um_out = 0.0;
    delay_ps_out = 0.0;
    if (from_layer.empty() || to_layer.empty() || from_layer == to_layer) return;

    // 1. Check calibrated via delay table first.
    const ViaDelayCalibration* vcal = nullptr;
    if (model.calibration) {
        for (const auto& vc : model.calibration->vias) {
            if ((vc.from_layer == from_layer && vc.to_layer == to_layer) ||
                (vc.from_layer == to_layer && vc.to_layer == from_layer)) {
                vcal = &vc;
                break;
            }
        }
    }

    // 2. Stackup dielectric + copper height between from_layer and to_layer.
    bool stackup_len_ok = false;
    double er_avg = kDefaultFr4StriplineErEff;
    if (pcb.stackup.has_stackup) {
        const auto* ca = pcb.stackup.find_copper(from_layer);
        const auto* cb = pcb.stackup.find_copper(to_layer);
        if (ca && cb && ca->stackup_index >= 0 && cb->stackup_index >= 0 &&
            ca->stackup_index != cb->stackup_index) {
            const int lo = std::min(ca->stackup_index, cb->stackup_index);
            const int hi = std::max(ca->stackup_index, cb->stackup_index);
            const double ta = (ca->thickness_um && *ca->thickness_um > 0.0) ? *ca->thickness_um : kDefaultCopperThicknessUm;
            const double tb = (cb->thickness_um && *cb->thickness_um > 0.0) ? *cb->thickness_um : kDefaultCopperThicknessUm;
            double total = 0.5 * (ta + tb);
            double die_h_sum = 0.0;
            double die_er_num = 0.0;
            int die_count = 0;
            bool all_dies_valid = true;
            for (const auto& d : pcb.stackup.dielectrics) {
                if (d.stackup_index > lo && d.stackup_index < hi) {
                    if (!d.thickness_um || *d.thickness_um <= 0.0) {
                        all_dies_valid = false;
                        break;
                    }
                    total += *d.thickness_um;
                    if (d.epsilon_r && *d.epsilon_r >= 1.0) {
                        die_h_sum += *d.thickness_um;
                        die_er_num += (*d.thickness_um) * (*d.epsilon_r);
                    }
                    ++die_count;
                }
            }
            for (const auto& c : pcb.stackup.copper_layers) {
                if (c.stackup_index > lo && c.stackup_index < hi) {
                    total += (c.thickness_um && *c.thickness_um > 0.0) ? *c.thickness_um : kDefaultCopperThicknessUm;
                }
            }
            if (all_dies_valid && die_count > 0) {
                length_um_out = total;
                if (die_h_sum > kEpsUm) er_avg = die_er_num / die_h_sum;
                stackup_len_ok = true;
            }
        }
    }

    if (!stackup_len_ok) {
        const double board_h = pcb.stackup.board_thickness_um.value_or(kDefaultBoardThicknessUm);
        const auto* la = pcb.find_layer(from_layer);
        const auto* lb = pcb.find_layer(to_layer);
        const auto copper = pcb.copper_layer_names();
        double frac = 1.0;
        if (la && lb && copper.size() > 1 && la->copper_order >= 0 && lb->copper_order >= 0) {
            frac = static_cast<double>(std::abs(la->copper_order - lb->copper_order)) /
                   static_cast<double>(copper.size() - 1);
        }
        length_um_out = board_h * std::clamp(frac, 0.0, 1.0);
        push_unique(assumptions,
                    "via barrel height estimated from board thickness (" +
                        format_clean_num(board_h / 1000.0, 3) + " mm) due to incomplete stackup");
    }

    if (vcal) {
        delay_ps_out = vcal->delay_ps;
    } else {
        delay_ps_out = length_um_out * std::sqrt(er_avg) / kSpeedOfLightUmPerPs;
    }
}

// ---------------------------------------------------------------------------
// Live mutable obstacle & exact clearance context
// ---------------------------------------------------------------------------

struct EdgeSegment {
    Vec2 a;
    Vec2 b;
    double half_stroke_um = 0.0;
    Box bbox;
};

struct PadObstacle {
    Shape shape;
    Box bbox;
    std::string net_name;
    std::vector<int> layers;
    Vec2 pos;
};

struct LiveSegObstacle {
    Vec2 a;
    Vec2 b;
    double half_w = 0.0;
    Box bbox;
    int layer = -1;
    std::string net_name;
    std::size_t top_level_index = 0;  // 0 for newly added segments
    bool active = true;
    bool newly_added = false;
};

struct ViaObstacle {
    Vec2 pos;
    double copper_r = 0.0;
    double drill_r = 0.0;
    std::vector<int> span_layers;
    std::string net_name;
};

struct DrillObstacle {
    Vec2 pos;
    double drill_r = 0.0;
    std::string net_name;
};

struct KeepoutObstacle {
    Shape shape;
    Box bbox;
    std::vector<int> layers;
    bool block_tracks = true;
};

struct ZoneObstacle {
    Shape shape;
    Box bbox;
    int layer = -1;
    std::string net_name;
};

bool int_vec_contains(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

void append_arc_edges(Vec2 s, Vec2 m, Vec2 e, double half_stroke, std::vector<EdgeSegment>& out) {
    const double ax = s.x, ay = s.y;
    const double bx = m.x, by = m.y;
    const double cx = e.x, cy = e.y;
    const double d = 2.0 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(d) < 1e-6) {
        out.push_back({s, e, half_stroke, Shape::capsule(s, e, half_stroke).bbox()});
        return;
    }
    const double a2 = ax * ax + ay * ay;
    const double b2 = bx * bx + by * by;
    const double c2 = cx * cx + cy * cy;
    const Vec2 center{(a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / d,
                      (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / d};
    const double r = norm(s - center);
    auto norm_ccw = [](double ang) {
        while (ang < 0.0) ang += 2.0 * kPi;
        while (ang >= 2.0 * kPi) ang -= 2.0 * kPi;
        return ang;
    };
    const double a0 = std::atan2(s.y - center.y, s.x - center.x);
    const double am = std::atan2(m.y - center.y, m.x - center.x);
    const double a1 = std::atan2(e.y - center.y, e.x - center.x);
    const double dm = norm_ccw(am - a0);
    const double d1 = norm_ccw(a1 - a0);
    const double sweep = (dm <= d1) ? d1 : (d1 - 2.0 * kPi);
    constexpr int kSteps = 16;
    Vec2 prev = s;
    for (int i = 1; i <= kSteps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / kSteps);
        const Vec2 cur = (i == kSteps) ? e : Vec2{center.x + r * std::cos(ang), center.y + r * std::sin(ang)};
        out.push_back({prev, cur, half_stroke, Shape::capsule(prev, cur, half_stroke).bbox()});
        prev = cur;
    }
}

struct CopperArc {
    std::string layer;
    std::string net_name;
    double width_um = 0.0;
    double length_um = 0.0;
    std::vector<Vec2> pts;  // tessellated polyline in um
};

std::vector<CopperArc> extract_copper_arcs(const KiCadPcb& pcb) {
    std::vector<CopperArc> out;
    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list || item.head() != "arc") continue;
        const auto* st = item.find("start");
        const auto* md = item.find("mid");
        const auto* en = item.find("end");
        const auto* wn = item.find("width");
        const auto* ln = item.find("layer");
        if (!st || !md || !en || !wn || !ln) continue;
        if (st->size() < 3 || md->size() < 3 || en->size() < 3 || wn->size() < 2 || ln->size() < 2) continue;

        CopperArc ca;
        ca.layer = ln->atom_at(1);
        ca.width_um = wn->number_at(1) * 1000.0;
        if (const auto* nn = item.find("net"); nn && nn->size() >= 2 && !nn->items[1].is_list) {
            if (nn->items[1].quoted) {
                ca.net_name = nn->items[1].atom;
            } else {
                double nid_d = 0.0;
                if (parse_double_strict(nn->items[1].atom, nid_d)) {
                    if (const auto* kn = pcb.find_net_by_id(static_cast<int>(nid_d))) {
                        ca.net_name = kn->name;
                    }
                } else {
                    ca.net_name = nn->items[1].atom;
                }
            }
        }
        const Vec2 s{st->number_at(1) * 1000.0, st->number_at(2) * 1000.0};
        const Vec2 m{md->number_at(1) * 1000.0, md->number_at(2) * 1000.0};
        const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
        std::vector<EdgeSegment> chords;
        append_arc_edges(s, m, e, ca.width_um * 0.5, chords);
        if (chords.empty()) continue;
        ca.pts.push_back(chords.front().a);
        for (const auto& ch : chords) {
            ca.length_um += norm(ch.b - ch.a);
            ca.pts.push_back(ch.b);
        }
        out.push_back(std::move(ca));
    }
    return out;
}

void extract_edge_cuts(const KiCadPcb& pcb, std::vector<EdgeSegment>& edges,
                       std::vector<Vec2>& outline_poly) {
    edges.clear();
    outline_poly.clear();
    auto get_half_stroke = [](const KiCadSExpr& node) -> double {
        if (const auto* st = node.find("stroke")) {
            if (const auto* w = st->find("width"); w && w->size() >= 2) {
                return std::max(0.0, w->number_at(1) * 500.0);
            }
        }
        if (const auto* w = node.find("width"); w && w->size() >= 2) {
            return std::max(0.0, w->number_at(1) * 500.0);
        }
        return 0.0;
    };
    auto add_seg = [&](Vec2 a, Vec2 b, double hs) {
        if (norm(b - a) < 1e-6) return;
        edges.push_back({a, b, hs, Shape::capsule(a, b, hs).bbox()});
    };

    for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
        const auto& item = pcb.root.items[idx];
        if (!item.is_list) continue;
        const auto* ln = item.find("layer");
        if (!ln || ln->size() < 2 || ln->items[1].is_list || ln->items[1].atom != "Edge.Cuts") continue;
        const std::string& h = item.head();
        const double hs = get_half_stroke(item);
        if (h == "gr_line") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                add_seg({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0},
                        {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}, hs);
            }
        } else if (h == "gr_rect") {
            const auto* st = item.find("start");
            const auto* en = item.find("end");
            if (st && en && st->size() >= 3 && en->size() >= 3) {
                const double x0 = st->number_at(1) * 1000.0;
                const double y0 = st->number_at(2) * 1000.0;
                const double x1 = en->number_at(1) * 1000.0;
                const double y1 = en->number_at(2) * 1000.0;
                add_seg({x0, y0}, {x1, y0}, hs);
                add_seg({x1, y0}, {x1, y1}, hs);
                add_seg({x1, y1}, {x0, y1}, hs);
                add_seg({x0, y1}, {x0, y0}, hs);
            }
        } else if (h == "gr_poly") {
            if (const auto* pts = item.find("pts")) {
                std::vector<Vec2> poly;
                for (std::size_t k = 1; k < pts->size(); ++k) {
                    const auto& pt = pts->items[k];
                    if (pt.is_list && pt.head() == "xy" && pt.size() >= 3) {
                        poly.push_back({pt.number_at(1) * 1000.0, pt.number_at(2) * 1000.0});
                    }
                }
                for (std::size_t k = 0; k < poly.size(); ++k) {
                    add_seg(poly[k], poly[(k + 1) % poly.size()], hs);
                }
            }
        } else if (h == "gr_arc") {
            const auto* st = item.find("start");
            const auto* md = item.find("mid");
            const auto* en = item.find("end");
            if (st && md && en && st->size() >= 3 && md->size() >= 3 && en->size() >= 3) {
                append_arc_edges({st->number_at(1) * 1000.0, st->number_at(2) * 1000.0},
                                 {md->number_at(1) * 1000.0, md->number_at(2) * 1000.0},
                                 {en->number_at(1) * 1000.0, en->number_at(2) * 1000.0}, hs, edges);
            }
        } else if (h == "gr_circle") {
            const auto* ct = item.find("center");
            const auto* en = item.find("end");
            if (ct && en && ct->size() >= 3 && en->size() >= 3) {
                const Vec2 c{ct->number_at(1) * 1000.0, ct->number_at(2) * 1000.0};
                const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                const double r = norm(e - c);
                constexpr int kSteps = 32;
                for (int i = 0; i < kSteps; ++i) {
                    const double a0 = (2.0 * kPi * i) / kSteps;
                    const double a1 = (2.0 * kPi * ((i + 1) % kSteps)) / kSteps;
                    add_seg({c.x + r * std::cos(a0), c.y + r * std::sin(a0)},
                            {c.x + r * std::cos(a1), c.y + r * std::sin(a1)}, hs);
                }
            }
        }
    }

    if (edges.size() >= 3) {
        std::vector<bool> used(edges.size(), false);
        double best_area = -1.0;
        for (std::size_t start_i = 0; start_i < edges.size(); ++start_i) {
            if (used[start_i]) continue;
            std::vector<Vec2> chain;
            used[start_i] = true;
            chain.push_back(edges[start_i].a);
            Vec2 cur = edges[start_i].b;
            bool closed = false;
            for (std::size_t step = 0; step < edges.size(); ++step) {
                if (chain.size() >= 3 && norm(cur - chain.front()) <= 50.0) {
                    closed = true;
                    break;
                }
                std::size_t best_j = edges.size();
                bool flip = false;
                double best_d = 50.0;
                for (std::size_t j = 0; j < edges.size(); ++j) {
                    if (used[j]) continue;
                    const double da = norm(edges[j].a - cur);
                    if (da < best_d) {
                        best_d = da;
                        best_j = j;
                        flip = false;
                    }
                    const double db = norm(edges[j].b - cur);
                    if (db < best_d) {
                        best_d = db;
                        best_j = j;
                        flip = true;
                    }
                }
                if (best_j == edges.size()) break;
                used[best_j] = true;
                chain.push_back(cur);
                cur = flip ? edges[best_j].a : edges[best_j].b;
            }
            if (closed && chain.size() >= 3) {
                double area2 = 0.0;
                for (std::size_t k = 0; k < chain.size(); ++k) {
                    const Vec2 p = chain[k];
                    const Vec2 q = chain[(k + 1) % chain.size()];
                    area2 += p.x * q.y - q.x * p.y;
                }
                const double abs_area = std::abs(area2) * 0.5;
                if (abs_area > best_area) {
                    best_area = abs_area;
                    outline_poly = std::move(chain);
                }
            }
        }
    }
}

struct NetClearanceInfo {
    double clearance_um = kKiCadDefaultClearanceUm;
    double pair_gap_um = kKiCadDefaultClearanceUm;
    double hole_clearance_um = kKiCadDefaultMinHoleClearanceUm;
    double edge_clearance_um = kKiCadDefaultMinEdgeClearanceUm;
    double static_margin_um = 10.0;
    double routed_margin_um = 1.0;
};

double resolve_net_clearance_um(const KiCadDesignRules* rules, std::string_view net_name,
                                bool use_kicad_defaults) {
    double clr = use_kicad_defaults ? kKiCadDefaultClearanceUm : 0.0;
    if (!rules) return clr;
    if (rules->board_rules.min_clearance_um && *rules->board_rules.min_clearance_um > 0.0) {
        clr = *rules->board_rules.min_clearance_um;
    }
    const auto classes = rules->net_classes_for_net(net_name);
    double class_clr = 0.0;
    int best_prio = std::numeric_limits<int>::max();
    for (const auto& cname : classes) {
        if (const auto* nc = rules->find_net_class(cname)) {
            if (nc->clearance_um && *nc->clearance_um > 0.0 && nc->priority <= best_prio) {
                best_prio = nc->priority;
                class_clr = *nc->clearance_um;
            }
        }
    }
    if (class_clr > 0.0) clr = std::max(clr, class_clr);
    for (const auto& lc : rules->layer_constraints) {
        if (!lc.min_clearance_um || *lc.min_clearance_um <= 0.0) continue;
        bool net_ok = lc.net_pattern.empty() || glob_match_ci(lc.net_pattern, net_name);
        bool cls_ok = lc.net_class_pattern.empty();
        if (!cls_ok) {
            for (const auto& cname : classes) {
                if (glob_match_ci(lc.net_class_pattern, cname)) {
                    cls_ok = true;
                    break;
                }
            }
        }
        if (net_ok && cls_ok) clr = std::max(clr, *lc.min_clearance_um);
    }
    if (clr <= kEpsUm && use_kicad_defaults) clr = kKiCadDefaultClearanceUm;
    return clr;
}

NetClearanceInfo resolve_clearance_for_net(const KiCadDesignRules* rules, std::string_view net_name,
                                           double static_margin_um, double routed_margin_um,
                                           bool use_kicad_defaults) {
    NetClearanceInfo info;
    info.static_margin_um = static_margin_um;
    info.routed_margin_um = routed_margin_um;
    info.clearance_um = resolve_net_clearance_um(rules, net_name, use_kicad_defaults);
    info.pair_gap_um = info.clearance_um;
    if (rules) {
        const auto classes = rules->net_classes_for_net(net_name);
        for (const auto& cname : classes) {
            if (const auto* nc = rules->find_net_class(cname)) {
                if (nc->diff_pair_gap_um && *nc->diff_pair_gap_um > 0.0) {
                    info.pair_gap_um = std::max(info.clearance_um, *nc->diff_pair_gap_um);
                    break;
                }
            }
        }
        if (rules->board_rules.min_hole_clearance_um) {
            info.hole_clearance_um = *rules->board_rules.min_hole_clearance_um;
        } else if (!use_kicad_defaults) {
            info.hole_clearance_um = info.clearance_um;
        }
        if (rules->board_rules.min_copper_edge_clearance_um) {
            info.edge_clearance_um = *rules->board_rules.min_copper_edge_clearance_um;
        } else if (!use_kicad_defaults) {
            info.edge_clearance_um = info.clearance_um;
        }
    }
    return info;
}

struct MatchBoardContext {
    std::vector<std::string> copper_layers;
    std::map<std::string, int> layer_to_idx;
    std::vector<EdgeSegment> edge_segments;
    std::vector<Vec2> board_outline;
    bool has_outline = false;

    std::vector<PadObstacle> pads;
    std::vector<LiveSegObstacle> segs;
    std::vector<ViaObstacle> vias;
    std::vector<DrillObstacle> drills;
    std::vector<KeepoutObstacle> keepouts;
    std::vector<ZoneObstacle> filled_zones;
    std::map<std::string, double> net_clr_cache;
    const KiCadDesignRules* rules = nullptr;
    bool use_kicad_defaults = true;

    MatchBoardContext(const KiCadPcb& p, const KiCadDesignRules* r, bool use_defaults)
        : rules(r), use_kicad_defaults(use_defaults) {
        copper_layers = p.copper_layer_names();
        for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) {
            layer_to_idx[copper_layers[static_cast<std::size_t>(i)]] = i;
        }
        extract_edge_cuts(p, edge_segments, board_outline);
        has_outline = !board_outline.empty();

        for (const auto& n : p.nets) {
            if (!n.name.empty()) {
                net_clr_cache[n.name] = resolve_net_clearance_um(r, n.name, use_defaults);
            }
        }

        for (const auto& fp : p.footprints) {
            for (const auto& pad : fp.pads) {
                std::vector<int> lidxs;
                for (const auto& lname : pad.copper_layers) {
                    auto it = layer_to_idx.find(lname);
                    if (it != layer_to_idx.end()) lidxs.push_back(it->second);
                }
                if (!lidxs.empty()) {
                    Shape sh = pad.copper_shape_world();
                    Box bb = sh.bbox();
                    pads.push_back({std::move(sh), bb, pad.net_name, std::move(lidxs), pad.position_um});
                }
                if (pad.drill_um > kEpsUm) {
                    drills.push_back({pad.position_um, pad.drill_um * 0.5, pad.net_name});
                }
            }
        }

        for (const auto& seg : p.segments) {
            auto it = layer_to_idx.find(seg.layer);
            if (it == layer_to_idx.end()) continue;
            const double hw = seg.width_um * 0.5;
            Box bb = Shape::capsule(seg.start_um, seg.end_um, hw).bbox();
            segs.push_back({seg.start_um, seg.end_um, hw, bb, it->second, seg.net_name,
                            seg.top_level_index, true, false});
        }

        // Also include native KiCad copper `(arc ...)` tracks as static obstacles.
        for (const auto& ca : extract_copper_arcs(p)) {
            auto it = layer_to_idx.find(ca.layer);
            if (it == layer_to_idx.end()) continue;
            const double hw = ca.width_um * 0.5 + 1.0;  // +1 um chord-sag margin
            for (std::size_t k = 0; k + 1 < ca.pts.size(); ++k) {
                Box bb = Shape::capsule(ca.pts[k], ca.pts[k + 1], hw).bbox();
                segs.push_back({ca.pts[k], ca.pts[k + 1], hw, bb, it->second, ca.net_name,
                                0, true, false});
            }
        }

        for (const auto& via : p.vias) {
            std::vector<int> span;
            for (const auto& l : via.span_layers) {
                auto it = layer_to_idx.find(l);
                if (it != layer_to_idx.end()) span.push_back(it->second);
            }
            if (span.empty()) {
                for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) span.push_back(i);
            }
            vias.push_back({via.position_um, via.size_um * 0.5, via.drill_um * 0.5, span, via.net_name});
            if (via.drill_um > kEpsUm) {
                drills.push_back({via.position_um, via.drill_um * 0.5, via.net_name});
            }
        }

        for (const auto& z : p.zones) {
            if (z.is_keepout && z.outline_um.size() >= 3) {
                KeepoutObstacle ko;
                ko.shape = Shape::polygon(z.outline_um);
                ko.bbox = ko.shape.bbox();
                for (const auto& l : z.layers) {
                    auto it = layer_to_idx.find(l);
                    if (it != layer_to_idx.end()) ko.layers.push_back(it->second);
                }
                if (z.top_level_index < p.root.items.size()) {
                    if (const auto* kn = p.root.items[z.top_level_index].find("keepout")) {
                        if (const auto* tr = kn->find("tracks"); tr && tr->size() >= 2) {
                            ko.block_tracks = (tr->atom_at(1) == "not_allowed");
                        }
                    }
                }
                if (!ko.layers.empty() && ko.block_tracks) keepouts.push_back(std::move(ko));
            } else if (!z.is_keepout) {
                for (const auto& fp : z.filled_polygons) {
                    auto it = layer_to_idx.find(fp.layer);
                    if (it == layer_to_idx.end() || fp.pts_um.size() < 3) continue;
                    Shape sh = Shape::polygon(fp.pts_um);
                    filled_zones.push_back({std::move(sh), fp.bbox_um, it->second, fp.net_name});
                }
            }
        }
    }

    int layer_index(std::string_view name) const {
        auto it = layer_to_idx.find(std::string(name));
        return it == layer_to_idx.end() ? -1 : it->second;
    }

    double clearance_for(std::string_view net_name) const {
        auto it = net_clr_cache.find(std::string(net_name));
        if (it != net_clr_cache.end()) return it->second;
        return resolve_net_clearance_um(rules, net_name, use_kicad_defaults);
    }

    void deactivate_segment(std::size_t top_level_index) {
        for (auto& s : segs) {
            if (s.active && !s.newly_added && s.top_level_index == top_level_index) {
                s.active = false;
                break;
            }
        }
    }

    void add_live_segment(int layer, Vec2 a, Vec2 b, double width_um, const std::string& net_name) {
        const double hw = width_um * 0.5;
        segs.push_back({a, b, hw, Shape::capsule(a, b, hw).bbox(), layer, net_name, 0, true, true});
    }

    bool segment_inside_edges(Vec2 a, Vec2 b, double half_w, const NetClearanceInfo& r) const {
        if (has_outline) {
            if (!point_in_polygon(a, board_outline) || !point_in_polygon(b, board_outline)) return false;
        }
        const double req_base = half_w + r.edge_clearance_um + r.static_margin_um;
        const Box sbb = Shape::capsule(a, b, 0.0).bbox();
        for (const auto& es : edge_segments) {
            const double req = req_base + es.half_stroke_um;
            if (sbb.x1 + req < es.bbox.x0 || sbb.x0 - req > es.bbox.x1 ||
                sbb.y1 + req < es.bbox.y0 || sbb.y0 - req > es.bbox.y1) {
                continue;
            }
            if (dist_segment_segment(a, b, es.a, es.b) + kEpsUm < req) return false;
        }
        return true;
    }

    // Check one candidate segment. When `is_unchanged_lead` is true, the segment lies strictly
    // inside the original existing segment so we only check against newly added segments to avoid
    // rejecting tight hand-routed boards whose existing segments sit right at the DRC floor.
    bool segment_clear(int layer, Vec2 a, Vec2 b, double half_w, std::string_view net,
                       std::string_view mate_net, std::size_t skip_top_idx,
                       const NetClearanceInfo& r, const std::vector<Box>& extra_keepouts,
                       bool is_unchanged_lead) const {
        const Box sbb = Shape::capsule(a, b, 0.0).bbox();

        if (!is_unchanged_lead) {
            if (!segment_inside_edges(a, b, half_w, r)) return false;

            const double static_hole_clr = half_w + r.hole_clearance_um + r.static_margin_um;

            for (const auto& pad : pads) {
                if (pad.net_name == net) continue;
                if (!int_vec_contains(pad.layers, layer)) continue;
                const double pair_clr = std::max(r.clearance_um, clearance_for(pad.net_name));
                const double req = half_w + pair_clr + r.static_margin_um;
                if (sbb.x1 + req < pad.bbox.x0 || sbb.x0 - req > pad.bbox.x1 ||
                    sbb.y1 + req < pad.bbox.y0 || sbb.y0 - req > pad.bbox.y1) {
                    continue;
                }
                if (segment_closer_than(a, b, pad.shape, req)) return false;
            }

            for (const auto& dr : drills) {
                if (dr.net_name == net) continue;
                const double req = dr.drill_r + static_hole_clr;
                if (sbb.x1 + req < dr.pos.x || sbb.x0 - req > dr.pos.x ||
                    sbb.y1 + req < dr.pos.y || sbb.y0 - req > dr.pos.y) {
                    continue;
                }
                if (dist_point_segment(dr.pos, a, b) + kEpsUm < req) return false;
            }

            for (const auto& v : vias) {
                if (v.net_name == net) continue;
                if (int_vec_contains(v.span_layers, layer)) {
                    const double pair_clr = std::max(r.clearance_um, clearance_for(v.net_name));
                    const double req = v.copper_r + half_w + pair_clr + r.static_margin_um;
                    if (dist_point_segment(v.pos, a, b) + kEpsUm < req) return false;
                }
            }

            for (const auto& ko : keepouts) {
                if (!ko.block_tracks || !int_vec_contains(ko.layers, layer)) continue;
                const double req = half_w + r.clearance_um + r.static_margin_um;
                if (sbb.x1 + req < ko.bbox.x0 || sbb.x0 - req > ko.bbox.x1 ||
                    sbb.y1 + req < ko.bbox.y0 || sbb.y0 - req > ko.bbox.y1) {
                    continue;
                }
                if (segment_closer_than(a, b, ko.shape, req)) return false;
            }

            for (const auto& kb : extra_keepouts) {
                const std::vector<Vec2> rect = {{kb.x0, kb.y0}, {kb.x1, kb.y0}, {kb.x1, kb.y1}, {kb.x0, kb.y1}};
                const Shape sh = Shape::polygon(rect);
                const double req = half_w + r.clearance_um + r.static_margin_um;
                if (sbb.x1 + req < kb.x0 || sbb.x0 - req > kb.x1 ||
                    sbb.y1 + req < kb.y0 || sbb.y0 - req > kb.y1) {
                    continue;
                }
                if (segment_closer_than(a, b, sh, req)) return false;
            }

            for (const auto& z : filled_zones) {
                if (z.layer != layer || z.net_name == net) continue;
                const double pair_clr = std::max(r.clearance_um, clearance_for(z.net_name));
                const double req = half_w + pair_clr + r.static_margin_um;
                if (sbb.x1 + req < z.bbox.x0 || sbb.x0 - req > z.bbox.x1 ||
                    sbb.y1 + req < z.bbox.y0 || sbb.y0 - req > z.bbox.y1) {
                    continue;
                }
                if (segment_closer_than(a, b, z.shape, req)) return false;
            }
        }

        for (const auto& s : segs) {
            if (!s.active || s.layer != layer) continue;
            if (!s.newly_added && s.top_level_index == skip_top_idx) continue;
            if (is_unchanged_lead && !s.newly_added) continue;
            if (s.net_name == net) continue;
            const double base_clr = (!mate_net.empty() && s.net_name == mate_net)
                                        ? (r.pair_gap_um + r.routed_margin_um)
                                        : (std::max(r.clearance_um, clearance_for(s.net_name)) + r.static_margin_um);
            const double req = half_w + s.half_w + base_clr;
            if (sbb.x1 + req < s.bbox.x0 || sbb.x0 - req > s.bbox.x1 ||
                sbb.y1 + req < s.bbox.y0 || sbb.y0 - req > s.bbox.y1) {
                continue;
            }
            if (dist_segment_segment(a, b, s.a, s.b) + kEpsUm < req) return false;
        }
        return true;
    }

    bool polyline_self_clear(int layer, const std::vector<Vec2>& pts, double width_um,
                             std::string_view net, std::size_t skip_top_idx,
                             Vec2 orig_start, Vec2 orig_end, double min_self_gap_um,
                             double clearance_um, std::size_t meander_first_seg,
                             std::size_t meander_last_seg) const {
        const std::size_t n_segs = (pts.size() >= 2) ? (pts.size() - 1) : 0;
        const double req_finger_center = width_um + min_self_gap_um;

        for (std::size_t i = 0; i < n_segs; ++i) {
            const Vec2 di = pts[i + 1] - pts[i];
            const double li = norm(di);
            if (li <= kEpsUm) continue;
            const Vec2 ui = di * (1.0 / li);
            for (std::size_t j = i + 2; j < n_segs; ++j) {
                const Vec2 dj = pts[j + 1] - pts[j];
                const double lj = norm(dj);
                if (lj <= kEpsUm) continue;
                const Vec2 uj = dj * (1.0 / lj);
                const double d = dist_segment_segment(pts[i], pts[i + 1], pts[j], pts[j + 1]);
                if (d <= 1.0) return false;
                if (dot(ui, uj) < -0.5 && d + 1e-3 < req_finger_center) return false;
            }
        }

        // Prevent excursion segments from shorting back onto other copper of the same net.
        for (const auto& s : segs) {
            if (!s.active || s.layer != layer || s.net_name != net) continue;
            if (!s.newly_added && s.top_level_index == skip_top_idx) continue;
            const bool touches_start = pts_near(s.a, orig_start) || pts_near(s.b, orig_start);
            const bool touches_end = pts_near(s.a, orig_end) || pts_near(s.b, orig_end);
            for (std::size_t i = meander_first_seg; i < meander_last_seg && i < n_segs; ++i) {
                if (i == 0 && touches_start) continue;
                if (i + 1 == n_segs && touches_end) continue;
                const double gap = (touches_start || touches_end) ? 1.0 : clearance_um;
                const double req = width_um * 0.5 + s.half_w + gap;
                if (dist_segment_segment(pts[i], pts[i + 1], s.a, s.b) + 1e-3 < req) return false;
            }
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// 45-degree trombone meander geometry (single-sided and alternating)
// ---------------------------------------------------------------------------

struct TromboneSpec {
    int bumps = 1;
    double amplitude_um = 0.0;
    double miter_um = 0.0;
    double flat_top_um = 0.0;
    double spacer_um = 0.0;
    double min_self_gap_um = 0.0;
    double longitudinal_span_um = 0.0;
    bool alternating = false;
    double side_sign = 1.0;  // +1 or -1
};

double bump_delta_l(double h, double miter) {
    if (h <= 2.0 * miter) return 2.0 * (kSqrt2 - 1.0) * h;
    return 2.0 * h - 4.0 * (2.0 - kSqrt2) * miter;
}

double bump_base_span(double h, double miter, double flat_top) {
    if (h <= 2.0 * miter) return 2.0 * h + flat_top;
    return 4.0 * miter + flat_top;
}

double solve_amplitude_for_delta_l(double delta_l_one, double miter) {
    const double pure45_max = 4.0 * (kSqrt2 - 1.0) * miter;
    if (delta_l_one <= pure45_max) {
        return delta_l_one / (2.0 * (kSqrt2 - 1.0));
    }
    return 0.5 * (delta_l_one + 4.0 * (2.0 - kSqrt2) * miter);
}

struct GeneratedTrombone {
    std::vector<Vec2> full_pts;
    std::size_t meander_first_seg = 0;
    std::size_t meander_last_seg = 0;
    double added_length_um = 0.0;
};

GeneratedTrombone construct_trombone_polyline(Vec2 seg_start, Vec2 seg_end, Vec2 tangent,
                                              Vec2 normal, double seg_len_um,
                                              double s_start_um, const TromboneSpec& spec) {
    GeneratedTrombone gp;
    auto pt = [&](double s, double off) -> Vec2 { return snap_pt(seg_start + tangent * s + normal * off); };

    gp.full_pts.push_back(seg_start);
    if (s_start_um > 1.0) {
        gp.full_pts.push_back(pt(s_start_um, 0.0));
    }
    gp.meander_first_seg = gp.full_pts.size() - 1;

    double s = s_start_um;
    const double h = spec.amplitude_um;
    const double m = spec.miter_um;
    const double f = spec.flat_top_um;

    auto push_if_moved = [&](Vec2 p) {
        if (norm(p - gp.full_pts.back()) > 0.5) gp.full_pts.push_back(p);
    };

    for (int b = 0; b < spec.bumps; ++b) {
        if (b > 0 && spec.spacer_um > 1.0) {
            s += spec.spacer_um;
            push_if_moved(pt(s, 0.0));
        }
        const double sgn = spec.alternating ? ((b % 2 == 0) ? spec.side_sign : -spec.side_sign) : spec.side_sign;
        if (h <= 2.0 * m + 1e-3) {
            s += h;
            push_if_moved(pt(s, sgn * h));
            if (f > 1.0) {
                s += f;
                push_if_moved(pt(s, sgn * h));
            }
            s += h;
            push_if_moved(pt(s, 0.0));
        } else {
            s += m;
            push_if_moved(pt(s, sgn * m));
            push_if_moved(pt(s, sgn * (h - m)));
            s += m;
            push_if_moved(pt(s, sgn * h));
            if (f > 1.0) {
                s += f;
                push_if_moved(pt(s, sgn * h));
            }
            s += m;
            push_if_moved(pt(s, sgn * (h - m)));
            push_if_moved(pt(s, sgn * m));
            s += m;
            push_if_moved(pt(s, 0.0));
        }
    }

    gp.meander_last_seg = gp.full_pts.size() - 1;
    if (norm(seg_end - gp.full_pts.back()) > 1.0) {
        gp.full_pts.push_back(seg_end);
    } else {
        gp.full_pts.back() = seg_end;
    }

    double total_len = 0.0;
    for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
        total_len += norm(gp.full_pts[i + 1] - gp.full_pts[i]);
    }
    gp.added_length_um = std::max(0.0, total_len - seg_len_um);
    return gp;
}

struct StraightRun {
    const KiCadSegment* seg = nullptr;
    int layer_idx = -1;
    double length_um = 0.0;
    double ps_per_um = 0.0;
    Vec2 tangent;
    Vec2 preferred_normal;
    bool has_mate = false;
    std::string mate_net;
};

Vec2 compute_preferred_normal(const KiCadSegment& seg, const KiCadPcb& pcb, std::string_view mate_net) {
    const double len = seg.length_um();
    const Vec2 t = (seg.end_um - seg.start_um) * (1.0 / std::max(kEpsUm, len));
    const Vec2 n_left{-t.y, t.x};
    if (mate_net.empty()) return n_left;

    const Vec2 mid = (seg.start_um + seg.end_um) * 0.5;
    double best_d = std::numeric_limits<double>::infinity();
    Vec2 best_proj = mid;
    bool found = false;
    for (const auto& m : pcb.segments) {
        if (m.net_name != mate_net || m.layer != seg.layer) continue;
        const double ml = m.length_um();
        if (ml <= kEpsUm) continue;
        const Vec2 md = m.end_um - m.start_um;
        const double u = std::clamp(dot(mid - m.start_um, md) / (ml * ml), 0.0, 1.0);
        const Vec2 proj = m.start_um + md * u;
        const double d = norm(mid - proj);
        if (d < best_d) {
            best_d = d;
            best_proj = proj;
            found = true;
        }
    }
    if (!found || best_d <= kEpsUm) return n_left;
    const Vec2 away = mid - best_proj;
    return (dot(away, n_left) >= 0.0) ? n_left : Vec2{t.y, -t.x};
}

std::optional<std::pair<TromboneSpec, GeneratedTrombone>> try_place_delta_l_on_run(
    const StraightRun& run, double target_dl_um, const NetClearanceInfo& clr,
    const MatchBoardContext& ctx, const LengthMatchOptions& options) {
    const double w = run.seg->width_um;
    const double lead = std::min(options.lead_margin_um, 0.15 * run.length_um);
    const double eff_lead = std::max(w, lead);
    const double avail_len = run.length_um - 2.0 * eff_lead;
    if (avail_len <= 2.0 * w || target_dl_um <= 2.0) return std::nullopt;

    const double min_gap = std::max(options.min_spacing_factor * w, clr.clearance_um + clr.static_margin_um);
    const double miter = std::max(w, 0.5 * min_gap);
    const double flat_top = std::max(min_gap + w, 2.0 * w);
    const double spacer = min_gap + w;
    const double h_cap = options.max_amplitude_um;
    const double max_dl_one = bump_delta_l(h_cap, miter);
    if (max_dl_one <= 1.0) return std::nullopt;

    const int min_bumps = std::max(1, static_cast<int>(std::ceil(target_dl_um / max_dl_one)));
    const int max_bumps = std::min(32, std::max(min_bumps + 6, 8));

    // Order of lateral orientations: preferred side first; for single-ended nets also try opposite
    // side and alternating double-sided trombones when !options.single_sided.
    struct Orientation {
        double side_sign;
        bool alternating;
    };
    std::vector<Orientation> orientations;
    orientations.push_back({1.0, false});
    if (!run.has_mate) {
        orientations.push_back({-1.0, false});
        if (!options.single_sided) {
            orientations.push_back({1.0, true});
            orientations.push_back({-1.0, true});
        }
    }

    const double half_w = 0.5 * w;
    for (const auto& ori : orientations) {
        for (int n = min_bumps; n <= max_bumps; ++n) {
            if (ori.alternating && n < 2) continue;
            const double dl_one = target_dl_um / static_cast<double>(n);
            double m_use = miter;
            double h = solve_amplitude_for_delta_l(dl_one, m_use);
            if (h > 2.0 * m_use && (h - 2.0 * m_use) < 12.0) {
                m_use = std::max(0.5 * w, m_use - 15.0);
                h = solve_amplitude_for_delta_l(dl_one, m_use);
            }
            const double min_h = std::max(0.25 * w, (n > 1) ? options.min_amplitude_um : 0.25 * w);
            if (h > h_cap + 1e-3 || h < min_h) continue;

            const double base_one = bump_base_span(h, m_use, flat_top);
            const double total_span = n * base_one + (n - 1) * spacer;
            if (total_span > avail_len + 1e-3) continue;

            TromboneSpec spec;
            spec.bumps = n;
            spec.amplitude_um = h;
            spec.miter_um = m_use;
            spec.flat_top_um = flat_top;
            spec.spacer_um = spacer;
            spec.min_self_gap_um = min_gap;
            spec.longitudinal_span_um = total_span;
            spec.alternating = ori.alternating;
            spec.side_sign = ori.side_sign;

            const double min_s = eff_lead;
            const double max_s = std::max(min_s, run.length_um - eff_lead - total_span);
            const double mid_s = 0.5 * (min_s + max_s);

            std::vector<double> starts;
            starts.push_back(mid_s);
            if (max_s - min_s > 1.0) {
                starts.push_back(min_s);
                starts.push_back(max_s);
                constexpr int kGrid = 8;
                for (int g = 1; g < kGrid; ++g) {
                    starts.push_back(min_s + (max_s - min_s) * (static_cast<double>(g) / kGrid));
                }
            }

            for (double s_start : starts) {
                const GeneratedTrombone gp = construct_trombone_polyline(
                    run.seg->start_um, run.seg->end_um, run.tangent, run.preferred_normal,
                    run.length_um, s_start, spec);
                if (gp.full_pts.size() < 3) continue;

                bool all_clear = true;
                for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
                    const bool is_lead = (i < gp.meander_first_seg || i >= gp.meander_last_seg);
                    if (!ctx.segment_clear(run.layer_idx, gp.full_pts[i], gp.full_pts[i + 1], half_w,
                                           run.seg->net_name, run.mate_net, run.seg->top_level_index,
                                           clr, options.extra_keepout_boxes_um, is_lead)) {
                        all_clear = false;
                        break;
                    }
                }
                if (all_clear) {
                    if (!ctx.polyline_self_clear(run.layer_idx, gp.full_pts, w, run.seg->net_name,
                                                 run.seg->top_level_index, run.seg->start_um, run.seg->end_um,
                                                 spec.min_self_gap_um, clr.clearance_um,
                                                 gp.meander_first_seg, gp.meander_last_seg)) {
                        all_clear = false;
                    }
                }
                if (all_clear) {
                    return std::make_pair(spec, gp);
                }
            }
        }
    }
    return std::nullopt;
}

// Find full or maximal DRC-clean partial trombone on one straight run via binary search.
std::optional<std::pair<TromboneSpec, GeneratedTrombone>> find_best_trombone_on_run(
    const StraightRun& run, double target_dl_um, const NetClearanceInfo& clr,
    const MatchBoardContext& ctx, const LengthMatchOptions& options) {
    if (auto full = try_place_delta_l_on_run(run, target_dl_um, clr, ctx, options)) {
        return full;
    }
    // Binary search largest feasible partial delta_l on this run for clean spillover / partial tune.
    double lo = std::min(target_dl_um, std::max(25.0, 0.5 * run.seg->width_um));
    double hi = target_dl_um;
    std::optional<std::pair<TromboneSpec, GeneratedTrombone>> best;

    if (auto low_try = try_place_delta_l_on_run(run, lo, clr, ctx, options)) {
        best = std::move(low_try);
    } else {
        return std::nullopt;
    }

    for (int iter = 0; iter < 10; ++iter) {
        if (hi - lo < 10.0) break;
        const double mid = 0.5 * (lo + hi);
        if (auto trial = try_place_delta_l_on_run(run, mid, clr, ctx, options)) {
            best = std::move(trial);
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// Chain measurement
// ---------------------------------------------------------------------------

SeriesChainBreakdown measure_chain(const KiCadPcb& pcb, const NetChainSpec& chain,
                                   const BoardDelayModel& model, const LengthMatchOptions& options,
                                   std::vector<std::string>& assumptions) {
    SeriesChainBreakdown br;
    br.net_names = chain.net_names;
    br.series_components = chain.series_components;

    std::map<std::string, std::pair<double, double>> by_layer;  // layer -> (len_um, delay_ps)
    bool used_die_delay = false;
    bool used_die_length_est = false;

    const auto all_arcs = extract_copper_arcs(pcb);
    for (const auto& net_name : chain.net_names) {
        // 1. Copper segments and copper arcs
        const auto segs = pcb.segments_on_net(net_name);
        for (const auto* s : segs) {
            const double len = s->length_um();
            if (len <= kEpsUm) continue;
            const double d_ps = len * model.ps_per_um(s->layer);
            br.copper_length_um += len;
            br.copper_delay_ps += d_ps;
            by_layer[s->layer].first += len;
            by_layer[s->layer].second += d_ps;
        }
        for (const auto& ca : all_arcs) {
            if (ca.net_name != net_name || ca.length_um <= kEpsUm) continue;
            const double d_ps = ca.length_um * model.ps_per_um(ca.layer);
            br.copper_length_um += ca.length_um;
            br.copper_delay_ps += d_ps;
            by_layer[ca.layer].first += ca.length_um;
            by_layer[ca.layer].second += d_ps;
        }

        // 2. Vias and spanned dielectric barrel height/delay
        const auto vias = pcb.vias_on_net(net_name);
        const auto pads = pcb.pads_on_net(net_name);
        for (const auto* v : vias) {
            ++br.via_count;
            // Determine actually connected copper layers at this via's XY position.
            std::vector<std::pair<int, std::string>> touched;
            auto add_layer_touch = [&](const std::string& lname) {
                if (lname.empty()) return;
                const auto* lay = pcb.find_layer(lname);
                const int ord = (lay && lay->copper_order >= 0) ? lay->copper_order : 0;
                for (const auto& existing : touched) {
                    if (existing.second == lname) return;
                }
                touched.push_back({ord, lname});
            };
            const double touch_r = v->size_um * 0.5 + 10.0;
            for (const auto* s : segs) {
                if (norm(s->start_um - v->position_um) <= touch_r ||
                    norm(s->end_um - v->position_um) <= touch_r) {
                    add_layer_touch(s->layer);
                }
            }
            for (const auto* p : pads) {
                if (norm(p->position_um - v->position_um) <= touch_r + std::max(p->size_um.x, p->size_um.y) * 0.5) {
                    for (const auto& l : p->copper_layers) add_layer_touch(l);
                }
            }
            std::string l_from = v->start_layer;
            std::string l_to = v->end_layer;
            if (touched.size() >= 2) {
                std::sort(touched.begin(), touched.end());
                l_from = touched.front().second;
                l_to = touched.back().second;
            }
            double vb_len = 0.0, vb_ps = 0.0;
            compute_via_barrel_contribution(pcb, model, l_from, l_to, vb_len, vb_ps, assumptions);
            br.via_barrel_length_um += vb_len;
            br.via_barrel_delay_ps += vb_ps;
        }

        // 3. Per-pad (die_length ...) and (die_delay ...)
        for (const auto* p : pads) {
            const bool has_len = p->package_length_um.has_value() && *p->package_length_um > 0.0;
            const bool has_del = p->package_delay_ps.has_value() && *p->package_delay_ps > 0.0;
            if (!has_len && !has_del) continue;
            if (has_len) br.die_length_um += *p->package_length_um;
            if (has_del) {
                br.die_delay_ps += *p->package_delay_ps;
                used_die_delay = true;
            } else if (has_len) {
                double p_ps_per_um = std::sqrt(kDefaultFr4StriplineErEff) / kSpeedOfLightUmPerPs;
                if (!p->copper_layers.empty()) {
                    p_ps_per_um = model.ps_per_um(p->copper_layers.front());
                }
                br.die_delay_ps += (*p->package_length_um) * p_ps_per_um;
                used_die_length_est = true;
                push_unique(assumptions,
                            "pad die_length without explicit die_delay converted to delay using connected "
                            "pad-layer propagation velocity");
            }
        }
    }

    for (const auto& [lname, ld] : by_layer) {
        br.layer_contributions.push_back({lname, ld.first, ld.second});
    }
    if (used_die_delay && used_die_length_est) br.die_delay_source = "mixed";
    else if (used_die_delay) br.die_delay_source = "die_delay";
    else if (used_die_length_est) br.die_delay_source = "estimated_from_die_length";
    else br.die_delay_source = "none";

    br.total_length_um = br.copper_length_um + (options.include_via_barrel ? br.via_barrel_length_um : 0.0) +
                         br.die_length_um;
    br.total_delay_ps = br.copper_delay_ps + br.via_barrel_delay_ps + br.die_delay_ps;
    return br;
}

// ---------------------------------------------------------------------------
// KiCad .kicad_pro tuning pattern settings helper
// ---------------------------------------------------------------------------

void apply_kicad_pro_tuning_defaults(std::string_view pro_json, LengthMatchOptions& opts) {
    if (pro_json.empty()) return;
    JsonValue root;
    if (!JsonParser(pro_json).parse(root, nullptr)) return;
    const JsonValue* board = root.get("board");
    const JsonValue* ds = board ? board->get("design_settings") : nullptr;
    const JsonValue* tps = ds ? ds->get("tuning_pattern_settings") : nullptr;
    const JsonValue* std_def = tps ? tps->get("single_track_defaults") : nullptr;
    if (!std_def || std_def->kind != JsonValue::Kind::Object) return;

    if (const auto* ma = std_def->get("max_amplitude"); ma && ma->kind == JsonValue::Kind::Number && ma->nval > 0.0) {
        // Honor project setting if caller left default untouched.
        if (std::abs(opts.max_amplitude_um - 3000.0) < 1e-6) {
            opts.max_amplitude_um = std::max(opts.min_amplitude_um, ma->nval * 1000.0);
        }
    }
    if (const auto* mi = std_def->get("min_amplitude"); mi && mi->kind == JsonValue::Kind::Number && mi->nval > 0.0) {
        if (std::abs(opts.min_amplitude_um - 150.0) < 1e-6) {
            opts.min_amplitude_um = mi->nval * 1000.0;
        }
    }
    if (const auto* ss = std_def->get("single_sided"); ss && ss->kind == JsonValue::Kind::Bool) {
        opts.single_sided = opts.single_sided || ss->bval;
    }
}

// ---------------------------------------------------------------------------
// Multi-run spillover tuning for one single-ended chain (or one diff-pair leg)
// ---------------------------------------------------------------------------

struct LegTuneOutcome {
    double added_length_um = 0.0;
    double added_delay_ps = 0.0;
    std::vector<MeanderRunRecord> runs;
    std::vector<std::string> locked_uuids;
    std::vector<std::string> notes;
};

LegTuneOutcome tune_chain_deficit(const KiCadPcb& pcb, const NetChainSpec& chain,
                                  const std::string& mate_net, double deficit_um, double deficit_ps,
                                  LengthMatchMode mode, double tol_um, double tol_ps,
                                  const BoardDelayModel& delay_model, const KiCadDesignRules* rules,
                                  MatchBoardContext& ctx, KiCadEditSet& edits,
                                  const std::set<std::size_t>& already_replaced,
                                  std::set<std::size_t>& newly_replaced,
                                  const std::set<std::string>& protected_uuids,
                                  const LengthMatchOptions& options,
                                  const std::string& group_name) {
    LegTuneOutcome out;
    double rem_um = std::max(0.0, deficit_um);
    double rem_ps = std::max(0.0, deficit_ps);

    auto within_tol = [&]() -> bool {
        return (mode == LengthMatchMode::Time) ? (rem_ps <= tol_ps + 1e-6) : (rem_um <= tol_um + 1e-3);
    };
    if (within_tol()) return out;

    // Collect all eligible straight runs across all nets of this chain.
    std::vector<StraightRun> runs;
    for (const auto& net_name : chain.net_names) {
        for (const auto* seg : pcb.segments_on_net(net_name)) {
            if (already_replaced.count(seg->top_level_index) || newly_replaced.count(seg->top_level_index)) continue;
            if (options.respect_protected && (seg->locked || (!seg->uuid.empty() && protected_uuids.count(seg->uuid)))) {
                continue;
            }
            const double len = seg->length_um();
            if (len < 3.0 * seg->width_um + 100.0) continue;
            const int lidx = ctx.layer_index(seg->layer);
            if (lidx < 0) continue;

            StraightRun sr;
            sr.seg = seg;
            sr.layer_idx = lidx;
            sr.length_um = len;
            sr.ps_per_um = delay_model.ps_per_um(seg->layer);
            sr.tangent = (seg->end_um - seg->start_um) * (1.0 / len);
            sr.preferred_normal = compute_preferred_normal(*seg, pcb, mate_net);
            sr.has_mate = !mate_net.empty();
            sr.mate_net = mate_net;
            runs.push_back(sr);
        }
    }

    // Deterministic order: longest straight segments first so primary runs take meanders before spillover.
    std::stable_sort(runs.begin(), runs.end(), [](const StraightRun& a, const StraightRun& b) {
        if (std::abs(a.length_um - b.length_um) > 1.0) return a.length_um > b.length_um;
        if (a.layer_idx != b.layer_idx) return a.layer_idx < b.layer_idx;
        if (a.seg->net_name != b.seg->net_name) return a.seg->net_name < b.seg->net_name;
        return a.seg->top_level_index < b.seg->top_level_index;
    });

    for (const auto& run : runs) {
        if (within_tol()) break;
        const double local_target_um = (mode == LengthMatchMode::Time)
                                           ? (rem_ps / std::max(1e-9, run.ps_per_um))
                                           : rem_um;
        if (local_target_um <= 5.0) break;

        const NetClearanceInfo clr = resolve_clearance_for_net(
            rules, run.seg->net_name, options.static_margin_um, options.routed_margin_um,
            options.use_kicad_default_floors);

        auto placed = find_best_trombone_on_run(run, local_target_um, clr, ctx, options);
        if (!placed) continue;

        const auto& [spec, gp] = *placed;
        if (gp.added_length_um < 5.0) continue;

        // Commit to live context and KiCadEditSet!
        ctx.deactivate_segment(run.seg->top_level_index);
        newly_replaced.insert(run.seg->top_level_index);
        edits.remove_top_level_indices.push_back(run.seg->top_level_index);

        MeanderRunRecord rec;
        rec.net_name = run.seg->net_name;
        rec.layer = run.seg->layer;
        rec.replaced_segment_top_level_index = run.seg->top_level_index;
        rec.bump_count = spec.bumps;
        rec.amplitude_um = spec.amplitude_um;
        rec.added_length_um = gp.added_length_um;
        rec.added_delay_ps = gp.added_length_um * run.ps_per_um;

        for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
            KiCadSegment nseg;
            nseg.start_um = gp.full_pts[i];
            nseg.end_um = gp.full_pts[i + 1];
            nseg.width_um = run.seg->width_um;
            nseg.layer = run.seg->layer;
            nseg.net_name = run.seg->net_name;
            nseg.net_id = run.seg->net_id;
            const bool is_meander_seg = (i >= gp.meander_first_seg && i < gp.meander_last_seg);
            nseg.locked = is_meander_seg && options.lock_tuned_segments;

            std::ostringstream seed;
            seed << "lm69|" << group_name << "|" << nseg.net_name << "|" << nseg.layer << "|"
                 << run.seg->top_level_index << "|" << i << "|"
                 << format_clean_num(nseg.start_um.x, 2) << "," << format_clean_num(nseg.start_um.y, 2) << "|"
                 << format_clean_num(nseg.end_um.x, 2) << "," << format_clean_num(nseg.end_um.y, 2);
            nseg.uuid = deterministic_uuid(seed.str());
            if (is_meander_seg) {
                rec.locked_segment_uuids.push_back(nseg.uuid);
                out.locked_uuids.push_back(nseg.uuid);
            }
            ctx.add_live_segment(run.layer_idx, nseg.start_um, nseg.end_um, nseg.width_um, nseg.net_name);
            edits.add_segments.push_back(std::move(nseg));
            ++rec.emitted_segment_count;
        }

        out.added_length_um += rec.added_length_um;
        out.added_delay_ps += rec.added_delay_ps;
        rem_um = std::max(0.0, rem_um - rec.added_length_um);
        rem_ps = std::max(0.0, rem_ps - rec.added_delay_ps);
        out.runs.push_back(std::move(rec));
    }

    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Group spec parsing (CLI string & JSON config)
// ---------------------------------------------------------------------------

bool parse_length_group_spec(std::string_view spec, LengthMatchGroupSpec& out, std::string* error) {
    out = LengthMatchGroupSpec{};
    const std::string trimmed = trim_ws(spec);
    if (trimmed.empty()) {
        if (error) *error = "length group spec is empty";
        return false;
    }
    const std::string low = to_lower_ascii(trimmed);
    if (low == "auto") {
        out.name = "auto";
        out.source = LengthGroupSource::AutoDDR;
        return true;
    }
    if (low == "profiles") {
        out.name = "profiles";
        out.source = LengthGroupSource::KiCadTuningProfile;
        return true;
    }

    const std::size_t colon = trimmed.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= trimmed.size()) {
        if (error) *error = "expected 'auto', 'profiles', or 'NAME:PAT1,PAT2[;tol=...][;target=...][;pair=...]'";
        return false;
    }
    out.name = trim_ws(trimmed.substr(0, colon));
    out.source = LengthGroupSource::Explicit;
    const std::string rest = trimmed.substr(colon + 1);

    // Split by ';' into clauses: first clause is comma-separated net patterns; subsequent clauses are key=val.
    std::vector<std::string> clauses;
    std::size_t pos = 0;
    while (pos <= rest.size()) {
        const std::size_t semi = std::min(rest.find(';', pos), rest.size());
        const std::string cl = trim_ws(rest.substr(pos, semi - pos));
        if (!cl.empty()) clauses.push_back(cl);
        pos = semi + 1;
    }
    if (clauses.empty()) {
        if (error) *error = "length group '" + out.name + "' has no patterns";
        return false;
    }

    auto split_commas = [](std::string_view s, std::vector<std::string>& dst) {
        std::size_t p = 0;
        while (p <= s.size()) {
            const std::size_t c = std::min(s.find(',', p), s.size());
            const std::string item = trim_ws(s.substr(p, c - p));
            if (!item.empty()) dst.push_back(item);
            p = c + 1;
        }
    };

    split_commas(clauses[0], out.net_patterns);

    for (std::size_t i = 1; i < clauses.size(); ++i) {
        const std::string& cl = clauses[i];
        const std::string cl_low = to_lower_ascii(cl);
        if (cl_low == "no-series") {
            out.trace_series_components = false;
            continue;
        }
        if (cl_low == "no-pairs") {
            out.include_diff_pairs = false;
            continue;
        }
        const std::size_t eq = cl.find('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 >= cl.size()) {
            if (error) *error = "invalid length group option '" + cl + "'";
            return false;
        }
        const std::string key = to_lower_ascii(trim_ws(cl.substr(0, eq)));
        const std::string val = trim_ws(cl.substr(eq + 1));
        if (key == "tol" || key == "tolerance") {
            double um = 0.0, ps = 0.0;
            bool is_t = false;
            if (!parse_length_or_time_value(val, um, ps, is_t)) {
                if (error) *error = "invalid tolerance value '" + val + "'";
                return false;
            }
            if (is_t) out.tolerance_ps = ps;
            else out.tolerance_um = um;
        } else if (key == "target") {
            double um = 0.0, ps = 0.0;
            bool is_t = false;
            if (!parse_length_or_time_value(val, um, ps, is_t)) {
                if (error) *error = "invalid target value '" + val + "'";
                return false;
            }
            if (is_t) out.target_delay_ps = ps;
            else out.target_length_um = um;
        } else if (key == "pair" || key == "pairs") {
            split_commas(val, out.diff_pair_names);
        } else {
            if (error) *error = "unknown length group option '" + key + "'";
            return false;
        }
    }

    if (out.net_patterns.empty() && out.diff_pair_names.empty()) {
        if (error) *error = "length group '" + out.name + "' must specify at least one net pattern or pair";
        return false;
    }
    return true;
}

bool parse_length_groups_json(std::string_view json_text, std::vector<LengthMatchGroupSpec>& out,
                              std::string* error) {
    out.clear();
    JsonValue root;
    if (!JsonParser(json_text).parse(root, error)) return false;

    const JsonValue* arr = nullptr;
    if (root.kind == JsonValue::Kind::Array) {
        arr = &root;
    } else if (root.kind == JsonValue::Kind::Object) {
        arr = root.get("groups");
    }
    if (!arr || arr->kind != JsonValue::Kind::Array) {
        if (error) *error = "JSON length config must be an array or an object with a 'groups' array";
        return false;
    }

    for (std::size_t idx = 0; idx < arr->arr.size(); ++idx) {
        const auto& g = arr->arr[idx];
        if (g.kind != JsonValue::Kind::Object) {
            if (error) *error = "group entry " + std::to_string(idx) + " must be an object";
            return false;
        }
        LengthMatchGroupSpec sp;
        sp.source = LengthGroupSource::JsonConfig;
        if (const auto* n = g.get("name"); n && n->kind == JsonValue::Kind::String && !n->sval.empty()) {
            sp.name = n->sval;
        } else {
            sp.name = "group_" + std::to_string(idx);
        }
        if (const auto* nets = g.get("nets"); nets && nets->kind == JsonValue::Kind::Array) {
            for (const auto& item : nets->arr) {
                if (item.kind == JsonValue::Kind::String && !item.sval.empty()) sp.net_patterns.push_back(item.sval);
            }
        }
        if (const auto* pats = g.get("patterns"); pats && pats->kind == JsonValue::Kind::Array) {
            for (const auto& item : pats->arr) {
                if (item.kind == JsonValue::Kind::String && !item.sval.empty()) sp.net_patterns.push_back(item.sval);
            }
        }
        if (const auto* pairs = g.get("diff_pairs"); pairs && pairs->kind == JsonValue::Kind::Array) {
            for (const auto& item : pairs->arr) {
                if (item.kind == JsonValue::Kind::String && !item.sval.empty()) sp.diff_pair_names.push_back(item.sval);
            }
        }
        if (const auto* t = g.get("target_mm"); t && t->kind == JsonValue::Kind::Number && t->nval >= 0.0) {
            sp.target_length_um = t->nval * 1000.0;
        }
        if (const auto* t = g.get("target_ps"); t && t->kind == JsonValue::Kind::Number && t->nval >= 0.0) {
            sp.target_delay_ps = t->nval;
        }
        if (const auto* t = g.get("tolerance_mm"); t && t->kind == JsonValue::Kind::Number && t->nval >= 0.0) {
            sp.tolerance_um = t->nval * 1000.0;
        }
        if (const auto* t = g.get("tolerance_ps"); t && t->kind == JsonValue::Kind::Number && t->nval >= 0.0) {
            sp.tolerance_ps = t->nval;
        }
        if (const auto* s = g.get("trace_series_components"); s && s->kind == JsonValue::Kind::Bool) {
            sp.trace_series_components = s->bval;
        }
        if (const auto* ip = g.get("include_diff_pairs"); ip && ip->kind == JsonValue::Kind::Bool) {
            sp.include_diff_pairs = ip->bval;
        }
        if (!sp.net_patterns.empty() || !sp.diff_pair_names.empty()) {
            out.push_back(std::move(sp));
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Auto DDR2-DDR5 / LPDDR4/5 / HyperRAM classification
// ---------------------------------------------------------------------------

namespace {

struct DdrToken {
    std::string bus_prefix;  // e.g. "DDR3", "RAM", "/DDR3 16x1", ""
    std::string kind;        // "byte_lane", "clock", "addr_cmd"
    int lane = -1;
};

bool parse_trailing_int(std::string_view s, std::size_t start, int& out, std::size_t& end_pos) {
    if (start >= s.size() || !std::isdigit(static_cast<unsigned char>(s[start]))) return false;
    int v = 0;
    std::size_t i = start;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        v = v * 10 + (s[i] - '0');
        ++i;
    }
    out = v;
    end_pos = i;
    return true;
}

std::optional<DdrToken> classify_ddr_net(std::string_view net_name) {
    if (is_power_or_non_signal_net(net_name)) return std::nullopt;
    const auto [sheet, base_raw] = split_hierarchy(net_name);
    const std::string sheet_up = to_upper_ascii(sheet);
    const std::string up = to_upper_ascii(base_raw);
    if (up.empty()) return std::nullopt;

    // Exclude non-DDR SPI / IO clocks explicitly.
    if (up.rfind("SPI", 0) == 0 || up.rfind("IO_", 0) == 0 || up.rfind("I2C", 0) == 0 ||
        up.rfind("UART", 0) == 0 || up.rfind("USB", 0) == 0) {
        return std::nullopt;
    }

    std::string bus_prefix = sheet;
    std::string sig = up;
    bool has_mem_prefix = (sheet_up.find("DDR") != std::string::npos || sheet_up.find("RAM") != std::string::npos);

    // Strip known bus prefixes like DDR3_, DDR4_, DDR5_, LPDDR4_, LPDDR5_, DRAM_, RAM_, MEM_.
    static const char* kPrefixes[] = {"LPDDR5_", "LPDDR4_", "LPDDR3_", "LPDDR_", "DDR5_", "DDR4_",
                                      "DDR3_",   "DDR2_",   "DDR_",    "SDRAM_", "DRAM_", "RAM_",
                                      "MEM_"};
    for (const char* pfx : kPrefixes) {
        const std::string_view pv(pfx);
        if (sig.size() > pv.size() && sig.rfind(pv, 0) == 0) {
            bus_prefix = sheet.empty() ? std::string(pv.substr(0, pv.size() - 1))
                                       : (sheet + "/" + std::string(pv.substr(0, pv.size() - 1)));
            sig = sig.substr(pv.size());
            has_mem_prefix = true;
            break;
        }
    }

    // Allwinner / SDRAM single-letter 'S' prefix inside a DDR sheet (SDQ0, SDQS0P, SDQM0, SA0, SBA0, SCKP, SRAS, SCAS, SWE).
    std::string s_stripped = sig;
    if (has_mem_prefix && sig.size() >= 3 && sig[0] == 'S' &&
        (sig.rfind("SDQ", 0) == 0 || sig.rfind("SDM", 0) == 0 || sig.rfind("SA", 0) == 0 ||
         sig.rfind("SBA", 0) == 0 || sig.rfind("SCK", 0) == 0 || sig.rfind("SRAS", 0) == 0 ||
         sig.rfind("SCAS", 0) == 0 || sig.rfind("SWE", 0) == 0 || sig.rfind("SCS", 0) == 0 ||
         sig.rfind("SCKE", 0) == 0 || sig.rfind("SODT", 0) == 0 || sig.rfind("SRST", 0) == 0)) {
        s_stripped = sig.substr(1);
    }

    // Strip trailing active-low markers (#, ~, _N, _B) for command classification only.
    auto strip_polarity = [](const std::string& s) -> std::string {
        std::string r = s;
        while (!r.empty() && (r.back() == '#' || r.back() == '~' || r.back() == '+' || r.back() == '-')) {
            r.pop_back();
        }
        if (r.size() > 2 && (r.substr(r.size() - 2) == "_P" || r.substr(r.size() - 2) == "_N" ||
                             r.substr(r.size() - 2) == "_T" || r.substr(r.size() - 2) == "_C" ||
                             r.substr(r.size() - 2) == "_B")) {
            r.resize(r.size() - 2);
        }
        return r;
    };

    const std::string core = strip_polarity(s_stripped);
    int num = 0;
    std::size_t end_pos = 0;

    // 1. Byte-lane strobes: DQS0..7, LDQS (lane 0), UDQS (lane 1)
    if (core == "LDQS") return DdrToken{bus_prefix, "byte_lane", 0};
    if (core == "UDQS") return DdrToken{bus_prefix, "byte_lane", 1};
    if (s_stripped.rfind("DQS", 0) == 0 && parse_trailing_int(s_stripped, 3, num, end_pos)) {
        if (num >= 0 && num <= 15) return DdrToken{bus_prefix, "byte_lane", num};
    }

    // 2. Byte-lane data mask / DBI: DM0..7, DQM0..7, DBI0..7, LDM (lane 0), UDM (lane 1)
    if (core == "LDM" || core == "LDQM") return DdrToken{bus_prefix, "byte_lane", 0};
    if (core == "UDM" || core == "UDQM") return DdrToken{bus_prefix, "byte_lane", 1};
    if (core.rfind("DQM", 0) == 0 && parse_trailing_int(core, 3, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 15) return DdrToken{bus_prefix, "byte_lane", num};
    }
    if (core.rfind("DM", 0) == 0 && parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 15) return DdrToken{bus_prefix, "byte_lane", num};
    }
    if (core.rfind("DBI", 0) == 0 && parse_trailing_int(core, 3, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 15) return DdrToken{bus_prefix, "byte_lane", num};
    }

    // 3. Byte-lane data bits: DQ0..63, or D0..63 under a memory prefix (RAM_D0..15)
    if (core.rfind("DQ", 0) == 0 && parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 127) return DdrToken{bus_prefix, "byte_lane", num / 8};
    }
    if (has_mem_prefix && core.size() >= 2 && core[0] == 'D' &&
        parse_trailing_int(core, 1, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 127) return DdrToken{bus_prefix, "byte_lane", num / 8};
    }

    // 4. Clock pairs: CK, CK0/1, CKP/CKN, CLK (only when memory prefix present or explicit CK_P/N)
    if (core == "CK" || core == "CKP" || core == "CKN" ||
        (core.rfind("CK", 0) == 0 && parse_trailing_int(core, 2, num, end_pos) &&
         (end_pos == core.size() || (end_pos + 1 == core.size() && (core.back() == 'P' || core.back() == 'N'))))) {
        if (has_mem_prefix || split_diff_pair_suffix(net_name).has_value()) {
            return DdrToken{bus_prefix, "clock", -1};
        }
    }

    // 5. Address & Command: ADDR*, A0..17 (with mem prefix), CA0..9, BA0..3, BG0..1, RAS, CAS, WE, CMD*, CS*, CKE*, ODT*, ACT, RST/RESET
    if (core.rfind("ADDR", 0) == 0 && parse_trailing_int(core, 4, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core.rfind("CMD", 0) == 0) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (has_mem_prefix && core.size() >= 2 && core[0] == 'A' &&
        parse_trailing_int(core, 1, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (has_mem_prefix && core.rfind("CA", 0) == 0 &&
        parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if ((core.rfind("BA", 0) == 0 || core.rfind("BG", 0) == 0) &&
        parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core == "RAS" || core == "CAS" || core == "WE" || core == "ACT" ||
        core == "CKE" || core == "ODT" || core == "CS" ||
        (has_mem_prefix && (core == "RST" || core == "RESET")) ||
        ((core.rfind("CKE", 0) == 0 || core.rfind("ODT", 0) == 0) &&
         parse_trailing_int(core, 3, num, end_pos) && end_pos == core.size()) ||
        (has_mem_prefix && core.rfind("CS", 0) == 0 &&
         parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size())) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    return std::nullopt;
}

}  // namespace

std::vector<LengthMatchGroupSpec> discover_auto_ddr_groups(const KiCadPcb& pcb) {
    std::map<std::string, LengthMatchGroupSpec> groups;

    for (const auto& net : pcb.nets) {
        if (net.name.empty()) continue;
        const auto tok = classify_ddr_net(net.name);
        if (!tok) continue;

        std::string gname;
        const std::string pfx = tok->bus_prefix.empty() ? "ddr" : tok->bus_prefix;
        if (tok->kind == "byte_lane") {
            gname = pfx + "_byte_lane_" + std::to_string(tok->lane);
        } else if (tok->kind == "clock") {
            gname = pfx + "_clock";
        } else {
            gname = pfx + "_addr_cmd";
        }

        auto& gs = groups[gname];
        if (gs.name.empty()) {
            gs.name = gname;
            gs.source = LengthGroupSource::AutoDDR;
            gs.include_diff_pairs = true;
            gs.trace_series_components = true;
        }
        push_unique(gs.net_patterns, net.name);
    }

    std::vector<LengthMatchGroupSpec> out;
    for (auto& [_, gs] : groups) {
        // Keep groups that have at least 2 nets (or a clock differential pair of 2 nets).
        if (gs.net_patterns.size() >= 2) {
            out.push_back(std::move(gs));
        }
    }
    return out;
}

std::vector<LengthMatchGroupSpec> discover_kicad_tuning_profile_groups(
    const KiCadPcb& pcb, const KiCadDesignRules& rules, std::string_view pro_json_text) {
    std::map<std::string, LengthMatchGroupSpec> by_profile;

    // 1. Parse optional KiCad 10 tuning_profiles metadata from .kicad_pro JSON.
    std::map<std::string, std::pair<std::optional<double>, std::optional<double>>> profile_targets;
    if (!pro_json_text.empty()) {
        JsonValue root;
        if (JsonParser(pro_json_text).parse(root, nullptr)) {
            if (const auto* tp = root.get("tuning_profiles"); tp && tp->kind == JsonValue::Kind::Object) {
                for (const auto& [k, v] : tp->obj) {
                    if (v.kind != JsonValue::Kind::Array) continue;
                    for (const auto& elem : v.arr) {
                        if (elem.kind != JsonValue::Kind::Object) continue;
                        const auto* name_v = elem.get("name");
                        if (!name_v || name_v->kind != JsonValue::Kind::String || name_v->sval.empty()) continue;
                        std::optional<double> target_um;
                        std::optional<double> tol_um;
                        if (const auto* tl = elem.get("target_length_mm"); tl && tl->kind == JsonValue::Kind::Number) {
                            target_um = tl->nval * 1000.0;
                        }
                        if (const auto* to = elem.get("tolerance_mm"); to && to->kind == JsonValue::Kind::Number) {
                            tol_um = to->nval * 1000.0;
                        }
                        profile_targets[name_v->sval] = {target_um, tol_um};
                    }
                }
            }
        }
    }

    // 2. Group nets belonging to net classes with a non-empty KiCad 10 `tuning_profile`.
    for (const auto& net : pcb.nets) {
        if (net.name.empty() || is_power_or_non_signal_net(net.name)) continue;
        const auto classes = rules.net_classes_for_net(net.name);
        for (const auto& cname : classes) {
            const auto* nc = rules.find_net_class(cname);
            if (!nc || nc->tuning_profile.empty()) continue;
            auto& gs = by_profile[nc->tuning_profile];
            if (gs.name.empty()) {
                gs.name = "profile:" + nc->tuning_profile;
                gs.source = LengthGroupSource::KiCadTuningProfile;
                gs.include_diff_pairs = true;
                gs.trace_series_components = true;
                auto it = profile_targets.find(nc->tuning_profile);
                if (it != profile_targets.end()) {
                    gs.target_length_um = it->second.first;
                    gs.tolerance_um = it->second.second;
                }
            }
            push_unique(gs.net_patterns, net.name);
        }
    }

    std::vector<LengthMatchGroupSpec> out;
    for (auto& [_, gs] : by_profile) {
        if (gs.net_patterns.size() >= 2 || gs.target_length_um.has_value()) {
            out.push_back(std::move(gs));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Lossless board-property encoding/decoding for protected length-matched nets
// ---------------------------------------------------------------------------

KiCadBoardProperty encode_protected_nets_property(const std::vector<ProtectedLengthNetMetadata>& entries) {
    std::ostringstream os;
    os << "(hr_length_matched_nets (version 1)";
    for (const auto& e : entries) {
        os << " (entry (group " << quote_kicad_string(e.group_name) << ") (member "
           << quote_kicad_string(e.member_name) << ") (nets";
        for (const auto& n : e.nets) os << " " << quote_kicad_string(n);
        os << ") (uuids";
        for (const auto& u : e.locked_segment_uuids) os << " " << quote_kicad_string(u);
        os << "))";
    }
    os << ")";
    KiCadBoardProperty prop;
    prop.key = kProtectedNetsPropertyKey;
    prop.value = os.str();
    return prop;
}

std::vector<ProtectedLengthNetMetadata> decode_protected_nets_property(const KiCadBoardProperty& prop,
                                                                       std::string* error) {
    std::vector<ProtectedLengthNetMetadata> out;
    if (prop.key != kProtectedNetsPropertyKey) return out;
    try {
        const KiCadSExpr root = parse_kicad_sexpr(prop.value);
        if (root.head() != "hr_length_matched_nets") {
            if (error) *error = "property '" + prop.key + "' does not start with (hr_length_matched_nets ...)";
            return out;
        }
        for (const auto* en : root.find_all("entry")) {
            ProtectedLengthNetMetadata m;
            if (const auto* g = en->find("group"); g && g->size() >= 2) m.group_name = g->atom_at(1);
            if (const auto* mem = en->find("member"); mem && mem->size() >= 2) m.member_name = mem->atom_at(1);
            if (const auto* ns = en->find("nets")) {
                for (std::size_t i = 1; i < ns->size(); ++i) {
                    if (!ns->items[i].is_list && !ns->items[i].atom.empty()) {
                        m.nets.push_back(ns->items[i].atom);
                    }
                }
            }
            if (const auto* uu = en->find("uuids")) {
                for (std::size_t i = 1; i < uu->size(); ++i) {
                    if (!uu->items[i].is_list && !uu->items[i].atom.empty()) {
                        m.locked_segment_uuids.push_back(uu->items[i].atom);
                    }
                }
            }
            if (!m.group_name.empty()) out.push_back(std::move(m));
        }
    } catch (const std::exception& e) {
        if (error) *error = e.what();
    }
    return out;
}

std::vector<ProtectedLengthNetMetadata> read_protected_nets_from_pcb(
    const KiCadPcb& pcb, std::vector<std::string>* warnings) {
    std::vector<ProtectedLengthNetMetadata> out;
    for (const auto& prop : pcb.properties) {
        if (prop.key != kProtectedNetsPropertyKey) continue;
        std::string err;
        auto entries = decode_protected_nets_property(prop, &err);
        if (!err.empty() && warnings) {
            warnings->push_back("failed to decode protected length-matched nets property: " + err);
        }
        for (auto& e : entries) out.push_back(std::move(e));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Main length & delay matching engine
// ---------------------------------------------------------------------------

LengthMatchResult match_board_lengths(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                      const LengthMatchOptions& options_in) {
    LengthMatchOptions options = options_in;
    apply_kicad_pro_tuning_defaults(options.kicad_pro_json, options);

    LengthMatchResult res;
    res.mode = options.mode;
    res.tuned_pcb_text = pcb.serialize();

    // 1. Build per-layer propagation delay model.
    const BoardDelayModel delay_model = build_board_delay_model(pcb, options);
    res.delay_model_status = delay_model.overall_status;
    res.layer_models = delay_model.layers;
    res.model_assumptions = delay_model.assumptions;

    // 2. Resolve group specifications (explicit, KiCad tuning profiles, and/or auto DDR).
    std::vector<LengthMatchGroupSpec> effective_groups;
    auto append_group_unique = [&](LengthMatchGroupSpec gs) {
        for (const auto& ex : effective_groups) {
            if (ex.name == gs.name) return;
        }
        effective_groups.push_back(std::move(gs));
    };

    if (options.groups.empty()) {
        if (options.use_kicad_tuning_profiles && rules) {
            for (auto& g : discover_kicad_tuning_profile_groups(pcb, *rules, options.kicad_pro_json)) {
                append_group_unique(std::move(g));
            }
        }
        if (options.use_auto_ddr) {
            for (auto& g : discover_auto_ddr_groups(pcb)) {
                append_group_unique(std::move(g));
            }
        }
    } else {
        for (const auto& g : options.groups) {
            if (g.source == LengthGroupSource::AutoDDR && g.name == "auto" && g.net_patterns.empty()) {
                for (auto& ag : discover_auto_ddr_groups(pcb)) append_group_unique(std::move(ag));
            } else if (g.source == LengthGroupSource::KiCadTuningProfile && g.name == "profiles" &&
                       g.net_patterns.empty()) {
                if (rules) {
                    for (auto& pg : discover_kicad_tuning_profile_groups(pcb, *rules, options.kicad_pro_json)) {
                        append_group_unique(std::move(pg));
                    }
                }
            } else {
                append_group_unique(g);
            }
        }
    }

    if (effective_groups.empty()) {
        res.warnings.push_back("no length/delay matching groups configured or discovered on board");
        return res;
    }

    // 3. Discover series passive links, differential pairs, and existing protected metadata.
    const auto series_links = discover_series_links(pcb);
    const auto all_pairs = discover_all_diff_pairs(pcb);
    std::vector<ProtectedLengthNetMetadata> protected_meta =
        read_protected_nets_from_pcb(pcb, &res.warnings);
    std::set<std::string> protected_uuids;
    std::set<std::string> existing_protected_nets;
    for (const auto& pm : protected_meta) {
        for (const auto& u : pm.locked_segment_uuids) protected_uuids.insert(u);
        for (const auto& n : pm.nets) existing_protected_nets.insert(n);
    }

    // 4. Build live mutable obstacle context.
    MatchBoardContext ctx(pcb, rules, options.use_kicad_default_floors);
    std::set<std::size_t> replaced_top_indices;

    // 5. Process each matching group deterministically.
    for (const auto& gs : effective_groups) {
        LengthMatchGroupReport gr;
        gr.name = gs.name;
        gr.source = gs.source;
        gr.mode = options.mode;
        gr.tolerance_um = gs.tolerance_um.value_or(options.default_tolerance_um);
        gr.tolerance_ps = gs.tolerance_ps.value_or(options.default_tolerance_ps);

        // Resolve matching net names on this board.
        std::vector<std::string> matched_nets;
        for (const auto& net : pcb.nets) {
            if (net.name.empty()) continue;
            for (const auto& pat : gs.net_patterns) {
                if (glob_match_ci(pat, net.name)) {
                    push_unique(matched_nets, net.name);
                    break;
                }
            }
        }
        std::sort(matched_nets.begin(), matched_nets.end());

        // Resolve diff-pair members: explicit `diff_pair_names` first, plus any P/N pairs inside `matched_nets`.
        struct ResolvedMember {
            std::string name;
            LengthMatchMemberKind kind = LengthMatchMemberKind::SingleEnded;
            NetChainSpec chain;
            NetChainSpec chain_p;
            NetChainSpec chain_n;
            std::string net_p;
            std::string net_n;
            SeriesChainBreakdown br;
            SeriesChainBreakdown br_p;
            SeriesChainBreakdown br_n;
            double initial_len_um = 0.0;
            double initial_delay_ps = 0.0;
        };

        std::vector<ResolvedMember> members;
        std::set<std::string> consumed_nets;

        auto add_pair_member = [&](const MatchedDiffPair& mp) {
            if (consumed_nets.count(mp.net_p) || consumed_nets.count(mp.net_n)) return;
            ResolvedMember rm;
            rm.name = mp.name;
            rm.kind = LengthMatchMemberKind::DiffPair;
            rm.net_p = mp.net_p;
            rm.net_n = mp.net_n;
            rm.chain_p = trace_net_chain(mp.net_p, series_links, gs.trace_series_components);
            rm.chain_n = trace_net_chain(mp.net_n, series_links, gs.trace_series_components);
            for (const auto& n : rm.chain_p.net_names) consumed_nets.insert(n);
            for (const auto& n : rm.chain_n.net_names) consumed_nets.insert(n);
            rm.br_p = measure_chain(pcb, rm.chain_p, delay_model, options, res.model_assumptions);
            rm.br_n = measure_chain(pcb, rm.chain_n, delay_model, options, res.model_assumptions);
            rm.initial_len_um = 0.5 * (rm.br_p.total_length_um + rm.br_n.total_length_um);
            rm.initial_delay_ps = 0.5 * (rm.br_p.total_delay_ps + rm.br_n.total_delay_ps);
            members.push_back(std::move(rm));
        };

        for (const auto& pname : gs.diff_pair_names) {
            bool found = false;
            for (const auto& mp : all_pairs) {
                if (mp.name == pname || glob_match_ci(pname, mp.name)) {
                    add_pair_member(mp);
                    found = true;
                }
            }
            if (!found) {
                gr.notes.push_back("declared differential pair '" + pname + "' not found on board");
            }
        }

        if (gs.include_diff_pairs) {
            const std::set<std::string> mset(matched_nets.begin(), matched_nets.end());
            for (const auto& mp : all_pairs) {
                if (mset.count(mp.net_p) && mset.count(mp.net_n)) {
                    add_pair_member(mp);
                }
            }
        }

        // Remaining single-ended nets -> trace cross-series chains and deduplicate.
        for (const auto& net_name : matched_nets) {
            if (consumed_nets.count(net_name)) continue;
            NetChainSpec ch = trace_net_chain(net_name, series_links, gs.trace_series_components);
            bool already_seen = false;
            for (const auto& cn : ch.net_names) {
                if (consumed_nets.count(cn)) {
                    already_seen = true;
                    break;
                }
            }
            if (already_seen) continue;
            for (const auto& cn : ch.net_names) consumed_nets.insert(cn);

            ResolvedMember rm;
            rm.name = ch.net_names.size() == 1 ? ch.net_names.front()
                                               : (ch.net_names.front() + ".." + ch.net_names.back());
            rm.kind = LengthMatchMemberKind::SingleEnded;
            rm.chain = std::move(ch);
            rm.br = measure_chain(pcb, rm.chain, delay_model, options, res.model_assumptions);
            rm.initial_len_um = rm.br.total_length_um;
            rm.initial_delay_ps = rm.br.total_delay_ps;
            members.push_back(std::move(rm));
        }

        if (members.empty()) {
            gr.notes.push_back("no nets or pairs matched group '" + gs.name + "'");
            res.groups.push_back(std::move(gr));
            continue;
        }

        // Compute group target (explicit target, or max over routed members).
        double max_len_um = 0.0;
        double max_delay_ps = 0.0;
        for (const auto& rm : members) {
            max_len_um = std::max(max_len_um, rm.initial_len_um);
            max_delay_ps = std::max(max_delay_ps, rm.initial_delay_ps);
        }
        gr.target_length_um = gs.target_length_um.value_or(max_len_um);
        gr.target_delay_ps = gs.target_delay_ps.value_or(max_delay_ps);

        // Sort members deterministically: largest deficit first so tightest-needed runs claim space first.
        std::vector<std::size_t> tune_order(members.size());
        for (std::size_t i = 0; i < members.size(); ++i) tune_order[i] = i;
        std::stable_sort(tune_order.begin(), tune_order.end(), [&](std::size_t a, std::size_t b) {
            const double da = (options.mode == LengthMatchMode::Time)
                                  ? (gr.target_delay_ps - members[a].initial_delay_ps)
                                  : (gr.target_length_um - members[a].initial_len_um);
            const double db = (options.mode == LengthMatchMode::Time)
                                  ? (gr.target_delay_ps - members[b].initial_delay_ps)
                                  : (gr.target_length_um - members[b].initial_len_um);
            if (std::abs(da - db) > 1e-3) return da > db;
            return members[a].name < members[b].name;
        });

        std::vector<LengthMatchMemberReport> member_reports(members.size());

        for (std::size_t mi : tune_order) {
            const ResolvedMember& rm = members[mi];
            LengthMatchMemberReport mr;
            mr.name = rm.name;
            mr.kind = rm.kind;
            mr.initial_length_um = rm.initial_len_um;
            mr.achieved_length_um = rm.initial_len_um;
            mr.initial_delay_ps = rm.initial_delay_ps;
            mr.achieved_delay_ps = rm.initial_delay_ps;

            if (rm.kind == LengthMatchMemberKind::SingleEnded) {
                mr.chain = rm.br;
                const bool has_copper = rm.br.copper_length_um > kEpsUm;
                if (!has_copper) {
                    mr.status = "unrouted";
                    mr.notes.push_back("no routed copper segments on net/chain");
                    mr.shortfall_um = std::max(0.0, gr.target_length_um - rm.initial_len_um);
                    mr.shortfall_ps = std::max(0.0, gr.target_delay_ps - rm.initial_delay_ps);
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, mr.shortfall_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, mr.shortfall_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                const double def_um = std::max(0.0, gr.target_length_um - rm.initial_len_um);
                const double def_ps = std::max(0.0, gr.target_delay_ps - rm.initial_delay_ps);
                const bool already_ok = (options.mode == LengthMatchMode::Time)
                                            ? (def_ps <= gr.tolerance_ps + 1e-6)
                                            : (def_um <= gr.tolerance_um + 1e-3);

                if (already_ok) {
                    mr.status = "untouched";
                    for (const auto& n : rm.chain.net_names) {
                        if (existing_protected_nets.count(n)) mr.status = "protected";
                        push_unique(mr.protected_nets, n);
                        push_unique(gr.protected_nets, n);
                        push_unique(res.protected_nets, n);
                    }
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                std::set<std::size_t> newly_replaced;
                LegTuneOutcome outcome = tune_chain_deficit(
                    pcb, rm.chain, "", def_um, def_ps, options.mode, gr.tolerance_um, gr.tolerance_ps,
                    delay_model, rules, ctx, res.edits, replaced_top_indices, newly_replaced,
                    protected_uuids, options, gs.name);
                for (std::size_t idx : newly_replaced) replaced_top_indices.insert(idx);

                auto add_runs_to_breakdown = [](SeriesChainBreakdown& br, const std::vector<MeanderRunRecord>& runs) {
                    for (const auto& r : runs) {
                        bool found = false;
                        for (auto& lc : br.layer_contributions) {
                            if (lc.layer == r.layer) {
                                lc.length_um += r.added_length_um;
                                lc.delay_ps += r.added_delay_ps;
                                found = true;
                                break;
                            }
                        }
                        if (!found) br.layer_contributions.push_back({r.layer, r.added_length_um, r.added_delay_ps});
                    }
                };
                add_runs_to_breakdown(mr.chain, outcome.runs);
                mr.achieved_length_um = rm.initial_len_um + outcome.added_length_um;
                mr.achieved_delay_ps = rm.initial_delay_ps + outcome.added_delay_ps;
                mr.chain.copper_length_um += outcome.added_length_um;
                mr.chain.copper_delay_ps += outcome.added_delay_ps;
                mr.chain.total_length_um += outcome.added_length_um;
                mr.chain.total_delay_ps += outcome.added_delay_ps;
                mr.meander_runs = std::move(outcome.runs);
                mr.meander_count = static_cast<int>(mr.meander_runs.size());
                gr.total_meanders += mr.meander_count;
                if (mr.meander_count > 0) res.modified = true;

                const double rem_um = std::max(0.0, gr.target_length_um - mr.achieved_length_um);
                const double rem_ps = std::max(0.0, gr.target_delay_ps - mr.achieved_delay_ps);
                const bool ok_now = (options.mode == LengthMatchMode::Time)
                                        ? (rem_ps <= gr.tolerance_ps + 1e-6)
                                        : (rem_um <= gr.tolerance_um + 1e-3);
                if (ok_now) {
                    mr.status = "matched";
                    mr.shortfall_um = 0.0;
                    mr.shortfall_ps = 0.0;
                } else {
                    mr.status = "shortfall";
                    mr.shortfall_um = rem_um;
                    mr.shortfall_ps = rem_ps;
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, rem_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, rem_ps);
                    mr.notes.push_back("physical room exhausted without violating DRC; kept best DRC-clean tune");
                }

                if (mr.meander_count > 0 || ok_now) {
                    ProtectedLengthNetMetadata pm;
                    pm.group_name = gs.name;
                    pm.member_name = mr.name;
                    pm.nets = rm.chain.net_names;
                    pm.locked_segment_uuids = outcome.locked_uuids;
                    for (const auto& n : pm.nets) {
                        push_unique(mr.protected_nets, n);
                        push_unique(gr.protected_nets, n);
                        push_unique(res.protected_nets, n);
                    }
                    if (!pm.locked_segment_uuids.empty()) {
                        protected_meta.erase(
                            std::remove_if(protected_meta.begin(), protected_meta.end(),
                                           [&](const ProtectedLengthNetMetadata& e) {
                                               return e.group_name == pm.group_name && e.member_name == pm.member_name;
                                           }),
                            protected_meta.end());
                        protected_meta.push_back(std::move(pm));
                    }
                }
            } else {
                // Differential pair matched against group target (each leg matched to group target).
                mr.leg_p = rm.br_p;
                mr.leg_n = rm.br_n;
                const bool has_copper = rm.br_p.copper_length_um > kEpsUm && rm.br_n.copper_length_um > kEpsUm;
                if (!has_copper) {
                    mr.status = "unrouted";
                    mr.notes.push_back("differential pair has unrouted leg(s)");
                    mr.shortfall_um = std::max(0.0, gr.target_length_um - rm.initial_len_um);
                    mr.shortfall_ps = std::max(0.0, gr.target_delay_ps - rm.initial_delay_ps);
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, mr.shortfall_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, mr.shortfall_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                const double def_p_um = std::max(0.0, gr.target_length_um - rm.br_p.total_length_um);
                const double def_n_um = std::max(0.0, gr.target_length_um - rm.br_n.total_length_um);
                const double def_p_ps = std::max(0.0, gr.target_delay_ps - rm.br_p.total_delay_ps);
                const double def_n_ps = std::max(0.0, gr.target_delay_ps - rm.br_n.total_delay_ps);
                const double mean_def_um = std::max(0.0, gr.target_length_um - rm.initial_len_um);
                const double mean_def_ps = std::max(0.0, gr.target_delay_ps - rm.initial_delay_ps);

                const bool already_ok = (options.mode == LengthMatchMode::Time)
                                            ? (mean_def_ps <= gr.tolerance_ps + 1e-6 &&
                                               std::abs(rm.br_p.total_delay_ps - rm.br_n.total_delay_ps) <= gr.tolerance_ps + 1e-6)
                                            : (mean_def_um <= gr.tolerance_um + 1e-3 &&
                                               std::abs(rm.br_p.total_length_um - rm.br_n.total_length_um) <= gr.tolerance_um + 1e-3);
                if (already_ok) {
                    mr.status = "untouched";
                    for (const auto& n : rm.chain_p.net_names) {
                        push_unique(mr.protected_nets, n);
                        push_unique(gr.protected_nets, n);
                        push_unique(res.protected_nets, n);
                    }
                    for (const auto& n : rm.chain_n.net_names) {
                        push_unique(mr.protected_nets, n);
                        push_unique(gr.protected_nets, n);
                        push_unique(res.protected_nets, n);
                    }
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                std::set<std::size_t> newly_replaced_p;
                LegTuneOutcome out_p = tune_chain_deficit(
                    pcb, rm.chain_p, rm.net_n, def_p_um, def_p_ps, options.mode, gr.tolerance_um,
                    gr.tolerance_ps, delay_model, rules, ctx, res.edits, replaced_top_indices,
                    newly_replaced_p, protected_uuids, options, gs.name);
                for (std::size_t idx : newly_replaced_p) replaced_top_indices.insert(idx);

                std::set<std::size_t> newly_replaced_n;
                LegTuneOutcome out_n = tune_chain_deficit(
                    pcb, rm.chain_n, rm.net_p, def_n_um, def_n_ps, options.mode, gr.tolerance_um,
                    gr.tolerance_ps, delay_model, rules, ctx, res.edits, replaced_top_indices,
                    newly_replaced_n, protected_uuids, options, gs.name);
                for (std::size_t idx : newly_replaced_n) replaced_top_indices.insert(idx);

                auto add_runs_to_leg = [](SeriesChainBreakdown& br, const std::vector<MeanderRunRecord>& runs) {
                    for (const auto& r : runs) {
                        bool found = false;
                        for (auto& lc : br.layer_contributions) {
                            if (lc.layer == r.layer) {
                                lc.length_um += r.added_length_um;
                                lc.delay_ps += r.added_delay_ps;
                                found = true;
                                break;
                            }
                        }
                        if (!found) br.layer_contributions.push_back({r.layer, r.added_length_um, r.added_delay_ps});
                    }
                };
                add_runs_to_leg(*mr.leg_p, out_p.runs);
                add_runs_to_leg(*mr.leg_n, out_n.runs);
                mr.leg_p->copper_length_um += out_p.added_length_um;
                mr.leg_p->copper_delay_ps += out_p.added_delay_ps;
                mr.leg_p->total_length_um += out_p.added_length_um;
                mr.leg_p->total_delay_ps += out_p.added_delay_ps;

                mr.leg_n->copper_length_um += out_n.added_length_um;
                mr.leg_n->copper_delay_ps += out_n.added_delay_ps;
                mr.leg_n->total_length_um += out_n.added_length_um;
                mr.leg_n->total_delay_ps += out_n.added_delay_ps;

                mr.achieved_length_um = 0.5 * (mr.leg_p->total_length_um + mr.leg_n->total_length_um);
                mr.achieved_delay_ps = 0.5 * (mr.leg_p->total_delay_ps + mr.leg_n->total_delay_ps);

                for (auto& r : out_p.runs) mr.meander_runs.push_back(std::move(r));
                for (auto& r : out_n.runs) mr.meander_runs.push_back(std::move(r));
                mr.meander_count = static_cast<int>(mr.meander_runs.size());
                gr.total_meanders += mr.meander_count;
                if (mr.meander_count > 0) res.modified = true;

                const double rem_um = std::max(0.0, gr.target_length_um - mr.achieved_length_um);
                const double rem_ps = std::max(0.0, gr.target_delay_ps - mr.achieved_delay_ps);
                const bool ok_now = (options.mode == LengthMatchMode::Time)
                                        ? (rem_ps <= gr.tolerance_ps + 1e-6)
                                        : (rem_um <= gr.tolerance_um + 1e-3);
                if (ok_now) {
                    mr.status = "matched";
                    mr.shortfall_um = 0.0;
                    mr.shortfall_ps = 0.0;
                } else {
                    mr.status = "shortfall";
                    mr.shortfall_um = rem_um;
                    mr.shortfall_ps = rem_ps;
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, rem_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, rem_ps);
                    mr.notes.push_back("physical room exhausted for differential pair without violating DRC");
                }

                std::vector<std::string> all_locked = out_p.locked_uuids;
                all_locked.insert(all_locked.end(), out_n.locked_uuids.begin(), out_n.locked_uuids.end());
                if (mr.meander_count > 0 || ok_now) {
                    ProtectedLengthNetMetadata pm;
                    pm.group_name = gs.name;
                    pm.member_name = mr.name;
                    pm.nets = rm.chain_p.net_names;
                    pm.nets.insert(pm.nets.end(), rm.chain_n.net_names.begin(), rm.chain_n.net_names.end());
                    pm.locked_segment_uuids = std::move(all_locked);
                    for (const auto& n : pm.nets) {
                        push_unique(mr.protected_nets, n);
                        push_unique(gr.protected_nets, n);
                        push_unique(res.protected_nets, n);
                    }
                    if (!pm.locked_segment_uuids.empty()) {
                        protected_meta.erase(
                            std::remove_if(protected_meta.begin(), protected_meta.end(),
                                           [&](const ProtectedLengthNetMetadata& e) {
                                               return e.group_name == pm.group_name && e.member_name == pm.member_name;
                                           }),
                            protected_meta.end());
                        protected_meta.push_back(std::move(pm));
                    }
                }
            }

            member_reports[mi] = std::move(mr);
        }

        // Keep members sorted canonically by member name in the report.
        std::sort(member_reports.begin(), member_reports.end(),
                  [](const LengthMatchMemberReport& a, const LengthMatchMemberReport& b) {
                      return a.name < b.name;
                  });
        gr.members = std::move(member_reports);
        if (!gr.all_matched) res.all_matched = false;
        res.groups.push_back(std::move(gr));
    }

    if (res.modified && options.record_protected_metadata && !protected_meta.empty()) {
        std::sort(protected_meta.begin(), protected_meta.end(),
                  [](const ProtectedLengthNetMetadata& a, const ProtectedLengthNetMetadata& b) {
                      if (a.group_name != b.group_name) return a.group_name < b.group_name;
                      return a.member_name < b.member_name;
                  });
        res.edits.upsert_properties.push_back(encode_protected_nets_property(protected_meta));
    }

    if (!res.edits.empty()) {
        res.tuned_pcb_text = pcb.write_with_edits(res.edits);
    }

    std::sort(res.protected_nets.begin(), res.protected_nets.end());
    res.ok = true;
    return res;
}

LengthMatchResult match_board_lengths_file(const std::string& pcb_path,
                                           const LengthMatchOptions& options_in) {
    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path);
    const KiCadDesignRules rules = load_kicad_design_rules(pcb_path);
    LengthMatchOptions opts = options_in;
    if (opts.kicad_pro_json.empty()) {
        std::filesystem::path pro_path(pcb_path);
        pro_path.replace_extension(".kicad_pro");
        std::error_code ec;
        if (std::filesystem::exists(pro_path, ec)) {
            std::ifstream in(pro_path, std::ios::binary);
            if (in) {
                opts.kicad_pro_json.assign(std::istreambuf_iterator<char>(in), {});
            }
        }
    }
    return match_board_lengths(pcb, &rules, opts);
}

// ---------------------------------------------------------------------------
// Native KiCad copper connectivity check & protected-meander-preserving cleanup
// ---------------------------------------------------------------------------

bool verify_length_matched_board_connectivity(const KiCadPcb& pcb, std::string_view net_name) {
    const auto pads = pcb.pads_on_net(net_name);
    if (pads.size() <= 1) return true;
    const auto segs = pcb.segments_on_net(net_name);
    const auto vias = pcb.vias_on_net(net_name);

    const auto copper = pcb.copper_layer_names();
    std::map<std::string, int> lmap;
    for (int i = 0; i < static_cast<int>(copper.size()); ++i) lmap[copper[static_cast<std::size_t>(i)]] = i;

    struct Item {
        std::vector<int> layers;
        Shape shape;
        int pad_idx = -1;
    };
    std::vector<Item> items;
    for (std::size_t k = 0; k < pads.size(); ++k) {
        std::vector<int> ls;
        for (const auto& ln : pads[k]->copper_layers) {
            auto it = lmap.find(ln);
            if (it != lmap.end()) ls.push_back(it->second);
        }
        items.push_back({std::move(ls), pads[k]->copper_shape_world(), static_cast<int>(k)});
    }
    for (const auto* s : segs) {
        auto it = lmap.find(s->layer);
        if (it == lmap.end()) continue;
        items.push_back({{it->second}, Shape::capsule(s->start_um, s->end_um, s->width_um * 0.5), -1});
    }
    for (const auto* v : vias) {
        std::vector<int> ls;
        for (const auto& ln : v->span_layers) {
            auto it = lmap.find(ln);
            if (it != lmap.end()) ls.push_back(it->second);
        }
        if (ls.empty()) {
            for (int i = 0; i < static_cast<int>(copper.size()); ++i) ls.push_back(i);
        }
        items.push_back({std::move(ls), Shape::circle(v->position_um, v->size_um * 0.5), -1});
    }

    std::vector<int> parent(items.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    std::function<int(int)> find_root = [&](int i) {
        return parent[static_cast<std::size_t>(i)] == i
                   ? i
                   : (parent[static_cast<std::size_t>(i)] = find_root(parent[static_cast<std::size_t>(i)]));
    };

    auto shares_layer = [](const std::vector<int>& a, const std::vector<int>& b) {
        for (int x : a) {
            if (int_vec_contains(b, x)) return true;
        }
        return false;
    };

    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (!shares_layer(items[i].layers, items[j].layers)) continue;
            if (dist_shape_shape(items[i].shape, items[j].shape) <= 1.0) {
                parent[static_cast<std::size_t>(find_root(static_cast<int>(i)))] =
                    find_root(static_cast<int>(j));
            }
        }
    }

    const int r0 = find_root(0);
    for (std::size_t k = 1; k < pads.size(); ++k) {
        if (find_root(static_cast<int>(k)) != r0) return false;
    }
    return true;
}

NativeCleanupResult cleanup_native_length_matched(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                                  const NativeCleanupOptions& options) {
    NativeCleanupResult res;
    res.cleaned_pcb_text = pcb.serialize();

    std::set<std::string> protected_uuids;
    std::set<std::string> protected_nets;
    if (options.respect_locked_tuned_spans) {
        for (const auto& pm : read_protected_nets_from_pcb(pcb)) {
            for (const auto& u : pm.locked_segment_uuids) protected_uuids.insert(u);
            for (const auto& n : pm.nets) protected_nets.insert(n);
        }
        for (const auto& ts : read_tuned_spans_from_pcb(pcb)) {
            for (const auto& u : ts.locked_segment_uuids) protected_uuids.insert(u);
        }
    }

    auto is_protected_seg = [&](const KiCadSegment& s) -> bool {
        if (!options.respect_locked_tuned_spans) return false;
        if (s.locked) return true;
        if (!s.uuid.empty() && protected_uuids.count(s.uuid)) return true;
        return false;
    };

    for (const auto& s : pcb.segments) {
        if (is_protected_seg(s)) ++res.preserved_tuned_segments;
    }

    // Simplify only unlocked, unprotected collinear adjacent segment pairs (preserving all locked meanders).
    MatchBoardContext ctx(pcb, rules, options.use_kicad_default_floors);
    std::set<std::size_t> consumed;

    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        const auto& a = pcb.segments[i];
        if (consumed.count(a.top_level_index) || is_protected_seg(a)) continue;
        if (options.respect_locked_tuned_spans && protected_nets.count(a.net_name)) continue;

        for (std::size_t j = i + 1; j < pcb.segments.size(); ++j) {
            const auto& b = pcb.segments[j];
            if (consumed.count(b.top_level_index) || is_protected_seg(b)) continue;
            if (b.net_name != a.net_name || b.layer != a.layer) continue;
            if (std::abs(b.width_um - a.width_um) > 0.5) continue;

            // Check shared endpoint without branching.
            Vec2 shared, p0, p1;
            if (pts_near(a.end_um, b.start_um)) {
                shared = a.end_um;
                p0 = a.start_um;
                p1 = b.end_um;
            } else if (pts_near(a.start_um, b.end_um)) {
                shared = a.start_um;
                p0 = b.start_um;
                p1 = a.end_um;
            } else {
                continue;
            }

            // Ensure no pad/via/3rd segment sits at `shared`.
            bool junction = false;
            for (const auto* s : pcb.segments_on_net(a.net_name)) {
                if (s->top_level_index == a.top_level_index || s->top_level_index == b.top_level_index) continue;
                if (s->layer == a.layer && (pts_near(s->start_um, shared) || pts_near(s->end_um, shared))) {
                    junction = true;
                    break;
                }
            }
            if (junction) continue;

            const Vec2 v1 = shared - p0;
            const Vec2 v2 = p1 - shared;
            const double l1 = norm(v1), l2 = norm(v2);
            if (l1 <= kEpsUm || l2 <= kEpsUm) continue;
            const double cos_ang = dot(v1, v2) / (l1 * l2);
            if (cos_ang < 0.9999) continue;  // Merge only collinear unlocked segments

            const int lidx = ctx.layer_index(a.layer);
            const NetClearanceInfo clr = resolve_clearance_for_net(
                rules, a.net_name, options.static_margin_um, options.routed_margin_um,
                options.use_kicad_default_floors);
            if (lidx < 0 || !ctx.segment_clear(lidx, p0, p1, a.width_um * 0.5, a.net_name, "",
                                               a.top_level_index, clr, {}, true)) {
                continue;
            }

            consumed.insert(a.top_level_index);
            consumed.insert(b.top_level_index);
            res.edits.remove_top_level_indices.push_back(a.top_level_index);
            res.edits.remove_top_level_indices.push_back(b.top_level_index);

            KiCadSegment merged;
            merged.start_um = p0;
            merged.end_um = p1;
            merged.width_um = a.width_um;
            merged.layer = a.layer;
            merged.net_name = a.net_name;
            merged.net_id = a.net_id;
            merged.uuid = deterministic_uuid("lm69_clean|" + a.net_name + "|" + std::to_string(a.top_level_index) +
                                             "|" + std::to_string(b.top_level_index));
            res.edits.add_segments.push_back(std::move(merged));
            res.simplified_segments += 1;
            res.length_removed_um += std::max(0.0, (l1 + l2) - norm(p1 - p0));
            res.modified = true;
            break;
        }
    }

    if (!res.edits.empty()) {
        res.cleaned_pcb_text = pcb.write_with_edits(res.edits);
    }
    return res;
}

// ---------------------------------------------------------------------------
// Deterministic versioned JSON report serializer
// ---------------------------------------------------------------------------

namespace {

std::string format_chain_json(const SeriesChainBreakdown& c, const std::string& ind) {
    std::ostringstream o;
    o << "{\n";
    o << ind << "  \"nets\": [";
    for (std::size_t i = 0; i < c.net_names.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(c.net_names[i]);
    }
    o << "],\n";
    o << ind << "  \"series_components\": [";
    for (std::size_t i = 0; i < c.series_components.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(c.series_components[i]);
    }
    o << "],\n";
    o << ind << "  \"copper_length_mm\": " << json_num(c.copper_length_um / 1000.0, 4) << ",\n";
    o << ind << "  \"copper_delay_ps\": " << json_num(c.copper_delay_ps, 4) << ",\n";
    o << ind << "  \"via_count\": " << c.via_count << ",\n";
    o << ind << "  \"via_barrel_length_mm\": " << json_num(c.via_barrel_length_um / 1000.0, 4) << ",\n";
    o << ind << "  \"via_barrel_delay_ps\": " << json_num(c.via_barrel_delay_ps, 4) << ",\n";
    o << ind << "  \"die_length_mm\": " << json_num(c.die_length_um / 1000.0, 4) << ",\n";
    o << ind << "  \"die_delay_ps\": " << json_num(c.die_delay_ps, 4) << ",\n";
    o << ind << "  \"die_delay_source\": " << json_escape(c.die_delay_source) << ",\n";
    o << ind << "  \"total_length_mm\": " << json_num(c.total_length_um / 1000.0, 4) << ",\n";
    o << ind << "  \"total_delay_ps\": " << json_num(c.total_delay_ps, 4) << ",\n";
    o << ind << "  \"layers\": [";
    for (std::size_t i = 0; i < c.layer_contributions.size(); ++i) {
        const auto& lc = c.layer_contributions[i];
        if (i) o << ", ";
        o << "{\"layer\": " << json_escape(lc.layer)
          << ", \"length_mm\": " << json_num(lc.length_um / 1000.0, 4)
          << ", \"delay_ps\": " << json_num(lc.delay_ps, 4) << "}";
    }
    o << "]\n" << ind << "}";
    return o.str();
}

}  // namespace

std::string format_length_match_report_json(const LengthMatchResult& result) {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema_version\": " << result.schema_version << ",\n";
    o << "  \"ok\": " << json_bool(result.ok) << ",\n";
    o << "  \"all_matched\": " << json_bool(result.all_matched) << ",\n";
    o << "  \"modified\": " << json_bool(result.modified) << ",\n";
    o << "  \"mode\": " << json_escape(length_match_mode_name(result.mode)) << ",\n";
    o << "  \"delay_model_status\": " << json_escape(result.delay_model_status) << ",\n";

    o << "  \"layer_models\": [";
    for (std::size_t i = 0; i < result.layer_models.size(); ++i) {
        const auto& lm = result.layer_models[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"layer\": " << json_escape(lm.layer)
          << ", \"topology\": " << json_escape(lm.topology)
          << ", \"effective_er\": " << json_num(lm.effective_er, 4)
          << ", \"ps_per_mm\": " << json_num(lm.ps_per_mm, 4)
          << ", \"source\": " << json_escape(lm.source) << "}";
    }
    o << (result.layer_models.empty() ? "],\n" : "\n  ],\n");

    o << "  \"groups\": [";
    for (std::size_t gi = 0; gi < result.groups.size(); ++gi) {
        const auto& g = result.groups[gi];
        o << (gi ? ",\n    " : "\n    ") << "{\n";
        o << "      \"name\": " << json_escape(g.name) << ",\n";
        o << "      \"source\": " << json_escape(length_group_source_name(g.source)) << ",\n";
        o << "      \"mode\": " << json_escape(length_match_mode_name(g.mode)) << ",\n";
        o << "      \"target_length_mm\": " << json_num(g.target_length_um / 1000.0, 4) << ",\n";
        o << "      \"target_delay_ps\": " << json_num(g.target_delay_ps, 4) << ",\n";
        o << "      \"tolerance_mm\": " << json_num(g.tolerance_um / 1000.0, 4) << ",\n";
        o << "      \"tolerance_ps\": " << json_num(g.tolerance_ps, 4) << ",\n";
        o << "      \"all_matched\": " << json_bool(g.all_matched) << ",\n";
        o << "      \"max_shortfall_mm\": " << json_num(g.max_shortfall_um / 1000.0, 4) << ",\n";
        o << "      \"max_shortfall_ps\": " << json_num(g.max_shortfall_ps, 4) << ",\n";
        o << "      \"total_meanders\": " << g.total_meanders << ",\n";
        o << "      \"protected_nets\": [";
        for (std::size_t k = 0; k < g.protected_nets.size(); ++k) {
            if (k) o << ", ";
            o << json_escape(g.protected_nets[k]);
        }
        o << "],\n";
        o << "      \"members\": [";
        for (std::size_t mi = 0; mi < g.members.size(); ++mi) {
            const auto& m = g.members[mi];
            o << (mi ? ",\n        " : "\n        ") << "{\n";
            o << "          \"name\": " << json_escape(m.name) << ",\n";
            o << "          \"kind\": " << json_escape(length_match_member_kind_name(m.kind)) << ",\n";
            o << "          \"status\": " << json_escape(m.status) << ",\n";
            o << "          \"initial_length_mm\": " << json_num(m.initial_length_um / 1000.0, 4) << ",\n";
            o << "          \"achieved_length_mm\": " << json_num(m.achieved_length_um / 1000.0, 4) << ",\n";
            o << "          \"initial_delay_ps\": " << json_num(m.initial_delay_ps, 4) << ",\n";
            o << "          \"achieved_delay_ps\": " << json_num(m.achieved_delay_ps, 4) << ",\n";
            o << "          \"shortfall_mm\": " << json_num(m.shortfall_um / 1000.0, 4) << ",\n";
            o << "          \"shortfall_ps\": " << json_num(m.shortfall_ps, 4) << ",\n";
            o << "          \"meander_count\": " << m.meander_count << ",\n";
            if (m.kind == LengthMatchMemberKind::SingleEnded) {
                o << "          \"breakdown\": " << format_chain_json(m.chain, "          ") << ",\n";
            } else {
                o << "          \"leg_p\": " << format_chain_json(*m.leg_p, "          ") << ",\n";
                o << "          \"leg_n\": " << format_chain_json(*m.leg_n, "          ") << ",\n";
            }
            o << "          \"meander_runs\": [";
            for (std::size_t ri = 0; ri < m.meander_runs.size(); ++ri) {
                const auto& r = m.meander_runs[ri];
                if (ri) o << ", ";
                o << "{\"net\": " << json_escape(r.net_name)
                  << ", \"layer\": " << json_escape(r.layer)
                  << ", \"bumps\": " << r.bump_count
                  << ", \"amplitude_mm\": " << json_num(r.amplitude_um / 1000.0, 4)
                  << ", \"added_length_mm\": " << json_num(r.added_length_um / 1000.0, 4)
                  << ", \"added_delay_ps\": " << json_num(r.added_delay_ps, 4)
                  << ", \"emitted_segments\": " << r.emitted_segment_count << "}";
            }
            o << "],\n";
            o << "          \"notes\": [";
            for (std::size_t ni = 0; ni < m.notes.size(); ++ni) {
                if (ni) o << ", ";
                o << json_escape(m.notes[ni]);
            }
            o << "]\n        }";
        }
        o << (g.members.empty() ? "],\n" : "\n      ],\n");
        o << "      \"notes\": [";
        for (std::size_t ni = 0; ni < g.notes.size(); ++ni) {
            if (ni) o << ", ";
            o << json_escape(g.notes[ni]);
        }
        o << "]\n    }";
    }
    o << (result.groups.empty() ? "],\n" : "\n  ],\n");

    o << "  \"protected_nets\": [";
    for (std::size_t i = 0; i < result.protected_nets.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(result.protected_nets[i]);
    }
    o << "],\n";

    o << "  \"model_assumptions\": [";
    for (std::size_t i = 0; i < result.model_assumptions.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(result.model_assumptions[i]);
    }
    o << "],\n";

    o << "  \"warnings\": [";
    for (std::size_t i = 0; i < result.warnings.size(); ++i) {
        if (i) o << ", ";
        o << json_escape(result.warnings[i]);
    }
    o << "]\n}\n";
    return o.str();
}

}  // namespace kr
