// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/length_match.hpp"
#include "kr/stackup_profile_binder.hpp"

#include "board_shapes.hpp"
#include "edge_blocks.hpp"
#include "kr/audit_report.hpp"
#include "kr/board_input.hpp"
#include "kr/gui_document.hpp"
#include "kr/dru_rules.hpp"
#include "kr/movable_fills.hpp"
#include "strict_json.hpp"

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
#include <locale>
#include <map>
#include <memory>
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
        case LengthMatchMemberKind::PinPair: return "pin_pair";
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
constexpr double kEstimatedBoardThicknessUm = 1600.0;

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
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(decimals) << v;
    std::string s = os.str();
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
        if (!parse_value(out, err, 0)) return false;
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
        while (i_ < s_.size() && detail::is_ascii_space(s_[i_])) ++i_;
    }

    bool parse_value(JsonValue& out, std::string* err, int depth) {
        skip_ws();
        if (i_ >= s_.size()) {
            if (err) *err = "unexpected end of JSON";
            return false;
        }
        const char c = s_[i_];
        constexpr int kMaxDepth = 512;
        if ((c == '{' || c == '[') && depth >= kMaxDepth) {
            if (err) *err = "JSON exceeds the depth limit of 512";
            return false;
        }
        if (c == '{') return parse_object(out, err, depth + 1);
        if (c == '[') return parse_array(out, err, depth + 1);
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
        // Let the shared parser validate escapes and decode UTF-16 surrogate pairs.
        const auto start = i_++;
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') break;
            if (c == '\\' && i_ < s_.size()) ++i_;
        }
        detail::JsonValue value;
        std::string message;
        if (!detail::StrictJsonParser(s_.substr(start, i_ - start)).parse(value, message)) {
            if (err) *err = message;
            return false;
        }
        out = std::move(value.str_val);
        return true;
    }

    bool parse_number(JsonValue& out, std::string* err) {
        const auto start = i_;
        while (i_ < s_.size() && std::string_view("-+0123456789.eE").find(s_[i_]) != std::string_view::npos)
            ++i_;
        detail::JsonValue value;
        std::string message;
        if (!detail::StrictJsonParser(s_.substr(start, i_ - start)).parse(value, message)) {
            if (err) *err = message;
            return false;
        }
        out.kind = JsonValue::Kind::Number;
        out.nval = value.num_val;
        return true;
    }

    bool parse_array(JsonValue& out, std::string* err, int depth) {
        out.kind = JsonValue::Kind::Array;
        ++i_;  // '['
        skip_ws();
        if (i_ < s_.size() && s_[i_] == ']') {
            ++i_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err, depth)) return false;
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

    bool parse_object(JsonValue& out, std::string* err, int depth) {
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
            if (!parse_value(val, err, depth)) return false;
            if (!out.obj.emplace(std::move(key), std::move(val)).second) {
                if (err) *err = "duplicate JSON key";
                return false;
            }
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
        has_token("VTT") || has_token("VPP") || has_token("VREF") || has_token("_ZQ") || has_token("3V3") || has_token("5V0") ||
        has_token("1V8") || has_token("1V5") || has_token("1V2")) {
        return true;
    }
    return false;
}

bool is_series_passive_footprint(const KiCadFootprint& fp) {
    if (fp.pads.size() != 2) return false;
    const std::string ref = to_upper_ascii(trim_ws(fp.reference));
    if (ref.size() < 2) return false;
    const bool prefix_ok =
        ((ref[0] == 'R' || ref[0] == 'C' || ref[0] == 'L') && std::isdigit(static_cast<unsigned char>(ref[1]))) ||
        (ref.size() >= 3 && ref[0] == 'F' && ref[1] == 'B' && std::isdigit(static_cast<unsigned char>(ref[2])));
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
    std::set<std::size_t> path_segments;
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

using MatchedDiffPair = DiffPairIntent;

std::vector<MatchedDiffPair> discover_all_diff_pairs(const KiCadPcb& pcb) {
    std::map<std::string, MatchedDiffPair> by_name;
    // 1. Explicit board-property intents & built-in KiCad naming discovery.
    for (const auto& intent : read_pair_intents_from_pcb(pcb)) {
        if (!intent.net_p.empty() && !intent.net_n.empty()) {
            by_name[intent.name] = intent;
        }
    }
    for (const auto& intent : discover_diff_pairs_by_name(pcb)) {
        if (!by_name.count(intent.name) && !intent.net_p.empty() && !intent.net_n.empty()) {
            by_name[intent.name] = intent;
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
            auto& pair = by_name[base];
            pair.name = base;
            pair.net_p = pn.first;
            pair.net_n = pn.second;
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
            lm.ps_per_mm = estimated_fr4_ps_per_mm(is_outer);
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
        const double board_h = pcb.stackup.board_thickness_um.value_or(kEstimatedBoardThicknessUm);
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

using detail::EdgeSegment;

struct PadObstacle {
    Shape shape;
    Box bbox;
    std::string net_name;
    std::vector<int> layers;
    Vec2 pos;
    double clearance_um;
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
    std::size_t live_id = 0;
};

struct ViaObstacle {
    Vec2 pos;
    double copper_r = 0.0;
    double drill_r = 0.0;
    std::vector<int> span_layers;
    std::string net_name;
};

struct DrillObstacle {
    Shape shape;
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
    double clearance_um;
};

bool int_vec_contains(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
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
    for (const auto& cname : classes) {
        if (const auto* nc = rules->find_net_class(cname))
            clr = std::max(clr, nc->clearance_um.value_or(0.0));
    }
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
                    info.pair_gap_um = std::max(info.pair_gap_um, *nc->diff_pair_gap_um);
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
    std::vector<Box> edge_boxes;
    std::vector<Vec2> board_outline;
    std::vector<std::string> outline_notes;
    bool has_outline = false;
    bool verified = true;
    double edge_floor_um = 0.0;
    std::shared_ptr<const DruRuleEngine> dru;

    std::vector<PadObstacle> pads;
    std::vector<LiveSegObstacle> segs;
    std::vector<ViaObstacle> vias;
    std::vector<DrillObstacle> drills;
    std::vector<KeepoutObstacle> keepouts;
    std::vector<ZoneObstacle> filled_zones;  // only the fills that KiCad does not move
    MovableFills movable_fills;
    std::map<std::string, double> net_clr_cache;
    const KiCadDesignRules* rules = nullptr;
    bool use_kicad_defaults = true;
    std::size_t next_live_id = 1;

    MatchBoardContext(const KiCadPcb& p, const KiCadDesignRules* r, bool use_defaults)
        : movable_fills(p), rules(r), use_kicad_defaults(use_defaults) {
        copper_layers = p.copper_layer_names();
        for (int i = 0; i < static_cast<int>(copper_layers.size()); ++i) {
            layer_to_idx[copper_layers[static_cast<std::size_t>(i)]] = i;
        }
        auto edge_cuts = detail::read_edge_cuts(p);
        edge_segments = std::move(edge_cuts.segments);
        board_outline = std::move(edge_cuts.outline);
        outline_notes = std::move(edge_cuts.notes);
        edge_boxes = detail::edge_blocks(edge_segments);
        has_outline = !board_outline.empty();

        if (r && !r->custom_rules.empty()) {
            dru = std::make_shared<DruRuleEngine>(DruRuleEngine::compile(p, *r));
            if (!dru->ok()) {
                verified = false;
                for (const auto& error : dru->errors()) push_unique(outline_notes, error);
            }
            for (const auto& rule : r->custom_rules) {
                if (rule.severity == "ignore") continue;
                for (const auto& c : rule.constraints) {
                    if (c.kind == "edge_clearance" && c.min_um) {
                        edge_floor_um = std::max(edge_floor_um, *c.min_um);
                    } else if (c.kind == "disallow" || c.kind == "physical_clearance" ||
                               c.kind == "physical_hole_clearance" || c.kind == "length" ||
                               ((c.kind == "clearance" || c.kind == "hole_clearance" ||
                                 c.kind == "edge_clearance") && !c.min_um)) {
                        verified = false;
                        push_unique(outline_notes, "Cannot verify constraint '" + c.kind + "' in " + rule.name);
                    }
                }
            }
        }

        for (const auto& n : p.nets) {
            if (!n.name.empty()) {
                net_clr_cache[n.name] = resolve_net_clearance_um(r, n.name, use_defaults);
            }
        }

        const auto pad_geometry = detail::exact_pad_geometry(p);
        for (const auto& fp : p.footprints) {
            for (const auto& pad : fp.pads) {
                std::vector<int> lidxs;
                for (const auto& lname : pad.copper_layers) {
                    auto it = layer_to_idx.find(lname);
                    if (it != layer_to_idx.end()) lidxs.push_back(it->second);
                }
                if (!lidxs.empty()) {
                    const auto& geom = pad_geometry.at(&pad);
                    if (geom.unverified || geom.shapes.empty()) {
                        verified = false;
                        push_unique(outline_notes, "Cannot verify pad " + fp.reference + "-" + pad.pad_number);
                    }
                    for (const auto& sh : geom.shapes)
                        pads.push_back({sh, sh.bbox(), pad.net_name, lidxs, pad.position_um,
                                        pad.effective_clearance_um(fp).value_or(0.0)});
                }
                if (auto hole = pad.hole_shape_world()) drills.push_back({*hole, pad.net_name});
            }
        }

        auto add_obstacle = [&](const KiCadSegment& seg) {
            auto it = layer_to_idx.find(seg.layer);
            if (it == layer_to_idx.end()) return;
            const double hw = seg.width_um * 0.5;
            Box bb = Shape::capsule(seg.start_um, seg.end_um, hw).bbox();
            segs.push_back({seg.start_um, seg.end_um, hw, bb, it->second, seg.net_name,
                            seg.top_level_index, true, false, next_live_id++});
        };
        for (const auto& seg : p.segments) add_obstacle(seg);
        for (const auto& arc : p.arcs) {
            for (const auto& chord : arc.chords(true)) add_obstacle(chord);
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
                drills.push_back({Shape::circle(via.position_um, via.drill_um * 0.5), via.net_name});
            }
        }

        for (const auto& z : p.zones) {
            if (z.is_keepout && z.outline_um.size() >= 3) {
                KeepoutObstacle ko;
                ko.shape = z.area();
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
            } else if (!z.is_keepout && !MovableFills::moves(p, z)) {
                for (const auto& fp : z.filled_polygons) {
                    auto it = layer_to_idx.find(fp.layer);
                    if (it == layer_to_idx.end() || fp.pts_um.size() < 3) continue;
                    Shape sh = Shape::polygon(fp.pts_um);
                    filled_zones.push_back({std::move(sh), fp.bbox_um, it->second, fp.net_name, z.clearance_um});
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

    void deactivate_live_segment(std::size_t live_id) {
        if (live_id == 0) return;
        for (auto& s : segs) {
            if (s.active && s.live_id == live_id) {
                s.active = false;
                break;
            }
        }
    }

    std::size_t add_live_segment(int layer, Vec2 a, Vec2 b, double width_um, const std::string& net_name,
                                 bool newly_added = true, std::size_t top_level_index = 0) {
        const double hw = width_um * 0.5;
        const std::size_t id = next_live_id++;
        segs.push_back({a, b, hw, Shape::capsule(a, b, hw).bbox(), layer, net_name,
                        top_level_index, true, newly_added, id});
        return id;
    }

    bool segment_inside_edges(Vec2 a, Vec2 b, double half_w, const NetClearanceInfo& r) const {
        if (has_outline) {
            if (!point_in_polygon(a, board_outline) || !point_in_polygon(b, board_outline)) return false;
        }
        const double req_base = half_w + std::max(r.edge_clearance_um, edge_floor_um) + r.static_margin_um;
        return detail::segment_clears_edges(a, b, req_base, kEpsUm, edge_segments, edge_boxes);
    }

    // Keep every contact that depends on the interior of the original track.
    bool interior_contact(int layer, Vec2 a, Vec2 b, double hw, std::string_view net) const {
        for (const auto& pad : pads) {
            if (pad.net_name == net && int_vec_contains(pad.layers, layer) &&
                segment_closer_than(a, b, pad.shape, hw + kEpsUm) &&
                dist_point_shape(a, pad.shape) > hw && dist_point_shape(b, pad.shape) > hw) return true;
        }
        for (const auto& v : vias) {
            if (v.net_name == net && int_vec_contains(v.span_layers, layer) &&
                dist_point_segment(v.pos, a, b) <= v.copper_r + hw &&
                norm(v.pos - a) > v.copper_r + hw && norm(v.pos - b) > v.copper_r + hw) return true;
        }
        return false;
    }

    // Check one candidate segment. When `is_unchanged_lead` is true, the segment lies strictly
    // inside the original existing segment so we only check against newly added segments to avoid
    // rejecting tight hand-routed boards whose existing segments sit right at the DRC floor.
    bool segment_clear(int layer, Vec2 a, Vec2 b, double half_w, std::string_view net,
                       std::string_view mate_net, std::size_t skip_top_idx,
                       const NetClearanceInfo& r, const std::vector<Box>& extra_keepouts,
                       bool is_unchanged_lead, std::size_t skip_live_id = 0) const {
        if (!verified) return false;
        auto clearance = [&](const std::string& other, DruItemType type, Vec2 start, Vec2 end) {
            double floor = std::max(r.clearance_um, clearance_for(other));
            if (dru) {
                ClearanceQuery q;
                q.net_a = dru->net_index(net);
                q.net_b = dru->net_index(other);
                q.layer_idx = layer;
                q.type_b = type;
                q.segment_um = {a, b};
                q.segment_b_um = {start, end};
                q.point_b_um = start;
                floor = std::max(floor, dru->query_clearance(q).effective_um);
            }
            return floor;
        };
        const Box sbb = Shape::capsule(a, b, 0.0).bbox();

        if (!is_unchanged_lead) {
            if (!segment_inside_edges(a, b, half_w, r)) return false;

            if (dru) {
                WidthQuery width;
                width.net_idx = dru->net_index(net);
                width.layer_idx = layer;
                width.segment_um = {a, b};
                const auto limits = dru->query_track_width(width);
                if (limits.conflict || 2 * half_w < limits.min_um.value_or(0.0) ||
                    (limits.max_um && 2 * half_w > *limits.max_um)) return false;
            }

            for (const auto& pad : pads) {
                if (pad.net_name == net) continue;
                if (!int_vec_contains(pad.layers, layer)) continue;
                const double pair_clr = std::max(pad.clearance_um, clearance(pad.net_name, DruItemType::Pad, pad.pos, pad.pos));
                const double req = half_w + pair_clr + r.static_margin_um;
                if (sbb.x1 + req < pad.bbox.x0 || sbb.x0 - req > pad.bbox.x1 ||
                    sbb.y1 + req < pad.bbox.y0 || sbb.y0 - req > pad.bbox.y1) {
                    continue;
                }
                if (segment_closer_than(a, b, pad.shape, req)) return false;
            }

            for (const auto& dr : drills) {
                if (dr.net_name == net) continue;
                const double floor = dru ? dru->hole_clearance_bound_um() : 0.0;
                const double req = half_w + std::max(floor, r.hole_clearance_um) + r.static_margin_um;
                if (segment_closer_than(a, b, dr.shape, req)) return false;
            }

            for (const auto& v : vias) {
                if (v.net_name == net) continue;
                if (int_vec_contains(v.span_layers, layer)) {
                    const double pair_clr = clearance(v.net_name, DruItemType::Via, v.pos, v.pos);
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
                const double pair_clr = std::max(z.clearance_um, clearance(z.net_name, DruItemType::Zone, a, b));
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
            if (skip_live_id != 0 ? (s.live_id == skip_live_id)
                                  : (!s.newly_added && s.top_level_index == skip_top_idx)) {
                continue;
            }
            if (is_unchanged_lead && !s.newly_added) continue;
            if (s.net_name == net) continue;
            const bool mate = !mate_net.empty() && s.net_name == mate_net;
            const double floor = clearance(s.net_name, DruItemType::Track, s.a, s.b);
            const double base_clr = mate ? std::max(floor, r.pair_gap_um) + r.routed_margin_um
                                         : floor + r.static_margin_um;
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
                             std::size_t meander_last_seg, std::size_t skip_live_id = 0,
                             bool avoid_same_net_loops = false) const {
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
            if (skip_live_id != 0 ? (s.live_id == skip_live_id)
                                  : (!s.newly_added && s.top_level_index == skip_top_idx)) {
                continue;
            }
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

        if (avoid_same_net_loops) {
            for (const auto& pad : pads) {
                if (pad.net_name != net || !int_vec_contains(pad.layers, layer)) continue;
                const bool at_start = dist_point_shape(orig_start, pad.shape) <= 1.0;
                const bool at_end = dist_point_shape(orig_end, pad.shape) <= 1.0;
                for (std::size_t i = meander_first_seg; i < meander_last_seg && i < n_segs; ++i) {
                    if (i == 0 && at_start) continue;
                    if (i + 1 == n_segs && at_end) continue;
                    if (segment_closer_than(pts[i], pts[i + 1], pad.shape, width_um * 0.5 + 1.0)) return false;
                }
            }
            for (const auto& v : vias) {
                if (v.net_name != net || !int_vec_contains(v.span_layers, layer)) continue;
                const bool at_start = pts_near(v.pos, orig_start, v.copper_r + 1.0);
                const bool at_end = pts_near(v.pos, orig_end, v.copper_r + 1.0);
                for (std::size_t i = meander_first_seg; i < meander_last_seg && i < n_segs; ++i) {
                    if (i == 0 && at_start) continue;
                    if (i + 1 == n_segs && at_end) continue;
                    if (dist_point_segment(v.pos, pts[i], pts[i + 1]) + 1e-3 < v.copper_r + width_um * 0.5 + 1.0) {
                        return false;
                    }
                }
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
    double start_um = 0;
    std::vector<Vec2> full_pts;
    std::size_t meander_first_seg = 0;
    std::size_t meander_last_seg = 0;
    double added_length_um = 0.0;
};

GeneratedTrombone construct_trombone_polyline(Vec2 seg_start, Vec2 seg_end, Vec2 tangent,
                                              Vec2 normal, double seg_len_um,
                                              double s_start_um, const TromboneSpec& spec) {
    GeneratedTrombone gp;
    gp.start_um = s_start_um;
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
    Vec2 start_um;
    Vec2 end_um;
    double length_um = 0.0;
    double ps_per_um = 0.0;
    Vec2 tangent;
    Vec2 preferred_normal;
    bool has_mate = false;
    std::string mate_net;
    std::size_t live_id = 0;
    bool avoid_same_net_loops = false;
    double max_overshoot_um = std::numeric_limits<double>::infinity();
};

// KiCad can drop board properties on save. It keeps native groups, but
// sorts their members by UUID. Keep the path order in the group name.
constexpr std::string_view pattern_prefix = "hyperroute.length_pattern.";

struct PatternRecord : LengthPattern {
    std::string timing_model, timing_binding, delay_inputs;
    std::string start_pin, end_pin;
    double target_ps = 0, tolerance_ps = 0;
    bool driver_path = false, trace_series = false;
    std::size_t group_index = 0;
    double width_um = 0, lead_um = 0, gap_um = 0;
    double miter_um = 0, spacer_um = 0, side = 1;
    double static_margin_um = 0, routed_margin_um = 0, clearance_um = 0;
    bool alternate = false, locked = false, paired = false;
    std::vector<Box> keepouts;
};

std::string pattern_name(const PatternRecord& r) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const int version = !r.start_pin.empty() ? 4 : !r.timing_binding.empty() ? 3 : !r.xsignal_name.empty() ? 2 : 1;
    os << std::setprecision(std::numeric_limits<double>::max_digits10)
       << version << ' ' << std::quoted(r.net_name) << ' ' << std::quoted(r.layer)
       << ' ' << r.base_start_um.x << ' ' << r.base_start_um.y << ' ' << r.base_end_um.x << ' ' << r.base_end_um.y
       << ' ' << r.target_um << ' ' << r.tolerance_um << ' ' << r.begin_um << ' ' << r.end_um
       << ' ' << r.amplitude_um << ' ' << r.min_amplitude_um << ' ' << r.max_amplitude_um << ' ' << r.bumps
       << ' ' << r.width_um << ' ' << r.lead_um << ' ' << r.gap_um << ' ' << r.miter_um << ' ' << r.spacer_um
       << ' ' << r.side << ' ' << r.static_margin_um << ' ' << r.routed_margin_um << ' ' << r.clearance_um
       << ' ' << r.alternate << ' ' << r.locked << ' ' << r.paired << ' ' << r.keepouts.size();
    for (const auto& box : r.keepouts) os << ' ' << box.x0 << ' ' << box.y0 << ' ' << box.x1 << ' ' << box.y1;
    if (!r.xsignal_name.empty()) os << ' ' << std::quoted(r.xsignal_name) << ' ' << r.timing_model;
    if (version == 4)
        os << ' ' << std::quoted(r.start_pin) << ' ' << std::quoted(r.end_pin) << ' ' << r.target_ps
           << ' ' << r.tolerance_ps << ' ' << r.driver_path << ' ' << r.trace_series << ' ' << r.timing_model;
    if (version >= 3) os << ' ' << r.timing_binding << ' ' << r.delay_inputs;
    for (const auto& uuid : r.member_uuids) os << ' ' << uuid;
    const auto payload = os.str();
    return std::string(pattern_prefix) + payload + " " + input_sha256(payload);
}

// Persist the identity of external timing inputs, never the measured time.
// Reopening without a matching profile must not silently use nominal FR4.
std::string timing_identity(const XSignalAuditOptions& options) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << options.include_via_barrel;
    if (options.calibration) out << std::quoted(encode_layer_delay_calibration_property(*options.calibration).value);
    for (const auto& [scope, p] : options.profiles)
        out << ' ' << std::quoted(scope.first) << ' ' << std::quoted(scope.second) << ' ' << p.width_um
            << ' ' << p.ps_per_mm << ' ' << p.effective_er << ' ' << std::quoted(p.mate) << ' ' << p.gap_um;
    return input_sha256(out.str());
}

std::string chain_identity(const SeriesChainBreakdown& path) {
    std::ostringstream key;
    key << std::quoted(path.start_pin) << std::quoted(path.end_pin);
    for (const auto& net : path.net_names) key << std::quoted(net);
    key << '/';
    for (const auto& ref : path.series_components) key << std::quoted(ref);
    return input_sha256(key.str());
}

std::string chain_inputs(const SeriesChainBreakdown& path) {
    std::string key;
    for (const auto* pin : {&path.start_package, &path.end_package})
        key += pin->source + "/" + delay_value(pin->ps) + "/" + delay_value(pin->length_um);
    return input_sha256(key);
}

PatternRecord timed_run(const SeriesChainBreakdown& path, double target, double tolerance,
                        const LengthMatchOptions& options, bool driver_path) {
    PatternRecord r;
    r.start_pin = path.start_pin;
    r.end_pin = path.end_pin;
    r.target_ps = target;
    r.tolerance_ps = tolerance;
    r.driver_path = driver_path;
    r.trace_series = !path.series_components.empty();
    XSignalAuditOptions timing;
    timing.calibration = options.calibration;
    timing.include_via_barrel = options.include_via_barrel;
    r.timing_model = timing_identity(timing);
    r.timing_binding = chain_identity(path);
    r.delay_inputs = chain_inputs(path);
    return r;
}

std::string record_pattern(const StraightRun& run, const TromboneSpec& spec,
                           const GeneratedTrombone& gp, const LengthMatchOptions& options,
                           double clearance_um, double tolerance_um,
                           const std::vector<KiCadSegment>& segments, PatternRecord r) {
    r.net_name = run.seg->net_name;
    r.layer = run.seg->layer;
    r.base_start_um = run.start_um;
    r.base_end_um = run.end_um;
    r.target_um = run.length_um + spec.bumps * bump_delta_l(spec.amplitude_um, spec.miter_um);
    r.tolerance_um = tolerance_um;
    r.begin_um = gp.start_um;
    r.end_um = gp.start_um + spec.longitudinal_span_um;
    r.amplitude_um = spec.amplitude_um;
    r.width_um = run.seg->width_um;
    r.min_amplitude_um = std::max(0.25 * r.width_um, spec.bumps > 1 ? options.min_amplitude_um : 0.0);
    r.max_amplitude_um = options.max_amplitude_um;
    r.bumps = spec.bumps;
    r.lead_um = std::max(r.width_um, std::min(options.lead_margin_um, 0.15 * run.length_um));
    r.gap_um = spec.min_self_gap_um;
    r.miter_um = spec.miter_um;
    r.spacer_um = spec.spacer_um;
    r.side = spec.side_sign * (dot(Vec2{-run.tangent.y, run.tangent.x}, run.preferred_normal) < 0 ? -1 : 1);
    r.static_margin_um = options.static_margin_um;
    r.routed_margin_um = options.routed_margin_um;
    r.clearance_um = clearance_um;
    r.alternate = spec.alternating;
    r.locked = options.lock_tuned_segments;
    r.paired = !run.mate_net.empty();
    r.keepouts = options.extra_keepout_boxes_um;
    for (auto i = segments.size() - (gp.full_pts.size() - 1); i < segments.size(); ++i)
        r.member_uuids.push_back(segments[i].uuid);
    r.id = deterministic_uuid(std::string(pattern_prefix) + r.member_uuids.front());
    std::ostringstream group;
    group << "(group " << quote_kicad_string(pattern_name(r)) << " (uuid " << quote_kicad_string(r.id)
          << ") (members";
    for (const auto& id : r.member_uuids) group << " " << quote_kicad_string(id);
    group << "))";
    return group.str();
}

PatternRecord decode_pattern(const KiCadSExpr& group) {
    const auto value = group.atom_at(1).substr(pattern_prefix.size());
    const auto last = value.rfind(' ');
    const auto payload = value.substr(0, last);
    if (last == std::string::npos || value.substr(last + 1) != input_sha256(payload))
        throw std::invalid_argument("Damaged length pattern data.");
    std::istringstream in(payload);
    in.imbue(std::locale::classic());
    PatternRecord r;
    const auto* uuid = group.find("uuid");
    const auto* members = group.find("members");
    const auto* lock = group.find("locked");
    if (!uuid || uuid->size() != 2 || group.find_all("uuid").size() != 1 ||
        !members || group.find_all("members").size() != 1 ||
        (lock && (lock->size() != 2 || lock->atom_at(1) != "no")))
        throw std::invalid_argument("Invalid or locked length pattern group.");
    r.id = uuid->atom_at(1);
    int version = 0;
    std::size_t boxes = 0;
    in >> version >> std::quoted(r.net_name) >> std::quoted(r.layer)
       >> r.base_start_um.x >> r.base_start_um.y >> r.base_end_um.x >> r.base_end_um.y
       >> r.target_um >> r.tolerance_um >> r.begin_um >> r.end_um
       >> r.amplitude_um >> r.min_amplitude_um >> r.max_amplitude_um >> r.bumps
       >> r.width_um >> r.lead_um >> r.gap_um >> r.miter_um >> r.spacer_um
       >> r.side >> r.static_margin_um >> r.routed_margin_um >> r.clearance_um
       >> r.alternate >> r.locked >> r.paired >> boxes;
    if (!in || (version < 1 || version > 4) || r.bumps < 1 || r.bumps > 32 || std::abs(r.side) != 1 ||
        r.target_um <= 0 || r.tolerance_um < 0 || r.width_um <= 0 || r.min_amplitude_um <= 0 ||
        r.lead_um < r.width_um || r.gap_um < 0 || r.spacer_um < r.width_um || r.miter_um <= 0 ||
        r.clearance_um < 0 || r.static_margin_um < 0 || r.routed_margin_um < 0 || boxes > payload.size() / 8)
        throw std::invalid_argument("Invalid or unsupported length pattern " + r.id);
    for (std::size_t i = 0; i < boxes; ++i) {
        Box b;
        if (!(in >> b.x0 >> b.y0 >> b.x1 >> b.y1) || b.x0 > b.x1 || b.y0 > b.y1)
            throw std::invalid_argument("Invalid length pattern keepout.");
        r.keepouts.push_back(b);
    }
    if ((version == 2 || version == 3) && (!(in >> std::quoted(r.xsignal_name) >> r.timing_model) ||
                         r.xsignal_name.empty() || r.timing_model.size() != 64))
        throw std::invalid_argument("Invalid length pattern timing binding.");
    if (version == 4 && (!(in >> std::quoted(r.start_pin) >> std::quoted(r.end_pin) >> r.target_ps
                              >> r.tolerance_ps >> r.driver_path >> r.trace_series >> r.timing_model) ||
                         r.start_pin.empty() || r.end_pin.empty() || r.target_ps < 0 || r.tolerance_ps < 0))
        throw std::invalid_argument("Invalid time target for the length pattern.");
    if (version >= 3 && (!(in >> r.timing_binding >> r.delay_inputs) ||
                         r.timing_binding.size() != 64 || r.delay_inputs.size() != 64))
        throw std::invalid_argument("Invalid delay data for the length pattern.");
    for (std::string id; in >> id;) r.member_uuids.push_back(id);
    if (r.member_uuids.empty() || deterministic_uuid(std::string(pattern_prefix) + r.member_uuids.front()) != r.id)
        throw std::invalid_argument("Invalid length pattern identity " + r.id);
    std::set<std::string> expected(r.member_uuids.begin(), r.member_uuids.end());
    for (std::size_t i = 1; i < members->size(); ++i)
        if (!expected.erase(members->atom_at(i))) throw std::invalid_argument("Unexpected length pattern member.");
    if (!expected.empty()) throw std::invalid_argument("Missing length pattern group member.");
    return r;
}

GeneratedTrombone regenerate(const PatternRecord& r) {
    const auto base = r.base_end_um - r.base_start_um;
    const auto length = norm(base);
    if (!std::isfinite(length) || length <= 0 || !std::isfinite(r.begin_um) || !std::isfinite(r.end_um) ||
        !std::isfinite(r.amplitude_um) || r.begin_um < r.lead_um - 0.001 ||
        r.end_um > length - r.lead_um + 0.001 || r.amplitude_um < r.min_amplitude_um ||
        r.amplitude_um > r.max_amplitude_um + 0.001)
        throw std::invalid_argument("Length pattern exceeds its limits.");
    TromboneSpec spec;
    spec.bumps = r.bumps;
    spec.amplitude_um = r.amplitude_um;
    spec.miter_um = r.miter_um;
    spec.spacer_um = r.spacer_um;
    spec.side_sign = r.side;
    spec.alternating = r.alternate;
    // Change the flat tops equally. This moves the handles without changing
    // the added length. The independent gap check still applies to each turn.
    spec.flat_top_um = (r.end_um - r.begin_um - (r.bumps - 1) * r.spacer_um) / r.bumps -
                       bump_base_span(r.amplitude_um, r.miter_um, 0);
    if (spec.flat_top_um < r.width_um - 0.001)
        throw std::invalid_argument("Length pattern extent is too short.");
    const Vec2 tangent = base * (1.0 / length);
    auto gp = construct_trombone_polyline(r.base_start_um, r.base_end_um, tangent,
                                           {-tangent.y, tangent.x}, length, r.begin_um, spec);
    if (gp.full_pts.size() != r.member_uuids.size() + 1)
        throw std::invalid_argument("The edit changes the number of length pattern members.");
    return gp;
}

using SegmentIndex = std::map<std::string, const KiCadSegment*>;

std::vector<PatternRecord> checked_patterns(const KiCadPcb& pcb, SegmentIndex& segments) {
    std::vector<PatternRecord> patterns;
    std::set<std::string> claimed;
    std::set<std::size_t> groups;
    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        const auto& item = pcb.root.items[i];
        if (item.head() != "group" || item.size() < 2 || !item.items[1].atom.starts_with(pattern_prefix)) continue;
        auto& r = patterns.emplace_back(decode_pattern(item));
        r.group_index = i;
        groups.insert(i);
        if (!claimed.insert(r.id).second) throw std::invalid_argument("Duplicate length pattern " + r.id);
        for (const auto& id : r.member_uuids)
            if (!claimed.insert(id).second) throw std::invalid_argument("Duplicate length pattern member " + id);
    }
    if (patterns.empty()) return patterns;
    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        if (groups.count(i)) continue;
        const auto& item = pcb.root.items[i];
        if (const auto* uuid = item.find("uuid"); uuid && uuid->size() > 1 && claimed.count(uuid->atom_at(1)) &&
            item.head() != "segment")
            throw std::invalid_argument("A length pattern ID belongs to another object.");
        for (const auto* members : item.find_all("members"))
            for (const auto& id : members->items)
                if (claimed.count(id.atom)) throw std::invalid_argument("Another group owns length pattern member " + id.atom);
    }
    for (const auto& s : pcb.segments) {
        if (claimed.count(s.uuid) && !segments.emplace(s.uuid, &s).second)
            throw std::invalid_argument("Duplicate track UUID " + s.uuid);
    }
    for (const auto& r : patterns) {
        const auto gp = regenerate(r);
        for (std::size_t i = 0; i < r.member_uuids.size(); ++i) {
            const auto& id = r.member_uuids[i];
            const auto it = segments.find(id);
            if (it == segments.end()) throw std::invalid_argument("Missing length pattern member " + id);
            const auto& s = *it->second;
            const bool locked = r.locked && i >= gp.meander_first_seg && i < gp.meander_last_seg;
            if (s.net_name != r.net_name || s.layer != r.layer || s.locked != locked ||
                std::abs(s.width_um - r.width_um) > 0.0005 ||
                !pts_near(s.start_um, gp.full_pts[i], 0.0008) || !pts_near(s.end_um, gp.full_pts[i + 1], 0.0008))
                throw std::invalid_argument("External edit to length pattern member " + id);
        }
    }
    return patterns;
}

// A normal match or cleanup must not consume the unlocked leads of a
// pattern. Reserve native group and generator members for their owner too.
std::set<std::size_t> owned_tracks(const KiCadPcb& pcb) {
    SegmentIndex index;
    checked_patterns(pcb, index);
    std::set<std::string> grouped;
    for (const auto& item : pcb.root.items)
        for (const auto* members : item.find_all("members"))
            for (const auto& id : members->items)
                if (!id.is_list) grouped.insert(id.atom);
    std::set<std::size_t> result;
    for (const auto& seg : pcb.segments)
        if (index.count(seg.uuid) || grouped.count(seg.uuid)) result.insert(seg.top_level_index);
    return result;
}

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

    if (target_dl_um > 32.0 * max_dl_one) return std::nullopt;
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
                    run.start_um, run.end_um, run.tangent, run.preferred_normal,
                    run.length_um, s_start, spec);
                if (gp.full_pts.size() < 3) continue;
                if (gp.added_length_um > target_dl_um + run.max_overshoot_um) continue;

                bool all_clear = true;
                for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
                    const bool is_lead = (i < gp.meander_first_seg || i >= gp.meander_last_seg);
                    if (!ctx.segment_clear(run.layer_idx, gp.full_pts[i], gp.full_pts[i + 1], half_w,
                                           run.seg->net_name, run.mate_net, run.seg->top_level_index,
                                           clr, options.extra_keepout_boxes_um, is_lead, run.live_id)) {
                        all_clear = false;
                        break;
                    }
                }
                if (all_clear) {
                    if (!ctx.polyline_self_clear(run.layer_idx, gp.full_pts, w, run.seg->net_name,
                                                 run.seg->top_level_index, run.start_um, run.end_um,
                                                 spec.min_self_gap_um, clr.clearance_um,
                                                 gp.meander_first_seg, gp.meander_last_seg,
                                                 run.live_id, run.avoid_same_net_loops)) {
                        all_clear = false;
                    }
                }
                all_clear = all_clear && ctx.movable_fills.cut_by(run.seg->layer, gp.full_pts, half_w,
                                                                  run.seg->net_name, clr.clearance_um).empty();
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

// Unbound entries are legacy xSignal-only calibrations.
double profile_delay(const LengthMatchOptions& options, const std::string& net, const std::string& layer,
                     double length_um, double fallback_ps) {
    if (!options.xsignal_profiles.empty()) {
        auto it = options.xsignal_profiles.find({net, layer});
        if (it != options.xsignal_profiles.end() && it->second.binding)
            return length_um * (it->second.ps_per_mm / 1000);
    }
    return fallback_ps;
}

struct LegTuneOutcome {
    double added_length_um = 0.0;
    double added_delay_ps = 0.0;
    std::vector<MeanderRunRecord> runs;
    std::set<std::string> entered_fills;  // nets of the zone fills that need a new fill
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
                                  const std::string& group_name, const SeriesChainBreakdown& path,
                                  double target_ps) {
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
            if (!chain.path_segments.count(seg->top_level_index)) continue;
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
            sr.start_um = seg->start_um;
            sr.end_um = seg->end_um;
            sr.length_um = len;
            sr.ps_per_um = profile_delay(options, seg->net_name, seg->layer, 1, delay_model.ps_per_um(seg->layer));
            sr.tangent = (seg->end_um - seg->start_um) * (1.0 / len);
            sr.preferred_normal = compute_preferred_normal(*seg, pcb, mate_net);
            sr.avoid_same_net_loops = true;
            sr.has_mate = !mate_net.empty();
            sr.mate_net = mate_net;
            runs.push_back(sr);
        }
    }

    // Deterministic order: longest straight segments first so primary runs take meanders before spillover.
    std::stable_sort(runs.begin(), runs.end(), [](const StraightRun& a, const StraightRun& b) {
        if (a.length_um != b.length_um) return a.length_um > b.length_um;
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

        if (ctx.interior_contact(run.layer_idx, run.start_um, run.end_um,
                                 run.seg->width_um * 0.5, run.seg->net_name)) continue;
        auto placed = find_best_trombone_on_run(run, local_target_um, clr, ctx, options);
        if (!placed) continue;

        const auto& [spec, gp] = *placed;
        if (gp.added_length_um < 5.0) continue;

        for (auto& fill : ctx.movable_fills.entered(run.seg->layer, gp.full_pts, run.seg->width_um * 0.5,
                                                    run.seg->net_name, clr.clearance_um)) {
            out.entered_fills.insert(std::move(fill));
        }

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
            if (nseg.locked) {
                rec.locked_segment_uuids.push_back(nseg.uuid);
            }
            ctx.add_live_segment(run.layer_idx, nseg.start_um, nseg.end_um, nseg.width_um, nseg.net_name);
            ctx.movable_fills.add_copper(nseg.layer, nseg.start_um, nseg.end_um, nseg.width_um * 0.5, nseg.net_name,
                                         clr.clearance_um);
            edits.add_segments.push_back(std::move(nseg));
            ++rec.emitted_segment_count;
        }
        if (options.record_protected_metadata) {
            const double tolerance = mode == LengthMatchMode::Time ? tol_ps / run.ps_per_um : tol_um;
            edits.append_raw_elements.push_back(record_pattern(run, spec, gp, options, clr.clearance_um,
                tolerance, edits.add_segments, mode == LengthMatchMode::Time
                    ? timed_run(path, target_ps, tol_ps, options, false) : PatternRecord{}));
        }

        out.added_length_um += rec.added_length_um;
        out.added_delay_ps += rec.added_delay_ps;
        rem_um = std::max(0.0, rem_um - rec.added_length_um);
        rem_ps = std::max(0.0, rem_ps - rec.added_delay_ps);
        out.runs.push_back(std::move(rec));
    }

    return out;
}

// ---------------------------------------------------------------------------
// Driver-to-receiver path measurement and branch-exclusive tuning (Item 366)
// Uses the shared 3D Z-stack delay model (StackupDelayModel, Items 312 & 408).
// ---------------------------------------------------------------------------

std::string kicad_pin_id(const KiCadPad& pad) {
    return pad.footprint_ref + "-" + pad.pad_number;
}

enum class CopperEdgeKind {
    Segment,
    ArcChord,
    Via,
    SeriesBridge,
};

struct CopperGraphPad {
    const KiCadPad* pad = nullptr;
    std::string pin_id;
    std::vector<int> layer_indices;
    Shape shape;
};

struct CopperGraphEdge {
    std::size_t u = 0;
    std::size_t v = 0;
    CopperEdgeKind kind = CopperEdgeKind::Segment;
    double length_um = 0.0;
    double delay_ps = 0.0;
    std::string net_name;
    int layer_idx = -1;
    double width_um = 0.0;
    Vec2 start_um;
    Vec2 end_um;
    const KiCadSegment* orig_seg = nullptr;
    std::size_t orig_top_level_index = 0;
    std::size_t piece_index = 0;
    std::size_t live_id = 0;
    bool tunable = false;
    std::string series_ref;
    Vec2 via_pos;
};

struct SegmentPieceRecord {
    Vec2 start_um;
    Vec2 end_um;
    std::size_t edge_id = std::numeric_limits<std::size_t>::max();
    std::size_t live_id = 0;
    bool replaced = false;
    std::vector<KiCadSegment> replacement_segments;
    std::optional<std::string> pattern;
};

struct SegmentDecomposition {
    const KiCadSegment* orig_seg = nullptr;
    int layer_idx = -1;
    std::vector<SegmentPieceRecord> pieces;
    bool split_in_ctx = false;
    bool any_replaced = false;
};

struct BranchCopperGraph {
    std::vector<CopperGraphPad> pads;
    std::vector<CopperGraphEdge> edges;
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> adj;  // node -> [(neighbor, edge_id)]
    std::map<std::size_t, SegmentDecomposition> seg_decomp;             // orig_top_level_index -> pieces

    std::size_t add_edge(CopperGraphEdge e) {
        const std::size_t id = edges.size();
        const std::size_t u = e.u;
        const std::size_t v = e.v;
        edges.push_back(std::move(e));
        adj[u].emplace_back(v, id);
        adj[v].emplace_back(u, id);
        return id;
    }

    // Resolve pin spec ("REF-PIN" or unambiguous "REF") to pad node index.
    // Returns 0 if not found, >1 if ambiguous, 1 if unique (and sets out_node).
    int resolve_pad(std::string_view spec, std::size_t& out_node) const {
        int matches = 0;
        for (std::size_t i = 0; i < pads.size(); ++i) {
            if (pads[i].pin_id == spec || pads[i].pad->footprint_ref == spec) {
                out_node = i;
                ++matches;
            }
        }
        return matches;
    }
};

BranchCopperGraph build_branch_copper_graph(const KiCadPcb& pcb, const NetChainSpec& chain,
                                            const StackupDelayModel& pin_delay,
                                            const std::map<std::string, int>& layer_to_idx,
                                            bool trace_series) {
    constexpr double kGraphTouchUm = 1.0;
    BranchCopperGraph g;
    const std::set<std::string> chain_net_set(chain.net_names.begin(), chain.net_names.end());

    // 1. Collect all pads on chain nets in canonical order.
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!chain_net_set.count(pad.net_name)) continue;
            CopperGraphPad gp;
            gp.pad = &pad;
            gp.pin_id = kicad_pin_id(pad);
            for (const auto& ln : pad.copper_layers) {
                auto lit = layer_to_idx.find(ln);
                if (lit != layer_to_idx.end()) gp.layer_indices.push_back(lit->second);
            }
            gp.shape = pad.copper_shape_world();
            g.pads.push_back(std::move(gp));
        }
    }
    std::sort(g.pads.begin(), g.pads.end(), [](const CopperGraphPad& a, const CopperGraphPad& b) {
        if (a.pin_id != b.pin_id) return a.pin_id < b.pin_id;
        if (a.pad->net_name != b.pad->net_name) return a.pad->net_name < b.pad->net_name;
        if (a.pad->position_um.x != b.pad->position_um.x) {
            return a.pad->position_um.x < b.pad->position_um.x;
        }
        return a.pad->position_um.y < b.pad->position_um.y;
    });
    g.adj.resize(g.pads.size());

    // 2. Build per-net split copper geometry.
    const int n_layers = static_cast<int>(pin_delay.copper_layers.size());
    for (const auto& net_name : chain.net_names) {
        std::vector<std::size_t> net_pad_ids;
        for (std::size_t pi = 0; pi < g.pads.size(); ++pi) {
            if (g.pads[pi].pad->net_name == net_name) net_pad_ids.push_back(pi);
        }

        struct RawPiece {
            int layer_idx = -1;
            double width_um = 0.0;
            Vec2 a;
            Vec2 b;
            double length_scale = 1.0;
            bool is_arc = false;
            const KiCadSegment* orig_seg = nullptr;
        };
        std::vector<RawPiece> raw_pieces;
        std::map<int, std::vector<Vec2>> raw_points;
        std::set<std::tuple<int, double, double>> arc_interiors;

        for (const auto* seg : pcb.segments_on_net(net_name)) {
            if (seg->length_um() <= 1e-3) continue;
            auto lit = layer_to_idx.find(seg->layer);
            if (lit == layer_to_idx.end()) continue;
            raw_pieces.push_back({lit->second, seg->width_um, seg->start_um, seg->end_um, 1.0, false, seg});
            raw_points[lit->second].push_back(seg->start_um);
            raw_points[lit->second].push_back(seg->end_um);
        }
        for (const auto* arc : pcb.arcs_on_net(net_name)) {
            auto lit = layer_to_idx.find(arc->layer);
            if (lit == layer_to_idx.end()) continue;
            const auto chords = arc->chords(false);
            double chord_sum = 0.0;
            for (const auto& ch : chords) chord_sum += ch.length_um();
            const double scale = (chord_sum > 1e-6) ? (arc->length_um() / chord_sum) : 1.0;
            for (const auto& ch : chords) {
                if (ch.length_um() <= 1e-3) continue;
                if (&ch != &chords.front())
                    arc_interiors.emplace(lit->second, ch.start_um.x, ch.start_um.y);
                raw_pieces.push_back({lit->second, ch.width_um, ch.start_um, ch.end_um, scale, true, nullptr});
                raw_points[lit->second].push_back(ch.start_um);
                raw_points[lit->second].push_back(ch.end_um);
            }
        }

        std::map<int, std::vector<std::pair<Vec2, std::size_t>>> net_layer_nodes;
        auto node_for = [&](int layer, Vec2 pos) -> std::size_t {
            for (std::size_t pi : net_pad_ids) {
                // Intermediate arc chords inside a pad still contribute to the
                // centerline. Only a contact at the pad center can end one.
                if (arc_interiors.count({layer, pos.x, pos.y}) &&
                    !pts_near(pos, g.pads[pi].pad->position_um, kGraphTouchUm)) continue;
                if (int_vec_contains(g.pads[pi].layer_indices, layer) &&
                    dist_point_shape(pos, g.pads[pi].shape) <= kGraphTouchUm) {
                    return pi;
                }
            }
            for (const auto& [pt, id] : net_layer_nodes[layer]) {
                if (norm(pt - pos) <= kGraphTouchUm) return id;
            }
            const std::size_t id = g.adj.size();
            g.adj.emplace_back();
            net_layer_nodes[layer].emplace_back(pos, id);
            return id;
        };

        // Vias on this net: split layer points at via center and connect adjacent spanned layers.
        std::set<std::tuple<int, std::size_t, std::size_t>> added_via_gaps;
        for (const auto* via : pcb.vias_on_net(net_name)) {
            int l_min = n_layers;
            int l_max = -1;
            for (const auto& ln : via->span_layers) {
                auto lit = layer_to_idx.find(ln);
                if (lit != layer_to_idx.end()) {
                    l_min = std::min(l_min, lit->second);
                    l_max = std::max(l_max, lit->second);
                }
            }
            if (l_max < l_min && n_layers > 0) {
                l_min = 0;
                l_max = n_layers - 1;
            }
            if (l_max < l_min) continue;
            for (int l = l_min; l <= l_max; ++l) {
                raw_points[l].push_back(via->position_um);
                if (l > l_min) {
                    const std::size_t na = node_for(l - 1, via->position_um);
                    const std::size_t nb = node_for(l, via->position_um);
                    if (na != nb) {
                        const auto lo_hi = std::minmax(na, nb);
                        if (added_via_gaps.insert({l - 1, lo_hi.first, lo_hi.second}).second) {
                            const auto [vlen, vps] = pin_delay.via_gap_len_um_and_delay_ps(l - 1);
                            CopperGraphEdge ve;
                            ve.u = na;
                            ve.v = nb;
                            ve.kind = CopperEdgeKind::Via;
                            ve.length_um = vlen;
                            ve.delay_ps = vps;
                            ve.net_name = net_name;
                            ve.layer_idx = l - 1;
                            ve.tunable = false;
                            ve.via_pos = via->position_um;
                            g.add_edge(std::move(ve));
                        }
                    }
                }
            }
        }

        // Pad contact feet and non-collinear segment crossings.
        for (std::size_t i = 0; i < raw_pieces.size(); ++i) {
            const auto& s = raw_pieces[i];
            const Vec2 d = s.b - s.a;
            const double d2 = dot(d, d);
            if (d2 <= 1e-6) continue;
            for (std::size_t pi : net_pad_ids) {
                if (!int_vec_contains(g.pads[pi].layer_indices, s.layer_idx)) continue;
                const double t = std::clamp(dot(g.pads[pi].pad->position_um - s.a, d) / d2, 0.0, 1.0);
                const Vec2 foot = s.a + d * t;
                if (s.is_arc && (t == 0.0 || t == 1.0)) continue;
                if (dist_point_shape(foot, g.pads[pi].shape) <= kGraphTouchUm) {
                    raw_points[s.layer_idx].push_back(foot);
                }
            }
            for (std::size_t j = 0; j < i; ++j) {
                const auto& r = raw_pieces[j];
                if (r.layer_idx != s.layer_idx) continue;
                const Vec2 e = r.b - r.a;
                const double det = cross(d, e);
                if (std::abs(det) <= 1e-9) continue;
                const double t = cross(r.a - s.a, e) / det;
                const double u = cross(r.a - s.a, d) / det;
                if (t > 1e-6 && t < 1.0 - 1e-6 && u > 1e-6 && u < 1.0 - 1e-6) {
                    raw_points[s.layer_idx].push_back(s.a + d * t);
                }
            }
        }

        // Deduplicate split points per layer deterministically.
        std::map<int, std::vector<Vec2>> kept_pts;
        std::map<int, std::vector<std::size_t>> pt_nodes;
        for (auto& [layer, pts] : raw_points) {
            std::sort(pts.begin(), pts.end(), [](Vec2 p, Vec2 q) {
                if (p.x != q.x) return p.x < q.x;
                return p.y < q.y;
            });
            auto& kept = kept_pts[layer];
            for (const Vec2& p : pts) {
                bool dup = false;
                for (const Vec2& kp : kept) {
                    if (norm(p - kp) <= kGraphTouchUm) {
                        dup = true;
                        break;
                    }
                }
                if (!dup) kept.push_back(p);
            }
            auto& nids = pt_nodes[layer];
            nids.reserve(kept.size());
            for (const Vec2& kp : kept) nids.push_back(node_for(layer, kp));
        }

        // Split every straight piece at kept points and deduplicate collinear overlaps.
        struct IntervalAccum {
            double width_um = 0.0;
            double length_scale = 1.0;
            bool is_arc = false;
            int overlap_count = 0;
            const KiCadSegment* orig_seg = nullptr;
            std::size_t piece_index = 0;
            Vec2 start_um;
            Vec2 end_um;
        };
        using IntervalKey = std::tuple<int, std::size_t, std::size_t>;
        std::map<IntervalKey, IntervalAccum> intervals;
        std::map<IntervalKey, std::vector<std::pair<std::size_t, std::size_t>>> key_to_decomp_pieces;

        for (const auto& s : raw_pieces) {
            const auto& pts = kept_pts[s.layer_idx];
            const Vec2 dir = s.b - s.a;
            const double slen = norm(dir);
            if (slen <= 1e-3) continue;
            const Vec2 unit = dir * (1.0 / slen);

            std::vector<std::pair<double, std::size_t>> cuts;
            for (std::size_t idx = 0; idx < pts.size(); ++idx) {
                if (dist_point_segment(pts[idx], s.a, s.b) <= kGraphTouchUm) {
                    cuts.emplace_back(dot(pts[idx] - s.a, unit), idx);
                }
            }
            std::sort(cuts.begin(), cuts.end(), [](const auto& a, const auto& b) {
                if (a.first != b.first) return a.first < b.first;
                return a.second < b.second;
            });

            SegmentDecomposition* decomp = nullptr;
            if (!s.is_arc && s.orig_seg != nullptr) {
                auto& drec = g.seg_decomp[s.orig_seg->top_level_index];
                drec.orig_seg = s.orig_seg;
                drec.layer_idx = s.layer_idx;
                decomp = &drec;
            }

            for (std::size_t ci = 1; ci < cuts.size(); ++ci) {
                const std::size_t idx0 = cuts[ci - 1].second;
                const std::size_t idx1 = cuts[ci].second;
                if (idx0 == idx1) continue;
                const Vec2 pa = pts[idx0];
                const Vec2 pb = pts[idx1];
                if (norm(pb - pa) <= 1e-3) continue;

                const auto lo_hi = std::minmax(idx0, idx1);
                const IntervalKey key{s.layer_idx, lo_hi.first, lo_hi.second};
                std::size_t piece_idx = 0;
                if (decomp) {
                    piece_idx = decomp->pieces.size();
                    SegmentPieceRecord prec;
                    prec.start_um = pa;
                    prec.end_um = pb;
                    decomp->pieces.push_back(std::move(prec));
                    key_to_decomp_pieces[key].emplace_back(s.orig_seg->top_level_index, piece_idx);
                }

                auto it = intervals.find(key);
                if (it == intervals.end()) {
                    IntervalAccum acc;
                    acc.width_um = s.width_um;
                    acc.length_scale = s.length_scale;
                    acc.is_arc = s.is_arc;
                    acc.overlap_count = 1;
                    acc.orig_seg = s.orig_seg;
                    acc.piece_index = piece_idx;
                    acc.start_um = pa;
                    acc.end_um = pb;
                    intervals.emplace(key, acc);
                } else {
                    it->second.width_um = std::max(it->second.width_um, s.width_um);
                    it->second.is_arc = it->second.is_arc || s.is_arc;
                    ++it->second.overlap_count;
                }
            }
        }

        for (const auto& [key, acc] : intervals) {
            const auto [layer, ia, ib] = key;
            const std::size_t na = pt_nodes[layer][ia];
            const std::size_t nb = pt_nodes[layer][ib];
            if (na == nb) continue;
            const double len_um = norm(kept_pts[layer][ib] - kept_pts[layer][ia]) * acc.length_scale;
            const double d_ps = len_um * pin_delay.track_ps_per_um(layer, acc.width_um);

            CopperGraphEdge ce;
            ce.u = na;
            ce.v = nb;
            ce.kind = acc.is_arc ? CopperEdgeKind::ArcChord : CopperEdgeKind::Segment;
            ce.length_um = len_um;
            ce.delay_ps = d_ps;
            ce.net_name = net_name;
            ce.layer_idx = layer;
            ce.width_um = acc.width_um;
            ce.start_um = acc.start_um;
            ce.end_um = acc.end_um;
            ce.orig_seg = acc.orig_seg;
            ce.orig_top_level_index = acc.orig_seg ? acc.orig_seg->top_level_index : 0;
            ce.piece_index = acc.piece_index;
            ce.tunable = (!acc.is_arc && acc.overlap_count == 1 && acc.orig_seg != nullptr);
            const std::size_t eid = g.add_edge(std::move(ce));

            auto dit = key_to_decomp_pieces.find(key);
            if (dit != key_to_decomp_pieces.end()) {
                for (const auto& [tidx, pidx] : dit->second) {
                    g.seg_decomp[tidx].pieces[pidx].edge_id = eid;
                }
            }
        }
    }

    // 3. Connect 2-pad series passive components across their two pads.
    if (trace_series) {
        std::set<std::string> added_refs;
        for (const auto& fp : pcb.footprints) {
            if (!chain.series_component_set.count(fp.reference) || !is_series_passive_footprint(fp)) continue;
            if (!chain_net_set.count(fp.pads[0].net_name) || !chain_net_set.count(fp.pads[1].net_name)) continue;
            if (!added_refs.insert(fp.reference).second) continue;

            std::size_t n0 = std::numeric_limits<std::size_t>::max();
            std::size_t n1 = std::numeric_limits<std::size_t>::max();
            for (std::size_t pi = 0; pi < g.pads.size(); ++pi) {
                if (g.pads[pi].pad == &fp.pads[0]) n0 = pi;
                if (g.pads[pi].pad == &fp.pads[1]) n1 = pi;
            }
            if (n0 < g.pads.size() && n1 < g.pads.size() && n0 != n1) {
                CopperGraphEdge se;
                se.u = n0;
                se.v = n1;
                se.kind = CopperEdgeKind::SeriesBridge;
                se.length_um = 0.0;
                se.delay_ps = 0.0;
                se.tunable = false;
                se.series_ref = fp.reference;
                g.add_edge(std::move(se));
            }
        }
    }

    // 4. Sort adjacency lists deterministically.
    for (auto& nbrs : g.adj) {
        std::sort(nbrs.begin(), nbrs.end());
    }
    return g;
}

struct BranchPathTree {
    bool has_loop = false;
    std::vector<std::size_t> parent_node;
    std::vector<std::size_t> parent_edge;
};

BranchPathTree build_driver_tree(const BranchCopperGraph& g, std::size_t driver_node) {
    constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    BranchPathTree tree;
    tree.parent_node.assign(g.adj.size(), kNone);
    tree.parent_edge.assign(g.adj.size(), kNone);
    if (driver_node >= g.adj.size()) return tree;

    std::queue<std::size_t> q;
    tree.parent_node[driver_node] = driver_node;
    q.push(driver_node);

    while (!q.empty()) {
        const std::size_t u = q.front();
        q.pop();
        for (const auto& [v, eid] : g.adj[u]) {
            if (eid == tree.parent_edge[u]) continue;
            if (tree.parent_node[v] != kNone) {
                tree.has_loop = true;
                return tree;
            }
            tree.parent_node[v] = u;
            tree.parent_edge[v] = eid;
            q.push(v);
        }
    }
    return tree;
}

SeriesChainBreakdown measure_driver_to_receiver_path(const BranchCopperGraph& g,
                                                     std::size_t driver_node,
                                                     std::size_t receiver_node,
                                                     const std::vector<std::size_t>& edge_path,
                                                     const StackupDelayModel& pin_delay,
                                                     const LengthMatchOptions& options,
                                                     std::vector<std::string>& assumptions) {
    SeriesChainBreakdown br;
    std::set<std::string> nets_used;
    std::set<std::string> series_used;
    std::map<std::string, std::pair<double, double>> by_layer;
    std::set<std::tuple<std::string, long long, long long>> seen_vias;

    nets_used.insert(g.pads[driver_node].pad->net_name);
    nets_used.insert(g.pads[receiver_node].pad->net_name);

    for (std::size_t eid : edge_path) {
        const auto& e = g.edges[eid];
        if (!e.net_name.empty()) nets_used.insert(e.net_name);
        if (e.kind == CopperEdgeKind::Segment || e.kind == CopperEdgeKind::ArcChord) {
            const std::string& lname = pin_delay.copper_layers[static_cast<std::size_t>(e.layer_idx)];
            br.copper_length_um += e.length_um;
            const auto delay = profile_delay(options, e.net_name, lname, e.length_um, e.delay_ps);
            br.copper_delay_ps += delay;
            by_layer[lname].first += e.length_um;
            by_layer[lname].second += delay;
        } else if (e.kind == CopperEdgeKind::Via) {
            br.via_barrel_length_um += e.length_um;
            br.via_barrel_delay_ps += e.delay_ps;
            seen_vias.emplace(e.net_name, std::llround(e.via_pos.x), std::llround(e.via_pos.y));
        } else if (e.kind == CopperEdgeKind::SeriesBridge) {
            if (!e.series_ref.empty()) series_used.insert(e.series_ref);
        }
    }

    br.via_count = static_cast<int>(seen_vias.size());
    br.net_names.assign(nets_used.begin(), nets_used.end());
    br.series_components.assign(series_used.begin(), series_used.end());
    for (const auto& [lname, ld] : by_layer) {
        br.layer_contributions.push_back({lname, ld.first, ld.second});
    }

    br.start_pin = g.pads[driver_node].pin_id;
    br.end_pin = g.pads[receiver_node].pin_id;
    br.start_package = resolve_endpoint_delay(*g.pads[driver_node].pad);
    br.end_package = resolve_endpoint_delay(*g.pads[receiver_node].pad);
    for (const auto* endpoint : {&br.start_package, &br.end_package}) {
        br.die_length_um += endpoint->length_um.value_or(0);
        br.die_delay_ps += endpoint->ps.value_or(0);
        if (!endpoint->ps) continue;
        if (!endpoint->declared()) push_unique(assumptions, "die_length converted at nominal Er=4 (149.896229 um/ps)");
        if (br.die_delay_source == "none") br.die_delay_source = endpoint->source;
        else if (br.die_delay_source != endpoint->source) br.die_delay_source = "mixed";
    }

    br.total_length_um = br.copper_length_um + (options.include_via_barrel ? br.via_barrel_length_um : 0.0) +
                         br.die_length_um;
    br.total_delay_ps = br.copper_delay_ps + br.via_barrel_delay_ps + br.die_delay_ps;
    return br;
}

// Ordinary groups need one unambiguous path. An open stub is not an endpoint.
// Use the driver mode for a tree with more than two terminal pads.
SeriesChainBreakdown measure_chain(const KiCadPcb& pcb, NetChainSpec& chain,
                                   const BoardDelayModel& model, const StackupDelayModel& pin_delay,
                                   const std::map<std::string, int>& layers, const LengthMatchOptions& options,
                                   std::vector<std::string>& assumptions) {
    auto graph = build_branch_copper_graph(pcb, chain, pin_delay, layers, !chain.series_components.empty());
    std::vector<std::size_t> ends;
    for (std::size_t i = 0; i < graph.pads.size(); ++i) {
        if (chain.series_component_set.count(graph.pads[i].pad->footprint_ref)) continue;
        ends.push_back(i);
    }
    if (ends.size() > 2)
        std::erase_if(ends, [&](std::size_t i) { return graph.adj[i].size() > 1; });
    if (ends.size() != 2) return {};
    const auto tree = build_driver_tree(graph, ends.front());
    if (tree.has_loop) return {};
    for (std::size_t i = 0; i < graph.pads.size(); ++i)
        if (tree.parent_node[i] == std::numeric_limits<std::size_t>::max()) return {};

    std::vector<std::size_t> path;
    for (auto v = ends.back(); v != ends.front(); v = tree.parent_node[v]) {
        const auto id = tree.parent_edge[v];
        path.push_back(id);
        auto& edge = graph.edges[id];
        if (edge.kind == CopperEdgeKind::Segment || edge.kind == CopperEdgeKind::ArcChord) {
            edge.delay_ps = edge.length_um * model.ps_per_um(pin_delay.copper_layers.at(edge.layer_idx));
            if (edge.tunable && graph.seg_decomp.at(edge.orig_top_level_index).pieces.size() == 1)
                chain.path_segments.insert(edge.orig_top_level_index);
        }
    }
    auto br = measure_driver_to_receiver_path(graph, ends.front(), ends.back(), path, pin_delay, options, assumptions);
    // A calibrated via delay applies once to the complete traversed span.
    br.via_barrel_length_um = br.via_barrel_delay_ps = 0.0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto& e = graph.edges[path[i]];
        if (e.kind != CopperEdgeKind::Via) continue;
        int lo = e.layer_idx, hi = lo + 1;
        while (i + 1 < path.size()) {
            const auto& next = graph.edges[path[i + 1]];
            if (next.kind != CopperEdgeKind::Via || !pts_near(next.via_pos, e.via_pos)) break;
            lo = std::min(lo, next.layer_idx);
            hi = std::max(hi, next.layer_idx + 1);
            ++i;
        }
        double length, delay;
        compute_via_barrel_contribution(pcb, model, pin_delay.copper_layers.at(lo),
                                        pin_delay.copper_layers.at(hi), length, delay, assumptions);
        br.via_barrel_length_um += length;
        br.via_barrel_delay_ps += delay;
    }
    br.total_length_um = br.copper_length_um + (options.include_via_barrel ? br.via_barrel_length_um : 0.0) +
                         br.die_length_um;
    br.total_delay_ps = br.copper_delay_ps + br.via_barrel_delay_ps + br.die_delay_ps;
    return br;
}

bool pair_limits_hold(const KiCadPcb& original, DiffPairIntent pair, const KiCadDesignRules* rules,
                      const KiCadEditSet& edits, const LengthMatchOptions& options) {
    const auto board = read_kicad_pcb(original.write_with_edits(edits));
    auto tighten = [](std::optional<double>& limit, std::optional<double> value) {
        if (value && (!limit || *value < *limit)) limit = value;
    };
    if (rules) {
        const auto layers = board.copper_layer_names();
        std::uint64_t used = 0;
        for (const auto& net : {pair.net_p, pair.net_n}) {
            for (const auto* seg : board.segments_on_net(net)) used |= dru_layer_mask(seg->layer, layers);
            for (const auto* arc : board.arcs_on_net(net)) used |= dru_layer_mask(arc->layer, layers);
        }
        auto matches_leg = [&](const std::string& pattern) {
            return pattern.empty() || glob_match_ci(pattern, pair.net_p) || glob_match_ci(pattern, pair.net_n);
        };
        for (const auto& lc : rules->layer_constraints) {
            if (!(used & dru_layer_mask(lc.layer_pattern, layers)) || !matches_leg(lc.net_pattern)) continue;
            tighten(pair.budgets.skew_limit_ps, lc.max_skew_ps);
            tighten(pair.budgets.uncoupled_length_limit_um, lc.max_uncoupled_length_um);
        }
        for (const auto& rule : rules->custom_rules) {
            if (rule.severity == "ignore" || !(used & dru_layer_mask(rule.layer_filter, layers))) continue;
            // Discard a rule only when a required selector excludes this pair.
            if (rule.condition.find('|') == std::string::npos && rule.condition.find('!') == std::string::npos) {
                const auto selectors = extract_dru_condition_net_selectors(rule.condition);
                if (std::any_of(selectors.begin(), selectors.end(), [&](const auto& s) {
                        using Kind = DruConditionNetSelector::Kind;
                        return (s.kind == Kind::NetName && !matches_leg(s.pattern)) ||
                               (s.kind == Kind::DiffPair && !glob_match_ci(s.pattern, pair.name));
                    })) continue;
            }
            for (const auto& c : rule.constraints) {
                if (c.kind == "skew") {
                    tighten(pair.budgets.skew_limit_um, c.max_um);
                    tighten(pair.budgets.skew_limit_ps, c.max_ps);
                }
                if (c.kind == "diff_pair_uncoupled" || c.kind == "uncoupled_length")
                    tighten(pair.budgets.uncoupled_length_limit_um, c.max_um);
            }
        }
    }
    for (const auto& seg : edits.add_segments) {
        if (seg.net_name != pair.net_p && seg.net_name != pair.net_n) continue;
        const auto& mate = seg.net_name == pair.net_p ? pair.net_n : pair.net_p;
        auto maximum = pair.max_gap_um;
        if (rules) {
            // Tuning keeps the track width. The pair resolver needs a nominal width
            // even when the project supplies only gap or skew limits.
            auto intent = pair;
            if (!intent.preferred_width_um) intent.preferred_width_um = seg.width_um;
            const auto resolved = resolve_diff_pair_rules(board, intent, *rules, seg.layer);
            if (!resolved.ok) return false;
            const double floor = std::max(resolved.leg_p.gap.floor_um, resolved.leg_n.gap.floor_um);
            for (const auto* other : board.segments_on_net(mate)) {
                if (other->layer != seg.layer) continue;
                const double required = floor + (seg.width_um + other->width_um) * 0.5;
                if (dist_segment_segment(seg.start_um, seg.end_um, other->start_um, other->end_um) + kEpsUm < required)
                    return false;
            }
            for (const auto* arc : board.arcs_on_net(mate)) {
                if (arc->layer != seg.layer) continue;
                const auto track = Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5);
                if (arc->distance_to_shape_um(track) + kEpsUm < floor + arc->width_um * 0.5) return false;
            }
            tighten(maximum, resolved.leg_p.gap.ceiling_um);
            tighten(maximum, resolved.leg_n.gap.ceiling_um);
        }
        if (!maximum) continue;
        // One convex capsule must cover the whole segment, including both ends.
        bool covered = false;
        for (const auto* other : board.segments_on_net(mate)) {
            if (other->layer != seg.layer) continue;
            const double reach = *maximum + (seg.width_um + other->width_um) * 0.5;
            if (dist_point_segment(seg.start_um, other->start_um, other->end_um) <= reach &&
                dist_point_segment(seg.end_um, other->start_um, other->end_um) <= reach) {
                covered = true;
                break;
            }
        }
        if (!covered) return false;
    }
    const auto& limits = pair.budgets;
    const bool has_budget = limits.uncoupled_length_limit_um || limits.skew_limit_um || limits.skew_limit_ps;
    if (!has_budget && !rules) return true;
    DiffPairInspectOptions inspect;
    inspect.calibration = options.calibration;
    const auto report = inspect_diff_pair(board, pair, rules, inspect);
    for (const auto& total : report.uncoupled_totals) {
        if (total.severity == "error" && total.check.status != CheckStatus::Pass) return false;
    }
    if (!has_budget) return true;
    return report.geometry_complete &&
           (!limits.uncoupled_length_limit_um || report.check_uncoupled_length.status == CheckStatus::Pass) &&
           (!limits.skew_limit_um || report.check_length_skew.status == CheckStatus::Pass) &&
           (!limits.skew_limit_ps || report.check_delay_skew.status == CheckStatus::Pass);
}

void prepare_chain_pieces_in_ctx(BranchCopperGraph& graph, MatchBoardContext& ctx,
                                 const std::set<std::size_t>& already_replaced) {
    for (auto& [tidx, decomp] : graph.seg_decomp) {
        if (already_replaced.count(tidx) || decomp.pieces.empty()) continue;
        if (decomp.pieces.size() == 1) {
            std::size_t existing_lid = 0;
            for (const auto& s : ctx.segs) {
                if (s.active && !s.newly_added && s.top_level_index == tidx) {
                    existing_lid = s.live_id;
                    break;
                }
            }
            decomp.pieces[0].live_id = existing_lid;
            if (decomp.pieces[0].edge_id < graph.edges.size()) {
                graph.edges[decomp.pieces[0].edge_id].live_id = existing_lid;
            }
        } else if (!decomp.split_in_ctx) {
            ctx.deactivate_segment(tidx);
            for (auto& prec : decomp.pieces) {
                const std::size_t lid = ctx.add_live_segment(
                    decomp.layer_idx, prec.start_um, prec.end_um, decomp.orig_seg->width_um,
                    decomp.orig_seg->net_name, false, tidx);
                prec.live_id = lid;
                if (prec.edge_id < graph.edges.size()) {
                    graph.edges[prec.edge_id].live_id = lid;
                }
            }
            decomp.split_in_ctx = true;
        }
    }
}

LegTuneOutcome tune_branch_exclusive_deficit(
    BranchCopperGraph& graph, const std::vector<std::size_t>& exclusive_edges,
    double deficit_um, double deficit_ps, LengthMatchMode mode, double tol_um, double tol_ps,
    double max_overshoot_um, const StackupDelayModel& pin_delay, const KiCadDesignRules* rules,
    MatchBoardContext& ctx, const std::set<std::size_t>& already_replaced,
    const std::set<std::string>& protected_uuids, const LengthMatchOptions& options,
    const std::string& group_name, const std::string& member_name,
    const SeriesChainBreakdown& path, double target_ps) {
    LegTuneOutcome out;
    double rem_um = std::max(0.0, deficit_um);
    double rem_ps = std::max(0.0, deficit_ps);

    auto within_tol = [&]() -> bool {
        return (mode == LengthMatchMode::Time) ? (rem_ps <= tol_ps + 1e-6) : (rem_um <= tol_um + 1e-3);
    };
    if (within_tol()) return out;

    struct ExclusiveRun {
        std::size_t edge_id = 0;
        StraightRun sr;
    };
    std::vector<ExclusiveRun> runs;

    for (std::size_t eid : exclusive_edges) {
        const auto& e = graph.edges[eid];
        if (!e.tunable || e.kind != CopperEdgeKind::Segment || e.orig_seg == nullptr) continue;
        if (already_replaced.count(e.orig_top_level_index)) continue;
        auto dit = graph.seg_decomp.find(e.orig_top_level_index);
        if (dit == graph.seg_decomp.end() || e.piece_index >= dit->second.pieces.size()) continue;
        if (dit->second.pieces[e.piece_index].replaced) continue;
        if (options.respect_protected &&
            (e.orig_seg->locked || (!e.orig_seg->uuid.empty() && protected_uuids.count(e.orig_seg->uuid)))) {
            continue;
        }
        const double len = norm(e.end_um - e.start_um);
        if (len < 3.0 * e.width_um + 100.0) continue;
        if (e.layer_idx < 0 || e.live_id == 0) continue;

        StraightRun sr;
        sr.seg = e.orig_seg;
        sr.layer_idx = e.layer_idx;
        sr.start_um = e.start_um;
        sr.end_um = e.end_um;
        sr.length_um = len;
        sr.ps_per_um = profile_delay(options, e.net_name, e.orig_seg->layer, 1,
                                     pin_delay.track_ps_per_um(e.layer_idx, e.width_um));
        sr.tangent = (e.end_um - e.start_um) * (1.0 / len);
        sr.preferred_normal = Vec2{-sr.tangent.y, sr.tangent.x};
        sr.has_mate = false;
        sr.live_id = e.live_id;
        sr.avoid_same_net_loops = true;
        sr.max_overshoot_um = max_overshoot_um;
        runs.push_back({eid, sr});
    }

    std::stable_sort(runs.begin(), runs.end(), [&](const ExclusiveRun& a, const ExclusiveRun& b) {
        if (a.sr.length_um != b.sr.length_um) return a.sr.length_um > b.sr.length_um;
        if (a.sr.layer_idx != b.sr.layer_idx) return a.sr.layer_idx < b.sr.layer_idx;
        if (a.sr.seg->net_name != b.sr.seg->net_name) return a.sr.seg->net_name < b.sr.seg->net_name;
        if (a.sr.seg->top_level_index != b.sr.seg->top_level_index) {
            return a.sr.seg->top_level_index < b.sr.seg->top_level_index;
        }
        return graph.edges[a.edge_id].piece_index < graph.edges[b.edge_id].piece_index;
    });

    for (const auto& erun : runs) {
        if (within_tol()) break;
        const StraightRun& run = erun.sr;
        const double local_target_um = (mode == LengthMatchMode::Time)
                                           ? (rem_ps / std::max(1e-9, run.ps_per_um))
                                           : rem_um;
        if (local_target_um <= 5.0) break;

        const NetClearanceInfo clr = resolve_clearance_for_net(
            rules, run.seg->net_name, options.static_margin_um, options.routed_margin_um,
            options.use_kicad_default_floors);

        if (ctx.interior_contact(run.layer_idx, run.start_um, run.end_um,
                                 run.seg->width_um * 0.5, run.seg->net_name)) continue;
        auto placed = find_best_trombone_on_run(run, local_target_um, clr, ctx, options);
        if (!placed) continue;

        const auto& [spec, gp] = *placed;
        if (gp.added_length_um < 5.0) continue;

        for (auto& fill : ctx.movable_fills.entered(run.seg->layer, gp.full_pts, run.seg->width_um * 0.5,
                                                    run.seg->net_name, clr.clearance_um)) {
            out.entered_fills.insert(std::move(fill));
        }

        const auto& edge = graph.edges[erun.edge_id];
        auto& decomp = graph.seg_decomp[edge.orig_top_level_index];
        auto& prec = decomp.pieces[edge.piece_index];

        ctx.deactivate_live_segment(run.live_id);
        prec.replaced = true;
        decomp.any_replaced = true;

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
            seed << "lm366|" << group_name << "|" << member_name << "|" << nseg.net_name << "|" << nseg.layer
                 << "|" << run.seg->top_level_index << "|" << edge.piece_index << "|" << i << "|"
                 << format_clean_num(nseg.start_um.x, 2) << "," << format_clean_num(nseg.start_um.y, 2) << "|"
                 << format_clean_num(nseg.end_um.x, 2) << "," << format_clean_num(nseg.end_um.y, 2);
            nseg.uuid = deterministic_uuid(seed.str());
            if (nseg.locked) {
                rec.locked_segment_uuids.push_back(nseg.uuid);
            }
            ctx.add_live_segment(run.layer_idx, nseg.start_um, nseg.end_um, nseg.width_um, nseg.net_name);
            ctx.movable_fills.add_copper(nseg.layer, nseg.start_um, nseg.end_um, nseg.width_um * 0.5,
                                         nseg.net_name, clr.clearance_um);
            prec.replacement_segments.push_back(std::move(nseg));
            ++rec.emitted_segment_count;
        }
        if (options.record_protected_metadata) {
            const double tolerance = mode == LengthMatchMode::Time ? tol_ps / run.ps_per_um : tol_um;
            prec.pattern = record_pattern(run, spec, gp, options, clr.clearance_um, tolerance,
                prec.replacement_segments, mode == LengthMatchMode::Time
                    ? timed_run(path, target_ps, tol_ps, options, true) : PatternRecord{});
        }

        out.added_length_um += rec.added_length_um;
        out.added_delay_ps += rec.added_delay_ps;
        rem_um = std::max(0.0, rem_um - rec.added_length_um);
        rem_ps = std::max(0.0, rem_ps - rec.added_delay_ps);
        out.runs.push_back(std::move(rec));
    }

    return out;
}

void commit_chain_piece_edits(const BranchCopperGraph& graph, KiCadEditSet& edits,
                              std::set<std::size_t>& replaced_top_indices,
                              const std::string& group_name) {
    for (const auto& [tidx, decomp] : graph.seg_decomp) {
        if (!decomp.any_replaced) continue;
        replaced_top_indices.insert(tidx);
        edits.remove_top_level_indices.push_back(tidx);
        for (std::size_t pi = 0; pi < decomp.pieces.size(); ++pi) {
            const auto& prec = decomp.pieces[pi];
            if (prec.replaced) {
                if (prec.pattern) edits.append_raw_elements.push_back(*prec.pattern);
                for (const auto& nseg : prec.replacement_segments) {
                    edits.add_segments.push_back(nseg);
                }
            } else {
                KiCadSegment kept;
                kept.start_um = prec.start_um;
                kept.end_um = prec.end_um;
                kept.width_um = decomp.orig_seg->width_um;
                kept.layer = decomp.orig_seg->layer;
                kept.net_name = decomp.orig_seg->net_name;
                kept.net_id = decomp.orig_seg->net_id;
                kept.locked = decomp.orig_seg->locked;
                std::ostringstream seed;
                seed << "lm366_keep|" << group_name << "|" << kept.net_name << "|" << kept.layer << "|"
                     << tidx << "|" << pi << "|" << format_clean_num(kept.start_um.x, 2) << ","
                     << format_clean_num(kept.start_um.y, 2) << "|"
                     << format_clean_num(kept.end_um.x, 2) << "," << format_clean_num(kept.end_um.y, 2);
                kept.uuid = deterministic_uuid(seed.str());
                edits.add_segments.push_back(std::move(kept));
            }
        }
    }
}

}  // namespace

double dielectric_ps_per_mm(double er) {
    return 1000.0 * std::sqrt(er) / kSpeedOfLightUmPerPs;
}

// Hammerstad and Jensen, including the finite-thickness width correction.
// https://qucs.sourceforge.net/tech/node75.html
double microstrip_effective_er(double width_um, double height_um, double copper_um, double er) {
    const double u = std::max(1e-4, width_um / std::max(1.0, height_um));
    const double th = std::max(0.0, copper_um / std::max(1.0, height_um));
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

double microstrip_ps_per_mm(double width_um, double height_um, double copper_um, double er) {
    return dielectric_ps_per_mm(microstrip_effective_er(width_um, height_um, copper_um, er));
}

double estimated_fr4_ps_per_mm(bool outer) {
    return 1000.0 * std::sqrt(outer ? kDefaultFr4MicrostripErEff : kDefaultFr4StriplineErEff) / kSpeedOfLightUmPerPs;
}

double estimated_board_thickness_um() { return kEstimatedBoardThicknessUm; }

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

    std::size_t opt_start = 1;
    if (clauses[0].find('=') != std::string::npos || to_lower_ascii(clauses[0]) == "no-series" ||
        to_lower_ascii(clauses[0]) == "no-pairs") {
        opt_start = 0;
    } else {
        split_commas(clauses[0], out.net_patterns);
    }

    for (std::size_t i = opt_start; i < clauses.size(); ++i) {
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
        } else if (key == "max_diff" || key == "max-diff") {
            double um = 0.0, ps = 0.0;
            bool is_t = false;
            if (!parse_length_or_time_value(val, um, ps, is_t)) {
                if (error) *error = "invalid max_diff value '" + val + "'";
                return false;
            }
            if (is_t) out.max_diff_ps = ps;
            else out.max_diff_um = um;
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
        } else if (key == "driver") {
            out.driver_pin = val;
        } else if (key == "receivers" || key == "rx") {
            split_commas(val, out.receiver_pins);
        } else {
            if (error) *error = "unknown length group option '" + key + "'";
            return false;
        }
    }

    if (!out.receiver_pins.empty() && out.driver_pin.empty()) {
        if (error) *error = "length group '" + out.name + "' specifies receivers without a driver";
        return false;
    }
    if (out.net_patterns.empty() && out.diff_pair_names.empty() && out.driver_pin.empty()) {
        if (error) *error = "length group '" + out.name + "' must specify at least one net pattern, pair, or driver";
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

    if (arr->arr.empty()) {
        if (error) *error = "the groups array is empty";
        return false;
    }
    std::vector<LengthMatchGroupSpec> parsed;
    for (std::size_t idx = 0; idx < arr->arr.size(); ++idx) {
        const auto& g = arr->arr[idx];
        if (g.kind != JsonValue::Kind::Object) {
            if (error) *error = "group entry " + std::to_string(idx) + " must be an object";
            return false;
        }
        LengthMatchGroupSpec sp;
        sp.source = LengthGroupSource::JsonConfig;
        sp.name = "group_" + std::to_string(idx);
        auto invalid = [&](const std::string& field) {
            if (error) *error = "invalid '" + field + "' in group " + std::to_string(idx);
            return false;
        };
        for (const auto& [key, v] : g.obj) {
            if (key == "name" || key == "driver") {
                if (v.kind != JsonValue::Kind::String || trim_ws(v.sval).empty()) return invalid(key);
                (key == "name" ? sp.name : sp.driver_pin) = v.sval;
            } else if (key == "nets" || key == "patterns" || key == "diff_pairs" || key == "receivers") {
                if (v.kind != JsonValue::Kind::Array) return invalid(key);
                auto& dst = key == "diff_pairs" ? sp.diff_pair_names :
                            key == "receivers" ? sp.receiver_pins : sp.net_patterns;
                for (const auto& item : v.arr) {
                    if (item.kind != JsonValue::Kind::String || trim_ws(item.sval).empty()) return invalid(key);
                    dst.push_back(item.sval);
                }
            } else if (key == "trace_series_components" || key == "include_diff_pairs") {
                if (v.kind != JsonValue::Kind::Bool) return invalid(key);
                (key == "include_diff_pairs" ? sp.include_diff_pairs : sp.trace_series_components) = v.bval;
            } else {
                const double value = v.nval * (key.ends_with("_mm") ? 1000.0 : 1.0);
                if (v.kind != JsonValue::Kind::Number || value < 0 || !std::isfinite(value)) return invalid(key);
                if (key == "target_mm") sp.target_length_um = value;
                else if (key == "target_ps") sp.target_delay_ps = value;
                else if (key == "tolerance_mm") sp.tolerance_um = value;
                else if (key == "tolerance_ps") sp.tolerance_ps = value;
                else if (key == "max_diff_mm") sp.max_diff_um = value;
                else if (key == "max_diff_ps") sp.max_diff_ps = value;
                else return invalid(key);
            }
        }
        if (!sp.receiver_pins.empty() && sp.driver_pin.empty()) {
            if (error) *error = "group '" + sp.name + "' specifies receivers without a driver";
            return false;
        }
        if (sp.net_patterns.empty() && sp.diff_pair_names.empty() && sp.driver_pin.empty())
            return invalid("nets, patterns, diff_pairs or driver");
        parsed.push_back(std::move(sp));
    }
    out = std::move(parsed);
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
        const int digit = s[i] - '0';
        if (v > (std::numeric_limits<int>::max() - digit) / 10) return false;
        v = v * 10 + digit;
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
    bool has_mem_prefix = sheet_up.find("DDR") != std::string::npos ||
                          sheet_up.find("RAM") != std::string::npos || sheet_up.find("MEMORY") != std::string::npos;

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

    if (!has_mem_prefix) return std::nullopt;

    // Allwinner / SDRAM single-letter 'S' prefix inside a DDR sheet (SDQ0, SDQS0P, SDQM0, SA0, SBA0, SCKP, SRAS, SCAS, SWE).
    std::string s_stripped = sig;
    if (sig.size() >= 3 && sig[0] == 'S' &&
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
    if (core.size() >= 2 && core[0] == 'D' &&
        parse_trailing_int(core, 1, num, end_pos) && end_pos == core.size()) {
        if (num >= 0 && num <= 127) return DdrToken{bus_prefix, "byte_lane", num / 8};
    }

    // 4. Clock pairs: CK, CK0/1, CKP/CKN.
    if (core == "CK" || core == "CKP" || core == "CKN" ||
        (core.rfind("CK", 0) == 0 && parse_trailing_int(core, 2, num, end_pos) &&
         (end_pos == core.size() || (end_pos + 1 == core.size() && (core.back() == 'P' || core.back() == 'N'))))) {
        return DdrToken{bus_prefix, "clock", -1};
    }

    // 5. Address & Command: ADDR*, A0..17 (with mem prefix), CA0..9, BA0..3, BG0..1, RAS, CAS, WE, CMD*, CS*, CKE*, ODT*, ACT, RST/RESET
    if (core.rfind("ADDR", 0) == 0 && parse_trailing_int(core, 4, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core.rfind("CMD", 0) == 0) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core.size() >= 2 && core[0] == 'A' &&
        parse_trailing_int(core, 1, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core.rfind("CA", 0) == 0 &&
        parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if ((core.rfind("BA", 0) == 0 || core.rfind("BG", 0) == 0) &&
        parse_trailing_int(core, 2, num, end_pos) && end_pos == core.size()) {
        return DdrToken{bus_prefix, "addr_cmd", -1};
    }
    if (core == "RAS" || core == "CAS" || core == "WE" || core == "ACT" ||
        core == "CKE" || core == "ODT" || core == "CS" ||
        core == "RST" || core == "RESET" ||
        ((core.rfind("CKE", 0) == 0 || core.rfind("ODT", 0) == 0) &&
         parse_trailing_int(core, 3, num, end_pos) && end_pos == core.size()) ||
        (core.rfind("CS", 0) == 0 &&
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

namespace {

// Use the same layer and via models as the original time match.
XSignalMeasurement measure_timed_run(const KiCadPcb& pcb, const PatternRecord& r,
                                     const XSignalAuditOptions& timing) {
    LengthMatchOptions options;
    options.calibration = timing.calibration;
    options.include_via_barrel = timing.include_via_barrel;
    const auto model = build_board_delay_model(pcb, options);
    const auto stack = StackupDelayModel::build(pcb, model.calibration);
    std::map<std::string, int> layers;
    for (const auto& layer : stack.copper_layers) layers.emplace(layer, int(layers.size()));
    auto chain = trace_net_chain(r.net_name, discover_series_links(pcb), r.trace_series);
    std::vector<std::string> assumptions;
    SeriesChainBreakdown path;
    if (r.driver_path) {
        auto graph = build_branch_copper_graph(pcb, chain, stack, layers, r.trace_series);
        std::size_t start = 0, end = 0;
        if (graph.resolve_pad(r.start_pin, start) != 1 || graph.resolve_pad(r.end_pin, end) != 1)
            throw std::invalid_argument("The timing path has an unknown pin.");
        const auto tree = build_driver_tree(graph, start);
        if (tree.has_loop || tree.parent_node[end] == std::numeric_limits<std::size_t>::max())
            throw std::invalid_argument("The timing path is open or has a loop.");
        std::vector<std::size_t> edges;
        for (auto i = end; i != start; i = tree.parent_node[i]) edges.push_back(tree.parent_edge[i]);
        std::reverse(edges.begin(), edges.end());
        path = measure_driver_to_receiver_path(graph, start, end, edges, stack, options, assumptions);
    } else {
        path = measure_chain(pcb, chain, model, stack, layers, options, assumptions);
    }
    XSignalMeasurement m;
    m.timing_binding = chain_identity(path);
    m.delay_inputs = chain_inputs(path);
    m.start_pin = path.start_pin;
    m.end_pin = path.end_pin;
    m.connected = !path.start_pin.empty();
    m.net_names = path.net_names;
    for (const auto& ref : path.series_components) m.series_components.emplace_back().ref = ref;
    m.copper_length_mm = path.copper_length_um / 1000;
    m.copper_delay_ps = path.copper_delay_ps;
    m.via_barrel_length_mm = path.via_barrel_length_um / 1000;
    m.via_barrel_delay_ps = path.via_barrel_delay_ps;
    m.start_package = path.start_package;
    m.end_package = path.end_package;
    m.start_package_delay_ps = path.start_package.ps.value_or(0);
    m.end_package_delay_ps = path.end_package.ps.value_or(0);
    m.delays_declared = path.start_package.declared() && path.end_package.declared() && path.series_components.empty();
    m.die_length_mm = path.die_length_um / 1000;
    m.total_length_mm = path.total_length_um / 1000;
    m.total_delay_ps = path.total_delay_ps;
    m.delay_model = model.overall_status;
    m.delay_margin_ps = r.tolerance_ps - std::abs(m.total_delay_ps - r.target_ps);
    if (m.start_package.source != "invalid" && m.end_package.source != "invalid")
        m.status = *m.delay_margin_ps >= -1e-6 ? "pass" : "fail";
    return m;
}

bool refresh_patterns(const KiCadPcb& pcb, std::vector<PatternRecord>& records, const XSignalAuditOptions& timing,
                      const XSignalConfig& config = {}) {
    const auto report = audit_xsignals(pcb, config.xsignals, config.groups, timing);
    bool pass = report.status == "not_run" || report.status == "pass";
    const auto key = timing_identity(timing);
    for (auto& r : records) {
        if (!r.start_pin.empty()) {
            r.measured_path = measure_timed_run(pcb, r, timing);
        } else if (!r.xsignal_name.empty()) {
            const auto it = std::ranges::find(report.xsignals, r.xsignal_name, &XSignalMeasurement::name);
            if (it == report.xsignals.end()) throw std::invalid_argument("Missing length pattern path.");
            r.measured_path = *it;
        } else {
            continue;
        }
        auto& path = *r.measured_path;
        if (r.timing_model != key || (!r.timing_binding.empty() && r.timing_binding != path.timing_binding) ||
            std::ranges::find(path.net_names, r.net_name) == path.net_names.end())
            throw std::invalid_argument("Missing or stale length pattern timing binding.");
        r.delay_inputs_changed = r.delay_inputs != path.delay_inputs;
        r.delay_inputs = path.delay_inputs;
        r.timing_binding = path.timing_binding;
        if (report.status == "unassessed") path.status = "unassessed";
        if (path.status != "pass") pass = false;
    }
    return pass;
}

}  // namespace

std::vector<LengthPattern> read_length_patterns(const KiCadPcb& pcb, const XSignalAuditOptions& timing) {
    SegmentIndex segments;
    auto records = checked_patterns(pcb, segments);
    if (!records.empty()) refresh_patterns(pcb, records, timing);
    return {records.begin(), records.end()};
}

GuiCommand preview_length_pattern(const GuiSnapshot& source, std::string_view id,
                                  const LengthPatternEdit& edit, const XSignalAuditOptions& timing) {
    if (!source.design) throw std::invalid_argument("Open a board first.");
    const auto& design = *source.design;
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    SegmentIndex segments;
    auto records = checked_patterns(pcb, segments);
    auto it = std::find_if(records.begin(), records.end(), [&](const auto& r) { return r.id == id; });
    if (it == records.end() || it->paired)
        throw std::invalid_argument("Unknown or unsupported length pattern " + std::string(id));
    refresh_patterns(pcb, records, timing);
    auto& r = *it;
    r.begin_um = edit.begin_um.value_or(r.begin_um);
    r.end_um = edit.end_um.value_or(r.end_um);
    r.amplitude_um = edit.amplitude_um.value_or(r.amplitude_um);
    const auto gp = regenerate(r);

    KiCadDesignRules rules;
    if (design.project) rules = parse_kicad_project_rules(*design.project);
    if (design.rules) rules.custom_rules = parse_kicad_dru_rules(*design.rules, &rules.warnings);
    MatchBoardContext ctx(pcb, &rules, true);
    const int layer = ctx.layer_index(r.layer);
    if (layer < 0) throw std::invalid_argument("Missing length pattern layer.");
    auto clr = resolve_clearance_for_net(&rules, r.net_name, r.static_margin_um, r.routed_margin_um, true);
    clr.clearance_um = std::max(clr.clearance_um, r.clearance_um);

    GuiCommand command;
    command.base_revision = source.revision;
    const auto& group = pcb.root.items.at(r.group_index);
    const auto& name = group.items[1];
    auto updated_group = design.board.substr(group.byte_start, group.byte_end - group.byte_start);
    updated_group.replace(name.byte_start - group.byte_start, name.byte_end - name.byte_start,
                          quote_kicad_string(pattern_name(r)));
    command.edits.replace_top_level_raw.emplace_back(r.group_index, std::move(updated_group));
    const double radius = r.width_um * 0.5;
    for (std::size_t i = 0; i < r.member_uuids.size(); ++i) {
        const auto& s = *segments.at(r.member_uuids[i]);
        ctx.deactivate_segment(s.top_level_index);
        if (ctx.interior_contact(layer, s.start_um, s.end_um, radius, r.net_name))
            throw std::invalid_argument("A junction depends on the length pattern.");
        // Replace the coordinates only. Keep locks, UUIDs and other fields.
        const auto& item = pcb.root.items.at(s.top_level_index);
        auto raw = design.board.substr(item.byte_start, item.byte_end - item.byte_start);
        std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> changes;
        auto move = [&](const char* key, Vec2 point) {
            const auto fields = item.find_all(key);
            if (fields.size() != 1 || fields.front()->size() != 3)
                throw std::invalid_argument("Invalid length pattern coordinates.");
            const auto& field = *fields.front();
            std::ostringstream os;
            os.imbue(std::locale::classic());
            os << std::fixed << std::setprecision(6) << point.x / 1000 << ' ' << point.y / 1000;
            changes.emplace(field.items[1].byte_start - item.byte_start,
                            std::make_pair(field.items[2].byte_end - field.items[1].byte_start, os.str()));
        };
        if (!pts_near(s.start_um, gp.full_pts[i], 0.0008)) move("start", gp.full_pts[i]);
        if (!pts_near(s.end_um, gp.full_pts[i + 1], 0.0008)) move("end", gp.full_pts[i + 1]);
        for (const auto& [pos, change] : changes) raw.replace(pos, change.first, change.second);
        if (!changes.empty()) command.edits.replace_top_level_raw.emplace_back(s.top_level_index, std::move(raw));
    }
    if (command.edits.replace_top_level_raw.size() == 1) throw std::invalid_argument("The pattern did not move.");

    // Measure the serialized coordinates. Check the same copper that Accept will use.
    const auto after = read_kicad_pcb(pcb.write_with_edits(command.edits), UnknownBoardToken::Preserve);
    SegmentIndex updated;
    auto edited = checked_patterns(after, updated);
    double measured = 0;
    std::vector<Vec2> points;
    for (const auto& uuid : r.member_uuids) {
        const auto& s = *updated.at(uuid);
        if (!ctx.segment_clear(layer, s.start_um, s.end_um, radius, r.net_name, "", 0, clr, r.keepouts, false))
            throw std::invalid_argument("Length pattern violates clearance.");
        if (points.empty()) points.push_back(s.start_um);
        points.push_back(s.end_um);
        measured += s.length_um();
    }
    if (std::abs(measured - r.target_um) > r.tolerance_um + 1e-6)
        throw std::invalid_argument("Length pattern is outside the target tolerance.");
    if (!ctx.polyline_self_clear(layer, points, r.width_um, r.net_name, 0, r.base_start_um, r.base_end_um,
                                 r.gap_um, clr.clearance_um, gp.meander_first_seg, gp.meander_last_seg, 0, true) ||
        !ctx.movable_fills.cut_by(r.layer, points, radius, r.net_name, clr.clearance_um).empty())
        throw std::invalid_argument("Length pattern violates the gap or cuts a zone.");
    if (auto broken = find_broken_connectivity_pair(extract_connectivity_partition(pcb),
                                                    extract_connectivity_partition(after)))
        throw std::invalid_argument("The edit disconnects " + *broken);
    if (!refresh_patterns(after, edited, timing))
        throw std::invalid_argument("The edit violates the signal path timing or skew budget.");
    return command;
}

LengthMatchResult match_board_lengths(const KiCadPcb& original, const KiCadDesignRules* rules,
                                      const LengthMatchOptions& options_in) {
    KiCadPcb pcb = original;
    LengthMatchOptions options = options_in;
    apply_kicad_pro_tuning_defaults(options.kicad_pro_json, options);

    LengthMatchResult res;
    res.mode = options.mode;
    res.tuned_pcb_text = pcb.serialize();
    auto refuse_profile = [&](const std::string& error) {
        LengthMatchResult failed;
        failed.mode = options.mode;
        failed.ok = failed.all_matched = false;
        failed.tuned_pcb_text = original.serialize();
        failed.warnings.push_back(error);
        return failed;
    };
    if (auto error = detail::profile_error(pcb, options.xsignal_profiles, rules); !error.empty())
        return refuse_profile(error);

    // 1. Build per-layer propagation delay model.
    const BoardDelayModel delay_model = build_board_delay_model(pcb, options);
    res.delay_model_status = delay_model.overall_status;
    res.layer_models = delay_model.layers;
    res.model_assumptions = delay_model.assumptions;
    for (const auto& [scope, rate] : options.xsignal_profiles)
        if (rate.binding) res.model_assumptions.push_back("Stackup profile on " + scope.first + " / " +
                                                         scope.second + " overrides the layer delay.");

    // 1b. First-class xSignal tuning dispatch when xsignal_config is supplied and no legacy groups are requested.
    if (options.xsignal_config && !options.xsignal_config->empty() && options.groups.empty()) {
        XSignalTuneOptions xopt;
        xopt.profiles = options.xsignal_profiles;
        xopt.persist_xsignal_properties = options.persist_xsignal_properties;
        xopt.time_matching = (options.mode == LengthMatchMode::Time);
        xopt.include_via_barrel = options.include_via_barrel;
        xopt.lock_tuned_segments = options.lock_tuned_segments;
        xopt.record_protected_metadata = options.record_protected_metadata;
        xopt.respect_protected = options.respect_protected;
        xopt.use_kicad_default_floors = options.use_kicad_default_floors;
        xopt.default_tolerance_mm = options.default_tolerance_um / 1000.0;
        xopt.default_tolerance_ps = options.default_tolerance_ps;
        xopt.static_margin_um = options.static_margin_um;
        xopt.routed_margin_um = options.routed_margin_um;
        xopt.min_spacing_factor = options.min_spacing_factor;
        xopt.max_amplitude_um = options.max_amplitude_um;
        xopt.min_amplitude_um = options.min_amplitude_um;
        xopt.lead_margin_um = options.lead_margin_um;
        xopt.calibration = options.calibration;
        xopt.extra_keepout_boxes_um = options.extra_keepout_boxes_um;
        const XSignalTuneResult xr = tune_xsignals(pcb, *options.xsignal_config, rules, xopt);
        res.ok = xr.ok;
        res.all_matched = xr.all_matched;
        res.modified = xr.modified;
        res.edits = xr.edits;
        res.tuned_pcb_text = xr.tuned_pcb_text;
        res.protected_nets = xr.tuned_nets;
        res.warnings.insert(res.warnings.end(), xr.warnings.begin(), xr.warnings.end());

        std::map<std::string, const XSignalMeasurement*> before_by_name;
        for (const auto& m : xr.before_audit.xsignals) before_by_name[m.name] = &m;

        LengthMatchGroupReport gr;
        gr.name = "xsignals";
        gr.source = LengthGroupSource::Explicit;
        gr.mode = options.mode;
        gr.tolerance_um = options.default_tolerance_um;
        gr.tolerance_ps = options.default_tolerance_ps;
        gr.all_matched = xr.all_matched;
        gr.total_meanders = xr.total_meanders;
        double max_ach_um = 0.0;
        double max_ach_ps = 0.0;
        for (const auto& m : xr.after_audit.xsignals) {
            LengthMatchMemberReport mr;
            mr.name = m.name;
            mr.kind = LengthMatchMemberKind::PinPair;
            mr.driver_pin = m.start_pin;
            mr.receiver_pin = m.end_pin;
            mr.chain.net_names = m.net_names;
            for (const auto& part : m.series_components) mr.chain.series_components.push_back(part.ref);
            for (const auto& segment : m.net_segments)
                mr.chain.layer_contributions.push_back({segment.layer, segment.length_mm * 1000.0, segment.delay_ps});
            mr.chain.copper_length_um = m.copper_length_mm * 1000.0;
            mr.chain.copper_delay_ps = m.copper_delay_ps;
            mr.chain.via_count = static_cast<int>(m.vias.size());
            mr.chain.via_barrel_length_um = m.via_barrel_length_mm * 1000.0;
            mr.chain.via_barrel_delay_ps = m.via_barrel_delay_ps;
            mr.chain.die_length_um = m.die_length_mm * 1000.0;
            mr.chain.die_delay_ps = m.start_package_delay_ps + m.end_package_delay_ps;
            mr.chain.start_package = m.start_package;
            mr.chain.end_package = m.end_package;
            mr.chain.series_delays = m.series_components;
            mr.chain.series_delay_ps = m.series_delay_ps;
            mr.chain.delay_margin_ps = m.delay_margin_ps;
            mr.chain.die_delay_source = m.start_package.source == m.end_package.source ? m.start_package.source : "mixed";
            mr.chain.total_length_um = m.total_length_mm * 1000.0;
            mr.chain.total_delay_ps = m.total_delay_ps;
            mr.notes = m.notes;
            if (auto it = before_by_name.find(m.name); it != before_by_name.end()) {
                mr.initial_length_um = it->second->total_length_mm * 1000.0;
                mr.initial_delay_ps = it->second->total_delay_ps;
            }
            mr.achieved_length_um = m.total_length_mm * 1000.0;
            mr.achieved_delay_ps = m.total_delay_ps;
            max_ach_um = std::max(max_ach_um, mr.achieved_length_um);
            max_ach_ps = std::max(max_ach_ps, mr.achieved_delay_ps);
            mr.status = (m.status == "pass") ? "matched" : (m.connected ? "shortfall" : "unrouted");
            gr.members.push_back(std::move(mr));
        }
        gr.target_length_um = max_ach_um;
        gr.target_delay_ps = max_ach_ps;
        if (!xr.after_audit.groups.empty()) {
            gr.achieved_spread_um = xr.after_audit.groups.front().spread_length_mm * 1000.0;
            gr.achieved_spread_ps = xr.after_audit.groups.front().spread_delay_ps;
        }
        // This report collects independent paths. Never widen a requested tolerance to fit the result.
        gr.notes = xr.notes;
        for (const auto& finding : xr.after_audit.findings) gr.notes.push_back(finding.message);
        res.groups.push_back(std::move(gr));
        return res;
    }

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
    const auto all_pairs = discover_all_diff_pairs(pcb);
    auto series_links = discover_series_links(pcb);
    std::erase_if(series_links, [&](const SeriesLink& link) {
        for (const auto& pair : all_pairs) {
            if ((pair.net_p == link.net_a && pair.net_n == link.net_b) ||
                (pair.net_n == link.net_a && pair.net_p == link.net_b)) return true;
        }
        return false;
    });
    std::vector<ProtectedLengthNetMetadata> protected_meta =
        read_protected_nets_from_pcb(pcb, &res.warnings);
    std::set<std::string> protected_uuids;
    std::set<std::string> existing_protected_nets;
    for (const auto& pm : protected_meta)
        for (const auto& u : pm.locked_segment_uuids) protected_uuids.insert(u);

    for (const auto& seg : pcb.segments)
        if (seg.locked || protected_uuids.count(seg.uuid)) existing_protected_nets.insert(seg.net_name);

    // 4. Build live mutable obstacle context.
    MatchBoardContext ctx(pcb, rules, options.use_kicad_default_floors);
    res.warnings.insert(res.warnings.end(), ctx.outline_notes.begin(), ctx.outline_notes.end());
    std::set<std::size_t> replaced_top_indices;
    const auto owned = owned_tracks(pcb);
    const StackupDelayModel pin_delay_model = StackupDelayModel::build(pcb, delay_model.calibration);

    auto time_mode = [&](const LengthMatchGroupSpec& gs) {
        return options.mode == LengthMatchMode::Time || (!gs.driver_pin.empty() && gs.max_diff_ps && !gs.max_diff_um);
    };
    for (const auto& gs : effective_groups) {
        const bool time = time_mode(gs);
        if (time ? (gs.target_length_um || gs.tolerance_um || gs.max_diff_um)
                 : (gs.target_delay_ps || gs.tolerance_ps || gs.max_diff_ps)) {
            res.ok = res.all_matched = false;
            res.warnings.push_back("The units of group '" + gs.name + "' do not agree with the selected mode.");
            return res;
        }
    }

    // Keep original indices for the edit set. New pieces are obstacles and path
    // edges for the next group, but cannot replace an original segment again.
    std::size_t applied = 0;
    std::set<std::string> matched_paths;
    for (const auto& gs : effective_groups) {
        if (applied < res.edits.add_segments.size()) {
            std::erase_if(pcb.segments, [&](const auto& seg) { return replaced_top_indices.count(seg.top_level_index); });
            for (const auto& seg : res.edits.add_segments) {
                auto& added = pcb.segments.emplace_back(seg);
                added.top_level_index = original.root.size() + pcb.segments.size();
                replaced_top_indices.insert(added.top_level_index);
                if (added.locked) existing_protected_nets.insert(added.net_name);
            }
            applied = res.edits.add_segments.size();
            ctx = MatchBoardContext(pcb, rules, options.use_kicad_default_floors);
        }
        // Measure shared copper again, but do not invalidate a target that an
        // earlier group met. This reservation does not put a lock on the board.
        auto unavailable = replaced_top_indices;
        unavailable.insert(owned.begin(), owned.end());
        for (const auto& seg : pcb.segments)
            if (matched_paths.count(seg.net_name)) unavailable.insert(seg.top_level_index);
        LengthMatchGroupReport gr;
        gr.name = gs.name;
        gr.source = gs.source;
        gr.mode = time_mode(gs) ? LengthMatchMode::Time : LengthMatchMode::Length;
        gr.tolerance_um = gs.max_diff_um.value_or(gs.tolerance_um.value_or(options.default_tolerance_um));
        gr.tolerance_ps = gs.max_diff_ps.value_or(gs.tolerance_ps.value_or(options.default_tolerance_ps));

        auto protect = [&](LengthMatchMemberReport& member) {
            ProtectedLengthNetMetadata entry;
            entry.group_name = gs.name;
            entry.member_name = member.name;
            for (const auto& run : member.meander_runs) {
                if (run.locked_segment_uuids.empty()) continue;
                push_unique(entry.nets, run.net_name);
                entry.locked_segment_uuids.insert(entry.locked_segment_uuids.end(),
                                                 run.locked_segment_uuids.begin(), run.locked_segment_uuids.end());
            }
            auto report = [&](const SeriesChainBreakdown& chain) {
                for (const auto& net : chain.net_names) {
                    if (member.status != "shortfall") matched_paths.insert(net);
                    if (!existing_protected_nets.count(net) &&
                        std::find(entry.nets.begin(), entry.nets.end(), net) == entry.nets.end()) continue;
                    if (member.status == "untouched") member.status = "protected";
                    push_unique(member.protected_nets, net);
                    push_unique(gr.protected_nets, net);
                    push_unique(res.protected_nets, net);
                }
            };
            report(member.chain);
            if (member.leg_p) report(*member.leg_p);
            if (member.leg_n) report(*member.leg_n);
            if (!entry.nets.empty()) protected_meta.push_back(std::move(entry));
        };

        // 5a. Driver-to-receiver branch matching (plan item 366).
        if (!gs.driver_pin.empty()) {
            gr.driver_pin = gs.driver_pin;
            if (gr.mode == LengthMatchMode::Time && pin_delay_model.used_fallback && !delay_model.calibration) {
                push_unique(res.warnings,
                            "Missing, incomplete or mismatched stackup. Using estimated FR4 and a 1.6 mm board with "
                            "equal layer spacing.");
            }

            // Collect candidate seed chains for this driver group.
            struct DriverChainTask {
                NetChainSpec chain;
                BranchCopperGraph graph;
                std::size_t driver_node = std::numeric_limits<std::size_t>::max();
                std::string driver_pin_id;
                BranchPathTree tree;
                std::vector<std::size_t> edge_use_count;
            };
            std::vector<DriverChainTask> tasks;

            auto add_chain_task = [&](const std::string& seed_net, const std::string& driver_spec,
                                      std::set<std::string>& seen_chain_nets) -> bool {
                NetChainSpec ch = trace_net_chain(seed_net, series_links, gs.trace_series_components);
                for (const auto& cn : ch.net_names) {
                    if (seen_chain_nets.count(cn)) return false;
                }
                for (const auto& cn : ch.net_names) seen_chain_nets.insert(cn);

                DriverChainTask task;
                task.chain = std::move(ch);
                task.graph = build_branch_copper_graph(pcb, task.chain, pin_delay_model, ctx.layer_to_idx,
                                                       gs.trace_series_components);
                std::size_t dnode = 0;
                const int dmatch = task.graph.resolve_pad(driver_spec, dnode);
                if (dmatch == 0) {
                    gr.notes.push_back("driver pin '" + driver_spec + "' not found on net chain '" + seed_net + "'");
                    gr.all_matched = false;
                    return false;
                }
                if (dmatch > 1) {
                    gr.notes.push_back("driver pin '" + driver_spec + "' is ambiguous on net chain '" + seed_net + "'");
                    gr.all_matched = false;
                    return false;
                }
                task.driver_node = dnode;
                task.driver_pin_id = task.graph.pads[dnode].pin_id;
                task.tree = build_driver_tree(task.graph, dnode);
                task.edge_use_count.assign(task.graph.edges.size(), 0);
                tasks.push_back(std::move(task));
                return true;
            };

            std::set<std::string> seen_chain_nets;
            if (!gs.net_patterns.empty()) {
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
                for (const auto& n : matched_nets) {
                    if (seen_chain_nets.count(n)) continue;
                    add_chain_task(n, gs.driver_pin, seen_chain_nets);
                }
            } else {
                // Find the net(s) belonging to driver_pin directly on the board.
                std::vector<std::string> driver_nets;
                for (const auto& fp : pcb.footprints) {
                    for (const auto& pad : fp.pads) {
                        if (pad.net_name.empty()) continue;
                        if (kicad_pin_id(pad) == gs.driver_pin || fp.reference == gs.driver_pin) {
                            push_unique(driver_nets, pad.net_name);
                        }
                    }
                }
                std::sort(driver_nets.begin(), driver_nets.end());
                if (driver_nets.empty()) {
                    gr.notes.push_back("driver pin '" + gs.driver_pin + "' not found on board");
                    gr.all_matched = false;
                }
                for (const auto& n : driver_nets) {
                    if (seen_chain_nets.count(n)) continue;
                    add_chain_task(n, gs.driver_pin, seen_chain_nets);
                }
            }

            struct PinPairMember {
                std::size_t task_idx = 0;
                std::size_t receiver_node = std::numeric_limits<std::size_t>::max();
                std::string driver_pin_id;
                std::string receiver_pin_id;
                std::string name;
                bool reachable = false;
                bool has_loop = false;
                std::string error_note;
                std::vector<std::size_t> edge_path;
                SeriesChainBreakdown br;
                double initial_len_um = 0.0;
                double initial_delay_ps = 0.0;
            };
            std::vector<PinPairMember> pin_members;

            constexpr std::size_t kNoNode = std::numeric_limits<std::size_t>::max();
            for (std::size_t ti = 0; ti < tasks.size(); ++ti) {
                auto& task = tasks[ti];
                std::vector<std::pair<std::string, std::size_t>> rx_targets;
                if (gs.receiver_pins.empty()) {
                    for (std::size_t pi = 0; pi < task.graph.pads.size(); ++pi) {
                        if (pi == task.driver_node) continue;
                        if (task.chain.series_component_set.count(task.graph.pads[pi].pad->footprint_ref)) continue;
                        rx_targets.emplace_back(task.graph.pads[pi].pin_id, pi);
                    }
                } else {
                    for (const auto& rspec : gs.receiver_pins) {
                        std::size_t rnode = kNoNode;
                        const int rmatch = task.graph.resolve_pad(rspec, rnode);
                        if (rmatch == 0) {
                            PinPairMember pm;
                            pm.task_idx = ti;
                            pm.driver_pin_id = task.driver_pin_id;
                            pm.receiver_pin_id = rspec;
                            pm.name = task.driver_pin_id + "->" + rspec;
                            pm.error_note = "receiver pin '" + rspec + "' not found on driver net chain";
                            pin_members.push_back(std::move(pm));
                            continue;
                        }
                        if (rmatch > 1) {
                            PinPairMember pm;
                            pm.task_idx = ti;
                            pm.driver_pin_id = task.driver_pin_id;
                            pm.receiver_pin_id = rspec;
                            pm.name = task.driver_pin_id + "->" + rspec;
                            pm.error_note = "receiver pin '" + rspec + "' is ambiguous on driver net chain";
                            pin_members.push_back(std::move(pm));
                            continue;
                        }
                        if (rnode == task.driver_node) {
                            PinPairMember pm;
                            pm.task_idx = ti;
                            pm.driver_pin_id = task.driver_pin_id;
                            pm.receiver_pin_id = task.graph.pads[rnode].pin_id;
                            pm.name = task.driver_pin_id + "->" + pm.receiver_pin_id;
                            pm.error_note = "receiver pin matches driver pin";
                            pin_members.push_back(std::move(pm));
                            continue;
                        }
                        rx_targets.emplace_back(task.graph.pads[rnode].pin_id, rnode);
                    }
                }

                // Deduplicate receiver targets deterministically.
                std::set<std::size_t> seen_rx;
                for (const auto& [rpin, rnode] : rx_targets) {
                    if (!seen_rx.insert(rnode).second) continue;
                    PinPairMember pm;
                    pm.task_idx = ti;
                    pm.receiver_node = rnode;
                    pm.driver_pin_id = task.driver_pin_id;
                    pm.receiver_pin_id = rpin;
                    pm.name = task.driver_pin_id + "->" + rpin;

                    if (task.tree.has_loop) {
                        pm.has_loop = true;
                        pm.error_note = "ambiguous path: copper loop";
                        pin_members.push_back(std::move(pm));
                        continue;
                    }
                    if (task.tree.parent_node[rnode] == kNoNode) {
                        pm.error_note = "no copper path from " + task.driver_pin_id + " to " + rpin;
                        pin_members.push_back(std::move(pm));
                        continue;
                    }

                    // Reconstruct unique path edges from driver_node to rnode.
                    std::vector<std::size_t> rev_edges;
                    for (std::size_t cur = rnode; cur != task.driver_node; cur = task.tree.parent_node[cur]) {
                        rev_edges.push_back(task.tree.parent_edge[cur]);
                    }
                    std::reverse(rev_edges.begin(), rev_edges.end());
                    for (std::size_t eid : rev_edges) ++task.edge_use_count[eid];

                    pm.reachable = true;
                    pm.edge_path = std::move(rev_edges);
                    pm.br = measure_driver_to_receiver_path(task.graph, task.driver_node, rnode, pm.edge_path,
                                                            pin_delay_model, options, res.model_assumptions);
                    pm.initial_len_um = pm.br.total_length_um;
                    pm.initial_delay_ps = pm.br.total_delay_ps;
                    pin_members.push_back(std::move(pm));
                }
            }

            if (pin_members.empty()) {
                gr.notes.push_back("no receiver pins resolved for driver '" + gs.driver_pin + "'");
                gr.all_matched = false;
                res.all_matched = false;
                res.groups.push_back(std::move(gr));
                continue;
            }

            // Prepare segment piece representation in live obstacle context.
            for (auto& task : tasks) {
                prepare_chain_pieces_in_ctx(task.graph, ctx, unavailable);
            }

            double max_len_um = 0.0;
            double max_delay_ps = 0.0;
            bool any_reachable = false;
            for (const auto& pm : pin_members) {
                if (!pm.reachable) continue;
                any_reachable = true;
                max_len_um = std::max(max_len_um, pm.initial_len_um);
                max_delay_ps = std::max(max_delay_ps, pm.initial_delay_ps);
            }
            gr.target_length_um = gs.target_length_um.value_or(max_len_um);
            gr.target_delay_ps = gs.target_delay_ps.value_or(max_delay_ps);

            // Track the shortest untouched member so tuned branches never overshoot past max_diff.
            double min_untouched_um = gr.target_length_um;
            double min_untouched_ps = gr.target_delay_ps;
            for (const auto& pm : pin_members) {
                if (!pm.reachable) continue;
                const double def_um = std::max(0.0, gr.target_length_um - pm.initial_len_um);
                const double def_ps = std::max(0.0, gr.target_delay_ps - pm.initial_delay_ps);
                const bool within = (gr.mode == LengthMatchMode::Time)
                                        ? (def_ps <= gr.tolerance_ps + 1e-6 &&
                                           pm.initial_delay_ps <= gr.target_delay_ps + gr.tolerance_ps + 1e-6)
                                        : (def_um <= gr.tolerance_um + 1e-3 &&
                                           pm.initial_len_um <= gr.target_length_um + gr.tolerance_um + 1e-3);
                if (within) {
                    min_untouched_um = std::min(min_untouched_um, pm.initial_len_um);
                    min_untouched_ps = std::min(min_untouched_ps, pm.initial_delay_ps);
                }
            }

            std::vector<std::size_t> tune_order(pin_members.size());
            for (std::size_t i = 0; i < pin_members.size(); ++i) tune_order[i] = i;
            std::stable_sort(tune_order.begin(), tune_order.end(), [&](std::size_t a, std::size_t b) {
                const double da = (gr.mode == LengthMatchMode::Time)
                                      ? (gr.target_delay_ps - pin_members[a].initial_delay_ps)
                                      : (gr.target_length_um - pin_members[a].initial_len_um);
                const double db = (gr.mode == LengthMatchMode::Time)
                                      ? (gr.target_delay_ps - pin_members[b].initial_delay_ps)
                                      : (gr.target_length_um - pin_members[b].initial_len_um);
                if (da != db) return da > db;
                return pin_members[a].name < pin_members[b].name;
            });

            std::vector<LengthMatchMemberReport> member_reports(pin_members.size());
            for (std::size_t mi : tune_order) {
                const PinPairMember& pm = pin_members[mi];
                LengthMatchMemberReport mr;
                mr.name = pm.name;
                mr.kind = LengthMatchMemberKind::PinPair;
                mr.driver_pin = pm.driver_pin_id;
                mr.receiver_pin = pm.receiver_pin_id;
                mr.chain = pm.br;
                mr.initial_length_um = pm.initial_len_um;
                mr.achieved_length_um = pm.initial_len_um;
                mr.initial_delay_ps = pm.initial_delay_ps;
                mr.achieved_delay_ps = pm.initial_delay_ps;

                if (!pm.reachable) {
                    mr.status = pm.has_loop ? "shortfall" : "unrouted";
                    mr.notes.push_back(pm.error_note);
                    mr.shortfall_um = any_reachable ? std::max(0.0, gr.target_length_um - pm.initial_len_um) : 0.0;
                    mr.shortfall_ps = any_reachable ? std::max(0.0, gr.target_delay_ps - pm.initial_delay_ps) : 0.0;
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, mr.shortfall_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, mr.shortfall_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                // Explicit target shorter than existing branch cannot be reached by adding length.
                const bool exceeds_target =
                    (gr.mode == LengthMatchMode::Time)
                        ? (pm.initial_delay_ps > gr.target_delay_ps + gr.tolerance_ps + 1e-6)
                        : (pm.initial_len_um > gr.target_length_um + gr.tolerance_um + 1e-3);
                if (exceeds_target) {
                    mr.status = "shortfall";
                    mr.shortfall_um = std::max(0.0, pm.initial_len_um - gr.target_length_um);
                    mr.shortfall_ps = std::max(0.0, pm.initial_delay_ps - gr.target_delay_ps);
                    mr.notes.push_back("branch already exceeds target; cannot shorten");
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, mr.shortfall_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, mr.shortfall_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                const double def_um = std::max(0.0, gr.target_length_um - pm.initial_len_um);
                const double def_ps = std::max(0.0, gr.target_delay_ps - pm.initial_delay_ps);
                const bool already_ok = (gr.mode == LengthMatchMode::Time)
                                            ? (def_ps <= gr.tolerance_ps + 1e-6)
                                            : (def_um <= gr.tolerance_um + 1e-3);
                if (already_ok) {
                    mr.status = "untouched";
                    protect(mr);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                // Collect strictly exclusive edges for this receiver (use_count == 1).
                auto& task = tasks[pm.task_idx];
                std::vector<std::size_t> exclusive_edges;
                for (std::size_t eid : pm.edge_path) {
                    if (task.edge_use_count[eid] == 1 && task.graph.edges[eid].tunable) {
                        exclusive_edges.push_back(eid);
                    }
                }

                if (exclusive_edges.empty()) {
                    mr.status = "shortfall";
                    mr.shortfall_um = def_um;
                    mr.shortfall_ps = def_ps;
                    mr.notes.push_back("no exclusive branch segments available to tune without changing other branches");
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, def_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, def_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                // Cap overshoot so tuning this branch never widens group spread beyond tolerance.
                double max_over_um = 50.0;
                if (gr.mode == LengthMatchMode::Time) {
                    const double slack_ps = std::max(0.0, gr.tolerance_ps - (gr.target_delay_ps - min_untouched_ps));
                    max_over_um = std::max(5.0, slack_ps / 0.008);
                } else {
                    const double slack_um = std::max(0.0, gr.tolerance_um - (gr.target_length_um - min_untouched_um));
                    max_over_um = std::max(5.0, slack_um);
                }

                LegTuneOutcome outcome = tune_branch_exclusive_deficit(
                    task.graph, exclusive_edges, def_um, def_ps, gr.mode, gr.tolerance_um, gr.tolerance_ps,
                    max_over_um, pin_delay_model, rules, ctx, unavailable, protected_uuids, options,
                    gs.name, mr.name, pm.br, gr.target_delay_ps);

                for (const auto& r : outcome.runs) {
                    bool found_layer = false;
                    for (auto& lc : mr.chain.layer_contributions) {
                        if (lc.layer == r.layer) {
                            lc.length_um += r.added_length_um;
                            lc.delay_ps += r.added_delay_ps;
                            found_layer = true;
                            break;
                        }
                    }
                    if (!found_layer) mr.chain.layer_contributions.push_back({r.layer, r.added_length_um, r.added_delay_ps});
                }
                mr.achieved_length_um = pm.initial_len_um + outcome.added_length_um;
                mr.achieved_delay_ps = pm.initial_delay_ps + outcome.added_delay_ps;
                mr.chain.copper_length_um += outcome.added_length_um;
                mr.chain.copper_delay_ps += outcome.added_delay_ps;
                mr.chain.total_length_um += outcome.added_length_um;
                mr.chain.total_delay_ps += outcome.added_delay_ps;
                mr.meander_runs = std::move(outcome.runs);
                for (const auto& fill : outcome.entered_fills) mr.notes.push_back(MovableFills::refill_note(fill));
                mr.meander_count = static_cast<int>(mr.meander_runs.size());
                gr.total_meanders += mr.meander_count;
                if (mr.meander_count > 0) res.modified = true;

                const double rem_um = std::abs(gr.target_length_um - mr.achieved_length_um);
                const double rem_ps = std::abs(gr.target_delay_ps - mr.achieved_delay_ps);
                const bool ok_now = (gr.mode == LengthMatchMode::Time)
                                        ? (rem_ps <= gr.tolerance_ps + 1e-6 &&
                                           mr.achieved_delay_ps <= gr.target_delay_ps + gr.tolerance_ps + 1e-6)
                                        : (rem_um <= gr.tolerance_um + 1e-3 &&
                                           mr.achieved_length_um <= gr.target_length_um + gr.tolerance_um + 1e-3);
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
                    mr.notes.push_back("physical room exhausted on exclusive branch without violating DRC; kept best DRC-clean tune");
                }

                protect(mr);
                member_reports[mi] = std::move(mr);
            }

            // Emit edits for any original segment whose exclusive piece(s) were tuned.
            for (const auto& task : tasks) {
                commit_chain_piece_edits(task.graph, res.edits, replaced_top_indices, gs.name);
            }

            // Compute final receiver spread across all reachable members.
            double min_ach_um = std::numeric_limits<double>::infinity();
            double max_ach_um = 0.0;
            double min_ach_ps = std::numeric_limits<double>::infinity();
            double max_ach_ps = 0.0;
            int reachable_count = 0;
            for (std::size_t mi = 0; mi < pin_members.size(); ++mi) {
                if (!pin_members[mi].reachable) continue;
                ++reachable_count;
                min_ach_um = std::min(min_ach_um, member_reports[mi].achieved_length_um);
                max_ach_um = std::max(max_ach_um, member_reports[mi].achieved_length_um);
                min_ach_ps = std::min(min_ach_ps, member_reports[mi].achieved_delay_ps);
                max_ach_ps = std::max(max_ach_ps, member_reports[mi].achieved_delay_ps);
            }
            if (reachable_count >= 2) {
                gr.achieved_spread_um = std::max(0.0, max_ach_um - min_ach_um);
                gr.achieved_spread_ps = std::max(0.0, max_ach_ps - min_ach_ps);
                const bool spread_ok = (gr.mode == LengthMatchMode::Time)
                                           ? (gr.achieved_spread_ps <= gr.tolerance_ps + 1e-6)
                                           : (gr.achieved_spread_um <= gr.tolerance_um + 1e-3);
                if (!spread_ok) gr.all_matched = false;
            }

            std::sort(member_reports.begin(), member_reports.end(),
                      [](const LengthMatchMemberReport& a, const LengthMatchMemberReport& b) {
                          return a.name < b.name;
                      });
            gr.members = std::move(member_reports);
            if (!gr.all_matched) res.all_matched = false;
            res.groups.push_back(std::move(gr));
            continue;
        }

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
            const DiffPairIntent* pair = nullptr;
        };

        std::vector<ResolvedMember> members;
        std::set<std::string> consumed_nets;

        auto add_pair_member = [&](const MatchedDiffPair& mp) {
            if (consumed_nets.count(mp.net_p) || consumed_nets.count(mp.net_n)) return;
            ResolvedMember rm;
            rm.name = mp.name;
            rm.kind = LengthMatchMemberKind::DiffPair;
            rm.pair = &mp;
            rm.net_p = mp.net_p;
            rm.net_n = mp.net_n;
            rm.chain_p = trace_net_chain(mp.net_p, series_links, gs.trace_series_components);
            rm.chain_n = trace_net_chain(mp.net_n, series_links, gs.trace_series_components);
            for (const auto& n : rm.chain_p.net_names) consumed_nets.insert(n);
            for (const auto& n : rm.chain_n.net_names) consumed_nets.insert(n);
            rm.br_p = measure_chain(pcb, rm.chain_p, delay_model, pin_delay_model, ctx.layer_to_idx,
                                    options, res.model_assumptions);
            rm.br_n = measure_chain(pcb, rm.chain_n, delay_model, pin_delay_model, ctx.layer_to_idx,
                                    options, res.model_assumptions);
            if (rm.br_p.copper_length_um <= kEpsUm || rm.br_n.copper_length_um <= kEpsUm ||
                std::find(rm.chain_p.net_names.begin(), rm.chain_p.net_names.end(), mp.net_n) != rm.chain_p.net_names.end()) {
                rm.br_p = rm.br_n = {};
                members.push_back(std::move(rm));
                return;
            }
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
            rm.br = measure_chain(pcb, rm.chain, delay_model, pin_delay_model, ctx.layer_to_idx,
                                    options, res.model_assumptions);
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
            if (da != db) return da > db;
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
                    mr.notes.push_back("no unique connected path between terminal pads");
                    mr.shortfall_um = std::abs(gr.target_length_um - rm.initial_len_um);
                    mr.shortfall_ps = std::abs(gr.target_delay_ps - rm.initial_delay_ps);
                    gr.all_matched = false;
                    gr.max_shortfall_um = std::max(gr.max_shortfall_um, mr.shortfall_um);
                    gr.max_shortfall_ps = std::max(gr.max_shortfall_ps, mr.shortfall_ps);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                const double def_um = std::abs(gr.target_length_um - rm.initial_len_um);
                const double def_ps = std::abs(gr.target_delay_ps - rm.initial_delay_ps);
                const bool already_ok = (options.mode == LengthMatchMode::Time)
                                            ? (def_ps <= gr.tolerance_ps + 1e-6)
                                            : (def_um <= gr.tolerance_um + 1e-3);

                if (already_ok) {
                    mr.status = "untouched";
                    protect(mr);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                std::set<std::size_t> newly_replaced;
                LegTuneOutcome outcome = tune_chain_deficit(
                    pcb, rm.chain, "", gr.target_length_um - rm.initial_len_um,
                    gr.target_delay_ps - rm.initial_delay_ps, options.mode, gr.tolerance_um, gr.tolerance_ps,
                    delay_model, rules, ctx, res.edits, unavailable, newly_replaced,
                    protected_uuids, options, gs.name, rm.br, gr.target_delay_ps);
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
                for (const auto& fill : outcome.entered_fills) mr.notes.push_back(MovableFills::refill_note(fill));
                mr.meander_count = static_cast<int>(mr.meander_runs.size());
                gr.total_meanders += mr.meander_count;
                if (mr.meander_count > 0) res.modified = true;

                const double rem_um = std::abs(gr.target_length_um - mr.achieved_length_um);
                const double rem_ps = std::abs(gr.target_delay_ps - mr.achieved_delay_ps);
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
                    const bool over = options.mode == LengthMatchMode::Time ? mr.achieved_delay_ps > gr.target_delay_ps
                                                                           : mr.achieved_length_um > gr.target_length_um;
                    if (over) mr.notes.push_back("The path exceeds the target. The matcher cannot shorten it.");
                    else if (matched_paths.count(rm.chain.net_names.front()))
                        mr.notes.push_back("An earlier group already matched this path.");
                    else mr.notes.push_back("Insufficient space for a legal meander.");
                }

                protect(mr);
            } else {
                // Differential pair matched against group target (each leg matched to group target).
                mr.leg_p = rm.br_p;
                mr.leg_n = rm.br_n;
                const bool has_copper = rm.br_p.copper_length_um > kEpsUm && rm.br_n.copper_length_um > kEpsUm;
                if (!has_copper) {
                    mr.status = "unrouted";
                    mr.notes.push_back("differential pair has unrouted leg(s)");
                    mr.shortfall_um = std::abs(gr.target_length_um - rm.initial_len_um);
                    mr.shortfall_ps = std::abs(gr.target_delay_ps - rm.initial_delay_ps);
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
                const double mean_def_um = std::abs(gr.target_length_um - rm.initial_len_um);
                const double mean_def_ps = std::abs(gr.target_delay_ps - rm.initial_delay_ps);

                const bool already_ok = (options.mode == LengthMatchMode::Time)
                                            ? (mean_def_ps <= gr.tolerance_ps + 1e-6 &&
                                               std::abs(rm.br_p.total_delay_ps - rm.br_n.total_delay_ps) <= gr.tolerance_ps + 1e-6)
                                            : (mean_def_um <= gr.tolerance_um + 1e-3 &&
                                               std::abs(rm.br_p.total_length_um - rm.br_n.total_length_um) <= gr.tolerance_um + 1e-3);
                if (already_ok) {
                    mr.status = "untouched";
                    protect(mr);
                    member_reports[mi] = std::move(mr);
                    continue;
                }

                // Both legs must pass the pair limits before either edit becomes live.
                auto trial_ctx = ctx;
                auto trial_edits = res.edits;
                std::set<std::size_t> newly_replaced_p;
                LegTuneOutcome out_p = tune_chain_deficit(
                    pcb, rm.chain_p, rm.net_n, def_p_um, def_p_ps, options.mode, gr.tolerance_um,
                    gr.tolerance_ps, delay_model, rules, trial_ctx, trial_edits, unavailable,
                    newly_replaced_p, protected_uuids, options, gs.name, rm.br_p, gr.target_delay_ps);

                std::set<std::size_t> newly_replaced_n;
                LegTuneOutcome out_n = tune_chain_deficit(
                    pcb, rm.chain_n, rm.net_p, def_n_um, def_n_ps, options.mode, gr.tolerance_um,
                    gr.tolerance_ps, delay_model, rules, trial_ctx, trial_edits, unavailable,
                    newly_replaced_n, protected_uuids, options, gs.name, rm.br_n, gr.target_delay_ps);

                if ((!out_p.runs.empty() || !out_n.runs.empty()) &&
                    !pair_limits_hold(original, *rm.pair, rules, trial_edits, options)) {
                    out_p = {};
                    out_n = {};
                    mr.notes.push_back("The edit exceeds a differential pair limit.");
                } else {
                    ctx = std::move(trial_ctx);
                    res.edits = std::move(trial_edits);
                    replaced_top_indices.insert(newly_replaced_p.begin(), newly_replaced_p.end());
                    replaced_top_indices.insert(newly_replaced_n.begin(), newly_replaced_n.end());
                }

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

                out_p.entered_fills.merge(out_n.entered_fills);
                for (const auto& fill : out_p.entered_fills) mr.notes.push_back(MovableFills::refill_note(fill));
                for (auto& r : out_p.runs) mr.meander_runs.push_back(std::move(r));
                for (auto& r : out_n.runs) mr.meander_runs.push_back(std::move(r));
                mr.meander_count = static_cast<int>(mr.meander_runs.size());
                gr.total_meanders += mr.meander_count;
                if (mr.meander_count > 0) res.modified = true;

                const double rem_um = std::max(std::abs(gr.target_length_um - mr.achieved_length_um),
                                               std::abs(mr.leg_p->total_length_um - mr.leg_n->total_length_um));
                const double rem_ps = std::max(std::abs(gr.target_delay_ps - mr.achieved_delay_ps),
                                               std::abs(mr.leg_p->total_delay_ps - mr.leg_n->total_delay_ps));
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
                    if (mr.notes.empty()) mr.notes.push_back("The pair cannot meet the target and skew tolerance.");
                }

                protect(mr);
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
        res.tuned_pcb_text = original.write_with_edits(res.edits);
        const auto reloaded = read_kicad_pcb(res.tuned_pcb_text);
        if (auto error = detail::profile_error(reloaded, options.xsignal_profiles, rules); !error.empty())
            return refuse_profile(error);
        if (auto broken = find_broken_connectivity_pair(extract_connectivity_partition(original),
                                                       extract_connectivity_partition(reloaded))) {
            res.ok = res.all_matched = res.modified = false;
            res.edits = {};
            res.tuned_pcb_text = original.serialize();
            res.warnings.push_back("The edit disconnects " + *broken);
            return res;
        }
    }

    // A length match cannot clear a time limit from an earlier edit.
    if (options.mode == LengthMatchMode::Length && (options.xsignal_config ||
        std::ranges::any_of(original.properties, [](const auto& p) { return p.key.starts_with("hyperroute.xsignal"); }) ||
        std::ranges::any_of(original.root.items, [](const auto& item) {
            return item.head() == "group" && item.size() > 1 && item.items[1].atom.starts_with(pattern_prefix);
        }))) {
        XSignalAuditOptions timing;
        timing.include_via_barrel = options.include_via_barrel;
        timing.calibration = options.calibration;
        timing.profiles = options.xsignal_profiles;
        if (options.xsignal_config) timing.discoveries = options.xsignal_config->discoveries;
        try {
            const auto checked = read_kicad_pcb(res.tuned_pcb_text, UnknownBoardToken::Preserve);
            SegmentIndex segments;
            auto patterns = checked_patterns(checked, segments);
            if (!refresh_patterns(checked, patterns, timing, options.xsignal_config.value_or(XSignalConfig{})))
                throw std::invalid_argument("The length match does not meet the saved time limits.");
        } catch (const std::invalid_argument& error) {
            res.ok = res.all_matched = res.modified = false;
            res.edits = {};
            res.tuned_pcb_text = original.serialize();
            res.warnings.push_back(error.what());
            return res;
        }
    }
    std::sort(res.protected_nets.begin(), res.protected_nets.end());
    res.ok = true;
    return res;
}

LengthMatchResult match_board_lengths_file(const std::string& pcb_path,
                                           const LengthMatchOptions& options_in) {
    return match_board_lengths_with_project(read_kicad_pcb_file(pcb_path), pcb_path, options_in);
}

LengthMatchResult match_board_lengths_with_project(const KiCadPcb& pcb, const std::string& pcb_path,
                                                    const LengthMatchOptions& options_in) {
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
    for (const auto* arc : pcb.arcs_on_net(net_name)) {
        auto it = lmap.find(arc->layer);
        if (it == lmap.end()) continue;
        for (const auto& c : arc->chords()) {
            items.push_back({{it->second}, Shape::capsule(c.start_um, c.end_um, c.width_um * 0.5), -1});
        }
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
    res.notes = ctx.outline_notes;
    auto consumed = owned_tracks(pcb);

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
            const int lidx = ctx.layer_index(a.layer);
            const double hw = 0.5 * std::max(a.width_um, b.width_um);
            bool junction = ctx.interior_contact(lidx, p0, shared, hw, a.net_name) ||
                            ctx.interior_contact(lidx, shared, p1, hw, a.net_name);
            for (const auto& pad : ctx.pads)
                if (pad.net_name == a.net_name && int_vec_contains(pad.layers, lidx) &&
                    dist_point_shape(shared, pad.shape) <= hw + kEpsUm) junction = true;
            for (const auto& via : ctx.vias)
                if (via.net_name == a.net_name && int_vec_contains(via.span_layers, lidx) &&
                    norm(shared - via.pos) <= via.copper_r + hw + kEpsUm) junction = true;
            for (const auto* arc : pcb.arcs_on_net(a.net_name))
                if (arc->layer == a.layer && arc->distance_um(shared) <= hw + arc->width_um * 0.5) junction = true;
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

            const NetClearanceInfo clr = resolve_clearance_for_net(
                rules, a.net_name, options.static_margin_um, options.routed_margin_um,
                options.use_kicad_default_floors);
            if (lidx < 0 || !ctx.segment_clear(lidx, p0, p1, a.width_um * 0.5, a.net_name, "",
                                               a.top_level_index, clr, {}, false)) {
                continue;
            }

            ctx.deactivate_segment(a.top_level_index);
            ctx.deactivate_segment(b.top_level_index);
            ctx.add_live_segment(lidx, p0, p1, a.width_um, a.net_name);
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
        if (auto broken = find_broken_connectivity_pair(extract_connectivity_partition(pcb),
                                                       extract_connectivity_partition(read_kicad_pcb(res.cleaned_pcb_text)))) {
            res = {};
            res.cleaned_pcb_text = pcb.serialize();
            res.notes.push_back("The merge disconnects " + *broken);
        }
    }
    return res;
}

// ---------------------------------------------------------------------------
// Deterministic versioned JSON report serializer
// ---------------------------------------------------------------------------

namespace {

std::string format_chain_json(const SeriesChainBreakdown& c, const std::string& ind) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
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
    o << ind << "  \"series_delay_ps\": " << json_num(c.series_delay_ps, 4) << ",\n";
    o << ind << "  \"start_package_delay_ps\": " << delay_value(c.start_package.ps) << ",\n";
    o << ind << "  \"end_package_delay_ps\": " << delay_value(c.end_package.ps) << ",\n";
    o << ind << "  \"series_delays\": [";
    for (std::size_t i = 0; i < c.series_delays.size(); ++i) {
        const auto& part = c.series_delays[i];
        if (i) o << ", ";
        o << "{\"ref\": " << json_escape(part.ref) << ", \"source\": " << json_escape(part.source())
          << ", \"delay_ps\": " << (part.delay_declared ? delay_value(part.propagation_delay_ps) : "null") << "}";
    }
    o << "],\n";
    o << ind << "  \"start_package_source\": " << json_escape(c.start_package.source) << ",\n";
    o << ind << "  \"end_package_source\": " << json_escape(c.end_package.source) << ",\n";
    o << ind << "  \"delay_margin_ps\": " << (c.delay_margin_ps ? json_num(*c.delay_margin_ps, 4) : "null") << ",\n";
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
    o.imbue(std::locale::classic());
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
        if (!g.driver_pin.empty()) {
            o << "      \"driver_pin\": " << json_escape(g.driver_pin) << ",\n";
        }
        o << "      \"target_length_mm\": " << json_num(g.target_length_um / 1000.0, 4) << ",\n";
        o << "      \"target_delay_ps\": " << json_num(g.target_delay_ps, 4) << ",\n";
        o << "      \"tolerance_mm\": " << json_num(g.tolerance_um / 1000.0, 4) << ",\n";
        o << "      \"tolerance_ps\": " << json_num(g.tolerance_ps, 4) << ",\n";
        o << "      \"all_matched\": " << json_bool(g.all_matched) << ",\n";
        o << "      \"max_shortfall_mm\": " << json_num(g.max_shortfall_um / 1000.0, 4) << ",\n";
        o << "      \"max_shortfall_ps\": " << json_num(g.max_shortfall_ps, 4) << ",\n";
        if (!g.driver_pin.empty()) {
            o << "      \"achieved_spread_mm\": " << json_num(g.achieved_spread_um / 1000.0, 4) << ",\n";
            o << "      \"achieved_spread_ps\": " << json_num(g.achieved_spread_ps, 4) << ",\n";
        }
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
            if (!m.driver_pin.empty()) {
                o << "          \"driver_pin\": " << json_escape(m.driver_pin) << ",\n";
            }
            if (!m.receiver_pin.empty()) {
                o << "          \"receiver_pin\": " << json_escape(m.receiver_pin) << ",\n";
            }
            o << "          \"status\": " << json_escape(m.status) << ",\n";
            o << "          \"initial_length_mm\": " << json_num(m.initial_length_um / 1000.0, 4) << ",\n";
            o << "          \"achieved_length_mm\": " << json_num(m.achieved_length_um / 1000.0, 4) << ",\n";
            o << "          \"initial_delay_ps\": " << json_num(m.initial_delay_ps, 4) << ",\n";
            o << "          \"achieved_delay_ps\": " << json_num(m.achieved_delay_ps, 4) << ",\n";
            o << "          \"shortfall_mm\": " << json_num(m.shortfall_um / 1000.0, 4) << ",\n";
            o << "          \"shortfall_ps\": " << json_num(m.shortfall_ps, 4) << ",\n";
            o << "          \"meander_count\": " << m.meander_count << ",\n";
            if (m.kind == LengthMatchMemberKind::SingleEnded || m.kind == LengthMatchMemberKind::PinPair) {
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

// ---------------------------------------------------------------------------
// First-class xSignal length and 3D Z-stack delay tuning (plan item 408)
// ---------------------------------------------------------------------------

XSignalTuneResult tune_xsignals(const KiCadPcb& pcb,
                                const XSignalConfig& config,
                                const KiCadDesignRules* rules,
                                const XSignalTuneOptions& options) {
    XSignalTuneResult out;
    out.tuned_pcb_text = pcb.serialize();
    if (auto error = detail::profile_error(pcb, options.profiles, rules); !error.empty()) {
        out.ok = out.all_matched = false;
        out.warnings.push_back(error);
        return out;
    }

    // 1. Merge board properties, discoveries, and explicit definitions.
    std::map<std::string, XSignalSpec> merged_xs;
    std::map<std::string, XSignalGroupSpec> merged_groups;
    if (options.read_board_properties) {
        for (const auto& xs : read_xsignals_from_pcb(pcb, &out.warnings)) merged_xs[xs.name] = xs;
        for (const auto& grp : read_xsignal_groups_from_pcb(pcb, &out.warnings)) merged_groups[grp.name] = grp;
        if (!out.warnings.empty()) {
            XSignalAuditOptions audit;
            audit.discoveries = config.discoveries;
            out.before_audit = audit_xsignals(pcb, config.xsignals, config.groups, audit);
            out.after_audit = out.before_audit;
            out.ok = out.all_matched = false;
            return out;
        }
    }
    for (const auto& disc : config.discoveries) {
        auto dr = discover_xsignals(pcb, disc);
        for (const auto& f : dr.findings) {
            if (f.severity == "error") {
                out.ok = false;
                push_unique(out.warnings, f.message);
            }
        }
        for (auto& xs : dr.xsignals) merged_xs[xs.name] = std::move(xs);
        for (auto& grp : dr.groups) merged_groups[grp.name] = std::move(grp);
        for (auto& w : dr.warnings) push_unique(out.warnings, w);
    }
    for (const auto& xs : config.xsignals) merged_xs[xs.name] = xs;
    for (const auto& grp : config.groups) merged_groups[grp.name] = grp;

    std::vector<XSignalSpec> effective_xs;
    effective_xs.reserve(merged_xs.size());
    for (const auto& [_, xs] : merged_xs) effective_xs.push_back(xs);

    // Collect implicit groups from xSignal group_name fields.
    for (const auto& xs : effective_xs) {
        if (xs.group_name.empty()) continue;
        auto& grp = merged_groups[xs.group_name];
        if (grp.name.empty()) grp.name = xs.group_name;
        push_unique(grp.xsignal_names, xs.name);
    }
    std::vector<XSignalGroupSpec> effective_groups;
    effective_groups.reserve(merged_groups.size());
    for (const auto& [_, grp] : merged_groups) effective_groups.push_back(grp);

    XSignalAuditOptions audit_opt;
    audit_opt.profiles = options.profiles;
    audit_opt.include_via_barrel = options.include_via_barrel;
    audit_opt.read_board_properties = false;
    audit_opt.calibration = options.calibration;
    // Keep discovery errors in the report. Do not change copper on an ambiguous path.
    if (!out.ok) audit_opt.discoveries = config.discoveries;
    out.before_audit = audit_xsignals(pcb, effective_xs, effective_groups, audit_opt);
    out.after_audit = out.before_audit;
    const bool invalid_path = std::any_of(out.before_audit.findings.begin(), out.before_audit.findings.end(),
        [](const XSignalFinding& f) {
            return f.kind == XSignalFindingKind::Unassessed || f.kind == XSignalFindingKind::AmbiguousBranch ||
                   f.kind == XSignalFindingKind::PolaritySwap;
        });
    if (!out.ok || effective_xs.empty() || invalid_path) {
        out.ok = out.before_audit.empty();
        out.all_matched = out.ok;
        return out;
    }

    // 2. Build shared 3D Z-stack delay model and live obstacle context.
    const StackupDelayModel delay_model = StackupDelayModel::build(pcb, options.calibration);
    if (delay_model.used_fallback && !delay_model.calibration) {
        push_unique(out.warnings,
                    "Missing, incomplete or mismatched stackup. Using estimated FR4 and a 1.6 mm board with "
                    "equal layer spacing.");
    }

    MatchBoardContext ctx(pcb, rules, options.use_kicad_default_floors);
    out.warnings.insert(out.warnings.end(), ctx.outline_notes.begin(), ctx.outline_notes.end());
    std::vector<ProtectedLengthNetMetadata> protected_meta = read_protected_nets_from_pcb(pcb, &out.warnings);
    std::set<std::string> protected_uuids;
    for (const auto& pm : protected_meta) {
        for (const auto& u : pm.locked_segment_uuids) protected_uuids.insert(u);
    }

    LengthMatchOptions lm_opt;
    lm_opt.mode = options.time_matching ? LengthMatchMode::Time : LengthMatchMode::Length;
    lm_opt.include_via_barrel = options.include_via_barrel;
    lm_opt.static_margin_um = options.static_margin_um;
    lm_opt.routed_margin_um = options.routed_margin_um;
    lm_opt.min_spacing_factor = options.min_spacing_factor;
    lm_opt.max_amplitude_um = options.max_amplitude_um;
    lm_opt.min_amplitude_um = options.min_amplitude_um;
    lm_opt.lead_margin_um = options.lead_margin_um;
    lm_opt.lock_tuned_segments = options.lock_tuned_segments;
    lm_opt.record_protected_metadata = options.record_protected_metadata;
    lm_opt.respect_protected = options.respect_protected;
    lm_opt.use_kicad_default_floors = options.use_kicad_default_floors;
    lm_opt.extra_keepout_boxes_um = options.extra_keepout_boxes_um;
    lm_opt.calibration = options.calibration;

    // Map each xSignal name to its live graph, hop-partitioned tunable edges, and current length/delay.
    struct LiveXSignal {
        XSignalSpec spec;
        BranchCopperGraph graph;
        std::vector<std::size_t> edge_path;
        std::vector<int> edge_hop;  // Series-passive hop index (0 = before first passive, 1 = after, ...)
        bool connected = false;
        double current_len_um = 0.0;
        double current_delay_ps = 0.0;
        std::set<std::string> nets;
    };

    std::map<std::string, const XSignalMeasurement*> before_map;
    for (const auto& m : out.before_audit.xsignals) before_map[m.name] = &m;

    auto pad_matches_spec = [](const KiCadPad& pad, std::string_view pspec) {
        return pspec == pad.footprint_ref + "-" + pad.pad_number ||
               pspec == pad.footprint_ref + "." + pad.pad_number ||
               pspec == pad.footprint_ref + ":" + pad.pad_number;
    };

    std::vector<LiveXSignal> live_xs;
    std::map<std::string, std::size_t> name_to_live;
    std::map<std::size_t, int> seg_use_count;

    for (const auto& xs : effective_xs) {
        LiveXSignal lx;
        lx.spec = xs;
        auto bmit = before_map.find(xs.name);
        if (bmit == before_map.end() || !bmit->second->connected || bmit->second->ambiguous_branch) {
            name_to_live[xs.name] = live_xs.size();
            live_xs.push_back(std::move(lx));
            continue;
        }
        const XSignalMeasurement& bm = *bmit->second;
        lx.connected = true;
        lx.current_len_um = bm.total_length_mm * 1000.0;
        lx.current_delay_ps = bm.total_delay_ps;
        lx.nets.insert(bm.net_names.begin(), bm.net_names.end());

        NetChainSpec ch;
        ch.net_names = bm.net_names;
        for (const auto& sc : bm.series_components) {
            ch.series_components.push_back(sc.ref);
            ch.series_component_set.insert(sc.ref);
        }
        // Build copper graph without auto 2-pin bridges first, then add exact declared/measured series bridges.
        lx.graph = build_branch_copper_graph(pcb, ch, delay_model, ctx.layer_to_idx, false);
        for (const auto& sc : bm.series_components) {
            std::size_t na = std::numeric_limits<std::size_t>::max();
            std::size_t nb = std::numeric_limits<std::size_t>::max();
            for (std::size_t pi = 0; pi < lx.graph.pads.size(); ++pi) {
                const KiCadPad* p = lx.graph.pads[pi].pad;
                if (p->footprint_ref != sc.ref) continue;
                if (p->pad_number == sc.in_pin) na = pi;
                if (p->pad_number == sc.out_pin) nb = pi;
            }
            if (na < lx.graph.pads.size() && nb < lx.graph.pads.size() && na != nb) {
                CopperGraphEdge se;
                se.u = na;
                se.v = nb;
                se.kind = CopperEdgeKind::SeriesBridge;
                se.series_ref = sc.ref;
                se.tunable = false;
                lx.graph.add_edge(std::move(se));
            }
        }
        for (auto& nbrs : lx.graph.adj) std::sort(nbrs.begin(), nbrs.end());

        std::size_t s_node = std::numeric_limits<std::size_t>::max();
        std::size_t e_node = std::numeric_limits<std::size_t>::max();
        for (std::size_t pi = 0; pi < lx.graph.pads.size(); ++pi) {
            if (pad_matches_spec(*lx.graph.pads[pi].pad, xs.start_pin)) s_node = pi;
            if (pad_matches_spec(*lx.graph.pads[pi].pad, xs.end_pin)) e_node = pi;
        }
        if (s_node < lx.graph.pads.size() && e_node < lx.graph.pads.size() && s_node != e_node) {
            const BranchPathTree tree = build_driver_tree(lx.graph, s_node);
            if (!tree.has_loop && tree.parent_node[e_node] != std::numeric_limits<std::size_t>::max()) {
                for (std::size_t cur = e_node; cur != s_node; cur = tree.parent_node[cur]) {
                    lx.edge_path.push_back(tree.parent_edge[cur]);
                }
                std::reverse(lx.edge_path.begin(), lx.edge_path.end());
                int hop = 0;
                for (std::size_t eid : lx.edge_path) {
                    const auto& edge = lx.graph.edges[eid];
                    if (edge.kind == CopperEdgeKind::SeriesBridge) {
                        lx.edge_hop.push_back(-1);
                        ++hop;
                    } else {
                        lx.edge_hop.push_back(hop);
                        if (edge.orig_seg != nullptr) ++seg_use_count[edge.orig_top_level_index];
                    }
                }
            } else {
                lx.connected = false;
            }
        } else {
            lx.connected = false;
        }
        name_to_live[xs.name] = live_xs.size();
        live_xs.push_back(std::move(lx));
    }

    auto replaced_top_indices = owned_tracks(pcb);
    for (auto& lx : live_xs) {
        if (lx.connected) prepare_chain_pieces_in_ctx(lx.graph, ctx, replaced_top_indices);
    }

    std::set<std::string> entered_fills;
    std::set<std::string> tuned_nets_set;
    std::vector<std::string> all_locked_uuids;

    // Helper: tune one xSignal by (deficit_um, deficit_ps), distributing meanders legally across
    // segments on both sides of any series passive without violating keepouts or clearances.
    auto tune_one_xsignal = [&](LiveXSignal& lx, double deficit_um, double deficit_ps, bool time_mode,
                                double tol_um, double tol_ps, double max_overshoot_um) {
        double rem_um = std::max(0.0, deficit_um);
        double rem_ps = std::max(0.0, deficit_ps);
        auto within = [&]() {
            return time_mode ? (rem_ps <= tol_ps + 1e-6) : (rem_um <= tol_um + 1e-3);
        };
        if (!lx.connected || within()) return;

        // Collect mate leg net name per series hop when this xSignal belongs to a differential pair.
        std::map<int, std::string> mate_net_by_hop;
        if (lx.spec.polarity != XSignalPolarity::SingleEnded) {
            std::string mate_name = lx.spec.mate_xsignal;
            if (mate_name.empty() && !lx.spec.diff_pair_name.empty()) {
                for (const auto& ox : effective_xs) {
                    if (ox.diff_pair_name == lx.spec.diff_pair_name && ox.polarity != lx.spec.polarity &&
                        ox.polarity != XSignalPolarity::SingleEnded) {
                        mate_name = ox.name;
                        break;
                    }
                }
            }
            if (auto mit = name_to_live.find(mate_name); mit != name_to_live.end()) {
                const auto& mlx = live_xs[mit->second];
                for (std::size_t mi = 0; mi < mlx.edge_path.size(); ++mi) {
                    const int mhop = mlx.edge_hop[mi];
                    if (mhop < 0 || mate_net_by_hop.count(mhop)) continue;
                    const auto& me = mlx.graph.edges[mlx.edge_path[mi]];
                    if (!me.net_name.empty()) mate_net_by_hop[mhop] = me.net_name;
                }
            }
        }

        struct HopRun {
            std::size_t edge_id = 0;
            int hop = 0;
            StraightRun sr;
        };
        std::map<int, std::vector<HopRun>> runs_by_hop;
        for (std::size_t i = 0; i < lx.edge_path.size(); ++i) {
            const std::size_t eid = lx.edge_path[i];
            const int hop = lx.edge_hop[i];
            if (hop < 0) continue;
            const auto& e = lx.graph.edges[eid];
            if (!e.tunable || e.kind != CopperEdgeKind::Segment || e.orig_seg == nullptr) continue;
            if (seg_use_count[e.orig_top_level_index] > 1) continue;
            if (replaced_top_indices.count(e.orig_top_level_index)) continue;
            auto dit = lx.graph.seg_decomp.find(e.orig_top_level_index);
            if (dit == lx.graph.seg_decomp.end() || e.piece_index >= dit->second.pieces.size()) continue;
            if (dit->second.pieces[e.piece_index].replaced) continue;
            if (options.respect_protected &&
                (e.orig_seg->locked || (!e.orig_seg->uuid.empty() && protected_uuids.count(e.orig_seg->uuid)))) {
                continue;
            }
            const double len = norm(e.end_um - e.start_um);
            if (len < 3.0 * e.width_um + 100.0 || e.layer_idx < 0 || e.live_id == 0) continue;

            StraightRun sr;
            sr.seg = e.orig_seg;
            sr.layer_idx = e.layer_idx;
            sr.start_um = e.start_um;
            sr.end_um = e.end_um;
            sr.length_um = len;
            sr.ps_per_um = delay_model.track_ps_per_um(e.layer_idx, e.width_um);
            const auto profile = options.profiles.find({e.orig_seg->net_name, e.orig_seg->layer});
            if (profile != options.profiles.end()) sr.ps_per_um = profile->second.ps_per_mm / 1000;
            sr.tangent = (e.end_um - e.start_um) * (1.0 / len);
            sr.preferred_normal = Vec2{-sr.tangent.y, sr.tangent.x};
            sr.has_mate = false;
            if (auto mnit = mate_net_by_hop.find(hop); mnit != mate_net_by_hop.end()) {
                sr.mate_net = mnit->second;
            }
            sr.live_id = e.live_id;
            sr.avoid_same_net_loops = true;
            sr.max_overshoot_um = max_overshoot_um;
            runs_by_hop[hop].push_back({eid, hop, sr});
        }

        for (auto& [_, hruns] : runs_by_hop) {
            std::stable_sort(hruns.begin(), hruns.end(), [&](const HopRun& a, const HopRun& b) {
                if (a.sr.length_um != b.sr.length_um) return a.sr.length_um > b.sr.length_um;
                if (a.sr.layer_idx != b.sr.layer_idx) return a.sr.layer_idx < b.sr.layer_idx;
                return a.sr.seg->top_level_index < b.sr.seg->top_level_index;
            });
        }

        auto apply_on_run = [&](const HopRun& hr, double local_target_um) -> bool {
            if (local_target_um <= 5.0) return false;
            const auto& edge = lx.graph.edges[hr.edge_id];
            auto& decomp = lx.graph.seg_decomp[edge.orig_top_level_index];
            auto& prec = decomp.pieces[edge.piece_index];
            if (prec.replaced) return false;

            const NetClearanceInfo clr = resolve_clearance_for_net(
                rules, hr.sr.seg->net_name, options.static_margin_um, options.routed_margin_um,
                options.use_kicad_default_floors);
            auto placed = find_best_trombone_on_run(hr.sr, local_target_um, clr, ctx, lm_opt);
            if (!placed) return false;
            const auto& [spec, gp] = *placed;
            if (gp.added_length_um < 5.0) return false;

            for (auto& fill : ctx.movable_fills.entered(hr.sr.seg->layer, gp.full_pts, hr.sr.seg->width_um * 0.5,
                                                        hr.sr.seg->net_name, clr.clearance_um)) {
                entered_fills.insert(std::move(fill));
            }
            ctx.deactivate_live_segment(hr.sr.live_id);
            prec.replaced = true;
            decomp.any_replaced = true;

            for (std::size_t i = 0; i + 1 < gp.full_pts.size(); ++i) {
                KiCadSegment nseg;
                nseg.start_um = gp.full_pts[i];
                nseg.end_um = gp.full_pts[i + 1];
                nseg.width_um = hr.sr.seg->width_um;
                nseg.layer = hr.sr.seg->layer;
                nseg.net_name = hr.sr.seg->net_name;
                nseg.net_id = hr.sr.seg->net_id;
                const bool is_meander_seg = (i >= gp.meander_first_seg && i < gp.meander_last_seg);
                nseg.locked = is_meander_seg && options.lock_tuned_segments;

                std::ostringstream seed;
                seed.imbue(std::locale::classic());
                seed << "xs408|" << lx.spec.name << "|" << nseg.net_name << "|" << nseg.layer << "|"
                     << hr.sr.seg->top_level_index << "|" << edge.piece_index << "|" << i << "|"
                     << format_clean_num(nseg.start_um.x, 2) << "," << format_clean_num(nseg.start_um.y, 2) << "|"
                     << format_clean_num(nseg.end_um.x, 2) << "," << format_clean_num(nseg.end_um.y, 2);
                nseg.uuid = deterministic_uuid(seed.str());
                if (nseg.locked) all_locked_uuids.push_back(nseg.uuid);
                ctx.add_live_segment(hr.sr.layer_idx, nseg.start_um, nseg.end_um, nseg.width_um, nseg.net_name);
                ctx.movable_fills.add_copper(nseg.layer, nseg.start_um, nseg.end_um, nseg.width_um * 0.5,
                                             nseg.net_name, clr.clearance_um);
                prec.replacement_segments.push_back(std::move(nseg));
            }

            if (options.record_protected_metadata) {
                const double tolerance = time_mode ? tol_ps / hr.sr.ps_per_um : tol_um;
                const auto& path = *before_map.at(lx.spec.name);
                PatternRecord binding;
                binding.xsignal_name = path.name;
                binding.timing_model = timing_identity(audit_opt);
                binding.timing_binding = path.timing_binding;
                binding.delay_inputs = path.delay_inputs;
                prec.pattern = record_pattern(hr.sr, spec, gp, lm_opt, clr.clearance_um, tolerance,
                                              prec.replacement_segments, std::move(binding));
            }
            const double added_ps = gp.added_length_um * hr.sr.ps_per_um;
            lx.current_len_um += gp.added_length_um;
            lx.current_delay_ps += added_ps;
            rem_um = std::max(0.0, rem_um - gp.added_length_um);
            rem_ps = std::max(0.0, rem_ps - added_ps);
            tuned_nets_set.insert(hr.sr.seg->net_name);
            ++out.total_meanders;
            return true;
        };

        // Pass 1: distribute proportionally across segments on both/all sides of series passives.
        if (options.distribute_across_series_sides && runs_by_hop.size() >= 2) {
            double total_avail = 0.0;
            std::map<int, double> hop_avail;
            for (const auto& [hop, hruns] : runs_by_hop) {
                double sum = 0.0;
                for (const auto& hr : hruns) sum += hr.sr.length_um;
                hop_avail[hop] = sum;
                total_avail += sum;
            }
            if (total_avail > 1.0) {
                const double init_um = rem_um;
                const double init_ps = rem_ps;
                for (const auto& [hop, hruns] : runs_by_hop) {
                    if (within()) break;
                    const double frac = hop_avail[hop] / total_avail;
                    double hop_rem_um = std::min(rem_um, init_um * frac);
                    double hop_rem_ps = std::min(rem_ps, init_ps * frac);
                    for (const auto& hr : hruns) {
                        if (within()) break;
                        const double tgt_um = time_mode
                            ? (hop_rem_ps / std::max(1e-9, hr.sr.ps_per_um))
                            : hop_rem_um;
                        if (tgt_um <= 5.0) break;
                        const double before_um = lx.current_len_um;
                        const double before_ps = lx.current_delay_ps;
                        if (apply_on_run(hr, tgt_um)) {
                            hop_rem_um = std::max(0.0, hop_rem_um - (lx.current_len_um - before_um));
                            hop_rem_ps = std::max(0.0, hop_rem_ps - (lx.current_delay_ps - before_ps));
                        }
                    }
                }
            }
        }

        // Pass 2 (spillover): absorb any remaining deficit on any available run across all series sides.
        if (!within()) {
            std::vector<HopRun> all_runs;
            for (const auto& [_, hruns] : runs_by_hop) {
                all_runs.insert(all_runs.end(), hruns.begin(), hruns.end());
            }
            std::stable_sort(all_runs.begin(), all_runs.end(), [](const HopRun& a, const HopRun& b) {
                if (a.sr.length_um != b.sr.length_um) return a.sr.length_um > b.sr.length_um;
                return a.hop < b.hop;
            });
            for (const auto& hr : all_runs) {
                if (within()) break;
                const double tgt_um = time_mode ? (rem_ps / std::max(1e-9, hr.sr.ps_per_um)) : rem_um;
                apply_on_run(hr, tgt_um);
            }
        }
    };

    // 3a. Phase 1: close differential intra-pair skew.
    auto tune_diff_pairs = [&]() {
        // Use the same pair and limits as the audit.
        for (const auto& pair : out.before_audit.diff_pairs) {
            auto& lp = live_xs[name_to_live.at(pair.positive_xsignal)];
            auto& ln = live_xs[name_to_live.at(pair.negative_xsignal)];
            if (!lp.connected || !ln.connected) continue;

            const auto lim_mm = pair.skew_limit_mm;
            const auto lim_ps = pair.skew_limit_ps;
            const bool use_time = lim_ps.has_value() || (!lim_mm.has_value() && options.time_matching);
            const double tol_um = lim_mm ? (*lim_mm * 1000.0) : (options.default_tolerance_mm * 1000.0);
            const double tol_ps = lim_ps ? *lim_ps : options.default_tolerance_ps;
            const double diff_um = lp.current_len_um - ln.current_len_um;
            const double diff_ps = lp.current_delay_ps - ln.current_delay_ps;
            const bool p_shorter = use_time ? (diff_ps < 0.0) : (diff_um < 0.0);
            LiveXSignal& target = p_shorter ? lp : ln;
            const double need_um = std::abs(diff_um);
            const double need_ps = std::abs(diff_ps);
            const double max_over = std::max(50.0, tol_um * 0.9);
            tune_one_xsignal(target, need_um, need_ps, use_time, tol_um, tol_ps, max_over);
        }
    };
    tune_diff_pairs();

    // 3b. Phase 2: close matched xSignal group skew.
    for (const auto& limits : out.before_audit.groups) {
        const auto& grp = merged_groups.at(limits.name);
        std::vector<std::size_t> members;
        for (const auto& mname : grp.xsignal_names) {
            auto it = name_to_live.find(mname);
            if (it != name_to_live.end() && live_xs[it->second].connected) {
                members.push_back(it->second);
            }
        }
        if (members.size() < 2 && !grp.target_length_mm && !grp.target_delay_ps) continue;

        double max_len_um = 0.0;
        double max_del_ps = 0.0;
        for (std::size_t idx : members) {
            max_len_um = std::max(max_len_um, live_xs[idx].current_len_um);
            max_del_ps = std::max(max_del_ps, live_xs[idx].current_delay_ps);
        }
        const double tgt_um = grp.target_length_mm ? (*grp.target_length_mm * 1000.0) : max_len_um;
        const double tgt_ps = grp.target_delay_ps ? *grp.target_delay_ps : max_del_ps;
        const bool use_time = grp.time_matching || grp.target_delay_ps || limits.tolerance_ps ||
                              (!grp.target_length_mm && !limits.tolerance_mm && options.time_matching);
        const double tol_um = limits.tolerance_mm ? (*limits.tolerance_mm * 1000.0) : (options.default_tolerance_mm * 1000.0);
        const double tol_ps = limits.tolerance_ps.value_or(options.default_tolerance_ps);

        for (std::size_t idx : members) {
            auto& lx = live_xs[idx];
            const double need_um = std::max(0.0, tgt_um - lx.current_len_um);
            const double need_ps = std::max(0.0, tgt_ps - lx.current_delay_ps);
            const double max_over = std::max(50.0, tol_um * 0.9);
            tune_one_xsignal(lx, need_um, need_ps, use_time, tol_um, tol_ps, max_over);
        }
    }

    // Re-check diff pair balance after group tuning.
    tune_diff_pairs();

    // 3c. Phase 3: individual min_length_mm / min_delay_ps floors.
    for (auto& lx : live_xs) {
        if (!lx.connected) continue;
        if (lx.spec.budget.min_delay_ps && lx.current_delay_ps + 1e-4 < *lx.spec.budget.min_delay_ps) {
            // Aim just inside the legal interval. Rounding the emitted vertices
            // can otherwise put the reloaded path a fraction of a ps below its floor.
            const double room = lx.spec.budget.max_delay_ps.value_or(*lx.spec.budget.min_delay_ps + 1) -
                                *lx.spec.budget.min_delay_ps;
            const double need_ps = *lx.spec.budget.min_delay_ps - lx.current_delay_ps +
                                   std::clamp(room / 2, 0.0, 0.005);
            const double max_over = lx.spec.budget.max_delay_ps
                ? std::max(50.0, (*lx.spec.budget.max_delay_ps - *lx.spec.budget.min_delay_ps) * 150.0)
                : 250.0;
            tune_one_xsignal(lx, 0.0, need_ps, true, 50.0, 0.05, max_over);
        } else if (lx.spec.budget.min_length_mm &&
                   lx.current_len_um + 0.1 < (*lx.spec.budget.min_length_mm * 1000.0)) {
            const double need_um = (*lx.spec.budget.min_length_mm * 1000.0) - lx.current_len_um;
            const double max_over = lx.spec.budget.max_length_mm
                ? std::max(50.0, (*lx.spec.budget.max_length_mm - *lx.spec.budget.min_length_mm) * 1000.0 * 0.9)
                : 250.0;
            tune_one_xsignal(lx, need_um, 0.0, false, 10.0, 0.05, max_over);
        }
    }

    // 4. Commit all edits losslessly.
    for (const auto& lx : live_xs) {
        if (lx.connected) {
            commit_chain_piece_edits(lx.graph, out.edits, replaced_top_indices, lx.spec.name);
        }
    }

    if (options.persist_xsignal_properties || (options.record_protected_metadata && out.total_meanders > 0)) {
        for (const auto& xs : effective_xs) out.edits.upsert_properties.push_back(encode_xsignal_property(xs));
        for (const auto& grp : effective_groups) {
            out.edits.upsert_properties.push_back(encode_xsignal_group_property(grp));
        }
    }

    out.tuned_nets.assign(tuned_nets_set.begin(), tuned_nets_set.end());
    out.locked_segment_uuids = std::move(all_locked_uuids);

    if (options.record_protected_metadata && !out.locked_segment_uuids.empty()) {
        ProtectedLengthNetMetadata pm;
        pm.group_name = "xsignals";
        pm.member_name = "xsignals";
        pm.nets = out.tuned_nets;
        pm.locked_segment_uuids = out.locked_segment_uuids;
        protected_meta.push_back(std::move(pm));
        out.edits.upsert_properties.push_back(encode_protected_nets_property(protected_meta));
    }

    for (const auto& fill_net : entered_fills) out.notes.push_back(MovableFills::refill_note(fill_net));

    out.modified = !out.edits.remove_top_level_indices.empty() || !out.edits.add_segments.empty() ||
                   !out.edits.upsert_properties.empty();
    if (out.modified) {
        auto reject_edits = [&](const std::string& reason) {
            out.ok = out.all_matched = out.modified = false;
            out.total_meanders = 0;
            out.edits = {};
            out.tuned_nets.clear();
            out.locked_segment_uuids.clear();
            out.warnings.push_back(reason);
        };
        // A path budget cannot override a KiCad limit on either side of a passive.
        auto pairs = discover_all_diff_pairs(pcb);
        for (const auto& pair : out.before_audit.diff_pairs) {
            const auto& pos = before_map.at(pair.positive_xsignal)->net_names;
            const auto& neg = before_map.at(pair.negative_xsignal)->net_names;
            if (pos.size() != neg.size()) {
                reject_edits("Different hop counts for " + pair.diff_pair_name);
                return out;
            }
            for (std::size_t i = 0; i < pos.size(); ++i) {
                if (std::any_of(pairs.begin(), pairs.end(), [&](const auto& p) {
                        return p.net_p == pos[i] && p.net_n == neg[i];
                    })) continue;
                auto& hop = pairs.emplace_back();
                hop.name = pair.diff_pair_name;
                hop.net_p = pos[i];
                hop.net_n = neg[i];
            }
        }
        for (const auto& pair : pairs) {
            if (!tuned_nets_set.count(pair.net_p) && !tuned_nets_set.count(pair.net_n)) continue;
            if (!pair_limits_hold(pcb, pair, rules, out.edits, lm_opt)) {
                reject_edits("The edit violates a differential pair limit for " + pair.name);
                return out;
            }
        }
        auto text = pcb.write_with_edits(out.edits);
        const KiCadPcb reparsed = read_kicad_pcb(text);
        if (auto broken = find_broken_connectivity_pair(extract_connectivity_partition(pcb),
                                                       extract_connectivity_partition(reparsed))) {
            reject_edits("The edit disconnects " + *broken);
            return out;
        }
        if (auto error = detail::profile_error(reparsed, options.profiles, rules); !error.empty()) {
            reject_edits(error);
            return out;
        }
        out.tuned_pcb_text = std::move(text);
        out.after_audit = audit_xsignals(reparsed, effective_xs, effective_groups, audit_opt);
    } else {
        out.tuned_pcb_text = pcb.serialize();
        out.after_audit = out.before_audit;
    }

    out.all_matched = (out.after_audit.status == "pass");
    out.ok = out.all_matched;
    return out;
}

}  // namespace kr
