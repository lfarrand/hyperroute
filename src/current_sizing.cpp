// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/current_sizing.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <locale>
#include <sstream>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMinResistivityTempC = -55.0;
constexpr double kMaxResistivityTempC = 260.0;
constexpr double kMaxEtchFinishFactor = 2.5;
constexpr double kMinViaDrillUm = 50.0;
constexpr double kMaxViaDrillUm = 10000.0;
constexpr double kMinViaPlatingUm = 5.0;
constexpr double kMaxViaPlatingUm = 200.0;
constexpr double kMinViaSpanUm = 50.0;
constexpr double kMaxViaSpanUm = 20000.0;

bool is_finite_pos(double v) { return std::isfinite(v) && v > 0.0; }
bool is_finite_nonneg(double v) { return std::isfinite(v) && v >= 0.0; }

SizingAssumptions init_assumptions(
    const CurrentSizingConfig& cfg,
    bool is_outer,
    double nominal_thickness_um,
    double finished_thickness_um,
    ThicknessSource source,
    std::string_view layer_name) {
    SizingAssumptions a;
    a.model_name = sizing_model_name(cfg.model);
    if (cfg.model == SizingModel::Ipc2152Universal) {
        a.model_version = "IPC-2152-2009 Fig 5-1 conservative envelope (k=0.0470, b=0.44, c=0.63)";
        a.thermal_environment = "still air, 1.6 mm FR-4, no adjacent copper planes (conservative baseline)";
        a.cooling_factor = is_outer ? cfg.outer_cooling_factor : cfg.inner_cooling_factor;
    } else {
        a.model_version = "Plan Item 17 empirical fit (I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c))";
        a.thermal_environment = "empirical fit (single-board graphic; no layer-position derating applied)";
        a.cooling_factor = 1.0;
        a.notes.push_back(
            "Empirical fit applies K directly without inner/outer layer derating; compare against "
            "IPC-2152 Universal Chart before setting routing defaults.");
    }
    a.layer_role = is_outer ? "outer" : "inner";
    a.layer_name = std::string(layer_name);
    a.ambient_temp_c = cfg.ambient_temp_c;
    a.delta_t_c = cfg.delta_t_c;
    a.copper_temp_c = cfg.ambient_temp_c + cfg.delta_t_c;
    a.nominal_thickness_um = nominal_thickness_um;
    a.finished_thickness_um = finished_thickness_um;
    a.etch_finish_factor = cfg.etch_finish_factor;
    a.thickness_source = source;
    a.empirical_k = cfg.empirical_k;
    a.valid_range = cfg.valid_range;
    return a;
}

bool validate_thermal_and_config(
    const CurrentSizingConfig& cfg,
    bool is_outer,
    double finished_thickness_um,
    std::string& reason,
    double& out_rho_ohm_m) {
    if (!is_finite_pos(finished_thickness_um)) {
        reason = "copper thickness must be finite and positive";
        return false;
    }
    if (finished_thickness_um < cfg.valid_range.min_thickness_um ||
        finished_thickness_um > cfg.valid_range.max_thickness_um) {
        std::ostringstream os;
        os << "finished copper thickness " << finished_thickness_um
           << " um is outside valid range [" << cfg.valid_range.min_thickness_um
           << ", " << cfg.valid_range.max_thickness_um << "] um";
        reason = os.str();
        return false;
    }
    if (!is_finite_pos(cfg.delta_t_c)) {
        reason = "allowed temperature rise delta_t_c must be finite and positive";
        return false;
    }
    if (cfg.delta_t_c < cfg.valid_range.min_delta_t_c ||
        cfg.delta_t_c > cfg.valid_range.max_delta_t_c) {
        std::ostringstream os;
        os << "delta_t_c " << cfg.delta_t_c << " C is outside valid range ["
           << cfg.valid_range.min_delta_t_c << ", " << cfg.valid_range.max_delta_t_c << "] C";
        reason = os.str();
        return false;
    }
    if (!std::isfinite(cfg.ambient_temp_c) ||
        cfg.ambient_temp_c < cfg.valid_range.min_ambient_c ||
        cfg.ambient_temp_c > cfg.valid_range.max_ambient_c) {
        std::ostringstream os;
        os << "ambient_temp_c " << cfg.ambient_temp_c << " C is outside valid range ["
           << cfg.valid_range.min_ambient_c << ", " << cfg.valid_range.max_ambient_c << "] C";
        reason = os.str();
        return false;
    }
    const double copper_temp_c = cfg.ambient_temp_c + cfg.delta_t_c;
    if (!std::isfinite(copper_temp_c) || copper_temp_c > cfg.valid_range.max_copper_temp_c) {
        std::ostringstream os;
        os << "operating copper temperature " << copper_temp_c
           << " C exceeds valid maximum " << cfg.valid_range.max_copper_temp_c << " C";
        reason = os.str();
        return false;
    }
    if (cfg.model == SizingModel::Ipc2152Universal) {
        const double cool = is_outer ? cfg.outer_cooling_factor : cfg.inner_cooling_factor;
        if (!is_finite_pos(cool) || cool > 2.0) {
            reason = "layer cooling factor must be finite and in (0, 2.0]";
            return false;
        }
    } else {
        if (!is_finite_pos(cfg.empirical_k)) {
            reason = "empirical_k must be finite and positive";
            return false;
        }
    }
    const auto rho = copper_resistivity_ohm_m(copper_temp_c);
    if (!rho) {
        reason = "operating copper temperature is outside copper resistivity valid range";
        return false;
    }
    out_rho_ohm_m = *rho;
    return true;
}

void populate_electrical_metrics(
    TraceSizingResult& res,
    double current_a,
    double width_um,
    double finished_thickness_um,
    double rho_ohm_m) {
    res.current_a = current_a;
    res.width_um = width_um;
    const double area_um2 = width_um * finished_thickness_um;
    res.cross_section_mm2 = area_um2 * 1e-6;
    res.cross_section_mil2 = area_um2 / (kUmPerMil * kUmPerMil);
    res.resistivity_ohm_m = rho_ohm_m;
    const double area_m2 = area_um2 * 1e-12;
    res.resistance_ohm_per_m = rho_ohm_m / area_m2;
    res.resistive_loss_w_per_m = current_a * current_a * res.resistance_ohm_per_m;
    res.voltage_drop_v_per_m = current_a * res.resistance_ohm_per_m;
    res.assumptions.copper_resistivity_ohm_m = rho_ohm_m;
}

double compute_plane_coupling_multiplier(double distance_um, double plane_copper_um) {
    if (!is_finite_pos(distance_um) || !is_finite_pos(plane_copper_um)) return 1.0;
    if (distance_um >= kDefaultBoardThicknessUm) return 1.0;
    constexpr double kDecayUm = 450.0;
    constexpr double kMaxPlaneGain = 0.35;
    const double e_ref = std::exp(-kDefaultBoardThicknessUm / kDecayUm);
    const double f_dist = std::clamp((std::exp(-distance_um / kDecayUm) - e_ref) / (1.0 - e_ref), 0.0, 1.0);
    const double f_cu = std::clamp(std::sqrt(plane_copper_um / kDefaultOuterThicknessUm), 0.5, 1.35);
    return 1.0 + kMaxPlaneGain * f_dist * f_cu;
}

}  // namespace

void CurrentSizingConfig::use_current_planes(const std::vector<std::string>& layers) {
    if (layers.empty()) return;
    enable_plane_coupling = true;
    adjacent_only = true;
    reference_plane_layers = layers;
    adjacent_plane_distance_um.reset();
    adjacent_plane_copper_um.reset();
}

AdjacentPlaneCoupling resolve_adjacent_plane_coupling(
    const KiCadStackup& stackup,
    std::string_view trace_layer,
    const std::vector<std::string>& reference_plane_layers,
    std::optional<double> explicit_distance_um,
    std::optional<double> explicit_plane_copper_um,
    bool adjacent_only) {
    AdjacentPlaneCoupling out;
    out.trace_layer = std::string(trace_layer);

    if (explicit_plane_copper_um.has_value() && !is_finite_pos(*explicit_plane_copper_um)) {
        out.resolved = false;
        out.note = "explicit adjacent_plane_copper_um must be finite and strictly positive";
        return out;
    }

    if (explicit_distance_um.has_value()) {
        if (!is_finite_pos(*explicit_distance_um)) {
            out.resolved = false;
            out.note = "explicit adjacent_plane_distance_um must be finite and strictly positive";
            return out;
        }
        out.distance_um = *explicit_distance_um;
        out.plane_copper_um = explicit_plane_copper_um.value_or(kDefaultOuterThicknessUm);
        out.nearest_plane_layer = "explicit_plane";
        out.ampacity_multiplier = compute_plane_coupling_multiplier(out.distance_um, out.plane_copper_um);
        out.resolved = true;
        out.applied = out.ampacity_multiplier > 1.0;
        std::ostringstream os;
        os << "IPC-2152 adjacent-plane coupling (explicit distance=" << out.distance_um
           << " um, plane_cu=" << out.plane_copper_um << " um, mult=" << out.ampacity_multiplier << ")";
        out.note = os.str();
        return out;
    }

    if (!stackup.has_stackup) {
        out.resolved = true;
        out.applied = false;
        out.ampacity_multiplier = 1.0;
        out.note = "adjacent-plane coupling not applied: KiCadStackup absent (using no-plane baseline 1.0)";
        return out;
    }

    const StackupCopperLayer* trace_cu = stackup.find_copper(trace_layer);
    if (trace_cu == nullptr || trace_cu->stackup_index < 0) {
        out.resolved = true;
        out.applied = false;
        out.ampacity_multiplier = 1.0;
        out.note = "adjacent-plane coupling not applied: trace layer '" + out.trace_layer +
                   "' not found in KiCadStackup (using no-plane baseline 1.0)";
        return out;
    }

    // Build deterministic candidate plane list.
    std::vector<const StackupCopperLayer*> cands;
    if (!reference_plane_layers.empty()) {
        for (const std::string& rn : reference_plane_layers) {
            if (rn == trace_cu->canonical_name) continue;
            const StackupCopperLayer* rcu = stackup.find_copper(rn);
            if (rcu != nullptr && rcu->stackup_index >= 0) cands.push_back(rcu);
        }
    } else if (stackup.copper_layers.size() >= 3) {
        int min_ord = stackup.copper_layers.front().copper_order;
        int max_ord = stackup.copper_layers.front().copper_order;
        for (const auto& cl : stackup.copper_layers) {
            min_ord = std::min(min_ord, cl.copper_order);
            max_ord = std::max(max_ord, cl.copper_order);
        }
        for (const auto& cl : stackup.copper_layers) {
            if (cl.canonical_name == trace_cu->canonical_name || cl.stackup_index < 0) continue;
            if (cl.copper_order > min_ord && cl.copper_order < max_ord) {
                cands.push_back(&cl);
            }
        }
    }

    double best_dist = std::numeric_limits<double>::infinity();
    const StackupCopperLayer* best_plane = nullptr;

    for (const StackupCopperLayer* cand : cands) {
        if (adjacent_only && (trace_cu->copper_order < 0 || cand->copper_order < 0 ||
                              std::abs(trace_cu->copper_order - cand->copper_order) != 1 ||
                              !cand->thickness_um || !is_finite_pos(*cand->thickness_um))) continue;
        const auto dies = stackup.dielectrics_between(trace_cu->canonical_name, cand->canonical_name);
        if (dies.empty()) continue;
        double dist_um = 0.0;
        bool valid_span = true;
        for (const StackupDielectricLayer* dl : dies) {
            if (!dl || !dl->thickness_um || !is_finite_pos(*dl->thickness_um)) {
                valid_span = false;
                break;
            }
            dist_um += *dl->thickness_um;
        }
        if (!valid_span) continue;

        const int lo = std::min(trace_cu->stackup_index, cand->stackup_index);
        const int hi = std::max(trace_cu->stackup_index, cand->stackup_index);
        for (const auto& mid_cu : stackup.copper_layers) {
            if (mid_cu.stackup_index > lo && mid_cu.stackup_index < hi) {
                if (!mid_cu.thickness_um || !is_finite_pos(*mid_cu.thickness_um)) {
                    valid_span = false;
                    break;
                }
                dist_um += *mid_cu.thickness_um;
            }
        }
        if (!valid_span || !is_finite_pos(dist_um)) continue;

        if (dist_um < best_dist - 1e-9 ||
            (std::abs(dist_um - best_dist) <= 1e-9 && best_plane != nullptr &&
             cand->canonical_name < best_plane->canonical_name)) {
            best_dist = dist_um;
            best_plane = cand;
        }
    }

    if (best_plane == nullptr) {
        out.resolved = true;
        out.applied = false;
        out.ampacity_multiplier = 1.0;
        out.note = "adjacent-plane coupling not applied: no continuous reference plane with complete "
                   "dielectric thickness found in KiCadStackup for layer '" + out.trace_layer + "'";
        return out;
    }

    const double plane_cu_um =
        explicit_plane_copper_um.has_value()
            ? *explicit_plane_copper_um
            : ((best_plane->thickness_um && is_finite_pos(*best_plane->thickness_um))
                   ? *best_plane->thickness_um
                   : kDefaultInnerThicknessUm);

    out.nearest_plane_layer = best_plane->canonical_name;
    out.distance_um = best_dist;
    out.plane_copper_um = plane_cu_um;
    out.ampacity_multiplier = compute_plane_coupling_multiplier(best_dist, plane_cu_um);
    out.resolved = true;
    out.applied = out.ampacity_multiplier > 1.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    if (adjacent_only) os << "Estimate only. Assume a continuous plane and still air. Verify the temperature. ";
    os << "IPC-2152 adjacent-plane coupling via KiCadStackup::dielectrics_between('" << out.trace_layer
       << "', '" << out.nearest_plane_layer << "'): distance=" << out.distance_um
       << " um, plane_cu=" << out.plane_copper_um << " um, mult=" << out.ampacity_multiplier;
    out.note = os.str();
    return out;
}

// ---------------------------------------------------------------------------
// Enum name helpers
// ---------------------------------------------------------------------------

const char* thickness_source_name(ThicknessSource source) {
    switch (source) {
        case ThicknessSource::Stackup: return "stackup";
        case ThicknessSource::DefaultFallback: return "default_fallback";
        case ThicknessSource::ExplicitOverride: return "explicit_override";
    }
    return "unknown";
}

const char* sizing_model_name(SizingModel model) {
    switch (model) {
        case SizingModel::Ipc2152Universal: return "ipc2152_universal";
        case SizingModel::EmpiricalFitItem17: return "empirical_fit_item17";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// Per-layer copper thickness resolution
// ---------------------------------------------------------------------------

LayerCopperThickness resolve_layer_copper_thickness_um(
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    double etch_finish_factor) {
    LayerCopperThickness out;
    out.layer = std::string(layer);
    out.is_outer = is_outer;
    out.etch_finish_factor = etch_finish_factor;

    if (!is_finite_pos(etch_finish_factor) || etch_finish_factor > kMaxEtchFinishFactor) {
        out.valid = false;
        out.source = ThicknessSource::DefaultFallback;
        out.note = "invalid etch_finish_factor: must be finite and in (0, 2.5]";
        return out;
    }

    if (stackup.has_stackup) {
        const StackupCopperLayer* cu = stackup.find_copper(layer);
        if (cu != nullptr && cu->thickness_um.has_value()) {
            const double t = *cu->thickness_um;
            out.source = ThicknessSource::Stackup;
            if (!is_finite_pos(t)) {
                out.valid = false;
                out.note = "invalid non-positive or non-finite copper thickness in KiCadStackup for layer '" +
                           out.layer + "'";
                return out;
            }
            out.nominal_thickness_um = t;
            out.finished_thickness_um = t * etch_finish_factor;
            out.valid = true;
            std::ostringstream os;
            os << "exact copper thickness from KiCadStackup::find_copper('" << out.layer
               << "'): nominal=" << out.nominal_thickness_um << " um";
            if (etch_finish_factor != 1.0) {
                os << ", etch_finish_factor=" << etch_finish_factor
                   << ", finished=" << out.finished_thickness_um << " um";
            }
            out.note = os.str();
            return out;
        }
    }

    out.source = ThicknessSource::DefaultFallback;
    out.nominal_thickness_um = is_outer ? kDefaultOuterThicknessUm : kDefaultInnerThicknessUm;
    out.finished_thickness_um = out.nominal_thickness_um * etch_finish_factor;
    out.valid = true;
    std::ostringstream os;
    os << "default fallback (" << (is_outer ? "outer 1 oz = 35.0 um" : "inner 0.5 oz = 17.5 um")
       << "): ";
    if (!stackup.has_stackup) {
        os << "KiCadStackup absent";
    } else if (stackup.find_copper(layer) == nullptr) {
        os << "layer '" << out.layer << "' not found in KiCadStackup";
    } else {
        os << "thickness_um missing in KiCadStackup for layer '" << out.layer << "'";
    }
    if (etch_finish_factor != 1.0) {
        os << "; etch_finish_factor=" << etch_finish_factor
           << ", finished=" << out.finished_thickness_um << " um";
    }
    out.note = os.str();
    return out;
}

// ---------------------------------------------------------------------------
// Width floors and SES tick ceiling rounding
// ---------------------------------------------------------------------------

WidthFloorResult apply_width_floors_and_ses_ceil(
    double nominal_um,
    double hard_floor_um,
    double electrical_width_um,
    double units_per_um) {
    WidthFloorResult out;
    out.units_per_um = units_per_um;

    if (!is_finite_nonneg(nominal_um) || !is_finite_nonneg(hard_floor_um) ||
        !is_finite_nonneg(electrical_width_um)) {
        out.unresolved_reason = "width inputs must be finite and non-negative";
        return out;
    }
    if (!is_finite_pos(units_per_um)) {
        out.unresolved_reason = "units_per_um must be finite and positive";
        return out;
    }

    const double required = std::max({nominal_um, hard_floor_um, electrical_width_um});
    if (required <= 0.0) {
        out.unresolved_reason = "at least one width input must be strictly positive";
        return out;
    }
    if (required > kMaxLengthUm) {
        out.unresolved_reason = "required width exceeds KiCad 32-bit nanometre limit";
        return out;
    }

    const double raw_ticks = required * units_per_um;
    if (!std::isfinite(raw_ticks) || raw_ticks > 1e15) {
        out.unresolved_reason = "SES tick count overflows representable integer range";
        return out;
    }

    // Ceiling to integer SES ticks without spurious +1 on exact IEEE-754 integers,
    // then explicitly verify encoded_um >= required_um (docs/POWER_CURRENT.md).
    std::int64_t ticks = static_cast<std::int64_t>(std::ceil(raw_ticks - 1e-12));
    if (ticks < 1) ticks = 1;
    double encoded = static_cast<double>(ticks) / units_per_um;
    while (encoded < required) {
        ++ticks;
        encoded = static_cast<double>(ticks) / units_per_um;
    }

    if (electrical_width_um >= hard_floor_um && electrical_width_um >= nominal_um &&
        electrical_width_um > 0.0) {
        out.governing_source = "electrical";
    } else if (hard_floor_um >= nominal_um && hard_floor_um > 0.0) {
        out.governing_source = "hard_floor";
    } else {
        out.governing_source = "nominal";
    }

    out.required_um = required;
    out.ses_ticks = ticks;
    out.encoded_um = encoded;
    out.resolved = true;
    return out;
}

// ---------------------------------------------------------------------------
// Copper resistivity and resistive loss
// ---------------------------------------------------------------------------

std::optional<double> copper_resistivity_ohm_m(double temp_c) {
    if (!std::isfinite(temp_c) || temp_c < kMinResistivityTempC || temp_c > kMaxResistivityTempC) {
        return std::nullopt;
    }
    return kCopperResistivity20COhmM * (1.0 + kCopperTempCoeffPerC * (temp_c - 20.0));
}

ResistiveLossResult compute_resistive_loss(
    double current_a,
    double width_um,
    double thickness_um,
    double ambient_temp_c,
    double delta_t_c) {
    ResistiveLossResult out;
    if (!is_finite_nonneg(current_a)) {
        out.unresolved_reason = "current_a must be finite and non-negative";
        return out;
    }
    if (!is_finite_pos(width_um) || !is_finite_pos(thickness_um)) {
        out.unresolved_reason = "width_um and thickness_um must be finite and positive";
        return out;
    }
    if (!std::isfinite(ambient_temp_c) || !is_finite_nonneg(delta_t_c)) {
        out.unresolved_reason = "ambient_temp_c must be finite and delta_t_c must be finite and non-negative";
        return out;
    }
    const double temp_c = ambient_temp_c + delta_t_c;
    const auto rho = copper_resistivity_ohm_m(temp_c);
    if (!rho) {
        out.unresolved_reason = "copper temperature T_amb + delta_t_c is outside [-55, 260] C";
        return out;
    }

    const double w_m = width_um * 1e-6;
    const double t_m = thickness_um * 1e-6;
    const double area_m2 = w_m * t_m;
    const double r_per_m = *rho / area_m2;

    out.resolved = true;
    out.temp_c = temp_c;
    out.resistivity_ohm_m = *rho;
    out.area_m2 = area_m2;
    out.resistance_ohm_per_m = r_per_m;
    out.loss_w_per_m = current_a * current_a * r_per_m;
    out.voltage_drop_v_per_m = current_a * r_per_m;
    return out;
}

// ---------------------------------------------------------------------------
// Trace current-to-width and ampacity models
// ---------------------------------------------------------------------------

TraceSizingResult required_width_um(
    double current_a,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg) {
    TraceSizingResult res;
    res.current_a = current_a;
    res.assumptions = init_assumptions(
        cfg, is_outer, finished_thickness_um, finished_thickness_um,
        ThicknessSource::ExplicitOverride, {});

    if (!is_finite_pos(current_a)) {
        res.unresolved_reason = "current_a must be finite and strictly positive";
        return res;
    }
    if (current_a < cfg.valid_range.min_current_a || current_a > cfg.valid_range.max_current_a) {
        std::ostringstream os;
        os << "current_a " << current_a << " A is outside valid range ["
           << cfg.valid_range.min_current_a << ", " << cfg.valid_range.max_current_a << "] A";
        res.unresolved_reason = os.str();
        return res;
    }

    double rho = 0.0;
    if (!validate_thermal_and_config(cfg, is_outer, finished_thickness_um, res.unresolved_reason, rho)) {
        return res;
    }

    double plane_mult = 1.0;
    if (cfg.enable_plane_coupling && cfg.model == SizingModel::Ipc2152Universal &&
        cfg.adjacent_plane_distance_um.has_value()) {
        const AdjacentPlaneCoupling cpl = resolve_adjacent_plane_coupling(
            KiCadStackup{}, "", {}, cfg.adjacent_plane_distance_um, cfg.adjacent_plane_copper_um);
        if (!cpl.resolved) {
            res.unresolved_reason = cpl.note;
            return res;
        }
        plane_mult = cpl.ampacity_multiplier;
        res.assumptions.plane_coupling_factor = plane_mult;
        res.assumptions.adjacent_plane_distance_um = cpl.distance_um;
        res.assumptions.adjacent_plane_layer = cpl.nearest_plane_layer;
        if (cpl.applied) {
            res.assumptions.thermal_environment =
                "still air, 1.6 mm FR-4, IPC-2152 adjacent continuous reference plane coupling";
        }
        res.assumptions.notes.push_back(cpl.note);
    }

    double width_um = 0.0;
    if (cfg.model == SizingModel::Ipc2152Universal) {
        const double cool = (is_outer ? cfg.outer_cooling_factor : cfg.inner_cooling_factor) * plane_mult;
        const double denom = kIpc2152UniversalK * cool * std::pow(cfg.delta_t_c, kIpc2152UniversalDeltaTExp);
        const double area_mil2 = std::pow(current_a / denom, 1.0 / kIpc2152UniversalAreaExp);
        if (!is_finite_pos(area_mil2) ||
            area_mil2 < cfg.valid_range.min_area_mil2 ||
            area_mil2 > cfg.valid_range.max_area_mil2) {
            std::ostringstream os;
            os << "required cross-section " << area_mil2
               << " mil^2 is outside IPC-2152 Universal Chart valid range ["
               << cfg.valid_range.min_area_mil2 << ", " << cfg.valid_range.max_area_mil2 << "] mil^2";
            res.unresolved_reason = os.str();
            return res;
        }
        width_um = (area_mil2 * kUmPerMil * kUmPerMil) / finished_thickness_um;
    } else {
        const double t_mm = finished_thickness_um / 1000.0;
        const double denom = cfg.empirical_k * std::sqrt(t_mm) * std::sqrt(cfg.delta_t_c);
        const double w_mm = std::pow(current_a / denom, 1.0 / kItem17EmpiricalWidthExp);
        width_um = w_mm * 1000.0;
    }

    if (!is_finite_pos(width_um) || width_um > cfg.valid_range.max_width_um) {
        std::ostringstream os;
        os << "computed width " << width_um << " um exceeds valid maximum "
           << cfg.valid_range.max_width_um << " um";
        res.unresolved_reason = os.str();
        return res;
    }
    if (width_um < cfg.valid_range.min_width_um) {
        std::ostringstream os;
        os << "electrical width (" << width_um << " um) is below typical fabricator minimum ("
           << cfg.valid_range.min_width_um << " um); enforce hard floor via apply_width_floors_and_ses_ceil";
        res.assumptions.notes.push_back(os.str());
    }

    populate_electrical_metrics(res, current_a, width_um, finished_thickness_um, rho);
    res.resolved = true;
    return res;
}

TraceSizingResult ampacity_a(
    double width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg) {
    TraceSizingResult res;
    res.width_um = width_um;
    res.assumptions = init_assumptions(
        cfg, is_outer, finished_thickness_um, finished_thickness_um,
        ThicknessSource::ExplicitOverride, {});

    if (!is_finite_pos(width_um)) {
        res.unresolved_reason = "width_um must be finite and strictly positive";
        return res;
    }
    if (width_um < cfg.valid_range.min_width_um || width_um > cfg.valid_range.max_width_um) {
        std::ostringstream os;
        os << "width_um " << width_um << " um is outside valid range ["
           << cfg.valid_range.min_width_um << ", " << cfg.valid_range.max_width_um << "] um";
        res.unresolved_reason = os.str();
        return res;
    }

    double rho = 0.0;
    if (!validate_thermal_and_config(cfg, is_outer, finished_thickness_um, res.unresolved_reason, rho)) {
        return res;
    }

    double plane_mult = 1.0;
    if (cfg.enable_plane_coupling && cfg.model == SizingModel::Ipc2152Universal &&
        cfg.adjacent_plane_distance_um.has_value()) {
        const AdjacentPlaneCoupling cpl = resolve_adjacent_plane_coupling(
            KiCadStackup{}, "", {}, cfg.adjacent_plane_distance_um, cfg.adjacent_plane_copper_um);
        if (!cpl.resolved) {
            res.unresolved_reason = cpl.note;
            return res;
        }
        plane_mult = cpl.ampacity_multiplier;
        res.assumptions.plane_coupling_factor = plane_mult;
        res.assumptions.adjacent_plane_distance_um = cpl.distance_um;
        res.assumptions.adjacent_plane_layer = cpl.nearest_plane_layer;
        if (cpl.applied) {
            res.assumptions.thermal_environment =
                "still air, 1.6 mm FR-4, IPC-2152 adjacent continuous reference plane coupling";
        }
        res.assumptions.notes.push_back(cpl.note);
    }

    const double area_mil2 = (width_um * finished_thickness_um) / (kUmPerMil * kUmPerMil);
    double current_a = 0.0;
    if (cfg.model == SizingModel::Ipc2152Universal) {
        if (area_mil2 < cfg.valid_range.min_area_mil2 || area_mil2 > cfg.valid_range.max_area_mil2) {
            std::ostringstream os;
            os << "conductor cross-section " << area_mil2
               << " mil^2 is outside IPC-2152 Universal Chart valid range ["
               << cfg.valid_range.min_area_mil2 << ", " << cfg.valid_range.max_area_mil2 << "] mil^2";
            res.unresolved_reason = os.str();
            return res;
        }
        const double cool = (is_outer ? cfg.outer_cooling_factor : cfg.inner_cooling_factor) * plane_mult;
        current_a = kIpc2152UniversalK * cool *
                    std::pow(cfg.delta_t_c, kIpc2152UniversalDeltaTExp) *
                    std::pow(area_mil2, kIpc2152UniversalAreaExp);
    } else {
        const double t_mm = finished_thickness_um / 1000.0;
        const double w_mm = width_um / 1000.0;
        current_a = cfg.empirical_k * std::sqrt(t_mm) *
                    std::pow(w_mm, kItem17EmpiricalWidthExp) * std::sqrt(cfg.delta_t_c);
    }

    if (!is_finite_pos(current_a) ||
        current_a < cfg.valid_range.min_current_a ||
        current_a > cfg.valid_range.max_current_a) {
        std::ostringstream os;
        os << "computed ampacity " << current_a << " A is outside valid range ["
           << cfg.valid_range.min_current_a << ", " << cfg.valid_range.max_current_a << "] A";
        res.unresolved_reason = os.str();
        return res;
    }

    populate_electrical_metrics(res, current_a, width_um, finished_thickness_um, rho);
    res.resolved = true;
    return res;
}

TraceSizingResult required_width_for_layer_um(
    double current_a,
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    const CurrentSizingConfig& cfg) {
    const LayerCopperThickness lt =
        resolve_layer_copper_thickness_um(stackup, layer, is_outer, cfg.etch_finish_factor);
    if (!lt.valid) {
        TraceSizingResult res;
        res.current_a = current_a;
        res.assumptions = init_assumptions(cfg, is_outer, 0.0, 0.0, lt.source, layer);
        res.unresolved_reason = lt.note;
        return res;
    }
    CurrentSizingConfig eff_cfg = cfg;
    std::optional<AdjacentPlaneCoupling> cpl_opt;
    if (cfg.enable_plane_coupling && cfg.model == SizingModel::Ipc2152Universal) {
        AdjacentPlaneCoupling cpl = resolve_adjacent_plane_coupling(
            stackup, layer, cfg.reference_plane_layers,
            cfg.adjacent_plane_distance_um, cfg.adjacent_plane_copper_um, cfg.adjacent_only);
        if (!cpl.resolved) {
            TraceSizingResult res;
            res.current_a = current_a;
            res.assumptions = init_assumptions(cfg, is_outer, lt.nominal_thickness_um,
                                               lt.finished_thickness_um, lt.source, layer);
            res.unresolved_reason = cpl.note;
            return res;
        }
        if (cpl.applied) {
            eff_cfg.adjacent_plane_distance_um = cpl.distance_um;
            eff_cfg.adjacent_plane_copper_um = cpl.plane_copper_um;
        } else {
            eff_cfg.enable_plane_coupling = false;
        }
        cpl_opt = std::move(cpl);
    }
    TraceSizingResult res = required_width_um(current_a, lt.finished_thickness_um, is_outer, eff_cfg);
    res.assumptions.layer_name = lt.layer;
    res.assumptions.nominal_thickness_um = lt.nominal_thickness_um;
    res.assumptions.finished_thickness_um = lt.finished_thickness_um;
    res.assumptions.etch_finish_factor = lt.etch_finish_factor;
    res.assumptions.thickness_source = lt.source;
    res.assumptions.notes.push_back(lt.note);
    if (cpl_opt.has_value()) {
        res.assumptions.plane_coupling_factor = cpl_opt->ampacity_multiplier;
        res.assumptions.adjacent_plane_distance_um = cpl_opt->distance_um;
        res.assumptions.adjacent_plane_layer = cpl_opt->nearest_plane_layer;
        res.assumptions.plane_coupling_note = cpl_opt->note;
        if (!cpl_opt->applied) {
            res.assumptions.notes.push_back(cpl_opt->note);
        } else {
            for (std::string& n : res.assumptions.notes) {
                if (n.find("explicit distance=") != std::string::npos) {
                    n = cpl_opt->note;
                    break;
                }
            }
        }
    }
    return res;
}

TraceSizingResult ampacity_for_layer_a(
    double width_um,
    const KiCadStackup& stackup,
    std::string_view layer,
    bool is_outer,
    const CurrentSizingConfig& cfg) {
    const LayerCopperThickness lt =
        resolve_layer_copper_thickness_um(stackup, layer, is_outer, cfg.etch_finish_factor);
    if (!lt.valid) {
        TraceSizingResult res;
        res.width_um = width_um;
        res.assumptions = init_assumptions(cfg, is_outer, 0.0, 0.0, lt.source, layer);
        res.unresolved_reason = lt.note;
        return res;
    }
    CurrentSizingConfig eff_cfg = cfg;
    std::optional<AdjacentPlaneCoupling> cpl_opt;
    if (cfg.enable_plane_coupling && cfg.model == SizingModel::Ipc2152Universal) {
        AdjacentPlaneCoupling cpl = resolve_adjacent_plane_coupling(
            stackup, layer, cfg.reference_plane_layers,
            cfg.adjacent_plane_distance_um, cfg.adjacent_plane_copper_um, cfg.adjacent_only);
        if (!cpl.resolved) {
            TraceSizingResult res;
            res.width_um = width_um;
            res.assumptions = init_assumptions(cfg, is_outer, lt.nominal_thickness_um,
                                               lt.finished_thickness_um, lt.source, layer);
            res.unresolved_reason = cpl.note;
            return res;
        }
        if (cpl.applied) {
            eff_cfg.adjacent_plane_distance_um = cpl.distance_um;
            eff_cfg.adjacent_plane_copper_um = cpl.plane_copper_um;
        } else {
            eff_cfg.enable_plane_coupling = false;
        }
        cpl_opt = std::move(cpl);
    }
    TraceSizingResult res = ampacity_a(width_um, lt.finished_thickness_um, is_outer, eff_cfg);
    res.assumptions.layer_name = lt.layer;
    res.assumptions.nominal_thickness_um = lt.nominal_thickness_um;
    res.assumptions.finished_thickness_um = lt.finished_thickness_um;
    res.assumptions.etch_finish_factor = lt.etch_finish_factor;
    res.assumptions.thickness_source = lt.source;
    res.assumptions.notes.push_back(lt.note);
    if (cpl_opt.has_value()) {
        res.assumptions.plane_coupling_factor = cpl_opt->ampacity_multiplier;
        res.assumptions.adjacent_plane_distance_um = cpl_opt->distance_um;
        res.assumptions.adjacent_plane_layer = cpl_opt->nearest_plane_layer;
        res.assumptions.plane_coupling_note = cpl_opt->note;
        if (!cpl_opt->applied) {
            res.assumptions.notes.push_back(cpl_opt->note);
        } else {
            for (std::string& n : res.assumptions.notes) {
                if (n.find("explicit distance=") != std::string::npos) {
                    n = cpl_opt->note;
                    break;
                }
            }
        }
    }
    return res;
}

BranchWidthStep compute_layer_width_steps(
    std::string_view net,
    double current_a,
    const KiCadStackup& stackup,
    const std::vector<LayerSpecInput>& layers,
    double nominal_width_um,
    double hard_floor_um,
    const CurrentSizingConfig& cfg,
    double units_per_um,
    std::string_view from_pin,
    std::string_view to_pin,
    bool is_aggregate) {
    BranchWidthStep out;
    out.net = std::string(net);
    out.from_pin = std::string(from_pin);
    out.to_pin = std::string(to_pin);
    out.current_a = current_a;
    out.temp_rise_c = cfg.delta_t_c;
    out.ambient_temp_c = cfg.ambient_temp_c;
    out.is_aggregate = is_aggregate;

    if (layers.empty()) {
        out.unresolved_reason = "at least one copper layer is required for width stepping";
        return out;
    }

    bool all_ok = true;
    double min_w = std::numeric_limits<double>::infinity();
    double max_w = 0.0;

    out.per_layer.reserve(layers.size());
    for (const LayerSpecInput& ls : layers) {
        LayerWidthStep step;
        step.layer_name = ls.layer_name;
        step.is_outer = ls.is_outer;

        const LayerCopperThickness lt =
            resolve_layer_copper_thickness_um(stackup, ls.layer_name, ls.is_outer, cfg.etch_finish_factor);
        step.thickness_source = lt.source;
        if (!lt.valid) {
            step.unresolved_reason = lt.note;
            if (out.unresolved_reason.empty()) out.unresolved_reason = ls.layer_name + ": " + lt.note;
            all_ok = false;
            out.per_layer.push_back(std::move(step));
            continue;
        }
        step.copper_thickness_um = lt.finished_thickness_um;

        const TraceSizingResult req =
            required_width_for_layer_um(current_a, stackup, ls.layer_name, ls.is_outer, cfg);
        step.plane_coupling_factor = req.assumptions.plane_coupling_factor;
        if (!req.resolved) {
            step.unresolved_reason = req.unresolved_reason;
            if (out.unresolved_reason.empty()) {
                out.unresolved_reason = ls.layer_name + ": " + req.unresolved_reason;
            }
            all_ok = false;
            out.per_layer.push_back(std::move(step));
            continue;
        }
        step.electrical_width_um = req.width_um;

        const WidthFloorResult wf =
            apply_width_floors_and_ses_ceil(nominal_width_um, hard_floor_um, req.width_um, units_per_um);
        if (!wf.resolved) {
            step.unresolved_reason = wf.unresolved_reason;
            if (out.unresolved_reason.empty()) {
                out.unresolved_reason = ls.layer_name + ": " + wf.unresolved_reason;
            }
            all_ok = false;
            out.per_layer.push_back(std::move(step));
            continue;
        }
        step.required_width_um = wf.encoded_um;

        const TraceSizingResult real_amp =
            ampacity_for_layer_a(wf.encoded_um, stackup, ls.layer_name, ls.is_outer, cfg);
        step.ampacity_a = real_amp.resolved ? real_amp.current_a : current_a;
        step.resolved = true;
        min_w = std::min(min_w, step.required_width_um);
        max_w = std::max(max_w, step.required_width_um);
        out.per_layer.push_back(std::move(step));
    }

    if (std::isfinite(min_w)) out.min_layer_width_um = min_w;
    out.max_layer_width_um = max_w;
    out.resolved = all_ok;
    return out;
}

TraceSizingResult empirical_fit_ampacity_a(
    double width_mm,
    double thickness_mm,
    double delta_t_c,
    double k,
    double ambient_temp_c) {
    CurrentSizingConfig cfg;
    cfg.model = SizingModel::EmpiricalFitItem17;
    cfg.delta_t_c = delta_t_c;
    cfg.ambient_temp_c = ambient_temp_c;
    cfg.empirical_k = k;
    return ampacity_a(width_mm * 1000.0, thickness_mm * 1000.0, true, cfg);
}

TraceSizingResult empirical_fit_required_width_mm(
    double current_a,
    double thickness_mm,
    double delta_t_c,
    double k,
    double ambient_temp_c) {
    CurrentSizingConfig cfg;
    cfg.model = SizingModel::EmpiricalFitItem17;
    cfg.delta_t_c = delta_t_c;
    cfg.ambient_temp_c = ambient_temp_c;
    cfg.empirical_k = k;
    return required_width_um(current_a, thickness_mm * 1000.0, true, cfg);
}

// ---------------------------------------------------------------------------
// Via-barrel ampacity and required via count
// ---------------------------------------------------------------------------

std::optional<double> resolve_via_barrel_span_um(
    const KiCadStackup& stackup,
    std::string_view from_layer,
    std::string_view to_layer) {
    if (!stackup.has_stackup) return std::nullopt;
    const StackupCopperLayer* ca = stackup.find_copper(from_layer);
    const StackupCopperLayer* cb = stackup.find_copper(to_layer);
    if (!ca || !cb || ca->stackup_index < 0 || cb->stackup_index < 0) return std::nullopt;
    if (ca->stackup_index == cb->stackup_index) return std::nullopt;

    const int lo = std::min(ca->stackup_index, cb->stackup_index);
    const int hi = std::max(ca->stackup_index, cb->stackup_index);
    if (!ca->thickness_um || !cb->thickness_um ||
        !is_finite_pos(*ca->thickness_um) || !is_finite_pos(*cb->thickness_um)) {
        return std::nullopt;
    }

    double total = 0.5 * (*ca->thickness_um + *cb->thickness_um);
    int die_count = 0;
    for (const auto& d : stackup.dielectrics) {
        if (d.stackup_index > lo && d.stackup_index < hi) {
            if (!d.thickness_um || !is_finite_pos(*d.thickness_um)) return std::nullopt;
            total += *d.thickness_um;
            ++die_count;
        }
    }
    if (die_count == 0) return std::nullopt;
    for (const auto& c : stackup.copper_layers) {
        if (c.stackup_index > lo && c.stackup_index < hi) {
            if (!c.thickness_um || !is_finite_pos(*c.thickness_um)) return std::nullopt;
            total += *c.thickness_um;
        }
    }
    return total;
}

ViaBarrelSpec make_via_barrel_spec(
    const KiCadStackup& stackup,
    std::string_view from_layer,
    std::string_view to_layer,
    double drill_um,
    double plating_thickness_um) {
    ViaBarrelSpec spec;
    spec.drill_um = drill_um;
    spec.plating_thickness_um = plating_thickness_um;
    spec.from_layer = std::string(from_layer);
    spec.to_layer = std::string(to_layer);

    if (const auto span = resolve_via_barrel_span_um(stackup, from_layer, to_layer)) {
        spec.barrel_span_length_um = *span;
        spec.span_source = ThicknessSource::Stackup;
        return spec;
    }
    if (stackup.board_thickness_um && is_finite_pos(*stackup.board_thickness_um)) {
        spec.barrel_span_length_um = *stackup.board_thickness_um;
        spec.span_source = ThicknessSource::Stackup;
        return spec;
    }
    spec.barrel_span_length_um = kDefaultBoardThicknessUm;
    spec.span_source = ThicknessSource::DefaultFallback;
    return spec;
}

ViaBarrelAmpacityResult via_barrel_ampacity_a(
    const ViaBarrelSpec& spec,
    const CurrentSizingConfig& cfg) {
    ViaBarrelAmpacityResult res;
    res.barrel_span_length_um = spec.barrel_span_length_um;
    res.span_source = spec.span_source;

    CurrentSizingConfig via_cfg = cfg;
    via_cfg.model = SizingModel::Ipc2152Universal;
    res.assumptions = init_assumptions(
        via_cfg, false, spec.plating_thickness_um, spec.plating_thickness_um,
        spec.span_source, spec.from_layer.empty() ? "via_barrel" : (spec.from_layer + "->" + spec.to_layer));

    if (!is_finite_pos(spec.drill_um) ||
        spec.drill_um < kMinViaDrillUm || spec.drill_um > kMaxViaDrillUm) {
        std::ostringstream os;
        os << "via drill_um " << spec.drill_um << " um is outside valid range ["
           << kMinViaDrillUm << ", " << kMaxViaDrillUm << "] um";
        res.unresolved_reason = os.str();
        return res;
    }
    if (!is_finite_pos(spec.plating_thickness_um) ||
        spec.plating_thickness_um < kMinViaPlatingUm ||
        spec.plating_thickness_um > kMaxViaPlatingUm) {
        std::ostringstream os;
        os << "via plating_thickness_um " << spec.plating_thickness_um
           << " um is outside valid range [" << kMinViaPlatingUm << ", " << kMaxViaPlatingUm << "] um";
        res.unresolved_reason = os.str();
        return res;
    }
    if (!is_finite_pos(spec.barrel_span_length_um) ||
        spec.barrel_span_length_um < kMinViaSpanUm ||
        spec.barrel_span_length_um > kMaxViaSpanUm) {
        std::ostringstream os;
        os << "via barrel_span_length_um " << spec.barrel_span_length_um
           << " um is outside valid range [" << kMinViaSpanUm << ", " << kMaxViaSpanUm << "] um";
        res.unresolved_reason = os.str();
        return res;
    }

    // Validate thermal config using a valid nominal copper thickness range for plating checks.
    CurrentSizingConfig check_cfg = via_cfg;
    check_cfg.valid_range.min_thickness_um = std::min(check_cfg.valid_range.min_thickness_um, kMinViaPlatingUm);
    double rho = 0.0;
    if (!validate_thermal_and_config(check_cfg, false, spec.plating_thickness_um, res.unresolved_reason, rho)) {
        return res;
    }

    // For a full copper bore, use the same solid disk as the DC model.
    if (spec.copper_filled && spec.drill_um <= 2.0 * spec.plating_thickness_um) {
        res.unresolved_reason = "The plating leaves no bore for copper fill.";
        return res;
    }
    const double area_um2 = spec.copper_filled ? 0.25 * kPi * spec.drill_um * spec.drill_um
                                             : kPi * spec.drill_um * spec.plating_thickness_um;
    const double area_mil2 = area_um2 / (kUmPerMil * kUmPerMil);
    if (area_mil2 < via_cfg.valid_range.min_area_mil2 ||
        area_mil2 > via_cfg.valid_range.max_area_mil2) {
        std::ostringstream os;
        os << "via barrel cross-section " << area_mil2
           << " mil^2 is outside IPC-2152 valid range ["
           << via_cfg.valid_range.min_area_mil2 << ", " << via_cfg.valid_range.max_area_mil2 << "] mil^2";
        res.unresolved_reason = os.str();
        return res;
    }

    // Conservative length derating for barrels longer than the 1.6 mm IPC-2152 reference board;
    // shorter barrels keep 1.0 (never over-credited without 3D thermal simulation).
    const double len_factor = (spec.barrel_span_length_um > kDefaultBoardThicknessUm)
                                  ? std::sqrt(kDefaultBoardThicknessUm / spec.barrel_span_length_um)
                                  : 1.0;

    const double base_ampacity = kIpc2152UniversalK * via_cfg.inner_cooling_factor *
                                 std::pow(via_cfg.delta_t_c, kIpc2152UniversalDeltaTExp) *
                                 std::pow(area_mil2, kIpc2152UniversalAreaExp);
    const double ampacity = base_ampacity * len_factor;

    const double area_m2 = area_um2 * 1e-12;
    const double length_m = spec.barrel_span_length_um * 1e-6;
    const double r_ohm = rho * length_m / area_m2;

    res.resolved = true;
    res.ampacity_a = ampacity;
    res.barrel_area_mm2 = area_um2 * 1e-6;
    res.barrel_area_mil2 = area_mil2;
    res.length_derating_factor = len_factor;
    res.resistivity_ohm_m = rho;
    res.barrel_resistance_ohm = r_ohm;
    res.barrel_loss_w = ampacity * ampacity * r_ohm;
    res.barrel_voltage_drop_v = ampacity * r_ohm;
    res.assumptions.copper_resistivity_ohm_m = rho;
    res.assumptions.notes.push_back(
        spec.copper_filled ? "The copper fills the full bore. The disk area includes the wall." :
        "Via barrel area uses conservative thin-wall cylinder pi * drill_um * plating_thickness_um; "
        "internal cooling factor applied; span > 1600 um derated by sqrt(1600 / span_um).");
    if (spec.span_source == ThicknessSource::DefaultFallback) {
        res.assumptions.notes.push_back(
            "Via barrel span used default fallback 1600 um because KiCadStackup omitted span/board thickness.");
    }
    return res;
}

ViaCountResult required_via_count(
    double current_a,
    const ViaBarrelSpec& spec,
    const CurrentSizingConfig& cfg,
    double parallel_sharing_factor) {
    ViaCountResult out;
    out.parallel_sharing_factor = parallel_sharing_factor;
    out.single_via = via_barrel_ampacity_a(spec, cfg);

    if (!is_finite_pos(current_a)) {
        out.unresolved_reason = "current_a must be finite and strictly positive";
        return out;
    }
    if (current_a < cfg.valid_range.min_current_a || current_a > cfg.valid_range.max_current_a) {
        std::ostringstream os;
        os << "current_a " << current_a << " A is outside valid range ["
           << cfg.valid_range.min_current_a << ", " << cfg.valid_range.max_current_a << "] A";
        out.unresolved_reason = os.str();
        return out;
    }
    if (!is_finite_pos(parallel_sharing_factor) || parallel_sharing_factor > 1.0) {
        out.unresolved_reason = "parallel_sharing_factor must be finite and in (0, 1.0]";
        return out;
    }
    if (!out.single_via.resolved) {
        out.unresolved_reason = out.single_via.unresolved_reason;
        return out;
    }

    const double effective = out.single_via.ampacity_a * parallel_sharing_factor;
    const double ratio = current_a / effective;
    if (!std::isfinite(ratio) || ratio > 10000.0) {
        out.unresolved_reason = "required via count exceeds practical bound (10000)";
        return out;
    }

    const int n = std::max(1, static_cast<int>(std::ceil(ratio - 1e-12)));
    out.resolved = true;
    out.required_vias = n;
    out.per_via_ampacity_a = out.single_via.ampacity_a;
    out.effective_per_via_ampacity_a = effective;
    out.total_capacity_a = static_cast<double>(n) * effective;
    return out;
}

// ---------------------------------------------------------------------------
// Thermal-spoke, pour-neck, and plane-vs-trace preference helpers
// ---------------------------------------------------------------------------

SpokeGroupCapacityResult spoke_group_capacity_a(
    const std::vector<double>& connected_spoke_widths_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg,
    double sharing_factor) {
    SpokeGroupCapacityResult out;
    out.sharing_factor = sharing_factor;
    out.assumptions = init_assumptions(
        cfg, is_outer, finished_thickness_um, finished_thickness_um,
        ThicknessSource::ExplicitOverride, {});

    if (!is_finite_pos(sharing_factor) || sharing_factor > 1.0) {
        out.unresolved_reason = "sharing_factor must be finite and in (0, 1.0]";
        return out;
    }

    double rho = 0.0;
    if (!validate_thermal_and_config(cfg, is_outer, finished_thickness_um, out.unresolved_reason, rho)) {
        return out;
    }
    out.assumptions.copper_resistivity_ohm_m = rho;

    if (connected_spoke_widths_um.empty()) {
        out.resolved = true;
        out.connected_spoke_count = 0;
        out.assumptions.notes.push_back("0 connected thermal spokes: pad is isolated from pour (0 A capacity).");
        return out;
    }

    double total_w = 0.0;
    double sum_indiv = 0.0;
    double min_indiv = std::numeric_limits<double>::infinity();
    for (double w : connected_spoke_widths_um) {
        if (!is_finite_pos(w)) {
            out.unresolved_reason = "every connected spoke width must be finite and strictly positive";
            return out;
        }
        const TraceSizingResult single = ampacity_a(w, finished_thickness_um, is_outer, cfg);
        if (!single.resolved) {
            out.unresolved_reason = "spoke width check failed: " + single.unresolved_reason;
            return out;
        }
        total_w += w;
        sum_indiv += single.current_a;
        min_indiv = std::min(min_indiv, single.current_a);
    }

    const TraceSizingResult agg = ampacity_a(total_w, finished_thickness_um, is_outer, cfg);
    if (!agg.resolved) {
        out.unresolved_reason = "aggregate spoke width check failed: " + agg.unresolved_reason;
        return out;
    }

    out.resolved = true;
    out.connected_spoke_count = static_cast<int>(connected_spoke_widths_um.size());
    out.total_spoke_width_um = total_w;
    out.total_cross_section_mm2 = (total_w * finished_thickness_um) * 1e-6;
    out.single_spoke_min_capacity_a = min_indiv;
    out.aggregate_equivalent_capacity_a = agg.current_a;
    out.conservative_capacity_a = agg.current_a * sharing_factor;
    out.sum_individual_upper_bound_a = sum_indiv;
    out.assumptions.notes.push_back(
        "conservative_capacity_a uses combined-width single-strip ampacity * sharing_factor; "
        "sum_individual_upper_bound_a is an upper bound (demand above it establishes a shortfall).");
    return out;
}

SpokeGroupCapacityResult spoke_group_capacity_a(
    int connected_spoke_count,
    double spoke_width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg,
    double sharing_factor) {
    if (connected_spoke_count < 0) {
        SpokeGroupCapacityResult out;
        out.sharing_factor = sharing_factor;
        out.assumptions = init_assumptions(
            cfg, is_outer, finished_thickness_um, finished_thickness_um,
            ThicknessSource::ExplicitOverride, {});
        out.unresolved_reason = "connected_spoke_count must be non-negative";
        return out;
    }
    if (connected_spoke_count > 64) {
        SpokeGroupCapacityResult out;
        out.sharing_factor = sharing_factor;
        out.assumptions = init_assumptions(
            cfg, is_outer, finished_thickness_um, finished_thickness_um,
            ThicknessSource::ExplicitOverride, {});
        out.unresolved_reason = "connected_spoke_count exceeds supported limit (64)";
        return out;
    }
    std::vector<double> widths(static_cast<std::size_t>(connected_spoke_count), spoke_width_um);
    return spoke_group_capacity_a(widths, finished_thickness_um, is_outer, cfg, sharing_factor);
}

PourNeckCapacityResult pour_neck_capacity_a(
    double neck_width_um,
    double finished_thickness_um,
    bool is_outer,
    const CurrentSizingConfig& cfg,
    double neck_length_um) {
    PourNeckCapacityResult out;
    out.neck_width_um = neck_width_um;
    out.neck_length_um = neck_length_um;
    out.assumptions = init_assumptions(
        cfg, is_outer, finished_thickness_um, finished_thickness_um,
        ThicknessSource::ExplicitOverride, {});

    if (!is_finite_nonneg(neck_length_um)) {
        out.unresolved_reason = "neck_length_um must be finite and non-negative";
        return out;
    }

    const TraceSizingResult strip = ampacity_a(neck_width_um, finished_thickness_um, is_outer, cfg);
    if (!strip.resolved) {
        out.unresolved_reason = strip.unresolved_reason;
        out.assumptions = strip.assumptions;
        return out;
    }

    out.resolved = true;
    out.cross_section_mm2 = strip.cross_section_mm2;
    out.cross_section_mil2 = strip.cross_section_mil2;
    out.capacity_a = strip.current_a;
    out.resistance_ohm_per_m = strip.resistance_ohm_per_m;
    out.neck_resistance_ohm = (neck_length_um > 0.0)
                                  ? (strip.resistance_ohm_per_m * (neck_length_um * 1e-6))
                                  : 0.0;
    out.assumptions = strip.assumptions;
    out.assumptions.notes.push_back(
        "Pour neck capacity evaluates an uninterrupted single-layer strip of width neck_width_um; "
        "multi-bridge cuts and parallel layers must be assessed separately.");
    return out;
}

PlanePreferenceResult should_prefer_plane(
    const PlanePreferenceInput& input,
    const PlanePreferenceThresholds& thresholds) {
    PlanePreferenceResult out;

    if (!is_finite_nonneg(input.max_branch_current_a) ||
        !is_finite_nonneg(input.required_trace_width_um) ||
        !is_finite_pos(input.board_default_width_um)) {
        out.unresolved_reason = "current/width inputs must be finite (default width strictly positive)";
        return out;
    }
    if (!is_finite_pos(thresholds.width_threshold_um) ||
        !is_finite_pos(thresholds.current_threshold_a) ||
        !is_finite_pos(thresholds.width_ratio_threshold) ||
        thresholds.fanout_pad_threshold < 2 ||
        thresholds.min_pads_for_current_pour < 2) {
        out.unresolved_reason = "plane preference thresholds must be positive and valid";
        return out;
    }
    if (input.pad_count < 2) {
        out.unresolved_reason = "pad_count must be at least 2 to evaluate trace vs plane preference";
        return out;
    }
    if (input.same_layer_pad_count > input.pad_count) {
        out.unresolved_reason = "same_layer_pad_count cannot exceed pad_count";
        return out;
    }

    const int served_same_layer =
        (input.same_layer_pad_count >= 0) ? input.same_layer_pad_count : input.pad_count;
    out.estimated_joins_saved = std::max(0, served_same_layer - 1);

    const bool wide_absolute = input.required_trace_width_um >= thresholds.width_threshold_um;
    const bool wide_relative =
        input.required_trace_width_um >= thresholds.width_ratio_threshold * input.board_default_width_um;
    const bool high_current = input.max_branch_current_a >= thresholds.current_threshold_a;

    out.triggered_by_current_width =
        (input.pad_count >= thresholds.min_pads_for_current_pour) &&
        (wide_absolute || wide_relative || high_current);
    out.triggered_by_fanout = (served_same_layer >= thresholds.fanout_pad_threshold);
    out.prefer_plane = out.triggered_by_current_width || out.triggered_by_fanout;
    out.resolved = true;

    std::ostringstream os;
    if (out.prefer_plane) {
        os << "prefer plane/pour (";
        bool first = true;
        if (out.triggered_by_current_width) {
            os << "current=" << input.max_branch_current_a << " A, required_width="
               << input.required_trace_width_um << " um vs default=" << input.board_default_width_um << " um";
            first = false;
        }
        if (out.triggered_by_fanout) {
            if (!first) os << "; ";
            os << "fanout=" << served_same_layer << " same-layer pads >= "
               << thresholds.fanout_pad_threshold << ", saves " << out.estimated_joins_saved << " trace joins";
        }
        os << ")";
    } else {
        os << "prefer trace (current=" << input.max_branch_current_a
           << " A, required_width=" << input.required_trace_width_um
           << " um, same_layer_pads=" << served_same_layer << ")";
    }
    out.reason = os.str();
    return out;
}

// ---------------------------------------------------------------------------
// CLI / file current specification parsers (Step W3)
// ---------------------------------------------------------------------------

namespace {

std::string trim_ascii(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

bool parse_strict_double(std::string_view sv, double& out) {
    const std::string s = trim_ascii(sv);
    if (s.empty()) return false;
    char* end = nullptr;
    const double val = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size() || !std::isfinite(val)) return false;
    out = val;
    return true;
}

bool parse_current_value_expr(std::string_view expr, double& current_a, double& temp_rise_c, std::string& error) {
    const std::string s = trim_ascii(expr);
    if (s.empty()) {
        error = "empty current value (expected e.g. 3.0A or 5.0A@20C)";
        return false;
    }
    const std::size_t at_pos = s.find('@');
    std::string cur_part = trim_ascii(at_pos == std::string::npos ? std::string_view(s) : std::string_view(s).substr(0, at_pos));
    if (!cur_part.empty() && (cur_part.back() == 'A' || cur_part.back() == 'a')) {
        cur_part.pop_back();
    }
    double amps = 0.0;
    if (!parse_strict_double(cur_part, amps) || amps <= 0.0) {
        error = "invalid current magnitude '" + s + "' (must be finite and > 0 A)";
        return false;
    }
    double dt = 0.0;
    if (at_pos != std::string::npos) {
        std::string dt_part = trim_ascii(std::string_view(s).substr(at_pos + 1));
        if (!dt_part.empty() && (dt_part.back() == 'C' || dt_part.back() == 'c' || dt_part.back() == 'K' || dt_part.back() == 'k')) {
            dt_part.pop_back();
        }
        if (!parse_strict_double(dt_part, dt) || dt < 1.0 || dt > 100.0) {
            error = "invalid temperature rise in '" + s + "' (must be between 1 and 100 C)";
            return false;
        }
    }
    current_a = amps;
    temp_rise_c = dt;
    return true;
}

// Minimal strict JSON DOM for --currents-file (deterministic, zero external dependencies).
// Uses parallel key/value vectors rather than vector<pair<string, MiniJson>> because C++17
// guarantees std::vector<T> supports incomplete T, whereas std::pair<K, T> instantiates T eagerly.
struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool bval = false;
    double nval = 0.0;
    std::string sval;
    std::vector<MiniJson> arr;
    std::vector<std::string> obj_keys;
    std::vector<MiniJson> obj_vals;

    const MiniJson* find(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (std::size_t i = 0; i < obj_keys.size() && i < obj_vals.size(); ++i) {
            if (obj_keys[i] == key) return &obj_vals[i];
        }
        return nullptr;
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string_view s) : s_(s) {}

    bool parse_root(MiniJson& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) return false;
        skip_ws();
        if (pos_ != s_.size()) {
            err = "unexpected trailing characters in JSON at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    std::string_view s_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool parse_value(MiniJson& out, std::string& err) {
        skip_ws();
        if (pos_ >= s_.size()) {
            err = "unexpected end of JSON";
            return false;
        }
        const char c = s_[pos_];
        if (c == '{') return parse_object(out, err);
        if (c == '[') return parse_array(out, err);
        if (c == '"') {
            out = MiniJson{};
            out.kind = MiniJson::Kind::String;
            return parse_string(out.sval, err);
        }
        if (c == 't' && s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Bool;
            out.bval = true;
            return true;
        }
        if (c == 'f' && s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Bool;
            out.bval = false;
            return true;
        }
        if (c == 'n' && s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number(out, err);
        }
        err = std::string("unexpected token '") + c + "' in JSON at byte " + std::to_string(pos_);
        return false;
    }

    static bool parse_hex4(std::string_view s, std::size_t pos, std::uint32_t& out) {
        if (pos + 4 > s.size()) return false;
        std::uint32_t val = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const char h = s[pos + i];
            std::uint32_t d = 0;
            if (h >= '0' && h <= '9') d = static_cast<std::uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') d = static_cast<std::uint32_t>(10 + (h - 'a'));
            else if (h >= 'A' && h <= 'F') d = static_cast<std::uint32_t>(10 + (h - 'A'));
            else return false;
            val = (val << 4) | d;
        }
        out = val;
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

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            err = "expected '\"' in JSON";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) {
                    err = "unterminated escape in JSON string";
                    return false;
                }
                const char e = s_[pos_++];
                switch (e) {
                    case '"': case '\\': case '/': out.push_back(e); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        std::uint32_t u1 = 0;
                        if (!parse_hex4(s_, pos_, u1)) {
                            err = "invalid \\uXXXX escape in JSON string";
                            return false;
                        }
                        pos_ += 4;
                        std::uint32_t cp = u1;
                        if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                            if (pos_ + 6 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                                err = "unpaired high surrogate in JSON string";
                                return false;
                            }
                            std::uint32_t u2 = 0;
                            if (!parse_hex4(s_, pos_ + 2, u2) || u2 < 0xDC00u || u2 > 0xDFFFu) {
                                err = "invalid low surrogate in JSON string";
                                return false;
                            }
                            pos_ += 6;
                            cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                        } else if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
                            err = "unpaired low surrogate in JSON string";
                            return false;
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        err = "unsupported escape sequence in JSON string";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "unterminated JSON string";
        return false;
    }

    bool parse_number(MiniJson& out, std::string& err) {
        const std::size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        double val = 0.0;
        if (!parse_strict_double(s_.substr(start, pos_ - start), val)) {
            err = "invalid JSON number at byte " + std::to_string(start);
            return false;
        }
        out = MiniJson{};
        out.kind = MiniJson::Kind::Number;
        out.nval = val;
        return true;
    }

    bool parse_array(MiniJson& out, std::string& err) {
        ++pos_;  // '['
        out = MiniJson{};
        out.kind = MiniJson::Kind::Array;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            MiniJson elem;
            if (!parse_value(elem, err)) return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            err = "expected ',' or ']' in JSON array at byte " + std::to_string(pos_);
            return false;
        }
    }

    bool parse_object(MiniJson& out, std::string& err) {
        ++pos_;  // '{'
        out = MiniJson{};
        out.kind = MiniJson::Kind::Object;
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                err = "expected ':' after JSON object key '" + key + "'";
                return false;
            }
            ++pos_;
            MiniJson val;
            if (!parse_value(val, err)) return false;
            out.obj_keys.push_back(std::move(key));
            out.obj_vals.push_back(std::move(val));
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            err = "expected ',' or '}' in JSON object at byte " + std::to_string(pos_);
            return false;
        }
    }
};

}  // namespace

bool parse_net_current_spec(
    std::string_view spec,
    NetCurrentSpec& out,
    std::string& error) {
    const std::string trimmed = trim_ascii(spec);
    if (trimmed.empty()) {
        error = "empty net current specification (expected NET:CURRENT[A][@DELTAT[C]])";
        return false;
    }
    const std::size_t colon = trimmed.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= trimmed.size()) {
        error = "invalid net current specification '" + trimmed + "' (expected NET:CURRENT[A][@DELTAT[C]], e.g. +5V:3.0A)";
        return false;
    }
    const std::string net = trim_ascii(std::string_view(trimmed).substr(0, colon));
    if (net.empty()) {
        error = "empty net name in '" + trimmed + "'";
        return false;
    }
    double amps = 0.0;
    double dt = 0.0;
    if (!parse_current_value_expr(std::string_view(trimmed).substr(colon + 1), amps, dt, error)) {
        return false;
    }
    out = NetCurrentSpec{};
    out.net = net;
    out.current_a = amps;
    out.temp_rise_c = dt;
    return true;
}

CurrentsFileResult parse_currents_json(std::string_view json_text) {
    CurrentsFileResult res;
    MiniJson root;
    MiniJsonParser parser(json_text);
    if (!parser.parse_root(root, res.error)) return res;
    if (root.kind != MiniJson::Kind::Object) {
        res.error = "currents JSON root must be an object";
        return res;
    }

    auto read_opt_temp = [&](const MiniJson* node, double lo, double hi, const char* label,
                             std::optional<double>& dst) -> bool {
        if (!node) return true;
        if (node->kind != MiniJson::Kind::Number || node->nval < lo || node->nval > hi) {
            std::ostringstream os;
            os << label << " must be a number in [" << lo << ", " << hi << "]";
            res.error = os.str();
            return false;
        }
        dst = node->nval;
        return true;
    };

    const bool has_structured =
        root.find("nets") != nullptr || root.find("connections") != nullptr ||
        root.find("temp_rise_c") != nullptr || root.find("ambient_temp_c") != nullptr;

    if (has_structured) {
        if (!read_opt_temp(root.find("temp_rise_c"), 1.0, 100.0, "temp_rise_c", res.default_temp_rise_c)) return res;
        if (!read_opt_temp(root.find("ambient_temp_c"), -40.0, 125.0, "ambient_temp_c", res.ambient_temp_c)) return res;
    }

    const double base_ambient = res.ambient_temp_c.value_or(kDefaultAmbientTC);
    const double base_dt = res.default_temp_rise_c.value_or(0.0);

    auto parse_net_entry = [&](const std::string& net_name, const MiniJson& val) -> bool {
        if (net_name.empty()) {
            res.error = "net name in currents JSON must be non-empty";
            return false;
        }
        NetCurrentSpec spec;
        spec.net = net_name;
        spec.temp_rise_c = base_dt;
        spec.ambient_temp_c = base_ambient;
        if (val.kind == MiniJson::Kind::Number) {
            if (!is_finite_pos(val.nval)) {
                res.error = "current for net '" + net_name + "' must be positive";
                return false;
            }
            spec.current_a = val.nval;
        } else if (val.kind == MiniJson::Kind::String) {
            double dt = 0.0;
            if (!parse_current_value_expr(val.sval, spec.current_a, dt, res.error)) return false;
            if (dt > 0.0) spec.temp_rise_c = dt;
        } else if (val.kind == MiniJson::Kind::Object) {
            const MiniJson* ca = val.find("current_a");
            if (!ca || ca->kind != MiniJson::Kind::Number || !is_finite_pos(ca->nval)) {
                res.error = "net '" + net_name + "' object requires positive numeric current_a";
                return false;
            }
            spec.current_a = ca->nval;
            std::optional<double> dt_opt, amb_opt;
            if (!read_opt_temp(val.find("temp_rise_c"), 1.0, 100.0, "temp_rise_c", dt_opt)) return false;
            if (!read_opt_temp(val.find("ambient_temp_c"), -40.0, 125.0, "ambient_temp_c", amb_opt)) return false;
            if (dt_opt) spec.temp_rise_c = *dt_opt;
            if (amb_opt) spec.ambient_temp_c = *amb_opt;
        } else {
            res.error = "unsupported value type for net '" + net_name + "'";
            return false;
        }
        res.specs.push_back(std::move(spec));
        return true;
    };

    if (has_structured) {
        if (const MiniJson* nets_node = root.find("nets")) {
            if (nets_node->kind != MiniJson::Kind::Object) {
                res.error = "'nets' field must be an object";
                return res;
            }
            for (std::size_t i = 0; i < nets_node->obj_keys.size() && i < nets_node->obj_vals.size(); ++i) {
                if (!parse_net_entry(nets_node->obj_keys[i], nets_node->obj_vals[i])) return res;
            }
        }
        if (const MiniJson* conns_node = root.find("connections")) {
            if (conns_node->kind != MiniJson::Kind::Array) {
                res.error = "'connections' field must be an array";
                return res;
            }
            for (const MiniJson& item : conns_node->arr) {
                if (item.kind != MiniJson::Kind::Object) {
                    res.error = "each entry in 'connections' must be an object";
                    return res;
                }
                const MiniJson* net_f = item.find("net");
                const MiniJson* cur_f = item.find("current_a");
                if (!net_f || net_f->kind != MiniJson::Kind::String || net_f->sval.empty()) {
                    res.error = "connection entry requires non-empty string 'net'";
                    return res;
                }
                if (!cur_f || cur_f->kind != MiniJson::Kind::Number || !is_finite_pos(cur_f->nval)) {
                    res.error = "connection entry for '" + net_f->sval + "' requires positive numeric 'current_a'";
                    return res;
                }
                NetCurrentSpec spec;
                spec.net = net_f->sval;
                spec.current_a = cur_f->nval;
                spec.temp_rise_c = base_dt;
                spec.ambient_temp_c = base_ambient;
                if (const MiniJson* from_f = item.find("from"); from_f && from_f->kind == MiniJson::Kind::String) {
                    spec.from_pin = from_f->sval;
                }
                if (const MiniJson* to_f = item.find("to"); to_f && to_f->kind == MiniJson::Kind::String) {
                    spec.to_pin = to_f->sval;
                }
                std::optional<double> dt_opt, amb_opt;
                if (!read_opt_temp(item.find("temp_rise_c"), 1.0, 100.0, "temp_rise_c", dt_opt)) return res;
                if (!read_opt_temp(item.find("ambient_temp_c"), -40.0, 125.0, "ambient_temp_c", amb_opt)) return res;
                if (dt_opt) spec.temp_rise_c = *dt_opt;
                if (amb_opt) spec.ambient_temp_c = *amb_opt;
                res.specs.push_back(std::move(spec));
            }
        }
    } else {
        for (std::size_t i = 0; i < root.obj_keys.size() && i < root.obj_vals.size(); ++i) {
            if (!parse_net_entry(root.obj_keys[i], root.obj_vals[i])) return res;
        }
    }

    res.ok = true;
    return res;
}

}  // namespace kr
