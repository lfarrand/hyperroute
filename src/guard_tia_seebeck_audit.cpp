// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/guard_tia_seebeck_audit.hpp"
#include "kr/spice_sim.hpp"
#include <cmath>
#include <complex>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
bool named(const std::string &s) {
    return s.find_first_not_of(" \t\r\n") != std::string::npos;
}

bool positive(double x) { return std::isfinite(x) && x > 0; }

bool valid(Box b) {
    return positive(b.x1 - b.x0) && positive(b.y1 - b.y0);
}

bool covers(Box outer, Box inner) {
    return valid(outer) && outer.contains({inner.x0, inner.y0}) && outer.contains({inner.x1, inner.y1});
}

bool overlaps(Box a, Box b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// The two horizontal bars span the corners. Require one common through
// connection on each side. A centre on the edge is insufficient evidence.
double inspect(const GuardCoupon &g, const GuardDrive &drive, std::vector<std::string> &faults) {
    if (drive.source == GuardSource::tia_output || (!g.output_net.empty() && drive.net == g.output_net))
        faults.emplace_back("output-driven guard");
    if ((drive.source != GuardSource::buffer && drive.source != GuardSource::input_reference) ||
        !named(drive.qualification) || !named(drive.net) || !named(g.output_net) || !named(g.summing_net) ||
        drive.net == g.summing_net || g.output_net == g.summing_net ||
        !drive.offset_v || !std::isfinite(*drive.offset_v))
        faults.emplace_back("unqualified guard source");

    Box node = g.feedback_input;
    if (!valid(node) || !valid(g.output_pad) || !covers(g.region, g.output_pad) || g.summing_node.empty())
        faults.emplace_back("missing input or output geometry");
    for (Box land : g.summing_node) {
        if (!valid(land)) faults.emplace_back("invalid summing node");
        node.add(land);
    }
    if (g.copper_layers < 2 || g.inner_voids.size() != g.copper_layers - 2 ||
        !std::ranges::all_of(g.inner_voids, [&](Box b) { return covers(b, node); }))
        faults.emplace_back("inner copper cutout incomplete");

    double gap = 0;
    for (const auto &face : g.faces) {
        const auto &[top, bottom, left, right] = face.bars;
        const auto t = top.copper, b = bottom.copper, l = left.copper, r = right.copper;
        const Box inside{l.x1, t.y1, r.x0, b.y0};
        if (!covers(inside, node) || overlaps(inside, g.output_pad) ||
            t.x0 > l.x0 || b.x0 > l.x0 || t.x1 < r.x1 || b.x1 < r.x1 ||
            l.y0 > t.y1 || r.y0 > t.y1 || l.y1 < b.y0 || r.y1 < b.y0)
            faults.emplace_back("open guard or exposed input");
        const double clearance = std::min({node.x0 - inside.x0, inside.x1 - node.x1,
                                           node.y0 - inside.y0, inside.y1 - node.y1});
        if (!positive(clearance)) faults.emplace_back("guard touches input");
        gap = gap == 0 ? clearance : std::min(gap, clearance);
        for (const auto &bar : face.bars) {
            if (bar.net == g.output_net) faults.emplace_back("output-driven guard");
            if (bar.net != drive.net || !valid(bar.copper) || !covers(g.region, bar.copper) ||
                overlaps(g.output_pad, bar.copper))
                faults.emplace_back("invalid guard copper or net");
            if (!covers(bar.mask_opening, bar.copper)) faults.emplace_back("solder-mask bridge");
            if (!face.legend_ink || std::ranges::any_of(*face.legend_ink, [&](Box ink) {
                    return !valid(ink) || overlaps(ink, bar.copper);
                }))
                faults.emplace_back("legend bridge or unknown opening");
        }
    }
    for (const auto &v : g.stitches) {
        if (v.net == g.output_net) faults.emplace_back("output-driven guard");
        if (v.net != drive.net) faults.emplace_back("wrong guard stitch net");
    }
    for (std::size_t i = 0; i < 4; ++i) {
        if (!std::ranges::any_of(g.stitches, [&](const GuardStitch &v) {
                const auto within = [&](const GuardFace &f) {
                    const auto b = f.bars[i].copper;
                    return b.x0 < v.centre_um.x && v.centre_um.x < b.x1 &&
                           b.y0 < v.centre_um.y && v.centre_um.y < b.y1;
                };
                return v.through && v.net == drive.net && within(g.faces[0]) && within(g.faces[1]);
            }))
            faults.emplace_back("missing guard stitch");
    }
    return gap;
}

std::optional<GuardLeakage> leakage(const GuardTiaInput &in) {
    if (!positive(in.bulk_ohm) || !positive(in.pitch_um) || !in.output_minus_input_v ||
        !std::isfinite(*in.output_minus_input_v)) return {};
    const auto &g = in.layout;
    SurfaceLayout layout{g.region, in.pitch_um, {}, {}};
    const auto add = [&](std::size_t index, Box b) { layout.lands.push_back({index, b, b}); };
    for (Box b : g.summing_node) add(0, b);
    add(0, g.feedback_input);
    add(1, g.output_pad);
    SurfaceCircuit bias{{0., in.output_minus_input_v}, {}};
    const auto bare = solve_surface_flux(layout, bias, in.film);
    for (const auto &bar : g.faces.front().bars) add(2, bar.copper);
    bias.fixed_v.push_back(in.drive.offset_v);
    const auto guarded = solve_surface_flux(layout, bias, in.film);
    if (bare.unassessed || guarded.unassessed) return {};
    // A surface guard earns no credit for the parallel bulk insulation path.
    const double a = bare.nodes[0].leakage_into_node_a * 1e15;
    const double b = guarded.nodes[0].leakage_into_node_a * 1e15;
    const double bulk = std::abs(*in.output_minus_input_v) * 1e15 / in.bulk_ohm;
    if (!std::isfinite(std::abs(a) + bulk) || !std::isfinite(std::abs(b) + bulk)) return {};
    return GuardLeakage{a, b, bulk, std::abs(a) + bulk, std::abs(b) + bulk};
}

// Break the loop at the output. A unity AC stimulus drives Rf || Cf.
// The non-inverting replica of A(s) gives the return ratio without its minus sign.
std::string loop_deck(const TiaModel &m, const GuardDrive &d, double guard_pf) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << "Vtest out 0 AC 1\nRf out sum " << m.feedback_ohm
        << "\nGamp 0 loop sum 0 1\nRp loop 0 " << m.dc_gain << "\nCp loop 0 "
        << 1. / (2 * std::numbers::pi * m.gain_bandwidth_hz)
        << "\nRdrive guard 0 " << d.resistance_ohm << '\n';
    const auto cap = [&](const char *card, double pf) {
        if (pf > 0) out << card << pf * 1e-12 << '\n';
    };
    cap("Cf out sum ", *m.feedback_pf);
    cap("Cd sum 0 ", *m.diode_pf);
    cap("Camp sum 0 ", *m.amplifier_pf);
    cap("Cstray sum 0 ", *m.stray_pf);
    cap("Cguard sum guard ", guard_pf);
    cap("Cload guard 0 ", d.load_pf);
    out << ".ac dec 100 0.01 1e10\n.probe loop\n";
    return out.str();
}

std::optional<TiaStability> stability(const TiaModel &m, const GuardDrive &d, double gap) {
    const double cg = m.guard_pf_um / gap;
    if (!positive(cg) || !positive(d.load_pf) || !positive(d.qualified_limit_pf) ||
        !positive(d.resistance_ohm) || !positive(m.feedback_ohm) || !positive(m.gain_bandwidth_hz) ||
        !std::isfinite(m.dc_gain) || m.dc_gain <= 1 || !positive(m.amplifier_pf.value_or(0)))
        return {};
    for (auto c : {m.diode_pf, m.stray_pf, m.feedback_pf})
        if (!c || !std::isfinite(*c) || *c < 0) return {};
    const double fixed = *m.diode_pf + *m.amplifier_pf + *m.stray_pf;
    if (!positive(fixed + cg) || !positive(cg + d.load_pf)) return {};

    // Yguard = s Cg in series with (Rdrive || Cload). Solve |A beta| = 1.
    const auto loop = [&](double hz) {
        const std::complex<double> s{0, 2 * std::numbers::pi * hz};
        const auto amp = m.dc_gain / (1. + s * (m.dc_gain / (2 * std::numbers::pi * m.gain_bandwidth_hz)));
        const auto feedback = 1. / m.feedback_ohm + s * (*m.feedback_pf * 1e-12);
        const auto driver = 1. / d.resistance_ohm + s * (d.load_pf * 1e-12);
        const auto coupling = s * (cg * 1e-12);
        return amp * feedback / (feedback + s * (fixed * 1e-12) + coupling * driver / (coupling + driver));
    };
    double lo = 0.01, hi = 1e10;
    if (!(std::abs(loop(lo)) > 1 && std::abs(loop(hi)) < 1)) return {};
    for (int i = 0; i < 64; ++i) {
        const double mid = std::sqrt(lo * hi);
        if (std::abs(loop(mid)) > 1) lo = mid;
        else hi = mid;
    }
    const double degrees = 180 + std::arg(loop(hi)) * 180 / std::numbers::pi;
    const auto deck = loop_deck(m, d, cg);
    try {
        const auto ac = simulate_spice(deck);
        if (!ac.passed || ac.probes.empty()) return {};
        const auto &metrics = ac.probes.front().metrics;
        const auto pm = metrics.find("phase_margin");
        if (pm == metrics.end() || !(std::abs(pm->second - degrees) < 0.02)) return {};
        return TiaStability{gap, cg, fixed + cg, cg + d.load_pf, d.qualified_limit_pf,
                            degrees, pm->second, deck};
    } catch (const std::runtime_error &) {
        return {};
    }
}

std::optional<DifferentialEmf> thermal_emf(const GuardTiaInput &in) {
    DifferentialEmf result;
    const auto &a = in.legs[0], &b = in.legs[1];
    if (a.empty() || b.empty() || a.front().from != b.front().from || a.back().to != b.back().to)
        return {};
    for (std::size_t i = 0; i < in.legs.size(); ++i) {
        auto previous = a.front().from;
        for (const auto &j : in.legs[i]) {
            if (j.from != previous || !j.local_c || !(*j.local_c >= -273.15)) return {};
            for (const auto *metal : {&j.from, &j.to}) {
                const auto it = in.metals.find(*metal);
                if (!named(*metal) || it == in.metals.end() || !named(it->second.measurement) ||
                    !it->second.uv_per_k) return {};
            }
            // The common reference temperature cancels for matching endpoints.
            result.leg_uv[i] += (*in.metals.at(j.to).uv_per_k - *in.metals.at(j.from).uv_per_k) * *j.local_c;
            previous = j.to;
        }
    }
    result.offset_uv = result.leg_uv[0] - result.leg_uv[1];
    if (!std::isfinite(result.offset_uv)) return {};
    return result;
}
} // namespace

GuardTiaReport audit_guard_tia_seebeck(const GuardTiaInput &in) {
    GuardTiaReport r;
    const double gap = inspect(in.layout, in.drive, r.faults);
    if (r.faults.empty()) {
        r.leakage = leakage(in);
        r.stability = stability(in.tia, in.drive, gap);
    }
    if (!r.leakage || !positive(in.leakage_limit_fa)) r.faults.emplace_back("leakage unassessed");
    else if (r.leakage->guarded_fa > in.leakage_limit_fa) r.faults.emplace_back("leakage over budget");
    if (!r.stability) r.faults.emplace_back("TIA or guard drive unassessed");
    else {
        const auto &s = *r.stability;
        if (s.drive_pf > s.limit_pf) r.faults.emplace_back("guard load exceeds qualification");
        if (std::min(s.analytic_deg, s.spice_deg) < 45) r.faults.emplace_back("phase margin below 45 deg");
    }
    r.emf = thermal_emf(in);
    if (!r.emf || !positive(in.offset_limit_uv)) r.faults.emplace_back("thermal EMF unassessed");
    else if (std::abs(r.emf->offset_uv) > in.offset_limit_uv) r.faults.emplace_back("thermal EMF over budget");
    return r;
}
} // namespace kr
