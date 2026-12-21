// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_contacts.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>

namespace kr {

namespace {

bool is_finite_pos(double v) {
    return std::isfinite(v) && v > 0.0;
}

bool is_finite_nonneg(double v) {
    return std::isfinite(v) && v >= 0.0;
}

bool is_valid_temp_c(double t) {
    return std::isfinite(t) && (t + 273.15) > 0.0;
}

bool is_valid_resistance_unit(std::string_view u) {
    return u == "K/W" || u == "C/W";
}

bool is_valid_thickness_unit(std::string_view u) {
    return u == "mm";
}

bool is_valid_conductivity_unit(std::string_view u) {
    return u == "W/(m*K)" || u == "W/mK" || u == "W/(m*C)";
}

bool is_valid_area_unit(std::string_view u) {
    return u == "mm2" || u == "mm^2";
}

bool is_valid_power_unit(std::string_view u) {
    return u == "W";
}

bool is_valid_temp_unit(std::string_view u) {
    return u == "C";
}

void push_error(
    std::vector<ThermalContactDiagnostic>& diagnostics,
    std::string& error,
    ThermalContactDiagCode code,
    const std::string& subject_id,
    const std::string& message) {
    diagnostics.push_back({code, ThermalContactSeverity::Error, subject_id, message});
    if (error.empty()) error = message;
}

std::string json_escape(std::string_view s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (c < 0x20) {
                    o << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                      << static_cast<int>(c) << std::dec;
                } else {
                    o << static_cast<char>(c);
                }
                break;
        }
    }
    o << '"';
    return o.str();
}

std::string json_num(double v, int prec = 9) {
    if (!std::isfinite(v)) return "null";
    if (v == 0.0) v = 0.0;  // Normalize negative zero.
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(prec) << v;
    return o.str();
}

void write_opt_num(std::ostringstream& o, const std::optional<double>& v) {
    if (v.has_value()) {
        o << json_num(*v);
    } else {
        o << "null";
    }
}

}  // namespace

const char* thermal_contact_target_label(ThermalContactTarget target) noexcept {
    switch (target) {
        case ThermalContactTarget::CaseTop: return "case_top";
        case ThermalContactTarget::BoardRegion: return "board_region";
    }
    return "case_top";
}

const char* thermal_sink_type_label(ThermalSinkKind kind) noexcept {
    switch (kind) {
        case ThermalSinkKind::RatedHeatsink: return "rated_heatsink";
        case ThermalSinkKind::LumpedChassis: return "lumped_chassis";
    }
    return "rated_heatsink";
}

const char* thermal_contact_severity_label(ThermalContactSeverity severity) noexcept {
    switch (severity) {
        case ThermalContactSeverity::Warning: return "warning";
        case ThermalContactSeverity::Error: return "error";
    }
    return "warning";
}

const char* thermal_contact_code_name(ThermalContactDiagCode code) noexcept {
    switch (code) {
        case ThermalContactDiagCode::Unconfirmed: return "thermal_contact.unconfirmed";
        case ThermalContactDiagCode::GapBlocked: return "thermal_contact.gap_blocked";
        case ThermalContactDiagCode::ZeroOverlap: return "thermal_contact.zero_overlap";
        case ThermalContactDiagCode::PartialOverlap: return "thermal_contact.partial_overlap";
        case ThermalContactDiagCode::UncertainGeometry: return "thermal_contact.uncertain_geometry";
        case ThermalContactDiagCode::CurveExtrapolated: return "thermal_contact.curve_extrapolated";
        case ThermalContactDiagCode::LumpedChassisLimit: return "thermal_contact.lumped_chassis_limit";
        case ThermalContactDiagCode::InvalidUnits: return "thermal_contact.invalid_units";
        case ThermalContactDiagCode::InvalidParameter: return "thermal_contact.invalid_parameter";
        case ThermalContactDiagCode::AirflowDeferred: return "thermal_contact.airflow_deferred";
        case ThermalContactDiagCode::MissingTarget: return "thermal_contact.missing_target";
    }
    return "thermal_contact.invalid_parameter";
}

bool validate_thermal_contacts(
    const ThermalContactsConfig& cfg,
    double board_ambient_c,
    int num_layers,
    std::vector<ThermalContactDiagnostic>& diagnostics,
    std::string& error) {
    error.clear();
    if (cfg.empty()) return true;

    if (!is_valid_temp_c(board_ambient_c)) {
        push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                   "board", "board ambient temperature must be finite and above absolute zero");
        return false;
    }
    if (num_layers <= 0) {
        push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                   "board", "board must have at least one copper layer");
        return false;
    }
    if (cfg.max_curve_rounds < 1 || !is_finite_pos(cfg.curve_rel_tol)) {
        push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                   "config", "sink curve round limit and tolerance must be positive");
        return false;
    }

    std::set<std::string> sink_ids;
    for (std::size_t i = 0; i < cfg.sinks.size(); ++i) {
        const auto& sink = cfg.sinks[i];
        const std::string sid = sink.id.empty() ? ("sink_" + std::to_string(i)) : sink.id;
        if (sink.id.empty()) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sid, "sink identifier must not be empty");
            return false;
        }
        if (!sink_ids.insert(sink.id).second) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "duplicate sink identifier: " + sink.id);
            return false;
        }
        if (!is_valid_power_unit(sink.power_unit) ||
            !is_valid_resistance_unit(sink.resistance_unit) ||
            !is_valid_temp_unit(sink.temp_unit)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidUnits,
                       sink.id,
                       "sink " + sink.id + " uses unsupported units (required: W, K/W, C)");
            return false;
        }
        if (!std::isfinite(sink.airflow_m_per_s) || sink.airflow_m_per_s < 0.0) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink airflow speed must be finite and non-negative");
            return false;
        }
        if (sink.airflow_m_per_s > 0.0) {
            push_error(diagnostics, error, ThermalContactDiagCode::AirflowDeferred,
                       sink.id,
                       "forced-airflow sink curves are deferred to Plan Item 154 for sink " + sink.id);
            return false;
        }
        if (sink.ambient_c.has_value() && !is_valid_temp_c(*sink.ambient_c)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink ambient temperature must be finite and above absolute zero");
            return false;
        }
        if (sink.enclosure_c.has_value() && !is_valid_temp_c(*sink.enclosure_c)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink enclosure temperature must be finite and above absolute zero");
            return false;
        }
        const bool has_const = sink.r_sa_k_per_w.has_value();
        const bool has_curve = !sink.r_sa_curve.empty();
        if (!has_const && !has_curve) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink " + sink.id + " must specify r_sa_k_per_w or r_sa_curve");
            return false;
        }
        if (has_const && has_curve) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink " + sink.id + " must not specify both constant r_sa and a curve");
            return false;
        }
        if (has_const && !is_finite_pos(*sink.r_sa_k_per_w)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       sink.id, "sink " + sink.id + " thermal resistance must be finite and positive");
            return false;
        }
        if (has_curve) {
            for (std::size_t k = 0; k < sink.r_sa_curve.size(); ++k) {
                const auto& pt = sink.r_sa_curve[k];
                if (!is_finite_nonneg(pt.power_w) || !is_finite_pos(pt.r_sa_k_per_w)) {
                    push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                               sink.id,
                               "sink " + sink.id + " curve point has invalid power or resistance");
                    return false;
                }
                if (k > 0 && !(pt.power_w > sink.r_sa_curve[k - 1].power_w)) {
                    push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                               sink.id,
                               "sink " + sink.id + " curve power points must increase strictly");
                    return false;
                }
            }
        }
        if (sink.kind == ThermalSinkKind::LumpedChassis) {
            diagnostics.push_back({
                ThermalContactDiagCode::LumpedChassisLimit,
                ThermalContactSeverity::Warning,
                sink.id,
                "chassis " + sink.id +
                    " is modeled as one isothermal node; wall spreading gradients are ignored",
            });
        }
    }

    std::set<std::string> contact_ids;
    for (std::size_t i = 0; i < cfg.contacts.size(); ++i) {
        const auto& c = cfg.contacts[i];
        const std::string cid = c.id.empty() ? ("contact_" + std::to_string(i)) : c.id;
        if (c.id.empty()) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       cid, "contact identifier must not be empty");
            return false;
        }
        if (!contact_ids.insert(c.id).second) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       c.id, "duplicate contact identifier: " + c.id);
            return false;
        }
        if (sink_ids.find(c.sink_id) == sink_ids.end()) {
            push_error(diagnostics, error, ThermalContactDiagCode::MissingTarget,
                       c.id, "contact " + c.id + " references unknown sink " + c.sink_id);
            return false;
        }
        if (!is_valid_resistance_unit(c.resistance_unit) ||
            !is_valid_thickness_unit(c.thickness_unit) ||
            !is_valid_conductivity_unit(c.conductivity_unit) ||
            !is_valid_area_unit(c.area_unit)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidUnits,
                       c.id,
                       "contact " + c.id +
                           " uses unsupported units (required: K/W, mm, W/(m*K), mm2)");
            return false;
        }
        if (!is_finite_nonneg(c.gap_mm)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       c.id, "contact " + c.id + " gap must be finite and non-negative");
            return false;
        }
        if (c.overlap_area_mm2.has_value() && !is_finite_nonneg(*c.overlap_area_mm2)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       c.id, "contact " + c.id + " overlap area must be finite and non-negative");
            return false;
        }
        if (c.interface_r_k_per_w.has_value() && !is_finite_pos(*c.interface_r_k_per_w)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       c.id, "contact " + c.id + " interface resistance must be finite and positive");
            return false;
        }
        const bool any_tim = c.tim_thickness_mm.has_value() || c.tim_k_w_per_mk.has_value() ||
                             c.tim_area_mm2.has_value();
        if (any_tim) {
            if (!c.tim_thickness_mm.has_value() || !is_finite_pos(*c.tim_thickness_mm)) {
                push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                           c.id, "contact " + c.id + " TIM thickness must be finite and positive");
                return false;
            }
            if (!c.tim_k_w_per_mk.has_value() || !is_finite_pos(*c.tim_k_w_per_mk)) {
                push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                           c.id, "contact " + c.id + " TIM conductivity must be finite and positive");
                return false;
            }
            if (c.tim_area_mm2.has_value() && !is_finite_pos(*c.tim_area_mm2)) {
                push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                           c.id, "contact " + c.id + " TIM area must be finite and positive");
                return false;
            }
        }
        if (!c.interface_r_k_per_w.has_value() && !any_tim) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       c.id, "contact " + c.id + " must specify interface resistance or TIM properties");
            return false;
        }
        if (c.target == ThermalContactTarget::CaseTop) {
            if (c.part_ref.empty()) {
                push_error(diagnostics, error, ThermalContactDiagCode::MissingTarget,
                           c.id, "case contact " + c.id + " must specify part_ref");
                return false;
            }
        } else {
            const bool is_outer = (c.layer == 0 || c.layer == num_layers - 1);
            if (!is_outer) {
                push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                           c.id, "board contact " + c.id + " must attach to an outer copper layer");
                return false;
            }
            if (c.region_um.empty() || !std::isfinite(c.region_um.x0) || !std::isfinite(c.region_um.x1) ||
                !std::isfinite(c.region_um.y0) || !std::isfinite(c.region_um.y1)) {
                push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                           c.id, "board contact " + c.id + " requires a valid non-empty region");
                return false;
            }
        }
    }
    return true;
}

bool thermal_contact_is_active(
    const ThermalContactSpec& contact,
    std::vector<ThermalContactDiagnostic>* diagnostics) {
    bool active = true;
    if (!contact.confirmed) {
        active = false;
        if (diagnostics != nullptr) {
            diagnostics->push_back({
                ThermalContactDiagCode::Unconfirmed,
                ThermalContactSeverity::Warning,
                contact.id,
                "contact " + contact.id + " is not confirmed; cooling credit is set to 0 W",
            });
        }
    }
    const bool unfilled_gap =
        (contact.gap_mm > 0.0) &&
        (!contact.gap_filled_by_tim || !contact.tim_thickness_mm.has_value() ||
         *contact.tim_thickness_mm < contact.gap_mm);
    if (contact.blocked || unfilled_gap) {
        active = false;
        if (diagnostics != nullptr) {
            diagnostics->push_back({
                ThermalContactDiagCode::GapBlocked,
                ThermalContactSeverity::Warning,
                contact.id,
                "contact " + contact.id +
                    " is blocked or has an unfilled air gap; cooling credit is set to 0 W",
            });
        }
    }
    if (contact.overlap_area_mm2.has_value() && *contact.overlap_area_mm2 == 0.0) {
        active = false;
        if (diagnostics != nullptr) {
            diagnostics->push_back({
                ThermalContactDiagCode::ZeroOverlap,
                ThermalContactSeverity::Warning,
                contact.id,
                "contact " + contact.id + " has zero overlap area; cooling credit is set to 0 W",
            });
        }
    }
    return active;
}

std::optional<double> compute_contact_interface_r_k_per_w(
    const ThermalContactSpec& contact,
    double fallback_area_mm2,
    std::vector<ThermalContactDiagnostic>& diagnostics,
    std::string& error) {
    double r_total = 0.0;
    bool has_path = false;

    if (contact.interface_r_k_per_w.has_value()) {
        if (!is_finite_pos(*contact.interface_r_k_per_w)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       contact.id, "contact " + contact.id + " interface resistance must be positive");
            return std::nullopt;
        }
        r_total += *contact.interface_r_k_per_w;
        has_path = true;
    }

    if (contact.tim_thickness_mm.has_value() || contact.tim_k_w_per_mk.has_value() ||
        contact.tim_area_mm2.has_value()) {
        if (!contact.tim_thickness_mm.has_value() || !is_finite_pos(*contact.tim_thickness_mm) ||
            !contact.tim_k_w_per_mk.has_value() || !is_finite_pos(*contact.tim_k_w_per_mk)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       contact.id, "contact " + contact.id + " TIM thickness and conductivity must be positive");
            return std::nullopt;
        }
        double area_mm2 = fallback_area_mm2;
        if (contact.tim_area_mm2.has_value()) {
            area_mm2 = *contact.tim_area_mm2;
        } else if (contact.overlap_area_mm2.has_value()) {
            area_mm2 = *contact.overlap_area_mm2;
        }
        if (!is_finite_pos(area_mm2)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       contact.id, "contact " + contact.id + " TIM contact area must be positive");
            return std::nullopt;
        }
        // R_tim = (t_mm * 1e-3 m) / (k * area_mm2 * 1e-6 m^2) = 1000 * t_mm / (k * area_mm2).
        const double r_tim = (1000.0 * (*contact.tim_thickness_mm)) / ((*contact.tim_k_w_per_mk) * area_mm2);
        if (!is_finite_pos(r_tim)) {
            push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                       contact.id, "contact " + contact.id + " TIM resistance is not finite");
            return std::nullopt;
        }
        r_total += r_tim;
        has_path = true;
    }

    if (!has_path || !is_finite_pos(r_total)) {
        push_error(diagnostics, error, ThermalContactDiagCode::InvalidParameter,
                   contact.id, "contact " + contact.id + " has no valid interface resistance");
        return std::nullopt;
    }
    return r_total;
}

ResolvedSinkCurveEval evaluate_sink_r_sa(
    const ThermalSinkSpec& sink,
    double heat_w) {
    ResolvedSinkCurveEval ev;
    if (sink.r_sa_k_per_w.has_value()) {
        ev.r_sa_k_per_w = *sink.r_sa_k_per_w;
        ev.is_curve = false;
        return ev;
    }
    ev.is_curve = true;
    const auto& pts = sink.r_sa_curve;
    if (pts.empty()) return ev;
    ev.q_min_w = pts.front().power_w;
    ev.q_max_w = pts.back().power_w;

    const double q = std::isfinite(heat_w) ? heat_w : 0.0;
    const double eps = 1e-8 * std::max({1.0, std::abs(ev.q_min_w), std::abs(ev.q_max_w)});
    if (q < ev.q_min_w - eps) {
        ev.r_sa_k_per_w = pts.front().r_sa_k_per_w;
        ev.extrapolated_low = true;
        return ev;
    }
    if (q > ev.q_max_w + eps) {
        ev.r_sa_k_per_w = pts.back().r_sa_k_per_w;
        ev.extrapolated_high = true;
        return ev;
    }
    if (pts.size() == 1 || q <= ev.q_min_w) {
        ev.r_sa_k_per_w = pts.front().r_sa_k_per_w;
        return ev;
    }
    if (q >= ev.q_max_w) {
        ev.r_sa_k_per_w = pts.back().r_sa_k_per_w;
        return ev;
    }
    for (std::size_t k = 0; k + 1 < pts.size(); ++k) {
        if (q >= pts[k].power_w && q <= pts[k + 1].power_w) {
            const double span = pts[k + 1].power_w - pts[k].power_w;
            const double t = (span > 0.0) ? ((q - pts[k].power_w) / span) : 0.0;
            ev.r_sa_k_per_w = pts[k].r_sa_k_per_w + t * (pts[k + 1].r_sa_k_per_w - pts[k].r_sa_k_per_w);
            return ev;
        }
    }
    ev.r_sa_k_per_w = pts.back().r_sa_k_per_w;
    return ev;
}

double resolve_sink_ref_temp_c(
    const ThermalSinkSpec& sink,
    double board_ambient_c,
    std::string* source_out) {
    if (sink.enclosure_c.has_value()) {
        if (source_out != nullptr) *source_out = "enclosure";
        return *sink.enclosure_c;
    }
    if (sink.ambient_c.has_value()) {
        if (source_out != nullptr) *source_out = "sink_ambient";
        return *sink.ambient_c;
    }
    if (source_out != nullptr) *source_out = "board_ambient";
    return board_ambient_c;
}

std::vector<std::string> default_thermal_contact_assumptions(
    const ThermalContactsConfig& cfg) {
    std::vector<std::string> out;
    out.emplace_back("Steady-state conduction with no thermal capacitance or transient heating.");
    out.emplace_back("Natural-convection sink curves assume still air; forced airflow is deferred to Plan Item 154.");
    out.emplace_back("Covered board and case areas are masked so convection and radiation are counted at most once.");
    out.emplace_back("Unconfirmed, blocked, gapped, or zero-overlap contacts earn zero cooling credit.");
    bool has_chassis = false;
    for (const auto& s : cfg.sinks) {
        if (s.kind == ThermalSinkKind::LumpedChassis) has_chassis = true;
    }
    if (has_chassis) {
        out.emplace_back("Each chassis node is lumped and isothermal; spreading gradients across the housing wall are ignored.");
    } else {
        out.emplace_back("Each shared heatsink is modeled as one isothermal sink node governed by its rated R_sa(Q) curve.");
    }
    out.emplace_back("All reported temperatures are simulation results, not validated against hardware measurements.");
    return out;
}

ThermalContactsConfig make_documented_dual_to220_sink_config(bool confirmed) {
    ThermalContactsConfig cfg;
    ThermalSinkSpec sink;
    sink.id = "HS1";
    sink.kind = ThermalSinkKind::RatedHeatsink;
    // Published natural-convection extruded aluminum heatsink curve representative of
    // Boyd/Aavid 529802B02500G catalog natural-convection thermal resistance vs load.
    sink.r_sa_curve = {
        {1.0, 5.2},
        {5.0, 4.4},
        {10.0, 3.8},
        {20.0, 3.2},
    };
    sink.ambient_c = 25.0;
    sink.datasheet_source = "Boyd/Aavid 529802B02500G natural-convection extruded heatsink curve (still air)";
    sink.notes = "Shared TO-220 natural-convection extruded aluminum heatsink";
    cfg.sinks.push_back(std::move(sink));

    // Henkel Bergquist Sil-Pad 900S: thickness 0.229 mm (9 mil), k = 1.6 W/(m*K),
    // over 10 mm x 10 mm = 100 mm^2 TO-220 tab face (R_tim = 1.43125 K/W).
    for (const char* ref : {"Q1", "Q2"}) {
        ThermalContactSpec c;
        c.id = std::string("HS1_") + ref;
        c.sink_id = "HS1";
        c.target = ThermalContactTarget::CaseTop;
        c.part_ref = ref;
        c.overlap_area_mm2 = 100.0;
        c.tim_thickness_mm = 0.229;
        c.tim_k_w_per_mk = 1.6;
        c.tim_area_mm2 = 100.0;
        c.confirmed = confirmed;
        c.datasheet_source = "Henkel Bergquist Sil-Pad 900S datasheet (t=0.229 mm, k=1.6 W/(m*K))";
        cfg.contacts.push_back(std::move(c));
    }
    cfg.compare_without_sink = true;
    return cfg;
}

ThermalContactsConfig make_documented_chassis_contact_config(
    const Box& region_um,
    int bottom_layer,
    bool confirmed) {
    ThermalContactsConfig cfg;
    ThermalSinkSpec chassis;
    chassis.id = "CHASSIS1";
    chassis.kind = ThermalSinkKind::LumpedChassis;
    chassis.r_sa_k_per_w = 2.5;
    chassis.enclosure_c = 40.0;
    chassis.datasheet_source = "Lumped aluminum enclosure wall assumption (R_sa=2.5 K/W to 40 C enclosure)";
    cfg.sinks.push_back(std::move(chassis));

    ThermalContactSpec c;
    c.id = "CHASSIS1_PAD";
    c.sink_id = "CHASSIS1";
    c.target = ThermalContactTarget::BoardRegion;
    c.layer = bottom_layer;
    c.region_um = region_um;
    const double geom_mm2 =
        std::max(0.0, (region_um.x1 - region_um.x0) * (region_um.y1 - region_um.y0) * 1e-6);
    c.overlap_area_mm2 = geom_mm2;
    // Henkel Bergquist Gap Pad TGP 1500: t = 1.0 mm, k = 1.5 W/(m*K).
    c.tim_thickness_mm = 1.0;
    c.tim_k_w_per_mk = 1.5;
    c.tim_area_mm2 = geom_mm2;
    c.confirmed = confirmed;
    c.datasheet_source = "Henkel Bergquist Gap Pad TGP 1500 datasheet (t=1.0 mm, k=1.5 W/(m*K))";
    cfg.contacts.push_back(std::move(c));
    cfg.compare_without_sink = true;
    return cfg;
}

std::string ThermalContactsReport::to_json() const {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "    \"ok\": " << (ok ? "true" : "false") << ",\n";
    o << "    \"disclaimer\": " << json_escape(disclaimer) << ",\n";
    o << "    \"simulated\": true,\n";
    if (!error.empty()) {
        o << "    \"error\": " << json_escape(error) << ",\n";
    }
    o << "    \"sink_curve_rounds\": " << sink_curve_rounds << ",\n";
    o << "    \"sink_curve_residual_c\": " << json_num(sink_curve_residual_c) << ",\n";
    o << "    \"total_contact_heat_w\": " << json_num(total_contact_heat_w) << ",\n";
    o << "    \"total_sink_heat_out_w\": " << json_num(total_sink_heat_out_w) << ",\n";
    o << "    \"energy_balance_residual_w\": " << json_num(energy_balance_residual_w) << ",\n";
    o << "    \"energy_balance_rel_err\": " << json_num(energy_balance_rel_err) << ",\n";

    o << "    \"sinks\": [";
    for (std::size_t i = 0; i < sinks.size(); ++i) {
        const auto& s = sinks[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "      {"
          << "\"id\": " << json_escape(s.id)
          << ", \"kind\": " << json_escape(thermal_sink_type_label(s.kind))
          << ", \"ref_temp_c\": " << json_num(s.ref_temp_c)
          << ", \"ref_temp_source\": " << json_escape(s.ref_temp_source)
          << ", \"node_temp_c\": " << json_num(s.node_temp_c)
          << ", \"node_temp_k\": " << json_num(s.node_temp_k)
          << ", \"node_rise_c\": " << json_num(s.node_rise_c)
          << ", \"total_heat_in_w\": " << json_num(s.total_heat_in_w)
          << ", \"total_heat_out_w\": " << json_num(s.total_heat_out_w)
          << ", \"energy_residual_w\": " << json_num(s.energy_residual_w)
          << ", \"effective_r_sa_k_per_w\": " << json_num(s.effective_r_sa_k_per_w)
          << ", \"is_curve\": " << (s.is_curve ? "true" : "false")
          << ", \"extrapolated_low\": " << (s.extrapolated_low ? "true" : "false")
          << ", \"extrapolated_high\": " << (s.extrapolated_high ? "true" : "false")
          << ", \"curve_q_min_w\": " << json_num(s.curve_q_min_w)
          << ", \"curve_q_max_w\": " << json_num(s.curve_q_max_w)
          << ", \"datasheet_source\": " << json_escape(s.datasheet_source)
          << "}";
    }
    o << (sinks.empty() ? "],\n" : "\n    ],\n");

    o << "    \"contacts\": [";
    for (std::size_t i = 0; i < contacts.size(); ++i) {
        const auto& c = contacts[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "      {"
          << "\"id\": " << json_escape(c.id)
          << ", \"sink_id\": " << json_escape(c.sink_id)
          << ", \"target\": " << json_escape(thermal_contact_target_label(c.target))
          << ", \"part_ref\": " << json_escape(c.part_ref)
          << ", \"layer\": " << c.layer
          << ", \"confirmed\": " << (c.confirmed ? "true" : "false")
          << ", \"active\": " << (c.active ? "true" : "false")
          << ", \"declared_overlap_mm2\": " << json_num(c.declared_overlap_mm2)
          << ", \"masked_area_mm2\": " << json_num(c.masked_area_mm2)
          << ", \"covered_fraction\": " << json_num(c.covered_fraction)
          << ", \"interface_r_k_per_w\": " << json_num(c.interface_r_k_per_w)
          << ", \"heat_flow_w\": " << json_num(c.heat_flow_w)
          << ", \"contact_temp_c\": " << json_num(c.contact_temp_c)
          << ", \"sink_temp_c\": " << json_num(c.sink_temp_c)
          << ", \"datasheet_source\": " << json_escape(c.datasheet_source)
          << "}";
    }
    o << (contacts.empty() ? "],\n" : "\n    ],\n");

    o << "    \"comparison\": {\n";
    o << "      \"baseline_without_sink_available\": "
      << (baseline_without_sink_available ? "true" : "false") << ",\n";
    if (!baseline_without_sink_note.empty()) {
        o << "      \"note\": " << json_escape(baseline_without_sink_note) << ",\n";
    }
    o << "      \"board_max_rise_with_sink_c\": " << json_num(board_max_rise_with_sink_c) << ",\n";
    o << "      \"board_max_rise_without_sink_c\": " << json_num(board_max_rise_without_sink_c) << ",\n";
    o << "      \"board_max_rise_delta_c\": " << json_num(board_max_rise_delta_c) << ",\n";
    o << "      \"parts\": [";
    for (std::size_t i = 0; i < part_comparisons.size(); ++i) {
        const auto& p = part_comparisons[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "        {"
          << "\"ref\": " << json_escape(p.ref)
          << ", \"board_rise_with_sink_c\": " << json_num(p.board_rise_with_sink_c)
          << ", \"board_rise_without_sink_c\": " << json_num(p.board_rise_without_sink_c)
          << ", \"board_rise_delta_c\": " << json_num(p.board_rise_delta_c)
          << ", \"junction_rise_with_sink_c\": ";
        write_opt_num(o, p.junction_rise_with_sink_c);
        o << ", \"junction_rise_without_sink_c\": ";
        write_opt_num(o, p.junction_rise_without_sink_c);
        o << ", \"case_rise_with_sink_c\": ";
        write_opt_num(o, p.case_rise_with_sink_c);
        o << ", \"case_rise_without_sink_c\": ";
        write_opt_num(o, p.case_rise_without_sink_c);
        o << "}";
    }
    o << (part_comparisons.empty() ? "]\n" : "\n      ]\n");
    o << "    },\n";

    o << "    \"diagnostics\": [";
    for (std::size_t i = 0; i < diagnostics.size(); ++i) {
        const auto& d = diagnostics[i];
        o << (i == 0 ? "\n" : ",\n");
        o << "      {"
          << "\"code\": " << json_escape(thermal_contact_code_name(d.code))
          << ", \"severity\": " << json_escape(thermal_contact_severity_label(d.severity))
          << ", \"subject_id\": " << json_escape(d.subject_id)
          << ", \"message\": " << json_escape(d.message)
          << "}";
    }
    o << (diagnostics.empty() ? "],\n" : "\n    ],\n");

    o << "    \"assumptions\": [";
    for (std::size_t i = 0; i < assumptions.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(assumptions[i]);
    }
    o << "]\n";
    o << "  }";
    return o.str();
}

}  // namespace kr
