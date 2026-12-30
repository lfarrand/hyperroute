// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/msl_reflow_audit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "kr/kicad_pcb.hpp"

namespace kr {
namespace {

using enum ReflowSeverity;
constexpr std::string_view disclaimer =
    "Retention is a heuristic screen only. Validate wetting, adhesive and inverted reflow on the actual assembly.";
constexpr double max_loading = 0.0465; // g/mm^2, approximately 30 g/in^2

struct MoistureRule {
    const char* name;
    const char* life;
    std::optional<double> hours;
    bool dry_pack;
    bool dry_before_pack;
};

// J-STD-020F Table 4 and J-STD-033D Table 3-1. One year is 365 days.
constexpr std::array<MoistureRule, 9> rules{{
    {"unknown", "unassessed", {}, false, false},
    {"1", "unlimited", {}, false, false},
    {"2", "1 year", 8760, true, false},
    {"2A", "4 weeks", 672, true, true},
    {"3", "168 h", 168, true, true},
    {"4", "72 h", 72, true, true},
    {"5", "48 h", 48, true, true},
    {"5A", "24 h", 24, true, true},
    {"6", "TOL", {}, false, false},
}};

const MoistureRule& rule(Msl msl) {
    return rules.at(static_cast<std::size_t>(msl));
}

struct AlloyRule {
    const char* name;
    double low_c;
    double high_c;
    double melt_c;
};

constexpr std::array<AlloyRule, 3> alloys{{
    {"SAC305", 245, 260, 217}, {"SnBi", 175, 190, 138}, {"SnPb", 215, 230, 183}
}};

const AlloyRule& alloy_rule(ReflowAlloy alloy) {
    return alloys.at(static_cast<std::size_t>(alloy));
}

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\n\r") == text.npos;
}

void validate(const ReflowPart& p) {
    for (auto v : {p.rated_peak_c, p.thickness_mm, p.body_volume_mm3, p.mass_g,
                   p.wettable_area_mm2, p.label_limit_h})
        if (v && !positive(*v)) throw std::invalid_argument("Invalid component measurement");
    if (p.opened_s && *p.opened_s < 0) throw std::invalid_argument("Invalid opening time");
    if (p.bake_completed_s && (*p.bake_completed_s < 0 || p.bake_completed_s < p.opened_s))
        throw std::invalid_argument("Bake must follow opening");
    if (!std::isfinite(p.prior_exposure_h) || p.prior_exposure_h < 0 ||
        !std::isfinite(p.ambient_c) || !std::isfinite(p.rh_percent) ||
        p.rh_percent < 0 || p.rh_percent > 100)
        throw std::invalid_argument("Invalid floor conditions");
}

void finding(ReflowAssessment& a, ReflowSeverity severity, const char* code, std::size_t pass = 0) {
    a.findings.push_back({severity, code, pass});
}

// J-STD-033D Table 4-1, user bake. Columns are 125 C, 90 C and 40 C
// (all in hours). Rows within each thickness band run from level 2 to 5A.
// The shorter schedule applies to at most 72 hours beyond floor life.
struct BakePair {
    MslBake short_overrun;
    MslBake long_overrun;
};

constexpr BakePair thin_level2{{0, {}, {}}, {0, {}, {}}};
constexpr BakePair bake_table[5][6] = {
    {thin_level2,
     {{1,1,8}, {1,2,12}}, {{1,1,8}, {1,3,22}}, {{1,1,8}, {1,3,22}},
     {{1,1,8}, {1,3,23}}, {{1,1,8}, {1,4,26}}},
    {thin_level2,
     {{3,13,72}, {4,15,96}}, {{3,13,72}, {4,15,96}}, {{3,13,72}, {4,16,96}},
     {{3,13,72}, {4,16,96}}, {{3,13,72}, {4,16,96}}},
    {thin_level2,
     {{6,20,168}, {8,25,192}}, {{6,20,168}, {8,25,192}}, {{6,20,168}, {9,27,240}},
     {{6,20,168}, {10,28,264}}, {{6,20,168}, {11,30,288}}},
    {{{15,48,480}, {18,63,600}}, {{16,48,528}, {21,72,696}}, {{17,48,552}, {27,96,888}},
     {{20,72,672}, {34,120,1128}}, {{25,96,840}, {40,144,1368}}, {{40,144,1344}, {48,192,1896}}},
    {{{48,168,1608}, {48,240,1896}}, {{48,168,1608}, {48,240,1896}}, {{48,192,1608}, {48,240,1896}},
     {{48,240,1608}, {48,240,1896}}, {{48,240,1608}, {48,240,1896}}, {{48,240,1608}, {48,240,1896}}}
};

void require_bake(ReflowAssessment& a, double overrun) {
    const auto& p = a.part;
    a.bake_required = true;
    if (p.msl == Msl::M6 || !p.thickness_mm || *p.thickness_mm > 4.5 ||
        p.ambient_c > 30 || p.rh_percent > 60 || p.dry_pack == DryPack::Wet)
        return; // Supplier procedure required.
    const double t = *p.thickness_mm;
    const int band = t <= 0.5 ? 0 : t <= 0.8 ? 1 : t <= 1.4 ? 2 : t <= 2 ? 3 : 4;
    const auto& row = bake_table[band][static_cast<int>(p.msl) - static_cast<int>(Msl::M2)];
    // Keep the most restrictive schedule if separate exposure windows expired.
    if (a.bake && overrun <= 72) return;
    if (p.stacked_die_or_large_bga && overrun > 72) {
        a.bake = MslBake{96, {}, {}};
    } else if (row.short_overrun.hours_125 != 0) {
        a.bake = overrun > 72 ? row.long_overrun : row.short_overrun;
    } else if (t < 1.4 && p.ambient_c < 30 && p.rh_percent < 60 && !p.stacked_die_or_large_bga) {
        a.bake_required = false; // Table 4-1 note 4. Still report expired floor life for review.
    }
}

void moisture(ReflowAssessment& a, ReflowExposure& e) {
    const auto& p = a.part;
    if (p.msl == Msl::Unknown) return;
    if (p.ambient_c > 30 || p.rh_percent > (p.msl == Msl::M1 ? 85 : 60)) {
        finding(a, Unassessed, "ambient_outside_floor_limits", e.pass);
        if (p.msl != Msl::M1) a.bake_required = true;
    }
    if (p.msl == Msl::M1) return;
    const bool baked = p.bake_completed_s && *p.bake_completed_s <= e.time_s;
    if (!baked && p.msl == Msl::M6) {
        finding(a, Conflict, "label_bake_required", e.pass);
        a.bake_required = true;
        return;
    }
    if (!baked && p.dry_pack != DryPack::Verified) {
        if (p.dry_pack == DryPack::Wet) {
            finding(a, Conflict, "wet_pack_requires_bake", e.pass);
            a.bake_required = true;
        } else {
            finding(a, Unassessed, "dry_pack_unverified", e.pass);
        }
    }
    const auto start = baked ? p.bake_completed_s : p.opened_s;
    if (!start || *start > e.time_s) {
        finding(a, Unassessed, "opening_time_unknown_or_late", e.pass);
        return;
    }
    e.floor_used_h = (baked ? 0 : p.prior_exposure_h) + static_cast<double>(e.time_s - *start) / 3600;
    if (a.floor_limit_h && *e.floor_used_h > *a.floor_limit_h) {
        finding(a, Conflict, "floor_life_exceeded", e.pass);
        require_bake(a, *e.floor_used_h - *a.floor_limit_h);
    }
}

void retention(ReflowAssessment& a, std::size_t pass) {
    const auto& p = a.part;
    if (p.glue_dot_required) return;
    if (!p.mass_g || !p.wettable_area_mm2 || !positive(*p.mass_g / *p.wettable_area_mm2)) {
        finding(a, Unassessed, "retention_data_missing", pass);
        return;
    }
    a.loading_g_mm2 = *p.mass_g / *p.wettable_area_mm2;
    if (*a.loading_g_mm2 > max_loading)
        finding(a, Conflict, "drop_risk_move_to_front_or_glue", pass);
    else if (*a.loading_g_mm2 >= 0.9 * max_loading)
        finding(a, Review, "borderline_retention", pass);
}

void thermal(ReflowAssessment& a, const ReflowProfile& profile, ReflowExposure& e) {
    const auto& p = a.part;
    const auto& alloy = alloy_rule(profile.alloy);
    if ((!profile.custom && (profile.peak_c < alloy.low_c || profile.peak_c > alloy.high_c)) ||
        profile.peak_c <= alloy.melt_c)
        finding(a, Conflict, "peak_outside_profile", e.pass);
    // J-STD-020F Table 5 is a classification envelope, not a production recipe.
    if (profile.tal_s < 60 || profile.tal_s > 150 || profile.ramp_up_c_s > 3 || profile.ramp_down_c_s > 6)
        finding(a, Review, "tal_or_ramp_outside_classification_profile", e.pass);
    if (profile.alloy == ReflowAlloy::SnBi) {
        e.classification_c = 190;
    } else if (p.thickness_mm && p.body_volume_mm3) {
        e.classification_c = MslReflowAuditor::classification_c(profile.alloy, *p.thickness_mm, *p.body_volume_mm3);
    } else {
        finding(a, Unassessed, "package_dimensions_missing", e.pass);
    }
    if (e.classification_c && profile.peak_c > *e.classification_c)
        finding(a, Conflict, "classification_peak_exceeded", e.pass);
    if (p.rated_peak_c && profile.peak_c > *p.rated_peak_c)
        finding(a, Conflict, "rated_peak_exceeded", e.pass);
    if (a.exposures.empty() && p.ball_alloy && *p.ball_alloy != profile.alloy &&
        (*p.ball_alloy == ReflowAlloy::SnBi || profile.alloy == ReflowAlloy::SnBi)) {
        const bool lead = *p.ball_alloy == ReflowAlloy::SnPb || profile.alloy == ReflowAlloy::SnPb;
        finding(a, Conflict, lead ? "brittle_bi_pb" : "snbi_sac_non_wetting", e.pass);
    }
    const auto count = a.exposures.size() + 1;
    if (p.max_reflow_passes && count > *p.max_reflow_passes)
        finding(a, Conflict, "max_reflow_passes_exceeded", e.pass);
    if (count > 3) finding(a, Review, "supplier_review_over_three_passes", e.pass);
}

void assess(ReflowAssessment& a, const std::vector<ReflowPass>& passes) {
    const auto& p = a.part;
    validate(p);
    a.floor_limit_h = p.msl == Msl::M6 ? p.label_limit_h : rule(p.msl).hours;
    if (p.msl == Msl::Unknown) finding(a, Unassessed, "missing_msl");
    if (p.msl == Msl::M6 && !p.label_limit_h) finding(a, Unassessed, "missing_time_on_label");
    if (p.msl != Msl::M1 && blank(p.lot)) finding(a, Unassessed, "missing_lot");
    if (!p.rated_peak_c) finding(a, Unassessed, "missing_peak_rating");
    if (!p.max_reflow_passes) finding(a, Unassessed, "missing_pass_rating");

    for (std::size_t i = 0; i < passes.size(); ++i) {
        const auto& pass = passes[i];
        if (pass.stage == ReflowStage::WaveSelective) {
            if (!std::binary_search(pass.heated_references.begin(), pass.heated_references.end(), a.reference))
                continue;
            if (a.exposures.empty()) throw std::invalid_argument("Selective cycle precedes placement");
        } else if (a.exposures.empty()) {
            if (a.side != (pass.stage == ReflowStage::Top ? "F.Cu" : "B.Cu")) continue;
        }
        ReflowExposure e{i + 1, pass.time_s, {}, {}};
        moisture(a, e);
        thermal(a, pass.profile, e);
        if (a.side == "B.Cu" && pass.stage == ReflowStage::Top) {
            const auto joint = passes[a.exposures.front().pass - 1].profile.alloy;
            if (pass.profile.peak_c >= alloy_rule(joint).melt_c) retention(a, e.pass);
        }
        a.exposures.push_back(e);
    }
    if (a.exposures.empty()) finding(a, Unassessed, "no_placement_pass");
}

} // namespace

double MslReflowAuditor::classification_c(ReflowAlloy alloy, double t, double v) {
    if (!positive(t) || !positive(v)) throw std::invalid_argument("Invalid package dimensions");
    // J-STD-020F Tables 1-3. The 2.5 mm boundary differs between SnPb and SAC.
    if (alloy == ReflowAlloy::SnBi) return 190;
    if (alloy == ReflowAlloy::SnPb) return t < 2.5 && v < 350 ? 235 : 220;
    if (t < 1.6) return 260;
    if (t <= 2.5) return v < 350 ? 260 : v <= 2000 ? 250 : 245;
    return v < 350 ? 250 : 245;
}

MslReflowReport MslReflowAuditor::audit(const KiCadPcb& board,
                                        const std::map<std::string, ReflowPart>& evidence,
                                        const std::vector<ReflowPass>& passes) {
    std::map<std::string, const KiCadFootprint*> fitted;
    for (const auto& fp : board.footprints) {
        if (fp.dnp) continue;
        if (blank(fp.reference) || !fitted.emplace(fp.reference, &fp).second)
            throw std::invalid_argument("Empty or duplicate fitted reference");
    }
    MslReflowReport report{passes, {}};
    std::int64_t previous = -1;
    for (auto& pass : report.passes) {
        const auto& profile = pass.profile;
        if (pass.time_s <= previous || !positive(profile.peak_c) || !positive(profile.tal_s) ||
            !positive(profile.ramp_up_c_s) || !positive(profile.ramp_down_c_s))
            throw std::invalid_argument("Invalid reflow chronology or profile");
        previous = pass.time_s;
        auto& refs = pass.heated_references;
        if (pass.stage != ReflowStage::WaveSelective && !refs.empty())
            throw std::invalid_argument("An oven pass heats the whole board");
        std::sort(refs.begin(), refs.end());
        for (const auto& ref : refs)
            if (!fitted.contains(ref)) throw std::invalid_argument("Unknown selective reference");
    }
    for (const auto& [ref, fp] : fitted) {
        auto& a = report.parts.emplace_back();
        a.reference = ref;
        a.side = fp->layer;
        const auto it = evidence.find(ref);
        if (blank(fp->mpn) || it == evidence.end() || it->second.ordering_code != fp->mpn) {
            a.part.ordering_code = fp->mpn;
            finding(a, Unassessed, "ordering_code_unverified");
        } else {
            a.part = it->second;
        }
        assess(a, report.passes);
    }
    return report;
}

bool MslReflowReport::clear() const {
    return std::all_of(parts.begin(), parts.end(), [](const auto& a) { return a.findings.empty(); });
}

namespace {

const char* stage_name(ReflowStage stage) {
    if (stage == ReflowStage::Bottom) return "Bottom";
    return stage == ReflowStage::Top ? "Top" : "Wave/Selective";
}

const char* severity_name(ReflowSeverity severity) {
    if (severity == Unassessed) return "unassessed";
    return severity == Conflict ? "conflict" : "review";
}

// Also quote identifiers on the traveler so a lot ID cannot insert a checklist row.
std::string quote(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

template<class T>
void number(std::ostream& out, const std::optional<T>& v) {
    if (v) out << *v;
    else out << "null";
}

template<class T, class Write>
void array(std::ostream& out, const std::vector<T>& values, Write write) {
    out << '[';
    bool first = true;
    for (const auto& value : values) {
        if (!first) out << ',';
        first = false;
        write(value);
    }
    out << ']';
}

void write_part(std::ostream& out, const ReflowAssessment& a) {
    const auto& p = a.part;
    const auto& m = rule(p.msl);
    out << "{\"reference\":" << quote(a.reference) << ",\"side\":" << quote(a.side)
        << ",\"ordering_code\":" << quote(p.ordering_code) << ",\"lot\":" << quote(p.lot)
        << ",\"msl\":" << quote(m.name) << ",\"floor_life\":" << quote(m.life)
        << ",\"floor_limit_h\":";
    number(out, a.floor_limit_h);
    out << ",\"dry_pack_required\":";
    if (p.msl == Msl::Unknown) out << "null";
    else out << m.dry_pack;
    out << ",\"dry_before_pack\":";
    if (p.msl == Msl::Unknown) out << "null";
    else out << m.dry_before_pack;
    out << ",\"opened_s\":";
    number(out, p.opened_s);
    out << ",\"bake_completed_s\":";
    number(out, p.bake_completed_s);
    const auto pack = p.dry_pack == DryPack::Verified ? "verified" : p.dry_pack == DryPack::Wet ? "wet" : "unknown";
    out << ",\"dry_pack\":" << quote(pack) << ",\"ambient_c\":" << p.ambient_c
        << ",\"rh_percent\":" << p.rh_percent << ",\"prior_exposure_h\":" << p.prior_exposure_h
        << ",\"thickness_mm\":";
    number(out, p.thickness_mm);
    out << ",\"body_volume_mm3\":";
    number(out, p.body_volume_mm3);
    out << ",\"stacked_die_or_large_bga\":" << p.stacked_die_or_large_bga << ",\"ball_alloy\":";
    if (p.ball_alloy) out << quote(alloy_rule(*p.ball_alloy).name);
    else out << "null";
    out << ",\"rated_peak_c\":";
    number(out, p.rated_peak_c);
    out << ",\"max_reflow_passes\":";
    number(out, p.max_reflow_passes);
    out << ",\"mass_g\":";
    number(out, p.mass_g);
    out << ",\"wettable_area_mm2\":";
    number(out, p.wettable_area_mm2);
    out << ",\"loading_g_mm2\":";
    number(out, a.loading_g_mm2);
    out << ",\"glue_dot_required\":" << p.glue_dot_required
        << ",\"bake_required\":" << a.bake_required << ",\"bake_hours\":";
    if (a.bake) {
        out << "{\"125C\":" << a.bake->hours_125 << ",\"90C\":";
        number(out, a.bake->hours_90);
        out << ",\"40C\":";
        number(out, a.bake->hours_40);
        out << '}';
    } else out << "null";
    out << ",\"exposures\":";
    array(out, a.exposures, [&](const ReflowExposure& e) {
        out << "{\"pass\":" << e.pass << ",\"classification_c\":";
        number(out, e.classification_c);
        out << ",\"floor_used_h\":";
        number(out, e.floor_used_h);
        out << '}';
    });
    out << ",\"findings\":";
    array(out, a.findings, [&](const ReflowFinding& f) {
        out << "{\"severity\":" << quote(severity_name(f.severity)) << ",\"code\":" << quote(f.code)
            << ",\"pass\":" << f.pass << '}';
    });
    out << '}';
}

} // namespace

std::string MslReflowReport::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(17) << "{\"clear\":" << clear()
        << ",\"retention_note\":" << quote(disclaimer) << ",\"passes\":";
    array(out, passes, [&](const ReflowPass& pass) {
        const auto& r = pass.profile;
        out << "{\"stage\":" << quote(stage_name(pass.stage)) << ",\"time_s\":" << pass.time_s
            << ",\"alloy\":" << quote(alloy_rule(r.alloy).name) << ",\"custom\":" << r.custom
            << ",\"peak_c\":" << r.peak_c << ",\"tal_s\":" << r.tal_s
            << ",\"ramp_up_c_s\":" << r.ramp_up_c_s << ",\"ramp_down_c_s\":" << r.ramp_down_c_s
            << ",\"heated_references\":";
        array(out, pass.heated_references, [&](const auto& ref) { out << quote(ref); });
        out << '}';
    });
    out << ",\"parts\":";
    array(out, parts, [&](const auto& a) { write_part(out, a); });
    out << "}\n";
    return out.str();
}

std::string MslReflowReport::traveler() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "Assembly traveler | " << (clear() ? "Screen clear" : "HOLD for review") << '\n'
        << disclaimer << "\nOven sequence\n";
    for (std::size_t i = 0; i < passes.size(); ++i) {
        const auto& r = passes[i].profile;
        out << "[ ] Pass " << i + 1 << ' ' << stage_name(passes[i].stage) << ' ' << alloy_rule(r.alloy).name
            << " peak " << r.peak_c << " C, TAL " << r.tal_s << " s, ramps +" << r.ramp_up_c_s
            << "/-" << r.ramp_down_c_s << " C/s\n";
    }
    auto item = [&](const ReflowAssessment& a) {
        out << "[ ] " << quote(a.reference) << ' ' << quote(a.part.ordering_code) << " lot " << quote(a.part.lot);
    };
    out << "Moisture handling | Check dry pack, desiccant and humidity indicator before opening\n";
    for (const auto& a : parts) {
        const auto& m = rule(a.part.msl);
        if (!m.dry_pack && a.part.msl != Msl::M6) continue;
        item(a);
        out << " MSL " << m.name << " floor life " << m.life;
        if (a.part.msl == Msl::M6) out << " after mandatory label bake";
        if (m.dry_before_pack) out << " verify drying before pack";
        if (!a.exposures.empty() && a.exposures.back().floor_used_h)
            out << " | final exposure " << *a.exposures.back().floor_used_h << " h";
        out << '\n';
    }
    out << "Bake-out | Confirm package, carrier and populated-board limits before baking at <5% RH\n";
    for (const auto& a : parts) {
        if (!a.bake_required) continue;
        item(a);
        if (!a.bake) out << " follow supplier bake instructions";
        else {
            out << " 125 C for " << a.bake->hours_125 << " h";
            if (a.bake->hours_90) out << " or 90 C for " << *a.bake->hours_90 << " h";
            if (a.bake->hours_40) out << " or 40 C for " << *a.bake->hours_40 << " h";
        }
        out << '\n';
    }
    out << "Glue-dot BOM\n";
    for (const auto& a : parts) {
        if (!a.part.glue_dot_required) continue;
        item(a);
        out << " apply and verify adhesive\n";
    }
    out << "Missing MSL\n";
    for (const auto& a : parts) {
        if (a.part.msl != Msl::Unknown) continue;
        item(a);
        out << " unassessed\n";
    }
    out << "Oven-profile conflicts and handling checks\n";
    for (const auto& a : parts) {
        for (const auto& f : a.findings) {
            if (f.code == "missing_msl") continue;
            item(a);
            if (f.pass) out << " pass " << f.pass;
            out << ' ' << severity_name(f.severity) << ' ' << f.code;
            if (f.code == "rated_peak_exceeded") out << " | rated " << *a.part.rated_peak_c << " C";
            if (f.code == "max_reflow_passes_exceeded") out << " | limit " << *a.part.max_reflow_passes;
            if (f.code == "drop_risk_move_to_front_or_glue" || f.code == "borderline_retention")
                out << " | " << *a.loading_g_mm2 << " g/mm^2 (limit " << max_loading << ')';
            out << '\n';
        }
    }
    return out.str();
}

} // namespace kr
