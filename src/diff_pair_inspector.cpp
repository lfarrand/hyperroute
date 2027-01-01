// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/dru_rules.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace kr {

const char* check_status_name(CheckStatus status) {
    switch (status) {
        case CheckStatus::Pass: return "pass";
        case CheckStatus::Fail: return "fail";
        case CheckStatus::Unavailable: return "unavailable";
        case CheckStatus::Deferred: return "deferred";
    }
    return "unavailable";
}

const char* inspector_finding_kind_name(InspectorFindingKind kind) {
    switch (kind) {
        case InspectorFindingKind::BreakoutLengthExceeded: return "breakout_length_exceeded";
        case InspectorFindingKind::DelaySkewExceeded: return "delay_skew_exceeded";
        case InspectorFindingKind::ImpedanceOutOfBand: return "impedance_out_of_band";
        case InspectorFindingKind::LengthSkewExceeded: return "length_skew_exceeded";
        case InspectorFindingKind::MissingReturnVia: return "missing_return_via";
        case InspectorFindingKind::NarrowLegLayerForbidden: return "narrow_leg_layer_forbidden";
        case InspectorFindingKind::NarrowLegShareExceeded: return "narrow_leg_share_exceeded";
        case InspectorFindingKind::OpenLeg: return "open_leg";
        case InspectorFindingKind::PolarityCrossing: return "polarity_crossing";
        case InspectorFindingKind::ReferenceCopperGap: return "reference_copper_gap";
        case InspectorFindingKind::SplitReferencePlane: return "split_reference_plane";
        case InspectorFindingKind::TrunkWidthViolation: return "trunk_width_violation";
        case InspectorFindingKind::UncoupledRunExceeded: return "uncoupled_run_exceeded";
        case InspectorFindingKind::UncoupledTotalExceeded: return "uncoupled_total_exceeded";
        case InspectorFindingKind::UnpermittedViaTransition: return "unpermitted_via_transition";
    }
    return "delay_skew_exceeded";
}

const char* delay_calibration_status_name(DelayCalibrationStatus status) {
    switch (status) {
        case DelayCalibrationStatus::Unavailable: return "unavailable";
        case DelayCalibrationStatus::Estimated: return "estimated";
        case DelayCalibrationStatus::PartiallyCalibrated: return "partially_calibrated";
        case DelayCalibrationStatus::Calibrated: return "calibrated";
    }
    return "unavailable";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEpsUm = 1e-6;
constexpr double kSpeedOfLightUmPerPs = 299.792458;  // c0 in um/ps
constexpr double kEta0Ohm = 376.730313668;           // free-space impedance in ohm
constexpr const char* kCalibrationPropertyKey = "hyperroute.layer_delay_calibration";

// Conservative analytical uncertainty defaults (percent) when uncalibrated.
constexpr double kMicrostripDelayUncertaintyPct = 5.0;
constexpr double kStriplineDelayUncertaintyPct = 4.0;
constexpr double kMicrostripImpedanceUncertaintyPct = 8.0;
constexpr double kStriplineImpedanceUncertaintyPct = 6.0;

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

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int decimals = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num(*v * scale, decimals);
}

std::string json_opt_str(const std::string& s) {
    return s.empty() ? "null" : json_escape(s);
}

void push_unique(std::vector<std::string>& dst, const std::string& msg) {
    if (msg.empty()) return;
    if (std::find(dst.begin(), dst.end(), msg) == dst.end()) dst.push_back(msg);
}

// ---------------------------------------------------------------------------
// Analytical transmission-line models (Hammerstad-Jensen microstrip, Cohn stripline)
// ---------------------------------------------------------------------------

struct SpanDielectricInputs {
    bool stackup_ready = false;
    std::string topology = "unknown";  // "microstrip" or "stripline"
    double copper_thickness_um = 0.0;
    double h1_um = 0.0;
    double er1 = 1.0;
    double h2_um = 0.0;
    double er2 = 1.0;
    const StackupMaskLayer* mask = nullptr;
    std::vector<std::string> missing_reasons;
};

SpanDielectricInputs extract_span_dielectric_inputs(const KiCadPcb& pcb, const RoutedSpan& span) {
    SpanDielectricInputs out;
    out.topology = span.topology;

    if (!pcb.stackup.has_stackup) {
        out.missing_reasons.push_back("stackup section missing in board file");
        return out;
    }
    if (span.width_um <= kEpsUm) {
        out.missing_reasons.push_back("track width missing on layer '" + span.layer + "'");
        return out;
    }
    const auto* sig_cu = pcb.stackup.find_copper(span.layer);
    if (!sig_cu || !sig_cu->thickness_um || *sig_cu->thickness_um <= 0.0) {
        out.missing_reasons.push_back("copper thickness missing for layer '" + span.layer + "'");
        return out;
    }
    out.copper_thickness_um = *sig_cu->thickness_um;

    // Collect any stackup-level issues already diagnosed by inspect_routed_diff_pair.
    for (const auto& iss : span.electrical_issues) {
        switch (iss.kind) {
            case ElectricalIssueKind::MissingStackup:
            case ElectricalIssueKind::MissingCopperThickness:
            case ElectricalIssueKind::MissingDielectricLayer:
            case ElectricalIssueKind::MissingDielectricThickness:
            case ElectricalIssueKind::MissingDielectricEpsilonR:
            case ElectricalIssueKind::InvalidDielectricValue:
            case ElectricalIssueKind::MissingReferenceLayer:
            case ElectricalIssueKind::UnsupportedStackupGeometry:
            case ElectricalIssueKind::MissingTrackWidth:
                push_unique(out.missing_reasons, iss.reason);
                break;
            case ElectricalIssueKind::MissingReferenceCopper:
            case ElectricalIssueKind::ReferencePlaneGap:
            case ElectricalIssueKind::SplitOrAmbiguousReference:
                break;
        }
    }
    if (!out.missing_reasons.empty()) return out;

    if (span.topology != "microstrip" && span.topology != "stripline") {
        out.missing_reasons.push_back("unsupported stackup topology '" + span.topology + "' on layer '" +
                                      span.layer + "'");
        return out;
    }

    auto read_die = [&](const std::string& ref_layer, double& h_out, double& er_out) -> bool {
        const auto dies = pcb.stackup.dielectrics_between(span.layer, ref_layer);
        if (dies.empty()) {
            push_unique(out.missing_reasons, "no dielectric layer in stackup between '" + span.layer +
                                                 "' and '" + ref_layer + "'");
            return false;
        }
        double h_sum = 0.0;
        double er_num = 0.0;
        for (const auto* d : dies) {
            if (!d->thickness_um || *d->thickness_um <= 0.0) {
                push_unique(out.missing_reasons, "dielectric '" + d->name + "' missing positive thickness");
                return false;
            }
            if (!d->epsilon_r || *d->epsilon_r < 1.0) {
                push_unique(out.missing_reasons, "dielectric '" + d->name + "' missing valid epsilon_r");
                return false;
            }
            h_sum += *d->thickness_um;
            er_num += (*d->thickness_um) * (*d->epsilon_r);
        }
        if (h_sum <= kEpsUm) return false;
        h_out = h_sum;
        er_out = er_num / h_sum;
        return true;
    };

    if (span.topology == "microstrip") {
        if (span.reference_layers.size() != 1) {
            out.missing_reasons.push_back("microstrip layer '" + span.layer + "' requires 1 adjacent reference layer");
            return out;
        }
        if (!read_die(span.reference_layers[0], out.h1_um, out.er1)) return out;
        const std::string mask_name = (span.layer == "F.Cu") ? "F.Mask" : "B.Mask";
        for (const auto& m : pcb.stackup.solder_masks) {
            if (m.name == mask_name && m.thickness_um && *m.thickness_um > 0.0) {
                out.mask = &m;
                break;
            }
        }
        out.stackup_ready = true;
        return out;
    }

    // Stripline: two adjacent reference layers.
    if (span.reference_layers.size() != 2) {
        out.missing_reasons.push_back("stripline layer '" + span.layer + "' requires 2 adjacent reference layers");
        return out;
    }
    if (!read_die(span.reference_layers[0], out.h1_um, out.er1)) return out;
    if (!read_die(span.reference_layers[1], out.h2_um, out.er2)) return out;
    out.stackup_ready = true;
    return out;
}

struct LineElectricalEstimate {
    double z0_ohm = 0.0;
    double z_diff_ohm = 0.0;
    double effective_er = 1.0;
    double ps_per_um = 0.0;
};

double agm(double a, double b) {
    for (int i = 0; i < 32; ++i) {
        const double an = 0.5 * (a + b);
        const double bn = std::sqrt(a * b);
        if (std::abs(an - bn) < 1e-15) return an;
        a = an;
        b = bn;
    }
    return 0.5 * (a + b);
}

// Exact Cohn (1955) zero-thickness stripline normalized capacitance C / eps = 4 * K(k) / K'(k).
double stripline_c_zero(double w, double b) {
    const double x = (kPi * 0.5) * (w / b);
    if (x > 12.0) {
        return 4.0 * (w / b) + (8.0 / kPi) * std::log(2.0);
    }
    const double k = std::tanh(x);
    const double kp = 1.0 / std::cosh(x);
    return 4.0 * agm(1.0, k) / agm(1.0, kp);
}

// Hammerstad & Jensen (1980) microstrip with finite thickness + IPC-2141 edge-coupled odd mode.
LineElectricalEstimate eval_microstrip(double w, std::optional<double> gap_um, double h, double t, double er) {
    const double u = std::max(1e-4, w / h);
    const double th = std::max(0.0, t / h);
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
    const double er_eff = std::clamp(er_eff_0 * (z_a1 / z_ar) * (z_a1 / z_ar), 1.0, er);
    const double z0 = z_ar / std::sqrt(er_eff);

    LineElectricalEstimate est;
    est.z0_ohm = z0;
    if (gap_um && *gap_um > 0.0) {
        const double sh = *gap_um / h;
        const double coupling = 1.0 - 0.48 * std::exp(-0.96 * sh);
        est.z_diff_ohm = std::max(1.0, 2.0 * z0 * coupling);
        // Odd-mode effective permittivity in microstrip is slightly lower than single-ended due to air field in gap.
        est.effective_er = std::clamp(er_eff - 0.12 * (er_eff - 1.0) * std::exp(-0.9 * sh), 1.0, er);
    } else {
        est.z_diff_ohm = 2.0 * z0;
        est.effective_er = er_eff;
    }
    est.ps_per_um = std::sqrt(est.effective_er) / kSpeedOfLightUmPerPs;
    return est;
}

// Cohn (1955) conformal-mapping stripline with finite thickness + facing-wall odd-mode coupling.
LineElectricalEstimate eval_stripline(double w, std::optional<double> gap_um, double h1, double h2,
                                      double t, double er1, double er2) {
    const double er = (h1 * er1 + h2 * er2) / std::max(kEpsUm, h1 + h2);
    auto sym_c_single = [&](double bs) -> double {
        const double bs_eff = std::max(bs, t * 1.05);
        const double x = std::min(0.95, t / bs_eff);
        const double cf0 = (2.0 / kPi) * std::log(2.0);
        const double cf = (x > 1e-6)
                              ? ((2.0 / kPi) * std::log(1.0 / (1.0 - x) + 1.0) -
                                 (x / kPi) * std::log(1.0 / ((1.0 - x) * (1.0 - x)) - 1.0))
                              : cf0;
        const double c0 = stripline_c_zero(w, bs_eff);
        return c0 + 4.0 * (cf - cf0) + 4.0 * w * (1.0 / (bs_eff - t) - 1.0 / bs_eff);
    };

    const double b = h1 + h2 + t;
    double c_single = 0.0;
    double b_eff = b;
    if (std::abs(h1 - h2) <= 1e-3) {
        c_single = sym_c_single(b);
    } else {
        c_single = 0.5 * (sym_c_single(2.0 * h1 + t) + sym_c_single(2.0 * h2 + t));
        b_eff = 2.0 * (2.0 * h1 * h2 / std::max(kEpsUm, h1 + h2)) + t;
    }

    const double eta = kEta0Ohm / std::sqrt(er);
    LineElectricalEstimate est;
    est.z0_ohm = eta / std::max(1e-9, c_single);
    est.effective_er = er;
    est.ps_per_um = std::sqrt(er) / kSpeedOfLightUmPerPs;

    if (!gap_um || *gap_um <= 0.0 || *gap_um > 20.0 * b_eff) {
        est.z_diff_ohm = 2.0 * est.z0_ohm;
        return est;
    }

    const double s = *gap_um;
    const double xa = (kPi * 0.5) * (w / b_eff);
    const double xb = (kPi * 0.5) * ((w + s) / b_eff);
    double c_odd_zero = 0.0;
    if (xb > 15.0) {
        c_odd_zero = stripline_c_zero(w, b_eff);
    } else {
        const double ko = std::clamp(std::tanh(xa) / std::tanh(xb), 1e-12, 1.0 - 1e-12);
        const double kpo = std::sqrt(std::max(1e-24, 1.0 - ko * ko));
        c_odd_zero = 4.0 * agm(1.0, ko) / agm(1.0, kpo);
    }
    const double c_single_zero = stripline_c_zero(w, b_eff);
    const double c_odd = c_single + std::max(0.0, c_odd_zero - c_single_zero) + (2.0 * t / std::max(s, 1.0));
    est.z_diff_ohm = std::max(1.0, 2.0 * (eta / std::max(1e-9, c_odd)));
    return est;
}

LineElectricalEstimate eval_span_line(const SpanDielectricInputs& di, double width_um,
                                      std::optional<double> gap_um, bool model_mask) {
    if (di.topology == "stripline") {
        return eval_stripline(width_um, gap_um, di.h1_um, di.h2_um, di.copper_thickness_um, di.er1, di.er2);
    }
    auto est = eval_microstrip(width_um, gap_um, di.h1_um, di.copper_thickness_um, di.er1);
    if (model_mask && di.mask && di.mask->epsilon_r && *di.mask->epsilon_r >= 1.0) {
        const double er = apply_solder_mask_er_shift(est.effective_er, di.er1, di.h1_um,
                                                     *di.mask->thickness_um, *di.mask->epsilon_r);
        const double ratio = std::sqrt(est.effective_er / er);
        est.effective_er = er;
        est.z0_ohm *= ratio;
        est.z_diff_ohm *= ratio;
        est.ps_per_um = std::sqrt(er) / kSpeedOfLightUmPerPs;
    }
    return est;
}

// ---------------------------------------------------------------------------
// Calibration lookup helpers
// ---------------------------------------------------------------------------

const LayerDelayCalibration* find_layer_calibration(const std::optional<PairDelayCalibration>& cal,
                                                    std::string_view layer) {
    if (!cal) return nullptr;
    for (const auto& l : cal->layers) {
        if (l.layer == layer && l.ps_per_mm > 0.0) return &l;
    }
    return nullptr;
}

const ViaDelayCalibration* find_via_calibration(const std::optional<PairDelayCalibration>& cal,
                                                std::string_view from_layer,
                                                std::string_view to_layer) {
    if (!cal) return nullptr;
    for (const auto& v : cal->vias) {
        const bool match = (v.from_layer == from_layer && v.to_layer == to_layer) ||
                           (v.from_layer == to_layer && v.to_layer == from_layer);
        if (match && v.delay_ps >= 0.0) return &v;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Elementary span decomposition & cumulative leg trajectory
// ---------------------------------------------------------------------------

struct ElementaryPiece {
    int span_index = 0;
    std::string layer;
    Vec2 start_um;
    Vec2 end_um;
    double start_dist_um = 0.0;
    double end_dist_um = 0.0;
    double length_um = 0.0;
    double width_um = 0.0;

    bool coupled = false;
    std::optional<double> edge_gap_um;

    // Parallel same-layer wavefront pairing onto mate leg (may be slightly wider than gap_tol).
    bool has_wavefront_mate = false;
    double mate_start_dist_um = 0.0;
    double mate_end_dist_um = 0.0;
    double mate_edge_gap_um = 0.0;

    // Reference copper coverage for this elementary piece.
    bool in_reference_gap = false;
    std::string ref_gap_reason;

    // Delay & impedance properties.
    double start_delay_ps = 0.0;
    double end_delay_ps = 0.0;
    bool delay_ready = false;
    double ps_per_um = 0.0;
    bool delay_calibrated = false;

    bool impedance_ready = false;
    std::string impedance_unavailable_reason;
    std::string topology = "unknown";
    std::optional<double> z0_ohm;
    std::optional<double> z_diff_ohm;
    std::optional<double> effective_er;
};

struct ViaEvent {
    double length_um = 0;
    double dist_um = 0.0;
    double delay_ps = 0.0;
    bool delay_ready = false;
    std::string from_layer;
    std::string to_layer;
    Vec2 pos_um;
};

struct LegAnalysis {
    std::vector<ElementaryPiece> pieces;
    std::vector<ViaEvent> via_events;
    double source_pkg_len_um = 0.0;
    double load_pkg_len_um = 0.0;
    double source_pkg_delay_ps = 0.0;
    double load_pkg_delay_ps = 0.0;
    double copper_length_um = 0.0;
    double copper_delay_ps = 0.0;
    double via_delay_ps = 0.0;
    double total_delay_ps = 0.0;
    bool delay_ready = false;
    std::string package_delay_source = "none";

    // Evaluate position, layer, cumulative length (src pkg + copper), and cumulative delay at `s_cu`.
    void sample_at(double s_cu, Vec2& pos_out, std::string& layer_out, double& cum_len_um,
                   std::optional<double>& cum_delay_ps, bool include_load_pkg = false,
                   bool post_via_at_exact = true) const {
        const double sc = std::clamp(s_cu, 0.0, copper_length_um);
        cum_len_um = source_pkg_len_um + sc + (include_load_pkg ? load_pkg_len_um : 0.0);

        if (pieces.empty()) {
            pos_out = {0.0, 0.0};
            layer_out.clear();
            if (delay_ready) {
                double d = source_pkg_delay_ps + (include_load_pkg ? load_pkg_delay_ps : 0.0);
                for (const auto& ve : via_events) d += ve.delay_ps;
                cum_delay_ps = d;
            }
            return;
        }

        // Binary/linear search for elementary piece containing `sc`.
        const ElementaryPiece* chosen = &pieces.back();
        for (const auto& pc : pieces) {
            if (sc <= pc.end_dist_um + 1e-6) {
                chosen = &pc;
                break;
            }
        }
        const double frac = (chosen->length_um > kEpsUm)
                                ? std::clamp((sc - chosen->start_dist_um) / chosen->length_um, 0.0, 1.0)
                                : 0.0;
        pos_out = chosen->start_um + (chosen->end_um - chosen->start_um) * frac;
        layer_out = chosen->layer;

        if (delay_ready) {
            double d = source_pkg_delay_ps + chosen->start_delay_ps +
                       (chosen->end_delay_ps - chosen->start_delay_ps) * frac;
            for (const auto& ve : via_events) {
                if (post_via_at_exact ? (ve.dist_um <= sc + 1e-6) : (ve.dist_um < sc - 1e-6)) {
                    d += ve.delay_ps;
                }
            }
            if (include_load_pkg) d += load_pkg_delay_ps;
            cum_delay_ps = d;
        }
    }
};

// Infer nominal coupled edge-to-edge gap from parallel same-layer spans when no explicit target exists.
std::optional<double> infer_target_gap_um(const RoutedPairLeg& leg_p, const RoutedPairLeg& leg_n,
                                          double cos_ang_tol) {
    struct WeightedGap {
        double gap = 0.0;
        double weight = 0.0;
    };
    std::vector<WeightedGap> samples;
    for (const auto& sp : leg_p.spans) {
        if (sp.length_um <= kEpsUm) continue;
        const Vec2 tp = (sp.end_um - sp.start_um) * (1.0 / norm(sp.end_um - sp.start_um));
        const Vec2 mid = (sp.start_um + sp.end_um) * 0.5;
        double best_gap = std::numeric_limits<double>::infinity();
        for (const auto& sn : leg_n.spans) {
            if (sn.layer != sp.layer || sn.length_um <= kEpsUm) continue;
            const Vec2 md = sn.end_um - sn.start_um;
            const Vec2 tn = md * (1.0 / norm(md));
            if (dot(tp, tn) < cos_ang_tol) continue;
            const double u = dot(mid - sn.start_um, md) / dot(md, md);
            if (u < -0.05 || u > 1.05) continue;
            const Vec2 proj = sn.start_um + md * std::clamp(u, 0.0, 1.0);
            const double gap = norm(mid - proj) - 0.5 * (sp.width_um + sn.width_um);
            if (gap > -1.0 && gap < best_gap) best_gap = gap;
        }
        if (std::isfinite(best_gap) && best_gap <= std::max(1000.0, 4.0 * sp.width_um)) {
            samples.push_back({std::max(0.0, best_gap), sp.length_um});
        }
    }
    if (samples.empty()) return std::nullopt;
    std::sort(samples.begin(), samples.end(), [](const WeightedGap& a, const WeightedGap& b) {
        return a.gap < b.gap;
    });
    double total_w = 0.0;
    for (const auto& s : samples) total_w += s.weight;
    double acc = 0.0;
    for (const auto& s : samples) {
        acc += s.weight;
        if (acc >= 0.5 * total_w) return s.gap;
    }
    return samples.back().gap;
}

double compute_via_barrel_delay_ps(const KiCadStackup& stackup, const RoutedViaTransition& vt,
                                   const std::optional<PairDelayCalibration>& cal,
                                   const DiffPairInspectOptions& options,
                                   bool& calibrated_out, std::string& unavail_reason) {
    calibrated_out = false;
    unavail_reason.clear();
    if (const auto* vcal = find_via_calibration(cal, vt.from_layer, vt.to_layer)) {
        calibrated_out = true;
        return vcal->delay_ps;
    }
    if (!stackup.has_stackup) {
        unavail_reason = "stackup missing; cannot compute via barrel delay";
        return -1.0;
    }
    if (!vt.barrel_length_um || *vt.barrel_length_um <= 0.0) {
        unavail_reason = "via barrel length unavailable between '" + vt.from_layer + "' and '" + vt.to_layer + "'";
        return -1.0;
    }
    const auto dies = stackup.dielectrics_between(vt.from_layer, vt.to_layer);
    double h_sum = 0.0;
    double er_num = 0.0;
    for (const auto* d : dies) {
        if (d->thickness_um && *d->thickness_um > 0.0 && d->epsilon_r && *d->epsilon_r >= 1.0) {
            h_sum += *d->thickness_um;
            er_num += (*d->thickness_um) * (*d->epsilon_r);
        } else if (options.dynamic_phase) {
            unavail_reason = "Supply the thickness and permittivity of each via dielectric.";
            return -1.0;
        }
    }
    if (h_sum <= kEpsUm) {
        unavail_reason = "dielectric epsilon_r missing between '" + vt.from_layer + "' and '" + vt.to_layer + "'";
        return -1.0;
    }
    const double er_avg = er_num / h_sum;
    const double flight = (*vt.barrel_length_um) * std::sqrt(er_avg) / kSpeedOfLightUmPerPs;
    if (!options.via_return_diameter_um) return flight;

    const double diameter = *options.via_return_diameter_um;
    const double zref = options.via_reference_impedance_ohm;
    if (!(diameter > vt.drill_um && vt.drill_um > 0.0 && zref > 0.0) ||
        !std::isfinite(diameter) || !std::isfinite(zref)) {
        unavail_reason = "The via model requires a return diameter above the drill diameter and a positive impedance.";
        return -1.0;
    }
    // Coaxial barrel. L = flight * Z and C = flight / Z.
    // The group delay at zero frequency includes the flight time once.
    const double z = kEta0Ohm / (2.0 * kPi * std::sqrt(er_avg)) * std::log(diameter / vt.drill_um);
    return 0.5 * flight * (z / zref + zref / z);
}

std::vector<std::string> active_reference_layers_for(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                                     std::string_view sig_layer) {
    std::pair<std::string, std::string> adj;
    if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
        adj = pcb.stackup.adjacent_copper_layers(sig_layer);
    }
    if (adj.first.empty() && adj.second.empty()) {
        const auto copper = pcb.copper_layer_names();
        for (std::size_t i = 0; i < copper.size(); ++i) {
            if (copper[i] == sig_layer) {
                adj.first = (i > 0) ? copper[i - 1] : "";
                adj.second = (i + 1 < copper.size()) ? copper[i + 1] : "";
                break;
            }
        }
    }
    std::vector<std::string> refs;
    if (!intent.reference_layers.empty()) {
        for (const auto& rl : intent.reference_layers) {
            if (rl == adj.first || rl == adj.second) refs.push_back(rl);
        }
        if (refs.empty()) {
            for (const auto& rl : intent.reference_layers) {
                if (rl != sig_layer) refs.push_back(rl);
            }
        }
    } else {
        if (!adj.first.empty()) refs.push_back(adj.first);
        if (!adj.second.empty()) refs.push_back(adj.second);
    }
    return refs;
}

void analyze_leg(const KiCadPcb& pcb, const RoutedPairLeg& leg, const RoutedPairLeg& mate,
                 double target_gap_um, double target_width_um, const DiffPairInspectOptions& options,
                 const std::optional<PairDelayCalibration>& cal, LegAnalysis& out,
                 std::vector<UncoupledRun>& uncoupled_out,
                 std::map<std::string, LayerPropagationInfo>& layer_prop_map,
                 std::vector<std::string>& missing_inputs,
                 std::vector<std::string>& model_assumptions,
                 bool& any_solder_mask, bool& any_microstrip, bool& any_stripline,
                 bool& any_calibrated_delay, bool& any_estimated_delay,
                 bool& any_ref_gap_delay_caveat, double& max_cal_uncertainty_pct) {
    const double cos_ang = std::cos(options.angle_tolerance_deg * (kPi / 180.0));
    const double nom_pitch = std::max(200.0, target_width_um + target_gap_um);
    const double wavefront_max_gap = std::max(target_gap_um + options.gap_tolerance_um, 2.5 * nom_pitch);

    out.copper_length_um = leg.copper_length_um;
    if (leg.source_pad && leg.source_pad->package_length_um) {
        out.source_pkg_len_um = *leg.source_pad->package_length_um;
    }
    if (leg.load_pad && leg.load_pad->package_length_um) {
        out.load_pkg_len_um = *leg.load_pad->package_length_um;
    }

    bool all_pieces_delay_ready = !leg.spans.empty();
    double running_delay_ps = 0.0;

    // State for merging contiguous uncoupled runs on the same layer.
    bool in_uncoupled = false;
    UncoupledRun cur_unc;
    auto flush_uncoupled = [&]() {
        if (in_uncoupled && cur_unc.length_um >= 1.0) {
            cur_unc.mid_um = (cur_unc.start_um + cur_unc.end_um) * 0.5;
            uncoupled_out.push_back(cur_unc);
        }
        in_uncoupled = false;
    };

    for (const auto& sp : leg.spans) {
        if (sp.length_um <= kEpsUm) continue;
        const Vec2 d = sp.end_um - sp.start_um;
        const double d2 = dot(d, d);
        const Vec2 tp = d * (1.0 / norm(d));

        // Build exact analytical breakpoints along `sp`: endpoints, mate span projections, ref-gap cuts.
        std::vector<double> cuts = {0.0, 1.0};
        for (const auto& msp : mate.spans) {
            if (msp.layer != sp.layer || msp.length_um <= kEpsUm) continue;
            const Vec2 tn = (msp.end_um - msp.start_um) * (1.0 / norm(msp.end_um - msp.start_um));
            if (dot(tp, tn) < cos_ang) continue;
            const double t_a = dot(msp.start_um - sp.start_um, d) / d2;
            const double t_b = dot(msp.end_um - sp.start_um, d) / d2;
            if (t_a > 1e-6 && t_a < 1.0 - 1e-6) cuts.push_back(t_a);
            if (t_b > 1e-6 && t_b < 1.0 - 1e-6) cuts.push_back(t_b);
        }
        for (const auto& g : sp.reference_gaps) {
            const double t_a = (g.start_dist_um - sp.start_dist_um) / sp.length_um;
            const double t_b = (g.end_dist_um - sp.start_dist_um) / sp.length_um;
            if (t_a > 1e-6 && t_a < 1.0 - 1e-6) cuts.push_back(t_a);
            if (t_b > 1e-6 && t_b < 1.0 - 1e-6) cuts.push_back(t_b);
        }
        std::sort(cuts.begin(), cuts.end());
        std::vector<double> uniq;
        for (double t : cuts) {
            if (uniq.empty() || (t - uniq.back()) * sp.length_um > 1e-3) uniq.push_back(t);
        }

        const SpanDielectricInputs di = extract_span_dielectric_inputs(pcb, sp);
        if (di.mask) any_solder_mask = true;
        if (options.model_solder_mask && di.topology == "microstrip" && di.stackup_ready) {
            if (di.mask && di.mask->epsilon_r && *di.mask->epsilon_r >= 1.0) {
                push_unique(model_assumptions, "The conformal mask model uses " + di.mask->name +
                            " thickness and relative permittivity.");
            } else {
                push_unique(model_assumptions, "The stackup lacks mask data for " + sp.layer +
                            ". The model uses bare copper.");
            }
        }
        if (di.stackup_ready) {
            if (di.topology == "microstrip") any_microstrip = true;
            else if (di.topology == "stripline") any_stripline = true;
        }
        for (const auto& mr : di.missing_reasons) push_unique(missing_inputs, mr);

        const LayerDelayCalibration* lcal = find_layer_calibration(cal, sp.layer);

        for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
            const double t0 = uniq[k];
            const double t1 = uniq[k + 1];
            const double plen = (t1 - t0) * sp.length_um;
            if (plen <= 1e-3) continue;

            const double tm = 0.5 * (t0 + t1);
            const Vec2 p0 = sp.start_um + d * t0;
            const Vec2 p1 = sp.start_um + d * t1;
            const Vec2 pm = sp.start_um + d * tm;
            const double d0 = sp.start_dist_um + t0 * sp.length_um;
            const double d1 = sp.start_dist_um + t1 * sp.length_um;
            const double dm = sp.start_dist_um + tm * sp.length_um;

            ElementaryPiece pc;
            pc.span_index = sp.span_index;
            pc.layer = sp.layer;
            pc.start_um = p0;
            pc.end_um = p1;
            pc.start_dist_um = d0;
            pc.end_dist_um = d1;
            pc.length_um = plen;
            pc.width_um = sp.width_um;
            pc.topology = sp.topology;

            // Find best parallel same-layer mate span at midpoint.
            double best_coupled_err = std::numeric_limits<double>::infinity();
            double best_wf_err = std::numeric_limits<double>::infinity();
            const RoutedSpan* wf_mate = nullptr;

            for (const auto& msp : mate.spans) {
                if (msp.layer != sp.layer || msp.length_um <= kEpsUm) continue;
                const Vec2 md = msp.end_um - msp.start_um;
                const Vec2 tn = md * (1.0 / norm(md));
                if (dot(tp, tn) < cos_ang) continue;

                const double u = dot(pm - msp.start_um, md) / dot(md, md);
                if (u < -1e-4 || u > 1.0 + 1e-4) continue;
                const Vec2 proj = msp.start_um + md * std::clamp(u, 0.0, 1.0);
                const double edge_gap = norm(pm - proj) - 0.5 * (sp.width_um + msp.width_um);
                const double err = std::abs(edge_gap - target_gap_um);

                if (err <= options.gap_tolerance_um + kEpsUm && err < best_coupled_err) {
                    best_coupled_err = err;
                    pc.coupled = true;
                    pc.edge_gap_um = std::max(0.0, edge_gap);
                }
                if (edge_gap >= -1.0 && edge_gap <= wavefront_max_gap && err < best_wf_err) {
                    best_wf_err = err;
                    wf_mate = &msp;
                    pc.mate_edge_gap_um = std::max(0.0, edge_gap);
                }
            }

            if (wf_mate) {
                const Vec2 md = wf_mate->end_um - wf_mate->start_um;
                const double md2 = dot(md, md);
                const double u0 = std::clamp(dot(p0 - wf_mate->start_um, md) / md2, 0.0, 1.0);
                const double u1 = std::clamp(dot(p1 - wf_mate->start_um, md) / md2, 0.0, 1.0);
                pc.has_wavefront_mate = true;
                pc.mate_start_dist_um = wf_mate->start_dist_um + u0 * wf_mate->length_um;
                pc.mate_end_dist_um = wf_mate->start_dist_um + u1 * wf_mate->length_um;
            }

            // Reference-plane gap check on this elementary piece.
            for (const auto& g : sp.reference_gaps) {
                if (dm >= g.start_dist_um - 1e-3 && dm <= g.end_dist_um + 1e-3) {
                    pc.in_reference_gap = true;
                    pc.ref_gap_reason = g.reason;
                    break;
                }
            }

            // Merge uncoupled runs (per layer).
            if (!pc.coupled) {
                if (!in_uncoupled || cur_unc.layer != pc.layer ||
                    std::abs(pc.start_dist_um - cur_unc.end_dist_um) > 2.0) {
                    flush_uncoupled();
                    in_uncoupled = true;
                    cur_unc = UncoupledRun{};
                    cur_unc.leg = leg.leg;
                    cur_unc.layer = pc.layer;
                    cur_unc.start_um = pc.start_um;
                    cur_unc.end_um = pc.end_um;
                    cur_unc.start_dist_um = pc.start_dist_um;
                    cur_unc.end_dist_um = pc.end_dist_um;
                    cur_unc.length_um = pc.length_um;
                } else {
                    cur_unc.end_um = pc.end_um;
                    cur_unc.end_dist_um = pc.end_dist_um;
                    cur_unc.length_um += pc.length_um;
                }
            } else {
                flush_uncoupled();
            }

            // Electrical model evaluation for delay and impedance.
            std::optional<double> model_gap;
            if (pc.coupled && pc.edge_gap_um) model_gap = *pc.edge_gap_um;
            if (di.stackup_ready) {
                const LineElectricalEstimate est = eval_span_line(di, pc.width_um, model_gap, options.model_solder_mask);
                if (!pc.in_reference_gap) {
                    pc.impedance_ready = true;
                    pc.z0_ohm = est.z0_ohm;
                    pc.z_diff_ohm = est.z_diff_ohm;
                    pc.effective_er = est.effective_er;
                } else {
                    pc.impedance_ready = false;
                    pc.impedance_unavailable_reason = pc.ref_gap_reason;
                }

                if (lcal) {
                    pc.delay_ready = true;
                    pc.delay_calibrated = true;
                    pc.ps_per_um = lcal->ps_per_mm / 1000.0;
                    any_calibrated_delay = true;
                    max_cal_uncertainty_pct = std::max(max_cal_uncertainty_pct, lcal->uncertainty_percent);
                } else {
                    pc.delay_ready = true;
                    pc.delay_calibrated = false;
                    pc.ps_per_um = est.ps_per_um;
                    any_estimated_delay = true;
                    if (pc.in_reference_gap) any_ref_gap_delay_caveat = true;
                }

                auto lpi_it = layer_prop_map.find(pc.layer);
                if (lpi_it == layer_prop_map.end() ||
                    (pc.coupled && !pc.delay_calibrated && lpi_it->second.source == "analytical_stackup_model_uncoupled")) {
                    LayerPropagationInfo lpi;
                    lpi.layer = pc.layer;
                    lpi.topology = di.topology;
                    lpi.effective_er = est.effective_er;
                    lpi.ps_per_mm = pc.ps_per_um * 1000.0;
                    lpi.calibration_status = pc.delay_calibrated ? DelayCalibrationStatus::Calibrated
                                                                 : DelayCalibrationStatus::Estimated;
                    lpi.source = pc.delay_calibrated
                                     ? (lcal->source.empty() ? cal->source : lcal->source)
                                     : (pc.coupled ? "analytical_stackup_model" : "analytical_stackup_model_uncoupled");
                    layer_prop_map[pc.layer] = std::move(lpi);
                }
            } else if (lcal) {
                // Calibrated propagation delay can evaluate delay even without analytical stackup!
                pc.delay_ready = true;
                pc.delay_calibrated = true;
                pc.ps_per_um = lcal->ps_per_mm / 1000.0;
                any_calibrated_delay = true;
                max_cal_uncertainty_pct = std::max(max_cal_uncertainty_pct, lcal->uncertainty_percent);
                pc.impedance_ready = false;
                pc.impedance_unavailable_reason = di.missing_reasons.empty()
                                                      ? "stackup missing; impedance unavailable"
                                                      : di.missing_reasons.front();
                if (layer_prop_map.find(pc.layer) == layer_prop_map.end()) {
                    LayerPropagationInfo lpi;
                    lpi.layer = pc.layer;
                    lpi.topology = sp.topology;
                    lpi.ps_per_mm = lcal->ps_per_mm;
                    lpi.calibration_status = DelayCalibrationStatus::Calibrated;
                    lpi.source = lcal->source.empty() ? cal->source : lcal->source;
                    layer_prop_map[pc.layer] = std::move(lpi);
                }
            } else {
                all_pieces_delay_ready = false;
                pc.delay_ready = false;
                pc.impedance_ready = false;
                pc.impedance_unavailable_reason = di.missing_reasons.empty()
                                                      ? "stackup electrical inputs unavailable"
                                                      : di.missing_reasons.front();
            }

            if (pc.delay_ready) {
                pc.start_delay_ps = running_delay_ps;
                running_delay_ps += pc.length_um * pc.ps_per_um;
                pc.end_delay_ps = running_delay_ps;
            }
            out.pieces.push_back(std::move(pc));
        }
    }
    flush_uncoupled();

    // Evaluate via barrel delays on this leg.
    bool all_vias_delay_ready = true;
    double via_delay_sum = 0.0;
    for (const auto& vt : leg.vias) {
        ViaEvent ve;
        ve.dist_um = vt.dist_along_leg_um;
        ve.length_um = vt.barrel_length_um.value_or(0);
        ve.from_layer = vt.from_layer;
        ve.to_layer = vt.to_layer;
        ve.pos_um = vt.position_um;

        bool vcal = false;
        std::string vreason;
        const double vd = compute_via_barrel_delay_ps(pcb.stackup, vt, cal, options, vcal, vreason);
        if (vd >= 0.0) {
            ve.delay_ready = true;
            ve.delay_ps = vd;
            via_delay_sum += vd;
            if (vcal) {
                any_calibrated_delay = true;
                if (const auto* vc = find_via_calibration(cal, vt.from_layer, vt.to_layer)) {
                    max_cal_uncertainty_pct = std::max(max_cal_uncertainty_pct, vc->uncertainty_percent);
                }
            } else {
                any_estimated_delay = true;
            }
        } else {
            all_vias_delay_ready = false;
            push_unique(missing_inputs, vreason);
        }
        out.via_events.push_back(std::move(ve));
    }

    out.copper_delay_ps = running_delay_ps;
    out.via_delay_ps = via_delay_sum;
    out.delay_ready = all_pieces_delay_ready && all_vias_delay_ready && !out.pieces.empty();

    // Package delay accounting (source and load pads).
    bool used_die_delay = false;
    bool used_die_length_est = false;
    auto resolve_pkg_delay = [&](const std::optional<DiffPairEndpoint>& ep, double fallback_ps_per_um,
                                 double& dst_ps) {
        dst_ps = 0.0;
        if (!ep) return;
        if (ep->package_delay_ps) {
            dst_ps = *ep->package_delay_ps;
            used_die_delay = true;
        } else if (ep->package_length_um && *ep->package_length_um > 0.0 && out.delay_ready &&
                   fallback_ps_per_um > 0.0) {
            dst_ps = (*ep->package_length_um) * fallback_ps_per_um;
            used_die_length_est = true;
            push_unique(model_assumptions,
                        "pad die_length without explicit die_delay converted to delay using connected pad-layer "
                        "propagation velocity (package substrate velocity may differ)");
        }
    };
    const double src_rate = out.pieces.empty() ? 0.0 : out.pieces.front().ps_per_um;
    const double dst_rate = out.pieces.empty() ? 0.0 : out.pieces.back().ps_per_um;
    resolve_pkg_delay(leg.source_pad, src_rate, out.source_pkg_delay_ps);
    resolve_pkg_delay(leg.load_pad, dst_rate, out.load_pkg_delay_ps);

    if (used_die_delay && used_die_length_est) out.package_delay_source = "mixed";
    else if (used_die_delay) out.package_delay_source = "die_delay";
    else if (used_die_length_est) out.package_delay_source = "estimated_from_die_length";
    else out.package_delay_source = "none";

    out.total_delay_ps = out.source_pkg_delay_ps + out.copper_delay_ps + out.via_delay_ps + out.load_pkg_delay_ps;
}

// Build impedance profile samples and contiguous out-of-band spans for one leg.
void build_leg_impedance_profile(const std::string& leg_label, const LegAnalysis& la,
                                 const DiffPairInspectOptions& options,
                                 const std::optional<double>& target_min,
                                 const std::optional<double>& target_max,
                                 std::vector<ImpedanceSample>& samples_out,
                                 std::vector<ImpedanceOutOfBandSpan>& oob_out,
                                 double& min_z, double& max_z, double& sum_z_w, double& sum_w) {
    const double step = std::max(10.0, options.sample_step_um);
    bool in_oob = false;
    ImpedanceOutOfBandSpan cur_oob;

    auto flush_oob = [&]() {
        if (in_oob && cur_oob.length_um >= 1.0) {
            cur_oob.mid_um = (cur_oob.start_um + cur_oob.end_um) * 0.5;
            cur_oob.reason = "estimated Z_diff " + format_clean_num(cur_oob.min_z_diff_ohm, 2) + ".." +
                             format_clean_num(cur_oob.max_z_diff_ohm, 2) + " ohm outside target band " +
                             format_clean_num(cur_oob.target_min_ohm, 2) + ".." +
                             format_clean_num(cur_oob.target_max_ohm, 2) + " ohm";
            oob_out.push_back(cur_oob);
        }
        in_oob = false;
    };

    for (const auto& pc : la.pieces) {
        if (pc.length_um <= kEpsUm) continue;
        const int n_sub = std::max(1, static_cast<int>(std::ceil(pc.length_um / step)));

        std::optional<bool> piece_in_band;
        if (pc.impedance_ready && pc.z_diff_ohm) {
            min_z = std::min(min_z, *pc.z_diff_ohm);
            max_z = std::max(max_z, *pc.z_diff_ohm);
            sum_z_w += (*pc.z_diff_ohm) * pc.length_um;
            sum_w += pc.length_um;
            if (target_min && target_max) {
                piece_in_band = (*pc.z_diff_ohm >= *target_min - 1e-6 && *pc.z_diff_ohm <= *target_max + 1e-6);
            }
        }

        for (int i = 0; i < n_sub; ++i) {
            const double frac = (static_cast<double>(i) + 0.5) / n_sub;
            ImpedanceSample s;
            s.leg = leg_label;
            s.layer = pc.layer;
            s.pos_um = pc.start_um + (pc.end_um - pc.start_um) * frac;
            s.distance_from_source_um = pc.start_dist_um + pc.length_um * frac;
            s.coupled = pc.coupled;
            s.width_um = pc.width_um;
            s.gap_um = pc.edge_gap_um;
            s.topology = pc.topology;
            s.available = pc.impedance_ready;
            s.z0_ohm = pc.z0_ohm;
            s.z_diff_ohm = pc.z_diff_ohm;
            s.effective_er = pc.effective_er;
            s.in_band = piece_in_band;
            s.unavailable_reason = pc.impedance_unavailable_reason;
            samples_out.push_back(std::move(s));
        }

        if (piece_in_band && !*piece_in_band && pc.z_diff_ohm) {
            const bool contiguous = in_oob && cur_oob.layer == pc.layer && cur_oob.coupled == pc.coupled &&
                                    std::abs(pc.start_dist_um - cur_oob.end_dist_um) <= 2.0;
            if (!contiguous) {
                flush_oob();
                in_oob = true;
                cur_oob = ImpedanceOutOfBandSpan{};
                cur_oob.leg = leg_label;
                cur_oob.layer = pc.layer;
                cur_oob.coupled = pc.coupled;
                cur_oob.start_um = pc.start_um;
                cur_oob.end_um = pc.end_um;
                cur_oob.start_dist_um = pc.start_dist_um;
                cur_oob.end_dist_um = pc.end_dist_um;
                cur_oob.length_um = pc.length_um;
                cur_oob.min_z_diff_ohm = *pc.z_diff_ohm;
                cur_oob.max_z_diff_ohm = *pc.z_diff_ohm;
                cur_oob.target_min_ohm = *target_min;
                cur_oob.target_max_ohm = *target_max;
            } else {
                cur_oob.end_um = pc.end_um;
                cur_oob.end_dist_um = pc.end_dist_um;
                cur_oob.length_um += pc.length_um;
                cur_oob.min_z_diff_ohm = std::min(cur_oob.min_z_diff_ohm, *pc.z_diff_ohm);
                cur_oob.max_z_diff_ohm = std::max(cur_oob.max_z_diff_ohm, *pc.z_diff_ohm);
            }
        } else {
            flush_oob();
        }
    }
    flush_oob();
}

// Build monotone wavefront skew profile (tracking opposing-bend cancellation) and locate signed peaks.
void build_wavefront_skew_profile(const LegAnalysis& la_p, const LegAnalysis& la_n,
                                  const DiffPairInspectOptions& options, bool delay_available,
                                  std::vector<SkewProfileSample>& profile_out,
                                  PeakMismatchLocation& peak_len_out,
                                  PeakMismatchLocation& peak_delay_out,
                                  std::vector<PhaseStation>& path) {
    struct MatchInterval {
        double sp0 = 0.0;
        double sp1 = 0.0;
        double sn0 = 0.0;
        double sn1 = 0.0;
        double weight = 0.0;
        bool coupled = false;
    };
    std::vector<MatchInterval> cands;
    for (const auto& pc : la_p.pieces) {
        if (!pc.has_wavefront_mate || pc.length_um <= 1e-3) continue;
        // Require forward mate progression along the piece.
        if (pc.mate_end_dist_um + 1.0 < pc.mate_start_dist_um) continue;
        MatchInterval mi;
        mi.sp0 = pc.start_dist_um;
        mi.sp1 = pc.end_dist_um;
        mi.sn0 = pc.mate_start_dist_um;
        mi.sn1 = std::max(pc.mate_start_dist_um, pc.mate_end_dist_um);
        mi.weight = pc.length_um * (pc.coupled ? 2.0 : 1.0);
        mi.coupled = pc.coupled;
        cands.push_back(mi);
    }

    // Weighted longest monotone chain in (sp, sn) so stray parallel coincidences cannot jump backwards.
    std::vector<MatchInterval> selected;
    if (!cands.empty()) {
        const std::size_t m = cands.size();
        std::vector<double> dp(m, 0.0);
        std::vector<int> prev(m, -1);
        std::size_t best_i = 0;
        for (std::size_t i = 0; i < m; ++i) {
            dp[i] = cands[i].weight;
            for (std::size_t j = 0; j < i; ++j) {
                if (cands[i].sp0 + 1.0 >= cands[j].sp1 && cands[i].sn0 + 1.0 >= cands[j].sn1) {
                    if (dp[j] + cands[i].weight > dp[i] + 1e-9) {
                        dp[i] = dp[j] + cands[i].weight;
                        prev[i] = static_cast<int>(j);
                    }
                }
            }
            if (dp[i] > dp[best_i]) best_i = i;
        }
        for (int cur = static_cast<int>(best_i); cur >= 0; cur = prev[static_cast<std::size_t>(cur)]) {
            selected.push_back(cands[static_cast<std::size_t>(cur)]);
        }
        std::reverse(selected.begin(), selected.end());
    }

    struct Anchor {
        double sp = 0.0;
        double sn = 0.0;
        bool coupled_into = false;
    };
    std::vector<Anchor> anchors;
    anchors.push_back({0.0, 0.0, false});

    auto push_anchor = [&](double sp, double sn, bool coupled_into) {
        sp = std::clamp(sp, anchors.back().sp, la_p.copper_length_um);
        sn = std::clamp(sn, anchors.back().sn, la_n.copper_length_um);
        if (std::abs(sp - anchors.back().sp) <= 1e-3 && std::abs(sn - anchors.back().sn) <= 1e-3) {
            return;
        }
        anchors.push_back({sp, sn, coupled_into});
    };

    // Merge paired via transitions as monotone wavefront anchors alongside coupled interval anchors.
    struct ViaAnchor {
        double sp = 0.0;
        double sn = 0.0;
    };
    std::vector<ViaAnchor> paired_via_anchors;
    std::vector<bool> used_vn(la_n.via_events.size(), false);
    for (const auto& vp : la_p.via_events) {
        int best_j = -1;
        double best_d = 3500.0;
        for (std::size_t j = 0; j < la_n.via_events.size(); ++j) {
            if (used_vn[j]) continue;
            const auto& vn = la_n.via_events[j];
            if (vp.from_layer != vn.from_layer || vp.to_layer != vn.to_layer) continue;
            const double d = norm(vp.pos_um - vn.pos_um);
            if (d < best_d) {
                best_d = d;
                best_j = static_cast<int>(j);
            }
        }
        if (best_j >= 0) {
            used_vn[static_cast<std::size_t>(best_j)] = true;
            paired_via_anchors.push_back({vp.dist_um, la_n.via_events[static_cast<std::size_t>(best_j)].dist_um});
        }
    }

    std::size_t vi_idx = 0;
    for (const auto& mi : selected) {
        while (vi_idx < paired_via_anchors.size() && paired_via_anchors[vi_idx].sp < mi.sp0 - 1.0) {
            if (paired_via_anchors[vi_idx].sn <= mi.sn0 + 1.0) {
                push_anchor(paired_via_anchors[vi_idx].sp, paired_via_anchors[vi_idx].sn, false);
            }
            ++vi_idx;
        }
        push_anchor(mi.sp0, mi.sn0, false);
        push_anchor(mi.sp1, mi.sn1, mi.coupled);
    }
    while (vi_idx < paired_via_anchors.size()) {
        push_anchor(paired_via_anchors[vi_idx].sp, paired_via_anchors[vi_idx].sn, false);
        ++vi_idx;
    }
    push_anchor(la_p.copper_length_um, la_n.copper_length_um, false);

    if (options.dynamic_phase && delay_available) {
        // Split both legs at every change of slope. A display sample can miss a short bend.
        std::size_t vp = 0, vn = 0;
        auto leg_at = [](const LegAnalysis& leg, double d, std::size_t& via) {
            auto it = std::lower_bound(leg.pieces.begin(), leg.pieces.end(), d,
                [](const ElementaryPiece& pc, double x) { return pc.end_dist_um < x; });
            if (it == leg.pieces.end()) --it;
            const double f = std::clamp((d - it->start_dist_um) / it->length_um, 0.0, 1.0);
            PhaseLeg value{it->start_um + (it->end_um - it->start_um) * f, it->layer, d,
                           std::lerp(it->start_delay_ps, it->end_delay_ps, f)};
            while (via < leg.via_events.size() && leg.via_events[via].dist_um <= d + 1e-6) {
                const auto& event = leg.via_events[via++];
                value.step_ps += event.delay_ps;
                value.step_um += event.length_um;
                value.layer = event.to_layer;
            }
            return value;
        };
        auto add = [&](double p, double n) {
            path.push_back({leg_at(la_p, p, vp), leg_at(la_n, n, vn)});
        };
        add(0, 0);
        for (std::size_t i = 1; i < anchors.size(); ++i) {
            const auto& a = anchors[i - 1];
            const auto& b = anchors[i];
            std::vector<double> cuts;
            auto split = [&](const LegAnalysis& leg, double from, double to) {
                auto pc = std::upper_bound(leg.pieces.begin(), leg.pieces.end(), from,
                    [](double x, const ElementaryPiece& piece) { return x < piece.end_dist_um; });
                for (; pc != leg.pieces.end() && pc->end_dist_um < to; ++pc)
                    cuts.push_back((pc->end_dist_um - from) / (to - from));
            };
            split(la_p, a.sp, b.sp);
            split(la_n, a.sn, b.sn);
            std::sort(cuts.begin(), cuts.end());
            for (auto u : cuts) {
                const double p = std::lerp(a.sp, b.sp, u), n = std::lerp(a.sn, b.sn, u);
                if (p + n > 2 * path.back().distance_um() && p + n < b.sp + b.sn) add(p, n);
            }
            add(b.sp, b.sn);
        }
        path.front().p.step_ps += la_p.source_pkg_delay_ps;
        path.front().n.step_ps += la_n.source_pkg_delay_ps;
        path.front().p.step_um += la_p.source_pkg_len_um;
        path.front().n.step_um += la_n.source_pkg_len_um;
        path.back().p.step_ps += la_p.load_pkg_delay_ps;
        path.back().n.step_ps += la_n.load_pkg_delay_ps;
        path.back().p.step_um += la_p.load_pkg_len_um;
        path.back().n.step_um += la_n.load_pkg_len_um;
    }

    // Sample monotonically across consecutive anchors.
    const double step = std::max(25.0, options.sample_step_um);
    auto emit_station = [&](double sp, double sn, bool coupled, bool include_load_pkg) {
        Vec2 pos_p, pos_n;
        std::string layer_p, layer_n;
        double len_p = 0.0, len_n = 0.0;
        std::optional<double> del_p, del_n;
        la_p.sample_at(sp, pos_p, layer_p, len_p, del_p, include_load_pkg);
        la_n.sample_at(sn, pos_n, layer_n, len_n, del_n, include_load_pkg);

        SkewProfileSample s;
        s.layer = layer_p.empty() ? layer_n : layer_p;
        s.coupled = coupled;
        s.leg_p_pos_um = pos_p;
        s.leg_p_dist_um = sp;
        s.leg_n_pos_um = pos_n;
        s.leg_n_dist_um = sn;
        s.signed_length_mismatch_um = len_p - len_n;
        if (delay_available && del_p && del_n) {
            s.signed_delay_skew_ps = *del_p - *del_n;
        }
        profile_out.push_back(std::move(s));
    };

    emit_station(0.0, 0.0, false, false);
    for (std::size_t i = 0; i + 1 < anchors.size(); ++i) {
        const auto& a = anchors[i];
        const auto& b = anchors[i + 1];
        const double span_max = std::max(b.sp - a.sp, b.sn - a.sn);
        const int n_sub = std::max(1, static_cast<int>(std::ceil(span_max / step)));
        for (int k = 1; k <= n_sub; ++k) {
            const double u = static_cast<double>(k) / n_sub;
            emit_station(a.sp + (b.sp - a.sp) * u, a.sn + (b.sn - a.sn) * u, b.coupled_into, false);
        }
    }
    if (std::abs(la_p.load_pkg_len_um - la_n.load_pkg_len_um) > 1e-6 ||
        std::abs(la_p.load_pkg_delay_ps - la_n.load_pkg_delay_ps) > 1e-6) {
        emit_station(la_p.copper_length_um, la_n.copper_length_um, false, true);
    }

    // Extract peak signed local length mismatch and peak signed local delay skew.
    // Strict > best + tolerance ensures a plateau starting at the first bend locates the peak AT the first bend!
    auto populate_peak = [](const SkewProfileSample& s, double val, PeakMismatchLocation& dst) {
        dst.valid = true;
        dst.signed_value = val;
        dst.abs_value = std::abs(val);
        if (dst.abs_value <= 1e-6) {
            dst.sign = "0";
            dst.leg = "pair";
            dst.pos_um = (s.leg_p_pos_um + s.leg_n_pos_um) * 0.5;
            dst.distance_from_source_um = 0.5 * (s.leg_p_dist_um + s.leg_n_dist_um);
        } else if (val > 0.0) {
            dst.sign = "+";
            dst.leg = "P";
            dst.pos_um = s.leg_p_pos_um;
            dst.distance_from_source_um = s.leg_p_dist_um;
        } else {
            dst.sign = "-";
            dst.leg = "N";
            dst.pos_um = s.leg_n_pos_um;
            dst.distance_from_source_um = s.leg_n_dist_um;
        }
        dst.layer = s.layer;
        dst.leg_p_pos_um = s.leg_p_pos_um;
        dst.leg_p_distance_from_source_um = s.leg_p_dist_um;
        dst.leg_n_pos_um = s.leg_n_pos_um;
        dst.leg_n_distance_from_source_um = s.leg_n_dist_um;
    };

    double best_len_abs = -1.0;
    double best_del_abs = -1.0;
    for (const auto& s : profile_out) {
        const double al = std::abs(s.signed_length_mismatch_um);
        if (best_len_abs < 0.0 || al > best_len_abs + 1e-3) {
            best_len_abs = al;
            populate_peak(s, s.signed_length_mismatch_um, peak_len_out);
        }
        if (s.signed_delay_skew_ps) {
            const double ad = std::abs(*s.signed_delay_skew_ps);
            if (best_del_abs < 0.0 || ad > best_del_abs + 1e-4) {
                best_del_abs = ad;
                populate_peak(s, *s.signed_delay_skew_ps, peak_delay_out);
            }
        }
    }
}

void evaluate_leg_transitions(const KiCadPcb& pcb, const DiffPairIntent& intent,
                              const RoutedPairLeg& leg, const DiffPairInspectOptions& options,
                              const std::optional<PairDelayCalibration>& cal,
                              std::vector<LayerTransitionReport>& out) {
    auto has_any_filled_zones = [&]() {
        for (const auto& z : pcb.zones) {
            if (!z.is_keepout && !z.filled_polygons.empty()) return true;
        }
        return false;
    };
    const bool board_has_zones = has_any_filled_zones();

    for (const auto& vt : leg.vias) {
        LayerTransitionReport tr;
        tr.leg = leg.leg;
        tr.from_layer = vt.from_layer;
        tr.to_layer = vt.to_layer;
        tr.position_um = vt.position_um;
        tr.distance_from_source_um = vt.dist_along_leg_um;
        tr.via_type = vt.via_type;
        tr.barrel_length_um = vt.barrel_length_um;
        tr.transition_permitted = vt.transition_permitted;
        tr.transition_note = vt.transition_note;

        bool vcal = false;
        std::string vreason;
        const double vd = compute_via_barrel_delay_ps(pcb.stackup, vt, cal, options, vcal, vreason);
        if (vd >= 0.0) tr.via_delay_ps = vd;

        const auto refs_from = active_reference_layers_for(pcb, intent, vt.from_layer);
        const auto refs_to = active_reference_layers_for(pcb, intent, vt.to_layer);

        if (refs_from.empty() || refs_to.empty() ||
            (!pcb.stackup.has_stackup && intent.reference_layers.empty() && !board_has_zones)) {
            tr.status = vt.transition_permitted ? CheckStatus::Unavailable : CheckStatus::Fail;
            tr.reason = vt.transition_permitted
                            ? "stackup and reference layers unavailable; return-via requirement cannot be verified"
                            : vt.transition_note;
            out.push_back(std::move(tr));
            continue;
        }

        // Check whether from_layer and to_layer share an adjacent reference plane.
        std::string shared_ref;
        for (const auto& r1 : refs_from) {
            if (std::find(refs_to.begin(), refs_to.end(), r1) != refs_to.end()) {
                shared_ref = r1;
                break;
            }
        }
        if (!shared_ref.empty()) {
            tr.return_via_required = false;
            tr.status = vt.transition_permitted ? CheckStatus::Pass : CheckStatus::Fail;
            tr.reason = vt.transition_permitted
                            ? ("shared reference layer " + shared_ref + "; no return stitching via required")
                            : vt.transition_note;
            out.push_back(std::move(tr));
            continue;
        }

        tr.return_via_required = true;

        // Collect qualifying reference nets.
        std::set<std::string> ref_nets(intent.reference_nets.begin(), intent.reference_nets.end());
        if (ref_nets.empty()) {
            auto collect_layer_nets = [&](const std::vector<std::string>& rlayers) {
                for (const auto& rl : rlayers) {
                    for (const auto* poly : pcb.filled_polygons_on_layer(rl)) {
                        if (!poly->net_name.empty() && poly->net_name != intent.net_p &&
                            poly->net_name != intent.net_n) {
                            ref_nets.insert(poly->net_name);
                        }
                    }
                }
            };
            collect_layer_nets(refs_from);
            collect_layer_nets(refs_to);
            if (ref_nets.empty()) {
                for (const auto& n : pcb.nets) {
                    if (n.name == "GND" || n.name == "/GND" || n.name == "AGND" || n.name == "DGND" ||
                        n.name == "PGND" || n.name == "VSS") {
                        ref_nets.insert(n.name);
                    }
                }
            }
        }

        double best_dist = std::numeric_limits<double>::infinity();
        std::string best_net;
        Vec2 best_pos;

        auto test_site = [&](Vec2 pos, const std::string& net_name, const std::vector<std::string>& span) {
            if (net_name.empty() || net_name == intent.net_p || net_name == intent.net_n) return;
            if (!ref_nets.empty() && !ref_nets.count(net_name)) return;
            bool hits_from = false;
            bool hits_to = false;
            for (const auto& r1 : refs_from) {
                if (std::find(span.begin(), span.end(), r1) != span.end()) hits_from = true;
            }
            for (const auto& r2 : refs_to) {
                if (std::find(span.begin(), span.end(), r2) != span.end()) hits_to = true;
            }
            if (!hits_from || !hits_to) return;
            const double dist = norm(pos - vt.position_um);
            if (dist < best_dist) {
                best_dist = dist;
                best_net = net_name;
                best_pos = pos;
            }
        };

        for (const auto& v : pcb.vias) test_site(v.position_um, v.net_name, v.span_layers);
        for (const auto& fp : pcb.footprints) {
            for (const auto& p : fp.pads) {
                if (p.drill_um > kEpsUm) test_site(p.position_um, p.net_name, p.copper_layers);
            }
        }

        if (std::isfinite(best_dist)) {
            tr.nearest_return_via_um = best_dist;
            tr.nearest_return_via_net = best_net;
            tr.nearest_return_via_pos_um = best_pos;
        }

        if (std::isfinite(best_dist) && best_dist <= options.return_via_max_distance_um + kEpsUm) {
            tr.return_via_found = true;
            tr.status = vt.transition_permitted ? CheckStatus::Pass : CheckStatus::Fail;
            tr.reason = vt.transition_permitted
                            ? ("return stitching via on '" + best_net + "' at " +
                               format_clean_num(best_dist / 1000.0, 3) + " mm")
                            : vt.transition_note;
        } else {
            tr.return_via_found = false;
            tr.status = CheckStatus::Fail;
            std::string miss = "layer transition " + vt.from_layer + " -> " + vt.to_layer +
                               " has no reference-net return via within " +
                               format_clean_num(options.return_via_max_distance_um / 1000.0, 3) + " mm bridging " +
                               refs_from.front() + " and " + refs_to.front();
            if (std::isfinite(best_dist)) {
                miss += " (nearest on '" + best_net + "' is " +
                        format_clean_num(best_dist / 1000.0, 3) + " mm away)";
            }
            tr.reason = vt.transition_permitted ? std::move(miss) : (vt.transition_note + "; " + miss);
        }
        out.push_back(std::move(tr));
    }
}

// Use the native tracks for KiCad totals. The run check uses the ordered path
// and its chord segments. Chords do not give the radius or the arc length.
struct PairTrack {
    const KiCadSegment& track;
    const KiCadArc* arc;
    const KiCadDruConstraint* gap;
};

struct PairProjection {
    Vec2 p, n;  // Test the copper on this line across the gap.
    double min_gap_um, max_gap_um, credit_um;
    Vec2 other_p, other_n;
};

Vec2 pair_nm(Vec2 v) {
    return {std::round(v.x * 1000), std::round(v.y * 1000)};
}

// KiCad 10.0.9 tests the infinite lines. A distant intersection outside
// the signed 32-bit board coordinates counts as parallel.
bool pair_lines_intersect(const KiCadSegment& p, const KiCadSegment& n) {
    const Vec2 a = pair_nm(p.start_um), b = pair_nm(n.start_um);
    const Vec2 u = pair_nm(p.end_um) - a, v = pair_nm(n.end_um) - b;
    const double det = cross(v, u);
    const double offset = cross(u, b - a);
    if (det == 0) return offset == 0;
    const Vec2 delta = v * (offset / det);
    auto fits = [](double nm) {
        return nm >= std::numeric_limits<std::int32_t>::min() && nm <= std::numeric_limits<std::int32_t>::max();
    };
    return fits(b.x + std::round(delta.x)) && fits(b.y + std::round(delta.y));
}

std::optional<PairProjection> project_tracks(const KiCadSegment& p, const KiCadSegment& n) {
    const Vec2 dp = p.end_um - p.start_um, dn = n.end_um - n.start_um;
    if (dot(dp, dp) <= 2e-6 || dot(dn, dn) <= 2e-6 || pair_lines_intersect(p, n)) return std::nullopt;
    auto fraction = [&](Vec2 v) { return dot(v - p.start_um, dp) / dot(dp, dp); };
    const double a = fraction(n.start_um), b = fraction(n.end_um);
    const double lo = std::max(0.0, std::min(a, b)), hi = std::min(1.0, std::max(a, b));
    if (hi <= lo) return std::nullopt;
    const Vec2 p0 = p.start_um + dp * lo, p1 = p.start_um + dp * hi;
    auto mate = [&](Vec2 v) { return n.start_um + dn * (dot(v - n.start_um, dn) / dot(dn, dn)); };
    const Vec2 n0 = mate(p0), n1 = mate(p1);
    const double half_width = 0.5 * (p.width_um + n.width_um);
    const double d0 = norm(p0 - n0) - half_width, d1 = norm(p1 - n1) - half_width;
    return PairProjection{d0 <= d1 ? p0 : p1, d0 <= d1 ? n0 : n1,
                          std::min(d0, d1), std::max(d0, d1), norm(pair_nm(n1) - pair_nm(n0)) / 1000,
                          d0 <= d1 ? p1 : p0, d0 <= d1 ? n1 : n0};
}

struct PairArc {
    Vec2 center;
    double radius, start, sweep;
};

PairArc pair_arc(const KiCadArc& arc) {
    const Vec2 a = arc.mid_um - arc.start_um, b = arc.end_um - arc.start_um;
    const double d = 2 * cross(a, b);
    if (d == 0) return {};
    const Vec2 c = arc.start_um + Vec2{(dot(a, a) * b.y - dot(b, b) * a.y) / d,
                                       (dot(b, b) * a.x - dot(a, a) * b.x) / d};
    // A small sweep magnifies the error of the three points. Prefer a center on
    // the 100 or 10 nm grid if all three radii agree to the resolution of the file.
    auto snap = [&](double scale) { return Vec2{std::round(c.x * scale) / scale, std::round(c.y * scale) / scale}; };
    Vec2 center = snap(1000);
    for (double scale : {10.0, 100.0}) {
        const Vec2 candidate = snap(scale);
        const auto [lo, hi] = std::minmax({norm(arc.start_um - candidate), norm(arc.mid_um - candidate),
                                          norm(arc.end_um - candidate)});
        if (hi - lo <= 0.001) {
            center = candidate;
            break;
        }
    }
    const Vec2 start = (d > 0 ? arc.start_um : arc.end_um) - center;
    const Vec2 end = (d > 0 ? arc.end_um : arc.start_um) - center;
    const double sweep = std::atan2(cross(start, end), dot(start, end));
    return {center, norm(arc.start_um - center), std::atan2(start.y, start.x), sweep < 0 ? sweep + 2 * kPi : sweep};
}

std::optional<PairProjection> project_arcs(const KiCadArc& p, const KiCadArc& n) {
    const auto a = pair_arc(p), b = pair_arc(n);
    const double half = 0.5 * std::max(a.radius, b.radius);
    const double offset = norm(a.center - b.center);
    if (offset >= p.width_um || offset > half || std::abs(a.radius - b.radius) > half + kEpsUm)
        return std::nullopt;
    // Express both sweeps in the positive direction and include a wrap at +/- pi.
    for (int turn = -1; turn <= 1; ++turn) {
        const double start = b.start + turn * 2 * kPi;
        const double lo = std::max(a.start, start), hi = std::min(a.start + a.sweep, start + b.sweep);
        if (hi - lo <= 0.001 * kPi / 180) continue;
        const double mid = (lo + hi) * 0.5;
        const Vec2 radial{std::cos(mid), std::sin(mid)};
        auto clipped = [&](const KiCadArc& arc, const PairArc& g) {
            KiCadArc part = arc;
            part.start_um = g.center + Vec2{std::cos(lo), std::sin(lo)} * g.radius;
            part.mid_um = g.center + radial * g.radius;
            part.end_um = g.center + Vec2{std::cos(hi), std::sin(hi)} * g.radius;
            return part;
        };
        const auto cp = clipped(p, a), cn = clipped(n, b);
        const double gap = cp.arc_distance_um(cn) - 0.5 * (p.width_um + n.width_um);
        return PairProjection{cp.mid_um, cn.mid_um, gap, gap, b.radius * (hi - lo), {}, {}};
    }
    return std::nullopt;
}

bool pair_gap_blocked(const KiCadPcb& pcb, const PairTrack& p, const PairTrack& n, const PairProjection& span) {
    const auto& layer = p.track.layer;
    const auto probe = Shape::capsule(span.p, span.n, 0);
    auto connected = [&](const std::string& net, auto distance, double radius) {
        if (p.arc) return net == p.track.net_name || net == n.track.net_name;
        return distance(span.p) <= radius || distance(span.n) <= radius ||
               distance(span.other_p) <= radius || distance(span.other_n) <= radius;
    };
    for (const auto& s : pcb.segments) {
        if (s.layer != layer || &s == &p.track || &s == &n.track) continue;
        if (dist_segment_segment(span.p, span.n, s.start_um, s.end_um) <= s.width_um / 2 &&
            !connected(s.net_name, [&](Vec2 v) { return dist_point_segment(v, s.start_um, s.end_um); }, s.width_um / 2))
            return true;
    }
    for (const auto& a : pcb.arcs) {
        if (a.layer != layer || &a == p.arc || &a == n.arc) continue;
        if (a.distance_to_shape_um(probe) <= a.width_um / 2 &&
            !connected(a.net_name, [&](Vec2 v) { return a.distance_um(v); }, a.width_um / 2)) return true;
    }
    for (const auto& v : pcb.vias) {
        if (!v.spans_layer(layer)) continue;
        if (dist_point_segment(v.position_um, span.p, span.n) <= v.size_um / 2 &&
            !connected(v.net_name, [&](Vec2 x) { return norm(x - v.position_um); }, v.size_um / 2)) return true;
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.on_layer(layer)) continue;
            const Shape shape = pad.copper_shape_world();
            auto exits = [&](const KiCadSegment& t) {
                return point_in_shape(t.start_um, shape) != point_in_shape(t.end_um, shape);
            };
            if (!exits(p.track) && !exits(n.track) && dist_segment_shape(span.p, span.n, shape) == 0) return true;
        }
    }
    return false;
}

// KiCad adds whole nanometers for each track and each overlap.
double whole_nm_um(double length_um) {
    return std::floor(length_um * 1000 + 1e-6) / 1000;
}

double pair_credit(const KiCadPcb& pcb, const PairTrack& p, const PairTrack& n) {
    if (p.track.layer != n.track.layer || bool(p.arc) != bool(n.arc)) return 0;
    const auto span = p.arc ? project_arcs(*p.arc, *n.arc) : project_tracks(p.track, n.track);
    if (!span) return 0;
    for (const auto* gap : {p.gap, n.gap}) {
        if (!gap) continue;
        constexpr double epsilon_um = 0.5;  // KiCad 10.0.9 default DRC tolerance for the gap only.
        if (gap->min_um && span->min_gap_um < *gap->min_um - epsilon_um) return 0;
        if (gap->max_um && *gap->max_um >= 0 && span->max_gap_um > *gap->max_um + epsilon_um) return 0;
    }
    return pair_gap_blocked(pcb, p, n, *span) ? 0 : whole_nm_um(span->credit_um);
}

struct PairRuleScope {
    const KiCadDruRule* rule = nullptr;
    const KiCadDruConstraint* total = nullptr;
    const KiCadDruConstraint* gap = nullptr;
    std::string unknown;
    std::string severity;
};

void keep_highest_severity(std::string& current, const std::string& candidate) {
    if (current.empty() || current == "ignore" || candidate == "error") current = candidate;
}

PairRuleScope pair_scope(const KiCadPcb& pcb, const KiCadDesignRules& rules, const DiffPairIntent& pair,
                         const KiCadSegment& track) {
    PairRuleScope scope;
    bool total_resolved = false;
    // The last applicable rule wins separately for each constraint.
    for (auto it = rules.custom_rules.rbegin(); it != rules.custom_rules.rend(); ++it) {
        for (const auto& c : it->constraints) {
            const bool total = c.kind == "diff_pair_uncoupled" && !total_resolved;
            const bool gap = c.kind == "diff_pair_gap" && !scope.gap;
            if (!total && !gap) continue;
            const auto match = DruRuleEngine::pair_track_matches(pcb, rules, *it, pair, track);
            if (match == false) continue;
            if (!match && scope.unknown.empty()) scope.unknown = it->name.empty() ? "(unnamed)" : it->name;
            if (total) {
                // An unknown condition can be false. Keep the highest possible
                // severity until a definite match excludes all earlier rules.
                if (!scope.rule) {
                    scope.rule = &*it;
                    scope.total = &c;
                }
                keep_highest_severity(scope.severity, it->severity);
                total_resolved = match.has_value();
            } else {
                static const KiCadDruConstraint no_gap;
                scope.gap = it->severity == "ignore" ? &no_gap : &c;
            }
        }
    }
    return scope;
}

void check_uncoupled_totals(const KiCadPcb& pcb, const KiCadDesignRules& rules, DiffPairInspectReport& rep) {
    if (std::none_of(rules.custom_rules.begin(), rules.custom_rules.end(), [](const auto& r) {
            return std::any_of(r.constraints.begin(), r.constraints.end(),
                               [](const auto& c) { return c.kind == "diff_pair_uncoupled"; });
        })) return;

    std::set<std::string> tuned;
    for (const auto* gen : pcb.root.find_all("generated")) {
        const auto* type = gen->find("type");
        const auto* members = gen->find("members");
        if (!type || type->size() < 2 || type->atom_at(1) != "tuning_pattern" || !members) continue;
        for (std::size_t i = 1; i < members->size(); ++i) tuned.insert(members->atom_at(i));
    }

    struct Group {
        PairUncoupledTotal result;
        std::vector<PairTrack> positive, negative;
    };
    std::map<const KiCadDruRule*, Group> groups;
    std::map<std::pair<std::string, std::string>, PairRuleScope> scopes;
    auto add = [&](const KiCadSegment& s, const KiCadArc* arc) {
        const bool positive = s.net_name == rep.intent.net_p;
        if (!positive && s.net_name != rep.intent.net_n) return;
        auto [it, fresh] = scopes.try_emplace(std::make_pair(s.net_name, s.layer));
        if (fresh) it->second = pair_scope(pcb, rules, rep.intent, s);
        const auto& scope = it->second;
        if (!scope.rule || (scope.unknown.empty() && scope.severity == "ignore")) return;
        auto& group = groups[scope.rule];
        auto& r = group.result;
        r.rule = scope.rule->name;
        keep_highest_severity(r.severity, scope.severity);
        r.limit_um = scope.total->max_um;
        if (!scope.unknown.empty()) r.check.unavailable_reason = "Unknown scope for rule '" + scope.unknown + "'.";
        if (!r.limit_um || *r.limit_um < 0) r.check.unavailable_reason = "The rule has no valid maximum.";
        if (tuned.contains(s.uuid)) return;
        (positive ? group.positive : group.negative).push_back({s, arc, scope.gap});
        double length = s.length_um();
        if (arc) {
            const auto g = pair_arc(*arc);
            if (g.radius > 0) length = g.radius * g.sweep;
        }
        (positive ? r.length_p_um : r.length_n_um) += whole_nm_um(length);
    };
    for (const auto& s : pcb.segments) add(s, nullptr);
    for (const auto& a : pcb.arcs) add(a, &a);

    // Emit in file order. The address of a rule must not affect the report.
    for (const auto& rule : rules.custom_rules) {
        const auto it = groups.find(&rule);
        if (it == groups.end()) continue;
        auto& group = it->second;
        auto& r = group.result;
        if (!r.check.unavailable_reason.empty()) {
            r.check.summary = "Unassessed. " + r.check.unavailable_reason;
            rep.warnings.push_back(r.check.summary);
        } else {
            for (const auto& p : group.positive)
                for (const auto& n : group.negative) r.credited_n_um += pair_credit(pcb, p, n);
            r.total_um = std::max(0.0, std::max(r.length_p_um, r.length_n_um) - r.credited_n_um);
            const bool exceeded = r.total_um > *r.limit_um + kEpsUm;
            r.check.status = exceeded ? CheckStatus::Fail : CheckStatus::Pass;
            r.check.summary = "Rule '" + r.rule + "' permits " + format_clean_num(*r.limit_um / 1000, 6) +
                              " mm. The total uncoupled length is " + format_clean_num(r.total_um / 1000, 6) + " mm.";
            if (exceeded) {
                r.check.findings_count = 1;
                const auto& first = (group.positive.empty() ? group.negative : group.positive).front().track;
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::UncoupledTotalExceeded);
                f.check = "diff_pair_uncoupled";
                f.severity = r.severity;
                f.leg = "pair";
                f.layer = first.layer;
                f.pos_um = first.start_um;
                f.length_um = r.total_um;
                f.summary = r.check.summary;
                rep.findings.push_back(std::move(f));
            }
        }
        rep.uncoupled_totals.push_back(std::move(r));
    }
}

bool rule_condition_matches_pair(const std::string& cond, const DiffPairIntent& intent) {
    if (cond.empty()) return true;
    // Extract quoted patterns from NetName / inDiffPair predicates if present; if none are
    // present, treat the rule as board-wide (e.g. "A.Type == 'Track'").
    const bool has_net_filter = (cond.find("NetName") != std::string::npos) ||
                                (cond.find("inDiffPair") != std::string::npos);
    if (!has_net_filter) return true;
    for (std::size_t i = 0; i < cond.size(); ++i) {
        if (cond[i] != '\'' && cond[i] != '"') continue;
        const char q = cond[i];
        const std::size_t j = cond.find(q, i + 1);
        if (j == std::string::npos) break;
        const std::string pat = cond.substr(i + 1, j - i - 1);
        if (glob_match(pat, intent.name) || glob_match(pat, intent.net_p) || glob_match(pat, intent.net_n)) {
            return true;
        }
        i = j;
    }
    return false;
}

void pull_rule_budgets_if_missing(const KiCadDesignRules* rules, const DiffPairIntent& intent,
                                  std::optional<double>& skew_ps,
                                  std::optional<double>& uncoupled_um) {
    if (!rules) return;
    const bool had_skew = skew_ps.has_value();
    const bool had_unc = uncoupled_um.has_value();
    auto tighten_opt = [](std::optional<double>& dst, double v) {
        if (v < 0.0) return;
        dst = dst ? std::min(*dst, v) : v;
    };
    for (const auto& lc : rules->layer_constraints) {
        if (!lc.net_pattern.empty() && !glob_match(lc.net_pattern, intent.net_p) &&
            !glob_match(lc.net_pattern, intent.net_n)) {
            continue;
        }
        if (!had_skew && lc.max_skew_ps) tighten_opt(skew_ps, *lc.max_skew_ps);
        if (!had_unc && lc.max_uncoupled_length_um) tighten_opt(uncoupled_um, *lc.max_uncoupled_length_um);
    }
    for (const auto& dr : rules->custom_rules) {
        if (dr.severity == "ignore") continue;
        if (!rule_condition_matches_pair(dr.condition, intent)) continue;
        for (const auto& c : dr.constraints) {
            if (c.kind == "skew" && !had_skew && c.max_ps) tighten_opt(skew_ps, *c.max_ps);
            if (c.kind == "uncoupled_length" && !had_unc && c.max_um) {
                tighten_opt(uncoupled_um, *c.max_um);
            }
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Calibration property encoding / decoding
// ---------------------------------------------------------------------------

KiCadBoardProperty encode_layer_delay_calibration_property(const PairDelayCalibration& cal) {
    std::ostringstream os;
    os << "(hr_layer_delay_calibration (version 1)";
    if (!cal.source.empty()) os << " (source " << quote_kicad_string(cal.source) << ")";
    os << " (default_uncertainty_percent " << format_clean_num(cal.default_uncertainty_percent, 4) << ")";
    for (const auto& l : cal.layers) {
        os << " (layer " << quote_kicad_string(l.layer) << " (ps_per_mm " << format_clean_num(l.ps_per_mm, 6)
           << ") (uncertainty_percent " << format_clean_num(l.uncertainty_percent, 4) << ")";
        if (!l.source.empty()) os << " (source " << quote_kicad_string(l.source) << ")";
        os << ")";
    }
    for (const auto& v : cal.vias) {
        os << " (via (from " << quote_kicad_string(v.from_layer) << ") (to " << quote_kicad_string(v.to_layer)
           << ") (delay_ps " << format_clean_num(v.delay_ps, 4) << ") (uncertainty_percent "
           << format_clean_num(v.uncertainty_percent, 4) << ")";
        if (!v.source.empty()) os << " (source " << quote_kicad_string(v.source) << ")";
        os << ")";
    }
    os << ")";

    KiCadBoardProperty prop;
    prop.key = kCalibrationPropertyKey;
    prop.value = os.str();
    return prop;
}

std::optional<PairDelayCalibration> decode_layer_delay_calibration_property(
    const KiCadBoardProperty& prop, std::string* error) {
    if (prop.key != kCalibrationPropertyKey) return std::nullopt;
    try {
        const KiCadSExpr root = parse_kicad_sexpr(prop.value);
        if (root.head() != "hr_layer_delay_calibration") {
            if (error) *error = "property '" + prop.key + "' does not start with (hr_layer_delay_calibration ...)";
            return std::nullopt;
        }
        PairDelayCalibration out;
        if (const auto* s = root.find("source"); s && s->size() >= 2) out.source = s->atom_at(1);
        if (const auto* u = root.find("default_uncertainty_percent"); u && u->size() >= 2) {
            out.default_uncertainty_percent = u->number_at(1);
        }
        for (const auto* ln : root.find_all("layer")) {
            if (ln->size() < 2) continue;
            LayerDelayCalibration lc;
            lc.layer = ln->atom_at(1);
            lc.uncertainty_percent = out.default_uncertainty_percent;
            if (const auto* p = ln->find("ps_per_mm"); p && p->size() >= 2) lc.ps_per_mm = p->number_at(1);
            if (const auto* u = ln->find("uncertainty_percent"); u && u->size() >= 2) {
                lc.uncertainty_percent = u->number_at(1);
            }
            if (const auto* s = ln->find("source"); s && s->size() >= 2) lc.source = s->atom_at(1);
            if (!lc.layer.empty() && lc.ps_per_mm > 0.0) out.layers.push_back(std::move(lc));
        }
        for (const auto* vn : root.find_all("via")) {
            ViaDelayCalibration vc;
            vc.uncertainty_percent = out.default_uncertainty_percent;
            if (const auto* f = vn->find("from"); f && f->size() >= 2) vc.from_layer = f->atom_at(1);
            if (const auto* t = vn->find("to"); t && t->size() >= 2) vc.to_layer = t->atom_at(1);
            if (const auto* d = vn->find("delay_ps"); d && d->size() >= 2) vc.delay_ps = d->number_at(1);
            if (const auto* u = vn->find("uncertainty_percent"); u && u->size() >= 2) {
                vc.uncertainty_percent = u->number_at(1);
            }
            if (const auto* s = vn->find("source"); s && s->size() >= 2) vc.source = s->atom_at(1);
            if (!vc.from_layer.empty() && !vc.to_layer.empty()) out.vias.push_back(std::move(vc));
        }
        return out;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return std::nullopt;
    }
}

std::optional<PairDelayCalibration> read_layer_delay_calibration_from_pcb(
    const KiCadPcb& pcb, std::vector<std::string>* warnings) {
    for (const auto& prop : pcb.properties) {
        if (prop.key != kCalibrationPropertyKey) continue;
        std::string err;
        auto cal = decode_layer_delay_calibration_property(prop, &err);
        if (cal) return cal;
        if (warnings) warnings->push_back("failed to decode calibration property: " + err);
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Trunk width, breakout distance, and narrow-leg analysis
// ---------------------------------------------------------------------------

constexpr double kNarrowWidthTolUm = 0.5;

std::vector<double> collect_leg_anchors(const KiCadPcb& pcb, const RoutedPairLeg& leg) {
    std::vector<double> anchors;
    anchors.push_back(0.0);
    anchors.push_back(leg.copper_length_um);
    for (const auto& vt : leg.vias) {
        anchors.push_back(std::clamp(vt.dist_along_leg_um, 0.0, leg.copper_length_um));
    }
    for (const auto* pad : pcb.pads_on_net(leg.net_name)) {
        for (const auto& sp : leg.spans) {
            if (!pad->on_layer(sp.layer)) continue;
            if (dist_point_segment(pad->position_um, sp.start_um, sp.end_um) <= 1.0) {
                const Vec2 d = sp.end_um - sp.start_um;
                const double len2 = dot(d, d);
                const double t = (len2 > kEpsUm) ? std::clamp(dot(pad->position_um - sp.start_um, d) / len2, 0.0, 1.0)
                                                 : 0.0;
                anchors.push_back(sp.start_dist_um + t * sp.length_um);
            }
        }
    }
    std::sort(anchors.begin(), anchors.end());
    std::vector<double> dedup;
    for (double a : anchors) {
        if (dedup.empty() || a - dedup.back() > 1e-3) dedup.push_back(a);
    }
    return dedup;
}

double max_distance_to_anchors(double s0, double s1, const std::vector<double>& anchors) {
    if (anchors.empty()) return s1;
    // Find largest anchor <= s0 + 1e-3 and smallest anchor >= s1 - 1e-3.
    double a_left = anchors.front();
    for (double a : anchors) {
        if (a <= s0 + 1e-3) a_left = a;
        else break;
    }
    double a_right = anchors.back();
    for (auto it = anchors.rbegin(); it != anchors.rend(); ++it) {
        if (*it >= s1 - 1e-3) a_right = *it;
        else break;
    }
    const double mid = 0.5 * (a_left + a_right);
    if (mid >= s0 && mid <= s1) return std::max(0.0, mid - a_left);
    if (s1 < mid) return std::max(0.0, s1 - a_left);
    return std::max(0.0, a_right - s0);
}

void analyze_leg_narrow_runs(const KiCadPcb& pcb, const RoutedPairLeg& leg, double trunk_width_um,
                             const DiffPairTrunkLimits& limits, bool any_narrow_allowance,
                             std::vector<NarrowLegRun>& out_runs, double& narrow_length_out,
                             double& max_breakout_out, double& max_leg_len_out,
                             std::vector<InspectorFinding>& findings_out) {
    narrow_length_out = 0.0;
    const auto anchors = collect_leg_anchors(pcb, leg);

    auto layer_is_permitted = [&](const std::string& layer) -> bool {
        if (!limits.narrow_leg_layers_specified) return true;
        return std::find(limits.narrow_leg_layers.begin(), limits.narrow_leg_layers.end(), layer) !=
               limits.narrow_leg_layers.end();
    };

    struct NarrowPiece {
        std::string layer;
        double width_um = 0.0;
        Vec2 start_um;
        Vec2 end_um;
        double start_dist_um = 0.0;
        double end_dist_um = 0.0;
    };

    std::vector<NarrowPiece> pieces;
    for (const auto& sp : leg.spans) {
        if (sp.length_um <= kEpsUm) continue;
        if (sp.width_um >= trunk_width_um - kNarrowWidthTolUm) continue;

        // Check hard minimum breakout width if specified, or strict trunk width when no narrow allowance is set.
        if (!any_narrow_allowance) {
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::TrunkWidthViolation);
            f.check = "trunk_and_breakout";
            f.leg = leg.leg;
            f.layer = sp.layer;
            f.pos_um = (sp.start_um + sp.end_um) * 0.5;
            f.start_um = sp.start_um;
            f.end_um = sp.end_um;
            f.distance_from_source_um = sp.start_dist_um;
            f.end_distance_from_source_um = sp.end_dist_um;
            f.length_um = sp.length_um;
            f.summary = "leg " + leg.leg + " on " + sp.layer + " has width " +
                        format_clean_num(sp.width_um, 1) + " um below trunk_width_um " +
                        format_clean_num(trunk_width_um, 1) + " um (no narrow legs permitted)";
            findings_out.push_back(std::move(f));
        } else if (limits.breakout_width_um && sp.width_um < *limits.breakout_width_um - kNarrowWidthTolUm) {
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::TrunkWidthViolation);
            f.check = "trunk_and_breakout";
            f.leg = leg.leg;
            f.layer = sp.layer;
            f.pos_um = (sp.start_um + sp.end_um) * 0.5;
            f.start_um = sp.start_um;
            f.end_um = sp.end_um;
            f.distance_from_source_um = sp.start_dist_um;
            f.end_distance_from_source_um = sp.end_dist_um;
            f.length_um = sp.length_um;
            f.summary = "leg " + leg.leg + " on " + sp.layer + " has width " +
                        format_clean_num(sp.width_um, 1) + " um below breakout_width_um " +
                        format_clean_num(*limits.breakout_width_um, 1) + " um";
            findings_out.push_back(std::move(f));
        }

        // Split span at any strictly interior anchor so each narrow run lies within one inter-anchor interval.
        std::vector<double> cuts;
        cuts.push_back(sp.start_dist_um);
        for (double a : anchors) {
            if (a > sp.start_dist_um + 1e-3 && a < sp.end_dist_um - 1e-3) cuts.push_back(a);
        }
        cuts.push_back(sp.end_dist_um);

        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
            const double d0 = cuts[i];
            const double d1 = cuts[i + 1];
            const double t0 = std::clamp((d0 - sp.start_dist_um) / sp.length_um, 0.0, 1.0);
            const double t1 = std::clamp((d1 - sp.start_dist_um) / sp.length_um, 0.0, 1.0);
            const Vec2 p0 = sp.start_um + (sp.end_um - sp.start_um) * t0;
            const Vec2 p1 = sp.start_um + (sp.end_um - sp.start_um) * t1;
            pieces.push_back({sp.layer, sp.width_um, p0, p1, d0, d1});
            narrow_length_out += (d1 - d0);
        }
    }

    auto has_anchor_at = [&](double d) -> bool {
        for (double a : anchors) {
            if (std::abs(a - d) <= 1e-3) return true;
        }
        return false;
    };

    // Merge contiguous narrow pieces on the same layer that do not cross an anchor.
    std::vector<NarrowLegRun> leg_runs;
    for (const auto& pc : pieces) {
        if (!leg_runs.empty() && leg_runs.back().layer == pc.layer &&
            std::abs(leg_runs.back().end_dist_um - pc.start_dist_um) <= 1e-3 &&
            !has_anchor_at(pc.start_dist_um)) {
            auto& cur = leg_runs.back();
            cur.min_width_um = std::min(cur.min_width_um, pc.width_um);
            cur.max_width_um = std::max(cur.max_width_um, pc.width_um);
            cur.end_um = pc.end_um;
            cur.end_dist_um = pc.end_dist_um;
            cur.length_um = cur.end_dist_um - cur.start_dist_um;
            cur.mid_um = (cur.start_um + cur.end_um) * 0.5;
        } else {
            NarrowLegRun run;
            run.leg = leg.leg;
            run.layer = pc.layer;
            run.min_width_um = pc.width_um;
            run.max_width_um = pc.width_um;
            run.start_um = pc.start_um;
            run.end_um = pc.end_um;
            run.mid_um = (pc.start_um + pc.end_um) * 0.5;
            run.start_dist_um = pc.start_dist_um;
            run.end_dist_um = pc.end_dist_um;
            run.length_um = pc.end_dist_um - pc.start_dist_um;
            leg_runs.push_back(std::move(run));
        }
    }

    for (auto& run : leg_runs) {
        run.max_anchor_distance_um = max_distance_to_anchors(run.start_dist_um, run.end_dist_um, anchors);
        if (run.max_anchor_distance_um > max_breakout_out) max_breakout_out = run.max_anchor_distance_um;
        if (run.length_um > max_leg_len_out) max_leg_len_out = run.length_um;

        if (any_narrow_allowance) {
            run.layer_permitted = layer_is_permitted(run.layer);
            if (!run.layer_permitted) {
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::NarrowLegLayerForbidden);
                f.check = "trunk_and_breakout";
                f.leg = run.leg;
                f.layer = run.layer;
                f.pos_um = run.mid_um;
                f.start_um = run.start_um;
                f.end_um = run.end_um;
                f.distance_from_source_um = run.start_dist_um;
                f.end_distance_from_source_um = run.end_dist_um;
                f.length_um = run.length_um;
                f.summary = "leg " + run.leg + " narrow leg (width " + format_clean_num(run.min_width_um, 1) +
                            " um < trunk width " + format_clean_num(trunk_width_um, 1) + " um, length " +
                            format_clean_num(run.length_um / 1000.0, 3) + " mm) is not permitted on layer " +
                            run.layer;
                findings_out.push_back(std::move(f));
            }
            if (limits.max_breakout_um && run.max_anchor_distance_um > *limits.max_breakout_um + 1e-3) {
                run.exceeds_breakout_limit = true;
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::BreakoutLengthExceeded);
                f.check = "trunk_and_breakout";
                f.leg = run.leg;
                f.layer = run.layer;
                f.pos_um = run.mid_um;
                f.start_um = run.start_um;
                f.end_um = run.end_um;
                f.distance_from_source_um = run.start_dist_um;
                f.end_distance_from_source_um = run.end_dist_um;
                f.length_um = run.length_um;
                f.summary = "leg " + run.leg + " narrow breakout on " + run.layer + " reaches " +
                            format_clean_num(run.max_anchor_distance_um / 1000.0, 3) +
                            " mm from nearest pad or via, exceeding max_breakout_mm " +
                            format_clean_num(*limits.max_breakout_um / 1000.0, 3) + " mm";
                findings_out.push_back(std::move(f));
            }
            if (limits.max_leg_length_um && run.length_um > *limits.max_leg_length_um + 1e-3) {
                run.exceeds_leg_length_limit = true;
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::BreakoutLengthExceeded);
                f.check = "trunk_and_breakout";
                f.leg = run.leg;
                f.layer = run.layer;
                f.pos_um = run.mid_um;
                f.start_um = run.start_um;
                f.end_um = run.end_um;
                f.distance_from_source_um = run.start_dist_um;
                f.end_distance_from_source_um = run.end_dist_um;
                f.length_um = run.length_um;
                f.summary = "leg " + run.leg + " narrow leg run on " + run.layer + " has length " +
                            format_clean_num(run.length_um / 1000.0, 3) + " mm, exceeding max_leg_length_mm " +
                            format_clean_num(*limits.max_leg_length_um / 1000.0, 3) + " mm";
                findings_out.push_back(std::move(f));
            }
        }
        out_runs.push_back(std::move(run));
    }
}

// ---------------------------------------------------------------------------
// Pair lookup & main inspection entry points
// ---------------------------------------------------------------------------

std::vector<PairWidthLayerLength> summarize_pair_length_by_width_layer(
    const KiCadPcb& pcb, const RoutedPairView& view, std::optional<double> trunk_width_um) {
    const auto board_layers = pcb.copper_layer_names();
    std::map<std::string, int> layer_order;
    for (int i = 0; i < static_cast<int>(board_layers.size()); ++i) {
        layer_order[board_layers[static_cast<std::size_t>(i)]] = i;
    }

    using Key = std::tuple<int, std::string, long long>;
    std::map<Key, PairWidthLayerLength> buckets;
    auto add_spans = [&](const std::vector<RoutedSpan>& spans, bool is_p) {
        for (const auto& sp : spans) {
            if (sp.length_um <= kEpsUm) continue;
            const auto it = layer_order.find(sp.layer);
            const int ord = (it != layer_order.end()) ? it->second : 1000000;
            const long long w_key = std::llround(sp.width_um * 10.0);
            auto& entry = buckets[{ord, sp.layer, w_key}];
            if (entry.layer.empty()) {
                entry.layer = sp.layer;
                entry.width_um = static_cast<double>(w_key) * 0.1;
                entry.narrow = (trunk_width_um && *trunk_width_um > kNarrowWidthTolUm &&
                                entry.width_um < *trunk_width_um - kNarrowWidthTolUm);
            }
            if (is_p) entry.leg_p_length_um += sp.length_um;
            else entry.leg_n_length_um += sp.length_um;
            entry.total_length_um += sp.length_um;
        }
    };
    add_spans(view.leg_p.spans, true);
    add_spans(view.leg_n.spans, false);

    std::vector<PairWidthLayerLength> out;
    out.reserve(buckets.size());
    for (auto& [_, entry] : buckets) out.push_back(std::move(entry));
    return out;
}

bool resolve_declared_diff_pair(const KiCadPcb& pcb, std::string_view pair_name,
                                DiffPairIntent& out_intent, std::string* error) {
    const auto explicit_pairs = read_pair_intents_from_pcb(pcb);
    for (const auto& p : explicit_pairs) {
        if (p.name == pair_name) {
            out_intent = p;
            resolve_pair_endpoints(pcb, out_intent, nullptr);
            return true;
        }
    }
    for (const auto& p : explicit_pairs) {
        if (p.net_p == pair_name || p.net_n == pair_name) {
            out_intent = p;
            resolve_pair_endpoints(pcb, out_intent, nullptr);
            return true;
        }
    }

    const auto discovered = discover_diff_pairs_by_name(pcb);
    for (const auto& p : discovered) {
        if (p.name == pair_name) {
            out_intent = p;
            resolve_pair_endpoints(pcb, out_intent, nullptr);
            return true;
        }
    }
    for (const auto& p : discovered) {
        if (p.net_p == pair_name || p.net_n == pair_name) {
            out_intent = p;
            resolve_pair_endpoints(pcb, out_intent, nullptr);
            return true;
        }
    }

    if (error) {
        std::ostringstream os;
        os << "differential pair '" << pair_name << "' not found on board";
        std::set<std::string> avail;
        for (const auto& p : explicit_pairs) avail.insert(p.name);
        for (const auto& p : discovered) avail.insert(p.name);
        if (!avail.empty()) {
            os << " (available pairs: ";
            bool first = true;
            for (const auto& nm : avail) {
                if (!first) os << ", ";
                os << nm;
                first = false;
            }
            os << ")";
        }
        *error = os.str();
    }
    return false;
}

DiffPairInspectReport inspect_diff_pair(const KiCadPcb& pcb, const DiffPairIntent& intent,
                                        const KiCadDesignRules* rules,
                                        const DiffPairInspectOptions& options) {
    DiffPairInspectReport rep;
    rep.gap_tolerance_um = options.gap_tolerance_um;
    rep.return_via_max_distance_um = options.return_via_max_distance_um;
    rep.zone_fill_check = check_zone_fills(pcb);
    if (rep.zone_fill_check.has_stale_fills()) {
        rep.warnings.push_back(rep.zone_fill_check.refusal_message());
    }

    // 1. Read-only D1 inspection for copper trace, endpoints, stackup, and reference-copper gaps.
    const RoutedPairView view = inspect_routed_diff_pair(pcb, intent, rules);
    rep.intent = view.intent;
    rep.geometry_complete = view.geometry_complete;
    if (options.dynamic_phase) rep.dynamic_phase.emplace().reason = "The pair is incomplete.";

    // Effective user budgets (options override intent, which overrides rules).
    rep.edge_rate_ps = options.edge_rate_ps ? options.edge_rate_ps : rep.intent.budgets.edge_rate_ps;
    rep.skew_budget_ps = options.skew_limit_ps ? options.skew_limit_ps : rep.intent.budgets.skew_limit_ps;
    rep.skew_budget_um = options.skew_limit_um ? options.skew_limit_um : rep.intent.budgets.skew_limit_um;
    rep.uncoupled_length_limit_um = options.uncoupled_length_limit_um
                                        ? options.uncoupled_length_limit_um
                                        : rep.intent.budgets.uncoupled_length_limit_um;
    rep.target_impedance_ohm = options.target_impedance_ohm
                                   ? options.target_impedance_ohm
                                   : rep.intent.budgets.diff_impedance_ohm;
    rep.impedance_tolerance_ohm = options.impedance_tolerance_ohm
                                      ? options.impedance_tolerance_ohm
                                      : rep.intent.budgets.diff_impedance_tolerance_ohm;
    pull_rule_budgets_if_missing(rules, rep.intent, rep.skew_budget_ps, rep.uncoupled_length_limit_um);

    DiffPairTrunkLimits eff_trunk = rep.intent.trunk_limits;
    if (options.trunk_width_um) eff_trunk.trunk_width_um = *options.trunk_width_um;
    if (options.trunk_gap_um) eff_trunk.trunk_gap_um = *options.trunk_gap_um;
    if (options.breakout_width_um) eff_trunk.breakout_width_um = *options.breakout_width_um;
    if (options.max_breakout_um) eff_trunk.max_breakout_um = *options.max_breakout_um;
    if (options.max_leg_length_um) eff_trunk.max_leg_length_um = *options.max_leg_length_um;
    if (options.max_narrow_share) eff_trunk.max_narrow_share = *options.max_narrow_share;
    if (options.narrow_leg_layers) {
        eff_trunk.narrow_leg_layers_specified = true;
        eff_trunk.narrow_leg_layers = *options.narrow_leg_layers;
    }
    rep.trunk_width_um = eff_trunk.trunk_width_um;
    rep.trunk_gap_um = eff_trunk.trunk_gap_um;
    rep.breakout_width_um = eff_trunk.breakout_width_um;
    rep.max_breakout_um = eff_trunk.max_breakout_um;
    rep.max_leg_length_um = eff_trunk.max_leg_length_um;
    rep.max_narrow_share = eff_trunk.max_narrow_share;
    rep.narrow_leg_layers_specified = eff_trunk.narrow_leg_layers_specified;
    rep.narrow_leg_layers = eff_trunk.narrow_leg_layers;

    // Optional hardware-calibrated propagation data.
    std::optional<PairDelayCalibration> cal = options.calibration;
    if (!cal) cal = read_layer_delay_calibration_from_pcb(pcb, &rep.warnings);

    // Always emit the deferred crosstalk extension check.
    rep.check_crosstalk_screening.status = CheckStatus::Deferred;
    rep.check_crosstalk_screening.summary = "edge-rate-dependent crosstalk screening is deferred to a later extension";
    rep.check_crosstalk_screening.unavailable_reason = "deferred_extension";

    // Populate leg geometry metadata even when incomplete.
    auto init_leg_geom = [](const RoutedPairLeg& src, LegGeometryReport& dst) {
        dst.leg = src.leg;
        dst.net_name = src.net_name;
        dst.complete = src.complete;
        dst.has_branches = src.has_branches;
        dst.copper_length_um = src.copper_length_um;
        if (src.source_pad && src.source_pad->package_length_um) {
            dst.source_package_length_um = *src.source_pad->package_length_um;
        }
        if (src.load_pad && src.load_pad->package_length_um) {
            dst.load_package_length_um = *src.load_pad->package_length_um;
        }
        dst.package_length_um = dst.source_package_length_um + dst.load_package_length_um;
        dst.effective_length_um = dst.copper_length_um + dst.package_length_um;
        dst.via_count = static_cast<int>(src.vias.size());
        dst.errors = src.errors;

        if (!src.vias.empty()) {
            bool all_barrels = true;
            double bsum = 0.0;
            for (const auto& vt : src.vias) {
                if (vt.barrel_length_um) bsum += *vt.barrel_length_um;
                else all_barrels = false;
            }
            if (all_barrels) dst.via_barrel_length_um = bsum;
        } else {
            dst.via_barrel_length_um = 0.0;
        }
    };
    init_leg_geom(view.leg_p, rep.leg_p);
    init_leg_geom(view.leg_n, rep.leg_n);

    rep.delay_p.leg = "P";
    rep.delay_n.leg = "N";

    // Polarity check: no same-layer segment intersection between P and N.
    bool crossed = false;
    Vec2 cross_pos;
    std::string cross_layer;
    for (const auto& sp : view.leg_p.spans) {
        for (const auto& sn : view.leg_n.spans) {
            if (sp.layer != sn.layer) continue;
            if (segments_intersect(sp.start_um, sp.end_um, sn.start_um, sn.end_um)) {
                crossed = true;
                cross_pos = (sp.start_um + sp.end_um) * 0.5;
                cross_layer = sp.layer;
                break;
            }
        }
        if (crossed) break;
    }
    rep.polarity_preserved = rep.geometry_complete && !crossed;

    // 2. Connectivity check.
    if (rep.geometry_complete && rep.polarity_preserved) {
        rep.check_connectivity.status = CheckStatus::Pass;
        rep.check_connectivity.summary = "both P and N legs connect source to load with preserved polarity";
    } else {
        rep.check_connectivity.status = CheckStatus::Fail;
        if (!rep.geometry_complete) {
            std::ostringstream os;
            os << "incomplete pair copper";
            if (!view.leg_p.errors.empty()) os << ": " << view.leg_p.errors.front();
            else if (!view.leg_n.errors.empty()) os << ": " << view.leg_n.errors.front();
            rep.check_connectivity.summary = os.str();
            for (const auto& e : view.leg_p.errors) {
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::OpenLeg);
                f.check = "connectivity";
                f.leg = "P";
                f.pos_um = view.leg_p.source_pad ? view.leg_p.source_pad->position_um : Vec2{};
                f.summary = e;
                rep.findings.push_back(std::move(f));
            }
            for (const auto& e : view.leg_n.errors) {
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::OpenLeg);
                f.check = "connectivity";
                f.leg = "N";
                f.pos_um = view.leg_n.source_pad ? view.leg_n.source_pad->position_um : Vec2{};
                f.summary = e;
                rep.findings.push_back(std::move(f));
            }
        } else {
            rep.check_connectivity.summary = "P and N legs intersect on layer " + cross_layer;
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::PolarityCrossing);
            f.check = "connectivity";
            f.leg = "pair";
            f.layer = cross_layer;
            f.pos_um = cross_pos;
            f.summary = rep.check_connectivity.summary;
            rep.findings.push_back(std::move(f));
        }
        rep.check_connectivity.findings_count = static_cast<int>(rep.findings.size());
    }

    if (rules) check_uncoupled_totals(pcb, *rules, rep);
    if (!rep.geometry_complete) {
        const std::string unavail = "pair copper is incomplete";
        rep.delay_unavailable_reason = unavail;
        rep.impedance_unavailable_reason = unavail;
        rep.check_length_skew = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_delay_skew = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_uncoupled_length = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_trunk_and_breakout = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_impedance_band = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_reference_copper = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.check_return_vias = {CheckStatus::Unavailable, unavail, unavail, 0};
        rep.overall_status = CheckStatus::Fail;
        return rep;
    }

    // 3. Determine nominal target width and gap for coupling classification.
    if (eff_trunk.trunk_width_um && *eff_trunk.trunk_width_um > kEpsUm) {
        rep.target_width_um = *eff_trunk.trunk_width_um;
    } else if (rep.intent.preferred_width_um && *rep.intent.preferred_width_um > kEpsUm) {
        rep.target_width_um = *rep.intent.preferred_width_um;
    } else if (view.resolved_rules && view.resolved_rules->effective_width_um > kEpsUm) {
        rep.target_width_um = view.resolved_rules->effective_width_um;
    } else if (!view.leg_p.spans.empty()) {
        rep.target_width_um = view.leg_p.spans.front().width_um;
    }

    const double cos_ang = std::cos(options.angle_tolerance_deg * (kPi / 180.0));
    if (eff_trunk.trunk_gap_um && *eff_trunk.trunk_gap_um > kEpsUm) {
        rep.target_gap_um = *eff_trunk.trunk_gap_um;
    } else if (rep.intent.preferred_gap_um && *rep.intent.preferred_gap_um > kEpsUm) {
        rep.target_gap_um = *rep.intent.preferred_gap_um;
    } else if (view.resolved_rules && view.resolved_rules->effective_gap_um > kEpsUm) {
        rep.target_gap_um = view.resolved_rules->effective_gap_um;
    } else {
        rep.target_gap_um = infer_target_gap_um(view.leg_p, view.leg_n, cos_ang);
        if (rep.target_gap_um) {
            push_unique(rep.model_assumptions,
                        "target coupled edge-to-edge gap (" + format_clean_num(*rep.target_gap_um / 1000.0, 3) +
                            " mm) inferred from length-weighted median parallel spacing");
        }
    }

    const std::optional<double> active_trunk_w =
        eff_trunk.active() ? (eff_trunk.trunk_width_um ? eff_trunk.trunk_width_um : rep.target_width_um)
                           : std::nullopt;
    rep.length_by_width_layer = summarize_pair_length_by_width_layer(pcb, view, active_trunk_w);

    const double eff_target_w = rep.target_width_um.value_or(200.0);
    const double eff_target_g = rep.target_gap_um.value_or(200.0);

    // 4. Elementary decomposition of P and N legs (coupling, uncoupled runs, per-layer propagation, impedance).
    LegAnalysis la_p, la_n;
    std::map<std::string, LayerPropagationInfo> layer_prop_map;
    bool any_solder_mask = false;
    bool any_microstrip = false;
    bool any_stripline = false;
    bool any_calibrated_delay = false;
    bool any_estimated_delay = false;
    bool any_ref_gap_delay_caveat = false;
    double max_cal_uncertainty_pct = 0.0;

    analyze_leg(pcb, view.leg_p, view.leg_n, eff_target_g, eff_target_w, options, cal, la_p, rep.uncoupled_runs,
                layer_prop_map, rep.missing_inputs, rep.model_assumptions, any_solder_mask, any_microstrip,
                any_stripline, any_calibrated_delay, any_estimated_delay, any_ref_gap_delay_caveat,
                max_cal_uncertainty_pct);
    analyze_leg(pcb, view.leg_n, view.leg_p, eff_target_g, eff_target_w, options, cal, la_n, rep.uncoupled_runs,
                layer_prop_map, rep.missing_inputs, rep.model_assumptions, any_solder_mask, any_microstrip,
                any_stripline, any_calibrated_delay, any_estimated_delay, any_ref_gap_delay_caveat,
                max_cal_uncertainty_pct);

    for (auto& [_, lpi] : layer_prop_map) {
        if (lpi.source == "analytical_stackup_model_uncoupled") lpi.source = "analytical_stackup_model";
        rep.layer_propagation.push_back(std::move(lpi));
    }

    // Geometric summary metrics (100% stackup-independent).
    auto summarize_leg_coupling = [&](const LegAnalysis& la, LegGeometryReport& lg) {
        double coupled_len = 0.0;
        for (const auto& pc : la.pieces) {
            if (pc.coupled) coupled_len += pc.length_um;
        }
        lg.coupled_length_um = coupled_len;
        lg.coupled_fraction = (lg.copper_length_um > kEpsUm) ? (coupled_len / lg.copper_length_um) : 0.0;
        double longest = 0.0;
        for (const auto& ur : rep.uncoupled_runs) {
            if (ur.leg == lg.leg && ur.length_um > longest) longest = ur.length_um;
        }
        lg.longest_uncoupled_um = longest;
    };
    summarize_leg_coupling(la_p, rep.leg_p);
    summarize_leg_coupling(la_n, rep.leg_n);

    const double total_cu = rep.leg_p.copper_length_um + rep.leg_n.copper_length_um;
    rep.combined_coupled_fraction =
        (total_cu > kEpsUm) ? ((rep.leg_p.coupled_length_um + rep.leg_n.coupled_length_um) / total_cu) : 0.0;
    rep.max_uncoupled_length_um = std::max(rep.leg_p.longest_uncoupled_um, rep.leg_n.longest_uncoupled_um);

    rep.end_to_end_copper_mismatch_um = rep.leg_p.copper_length_um - rep.leg_n.copper_length_um;
    rep.end_to_end_package_mismatch_um = rep.leg_p.package_length_um - rep.leg_n.package_length_um;
    rep.end_to_end_length_mismatch_um = rep.leg_p.effective_length_um - rep.leg_n.effective_length_um;

    // 5. Delay summary & calibration classification.
    rep.delay_available = la_p.delay_ready && la_n.delay_ready;
    auto fill_leg_delay = [](const LegAnalysis& la, LegDelayReport& ld) {
        ld.available = la.delay_ready;
        if (!la.delay_ready) return;
        ld.copper_delay_ps = la.copper_delay_ps;
        ld.via_delay_ps = la.via_delay_ps;
        ld.source_package_delay_ps = la.source_pkg_delay_ps;
        ld.load_package_delay_ps = la.load_pkg_delay_ps;
        ld.package_delay_ps = la.source_pkg_delay_ps + la.load_pkg_delay_ps;
        ld.package_delay_source = la.package_delay_source;
        ld.total_delay_ps = la.total_delay_ps;
    };
    fill_leg_delay(la_p, rep.delay_p);
    fill_leg_delay(la_n, rep.delay_n);

    if (rep.delay_available) {
        rep.end_to_end_delay_skew_ps = rep.delay_p.total_delay_ps - rep.delay_n.total_delay_ps;
        rep.end_to_end_abs_delay_skew_ps = std::abs(*rep.end_to_end_delay_skew_ps);
        if (rep.edge_rate_ps && *rep.edge_rate_ps > 0.0) {
            rep.skew_fraction_of_edge_rate = (*rep.end_to_end_abs_delay_skew_ps) / (*rep.edge_rate_ps);
        }

        if (any_calibrated_delay && !any_estimated_delay) {
            rep.delay_calibration_status = DelayCalibrationStatus::Calibrated;
            rep.delay_calibration_source = (cal && !cal->source.empty()) ? cal->source : "user_calibration";
            rep.delay_uncertainty_percent = (max_cal_uncertainty_pct > 0.0) ? max_cal_uncertainty_pct : 2.0;
        } else if (any_calibrated_delay && any_estimated_delay) {
            rep.delay_calibration_status = DelayCalibrationStatus::PartiallyCalibrated;
            rep.delay_calibration_source =
                "mixed: " + ((cal && !cal->source.empty()) ? cal->source : std::string("user_calibration")) +
                " + analytical_stackup_model";
            double est_u = any_microstrip ? kMicrostripDelayUncertaintyPct : kStriplineDelayUncertaintyPct;
            if (any_ref_gap_delay_caveat) est_u += 3.0;
            rep.delay_uncertainty_percent = std::max(max_cal_uncertainty_pct, est_u);
        } else {
            rep.delay_calibration_status = DelayCalibrationStatus::Estimated;
            rep.delay_calibration_source = "analytical_stackup_model";
            double est_u = any_microstrip ? kMicrostripDelayUncertaintyPct : kStriplineDelayUncertaintyPct;
            if (any_ref_gap_delay_caveat) est_u += 3.0;
            rep.delay_uncertainty_percent = est_u;
        }
    } else {
        rep.delay_calibration_status = DelayCalibrationStatus::Unavailable;
        rep.delay_unavailable_reason = rep.missing_inputs.empty()
                                           ? "stackup dielectric inputs unavailable for propagation delay"
                                           : rep.missing_inputs.front();
    }

    // 6. Monotone wavefront signed-skew profile and peak local mismatch (opposing-bend cancellation).
    build_wavefront_skew_profile(la_p, la_n, options, rep.delay_available, rep.skew_profile,
                                 rep.peak_local_length_mismatch, rep.peak_local_delay_skew, rep.phase_path);
    if (options.dynamic_phase) {
        if (rep.delay_available) rep.dynamic_phase = check_dynamic_phase(rep.phase_path, *options.dynamic_phase);
        else rep.dynamic_phase->reason = rep.delay_unavailable_reason;
    }

    // 7. Model assumptions (explicit, transparent, deterministic).
    push_unique(rep.model_assumptions, "signed skew convention is P minus N (positive means P is longer/later)");
    push_unique(rep.model_assumptions,
                "local mismatch tracks monotone coupled wavefronts along P and N so opposing bends cancel "
                "end-to-end while locating the signed peak at the first bend");
    if (any_microstrip) {
        push_unique(rep.model_assumptions,
                    "microstrip Z0 and effective Er use Hammerstad-Jensen finite-thickness equations with "
                    "IPC-2141 edge-coupled odd-mode impedance and air-gap odd-mode permittivity shift");
    }
    if (any_stripline) {
        push_unique(rep.model_assumptions,
                    "stripline Z0 and Z_diff use Cohn conformal-mapping equations with finite copper thickness "
                    "and facing-wall odd-mode coupling");
    }
    if (any_solder_mask && !options.model_solder_mask) {
        push_unique(rep.model_assumptions,
                    "outer-layer solder mask loading is not analytically modeled and is absorbed into the "
                    "reported impedance/delay uncertainty band");
    }
    if (!view.leg_p.vias.empty() || !view.leg_n.vias.empty()) {
        if (options.via_return_diameter_um) {
            push_unique(rep.model_assumptions,
                        "Calibration takes precedence over the coaxial via model. The model excludes stubs and pad capacitance.");
            if (rep.delay_uncertainty_percent && rep.delay_calibration_status != DelayCalibrationStatus::Calibrated) {
                rep.delay_uncertainty_percent = std::max(*rep.delay_uncertainty_percent, 20.0);
            }
        } else {
            push_unique(rep.model_assumptions,
                        "via delay uses stackup barrel length and dielectric Er (or supplied calibration); 3D pad/"
                        "antipad parasitic L/C and via stubs are not modeled");
        }
    }
    if (rep.delay_calibration_status == DelayCalibrationStatus::Estimated ||
        rep.delay_calibration_status == DelayCalibrationStatus::PartiallyCalibrated) {
        push_unique(rep.model_assumptions,
                    "stackup-derived propagation delays and impedances are analytical estimates, not "
                    "hardware-calibrated coupon measurements");
    }
    if (any_ref_gap_delay_caveat) {
        push_unique(rep.model_assumptions,
                    "delay across reference-plane gaps uses nominal layer velocity; actual return-path detour "
                    "increases propagation delay and skew uncertainty");
    }

    // 8. Impedance profile & independent impedance_band check.
    std::optional<double> target_min_ohm;
    std::optional<double> target_max_ohm;
    if (rep.target_impedance_ohm && rep.impedance_tolerance_ohm && *rep.target_impedance_ohm > 0.0 &&
        *rep.impedance_tolerance_ohm >= 0.0) {
        target_min_ohm = *rep.target_impedance_ohm - *rep.impedance_tolerance_ohm;
        target_max_ohm = *rep.target_impedance_ohm + *rep.impedance_tolerance_ohm;
    }

    double min_z = std::numeric_limits<double>::infinity();
    double max_z = -std::numeric_limits<double>::infinity();
    double sum_z_w = 0.0;
    double sum_w = 0.0;

    build_leg_impedance_profile("P", la_p, options, target_min_ohm, target_max_ohm, rep.impedance_samples,
                                rep.impedance_out_of_band_spans, min_z, max_z, sum_z_w, sum_w);
    build_leg_impedance_profile("N", la_n, options, target_min_ohm, target_max_ohm, rep.impedance_samples,
                                rep.impedance_out_of_band_spans, min_z, max_z, sum_z_w, sum_w);

    if (sum_w > kEpsUm && std::isfinite(min_z) && std::isfinite(max_z)) {
        rep.impedance_available = true;
        rep.impedance_calibration_status = DelayCalibrationStatus::Estimated;
        rep.impedance_uncertainty_percent =
            any_microstrip ? kMicrostripImpedanceUncertaintyPct : kStriplineImpedanceUncertaintyPct;
        rep.min_z_diff_ohm = min_z;
        rep.max_z_diff_ohm = max_z;
        rep.mean_z_diff_ohm = sum_z_w / sum_w;
    } else {
        rep.impedance_available = false;
        rep.impedance_calibration_status = DelayCalibrationStatus::Unavailable;
        if (!rep.missing_inputs.empty()) {
            rep.impedance_unavailable_reason = rep.missing_inputs.front();
        } else if (!view.leg_p.reference_gaps.empty() || !view.leg_n.reference_gaps.empty()) {
            rep.impedance_unavailable_reason = "no filled reference copper under routed spans; impedance uncontrolled";
        } else {
            rep.impedance_unavailable_reason = "stackup dielectric inputs unavailable for impedance model";
        }
    }

    // 9. Reference copper gaps and split-reference findings (from D1).
    for (const auto& g : view.leg_p.reference_gaps) rep.reference_gaps.push_back(g);
    for (const auto& g : view.leg_n.reference_gaps) rep.reference_gaps.push_back(g);
    for (const auto& iss : view.electrical_issues) {
        if (iss.kind != ElectricalIssueKind::SplitOrAmbiguousReference) continue;
        const auto& spans = (iss.leg == "P") ? view.leg_p.spans : view.leg_n.spans;
        SplitReferenceFinding sf;
        sf.leg = iss.leg;
        sf.layer = iss.signal_layer;
        sf.reference_layer = iss.reference_layer;
        sf.reason = iss.reason;
        if (iss.span_index >= 0 && static_cast<std::size_t>(iss.span_index) < spans.size()) {
            const auto& sp = spans[static_cast<std::size_t>(iss.span_index)];
            sf.start_um = sp.start_um;
            sf.end_um = sp.end_um;
            sf.mid_um = (sp.start_um + sp.end_um) * 0.5;
            sf.start_dist_um = sp.start_dist_um;
            sf.end_dist_um = sp.end_dist_um;
        }
        rep.split_reference_findings.push_back(std::move(sf));
    }

    // 10. Layer transitions & nearby return-via check.
    evaluate_leg_transitions(pcb, rep.intent, view.leg_p, options, cal, rep.layer_transitions);
    evaluate_leg_transitions(pcb, rep.intent, view.leg_n, options, cal, rep.layer_transitions);

    // 11. Independent per-check verdicts & unified finding table for UI highlighting.

    // 11a. length_skew
    if (rep.skew_budget_um) {
        const double abs_mm = std::abs(rep.end_to_end_length_mismatch_um) / 1000.0;
        const double lim_mm = *rep.skew_budget_um / 1000.0;
        if (std::abs(rep.end_to_end_length_mismatch_um) <= *rep.skew_budget_um + 1e-3) {
            rep.check_length_skew.status = CheckStatus::Pass;
            rep.check_length_skew.summary = "end-to-end length mismatch " +
                                            format_clean_num(rep.end_to_end_length_mismatch_um / 1000.0, 4) +
                                            " mm within +/-" + format_clean_num(lim_mm, 4) + " mm budget";
        } else {
            rep.check_length_skew.status = CheckStatus::Fail;
            rep.check_length_skew.findings_count = 1;
            rep.check_length_skew.summary = "end-to-end length mismatch " +
                                            format_clean_num(rep.end_to_end_length_mismatch_um / 1000.0, 4) +
                                            " mm (|" + format_clean_num(abs_mm, 4) + " mm|) exceeds " +
                                            format_clean_num(lim_mm, 4) + " mm budget";
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::LengthSkewExceeded);
            f.check = "length_skew";
            f.leg = rep.peak_local_length_mismatch.leg;
            f.layer = rep.peak_local_length_mismatch.layer;
            f.pos_um = rep.peak_local_length_mismatch.pos_um;
            f.distance_from_source_um = rep.peak_local_length_mismatch.distance_from_source_um;
            f.summary = rep.check_length_skew.summary;
            rep.findings.push_back(std::move(f));
        }
    } else {
        rep.check_length_skew.status = CheckStatus::Unavailable;
        rep.check_length_skew.unavailable_reason = "no skew_budget_mm specified";
        rep.check_length_skew.summary = "geometric length mismatch measured (" +
                                        format_clean_num(rep.end_to_end_length_mismatch_um / 1000.0, 4) +
                                        " mm), but no skew_budget_mm specified";
    }

    // 11b. delay_skew
    if (!rep.delay_available) {
        rep.check_delay_skew.status = CheckStatus::Unavailable;
        rep.check_delay_skew.unavailable_reason = rep.delay_unavailable_reason;
        rep.check_delay_skew.summary = "delay skew unavailable: " + rep.delay_unavailable_reason;
    } else if (rep.skew_budget_ps) {
        const double skew_ps = *rep.end_to_end_delay_skew_ps;
        const double abs_ps = *rep.end_to_end_abs_delay_skew_ps;
        if (abs_ps <= *rep.skew_budget_ps + 1e-4) {
            rep.check_delay_skew.status = CheckStatus::Pass;
            rep.check_delay_skew.summary = "end-to-end delay skew " + format_clean_num(skew_ps, 3) +
                                           " ps (" + delay_calibration_status_name(rep.delay_calibration_status) +
                                           ") within +/-" + format_clean_num(*rep.skew_budget_ps, 3) + " ps budget";
        } else {
            rep.check_delay_skew.status = CheckStatus::Fail;
            rep.check_delay_skew.findings_count = 1;
            rep.check_delay_skew.summary = "end-to-end delay skew " + format_clean_num(skew_ps, 3) +
                                           " ps (" + delay_calibration_status_name(rep.delay_calibration_status) +
                                           ") exceeds " + format_clean_num(*rep.skew_budget_ps, 3) + " ps budget";
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::DelaySkewExceeded);
            f.check = "delay_skew";
            f.leg = rep.peak_local_delay_skew.leg;
            f.layer = rep.peak_local_delay_skew.layer;
            f.pos_um = rep.peak_local_delay_skew.pos_um;
            f.distance_from_source_um = rep.peak_local_delay_skew.distance_from_source_um;
            f.summary = rep.check_delay_skew.summary;
            rep.findings.push_back(std::move(f));
        }
    } else {
        rep.check_delay_skew.status = CheckStatus::Unavailable;
        rep.check_delay_skew.unavailable_reason = "no skew_budget_ps specified";
        rep.check_delay_skew.summary = "delay skew computed (" + format_clean_num(*rep.end_to_end_delay_skew_ps, 3) +
                                       " ps, " + delay_calibration_status_name(rep.delay_calibration_status) +
                                       "), but no skew_budget_ps specified";
    }

    // 11c. uncoupled_length
    if (rep.uncoupled_length_limit_um) {
        int exceed_cnt = 0;
        for (auto& ur : rep.uncoupled_runs) {
            if (ur.length_um > *rep.uncoupled_length_limit_um + 1e-3) {
                ur.exceeds_limit = true;
                ++exceed_cnt;
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(InspectorFindingKind::UncoupledRunExceeded);
                f.check = "uncoupled_length";
                f.leg = ur.leg;
                f.layer = ur.layer;
                f.pos_um = ur.mid_um;
                f.start_um = ur.start_um;
                f.end_um = ur.end_um;
                f.distance_from_source_um = ur.start_dist_um;
                f.end_distance_from_source_um = ur.end_dist_um;
                f.length_um = ur.length_um;
                f.summary = "leg " + ur.leg + " uncoupled run of " + format_clean_num(ur.length_um / 1000.0, 3) +
                            " mm on " + ur.layer + " exceeds " +
                            format_clean_num(*rep.uncoupled_length_limit_um / 1000.0, 3) + " mm limit";
                rep.findings.push_back(std::move(f));
            }
        }
        rep.check_uncoupled_length.findings_count = exceed_cnt;
        if (exceed_cnt == 0) {
            rep.check_uncoupled_length.status = CheckStatus::Pass;
            rep.check_uncoupled_length.summary = "max uncoupled run " +
                                                 format_clean_num(rep.max_uncoupled_length_um / 1000.0, 3) +
                                                 " mm within " +
                                                 format_clean_num(*rep.uncoupled_length_limit_um / 1000.0, 3) +
                                                 " mm limit";
        } else {
            rep.check_uncoupled_length.status = CheckStatus::Fail;
            rep.check_uncoupled_length.summary = std::to_string(exceed_cnt) + " uncoupled run(s) exceed " +
                                                 format_clean_num(*rep.uncoupled_length_limit_um / 1000.0, 3) +
                                                 " mm limit (max " +
                                                 format_clean_num(rep.max_uncoupled_length_um / 1000.0, 3) + " mm)";
        }
    } else {
        rep.check_uncoupled_length.status = CheckStatus::Unavailable;
        rep.check_uncoupled_length.unavailable_reason = "no uncoupled_length_limit_mm specified";
        rep.check_uncoupled_length.summary = "max uncoupled run measured (" +
                                             format_clean_num(rep.max_uncoupled_length_um / 1000.0, 3) +
                                             " mm), but no uncoupled_length_limit_mm specified";
    }

    // 11c2. trunk_and_breakout
    if (eff_trunk.active() && active_trunk_w && *active_trunk_w > kNarrowWidthTolUm) {
        const bool any_narrow_allowance = eff_trunk.breakout_width_um.has_value() ||
                                          eff_trunk.max_breakout_um.has_value() ||
                                          eff_trunk.max_leg_length_um.has_value() ||
                                          eff_trunk.narrow_leg_layers_specified ||
                                          eff_trunk.max_narrow_share.has_value();
        std::vector<InspectorFinding> tb_findings;
        analyze_leg_narrow_runs(pcb, view.leg_p, *active_trunk_w, eff_trunk, any_narrow_allowance,
                                rep.narrow_leg_runs, rep.leg_p_narrow_length_um, rep.max_breakout_distance_um,
                                rep.max_narrow_leg_length_um, tb_findings);
        analyze_leg_narrow_runs(pcb, view.leg_n, *active_trunk_w, eff_trunk, any_narrow_allowance,
                                rep.narrow_leg_runs, rep.leg_n_narrow_length_um, rep.max_breakout_distance_um,
                                rep.max_narrow_leg_length_um, tb_findings);

        rep.leg_p_narrow_share =
            (rep.leg_p.copper_length_um > kEpsUm) ? (rep.leg_p_narrow_length_um / rep.leg_p.copper_length_um) : 0.0;
        rep.leg_n_narrow_share =
            (rep.leg_n.copper_length_um > kEpsUm) ? (rep.leg_n_narrow_length_um / rep.leg_n.copper_length_um) : 0.0;
        rep.combined_narrow_share =
            (total_cu > kEpsUm) ? ((rep.leg_p_narrow_length_um + rep.leg_n_narrow_length_um) / total_cu) : 0.0;

        if (eff_trunk.max_narrow_share) {
            auto check_share = [&](const std::string& leg_name, double narrow_um, double leg_total_um, double share,
                                   const RoutedPairLeg& rleg) {
                if (share > *eff_trunk.max_narrow_share + 1e-6) {
                    InspectorFinding f;
                    f.kind = inspector_finding_kind_name(InspectorFindingKind::NarrowLegShareExceeded);
                    f.check = "trunk_and_breakout";
                    f.leg = leg_name;
                    f.layer = rleg.spans.empty() ? "" : rleg.spans.front().layer;
                    f.pos_um = rleg.source_pad ? rleg.source_pad->position_um : Vec2{};
                    f.length_um = narrow_um;
                    f.summary = "leg " + leg_name + " narrow-leg share " + format_clean_num(share * 100.0, 2) + "% (" +
                                format_clean_num(narrow_um / 1000.0, 3) + " mm / " +
                                format_clean_num(leg_total_um / 1000.0, 3) + " mm) exceeds max_narrow_share " +
                                format_clean_num(*eff_trunk.max_narrow_share * 100.0, 2) + "%";
                    tb_findings.push_back(std::move(f));
                }
            };
            check_share("P", rep.leg_p_narrow_length_um, rep.leg_p.copper_length_um, rep.leg_p_narrow_share,
                        view.leg_p);
            check_share("N", rep.leg_n_narrow_length_um, rep.leg_n.copper_length_um, rep.leg_n_narrow_share,
                        view.leg_n);
        }

        rep.check_trunk_and_breakout.findings_count = static_cast<int>(tb_findings.size());
        if (tb_findings.empty()) {
            rep.check_trunk_and_breakout.status = CheckStatus::Pass;
            rep.check_trunk_and_breakout.summary =
                "trunk width " + format_clean_num(*active_trunk_w, 1) + " um obeyed (max breakout " +
                format_clean_num(rep.max_breakout_distance_um / 1000.0, 3) + " mm, max narrow share " +
                format_clean_num(std::max(rep.leg_p_narrow_share, rep.leg_n_narrow_share) * 100.0, 2) + "%)";
        } else {
            rep.check_trunk_and_breakout.status = CheckStatus::Fail;
            rep.check_trunk_and_breakout.summary = tb_findings.front().summary;
            for (auto& f : tb_findings) rep.findings.push_back(std::move(f));
        }
    } else {
        rep.check_trunk_and_breakout.status = CheckStatus::Unavailable;
        rep.check_trunk_and_breakout.unavailable_reason = "no trunk width, breakout or narrow-leg limits specified";
        rep.check_trunk_and_breakout.summary =
            "length by width and layer measured, but no trunk width, breakout or narrow-leg limits specified";
    }

    // 11d. impedance_band
    if (!rep.impedance_available) {
        rep.check_impedance_band.status = CheckStatus::Unavailable;
        rep.check_impedance_band.unavailable_reason = rep.impedance_unavailable_reason;
        rep.check_impedance_band.summary = "differential impedance unavailable: " + rep.impedance_unavailable_reason;
    } else if (!target_min_ohm || !target_max_ohm) {
        rep.check_impedance_band.status = CheckStatus::Unavailable;
        rep.check_impedance_band.unavailable_reason = "target_impedance_ohm or impedance_tolerance_ohm not specified";
        rep.check_impedance_band.summary = "estimated Z_diff " + format_clean_num(*rep.min_z_diff_ohm, 2) + ".." +
                                           format_clean_num(*rep.max_z_diff_ohm, 2) +
                                           " ohm computed, but target band not specified";
    } else if (rep.impedance_out_of_band_spans.empty()) {
        rep.check_impedance_band.status = CheckStatus::Pass;
        rep.check_impedance_band.summary = "estimated Z_diff " + format_clean_num(*rep.min_z_diff_ohm, 2) + ".." +
                                           format_clean_num(*rep.max_z_diff_ohm, 2) + " ohm within target band " +
                                           format_clean_num(*target_min_ohm, 2) + ".." +
                                           format_clean_num(*target_max_ohm, 2) + " ohm";
    } else {
        rep.check_impedance_band.status = CheckStatus::Fail;
        rep.check_impedance_band.findings_count = static_cast<int>(rep.impedance_out_of_band_spans.size());
        rep.check_impedance_band.summary = std::to_string(rep.impedance_out_of_band_spans.size()) +
                                           " span(s) leave target differential impedance band " +
                                           format_clean_num(*target_min_ohm, 2) + ".." +
                                           format_clean_num(*target_max_ohm, 2) + " ohm (observed " +
                                           format_clean_num(*rep.min_z_diff_ohm, 2) + ".." +
                                           format_clean_num(*rep.max_z_diff_ohm, 2) + " ohm)";
        for (const auto& oob : rep.impedance_out_of_band_spans) {
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::ImpedanceOutOfBand);
            f.check = "impedance_band";
            f.leg = oob.leg;
            f.layer = oob.layer;
            f.pos_um = oob.mid_um;
            f.start_um = oob.start_um;
            f.end_um = oob.end_um;
            f.distance_from_source_um = oob.start_dist_um;
            f.end_distance_from_source_um = oob.end_dist_um;
            f.length_um = oob.length_um;
            f.summary = "leg " + oob.leg + " on " + oob.layer + ": " + oob.reason;
            rep.findings.push_back(std::move(f));
        }
    }

    // 11e. reference_copper
    bool any_missing_ref_layer = false;
    for (const auto& iss : view.electrical_issues) {
        if (iss.kind == ElectricalIssueKind::MissingReferenceLayer) any_missing_ref_layer = true;
    }
    if (any_missing_ref_layer && rep.reference_gaps.empty() && rep.split_reference_findings.empty()) {
        rep.check_reference_copper.status = CheckStatus::Unavailable;
        rep.check_reference_copper.unavailable_reason = "no adjacent or declared reference copper layer";
        rep.check_reference_copper.summary = rep.check_reference_copper.unavailable_reason;
    } else if (rep.reference_gaps.empty() && rep.split_reference_findings.empty()) {
        rep.check_reference_copper.status = CheckStatus::Pass;
        rep.check_reference_copper.summary = "continuous filled reference copper under all routed spans";
    } else {
        rep.check_reference_copper.status = CheckStatus::Fail;
        rep.check_reference_copper.findings_count =
            static_cast<int>(rep.reference_gaps.size() + rep.split_reference_findings.size());
        double total_gap_um = 0.0;
        for (const auto& g : rep.reference_gaps) {
            total_gap_um += g.gap_length_um;
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::ReferenceCopperGap);
            f.check = "reference_copper";
            f.leg = g.leg;
            f.layer = g.signal_layer;
            f.pos_um = (g.start_um + g.end_um) * 0.5;
            f.start_um = g.start_um;
            f.end_um = g.end_um;
            f.distance_from_source_um = g.start_dist_um;
            f.end_distance_from_source_um = g.end_dist_um;
            f.length_um = g.gap_length_um;
            f.summary = g.reason;
            rep.findings.push_back(std::move(f));
        }
        for (const auto& sf : rep.split_reference_findings) {
            InspectorFinding f;
            f.kind = inspector_finding_kind_name(InspectorFindingKind::SplitReferencePlane);
            f.check = "reference_copper";
            f.leg = sf.leg;
            f.layer = sf.layer;
            f.pos_um = sf.mid_um;
            f.start_um = sf.start_um;
            f.end_um = sf.end_um;
            f.distance_from_source_um = sf.start_dist_um;
            f.end_distance_from_source_um = sf.end_dist_um;
            f.summary = sf.reason;
            rep.findings.push_back(std::move(f));
        }
        rep.check_reference_copper.summary = std::to_string(rep.reference_gaps.size()) +
                                             " reference-copper gap(s) totaling " +
                                             format_clean_num(total_gap_um / 1000.0, 3) + " mm" +
                                             (rep.split_reference_findings.empty()
                                                  ? ""
                                                  : (" and " + std::to_string(rep.split_reference_findings.size()) +
                                                     " split-plane crossing(s)"));
    }

    // 11f. return_vias
    if (rep.layer_transitions.empty()) {
        rep.check_return_vias.status = CheckStatus::Pass;
        rep.check_return_vias.summary = "no layer transitions on pair";
    } else {
        int fail_cnt = 0;
        int unavail_cnt = 0;
        std::string first_unavail_reason;
        for (const auto& tr : rep.layer_transitions) {
            if (tr.status == CheckStatus::Fail) {
                ++fail_cnt;
                InspectorFinding f;
                f.kind = inspector_finding_kind_name(tr.transition_permitted
                                                         ? InspectorFindingKind::MissingReturnVia
                                                         : InspectorFindingKind::UnpermittedViaTransition);
                f.check = "return_vias";
                f.leg = tr.leg;
                f.layer = tr.from_layer;
                f.pos_um = tr.position_um;
                f.distance_from_source_um = tr.distance_from_source_um;
                f.summary = tr.reason;
                rep.findings.push_back(std::move(f));
            } else if (tr.status == CheckStatus::Unavailable) {
                ++unavail_cnt;
                if (first_unavail_reason.empty()) first_unavail_reason = tr.reason;
            }
        }
        rep.check_return_vias.findings_count = fail_cnt;
        if (fail_cnt > 0) {
            rep.check_return_vias.status = CheckStatus::Fail;
            rep.check_return_vias.summary = std::to_string(fail_cnt) + " of " +
                                            std::to_string(rep.layer_transitions.size()) +
                                            " layer transition(s) missing a nearby return via or unpermitted";
        } else if (unavail_cnt > 0) {
            rep.check_return_vias.status = CheckStatus::Unavailable;
            rep.check_return_vias.unavailable_reason = first_unavail_reason;
            rep.check_return_vias.summary = first_unavail_reason;
        } else {
            rep.check_return_vias.status = CheckStatus::Pass;
            rep.check_return_vias.summary = "all " + std::to_string(rep.layer_transitions.size()) +
                                            " layer transition(s) have continuous or nearby return path";
        }
    }

    // 12. Overall status aggregation.
    const CheckResult* active_checks[] = {
        &rep.check_connectivity,
        &rep.check_length_skew,
        &rep.check_delay_skew,
        &rep.check_uncoupled_length,
        &rep.check_trunk_and_breakout,
        &rep.check_impedance_band,
        &rep.check_reference_copper,
        &rep.check_return_vias,
    };
    bool any_fail = false;
    bool any_pass = false;
    for (const auto* ck : active_checks) {
        if (ck->status == CheckStatus::Fail) any_fail = true;
        if (ck->status == CheckStatus::Pass) any_pass = true;
    }
    bool unassessed = rep.dynamic_phase && rep.dynamic_phase->status == CheckStatus::Unavailable;
    if (rep.dynamic_phase && rep.dynamic_phase->status == CheckStatus::Fail) any_fail = true;
    for (const auto& total : rep.uncoupled_totals) {
        if (total.check.status == CheckStatus::Fail) any_fail = true;
        if (total.check.status == CheckStatus::Unavailable) unassessed = true;
    }
    if (any_fail) {
        rep.overall_status = CheckStatus::Fail;
    } else if (unassessed || !rep.delay_available || !rep.impedance_available) {
        rep.overall_status = CheckStatus::Unavailable;
    } else if (any_pass) {
        rep.overall_status = CheckStatus::Pass;
    } else {
        rep.overall_status = CheckStatus::Unavailable;
    }

    return rep;
}

DiffPairInspectReport inspect_diff_pair_by_name(const KiCadPcb& pcb, std::string_view pair_name,
                                                const KiCadDesignRules* rules,
                                                const DiffPairInspectOptions& options) {
    DiffPairIntent intent;
    std::string err;
    if (!resolve_declared_diff_pair(pcb, pair_name, intent, &err)) {
        throw std::runtime_error(err);
    }
    return inspect_diff_pair(pcb, intent, rules, options);
}

DiffPairInspectReport inspect_diff_pair_file(const std::string& pcb_path,
                                             std::string_view pair_name,
                                             const DiffPairInspectOptions& options) {
    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path);
    if (options.load_companion_rules) {
        const KiCadDesignRules rules = load_kicad_design_rules(pcb_path);
        return inspect_diff_pair_by_name(pcb, pair_name, &rules, options);
    }
    return inspect_diff_pair_by_name(pcb, pair_name, nullptr, options);
}

DiffChannelAuditReport inspect_diff_channel_file(const std::string& pcb_path,
                                                 const DiffChannelSpec& spec,
                                                 const DiffPairInspectOptions& options) {
    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path);
    if (options.load_companion_rules) {
        const KiCadDesignRules rules = load_kicad_design_rules(pcb_path);
        return inspect_diff_channel(pcb, spec, &rules, options);
    }
    return inspect_diff_channel(pcb, spec, nullptr, options);
}

// ---------------------------------------------------------------------------
// Versioned JSON serializer (schema_version = 1, explicit units)
// ---------------------------------------------------------------------------

std::string diff_pair_inventory_json(const KiCadPcb& pcb) {
    std::set<std::string> nets;
    for (const auto& net : pcb.nets) {
        if (!net.name.empty()) nets.insert(net.name);
    }
    std::vector<std::string> warnings;
    const auto declared = read_pair_intents_from_pcb(pcb, &warnings);
    if (!warnings.empty()) throw std::runtime_error(warnings.front());

    std::ostringstream out;
    out << "{\"schema_version\":1,\"nets\":[";
    bool first = true;
    for (const auto& net : nets) {
        if (!first) out << ',';
        out << json_escape(net);
        first = false;
    }
    out << "],\"pairs\":[";
    first = true;
    auto append = [&](const DiffPairIntent& pair, const char* source) {
        if (!first) out << ',';
        out << "{\"name\":" << json_escape(pair.name) << ",\"net_p\":" << json_escape(pair.net_p)
            << ",\"net_n\":" << json_escape(pair.net_n) << ",\"source\":" << json_escape(source)
            << ",\"convention\":" << json_escape(pair.naming_convention) << '}';
        first = false;
    };
    for (const auto& pair : declared) append(pair, "explicit");
    for (const auto& pair : discover_diff_pairs_by_name(pcb)) append(pair, "name");
    out << "]}\n";
    return out.str();
}

std::string format_diff_pair_report_json(const DiffPairInspectReport& r) {
    std::ostringstream o;

    auto write_endpoint = [&](const std::optional<DiffPairEndpoint>& ep) {
        if (!ep) {
            o << "null";
            return;
        }
        o << "{\"ref\": " << json_escape(ep->footprint_ref)
          << ", \"pad\": " << json_escape(ep->pad_number)
          << ", \"x_mm\": " << json_num(ep->position_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(ep->position_um.y / 1000.0, 4)
          << ", \"package_length_mm\": " << json_opt_num(ep->package_length_um, 0.001, 4)
          << ", \"package_delay_ps\": " << json_opt_num(ep->package_delay_ps, 1.0, 4) << "}";
    };

    auto write_str_array = [&](const std::vector<std::string>& arr) {
        o << "[";
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i) o << ", ";
            o << json_escape(arr[i]);
        }
        o << "]";
    };

    auto write_peak = [&](const PeakMismatchLocation& pk, bool is_delay) {
        if (!pk.valid) {
            o << "null";
            return;
        }
        const double scale = is_delay ? 1.0 : 0.001;
        const char* val_key = is_delay ? "signed_ps" : "signed_mm";
        const char* abs_key = is_delay ? "abs_ps" : "abs_mm";
        o << "{\"" << val_key << "\": " << json_num(pk.signed_value * scale, 4)
          << ", \"" << abs_key << "\": " << json_num(pk.abs_value * scale, 4)
          << ", \"sign\": " << json_escape(pk.sign)
          << ", \"leg\": " << json_escape(pk.leg)
          << ", \"layer\": " << json_escape(pk.layer)
          << ", \"x_mm\": " << json_num(pk.pos_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(pk.pos_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(pk.distance_from_source_um / 1000.0, 4)
          << ", \"leg_p_x_mm\": " << json_num(pk.leg_p_pos_um.x / 1000.0, 4)
          << ", \"leg_p_y_mm\": " << json_num(pk.leg_p_pos_um.y / 1000.0, 4)
          << ", \"leg_p_distance_from_source_mm\": " << json_num(pk.leg_p_distance_from_source_um / 1000.0, 4)
          << ", \"leg_n_x_mm\": " << json_num(pk.leg_n_pos_um.x / 1000.0, 4)
          << ", \"leg_n_y_mm\": " << json_num(pk.leg_n_pos_um.y / 1000.0, 4)
          << ", \"leg_n_distance_from_source_mm\": " << json_num(pk.leg_n_distance_from_source_um / 1000.0, 4)
          << "}";
    };

    auto write_leg_geom = [&](const LegGeometryReport& lg) {
        o << "{\"net\": " << json_escape(lg.net_name)
          << ", \"complete\": " << (lg.complete ? "true" : "false")
          << ", \"has_branches\": " << (lg.has_branches ? "true" : "false")
          << ", \"copper_length_mm\": " << json_num(lg.copper_length_um / 1000.0, 4)
          << ", \"source_package_length_mm\": " << json_num(lg.source_package_length_um / 1000.0, 4)
          << ", \"load_package_length_mm\": " << json_num(lg.load_package_length_um / 1000.0, 4)
          << ", \"package_length_mm\": " << json_num(lg.package_length_um / 1000.0, 4)
          << ", \"effective_length_mm\": " << json_num(lg.effective_length_um / 1000.0, 4)
          << ", \"via_barrel_length_mm\": " << json_opt_num(lg.via_barrel_length_um, 0.001, 4)
          << ", \"coupled_length_mm\": " << json_num(lg.coupled_length_um / 1000.0, 4)
          << ", \"coupled_fraction\": " << json_num(lg.coupled_fraction, 4)
          << ", \"longest_uncoupled_mm\": " << json_num(lg.longest_uncoupled_um / 1000.0, 4)
          << ", \"via_count\": " << lg.via_count << "}";
    };

    auto write_leg_delay = [&](const LegDelayReport& ld) {
        if (!ld.available) {
            o << "{\"available\": false, \"copper_delay_ps\": null, \"via_delay_ps\": null, "
                 "\"source_package_delay_ps\": null, \"load_package_delay_ps\": null, "
                 "\"package_delay_ps\": null, \"package_delay_source\": \"none\", \"total_delay_ps\": null}";
            return;
        }
        o << "{\"available\": true"
          << ", \"copper_delay_ps\": " << json_num(ld.copper_delay_ps, 4)
          << ", \"via_delay_ps\": " << json_num(ld.via_delay_ps, 4)
          << ", \"source_package_delay_ps\": " << json_num(ld.source_package_delay_ps, 4)
          << ", \"load_package_delay_ps\": " << json_num(ld.load_package_delay_ps, 4)
          << ", \"package_delay_ps\": " << json_num(ld.package_delay_ps, 4)
          << ", \"package_delay_source\": " << json_escape(ld.package_delay_source)
          << ", \"total_delay_ps\": " << json_num(ld.total_delay_ps, 4) << "}";
    };

    double total_ref_gap_um = 0.0;
    for (const auto& g : r.reference_gaps) total_ref_gap_um += g.gap_length_um;
    int missing_ret_vias = 0;
    for (const auto& tr : r.layer_transitions) {
        if (tr.status == CheckStatus::Fail) ++missing_ret_vias;
    }

    const std::optional<double> target_min_ohm =
        (r.target_impedance_ohm && r.impedance_tolerance_ohm)
            ? std::optional<double>(*r.target_impedance_ohm - *r.impedance_tolerance_ohm)
            : std::nullopt;
    const std::optional<double> target_max_ohm =
        (r.target_impedance_ohm && r.impedance_tolerance_ohm)
            ? std::optional<double>(*r.target_impedance_ohm + *r.impedance_tolerance_ohm)
            : std::nullopt;

    o << "{\n";
    o << "  \"schema_version\": " << r.schema_version << ",\n";
    o << "  \"read_only\": " << (r.read_only ? "true" : "false") << ",\n";
    o << "  \"units\": {\n"
      << "    \"length\": \"mm\",\n"
      << "    \"coordinates\": \"mm\",\n"
      << "    \"coordinate_frame\": \"kicad_board_y_down\",\n"
      << "    \"delay\": \"ps\",\n"
      << "    \"impedance\": \"ohm\",\n"
      << "    \"uncertainty\": \"percent\",\n"
      << "    \"sign_convention\": \"P_minus_N\"\n"
      << "  },\n";

    o << "  \"pair\": {\n"
      << "    \"name\": " << json_escape(r.intent.name) << ",\n"
      << "    \"net_p\": " << json_escape(r.intent.net_p) << ",\n"
      << "    \"net_n\": " << json_escape(r.intent.net_n) << ",\n"
      << "    \"identity_source\": "
      << json_escape(r.intent.identity_source == PairIdentitySource::Explicit ? "explicit" : "naming_convention")
      << ",\n"
      << "    \"source_p\": ";
    write_endpoint(r.intent.source_p);
    o << ",\n    \"load_p\": ";
    write_endpoint(r.intent.load_p);
    o << ",\n    \"source_n\": ";
    write_endpoint(r.intent.source_n);
    o << ",\n    \"load_n\": ";
    write_endpoint(r.intent.load_n);
    o << "\n  },\n";

    o << "  \"user_inputs\": {\n"
      << "    \"edge_rate_ps\": " << json_opt_num(r.edge_rate_ps, 1.0, 4) << ",\n"
      << "    \"skew_budget_ps\": " << json_opt_num(r.skew_budget_ps, 1.0, 4) << ",\n"
      << "    \"skew_budget_mm\": " << json_opt_num(r.skew_budget_um, 0.001, 4) << ",\n"
      << "    \"uncoupled_length_limit_mm\": " << json_opt_num(r.uncoupled_length_limit_um, 0.001, 4) << ",\n"
      << "    \"target_impedance_ohm\": " << json_opt_num(r.target_impedance_ohm, 1.0, 3) << ",\n"
      << "    \"impedance_tolerance_ohm\": " << json_opt_num(r.impedance_tolerance_ohm, 1.0, 3) << ",\n"
      << "    \"target_width_mm\": " << json_opt_num(r.target_width_um, 0.001, 4) << ",\n"
      << "    \"target_gap_mm\": " << json_opt_num(r.target_gap_um, 0.001, 4) << ",\n"
      << "    \"trunk_width_mm\": " << json_opt_num(r.trunk_width_um, 0.001, 4) << ",\n"
      << "    \"trunk_gap_mm\": " << json_opt_num(r.trunk_gap_um, 0.001, 4) << ",\n"
      << "    \"breakout_width_mm\": " << json_opt_num(r.breakout_width_um, 0.001, 4) << ",\n"
      << "    \"max_breakout_mm\": " << json_opt_num(r.max_breakout_um, 0.001, 4) << ",\n"
      << "    \"max_leg_length_mm\": " << json_opt_num(r.max_leg_length_um, 0.001, 4) << ",\n"
      << "    \"max_narrow_share\": " << json_opt_num(r.max_narrow_share, 1.0, 4) << ",\n"
      << "    \"narrow_leg_layers\": ";
    if (r.narrow_leg_layers_specified) write_str_array(r.narrow_leg_layers);
    else o << "null";
    o << ",\n"
      << "    \"gap_tolerance_mm\": " << json_num(r.gap_tolerance_um / 1000.0, 4) << ",\n"
      << "    \"return_via_max_distance_mm\": " << json_num(r.return_via_max_distance_um / 1000.0, 4) << "\n"
      << "  },\n";

    o << "  \"overall_status\": " << json_escape(check_status_name(r.overall_status)) << ",\n";

    // Independent checks object.
    o << "  \"checks\": {\n";
    o << "    \"connectivity\": {\"status\": " << json_escape(check_status_name(r.check_connectivity.status))
      << ", \"findings_count\": " << r.check_connectivity.findings_count
      << ", \"summary\": " << json_escape(r.check_connectivity.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_connectivity.unavailable_reason) << "},\n";
    o << "    \"length_skew\": {\"status\": " << json_escape(check_status_name(r.check_length_skew.status))
      << ", \"measured_mm\": " << json_num(r.end_to_end_length_mismatch_um / 1000.0, 4)
      << ", \"limit_mm\": " << json_opt_num(r.skew_budget_um, 0.001, 4)
      << ", \"findings_count\": " << r.check_length_skew.findings_count
      << ", \"summary\": " << json_escape(r.check_length_skew.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_length_skew.unavailable_reason) << "},\n";
    o << "    \"delay_skew\": {\"status\": " << json_escape(check_status_name(r.check_delay_skew.status))
      << ", \"measured_ps\": " << json_opt_num(r.end_to_end_delay_skew_ps, 1.0, 4)
      << ", \"limit_ps\": " << json_opt_num(r.skew_budget_ps, 1.0, 4)
      << ", \"calibration_status\": " << json_escape(delay_calibration_status_name(r.delay_calibration_status))
      << ", \"uncertainty_percent\": " << json_opt_num(r.delay_uncertainty_percent, 1.0, 2)
      << ", \"findings_count\": " << r.check_delay_skew.findings_count
      << ", \"summary\": " << json_escape(r.check_delay_skew.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_delay_skew.unavailable_reason) << "},\n";
    o << "    \"uncoupled_length\": {\"status\": " << json_escape(check_status_name(r.check_uncoupled_length.status))
      << ", \"measured_mm\": " << json_num(r.max_uncoupled_length_um / 1000.0, 4)
      << ", \"limit_mm\": " << json_opt_num(r.uncoupled_length_limit_um, 0.001, 4)
      << ", \"findings_count\": " << r.check_uncoupled_length.findings_count
      << ", \"summary\": " << json_escape(r.check_uncoupled_length.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_uncoupled_length.unavailable_reason) << "},\n";
    if (!r.uncoupled_totals.empty()) {
        o << "    \"diff_pair_uncoupled\": [";
        for (const auto& t : r.uncoupled_totals) {
            const bool known = t.check.status != CheckStatus::Unavailable;
            auto mm = [known](double length) { return known ? json_num(length / 1000, 6) : "null"; };
            if (&t != &r.uncoupled_totals.front()) o << ",";
            o << "\n      {\"rule\": " << json_escape(t.rule)
              << ", \"severity\": " << json_escape(t.severity)
              << ", \"status\": " << json_escape(known ? check_status_name(t.check.status) : "unassessed")
              << ", \"length_p_mm\": " << mm(t.length_p_um) << ", \"length_n_mm\": " << mm(t.length_n_um)
              << ", \"credited_n_mm\": " << mm(t.credited_n_um) << ", \"total_mm\": " << mm(t.total_um)
              << ", \"limit_mm\": " << json_opt_num(t.limit_um, 0.001, 6)
              << ", \"summary\": " << json_escape(t.check.summary) << "}";
        }
        o << "\n    ],\n";
    }
    o << "    \"trunk_and_breakout\": {\"status\": "
      << json_escape(check_status_name(r.check_trunk_and_breakout.status))
      << ", \"max_breakout_mm\": " << json_num(r.max_breakout_distance_um / 1000.0, 4)
      << ", \"max_breakout_limit_mm\": " << json_opt_num(r.max_breakout_um, 0.001, 4)
      << ", \"max_narrow_leg_mm\": " << json_num(r.max_narrow_leg_length_um / 1000.0, 4)
      << ", \"max_narrow_leg_limit_mm\": " << json_opt_num(r.max_leg_length_um, 0.001, 4)
      << ", \"leg_p_narrow_share\": " << json_num(r.leg_p_narrow_share, 4)
      << ", \"leg_n_narrow_share\": " << json_num(r.leg_n_narrow_share, 4)
      << ", \"combined_narrow_share\": " << json_num(r.combined_narrow_share, 4)
      << ", \"max_narrow_share\": " << json_opt_num(r.max_narrow_share, 1.0, 4)
      << ", \"findings_count\": " << r.check_trunk_and_breakout.findings_count
      << ", \"summary\": " << json_escape(r.check_trunk_and_breakout.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_trunk_and_breakout.unavailable_reason) << "},\n";
    o << "    \"impedance_band\": {\"status\": " << json_escape(check_status_name(r.check_impedance_band.status))
      << ", \"min_z_diff_ohm\": " << json_opt_num(r.min_z_diff_ohm, 1.0, 3)
      << ", \"max_z_diff_ohm\": " << json_opt_num(r.max_z_diff_ohm, 1.0, 3)
      << ", \"target_min_ohm\": " << json_opt_num(target_min_ohm, 1.0, 3)
      << ", \"target_max_ohm\": " << json_opt_num(target_max_ohm, 1.0, 3)
      << ", \"uncertainty_percent\": " << json_opt_num(r.impedance_uncertainty_percent, 1.0, 2)
      << ", \"findings_count\": " << r.check_impedance_band.findings_count
      << ", \"summary\": " << json_escape(r.check_impedance_band.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_impedance_band.unavailable_reason) << "},\n";
    o << "    \"reference_copper\": {\"status\": " << json_escape(check_status_name(r.check_reference_copper.status))
      << ", \"gap_count\": " << r.reference_gaps.size()
      << ", \"total_gap_length_mm\": " << json_num(total_ref_gap_um / 1000.0, 4)
      << ", \"findings_count\": " << r.check_reference_copper.findings_count
      << ", \"summary\": " << json_escape(r.check_reference_copper.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_reference_copper.unavailable_reason) << "},\n";
    o << "    \"return_vias\": {\"status\": " << json_escape(check_status_name(r.check_return_vias.status))
      << ", \"transition_count\": " << r.layer_transitions.size()
      << ", \"missing_count\": " << missing_ret_vias
      << ", \"findings_count\": " << r.check_return_vias.findings_count
      << ", \"summary\": " << json_escape(r.check_return_vias.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_return_vias.unavailable_reason) << "},\n";
    o << "    \"crosstalk_screening\": {\"status\": "
      << json_escape(check_status_name(r.check_crosstalk_screening.status))
      << ", \"summary\": " << json_escape(r.check_crosstalk_screening.summary)
      << ", \"unavailable_reason\": " << json_opt_str(r.check_crosstalk_screening.unavailable_reason) << "}\n";
    o << "  },\n";

    // Geometry section.
    o << "  \"geometry\": {\n"
      << "    \"complete\": " << (r.geometry_complete ? "true" : "false") << ",\n"
      << "    \"polarity_preserved\": " << (r.polarity_preserved ? "true" : "false") << ",\n"
      << "    \"leg_p\": ";
    write_leg_geom(r.leg_p);
    o << ",\n    \"leg_n\": ";
    write_leg_geom(r.leg_n);
    o << ",\n    \"end_to_end_copper_mismatch_mm\": " << json_num(r.end_to_end_copper_mismatch_um / 1000.0, 4)
      << ",\n    \"end_to_end_package_mismatch_mm\": " << json_num(r.end_to_end_package_mismatch_um / 1000.0, 4)
      << ",\n    \"end_to_end_length_mismatch_mm\": " << json_num(r.end_to_end_length_mismatch_um / 1000.0, 4)
      << ",\n    \"peak_local_length_mismatch\": ";
    write_peak(r.peak_local_length_mismatch, false);
    o << ",\n    \"combined_coupled_fraction\": " << json_num(r.combined_coupled_fraction, 4)
      << ",\n    \"max_uncoupled_length_mm\": " << json_num(r.max_uncoupled_length_um / 1000.0, 4)
      << ",\n    \"uncoupled_runs\": [";
    for (std::size_t i = 0; i < r.uncoupled_runs.size(); ++i) {
        const auto& ur = r.uncoupled_runs[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(ur.leg)
          << ", \"layer\": " << json_escape(ur.layer)
          << ", \"start_x_mm\": " << json_num(ur.start_um.x / 1000.0, 4)
          << ", \"start_y_mm\": " << json_num(ur.start_um.y / 1000.0, 4)
          << ", \"end_x_mm\": " << json_num(ur.end_um.x / 1000.0, 4)
          << ", \"end_y_mm\": " << json_num(ur.end_um.y / 1000.0, 4)
          << ", \"x_mm\": " << json_num(ur.mid_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(ur.mid_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(ur.start_dist_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_num(ur.end_dist_um / 1000.0, 4)
          << ", \"length_mm\": " << json_num(ur.length_um / 1000.0, 4)
          << ", \"exceeds_limit\": " << (ur.exceeds_limit ? "true" : "false") << "}";
    }
    o << (r.uncoupled_runs.empty() ? "]" : "\n    ]") << ",\n    \"length_by_width_layer\": [";
    for (std::size_t i = 0; i < r.length_by_width_layer.size(); ++i) {
        const auto& wl = r.length_by_width_layer[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"layer\": " << json_escape(wl.layer)
          << ", \"width_mm\": " << json_num(wl.width_um / 1000.0, 4)
          << ", \"width_um\": " << json_num(wl.width_um, 1)
          << ", \"leg_p_length_mm\": " << json_num(wl.leg_p_length_um / 1000.0, 4)
          << ", \"leg_n_length_mm\": " << json_num(wl.leg_n_length_um / 1000.0, 4)
          << ", \"total_length_mm\": " << json_num(wl.total_length_um / 1000.0, 4)
          << ", \"narrow\": " << (wl.narrow ? "true" : "false") << "}";
    }
    o << (r.length_by_width_layer.empty() ? "]" : "\n    ]") << ",\n    \"narrow_leg_runs\": [";
    for (std::size_t i = 0; i < r.narrow_leg_runs.size(); ++i) {
        const auto& nr = r.narrow_leg_runs[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(nr.leg)
          << ", \"layer\": " << json_escape(nr.layer)
          << ", \"min_width_mm\": " << json_num(nr.min_width_um / 1000.0, 4)
          << ", \"max_width_mm\": " << json_num(nr.max_width_um / 1000.0, 4)
          << ", \"start_x_mm\": " << json_num(nr.start_um.x / 1000.0, 4)
          << ", \"start_y_mm\": " << json_num(nr.start_um.y / 1000.0, 4)
          << ", \"end_x_mm\": " << json_num(nr.end_um.x / 1000.0, 4)
          << ", \"end_y_mm\": " << json_num(nr.end_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(nr.start_dist_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_num(nr.end_dist_um / 1000.0, 4)
          << ", \"length_mm\": " << json_num(nr.length_um / 1000.0, 4)
          << ", \"max_anchor_distance_mm\": " << json_num(nr.max_anchor_distance_um / 1000.0, 4)
          << ", \"layer_permitted\": " << (nr.layer_permitted ? "true" : "false")
          << ", \"exceeds_breakout_limit\": " << (nr.exceeds_breakout_limit ? "true" : "false")
          << ", \"exceeds_leg_length_limit\": " << (nr.exceeds_leg_length_limit ? "true" : "false") << "}";
    }
    o << (r.narrow_leg_runs.empty() ? "]" : "\n    ]") << "\n  },\n";

    // Delay section.
    o << "  \"delay\": {\n"
      << "    \"available\": " << (r.delay_available ? "true" : "false") << ",\n"
      << "    \"unavailable_reason\": " << json_opt_str(r.delay_unavailable_reason) << ",\n"
      << "    \"calibration_status\": " << json_escape(delay_calibration_status_name(r.delay_calibration_status))
      << ",\n"
      << "    \"is_calibrated\": "
      << (r.delay_calibration_status == DelayCalibrationStatus::Calibrated ? "true" : "false") << ",\n"
      << "    \"calibration_source\": " << json_opt_str(r.delay_calibration_source) << ",\n"
      << "    \"uncertainty_percent\": " << json_opt_num(r.delay_uncertainty_percent, 1.0, 2) << ",\n"
      << "    \"leg_p\": ";
    write_leg_delay(r.delay_p);
    o << ",\n    \"leg_n\": ";
    write_leg_delay(r.delay_n);
    o << ",\n    \"end_to_end_delay_skew_ps\": " << json_opt_num(r.end_to_end_delay_skew_ps, 1.0, 4)
      << ",\n    \"end_to_end_abs_delay_skew_ps\": " << json_opt_num(r.end_to_end_abs_delay_skew_ps, 1.0, 4)
      << ",\n    \"skew_fraction_of_edge_rate\": " << json_opt_num(r.skew_fraction_of_edge_rate, 1.0, 4)
      << ",\n    \"peak_local_delay_skew\": ";
    write_peak(r.peak_local_delay_skew, true);
    o << ",\n    \"layer_propagation\": [";
    for (std::size_t i = 0; i < r.layer_propagation.size(); ++i) {
        const auto& lp = r.layer_propagation[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"layer\": " << json_escape(lp.layer)
          << ", \"topology\": " << json_escape(lp.topology)
          << ", \"effective_er\": " << json_opt_num(lp.effective_er, 1.0, 4)
          << ", \"propagation_delay_ps_per_mm\": " << json_num(lp.ps_per_mm, 4)
          << ", \"calibration_status\": " << json_escape(delay_calibration_status_name(lp.calibration_status))
          << ", \"source\": " << json_escape(lp.source) << "}";
    }
    o << (r.layer_propagation.empty() ? "]" : "\n    ]") << "\n  },\n";

    if (r.dynamic_phase) {
        const auto& phase = *r.dynamic_phase;
        o << "  \"dynamic_phase\": {\"status\": " << json_escape(check_status_name(phase.status))
          << ", \"reason\": " << json_escape(phase.reason);
        auto window = [&](const char* name, const PhaseWindow& w) {
            o << ", " << json_escape(name) << ": {\"start_um\": " << json_num(w.start_um, 9)
              << ", \"end_um\": " << json_num(w.end_um, 9) << ", \"side\": " << w.side
              << ", \"delta_ps\": " << json_num(w.delta_ps, 9) << ", \"delta_um\": " << json_num(w.delta_um, 9);
            auto location = [&](const char* key, Vec2 pos, const std::string& layer) {
                o << ", " << json_escape(key) << ": {\"layer\": " << json_escape(layer)
                  << ", \"x_um\": " << json_num(pos.x, 9) << ", \"y_um\": " << json_num(pos.y, 9) << "}";
            };
            location("start_p", w.start_p, w.start_layer_p);
            location("start_n", w.start_n, w.start_layer_n);
            location("end_p", w.end_p, w.end_layer_p);
            location("end_n", w.end_n, w.end_layer_n);
            o << "}";
        };
        if (phase.worst_time.end_um > 0) {
            window("worst_time", phase.worst_time);
            window("worst_length", phase.worst_length);
        }
        o << "},\n";
    }

    // Impedance section.
    o << "  \"impedance\": {\n"
      << "    \"available\": " << (r.impedance_available ? "true" : "false") << ",\n"
      << "    \"unavailable_reason\": " << json_opt_str(r.impedance_unavailable_reason) << ",\n"
      << "    \"calibration_status\": "
      << json_escape(delay_calibration_status_name(r.impedance_calibration_status)) << ",\n"
      << "    \"uncertainty_percent\": " << json_opt_num(r.impedance_uncertainty_percent, 1.0, 2) << ",\n"
      << "    \"target_ohm\": " << json_opt_num(r.target_impedance_ohm, 1.0, 3) << ",\n"
      << "    \"tolerance_ohm\": " << json_opt_num(r.impedance_tolerance_ohm, 1.0, 3) << ",\n"
      << "    \"target_min_ohm\": " << json_opt_num(target_min_ohm, 1.0, 3) << ",\n"
      << "    \"target_max_ohm\": " << json_opt_num(target_max_ohm, 1.0, 3) << ",\n"
      << "    \"min_z_diff_ohm\": " << json_opt_num(r.min_z_diff_ohm, 1.0, 3) << ",\n"
      << "    \"max_z_diff_ohm\": " << json_opt_num(r.max_z_diff_ohm, 1.0, 3) << ",\n"
      << "    \"mean_z_diff_ohm\": " << json_opt_num(r.mean_z_diff_ohm, 1.0, 3) << ",\n"
      << "    \"out_of_band_spans\": [";
    for (std::size_t i = 0; i < r.impedance_out_of_band_spans.size(); ++i) {
        const auto& s = r.impedance_out_of_band_spans[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(s.leg)
          << ", \"layer\": " << json_escape(s.layer)
          << ", \"coupled\": " << (s.coupled ? "true" : "false")
          << ", \"start_x_mm\": " << json_num(s.start_um.x / 1000.0, 4)
          << ", \"start_y_mm\": " << json_num(s.start_um.y / 1000.0, 4)
          << ", \"end_x_mm\": " << json_num(s.end_um.x / 1000.0, 4)
          << ", \"end_y_mm\": " << json_num(s.end_um.y / 1000.0, 4)
          << ", \"x_mm\": " << json_num(s.mid_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(s.mid_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(s.start_dist_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_num(s.end_dist_um / 1000.0, 4)
          << ", \"length_mm\": " << json_num(s.length_um / 1000.0, 4)
          << ", \"min_z_diff_ohm\": " << json_num(s.min_z_diff_ohm, 3)
          << ", \"max_z_diff_ohm\": " << json_num(s.max_z_diff_ohm, 3)
          << ", \"target_min_ohm\": " << json_num(s.target_min_ohm, 3)
          << ", \"target_max_ohm\": " << json_num(s.target_max_ohm, 3)
          << ", \"reason\": " << json_escape(s.reason) << "}";
    }
    o << (r.impedance_out_of_band_spans.empty() ? "]" : "\n    ]") << ",\n    \"samples\": [";
    for (std::size_t i = 0; i < r.impedance_samples.size(); ++i) {
        const auto& s = r.impedance_samples[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(s.leg)
          << ", \"layer\": " << json_escape(s.layer)
          << ", \"x_mm\": " << json_num(s.pos_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(s.pos_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(s.distance_from_source_um / 1000.0, 4)
          << ", \"coupled\": " << (s.coupled ? "true" : "false")
          << ", \"width_mm\": " << json_num(s.width_um / 1000.0, 4)
          << ", \"gap_mm\": " << json_opt_num(s.gap_um, 0.001, 4)
          << ", \"topology\": " << json_escape(s.topology)
          << ", \"available\": " << (s.available ? "true" : "false")
          << ", \"z0_ohm\": " << json_opt_num(s.z0_ohm, 1.0, 3)
          << ", \"z_diff_ohm\": " << json_opt_num(s.z_diff_ohm, 1.0, 3)
          << ", \"effective_er\": " << json_opt_num(s.effective_er, 1.0, 4)
          << ", \"in_band\": " << (s.in_band ? (*s.in_band ? "true" : "false") : "null")
          << ", \"unavailable_reason\": " << json_opt_str(s.unavailable_reason) << "}";
    }
    o << (r.impedance_samples.empty() ? "]" : "\n    ]") << "\n  },\n";

    // Reference copper section.
    o << "  \"reference_copper\": {\n    \"gaps\": [";
    for (std::size_t i = 0; i < r.reference_gaps.size(); ++i) {
        const auto& g = r.reference_gaps[i];
        const Vec2 mid = (g.start_um + g.end_um) * 0.5;
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(g.leg)
          << ", \"layer\": " << json_escape(g.signal_layer)
          << ", \"reference_layer\": " << json_escape(g.reference_layer)
          << ", \"start_x_mm\": " << json_num(g.start_um.x / 1000.0, 4)
          << ", \"start_y_mm\": " << json_num(g.start_um.y / 1000.0, 4)
          << ", \"end_x_mm\": " << json_num(g.end_um.x / 1000.0, 4)
          << ", \"end_y_mm\": " << json_num(g.end_um.y / 1000.0, 4)
          << ", \"x_mm\": " << json_num(mid.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(mid.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(g.start_dist_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_num(g.end_dist_um / 1000.0, 4)
          << ", \"gap_length_mm\": " << json_num(g.gap_length_um / 1000.0, 4)
          << ", \"reason\": " << json_escape(g.reason) << "}";
    }
    o << (r.reference_gaps.empty() ? "]" : "\n    ]") << ",\n    \"split_reference_issues\": [";
    for (std::size_t i = 0; i < r.split_reference_findings.size(); ++i) {
        const auto& sf = r.split_reference_findings[i];
        o << (i ? ",\n      " : "\n      ")
          << "{\"leg\": " << json_escape(sf.leg)
          << ", \"layer\": " << json_escape(sf.layer)
          << ", \"reference_layer\": " << json_escape(sf.reference_layer)
          << ", \"start_x_mm\": " << json_num(sf.start_um.x / 1000.0, 4)
          << ", \"start_y_mm\": " << json_num(sf.start_um.y / 1000.0, 4)
          << ", \"end_x_mm\": " << json_num(sf.end_um.x / 1000.0, 4)
          << ", \"end_y_mm\": " << json_num(sf.end_um.y / 1000.0, 4)
          << ", \"x_mm\": " << json_num(sf.mid_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(sf.mid_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(sf.start_dist_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_num(sf.end_dist_um / 1000.0, 4)
          << ", \"reason\": " << json_escape(sf.reason) << "}";
    }
    o << (r.split_reference_findings.empty() ? "]" : "\n    ]") << "\n  },\n";

    // Layer transitions section.
    o << "  \"layer_transitions\": [";
    for (std::size_t i = 0; i < r.layer_transitions.size(); ++i) {
        const auto& tr = r.layer_transitions[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"leg\": " << json_escape(tr.leg)
          << ", \"layer\": " << json_escape(tr.from_layer)
          << ", \"from_layer\": " << json_escape(tr.from_layer)
          << ", \"to_layer\": " << json_escape(tr.to_layer)
          << ", \"x_mm\": " << json_num(tr.position_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(tr.position_um.y / 1000.0, 4)
          << ", \"distance_from_source_mm\": " << json_num(tr.distance_from_source_um / 1000.0, 4)
          << ", \"via_type\": " << json_escape(tr.via_type)
          << ", \"barrel_length_mm\": " << json_opt_num(tr.barrel_length_um, 0.001, 4)
          << ", \"via_delay_ps\": " << json_opt_num(tr.via_delay_ps, 1.0, 4)
          << ", \"transition_permitted\": " << (tr.transition_permitted ? "true" : "false")
          << ", \"return_via_required\": " << (tr.return_via_required ? "true" : "false")
          << ", \"return_via_found\": " << (tr.return_via_found ? "true" : "false")
          << ", \"nearest_return_via_mm\": " << json_opt_num(tr.nearest_return_via_um, 0.001, 4)
          << ", \"nearest_return_via_net\": " << json_opt_str(tr.nearest_return_via_net)
          << ", \"status\": " << json_escape(check_status_name(tr.status))
          << ", \"reason\": " << json_escape(tr.reason) << "}";
    }
    o << (r.layer_transitions.empty() ? "]" : "\n  ]") << ",\n";

    // Signed skew profile along the route.
    o << "  \"skew_profile\": [";
    for (std::size_t i = 0; i < r.skew_profile.size(); ++i) {
        const auto& s = r.skew_profile[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"layer\": " << json_escape(s.layer)
          << ", \"coupled\": " << (s.coupled ? "true" : "false")
          << ", \"leg_p_x_mm\": " << json_num(s.leg_p_pos_um.x / 1000.0, 4)
          << ", \"leg_p_y_mm\": " << json_num(s.leg_p_pos_um.y / 1000.0, 4)
          << ", \"leg_p_distance_from_source_mm\": " << json_num(s.leg_p_dist_um / 1000.0, 4)
          << ", \"leg_n_x_mm\": " << json_num(s.leg_n_pos_um.x / 1000.0, 4)
          << ", \"leg_n_y_mm\": " << json_num(s.leg_n_pos_um.y / 1000.0, 4)
          << ", \"leg_n_distance_from_source_mm\": " << json_num(s.leg_n_dist_um / 1000.0, 4)
          << ", \"signed_length_mismatch_mm\": " << json_num(s.signed_length_mismatch_um / 1000.0, 4)
          << ", \"signed_delay_skew_ps\": " << json_opt_num(s.signed_delay_skew_ps, 1.0, 4) << "}";
    }
    o << (r.skew_profile.empty() ? "]" : "\n  ]") << ",\n";

    // Unified findings list for IPC plugin table & copper highlighting.
    o << "  \"findings\": [";
    for (std::size_t i = 0; i < r.findings.size(); ++i) {
        const auto& f = r.findings[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"kind\": " << json_escape(f.kind)
          << ", \"check\": " << json_escape(f.check)
          << ", \"severity\": " << json_escape(f.severity)
          << ", \"leg\": " << json_escape(f.leg)
          << ", \"layer\": " << json_escape(f.layer)
          << ", \"x_mm\": " << json_num(f.pos_um.x / 1000.0, 4)
          << ", \"y_mm\": " << json_num(f.pos_um.y / 1000.0, 4)
          << ", \"start_x_mm\": " << (f.start_um ? json_num(f.start_um->x / 1000.0, 4) : "null")
          << ", \"start_y_mm\": " << (f.start_um ? json_num(f.start_um->y / 1000.0, 4) : "null")
          << ", \"end_x_mm\": " << (f.end_um ? json_num(f.end_um->x / 1000.0, 4) : "null")
          << ", \"end_y_mm\": " << (f.end_um ? json_num(f.end_um->y / 1000.0, 4) : "null")
          << ", \"distance_from_source_mm\": " << json_num(f.distance_from_source_um / 1000.0, 4)
          << ", \"end_distance_from_source_mm\": " << json_opt_num(f.end_distance_from_source_um, 0.001, 4)
          << ", \"length_mm\": " << json_opt_num(f.length_um, 0.001, 4)
          << ", \"summary\": " << json_escape(f.summary) << "}";
    }
    o << (r.findings.empty() ? "]" : "\n  ]") << ",\n";

    // Model assumptions, missing inputs, and warnings.
    o << "  \"model\": {\n"
      << "    \"calibration_status\": " << json_escape(delay_calibration_status_name(r.delay_calibration_status))
      << ",\n"
      << "    \"delay_uncertainty_percent\": " << json_opt_num(r.delay_uncertainty_percent, 1.0, 2) << ",\n"
      << "    \"impedance_uncertainty_percent\": " << json_opt_num(r.impedance_uncertainty_percent, 1.0, 2) << ",\n"
      << "    \"assumptions\": ";
    write_str_array(r.model_assumptions);
    o << ",\n    \"missing_inputs\": ";
    write_str_array(r.missing_inputs);
    o << ",\n    \"warnings\": ";
    write_str_array(r.warnings);
    o << "\n  }";
    if (r.zone_fill_check.zones_checked > 0) {
        o << ",\n  \"zone_fill_check\": " << r.zone_fill_check.to_json();
    }
    o << "\n}\n";
    return o.str();
}

}  // namespace kr
