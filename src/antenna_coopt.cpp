// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_coopt.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Complex = std::complex<double>;
constexpr double tau = 2 * std::numbers::pi;
constexpr double z0 = 50;
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr std::array axes{&RadiatorGeometry::branch_mm, &RadiatorGeometry::stub_mm,
    &RadiatorGeometry::gap_mm, &RadiatorGeometry::bevel_mm, &RadiatorGeometry::flare_mm,
    &RadiatorGeometry::tap_mm};

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

bool fraction(double x) { return x >= 0 && x <= 1; }

void validate_part(const CooptPart& p) {
    // IEC 60063 uses rounded decimal mantissas, especially in E24.
    constexpr int e24[] = {10,11,12,13,15,16,18,20,22,24,27,30,33,36,39,43,47,51,56,62,68,75,82,91};
    constexpr int e96[] = {
        100,102,105,107,110,113,115,118,121,124,127,130,133,137,140,143,
        147,150,154,158,162,165,169,174,178,182,187,191,196,200,205,210,
        215,221,226,232,237,243,249,255,261,267,274,280,287,294,301,309,
        316,324,332,340,348,357,365,374,383,392,402,412,422,432,442,453,
        464,475,487,499,511,523,536,549,562,576,590,604,619,634,649,665,
        681,698,715,732,750,768,787,806,825,845,866,887,909,931,953,976};
    require(p.value >= 1e-18 && p.value <= 1 && p.q_at_1ghz > 0 && std::isfinite(p.q_at_1ghz)
        && p.srf_hz > 0 && std::isfinite(p.srf_hz) && p.tolerance >= 0 && p.tolerance < 1,
        "Invalid RF part model");
    double v = p.value;
    while (v < 1 - 1e-12) v *= 10;
    const auto matches = [v](int code) {
        return std::abs(v - code / (code < 100 ? 10.0 : 100.0)) < 1e-10;
    };
    require(p.series == CooptSeries::e24 ? std::ranges::any_of(e24, matches)
                                         : std::ranges::any_of(e96, matches),
            "Part outside preferred series");
}

void validate(const CooptRequest& r) {
    require(!r.bands.empty() && !r.populations.empty() && !r.state.empty() &&
            !r.holdout.empty() && r.state != r.holdout, "Missing band, population or independent state");
    for (auto axis : axes)
        require(0 <= r.lower.*axis && r.lower.*axis <= r.start.*axis &&
                r.start.*axis <= r.upper.*axis && std::isfinite(r.upper.*axis),
                "Invalid geometry bounds");
    require(std::isfinite(r.width_mm) && std::isfinite(r.length_mm) &&
            r.etch_mm >= 0 && r.trace_mm > r.etch_mm && r.lower.gap_mm > r.etch_mm &&
            r.lower.branch_mm > 0 && r.lower.stub_mm > 0 &&
            r.upper.tap_mm <= r.lower.branch_mm && r.upper.bevel_mm <= r.lower.stub_mm &&
            r.upper.bevel_mm + r.upper.flare_mm <= r.width_mm &&
            std::max(r.upper.branch_mm, r.upper.stub_mm) <= r.length_mm &&
            r.upper.flare_mm + r.upper.gap_mm + 2 * (r.trace_mm + r.etch_mm) <= r.width_mm &&
            r.er_delta >= 0 && r.er - r.er_delta >= 1 && std::isfinite(r.er) &&
            r.cell_mm / 2 > 0 && r.cell_mm <= std::min(r.lower.branch_mm, r.lower.stub_mm),
            "Radiator or tolerance outside host");
    require(r.max_step_hz > 0 && r.max_step_hz <= 1e6, "Use at most 1 MHz spacing");
    for (const auto& p : r.populations) {
        if (p.series) validate_part(*p.series);
        if (p.shunt) validate_part(*p.shunt);
    }
    for (const auto& b : r.bands) {
        require(!b.name.empty() && b.low_hz > 0 && b.high_hz > b.low_hz &&
                std::isfinite(b.high_hz) && b.max_s11_db <= 0 && std::isfinite(b.max_s11_db)
                && fraction(b.min_efficiency) && std::abs(b.angle_deg) <= 180 &&
                (!b.min_realized_gain_dbi || std::isfinite(*b.min_realized_gain_dbi)), "Invalid mask");
        if (b.pair) {
            const auto& p = *b.pair;
            require(!p.transmitter.empty() && !p.receiver.empty() && p.reference_ps >= 0 &&
                    std::isfinite(p.reference_ps * tau * b.high_hz) && p.max_ripple_ps >= 0 &&
                    std::isfinite(p.max_ripple_ps) && fraction(p.min_fidelity) &&
                    p.null_floor > 0 && std::isfinite(p.null_floor), "Invalid pulse pair");
        }
    }
}

CooptGrid grid(const CooptRequest& r, std::size_t refinement) {
    CooptGrid result;
    for (const auto& b : r.bands) {
        const double span = b.high_hz - b.low_hz;
        const double intervals = std::max(128.0, std::ceil(span / r.max_step_hz)) * refinement;
        require(intervals <= 1000000 && (!b.pair || 8 * b.high_hz * intervals / span <= (1 << 21)),
                "Sweep or pulse record too large");
        auto& f = result.emplace_back();
        f.reserve(static_cast<std::size_t>(intervals) + 1);
        for (std::size_t i = 0; i <= intervals; ++i) {
            const double hz = std::lerp(b.low_hz, b.high_hz, i / intervals);
            require(f.empty() || hz > f.back(), "Unresolvable frequency spacing");
            f.push_back(hz);
        }
    }
    return result;
}

std::vector<CooptCorner> corners(const CooptRequest& r, const CooptPopulation& p) {
    std::vector<CooptCorner> extremes(1);
    auto split = [&](auto member, double delta) {
        if (delta == 0) return;
        const auto n = extremes.size();
        for (std::size_t i = 0; i < n; ++i) {
            auto other = extremes[i];
            extremes[i].*member = -delta;
            other.*member = delta;
            extremes.push_back(other);
        }
    };
    split(&CooptCorner::etch_mm, r.etch_mm);
    split(&CooptCorner::er_delta, r.er_delta);
    if (p.series) split(&CooptCorner::series_fraction, p.series->tolerance);
    if (p.shunt) split(&CooptCorner::shunt_fraction, p.shunt->tolerance);
    if (extremes.size() > 1) extremes.insert(extremes.begin(), CooptCorner{});
    return extremes;
}

Complex impedance(const CooptPart& p, double delta, double hz) {
    const double w = tau * hz, w0 = tau * 1e9, ws = tau * p.srf_hz;
    const double value = p.value * (1 + delta);
    // Skin-effect ESR, winding capacitance or package inductance fixed at
    // nominal SRF. Moving the component value also moves its self-resonance.
    const double loss = std::sqrt(hz / 1e9) / p.q_at_1ghz;
    const double stray = 1 / (ws * ws * p.value);
    if (p.kind == CooptKind::inductor)
        return 1.0 / (1.0 / Complex(w0 * p.value * loss, w * value) + Complex(0, w * stray));
    return {loss / (w0 * p.value), w * stray - 1 / (w * value)};
}

double db(double amplitude) { return amplitude == 0 ? -infinity : 20 * std::log10(amplitude); }

// Screening model only. Two mutually coupled quarter-wave current paths
// share a tap. Opening the flare lowers modal Q and excites a wide slot mode.
CooptBin surrogate(const CooptRequest& r, const CooptTrial& t, const CooptBand& b, double hz) {
    const auto& g = t.geometry;
    const auto& p = r.populations[t.population];
    const auto& c = t.corner;
    const double width = r.trace_mm + c.etch_mm;
    const double gap = g.gap_mm - c.etch_mm;
    const double er = (1 + r.er + c.er_delta) / 2;
    const double guided_mm = 299792458000.0 / (hz * std::sqrt(er));
    const double coupling = width / (gap + width);
    const double aperture = (g.flare_mm + g.bevel_mm) / r.width_mm;
    const auto mode = [&](double length, double q) {
        const double path = std::round(length / t.cell_mm) * t.cell_mm + 0.35 * width;
        const double ratio = 4 * path / guided_mm;
        return Complex(1, q * (ratio - 1 / ratio));
    };
    const Complex a = mode(g.branch_mm, 5 / (1 + 4 * aperture));
    const Complex d = mode(g.stub_mm + 0.25 * g.bevel_mm, 4 / (1 + 5 * aperture));
    const Complex mutual(0, 0.7 * coupling);
    const double tap = 0.7 + 0.3 * g.tap_mm / r.trace_mm;
    const double drive = 0.55 + coupling;
    const Complex coupled = (d + drive * drive * a - 2 * drive * mutual) / (a * d - mutual * mutual);
    const Complex slot = mode(g.stub_mm - 0.5 * g.bevel_mm, 0.65);
    const Complex y = (coupled * (1 - aperture) + aperture / slot) / (z0 * tap);
    const Complex series = p.series ? impedance(*p.series, c.series_fraction, hz) : Complex{};
    const Complex shunt = p.shunt ? 1.0 / impedance(*p.shunt, c.shunt_fraction, hz) : Complex{};
    const Complex load = 1.0 / (y + shunt);
    const Complex denominator = z0 + series + load;
    const Complex s11 = (series + load - z0) / denominator;
    const Complex voltage = 2.0 * load / denominator;
    const double radiation = 1 / (1 + 0.06 * std::sqrt(hz / 1e9) * r.trace_mm / width);
    const double efficiency = z0 * std::norm(voltage) * y.real() * radiation;
    const double broadside = std::cos(b.angle_deg * tau / 360);
    const double gain = efficiency * (0.3 + 1.4 * broadside * broadside);
    CooptBin bin{hz, s11, efficiency, db(std::sqrt(gain)), {}};
    if (b.pair) {
        // Fixed matched receive probe. Preserve feed and modal phase.
        const double phase = std::arg(voltage * y) - tau * hz * b.pair->reference_ps * 1e-12;
        bin.transfer = std::polar(std::sqrt(gain) / 2, phase);
    }
    return bin;
}

// Unscaled positive-sign transform for the real pulse cross-correlation.
// The bins start at the lower band edge. Restore the carrier after the FFT.
void inverse(std::vector<Complex>& x) {
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        auto bit = n / 2;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    for (std::size_t half = 1; half < n; half *= 2) {
        for (std::size_t k = 0; k < half; ++k) {
            const auto factor = std::polar(1.0, tau * k / (2 * half));
            for (auto j = k; j < n; j += 2 * half) {
                const auto v = x[j + half] * factor;
                x[j + half] = x[j] - v;
                x[j] += v;
            }
        }
    }
}

CooptPulseResult pulse(const UwbPair& pair, const std::vector<double>& f,
                       const std::vector<Complex>& h) {
    const double step = (f.back() - f.front()) / (f.size() - 1);
    // Adjacent phase increments unwrap after reference-plane removal.
    // As with any sampled phase, excess delay must be below 1/(2 df).
    std::vector<double> delays;
    for (std::size_t i = 1; i < h.size(); ++i)
        delays.push_back(-std::arg(h[i] * std::conj(h[i - 1])) / (tau * step));
    const double mean = std::accumulate(delays.begin(), delays.end(), 0.0) / delays.size();
    double ripple = 0;
    for (double delay : delays) ripple = std::max(ripple, std::abs(delay - mean));

    // Parseval: X*Y = |X|^2 H. Band-limit a Gaussian derivative with
    // spectral peak at midband. Zero padding gives >=8 lags per RF cycle.
    // Centre the lag record on measured delay so a pure line scores unity.
    const auto n = std::bit_ceil(static_cast<std::size_t>(std::ceil(8 * f.back() / step)));
    std::vector<Complex> correlation(n);
    double input = 0, output = 0;
    const int order = pair.pulse == UwbPulse::monocycle ? 1 : 5;
    for (std::size_t i = 0; i < f.size(); ++i) {
        const double u = 2 * f[i] / (f.front() + f.back());
        const double power = std::pow(u, 2 * order) * std::exp(-order * u * u);
        const double weight = (i == 0 || i + 1 == f.size()) ? power / 2 : power;
        input += weight;
        output += weight * std::norm(h[i]);
        correlation[i] = weight * h[i] * std::polar(1.0, tau * f[i] * mean);
    }
    inverse(correlation);
    double peak = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double lag = (i < n / 2 ? double(i) : double(i) - n) / (step * n);
        peak = std::max(peak, std::abs((correlation[i] * std::polar(1.0, tau * f.front() * lag)).real()));
    }
    const double fidelity = std::min(1.0, peak / std::sqrt(input * output));
    return {mean * 1e12, ripple * 1e12, fidelity,
            pair.max_ripple_ps - ripple * 1e12, fidelity - pair.min_fidelity};
}

CooptBandResult assess(const CooptBand& b, const std::vector<double>& grid_hz,
                       const std::vector<CooptBin>& bins) {
    CooptBandResult out;
    std::vector<Complex> transfer;
    out.samples = grid_hz.size();
    const bool ordered = std::adjacent_find(bins.begin(), bins.end(), [](const auto& l, const auto& r) {
        return !(l.hz < r.hz);
    }) == bins.end();
    if (!ordered || !std::ranges::includes(grid_hz, bins, {}, {}, &CooptBin::hz)) {
        out.unsupported_hz = grid_hz;
        return out;
    }
    std::size_t j = 0;
    for (double hz : grid_hz) {
        if (j == bins.size() || bins[j].hz != hz) {
            out.unsupported_hz.push_back(hz);
            continue;
        }
        const auto& x = bins[j++];
        const double reflected = std::norm(x.s11);
        if (!x.converged || !fraction(x.realized_efficiency) ||
            !(reflected + x.realized_efficiency <= 1 + 1e-9) ||
            (b.min_realized_gain_dbi && (!x.realized_gain_dbi || !std::isfinite(*x.realized_gain_dbi)))) {
            out.unsupported_hz.push_back(hz);
            continue;
        }
        const double s11 = db(std::abs(x.s11));
        if (!out.worst_s11_db || s11 > *out.worst_s11_db) {
            out.worst_s11_db = s11;
            out.worst_s11_hz = hz;
        }
        out.min_efficiency = std::min(out.min_efficiency.value_or(1), x.realized_efficiency);
        if (b.min_realized_gain_dbi)
            out.min_gain_dbi = std::min(out.min_gain_dbi.value_or(infinity), *x.realized_gain_dbi);
        if (s11 > b.max_s11_db || x.realized_efficiency < b.min_efficiency ||
            (b.min_realized_gain_dbi && *x.realized_gain_dbi < *b.min_realized_gain_dbi))
            out.mask_failures_hz.push_back(hz);
        if (b.pair) {
            if (!x.transfer || !(std::norm(*x.transfer) <= 1 + 1e-9))
                out.unsupported_hz.push_back(hz);
            else if (std::abs(*x.transfer) <= b.pair->null_floor || std::norm(*x.transfer) == 0)
                out.phase_null_hz.push_back(hz);
            else
                transfer.push_back(*x.transfer * std::polar(1.0, tau * hz * b.pair->reference_ps * 1e-12));
        }
    }
    if (!out.unsupported_hz.empty()) return out;
    out.s11_margin_db = b.max_s11_db - *out.worst_s11_db;
    out.efficiency_margin = *out.min_efficiency - b.min_efficiency;
    if (b.min_realized_gain_dbi) out.gain_margin_db = *out.min_gain_dbi - *b.min_realized_gain_dbi;
    if (!out.phase_null_hz.empty()) return out;
    out.passed = out.mask_failures_hz.empty();
    if (b.pair) {
        out.pulse = pulse(*b.pair, grid_hz, transfer);
        out.passed &= out.pulse->ripple_margin_ps >= 0 && out.pulse->fidelity_margin >= 0;
    }
    return out;
}

CooptRecord evaluate(const CooptRequest& r, const CooptSolve& solve, const CooptTrial& t,
                     const CooptGrid& frequencies) {
    CooptRecord record;
    record.trial = t;
    std::optional<CooptSweep> sweep;
    if (solve) {
        sweep = solve(r, t, frequencies);
        record.verification_tier = "unverified";
        if (!sweep || sweep->calibration_id.empty() || sweep->trial != t ||
            sweep->bands.size() != r.bands.size()) {
            for (const auto& band : frequencies) {
                auto& failed = record.bands.emplace_back();
                failed.samples = band.size();
                failed.unsupported_hz = band;
            }
            return record;
        }
        record.source = sweep->source;
        record.calibration_id = sweep->calibration_id;
    } else {
        record.verification_tier = "analytical_surrogate";
    }
    record.complete = record.passed = true;
    for (std::size_t i = 0; i < r.bands.size(); ++i) {
        std::vector<CooptBin> bins;
        if (sweep) {
            bins = std::move(sweep->bands[i]);
        } else {
            bins.reserve(frequencies[i].size());
            for (double hz : frequencies[i]) bins.push_back(surrogate(r, t, r.bands[i], hz));
        }
        const auto& b = record.bands.emplace_back(assess(r.bands[i], frequencies[i], bins));
        record.complete &= b.unsupported_hz.empty() && b.phase_null_hz.empty();
        record.passed &= b.passed;
    }
    if (sweep && record.complete) record.verification_tier = "full_wave_calibrated";
    return record;
}

void accumulate(CooptCandidate& candidate, const CooptRecord& record, std::size_t index) {
    candidate.passed &= record.passed;
    candidate.complete &= record.complete;
    auto& obj = candidate.worst;
    for (std::size_t i = 0; i < record.bands.size(); ++i) {
        const auto& b = record.bands[i];
        auto& limit = candidate.limiting_corners[i];
        if (!b.unsupported_hz.empty() || !b.phase_null_hz.empty()) {
            candidate.min_margin = -infinity;
            if (limit.margin > -infinity) limit = {-infinity, index};
            continue;
        }
        obj.worst_s11_db = std::max(obj.worst_s11_db, *b.worst_s11_db);
        obj.min_efficiency = std::min(obj.min_efficiency, *b.min_efficiency);
        double margin = std::min({*b.s11_margin_db / 10, *b.efficiency_margin,
                                  b.gain_margin_db.value_or(infinity) / 10});
        if (b.pulse) {
            obj.max_ripple_ps = std::max(obj.max_ripple_ps, b.pulse->ripple_ps);
            obj.min_fidelity = std::min(obj.min_fidelity, b.pulse->fidelity);
            margin = std::min({margin, b.pulse->ripple_margin_ps / 100, b.pulse->fidelity_margin});
        }
        if (margin < limit.margin) limit = {margin, index};
        candidate.min_margin = std::min(candidate.min_margin, margin);
    }
}

bool dominates(const CooptObjectives& a, const CooptObjectives& b) {
    return a.worst_s11_db <= b.worst_s11_db && a.min_efficiency >= b.min_efficiency &&
           a.max_ripple_ps <= b.max_ripple_ps && a.min_fidelity >= b.min_fidelity &&
           a.part_count <= b.part_count &&
           (a.worst_s11_db < b.worst_s11_db || a.min_efficiency > b.min_efficiency ||
            a.max_ripple_ps < b.max_ripple_ps || a.min_fidelity > b.min_fidelity ||
            a.part_count < b.part_count);
}

auto rank(const CooptCandidate& c) {
    const auto& w = c.worst;
    return std::tuple{!c.complete, !c.passed, -c.min_margin, w.part_count, w.worst_s11_db,
                      -w.min_efficiency, w.max_ripple_ps, -w.min_fidelity, c.first_solve};
}

} // namespace

CooptReport MultiBandUwbCoOptimizer::optimize(const CooptRequest& r, const CooptSolve& solve) {
    validate(r);
    const auto dense = grid(r, 1);
    const auto fine = grid(r, 2);
    std::vector<std::vector<CooptCorner>> states;
    std::size_t reserve = 0, initial = 0;
    for (const auto& p : r.populations) {
        const auto count = states.emplace_back(corners(r, p)).size();
        initial += count;
        reserve = std::max(reserve, count + 1);
    }
    require(r.solve_budget >= initial + reserve, "Budget must cover initial populations and replay");
    CooptReport result;
    const auto selected = [&]() {
        return result.solves[result.candidates[result.selected].first_solve].trial;
    };
    // Never compare a partial corner set, or spend the replay allowance.
    auto attempt = [&](RadiatorGeometry geometry, std::size_t pop) {
        for (const auto& c : result.candidates) {
            const auto& prior = result.solves[c.first_solve].trial;
            if (prior.geometry == geometry && prior.population == pop) return;
        }
        if (result.solves.size() + states[pop].size() + reserve > r.solve_budget) {
            result.budget_limited = true;
            return;
        }
        CooptCandidate candidate{result.solves.size(), states[pop].size(), {}, infinity, true, true, {}};
        candidate.limiting_corners.resize(r.bands.size());
        const auto& parts = r.populations[pop];
        candidate.worst.part_count = parts.series.has_value() + parts.shunt.has_value();
        for (const auto& corner : states[pop]) {
            CooptTrial trial{geometry, pop, corner, CooptStage::search, r.state, r.cell_mm};
            result.solves.emplace_back(evaluate(r, solve, trial, dense));
            accumulate(candidate, result.solves.back(), result.solves.size() - 1);
        }
        const auto index = result.candidates.size();
        result.candidates.push_back(candidate);
        if (rank(candidate) < rank(result.candidates[result.selected])) result.selected = index;
        if (!candidate.complete) return;
        for (auto i : result.pareto)
            if (dominates(result.candidates[i].worst, candidate.worst)) return;
        std::erase_if(result.pareto, [&](auto i) {
            return dominates(candidate.worst, result.candidates[i].worst);
        });
        result.pareto.push_back(index);
    };
    auto populations = [&](RadiatorGeometry geometry) {
        for (std::size_t p = 0; p < r.populations.size(); ++p) attempt(geometry, p);
    };
    populations(r.start);
    // A coprime stride permutes each dimension's strata without a random engine.
    for (std::size_t i = 0; i < r.latin_samples && !result.budget_limited; ++i) {
        auto g = r.start;
        for (std::size_t j = 0; j < axes.size(); ++j) {
            std::size_t stride = 2 * j + 1;
            while (std::gcd(stride, r.latin_samples) != 1) ++stride;
            const double u = ((i * stride + j * j) % r.latin_samples + 0.5) / r.latin_samples;
            auto axis = axes[j];
            g.*axis = std::lerp(r.lower.*axis, r.upper.*axis, u);
        }
        populations(g);
    }
    // Bounded Powell refinement with fixed three-point line searches.
    // Replace the most productive direction by the net displacement when
    // extrapolation improves the sweep. Shrink the stencil after each pass.
    using Direction = std::array<double, axes.size()>;
    std::array<Direction, axes.size()> directions{};
    for (std::size_t j = 0; j < axes.size(); ++j)
        directions[j][j] = (r.upper.*axes[j] - r.lower.*axes[j]) / 4;
    for (std::size_t pass = 0; pass < r.refinement_passes && !result.budget_limited; ++pass) {
        const auto start = selected();
        double biggest = 0;
        std::size_t replace = 0;
        for (std::size_t j = 0; j < directions.size(); ++j) {
            const auto base = selected();
            const double before = result.candidates[result.selected].min_margin;
            for (int sign : {-1, 1}) {
                auto g = base.geometry;
                for (std::size_t k = 0; k < axes.size(); ++k) {
                    auto axis = axes[k];
                    g.*axis = std::clamp(g.*axis + sign * directions[j][k], r.lower.*axis, r.upper.*axis);
                }
                attempt(g, base.population);
            }
            const double gain = result.candidates[result.selected].min_margin - before;
            if (gain > biggest) {
                biggest = gain;
                replace = j;
            }
        }
        const auto current = selected();
        auto g = current.geometry;
        Direction displacement{};
        for (std::size_t k = 0; k < axes.size(); ++k) {
            auto axis = axes[k];
            displacement[k] = g.*axis - start.geometry.*axis;
            g.*axis = std::clamp(g.*axis + displacement[k], r.lower.*axis, r.upper.*axis);
        }
        attempt(g, current.population);
        if (biggest > 0 && selected().geometry != current.geometry) directions[replace] = displacement;
        populations(selected().geometry);
        for (auto& direction : directions)
            for (auto& step : direction) step /= 2;
    }

    result.first_replay = result.solves.size();
    result.passed = result.candidates[result.selected].passed;
    auto replay = selected();
    replay.cell_mm /= 2;
    replay.stage = CooptStage::refined;
    for (const auto& corner : states[replay.population]) {
        replay.corner = corner;
        result.passed &= result.solves.emplace_back(evaluate(r, solve, replay, fine)).passed;
    }
    // An unseen interior process point in a separately named assembly state.
    replay.stage = CooptStage::holdout;
    replay.state = r.holdout;
    replay.corner = {0.5 * r.etch_mm, -0.5 * r.er_delta, 0, 0};
    result.passed &= result.solves.emplace_back(evaluate(r, solve, replay, fine)).passed;
    return result;
}

} // namespace kr
