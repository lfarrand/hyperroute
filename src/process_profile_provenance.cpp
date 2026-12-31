// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/process_profile_provenance.hpp"

#include "kr/fab_profile_audit.hpp"
#include "kr/fab_weight_mask_rules.hpp"
#include "kr/layout_checks.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr {
namespace {

using View = std::string_view;
using BoardData = ProcessProfileBoard;
using Kind = ProfileFindingKind;
using Verdict = ProfileAuditVerdict;

bool present(View s) {
    return !s.empty() && s.front() != ' ' && s.back() != ' ' &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool valid_date(View s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    const auto number = [](View digits) {
        unsigned n = 0;
        for (char c : digits) {
            if (c < '0' || c > '9') return 0u;
            n = 10 * n + (c - '0');
        }
        return n;
    };
    const int y = static_cast<int>(number(s.substr(0, 4)));
    return y > 0 && std::chrono::year_month_day{std::chrono::year{y}, std::chrono::month{number(s.substr(5, 2))},
                                                std::chrono::day{number(s.substr(8))}}.ok();
}

bool valid_source(View url, View date) {
    if (!valid_date(date) || !url.starts_with("https://") || !present(url) ||
        url.find_first_of(" \\\"<>") != View::npos) return false;
    url.remove_prefix(8);
    const auto host = url.substr(0, url.find_first_of("/?#"));
    return !host.empty() && host.front() != '.' && host.back() != '.' && host.find("..") == View::npos &&
           host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == View::npos;
}

double BoardData::* measurement(View key) {
    if (key == "min_track_width") return &BoardData::min_trace_um;
    if (key == "min_copper_spacing") return &BoardData::min_space_um;
    if (key == "min_pth_annular_ring") return &BoardData::min_annular_ring_um;
    if (key == "pth_to_copper_outer" || key == "via_to_copper") return &BoardData::min_drill_to_copper_um;
    if (key == "min_via_drill") return &BoardData::min_drill_um;
    return nullptr;
}

bool valid_limit(const ProvenancedLimit& limit) {
    const auto& c = limit.conditions;
    return measurement(limit.key) && std::isfinite(limit.value_um) && limit.value_um > 0 &&
           valid_source(limit.supplier_page_url, limit.date_read_iso) &&
           c.min_layers >= 2 && c.max_layers >= c.min_layers &&
           c.min_copper_oz > 0 && c.max_copper_oz >= c.min_copper_oz && std::isfinite(c.max_copper_oz) &&
           present(c.surface_finish) && c.board_thickness_mm_min > 0 &&
           c.board_thickness_mm_max >= c.board_thickness_mm_min && std::isfinite(c.board_thickness_mm_max) &&
           (c.hdi_class == ProcessHdiClass::Standard || c.hdi_class == ProcessHdiClass::Microvias);
}

}  // namespace

bool validate_profile_provenance(const VersionedProcessProfile& p) {
    if (!present(p.profile_id) || !present(p.version) || !present(p.supplier) || p.limits.empty()) return false;
    std::set<View> seen;
    for (const auto& limit : p.limits)
        if (!valid_limit(limit) || !seen.insert(limit.key).second) return false;
    // The descriptor carries only one drill gap. It cannot establish both.
    return !(seen.contains("via_to_copper") && seen.contains("pth_to_copper_outer"));
}

bool validate_builtin_fab_provenance(const FabCapabilityProfile& p) {
    if (p.source != "built-in" || !present(p.id) || !present(p.version) || !present(p.layer_scope) ||
        p.outer_copper_oz <= 0) return false;
    std::set<View> seen;
    for (const auto& s : p.sources) {
        if (!present(s.limit) || !seen.insert(s.limit).second || !valid_source(s.page, s.read_on) ||
            !present(s.conditions)) return false;
    }
    // Check from the value side as well. Iterating sources alone misses
    // exactly the case of a newly populated field with no citation.
    for (const auto* key : {"min_track_width", "min_copper_spacing", "pth_to_copper_outer", "pth_to_copper_inner",
                            "npth_to_copper", "pth_to_hole", "via_to_via", "via_to_copper", "min_via_drill",
                            "min_via_pad", "min_pth_annular_ring", "small_via_drill_surcharge",
                            "small_via_mid_drill_max", "small_via_mid_pad_min", "via_protection"})
        if (!seen.contains(key)) return false;
    return (!p.min_via_annular_ring_um || seen.contains("min_via_annular_ring")) &&
           (!p.min_copper_to_routed_edge_um || seen.contains("min_copper_to_routed_edge")) &&
           (!p.min_copper_to_vcut_edge_um || seen.contains("min_copper_to_vcut_edge")) &&
           (!p.min_plated_slot_width_um || seen.contains("min_plated_slot_width")) &&
           (!p.min_plated_slot_length_ratio || seen.contains("min_plated_slot_length_ratio")) &&
           (!p.min_surface_pad_width_um || seen.contains("min_surface_pad_width"));
}

namespace {

ProcessConditions scope(int layers, double oz, bool osh = false, bool hdi = false) {
    return {layers, layers, oz, oz, "ENIG", 1.6, 1.6,
            hdi ? ProcessHdiClass::Microvias : ProcessHdiClass::Standard, layers > 2 && !osh};
}

std::vector<VersionedProcessProfile> registry() {
    std::vector<VersionedProcessProfile> result;
    // The reference rows do not appear in the named service selector.
    const auto checked = [](View id) {
        auto profile = lookup_fab_capability_profile(id);
        if (!profile || !validate_builtin_fab_provenance(*profile))
            throw std::logic_error("Incomplete built-in fabrication evidence for " + std::string(id));
        return *profile;
    };
    checked("2026-standard-2layer");
    checked("2026-standard-multilayer");
    for (const auto& spec : builtin_fab_profiles()) {
        const auto p = checked(spec.name);
        const bool osh = p.id.starts_with("oshpark_");
        const auto conditions = scope(spec.expected_copper_layers, p.outer_copper_oz, osh, spec.tier == FabTier::Hdi);
        VersionedProcessProfile row{p.id, p.version, osh ? "OSH Park" : "JLCPCB", {}};
        const auto add = [&](View key, double value) {
            const auto source = std::find_if(p.sources.begin(), p.sources.end(),
                                             [&](const auto& s) { return s.limit == key; });
            if (source == p.sources.end()) throw std::logic_error("Missing source for " + std::string(key));
            row.limits.push_back({source->limit, value, source->page, source->read_on, conditions,
                                  source->confirmed && p.limit_confirmed(key)});
        };
        add("min_track_width", p.min_track_width_um);
        add("min_copper_spacing", p.min_copper_spacing_um);
        add("min_pth_annular_ring", p.min_pth_annular_ring_um);
        add("min_via_drill", p.min_via_drill_um);
        if (p.id == "oshpark_4l") add("via_to_copper", p.via_to_copper_um);
        else add("pth_to_copper_outer", p.pth_to_copper_outer_um);
        result.push_back(row);

        // Keep the actual 280 um minimum intact. The separately named
        // heavy-copper policy requires the published preferred 350 um.
        if (p.id == "jlcpcb_2l_2oz") {
            row.profile_id += "_preferred";
            for (auto& l : row.limits)
                if (l.key == "pth_to_copper_outer") l.value_um = fab_hole_margins(p).pth_outer.recommended_um.value();
            result.push_back(row);
        }

        // The 26 December review recorded the supplier values alongside
        // conflicting inherited numbers. Keep the originals unverified.
        // These distinct selections use the same dated pages for the
        // published 3 mil HDI geometry and 4 mil ring / 10 mil inner gap.
        if (p.id == "jlcpcb_8l_hdi" || p.id == "oshpark_4l") {
            row.profile_id += osh ? "_plated_inner" : "_3mil";
            for (auto& l : row.limits) {
                if (!osh && (l.key == "min_track_width" || l.key == "min_copper_spacing")) l.value_um = 76.2;
                else if (osh && l.key == "min_pth_annular_ring") l.value_um = 101.6;
                else if (osh && l.key == "via_to_copper") l.value_um = 254;
                else continue;
                l.confirmed = true;
            }
            result.push_back(row);
        }
    }

    // BASIC 2.0, read for the 23 December design advice notes. These
    // rows specify starting foil and cover outer traces and gaps only.
    // No 3 oz hole rule can be inferred from a different supplier.
    for (int oz : {2, 3}) {
        const auto rules = fab_layer_rules("wuerth_basic", "F.Cu", oz, "");
        VersionedProcessProfile row{"wuerth_basic_2l_" + std::to_string(oz) + "oz_outer", "2.0",
                                    "Würth Elektronik", {}};
        for (const auto& [key, value] : {std::pair{"min_track_width", rules.width.minimum_um},
                                        std::pair{"min_copper_spacing", rules.spacing.minimum_um}})
            row.limits.push_back({key, value.value(), std::string(rules.source), "2026-12-23", scope(2, oz)});
        result.push_back(row);
    }
    for (const auto& row : result)
        if (!validate_profile_provenance(row)) throw std::logic_error("Incomplete evidence for " + row.profile_id);
    return result;
}

}  // namespace

const std::vector<VersionedProcessProfile>& shipped_process_profiles() {
    static const auto profiles = registry();
    return profiles;
}

namespace {

std::string number(double value) {
    if (!std::isfinite(value)) return "null";
    char buf[64];
    return {buf, std::to_chars(buf, buf + sizeof buf, value == 0 ? 0.0 : value).ptr};
}

struct Mismatch {
    std::string actual, expected;
};

Mismatch mismatch(const ProcessConditions& c, const BoardData& b) {
    const auto range = [](View name, double actual, double low, double high) {
        const auto field = std::string(name) + "=";
        return Mismatch{field + number(actual), field + number(low) + (low == high ? "" : ".." + number(high))};
    };
    if (b.layer_count < c.min_layers || b.layer_count > c.max_layers)
        return range("layer_count", b.layer_count, c.min_layers, c.max_layers);
    if (!(b.outer_copper_oz >= c.min_copper_oz && b.outer_copper_oz <= c.max_copper_oz))
        return range("outer_copper_oz", b.outer_copper_oz, c.min_copper_oz, c.max_copper_oz);
    if (b.layer_count == 2) {
        if (b.inner_copper_oz != 0) return range("inner_copper_oz", b.inner_copper_oz, 0, 0);
    } else if (b.inner_copper_oz != 0.5 && !(c.allow_one_oz_inner && b.inner_copper_oz == 1)) {
        return {"inner_copper_oz=" + number(b.inner_copper_oz), c.allow_one_oz_inner ? "inner_copper_oz=0.5 or 1"
                                                                                  : "inner_copper_oz=0.5"};
    }
    if (b.surface_finish != c.surface_finish)
        return {"surface_finish=" + b.surface_finish, "surface_finish=" + c.surface_finish};
    if (!(b.board_thickness_mm >= c.board_thickness_mm_min && b.board_thickness_mm <= c.board_thickness_mm_max))
        return range("board_thickness_mm", b.board_thickness_mm, c.board_thickness_mm_min, c.board_thickness_mm_max);
    const bool hdi = c.hdi_class == ProcessHdiClass::Microvias;
    if (b.has_microvias != hdi)
        return {b.has_microvias ? "has_microvias=true" : "has_microvias=false",
                hdi ? "has_microvias=true" : "has_microvias=false"};
    return {};
}

}  // namespace

ProcessProfileAudit audit_process_profile(const VersionedProcessProfile& p, const ProcessProfileBoard& b) {
    ProcessProfileAudit audit{p, Verdict::Pass, {}};
    const auto flag = [&](const ProvenancedLimit& l, Kind kind, const std::string& actual, const std::string& expected) {
        audit.findings.push_back({kind, p.version, l.key, actual, expected, l.value_um,
                                  l.supplier_page_url, l.date_read_iso});
        if (kind == Kind::BelowLimit) audit.verdict = Verdict::Failed;
        else if (audit.verdict == Verdict::Pass) audit.verdict = Verdict::Incomplete;
    };
    if (!validate_profile_provenance(p)) {
        if (p.limits.empty()) flag({}, Kind::FabUnverifiedLimit, "missing limits", "nonempty profile");
        for (const auto& l : p.limits)
            flag(l, Kind::FabUnverifiedLimit, "invalid profile", "complete, unique, dated limits");
        return audit;
    }

    for (const auto& l : p.limits) {
        const auto why = mismatch(l.conditions, b);
        if (!why.expected.empty()) {
            flag(l, Kind::ConditionMismatch, why.actual, why.expected);
            continue;
        }
        const auto measured = b.*measurement(l.key);
        if (!l.confirmed)
            flag(l, Kind::FabUnverifiedLimit, number(measured), "supplier confirmation");
        else if (!std::isfinite(measured) || measured < 0)
            flag(l, Kind::FabUnverifiedLimit, number(measured), "measured distance in um");
        else if (measured < l.value_um)
            flag(l, Kind::BelowLimit, number(measured), ">= " + number(l.value_um) + " um");
        else if (b.copper_graphics_present && (l.key == "min_copper_spacing" || l.key == "via_to_copper" ||
                                               l.key == "pth_to_copper_outer"))
            flag(l, Kind::FabUnverifiedLimit, "copper_graphics_present=true", "gap including copper graphics");
    }
    return audit;
}

namespace {

View label(Verdict v) {
    if (v == Verdict::Pass) return "Pass";
    return v == Verdict::Failed ? "Failed" : "Incomplete";
}

View label(Kind k) {
    if (k == Kind::ConditionMismatch) return "ConditionMismatch";
    return k == Kind::BelowLimit ? "BelowLimit" : "FabUnverifiedLimit";
}

// Quote free-form fields in both formats so that even a malformed input
// cannot inject a second finding into the plain text report.
std::string quote(View s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const unsigned char ch : s) {
        if (ch < 32) {
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') out += '\\';
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}

std::string citation(View url, View date, bool json) {
    if (json) return ",\"supplier_page_url\":" + quote(url) + ",\"date_read_iso\":" + quote(date);
    return " supplier_page_url=" + quote(url) + " date_read_iso=" + quote(date);
}

}  // namespace

std::string format_process_profile_json(const ProcessProfileAudit& a) {
    const auto& p = a.profile;
    std::string out = "{\"profile_id\":" + quote(p.profile_id) + ",\"profile_version\":" + quote(p.version) +
                      ",\"supplier\":" + quote(p.supplier) + ",\"verdict\":" + quote(label(a.verdict)) +
                      ",\"exit_code\":" + std::to_string(a.exit_code()) + ",\"limits\":[";
    for (const auto& l : p.limits) {
        if (&l != &p.limits.front()) out += ',';
        out += "{\"limit_key\":" + quote(l.key) + ",\"required_um\":" + number(l.value_um) +
               citation(l.supplier_page_url, l.date_read_iso, true) + "}";
    }
    out += "],\"findings\":[";
    for (const auto& f : a.findings) {
        if (&f != &a.findings.front()) out += ',';
        out += "{\"kind\":" + quote(label(f.kind)) + ",\"profile_version\":" + quote(f.profile_version) +
               ",\"limit_key\":" + quote(f.limit_key) + ",\"board_value\":" + quote(f.board_value) +
               ",\"expected_condition\":" + quote(f.expected_condition) + ",\"required_um\":" + number(f.required_um) +
               citation(f.supplier_page_url, f.date_read_iso, true) + "}";
    }
    return out + "]}";
}

std::string format_process_profile_text(const ProcessProfileAudit& a) {
    const auto& p = a.profile;
    std::string out = std::string(label(a.verdict)) + " exit_code=" + std::to_string(a.exit_code()) +
                      " profile_id=" + quote(p.profile_id) + " profile_version=" + quote(p.version) +
                      " supplier=" + quote(p.supplier) + "\n";
    for (const auto& l : p.limits)
        out += "limit_key=" + quote(l.key) + " required_um=" + number(l.value_um) +
               citation(l.supplier_page_url, l.date_read_iso, false) + "\n";
    for (const auto& f : a.findings)
        out += std::string(label(f.kind)) + " profile_version=" + quote(f.profile_version) +
               " limit_key=" + quote(f.limit_key) + " board_value=" + quote(f.board_value) +
               " expected_condition=" + quote(f.expected_condition) + " required_um=" + number(f.required_um) +
               citation(f.supplier_page_url, f.date_read_iso, false) + "\n";
    return out;
}

}  // namespace kr
