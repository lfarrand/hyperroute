// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/xsignal.hpp"
#include "kr/stackup_profile_binder.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/diff_pair_router.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/length_match.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

constexpr double kGraphTouchUm = 1.0;
constexpr double kDefaultFr4MicrostripErEff = 3.25;
constexpr double kDefaultFr4StriplineErEff = 4.20;
constexpr double kLenTolMm = 1e-4;
constexpr double kDelayTolPs = 1e-4;
constexpr std::string_view kXSignalPropPrefix = "hyperroute.xsignal.";
constexpr std::string_view kXSignalGroupPropPrefix = "hyperroute.xsignal_group.";

std::string trim_ws(std::string_view sv) {
    std::size_t s = 0;
    while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s]))) ++s;
    std::size_t e = sv.size();
    while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(s, e - s));
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return out;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool starts_with(std::string_view sv, std::string_view prefix) {
    return sv.size() >= prefix.size() && sv.substr(0, prefix.size()) == prefix;
}

std::string fmt_num(double v, int digits = 4) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(digits) << v;
    std::string s = os.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return (s == "-0" || s.empty()) ? "0" : s;
}

std::string json_escape(std::string_view s) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': os << "\\\""; break;
            case '\\': os << "\\\\"; break;
            case '\b': os << "\\b"; break;
            case '\f': os << "\\f"; break;
            case '\n': os << "\\n"; break;
            case '\r': os << "\\r"; break;
            case '\t': os << "\\t"; break;
            default:
                if (c < 0x20) {
                    os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
                } else {
                    os << static_cast<char>(c);
                }
                break;
        }
    }
    os << '"';
    return os.str();
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

void push_unique_str(std::vector<std::string>& vec, const std::string& item) {
    if (std::find(vec.begin(), vec.end(), item) == vec.end()) vec.push_back(item);
}

bool is_power_or_non_signal_net(std::string_view net_name) {
    if (net_name.empty()) return true;
    std::string u = to_upper_ascii(net_name);
    if (starts_with(u, "UNCONNECTED-(")) return true;
    const std::size_t slash = u.rfind('/');
    if (slash != std::string::npos) u = u.substr(slash + 1);
    if (u.empty()) return true;
    if (u == "GND" || u == "GNDA" || u == "GNDD" || u == "PGND" || u == "AGND" || u == "DGND" ||
        u == "VSS" || u == "VSSA" || u == "VDD" || u == "VDDA" || u == "VCC" || u == "VBUS" ||
        u == "VBAT" || u == "VIN" || u == "VOUT" || u == "EARTH" || u == "SHIELD") {
        return true;
    }
    if ((u[0] == '+' || u[0] == '-') && u.find('V') != std::string::npos) return true;
    for (std::string_view tok : {"GND", "VCC", "VDD", "VSS", "VREF", "_ZQ", "3V3", "5V0", "1V8", "1V5", "1V2"}) {
        if (u.find(tok) != std::string::npos) return true;
    }
    return false;
}

std::pair<std::string, std::string> split_hierarchy(std::string_view net_name) {
    const std::size_t slash = net_name.rfind('/');
    if (slash == std::string::npos) return {"", std::string(net_name)};
    return {std::string(net_name.substr(0, slash)), std::string(net_name.substr(slash + 1))};
}

struct DiffSuffixInfo {
    std::string base;
    bool is_pos = false;
};

std::optional<DiffSuffixInfo> split_diff_suffix(std::string_view net_name) {
    if (net_name.size() < 2) return std::nullopt;
    const auto [sheet, base_raw] = split_hierarchy(net_name);
    if (base_raw.size() < 2) return std::nullopt;
    const std::string prefix = sheet.empty() ? "" : (sheet + "/");

    auto make = [&](std::string_view stem, bool pos) -> DiffSuffixInfo {
        return {prefix + std::string(stem), pos};
    };

    const char last = base_raw.back();
    if (last == '+' || last == '-') return make(base_raw.substr(0, base_raw.size() - 1), last == '+');

    const std::string up = to_upper_ascii(base_raw);
    if (up.size() >= 3) {
        const std::string tail2 = up.substr(up.size() - 2);
        if (tail2 == "_P" || tail2 == "-P") return make(base_raw.substr(0, base_raw.size() - 2), true);
        if (tail2 == "_N" || tail2 == "-N") return make(base_raw.substr(0, base_raw.size() - 2), false);
        if (tail2 == "_T" || tail2 == "-T") return make(base_raw.substr(0, base_raw.size() - 2), true);
        if (tail2 == "_C" || tail2 == "-C") return make(base_raw.substr(0, base_raw.size() - 2), false);
    }
    if (up.size() >= 4 && (up.back() == 'P' || up.back() == 'N')) {
        const std::string stem_up = up.substr(0, up.size() - 1);
        if (stem_up.find("DQS") != std::string::npos || stem_up.find("CK") != std::string::npos ||
            stem_up.find("CLK") != std::string::npos || stem_up.find("TX") != std::string::npos ||
            stem_up.find("RX") != std::string::npos || stem_up.find("USB") != std::string::npos ||
            stem_up.find("LANE") != std::string::npos || stem_up.find("DIFF") != std::string::npos) {
            return make(base_raw.substr(0, base_raw.size() - 1), up.back() == 'P');
        }
    }
    return std::nullopt;
}

std::string canonical_pin_id(const KiCadPad& pad) {
    return pad.footprint_ref + "-" + pad.pad_number;
}

bool pin_spec_matches_pad(std::string_view spec, const KiCadPad& pad) {
    if (spec.empty()) return false;
    if (spec == pad.footprint_ref + "-" + pad.pad_number ||
        spec == pad.footprint_ref + "." + pad.pad_number ||
        spec == pad.footprint_ref + ":" + pad.pad_number) {
        return true;
    }
    return false;
}

const KiCadPad* find_pad_by_spec(const KiCadPcb& pcb, std::string_view spec, int* match_count = nullptr) {
    const KiCadPad* found = nullptr;
    int count = 0;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pin_spec_matches_pad(spec, pad)) {
                found = &pad;
                ++count;
            }
        }
    }
    if (match_count) *match_count = count;
    return (count == 1) ? found : nullptr;
}

std::string classify_two_pin_passive(const KiCadFootprint& fp) {
    const std::string ref = to_upper_ascii(trim_ws(fp.reference));
    if (ref.size() >= 3 && ref[0] == 'F' && ref[1] == 'B' && std::isdigit(static_cast<unsigned char>(ref[2]))) {
        return "ferrite_bead";
    }
    if (ref.size() >= 2 && std::isdigit(static_cast<unsigned char>(ref[1]))) {
        if (ref[0] == 'R') return "resistor";
        if (ref[0] == 'C') return "capacitor";
        if (ref[0] == 'L') return "inductor";
    }
    return {};
}

bool is_four_pin_cmc_ref(const KiCadFootprint& fp) {
    const std::string ref = to_upper_ascii(trim_ws(fp.reference));
    if (ref.size() >= 4 && starts_with(ref, "CMC") && std::isdigit(static_cast<unsigned char>(ref[3]))) return true;
    if (ref.size() >= 3 && starts_with(ref, "FL") && std::isdigit(static_cast<unsigned char>(ref[2]))) return true;
    if (ref.size() >= 2 && (ref[0] == 'T' || ref[0] == 'L') && std::isdigit(static_cast<unsigned char>(ref[1]))) {
        return true;
    }
    return false;
}

bool seg_intersect_strict(Vec2 a, Vec2 b, Vec2 c, Vec2 d) {
    const Vec2 ab = b - a;
    const Vec2 cd = d - c;
    const double det = cross(ab, cd);
    if (std::abs(det) <= 1e-9) return false;
    const double t = cross(c - a, cd) / det;
    const double u = cross(c - a, ab) / det;
    return t > 1e-6 && t < 1.0 - 1e-6 && u > 1e-6 && u < 1.0 - 1e-6;
}

// ---------------------------------------------------------------------------
// xSignal fields in configuration files and board properties
// ---------------------------------------------------------------------------

using XJsonVal = detail::JsonValue;

bool parse_document(std::string_view input, XJsonVal& root, std::vector<std::string>& errors) {
    std::string message;
    if (detail::StrictJsonParser(input).parse(root, message)) return true;
    errors.push_back(std::move(message));
    return false;
}

bool expect_str(const XJsonVal& v, const std::string& p, std::string& out, std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::String) {
        errs.push_back(p + ": expected string");
        return false;
    }
    out = v.str_val;
    return true;
}

bool expect_bool(const XJsonVal& v, const std::string& p, bool& out, std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Bool) {
        errs.push_back(p + ": expected boolean");
        return false;
    }
    out = v.bool_val;
    return true;
}

bool expect_nonneg_double(const XJsonVal& v, const std::string& p, std::optional<double>& out,
                          std::vector<std::string>& errs) {
    if (v.kind == XJsonVal::Kind::Null) {
        out = std::nullopt;
        return true;
    }
    if (v.kind != XJsonVal::Kind::Number || !std::isfinite(v.num_val) || v.num_val < 0.0) {
        errs.push_back(p + ": expected non-negative finite number");
        return false;
    }
    out = v.num_val;
    return true;
}

bool expect_str_list(const XJsonVal& v, const std::string& p, std::vector<std::string>& out,
                     std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Array) {
        errs.push_back(p + ": expected array of strings");
        return false;
    }
    out.clear();
    bool ok = true;
    for (std::size_t i = 0; i < v.arr_val.size(); ++i) {
        std::string item;
        if (expect_str(v.arr_val[i], p + "[" + std::to_string(i) + "]", item, errs)) out.push_back(std::move(item));
        else ok = false;
    }
    return ok;
}

void parse_budget_obj(const XJsonVal& v, const std::string& p, XSignalBudget& out, std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Object) {
        errs.push_back(p + ": expected budget object");
        return;
    }
    for (const auto& [k, fv] : v.obj_val) {
        const std::string fp = p + "." + k;
        if (k == "min_length_mm") expect_nonneg_double(fv, fp, out.min_length_mm, errs);
        else if (k == "max_length_mm") expect_nonneg_double(fv, fp, out.max_length_mm, errs);
        else if (k == "min_delay_ps") expect_nonneg_double(fv, fp, out.min_delay_ps, errs);
        else if (k == "max_delay_ps") expect_nonneg_double(fv, fp, out.max_delay_ps, errs);
        else if (k == "group_tolerance_mm") expect_nonneg_double(fv, fp, out.group_tolerance_mm, errs);
        else if (k == "group_tolerance_ps") expect_nonneg_double(fv, fp, out.group_tolerance_ps, errs);
        else if (k == "intra_pair_skew_mm") expect_nonneg_double(fv, fp, out.intra_pair_skew_mm, errs);
        else if (k == "intra_pair_skew_ps") expect_nonneg_double(fv, fp, out.intra_pair_skew_ps, errs);
        else errs.push_back(fp + ": unknown budget key '" + k + "'");
    }
    if (out.min_length_mm && out.max_length_mm && *out.min_length_mm > *out.max_length_mm) {
        errs.push_back(p + ": min_length_mm must not exceed max_length_mm");
    }
    if (out.min_delay_ps && out.max_delay_ps && *out.min_delay_ps > *out.max_delay_ps) {
        errs.push_back(p + ": min_delay_ps must not exceed max_delay_ps");
    }
}

void parse_xsignal_obj(const XJsonVal& v, const std::string& p, XSignalSpec& out, std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Object) {
        errs.push_back(p + ": expected xSignal object");
        return;
    }
    for (const auto& [k, fv] : v.obj_val) {
        const std::string fp = p + "." + k;
        if (k == "name") expect_str(fv, fp, out.name, errs);
        else if (k == "class" || k == "class_name") expect_str(fv, fp, out.class_name, errs);
        else if (k == "group" || k == "group_name") expect_str(fv, fp, out.group_name, errs);
        else if (k == "require_declared_delays") expect_bool(fv, fp, out.require_declared_delays, errs);
        else if (k == "ordered_nets") expect_str_list(fv, fp, out.ordered_nets, errs);
        else if (k == "start_pin") expect_str(fv, fp, out.start_pin, errs);
        else if (k == "end_pin") expect_str(fv, fp, out.end_pin, errs);
        else if (k == "diff_pair_name") expect_str(fv, fp, out.diff_pair_name, errs);
        else if (k == "mate_xsignal") expect_str(fv, fp, out.mate_xsignal, errs);
        else if (k == "polarity") {
            std::string ps;
            if (expect_str(fv, fp, ps, errs)) {
                auto pol = parse_xsignal_polarity(ps);
                if (!pol) errs.push_back(fp + ": invalid polarity '" + ps + "'");
                else out.polarity = *pol;
            }
        } else if (k == "start_package_delay_ps") {
            expect_nonneg_double(fv, fp, out.start_package_delay_ps, errs);
        } else if (k == "end_package_delay_ps") {
            expect_nonneg_double(fv, fp, out.end_package_delay_ps, errs);
        } else if (k == "budget") {
            parse_budget_obj(fv, fp, out.budget, errs);
        } else if (k == "min_length_mm") {
            expect_nonneg_double(fv, fp, out.budget.min_length_mm, errs);
        } else if (k == "max_length_mm") {
            expect_nonneg_double(fv, fp, out.budget.max_length_mm, errs);
        } else if (k == "min_delay_ps") {
            expect_nonneg_double(fv, fp, out.budget.min_delay_ps, errs);
        } else if (k == "max_delay_ps") {
            expect_nonneg_double(fv, fp, out.budget.max_delay_ps, errs);
        } else if (k == "group_tolerance_mm") {
            expect_nonneg_double(fv, fp, out.budget.group_tolerance_mm, errs);
        } else if (k == "group_tolerance_ps") {
            expect_nonneg_double(fv, fp, out.budget.group_tolerance_ps, errs);
        } else if (k == "intra_pair_skew_mm") {
            expect_nonneg_double(fv, fp, out.budget.intra_pair_skew_mm, errs);
        } else if (k == "intra_pair_skew_ps") {
            expect_nonneg_double(fv, fp, out.budget.intra_pair_skew_ps, errs);
        } else if (k == "series_components") {
            if (fv.kind != XJsonVal::Kind::Array) {
                errs.push_back(fp + ": expected array");
                continue;
            }
            out.series_components.clear();
            for (std::size_t si = 0; si < fv.arr_val.size(); ++si) {
                const auto& sc = fv.arr_val[si];
                const std::string sp = fp + "[" + std::to_string(si) + "]";
                XSignalSeriesComponentSpec comp;
                if (sc.kind == XJsonVal::Kind::String) {
                    comp.ref = sc.str_val;
                    if (comp.ref.empty()) errs.push_back(sp + ": expected non-empty component reference");
                    out.series_components.push_back(std::move(comp));
                    continue;
                }
                if (sc.kind != XJsonVal::Kind::Object) {
                    errs.push_back(sp + ": expected series component object or string ref");
                    continue;
                }
                for (const auto& [sk, sv] : sc.obj_val) {
                    const std::string skp = sp + "." + sk;
                    if (sk == "ref") expect_str(sv, skp, comp.ref, errs);
                    else if (sk == "kind") expect_str(sv, skp, comp.kind, errs);
                    else if (sk == "in_pin") expect_str(sv, skp, comp.in_pin, errs);
                    else if (sk == "out_pin") expect_str(sv, skp, comp.out_pin, errs);
                    else if (sk == "propagation_delay_ps") expect_nonneg_double(sv, skp, comp.propagation_delay_ps, errs);
                    else errs.push_back(skp + ": unknown series component key '" + sk + "'");
                }
                if (comp.ref.empty()) errs.push_back(sp + ".ref: expected non-empty component reference");
                out.series_components.push_back(std::move(comp));
            }
        } else {
            errs.push_back(fp + ": unknown xSignal key '" + k + "'");
        }
    }
    if (out.budget.min_length_mm && out.budget.max_length_mm && *out.budget.min_length_mm > *out.budget.max_length_mm)
        errs.push_back(p + ": min_length_mm must not exceed max_length_mm");
    if (out.budget.min_delay_ps && out.budget.max_delay_ps && *out.budget.min_delay_ps > *out.budget.max_delay_ps)
        errs.push_back(p + ": min_delay_ps must not exceed max_delay_ps");
    if (out.name.empty()) errs.push_back(p + ".name: expected non-empty xSignal name");
    if (out.start_pin.empty()) errs.push_back(p + ".start_pin: expected non-empty start_pin");
    if (out.end_pin.empty()) errs.push_back(p + ".end_pin: expected non-empty end_pin");
}

void parse_group_obj(const XJsonVal& v, const std::string& p, XSignalGroupSpec& out, std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Object) {
        errs.push_back(p + ": expected xSignal group object");
        return;
    }
    for (const auto& [k, fv] : v.obj_val) {
        const std::string fp = p + "." + k;
        if (k == "name") expect_str(fv, fp, out.name, errs);
        else if (k == "class" || k == "class_name") expect_str(fv, fp, out.class_name, errs);
        else if (k == "xsignals" || k == "xsignal_names") expect_str_list(fv, fp, out.xsignal_names, errs);
        else if (k == "target_length_mm") expect_nonneg_double(fv, fp, out.target_length_mm, errs);
        else if (k == "target_delay_ps") expect_nonneg_double(fv, fp, out.target_delay_ps, errs);
        else if (k == "tolerance_mm") expect_nonneg_double(fv, fp, out.tolerance_mm, errs);
        else if (k == "tolerance_ps") expect_nonneg_double(fv, fp, out.tolerance_ps, errs);
        else if (k == "intra_pair_skew_mm") expect_nonneg_double(fv, fp, out.intra_pair_skew_mm, errs);
        else if (k == "intra_pair_skew_ps") expect_nonneg_double(fv, fp, out.intra_pair_skew_ps, errs);
        else if (k == "time_matching") expect_bool(fv, fp, out.time_matching, errs);
        else errs.push_back(fp + ": unknown xSignal group key '" + k + "'");
    }
    if (out.name.empty()) errs.push_back(p + ".name: expected non-empty group name");
}

void parse_discovery_obj(const XJsonVal& v, const std::string& p, XSignalDiscoverySpec& out,
                         std::vector<std::string>& errs) {
    if (v.kind != XJsonVal::Kind::Object) {
        errs.push_back(p + ": expected xSignal discovery object");
        return;
    }
    for (const auto& [k, fv] : v.obj_val) {
        const std::string fp = p + "." + k;
        if (k == "name_prefix") expect_str(fv, fp, out.name_prefix, errs);
        else if (k == "class" || k == "class_name") expect_str(fv, fp, out.class_name, errs);
        else if (k == "group" || k == "group_name") expect_str(fv, fp, out.group_name, errs);
        else if (k == "source_component") expect_str(fv, fp, out.source_component, errs);
        else if (k == "destination_component") expect_str(fv, fp, out.destination_component, errs);
        else if (k == "source_pins") expect_str_list(fv, fp, out.source_pins, errs);
        else if (k == "destination_pins") expect_str_list(fv, fp, out.destination_pins, errs);
        else if (k == "discover_diff_pairs") expect_bool(fv, fp, out.discover_diff_pairs, errs);
        else if (k == "max_series_hops") {
            if (fv.kind != XJsonVal::Kind::Number || !fv.is_int || fv.int_val < 0 || fv.int_val > 32) {
                errs.push_back(fp + ": expected integer in [0, 32]");
            } else {
                out.max_series_hops = static_cast<int>(fv.int_val);
            }
        } else if (k == "budget") {
            parse_budget_obj(fv, fp, out.budget, errs);
        } else if (k == "component_delays_ps" || k == "package_delays_ps") {
            if (fv.kind != XJsonVal::Kind::Object) {
                errs.push_back(fp + ": expected object mapping ref to delay_ps");
                continue;
            }
            auto& dst = (k == "component_delays_ps") ? out.component_delays_ps : out.package_delays_ps;
            for (const auto& [key, value] : fv.obj_val) {
                std::optional<double> dval;
                if (expect_nonneg_double(value, fp + "." + key, dval, errs) && dval) {
                    dst[key] = *dval;
                }
            }
        } else {
            errs.push_back(fp + ": unknown xSignal discovery key '" + k + "'");
        }
    }
    if (out.source_component.empty() && out.source_pins.empty()) {
        errs.push_back(p + ": specify source_component or source_pins");
    }
    if (out.destination_component.empty() && out.destination_pins.empty()) {
        errs.push_back(p + ": specify destination_component or destination_pins");
    }
}

double canonical_number(double value) {
    return value == 0.0 ? 0.0 : value;
}

void write_budget_json(std::ostringstream& os, const XSignalBudget& b) {
    os << "{";
    bool first = true;
    auto put = [&](const char* key, const std::optional<double>& val) {
        if (!val) return;
        if (!first) os << ", ";
        first = false;
        os << "\"" << key << "\": " << canonical_number(*val);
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
}

std::string serialize_one_xsignal(const XSignalSpec& xs) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10);
    os << "{\"name\": " << json_escape(xs.name);
    if (!xs.class_name.empty()) os << ", \"class_name\": " << json_escape(xs.class_name);
    if (!xs.group_name.empty()) os << ", \"group_name\": " << json_escape(xs.group_name);
    os << ", \"start_pin\": " << json_escape(xs.start_pin);
    os << ", \"end_pin\": " << json_escape(xs.end_pin);
    if (!xs.diff_pair_name.empty()) os << ", \"diff_pair_name\": " << json_escape(xs.diff_pair_name);
    if (xs.polarity != XSignalPolarity::SingleEnded) {
        os << ", \"polarity\": " << json_escape(xsignal_polarity_name(xs.polarity));
    }
    if (!xs.mate_xsignal.empty()) os << ", \"mate_xsignal\": " << json_escape(xs.mate_xsignal);
    if (xs.start_package_delay_ps) os << ", \"start_package_delay_ps\": " << canonical_number(*xs.start_package_delay_ps);
    if (xs.end_package_delay_ps) os << ", \"end_package_delay_ps\": " << canonical_number(*xs.end_package_delay_ps);
    if (xs.require_declared_delays) os << ", \"require_declared_delays\": true";
    if (!xs.ordered_nets.empty()) {
        os << ", \"ordered_nets\": [";
        for (std::size_t i = 0; i < xs.ordered_nets.size(); ++i) {
            if (i) os << ", ";
            os << json_escape(xs.ordered_nets[i]);
        }
        os << "]";
    }
    if (!xs.series_components.empty()) {
        os << ", \"series_components\": [";
        for (std::size_t i = 0; i < xs.series_components.size(); ++i) {
            if (i > 0) os << ", ";
            const auto& sc = xs.series_components[i];
            os << "{\"ref\": " << json_escape(sc.ref) << ", \"kind\": " << json_escape(sc.kind);
            if (!sc.in_pin.empty()) os << ", \"in_pin\": " << json_escape(sc.in_pin);
            if (!sc.out_pin.empty()) os << ", \"out_pin\": " << json_escape(sc.out_pin);
            if (sc.propagation_delay_ps) {
                os << ", \"propagation_delay_ps\": " << canonical_number(*sc.propagation_delay_ps);
            }
            os << "}";
        }
        os << "]";
    }
    if (!xs.budget.empty()) {
        os << ", \"budget\": ";
        write_budget_json(os, xs.budget);
    }
    os << "}";
    return os.str();
}

std::string serialize_one_group(const XSignalGroupSpec& g) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10);
    os << "{\"name\": " << json_escape(g.name);
    if (!g.class_name.empty()) os << ", \"class_name\": " << json_escape(g.class_name);
    os << ", \"xsignal_names\": [";
    for (std::size_t i = 0; i < g.xsignal_names.size(); ++i) {
        if (i > 0) os << ", ";
        os << json_escape(g.xsignal_names[i]);
    }
    os << "]";
    if (g.target_length_mm) os << ", \"target_length_mm\": " << canonical_number(*g.target_length_mm);
    if (g.target_delay_ps) os << ", \"target_delay_ps\": " << canonical_number(*g.target_delay_ps);
    if (g.tolerance_mm) os << ", \"tolerance_mm\": " << canonical_number(*g.tolerance_mm);
    if (g.tolerance_ps) os << ", \"tolerance_ps\": " << canonical_number(*g.tolerance_ps);
    if (g.intra_pair_skew_mm) os << ", \"intra_pair_skew_mm\": " << canonical_number(*g.intra_pair_skew_mm);
    if (g.intra_pair_skew_ps) os << ", \"intra_pair_skew_ps\": " << canonical_number(*g.intra_pair_skew_ps);
    if (g.time_matching) os << ", \"time_matching\": true";
    os << "}";
    return os.str();
}

std::string serialize_one_discovery(const XSignalDiscoverySpec& d) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10);
    os << "{";
    bool first = true;
    auto sep = [&]() {
        if (!first) os << ", ";
        first = false;
    };
    if (!d.name_prefix.empty()) {
        sep();
        os << "\"name_prefix\": " << json_escape(d.name_prefix);
    }
    if (!d.class_name.empty()) {
        sep();
        os << "\"class_name\": " << json_escape(d.class_name);
    }
    if (!d.group_name.empty()) {
        sep();
        os << "\"group_name\": " << json_escape(d.group_name);
    }
    if (!d.source_component.empty()) {
        sep();
        os << "\"source_component\": " << json_escape(d.source_component);
    }
    if (!d.destination_component.empty()) {
        sep();
        os << "\"destination_component\": " << json_escape(d.destination_component);
    }
    if (!d.source_pins.empty()) {
        sep();
        os << "\"source_pins\": [";
        for (std::size_t i = 0; i < d.source_pins.size(); ++i) {
            if (i > 0) os << ", ";
            os << json_escape(d.source_pins[i]);
        }
        os << "]";
    }
    if (!d.destination_pins.empty()) {
        sep();
        os << "\"destination_pins\": [";
        for (std::size_t i = 0; i < d.destination_pins.size(); ++i) {
            if (i > 0) os << ", ";
            os << json_escape(d.destination_pins[i]);
        }
        os << "]";
    }
    if (!d.component_delays_ps.empty()) {
        sep();
        os << "\"component_delays_ps\": {";
        bool cf = true;
        for (const auto& [k, v] : d.component_delays_ps) {
            if (!cf) os << ", ";
            cf = false;
            os << json_escape(k) << ": " << canonical_number(v);
        }
        os << "}";
    }
    if (!d.package_delays_ps.empty()) {
        sep();
        os << "\"package_delays_ps\": {";
        bool pf = true;
        for (const auto& [k, v] : d.package_delays_ps) {
            if (!pf) os << ", ";
            pf = false;
            os << json_escape(k) << ": " << canonical_number(v);
        }
        os << "}";
    }
    if (!d.budget.empty()) {
        sep();
        os << "\"budget\": ";
        write_budget_json(os, d.budget);
    }
    if (!d.discover_diff_pairs) {
        sep();
        os << "\"discover_diff_pairs\": false";
    }
    if (d.max_series_hops != 6) {
        sep();
        os << "\"max_series_hops\": " << d.max_series_hops;
    }
    os << "}";
    return os.str();
}

// ---------------------------------------------------------------------------
// Exact 3D copper graph for one xSignal path measurement
// ---------------------------------------------------------------------------

enum class XEdgeKind { Segment, ArcChord, Via, SeriesBridge };

struct XGraphPad {
    const KiCadPad* pad = nullptr;
    std::string pin_id;
    std::vector<int> layer_indices;
    Shape shape;
};

struct XGraphEdge {
    std::size_t u = 0;
    std::size_t v = 0;
    XEdgeKind kind = XEdgeKind::Segment;
    double length_um = 0.0;
    double delay_ps = 0.0;
    double effective_er = 0.0;
    std::string topology;
    std::string net_name;
    int layer_idx = -1;
    Vec2 via_pos;
    Vec2 a, b;
    double width_um = 0;
    std::string_view uuid;
    std::string series_ref;
    std::string series_kind;
    std::string in_pin;
    std::string out_pin;
    std::string in_net;
    std::string out_net;
    bool delay_declared = false;
};

struct XCopperGraph {
    std::vector<XGraphPad> pads;
    std::vector<XGraphEdge> edges;
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> adj;

    std::size_t add_edge(XGraphEdge e) {
        const std::size_t id = edges.size();
        const std::size_t u = e.u;
        const std::size_t v = e.v;
        edges.push_back(std::move(e));
        adj[u].emplace_back(v, id);
        adj[v].emplace_back(u, id);
        return id;
    }
};

bool int_vec_has(const std::vector<int>& v, int x) {
    return std::find(v.begin(), v.end(), x) != v.end();
}

XSignalFinding make_finding(XSignalFindingKind kind, std::string severity, std::string xsignal_name,
                            std::string message) {
    XSignalFinding f;
    f.kind = kind;
    f.code = xsignal_finding_kind_name(kind);
    f.severity = std::move(severity);
    f.xsignal_name = std::move(xsignal_name);
    f.message = std::move(message);
    return f;
}

XSignalMeasurement measure_one_xsignal(const KiCadPcb& pcb, const XSignalSpec& spec,
                                       const StackupDelayModel& delay_model,
                                       const std::vector<SeriesPassiveLink>& all_series_links,
                                       const XSignalAuditOptions& options,
                                       std::vector<XSignalFinding>& out_findings) {
    XSignalMeasurement meas;
    meas.name = spec.name;
    meas.class_name = spec.class_name;
    meas.group_name = spec.group_name;
    meas.start_pin = spec.start_pin;
    meas.end_pin = spec.end_pin;
    meas.diff_pair_name = spec.diff_pair_name;
    meas.polarity = spec.polarity;
    meas.mate_xsignal = spec.mate_xsignal;
    meas.delay_model = delay_model.status_name();

    int start_matches = 0;
    int end_matches = 0;
    const KiCadPad* start_pad = find_pad_by_spec(pcb, spec.start_pin, &start_matches);
    const KiCadPad* end_pad = find_pad_by_spec(pcb, spec.end_pin, &end_matches);
    if (start_pad && start_pad == end_pad) {
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "The start and end pins refer to the same pad."));
        return meas;
    }
    if (!start_pad || !end_pad) {
        meas.status = "unassessed";
        std::string msg = !start_pad
            ? ("Start pin '" + spec.start_pin + "' was not found uniquely on the board.")
            : ("End pin '" + spec.end_pin + "' was not found uniquely on the board.");
        meas.notes.push_back(msg);
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name, std::move(msg)));
        return meas;
    }

    // Collect the nets and series bridges belonging to this xSignal.
    std::set<std::string> net_set;
    if (!start_pad->net_name.empty()) net_set.insert(start_pad->net_name);
    if (!end_pad->net_name.empty()) net_set.insert(end_pad->net_name);

    struct ResolvedSeriesBridge {
        std::string ref;
        std::string kind;
        const KiCadPad* pad_a = nullptr;
        const KiCadPad* pad_b = nullptr;
        std::optional<double> delay_ps;
    };
    std::vector<ResolvedSeriesBridge> bridges;

    auto find_fp = [&](std::string_view ref) -> const KiCadFootprint* {
        for (const auto& fp : pcb.footprints) {
            if (fp.reference == ref) return &fp;
        }
        return nullptr;
    };

    if (!spec.series_components.empty()) {
        std::set<std::string> seen;
        for (const auto& sc : spec.series_components) {
            if (!seen.insert(sc.ref).second) {
                out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                                    "The path repeats the series part " + sc.ref + "."));
                return meas;
            }
            const KiCadFootprint* fp = find_fp(sc.ref);
            if (!fp) {
                meas.status = "unassessed";
                std::string msg = "Series component '" + sc.ref + "' was not found on the board.";
                meas.notes.push_back(msg);
                auto f = make_finding(XSignalFindingKind::Unassessed, "error", spec.name, std::move(msg));
                f.component = sc.ref;
                out_findings.push_back(std::move(f));
                return meas;
            }
            const KiCadPad* pa = nullptr;
            const KiCadPad* pb = nullptr;
            if (!sc.in_pin.empty() && !sc.out_pin.empty()) {
                for (const auto& p : fp->pads) {
                    if (p.pad_number == sc.in_pin) pa = &p;
                    if (p.pad_number == sc.out_pin) pb = &p;
                }
            } else if (fp->pads.size() == 2) {
                pa = &fp->pads[0];
                pb = &fp->pads[1];
            } else {
                // Four-pin choke without explicit pin numbers: add matching discovered links on this ref.
                bool added_any = false;
                for (const auto& lk : all_series_links) {
                    if (lk.footprint_ref != sc.ref) continue;
                    const KiCadPad* la = nullptr;
                    const KiCadPad* lb = nullptr;
                    for (const auto& p : fp->pads) {
                        if (p.pad_number == lk.pad_a_number) la = &p;
                        if (p.pad_number == lk.pad_b_number) lb = &p;
                    }
                    if (la && lb) {
                        bridges.push_back({sc.ref, lk.kind, la, lb, sc.propagation_delay_ps});
                        if (!la->net_name.empty()) net_set.insert(la->net_name);
                        if (!lb->net_name.empty()) net_set.insert(lb->net_name);
                        added_any = true;
                    }
                }
                if (added_any) continue;
            }
            if (!pa || !pb || pa == pb) {
                meas.status = "unassessed";
                std::string msg = "Series component '" + sc.ref + "' does not have valid in/out pads.";
                meas.notes.push_back(msg);
                auto f = make_finding(XSignalFindingKind::Unassessed, "error", spec.name, std::move(msg));
                f.component = sc.ref;
                out_findings.push_back(std::move(f));
                return meas;
            }
            std::string ckind = sc.kind;
            if (ckind.empty() || ckind == "series_passive") {
                const std::string auto_kind = classify_two_pin_passive(*fp);
                if (!auto_kind.empty()) ckind = auto_kind;
                else if (is_four_pin_cmc_ref(*fp)) ckind = "common_mode_choke";
            }
            bridges.push_back({sc.ref, ckind, pa, pb, sc.propagation_delay_ps});
            if (!pa->net_name.empty()) net_set.insert(pa->net_name);
            if (!pb->net_name.empty()) net_set.insert(pb->net_name);
        }
    } else if (start_pad->net_name != end_pad->net_name && !start_pad->net_name.empty()) {
        // Automatically traverse series passive links between start net and end net when none are listed.
        std::set<std::string> visited_nets{start_pad->net_name};
        std::queue<std::string> q;
        q.push(start_pad->net_name);
        while (!q.empty()) {
            const std::string cur = q.front();
            q.pop();
            for (const auto& lk : all_series_links) {
                if (lk.net_a == cur && !visited_nets.count(lk.net_b)) {
                    visited_nets.insert(lk.net_b);
                    q.push(lk.net_b);
                } else if (lk.net_b == cur && !visited_nets.count(lk.net_a)) {
                    visited_nets.insert(lk.net_a);
                    q.push(lk.net_a);
                }
            }
        }
        net_set.insert(visited_nets.begin(), visited_nets.end());
        for (const auto& lk : all_series_links) {
            if (!net_set.count(lk.net_a) || !net_set.count(lk.net_b)) continue;
            const KiCadFootprint* fp = find_fp(lk.footprint_ref);
            if (!fp) continue;
            const KiCadPad* pa = nullptr;
            const KiCadPad* pb = nullptr;
            for (const auto& p : fp->pads) {
                if (p.pad_number == lk.pad_a_number) pa = &p;
                if (p.pad_number == lk.pad_b_number) pb = &p;
            }
            if (pa && pb) bridges.push_back({lk.footprint_ref, lk.kind, pa, pb, std::nullopt});
        }
    }

    // Build exact split copper graph across all nets in net_set.
    std::map<std::string, int> layer_to_idx;
    for (std::size_t i = 0; i < delay_model.copper_layers.size(); ++i) {
        layer_to_idx[delay_model.copper_layers[i]] = static_cast<int>(i);
    }

    XCopperGraph g;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!net_set.count(pad.net_name)) continue;
            XGraphPad gp;
            gp.pad = &pad;
            gp.pin_id = canonical_pin_id(pad);
            for (const auto& ln : pad.copper_layers) {
                auto it = layer_to_idx.find(ln);
                if (it != layer_to_idx.end()) gp.layer_indices.push_back(it->second);
            }
            gp.shape = pad.copper_shape_world();
            g.pads.push_back(std::move(gp));
        }
    }
    std::sort(g.pads.begin(), g.pads.end(), [](const XGraphPad& a, const XGraphPad& b) {
        if (a.pin_id != b.pin_id) return a.pin_id < b.pin_id;
        return std::tie(a.pad->net_name, a.pad->position_um.x, a.pad->position_um.y) <
               std::tie(b.pad->net_name, b.pad->position_um.x, b.pad->position_um.y);
    });
    g.adj.resize(g.pads.size());

    auto find_pad_node = [&](const KiCadPad* target) -> std::size_t {
        for (std::size_t i = 0; i < g.pads.size(); ++i) {
            if (g.pads[i].pad == target) return i;
        }
        return std::numeric_limits<std::size_t>::max();
    };

    const int n_layers = static_cast<int>(delay_model.copper_layers.size());
    for (const auto& net_name : net_set) {
        std::vector<std::size_t> net_pad_ids;
        for (std::size_t pi = 0; pi < g.pads.size(); ++pi) {
            if (g.pads[pi].pad->net_name == net_name) net_pad_ids.push_back(pi);
        }

        struct RawSeg {
            int layer_idx = -1;
            double width_um = 0.0;
            Vec2 a;
            Vec2 b;
            double len_scale = 1.0;
            bool is_arc = false;
            std::string_view uuid;
        };
        std::vector<RawSeg> raw_segs;
        std::map<int, std::vector<Vec2>> raw_pts;
        std::set<std::tuple<int, double, double>> arc_interiors;

        for (const auto* seg : pcb.segments_on_net(net_name)) {
            if (seg->length_um() <= 1e-3) continue;
            auto lit = layer_to_idx.find(seg->layer);
            if (lit == layer_to_idx.end()) continue;
            raw_segs.push_back({lit->second, seg->width_um, seg->start_um, seg->end_um, 1.0, false, seg->uuid});
            raw_pts[lit->second].push_back(seg->start_um);
            raw_pts[lit->second].push_back(seg->end_um);
        }
        for (const auto* arc : pcb.arcs_on_net(net_name)) {
            auto lit = layer_to_idx.find(arc->layer);
            if (lit == layer_to_idx.end()) continue;
            const auto chords = arc->chords(false);
            double csum = 0.0;
            for (const auto& ch : chords) csum += ch.length_um();
            const double sc = (csum > 1e-6) ? (arc->length_um() / csum) : 1.0;
            for (const auto& ch : chords) {
                if (ch.length_um() <= 1e-3) continue;
                if (&ch != &chords.front())
                    arc_interiors.emplace(lit->second, ch.start_um.x, ch.start_um.y);
                raw_segs.push_back({lit->second, ch.width_um, ch.start_um, ch.end_um, sc, true, arc->uuid});
                raw_pts[lit->second].push_back(ch.start_um);
                raw_pts[lit->second].push_back(ch.end_um);
            }
        }

        std::map<int, std::vector<std::pair<Vec2, std::size_t>>> net_layer_nodes;
        auto node_for = [&](int layer, Vec2 pos) -> std::size_t {
            for (std::size_t pi : net_pad_ids) {
                // Match the length tuner. A chord vertex inside a pad is not an endpoint.
                if (arc_interiors.count({layer, pos.x, pos.y}) &&
                    norm(pos - g.pads[pi].pad->position_um) > kGraphTouchUm) continue;
                if (int_vec_has(g.pads[pi].layer_indices, layer) &&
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
                raw_pts[l].push_back(via->position_um);
                if (l > l_min) {
                    const std::size_t na = node_for(l - 1, via->position_um);
                    const std::size_t nb = node_for(l, via->position_um);
                    if (na != nb) {
                        const auto lo_hi = std::minmax(na, nb);
                        if (added_via_gaps.insert({l - 1, lo_hi.first, lo_hi.second}).second) {
                            const auto [vlen, vps] = delay_model.via_gap_len_um_and_delay_ps(l - 1);
                            XGraphEdge ve;
                            ve.u = na;
                            ve.v = nb;
                            ve.kind = XEdgeKind::Via;
                            ve.length_um = vlen;
                            ve.delay_ps = vps;
                            ve.net_name = net_name;
                            ve.layer_idx = l - 1;
                            ve.via_pos = via->position_um;
                            ve.a = ve.b = via->position_um;
                            ve.uuid = via->uuid;
                            g.add_edge(std::move(ve));
                        }
                    }
                }
            }
        }

        for (std::size_t i = 0; i < raw_segs.size(); ++i) {
            const auto& s = raw_segs[i];
            const Vec2 d = s.b - s.a;
            const double d2 = dot(d, d);
            if (d2 <= 1e-6) continue;
            for (std::size_t pi : net_pad_ids) {
                if (!int_vec_has(g.pads[pi].layer_indices, s.layer_idx)) continue;
                const double t = std::clamp(dot(g.pads[pi].pad->position_um - s.a, d) / d2, 0.0, 1.0);
                const Vec2 foot = s.a + d * t;
                if (s.is_arc && (t == 0.0 || t == 1.0)) continue;
                if (dist_point_shape(foot, g.pads[pi].shape) <= kGraphTouchUm) {
                    raw_pts[s.layer_idx].push_back(foot);
                }
            }
            for (std::size_t j = 0; j < i; ++j) {
                const auto& r = raw_segs[j];
                if (r.layer_idx != s.layer_idx) continue;
                const Vec2 e = r.b - r.a;
                const double det = cross(d, e);
                if (std::abs(det) <= 1e-9) continue;
                const double t = cross(r.a - s.a, e) / det;
                const double u = cross(r.a - s.a, d) / det;
                if (t > 1e-6 && t < 1.0 - 1e-6 && u > 1e-6 && u < 1.0 - 1e-6) {
                    raw_pts[s.layer_idx].push_back(s.a + d * t);
                }
            }
        }

        std::map<int, std::vector<Vec2>> kept_pts;
        std::map<int, std::vector<std::size_t>> pt_nodes;
        for (auto& [layer, pts] : raw_pts) {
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

        struct Acc {
            std::string_view uuid;
            double width_um = 0.0;
            double len_scale = 1.0;
            bool is_arc = false;
        };
        std::map<std::tuple<int, std::size_t, std::size_t>, Acc> intervals;
        for (const auto& s : raw_segs) {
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
            for (std::size_t ci = 1; ci < cuts.size(); ++ci) {
                const std::size_t ia = cuts[ci - 1].second;
                const std::size_t ib = cuts[ci].second;
                if (ia == ib) continue;
                if (norm(pts[ib] - pts[ia]) <= 1e-3) continue;
                const auto lo_hi = std::minmax(ia, ib);
                auto& acc = intervals[{s.layer_idx, lo_hi.first, lo_hi.second}];
                if (s.width_um > acc.width_um) acc.uuid = s.uuid;
                acc.width_um = std::max(acc.width_um, s.width_um);
                acc.len_scale = s.len_scale;
                acc.is_arc = acc.is_arc || s.is_arc;
            }
        }

        for (const auto& [key, acc] : intervals) {
            const auto [layer, ia, ib] = key;
            const std::size_t na = pt_nodes[layer][ia];
            const std::size_t nb = pt_nodes[layer][ib];
            if (na == nb) continue;
            const double len_um = norm(kept_pts[layer][ib] - kept_pts[layer][ia]) * acc.len_scale;
            double er_eff = delay_model.track_effective_er(layer, acc.width_um);
            double ps_per_um = delay_model.track_ps_per_um(layer, acc.width_um);
            const auto profile = options.profiles.find({net_name, delay_model.copper_layers[layer]});
            if (profile != options.profiles.end()) {
                const auto& p = profile->second;
                if (std::abs(p.width_um - acc.width_um) > 1e-6 || !std::isfinite(p.ps_per_mm) ||
                    !(p.ps_per_mm > 0) || !std::isfinite(p.width_um) || !(p.effective_er >= 1)) {
                    out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                                        "Stale or incomplete trace profile for " + net_name));
                    return meas;
                }
                meas.delay_model = "stackup_profile";
                ps_per_um = p.ps_per_mm / 1000;
                er_eff = p.effective_er;
            }

            XGraphEdge ce;
            ce.a = kept_pts[layer][ia];
            ce.b = kept_pts[layer][ib];
            ce.width_um = acc.width_um;
            ce.uuid = acc.uuid;
            ce.u = na;
            ce.v = nb;
            ce.kind = acc.is_arc ? XEdgeKind::ArcChord : XEdgeKind::Segment;
            ce.length_um = len_um;
            ce.delay_ps = len_um * ps_per_um;
            ce.effective_er = er_eff;
            ce.topology = delay_model.track_topology(layer);
            ce.net_name = net_name;
            ce.layer_idx = layer;
            g.add_edge(std::move(ce));
        }
    }

    // Add series passive bridge edges.
    for (const auto& br : bridges) {
        const std::size_t na = find_pad_node(br.pad_a);
        const std::size_t nb = find_pad_node(br.pad_b);
        if (na >= g.pads.size() || nb >= g.pads.size() || na == nb) continue;
        XGraphEdge se;
        se.u = na;
        se.v = nb;
        se.kind = XEdgeKind::SeriesBridge;
        se.length_um = 0.0;
        se.delay_ps = br.delay_ps.value_or(0.0);
        se.series_ref = br.ref;
        se.series_kind = br.kind;
        se.in_pin = br.pad_a->pad_number;
        se.out_pin = br.pad_b->pad_number;
        se.in_net = br.pad_a->net_name;
        se.out_net = br.pad_b->net_name;
        se.delay_declared = br.delay_ps && std::isfinite(*br.delay_ps) && *br.delay_ps >= 0;
        g.add_edge(std::move(se));
    }

    for (auto& nbrs : g.adj) std::sort(nbrs.begin(), nbrs.end());

    const std::size_t start_node = find_pad_node(start_pad);
    const std::size_t end_node = find_pad_node(end_pad);
    constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    if (start_node == kNone || end_node == kNone) {
        meas.status = "unassessed";
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "Start or end pad has no assigned net."));
        return meas;
    }

    if (g.adj.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        meas.status = "unassessed";
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "Too many copper nodes to measure the xSignal."));
        return meas;
    }

    // BFS to find shortest path and detect copper loops / ambiguous branches on the path component.
    std::vector<std::size_t> parent_node(g.adj.size(), kNone);
    std::vector<std::size_t> parent_edge(g.adj.size(), kNone);
    std::queue<std::size_t> q;
    parent_node[start_node] = start_node;
    q.push(start_node);
    bool component_has_loop = false;
    while (!q.empty()) {
        const std::size_t u = q.front();
        q.pop();
        for (const auto& [v, eid] : g.adj[u]) {
            if (eid == parent_edge[u]) continue;
            if (parent_node[v] != kNone) {
                component_has_loop = true;
                continue;
            }
            parent_node[v] = u;
            parent_edge[v] = eid;
            q.push(v);
        }
    }

    if (parent_node[end_node] == kNone) {
        meas.connected = false;
        meas.status = "fail";
        std::string msg = "No continuous copper path from " + spec.start_pin + " to " + spec.end_pin + ".";
        meas.notes.push_back(msg);
        out_findings.push_back(make_finding(XSignalFindingKind::OpenPath, "error", spec.name, std::move(msg)));
        return meas;
    }

    meas.connected = true;
    if (component_has_loop) {
        meas.ambiguous_branch = true;
        std::string msg = "Ambiguous copper loop or parallel branch between " + spec.start_pin + " and " + spec.end_pin + ".";
        meas.notes.push_back(msg);
        out_findings.push_back(make_finding(XSignalFindingKind::AmbiguousBranch, "error", spec.name, std::move(msg)));
    }

    // Reconstruct ordered path from start_node to end_node.
    std::vector<std::pair<std::size_t, std::size_t>> node_edge_seq;  // (from_node, edge_id)
    for (std::size_t cur = end_node; cur != start_node; cur = parent_node[cur]) {
        node_edge_seq.emplace_back(parent_node[cur], parent_edge[cur]);
    }
    std::reverse(node_edge_seq.begin(), node_edge_seq.end());

    // Accumulate net segments, vias, and series passives along the ordered path.
    struct SegAgg {
        std::string topology;
        double er_weighted_sum = 0.0;
        double len_um = 0.0;
        double delay_ps = 0.0;
        int count = 0;
    };
    std::map<std::pair<std::string, std::string>, SegAgg> seg_by_net_layer;
    std::vector<std::string> net_order;
    push_unique_str(net_order, start_pad->net_name);

    // Group contiguous via gap edges at the same via location.
    struct ActiveVia {
        bool active = false;
        std::string net_name;
        Vec2 pos;
        int min_l = 0;
        int max_l = 0;
        double len_um = 0.0;
        double delay_ps = 0.0;
    };
    ActiveVia cur_via;
    auto flush_via = [&]() {
        if (!cur_via.active) return;
        XSignalViaBreakdown vb;
        vb.net_name = cur_via.net_name;
        vb.position_um = cur_via.pos;
        vb.from_layer = delay_model.copper_layers[static_cast<std::size_t>(cur_via.min_l)];
        vb.to_layer = delay_model.copper_layers[static_cast<std::size_t>(cur_via.max_l)];
        vb.barrel_length_mm = cur_via.len_um / 1000.0;
        vb.barrel_delay_ps = cur_via.delay_ps;
        meas.via_barrel_length_mm += vb.barrel_length_mm;
        meas.via_barrel_delay_ps += vb.barrel_delay_ps;
        meas.vias.push_back(std::move(vb));
        cur_via = ActiveVia{};
    };

    for (const auto& [from_node, eid] : node_edge_seq) {
        const auto& e = g.edges[eid];
        if (options.retain_path) {
            const bool forward = e.u == from_node;
            const bool via = e.kind == XEdgeKind::Via;
            const bool bridge = e.kind == XEdgeKind::SeriesBridge;
            const auto pad = [&](std::size_t node) {
                return node < g.pads.size() ? g.pads[node].pad->uuid : std::string{};
            };
            const auto layer = [&](bool upper) {
                return bridge ? std::string{} : delay_model.copper_layers.at(e.layer_idx + (via && upper));
            };
            using Kind = XSignalStep::Kind;
            meas.path.push_back({bridge ? Kind::Bridge : via ? Kind::Via : Kind::Trace,
                                 forward ? e.a : e.b, forward ? e.b : e.a,
                                 layer(!forward), layer(forward), std::string(e.uuid), e.width_um,
                                 e.length_um / 1000, e.delay_ps, pad(from_node), pad(forward ? e.v : e.u)});
        }
        if (!e.net_name.empty()) push_unique_str(net_order, e.net_name);

        if (e.kind == XEdgeKind::Via) {
            const int l_lo = e.layer_idx;
            const int l_hi = e.layer_idx + 1;
            if (cur_via.active && cur_via.net_name == e.net_name && norm(cur_via.pos - e.via_pos) <= kGraphTouchUm) {
                cur_via.min_l = std::min(cur_via.min_l, l_lo);
                cur_via.max_l = std::max(cur_via.max_l, l_hi);
                cur_via.len_um += e.length_um;
                cur_via.delay_ps += e.delay_ps;
            } else {
                flush_via();
                cur_via.active = true;
                cur_via.net_name = e.net_name;
                cur_via.pos = e.via_pos;
                cur_via.min_l = l_lo;
                cur_via.max_l = l_hi;
                cur_via.len_um = e.length_um;
                cur_via.delay_ps = e.delay_ps;
            }
            continue;
        }
        flush_via();

        if (e.kind == XEdgeKind::Segment || e.kind == XEdgeKind::ArcChord) {
            const std::string& lname = delay_model.copper_layers[static_cast<std::size_t>(e.layer_idx)];
            auto& agg = seg_by_net_layer[{e.net_name, lname}];
            agg.topology = e.topology;
            agg.er_weighted_sum += e.effective_er * e.length_um;
            agg.len_um += e.length_um;
            agg.delay_ps += e.delay_ps;
            ++agg.count;
            meas.copper_length_mm += e.length_um / 1000.0;
            meas.copper_delay_ps += e.delay_ps;
        } else if (e.kind == XEdgeKind::SeriesBridge) {
            XSignalSeriesBreakdown sb;
            sb.ref = e.series_ref;
            sb.kind = e.series_kind;
            const bool forward = (from_node == e.u);
            sb.in_pin = forward ? e.in_pin : e.out_pin;
            sb.out_pin = forward ? e.out_pin : e.in_pin;
            sb.in_net = forward ? e.in_net : e.out_net;
            sb.out_net = forward ? e.out_net : e.in_net;
            sb.propagation_delay_ps = e.delay_ps;
            sb.delay_declared = e.delay_declared;
            push_unique_str(net_order, sb.in_net);
            push_unique_str(net_order, sb.out_net);
            meas.series_delay_ps += sb.propagation_delay_ps;
            if (options.flag_missing_component_delays && !sb.delay_declared) {
                auto f = make_finding(
                    XSignalFindingKind::MissingComponentDelay, "warning", spec.name,
                    "Series component '" + sb.ref + "' has no declared propagation_delay_ps.");
                f.component = sb.ref;
                out_findings.push_back(std::move(f));
            }
            meas.series_components.push_back(std::move(sb));
        }
    }
    flush_via();

    if (!spec.series_components.empty() &&
        !std::equal(spec.series_components.begin(), spec.series_components.end(),
                    meas.series_components.begin(), meas.series_components.end(), [](const auto& requested, const auto& actual) {
                        return requested.ref == actual.ref &&
                               (requested.in_pin.empty() || requested.in_pin == actual.in_pin) &&
                               (requested.out_pin.empty() || requested.out_pin == actual.out_pin);
                    })) {
        meas.connected = false;
        meas.status = "unassessed";
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "The copper path does not follow the specified series parts and pins."));
        return meas;
    }
    push_unique_str(net_order, end_pad->net_name);
    meas.net_names = std::move(net_order);
    if (!spec.ordered_nets.empty() && spec.ordered_nets != meas.net_names) {
        meas.connected = false;
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "The saved net order no longer matches this path."));
        return meas;
    }

    for (const auto& [nl, agg] : seg_by_net_layer) {
        XSignalNetSegmentBreakdown nb;
        nb.net_name = nl.first;
        nb.layer = nl.second;
        nb.topology = agg.topology;
        nb.effective_er = (agg.len_um > 1e-6) ? (agg.er_weighted_sum / agg.len_um) : 0.0;
        nb.segment_count = agg.count;
        nb.length_mm = agg.len_um / 1000.0;
        nb.delay_ps = agg.delay_ps;
        meas.net_segments.push_back(std::move(nb));
    }

    meas.start_package = resolve_endpoint_delay(*start_pad, spec.start_package_delay_ps);
    meas.end_package = resolve_endpoint_delay(*end_pad, spec.end_package_delay_ps);
    // Include the raw pad values. An override can hide a change to the pin table.
    auto pin_data = [](const KiCadPad& pad) {
        std::ostringstream key;
        key.imbue(std::locale::classic());
        key << std::setprecision(std::numeric_limits<double>::max_digits10)
            << std::quoted(pad.uuid) << ' ' << pad.position_um.x << ' ' << pad.position_um.y
            << ' ' << delay_value(pad.package_delay_ps) << ' ' << delay_value(pad.package_length_um);
        return key.str();
    };
    meas.delay_inputs = input_sha256(serialize_one_xsignal(spec) + "/" + pin_data(*start_pad) +
                                      "/" + pin_data(*end_pad));
    meas.start_package_delay_ps = meas.start_package.ps.value_or(0);
    meas.end_package_delay_ps = meas.end_package.ps.value_or(0);
    meas.die_length_mm = (meas.start_package.length_um.value_or(0) + meas.end_package.length_um.value_or(0)) / 1000;
    meas.delays_declared = meas.start_package.declared() && meas.end_package.declared() &&
        std::ranges::all_of(meas.series_components, &XSignalSeriesBreakdown::delay_declared);
    const bool missing = (spec.require_declared_delays && !meas.delays_declared) ||
                         meas.start_package.source == "invalid" || meas.end_package.source == "invalid" ||
                         std::ranges::any_of(meas.series_components, [](const auto& part) {
                             return !std::isfinite(part.propagation_delay_ps) || part.propagation_delay_ps < 0;
                         });
    if (missing)
        out_findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name,
                                            "Missing or invalid required package or series delay."));

    meas.total_length_mm = meas.copper_length_mm +
                           (options.include_via_barrel ? meas.via_barrel_length_mm : 0.0) +
                           meas.die_length_mm;
    meas.total_delay_ps = meas.copper_delay_ps + meas.via_barrel_delay_ps +
                          meas.series_delay_ps + meas.start_package_delay_ps + meas.end_package_delay_ps;

    // Check series polarity swap on differential xSignals.
    if (spec.polarity != XSignalPolarity::SingleEnded) {
        const auto start_pol = split_diff_suffix(start_pad->net_name);
        const auto end_pol = split_diff_suffix(end_pad->net_name);
        const bool expected_pos = (spec.polarity == XSignalPolarity::Positive);
        if ((start_pol && start_pol->is_pos != expected_pos) ||
            (end_pol && end_pol->is_pos != expected_pos)) {
            meas.polarity_swapped = true;
            auto f = make_finding(
                XSignalFindingKind::PolaritySwap, "error", spec.name,
                "Differential xSignal '" + spec.name + "' swaps polarity between " +
                start_pad->net_name + " and " + end_pad->net_name + ".");
            out_findings.push_back(std::move(f));
        }
    }

    // Check individual length and delay budgets.
    bool failed = meas.ambiguous_branch || meas.polarity_swapped;
    if (spec.budget.min_length_mm && meas.total_length_mm + kLenTolMm < *spec.budget.min_length_mm) {
        failed = true;
        auto f = make_finding(
            XSignalFindingKind::LengthOutOfRange, "error", spec.name,
            "Total length " + fmt_num(meas.total_length_mm, 3) + " mm is below minimum " +
            fmt_num(*spec.budget.min_length_mm, 3) + " mm.");
        f.measured_value = meas.total_length_mm;
        f.limit_value = *spec.budget.min_length_mm;
        f.units = "mm";
        out_findings.push_back(std::move(f));
    }
    if (spec.budget.max_length_mm && meas.total_length_mm - kLenTolMm > *spec.budget.max_length_mm) {
        failed = true;
        auto f = make_finding(
            XSignalFindingKind::LengthOutOfRange, "error", spec.name,
            "Total length " + fmt_num(meas.total_length_mm, 3) + " mm exceeds maximum " +
            fmt_num(*spec.budget.max_length_mm, 3) + " mm.");
        f.measured_value = meas.total_length_mm;
        f.limit_value = *spec.budget.max_length_mm;
        f.units = "mm";
        out_findings.push_back(std::move(f));
    }
    if (spec.budget.min_delay_ps && meas.total_delay_ps + kDelayTolPs < *spec.budget.min_delay_ps) {
        failed = true;
        auto f = make_finding(
            XSignalFindingKind::DelayOutOfRange, "error", spec.name,
            "Total delay " + fmt_num(meas.total_delay_ps, 3) + " ps is below minimum " +
            fmt_num(*spec.budget.min_delay_ps, 3) + " ps.");
        f.measured_value = meas.total_delay_ps;
        f.limit_value = *spec.budget.min_delay_ps;
        f.units = "ps";
        out_findings.push_back(std::move(f));
    }
    if (spec.budget.max_delay_ps && meas.total_delay_ps - kDelayTolPs > *spec.budget.max_delay_ps) {
        failed = true;
        auto f = make_finding(
            XSignalFindingKind::DelayOutOfRange, "error", spec.name,
            "Total delay " + fmt_num(meas.total_delay_ps, 3) + " ps exceeds maximum " +
            fmt_num(*spec.budget.max_delay_ps, 3) + " ps.");
        f.measured_value = meas.total_delay_ps;
        f.limit_value = *spec.budget.max_delay_ps;
        f.units = "ps";
        out_findings.push_back(std::move(f));
    }

    if (spec.budget.min_delay_ps) meas.delay_margin_ps = meas.total_delay_ps - *spec.budget.min_delay_ps;
    if (spec.budget.max_delay_ps)
        meas.delay_margin_ps = std::min(meas.delay_margin_ps.value_or(std::numeric_limits<double>::infinity()),
                                        *spec.budget.max_delay_ps - meas.total_delay_ps);
    meas.status = failed ? "fail" : missing ? "unassessed" : "pass";
    return meas;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum helpers
// ---------------------------------------------------------------------------

const char* xsignal_polarity_name(XSignalPolarity polarity) {
    switch (polarity) {
        case XSignalPolarity::SingleEnded: return "single_ended";
        case XSignalPolarity::Positive: return "positive";
        case XSignalPolarity::Negative: return "negative";
    }
    return "single_ended";
}

std::optional<XSignalPolarity> parse_xsignal_polarity(std::string_view text) {
    const std::string low = to_lower_ascii(trim_ws(text));
    if (low == "single_ended" || low == "se" || low == "single") return XSignalPolarity::SingleEnded;
    if (low == "positive" || low == "pos" || low == "p" || low == "+") return XSignalPolarity::Positive;
    if (low == "negative" || low == "neg" || low == "n" || low == "-") return XSignalPolarity::Negative;
    return std::nullopt;
}

const char* xsignal_finding_kind_name(XSignalFindingKind kind) {
    switch (kind) {
        case XSignalFindingKind::OpenPath: return "xsignal.open_path";
        case XSignalFindingKind::PolaritySwap: return "xsignal.polarity_swap";
        case XSignalFindingKind::AmbiguousBranch: return "xsignal.ambiguous_branch";
        case XSignalFindingKind::LengthOutOfRange: return "xsignal.length_out_of_range";
        case XSignalFindingKind::DelayOutOfRange: return "xsignal.delay_out_of_range";
        case XSignalFindingKind::GroupSkewExceeded: return "xsignal.group_skew_exceeded";
        case XSignalFindingKind::IntraPairSkewExceeded: return "xsignal.intra_pair_skew_exceeded";
        case XSignalFindingKind::MissingComponentDelay: return "xsignal.missing_component_delay";
        case XSignalFindingKind::Unassessed: return "xsignal.unassessed";
    }
    return "xsignal.unassessed";
}

// ---------------------------------------------------------------------------
// Shared 3D Z-stack delay model (item 312 equations)
// ---------------------------------------------------------------------------

StackupDelayModel StackupDelayModel::build(const KiCadPcb& pcb,
                                           const std::optional<PairDelayCalibration>& cal) {
    StackupDelayModel m;
    m.copper_layers = pcb.copper_layer_names();
    m.calibration = cal;
    const auto& stack = pcb.stackup;
    if (!stack.has_stackup || m.copper_layers.size() < 2 || m.copper_layers.size() > 64 ||
        stack.copper_layers.size() != m.copper_layers.size()) {
        m.used_fallback = true;
        return m;
    }

    std::vector<double> cu_t(m.copper_layers.size(), 0.0);
    std::vector<StackupDielectricGap> gs;
    bool ok = true;
    for (std::size_t i = 0; i < m.copper_layers.size(); ++i) {
        const auto& c = stack.copper_layers[i];
        if (c.canonical_name != m.copper_layers[i] || c.stackup_index < 0 ||
            !c.thickness_um || !std::isfinite(*c.thickness_um) || *c.thickness_um <= 0.0) {
            ok = false;
            break;
        }
        cu_t[i] = *c.thickness_um;
        if (i == 0) continue;
        const auto& prev = stack.copper_layers[i - 1];
        if (c.stackup_index <= prev.stackup_index) {
            ok = false;
            break;
        }
        StackupDielectricGap gap;
        for (const auto* ply : stack.dielectrics_between(prev.canonical_name, c.canonical_name)) {
            if (!ply->thickness_um || !std::isfinite(*ply->thickness_um) || *ply->thickness_um <= 0.0 ||
                !ply->epsilon_r || !std::isfinite(*ply->epsilon_r) || *ply->epsilon_r < 1.0) {
                ok = false;
                break;
            }
            gap.height_um += *ply->thickness_um;
            gap.er += (*ply->thickness_um) * (*ply->epsilon_r);
        }
        if (!ok || gap.height_um <= 0.0 || !std::isfinite(gap.er)) {
            ok = false;
            break;
        }
        gap.er /= gap.height_um;
        gap.barrel_um = gap.height_um + 0.5 * (cu_t[i - 1] + cu_t[i]);
        gs.push_back(gap);
    }

    if (ok && gs.size() + 1 == m.copper_layers.size()) {
        m.copper_thickness_um = std::move(cu_t);
        m.gaps = std::move(gs);
        m.used_fallback = false;
    } else {
        m.used_fallback = true;
    }
    return m;
}

int StackupDelayModel::layer_index(std::string_view layer_name) const {
    for (std::size_t i = 0; i < copper_layers.size(); ++i) {
        if (copper_layers[i] == layer_name) return static_cast<int>(i);
    }
    return -1;
}

bool StackupDelayModel::is_outer_layer(int layer_idx) const {
    const int n_layers = static_cast<int>(copper_layers.size());
    return layer_idx <= 0 || layer_idx >= n_layers - 1;
}

std::string StackupDelayModel::track_topology(int layer_idx) const {
    return is_outer_layer(layer_idx) ? "microstrip" : "stripline";
}

double StackupDelayModel::track_effective_er(int layer_idx, double width_um) const {
    const bool outer = is_outer_layer(layer_idx);
    if (gaps.empty()) return outer ? kDefaultFr4MicrostripErEff : kDefaultFr4StriplineErEff;
    if (outer) {
        const auto& g = (layer_idx <= 0) ? gaps.front() : gaps.back();
        const std::size_t idx = (layer_idx <= 0) ? 0u : (copper_thickness_um.size() - 1u);
        return microstrip_effective_er(width_um, g.height_um, copper_thickness_um[idx], g.er);
    }
    const auto& a = gaps[static_cast<std::size_t>(layer_idx - 1)];
    const auto& b = gaps[static_cast<std::size_t>(layer_idx)];
    return (a.height_um * a.er + b.height_um * b.er) / (a.height_um + b.height_um);
}

double StackupDelayModel::track_ps_per_mm(int layer_idx, double width_um) const {
    if (layer_idx >= 0 && static_cast<std::size_t>(layer_idx) < copper_layers.size() && calibration) {
        for (const auto& c : calibration->layers) {
            if (c.layer == copper_layers[static_cast<std::size_t>(layer_idx)] && c.ps_per_mm > 0.0) {
                return c.ps_per_mm;
            }
        }
    }
    const bool outer = is_outer_layer(layer_idx);
    if (gaps.empty()) return estimated_fr4_ps_per_mm(outer);
    if (outer) {
        const auto& g = (layer_idx <= 0) ? gaps.front() : gaps.back();
        const std::size_t idx = (layer_idx <= 0) ? 0u : (copper_thickness_um.size() - 1u);
        return microstrip_ps_per_mm(width_um, g.height_um, copper_thickness_um[idx], g.er);
    }
    return dielectric_ps_per_mm(track_effective_er(layer_idx, width_um));
}

double StackupDelayModel::track_ps_per_um(int layer_idx, double width_um) const {
    return track_ps_per_mm(layer_idx, width_um) / 1000.0;
}

std::pair<double, double> StackupDelayModel::via_gap_len_um_and_delay_ps(int lower_layer_idx) const {
    const int n_layers = static_cast<int>(copper_layers.size());
    if (n_layers < 2 || lower_layer_idx < 0 || lower_layer_idx >= n_layers - 1) return {0.0, 0.0};
    if (gaps.empty()) {
        const double len_um = estimated_board_thickness_um() / static_cast<double>(n_layers - 1);
        return {len_um, (len_um / 1000.0) * estimated_fr4_ps_per_mm(false)};
    }
    const auto& g = gaps[static_cast<std::size_t>(lower_layer_idx)];
    return {g.barrel_um, (g.barrel_um / 1000.0) * dielectric_ps_per_mm(g.er)};
}

std::pair<double, double> StackupDelayModel::via_span_len_um_and_delay_ps(std::string_view from_layer,
                                                                          std::string_view to_layer) const {
    const int a = layer_index(from_layer);
    const int b = layer_index(to_layer);
    if (a < 0 || b < 0 || a == b) return {0.0, 0.0};
    const int lo = std::min(a, b);
    const int hi = std::max(a, b);
    double len_um = 0.0;
    double delay_ps = 0.0;
    for (int l = lo; l < hi; ++l) {
        const auto [gl, gp] = via_gap_len_um_and_delay_ps(l);
        len_um += gl;
        delay_ps += gp;
    }
    return {len_um, delay_ps};
}

std::string StackupDelayModel::status_name() const {
    if (calibration && !calibration->layers.empty()) return "hardware_calibrated";
    return used_fallback ? "estimated_fr4" : "physical_stackup";
}

// ---------------------------------------------------------------------------
// Series passive discovery and automatic xSignal topology discovery
// ---------------------------------------------------------------------------

std::string delay_value(std::optional<double> ps) {
    if (!ps || !std::isfinite(*ps) || *ps < 0) return "null";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10) << canonical_number(*ps);
    return out.str();
}

EndpointDelay resolve_endpoint_delay(const KiCadPad& pad, std::optional<double> override_ps) {
    const auto length = pad.package_length_um;
    const auto time = override_ps ? override_ps : pad.package_delay_ps;
    auto bad = [](auto v) { return v && (!std::isfinite(*v) || *v < 0); };
    if (bad(length) || bad(time)) return {{}, {}, "invalid"};
    if (time) return {time, length, override_ps ? "override" : "declared_pad_time"};
    if (length) return {*length / 149.896229, length, "estimated_from_length"};
    return {};
}

XSignalSpec resolve_signal_chain(const KiCadPcb& pcb, XSignalSpec path,
                                 const std::vector<std::string>& members) {
    auto reject = [&](const char* reason) { throw std::invalid_argument(path.name + ": " + reason); };
    const auto* current = find_pad_by_spec(pcb, path.start_pin);
    const auto* end = find_pad_by_spec(pcb, path.end_pin);
    if (!current || !end || current == end) reject("missing or ambiguous endpoint");
    std::set<std::string> remaining(members.begin(), members.end());
    if (remaining.empty() || remaining.contains("") || remaining.size() != members.size())
        reject("empty or repeated net");
    std::map<std::string, std::vector<const KiCadPad*>> pads;
    std::map<std::string, const KiCadFootprint*> parts;
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!remaining.contains(pad.net_name)) continue;
            if (pad.pad_number.empty() || pad.footprint_ref != fp.reference ||
                parts.try_emplace(fp.reference, &fp).first->second != &fp)
                reject("ambiguous part or pin");
            pads[pad.net_name].push_back(&pad);
        }
    }
    std::vector<XSignalSeriesComponentSpec> hops;
    std::vector<std::string> order;
    while (true) {
        const auto& net = current->net_name;
        if (!remaining.erase(net) || pads[net].size() != 2) reject("branched, missing or cyclic net");
        order.push_back(net);
        const auto* input = pads[net].front() == current ? pads[net].back() : pads[net].front();
        if (input == end) break;
        const auto& fp = *parts.at(input->footprint_ref);
        const auto kind = fp.pads.size() == 2 ? classify_two_pin_passive(fp) :
                          fp.pads.size() == 4 && is_four_pin_cmc_ref(fp) ? "common_mode_choke" : "";
        if (kind.empty()) reject("unsupported series part");
        const KiCadPad* output = nullptr;
        for (const auto& pad : fp.pads) {
            if (!remaining.contains(pad.net_name)) continue;
            if (output || pad.pad_number == input->pad_number) reject("ambiguous passive pins");
            output = &pad;
        }
        if (!output) reject("missing passive exit");
        XSignalSeriesComponentSpec hop{fp.reference, kind, input->pad_number, output->pad_number, {}};
        if (!path.series_components.empty()) {
            if (hops.size() >= path.series_components.size()) reject("truncated hop list");
            const auto& saved = path.series_components[hops.size()];
            if (saved.ref != hop.ref || (!saved.in_pin.empty() && saved.in_pin != hop.in_pin) ||
                (!saved.out_pin.empty() && saved.out_pin != hop.out_pin) ||
                (saved.kind != "series_passive" && saved.kind != kind)) reject("passive mismatch");
            hop.propagation_delay_ps = saved.propagation_delay_ps;
        }
        hops.push_back(std::move(hop));
        current = output;
    }
    if (!remaining.empty() || (!path.ordered_nets.empty() && order != path.ordered_nets) ||
        (!path.series_components.empty() && path.series_components.size() != hops.size()))
        reject("inconsistent chain membership");
    path.series_components = std::move(hops);
    path.ordered_nets = std::move(order);
    return path;
}

namespace {
// An approval cannot change the function of an active or protection device.
bool passive_identity(const KiCadFootprint& fp, PassiveKind kind) {
    const auto ref = to_upper_ascii(fp.reference);
    const auto prefix = ref.substr(0, ref.find_first_of("0123456789"));
    static const std::map<PassiveKind, std::set<std::string>> prefixes{
        {PassiveKind::SeriesResistor, {"R"}},
        {PassiveKind::ResistorPack, {"R", "RN", "RP", "RA"}},
        {PassiveKind::AcCapacitor, {"C", "CA", "CN", "CP"}},
        {PassiveKind::CommonModeChoke, {"CMC", "L", "FL"}},
        {PassiveKind::Ferrite, {"FB", "L", "FL"}}};
    if (!prefixes.contains(kind) || !prefixes.at(kind).contains(prefix)) return false;
    const auto description = to_upper_ascii(fp.library_id + " " + fp.value + " " + fp.mpn);
    for (const char* word : {"DIODE", "MOSFET", "JFET", "BJT", "TRANSISTOR", "ESD", "TVS", "CLAMP",
                             "ZENER", "VARISTOR", "SCHOTTKY", "THYRISTOR", "RECTIFIER"})
        if (description.find(word) != description.npos) return false;
    return true;
}
} // namespace

PassiveDiscovery discover_passive_xnets(const KiCadPcb& pcb, const std::vector<PassiveApproval>& tables) {
    PassiveDiscovery result;
    std::map<std::string, const PassiveApproval*> approved;
    for (const auto& t : tables)
        if (!approved.emplace(t.ref, &t).second) result.refused[t.ref] = "duplicate approval";
    std::map<std::string, const KiCadFootprint*> parts;
    for (const auto& fp : pcb.footprints)
        if (!parts.emplace(fp.reference, &fp).second) result.refused[fp.reference] = "duplicate instance";
    for (const auto& [ref, t] : approved)
        if (!parts.contains(ref)) result.refused[ref] = "missing instance";

    std::map<std::string, std::string> digests;
    struct Edge {
        std::string to;
        XSignalSeriesComponentSpec hop;
    };
    std::map<std::string, std::vector<Edge>> graph;
    for (const auto& [ref, fp] : parts) {
        if (result.refused.contains(ref)) continue;
        if (!approved.contains(ref)) {
            result.refused[ref] = "unapproved";
            continue;
        }
        const auto& t = *approved.at(ref);
        auto kind = passive_kind_name(t.kind);
        if (t.channels.empty()) {
            result.refused[ref] = "missing pin-pair table";
            continue;
        }
        if (kind.empty() || !passive_identity(*fp, t.kind) || fp->dnp || t.library_id.empty() || t.value.empty() ||
            fp->library_id != t.library_id || fp->value != t.value) {
            result.refused[ref] = "active, nonlinear, unsupported or mismatched part";
            continue;
        }
        std::map<std::string, std::string> nets;
        for (const auto& pad : fp->pads) {
            if ((!pad.footprint_ref.empty() && pad.footprint_ref != ref) ||
                is_power_or_non_signal_net(pad.net_name) ||
                (!pad.pin_type.empty() && pad.pin_type != "passive" && pad.pin_type != "unspecified") ||
                !nets.emplace(pad.pad_number, pad.net_name).second)
                result.refused[ref] = "active or ambiguous pin";
        }
        if (result.refused.contains(ref)) continue;
        std::set<std::string> used, signals;
        for (const auto& [a, b, delay] : t.channels) {
            if (a.empty() || b.empty() || !used.insert(a).second || !used.insert(b).second ||
                !nets.contains(a) || !nets.contains(b) || !signals.insert(nets.at(a)).second ||
                !signals.insert(nets.at(b)).second ||
                (delay && (!std::isfinite(*delay) || *delay < 0)))
                result.refused[ref] = "invalid channel";
        }
        if (used.size() != nets.size()) result.refused[ref] = "incomplete channel map";
        if (result.refused.contains(ref)) continue;
        try {
            digests.emplace(ref, input_sha256(passive_approval_json(t)));
        } catch (const std::invalid_argument&) {
            result.refused[ref] = "invalid approval text";
            continue;
        }
        for (const auto& [a, b, delay] : t.channels) {
            graph[nets[a]].push_back({nets[b], {ref, kind, a, b, delay}});
            graph[nets[b]].push_back({nets[a], {ref, kind, b, a, delay}});
        }
    }

    std::set<std::string> visited;
    for (const auto& [root, edges] : graph) {
        if (!visited.insert(root).second) continue;
        std::vector<std::string> component{root}, ends;
        for (std::size_t i = 0; i < component.size(); ++i) {
            const auto& neighbours = graph.at(component[i]);
            if (neighbours.size() == 1) ends.push_back(component[i]);
            for (const auto& e : neighbours)
                if (visited.insert(e.to).second) component.push_back(e.to);
        }
        if (ends.size() != 2 ||
            std::ranges::any_of(component, [&](const auto& n) { return graph.at(n).size() > 2; })) {
            for (const auto& n : component)
                for (const auto& e : graph.at(n))
                    result.refused[e.hop.ref + "." + e.hop.in_pin] = "branch or cycle";
            continue;
        }
        PassiveXNet path;
        std::string prev, net = std::min(ends[0], ends[1]);
        while (true) {
            path.nets.push_back(net);
            const auto& neighbours = graph.at(net);
            auto edge = std::ranges::find_if(neighbours, [&](const Edge& e) { return e.to != prev; });
            if (edge == neighbours.end()) break;
            path.hops.push_back(edge->hop);
            path.mapping_sha256.push_back(digests.at(edge->hop.ref));
            prev = net;
            net = edge->to;
        }
        result.paths.push_back(std::move(path));
    }
    std::ranges::sort(result.paths, {}, &PassiveXNet::nets);
    return result;
}

std::vector<SeriesPassiveLink> discover_series_passive_links(const KiCadPcb& pcb) {
    std::vector<SeriesPassiveLink> links;
    for (const auto& fp : pcb.footprints) {
        if (fp.pads.size() == 2) {
            const std::string kind = classify_two_pin_passive(fp);
            if (kind.empty()) continue;
            const std::string& n0 = fp.pads[0].net_name;
            const std::string& n1 = fp.pads[1].net_name;
            if (n0.empty() || n1.empty() || n0 == n1) continue;
            if (is_power_or_non_signal_net(n0) || is_power_or_non_signal_net(n1)) continue;
            SeriesPassiveLink lk;
            lk.footprint_ref = fp.reference;
            lk.kind = kind;
            lk.pad_a_number = fp.pads[0].pad_number;
            lk.pad_b_number = fp.pads[1].pad_number;
            lk.net_a = n0;
            lk.net_b = n1;
            lk.pad_a_pos = fp.pads[0].position_um;
            lk.pad_b_pos = fp.pads[1].position_um;
            links.push_back(std::move(lk));
        } else if (fp.pads.size() == 4 && is_four_pin_cmc_ref(fp)) {
            // Check that all four pads carry distinct non-power signal nets.
            std::set<std::string> sig_nets;
            bool ok = true;
            for (const auto& p : fp.pads) {
                if (p.net_name.empty() || is_power_or_non_signal_net(p.net_name) || !sig_nets.insert(p.net_name).second) {
                    ok = false;
                    break;
                }
            }
            if (!ok) continue;

            // Choose the non-crossing straight-through pairing of the 4 pads.
            // Evaluate the 3 perfect matchings of {0,1,2,3}.
            const std::array<std::array<std::pair<int, int>, 2>, 3> matchings = {{
                {{{0, 1}, {2, 3}}},
                {{{0, 2}, {1, 3}}},
                {{{0, 3}, {1, 2}}},
            }};
            // Identify the side-pair matching (shortest total distance connects pads on the SAME side)
            // vs the straight-through across-body matching (non-crossing and longer than same-side pitch).
            int best_idx = -1;
            double min_dist = std::numeric_limits<double>::infinity();
            int same_side_idx = 0;
            for (int mi = 0; mi < 3; ++mi) {
                const auto [a, b] = matchings[static_cast<std::size_t>(mi)][0];
                const auto [c, d] = matchings[static_cast<std::size_t>(mi)][1];
                const double dist = norm(fp.pads[static_cast<std::size_t>(a)].position_um -
                                         fp.pads[static_cast<std::size_t>(b)].position_um) +
                                    norm(fp.pads[static_cast<std::size_t>(c)].position_um -
                                         fp.pads[static_cast<std::size_t>(d)].position_um);
                if (dist < min_dist) {
                    min_dist = dist;
                    same_side_idx = mi;
                }
            }
            double best_through_dist = std::numeric_limits<double>::infinity();
            for (int mi = 0; mi < 3; ++mi) {
                if (mi == same_side_idx) continue;
                const auto [a, b] = matchings[static_cast<std::size_t>(mi)][0];
                const auto [c, d] = matchings[static_cast<std::size_t>(mi)][1];
                const Vec2 pa = fp.pads[static_cast<std::size_t>(a)].position_um;
                const Vec2 pb = fp.pads[static_cast<std::size_t>(b)].position_um;
                const Vec2 pc = fp.pads[static_cast<std::size_t>(c)].position_um;
                const Vec2 pd = fp.pads[static_cast<std::size_t>(d)].position_um;
                if (seg_intersect_strict(pa, pb, pc, pd)) continue;
                const double dist = norm(pa - pb) + norm(pc - pd);
                if (dist < best_through_dist) {
                    best_through_dist = dist;
                    best_idx = mi;
                }
            }
            if (best_idx < 0) best_idx = 2;  // fallback (1-4, 2-3)
            for (const auto& [ia, ib] : matchings[static_cast<std::size_t>(best_idx)]) {
                const auto& pad_a = fp.pads[static_cast<std::size_t>(ia)];
                const auto& pad_b = fp.pads[static_cast<std::size_t>(ib)];
                SeriesPassiveLink lk;
                lk.footprint_ref = fp.reference;
                lk.kind = "common_mode_choke";
                lk.pad_a_number = pad_a.pad_number;
                lk.pad_b_number = pad_b.pad_number;
                lk.net_a = pad_a.net_name;
                lk.net_b = pad_b.net_name;
                lk.pad_a_pos = pad_a.position_um;
                lk.pad_b_pos = pad_b.position_um;
                links.push_back(std::move(lk));
            }
        }
    }

    std::sort(links.begin(), links.end(), [](const SeriesPassiveLink& a, const SeriesPassiveLink& b) {
        return std::tie(a.footprint_ref, a.pad_a_number, a.pad_b_number, a.net_a, a.net_b) <
               std::tie(b.footprint_ref, b.pad_a_number, b.pad_b_number, b.net_a, b.net_b);
    });
    return links;
}

XSignalDiscoveryResult discover_xsignals(const KiCadPcb& pcb, const XSignalDiscoverySpec& spec) {
    XSignalDiscoveryResult out;
    if (spec.max_series_hops < 0 || spec.max_series_hops > 32) {
        out.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name_prefix,
                                            "max_series_hops must be in [0, 32]."));
        return out;
    }
    const auto links = discover_series_passive_links(pcb);

    auto collect_pads = [&](const std::string& comp, const std::vector<std::string>& pins) {
        std::vector<const KiCadPad*> pads;
        if (!pins.empty()) {
            for (const auto& ps : pins) {
                const KiCadPad* p = find_pad_by_spec(pcb, ps);
                if (p && !p->net_name.empty() && !is_power_or_non_signal_net(p->net_name)) {
                    pads.push_back(p);
                } else {
                    out.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", spec.name_prefix,
                                                        "Cannot resolve signal pin '" + ps + "'."));
                }
            }
        } else if (!comp.empty()) {
            if (const KiCadPad* single = find_pad_by_spec(pcb, comp)) {
                if (!single->net_name.empty() && !is_power_or_non_signal_net(single->net_name)) {
                    pads.push_back(single);
                }
            } else {
                for (const auto& fp : pcb.footprints) {
                    if (fp.reference != comp) continue;
                    for (const auto& p : fp.pads) {
                        if (!p.net_name.empty() && !is_power_or_non_signal_net(p.net_name)) {
                            pads.push_back(&p);
                        }
                    }
                }
            }
        }
        std::sort(pads.begin(), pads.end(), [](const KiCadPad* a, const KiCadPad* b) {
            return canonical_pin_id(*a) < canonical_pin_id(*b);
        });
        pads.erase(std::unique(pads.begin(), pads.end()), pads.end());
        return pads;
    };

    const auto src_pads = collect_pads(spec.source_component, spec.source_pins);
    const auto dst_pads = collect_pads(spec.destination_component, spec.destination_pins);

    if (src_pads.empty() || dst_pads.empty()) {
        out.findings.push_back(make_finding(
            XSignalFindingKind::Unassessed, "error", spec.name_prefix,
            "Discovery specification resolved no valid source or destination signal pads."));
        return out;
    }

    std::map<std::string, std::vector<const KiCadPad*>> dst_by_net;
    for (const auto* dp : dst_pads) dst_by_net[dp->net_name].push_back(dp);

    struct Step {
        const SeriesPassiveLink* link = nullptr;
        bool forward = true;  // true: net_a -> net_b, false: net_b -> net_a
        std::string next_net;
    };
    struct DiscoveredPath {
        const KiCadPad* start_pad = nullptr;
        const KiCadPad* end_pad = nullptr;
        std::vector<Step> steps;
    };

    std::set<std::string> used_names;
    auto make_unique_name = [&](const KiCadPad* sp, const KiCadPad* dp) -> std::string {
        std::string base = spec.name_prefix.empty()
            ? (sp->net_name + "_" + canonical_pin_id(*sp) + "_to_" + canonical_pin_id(*dp))
            : (spec.name_prefix + "_" + sp->net_name);
        if (used_names.insert(base).second) return base;
        for (int idx = 2;; ++idx) {
            std::string cand = base + "_" + std::to_string(idx);
            if (used_names.insert(cand).second) return cand;
        }
    };

    for (const auto* sp : src_pads) {
        std::vector<DiscoveredPath> all_paths;
        std::vector<Step> cur_steps;
        std::set<std::string> visited_nets{sp->net_name};
        std::set<std::string> visited_refs;

        auto dfs = [&](auto&& self, const std::string& cur_net, int hops) -> void {
            auto dit = dst_by_net.find(cur_net);
            if (dit != dst_by_net.end()) {
                for (const auto* dp : dit->second) {
                    if (dp != sp) {
                        all_paths.push_back({sp, dp, cur_steps});
                    }
                }
            }
            if (hops >= spec.max_series_hops) return;
            for (const auto& lk : links) {
                if (visited_refs.count(lk.footprint_ref)) continue;
                std::string next_net;
                bool forward = true;
                if (lk.net_a == cur_net && !visited_nets.count(lk.net_b)) {
                    next_net = lk.net_b;
                    forward = true;
                } else if (lk.net_b == cur_net && !visited_nets.count(lk.net_a)) {
                    next_net = lk.net_a;
                    forward = false;
                } else {
                    continue;
                }
                visited_nets.insert(next_net);
                visited_refs.insert(lk.footprint_ref);
                cur_steps.push_back({&lk, forward, next_net});
                self(self, next_net, hops + 1);
                cur_steps.pop_back();
                visited_refs.erase(lk.footprint_ref);
                visited_nets.erase(next_net);
            }
        };
        dfs(dfs, sp->net_name, 0);

        if (all_paths.empty()) continue;

        // Sort deterministically by (end_pin, hop count, series component refs).
        auto path_key = [](const DiscoveredPath& p) {
            std::vector<std::string> refs;
            refs.reserve(p.steps.size());
            for (const auto& st : p.steps) refs.push_back(st.link->footprint_ref + ":" + st.next_net);
            return std::tuple(canonical_pin_id(*p.end_pad), p.steps.size(), refs);
        };
        std::sort(all_paths.begin(), all_paths.end(), [&](const DiscoveredPath& a, const DiscoveredPath& b) {
            return path_key(a) < path_key(b);
        });

        // Group paths by destination pad to detect parallel series paths and multi-destination ambiguity.
        std::map<std::string, std::vector<const DiscoveredPath*>> by_dst;
        for (const auto& p : all_paths) by_dst[canonical_pin_id(*p.end_pad)].push_back(&p);

        if (by_dst.size() > 1) {
            out.findings.push_back(make_finding(
                XSignalFindingKind::AmbiguousBranch, "error", canonical_pin_id(*sp),
                "Source pin " + canonical_pin_id(*sp) + " reaches " + std::to_string(by_dst.size()) +
                " destination pins across series passives."));
        }

        for (const auto& [dst_id, paths] : by_dst) {
            const DiscoveredPath& chosen = *paths.front();
            XSignalSpec xs;
            xs.name = make_unique_name(chosen.start_pad, chosen.end_pad);
            xs.class_name = spec.class_name;
            xs.group_name = spec.group_name;
            xs.start_pin = canonical_pin_id(*chosen.start_pad);
            xs.end_pin = dst_id;
            xs.budget = spec.budget;

            auto pd_start = spec.package_delays_ps.find(xs.start_pin);
            if (pd_start != spec.package_delays_ps.end()) xs.start_package_delay_ps = pd_start->second;

            auto pd_end = spec.package_delays_ps.find(xs.end_pin);
            if (pd_end != spec.package_delays_ps.end()) xs.end_package_delay_ps = pd_end->second;

            if (paths.size() > 1) {
                out.findings.push_back(make_finding(
                    XSignalFindingKind::AmbiguousBranch, "error", xs.name,
                    "Found " + std::to_string(paths.size()) + " parallel series paths from " +
                    xs.start_pin + " to " + xs.end_pin + "."));
            }

            for (const auto& st : chosen.steps) {
                XSignalSeriesComponentSpec sc;
                sc.ref = st.link->footprint_ref;
                sc.kind = st.link->kind;
                sc.in_pin = st.forward ? st.link->pad_a_number : st.link->pad_b_number;
                sc.out_pin = st.forward ? st.link->pad_b_number : st.link->pad_a_number;
                auto cd = spec.component_delays_ps.find(sc.ref);
                if (cd != spec.component_delays_ps.end()) {
                    sc.propagation_delay_ps = cd->second;
                } else {
                    auto f = make_finding(
                        XSignalFindingKind::MissingComponentDelay, "warning", xs.name,
                        "Discovered series component '" + sc.ref + "' has no declared propagation_delay_ps.");
                    f.component = sc.ref;
                    out.findings.push_back(std::move(f));
                }
                xs.series_components.push_back(std::move(sc));
            }
            out.xsignals.push_back(std::move(xs));
        }
    }

    if (out.xsignals.empty()) {
        out.findings.push_back(make_finding(
            XSignalFindingKind::Unassessed, "error", spec.name_prefix,
            "No series path connects the specified source and destination pins."));
    }

    // Link differential pair xSignals and flag series polarity swaps.
    if (spec.discover_diff_pairs) {
        std::map<std::string, std::pair<std::optional<std::size_t>, std::optional<std::size_t>>> by_pair;
        for (std::size_t i = 0; i < out.xsignals.size(); ++i) {
            const KiCadPad* sp = find_pad_by_spec(pcb, out.xsignals[i].start_pin);
            if (!sp) continue;
            const auto suf = split_diff_suffix(sp->net_name);
            if (!suf) continue;
            if (suf->is_pos) {
                if (!by_pair[suf->base].first) by_pair[suf->base].first = i;
            } else {
                if (!by_pair[suf->base].second) by_pair[suf->base].second = i;
            }
        }
        for (const auto& [base, pn] : by_pair) {
            if (!pn.first || !pn.second) continue;
            auto& xp = out.xsignals[*pn.first];
            auto& xn = out.xsignals[*pn.second];
            xp.diff_pair_name = base;
            xp.polarity = XSignalPolarity::Positive;
            xp.mate_xsignal = xn.name;
            xn.diff_pair_name = base;
            xn.polarity = XSignalPolarity::Negative;
            xn.mate_xsignal = xp.name;

            const KiCadPad* ep = find_pad_by_spec(pcb, xp.end_pin);
            const KiCadPad* en = find_pad_by_spec(pcb, xn.end_pin);
            const auto ep_suf = ep ? split_diff_suffix(ep->net_name) : std::nullopt;
            const auto en_suf = en ? split_diff_suffix(en->net_name) : std::nullopt;
            if ((ep_suf && !ep_suf->is_pos) || (en_suf && en_suf->is_pos)) {
                out.findings.push_back(make_finding(
                    XSignalFindingKind::PolaritySwap, "error", xp.name,
                    "Differential pair '" + base + "' swaps polarity across series passives (" +
                    (ep ? ep->net_name : xp.end_pin) + " / " + (en ? en->net_name : xn.end_pin) + ")."));
            }
        }
    }

    if (!spec.group_name.empty() && !out.xsignals.empty()) {
        XSignalGroupSpec grp;
        grp.name = spec.group_name;
        grp.class_name = spec.class_name;
        grp.tolerance_mm = spec.budget.group_tolerance_mm;
        grp.tolerance_ps = spec.budget.group_tolerance_ps;
        grp.intra_pair_skew_mm = spec.budget.intra_pair_skew_mm;
        grp.intra_pair_skew_ps = spec.budget.intra_pair_skew_ps;
        grp.time_matching = spec.budget.group_tolerance_ps.has_value() || spec.budget.intra_pair_skew_ps.has_value();
        for (const auto& xs : out.xsignals) grp.xsignal_names.push_back(xs.name);
        out.groups.push_back(std::move(grp));
    }

    return out;
}

// ---------------------------------------------------------------------------
// Audit engine
// ---------------------------------------------------------------------------

XSignalAuditReport audit_xsignals(const KiCadPcb& pcb,
                                  const std::vector<XSignalSpec>& xsignals,
                                  const std::vector<XSignalGroupSpec>& groups,
                                  const XSignalAuditOptions& options) {
    XSignalAuditReport rep;

    // Merge board properties, discovery results, and explicit definitions (explicit wins by name).
    std::map<std::string, XSignalSpec> merged_xs;
    std::map<std::string, XSignalGroupSpec> merged_groups;

    if (options.read_board_properties) {
        for (const auto& xs : read_xsignals_from_pcb(pcb, &rep.warnings)) {
            merged_xs[xs.name] = xs;
        }
        for (const auto& grp : read_xsignal_groups_from_pcb(pcb, &rep.warnings)) {
            merged_groups[grp.name] = grp;
        }
        for (const auto& message : rep.warnings) {
            rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", "", message));
        }
    }
    for (const auto& disc : options.discoveries) {
        auto dr = discover_xsignals(pcb, disc);
        for (auto& xs : dr.xsignals) merged_xs[xs.name] = std::move(xs);
        for (auto& grp : dr.groups) merged_groups[grp.name] = std::move(grp);
        for (auto& f : dr.findings) {
            if (f.kind != XSignalFindingKind::MissingComponentDelay) rep.findings.push_back(std::move(f));
        }
        for (auto& w : dr.warnings) push_unique_str(rep.warnings, w);
    }
    for (const auto& xs : xsignals) merged_xs[xs.name] = xs;
    for (const auto& grp : groups) merged_groups[grp.name] = grp;

    if (merged_xs.empty() && merged_groups.empty() && rep.findings.empty()) {
        rep.status = "not_run";
        return rep;
    }

    const StackupDelayModel delay_model = StackupDelayModel::build(pcb, options.calibration);
    rep.delay_model = delay_model.status_name();
    if (delay_model.used_fallback && !delay_model.calibration) {
        push_unique_str(rep.warnings,
                        "Missing, incomplete or mismatched stackup. Using estimated FR4 and a 1.6 mm board with "
                        "equal layer spacing.");
    }

    if (auto error = detail::profile_error(pcb, options.profiles); !error.empty()) {
        rep.status = "unassessed";
        rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", {}, error));
        return rep;
    }
    for (const auto& [scope, p] : options.profiles) {
        const auto& [net, layer] = scope;
        if (p.binding || p.mate.empty()) continue;
        double gap = std::numeric_limits<double>::infinity();
        for (const auto* a : pcb.segments_on_net(net))
            for (const auto* b : pcb.segments_on_net(p.mate))
                if (a->layer == layer && b->layer == layer)
                    gap = std::min(gap, dist_segment_segment(a->start_um, a->end_um, b->start_um, b->end_um) -
                                        (a->width_um + b->width_um) / 2);
        if (!std::isfinite(gap) || !(std::abs(gap - p.gap_um) <= 0.002))
            rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", net,
                                                "Pair gap does not match profile on " + layer));
    }

    const auto all_series_links = discover_series_passive_links(pcb);

    std::map<std::string, std::size_t> xs_index;
    for (const auto& [name, spec] : merged_xs) {
        xs_index[name] = rep.xsignals.size();
        rep.xsignals.push_back(
            measure_one_xsignal(pcb, spec, delay_model, all_series_links, options, rep.findings));
    }

    // Explicit declarations for one physical pin must agree across paths.
    std::map<const KiCadPad*, std::map<double, std::vector<std::size_t>>> declared;
    for (const auto& [name, path] : merged_xs) {
        auto check = [&](const std::string& pin, std::optional<double> ps) {
            const auto* pad = find_pad_by_spec(pcb, pin);
            if (pad && ps && std::isfinite(*ps)) declared[pad][*ps].push_back(xs_index.at(name));
        };
        check(path.start_pin, path.start_package_delay_ps);
        check(path.end_pin, path.end_package_delay_ps);
    }
    for (const auto& [pad, values] : declared) {
        if (values.size() < 2) continue;
        for (const auto& [_, paths] : values) {
            for (auto index : paths) {
                auto& m = rep.xsignals[index];
                m.status = "unassessed";
                rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", m.name,
                    "Conflicting package overrides for " + pad->footprint_ref + "-" + pad->pad_number));
            }
        }
    }

    // Evaluate differential pairs.
    std::set<std::string> paired_negative;
    auto tighten = [](std::optional<double>& limit, std::optional<double> candidate) {
        if (candidate && (!limit || *candidate < *limit)) limit = candidate;
    };
    for (const auto& [name, spec] : merged_xs) {
        if (spec.polarity != XSignalPolarity::Positive) continue;
        std::string mate_name = spec.mate_xsignal;
        if (mate_name.empty() && !spec.diff_pair_name.empty()) {
            for (const auto& [other_name, other_spec] : merged_xs) {
                if (other_spec.diff_pair_name == spec.diff_pair_name &&
                    other_spec.polarity == XSignalPolarity::Negative) {
                    mate_name = other_name;
                    break;
                }
            }
        }
        const auto mate = merged_xs.find(mate_name);
        if (mate == merged_xs.end() || mate->second.polarity != XSignalPolarity::Negative ||
            (!mate->second.mate_xsignal.empty() && mate->second.mate_xsignal != name) ||
            !paired_negative.insert(mate_name).second) {
            rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", name,
                "The positive xSignal has no matching negative xSignal."));
            auto& m = rep.xsignals[xs_index.at(name)];
            if (m.status == "pass") m.status = "unassessed";
            continue;
        }

        auto& mp = rep.xsignals[xs_index[name]];
        auto& mn = rep.xsignals[xs_index[mate_name]];
        const auto& sp = merged_xs[name];
        const auto& sn = merged_xs[mate_name];

        XSignalPairAuditSummary ps;
        ps.diff_pair_name = !sp.diff_pair_name.empty() ? sp.diff_pair_name : (name + "/" + mate_name);
        ps.positive_xsignal = name;
        ps.negative_xsignal = mate_name;
        ps.polarity_swapped = mp.polarity_swapped || mn.polarity_swapped;
        ps.skew_limit_mm = sp.budget.intra_pair_skew_mm;
        ps.skew_limit_ps = sp.budget.intra_pair_skew_ps;
        tighten(ps.skew_limit_mm, sn.budget.intra_pair_skew_mm);
        tighten(ps.skew_limit_ps, sn.budget.intra_pair_skew_ps);

        // Also inherit intra-pair skew limits from a shared group when present.
        for (const auto& [_, grp] : merged_groups) {
            const bool has_p = std::find(grp.xsignal_names.begin(), grp.xsignal_names.end(), name) !=
                               grp.xsignal_names.end() ||
                               sp.group_name == grp.name;
            if (!has_p) continue;
            tighten(ps.skew_limit_mm, grp.intra_pair_skew_mm);
            tighten(ps.skew_limit_ps, grp.intra_pair_skew_ps);
        }

        if (!mp.connected || !mn.connected) {
            ps.status = "fail";
            rep.diff_pairs.push_back(std::move(ps));
            continue;
        }

        ps.signed_length_skew_mm = mp.total_length_mm - mn.total_length_mm;
        ps.abs_length_skew_mm = std::abs(ps.signed_length_skew_mm);
        ps.signed_delay_skew_ps = mp.total_delay_ps - mn.total_delay_ps;
        ps.abs_delay_skew_ps = std::abs(ps.signed_delay_skew_ps);
        mp.intra_pair_skew_mm = ps.signed_length_skew_mm;
        mn.intra_pair_skew_mm = -ps.signed_length_skew_mm;
        mp.intra_pair_skew_ps = ps.signed_delay_skew_ps;
        mn.intra_pair_skew_ps = -ps.signed_delay_skew_ps;

        bool pair_fail = ps.polarity_swapped;
        if (ps.skew_limit_mm && ps.abs_length_skew_mm > *ps.skew_limit_mm + kLenTolMm) {
            pair_fail = true;
            auto f = make_finding(
                XSignalFindingKind::IntraPairSkewExceeded, "error", ps.diff_pair_name,
                "Differential pair '" + ps.diff_pair_name + "' length skew " +
                fmt_num(ps.abs_length_skew_mm, 3) + " mm exceeds limit " + fmt_num(*ps.skew_limit_mm, 3) + " mm.");
            f.measured_value = ps.abs_length_skew_mm;
            f.limit_value = *ps.skew_limit_mm;
            f.units = "mm";
            rep.findings.push_back(std::move(f));
        }
        if (ps.skew_limit_ps && ps.abs_delay_skew_ps > *ps.skew_limit_ps + kDelayTolPs) {
            pair_fail = true;
            auto f = make_finding(
                XSignalFindingKind::IntraPairSkewExceeded, "error", ps.diff_pair_name,
                "Differential pair '" + ps.diff_pair_name + "' delay skew " +
                fmt_num(ps.abs_delay_skew_ps, 3) + " ps exceeds limit " + fmt_num(*ps.skew_limit_ps, 3) + " ps.");
            f.measured_value = ps.abs_delay_skew_ps;
            f.limit_value = *ps.skew_limit_ps;
            f.units = "ps";
            rep.findings.push_back(std::move(f));
        }
        if (ps.skew_limit_ps) {
            tighten(mp.delay_margin_ps, *ps.skew_limit_ps - ps.abs_delay_skew_ps);
            tighten(mn.delay_margin_ps, *ps.skew_limit_ps - ps.abs_delay_skew_ps);
        }
        const bool incomplete = mp.status == "unassessed" || mn.status == "unassessed";
        ps.status = pair_fail ? "fail" : incomplete ? "unassessed" : "pass";
        if (pair_fail) {
            mp.status = "fail";
            mn.status = "fail";
        }
        rep.diff_pairs.push_back(std::move(ps));
    }

    for (auto& m : rep.xsignals) {
        if (m.polarity != XSignalPolarity::Negative || paired_negative.count(m.name)) continue;
        rep.findings.push_back(make_finding(XSignalFindingKind::Unassessed, "error", m.name,
            "The negative xSignal has no matching positive xSignal."));
        if (m.status == "pass") m.status = "unassessed";
    }

    // Collect implicit groups from xSignal group_name fields.
    for (const auto& [name, spec] : merged_xs) {
        if (spec.group_name.empty()) continue;
        auto& grp = merged_groups[spec.group_name];
        if (grp.name.empty()) grp.name = spec.group_name;
        push_unique_str(grp.xsignal_names, name);
    }

    // Evaluate matched xSignal groups.
    for (const auto& [gname, grp] : merged_groups) {
        XSignalGroupAuditSummary gs;
        gs.name = gname;
        gs.tolerance_mm = grp.tolerance_mm;
        gs.tolerance_ps = grp.tolerance_ps;

        std::vector<std::size_t> member_indices;
        for (const auto& mname : grp.xsignal_names) {
            auto it = xs_index.find(mname);
            if (it == xs_index.end()) continue;
            tighten(gs.tolerance_mm, merged_xs.at(mname).budget.group_tolerance_mm);
            tighten(gs.tolerance_ps, merged_xs.at(mname).budget.group_tolerance_ps);
            gs.members.push_back(mname);
            member_indices.push_back(it->second);
        }
        // A time target without a tolerance requires an exact match within the audit precision.
        if (grp.target_delay_ps && !gs.tolerance_ps) gs.tolerance_ps = 0;
        if (member_indices.empty() || member_indices.size() != grp.xsignal_names.size()) {
            auto finding = make_finding(XSignalFindingKind::Unassessed, "error", "",
                "The xSignal group '" + gname + "' is empty or has a missing member.");
            finding.group_name = gname;
            rep.findings.push_back(std::move(finding));
            gs.status = "unassessed";
            rep.groups.push_back(std::move(gs));
            continue;
        }

        double min_len = std::numeric_limits<double>::infinity();
        double max_len = -std::numeric_limits<double>::infinity();
        double min_del = std::numeric_limits<double>::infinity();
        double max_del = -std::numeric_limits<double>::infinity();
        bool all_conn = true;
        for (std::size_t idx : member_indices) {
            const auto& m = rep.xsignals[idx];
            if (!m.connected) {
                all_conn = false;
                continue;
            }
            min_len = std::min(min_len, m.total_length_mm);
            max_len = std::max(max_len, m.total_length_mm);
            min_del = std::min(min_del, m.total_delay_ps);
            max_del = std::max(max_del, m.total_delay_ps);
        }
        if (!all_conn || !std::isfinite(min_len)) {
            gs.status = "fail";
            rep.groups.push_back(std::move(gs));
            continue;
        }

        gs.min_length_mm = min_len;
        gs.max_length_mm = max_len;
        gs.spread_length_mm = max_len - min_len;
        gs.min_delay_ps = min_del;
        gs.max_delay_ps = max_del;
        gs.spread_delay_ps = max_del - min_del;

        bool grp_fail = false;
        auto check_target = [&](std::optional<double> target, std::optional<double> tolerance,
                                double minimum, double maximum, double epsilon, const char* units) {
            if (!target || !tolerance) return;
            const double deviation = std::max(std::abs(minimum - *target), std::abs(maximum - *target));
            if (deviation <= *tolerance + epsilon) return;
            grp_fail = true;
            auto f = make_finding(XSignalFindingKind::GroupSkewExceeded, "error", "",
                                  "A member of group '" + gname + "' is outside the target tolerance in " + units + ".");
            f.group_name = gname;
            f.measured_value = deviation;
            f.limit_value = *tolerance;
            f.units = units;
            rep.findings.push_back(std::move(f));
        };
        check_target(grp.target_length_mm, gs.tolerance_mm, min_len, max_len, kLenTolMm, "mm");
        check_target(grp.target_delay_ps, gs.tolerance_ps, min_del, max_del, kDelayTolPs, "ps");
        if (gs.tolerance_mm && gs.spread_length_mm > *gs.tolerance_mm + kLenTolMm) {
            grp_fail = true;
            auto f = make_finding(
                XSignalFindingKind::GroupSkewExceeded, "error", gname,
                "Matched xSignal group '" + gname + "' length spread " + fmt_num(gs.spread_length_mm, 3) +
                " mm exceeds tolerance " + fmt_num(*gs.tolerance_mm, 3) + " mm.");
            f.group_name = gname;
            f.measured_value = gs.spread_length_mm;
            f.limit_value = *gs.tolerance_mm;
            f.units = "mm";
            rep.findings.push_back(std::move(f));
        }
        if (gs.tolerance_ps && gs.spread_delay_ps > *gs.tolerance_ps + kDelayTolPs) {
            grp_fail = true;
            auto f = make_finding(
                XSignalFindingKind::GroupSkewExceeded, "error", gname,
                "Matched xSignal group '" + gname + "' delay spread " + fmt_num(gs.spread_delay_ps, 3) +
                " ps exceeds tolerance " + fmt_num(*gs.tolerance_ps, 3) + " ps.");
            f.group_name = gname;
            f.measured_value = gs.spread_delay_ps;
            f.limit_value = *gs.tolerance_ps;
            f.units = "ps";
            rep.findings.push_back(std::move(f));
        }

        for (std::size_t idx : member_indices) {
            rep.xsignals[idx].group_skew_mm = gs.spread_length_mm;
            rep.xsignals[idx].group_skew_ps = gs.spread_delay_ps;
            auto& m = rep.xsignals[idx];
            if (gs.tolerance_ps) {
                tighten(m.delay_margin_ps, *gs.tolerance_ps - gs.spread_delay_ps);
                if (grp.target_delay_ps)
                    tighten(m.delay_margin_ps, *gs.tolerance_ps - std::abs(m.total_delay_ps - *grp.target_delay_ps));
            }
            if (grp_fail) m.status = "fail";
        }
        const bool incomplete = std::ranges::any_of(member_indices, [&](auto idx) {
            return rep.xsignals[idx].status == "unassessed";
        });
        gs.status = grp_fail ? "fail" : incomplete ? "unassessed" : "pass";
        rep.groups.push_back(std::move(gs));
    }

    // Bind each path to its actual nets, series pins and applicable limits.
    for (auto& m : rep.xsignals) {
        auto path = merged_xs.at(m.name);
        path.ordered_nets = m.net_names;
        path.start_package_delay_ps.reset();
        path.end_package_delay_ps.reset();
        path.series_components.clear();
        for (const auto& part : m.series_components)
            path.series_components.push_back({part.ref, part.kind, part.in_pin, part.out_pin, {}});
        auto key = serialize_one_xsignal(path);
        for (const auto& [_, group] : merged_groups)
            if (std::ranges::find(group.xsignal_names, m.name) != group.xsignal_names.end())
                key += serialize_one_group(group);
        for (const auto& pair : rep.diff_pairs) {
            if (pair.positive_xsignal != m.name && pair.negative_xsignal != m.name) continue;
            key += json_escape(pair.positive_xsignal) + json_escape(pair.negative_xsignal) +
                   "/" + delay_value(pair.skew_limit_ps) + "/" + delay_value(pair.skew_limit_mm);
        }
        m.timing_binding = input_sha256(key);
    }

    // Sort findings deterministically.
    std::sort(rep.findings.begin(), rep.findings.end(), [](const XSignalFinding& a, const XSignalFinding& b) {
        return std::tie(a.severity, a.code, a.xsignal_name, a.component, a.message) <
               std::tie(b.severity, b.code, b.xsignal_name, b.component, b.message);
    });

    bool any_error = false;
    bool any_unassessed = false;
    for (const auto& f : rep.findings) {
        if (f.severity == "error") {
            if (f.kind == XSignalFindingKind::Unassessed) any_unassessed = true;
            else any_error = true;
        }
    }
    for (const auto& m : rep.xsignals) {
        if (m.status == "fail") any_error = true;
        else if (m.status == "unassessed") any_unassessed = true;
    }
    if (any_error) rep.status = "fail";
    else if (any_unassessed) rep.status = "unassessed";
    else rep.status = "pass";
    return rep;
}

// ---------------------------------------------------------------------------
// Deterministic JSON & HTML serializers
// ---------------------------------------------------------------------------

std::string format_xsignal_audit_json(const XSignalAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"schema_version\": " << report.schema_version << ",\n";
    o << "  \"read_only\": " << (report.read_only ? "true" : "false") << ",\n";
    o << "  \"status\": " << json_escape(report.status) << ",\n";
    o << "  \"delay_model\": " << json_escape(report.delay_model) << ",\n";
    o << "  \"xsignal_count\": " << report.xsignals.size() << ",\n";
    o << "  \"group_count\": " << report.groups.size() << ",\n";
    o << "  \"diff_pair_count\": " << report.diff_pairs.size() << ",\n";

    o << "  \"xsignals\": [";
    for (std::size_t i = 0; i < report.xsignals.size(); ++i) {
        if (i > 0) o << ",";
        o << "\n    {\n";
        const auto& m = report.xsignals[i];
        o << "      \"name\": " << json_escape(m.name) << ",\n";
        o << "      \"class_name\": " << json_escape(m.class_name) << ",\n";
        o << "      \"group_name\": " << json_escape(m.group_name) << ",\n";
        o << "      \"start_pin\": " << json_escape(m.start_pin) << ",\n";
        o << "      \"end_pin\": " << json_escape(m.end_pin) << ",\n";
        o << "      \"diff_pair_name\": " << json_escape(m.diff_pair_name) << ",\n";
        o << "      \"polarity\": " << json_escape(xsignal_polarity_name(m.polarity)) << ",\n";
        o << "      \"mate_xsignal\": " << json_escape(m.mate_xsignal) << ",\n";
        o << "      \"connected\": " << (m.connected ? "true" : "false") << ",\n";
        o << "      \"ambiguous_branch\": " << (m.ambiguous_branch ? "true" : "false") << ",\n";
        o << "      \"polarity_swapped\": " << (m.polarity_swapped ? "true" : "false") << ",\n";
        o << "      \"delay_model\": " << json_escape(m.delay_model) << ",\n";
        o << "      \"status\": " << json_escape(m.status) << ",\n";
        o << "      \"copper_length_mm\": " << fmt_num(m.copper_length_mm, 4) << ",\n";
        o << "      \"copper_delay_ps\": " << fmt_num(m.copper_delay_ps, 4) << ",\n";
        o << "      \"via_count\": " << m.vias.size() << ",\n";
        o << "      \"via_barrel_length_mm\": " << fmt_num(m.via_barrel_length_mm, 4) << ",\n";
        o << "      \"via_barrel_delay_ps\": " << fmt_num(m.via_barrel_delay_ps, 4) << ",\n";
        o << "      \"series_delay_ps\": " << fmt_num(m.series_delay_ps, 4) << ",\n";
        o << "      \"start_package_delay_ps\": " << delay_value(m.start_package.ps) << ",\n";
        o << "      \"end_package_delay_ps\": " << delay_value(m.end_package.ps) << ",\n";
        o << "      \"start_package_source\": " << json_escape(m.start_package.source) << ",\n";
        o << "      \"end_package_source\": " << json_escape(m.end_package.source) << ",\n";
        o << "      \"delays_declared\": " << (m.delays_declared ? "true" : "false") << ",\n";
        o << "      \"delay_margin_ps\": " << (m.delay_margin_ps ? fmt_num(*m.delay_margin_ps, 4) : "null") << ",\n";
        o << "      \"die_length_mm\": " << fmt_num(m.die_length_mm, 4) << ",\n";
        o << "      \"total_length_mm\": " << fmt_num(m.total_length_mm, 4) << ",\n";
        o << "      \"total_delay_ps\": " << fmt_num(m.total_delay_ps, 4) << ",\n";
        o << "      \"intra_pair_skew_mm\": " << (m.intra_pair_skew_mm ? fmt_num(*m.intra_pair_skew_mm, 4) : "null") << ",\n";
        o << "      \"intra_pair_skew_ps\": " << (m.intra_pair_skew_ps ? fmt_num(*m.intra_pair_skew_ps, 4) : "null") << ",\n";
        o << "      \"group_skew_mm\": " << (m.group_skew_mm ? fmt_num(*m.group_skew_mm, 4) : "null") << ",\n";
        o << "      \"group_skew_ps\": " << (m.group_skew_ps ? fmt_num(*m.group_skew_ps, 4) : "null") << ",\n";

        o << "      \"net_segments\": [";
        for (std::size_t j = 0; j < m.net_segments.size(); ++j) {
            if (j > 0) o << ", ";
            const auto& ns = m.net_segments[j];
            o << "{\"net\": " << json_escape(ns.net_name)
              << ", \"layer\": " << json_escape(ns.layer)
              << ", \"topology\": " << json_escape(ns.topology)
              << ", \"effective_er\": " << fmt_num(ns.effective_er, 4)
              << ", \"segment_count\": " << ns.segment_count
              << ", \"length_mm\": " << fmt_num(ns.length_mm, 4)
              << ", \"delay_ps\": " << fmt_num(ns.delay_ps, 4) << "}";
        }
        o << "],\n";

        o << "      \"vias\": [";
        for (std::size_t j = 0; j < m.vias.size(); ++j) {
            if (j > 0) o << ", ";
            const auto& v = m.vias[j];
            o << "{\"net\": " << json_escape(v.net_name)
              << ", \"from_layer\": " << json_escape(v.from_layer)
              << ", \"to_layer\": " << json_escape(v.to_layer)
              << ", \"barrel_length_mm\": " << fmt_num(v.barrel_length_mm, 4)
              << ", \"barrel_delay_ps\": " << fmt_num(v.barrel_delay_ps, 4) << "}";
        }
        o << "],\n";

        o << "      \"series_components\": [";
        for (std::size_t j = 0; j < m.series_components.size(); ++j) {
            if (j > 0) o << ", ";
            const auto& sc = m.series_components[j];
            o << "{\"ref\": " << json_escape(sc.ref)
              << ", \"kind\": " << json_escape(sc.kind)
              << ", \"in_pin\": " << json_escape(sc.in_pin)
              << ", \"out_pin\": " << json_escape(sc.out_pin)
              << ", \"in_net\": " << json_escape(sc.in_net)
              << ", \"out_net\": " << json_escape(sc.out_net)
              << ", \"propagation_delay_ps\": " << (sc.delay_declared ? delay_value(sc.propagation_delay_ps) : "null")
              << ", \"source\": " << json_escape(sc.source())
              << ", \"delay_declared\": " << (sc.delay_declared ? "true" : "false") << "}";
        }
        o << "]\n    }";
    }
    o << (report.xsignals.empty() ? "],\n" : "\n  ],\n");

    o << "  \"groups\": [";
    for (std::size_t i = 0; i < report.groups.size(); ++i) {
        if (i > 0) o << ",";
        const auto& g = report.groups[i];
        o << "\n    {\"name\": " << json_escape(g.name)
          << ", \"status\": " << json_escape(g.status)
          << ", \"min_length_mm\": " << fmt_num(g.min_length_mm, 4)
          << ", \"max_length_mm\": " << fmt_num(g.max_length_mm, 4)
          << ", \"spread_length_mm\": " << fmt_num(g.spread_length_mm, 4)
          << ", \"min_delay_ps\": " << fmt_num(g.min_delay_ps, 4)
          << ", \"max_delay_ps\": " << fmt_num(g.max_delay_ps, 4)
          << ", \"spread_delay_ps\": " << fmt_num(g.spread_delay_ps, 4)
          << ", \"tolerance_mm\": " << (g.tolerance_mm ? fmt_num(*g.tolerance_mm, 4) : "null")
          << ", \"tolerance_ps\": " << (g.tolerance_ps ? fmt_num(*g.tolerance_ps, 4) : "null")
          << ", \"members\": [";
        for (std::size_t j = 0; j < g.members.size(); ++j) {
            if (j > 0) o << ", ";
            o << json_escape(g.members[j]);
        }
        o << "]}";
    }
    o << (report.groups.empty() ? "],\n" : "\n  ],\n");

    o << "  \"diff_pairs\": [";
    for (std::size_t i = 0; i < report.diff_pairs.size(); ++i) {
        if (i > 0) o << ",";
        const auto& p = report.diff_pairs[i];
        o << "\n    {\"diff_pair_name\": " << json_escape(p.diff_pair_name)
          << ", \"positive_xsignal\": " << json_escape(p.positive_xsignal)
          << ", \"negative_xsignal\": " << json_escape(p.negative_xsignal)
          << ", \"signed_length_skew_mm\": " << fmt_num(p.signed_length_skew_mm, 4)
          << ", \"abs_length_skew_mm\": " << fmt_num(p.abs_length_skew_mm, 4)
          << ", \"signed_delay_skew_ps\": " << fmt_num(p.signed_delay_skew_ps, 4)
          << ", \"abs_delay_skew_ps\": " << fmt_num(p.abs_delay_skew_ps, 4)
          << ", \"skew_limit_mm\": " << (p.skew_limit_mm ? fmt_num(*p.skew_limit_mm, 4) : "null")
          << ", \"skew_limit_ps\": " << (p.skew_limit_ps ? fmt_num(*p.skew_limit_ps, 4) : "null")
          << ", \"polarity_swapped\": " << (p.polarity_swapped ? "true" : "false")
          << ", \"status\": " << json_escape(p.status) << "}";
    }
    o << (report.diff_pairs.empty() ? "],\n" : "\n  ],\n");

    o << "  \"findings\": [";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        if (i > 0) o << ",";
        const auto& f = report.findings[i];
        o << "\n    {\"code\": " << json_escape(f.code)
          << ", \"severity\": " << json_escape(f.severity)
          << ", \"xsignal\": " << json_escape(f.xsignal_name)
          << ", \"group\": " << json_escape(f.group_name)
          << ", \"component\": " << json_escape(f.component)
          << ", \"measured\": " << (f.measured_value ? fmt_num(*f.measured_value, 4) : "null")
          << ", \"limit\": " << (f.limit_value ? fmt_num(*f.limit_value, 4) : "null")
          << ", \"units\": " << json_escape(f.units)
          << ", \"message\": " << json_escape(f.message) << "}";
    }
    o << (report.findings.empty() ? "],\n" : "\n  ],\n");

    o << "  \"warnings\": [";
    for (std::size_t i = 0; i < report.warnings.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(report.warnings[i]);
    }
    o << "]\n}";
    return o.str();
}

std::string render_xsignal_audit_html(const XSignalAuditReport& report) {
    if (report.empty()) return {};
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<section id=\"xsignals\">\n";
    o << "  <h2>Named xSignals</h2>\n";
    o << "  <p>Status: <strong>" << html_escape(report.status)
      << "</strong> | Delay model: <code>" << html_escape(report.delay_model)
      << "</code> | xSignals: " << report.xsignals.size()
      << " | Groups: " << report.groups.size()
      << " | Differential pairs: " << report.diff_pairs.size() << "</p>\n";

    if (!report.xsignals.empty()) {
        o << "  <table>\n"
          << "    <thead><tr><th>xSignal</th><th>Path</th><th>Series Parts</th><th>Vias</th>"
          << "<th>Length (mm)</th><th>Delay (ps)</th><th>Skew</th><th>Status</th></tr></thead>\n"
          << "    <tbody>\n";
        for (const auto& m : report.xsignals) {
            std::string parts;
            for (std::size_t i = 0; i < m.series_components.size(); ++i) {
                if (i > 0) parts += ", ";
                const auto& part = m.series_components[i];
                parts += part.ref + " (" + part.source() + ")";
                if (part.delay_declared) parts += " " + delay_value(part.propagation_delay_ps) + " ps";
            }
            auto pin = [](const std::string& name, const EndpointDelay& delay) {
                return name + " (" + delay.source + ")" + (delay.ps ? " " + delay_value(delay.ps) + " ps" : "");
            };
            std::string skew_str = "-";
            if (m.intra_pair_skew_ps) skew_str = fmt_num(*m.intra_pair_skew_ps, 3) + " ps (pair)";
            else if (m.group_skew_ps) skew_str = fmt_num(*m.group_skew_ps, 3) + " ps (group)";
            o << "      <tr><td>" << html_escape(m.name)
              << "</td><td>" << html_escape(pin(m.start_pin, m.start_package) + " -> " + pin(m.end_pin, m.end_package))
              << "</td><td>" << html_escape(parts.empty() ? "-" : parts)
              << "</td><td>" << m.vias.size()
              << "</td><td>" << fmt_num(m.total_length_mm, 3)
              << "</td><td>" << fmt_num(m.total_delay_ps, 3)
              << "</td><td>" << html_escape(skew_str)
              << "</td><td>" << html_escape(m.status) << "</td></tr>\n";
        }
        o << "    </tbody>\n  </table>\n";
    }
    if (!report.findings.empty()) {
        o << "  <h3>xSignal Findings</h3>\n  <ul>\n";
        for (const auto& f : report.findings) {
            o << "    <li><code>" << html_escape(f.code) << "</code> (" << html_escape(f.severity)
              << ") " << html_escape(f.xsignal_name) << ": " << html_escape(f.message) << "</li>\n";
        }
        o << "  </ul>\n";
    }
    o << "</section>\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Lossless native board property persistence and JSON config I/O
// ---------------------------------------------------------------------------

KiCadBoardProperty encode_xsignal_property(const XSignalSpec& spec) {
    KiCadBoardProperty prop;
    prop.key = std::string(kXSignalPropPrefix) + spec.name;
    prop.value = serialize_one_xsignal(spec);
    return prop;
}

std::optional<XSignalSpec> decode_xsignal_property(const KiCadBoardProperty& prop, std::string* error) {
    if (!starts_with(prop.key, kXSignalPropPrefix)) return std::nullopt;
    XJsonVal root;
    std::vector<std::string> errs;
    if (!parse_document(prop.value, root, errs)) {
        if (error) *error = errs.empty() ? "invalid JSON in xSignal property" : errs.front();
        return std::nullopt;
    }
    XSignalSpec spec;
    parse_xsignal_obj(root, prop.key, spec, errs);
    if (!errs.empty()) {
        if (error) *error = errs.front();
        return std::nullopt;
    }
    return spec;
}

std::vector<XSignalSpec> read_xsignals_from_pcb(const KiCadPcb& pcb, std::vector<std::string>* warnings) {
    std::map<std::string, XSignalSpec> by_name;
    for (const auto& prop : pcb.properties) {
        if (!starts_with(prop.key, kXSignalPropPrefix)) continue;
        std::string err;
        auto spec = decode_xsignal_property(prop, &err);
        if (spec) by_name[spec->name] = std::move(*spec);
        else if (warnings && !err.empty()) warnings->push_back(prop.key + ": " + err);
    }
    std::vector<XSignalSpec> out;
    out.reserve(by_name.size());
    for (auto& [_, spec] : by_name) out.push_back(std::move(spec));
    return out;
}

KiCadBoardProperty encode_xsignal_group_property(const XSignalGroupSpec& spec) {
    KiCadBoardProperty prop;
    prop.key = std::string(kXSignalGroupPropPrefix) + spec.name;
    prop.value = serialize_one_group(spec);
    return prop;
}

std::optional<XSignalGroupSpec> decode_xsignal_group_property(const KiCadBoardProperty& prop, std::string* error) {
    if (!starts_with(prop.key, kXSignalGroupPropPrefix)) return std::nullopt;
    XJsonVal root;
    std::vector<std::string> errs;
    if (!parse_document(prop.value, root, errs)) {
        if (error) *error = errs.empty() ? "invalid JSON in xSignal group property" : errs.front();
        return std::nullopt;
    }
    XSignalGroupSpec spec;
    parse_group_obj(root, prop.key, spec, errs);
    if (!errs.empty()) {
        if (error) *error = errs.front();
        return std::nullopt;
    }
    return spec;
}

std::vector<XSignalGroupSpec> read_xsignal_groups_from_pcb(const KiCadPcb& pcb,
                                                           std::vector<std::string>* warnings) {
    std::map<std::string, XSignalGroupSpec> by_name;
    for (const auto& prop : pcb.properties) {
        if (!starts_with(prop.key, kXSignalGroupPropPrefix)) continue;
        std::string err;
        auto spec = decode_xsignal_group_property(prop, &err);
        if (spec) by_name[spec->name] = std::move(*spec);
        else if (warnings && !err.empty()) warnings->push_back(prop.key + ": " + err);
    }
    std::vector<XSignalGroupSpec> out;
    out.reserve(by_name.size());
    for (auto& [_, spec] : by_name) out.push_back(std::move(spec));
    return out;
}

bool parse_xsignal_config_json(std::string_view json_text, XSignalConfig& out, std::vector<std::string>& errors) {
    out = XSignalConfig{};
    XJsonVal root;
    if (!parse_document(json_text, root, errors)) return false;
    if (root.kind != XJsonVal::Kind::Object) {
        errors.push_back("$: expected JSON object");
        return false;
    }
    const bool is_plan = root.obj_val.contains("stages") || root.obj_val.contains("kind");

    std::set<std::string> seen_xs;
    std::set<std::string> seen_grp;
    for (const auto& [k, v] : root.obj_val) {
        if (k == "schema_version") {
            if (v.kind != XJsonVal::Kind::Number || !v.is_int || v.int_val != kXSignalSchemaVersion) {
                errors.push_back("schema_version: expected 1");
            }
        } else if (k == "xsignals") {
            if (v.kind != XJsonVal::Kind::Array) {
                errors.push_back("xsignals: expected array");
                continue;
            }
            for (std::size_t j = 0; j < v.arr_val.size(); ++j) {
                XSignalSpec xs;
                parse_xsignal_obj(v.arr_val[j], "xsignals[" + std::to_string(j) + "]", xs, errors);
                if (!xs.name.empty() && !seen_xs.insert(xs.name).second) {
                    errors.push_back("xsignals[" + std::to_string(j) + "].name: duplicate xSignal '" + xs.name + "'");
                }
                out.xsignals.push_back(std::move(xs));
            }
        } else if (k == "xsignal_groups" || k == "groups") {
            if (v.kind != XJsonVal::Kind::Array) {
                errors.push_back(k + ": expected array");
                continue;
            }
            for (std::size_t j = 0; j < v.arr_val.size(); ++j) {
                XSignalGroupSpec grp;
                parse_group_obj(v.arr_val[j], k + "[" + std::to_string(j) + "]", grp, errors);
                if (!grp.name.empty() && !seen_grp.insert(grp.name).second) {
                    errors.push_back(k + "[" + std::to_string(j) + "].name: duplicate group '" + grp.name + "'");
                }
                out.groups.push_back(std::move(grp));
            }
        } else if (k == "xsignal_discoveries" || k == "discoveries") {
            if (v.kind != XJsonVal::Kind::Array) {
                errors.push_back(k + ": expected array");
                continue;
            }
            for (std::size_t j = 0; j < v.arr_val.size(); ++j) {
                XSignalDiscoverySpec disc;
                parse_discovery_obj(v.arr_val[j], k + "[" + std::to_string(j) + "]", disc, errors);
                out.discoveries.push_back(std::move(disc));
            }
        } else if (!is_plan) {
            errors.push_back(k + ": unknown top-level xSignal config key '" + k + "'");
        }
    }
    return errors.empty();
}

std::string serialize_xsignal_config_json(const XSignalConfig& config) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"schema_version\": " << kXSignalSchemaVersion << ",\n";
    o << "  \"xsignals\": [";
    for (std::size_t i = 0; i < config.xsignals.size(); ++i) {
        if (i > 0) o << ",";
        o << "\n    " << serialize_one_xsignal(config.xsignals[i]);
    }
    o << (config.xsignals.empty() ? "],\n" : "\n  ],\n");

    o << "  \"xsignal_groups\": [";
    for (std::size_t i = 0; i < config.groups.size(); ++i) {
        if (i > 0) o << ",";
        o << "\n    " << serialize_one_group(config.groups[i]);
    }
    o << (config.groups.empty() ? "],\n" : "\n  ],\n");

    o << "  \"xsignal_discoveries\": [";
    for (std::size_t i = 0; i < config.discoveries.size(); ++i) {
        if (i > 0) o << ",";
        o << "\n    " << serialize_one_discovery(config.discoveries[i]);
    }
    o << (config.discoveries.empty() ? "]\n" : "\n  ]\n");
    o << "}\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Multi-hop differential xSignal pair router
// ---------------------------------------------------------------------------

XSignalDiffPairRouteResult route_xsignal_diff_pairs(const KiCadPcb& pcb,
                                                    const XSignalConfig& config,
                                                    const KiCadDesignRules& rules,
                                                    bool tune_skew) {
    XSignalDiffPairRouteResult out;
    out.routed_pcb_text = pcb.serialize();

    XSignalAuditOptions aopt;
    aopt.discoveries = config.discoveries;
    std::map<std::string, XSignalSpec> by_name;
    for (const auto& xs : read_xsignals_from_pcb(pcb, &out.errors)) by_name[xs.name] = xs;
    read_xsignal_groups_from_pcb(pcb, &out.errors);
    for (const auto& d : config.discoveries) {
        auto dr = discover_xsignals(pcb, d);
        for (const auto& f : dr.findings) {
            if (f.severity == "error") out.errors.push_back(f.message);
        }
        for (auto& xs : dr.xsignals) by_name[xs.name] = std::move(xs);
    }
    for (const auto& xs : config.xsignals) by_name[xs.name] = xs;

    std::vector<DiffPairIntent> hop_intents;
    std::set<std::pair<std::string, std::string>> seen_pair_names;
    for (const auto& [name, sp] : by_name) {
        if (sp.polarity != XSignalPolarity::Positive) continue;
        std::string mate = sp.mate_xsignal;
        if (mate.empty() && !sp.diff_pair_name.empty()) {
            for (const auto& [oname, ospec] : by_name) {
                if (ospec.diff_pair_name == sp.diff_pair_name && ospec.polarity == XSignalPolarity::Negative) {
                    mate = oname;
                    break;
                }
            }
        }
        if (mate.empty() || !by_name.count(mate) || by_name.at(mate).polarity != XSignalPolarity::Negative ||
            (!by_name.at(mate).mate_xsignal.empty() && by_name.at(mate).mate_xsignal != name)) {
            out.errors.push_back("Invalid differential mate for xSignal '" + name + "'.");
            continue;
        }
        if (!seen_pair_names.insert({name, mate}).second) continue;
        const auto& sn = by_name[mate];

        // Build ordered pin-to-pin hops across series components for P and N.
        auto pin_hops = [&](const XSignalSpec& xs) -> std::vector<std::pair<const KiCadPad*, const KiCadPad*>> {
            std::vector<std::pair<const KiCadPad*, const KiCadPad*>> hops;
            const KiCadPad* cur = find_pad_by_spec(pcb, xs.start_pin);
            const KiCadPad* end = find_pad_by_spec(pcb, xs.end_pin);
            if (!cur || !end) return hops;
            for (const auto& sc : xs.series_components) {
                const KiCadFootprint* fp = nullptr;
                for (const auto& f : pcb.footprints) {
                    if (f.reference == sc.ref) {
                        fp = &f;
                        break;
                    }
                }
                if (!fp) return {};
                const KiCadPad* pin_in = nullptr;
                const KiCadPad* pin_out = nullptr;
                if (!sc.in_pin.empty() && !sc.out_pin.empty()) {
                    for (const auto& p : fp->pads) {
                        if (p.pad_number == sc.in_pin) pin_in = &p;
                        if (p.pad_number == sc.out_pin) pin_out = &p;
                    }
                } else if (fp->pads.size() == 2) {
                    if (fp->pads[0].net_name == cur->net_name) {
                        pin_in = &fp->pads[0];
                        pin_out = &fp->pads[1];
                    } else {
                        pin_in = &fp->pads[1];
                        pin_out = &fp->pads[0];
                    }
                }
                if (!pin_in || !pin_out || pin_in == pin_out || cur->net_name.empty() ||
                    cur->net_name != pin_in->net_name) return {};
                hops.emplace_back(cur, pin_in);
                cur = pin_out;
            }
            if (cur->net_name.empty() || cur->net_name != end->net_name) return {};
            hops.emplace_back(cur, end);
            return hops;
        };

        const auto hops_p = pin_hops(sp);
        const auto hops_n = pin_hops(sn);
        if (hops_p.empty() || hops_p.size() != hops_n.size()) {
            out.errors.push_back("Mismatched series hop count for differential xSignal pair '" +
                                 sp.diff_pair_name + "'.");
            continue;
        }
        for (std::size_t h = 0; h < hops_p.size(); ++h) {
            DiffPairIntent intent;
            intent.name = (sp.diff_pair_name.empty() ? name : sp.diff_pair_name) + "_hop" + std::to_string(h);
            intent.net_p = hops_p[h].first->net_name;
            intent.net_n = hops_n[h].first->net_name;
            auto make_ep = [](const KiCadPad* p) {
                DiffPairEndpoint ep;
                ep.footprint_ref = p->footprint_ref;
                ep.pad_number = p->pad_number;
                return ep;
            };
            intent.source_p = make_ep(hops_p[h].first);
            intent.load_p = make_ep(hops_p[h].second);
            intent.source_n = make_ep(hops_n[h].first);
            intent.load_n = make_ep(hops_n[h].second);
            hop_intents.push_back(std::move(intent));
        }
    }

    out.hops_requested = static_cast<int>(hop_intents.size());
    if (hop_intents.empty() || !out.errors.empty()) {
        out.audit = audit_xsignals(pcb, config.xsignals, config.groups, aopt);
        out.ok = out.errors.empty() && (out.audit.status == "pass" || out.audit.empty());
        return out;
    }

    DiffPairRouteOptions ropt;
    const auto routed = route_diff_pairs(pcb, hop_intents, rules, ropt);
    out.hops_routed = routed.pairs_routed;
    out.total_expansions = routed.total_expansions;
    out.edits = routed.edits;
    out.routed_pcb_text = routed.routed_pcb_text;
    for (const auto& pr : routed.pairs) {
        if (!pr.routed) {
            out.errors.push_back("Failed to route hop '" + pr.pair_name + "': " +
                                 (pr.refusal_reasons.empty() ? "no route found" : pr.refusal_reasons.front()));
        }
    }

    KiCadPcb cur_pcb = read_kicad_pcb(out.routed_pcb_text);
    if (tune_skew && routed.all_routed) {
        XSignalTuneOptions topt;
        topt.time_matching = true;
        const auto tres = tune_xsignals(cur_pcb, config, &rules, topt);
        if (tres.modified) {
            // The router appends copper. The tuner can replace both original tracks
            // and appended tracks, but callers apply the combined edits to the original.
            auto& added = out.edits.add_segments;
            std::set<std::size_t> removed(tres.edits.remove_top_level_indices.begin(),
                                          tres.edits.remove_top_level_indices.end());
            std::size_t kept = 0;
            for (std::size_t i = 0; i < added.size(); ++i) {
                const auto& seg = cur_pcb.segments.at(pcb.segments.size() + i);
                if (removed.erase(seg.top_level_index)) continue;
                if (kept != i) added[kept] = std::move(added[i]);
                ++kept;
            }
            added.resize(kept);
            added.insert(added.end(), tres.edits.add_segments.begin(), tres.edits.add_segments.end());
            out.edits.remove_top_level_indices.assign(removed.begin(), removed.end());
            out.edits.upsert_properties = tres.edits.upsert_properties;
            out.tuned = true;
            out.routed_pcb_text = pcb.write_with_edits(out.edits);
            cur_pcb = read_kicad_pcb(out.routed_pcb_text);
        }
    }

    out.audit = audit_xsignals(cur_pcb, config.xsignals, config.groups, aopt);
    out.ok = out.errors.empty() && routed.all_routed && out.audit.status == "pass";
    return out;
}

}  // namespace kr
