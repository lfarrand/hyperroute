// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/current_infer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {

namespace {

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }
bool is_finite_nonneg(double v) { return std::isfinite(v) && v >= 0.0; }

std::string to_upper(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string to_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string trim(std::string_view s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

// Replace common UTF-8 Greek symbols (micro, ohm) with ASCII equivalents.
std::string normalize_unit_utf8(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (i + 1 < text.size()) {
            unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            // UTF-8 micro sign U+00B5 (C2 B5) or Greek mu U+03BC (CE BC)
            if ((c == 0xC2u && c1 == 0xB5u) || (c == 0xCEu && c1 == 0xBCu)) {
                out.push_back('u');
                ++i;
                continue;
            }
            // UTF-8 Greek capital omega U+03A9 (CE A9)
            if (c == 0xCEu && c1 == 0xA9u) {
                out.append("ohm");
                ++i;
                continue;
            }
        }
        if (i + 2 < text.size()) {
            unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
            // UTF-8 Ohm sign U+2126 (E2 84 A6)
            if (c == 0xE2u && c1 == 0x84u && c2 == 0xA6u) {
                out.append("ohm");
                i += 2;
                continue;
            }
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string fmt_num(double v, int sig = 5) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(sig) << v;
    std::string s = o.str();
    if (s == "-0") s = "0";
    return s;
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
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
        } else if (c < 0x20u) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int sig = 9) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-15) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(sig) << v;
    std::string s = o.str();
    if (s == "-0") s = "0";
    return s;
}

std::string json_opt_num(const std::optional<double>& v, int sig = 9) {
    return v.has_value() ? json_num(*v, sig) : "null";
}

std::string json_str_array(const std::vector<std::string>& items) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '[';
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) o << ',';
        o << json_escape(items[i]);
    }
    o << ']';
    return o.str();
}

std::string json_limiter(const std::optional<CurrentLimiterRef>& lim) {
    if (!lim.has_value()) return "null";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"part_ref\":" << json_escape(lim->part_ref)
      << ",\"kind\":" << json_escape(lim->kind)
      << ",\"limit_a\":" << json_num(lim->limit_a)
      << ",\"detail\":" << json_escape(lim->detail) << '}';
    return o.str();
}

std::optional<double> parse_plain_double(std::string_view s) {
    if (s.empty()) return std::nullopt;
    std::string str(s);
    std::istringstream iss(str);
    iss.imbue(std::locale::classic());
    double v = 0.0;
    iss >> v;
    if (iss.fail() || !iss.eof() || !std::isfinite(v)) return std::nullopt;
    return v;
}

// Parse a positive value like "2A", "500mA", "1.5A" for explicit fuse ratings.
std::optional<double> parse_current_token_a(std::string_view text) {
    std::string norm = trim(normalize_unit_utf8(text));
    if (norm.empty()) return std::nullopt;
    // Scan whitespace/comma separated tokens for an explicit current rating.
    std::size_t pos = 0;
    while (pos < norm.size()) {
        while (pos < norm.size() && (std::isspace(static_cast<unsigned char>(norm[pos])) || norm[pos] == ',' || norm[pos] == '/')) {
            ++pos;
        }
        std::size_t start = pos;
        while (pos < norm.size() && !std::isspace(static_cast<unsigned char>(norm[pos])) && norm[pos] != ',' && norm[pos] != '/') {
            ++pos;
        }
        std::string tok = norm.substr(start, pos - start);
        if (tok.size() < 2) continue;
        std::size_t num_end = 0;
        bool seen_digit = false;
        bool seen_dot = false;
        while (num_end < tok.size()) {
            char ch = tok[num_end];
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                seen_digit = true;
                ++num_end;
            } else if (ch == '.' && !seen_dot) {
                seen_dot = true;
                ++num_end;
            } else {
                break;
            }
        }
        if (!seen_digit || num_end == tok.size()) continue;
        std::string unit = tok.substr(num_end);
        std::string ulow = to_lower(unit);
        double scale = 0.0;
        if (ulow == "a" || ulow == "amp" || ulow == "amps") {
            scale = 1.0;
        } else if (ulow == "ma") {
            scale = 1e-3;
        } else if (ulow == "ua") {
            scale = 1e-6;
        } else {
            continue;
        }
        auto base = parse_plain_double(std::string_view(tok).substr(0, num_end));
        if (base.has_value() && is_finite_pos(*base)) {
            return *base * scale;
        }
    }
    return std::nullopt;
}

std::string ref_prefix(std::string_view ref) {
    std::string p;
    for (unsigned char c : ref) {
        if (std::isalpha(c)) {
            p.push_back(static_cast<char>(std::toupper(c)));
        } else {
            break;
        }
    }
    return p;
}

std::string pad_key_str(std::string_view ref, std::string_view pin) {
    return std::string(ref) + "-" + std::string(pin);
}

using PinKey = std::pair<std::string, std::string>;

struct EdgeKey {
    std::string net;
    PinKey a;
    PinKey b;
};

EdgeKey make_canonical_edge_key(std::string_view net,
                                std::string_view r1, std::string_view p1,
                                std::string_view r2, std::string_view p2) {
    PinKey k1{std::string(r1), std::string(p1)};
    PinKey k2{std::string(r2), std::string(p2)};
    if (k2 < k1) std::swap(k1, k2);
    return EdgeKey{std::string(net), std::move(k1), std::move(k2)};
}

bool edge_matches(const BranchCurrentEstimate& br,
                  std::string_view net,
                  std::string_view r1, std::string_view p1,
                  std::string_view r2, std::string_view p2) {
    if (br.net_name != net) return false;
    auto k_br = make_canonical_edge_key(br.net_name, br.from_ref, br.from_pin, br.to_ref, br.to_pin);
    auto k_q = make_canonical_edge_key(net, r1, p1, r2, p2);
    return k_br.a == k_q.a && k_br.b == k_q.b;
}

bool is_signal_token(std::string_view tok) {
    static const std::set<std::string_view> kSignalTokens = {
        "EN", "ENABLE", "DIS", "DISABLE", "PG", "PGOOD", "POK", "GOOD",
        "SENSE", "SNS", "VSENSE", "ISENSE", "FAULT", "FLT", "ERR", "ERROR",
        "DET", "DETECT", "MON", "MONITOR", "FB", "VFB", "ADJ", "SW", "SWITCH",
        "GATE", "DRV", "DRIVE", "PWM", "CLK", "CLOCK", "SCL", "SDA", "MOSI",
        "MISO", "SCK", "TX", "RX", "TXD", "RXD", "INT", "IRQ", "RST", "RESET",
        "NRST", "CS", "NCS", "SS", "ALERT", "STAT", "STATUS", "OK", "LED",
        "BTN", "KEY", "CTRL", "CTL", "SEL", "SYNC", "COMP", "BOOT", "BST",
        "ILIM", "OVP", "UVLO", "TEMP", "NTC", "THERM", "ADC", "DAC", "GPIO",
        "IO", "SIG", "DATA", "ADDR", "FLAG", "NFAULT", "NEN", "PGOODN",
        "SHDN", "NSHDN", "WAKE", "TEST"
    };
    return kSignalTokens.count(tok) > 0;
}

bool is_ground_token(std::string_view tok) {
    static const std::set<std::string_view> kGroundTokens = {
        "GND", "AGND", "DGND", "PGND", "GNDA", "GNDD", "GNDP", "GNDREF",
        "VSS", "AVSS", "DVSS", "PVSS", "0V", "EARTH", "CHASSIS"
    };
    return kGroundTokens.count(tok) > 0;
}

bool is_power_prefix(std::string_view p) {
    return p.empty() || p == "+" || p == "-" || p == "P" || p == "PP" || p == "V" ||
           p == "VCC" || p == "VDD" || p == "VDDA" || p == "VDDD" || p == "VEE" ||
           p == "VIN" || p == "VOUT" || p == "VBAT" || p == "VBUS" || p == "VSYS" ||
           p == "AVDD" || p == "DVDD" || p == "PVDD" || p == "AVCC" || p == "DVCC";
}

// Parse a single uppercase token for a voltage like "+3V3", "3.3V", "V3P3", "-12V", "5V0".
std::optional<double> parse_voltage_from_token(std::string_view raw_tok, bool inherited_neg) {
    if (raw_tok.empty()) return std::nullopt;
    bool neg = inherited_neg;
    std::size_t i = 0;
    if (raw_tok[0] == '+') {
        i = 1;
    } else if (raw_tok[0] == '-') {
        neg = true;
        i = 1;
    }
    std::string_view tok = raw_tok.substr(i);
    if (tok.empty()) return std::nullopt;

    // Strip known leading rail letter prefix like P, PP, V before a digit.
    std::size_t first_digit = 0;
    while (first_digit < tok.size() && !std::isdigit(static_cast<unsigned char>(tok[first_digit]))) {
        ++first_digit;
    }
    if (first_digit >= tok.size()) return std::nullopt;
    std::string_view lead = tok.substr(0, first_digit);
    if (!is_power_prefix(lead)) return std::nullopt;
    std::string_view rest = tok.substr(first_digit);

    // Pattern 1: <digits>.<digits>V  or <digits>V  (e.g. "3.3V", "5V", "12V", "24V", "0.85V")
    if (rest.size() >= 2 && rest.back() == 'V') {
        std::string_view num_part = rest.substr(0, rest.size() - 1);
        // Also handle "3P3V" -> "3.3"
        std::string fixed;
        fixed.reserve(num_part.size());
        bool valid = true;
        int sep_count = 0;
        for (char ch : num_part) {
            if (std::isdigit(static_cast<unsigned char>(ch))) {
                fixed.push_back(ch);
            } else if ((ch == '.' || ch == 'P') && sep_count == 0) {
                fixed.push_back('.');
                ++sep_count;
            } else {
                valid = false;
                break;
            }
        }
        if (valid && !fixed.empty() && fixed.front() != '.' && fixed.back() != '.') {
            auto v = parse_plain_double(fixed);
            if (v.has_value() && *v >= 0.1 && *v <= 1000.0) {
                return neg ? -(*v) : *v;
            }
        }
    }

    // Pattern 2: <digits>V<digits> or <digits>P<digits> (e.g. "3V3", "5V0", "1V8", "0V85", "3P3")
    std::size_t sep = std::string_view::npos;
    for (std::size_t k = 0; k < rest.size(); ++k) {
        if (rest[k] == 'V' || rest[k] == 'P') {
            sep = k;
            break;
        }
    }
    if (sep != std::string_view::npos && sep > 0 && sep + 1 < rest.size()) {
        std::string_view int_part = rest.substr(0, sep);
        std::string_view frac_part = rest.substr(sep + 1);
        if (rest[sep] == 'P' && !frac_part.empty() && frac_part.back() == 'V') {
            frac_part = frac_part.substr(0, frac_part.size() - 1);
        }
        bool ok_int = !int_part.empty();
        for (char ch : int_part) ok_int = ok_int && (std::isdigit(static_cast<unsigned char>(ch)) != 0);
        bool ok_frac = !frac_part.empty();
        for (char ch : frac_part) ok_frac = ok_frac && (std::isdigit(static_cast<unsigned char>(ch)) != 0);
        if (ok_int && ok_frac) {
            std::string combined = std::string(int_part) + "." + std::string(frac_part);
            auto v = parse_plain_double(combined);
            if (v.has_value() && *v >= 0.1 && *v <= 1000.0) {
                return neg ? -(*v) : *v;
            }
        }
    }

    return std::nullopt;
}

InferPartKind classify_part_kind(const InferCircuitPart& part) {
    if (part.kind != InferPartKind::Unknown) return part.kind;

    const std::string pfx = ref_prefix(part.ref);
    const std::string val_up = to_upper(part.value);
    const std::string lib_up = to_upper(part.library_id);

    if (pfx == "R" || pfx == "RN") return InferPartKind::Resistor;
    if (pfx == "C") return InferPartKind::Capacitor;
    if (pfx == "L") return InferPartKind::Inductor;
    if (pfx == "FB") return InferPartKind::FerriteBead;
    if (pfx == "F" || pfx == "PTC" || pfx == "FUSE") return InferPartKind::Fuse;
    if (pfx == "LED") return InferPartKind::Led;
    if (pfx == "D") {
        if (val_up.find("LED") != std::string::npos || lib_up.find("LED") != std::string::npos) {
            return InferPartKind::Led;
        }
        return InferPartKind::Diode;
    }
    if (pfx == "Q" || pfx == "M") {
        if (part.ratings.rds_on_ohm.has_value() || pfx == "M" ||
            val_up.find("MOS") != std::string::npos || val_up.find("FET") != std::string::npos ||
            lib_up.find("MOS") != std::string::npos || lib_up.find("FET") != std::string::npos) {
            return InferPartKind::Mosfet;
        }
        for (const auto& pin : part.pins) {
            std::string pn = to_upper(pin.pin_name);
            if (pin.role == InferPinRole::Gate || pin.role == InferPinRole::Drain ||
                pin.role == InferPinRole::Source || pn == "G" || pn == "GATE" ||
                pn == "D" || pn == "DRAIN" || pn == "S" || pn == "SOURCE") {
                return InferPartKind::Mosfet;
            }
        }
        return InferPartKind::Bjt;
    }
    if (pfx == "J" || pfx == "P" || pfx == "CN" || pfx == "CON" || pfx == "X" || pfx == "USB") {
        return InferPartKind::Connector;
    }
    if (pfx == "TP") return InferPartKind::TestPoint;

    if (pfx == "U" || pfx == "IC" || pfx == "VR" || pfx == "REG" || pfx == "PS") {
        if (part.ratings.is_switching.has_value()) {
            return *part.ratings.is_switching ? InferPartKind::SwitchingRegulator
                                              : InferPartKind::LinearRegulator;
        }
        bool has_sw_pin = false;
        for (const auto& pin : part.pins) {
            std::string pn = to_upper(pin.pin_name);
            if (pin.role == InferPinRole::SwitchNode || pn == "SW" || pn == "LX" || pn == "PH" || pn == "PHASE") {
                has_sw_pin = true;
                break;
            }
        }
        if (part.ratings.efficiency.has_value() || part.ratings.switching_freq_hz.has_value() || has_sw_pin) {
            return InferPartKind::SwitchingRegulator;
        }
        if (part.ratings.v_ref_v.has_value() || part.ratings.v_out_nominal_v.has_value() ||
            part.ratings.dropout_v.has_value() || parse_fixed_regulator_voltage_v(part.value).has_value() ||
            pfx == "VR" || pfx == "REG") {
            return InferPartKind::LinearRegulator;
        }
        return InferPartKind::Ic;
    }

    return InferPartKind::Unknown;
}

InferPinRole classify_pin_role(const InferCircuitPin& pin, InferPartKind part_kind) {
    if (pin.role != InferPinRole::Unknown) return pin.role;

    const std::string pn = to_upper(trim(pin.pin_name));
    const std::string pt = to_lower(trim(pin.pin_type));

    if (pn == "GND" || pn == "AGND" || pn == "DGND" || pn == "PGND" || pn == "VSS" ||
        pn == "AVSS" || pn == "DVSS" || pn == "COM" || pn == "EP" || pn == "EPAD" ||
        pn == "RTN" || pn.rfind("GND", 0) == 0) {
        return InferPinRole::Ground;
    }

    if (part_kind == InferPartKind::LinearRegulator || part_kind == InferPartKind::SwitchingRegulator) {
        if (pn == "FB" || pn == "VFB" || pn == "ADJ" || pn == "VSENSE" || pn == "SENSE") {
            return InferPinRole::Feedback;
        }
        if (pn == "SW" || pn == "LX" || pn == "PH" || pn == "PHASE" || pn == "SWITCH") {
            return InferPinRole::SwitchNode;
        }
        if (pn == "VIN" || pn == "VI" || pn == "IN" || pn == "PVIN" || pn == "AVIN" || pn == "VBUS" || pn == "VDD" || pn == "VCC") {
            return InferPinRole::PowerIn;
        }
        if (pn == "VOUT" || pn == "VO" || pn == "OUT" || pn == "PVOUT" || pn == "VREG") {
            return InferPinRole::PowerOut;
        }
    }

    if (part_kind == InferPartKind::Mosfet) {
        if (pn == "G" || pn == "GATE") return InferPinRole::Gate;
        if (pn == "D" || pn == "DRAIN") return InferPinRole::Drain;
        if (pn == "S" || pn == "SOURCE") return InferPinRole::Source;
    }

    if (part_kind == InferPartKind::Diode || part_kind == InferPartKind::Led) {
        if (pn == "A" || pn == "ANODE" || pn == "+") return InferPinRole::Anode;
        if (pn == "K" || pn == "C" || pn == "CATHODE" || pn == "-") return InferPinRole::Cathode;
    }

    if (part_kind == InferPartKind::Resistor || part_kind == InferPartKind::Capacitor ||
        part_kind == InferPartKind::Inductor || part_kind == InferPartKind::FerriteBead ||
        part_kind == InferPartKind::Fuse) {
        return InferPinRole::Passive;
    }

    if (pn == "VIN" || pn == "VDD" || pn == "VCC" || pn == "AVDD" || pn == "DVDD" ||
        pn == "VBUS" || pn == "VBAT" || pn == "VSUP" || pn == "PWR" || pn == "VS" ||
        pt == "power_in") {
        return InferPinRole::PowerIn;
    }
    if (pn == "VOUT" || pn == "VO" || pt == "power_out") {
        return InferPinRole::PowerOut;
    }
    if (pt == "passive") return InferPinRole::Passive;
    if (pt == "input" || pt == "output" || pt == "bidirectional" || pt == "tri_state") {
        return InferPinRole::Signal;
    }

    return InferPinRole::Unknown;
}

std::optional<CurrentLimiterRef> tighter_limiter(
    const std::optional<CurrentLimiterRef>& a,
    const std::optional<CurrentLimiterRef>& b) {
    if (!a.has_value()) return b;
    if (!b.has_value()) return a;
    if (b->limit_a + 1e-12 < a->limit_a) return b;
    if (a->limit_a + 1e-12 < b->limit_a) return a;
    return (b->part_ref < a->part_ref) ? b : a;
}

double compute_median(std::vector<double> vals) {
    std::sort(vals.begin(), vals.end());
    const std::size_t n = vals.size();
    if (n == 0) return 0.0;
    if (n % 2 == 1) return vals[n / 2];
    return 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum string names
// ---------------------------------------------------------------------------

const char* infer_part_kind_name(InferPartKind kind) {
    switch (kind) {
        case InferPartKind::Unknown: return "unknown";
        case InferPartKind::Resistor: return "resistor";
        case InferPartKind::Capacitor: return "capacitor";
        case InferPartKind::Inductor: return "inductor";
        case InferPartKind::FerriteBead: return "ferrite_bead";
        case InferPartKind::Fuse: return "fuse";
        case InferPartKind::Diode: return "diode";
        case InferPartKind::Led: return "led";
        case InferPartKind::Mosfet: return "mosfet";
        case InferPartKind::Bjt: return "bjt";
        case InferPartKind::LinearRegulator: return "linear_regulator";
        case InferPartKind::SwitchingRegulator: return "switching_regulator";
        case InferPartKind::Connector: return "connector";
        case InferPartKind::Ic: return "ic";
        case InferPartKind::TestPoint: return "test_point";
    }
    return "unknown";
}

const char* infer_pin_role_name(InferPinRole role) {
    switch (role) {
        case InferPinRole::Unknown: return "unknown";
        case InferPinRole::PowerIn: return "power_in";
        case InferPinRole::PowerOut: return "power_out";
        case InferPinRole::Ground: return "ground";
        case InferPinRole::Feedback: return "feedback";
        case InferPinRole::SwitchNode: return "switch_node";
        case InferPinRole::Gate: return "gate";
        case InferPinRole::Drain: return "drain";
        case InferPinRole::Source: return "source";
        case InferPinRole::Anode: return "anode";
        case InferPinRole::Cathode: return "cathode";
        case InferPinRole::Passive: return "passive";
        case InferPinRole::SensePos: return "sense_pos";
        case InferPinRole::SenseNeg: return "sense_neg";
        case InferPinRole::Signal: return "signal";
    }
    return "unknown";
}

const char* infer_voltage_source_name(InferVoltageSource source) {
    switch (source) {
        case InferVoltageSource::Unknown: return "unknown";
        case InferVoltageSource::UserSupplied: return "user_supplied";
        case InferVoltageSource::FeedbackDivider: return "feedback_divider";
        case InferVoltageSource::RegulatorFixed: return "regulator_fixed";
        case InferVoltageSource::RailNameConvention: return "rail_name_convention";
    }
    return "unknown";
}

const char* infer_pad_current_role_name(InferPadCurrentRole role) {
    switch (role) {
        case InferPadCurrentRole::Unknown: return "unknown";
        case InferPadCurrentRole::Source: return "source";
        case InferPadCurrentRole::Sink: return "sink";
        case InferPadCurrentRole::SeriesPassThrough: return "series_pass_through";
        case InferPadCurrentRole::GroundReturn: return "ground_return";
        case InferPadCurrentRole::SignalPassive: return "signal_passive";
    }
    return "unknown";
}

const char* infer_confidence_kind_name(InferConfidenceKind kind) {
    switch (kind) {
        case InferConfidenceKind::Unknown: return "unknown";
        case InferConfidenceKind::UpperBound: return "upper_bound";
        case InferConfidenceKind::Estimate: return "estimate";
        case InferConfidenceKind::UserOverride: return "user_override";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// InferCircuitBoard & CurrentInferReport helpers
// ---------------------------------------------------------------------------

const InferCircuitPart* InferCircuitBoard::find_part(std::string_view ref) const {
    for (const auto& p : parts) {
        if (p.ref == ref) return &p;
    }
    return nullptr;
}

const InferCircuitNet* InferCircuitBoard::find_net(std::string_view net_name) const {
    for (const auto& n : nets) {
        if (n.name == net_name) return &n;
    }
    return nullptr;
}

const InferCircuitPin* InferCircuitBoard::find_pin(std::string_view part_ref, std::string_view pad_number) const {
    const InferCircuitPart* part = find_part(part_ref);
    if (!part) return nullptr;
    for (const auto& pin : part->pins) {
        if (pin.pad_number == pad_number) return &pin;
    }
    return nullptr;
}

const RailVoltageEstimate* CurrentInferReport::find_voltage(std::string_view net_name) const {
    for (const auto& v : voltages) {
        if (v.net_name == net_name) return &v;
    }
    return nullptr;
}

const PartPowerEstimate* CurrentInferReport::find_part_power(std::string_view part_ref) const {
    for (const auto& p : part_powers) {
        if (p.part_ref == part_ref) return &p;
    }
    return nullptr;
}

std::vector<const BranchCurrentEstimate*> CurrentInferReport::branches_on_net(std::string_view net_name) const {
    std::vector<const BranchCurrentEstimate*> out;
    for (const auto& b : branches) {
        if (b.net_name == net_name) out.push_back(&b);
    }
    return out;
}

const BranchCurrentEstimate* CurrentInferReport::find_branch(
    std::string_view net_name,
    std::string_view ref_a, std::string_view pin_a,
    std::string_view ref_b, std::string_view pin_b) const {
    for (const auto& b : branches) {
        if (edge_matches(b, net_name, ref_a, pin_a, ref_b, pin_b)) return &b;
    }
    return nullptr;
}

std::vector<NetCurrentSpec> CurrentInferReport::to_net_current_specs(
    double temp_rise_c, double ambient_temp_c) const {
    std::vector<NetCurrentSpec> out;
    for (const auto& br : branches) {
        if (br.confidence == InferConfidenceKind::Unknown || !br.max_a || !is_finite_pos(*br.max_a)) {
            continue;
        }
        NetCurrentSpec spec;
        spec.net = br.net_name;
        spec.current_a = *br.max_a;
        spec.temp_rise_c = temp_rise_c;
        spec.ambient_temp_c = ambient_temp_c;
        spec.from_pin = pad_key_str(br.from_ref, br.from_pin);
        spec.to_pin = pad_key_str(br.to_ref, br.to_pin);
        out.push_back(std::move(spec));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Passive value & voltage parsers
// ---------------------------------------------------------------------------

std::optional<double> parse_resistance_ohm(std::string_view text) {
    std::string norm = trim(normalize_unit_utf8(text));
    if (norm.empty()) return std::nullopt;

    // Extract first token, plus optional second token if it is "ohm"/"ohms".
    std::size_t sp = 0;
    while (sp < norm.size() && !std::isspace(static_cast<unsigned char>(norm[sp])) && norm[sp] != ',') {
        ++sp;
    }
    std::string tok = norm.substr(0, sp);
    std::string rest = trim(std::string_view(norm).substr(sp));
    if (!rest.empty() && rest[0] == ',') rest = trim(std::string_view(rest).substr(1));
    std::string tok2;
    {
        std::size_t sp2 = 0;
        while (sp2 < rest.size() && !std::isspace(static_cast<unsigned char>(rest[sp2])) && rest[sp2] != ',') {
            ++sp2;
        }
        tok2 = to_lower(std::string_view(rest).substr(0, sp2));
    }
    if (tok2 == "ohm" || tok2 == "ohms" || tok2 == "mohm" || tok2 == "kohm") {
        tok += rest.substr(0, tok2.size());
    }
    if (tok.empty()) return std::nullopt;

    // Check engineering infix notation: <digits><R|r|k|K|M><digits> (e.g. 4R7, 0R05, 4k7, 2M2).
    {
        std::size_t sep = std::string::npos;
        for (std::size_t i = 0; i < tok.size(); ++i) {
            char ch = tok[i];
            if (ch == 'R' || ch == 'r' || ch == 'k' || ch == 'K' || ch == 'M') {
                sep = i;
                break;
            }
        }
        if (sep != std::string::npos && sep > 0 && sep + 1 < tok.size()) {
            bool left_digits = true;
            for (std::size_t i = 0; i < sep; ++i) {
                left_digits = left_digits && (std::isdigit(static_cast<unsigned char>(tok[i])) != 0);
            }
            bool right_digits = true;
            for (std::size_t i = sep + 1; i < tok.size(); ++i) {
                right_digits = right_digits && (std::isdigit(static_cast<unsigned char>(tok[i])) != 0);
            }
            if (left_digits && right_digits) {
                std::string combined = tok.substr(0, sep) + "." + tok.substr(sep + 1);
                auto base = parse_plain_double(combined);
                if (!base.has_value() || !is_finite_pos(*base)) return std::nullopt;
                char s = tok[sep];
                double mul = 1.0;
                if (s == 'k' || s == 'K') mul = 1e3;
                else if (s == 'M') mul = 1e6;
                return *base * mul;
            }
        }
    }

    // Standard decimal prefix + optional resistance unit.
    std::size_t num_end = 0;
    bool seen_digit = false;
    bool seen_dot = false;
    while (num_end < tok.size()) {
        char ch = tok[num_end];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            seen_digit = true;
            ++num_end;
        } else if (ch == '.' && !seen_dot) {
            seen_dot = true;
            ++num_end;
        } else {
            break;
        }
    }
    if (!seen_digit) return std::nullopt;
    auto base = parse_plain_double(std::string_view(tok).substr(0, num_end));
    if (!base.has_value() || !is_finite_pos(*base)) return std::nullopt;

    std::string unit = tok.substr(num_end);
    std::string ulow = to_lower(unit);
    double mul = 0.0;
    if (unit.empty() || ulow == "r" || ulow == "ohm" || ulow == "ohms") {
        mul = 1.0;
    } else if (unit == "M" || unit == "MR" || unit == "MOhm" || unit == "MOHM" ||
               ulow == "meg" || ulow == "megohm" || ulow == "megohms") {
        mul = 1e6;
    } else if (ulow == "mr" || ulow == "mohm" || ulow == "mohms") {
        mul = 1e-3;
    } else if (ulow == "ur" || ulow == "uohm" || ulow == "uohms") {
        mul = 1e-6;
    } else if (ulow == "k" || ulow == "kr" || ulow == "kohm" || ulow == "kohms") {
        mul = 1e3;
    } else if (ulow == "g" || ulow == "gohm" || ulow == "gohms") {
        mul = 1e9;
    } else {
        return std::nullopt;
    }
    return *base * mul;
}

std::optional<double> parse_inductance_h(std::string_view text) {
    std::string norm = trim(normalize_unit_utf8(text));
    if (norm.empty()) return std::nullopt;
    std::size_t sp = 0;
    while (sp < norm.size() && !std::isspace(static_cast<unsigned char>(norm[sp])) && norm[sp] != ',') {
        ++sp;
    }
    std::string tok = norm.substr(0, sp);
    std::size_t num_end = 0;
    bool seen_digit = false;
    bool seen_dot = false;
    while (num_end < tok.size()) {
        char ch = tok[num_end];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            seen_digit = true;
            ++num_end;
        } else if (ch == '.' && !seen_dot) {
            seen_dot = true;
            ++num_end;
        } else {
            break;
        }
    }
    if (!seen_digit || num_end == tok.size()) return std::nullopt;
    auto base = parse_plain_double(std::string_view(tok).substr(0, num_end));
    if (!base.has_value() || !is_finite_pos(*base)) return std::nullopt;

    std::string ulow = to_lower(std::string_view(tok).substr(num_end));
    double mul = 0.0;
    if (ulow == "ph") mul = 1e-12;
    else if (ulow == "nh") mul = 1e-9;
    else if (ulow == "uh") mul = 1e-6;
    else if (ulow == "mh") mul = 1e-3;
    else if (ulow == "h") mul = 1.0;
    else return std::nullopt;
    return *base * mul;
}

std::optional<double> parse_capacitance_f(std::string_view text) {
    std::string norm = trim(normalize_unit_utf8(text));
    if (norm.empty()) return std::nullopt;
    std::size_t sp = 0;
    while (sp < norm.size() && !std::isspace(static_cast<unsigned char>(norm[sp])) && norm[sp] != ',') {
        ++sp;
    }
    std::string tok = norm.substr(0, sp);
    std::size_t num_end = 0;
    bool seen_digit = false;
    bool seen_dot = false;
    while (num_end < tok.size()) {
        char ch = tok[num_end];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            seen_digit = true;
            ++num_end;
        } else if (ch == '.' && !seen_dot) {
            seen_dot = true;
            ++num_end;
        } else {
            break;
        }
    }
    if (!seen_digit || num_end == tok.size()) return std::nullopt;
    auto base = parse_plain_double(std::string_view(tok).substr(0, num_end));
    if (!base.has_value() || !is_finite_pos(*base)) return std::nullopt;

    std::string ulow = to_lower(std::string_view(tok).substr(num_end));
    double mul = 0.0;
    if (ulow == "pf") mul = 1e-12;
    else if (ulow == "nf") mul = 1e-9;
    else if (ulow == "uf") mul = 1e-6;
    else if (ulow == "mf") mul = 1e-3;
    else if (ulow == "f") mul = 1.0;
    else return std::nullopt;
    return *base * mul;
}

std::optional<double> parse_fixed_regulator_voltage_v(std::string_view value_text) {
    std::string up = to_upper(trim(value_text));
    if (up.empty()) return std::nullopt;
    if (up.find("ADJ") != std::string::npos) return std::nullopt;

    // Classic 78xx / 79xx linear regulator families.
    for (std::size_t i = 0; i + 4 <= up.size(); ++i) {
        if ((up[i] == '7' && (up[i + 1] == '8' || up[i + 1] == '9')) &&
            std::isdigit(static_cast<unsigned char>(up[i + 2])) &&
            std::isdigit(static_cast<unsigned char>(up[i + 3]))) {
            // Avoid matching inside a longer number like 178050.
            bool left_ok = (i == 0 || !std::isdigit(static_cast<unsigned char>(up[i - 1])));
            bool right_ok = (i + 4 == up.size() || !std::isdigit(static_cast<unsigned char>(up[i + 4])));
            if (left_ok && right_ok) {
                int code = (up[i + 2] - '0') * 10 + (up[i + 3] - '0');
                double sign = (up[i + 1] == '9') ? -1.0 : 1.0;
                if (code == 33) return sign * 3.3;
                if (code == 5 || code == 6 || code == 8 || code == 9 ||
                    code == 10 || code == 12 || code == 15 || code == 18 || code == 24) {
                    return sign * static_cast<double>(code);
                }
            }
        }
    }

    // Fixed hyphenated voltage suffix on regulator part names:
    // e.g. "AMS1117-3.3", "TPS7A05-1.8", "AP2112K-3.3", "MIC5219-3.3YM5", "LM1117-5.0".
    std::size_t dash = up.find('-');
    if (dash != std::string::npos && dash >= 3 && dash + 1 < up.size()) {
        std::string_view prefix = std::string_view(up).substr(0, dash);
        std::string_view suffix = std::string_view(up).substr(dash + 1);
        bool prefix_has_alpha = false;
        bool prefix_has_digit = false;
        for (char ch : prefix) {
            if (std::isalpha(static_cast<unsigned char>(ch))) prefix_has_alpha = true;
            if (std::isdigit(static_cast<unsigned char>(ch))) prefix_has_digit = true;
        }
        if (prefix_has_alpha && prefix_has_digit) {
            // Check decimal voltage suffix (e.g. "3.3", "1.8", "5.0", "3.3YM5").
            std::size_t n = 0;
            bool seen_dot = false;
            bool seen_digit = false;
            while (n < suffix.size()) {
                char ch = suffix[n];
                if (std::isdigit(static_cast<unsigned char>(ch))) {
                    seen_digit = true;
                    ++n;
                } else if (ch == '.' && !seen_dot) {
                    seen_dot = true;
                    ++n;
                } else {
                    break;
                }
            }
            if (seen_digit && seen_dot) {
                auto v = parse_plain_double(suffix.substr(0, n));
                if (v.has_value() && *v >= 0.8 && *v <= 24.0) {
                    return *v;
                }
            }
            // Check 3V3 / 1V8 style suffix (e.g. "LM1117-3V3").
            auto v_tok = parse_voltage_from_token(suffix, false);
            if (v_tok.has_value() && *v_tok >= 0.8 && *v_tok <= 24.0) {
                return *v_tok;
            }
        }
    }

    // Compact 1117S33 / 1117-33 style codes.
    auto pos1117 = up.find("1117");
    if (pos1117 != std::string::npos) {
        std::string_view tail = std::string_view(up).substr(pos1117 + 4);
        if (tail.find("33") != std::string_view::npos) return 3.3;
        if (tail.find("50") != std::string_view::npos) return 5.0;
        if (tail.find("25") != std::string_view::npos) return 2.5;
        if (tail.find("18") != std::string_view::npos) return 1.8;
        if (tail.find("15") != std::string_view::npos) return 1.5;
        if (tail.find("12") != std::string_view::npos) return 1.2;
    }

    return std::nullopt;
}

RailVoltageEstimate parse_rail_name_voltage(std::string_view net_name) {
    RailVoltageEstimate est;
    est.net_name = std::string(net_name);
    est.source = InferVoltageSource::Unknown;

    std::string trimmed = trim(net_name);
    if (trimmed.empty()) {
        est.derivation = "empty net name";
        return est;
    }

    // Strip KiCad hierarchical sheet prefix ("/Power/+3V3" -> "+3V3").
    std::string leaf = trimmed;
    std::size_t slash = leaf.rfind('/');
    if (slash != std::string::npos) {
        leaf = leaf.substr(slash + 1);
    }
    if (leaf.empty()) {
        est.derivation = "unrecognized rail name";
        return est;
    }

    // Reject KiCad auto-generated / unconnected nets.
    if (leaf.rfind("Net-(", 0) == 0 || leaf.rfind("unconnected-(", 0) == 0 ||
        to_upper(leaf) == "NC") {
        est.derivation = "auto-generated or unconnected net";
        return est;
    }

    std::string up = to_upper(leaf);

    // Split into underscore/space/hyphen-delimited tokens while preserving '.' inside decimal voltages
    // and preserving leading '+' / '-' signs on tokens.
    struct Tok {
        std::string text;
        bool had_leading_minus = false;
    };
    std::vector<Tok> tokens;
    std::size_t i = 0;
    while (i < up.size()) {
        while (i < up.size() && (up[i] == '_' || up[i] == ' ' || up[i] == '/')) ++i;
        if (i >= up.size()) break;
        bool leading_minus = false;
        if (up[i] == '-') {
            leading_minus = true;
            ++i;
        } else if (up[i] == '+') {
            ++i;
        }
        std::size_t start = i;
        while (i < up.size() && up[i] != '_' && up[i] != ' ' && up[i] != '/' && up[i] != '-' && up[i] != '+') {
            ++i;
        }
        if (i > start) {
            tokens.push_back({up.substr(start, i - start), leading_minus});
        }
    }

    if (tokens.empty()) {
        est.derivation = "unrecognized rail name";
        return est;
    }

    // Strictly reject any net containing a signal-role token (e.g. 5V_EN, 3V3_PG, VBUS_SENSE, 12V_FAULT).
    for (const auto& t : tokens) {
        if (is_signal_token(t.text)) {
            est.derivation = "rejected as signal net (token '" + t.text + "')";
            return est;
        }
    }

    // Check ground rail tokens first.
    for (const auto& t : tokens) {
        if (is_ground_token(t.text)) {
            est.source = InferVoltageSource::RailNameConvention;
            est.is_ground = true;
            est.voltage_v = 0.0;
            est.uncertainty_v = 0.0;
            est.derivation = "rail name convention: ground reference (" + std::string(net_name) + " = 0 V)";
            return est;
        }
    }

    // Try explicit numeric voltage tokens.
    for (const auto& t : tokens) {
        auto v = parse_voltage_from_token(t.text, t.had_leading_minus);
        if (v.has_value()) {
            est.source = InferVoltageSource::RailNameConvention;
            est.is_ground = false;
            est.voltage_v = *v;
            est.uncertainty_v = 0.05 * std::abs(*v);
            est.derivation = "rail name convention: '" + std::string(net_name) + "' -> " + fmt_num(*v) + " V (+/- 5% nominal)";
            return est;
        }
    }

    // Special standard rail convention: USB VBUS (nominal 5.0 V).
    for (const auto& t : tokens) {
        if (t.text == "VBUS") {
            est.source = InferVoltageSource::RailNameConvention;
            est.is_ground = false;
            est.voltage_v = 5.0;
            est.uncertainty_v = 0.25;
            est.derivation = "rail name convention: USB VBUS nominal 5 V (+/- 5% nominal)";
            return est;
        }
    }

    est.derivation = "rail name does not match any known voltage convention";
    return est;
}

// ---------------------------------------------------------------------------
// Read-only KiCadPcb adapter
// ---------------------------------------------------------------------------

InferCircuitBoard build_infer_circuit_from_kicad_pcb(const KiCadPcb& pcb) {
    InferCircuitBoard board;
    board.name = pcb.generator.empty() ? "kicad_pcb" : pcb.generator;

    // Collect nets deterministically sorted by name.
    std::map<std::string, std::set<PinKey>> net_pins;
    for (const auto& kn : pcb.nets) {
        if (!kn.name.empty()) {
            net_pins[kn.name];
        }
    }

    std::vector<std::size_t> fp_order(pcb.footprints.size());
    for (std::size_t i = 0; i < fp_order.size(); ++i) fp_order[i] = i;
    std::stable_sort(fp_order.begin(), fp_order.end(), [&](std::size_t a, std::size_t b) {
        if (pcb.footprints[a].reference != pcb.footprints[b].reference) {
            return pcb.footprints[a].reference < pcb.footprints[b].reference;
        }
        return pcb.footprints[a].uuid < pcb.footprints[b].uuid;
    });

    std::vector<InferCircuitPart> parts;
    parts.reserve(pcb.footprints.size());

    for (std::size_t fi : fp_order) {
        const auto& fp = pcb.footprints[fi];
        InferCircuitPart part;
        part.ref = fp.reference;
        part.footprint_power = read_footprint_power(pcb, fp);
        part.value = fp.value;
        part.library_id = fp.library_id;
        part.kind = classify_part_kind(part);

        // Extract passive values only (never synthesize missing active ratings).
        if (part.kind == InferPartKind::Resistor) {
            part.ratings.resistance_ohm = parse_resistance_ohm(fp.value);
        } else if (part.kind == InferPartKind::Inductor) {
            part.ratings.inductance_h = parse_inductance_h(fp.value);
        } else if (part.kind == InferPartKind::Capacitor) {
            part.ratings.capacitance_f = parse_capacitance_f(fp.value);
        } else if (part.kind == InferPartKind::Fuse) {
            part.ratings.i_rating_a = parse_current_token_a(fp.value);
        } else if (part.kind == InferPartKind::LinearRegulator) {
            part.ratings.v_out_nominal_v = parse_fixed_regulator_voltage_v(fp.value);
        }

        // Deduplicate repeated pad numbers deterministically (keep first pad position if repeated).
        std::set<std::string> seen_pads;
        for (const auto& kpad : fp.pads) {
            if (kpad.pad_number.empty()) continue;
            if (!seen_pads.insert(kpad.pad_number).second) continue;

            InferCircuitPin pin;
            pin.part_ref = fp.reference;
            pin.pad_number = kpad.pad_number;
            pin.net_name = kpad.net_name;
            pin.pin_name = kpad.pin_function;
            pin.pin_type = kpad.pin_type;
            pin.position_um = kpad.position_um;
            pin.role = classify_pin_role(pin, part.kind);
            if (!pin.net_name.empty()) {
                net_pins[pin.net_name].insert({pin.part_ref, pin.pad_number});
            }
            part.pins.push_back(std::move(pin));
        }

        std::sort(part.pins.begin(), part.pins.end(),
                  [](const InferCircuitPin& a, const InferCircuitPin& b) {
                      return a.pad_number < b.pad_number;
                  });
        parts.push_back(std::move(part));
    }

    std::stable_sort(parts.begin(), parts.end(),
                     [](const InferCircuitPart& a, const InferCircuitPart& b) {
                         return a.ref < b.ref;
                     });
    board.parts = std::move(parts);

    for (const auto& [net_name, pin_set] : net_pins) {
        InferCircuitNet net;
        net.name = net_name;
        net.pins.assign(pin_set.begin(), pin_set.end());
        board.nets.push_back(std::move(net));
    }

    return board;
}

// ---------------------------------------------------------------------------
// Core circuit current & power inference engine
// ---------------------------------------------------------------------------

namespace {

struct NormBoard {
    std::string name;
    std::vector<InferCircuitPart> parts;  // sorted by ref
    std::vector<InferCircuitNet> nets;    // sorted by name
    std::map<std::string, int> part_idx;
    std::map<std::string, int> net_idx;
    std::map<PinKey, std::pair<int, int>> pin_loc;  // (part_i, pin_i)
};

NormBoard normalize_board(const InferCircuitBoard& input) {
    NormBoard nb;
    nb.name = input.name;
    nb.parts = input.parts;
    std::stable_sort(nb.parts.begin(), nb.parts.end(),
                     [](const InferCircuitPart& a, const InferCircuitPart& b) {
                         return a.ref < b.ref;
                     });

    std::map<std::string, std::set<PinKey>> net_pins;
    std::map<std::string, std::vector<InferNetTreeEdge>> explicit_trees;
    for (const auto& n : input.nets) {
        net_pins[n.name];
        for (const auto& pk : n.pins) net_pins[n.name].insert(pk);
        if (!n.explicit_tree.empty()) {
            explicit_trees[n.name] = n.explicit_tree;
        }
    }

    for (int pi = 0; pi < static_cast<int>(nb.parts.size()); ++pi) {
        auto& part = nb.parts[static_cast<std::size_t>(pi)];
        nb.part_idx[part.ref] = pi;
        part.kind = classify_part_kind(part);

        // Fill passive values from value text only when unset.
        if (part.kind == InferPartKind::Resistor && !part.ratings.resistance_ohm.has_value()) {
            part.ratings.resistance_ohm = parse_resistance_ohm(part.value);
        } else if (part.kind == InferPartKind::Inductor && !part.ratings.inductance_h.has_value()) {
            part.ratings.inductance_h = parse_inductance_h(part.value);
        } else if (part.kind == InferPartKind::Capacitor && !part.ratings.capacitance_f.has_value()) {
            part.ratings.capacitance_f = parse_capacitance_f(part.value);
        } else if (part.kind == InferPartKind::Fuse && !part.ratings.i_rating_a.has_value() && !part.ratings.i_max_a.has_value()) {
            part.ratings.i_rating_a = parse_current_token_a(part.value);
        } else if ((part.kind == InferPartKind::LinearRegulator || part.kind == InferPartKind::SwitchingRegulator) &&
                   !part.ratings.v_out_nominal_v.has_value() && !part.ratings.v_ref_v.has_value()) {
            part.ratings.v_out_nominal_v = parse_fixed_regulator_voltage_v(part.value);
        }

        std::sort(part.pins.begin(), part.pins.end(),
                  [](const InferCircuitPin& a, const InferCircuitPin& b) {
                      return a.pad_number < b.pad_number;
                  });
        for (int ki = 0; ki < static_cast<int>(part.pins.size()); ++ki) {
            auto& pin = part.pins[static_cast<std::size_t>(ki)];
            if (pin.part_ref.empty()) pin.part_ref = part.ref;
            pin.role = classify_pin_role(pin, part.kind);
            nb.pin_loc[{pin.part_ref, pin.pad_number}] = {pi, ki};
            if (!pin.net_name.empty()) {
                net_pins[pin.net_name].insert({pin.part_ref, pin.pad_number});
            }
        }
    }

    for (const auto& [nname, pset] : net_pins) {
        if (nname.empty()) continue;
        InferCircuitNet net;
        net.name = nname;
        net.pins.assign(pset.begin(), pset.end());
        auto it = explicit_trees.find(nname);
        if (it != explicit_trees.end()) net.explicit_tree = it->second;
        nb.net_idx[nname] = static_cast<int>(nb.nets.size());
        nb.nets.push_back(std::move(net));
    }

    return nb;
}

struct RegulatorInfo {
    int part_i = -1;
    bool is_switching = false;
    int vin_net = -1;
    int vin_pin = -1;
    int vout_net = -1;
    int vout_pin = -1;       // on reg (linear) or on inductor (buck)
    int vout_part_i = -1;    // reg (linear) or inductor (buck)
    int sw_net = -1;
    int sw_pin = -1;
    int inductor_part_i = -1;
    int inductor_sw_pin = -1;
    int inductor_out_pin = -1;
    int fb_net = -1;
    int gnd_net = -1;
    int gnd_pin = -1;
    int r_top_part_i = -1;
    int r_bot_part_i = -1;
    double i_out_max_a = 0.0;
    std::optional<double> i_out_typ_a;
    double i_in_max_a = 0.0;
    std::optional<double> i_in_typ_a;
    bool has_out_current = false;
};

struct SeriesBridge {
    int part_i = -1;
    int pin_a = -1;
    int pin_b = -1;
    int net_a = -1;
    int net_b = -1;
    std::optional<CurrentLimiterRef> limiter;
    double v_drop_v = 0.0;
    bool oriented = false;
    int up_net = -1;
    int up_pin = -1;
    int down_net = -1;
    int down_pin = -1;
    double eff_current_max_a = 0.0;
    std::optional<double> eff_current_typ_a;
    bool has_current = false;
};

struct LedChain {
    int rail_net = -1;
    int mid_net = -1;
    int gnd_net = -1;
    int r_part_i = -1;
    int r_rail_pin = -1;
    int r_mid_pin = -1;
    int led_part_i = -1;
    int led_mid_pin = -1;
    int led_gnd_pin = -1;
    bool led_first = false;  // true if rail -> LED -> mid -> R -> GND
    double i_calc_a = 0.0;
    double i_eff_a = 0.0;
    double r_ohm = 0.0;
    double v_f_v = 0.0;
};

struct ResistiveLoad {
    int part_i = -1;
    int rail_net = -1;
    int rail_pin = -1;
    int other_net = -1;
    int other_pin = -1;
    bool is_pullup = false;
    bool is_divider = false;
    int divider_rbot_part_i = -1;
    double r_total_ohm = 0.0;
    double i_calc_a = 0.0;
    double i_eff_a = 0.0;
};

struct SinkContrib {
    PinKey pin;
    double max_a = 0.0;
    std::optional<double> typ_a;
    std::optional<CurrentLimiterRef> limiter;
    std::string derivation;
    std::vector<std::string> assumptions;
    int part_i = -1;
    int reg_idx = -1;
    int bridge_idx = -1;
    int led_idx = -1;
    int rload_idx = -1;
};

struct GndPinReturn {
    PinKey pin;
    int source_rail_net = -1;   // originating positive rail (for rail-cap grouping)
    double inject_a = 0.0;      // >0: load injects return current into GND
    double absorb_a = 0.0;      // >0: source/switcher GND absorbs return current from GND
    bool is_primary_return = false;
    std::string derivation;
};

// Find a 2-pin part's two distinct pin indices.
bool get_two_pins(const InferCircuitPart& part, int& p0, int& p1) {
    if (part.pins.size() != 2) return false;
    p0 = 0;
    p1 = 1;
    return true;
}

// Find MOSFET Drain and Source pin indices.
bool get_mosfet_ds_pins(const InferCircuitPart& part, int& d_pin, int& s_pin) {
    d_pin = -1;
    s_pin = -1;
    for (int i = 0; i < static_cast<int>(part.pins.size()); ++i) {
        if (part.pins[static_cast<std::size_t>(i)].role == InferPinRole::Drain) d_pin = i;
        if (part.pins[static_cast<std::size_t>(i)].role == InferPinRole::Source) s_pin = i;
    }
    return d_pin >= 0 && s_pin >= 0;
}

// Build a deterministic Prim MST over `net.pins` rooted at `root_idx`.
std::vector<std::pair<int, int>> build_prim_mst(
    const NormBoard& nb, const InferCircuitNet& net, int root_idx) {
    const int n = static_cast<int>(net.pins.size());
    std::vector<std::pair<int, int>> edges;
    if (n <= 1) return edges;

    std::vector<Vec2> pos(static_cast<std::size_t>(n), Vec2{0.0, 0.0});
    for (int i = 0; i < n; ++i) {
        auto it = nb.pin_loc.find(net.pins[static_cast<std::size_t>(i)]);
        if (it != nb.pin_loc.end()) {
            const auto& [pi, ki] = it->second;
            pos[static_cast<std::size_t>(i)] =
                nb.parts[static_cast<std::size_t>(pi)].pins[static_cast<std::size_t>(ki)].position_um;
        }
    }

    std::vector<bool> in_tree(static_cast<std::size_t>(n), false);
    std::vector<double> best_d2(static_cast<std::size_t>(n), std::numeric_limits<double>::infinity());
    std::vector<int> best_parent(static_cast<std::size_t>(n), -1);

    int start = (root_idx >= 0 && root_idx < n) ? root_idx : 0;
    in_tree[static_cast<std::size_t>(start)] = true;
    for (int j = 0; j < n; ++j) {
        if (j == start) continue;
        Vec2 d = pos[static_cast<std::size_t>(j)] - pos[static_cast<std::size_t>(start)];
        best_d2[static_cast<std::size_t>(j)] = d.x * d.x + d.y * d.y;
        best_parent[static_cast<std::size_t>(j)] = start;
    }

    for (int step = 1; step < n; ++step) {
        int pick = -1;
        for (int j = 0; j < n; ++j) {
            if (in_tree[static_cast<std::size_t>(j)]) continue;
            if (pick < 0) {
                pick = j;
                continue;
            }
            double dj = best_d2[static_cast<std::size_t>(j)];
            double dp = best_d2[static_cast<std::size_t>(pick)];
            if (dj + 1e-9 < dp) {
                pick = j;
            } else if (std::abs(dj - dp) <= 1e-9) {
                int pj = best_parent[static_cast<std::size_t>(j)];
                int pp = best_parent[static_cast<std::size_t>(pick)];
                if (pj < pp || (pj == pp && j < pick)) {
                    pick = j;
                }
            }
        }
        if (pick < 0) break;
        in_tree[static_cast<std::size_t>(pick)] = true;
        edges.emplace_back(best_parent[static_cast<std::size_t>(pick)], pick);

        for (int j = 0; j < n; ++j) {
            if (in_tree[static_cast<std::size_t>(j)]) continue;
            Vec2 d = pos[static_cast<std::size_t>(j)] - pos[static_cast<std::size_t>(pick)];
            double d2 = d.x * d.x + d.y * d.y;
            if (d2 + 1e-9 < best_d2[static_cast<std::size_t>(j)] ||
                (std::abs(d2 - best_d2[static_cast<std::size_t>(j)]) <= 1e-9 &&
                 pick < best_parent[static_cast<std::size_t>(j)])) {
                best_d2[static_cast<std::size_t>(j)] = d2;
                best_parent[static_cast<std::size_t>(j)] = pick;
            }
        }
    }
    return edges;
}

// Validate explicit tree edges and orient them from `root_idx`. Returns empty if invalid/incomplete.
bool build_explicit_tree_adj(
    const InferCircuitNet& net,
    const std::vector<InferNetTreeEdge>& raw_edges,
    std::vector<std::vector<int>>& adj) {
    const int n = static_cast<int>(net.pins.size());
    adj.assign(static_cast<std::size_t>(n), {});
    if (n <= 1) return false;

    std::map<PinKey, int> idx_map;
    for (int i = 0; i < n; ++i) idx_map[net.pins[static_cast<std::size_t>(i)]] = i;

    std::set<std::pair<int, int>> seen;
    int added = 0;
    for (const auto& e : raw_edges) {
        if (!e.net_name.empty() && e.net_name != net.name) continue;
        auto it1 = idx_map.find({e.from_ref, e.from_pin});
        auto it2 = idx_map.find({e.to_ref, e.to_pin});
        if (it1 == idx_map.end() || it2 == idx_map.end() || it1->second == it2->second) continue;
        int u = it1->second;
        int v = it2->second;
        auto pair_key = (u < v) ? std::make_pair(u, v) : std::make_pair(v, u);
        if (!seen.insert(pair_key).second) continue;
        adj[static_cast<std::size_t>(u)].push_back(v);
        adj[static_cast<std::size_t>(v)].push_back(u);
        ++added;
    }

    if (added != n - 1) return false;

    // Verify full connectivity (valid spanning tree).
    std::vector<bool> vis(static_cast<std::size_t>(n), false);
    std::queue<int> q;
    q.push(0);
    vis[0] = true;
    int reached = 0;
    while (!q.empty()) {
        int u = q.front();
        q.pop();
        ++reached;
        for (int v : adj[static_cast<std::size_t>(u)]) {
            if (!vis[static_cast<std::size_t>(v)]) {
                vis[static_cast<std::size_t>(v)] = true;
                q.push(v);
            }
        }
    }
    return reached == n;
}

}  // namespace

CurrentInferReport infer_circuit_currents(
    const InferCircuitBoard& board,
    const CurrentInferOptions& opt) {
    CurrentInferReport report;
    report.board_name = board.name;

    NormBoard nb = normalize_board(board);
    const int num_nets = static_cast<int>(nb.nets.size());
    const int num_parts = static_cast<int>(nb.parts.size());

    // -----------------------------------------------------------------------
    // Stage 1: Rail voltage inference (4 strict priorities + propagation)
    // -----------------------------------------------------------------------
    std::vector<RailVoltageEstimate> voltages(static_cast<std::size_t>(num_nets));
    for (int ni = 0; ni < num_nets; ++ni) {
        voltages[static_cast<std::size_t>(ni)].net_name = nb.nets[static_cast<std::size_t>(ni)].name;
        voltages[static_cast<std::size_t>(ni)].source = InferVoltageSource::Unknown;
        voltages[static_cast<std::size_t>(ni)].derivation = "voltage unknown (no override, divider, regulator, or rail-name convention)";
    }

    // Priority 1: User-supplied voltage overrides.
    for (const auto& ov : opt.voltage_overrides) {
        auto it = nb.net_idx.find(ov.net_name);
        if (it == nb.net_idx.end()) continue;
        if (!std::isfinite(ov.voltage_v)) continue;
        auto& v = voltages[static_cast<std::size_t>(it->second)];
        v.source = InferVoltageSource::UserSupplied;
        v.voltage_v = ov.voltage_v;
        v.uncertainty_v = is_finite_nonneg(ov.uncertainty_v) ? ov.uncertainty_v : 0.0;
        v.is_ground = (std::abs(ov.voltage_v) < 1e-12);
        v.derivation = "user override: " + fmt_num(ov.voltage_v) + " V" +
                       (ov.note.empty() ? "" : (" (" + ov.note + ")"));
    }

    // Identify ground nets early so feedback dividers can locate R_bot -> GND.
    for (int ni = 0; ni < num_nets; ++ni) {
        auto& v = voltages[static_cast<std::size_t>(ni)];
        if (v.source != InferVoltageSource::Unknown) continue;
        RailVoltageEstimate parsed = parse_rail_name_voltage(nb.nets[static_cast<std::size_t>(ni)].name);
        if (parsed.is_ground) {
            v = std::move(parsed);
        }
    }

    // Discover regulators and their pin connections (including buck SW -> Inductor -> VOUT).
    std::vector<RegulatorInfo> regulators;
    std::set<int> buck_inductor_parts;
    std::set<int> divider_resistor_parts;

    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind != InferPartKind::LinearRegulator && part.kind != InferPartKind::SwitchingRegulator) {
            continue;
        }
        RegulatorInfo reg;
        reg.part_i = pi;
        reg.is_switching = (part.kind == InferPartKind::SwitchingRegulator);
        for (int ki = 0; ki < static_cast<int>(part.pins.size()); ++ki) {
            const auto& pin = part.pins[static_cast<std::size_t>(ki)];
            auto nit = nb.net_idx.find(pin.net_name);
            int nidx = (nit != nb.net_idx.end()) ? nit->second : -1;
            if (pin.role == InferPinRole::PowerIn && reg.vin_net < 0) {
                reg.vin_net = nidx;
                reg.vin_pin = ki;
            } else if (pin.role == InferPinRole::PowerOut && reg.vout_net < 0) {
                reg.vout_net = nidx;
                reg.vout_pin = ki;
                reg.vout_part_i = pi;
            } else if (pin.role == InferPinRole::SwitchNode && reg.sw_net < 0) {
                reg.sw_net = nidx;
                reg.sw_pin = ki;
            } else if (pin.role == InferPinRole::Feedback && reg.fb_net < 0) {
                reg.fb_net = nidx;
            } else if (pin.role == InferPinRole::Ground && reg.gnd_net < 0) {
                reg.gnd_net = nidx;
                reg.gnd_pin = ki;
            }
        }

        // For switching regulators, trace SW -> Inductor -> VOUT.
        if (reg.is_switching && reg.sw_net >= 0 && reg.vout_net < 0) {
            for (int li = 0; li < num_parts; ++li) {
                const auto& lpart = nb.parts[static_cast<std::size_t>(li)];
                if (lpart.kind != InferPartKind::Inductor) continue;
                int p0 = -1, p1 = -1;
                if (!get_two_pins(lpart, p0, p1)) continue;
                auto it0 = nb.net_idx.find(lpart.pins[static_cast<std::size_t>(p0)].net_name);
                auto it1 = nb.net_idx.find(lpart.pins[static_cast<std::size_t>(p1)].net_name);
                int n0 = (it0 != nb.net_idx.end()) ? it0->second : -1;
                int n1 = (it1 != nb.net_idx.end()) ? it1->second : -1;
                if (n0 == reg.sw_net && n1 >= 0 && n1 != reg.sw_net) {
                    reg.inductor_part_i = li;
                    reg.inductor_sw_pin = p0;
                    reg.inductor_out_pin = p1;
                    reg.vout_net = n1;
                    reg.vout_part_i = li;
                    reg.vout_pin = p1;
                    buck_inductor_parts.insert(li);
                    break;
                } else if (n1 == reg.sw_net && n0 >= 0 && n0 != reg.sw_net) {
                    reg.inductor_part_i = li;
                    reg.inductor_sw_pin = p1;
                    reg.inductor_out_pin = p0;
                    reg.vout_net = n0;
                    reg.vout_part_i = li;
                    reg.vout_pin = p0;
                    buck_inductor_parts.insert(li);
                    break;
                }
            }
        }

        // Priority 2: Feedback divider V_out = V_ref * (1 + R_top / R_bot).
        if (reg.fb_net >= 0 && part.ratings.v_ref_v.has_value() && is_finite_pos(*part.ratings.v_ref_v)) {
            int r_bot_pi = -1;
            double r_bot_ohm = 0.0;
            struct TopCand {
                int pi = -1;
                int out_net = -1;
                double r_ohm = 0.0;
            };
            std::vector<TopCand> top_cands;

            for (int ri = 0; ri < num_parts; ++ri) {
                const auto& rpart = nb.parts[static_cast<std::size_t>(ri)];
                if (rpart.kind != InferPartKind::Resistor || !rpart.ratings.resistance_ohm.has_value() ||
                    !is_finite_pos(*rpart.ratings.resistance_ohm)) {
                    continue;
                }
                int p0 = -1, p1 = -1;
                if (!get_two_pins(rpart, p0, p1)) continue;
                auto it0 = nb.net_idx.find(rpart.pins[static_cast<std::size_t>(p0)].net_name);
                auto it1 = nb.net_idx.find(rpart.pins[static_cast<std::size_t>(p1)].net_name);
                int n0 = (it0 != nb.net_idx.end()) ? it0->second : -1;
                int n1 = (it1 != nb.net_idx.end()) ? it1->second : -1;
                int other = -1;
                if (n0 == reg.fb_net) other = n1;
                else if (n1 == reg.fb_net) other = n0;
                else continue;
                if (other < 0 || other == reg.fb_net) continue;

                if (voltages[static_cast<std::size_t>(other)].is_ground) {
                    if (r_bot_pi < 0) {
                        r_bot_pi = ri;
                        r_bot_ohm = *rpart.ratings.resistance_ohm;
                    }
                } else {
                    top_cands.push_back({ri, other, *rpart.ratings.resistance_ohm});
                }
            }

            if (r_bot_pi >= 0 && !top_cands.empty()) {
                // Prefer the top resistor connected to reg.vout_net when known; otherwise first canonical match.
                const TopCand* chosen = &top_cands.front();
                for (const auto& c : top_cands) {
                    if (c.out_net == reg.vout_net) {
                        chosen = &c;
                        break;
                    }
                }
                reg.r_top_part_i = chosen->pi;
                reg.r_bot_part_i = r_bot_pi;
                if (reg.vout_net < 0) reg.vout_net = chosen->out_net;
                divider_resistor_parts.insert(chosen->pi);
                divider_resistor_parts.insert(r_bot_pi);

                const auto& r_top = nb.parts[static_cast<std::size_t>(chosen->pi)];
                const auto& r_bot = nb.parts[static_cast<std::size_t>(r_bot_pi)];
                const double v_ref = *part.ratings.v_ref_v;
                const double r_top_ohm = chosen->r_ohm;
                const double v_out = v_ref * (1.0 + r_top_ohm / r_bot_ohm);

                const double tol_top = r_top.ratings.resistance_tol_pct.value_or(opt.default_resistor_tol_pct) / 100.0;
                const double tol_bot = r_bot.ratings.resistance_tol_pct.value_or(opt.default_resistor_tol_pct) / 100.0;
                const double denom_hi = std::max(1e-12, 1.0 - tol_bot);
                const double v_hi = v_ref * (1.0 + (r_top_ohm * (1.0 + tol_top)) / (r_bot_ohm * denom_hi));
                const double v_lo = v_ref * (1.0 + (r_top_ohm * std::max(0.0, 1.0 - tol_top)) / (r_bot_ohm * (1.0 + tol_bot)));
                const double unc = std::max(v_hi - v_out, v_out - v_lo);

                auto& vo = voltages[static_cast<std::size_t>(chosen->out_net)];
                if (vo.source != InferVoltageSource::UserSupplied) {
                    vo.source = InferVoltageSource::FeedbackDivider;
                    vo.is_ground = false;
                    vo.voltage_v = v_out;
                    vo.uncertainty_v = unc;
                    vo.source_parts = {part.ref, r_top.ref, r_bot.ref};
                    vo.derivation = "feedback divider: " + part.ref + " (V_ref=" + fmt_num(v_ref) +
                                    " V), R_top=" + r_top.ref + " (" + fmt_num(r_top_ohm) +
                                    " ohm), R_bot=" + r_bot.ref + " (" + fmt_num(r_bot_ohm) +
                                    " ohm) -> V_out=" + fmt_num(v_out) + " V (+/- " + fmt_num(unc, 3) + " V)";
                }

                auto& vfb = voltages[static_cast<std::size_t>(reg.fb_net)];
                if (vfb.source == InferVoltageSource::Unknown) {
                    vfb.source = InferVoltageSource::FeedbackDivider;
                    vfb.is_ground = false;
                    vfb.voltage_v = v_ref;
                    vfb.uncertainty_v = 0.0;
                    vfb.source_parts = {part.ref};
                    vfb.derivation = "regulator feedback reference node: " + part.ref + " V_ref=" + fmt_num(v_ref) + " V";
                }
            }
        }

        // Priority 3: Fixed-output regulator nominal voltage.
        if (reg.vout_net >= 0) {
            std::optional<double> v_nom = part.ratings.v_out_nominal_v;
            if (!v_nom.has_value()) {
                v_nom = parse_fixed_regulator_voltage_v(part.value);
            }
            if (v_nom.has_value() && is_finite_pos(std::abs(*v_nom))) {
                auto& vo = voltages[static_cast<std::size_t>(reg.vout_net)];
                if (vo.source == InferVoltageSource::Unknown) {
                    vo.source = InferVoltageSource::RegulatorFixed;
                    vo.is_ground = false;
                    vo.voltage_v = *v_nom;
                    vo.uncertainty_v = 0.02 * std::abs(*v_nom);
                    vo.source_parts = {part.ref};
                    vo.derivation = "fixed regulator: " + part.ref + " (" + part.value + ") nominal " +
                                    fmt_num(*v_nom) + " V";
                }
            }
        }

        regulators.push_back(reg);
    }

    // Priority 4: Rail-name convention for remaining unknown nets.
    for (int ni = 0; ni < num_nets; ++ni) {
        auto& v = voltages[static_cast<std::size_t>(ni)];
        if (v.source != InferVoltageSource::Unknown) continue;
        RailVoltageEstimate parsed = parse_rail_name_voltage(nb.nets[static_cast<std::size_t>(ni)].name);
        if (parsed.source != InferVoltageSource::Unknown) {
            v = std::move(parsed);
        }
    }

    // Discover series pass-through bridges (fuses, low-ohm shunts, inductors, ferrite beads, MOSFETs, series diodes).
    std::vector<SeriesBridge> bridges;
    std::set<int> bridge_parts;
    for (int pi = 0; pi < num_parts; ++pi) {
        if (buck_inductor_parts.count(pi) > 0 || divider_resistor_parts.count(pi) > 0) continue;
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        int pa = -1, pb = -1;
        std::optional<CurrentLimiterRef> lim;
        double v_drop = 0.0;
        bool is_bridge = false;

        if (part.kind == InferPartKind::Fuse && get_two_pins(part, pa, pb)) {
            is_bridge = true;
            std::optional<double> r = part.ratings.i_rating_a.has_value() ? part.ratings.i_rating_a : part.ratings.i_max_a;
            if (r.has_value() && is_finite_pos(*r)) {
                lim = CurrentLimiterRef{part.ref, "fuse", *r, "fuse rating " + fmt_num(*r) + " A"};
            }
        } else if ((part.kind == InferPartKind::Inductor || part.kind == InferPartKind::FerriteBead) &&
                   get_two_pins(part, pa, pb)) {
            is_bridge = true;
            std::optional<double> r = part.ratings.i_sat_a;
            if (!r.has_value()) r = part.ratings.i_rating_a;
            if (!r.has_value()) r = part.ratings.i_max_a;
            if (r.has_value() && is_finite_pos(*r)) {
                std::string k = (part.kind == InferPartKind::Inductor) ? "inductor_sat" : "ferrite_max";
                lim = CurrentLimiterRef{part.ref, k, *r, k + " " + fmt_num(*r) + " A"};
            }
        } else if (part.kind == InferPartKind::Resistor && get_two_pins(part, pa, pb)) {
            const bool has_sense = part.ratings.v_sense_threshold_v.has_value() &&
                                   is_finite_pos(*part.ratings.v_sense_threshold_v) &&
                                   part.ratings.resistance_ohm.has_value() &&
                                   is_finite_pos(*part.ratings.resistance_ohm);
            const bool is_low_ohm_shunt = part.ratings.resistance_ohm.has_value() &&
                                          is_finite_pos(*part.ratings.resistance_ohm) &&
                                          *part.ratings.resistance_ohm <= 1.0;
            if (has_sense || is_low_ohm_shunt) {
                is_bridge = true;
                if (has_sense) {
                    double i_trip = *part.ratings.v_sense_threshold_v / *part.ratings.resistance_ohm;
                    lim = CurrentLimiterRef{
                        part.ref, "current_sense", i_trip,
                        "V_sense=" + fmt_num(*part.ratings.v_sense_threshold_v) + " V / R_sense=" +
                            fmt_num(*part.ratings.resistance_ohm) + " ohm -> " + fmt_num(i_trip) + " A"};
                }
                if (part.ratings.i_max_a.has_value() && is_finite_pos(*part.ratings.i_max_a)) {
                    lim = tighter_limiter(lim, CurrentLimiterRef{part.ref, "shunt_max", *part.ratings.i_max_a,
                                                                 "shunt i_max " + fmt_num(*part.ratings.i_max_a) + " A"});
                }
            }
        } else if (part.kind == InferPartKind::Mosfet && get_mosfet_ds_pins(part, pa, pb)) {
            if (part.ratings.rds_on_ohm.has_value() || part.ratings.i_max_a.has_value() ||
                part.ratings.i_rating_a.has_value()) {
                is_bridge = true;
                std::optional<double> r = part.ratings.i_max_a.has_value() ? part.ratings.i_max_a : part.ratings.i_rating_a;
                if (r.has_value() && is_finite_pos(*r)) {
                    lim = CurrentLimiterRef{part.ref, "mosfet_max", *r, "MOSFET i_max " + fmt_num(*r) + " A"};
                }
            }
        } else if (part.kind == InferPartKind::Diode && get_two_pins(part, pa, pb)) {
            // Orient diode Anode -> Cathode when pin roles are known.
            int a_pin = -1, k_pin = -1;
            for (int ki = 0; ki < 2; ++ki) {
                if (part.pins[static_cast<std::size_t>(ki)].role == InferPinRole::Anode) a_pin = ki;
                if (part.pins[static_cast<std::size_t>(ki)].role == InferPinRole::Cathode) k_pin = ki;
            }
            if (a_pin >= 0 && k_pin >= 0 && (part.ratings.v_f_v.has_value() || part.ratings.i_max_a.has_value())) {
                pa = a_pin;
                pb = k_pin;
                is_bridge = true;
                v_drop = part.ratings.v_f_v.value_or(0.0);
                if (part.ratings.i_max_a.has_value() && is_finite_pos(*part.ratings.i_max_a)) {
                    lim = CurrentLimiterRef{part.ref, "diode_max", *part.ratings.i_max_a,
                                            "diode i_max " + fmt_num(*part.ratings.i_max_a) + " A"};
                }
            }
        }

        if (!is_bridge) continue;
        auto ita = nb.net_idx.find(part.pins[static_cast<std::size_t>(pa)].net_name);
        auto itb = nb.net_idx.find(part.pins[static_cast<std::size_t>(pb)].net_name);
        if (ita == nb.net_idx.end() || itb == nb.net_idx.end() || ita->second == itb->second) continue;
        // Skip bridges tied directly to ground (those are loads/shunts to ground, not series rail bridges).
        if (voltages[static_cast<std::size_t>(ita->second)].is_ground ||
            voltages[static_cast<std::size_t>(itb->second)].is_ground) {
            continue;
        }

        SeriesBridge br;
        br.part_i = pi;
        br.pin_a = pa;
        br.pin_b = pb;
        br.net_a = ita->second;
        br.net_b = itb->second;
        br.limiter = lim;
        br.v_drop_v = v_drop;
        bridges.push_back(br);
        bridge_parts.insert(pi);
    }

    // Propagate known rail voltages across series power bridges (fuses, shunts, MOSFETs, inductors, diodes).
    for (int iter = 0; iter < num_nets + 1; ++iter) {
        bool changed = false;
        for (const auto& br : bridges) {
            const auto& va = voltages[static_cast<std::size_t>(br.net_a)];
            const auto& vb = voltages[static_cast<std::size_t>(br.net_b)];
            const auto& part = nb.parts[static_cast<std::size_t>(br.part_i)];
            const bool is_diode = (part.kind == InferPartKind::Diode);

            if (va.voltage_v.has_value() && !va.is_ground && vb.source == InferVoltageSource::Unknown) {
                double propagated = *va.voltage_v - br.v_drop_v;
                if (!is_diode || propagated > 0.0) {
                    auto& dst = voltages[static_cast<std::size_t>(br.net_b)];
                    dst.source = va.source;
                    dst.is_ground = false;
                    dst.voltage_v = propagated;
                    dst.uncertainty_v = va.uncertainty_v;
                    dst.source_parts = va.source_parts;
                    dst.source_parts.push_back(part.ref);
                    dst.derivation = va.derivation + " -> propagated through " + part.ref;
                    changed = true;
                }
            } else if (!is_diode && vb.voltage_v.has_value() && !vb.is_ground &&
                       va.source == InferVoltageSource::Unknown) {
                auto& dst = voltages[static_cast<std::size_t>(br.net_a)];
                dst.source = vb.source;
                dst.is_ground = false;
                dst.voltage_v = *vb.voltage_v;
                dst.uncertainty_v = vb.uncertainty_v;
                dst.source_parts = vb.source_parts;
                dst.source_parts.push_back(part.ref);
                dst.derivation = vb.derivation + " -> propagated through " + part.ref;
                changed = true;
            }
        }
        if (!changed) break;
    }

    // -----------------------------------------------------------------------
    // Stage 2: Orient power feed DAG & compute upstream limiter chains per net
    // -----------------------------------------------------------------------
    struct NetFeedState {
        std::vector<PinKey> source_pins;
        std::vector<CurrentLimiterRef> upstream_limiters;
        std::optional<CurrentLimiterRef> tightest_limiter;
        int depth = -1;
        bool is_power_rail = false;
    };
    std::vector<NetFeedState> net_feed(static_cast<std::size_t>(num_nets));

    // Identify nets fed directly by regulators.
    std::set<int> reg_output_nets;
    for (const auto& reg : regulators) {
        if (reg.vout_net >= 0) reg_output_nets.insert(reg.vout_net);
    }

    // Identify primary source connectors (connectors on known non-ground rails not fed by a regulator,
    // or explicitly marked PowerOut, with a pin current rating).
    std::queue<int> bfs;
    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind != InferPartKind::Connector) continue;
        for (const auto& pin : part.pins) {
            auto nit = nb.net_idx.find(pin.net_name);
            if (nit == nb.net_idx.end()) continue;
            int ni = nit->second;
            if (voltages[static_cast<std::size_t>(ni)].is_ground) continue;
            if (!voltages[static_cast<std::size_t>(ni)].voltage_v.has_value()) continue;

            std::optional<double> rating = pin.explicit_i_max_a;
            if (!rating.has_value()) rating = part.ratings.pin_i_max_a;
            if (!rating.has_value()) rating = part.ratings.i_rating_a;
            if (!rating.has_value()) rating = part.ratings.i_max_a;

            if (pin.role == InferPinRole::PowerIn) continue;  // explicitly a load connector
            if (reg_output_nets.count(ni) > 0 && pin.role != InferPinRole::PowerOut) continue;

            // Check if this connector feeds a regulator input or bridge or has explicit PowerOut.
            bool feeds_stage = (pin.role == InferPinRole::PowerOut);
            for (const auto& reg : regulators) {
                if (reg.vin_net == ni) feeds_stage = true;
            }
            for (const auto& br : bridges) {
                if (br.net_a == ni || br.net_b == ni) feeds_stage = true;
            }
            // Also if this net has sinks (IC/LED/resistor) and no other source yet, a rated connector is a supply!
            if (!feeds_stage && rating.has_value()) {
                for (const auto& pk : nb.nets[static_cast<std::size_t>(ni)].pins) {
                    auto loc = nb.pin_loc.find(pk);
                    if (loc == nb.pin_loc.end()) continue;
                    int opi = loc->second.first;
                    if (opi == pi) continue;
                    auto okind = nb.parts[static_cast<std::size_t>(opi)].kind;
                    if (okind == InferPartKind::Ic || okind == InferPartKind::Resistor ||
                        okind == InferPartKind::Led || okind == InferPartKind::LinearRegulator ||
                        okind == InferPartKind::SwitchingRegulator) {
                        feeds_stage = true;
                        break;
                    }
                }
            }
            if (!feeds_stage) continue;

            auto& nf = net_feed[static_cast<std::size_t>(ni)];
            nf.is_power_rail = true;
            nf.source_pins.push_back({part.ref, pin.pad_number});
            if (rating.has_value() && is_finite_pos(*rating)) {
                CurrentLimiterRef lim{part.ref, "connector", *rating,
                                      "connector " + part.ref + "-" + pin.pad_number + " max " + fmt_num(*rating) + " A"};
                nf.upstream_limiters.push_back(lim);
                nf.tightest_limiter = tighter_limiter(nf.tightest_limiter, lim);
            }
            if (nf.depth < 0) {
                nf.depth = 0;
                bfs.push(ni);
            }
        }
    }

    // Also seed regulator outputs whose VIN has no external connector modeled.
    auto add_reg_source_to_vout = [&](const RegulatorInfo& reg, int depth) {
        if (reg.vout_net < 0 || reg.vout_part_i < 0 || reg.vout_pin < 0) return;
        const auto& rpart = nb.parts[static_cast<std::size_t>(reg.part_i)];
        const auto& src_part = nb.parts[static_cast<std::size_t>(reg.vout_part_i)];
        const auto& src_pin = src_part.pins[static_cast<std::size_t>(reg.vout_pin)];
        auto& nf = net_feed[static_cast<std::size_t>(reg.vout_net)];
        nf.is_power_rail = true;
        PinKey sk{src_part.ref, src_pin.pad_number};
        if (std::find(nf.source_pins.begin(), nf.source_pins.end(), sk) == nf.source_pins.end()) {
            nf.source_pins.push_back(sk);
        }

        // Inherit reflected upstream limiters from vin_net.
        if (reg.vin_net >= 0 && net_feed[static_cast<std::size_t>(reg.vin_net)].tightest_limiter.has_value()) {
            const auto& vin_lim = *net_feed[static_cast<std::size_t>(reg.vin_net)].tightest_limiter;
            if (reg.is_switching) {
                const auto& v_in = voltages[static_cast<std::size_t>(reg.vin_net)].voltage_v;
                const auto& v_out = voltages[static_cast<std::size_t>(reg.vout_net)].voltage_v;
                const double eta = rpart.ratings.efficiency.value_or(opt.default_switching_efficiency);
                if (v_in.has_value() && v_out.has_value() && is_finite_pos(*v_in) && is_finite_pos(*v_out) && is_finite_pos(eta)) {
                    double reflected = vin_lim.limit_a * eta * (*v_in) / (*v_out);
                    CurrentLimiterRef rlim{vin_lim.part_ref, vin_lim.kind + "_reflected", reflected,
                                           "reflected " + vin_lim.part_ref + " (" + fmt_num(vin_lim.limit_a) +
                                               " A @ " + fmt_num(*v_in) + " V, eta=" + fmt_num(eta) + ") -> " + fmt_num(reflected) + " A"};
                    nf.upstream_limiters.push_back(rlim);
                    nf.tightest_limiter = tighter_limiter(nf.tightest_limiter, rlim);
                }
            } else {
                double iq = rpart.ratings.i_quiescent_a.value_or(0.0);
                double eff_lim = std::max(0.0, vin_lim.limit_a - iq);
                CurrentLimiterRef rlim{vin_lim.part_ref, vin_lim.kind, eff_lim,
                                       "upstream " + vin_lim.part_ref + " (" + fmt_num(eff_lim) + " A)"};
                nf.upstream_limiters.push_back(rlim);
                nf.tightest_limiter = tighter_limiter(nf.tightest_limiter, rlim);
            }
        }

        // Regulator's own current limit.
        std::optional<double> reg_lim = rpart.ratings.i_limit_a.has_value() ? rpart.ratings.i_limit_a : rpart.ratings.i_max_a;
        if (reg_lim.has_value() && is_finite_pos(*reg_lim)) {
            CurrentLimiterRef lim{rpart.ref, "regulator_limit", *reg_lim,
                                  rpart.ref + " i_limit " + fmt_num(*reg_lim) + " A"};
            nf.upstream_limiters.push_back(lim);
            nf.tightest_limiter = tighter_limiter(nf.tightest_limiter, lim);
        }

        // Buck inductor saturation limit.
        if (reg.inductor_part_i >= 0) {
            const auto& lpart = nb.parts[static_cast<std::size_t>(reg.inductor_part_i)];
            std::optional<double> l_lim = lpart.ratings.i_sat_a.has_value() ? lpart.ratings.i_sat_a : lpart.ratings.i_max_a;
            if (l_lim.has_value() && is_finite_pos(*l_lim)) {
                CurrentLimiterRef lim{lpart.ref, "inductor_sat", *l_lim,
                                      lpart.ref + " i_sat " + fmt_num(*l_lim) + " A"};
                nf.upstream_limiters.push_back(lim);
                nf.tightest_limiter = tighter_limiter(nf.tightest_limiter, lim);
            }
        }

        if (nf.depth < 0) {
            nf.depth = depth;
            bfs.push(reg.vout_net);
        }
    };

    // BFS propagation through series bridges and regulators.
    auto run_bfs = [&]() {
        while (!bfs.empty()) {
            int u = bfs.front();
            bfs.pop();
            const int next_d = net_feed[static_cast<std::size_t>(u)].depth + 1;

            for (auto& br : bridges) {
                if (br.oriented) continue;
                int v = -1;
                int up_p = -1, dn_p = -1;
                if (br.net_a == u) {
                    v = br.net_b;
                    up_p = br.pin_a;
                    dn_p = br.pin_b;
                } else if (br.net_b == u && nb.parts[static_cast<std::size_t>(br.part_i)].kind != InferPartKind::Diode) {
                    v = br.net_a;
                    up_p = br.pin_b;
                    dn_p = br.pin_a;
                } else {
                    continue;
                }
                // Do not orient backward into an already-visited shallower net.
                if (net_feed[static_cast<std::size_t>(v)].depth >= 0 &&
                    net_feed[static_cast<std::size_t>(v)].depth <= net_feed[static_cast<std::size_t>(u)].depth) {
                    continue;
                }
                br.oriented = true;
                br.up_net = u;
                br.up_pin = up_p;
                br.down_net = v;
                br.down_pin = dn_p;

                const auto& bpart = nb.parts[static_cast<std::size_t>(br.part_i)];
                auto& nfv = net_feed[static_cast<std::size_t>(v)];
                nfv.is_power_rail = true;
                nfv.source_pins.push_back({bpart.ref, bpart.pins[static_cast<std::size_t>(dn_p)].pad_number});
                for (const auto& lim : net_feed[static_cast<std::size_t>(u)].upstream_limiters) {
                    nfv.upstream_limiters.push_back(lim);
                    nfv.tightest_limiter = tighter_limiter(nfv.tightest_limiter, lim);
                }
                if (br.limiter.has_value()) {
                    nfv.upstream_limiters.push_back(*br.limiter);
                    nfv.tightest_limiter = tighter_limiter(nfv.tightest_limiter, *br.limiter);
                }
                if (nfv.depth < 0) {
                    nfv.depth = next_d;
                    bfs.push(v);
                }
            }

            for (const auto& reg : regulators) {
                if (reg.vin_net == u && reg.vout_net >= 0) {
                    add_reg_source_to_vout(reg, next_d);
                }
            }
        }
    };

    run_bfs();

    // Seed any regulator whose VIN was not reached by a connector (e.g. standalone regulator board).
    for (const auto& reg : regulators) {
        if (reg.vout_net >= 0 && net_feed[static_cast<std::size_t>(reg.vout_net)].depth < 0) {
            add_reg_source_to_vout(reg, 0);
        }
    }
    run_bfs();

    // -----------------------------------------------------------------------
    // Stage 3: Discover local sink loads (ICs, LED+R chains, resistors, load connectors)
    // -----------------------------------------------------------------------
    std::vector<std::vector<SinkContrib>> net_sinks(static_cast<std::size_t>(num_nets));
    std::vector<LedChain> led_chains;
    std::set<int> led_chain_parts;
    std::vector<ResistiveLoad> r_loads;

    // 3a. Series LED + Resistor branches between a known-voltage rail and ground.
    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& led = nb.parts[static_cast<std::size_t>(pi)];
        if (led.kind != InferPartKind::Led) continue;
        if (!led.ratings.v_f_v.has_value() || !is_finite_pos(*led.ratings.v_f_v)) continue;
        int pa = -1, pk = -1;
        for (int ki = 0; ki < static_cast<int>(led.pins.size()); ++ki) {
            if (led.pins[static_cast<std::size_t>(ki)].role == InferPinRole::Anode) pa = ki;
            if (led.pins[static_cast<std::size_t>(ki)].role == InferPinRole::Cathode) pk = ki;
        }
        if ((pa < 0 || pk < 0) && led.pins.size() == 2) {
            pa = 0;
            pk = 1;
        }
        if (pa < 0 || pk < 0) continue;
        auto ita = nb.net_idx.find(led.pins[static_cast<std::size_t>(pa)].net_name);
        auto itk = nb.net_idx.find(led.pins[static_cast<std::size_t>(pk)].net_name);
        if (ita == nb.net_idx.end() || itk == nb.net_idx.end()) continue;
        int na = ita->second;
        int nk = itk->second;

        // Case 1: Rail -> R -> mid(na) -> LED(pa..pk) -> GND(nk)
        if (voltages[static_cast<std::size_t>(nk)].is_ground && !voltages[static_cast<std::size_t>(na)].is_ground) {
            for (int ri = 0; ri < num_parts; ++ri) {
                if (bridge_parts.count(ri) > 0 || divider_resistor_parts.count(ri) > 0 || led_chain_parts.count(ri) > 0) continue;
                const auto& r = nb.parts[static_cast<std::size_t>(ri)];
                if (r.kind != InferPartKind::Resistor || !r.ratings.resistance_ohm.has_value() ||
                    !is_finite_pos(*r.ratings.resistance_ohm)) continue;
                int r0 = -1, r1 = -1;
                if (!get_two_pins(r, r0, r1)) continue;
                auto ir0 = nb.net_idx.find(r.pins[static_cast<std::size_t>(r0)].net_name);
                auto ir1 = nb.net_idx.find(r.pins[static_cast<std::size_t>(r1)].net_name);
                if (ir0 == nb.net_idx.end() || ir1 == nb.net_idx.end()) continue;
                int rail_n = -1, r_rail_p = -1, r_mid_p = -1;
                if (ir0->second == na && ir1->second != na) {
                    rail_n = ir1->second;
                    r_rail_p = r1;
                    r_mid_p = r0;
                } else if (ir1->second == na && ir0->second != na) {
                    rail_n = ir0->second;
                    r_rail_p = r0;
                    r_mid_p = r1;
                } else {
                    continue;
                }
                const auto& vr = voltages[static_cast<std::size_t>(rail_n)];
                if (!vr.voltage_v.has_value() || vr.is_ground || *vr.voltage_v <= 0.0) continue;
                double v_f = *led.ratings.v_f_v;
                double r_ohm = *r.ratings.resistance_ohm;
                double i_calc = std::max(0.0, (*vr.voltage_v - v_f) / r_ohm);
                if (led.ratings.i_max_a.has_value() && is_finite_pos(*led.ratings.i_max_a) &&
                    i_calc > *led.ratings.i_max_a + 1e-9) {
                    report.warnings.push_back(
                        "LED " + led.ref + " calculated current " + fmt_num(i_calc) +
                        " A exceeds i_max " + fmt_num(*led.ratings.i_max_a) + " A");
                }
                int chain_idx = static_cast<int>(led_chains.size());
                LedChain ch;
                ch.rail_net = rail_n;
                ch.mid_net = na;
                ch.gnd_net = nk;
                ch.r_part_i = ri;
                ch.r_rail_pin = r_rail_p;
                ch.r_mid_pin = r_mid_p;
                ch.led_part_i = pi;
                ch.led_mid_pin = pa;
                ch.led_gnd_pin = pk;
                ch.led_first = false;
                ch.i_calc_a = i_calc;
                ch.i_eff_a = i_calc;
                ch.r_ohm = r_ohm;
                ch.v_f_v = v_f;
                led_chains.push_back(ch);
                led_chain_parts.insert(ri);
                led_chain_parts.insert(pi);

                SinkContrib sc;
                sc.pin = {r.ref, r.pins[static_cast<std::size_t>(r_rail_p)].pad_number};
                sc.max_a = i_calc;
                sc.typ_a = i_calc;
                sc.part_i = ri;
                sc.led_idx = chain_idx;
                sc.derivation = "LED+resistor branch (" + r.ref + "+" + led.ref + "): (" +
                                fmt_num(*vr.voltage_v) + " V - " + fmt_num(v_f) + " V) / " +
                                fmt_num(r_ohm) + " ohm = " + fmt_num(i_calc) + " A";
                net_sinks[static_cast<std::size_t>(rail_n)].push_back(std::move(sc));
                break;
            }
        }
        // Case 2: Rail(na) -> LED(pa..pk) -> mid(nk) -> R -> GND
        else if (voltages[static_cast<std::size_t>(na)].voltage_v.has_value() &&
                 !voltages[static_cast<std::size_t>(na)].is_ground &&
                 !voltages[static_cast<std::size_t>(nk)].is_ground) {
            for (int ri = 0; ri < num_parts; ++ri) {
                if (bridge_parts.count(ri) > 0 || divider_resistor_parts.count(ri) > 0 || led_chain_parts.count(ri) > 0) continue;
                const auto& r = nb.parts[static_cast<std::size_t>(ri)];
                if (r.kind != InferPartKind::Resistor || !r.ratings.resistance_ohm.has_value() ||
                    !is_finite_pos(*r.ratings.resistance_ohm)) continue;
                int r0 = -1, r1 = -1;
                if (!get_two_pins(r, r0, r1)) continue;
                auto ir0 = nb.net_idx.find(r.pins[static_cast<std::size_t>(r0)].net_name);
                auto ir1 = nb.net_idx.find(r.pins[static_cast<std::size_t>(r1)].net_name);
                if (ir0 == nb.net_idx.end() || ir1 == nb.net_idx.end()) continue;
                int gnd_n = -1, r_mid_p = -1, r_gnd_p = -1;
                if (ir0->second == nk && voltages[static_cast<std::size_t>(ir1->second)].is_ground) {
                    gnd_n = ir1->second;
                    r_mid_p = r0;
                    r_gnd_p = r1;
                } else if (ir1->second == nk && voltages[static_cast<std::size_t>(ir0->second)].is_ground) {
                    gnd_n = ir0->second;
                    r_mid_p = r1;
                    r_gnd_p = r0;
                } else {
                    continue;
                }
                double v_rail = *voltages[static_cast<std::size_t>(na)].voltage_v;
                double v_f = *led.ratings.v_f_v;
                double r_ohm = *r.ratings.resistance_ohm;
                double i_calc = std::max(0.0, (v_rail - v_f) / r_ohm);
                int chain_idx = static_cast<int>(led_chains.size());
                LedChain ch;
                ch.rail_net = na;
                ch.mid_net = nk;
                ch.gnd_net = gnd_n;
                ch.r_part_i = ri;
                ch.r_rail_pin = r_gnd_p;
                ch.r_mid_pin = r_mid_p;
                ch.led_part_i = pi;
                ch.led_mid_pin = pk;
                ch.led_gnd_pin = pa;
                ch.led_first = true;
                ch.i_calc_a = i_calc;
                ch.i_eff_a = i_calc;
                ch.r_ohm = r_ohm;
                ch.v_f_v = v_f;
                led_chains.push_back(ch);
                led_chain_parts.insert(ri);
                led_chain_parts.insert(pi);

                SinkContrib sc;
                sc.pin = {led.ref, led.pins[static_cast<std::size_t>(pa)].pad_number};
                sc.max_a = i_calc;
                sc.typ_a = i_calc;
                sc.part_i = pi;
                sc.led_idx = chain_idx;
                sc.derivation = "LED+resistor branch (" + led.ref + "+" + r.ref + "): (" +
                                fmt_num(v_rail) + " V - " + fmt_num(v_f) + " V) / " +
                                fmt_num(r_ohm) + " ohm = " + fmt_num(i_calc) + " A";
                net_sinks[static_cast<std::size_t>(na)].push_back(std::move(sc));
                break;
            }
        }
    }

    // 3b. Feedback divider current (R_top + R_bot).
    for (const auto& reg : regulators) {
        if (reg.r_top_part_i < 0 || reg.r_bot_part_i < 0 || reg.vout_net < 0) continue;
        const auto& vout = voltages[static_cast<std::size_t>(reg.vout_net)];
        if (!vout.voltage_v.has_value() || !is_finite_pos(std::abs(*vout.voltage_v))) continue;
        const auto& rt = nb.parts[static_cast<std::size_t>(reg.r_top_part_i)];
        const auto& rb = nb.parts[static_cast<std::size_t>(reg.r_bot_part_i)];
        double r_tot = *rt.ratings.resistance_ohm + *rb.ratings.resistance_ohm;
        double i_div = std::abs(*vout.voltage_v) / r_tot;
        int p0 = -1, p1 = -1;
        if (!get_two_pins(rt, p0, p1)) continue;
        int rail_p = (nb.net_idx[rt.pins[static_cast<std::size_t>(p0)].net_name] == reg.vout_net) ? p0 : p1;
        int fb_p = (rail_p == p0) ? p1 : p0;

        int ridx = static_cast<int>(r_loads.size());
        ResistiveLoad rl;
        rl.part_i = reg.r_top_part_i;
        rl.rail_net = reg.vout_net;
        rl.rail_pin = rail_p;
        rl.other_net = reg.fb_net;
        rl.other_pin = fb_p;
        rl.is_divider = true;
        rl.divider_rbot_part_i = reg.r_bot_part_i;
        rl.r_total_ohm = r_tot;
        rl.i_calc_a = i_div;
        rl.i_eff_a = i_div;
        r_loads.push_back(rl);

        SinkContrib sc;
        sc.pin = {rt.ref, rt.pins[static_cast<std::size_t>(rail_p)].pad_number};
        sc.max_a = i_div;
        sc.typ_a = i_div;
        sc.part_i = reg.r_top_part_i;
        sc.rload_idx = ridx;
        sc.derivation = "feedback divider (" + rt.ref + "+" + rb.ref + "): " +
                        fmt_num(std::abs(*vout.voltage_v)) + " V / " + fmt_num(r_tot) +
                        " ohm = " + fmt_num(i_div) + " A";
        net_sinks[static_cast<std::size_t>(reg.vout_net)].push_back(std::move(sc));
    }

    // 3c. Direct resistive loads to GND and pull-up resistors from a known power rail.
    for (int pi = 0; pi < num_parts; ++pi) {
        if (bridge_parts.count(pi) > 0 || divider_resistor_parts.count(pi) > 0 || led_chain_parts.count(pi) > 0) {
            continue;
        }
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind != InferPartKind::Resistor || !part.ratings.resistance_ohm.has_value() ||
            !is_finite_pos(*part.ratings.resistance_ohm)) {
            continue;
        }
        int p0 = -1, p1 = -1;
        if (!get_two_pins(part, p0, p1)) continue;
        auto it0 = nb.net_idx.find(part.pins[static_cast<std::size_t>(p0)].net_name);
        auto it1 = nb.net_idx.find(part.pins[static_cast<std::size_t>(p1)].net_name);
        if (it0 == nb.net_idx.end() || it1 == nb.net_idx.end() || it0->second == it1->second) continue;

        int n0 = it0->second;
        int n1 = it1->second;
        const auto& v0 = voltages[static_cast<std::size_t>(n0)];
        const auto& v1 = voltages[static_cast<std::size_t>(n1)];
        const double r_ohm = *part.ratings.resistance_ohm;

        int rail_n = -1, other_n = -1, rail_p = -1, other_p = -1;
        bool is_pullup = false;
        if (v0.voltage_v.has_value() && !v0.is_ground && v1.is_ground) {
            rail_n = n0; other_n = n1; rail_p = p0; other_p = p1;
        } else if (v1.voltage_v.has_value() && !v1.is_ground && v0.is_ground) {
            rail_n = n1; other_n = n0; rail_p = p1; other_p = p0;
        } else if (v0.voltage_v.has_value() && !v0.is_ground && !v1.voltage_v.has_value() && r_ohm > 1.0) {
            rail_n = n0; other_n = n1; rail_p = p0; other_p = p1; is_pullup = true;
        } else if (v1.voltage_v.has_value() && !v1.is_ground && !v0.voltage_v.has_value() && r_ohm > 1.0) {
            rail_n = n1; other_n = n0; rail_p = p1; other_p = p0; is_pullup = true;
        } else {
            continue;
        }

        double v_rail = std::abs(*voltages[static_cast<std::size_t>(rail_n)].voltage_v);
        double i_calc = v_rail / r_ohm;

        int ridx = static_cast<int>(r_loads.size());
        ResistiveLoad rl;
        rl.part_i = pi;
        rl.rail_net = rail_n;
        rl.rail_pin = rail_p;
        rl.other_net = other_n;
        rl.other_pin = other_p;
        rl.is_pullup = is_pullup;
        rl.r_total_ohm = r_ohm;
        rl.i_calc_a = i_calc;
        rl.i_eff_a = i_calc;
        r_loads.push_back(rl);

        SinkContrib sc;
        sc.pin = {part.ref, part.pins[static_cast<std::size_t>(rail_p)].pad_number};
        sc.max_a = i_calc;
        if (!is_pullup) sc.typ_a = i_calc;
        sc.part_i = pi;
        sc.rload_idx = ridx;
        if (is_pullup) {
            sc.derivation = "pull-up resistor " + part.ref + " worst-case (pulled to GND): " +
                            fmt_num(v_rail) + " V / " + fmt_num(r_ohm) + " ohm = " + fmt_num(i_calc) + " A";
            sc.assumptions.push_back("worst-case DC upper bound assuming signal line pulled to 0 V");
        } else {
            sc.derivation = "resistive load " + part.ref + ": " + fmt_num(v_rail) + " V / " +
                            fmt_num(r_ohm) + " ohm = " + fmt_num(i_calc) + " A";
        }
        net_sinks[static_cast<std::size_t>(rail_n)].push_back(std::move(sc));
    }

    // 3d. Active ICs and load connectors.
    std::set<PinKey> unknown_loads;
    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind == InferPartKind::Ic) {
            // Group power-in pins by net so parallel VCC pins on the same rail split i_supply_max_a cleanly.
            std::map<int, std::vector<int>> rail_pins;
            for (int ki = 0; ki < static_cast<int>(part.pins.size()); ++ki) {
                const auto& pin = part.pins[static_cast<std::size_t>(ki)];
                auto nit = nb.net_idx.find(pin.net_name);
                if (nit == nb.net_idx.end()) continue;
                int ni = nit->second;
                if (voltages[static_cast<std::size_t>(ni)].is_ground) continue;
                if (pin.role == InferPinRole::PowerIn || pin.explicit_i_max_a.has_value()) {
                    rail_pins[ni].push_back(ki);
                }
            }
            for (const auto& [ni, pin_list] : rail_pins) {
                const auto& v_est = voltages[static_cast<std::size_t>(ni)];
                const double split = static_cast<double>(pin_list.size());
                for (int ki : pin_list) {
                    const auto& pin = part.pins[static_cast<std::size_t>(ki)];
                    std::optional<double> i_max = pin.explicit_i_max_a;
                    std::optional<double> i_typ = pin.explicit_i_typical_a;
                    std::string deriv;
                    if (i_max.has_value() && is_finite_pos(*i_max)) {
                        deriv = "explicit pin rating on " + part.ref + "-" + pin.pad_number + ": " + fmt_num(*i_max) + " A";
                    } else if (part.ratings.i_supply_max_a.has_value() && is_finite_pos(*part.ratings.i_supply_max_a)) {
                        i_max = *part.ratings.i_supply_max_a / split;
                        if (part.ratings.i_supply_typical_a.has_value() && is_finite_nonneg(*part.ratings.i_supply_typical_a)) {
                            i_typ = *part.ratings.i_supply_typical_a / split;
                        }
                        deriv = "IC " + part.ref + " supply rating i_supply_max=" + fmt_num(*part.ratings.i_supply_max_a) + " A";
                    } else if (part.ratings.p_max_w.has_value() && is_finite_pos(*part.ratings.p_max_w) &&
                               v_est.voltage_v.has_value() && is_finite_pos(std::abs(*v_est.voltage_v))) {
                        i_max = (*part.ratings.p_max_w / std::abs(*v_est.voltage_v)) / split;
                        if (part.ratings.p_typical_w.has_value() && is_finite_nonneg(*part.ratings.p_typical_w)) {
                            i_typ = (*part.ratings.p_typical_w / std::abs(*v_est.voltage_v)) / split;
                        }
                        deriv = "IC " + part.ref + " power rating p_max=" + fmt_num(*part.ratings.p_max_w) +
                                " W / " + fmt_num(std::abs(*v_est.voltage_v)) + " V";
                    } else {
                        unknown_loads.emplace(part.ref, pin.pad_number);
                        continue;
                    }
                    SinkContrib sc;
                    sc.pin = {part.ref, pin.pad_number};
                    sc.max_a = *i_max;
                    sc.typ_a = i_typ;
                    sc.part_i = pi;
                    sc.derivation = deriv;
                    net_sinks[static_cast<std::size_t>(ni)].push_back(std::move(sc));
                }
            }
        } else if (part.kind == InferPartKind::Connector) {
            for (int ki = 0; ki < static_cast<int>(part.pins.size()); ++ki) {
                const auto& pin = part.pins[static_cast<std::size_t>(ki)];
                auto nit = nb.net_idx.find(pin.net_name);
                if (nit == nb.net_idx.end()) continue;
                int ni = nit->second;
                if (voltages[static_cast<std::size_t>(ni)].is_ground) continue;
                PinKey pk{part.ref, pin.pad_number};
                // Skip if this connector pin was already classified as a Source on this net.
                const auto& sp = net_feed[static_cast<std::size_t>(ni)].source_pins;
                if (std::find(sp.begin(), sp.end(), pk) != sp.end()) continue;

                std::optional<double> rating = pin.explicit_i_max_a;
                if (!rating.has_value()) rating = part.ratings.pin_i_max_a;
                if (!rating.has_value()) rating = part.ratings.i_rating_a;
                if (!rating.has_value()) rating = part.ratings.i_max_a;
                if (!rating.has_value() || !is_finite_pos(*rating)) {
                    if (pin.role == InferPinRole::PowerIn) unknown_loads.insert(pk);
                    continue;
                }

                // Treat as load sink when the net has an upstream source OR pin is explicitly PowerIn.
                if (net_feed[static_cast<std::size_t>(ni)].source_pins.empty() &&
                    pin.role != InferPinRole::PowerIn) {
                    continue;
                }
                SinkContrib sc;
                sc.pin = pk;
                sc.max_a = *rating;
                sc.typ_a = pin.explicit_i_typical_a;
                sc.part_i = pi;
                sc.derivation = "load connector " + part.ref + "-" + pin.pad_number + " pin rating " + fmt_num(*rating) + " A";
                net_sinks[static_cast<std::size_t>(ni)].push_back(std::move(sc));
            }
        }
    }

    // -----------------------------------------------------------------------
    // Stage 4: Reverse-topological demand roll-up & upstream limiter capping
    // -----------------------------------------------------------------------
    // Order nets by descending feed depth (leaves first), tie-break by canonical net index.
    std::vector<int> rev_order(static_cast<std::size_t>(num_nets));
    std::iota(rev_order.begin(), rev_order.end(), 0);
    std::sort(rev_order.begin(), rev_order.end(), [&](int a, int b) {
        int da = net_feed[static_cast<std::size_t>(a)].depth;
        int db = net_feed[static_cast<std::size_t>(b)].depth;
        if (da != db) return da > db;
        return a < b;
    });

    std::vector<double> net_total_max_a(static_cast<std::size_t>(num_nets), 0.0);
    std::vector<std::optional<double>> net_total_typ_a(static_cast<std::size_t>(num_nets));
    std::vector<bool> net_has_known_current(static_cast<std::size_t>(num_nets), false);
    std::map<PinKey, double> effective_sink_max_a;
    std::map<PinKey, std::optional<double>> effective_sink_typ_a;
    std::map<PinKey, SinkContrib> effective_sink_info;

    for (int ni : rev_order) {
        if (voltages[static_cast<std::size_t>(ni)].is_ground) continue;

        // Add downstream oriented series bridges leaving `ni`.
        for (int bi = 0; bi < static_cast<int>(bridges.size()); ++bi) {
            auto& br = bridges[static_cast<std::size_t>(bi)];
            if (!br.oriented || br.up_net != ni) continue;
            if (!net_has_known_current[static_cast<std::size_t>(br.down_net)]) continue;
            double dem = net_total_max_a[static_cast<std::size_t>(br.down_net)];
            std::optional<double> dem_typ = net_total_typ_a[static_cast<std::size_t>(br.down_net)];
            std::string lim_note;
            if (br.limiter.has_value() && dem > br.limiter->limit_a + 1e-12) {
                dem = br.limiter->limit_a;
                if (dem_typ.has_value() && *dem_typ > dem) *dem_typ = dem;
                lim_note = " (capped by " + br.limiter->part_ref + " " + fmt_num(dem) + " A)";
            }
            br.eff_current_max_a = dem;
            br.eff_current_typ_a = dem_typ;
            br.has_current = true;

            const auto& bpart = nb.parts[static_cast<std::size_t>(br.part_i)];
            SinkContrib sc;
            sc.pin = {bpart.ref, bpart.pins[static_cast<std::size_t>(br.up_pin)].pad_number};
            sc.max_a = dem;
            sc.typ_a = dem_typ;
            sc.limiter = br.limiter;
            sc.part_i = br.part_i;
            sc.bridge_idx = bi;
            sc.derivation = "series pass-through " + bpart.ref + " feeding " +
                            nb.nets[static_cast<std::size_t>(br.down_net)].name + ": " +
                            fmt_num(dem) + " A" + lim_note;
            net_sinks[static_cast<std::size_t>(ni)].push_back(std::move(sc));
        }

        // Add downstream regulators drawing power from `ni`.
        for (int ri = 0; ri < static_cast<int>(regulators.size()); ++ri) {
            auto& reg = regulators[static_cast<std::size_t>(ri)];
            if (reg.vin_net != ni || reg.vout_net < 0 || reg.vin_pin < 0) continue;
            if (!net_has_known_current[static_cast<std::size_t>(reg.vout_net)]) continue;

            const auto& rpart = nb.parts[static_cast<std::size_t>(reg.part_i)];
            const double i_out_max = net_total_max_a[static_cast<std::size_t>(reg.vout_net)];
            const std::optional<double> i_out_typ = net_total_typ_a[static_cast<std::size_t>(reg.vout_net)];
            const double iq = rpart.ratings.i_quiescent_a.value_or(0.0);

            reg.i_out_max_a = i_out_max;
            reg.i_out_typ_a = i_out_typ;
            reg.has_out_current = true;

            double i_in_max = 0.0;
            std::optional<double> i_in_typ;
            std::string deriv;
            std::vector<std::string> assump;

            if (reg.is_switching) {
                const auto& v_in = voltages[static_cast<std::size_t>(ni)].voltage_v;
                const auto& v_out = voltages[static_cast<std::size_t>(reg.vout_net)].voltage_v;
                const double eta = rpart.ratings.efficiency.value_or(opt.default_switching_efficiency);
                if (v_in.has_value() && v_out.has_value() && is_finite_pos(std::abs(*v_in)) &&
                    is_finite_pos(std::abs(*v_out)) && is_finite_pos(eta)) {
                    double p_out_max = std::abs(*v_out) * i_out_max;
                    i_in_max = p_out_max / (eta * std::abs(*v_in)) + iq;
                    if (i_out_typ.has_value()) {
                        double p_out_typ = std::abs(*v_out) * (*i_out_typ);
                        i_in_typ = p_out_typ / (eta * std::abs(*v_in)) + iq;
                    }
                    deriv = "switching regulator " + rpart.ref + " input conservation: P_out=" +
                            fmt_num(p_out_max) + " W / (eta=" + fmt_num(eta) + " * V_in=" +
                            fmt_num(std::abs(*v_in)) + " V) = " + fmt_num(i_in_max) + " A";
                    if (!rpart.ratings.efficiency.has_value()) {
                        assump.push_back("default switching efficiency eta=" + fmt_num(eta));
                    }
                } else {
                    i_in_max = i_out_max + iq;
                    deriv = "switching regulator " + rpart.ref + " (voltage unknown; fallback I_in=I_out)";
                }
            } else {
                i_in_max = i_out_max + iq;
                if (i_out_typ.has_value()) i_in_typ = *i_out_typ + iq;
                deriv = "linear regulator " + rpart.ref + " input: I_out=" + fmt_num(i_out_max) +
                        " A + I_q=" + fmt_num(iq) + " A = " + fmt_num(i_in_max) + " A";
            }

            reg.i_in_max_a = i_in_max;
            reg.i_in_typ_a = i_in_typ;

            SinkContrib sc;
            sc.pin = {rpart.ref, rpart.pins[static_cast<std::size_t>(reg.vin_pin)].pad_number};
            sc.max_a = i_in_max;
            sc.typ_a = i_in_typ;
            sc.part_i = reg.part_i;
            sc.reg_idx = ri;
            sc.derivation = deriv;
            sc.assumptions = std::move(assump);
            net_sinks[static_cast<std::size_t>(ni)].push_back(std::move(sc));
        }

        // Aggregate and cap sinks on `ni`.
        auto& sinks = net_sinks[static_cast<std::size_t>(ni)];
        if (sinks.empty()) continue;

        const auto& up_lim = net_feed[static_cast<std::size_t>(ni)].tightest_limiter;
        double sum_max = 0.0;
        double sum_typ = 0.0;
        bool all_have_typ = true;

        for (auto& sc : sinks) {
            double eff = sc.max_a;
            if (up_lim.has_value() && eff > up_lim->limit_a + 1e-12) {
                eff = up_lim->limit_a;
                sc.limiter = up_lim;
                sc.derivation += " -> capped by " + up_lim->part_ref + " (" + fmt_num(eff) + " A)";
            } else if (!sc.limiter.has_value() && up_lim.has_value()) {
                sc.limiter = up_lim;
            }
            sc.max_a = eff;
            if (sc.typ_a.has_value() && *sc.typ_a > eff) *sc.typ_a = eff;

            // Propagate effective capped currents back into passive load / bridge / regulator records.
            if (sc.rload_idx >= 0) {
                r_loads[static_cast<std::size_t>(sc.rload_idx)].i_eff_a = eff;
            }
            if (sc.led_idx >= 0) {
                led_chains[static_cast<std::size_t>(sc.led_idx)].i_eff_a = eff;
            }
            if (sc.bridge_idx >= 0) {
                bridges[static_cast<std::size_t>(sc.bridge_idx)].eff_current_max_a = eff;
            }
            if (sc.reg_idx >= 0) {
                regulators[static_cast<std::size_t>(sc.reg_idx)].i_in_max_a = eff;
            }

            effective_sink_max_a[sc.pin] = eff;
            effective_sink_typ_a[sc.pin] = sc.typ_a;
            effective_sink_info[sc.pin] = sc;

            sum_max += eff;
            if (sc.typ_a.has_value()) {
                sum_typ += *sc.typ_a;
            } else {
                all_have_typ = false;
            }
        }

        double net_cap = up_lim.has_value() ? std::min(sum_max, up_lim->limit_a) : sum_max;
        net_total_max_a[static_cast<std::size_t>(ni)] = net_cap;
        if (all_have_typ) {
            net_total_typ_a[static_cast<std::size_t>(ni)] = std::min(sum_typ, net_cap);
        }
        net_has_known_current[static_cast<std::size_t>(ni)] = true;
    }

    // Handle standalone regulator outputs whose vin_net wasn't processed above.
    for (auto& reg : regulators) {
        if (!reg.has_out_current && reg.vout_net >= 0 && net_has_known_current[static_cast<std::size_t>(reg.vout_net)]) {
            reg.i_out_max_a = net_total_max_a[static_cast<std::size_t>(reg.vout_net)];
            reg.i_out_typ_a = net_total_typ_a[static_cast<std::size_t>(reg.vout_net)];
            reg.has_out_current = true;
        }
    }

    // Handle buck SW intermediate nets (`reg.sw_net`: U.SW -> L.pin_sw carries reg.i_out_max_a).
    for (const auto& reg : regulators) {
        if (!reg.is_switching || reg.sw_net < 0 || reg.inductor_part_i < 0 || !reg.has_out_current) continue;
        const auto& rpart = nb.parts[static_cast<std::size_t>(reg.part_i)];
        const auto& lpart = nb.parts[static_cast<std::size_t>(reg.inductor_part_i)];
        PinKey src_pk{rpart.ref, rpart.pins[static_cast<std::size_t>(reg.sw_pin)].pad_number};
        PinKey snk_pk{lpart.ref, lpart.pins[static_cast<std::size_t>(reg.inductor_sw_pin)].pad_number};

        auto& nf = net_feed[static_cast<std::size_t>(reg.sw_net)];
        nf.is_power_rail = true;
        nf.source_pins = {src_pk};
        nf.tightest_limiter = net_feed[static_cast<std::size_t>(reg.vout_net)].tightest_limiter;
        nf.upstream_limiters = net_feed[static_cast<std::size_t>(reg.vout_net)].upstream_limiters;

        SinkContrib sc;
        sc.pin = snk_pk;
        sc.max_a = reg.i_out_max_a;
        sc.typ_a = reg.i_out_typ_a;
        sc.limiter = nf.tightest_limiter;
        sc.part_i = reg.inductor_part_i;
        sc.derivation = "buck switch node " + rpart.ref + " -> " + lpart.ref + " carrying I_out=" +
                        fmt_num(reg.i_out_max_a) + " A";
        net_sinks[static_cast<std::size_t>(reg.sw_net)].push_back(sc);
        effective_sink_max_a[snk_pk] = sc.max_a;
        effective_sink_typ_a[snk_pk] = sc.typ_a;
        effective_sink_info[snk_pk] = sc;
        net_total_max_a[static_cast<std::size_t>(reg.sw_net)] = reg.i_out_max_a;
        net_total_typ_a[static_cast<std::size_t>(reg.sw_net)] = reg.i_out_typ_a;
        net_has_known_current[static_cast<std::size_t>(reg.sw_net)] = true;
    }

    // Handle LED mid-nets (`ch.mid_net`: R -> LED or LED -> R carries ch.i_eff_a).
    for (const auto& ch : led_chains) {
        const auto& r = nb.parts[static_cast<std::size_t>(ch.r_part_i)];
        const auto& led = nb.parts[static_cast<std::size_t>(ch.led_part_i)];
        PinKey src_pk = ch.led_first
                            ? PinKey{led.ref, led.pins[static_cast<std::size_t>(ch.led_mid_pin)].pad_number}
                            : PinKey{r.ref, r.pins[static_cast<std::size_t>(ch.r_mid_pin)].pad_number};
        PinKey snk_pk = ch.led_first
                            ? PinKey{r.ref, r.pins[static_cast<std::size_t>(ch.r_mid_pin)].pad_number}
                            : PinKey{led.ref, led.pins[static_cast<std::size_t>(ch.led_mid_pin)].pad_number};

        auto& nf = net_feed[static_cast<std::size_t>(ch.mid_net)];
        nf.is_power_rail = true;
        nf.source_pins = {src_pk};
        SinkContrib sc;
        sc.pin = snk_pk;
        sc.max_a = ch.i_eff_a;
        sc.typ_a = ch.i_eff_a;
        sc.derivation = "LED series mid-node (" + r.ref + "+" + led.ref + "): " + fmt_num(ch.i_eff_a) + " A";
        net_sinks[static_cast<std::size_t>(ch.mid_net)].push_back(sc);
        effective_sink_max_a[snk_pk] = ch.i_eff_a;
        effective_sink_typ_a[snk_pk] = ch.i_eff_a;
        effective_sink_info[snk_pk] = sc;
        net_total_max_a[static_cast<std::size_t>(ch.mid_net)] = ch.i_eff_a;
        net_total_typ_a[static_cast<std::size_t>(ch.mid_net)] = ch.i_eff_a;
        net_has_known_current[static_cast<std::size_t>(ch.mid_net)] = true;
    }

    // -----------------------------------------------------------------------
    // Stage 5: Ground return KCL accounting (symmetric return currents on GND)
    // -----------------------------------------------------------------------
    std::map<int, std::vector<GndPinReturn>> gnd_returns;  // gnd_net -> return pin records
    std::map<int, std::map<PinKey, GndPinReturn>> gnd_pin_map;

    auto add_gnd_return = [&](int gnd_net, const PinKey& pk, int source_rail, double inject_a,
                              double absorb_a, bool primary, const std::string& deriv) {
        if (gnd_net < 0 || !voltages[static_cast<std::size_t>(gnd_net)].is_ground) return;
        auto& rec = gnd_pin_map[gnd_net][pk];
        rec.pin = pk;
        if (rec.source_rail_net < 0) rec.source_rail_net = source_rail;
        rec.inject_a += inject_a;
        rec.absorb_a += absorb_a;
        rec.is_primary_return = rec.is_primary_return || primary;
        if (rec.derivation.empty()) rec.derivation = deriv;
        else rec.derivation += "; " + deriv;
    };

    // 5a. IC ground returns.
    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind != InferPartKind::Ic) continue;
        // Sum power-in currents drawn by this IC.
        double ic_i = 0.0;
        int main_rail = -1;
        for (const auto& pin : part.pins) {
            auto it = effective_sink_max_a.find({part.ref, pin.pad_number});
            if (it != effective_sink_max_a.end()) {
                ic_i += it->second;
                auto nit = nb.net_idx.find(pin.net_name);
                if (nit != nb.net_idx.end() && main_rail < 0) main_rail = nit->second;
            }
        }
        if (ic_i <= 0.0) continue;
        std::vector<std::pair<int, std::string>> gpins;
        for (const auto& pin : part.pins) {
            auto nit = nb.net_idx.find(pin.net_name);
            if (nit != nb.net_idx.end() && voltages[static_cast<std::size_t>(nit->second)].is_ground) {
                gpins.emplace_back(nit->second, pin.pad_number);
            }
        }
        if (gpins.empty()) continue;
        double per_pin = ic_i / static_cast<double>(gpins.size());
        for (const auto& [gn, pnum] : gpins) {
            add_gnd_return(gn, {part.ref, pnum}, main_rail, per_pin, 0.0, false,
                           "IC " + part.ref + " ground return " + fmt_num(per_pin) + " A");
        }
    }

    // 5b. LED chain ground returns.
    for (const auto& ch : led_chains) {
        if (ch.i_eff_a <= 0.0) continue;
        if (ch.led_first) {
            const auto& r = nb.parts[static_cast<std::size_t>(ch.r_part_i)];
            add_gnd_return(ch.gnd_net, {r.ref, r.pins[static_cast<std::size_t>(ch.r_rail_pin)].pad_number},
                           ch.rail_net, ch.i_eff_a, 0.0, false,
                           "LED chain (" + r.ref + ") ground return " + fmt_num(ch.i_eff_a) + " A");
        } else {
            const auto& led = nb.parts[static_cast<std::size_t>(ch.led_part_i)];
            add_gnd_return(ch.gnd_net, {led.ref, led.pins[static_cast<std::size_t>(ch.led_gnd_pin)].pad_number},
                           ch.rail_net, ch.i_eff_a, 0.0, false,
                           "LED " + led.ref + " cathode ground return " + fmt_num(ch.i_eff_a) + " A");
        }
    }

    // 5c. Direct resistive load & feedback divider ground returns.
    for (const auto& rl : r_loads) {
        if (rl.i_eff_a <= 0.0) continue;
        if (rl.is_divider && rl.divider_rbot_part_i >= 0) {
            const auto& rb = nb.parts[static_cast<std::size_t>(rl.divider_rbot_part_i)];
            for (const auto& pin : rb.pins) {
                auto nit = nb.net_idx.find(pin.net_name);
                if (nit != nb.net_idx.end() && voltages[static_cast<std::size_t>(nit->second)].is_ground) {
                    add_gnd_return(nit->second, {rb.ref, pin.pad_number}, rl.rail_net, rl.i_eff_a, 0.0, false,
                                   "feedback divider " + rb.ref + " ground return " + fmt_num(rl.i_eff_a) + " A");
                    break;
                }
            }
        } else if (!rl.is_pullup && rl.other_net >= 0 && voltages[static_cast<std::size_t>(rl.other_net)].is_ground) {
            const auto& rp = nb.parts[static_cast<std::size_t>(rl.part_i)];
            add_gnd_return(rl.other_net, {rp.ref, rp.pins[static_cast<std::size_t>(rl.other_pin)].pad_number},
                           rl.rail_net, rl.i_eff_a, 0.0, false,
                           "resistive load " + rp.ref + " ground return " + fmt_num(rl.i_eff_a) + " A");
        }
    }

    // 5d. Load connector ground returns & Primary source connector ground sinks.
    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        if (part.kind != InferPartKind::Connector) continue;
        double src_out = 0.0;
        double snk_in = 0.0;
        int snk_rail = -1;
        std::vector<std::pair<int, std::string>> gpins;

        for (const auto& pin : part.pins) {
            auto nit = nb.net_idx.find(pin.net_name);
            if (nit == nb.net_idx.end()) continue;
            int ni = nit->second;
            if (voltages[static_cast<std::size_t>(ni)].is_ground) {
                gpins.emplace_back(ni, pin.pad_number);
                continue;
            }
            PinKey pk{part.ref, pin.pad_number};
            const auto& sp = net_feed[static_cast<std::size_t>(ni)].source_pins;
            if (std::find(sp.begin(), sp.end(), pk) != sp.end() && net_has_known_current[static_cast<std::size_t>(ni)]) {
                src_out += net_total_max_a[static_cast<std::size_t>(ni)] / static_cast<double>(sp.size());
            } else {
                auto it = effective_sink_max_a.find(pk);
                if (it != effective_sink_max_a.end()) {
                    snk_in += it->second;
                    if (snk_rail < 0) snk_rail = ni;
                }
            }
        }
        if (gpins.empty()) continue;
        if (src_out > 0.0) {
            double per = src_out / static_cast<double>(gpins.size());
            for (const auto& [gn, pnum] : gpins) {
                add_gnd_return(gn, {part.ref, pnum}, -1, 0.0, per, true,
                               "primary source connector " + part.ref + " ground return sink " + fmt_num(per) + " A");
            }
        }
        if (snk_in > 0.0) {
            double per = snk_in / static_cast<double>(gpins.size());
            for (const auto& [gn, pnum] : gpins) {
                add_gnd_return(gn, {part.ref, pnum}, snk_rail, per, 0.0, false,
                               "load connector " + part.ref + " ground return " + fmt_num(per) + " A");
            }
        }
    }

    // 5e. Regulator ground pins (LDO injects I_q; Buck low-side FET absorbs I_out - I_in).
    for (const auto& reg : regulators) {
        if (!reg.has_out_current || reg.gnd_net < 0 || reg.gnd_pin < 0) continue;
        const auto& rpart = nb.parts[static_cast<std::size_t>(reg.part_i)];
        PinKey gpk{rpart.ref, rpart.pins[static_cast<std::size_t>(reg.gnd_pin)].pad_number};
        if (reg.is_switching) {
            double local_ret = std::max(0.0, reg.i_out_max_a - reg.i_in_max_a);
            if (local_ret > 0.0) {
                add_gnd_return(reg.gnd_net, gpk, reg.vout_net, 0.0, local_ret, reg.vin_net < 0,
                               "buck regulator " + rpart.ref + " synchronous low-side return " + fmt_num(local_ret) + " A");
            }
        } else {
            double iq = rpart.ratings.i_quiescent_a.value_or(0.0);
            if (reg.vin_net < 0) {
                // Standalone LDO (no input source modeled): LDO GND is the primary return root.
                add_gnd_return(reg.gnd_net, gpk, reg.vout_net, 0.0, reg.i_out_max_a, true,
                               "standalone regulator " + rpart.ref + " ground return root " + fmt_num(reg.i_out_max_a) + " A");
            } else if (iq > 0.0) {
                add_gnd_return(reg.gnd_net, gpk, reg.vin_net, iq, 0.0, false,
                               "LDO " + rpart.ref + " quiescent ground current " + fmt_num(iq) + " A");
            }
        }
    }

    // -----------------------------------------------------------------------
    // Stage 6: Emit PadCurrentBound records (canonical sorted order)
    // -----------------------------------------------------------------------
    for (int ni = 0; ni < num_nets; ++ni) {
        const auto& net = nb.nets[static_cast<std::size_t>(ni)];
        const auto& nf = net_feed[static_cast<std::size_t>(ni)];
        const bool is_gnd = voltages[static_cast<std::size_t>(ni)].is_ground;

        for (const auto& pk : net.pins) {
            PadCurrentBound pb;
            pb.net_name = net.name;
            pb.part_ref = pk.first;
            pb.pad_number = pk.second;
            pb.upstream_limiters = nf.upstream_limiters;
            pb.tightest_limiter = nf.tightest_limiter;

            auto loc = nb.pin_loc.find(pk);
            const InferCircuitPart* part = nullptr;
            const InferCircuitPin* pin = nullptr;
            if (loc != nb.pin_loc.end()) {
                part = &nb.parts[static_cast<std::size_t>(loc->second.first)];
                pin = &part->pins[static_cast<std::size_t>(loc->second.second)];
            }

            if (is_gnd) {
                pb.role = InferPadCurrentRole::GroundReturn;
                auto git = gnd_pin_map.find(ni);
                if (git != gnd_pin_map.end()) {
                    auto pit = git->second.find(pk);
                    if (pit != git->second.end()) {
                        double mag = std::max(pit->second.inject_a, pit->second.absorb_a);
                        pb.max_a = mag;
                        pb.confidence = InferConfidenceKind::UpperBound;
                        pb.derivation = pit->second.derivation;
                    } else if (part && part->kind == InferPartKind::Capacitor) {
                        pb.role = InferPadCurrentRole::SignalPassive;
                        pb.max_a = 0.0;
                        pb.confidence = InferConfidenceKind::UpperBound;
                        pb.derivation = "decoupling capacitor ground pad (0 A DC)";
                    } else {
                        pb.derivation = "ground pad with no inferred return current";
                    }
                } else {
                    pb.derivation = "ground net with no inferred power loads";
                }
            } else {
                const bool is_src = std::find(nf.source_pins.begin(), nf.source_pins.end(), pk) != nf.source_pins.end();
                auto sit = effective_sink_info.find(pk);
                if (is_src) {
                    const bool is_bridge_pin = part && bridge_parts.count(loc->second.first) > 0;
                    pb.role = is_bridge_pin ? InferPadCurrentRole::SeriesPassThrough : InferPadCurrentRole::Source;
                    if (net_has_known_current[static_cast<std::size_t>(ni)]) {
                        double share = net_total_max_a[static_cast<std::size_t>(ni)] /
                                       static_cast<double>(nf.source_pins.size());
                        pb.max_a = share;
                        if (net_total_typ_a[static_cast<std::size_t>(ni)].has_value()) {
                            pb.typical_a = *net_total_typ_a[static_cast<std::size_t>(ni)] /
                                           static_cast<double>(nf.source_pins.size());
                        }
                        pb.confidence = InferConfidenceKind::UpperBound;
                        pb.derivation = "source pad feeding " + net.name + ": " + fmt_num(share) + " A";
                        if (nf.tightest_limiter.has_value()) {
                            pb.derivation += " (tightest upstream limiter: " + nf.tightest_limiter->part_ref +
                                             " " + fmt_num(nf.tightest_limiter->limit_a) + " A)";
                        }
                    } else {
                        pb.derivation = "source pad on " + net.name + " with no known downstream load";
                    }
                } else if (sit != effective_sink_info.end()) {
                    const bool is_bridge_pin = (sit->second.bridge_idx >= 0);
                    pb.role = is_bridge_pin ? InferPadCurrentRole::SeriesPassThrough : InferPadCurrentRole::Sink;
                    pb.max_a = sit->second.max_a;
                    pb.typical_a = sit->second.typ_a;
                    pb.tightest_limiter = sit->second.limiter;
                    pb.confidence = InferConfidenceKind::UpperBound;
                    pb.derivation = sit->second.derivation;
                    pb.assumptions = sit->second.assumptions;
                } else if (part && (part->kind == InferPartKind::Capacitor || part->kind == InferPartKind::TestPoint)) {
                    pb.role = InferPadCurrentRole::SignalPassive;
                    if (net_has_known_current[static_cast<std::size_t>(ni)]) {
                        pb.max_a = 0.0;
                        pb.confidence = InferConfidenceKind::UpperBound;
                        pb.derivation = "passive/decoupling pad on " + net.name + " (0 A DC)";
                    } else {
                        pb.derivation = "passive pad on uncharacterized net";
                    }
                } else if (pin && pin->role == InferPinRole::Signal) {
                    pb.role = InferPadCurrentRole::SignalPassive;
                    pb.derivation = "signal pin (no DC power current inferred)";
                } else {
                    pb.role = InferPadCurrentRole::Unknown;
                    pb.derivation = "insufficient part rating/circuit data";
                }
            }
            report.pad_bounds.push_back(std::move(pb));
        }
    }

    // -----------------------------------------------------------------------
    // Stage 7: Per-connection / per-branch tree accumulation
    // -----------------------------------------------------------------------
    // Index board-wide explicit tree edges by net name.
    std::map<std::string, std::vector<InferNetTreeEdge>> opt_trees;
    for (const auto& e : opt.explicit_tree_edges) {
        if (!e.net_name.empty()) opt_trees[e.net_name].push_back(e);
    }

    for (int ni = 0; ni < num_nets; ++ni) {
        const auto& net = nb.nets[static_cast<std::size_t>(ni)];
        const int n = static_cast<int>(net.pins.size());
        if (n < 2) continue;

        const bool is_gnd = voltages[static_cast<std::size_t>(ni)].is_ground;
        const auto& nf = net_feed[static_cast<std::size_t>(ni)];

        // Choose canonical root index for the net's spanning tree.
        int root_idx = 0;
        if (is_gnd) {
            auto git = gnd_pin_map.find(ni);
            if (git != gnd_pin_map.end()) {
                for (int i = 0; i < n; ++i) {
                    auto pit = git->second.find(net.pins[static_cast<std::size_t>(i)]);
                    if (pit != git->second.end() && pit->second.is_primary_return) {
                        root_idx = i;
                        break;
                    }
                }
            }
        } else if (!nf.source_pins.empty()) {
            for (int i = 0; i < n; ++i) {
                if (net.pins[static_cast<std::size_t>(i)] == nf.source_pins.front()) {
                    root_idx = i;
                    break;
                }
            }
        }

        // Build adjacency list from explicit tree (if valid) or deterministic Prim MST.
        std::vector<std::vector<int>> adj(static_cast<std::size_t>(n));
        bool used_explicit = false;
        const std::vector<InferNetTreeEdge>* exp_edges = nullptr;
        if (!net.explicit_tree.empty()) {
            exp_edges = &net.explicit_tree;
        } else {
            auto it = opt_trees.find(net.name);
            if (it != opt_trees.end()) exp_edges = &it->second;
        }
        if (exp_edges && build_explicit_tree_adj(net, *exp_edges, adj)) {
            used_explicit = true;
        } else {
            auto mst = build_prim_mst(nb, net, root_idx);
            for (const auto& [u, v] : mst) {
                adj[static_cast<std::size_t>(u)].push_back(v);
                adj[static_cast<std::size_t>(v)].push_back(u);
            }
        }
        for (auto& nbrs : adj) std::sort(nbrs.begin(), nbrs.end());

        // BFS from `root_idx` to orient parent -> child edges and compute post-order traversal.
        std::vector<int> parent(static_cast<std::size_t>(n), -1);
        std::vector<int> order;
        order.reserve(static_cast<std::size_t>(n));
        std::queue<int> q;
        q.push(root_idx);
        parent[static_cast<std::size_t>(root_idx)] = root_idx;
        while (!q.empty()) {
            int u = q.front();
            q.pop();
            order.push_back(u);
            for (int v : adj[static_cast<std::size_t>(u)]) {
                if (parent[static_cast<std::size_t>(v)] == -1) {
                    parent[static_cast<std::size_t>(v)] = u;
                    q.push(v);
                }
            }
        }

        // Collect subtree nodes for every node `v` (bottom-up).
        std::vector<std::vector<int>> subtree_nodes(static_cast<std::size_t>(n));
        for (int oi = static_cast<int>(order.size()) - 1; oi >= 0; --oi) {
            int u = order[static_cast<std::size_t>(oi)];
            subtree_nodes[static_cast<std::size_t>(u)].push_back(u);
            int p = parent[static_cast<std::size_t>(u)];
            if (p != u && p >= 0) {
                auto& dst = subtree_nodes[static_cast<std::size_t>(p)];
                const auto& src = subtree_nodes[static_cast<std::size_t>(u)];
                dst.insert(dst.end(), src.begin(), src.end());
            }
        }

        // Emit one BranchCurrentEstimate per oriented tree edge (parent[v] -> v).
        for (int oi = 1; oi < static_cast<int>(order.size()); ++oi) {
            int v = order[static_cast<std::size_t>(oi)];
            int u = parent[static_cast<std::size_t>(v)];
            const PinKey& pu = net.pins[static_cast<std::size_t>(u)];
            const PinKey& pv = net.pins[static_cast<std::size_t>(v)];

            BranchCurrentEstimate br;
            br.net_name = net.name;
            br.from_ref = pu.first;
            br.from_pin = pu.second;
            br.to_ref = pv.first;
            br.to_pin = pv.second;
            br.from_explicit_tree = used_explicit;
            br.is_ground_return = is_gnd;

            if (is_gnd) {
                auto git = gnd_pin_map.find(ni);
                if (git != gnd_pin_map.end() && !git->second.empty()) {
                    // Group subtree return injections by originating rail (capped by rail total),
                    // minus any local return absorbers (such as buck synchronous low-side GND) inside the subtree.
                    std::map<int, double> rail_inject;
                    double ungrouped_inject = 0.0;
                    double local_absorb = 0.0;
                    bool has_any = false;
                    for (int node_i : subtree_nodes[static_cast<std::size_t>(v)]) {
                        const PinKey& pk = net.pins[static_cast<std::size_t>(node_i)];
                        auto pit = git->second.find(pk);
                        if (pit == git->second.end()) continue;
                        has_any = true;
                        if (pit->second.inject_a > 0.0) {
                            if (pit->second.source_rail_net >= 0) {
                                rail_inject[pit->second.source_rail_net] += pit->second.inject_a;
                            } else {
                                ungrouped_inject += pit->second.inject_a;
                            }
                            br.downstream_sinks.push_back(pad_key_str(pk.first, pk.second));
                        }
                        if (pit->second.absorb_a > 0.0 && !pit->second.is_primary_return) {
                            local_absorb += pit->second.absorb_a;
                        }
                    }
                    std::sort(br.downstream_sinks.begin(), br.downstream_sinks.end());
                    if (has_any) {
                        double total_in = ungrouped_inject;
                        for (const auto& [rnet, sum_i] : rail_inject) {
                            double cap = net_has_known_current[static_cast<std::size_t>(rnet)]
                                             ? net_total_max_a[static_cast<std::size_t>(rnet)]
                                             : sum_i;
                            total_in += std::min(sum_i, cap);
                        }
                        double branch_i = std::abs(total_in - local_absorb);
                        br.max_a = branch_i;
                        br.confidence = InferConfidenceKind::UpperBound;
                        br.derivation = "ground return subtree sum: " + fmt_num(branch_i) + " A (" +
                                        std::to_string(br.downstream_sinks.size()) + " returning load pad(s))";
                    } else {
                        br.max_a = 0.0;
                        br.confidence = InferConfidenceKind::UpperBound;
                        br.derivation = "ground branch with no DC returning loads (0 A DC)";
                    }
                } else {
                    br.confidence = InferConfidenceKind::Unknown;
                    br.derivation = "ground net has no inferred power return currents";
                }
            } else if (net_has_known_current[static_cast<std::size_t>(ni)]) {
                double sum_max = 0.0;
                double sum_typ = 0.0;
                bool has_sink = false;
                bool all_typ = true;
                const PinKey* unknown_load = nullptr;
                for (int node_i : subtree_nodes[static_cast<std::size_t>(v)]) {
                    const PinKey& pk = net.pins[static_cast<std::size_t>(node_i)];
                    if (unknown_loads.contains(pk)) unknown_load = &pk;
                    auto sit = effective_sink_max_a.find(pk);
                    if (sit == effective_sink_max_a.end()) continue;
                    has_sink = true;
                    sum_max += sit->second;
                    br.downstream_sinks.push_back(pad_key_str(pk.first, pk.second));
                    auto tit = effective_sink_typ_a.find(pk);
                    if (tit != effective_sink_typ_a.end() && tit->second.has_value()) {
                        sum_typ += *tit->second;
                    } else {
                        all_typ = false;
                    }
                }
                std::sort(br.downstream_sinks.begin(), br.downstream_sinks.end());
                if (unknown_load) {
                    // A known tap cannot bound a shared feed if another load has no rating.
                    br.derivation = "unknown load current at " + pad_key_str(unknown_load->first, unknown_load->second);
                } else if (has_sink) {
                    double capped = sum_max;
                    bool was_capped = false;
                    if (nf.tightest_limiter.has_value() && capped > nf.tightest_limiter->limit_a + 1e-12) {
                        capped = nf.tightest_limiter->limit_a;
                        was_capped = true;
                    }
                    br.max_a = capped;
                    if (all_typ) br.typical_a = std::min(sum_typ, capped);
                    br.governing_limiter = nf.tightest_limiter;
                    br.confidence = InferConfidenceKind::UpperBound;
                    br.derivation = "subtree sink sum (" + std::to_string(br.downstream_sinks.size()) +
                                    " sink(s)): " + fmt_num(sum_max) + " A";
                    if (was_capped) {
                        br.derivation += " -> capped by " + nf.tightest_limiter->part_ref + " (" +
                                         fmt_num(capped) + " A)";
                    }
                } else {
                    br.max_a = 0.0;
                    br.confidence = InferConfidenceKind::UpperBound;
                    br.derivation = "decoupling / passive-only branch on " + net.name + " (0 A DC)";
                }
            } else {
                br.confidence = InferConfidenceKind::Unknown;
                br.derivation = "unknown branch current (no part ratings or overrides on " + net.name + ")";
            }

            report.branches.push_back(std::move(br));
        }
    }

    // Apply user branch/net current overrides.
    for (const auto& ov : opt.current_overrides) {
        if (!is_finite_nonneg(ov.current_max_a)) continue;
        const bool whole_net = ov.from_ref.empty() && ov.to_ref.empty();
        for (auto& br : report.branches) {
            if (br.net_name != ov.net_name) continue;
            if (!whole_net && !edge_matches(br, ov.net_name, ov.from_ref, ov.from_pin, ov.to_ref, ov.to_pin)) {
                continue;
            }
            br.max_a = ov.current_max_a;
            br.typical_a = ov.current_typical_a;
            br.confidence = InferConfidenceKind::UserOverride;
            br.governing_limiter = CurrentLimiterRef{
                "USER", "explicit_override", ov.current_max_a,
                ov.note.empty() ? "user current override" : ov.note};
            br.derivation = "user override: " + fmt_num(ov.current_max_a) + " A" +
                            (ov.note.empty() ? "" : (" (" + ov.note + ")"));
        }
    }

    // -----------------------------------------------------------------------
    // Stage 8: Per-part power dissipation model
    // -----------------------------------------------------------------------
    std::map<std::string, InferPowerOverride> power_ov_map;
    for (const auto& ov : opt.power_overrides) {
        if (is_finite_nonneg(ov.power_max_w)) power_ov_map[ov.part_ref] = ov;
    }

    // Quick lookup maps from part index to regulator / bridge / led / rload records.
    std::map<int, const RegulatorInfo*> part_to_reg;
    for (const auto& reg : regulators) part_to_reg[reg.part_i] = &reg;
    std::map<int, const SeriesBridge*> part_to_bridge;
    for (const auto& br : bridges) part_to_bridge[br.part_i] = &br;
    std::map<int, const LedChain*> part_to_led_chain;
    for (const auto& ch : led_chains) {
        part_to_led_chain[ch.led_part_i] = &ch;
        part_to_led_chain[ch.r_part_i] = &ch;
    }
    std::map<int, const ResistiveLoad*> part_to_rload;
    for (const auto& rl : r_loads) {
        part_to_rload[rl.part_i] = &rl;
        if (rl.is_divider && rl.divider_rbot_part_i >= 0) {
            part_to_rload[rl.divider_rbot_part_i] = &rl;
        }
    }
    std::map<int, const RegulatorInfo*> ind_to_buck;
    for (const auto& reg : regulators) {
        if (reg.inductor_part_i >= 0) ind_to_buck[reg.inductor_part_i] = &reg;
    }

    for (int pi = 0; pi < num_parts; ++pi) {
        const auto& part = nb.parts[static_cast<std::size_t>(pi)];
        PartPowerEstimate pe;
        pe.part_ref = part.ref;
        pe.part_value = part.value;
        pe.kind = part.kind;

        PowerInputs inputs;
        inputs.footprint = part.footprint_power;

        // Check explicit user power override first.
        auto pov = power_ov_map.find(part.ref);
        if (pov != power_ov_map.end()) {
            inputs.caller_w = pov->second.power_max_w;
            pe.operating_power = resolve_operating_power(part.ref, std::move(inputs));
            pe.confidence = InferConfidenceKind::UserOverride;
            pe.power_max_w = pov->second.power_max_w;
            pe.power_typical_w = pov->second.power_typical_w;
            pe.uncertainty_pct = 0.0;
            pe.is_upper_bound = false;
            pe.derivation = "user override: " + fmt_num(pov->second.power_max_w) + " W" +
                            (pov->second.note.empty() ? "" : (" (" + pov->second.note + ")"));
            report.part_powers.push_back(std::move(pe));
            continue;
        }

        if (part.kind == InferPartKind::LinearRegulator) {
            auto rit = part_to_reg.find(pi);
            if (rit != part_to_reg.end() && rit->second->has_out_current &&
                rit->second->vin_net >= 0 && rit->second->vout_net >= 0) {
                const auto& reg = *rit->second;
                const auto& vin_v = voltages[static_cast<std::size_t>(reg.vin_net)].voltage_v;
                const auto& vout_v = voltages[static_cast<std::size_t>(reg.vout_net)].voltage_v;
                if (vin_v.has_value() && vout_v.has_value()) {
                    const double drop = std::max(0.0, std::abs(*vin_v) - std::abs(*vout_v));
                    const double iq = part.ratings.i_quiescent_a.value_or(0.0);
                    const double p_max = drop * reg.i_out_max_a + std::abs(*vin_v) * iq;
                    pe.power_max_w = p_max;
                    if (reg.i_out_typ_a.has_value()) {
                        pe.power_typical_w = drop * (*reg.i_out_typ_a) + std::abs(*vin_v) * iq;
                    }
                    pe.confidence = InferConfidenceKind::Estimate;
                    pe.is_upper_bound = true;
                    pe.uncertainty_pct = opt.default_power_uncertainty_pct;
                    pe.derivation = "linear LDO: (V_in=" + fmt_num(std::abs(*vin_v)) + " V - V_out=" +
                                    fmt_num(std::abs(*vout_v)) + " V) * I_out=" + fmt_num(reg.i_out_max_a) +
                                    " A + V_in * I_q=" + fmt_num(iq) + " A = " + fmt_num(p_max) + " W";
                    pe.assumptions.push_back("steady-state linear pass dissipation from upper-bound load current");
                }
            }
        } else if (part.kind == InferPartKind::SwitchingRegulator) {
            auto rit = part_to_reg.find(pi);
            if (rit != part_to_reg.end() && rit->second->has_out_current && rit->second->vout_net >= 0) {
                const auto& reg = *rit->second;
                const auto& vout_v = voltages[static_cast<std::size_t>(reg.vout_net)].voltage_v;
                if (vout_v.has_value() && is_finite_pos(std::abs(*vout_v))) {
                    const double eta = part.ratings.efficiency.value_or(opt.default_switching_efficiency);
                    const double p_out_max = std::abs(*vout_v) * reg.i_out_max_a;
                    const double p_loss_max = p_out_max * (1.0 / eta - 1.0);
                    pe.power_max_w = p_loss_max;
                    if (reg.i_out_typ_a.has_value()) {
                        double p_out_typ = std::abs(*vout_v) * (*reg.i_out_typ_a);
                        pe.power_typical_w = p_out_typ * (1.0 / eta - 1.0);
                    }
                    pe.confidence = InferConfidenceKind::Estimate;
                    pe.is_upper_bound = false;
                    pe.uncertainty_pct = opt.default_power_uncertainty_pct;
                    pe.missing_switching_loss_term = !part.ratings.switching_freq_hz.has_value();
                    pe.derivation = "switching regulator loss: P_out=" + fmt_num(p_out_max) +
                                    " W * (1/eta - 1) at eta=" + fmt_num(eta) + " -> " + fmt_num(p_loss_max) + " W";
                    if (pe.missing_switching_loss_term) {
                        pe.assumptions.push_back(
                            "switching frequency unknown; frequency-dependent switching loss approximated by efficiency eta");
                    }
                    if (!part.ratings.efficiency.has_value()) {
                        pe.assumptions.push_back("default switching efficiency eta=" + fmt_num(eta));
                    }
                }
            }
        } else if (part.kind == InferPartKind::Inductor || part.kind == InferPartKind::FerriteBead) {
            std::optional<double> r_ohm = part.ratings.dcr_ohm.has_value() ? part.ratings.dcr_ohm : part.ratings.resistance_ohm;
            std::optional<double> i_max;
            std::optional<double> i_typ;
            auto bit = ind_to_buck.find(pi);
            if (bit != ind_to_buck.end() && bit->second->has_out_current) {
                i_max = bit->second->i_out_max_a;
                i_typ = bit->second->i_out_typ_a;
            } else {
                auto sbit = part_to_bridge.find(pi);
                if (sbit != part_to_bridge.end() && sbit->second->has_current) {
                    i_max = sbit->second->eff_current_max_a;
                    i_typ = sbit->second->eff_current_typ_a;
                }
            }
            if (i_max.has_value() && r_ohm.has_value() && is_finite_pos(*r_ohm)) {
                double p_max = (*i_max) * (*i_max) * (*r_ohm);
                pe.power_max_w = p_max;
                if (i_typ.has_value()) pe.power_typical_w = (*i_typ) * (*i_typ) * (*r_ohm);
                pe.confidence = InferConfidenceKind::UpperBound;
                pe.is_upper_bound = true;
                pe.uncertainty_pct = 10.0;
                pe.derivation = "inductor/bead DCR loss: I^2 * R = (" + fmt_num(*i_max) + " A)^2 * " +
                                fmt_num(*r_ohm) + " ohm = " + fmt_num(p_max) + " W";
                pe.assumptions.push_back("DC copper DCR loss only (AC core loss not modeled without frequency/ripple)");
            } else if (i_max.has_value()) {
                pe.derivation = "current known (" + fmt_num(*i_max) + " A), DCR unknown; power dissipation unknown";
            }
        } else if (part.kind == InferPartKind::Mosfet) {
            auto sbit = part_to_bridge.find(pi);
            if (sbit != part_to_bridge.end() && sbit->second->has_current) {
                double i_max = sbit->second->eff_current_max_a;
                if (part.ratings.rds_on_ohm.has_value() && is_finite_pos(*part.ratings.rds_on_ohm)) {
                    double rds = *part.ratings.rds_on_ohm;
                    double p_max = i_max * i_max * rds;
                    pe.power_max_w = p_max;
                    if (sbit->second->eff_current_typ_a.has_value()) {
                        double it = *sbit->second->eff_current_typ_a;
                        pe.power_typical_w = it * it * rds;
                    }
                    pe.confidence = InferConfidenceKind::UpperBound;
                    pe.is_upper_bound = true;
                    pe.uncertainty_pct = opt.default_power_uncertainty_pct;
                    pe.missing_switching_loss_term = !part.ratings.switching_freq_hz.has_value();
                    pe.derivation = "MOSFET conduction loss: I^2 * Rds_on = (" + fmt_num(i_max) + " A)^2 * " +
                                    fmt_num(rds) + " ohm = " + fmt_num(p_max) + " W";
                    if (pe.missing_switching_loss_term) {
                        pe.assumptions.push_back("static conduction loss only (switching frequency not specified)");
                    }
                } else {
                    pe.derivation = "MOSFET current known (" + fmt_num(i_max) + " A), Rds_on unknown";
                }
            }
        } else if (part.kind == InferPartKind::Fuse) {
            auto sbit = part_to_bridge.find(pi);
            if (sbit != part_to_bridge.end() && sbit->second->has_current) {
                double i_max = sbit->second->eff_current_max_a;
                if (part.ratings.resistance_ohm.has_value() && is_finite_pos(*part.ratings.resistance_ohm)) {
                    double r = *part.ratings.resistance_ohm;
                    double p_max = i_max * i_max * r;
                    pe.power_max_w = p_max;
                    pe.confidence = InferConfidenceKind::UpperBound;
                    pe.is_upper_bound = true;
                    pe.uncertainty_pct = 15.0;
                    pe.derivation = "fuse resistive loss: I^2 * R = (" + fmt_num(i_max) + " A)^2 * " +
                                    fmt_num(r) + " ohm = " + fmt_num(p_max) + " W";
                } else {
                    pe.derivation = "fuse current known (" + fmt_num(i_max) + " A), cold resistance not specified";
                }
            }
        } else if (part.kind == InferPartKind::Resistor) {
            double i_max = 0.0;
            bool has_i = false;
            auto sbit = part_to_bridge.find(pi);
            auto lit = part_to_led_chain.find(pi);
            auto rlit = part_to_rload.find(pi);
            if (sbit != part_to_bridge.end() && sbit->second->has_current) {
                i_max = sbit->second->eff_current_max_a;
                has_i = true;
            } else if (lit != part_to_led_chain.end()) {
                i_max = lit->second->i_eff_a;
                has_i = true;
            } else if (rlit != part_to_rload.end()) {
                i_max = rlit->second->i_eff_a;
                has_i = true;
            }
            if (has_i && part.ratings.resistance_ohm.has_value() && is_finite_pos(*part.ratings.resistance_ohm)) {
                double r = *part.ratings.resistance_ohm;
                double p_max = i_max * i_max * r;
                pe.power_max_w = p_max;
                if (rlit == part_to_rload.end() || !rlit->second->is_pullup) pe.power_typical_w = p_max;
                pe.confidence = InferConfidenceKind::UpperBound;
                pe.is_upper_bound = true;
                pe.uncertainty_pct = part.ratings.resistance_tol_pct.value_or(opt.default_resistor_tol_pct);
                pe.derivation = "resistor Joule loss: I^2 * R = (" + fmt_num(i_max) + " A)^2 * " +
                                fmt_num(r) + " ohm = " + fmt_num(p_max) + " W";
            }
        } else if (part.kind == InferPartKind::Led || part.kind == InferPartKind::Diode) {
            double i_max = 0.0;
            bool has_i = false;
            auto lit = part_to_led_chain.find(pi);
            auto sbit = part_to_bridge.find(pi);
            if (lit != part_to_led_chain.end()) {
                i_max = lit->second->i_eff_a;
                has_i = true;
            } else if (sbit != part_to_bridge.end() && sbit->second->has_current) {
                i_max = sbit->second->eff_current_max_a;
                has_i = true;
            }
            if (has_i && part.ratings.v_f_v.has_value() && is_finite_pos(*part.ratings.v_f_v)) {
                double vf = *part.ratings.v_f_v;
                double p_max = vf * i_max;
                pe.power_max_w = p_max;
                pe.power_typical_w = p_max;
                pe.confidence = InferConfidenceKind::UpperBound;
                pe.is_upper_bound = true;
                pe.uncertainty_pct = 10.0;
                pe.derivation = "diode/LED forward loss: V_f=" + fmt_num(vf) + " V * I=" +
                                fmt_num(i_max) + " A = " + fmt_num(p_max) + " W";
            }
        } else if (part.kind == InferPartKind::Ic) {
            if (part.ratings.p_max_w.has_value() && is_finite_pos(*part.ratings.p_max_w)) {
                pe.power_max_w = *part.ratings.p_max_w;
                pe.power_typical_w = part.ratings.p_typical_w;
                pe.confidence = InferConfidenceKind::Estimate;
                pe.is_upper_bound = true;
                pe.uncertainty_pct = opt.default_power_uncertainty_pct;
                pe.derivation = "IC explicit p_max=" + fmt_num(*part.ratings.p_max_w) + " W";
            } else {
                double p_max = 0.0;
                double p_typ = 0.0;
                bool has_any = false;
                bool all_typ = true;
                for (const auto& pin : part.pins) {
                    auto nit = nb.net_idx.find(pin.net_name);
                    if (nit == nb.net_idx.end()) continue;
                    const auto& vr = voltages[static_cast<std::size_t>(nit->second)].voltage_v;
                    if (!vr.has_value() || !is_finite_pos(std::abs(*vr))) continue;
                    auto sit = effective_sink_max_a.find({part.ref, pin.pad_number});
                    if (sit == effective_sink_max_a.end()) continue;
                    has_any = true;
                    p_max += std::abs(*vr) * sit->second;
                    auto tit = effective_sink_typ_a.find({part.ref, pin.pad_number});
                    if (tit != effective_sink_typ_a.end() && tit->second.has_value()) {
                        p_typ += std::abs(*vr) * (*tit->second);
                    } else {
                        all_typ = false;
                    }
                }
                if (has_any) {
                    pe.power_max_w = p_max;
                    if (all_typ) pe.power_typical_w = p_typ;
                    pe.confidence = InferConfidenceKind::Estimate;
                    pe.is_upper_bound = true;
                    pe.uncertainty_pct = opt.default_power_uncertainty_pct;
                    pe.derivation = "IC supply power sum(V_rail * I_sink) = " + fmt_num(p_max) + " W";
                    pe.assumptions.push_back("upper bound assuming full supply current dissipated on-die");
                }
            }
        }

        if (pe.confidence == InferConfidenceKind::Unknown && pe.derivation.empty()) {
            pe.derivation = "insufficient part/circuit data to infer power dissipation";
        }
        inputs.inferred_max_w = pe.power_max_w;
        pe.operating_power = resolve_operating_power(part.ref, std::move(inputs));
        report.part_powers.push_back(std::move(pe));
    }

    // -----------------------------------------------------------------------
    // Stage 9: Finalize summary counts & provenance
    // -----------------------------------------------------------------------
    report.voltages = std::move(voltages);

    for (const auto& v : report.voltages) {
        if (v.source == InferVoltageSource::Unknown) ++report.unknown_voltage_count;
        else ++report.known_voltage_count;
    }
    for (const auto& br : report.branches) {
        if (br.confidence == InferConfidenceKind::Unknown) ++report.unknown_branch_count;
        else ++report.known_branch_count;
    }
    for (const auto& pp : report.part_powers) {
        if (pp.confidence == InferConfidenceKind::Unknown) ++report.unknown_power_count;
        else ++report.known_power_count;
    }

    report.unknown_count = report.unknown_voltage_count + report.unknown_branch_count + report.unknown_power_count;
    report.has_inferred_data = (report.known_branch_count > 0 || report.known_power_count > 0);
    const bool has_fields = std::any_of(report.part_powers.begin(), report.part_powers.end(),
        [](const auto& p) { return !p.operating_power.inputs.footprint.fields.empty(); });
    if (has_fields) {
        report.notes.push_back("Power counts describe estimates. See operating_power for the selected load.");
    } else if (!report.has_inferred_data) {
        report.notes.push_back("no part ratings or overrides produced inferred currents/powers; routes remain unchanged");
    }

    return report;
}

// ---------------------------------------------------------------------------
// Independent validation & underestimate audit
// ---------------------------------------------------------------------------

CurrentInferAuditReport audit_current_inference(
    const CurrentInferReport& report,
    const std::vector<BranchCurrentGroundTruth>& branch_truth,
    const std::vector<PartPowerGroundTruth>& power_truth,
    double rel_tol) {
    CurrentInferAuditReport audit;
    const double tol = is_finite_nonneg(rel_tol) ? rel_tol : 1e-6;

    std::vector<double> branch_ratios;
    std::set<const BranchCurrentEstimate*> matched;
    audit.unknown_branch_count = report.unknown_branch_count;
    for (const auto& gt : branch_truth) {
        ++audit.branch_checked_count;
        BranchAuditEntry e;
        e.net_name = gt.net_name;
        e.from_ref = gt.from_ref;
        e.from_pin = gt.from_pin;
        e.to_ref = gt.to_ref;
        e.to_pin = gt.to_pin;
        e.expected_current_a = gt.expected_current_a;
        e.source_note = gt.source_note;

        const BranchCurrentEstimate* br =
            report.find_branch(gt.net_name, gt.from_ref, gt.from_pin, gt.to_ref, gt.to_pin);
        if (br) {
            e.confidence = br->confidence;
            e.governing_limiter = br->governing_limiter;
            e.derivation = br->derivation;
            if (br->confidence != InferConfidenceKind::Unknown && br->max_a && is_finite_nonneg(*br->max_a)) {
                e.inferred_current_a = br->max_a;
            }
        }
        if (!br) {
            e.cause = "branch not present in inferred spanning tree";
        } else if (!matched.insert(br).second) {
            e.cause = "duplicate branch reference";
        } else if (!is_finite_nonneg(gt.expected_current_a)) {
            e.cause = "invalid reference current";
        } else if (!e.inferred_current_a) {
            e.cause = "inferred branch is Unknown (" + br->derivation + ")";
        }
        if (!e.cause.empty()) {
            e.is_missing = true;
            ++audit.branch_missing_count;
            audit.underestimates.push_back(
                "MISSING branch " + gt.net_name + " (" + pad_key_str(gt.from_ref, gt.from_pin) +
                " -> " + pad_key_str(gt.to_ref, gt.to_pin) + "): " + e.cause);
        } else {
            if (gt.expected_current_a > 0.0) {
                e.overestimate_ratio = (*br->max_a) / gt.expected_current_a;
                if (std::isfinite(*e.overestimate_ratio)) branch_ratios.push_back(*e.overestimate_ratio);
            }
            const double margin = tol * gt.expected_current_a;
            if (*br->max_a + margin < gt.expected_current_a) {
                e.is_underestimate = true;
                e.cause = "inferred " + fmt_num(*br->max_a) + " A < expected " +
                          fmt_num(gt.expected_current_a) + " A (" + br->derivation + ")";
                ++audit.branch_underestimate_count;
                audit.underestimates.push_back(
                    "UNDERESTIMATE branch " + gt.net_name + " (" + pad_key_str(gt.from_ref, gt.from_pin) +
                    " -> " + pad_key_str(gt.to_ref, gt.to_pin) + "): " + e.cause);
            }
        }
        audit.branch_entries.push_back(std::move(e));
    }
    audit.unreferenced_branch_count = report.branches.size() - matched.size();

    std::vector<double> power_ratios;
    for (const auto& gt : power_truth) {
        ++audit.power_checked_count;
        PartPowerAuditEntry e;
        e.part_ref = gt.part_ref;
        e.expected_power_w = gt.expected_power_w;

        const PartPowerEstimate* pp = report.find_part_power(gt.part_ref);
        if (!pp || !pp->power_max_w.has_value() || pp->confidence == InferConfidenceKind::Unknown) {
            e.is_missing = true;
            e.cause = pp ? ("inferred part power is Unknown (" + pp->derivation + ")")
                         : "part not present in report";
            ++audit.power_missing_count;
            audit.underestimates.push_back("MISSING part power " + gt.part_ref + ": " + e.cause);
        } else {
            e.inferred_power_w = *pp->power_max_w;
            if (gt.expected_power_w > 0.0) {
                e.overestimate_ratio = (*pp->power_max_w) / gt.expected_power_w;
                power_ratios.push_back(*e.overestimate_ratio);
            } else {
                e.overestimate_ratio = (*pp->power_max_w <= tol) ? 1.0 : std::numeric_limits<double>::infinity();
            }
            const double margin = tol * std::max(1.0, std::abs(gt.expected_power_w));
            if (*pp->power_max_w + margin < gt.expected_power_w) {
                e.is_underestimate = true;
                e.cause = "inferred " + fmt_num(*pp->power_max_w) + " W < expected " +
                          fmt_num(gt.expected_power_w) + " W (" + pp->derivation + ")";
                ++audit.power_underestimate_count;
                audit.underestimates.push_back("UNDERESTIMATE part power " + gt.part_ref + ": " + e.cause);
            }
        }
        audit.power_entries.push_back(std::move(e));
    }

    if (!branch_ratios.empty()) {
        std::sort(branch_ratios.begin(), branch_ratios.end());
        audit.min_branch_ratio = branch_ratios.front();
        audit.median_branch_ratio = compute_median(branch_ratios);
        audit.max_branch_ratio = branch_ratios.back();
    }
    if (!power_ratios.empty()) {
        std::sort(power_ratios.begin(), power_ratios.end());
        audit.min_power_ratio = power_ratios.front();
        audit.median_power_ratio = compute_median(power_ratios);
        audit.max_power_ratio = power_ratios.back();
    }

    audit.underestimate_count = audit.branch_underestimate_count + audit.power_underestimate_count;
    audit.missing_count = audit.branch_missing_count + audit.power_missing_count;
    audit.passed = (report.ok && audit.underestimate_count == 0 && audit.missing_count == 0 &&
                    (audit.branch_checked_count + audit.power_checked_count) > 0);
    return audit;
}

BranchCurrentComparison compare_branch_currents(
    const InferCircuitBoard& board,
    const CurrentInferOptions& opt,
    const std::vector<BranchCurrentGroundTruth>& references,
    std::string operating_conditions) {
    BranchCurrentComparison result;
    result.board_name = board.name;
    result.operating_conditions = std::move(operating_conditions);
    CurrentInferOptions base = opt;
    base.voltage_overrides.clear();
    base.current_overrides.clear();
    base.power_overrides.clear();
    const auto before = infer_circuit_currents(board, base);
    const auto after = infer_circuit_currents(board, opt);
    result.before = audit_current_inference(before, references, {}, 0.0);
    result.after = audit_current_inference(after, references, {}, 0.0);
    result.ready_for_sizing = before.ok && result.after.passed &&
        result.before.unreferenced_branch_count == 0 && result.after.unreferenced_branch_count == 0 &&
        !trim(board.name).empty() && !trim(result.operating_conditions).empty() &&
        std::all_of(references.begin(), references.end(), [](const auto& ref) {
            return !trim(ref.source_note).empty();
        });
    if (result.ready_for_sizing) {
        result.current_specs = after.to_net_current_specs(opt.default_temp_rise_c, opt.default_ambient_temp_c);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Deterministic locale-independent JSON serialization
// ---------------------------------------------------------------------------

std::string operating_power_json(const OperatingPower& power) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto watts = [&](std::optional<double> value) {
        if (value) o << *value;
        else o << "null";
    };
    const auto& in = power.inputs;
    o << "{\"ref\":" << json_escape(power.ref) << ",\"source\":" << json_escape(power.source)
      << ",\"watts\":";
    watts(power.watts);
    o << ",\"case_w\":";
    watts(in.case_w);
    o << ",\"caller_w\":";
    watts(in.caller_w);
    o << ",\"rating_w\":";
    watts(in.rating_w);
    o << ",\"inferred_max_w\":";
    watts(in.inferred_max_w);
    o << ",\"fields\":[";
    for (std::size_t i = 0; i < in.footprint.fields.size(); ++i) {
        if (i) o << ',';
        const auto& f = in.footprint.fields[i];
        o << "{\"field\":" << json_escape(f.name) << ",\"text\":" << json_escape(f.text)
          << ",\"unit\":" << json_escape(f.unit.empty() ? "W" : f.unit)
          << ",\"implicit_watts\":" << (f.unit.empty() ? "true" : "false")
          << ",\"watts\":" << f.watts << '}';
    }
    o << "]}";
    return o.str();
}

std::string CurrentInferReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '{'
      << "\"ok\":" << (ok ? "true" : "false")
      << ",\"has_inferred_data\":" << (has_inferred_data ? "true" : "false")
      << ",\"board_name\":" << json_escape(board_name)
      << ",\"known_voltage_count\":" << known_voltage_count
      << ",\"unknown_voltage_count\":" << unknown_voltage_count
      << ",\"known_branch_count\":" << known_branch_count
      << ",\"unknown_branch_count\":" << unknown_branch_count
      << ",\"known_power_count\":" << known_power_count
      << ",\"unknown_power_count\":" << unknown_power_count
      << ",\"unknown_count\":" << unknown_count;

    o << ",\"voltages\":[";
    for (std::size_t i = 0; i < voltages.size(); ++i) {
        if (i > 0) o << ',';
        const auto& v = voltages[i];
        o << "{\"net_name\":" << json_escape(v.net_name)
          << ",\"source\":" << json_escape(infer_voltage_source_name(v.source))
          << ",\"is_ground\":" << (v.is_ground ? "true" : "false")
          << ",\"voltage_v\":" << json_opt_num(v.voltage_v)
          << ",\"uncertainty_v\":" << json_num(v.uncertainty_v)
          << ",\"source_parts\":" << json_str_array(v.source_parts)
          << ",\"derivation\":" << json_escape(v.derivation) << '}';
    }
    o << ']';

    o << ",\"pad_bounds\":[";
    for (std::size_t i = 0; i < pad_bounds.size(); ++i) {
        if (i > 0) o << ',';
        const auto& p = pad_bounds[i];
        o << "{\"net_name\":" << json_escape(p.net_name)
          << ",\"part_ref\":" << json_escape(p.part_ref)
          << ",\"pad_number\":" << json_escape(p.pad_number)
          << ",\"role\":" << json_escape(infer_pad_current_role_name(p.role))
          << ",\"confidence\":" << json_escape(infer_confidence_kind_name(p.confidence))
          << ",\"max_a\":" << json_opt_num(p.max_a)
          << ",\"typical_a\":" << json_opt_num(p.typical_a)
          << ",\"tightest_limiter\":" << json_limiter(p.tightest_limiter)
          << ",\"derivation\":" << json_escape(p.derivation)
          << ",\"assumptions\":" << json_str_array(p.assumptions) << '}';
    }
    o << ']';

    o << ",\"branches\":[";
    for (std::size_t i = 0; i < branches.size(); ++i) {
        if (i > 0) o << ',';
        const auto& b = branches[i];
        o << "{\"net_name\":" << json_escape(b.net_name)
          << ",\"from_ref\":" << json_escape(b.from_ref)
          << ",\"from_pin\":" << json_escape(b.from_pin)
          << ",\"to_ref\":" << json_escape(b.to_ref)
          << ",\"to_pin\":" << json_escape(b.to_pin)
          << ",\"from_explicit_tree\":" << (b.from_explicit_tree ? "true" : "false")
          << ",\"is_ground_return\":" << (b.is_ground_return ? "true" : "false")
          << ",\"confidence\":" << json_escape(infer_confidence_kind_name(b.confidence))
          << ",\"max_a\":" << json_opt_num(b.max_a)
          << ",\"typical_a\":" << json_opt_num(b.typical_a)
          << ",\"governing_limiter\":" << json_limiter(b.governing_limiter)
          << ",\"downstream_sinks\":" << json_str_array(b.downstream_sinks)
          << ",\"derivation\":" << json_escape(b.derivation)
          << ",\"assumptions\":" << json_str_array(b.assumptions) << '}';
    }
    o << ']';

    o << ",\"part_powers\":[";
    for (std::size_t i = 0; i < part_powers.size(); ++i) {
        if (i > 0) o << ',';
        const auto& pp = part_powers[i];
        o << "{\"part_ref\":" << json_escape(pp.part_ref)
          << ",\"part_value\":" << json_escape(pp.part_value)
          << ",\"kind\":" << json_escape(infer_part_kind_name(pp.kind))
          << ",\"confidence\":" << json_escape(infer_confidence_kind_name(pp.confidence))
          << ",\"operating_power\":" << operating_power_json(pp.operating_power)
          << ",\"power_max_w\":" << json_opt_num(pp.power_max_w)
          << ",\"power_typical_w\":" << json_opt_num(pp.power_typical_w)
          << ",\"uncertainty_pct\":" << json_num(pp.uncertainty_pct)
          << ",\"is_upper_bound\":" << (pp.is_upper_bound ? "true" : "false")
          << ",\"missing_switching_loss_term\":" << (pp.missing_switching_loss_term ? "true" : "false")
          << ",\"derivation\":" << json_escape(pp.derivation)
          << ",\"assumptions\":" << json_str_array(pp.assumptions) << '}';
    }
    o << ']';

    o << ",\"warnings\":" << json_str_array(warnings)
      << ",\"notes\":" << json_str_array(notes) << '}';
    return o.str();
}

std::string CurrentInferAuditReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '{'
      << "\"passed\":" << (passed ? "true" : "false")
      << ",\"branch_checked_count\":" << branch_checked_count
      << ",\"branch_underestimate_count\":" << branch_underestimate_count
      << ",\"branch_missing_count\":" << branch_missing_count
      << ",\"unreferenced_branch_count\":" << unreferenced_branch_count
      << ",\"unknown_branch_count\":" << unknown_branch_count
      << ",\"power_checked_count\":" << power_checked_count
      << ",\"power_underestimate_count\":" << power_underestimate_count
      << ",\"power_missing_count\":" << power_missing_count
      << ",\"underestimate_count\":" << underestimate_count
      << ",\"missing_count\":" << missing_count
      << ",\"min_branch_ratio\":" << json_opt_num(min_branch_ratio)
      << ",\"median_branch_ratio\":" << json_opt_num(median_branch_ratio)
      << ",\"max_branch_ratio\":" << json_opt_num(max_branch_ratio)
      << ",\"min_power_ratio\":" << json_opt_num(min_power_ratio)
      << ",\"median_power_ratio\":" << json_opt_num(median_power_ratio)
      << ",\"max_power_ratio\":" << json_opt_num(max_power_ratio)
      << ",\"underestimates\":" << json_str_array(underestimates)
      << ",\"branch_entries\":[";
    for (std::size_t i = 0; i < branch_entries.size(); ++i) {
        if (i) o << ',';
        const auto& e = branch_entries[i];
        o << "{\"net_name\":" << json_escape(e.net_name)
          << ",\"from_ref\":" << json_escape(e.from_ref)
          << ",\"from_pin\":" << json_escape(e.from_pin)
          << ",\"to_ref\":" << json_escape(e.to_ref)
          << ",\"to_pin\":" << json_escape(e.to_pin)
          << ",\"expected_current_a\":" << json_num(e.expected_current_a, 17)
          << ",\"source_note\":" << json_escape(e.source_note)
          << ",\"inferred_current_a\":" << json_opt_num(e.inferred_current_a, 17)
          << ",\"confidence\":" << json_escape(infer_confidence_kind_name(e.confidence))
          << ",\"governing_limiter\":" << json_limiter(e.governing_limiter)
          << ",\"derivation\":" << json_escape(e.derivation)
          << ",\"overestimate_ratio\":" << json_opt_num(e.overestimate_ratio, 17)
          << ",\"is_underestimate\":" << (e.is_underestimate ? "true" : "false")
          << ",\"is_missing\":" << (e.is_missing ? "true" : "false")
          << ",\"cause\":" << json_escape(e.cause) << '}';
    }
    o << "]}";
    return o.str();
}

std::string BranchCurrentComparison::to_json() const {
    return "{\"board_name\":" + json_escape(board_name) +
           ",\"operating_conditions\":" + json_escape(operating_conditions) +
           ",\"before\":" + before.to_json() +
           ",\"after\":" + after.to_json() +
           ",\"ready_for_sizing\":" + (ready_for_sizing ? "true" : "false") + "}";
}

}  // namespace kr
