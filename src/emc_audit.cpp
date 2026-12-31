// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/emc_audit.hpp"

#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "shell_esd_audit.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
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

namespace kr {

const char* emc_profile_name(EmcProfile profile) {
    switch (profile) {
        case EmcProfile::FccPart15ClassB: return "fcc_part15_b";
        case EmcProfile::FccPart15ClassA: return "fcc_part15_a";
        case EmcProfile::Cispr32ClassB: return "cispr32_b";
        case EmcProfile::Cispr32ClassA: return "cispr32_a";
        case EmcProfile::Cispr25: return "cispr25";
    }
    return "fcc_part15_b";
}

const char* emc_profile_label(EmcProfile profile) {
    switch (profile) {
        case EmcProfile::FccPart15ClassB: return "FCC Part 15 Class B (residential)";
        case EmcProfile::FccPart15ClassA: return "FCC Part 15 Class A (commercial/industrial)";
        case EmcProfile::Cispr32ClassB: return "CISPR 32 Class B (multimedia residential)";
        case EmcProfile::Cispr32ClassA: return "CISPR 32 Class A (multimedia commercial)";
        case EmcProfile::Cispr25: return "CISPR 25 (automotive components)";
    }
    return "FCC Part 15 Class B (residential)";
}

std::optional<EmcProfile> parse_emc_profile(std::string_view text) {
    std::string low;
    low.reserve(text.size());
    for (unsigned char c : text) {
        if (c == '-' || c == ' ') low.push_back('_');
        else low.push_back(static_cast<char>(std::tolower(c)));
    }
    if (low == "fcc_part15_b" || low == "fcc15b" || low == "fcc_b" || low == "fcc_part15") {
        return EmcProfile::FccPart15ClassB;
    }
    if (low == "fcc_part15_a" || low == "fcc15a" || low == "fcc_a") {
        return EmcProfile::FccPart15ClassA;
    }
    if (low == "cispr32_b" || low == "cispr_32_b" || low == "cispr32") {
        return EmcProfile::Cispr32ClassB;
    }
    if (low == "cispr32_a" || low == "cispr_32_a") {
        return EmcProfile::Cispr32ClassA;
    }
    if (low == "cispr25" || low == "cispr_25") {
        return EmcProfile::Cispr25;
    }
    return std::nullopt;
}

std::vector<EmcFrequencyBand> emc_profile_bands(EmcProfile profile) {
    switch (profile) {
        case EmcProfile::FccPart15ClassB:
            return {
                {"Conducted LF/MF", "conducted", 0.15, 0.5, "66 to 56 dBuV QP / 56 to 46 dBuV AVG", "47 CFR 15.107(a)"},
                {"Conducted HF-low", "conducted", 0.5, 5.0, "56 dBuV QP / 46 dBuV AVG", "47 CFR 15.107(a)"},
                {"Conducted HF-high", "conducted", 5.0, 30.0, "60 dBuV QP / 50 dBuV AVG", "47 CFR 15.107(a)"},
                {"Radiated VHF-low (3 m)", "radiated", 30.0, 88.0, "40.0 dBuV/m QP at 3 m", "47 CFR 15.109(a)"},
                {"Radiated VHF-high (3 m)", "radiated", 88.0, 216.0, "43.5 dBuV/m QP at 3 m", "47 CFR 15.109(a)"},
                {"Radiated UHF (3 m)", "radiated", 216.0, 960.0, "46.0 dBuV/m QP at 3 m", "47 CFR 15.109(a)"},
                {"Radiated SHF (3 m)", "radiated", 960.0, 40000.0, "54.0 dBuV/m AVG at 3 m", "47 CFR 15.109(a)/15.33"},
            };
        case EmcProfile::FccPart15ClassA:
            return {
                {"Conducted LF/MF", "conducted", 0.15, 0.5, "79 dBuV QP / 66 dBuV AVG", "47 CFR 15.107(b)"},
                {"Conducted HF", "conducted", 0.5, 30.0, "73 dBuV QP / 60 dBuV AVG", "47 CFR 15.107(b)"},
                {"Radiated VHF-low (10 m)", "radiated", 30.0, 88.0, "39.1 dBuV/m QP at 10 m", "47 CFR 15.109(b)"},
                {"Radiated VHF-high (10 m)", "radiated", 88.0, 216.0, "43.5 dBuV/m QP at 10 m", "47 CFR 15.109(b)"},
                {"Radiated UHF (10 m)", "radiated", 216.0, 960.0, "46.4 dBuV/m QP at 10 m", "47 CFR 15.109(b)"},
                {"Radiated SHF (10 m)", "radiated", 960.0, 40000.0, "49.5 dBuV/m AVG at 10 m", "47 CFR 15.109(b)/15.33"},
            };
        case EmcProfile::Cispr32ClassB:
            return {
                {"Conducted AC mains low", "conducted", 0.15, 0.5, "66 to 56 dBuV QP / 56 to 46 dBuV AVG", "CISPR 32 Table A.10"},
                {"Conducted AC mains mid", "conducted", 0.5, 5.0, "56 dBuV QP / 46 dBuV AVG", "CISPR 32 Table A.10"},
                {"Conducted AC mains high", "conducted", 5.0, 30.0, "60 dBuV QP / 50 dBuV AVG", "CISPR 32 Table A.10"},
                {"Radiated VHF (10 m / 3 m)", "radiated", 30.0, 230.0, "30 dBuV/m at 10 m (40 dBuV/m at 3 m) QP", "CISPR 32 Table A.4"},
                {"Radiated UHF (10 m / 3 m)", "radiated", 230.0, 1000.0, "37 dBuV/m at 10 m (47 dBuV/m at 3 m) QP", "CISPR 32 Table A.4"},
                {"Radiated 1-3 GHz (3 m)", "radiated", 1000.0, 3000.0, "50 dBuV/m AVG / 70 dBuV/m PK at 3 m", "CISPR 32 Table A.5"},
                {"Radiated 3-6 GHz (3 m)", "radiated", 3000.0, 6000.0, "54 dBuV/m AVG / 74 dBuV/m PK at 3 m", "CISPR 32 Table A.5"},
            };
        case EmcProfile::Cispr32ClassA:
            return {
                {"Conducted AC mains low", "conducted", 0.15, 0.5, "79 dBuV QP / 66 dBuV AVG", "CISPR 32 Table A.9"},
                {"Conducted AC mains high", "conducted", 0.5, 30.0, "73 dBuV QP / 60 dBuV AVG", "CISPR 32 Table A.9"},
                {"Radiated VHF (10 m)", "radiated", 30.0, 230.0, "40 dBuV/m QP at 10 m", "CISPR 32 Table A.2"},
                {"Radiated UHF (10 m)", "radiated", 230.0, 1000.0, "47 dBuV/m QP at 10 m", "CISPR 32 Table A.2"},
                {"Radiated 1-3 GHz (3 m)", "radiated", 1000.0, 3000.0, "56 dBuV/m AVG / 76 dBuV/m PK at 3 m", "CISPR 32 Table A.3"},
                {"Radiated 3-6 GHz (3 m)", "radiated", 3000.0, 6000.0, "60 dBuV/m AVG / 80 dBuV/m PK at 3 m", "CISPR 32 Table A.3"},
            };
        case EmcProfile::Cispr25:
            return {
                {"Automotive LW conducted/ALSE", "conducted", 0.15, 0.3, "CISPR 25 Class 1-5 voltage/current limits", "CISPR 25 Section 6.3-6.4"},
                {"Automotive MW/AM broadcast", "conducted", 0.53, 1.8, "CISPR 25 Class 1-5 AM band limits", "CISPR 25 Section 6.3-6.4"},
                {"Automotive SW/HF conducted", "conducted", 1.8, 30.0, "CISPR 25 Class 1-5 HF limits", "CISPR 25 Section 6.3-6.4"},
                {"Automotive VHF/FM (1 m ALSE)", "radiated", 30.0, 108.0, "CISPR 25 Class 1-5 VHF/FM limits at 1 m", "CISPR 25 Section 6.5"},
                {"Automotive DAB/VHF-III (1 m ALSE)", "radiated", 108.0, 230.0, "CISPR 25 Class 1-5 VHF-III limits at 1 m", "CISPR 25 Section 6.5"},
                {"Automotive UHF/RKE (1 m ALSE)", "radiated", 230.0, 698.0, "CISPR 25 Class 1-5 UHF/RKE limits at 1 m", "CISPR 25 Section 6.5"},
                {"Automotive Cellular/GNSS/WLAN (1 m ALSE)", "radiated", 698.0, 2500.0, "CISPR 25 Class 1-5 mobile band limits at 1 m", "CISPR 25 Section 6.5"},
            };
    }
    return {};
}

const char* emc_rule_code_name(EmcRuleKind kind) {
    switch (kind) {
        case EmcRuleKind::ClockPlaneSplit: return "emc.clock-plane-split";
        case EmcRuleKind::ReturnPathDiscontinuity: return "emc.return-path-discontinuity";
        case EmcRuleKind::SwitchingLoopArea: return "emc.switching-loop-area";
        case EmcRuleKind::HarmonicBandExposure: return "emc.harmonic-band-exposure";
        case EmcRuleKind::EdgeRadiationPerimeter: return "emc.edge-radiation-perimeter";
        case EmcRuleKind::SlotAntennaResonance: return "emc.slot-antenna-resonance";
        case EmcRuleKind::IoEsdDistance: return "emc.io-esd-distance";
        case EmcRuleKind::CrosstalkCoupling: return "emc.crosstalk-coupling";
        case EmcRuleKind::ViaStubResonance: return "emc.via-stub-resonance";
        case EmcRuleKind::GroundJoinRisk: return "emc.ground-join-risk";
        case EmcRuleKind::ShellFloating: return "emc.shell_floating";
        case EmcRuleKind::ShellSingleTab: return "emc.shell_single_tab";
        case EmcRuleKind::ShellCapOvervoltage: return "emc.shell_rc_cap_overvoltage";
        case EmcRuleKind::EsdReturnCrossing: return "emc.esd_return_crosses_sensitive_ic";
        case EmcRuleKind::Unassessed: return "emc.unassessed";
    }
    return "emc.unassessed";
}

const char* emc_severity_text(EmcSeverity severity) {
    switch (severity) {
        case EmcSeverity::Critical: return "critical";
        case EmcSeverity::High: return "high";
        case EmcSeverity::Medium: return "medium";
        case EmcSeverity::Low: return "low";
        case EmcSeverity::Unassessed: return "unassessed";
    }
    return "unassessed";
}

namespace {

constexpr double kSpeedOfLightMmPerMhz = 299792.458;
constexpr double kEpsUm = 1e-6;
constexpr double kFallbackErLow = 1.0;
constexpr double kFallbackErHigh = 4.8;
constexpr double kFallbackErNominal = 4.2;

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string format_num(double v, int decimals = 3) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << v;
    std::string s = o.str();
    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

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
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string json_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(decimals) << v;
    return o.str();
}

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int decimals = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num((*v) * scale, decimals);
}

std::string html_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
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

void push_unique(std::vector<std::string>& vec, const std::string& val) {
    if (val.empty()) return;
    if (std::find(vec.begin(), vec.end(), val) == vec.end()) vec.push_back(val);
}

bool has_token(std::string_view lower_text, std::string_view tok) {
    std::size_t pos = 0;
    while ((pos = lower_text.find(tok, pos)) != std::string_view::npos) {
        const bool left_ok =
            pos == 0 || !std::isalnum(static_cast<unsigned char>(lower_text[pos - 1]));
        const std::size_t end = pos + tok.size();
        const bool right_ok =
            end == lower_text.size() || !std::isalnum(static_cast<unsigned char>(lower_text[end]));
        if (left_ok && right_ok) return true;
        ++pos;
    }
    return false;
}

bool is_reference_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty()) return false;
    return low == "gnd" || low == "agnd" || low == "dgnd" || low == "pgnd" || low == "vss" ||
           low == "0v" || low == "earth" || low == "chassis" || low == "shield" ||
           low.find("gnd") != std::string::npos || low.find("vss") != std::string::npos ||
           low.find("chassis") != std::string::npos || low.find("shield") != std::string::npos;
}

std::set<std::string> detect_ground_nets(const KiCadPcb& pcb, const std::vector<std::string>& explicit_refs) {
    std::set<std::string> refs(explicit_refs.begin(), explicit_refs.end());
    if (!refs.empty()) return refs;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        if (is_reference_net_name(z.net_name)) refs.insert(z.net_name);
    }
    for (const auto& n : pcb.nets) {
        if (is_reference_net_name(n.name)) refs.insert(n.name);
    }
    return refs;
}

bool is_clock_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty() || is_reference_net_name(low)) return false;
    static const char* kTokens[] = {
        "clk", "clock", "mclk", "sclk", "bclk", "pclk", "xclk", "rclk", "tclk",
        "refclk", "sysclk", "hclk", "osc", "xtal", "hse", "lse", "ck",
    };
    for (const char* t : kTokens) {
        if (has_token(low, t)) return true;
    }
    return low.find("clk") != std::string::npos || low.find("clock") != std::string::npos ||
           low.find("xtal") != std::string::npos;
}

bool is_switching_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty() || is_reference_net_name(low)) return false;
    static const char* kTokens[] = {"sw", "sw_node", "lx", "phase", "vsw", "buck_sw", "boost_sw", "pwm_sw"};
    for (const char* t : kTokens) {
        if (has_token(low, t)) return true;
    }
    return false;
}

bool is_fast_signal_name(std::string_view name) {
    if (is_clock_net_name(name) || is_switching_net_name(name)) return true;
    const std::string low = to_lower_ascii(name);
    static const char* kFastTokens[] = {
        "usb", "eth", "rgmii", "rmii", "mdio", "hdmi", "tmds", "pcie", "sata",
        "ddr", "dq", "dqs", "spi", "qspi", "sdio", "lvds", "mipi", "can", "serdes",
    };
    for (const char* t : kFastTokens) {
        if (has_token(low, t)) return true;
    }
    return false;
}

std::string ref_prefix(std::string_view ref) {
    std::string p;
    for (unsigned char c : ref) {
        if (std::isalpha(c)) p.push_back(static_cast<char>(std::toupper(c)));
        else break;
    }
    return p;
}

bool is_io_interface_text(std::string_view text, std::string& out_kind) {
    const std::string low = to_lower_ascii(text);
    struct Pattern {
        const char* sub;
        const char* kind;
    };
    static const Pattern kPatterns[] = {
        {"usb", "usb"},         {"type-c", "usb"},     {"usbc", "usb"},
        {"rj45", "ethernet"},   {"eth", "ethernet"},   {"lan", "ethernet"},
        {"mdi", "ethernet"},    {"hdmi", "hdmi"},      {"displayport", "displayport"},
        {"can", "can"},         {"rs485", "rs485"},    {"rs232", "rs232"},
        {"db9", "serial"},      {"db15", "video"},     {"db25", "parallel"},
        {"vga", "video"},       {"dvi", "video"},      {"sma", "rf"},
        {"bnc", "rf"},          {"xlr", "audio"},      {"audio", "audio"},
        {"sd_card", "sd"},      {"microsd", "sd"},     {"ext_io", "external_io"},
    };
    for (const auto& p : kPatterns) {
        if (low.find(p.sub) != std::string::npos) {
            out_kind = p.kind;
            return true;
        }
    }
    return false;
}

bool is_protection_or_filter_part(const KiCadFootprint& fp, std::string& out_role) {
    const std::string pref = ref_prefix(fp.reference);
    const std::string meta = to_lower_ascii(fp.reference + " " + fp.value + " " + fp.library_id);

    if (pref == "TVS" || pref == "ESD" || pref == "DZ" ||
        meta.find("tvs") != std::string::npos || meta.find("esd") != std::string::npos ||
        meta.find("usblc") != std::string::npos || meta.find("tpd") != std::string::npos ||
        meta.find("pesd") != std::string::npos || meta.find("prtr") != std::string::npos ||
        meta.find("smaj") != std::string::npos || meta.find("smbj") != std::string::npos ||
        meta.find("srv05") != std::string::npos || meta.find("sp05") != std::string::npos ||
        meta.find("nup") != std::string::npos || meta.find("pgb") != std::string::npos) {
        out_role = "tvs_esd";
        return true;
    }
    if (pref == "CMC" || pref == "FL" || pref == "CM" ||
        meta.find("cmc") != std::string::npos || meta.find("choke") != std::string::npos ||
        meta.find("dlw") != std::string::npos || meta.find("acm") != std::string::npos ||
        meta.find("cnsw") != std::string::npos || meta.find("common_mode") != std::string::npos ||
        meta.find("filter") != std::string::npos) {
        out_role = "common_mode_choke";
        return true;
    }
    if (pref == "FB" || meta.find("ferrite") != std::string::npos ||
        meta.find("bead") != std::string::npos || meta.find("blm") != std::string::npos ||
        meta.find("mpz") != std::string::npos || meta.find("mmz") != std::string::npos) {
        out_role = "ferrite_bead";
        return true;
    }
    return false;
}

std::vector<std::string> match_bands_for_frequency(const std::vector<EmcFrequencyBand>& bands,
                                                   double freq_mhz) {
    std::vector<std::string> matched;
    if (!std::isfinite(freq_mhz) || freq_mhz <= 0.0) return matched;
    for (const auto& b : bands) {
        if (freq_mhz >= b.min_mhz - 1e-9 && freq_mhz <= b.max_mhz + 1e-9) {
            matched.push_back(b.name + " (" + format_num(b.min_mhz, 2) + "-" + format_num(b.max_mhz, 2) + " MHz)");
        }
    }
    return matched;
}

std::vector<std::string> match_bands_for_range(const std::vector<EmcFrequencyBand>& bands,
                                               double lo_mhz,
                                               double hi_mhz) {
    std::vector<std::string> matched;
    if (!std::isfinite(lo_mhz) || !std::isfinite(hi_mhz) || hi_mhz <= 0.0 || hi_mhz < lo_mhz) {
        return matched;
    }
    for (const auto& b : bands) {
        if (hi_mhz >= b.min_mhz - 1e-9 && lo_mhz <= b.max_mhz + 1e-9) {
            matched.push_back(b.name + " (" + format_num(b.min_mhz, 2) + "-" + format_num(b.max_mhz, 2) + " MHz)");
        }
    }
    return matched;
}

std::string summarize_bands(const std::vector<std::string>& bands, EmcProfile profile) {
    if (bands.empty()) return "outside primary " + std::string(emc_profile_label(profile)) + " bands";
    if (bands.size() == 1) return bands.front();
    return bands.front() + " .. " + bands.back();
}

// Estimate stackup effective permittivity for wavelength checks, returning nullopt if stackup lacks er.
std::optional<double> stackup_effective_er(const KiCadStackup& stackup, bool* has_outer = nullptr) {
    if (has_outer) *has_outer = true;
    if (!stackup.has_stackup || stackup.dielectrics.empty()) return std::nullopt;
    double er_sum = 0.0;
    int count = 0;
    for (const auto& ly : stackup.dielectrics) {
        if (ly.epsilon_r && std::isfinite(*ly.epsilon_r) && *ly.epsilon_r > 1.0) {
            er_sum += *ly.epsilon_r;
            ++count;
        }
    }
    if (count == 0) return std::nullopt;
    const double er = er_sum / static_cast<double>(count);
    // Microstrip effective permittivity approximation (er + 1)/2 + (er - 1)/2 * 0.5 for outer screening.
    return 0.5 * (er + 1.0) + 0.25 * (er - 1.0);
}

std::optional<double> stackup_outer_height_mm(const KiCadStackup& stackup) {
    if (!stackup.has_stackup || stackup.copper_layers.size() < 2) return std::nullopt;
    const auto dies =
        stackup.dielectrics_between(stackup.copper_layers[0].canonical_name, stackup.copper_layers[1].canonical_name);
    if (dies.empty()) return std::nullopt;
    double h_um = 0.0;
    for (const auto* d : dies) {
        if (!d->thickness_um || !std::isfinite(*d->thickness_um) || *d->thickness_um <= 0.0) {
            return std::nullopt;
        }
        h_um += *d->thickness_um;
    }
    return h_um > kEpsUm ? std::optional<double>(h_um / 1000.0) : std::nullopt;
}

Vec2 closest_point_on_seg(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const double l2 = dot(ab, ab);
    if (l2 <= 1e-18) return a;
    const double t = std::clamp(dot(p - a, ab) / l2, 0.0, 1.0);
    return a + ab * t;
}

double point_to_seg_dist_um(Vec2 p, Vec2 a, Vec2 b) {
    return norm(p - closest_point_on_seg(p, a, b));
}

struct BoardEdgeLine {
    Vec2 a;
    Vec2 b;
};

std::vector<BoardEdgeLine> extract_edge_lines(const KiCadPcb& pcb) {
    std::vector<BoardEdgeLine> out;
    std::vector<Box> skipped;
    const auto edges = detail::board_edges(pcb, skipped, 0.5);
    for (const auto& e : edges) {
        if (!e.mid) {
            if (norm(e.b - e.a) > kEpsUm) out.push_back({e.a, e.b});
        } else {
            KiCadArc arc;
            arc.start_um = e.a;
            arc.mid_um = *e.mid;
            arc.end_um = e.b;
            const auto segs = arc.chords();
            for (const auto& s : segs) {
                if (norm(s.end_um - s.start_um) > kEpsUm) out.push_back({s.start_um, s.end_um});
            }
        }
    }
    return out;
}

double min_dist_to_board_edge_um(Vec2 p, const std::vector<BoardEdgeLine>& edges) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& e : edges) {
        best = std::min(best, point_to_seg_dist_um(p, e.a, e.b));
    }
    return best;
}

// Compute routed copper path length (mm) along `net_name` from `start_pos_um` to `target_pos_um`.
// Returns nullopt if no routed track/arc path connects them.
std::optional<double> shortest_copper_path_mm(const KiCadPcb& pcb,
                                              std::string_view net_name,
                                              Vec2 start_pos_um,
                                              Vec2 target_pos_um) {
    struct Node {
        Vec2 pos;
    };
    struct Edge {
        int to = -1;
        double len_um = 0.0;
    };
    std::vector<Node> nodes;
    std::vector<std::vector<Edge>> adj;

    constexpr double kSnapUm = 75.0;
    auto get_or_add = [&](Vec2 p) -> int {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            if (norm(nodes[i].pos - p) <= kSnapUm) return static_cast<int>(i);
        }
        nodes.push_back({p});
        adj.emplace_back();
        return static_cast<int>(nodes.size() - 1);
    };
    auto connect = [&](Vec2 a, Vec2 b, double len_um) {
        const int ia = get_or_add(a);
        const int ib = get_or_add(b);
        if (ia == ib) return;
        adj[static_cast<std::size_t>(ia)].push_back({ib, len_um});
        adj[static_cast<std::size_t>(ib)].push_back({ia, len_um});
    };

    const int start_id = get_or_add(start_pos_um);
    const int target_id = get_or_add(target_pos_um);
    if (start_id == target_id) return 0.0;

    for (const auto& seg : pcb.segments) {
        if (seg.net_name != net_name) continue;
        const double len = norm(seg.end_um - seg.start_um);
        connect(seg.start_um, seg.end_um, len);
    }
    for (const auto& arc : pcb.arcs) {
        if (arc.net_name != net_name) continue;
        connect(arc.start_um, arc.end_um, arc.length_um());
    }
    // Also connect pads/vias on this net that sit on an existing segment interior.
    std::vector<Vec2> via_pts;
    for (const auto& v : pcb.vias) {
        if (v.net_name == net_name) via_pts.push_back(v.position_um);
    }
    via_pts.push_back(start_pos_um);
    via_pts.push_back(target_pos_um);
    for (const auto& seg : pcb.segments) {
        if (seg.net_name != net_name) continue;
        const double tol = std::max(kSnapUm, 0.5 * seg.width_um + 50.0);
        for (const Vec2& pt : via_pts) {
            const Vec2 proj = closest_point_on_seg(pt, seg.start_um, seg.end_um);
            if (norm(pt - proj) <= tol) {
                connect(pt, seg.start_um, norm(pt - seg.start_um));
                connect(pt, seg.end_um, norm(pt - seg.end_um));
            }
        }
    }

    const std::size_t n = nodes.size();
    std::vector<double> dist(n, std::numeric_limits<double>::infinity());
    using QItem = std::pair<double, int>;
    std::priority_queue<QItem, std::vector<QItem>, std::greater<QItem>> pq;
    dist[static_cast<std::size_t>(start_id)] = 0.0;
    pq.push({0.0, start_id});
    while (!pq.empty()) {
        const auto [d, u] = pq.top();
        pq.pop();
        if (d > dist[static_cast<std::size_t>(u)] + 1e-9) continue;
        if (u == target_id) return d / 1000.0;
        for (const auto& e : adj[static_cast<std::size_t>(u)]) {
            const double nd = d + e.len_um;
            if (nd + 1e-9 < dist[static_cast<std::size_t>(e.to)]) {
                dist[static_cast<std::size_t>(e.to)] = nd;
                pq.push({nd, e.to});
            }
        }
    }
    return std::nullopt;
}

double nearest_ground_return_mm(const KiCadPcb& pcb,
                                const std::set<std::string>& ground_nets,
                                Vec2 pad_pos_um,
                                const std::vector<std::string>& pad_layers,
                                std::string_view pad_net) {
    // Check if a filled reference zone directly contacts the pad on one of its layers.
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        if (z.net_name != pad_net && !ground_nets.count(z.net_name)) continue;
        for (const auto& fp : z.filled_polygons) {
            if (!pad_layers.empty() &&
                std::find(pad_layers.begin(), pad_layers.end(), fp.layer) == pad_layers.end()) {
                continue;
            }
            if (fp.pts_um.size() >= 3 && point_in_polygon(pad_pos_um, fp.pts_um)) {
                return 0.0;
            }
        }
    }
    double best_um = std::numeric_limits<double>::infinity();
    for (const auto& v : pcb.vias) {
        if (v.net_name == pad_net || ground_nets.count(v.net_name)) {
            best_um = std::min(best_um, norm(v.position_um - pad_pos_um));
        }
    }
    // Also consider through-hole ground pads (e.g. chassis mounting holes) as local return points.
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "thru_hole") continue;
            if (pad.net_name == pad_net || ground_nets.count(pad.net_name)) {
                const double d = norm(pad.position_um - pad_pos_um);
                if (d > 1.0) best_um = std::min(best_um, d);
            }
        }
    }
    return std::isfinite(best_um) ? (best_um / 1000.0) : std::numeric_limits<double>::infinity();
}

int severity_rank(EmcSeverity s) {
    switch (s) {
        case EmcSeverity::Critical: return 0;
        case EmcSeverity::High: return 1;
        case EmcSeverity::Medium: return 2;
        case EmcSeverity::Low: return 3;
        case EmcSeverity::Unassessed: return 4;
    }
    return 4;
}

EmcUncertaintyBounds build_uncertainty_bounds(EmcProfile profile, bool has_stackup_er) {
    EmcUncertaintyBounds u;
    u.chamber_compliance_claim = false;
    u.method_label = "Pre-compliance PCB geometry and spectral-envelope screening (" +
                     std::string(emc_profile_label(profile)) + ")";
    u.field_estimate_uncertainty_db = "+/- 10 to 15 dB equivalent radiated/conducted risk margin";
    u.slot_frequency_uncertainty =
        has_stackup_er
            ? "Slot frequency estimated from board stackup permittivity (+/- 20% for fringing and loading)."
            : "Board stackup permittivity is absent; slot frequency and wavelength bounds span er = 1.0 to 4.8 (+/- 55%).";
    u.unmodeled_factors = {
        "Enclosure shielding effectiveness and seam apertures",
        "Attached cable harness length, termination, and common-mode impedance",
        "IC output driver source impedance, slew-rate variation, and load current waveform",
        "Component parasitic ESL/ESR, ferrite saturation, and chamber antenna factor calibration",
    };
    u.disclaimer =
        "This report is pre-compliance geometry screening only. It does not predict certified chamber "
        "field strength and never replaces accredited FCC Part 15, CISPR 32, or CISPR 25 chamber testing.";
    return u;
}

}  // namespace

// ---------------------------------------------------------------------------
// Strict JSON Configuration Parser (--emc-config)
// ---------------------------------------------------------------------------

EmcAuditOptions parse_emc_config_json(std::string_view text) {
    detail::JsonValue root;
    std::string err;
    detail::StrictJsonParser parser(text);
    if (!parser.parse(root, err)) {
        throw std::invalid_argument("Invalid EMC config JSON: " + err);
    }
    if (root.kind != detail::JsonValue::Kind::Object) {
        throw std::invalid_argument("EMC config JSON root must be an object");
    }

    EmcAuditOptions opt;
    for (const auto& [key, val] : root.obj_val) {
        if (key == "schema_version") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val != 1.0) {
                throw std::invalid_argument("EMC config schema_version must be 1");
            }
        } else if (key == "profile") {
            if (val.kind != detail::JsonValue::Kind::String) {
                throw std::invalid_argument("EMC config 'profile' must be a string");
            }
            const auto p = parse_emc_profile(val.str_val);
            if (!p) {
                throw std::invalid_argument("Unknown EMC profile '" + val.str_val +
                                            "' (expected fcc_part15_b, fcc_part15_a, cispr32_b, cispr32_a, or cispr25)");
            }
            opt.profile = *p;
        } else if (key == "max_switching_loop_area_mm2") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val <= 0.0) {
                throw std::invalid_argument("EMC config 'max_switching_loop_area_mm2' must be > 0");
            }
            opt.max_switching_loop_area_mm2 = val.num_val;
        } else if (key == "perimeter_margin_mm") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val <= 0.0) {
                throw std::invalid_argument("EMC config 'perimeter_margin_mm' must be > 0");
            }
            opt.perimeter_margin_mm = val.num_val;
        } else if (key == "io_protection_max_mm") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val <= 0.0) {
                throw std::invalid_argument("EMC config 'io_protection_max_mm' must be > 0");
            }
            opt.io_protection_max_mm = val.num_val;
        } else if (key == "io_return_max_mm") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val <= 0.0) {
                throw std::invalid_argument("EMC config 'io_return_max_mm' must be > 0");
            }
            opt.io_return_max_mm = val.num_val;
        } else if (key == "min_slot_length_mm") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val <= 0.0) {
                throw std::invalid_argument("EMC config 'min_slot_length_mm' must be > 0");
            }
            opt.min_slot_length_mm = val.num_val;
        } else if (key == "max_harmonics_per_source") {
            if (val.kind != detail::JsonValue::Kind::Number || val.num_val < 1.0 || val.num_val > 200.0 ||
                std::floor(val.num_val) != val.num_val) {
                throw std::invalid_argument("EMC config 'max_harmonics_per_source' must be an integer in 1..200");
            }
            opt.max_harmonics_per_source = static_cast<int>(val.num_val);
        } else if (key == "reference_nets") {
            if (val.kind != detail::JsonValue::Kind::Array) {
                throw std::invalid_argument("EMC config 'reference_nets' must be an array of strings");
            }
            for (const auto& item : val.arr_val) {
                if (item.kind != detail::JsonValue::Kind::String || item.str_val.empty()) {
                    throw std::invalid_argument("EMC config 'reference_nets' entries must be non-empty strings");
                }
                opt.reference_nets.push_back(item.str_val);
            }
        } else if (key == "signals") {
            if (val.kind != detail::JsonValue::Kind::Array) {
                throw std::invalid_argument("EMC config 'signals' must be an array");
            }
            for (const auto& item : val.arr_val) {
                if (item.kind != detail::JsonValue::Kind::Object) {
                    throw std::invalid_argument("EMC config 'signals' elements must be objects");
                }
                EmcSignalSpec sig;
                for (const auto& [sk, sv] : item.obj_val) {
                    if (sk == "net") {
                        if (sv.kind != detail::JsonValue::Kind::String || sv.str_val.empty()) {
                            throw std::invalid_argument("EMC signal 'net' must be a non-empty string");
                        }
                        sig.net = sv.str_val;
                    } else if (sk == "source_type") {
                        if (sv.kind != detail::JsonValue::Kind::String ||
                            (sv.str_val != "clock" && sv.str_val != "switching_regulator")) {
                            throw std::invalid_argument(
                                "EMC signal 'source_type' must be 'clock' or 'switching_regulator'");
                        }
                        sig.source_type = sv.str_val;
                    } else if (sk == "frequency_mhz") {
                        if (sv.kind == detail::JsonValue::Kind::Null) {
                            sig.frequency_mhz = std::nullopt;
                        } else if (sv.kind == detail::JsonValue::Kind::Number && sv.num_val > 0.0) {
                            sig.frequency_mhz = sv.num_val;
                        } else {
                            throw std::invalid_argument("EMC signal 'frequency_mhz' must be > 0 or null");
                        }
                    } else if (sk == "rise_time_ns") {
                        if (sv.kind == detail::JsonValue::Kind::Null) {
                            sig.rise_time_ns = std::nullopt;
                        } else if (sv.kind == detail::JsonValue::Kind::Number && sv.num_val > 0.0) {
                            sig.rise_time_ns = sv.num_val;
                        } else {
                            throw std::invalid_argument("EMC signal 'rise_time_ns' must be > 0 or null");
                        }
                    } else {
                        throw std::invalid_argument("Unknown EMC signal key '" + sk + "'");
                    }
                }
                if (sig.net.empty()) {
                    throw std::invalid_argument("EMC signal entry requires 'net'");
                }
                opt.signals.push_back(std::move(sig));
            }
        } else if (key == "shell_esd") {
            opt.shell_esd = detail::parse_shell_esd(val);
        } else if (key == "io_connectors") {
            if (val.kind != detail::JsonValue::Kind::Array) {
                throw std::invalid_argument("EMC config 'io_connectors' must be an array");
            }
            for (const auto& item : val.arr_val) {
                if (item.kind != detail::JsonValue::Kind::Object) {
                    throw std::invalid_argument("EMC config 'io_connectors' elements must be objects");
                }
                EmcIoConnectorSpec conn;
                for (const auto& [ck, cv] : item.obj_val) {
                    if (ck == "ref") {
                        if (cv.kind != detail::JsonValue::Kind::String || cv.str_val.empty()) {
                            throw std::invalid_argument("EMC io_connector 'ref' must be a non-empty string");
                        }
                        conn.ref = cv.str_val;
                    } else if (ck == "interface_type") {
                        if (cv.kind != detail::JsonValue::Kind::String) {
                            throw std::invalid_argument("EMC io_connector 'interface_type' must be a string");
                        }
                        conn.interface_type = cv.str_val;
                    } else if (ck == "signal_nets") {
                        if (cv.kind != detail::JsonValue::Kind::Array) {
                            throw std::invalid_argument("EMC io_connector 'signal_nets' must be an array");
                        }
                        for (const auto& s : cv.arr_val) {
                            if (s.kind != detail::JsonValue::Kind::String || s.str_val.empty()) {
                                throw std::invalid_argument("EMC io_connector 'signal_nets' entries must be strings");
                            }
                            conn.signal_nets.push_back(s.str_val);
                        }
                    } else if (ck == "protection_refs") {
                        if (cv.kind != detail::JsonValue::Kind::Array) {
                            throw std::invalid_argument("EMC io_connector 'protection_refs' must be an array");
                        }
                        for (const auto& s : cv.arr_val) {
                            if (s.kind != detail::JsonValue::Kind::String || s.str_val.empty()) {
                                throw std::invalid_argument("EMC io_connector 'protection_refs' entries must be strings");
                            }
                            conn.protection_refs.push_back(s.str_val);
                        }
                    } else if (ck == "max_protection_distance_mm") {
                        if (cv.kind != detail::JsonValue::Kind::Number || cv.num_val <= 0.0) {
                            throw std::invalid_argument("EMC io_connector 'max_protection_distance_mm' must be > 0");
                        }
                        conn.max_protection_distance_mm = cv.num_val;
                    } else {
                        throw std::invalid_argument("Unknown EMC io_connector key '" + ck + "'");
                    }
                }
                if (conn.ref.empty()) {
                    throw std::invalid_argument("EMC io_connector entry requires 'ref'");
                }
                opt.io_connectors.push_back(std::move(conn));
            }
        } else {
            throw std::invalid_argument("Unknown EMC config key '" + key + "'");
        }
    }
    return opt;
}

// ---------------------------------------------------------------------------
// Unified EMC Pre-Compliance Audit Engine
// ---------------------------------------------------------------------------

EmcAuditReport audit_emc(const KiCadPcb& pcb,
                         const KiCadDesignRules* rules,
                         const EmcAuditOptions& options,
                         const EmcAuditInputs* inputs) {
    EmcAuditReport report;
    report.schema_version = kEmcAuditSchemaVersion;
    report.read_only = true;
    report.profile = options.profile;
    report.chamber_compliance_claim = false;
    report.profile_bands = emc_profile_bands(options.profile);

    const std::optional<double> eff_er = stackup_effective_er(pcb.stackup);
    const std::optional<double> outer_h_mm = stackup_outer_height_mm(pcb.stackup);
    report.uncertainty_bounds = build_uncertainty_bounds(options.profile, eff_er.has_value());

    // Own fallback sub-audits when caller did not provide pre-computed results.
    std::optional<SiAuditReport> owned_si;
    std::optional<AntipadSliverAuditReport> owned_antipad;
    std::optional<CommutationLoopAuditReport> owned_comm;
    std::optional<ParallelRunReport> owned_parallel;
    std::optional<ViaStubReport> owned_stubs;
    std::optional<SignalBoundaryAuditReport> owned_bounds;
    std::optional<GroundJoinAuditReport> owned_ground;

    const SiAuditReport* si = inputs ? inputs->si : nullptr;
    if (si == nullptr || si->audited_net_count == 0) {
        SiAuditOptions si_opt;
        si_opt.audit_all_signal_nets_for_ref_and_return = true;
        si_opt.reference_nets = options.reference_nets;
        owned_si = audit_board_signal_integrity(pcb, rules, si_opt);
        if (si == nullptr || (!owned_si->reference_splits.empty() && si->reference_splits.empty())) {
            si = &(*owned_si);
        }
    }
    const AntipadSliverAuditReport* antipad = inputs ? inputs->antipad_sliver : nullptr;
    if (antipad == nullptr) {
        owned_antipad = audit_antipad_slots_and_etch_slivers(pcb, rules);
        antipad = &(*owned_antipad);
    }
    const CommutationLoopAuditReport* comm = inputs ? inputs->commutation_loops : nullptr;
    if (comm == nullptr) {
        owned_comm = audit_commutation_loops(pcb, rules, {}, antipad);
        comm = &(*owned_comm);
    }
    const ParallelRunReport* parallel = inputs ? inputs->parallel_runs : nullptr;
    if (parallel == nullptr) {
        owned_parallel = audit_parallel_runs(pcb, rules);
        parallel = &(*owned_parallel);
    }
    const ViaStubReport* stubs = inputs ? inputs->via_stubs : nullptr;
    if (stubs == nullptr) {
        owned_stubs = audit_via_stubs(pcb, rules);
        stubs = &(*owned_stubs);
    }
    const SignalBoundaryAuditReport* sbounds = inputs ? inputs->signal_boundaries : nullptr;
    if (sbounds == nullptr) {
        owned_bounds = audit_signal_boundaries(pcb, rules);
        sbounds = &(*owned_bounds);
    }
    const GroundJoinAuditReport* gjoins = inputs ? inputs->ground_joins : nullptr;
    if (gjoins == nullptr) {
        owned_ground = audit_ground_joins(pcb);
        gjoins = &(*owned_ground);
    }

    const std::set<std::string> ground_nets = detect_ground_nets(pcb, options.reference_nets);
    const std::vector<BoardEdgeLine> edge_lines = extract_edge_lines(pcb);

    // Map declared signals by net name and discover board clock/switching sources.
    std::map<std::string, EmcSignalSpec> signal_map;
    for (const auto& s : options.signals) {
        signal_map[s.net] = s;
    }
    std::set<std::string> routed_nets;
    for (const auto& seg : pcb.segments) {
        if (!seg.net_name.empty()) routed_nets.insert(seg.net_name);
    }
    for (const auto& arc : pcb.arcs) {
        if (!arc.net_name.empty()) routed_nets.insert(arc.net_name);
    }
    for (const auto& n : routed_nets) {
        if (signal_map.count(n)) continue;
        if (is_clock_net_name(n)) {
            EmcSignalSpec spec;
            spec.net = n;
            spec.source_type = "clock";
            signal_map[n] = std::move(spec);
        } else if (is_switching_net_name(n)) {
            EmcSignalSpec spec;
            spec.net = n;
            spec.source_type = "switching_regulator";
            signal_map[n] = std::move(spec);
        }
    }
    for (const auto& loop : comm->loops) {
        if (!loop.switch_net.empty() && !signal_map.count(loop.switch_net)) {
            EmcSignalSpec spec;
            spec.net = loop.switch_net;
            spec.source_type = "switching_regulator";
            signal_map[loop.switch_net] = std::move(spec);
        }
    }

    // Track which nets have layout radiator faults so harmonic exposure ranks higher when coupled to a radiator.
    std::set<std::string> radiator_nets;
    auto first_net_pos = [&](std::string_view net) -> std::optional<Vec2> {
        for (const auto& seg : pcb.segments) {
            if (seg.net_name == net) return (seg.start_um + seg.end_um) * 0.5;
        }
        for (const auto& arc : pcb.arcs) {
            if (arc.net_name == net) return arc.mid_um;
        }
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.net_name == net) return pad.position_um;
            }
        }
        return std::nullopt;
    };

    // -----------------------------------------------------------------------
    // A. Aggregate Item 140: Reference-plane splits & return-path vias
    // -----------------------------------------------------------------------
    for (const auto& sp : si->reference_splits) {
        const bool is_sig_source = signal_map.count(sp.net_name) > 0;
        const bool is_fast = is_sig_source || is_fast_signal_name(sp.net_name);
        if (!is_fast && sp.gap_length_um < 500.0) continue;

        EmcFinding f;
        f.kind = EmcRuleKind::ClockPlaneSplit;
        f.source_item = "item_140";
        f.category = "return_path";
        f.net_name = sp.net_name;
        f.layer = sp.signal_layer;
        f.pos_um = sp.start_um;
        f.end_um = sp.end_um;
        f.measured_value = sp.gap_length_um / 1000.0;
        f.threshold_value = 0.0;
        f.units = "mm";
        f.severity = is_sig_source ? EmcSeverity::Critical : (is_fast ? EmcSeverity::High : EmcSeverity::Medium);
        f.risk_score = is_sig_source ? 90.0 : (is_fast ? 78.0 : 58.0);
        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Return-path split screening (+/- 10 to 15 dB field uncertainty); actual loop radiation depends on "
            "slot length, signal harmonic amplitude, and enclosure coupling.";
        f.message = "Net '" + sp.net_name + "' on " + sp.signal_layer + " crosses a reference-plane split (" +
                    std::string(reference_split_kind_name(sp.kind)) + ") over " +
                    format_num(sp.gap_length_um / 1000.0, 3) + " mm on " + sp.reference_layer + ".";
        f.remediation = "Route '" + sp.net_name + "' over an unbroken reference plane or bridge the split.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_140_count;
        radiator_nets.insert(sp.net_name);
    }

    for (const auto& rv : si->return_via_findings) {
        const bool is_sig_source = signal_map.count(rv.net_name) > 0;
        EmcFinding f;
        f.kind = EmcRuleKind::ReturnPathDiscontinuity;
        f.source_item = "item_140";
        f.category = "return_path";
        f.net_name = rv.net_name;
        f.layer = rv.from_layer + "->" + rv.to_layer;
        f.pos_um = rv.via_pos_um;
        if (rv.nearest_return_via_um) f.measured_value = (*rv.nearest_return_via_um) / 1000.0;
        f.threshold_value = rv.max_allowed_um / 1000.0;
        f.units = "mm";
        f.severity = is_sig_source ? EmcSeverity::High : EmcSeverity::Medium;
        f.risk_score = is_sig_source ? 74.0 : 56.0;
        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Layer-transition return-via screening (+/- 10 to 15 dB); actual cavity excitation depends on plane "
            "spacing and decoupling impedance.";
        f.message = "Signal transition on net '" + rv.net_name + "' (" + rv.from_layer + " to " + rv.to_layer +
                    ") lacks a nearby reference return via within " + format_num(rv.max_allowed_um / 1000.0, 2) +
                    " mm.";
        f.remediation = "Place a reference return via beside the signal via on '" + rv.net_name + "'.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_140_count;
        radiator_nets.insert(rv.net_name);
    }

    // -----------------------------------------------------------------------
    // B. Aggregate Item 191 + New Check: Plane-Slot Antenna Resonance
    // -----------------------------------------------------------------------
    for (const auto& slot : antipad->merged_plane_antipad_slots) {
        const double slot_len_mm = slot.slot_length_um / 1000.0;
        const bool has_fast_crossing = std::any_of(
            slot.crossed_traces.begin(), slot.crossed_traces.end(), [&](const CrossedSignalTrace& ct) {
                return ct.classification == "clock_high_speed" || ct.classification == "diff_pair" ||
                       ct.classification == "switching_loop" || signal_map.count(ct.net_name) > 0;
            });

        // Slot antenna half-wave resonance: f_res = c / (2 * L_slot * sqrt(er_eff)).
        const double er_use = eff_er.value_or(kFallbackErNominal);
        const double f_res_mhz =
            slot_len_mm > 1e-6 ? (kSpeedOfLightMmPerMhz / (2.0 * slot_len_mm * std::sqrt(er_use))) : 0.0;
        const double f_res_lo_mhz =
            slot_len_mm > 1e-6 ? (kSpeedOfLightMmPerMhz / (2.0 * slot_len_mm * std::sqrt(kFallbackErHigh))) : 0.0;
        const double f_res_hi_mhz =
            slot_len_mm > 1e-6 ? (kSpeedOfLightMmPerMhz / (2.0 * slot_len_mm * std::sqrt(kFallbackErLow))) : 0.0;

        if (slot_len_mm >= options.min_slot_length_mm || !slot.crossed_traces.empty()) {
            EmcFinding sf;
            sf.kind = EmcRuleKind::SlotAntennaResonance;
            sf.source_item = "item_191";
            sf.category = "slot_antenna";
            sf.net_name = slot.crossed_nets.empty() ? slot.reference_net : slot.crossed_nets.front();
            sf.layer = slot.reference_layer;
            sf.pos_um = slot.start_um;
            sf.end_um = slot.end_um;
            sf.measured_value = slot_len_mm;
            sf.threshold_value = options.min_slot_length_mm;
            sf.units = "mm";
            sf.affected_bands = eff_er ? match_bands_for_frequency(report.profile_bands, f_res_mhz)
                                       : match_bands_for_range(report.profile_bands, f_res_lo_mhz, f_res_hi_mhz);
            if (sf.affected_bands.empty()) {
                sf.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
            }
            sf.emission_risk_band = summarize_bands(sf.affected_bands, options.profile);
            sf.severity = has_fast_crossing ? EmcSeverity::High : EmcSeverity::Medium;
            sf.risk_score = has_fast_crossing ? 82.0 : 64.0;
            sf.uncertainty_note =
                eff_er ? ("Half-wave slot resonance estimated at " + format_num(f_res_mhz, 1) +
                          " MHz using stackup er_eff = " + format_num(*eff_er, 2) +
                          " (+/- 20% for slot width and loading).")
                       : ("Stackup permittivity is absent; slot resonance spans " + format_num(f_res_lo_mhz, 1) +
                          " to " + format_num(f_res_hi_mhz, 1) + " MHz (er = 1.0 to 4.8).");
            sf.message = "Merged plane antipad slot of length " + format_num(slot_len_mm, 2) + " mm in " +
                         slot.reference_layer + " (" + slot.reference_net + ") forms a slot-antenna radiator " +
                         "(estimated half-wave resonance " + format_num(f_res_mhz, 1) + " MHz).";
            sf.remediation = "Increase via pitch to restore plane web copper and keep fast signals clear of the slot.";
            report.findings.push_back(std::move(sf));
            ++report.aggregated_item_191_count;
            for (const auto& cn : slot.crossed_nets) radiator_nets.insert(cn);
        }
    }

    // Also evaluate large reference plane splits (Item 140) as potential slot antennas.
    for (const auto& sp : si->reference_splits) {
        const double gap_mm = sp.gap_length_um / 1000.0;
        if (gap_mm < options.min_slot_length_mm) continue;
        const double er_use = eff_er.value_or(kFallbackErNominal);
        const double f_res_mhz = kSpeedOfLightMmPerMhz / (2.0 * gap_mm * std::sqrt(er_use));
        const double f_res_lo_mhz = kSpeedOfLightMmPerMhz / (2.0 * gap_mm * std::sqrt(kFallbackErHigh));
        const double f_res_hi_mhz = kSpeedOfLightMmPerMhz / (2.0 * gap_mm * std::sqrt(kFallbackErLow));
        const bool in_band = eff_er ? !match_bands_for_frequency(report.profile_bands, f_res_mhz).empty()
                                    : !match_bands_for_range(report.profile_bands, f_res_lo_mhz, f_res_hi_mhz).empty();
        if (!in_band && signal_map.count(sp.net_name) == 0) continue;

        EmcFinding sf;
        sf.kind = EmcRuleKind::SlotAntennaResonance;
        sf.source_item = "item_406";
        sf.category = "slot_antenna";
        sf.net_name = sp.net_name;
        sf.layer = sp.reference_layer;
        sf.pos_um = sp.start_um;
        sf.end_um = sp.end_um;
        sf.measured_value = gap_mm;
        sf.threshold_value = options.min_slot_length_mm;
        sf.units = "mm";
        sf.affected_bands = eff_er ? match_bands_for_frequency(report.profile_bands, f_res_mhz)
                                   : match_bands_for_range(report.profile_bands, f_res_lo_mhz, f_res_hi_mhz);
        if (sf.affected_bands.empty()) {
            sf.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
        }
        sf.emission_risk_band = summarize_bands(sf.affected_bands, options.profile);
        sf.severity = in_band ? EmcSeverity::High : EmcSeverity::Medium;
        sf.risk_score = in_band ? 80.0 : 62.0;
        sf.uncertainty_note =
            eff_er ? ("Slot-antenna half-wave resonance estimated at " + format_num(f_res_mhz, 1) +
                      " MHz from crossing span (er_eff = " + format_num(*eff_er, 2) + ", +/- 20%).")
                   : ("Stackup permittivity is absent; slot resonance spans " + format_num(f_res_lo_mhz, 1) +
                      " to " + format_num(f_res_hi_mhz, 1) + " MHz (er = 1.0 to 4.8).");
        sf.message = "Plane split span of " + format_num(gap_mm, 2) + " mm under '" + sp.net_name +
                     "' acts as a slot radiator (half-wave resonance estimate " + format_num(f_res_mhz, 1) + " MHz).";
        sf.remediation = "Eliminate the plane split under '" + sp.net_name + "' or add stitching bridges.";
        report.findings.push_back(std::move(sf));
        radiator_nets.insert(sp.net_name);
    }

    // -----------------------------------------------------------------------
    // C. Aggregate Items 193 & 196: Gate-Drive and Switching Commutation Loops
    // -----------------------------------------------------------------------
    for (const auto& gl : si->gate_loop_hazards) {
        EmcFinding f;
        f.kind = EmcRuleKind::SwitchingLoopArea;
        f.source_item = "item_193";
        f.category = "switching_loop";
        f.net_name = !gl.drive_net.empty() ? gl.drive_net : gl.gate_net;
        f.reference = gl.loop_name;
        f.layer = gl.drive_layers.empty() ? "" : gl.drive_layers.front();
        f.pos_um = gl.pos_um;
        if (gl.loop_area_mm2 > 0.0) {
            f.measured_value = gl.loop_area_mm2;
            f.threshold_value = gl.max_allowed_loop_area_mm2 > 0.0 ? gl.max_allowed_loop_area_mm2
                                                                   : options.max_switching_loop_area_mm2;
            f.units = "mm2";
        }
        f.severity = EmcSeverity::High;
        f.risk_score = 78.0;
        f.affected_bands = match_bands_for_range(report.profile_bands, 0.15, 300.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Gate-drive loop geometry screening only (+/- 10 to 15 dB equivalent field uncertainty); excludes "
            "MOSFET gate charge and package inductance.";
        f.message = "Gate-drive loop '" + gl.loop_name + "' (" + f.net_name + ") failed geometry checks: " + gl.reason;
        f.remediation = "Tighten the gate-drive and return path to reduce loop area and separation.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_193_count;
        if (!f.net_name.empty()) radiator_nets.insert(f.net_name);
    }

    for (const auto& loop : comm->loops) {
        if (!loop.geometry_ok) continue;
        const bool area_high = loop.planar_loop_area_mm2 > options.max_switching_loop_area_mm2;
        const bool has_slots = !loop.slot_crossings.empty();
        const bool high_vertical_flux = loop.pulsed_forward_via_count > 0 && loop.vertical_loop_flux_area_mm2 > 2.0;
        if (!area_high && !has_slots && !high_vertical_flux) continue;

        EmcFinding f;
        f.kind = EmcRuleKind::SwitchingLoopArea;
        f.source_item = "item_196";
        f.category = "switching_loop";
        f.net_name = !loop.switch_net.empty() ? loop.switch_net : loop.supply_net;
        f.reference = loop.name;
        f.layer = loop.forward_layer;
        if (!loop.copper_segments.empty()) {
            double sx = 0.0, sy = 0.0;
            for (const auto& seg : loop.copper_segments) {
                sx += 0.5 * (seg.start_mm.x + seg.end_mm.x);
                sy += 0.5 * (seg.start_mm.y + seg.end_mm.y);
            }
            const double inv = 1.0 / static_cast<double>(loop.copper_segments.size());
            f.pos_um = Vec2{sx * inv * 1000.0, sy * inv * 1000.0};
        }
        f.measured_value = loop.planar_loop_area_mm2;
        f.threshold_value = options.max_switching_loop_area_mm2;
        f.units = "mm2";
        const double area_ratio = loop.planar_loop_area_mm2 / std::max(1.0, options.max_switching_loop_area_mm2);
        const bool is_critical = area_ratio >= 2.0 || has_slots;
        f.severity = is_critical ? EmcSeverity::Critical : EmcSeverity::High;
        f.risk_score = std::min(96.0, 74.0 + (is_critical ? 12.0 : 4.0) + std::min(10.0, area_ratio * 2.5));
        f.affected_bands = match_bands_for_range(report.profile_bands, 0.15, 300.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Loop area geometry screening only (per item 307, no partial-inductance or dV/dt overshoot value is "
            "claimed); radiated magnetic-loop field scales proportionally with area (+/- 10 to 15 dB).";
        f.message = "Switching commutation loop '" + loop.name + "' (" + loop.input_cap_ref + "/" +
                    loop.high_switch_ref + "/" + loop.low_switch_ref + ") has planar loop area " +
                    format_num(loop.planar_loop_area_mm2, 2) + " mm^2 (limit " +
                    format_num(options.max_switching_loop_area_mm2, 2) + " mm^2)" +
                    (has_slots ? " and crosses a reference-plane slot" : "") + ".";
        f.remediation = "Move ceramic input capacitor '" + loop.input_cap_ref +
                        "' next to the switching stage and close the return loop on an unbroken plane.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_196_count;
        if (!loop.switch_net.empty()) radiator_nets.insert(loop.switch_net);
        if (!loop.supply_net.empty()) radiator_nets.insert(loop.supply_net);
    }

    // -----------------------------------------------------------------------
    // D. Aggregate Item 338: Parallel-Run Crosstalk Coupling
    // -----------------------------------------------------------------------
    for (const auto& pf : parallel->findings) {
        if (pf.kind == ParallelRunFindingKind::Unassessed) continue;
        EmcFinding f;
        f.kind = EmcRuleKind::CrosstalkCoupling;
        f.source_item = "item_338";
        f.category = "crosstalk";
        f.net_name = pf.net_a;
        f.reference = pf.net_b;
        f.layer = pf.same_layer ? pf.layer_a : (pf.layer_a + "/" + pf.layer_b);
        f.pos_um = pf.pos_um;
        f.end_um = pf.end_um;
        f.measured_value = pf.measured_value;
        f.threshold_value = pf.limit_value;
        f.units = pf.units;
        const bool involves_source = signal_map.count(pf.net_a) > 0 || signal_map.count(pf.net_b) > 0;
        f.severity = involves_source ? EmcSeverity::High : EmcSeverity::Medium;
        f.risk_score = involves_source ? 70.0 : 54.0;
        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Parallel-run and 2D quasi-TEM coupling screening (+/- 10 to 15 dB); does not model cable termination "
            "or receiver nonlinearities.";
        f.message = "Parallel run between '" + pf.net_a + "' and '" + pf.net_b + "' exceeds limit: " + pf.message;
        f.remediation = "Increase spacing between '" + pf.net_a + "' and '" + pf.net_b +
                        "' or route on layers separated by a reference plane.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_338_count;
    }

    // -----------------------------------------------------------------------
    // E. Aggregate Item 340: Via Stub Quarter-Wave Resonance
    // -----------------------------------------------------------------------
    for (const auto& st : stubs->exceeded) {
        EmcFinding f;
        f.kind = EmcRuleKind::ViaStubResonance;
        f.source_item = "item_340";
        f.category = "via_stub";
        f.net_name = st.net;
        f.layer = st.contact_layer + "->" + st.end_layer;
        if (st.via_index < pcb.vias.size()) f.pos_um = pcb.vias[st.via_index].position_um;
        f.measured_value = st.length_um / 1000.0;
        if (st.limit_um) f.threshold_value = (*st.limit_um) / 1000.0;
        f.units = "mm";
        f.severity = EmcSeverity::Medium;
        f.risk_score = 52.0;
        if (st.quarter_wave_ghz) {
            f.affected_bands = match_bands_for_frequency(report.profile_bands, (*st.quarter_wave_ghz) * 1000.0);
        }
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Quarter-wave via-stub resonance estimate uses physical stackup height (+/- 15% for via capacitance).";
        f.message = "Via stub on net '" + st.net + "' (" + format_num(st.length_um / 1000.0, 3) +
                    " mm) exceeds its limit" +
                    (st.quarter_wave_ghz ? (" (quarter-wave resonance " + format_num(*st.quarter_wave_ghz, 2) + " GHz)")
                                         : "") +
                    ".";
        f.remediation = "Backdrill the unused via stub or transition to a layer near the far side of the board.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_340_count;
    }

    // -----------------------------------------------------------------------
    // F. Aggregate Item 344: Separate Ground Net Joins
    // -----------------------------------------------------------------------
    for (const auto& var : gjoins->variants) {
        for (const auto& gj : var.findings) {
            if (gj.kind == GroundJoinFindingKind::Unassessed) continue;
            EmcFinding f;
            f.kind = EmcRuleKind::GroundJoinRisk;
            f.source_item = "item_344";
            f.category = "ground_return";
            f.net_name = gj.net_a + "/" + gj.net_b;
            f.reference = gj.ref;
            f.layer = gj.layer;
            f.pos_um = gj.position_um;
            f.severity = EmcSeverity::High;
            f.risk_score = gj.kind == GroundJoinFindingKind::MissingJoin ? 84.0 : 72.0;
            f.affected_bands = match_bands_for_range(report.profile_bands, 0.15, 1000.0);
            f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
            f.uncertainty_note =
                "Ground-partition return screening (+/- 10 to 15 dB); common-mode voltage across split grounds "
                "drives attached cable radiation.";
            f.message = "Ground join defect between '" + gj.net_a + "' and '" + gj.net_b + "': " + gj.reason;
            f.remediation = "Restore the single controlled star join between separate ground domains.";
            report.findings.push_back(std::move(f));
            ++report.aggregated_item_344_count;
        }
    }

    // -----------------------------------------------------------------------
    // G. New Check 1: Board-Edge Perimeter Radiation & Edge Stitching Vias (<= lambda / 20)
    //    + Aggregation of Item 341
    // -----------------------------------------------------------------------
    const double eff_margin_mm =
        outer_h_mm ? std::max(options.perimeter_margin_mm, 3.0 * (*outer_h_mm)) : options.perimeter_margin_mm;
    const double eff_margin_um = eff_margin_mm * 1000.0;

    // Collect perimeter ground stitching vias near Edge.Cuts.
    std::vector<Vec2> perimeter_gnd_vias;
    if (!edge_lines.empty()) {
        for (const auto& v : pcb.vias) {
            if (!ground_nets.count(v.net_name)) continue;
            if (min_dist_to_board_edge_um(v.position_um, edge_lines) <= eff_margin_um + 2500.0) {
                perimeter_gnd_vias.push_back(v.position_um);
            }
        }
        // Through-hole ground mounting holes near perimeter also act as stitching posts.
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.pad_type != "thru_hole" || !ground_nets.count(pad.net_name)) continue;
                if (min_dist_to_board_edge_um(pad.position_um, edge_lines) <= eff_margin_um + 2500.0) {
                    perimeter_gnd_vias.push_back(pad.position_um);
                }
            }
        }
    }

    std::set<std::string> perimeter_shielded_nets;
    std::set<std::string> perimeter_flagged_nets;

    if (!edge_lines.empty()) {
        // Check every clock / switching / fast signal net routed along the board perimeter.
        std::set<std::string> candidate_fast_nets;
        for (const auto& [net, spec] : signal_map) candidate_fast_nets.insert(net);
        for (const auto& net : routed_nets) {
            if (is_fast_signal_name(net)) candidate_fast_nets.insert(net);
        }

        for (const auto& net : candidate_fast_nets) {
            // Compute required lambda / 20 stitching pitch when f_knee is available.
            std::optional<double> f_knee_mhz;
            std::optional<double> lambda20_mm;
            auto sit = signal_map.find(net);
            if (sit != signal_map.end() && sit->second.rise_time_ns && *sit->second.rise_time_ns > 0.0) {
                f_knee_mhz = 500.0 / (*sit->second.rise_time_ns);
                const double er_use = eff_er.value_or(kFallbackErNominal);
                const double lambda_mm = kSpeedOfLightMmPerMhz / ((*f_knee_mhz) * std::sqrt(er_use));
                lambda20_mm = lambda_mm / 20.0;
            }
            const double stitch_limit_mm = lambda20_mm.value_or(5.0);
            const double stitch_limit_um = stitch_limit_mm * 1000.0;

            double total_perim_mm = 0.0;
            double worst_gap_mm = 0.0;
            bool any_unshielded_seg = false;
            Vec2 worst_pos_um{};
            Vec2 worst_end_um{};
            std::string worst_layer;

            for (const auto& seg : pcb.segments) {
                if (seg.net_name != net) continue;
                const double len_um = norm(seg.end_um - seg.start_um);
                if (len_um < 500.0) continue;
                const Vec2 mid = (seg.start_um + seg.end_um) * 0.5;
                const double d_mid = min_dist_to_board_edge_um(mid, edge_lines);
                const double d_a = min_dist_to_board_edge_um(seg.start_um, edge_lines);
                const double d_b = min_dist_to_board_edge_um(seg.end_um, edge_lines);
                if (std::min({d_mid, d_a, d_b}) > eff_margin_um) continue;

                // Measure fraction of segment within perimeter margin.
                const int steps = std::max(4, static_cast<int>(std::ceil(len_um / 500.0)));
                std::vector<double> near_ts;
                for (int k = 0; k <= steps; ++k) {
                    const double t = static_cast<double>(k) / static_cast<double>(steps);
                    const Vec2 p = seg.start_um + (seg.end_um - seg.start_um) * t;
                    if (min_dist_to_board_edge_um(p, edge_lines) <= eff_margin_um) {
                        near_ts.push_back(t);
                    }
                }
                if (near_ts.size() < 2) continue;
                const double run_len_um = (near_ts.back() - near_ts.front()) * len_um;
                if (run_len_um < 1000.0) continue;
                total_perim_mm += run_len_um / 1000.0;

                const Vec2 run_a = seg.start_um + (seg.end_um - seg.start_um) * near_ts.front();
                const Vec2 run_b = seg.start_um + (seg.end_um - seg.start_um) * near_ts.back();
                const Vec2 dir = (run_b - run_a) * (1.0 / run_len_um);

                // Project nearby perimeter ground vias onto [0, run_len_um].
                const double perp_band_um = std::max(eff_margin_um + 2000.0, 4000.0);
                std::vector<double> proj_um;
                for (const Vec2& vp : perimeter_gnd_vias) {
                    const Vec2 rel = vp - run_a;
                    const double along = dot(rel, dir);
                    const double perp = std::abs(cross(dir, rel));
                    if (perp <= perp_band_um && along >= -stitch_limit_um && along <= run_len_um + stitch_limit_um) {
                        proj_um.push_back(along);
                    }
                }
                std::sort(proj_um.begin(), proj_um.end());

                double seg_max_gap_mm = 0.0;
                if (proj_um.empty()) {
                    seg_max_gap_mm = std::max(run_len_um / 1000.0, stitch_limit_mm + 1.0);
                    any_unshielded_seg = true;
                } else {
                    // Check uncovered ends and consecutive gaps between stitching vias.
                    if (proj_um.front() > 0.5 * stitch_limit_um) {
                        seg_max_gap_mm = std::max(seg_max_gap_mm, (2.0 * proj_um.front()) / 1000.0);
                    }
                    if (run_len_um - proj_um.back() > 0.5 * stitch_limit_um) {
                        seg_max_gap_mm = std::max(seg_max_gap_mm, (2.0 * (run_len_um - proj_um.back())) / 1000.0);
                    }
                    for (std::size_t i = 1; i < proj_um.size(); ++i) {
                        seg_max_gap_mm = std::max(seg_max_gap_mm, (proj_um[i] - proj_um[i - 1]) / 1000.0);
                    }
                    if (seg_max_gap_mm > stitch_limit_mm + 1e-6) {
                        any_unshielded_seg = true;
                    }
                }

                if (seg_max_gap_mm > worst_gap_mm) {
                    worst_gap_mm = seg_max_gap_mm;
                    worst_pos_um = run_a;
                    worst_end_um = run_b;
                    worst_layer = seg.layer;
                }
            }

            if (total_perim_mm >= 1.0) {
                if (any_unshielded_seg) {
                    EmcFinding f;
                    f.kind = EmcRuleKind::EdgeRadiationPerimeter;
                    f.source_item = "item_406";
                    f.category = "edge_radiation";
                    f.net_name = net;
                    f.layer = worst_layer;
                    f.pos_um = worst_pos_um;
                    f.end_um = worst_end_um;
                    f.measured_value = worst_gap_mm;
                    f.threshold_value = stitch_limit_mm;
                    f.units = "mm";
                    const bool is_clock_or_sw = signal_map.count(net) > 0;
                    f.severity = is_clock_or_sw ? EmcSeverity::Critical : EmcSeverity::High;
                    f.risk_score = is_clock_or_sw ? 88.0 : 76.0;
                    if (f_knee_mhz) {
                        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, *f_knee_mhz);
                    }
                    if (f.affected_bands.empty()) {
                        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
                    }
                    f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
                    f.uncertainty_note =
                        lambda20_mm
                            ? ("Perimeter edge-stitching limit lambda/20 = " + format_num(*lambda20_mm, 2) +
                               " mm at f_knee = " + format_num(*f_knee_mhz, 1) +
                               " MHz (+/- 10 to 15 dB radiated uncertainty).")
                            : ("Frequency or rise time is missing; unshielded perimeter run flagged against "
                               "5.0 mm geometry screen, and lambda/20 pitch is reported as unassessed.");
                    f.message = "High-speed net '" + net + "' runs " + format_num(total_perim_mm, 2) +
                                " mm within " + format_num(eff_margin_mm, 2) +
                                " mm of Edge.Cuts without ground edge stitching vias at <= " +
                                format_num(stitch_limit_mm, 2) + " mm pitch (measured gap " +
                                format_num(worst_gap_mm, 2) + " mm).";
                    f.remediation = "Move '" + net + "' inward from the board edge or place perimeter ground "
                                    "stitching vias at <= " + format_num(stitch_limit_mm, 2) + " mm spacing.";
                    report.findings.push_back(std::move(f));
                    perimeter_flagged_nets.insert(net);
                    radiator_nets.insert(net);
                } else {
                    perimeter_shielded_nets.insert(net);
                }
            }
        }
    }

    // Aggregate Item 341 edge findings not already covered or mitigated by perimeter stitching vias.
    for (const auto& ef : sbounds->edge_findings) {
        if (ef.kind == SignalEdgeKind::BoardEdge) {
            if (perimeter_flagged_nets.count(ef.net_name) || perimeter_shielded_nets.count(ef.net_name)) {
                continue;
            }
        }
        EmcFinding f;
        f.kind = EmcRuleKind::EdgeRadiationPerimeter;
        f.source_item = "item_341";
        f.category = "edge_radiation";
        f.net_name = ef.net_name;
        f.layer = ef.signal_layer;
        f.pos_um = ef.worst_pos_um;
        f.end_um = ef.worst_edge_pos_um;
        f.measured_value = ef.min_distance_h;
        f.threshold_value = ef.limit_h;
        f.units = "H";
        f.severity = EmcSeverity::High;
        f.risk_score = ef.kind == SignalEdgeKind::BoardEdge ? 78.0 : 72.0;
        f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
        f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
        f.uncertainty_note =
            "Fringing-field edge proximity screening in multiples of dielectric height H (+/- 10 to 15 dB).";
        f.message = ef.reason;
        f.remediation = "Increase separation from the reference-plane or board edge to at least " +
                        format_num(ef.limit_h, 1) + " H.";
        report.findings.push_back(std::move(f));
        ++report.aggregated_item_341_count;
        radiator_nets.insert(ef.net_name);
    }

    // -----------------------------------------------------------------------
    // H. New Check 2: External I/O Connector Filtering & ESD Protection Proximity
    // -----------------------------------------------------------------------
    std::map<std::string, const KiCadFootprint*> fp_by_ref;
    for (const auto& fp : pcb.footprints) {
        if (!fp.reference.empty()) fp_by_ref[fp.reference] = &fp;
    }

    // Map net -> footprints connected to it.
    std::map<std::string, std::vector<const KiCadFootprint*>> net_footprints;
    for (const auto& fp : pcb.footprints) {
        std::set<std::string> seen;
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty() && seen.insert(pad.net_name).second) {
                net_footprints[pad.net_name].push_back(&fp);
            }
        }
    }

    // Combine explicit io_connectors with auto-detected external I/O connectors.
    std::vector<EmcIoConnectorSpec> io_targets = options.io_connectors;
    std::set<std::string> declared_io_refs;
    for (const auto& c : io_targets) declared_io_refs.insert(c.ref);

    for (const auto& fp : pcb.footprints) {
        if (fp.reference.empty() || declared_io_refs.count(fp.reference)) continue;
        const std::string pref = ref_prefix(fp.reference);
        if (pref != "J" && pref != "CON" && pref != "CN" && pref != "P" && pref != "X") continue;

        std::string iface_kind;
        bool matched_io = is_io_interface_text(fp.value + " " + fp.library_id, iface_kind);
        std::vector<std::string> io_nets;
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || ground_nets.count(pad.net_name)) continue;
            std::string net_iface;
            if (is_io_interface_text(pad.net_name, net_iface)) {
                matched_io = true;
                if (iface_kind.empty()) iface_kind = net_iface;
                push_unique(io_nets, pad.net_name);
            }
        }
        if (!matched_io) continue;
        if (io_nets.empty()) {
            for (const auto& pad : fp.pads) {
                if (!pad.net_name.empty() && !ground_nets.count(pad.net_name)) {
                    push_unique(io_nets, pad.net_name);
                }
            }
        }
        // A shell can be the only connected pin on an external connector.
        if (io_nets.empty() && !options.shell_esd) continue;

        EmcIoConnectorSpec auto_spec;
        auto_spec.ref = fp.reference;
        auto_spec.interface_type = iface_kind.empty() ? "external_io" : iface_kind;
        auto_spec.signal_nets = std::move(io_nets);
        io_targets.push_back(std::move(auto_spec));
    }

    if (options.shell_esd) detail::audit_shell_esd(pcb, *options.shell_esd, io_targets, report);

    for (const auto& conn : io_targets) {
        const auto fp_it = fp_by_ref.find(conn.ref);
        if (fp_it == fp_by_ref.end()) continue;
        const KiCadFootprint* cfp = fp_it->second;
        const double max_dist_mm = conn.max_protection_distance_mm.value_or(options.io_protection_max_mm);

        std::vector<std::string> nets = conn.signal_nets;
        if (nets.empty()) {
            for (const auto& pad : cfp->pads) {
                if (!pad.net_name.empty() && !ground_nets.count(pad.net_name)) {
                    push_unique(nets, pad.net_name);
                }
            }
        }

        const std::set<std::string> explicit_prot(conn.protection_refs.begin(), conn.protection_refs.end());

        for (const auto& net : nets) {
            // Find connector pad on this net.
            const KiCadPad* conn_pad = nullptr;
            for (const auto& pad : cfp->pads) {
                if (pad.net_name == net) {
                    conn_pad = &pad;
                    break;
                }
            }
            if (!conn_pad) continue;

            // Find closest protection or filtering part on this net.
            const KiCadFootprint* best_prot = nullptr;
            const KiCadPad* best_prot_pad = nullptr;
            std::string best_role;
            double best_dist_mm = std::numeric_limits<double>::infinity();
            std::string dist_basis = "straight_pad_to_pad";

            const auto nf_it = net_footprints.find(net);
            if (nf_it != net_footprints.end()) {
                for (const KiCadFootprint* cand : nf_it->second) {
                    if (cand == cfp) continue;
                    std::string role;
                    const bool is_prot = explicit_prot.count(cand->reference) > 0 ||
                                         is_protection_or_filter_part(*cand, role);
                    if (!is_prot) continue;
                    if (role.empty()) role = "tvs_esd";

                    for (const auto& ppad : cand->pads) {
                        if (ppad.net_name != net) continue;
                        const auto copper_mm =
                            shortest_copper_path_mm(pcb, net, conn_pad->position_um, ppad.position_um);
                        const double straight_mm = norm(ppad.position_um - conn_pad->position_um) / 1000.0;
                        const double d_mm = copper_mm.value_or(straight_mm);
                        if (d_mm < best_dist_mm) {
                            best_dist_mm = d_mm;
                            best_prot = cand;
                            best_prot_pad = &ppad;
                            best_role = role;
                            dist_basis = copper_mm ? "routed_copper" : "straight_pad_to_pad";
                        }
                    }
                }
            }

            if (best_prot == nullptr) {
                EmcFinding f;
                f.kind = EmcRuleKind::IoEsdDistance;
                f.source_item = "item_406";
                f.category = "io_filtering";
                f.net_name = net;
                f.reference = conn.ref;
                f.layer = conn_pad->copper_layers.empty() ? "F.Cu" : conn_pad->copper_layers.front();
                f.pos_um = conn_pad->position_um;
                f.threshold_value = max_dist_mm;
                f.units = "mm";
                f.severity = EmcSeverity::Medium;
                f.risk_score = 62.0;
                f.affected_bands = match_bands_for_range(report.profile_bands, 0.15, 1000.0);
                f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
                f.uncertainty_note =
                    "External I/O protection proximity screen (+/- 10 to 15 dB common-mode risk); does not verify "
                    "clamping voltage or IEC 61000-4-2 ESD waveform survival.";
                f.message = "External I/O connector '" + conn.ref + "' (" + conn.interface_type + ") net '" + net +
                            "' has no detected TVS, common-mode choke, or ferrite bead within " +
                            format_num(max_dist_mm, 2) + " mm of pin " + conn_pad->pad_number + ".";
                f.remediation = "Place ESD protection (TVS) or common-mode filtering within " +
                                format_num(max_dist_mm, 2) + " mm of connector '" + conn.ref + "' pins.";
                report.findings.push_back(std::move(f));
                radiator_nets.insert(net);
                continue;
            }

            if (best_dist_mm > max_dist_mm + 1e-6) {
                EmcFinding f;
                f.kind = EmcRuleKind::IoEsdDistance;
                f.source_item = "item_406";
                f.category = "io_filtering";
                f.net_name = net;
                f.reference = conn.ref + "->" + best_prot->reference;
                f.layer = conn_pad->copper_layers.empty() ? "F.Cu" : conn_pad->copper_layers.front();
                f.pos_um = conn_pad->position_um;
                f.end_um = best_prot_pad->position_um;
                f.measured_value = best_dist_mm;
                f.threshold_value = max_dist_mm;
                f.units = "mm";
                f.severity = best_dist_mm >= 2.0 * max_dist_mm ? EmcSeverity::Critical : EmcSeverity::High;
                f.risk_score = std::min(94.0, 76.0 + std::min(18.0, (best_dist_mm - max_dist_mm) * 0.8));
                f.affected_bands = match_bands_for_range(report.profile_bands, 0.15, 1000.0);
                f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
                f.uncertainty_note =
                    "External I/O protection placement screening (" + dist_basis +
                    ", +/- 10 to 15 dB cable radiation uncertainty); long unprotected stubs couple ESD and "
                    "common-mode energy onto the cable.";
                f.message = "Protection part '" + best_prot->reference + "' (" + best_role + ") on external I/O net '" +
                            net + "' is " + format_num(best_dist_mm, 2) + " mm from connector '" + conn.ref + "' pin " +
                            conn_pad->pad_number + " (limit " + format_num(max_dist_mm, 2) + " mm, " + dist_basis + ").";
                f.remediation = "Move '" + best_prot->reference + "' within " + format_num(max_dist_mm, 2) +
                                " mm of connector '" + conn.ref + "' with a direct return to chassis or ground.";
                report.findings.push_back(std::move(f));
                radiator_nets.insert(net);
                continue;
            }

            // Protection part is within distance; verify its chassis/ground return path if it has a ground pin.
            for (const auto& ppad : best_prot->pads) {
                if (ppad.net_name.empty() || !ground_nets.count(ppad.net_name)) continue;
                const double ret_mm =
                    nearest_ground_return_mm(pcb, ground_nets, ppad.position_um, ppad.copper_layers, ppad.net_name);
                if (ret_mm > options.io_return_max_mm + 1e-6) {
                    EmcFinding f;
                    f.kind = EmcRuleKind::IoEsdDistance;
                    f.source_item = "item_406";
                    f.category = "io_filtering";
                    f.net_name = net;
                    f.reference = best_prot->reference;
                    f.layer = ppad.copper_layers.empty() ? "F.Cu" : ppad.copper_layers.front();
                    f.pos_um = ppad.position_um;
                    if (std::isfinite(ret_mm)) f.measured_value = ret_mm;
                    f.threshold_value = options.io_return_max_mm;
                    f.units = "mm";
                    f.severity = EmcSeverity::High;
                    f.risk_score = 72.0;
                    f.affected_bands = match_bands_for_range(report.profile_bands, 30.0, 1000.0);
                    f.emission_risk_band = summarize_bands(f.affected_bands, options.profile);
                    f.uncertainty_note =
                        "ESD return-path proximity screening (+/- 10 to 15 dB); high return inductance reduces shunt "
                        "clamping effectiveness.";
                    f.message = "Protection part '" + best_prot->reference + "' ground pin " + ppad.pad_number +
                                " for connector '" + conn.ref + "' lacks a local ground return via or pour within " +
                                format_num(options.io_return_max_mm, 2) + " mm.";
                    f.remediation = "Place a ground or chassis via directly beside pin " + ppad.pad_number + " of '" +
                                    best_prot->reference + "'.";
                    report.findings.push_back(std::move(f));
                    radiator_nets.insert(net);
                    break;
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // I. New Check 3: Clock & Switching-Regulator Fundamental + Odd Harmonics
    //    (f_knee = 0.5 / t_r) Mapped to Active Profile + Kill Criterion
    // -----------------------------------------------------------------------
    for (const auto& [net, spec] : signal_map) {
        EmcHarmonicAnalysis ha;
        ha.net = net;
        ha.source_type = spec.source_type;
        ha.frequency_mhz = spec.frequency_mhz;
        ha.rise_time_ns = spec.rise_time_ns;

        if (!spec.frequency_mhz || *spec.frequency_mhz <= 0.0) {
            ha.missing_inputs.push_back("frequency_mhz");
        }
        if (!spec.rise_time_ns || *spec.rise_time_ns <= 0.0) {
            ha.missing_inputs.push_back("rise_time_ns");
        }

        if (!ha.missing_inputs.empty()) {
            ha.status = "unassessed";
            ha.uncertainty_note =
                "Harmonic and knee-frequency bounds cannot be computed without declared frequency_mhz and "
                "rise_time_ns (kill criterion: never invent a default pass).";
            report.harmonic_analyses.push_back(ha);

            EmcFinding uf;
            uf.kind = EmcRuleKind::Unassessed;
            uf.severity = EmcSeverity::Unassessed;
            uf.risk_score = 35.0;
            uf.source_item = "item_406";
            uf.category = "unassessed";
            uf.net_name = net;
            uf.pos_um = first_net_pos(net);
            uf.emission_risk_band = "unassessed";
            uf.missing_inputs = ha.missing_inputs;
            uf.uncertainty_note = ha.uncertainty_note;
            std::string missing_list;
            for (std::size_t i = 0; i < ha.missing_inputs.size(); ++i) {
                if (i) missing_list += ", ";
                missing_list += ha.missing_inputs[i];
            }
            uf.message = "Harmonic and radiation analysis for " + spec.source_type + " net '" + net +
                         "' is unassessed: missing input(s) [" + missing_list + "].";
            uf.remediation = "Supply frequency_mhz and rise_time_ns for '" + net + "' via --emc-config.";
            report.findings.push_back(std::move(uf));
            continue;
        }

        const double f0_mhz = *spec.frequency_mhz;
        const double tr_ns = *spec.rise_time_ns;
        const double f_knee_mhz = 500.0 / tr_ns;  // 0.5 / (tr_ns * 1e-9) in MHz.
        ha.status = "assessed";
        ha.knee_frequency_mhz = f_knee_mhz;

        int max_odd_order = 1;
        if (f_knee_mhz >= f0_mhz) {
            const int k_max = static_cast<int>(std::floor(f_knee_mhz / f0_mhz));
            max_odd_order = (k_max % 2 == 1) ? k_max : std::max(1, k_max - 1);
            ha.odd_harmonics_up_to_knee = (max_odd_order + 1) / 2;
        } else {
            ha.odd_harmonics_up_to_knee = 1;
        }

        const int emit_limit = std::max(1, options.max_harmonics_per_source);
        int emitted = 0;
        for (int k = 1; k <= max_odd_order && emitted < emit_limit; k += 2, ++emitted) {
            const double fk = static_cast<double>(k) * f0_mhz;
            EmcHarmonicEntry entry;
            entry.harmonic_order = k;
            entry.frequency_mhz = fk;
            entry.relative_envelope_db = -20.0 * std::log10(static_cast<double>(k));
            entry.matched_bands = match_bands_for_frequency(report.profile_bands, fk);
            for (const auto& b : entry.matched_bands) push_unique(ha.affected_bands, b);
            ha.harmonics.push_back(std::move(entry));
        }
        // Also ensure highest odd harmonic <= f_knee is represented when count exceeded emit_limit.
        if (max_odd_order > 1 &&
            (ha.harmonics.empty() || ha.harmonics.back().harmonic_order < max_odd_order)) {
            const double fk = static_cast<double>(max_odd_order) * f0_mhz;
            EmcHarmonicEntry entry;
            entry.harmonic_order = max_odd_order;
            entry.frequency_mhz = fk;
            entry.relative_envelope_db = -20.0 * std::log10(static_cast<double>(max_odd_order));
            entry.matched_bands = match_bands_for_frequency(report.profile_bands, fk);
            for (const auto& b : entry.matched_bands) push_unique(ha.affected_bands, b);
            ha.harmonics.push_back(std::move(entry));
        }
        for (const auto& b : match_bands_for_range(report.profile_bands, f0_mhz, std::max(f0_mhz, f_knee_mhz))) {
            push_unique(ha.affected_bands, b);
        }

        ha.uncertainty_note =
            "Trapezoidal spectral envelope up to f_knee = 0.5 / t_r = " + format_num(f_knee_mhz, 2) +
            " MHz (assumes 50% duty cycle; +/- 6 dB spectral uncertainty before geometry coupling).";

        const bool has_radiator = radiator_nets.count(net) > 0;
        if (!ha.affected_bands.empty()) {
            EmcFinding hf;
            hf.kind = EmcRuleKind::HarmonicBandExposure;
            hf.source_item = "item_406";
            hf.category = "harmonic_emission";
            hf.net_name = net;
            hf.pos_um = first_net_pos(net);
            hf.measured_value = f_knee_mhz;
            hf.threshold_value = f0_mhz;
            hf.units = "MHz";
            hf.affected_bands = ha.affected_bands;
            hf.emission_risk_band = summarize_bands(ha.affected_bands, options.profile);
            hf.severity = has_radiator ? EmcSeverity::High : EmcSeverity::Low;
            hf.risk_score = has_radiator ? 80.0 : 20.0;
            hf.uncertainty_note = ha.uncertainty_note;
            hf.message = spec.source_type + " net '" + net + "' (" + format_num(f0_mhz, 3) +
                         " MHz, t_r = " + format_num(tr_ns, 3) + " ns, f_knee = " + format_num(f_knee_mhz, 1) +
                         " MHz) places " + std::to_string(ha.odd_harmonics_up_to_knee) +
                         " odd harmonic(s) across " + std::to_string(ha.affected_bands.size()) + " " +
                         std::string(emc_profile_label(options.profile)) + " band(s)" +
                         (has_radiator ? " and couples to a detected layout radiator." : ".");
            hf.remediation = has_radiator
                                 ? ("Fix the layout radiator on '" + net +
                                    "' and consider series source damping to slow edge rate.")
                                 : ("Maintain unbroken return path and verify harmonic peaks during near-field scan.");
            report.findings.push_back(std::move(hf));
        }

        report.harmonic_analyses.push_back(std::move(ha));
    }

    // -----------------------------------------------------------------------
    // J. Canonical Deterministic Sorting, Counts, Per-Net Ranking, and Lab Plan
    // -----------------------------------------------------------------------
    std::sort(report.findings.begin(), report.findings.end(), [](const EmcFinding& a, const EmcFinding& b) {
        if (a.risk_score != b.risk_score) return a.risk_score > b.risk_score;
        if (severity_rank(a.severity) != severity_rank(b.severity)) {
            return severity_rank(a.severity) < severity_rank(b.severity);
        }
        const std::string_view ca = emc_rule_code_name(a.kind);
        const std::string_view cb = emc_rule_code_name(b.kind);
        if (ca != cb) return ca < cb;
        if (a.net_name != b.net_name) return a.net_name < b.net_name;
        if (a.reference != b.reference) return a.reference < b.reference;
        const bool ha = a.pos_um.has_value();
        const bool hb = b.pos_um.has_value();
        if (ha != hb) return ha > hb;
        if (ha) {
            if (a.pos_um->x != b.pos_um->x) return a.pos_um->x < b.pos_um->x;
            if (a.pos_um->y != b.pos_um->y) return a.pos_um->y < b.pos_um->y;
        }
        return a.message < b.message;
    });

    std::map<std::string, EmcNetRiskSummary> net_map;
    for (const auto& net : routed_nets) {
        if (ground_nets.count(net)) continue;
        EmcNetRiskSummary nr;
        nr.net_name = net;
        net_map[net] = std::move(nr);
    }

    for (const auto& f : report.findings) {
        switch (f.severity) {
            case EmcSeverity::Critical: ++report.critical_count; break;
            case EmcSeverity::High: ++report.high_count; break;
            case EmcSeverity::Medium: ++report.medium_count; break;
            case EmcSeverity::Low: ++report.low_count; break;
            case EmcSeverity::Unassessed: ++report.unassessed_count; break;
        }
        if (!f.net_name.empty()) {
            auto& nr = net_map[f.net_name];
            nr.net_name = f.net_name;
            if (f.kind == EmcRuleKind::Unassessed) {
                ++nr.unassessed_count;
            } else {
                ++nr.finding_count;
                nr.max_risk_score = std::max(nr.max_risk_score, f.risk_score);
                nr.total_risk_score += f.risk_score;
                if (nr.finding_count == 1 || severity_rank(f.severity) < severity_rank(nr.worst_severity)) {
                    nr.worst_severity = f.severity;
                }
            }
            push_unique(nr.rule_ids, emc_rule_code_name(f.kind));
        }
    }

    for (auto& [_, nr] : net_map) {
        report.net_risks.push_back(std::move(nr));
    }
    std::sort(report.net_risks.begin(), report.net_risks.end(),
              [](const EmcNetRiskSummary& a, const EmcNetRiskSummary& b) {
                  if (a.max_risk_score != b.max_risk_score) return a.max_risk_score > b.max_risk_score;
                  if (a.finding_count != b.finding_count) return a.finding_count > b.finding_count;
                  if (a.total_risk_score != b.total_risk_score) return a.total_risk_score > b.total_risk_score;
                  return a.net_name < b.net_name;
              });

    const int active_findings = report.critical_count + report.high_count + report.medium_count + report.low_count;
    if (active_findings > 0) {
        report.screening_status = "findings_detected";
    } else if (report.unassessed_count > 0) {
        report.screening_status = "unassessed_inputs";
    } else {
        report.screening_status = "no_geometry_hazards_detected";
    }

    // Build ordered pre-compliance lab test plan from findings and active profile.
    int priority = 1;
    auto collect_targets = [&](const std::set<EmcRuleKind>& kinds) {
        std::vector<std::string> rules_hit;
        std::vector<std::string> locs;
        for (const auto& f : report.findings) {
            if (!kinds.count(f.kind)) continue;
            push_unique(rules_hit, emc_rule_code_name(f.kind));
            std::string loc = !f.net_name.empty() ? f.net_name : f.reference;
            if (f.pos_um) {
                loc += " (" + format_num(f.pos_um->x / 1000.0, 1) + ", " + format_num(f.pos_um->y / 1000.0, 1) +
                       " mm)";
            }
            push_unique(locs, loc);
        }
        return std::make_pair(std::move(rules_hit), std::move(locs));
    };

    if (auto [r, locs] = collect_targets({EmcRuleKind::SwitchingLoopArea}); !r.empty()) {
        EmcLabTestStep step;
        step.priority = priority++;
        step.test_name = "Near-field H-probe scan of switching power loops";
        step.probe_or_setup = "10 mm / 5 mm shielded magnetic H-field loop probe + spectrum analyzer (10 kHz RBW)";
        step.frequency_band_mhz = "0.15 - 300 MHz";
        step.triggering_rules = std::move(r);
        step.target_locations = std::move(locs);
        step.objective = "Locate switching-loop magnetic hotspots and confirm ringing suppression before chamber test.";
        report.lab_test_plan.push_back(std::move(step));
    }
    if (auto [r, locs] = collect_targets(
            {EmcRuleKind::ClockPlaneSplit, EmcRuleKind::SlotAntennaResonance, EmcRuleKind::ReturnPathDiscontinuity});
        !r.empty()) {
        EmcLabTestStep step;
        step.priority = priority++;
        step.test_name = "Near-field E/H-probe scan over plane splits and return transitions";
        step.probe_or_setup = "Fine E-field stub probe and H-field probe + spectrum analyzer (120 kHz RBW)";
        step.frequency_band_mhz = "30 - 1000 MHz";
        step.triggering_rules = std::move(r);
        step.target_locations = std::move(locs);
        step.objective = "Measure slot and return-path harmonic peaks across the clock and fast-signal crossings.";
        report.lab_test_plan.push_back(std::move(step));
    }
    if (auto [r, locs] = collect_targets({EmcRuleKind::EdgeRadiationPerimeter}); !r.empty()) {
        EmcLabTestStep step;
        step.priority = priority++;
        step.test_name = "Board-perimeter E-field edge radiation scan";
        step.probe_or_setup = "Near-field E-field probe swept 5 mm along Edge.Cuts + spectrum analyzer";
        step.frequency_band_mhz = "30 - 1000 MHz";
        step.triggering_rules = std::move(r);
        step.target_locations = std::move(locs);
        step.objective = "Check perimeter fringing fields along unshielded fast traces and verify stitching vias.";
        report.lab_test_plan.push_back(std::move(step));
    }
    if (auto [r, locs] = collect_targets({EmcRuleKind::IoEsdDistance, EmcRuleKind::GroundJoinRisk,
                                         EmcRuleKind::ShellFloating, EmcRuleKind::ShellSingleTab,
                                         EmcRuleKind::ShellCapOvervoltage, EmcRuleKind::EsdReturnCrossing}); !r.empty()) {
        EmcLabTestStep step;
        step.priority = priority++;
        step.test_name = "Common-mode cable current probe and ESD contact pre-check";
        step.probe_or_setup = "RF current clamp probe on attached I/O cables + ESD gun pre-check at connector shell";
        step.frequency_band_mhz = options.profile == EmcProfile::Cispr25 ? "0.15 - 230 MHz" : "0.15 - 300 MHz";
        step.triggering_rules = std::move(r);
        step.target_locations = std::move(locs);
        step.objective = "Verify common-mode current on external cables stays low and ESD clamps cleanly to return.";
        report.lab_test_plan.push_back(std::move(step));
    }
    // Always conclude with baseline conducted and radiated pre-compliance sweeps for the active profile.
    {
        EmcLabTestStep cond;
        cond.priority = priority++;
        cond.test_name = "Conducted emissions LISN pre-compliance sweep";
        cond.probe_or_setup = options.profile == EmcProfile::Cispr25
                                  ? "5 uH automotive LISN (CISPR 25) + EMI receiver (9 kHz / 120 kHz RBW)"
                                  : "50 uH / 50 ohm LISN + EMI receiver (9 kHz CISPR RBW, QP + AVG detectors)";
        cond.frequency_band_mhz = options.profile == EmcProfile::Cispr25 ? "0.15 - 108 MHz" : "0.15 - 30 MHz";
        cond.triggering_rules = {"baseline_" + std::string(emc_profile_name(options.profile))};
        cond.target_locations = {"power_input"};
        cond.objective = "Establish baseline conducted emissions margin under " +
                         std::string(emc_profile_label(options.profile)) + ".";
        report.lab_test_plan.push_back(std::move(cond));

        EmcLabTestStep rad;
        rad.priority = priority++;
        rad.test_name = "Radiated emissions pre-compliance sweep";
        rad.probe_or_setup =
            options.profile == EmcProfile::Cispr25
                ? "1 m ALSE biconical / log-periodic / horn antenna sweep (horizontal + vertical)"
                : "Pre-compliance GTEM cell or 3 m / 10 m semi-anechoic sweep (horizontal + vertical)";
        rad.frequency_band_mhz = options.profile == EmcProfile::Cispr25 ? "30 - 2500 MHz" : "30 - 6000 MHz";
        rad.triggering_rules = {"baseline_" + std::string(emc_profile_name(options.profile))};
        rad.target_locations = {"whole_board"};
        rad.objective = "Confirm actual radiated margin in an accredited chamber; geometry screening is not compliance.";
        report.lab_test_plan.push_back(std::move(rad));
    }

    return report;
}

// ---------------------------------------------------------------------------
// Deterministic JSON Serializer
// ---------------------------------------------------------------------------

std::string format_emc_audit_json(const EmcAuditReport& report, int base_indent) {
    const std::string ind(static_cast<std::size_t>(std::max(0, base_indent)), ' ');
    const std::string ind2 = ind + "  ";
    const std::string ind3 = ind2 + "  ";

    auto write_str_arr = [](std::ostringstream& os, const std::vector<std::string>& arr) {
        os << "[";
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i) os << ",";
            os << json_escape(arr[i]);
        }
        os << "]";
    };

    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << ind2 << "\"aggregated_counts\": {"
      << "\"item_140\":" << report.aggregated_item_140_count << ","
      << "\"item_191\":" << report.aggregated_item_191_count << ","
      << "\"item_193\":" << report.aggregated_item_193_count << ","
      << "\"item_196\":" << report.aggregated_item_196_count << ","
      << "\"item_338\":" << report.aggregated_item_338_count << ","
      << "\"item_340\":" << report.aggregated_item_340_count << ","
      << "\"item_341\":" << report.aggregated_item_341_count << ","
      << "\"item_344\":" << report.aggregated_item_344_count << "},\n";
    o << ind2 << "\"chamber_compliance_claim\": false,\n";
    o << ind2 << "\"counts\": {"
      << "\"critical\":" << report.critical_count << ","
      << "\"high\":" << report.high_count << ","
      << "\"low\":" << report.low_count << ","
      << "\"medium\":" << report.medium_count << ","
      << "\"total\":" << report.findings.size() << ","
      << "\"unassessed\":" << report.unassessed_count << "},\n";

    if (!report.shells.empty()) {
        auto currents = [&](const auto& values) {
            o << "{";
            for (auto it = values.begin(); it != values.end(); ++it) {
                if (it != values.begin()) o << ",";
                o << json_escape(it->first) << ":" << json_num(it->second, 8);
            }
            o << "}";
        };
        o << ind2 << "\"shell_esd\": [";
        for (const auto& shell : report.shells) {
            if (&shell != &report.shells.front()) o << ",";
            const auto& peak = shell.contact_8kv;
            const auto& s = shell.connection;
            const bool rc = peak.bond == ShellBond::HybridRC;
            const bool direct = peak.bond == ShellBond::DirectGround;
            o << "\n" << ind3 << "{\"reference\":" << json_escape(shell.reference)
              << ",\"bond\":" << json_escape(detail::shell_bond_name(peak.bond))
              << ",\"stress_assessed\":" << (peak.assessed && shell.contact_4kv.assessed ? "true" : "false")
              << ",\"tabs\":" << s.tabs << ",\"stitching_vias\":" << s.stitching_vias
              << ",\"capacitor\":" << json_escape(shell.capacitor)
              << ",\"rating_v\":" << json_opt_num(s.rating_v)
              << ",\"bleed_s\":" << (rc ? json_num(peak.bleed_s, 9) : "null")
              << ",\"residual_4kv_v\":" << (rc ? json_num(shell.contact_4kv.residual_v) : "null")
              << ",\"residual_8kv_v\":" << (rc ? json_num(peak.residual_v) : "null")
              << ",\"spike_8kv_v\":" << (direct && peak.assessed ? json_num(peak.spike_v) : "null")
              << ",\"relative_error\":" << json_opt_num(shell.relative_error, 1, 10)
              << ",\"exit_a\":";
            currents(shell.exit_a);
            o << ",\"courtyard_inflow_a\":";
            currents(shell.courtyard_inflow_a);
            o << "}";
        }
        o << "\n" << ind2 << "],\n";
    }

    // findings
    o << ind2 << "\"findings\": [";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        if (i) o << ",";
        o << "\n" << ind3 << "{"
          << "\"affected_bands\":";
        write_str_arr(o, f.affected_bands);
        o << ",\"category\":" << json_escape(f.category)
          << ",\"emission_risk_band\":" << json_escape(f.emission_risk_band)
          << ",\"end_mm\":";
        if (f.end_um) {
            o << "[" << json_num(f.end_um->x / 1000.0, 4) << "," << json_num(f.end_um->y / 1000.0, 4) << "]";
        } else {
            o << "null";
        }
        o << ",\"layer\":" << json_escape(f.layer)
          << ",\"measured_value\":" << json_opt_num(f.measured_value, 1.0, 4)
          << ",\"message\":" << json_escape(f.message)
          << ",\"missing_inputs\":";
        write_str_arr(o, f.missing_inputs);
        o << ",\"net\":" << json_escape(f.net_name)
          << ",\"pos_mm\":";
        if (f.pos_um) {
            o << "[" << json_num(f.pos_um->x / 1000.0, 4) << "," << json_num(f.pos_um->y / 1000.0, 4) << "]";
        } else {
            o << "null";
        }
        o << ",\"reference\":" << json_escape(f.reference)
          << ",\"remediation\":" << json_escape(f.remediation)
          << ",\"risk_score\":" << json_num(f.risk_score, 2)
          << ",\"rule_id\":" << json_escape(emc_rule_code_name(f.kind))
          << ",\"severity\":" << json_escape(emc_severity_text(f.severity))
          << ",\"source_item\":" << json_escape(f.source_item)
          << ",\"threshold_value\":" << json_opt_num(f.threshold_value, 1.0, 4)
          << ",\"uncertainty_note\":" << json_escape(f.uncertainty_note)
          << ",\"units\":" << json_escape(f.units)
          << "}";
    }
    if (!report.findings.empty()) o << "\n" << ind2;
    o << "],\n";

    // harmonic_analyses
    o << ind2 << "\"harmonic_analyses\": [";
    for (std::size_t i = 0; i < report.harmonic_analyses.size(); ++i) {
        const auto& ha = report.harmonic_analyses[i];
        if (i) o << ",";
        o << "\n" << ind3 << "{"
          << "\"affected_bands\":";
        write_str_arr(o, ha.affected_bands);
        o << ",\"frequency_mhz\":" << json_opt_num(ha.frequency_mhz, 1.0, 4)
          << ",\"harmonics\":[";
        for (std::size_t j = 0; j < ha.harmonics.size(); ++j) {
            const auto& h = ha.harmonics[j];
            if (j) o << ",";
            o << "{\"frequency_mhz\":" << json_num(h.frequency_mhz, 4)
              << ",\"matched_bands\":";
            write_str_arr(o, h.matched_bands);
            o << ",\"order\":" << h.harmonic_order
              << ",\"relative_envelope_db\":" << json_num(h.relative_envelope_db, 2) << "}";
        }
        o << "],\"knee_frequency_mhz\":" << json_opt_num(ha.knee_frequency_mhz, 1.0, 4)
          << ",\"missing_inputs\":";
        write_str_arr(o, ha.missing_inputs);
        o << ",\"net\":" << json_escape(ha.net)
          << ",\"odd_harmonics_up_to_knee\":" << ha.odd_harmonics_up_to_knee
          << ",\"rise_time_ns\":" << json_opt_num(ha.rise_time_ns, 1.0, 4)
          << ",\"source_type\":" << json_escape(ha.source_type)
          << ",\"status\":" << json_escape(ha.status)
          << ",\"uncertainty_note\":" << json_escape(ha.uncertainty_note)
          << "}";
    }
    if (!report.harmonic_analyses.empty()) o << "\n" << ind2;
    o << "],\n";

    // lab_test_plan
    o << ind2 << "\"lab_test_plan\": [";
    for (std::size_t i = 0; i < report.lab_test_plan.size(); ++i) {
        const auto& s = report.lab_test_plan[i];
        if (i) o << ",";
        o << "\n" << ind3 << "{"
          << "\"frequency_band_mhz\":" << json_escape(s.frequency_band_mhz)
          << ",\"objective\":" << json_escape(s.objective)
          << ",\"priority\":" << s.priority
          << ",\"probe_or_setup\":" << json_escape(s.probe_or_setup)
          << ",\"target_locations\":";
        write_str_arr(o, s.target_locations);
        o << ",\"test_name\":" << json_escape(s.test_name)
          << ",\"triggering_rules\":";
        write_str_arr(o, s.triggering_rules);
        o << "}";
    }
    if (!report.lab_test_plan.empty()) o << "\n" << ind2;
    o << "],\n";

    // net_risks
    o << ind2 << "\"net_risks\": [";
    for (std::size_t i = 0; i < report.net_risks.size(); ++i) {
        const auto& nr = report.net_risks[i];
        if (i) o << ",";
        o << "\n" << ind3 << "{"
          << "\"finding_count\":" << nr.finding_count
          << ",\"max_risk_score\":" << json_num(nr.max_risk_score, 2)
          << ",\"net\":" << json_escape(nr.net_name)
          << ",\"rule_ids\":";
        write_str_arr(o, nr.rule_ids);
        o << ",\"total_risk_score\":" << json_num(nr.total_risk_score, 2)
          << ",\"unassessed_count\":" << nr.unassessed_count
          << ",\"worst_severity\":" << json_escape(emc_severity_text(nr.worst_severity))
          << "}";
    }
    if (!report.net_risks.empty()) o << "\n" << ind2;
    o << "],\n";

    // profile & profile_bands
    o << ind2 << "\"profile\": " << json_escape(emc_profile_name(report.profile)) << ",\n";
    o << ind2 << "\"profile_bands\": [";
    for (std::size_t i = 0; i < report.profile_bands.size(); ++i) {
        const auto& b = report.profile_bands[i];
        if (i) o << ",";
        o << "\n" << ind3 << "{"
          << "\"emission_type\":" << json_escape(b.emission_type)
          << ",\"limit_note\":" << json_escape(b.limit_note)
          << ",\"max_mhz\":" << json_num(b.max_mhz, 3)
          << ",\"min_mhz\":" << json_num(b.min_mhz, 3)
          << ",\"name\":" << json_escape(b.name)
          << ",\"standard_clause\":" << json_escape(b.standard_clause)
          << "}";
    }
    if (!report.profile_bands.empty()) o << "\n" << ind2;
    o << "],\n";
    o << ind2 << "\"profile_label\": " << json_escape(emc_profile_label(report.profile)) << ",\n";
    o << ind2 << "\"read_only\": " << (report.read_only ? "true" : "false") << ",\n";
    o << ind2 << "\"schema_version\": " << report.schema_version << ",\n";
    o << ind2 << "\"screening_status\": " << json_escape(report.screening_status) << ",\n";

    // uncertainty_bounds
    o << ind2 << "\"uncertainty_bounds\": {\n";
    o << ind3 << "\"chamber_compliance_claim\": false,\n";
    o << ind3 << "\"disclaimer\": " << json_escape(report.uncertainty_bounds.disclaimer) << ",\n";
    o << ind3 << "\"field_estimate_uncertainty_db\": "
      << json_escape(report.uncertainty_bounds.field_estimate_uncertainty_db) << ",\n";
    o << ind3 << "\"method_label\": " << json_escape(report.uncertainty_bounds.method_label) << ",\n";
    o << ind3 << "\"slot_frequency_uncertainty\": "
      << json_escape(report.uncertainty_bounds.slot_frequency_uncertainty) << ",\n";
    o << ind3 << "\"unmodeled_factors\": ";
    write_str_arr(o, report.uncertainty_bounds.unmodeled_factors);
    o << "\n" << ind2 << "}\n";
    o << ind << "}";
    return o.str();
}

// ---------------------------------------------------------------------------
// Self-Contained Offline HTML Renderer (Zero External Scripts or URLs)
// ---------------------------------------------------------------------------

std::string render_emc_audit_html(const EmcAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "<h2>EMC Pre-Compliance Screening (" << html_escape(emc_profile_label(report.profile)) << ")</h2>\n"
      << "<div class=\"panel\">\n"
      << "<p class=\"meta\">Status: <code>" << html_escape(report.screening_status)
      << "</code> &middot; Chamber compliance claim: <code>false</code> &middot; "
      << "Critical " << report.critical_count << " &middot; High " << report.high_count
      << " &middot; Medium " << report.medium_count << " &middot; Low " << report.low_count
      << " &middot; Unassessed " << report.unassessed_count << "</p>\n"
      << "<p><strong>Uncertainty and scope:</strong> " << html_escape(report.uncertainty_bounds.disclaimer) << " "
      << html_escape(report.uncertainty_bounds.field_estimate_uncertainty_db) << ". "
      << html_escape(report.uncertainty_bounds.slot_frequency_uncertainty) << "</p>\n";

    if (!report.shells.empty()) {
        o << "<h3>Connector shell ESD</h3>\n";
        for (const auto& shell : report.shells) {
            const auto& peak = shell.contact_8kv;
            o << "<p>" << html_escape(shell.reference) << " &middot; " << detail::shell_bond_name(peak.bond);
            if (!peak.assessed || !shell.contact_4kv.assessed) o << " &middot; Stress unassessed";
            if (peak.bond == ShellBond::HybridRC) {
                o << " &middot; " << html_escape(shell.capacitor) << " at 4 and 8 kV &middot; "
                  << format_num(shell.contact_4kv.residual_v) << " and " << format_num(peak.residual_v)
                  << " V &middot; RC " << format_num(peak.bleed_s, 9) << " s";
            } else if (peak.bond == ShellBond::DirectGround && peak.assessed) {
                o << " &middot; Spike at 8 kV &middot; " << format_num(peak.spike_v) << " V";
            }
            for (const auto& [exit, amps] : shell.exit_a)
                o << " &middot; Exit " << html_escape(exit) << " at 8 kV &middot; " << format_num(amps) << " A";
            for (const auto& [ic, amps] : shell.courtyard_inflow_a)
                o << " &middot; " << html_escape(ic) << " at 8 kV &middot; " << format_num(amps) << " A";
            o << "</p>\n";
        }
    }

    if (report.findings.empty()) {
        o << "<p class=\"empty\">No EMC geometry hazards or unassessed clock/switching inputs were detected.</p>\n";
    } else {
        o << "<h3>Severity-Ranked EMC Risk Findings</h3>\n"
          << "<table><thead><tr><th>Score</th><th>Severity</th><th>Rule ID</th><th>Source</th>"
          << "<th>Net / Ref</th><th>Position (mm)</th><th>Measured / Limit</th><th>Risk Band</th>"
          << "<th>Evidence and Uncertainty</th></tr></thead><tbody>\n";
        for (const auto& f : report.findings) {
            o << "<tr><td class=\"num\">" << format_num(f.risk_score, 1) << "</td>"
              << "<td><code>" << html_escape(emc_severity_text(f.severity)) << "</code></td>"
              << "<td><code>" << html_escape(emc_rule_code_name(f.kind)) << "</code></td>"
              << "<td><code>" << html_escape(f.source_item) << "</code></td>"
              << "<td><code>" << html_escape(!f.net_name.empty() ? f.net_name : f.reference) << "</code></td>"
              << "<td class=\"num\">";
            if (f.pos_um) {
                o << "(" << format_num(f.pos_um->x / 1000.0, 2) << ", " << format_num(f.pos_um->y / 1000.0, 2) << ")";
            } else {
                o << "-";
            }
            o << "</td><td class=\"num\">";
            if (f.measured_value) {
                o << format_num(*f.measured_value, 2);
                if (f.threshold_value) o << " / " << format_num(*f.threshold_value, 2);
                if (!f.units.empty()) o << " " << html_escape(f.units);
            } else {
                o << "-";
            }
            o << "</td><td>" << html_escape(f.emission_risk_band) << "</td>"
              << "<td>" << html_escape(f.message) << "<br><small>" << html_escape(f.uncertainty_note)
              << "</small></td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    if (!report.harmonic_analyses.empty()) {
        o << "<h3>Clock and Switching Harmonic Band Mapping</h3>\n"
          << "<table><thead><tr><th>Net</th><th>Type</th><th>Status</th><th>f0 (MHz)</th>"
          << "<th>t_r (ns)</th><th>f_knee (MHz)</th><th>Odd Harmonics</th><th>Profile Bands / Missing Inputs</th>"
          << "</tr></thead><tbody>\n";
        for (const auto& ha : report.harmonic_analyses) {
            o << "<tr><td><code>" << html_escape(ha.net) << "</code></td>"
              << "<td>" << html_escape(ha.source_type) << "</td>"
              << "<td><code>" << html_escape(ha.status) << "</code></td>"
              << "<td class=\"num\">" << (ha.frequency_mhz ? format_num(*ha.frequency_mhz, 3) : "-") << "</td>"
              << "<td class=\"num\">" << (ha.rise_time_ns ? format_num(*ha.rise_time_ns, 3) : "-") << "</td>"
              << "<td class=\"num\">" << (ha.knee_frequency_mhz ? format_num(*ha.knee_frequency_mhz, 1) : "-") << "</td>"
              << "<td class=\"num\">" << ha.odd_harmonics_up_to_knee << "</td><td>";
            if (!ha.missing_inputs.empty()) {
                o << "Missing: ";
                for (std::size_t i = 0; i < ha.missing_inputs.size(); ++i) {
                    if (i) o << ", ";
                    o << "<code>" << html_escape(ha.missing_inputs[i]) << "</code>";
                }
            } else {
                for (std::size_t i = 0; i < ha.affected_bands.size(); ++i) {
                    if (i) o << "; ";
                    o << html_escape(ha.affected_bands[i]);
                }
            }
            o << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    if (!report.lab_test_plan.empty()) {
        o << "<h3>Ordered Pre-Compliance Lab Test Plan</h3>\n"
          << "<table><thead><tr><th>Priority</th><th>Test</th><th>Probe / Setup</th><th>Band</th>"
          << "<th>Targets</th><th>Objective</th></tr></thead><tbody>\n";
        for (const auto& step : report.lab_test_plan) {
            o << "<tr><td class=\"num\">" << step.priority << "</td>"
              << "<td>" << html_escape(step.test_name) << "</td>"
              << "<td>" << html_escape(step.probe_or_setup) << "</td>"
              << "<td><code>" << html_escape(step.frequency_band_mhz) << "</code></td><td>";
            for (std::size_t i = 0; i < step.target_locations.size(); ++i) {
                if (i) o << ", ";
                o << "<code>" << html_escape(step.target_locations[i]) << "</code>";
            }
            o << "</td><td>" << html_escape(step.objective) << "</td></tr>\n";
        }
        o << "</tbody></table>\n";
    }

    o << "</div>\n";
    return o.str();
}

std::string render_emc_report_html(const EmcAuditReport& report, std::string_view board_name) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const std::string title =
        board_name.empty() ? "HyperRoute EMC Pre-Compliance Report"
                           : ("HyperRoute EMC Pre-Compliance Report: " + std::string(board_name));
    o << "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
      << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
      << "<title>" << html_escape(title) << "</title>"
      << "<style>"
      << "body{font:15px/1.5 system-ui,sans-serif;color:#1f2937;background:#ffffff;max-width:1160px;margin:2rem auto;padding:0 1rem}"
      << "h1{margin-bottom:.25rem}h2{margin-top:2rem;border-bottom:1px solid #cbd5e1;padding-bottom:.25rem}"
      << "h3{margin-top:1.4rem}.panel{border:1px solid #cbd5e1;border-radius:6px;padding:1rem;background:#f8fafc}"
      << ".meta{color:#475569;font-size:14px}.empty{color:#475569;font-style:italic}"
      << "table{border-collapse:collapse;width:100%;margin:.75rem 0;background:#ffffff}"
      << "th,td{border:1px solid #cbd5e1;padding:.35rem .5rem;text-align:left;vertical-align:top;overflow-wrap:anywhere}"
      << "th{background:#e2e8f0}.num{text-align:right;white-space:nowrap}code{font:13px/1.4 ui-monospace,monospace}"
      << "</style></head>\n<body>\n"
      << "<h1>" << html_escape(title) << "</h1>\n"
      << render_emc_audit_html(report)
      << "</body></html>\n";
    return o.str();
}

}  // namespace kr
