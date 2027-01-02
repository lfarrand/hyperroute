// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "board_shapes.hpp"
#include "kr/board_audit.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/layout_checks.hpp"
#include "kr/part_data.hpp"
#include "kr/placement_io.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {

const char* impedance_topology_name(ImpedanceTopology topology) {
    switch (topology) {
        case ImpedanceTopology::Unknown: return "unknown";
        case ImpedanceTopology::Microstrip: return "microstrip";
        case ImpedanceTopology::SymmetricStripline: return "symmetric_stripline";
        case ImpedanceTopology::AsymmetricStripline: return "asymmetric_stripline";
        case ImpedanceTopology::CoplanarWaveguideGround: return "coplanar_waveguide_ground";
    }
    return "unknown";
}

const char* reference_split_kind_name(ReferenceSplitKind kind) {
    switch (kind) {
        case ReferenceSplitKind::PlaneVoid: return "plane_void";
        case ReferenceSplitKind::PlaneNetSplit: return "plane_net_split";
        case ReferenceSplitKind::NoReferenceCopper: return "no_reference_copper";
    }
    return "plane_void";
}

const char* hygiene_kind_name(HygieneKind kind) {
    switch (kind) {
        case HygieneKind::OrphanStub: return "orphan_stub";
        case HygieneKind::RedundantLoop: return "redundant_loop";
        case HygieneKind::AcuteAcidTrap: return "acute_acid_trap";
        case HygieneKind::SoftSliverJoint: return "soft_sliver_joint";
        case HygieneKind::DanglingVia: return "dangling_via";
        case HygieneKind::LongOffGridSegment: return "long_off_grid_segment";
        case HygieneKind::AwkwardPadEntry: return "awkward_pad_entry";
        case HygieneKind::MountingHoleClearance: return "mounting_hole_clearance";
        case HygieneKind::FiducialClearance: return "fiducial_clearance";
        case HygieneKind::SolderMaskHazard: return "solder_mask_hazard";
        case HygieneKind::PourIntrusion: return "pour_intrusion";
        case HygieneKind::SilkscreenHazard: return "silkscreen_hazard";
    }
    return "orphan_stub";
}

const char* board_verdict_name(BoardVerdict verdict) {
    switch (verdict) {
        case BoardVerdict::CompleteClean: return "complete-clean";
        case BoardVerdict::CompleteEscalated: return "complete-escalated";
        case BoardVerdict::Incomplete: return "incomplete";
        case BoardVerdict::DrcFailed: return "drc-failed";
    }
    return "drc-failed";
}

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEulerE = 2.71828182845904523536;
constexpr double kEta0Ohm = 376.730313668;        // Free-space wave impedance (ohm)
constexpr double kSpeedOfLightMmPerPs = 0.299792458;  // c0 in mm/ps
constexpr double kEpsUm = 1e-6;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

void push_unique(std::vector<std::string>& dst, const std::string& val) {
    if (val.empty()) return;
    if (std::find(dst.begin(), dst.end(), val) == dst.end()) dst.push_back(val);
}

std::string format_num(double v, int decimals = 4) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[64];
    const auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, decimals);
    if (ec != std::errc{}) return "0";
    std::string s(buf, ptr);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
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
    return format_num(v, decimals);
}

std::string json_opt_num(const std::optional<double>& v, double scale = 1.0, int decimals = 4) {
    if (!v || !std::isfinite(*v)) return "null";
    return json_num(*v * scale, decimals);
}

// KiCad board-frame rotation (+X right, +Y down; positive angle rotates +X toward -Y).
Vec2 kicad_rotate(Vec2 p, double deg) {
    const double rad = deg * (kPi / 180.0);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return {p.x * c + p.y * s, -p.x * s + p.y * c};
}

// ---------------------------------------------------------------------------
// Analytical math primitives (arithmetic-geometric mean, elliptic ratios)
// ---------------------------------------------------------------------------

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

// K(k) / K'(k) = agm(1, k) / agm(1, k') given both k and k' = sqrt(1 - k^2).
double elliptic_ratio_kkp(double k, double kp) {
    const double kc = std::clamp(k, 1e-15, 1.0 - 1e-15);
    const double kpc = std::clamp(kp, 1e-15, 1.0 - 1e-15);
    return agm(1.0, kc) / agm(1.0, kpc);
}

// 1 - exp(-2u) with full precision for small and large u > 0.
double one_minus_exp_m2(double u) {
    return -std::expm1(-2.0 * u);
}

// Exact Cohn (1955) zero-thickness stripline normalized capacitance C / eps = 4 * K(k) / K'(k).
double stripline_c_zero(double w, double b) {
    const double x = (kPi * 0.5) * (w / b);
    if (x > 12.0) {
        return 4.0 * (w / b) + (8.0 / kPi) * std::log(2.0);
    }
    const double k = std::tanh(x);
    const double kp = 1.0 / std::cosh(x);
    return 4.0 * elliptic_ratio_kkp(k, kp);
}

// ---------------------------------------------------------------------------
// 1. Stackup Impedance Solver implementation
// ---------------------------------------------------------------------------

ImpedanceValidityBounds bounds_for(ImpedanceTopology topo, bool coupled) {
    ImpedanceValidityBounds b;
    switch (topo) {
        case ImpedanceTopology::Microstrip:
            if (coupled) {
                b.min_w_over_h = 0.1;
                b.max_w_over_h = 10.0;
                b.min_s_over_h = 0.05;
                b.max_s_over_h = 100.0;
                b.max_t_over_h = 0.20;
                b.min_er = 1.0;
                b.max_er = 18.0;
            } else {
                b.min_w_over_h = 0.01;
                b.max_w_over_h = 100.0;
                b.max_t_over_h = 0.25;
                b.min_er = 1.0;
                b.max_er = 20.0;
            }
            break;
        case ImpedanceTopology::SymmetricStripline:
        case ImpedanceTopology::AsymmetricStripline:
            b.min_w_over_h = 0.05;
            b.max_w_over_h = 10.0;
            b.min_s_over_h = coupled ? 0.05 : 0.0;
            b.max_s_over_h = coupled ? 100.0 : 0.0;
            b.max_t_over_h = 0.25;
            b.min_er = 1.0;
            b.max_er = 20.0;
            break;
        case ImpedanceTopology::CoplanarWaveguideGround:
            b.min_w_over_h = 0.05;
            b.max_w_over_h = 10.0;
            b.min_s_over_h = coupled ? 0.05 : 0.0;
            b.max_s_over_h = coupled ? 100.0 : 0.0;
            b.max_t_over_h = 0.25;
            b.min_er = 1.0;
            b.max_er = 20.0;
            b.min_cpw_g_over_h = 0.05;
            b.max_cpw_g_over_h = 20.0;
            break;
        case ImpedanceTopology::Unknown:
            break;
    }
    return b;
}

struct HjSingleOut {
    double z0_ohm = 0.0;
    double er_eff = 1.0;
};

// Hammerstad & Jensen (1980) microstrip with finite copper thickness correction.
HjSingleOut eval_hj_microstrip(double w, double h, double t, double er) {
    const double u = w / h;
    const double th = std::max(0.0, t / h);
    double du1 = 0.0;
    double dur = 0.0;
    if (th > 1e-9) {
        const double arg = std::sqrt(6.517 * u);
        const double coth_v = (arg < 20.0) ? (1.0 / std::tanh(arg)) : 1.0;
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
    const double z0 = z_a1 / std::sqrt(er_eff);
    return {z0, er_eff};
}

bool read_dielectric_stack(const KiCadStackup& stackup,
                           std::string_view layer_a,
                           std::string_view layer_b,
                           double& h_out,
                           double& er_out,
                           std::vector<std::string>& missing_fields,
                           std::string& refusal_reason) {
    const auto dies = stackup.dielectrics_between(layer_a, layer_b);
    if (dies.empty()) {
        const std::string field = "dielectric(" + std::string(layer_a) + ".." + std::string(layer_b) + ")";
        push_unique(missing_fields, field);
        refusal_reason = "no dielectric layers found in stackup between '" + std::string(layer_a) +
                         "' and '" + std::string(layer_b) + "'";
        return false;
    }
    double h_sum = 0.0;
    double h_over_er_sum = 0.0;
    bool ok = true;
    for (const auto* d : dies) {
        if (!d->thickness_um || !std::isfinite(*d->thickness_um) || *d->thickness_um <= 0.0) {
            push_unique(missing_fields, d->name + ".thickness");
            refusal_reason = "dielectric '" + d->name + "' missing positive thickness";
            ok = false;
        }
        if (!d->epsilon_r || !std::isfinite(*d->epsilon_r) || *d->epsilon_r < 1.0) {
            push_unique(missing_fields, d->name + ".epsilon_r");
            if (refusal_reason.empty()) {
                refusal_reason = "dielectric '" + d->name + "' missing valid epsilon_r (>= 1.0)";
            }
            ok = false;
        }
        if (ok) {
            h_sum += *d->thickness_um;
            h_over_er_sum += (*d->thickness_um) / (*d->epsilon_r);
        }
    }
    if (!ok || h_sum <= kEpsUm || h_over_er_sum <= 0.0) return false;
    h_out = h_sum;
    er_out = h_sum / h_over_er_sum;
    return true;
}

}  // namespace

bool extract_layer_impedance_geometry(const KiCadStackup& stackup,
                                      std::string_view signal_layer,
                                      ImpedanceLayerGeometry& out_geom,
                                      std::vector<std::string>& missing_fields,
                                      std::string& refusal_reason,
                                      std::optional<double> coplanar_gap_um,
                                      bool model_solder_mask) {
    out_geom = ImpedanceLayerGeometry{};
    out_geom.signal_layer = std::string(signal_layer);
    out_geom.coplanar_gap_um = coplanar_gap_um;
    out_geom.model_solder_mask = model_solder_mask;
    missing_fields.clear();
    refusal_reason.clear();

    if (coplanar_gap_um.has_value() && (!std::isfinite(*coplanar_gap_um) || *coplanar_gap_um <= 0.0)) {
        missing_fields.push_back("coplanar_gap_um");
        refusal_reason = "coplanar_gap_um must be positive and finite when specified";
        return false;
    }

    if (!stackup.has_stackup || stackup.copper_layers.empty()) {
        missing_fields.push_back("stackup");
        refusal_reason = "board stackup section is missing";
        return false;
    }

    const auto* cu = stackup.find_copper(signal_layer);
    if (!cu) {
        missing_fields.push_back("copper." + std::string(signal_layer));
        refusal_reason = "signal layer '" + std::string(signal_layer) + "' not present in stackup";
        return false;
    }
    if (!cu->thickness_um || !std::isfinite(*cu->thickness_um) || *cu->thickness_um <= 0.0) {
        missing_fields.push_back(std::string(signal_layer) + ".thickness");
        refusal_reason = "copper thickness missing for layer '" + std::string(signal_layer) + "'";
        return false;
    }
    out_geom.copper_thickness_um = *cu->thickness_um;

    const auto adj = stackup.adjacent_copper_layers(signal_layer);
    const bool has_above = !adj.first.empty();
    const bool has_below = !adj.second.empty();
    if (!has_above && !has_below) {
        missing_fields.push_back("reference_layer");
        refusal_reason = "layer '" + std::string(signal_layer) + "' has no adjacent reference copper layer";
        return false;
    }

    if (has_above != has_below) {
        const std::string ref_layer = has_above ? adj.first : adj.second;
        out_geom.reference_layers.push_back(ref_layer);
        if (!read_dielectric_stack(stackup, signal_layer, ref_layer, out_geom.dielectric_h1_um,
                                   out_geom.dielectric_er1, missing_fields, refusal_reason)) {
            return false;
        }
        const std::string mask_name = has_below ? "F.Mask" : "B.Mask";
        for (const auto& m : stackup.solder_masks) {
            if (m.name == mask_name) {
                if (m.thickness_um && *m.thickness_um > 0.0) out_geom.solder_mask_thickness_um = *m.thickness_um;
                if (m.epsilon_r && *m.epsilon_r >= 1.0) out_geom.solder_mask_er = *m.epsilon_r;
                break;
            }
        }
        if (coplanar_gap_um && *coplanar_gap_um > 0.0) {
            if (model_solder_mask) {
                refusal_reason =
                    "solder-mask modeling is not supported for coplanar waveguide with ground (CPWG); "
                    "disable model_solder_mask or use bare CPWG";
                return false;
            }
            out_geom.topology = ImpedanceTopology::CoplanarWaveguideGround;
        } else {
            if (model_solder_mask) {
                bool mask_ok = true;
                if (!out_geom.solder_mask_thickness_um || *out_geom.solder_mask_thickness_um <= 0.0) {
                    push_unique(missing_fields, mask_name + ".thickness");
                    mask_ok = false;
                }
                if (!out_geom.solder_mask_er || *out_geom.solder_mask_er < 1.0) {
                    push_unique(missing_fields, mask_name + ".epsilon_r");
                    mask_ok = false;
                }
                if (!mask_ok) {
                    refusal_reason = "solder-mask modeling requested on '" + std::string(signal_layer) +
                                     "' but '" + mask_name + "' thickness or epsilon_r is missing";
                    return false;
                }
            }
            out_geom.topology = ImpedanceTopology::Microstrip;
        }
        return true;
    }

    // Inner layer: two adjacent reference layers (stripline).
    if (coplanar_gap_um && *coplanar_gap_um > 0.0) {
        refusal_reason = "coplanar waveguide with ground (CPWG) applies to outer layers, not inner layer '" +
                         std::string(signal_layer) + "'";
        return false;
    }
    out_geom.reference_layers.push_back(adj.first);
    out_geom.reference_layers.push_back(adj.second);
    bool ok_above = read_dielectric_stack(stackup, signal_layer, adj.first, out_geom.dielectric_h1_um,
                                          out_geom.dielectric_er1, missing_fields, refusal_reason);
    bool ok_below = read_dielectric_stack(stackup, signal_layer, adj.second, out_geom.dielectric_h2_um,
                                          out_geom.dielectric_er2, missing_fields, refusal_reason);
    if (!ok_above || !ok_below) return false;

    const double h_max = std::max(out_geom.dielectric_h1_um, out_geom.dielectric_h2_um);
    if (std::abs(out_geom.dielectric_h1_um - out_geom.dielectric_h2_um) <= 1e-3 * h_max &&
        std::abs(out_geom.dielectric_er1 - out_geom.dielectric_er2) <= 1e-3) {
        out_geom.topology = ImpedanceTopology::SymmetricStripline;
    } else {
        out_geom.topology = ImpedanceTopology::AsymmetricStripline;
    }
    return true;
}

ImpedanceSolveResult solve_impedance(const ImpedanceLayerGeometry& geom,
                                     double width_um,
                                     std::optional<double> diff_gap_um) {
    ImpedanceSolveResult res;
    res.topology = geom.topology;
    res.width_um = width_um;
    res.gap_um = diff_gap_um;
    res.coplanar_gap_um = geom.coplanar_gap_um;

    const bool coupled = diff_gap_um.has_value();
    res.bounds = bounds_for(geom.topology, coupled);

    auto refuse = [&](const std::string& reason, const std::string& missing = {}) {
        res.ok = false;
        res.refusal_reason = reason;
        if (!missing.empty()) push_unique(res.missing_fields, missing);
        return res;
    };

    if (geom.topology == ImpedanceTopology::Unknown) {
        return refuse("unsupported or unknown stackup topology", "topology");
    }
    if (!std::isfinite(width_um) || width_um <= 0.0) {
        return refuse("track width must be positive", "width_um");
    }
    if (coupled && (!std::isfinite(*diff_gap_um) || *diff_gap_um <= 0.0)) {
        return refuse("differential gap must be positive when specified", "diff_gap_um");
    }
    if (!std::isfinite(geom.copper_thickness_um) || geom.copper_thickness_um < 0.0) {
        return refuse("copper thickness must be non-negative", "copper_thickness_um");
    }
    if (!std::isfinite(geom.dielectric_h1_um) || geom.dielectric_h1_um <= 0.0) {
        return refuse("dielectric height h1 must be positive", "dielectric_h1_um");
    }
    if (!std::isfinite(geom.dielectric_er1) || geom.dielectric_er1 < res.bounds.min_er ||
        geom.dielectric_er1 > res.bounds.max_er) {
        return refuse("dielectric epsilon_r (" + format_num(geom.dielectric_er1, 3) +
                      ") outside stated validity bounds [" + format_num(res.bounds.min_er, 2) + ", " +
                      format_num(res.bounds.max_er, 2) + "]");
    }

    if (geom.topology == ImpedanceTopology::Microstrip) {
        const double h = geom.dielectric_h1_um;
        const double t = geom.copper_thickness_um;
        const double er = geom.dielectric_er1;
        const double u = width_um / h;
        const double th = t / h;

        if (u < res.bounds.min_w_over_h || u > res.bounds.max_w_over_h) {
            return refuse("microstrip w/h (" + format_num(u, 4) + ") outside stated validity bounds [" +
                          format_num(res.bounds.min_w_over_h, 3) + ", " +
                          format_num(res.bounds.max_w_over_h, 2) + "]");
        }
        if (th > res.bounds.max_t_over_h) {
            return refuse("microstrip t/h (" + format_num(th, 4) + ") exceeds stated bound " +
                          format_num(res.bounds.max_t_over_h, 3));
        }

        const HjSingleOut hj = eval_hj_microstrip(width_um, h, t, er);
        double er_eff = hj.er_eff;
        double z0 = hj.z0_ohm;

        bool mask_applied = false;
        if (geom.model_solder_mask) {
            bool mask_ok = true;
            if (!geom.solder_mask_thickness_um || !std::isfinite(*geom.solder_mask_thickness_um) ||
                *geom.solder_mask_thickness_um <= 0.0) {
                push_unique(res.missing_fields, "solder_mask.thickness");
                mask_ok = false;
            }
            if (!geom.solder_mask_er || !std::isfinite(*geom.solder_mask_er) || *geom.solder_mask_er < 1.0) {
                push_unique(res.missing_fields, "solder_mask.epsilon_r");
                mask_ok = false;
            }
            if (!mask_ok) {
                return refuse("solder-mask modeling requested for microstrip but mask thickness or epsilon_r is missing");
            }
            if (*geom.solder_mask_thickness_um / h > 0.5) {
                return refuse("solder mask thickness/h exceeds 0.5 model bound");
            }
            const double er_m = apply_solder_mask_er_shift(er_eff, er, h, *geom.solder_mask_thickness_um,
                                                           *geom.solder_mask_er);
            z0 *= std::sqrt(er_eff / er_m);
            er_eff = er_m;
            mask_applied = true;
        }
        res.solder_mask_applied = mask_applied;
        res.z0_ohm = z0;

        if (!coupled) {
            res.equation_id = mask_applied ? "hammerstad_jensen_1980_microstrip_soldermask"
                                           : "hammerstad_jensen_1980_microstrip";
            res.epsilon_eff = er_eff;
            res.delay_ps_per_mm = std::sqrt(er_eff) / kSpeedOfLightMmPerPs;
            res.ok = true;
            return res;
        }

        const double s = *diff_gap_um;
        const double g = s / h;
        if (g < res.bounds.min_s_over_h || g > res.bounds.max_s_over_h) {
            return refuse("coupled microstrip s/h (" + format_num(g, 4) + ") outside stated validity bounds [" +
                          format_num(res.bounds.min_s_over_h, 3) + ", " +
                          format_num(res.bounds.max_s_over_h, 2) + "]");
        }
        if (t > 0.5 * s) {
            return refuse("coupled microstrip copper thickness t exceeds 0.5*gap");
        }

        res.equation_id = mask_applied ? "kirschning_jansen_1984_coupled_microstrip_soldermask"
                                       : "kirschning_jansen_1984_coupled_microstrip";
        if (g > 10.0) {
            res.z_even_ohm = z0;
            res.z_odd_ohm = z0;
            res.z_diff_ohm = 2.0 * z0;
            res.epsilon_eff = er_eff;
            res.delay_ps_per_mm = std::sqrt(er_eff) / kSpeedOfLightMmPerPs;
            res.ok = true;
            return res;
        }

        // Kirschning & Jansen (1984), IEEE Trans. MTT-32(1):83-90.
        const double g2 = g * g;
        const double v = u * (20.0 + g2) / (10.0 + g2) + g * std::exp(-g);
        const double v2 = v * v;
        const double v4 = v2 * v2;
        const double ae = 1.0 + (1.0 / 49.0) * std::log((v4 + (v / 52.0) * (v / 52.0)) / (v4 + 0.432)) +
                          (1.0 / 18.7) * std::log(1.0 + std::pow(v / 18.1, 3.0));
        const double be = 0.564 * std::pow((er - 0.9) / (er + 3.0), 0.053);
        double er_e = 0.5 * (er + 1.0) + 0.5 * (er - 1.0) * std::pow(1.0 + 10.0 / v, -ae * be);

        const double ao = 0.7287 * (hj.er_eff - 0.5 * (er + 1.0)) * (1.0 - std::exp(-0.179 * u));
        const double bo = 0.747 * er / (0.15 + er);
        const double co = bo - (bo - 0.207) * std::exp(-0.414 * u);
        const double d_o = 0.593 + 0.694 * std::exp(-0.562 * u);
        double er_o = (0.5 * (er + 1.0) + ao - hj.er_eff) * std::exp(-co * std::pow(g, d_o)) + hj.er_eff;
        er_e = std::clamp(er_e, 1.0, er);
        er_o = std::clamp(er_o, 1.0, er);

        const double q1 = 0.8695 * std::pow(u, 0.194);
        const double q2 = 1.0 + 0.7519 * g + 0.189 * std::pow(g, 2.31);
        const double g10 = std::pow(g, 10.0);
        const double q3 = 0.1975 + std::pow(16.6 + std::pow(8.4 / g, 6.0), -0.387) +
                          (1.0 / 241.0) * std::log(g10 / (1.0 + std::pow(g / 3.4, 10.0)));
        const double eg = std::exp(-g);
        const double q4 = (2.0 * q1 / q2) / (eg * std::pow(u, q3) + (2.0 - eg) * std::pow(u, -q3));
        const double q5 = 1.794 + 1.14 * std::log(1.0 + 0.638 / (g + 0.517 * std::pow(g, 2.43)));
        const double q6 = 0.2305 + (1.0 / 281.3) * std::log(g10 / (1.0 + std::pow(g / 5.8, 10.0))) +
                          (1.0 / 5.1) * std::log(1.0 + 0.598 * std::pow(g, 1.154));
        const double q7 = (10.0 + 190.0 * g2) / (1.0 + 82.3 * g2 * g);
        const double q8 = std::exp(-6.5 - 0.95 * std::log(g) - std::pow(g / 0.15, 5.0));
        const double q9 = std::log(q7) * (q8 + 1.0 / 16.5);
        const double q10 = (1.0 / q2) * (q2 * q4 - q5 * std::exp(std::log(u) * q6 * std::pow(u, -q9)));

        const double z0_s = hj.z0_ohm;
        const double sq_er_s = std::sqrt(hj.er_eff);
        double ze = z0_s * std::sqrt(hj.er_eff / er_e) / std::max(1e-6, 1.0 - (z0_s / kEta0Ohm) * sq_er_s * q4);
        double zo = z0_s * std::sqrt(hj.er_eff / er_o) / std::max(1e-6, 1.0 - (z0_s / kEta0Ohm) * sq_er_s * q10);
        if (mask_applied) {
            const double er_o_m = apply_solder_mask_er_shift(er_o, er, h, *geom.solder_mask_thickness_um,
                                                             *geom.solder_mask_er);
            const double er_e_m = apply_solder_mask_er_shift(er_e, er, h, *geom.solder_mask_thickness_um,
                                                             *geom.solder_mask_er);
            zo *= std::sqrt(er_o / er_o_m);
            ze *= std::sqrt(er_e / er_e_m);
            er_o = er_o_m;
        }
        res.z_even_ohm = ze;
        res.z_odd_ohm = zo;
        res.z_diff_ohm = 2.0 * zo;
        res.epsilon_eff = er_o;
        res.delay_ps_per_mm = std::sqrt(er_o) / kSpeedOfLightMmPerPs;
        res.ok = true;
        return res;
    }

    if (geom.topology == ImpedanceTopology::SymmetricStripline ||
        geom.topology == ImpedanceTopology::AsymmetricStripline) {
        if (!std::isfinite(geom.dielectric_h2_um) || geom.dielectric_h2_um <= 0.0) {
            return refuse("stripline lower dielectric height h2 must be positive", "dielectric_h2_um");
        }
        if (!std::isfinite(geom.dielectric_er2) || geom.dielectric_er2 < res.bounds.min_er ||
            geom.dielectric_er2 > res.bounds.max_er) {
            return refuse("stripline lower dielectric epsilon_r outside stated validity bounds");
        }
        const double h1 = geom.dielectric_h1_um;
        const double h2 = geom.dielectric_h2_um;
        const double t = geom.copper_thickness_um;
        const double b = h1 + h2 + t;
        const double wb = width_um / b;
        const double tb = t / b;
        const double sym_ratio = std::min(h1, h2) / std::max(h1, h2);

        if (wb < res.bounds.min_w_over_h || wb > res.bounds.max_w_over_h) {
            return refuse("stripline w/b (" + format_num(wb, 4) + ") outside stated validity bounds [" +
                          format_num(res.bounds.min_w_over_h, 3) + ", " +
                          format_num(res.bounds.max_w_over_h, 2) + "]");
        }
        if (tb > res.bounds.max_t_over_h) {
            return refuse("stripline t/b (" + format_num(tb, 4) + ") exceeds stated bound " +
                          format_num(res.bounds.max_t_over_h, 3));
        }
        if (sym_ratio < 0.1) {
            return refuse("asymmetric stripline min(h1,h2)/max(h1,h2) (" + format_num(sym_ratio, 4) +
                          ") below 0.1 model bound");
        }

        auto sym_c_single = [&](double bs) -> double {
            const double x = std::min(0.95, t / bs);
            const double cf0 = (2.0 / kPi) * std::log(2.0);
            const double cf = (x > 1e-6)
                                  ? (((2.0 / kPi) * std::log(1.0 / (1.0 - x) + 1.0) -
                                      (x / kPi) * std::log(1.0 / ((1.0 - x) * (1.0 - x)) - 1.0)) /
                                     (1.0 - x))
                                  : cf0;
            const double c0 = stripline_c_zero(width_um, bs);
            return c0 + 4.0 * (cf - cf0) + 4.0 * width_um * (1.0 / (bs - t) - 1.0 / bs);
        };

        const bool equal_h = std::abs(h1 - h2) <= 1e-3 * std::max(h1, h2);
        const bool equal_er = std::abs(geom.dielectric_er1 - geom.dielectric_er2) <= 1e-3;
        const bool is_sym = (geom.topology == ImpedanceTopology::SymmetricStripline) && equal_h && equal_er;
        double c_single = 0.0;
        double er = geom.dielectric_er1;
        double b_eff = b;
        if (is_sym) {
            c_single = sym_c_single(b);
            er = geom.dielectric_er1;
        } else {
            // Wadell (1991) / Cohn offset stripline per-side capacitance superposition:
            // C_air = C1_air + C2_air, C_diel = er1 * C1_air + er2 * C2_air, er_eff = C_diel / C_air.
            // In the wide-strip limit this converges to (er1/h1 + er2/h2) / (1/h1 + 1/h2).
            const double c1_air = 0.5 * sym_c_single(2.0 * h1 + t);
            const double c2_air = 0.5 * sym_c_single(2.0 * h2 + t);
            c_single = c1_air + c2_air;
            const double c_diel = geom.dielectric_er1 * c1_air + geom.dielectric_er2 * c2_air;
            er = c_diel / std::max(1e-12, c_single);
            b_eff = 2.0 * (2.0 * h1 * h2 / (h1 + h2)) + t;
        }
        const double eta = kEta0Ohm / std::sqrt(er);
        res.z0_ohm = eta / std::max(1e-9, c_single);
        res.epsilon_eff = er;
        res.delay_ps_per_mm = std::sqrt(er) / kSpeedOfLightMmPerPs;

        if (!coupled) {
            res.equation_id = is_sym ? "cohn_1955_symmetric_stripline" : "wadell_cohn_asymmetric_stripline";
            res.ok = true;
            return res;
        }

        const double s = *diff_gap_um;
        const double sb = s / b;
        if (sb < res.bounds.min_s_over_h || sb > res.bounds.max_s_over_h) {
            return refuse("coupled stripline s/b (" + format_num(sb, 4) + ") outside stated validity bounds [" +
                          format_num(res.bounds.min_s_over_h, 3) + ", " +
                          format_num(res.bounds.max_s_over_h, 2) + "]");
        }
        if (t > 0.5 * s) {
            return refuse("coupled stripline copper thickness t exceeds 0.5*gap");
        }

        res.equation_id = is_sym ? "cohn_1955_coupled_symmetric_stripline"
                                 : "wadell_cohn_coupled_asymmetric_stripline";
        const double xa = (kPi * 0.5) * (width_um / b_eff);
        const double xb = (kPi * 0.5) * ((width_um + s) / b_eff);
        const double c_single_zero = stripline_c_zero(width_um, b_eff);
        double c_odd_zero = c_single_zero;
        double c_even_zero = c_single_zero;
        if (xb <= 15.0) {
            const double ko = std::clamp(std::tanh(xa) / std::tanh(xb), 1e-12, 1.0 - 1e-12);
            const double kpo = std::sqrt(std::max(1e-24, 1.0 - ko * ko));
            c_odd_zero = 4.0 * elliptic_ratio_kkp(ko, kpo);
            const double ke = std::clamp(std::tanh(xa) * std::tanh(xb), 1e-12, 1.0 - 1e-12);
            const double kpe = std::sqrt(std::max(1e-24, 1.0 - ke * ke));
            c_even_zero = 4.0 * elliptic_ratio_kkp(ke, kpe);
        }
        const double c_odd = c_single + std::max(0.0, c_odd_zero - c_single_zero) + (2.0 * t / s);
        const double c_even = std::max(1e-6, c_single - std::max(0.0, c_single_zero - c_even_zero));
        res.z_even_ohm = eta / c_even;
        res.z_odd_ohm = eta / c_odd;
        res.z_diff_ohm = 2.0 * (*res.z_odd_ohm);
        res.ok = true;
        return res;
    }

    // Coplanar waveguide with ground (CPWG).
    if (geom.model_solder_mask) {
        return refuse("solder-mask modeling is not supported for coplanar waveguide with ground (CPWG); "
                      "disable model_solder_mask or use bare CPWG");
    }
    if (!geom.coplanar_gap_um || !std::isfinite(*geom.coplanar_gap_um) || *geom.coplanar_gap_um <= 0.0) {
        return refuse("coplanar waveguide with ground requires positive coplanar_gap_um", "coplanar_gap_um");
    }
    const double h = geom.dielectric_h1_um;
    const double t = geom.copper_thickness_um;
    const double er = geom.dielectric_er1;
    const double g_cpw = *geom.coplanar_gap_um;
    const double wh = width_um / h;
    const double gh = g_cpw / h;
    const double th = t / h;

    if (wh < res.bounds.min_w_over_h || wh > res.bounds.max_w_over_h) {
        return refuse("CPWG w/h (" + format_num(wh, 4) + ") outside stated validity bounds [" +
                      format_num(res.bounds.min_w_over_h, 3) + ", " +
                      format_num(res.bounds.max_w_over_h, 2) + "]");
    }
    if (gh < *res.bounds.min_cpw_g_over_h || gh > *res.bounds.max_cpw_g_over_h) {
        return refuse("CPWG g/h (" + format_num(gh, 4) + ") outside stated validity bounds [" +
                      format_num(*res.bounds.min_cpw_g_over_h, 3) + ", " +
                      format_num(*res.bounds.max_cpw_g_over_h, 2) + "]");
    }
    if (th > res.bounds.max_t_over_h || t > 0.5 * g_cpw) {
        return refuse("CPWG copper thickness exceeds stated t/h <= 0.25 or t <= 0.5*g_cpw bound");
    }

    auto eval_cpwg_single = [&](double w_in, double g_in) -> std::pair<double, double> {
        const double k0 = w_in / (w_in + 2.0 * g_in);
        const double k0p = std::sqrt(std::max(1e-30, 1.0 - k0 * k0));
        const double xw = (kPi * w_in) / (4.0 * h);
        const double xg = (kPi * (w_in + 2.0 * g_in)) / (4.0 * h);
        const double k1 = (xg < 18.0) ? (std::tanh(xw) / std::tanh(xg)) : std::tanh(xw);
        const double k1p = (k1 < 0.999999)
                               ? std::sqrt(std::max(1e-30, 1.0 - k1 * k1))
                               : (2.0 * std::exp(-xw) *
                                  std::sqrt(std::max(1e-300, one_minus_exp_m2(xg - xw) * one_minus_exp_m2(xg + xw))) /
                                  one_minus_exp_m2(xg));
        const double r0 = elliptic_ratio_kkp(k0, k0p);
        const double r1 = elliptic_ratio_kkp(k1, k1p);
        const double er_0 = (r0 + er * r1) / (r0 + r1);
        return {r0 + r1, er_0};
    };

    const auto [r_sum_0, er_eff_0] = eval_cpwg_single(width_um, g_cpw);
    double er_eff = er_eff_0;
    double z0 = (60.0 * kPi) / (std::sqrt(er_eff) * r_sum_0);
    if (t > 1e-9) {
        const double delta = (1.25 * t / kPi) * (1.0 + std::log(4.0 * kPi * width_um / t));
        const double we = width_um + delta;
        const double ge = std::max(0.1 * g_cpw, g_cpw - delta);
        const auto [r_sum_e, er_unused] = eval_cpwg_single(we, ge);
        (void)er_unused;
        const double k0 = width_um / (width_um + 2.0 * g_cpw);
        const double r0 = elliptic_ratio_kkp(k0, std::sqrt(std::max(1e-30, 1.0 - k0 * k0)));
        er_eff = std::clamp(er_eff_0 - (er_eff_0 - 1.0) * (0.7 * t / g_cpw) / (r0 + 0.7 * t / g_cpw), 1.0, er);
        z0 = (60.0 * kPi) / (std::sqrt(er_eff) * r_sum_e);
    }
    res.z0_ohm = z0;

    if (!coupled) {
        res.equation_id = "veyres_fouad_hanna_1980_cpwg";
        res.epsilon_eff = er_eff;
        res.delay_ps_per_mm = std::sqrt(er_eff) / kSpeedOfLightMmPerPs;
        res.ok = true;
        return res;
    }

    const double s = *diff_gap_um;
    const double sh = s / h;
    if (sh < res.bounds.min_s_over_h || sh > res.bounds.max_s_over_h) {
        return refuse("coupled CPWG s/h (" + format_num(sh, 4) + ") outside stated validity bounds [" +
                      format_num(res.bounds.min_s_over_h, 3) + ", " +
                      format_num(res.bounds.max_s_over_h, 2) + "]");
    }
    if (t > 0.5 * s) {
        return refuse("coupled CPWG copper thickness t exceeds 0.5*gap");
    }

    // Ghione & Naldi (1987) overflow-free conformal mapping for odd-mode coupled CPWG.
    const double a = 0.5 * s;
    const double b = a + width_um;
    const double c = b + g_cpw;
    const double k0o = std::sqrt(((b * b - a * a) * c * c) / (b * b * (c * c - a * a)));
    const double k0op = std::sqrt((a * a * (c * c - b * b)) / (b * b * (c * c - a * a)));
    const double xa = (kPi * a) / (2.0 * h);
    const double xb = (kPi * b) / (2.0 * h);
    const double xc = (kPi * c) / (2.0 * h);
    const double m_ba = one_minus_exp_m2(xb - xa);
    const double m_bpa = one_minus_exp_m2(xb + xa);
    const double m_ca = one_minus_exp_m2(xc - xa);
    const double m_cpa = one_minus_exp_m2(xc + xa);
    const double m_cb = one_minus_exp_m2(xc - xb);
    const double m_cpb = one_minus_exp_m2(xc + xb);
    const double m_a = one_minus_exp_m2(xa);
    const double m_b = one_minus_exp_m2(xb);
    const double m_c = one_minus_exp_m2(xc);
    const double k1o = std::sqrt((m_ba * m_bpa * m_c * m_c) / std::max(1e-300, m_ca * m_cpa * m_b * m_b));
    const double k1op = std::exp(-(xb - xa)) *
                        std::sqrt((m_a * m_a * m_cb * m_cpb) / std::max(1e-300, m_b * m_b * m_ca * m_cpa));
    const double r0o = elliptic_ratio_kkp(k0o, k0op);
    const double r1o = elliptic_ratio_kkp(k1o, k1op);
    const double er_o = std::clamp((r0o + er * r1o) / (r0o + r1o), 1.0, er);
    const double c_odd_air = r0o + r1o + ((t > 1e-9) ? (t / s + 0.5 * t / g_cpw) : 0.0);
    const double z0o = kEta0Ohm / (std::sqrt(er_o) * c_odd_air);

    res.equation_id = "ghione_naldi_1987_coupled_cpwg";
    res.z_odd_ohm = z0o;
    res.z_diff_ohm = 2.0 * z0o;
    res.epsilon_eff = er_o;
    res.delay_ps_per_mm = std::sqrt(er_o) / kSpeedOfLightMmPerPs;
    res.ok = true;
    return res;
}

namespace {

double reference_height_for_bounds(const ImpedanceLayerGeometry& geom) {
    if (geom.topology == ImpedanceTopology::SymmetricStripline ||
        geom.topology == ImpedanceTopology::AsymmetricStripline) {
        return geom.dielectric_h1_um + geom.dielectric_h2_um + geom.copper_thickness_um;
    }
    return geom.dielectric_h1_um;
}

}  // namespace

ImpedanceInverseResult solve_width_for_z0(const ImpedanceLayerGeometry& geom,
                                          double target_z0_ohm) {
    ImpedanceInverseResult out;
    out.topology = geom.topology;
    out.target_ohm = target_z0_ohm;
    out.is_differential = false;
    out.bounds = bounds_for(geom.topology, false);

    if (!std::isfinite(target_z0_ohm) || target_z0_ohm <= 0.0) {
        out.refusal_reason = "target Z0 must be positive";
        return out;
    }
    const double href = reference_height_for_bounds(geom);
    if (!std::isfinite(href) || href <= 0.0) {
        out.refusal_reason = "invalid dielectric reference height in stackup geometry";
        return out;
    }

    const double w_lo = out.bounds.min_w_over_h * href * 1.0001;
    const double w_hi = out.bounds.max_w_over_h * href * 0.9999;
    const ImpedanceSolveResult r_lo = solve_impedance(geom, w_lo);
    const ImpedanceSolveResult r_hi = solve_impedance(geom, w_hi);
    if (!r_lo.ok) {
        out.refusal_reason = r_lo.refusal_reason;
        out.missing_fields = r_lo.missing_fields;
        return out;
    }
    if (!r_hi.ok) {
        out.refusal_reason = r_hi.refusal_reason;
        out.missing_fields = r_hi.missing_fields;
        return out;
    }

    out.equation_id = r_lo.equation_id;
    out.achievable_min_ohm = r_hi.z0_ohm;
    out.achievable_max_ohm = r_lo.z0_ohm;
    if (target_z0_ohm < out.achievable_min_ohm || target_z0_ohm > out.achievable_max_ohm) {
        out.refusal_reason = "target Z0 (" + format_num(target_z0_ohm, 2) +
                             " ohm) is outside achievable range [" +
                             format_num(out.achievable_min_ohm, 2) + ", " +
                             format_num(out.achievable_max_ohm, 2) + "] ohm within model bounds";
        return out;
    }

    double lo = w_lo;
    double hi = w_hi;
    ImpedanceSolveResult best = r_lo;
    for (int iter = 0; iter < 80; ++iter) {
        const double mid = 0.5 * (lo + hi);
        best = solve_impedance(geom, mid);
        if (!best.ok) break;
        if (best.z0_ohm > target_z0_ohm) {
            lo = mid;
        } else {
            hi = mid;
        }
        if (std::abs(best.z0_ohm - target_z0_ohm) < 1e-6) break;
    }
    out.ok = best.ok;
    out.solved_width_um = best.width_um;
    out.achieved_ohm = best.z0_ohm;
    out.error_ohm = best.z0_ohm - target_z0_ohm;
    out.epsilon_eff = best.epsilon_eff;
    out.delay_ps_per_mm = best.delay_ps_per_mm;
    return out;
}

ImpedanceInverseResult solve_width_for_zdiff(const ImpedanceLayerGeometry& geom,
                                             double target_zdiff_ohm,
                                             std::optional<double> diff_gap_um,
                                             std::optional<double> gap_to_width_ratio) {
    ImpedanceInverseResult out;
    out.topology = geom.topology;
    out.target_ohm = target_zdiff_ohm;
    out.is_differential = true;
    out.bounds = bounds_for(geom.topology, true);

    if (!std::isfinite(target_zdiff_ohm) || target_zdiff_ohm <= 0.0) {
        out.refusal_reason = "target Zdiff must be positive";
        return out;
    }
    const double href = reference_height_for_bounds(geom);
    if (!std::isfinite(href) || href <= 0.0) {
        out.refusal_reason = "invalid dielectric reference height in stackup geometry";
        return out;
    }

    const bool fixed_gap = diff_gap_um.has_value();
    if (!fixed_gap && gap_to_width_ratio.has_value() &&
        (!std::isfinite(*gap_to_width_ratio) || *gap_to_width_ratio <= 0.0)) {
        out.missing_fields.push_back("gap_to_width_ratio");
        out.refusal_reason = "gap_to_width_ratio must be positive and finite when specified";
        return out;
    }
    const double ratio = (!fixed_gap && gap_to_width_ratio.has_value()) ? *gap_to_width_ratio : 1.0;

    double w_lo = out.bounds.min_w_over_h * href * 1.0001;
    double w_hi = out.bounds.max_w_over_h * href * 0.9999;
    if (!fixed_gap) {
        const double s_min = std::max(out.bounds.min_s_over_h * href, 2.01 * geom.copper_thickness_um);
        const double s_max = out.bounds.max_s_over_h * href;
        w_lo = std::max(w_lo, (s_min / ratio) * 1.0001);
        w_hi = std::min(w_hi, (s_max / ratio) * 0.9999);
        if (w_lo >= w_hi) {
            out.refusal_reason = "no valid (width, gap) interval satisfies coupled model bounds";
            return out;
        }
    }

    auto gap_at = [&](double w) -> double { return fixed_gap ? *diff_gap_um : (ratio * w); };

    const ImpedanceSolveResult r_lo = solve_impedance(geom, w_lo, gap_at(w_lo));
    const ImpedanceSolveResult r_hi = solve_impedance(geom, w_hi, gap_at(w_hi));
    if (!r_lo.ok || !r_lo.z_diff_ohm) {
        out.refusal_reason = r_lo.refusal_reason;
        out.missing_fields = r_lo.missing_fields;
        return out;
    }
    if (!r_hi.ok || !r_hi.z_diff_ohm) {
        out.refusal_reason = r_hi.refusal_reason;
        out.missing_fields = r_hi.missing_fields;
        return out;
    }

    out.equation_id = r_lo.equation_id;
    out.achievable_min_ohm = *r_hi.z_diff_ohm;
    out.achievable_max_ohm = *r_lo.z_diff_ohm;
    if (target_zdiff_ohm < out.achievable_min_ohm || target_zdiff_ohm > out.achievable_max_ohm) {
        out.refusal_reason = "target Zdiff (" + format_num(target_zdiff_ohm, 2) +
                             " ohm) is outside achievable range [" +
                             format_num(out.achievable_min_ohm, 2) + ", " +
                             format_num(out.achievable_max_ohm, 2) + "] ohm within model bounds";
        return out;
    }

    double lo = w_lo;
    double hi = w_hi;
    ImpedanceSolveResult best = r_lo;
    for (int iter = 0; iter < 80; ++iter) {
        const double mid = 0.5 * (lo + hi);
        best = solve_impedance(geom, mid, gap_at(mid));
        if (!best.ok || !best.z_diff_ohm) break;
        if (*best.z_diff_ohm > target_zdiff_ohm) {
            lo = mid;
        } else {
            hi = mid;
        }
        if (std::abs(*best.z_diff_ohm - target_zdiff_ohm) < 1e-6) break;
    }
    out.ok = best.ok && best.z_diff_ohm.has_value();
    out.solved_width_um = best.width_um;
    out.solved_gap_um = best.gap_um;
    out.achieved_ohm = best.z_diff_ohm.value_or(0.0);
    out.error_ohm = out.achieved_ohm - target_zdiff_ohm;
    out.epsilon_eff = best.epsilon_eff;
    out.delay_ps_per_mm = best.delay_ps_per_mm;
    return out;
}

std::vector<StackupLayerImpedanceSummary> solve_stackup_impedances(
    const KiCadStackup& stackup,
    const StackupLayerImpedanceRequest& request) {
    std::vector<StackupLayerImpedanceSummary> results;
    if (!stackup.has_stackup || stackup.copper_layers.empty()) {
        StackupLayerImpedanceSummary s;
        s.layer = request.layer.empty() ? "*" : request.layer;
        s.stackup_ready = false;
        s.missing_fields.push_back("stackup");
        s.refusal_reason = "board stackup section is missing";
        results.push_back(std::move(s));
        return results;
    }

    std::vector<std::string> layers;
    if (!request.layer.empty()) {
        layers.push_back(request.layer);
    } else {
        for (const auto& cu : stackup.copper_layers) {
            layers.push_back(cu.canonical_name);
        }
    }

    for (const auto& layer : layers) {
        StackupLayerImpedanceSummary s;
        s.layer = layer;
        ImpedanceLayerGeometry geom;
        const bool is_outer = (stackup.adjacent_copper_layers(layer).first.empty() !=
                               stackup.adjacent_copper_layers(layer).second.empty());
        const bool invalid_cpw = request.coplanar_gap_um.has_value() &&
                                 (!std::isfinite(*request.coplanar_gap_um) || *request.coplanar_gap_um <= 0.0);
        const std::optional<double> cpw = (is_outer || invalid_cpw) ? request.coplanar_gap_um : std::nullopt;
        s.stackup_ready = extract_layer_impedance_geometry(stackup, layer, geom, s.missing_fields,
                                                           s.refusal_reason, cpw,
                                                           request.model_solder_mask);
        s.topology = geom.topology;
        if (s.stackup_ready) {
            if (request.target_z0_ohm) {
                s.single_ended = solve_width_for_z0(geom, *request.target_z0_ohm);
            }
            if (request.target_zdiff_ohm) {
                s.differential = solve_width_for_zdiff(geom, *request.target_zdiff_ohm,
                                                       request.diff_gap_um,
                                                       request.diff_gap_to_width_ratio);
            }
        }
        results.push_back(std::move(s));
    }
    return results;
}

// ---------------------------------------------------------------------------
// 2. Whole-Board Signal-Integrity Audit
// ---------------------------------------------------------------------------

namespace {

struct Dsu {
    std::vector<int> parent;
    explicit Dsu(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }
    bool unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a == b) return false;
        if (a > b) std::swap(a, b);
        parent[static_cast<std::size_t>(b)] = a;
        return true;
    }
};

bool is_common_reference_net_name(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    if (low.empty()) return false;
    return low == "gnd" || low == "agnd" || low == "dgnd" || low == "pgnd" || low == "vss" ||
           low == "0v" || low.find("gnd") != std::string::npos ||
           low.find("vss") != std::string::npos || low.rfind("vcc", 0) == 0 ||
           low.rfind("vdd", 0) == 0 || low.rfind("+3", 0) == 0 || low.rfind("+5", 0) == 0 ||
           low.rfind("+1", 0) == 0 || low.rfind("+2", 0) == 0;
}

std::set<std::string> detect_reference_nets(const KiCadPcb& pcb, const SiAuditOptions& options) {
    std::set<std::string> refs(options.reference_nets.begin(), options.reference_nets.end());
    if (!refs.empty()) return refs;

    std::set<std::string> power_layers;
    for (const auto& l : pcb.layers) {
        if (l.kind == KiCadLayerKind::Power) power_layers.insert(l.canonical_name);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        bool on_power = false;
        for (const auto& l : z.layers) {
            if (power_layers.count(l)) on_power = true;
        }
        if (on_power || is_common_reference_net_name(z.net_name)) {
            refs.insert(z.net_name);
        }
    }
    for (const auto& n : pcb.nets) {
        if (is_common_reference_net_name(n.name)) refs.insert(n.name);
    }
    return refs;
}

std::vector<std::string> adjacent_layers_for_signal(const KiCadPcb& pcb, std::string_view sig_layer) {
    std::pair<std::string, std::string> adj;
    if (pcb.stackup.has_stackup && !pcb.stackup.copper_layers.empty()) {
        adj = pcb.stackup.adjacent_copper_layers(sig_layer);
    }
    if (adj.first.empty() && adj.second.empty()) {
        const auto cu = pcb.copper_layer_names();
        for (std::size_t i = 0; i < cu.size(); ++i) {
            if (cu[i] == sig_layer) {
                if (i > 0) adj.first = cu[i - 1];
                if (i + 1 < cu.size()) adj.second = cu[i + 1];
                break;
            }
        }
    }
    std::vector<std::string> out;
    if (!adj.first.empty()) out.push_back(adj.first);
    if (!adj.second.empty()) out.push_back(adj.second);
    return out;
}

// Exact parameter t in (0, 1) where segment (a, b) crosses segment (c, d).
bool segment_crossing_t(Vec2 a, Vec2 b, Vec2 c, Vec2 d, double& t_out) {
    const Vec2 r = b - a;
    const Vec2 s = d - c;
    const double denom = cross(r, s);
    if (std::abs(denom) < 1e-12) return false;
    const Vec2 qp = c - a;
    const double t = cross(qp, s) / denom;
    const double u = cross(qp, r) / denom;
    if (t > 1e-7 && t < 1.0 - 1e-7 && u >= -1e-7 && u <= 1.0 + 1e-7) {
        t_out = t;
        return true;
    }
    return false;
}

bool point_in_filled_poly(Vec2 p, const KiCadFilledPolygon& poly) {
    if (poly.pts_um.size() < 3) return false;
    if (!poly.bbox_um.empty() && !poly.bbox_um.inflated(1.0).contains(p)) return false;
    return point_in_polygon(p, poly.pts_um);
}

Vec2 parse_xy_mm(const KiCadSExpr* node) {
    if (!node || node->size() < 3) return {0.0, 0.0};
    return {node->number_at(1) * 1000.0, node->number_at(2) * 1000.0};
}

// Adaptive chord subdivision with bounded sagitta error (<= max_sagitta_um).
// Returns polyline vertices [p0, ..., p1] and actual max sagitta error in out_sagitta_um.
std::vector<Vec2> sample_arc_points(Vec2 p0, Vec2 pm, Vec2 p1, double max_sagitta_um, double& out_sagitta_um) {
    out_sagitta_um = 0.0;
    const double d = 2.0 * (p0.x * (pm.y - p1.y) + pm.x * (p1.y - p0.y) + p1.x * (p0.y - pm.y));
    if (std::abs(d) < 1e-6) return {p0, p1};
    const double p0_sq = p0.x * p0.x + p0.y * p0.y;
    const double pm_sq = pm.x * pm.x + pm.y * pm.y;
    const double p1_sq = p1.x * p1.x + p1.y * p1.y;
    const Vec2 center{
        (p0_sq * (pm.y - p1.y) + pm_sq * (p1.y - p0.y) + p1_sq * (p0.y - pm.y)) / d,
        (p0_sq * (p1.x - pm.x) + pm_sq * (p0.x - p1.x) + p1_sq * (pm.x - p0.x)) / d,
    };
    const double rad = norm(p0 - center);
    if (!std::isfinite(rad) || rad <= kEpsUm || rad > 1e7) return {p0, p1};

    auto norm_pos_angle = [](double a) {
        double r = std::fmod(a, 2.0 * kPi);
        if (r < 0.0) r += 2.0 * kPi;
        return r;
    };
    const double a0 = std::atan2(p0.y - center.y, p0.x - center.x);
    const double am = std::atan2(pm.y - center.y, pm.x - center.x);
    const double a1 = std::atan2(p1.y - center.y, p1.x - center.x);
    const double dm_ccw = norm_pos_angle(am - a0);
    const double d1_ccw = norm_pos_angle(a1 - a0);
    const double sweep = (dm_ccw <= d1_ccw) ? d1_ccw : -(2.0 * kPi - d1_ccw);
    const double abs_sweep = std::abs(sweep);
    if (abs_sweep <= 1e-9) return {p0, p1};

    const double cos_half = std::clamp(1.0 - max_sagitta_um / rad, -1.0, 1.0);
    const double max_step = std::max(1e-3, 2.0 * std::acos(cos_half));
    const int n_steps = std::clamp(static_cast<int>(std::ceil(abs_sweep / max_step)), 2, 128);
    const double step = sweep / static_cast<double>(n_steps);
    out_sagitta_um = rad * (1.0 - std::cos(0.5 * std::abs(step)));

    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(n_steps) + 1);
    pts.push_back(p0);
    for (int i = 1; i <= n_steps; ++i) {
        pts.push_back((i == n_steps)
                          ? p1
                          : Vec2{center.x + rad * std::cos(a0 + step * static_cast<double>(i)),
                                 center.y + rad * std::sin(a0 + step * static_cast<double>(i))});
    }
    return pts;
}

}  // namespace

std::vector<KiCadSegment> extract_routed_copper_arc_segments(const KiCadPcb& pcb, bool enclose_copper) {
    std::vector<KiCadSegment> out;
    for (const auto& arc : pcb.arcs) {
        const auto chords = arc.chords(enclose_copper);
        out.insert(out.end(), chords.begin(), chords.end());
    }
    return out;
}

namespace {

struct AuditedNetSpec {
    std::string net_name;
    bool has_impedance_target = false;
    bool is_differential = false;
    std::string mate_net;
    double target_ohm = 50.0;
    double tolerance_ohm = 5.0;
    std::optional<double> coplanar_gap_um;
};

// Parse capacitance in Farads for a stitching capacitor value string (plan item 308).
// Reuses parse_passive_value() and also normalizes decimal commas ("4,7uF") and a space
// before the capacitance unit ("100 pF", "100 nF 16V"). Returns nullopt when absent or invalid.
std::optional<double> parse_stitching_capacitance_f(std::string_view value_text,
                                                    std::string_view ref_hint) {
    std::size_t b = 0;
    while (b < value_text.size() && std::isspace(static_cast<unsigned char>(value_text[b]))) ++b;
    std::size_t e = value_text.size();
    while (e > b && std::isspace(static_cast<unsigned char>(value_text[e - 1]))) --e;
    if (b >= e) return std::nullopt;
    std::string norm(value_text.substr(b, e - b));

    std::size_t num_end = 0;
    while (num_end < norm.size() && std::isdigit(static_cast<unsigned char>(norm[num_end]))) ++num_end;
    if (num_end > 0 && num_end + 1 < norm.size() && norm[num_end] == ',' &&
        std::isdigit(static_cast<unsigned char>(norm[num_end + 1]))) {
        norm[num_end] = '.';
        ++num_end;
        while (num_end < norm.size() && std::isdigit(static_cast<unsigned char>(norm[num_end]))) ++num_end;
    } else if (num_end > 0 && num_end < norm.size() && norm[num_end] == '.') {
        ++num_end;
        while (num_end < norm.size() && std::isdigit(static_cast<unsigned char>(norm[num_end]))) ++num_end;
    }

    if (num_end > 0 && num_end < norm.size() &&
        (norm[num_end] == ' ' || norm[num_end] == '\t')) {
        std::size_t ustart = num_end;
        while (ustart < norm.size() && (norm[ustart] == ' ' || norm[ustart] == '\t')) ++ustart;
        if (ustart < norm.size()) {
            std::size_t uend = ustart;
            const unsigned char c0 = static_cast<unsigned char>(norm[ustart]);
            bool valid_unit = false;
            if ((c0 == 0xC2u && ustart + 1 < norm.size() && static_cast<unsigned char>(norm[ustart + 1]) == 0xB5u) ||
                (c0 == 0xCEu && ustart + 1 < norm.size() && static_cast<unsigned char>(norm[ustart + 1]) == 0xBCu)) {
                uend = ustart + 2;
                if (uend < norm.size() && (norm[uend] == 'f' || norm[uend] == 'F')) ++uend;
                valid_unit = true;
            } else {
                const char lc = static_cast<char>(std::tolower(c0));
                if (lc == 'p' || lc == 'n' || lc == 'u') {
                    uend = ustart + 1;
                    if (uend < norm.size() && (norm[uend] == 'f' || norm[uend] == 'F')) ++uend;
                    valid_unit = true;
                } else if (lc == 'm' && ustart + 1 < norm.size() &&
                           (norm[ustart + 1] == 'f' || norm[ustart + 1] == 'F')) {
                    uend = ustart + 2;
                    valid_unit = true;
                } else if (lc == 'f') {
                    uend = ustart + 1;
                    valid_unit = true;
                }
            }
            if (valid_unit) {
                const bool at_delim =
                    (uend == norm.size()) ||
                    norm[uend] == ' ' || norm[uend] == '\t' || norm[uend] == ',' || norm[uend] == ';' ||
                    (norm[uend] == '/' && uend + 1 < norm.size() &&
                     std::isdigit(static_cast<unsigned char>(norm[uend + 1])));
                if (at_delim) {
                    norm.erase(num_end, ustart - num_end);
                }
            }
        }
    }

    const auto parsed = parse_passive_value(norm, ref_hint);
    if (!parsed || parsed->role != PartRole::Capacitor || !parsed->capacitance_f) return std::nullopt;
    const double c = *parsed->capacitance_f;
    if (!std::isfinite(c) || c <= 0.0) return std::nullopt;
    return c;
}

}  // namespace

SiAuditReport audit_board_signal_integrity(const KiCadPcb& pcb,
                                           const KiCadDesignRules* rules,
                                           const SiAuditOptions& options) {
    SiAuditReport report;
    if (options.routed) report.routed = screen_routed_si(pcb, *options.routed);
    const std::set<std::string> ref_nets = detect_reference_nets(pcb, options);

    // 1. Collect audited nets deterministically (map keyed by net_name).
    std::map<std::string, AuditedNetSpec> audited;

    if (options.auto_discover_diff_pairs) {
        std::vector<DiffPairIntent> pairs = read_pair_intents_from_pcb(pcb);
        std::set<std::string> seen_nets;
        for (const auto& p : pairs) {
            seen_nets.insert(p.net_p);
            seen_nets.insert(p.net_n);
        }
        for (const auto& d : discover_diff_pairs_by_name(pcb)) {
            if (!seen_nets.count(d.net_p) && !seen_nets.count(d.net_n)) {
                pairs.push_back(d);
            }
        }
        for (const auto& p : pairs) {
            const std::string low_name = to_lower_ascii(p.name);
            double default_z = options.default_diff_target_ohm;
            if (low_name.find("usb") != std::string::npos) default_z = 90.0;
            const double z_target = p.budgets.diff_impedance_ohm.value_or(default_z);
            const double z_tol = p.budgets.diff_impedance_tolerance_ohm.value_or(options.default_diff_tolerance_ohm);
            audited[p.net_p] = {p.net_p, true, true, p.net_n, z_target, z_tol, std::nullopt};
            audited[p.net_n] = {p.net_n, true, true, p.net_p, z_target, z_tol, std::nullopt};
        }
    }

    // Apply explicit SI targets (net pattern or net-class pattern).
    for (const auto& tgt : options.targets) {
        for (const auto& net : pcb.nets) {
            if (net.name.empty()) continue;
            bool match = false;
            if (!tgt.pattern.empty() && glob_match(tgt.pattern, net.name)) match = true;
            if (!match && !tgt.net_class_pattern.empty() && rules) {
                for (const auto& cls : rules->net_classes_for_net(net.name)) {
                    if (class_matches(tgt.net_class_pattern, cls)) {
                        match = true;
                        break;
                    }
                }
            }
            if (match) {
                auto existing = audited.find(net.name);
                AuditedNetSpec spec;
                spec.net_name = net.name;
                spec.has_impedance_target = true;
                spec.is_differential = tgt.is_differential;
                spec.mate_net = tgt.mate_net;
                if (spec.is_differential && spec.mate_net.empty() && existing != audited.end()) {
                    spec.mate_net = existing->second.mate_net;
                }
                spec.target_ohm = tgt.target_ohm;
                spec.tolerance_ohm = tgt.tolerance_ohm;
                spec.coplanar_gap_um = tgt.coplanar_gap_um;
                audited[net.name] = std::move(spec);
            }
        }
    }

    // Extract top-level routed copper `(arc ...)` tracks into chord segments so read-only SI audits
    // inspect curved traces for impedance, reference continuity, and via transitions.
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);

    // A via can connect two pads without any track. Include those nets in the
    // advisory without adding them to the existing via-only score.
    std::set<std::string> advisory_only;
    if (options.audit_all_signal_nets_for_ref_and_return) {
        auto register_signal_net = [&](const std::string& net_name) {
            if (net_name.empty() || ref_nets.count(net_name)) return;
            if (!audited.count(net_name)) {
                AuditedNetSpec spec;
                spec.net_name = net_name;
                audited[net_name] = std::move(spec);
            }
        };
        for (const auto& seg : pcb.segments) register_signal_net(seg.net_name);
        for (const auto& arc : pcb.arcs) register_signal_net(arc.net_name);
        for (const auto& via : pcb.vias) {
            if (audited.count(via.net_name)) continue;
            register_signal_net(via.net_name);
            if (audited.count(via.net_name)) advisory_only.insert(via.net_name);
        }
    }

    // Index filled polygons per layer (non-keepout zones belonging to detected/explicit reference nets).
    std::map<std::string, std::vector<const KiCadFilledPolygon*>> ref_polys_by_layer;
    std::map<std::string, std::vector<const KiCadFilledPolygon*>> all_polys_by_layer;
    for (const auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        for (const auto& fp : z.filled_polygons) {
            all_polys_by_layer[fp.layer].push_back(&fp);
            if (ref_nets.count(fp.net_name)) {
                ref_polys_by_layer[fp.layer].push_back(&fp);
            }
        }
    }

    // Per-layer spatial grid index over reference-plane polygon edges and bounding boxes so
    // segment crossing & containment queries stay O(local edges) instead of O(whole-board pour).
    struct RefPolySpatialIndex {
        struct IndexedEdge {
            Vec2 a;
            Vec2 b;
            Box bbox;
        };
        Box bounds;
        double cell_um = 2000.0;
        int nx = 1;
        int ny = 1;
        std::vector<const KiCadFilledPolygon*> polys;
        std::vector<IndexedEdge> edges;
        std::vector<std::vector<std::size_t>> edge_cells;
        std::vector<std::vector<std::size_t>> poly_cells;
        mutable std::vector<int> edge_stamp;
        mutable int cur_stamp = 0;

        static RefPolySpatialIndex build(const std::vector<const KiCadFilledPolygon*>& layer_polys) {
            RefPolySpatialIndex idx;
            idx.polys = layer_polys;
            for (const KiCadFilledPolygon* poly : layer_polys) {
                if (poly->pts_um.size() < 3) continue;
                if (!poly->bbox_um.empty()) {
                    idx.bounds.add(poly->bbox_um);
                } else {
                    for (const Vec2& pt : poly->pts_um) idx.bounds.add(pt);
                }
            }
            if (idx.bounds.empty()) return idx;
            const double span_x = std::max(1.0, idx.bounds.x1 - idx.bounds.x0);
            const double span_y = std::max(1.0, idx.bounds.y1 - idx.bounds.y0);
            idx.cell_um = std::clamp(std::max(span_x, span_y) / 32.0, 500.0, 10000.0);
            idx.nx = std::clamp(static_cast<int>(std::ceil(span_x / idx.cell_um)) + 1, 1, 64);
            idx.ny = std::clamp(static_cast<int>(std::ceil(span_y / idx.cell_um)) + 1, 1, 64);
            const std::size_t ncells = static_cast<std::size_t>(idx.nx) * static_cast<std::size_t>(idx.ny);
            idx.edge_cells.resize(ncells);
            idx.poly_cells.resize(ncells);

            auto clamp_x = [&](double x) {
                return std::clamp(static_cast<int>(std::floor((x - idx.bounds.x0) / idx.cell_um)), 0, idx.nx - 1);
            };
            auto clamp_y = [&](double y) {
                return std::clamp(static_cast<int>(std::floor((y - idx.bounds.y0) / idx.cell_um)), 0, idx.ny - 1);
            };

            for (std::size_t pi = 0; pi < layer_polys.size(); ++pi) {
                const KiCadFilledPolygon* poly = layer_polys[pi];
                const std::size_t npts = poly->pts_um.size();
                if (npts < 3) continue;
                Box pb = poly->bbox_um;
                if (pb.empty()) {
                    for (const Vec2& pt : poly->pts_um) pb.add(pt);
                }
                const int px0 = clamp_x(pb.x0 - 1.0);
                const int px1 = clamp_x(pb.x1 + 1.0);
                const int py0 = clamp_y(pb.y0 - 1.0);
                const int py1 = clamp_y(pb.y1 + 1.0);
                for (int gy = py0; gy <= py1; ++gy) {
                    for (int gx = px0; gx <= px1; ++gx) {
                        idx.poly_cells[static_cast<std::size_t>(gy * idx.nx + gx)].push_back(pi);
                    }
                }
                for (std::size_t i = 0; i < npts; ++i) {
                    const Vec2 a = poly->pts_um[i];
                    const Vec2 b = poly->pts_um[(i + 1) % npts];
                    Box eb;
                    eb.add(a);
                    eb.add(b);
                    const std::size_t ei = idx.edges.size();
                    idx.edges.push_back({a, b, eb});
                    const int ex0 = clamp_x(eb.x0 - 1.0);
                    const int ex1 = clamp_x(eb.x1 + 1.0);
                    const int ey0 = clamp_y(eb.y0 - 1.0);
                    const int ey1 = clamp_y(eb.y1 + 1.0);
                    for (int gy = ey0; gy <= ey1; ++gy) {
                        for (int gx = ex0; gx <= ex1; ++gx) {
                            idx.edge_cells[static_cast<std::size_t>(gy * idx.nx + gx)].push_back(ei);
                        }
                    }
                }
            }
            idx.edge_stamp.assign(idx.edges.size(), 0);
            return idx;
        }

        void collect_crossing_cuts(Vec2 a, Vec2 b, std::vector<double>& cuts) const {
            if (edges.empty() || bounds.empty()) return;
            Box sb;
            sb.add(a);
            sb.add(b);
            if (sb.x1 < bounds.x0 - 1.0 || sb.x0 > bounds.x1 + 1.0 ||
                sb.y1 < bounds.y0 - 1.0 || sb.y0 > bounds.y1 + 1.0) {
                return;
            }
            const int x0 = std::clamp(static_cast<int>(std::floor((sb.x0 - 1.0 - bounds.x0) / cell_um)), 0, nx - 1);
            const int x1 = std::clamp(static_cast<int>(std::floor((sb.x1 + 1.0 - bounds.x0) / cell_um)), 0, nx - 1);
            const int y0 = std::clamp(static_cast<int>(std::floor((sb.y0 - 1.0 - bounds.y0) / cell_um)), 0, ny - 1);
            const int y1 = std::clamp(static_cast<int>(std::floor((sb.y1 + 1.0 - bounds.y0) / cell_um)), 0, ny - 1);
            ++cur_stamp;
            for (int gy = y0; gy <= y1; ++gy) {
                for (int gx = x0; gx <= x1; ++gx) {
                    for (std::size_t ei : edge_cells[static_cast<std::size_t>(gy * nx + gx)]) {
                        if (edge_stamp[ei] == cur_stamp) continue;
                        edge_stamp[ei] = cur_stamp;
                        const auto& e = edges[ei];
                        if (sb.x1 < e.bbox.x0 - 1.0 || sb.x0 > e.bbox.x1 + 1.0 ||
                            sb.y1 < e.bbox.y0 - 1.0 || sb.y0 > e.bbox.y1 + 1.0) {
                            continue;
                        }
                        double t = 0.0;
                        if (segment_crossing_t(a, b, e.a, e.b, t)) cuts.push_back(t);
                    }
                }
            }
        }

        std::string find_covering_net(Vec2 pt) const {
            if (polys.empty() || bounds.empty() || !bounds.inflated(1.0).contains(pt)) return {};
            const int gx = std::clamp(static_cast<int>(std::floor((pt.x - bounds.x0) / cell_um)), 0, nx - 1);
            const int gy = std::clamp(static_cast<int>(std::floor((pt.y - bounds.y0) / cell_um)), 0, ny - 1);
            for (std::size_t pi : poly_cells[static_cast<std::size_t>(gy * nx + gx)]) {
                if (point_in_filled_poly(pt, *polys[pi])) return polys[pi]->net_name;
            }
            return {};
        }
    };
    std::map<std::string, RefPolySpatialIndex> ref_spatial_by_layer;
    for (const auto& [layer, layer_polys] : ref_polys_by_layer) {
        ref_spatial_by_layer.emplace(layer, RefPolySpatialIndex::build(layer_polys));
    }

    // Index segments (straight + arc chords for impedance/split scans), straight segments only,
    // exact copper arcs, and pads per net.
    std::map<std::string, std::vector<const KiCadSegment*>> segs_by_net;
    std::map<std::string, std::vector<const KiCadSegment*>> straight_segs_by_net;
    std::map<std::string, std::vector<const KiCadArc*>> arcs_by_net;
    for (const auto& seg : pcb.segments) {
        if (!seg.net_name.empty()) {
            segs_by_net[seg.net_name].push_back(&seg);
            straight_segs_by_net[seg.net_name].push_back(&seg);
        }
    }
    for (const auto& seg : arc_segs) {
        if (!seg.net_name.empty()) segs_by_net[seg.net_name].push_back(&seg);
    }
    for (const auto& arc : pcb.arcs) {
        if (!arc.net_name.empty()) arcs_by_net[arc.net_name].push_back(&arc);
    }
    std::map<std::string, std::vector<const KiCadPad*>> pads_by_net;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (!p.net_name.empty() && p.pad_type != "np_thru_hole") {
                pads_by_net[p.net_name].push_back(&p);
            }
        }
    }

    std::map<std::string, std::string> mates;
    for (const auto& [name, spec] : audited) {
        if (spec.is_differential && !spec.mate_net.empty() && !options.skip_reference_plane_nets.count(name))
            mates.emplace(name, spec.mate_net);
    }
    report.pad_cutouts = audit_pad_cutouts(pcb, mates, segs_by_net, ref_nets);

    // Collect reference-net return vias and through-hole return pins (using exact pad copper shapes
    // and tracking self_pad to avoid self-hits).
    struct ReturnAnchor {
        Vec2 pos_um;
        Shape copper_shape;
        std::string net_name;
        std::vector<std::string> span_layers;
        const KiCadPad* self_pad = nullptr;
        bool spans(std::string_view l) const {
            return std::find(span_layers.begin(), span_layers.end(), l) != span_layers.end();
        }
    };
    std::vector<ReturnAnchor> return_anchors;
    for (const auto& v : pcb.vias) {
        if (ref_nets.count(v.net_name)) {
            return_anchors.push_back(
                {v.position_um, Shape::circle(v.position_um, 0.5 * v.size_um), v.net_name, v.span_layers, nullptr});
        }
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.pad_type == "thru_hole" && ref_nets.count(p.net_name) && !p.copper_layers.empty()) {
                return_anchors.push_back(
                    {p.position_um, p.copper_shape_world(), p.net_name, p.copper_layers, &p});
            }
        }
    }

    // Group electrically connected same-net return barrels across shared intermediate layers
    // (e.g. stacked blind/buried return vias F.Cu-In2.Cu + In2.Cu-B.Cu stitching In1.Cu and In4.Cu).
    struct ReturnAnchorGroup {
        std::string net_name;
        std::vector<std::size_t> anchor_indices;
        std::vector<std::string> span_layers;
        bool spans(std::string_view l) const {
            return std::find(span_layers.begin(), span_layers.end(), l) != span_layers.end();
        }
    };
    std::vector<ReturnAnchorGroup> return_groups;
    if (!return_anchors.empty()) {
        Dsu ra_dsu(return_anchors.size());
        for (std::size_t a = 0; a < return_anchors.size(); ++a) {
            for (std::size_t b = a + 1; b < return_anchors.size(); ++b) {
                if (return_anchors[a].net_name != return_anchors[b].net_name) continue;
                bool shared_layer = false;
                for (const auto& l : return_anchors[a].span_layers) {
                    if (return_anchors[b].spans(l)) {
                        shared_layer = true;
                        break;
                    }
                }
                if (!shared_layer) continue;
                if (dist_shape_shape(return_anchors[a].copper_shape, return_anchors[b].copper_shape) <= 2.0) {
                    ra_dsu.unite(static_cast<int>(a), static_cast<int>(b));
                }
            }
        }
        std::map<int, std::vector<std::size_t>> grouped;
        for (std::size_t i = 0; i < return_anchors.size(); ++i) {
            grouped[ra_dsu.find(static_cast<int>(i))].push_back(i);
        }
        return_groups.reserve(grouped.size());
        for (auto& [root_id, members] : grouped) {
            (void)root_id;
            ReturnAnchorGroup rg;
            rg.net_name = return_anchors[members.front()].net_name;
            rg.anchor_indices = std::move(members);
            for (std::size_t idx : rg.anchor_indices) {
                for (const auto& l : return_anchors[idx].span_layers) {
                    push_unique(rg.span_layers, l);
                }
            }
            return_groups.push_back(std::move(rg));
        }
    }

    // Per-(ref_layer, ref_net) connected copper island graph so return anchors must stitch the exact
    // reference-plane island under the signal transition (not a disconnected island or their own pad).
    // Uses exact arc and circle/shape geometry for contact between pours, tracks, arcs, and pads.
    struct RefLayerNetGraph {
        std::vector<const KiCadFilledPolygon*> polys;
        std::vector<Shape> poly_shapes;
        std::vector<Box> poly_bboxes;
        std::vector<const KiCadSegment*> segs;
        std::vector<const KiCadArc*> arcs;
        std::vector<const KiCadPad*> pads;
        std::vector<Shape> pad_shapes;
        Dsu dsu{0};
        std::size_t off_seg = 0;
        std::size_t off_arc = 0;
        std::size_t off_pad = 0;

        int poly_comp(const KiCadFilledPolygon* poly) {
            for (std::size_t i = 0; i < polys.size(); ++i) {
                if (polys[i] == poly) return dsu.find(static_cast<int>(i));
            }
            return -1;
        }
    };
    std::map<std::pair<std::string, std::string>, RefLayerNetGraph> ref_graphs;
    auto get_ref_graph = [&](const std::string& ref_layer, const std::string& ref_net) -> RefLayerNetGraph& {
        auto key = std::make_pair(ref_layer, ref_net);
        auto it = ref_graphs.find(key);
        if (it != ref_graphs.end()) return it->second;

        RefLayerNetGraph g;
        if (auto pit = ref_polys_by_layer.find(ref_layer); pit != ref_polys_by_layer.end()) {
            for (const KiCadFilledPolygon* poly : pit->second) {
                if (poly->net_name == ref_net && poly->pts_um.size() >= 3) {
                    g.polys.push_back(poly);
                    Shape sh = Shape::polygon(poly->pts_um);
                    g.poly_bboxes.push_back(sh.bbox());
                    g.poly_shapes.push_back(std::move(sh));
                }
            }
        }
        if (auto sit_r = straight_segs_by_net.find(ref_net); sit_r != straight_segs_by_net.end()) {
            for (const KiCadSegment* seg : sit_r->second) {
                if (seg->layer == ref_layer) g.segs.push_back(seg);
            }
        }
        if (auto ait_r = arcs_by_net.find(ref_net); ait_r != arcs_by_net.end()) {
            for (const KiCadArc* arc : ait_r->second) {
                if (arc->layer == ref_layer) g.arcs.push_back(arc);
            }
        }
        if (auto pad_r = pads_by_net.find(ref_net); pad_r != pads_by_net.end()) {
            for (const KiCadPad* p : pad_r->second) {
                if (p->on_layer(ref_layer)) {
                    g.pads.push_back(p);
                    g.pad_shapes.push_back(p->copper_shape_world());
                }
            }
        }
        const std::size_t np = g.polys.size();
        const std::size_t ns = g.segs.size();
        const std::size_t na = g.arcs.size();
        const std::size_t nd = g.pads.size();
        g.off_seg = np;
        g.off_arc = np + ns;
        g.off_pad = np + ns + na;
        g.dsu = Dsu(np + ns + na + nd);

        constexpr double kRefLinkTol = 2.0;
        for (std::size_t a = 0; a < np; ++a) {
            for (std::size_t b = a + 1; b < np; ++b) {
                if (g.poly_bboxes[a].x1 + kRefLinkTol < g.poly_bboxes[b].x0 ||
                    g.poly_bboxes[a].x0 - kRefLinkTol > g.poly_bboxes[b].x1 ||
                    g.poly_bboxes[a].y1 + kRefLinkTol < g.poly_bboxes[b].y0 ||
                    g.poly_bboxes[a].y0 - kRefLinkTol > g.poly_bboxes[b].y1) {
                    continue;
                }
                if (dist_shape_shape(g.poly_shapes[a], g.poly_shapes[b]) <= kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(a), static_cast<int>(b));
                }
            }
        }
        for (std::size_t si = 0; si < ns; ++si) {
            const auto* s = g.segs[si];
            const double sr = 0.5 * s->width_um + kRefLinkTol;
            for (std::size_t pi = 0; pi < np; ++pi) {
                if (dist_segment_shape(s->start_um, s->end_um, g.poly_shapes[pi]) <= sr) {
                    g.dsu.unite(static_cast<int>(g.off_seg + si), static_cast<int>(pi));
                }
            }
            for (std::size_t sj = si + 1; sj < ns; ++sj) {
                const auto* o = g.segs[sj];
                if (dist_segment_segment(s->start_um, s->end_um, o->start_um, o->end_um) <=
                    0.5 * (s->width_um + o->width_um) + kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_seg + si), static_cast<int>(g.off_seg + sj));
                }
            }
        }
        std::vector<double> arc_crossings;
        for (std::size_t ai = 0; ai < na; ++ai) {
            const auto* arc = g.arcs[ai];
            const double ar = 0.5 * arc->width_um + kRefLinkTol;
            for (std::size_t pi = 0; pi < np; ++pi) {
                if (arc->distance_to_shape_um(g.poly_shapes[pi]) <= ar) {
                    g.dsu.unite(static_cast<int>(g.off_arc + ai), static_cast<int>(pi));
                }
            }
            for (std::size_t si = 0; si < ns; ++si) {
                const auto* s = g.segs[si];
                arc_crossings.clear();
                if (arc->edge_intersections(s->start_um, s->end_um, arc_crossings) <=
                    0.5 * (arc->width_um + s->width_um) + kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_arc + ai), static_cast<int>(g.off_seg + si));
                }
            }
            for (std::size_t aj = ai + 1; aj < na; ++aj) {
                const auto* other = g.arcs[aj];
                if (arc->arc_distance_um(*other) <=
                    0.5 * (arc->width_um + other->width_um) + kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_arc + ai), static_cast<int>(g.off_arc + aj));
                }
            }
        }
        for (std::size_t di = 0; di < nd; ++di) {
            for (std::size_t pi = 0; pi < np; ++pi) {
                if (dist_shape_shape(g.pad_shapes[di], g.poly_shapes[pi]) <= kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_pad + di), static_cast<int>(pi));
                }
            }
            for (std::size_t si = 0; si < ns; ++si) {
                const auto* s = g.segs[si];
                if (dist_segment_shape(s->start_um, s->end_um, g.pad_shapes[di]) <=
                    0.5 * s->width_um + kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_pad + di), static_cast<int>(g.off_seg + si));
                }
            }
            for (std::size_t ai = 0; ai < na; ++ai) {
                const auto* arc = g.arcs[ai];
                if (arc->distance_to_shape_um(g.pad_shapes[di]) <=
                    0.5 * arc->width_um + kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_pad + di), static_cast<int>(g.off_arc + ai));
                }
            }
            for (std::size_t dj = di + 1; dj < nd; ++dj) {
                if (dist_shape_shape(g.pad_shapes[di], g.pad_shapes[dj]) <= kRefLinkTol) {
                    g.dsu.unite(static_cast<int>(g.off_pad + di), static_cast<int>(g.off_pad + dj));
                }
            }
        }
        return ref_graphs.emplace(std::move(key), std::move(g)).first->second;
    };

    struct RefCopperHit {
        std::string net_name;
        int comp_id = -1;
        bool ambiguous = false;
    };

    auto resolve_ref_at = [&](const std::string& ref_layer, Vec2 pos, double via_size_um,
                              const std::vector<const KiCadSegment*>* sig_segs,
                              const std::vector<const KiCadArc*>* sig_arcs,
                              const std::string& sig_layer,
                              bool advisory) -> RefCopperHit {
        auto it = ref_polys_by_layer.find(ref_layer);
        if (it == ref_polys_by_layer.end() || it->second.empty()) return {};
        auto hit_for_poly = [&](const KiCadFilledPolygon* poly) -> RefCopperHit {
            auto& g = get_ref_graph(ref_layer, poly->net_name);
            return {poly->net_name, g.poly_comp(poly)};
        };
        // The legacy score uses the first hit. The advisory needs agreement
        // across all probes, including separate islands of the same net.
        RefCopperHit local;
        auto sample = [&](Vec2 point) {
            for (const auto* poly : it->second) {
                if (!point_in_filled_poly(point, *poly)) continue;
                const auto hit = hit_for_poly(poly);
                if (local.comp_id < 0) local = hit;
                if (!advisory) break;
                if (local.net_name != hit.net_name || local.comp_id != hit.comp_id)
                    local.ambiguous = true;
            }
        };
        sample(pos);
        if (!advisory && local.comp_id >= 0) return local;
        // 2. Probe slightly outside the signal via's antipad along departing signal segments and exact arcs.
        const double probe_dist = std::max(500.0, via_size_um + 250.0);
        if (sig_segs) {
            for (const KiCadSegment* seg : *sig_segs) {
                if (seg->layer != sig_layer) continue;
                const double slen = seg->length_um();
                if (slen <= kEpsUm) continue;
                if (dist_point_segment(pos, seg->start_um, seg->end_um) >
                    0.5 * (via_size_um + seg->width_um) + 5.0) {
                    continue;
                }
                if (advisory) {
                    // A segment can touch the barrel away from its centre. Start
                    // on the segment and follow both directions up to its ends.
                    const Vec2 unit = (seg->end_um - seg->start_um) * (1.0 / slen);
                    const double at = std::clamp(dot(pos - seg->start_um, unit), 0.0, slen);
                    if (at > kEpsUm)
                        sample(seg->start_um + unit * std::max(0.0, at - probe_dist));
                    if (slen - at > kEpsUm)
                        sample(seg->start_um + unit * std::min(slen, at + probe_dist));
                    continue;
                }
                const bool from_start = (norm(pos - seg->start_um) <= norm(pos - seg->end_um));
                const Vec2 away = from_start ? (seg->end_um - seg->start_um) : (seg->start_um - seg->end_um);
                const double step = std::min(slen, probe_dist);
                const Vec2 probe = pos + away * (step / slen);
                sample(probe);
                if (local.comp_id >= 0) return local;
            }
        }
        if (sig_arcs) {
            // Follow the exact circular arc centerline rather than chord tessellation points.
            for (const auto* arc : *sig_arcs) {
                if (arc->layer != sig_layer ||
                    arc->distance_um(pos) > 0.5 * (via_size_um + arc->width_um) + 5.0) continue;
                for (Vec2 point : arc->probe_points_um(pos, probe_dist)) {
                    sample(point);
                    if (!advisory && local.comp_id >= 0) return local;
                }
            }
        }
        if (advisory) return local;
        // 3. Nearest filled reference polygon within return-via neighborhood (handles antipads cleanly).
        const double search_limit = std::max(1000.0, options.return_via_max_distance_um);
        double best_d = search_limit;
        const KiCadFilledPolygon* best_poly = nullptr;
        for (const KiCadFilledPolygon* poly : it->second) {
            if (poly->pts_um.size() < 3) continue;
            const double d = dist_point_polyline_closed(pos, poly->pts_um);
            if (d < best_d) {
                best_d = d;
                best_poly = poly;
            }
        }
        return best_poly ? hit_for_poly(best_poly) : RefCopperHit{};
    };

    auto anchor_contacts_ref_component = [&](const ReturnAnchor& ra,
                                             const std::string& ref_layer,
                                             int required_comp_id) -> bool {
        if (!ra.spans(ref_layer)) return false;
        auto& g = get_ref_graph(ref_layer, ra.net_name);
        auto comp_ok = [&](int node_idx) -> bool {
            return (required_comp_id < 0) || (g.dsu.find(node_idx) == required_comp_id);
        };
        for (std::size_t pi = 0; pi < g.polys.size(); ++pi) {
            if (!comp_ok(static_cast<int>(pi))) continue;
            if (dist_shape_shape(ra.copper_shape, g.poly_shapes[pi]) <= 2.0) {
                return true;
            }
        }
        for (std::size_t si = 0; si < g.segs.size(); ++si) {
            if (!comp_ok(static_cast<int>(g.off_seg + si))) continue;
            const KiCadSegment* seg = g.segs[si];
            if (dist_segment_shape(seg->start_um, seg->end_um, ra.copper_shape) <=
                0.5 * seg->width_um + 2.0) {
                return true;
            }
        }
        for (std::size_t ai = 0; ai < g.arcs.size(); ++ai) {
            if (!comp_ok(static_cast<int>(g.off_arc + ai))) continue;
            const KiCadArc* arc = g.arcs[ai];
            if (arc->distance_to_shape_um(ra.copper_shape) <=
                0.5 * arc->width_um + 2.0) {
                return true;
            }
        }
        for (std::size_t di = 0; di < g.pads.size(); ++di) {
            if (g.pads[di] == ra.self_pad) continue;  // Never count a PTH pin's own pad!
            if (!comp_ok(static_cast<int>(g.off_pad + di))) continue;
            if (dist_shape_shape(ra.copper_shape, g.pad_shapes[di]) <= 2.0) {
                return true;
            }
        }
        return false;
    };

    auto nearest_via = [&](Vec2 group_pos, const std::string& from_ref, const std::string& to_ref,
                           const std::string& required_ref_net, const RefCopperHit& from_hit,
                           const RefCopperHit& to_hit) {
        std::optional<double> nearest_um;
        for (const auto& rg : return_groups) {
            if (!rg.spans(from_ref) || !rg.spans(to_ref)) continue;
            if (!required_ref_net.empty() && rg.net_name != required_ref_net) continue;
            double dist = std::numeric_limits<double>::infinity();
            for (std::size_t ai : rg.anchor_indices) {
                dist = std::min(dist, norm(return_anchors[ai].pos_um - group_pos));
            }
            // Pre-filter by distance before expensive polygon/track/pad copper contact scans.
            if (nearest_um && dist >= *nearest_um) continue;
            bool hits_from = false;
            bool hits_to = false;
            for (std::size_t ai : rg.anchor_indices) {
                if (!hits_from && anchor_contacts_ref_component(return_anchors[ai], from_ref, from_hit.comp_id)) {
                    hits_from = true;
                }
                if (!hits_to && anchor_contacts_ref_component(return_anchors[ai], to_ref, to_hit.comp_id)) {
                    hits_to = true;
                }
                if (hits_from && hits_to) break;
            }
            if (!hits_from || !hits_to) continue;
            nearest_um = dist;
        }
        return nearest_um;
    };

    // A capacitor pad must reach the actual reference island. Accept a direct
    // connection or copper on the pad layer to one group of connected barrels.
    auto pad_reaches = [&](const KiCadPad& pad, const std::string& layer, const RefCopperHit& hit) {
        if (pad.net_name != hit.net_name) return false;
        for (const auto& pl : pad.copper_layers) {
            auto& g = get_ref_graph(pl, pad.net_name);
            const auto it = std::find(g.pads.begin(), g.pads.end(), &pad);
            if (it == g.pads.end()) continue;
            const int id = g.dsu.find(static_cast<int>(g.off_pad + (it - g.pads.begin())));
            if (pl == layer && id == hit.comp_id) return true;
            for (const auto& rg : return_groups) {
                if (rg.net_name != pad.net_name || !rg.spans(pl) || !rg.spans(layer)) continue;
                bool on_pad = false, on_plane = false;
                for (auto ai : rg.anchor_indices) {
                    const auto& a = return_anchors[ai];
                    on_pad |= a.self_pad == &pad || anchor_contacts_ref_component(a, pl, id);
                    on_plane |= anchor_contacts_ref_component(a, layer, hit.comp_id);
                    if (on_pad && on_plane) return true;
                }
            }
        }
        return false;
    };

    auto find_capacitor = [&](ReferenceTransition& row, const RefCopperHit& from, const RefCopperHit& to) {
        struct CapCandidate {
            double dist_um = 0.0;
            std::string ref;
            std::optional<double> capacitance_f;
            std::optional<double> impedance_ohm;
        };
        auto better = [](const std::optional<CapCandidate>& cur, double d, const std::string& ref) {
            return !cur || std::tie(d, ref) < std::tie(cur->dist_um, cur->ref);
        };
        std::optional<CapCandidate> best_valid;
        std::optional<CapCandidate> best_unknown;
        std::optional<CapCandidate> best_rejected;

        const double freq_hz = options.return_cap_frequency_hz;
        const double max_z_ohm = options.return_cap_max_impedance_ohm;

        for (const auto& fp : pcb.footprints) {
            if (fp.dnp) continue;
            if (fp.pads.size() != 2 || fp.reference.size() < 2 || fp.reference.front() != 'C' ||
                fp.reference.find_first_not_of("0123456789", 1) != std::string::npos) continue;
            if (fp.top_level_index < pcb.root.size()) {
                const auto& node = pcb.root.items[fp.top_level_index];
                const auto* attr = node.find("attr");
                if (attr && std::any_of(attr->items.begin(), attr->items.end(),
                                       [](const auto& a) { return a.atom == "dnp"; })) continue;
                if (const auto* dnp = node.find("dnp"); dnp &&
                    (dnp->size() != 2 || dnp->items[1].atom != "no")) continue;
            }
            const auto& a = fp.pads[0];
            const auto& b = fp.pads[1];
            const auto& first = a.net_name == from.net_name ? a : b;
            const auto& second = a.net_name == from.net_name ? b : a;
            if (first.net_name != from.net_name || second.net_name != to.net_name) continue;
            const double d = norm((a.position_um + b.position_um) * 0.5 - row.via_pos_um);
            const auto cap_f = parse_stitching_capacitance_f(fp.value, fp.reference);
            std::optional<double> z_ohm;
            bool is_valid = false;
            if (cap_f) {
                z_ohm = 1.0 / (2.0 * kPi * freq_hz * (*cap_f));
                is_valid = std::isfinite(*z_ohm) && (*z_ohm <= max_z_ohm + 1e-9);
            }
            if (cap_f && is_valid) {
                if (!better(best_valid, d, fp.reference)) continue;
            } else if (!cap_f) {
                if (!better(best_unknown, d, fp.reference)) continue;
            } else {
                if (!better(best_rejected, d, fp.reference)) continue;
            }
            if (!pad_reaches(first, row.from_ref_layer, from) || !pad_reaches(second, row.to_ref_layer, to))
                continue;
            CapCandidate cand{d, fp.reference, cap_f, z_ohm};
            if (cap_f && is_valid) {
                best_valid = std::move(cand);
            } else if (!cap_f) {
                best_unknown = std::move(cand);
            } else {
                best_rejected = std::move(cand);
            }
        }

        if (best_valid && best_valid->dist_um <= row.max_allowed_um + kEpsUm) {
            row.nearest_return_um = best_valid->dist_um;
            row.capacitor_ref = best_valid->ref;
            row.capacitance_f = best_valid->capacitance_f;
            row.impedance_ohm = best_valid->impedance_ohm;
            row.status = CheckStatus::Pass;
            row.reason = "The return is within the distance and impedance limits.";
        } else if (best_unknown && (!best_valid || best_unknown->dist_um <= row.max_allowed_um + kEpsUm)) {
            row.capacitor_ref = best_unknown->ref;
            row.status = CheckStatus::Unavailable;
            row.reason = "The stitching capacitor has no parseable capacitance value.";
        } else if (best_valid) {
            row.nearest_return_um = best_valid->dist_um;
            row.capacitor_ref = best_valid->ref;
            row.capacitance_f = best_valid->capacitance_f;
            row.impedance_ohm = best_valid->impedance_ohm;
            row.status = CheckStatus::Fail;
            row.reason = "The nearest return exceeds the distance limit.";
        } else if (best_rejected) {
            row.capacitor_ref = best_rejected->ref;
            row.capacitance_f = best_rejected->capacitance_f;
            row.impedance_ohm = best_rejected->impedance_ohm;
            row.status = CheckStatus::Fail;
            row.reason = "The stitching capacitor reactance exceeds the impedance limit.";
        } else {
            row.status = CheckStatus::Fail;
            row.reason = "No stitching capacitor connects the reference nets.";
        }
    };

    // Cache layer geometry extraction for impedance checks (validating CPWG gap BEFORE cache lookup,
    // keying by exact optional<double>, and applying valid CPWG gap only on outer layers).
    struct CachedGeom {
        bool ready = false;
        ImpedanceLayerGeometry geom;
        std::string refusal;
    };
    const CachedGeom invalid_cpw_geom{
        false, ImpedanceLayerGeometry{}, "coplanar_gap_um must be positive and finite when specified"};
    std::map<std::pair<std::string, std::optional<double>>, CachedGeom> geom_cache;
    auto get_layer_geom = [&](const std::string& layer, std::optional<double> cpw) -> const CachedGeom& {
        if (cpw.has_value() && (!std::isfinite(*cpw) || *cpw <= 0.0)) {
            return invalid_cpw_geom;
        }
        std::optional<double> eff_cpw = cpw;
        if (eff_cpw.has_value() && pcb.stackup.has_stackup) {
            const auto adj = pcb.stackup.adjacent_copper_layers(layer);
            const bool is_outer = (adj.first.empty() != adj.second.empty());
            if (!is_outer) eff_cpw = std::nullopt;
        }
        auto key = std::make_pair(layer, eff_cpw);
        auto it = geom_cache.find(key);
        if (it != geom_cache.end()) return it->second;
        CachedGeom cg;
        std::vector<std::string> missing;
        cg.ready = extract_layer_impedance_geometry(pcb.stackup, layer, cg.geom, missing, cg.refusal,
                                                    eff_cpw, options.model_solder_mask);
        return geom_cache.emplace(std::move(key), std::move(cg)).first->second;
    };

    const double cos_diff_ang = std::cos(options.diff_angle_tolerance_deg * (kPi / 180.0));
    int impedance_evaluated_segs = 0;
    int impedance_unevaluated_segs = 0;
    int ref_plane_evaluated_segs = 0;
    int ref_plane_unevaluated_segs = 0;
    int return_via_unevaluated_transitions = 0;

    // Antipad clearance allowance around same-net signal vias/PTH barrels on reference planes.
    double antipad_clr_um = 250.0;
    if (rules && rules->board_rules.min_hole_clearance_um) {
        antipad_clr_um = std::max(antipad_clr_um, *rules->board_rules.min_hole_clearance_um);
    } else if (rules && rules->board_rules.min_clearance_um) {
        antipad_clr_um = std::max(antipad_clr_um, *rules->board_rules.min_clearance_um);
    }

    auto active_reference_layers_for = [&](const std::string& sig_layer) -> std::vector<std::string> {
        const auto adj = adjacent_layers_for_signal(pcb, sig_layer);
        std::vector<std::string> active;
        for (const auto& l : adj) {
            const auto* li = pcb.find_layer(l);
            const auto rpit = ref_polys_by_layer.find(l);
            const bool has_polys = (rpit != ref_polys_by_layer.end() && !rpit->second.empty());
            const bool is_power = (li && li->kind == KiCadLayerKind::Power);
            if (has_polys || is_power) active.push_back(l);
        }
        return active.empty() ? adj : active;
    };

    const auto copper = pcb.copper_layer_names();
    const bool known_stackup = pcb.stackup.has_stackup && !copper.empty() &&
        std::equal(copper.begin(), copper.end(), pcb.stackup.copper_layers.begin(),
                   pcb.stackup.copper_layers.end(), [](const auto& l, const auto& cu) {
                       return l == cu.canonical_name;
                   });

    // Keep this advisory independent of the legacy via-only score. In particular,
    // a nearby polygon outside both track probes does not establish a reference.
    auto audit_transition = [&](const std::string& net, Vec2 pos, double size,
                                const std::vector<const KiCadSegment*>* segs,
                                const std::vector<const KiCadArc*>* arcs,
                                const std::string& from, const std::string& to,
                                const auto& from_refs, const auto& to_refs) {
        ReferenceTransition row;
        row.net_name = net;
        row.via_pos_um = pos;
        row.from_layer = from;
        row.to_layer = to;
        row.max_allowed_um = options.reference_transition_max_distance_um.value_or(
            options.return_via_max_distance_um);
        if (!std::isfinite(row.max_allowed_um) || row.max_allowed_um <= 0.0) {
            row.reason = "The return distance limit must be positive and finite.";
        } else if (!known_stackup) {
            row.reason = "The copper stackup is missing or incomplete.";
        } else {
            auto select = [&](const auto& refs, const auto& signal, std::string& layer, std::string& name) {
                RefCopperHit selected;
                if (refs.size() == 1) layer = refs.front();
                for (const auto& ref : refs) {
                    const auto hit = resolve_ref_at(ref, pos, size, segs, arcs, signal, true);
                    if (hit.ambiguous || (hit.comp_id >= 0 && selected.comp_id >= 0)) {
                        layer.clear();
                        name.clear();
                        return RefCopperHit{"", -1, true};
                    }
                    if (hit.comp_id < 0 || hit.net_name.empty()) continue;
                    layer = ref;
                    name = hit.net_name;
                    selected = hit;
                }
                return selected;
            };
            const auto a = select(from_refs, from, row.from_ref_layer, row.from_ref_net);
            const auto b = select(to_refs, to, row.to_ref_layer, row.to_ref_net);
            if (a.ambiguous || b.ambiguous) {
                row.reason = "The local reference is ambiguous.";
            } else if (a.comp_id < 0 || b.comp_id < 0) {
                row.reason = "Reference copper is missing at the probe points.";
            } else if (row.from_ref_layer == row.to_ref_layer && a.net_name == b.net_name &&
                       a.comp_id == b.comp_id) {
                return;  // Both sides use one continuous plane.
            } else {
                const bool same_net = a.net_name == b.net_name;
                if (same_net) {
                    row.nearest_return_um = nearest_via(pos, row.from_ref_layer, row.to_ref_layer,
                                                        a.net_name, a, b);
                    if (!row.nearest_return_um) {
                        row.status = CheckStatus::Fail;
                        row.reason = "No return via connects the reference islands.";
                    } else if (*row.nearest_return_um > row.max_allowed_um + kEpsUm) {
                        row.status = CheckStatus::Fail;
                        row.reason = "The nearest return exceeds the distance limit.";
                    } else {
                        row.status = CheckStatus::Pass;
                        row.reason = "The return is within the distance limit.";
                    }
                } else if (!std::isfinite(options.return_cap_frequency_hz) ||
                           options.return_cap_frequency_hz <= 0.0) {
                    row.status = CheckStatus::Unavailable;
                    row.reason = "The stitching capacitor frequency must be positive and finite.";
                } else if (!std::isfinite(options.return_cap_max_impedance_ohm) ||
                           options.return_cap_max_impedance_ohm <= 0.0) {
                    row.status = CheckStatus::Unavailable;
                    row.reason = "The stitching capacitor impedance limit must be positive and finite.";
                } else {
                    row.frequency_hz = options.return_cap_frequency_hz;
                    row.max_impedance_ohm = options.return_cap_max_impedance_ohm;
                    find_capacitor(row, a, b);
                }
            }
        }
        report.reference_transitions.push_back(std::move(row));
    };

    for (const auto& [net_name, spec] : audited) {
        auto sit = segs_by_net.find(net_name);
        const std::vector<const KiCadSegment*>* net_segs_ptr = (sit != segs_by_net.end()) ? &sit->second : nullptr;
        auto pit_net = pads_by_net.find(net_name);
        const std::vector<const KiCadPad*>* net_pads_ptr = (pit_net != pads_by_net.end()) ? &pit_net->second : nullptr;
        bool has_net_vias = false;
        for (const auto& v : pcb.vias) {
            if (v.net_name == net_name) {
                has_net_vias = true;
                break;
            }
        }
        if ((!net_segs_ptr || net_segs_ptr->empty()) && !has_net_vias) continue;
        const bool only_transitions = advisory_only.count(net_name) != 0;
        if (!only_transitions) ++report.audited_net_count;

        // Collect same-net multi-layer signal barrels up front for both antipad exclusion (Section B)
        // and stacked-barrel return-via auditing (Section C).
        struct SignalBarrel {
            Vec2 pos_um;
            double size_um = 0.0;
            double antipad_radius_um = 0.0;
            std::vector<std::string> span_layers;
            bool is_pth_pad = false;
            Shape pad_shape;
            bool spans(std::string_view l) const {
                return std::find(span_layers.begin(), span_layers.end(), l) != span_layers.end();
            }
        };
        std::vector<SignalBarrel> barrels;
        for (const auto& via : pcb.vias) {
            if (via.net_name == net_name) {
                const double base_r = 0.5 * std::max(via.size_um, via.drill_um);
                barrels.push_back(
                    {via.position_um, via.size_um, base_r + antipad_clr_um, via.span_layers, false, {}});
            }
        }
        if (net_pads_ptr) {
            for (const KiCadPad* pad : *net_pads_ptr) {
                if (pad->pad_type == "thru_hole" && pad->copper_layers.size() >= 2) {
                    const double sz = std::max(pad->size_um.x, pad->size_um.y);
                    const double base_r = 0.5 * std::max(sz, pad->drill_um);
                    barrels.push_back({pad->position_um, sz, base_r + antipad_clr_um, pad->copper_layers,
                                       true, pad->copper_shape_world()});
                }
            }
        }

        const bool skip_ref_plane = options.skip_reference_plane_nets.count(net_name) > 0;
        const std::vector<const KiCadSegment*>* mate_segs = nullptr;
        if (spec.is_differential && !spec.mate_net.empty()) {
            auto mit = segs_by_net.find(spec.mate_net);
            if (mit != segs_by_net.end()) mate_segs = &mit->second;
        }

        if (net_segs_ptr) {
            // Collect per-(sig_layer, ref_layer) boundary void/net records to merge reference continuity
            // across connected track junctions (fixing split-at-junction masking).
            struct BoundaryVoidPiece {
                Vec2 p0;
                Vec2 p1;
                double len = 0.0;
                double seg_w = 0.0;
                std::string adj_net_0;  // same-segment covered net adjacent to p0 (if any)
                std::string adj_net_1;  // same-segment covered net adjacent to p1 (if any)
            };
            struct CoveredEndpoint {
                std::size_t seg_idx = 0;
                Vec2 pos;
                double seg_w = 0.0;
                std::string ref_net;
            };
            struct LayerPairRefState {
                std::vector<BoundaryVoidPiece> boundary_voids;
                std::vector<CoveredEndpoint> covered_endpoints;
            };
            std::map<std::pair<std::string, std::string>, LayerPairRefState> ref_chain_state;

            for (std::size_t seg_i = 0; seg_i < net_segs_ptr->size(); ++seg_i) {
                const KiCadSegment* seg = (*net_segs_ptr)[seg_i];
                const double seg_len = seg->length_um();
                if (seg_len <= kEpsUm) continue;
                ++report.audited_segment_count;
                const Vec2 d = seg->end_um - seg->start_um;
                const Vec2 tp = d * (1.0 / seg_len);

                // --- A. Per-segment impedance deviation (split at mate-span projections for diff pairs) ---
                if (spec.has_impedance_target) {
                    const CachedGeom& cg = get_layer_geom(seg->layer, spec.coplanar_gap_um);
                    if (!cg.ready) {
                        ++impedance_unevaluated_segs;
                        push_unique(report.impedance_unavailable_reasons, cg.refusal);
                    } else {
                        std::vector<double> imp_cuts = {0.0, 1.0};
                        if (spec.is_differential && mate_segs) {
                            const double d2 = seg_len * seg_len;
                            for (const KiCadSegment* ms : *mate_segs) {
                                if (ms->layer != seg->layer) continue;
                                const double mlen = ms->length_um();
                                if (mlen <= kEpsUm) continue;
                                const Vec2 tn = (ms->end_um - ms->start_um) * (1.0 / mlen);
                                if (std::abs(dot(tp, tn)) < cos_diff_ang) continue;
                                const double ta = dot(ms->start_um - seg->start_um, d) / d2;
                                const double tb = dot(ms->end_um - seg->start_um, d) / d2;
                                if (ta > 1e-6 && ta < 1.0 - 1e-6) imp_cuts.push_back(ta);
                                if (tb > 1e-6 && tb < 1.0 - 1e-6) imp_cuts.push_back(tb);
                            }
                            std::sort(imp_cuts.begin(), imp_cuts.end());
                            std::vector<double> uniq_cuts;
                            for (double t : imp_cuts) {
                                if (uniq_cuts.empty() || (t - uniq_cuts.back()) * seg_len > 1.0) {
                                    uniq_cuts.push_back(t);
                                }
                            }
                            if (uniq_cuts.back() < 1.0 - 1e-6) uniq_cuts.push_back(1.0);
                            imp_cuts = std::move(uniq_cuts);
                        }

                        for (std::size_t k = 0; k + 1 < imp_cuts.size(); ++k) {
                            const double t0 = imp_cuts[k];
                            const double t1 = imp_cuts[k + 1];
                            if ((t1 - t0) * seg_len <= 1.0) continue;
                            const Vec2 sub_start = seg->start_um + d * t0;
                            const Vec2 sub_end = seg->start_um + d * t1;
                            const Vec2 sub_mid = (sub_start + sub_end) * 0.5;

                            std::optional<double> coupled_gap;
                            bool unequal_coupled_width = false;
                            double unequal_mate_width = 0.0;
                            if (spec.is_differential && mate_segs) {
                                double best_gap = std::numeric_limits<double>::infinity();
                                const KiCadSegment* best_mate = nullptr;
                                for (const KiCadSegment* ms : *mate_segs) {
                                    if (ms->layer != seg->layer) continue;
                                    const double mlen = ms->length_um();
                                    if (mlen <= kEpsUm) continue;
                                    const Vec2 md = ms->end_um - ms->start_um;
                                    const Vec2 tn = md * (1.0 / mlen);
                                    if (std::abs(dot(tp, tn)) < cos_diff_ang) continue;
                                    const double u = dot(sub_mid - ms->start_um, md) / (mlen * mlen);
                                    if (u < -1e-4 || u > 1.0 + 1e-4) continue;
                                    const Vec2 proj = ms->start_um + md * std::clamp(u, 0.0, 1.0);
                                    const double eg = norm(sub_mid - proj) - 0.5 * (seg->width_um + ms->width_um);
                                    if (eg > 0.0 && eg < best_gap) {
                                        best_gap = eg;
                                        best_mate = ms;
                                    }
                                }
                                const double href = reference_height_for_bounds(cg.geom);
                                const double max_coupled_gap =
                                    std::max(10.0 * href, 4.0 * seg->width_um) + options.diff_gap_tolerance_um;
                                if (best_mate != nullptr && std::isfinite(best_gap) && best_gap <= max_coupled_gap) {
                                    const double w_tol =
                                        std::max(1.0, 1e-3 * std::max(seg->width_um, best_mate->width_um));
                                    if (std::abs(seg->width_um - best_mate->width_um) > w_tol) {
                                        unequal_coupled_width = true;
                                        unequal_mate_width = best_mate->width_um;
                                    } else {
                                        coupled_gap = best_gap;
                                    }
                                }
                            }

                            if (unequal_coupled_width) {
                                ++impedance_unevaluated_segs;
                                push_unique(report.impedance_unavailable_reasons,
                                            "coupled differential pair '" + net_name + "' / '" + spec.mate_net +
                                                "' has unequal conductor widths (" + format_num(seg->width_um, 1) +
                                                " um vs " + format_num(unequal_mate_width, 1) + " um) on " +
                                                seg->layer + "; asymmetric coupled model unavailable");
                                continue;
                            }

                            const ImpedanceSolveResult sr = solve_impedance(cg.geom, seg->width_um, coupled_gap);
                            if (!sr.ok) {
                                ++impedance_unevaluated_segs;
                                push_unique(report.impedance_unavailable_reasons, sr.refusal_reason);
                            } else {
                                ++impedance_evaluated_segs;
                                const double measured = spec.is_differential
                                                            ? sr.z_diff_ohm.value_or(2.0 * sr.z0_ohm)
                                                            : sr.z0_ohm;
                                const double dev = measured - spec.target_ohm;
                                if (std::abs(dev) > spec.tolerance_ohm + 1e-6) {
                                    ImpedanceDeviationFinding f;
                                    f.net_name = net_name;
                                    f.mate_net = spec.mate_net;
                                    f.layer = seg->layer;
                                    f.is_differential = spec.is_differential;
                                    f.start_um = sub_start;
                                    f.end_um = sub_end;
                                    f.width_um = seg->width_um;
                                    f.gap_um = coupled_gap;
                                    f.measured_ohm = measured;
                                    f.target_ohm = spec.target_ohm;
                                    f.tolerance_ohm = spec.tolerance_ohm;
                                    f.deviation_ohm = dev;
                                    f.topology = sr.topology;
                                    f.equation_id = sr.equation_id;
                                    f.reason = (spec.is_differential ? (coupled_gap ? "differential" : "uncoupled differential")
                                                                     : "single-ended") +
                                               std::string(" impedance ") + format_num(measured, 2) +
                                               " ohm deviates from target " + format_num(spec.target_ohm, 2) +
                                               " +/- " + format_num(spec.tolerance_ohm, 2) + " ohm on " + seg->layer;
                                    report.impedance_deviations.push_back(std::move(f));
                                }
                            }
                        }
                    }
                }

                // --- B. Reference-plane continuity (within segment + merged across connected junctions) ---
                if (skip_ref_plane) continue;
                // Precollect touching same-net signal-barrel antipad disks on seg->layer so normal via/PTH
                // clearance holes (antipads) are not misreported as reference-plane splits.
                std::vector<std::pair<Vec2, double>> seg_antipads;
                for (const auto& barrel : barrels) {
                    if (!barrel.spans(seg->layer)) continue;
                    const double hit_r = std::max(5.0, 0.5 * barrel.size_um + 5.0);
                    const bool hit = barrel.is_pth_pad
                                         ? (dist_segment_shape(seg->start_um, seg->end_um, barrel.pad_shape) <=
                                            0.5 * seg->width_um + 5.0)
                                         : (dist_point_segment(barrel.pos_um, seg->start_um, seg->end_um) <=
                                            hit_r + 0.5 * seg->width_um);
                    if (hit) seg_antipads.emplace_back(barrel.pos_um, barrel.antipad_radius_um);
                }

                auto subtract_antipads = [&](double t0, double t1) -> std::vector<std::pair<double, double>> {
                    std::vector<std::pair<double, double>> rem = {{t0, t1}};
                    if (seg_antipads.empty()) return rem;
                    const double a_coef = dot(d, d);
                    if (a_coef <= kEpsUm) return rem;
                    for (const auto& [center, rad] : seg_antipads) {
                        const Vec2 oc = seg->start_um - center;
                        const double b_coef = 2.0 * dot(oc, d);
                        const double c_coef = dot(oc, oc) - rad * rad;
                        const double disc = b_coef * b_coef - 4.0 * a_coef * c_coef;
                        if (disc <= 0.0) continue;
                        const double sq = std::sqrt(disc);
                        const double ca = (-b_coef - sq) / (2.0 * a_coef);
                        const double cb = (-b_coef + sq) / (2.0 * a_coef);
                        if (cb <= t0 || ca >= t1) continue;
                        std::vector<std::pair<double, double>> next;
                        for (const auto& [lo, hi] : rem) {
                            if (cb <= lo || ca >= hi) {
                                next.emplace_back(lo, hi);
                            } else {
                                if (ca > lo) next.emplace_back(lo, ca);
                                if (cb < hi) next.emplace_back(cb, hi);
                            }
                        }
                        rem = std::move(next);
                        if (rem.empty()) break;
                    }
                    return rem;
                };

                const auto adj_layers = adjacent_layers_for_signal(pcb, seg->layer);
                int seg_ref_eval_count = 0;
                for (const auto& ref_layer : adj_layers) {
                    const auto* rl_info = pcb.find_layer(ref_layer);
                    const auto rpit = ref_polys_by_layer.find(ref_layer);
                    const bool has_ref_polys = (rpit != ref_polys_by_layer.end() && !rpit->second.empty());
                    const bool is_power_layer = (rl_info && rl_info->kind == KiCadLayerKind::Power);
                    if (!has_ref_polys && !is_power_layer) continue;

                    ++seg_ref_eval_count;
                    ++ref_plane_evaluated_segs;
                    if (!has_ref_polys) {
                        ReferencePlaneSplitFinding f;
                        f.net_name = net_name;
                        f.signal_layer = seg->layer;
                        f.reference_layer = ref_layer;
                        f.kind = ReferenceSplitKind::NoReferenceCopper;
                        f.start_um = seg->start_um;
                        f.end_um = seg->end_um;
                        f.gap_length_um = seg_len;
                        f.reason = "no filled reference copper polygon on power layer '" + ref_layer + "'";
                        report.reference_splits.push_back(std::move(f));
                        continue;
                    }

                    std::vector<double> cuts = {0.0, 1.0};
                    const auto& sp_idx = ref_spatial_by_layer.at(ref_layer);
                    sp_idx.collect_crossing_cuts(seg->start_um, seg->end_um, cuts);
                    std::sort(cuts.begin(), cuts.end());
                    std::vector<double> uniq;
                    for (double t : cuts) {
                        if (uniq.empty() || (t - uniq.back()) * seg_len > 1.0) uniq.push_back(t);
                    }
                    if (uniq.back() < 1.0 - 1e-6) uniq.push_back(1.0);

                    struct SegRun {
                        double t0 = 0.0;
                        double t1 = 0.0;
                        std::string net;  // empty => void
                    };
                    std::vector<SegRun> runs;
                    for (std::size_t k = 0; k + 1 < uniq.size(); ++k) {
                        const double t0 = uniq[k];
                        const double t1 = uniq[k + 1];
                        const Vec2 pm = seg->start_um + d * (0.5 * (t0 + t1));
                        std::string covering_net = sp_idx.find_covering_net(pm);
                        if (!runs.empty() && runs.back().net == covering_net) {
                            runs.back().t1 = t1;
                        } else {
                            runs.push_back({t0, t1, std::move(covering_net)});
                        }
                    }

                    auto& chain = ref_chain_state[{seg->layer, ref_layer}];
                    if (!runs.empty() && !runs.front().net.empty()) {
                        chain.covered_endpoints.push_back({seg_i, seg->start_um, seg->width_um, runs.front().net});
                    }
                    if (!runs.empty() && !runs.back().net.empty()) {
                        chain.covered_endpoints.push_back({seg_i, seg->end_um, seg->width_um, runs.back().net});
                    }

                    std::string prev_ref_net;
                    Vec2 prev_ref_end = seg->start_um;
                    for (std::size_t ri = 0; ri < runs.size(); ++ri) {
                        const auto& r = runs[ri];
                        const Vec2 p0 = seg->start_um + d * r.t0;
                        const Vec2 p1 = seg->start_um + d * r.t1;
                        if (r.net.empty()) {
                            const bool touches_start = (ri == 0);
                            const bool touches_end = (ri + 1 == runs.size());
                            const auto outside_pieces = subtract_antipads(r.t0, r.t1);
                            for (const auto& [ot0, ot1] : outside_pieces) {
                                const double olen = (ot1 - ot0) * seg_len;
                                if (olen <= kEpsUm) continue;
                                const Vec2 op0 = seg->start_um + d * ot0;
                                const Vec2 op1 = seg->start_um + d * ot1;
                                const bool piece_at_start = touches_start && (ot0 <= 1e-6);
                                const bool piece_at_end = touches_end && (ot1 >= 1.0 - 1e-6);
                                if (!piece_at_start && !piece_at_end) {
                                    if (olen >= options.min_split_gap_um) {
                                        ReferencePlaneSplitFinding f;
                                        f.net_name = net_name;
                                        f.signal_layer = seg->layer;
                                        f.reference_layer = ref_layer;
                                        f.kind = ReferenceSplitKind::PlaneVoid;
                                        f.start_um = op0;
                                        f.end_um = op1;
                                        f.gap_length_um = olen;
                                        f.reason = "signal crosses reference-plane void (" +
                                                   format_num(olen / 1000.0, 3) + " mm) over '" + ref_layer + "'";
                                        report.reference_splits.push_back(std::move(f));
                                    }
                                } else {
                                    BoundaryVoidPiece bv;
                                    bv.p0 = op0;
                                    bv.p1 = op1;
                                    bv.len = olen;
                                    bv.seg_w = seg->width_um;
                                    if (ri > 0 && std::abs(ot0 - r.t0) <= 1e-6) bv.adj_net_0 = runs[ri - 1].net;
                                    if (ri + 1 < runs.size() && std::abs(ot1 - r.t1) <= 1e-6) {
                                        bv.adj_net_1 = runs[ri + 1].net;
                                    }
                                    chain.boundary_voids.push_back(std::move(bv));
                                }
                            }
                        } else {
                            if (!prev_ref_net.empty() && prev_ref_net != r.net) {
                                ReferencePlaneSplitFinding sf;
                                sf.net_name = net_name;
                                sf.signal_layer = seg->layer;
                                sf.reference_layer = ref_layer;
                                sf.kind = ReferenceSplitKind::PlaneNetSplit;
                                sf.start_um = prev_ref_end;
                                sf.end_um = p0;
                                sf.gap_length_um = norm(sf.end_um - sf.start_um);
                                sf.ref_net_before = prev_ref_net;
                                sf.ref_net_after = r.net;
                                sf.reason = "signal crosses reference split from '" + prev_ref_net +
                                            "' to '" + r.net + "' on '" + ref_layer + "'";
                                report.reference_splits.push_back(std::move(sf));
                            }
                            prev_ref_net = r.net;
                            prev_ref_end = p1;
                        }
                    }
                }
                if (seg_ref_eval_count == 0) {
                    ++ref_plane_unevaluated_segs;
                }
            }

            // Merge connected boundary voids and check net splits across shared track junctions.
            for (const auto& [layer_pair, chain] : ref_chain_state) {
                const std::string& sig_layer = layer_pair.first;
                const std::string& ref_layer = layer_pair.second;
                const auto& bvs = chain.boundary_voids;
                const auto& ceps = chain.covered_endpoints;

                if (!bvs.empty()) {
                    Dsu vdsu(bvs.size());
                    for (std::size_t a = 0; a < bvs.size(); ++a) {
                        for (std::size_t b = a + 1; b < bvs.size(); ++b) {
                            const double tol = 0.5 * (bvs[a].seg_w + bvs[b].seg_w) + 2.0;
                            if (norm(bvs[a].p0 - bvs[b].p0) <= tol || norm(bvs[a].p0 - bvs[b].p1) <= tol ||
                                norm(bvs[a].p1 - bvs[b].p0) <= tol || norm(bvs[a].p1 - bvs[b].p1) <= tol) {
                                vdsu.unite(static_cast<int>(a), static_cast<int>(b));
                            }
                        }
                    }
                    std::map<int, std::vector<std::size_t>> comps;
                    for (std::size_t i = 0; i < bvs.size(); ++i) {
                        comps[vdsu.find(static_cast<int>(i))].push_back(i);
                    }
                    for (const auto& [root_id, idxs] : comps) {
                        (void)root_id;
                        double total_len = 0.0;
                        std::vector<Vec2> pts;
                        std::set<std::string> adj_nets;
                        for (std::size_t idx : idxs) {
                            const auto& bv = bvs[idx];
                            total_len += bv.len;
                            pts.push_back(bv.p0);
                            pts.push_back(bv.p1);
                            if (!bv.adj_net_0.empty()) adj_nets.insert(bv.adj_net_0);
                            if (!bv.adj_net_1.empty()) adj_nets.insert(bv.adj_net_1);
                            for (const auto& cep : ceps) {
                                const double tol = 0.5 * (bv.seg_w + cep.seg_w) + 2.0;
                                if (norm(bv.p0 - cep.pos) <= tol || norm(bv.p1 - cep.pos) <= tol) {
                                    adj_nets.insert(cep.ref_net);
                                }
                            }
                        }
                        Vec2 span_a = pts.front();
                        Vec2 span_b = pts.back();
                        double best_span = -1.0;
                        for (std::size_t i = 0; i < pts.size(); ++i) {
                            for (std::size_t j = i + 1; j < pts.size(); ++j) {
                                const double d_ij = norm(pts[j] - pts[i]);
                                if (d_ij > best_span) {
                                    best_span = d_ij;
                                    span_a = pts[i];
                                    span_b = pts[j];
                                }
                            }
                        }
                        if (std::tie(span_b.x, span_b.y) < std::tie(span_a.x, span_a.y)) {
                            std::swap(span_a, span_b);
                        }
                        if (total_len >= options.min_split_gap_um) {
                            ReferencePlaneSplitFinding f;
                            f.net_name = net_name;
                            f.signal_layer = sig_layer;
                            f.reference_layer = ref_layer;
                            f.kind = ReferenceSplitKind::PlaneVoid;
                            f.start_um = span_a;
                            f.end_um = span_b;
                            f.gap_length_um = total_len;
                            f.reason = "signal crosses reference-plane void (" +
                                       format_num(total_len / 1000.0, 3) + " mm) over '" + ref_layer + "'";
                            report.reference_splits.push_back(std::move(f));
                        }
                        if (adj_nets.size() >= 2) {
                            auto it_n = adj_nets.begin();
                            const std::string net_a = *it_n++;
                            const std::string net_b = *it_n;
                            ReferencePlaneSplitFinding sf;
                            sf.net_name = net_name;
                            sf.signal_layer = sig_layer;
                            sf.reference_layer = ref_layer;
                            sf.kind = ReferenceSplitKind::PlaneNetSplit;
                            sf.start_um = span_a;
                            sf.end_um = span_b;
                            sf.gap_length_um = total_len;
                            sf.ref_net_before = net_a;
                            sf.ref_net_after = net_b;
                            sf.reason = "signal crosses reference split from '" + net_a + "' to '" + net_b +
                                        "' across junction on '" + ref_layer + "'";
                            report.reference_splits.push_back(std::move(sf));
                        }
                    }
                }

                // Direct zero-gap net split at a shared junction between two covered segments.
                std::set<std::tuple<int, int, std::string, std::string>> seen_junc_splits;
                for (std::size_t a = 0; a < ceps.size(); ++a) {
                    for (std::size_t b = a + 1; b < ceps.size(); ++b) {
                        if (ceps[a].seg_idx == ceps[b].seg_idx) continue;
                        if (ceps[a].ref_net == ceps[b].ref_net) continue;
                        const double tol = 0.5 * (ceps[a].seg_w + ceps[b].seg_w) + 2.0;
                        if (norm(ceps[a].pos - ceps[b].pos) > tol) continue;
                        const std::string na = std::min(ceps[a].ref_net, ceps[b].ref_net);
                        const std::string nb = std::max(ceps[a].ref_net, ceps[b].ref_net);
                        const Vec2 mid = (ceps[a].pos + ceps[b].pos) * 0.5;
                        const auto key = std::make_tuple(static_cast<int>(std::llround(mid.x)),
                                                         static_cast<int>(std::llround(mid.y)), na, nb);
                        if (!seen_junc_splits.insert(key).second) continue;
                        ReferencePlaneSplitFinding sf;
                        sf.net_name = net_name;
                        sf.signal_layer = sig_layer;
                        sf.reference_layer = ref_layer;
                        sf.kind = ReferenceSplitKind::PlaneNetSplit;
                        sf.start_um = ceps[a].pos;
                        sf.end_um = ceps[b].pos;
                        sf.gap_length_um = norm(ceps[b].pos - ceps[a].pos);
                        sf.ref_net_before = na;
                        sf.ref_net_after = nb;
                        sf.reason = "signal crosses reference split from '" + na + "' to '" + nb +
                                    "' at segment junction on '" + ref_layer + "'";
                        report.reference_splits.push_back(std::move(sf));
                    }
                }
            }
        }

        // --- C. Return-via proximity at signal layer transitions (vias + PTH pads, stacked blind vias) ---
        const auto board_copper = pcb.copper_layer_names();
        auto layer_stack_rank = [&](const std::string& l) -> std::size_t {
            auto it = std::find(board_copper.begin(), board_copper.end(), l);
            return (it != board_copper.end()) ? static_cast<std::size_t>(it - board_copper.begin())
                                              : board_copper.size();
        };

        // Group electrically connected stacked same-net barrels (e.g. stacked blind vias sharing In1.Cu)
        // using exact barrel copper shapes (circle for via, pad copper shape for PTH pad).
        auto barrel_copper_shape = [](const SignalBarrel& b) -> Shape {
            return b.is_pth_pad ? b.pad_shape : Shape::circle(b.pos_um, 0.5 * b.size_um);
        };
        Dsu barrel_dsu(barrels.size());
        for (std::size_t a = 0; a < barrels.size(); ++a) {
            const Shape shape_a = barrel_copper_shape(barrels[a]);
            for (std::size_t b = a + 1; b < barrels.size(); ++b) {
                if (dist_shape_shape(shape_a, barrel_copper_shape(barrels[b])) > 2.0) {
                    continue;
                }
                for (const auto& l : barrels[a].span_layers) {
                    if (barrels[b].spans(l)) {
                        barrel_dsu.unite(static_cast<int>(a), static_cast<int>(b));
                        break;
                    }
                }
            }
        }
        std::map<int, std::vector<std::size_t>> barrel_groups;
        for (std::size_t bi = 0; bi < barrels.size(); ++bi) {
            barrel_groups[barrel_dsu.find(static_cast<int>(bi))].push_back(bi);
        }

        // Use exact straight segments and exact circular arcs for barrel layer contacts and probes.
        const auto s_it = straight_segs_by_net.find(net_name);
        const std::vector<const KiCadSegment*>* straight_segs_ptr =
            (s_it != straight_segs_by_net.end()) ? &s_it->second : nullptr;
        const auto a_it = arcs_by_net.find(net_name);
        const std::vector<const KiCadArc*>* net_arcs_ptr =
            (a_it != arcs_by_net.end()) ? &a_it->second : nullptr;
        for (const auto& [group_root, group_idxs] : barrel_groups) {
            (void)group_root;
            std::vector<std::string> touched_layers;
            Vec2 group_pos{0.0, 0.0};
            double group_size = 0.0;
            for (std::size_t bi : group_idxs) {
                const auto& barrel = barrels[bi];
                group_pos = group_pos + barrel.pos_um;
                group_size = std::max(group_size, barrel.size_um);
                const double hit_r = std::max(5.0, 0.5 * barrel.size_um + 5.0);
                if (straight_segs_ptr) {
                    for (const KiCadSegment* seg : *straight_segs_ptr) {
                        if (!barrel.spans(seg->layer)) continue;
                        const bool hit = barrel.is_pth_pad
                                             ? (dist_segment_shape(seg->start_um, seg->end_um, barrel.pad_shape) <=
                                                0.5 * seg->width_um + 5.0)
                                             : (dist_point_segment(barrel.pos_um, seg->start_um, seg->end_um) <=
                                                hit_r + 0.5 * seg->width_um);
                        if (hit) push_unique(touched_layers, seg->layer);
                    }
                }
                if (net_arcs_ptr) {
                    for (const KiCadArc* arc : *net_arcs_ptr) {
                        if (!barrel.spans(arc->layer)) continue;
                        const bool hit = barrel.is_pth_pad
                                             ? (arc->distance_to_shape_um(barrel.pad_shape) <=
                                                0.5 * arc->width_um + 5.0)
                                             : (arc->distance_um(barrel.pos_um) <=
                                                hit_r + 0.5 * arc->width_um);
                        if (hit) push_unique(touched_layers, arc->layer);
                    }
                }
                // Include same-net pad contacts on standalone vias (e.g. via-in-pad on F.Cu -> B.Cu track).
                if (!barrel.is_pth_pad && net_pads_ptr) {
                    for (const KiCadPad* pad : *net_pads_ptr) {
                        if (dist_point_shape(barrel.pos_um, pad->copper_shape_world()) > hit_r) continue;
                        for (const auto& l : barrel.span_layers) {
                            if (pad->on_layer(l)) push_unique(touched_layers, l);
                        }
                    }
                }
            }
            group_pos = group_pos * (1.0 / static_cast<double>(group_idxs.size()));
            if (touched_layers.size() < 2) continue;

            // Sort contacted signal layers in physical stackup order and audit every consecutive
            // reference-layer transition along the barrel stack.
            std::sort(touched_layers.begin(), touched_layers.end(),
                      [&](const std::string& a, const std::string& b) {
                          const auto ra = layer_stack_rank(a);
                          const auto rb = layer_stack_rank(b);
                          return (ra != rb) ? (ra < rb) : (a < b);
                      });

            std::set<std::pair<std::string, std::string>> audited_ref_pairs;
            for (std::size_t ti = 0; ti + 1 < touched_layers.size(); ++ti) {
                const std::string& from_l = touched_layers[ti];
                const std::string& to_l = touched_layers[ti + 1];
                const auto from_refs = active_reference_layers_for(from_l);
                const auto to_refs = active_reference_layers_for(to_l);
                audit_transition(net_name, group_pos, group_size, straight_segs_ptr, net_arcs_ptr,
                                 from_l, to_l, from_refs, to_refs);
                if (only_transitions || skip_ref_plane || from_refs.empty() || to_refs.empty()) continue;

                // If the two signal layers share a resolved, valid continuous reference plane (e.g.
                // In1.Cu and In3.Cu both referencing continuous In2.Cu GND), return current stays on that
                // plane with no stitching via needed. Never match two failed/empty lookups ("" / -1).
                bool shares_continuous_ref = false;
                bool had_unresolved_shared_ref = false;
                for (const auto& fr : from_refs) {
                    if (std::find(to_refs.begin(), to_refs.end(), fr) == to_refs.end()) continue;
                    const RefCopperHit hf = resolve_ref_at(fr, group_pos, group_size, straight_segs_ptr,
                                                           net_arcs_ptr, from_l, false);
                    const RefCopperHit ht = resolve_ref_at(fr, group_pos, group_size, straight_segs_ptr,
                                                           net_arcs_ptr, to_l, false);
                    if (!hf.net_name.empty() && hf.comp_id >= 0 &&
                        hf.net_name == ht.net_name && hf.comp_id == ht.comp_id) {
                        shares_continuous_ref = true;
                        break;
                    }
                    if (hf.net_name.empty() || hf.comp_id < 0 || ht.net_name.empty() || ht.comp_id < 0) {
                        had_unresolved_shared_ref = true;
                    }
                }
                if (shares_continuous_ref) continue;
                if (had_unresolved_shared_ref) {
                    ++return_via_unevaluated_transitions;
                    continue;
                }

                std::string from_ref = from_refs.front();
                std::string to_ref = to_refs.front();
                if (from_ref == to_ref) {
                    for (const auto& fr : from_refs) {
                        for (const auto& tr : to_refs) {
                            if (fr != tr) {
                                from_ref = fr;
                                to_ref = tr;
                                break;
                            }
                        }
                        if (from_ref != to_ref) break;
                    }
                }
                if (from_ref.empty() || to_ref.empty() || from_ref == to_ref) {
                    if (had_unresolved_shared_ref) ++return_via_unevaluated_transitions;
                    continue;
                }
                const auto ref_key = std::make_pair(std::min(from_ref, to_ref), std::max(from_ref, to_ref));
                if (!audited_ref_pairs.insert(ref_key).second) continue;

                ++report.audited_transition_count;
                const RefCopperHit from_hit =
                    resolve_ref_at(from_ref, group_pos, group_size, straight_segs_ptr, net_arcs_ptr, from_l, false);
                const RefCopperHit to_hit =
                    resolve_ref_at(to_ref, group_pos, group_size, straight_segs_ptr, net_arcs_ptr, to_l, false);

                if (!from_hit.net_name.empty() && !to_hit.net_name.empty() &&
                    from_hit.net_name != to_hit.net_name) {
                    ReturnViaFinding rf;
                    rf.net_name = net_name;
                    rf.via_pos_um = group_pos;
                    rf.from_layer = from_l;
                    rf.to_layer = to_l;
                    rf.from_ref_layer = from_ref;
                    rf.to_ref_layer = to_ref;
                    rf.max_allowed_um = options.return_via_max_distance_um;
                    rf.reason = "reference plane nets differ across transition ('" + from_hit.net_name + "' on '" +
                                from_ref + "' vs '" + to_hit.net_name + "' on '" + to_ref +
                                "'); single return via cannot directly stitch them";
                    report.return_via_findings.push_back(std::move(rf));
                    continue;
                }

                const std::string required_ref_net =
                    !from_hit.net_name.empty() ? from_hit.net_name : to_hit.net_name;
                const auto nearest_um = nearest_via(group_pos, from_ref, to_ref, required_ref_net,
                                                    from_hit, to_hit);
                if (!nearest_um || *nearest_um > options.return_via_max_distance_um + kEpsUm) {
                    ReturnViaFinding rf;
                    rf.net_name = net_name;
                    rf.via_pos_um = group_pos;
                    rf.from_layer = from_l;
                    rf.to_layer = to_l;
                    rf.from_ref_layer = from_ref;
                    rf.to_ref_layer = to_ref;
                    rf.nearest_return_via_um = nearest_um;
                    rf.max_allowed_um = options.return_via_max_distance_um;
                    const std::string net_note =
                        required_ref_net.empty() ? "" : (" on net '" + required_ref_net + "'");
                    if (nearest_um) {
                        rf.reason = "nearest return via" + net_note + " stitching '" + from_ref + "' and '" +
                                    to_ref + "' is " + format_num(*nearest_um / 1000.0, 3) +
                                    " mm away (limit " +
                                    format_num(options.return_via_max_distance_um / 1000.0, 3) + " mm)";
                    } else {
                        rf.reason = "no reference-net return via" + net_note + " found contacting both '" +
                                    from_ref + "' and '" + to_ref + "' near layer transition";
                    }
                    report.return_via_findings.push_back(std::move(rf));
                }
            }
        }
    }

    std::sort(report.reference_transitions.begin(), report.reference_transitions.end(),
              [](const auto& a, const auto& b) {
                  return std::tie(a.net_name, a.via_pos_um.x, a.via_pos_um.y, a.from_layer, a.to_layer) <
                         std::tie(b.net_name, b.via_pos_um.x, b.via_pos_um.y, b.from_layer, b.to_layer);
              });

    // Determine independent check statuses.
    if (!report.impedance_deviations.empty()) {
        report.check_impedance = CheckStatus::Fail;
    } else if (impedance_evaluated_segs > 0 && impedance_unevaluated_segs == 0 &&
               report.impedance_unavailable_reasons.empty()) {
        report.check_impedance = CheckStatus::Pass;
    } else {
        report.check_impedance = CheckStatus::Unavailable;
    }

    if (!report.reference_splits.empty()) {
        report.check_reference_planes = CheckStatus::Fail;
    } else if (ref_plane_evaluated_segs > 0 && ref_plane_unevaluated_segs == 0) {
        report.check_reference_planes = CheckStatus::Pass;
    } else {
        report.check_reference_planes = CheckStatus::Unavailable;
    }

    const bool unknown_reference = std::any_of(report.reference_transitions.begin(),
        report.reference_transitions.end(), [](const auto& row) { return row.status == CheckStatus::Unavailable; });
    if (!report.return_via_findings.empty()) {
        report.check_return_vias = CheckStatus::Fail;
    } else if (report.audited_net_count == 0 || return_via_unevaluated_transitions > 0 || unknown_reference) {
        report.check_return_vias = CheckStatus::Unavailable;
    } else {
        report.check_return_vias = CheckStatus::Pass;
    }

    if (!options.gate_loops.empty()) {
        GateLoopAuditResult gl = audit_gate_loops(pcb, options.gate_loops);
        report.check_gate_loops = gl.status;
        report.gate_loops = std::move(gl.loops);
        report.gate_loop_hazards = std::move(gl.hazards);
    }

    return report;
}

// ---------------------------------------------------------------------------
// 3. Manufacturing & Hygiene Audit + Deterministic Safe Repairs
// ---------------------------------------------------------------------------

namespace {

struct BoardGraphicShape {
    std::string layer;
    std::string label;
    std::vector<Shape> shapes;
    Box bbox;

    void add_shape(Shape sh) {
        bbox.add(sh.bbox());
        shapes.push_back(std::move(sh));
    }
};

double dist_shape_to_graphic(const Shape& s, const BoardGraphicShape& g) {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& sh : g.shapes) {
        const double d = dist_shape_shape(s, sh);
        if (d < best) {
            best = d;
            if (best <= 0.0) return 0.0;
        }
    }
    return best;
}

bool parse_graphic_is_filled(const KiCadSExpr& node, bool default_filled) {
    if (const auto* f = node.find("fill"); f && f->size() >= 2 && !f->items[1].is_list) {
        const std::string& val = f->items[1].atom;
        if (val == "solid" || val == "yes") return true;
        if (val == "none" || val == "no") return false;
    }
    return default_filled;
}

bool is_hidden_text(const KiCadSExpr& node) {
    for (std::size_t i = 1; i < node.size(); ++i) {
        if (!node.items[i].is_list && node.items[i].atom == "hide") return true;
        if (node.items[i].is_list && node.items[i].head() == "hide") {
            if (node.items[i].size() == 1) return true;
            if (node.items[i].size() >= 2 && node.items[i].atom_at(1) == "yes") return true;
        }
    }
    return false;
}

double parse_stroke_width_um(const KiCadSExpr& node, double default_um = 120.0) {
    if (const auto* st = node.find("stroke")) {
        if (const auto* w = st->find("width"); w && w->size() >= 2) {
            const double val = w->number_at(1) * 1000.0;
            if (std::isfinite(val) && val >= 0.0) return val;
        }
    }
    if (const auto* w = node.find("width"); w && w->size() >= 2) {
        const double val = w->number_at(1) * 1000.0;
        if (std::isfinite(val) && val >= 0.0) return val;
    }
    return default_um;
}

// Adaptive chord subdivision with bounded sagitta error (<= 2 um) and sagitta-inflated capsule radius
// so every point on the true circular arc is covered.
void append_arc_capsules(Vec2 p0, Vec2 pm, Vec2 p1, double stroke_r, BoardGraphicShape& bg) {
    double sag = 0.0;
    const std::vector<Vec2> pts = sample_arc_points(p0, pm, p1, 2.0, sag);
    const double cap_r = stroke_r + sag;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
        bg.add_shape(Shape::capsule(pts[i], pts[i + 1], cap_r));
    }
}

void append_circle_outline_capsules(Vec2 center, double rad, double stroke_r, BoardGraphicShape& bg) {
    constexpr double kMaxSagittaUm = 2.0;
    if (rad <= kEpsUm) {
        bg.add_shape(Shape::circle(center, stroke_r));
        return;
    }
    const double cos_half = std::clamp(1.0 - kMaxSagittaUm / rad, -1.0, 1.0);
    const double max_step = std::max(1e-3, 2.0 * std::acos(cos_half));
    const int n_steps = std::clamp(static_cast<int>(std::ceil((2.0 * kPi) / max_step)), 8, 128);
    const double step = (2.0 * kPi) / static_cast<double>(n_steps);
    const double sag = rad * (1.0 - std::cos(0.5 * step));
    const double cap_r = stroke_r + sag;

    Vec2 first{center.x + rad, center.y};
    Vec2 prev = first;
    for (int i = 1; i <= n_steps; ++i) {
        const Vec2 next = (i == n_steps)
                              ? first
                              : Vec2{center.x + rad * std::cos(step * static_cast<double>(i)),
                                     center.y + rad * std::sin(step * static_cast<double>(i))};
        bg.add_shape(Shape::capsule(prev, next, cap_r));
        prev = next;
    }
}

std::string normalize_non_copper_layer(std::string_view raw) {
    if (raw == "F.Silkscreen") return "F.SilkS";
    if (raw == "B.Silkscreen") return "B.SilkS";
    return std::string(raw);
}

void parse_graphic_node(const KiCadSExpr& node,
                        bool in_footprint,
                        Vec2 fp_pos,
                        double fp_rot_deg,
                        const std::string& label_prefix,
                        std::vector<BoardGraphicShape>& out) {
    const std::string& h = node.head();
    const auto* layer_node = node.find("layer");
    if (!layer_node || layer_node->size() < 2) return;
    const std::string layer = normalize_non_copper_layer(layer_node->atom_at(1));
    if (layer != "F.Mask" && layer != "B.Mask" && layer != "F.SilkS" && layer != "B.SilkS") {
        return;
    }

    auto to_world = [&](Vec2 p) -> Vec2 {
        return in_footprint ? (fp_pos + kicad_rotate(p, fp_rot_deg)) : p;
    };

    auto make_graphic = [&](const std::string& kind_tag) {
        BoardGraphicShape bg;
        bg.layer = layer;
        bg.label = label_prefix.empty() ? kind_tag : (label_prefix + ":" + kind_tag);
        return bg;
    };

    if (h == "gr_line" || h == "fp_line") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const double r = 0.5 * parse_stroke_width_um(node);
        BoardGraphicShape bg = make_graphic(h);
        bg.add_shape(Shape::capsule(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(en)), r));
        out.push_back(std::move(bg));
    } else if (h == "gr_rect" || h == "fp_rect") {
        const auto* st = node.find("start");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const Vec2 a = parse_xy_mm(st);
        const Vec2 b = parse_xy_mm(en);
        std::vector<Vec2> corners = {
            to_world({a.x, a.y}),
            to_world({b.x, a.y}),
            to_world({b.x, b.y}),
            to_world({a.x, b.y}),
        };
        const bool filled = parse_graphic_is_filled(node, false);
        const double stroke_w = parse_stroke_width_um(node, filled ? 0.0 : 120.0);
        const double r = 0.5 * stroke_w;
        BoardGraphicShape bg = make_graphic(h);
        if (filled) bg.add_shape(Shape::polygon(corners));
        if (!filled || r > 0.0) {
            for (std::size_t i = 0; i < 4; ++i) {
                bg.add_shape(Shape::capsule(corners[i], corners[(i + 1) % 4], r));
            }
        }
        out.push_back(std::move(bg));
    } else if (h == "gr_poly" || h == "fp_poly") {
        const auto* pts_node = node.find("pts");
        if (!pts_node) return;
        std::vector<Vec2> pts;
        for (const auto* xy : pts_node->find_all("xy")) {
            pts.push_back(to_world(parse_xy_mm(xy)));
        }
        if (pts.size() < 3) return;
        const bool filled = parse_graphic_is_filled(node, true);
        const double stroke_w = parse_stroke_width_um(node, filled ? 0.0 : 120.0);
        const double r = 0.5 * stroke_w;
        BoardGraphicShape bg = make_graphic(h);
        if (filled) bg.add_shape(Shape::polygon(pts));
        if (!filled || r > 0.0) {
            for (std::size_t i = 0; i < pts.size(); ++i) {
                bg.add_shape(Shape::capsule(pts[i], pts[(i + 1) % pts.size()], r));
            }
        }
        out.push_back(std::move(bg));
    } else if (h == "gr_circle" || h == "fp_circle") {
        const auto* cen = node.find("center");
        const auto* en = node.find("end");
        if (!cen || !en) return;
        const Vec2 c_w = to_world(parse_xy_mm(cen));
        const Vec2 e_w = to_world(parse_xy_mm(en));
        const double rad = norm(e_w - c_w);
        const bool filled = parse_graphic_is_filled(node, false);
        const double stroke_w = parse_stroke_width_um(node, filled ? 0.0 : 120.0);
        const double r = 0.5 * stroke_w;
        BoardGraphicShape bg = make_graphic(h);
        if (filled) {
            bg.add_shape(Shape::circle(c_w, rad + r));
        } else {
            append_circle_outline_capsules(c_w, rad, r, bg);
        }
        out.push_back(std::move(bg));
    } else if (h == "gr_arc" || h == "fp_arc") {
        const auto* st = node.find("start");
        const auto* md = node.find("mid");
        const auto* en = node.find("end");
        if (!st || !en) return;
        const double r = 0.5 * parse_stroke_width_um(node);
        BoardGraphicShape bg = make_graphic(h);
        if (md) {
            append_arc_capsules(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(md)),
                                to_world(parse_xy_mm(en)), r, bg);
        } else {
            bg.add_shape(Shape::capsule(to_world(parse_xy_mm(st)), to_world(parse_xy_mm(en)), r));
        }
        out.push_back(std::move(bg));
    } else if (h == "gr_text" || h == "fp_text" || h == "property") {
        if (is_hidden_text(node)) return;
        const auto* at = node.find("at");
        if (!at || at->size() < 3) return;
        std::string text_val;
        if (h == "gr_text" && node.size() >= 2) text_val = node.atom_at(1);
        else if ((h == "fp_text" || h == "property") && node.size() >= 3) text_val = node.atom_at(2);
        if (text_val.empty()) return;

        double font_w = 1000.0;
        double font_h = 1000.0;
        double stroke_th = -1.0;
        bool j_left = false;
        bool j_right = false;
        bool j_top = false;
        bool j_bottom = false;
        bool j_mirror = false;
        if (const auto* eff = node.find("effects")) {
            if (const auto* fn = eff->find("font")) {
                if (const auto* sz = fn->find("size"); sz && sz->size() >= 3) {
                    font_h = std::max(200.0, sz->number_at(1) * 1000.0);
                    font_w = std::max(200.0, sz->number_at(2) * 1000.0);
                }
                if (const auto* th = fn->find("thickness"); th && th->size() >= 2) {
                    const double v = th->number_at(1) * 1000.0;
                    if (std::isfinite(v) && v >= 0.0) stroke_th = v;
                }
            }
            if (const auto* just = eff->find("justify")) {
                for (std::size_t ji = 1; ji < just->size(); ++ji) {
                    const std::string& tok = just->atom_at(ji);
                    if (tok == "left") j_left = true;
                    else if (tok == "right") j_right = true;
                    else if (tok == "top") j_top = true;
                    else if (tok == "bottom") j_bottom = true;
                    else if (tok == "mirror") j_mirror = true;
                }
            }
        }
        if (stroke_th < 0.0) stroke_th = 0.15 * font_h;

        // Split multiline text (handling both actual '\n' and escaped "\\n" sequences).
        std::size_t num_lines = 1;
        std::size_t cur_len = 0;
        std::size_t max_len = 0;
        for (std::size_t ci = 0; ci < text_val.size(); ++ci) {
            if (text_val[ci] == '\n') {
                max_len = std::max(max_len, cur_len);
                cur_len = 0;
                ++num_lines;
            } else if (text_val[ci] == '\\' && ci + 1 < text_val.size() && text_val[ci + 1] == 'n') {
                max_len = std::max(max_len, cur_len);
                cur_len = 0;
                ++num_lines;
                ++ci;
            } else if (text_val[ci] != '\r') {
                ++cur_len;
            }
        }
        max_len = std::max(max_len, cur_len);

        const double total_w = static_cast<double>(std::max<std::size_t>(1, max_len)) * font_w * 0.85 + stroke_th;
        const double total_h = font_h + static_cast<double>(num_lines - 1) * (1.5 * font_h) + stroke_th;
        double x0 = -0.5 * total_w;
        double x1 = 0.5 * total_w;
        if (j_left && !j_right) {
            x0 = -0.5 * stroke_th;
            x1 = total_w - 0.5 * stroke_th;
        } else if (j_right && !j_left) {
            x0 = -total_w + 0.5 * stroke_th;
            x1 = 0.5 * stroke_th;
        }
        if (j_mirror) {
            const double nx0 = -x1;
            const double nx1 = -x0;
            x0 = nx0;
            x1 = nx1;
        }
        double y0 = -0.5 * total_h;
        double y1 = 0.5 * total_h;
        if (j_top && !j_bottom) {
            y0 = -0.5 * stroke_th;
            y1 = total_h - 0.5 * stroke_th;
        } else if (j_bottom && !j_top) {
            y0 = -total_h + 0.5 * stroke_th;
            y1 = 0.5 * stroke_th;
        }

        const Vec2 anchor = to_world(parse_xy_mm(at));
        // KiCad stores fp_text / property / gr_text rotation angles in absolute board coordinates.
        // KiCad 7 writes the word `unlocked` after the position, or after the angle.
        const bool has_angle = at->size() >= 4 && (at->items[3].quoted || at->items[3].atom != "unlocked");
        const double text_rot = has_angle ? at->number_at(3) : 0.0;
        std::vector<Vec2> corners = {
            anchor + kicad_rotate({x0, y0}, text_rot),
            anchor + kicad_rotate({x1, y0}, text_rot),
            anchor + kicad_rotate({x1, y1}, text_rot),
            anchor + kicad_rotate({x0, y1}, text_rot),
        };
        BoardGraphicShape bg = make_graphic(h + "(" + text_val + ")");
        bg.add_shape(Shape::polygon(std::move(corners)));
        out.push_back(std::move(bg));
    }
}

std::vector<BoardGraphicShape> extract_mask_and_silk_graphics(const KiCadPcb& pcb) {
    std::vector<BoardGraphicShape> out;
    if (!pcb.root.is_list) return out;
    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        const KiCadSExpr& item = pcb.root.items[i];
        if (!item.is_list) continue;
        const std::string& h = item.head();
        if (h == "gr_line" || h == "gr_rect" || h == "gr_poly" || h == "gr_circle" ||
            h == "gr_arc" || h == "gr_text") {
            parse_graphic_node(item, false, {0.0, 0.0}, 0.0, "board", out);
        } else if (h == "footprint" || h == "module") {
            const auto* at = item.find("at");
            Vec2 fp_pos{0.0, 0.0};
            double fp_rot = 0.0;
            if (at && at->size() >= 3) {
                fp_pos = {at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                if (at->size() >= 4) fp_rot = at->number_at(3);
            }
            std::string ref = "FP";
            for (const auto* prop : item.find_all("property")) {
                if (prop->size() >= 3 && prop->atom_at(1) == "Reference") {
                    ref = prop->atom_at(2);
                    break;
                }
            }
            if (ref == "FP") {
                for (const auto* ft : item.find_all("fp_text")) {
                    if (ft->size() >= 3 && ft->atom_at(1) == "reference") {
                        ref = ft->atom_at(2);
                        break;
                    }
                }
            }
            for (std::size_t j = 1; j < item.size(); ++j) {
                const KiCadSExpr& sub = item.items[j];
                if (!sub.is_list) continue;
                const std::string& sh = sub.head();
                if (sh == "fp_line" || sh == "fp_rect" || sh == "fp_poly" || sh == "fp_circle" ||
                    sh == "fp_arc" || sh == "fp_text" || sh == "property") {
                    parse_graphic_node(sub, true, fp_pos, fp_rot, ref, out);
                }
            }
        }
    }
    return out;
}

bool point_touches_pad_on_layer(Vec2 p, const KiCadPad& pad, std::string_view layer, double tol_um) {
    if (!pad.on_layer(layer)) return false;
    return dist_point_shape(p, pad.copper_shape_world()) <= tol_um;
}

bool point_touches_via_on_layer(Vec2 p, const KiCadVia& via, std::string_view layer, double tol_um) {
    if (!via.spans_layer(layer)) return false;
    return norm(p - via.position_um) <= 0.5 * via.size_um + tol_um;
}

bool is_mounting_hole_pad(const KiCadFootprint& fp, const KiCadPad& pad, double min_drill_um) {
    if (pad.pad_type != "thru_hole" && pad.pad_type != "np_thru_hole") return false;
    if (pad.drill_um >= min_drill_um) return true;
    const std::string lib_low = to_lower_ascii(fp.library_id);
    const std::string ref_low = to_lower_ascii(fp.reference);
    if (pad.drill_um > 0.0 &&
        (lib_low.find("mountinghole") != std::string::npos || lib_low.find("mounting_hole") != std::string::npos ||
         ref_low.rfind("mh", 0) == 0)) {
        return true;
    }
    return false;
}

void record_finding(HygieneAuditReport& report, HygieneFinding f) {
    switch (f.kind) {
        case HygieneKind::OrphanStub: ++report.counts.orphan_stubs; break;
        case HygieneKind::RedundantLoop: ++report.counts.redundant_loops; break;
        case HygieneKind::AcuteAcidTrap: ++report.counts.acute_acid_traps; break;
        case HygieneKind::SoftSliverJoint: ++report.counts.soft_sliver_joints; break;
        case HygieneKind::DanglingVia: ++report.counts.dangling_vias; break;
        case HygieneKind::LongOffGridSegment: ++report.counts.long_off_grid_segments; break;
        case HygieneKind::AwkwardPadEntry: ++report.counts.awkward_pad_entries; break;
        case HygieneKind::MountingHoleClearance: ++report.counts.mounting_hole_hazards; break;
        case HygieneKind::FiducialClearance: ++report.counts.fiducial_clearance_hazards; break;
        case HygieneKind::SolderMaskHazard: ++report.counts.solder_mask_hazards; break;
        case HygieneKind::PourIntrusion: ++report.counts.pour_intrusions; break;
        case HygieneKind::SilkscreenHazard: ++report.counts.silkscreen_hazards; break;
    }
    report.findings.push_back(std::move(f));
}

using PourEdge = std::pair<Vec2, Vec2>;

const KiCadSExpr* zone_node(const KiCadPcb& pcb, const KiCadZone& z) {
    return z.top_level_index && z.top_level_index < pcb.root.size()
        ? &pcb.root.items[z.top_level_index] : nullptr;
}

bool blocks_pour(const KiCadPcb& pcb, const KiCadZone& other, const KiCadZone& z) {
    if (!other.is_keepout) return other.priority > z.priority && other.net_name != z.net_name;
    const auto* node = zone_node(pcb, other);
    const auto* ko = node ? node->find("keepout") : nullptr;
    const auto* flag = ko ? ko->find("copperpour") : nullptr;
    if (!flag || flag->size() < 2) return false;
    const auto& value = flag->atom_at(1);
    return value == "not_allowed" || value == "no" || value == "false";
}

// Split an outline edge at crossings and at both ends of a collinear overlap.
void split_edge(Vec2 a, Vec2 b, Vec2 u, Vec2 v, std::vector<double>& ts) {
    const Vec2 d = b - a;
    const double det = cross(d, v - u);
    if (det != 0) {
        const double t = cross(u - a, v - u) / det;
        const double s = cross(u - a, d) / det;
        if (t > 0 && t < 1 && s >= 0 && s <= 1) ts.push_back(t);
    } else if (dot(d, d) > 0) {
        for (Vec2 p : {u, v})
            if (dist_point_segment(p, a, b) <= kZeroGap)
                ts.push_back(std::clamp(dot(p - a, d) / dot(d, d), 0.0, 1.0));
    }
}

struct PourRegion {
    std::vector<Shape> islands;
    std::vector<Shape> exclusions;
    std::vector<PourEdge> edges;
    Box box;

    bool contains(Vec2 p) const {
        const auto inside = [p](const Shape& shape) {
            if (!point_in_polygon(p, shape.pts)) return false;
            for (const auto& hole : shape.holes)
                if (point_in_polygon(p, hole.pts)) return false;
            return true;
        };
        return std::any_of(islands.begin(), islands.end(), inside) &&
               std::none_of(exclusions.begin(), exclusions.end(), inside);
    }
};

PourRegion pour_region(const KiCadPcb& pcb, const KiCadZone& z, const std::string& layer) {
    PourRegion region;
    for (const auto& fp : z.filled_polygons)
        if (fp.layer == layer && fp.pts_um.size() >= 3)
            region.islands.push_back(Shape::polygon(fp.pts_um));
    if (region.islands.empty()) {
        region.islands.push_back(z.area());
        for (const auto& other : pcb.zones)
            if (other.on_layer(layer) && other.outline_um.size() >= 3 && blocks_pour(pcb, other, z))
                region.exclusions.push_back(other.area());
    }
    for (const auto& island : region.islands) region.box.add(island.bbox());

    // KiCad joins rings in a filled polygon with a bridge traversed twice.
    // Its two copies cancel in the even-odd test. Neither is a copper edge.
    std::set<std::array<double, 4>> boundary;
    auto ring = [&](const std::vector<Vec2>& pts) {
        Vec2 a = pts.back();
        for (const Vec2 b : pts) {
            if (norm(b - a) > kZeroGap) {
                const std::array<double, 4> reverse{b.x, b.y, a.x, a.y};
                if (!boundary.erase(reverse)) boundary.insert({a.x, a.y, b.x, b.y});
            }
            a = b;
        }
    };
    auto append = [&](const Shape& shape) {
        ring(shape.pts);
        for (const auto& hole : shape.holes) ring(hole.pts);
    };
    for (const auto& island : region.islands) append(island);
    for (const auto& exclusion : region.exclusions) append(exclusion);
    for (const auto& [x0, y0, x1, y1] : boundary) {
        const Vec2 a{x0, y0}, b{x1, y1};
        if (region.exclusions.empty()) {
            region.edges.emplace_back(a, b);
            continue;
        }
        // A rule area can extend beyond the pour. Only exposed edges can
        // touch a track rim or via. Discard edges buried in another cutout.
        std::vector<double> ts{0, 1};
        for (const auto& [u, v, s, t] : boundary) split_edge(a, b, {u, v}, {s, t}, ts);
        std::sort(ts.begin(), ts.end());
        const Vec2 d = b - a;
        const Vec2 normal = Vec2{-d.y, d.x} * (2 * kZeroGap / norm(d));
        for (std::size_t i = 1; i < ts.size(); ++i) {
            if (ts[i] == ts[i - 1]) continue;
            const Vec2 mid = a + d * ((ts[i] + ts[i - 1]) / 2);
            if (region.contains(mid + normal) != region.contains(mid - normal))
                region.edges.emplace_back(a + d * ts[i - 1], a + d * ts[i]);
        }
    }
    return region;
}

struct PourHit {
    Vec2 pos;
    double length = 0;
    bool cut = false;
};

std::optional<PourHit> clip_track(const KiCadSegment& seg, const KiCadArc* arc, const PourRegion& zone) {
    const Vec2 a = seg.start_um, b = seg.end_um, d = b - a;
    if (arc && cross(arc->mid_um - a, d) == 0) arc = nullptr;
    const double length = arc ? arc->length_um() : norm(d);
    const auto point = [&](double t) { return arc ? arc->point_at(t) : a + d * t; };
    std::vector<double> ts{0, 1};
    double gap = std::numeric_limits<double>::infinity();
    Vec2 nearest = a;
    const double radius = seg.width_um / 2;
    for (const auto& [u, v] : zone.edges) {
        if (arc) {
            Vec2 closest;
            const double distance = arc->edge_intersections(u, v, ts, &closest);
            if (distance < gap) {
                gap = distance;
                nearest = closest;
            }
            continue;
        }
        if (std::max(a.x, b.x) + radius < std::min(u.x, v.x) ||
            std::min(a.x, b.x) - radius > std::max(u.x, v.x) ||
            std::max(a.y, b.y) + radius < std::min(u.y, v.y) ||
            std::min(a.y, b.y) - radius > std::max(u.y, v.y)) continue;
        split_edge(a, b, u, v, ts);
        const double distance = dist_segment_segment(a, b, u, v);
        if (distance >= gap || distance + kZeroGap >= radius) continue;
        gap = distance;
        if (dist_point_segment(a, u, v) <= gap + kZeroGap) nearest = a;
        else if (dist_point_segment(b, u, v) <= gap + kZeroGap) nearest = b;
        else {
            const Vec2 pt = dist_point_segment(u, a, b) <= gap + kZeroGap ? u : v;
            nearest = point(std::clamp(dot(pt - a, d) / dot(d, d), 0.0, 1.0));
        }
    }
    if (!length && zone.contains(a)) return PourHit{a};
    std::sort(ts.begin(), ts.end());
    auto on_edge = [&](Vec2 pt) {
        for (const auto& [u, v] : zone.edges)
            if (dist_point_segment(pt, u, v) <= kZeroGap) return true;
        return false;
    };
    PourHit hit{nearest};
    for (std::size_t i = 1; i < ts.size(); ++i) {
        const double lo = ts[i - 1], hi = ts[i];
        if ((hi - lo) * length <= kZeroGap) continue;
        const Vec2 mid = point((lo + hi) / 2);
        if (!zone.contains(mid) || on_edge(mid)) continue;
        if (hit.length == 0) hit.pos = mid;
        hit.length += (hi - lo) * length;
        if (on_edge(point(lo)) && on_edge(point(hi))) hit.cut = true;
    }
    // A track edge can enter the zone while its centre line stays outside.
    if (hit.length > 0 || gap + kZeroGap < seg.width_um / 2)
        return hit;
    return std::nullopt;
}

// Keep parallel paths. Use the same copper and cell size for both solves.
void compare_pour_sections(const KiCadPcb& pcb, const PourRegion& zone, const std::vector<Shape>& masks,
                           const HygieneAuditOptions& options, const ThermalDcOptions& dc, PourAudit& row) {
    auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    const auto& layers = board.stackup.layer_names;
    const auto layer = std::find(layers.begin(), layers.end(), row.layer);
    const int index = static_cast<int>(layer - layers.begin());
    // The DC adapter imports straight tracks. Include the parallel paths through native arcs.
    for (const auto& arc : pcb.arcs) {
        if (arc.net_name != row.net) continue;
        const auto it = std::find(layers.begin(), layers.end(), arc.layer);
        if (it == layers.end()) continue;
        for (const auto& chord : arc.chords()) {
            board.tracks.push_back({row.net, static_cast<int>(it - layers.begin()), chord.start_um,
                                    chord.end_um, chord.width_um, arc.uuid});
            board.domain_um.add(Shape::capsule(chord.start_um, chord.end_um, chord.width_um / 2).bbox());
        }
    }
    const auto& z = pcb.zones[row.zone_index];
    const std::string prefix = (z.uuid.empty() ? "zone_" + std::to_string(row.zone_index) : z.uuid) + "_";
    std::erase_if(board.pours, [&](const CopperPour& p) {
        return p.layer == index && p.net == row.net && p.id.starts_with(prefix);
    });
    const auto first = board.pours.size();
    for (const auto& island : zone.islands) {
        CopperPour pour;
        pour.net = row.net;
        pour.layer = index;
        pour.outline_um = island.pts;
        for (const auto& hole : island.holes) pour.holes_um.push_back(hole.pts);
        board.pours.push_back(std::move(pour));
    }
    board.domain_um.add(zone.box);
    std::map<std::string, PadRef> pins;
    for (const auto& pad : board.pads) {
        if (pad.net == row.net) pins[pad.ref + "-" + pad.pin] = {pad.ref, pad.pin};
    }
    for (const auto& current : options.net_currents) {
        if (current.net != row.net || !(current.current_a > 0)) continue;
        auto& result = row.cross_sections.emplace_back();
        result.current_a = current.current_a;
        result.from_pin = current.from_pin;
        result.to_pin = current.to_pin;
        if (pins.size() == 2 && result.from_pin.empty() && result.to_pin.empty()) {
            result.from_pin = pins.begin()->first;
            result.to_pin = pins.rbegin()->first;
        }
        if (!pins.contains(result.from_pin) || !pins.contains(result.to_pin) ||
            result.from_pin == result.to_pin) {
            result.error = "Specify two different pads on the pour net.";
            continue;
        }
        auto solve = [&](std::optional<double>& value) {
            const auto cut = find_current_bottleneck(board, row.net, {pins.at(result.from_pin)},
                                                      {pins.at(result.to_pin)}, current.current_a, dc);
            if (cut.ok) value = cut.min_cross_section_mm2;
            else result.error = cut.error;
        };
        for (auto i = first; i < board.pours.size(); ++i) board.pours[i].exclusions = zone.exclusions;
        solve(result.without_foreign_mm2);
        if (!result.error.empty()) continue;
        if (masks.empty()) {
            result.with_foreign_mm2 = result.without_foreign_mm2;
        } else {
            for (auto i = first; i < board.pours.size(); ++i) {
                auto& excluded = board.pours[i].exclusions;
                excluded.insert(excluded.end(), masks.begin(), masks.end());
            }
            solve(result.with_foreign_mm2);
        }
    }
}

}  // namespace

HygieneAuditReport audit_pour_intrusions(const KiCadPcb& pcb, const HygieneAuditOptions& options) {
    HygieneAuditReport report;
    std::set<std::string> power_layers;
    for (const auto& layer : pcb.layers)
        if (layer.kind == KiCadLayerKind::Power) power_layers.insert(layer.canonical_name);
    const auto layers = pcb.copper_layer_names();
    for (std::size_t zi = 0; zi < pcb.zones.size(); ++zi) {
        const auto& z = pcb.zones[zi];
        if (z.is_keepout || z.net_name.empty() || z.outline_um.size() < 3 || z.name == "$teardrop_padvia$")
            continue;
        const bool current = std::any_of(options.net_currents.begin(), options.net_currents.end(),
            [&](const auto& c) { return c.net == z.net_name && c.current_a > 0; });
        const bool power = current || is_power_or_ground_net_name(z.net_name);
        if (!power && std::none_of(z.layers.begin(), z.layers.end(),
                                   [&](const auto& name) { return power_layers.contains(name); })) continue;
        if (const auto* node = zone_node(pcb, z))
            if (const auto* attr = node->find("attr"); attr && attr->find("teardrop")) continue;
        for (const auto& layer : layers) {
            if (!power && !power_layers.contains(layer)) continue;
            if (!z.on_layer(layer)) continue;
            const auto zone = pour_region(pcb, z, layer);
            const auto& box = zone.box;
            auto& row = report.pours.emplace_back();
            row.zone_index = zi;
            row.net = z.net_name;
            row.layer = layer;
            std::set<std::string> nets;
            std::vector<Shape> masks;
            ThermalDcOptions dc;
            auto add = [&](const std::string& net, const char* type, std::size_t i, const PourHit& hit) {
                ++row.intrusions;
                row.length_inside_um += hit.length;
                row.cut |= hit.cut;
                nets.insert(net);
                HygieneFinding f;
                f.kind = HygieneKind::PourIntrusion;
                f.net_name = net;
                f.layer = layer;
                f.pos_um = hit.pos;
                f.element_index = i;
                f.measured_value = hit.length;
                f.reference = "zone " + std::to_string(zi) + " (" + row.net + ")";
                f.reason = std::string("Foreign ") + type + (hit.cut ? " crosses the pour." : " enters the pour.");
                record_finding(report, std::move(f));
            };
            auto track = [&](const KiCadSegment& seg, const KiCadArc* arc, std::size_t i) {
                if (seg.layer != layer || seg.net_name == row.net) return;
                const double r = seg.width_um / 2;
                const Vec2 a = seg.start_um, b = seg.end_um;
                if (!arc && (std::max(a.x, b.x) + r < box.x0 || std::min(a.x, b.x) - r > box.x1 ||
                             std::max(a.y, b.y) + r < box.y0 || std::min(a.y, b.y) - r > box.y1)) return;
                const auto hit = clip_track(seg, arc, zone);
                if (!hit) return;
                add(seg.net_name, arc ? "arc" : "track", i, *hit);
                report.findings.back().start_um = a;
                report.findings.back().end_um = b;
                if (!current) return;
                // A thin cut can leave copper samples in both adjacent cells.
                // Use the same finer grid for both solves, also for diagonal cuts.
                // Keep the solver's cell limit and report its error if exceeded.
                if (hit->cut) dc.cell_size_um = std::min(dc.cell_size_um, seg.width_um / 3);
                if (arc) {
                    for (const auto& c : arc->chords())
                        masks.push_back(Shape::capsule(c.start_um, c.end_um, r));
                } else {
                    masks.push_back(Shape::capsule(a, b, r));
                }
            };
            for (std::size_t i = 0; i < pcb.segments.size(); ++i) track(pcb.segments[i], nullptr, i);
            for (std::size_t i = 0; i < pcb.arcs.size(); ++i) track(pcb.arcs[i], &pcb.arcs[i], i);
            for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
                const auto& via = pcb.vias[i];
                if (via.net_name == row.net || !via.spans_layer(layer)) continue;
                const double r = via.size_um / 2;
                if (!box.inflated(r).contains(via.position_um)) continue;
                if (!zone.contains(via.position_um) &&
                    std::none_of(zone.edges.begin(), zone.edges.end(), [&](const PourEdge& edge) {
                        return dist_point_segment(via.position_um, edge.first, edge.second) + kZeroGap < r;
                    })) continue;
                add(via.net_name, "via", i, PourHit{via.position_um});
                if (current) masks.push_back(Shape::circle(via.position_um, r));
            }
            row.offending_nets.assign(nets.begin(), nets.end());
            if (current) compare_pour_sections(pcb, zone, masks, options, dc, row);
        }
    }
    return report;
}

static HygieneAuditReport audit_hygiene(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                        const HygieneAuditOptions& options, FabWeightMaskAudit* fab) {
    HygieneAuditReport report = audit_pour_intrusions(pcb, options);

    // Index copper elements by net (including top-level routed copper `(arc ...)` chords).
    const std::vector<KiCadSegment> arc_segs = extract_routed_copper_arc_segments(pcb);
    std::map<std::string, std::vector<std::size_t>> segs_by_net;
    std::map<std::string, std::vector<const KiCadSegment*>> arc_segs_by_net;
    std::map<std::string, std::vector<std::size_t>> vias_by_net;
    std::map<std::string, std::vector<const KiCadPad*>> pads_by_net;
    std::map<std::string, std::vector<const KiCadFilledPolygon*>> zones_by_net;

    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        segs_by_net[pcb.segments[i].net_name].push_back(i);
    }
    for (const auto& aseg : arc_segs) {
        arc_segs_by_net[aseg.net_name].push_back(&aseg);
    }
    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        vias_by_net[pcb.vias[i].net_name].push_back(i);
    }
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (!p.net_name.empty()) pads_by_net[p.net_name].push_back(&p);
        }
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        for (const auto& poly : z.filled_polygons) {
            zones_by_net[z.net_name].push_back(&poly);
        }
    }

    // -----------------------------------------------------------------------
    // A. Per-net checks: orphan stubs, redundant loops, acid traps, slivers
    // -----------------------------------------------------------------------
    for (const auto& [net_name, seg_indices] : segs_by_net) {
        const auto& net_pads = pads_by_net[net_name];
        const auto& net_via_indices = vias_by_net[net_name];
        const auto& net_zones = zones_by_net[net_name];

        // Group segments by layer.
        std::map<std::string, std::vector<std::size_t>> by_layer;
        for (std::size_t idx : seg_indices) {
            by_layer[pcb.segments[idx].layer].push_back(idx);
        }

        // 1. Canonical vertices for 3D loop detection + per-layer vertex adjacency.
        struct Node3D {
            std::string layer;
            Vec2 pos_um;
        };
        std::vector<Node3D> nodes3d;
        auto intern_node = [&](const std::string& layer, Vec2 p) -> int {
            for (std::size_t i = 0; i < nodes3d.size(); ++i) {
                if (nodes3d[i].layer == layer && norm(nodes3d[i].pos_um - p) <= options.connect_tol_um) {
                    return static_cast<int>(i);
                }
            }
            nodes3d.push_back({layer, p});
            return static_cast<int>(nodes3d.size() - 1);
        };

        std::vector<std::tuple<int, int, std::size_t>> seg_edges;
        for (std::size_t idx : seg_indices) {
            const auto& seg = pcb.segments[idx];
            if (seg.length_um() <= kEpsUm) continue;
            const int u = intern_node(seg.layer, seg.start_um);
            const int v = intern_node(seg.layer, seg.end_um);
            seg_edges.emplace_back(u, v, idx);
        }

        // Check per-layer endpoint topology: stubs, acid traps, micro-segments, slivers.
        std::set<std::pair<std::size_t, std::size_t>> reported_sliver_pairs;

        for (const auto& [layer, lsegs] : by_layer) {
            // Merge endpoints on this layer into local vertices.
            struct Vertex {
                Vec2 pos;
                std::vector<std::pair<std::size_t, Vec2>> outgoing;  // (seg_idx, unit_dir)
            };
            std::vector<Vertex> verts;
            auto get_vert = [&](Vec2 p) -> std::size_t {
                for (std::size_t vi = 0; vi < verts.size(); ++vi) {
                    if (norm(verts[vi].pos - p) <= options.connect_tol_um) return vi;
                }
                verts.push_back({p, {}});
                return verts.size() - 1;
            };

            for (std::size_t idx : lsegs) {
                const auto& seg = pcb.segments[idx];
                const double len = seg.length_um();
                if (len <= kEpsUm) continue;
                const Vec2 dir = (seg.end_um - seg.start_um) * (1.0 / len);
                const std::size_t va = get_vert(seg.start_um);
                const std::size_t vb = get_vert(seg.end_um);
                verts[va].outgoing.emplace_back(idx, dir);
                verts[vb].outgoing.emplace_back(idx, dir * -1.0);

                // Micro-segment check.
                if (len < options.micro_segment_um) {
                    HygieneFinding f;
                    f.kind = HygieneKind::SoftSliverJoint;
                    f.severity = "warning";
                    f.net_name = net_name;
                    f.layer = layer;
                    f.pos_um = (seg.start_um + seg.end_um) * 0.5;
                    f.start_um = seg.start_um;
                    f.end_um = seg.end_um;
                    f.measured_value = len;
                    f.threshold_value = options.micro_segment_um;
                    f.element_index = idx;
                    f.reason = "micro-segment length " + format_num(len, 1) + " um below " +
                               format_num(options.micro_segment_um, 1) + " um";
                    record_finding(report, std::move(f));
                }
            }

            // Detect T-junctions (vertex touching interior of another segment) and soft/sliver misses.
            std::vector<bool> vert_on_interior(verts.size(), false);
            for (std::size_t vi = 0; vi < verts.size(); ++vi) {
                const Vec2 vp = verts[vi].pos;
                for (std::size_t idx : lsegs) {
                    const auto& seg = pcb.segments[idx];
                    const double len = seg.length_um();
                    if (len <= kEpsUm) continue;
                    // Skip if `vi` is already an endpoint of `seg`.
                    if (norm(vp - seg.start_um) <= options.connect_tol_um ||
                        norm(vp - seg.end_um) <= options.connect_tol_um) {
                        continue;
                    }
                    const double d = dist_point_segment(vp, seg.start_um, seg.end_um);
                    if (d <= options.connect_tol_um) {
                        vert_on_interior[vi] = true;
                        // Check T-junction acute angle against both directions of the host segment.
                        const Vec2 host_dir = (seg.end_um - seg.start_um) * (1.0 / len);
                        for (const auto& [o_idx, o_dir] : verts[vi].outgoing) {
                            const double a1 = std::acos(std::clamp(dot(o_dir, host_dir), -1.0, 1.0)) * (180.0 / kPi);
                            const double a2 = 180.0 - a1;
                            const double amin = std::min(a1, a2);
                            if (amin > 1e-3 && amin < options.acute_angle_threshold_deg) {
                                HygieneFinding f;
                                f.kind = HygieneKind::AcuteAcidTrap;
                                f.severity = "warning";
                                f.net_name = net_name;
                                f.layer = layer;
                                f.pos_um = vp;
                                f.measured_value = amin;
                                f.threshold_value = options.acute_angle_threshold_deg;
                                f.element_index = o_idx;
                                f.reason = "acute T-junction acid trap (" + format_num(amin, 1) + " deg < " +
                                           format_num(options.acute_angle_threshold_deg, 1) + " deg)";
                                record_finding(report, std::move(f));
                            }
                        }
                    } else if (d <= options.sliver_gap_max_um) {
                        // Skip this host segment if any outgoing segment at `vi` already shares one of
                        // its endpoints (e.g. a short bridge segment along a collinear chain).
                        bool bridged_to_host_end = false;
                        for (const auto& [o_idx, o_dir] : verts[vi].outgoing) {
                            (void)o_dir;
                            const auto& oseg = pcb.segments[o_idx];
                            if (norm(oseg.start_um - seg.start_um) <= options.connect_tol_um ||
                                norm(oseg.start_um - seg.end_um) <= options.connect_tol_um ||
                                norm(oseg.end_um - seg.start_um) <= options.connect_tol_um ||
                                norm(oseg.end_um - seg.end_um) <= options.connect_tol_um) {
                                bridged_to_host_end = true;
                                break;
                            }
                        }
                        if (bridged_to_host_end) continue;
                        // Soft/sliver near-miss between same-net segments without clean centerline junction.
                        for (const auto& [o_idx, o_dir] : verts[vi].outgoing) {
                            (void)o_dir;
                            const auto& oseg = pcb.segments[o_idx];
                            const auto pair_key = std::make_pair(std::min(o_idx, idx), std::max(o_idx, idx));
                            const double half_sum = 0.5 * (oseg.width_um + seg.width_um);
                            if (d <= half_sum && !reported_sliver_pairs.count(pair_key)) {
                                reported_sliver_pairs.insert(pair_key);
                                HygieneFinding f;
                                f.kind = HygieneKind::SoftSliverJoint;
                                f.severity = "warning";
                                f.net_name = net_name;
                                f.layer = layer;
                                f.pos_um = vp;
                                f.measured_value = d;
                                f.threshold_value = options.connect_tol_um;
                                f.element_index = o_idx;
                                f.reason = "soft/sliver joint: same-net endpoint misses centerline by " +
                                           format_num(d, 1) + " um";
                                record_finding(report, std::move(f));
                            }
                        }
                    }
                }
            }

            // Evaluate each vertex for orphan stubs (width-aware copper contact) and acute vertex acid traps.
            for (std::size_t vi = 0; vi < verts.size(); ++vi) {
                const auto& v = verts[vi];
                if (v.outgoing.size() == 1 && !vert_on_interior[vi]) {
                    const std::size_t sidx = v.outgoing[0].first;
                    const auto& seg = pcb.segments[sidx];
                    const double half_w = 0.5 * seg.width_um;
                    const bool is_start = norm(v.pos - seg.start_um) <= norm(v.pos - seg.end_um);
                    const Vec2 opp = is_start ? seg.end_um : seg.start_um;
                    // A short stub branching off a wide track can stay within the combined
                    // half-width of the host track at its free tip. Mirror KiCad's rule:
                    // credit a track or arc only if the opposite end does not touch it or
                    // this endpoint is strictly nearer to it.
                    auto track_anchors_end = [&](Vec2 a, Vec2 z, double other_w) {
                        const double reach = half_w + 0.5 * other_w + options.connect_tol_um;
                        const double d_v = dist_point_segment(v.pos, a, z);
                        if (d_v > reach) return false;
                        const double d_opp = dist_point_segment(opp, a, z);
                        if (d_opp > reach) return true;
                        if (std::abs(d_v - d_opp) > kEpsUm) return d_v < d_opp;
                        const double na = std::min(norm(v.pos - a), norm(v.pos - z));
                        const double nb = std::min(norm(opp - a), norm(opp - z));
                        return is_start ? (na < nb - kEpsUm) : (na <= nb + kEpsUm);
                    };
                    bool anchored = false;
                    // Width-aware contact with another same-net track on the same layer.
                    for (std::size_t oidx : lsegs) {
                        if (oidx == sidx) continue;
                        const auto& o = pcb.segments[oidx];
                        if (track_anchors_end(o.start_um, o.end_um, o.width_um)) {
                            anchored = true;
                            break;
                        }
                    }
                    if (!anchored) {
                        for (const KiCadSegment* aseg : arc_segs_by_net[net_name]) {
                            if (aseg->layer == layer &&
                                track_anchors_end(aseg->start_um, aseg->end_um, aseg->width_um)) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) {
                        for (const KiCadPad* pad : net_pads) {
                            if (point_touches_pad_on_layer(v.pos, *pad, layer, half_w + options.connect_tol_um)) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) {
                        for (std::size_t v_idx : net_via_indices) {
                            if (point_touches_via_on_layer(v.pos, pcb.vias[v_idx], layer,
                                                           half_w + options.connect_tol_um)) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) {
                        for (const KiCadFilledPolygon* poly : net_zones) {
                            if (poly->layer == layer &&
                                (point_in_filled_poly(v.pos, *poly) ||
                                 dist_point_polyline_closed(v.pos, poly->pts_um) <=
                                     half_w + options.connect_tol_um)) {
                                anchored = true;
                                break;
                            }
                        }
                    }
                    if (!anchored) {
                        HygieneFinding f;
                        f.kind = HygieneKind::OrphanStub;
                        f.severity = "warning";
                        f.net_name = net_name;
                        f.layer = layer;
                        f.pos_um = v.pos;
                        f.start_um = seg.start_um;
                        f.end_um = seg.end_um;
                        f.measured_value = seg.length_um();
                        f.element_index = sidx;
                        f.element_uuid = seg.uuid;
                        f.reason = "orphan track stub (" + format_num(seg.length_um() / 1000.0, 3) +
                                   " mm) with unconnected end on " + layer;
                        record_finding(report, std::move(f));
                    }
                } else if (v.outgoing.size() >= 2) {
                    for (std::size_t a = 0; a < v.outgoing.size(); ++a) {
                        for (std::size_t b = a + 1; b < v.outgoing.size(); ++b) {
                            const double cos_a = std::clamp(dot(v.outgoing[a].second, v.outgoing[b].second), -1.0, 1.0);
                            const double ang = std::acos(cos_a) * (180.0 / kPi);
                            if (ang > 1e-3 && ang < options.acute_angle_threshold_deg) {
                                HygieneFinding f;
                                f.kind = HygieneKind::AcuteAcidTrap;
                                f.severity = "warning";
                                f.net_name = net_name;
                                f.layer = layer;
                                f.pos_um = v.pos;
                                f.measured_value = ang;
                                f.threshold_value = options.acute_angle_threshold_deg;
                                f.element_index = v.outgoing[a].first;
                                f.reason = "acute copper angle (" + format_num(ang, 1) + " deg < " +
                                           format_num(options.acute_angle_threshold_deg, 1) + " deg) acid trap";
                                record_finding(report, std::move(f));
                            }
                        }
                    }
                }
            }
        }

        // Redundant copper loops via deterministic 3D DSU (vias/TH pads bridge layers first).
        if (!nodes3d.empty() && !seg_edges.empty()) {
            Dsu dsu(nodes3d.size());
            // Bridge vertical connections at vias and through-hole pads.
            for (std::size_t v_idx : net_via_indices) {
                const auto& via = pcb.vias[v_idx];
                int first_node = -1;
                for (std::size_t ni = 0; ni < nodes3d.size(); ++ni) {
                    if (point_touches_via_on_layer(nodes3d[ni].pos_um, via, nodes3d[ni].layer,
                                                   options.connect_tol_um)) {
                        if (first_node < 0) first_node = static_cast<int>(ni);
                        else dsu.unite(first_node, static_cast<int>(ni));
                    }
                }
            }
            for (const KiCadPad* pad : net_pads) {
                if (pad->copper_layers.size() < 2) continue;
                int first_node = -1;
                for (std::size_t ni = 0; ni < nodes3d.size(); ++ni) {
                    if (point_touches_pad_on_layer(nodes3d[ni].pos_um, *pad, nodes3d[ni].layer,
                                                   options.connect_tol_um)) {
                        if (first_node < 0) first_node = static_cast<int>(ni);
                        else dsu.unite(first_node, static_cast<int>(ni));
                    }
                }
            }
            // Bridge T-junctions where a vertex lies on a segment interior.
            for (const auto& [u, v, sidx] : seg_edges) {
                const auto& seg = pcb.segments[sidx];
                for (std::size_t ni = 0; ni < nodes3d.size(); ++ni) {
                    if (static_cast<int>(ni) == u || static_cast<int>(ni) == v) continue;
                    if (nodes3d[ni].layer != seg.layer) continue;
                    if (dist_point_segment(nodes3d[ni].pos_um, seg.start_um, seg.end_um) <= options.connect_tol_um) {
                        dsu.unite(u, static_cast<int>(ni));
                    }
                }
            }
            // Any segment connecting two already-connected nodes closes a redundant loop.
            for (const auto& [u, v, sidx] : seg_edges) {
                if (u == v || !dsu.unite(u, v)) {
                    const auto& seg = pcb.segments[sidx];
                    HygieneFinding f;
                    f.kind = HygieneKind::RedundantLoop;
                    f.severity = "warning";
                    f.net_name = net_name;
                    f.layer = seg.layer;
                    f.pos_um = (seg.start_um + seg.end_um) * 0.5;
                    f.start_um = seg.start_um;
                    f.end_um = seg.end_um;
                    f.measured_value = seg.length_um();
                    f.element_index = sidx;
                    f.reason = "redundant copper loop closed by segment on " + seg.layer;
                    record_finding(report, std::move(f));
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // B. Dangling vias (connected on <= 1 copper layer)
    // -----------------------------------------------------------------------
    for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
        const auto& via = pcb.vias[vi];
        std::set<std::string> connected_layers;
        if (!via.net_name.empty()) {
            const auto& net_segs = segs_by_net[via.net_name];
            const auto& net_pads = pads_by_net[via.net_name];
            const auto& net_zones = zones_by_net[via.net_name];
            const auto& net_vias = vias_by_net[via.net_name];

            for (const auto& layer : via.span_layers) {
                bool hit = false;
                for (std::size_t sidx : net_segs) {
                    const auto& seg = pcb.segments[sidx];
                    if (seg.layer != layer) continue;
                    if (dist_point_segment(via.position_um, seg.start_um, seg.end_um) <=
                        0.5 * (via.size_um + seg.width_um) + options.connect_tol_um) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    for (const KiCadSegment* aseg : arc_segs_by_net[via.net_name]) {
                        if (aseg->layer == layer &&
                            dist_point_segment(via.position_um, aseg->start_um, aseg->end_um) <=
                                0.5 * (via.size_um + aseg->width_um) + options.connect_tol_um) {
                            hit = true;
                            break;
                        }
                    }
                }
                if (!hit) {
                    for (const KiCadPad* pad : net_pads) {
                        if (point_touches_pad_on_layer(via.position_um, *pad, layer,
                                                       0.5 * via.size_um + options.connect_tol_um)) {
                            hit = true;
                            break;
                        }
                    }
                }
                if (!hit) {
                    for (std::size_t vj : net_vias) {
                        if (vj == vi) continue;
                        const auto& other = pcb.vias[vj];
                        if (other.spans_layer(layer) &&
                            norm(via.position_um - other.position_um) <=
                                0.5 * (via.size_um + other.size_um) + options.connect_tol_um) {
                            hit = true;
                            break;
                        }
                    }
                }
                if (!hit) {
                    for (const KiCadFilledPolygon* poly : net_zones) {
                        if (poly->layer == layer &&
                            (point_in_filled_poly(via.position_um, *poly) ||
                             dist_point_polyline_closed(via.position_um, poly->pts_um) <=
                                 0.5 * via.size_um + options.connect_tol_um)) {
                            hit = true;
                            break;
                        }
                    }
                }
                if (hit) connected_layers.insert(layer);
            }
        }

        if (connected_layers.size() <= 1) {
            HygieneFinding f;
            f.kind = HygieneKind::DanglingVia;
            f.severity = "warning";
            f.net_name = via.net_name;
            f.layer = via.start_layer + ".." + via.end_layer;
            f.pos_um = via.position_um;
            f.measured_value = static_cast<double>(connected_layers.size());
            f.threshold_value = 2.0;
            f.element_index = vi;
            f.element_uuid = via.uuid;
            f.reason = "dangling via connected on only " + std::to_string(connected_layers.size()) +
                       " copper layer(s)";
            record_finding(report, std::move(f));
        }
    }

    // -----------------------------------------------------------------------
    // C. Long off-grid / non-octilinear segments
    // -----------------------------------------------------------------------
    auto on_pad_center = [&](const std::string& net_name, Vec2 p, const std::string& layer) -> bool {
        auto it = pads_by_net.find(net_name);
        if (it == pads_by_net.end()) return false;
        for (const KiCadPad* pad : it->second) {
            if (pad->on_layer(layer) && norm(p - pad->position_um) <= options.connect_tol_um + 1.0) {
                return true;
            }
        }
        return false;
    };

    auto off_grid_err = [&](Vec2 p) -> double {
        if (options.grid_um <= 0.0) return 0.0;
        const double ex = std::abs(p.x - std::round(p.x / options.grid_um) * options.grid_um);
        const double ey = std::abs(p.y - std::round(p.y / options.grid_um) * options.grid_um);
        return std::max(ex, ey);
    };

    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        const auto& seg = pcb.segments[i];
        const double len = seg.length_um();
        if (len < options.long_off_grid_min_length_um) continue;

        const Vec2 d = seg.end_um - seg.start_um;
        double ang = std::atan2(std::abs(d.y), std::abs(d.x)) * (180.0 / kPi);
        const double rem = std::fmod(ang, 45.0);
        const double oct_dev = std::min(rem, 45.0 - rem);
        const bool non_octilinear = (oct_dev > options.octilinear_angle_tol_deg);

        const double err_a = off_grid_err(seg.start_um);
        const double err_b = off_grid_err(seg.end_um);
        const bool both_off_grid = (options.grid_um > 0.0) &&
                                   (err_a > options.grid_tolerance_um && err_b > options.grid_tolerance_um) &&
                                   !on_pad_center(seg.net_name, seg.start_um, seg.layer) &&
                                   !on_pad_center(seg.net_name, seg.end_um, seg.layer);

        if (non_octilinear || both_off_grid) {
            HygieneFinding f;
            f.kind = HygieneKind::LongOffGridSegment;
            f.severity = "warning";
            f.net_name = seg.net_name;
            f.layer = seg.layer;
            f.pos_um = (seg.start_um + seg.end_um) * 0.5;
            f.start_um = seg.start_um;
            f.end_um = seg.end_um;
            f.measured_value = non_octilinear ? oct_dev : std::max(err_a, err_b);
            f.threshold_value = non_octilinear ? options.octilinear_angle_tol_deg : options.grid_tolerance_um;
            f.element_index = i;
            if (non_octilinear) {
                f.reason = "long non-octilinear segment (" + format_num(len / 1000.0, 3) + " mm, " +
                           format_num(oct_dev, 2) + " deg off 45-deg grid)";
            } else {
                f.reason = "long off-grid segment (" + format_num(len / 1000.0, 3) + " mm, " +
                           format_num(std::max(err_a, err_b), 1) + " um off " +
                           format_num(options.grid_um, 1) + " um grid)";
            }
            record_finding(report, std::move(f));
        }
    }

    // -----------------------------------------------------------------------
    // D. Awkward pad entries on fine-pitch / rectangular SMD pads
    // -----------------------------------------------------------------------
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_type != "smd" || pad.net_name.empty()) continue;
            if (pad.pad_shape != "rect" && pad.pad_shape != "roundrect" && pad.pad_shape != "oval") {
                continue;
            }
            const double min_dim = std::min(pad.size_um.x, pad.size_um.y);
            const double max_dim = std::max(pad.size_um.x, pad.size_um.y);
            if (min_dim <= kEpsUm) continue;
            const bool check_pad = (min_dim <= options.fine_pitch_pad_width_um) || (max_dim / min_dim >= 1.25);
            if (!check_pad) continue;

            const Shape pad_sh = pad.copper_shape_world();
            const auto sit = segs_by_net.find(pad.net_name);
            if (sit == segs_by_net.end()) continue;

            for (std::size_t sidx : sit->second) {
                const auto& seg = pcb.segments[sidx];
                if (!pad.on_layer(seg.layer) || seg.length_um() <= kEpsUm) continue;
                const bool start_in = dist_point_shape(seg.start_um, pad_sh) <= options.connect_tol_um;
                const bool end_in = dist_point_shape(seg.end_um, pad_sh) <= options.connect_tol_um;
                if (start_in == end_in) continue;  // both inside or both outside

                const Vec2 in_pt = start_in ? seg.start_um : seg.end_um;
                const Vec2 out_pt = start_in ? seg.end_um : seg.start_um;
                const Vec2 dir_world = (out_pt - in_pt) * (1.0 / norm(out_pt - in_pt));
                // Undo pad rotation to inspect direction and entry point in pad-local coordinates.
                const Vec2 dir_local = kicad_rotate(dir_world, -pad.rotation_deg);
                const Vec2 in_local = kicad_rotate(in_pt - pad.position_um, -pad.rotation_deg);

                const double ang_x = std::atan2(std::abs(dir_local.y), std::abs(dir_local.x)) * (180.0 / kPi);
                const double axis_dev = std::min(ang_x, 90.0 - ang_x);
                const bool off_axis = (axis_dev > options.pad_entry_angle_tol_deg);
                const bool corner_entry = (std::abs(in_local.x) > 0.30 * pad.size_um.x &&
                                           std::abs(in_local.y) > 0.30 * pad.size_um.y);

                if (off_axis || corner_entry) {
                    HygieneFinding f;
                    f.kind = HygieneKind::AwkwardPadEntry;
                    f.severity = "warning";
                    f.net_name = pad.net_name;
                    f.layer = seg.layer;
                    f.pos_um = in_pt;
                    f.start_um = seg.start_um;
                    f.end_um = seg.end_um;
                    f.measured_value = axis_dev;
                    f.threshold_value = options.pad_entry_angle_tol_deg;
                    f.reference = pad.footprint_ref + "." + pad.pad_number;
                    f.element_index = sidx;
                    f.reason = off_axis
                                   ? ("off-axis pad entry (" + format_num(axis_dev, 1) +
                                      " deg off pad axis) on SMD pad " + f.reference)
                                   : ("off-center corner pad entry on rectangular SMD pad " + f.reference);
                    record_finding(report, std::move(f));
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // E. Mounting-hole clearance hazards
    // -----------------------------------------------------------------------
    double req_mh_clr = options.mounting_hole_clearance_um;
    if (rules && rules->board_rules.min_hole_clearance_um &&
        *rules->board_rules.min_hole_clearance_um > req_mh_clr) {
        req_mh_clr = *rules->board_rules.min_hole_clearance_um;
    }

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!is_mounting_hole_pad(fp, pad, options.mounting_hole_min_drill_um)) continue;
            const double r_hole = 0.5 * std::max({pad.drill_um, pad.size_um.x, pad.size_um.y});
            if (r_hole <= kEpsUm) continue;
            const std::string ref_label = fp.reference + "." + pad.pad_number;

            for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
                const auto& seg = pcb.segments[i];
                if (!pad.net_name.empty() && seg.net_name == pad.net_name) continue;
                const double edge_dist = dist_point_segment(pad.position_um, seg.start_um, seg.end_um) -
                                         r_hole - 0.5 * seg.width_um;
                if (edge_dist < req_mh_clr - kEpsUm) {
                    HygieneFinding f;
                    f.kind = HygieneKind::MountingHoleClearance;
                    f.severity = "error";
                    f.net_name = seg.net_name;
                    f.layer = seg.layer;
                    f.pos_um = (seg.start_um + seg.end_um) * 0.5;
                    f.start_um = seg.start_um;
                    f.end_um = seg.end_um;
                    f.measured_value = edge_dist;
                    f.threshold_value = req_mh_clr;
                    f.reference = ref_label;
                    f.element_index = i;
                    f.reason = "track clearance to mounting hole " + ref_label + " is " +
                               format_num(edge_dist, 1) + " um (required >= " +
                               format_num(req_mh_clr, 1) + " um)";
                    record_finding(report, std::move(f));
                }
            }

            for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
                const auto& via = pcb.vias[vi];
                if (!pad.net_name.empty() && via.net_name == pad.net_name) continue;
                const double edge_dist = norm(via.position_um - pad.position_um) - r_hole - 0.5 * via.size_um;
                if (edge_dist < req_mh_clr - kEpsUm) {
                    HygieneFinding f;
                    f.kind = HygieneKind::MountingHoleClearance;
                    f.severity = "error";
                    f.net_name = via.net_name;
                    f.layer = via.start_layer;
                    f.pos_um = via.position_um;
                    f.measured_value = edge_dist;
                    f.threshold_value = req_mh_clr;
                    f.reference = ref_label;
                    f.element_index = vi;
                    f.reason = "via clearance to mounting hole " + ref_label + " is " +
                               format_num(edge_dist, 1) + " um (required >= " +
                               format_num(req_mh_clr, 1) + " um)";
                    record_finding(report, std::move(f));
                }
            }

            // Check routed copper arcs against mounting hole. The distance to the arc is exact.
            for (const auto& arc : pcb.arcs) {
                if (!pad.net_name.empty() && arc.net_name == pad.net_name) continue;
                std::vector<double> crossings;
                Vec2 closest;
                const double edge_dist = arc.edge_intersections(pad.position_um, pad.position_um, crossings, &closest) -
                                         r_hole - 0.5 * arc.width_um;
                if (!(edge_dist < req_mh_clr - kEpsUm)) continue;
                HygieneFinding f;
                f.kind = HygieneKind::MountingHoleClearance;
                f.severity = "error";
                f.net_name = arc.net_name;
                f.layer = arc.layer;
                f.pos_um = closest;
                f.start_um = arc.start_um;
                f.end_um = arc.end_um;
                f.measured_value = edge_dist;
                f.threshold_value = req_mh_clr;
                f.reference = ref_label;
                f.element_index = arc.top_level_index;
                f.reason = "arc track clearance to mounting hole " + ref_label + " is " +
                           format_num(edge_dist, 1) + " um (required >= " +
                           format_num(req_mh_clr, 1) + " um)";
                record_finding(report, std::move(f));
            }

            // Check other copper pads against mounting hole.
            std::size_t other_pad_seq = 0;
            for (const auto& ofp : pcb.footprints) {
                for (const auto& opad : ofp.pads) {
                    const std::size_t pidx = other_pad_seq++;
                    if (&opad == &pad || opad.pad_type == "np_thru_hole") continue;
                    if (!pad.net_name.empty() && opad.net_name == pad.net_name) continue;
                    const double edge_dist =
                        dist_point_shape(pad.position_um, opad.copper_shape_world()) - r_hole;
                    if (edge_dist < req_mh_clr - kEpsUm) {
                        HygieneFinding f;
                        f.kind = HygieneKind::MountingHoleClearance;
                        f.severity = "error";
                        f.net_name = opad.net_name;
                        f.layer = opad.copper_layers.empty() ? "F.Cu" : opad.copper_layers.front();
                        f.pos_um = opad.position_um;
                        f.measured_value = edge_dist;
                        f.threshold_value = req_mh_clr;
                        f.reference = ref_label + " vs " + ofp.reference + "." + opad.pad_number;
                        f.element_index = pidx;
                        f.reason = "pad " + ofp.reference + "." + opad.pad_number +
                                   " clearance to mounting hole " + ref_label + " is " +
                                   format_num(edge_dist, 1) + " um (required >= " +
                                   format_num(req_mh_clr, 1) + " um)";
                        record_finding(report, std::move(f));
                    }
                }
            }

            // Check non-keepout filled copper zones against mounting hole.
            std::size_t mh_zone_seq = 0;
            for (const auto& z : pcb.zones) {
                if (z.is_keepout) continue;
                for (const auto& poly : z.filled_polygons) {
                    const std::size_t zidx = mh_zone_seq++;
                    if (poly.pts_um.size() < 3) continue;
                    if (!pad.net_name.empty() && poly.net_name == pad.net_name) continue;
                    const Shape zsh = Shape::polygon(poly.pts_um);
                    const double edge_dist = dist_point_shape(pad.position_um, zsh) - r_hole;
                    if (edge_dist < req_mh_clr - kEpsUm) {
                        HygieneFinding f;
                        f.kind = HygieneKind::MountingHoleClearance;
                        f.severity = "error";
                        f.net_name = poly.net_name;
                        f.layer = poly.layer;
                        f.pos_um = pad.position_um;
                        f.measured_value = edge_dist;
                        f.threshold_value = req_mh_clr;
                        f.reference = ref_label;
                        f.element_index = zidx;
                        f.reason = "zone copper clearance to mounting hole " + ref_label + " is " +
                                   format_num(edge_dist, 1) + " um (required >= " +
                                   format_num(req_mh_clr, 1) + " um)";
                        record_finding(report, std::move(f));
                    }
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // E2. Fiducial pad copper & solder-mask clearance hazards (Plan item 1107)
    // -----------------------------------------------------------------------
    {
        double board_min_cu_clr = 0.0;
        if (rules) {
            if (rules->board_rules.min_clearance_um && *rules->board_rules.min_clearance_um > 0.0) {
                board_min_cu_clr = std::max(board_min_cu_clr, *rules->board_rules.min_clearance_um);
            }
            if (const auto* def_nc = rules->find_net_class("Default");
                def_nc && def_nc->clearance_um && *def_nc->clearance_um > 0.0) {
                board_min_cu_clr = std::max(board_min_cu_clr, *def_nc->clearance_um);
            }
        }
        const double board_sm_to_cu = pcb.solder_mask_to_copper_clearance_um;

        auto is_fiducial_audit_pad = [](const KiCadFootprint& fp, const KiCadPad& pad) -> bool {
            if (pad.pad_type == "np_thru_hole") return false;
            if (pad.is_global_fiducial() || pad.is_local_fiducial()) return true;
            if (!pad.net_name.empty()) return false;
            const std::string fp_low = to_lower_ascii(fp.library_id);
            const std::string ref_low = to_lower_ascii(fp.reference);
            if (fp_low.find("fiducial") != std::string::npos) return true;
            return ref_low.rfind("fid", 0) == 0 &&
                   (ref_low.size() == 3 || std::isdigit(static_cast<unsigned char>(ref_low[3])) ||
                    ref_low[3] == '_' || ref_low[3] == '-');
        };

        std::optional<std::vector<KiCadSegment>> cached_arc_segs;
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (!is_fiducial_audit_pad(fp, pad)) continue;
                if (pad.copper_layers.empty()) continue;
                if (!cached_arc_segs) {
                    cached_arc_segs = extract_routed_copper_arc_segments(pcb, true);
                }

                const double custom_cu_clr = pad.effective_clearance_um(fp).value_or(0.0);
                const double req_cu_clr = std::max(board_min_cu_clr, custom_cu_clr);
                const std::optional<double> custom_sm = pad.effective_solder_mask_margin_um(fp);
                const double sm_margin = custom_sm.value_or(pcb.pad_to_mask_clearance_um);
                const bool check_f_mask = !fp.allow_soldermask_bridges && pad.has_mask_layer("F.Mask") &&
                                          (sm_margin > 0.0 || board_sm_to_cu > 0.0);
                const bool check_b_mask = !fp.allow_soldermask_bridges && pad.has_mask_layer("B.Mask") &&
                                          (sm_margin > 0.0 || board_sm_to_cu > 0.0);
                const double req_mask_clr = std::max(0.0, sm_margin + board_sm_to_cu);
                if (req_cu_clr <= kEpsUm && !(req_mask_clr > kEpsUm && (check_f_mask || check_b_mask))) {
                    continue;
                }

                const Shape pad_shape = pad.copper_shape_world();
                const std::string ref_label =
                    pad.pad_number.empty() ? fp.reference : (fp.reference + "." + pad.pad_number);

                auto check_item = [&](const std::string& kind_name, const std::string& net_name,
                                      const std::string& layer, const Shape& item_shape, Vec2 pos_um,
                                      std::optional<Vec2> start_um, std::optional<Vec2> end_um,
                                      std::size_t elem_idx, const std::string& elem_uuid) {
                    if (!pad.on_layer(layer)) return;
                    if (!pad.net_name.empty() && net_name == pad.net_name) return;
                    const double edge_dist = dist_shape_shape(pad_shape, item_shape);
                    const bool mask_applies =
                        (layer == "F.Cu" && check_f_mask) || (layer == "B.Cu" && check_b_mask);
                    const double eff_mask_req = mask_applies ? req_mask_clr : 0.0;
                    const bool cu_bad = req_cu_clr > kEpsUm && edge_dist < req_cu_clr - kEpsUm;
                    const bool mask_bad = eff_mask_req > kEpsUm && edge_dist < eff_mask_req - kEpsUm;
                    if (!cu_bad && !mask_bad) return;

                    const bool report_cu = cu_bad && (req_cu_clr >= eff_mask_req || !mask_bad);
                    const double req = report_cu ? req_cu_clr : eff_mask_req;
                    HygieneFinding f;
                    f.kind = HygieneKind::FiducialClearance;
                    f.severity = "error";
                    f.net_name = net_name;
                    f.layer = layer;
                    f.pos_um = pos_um;
                    f.start_um = start_um;
                    f.end_um = end_um;
                    f.measured_value = edge_dist;
                    f.threshold_value = req;
                    f.reference = ref_label;
                    f.element_index = elem_idx;
                    f.element_uuid = elem_uuid;
                    f.partner_uuid = pad.uuid;
                    f.reason = kind_name + (report_cu ? " copper clearance to fiducial "
                                                      : " solder-mask clearance to fiducial ") +
                               ref_label + " on " + layer + " is " + format_num(edge_dist, 1) +
                               " um (required >= " + format_num(req, 1) + " um)";
                    record_finding(report, std::move(f));
                };

                for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
                    const auto& seg = pcb.segments[i];
                    check_item("track", seg.net_name, seg.layer,
                               Shape::capsule(seg.start_um, seg.end_um, 0.5 * seg.width_um),
                               (seg.start_um + seg.end_um) * 0.5, seg.start_um, seg.end_um, i, seg.uuid);
                }
                for (const auto& aseg : *cached_arc_segs) {
                    check_item("arc", aseg.net_name, aseg.layer,
                               Shape::capsule(aseg.start_um, aseg.end_um, 0.5 * aseg.width_um),
                               (aseg.start_um + aseg.end_um) * 0.5, aseg.start_um, aseg.end_um,
                               aseg.top_level_index, aseg.uuid);
                }
                for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
                    const auto& via = pcb.vias[vi];
                    const Shape vsh = Shape::circle(via.position_um, 0.5 * via.size_um);
                    for (const auto& cl : pad.copper_layers) {
                        if (!via.spans_layer(cl)) continue;
                        check_item("via", via.net_name, cl, vsh, via.position_um, std::nullopt,
                                   std::nullopt, vi, via.uuid);
                    }
                }
                std::size_t other_pad_seq = 0;
                for (const auto& ofp : pcb.footprints) {
                    for (const auto& opad : ofp.pads) {
                        const std::size_t pidx = other_pad_seq++;
                        if (&opad == &pad || opad.pad_type == "np_thru_hole") continue;
                        const Shape osh = opad.copper_shape_world();
                        for (const auto& cl : pad.copper_layers) {
                            if (!opad.on_layer(cl)) continue;
                            check_item("pad " + ofp.reference + "." + opad.pad_number, opad.net_name, cl,
                                       osh, opad.position_um, std::nullopt, std::nullopt, pidx, opad.uuid);
                        }
                    }
                }
                std::size_t zone_seq = 0;
                for (const auto& z : pcb.zones) {
                    if (z.is_keepout) continue;
                    for (const auto& poly : z.filled_polygons) {
                        const std::size_t zidx = zone_seq++;
                        if (poly.pts_um.size() < 3) continue;
                        check_item("zone", poly.net_name, poly.layer, Shape::polygon(poly.pts_um),
                                   pad.position_um, std::nullopt, std::nullopt, zidx, z.uuid);
                    }
                }
            }
        }
    }

    // -----------------------------------------------------------------------
    // F. Solder-mask openings (explicit graphics + generated pad/via openings) & silkscreen hazards
    // -----------------------------------------------------------------------
    const std::vector<BoardGraphicShape> graphics = extract_mask_and_silk_graphics(pcb);

    // Parse board default solder-mask expansion and per-pad/per-via generated mask openings from pcb.root.
    struct GeneratedMaskOpening {
        std::string layer;      // "F.Mask" or "B.Mask"
        std::string kind_name;  // "pad" or "via"
        std::string net_name;
        std::string label;
        std::string uuid;
        Vec2 pos_um;
        std::vector<Shape> shapes;  // exact base copper shapes
        double margin_um = 0.0;     // effective solder-mask expansion (>= 0 expands outward)
        Box expanded_bbox;
        std::size_t element_index = 0;
        std::size_t footprint_index = static_cast<std::size_t>(-1);
        bool allow_bridges = false;
    };
    double board_mask_margin_um = 0.0;
    double board_mask_min_width_um = 0.0;
    if (pcb.root.is_list) {
        if (const auto* setup = pcb.root.find("setup")) {
            if (const auto* pmc = setup->find("pad_to_mask_clearance"); pmc && pmc->size() >= 2) {
                const double v = pmc->number_at(1) * 1000.0;
                if (std::isfinite(v)) board_mask_margin_um = v;
            }
            if (const auto* smw = setup->find("solder_mask_min_width"); smw && smw->size() >= 2) {
                const double v = smw->number_at(1) * 1000.0;
                if (std::isfinite(v) && v >= 0.0) board_mask_min_width_um = v;
            }
        }
    }
    const double mask_bridge_limit_um =
        options.use_board_mask_min_width
            ? std::max(0.0, options.board_solder_mask_min_width_um.value_or(board_mask_min_width_um))
            : options.solder_mask_clearance_um;
    auto mask_gap_violates = [&](double gap_um) {
        if (options.use_board_mask_min_width && mask_bridge_limit_um <= kEpsUm) {
            return gap_um <= kZeroGap;
        }
        return gap_um < mask_bridge_limit_um - kEpsUm;
    };
    auto fp_allows_mask_bridges = [](const KiCadSExpr* fp_node) {
        if (!fp_node) return false;
        if (const auto* attr = fp_node->find("attr")) {
            for (const auto& a : attr->items) {
                if (a.atom == "allow_soldermask_bridges") return true;
            }
        }
        const auto* allow = fp_node->find("allow_soldermask_bridges");
        return allow && (allow->size() == 1 || allow->atom_at(1) == "yes" || allow->atom_at(1) == "true");
    };
    const auto exact_pads = detail::exact_pad_geometry(pcb);
    std::set<std::string> allow_bridge_fp_refs;
    std::vector<GeneratedMaskOpening> f_gen_masks;
    std::vector<GeneratedMaskOpening> b_gen_masks;
    {
        auto add_gen = [&](const std::string& mask_layer, std::string kind_name, std::string net_name,
                           std::string label, std::string uuid, Vec2 pos, std::vector<Shape> shapes,
                           double margin, std::size_t idx, std::size_t fp_idx, bool allow_br) {
            Box bb;
            for (const auto& sh : shapes) bb.add(sh.bbox());
            bb = bb.inflated(std::max(0.0, margin));
            GeneratedMaskOpening g{mask_layer, std::move(kind_name), std::move(net_name),
                                   std::move(label), std::move(uuid), pos, std::move(shapes),
                                   margin, bb, idx, fp_idx, allow_br};
            if (mask_layer == "F.Mask") f_gen_masks.push_back(std::move(g));
            else b_gen_masks.push_back(std::move(g));
        };

        std::size_t pad_seq_gen = 0;
        for (std::size_t fpi = 0; fpi < pcb.footprints.size(); ++fpi) {
            const auto& fp = pcb.footprints[fpi];
            const KiCadSExpr* fp_node =
                (pcb.root.is_list && fp.top_level_index > 0 && fp.top_level_index < pcb.root.size())
                    ? &pcb.root.items[fp.top_level_index]
                    : nullptr;
            const bool allow_br = fp_allows_mask_bridges(fp_node);
            if (allow_br && !fp.reference.empty()) allow_bridge_fp_refs.insert(fp.reference);
            std::vector<const KiCadSExpr*> pad_nodes;
            if (fp_node) pad_nodes = fp_node->find_all("pad");
            double fp_mask_margin = board_mask_margin_um;
            if (fp_node) {
                if (const auto* sm = fp_node->find("solder_mask_margin"); sm && sm->size() >= 2) {
                    const double v = sm->number_at(1) * 1000.0;
                    if (std::isfinite(v)) fp_mask_margin = v;
                }
            }
            for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
                const std::size_t pidx = pad_seq_gen++;
                const auto& p = fp.pads[pi];
                if (p.pad_type == "np_thru_hole") continue;
                bool has_f_mask = false;
                bool has_b_mask = false;
                double pad_margin = fp_mask_margin;
                if (pi < pad_nodes.size()) {
                    const KiCadSExpr* pn = pad_nodes[pi];
                    if (const auto* ln = pn->find("layers")) {
                        for (std::size_t li = 1; li < ln->size(); ++li) {
                            const std::string& tok = ln->atom_at(li);
                            if (tok == "F.Mask") has_f_mask = true;
                            else if (tok == "B.Mask") has_b_mask = true;
                            else if (tok == "*.Mask" || tok == "F&B.Mask") {
                                has_f_mask = true;
                                has_b_mask = true;
                            }
                        }
                    }
                    if (const auto* sm = pn->find("solder_mask_margin"); sm && sm->size() >= 2) {
                        const double v = sm->number_at(1) * 1000.0;
                        if (std::isfinite(v)) pad_margin = v;
                    }
                }
                if (!has_f_mask && !has_b_mask) continue;
                std::vector<Shape> shapes;
                if (const auto it = exact_pads.find(&p); it != exact_pads.end() && !it->second.shapes.empty()) {
                    shapes = it->second.shapes;
                } else {
                    shapes.push_back(p.copper_shape_world());
                }
                const std::string lbl = fp.reference + "." + p.pad_number;
                if (has_f_mask) {
                    add_gen("F.Mask", "pad", p.net_name, lbl, p.uuid, p.position_um, shapes,
                            pad_margin, pidx, fpi, allow_br);
                }
                if (has_b_mask) {
                    add_gen("B.Mask", "pad", p.net_name, lbl, p.uuid, p.position_um, std::move(shapes),
                            pad_margin, pidx, fpi, allow_br);
                }
            }
        }
        for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
            const auto& v = pcb.vias[vi];
            const bool on_f = v.spans_layer("F.Cu");
            const bool on_b = v.spans_layer("B.Cu");
            if (!on_f && !on_b) continue;
            const auto protection = pcb.effective_protection(v);
            double via_margin = board_mask_margin_um;
            if (pcb.root.is_list && v.top_level_index > 0 && v.top_level_index < pcb.root.size()) {
                const KiCadSExpr& vn = pcb.root.items[v.top_level_index];
                if (const auto* sm = vn.find("solder_mask_margin"); sm && sm->size() >= 2) {
                    const double val = sm->number_at(1) * 1000.0;
                    if (std::isfinite(val)) via_margin = val;
                }
            }
            const bool open_f = on_f && protection.tent_front == ViaFeature::No;
            const bool open_b = on_b && protection.tent_back == ViaFeature::No;
            if (!open_f && !open_b) continue;
            std::vector<Shape> shapes{Shape::circle(v.position_um, 0.5 * v.size_um)};
            const std::string lbl = "via#" + std::to_string(vi);
            if (open_f) {
                add_gen("F.Mask", "via", v.net_name, lbl, v.uuid, v.position_um, shapes,
                        via_margin, vi, static_cast<std::size_t>(-1), false);
            }
            if (open_b) {
                add_gen("B.Mask", "via", v.net_name, lbl, v.uuid, v.position_um, std::move(shapes),
                        via_margin, vi, static_cast<std::size_t>(-1), false);
            }
        }
    }

    if (!graphics.empty() || !f_gen_masks.empty() || !b_gen_masks.empty()) {
        // Precompute outer-face copper items (segments, pads, vias, filled zones) for mask & silk checks.
        struct PadFaceEntry {
            const KiCadPad* pad = nullptr;
            Shape shape;
            Box bbox;
        };
        struct FaceCopperItem {
            std::string kind_name;  // "track", "pad", "via", "zone"
            std::string net_name;
            std::string uuid;
            Vec2 pos_um;
            std::optional<Vec2> start_um;
            std::optional<Vec2> end_um;
            Shape shape;
            Box bbox;
            std::size_t element_index = 0;
        };
        std::vector<PadFaceEntry> f_cu_pads;
        std::vector<PadFaceEntry> b_cu_pads;
        std::vector<FaceCopperItem> f_cu_copper;
        std::vector<FaceCopperItem> b_cu_copper;

        for (std::size_t si = 0; si < pcb.segments.size(); ++si) {
            const auto& seg = pcb.segments[si];
            if (seg.layer != "F.Cu" && seg.layer != "B.Cu") continue;
            Shape sh = Shape::capsule(seg.start_um, seg.end_um, 0.5 * seg.width_um);
            Box bb = sh.bbox();
            FaceCopperItem item{"track", seg.net_name, seg.uuid, (seg.start_um + seg.end_um) * 0.5,
                                seg.start_um, seg.end_um, std::move(sh), bb, si};
            if (seg.layer == "F.Cu") f_cu_copper.push_back(std::move(item));
            else b_cu_copper.push_back(std::move(item));
        }
        for (const auto& aseg : extract_routed_copper_arc_segments(pcb, true)) {
            if (aseg.layer != "F.Cu" && aseg.layer != "B.Cu") continue;
            Shape sh = Shape::capsule(aseg.start_um, aseg.end_um, 0.5 * aseg.width_um);
            Box bb = sh.bbox();
            FaceCopperItem item{"arc", aseg.net_name, aseg.uuid, (aseg.start_um + aseg.end_um) * 0.5,
                                aseg.start_um, aseg.end_um, std::move(sh), bb, aseg.top_level_index};
            if (aseg.layer == "F.Cu") f_cu_copper.push_back(std::move(item));
            else b_cu_copper.push_back(std::move(item));
        }
        std::size_t pad_seq = 0;
        for (const auto& fp : pcb.footprints) {
            for (const auto& p : fp.pads) {
                const std::size_t pidx = pad_seq++;
                if (p.pad_type == "np_thru_hole") continue;
                const bool on_f = p.on_layer("F.Cu");
                const bool on_b = p.on_layer("B.Cu");
                if (!on_f && !on_b) continue;
                Shape sh = p.copper_shape_world();
                Box bb = sh.bbox();
                if (on_f) {
                    f_cu_pads.push_back({&p, sh, bb});
                    f_cu_copper.push_back({"pad", p.net_name, p.uuid, p.position_um, std::nullopt, std::nullopt,
                                           sh, bb, pidx});
                }
                if (on_b) {
                    b_cu_pads.push_back({&p, sh, bb});
                    b_cu_copper.push_back({"pad", p.net_name, p.uuid, p.position_um, std::nullopt, std::nullopt,
                                           std::move(sh), bb, pidx});
                }
            }
        }
        for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
            const auto& v = pcb.vias[vi];
            const bool on_f = v.spans_layer("F.Cu");
            const bool on_b = v.spans_layer("B.Cu");
            if (!on_f && !on_b) continue;
            Shape sh = Shape::circle(v.position_um, 0.5 * v.size_um);
            Box bb = sh.bbox();
            if (on_f) {
                f_cu_copper.push_back({"via", v.net_name, v.uuid, v.position_um, std::nullopt, std::nullopt,
                                       sh, bb, vi});
            }
            if (on_b) {
                b_cu_copper.push_back({"via", v.net_name, v.uuid, v.position_um, std::nullopt, std::nullopt,
                                       std::move(sh), bb, vi});
            }
        }
        std::size_t zone_seq = 0;
        for (const auto& z : pcb.zones) {
            if (z.is_keepout) continue;
            for (const auto& poly : z.filled_polygons) {
                const std::size_t zidx = zone_seq++;
                if (poly.pts_um.size() < 3) continue;
                if (poly.layer != "F.Cu" && poly.layer != "B.Cu") continue;
                Shape sh = Shape::polygon(poly.pts_um);
                Box bb = sh.bbox();
                Vec2 mid{0.5 * (bb.x0 + bb.x1), 0.5 * (bb.y0 + bb.y1)};
                FaceCopperItem item{"zone", poly.net_name, z.uuid, mid, std::nullopt, std::nullopt,
                                    std::move(sh), bb, zidx};
                if (poly.layer == "F.Cu") f_cu_copper.push_back(std::move(item));
                else b_cu_copper.push_back(std::move(item));
            }
        }

        for (std::size_t gi = 0; gi < graphics.size(); ++gi) {
            const auto& g = graphics[gi];
            if (g.shapes.empty()) continue;
            if (g.layer == "F.Mask" || g.layer == "B.Mask") {
                if (options.ignore_solder_mask_bridge) continue;
                if (options.use_board_mask_min_width) {
                    const auto colon = g.label.find(':');
                    if (colon != std::string::npos &&
                        allow_bridge_fp_refs.contains(g.label.substr(0, colon))) {
                        continue;
                    }
                }
                const std::string cu_layer = (g.layer == "F.Mask") ? "F.Cu" : "B.Cu";
                const auto& face_copper = (g.layer == "F.Mask") ? f_cu_copper : b_cu_copper;
                const Box test_box = g.bbox.inflated(mask_bridge_limit_um + 10.0);
                std::set<std::string> exposed_nets;
                std::vector<std::pair<std::size_t, double>> hits;

                for (std::size_t ci = 0; ci < face_copper.size(); ++ci) {
                    const auto& item = face_copper[ci];
                    if (item.bbox.x1 < test_box.x0 || item.bbox.x0 > test_box.x1 ||
                        item.bbox.y1 < test_box.y0 || item.bbox.y0 > test_box.y1) {
                        continue;
                    }
                    const double dist = dist_shape_to_graphic(item.shape, g);
                    if (mask_gap_violates(dist)) {
                        if (!item.net_name.empty()) exposed_nets.insert(item.net_name);
                        hits.emplace_back(ci, dist);
                    }
                }
                const bool multi_net_bridge = (exposed_nets.size() >= 2);
                if (options.use_board_mask_min_width && !multi_net_bridge) continue;
                for (const auto& [ci, dist] : hits) {
                    const auto& item = face_copper[ci];
                    HygieneFinding f;
                    f.kind = HygieneKind::SolderMaskHazard;
                    f.severity = "error";
                    f.net_name = item.net_name;
                    f.layer = g.layer;
                    f.pos_um = item.pos_um;
                    f.start_um = item.start_um;
                    f.end_um = item.end_um;
                    f.measured_value = dist;
                    f.threshold_value = mask_bridge_limit_um;
                    f.reference = g.label;
                    f.element_index = item.element_index;
                    f.element_uuid = item.uuid;
                    f.reason = multi_net_bridge
                                   ? ("solder-mask bridge hazard: opening " + g.label +
                                      " exposes multiple nets on " + cu_layer + " (" + item.kind_name + ")")
                                   : ("copper " + item.kind_name + " clearance to solder-mask opening " +
                                      g.label + " is " + format_num(dist, 1) + " um (required >= " +
                                      format_num(mask_bridge_limit_um, 1) + " um)");
                    record_finding(report, std::move(f));
                }
            } else if (g.layer == "F.SilkS" || g.layer == "B.SilkS") {
                const auto& face_pads = (g.layer == "F.SilkS") ? f_cu_pads : b_cu_pads;
                const Box test_box = g.bbox.inflated(options.silkscreen_pad_clearance_um + 10.0);
                for (const auto& pe : face_pads) {
                    if (pe.bbox.x1 < test_box.x0 || pe.bbox.x0 > test_box.x1 ||
                        pe.bbox.y1 < test_box.y0 || pe.bbox.y0 > test_box.y1) {
                        continue;
                    }
                    const double dist = dist_shape_to_graphic(pe.shape, g);
                    if (dist < options.silkscreen_pad_clearance_um - kEpsUm) {
                        HygieneFinding f;
                        f.kind = HygieneKind::SilkscreenHazard;
                        f.severity = "warning";
                        f.net_name = pe.pad->net_name;
                        f.layer = g.layer;
                        f.pos_um = pe.pad->position_um;
                        f.measured_value = dist;
                        f.threshold_value = options.silkscreen_pad_clearance_um;
                        f.reference = g.label + " vs " + pe.pad->footprint_ref + "." + pe.pad->pad_number;
                        f.element_index = gi;
                        f.reason = "silkscreen " + g.label + " clearance to pad " + pe.pad->footprint_ref +
                                   "." + pe.pad->pad_number + " is " + format_num(dist, 1) +
                                   " um (required >= " + format_num(options.silkscreen_pad_clearance_um, 1) + " um)";
                        record_finding(report, std::move(f));
                    }
                }
            }
        }

        // Check generated pad & via solder-mask openings for different-net solder-mask bridges
        // (both opening-to-opening overlap/sliver and opening exposing different-net copper).
        auto shapes_min_dist = [](const std::vector<Shape>& a_shapes, const std::vector<Shape>& b_shapes) {
            double best = std::numeric_limits<double>::infinity();
            for (const auto& sa : a_shapes) {
                for (const auto& sb : b_shapes) {
                    best = std::min(best, dist_shape_shape(sa, sb));
                }
            }
            return best;
        };
        auto shapes_dist_to_one = [](const std::vector<Shape>& a_shapes, const Shape& sb) {
            double best = std::numeric_limits<double>::infinity();
            for (const auto& sa : a_shapes) {
                best = std::min(best, dist_shape_shape(sa, sb));
            }
            return best;
        };
        auto check_generated_mask_face = [&](const std::string& mask_layer,
                                             const std::string& cu_layer,
                                             const std::vector<GeneratedMaskOpening>& openings,
                                             const std::vector<FaceCopperItem>& face_copper) {
            if (options.ignore_solder_mask_bridge && !fab) return;
            auto* row = fab ? fab->find(cu_layer) : nullptr;
            const double bridge = row ? row->mask_bridge.preferred_um() : 0;
            const double query_pad = std::max(bridge, mask_bridge_limit_um) + 1.0;
            for (std::size_t a = 0; a < openings.size(); ++a) {
                const auto& oa = openings[a];
                for (std::size_t b = a + 1; b < openings.size(); ++b) {
                    const auto& ob = openings[b];
                    if (oa.net_name == ob.net_name) continue;
                    if (oa.allow_bridges && ob.allow_bridges &&
                        oa.footprint_index != static_cast<std::size_t>(-1) &&
                        oa.footprint_index == ob.footprint_index) {
                        continue;
                    }
                    if (row) row->mask_required = true;
                    const Box ta = oa.expanded_bbox.inflated(query_pad);
                    if (ob.expanded_bbox.x1 < ta.x0 || ob.expanded_bbox.x0 > ta.x1 ||
                        ob.expanded_bbox.y1 < ta.y0 || ob.expanded_bbox.y0 > ta.y1) {
                        continue;
                    }
                    const double dam_um = shapes_min_dist(oa.shapes, ob.shapes) - oa.margin_um - ob.margin_um;
                    if (bridge > 0 && dam_um < bridge - kEpsUm) {
                        const auto pos = (oa.pos_um + ob.pos_um) * 0.5;
                        fab->mask_findings.push_back({"below_min_mask_bridge", "hard_limit", mask_layer,
                            pos.x, pos.y, dam_um, bridge, "", oa.label, ob.label,
                            "The mask strip between the openings is below the supplier minimum"});
                    }
                    if (!options.ignore_solder_mask_bridge && mask_gap_violates(dam_um)) {
                        HygieneFinding f;
                        f.kind = HygieneKind::SolderMaskHazard;
                        f.severity = "error";
                        f.net_name = oa.net_name;
                        f.layer = mask_layer;
                        f.pos_um = (oa.pos_um + ob.pos_um) * 0.5;
                        f.measured_value = dam_um;
                        f.threshold_value = mask_bridge_limit_um;
                        f.reference = oa.label + " vs " + ob.label;
                        f.element_index = oa.element_index;
                        f.element_uuid = oa.uuid;
                        f.partner_uuid = ob.uuid;
                        f.reason = "solder-mask bridge hazard: generated " + oa.kind_name + "/" + ob.kind_name +
                                   " mask openings (" + oa.label + " vs " + ob.label + ") on " + cu_layer +
                                   " have " + format_num(dam_um, 1) + " um mask dam (required >= " +
                                   format_num(mask_bridge_limit_um, 1) + " um)";
                        record_finding(report, std::move(f));
                    }
                }
                if (options.ignore_solder_mask_bridge) continue;
                const Box test_box = oa.expanded_bbox.inflated(mask_bridge_limit_um + 1.0);
                for (const auto& item : face_copper) {
                    if (item.kind_name == "pad" || item.kind_name == "via") continue;
                    if (item.net_name == oa.net_name) continue;
                    if (item.bbox.x1 < test_box.x0 || item.bbox.x0 > test_box.x1 ||
                        item.bbox.y1 < test_box.y0 || item.bbox.y0 > test_box.y1) {
                        continue;
                    }
                    const double dist = shapes_dist_to_one(oa.shapes, item.shape) - oa.margin_um;
                    if (mask_gap_violates(dist)) {
                        HygieneFinding f;
                        f.kind = HygieneKind::SolderMaskHazard;
                        f.severity = "error";
                        f.net_name = item.net_name;
                        f.layer = mask_layer;
                        f.pos_um = item.pos_um;
                        f.start_um = item.start_um;
                        f.end_um = item.end_um;
                        f.measured_value = dist;
                        f.threshold_value = mask_bridge_limit_um;
                        f.reference = oa.label;
                        f.element_index = item.element_index;
                        f.element_uuid = oa.uuid;
                        f.partner_uuid = item.uuid;
                        f.reason = "solder-mask bridge hazard: generated " + oa.kind_name + " mask opening " +
                                   oa.label + " exposes different-net " + item.kind_name + " on " + cu_layer +
                                   " (clearance " + format_num(dist, 1) + " um, required >= " +
                                   format_num(mask_bridge_limit_um, 1) + " um)";
                        record_finding(report, std::move(f));
                    }
                }
            }
        };
        if (!f_gen_masks.empty()) check_generated_mask_face("F.Mask", "F.Cu", f_gen_masks, f_cu_copper);
        if (!b_gen_masks.empty()) check_generated_mask_face("B.Mask", "B.Cu", b_gen_masks, b_cu_copper);
    }

    // 11. Silkscreen text and graphic checks: height, line width, under-body, two reading directions,
    // and one summary line for board name and revision readability (plan item 337).
    {
        struct PartBodyBox {
            std::string ref;
            std::string silk_layer;  // "F.SilkS" or "B.SilkS"
            Box bbox_um;
        };
        std::vector<PartBodyBox> part_bodies;
        if (pcb.root.is_list) {
            for (const auto& fp : pcb.footprints) {
                if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
                const KiCadSExpr& fp_node = pcb.root.items[fp.top_level_index];
                const bool on_back = (fp.layer == "B.Cu");
                const std::string fab_layer = on_back ? "B.Fab" : "F.Fab";
                const std::string crtyd_layer = on_back ? "B.CrtYd" : "F.CrtYd";
                const std::string silk_layer = on_back ? "B.SilkS" : "F.SilkS";

                Box fab_bb;
                Box crtyd_bb;
                for (std::size_t ci = 1; ci < fp_node.size(); ++ci) {
                    const KiCadSExpr& ch = fp_node.items[ci];
                    if (!ch.is_list) continue;
                    const std::string& h = ch.head();
                    if (h != "fp_line" && h != "fp_rect" && h != "fp_poly" && h != "fp_circle") continue;
                    const auto* ln = ch.find("layer");
                    if (!ln || ln->size() < 2) continue;
                    const std::string lay = ln->atom_at(1);
                    Box* target_bb = (lay == fab_layer) ? &fab_bb : (lay == crtyd_layer ? &crtyd_bb : nullptr);
                    if (!target_bb) continue;
                    auto add_local_pt = [&](double lx_mm, double ly_mm) {
                        const Vec2 w = fp.position_um + kicad_rotate(Vec2{lx_mm * 1000.0, ly_mm * 1000.0}, fp.rotation_deg);
                        target_bb->add(w);
                    };
                    if (h == "fp_line" || h == "fp_rect") {
                        const auto* sn = ch.find("start");
                        const auto* en = ch.find("end");
                        if (sn && en && sn->size() >= 3 && en->size() >= 3) {
                            const double x0 = sn->number_at(1), y0 = sn->number_at(2);
                            const double x1 = en->number_at(1), y1 = en->number_at(2);
                            add_local_pt(x0, y0);
                            add_local_pt(x1, y1);
                            if (h == "fp_rect") {
                                add_local_pt(x0, y1);
                                add_local_pt(x1, y0);
                            }
                        }
                    } else if (h == "fp_circle") {
                        const auto* cn = ch.find("center");
                        const auto* en = ch.find("end");
                        if (cn && en && cn->size() >= 3 && en->size() >= 3) {
                            const Vec2 c{cn->number_at(1) * 1000.0, cn->number_at(2) * 1000.0};
                            const Vec2 e{en->number_at(1) * 1000.0, en->number_at(2) * 1000.0};
                            const double r = norm(e - c);
                            const Vec2 wc = fp.position_um + kicad_rotate(c, fp.rotation_deg);
                            target_bb->add(Box{wc.x - r, wc.y - r, wc.x + r, wc.y + r});
                        }
                    } else if (h == "fp_poly") {
                        if (const auto* pts = ch.find("pts")) {
                            for (const auto* xy : pts->find_all("xy")) {
                                if (xy->size() >= 3) add_local_pt(xy->number_at(1), xy->number_at(2));
                            }
                        }
                    }
                }
                const Box chosen = !fab_bb.empty() ? fab_bb : crtyd_bb;
                if (!chosen.empty()) {
                    part_bodies.push_back({fp.reference, silk_layer, chosen});
                }
            }
        }

        auto is_hidden_text = [](const KiCadSExpr& node) -> bool {
            if (const auto* hn = node.find("hide")) {
                if (hn->size() == 1 || hn->atom_at(1) == "yes" || hn->atom_at(1) == "true") return true;
            }
            if (const auto* eff = node.find("effects")) {
                if (const auto* eh = eff->find("hide")) {
                    if (eh->size() == 1 || eh->atom_at(1) == "yes" || eh->atom_at(1) == "true") return true;
                }
            }
            for (std::size_t k = 1; k < node.size(); ++k) {
                if (!node.items[k].is_list && node.items[k].atom == "hide") return true;
            }
            return false;
        };

        auto extract_text_height_um = [](const KiCadSExpr& node) -> std::optional<double> {
            const auto* eff = node.find("effects");
            if (!eff) return std::nullopt;
            const auto* font = eff->find("font");
            if (!font) return std::nullopt;
            const auto* sz = font->find("size");
            if (!sz || sz->size() < 3) return std::nullopt;
            const double h_mm = sz->number_at(1);
            const double w_mm = sz->number_at(2);
            const double eff_mm = (h_mm > 0.0 && w_mm > 0.0) ? std::min(h_mm, w_mm) : std::max(h_mm, w_mm);
            if (!(eff_mm > 0.0) || !std::isfinite(eff_mm)) return std::nullopt;
            return eff_mm * 1000.0;
        };

        auto extract_text_thickness_um = [&](const KiCadSExpr& node) -> std::optional<double> {
            const auto* eff = node.find("effects");
            if (!eff) return std::nullopt;
            const auto* font = eff->find("font");
            if (!font) return std::nullopt;
            if (const auto* th = font->find("thickness"); th && th->size() >= 2) {
                const double t_mm = th->number_at(1);
                if (std::isfinite(t_mm) && t_mm >= 0.0) return t_mm * 1000.0;
            }
            if (const auto h_um = extract_text_height_um(node); h_um.has_value()) {
                return 0.15 * (*h_um);
            }
            return std::nullopt;
        };

        auto extract_text_angle_deg = [](const KiCadSExpr& at) -> int {
            double rot = 0.0;
            if (at.size() >= 4 && !at.items[3].is_list &&
                (at.items[3].quoted || at.items[3].atom != "unlocked")) {
                rot = at.number_at(3);
            }
            if (!std::isfinite(rot)) rot = 0.0;
            double norm_deg = std::fmod(rot, 360.0);
            if (norm_deg < 0.0) norm_deg += 360.0;
            int deg = static_cast<int>(std::llround(norm_deg)) % 360;
            if (deg < 0) deg += 360;
            return deg;
        };

        struct SideDirections {
            std::set<int> angles;
            bool has_pos = false;
            Vec2 first_pos_um{0.0, 0.0};
        };
        SideDirections f_dirs;
        SideDirections b_dirs;

        std::vector<std::string> readable_board_gr_texts;
        std::vector<std::string> readable_non_ref_silk_texts;

        auto check_silk_text_item = [&](const KiCadSExpr& node,
                                        const KiCadSExpr& at,
                                        const std::string& label,
                                        const std::string& text_content,
                                        bool is_board_gr_text,
                                        bool is_reference_text,
                                        Vec2 world_pos_um,
                                        std::size_t elem_idx) {
            if (is_hidden_text(node)) return;
            const auto* ln = node.find("layer");
            if (!ln || ln->size() < 2) return;
            const std::string lay = normalize_non_copper_layer(ln->atom_at(1));
            if (lay != "F.SilkS" && lay != "B.SilkS") return;

            const auto h_um = extract_text_height_um(node);
            const auto th_um = extract_text_thickness_um(node);
            const bool height_ok = !h_um.has_value() || *h_um >= options.silkscreen_min_text_height_um - kEpsUm;
            const bool thick_ok = !th_um.has_value() || *th_um >= options.silkscreen_min_text_thickness_um - kEpsUm;

            if (options.check_silkscreen_text_height && !height_ok) {
                HygieneFinding f;
                f.kind = HygieneKind::SilkscreenHazard;
                f.severity = "warning";
                f.layer = lay;
                f.pos_um = world_pos_um;
                f.measured_value = *h_um;
                f.threshold_value = options.silkscreen_min_text_height_um;
                f.reference = label;
                f.element_index = elem_idx;
                f.reason = "silkscreen text " + label + " height is " + format_num(*h_um, 1) +
                           " um (required >= " + format_num(options.silkscreen_min_text_height_um, 1) + " um)";
                record_finding(report, std::move(f));
            }
            if (options.check_silkscreen_line_width && !thick_ok) {
                HygieneFinding f;
                f.kind = HygieneKind::SilkscreenHazard;
                f.severity = "warning";
                f.layer = lay;
                f.pos_um = world_pos_um;
                f.measured_value = *th_um;
                f.threshold_value = options.silkscreen_min_text_thickness_um;
                f.reference = label;
                f.element_index = elem_idx;
                f.reason = "silkscreen text " + label + " line width is " + format_num(*th_um, 1) +
                           " um (required >= " + format_num(options.silkscreen_min_text_thickness_um, 1) + " um)";
                record_finding(report, std::move(f));
            }

            bool under_body = false;
            std::string body_ref;
            for (const auto& body : part_bodies) {
                if (body.silk_layer != lay) continue;
                if (world_pos_um.x >= body.bbox_um.x0 + kEpsUm &&
                    world_pos_um.x <= body.bbox_um.x1 - kEpsUm &&
                    world_pos_um.y >= body.bbox_um.y0 + kEpsUm &&
                    world_pos_um.y <= body.bbox_um.y1 - kEpsUm) {
                    under_body = true;
                    body_ref = body.ref;
                    break;
                }
            }
            if (options.check_silkscreen_under_body && under_body) {
                HygieneFinding f;
                f.kind = HygieneKind::SilkscreenHazard;
                f.severity = "warning";
                f.layer = lay;
                f.pos_um = world_pos_um;
                f.reference = label + " under " + body_ref;
                f.element_index = elem_idx;
                f.reason = "silkscreen text " + label + " lies under part body " + body_ref;
                record_finding(report, std::move(f));
            }

            if (options.check_silkscreen_reading_directions && !text_content.empty()) {
                SideDirections& sd = (lay == "B.SilkS") ? b_dirs : f_dirs;
                if (!sd.has_pos) {
                    sd.has_pos = true;
                    sd.first_pos_um = world_pos_um;
                }
                sd.angles.insert(extract_text_angle_deg(at));
            }

            if (height_ok && thick_ok && !under_body && !text_content.empty()) {
                if (is_board_gr_text) readable_board_gr_texts.push_back(text_content);
                if (!is_reference_text) readable_non_ref_silk_texts.push_back(text_content);
            }
        };

        auto check_silk_graphic_width = [&](const KiCadSExpr& node,
                                            bool in_fp,
                                            Vec2 fp_pos,
                                            double fp_rot,
                                            const std::string& label,
                                            std::size_t elem_idx) {
            if (!options.check_silkscreen_line_width) return;
            const std::string& h = node.head();
            if (h != "gr_line" && h != "fp_line" && h != "gr_rect" && h != "fp_rect" &&
                h != "gr_poly" && h != "fp_poly" && h != "gr_circle" && h != "fp_circle" &&
                h != "gr_arc" && h != "fp_arc") {
                return;
            }
            const auto* ln = node.find("layer");
            if (!ln || ln->size() < 2) return;
            const std::string lay = normalize_non_copper_layer(ln->atom_at(1));
            if (lay != "F.SilkS" && lay != "B.SilkS") return;

            const bool default_filled = (h == "gr_poly" || h == "fp_poly");
            const bool filled = parse_graphic_is_filled(node, default_filled);
            if (filled) return;
            const double w_um = parse_stroke_width_um(node, 120.0);
            if (w_um >= options.silkscreen_min_line_width_um - kEpsUm) return;

            Vec2 pos = fp_pos;
            auto to_world = [&](Vec2 p) { return in_fp ? (fp_pos + kicad_rotate(p, fp_rot)) : p; };
            if (const auto* st = node.find("start"); st && st->size() >= 3) {
                pos = to_world(parse_xy_mm(st));
            } else if (const auto* cen = node.find("center"); cen && cen->size() >= 3) {
                pos = to_world(parse_xy_mm(cen));
            } else if (const auto* pts = node.find("pts")) {
                const auto xys = pts->find_all("xy");
                if (!xys.empty()) pos = to_world(parse_xy_mm(xys.front()));
            }

            HygieneFinding f;
            f.kind = HygieneKind::SilkscreenHazard;
            f.severity = "warning";
            f.layer = lay;
            f.pos_um = pos;
            f.measured_value = w_um;
            f.threshold_value = options.silkscreen_min_line_width_um;
            f.reference = label;
            f.element_index = elem_idx;
            f.reason = "silkscreen graphic " + label + " line width is " + format_num(w_um, 1) +
                       " um (required >= " + format_num(options.silkscreen_min_line_width_um, 1) + " um)";
            record_finding(report, std::move(f));
        };

        std::size_t text_idx = 0;
        std::size_t gfx_w_idx = 0;
        if (pcb.root.is_list) {
            for (std::size_t i = 1; i < pcb.root.size(); ++i) {
                const KiCadSExpr& item = pcb.root.items[i];
                if (!item.is_list) continue;
                const std::string& h = item.head();
                if (h == "gr_text") {
                    const auto* at = item.find("at");
                    if (!at || at->size() < 3) continue;
                    const Vec2 wp{at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                    const std::string tval = (item.size() >= 2) ? item.atom_at(1) : std::string();
                    const std::string lbl = "gr_text:" + (tval.empty() ? std::string("text") : tval);
                    check_silk_text_item(item, *at, lbl, tval, true, false, wp, text_idx++);
                } else if (h == "gr_line" || h == "gr_rect" || h == "gr_poly" || h == "gr_circle" || h == "gr_arc") {
                    check_silk_graphic_width(item, false, {0.0, 0.0}, 0.0, "board:" + h, gfx_w_idx++);
                }
            }
            for (const auto& fp : pcb.footprints) {
                if (fp.top_level_index == 0 || fp.top_level_index >= pcb.root.size()) continue;
                const KiCadSExpr& fp_node = pcb.root.items[fp.top_level_index];
                for (std::size_t ci = 1; ci < fp_node.size(); ++ci) {
                    const KiCadSExpr& ch = fp_node.items[ci];
                    if (!ch.is_list) continue;
                    const std::string& h = ch.head();
                    if (h == "fp_text" || h == "property") {
                        const auto* at = ch.find("at");
                        if (!at || at->size() < 3) continue;
                        const Vec2 local{at->number_at(1) * 1000.0, at->number_at(2) * 1000.0};
                        const Vec2 wp = fp.position_um + kicad_rotate(local, fp.rotation_deg);
                        const std::string tkey = (ch.size() >= 2) ? ch.atom_at(1) : h;
                        const std::string tval = (ch.size() >= 3) ? ch.atom_at(2) : std::string();
                        const bool is_ref = (h == "property" && tkey == "Reference") ||
                                            (h == "fp_text" && tkey == "reference");
                        const std::string lbl = fp.reference + ":" + tkey;
                        check_silk_text_item(ch, *at, lbl, tval, false, is_ref, wp, text_idx++);
                    } else if (h == "fp_line" || h == "fp_rect" || h == "fp_poly" || h == "fp_circle" ||
                               h == "fp_arc") {
                        check_silk_graphic_width(ch, true, fp.position_um, fp.rotation_deg,
                                                 fp.reference + ":" + h, gfx_w_idx++);
                    }
                }
            }
        }

        // Check consistent reading directions (at most 2, and not opposite / upside-down) per silkscreen side.
        if (options.check_silkscreen_reading_directions) {
            auto check_side_dirs = [&](const std::string& lay, const SideDirections& sd, std::size_t idx) {
                if (sd.angles.size() <= 1) return;
                auto format_angles = [&]() {
                    std::string s;
                    bool first = true;
                    for (int a : sd.angles) {
                        if (!first) s += ", ";
                        first = false;
                        s += std::to_string(a);
                    }
                    return s;
                };
                if (sd.angles.size() > 2) {
                    HygieneFinding f;
                    f.kind = HygieneKind::SilkscreenHazard;
                    f.severity = "warning";
                    f.layer = lay;
                    f.pos_um = sd.first_pos_um;
                    f.measured_value = static_cast<double>(sd.angles.size());
                    f.threshold_value = 2.0;
                    f.reference = lay;
                    f.element_index = idx;
                    f.reason = "silkscreen text on " + lay + " uses " + std::to_string(sd.angles.size()) +
                               " reading directions (" + format_angles() + " deg; maximum 2)";
                    record_finding(report, std::move(f));
                } else if (sd.angles.size() == 2) {
                    auto it = sd.angles.begin();
                    const int a0 = *it++;
                    const int a1 = *it;
                    if (a1 - a0 == 180) {
                        HygieneFinding f;
                        f.kind = HygieneKind::SilkscreenHazard;
                        f.severity = "warning";
                        f.layer = lay;
                        f.pos_um = sd.first_pos_um;
                        f.measured_value = 2.0;
                        f.threshold_value = 2.0;
                        f.reference = lay;
                        f.element_index = idx;
                        f.reason = "silkscreen text on " + lay + " uses opposite reading directions (" +
                                   std::to_string(a0) + " and " + std::to_string(a1) + " deg)";
                        record_finding(report, std::move(f));
                    }
                }
            };
            check_side_dirs("F.SilkS", f_dirs, text_idx++);
            check_side_dirs("B.SilkS", b_dirs, text_idx++);
        }

        // Check board name and revision readability on silkscreen (one summary line).
        if (pcb.root.is_list) {
            if (const auto* tb = pcb.root.find("title_block")) {
                if (const auto* tn = tb->find("title"); tn && tn->size() >= 2 && !tn->items[1].is_list) {
                    report.board_id.title = tn->atom_at(1);
                }
                if (const auto* rn = tb->find("rev"); rn && rn->size() >= 2 && !rn->items[1].is_list) {
                    report.board_id.revision = rn->atom_at(1);
                }
            }
        }
        auto contains_ci = [](std::string_view hay, std::string_view needle) -> bool {
            if (needle.empty()) return false;
            const std::string hl = to_lower_ascii(hay);
            const std::string nl = to_lower_ascii(needle);
            return hl.find(nl) != std::string::npos;
        };
        auto contains_token_ci = [](std::string_view hay, std::string_view needle) -> bool {
            if (needle.empty()) return false;
            const std::string hl = to_lower_ascii(hay);
            const std::string nl = to_lower_ascii(needle);
            std::size_t pos = 0;
            while ((pos = hl.find(nl, pos)) != std::string::npos) {
                const bool left_ok = (pos == 0) || !std::isalnum(static_cast<unsigned char>(hl[pos - 1]));
                const bool right_ok = (pos + nl.size() == hl.size()) ||
                                      !std::isalnum(static_cast<unsigned char>(hl[pos + nl.size()]));
                if (left_ok && right_ok) return true;
                ++pos;
            }
            return false;
        };
        auto looks_like_revision = [](std::string_view text) -> bool {
            const std::string low = to_lower_ascii(text);
            if (low.find("rev") != std::string::npos) return true;
            for (std::size_t i = 0; i + 1 < low.size(); ++i) {
                if ((low[i] == 'v' || low[i] == 'r') && std::isdigit(static_cast<unsigned char>(low[i + 1]))) {
                    if (i == 0 || !std::isalnum(static_cast<unsigned char>(low[i - 1]))) return true;
                }
            }
            return false;
        };

        if (!report.board_id.title.empty()) {
            for (const auto& txt : readable_non_ref_silk_texts) {
                if (contains_ci(txt, report.board_id.title)) {
                    report.board_id.title_readable = true;
                    break;
                }
            }
        } else {
            for (const auto& txt : readable_board_gr_texts) {
                if (txt.size() >= 2 && !looks_like_revision(txt)) {
                    report.board_id.title_readable = true;
                    break;
                }
            }
        }

        if (!report.board_id.revision.empty()) {
            for (const auto& txt : readable_non_ref_silk_texts) {
                const bool matched = (report.board_id.revision.size() <= 2)
                                         ? contains_token_ci(txt, report.board_id.revision)
                                         : contains_ci(txt, report.board_id.revision);
                if (matched) {
                    report.board_id.revision_readable = true;
                    break;
                }
            }
        } else {
            for (const auto& txt : readable_board_gr_texts) {
                if (looks_like_revision(txt)) {
                    report.board_id.revision_readable = true;
                    break;
                }
            }
        }

        if (!report.board_id.title_readable && !report.board_id.revision_readable) {
            if (!report.board_id.title.empty() && !report.board_id.revision.empty()) {
                report.board_id.summary = "Board name '" + report.board_id.title + "' and revision '" +
                                          report.board_id.revision + "' are not readable on silkscreen.";
            } else if (!report.board_id.title.empty()) {
                report.board_id.summary = "Board name '" + report.board_id.title +
                                          "' and a board revision are not readable on silkscreen.";
            } else if (!report.board_id.revision.empty()) {
                report.board_id.summary = "No board name and revision '" + report.board_id.revision +
                                          "' are readable on silkscreen.";
            } else {
                report.board_id.summary = "No board name or revision is readable on silkscreen.";
            }
        } else if (!report.board_id.title_readable) {
            report.board_id.summary = !report.board_id.title.empty()
                                          ? ("Board name '" + report.board_id.title +
                                             "' is not readable on silkscreen.")
                                          : "No board name is readable on silkscreen.";
        } else if (!report.board_id.revision_readable) {
            report.board_id.summary = !report.board_id.revision.empty()
                                          ? ("Board revision '" + report.board_id.revision +
                                             "' is not readable on silkscreen.")
                                          : "No board revision is readable on silkscreen.";
        }
    }

    // Sort findings deterministically (stable_sort preserves deterministic order on tied keys).
    std::stable_sort(report.findings.begin(), report.findings.end(),
                     [](const HygieneFinding& a, const HygieneFinding& b) {
                         return std::tie(a.kind, a.net_name, a.layer, a.pos_um.x, a.pos_um.y, a.element_index) <
                                std::tie(b.kind, b.net_name, b.layer, b.pos_um.x, b.pos_um.y, b.element_index);
                     });

    return report;
}

HygieneAuditReport audit_board_hygiene(const KiCadPcb& pcb, const KiCadDesignRules* rules,
                                       const HygieneAuditOptions& options) {
    return audit_hygiene(pcb, rules, options, nullptr);
}

// ---------------------------------------------------------------------------
// Deterministic Safe Hygiene Repairs (guarded by connectivity preservation)
// ---------------------------------------------------------------------------

namespace {

struct NetRepairIndex {
    std::vector<const KiCadPad*> pads;
    std::vector<Shape> pad_shapes;
    std::vector<std::size_t> seg_indices;
    std::vector<std::size_t> via_indices;
    std::vector<const KiCadFilledPolygon*> zones;
    std::vector<Shape> zone_shapes;
    std::vector<Box> zone_bboxes;
};

// Compute canonical anchor (pads + filled zones) connected component signature for a SINGLE net
// using exact zero-gap physical copper contact (kEpsUm) across pads, active segments, active vias,
// and filled zones. Tracks both pad-to-pad and pad-to-zone / zone-to-zone connectivity (even for < 2-pad nets).
std::vector<int> compute_net_pad_connectivity(
    const NetRepairIndex& net_idx,
    const KiCadPcb& pcb,
    const std::vector<bool>& seg_active,
    const std::vector<bool>& via_active, std::stop_token stop) {
    const std::size_t n_pads = net_idx.pads.size();
    const std::size_t n_zones = net_idx.zones.size();
    if (n_pads + n_zones < 2) return {};

    std::vector<std::size_t> segs;
    segs.reserve(net_idx.seg_indices.size());
    for (std::size_t i : net_idx.seg_indices) {
        if (stop.stop_requested()) return {};
        if (seg_active[i]) segs.push_back(i);
    }
    std::vector<std::size_t> vias;
    vias.reserve(net_idx.via_indices.size());
    for (std::size_t i : net_idx.via_indices) {
        if (stop.stop_requested()) return {};
        if (via_active[i]) vias.push_back(i);
    }

    const std::size_t n_segs = segs.size();
    const std::size_t n_vias = vias.size();
    const std::size_t off_seg = n_pads;
    const std::size_t off_via = off_seg + n_segs;
    const std::size_t off_zone = off_via + n_vias;
    Dsu dsu(off_zone + n_zones);

    // Exact physical copper contact (zero air gap; only floating-point epsilon kEpsUm).
    constexpr double kContactTol = kEpsUm;

    // Width-aware segment-segment contacts on same layer (copper capsules).
    for (std::size_t a = 0; a < n_segs; ++a) {
        if (stop.stop_requested()) return {};
        const auto& sa = pcb.segments[segs[a]];
        for (std::size_t b = a + 1; b < n_segs; ++b) {
            const auto& sb = pcb.segments[segs[b]];
            if (sa.layer != sb.layer) continue;
            const double contact_r = 0.5 * (sa.width_um + sb.width_um) + kContactTol;
            if (dist_segment_segment(sa.start_um, sa.end_um, sb.start_um, sb.end_um) <= contact_r) {
                dsu.unite(static_cast<int>(off_seg + a), static_cast<int>(off_seg + b));
            }
        }
    }
    // Width-aware pad contacts with segments, vias, zones.
    for (std::size_t pi = 0; pi < n_pads; ++pi) {
        if (stop.stop_requested()) return {};
        const Shape& psh = net_idx.pad_shapes[pi];
        for (std::size_t a = 0; a < n_segs; ++a) {
            const auto& sa = pcb.segments[segs[a]];
            if (net_idx.pads[pi]->on_layer(sa.layer) &&
                dist_segment_shape(sa.start_um, sa.end_um, psh) <= 0.5 * sa.width_um + kContactTol) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_seg + a));
            }
        }
        for (std::size_t vi = 0; vi < n_vias; ++vi) {
            const auto& v = pcb.vias[vias[vi]];
            for (const auto& l : v.span_layers) {
                if (net_idx.pads[pi]->on_layer(l) &&
                    dist_point_shape(v.position_um, psh) <= 0.5 * v.size_um + kContactTol) {
                    dsu.unite(static_cast<int>(pi), static_cast<int>(off_via + vi));
                    break;
                }
            }
        }
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (net_idx.pads[pi]->on_layer(net_idx.zones[zi]->layer) &&
                dist_shape_shape(psh, net_idx.zone_shapes[zi]) <= kContactTol) {
                dsu.unite(static_cast<int>(pi), static_cast<int>(off_zone + zi));
            }
        }
    }
    // Width-aware via-to-via contacts on shared copper layers (e.g. stacked blind vias).
    for (std::size_t va = 0; va < n_vias; ++va) {
        if (stop.stop_requested()) return {};
        const auto& via_a = pcb.vias[vias[va]];
        for (std::size_t vb = va + 1; vb < n_vias; ++vb) {
            const auto& via_b = pcb.vias[vias[vb]];
            if (norm(via_a.position_um - via_b.position_um) >
                0.5 * (via_a.size_um + via_b.size_um) + kContactTol) {
                continue;
            }
            for (const auto& l : via_a.span_layers) {
                if (via_b.spans_layer(l)) {
                    dsu.unite(static_cast<int>(off_via + va), static_cast<int>(off_via + vb));
                    break;
                }
            }
        }
    }
    // Width-aware via contacts with segments & zones.
    for (std::size_t vi = 0; vi < n_vias; ++vi) {
        if (stop.stop_requested()) return {};
        const auto& v = pcb.vias[vias[vi]];
        for (std::size_t a = 0; a < n_segs; ++a) {
            const auto& sa = pcb.segments[segs[a]];
            if (v.spans_layer(sa.layer) &&
                dist_point_segment(v.position_um, sa.start_um, sa.end_um) <=
                    0.5 * (v.size_um + sa.width_um) + kContactTol) {
                dsu.unite(static_cast<int>(off_via + vi), static_cast<int>(off_seg + a));
            }
        }
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (v.spans_layer(net_idx.zones[zi]->layer) &&
                dist_point_shape(v.position_um, net_idx.zone_shapes[zi]) <= 0.5 * v.size_um + kContactTol) {
                dsu.unite(static_cast<int>(off_via + vi), static_cast<int>(off_zone + zi));
            }
        }
    }
    // Width-aware segment contacts with zones.
    for (std::size_t a = 0; a < n_segs; ++a) {
        if (stop.stop_requested()) return {};
        const auto& sa = pcb.segments[segs[a]];
        for (std::size_t zi = 0; zi < n_zones; ++zi) {
            if (sa.layer == net_idx.zones[zi]->layer &&
                dist_segment_shape(sa.start_um, sa.end_um, net_idx.zone_shapes[zi]) <=
                    0.5 * sa.width_um + kContactTol) {
                dsu.unite(static_cast<int>(off_seg + a), static_cast<int>(off_zone + zi));
            }
        }
    }
    // Same-layer touching/overlapping filled zone polygons on the same net.
    for (std::size_t za = 0; za < n_zones; ++za) {
        if (stop.stop_requested()) return {};
        for (std::size_t zb = za + 1; zb < n_zones; ++zb) {
            if (net_idx.zones[za]->layer != net_idx.zones[zb]->layer) continue;
            if (net_idx.zone_bboxes[za].x1 + kContactTol < net_idx.zone_bboxes[zb].x0 ||
                net_idx.zone_bboxes[za].x0 - kContactTol > net_idx.zone_bboxes[zb].x1 ||
                net_idx.zone_bboxes[za].y1 + kContactTol < net_idx.zone_bboxes[zb].y0 ||
                net_idx.zone_bboxes[za].y0 - kContactTol > net_idx.zone_bboxes[zb].y1) {
                continue;
            }
            if (dist_shape_shape(net_idx.zone_shapes[za], net_idx.zone_shapes[zb]) <= kContactTol) {
                dsu.unite(static_cast<int>(off_zone + za), static_cast<int>(off_zone + zb));
            }
        }
    }

    // Canonical relabeling of pad + filled-zone anchor component IDs.
    std::vector<int> sig;
    sig.reserve(n_pads + n_zones);
    std::map<int, int> remap;
    int next_id = 0;
    auto push_anchor = [&](int node_id) {
        const int r = dsu.find(node_id);
        auto it = remap.find(r);
        if (it == remap.end()) it = remap.emplace(r, next_id++).first;
        sig.push_back(it->second);
    };
    for (std::size_t pi = 0; pi < n_pads; ++pi) push_anchor(static_cast<int>(pi));
    for (std::size_t zi = 0; zi < n_zones; ++zi) push_anchor(static_cast<int>(off_zone + zi));
    return sig;
}

std::string find_unsupported_repair_pad_shape(const KiCadPcb& pcb) {
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (pad.pad_shape == "custom" || pad.pad_shape == "roundrect" || pad.pad_shape == "trapezoid") {
                return pad.pad_shape;
            }
        }
    }
    return {};
}

bool board_has_unfilled_netted_zones(const KiCadPcb& pcb) {
    const auto board_copper = pcb.copper_layer_names();
    const std::set<std::string> copper_set(board_copper.begin(), board_copper.end());
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        std::set<std::string> filled_layers;
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() >= 3 && !fp.layer.empty()) filled_layers.insert(fp.layer);
        }
        if (filled_layers.empty()) return true;
        // Every declared copper layer on the zone must have at least one filled polygon.
        for (const auto& decl : z.layers) {
            if (decl == "*.Cu") {
                for (const auto& cl : board_copper) {
                    if (!filled_layers.count(cl)) return true;
                }
            } else if (decl == "F&B.Cu") {
                if (copper_set.count("F.Cu") && !filled_layers.count("F.Cu")) return true;
                if (copper_set.count("B.Cu") && !filled_layers.count("B.Cu")) return true;
            } else if (copper_set.empty() || copper_set.count(decl)) {
                if (!filled_layers.count(decl)) return true;
            }
        }
    }
    return false;
}

}  // namespace

HygieneRepairResult apply_safe_hygiene_repairs(const KiCadPcb& pcb,
                                               const HygieneRepairOptions& options) {
    return apply_safe_hygiene_repairs(pcb, options, {});
}

HygieneRepairResult apply_safe_hygiene_repairs(const KiCadPcb& pcb, const HygieneRepairOptions& options,
                                               std::stop_token stop) {
    HygieneRepairResult result;
    auto refuse = [&](std::string reason) {
        result.refused = true;
        result.refusal_reason = std::move(reason);
        result.notes.push_back(result.refusal_reason);
        result.connectivity_preserved = true;
        result.repaired_pcb_text = pcb.raw_text;
        return result;
    };
    if (!pcb.arcs.empty()) {
        return refuse(
            "safe hygiene repairs refused: board contains top-level routed copper (arc ...) tracks "
            "not yet modeled in the repair connectivity graph");
    }
    if (const std::string bad_shape = find_unsupported_repair_pad_shape(pcb); !bad_shape.empty()) {
        return refuse(
            "safe hygiene repairs refused: board contains '" + bad_shape +
            "' pad(s) whose exact copper boundary is not modeled in the repair connectivity graph");
    }
    if (board_has_unfilled_netted_zones(pcb)) {
        return refuse(
            "safe hygiene repairs refused: board contains unfilled netted zone(s); "
            "refill zones before pruning stubs or vias");
    }

    // Pre-index all copper elements & geometry shapes by net once for O(net) per-candidate checks.
    std::map<std::string, NetRepairIndex> net_index;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (p.net_name.empty()) continue;
            auto& ni = net_index[p.net_name];
            ni.pads.push_back(&p);
            ni.pad_shapes.push_back(p.copper_shape_world());
        }
    }
    for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
        net_index[pcb.segments[i].net_name].seg_indices.push_back(i);
    }
    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        net_index[pcb.vias[i].net_name].via_indices.push_back(i);
    }
    for (const auto& z : pcb.zones) {
        if (z.is_keepout || z.net_name.empty()) continue;
        auto& ni = net_index[z.net_name];
        for (const auto& fp : z.filled_polygons) {
            if (fp.pts_um.size() < 3) continue;
            ni.zones.push_back(&fp);
            Shape sh = Shape::polygon(fp.pts_um);
            ni.zone_bboxes.push_back(sh.bbox());
            ni.zone_shapes.push_back(std::move(sh));
        }
    }

    std::vector<bool> seg_active(pcb.segments.size(), true);
    std::vector<bool> via_active(pcb.vias.size(), true);
    std::map<std::string, std::vector<int>> baseline_conn;
    for (const auto& [net_name, ni] : net_index) {
        if (stop.stop_requested()) return refuse("Stopped");
        if (ni.pads.size() + ni.zones.size() >= 2) {
            baseline_conn[net_name] = compute_net_pad_connectivity(ni, pcb, seg_active, via_active, stop);
        }
    }

    auto net_connectivity_preserved = [&](const std::string& net_name) -> bool {
        auto bit = baseline_conn.find(net_name);
        if (bit == baseline_conn.end()) return true;
        return compute_net_pad_connectivity(net_index.at(net_name), pcb, seg_active, via_active, stop) == bit->second;
    };

    auto endpoint_is_free = [&](std::size_t seg_idx, Vec2 pt) -> bool {
        const auto& seg = pcb.segments[seg_idx];
        const auto& ni = net_index.at(seg.net_name);
        const double half_w = 0.5 * seg.width_um;
        for (std::size_t j : ni.seg_indices) {
            if (j == seg_idx || !seg_active[j]) continue;
            const auto& o = pcb.segments[j];
            if (o.layer != seg.layer) continue;
            if (dist_point_segment(pt, o.start_um, o.end_um) <=
                half_w + 0.5 * o.width_um + options.connect_tol_um) {
                return false;
            }
        }
        for (std::size_t pi = 0; pi < ni.pads.size(); ++pi) {
            if (ni.pads[pi]->on_layer(seg.layer) &&
                dist_point_shape(pt, ni.pad_shapes[pi]) <= half_w + options.connect_tol_um) {
                return false;
            }
        }
        for (std::size_t vi : ni.via_indices) {
            if (!via_active[vi]) continue;
            if (point_touches_via_on_layer(pt, pcb.vias[vi], seg.layer, half_w + options.connect_tol_um)) {
                return false;
            }
        }
        for (const KiCadFilledPolygon* poly : ni.zones) {
            if (poly->layer == seg.layer &&
                (point_in_filled_poly(pt, *poly) ||
                 dist_point_polyline_closed(pt, poly->pts_um) <= half_w + options.connect_tol_um)) {
                return false;
            }
        }
        return true;
    };

    auto via_connected_layer_count = [&](std::size_t vi) -> std::size_t {
        const auto& via = pcb.vias[vi];
        const auto& ni = net_index.at(via.net_name);
        std::set<std::string> layers;
        for (const auto& layer : via.span_layers) {
            bool hit = false;
            for (std::size_t si : ni.seg_indices) {
                if (!seg_active[si]) continue;
                const auto& seg = pcb.segments[si];
                if (seg.layer == layer &&
                    dist_point_segment(via.position_um, seg.start_um, seg.end_um) <=
                        0.5 * (via.size_um + seg.width_um) + options.connect_tol_um) {
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                for (std::size_t pi = 0; pi < ni.pads.size(); ++pi) {
                    if (ni.pads[pi]->on_layer(layer) &&
                        dist_point_shape(via.position_um, ni.pad_shapes[pi]) <=
                            0.5 * via.size_um + options.connect_tol_um) {
                        hit = true;
                        break;
                    }
                }
            }
            if (!hit) {
                for (std::size_t vj : ni.via_indices) {
                    if (vj == vi || !via_active[vj]) continue;
                    const auto& other = pcb.vias[vj];
                    if (other.spans_layer(layer) &&
                        norm(via.position_um - other.position_um) <=
                            0.5 * (via.size_um + other.size_um) + options.connect_tol_um) {
                        hit = true;
                        break;
                    }
                }
            }
            if (!hit) {
                for (const KiCadFilledPolygon* poly : ni.zones) {
                    if (poly->layer == layer &&
                        (point_in_filled_poly(via.position_um, *poly) ||
                         dist_point_polyline_closed(via.position_um, poly->pts_um) <=
                             0.5 * via.size_um + options.connect_tol_um)) {
                        hit = true;
                        break;
                    }
                }
            }
            if (hit) layers.insert(layer);
        }
        return layers.size();
    };

    std::set<std::size_t> skipped_locked_segs;
    std::set<std::size_t> skipped_locked_vias;
    std::vector<bool> seg_rejected(pcb.segments.size(), false);
    std::vector<bool> via_rejected(pcb.vias.size(), false);
    auto reset_net_rejections = [&](const std::string& net_name) {
        const auto& ni = net_index.at(net_name);
        for (std::size_t si : ni.seg_indices) seg_rejected[si] = false;
        for (std::size_t vi : ni.via_indices) via_rejected[vi] = false;
    };

    bool progress = true;
    while (progress) {
        progress = false;
        if (options.prune_orphan_stubs) {
            for (std::size_t i = 0; i < pcb.segments.size(); ++i) {
                if (stop.stop_requested()) return refuse("Stopped");
                if (!seg_active[i] || seg_rejected[i]) continue;
                const auto& seg = pcb.segments[i];
                if (!endpoint_is_free(i, seg.start_um) && !endpoint_is_free(i, seg.end_um)) continue;
                if (options.respect_locked && seg.locked) {
                    if (skipped_locked_segs.insert(i).second) ++result.skipped_locked_elements;
                    continue;
                }
                seg_active[i] = false;
                if (net_connectivity_preserved(seg.net_name)) {
                    result.removed_segment_indices.push_back(i);
                    ++result.removed_stub_segments;
                    reset_net_rejections(seg.net_name);
                    progress = true;
                } else {
                    seg_active[i] = true;
                    seg_rejected[i] = true;
                    ++result.rolled_back_for_connectivity;
                }
            }
        }
        if (options.prune_dangling_vias) {
            for (std::size_t vi = 0; vi < pcb.vias.size(); ++vi) {
                if (stop.stop_requested()) return refuse("Stopped");
                if (!via_active[vi] || via_rejected[vi]) continue;
                if (via_connected_layer_count(vi) > 1) continue;
                if (options.respect_locked && pcb.vias[vi].locked) {
                    if (skipped_locked_vias.insert(vi).second) ++result.skipped_locked_elements;
                    continue;
                }
                via_active[vi] = false;
                if (net_connectivity_preserved(pcb.vias[vi].net_name)) {
                    result.removed_via_indices.push_back(vi);
                    ++result.removed_dangling_vias;
                    reset_net_rejections(pcb.vias[vi].net_name);
                    progress = true;
                } else {
                    via_active[vi] = true;
                    via_rejected[vi] = true;
                    ++result.rolled_back_for_connectivity;
                }
            }
        }
    }

    std::sort(result.removed_segment_indices.begin(), result.removed_segment_indices.end());
    std::sort(result.removed_via_indices.begin(), result.removed_via_indices.end());
    for (std::size_t idx : result.removed_segment_indices) {
        if (pcb.segments[idx].top_level_index > 0) {
            result.edits.remove_top_level_indices.push_back(pcb.segments[idx].top_level_index);
        }
    }
    for (std::size_t idx : result.removed_via_indices) {
        if (pcb.vias[idx].top_level_index > 0) {
            result.edits.remove_top_level_indices.push_back(pcb.vias[idx].top_level_index);
        }
    }
    std::sort(result.edits.remove_top_level_indices.begin(), result.edits.remove_top_level_indices.end());

    result.connectivity_preserved = true;
    for (const auto& [net_name, base_sig] : baseline_conn) {
        if (stop.stop_requested()) return refuse("Stopped");
        if (compute_net_pad_connectivity(net_index.at(net_name), pcb, seg_active, via_active, stop) != base_sig) {
            result.connectivity_preserved = false;
            break;
        }
    }

    if (stop.stop_requested()) return refuse("Stopped");
    if (!pcb.raw_text.empty()) {
        result.repaired_pcb_text = result.edits.empty() ? pcb.raw_text : pcb.write_with_edits(result.edits);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 4. Step-Level Improvement Gate & Single Designer Verdict Engine
// ---------------------------------------------------------------------------

double compute_board_objective(const KiCadPcb& pcb,
                               const SiAuditReport* si,
                               const HygieneAuditReport* hygiene,
                               const CopperOverlapReport* overlap) {
    double total_wl_mm = 0.0;
    for (const auto& s : pcb.segments) total_wl_mm += s.length_um() / 1000.0;
    for (const auto& arc : pcb.arcs) total_wl_mm += arc.length_um() / 1000.0;
    double score = total_wl_mm + 5.0 * static_cast<double>(pcb.vias.size());
    if (hygiene) {
        score += 20.0 * static_cast<double>(hygiene->counts.total());
    }
    if (si) {
        score += 50.0 * static_cast<double>(si->impedance_deviations.size() +
                                            si->reference_splits.size() +
                                            si->return_via_findings.size() +
                                            si->gate_loop_hazards.size());
    }
    if (overlap) {
        for (const auto& pair : overlap->pairs) {
            if (pair.result == CopperOverlapStatus::Fail) {
                const double excess_pf = pair.estimated_capacitance_pf
                                             ? std::max(0.0, *pair.estimated_capacitance_pf - pair.max_capacitance_pf)
                                             : 0.0;
                score += 50.0 + 10.0 * excess_pf;
            } else if (pair.result == CopperOverlapStatus::Unknown) {
                score += 25.0;
            }
        }
    }
    return score;
}

GateDecisionRecord ImprovementGate::evaluate(std::string_view step_name,
                                             const BoardGrade& before,
                                             const BoardGrade& after) {
    GateDecisionRecord rec;
    rec.step_name = std::string(step_name);
    rec.before = before;
    rec.after = after;

    // Monotonic violation-identity guard: never accept a step that introduces any new violation
    // (or increases an existing violation's multiplicity), even if aggregate counts decrease.
    if (!before.violation_ids.empty() || !after.violation_ids.empty()) {
        std::map<std::string, int> before_v;
        std::map<std::string, int> after_v;
        for (const auto& id : before.violation_ids) ++before_v[id];
        for (const auto& id : after.violation_ids) ++after_v[id];
        for (const auto& [id, cnt] : after_v) {
            const int prev = before_v.count(id) ? before_v[id] : 0;
            if (cnt > prev) {
                rec.accepted = false;
                rec.reason = "rejected: introduced new DRC violation '" + id + "'";
                history_.push_back(rec);
                return rec;
            }
        }
    }

    // Monotonic connected-pair identity guard: never accept a step that breaks any previously
    // connected pad pair, even if another pair becomes connected.
    if (!before.connected_pair_ids.empty() || !after.connected_pair_ids.empty()) {
        std::map<std::string, int> before_c;
        std::map<std::string, int> after_c;
        for (const auto& id : before.connected_pair_ids) ++before_c[id];
        for (const auto& id : after.connected_pair_ids) ++after_c[id];
        for (const auto& [id, cnt] : before_c) {
            const int next = after_c.count(id) ? after_c[id] : 0;
            if (next < cnt) {
                rec.accepted = false;
                rec.reason = "rejected: broke previously connected pair '" + id + "'";
                history_.push_back(rec);
                return rec;
            }
        }
    }

    if (after.drc_violations > before.drc_violations) {
        rec.accepted = false;
        rec.reason = "rejected: drc_violations increased (" + std::to_string(before.drc_violations) +
                     " -> " + std::to_string(after.drc_violations) + ")";
    } else if (after.drc_violations < before.drc_violations) {
        if (after.unrouted_connections > before.unrouted_connections) {
            rec.accepted = false;
            rec.reason = "rejected: unrouted_connections increased (" +
                         std::to_string(before.unrouted_connections) + " -> " +
                         std::to_string(after.unrouted_connections) + ")";
        } else {
            rec.accepted = true;
            rec.reason = "accepted: reduced drc_violations (" + std::to_string(before.drc_violations) +
                         " -> " + std::to_string(after.drc_violations) + ")";
        }
    } else if (after.unrouted_connections > before.unrouted_connections) {
        rec.accepted = false;
        rec.reason = "rejected: unrouted_connections increased (" +
                     std::to_string(before.unrouted_connections) + " -> " +
                     std::to_string(after.unrouted_connections) + ")";
    } else if (after.unrouted_connections < before.unrouted_connections) {
        rec.accepted = true;
        rec.reason = "accepted: reduced unrouted_connections (" +
                     std::to_string(before.unrouted_connections) + " -> " +
                     std::to_string(after.unrouted_connections) + ")";
    } else if (after.objective_score < before.objective_score - policy_.objective_epsilon) {
        rec.accepted = true;
        rec.reason = "accepted: improved objective_score (" + format_num(before.objective_score, 3) +
                     " -> " + format_num(after.objective_score, 3) + ")";
    } else if (policy_.allow_equal_objective &&
               after.objective_score <= before.objective_score + policy_.objective_epsilon) {
        rec.accepted = true;
        rec.reason = "accepted: equal objective_score allowed by policy";
    } else if (after.objective_score > before.objective_score + policy_.objective_epsilon) {
        rec.accepted = false;
        rec.reason = "rejected: objective_score worsened (" + format_num(before.objective_score, 3) +
                     " -> " + format_num(after.objective_score, 3) + ")";
    } else {
        rec.accepted = false;
        rec.reason = "rejected: no improvement in objective_score (" +
                     format_num(before.objective_score, 3) + ")";
    }

    history_.push_back(rec);
    return rec;
}

BoardVerdictReport classify_board_verdict(const BoardVerdictInput& input) {
    BoardVerdictReport out;
    const int implied_unrouted = std::max(0, input.total_connections - input.routed_connections);
    const int effective_unrouted = std::max(input.unrouted_connections, implied_unrouted);
    out.rule_checks = input.rule_checks;
    if (out.rule_checks.escalated_nets.empty()) out.rule_checks.escalated_nets = input.escalated_nets;
    const bool escalated = input.used_fab_floor_escalation || !out.rule_checks.escalated_nets.empty();
    const bool unchecked = out.rule_checks.pending() || (escalated && !out.rule_checks.original_kicad_violations);

    if (input.drc_violations > 0 || out.rule_checks.failed() || input.insulation_failed > 0 ||
        input.copper_overlap_failed > 0 || input.fab_limits_failed > 0 || input.xsignal_failed) {
        out.verdict = BoardVerdict::DrcFailed;
        out.exit_code = 2;
        out.exit_code_policy = "drc-failed always exits 2";
        if (out.rule_checks.failed()) {
            out.summary = "Fabrication rule check failed";
            out.reasons.push_back("see rule_checks for original and disclosed findings");
        } else if (input.drc_violations <= 0) {
            out.summary = input.insulation_failed > 0 ? "Insulation check failed"
                          : input.copper_overlap_failed > 0 ? "Copper overlap capacitance check failed"
                          : input.xsignal_failed ? "An xSignal check failed"
                                                 : "Fabrication profile check failed";
        } else {
            out.summary = "DRC failed with " + std::to_string(input.drc_violations) + " violation(s)";
            out.reasons.push_back("drc_violations=" + std::to_string(input.drc_violations));
        }
        if (effective_unrouted > 0) {
            out.reasons.push_back("unrouted_connections=" + std::to_string(effective_unrouted));
        }
    } else if (effective_unrouted > 0 || input.connections_not_attempted > 0 || unchecked ||
               input.insulation_unknown > 0 || input.copper_overlap_unknown > 0 || input.gap_rules_unknown > 0 ||
               input.unread_custom_rules > 0 || input.fab_profile_condition_mismatch || !input.fab_unverified_limits.empty() ||
               input.xsignal_unassessed) {
        out.verdict = BoardVerdict::Incomplete;
        out.exit_code = 1;
        out.exit_code_policy = "incomplete routing or checks exit 1";
        out.summary = "routing incomplete (" + std::to_string(effective_unrouted) + " unrouted, " +
                      std::to_string(input.connections_not_attempted) + " not attempted)";
        if (effective_unrouted == 0 && input.connections_not_attempted <= 0) {
            if (input.fab_profile_condition_mismatch) out.summary = "Selected fabrication profile does not match the board";
            else if (!input.fab_unverified_limits.empty()) out.summary = "Selected fabrication profile has unconfirmed limits for this board";
            else if (input.insulation_unknown > 0) out.summary = "Insulation requirements have unknown results";
            else if (input.copper_overlap_unknown > 0) out.summary = "Copper overlap capacitance checks have unknown results";
            else if (input.xsignal_unassessed) out.summary = "An xSignal check has no result";
            else if (input.unread_custom_rules > 0) out.summary = "Custom rules could not be read";
            else out.summary = "Gap rules of the board have no result";
        }
        if (effective_unrouted > 0) {
            out.reasons.push_back("unrouted_connections=" + std::to_string(effective_unrouted));
        }
        if (unchecked) {
            out.summary = "Original KiCad DRC unchecked";
            out.reasons.push_back("original_kicad_drc=unchecked");
        }
        if (input.connections_not_attempted > 0) {
            out.reasons.push_back("connections_not_attempted=" +
                                  std::to_string(input.connections_not_attempted));
        }
    } else if (escalated) {
        out.verdict = BoardVerdict::CompleteEscalated;
        out.exit_code = input.strict_escalation_exit ? 2 : 0;
        out.exit_code_policy = input.strict_escalation_exit
                                   ? "complete-escalated exits 2 under strict_escalation_exit=true"
                                   : "complete-escalated exits 0 by default (2 when strict_escalation_exit=true)";
        out.summary = "routing complete with 0 DRC using disclosed fab-floor escalation";
        if (!input.escalated_nets.empty()) {
            out.reasons.push_back("escalated_nets=" + std::to_string(input.escalated_nets.size()));
        } else {
            out.reasons.push_back("used_fab_floor_escalation=true");
        }
    } else {
        out.verdict = BoardVerdict::CompleteClean;
        out.exit_code = 0;
        out.exit_code_policy = "complete-clean always exits 0";
        out.summary = "routing complete and DRC-clean (" + std::to_string(input.routed_connections) +
                      "/" + std::to_string(input.total_connections) + " connections)";
    }

    if (input.fab_profile_condition_mismatch)
        out.reasons.push_back("fab_profile_condition_mismatch");
    for (const auto& limit : input.fab_unverified_limits) {
        out.reasons.push_back("fab_unverified_limit=" + limit);
    }
    if (input.fab_limits_failed > 0)
        out.reasons.push_back("fab_limits_failed=" + std::to_string(input.fab_limits_failed));
    if (input.insulation_failed > 0)
        out.reasons.push_back("insulation_failed=" + std::to_string(input.insulation_failed));
    if (input.insulation_unknown > 0)
        out.reasons.push_back("insulation_unknown=" + std::to_string(input.insulation_unknown));
    if (input.xsignal_failed) out.reasons.push_back("xsignal_failed");
    if (input.xsignal_unassessed) out.reasons.push_back("xsignal_unassessed");
    if (input.copper_overlap_failed > 0)
        out.reasons.push_back("copper_overlap_failed=" + std::to_string(input.copper_overlap_failed));
    if (input.copper_overlap_unknown > 0)
        out.reasons.push_back("copper_overlap_unknown=" + std::to_string(input.copper_overlap_unknown));
    if (input.gap_rules_unknown > 0)
        out.reasons.push_back("gap_rules_without_result=" + std::to_string(input.gap_rules_unknown));
    if (input.unread_custom_rules > 0)
        out.reasons.push_back("unread_custom_rules=" + std::to_string(input.unread_custom_rules));
    out.verdict_name = board_verdict_name(out.verdict);
    if (!input.checks_not_run.empty()) {
        std::set<std::string> dedup(input.checks_not_run.begin(), input.checks_not_run.end());
        out.checks_not_run.assign(dedup.begin(), dedup.end());
    }
    return out;
}

// ---------------------------------------------------------------------------
// 5. Consolidated Audit & Deterministic JSON Serializer
// ---------------------------------------------------------------------------

namespace {

using Points = std::vector<Vec2>;

bool valid_position(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

// Return the area only for a simple loop. A crossing can cancel part of the
// signed area. Do not treat this as a small loop.
std::optional<double> simple_loop_area(const Points& points) {
    double twice_area = 0;
    const auto n = points.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = points[i], b = points[(i + 1) % n];
        if (norm(b - a) == 0) return std::nullopt;
        for (std::size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1) continue;
            if (segments_intersect(a, b, points[j], points[(j + 1) % n])) return std::nullopt;
        }
        twice_area += cross(a - points[0], b - points[0]);
    }
    if (twice_area == 0 || !std::isfinite(twice_area)) return std::nullopt;
    return std::abs(twice_area) / 2e6;
}

using Footprints = std::map<std::string, const KiCadFootprint*>;

const KiCadFootprint* lookup_part(const Footprints& parts, const std::string& ref) {
    const auto it = parts.find(ref);
    return it == parts.end() ? nullptr : it->second;
}

void measure_loop(const Footprints& parts, const HotLoopIntent& loop, PlacementMeasurement& row) {
    // Limit both the number of segments and the complete Cartesian product.
    // Never use a partial search to report a minimum.
    if (loop.contacts.size() < 3 || loop.contacts.size() > 32) {
        row.reason = "A loop needs 3 to 32 contacts";
        return;
    }
    std::vector<Points> choices;
    std::size_t count = 1;
    for (const auto& contact : loop.contacts) {
        const auto* part = lookup_part(parts, contact.reference);
        Points pads;
        if (part && !contact.net.empty()) {
            for (const auto& pad : part->pads) {
                if (pad.net_name != contact.net) continue;
                if (!valid_position(pad.position_um)) {
                    row.reason = "Invalid pad position";
                    return;
                }
                pads.push_back(pad.position_um);
            }
        }
        if (pads.empty()) {
            row.reason = "Missing or ambiguous loop contact";
            return;
        }
        if (pads.size() > 4096 / count) {
            row.reason = "More than 4096 pad combinations";
            return;
        }
        count *= pads.size();
        choices.push_back(std::move(pads));
    }

    Points vertices(choices.size());
    for (std::size_t k = 0; k < count; ++k) {
        auto index = k;
        for (std::size_t i = 0; i < choices.size(); ++i) {
            vertices[i] = choices[i][index % choices[i].size()];
            index /= choices[i].size();
        }
        const auto area = simple_loop_area(vertices);
        if (area && (!row.measured || *area < *row.measured)) row.measured = area;
    }
    if (!row.measured) row.reason = "No simple loop with positive area";
}

// Andrew's monotone chain. Collinear sets have no interior.
Points block_hull(Points points) {
    std::sort(points.begin(), points.end(), [](Vec2 a, Vec2 b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    Points hull;
    for (int pass = 0; pass < 2; ++pass) {
        const auto start = hull.size();
        for (Vec2 p : points) {
            while (hull.size() >= start + 2 &&
                   cross(hull.back() - hull[hull.size() - 2], p - hull.back()) <= 0)
                hull.pop_back();
            hull.push_back(p);
        }
        if (!hull.empty()) hull.pop_back();
        std::reverse(points.begin(), points.end());
    }
    return hull;
}

// Use chords only for contour orientation and nesting. The original arc gives
// the radius and the two tangents, so a smooth join has no artificial corner.
struct OutlineLoop {
    std::vector<detail::BoardEdge> edges;
    std::vector<Vec2> polygon;
};

// Join at the resolution of KiCad, in either direction, and
// reject open and branched contours instead of guessing the side to mill.
std::vector<OutlineLoop> outline_loops(const std::vector<detail::BoardEdge>& edges, int& skipped) {
    const auto& key = detail::outline_key;
    std::map<std::pair<double, double>, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        at[key(edges[i].a)].push_back(i);
        at[key(edges[i].b)].push_back(i);
    }
    std::vector<bool> used(edges.size());
    std::vector<OutlineLoop> loops;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (used[i]) continue;
        OutlineLoop loop;
        auto cursor = key(edges[i].a);
        std::size_t j = i;
        while (!used[j]) {
            used[j] = true;
            auto edge = edges[j];
            if (key(edge.a) != cursor) std::swap(edge.a, edge.b);
            cursor = key(edge.b);
            const auto& next = at.at(cursor);
            if (next.size() != 2 || key(edge.a) == cursor) break;
            if (edge.mid) {
                if (cross(*edge.mid - edge.a, edge.b - edge.a) == 0) break;
                double sag = 0;
                const auto pts = sample_arc_points(edge.a, *edge.mid, edge.b, 0.5, sag);
                if (pts.size() < 3) break;
                loop.polygon.insert(loop.polygon.end(), pts.begin(), pts.end() - 1);
            } else {
                loop.polygon.push_back(edge.a);
            }
            loop.edges.push_back(edge);
            j = next.front() == j ? next.back() : next.front();
        }
        if (j == i && cursor == key(edges[i].a) && loop.polygon.size() >= 3) {
            loops.push_back(std::move(loop));
        } else {
            ++skipped;
        }
    }
    return loops;
}

}  // namespace

std::vector<std::vector<Vec2>> detail::density_contours(const KiCadPcb& pcb) {
    std::vector<Box> skipped;
    const auto edges = board_edges(pcb, skipped, kArcChordErrorUm);
    int missing = 0;
    auto loops = outline_loops(edges, missing);
    if (!skipped.empty() || missing) return {};
    std::vector<std::vector<Vec2>> contours;
    for (auto& loop : loops) contours.push_back(std::move(loop.polygon));
    return contours;
}

int PlacementRulesAudit::failed() const {
    return static_cast<int>(std::count_if(findings.begin(), findings.end(), [](const auto& f) {
        return f.kind != PlacementViolationKind::RuleNotEvaluated && f.severity != "warning";
    }));
}

int PlacementRulesAudit::not_evaluated() const {
    return static_cast<int>(std::count_if(findings.begin(), findings.end(), [](const auto& f) {
        return f.kind == PlacementViolationKind::RuleNotEvaluated;
    }));
}

PlacementRulesAudit audit_placement_rules(const KiCadPcb& pcb, const KiCadDesignRules& rules) {
    PlacementRulesAudit audit;
    audit.rule_count = rules.placement_rules.size();
    if (audit.empty()) return audit;
    audit.findings = check_placement_legality(extract_placement_board(pcb), &rules).violations;
    // The other placement checks do not use these rules.
    std::erase_if(audit.findings, [](const auto& f) {
        return f.rule.empty() && f.kind != PlacementViolationKind::CourtyardOverlap;
    });
    return audit;
}

std::string format_passive_entry_json(const PassiveEntryReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::boolalpha << std::setprecision(15)
      << "{\"max_body_mm\":" << report.profile.max_body_mm << ",\"max_ratio\":" << report.profile.max_ratio
      << ",\"checked\":" << report.checked << ",\"missing_body\":" << report.missing_body
      << ",\"unsupported_pads\":" << report.unsupported_pads << ",\"findings\":[";
    for (const auto& f : report.findings) {
        if (&f != &report.findings.front()) o << ',';
        o << "{\"reference\":" << json_escape(f.reference) << ",\"body_mm\":" << f.body_mm
          << ",\"width_ratio\":";
        if (f.pads[0].widths_um.empty() || f.pads[1].widths_um.empty()) o << "null";
        else o << f.width_ratio;
        o << ",\"count_mismatch\":" << f.count_mismatch
          << ",\"pour_mismatch\":" << f.pour_mismatch << ",\"pads\":[";
        for (const auto& pad : f.pads) {
            if (&pad != &f.pads.front()) o << ',';
            o << "{\"pad\":" << json_escape(pad.pad) << ",\"solid\":" << pad.solid
              << ",\"thermal\":" << pad.thermal << ",\"min_width_um\":" << pad.min_width_um
              << ",\"max_width_um\":" << pad.max_width_um << ",\"widths_um\":[";
            for (std::size_t i = 0; i < pad.widths_um.size(); ++i)
                o << (i ? "," : "") << pad.widths_um[i];
            o << "]}";
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string format_placement_rules_json(const PlacementRulesAudit& audit) {
    std::ostringstream o;
    o << "{\"failed\":" << audit.failed() << ",\"findings\":[";
    for (std::size_t i = 0; i < audit.findings.size(); ++i) {
        const auto& f = audit.findings[i];
        o << (i ? "," : "") << "\n    {\"code\":" << json_escape(placement_violation_kind_to_string(f.kind))
          << ",\"detail\":" << json_escape(f.detail) << ",\"part\":" << json_escape(f.part_ref)
          << ",\"other_part\":" << json_escape(f.other_ref) << ",\"rule\":" << json_escape(f.rule)
          << ",\"severity\":" << json_escape(f.severity) << ",\"side\":" << json_escape(f.side) << "}";
    }
    o << "],\"not_evaluated\":" << audit.not_evaluated() << ",\"rules\":" << audit.rule_count << "}";
    return o.str();
}

PlacementAudit audit_placement_intent(const KiCadPcb& pcb, const PlacementIntent& intent) {
    PlacementAudit result;
    if (intent.empty()) return result;

    Footprints parts;
    for (const auto& fp : pcb.footprints) {
        if (!fp.reference.empty()) {
            auto [it, unique] = parts.emplace(fp.reference, &fp);
            if (!unique || !valid_position(fp.position_um)) it->second = nullptr;
        }
        if (!fp.uuid.empty()) {
            auto [it, unique] = parts.emplace(fp.uuid, &fp);
            if (!unique || !valid_position(fp.position_um)) it->second = nullptr;
        }
    }
    auto positions = [&](const std::vector<std::string>& refs) {
        Points points;
        for (const auto& ref : refs) {
            const auto* part = lookup_part(parts, ref);
            if (!part) return Points{};
            points.push_back(part->position_um);
        }
        return points;
    };
    auto add = [&](std::string check, const std::string& subject, std::string unit,
                   double limit, bool minimum = false) -> PlacementMeasurement& {
        result.push_back({std::move(check), subject, std::move(unit), minimum ? ">=" : "<=",
                          std::nullopt, limit, "skipped", ""});
        return result.back();
    };
    for (const auto& loop : intent.hot_loops)
        measure_loop(parts, loop, add("hot_loop_area", loop.name, "mm2", loop.max_area_mm2));

    for (const auto& chain : intent.chains) {
        const auto points = positions(chain.references);
        add("chain_order", chain.name, "reversals", 0);
        auto& detour = add("chain_detour", chain.name, "ratio", chain.max_detour_ratio);
        auto& order = result[result.size() - 2];
        if (points.size() < 3 || norm(points.back() - points.front()) == 0) {
            order.reason = detour.reason = "Need three or more parts and distinct end positions";
            continue;
        }
        const auto axis = points.back() - points.front();
        double length = 0, reversals = 0;
        for (std::size_t i = 1; i < points.size(); ++i) {
            const auto step = points[i] - points[i - 1];
            length += norm(step);
            if (dot(step, axis) < 0) ++reversals;
        }
        order.measured = reversals;
        detour.measured = length / norm(axis);
    }

    if (!intent.crystal_min_edge_mm.empty() || !intent.radio_max_edge_mm.empty()) {
        const auto board = extract_placement_board(pcb);
        auto edge = [&](const auto& limits, bool crystal) {
            for (const auto& [ref, limit] : limits) {
                auto& row = add(crystal ? "crystal_edge" : "radio_edge", ref, "mm", limit, crystal);
                const auto* fp = lookup_part(parts, ref);
                if (!fp || board.outlines.size() != 1 || !board.warnings.empty() ||
                    !board.inside_outline(fp->position_um)) {
                    row.reason = "Need one closed outline and a unique part on the board";
                    continue;
                }
                row.measured = dist_point_polyline_closed(fp->position_um, board.outlines.front()) / 1000;
            }
        };
        edge(intent.crystal_min_edge_mm, true);
        edge(intent.radio_max_edge_mm, false);
    }

    for (const auto& block : intent.blocks) {
        const auto hull = block_hull(positions(block.members));
        for (const auto& ref : block.foreign_parts) {
            auto& row = add("foreign_block_intrusion", block.name + "/" + ref, "mm", 0);
            const auto* fp = lookup_part(parts, ref);
            if (!fp || hull.size() < 3 ||
                std::find(block.members.begin(), block.members.end(), ref) != block.members.end()) {
                row.reason = "Need a valid block hull and a separate foreign part";
                continue;
            }
            row.measured = point_in_polygon(fp->position_um, hull)
                               ? dist_point_polyline_closed(fp->position_um, hull) / 1000 : 0;
        }
    }

    for (auto& row : result) {
        if (!std::isfinite(*row.permitted) || *row.permitted < 0) {
            row.permitted.reset();
            row.reason = "Invalid design limit";
        } else if (row.measured && std::isfinite(*row.measured)) {
            const bool pass = row.comparison == ">=" ? *row.measured >= *row.permitted
                                                      : *row.measured <= *row.permitted;
            row.status = pass ? "pass" : "fail";
        } else if (row.reason.empty()) {
            row.reason = "Invalid geometry";
        }
        if (row.status == "skipped") row.measured.reset();
    }
    for (const auto& d : measure_placement_rows(pcb, intent.rows)) {
        const auto& guide = intent.rows[d.row];
        const auto& ref = guide.slots[d.slot].reference;
        const auto status = !d.measured_mm ? "skipped" : d.within(guide.tolerance_mm) ? "pass" : "fail";
        const auto tolerance = std::isfinite(guide.tolerance_mm) && guide.tolerance_mm >= 0
                                   ? std::optional<double>{guide.tolerance_mm} : std::nullopt;
        result.push_back({d.check, guide.name + "/" + ref, "mm", "abs <=", d.measured_mm,
                          tolerance, status, d.problem});
    }
    return result;
}

std::string format_placement_audit_json(const PlacementAudit& audit) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(std::numeric_limits<double>::max_digits10) << "[";
    for (const auto& row : audit) {
        if (&row != &audit.front()) o << ",";
        o << "{\"check\":" << json_escape(row.check)
          << ",\"subject\":" << json_escape(row.subject)
          << ",\"unit\":" << json_escape(row.unit)
          << ",\"comparison\":" << json_escape(row.comparison)
          << ",\"measured\":";
        if (row.measured) o << *row.measured;
        else o << "null";
        o << ",\"permitted\":";
        if (row.permitted) o << *row.permitted;
        else o << "null";
        o << ",\"status\":" << json_escape(row.status)
          << ",\"reason\":" << json_escape(row.reason) << "}";
    }
    return o.str() + "]";
}

InsideCornerReport audit_inside_corners(const KiCadPcb& pcb, double min_radius_um) {
    InsideCornerReport report;
    report.min_radius_um = min_radius_um;
    auto observe = [&](Vec2 p, double r, std::string source_kind, std::string reference = {}) {
        ++report.checked;
        if (!report.smallest_um || r < *report.smallest_um) report.smallest_um = r;
        if (r + 0.001 < min_radius_um) {
            InsideCornerFinding f;
            f.position_um = p;
            f.radius_um = r;
            f.layer = "Edge.Cuts";
            f.source_kind = std::move(source_kind);
            f.reference = std::move(reference);
            f.object_id = make_outline_corner_object_id(f.source_kind, f.layer, p, r, f.reference);
            report.findings.push_back(std::move(f));
        }
    };

    std::vector<Box> skipped;
    const auto edges = detail::board_edges(pcb, skipped);
    for (const auto& fp : pcb.footprints) {
        if (!fp.top_level_index || fp.top_level_index >= pcb.root.size()) continue;
        const auto& node = pcb.root.items[fp.top_level_index];
        const auto pads = node.find_all("pad");
        for (std::size_t i = 0; i < std::min(pads.size(), fp.pads.size()); ++i) {
            const auto* drill = pads[i]->find("drill");
            if (!drill || drill->size() < 4 || drill->atom_at(1) != "oval") continue;
            const double w = drill->number_at(2) * 1000, h = drill->number_at(3) * 1000;
            if (w == h || std::min(w, h) <= 0) continue;
            const auto& pad = fp.pads[i];
            const Vec2 axis = kicad_rotate(w > h ? Vec2{w / 2, 0} : Vec2{0, h / 2}, pad.rotation_deg);
            const std::string ref_pad = fp.reference + ":" + pad.pad_number;
            observe(pad.position_um - axis, std::min(w, h) / 2, "oval_slot", ref_pad);
            observe(pad.position_um + axis, std::min(w, h) / 2, "oval_slot", ref_pad);
        }
    }
    report.skipped = static_cast<int>(skipped.size());
    const auto loops = outline_loops(edges, report.skipped);
    for (const auto& loop : loops) {
        const auto& pts = loop.polygon;
        double area = 0;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            area += cross(pts[i] - pts.front(), pts[(i + 1) % pts.size()] - pts.front());
        }
        if (area == 0) {
            ++report.skipped;
            continue;
        }
        ++report.contours;
        bool positive = area > 0;
        for (const auto& other : loops) {
            if (&other != &loop && point_in_polygon(pts.front(), other.polygon)) positive = !positive;
        }
        const double side = positive ? 1 : -1;
        const auto* prev = &loop.edges.back();
        for (const auto& edge : loop.edges) {
            const Vec2 u = prev->outgoing(), v = edge.incoming();
            // Ignore rounding at tangent joins (about 0.006 degrees).
            if (side * cross(u, v) < -1e-4 * norm(u) * norm(v)) observe(edge.a, 0, "outline_corner");
            if (edge.mid && side * cross(*edge.mid - edge.a, edge.b - edge.a) < 0) {
                observe(*edge.mid, norm(v), "outline_arc");
            }
            prev = &edge;
        }
    }
    return report;
}

BoardAuditReport audit_board(const KiCadPcb& pcb,
                             const KiCadDesignRules* rules,
                             const BoardAuditOptions& options) {
    BoardAuditReport report;
    report.schema_version = kBoardAuditReportSchemaVersion;
    report.read_only = true;
    report.stackup_impedances = solve_stackup_impedances(pcb.stackup, options.impedance_request);
    report.via_stubs = audit_via_stubs(pcb, rules, options.via_stubs);
    SiAuditOptions si_opt = options.si;
    if (!options.copper_overlap.empty()) {
        for (const auto& net : copper_overlap_reference_exempt_nets(options.copper_overlap)) {
            si_opt.skip_reference_plane_nets.insert(net);
        }
    }
    report.si = audit_board_signal_integrity(pcb, rules, si_opt);
    report.signal_boundaries = audit_signal_boundaries(pcb, rules, options.signal_boundaries);
    {
        const TwoLayerReturnPathMetrics tlrp = audit_two_layer_return_path(pcb, options.si.reference_nets);
        if (tlrp.applicable) {
            report.si.two_layer_return_path = tlrp;
        }
    }
    auto profile = options.fab_profile ? *options.fab_profile
                                       : default_fab_capability_profile(static_cast<int>(pcb.copper_layer_names().size()));
    if (options.fab_weight_mask)
        report.fab_weight_mask = select_fab_weight_mask_rules(pcb, profile.id, *options.fab_weight_mask);
    report.hygiene = audit_hygiene(pcb, rules, options.hygiene,
                                    report.fab_weight_mask ? &*report.fab_weight_mask : nullptr);
    report.semantic_silkscreen = audit_semantic_silkscreen(pcb, options.semantic_silkscreen);
    report.antipad_sliver = audit_antipad_slots_and_etch_slivers(pcb, rules, options.antipad_sliver);
    report.parallel_runs = audit_parallel_runs(pcb, rules, options.parallel_runs);
    report.commutation_loops =
        audit_commutation_loops(pcb, rules, options.commutation_loops, &report.antipad_sliver);
    report.placement_intent = audit_placement_intent(pcb, options.placement_intent);
    if (options.panel_profile) report.panel = audit_panel(pcb, *options.panel_profile);
    if (options.assembly_variant)
        report.assembly_variant = audit_assembly_variant(pcb, *options.assembly_variant);
    if (options.regulator_feedback_json) {
        if (!report.assembly_variant) throw std::invalid_argument("Regulator feedback requires an assembly list");
        report.regulator_feedback = audit_regulator_feedback(pcb, *report.assembly_variant,
                                                              *options.regulator_feedback_json);
    }
    if (options.pick_and_place) {
        if (!report.assembly_variant)
            throw std::invalid_argument("Position check requires an assembly list");
        report.pick_and_place = audit_pick_and_place(pcb, *report.assembly_variant, *options.pick_and_place);
    }
    if (options.tool_access_json) {
        if (!report.assembly_variant) throw std::invalid_argument("Tool access requires an assembly list");
        report.tool_access = audit_tool_access(*report.assembly_variant, *options.tool_access_json);
    }
    report.assembly_placement = audit_assembly_placement(
        pcb, options.assembly_placement,
        options.panel_profile ? &(*options.panel_profile) : nullptr);
    report.passive_entry = audit_passive_entries(pcb, options.passive_entry);
    if (options.dft_coverage)
        report.dft_coverage = audit_dft_coverage(pcb, *options.dft_coverage);
    if (const auto& test = options.test_access)
        report.test_access = audit_test_access(pcb, test->profile, test->do_not_probe, test->heights);
    report.connector_mating = audit_connector_mating_access(pcb, options.connector_mating);
    if (rules != nullptr) report.placement_rules = audit_placement_rules(pcb, *rules);
    report.inside_corners = audit_inside_corners(pcb, options.min_inside_radius_um);
    report.open_pins = audit_open_pins(pcb, report.assembly_variant ? &*report.assembly_variant : nullptr);
    report.fab_profile = report.fab_weight_mask
        ? audit_weighted_fab_profile(pcb, std::move(profile), *report.fab_weight_mask)
        : audit_board_fab_profile(pcb, profile);
    auto& fab = report.fab_profile;
    if ((!options.fab_profile && !options.fab_weight_mask) || options.post_route) fab.unverified_board_limits.clear();
    for (const auto& limit : fab.unverified_board_limits) {
        const auto source = std::find_if(fab.profile.sources.begin(), fab.profile.sources.end(),
                                         [&](const FabLimitSource& s) { return s.limit == limit; });
        std::string reason = "The supplier does not confirm the profile limit for this board.";
        if (source != fab.profile.sources.end()) reason += " " + source->conditions;
        fab.limits_not_checked.push_back({limit, false, 0, std::move(reason)});
    }
    report.zone_signature = compute_board_zone_signature(pcb);
    report.zone_fill_check = check_zone_fills(pcb);
    report.copper_density = audit_copper_density(pcb, options.density_profile, options.density_fills_stale,
                                                &report.zone_fill_check);
    if (!options.net_bounds.empty()) report.net_bounds = audit_net_bounds(pcb, options.net_bounds);
    if (!options.insulation.empty()) {
        const auto limits = isolation_slot_limits(options.min_inside_radius_um, report.fab_profile.profile,
                                                  rules, report.zone_fill_check.ok);
        report.insulation = audit_insulation(pcb, options.insulation, limits);
    }
    if (!options.copper_overlap.empty()) report.copper_overlap = audit_copper_overlap(pcb, options.copper_overlap);
    if (!options.channels.empty()) report.diff_channels = audit_diff_channels(pcb, options.channels, rules);
    report.xsignals = audit_xsignals(pcb, options.xsignals, options.xsignal_groups, options.xsignal_options);
    report.protection_checks = audit_protection_checks(pcb, options.protection_checks);
    report.ground_joins = audit_ground_joins(pcb, options.ground_joins);
    if (rules != nullptr || !options.raw_dru_text.empty()) {
        const KiCadDesignRules empty_rules;
        report.rule_coverage = analyze_rule_coverage(pcb, rules ? *rules : empty_rules, options.raw_dru_text);
    }
    if (!options.vmin_signoff_cases.empty()) {
        const auto dc_board = ThermalDcBoard::from_kicad_pcb(pcb);
        std::map<std::string, double> part_vmin;
        if (options.vmin_part_cache != nullptr) {
            part_vmin = resolve_part_vmin_map(pcb, *options.vmin_part_cache);
        }
        for (const auto& vc : options.vmin_signoff_cases) {
            std::vector<std::string> case_nets{vc.net};
            if (vc.include_return_drop && !vc.return_net.empty()) {
                case_nets.push_back(vc.return_net);
            }
            const auto zcheck = check_zone_fills(pcb, case_nets);
            if (zcheck.has_stale_fills()) {
                VminCaseSignoffResult refused;
                refused.ok = false;
                refused.name = vc.name;
                refused.net = vc.net;
                refused.error = zcheck.refusal_message();
                report.vmin_signoff.push_back(std::move(refused));
                continue;
            }
            auto vres = evaluate_vmin_signoff_case(
                dc_board, vc, options.vmin_part_cache != nullptr ? &part_vmin : nullptr);
            if (!vres.ok && zcheck.has_warnings() &&
                vres.error.find("no copper path") != std::string::npos) {
                vres.error += "; " + zcheck.missing_fill_message();
            }
            report.vmin_signoff.push_back(std::move(vres));
        }
    }
    if (options.passive_ratings) {
        PassiveRatingOptions pr_opt = *options.passive_ratings;
        if (pr_opt.part_cache == nullptr && options.vmin_part_cache != nullptr) {
            pr_opt.part_cache = options.vmin_part_cache;
        }
        if (pr_opt.assembly_variant == nullptr && report.assembly_variant) {
            pr_opt.assembly_variant = &(*report.assembly_variant);
        }
        if (pr_opt.net_currents.empty() && !options.hygiene.net_currents.empty()) {
            pr_opt.net_currents = options.hygiene.net_currents;
        }
        report.passive_ratings = audit_passive_ratings(pcb, pr_opt);
    }
    if (options.pdn_impedance || options.pdn_cavity) {
        PdnImpedanceOptions pdn_opt = options.pdn_impedance.value_or(PdnImpedanceOptions{});
        if (pdn_opt.part_cache == nullptr && options.vmin_part_cache != nullptr) {
            pdn_opt.part_cache = options.vmin_part_cache;
        }
        if (pdn_opt.assembly_variant == nullptr && report.assembly_variant) {
            pdn_opt.assembly_variant = &(*report.assembly_variant);
        }
        report.pdn_impedance = audit_pdn_impedance(pcb, pdn_opt);
        if (options.pdn_cavity) {
            report.pdn_cavity = audit_pdn_cavity(pcb, *options.pdn_cavity, pdn_opt, *report.pdn_impedance);
        }
    }
    if (!options.sense_taps.empty() || !options.decoupling_loops.empty()) {
        report.sense_tap_audit = audit_sense_taps_kicad(pcb, options.sense_taps, options.decoupling_loops);
    }
    if (!options.zone_families.empty()) {
        report.power_stage_pours = audit_power_stage_pours(pcb, options.zone_families, rules);
    }
    {
        EmcAuditInputs emc_inputs;
        emc_inputs.si = &report.si;
        emc_inputs.antipad_sliver = &report.antipad_sliver;
        emc_inputs.commutation_loops = &report.commutation_loops;
        emc_inputs.parallel_runs = &report.parallel_runs;
        emc_inputs.via_stubs = &report.via_stubs;
        emc_inputs.signal_boundaries = &report.signal_boundaries;
        emc_inputs.ground_joins = &report.ground_joins;
        report.emc = audit_emc(pcb, rules, options.emc, &emc_inputs);
    }
    if (options.verdict_input) {
        BoardVerdictInput input = *options.verdict_input;
        input.insulation_failed = report.insulation.count(InsulationResult::Fail);
        input.insulation_unknown = report.insulation.count(InsulationResult::Unknown);
        if (options.fab_profile || options.fab_weight_mask) {
            input.fab_profile_condition_mismatch = report.fab_profile.condition_mismatch();
            input.fab_limits_failed += report.fab_profile.board_limit_failures();
            input.fab_unverified_limits = report.fab_profile.unverified_board_limits;
            for (const auto& limit : input.fab_unverified_limits) input.checks_not_run.push_back("fab_profile." + limit);
        }
        input.copper_overlap_failed = report.copper_overlap.count(CopperOverlapStatus::Fail);
        input.copper_overlap_unknown = report.copper_overlap.count(CopperOverlapStatus::Unknown);
        input.xsignal_failed = report.xsignals.status == "fail";
        input.xsignal_unassessed = report.xsignals.status == "unassessed";
        report.verdict = classify_board_verdict(input);
    }
    report.finding_witnesses =
        build_finding_witness_bundle(pcb, report, nullptr, nullptr, options.witness_options);
    return report;
}

ZoneComparisonReport audit_zone_conversion_parity(const KiCadPcb& before_pcb,
                                                  const KiCadPcb& after_pcb) {
    ZoneComparisonOptions opt;
    opt.check_filled_parity = true;
    return compare_pcb_zones(before_pcb, after_pcb, opt);
}

ZoneComparisonReport audit_zone_conversion_parity(const KiCadPcb& before_pcb,
                                                  const KiCadPcb& after_pcb,
                                                  const ZoneComparisonOptions& options) {
    return compare_pcb_zones(before_pcb, after_pcb, options);
}

namespace {

void write_inverse_json(std::ostringstream& o, const ImpedanceInverseResult& r) {
    o << "{"
      << "\"ok\":" << (r.ok ? "true" : "false") << ","
      << "\"equation_id\":" << json_escape(r.equation_id) << ","
      << "\"target_ohm\":" << json_num(r.target_ohm, 3) << ","
      << "\"is_differential\":" << (r.is_differential ? "true" : "false") << ","
      << "\"solved_width_um\":" << json_num(r.solved_width_um, 3) << ","
      << "\"solved_gap_um\":" << json_opt_num(r.solved_gap_um, 1.0, 3) << ","
      << "\"achieved_ohm\":" << json_num(r.achieved_ohm, 3) << ","
      << "\"error_ohm\":" << json_num(r.error_ohm, 4) << ","
      << "\"epsilon_eff\":" << json_num(r.epsilon_eff, 4) << ","
      << "\"delay_ps_per_mm\":" << json_num(r.delay_ps_per_mm, 4) << ","
      << "\"bounds\":{"
      << "\"w_over_h\":[" << json_num(r.bounds.min_w_over_h, 3) << "," << json_num(r.bounds.max_w_over_h, 3) << "],"
      << "\"s_over_h\":[" << json_num(r.bounds.min_s_over_h, 3) << "," << json_num(r.bounds.max_s_over_h, 3) << "],"
      << "\"max_t_over_h\":" << json_num(r.bounds.max_t_over_h, 3) << ","
      << "\"epsilon_r\":[" << json_num(r.bounds.min_er, 2) << "," << json_num(r.bounds.max_er, 2) << "]"
      << "},"
      << "\"refusal_reason\":" << (r.refusal_reason.empty() ? "null" : json_escape(r.refusal_reason))
      << "}";
}

void write_grade_json(std::ostringstream& o, const BoardGrade& g) {
    o << "{"
      << "\"drc_violations\":" << g.drc_violations << ","
      << "\"unrouted_connections\":" << g.unrouted_connections << ","
      << "\"objective_score\":" << json_num(g.objective_score, 4) << ","
      << "\"routed_connections\":" << g.routed_connections << ","
      << "\"total_connections\":" << g.total_connections << ","
      << "\"via_count\":" << g.via_count << ","
      << "\"total_wirelength_mm\":" << json_num(g.total_wirelength_um / 1000.0, 4) << ","
      << "\"hygiene_findings\":" << g.hygiene_findings << ","
      << "\"si_findings\":" << g.si_findings
      << "}";
}

}  // namespace

// Use the shortest number that preserves the limit, even for very small values.
std::string net_bound_number(std::optional<double> value) {
    if (!value || !std::isfinite(*value)) return "null";
    char buf[64];
    const auto result = std::to_chars(buf, buf + sizeof(buf), *value);
    return std::string(buf, result.ptr);
}

std::string format_net_bounds_json(const NetBoundsReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::boolalpha << "[";
    for (const auto& row : report) {
        if (&row != &report.front()) o << ",";
        o << "\n    {\"checks\":[";
        for (const auto& check : row.checks) {
            if (&check != &row.checks.front()) o << ",";
            o << "{\"bound\":" << json_escape(check.bound)
              << ",\"measured\":" << net_bound_number(check.measured)
              << ",\"passed\":" << check.passed
              << ",\"permitted\":" << net_bound_number(check.permitted) << "}";
        }
        o << "],\"net\":" << json_escape(row.net)
          << ",\"pad_gap_tree_mm\":" << net_bound_number(row.pad_gap_tree_mm)
          << ",\"passed\":" << row.passed
          << ",\"reason\":" << json_escape(row.reason) << "}";
    }
    o << "\n  ]";
    return o.str();
}

std::string format_insulation_json(const InsulationReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    auto list = [&](const std::vector<std::string>& values) {
        o << "[";
        for (std::size_t i = 0; i < values.size(); ++i) o << (i ? "," : "") << json_escape(values[i]);
        o << "]";
    };
    auto path_list = [&](const std::vector<InsulationPathPoint>& pts) {
        o << "[";
        for (std::size_t i = 0; i < pts.size(); ++i) {
            o << (i ? "," : "") << "{\"layer\":" << json_escape(pts[i].layer)
              << ",\"x_mm\":" << json_num(pts[i].pos_um.x / 1000.0, 6)
              << ",\"y_mm\":" << json_num(pts[i].pos_um.y / 1000.0, 6) << "}";
        }
        o << "]";
    };
    o << "{\"construction\":" << format_insulation_construction_json(report.construction) << ",\"domains\":{";
    for (std::size_t i = 0; i < report.domains.size(); ++i) {
        o << (i ? "," : "") << json_escape(report.domains[i].name) << ":";
        list(report.domains[i].nets);
    }
    o << "}";
    if (!report.envelopes.empty() || !report.hardware_unknown.empty()) {
        o << ",\"hardware\":[";
        for (const auto& envelope : report.envelopes) {
            const auto& h = envelope.hardware;
            if (&envelope != &report.envelopes.front()) o << ",";
            o << "{\"name\":" << json_escape(h.name) << ",\"reference\":" << json_escape(h.reference)
              << ",\"hole\":" << (h.hole ? std::to_string(h.hole) : "null")
              << ",\"layer\":" << json_escape(h.layer)
              << ",\"potential\":" << (h.potential.empty() ? "null" : json_escape(h.potential))
              << ",\"x_mm\":" << net_bound_number(envelope.center_um.x / 1000)
              << ",\"y_mm\":" << net_bound_number(envelope.center_um.y / 1000)
              << ",\"rotation_deg\":" << net_bound_number(envelope.rotation_deg)
              << ",\"position_tolerance_mm\":" << net_bound_number(h.position_tolerance_mm)
              << ",\"outline\":{";
            if (h.outline == "circle") o << "\"diameter_mm\":" << net_bound_number(h.size_mm.x);
            else o << "\"width_mm\":" << net_bound_number(h.size_mm.x) << ",\"height_mm\":" << net_bound_number(h.size_mm.y);
            o << "}}";
        }
        o << "],\"hardware_unknown\":";
        list(report.hardware_unknown);
    }
    o << ",\"failed\":" << report.count(InsulationResult::Fail) << ",\"pairs\":[";
    for (std::size_t i = 0; i < report.pairs.size(); ++i) {
        const auto& row = report.pairs[i];
        o << (i ? "," : "") << "\n    {\"air_between\":";
        list(row.air_between);
        o << ",\"air_distance_mm\":" << net_bound_number(row.air_distance_mm) << ",\"air_path\":";
        path_list(row.air_path);
        o << ",\"between\":";
        list({row.a, row.b});
        o << ",\"bound_through\":";
        list(row.bound_through);
        o << ",\"checks\":[";
        for (std::size_t k = 0; k < row.checks.size(); ++k) {
            const auto& check = row.checks[k];
            o << (k ? "," : "") << "{\"code\":"
              << (check.finding ? json_escape(insulation_finding_kind_name(*check.finding)) : "null")
              << ",\"base_required_mm\":" << net_bound_number(check.base_required_mm)
              << ",\"measured_mm\":" << net_bound_number(check.measured_mm)
              << ",\"qualifying_document\":"
              << (check.qualifying_document ? json_escape(*check.qualifying_document) : "null")
              << ",\"reasons\":";
            list(check.reasons);
            o << ",\"reduced_applied\":" << (check.reduced_applied ? "true" : "false")
              << ",\"required_mm\":" << net_bound_number(check.required_mm)
              << ",\"requirement\":" << json_escape(check.requirement)
              << ",\"result\":" << json_escape(insulation_result_name(check.result))
              << ",\"witness_path\":";
            path_list(check.witness_path);
            o << "}";
        }
        o << "],\"conflicts\":";
        list(row.conflicts);
        o << ",\"construction\":" << format_insulation_construction_json(row.construction)
          << ",\"inner_layer_between\":";
        list(row.inner_layer_between);
        o << ",\"inner_layer_distance_mm\":" << net_bound_number(row.inner_layer_distance_mm)
          << ",\"inner_layer_distances\":" << format_insulation_layer_distances_json(row.inner_layer_distances)
          << ",\"inner_layer_name\":" << (row.inner_layer_name.empty() ? "null" : json_escape(row.inner_layer_name))
          << ",\"inner_lower_bound_mm\":" << net_bound_number(row.inner_lower_bound_mm)
          << ",\"lower_bound_mm\":" << net_bound_number(row.lower_bound_mm) << ",\"missing\":";
        list(row.missing);
        o << ",\"outer_surface_distances\":" << format_insulation_layer_distances_json(row.outer_surface_distances)
          << ",\"records\":[";
        for (std::size_t k = 0; k < row.records.size(); ++k) {
            const auto& rec = row.records[k];
            o << (k ? ",{" : "{");
            bool first = true;
            for (const auto& field : insulation_fields(rec)) {
                o << (first ? "" : ",") << json_escape(field.name) << ":"
                  << (!field.value ? "null" : field.is_text ? json_escape(*field.value) : *field.value);
                first = false;
            }
            if (rec.min_inner_clearance_mm)
                o << ",\"min_inner_clearance_mm\":" << net_bound_number(rec.min_inner_clearance_mm);
            if (rec.reduced_clearance_mm)
                o << ",\"reduced_clearance_mm\":" << net_bound_number(rec.reduced_clearance_mm);
            if (rec.reduced_creepage_mm)
                o << ",\"reduced_creepage_mm\":" << net_bound_number(rec.reduced_creepage_mm);
            if (!rec.construction.empty())
                o << ",\"construction\":" << format_insulation_construction_json(rec.construction);
            o << "}";
        }
        o << "],\"result\":" << json_escape(insulation_result_name(row.result))
          << ",\"surface_between\":";
        list(row.surface_between);
        o << ",\"surface_distance_mm\":" << net_bound_number(row.surface_distance_mm)
          << ",\"surface_path\":";
        path_list(row.surface_path);
        o << ",\"surface_uncovered\":";
        list(row.surface_uncovered);
        if (row.isolation_slots) {
            const auto& slots = *row.isolation_slots;
            auto mm = [](double um) { return net_bound_number(um / 1000); };
            o << ",\"isolation_slots\":{\"cutter_width_mm\":" << mm(slots.limits.cutter_width_um)
              << ",\"min_copper_gap_mm\":" << mm(slots.limits.copper_gap_um)
              << ",\"min_web_mm\":" << mm(slots.limits.web_um) << ",\"proposals\":[";
            for (const auto& slot : slots.proposals) {
                if (&slot != &slots.proposals.front()) o << ",";
                o << "{\"shape\":\"capsule\",\"start_mm\":[" << mm(slot.start_um.x) << "," << mm(slot.start_um.y)
                  << "],\"end_mm\":[" << mm(slot.end_um.x) << "," << mm(slot.end_um.y)
                  << "],\"width_mm\":" << mm(slot.width_um)
                  << ",\"creepage_before_mm\":" << net_bound_number(slot.creepage_before_mm)
                  << ",\"creepage_after_mm\":" << net_bound_number(slot.creepage_after_mm)
                  << ",\"gain_mm\":" << net_bound_number(slot.gain_mm)
                  << ",\"creepage_margin_mm\":" << net_bound_number(slot.creepage_margin_mm)
                  << ",\"air_mm\":" << net_bound_number(slot.air_mm)
                  << ",\"air_margin_mm\":" << net_bound_number(slot.air_margin_mm)
                  << ",\"copper_gap_mm\":" << mm(slot.copper_gap_um)
                  << ",\"edge_gap_mm\":" << mm(slot.edge_gap_um)
                  << ",\"hole_gap_mm\":" << (slot.hole_gap_um ? mm(*slot.hole_gap_um) : "null")
                  << ",\"not_checked\":";
                list(slot.not_checked);
                o << "}";
            }
            o << "],\"rejections\":";
            list(slots.rejections);
            o << "}";
        }
        o << "}";
    }
    o << "\n  ],\"passed\":" << report.count(InsulationResult::Pass)
      << ",\"unknown\":" << report.count(InsulationResult::Unknown) << "}";
    return o.str();
}

std::string format_pour_audit_json(const std::vector<PourAudit>& pours) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (std::size_t i = 0; i < pours.size(); ++i) {
        const auto& p = pours[i];
        if (i) o << ",";
        o << "{\"zone_index\":" << p.zone_index << ",\"net\":" << json_escape(p.net)
          << ",\"layer\":" << json_escape(p.layer) << ",\"intrusions\":" << p.intrusions
          << ",\"length_inside_um\":" << json_num(p.length_inside_um, 6)
          << ",\"cut\":" << (p.cut ? "true" : "false") << ",\"offending_nets\":[";
        for (std::size_t j = 0; j < p.offending_nets.size(); ++j)
            o << (j ? "," : "") << json_escape(p.offending_nets[j]);
        o << "],\"cross_sections\":[";
        for (std::size_t j = 0; j < p.cross_sections.size(); ++j) {
            const auto& c = p.cross_sections[j];
            if (j) o << ",";
            o << "{\"disclaimer\":" << json_escape(kThermalDcDisclaimer)
              << ",\"from_pin\":" << json_escape(c.from_pin) << ",\"to_pin\":" << json_escape(c.to_pin)
              << ",\"current_a\":" << json_num(c.current_a, 6)
              << ",\"without_foreign_mm2\":" << json_opt_num(c.without_foreign_mm2, 1, 9)
              << ",\"with_foreign_mm2\":" << json_opt_num(c.with_foreign_mm2, 1, 9)
              << ",\"error\":" << (c.error.empty() ? "null" : json_escape(c.error)) << "}";
        }
        o << "]}";
    }
    o << "]";
    return o.str();
}

std::string format_inside_corners_json(const InsideCornerReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"rule_id\":\"fab-rules.min-inside-radius\",\"status\":" << json_escape(report.status())
      << ",\"contours\":" << report.contours << ",\"checked\":" << report.checked
      << ",\"skipped\":" << report.skipped
      << ",\"limit_mm\":" << json_num(report.min_radius_um / 1000, 6)
      << ",\"smallest_mm\":" << json_opt_num(report.smallest_um, 0.001, 6)
      << ",\"findings\":[";
    for (std::size_t i = 0; i < report.findings.size(); ++i) {
        const auto& f = report.findings[i];
        if (i) o << ",";
        o << "{\"position_mm\":[" << json_num(f.position_um.x / 1000, 6) << ","
          << json_num(f.position_um.y / 1000, 6) << "],\"radius_mm\":"
          << json_num(f.radius_um / 1000, 6)
          << ",\"object_id\":" << json_escape(f.object_id)
          << ",\"layer\":" << json_escape(f.layer)
          << ",\"source_kind\":" << json_escape(f.source_kind)
          << ",\"units\":\"mm\"}";
    }
    o << "]}";
    return o.str();
}

std::string format_open_pins_json(const OpenPinReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"status\":" << json_escape(report.status()) << ",\"reason\":" << json_escape(report.reason())
      << ",\"pins_checked\":" << report.pins_checked << ",\"pins_without_type\":" << report.pins_without_type;
    for (const auto& [name, list] : {std::pair{"findings", &report.findings}, std::pair{"notes", &report.notes},
                                     std::pair{"unnumbered", &report.unnumbered}}) {
        o << ",\"" << name << "\":[";
        for (const auto& f : *list) {
            if (&f != &list->front()) o << ",";
            o << "\n    {\"code\":" << json_escape(open_pin_code_name(f.issue))
              << ",\"reference\":" << json_escape(f.reference) << ",\"value\":" << json_escape(f.value)
              << ",\"pad_name\":" << json_escape(f.pad_number)
              << ",\"pin_function\":" << json_escape(f.pin_function)
              << ",\"pin_type\":" << json_escape(f.pin_type) << ",\"net\":" << json_escape(f.net_name)
              << ",\"layer\":" << json_escape(f.layer) << ",\"position_mm\":["
              << json_num(f.position_um.x / 1000, 4) << "," << json_num(f.position_um.y / 1000, 4)
              << "],\"pin_uuid\":" << json_escape(f.pin_uuid) << "}";
        }
        o << "]";
    }
    o << "}";
    return o.str();
}

const char* transition_status_name(CheckStatus status) {
    return status == CheckStatus::Unavailable ? "unknown" : check_status_name(status);
}

std::string format_reference_transitions_json(const SiAuditReport& report) {
    auto label = [](const std::string& s) { return s.empty() ? "null" : json_escape(s); };
    auto sci_opt = [](const std::optional<double>& v) -> std::string {
        if (!v || !std::isfinite(*v)) return "null";
        std::ostringstream s;
        s.imbue(std::locale::classic());
        s << std::setprecision(9) << *v;
        return s.str();
    };
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "[";
    for (const auto& r : report.reference_transitions) {
        if (&r != &report.reference_transitions.front()) o << ",";
        o << "\n      {"
          << "\"capacitance_f\":" << sci_opt(r.capacitance_f) << ","
          << "\"capacitor_ref\":" << label(r.capacitor_ref) << ","
          << "\"frequency_hz\":" << sci_opt(r.frequency_hz) << ","
          << "\"from_layer\":" << json_escape(r.from_layer) << ","
          << "\"from_ref_layer\":" << label(r.from_ref_layer) << ","
          << "\"from_ref_net\":" << label(r.from_ref_net) << ","
          << "\"impedance_ohm\":" << json_opt_num(r.impedance_ohm, 1.0, 6) << ","
          << "\"max_allowed_mm\":" << net_bound_number(r.max_allowed_um / 1000.0) << ","
          << "\"max_impedance_ohm\":" << sci_opt(r.max_impedance_ohm) << ","
          << "\"nearest_return_mm\":" << json_opt_num(r.nearest_return_um, 0.001, 6) << ","
          << "\"net\":" << json_escape(r.net_name) << ","
          << "\"pos_mm\":[" << json_num(r.via_pos_um.x / 1000.0, 6) << ","
          << json_num(r.via_pos_um.y / 1000.0, 6) << "],"
          << "\"reason\":" << json_escape(r.reason) << ","
          << "\"status\":" << json_escape(transition_status_name(r.status)) << ","
          << "\"to_layer\":" << json_escape(r.to_layer) << ","
          << "\"to_ref_layer\":" << label(r.to_ref_layer) << ","
          << "\"to_ref_net\":" << label(r.to_ref_net) << "}";
    }
    if (!report.reference_transitions.empty()) o << "\n    ";
    o << "]";
    return o.str();
}

std::string format_semantic_silkscreen_json(const SemanticSilkscreenReport& ss) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    // Semantic silkscreen audit (Item 197).
    const auto& sc = ss.counts;
    o << "{\n";
    o << "    \"polarized_components_checked\": " << ss.polarized_components_checked << ",\n";
    o << "    \"connectors_checked\": " << ss.connectors_checked << ",\n";
    o << "    \"polarity_labels_checked\": " << ss.polarity_labels_checked << ",\n";
    o << "    \"passed\": " << (ss.passed() ? "true" : "false") << ",\n";
    o << "    \"counts\": {"
      << "\"total\":" << sc.total() << ","
      << "\"hidden_pin1_markers\":" << sc.hidden_pin1_markers << ","
      << "\"missing_pin1_markers\":" << sc.missing_pin1_markers << ","
      << "\"misplaced_pin1_markers\":" << sc.misplaced_pin1_markers << ","
      << "\"polarity_label_mismatches\":" << sc.polarity_label_mismatches
      << "},\n";
    o << "    \"findings\": [\n";
    for (std::size_t i = 0; i < ss.findings.size(); ++i) {
        const auto& f = ss.findings[i];
        o << "      {"
          << "\"kind\":" << json_escape(semantic_silkscreen_kind_name(f.kind)) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"component_ref\":" << json_escape(f.component_ref) << ","
          << "\"component_uuid\":" << (f.component_uuid.empty() ? "null" : json_escape(f.component_uuid)) << ","
          << "\"pad_name\":" << json_escape(f.pin_number) << ","
          << "\"pin_function\":" << json_escape(f.pin_function) << ","
          << "\"pin_number\":" << json_escape(f.pin_number) << ","
          << "\"pin_uuid\":" << (f.pin_uuid.empty() ? "null" : json_escape(f.pin_uuid)) << ","
          << "\"net_name\":" << json_escape(f.net_name) << ","
          << "\"glyph_kind\":" << json_escape(f.glyph_kind) << ","
          << "\"glyph_text\":" << (f.glyph_text.empty() ? "null" : json_escape(f.glyph_text)) << ","
          << "\"glyph_uuid\":" << (f.glyph_uuid.empty() ? "null" : json_escape(f.glyph_uuid)) << ","
          << "\"layer\":" << json_escape(f.layer) << ","
          << "\"position_mm\":[" << json_num(f.position_um.x / 1000.0, 4) << "," << json_num(f.position_um.y / 1000.0, 4) << "],"
          << "\"pin_position_mm\":";
        if (f.pin_position_um) {
            o << "[" << json_num(f.pin_position_um->x / 1000.0, 4) << "," << json_num(f.pin_position_um->y / 1000.0, 4) << "]";
        } else {
            o << "null";
        }
        o << ",\"distance_to_target_mm\":" << json_opt_num(f.distance_to_target_um, 0.001, 4)
          << ",\"distance_to_nearest_other_mm\":" << json_opt_num(f.distance_to_nearest_other_um, 0.001, 4)
          << ",\"reason\":" << json_escape(f.reason)
          << "}" << (i + 1 < ss.findings.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"polarity_decisions\": [";
    for (std::size_t i = 0; i < ss.polarity_decisions.size(); ++i) {
        const auto& d = ss.polarity_decisions[i];
        if (i) o << ",";
        o << "\n      {"
          << "\"component_ref\":" << json_escape(d.component_ref) << ","
          << "\"component_uuid\":" << json_escape(d.component_uuid) << ","
          << "\"pad_name\":" << json_escape(d.pad_name) << ","
          << "\"pin_uuid\":" << json_escape(d.pin_uuid) << ","
          << "\"pin_function\":" << json_escape(d.pin_function) << ","
          << "\"net_name\":" << json_escape(d.net_name) << ","
          << "\"glyph_text\":" << json_escape(d.glyph_text) << ","
          << "\"glyph_uuid\":" << json_escape(d.glyph_uuid) << ","
          << "\"polarity\":" << json_escape(d.polarity) << ","
          << "\"reason\":" << json_escape(d.reason) << "}";
    }
    o << "\n    ]\n  }";
    return o.str();
}

std::string format_via_stubs_json(const ViaStubReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"status\":" << json_escape(report.status) << ",\"via_count\":" << report.via_count
      << ",\"stub_count\":" << report.stub_count;
    auto rows = [&](const std::vector<ViaStub>& stubs) {
        o << "[";
        for (std::size_t i = 0; i < stubs.size(); ++i) {
            const auto& s = stubs[i];
            o << (i ? "," : "") << "{\"via_index\":" << s.via_index << ",\"net\":" << json_escape(s.net)
              << ",\"side\":" << json_escape(s.side) << ",\"contact_layer\":" << json_escape(s.contact_layer)
              << ",\"end_layer\":" << json_escape(s.end_layer) << ",\"length_um\":" << json_num(s.length_um)
              << ",\"quarter_wave_ghz\":" << json_opt_num(s.quarter_wave_ghz, 1, 8)
              << ",\"backdrilled\":" << (s.backdrilled ? "true" : "false")
              << ",\"min_um\":" << json_opt_num(s.min_um) << ",\"max_um\":" << json_opt_num(s.max_um)
              << ",\"contact_at_risk\":" << (!s.min_um ? "null" : s.contact_at_risk ? "true" : "false")
              << ",\"limit_um\":" << json_opt_num(s.limit_um)
              << ",\"comparison\":" << json_escape(s.comparison) << "}";
        }
        o << "]";
    };
    o << ",\"longest\":";
    rows(report.longest);
    o << ",\"exceeded\":";
    rows(report.exceeded);
    o << ",\"attention\":";
    rows(report.attention);
    o << ",\"unmatched_classes\":[";
    for (std::size_t i = 0; i < report.unmatched_classes.size(); ++i)
        o << (i ? "," : "") << json_escape(report.unmatched_classes[i]);
    o << "]";
    o << ",\"unknown\":[";
    for (std::size_t i = 0; i < report.unknown.size(); ++i) {
        const auto& u = report.unknown[i];
        o << (i ? "," : "") << "{\"via_index\":" << u.via_index << ",\"net\":" << json_escape(u.net)
          << ",\"reason\":" << json_escape(u.reason) << "}";
    }
    o << "]}";
    return o.str();
}

std::string format_board_audit_json(const BoardAuditReport& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n";
    o << "  \"schema_version\": " << report.schema_version << ",\n";
    o << "  \"read_only\": " << (report.read_only ? "true" : "false") << ",\n";

    o << "  \"via_stubs\": " << format_via_stubs_json(report.via_stubs) << ",\n";
    // Stackup impedances.
    o << "  \"stackup_impedances\": [\n";
    for (std::size_t i = 0; i < report.stackup_impedances.size(); ++i) {
        const auto& s = report.stackup_impedances[i];
        o << "    {"
          << "\"layer\":" << json_escape(s.layer) << ","
          << "\"topology\":" << json_escape(impedance_topology_name(s.topology)) << ","
          << "\"stackup_ready\":" << (s.stackup_ready ? "true" : "false") << ","
          << "\"refusal_reason\":" << (s.refusal_reason.empty() ? "null" : json_escape(s.refusal_reason)) << ","
          << "\"missing_fields\":[";
        for (std::size_t j = 0; j < s.missing_fields.size(); ++j) {
            if (j) o << ",";
            o << json_escape(s.missing_fields[j]);
        }
        o << "],\"single_ended\":";
        if (s.single_ended) write_inverse_json(o, *s.single_ended);
        else o << "null";
        o << ",\"differential\":";
        if (s.differential) write_inverse_json(o, *s.differential);
        else o << "null";
        o << "}" << (i + 1 < report.stackup_impedances.size() ? "," : "") << "\n";
    }
    o << "  ],\n";

    // Signal integrity audit.
    o << "  \"signal_integrity\": {\n";
    if (report.si.routed) o << "    \"routed\": " << format_si_json(*report.si.routed) << ",\n";
    o << "    \"check_impedance\": " << json_escape(check_status_name(report.si.check_impedance)) << ",\n";
    o << "    \"check_reference_planes\": " << json_escape(check_status_name(report.si.check_reference_planes)) << ",\n";
    o << "    \"check_return_vias\": " << json_escape(check_status_name(report.si.check_return_vias)) << ",\n";
    o << "    \"check_gate_loops\": " << json_escape(check_status_name(report.si.check_gate_loops)) << ",\n";
    o << "    \"audited_net_count\": " << report.si.audited_net_count << ",\n";
    o << "    \"audited_segment_count\": " << report.si.audited_segment_count << ",\n";
    o << "    \"audited_transition_count\": " << report.si.audited_transition_count << ",\n";
    o << "    \"impedance_unavailable_reasons\": [";
    for (std::size_t i = 0; i < report.si.impedance_unavailable_reasons.size(); ++i) {
        if (i) o << ",";
        o << json_escape(report.si.impedance_unavailable_reasons[i]);
    }
    o << "],\n";
    o << "    \"impedance_deviations\": [\n";
    for (std::size_t i = 0; i < report.si.impedance_deviations.size(); ++i) {
        const auto& d = report.si.impedance_deviations[i];
        o << "      {"
          << "\"net\":" << json_escape(d.net_name) << ","
          << "\"layer\":" << json_escape(d.layer) << ","
          << "\"is_differential\":" << (d.is_differential ? "true" : "false") << ","
          << "\"start_mm\":[" << json_num(d.start_um.x / 1000.0, 4) << "," << json_num(d.start_um.y / 1000.0, 4) << "],"
          << "\"end_mm\":[" << json_num(d.end_um.x / 1000.0, 4) << "," << json_num(d.end_um.y / 1000.0, 4) << "],"
          << "\"width_um\":" << json_num(d.width_um, 2) << ","
          << "\"gap_um\":" << json_opt_num(d.gap_um, 1.0, 2) << ","
          << "\"measured_ohm\":" << json_num(d.measured_ohm, 3) << ","
          << "\"target_ohm\":" << json_num(d.target_ohm, 3) << ","
          << "\"deviation_ohm\":" << json_num(d.deviation_ohm, 3) << ","
          << "\"equation_id\":" << json_escape(d.equation_id) << ","
          << "\"reason\":" << json_escape(d.reason)
          << "}" << (i + 1 < report.si.impedance_deviations.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"reference_splits\": [\n";
    for (std::size_t i = 0; i < report.si.reference_splits.size(); ++i) {
        const auto& s = report.si.reference_splits[i];
        o << "      {"
          << "\"net\":" << json_escape(s.net_name) << ","
          << "\"signal_layer\":" << json_escape(s.signal_layer) << ","
          << "\"reference_layer\":" << json_escape(s.reference_layer) << ","
          << "\"kind\":" << json_escape(reference_split_kind_name(s.kind)) << ","
          << "\"start_mm\":[" << json_num(s.start_um.x / 1000.0, 4) << "," << json_num(s.start_um.y / 1000.0, 4) << "],"
          << "\"end_mm\":[" << json_num(s.end_um.x / 1000.0, 4) << "," << json_num(s.end_um.y / 1000.0, 4) << "],"
          << "\"gap_length_mm\":" << json_num(s.gap_length_um / 1000.0, 4) << ","
          << "\"reason\":" << json_escape(s.reason)
          << "}" << (i + 1 < report.si.reference_splits.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"reference_transitions\": " << format_reference_transitions_json(report.si) << ",\n";
    if (!report.si.pad_cutouts.empty())
        o << "    \"pad_cutouts\": " << format_pad_cutouts_json(report.si.pad_cutouts, json_escape) << ",\n";
    o << "    \"return_via_findings\": [\n";
    for (std::size_t i = 0; i < report.si.return_via_findings.size(); ++i) {
        const auto& r = report.si.return_via_findings[i];
        o << "      {"
          << "\"net\":" << json_escape(r.net_name) << ","
          << "\"pos_mm\":[" << json_num(r.via_pos_um.x / 1000.0, 4) << "," << json_num(r.via_pos_um.y / 1000.0, 4) << "],"
          << "\"from_layer\":" << json_escape(r.from_layer) << ","
          << "\"to_layer\":" << json_escape(r.to_layer) << ","
          << "\"from_ref_layer\":" << json_escape(r.from_ref_layer) << ","
          << "\"to_ref_layer\":" << json_escape(r.to_ref_layer) << ","
          << "\"nearest_return_via_mm\":" << json_opt_num(r.nearest_return_via_um, 0.001, 4) << ","
          << "\"max_allowed_mm\":" << json_num(r.max_allowed_um / 1000.0, 4) << ","
          << "\"reason\":" << json_escape(r.reason)
          << "}" << (i + 1 < report.si.return_via_findings.size() ? "," : "") << "\n";
    }
    o << "    ],\n";
    o << "    \"gate_loops\": " << format_gate_loop_summaries_json(report.si.gate_loops) << ",\n";
    o << "    \"gate_loop_hazards\": " << format_gate_loop_hazards_json(report.si.gate_loop_hazards);
    if (report.si.two_layer_return_path.has_value()) {
        const auto& tl = *report.si.two_layer_return_path;
        o << ",\n    \"two_layer_return_path\": {"
          << "\"applicable\": " << (tl.applicable ? "true" : "false") << ", "
          << "\"bottom_layer_signal_length_mm\": " << json_num(tl.bottom_layer_signal_length_mm, 4) << ", "
          << "\"total_signal_length_mm\": " << json_num(tl.total_signal_length_mm, 4) << ", "
          << "\"bottom_signal_ratio\": " << json_num(tl.bottom_signal_ratio, 4) << ", "
          << "\"bottom_signal_segment_count\": " << tl.bottom_signal_segment_count << ", "
          << "\"connector_radius_mm\": " << json_num(tl.connector_radius_mm, 3) << ", "
          << "\"total_connectors\": " << tl.total_connectors << ", "
          << "\"connectors_with_stitching\": " << tl.connectors_with_stitching << ", "
          << "\"connectors_missing_stitching\": " << tl.connectors_missing_stitching << ", "
          << "\"connectors\": [";
        for (std::size_t ci = 0; ci < tl.connectors.size(); ++ci) {
            const auto& cm = tl.connectors[ci];
            if (ci) o << ", ";
            o << "{\"ref\": " << json_escape(cm.ref)
              << ", \"stitching_vias_within_radius\": " << cm.stitching_vias_within_radius
              << ", \"nearest_stitch_via_mm\": " << json_opt_num(cm.nearest_stitch_via_mm, 1.0, 4)
              << ", \"meets_minimum\": " << (cm.meets_minimum ? "true" : "false") << "}";
        }
        o << "]}\n";
    } else {
        o << "\n";
    }
    o << "  },\n";
    o << "  \"signal_boundaries\": " << format_signal_boundary_audit_json(report.signal_boundaries) << ",\n";

    // Hygiene audit.
    const auto& c = report.hygiene.counts;
    o << "  \"hygiene\": {\n";
    o << "    \"counts\": {"
      << "\"total\":" << c.total() << ","
      << "\"orphan_stubs\":" << c.orphan_stubs << ","
      << "\"redundant_loops\":" << c.redundant_loops << ","
      << "\"acute_acid_traps\":" << c.acute_acid_traps << ","
      << "\"soft_sliver_joints\":" << c.soft_sliver_joints << ","
      << "\"dangling_vias\":" << c.dangling_vias << ","
      << "\"long_off_grid_segments\":" << c.long_off_grid_segments << ","
      << "\"awkward_pad_entries\":" << c.awkward_pad_entries << ","
      << "\"mounting_hole_hazards\":" << c.mounting_hole_hazards << ","
      << "\"fiducial_clearance_hazards\":" << c.fiducial_clearance_hazards << ","
      << "\"solder_mask_hazards\":" << c.solder_mask_hazards << ","
      << "\"pour_intrusions\":" << c.pour_intrusions << ","
      << "\"silkscreen_hazards\":" << c.silkscreen_hazards
      << "},\n";
    o << "    \"pours\": " << format_pour_audit_json(report.hygiene.pours) << ",\n";
    o << "    \"findings\": [\n";
    for (std::size_t i = 0; i < report.hygiene.findings.size(); ++i) {
        const auto& f = report.hygiene.findings[i];
        o << "      {"
          << "\"kind\":" << json_escape(hygiene_kind_name(f.kind)) << ","
          << "\"severity\":" << json_escape(f.severity) << ","
          << "\"net\":" << json_escape(f.net_name) << ","
          << "\"layer\":" << json_escape(f.layer) << ","
          << "\"pos_mm\":[" << json_num(f.pos_um.x / 1000.0, 4) << "," << json_num(f.pos_um.y / 1000.0, 4) << "],"
          << "\"measured_value\":" << json_opt_num(f.measured_value, 1.0, 3) << ","
          << "\"threshold_value\":" << json_opt_num(f.threshold_value, 1.0, 3) << ","
          << "\"reference\":" << (f.reference.empty() ? "null" : json_escape(f.reference)) << ","
          << "\"reason\":" << json_escape(f.reason)
          << "}" << (i + 1 < report.hygiene.findings.size() ? "," : "") << "\n";
    }
    o << "    ]\n";
    o << "  },\n";

    o << "  \"semantic_silkscreen\": " << format_semantic_silkscreen_json(report.semantic_silkscreen) << ",\n";

    // Gate history.
    o << "  \"gate_history\": [\n";
    for (std::size_t i = 0; i < report.gate_history.size(); ++i) {
        const auto& g = report.gate_history[i];
        o << "    {"
          << "\"step_name\":" << json_escape(g.step_name) << ","
          << "\"accepted\":" << (g.accepted ? "true" : "false") << ","
          << "\"rolled_back\":" << (g.rolled_back ? "true" : "false") << ","
          << "\"reason\":" << json_escape(g.reason) << ","
          << "\"before\":";
        write_grade_json(o, g.before);
        o << ",\"after\":";
        write_grade_json(o, g.after);
        o << "}" << (i + 1 < report.gate_history.size() ? "," : "") << "\n";
    }
    o << "  ],\n";

    o << "  \"antipad_sliver_audit\": "
      << format_antipad_sliver_audit_json(report.antipad_sliver, 2) << ",\n";
    o << "  \"parallel_runs\": " << format_parallel_runs_json(report.parallel_runs) << ",\n";
    if (report.pick_and_place)
        o << "  \"pick_and_place\": " << format_pick_and_place_json(*report.pick_and_place) << ",\n";
    if (report.regulator_feedback)
        o << "  \"regulator_feedback\": " << format_regulator_feedback_json(*report.regulator_feedback) << ",\n";
    if (report.tool_access)
        o << "  \"tool_access\": " << format_tool_access_json(*report.tool_access) << ",\n";
    if (report.assembly_variant)
        o << "  \"assembly_variant\": " << format_assembly_variant_json(*report.assembly_variant) << ",\n";
    o << "  \"passive_entry\": " << format_passive_entry_json(report.passive_entry) << ",\n";
    o << "  \"assembly_placement\": "
      << format_assembly_placement_audit_json(report.assembly_placement) << ",\n";
    if (report.dft_coverage)
        o << "  \"dft_coverage\": " << format_dft_coverage_json(*report.dft_coverage) << ",\n";
    if (report.test_access)
        o << "  \"test_access\": " << format_test_access_json(*report.test_access) << ",\n";
    if (!report.connector_mating.findings.empty())
        o << "  \"connector_mating\": " << format_connector_mating_json(report.connector_mating) << ",\n";
    o << "  \"commutation_loop_audit\": "
      << format_commutation_loop_audit_json(report.commutation_loops, 2) << ",\n";
    if (report.panel)
        o << "  \"panel\": " << format_panel_audit_json(*report.panel) << ",\n";
    if (!report.placement_rules.empty())
        o << "  \"placement_rules\": " << format_placement_rules_json(report.placement_rules) << ",\n";
    if (!report.placement_intent.empty())
        o << "  \"placement_intent\": " << format_placement_audit_json(report.placement_intent) << ",\n";
    o << "  \"inside_corners\": " << format_inside_corners_json(report.inside_corners) << ",\n";
    o << "  \"open_pins\": " << format_open_pins_json(report.open_pins) << ",\n";
    o << "  \"fab_profile\": " << format_fab_profile_audit_json(report.fab_profile) << ",\n";
    if (report.fab_weight_mask)
        o << "  \"fab_weight_mask\": " << format_fab_weight_mask_json(*report.fab_weight_mask, json_escape) << ",\n";
    o << "  \"finding_witnesses\": " << format_finding_witness_bundle_json(report.finding_witnesses) << ",\n";
    o << "  \"copper_density\": " << format_density_json(report.copper_density, json_escape) << ",\n";
    if (!report.net_bounds.empty())
        o << "  \"net_bounds\": " << format_net_bounds_json(report.net_bounds) << ",\n";
    if (!report.insulation.empty())
        o << "  \"insulation\": " << format_insulation_json(report.insulation) << ",\n";
    if (!report.copper_overlap.empty())
        o << "  \"copper_overlap\": " << format_copper_overlap_json(report.copper_overlap) << ",\n";
    if (!report.diff_channels.empty())
        o << "  \"diff_channels\": " << format_diff_channels_array_json(report.diff_channels) << ",\n";
    if (!report.protection_checks.empty())
        o << "  \"protection_checks\": " << format_protection_checks_json(report.protection_checks) << ",\n";
    if (report.ground_joins.active())
        o << "  \"ground_joins\": " << format_ground_joins_json(report.ground_joins) << ",\n";
    if (report.rule_coverage)
        o << "  \"rule_coverage\": " << format_rule_coverage_json(*report.rule_coverage) << ",\n";
    if (!report.vmin_signoff.empty())
        o << "  \"vmin_signoff\": " << format_vmin_signoff_list_json(report.vmin_signoff) << ",\n";
    if (report.passive_ratings)
        o << "  \"passive_ratings\": " << format_passive_ratings_json(*report.passive_ratings) << ",\n";
    if (report.pdn_cavity)
        o << "  \"pdn_cavity\": " << format_pdn_cavity_json(*report.pdn_cavity) << ",\n";
    if (report.pdn_impedance)
        o << "  \"pdn_impedance\": " << format_pdn_impedance_json(*report.pdn_impedance) << ",\n";
    if (!report.sense_tap_audit.empty())
        o << "  \"sense_tap_audit\": " << format_sense_tap_audit_json(report.sense_tap_audit) << ",\n";
    if (report.power_stage_pours.enabled)
        o << "  \"power_stage_pours\": " << format_power_stage_audit_json(report.power_stage_pours) << ",\n";

    if (!report.zone_signature.zones.empty())
        o << "  \"zone_signature\": " << report.zone_signature.to_json() << ",\n";
    if (report.zone_fill_check.zones_checked > 0)
        o << "  \"zone_fill_check\": " << report.zone_fill_check.to_json() << ",\n";

    // Single designer verdict.
    o << "  \"verdict\": ";
    if (report.verdict) {
        const auto& v = *report.verdict;
        o << "{"
          << "\"verdict\":" << json_escape(v.verdict_name) << ","
          << "\"exit_code\":" << v.exit_code << ","
          << "\"exit_code_policy\":" << json_escape(v.exit_code_policy) << ","
          << "\"rule_checks\":" << v.rule_checks.to_json() << ","
          << "\"summary\":" << json_escape(v.summary) << ","
          << "\"reasons\":[";
        for (std::size_t i = 0; i < v.reasons.size(); ++i) {
            if (i) o << ",";
            o << json_escape(v.reasons[i]);
        }
        o << "],\"checks_not_run\":[";
        for (std::size_t i = 0; i < v.checks_not_run.size(); ++i) {
            if (i) o << ",";
            o << json_escape(v.checks_not_run[i]);
        }
        o << "]}\n";
    } else {
        o << "null\n";
    }
    o << "}\n";
    return o.str();
}

}  // namespace kr
