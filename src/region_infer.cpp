// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/region_infer.hpp"
#include "kr/layout_checks.hpp"
#include "kr/decoupling_names.hpp"
#include "kr/operating_power.hpp"
#include "kr/placer.hpp"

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
#include <tuple>

namespace kr {

namespace {

// ---------------------------------------------------------------------------
// ASCII / token utilities
// ---------------------------------------------------------------------------

std::string trim_ws(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool starts_with_sv(std::string_view s, std::string_view pre) {
    return s.size() >= pre.size() && s.substr(0, pre.size()) == pre;
}

bool ends_with_sv(std::string_view s, std::string_view suf) {
    return s.size() >= suf.size() && s.substr(s.size() - suf.size()) == suf;
}

bool contains_sv(std::string_view s, std::string_view sub) {
    return !sub.empty() && s.find(sub) != std::string_view::npos;
}

std::string strip_net_leaf(std::string_view net_name) {
    std::string s = trim_ws(net_name);
    const std::size_t slash = s.rfind('/');
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    // Strip KiCad active-low tilde wrapper e.g. "~{NRST}" -> "NRST" or "~RESET" -> "RESET".
    if (starts_with_sv(s, "~{") && ends_with_sv(s, "}") && s.size() > 3) {
        s = s.substr(2, s.size() - 3);
    } else if (starts_with_sv(s, "~") && s.size() > 1) {
        s = s.substr(1);
    }
    return trim_ws(s);
}

// Split an uppercased identifier into alphanumeric tokens (preserving '+' and '-' only inside
// compound tokens like D+ / D- when adjacent to a letter, otherwise treating them as delimiters).
std::vector<std::string> split_tokens(std::string_view up) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&]() {
        if (!cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
    };
    for (std::size_t i = 0; i < up.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(up[i]);
        if (std::isalnum(ch)) {
            cur.push_back(static_cast<char>(ch));
        } else if ((ch == '+' || ch == '-') && !cur.empty() &&
                   (i + 1 == up.size() || !std::isalnum(static_cast<unsigned char>(up[i + 1])))) {
            cur.push_back(static_cast<char>(ch));
            flush();
        } else {
            flush();
        }
    }
    flush();
    return out;
}

std::string refdes_prefix(std::string_view ref) {
    std::string out;
    for (char c : ref) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalpha(uc)) {
            out.push_back(static_cast<char>(std::toupper(uc)));
        } else {
            break;
        }
    }
    return out;
}

bool is_hex_char(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isxdigit(uc) != 0;
}

// Detects KiCad UUID or timestamp hex path segments (e.g. "00000000-0000-0000-0000-000058d82bd0").
bool is_uuid_like(std::string_view seg) {
    if (seg.empty()) return false;
    if (seg.size() == 36 && seg[8] == '-' && seg[13] == '-' && seg[18] == '-' && seg[23] == '-') {
        for (std::size_t i = 0; i < seg.size(); ++i) {
            if (i == 8 || i == 13 || i == 18 || i == 23) continue;
            if (!is_hex_char(seg[i])) return false;
        }
        return true;
    }
    if (seg.size() >= 8) {
        bool all_hex = true;
        for (char c : seg) {
            if (!is_hex_char(c)) {
                all_hex = false;
                break;
            }
        }
        if (all_hex) return true;
    }
    return false;
}

std::string extract_named_sheet(const InferPart& part) {
    const std::string sn = trim_ws(part.sheet_name);
    if (!sn.empty()) {
        const std::string sn_up = to_upper_ascii(sn);
        if (sn_up != "/" && sn_up != "ROOT") {
            return sn;
        }
    }
    const std::string sp = trim_ws(part.sheet_path);
    if (sp.empty() || sp == "/") return {};

    std::vector<std::string> named_segs;
    std::size_t pos = 0;
    while (pos < sp.size()) {
        const std::size_t next = sp.find('/', pos);
        const std::string_view seg = (next == std::string::npos)
                                         ? std::string_view(sp).substr(pos)
                                         : std::string_view(sp).substr(pos, next - pos);
        if (!seg.empty() && !is_uuid_like(seg)) {
            const std::string seg_up = to_upper_ascii(seg);
            if (seg_up != "ROOT") {
                named_segs.emplace_back(seg);
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    if (named_segs.empty()) return {};
    std::string joined;
    for (std::size_t i = 0; i < named_segs.size(); ++i) {
        if (i > 0) joined.push_back('/');
        joined += named_segs[i];
    }
    return joined;
}

// Parse capacitance value in microfarads (uF) from strings like "100nF", "0.1u", "47uF", "22pF".
std::optional<double> parse_capacitance_uf(std::string_view val) {
    const std::string s = trim_ws(val);
    if (s.empty()) return std::nullopt;
    std::size_t i = 0;
    while (i < s.size() && !std::isdigit(static_cast<unsigned char>(s[i])) && s[i] != '.') ++i;
    if (i >= s.size()) return std::nullopt;

    std::size_t start = i;
    bool seen_dot = false;
    while (i < s.size()) {
        const char c = s[i];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            ++i;
        } else if (c == '.' && !seen_dot) {
            seen_dot = true;
            ++i;
        } else {
            break;
        }
    }
    if (i == start) return std::nullopt;
    double number = 0.0;
    try {
        std::istringstream iss(s.substr(start, i - start));
        iss.imbue(std::locale::classic());
        iss >> number;
        if (iss.fail()) return std::nullopt;
    } catch (...) {
        return std::nullopt;
    }

    // Handle European decimal notation like "4u7", "0u1", "2n2", "100n".
    if (i >= s.size()) return std::nullopt;
    const char unit = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    double mult = 0.0;
    if (unit == 'p') {
        mult = 1e-6;
    } else if (unit == 'n') {
        mult = 1e-3;
    } else if (unit == 'u') {
        mult = 1.0;
    } else if (unit == 'm') {
        mult = 1e3;
    } else if (static_cast<unsigned char>(s[i]) == 0xC2 && i + 1 < s.size() &&
               static_cast<unsigned char>(s[i + 1]) == 0xB5) {
        // UTF-8 micro sign 'µ'
        mult = 1.0;
        ++i;
    } else {
        return std::nullopt;
    }

    // Fractional digit after unit (e.g. "4u7" -> 4.7uF).
    if (!seen_dot && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
        std::size_t fstart = i + 1;
        std::size_t fend = fstart;
        while (fend < s.size() && std::isdigit(static_cast<unsigned char>(s[fend]))) ++fend;
        double frac = 0.0;
        std::istringstream fiss(s.substr(fstart, fend - fstart));
        fiss.imbue(std::locale::classic());
        fiss >> frac;
        if (!fiss.fail()) {
            const double scale = std::pow(10.0, static_cast<double>(fend - fstart));
            number += frac / scale;
        }
    }
    return number * mult;
}

// Parse resistance in ohms from values such as "5.1", "R_5R1_0402", "10R", "4K7", or "100m".
std::optional<double> parse_resistance_ohm(std::string_view val) {
    const std::string trimmed = trim_ws(val);
    if (trimmed.empty()) return std::nullopt;

    auto is_pkg_code = [](const std::string& up) {
        return up == "0201" || up == "0402" || up == "0603" || up == "0805" ||
               up == "1206" || up == "1210" || up == "2010" || up == "2512";
    };

    auto parse_token = [](std::string_view raw) -> std::pair<std::optional<double>, bool> {
        if (raw.empty()) return {std::nullopt, false};
        // Strip UTF-8 ohm sign (U+2126 or U+03A9) at the end.
        std::string tok(raw);
        bool explicit_unit = false;
        if (tok.size() >= 3 && static_cast<unsigned char>(tok[tok.size() - 3]) == 0xE2 &&
            static_cast<unsigned char>(tok[tok.size() - 2]) == 0x84 &&
            static_cast<unsigned char>(tok[tok.size() - 1]) == 0xA6) {
            tok.resize(tok.size() - 3);
            explicit_unit = true;
        } else if (tok.size() >= 2 && static_cast<unsigned char>(tok[tok.size() - 2]) == 0xCE &&
                   static_cast<unsigned char>(tok[tok.size() - 1]) == 0xA9) {
            tok.resize(tok.size() - 2);
            explicit_unit = true;
        }
        if (tok.empty()) return {std::nullopt, false};
        const std::string up = to_upper_ascii(tok);
        if (up == "DNP" || up == "NM" || up == "NC" || up == "NF" || up == "OPEN" ||
            up == "R" || up == "RES" || up == "RESI") {
            return {std::nullopt, false};
        }
        if (tok.back() == '%' || up.back() == 'V' || up.back() == 'W' || up.back() == 'F' ||
            up.back() == 'H') {
            return {std::nullopt, false};
        }

        // Try RKM notation: <digits><R|K|M><digits> or R<digits> (e.g. 5R1, 0R, R47, 4K7, 1M2).
        auto all_digits = [](std::string_view sv) {
            if (sv.empty()) return false;
            for (char c : sv) {
                if (!std::isdigit(static_cast<unsigned char>(c))) return false;
            }
            return true;
        };
        for (std::size_t idx = 0; idx < tok.size(); ++idx) {
            const char c = tok[idx];
            double mult = 0.0;
            if (c == 'R' || c == 'r') mult = 1.0;
            else if (c == 'K' || c == 'k') mult = 1e3;
            else if (c == 'M') mult = 1e6;
            else if (c == 'm' && idx > 0 && idx + 1 < tok.size()) mult = 1e-3;
            else continue;
            const std::string_view lhs = std::string_view(tok).substr(0, idx);
            const std::string_view rhs = std::string_view(tok).substr(idx + 1);
            const bool lhs_ok = lhs.empty() ? (c == 'R' || c == 'r') : all_digits(lhs);
            const bool rhs_ok = rhs.empty() ? !lhs.empty() : all_digits(rhs);
            if (!lhs_ok || !rhs_ok) continue;
            double whole = 0.0;
            if (!lhs.empty()) {
                std::istringstream iss{std::string(lhs)};
                iss.imbue(std::locale::classic());
                iss >> whole;
                if (iss.fail()) continue;
            }
            double frac = 0.0;
            if (!rhs.empty()) {
                std::istringstream fiss{std::string(rhs)};
                fiss.imbue(std::locale::classic());
                fiss >> frac;
                if (fiss.fail()) continue;
                frac /= std::pow(10.0, static_cast<double>(rhs.size()));
            }
            const double val_ohm = (whole + frac) * mult;
            if (std::isfinite(val_ohm) && val_ohm >= 0.0) return {val_ohm, true};
        }

        // Standard decimal with optional unit suffix: "", "R", "OHM", "OHMS", "m", "mOHM", "k", "kOHM", "M", "MEG".
        std::size_t pos = 0;
        bool seen_dot = false;
        bool seen_digit = false;
        while (pos < tok.size()) {
            const char c = tok[pos];
            if (std::isdigit(static_cast<unsigned char>(c))) {
                seen_digit = true;
                ++pos;
            } else if (c == '.' && !seen_dot) {
                seen_dot = true;
                ++pos;
            } else {
                break;
            }
        }
        if (!seen_digit) return {std::nullopt, false};
        double number = 0.0;
        {
            std::istringstream iss(tok.substr(0, pos));
            iss.imbue(std::locale::classic());
            iss >> number;
            if (iss.fail() || !std::isfinite(number) || number < 0.0) return {std::nullopt, false};
        }
        const std::string suf_raw = tok.substr(pos);
        const std::string suf_up = to_upper_ascii(suf_raw);
        double mult = 1.0;
        if (suf_raw.empty()) {
            mult = 1.0;
        } else if (suf_up == "R" || suf_up == "OHM" || suf_up == "OHMS") {
            mult = 1.0;
            explicit_unit = true;
        } else if (suf_raw == "m" || suf_raw == "mOhm" || suf_raw == "mohm" || suf_raw == "mOHM" ||
                   suf_raw == "mohms") {
            mult = 1e-3;
            explicit_unit = true;
        } else if (suf_up == "K" || suf_up == "KOHM" || suf_up == "KOHMS") {
            mult = 1e3;
            explicit_unit = true;
        } else if (suf_raw == "M" || suf_up == "MOHM" || suf_up == "MOHMS" || suf_up == "MEG" ||
                   suf_up == "MEGOHM") {
            mult = 1e6;
            explicit_unit = true;
        } else {
            return {std::nullopt, false};
        }
        return {number * mult, explicit_unit};
    };

    // Split on common component value separators.
    std::vector<std::string> parts_tok;
    std::string cur;
    for (char c : trimmed) {
        if (c == ' ' || c == '\t' || c == '_' || c == '/' || c == ',' || c == ';') {
            if (!cur.empty()) {
                parts_tok.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) parts_tok.push_back(cur);

    // Reject if any token explicitly marks the part unpopulated.
    for (const std::string& tk : parts_tok) {
        const std::string up = to_upper_ascii(tk);
        if (up == "DNP" || up == "NM" || up == "NC" || up == "NF" || up == "OPEN") {
            return std::nullopt;
        }
    }

    std::optional<double> bare_match;
    for (const std::string& tk : parts_tok) {
        const std::string up = to_upper_ascii(tk);
        if (parts_tok.size() > 1 && is_pkg_code(up)) continue;
        const auto [parsed, has_unit] = parse_token(tk);
        if (!parsed) continue;
        if (has_unit) return parsed;
        if (!bare_match) bare_match = parsed;
    }
    return bare_match;
}

// ---------------------------------------------------------------------------
// Power/ground rail & net role classification (aligned with src/power_planes.cpp)
// ---------------------------------------------------------------------------

bool has_control_signal_suffix(std::string_view up) {
    static constexpr std::string_view kControlSuf[] = {
        "_EN",     "_ENABLE", "_PG",     "_PGOOD", "_PGOOD_N", "_OK",    "_FB",
        "_DET",    "_SENSE",  "_SNS",    "_FAULT", "_FLT",     "_CTL",   "_CTRL",
        "_MON",    "_GOOD",   "_RST",    "_RESET", "_NRST",    "_INT",   "_IRQ",
        "_SDA",    "_SCL",    "_CS",     "_CSN",   "_ALERT",   "_FLAG",  "_STAT",
        "_SHDN",   "_DIS",    "_SEL",    "_DIV",   "_COMP",    "_ILIM",  "_ISENSE",
        "_PWM",
    };
    for (std::string_view suf : kControlSuf) {
        if (up.size() > suf.size() && ends_with_sv(up, suf)) return true;
    }
    return false;
}

bool is_voltage_rail_token(std::string_view tok) {
    if (tok.empty()) return false;
    std::size_t i = 0;
    if (tok[0] == '+' || tok[0] == '-') {
        ++i;
        if (i >= tok.size()) return false;
        if (tok[i] == 'V' || starts_with_sv(tok.substr(i), "BAT") || starts_with_sv(tok.substr(i), "PWR")) {
            return true;
        }
        if (std::isdigit(static_cast<unsigned char>(tok[i]))) return true;
        return false;
    }
    if (std::isdigit(static_cast<unsigned char>(tok[0]))) {
        std::size_t p = 0;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p < tok.size() && tok[p] == '.') {
            ++p;
            const std::size_t d0 = p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == d0) return false;
        }
        if (p < tok.size() && tok[p] == 'V') {
            ++p;
            while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
            if (p == tok.size() || tok[p] == '_' || tok[p] == '-' || tok[p] == 'A' || tok[p] == 'D' ||
                tok[p] == 'P' || tok[p] == 'S') {
                return true;
            }
        }
        return false;
    }
    if (tok.size() >= 2 && tok[0] == 'V' && std::isdigit(static_cast<unsigned char>(tok[1]))) {
        std::size_t p = 1;
        while (p < tok.size() && std::isdigit(static_cast<unsigned char>(tok[p]))) ++p;
        if (p == tok.size() || tok[p] == 'V' || tok[p] == 'P' || tok[p] == '_' || tok[p] == '-' ||
            tok[p] == 'A' || tok[p] == 'D') {
            return true;
        }
    }
    return false;
}

bool is_named_power_token(std::string_view tok) {
    static constexpr std::string_view kExactOrPrefix[] = {
        "VCC",   "VDD",   "VBUS",  "VBAT",  "VBATT", "VIN",   "VSYS",  "VOUT",
        "AVCC",  "DVCC",  "AVDD",  "DVDD",  "VDDIO", "VCORE", "VCCA",  "VCCD",
        "VDDA",  "VDDD",  "VPP",   "VEE",   "VLED",  "VPWR",  "PWR",   "POWER",
        "VREG",  "VSUP",  "BATT",  "VUSB",  "VAA",   "PVDD",  "IOVDD", "CVDD",
        "SVDD",  "VDDQ",  "VDDUSB",
    };
    for (std::string_view pre : kExactOrPrefix) {
        if (tok == pre) return true;
        if (tok.size() > pre.size() && starts_with_sv(tok, pre)) {
            const char next = tok[pre.size()];
            if (next == '_' || next == '-' || std::isdigit(static_cast<unsigned char>(next)) ||
                next == 'A' || next == 'D' || next == 'P' || next == 'I' || next == 'O' ||
                next == 'C' || next == 'M') {
                return true;
            }
        }
    }
    return false;
}

bool is_ground_token(std::string_view up) {
    static constexpr std::string_view kGroundExact[] = {
        "GND",   "AGND",  "DGND",  "PGND",  "GNDA",  "GNDD",  "GNDP",
        "SGND",  "CGND",  "FGND",  "VSS",   "AVSS",  "DVSS",  "VSSA",
        "VSSD",  "0V",    "EARTH", "PE",    "COM",   "RTN",   "RETURN",
    };
    for (std::string_view g : kGroundExact) {
        if (up == g) return true;
    }
    if (contains_sv(up, "GND") || contains_sv(up, "VSS")) {
        return true;
    }
    return false;
}

bool is_analog_domain_rail_name(std::string_view net_name) {
    const std::string up = to_upper_ascii(strip_net_leaf(net_name));
    static constexpr std::string_view kAnalogRails[] = {
        "AGND", "GNDA", "AVCC", "AVDD", "VDDA", "VCCA", "AVSS", "VSSA", "VREF", "AREF",
    };
    for (std::string_view r : kAnalogRails) {
        if (up == r || starts_with_sv(up, r)) return true;
    }
    return false;
}

bool is_gpio_pin_function(std::string_view raw_fn) {
    if (raw_fn.empty()) return false;
    const std::string up = to_upper_ascii(raw_fn);
    for (const std::string& t : split_tokens(up)) {
        if (starts_with_sv(t, "GPIO") && t.find_first_not_of("0123456789", 4) == std::string::npos) {
            return true;
        }
    }
    return false;
}

bool is_switch_pin_function(std::string_view raw_fn) {
    if (raw_fn.empty()) return false;
    const std::string up = to_upper_ascii(raw_fn);
    if (is_gpio_pin_function(up)) return false;
    const std::vector<std::string> toks = split_tokens(up);
    for (const std::string& t : toks) {
        if (t == "BTN" || t == "BUTTON" || t == "KEY" || t == "CLK" || t == "SWCLK" || t == "SWDIO" ||
            t == "SWO" || t == "JTAG" || t == "UART" || t == "SPI" || t == "I2C" || t == "SDA" ||
            t == "SCL" || t == "RESET" || t == "NRST") {
            return false;
        }
    }
    if (up == "SW" || up == "LX" || up == "PH" || up == "PHASE" || up == "VSW") return true;
    for (const std::string& t : toks) {
        if (t == "SW" || t == "LX" || t == "VSW" || t == "PHASE") return true;
    }
    return false;
}

bool is_phase_return_pin_function(std::string_view raw_fn) {
    if (raw_fn.empty()) return false;
    const std::string up = to_upper_ascii(raw_fn);
    if (is_gpio_pin_function(up)) return false;
    for (const std::string& t : split_tokens(up)) {
        if (t == "PHASE") return true;
    }
    return false;
}

// Match exact, numbered, or channelized bootstrap tokens (BOOT, BOOT_23, CH_BOOT, BST_A, VBST, VBOOT)
// while rejecting MCU boot-mode straps (BOOT0/BOOT1, BOOT_MODE, BOOT_BTN) and GPIO pins.
bool is_bootstrap_token(std::string_view raw) {
    if (raw.empty()) return false;
    const std::string up = to_upper_ascii(raw);
    if (is_gpio_pin_function(up)) return false;
    const std::vector<std::string> toks = split_tokens(up);
    for (const std::string& t : toks) {
        if (t == "BTN" || t == "BUTTON" || t == "KEY" || t == "SEL" || t == "MODE" ||
            t == "CFG" || t == "CONFIG" || t == "STRAP" || t == "RESET" || t == "NRST" ||
            t == "BOOT0" || t == "BOOT1") {
            return false;
        }
    }
    for (const std::string& t : toks) {
        if (t == "BOOT" || t == "BST" || t == "VBST" || t == "VBOOT") return true;
        if (starts_with_sv(t, "BST") && t.size() > 3 &&
            t.find_first_not_of("0123456789", 3) == std::string::npos) {
            return true;
        }
        if (starts_with_sv(t, "VBST") && t.size() > 4 &&
            t.find_first_not_of("0123456789", 4) == std::string::npos) {
            return true;
        }
        if (starts_with_sv(t, "VBOOT") && t.size() > 5 &&
            t.find_first_not_of("0123456789", 5) == std::string::npos) {
            return true;
        }
    }
    return false;
}

bool is_non_phase_switching_node_name(std::string_view up, const std::vector<std::string>& toks) {
    static constexpr std::string_view kSwExact[] = {
        "SW",    "SW1",   "SW2",   "SW3",   "LX",    "LX1",   "LX2",   "PH",
        "VSW",   "BOOT",  "BST",   "VBST",  "SWNODE",
        "HDRV",  "LDRV",  "UGATE", "LGATE", "HGATE", "DRAIN",
    };
    for (std::string_view s : kSwExact) {
        if (up == s) return true;
    }
    if (ends_with_sv(up, "_SW") || ends_with_sv(up, "_LX") || ends_with_sv(up, "_PH") ||
        ends_with_sv(up, "_VSW") || ends_with_sv(up, "_BST") || ends_with_sv(up, "_BOOT") ||
        ends_with_sv(up, "_SWNODE") ||
        starts_with_sv(up, "SW_") || starts_with_sv(up, "LX_") || starts_with_sv(up, "VSW_")) {
        return true;
    }
    for (const std::string& t : toks) {
        // Avoid matching MCU boot-select pins BOOT0 / BOOT1.
        if (t == "SW" || t == "LX" || t == "VSW" || t == "BST" || t == "VBST" || t == "SWNODE" ||
            t == "BOOT" || t == "HDRV" || t == "LDRV" || t == "UGATE" || t == "LGATE") {
            return true;
        }
    }
    return false;
}

bool is_phase_switching_node_name(std::string_view up, const std::vector<std::string>& toks) {
    if (up == "PHASE" || up == "PHASE1" || up == "PHASE2" || ends_with_sv(up, "_PHASE")) {
        return true;
    }
    for (const std::string& t : toks) {
        if (t == "PHASE") return true;
    }
    return false;
}

// A reference pin can need a local capacitor without being a global power rail.
enum class PowerName { Other, Ground, Supply, Reference };

bool has_non_rail_signal_token(const std::vector<std::string>& toks) {
    static const std::set<std::string> kSignalSuffixes = {
        "EN", "ENABLE", "PG", "PGOOD", "PGD", "FLT", "FAULT", "FB", "SENSE", "SW", "BST", "BOOT",
        "COMP", "SS", "LIM", "MON", "DET", "DETECT", "STAT", "RST", "RESET", "CLK", "SDA", "SCL",
        "TX", "RX", "INT", "IRQ", "CS", "MOSI", "MISO", "SCK", "PWM", "DIR", "STEP", "ADC", "DAC", "P", "N",
        "DP", "DM", "DN", "D+", "D-", "SHDN", "ALERT", "GOOD", "OK", "CTRL", "SEL", "MODE",
        "SCLK", "MCLK", "XTAL", "OSC", "PH",
    };
    for (std::size_t i = 1; i < toks.size(); ++i) {
        if (kSignalSuffixes.count(toks[i]) > 0) return true;
    }
    return false;
}

PowerName power_name(std::string_view up, const std::vector<std::string>& toks) {
    if (toks.empty() || up.starts_with("UNCONNECTED-") || up.starts_with("NET-(") ||
        has_control_signal_suffix(up) || has_non_rail_signal_token(toks) ||
        is_non_phase_switching_node_name(up, toks) || is_phase_switching_node_name(up, toks)) {
        return PowerName::Other;
    }
    if (is_ground_token(up)) return PowerName::Ground;
    if (toks.front() == "VREF" || toks.front() == "AREF" || toks.front() == "VBIAS" ||
        up == "VREF+" || up == "VREF-") {
        return PowerName::Reference;
    }
    if (is_voltage_rail_token(up) || is_named_power_token(up)) return PowerName::Supply;
    return PowerName::Other;
}

PowerName power_name(std::string_view name) {
    const auto up = to_upper_ascii(strip_net_leaf(name));
    return power_name(up, split_tokens(up));
}

bool is_clock_or_high_speed_name(std::string_view up, const std::vector<std::string>& toks) {
    if (ends_with_sv(up, "_CLK") || ends_with_sv(up, "_SCLK") || ends_with_sv(up, "_MCLK") ||
        ends_with_sv(up, "_BCLK") || ends_with_sv(up, "_PCLK") || ends_with_sv(up, "_XTAL") ||
        ends_with_sv(up, "_OSC") || ends_with_sv(up, "_D+") || ends_with_sv(up, "_D-") ||
        up == "D+" || up == "D-") {
        return true;
    }
    static constexpr std::string_view kExactOrTok[] = {
        "CLK",    "CLOCK",  "MCLK",   "SCLK",   "BCLK",   "LRCLK",  "PCLK",   "HCLK",
        "FCLK",   "REFCLK", "SYSCLK", "SWCLK",  "TCK",    "XIN",    "XOUT",   "XTAL",
        "XTAL1",  "XTAL2",  "OSC",    "OSC1",   "OSC2",   "OSCIN",  "OSCOUT", "TCXO",
        "PLL",    "DQS",    "DDR",    "DDR2",   "DDR3",   "DDR4",   "LPDDR",  "SDRAM",
        "DRAM",   "DIFF",   "USB",    "HDMI",   "TMDS",   "ETH",    "RGMII",  "RMII",
        "PCIE",   "LVDS",   "MIPI",   "CSI",    "DSI",    "QSPI",   "OSPI",   "SDIO",
        "EMMC",   "SATA",   "SFP",    "SGMII",  "SERDES", "ULPI",   "D+",     "D-",
        "DP",     "DM",     "HSE",    "LSE",
    };
    for (const std::string& t : toks) {
        for (std::string_view k : kExactOrTok) {
            if (t == k) return true;
        }
        // Prefix matches for numbered clock/DDR/diff tokens: CLK0, DQS0, DDR3_*, XTAL_IN, USB_DP, LVDS0
        if (starts_with_sv(t, "CLK") || starts_with_sv(t, "DQS") || starts_with_sv(t, "DDR") ||
            starts_with_sv(t, "XTAL") || starts_with_sv(t, "LVDS") || starts_with_sv(t, "HDMI") ||
            starts_with_sv(t, "PCIE") || starts_with_sv(t, "TMDS")) {
            return true;
        }
    }
    return false;
}

bool is_strong_analog_or_rf_name(std::string_view full_up, std::string_view up,
                                 const std::vector<std::string>& toks) {
    if (contains_sv(full_up, "/ANALOG/") || contains_sv(full_up, "/RF/") ||
        contains_sv(full_up, "/AUDIO/")) {
        return true;
    }
    static constexpr std::string_view kExactOrTok[] = {
        "ADC",    "DAC",    "AIN",    "AOUT",   "ANALOG", "VREF",   "AREF",   "IREF",
        "RF",     "ANT",    "ANTENNA","SMA",    "UFL",    "LNA",    "PA",     "MIX",
        "MIXER",  "MIC",    "AUDIO",  "SPK",    "SPEAKER","OPAMP",  "AMP",    "PGA",
        "VCO",    "BALUN",  "SAW",    "RSSI",   "NTC",    "RTD",    "THERM",
        "PIEZO",  "TIA",    "VBIAS",  "BIAS",   "VCM",    "SHUNT",  "LINEIN", "LINEOUT",
        "VREF+",  "VREF-",
    };
    for (const std::string& t : toks) {
        for (std::string_view k : kExactOrTok) {
            if (t == k) return true;
        }
        if (starts_with_sv(t, "ADC") || starts_with_sv(t, "DAC") || starts_with_sv(t, "AIN") ||
            starts_with_sv(t, "AOUT") || starts_with_sv(t, "VREF") || starts_with_sv(t, "AREF") ||
            starts_with_sv(t, "AUDIO") || starts_with_sv(t, "LNA") || starts_with_sv(t, "MIC") ||
            starts_with_sv(t, "ANT")) {
            return true;
        }
    }
    if (starts_with_sv(up, "RF_") || ends_with_sv(up, "_RF") || starts_with_sv(up, "PA_") ||
        ends_with_sv(up, "_PA") || starts_with_sv(up, "ANA_")) {
        return true;
    }
    return false;
}

bool is_sensor_net_name(std::string_view full_up, const std::vector<std::string>& toks) {
    if (contains_sv(full_up, "/SENSOR/")) return true;
    for (const std::string& t : toks) {
        if (t == "SENSOR") return true;
    }
    return false;
}

bool is_numbered_token(std::string_view tok, std::string_view prefix) {
    if (!starts_with_sv(tok, prefix) || tok.size() <= prefix.size()) return false;
    for (std::size_t i = prefix.size(); i < tok.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(tok[i]))) return false;
    }
    return true;
}

bool is_control_or_enable_name(std::string_view up, const std::vector<std::string>& toks) {
    if (has_control_signal_suffix(up)) return true;
    static constexpr std::string_view kControlToks[] = {
        "EN",     "ENABLE", "PGOOD",  "PG",     "RESET",  "RST",    "NRST",   "CS",
        "CSN",    "SCL",    "SDA",    "IRQ",    "INT",    "INTN",   "SHDN",   "FAULT",
        "FLT",    "ALERT",  "FB",     "SENSE",  "ISENSE", "BOOT0",  "BOOT1",  "WAKE",
        "COMP",   "ILIM",   "WP",     "HOLD",   "LATCH",  "PWM",    "DIR",    "STEP",
    };
    for (const std::string& t : toks) {
        for (std::string_view k : kControlToks) {
            if (t == k) return true;
        }
        if (is_numbered_token(t, "PWM") || is_numbered_token(t, "DIR") ||
            is_numbered_token(t, "STEP")) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Part-kind heuristics (power, digital, analog/RF, mechanical "other")
// ---------------------------------------------------------------------------

std::string normalize_pin_fn_base(std::string_view pin_function, std::string_view pad_number) {
    std::string up = to_upper_ascii(trim_ws(pin_function));
    const std::string suffix = "_" + to_upper_ascii(pad_number);
    if (!pad_number.empty() && up.size() > suffix.size() && ends_with_sv(up, suffix)) {
        up.resize(up.size() - suffix.size());
    }
    return up;
}

bool is_mosfet_terminal_fn(const InferPinIncidence& pin, char kind) {
    if (pin.pin_function.empty()) return false;
    const std::string up = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
    if (kind == 'G') {
        return up == "G" || up == "G1" || up == "G2" || up == "GATE" || up == "GATE1" || up == "GATE2";
    }
    if (kind == 'D') {
        return up == "D" || up == "D1" || up == "D2" || up == "DRAIN" || up == "DRAIN1" || up == "DRAIN2";
    }
    if (kind == 'S') {
        return up == "S" || up == "S1" || up == "S2" || up == "SOURCE" || up == "SOURCE1" || up == "SOURCE2";
    }
    return false;
}

bool is_motor_driver_ic(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "U" && pre != "IC" && pre != "PS") return false;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kMotorDriverPatterns[] = {
        "DRV8",    "TPL7407", "ULN2003", "ULN2803", "TMC2",    "TMC5",    "A4988",
        "A4989",   "L298",    "L293",    "TB6612",  "MP65",    "STSPIN",  "BD63",
        "LV87",    "L62",     "BTN89",   "VNH",     "MC33926", "HBRIDGE", "H_BRIDGE",
        "MOTOR_DRIVER",
    };
    for (std::string_view pat : kMotorDriverPatterns) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_power_regulator_ic(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "VR" || pre == "REG") return true;
    if (pre != "U" && pre != "IC" && pre != "PS") return false;
    if (is_motor_driver_ic(part)) return true;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kRegPatterns[] = {
        "TLV62",   "TPS5",    "TPS6",    "TPS7",    "TLV7",    "LM25",    "LM26",    "LM78",
        "LM79",    "78L",     "79L",     "7805",    "7806",    "7808",    "7809",    "7812",
        "7815",    "7824",    "7905",    "7912",    "7915",    "LM1117",  "LD1117",  "AMS1117",
        "NCP1117", "AZ1117",  "MP15",    "MP23",    "MP24",    "AP6",     "AP2112",  "AP73",
        "SY8",     "AOZ",     "XL4",     "MT36",    "MIC5",    "XC62",    "ME62",    "RT90",
        "LP5907",  "LP29",    "LMR",     "LT13",    "LT3",     "LTC3",    "FAN53",   "BUCK",
        "BOOST",   "LDO",     "PMIC",    "DCDC",    "DC-DC",   "SMPS",    "VREG",    "REGULATOR",
        "CONVERTER","BQ24",   "BQ25",    "MCP738",  "MCP170",  "TP405",   "ST1S",    "MAX17",
        "LMZ",     "TPS2",    "LM731",   "ICL766",  "SLG5",    "HT73",    "SGM20",   "ADP1",
        "ADP7",
    };
    for (std::string_view pat : kRegPatterns) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_delay_line(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "L" && pre != "DL") return false;
    const std::string val_up = to_upper_ascii(trim_ws(part.value));
    if (val_up.size() < 3) return false;
    for (std::string_view unit : {"NS", "PS"}) {
        if (!ends_with_sv(val_up, unit)) continue;
        const std::string_view num = std::string_view(val_up).substr(0, val_up.size() - unit.size());
        if (num.empty()) continue;
        bool has_digit = false;
        bool valid = true;
        for (char c : num) {
            if (std::isdigit(static_cast<unsigned char>(c))) {
                has_digit = true;
            } else if (c != '.' && c != ',') {
                valid = false;
                break;
            }
        }
        if (has_digit && valid) return true;
    }
    return false;
}

bool is_power_inductor(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "FB") return false;  // ferrite bead
    if (pre != "L") return false;
    if (is_delay_line(part)) return false;
    const std::string val_up = to_upper_ascii(part.value);
    const std::string lib_up = to_upper_ascii(part.footprint_lib_id);
    if (contains_sv(lib_up, "FERRITE") || contains_sv(val_up, "FERRITE") || contains_sv(val_up, "BEAD")) {
        return false;
    }
    // Tiny nH RF inductors are RF, not power chokes.
    if (contains_sv(val_up, "NH") && !contains_sv(val_up, "UH") && !contains_sv(val_up, "MH")) {
        return false;
    }
    return true;
}

bool is_rf_inductor(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "L") return false;
    const std::string val_up = to_upper_ascii(part.value);
    return contains_sv(val_up, "NH") && !contains_sv(val_up, "UH") && !contains_sv(val_up, "MH");
}

bool is_power_fet(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "Q" && pre != "M") return false;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kFetPats[] = {
        "FET",     "MOSFET",  "NMOS",    "PMOS",    "IRF",     "SI23",    "SI4",
        "SI7",     "AO34",    "AON",     "AOD",     "DMG",     "DMTH",    "DMN",
        "DMP",     "FDS",     "FDMC",    "FDMS",    "BSC",     "STL",     "STP",
        "TO-220",  "TO-252",  "TO-263",  "DPAK",    "D2PAK",   "SOT-223", "POWERPAK",
        "POWERSO", "LFPAK",   "IPD",     "IPT",     "IPB",     "NTMFS",   "NVMFS",
        "CSD",     "SQJ",     "SON-8",   "WSON-8",  "DFN5X6",  "DFN3X3",  "TDSON",
        "SO-8FL",  "PQFN",    "506BT",
    };
    for (std::string_view pat : kFetPats) {
        if (contains_sv(text, pat)) return true;
    }
    // Pin-function fallback: dual half-bridge MOSFET package with G1/G2 and D/S terminals.
    bool g1 = false, g2 = false, ds1 = false, ds2 = false;
    for (const InferPinIncidence& pin : part.pins) {
        if (pin.pin_function.empty()) continue;
        const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
        if (fn == "G1" || fn == "GATE1") g1 = true;
        else if (fn == "G2" || fn == "GATE2") g2 = true;
        else if (fn == "D1" || fn == "S1" || fn == "DRAIN1" || fn == "SOURCE1") ds1 = true;
        else if (fn == "D2" || fn == "S2" || fn == "DRAIN2" || fn == "SOURCE2") ds2 = true;
    }
    return g1 && g2 && ds1 && ds2;
}

bool is_power_diode(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "D") return false;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    if (contains_sv(text, "LED")) return false;
    static constexpr std::string_view kDiodePats[] = {
        "SCHOTTKY","SS14",    "SS24",    "SS34",    "SS54",    "B5819",   "1N58",
        "MBR",     "TVS",     "SMBJ",    "SMAJ",    "SMCJ",    "SMB",     "SMC",
        "SMA",     "RECT",    "BRIDGE",  "MB6S",    "US1M",    "BAT54",
    };
    for (std::string_view pat : kDiodePats) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_fuse_or_protection(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "F" || pre == "PTC" || pre == "RV" || pre == "MOV") return true;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    return contains_sv(text, "FUSE") || contains_sv(text, "POLYFUSE") || contains_sv(text, "PTC");
}

bool has_fine_pitch(const InferPart& part) {
    return part.min_pad_pitch_um > 0.0 && part.min_pad_pitch_um <= 650.0;
}

bool is_bulk_capacitor(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "C") return false;
    const std::string ref_up = to_upper_ascii(part.refdes);
    const std::string lib_up = to_upper_ascii(part.footprint_lib_id);
    if (contains_sv(lib_up, "CP_") || contains_sv(lib_up, "ELECTROLYTIC") ||
        contains_sv(lib_up, "TANTALUM") || contains_sv(ref_up, "BULK") ||
        ref_up == "C_IN" || ref_up == "CIN" || ref_up == "C_OUT" || ref_up == "COUT") {
        return true;
    }
    const std::optional<double> uf = parse_capacitance_uf(part.value);
    return uf.has_value() && *uf >= 4.7;
}

bool is_power_connector(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "J" && pre != "P" && pre != "CON" && pre != "BT") return false;
    if (pre == "BT") return true;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kPwrConn[] = {
        "BARREL",  "DC_JACK", "TERMINALBLOCK", "XT60", "XT30", "ANDERSON",
        "BATT",    "BATTERY", "PWR_IN",  "POWER_IN", "DCIN",   "MOTOR",
    };
    for (std::string_view pat : kPwrConn) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_non_ic_refdes_prefix(std::string_view pre) {
    static constexpr std::string_view kNonIc[] = {
        "J",    "P",   "CON", "BT",  "JP",  "BUS", "SW",  "S",    "K",    "TP",
        "D",    "LED", "CR",  "VD",  "R",   "RN",  "RP",  "RR",   "C",    "L",
        "FB",   "POT", "CV",  "RV",  "F",   "PTC", "MOV", "Y",    "X",    "OSC",
        "H",    "MH",  "FID", "LOGO","G",   "MECH","Q",   "M",    "T",    "W",
        "AE",   "ANT", "MIC", "LS",  "SPK", "MK",
    };
    for (std::string_view p : kNonIc) {
        if (pre == p) return true;
    }
    return false;
}

bool is_esd_protection_part(const InferPart& part) {
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kEsdPats[] = {
        "USBLC", "PRTR5", "SRV05", "PESD", "RCLAMP", "UCLAMP", "TPD2E", "TPD4E", "TPD6E",
        "ESD5",  "ESD9",  "SP05",  "TVS_", "ESD_DIODE",
    };
    for (std::string_view pat : kEsdPats) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_analog_rf_part(const InferPart& part) {
    if (is_power_regulator_ic(part)) return false;
    if (is_delay_line(part)) return true;
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "AE" || pre == "ANT" || pre == "MIC" || pre == "LS" || pre == "SPK" || pre == "MK") {
        return true;
    }
    const std::string val_up = to_upper_ascii(part.value);
    const std::string text = val_up + " " + to_upper_ascii(part.footprint_lib_id);
    // Match thermistor values without matching ThermalPad / ThermalVias in footprints.
    if (contains_sv(val_up, "THERM") && !contains_sv(val_up, "THERMAL")) return true;
    static constexpr std::string_view kAnaPats[] = {
        "OPAMP",   "OP_AMP",  "OPA",     "LM358",   "LM324",   "TL07",    "TL08",
        "NE5532",  "MCP60",   "AD8",     "AD7",     "ADS1",    "INA1",    "INA2",
        "MAX4",    "LT1",     "LTC2",    "ADC",     "DAC",     "VREF",    "REF3",
        "REF5",    "TL431",   "LM4040",  "CODEC",   "PCM5",    "WM8",     "AUDIO",
        "SMA",     "U.FL",    "UFL",     "IPEX",    "COAX",    "BALUN",   "LNA",
        "SAW",     "SX12",    "CC11",    "CC25",    "SI44",    "ADF4",    "HMC",
        "MIXER",   "LORA",    "GNSS",    "GPS",     "UBLOX",   "ANTENNA", "NTC",
        "RTD",     "THERMISTOR", "THERMOCOUPLE", "LM35", "TMP1", "BMP2", "BME2", "SHT3",
        "IMU",     "MPU6",    "BMI",     "LIS3",    "PHOTODIODE", "COMPARATOR",
        "VALVE",   "TUBE",    "ECC8",    "12AX7",   "12AU7",   "EL84",    "EL34",
        "TDA8",    "TDA7",    "TDA2",    "TDA1",    "LM386",   "TPA3",    "CS43",
        "AK44",    "ADA4",    "MCP47",   "MCP48",   "MCP32",
    };
    for (std::string_view pat : kAnaPats) {
        if (contains_sv(text, pat)) return true;
    }
    return is_rf_inductor(part);
}

bool is_crystal_or_osc(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "Y" || pre == "X" || pre == "OSC") return true;
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    return contains_sv(text, "CRYSTAL") || contains_sv(text, "XTAL") || contains_sv(text, "OSCILLATOR") ||
           contains_sv(text, "TCXO") || contains_sv(text, "MEMS_OSC");
}

bool has_digital_bus_pin_function(const InferPart& part) {
    for (const InferPinIncidence& pin : part.pins) {
        if (pin.pin_function.empty()) continue;
        const std::string up = to_upper_ascii(pin.pin_function);
        if (is_gpio_pin_function(up)) return true;
        for (const std::string& t : split_tokens(up)) {
            if (t == "SCLK" || t == "SCK" || t == "MOSI" || t == "MISO" || t == "SDA" ||
                t == "SCL" || t == "SIO0" || t == "SIO1" || t == "SIO2" || t == "SIO3" ||
                t == "DQ0" || t == "SWDIO" || t == "SWCLK" || t == "TXD" || t == "RXD") {
                return true;
            }
        }
    }
    return false;
}

bool is_pure_digital_logic_ic(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (is_non_ic_refdes_prefix(pre)) return false;
    if (is_power_regulator_ic(part) || is_analog_rf_part(part) || is_esd_protection_part(part)) {
        return false;
    }
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kPureLogicPats[] = {
        "74HC",  "74HCT", "74LVC", "74AHC", "74AHCT", "74LS",  "74AC",  "74ACT",
        "74LV",  "74LVT", "74ALVC","74AUP", "74CB",   "SN74",  "CD40",  "CD74",
        "HEF40", "TXB",   "TXS",   "PCA95", "PCA96",  "MCP23", "PCF85",
    };
    for (std::string_view pat : kPureLogicPats) {
        if (contains_sv(text, pat)) return true;
    }
    return false;
}

bool is_digital_sensor_line(const InferBoard& board, std::string_view net_name,
                            const std::vector<std::size_t>& part_indices) {
    bool has_pure_logic = false;
    for (std::size_t pi : part_indices) {
        if (pi >= board.parts.size()) continue;
        const InferPart& p = board.parts[pi];
        if (p.is_dnp) continue;
        if (is_analog_rf_part(p)) return false;
        if (is_pure_digital_logic_ic(p)) has_pure_logic = true;
        for (const InferPinIncidence& pin : p.pins) {
            if (pin.net_name != net_name || pin.pin_function.empty()) continue;
            const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
            if (fn == "IN+" || fn == "IN-" || contains_sv(fn, "ADC") || contains_sv(fn, "AIN") ||
                contains_sv(fn, "AOUT") || contains_sv(fn, "ANALOG") || contains_sv(fn, "VREF") ||
                contains_sv(fn, "AREF")) {
                return false;
            }
        }
    }
    return has_pure_logic;
}

bool is_digital_ic(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (is_non_ic_refdes_prefix(pre)) return false;
    if (is_power_regulator_ic(part) || is_analog_rf_part(part) || is_esd_protection_part(part)) {
        return false;
    }
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kDigPats[] = {
        "STM32",   "ESP32",   "RP2040",  "RP235",   "ATMEGA",  "ATTINY",  "PIC1",
        "PIC2",    "PIC3",    "NRF5",    "LPC",     "SAMD",    "MSP430",  "ECP5",
        "ICE40",   "LFE5",    "XC7",     "MAX10",   "FPGA",    "MCU",     "CPU",
        "DDR",     "SDRAM",   "SRAM",    "PSRAM",   "MT41",    "MT48",    "IS42",
        "FLASH",   "W25Q",    "AT24",    "EEPROM",  "FT2232",  "FT232",   "CP210",
        "CH340",   "FE1.1",   "USB",     "74HC",    "74LVC",   "74AHC",   "SN74",
        "TXB",     "TXS",     "PCA9",    "MCP23",   "LAN87",   "KSZ",     "W5500",
        "CAN",     "RS485",   "BGA",     "LQFP",    "TQFP",    "QFP",     "QFN",
    };
    for (std::string_view pat : kDigPats) {
        if (contains_sv(text, pat)) return true;
    }
    if (is_active_ic_reference(part.refdes) && has_digital_bus_pin_function(part)) return true;
    return is_active_ic_reference(part.refdes) && part.pad_count >= 12;
}

bool is_power_mgmt_signal_pin(const InferPinIncidence& pin) {
    if (pin.pin_function.empty()) return false;
    const std::string up = to_upper_ascii(pin.pin_function);
    static constexpr std::string_view kPwrCtrl[] = {
        "EN",   "ENA",  "ENABLE", "UVLO", "OVLO", "PG",   "PGTH", "PGOOD", "STAT", "CHRG",
        "STDBY","PROG", "ISET",   "ILIM", "FB",   "ADJ",  "SNS",  "VOS",   "SS",   "COMP",
        "BYP",  "CAP",  "LV",     "OSC",  "DV",   "DT",   "NC",   "DNC",   "SHDN",
    };
    for (const std::string& t : split_tokens(up)) {
        for (std::string_view k : kPwrCtrl) {
            if (t == k) return true;
        }
    }
    return false;
}

bool is_topological_power_ic(const InferPart& part,
                             const std::vector<std::size_t>& pwr_nets,
                             const std::vector<std::size_t>& gnd_nets,
                             const std::vector<std::size_t>& sig_nets,
                             const std::set<std::string>& sig_net_names) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre != "U" && pre != "IC" && pre != "VR" && pre != "REG" && pre != "PS") return false;
    if (part.pad_count <= 0 || part.pad_count > 12) return false;
    if (is_analog_rf_part(part) || is_esd_protection_part(part)) return false;
    if (pwr_nets.size() < 2 || gnd_nets.empty()) return false;
    if (sig_nets.empty()) return true;
    // Allow auxiliary power-control or status pins (EN, UVLO, PG, PROG, STAT, FB).
    bool saw_sig_pin = false;
    for (const InferPinIncidence& pin : part.pins) {
        if (pin.net_name.empty() || sig_net_names.count(pin.net_name) == 0) continue;
        saw_sig_pin = true;
        if (!is_power_mgmt_signal_pin(pin)) return false;
    }
    return saw_sig_pin;
}

bool is_active_part(const InferPart& part) {
    const std::string pre = refdes_prefix(part.refdes);
    if (is_active_ic_reference(part.refdes) || pre == "Q" || pre == "M" || pre == "VR" || pre == "REG" ||
        pre == "Y" || pre == "OSC" || pre == "L" || pre == "T" || pre == "K") {
        return true;
    }
    if (part.pad_count >= 3 && pre != "H" && pre != "MH" && pre != "FID" && pre != "LOGO" && pre != "G") {
        return true;
    }
    return false;
}

bool is_other_mechanical_part(const InferPart& part, std::size_t signal_net_count, std::size_t total_net_count) {
    const std::string pre = refdes_prefix(part.refdes);
    if (pre == "H" || pre == "MH" || pre == "FID" || pre == "LOGO" || pre == "G" ||
        pre == "MECH" || pre == "STANDOFF" || pre == "SCREW" || pre == "SHIELD") {
        if (signal_net_count == 0) return true;
    }
    const std::string text = to_upper_ascii(part.value + " " + part.footprint_lib_id);
    static constexpr std::string_view kMechPats[] = {
        "MOUNTINGHOLE", "MOUNTING_HOLE", "FIDUCIAL", "OSHW", "LOGO",
        "GRAPHIC",      "MECHANICAL",    "STANDOFF", "SCREW","SYMBOL_",
        "SILKSCREEN",   "TEXT",
    };
    for (std::string_view pat : kMechPats) {
        if (contains_sv(text, pat) && signal_net_count == 0) return true;
    }
    if (part.pad_count == 0 && total_net_count == 0) return true;
    if (part.is_dnp && signal_net_count == 0 && total_net_count == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Topological switching-node check (inductor <-> FET/diode/regulator bridge)
// ---------------------------------------------------------------------------

bool is_ground_net_quick(const InferBoard& board, std::string_view net_name) {
    if (net_name.empty()) return false;
    for (const InferNet& n : board.nets) {
        if (n.name == net_name && n.is_ground_rail) return true;
    }
    return power_name(net_name) == PowerName::Ground;
}

bool is_power_rail_net_quick(const InferBoard& board, std::string_view net_name) {
    if (net_name.empty()) return false;
    for (const InferNet& n : board.nets) {
        if (n.name == net_name && n.is_power_rail) return true;
    }
    return power_name(net_name) == PowerName::Supply;
}

bool net_has_bulk_cap_to_ground(const InferBoard& board, std::string_view net_name) {
    if (net_name.empty()) return false;
    for (const InferPart& part : board.parts) {
        if (part.is_dnp || !is_bulk_capacitor(part) || part.pins.size() != 2) continue;
        if (part.pins[0].net_name == net_name && is_ground_net_quick(board, part.pins[1].net_name)) return true;
        if (part.pins[1].net_name == net_name && is_ground_net_quick(board, part.pins[0].net_name)) return true;
    }
    return false;
}

bool is_connector_refdes_prefix(std::string_view pre) {
    return pre == "J" || pre == "P" || pre == "CON" || pre == "TB";
}

bool is_supply_pin_fn(const InferPinIncidence& pin) {
    if (pin.pin_function.empty()) return false;
    const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
    for (const std::string& t : split_tokens(fn)) {
        if (t == "VM" || t == "VIN" || t == "PVIN" || t == "VCC" || t == "PVCC" ||
            t == "VDD" || t == "PVDD" || t == "VS" || t == "VSUP" || t == "VPWR" ||
            t == "VBAT" || t == "VBUS") {
            return true;
        }
    }
    return false;
}

bool net_is_power_or_supply(const InferBoard& board, std::string_view net_name) {
    if (net_name.empty()) return false;
    if (is_power_rail_net_quick(board, net_name) || net_has_bulk_cap_to_ground(board, net_name)) {
        return true;
    }
    for (const InferPart& part : board.parts) {
        if (part.is_dnp) continue;
        const std::string pre = refdes_prefix(part.refdes);
        if (pre != "U" && pre != "IC" && pre != "VR" && pre != "REG" && pre != "PS") continue;
        for (const InferPinIncidence& pin : part.pins) {
            if (pin.net_name == net_name && is_supply_pin_fn(pin)) return true;
        }
    }
    return false;
}

bool net_is_ground_or_shunt(const InferBoard& board, std::string_view net_name) {
    if (net_name.empty()) return false;
    if (is_ground_net_quick(board, net_name)) return true;
    for (const InferPart& part : board.parts) {
        if (part.is_dnp || refdes_prefix(part.refdes) != "R" || part.pins.size() != 2) continue;
        const std::string& n0 = part.pins[0].net_name;
        const std::string& n1 = part.pins[1].net_name;
        if (n0 == n1) continue;
        const bool connects_to_gnd =
            (n0 == net_name && is_ground_net_quick(board, n1)) ||
            (n1 == net_name && is_ground_net_quick(board, n0));
        if (!connects_to_gnd) continue;
        const std::optional<double> ohm = parse_resistance_ohm(part.value);
        if (ohm.has_value() && *ohm <= 1.0 + 1e-9) return true;
    }
    return false;
}

bool is_motor_output_pin_fn(const InferPinIncidence& pin) {
    if (pin.pin_function.empty()) return false;
    const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
    static constexpr std::string_view kExact[] = {
        "AOUT1", "AOUT2", "BOUT1", "BOUT2", "OUTA", "OUTB", "OUT1", "OUT2",
        "OUT_A", "OUT_B", "OUT_U", "OUT_V", "OUT_W", "MOTORA", "MOTORB",
        "M1A", "M1B", "M2A", "M2B", "SH_A", "SH_B", "SH_C", "SH_U", "SH_V", "SH_W",
    };
    for (std::string_view k : kExact) {
        if (fn == k) return true;
    }
    return is_switch_pin_function(fn);
}

bool is_motor_control_pin_fn(const InferPinIncidence& pin) {
    if (pin.pin_function.empty()) return false;
    const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
    if (is_gpio_pin_function(fn)) return false;
    static constexpr std::string_view kCtrlToks[] = {
        "STEP", "DIR", "PWM", "AIN1", "AIN2", "BIN1", "BIN2", "IN1", "IN2", "INH",
        "SLEEP", "NSLEEP", "EN", "ENABLE", "NEN", "BRAKE", "A1HS", "A1LS", "A2HS",
        "A2LS", "B1HS", "B1LS", "B2HS", "B2LS", "GH", "GL", "GHA", "GHB", "GHC",
        "GLA", "GLB", "GLC",
    };
    for (const std::string& t : split_tokens(fn)) {
        for (std::string_view k : kCtrlToks) {
            if (t == k) return true;
        }
        if (is_numbered_token(t, "PWM") || is_numbered_token(t, "STEP") ||
            is_numbered_token(t, "DIR")) {
            return true;
        }
    }
    return false;
}

bool is_motor_or_bridge_switching_node(const InferBoard& board, std::string_view net_name,
                                       const std::vector<std::size_t>& part_indices) {
    std::size_t fitted_count = 0;
    bool has_motor_driver = false;
    bool has_power_reg = false;
    bool has_connector = false;
    bool has_power_connector = false;
    bool has_motor_out_pin = false;
    bool has_non_output_driver_pin = false;
    bool has_dual_fet_midpoint = false;
    bool has_power_block_fet = false;
    int fet_count = 0;
    int hi_fet_count = 0;
    int lo_fet_count = 0;

    for (std::size_t pi : part_indices) {
        if (pi >= board.parts.size()) continue;
        const InferPart& p = board.parts[pi];
        if (p.is_dnp) continue;
        if (is_analog_rf_part(p)) return false;
        ++fitted_count;

        const std::string pre = refdes_prefix(p.refdes);
        if (is_connector_refdes_prefix(pre)) has_connector = true;
        if (is_power_connector(p)) has_power_connector = true;

        const bool motor_drv = is_motor_driver_ic(p);
        if (motor_drv) has_motor_driver = true;
        if (is_power_regulator_ic(p)) has_power_reg = true;

        if (motor_drv) {
            for (const InferPinIncidence& pin : p.pins) {
                if (pin.net_name != net_name || pin.pin_function.empty()) continue;
                if (is_motor_output_pin_fn(pin)) {
                    has_motor_out_pin = true;
                } else if (is_motor_control_pin_fn(pin) || is_supply_pin_fn(pin)) {
                    has_non_output_driver_pin = true;
                } else {
                    const std::string fn = normalize_pin_fn_base(pin.pin_function, pin.pad_number);
                    for (const std::string& t : split_tokens(fn)) {
                        if (t == "SCLK" || t == "SDATI" || t == "SDATO" || t == "SCS" ||
                            t == "SPI" || t == "SDA" || t == "SCL" || t == "FAULT" ||
                            t == "NFAULT" || t == "RESET" || t == "NRESET" || t == "STALL" ||
                            t == "BEMF" || t == "AISENP" || t == "AISENN" || t == "BISENP" ||
                            t == "BISENN" || t == "CP1" || t == "CP2" || t == "VCP" ||
                            t == "V5" || t == "VINT") {
                            has_non_output_driver_pin = true;
                            break;
                        }
                    }
                }
            }
        }

        if (pre == "Q" || pre == "M") {
            bool has_src_on_net = false;
            bool has_drn_on_net = false;
            bool has_gate_other = false;
            bool touches_sup = false;
            bool touches_gnd = false;
            for (const InferPinIncidence& pin : p.pins) {
                if (pin.net_name == net_name) {
                    if (is_mosfet_terminal_fn(pin, 'S')) has_src_on_net = true;
                    if (is_mosfet_terminal_fn(pin, 'D')) has_drn_on_net = true;
                } else if (!pin.net_name.empty()) {
                    if (is_mosfet_terminal_fn(pin, 'G')) has_gate_other = true;
                    if (net_is_power_or_supply(board, pin.net_name)) touches_sup = true;
                    if (net_is_ground_or_shunt(board, pin.net_name)) touches_gnd = true;
                }
            }
            if (has_src_on_net && has_drn_on_net && has_gate_other) {
                has_dual_fet_midpoint = true;
            }
            if (is_power_fet(p)) {
                ++fet_count;
                if (touches_sup) ++hi_fet_count;
                if (touches_gnd) ++lo_fet_count;
                if (touches_sup && touches_gnd) has_power_block_fet = true;
            }
        }
    }

    if (fitted_count < 2 || fitted_count > 6 || has_non_output_driver_pin) return false;
    if (net_has_bulk_cap_to_ground(board, net_name)) return false;

    if (has_dual_fet_midpoint && (has_connector || has_motor_driver || has_power_reg)) return true;
    if (has_power_block_fet && (has_motor_driver || has_power_reg) && has_connector) return true;
    if (fet_count >= 2 && hi_fet_count >= 1 && lo_fet_count >= 1 &&
        (has_connector || has_motor_driver || has_power_reg)) {
        return true;
    }
    if (has_motor_driver && (has_power_connector || (has_connector && has_motor_out_pin))) return true;
    return false;
}

bool is_motor_driver_control_net(const InferBoard& board, std::string_view net_name,
                                 const std::vector<std::size_t>& part_indices) {
    bool has_driver = false;
    bool has_fet_gate = false;
    for (std::size_t pi : part_indices) {
        if (pi >= board.parts.size()) continue;
        const InferPart& p = board.parts[pi];
        if (p.is_dnp) continue;
        const bool drv = is_motor_driver_ic(p);
        if (drv || is_power_regulator_ic(p)) {
            has_driver = true;
            if (drv) {
                for (const InferPinIncidence& pin : p.pins) {
                    if (pin.net_name == net_name && is_motor_control_pin_fn(pin)) return true;
                }
            }
        }
        const std::string pre = refdes_prefix(p.refdes);
        if (pre == "Q" || pre == "M") {
            for (const InferPinIncidence& pin : p.pins) {
                if (pin.net_name == net_name && is_mosfet_terminal_fn(pin, 'G')) {
                    has_fet_gate = true;
                }
            }
        }
    }
    return has_driver && has_fet_gate;
}

bool is_topological_switching_node(const InferBoard& board, std::string_view net_name,
                                   const std::vector<std::size_t>& part_indices) {
    std::size_t fitted_count = 0;
    bool has_inductor = false;
    bool has_regulator = false;
    bool has_fet = false;
    bool has_diode = false;
    bool has_sw_pin_fn = false;
    bool has_cap_to_gnd = false;
    int fet_count = 0;
    std::vector<std::size_t> inductor_indices;
    std::vector<std::size_t> ic_indices;

    for (std::size_t pi : part_indices) {
        if (pi >= board.parts.size()) continue;
        const InferPart& p = board.parts[pi];
        // Exclude unfitted (DNP) components from supplying active switch-node evidence.
        if (p.is_dnp) continue;
        ++fitted_count;
        if (is_power_inductor(p)) {
            has_inductor = true;
            inductor_indices.push_back(pi);
        }
        if (is_power_regulator_ic(p)) has_regulator = true;
        if (is_power_fet(p)) {
            has_fet = true;
            ++fet_count;
        }
        if (is_power_diode(p)) has_diode = true;
        const std::string pre = refdes_prefix(p.refdes);
        if (pre == "U" || pre == "IC" || pre == "VR" || pre == "REG" || pre == "PS") {
            ic_indices.push_back(pi);
        }
        if (pre == "C" && p.pins.size() == 2) {
            if ((p.pins[0].net_name == net_name && is_ground_net_quick(board, p.pins[1].net_name)) ||
                (p.pins[1].net_name == net_name && is_ground_net_quick(board, p.pins[0].net_name))) {
                has_cap_to_gnd = true;
            }
        }
        for (const InferPinIncidence& pin : p.pins) {
            if (pin.net_name != net_name) continue;
            if (is_switch_pin_function(pin.pin_function)) {
                has_sw_pin_fn = true;
            }
        }
    }
    if (fitted_count < 2 || fitted_count > 6 || !has_inductor) return false;
    if (has_regulator || has_sw_pin_fn || (has_fet && (has_diode || fet_count >= 2))) return true;

    // General unnamed buck/boost regulator topology:
    // A fitted 2-pin power inductor bridges an IC with unnamed switch pads (and no shunt
    // decoupling capacitor to ground on the switch node) to an output power rail or bulk cap.
    if (has_cap_to_gnd || ic_indices.empty()) return false;
    std::vector<std::string> inductor_other_nets;
    for (std::size_t li : inductor_indices) {
        const InferPart& ind = board.parts[li];
        if (ind.pins.size() != 2) continue;
        const std::string& other =
            (ind.pins[0].net_name == net_name) ? ind.pins[1].net_name : ind.pins[0].net_name;
        if (other.empty() || other == net_name) continue;
        if (is_power_rail_net_quick(board, other) || net_has_bulk_cap_to_ground(board, other)) {
            inductor_other_nets.push_back(other);
        }
    }
    if (inductor_other_nets.empty()) return false;

    for (std::size_t ui : ic_indices) {
        const InferPart& ic = board.parts[ui];
        int sw_pad_count = 0;
        bool has_non_sw_named_pin = false;
        bool ic_has_power = false;
        bool ic_has_gnd = false;
        bool ic_touches_other = false;
        for (const InferPinIncidence& pin : ic.pins) {
            if (pin.net_name == net_name) {
                ++sw_pad_count;
                if (!pin.pin_function.empty() && !is_switch_pin_function(pin.pin_function)) {
                    has_non_sw_named_pin = true;
                }
            } else {
                if (is_power_rail_net_quick(board, pin.net_name) ||
                    net_has_bulk_cap_to_ground(board, pin.net_name)) {
                    ic_has_power = true;
                }
                if (is_ground_net_quick(board, pin.net_name)) ic_has_gnd = true;
                for (const std::string& other : inductor_other_nets) {
                    if (pin.net_name == other) ic_touches_other = true;
                }
            }
        }
        if (has_non_sw_named_pin || !ic_has_power || !ic_has_gnd) continue;
        if (sw_pad_count >= 2 || (ic_touches_other && ic.pad_count <= 32)) return true;
    }
    return false;
}

// Distinguish IC-to-IC logic phase control inputs (for example shift register to driver)
// from high-current switched phase outputs and converter phase returns.
bool is_logic_phase_control_net(const InferBoard& board, std::string_view net_name,
                                const std::vector<std::size_t>& part_indices) {
    if (part_indices.empty()) return false;
    bool has_ic = false;
    for (std::size_t pi : part_indices) {
        if (pi >= board.parts.size()) continue;
        const InferPart& p = board.parts[pi];
        if (p.is_dnp) continue;
        if (is_power_inductor(p) || is_power_fet(p) || is_power_diode(p)) return false;
        const std::string pre = refdes_prefix(p.refdes);
        if (pre == "J" || pre == "P" || pre == "CON" || pre == "TB" || pre == "X" || pre == "C") {
            return false;
        }
        if (pre == "U" || pre == "IC" || pre == "VR" || pre == "REG" || pre == "PS") {
            has_ic = true;
        }
        for (const InferPinIncidence& pin : p.pins) {
            if (pin.net_name == net_name && is_switch_pin_function(pin.pin_function)) {
                return false;
            }
        }
    }
    return has_ic;
}

// Gather unique valid part indices for net `net_idx` (using `part_indices` or falling back to `part.pins`).
std::vector<std::size_t> gather_net_parts(const InferBoard& board, std::size_t net_idx) {
    std::vector<std::size_t> pts;
    if (net_idx >= board.nets.size()) return pts;
    const InferNet& net = board.nets[net_idx];
    for (std::size_t pi : net.part_indices) {
        if (pi < board.parts.size()) pts.push_back(pi);
    }
    if (pts.empty() && !net.name.empty()) {
        for (std::size_t pi = 0; pi < board.parts.size(); ++pi) {
            for (const InferPinIncidence& pin : board.parts[pi].pins) {
                if (pin.net_name == net.name) {
                    pts.push_back(pi);
                    break;
                }
            }
        }
    }
    std::sort(pts.begin(), pts.end());
    pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
    return pts;
}

// ---------------------------------------------------------------------------
// Deterministic Louvain-style modularity optimization (single component)
// ---------------------------------------------------------------------------

struct WeightedEdge {
    int to = 0;
    double weight = 0.0;
};

// Returns community ID per node in [0..n-1], compacted in canonical order (by smallest node index).
std::vector<int> run_deterministic_louvain(int n, const std::vector<std::vector<WeightedEdge>>& base_adj,
                                           double resolution, int max_passes) {
    std::vector<int> result(static_cast<std::size_t>(n));
    std::iota(result.begin(), result.end(), 0);
    if (n <= 2) return result;

    int cur_n = n;
    std::vector<std::vector<WeightedEdge>> cur_adj = base_adj;
    std::vector<double> self_w(static_cast<std::size_t>(cur_n), 0.0);

    // Map each original node [0..n-1] -> current super-node [0..cur_n-1].
    std::vector<int> orig_to_cur(static_cast<std::size_t>(n));
    std::iota(orig_to_cur.begin(), orig_to_cur.end(), 0);

    for (int level = 0; level < 8; ++level) {
        std::vector<double> deg(static_cast<std::size_t>(cur_n), 0.0);
        double two_m = 0.0;
        for (int u = 0; u < cur_n; ++u) {
            double ku = self_w[static_cast<std::size_t>(u)];
            for (const WeightedEdge& e : cur_adj[static_cast<std::size_t>(u)]) {
                ku += e.weight;
            }
            deg[static_cast<std::size_t>(u)] = ku;
            two_m += ku;
        }
        if (two_m <= 1e-12) break;

        std::vector<int> comm(static_cast<std::size_t>(cur_n));
        std::iota(comm.begin(), comm.end(), 0);
        std::vector<double> sigma_tot = deg;

        bool any_move_in_level = false;
        const int passes = std::max(1, max_passes);
        for (int pass = 0; pass < passes; ++pass) {
            bool moved = false;
            for (int u = 0; u < cur_n; ++u) {
                const int old_c = comm[static_cast<std::size_t>(u)];
                const double ku = deg[static_cast<std::size_t>(u)];

                // Accumulate edge weights from u to neighbor communities in deterministic order.
                std::map<int, double> k_to;
                k_to[old_c] = 0.0;
                for (const WeightedEdge& e : cur_adj[static_cast<std::size_t>(u)]) {
                    k_to[comm[static_cast<std::size_t>(e.to)]] += e.weight;
                }

                sigma_tot[static_cast<std::size_t>(old_c)] -= ku;

                int best_c = old_c;
                const double old_gain = k_to[old_c] - resolution * (ku * sigma_tot[static_cast<std::size_t>(old_c)]) / two_m;
                double best_gain = old_gain;

                for (const auto& [cand_c, ki_in] : k_to) {
                    const double gain = ki_in - resolution * (ku * sigma_tot[static_cast<std::size_t>(cand_c)]) / two_m;
                    if (gain > best_gain + 1e-12) {
                        best_gain = gain;
                        best_c = cand_c;
                    }
                }

                comm[static_cast<std::size_t>(u)] = best_c;
                sigma_tot[static_cast<std::size_t>(best_c)] += ku;
                if (best_c != old_c) {
                    moved = true;
                    any_move_in_level = true;
                }
            }
            if (!moved) break;
        }

        if (!any_move_in_level) break;

        // Compact communities in ascending order of first appearance (canonical node order).
        std::vector<int> remap(static_cast<std::size_t>(cur_n), -1);
        int next_cid = 0;
        for (int u = 0; u < cur_n; ++u) {
            const int c = comm[static_cast<std::size_t>(u)];
            if (remap[static_cast<std::size_t>(c)] < 0) {
                remap[static_cast<std::size_t>(c)] = next_cid++;
            }
        }
        for (int i = 0; i < n; ++i) {
            orig_to_cur[static_cast<std::size_t>(i)] =
                remap[static_cast<std::size_t>(comm[static_cast<std::size_t>(orig_to_cur[static_cast<std::size_t>(i)])])];
        }

        if (next_cid >= cur_n || next_cid <= 1) break;

        // Aggregate super-graph for the next level.
        std::vector<double> next_self(static_cast<std::size_t>(next_cid), 0.0);
        std::vector<std::map<int, double>> next_edges(static_cast<std::size_t>(next_cid));
        for (int u = 0; u < cur_n; ++u) {
            const int cu = remap[static_cast<std::size_t>(comm[static_cast<std::size_t>(u)])];
            next_self[static_cast<std::size_t>(cu)] += self_w[static_cast<std::size_t>(u)];
            for (const WeightedEdge& e : cur_adj[static_cast<std::size_t>(u)]) {
                const int cv = remap[static_cast<std::size_t>(comm[static_cast<std::size_t>(e.to)])];
                if (cu == cv) {
                    next_self[static_cast<std::size_t>(cu)] += e.weight;
                } else {
                    next_edges[static_cast<std::size_t>(cu)][cv] += e.weight;
                }
            }
        }

        cur_n = next_cid;
        self_w = std::move(next_self);
        cur_adj.assign(static_cast<std::size_t>(cur_n), {});
        for (int c = 0; c < cur_n; ++c) {
            for (const auto& [nbr, w] : next_edges[static_cast<std::size_t>(c)]) {
                cur_adj[static_cast<std::size_t>(c)].push_back({nbr, w});
            }
        }
    }

    return orig_to_cur;
}

// ---------------------------------------------------------------------------
// JSON formatting helpers (locale-independent)
// ---------------------------------------------------------------------------

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xF]);
                    out.push_back(kHex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_double(double v) {
    if (!std::isfinite(v)) return "0.0";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(4) << v;
    std::string s = oss.str();
    // Trim redundant trailing zeros while keeping at least one decimal digit (e.g. "1.0").
    const std::size_t dot = s.find('.');
    if (dot != std::string::npos) {
        while (s.size() > dot + 2 && s.back() == '0') s.pop_back();
    }
    return s;
}

// Helper: infer RegionKind from an explicit domain_label string.
std::optional<RegionKind> kind_from_domain_label(std::string_view label) {
    const std::string lo = to_lower_ascii(trim_ws(label));
    if (lo.empty()) return std::nullopt;
    if (lo == "power" || lo == "psu" || lo == "buck" || lo == "boost" || lo == "ldo" ||
        lo == "dcdc" || lo == "pmic" || lo == "power_stage" || contains_sv(lo, "power") ||
        contains_sv(lo, "ldo") || contains_sv(lo, "buck") || contains_sv(lo, "boost")) {
        return RegionKind::Power;
    }
    if (lo == "analog_rf" || lo == "analog" || lo == "rf" || lo == "rx" || lo == "tx" ||
        lo == "pa" || lo == "lna" || lo == "audio" || lo == "sensor" || contains_sv(lo, "analog") ||
        contains_sv(lo, "rf") || contains_sv(lo, "lna") || contains_sv(lo, "audio")) {
        return RegionKind::AnalogRf;
    }
    if (lo == "digital" || lo == "clock" || lo == "clk" || lo == "mcu" || lo == "fpga" ||
        lo == "ddr" || lo == "memory" || lo == "usb" || lo == "bus" || contains_sv(lo, "digital") ||
        contains_sv(lo, "clock")) {
        return RegionKind::Digital;
    }
    if (lo == "mixed") return RegionKind::Mixed;
    if (lo == "other" || lo == "mechanical" || lo == "mech") return RegionKind::Other;
    return std::nullopt;
}

bool is_clock_domain_region(const DiscoveredRegion& r) {
    const std::string lo = to_lower_ascii(r.domain_label);
    if (lo == "clock" || lo == "clk" || contains_sv(lo, "clock") || contains_sv(lo, "pll")) {
        return true;
    }
    return r.evidence.has_clock_or_high_speed;
}

std::string make_unique_region_name(const std::string& base, std::set<std::string>& used) {
    if (used.insert(base).second) return base;
    for (int idx = 2; idx < 100000; ++idx) {
        const std::string cand = base + "_" + std::to_string(idx);
        if (used.insert(cand).second) return cand;
    }
    return base;
}

// ---------------------------------------------------------------------------
// KiCad AST metadata helpers for build_infer_board_from_kicad_pcb
// ---------------------------------------------------------------------------

std::string parent_sheet_path_from_kicad_path(std::string_view full_path) {
    const std::string s = trim_ws(full_path);
    if (s.empty()) return {};
    const std::size_t last_slash = s.rfind('/');
    if (last_slash == std::string::npos || last_slash == 0) {
        // Root sheet symbol: "/<sym-uuid>" has no sub-sheet parent.
        return {};
    }
    return s.substr(0, last_slash);
}

void extract_footprint_hierarchy(const KiCadPcb& pcb, const KiCadFootprint& fp,
                                 InferPart& out_part, std::string& out_tstamp) {
    if (fp.top_level_index >= pcb.root.items.size()) return;
    const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
    if (!node.is_list) return;

    for (std::size_t i = 1; i < node.items.size(); ++i) {
        const KiCadSExpr& child = node.items[i];
        if (!child.is_list || child.items.empty()) continue;
        const std::string& head = child.head();
        if (head == "path" && child.items.size() >= 2) {
            out_part.sheet_path = parent_sheet_path_from_kicad_path(child.atom_at(1));
        } else if (head == "sheetname" && child.items.size() >= 2) {
            if (out_part.sheet_name.empty()) out_part.sheet_name = trim_ws(child.atom_at(1));
        } else if (head == "tstamp" && child.items.size() >= 2) {
            out_tstamp = trim_ws(child.atom_at(1));
        } else if (head == "property" && child.items.size() >= 3) {
            const std::string key = to_lower_ascii(trim_ws(child.atom_at(1)));
            const std::string val = trim_ws(child.atom_at(2));
            if (key == "sheetname" && out_part.sheet_name.empty()) {
                out_part.sheet_name = val;
            }
        }
    }
}

std::map<std::string, std::vector<std::string>> extract_kicad_groups_by_member_uuid(const KiCadPcb& pcb) {
    std::map<std::string, std::vector<std::string>> uuid_to_groups;
    if (!pcb.root.is_list) return uuid_to_groups;

    int unnamed_counter = 0;
    for (std::size_t i = 1; i < pcb.root.items.size(); ++i) {
        const KiCadSExpr& child = pcb.root.items[i];
        if (!child.is_list || child.head() != "group") continue;

        std::string gname;
        std::string guuid;
        std::vector<std::string> members;
        // KiCad 7/8/9/10 syntax: (group "GroupName" (uuid "...") (members "u1" "u2"))
        // or (group (name "GroupName") (id "...") (members ...))
        if (child.items.size() >= 2 && !child.items[1].is_list) {
            gname = trim_ws(child.items[1].atom);
        }
        for (std::size_t k = 1; k < child.items.size(); ++k) {
            const KiCadSExpr& sub = child.items[k];
            if (!sub.is_list || sub.items.empty()) continue;
            const std::string& sh = sub.head();
            if (sh == "name" && sub.items.size() >= 2 && gname.empty()) {
                gname = trim_ws(sub.atom_at(1));
            } else if ((sh == "uuid" || sh == "id") && sub.items.size() >= 2) {
                guuid = trim_ws(sub.atom_at(1));
            } else if (sh == "members") {
                for (std::size_t m = 1; m < sub.items.size(); ++m) {
                    const std::string u = trim_ws(sub.atom_at(m));
                    if (!u.empty()) members.push_back(u);
                }
            }
        }
        if (members.empty()) continue;
        if (gname.empty()) {
            gname = guuid.empty() ? ("group_" + std::to_string(++unnamed_counter)) : ("group_" + guuid);
        }
        for (const std::string& mu : members) {
            auto& vec = uuid_to_groups[mu];
            if (std::find(vec.begin(), vec.end(), gname) == vec.end()) {
                vec.push_back(gname);
            }
        }
    }
    for (auto& [u, vec] : uuid_to_groups) {
        std::sort(vec.begin(), vec.end());
    }
    return uuid_to_groups;
}

}  // namespace

bool is_decoupling_copper_pad(const KiCadPad& pad) {
    // Older inputs can omit the layer list. An explicit list with no copper is an aperture.
    return pad.pad_type != "np_thru_hole" && (!pad.has_layer_list || !pad.copper_layers.empty());
}

std::pair<const KiCadPad*, const KiCadPad*> decoupling_terminals(const KiCadFootprint& fp) {
    const KiCadPad* first = nullptr;
    const KiCadPad* second = nullptr;
    for (const auto& pad : fp.pads) {
        if (!is_decoupling_copper_pad(pad)) continue;
        if (!first) {
            first = &pad;
        } else if (pad.pad_number == first->pad_number) {
            if (pad.net_name != first->net_name) return {};
        } else if (!second) {
            second = &pad;
        } else if (pad.pad_number != second->pad_number || pad.net_name != second->net_name) {
            return {};
        }
    }
    if (!second) return {};
    return {first, second};
}

bool is_active_ic_reference(std::string_view ref) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    if (c0 == 'U' && std::isdigit(static_cast<unsigned char>(ref[1]))) return true;
    if (ref.size() >= 3 && c0 == 'I' &&
        static_cast<char>(std::toupper(static_cast<unsigned char>(ref[1]))) == 'C' &&
        std::isdigit(static_cast<unsigned char>(ref[2]))) {
        return true;
    }
    return false;
}

bool is_decoupling_ic(std::string_view ref, int copper_pads, int min_pins) {
    return is_active_ic_reference(ref) && copper_pads >= min_pins;
}

bool is_capacitor_reference(std::string_view ref) {
    if (ref.size() < 2) return false;
    const char c0 = static_cast<char>(std::toupper(static_cast<unsigned char>(ref[0])));
    return c0 == 'C' && std::isdigit(static_cast<unsigned char>(ref[1]));
}

bool is_canonical_ground_net(std::string_view name) {
    return power_name(name) == PowerName::Ground;
}

bool is_canonical_supply_net(std::string_view name) {
    const auto kind = power_name(name);
    return kind == PowerName::Supply || kind == PowerName::Reference;
}

// ---------------------------------------------------------------------------
// Public enum / string helpers
// ---------------------------------------------------------------------------

const char* region_net_role_name(RegionNetRole role) {
    switch (role) {
        case RegionNetRole::PowerRail: return "power_rail";
        case RegionNetRole::GroundRail: return "ground_rail";
        case RegionNetRole::SwitchingNode: return "switching_node";
        case RegionNetRole::ClockOrHighSpeed: return "clock_or_high_speed";
        case RegionNetRole::AnalogOrRf: return "analog_or_rf";
        case RegionNetRole::ControlOrEnable: return "control_or_enable";
        case RegionNetRole::DigitalSignal: return "digital_signal";
    }
    return "digital_signal";
}

bool region_net_role_is_global_rail(RegionNetRole role) {
    return role == RegionNetRole::PowerRail || role == RegionNetRole::GroundRail;
}

const char* region_kind_name(RegionKind kind) {
    switch (kind) {
        case RegionKind::Power: return "power";
        case RegionKind::Digital: return "digital";
        case RegionKind::AnalogRf: return "analog_rf";
        case RegionKind::Mixed: return "mixed";
        case RegionKind::Other: return "other";
    }
    return "digital";
}

std::optional<RegionKind> parse_region_kind(std::string_view text) {
    return kind_from_domain_label(text);
}

const char* region_source_name(RegionSource source) {
    switch (source) {
        case RegionSource::Floorplan: return "floorplan";
        case RegionSource::KiCadGroup: return "kicad_group";
        case RegionSource::Sheet: return "sheet";
        case RegionSource::NetlistCluster: return "netlist_cluster";
    }
    return "netlist_cluster";
}

const char* region_force_mode_name(RegionForceMode mode) {
    switch (mode) {
        case RegionForceMode::Auto: return "auto";
        case RegionForceMode::ForcePower: return "power";
        case RegionForceMode::ForceDigital: return "digital";
        case RegionForceMode::ForceAnalogRf: return "analog_rf";
    }
    return "auto";
}

// ---------------------------------------------------------------------------
// KiCadPcb read-only adapter
// ---------------------------------------------------------------------------

InferBoard build_infer_board_from_kicad_pcb(const KiCadPcb& pcb,
                                            const KiCadDesignRules* rules,
                                            std::string_view board_name) {
    InferBoard out;
    out.board_name = std::string(board_name);
    if (rules != nullptr) {
        if (rules->board_rules.min_track_width_um.has_value() && *rules->board_rules.min_track_width_um > 0.0) {
            out.default_track_width_um = *rules->board_rules.min_track_width_um;
        }
        if (rules->board_rules.min_clearance_um.has_value() && *rules->board_rules.min_clearance_um > 0.0) {
            out.default_clearance_um = *rules->board_rules.min_clearance_um;
        }
    }

    const auto group_map = extract_kicad_groups_by_member_uuid(pcb);

    // Discover differential pair net names via existing clean-room helper.
    std::set<std::string> diff_pair_nets;
    for (const DiffPairIntent& dp : discover_diff_pairs_by_name(pcb)) {
        diff_pair_nets.insert(dp.net_p);
        diff_pair_nets.insert(dp.net_n);
    }

    out.parts.reserve(pcb.footprints.size());
    std::map<std::string, std::vector<std::size_t>> net_to_parts;
    std::map<std::string, int> net_pad_counts;

    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const KiCadFootprint& fp = pcb.footprints[fi];
        InferPart part;
        part.uuid = fp.uuid;
        part.refdes = !fp.reference.empty() ? fp.reference
                    : (!fp.uuid.empty() ? fp.uuid : ("FP_" + std::to_string(fi)));
        part.value = fp.value;
        part.footprint_lib_id = fp.library_id;
        part.pad_count = static_cast<int>(fp.pads.size());
        if (refdes_prefix(part.refdes) == "C") {
            part.two_copper_terminals = decoupling_terminals(fp).first != nullptr;
        }

        std::string tstamp;
        extract_footprint_hierarchy(pcb, fp, part, tstamp);
        PowerInputs inputs;
        inputs.footprint = read_footprint_power(pcb, fp);
        part.is_dnp = inputs.footprint.dnp;
        part.power_diss_w = resolve_operating_power(part.refdes, std::move(inputs)).watts;

        auto attach_groups = [&](const std::string& id) {
            if (id.empty()) return;
            auto it = group_map.find(id);
            if (it == group_map.end()) return;
            for (const std::string& g : it->second) {
                if (std::find(part.kicad_groups.begin(), part.kicad_groups.end(), g) == part.kicad_groups.end()) {
                    part.kicad_groups.push_back(g);
                }
            }
        };
        attach_groups(fp.uuid);
        attach_groups(tstamp);
        std::sort(part.kicad_groups.begin(), part.kicad_groups.end());

        // Compute minimum inter-pad pitch and pad bounding-box area (mm^2).
        double min_pitch = std::numeric_limits<double>::infinity();
        Box pbb;
        const std::size_t np = fp.pads.size();
        for (std::size_t a = 0; a < np; ++a) {
            const KiCadPad& pad = fp.pads[a];
            pbb.add(pad.position_um);
            if (!is_decoupling_copper_pad(pad)) {
                ++part.non_copper_pads;
            } else if (!pad.net_name.empty() && !starts_with_sv(pad.net_name, "unconnected-(")) {
                InferPinIncidence inc;
                inc.pad_number = pad.pad_number;
                inc.net_name = pad.net_name;
                inc.pin_function = pad.pin_function;
                inc.pin_type = pad.pin_type;
                part.pins.push_back(std::move(inc));
                net_to_parts[pad.net_name].push_back(fi);
                net_pad_counts[pad.net_name] += 1;
            }
            if (np <= 256) {
                for (std::size_t b = a + 1; b < np; ++b) {
                    const double d = norm(fp.pads[a].position_um - fp.pads[b].position_um);
                    if (d > 10.0 && d < min_pitch) {
                        min_pitch = d;
                    }
                }
            }
        }
        if (std::isfinite(min_pitch)) {
            part.min_pad_pitch_um = min_pitch;
        }
        if (!pbb.empty()) {
            const double w_mm = std::max(0.0, (pbb.x1 - pbb.x0) * 1e-3);
            const double h_mm = std::max(0.0, (pbb.y1 - pbb.y0) * 1e-3);
            part.body_area_mm2 = w_mm * h_mm;
        }
        out.parts.push_back(std::move(part));
    }

    // Build InferNets from pcb.nets (preserving only non-empty, non-unconnected nets with pads).
    std::set<std::string> emitted_nets;
    auto add_net = [&](const std::string& net_name) {
        if (net_name.empty() || starts_with_sv(net_name, "unconnected-(")) return;
        if (!emitted_nets.insert(net_name).second) return;
        auto it = net_to_parts.find(net_name);
        if (it == net_to_parts.end() || it->second.empty()) return;

        InferNet inet;
        inet.name = net_name;
        inet.part_indices = it->second;
        std::sort(inet.part_indices.begin(), inet.part_indices.end());
        inet.part_indices.erase(std::unique(inet.part_indices.begin(), inet.part_indices.end()),
                                inet.part_indices.end());
        inet.pad_count = net_pad_counts[net_name];
        inet.is_diff_pair = diff_pair_nets.count(net_name) > 0;

        if (rules != nullptr) {
            const std::vector<std::string> classes = rules->net_classes_for_net(net_name);
            for (const std::string& cname : classes) {
                if (inet.net_class.empty() && cname != "Default") {
                    inet.net_class = cname;
                }
                if (const KiCadNetClass* nc = rules->find_net_class(cname)) {
                    if (nc->track_width_um.has_value() && *nc->track_width_um > inet.track_width_um) {
                        inet.track_width_um = *nc->track_width_um;
                    }
                    if (nc->clearance_um.has_value() && *nc->clearance_um > inet.clearance_um) {
                        inet.clearance_um = *nc->clearance_um;
                    }
                }
            }
            if (inet.clearance_um >= 800.0) {
                inet.is_high_voltage = true;
            }
        }
        out.nets.push_back(std::move(inet));
    };

    for (const KiCadNet& kn : pcb.nets) {
        add_net(kn.name);
    }
    for (const auto& [name, _] : net_to_parts) {
        add_net(name);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Single-net role classification
// ---------------------------------------------------------------------------

// A bootstrap capacitor connects the switch node (or Kelvin PHASE return) to the driver's
// floating supply, directly or through a fitted series resistor (<= 100 ohm).
// A BOOT pin alone can also select the start mode of a processor.
static std::vector<BootstrapRelation> infer_bootstrap_relations(
    const InferBoard& board, const std::vector<InferNetClassification>& nets) {
    std::set<std::string> switches;
    std::set<std::string> global_rails;
    std::set<std::string> ground_rails;
    for (const auto& net : nets) {
        if (net.role == RegionNetRole::SwitchingNode) switches.insert(net.net_name);
        if (region_net_role_is_global_rail(net.role)) global_rails.insert(net.net_name);
        if (net.role == RegionNetRole::GroundRail) ground_rails.insert(net.net_name);
    }
    if (switches.empty()) return {};

    // Collect fitted driver (supply_net, switch_or_phase_net) pairs.
    // Exclude individual GPIO pins so a parallel driver can still use the same nets.
    std::map<std::pair<std::string, std::string>, std::set<std::string>> drivers;
    std::set<std::string> driver_supply_nets;
    for (const auto& part : board.parts) {
        const auto prefix = refdes_prefix(part.refdes);
        if (part.is_dnp ||
            (prefix != "U" && prefix != "IC" && prefix != "VR" && prefix != "REG" && prefix != "PS")) {
            continue;
        }
        bool has_active_switch_pin = false;
        for (const auto& pin : part.pins) {
            if (pin.net_name.empty() || !switches.count(pin.net_name)) continue;
            if (!is_gpio_pin_function(pin.pin_function)) {
                has_active_switch_pin = true;
                break;
            }
        }
        if (!has_active_switch_pin) continue;

        for (const auto& supply : part.pins) {
            if (supply.net_name.empty() || ground_rails.count(supply.net_name)) continue;
            if (is_gpio_pin_function(supply.pin_function)) continue;
            const bool supply_is_boot = is_bootstrap_token(supply.pin_function) ||
                                        is_bootstrap_token(strip_net_leaf(supply.net_name));
            if (!supply_is_boot) continue;
            for (const auto& sw : part.pins) {
                if (sw.net_name.empty() || sw.net_name == supply.net_name || global_rails.count(sw.net_name)) {
                    continue;
                }
                if (is_gpio_pin_function(sw.pin_function)) continue;
                if (is_bootstrap_token(sw.pin_function) || is_bootstrap_token(strip_net_leaf(sw.net_name))) {
                    continue;
                }
                const bool sw_ok =
                    switches.count(sw.net_name) > 0 || is_phase_return_pin_function(sw.pin_function);
                if (!sw_ok) continue;
                drivers[{supply.net_name, sw.net_name}].insert(part.refdes);
                driver_supply_nets.insert(supply.net_name);
            }
        }
    }
    if (drivers.empty()) return {};

    // Collect fitted 2-hop series bootstrap resistors (<= 100 ohm) from driver supply nets.
    std::map<std::string, std::set<std::string>> series_supply;
    for (const auto& res : board.parts) {
        if (res.is_dnp || refdes_prefix(res.refdes) != "R" || res.pins.size() != 2) continue;
        const std::string& n0 = res.pins[0].net_name;
        const std::string& n1 = res.pins[1].net_name;
        if (n0.empty() || n1.empty() || n0 == n1) continue;
        if (ground_rails.count(n0) || ground_rails.count(n1)) continue;
        const std::optional<double> ohm = parse_resistance_ohm(res.value);
        if (!ohm.has_value() || *ohm > 100.0 + 1e-9) continue;
        if (driver_supply_nets.count(n0) && !switches.count(n1) && !global_rails.count(n1)) {
            series_supply[n1].insert(n0);
        }
        if (driver_supply_nets.count(n1) && !switches.count(n0) && !global_rails.count(n0)) {
            series_supply[n0].insert(n1);
        }
    }

    std::vector<BootstrapRelation> result;
    for (const auto& cap : board.parts) {
        if (cap.is_dnp || refdes_prefix(cap.refdes) != "C" || cap.pins.size() != 2) continue;
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& cap_side = cap.pins[i].net_name;
            const auto& sw = cap.pins[1 - i].net_name;
            if (cap_side.empty() || sw.empty() || cap_side == sw) continue;
            auto it = drivers.find({cap_side, sw});
            if (it != drivers.end()) {
                for (const auto& driver : it->second) {
                    result.push_back({cap.refdes, driver, cap_side, sw});
                }
            }
            auto sit = series_supply.find(cap_side);
            if (sit != series_supply.end()) {
                for (const auto& driver_supply : sit->second) {
                    if (driver_supply == sw) continue;
                    auto dit = drivers.find({driver_supply, sw});
                    if (dit == drivers.end()) continue;
                    for (const auto& driver : dit->second) {
                        result.push_back({cap.refdes, driver, driver_supply, sw});
                    }
                }
            }
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return std::tie(a.cap_ref, a.driver_ref, a.supply_net, a.switch_net) <
               std::tie(b.cap_ref, b.driver_ref, b.supply_net, b.switch_net);
    });
    result.erase(std::unique(result.begin(), result.end(), [](const auto& a, const auto& b) {
                     return std::tie(a.cap_ref, a.driver_ref, a.supply_net, a.switch_net) ==
                            std::tie(b.cap_ref, b.driver_ref, b.supply_net, b.switch_net);
                 }),
                 result.end());
    return result;
}

// Remove the pad number that KiCad 10 adds to a pin function ("VIN_2" becomes "VIN").
static std::string pin_function_base(std::string_view pin_function, std::string_view pad_number) {
    std::string up = to_upper_ascii(pin_function);
    const std::string suffix = "_" + to_upper_ascii(pad_number);
    if (!pad_number.empty() && up.size() > suffix.size() && ends_with_sv(up, suffix)) {
        up.resize(up.size() - suffix.size());
    }
    return up;
}

static std::string without_trailing_digits(std::string text) {
    while (!text.empty() && std::isdigit(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

int converter_input_pin_rank(std::string_view pin_function, std::string_view pad_number) {
    const std::string up = pin_function_base(pin_function, pad_number);
    // IN+ and IN- are the inputs of an amplifier.
    if (up.find_first_of("+-~") != std::string::npos) return 0;
    int rank = 0;
    for (const std::string& token : split_tokens(up)) {
        const std::string t = without_trailing_digits(token);
        if (t == "EN" || t == "FB" || t == "SNS" || t == "SENSE" || t == "UVLO" || t == "PG" || t == "OK" ||
            t == "OUT" || t == "VOUT") {
            return 0;
        }
        if (t == "PVIN") rank = std::max(rank, 3);
        else if (t == "VIN" || t == "IN" || t == "INPUT") rank = std::max(rank, 2);
        else if (t == "AVIN" || t == "SVIN" || t == "VCC" || t == "PVCC" || t == "VDD" || t == "PVDD" ||
                 t == "VBAT" || t == "VBUS" || t == "VS" || t == "VSUP" || t == "VPWR") {
            rank = std::max(rank, 1);
        }
    }
    return rank;
}

// The number at the end of a pin function ("PVIN2" gives "2"). It connects an input pin to its stage.
static std::string pin_function_index(const InferPinIncidence& pin) {
    const std::string base = pin_function_base(pin.pin_function, pin.pad_number);
    return base.substr(without_trailing_digits(base).size());
}

// The words of a pin function without numbers ("VOUT_1" gives "VOUT").
static std::vector<std::string> pin_function_words(const InferPinIncidence& pin) {
    std::vector<std::string> words;
    for (const std::string& token : split_tokens(pin_function_base(pin.pin_function, pin.pad_number))) {
        std::string word = without_trailing_digits(token);
        if (!word.empty()) words.push_back(std::move(word));
    }
    return words;
}

static bool is_output_pin(const InferPinIncidence& pin) {
    const std::vector<std::string> words = pin_function_words(pin);
    return words.size() == 1 && (words[0] == "OUT" || words[0] == "VOUT" || words[0] == "PVOUT" || words[0] == "VO");
}

// A pin that controls, measures or has the internal supply. It never gives power to the output.
static bool is_control_pin(const InferPinIncidence& pin) {
    static const std::set<std::string> kWords = {
        "EN",   "ENA",  "ENABLE", "INH",  "SHDN", "RUN",  "ON",   "OFF",   "UVLO", "FB",   "VFB",  "VOS",
        "SNS",  "SENSE", "ADJ",   "PG",   "PGOOD", "POK", "OK",   "SS",    "TR",   "TRK",  "COMP", "VC",
        "ITH",  "RT",   "FREQ",   "FSW",  "SYNC", "CLK",  "MODE", "PFM",   "ILIM", "ISET", "BIAS", "REF",
        "VREF", "REG",  "VREG",   "INTVCC", "SCL", "SDA", "BS",   "CB",    "NC",   "DNC",
        "DRVCC", "VL",  "LDO",    "CSS",  "DIM",
    };
    for (const std::string& word : pin_function_words(pin)) {
        if (kWords.count(word)) return true;
    }
    return false;
}

static bool is_bootstrap_pin(const InferPinIncidence& pin) {
    const std::vector<std::string> words = pin_function_words(pin);
    return std::any_of(words.begin(), words.end(), [](const std::string& w) {
        return w == "BS" || w == "BST" || w == "VBST" || w == "BOOT" || w == "CBOOT" || w == "VBOOT" || w == "BOOST" ||
               w == "CB" || w == "VB" || w == "HB";
    });
}

bool is_capacitor_part(std::string_view refdes, std::string_view footprint_lib_id) {
    const std::string pre = refdes_prefix(refdes);
    if (pre == "C") return true;
    if (pre.empty() || (pre.front() != 'C' && pre != "EC" && pre != "TC")) return false;
    const std::string lib = to_upper_ascii(footprint_lib_id);
    const std::string leaf = lib.substr(lib.rfind(':') + 1);
    return contains_sv(lib, "CAPACITOR") || starts_with_sv(leaf, "C_") || starts_with_sv(leaf, "CP_");
}

namespace {

enum class DiodeType { NotKnown, Rectifier, NotRectifier };

// Find if a diode is a rectifier. A part number that no list contains gives NotKnown, thus the lists
// do not have to be complete.
DiodeType diode_type(const InferPart& part) {
    const std::string value = to_upper_ascii(part.value);
    const std::string text = value + " " + to_upper_ascii(part.footprint_lib_id);
    bool rectifier = contains_sv(text, "SCHOTTKY") || contains_sv(text, "RECTIFIER");
    bool other = contains_sv(text, "TVS") || contains_sv(text, "ZENER") || contains_sv(text, "TRANSIL");
    const auto digit = [](const std::string& t, std::size_t i) {
        return i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]));
    };
    // A series name is evidence only if a digit follows it ("SS34", but not "SSOP").
    const auto series = [&](const std::string& t, std::initializer_list<std::string_view> names) {
        return std::any_of(names.begin(), names.end(),
                           [&](std::string_view n) { return starts_with_sv(t, n) && digit(t, n.size()); });
    };
    for (const std::string& t : split_tokens(text)) other |= t == "LED" || t == "LEDS";
    for (const std::string& t : split_tokens(value)) {
        rectifier |= series(t, {"SS", "SK", "SB", "SBR", "MBR", "MBRA", "MBRB", "MBRD", "MBRF", "MBRM", "MBRS",
                                "NRVB", "NRVBA", "NRVBS", "STPS", "PMEG", "PDS", "DFLS", "FSV", "CDBA", "CDBB", "ES", "US"});
        other |= series(t, {"SMAJ", "SMBJ", "SMCJ", "SMDJ", "SMLJ", "SMF", "P4KE", "P6KE", "P4SMA", "P6SMB", "SM6T",
                            "SM15T", "BZG", "BZV", "MMSZ", "MMBZ", "MM3Z", "MM5Z", "UDZ", "ESD", "PESD"}) ||
                 starts_with_sv(t, "BZT") || starts_with_sv(t, "BZX") || starts_with_sv(t, "PESD");
        // B120 to B560
        rectifier |= t.size() >= 4 && t[0] == 'B' && t[1] >= '1' && t[1] <= '5' && digit(t, 2) && t[3] == '0' && !digit(t, 4);
        if (starts_with_sv(t, "B58") && digit(t, 3) && digit(t, 4) && !digit(t, 5)) rectifier = true;
        if (t.size() >= 6 && starts_with_sv(t, "1N") && digit(t, 2) && digit(t, 3) && digit(t, 4) && digit(t, 5)) {
            const int n = std::stoi(t.substr(2, 4));
            const auto in = [&](int lo, int hi) { return n >= lo && n <= hi; };
            rectifier |= in(5817, 5825) || in(4001, 4007) || in(5400, 5408);
            other |= in(4728, 4764) || in(5221, 5281) || in(5333, 5388) || in(5913, 5956);
        }
    }
    if (rectifier == other) return DiodeType::NotKnown;
    return rectifier ? DiodeType::Rectifier : DiodeType::NotRectifier;
}

// A diode with a terminal on the switching net. Only the pin functions or the pad names K and A
// give the polarity. The pad number 1 is not evidence.
struct SwitchNetDiode {
    std::string ref;
    std::string other_net;
    DiodeType type = DiodeType::NotKnown;
    bool more_nets = false;
    bool cathode_on_switch = false;
    bool anode_on_switch = false;
};

std::vector<SwitchNetDiode> find_switch_net_diodes(const InferBoard& board, const std::string& sw_net) {
    std::vector<SwitchNetDiode> out;
    for (const InferPart& part : board.parts) {
        const std::string pre = refdes_prefix(part.refdes);
        if (part.is_dnp || (pre != "D" && pre != "CR" && pre != "VD")) continue;
        SwitchNetDiode d;
        d.ref = part.refdes;
        d.type = diode_type(part);
        bool touches = false, other_k = false, other_a = false;
        for (const InferPinIncidence& pin : part.pins) {
            if (pin.net_name.empty()) continue;
            const std::string name = without_trailing_digits(
                pin.pin_function.empty() ? to_upper_ascii(pin.pad_number)
                                         : pin_function_base(pin.pin_function, pin.pad_number));
            const bool k = name == "K" || name == "C" || name == "CATHODE";
            const bool a = name == "A" || name == "ANODE";
            if (pin.net_name == sw_net) {
                touches = true;
                d.cathode_on_switch |= k;
                d.anode_on_switch |= a;
            } else {
                d.more_nets |= !d.other_net.empty() && d.other_net != pin.net_name;
                d.other_net = pin.net_name;
                other_k |= k;
                other_a |= a;
            }
        }
        if (!touches || d.other_net.empty()) continue;
        // The two sides must agree. If not, the polarity is not known.
        d.cathode_on_switch = d.cathode_on_switch && !d.anode_on_switch && other_a && !other_k;
        d.anode_on_switch = d.anode_on_switch && !d.cathode_on_switch && other_k && !other_a;
        out.push_back(std::move(d));
    }
    std::sort(out.begin(), out.end(),
              [](const SwitchNetDiode& a, const SwitchNetDiode& b) { return a.ref < b.ref; });
    return out;
}

}  // namespace

// Infer high-di/dt half-bridge, buck, and boost switching commutation loops
// (C_in_pos -> switch_high -> switch_low -> C_in_neg) from switching nodes,
// power rails, ground returns, switches, inductors, and fitted decoupling caps.
static std::vector<InferredCommutationLoop> infer_commutation_loops(
    const InferBoard& board, const std::vector<InferNetClassification>& nets) {
    std::map<std::string, RegionNetRole> net_roles;
    std::vector<std::string> switch_nets;
    for (const auto& nc : nets) {
        net_roles[nc.net_name] = nc.role;
        if (nc.role == RegionNetRole::SwitchingNode) {
            switch_nets.push_back(nc.net_name);
        }
    }
    if (switch_nets.empty()) return {};
    std::sort(switch_nets.begin(), switch_nets.end());
    switch_nets.erase(std::unique(switch_nets.begin(), switch_nets.end()), switch_nets.end());

    // Map each fitted part refdes -> set of distinct non-empty net names on its pins.
    auto part_nets_set = [&](const InferPart& part) {
        std::set<std::string> out;
        for (const auto& pin : part.pins) {
            if (!pin.net_name.empty()) out.insert(pin.net_name);
        }
        return out;
    };

    // Index all fitted 2-pin bypass capacitors by unordered (supply_net, return_net) pair.
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> bypass_caps;
    for (const auto& part : board.parts) {
        if (part.is_dnp || refdes_prefix(part.refdes) != "C") continue;
        const auto pnets = part_nets_set(part);
        if (pnets.size() != 2) continue;
        auto it = pnets.begin();
        const std::string& n0 = *it++;
        const std::string& n1 = *it;
        const auto r0 = net_roles.count(n0) ? net_roles.at(n0) : RegionNetRole::DigitalSignal;
        const auto r1 = net_roles.count(n1) ? net_roles.at(n1) : RegionNetRole::DigitalSignal;
        if (r0 == RegionNetRole::PowerRail && r1 == RegionNetRole::GroundRail) {
            bypass_caps[{n0, n1}].push_back(part.refdes);
        } else if (r1 == RegionNetRole::PowerRail && r0 == RegionNetRole::GroundRail) {
            bypass_caps[{n1, n0}].push_back(part.refdes);
        }
    }
    for (auto& kv : bypass_caps) {
        std::sort(kv.second.begin(), kv.second.end());
        kv.second.erase(std::unique(kv.second.begin(), kv.second.end()), kv.second.end());
    }

    auto is_bootstrap_net = [](std::string_view net_name) {
        const std::string up = to_upper_ascii(strip_net_leaf(net_name));
        return up == "BOOT" || up == "BST" || up == "VBST" || up == "VBOOT" ||
               contains_sv(up, "BOOT") || contains_sv(up, "BST");
    };
    auto supply_pin_rank = [](const InferPart& p, const std::string& net_name) {
        int best = 0;
        const std::string up_net = to_upper_ascii(strip_net_leaf(net_name));
        if (contains_sv(up_net, "VIN") || contains_sv(up_net, "PVIN") || contains_sv(up_net, "VBUS")) best += 4;
        if (contains_sv(up_net, "VOUT") || contains_sv(up_net, "PVOUT")) best += 2;
        for (const auto& pin : p.pins) {
            if (pin.net_name != net_name) continue;
            const std::string fn = to_upper_ascii(pin.pin_function);
            if (fn == "VIN" || fn == "PVIN" || fn == "IN" || fn == "D" || fn == "DRAIN") best += 8;
            else if (fn == "VOUT" || fn == "PVOUT" || fn == "OUT" || fn == "PVDD" || fn == "VDD") best += 4;
        }
        return best;
    };

    std::vector<InferredCommutationLoop> out;
    for (const std::string& sw_net : switch_nets) {
        std::vector<const InferPart*> fets;
        std::vector<const InferPart*> diodes;
        std::vector<const InferPart*> regs;
        std::vector<const InferPart*> inductors;

        for (const auto& part : board.parts) {
            if (part.is_dnp) continue;
            bool touches_sw = false;
            bool has_sw_pin = false;
            for (const auto& pin : part.pins) {
                if (pin.net_name != sw_net) continue;
                touches_sw = true;
                const std::string fn = pin_function_base(pin.pin_function, pin.pad_number);
                if (fn == "SW" || fn == "LX" || fn == "PH" || fn == "PHASE" || fn == "VSW") {
                    has_sw_pin = true;
                }
            }
            if (!touches_sw) continue;
            if (is_power_inductor(part)) inductors.push_back(&part);
            else if (is_power_fet(part)) fets.push_back(&part);
            else if (is_power_diode(part)) diodes.push_back(&part);
            else if (is_power_regulator_ic(part) || has_sw_pin) regs.push_back(&part);
        }

        auto by_ref = [](const InferPart* a, const InferPart* b) { return a->refdes < b->refdes; };
        std::sort(fets.begin(), fets.end(), by_ref);
        std::sort(diodes.begin(), diodes.end(), by_ref);
        std::sort(regs.begin(), regs.end(), by_ref);
        std::sort(inductors.begin(), inductors.end(), by_ref);

        const std::string inductor_ref = inductors.empty() ? std::string() : inductors.front()->refdes;
        std::set<std::string> inductor_other_nets;
        for (const InferPart* ind : inductors) {
            for (const auto& n : part_nets_set(*ind)) {
                if (n != sw_net) inductor_other_nets.insert(n);
            }
        }

        // Helper: find power/ground rail nets on a part (excluding sw_net and bootstrap nets).
        auto part_rails = [&](const InferPart& p, RegionNetRole want) {
            std::vector<std::string> r;
            for (const auto& n : part_nets_set(p)) {
                if (n == sw_net || is_bootstrap_net(n)) continue;
                if (net_roles.count(n) && net_roles.at(n) == want) r.push_back(n);
            }
            std::sort(r.begin(), r.end());
            return r;
        };

        const std::vector<SwitchNetDiode> sw_diodes = find_switch_net_diodes(board, sw_net);
        const SwitchNetDiode* catch_diode = nullptr;   // cathode on the switching net, anode on a return net
        const SwitchNetDiode* step_up_diode = nullptr;  // anode on the switching net
        const auto is_ground = [&](const std::string& n) {
            return net_roles.count(n) && net_roles.at(n) == RegionNetRole::GroundRail;
        };
        std::vector<std::pair<std::string, std::string>> diode_notes;  // the part and the fact about it
        std::string open_diode;   // a diode with an unknown function, thus the stage is not known
        std::string open_output;  // such a diode can also take energy to an output
        std::vector<std::string> catch_refs;
        for (const SwitchNetDiode& d : sw_diodes) {
            const bool to_ground = is_ground(d.other_net);
            std::string open;
            if (d.type == DiodeType::NotRectifier) {
                diode_notes.emplace_back(d.ref, d.ref + " is a TVS diode, a Zener diode or an LED");
            } else if (d.more_nets) {
                open = d.ref + " connects the switching net to more than one net";
            } else if (d.cathode_on_switch && to_ground) {
                if (d.type == DiodeType::Rectifier) {
                    if (!catch_diode) catch_diode = &d;
                    catch_refs.push_back(d.ref);
                } else {
                    open = "the type of " + d.ref + " is not known";
                }
            } else if (d.anode_on_switch && !to_ground) {
                if (!step_up_diode) step_up_diode = &d;
            } else if (!d.cathode_on_switch && !d.anode_on_switch) {
                open = "the polarity of " + d.ref + " is not known";
            } else {
                open = "the " + std::string(d.anode_on_switch ? "cathode of " : "anode of ") + d.ref + " is on " + d.other_net;
            }
            if (open.empty()) continue;
            if (open_diode.empty()) open_diode = open;
            if (open_output.empty() && (d.more_nets || !to_ground)) open_output = open;
            diode_notes.emplace_back(d.ref, std::move(open));
        }
        if (catch_refs.size() > 1) {
            open_diode = "more than one diode can be the catch diode:";
            for (const std::string& ref : catch_refs) open_diode += " " + ref;
            diode_notes.emplace_back("", open_diode);
            catch_diode = nullptr;
        } else if (catch_diode) {
            open_diode = open_output;
        }

        // Each other part on the switching net can take energy to an output.
        std::string open_part;
        for (const auto& part : board.parts) {
            const std::string pre = refdes_prefix(part.refdes);
            if (part.is_dnp || !part_nets_set(part).count(sw_net) || pre == "R" || pre == "D" || pre == "CR" ||
                pre == "VD" || pre == "TP" || is_capacitor_part(part.refdes, part.footprint_lib_id) ||
                std::find(inductors.begin(), inductors.end(), &part) != inductors.end() ||
                (!regs.empty() && regs.front() == &part)) {
                continue;
            }
            if (open_part.empty() || part.refdes < open_part) open_part = part.refdes;
        }

        // The coupling capacitor of a SEPIC or Cuk stage takes energy from the switching net to a second net
        // with an inductor or a diode. A bootstrap capacitor and the capacitor of an RC snubber do not.
        const auto coupling_capacitor = [&](const std::string& supply_net) {
            std::string ref, text;
            for (const auto& cap : board.parts) {
                if (cap.is_dnp || !is_capacitor_part(cap.refdes, cap.footprint_lib_id) || (!ref.empty() && ref <= cap.refdes)) continue;
                const std::set<std::string> cap_nets = part_nets_set(cap);
                if (!cap_nets.count(sw_net)) continue;
                for (const std::string& n : cap_nets) {
                    if (n == sw_net || n == supply_net || is_ground(n) || is_bootstrap_net(n) || inductor_other_nets.count(n)) continue;
                    std::string load;
                    bool bootstrap = false;
                    for (const auto& part : board.parts) {
                        if (part.is_dnp) continue;
                        const std::string pre = refdes_prefix(part.refdes);
                        const bool energy_part = is_power_inductor(part) || pre == "D" || pre == "CR" || pre == "VD";
                        for (const auto& pin : part.pins) {
                            if (pin.net_name != n) continue;
                            bootstrap |= is_bootstrap_pin(pin);
                            if (energy_part && (load.empty() || part.refdes < load)) load = part.refdes;
                        }
                    }
                    if (bootstrap || load.empty()) continue;
                    ref = cap.refdes;
                    text = ref + " connects the switching net to " + n + ", which has " + load +
                           ", thus energy can go to an output without the inductor of the step-down stage";
                    break;
                }
            }
            return text;
        };
        // A part with two terminals between `net` and the inductor, for example the resistor of a sense net
        // or the inductor of a second filter.
        const auto connects_to_inductor = [&](const std::string& net) {
            for (const auto& part : board.parts) {
                const std::string pre = refdes_prefix(part.refdes);
                if (part.is_dnp || pre == "D" || pre == "CR" || pre == "VD" || is_capacitor_part(part.refdes, part.footprint_lib_id)) continue;
                const std::set<std::string> nets_of_part = part_nets_set(part);
                if (nets_of_part.size() != 2 || !nets_of_part.count(net)) continue;
                for (const std::string& n : nets_of_part) {
                    if (n != net && inductor_other_nets.count(n)) return true;
                }
            }
            return false;
        };

        // The input pins of a converter for this stage. "PVIN2" is the input of "SW2".
        struct InputPins {
            int rank = 0;
            bool number_differs = false;
            std::set<std::string> nets;
            std::vector<std::string> pads;  // only if the converter has input pins of other stages
        };
        const auto stage_numbers = [&](const InferPart& ic) {
            std::set<std::string> numbers;
            for (const auto& pin : ic.pins) {
                if (pin.net_name != sw_net) continue;
                const std::string n = pin_function_index(pin);
                if (!n.empty()) numbers.insert(n);
            }
            return numbers;
        };
        const auto input_pins = [&](const InferPart& ic) {
            InputPins out_pins;
            std::vector<const InferPinIncidence*> all, same, no_number;
            const std::set<std::string> numbers = stage_numbers(ic);
            for (const auto& pin : ic.pins) {
                if (pin.net_name.empty() || pin.net_name == sw_net || is_ground(pin.net_name)) continue;
                const int rank = converter_input_pin_rank(pin.pin_function, pin.pad_number);
                if (rank == 0 || rank < out_pins.rank) continue;
                if (rank > out_pins.rank) {
                    all.clear();
                    same.clear();
                    no_number.clear();
                    out_pins.rank = rank;
                }
                const std::string n = pin_function_index(pin);
                all.push_back(&pin);
                if (n.empty()) no_number.push_back(&pin);
                else if (numbers.count(n)) same.push_back(&pin);
            }
            const auto* use = &all;
            if (!numbers.empty() && !all.empty()) {
                use = !same.empty() ? &same : &no_number;
                if (use->empty()) {
                    use = &all;
                    out_pins.number_differs = true;
                }
            }
            for (const InferPinIncidence* pin : *use) {
                out_pins.nets.insert(pin->net_name);
                if (use->size() < all.size()) out_pins.pads.push_back(pin->pad_number);
            }
            std::sort(out_pins.pads.begin(), out_pins.pads.end());
            out_pins.pads.erase(std::unique(out_pins.pads.begin(), out_pins.pads.end()), out_pins.pads.end());
            return out_pins;
        };

        // Capacitors between a supply net and a return net. The supply net can have an ordinary name,
        // because the pin function of the converter shows that it is the input.
        auto input_caps = [&](const std::string& sup_net, const std::string& ret_net) {
            std::vector<std::string> refs;
            for (const auto& part : board.parts) {
                if (part.is_dnp || !is_capacitor_part(part.refdes, part.footprint_lib_id)) continue;
                if (part_nets_set(part) == std::set<std::string>{sup_net, ret_net}) refs.push_back(part.refdes);
            }
            std::sort(refs.begin(), refs.end());
            refs.erase(std::unique(refs.begin(), refs.end()), refs.end());
            return refs;
        };

        // Decide if the supply net is the input of a step-down stage. `ic` is null for a discrete stage.
        // A step-up stage gives its energy to the output through a part on the switching net or through
        // an output pin. Thus the stage is a step-down stage only if the inductor is the only path.
        auto set_input_evidence = [&](InferredCommutationLoop& loop, const InferPart* ic) {
            const std::string& sn = loop.supply_net;
            auto set = [&](ConverterInputEvidence e, const std::string& why) {
                loop.input_evidence = e;
                loop.input_evidence_reason = why;
            };
            if (loop.topology.rfind("buck", 0) != 0 || inductors.empty())
                return set(ConverterInputEvidence::NotAnInput, inductors.empty()
                               ? "no inductor is on the switching net" : "the stage is not a step-down stage");
            if (inductor_other_nets.count(sn))
                return set(ConverterInputEvidence::NotAnInput,
                           "the inductor connects to the supply net, thus this is a step-up stage");
            for (const std::string& n : inductor_other_nets) {
                if (is_ground(n))
                    return set(ConverterInputEvidence::NotAnInput,
                               "the inductor connects to the ground net " + n + ", thus this is an inverting stage");
            }
            if (step_up_diode)
                return set(ConverterInputEvidence::NotAnInput,
                           "the anode of " + step_up_diode->ref + " is on the switching net, thus this is a step-up stage");
            std::string open_output_pin;
            for (const InferPart* reg : regs) {
                const std::set<std::string> numbers = stage_numbers(*reg);
                for (const auto& pin : reg->pins) {
                    const std::string number = pin_function_index(pin);
                    if (!is_output_pin(pin) || pin.net_name.empty() || pin.net_name == sw_net || is_ground(pin.net_name) ||
                        starts_with_sv(pin.net_name, "unconnected-") || inductor_other_nets.count(pin.net_name) ||
                        (!numbers.empty() && !number.empty() && !numbers.count(number))) {
                        continue;
                    }
                    const std::string text = "the output pin " + pin.pad_number + " of " + reg->refdes + " is on " +
                                             pin.net_name + ", but the inductor is not";
                    // The output of a step-up stage is a supply net or has a capacitor. A sense net is not an output.
                    const bool rail = net_roles.count(pin.net_name) && net_roles.at(pin.net_name) == RegionNetRole::PowerRail;
                    if ((rail || !input_caps(pin.net_name, loop.return_net).empty()) && !connects_to_inductor(pin.net_name))
                        return set(ConverterInputEvidence::NotAnInput, text + ", thus this is not a step-down stage");
                    if (open_output_pin.empty()) open_output_pin = text;
                }
            }
            if (!open_output_pin.empty()) return set(ConverterInputEvidence::NotKnown, open_output_pin);
            if (const std::string text = coupling_capacitor(sn); !text.empty()) return set(ConverterInputEvidence::NotKnown, text);
            if (!open_diode.empty()) return set(ConverterInputEvidence::NotKnown, open_diode);
            if (catch_diode && catch_diode->other_net != loop.return_net)
                return set(ConverterInputEvidence::NotKnown, catch_diode->ref + " returns to " + catch_diode->other_net +
                                                                 ", where the supply net has no capacitor");
            if (!ic) {
                if (catch_diode && catch_diode->ref == loop.low_switch_ref)
                    return set(ConverterInputEvidence::StepDownInput, catch_diode->ref + " is the catch diode of the stage");
                return set(ConverterInputEvidence::NotKnown,
                           "a step-down stage and a step-up stage can have these external parts");
            }
            if (!open_part.empty())
                return set(ConverterInputEvidence::NotKnown, "the function of " + open_part + " on the switching net is not known");

            const InputPins inputs = input_pins(*ic);
            if (inputs.nets.size() > 1) {
                std::string text = "the input pins of " + ic->refdes + " are on different nets:";
                for (const std::string& n : inputs.nets) text += " " + n;
                return set(ConverterInputEvidence::NotKnown, text);
            }
            if (inputs.number_differs)
                return set(ConverterInputEvidence::NotKnown,
                           "no input pin of " + ic->refdes + " has the number of its switching pin");
            const bool any_function = std::any_of(ic->pins.begin(), ic->pins.end(),
                                                  [](const auto& pin) { return !pin.pin_function.empty(); });
            if (any_function && !inputs.nets.count(sn))
                return set(ConverterInputEvidence::NotKnown, "no pin function on the supply net names an input");
            const std::set<std::string> numbers = stage_numbers(*ic);
            for (const auto& pin : ic->pins) {
                const std::string& n = pin.net_name;
                if (n.empty() || n == sn || n == sw_net || is_bootstrap_net(n) || is_ground(n)) continue;
                if (any_function) {
                    const std::string number = pin_function_index(pin);
                    if (inductor_other_nets.count(n) || is_control_pin(pin) ||
                        converter_input_pin_rank(pin.pin_function, pin.pad_number) > 0 ||
                        (!numbers.empty() && !number.empty() && !numbers.count(number))) {
                        continue;
                    }
                }
                const bool rail = net_roles.count(n) && net_roles.at(n) == RegionNetRole::PowerRail;
                if (!rail && !inductor_other_nets.count(n) && input_caps(n, loop.return_net).empty()) continue;
                return set(ConverterInputEvidence::NotKnown,
                           any_function ? "pin " + pin.pad_number + " of " + ic->refdes + " on " + n + " can be an output"
                                        : "the board has no pin functions, and " + n + " can also be the input");
            }
            loop.input_pads = inputs.pads;
            set(ConverterInputEvidence::StepDownInput, any_function ? "the pin function names the supply input"
                                                                    : "the supply net is the only supply of the part");
        };

        auto emit_if_valid = [&](const std::string& topology,
                                 const std::string& hi_ref,
                                 const std::string& lo_ref,
                                 const std::string& sup_net,
                                 const std::string& ret_net,
                                 const std::string& evidence,
                                 const InferPart* ic = nullptr,
                                 const std::vector<std::string>* caps = nullptr) {
            if (!caps) {
                auto cit = bypass_caps.find({sup_net, ret_net});
                if (cit == bypass_caps.end() || cit->second.empty()) return false;
                caps = &cit->second;
            }
            InferredCommutationLoop loop;
            loop.name = topology + ":" + sw_net;
            loop.topology = topology;
            loop.switch_net = sw_net;
            loop.supply_net = sup_net;
            loop.return_net = ret_net;
            loop.candidate_input_cap_refs = *caps;
            if (!caps->empty()) loop.input_cap_ref = caps->front();
            loop.high_switch_ref = hi_ref;
            loop.low_switch_ref = lo_ref;
            loop.inductor_ref = inductor_ref;
            loop.evidence = evidence;
            if (catch_diode && catch_diode->ref == lo_ref) {
                loop.low_switch_evidence = catch_diode->ref + " has its cathode on " + sw_net +
                                           " and its anode on " + ret_net;
            } else if (catch_diode && ic) {
                loop.low_switch_evidence = catch_diode->ref + " returns to " + catch_diode->other_net +
                                           ", where the supply net has no capacitor, thus it is not in the loop";
            }
            for (const auto& [ref, note] : diode_notes) {
                if (!loop.low_switch_evidence.empty()) loop.low_switch_evidence += "; ";
                loop.low_switch_evidence += note;
                if (!ref.empty() && ref != lo_ref) loop.low_switch_evidence += ", thus it is not in the loop";
            }
            set_input_evidence(loop, ic);
            out.push_back(std::move(loop));
            return true;
        };

        bool emitted = false;

        // Case A: Discrete half-bridge (2+ FETs on sw_net).
        if (fets.size() >= 2) {
            for (const InferPart* hi : fets) {
                const auto sup_rails = part_rails(*hi, RegionNetRole::PowerRail);
                if (sup_rails.empty()) continue;
                for (const InferPart* lo : fets) {
                    if (lo == hi) continue;
                    const auto ret_rails = part_rails(*lo, RegionNetRole::GroundRail);
                    if (ret_rails.empty()) continue;
                    for (const auto& sn : sup_rails) {
                        for (const auto& rn : ret_rails) {
                            const bool is_boost = inductor_other_nets.count(sn) == 0 &&
                                                  !inductor_other_nets.empty() &&
                                                  contains_sv(to_upper_ascii(strip_net_leaf(sn)), "OUT");
                            const std::string topo = is_boost ? "boost_discrete"
                                                              : (inductors.empty() ? "half_bridge" : "buck_discrete");
                            if (emit_if_valid(topo, hi->refdes, lo->refdes, sn, rn,
                                              "discrete high-side/low-side FET pair on switching node")) {
                                emitted = true;
                                break;
                            }
                        }
                        if (emitted) break;
                    }
                    if (emitted) break;
                }
                if (emitted) break;
            }
        }

        // Case B: Discrete nonsynchronous buck or boost (FET + diode on sw_net). Try the catch diode first.
        std::stable_partition(diodes.begin(), diodes.end(),
                              [&](const InferPart* d) { return catch_diode && d->refdes == catch_diode->ref; });
        if (!emitted && !fets.empty() && !diodes.empty()) {
            for (const InferPart* q : fets) {
                const auto q_sup = part_rails(*q, RegionNetRole::PowerRail);
                const auto q_gnd = part_rails(*q, RegionNetRole::GroundRail);
                for (const InferPart* d : diodes) {
                    const auto d_sup = part_rails(*d, RegionNetRole::PowerRail);
                    const auto d_gnd = part_rails(*d, RegionNetRole::GroundRail);
                    // Nonsynchronous buck: Q bridges supply_net -> sw_net, D bridges sw_net -> return_net.
                    for (const auto& sn : q_sup) {
                        for (const auto& rn : d_gnd) {
                            if (emit_if_valid("buck_discrete", q->refdes, d->refdes, sn, rn,
                                              "discrete FET + freewheeling diode buck stage")) {
                                emitted = true;
                                break;
                            }
                        }
                        if (emitted) break;
                    }
                    if (emitted) break;
                    // Nonsynchronous boost: D bridges sw_net -> supply_net (VOUT), Q bridges sw_net -> return_net.
                    for (const auto& sn : d_sup) {
                        for (const auto& rn : q_gnd) {
                            if (emit_if_valid("boost_discrete", d->refdes, q->refdes, sn, rn,
                                              "discrete switch FET + catch diode boost stage")) {
                                emitted = true;
                                break;
                            }
                        }
                        if (emitted) break;
                    }
                    if (emitted) break;
                }
                if (emitted) break;
            }
        }

        // Case C: Monolithic buck or boost converter IC on sw_net.
        if (!emitted && !regs.empty()) {
            for (const InferPart* ic : regs) {
                auto sup_rails = part_rails(*ic, RegionNetRole::PowerRail);
                auto ret_rails = part_rails(*ic, RegionNetRole::GroundRail);
                // A VIN pin is better evidence than the name of a net. Do not use it if the inductor
                // connects to the same net, because the loop of a step-up stage is at its output.
                const InputPins inputs = input_pins(*ic);
                const bool named_input = inputs.rank >= 2 && !step_up_diode && !inductors.empty() &&
                                         std::none_of(inputs.nets.begin(), inputs.nets.end(), [&](const std::string& n) {
                                             return inductor_other_nets.count(n) > 0;
                                         });
                // With more than one input net, the names of the nets select one, and the input is not known.
                std::string input_net;
                if (named_input && inputs.nets.size() == 1) {
                    input_net = *inputs.nets.begin();
                    sup_rails = {input_net};
                }
                // The current of a catch diode returns at its anode. Try this net first.
                if (catch_diode) {
                    std::erase(ret_rails, catch_diode->other_net);
                    ret_rails.insert(ret_rails.begin(), catch_diode->other_net);
                }
                if ((sup_rails.empty() && !named_input) || ret_rails.empty()) continue;
                // Prefer rails that are NOT the inductor's output rail (unless boost), and rank VIN/PVIN first.
                std::sort(sup_rails.begin(), sup_rails.end(), [&](const std::string& a, const std::string& b) {
                    const int ra = supply_pin_rank(*ic, a) + (inductor_other_nets.count(a) ? 0 : 10);
                    const int rb = supply_pin_rank(*ic, b) + (inductor_other_nets.count(b) ? 0 : 10);
                    if (ra != rb) return ra > rb;
                    return a < b;
                });
                for (const auto& sn : sup_rails) {
                    for (const auto& rn : ret_rails) {
                        const bool is_named_vin =
                            (!input_net.empty() && sn == input_net) ||
                            (supply_pin_rank(*ic, sn) >= 2 && !step_up_diode &&
                             inductor_other_nets.count(sn) == 0);
                        const bool is_boost =
                            !is_named_vin &&
                            contains_sv(to_upper_ascii(strip_net_leaf(sn)), "OUT") &&
                            !contains_sv(to_upper_ascii(strip_net_leaf(sn)), "IN");
                        const bool diode_low = catch_diode && !is_boost && rn == catch_diode->other_net;
                        const std::string topo = is_boost ? "boost_monolithic"
                                                          : (diode_low ? "buck_external_diode" : "buck_monolithic");
                        const auto caps = input_net.empty() ? std::vector<std::string>{} : input_caps(sn, rn);
                        if (emit_if_valid(topo, ic->refdes, diode_low ? catch_diode->ref : ic->refdes, sn, rn,
                                          diode_low ? "switching converter IC with an external diode and an input capacitor"
                                                    : "monolithic switching converter IC with local supply/return bypass cap",
                                          ic, caps.empty() ? nullptr : &caps)) {
                            emitted = true;
                            break;
                        }
                    }
                    if (emitted) break;
                }
                // The pins name an input, but its rail has no capacitor. Report the stage without a capacitor.
                if (!emitted && named_input) {
                    const std::string& sn = *inputs.nets.begin();
                    const std::string& rn = ret_rails.front();
                    const bool diode_low = catch_diode && rn == catch_diode->other_net;
                    const std::vector<std::string> caps = input_caps(sn, rn);
                    emitted = emit_if_valid(diode_low ? "buck_external_diode" : "buck_monolithic", ic->refdes,
                                            diode_low ? catch_diode->ref : ic->refdes, sn, rn,
                                            caps.empty() ? "switching converter IC without an input capacitor"
                                                         : "switching converter IC with more than one input net",
                                            ic, &caps);
                }
                if (emitted) break;
            }
        }
    }

    std::sort(out.begin(), out.end(), [](const InferredCommutationLoop& a, const InferredCommutationLoop& b) {
        return std::tie(a.switch_net, a.topology, a.high_switch_ref, a.low_switch_ref, a.supply_net, a.return_net) <
               std::tie(b.switch_net, b.topology, b.high_switch_ref, b.low_switch_ref, b.supply_net, b.return_net);
    });
    return out;
}

InferNetClassification classify_infer_net(const InferBoard& board, std::size_t net_idx) {
    InferNetClassification out;
    out.net_index = net_idx;
    if (net_idx >= board.nets.size()) {
        out.evidence = "invalid net index";
        return out;
    }

    const InferNet& net = board.nets[net_idx];
    out.net_name = net.name;
    const std::vector<std::size_t> parts = gather_net_parts(board, net_idx);
    out.fanout_parts = parts.size();
    out.pad_count = (net.pad_count > 0) ? net.pad_count : static_cast<int>(parts.size());

    // 1. Explicit rail flags always take priority.
    if (net.is_ground_rail) {
        out.role = RegionNetRole::GroundRail;
        out.is_global_rail = true;
        out.evidence = "explicit ground_rail flag";
        return out;
    }
    if (net.is_power_rail) {
        out.role = RegionNetRole::PowerRail;
        out.is_global_rail = true;
        out.evidence = "explicit power_rail flag";
        return out;
    }

    const std::string full_up = to_upper_ascii(trim_ws(net.name));
    const std::string leaf = strip_net_leaf(net.name);
    const std::string up = to_upper_ascii(leaf);
    const std::vector<std::string> toks = split_tokens(up);

    // 2. Switching node by explicit naming (checked before control/power so BUCK_SW / 5V_SW stay SwitchingNode).
    if (is_non_phase_switching_node_name(up, toks)) {
        out.role = RegionNetRole::SwitchingNode;
        out.is_global_rail = false;
        out.evidence = "switching-node net name";
        return out;
    }
    if (is_phase_switching_node_name(up, toks)) {
        if (is_logic_phase_control_net(board, net.name, parts)) {
            out.role = RegionNetRole::ControlOrEnable;
            out.is_global_rail = false;
            out.evidence = "phase control signal between ICs";
            return out;
        }
        out.role = RegionNetRole::SwitchingNode;
        out.is_global_rail = false;
        out.evidence = "switching-node net name";
        return out;
    }

    // 3. Control/enable suffix guard (prevents 3V3_EN, VIN_PGOOD, VCC_SENSE, 5V_FAULT from being classified as PowerRail).
    if (has_control_signal_suffix(up)) {
        out.role = RegionNetRole::ControlOrEnable;
        out.is_global_rail = false;
        out.evidence = "control/enable signal suffix";
        return out;
    }

    // 4. Clock / high-speed suffix guard before power rail (e.g. 3V3_CLK or SPI_CLK).
    if (ends_with_sv(up, "_CLK") || ends_with_sv(up, "_SCLK") || ends_with_sv(up, "_MCLK") ||
        ends_with_sv(up, "_XTAL") || ends_with_sv(up, "_OSC")) {
        out.role = RegionNetRole::ClockOrHighSpeed;
        out.is_global_rail = false;
        out.evidence = "clock signal suffix";
        return out;
    }

    // 5. Ground and supply names are shared with the decoupling audit.
    const auto kind = power_name(up, toks);
    if (kind == PowerName::Ground) {
        out.role = RegionNetRole::GroundRail;
        out.is_global_rail = true;
        out.evidence = "ground rail name";
        return out;
    }

    // 6. References stay analog for region clustering.
    if (kind == PowerName::Supply) {
        out.role = RegionNetRole::PowerRail;
        out.is_global_rail = true;
        out.evidence = "power rail name";
        return out;
    }

    // 7. Analog / RF signals (checked before generic diff-pair high-speed so RF_P / MIC_P stay AnalogOrRf).
    // Digital hall-switch / logic-buffer sensor lines on pure logic ICs stay digital while
    // genuine analog sensor front-ends (op-amps, ADCs, analog passives, MCUs) stay AnalogOrRf.
    if (is_strong_analog_or_rf_name(full_up, up, toks) ||
        (is_sensor_net_name(full_up, toks) && !is_digital_sensor_line(board, net.name, parts))) {
        out.role = RegionNetRole::AnalogOrRf;
        out.is_global_rail = false;
        out.evidence = "analog/RF net name";
        return out;
    }

    // 8. Clock or high-speed signals (name or explicit diff-pair / length-matched flag).
    if (is_clock_or_high_speed_name(up, toks)) {
        out.role = RegionNetRole::ClockOrHighSpeed;
        out.is_global_rail = false;
        out.evidence = "clock/high-speed net name";
        return out;
    }
    if (net.is_diff_pair || net.is_length_matched) {
        out.role = RegionNetRole::ClockOrHighSpeed;
        out.is_global_rail = false;
        out.evidence = net.is_diff_pair ? "differential pair flag" : "length-matched flag";
        return out;
    }

    // 9. Topological switching node (inductor-to-switch bridge or inductor-free MOSFET/motor phase output).
    if (is_topological_switching_node(board, net.name, parts)) {
        out.role = RegionNetRole::SwitchingNode;
        out.is_global_rail = false;
        out.evidence = "topological inductor-to-switch bridge";
        return out;
    }
    if (is_motor_or_bridge_switching_node(board, net.name, parts)) {
        out.role = RegionNetRole::SwitchingNode;
        out.is_global_rail = false;
        out.evidence = "topological motor/half-bridge switching output";
        return out;
    }

    // 10. Netclass / wide-net power rail heuristic (requires >= 4 pads, aligned with src/power_planes.cpp).
    if (out.pad_count >= 4) {
        const std::string cls_up = to_upper_ascii(net.net_class);
        if (contains_sv(cls_up, "POWER") || contains_sv(cls_up, "PWR")) {
            out.role = RegionNetRole::PowerRail;
            out.is_global_rail = true;
            out.evidence = "power net class (>= 4 pads)";
            return out;
        }
        if (net.track_width_um > 0.0 && board.default_track_width_um > 0.0 &&
            net.track_width_um >= board.default_track_width_um * 1.5 - 1e-6) {
            out.role = RegionNetRole::PowerRail;
            out.is_global_rail = true;
            out.evidence = "wide power track class (>= 4 pads)";
            return out;
        }
    }

    // 11. Control / enable tokens and topological motor-driver control/gate-drive pins.
    if (is_control_or_enable_name(up, toks)) {
        out.role = RegionNetRole::ControlOrEnable;
        out.is_global_rail = false;
        out.evidence = "control/enable token";
        return out;
    }
    if (is_motor_driver_control_net(board, net.name, parts)) {
        out.role = RegionNetRole::ControlOrEnable;
        out.is_global_rail = false;
        out.evidence = "topological motor-driver control/gate signal";
        return out;
    }

    // 12. Default: digital signal.
    out.role = RegionNetRole::DigitalSignal;
    out.is_global_rail = false;
    out.evidence = "default digital signal";
    return out;
}

// ---------------------------------------------------------------------------
// Full functional-region discovery and placement rule synthesis
// ---------------------------------------------------------------------------

namespace {

struct PinEnd {
    const InferPart* part;
    const InferPinIncidence* pin;
};

bool oscillator_pin(const InferPinIncidence& pin) {
    const auto name = to_upper_ascii(pin.pin_function);
    for (const auto token : {"XTAL", "OSC", "XIN", "XOUT", "XC1", "XC2", "XL1", "XL2"}) {
        if (contains_sv(name, token)) return true;
    }
    return false;
}

bool connector_part(const InferPart& part) {
    const auto name = to_upper_ascii(part.footprint_lib_id + " " + part.value);
    for (const auto token : {"CONNECTOR", "CONN_", "JST_", "USB_", "USB-", "PINHEADER", "SOCKET", "RJ45", "JACK"}) {
        if (contains_sv(name, token)) return true;
    }
    return false;
}

bool pin_rail(const std::string& net) {
    return is_canonical_ground_net(net) || is_canonical_supply_net(net);
}

std::optional<double> resistor_value(const InferPart& part) {
    if (part.pins.size() != 2 || part.pins[0].net_name == part.pins[1].net_name) return {};
    const auto lib = to_upper_ascii(part.footprint_lib_id);
    const auto leaf = lib.substr(lib.rfind(':') + 1);
    if (!contains_sv(lib, "RESISTOR") && !starts_with_sv(leaf, "R_") && refdes_prefix(part.refdes) != "R") return {};
    return parse_resistance_ohm(part.value);
}

}  // namespace

void add_critical_pin_rules(DecouplingPlan& plan, const InferBoard& board,
                            const std::set<std::string>& classes,
                            const std::vector<FloorplanPinRule>& overrides) {
    if (classes.empty() && overrides.empty()) return;
    plan.enabled = true;
    std::map<std::string, std::vector<PinEnd>> nets;
    std::map<std::string, const InferPart*> parts;
    for (const auto& part : board.parts) {
        if (!parts.emplace(part.refdes, &part).second) parts[part.refdes] = nullptr;
        if (part.is_dnp) continue;
        // One terminal can have more than one copper shape.
        std::set<std::tuple<std::string, std::string, std::string, std::string>> terminals;
        for (const auto& pin : part.pins) {
            if (terminals.emplace(pin.net_name, pin.pad_number, pin.pin_type, pin.pin_function).second) {
                nets[pin.net_name].push_back({&part, &pin});
            }
        }
    }
    std::set<std::string> reserved;
    for (const auto& rule : plan.rules) reserved.insert(rule.cap_ref);
    for (const auto& rule : overrides) reserved.insert(rule.ref);
    const auto skip = [&](const std::string& ref, const std::string& reason) {
        plan.skipped.push_back({ref, reason});
    };
    const auto add = [&](const InferPart& part, PinEnd target, const std::string& kind,
                         double limit = 0.0) {
        if (kind != "floorplan" && reserved.contains(part.refdes)) return;
        if (!parts.at(target.part->refdes) || !parts.at(part.refdes)) {
            skip(part.refdes, "The part reference is ambiguous.");
            return;
        }
        DecouplingRule rule;
        rule.pin_class = kind;
        rule.cap_ref = part.refdes;
        rule.ic_ref = target.part->refdes;
        rule.pin = target.pin->pad_number;
        rule.supply_net = target.pin->net_name;
        for (const auto& pin : part.pins) {
            if (pin.net_name == rule.supply_net) {
                if (!rule.part_pin.empty() && rule.part_pin != pin.pad_number) {
                    skip(part.refdes, "More than one pad has the signal.");
                    return;
                }
                rule.part_pin = pin.pad_number;
            } else if (is_canonical_ground_net(pin.net_name) &&
                       (kind == "load" || kind == "floorplan")) {
                rule.ground_net = pin.net_name;
            }
        }
        if (rule.part_pin.empty() || rule.pin.empty()) {
            skip(part.refdes, "The two parts need a common net and numbered pads.");
            return;
        }
        rule.source = kind == "floorplan" ? "floorplan" : "inferred";
        rule.limit_source = limit > 0.0 ? "floorplan" : "assumption";
        const auto strength = decoupling_strength(false, false);
        rule.limit_um = 1000.0 * (limit > 0.0 ? limit : strength.max_distance_mm);
        rule.weight = strength.weight;
        plan.rules.push_back(std::move(rule));
    };

    const auto first = plan.rules.size();
    for (const auto& rule : overrides) {
        if (rule.target.empty()) {
            skip(rule.ref, "The floorplan removes the pin rule.");
            continue;
        }
        const auto* part = parts[rule.ref];
        const auto* target = parts[rule.target];
        if (!part || !target || part->is_dnp || target->is_dnp) {
            skip(rule.ref, "The floorplan needs two unique fitted parts.");
            continue;
        }
        const auto it = std::find_if(target->pins.begin(), target->pins.end(),
                                     [&](const auto& pin) { return pin.pad_number == rule.pin; });
        if (it == target->pins.end()) skip(rule.ref, "The target pin is missing.");
        else add(*part, {target, &*it}, "floorplan", rule.limit_mm);
    }

    for (const auto& part : board.parts) {
        if (part.is_dnp || part.pins.size() < 2) continue;
        const auto text = to_upper_ascii(part.footprint_lib_id + " " + part.value);
        if (classes.contains("crystals") &&
            (contains_sv(text, "CRYSTAL") || contains_sv(text, "MHZ") || contains_sv(text, "KHZ"))) {
            std::map<std::string, std::vector<PinEnd>> ends;
            for (const auto& pin : part.pins) {
                if (pin_rail(pin.net_name)) continue;
                if (ends.contains(pin.net_name)) continue;
                auto& matches = ends[pin.net_name];
                for (auto end : nets.at(pin.net_name)) {
                    if (end.part != &part && oscillator_pin(*end.pin)) matches.push_back(end);
                }
            }
            if (ends.size() != 2 || ends.begin()->second.size() != 1 || ends.rbegin()->second.size() != 1 ||
                ends.begin()->second.front().part != ends.rbegin()->second.front().part) {
                if (!reserved.contains(part.refdes)) skip(part.refdes, "The two oscillator pins are not clear.");
                continue;
            }
            for (const auto& [net, targets] : ends) {
                add(part, targets.front(), "crystal");
                for (auto end : nets.at(net)) {
                    const auto& cap = *end.part;
                    if (cap.pins.size() != 2 || !is_canonical_ground_net(
                            cap.pins[0].net_name == net ? cap.pins[1].net_name : cap.pins[0].net_name)) continue;
                    const auto uf = parse_capacitance_uf(cap.value);
                    if (uf && *uf > 0.0 && *uf <= 0.0001) add(cap, targets.front(), "load");
                }
            }
        }
        if (classes.contains("protection") && (is_esd_protection_part(part) || contains_sv(text, "TVS") ||
            contains_sv(text, "ESD") || contains_sv(text, "TPD3E") || contains_sv(text, "SURGE"))) {
            std::set<std::string> signals;
            for (const auto& pin : part.pins) {
                if (pin_rail(pin.net_name) || !signals.insert(pin.net_name).second) continue;
                std::vector<PinEnd> connectors;
                for (auto end : nets.at(pin.net_name)) {
                    if (end.part != &part && connector_part(*end.part)) connectors.push_back(end);
                }
                // A USB connector can have two contacts for one signal.
                if (!connectors.empty() && std::all_of(connectors.begin(), connectors.end(),
                    [&](auto end) { return end.part == connectors.front().part; })) {
                    for (auto end : connectors) add(part, end, "protection");
                }
            }
        }
        if (classes.contains("feedback")) {
            for (const auto& pin : part.pins) {
                if (to_upper_ascii(pin.pin_function) != "FB" || pin_rail(pin.net_name)) continue;
                std::vector<const InferPart*> divider;
                int ground = 0;
                int feedback_pins = 0;
                for (auto end : nets.at(pin.net_name)) {
                    if (to_upper_ascii(end.pin->pin_function) == "FB") ++feedback_pins;
                    const auto& r = *end.part;
                    if (resistor_value(r).value_or(0.0) <= 0.0) continue;
                    const auto& other = r.pins[r.pins[0].net_name == pin.net_name ? 1 : 0];
                    if (is_canonical_ground_net(other.net_name)) ++ground;
                    else if (!is_canonical_supply_net(other.net_name) &&
                             !contains_sv(to_upper_ascii(other.net_name), "VOUT")) continue;
                    divider.push_back(&r);
                }
                if (feedback_pins == 1 && divider.size() == 2 && ground == 1) {
                    for (const auto* resistor : divider) add(*resistor, {&part, &pin}, "feedback");
                }
            }
        }

        // Restrict termination to a low resistance and one clear signal path.
        if (!classes.contains("series") && !classes.contains("parallel")) continue;
        const auto ohms = resistor_value(part);
        if (!ohms || *ohms < 10.0 || *ohms > 150.0 || reserved.contains(part.refdes)) continue;
        const bool first_rail = pin_rail(part.pins[0].net_name);
        const bool second_rail = pin_rail(part.pins[1].net_name);
        if (first_rail && second_rail) continue;
        const bool parallel = first_rail || second_rail;
        const std::string kind = parallel ? "parallel" : "series";
        if (!classes.contains(kind)) continue;
        std::vector<PinEnd> drivers, receivers;
        bool unclear = false;
        for (const auto& pin : part.pins) {
            if (pin_rail(pin.net_name)) continue;
            for (auto end : nets.at(pin.net_name)) {
                if (end.part == &part) continue;
                const auto type = to_upper_ascii(end.pin->pin_type);
                const auto fn = to_upper_ascii(end.pin->pin_function);
                const bool unnamed = type.empty() || type == "UNSPECIFIED";
                if (type == "OUTPUT" || (unnamed && (fn == "OUT" || fn == "TX" || fn == "DOUT")))
                    drivers.push_back(end);
                else if (type == "INPUT" || (unnamed && (fn == "IN" || fn == "RX" || fn == "DIN")))
                    receivers.push_back(end);
                else unclear = true;
            }
        }
        if (unclear || drivers.size() != 1 || receivers.size() != 1 ||
            (drivers.front().pin->net_name == receivers.front().pin->net_name) != parallel) {
            skip(part.refdes, "The driver or receiver is not clear. No " + kind + " rule.");
        } else {
            add(part, parallel ? receivers.front() : drivers.front(), kind);
        }
    }
    std::sort(plan.rules.begin() + static_cast<std::ptrdiff_t>(first), plan.rules.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.cap_ref, a.ic_ref, a.pin) < std::tie(b.cap_ref, b.ic_ref, b.pin);
              });
}

DecouplingStrength decoupling_strength(bool bulk, bool fine_ic) {
    if (bulk) return {4.5, 6.0};
    if (fine_ic) return {5.0, 3.0};
    return {4.0, 5.0};
}

RegionInferReport discover_functional_regions(const InferBoard& board,
                                              const RegionInferOptions& options) {
    RegionInferReport report;
    report.schema_version = kRegionInferSchemaVersion;
    report.board_name = board.board_name;
    report.force_mode = options.force_mode;
    report.total_parts = board.parts.size();
    report.total_nets = board.nets.size();

    const std::size_t n_parts = board.parts.size();
    const std::size_t n_nets = board.nets.size();

    // -----------------------------------------------------------------------
    // Step 0: Build canonical sorted views of parts & nets for permutation invariance
    // -----------------------------------------------------------------------
    std::vector<std::size_t> canon_to_orig_part(n_parts);
    std::iota(canon_to_orig_part.begin(), canon_to_orig_part.end(), std::size_t{0});
    std::sort(canon_to_orig_part.begin(), canon_to_orig_part.end(), [&](std::size_t a, std::size_t b) {
        const InferPart& pa = board.parts[a];
        const InferPart& pb = board.parts[b];
        if (pa.refdes != pb.refdes) return pa.refdes < pb.refdes;
        if (pa.value != pb.value) return pa.value < pb.value;
        if (pa.footprint_lib_id != pb.footprint_lib_id) return pa.footprint_lib_id < pb.footprint_lib_id;
        if (pa.uuid != pb.uuid) return pa.uuid < pb.uuid;
        return a < b;
    });

    std::vector<std::size_t> orig_to_canon_part(n_parts, 0);
    std::map<std::string, std::vector<std::size_t>> refdes_to_canon;
    for (std::size_t ci = 0; ci < n_parts; ++ci) {
        orig_to_canon_part[canon_to_orig_part[ci]] = ci;
        refdes_to_canon[board.parts[canon_to_orig_part[ci]].refdes].push_back(ci);
    }

    // Classify every net and compute canonical part-incidence per net.
    struct CanonNetData {
        std::size_t orig_net_idx = 0;
        InferNetClassification cls;
        std::vector<std::size_t> canon_parts;
    };
    std::vector<CanonNetData> canon_nets;
    canon_nets.reserve(n_nets);
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        CanonNetData nd;
        nd.orig_net_idx = ni;
        nd.cls = classify_infer_net(board, ni);
        const std::vector<std::size_t> orig_pts = gather_net_parts(board, ni);
        nd.canon_parts.reserve(orig_pts.size());
        for (std::size_t op : orig_pts) {
            nd.canon_parts.push_back(orig_to_canon_part[op]);
        }
        std::sort(nd.canon_parts.begin(), nd.canon_parts.end());
        nd.canon_parts.erase(std::unique(nd.canon_parts.begin(), nd.canon_parts.end()), nd.canon_parts.end());
        canon_nets.push_back(std::move(nd));
    }

    // Sort nets canonically by (net_name, member refdes list, orig_net_idx).
    std::sort(canon_nets.begin(), canon_nets.end(), [](const CanonNetData& a, const CanonNetData& b) {
        if (a.cls.net_name != b.cls.net_name) return a.cls.net_name < b.cls.net_name;
        if (a.canon_parts != b.canon_parts) return a.canon_parts < b.canon_parts;
        return a.orig_net_idx < b.orig_net_idx;
    });

    report.nets.reserve(canon_nets.size());
    for (const CanonNetData& nd : canon_nets) {
        report.nets.push_back(nd.cls);
    }
    report.bootstrap = infer_bootstrap_relations(board, report.nets);
    report.commutation_loops = infer_commutation_loops(board, report.nets);

    if (n_parts == 0) {
        return report;
    }

    // Build per-part net incidence lists (in canonical net index space).
    std::vector<std::vector<std::size_t>> part_nets(n_parts);
    std::vector<std::vector<std::size_t>> part_signal_nets(n_parts);
    std::vector<std::vector<std::size_t>> part_power_nets(n_parts);
    std::vector<std::vector<std::size_t>> part_ground_nets(n_parts);
    std::vector<std::vector<std::size_t>> decoupling_nets(n_parts);

    for (std::size_t cni = 0; cni < canon_nets.size(); ++cni) {
        const RegionNetRole role = canon_nets[cni].cls.role;
        const auto& net = board.nets[canon_nets[cni].orig_net_idx];
        // Class and width hints can affect region weights, but do not prove that a pin needs a capacitor.
        const bool decouple = !net.is_ground_rail && (net.is_power_rail || is_canonical_supply_net(net.name));
        for (std::size_t cp : canon_nets[cni].canon_parts) {
            part_nets[cp].push_back(cni);
            if (decouple) decoupling_nets[cp].push_back(cni);
            if (role == RegionNetRole::PowerRail) {
                part_power_nets[cp].push_back(cni);
            } else if (role == RegionNetRole::GroundRail) {
                part_ground_nets[cp].push_back(cni);
            } else {
                part_signal_nets[cp].push_back(cni);
            }
        }
    }

    // Identify mechanical / non-electrical ("other") parts.
    std::vector<uint8_t> is_other(n_parts, uint8_t{0});
    for (std::size_t cp = 0; cp < n_parts; ++cp) {
        const InferPart& part = board.parts[canon_to_orig_part[cp]];
        if (is_other_mechanical_part(part, part_signal_nets[cp].size(), part_nets[cp].size())) {
            is_other[cp] = uint8_t{1};
        }
    }

    // Identify pure power-to-ground decoupling capacitors (2-pin C* with zero signal nets,
    // connected to at least one PowerRail and one GroundRail).
    std::vector<uint8_t> is_decoupling_cap(n_parts, uint8_t{0});
    for (std::size_t cp = 0; cp < n_parts; ++cp) {
        const InferPart& part = board.parts[canon_to_orig_part[cp]];
        if (is_other[cp]) continue;
        if (refdes_prefix(part.refdes) == "C" && part.two_copper_terminals.value_or(part.pad_count <= 2) &&
            part_signal_nets[cp].empty() && !part_power_nets[cp].empty() && !part_ground_nets[cp].empty()) {
            is_decoupling_cap[cp] = uint8_t{1};
        }
    }

    // -----------------------------------------------------------------------
    // Step 1-4: 4-tier priority cascade for functional-region discovery
    // -----------------------------------------------------------------------
    struct DraftRegion {
        std::string name;
        RegionSource source = RegionSource::NetlistCluster;
        std::string explicit_domain_label;
        std::vector<std::size_t> canon_members;
        bool is_other_bucket = false;
    };

    std::vector<DraftRegion> drafts;
    std::vector<uint8_t> assigned(n_parts, uint8_t{0});
    std::set<std::string> used_region_names;

    // --- Optional Item 115 partition competition across intent/sheet/nearest_anchor/louvain ---
    if (options.compete_partition_sources) {
        const PartitionCompetitionReport comp = compete_region_partitions(board, options);
        report.winning_partition_source = partition_source_label(comp.winning_source);
        for (const auto& cand : comp.candidates) {
            PartitionVariantSummary ps;
            ps.source = partition_source_label(cand.source);
            ps.available = cand.available;
            ps.region_count = cand.region_count;
            ps.domain_purity = cand.domain_purity;
            ps.net_cohesion = cand.net_cohesion;
            ps.modularity = cand.modularity;
            ps.composite_purity_score = cand.composite_purity_score;
            ps.reason = cand.reason;
            report.partition_competition.push_back(std::move(ps));
        }
        std::map<std::string, std::vector<std::size_t>> ref_to_canon;
        for (std::size_t cp = 0; cp < n_parts; ++cp) {
            ref_to_canon[board.parts[canon_to_orig_part[cp]].refdes].push_back(cp);
        }
        for (const auto& reg : comp.winning_regions) {
            DraftRegion dr;
            dr.name = reg.name;
            dr.source = reg.source;
            dr.explicit_domain_label = reg.domain_label;
            for (const auto& r : reg.member_refs) {
                const auto it = ref_to_canon.find(r);
                if (it == ref_to_canon.end()) continue;
                for (std::size_t cp : it->second) {
                    if (!assigned[cp]) {
                        assigned[cp] = uint8_t{1};
                        dr.canon_members.push_back(cp);
                    }
                }
            }
            if (!dr.canon_members.empty()) {
                used_region_names.insert(dr.name);
                drafts.push_back(std::move(dr));
            }
        }
    }

    // --- Tier 1: Explicit floorplan hints (highest priority, never overridden) ---
    if (!options.compete_partition_sources && !board.floorplan.blocks.empty()) {
        std::vector<std::size_t> hint_order(board.floorplan.blocks.size());
        std::iota(hint_order.begin(), hint_order.end(), std::size_t{0});
        std::sort(hint_order.begin(), hint_order.end(), [&](std::size_t a, std::size_t b) {
            const auto& ha = board.floorplan.blocks[a];
            const auto& hb = board.floorplan.blocks[b];
            if (ha.block_name != hb.block_name) return ha.block_name < hb.block_name;
            return a < b;
        });

        for (std::size_t hi : hint_order) {
            const InferFloorplanBlockHint& hint = board.floorplan.blocks[hi];
            std::vector<std::size_t> members;
            std::vector<std::string> refs = hint.member_refs;
            std::sort(refs.begin(), refs.end());
            refs.erase(std::unique(refs.begin(), refs.end()), refs.end());
            for (const std::string& ref : refs) {
                auto it = refdes_to_canon.find(ref);
                if (it == refdes_to_canon.end()) continue;
                for (std::size_t cp : it->second) {
                    if (!assigned[cp]) {
                        assigned[cp] = uint8_t{1};
                        members.push_back(cp);
                    }
                }
            }
            if (!members.empty()) {
                std::sort(members.begin(), members.end());
                DraftRegion dr;
                const std::string base = hint.block_name.empty() ? "floorplan_block" : hint.block_name;
                dr.name = make_unique_region_name(base, used_region_names);
                dr.source = RegionSource::Floorplan;
                dr.explicit_domain_label = trim_ws(hint.domain_label);
                dr.canon_members = std::move(members);
                drafts.push_back(std::move(dr));
            }
        }
    }

    // --- Tier 2: Native KiCad (group ...) memberships ---
    {
        std::map<std::string, std::vector<std::size_t>> group_buckets;
        for (std::size_t cp = 0; cp < n_parts; ++cp) {
            if (assigned[cp]) continue;
            const InferPart& part = board.parts[canon_to_orig_part[cp]];
            if (part.kicad_groups.empty()) continue;
            // Pick lexicographically smallest non-empty group name for canonical disjoint assignment.
            std::string chosen;
            for (const std::string& g : part.kicad_groups) {
                const std::string tg = trim_ws(g);
                if (!tg.empty() && (chosen.empty() || tg < chosen)) {
                    chosen = tg;
                }
            }
            if (!chosen.empty()) {
                group_buckets[chosen].push_back(cp);
            }
        }
        for (auto& [gname, members] : group_buckets) {
            if (members.empty()) continue;
            for (std::size_t cp : members) assigned[cp] = uint8_t{1};
            DraftRegion dr;
            dr.name = make_unique_region_name(gname, used_region_names);
            dr.source = RegionSource::KiCadGroup;
            dr.canon_members = std::move(members);
            drafts.push_back(std::move(dr));
        }
    }

    // --- Tier 3: Multi-level schematic sheets (only when >= min_named_sheets distinct named sub-sheets exist) ---
    {
        std::map<std::string, std::vector<std::size_t>> sheet_buckets;
        for (std::size_t cp = 0; cp < n_parts; ++cp) {
            if (assigned[cp] || is_other[cp]) continue;
            const InferPart& part = board.parts[canon_to_orig_part[cp]];
            const std::string sheet = extract_named_sheet(part);
            if (!sheet.empty()) {
                sheet_buckets[sheet].push_back(cp);
            }
        }
        if (sheet_buckets.size() >= options.min_named_sheets) {
            // Fold tiny leaf child helper sub-sheets (e.g. single-gate level shifters or
            // buffers with <= 3 parts and no power-stage / switching / analog-RF evidence)
            // into their deepest existing ancestor sheet.
            std::map<std::string, std::string> path_to_sheet;
            std::set<std::string> ambiguous_paths;
            std::map<std::string, std::string> sheet_common_path;
            for (const auto& [sname, members] : sheet_buckets) {
                std::string common;
                bool valid = !members.empty();
                for (std::size_t cp : members) {
                    const std::string sp = trim_ws(board.parts[canon_to_orig_part[cp]].sheet_path);
                    if (sp.empty()) {
                        valid = false;
                        break;
                    }
                    if (common.empty()) common = sp;
                    else if (common != sp) {
                        valid = false;
                        break;
                    }
                }
                if (valid && !common.empty()) {
                    sheet_common_path[sname] = common;
                    auto [it, inserted] = path_to_sheet.emplace(common, sname);
                    if (!inserted && it->second != sname) {
                        ambiguous_paths.insert(common);
                    }
                }
            }
            for (const std::string& amb : ambiguous_paths) path_to_sheet.erase(amb);

            std::map<std::string, std::string> fold_target;
            for (const auto& [sname, members] : sheet_buckets) {
                if (members.size() > 3) continue;
                auto pit = sheet_common_path.find(sname);
                if (pit == sheet_common_path.end()) continue;
                bool has_power_or_analog = false;
                for (std::size_t cp : members) {
                    const InferPart& p = board.parts[canon_to_orig_part[cp]];
                    if (is_power_regulator_ic(p) || is_power_fet(p) || is_power_inductor(p) ||
                        is_power_diode(p) || is_power_connector(p) || is_analog_rf_part(p)) {
                        has_power_or_analog = true;
                        break;
                    }
                    for (std::size_t cni : part_signal_nets[cp]) {
                        if (canon_nets[cni].cls.role == RegionNetRole::SwitchingNode) {
                            has_power_or_analog = true;
                            break;
                        }
                    }
                    if (has_power_or_analog) break;
                }
                if (has_power_or_analog) continue;

                // Walk up parent sheet_path segments to find the deepest existing ancestor sheet.
                std::string cur = pit->second;
                while (true) {
                    const std::size_t slash = cur.rfind('/');
                    if (slash == std::string::npos || slash == 0) break;
                    cur.resize(slash);
                    auto ait = path_to_sheet.find(cur);
                    if (ait != path_to_sheet.end() && ait->second != sname) {
                        fold_target[sname] = ait->second;
                        break;
                    }
                }
            }
            if (!fold_target.empty() &&
                sheet_buckets.size() - fold_target.size() >= options.min_named_sheets) {
                // Resolve transitive chains deterministically.
                for (const auto& [child, raw_parent] : fold_target) {
                    std::string target = raw_parent;
                    std::set<std::string> seen{child};
                    while (fold_target.count(target) && seen.insert(target).second) {
                        target = fold_target[target];
                    }
                    auto& dst = sheet_buckets[target];
                    const auto& src = sheet_buckets[child];
                    dst.insert(dst.end(), src.begin(), src.end());
                }
                for (const auto& [child, _] : fold_target) {
                    sheet_buckets.erase(child);
                }
                for (auto& [_, members] : sheet_buckets) {
                    std::sort(members.begin(), members.end());
                }
            }

            for (auto& [sname, members] : sheet_buckets) {
                for (std::size_t cp : members) assigned[cp] = uint8_t{1};
                DraftRegion dr;
                dr.name = make_unique_region_name(sname, used_region_names);
                dr.source = RegionSource::Sheet;
                dr.canon_members = std::move(members);
                drafts.push_back(std::move(dr));
            }
        }
    }

    // --- Tier 4: Automatic netlist hypergraph clustering on remaining unassigned parts ---
    std::vector<std::size_t> remaining_signal_parts;
    std::vector<std::size_t> deferred_decoupling_caps;
    std::vector<std::size_t> remaining_other_parts;

    for (std::size_t cp = 0; cp < n_parts; ++cp) {
        if (assigned[cp]) continue;
        if (is_other[cp]) {
            remaining_other_parts.push_back(cp);
        } else if (is_decoupling_cap[cp]) {
            deferred_decoupling_caps.push_back(cp);
        } else {
            remaining_signal_parts.push_back(cp);
        }
    }

    if (!remaining_signal_parts.empty()) {
        const std::size_t nr = remaining_signal_parts.size();
        std::vector<int> canon_to_rem(n_parts, -1);
        for (std::size_t ri = 0; ri < nr; ++ri) {
            canon_to_rem[remaining_signal_parts[ri]] = static_cast<int>(ri);
        }

        // Identify 1-signal-net pull-up/pull-down resistors so they do not artificially
        // inflate the fanout divisor of a point-to-point signal net during clustering.
        std::vector<uint8_t> is_pull_res_rem(nr, uint8_t{0});
        for (std::size_t ri = 0; ri < nr; ++ri) {
            const std::size_t cp = remaining_signal_parts[ri];
            const InferPart& part = board.parts[canon_to_orig_part[cp]];
            if (refdes_prefix(part.refdes) == "R" && part.pad_count <= 2 &&
                part_signal_nets[cp].size() == 1 &&
                (!part_power_nets[cp].empty() || !part_ground_nets[cp].empty())) {
                is_pull_res_rem[ri] = uint8_t{1};
            }
        }

        // Build weighted signal adjacency graph (global power/ground rails stripped).
        std::vector<std::map<int, double>> adj_map(nr);
        for (std::size_t cni = 0; cni < canon_nets.size(); ++cni) {
            const RegionNetRole role = canon_nets[cni].cls.role;
            if (region_net_role_is_global_rail(role)) continue;

            std::vector<int> r_nodes;
            std::size_t non_pull_count = 0;
            for (std::size_t cp : canon_nets[cni].canon_parts) {
                const int ri = canon_to_rem[cp];
                if (ri >= 0) {
                    r_nodes.push_back(ri);
                    if (!is_pull_res_rem[static_cast<std::size_t>(ri)]) ++non_pull_count;
                }
            }
            const std::size_t d = r_nodes.size();
            if (d < 2) continue;

            double role_mult = 1.0;
            switch (role) {
                case RegionNetRole::SwitchingNode: role_mult = 4.0; break;
                case RegionNetRole::AnalogOrRf: role_mult = 2.5; break;
                case RegionNetRole::ClockOrHighSpeed: role_mult = 2.0; break;
                case RegionNetRole::DigitalSignal: role_mult = 1.0; break;
                case RegionNetRole::ControlOrEnable: role_mult = 0.35; break;
                case RegionNetRole::PowerRail:
                case RegionNetRole::GroundRail: role_mult = 0.0; break;
            }

            // Clique weight discounted by 1/(d_eff-1), with extra high-fanout suppression so
            // board-wide buses/resets do not fuse independent functional blocks.
            const std::size_t d_eff = (non_pull_count >= 2) ? non_pull_count : d;
            double w = role_mult / static_cast<double>(d_eff - 1);
            if (d_eff == 2) {
                w += 0.5 * role_mult;
            } else if (d_eff > options.high_fanout_threshold) {
                w /= static_cast<double>(d_eff);
            }

            for (std::size_t a = 0; a < d; ++a) {
                for (std::size_t b = a + 1; b < d; ++b) {
                    const int u = r_nodes[a];
                    const int v = r_nodes[b];
                    // Do not fuse a power-stage IC/FET and a digital IC across a
                    // ControlOrEnable interface line (EN/PWM/DIR/STEP/phase control).
                    if (role == RegionNetRole::ControlOrEnable) {
                        const InferPart& pu = board.parts[canon_to_orig_part[remaining_signal_parts[static_cast<std::size_t>(u)]]];
                        const InferPart& pv = board.parts[canon_to_orig_part[remaining_signal_parts[static_cast<std::size_t>(v)]]];
                        const bool u_pwr = is_power_regulator_ic(pu) || is_power_fet(pu);
                        const bool v_pwr = is_power_regulator_ic(pv) || is_power_fet(pv);
                        const bool u_dig = is_digital_ic(pu);
                        const bool v_dig = is_digital_ic(pv);
                        if ((u_pwr && v_dig) || (v_pwr && u_dig)) continue;
                    }
                    adj_map[static_cast<std::size_t>(u)][v] += w;
                    adj_map[static_cast<std::size_t>(v)][u] += w;
                }
            }
        }

        // Convert to compact adjacency vectors.
        std::vector<std::vector<WeightedEdge>> full_adj(nr);
        for (std::size_t u = 0; u < nr; ++u) {
            full_adj[u].reserve(adj_map[u].size());
            for (const auto& [v, w] : adj_map[u]) {
                full_adj[u].push_back({v, w});
            }
        }

        // Connected components in canonical node order.
        std::vector<int> comp_id(nr, -1);
        int num_comps = 0;
        std::vector<std::vector<int>> comps;
        for (std::size_t start = 0; start < nr; ++start) {
            if (comp_id[start] >= 0) continue;
            const int cid = num_comps++;
            std::vector<int> nodes;
            std::queue<int> q;
            comp_id[start] = cid;
            q.push(static_cast<int>(start));
            while (!q.empty()) {
                const int u = q.front();
                q.pop();
                nodes.push_back(u);
                for (const WeightedEdge& e : full_adj[static_cast<std::size_t>(u)]) {
                    if (comp_id[static_cast<std::size_t>(e.to)] < 0) {
                        comp_id[static_cast<std::size_t>(e.to)] = cid;
                        q.push(e.to);
                    }
                }
            }
            std::sort(nodes.begin(), nodes.end());
            comps.push_back(std::move(nodes));
        }

        // Run deterministic Louvain modularity clustering inside each connected component.
        std::vector<int> rem_cluster(nr, -1);
        int next_cluster_id = 0;

        for (const std::vector<int>& comp : comps) {
            if (comp.size() == 1) {
                // Isolated signal-less part (e.g., unconnected passive or jumper).
                const std::size_t cp = remaining_signal_parts[static_cast<std::size_t>(comp[0])];
                const InferPart& p = board.parts[canon_to_orig_part[cp]];
                if (!is_active_part(p) && part_signal_nets[cp].empty()) {
                    is_other[cp] = uint8_t{1};
                    remaining_other_parts.push_back(cp);
                    continue;
                }
                rem_cluster[static_cast<std::size_t>(comp[0])] = next_cluster_id++;
                continue;
            }

            if (comp.size() < std::max<std::size_t>(4, options.min_split_component_size)) {
                const int cid = next_cluster_id++;
                for (int u : comp) rem_cluster[static_cast<std::size_t>(u)] = cid;
                continue;
            }

            const int cn = static_cast<int>(comp.size());
            std::map<int, int> glob_to_loc;
            for (int i = 0; i < cn; ++i) glob_to_loc[comp[static_cast<std::size_t>(i)]] = i;

            std::vector<std::vector<WeightedEdge>> sub_adj(static_cast<std::size_t>(cn));
            for (int i = 0; i < cn; ++i) {
                const int gu = comp[static_cast<std::size_t>(i)];
                for (const WeightedEdge& e : full_adj[static_cast<std::size_t>(gu)]) {
                    auto it = glob_to_loc.find(e.to);
                    if (it != glob_to_loc.end()) {
                        sub_adj[static_cast<std::size_t>(i)].push_back({it->second, e.weight});
                    }
                }
            }

            const std::vector<int> local_comms =
                run_deterministic_louvain(cn, sub_adj, options.modularity_resolution, options.max_louvain_passes);

            int max_lc = -1;
            for (int lc : local_comms) max_lc = std::max(max_lc, lc);
            for (int i = 0; i < cn; ++i) {
                rem_cluster[static_cast<std::size_t>(comp[static_cast<std::size_t>(i)])] =
                    next_cluster_id + local_comms[static_cast<std::size_t>(i)];
            }
            next_cluster_id += max_lc + 1;
        }

        // Snap 1-signal-net pull-up/pull-down resistors and isolated 1-part passive fragments to
        // their strongest connected active cluster so passives stay with their parent circuit.
        std::vector<int> cluster_size(static_cast<std::size_t>(std::max(1, next_cluster_id)), 0);
        for (std::size_t ri = 0; ri < nr; ++ri) {
            if (rem_cluster[ri] >= 0) cluster_size[static_cast<std::size_t>(rem_cluster[ri])] += 1;
        }

        for (std::size_t ri = 0; ri < nr; ++ri) {
            const int cur_c = rem_cluster[ri];
            if (cur_c < 0) continue;
            const std::size_t cp = remaining_signal_parts[ri];
            const InferPart& part = board.parts[canon_to_orig_part[cp]];
            const std::string pre = refdes_prefix(part.refdes);
            const bool is_pull_resistor =
                (pre == "R" && part.pad_count <= 2 && part_signal_nets[cp].size() == 1 &&
                 (!part_power_nets[cp].empty() || !part_ground_nets[cp].empty()));
            const bool is_tiny_passive_frag =
                (!is_active_part(part) && cluster_size[static_cast<std::size_t>(cur_c)] == 1);

            if (!is_pull_resistor && !is_tiny_passive_frag) continue;
            if (full_adj[ri].empty()) continue;

            // Find neighbor cluster with highest total edge weight (prefer active clusters for pull resistors).
            std::map<int, double> nbr_weight;
            for (const WeightedEdge& e : full_adj[ri]) {
                const int nc = rem_cluster[static_cast<std::size_t>(e.to)];
                if (nc < 0) continue;
                const std::size_t ncp = remaining_signal_parts[static_cast<std::size_t>(e.to)];
                double bonus = is_active_part(board.parts[canon_to_orig_part[ncp]]) ? 1.5 : 1.0;
                nbr_weight[nc] += e.weight * bonus;
            }
            int best_c = cur_c;
            double best_w = -1.0;
            for (const auto& [nc, w] : nbr_weight) {
                if (is_tiny_passive_frag && nc == cur_c) continue;
                if (w > best_w + 1e-12) {
                    best_w = w;
                    best_c = nc;
                }
            }
            if (best_c != cur_c && best_w > 0.0) {
                cluster_size[static_cast<std::size_t>(cur_c)] -= 1;
                cluster_size[static_cast<std::size_t>(best_c)] += 1;
                rem_cluster[ri] = best_c;
            }
        }

        // Cohesive power-stage merging: do not split coupled multi-channel power stages
        // that directly share a SwitchingNode net (e.g., two motor driver ICs sharing
        // phases of the same motor connector). Never merge a cluster containing digital
        // ICs or analog/RF parts into a power stage.
        if (next_cluster_id > 1) {
            std::vector<uint8_t> cluster_has_power(static_cast<std::size_t>(next_cluster_id), 0);
            std::vector<uint8_t> cluster_has_analog(static_cast<std::size_t>(next_cluster_id), 0);
            std::vector<uint8_t> cluster_has_non_power(static_cast<std::size_t>(next_cluster_id), 0);
            for (std::size_t ri = 0; ri < nr; ++ri) {
                const int cid = rem_cluster[ri];
                if (cid < 0) continue;
                const std::size_t cp = remaining_signal_parts[ri];
                const InferPart& p = board.parts[canon_to_orig_part[cp]];
                if (p.is_dnp) continue;
                if (is_power_regulator_ic(p) || is_power_fet(p) || is_power_inductor(p) ||
                    is_power_diode(p) || is_power_connector(p)) {
                    cluster_has_power[static_cast<std::size_t>(cid)] = 1;
                } else if (is_analog_rf_part(p)) {
                    cluster_has_analog[static_cast<std::size_t>(cid)] = 1;
                    cluster_has_non_power[static_cast<std::size_t>(cid)] = 1;
                } else if (is_digital_ic(p)) {
                    cluster_has_non_power[static_cast<std::size_t>(cid)] = 1;
                }
            }
            auto is_pure_power_cluster = [&](int cid) {
                return cid >= 0 && cluster_has_power[static_cast<std::size_t>(cid)] != 0 &&
                       cluster_has_non_power[static_cast<std::size_t>(cid)] == 0;
            };
            std::vector<int> dsu(static_cast<std::size_t>(next_cluster_id));
            std::iota(dsu.begin(), dsu.end(), 0);
            auto find_root = [&](int x) {
                while (dsu[static_cast<std::size_t>(x)] != x) {
                    dsu[static_cast<std::size_t>(x)] = dsu[static_cast<std::size_t>(dsu[static_cast<std::size_t>(x)])];
                    x = dsu[static_cast<std::size_t>(x)];
                }
                return x;
            };
            auto unite = [&](int a, int b) {
                a = find_root(a);
                b = find_root(b);
                if (a != b) {
                    if (a > b) std::swap(a, b);
                    dsu[static_cast<std::size_t>(b)] = a;
                }
            };
            for (std::size_t cni = 0; cni < canon_nets.size(); ++cni) {
                if (canon_nets[cni].cls.role == RegionNetRole::SwitchingNode) {
                    std::vector<int> pwr_clusters;
                    for (std::size_t cp : canon_nets[cni].canon_parts) {
                        const int ri = canon_to_rem[cp];
                        if (ri < 0) continue;
                        const int cid = rem_cluster[static_cast<std::size_t>(ri)];
                        if (is_pure_power_cluster(cid)) pwr_clusters.push_back(cid);
                    }
                    for (std::size_t i = 1; i < pwr_clusters.size(); ++i) {
                        unite(pwr_clusters[0], pwr_clusters[i]);
                    }
                } else if (canon_nets[cni].cls.role == RegionNetRole::DigitalSignal &&
                           canon_nets[cni].canon_parts.size() == 2) {
                    // Keep daisy-chained identical synchronous digital ICs (e.g., shift-register
                    // banks sharing a common clock net and chained point-to-point) in one block.
                    const std::size_t cp0 = canon_nets[cni].canon_parts[0];
                    const std::size_t cp1 = canon_nets[cni].canon_parts[1];
                    const int ri0 = canon_to_rem[cp0];
                    const int ri1 = canon_to_rem[cp1];
                    if (ri0 < 0 || ri1 < 0) continue;
                    const int c0 = rem_cluster[static_cast<std::size_t>(ri0)];
                    const int c1 = rem_cluster[static_cast<std::size_t>(ri1)];
                    if (c0 < 0 || c1 < 0 || c0 == c1) continue;
                    if (cluster_has_power[static_cast<std::size_t>(c0)] ||
                        cluster_has_power[static_cast<std::size_t>(c1)] ||
                        cluster_has_analog[static_cast<std::size_t>(c0)] ||
                        cluster_has_analog[static_cast<std::size_t>(c1)]) {
                        continue;
                    }
                    const InferPart& p0 = board.parts[canon_to_orig_part[cp0]];
                    const InferPart& p1 = board.parts[canon_to_orig_part[cp1]];
                    if (p0.is_dnp || p1.is_dnp || !is_digital_ic(p0) || !is_digital_ic(p1)) continue;
                    const std::string v0 = to_upper_ascii(trim_ws(p0.value));
                    const std::string v1 = to_upper_ascii(trim_ws(p1.value));
                    if (v0.empty() || v0 != v1) continue;
                    bool shares_clock = false;
                    for (std::size_t nc0 : part_signal_nets[cp0]) {
                        if (canon_nets[nc0].cls.role != RegionNetRole::ClockOrHighSpeed) continue;
                        if (std::binary_search(part_signal_nets[cp1].begin(),
                                               part_signal_nets[cp1].end(), nc0)) {
                            shares_clock = true;
                            break;
                        }
                    }
                    if (shares_clock) unite(c0, c1);
                }
            }
            for (std::size_t ri = 0; ri < nr; ++ri) {
                if (rem_cluster[ri] >= 0) {
                    rem_cluster[ri] = find_root(rem_cluster[ri]);
                }
            }
        }

        // Collect non-empty Tier-4 clusters into drafts.
        std::map<int, std::vector<std::size_t>> cluster_members;
        for (std::size_t ri = 0; ri < nr; ++ri) {
            if (rem_cluster[ri] < 0) continue;
            const std::size_t cp = remaining_signal_parts[ri];
            cluster_members[rem_cluster[ri]].push_back(cp);
            assigned[cp] = uint8_t{1};
        }
        for (auto& [cid, members] : cluster_members) {
            std::sort(members.begin(), members.end());
            DraftRegion dr;
            dr.source = RegionSource::NetlistCluster;
            dr.canon_members = std::move(members);
            drafts.push_back(std::move(dr));
        }
    }

    // -----------------------------------------------------------------------
    // Step 4d: Attach pure power-to-ground decoupling capacitors to parent active regions
    // -----------------------------------------------------------------------
    struct DecouplingAttachment {
        std::size_t cap_canon = 0;
        std::size_t target_ic_canon = 0;
        std::string rail_name;
    };
    std::vector<DecouplingAttachment> decoupling_attachments;

    if (!deferred_decoupling_caps.empty()) {
        // Precompute preliminary power vs non-power character and active rails of each existing draft.
        struct DraftRailProfile {
            bool has_power_stage = false;
            std::set<std::size_t> power_rails;
            std::vector<std::size_t> active_parts;
            std::set<std::string> sheet_keys;
        };
        std::vector<DraftRailProfile> profiles(drafts.size());
        for (std::size_t di = 0; di < drafts.size(); ++di) {
            for (std::size_t cp : drafts[di].canon_members) {
                const InferPart& p = board.parts[canon_to_orig_part[cp]];
                if (is_power_regulator_ic(p) || is_power_inductor(p) || is_power_fet(p)) {
                    profiles[di].has_power_stage = true;
                }
                if (is_active_part(p)) {
                    profiles[di].active_parts.push_back(cp);
                }
                for (std::size_t cni : part_power_nets[cp]) {
                    profiles[di].power_rails.insert(cni);
                }
                for (std::size_t cni : part_signal_nets[cp]) {
                    if (canon_nets[cni].cls.role == RegionNetRole::SwitchingNode) {
                        profiles[di].has_power_stage = true;
                    }
                }
                const std::string sk = extract_named_sheet(p);
                if (!sk.empty()) profiles[di].sheet_keys.insert(sk);
                if (!p.sheet_path.empty()) profiles[di].sheet_keys.insert(p.sheet_path);
            }
        }

        std::vector<std::size_t> orphan_caps;
        for (std::size_t cap_cp : deferred_decoupling_caps) {
            const InferPart& cap = board.parts[canon_to_orig_part[cap_cp]];
            const bool bulk = is_bulk_capacitor(cap);
            const std::string cap_sheet = extract_named_sheet(cap);

            int best_draft = -1;
            double best_score = -1.0;
            std::size_t best_rail_cni = 0;
            std::size_t best_target_ic = cap_cp;

            for (std::size_t di = 0; di < drafts.size(); ++di) {
                if (drafts[di].is_other_bucket) continue;
                // Find a shared power rail between this decoupling cap and draft `di`.
                std::size_t matched_rail = std::numeric_limits<std::size_t>::max();
                for (std::size_t rcni : part_power_nets[cap_cp]) {
                    if (profiles[di].power_rails.count(rcni) > 0) {
                        matched_rail = rcni;
                        break;
                    }
                }
                if (matched_rail == std::numeric_limits<std::size_t>::max()) continue;

                // A region can centre on a regulator or a discrete part. Only the pin assignment requires an IC.
                std::size_t cand_ic = drafts[di].canon_members.front();
                int cand_ic_pads = -1;
                for (std::size_t ap : profiles[di].active_parts) {
                    const bool ap_on_rail =
                        std::find(part_power_nets[ap].begin(), part_power_nets[ap].end(), matched_rail) !=
                        part_power_nets[ap].end();
                    const InferPart& apart = board.parts[canon_to_orig_part[ap]];
                    const int score_pads = apart.pad_count + (ap_on_rail ? 1000 : 0) +
                                           (bulk && is_power_regulator_ic(apart) ? 2000 : 0);
                    if (score_pads > cand_ic_pads) {
                        cand_ic_pads = score_pads;
                        cand_ic = ap;
                    }
                }

                // Count how many active drafts share this rail (exclusive rails get a huge affinity bonus).
                int rail_draft_fanout = 0;
                for (const DraftRailProfile& pr : profiles) {
                    if (pr.power_rails.count(matched_rail) > 0) ++rail_draft_fanout;
                }

                double score = 10.0 / static_cast<double>(std::max(1, rail_draft_fanout));
                if (!cap_sheet.empty() && profiles[di].sheet_keys.count(cap_sheet) > 0) {
                    score += 8.0;
                } else if (!cap.sheet_path.empty() && profiles[di].sheet_keys.count(cap.sheet_path) > 0) {
                    score += 5.0;
                }

                if (bulk) {
                    // Bulk input/output capacitors belong with the switching/linear power stage.
                    if (profiles[di].has_power_stage) score += 6.0;
                } else {
                    // Small bypass decoupling caps belong next to digital/analog ICs (highest pin count).
                    if (!profiles[di].has_power_stage) score += 4.0;
                    const InferPart& icp = board.parts[canon_to_orig_part[cand_ic]];
                    score += std::min(4.0, static_cast<double>(icp.pad_count) / 16.0);
                }

                if (score > best_score + 1e-12) {
                    best_score = score;
                    best_draft = static_cast<int>(di);
                    best_rail_cni = matched_rail;
                    best_target_ic = cand_ic;
                }
            }

            if (best_draft >= 0) {
                drafts[static_cast<std::size_t>(best_draft)].canon_members.push_back(cap_cp);
                assigned[cap_cp] = uint8_t{1};
                decoupling_attachments.push_back(
                    {cap_cp, best_target_ic, canon_nets[best_rail_cni].cls.net_name});
            } else {
                orphan_caps.push_back(cap_cp);
            }
        }

        if (!orphan_caps.empty()) {
            std::sort(orphan_caps.begin(), orphan_caps.end());
            for (std::size_t cp : orphan_caps) assigned[cp] = uint8_t{1};
            DraftRegion dr;
            dr.source = RegionSource::NetlistCluster;
            dr.canon_members = std::move(orphan_caps);
            drafts.push_back(std::move(dr));
        }
    }

    // Group remaining mechanical / non-electrical "other" parts into an explicit Other bucket.
    if (!remaining_other_parts.empty()) {
        std::sort(remaining_other_parts.begin(), remaining_other_parts.end());
        remaining_other_parts.erase(std::unique(remaining_other_parts.begin(), remaining_other_parts.end()),
                                    remaining_other_parts.end());
        for (std::size_t cp : remaining_other_parts) assigned[cp] = uint8_t{1};
        DraftRegion dr;
        dr.name = make_unique_region_name("other_mechanical", used_region_names);
        dr.source = RegionSource::NetlistCluster;
        dr.explicit_domain_label = "other";
        dr.canon_members = std::move(remaining_other_parts);
        dr.is_other_bucket = true;
        drafts.push_back(std::move(dr));
    }

    // Safety guarantee: verify every part is assigned (catch any theoretical edge case).
    for (std::size_t cp = 0; cp < n_parts; ++cp) {
        if (!assigned[cp]) {
            assigned[cp] = uint8_t{1};
            DraftRegion dr;
            dr.source = RegionSource::NetlistCluster;
            dr.canon_members.push_back(cp);
            drafts.push_back(std::move(dr));
        }
    }

    // -----------------------------------------------------------------------
    // Step 5: Score evidence & infer RegionKind for every discovered region
    // -----------------------------------------------------------------------
    std::vector<DiscoveredRegion> regions;
    regions.reserve(drafts.size());

    // Precompute map from canonical part index -> draft index so we know internal vs crossing nets.
    std::vector<std::size_t> part_to_draft(n_parts, 0);
    for (std::size_t di = 0; di < drafts.size(); ++di) {
        std::sort(drafts[di].canon_members.begin(), drafts[di].canon_members.end());
        for (std::size_t cp : drafts[di].canon_members) {
            part_to_draft[cp] = di;
        }
    }

    for (std::size_t di = 0; di < drafts.size(); ++di) {
        const DraftRegion& dr = drafts[di];
        DiscoveredRegion reg;
        reg.source = dr.source;
        reg.domain_label = dr.explicit_domain_label;

        RegionEvidence& ev = reg.evidence;
        std::set<std::string> reason_set;
        std::set<std::size_t> touched_nets;

        std::size_t anchor_canon = dr.canon_members.front();
        int anchor_score = -1;

        for (std::size_t cp : dr.canon_members) {
            const std::size_t orig_pi = canon_to_orig_part[cp];
            const InferPart& part = board.parts[orig_pi];
            reg.member_indices.push_back(orig_pi);
            reg.member_refs.push_back(part.refdes);

            // Pick a readable anchor part for naming Tier-4 netlist clusters.
            const int ascore = part.pad_count + (is_active_part(part) ? 500 : 0) +
                               (is_power_regulator_ic(part) ? 1000 : 0);
            if (ascore > anchor_score) {
                anchor_score = ascore;
                anchor_canon = cp;
            }

            if (is_other[cp]) {
                ++ev.other_part_count;
                ++reg.other_part_count;
                continue;
            }

            // Part-level evidence (smoothly accumulated).
            std::set<std::string> sig_net_names;
            for (std::size_t cni : part_signal_nets[cp]) {
                sig_net_names.insert(canon_nets[cni].cls.net_name);
            }
            const bool is_topo_pwr_ic = is_topological_power_ic(
                part, part_power_nets[cp], part_ground_nets[cp], part_signal_nets[cp], sig_net_names);
            bool is_power_stage_part = false;
            if (is_power_regulator_ic(part) || is_topo_pwr_ic) {
                ev.power_score += 3.5;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("power regulator/converter IC (" + part.refdes + ")");
            } else if (is_power_inductor(part)) {
                bool touches_power_or_sw = part_nets[cp].empty() || !part_power_nets[cp].empty();
                if (!touches_power_or_sw) {
                    for (std::size_t cni : part_signal_nets[cp]) {
                        if (canon_nets[cni].cls.role == RegionNetRole::SwitchingNode) {
                            touches_power_or_sw = true;
                            break;
                        }
                    }
                }
                if (touches_power_or_sw) {
                    ev.power_score += 2.5;
                    ++ev.power_part_count;
                    is_power_stage_part = true;
                    reason_set.insert("power inductor (" + part.refdes + ")");
                } else {
                    ev.analog_rf_score += 1.5;
                    ++ev.analog_rf_part_count;
                    reason_set.insert("signal filter inductor (" + part.refdes + ")");
                }
            } else if (is_power_fet(part)) {
                ev.power_score += 2.0;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("power transistor (" + part.refdes + ")");
            } else if (is_power_diode(part)) {
                ev.power_score += 1.5;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("power/Schottky diode (" + part.refdes + ")");
            } else if (is_fuse_or_protection(part)) {
                ev.power_score += 2.0;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("fuse/protection part (" + part.refdes + ")");
            } else if (is_bulk_capacitor(part)) {
                ev.power_score += 1.0;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("bulk capacitor (" + part.refdes + ")");
            } else if (is_power_connector(part)) {
                ev.power_score += 1.5;
                ++ev.power_part_count;
                is_power_stage_part = true;
                reason_set.insert("power connector (" + part.refdes + ")");
            } else if (is_analog_rf_part(part)) {
                ev.analog_rf_score += 3.5;
                ++ev.analog_rf_part_count;
                reason_set.insert("analog/RF part (" + part.refdes + ")");
            } else if (is_digital_ic(part)) {
                const double pin_factor = std::min(3.0, static_cast<double>(std::max(part.pad_count, 8)) / 16.0);
                ev.digital_score += 2.0 + pin_factor;
                ++ev.digital_part_count;
                reason_set.insert("digital IC (" + part.refdes + ")");
            } else if (is_crystal_or_osc(part)) {
                ev.digital_score += 1.2;
                ev.has_clock_or_high_speed = true;
                ++ev.digital_part_count;
                reason_set.insert("crystal/oscillator (" + part.refdes + ")");
            }

            if (!is_power_regulator_ic(part) && !is_topo_pwr_ic &&
                !is_non_ic_refdes_prefix(refdes_prefix(part.refdes)) &&
                !is_esd_protection_part(part) &&
                part.min_pad_pitch_um > 0.0 &&
                part.min_pad_pitch_um <= 650.0 && part.pad_count >= 16) {
                ++ev.fine_pitch_part_count;
                ev.digital_score += 1.25;
                reason_set.insert("fine-pitch IC (" + part.refdes + ")");
            }

            if (part.max_current_a.has_value() && *part.max_current_a > 0.0) {
                ev.max_current_a = std::max(ev.max_current_a, *part.max_current_a);
                if (is_power_stage_part) {
                    ev.power_score += 1.5 * std::min(*part.max_current_a, 10.0) / 2.0;
                    reason_set.insert("high-current part data");
                }
            }
            if (part.power_diss_w.has_value() && *part.power_diss_w > 0.0) {
                ev.total_power_w += *part.power_diss_w;
                if (is_power_stage_part) {
                    ev.power_score += 1.5 * std::min(*part.power_diss_w, 5.0);
                    reason_set.insert("power-dissipation part data");
                }
            }

            for (std::size_t cni : part_nets[cp]) {
                touched_nets.insert(cni);
            }
        }

        // Net-level evidence for nets touching this region.
        int analog_net_count = 0;
        int clock_hs_net_count = 0;
        int dig_internal_count = 0;
        int sw_net_count = 0;
        for (std::size_t cni : touched_nets) {
            const CanonNetData& nd = canon_nets[cni];
            const InferNet& inet = board.nets[nd.orig_net_idx];

            if (inet.is_high_voltage) {
                ev.has_high_voltage = true;
                ev.power_score += 2.5;
                reason_set.insert("high-voltage net (" + nd.cls.net_name + ")");
            }
            if (inet.current_a.has_value() && *inet.current_a > 0.0) {
                ev.max_current_a = std::max(ev.max_current_a, *inet.current_a);
                if (!nd.cls.is_global_rail && *inet.current_a >= 1.0) {
                    ev.power_score += std::min(3.0, *inet.current_a * 0.75);
                    reason_set.insert("high-current net (" + nd.cls.net_name + ")");
                }
            }
            if (is_analog_domain_rail_name(nd.cls.net_name)) {
                ev.analog_rf_score += 1.0;
                reason_set.insert("analog reference/supply rail (" + nd.cls.net_name + ")");
            }

            // Count how many members of this net lie in draft `di`.
            int in_draft = 0;
            for (std::size_t cp : nd.canon_parts) {
                if (part_to_draft[cp] == di) ++in_draft;
            }

            switch (nd.cls.role) {
                case RegionNetRole::SwitchingNode:
                    ev.has_switching_node = true;
                    ++sw_net_count;
                    reason_set.insert("switching node (" + nd.cls.net_name + ")");
                    break;
                case RegionNetRole::AnalogOrRf:
                    ++analog_net_count;
                    reason_set.insert("analog/RF net (" + nd.cls.net_name + ")");
                    break;
                case RegionNetRole::ClockOrHighSpeed:
                    ev.has_clock_or_high_speed = true;
                    ++clock_hs_net_count;
                    reason_set.insert("clock/high-speed net (" + nd.cls.net_name + ")");
                    break;
                case RegionNetRole::DigitalSignal:
                    if (in_draft >= 2) ++dig_internal_count;
                    break;
                case RegionNetRole::PowerRail:
                case RegionNetRole::GroundRail:
                case RegionNetRole::ControlOrEnable:
                    break;
            }
        }

        if (sw_net_count > 0) {
            ev.power_score += 4.0 * std::min(3.0, static_cast<double>(sw_net_count));
        }
        if (analog_net_count > 0) {
            ev.analog_rf_score += 2.0 * std::log2(1.0 + static_cast<double>(analog_net_count)) * 1.5;
        }
        if (clock_hs_net_count > 0) {
            ev.digital_score += 1.5 * std::log2(1.0 + static_cast<double>(clock_hs_net_count)) * 1.3;
        }
        if (dig_internal_count > 0) {
            ev.digital_score += 0.5 * std::log2(1.0 + static_cast<double>(dig_internal_count));
        }

        // Compute smooth ratios and classify RegionKind.
        const double total_score = ev.power_score + ev.digital_score + ev.analog_rf_score;
        const bool all_other = (ev.other_part_count == static_cast<int>(dr.canon_members.size()));

        if (total_score > 1e-9) {
            ev.has_evidence = true;
            ev.power_ratio = ev.power_score / total_score;
            ev.digital_ratio = ev.digital_score / total_score;
            ev.analog_rf_ratio = ev.analog_rf_score / total_score;
        } else {
            ev.has_evidence = false;
            ev.digital_ratio = 1.0;
        }

        // Resolve RegionKind: force_mode > explicit floorplan domain_label > mechanical Other > inferred scores.
        if (options.force_mode == RegionForceMode::ForcePower) {
            reg.kind = RegionKind::Power;
            ev.power_ratio = 1.0;
            ev.digital_ratio = 0.0;
            ev.analog_rf_ratio = 0.0;
            reason_set.insert("forced by option: power");
        } else if (options.force_mode == RegionForceMode::ForceDigital) {
            reg.kind = RegionKind::Digital;
            ev.power_ratio = 0.0;
            ev.digital_ratio = 1.0;
            ev.analog_rf_ratio = 0.0;
            reason_set.insert("forced by option: digital");
        } else if (options.force_mode == RegionForceMode::ForceAnalogRf) {
            reg.kind = RegionKind::AnalogRf;
            ev.power_ratio = 0.0;
            ev.digital_ratio = 0.0;
            ev.analog_rf_ratio = 1.0;
            reason_set.insert("forced by option: analog_rf");
        } else if (dr.source == RegionSource::Floorplan && !dr.explicit_domain_label.empty()) {
            const std::optional<RegionKind> hinted = kind_from_domain_label(dr.explicit_domain_label);
            if (hinted.has_value()) {
                reg.kind = *hinted;
                reason_set.insert("explicit floorplan domain: " + dr.explicit_domain_label);
                if (!ev.has_evidence) {
                    ev.has_evidence = true;
                    ev.power_ratio = (*hinted == RegionKind::Power) ? 1.0 : 0.0;
                    ev.analog_rf_ratio = (*hinted == RegionKind::AnalogRf) ? 1.0 : 0.0;
                    ev.digital_ratio = (*hinted == RegionKind::Digital || *hinted == RegionKind::Other) ? 1.0 : 0.0;
                    if (*hinted == RegionKind::Mixed) {
                        ev.power_ratio = 0.5;
                        ev.digital_ratio = 0.5;
                    }
                }
            } else {
                reg.kind = all_other ? RegionKind::Other : RegionKind::Digital;
            }
        } else if (all_other || dr.is_other_bucket) {
            reg.kind = RegionKind::Other;
            ev.digital_ratio = 1.0;  // Decision 36: treated by digital defaults
            ev.power_ratio = 0.0;
            ev.analog_rf_ratio = 0.0;
            reason_set.insert("mechanical/non-electrical parts (digital default weights per Decision 36)");
        } else if (!ev.has_evidence) {
            reg.kind = RegionKind::Digital;
            reason_set.insert("no discriminating evidence; using digital defaults");
        } else {
            if (ev.analog_rf_score >= ev.power_score && ev.analog_rf_score >= ev.digital_score &&
                ev.analog_rf_ratio >= 0.40) {
                reg.kind = (ev.power_ratio >= 0.35 && ev.has_switching_node) ? RegionKind::Mixed
                                                                             : RegionKind::AnalogRf;
            } else if (ev.power_score >= ev.digital_score && ev.power_score >= ev.analog_rf_score &&
                       ev.power_ratio >= 0.40) {
                reg.kind = (ev.digital_ratio >= 0.35) ? RegionKind::Mixed : RegionKind::Power;
            } else if (ev.digital_ratio >= 0.40) {
                reg.kind = ((ev.power_ratio >= 0.35 && ev.has_switching_node) || ev.analog_rf_ratio >= 0.38)
                               ? RegionKind::Mixed
                               : RegionKind::Digital;
            } else {
                reg.kind = RegionKind::Mixed;
            }
        }

        // Deterministic name for Tier-4 clusters.
        if (!dr.name.empty()) {
            reg.name = dr.name;
        } else {
            const std::string& anchor_ref = board.parts[canon_to_orig_part[anchor_canon]].refdes;
            const std::string base = std::string(region_kind_name(reg.kind)) + "_" + anchor_ref;
            reg.name = make_unique_region_name(base, used_region_names);
        }

        if (reg.domain_label.empty()) {
            reg.domain_label = region_kind_name(reg.kind);
        }

        ev.reasons.assign(reason_set.begin(), reason_set.end());
        regions.push_back(std::move(reg));
    }

    // Sort regions deterministically by canonical name (preserving complete permutation invariance).
    std::sort(regions.begin(), regions.end(), [](const DiscoveredRegion& a, const DiscoveredRegion& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.member_refs < b.member_refs;
    });

    // Build part_orig -> final region index lookup & total other_parts count.
    std::vector<std::size_t> orig_part_to_region(n_parts, 0);
    int total_other_parts = 0;
    for (std::size_t ri = 0; ri < regions.size(); ++ri) {
        total_other_parts += regions[ri].other_part_count;
        for (std::size_t j = 0; j < regions[ri].member_indices.size(); ++j) {
            orig_part_to_region[regions[ri].member_indices[j]] = ri;
        }
    }
    report.other_parts = total_other_parts;
    report.regions = std::move(regions);

    // -----------------------------------------------------------------------
    // Step 6: Synthesize deterministic PlacementRuleSet
    // -----------------------------------------------------------------------
    PlacementRuleSet& rules = report.placement_rules;

    // 6a. Per-region cohesion, thermal, escape, switching-loop, and creepage rules (smooth / no cliff).
    rules.region_cohesion.reserve(report.regions.size());
    for (const DiscoveredRegion& r : report.regions) {
        RegionCohesionRule cr;
        cr.region_name = r.name;
        cr.kind = r.kind;

        const double pr = r.evidence.power_ratio;
        const double dr = r.evidence.digital_ratio;
        const double ar = r.evidence.analog_rf_ratio;

        if (r.kind == RegionKind::Other) {
            // Decision 36: treated by digital defaults.
            cr.cohesion_weight = 1.5;
            cr.thermal_weight = 1.0;
            cr.escape_margin_factor = 1.0;
            cr.switching_loop_weight = 0.0;
            cr.creepage_margin_mm = 0.0;
        } else {
            // Smooth continuous blend across power / digital / analog_rf ratios (no step cliff).
            cr.cohesion_weight = 1.5 * dr + 3.5 * pr + 3.2 * ar +
                                 (r.evidence.has_switching_node ? 1.25 : 0.0);
            cr.thermal_weight = 1.0 + 3.0 * pr + 0.5 * std::min(r.evidence.total_power_w, 10.0) +
                                0.2 * std::min(r.evidence.max_current_a, 10.0);
            cr.escape_margin_factor = 1.0 + 0.4 * dr +
                                      0.25 * std::min(4.0, static_cast<double>(r.evidence.fine_pitch_part_count));
            cr.switching_loop_weight =
                (r.evidence.has_switching_node ? 4.0 : 0.0) + 2.5 * pr +
                0.3 * std::min(r.evidence.max_current_a, 10.0);
            cr.creepage_margin_mm = r.evidence.has_high_voltage ? 2.5 : 0.0;
        }
        rules.region_cohesion.push_back(std::move(cr));
    }

    // 6b. Per-net placement weights (elevated for SW/LX, high-current, CLK/HS, analog/RF, cross-region sense/gate).
    // Also collect signal-flow edges between distinct regions for adjacency synthesis.
    std::map<std::pair<std::size_t, std::size_t>, std::pair<int, double>> inter_region_flow;

    rules.net_weights.reserve(canon_nets.size());
    for (const CanonNetData& nd : canon_nets) {
        const InferNet& inet = board.nets[nd.orig_net_idx];
        RegionNetWeight nw;
        nw.net_index = nd.orig_net_idx;
        nw.net_name = nd.cls.net_name;
        nw.role = nd.cls.role;
        nw.prefer_in_line = inet.is_diff_pair;

        // Collect distinct non-Other regions touched by this net.
        std::set<std::size_t> touched_regs;
        double avg_power_ratio = 0.0;
        double avg_analog_ratio = 0.0;
        for (std::size_t cp : nd.canon_parts) {
            const std::size_t ri = orig_part_to_region[canon_to_orig_part[cp]];
            if (report.regions[ri].kind != RegionKind::Other) {
                touched_regs.insert(ri);
            }
        }
        if (!touched_regs.empty()) {
            for (std::size_t ri : touched_regs) {
                avg_power_ratio += report.regions[ri].evidence.power_ratio;
                avg_analog_ratio += report.regions[ri].evidence.analog_rf_ratio;
            }
            avg_power_ratio /= static_cast<double>(touched_regs.size());
            avg_analog_ratio /= static_cast<double>(touched_regs.size());
        }

        const bool is_cross = !nd.cls.is_global_rail && touched_regs.size() >= 2;
        nw.is_cross_region = is_cross;

        const double cur_boost =
            (inet.current_a.has_value() && *inet.current_a > 0.0)
                ? std::min(3.0, *inet.current_a * 0.6)
                : 0.0;

        switch (nd.cls.role) {
            case RegionNetRole::PowerRail:
                nw.weight = (nd.canon_parts.size() <= 4 && avg_power_ratio > 0.5)
                                ? (2.5 + 1.5 * avg_power_ratio + cur_boost)
                                : (0.15 + 0.35 * cur_boost);
                nw.keep_short_and_tight = (nd.canon_parts.size() <= 4 && avg_power_ratio > 0.5);
                nw.reason = nw.keep_short_and_tight ? "local high-current power loop" : "global power rail";
                break;
            case RegionNetRole::GroundRail:
                nw.weight = 0.15;
                nw.reason = "global ground rail";
                break;
            case RegionNetRole::SwitchingNode:
                nw.weight = 5.5 + 1.5 * avg_power_ratio + cur_boost;
                nw.max_length_hint_mm = 10.0;
                nw.keep_short_and_tight = true;
                nw.reason = "switching node loop (keep short and tight)";
                break;
            case RegionNetRole::ClockOrHighSpeed:
                nw.weight = 2.8 + (inet.is_diff_pair ? 0.8 : 0.0) + (inet.is_length_matched ? 0.7 : 0.0);
                nw.max_length_hint_mm = 25.0;
                nw.keep_short_and_tight = true;
                nw.reason = inet.is_diff_pair ? "high-speed differential pair" : "clock/high-speed net";
                break;
            case RegionNetRole::AnalogOrRf:
                nw.weight = 2.5 + 1.0 * avg_analog_ratio;
                nw.max_length_hint_mm = 20.0;
                nw.keep_short_and_tight = true;
                nw.reason = "sensitive analog/RF net";
                break;
            case RegionNetRole::ControlOrEnable:
                if (is_cross) {
                    const std::string up = to_upper_ascii(strip_net_leaf(nd.cls.net_name));
                    const bool is_sense_or_gate =
                        contains_sv(up, "SENSE") || contains_sv(up, "SNS") || contains_sv(up, "FB") ||
                        contains_sv(up, "GATE") || contains_sv(up, "DRV");
                    nw.weight = is_sense_or_gate ? 2.6 : 1.25;
                    nw.keep_short_and_tight = is_sense_or_gate;
                    nw.max_length_hint_mm = is_sense_or_gate ? 20.0 : 0.0;
                    nw.reason = is_sense_or_gate ? "cross-region gate-drive/sense net"
                                                 : "cross-region control/enable net";
                } else {
                    nw.weight = 1.0;
                    nw.reason = "control/enable signal";
                }
                break;
            case RegionNetRole::DigitalSignal:
                nw.weight = 1.0 + 0.4 * avg_power_ratio + cur_boost;
                if (inet.is_length_matched) {
                    nw.weight += 1.0;
                    nw.keep_short_and_tight = true;
                }
                nw.reason = is_cross ? "inter-region digital signal" : "digital signal";
                break;
        }

        // Accumulate inter-region signal flow for adjacency rules.
        if (is_cross && touched_regs.size() <= 6) {
            std::vector<std::size_t> tv(touched_regs.begin(), touched_regs.end());
            const double flow_w = nw.weight / static_cast<double>(tv.size() - 1);
            for (std::size_t a = 0; a < tv.size(); ++a) {
                for (std::size_t b = a + 1; b < tv.size(); ++b) {
                    auto& slot = inter_region_flow[{tv[a], tv[b]}];
                    slot.first += 1;
                    slot.second += flow_w;
                }
            }
        }

        rules.net_weights.push_back(std::move(nw));
    }

    // The capacitors and the supply pins for the placement rule (item 328). The canonical
    // part order makes the result independent of the input order.
    const auto collect_decoupling_facts = [&] {
        for (std::size_t cp = 0; cp < n_parts; ++cp) {
            const InferPart& part = board.parts[canon_to_orig_part[cp]];
            if (part.is_dnp) report.decoupling_facts.unfitted_parts.push_back(part.refdes);
            const int copper_pads = part.pad_count - part.non_copper_pads;
            if (is_capacitor_reference(part.refdes) && part.two_copper_terminals.value_or(copper_pads == 2) &&
                decoupling_nets[cp].size() == 1 && part_ground_nets[cp].size() == 1) {
                DecouplingCapacitorFact cap;
                cap.ref = part.refdes;
                cap.supply_net = canon_nets[decoupling_nets[cp].front()].cls.net_name;
                cap.ground_net = canon_nets[part_ground_nets[cp].front()].cls.net_name;
                cap.value_uf = parse_capacitance_uf(part.value);
                cap.bulk = is_bulk_capacitor(part);
                for (const RegionDecouplingRule& rule : rules.decoupling_rules) {
                    if (rule.cap_ref == cap.ref && rule.rail_name == cap.supply_net) {
                        cap.target_ic_ref = rule.target_ic_ref;
                        break;
                    }
                }
                report.decoupling_facts.capacitors.push_back(std::move(cap));
            }
            if (part.is_dnp || !is_decoupling_ic(part.refdes, copper_pads)) continue;
            for (std::size_t cni : decoupling_nets[cp]) {
                const std::string& net = canon_nets[cni].cls.net_name;
                // Some parts have an input that the board ties to the rail. Use the pin type if
                // the board file has it.
                std::set<std::string> typed, all;
                for (const InferPinIncidence& pin : part.pins) {
                    if (pin.net_name != net || pin.pad_number.empty()) continue;
                    all.insert(pin.pad_number);
                    if (pin.pin_type.starts_with("power_")) typed.insert(pin.pad_number);
                }
                for (const std::string& pin : typed.empty() ? all : typed) {
                    report.decoupling_facts.supply_pins.push_back(
                        {part.refdes, pin, net, has_fine_pitch(part) || part.pad_count >= 32,
                         has_fine_pitch(part), canon_nets[cni].cls.role == RegionNetRole::AnalogOrRf});
                }
            }
        }
    };

    // 6c. Decoupling-capacitor-to-IC attraction rules.
    std::sort(decoupling_attachments.begin(), decoupling_attachments.end(),
              [&](const DecouplingAttachment& a, const DecouplingAttachment& b) {
                  const std::string& ca = board.parts[canon_to_orig_part[a.cap_canon]].refdes;
                  const std::string& cb = board.parts[canon_to_orig_part[b.cap_canon]].refdes;
                  if (ca != cb) return ca < cb;
                  return a.rail_name < b.rail_name;
              });
    for (const DecouplingAttachment& da : decoupling_attachments) {
        const InferPart& cap = board.parts[canon_to_orig_part[da.cap_canon]];
        const InferPart& ic = board.parts[canon_to_orig_part[da.target_ic_canon]];
        if (cap.refdes == ic.refdes) continue;
        RegionDecouplingRule dr;
        dr.cap_ref = cap.refdes;
        dr.target_ic_ref = ic.refdes;
        dr.rail_name = da.rail_name;
        const DecouplingStrength pull =
            decoupling_strength(is_bulk_capacitor(cap), has_fine_pitch(ic) || ic.pad_count >= 32);
        dr.attraction_weight = pull.weight;
        dr.max_distance_mm = pull.max_distance_mm;
        rules.decoupling_rules.push_back(std::move(dr));
    }

    collect_decoupling_facts();

    // 6d. Inter-region keep_away rules (explicit floorplan hints first, then automatic noisy vs sensitive isolation).
    std::map<std::pair<std::string, std::string>, RegionKeepAwayRule> keep_away_map;
    auto upsert_keep_away = [&](const std::string& ra, const std::string& rb, double sep_mm,
                                double pen, std::optional<RegionGap> gap, const std::string& reason) {
        const bool from_fp = !gap;
        if (ra.empty() || rb.empty() || ra == rb) return;
        const std::pair<std::string, std::string> key = (ra < rb) ? std::make_pair(ra, rb) : std::make_pair(rb, ra);
        auto it = keep_away_map.find(key);
        if (it == keep_away_map.end()) {
            RegionKeepAwayRule r;
            r.region_a = key.first;
            r.region_b = key.second;
            r.min_separation_mm = sep_mm;
            r.penalty_weight = pen;
            r.from_floorplan = from_fp;
            r.gap = gap;
            r.reason = reason;
            keep_away_map.emplace(key, std::move(r));
        } else if (!from_fp && it->second.from_floorplan) {
            // Retain the domain pair for the report. The floorplan supplies the distance.
            it->second.gap = gap;
        } else if (from_fp || sep_mm > it->second.min_separation_mm) {
            it->second.min_separation_mm = std::max(it->second.min_separation_mm, sep_mm);
            it->second.penalty_weight = std::max(it->second.penalty_weight, pen);
            it->second.from_floorplan = it->second.from_floorplan || from_fp;
            if (from_fp) it->second.reason = reason;
        }
    };

    for (const InferFloorplanPairHint& kh : board.floorplan.keep_away) {
        const double sep = (kh.strength > 0.0) ? kh.strength : options.switching_to_analog_keep_away_mm;
        const std::string reason = kh.reason.empty() ? "explicit floorplan keep_away" : kh.reason;
        upsert_keep_away(kh.block_a, kh.block_b, sep, 10.0, std::nullopt, reason);
    }

    for (std::size_t a = 0; a < report.regions.size(); ++a) {
        const DiscoveredRegion& ra = report.regions[a];
        if (ra.kind == RegionKind::Other) continue;
        for (std::size_t b = a + 1; b < report.regions.size(); ++b) {
            const DiscoveredRegion& rb = report.regions[b];
            if (rb.kind == RegionKind::Other) continue;

            const bool a_power = (ra.kind == RegionKind::Power ||
                                  (ra.kind == RegionKind::Mixed && ra.evidence.has_switching_node));
            const bool b_power = (rb.kind == RegionKind::Power ||
                                  (rb.kind == RegionKind::Mixed && rb.evidence.has_switching_node));
            const bool a_analog = (ra.kind == RegionKind::AnalogRf);
            const bool b_analog = (rb.kind == RegionKind::AnalogRf);
            const bool a_hs_dig = (ra.kind == RegionKind::Digital &&
                                   (ra.evidence.has_clock_or_high_speed || ra.evidence.digital_part_count > 0));
            const bool b_hs_dig = (rb.kind == RegionKind::Digital &&
                                   (rb.evidence.has_clock_or_high_speed || rb.evidence.digital_part_count > 0));

            if ((a_power && b_analog) || (b_power && a_analog)) {
                const bool switching = (a_power && ra.evidence.has_switching_node) ||
                                       (b_power && rb.evidence.has_switching_node);
                const double sep = switching ? options.switching_to_analog_keep_away_mm
                                             : options.linear_power_to_analog_keep_away_mm;
                upsert_keep_away(ra.name, rb.name, sep, switching ? 8.0 : 5.0,
                                 switching ? RegionGap::SwitchingAnalog : RegionGap::LinearAnalog,
                                 switching ? "isolate noisy switching power stage from analog/RF region"
                                           : "isolate power stage from analog/RF region");
            } else if ((a_power && ra.evidence.has_switching_node && is_clock_domain_region(rb) && !b_power) ||
                       (b_power && rb.evidence.has_switching_node && is_clock_domain_region(ra) && !a_power)) {
                upsert_keep_away(ra.name, rb.name, options.switching_to_clock_keep_away_mm, 6.0,
                                 RegionGap::SwitchingClock,
                                 "isolate noisy switching power stage from clock/high-speed region");
            } else if ((a_hs_dig && b_analog) || (b_hs_dig && a_analog)) {
                upsert_keep_away(ra.name, rb.name, options.high_speed_digital_to_analog_keep_away_mm, 5.0,
                                 RegionGap::DigitalAnalog,
                                 "isolate digital/high-speed region from sensitive analog/RF region");
            }
        }
    }

    for (auto it = keep_away_map.begin(); it != keep_away_map.end();) {
        auto& rule = it->second;
        if (!rule.from_floorplan && rule.min_separation_mm == 0.0) {
            rules.disabled_keep_away.push_back(std::move(rule));
            it = keep_away_map.erase(it);
        } else {
            rules.keep_away.push_back(std::move(rule));
            ++it;
        }
    }

    // 6e. Inter-region adjacency rules (explicit floorplan hints + signal-flow adjacency).
    std::map<std::pair<std::string, std::string>, RegionAdjacencyRule> adj_rule_map;
    for (const InferFloorplanPairHint& ah : board.floorplan.adjacency) {
        if (ah.block_a.empty() || ah.block_b.empty() || ah.block_a == ah.block_b) continue;
        const auto key = (ah.block_a < ah.block_b) ? std::make_pair(ah.block_a, ah.block_b)
                                                   : std::make_pair(ah.block_b, ah.block_a);
        RegionAdjacencyRule ar;
        ar.region_a = key.first;
        ar.region_b = key.second;
        ar.weight = (ah.strength > 0.0) ? ah.strength : 2.0;
        ar.from_floorplan = true;
        ar.reason = ah.reason.empty() ? "explicit floorplan adjacency" : ah.reason;
        adj_rule_map[key] = std::move(ar);
    }

    for (const auto& [pair_idx, flow] : inter_region_flow) {
        const std::string& na = report.regions[pair_idx.first].name;
        const std::string& nb = report.regions[pair_idx.second].name;
        const auto key = (na < nb) ? std::make_pair(na, nb) : std::make_pair(nb, na);
        if (keep_away_map.count(key) > 0 && adj_rule_map.count(key) == 0) {
            // Do not contradict automatic keep_away with automatic adjacency.
            continue;
        }
        auto it = adj_rule_map.find(key);
        if (it == adj_rule_map.end()) {
            RegionAdjacencyRule ar;
            ar.region_a = key.first;
            ar.region_b = key.second;
            ar.shared_signal_nets = flow.first;
            ar.weight = std::min(6.0, 0.5 + 0.5 * std::log2(1.0 + flow.second));
            ar.from_floorplan = false;
            ar.reason = "signal-flow connectivity (" + std::to_string(flow.first) + " shared signal nets)";
            adj_rule_map.emplace(key, std::move(ar));
        } else {
            it->second.shared_signal_nets = flow.first;
        }
    }

    for (auto& [_, ar] : adj_rule_map) {
        rules.adjacency.push_back(std::move(ar));
    }

    if (options.infer_gate_loops) {
        report.gate_loops = infer_gate_loops(board, options.gate_loop_options);
    }
    if (options.discover_channel_arrays) {
        report.channel_arrays = kr::discover_channel_arrays(board, options.channel_array_options);
    }

    return report;
}

// ---------------------------------------------------------------------------
// Report lookup helpers and deterministic JSON serialization
// ---------------------------------------------------------------------------

const DiscoveredRegion* RegionInferReport::find_region(std::string_view name) const {
    for (const DiscoveredRegion& r : regions) {
        if (r.name == name) return &r;
    }
    return nullptr;
}

const DiscoveredRegion* RegionInferReport::find_region_of_part(std::string_view refdes) const {
    for (const DiscoveredRegion& r : regions) {
        for (const std::string& ref : r.member_refs) {
            if (ref == refdes) return &r;
        }
    }
    return nullptr;
}

const InferNetClassification* RegionInferReport::find_net(std::string_view net_name) const {
    for (const InferNetClassification& n : nets) {
        if (n.net_name == net_name) return &n;
    }
    return nullptr;
}

const RegionNetWeight* RegionInferReport::find_net_weight(std::string_view net_name) const {
    for (const RegionNetWeight& nw : placement_rules.net_weights) {
        if (nw.net_name == net_name) return &nw;
    }
    return nullptr;
}

std::string FloorplanSignals::to_json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    auto strings = [&](const std::vector<std::string>& values) {
        out << '[';
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (i) out << ',';
            out << json_escape(values[i]);
        }
        out << ']';
    };
    out << '[';
    for (std::size_t i = 0; i < buses.size(); ++i) {
        const auto& bus = buses[i];
        for (std::size_t end = 0; end < 2; ++end) {
            const auto& g = bus.ends[end];
            const auto& peer = bus.ends[1 - end];
            if (i || end) out << ',';
            out << "{\"bus_id\":" << i + 1 << ",\"part\":" << json_escape(g.part)
                << ",\"part_index\":" << g.part_index
                << ",\"connected_part\":" << json_escape(peer.part)
                << ",\"connected_part_index\":" << peer.part_index << ",\"pins\":";
            strings(g.pins);
            out << ",\"nets\":";
            strings(bus.nets);
            out << ",\"net_count\":" << bus.nets.size()
                << ",\"package_side\":" << (g.package_side.empty() ? "null" : json_escape(g.package_side))
                << ",\"angle_deg\":";
            if (g.angle_deg) out << *g.angle_deg;
            else out << "null";
            out << ",\"crossings\":" << bus.crossings << ",\"width_um\":" << bus.width_um << '}';
        }
    }
    out << ']';
    return out.str();
}

std::string RegionInferReport::to_json() const {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());

    oss << "{\n";
    oss << "  \"schema_version\": " << schema_version << ",\n";
    oss << "  \"board_name\": " << json_escape(board_name) << ",\n";
    oss << "  \"force_mode\": " << json_escape(region_force_mode_name(force_mode)) << ",\n";
    oss << "  \"total_parts\": " << total_parts << ",\n";
    oss << "  \"total_nets\": " << total_nets << ",\n";
    oss << "  \"other_parts\": " << other_parts << ",\n";
    if (input_signals) oss << "  \"input_pin_groups\": " << input_signals->to_json() << ",\n";
    oss << "  \"region_count\": " << regions.size() << ",\n";

    if (!bootstrap.empty()) {
        oss << "  \"bootstrap\": [";
        for (const auto& b : bootstrap) {
            if (&b != &bootstrap.front()) oss << ",";
            oss << "{\"cap_ref\":" << json_escape(b.cap_ref)
                << ",\"driver_ref\":" << json_escape(b.driver_ref)
                << ",\"supply_net\":" << json_escape(b.supply_net)
                << ",\"switch_net\":" << json_escape(b.switch_net) << "}";
        }
        oss << "],\n";
    }
    if (!commutation_loops.empty()) {
        oss << "  \"commutation_loops\": [";
        for (const auto& c : commutation_loops) {
            if (&c != &commutation_loops.front()) oss << ",";
            oss << "{\"name\":" << json_escape(c.name)
                << ",\"topology\":" << json_escape(c.topology)
                << ",\"switch_net\":" << json_escape(c.switch_net)
                << ",\"supply_net\":" << json_escape(c.supply_net)
                << ",\"return_net\":" << json_escape(c.return_net)
                << ",\"input_cap_ref\":" << json_escape(c.input_cap_ref)
                << ",\"high_switch_ref\":" << json_escape(c.high_switch_ref)
                << ",\"low_switch_ref\":" << json_escape(c.low_switch_ref)
                << ",\"inductor_ref\":" << json_escape(c.inductor_ref)
                << ",\"evidence\":" << json_escape(c.evidence) << "}";
        }
        oss << "],\n";
    }

    // Regions
    oss << "  \"regions\": [";
    for (std::size_t i = 0; i < regions.size(); ++i) {
        const DiscoveredRegion& r = regions[i];
        oss << (i == 0 ? "\n" : ",\n");
        oss << "    {\n";
        oss << "      \"name\": " << json_escape(r.name) << ",\n";
        oss << "      \"kind\": " << json_escape(region_kind_name(r.kind)) << ",\n";
        oss << "      \"source\": " << json_escape(region_source_name(r.source)) << ",\n";
        oss << "      \"domain_label\": " << json_escape(r.domain_label) << ",\n";
        oss << "      \"other_part_count\": " << r.other_part_count << ",\n";
        oss << "      \"member_refs\": [";
        for (std::size_t j = 0; j < r.member_refs.size(); ++j) {
            if (j > 0) oss << ", ";
            oss << json_escape(r.member_refs[j]);
        }
        oss << "],\n";
        oss << "      \"evidence\": {\n";
        oss << "        \"power_score\": " << json_double(r.evidence.power_score) << ",\n";
        oss << "        \"digital_score\": " << json_double(r.evidence.digital_score) << ",\n";
        oss << "        \"analog_rf_score\": " << json_double(r.evidence.analog_rf_score) << ",\n";
        oss << "        \"power_ratio\": " << json_double(r.evidence.power_ratio) << ",\n";
        oss << "        \"digital_ratio\": " << json_double(r.evidence.digital_ratio) << ",\n";
        oss << "        \"analog_rf_ratio\": " << json_double(r.evidence.analog_rf_ratio) << ",\n";
        oss << "        \"has_evidence\": " << (r.evidence.has_evidence ? "true" : "false") << ",\n";
        oss << "        \"has_switching_node\": " << (r.evidence.has_switching_node ? "true" : "false") << ",\n";
        oss << "        \"reasons\": [";
        for (std::size_t j = 0; j < r.evidence.reasons.size(); ++j) {
            if (j > 0) oss << ", ";
            oss << json_escape(r.evidence.reasons[j]);
        }
        oss << "]\n";
        oss << "      }\n";
        oss << "    }";
    }
    oss << (regions.empty() ? "],\n" : "\n  ],\n");

    // Nets + synthesized net weights
    oss << "  \"nets\": [";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        const InferNetClassification& n = nets[i];
        const RegionNetWeight* nw = (i < placement_rules.net_weights.size()) ? &placement_rules.net_weights[i] : nullptr;
        oss << (i == 0 ? "\n" : ",\n");
        oss << "    {\n";
        oss << "      \"name\": " << json_escape(n.net_name) << ",\n";
        oss << "      \"role\": " << json_escape(region_net_role_name(n.role)) << ",\n";
        oss << "      \"is_global_rail\": " << (n.is_global_rail ? "true" : "false") << ",\n";
        oss << "      \"fanout_parts\": " << n.fanout_parts << ",\n";
        oss << "      \"pad_count\": " << n.pad_count << ",\n";
        oss << "      \"weight\": " << json_double(nw ? nw->weight : 1.0) << ",\n";
        oss << "      \"max_length_hint_mm\": " << json_double(nw ? nw->max_length_hint_mm : 0.0) << ",\n";
        oss << "      \"is_cross_region\": " << ((nw && nw->is_cross_region) ? "true" : "false") << ",\n";
        oss << "      \"keep_short_and_tight\": " << ((nw && nw->keep_short_and_tight) ? "true" : "false") << ",\n";
        oss << "      \"evidence\": " << json_escape(n.evidence) << "\n";
        oss << "    }";
    }
    oss << (nets.empty() ? "],\n" : "\n  ],\n");

    // Placement rules
    oss << "  \"placement_rules\": {\n";

    oss << "    \"cohesion\": [";
    for (std::size_t i = 0; i < placement_rules.region_cohesion.size(); ++i) {
        const RegionCohesionRule& c = placement_rules.region_cohesion[i];
        oss << (i == 0 ? "\n" : ",\n");
        oss << "      {"
            << "\"region_name\": " << json_escape(c.region_name) << ", "
            << "\"kind\": " << json_escape(region_kind_name(c.kind)) << ", "
            << "\"cohesion_weight\": " << json_double(c.cohesion_weight) << ", "
            << "\"thermal_weight\": " << json_double(c.thermal_weight) << ", "
            << "\"escape_margin_factor\": " << json_double(c.escape_margin_factor) << ", "
            << "\"switching_loop_weight\": " << json_double(c.switching_loop_weight) << ", "
            << "\"creepage_margin_mm\": " << json_double(c.creepage_margin_mm)
            << "}";
    }
    oss << (placement_rules.region_cohesion.empty() ? "],\n" : "\n    ],\n");

    oss << "    \"decoupling\": [";
    for (std::size_t i = 0; i < placement_rules.decoupling_rules.size(); ++i) {
        const RegionDecouplingRule& d = placement_rules.decoupling_rules[i];
        oss << (i == 0 ? "\n" : ",\n");
        oss << "      {"
            << "\"cap_ref\": " << json_escape(d.cap_ref) << ", "
            << "\"target_ic_ref\": " << json_escape(d.target_ic_ref) << ", "
            << "\"rail_name\": " << json_escape(d.rail_name) << ", "
            << "\"attraction_weight\": " << json_double(d.attraction_weight) << ", "
            << "\"max_distance_mm\": " << json_double(d.max_distance_mm)
            << "}";
    }
    oss << (placement_rules.decoupling_rules.empty() ? "],\n" : "\n    ],\n");

    oss << "    \"keep_away\": [";
    for (std::size_t i = 0; i < placement_rules.keep_away.size(); ++i) {
        const RegionKeepAwayRule& k = placement_rules.keep_away[i];
        oss << (i == 0 ? "\n" : ",\n");
        oss << "      {"
            << "\"region_a\": " << json_escape(k.region_a) << ", "
            << "\"region_b\": " << json_escape(k.region_b) << ", "
            << "\"min_separation_mm\": " << json_double(k.min_separation_mm) << ", "
            << "\"penalty_weight\": " << json_double(k.penalty_weight) << ", "
            << "\"from_floorplan\": " << (k.from_floorplan ? "true" : "false") << ", "
            << "\"reason\": " << json_escape(k.reason)
            << "}";
    }
    oss << (placement_rules.keep_away.empty() ? "],\n" : "\n    ],\n");

    oss << "    \"adjacency\": [";
    for (std::size_t i = 0; i < placement_rules.adjacency.size(); ++i) {
        const RegionAdjacencyRule& a = placement_rules.adjacency[i];
        oss << (i == 0 ? "\n" : ",\n");
        oss << "      {"
            << "\"region_a\": " << json_escape(a.region_a) << ", "
            << "\"region_b\": " << json_escape(a.region_b) << ", "
            << "\"weight\": " << json_double(a.weight) << ", "
            << "\"shared_signal_nets\": " << a.shared_signal_nets << ", "
            << "\"from_floorplan\": " << (a.from_floorplan ? "true" : "false") << ", "
            << "\"reason\": " << json_escape(a.reason)
            << "}";
    }
    oss << (placement_rules.adjacency.empty() ? "]\n" : "\n    ]\n");

    if (!gate_loops.empty()) {
        oss << "  },\n";
        oss << "  \"gate_loops\": [\n";
        for (std::size_t gi = 0; gi < gate_loops.size(); ++gi) {
            const GateLoopSpec& gl = gate_loops[gi];
            oss << "    {\"name\": " << json_escape(gl.name)
                << ", \"drive_net\": " << json_escape(gl.drive_net)
                << ", \"gate_net\": " << json_escape(gl.gate_net)
                << ", \"series_resistor_ref\": " << json_escape(gl.series_resistor_ref)
                << ", \"return_net\": " << json_escape(gl.return_net)
                << ", \"max_separation_um\": " << json_double(gl.max_separation_um)
                << ", \"same_layer_only\": " << (gl.same_layer_only ? "true" : "false")
                << ", \"endpoint_return_via_radius_um\": " << json_double(gl.endpoint_return_via_radius_um)
                << "}" << (gi + 1 < gate_loops.size() ? "," : "") << "\n";
        }
        oss << "  ]";
    } else {
        oss << "  }";
    }
    if (!partition_competition.empty()) {
        oss << ",\n  \"winning_partition_source\": " << json_escape(winning_partition_source) << ",\n";
        oss << "  \"partition_competition\": [";
        for (std::size_t i = 0; i < partition_competition.size(); ++i) {
            const auto& c = partition_competition[i];
            oss << (i == 0 ? "\n" : ",\n");
            oss << "    {"
                << "\"source\": " << json_escape(c.source) << ", "
                << "\"available\": " << (c.available ? "true" : "false") << ", "
                << "\"region_count\": " << c.region_count << ", "
                << "\"domain_purity\": " << json_double(c.domain_purity) << ", "
                << "\"net_cohesion\": " << json_double(c.net_cohesion) << ", "
                << "\"modularity\": " << json_double(c.modularity) << ", "
                << "\"composite_purity_score\": " << json_double(c.composite_purity_score) << ", "
                << "\"reason\": " << json_escape(c.reason)
                << "}";
        }
        oss << "\n  ]\n";
    }

    if (!channel_arrays.empty()) {
        oss << ",\n  \"channel_arrays\": " << channel_arrays_to_json(channel_arrays) << "\n";
    } else if (partition_competition.empty()) {
        oss << "\n";
    }
    oss << "}\n";
    return oss.str();
}

}  // namespace kr
