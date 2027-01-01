// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/poc_choke_ladder_audit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace kr {
namespace {
using C = std::complex<double>;
using Fault = PocFault;
constexpr double target_ohm = 1000;
constexpr double max_frequency_ratio = 1.05;
constexpr double max_s11_error = .02;
constexpr double tau = 2 * std::numbers::pi;

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

bool valid(PocBand band) {
    return positive(band.low_mhz) && positive(band.high_mhz) && band.low_mhz < band.high_mhz;
}

bool covers(const PocChokeLadder& link, double low, double high) {
    return low <= std::min(link.forward.low_mhz, link.reverse.low_mhz) &&
           high >= std::max(link.forward.high_mhz, link.reverse.high_mhz);
}

bool cable_data(const PocChokeLadder& link) {
    double last = -1;
    for (auto [mhz, db] : link.cable_mhz_db) {
        if (!nonnegative(mhz) || mhz <= last || !nonnegative(db)) return false;
        last = mhz;
    }
    return !link.cable_mhz_db.empty() && covers(link, link.cable_mhz_db.front().first, last);
}

bool frequency_grid(const PocChokeLadder& link) {
    double last = 0;
    for (double mhz : link.s11_mhz) {
        if (!positive(mhz) || mhz <= last) return false;
        for (auto band : {link.forward, link.reverse})
            if (last < band.high_mhz && mhz > band.low_mhz && mhz > max_frequency_ratio * last) return false;
        last = mhz;
    }
    return !link.s11_mhz.empty() && covers(link, link.s11_mhz.front(), last);
}

C admittance(double mhz, double esr, double uh, double pf) {
    const double w = tau * mhz;
    return 1. / C(esr, w * uh) + C(0, w * pf * 1e-6);
}

// Check each bias row before interpolation. The damping resistor is external.
std::optional<Fault> qualify(const PocLadderStage& part, const std::vector<double>& grid, double amps) {
    const auto& rows = part.bias;
    if (rows.size() < 2 || rows.front().current_a != 0 || rows.back().current_a < amps)
        return Fault::BiasCoverage;
    double last = -1;
    for (const auto& row : rows) {
        if (!nonnegative(row.current_a) || row.current_a <= last || !positive(row.inductance_uh))
            return Fault::BiasCoverage;
        last = row.current_a;
        if (row.s11.size() != grid.size()) return Fault::S11Coverage;
        for (std::size_t i = 0; i < grid.size(); ++i) {
            const C y = admittance(grid[i], part.esr_ohm, row.inductance_uh, part.winding_pf);
            const C reflection = (1. - 50. * y) / (1. + 50. * y);
            if (!(std::abs(row.s11[i]) <= 1. + 1e-12)) return Fault::S11Coverage;
            if (!(std::abs(row.s11[i] - reflection) <= max_s11_error)) return Fault::ModelMismatch;
        }
    }
    return {};
}

double inductance(const std::vector<PocBiasRow>& rows, double amps) {
    auto upper = std::lower_bound(rows.begin(), rows.end(), amps,
                                  [](const auto& row, double a) { return row.current_a < a; });
    if (upper->current_a == amps) return upper->inductance_uh;
    const auto& lower = upper[-1];
    return std::lerp(lower.inductance_uh, upper->inductance_uh,
                     (amps - lower.current_a) / (upper->current_a - lower.current_a));
}

bool prepare(const PocChokeLadder& link, const PocLadderEnd& end, PocLocation location,
             PocEnd& model, std::vector<PocWinding>& windings, PocLadderReport& report) {
    if (end.coax_to_supply.empty() || !positive(end.termination_ohm)) {
        report.diagnostics.push_back({Fault::InvalidInput, location});
        return false;
    }
    model.termination_ohm = end.termination_ohm;
    model.blocking_nf = end.blocking_nf.value_or(0);
    if (!positive(model.blocking_nf)) report.diagnostics.push_back({Fault::MissingBlock, location});
    if (end.block_shorted) report.diagnostics.push_back({Fault::ShortedBlock, location});
    double last = 0;
    for (std::size_t i = 0; i < end.coax_to_supply.size(); ++i) {
        const auto& part = end.coax_to_supply[i];
        const auto damp = part.parallel_damping_ohm;
        if (!nonnegative(part.esr_ohm) || !positive(part.winding_pf) || !positive(part.saturation_a) ||
            (damp && !positive(*damp))) {
            report.diagnostics.push_back({Fault::InvalidInput, location, i});
            return false;
        }
        const double amps = damp ? link.current_a / (1 + part.esr_ohm / *damp) : link.current_a;
        const double margin = part.saturation_a - amps;
        if (margin <= 0) report.diagnostics.push_back({Fault::Saturation, location, i});
        if (auto fault = qualify(part, link.s11_mhz, amps)) {
            report.diagnostics.push_back({*fault, location, i});
            return false;
        }
        const double nominal = part.bias.front().inductance_uh;
        const double uh = inductance(part.bias, amps);
        if (nominal < last || (!windings.empty() && uh < windings.back().inductance_uh))
            report.diagnostics.push_back({Fault::ReversedChoke, location, i});
        last = nominal;
        const double drop = amps * part.esr_ohm;
        windings.push_back({amps, uh, margin, drop});
        report.drop_v += drop;
        // The RF solver uses the line current as its lookup key.
        model.coax_to_supply.push_back({{{link.current_a, uh}}, part.esr_ohm, part.winding_pf,
                                        part.saturation_a, link.s11_mhz.front(), link.s11_mhz.back(), damp});
    }
    return positive(model.blocking_nf) && !end.block_shorted;
}

// Split the search at the natural frequencies. Two close poles can hide
// a series cancellation within one step of the logarithmic sweep.
void resonance_points(const PocEnd& end, PocBand band, std::vector<double>& frequencies) {
    std::vector<double> poles{band.low_mhz, band.high_mhz};
    for (const auto& stage : end.coax_to_supply) {
        const double uh = stage.bias_a_inductance_uh.front().second;
        const double mhz = 1000 / (tau * std::sqrt(uh * stage.winding_pf));
        if (mhz > band.low_mhz && mhz < band.high_mhz) {
            poles.push_back(mhz);
            frequencies.push_back(mhz);
        }
    }
    std::ranges::sort(poles);
    for (std::size_t i = 1; i < poles.size(); ++i) {
        const double mid = std::midpoint(poles[i - 1], poles[i]);
        frequencies.push_back(mid);
    }
}

double impedance(const PocEnd& end, double mhz) {
    C sum = 0;
    for (const auto& stage : end.coax_to_supply) {
        C y = admittance(mhz, stage.esr_ohm, stage.bias_a_inductance_uh.front().second, stage.winding_pf);
        if (stage.parallel_damping_ohm) y += 1. / *stage.parallel_damping_ohm;
        sum += 1. / y;
    }
    return std::abs(sum);
}

// Search each end separately. A low impedance at one end can mask a dip at the other.
bool minima(const PocEnd& end, const std::vector<PocPoint>& points, double PocPoint::*ohm,
            std::vector<double>& holes) {
    for (std::size_t i = 1; i + 1 < points.size(); ++i) {
        if (points[i].*ohm >= points[i - 1].*ohm || points[i].*ohm > points[i + 1].*ohm) continue;
        double low = points[i - 1].mhz, high = points[i + 1].mhz;
        for (int step = 0; step < 88; ++step) {
            const double a = std::lerp(low, high, 1. / 3), b = std::lerp(low, high, 2. / 3);
            if (a == b) break;
            const double left = impedance(end, a), right = impedance(end, b);
            if (!positive(left) || !positive(right)) return false;
            if (left < right) high = b;
            else low = a;
        }
        const double f = std::midpoint(low, high);
        const double z = impedance(end, f);
        if (!positive(z)) return false;
        if (std::min(z, points[i].*ohm) < target_ohm) holes.push_back(z < points[i].*ohm ? f : points[i].mhz);
    }
    return true;
}

// Ask the two-port solver for one sample at each specified frequency.
bool samples(PocLink& model, std::vector<double>& frequencies, std::vector<PocPoint>& points) {
    std::ranges::sort(frequencies);
    model.bands_mhz.clear();
    for (double f : frequencies)
        if (model.bands_mhz.empty() || f != model.bands_mhz.back().first) model.bands_mhz.emplace_back(f, f);
    auto rf = audit_poc(model);
    if (rf.sweep.empty() || rf.sweep.size() != model.bands_mhz.size()) return false;
    points = std::move(rf.sweep);
    return true;
}

bool isolated(const PocPoint& p) {
    return p.source_ohm >= target_ohm && p.camera_ohm >= target_ohm;
}

// Give each interval its log width. Give each endpoint half of that width.
double coverage(const std::vector<PocPoint>& points) {
    double width = 0, covered = 0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto& a = points[i - 1];
        const auto& b = points[i];
        const double step = std::log1p((b.mhz - a.mhz) / a.mhz);
        width += step;
        covered += step * .5 * (isolated(a) + isolated(b));
    }
    return covered / width;
}

// Add the measured frequencies and cable loss corners to the logarithmic sweep.
// Keep at least 32 samples per cycle of the round-trip phase.
bool sweep(PocLink& model, const std::vector<double>& grid, PocBand band, PocLocation direction,
           PocBandResult& result, std::vector<PocDiagnostic>& diagnostics) {
    const auto [low, high] = band;
    const double steps = std::ceil((high - low) * model.cable_delay_ns * 2 * 32 / 1000);
    if (!(steps <= 100000)) return false;
    constexpr int intervals = 4096;
    std::vector<double> frequencies{low, high};
    frequencies.reserve(intervals + grid.size() + static_cast<std::size_t>(steps) + 1);
    for (int i = 1; i < intervals; ++i) {
        const double f = std::exp(std::lerp(std::log(low), std::log(high), double(i) / intervals));
        frequencies.push_back(std::clamp(f, low, high));
    }
    for (double f : grid)
        if (f > low && f < high) frequencies.push_back(f);
    for (const auto& point : model.cable_mhz_db)
        if (point.first > low && point.first < high) frequencies.push_back(point.first);
    for (int i = 1; i < steps; ++i) frequencies.push_back(std::lerp(low, high, i / steps));
    resonance_points(model.source, band, frequencies);
    resonance_points(model.camera, band, frequencies);
    if (!samples(model, frequencies, result.sweep)) return false;

    std::vector<double> holes;
    if (!minima(model.source, result.sweep, &PocPoint::source_ohm, holes) ||
        !minima(model.camera, result.sweep, &PocPoint::camera_ohm, holes)) return false;
    if (!holes.empty()) {
        if (!samples(model, holes, result.holes)) return false;
        result.sweep.insert(result.sweep.end(), result.holes.begin(), result.holes.end());
        std::ranges::sort(result.sweep, {}, &PocPoint::mhz);
        auto duplicates = std::ranges::unique(result.sweep, {}, &PocPoint::mhz);
        result.sweep.erase(duplicates.begin(), duplicates.end());
        diagnostics.push_back({Fault::AntiResonance, direction});
    }
    result.coverage = coverage(result.sweep);
    if (!std::isfinite(result.coverage)) return false;
    bool insertion = true, reflection = true;
    for (const auto& p : result.sweep) {
        insertion &= p.insertion_db <= model.max_insertion_db;
        reflection &= std::min(p.return_db, p.reverse_return_db) >= model.min_return_db;
    }
    if (!std::ranges::all_of(result.sweep, isolated)) diagnostics.push_back({Fault::LowIsolation, direction});
    if (!insertion) diagnostics.push_back({Fault::InsertionLoss, direction});
    if (!reflection) diagnostics.push_back({Fault::ReturnLoss, direction});
    return true;
}
} // namespace

bool PocLadderReport::passed() const {
    return diagnostics.empty() && !forward.sweep.empty() && !reverse.sweep.empty() &&
           forward.coverage == 1 && reverse.coverage == 1;
}

PocLadderReport audit_poc_choke_ladder(const PocChokeLadder& link) {
    PocLadderReport report;
    auto& errors = report.diagnostics;
    if (!valid(link.forward) || !valid(link.reverse) || !positive(link.supply_v) ||
        !positive(link.required_v) || !nonnegative(link.current_a) || !nonnegative(link.cable_ohm) ||
        !nonnegative(link.cable_delay_ns) || !positive(link.max_insertion_db) || !positive(link.min_return_db)) {
        errors.push_back({Fault::InvalidInput});
        return report;
    }
    if (!cable_data(link)) errors.push_back({Fault::CableCoverage});
    if (!frequency_grid(link)) errors.push_back({Fault::S11Coverage});
    if (!errors.empty()) return report;

    PocLink model{{}, {}, link.supply_v, link.required_v, link.current_a, link.cable_ohm, link.cable_delay_ns,
                  {}, link.cable_mhz_db, target_ohm, link.max_insertion_db, link.min_return_db};
    report.current_a = link.current_a;
    report.drop_v = link.current_a * link.cable_ohm;
    const bool source = prepare(link, link.source, PocLocation::Source, model.source, report.source, report);
    const bool camera = prepare(link, link.camera, PocLocation::Camera, model.camera, report.camera, report);
    // Keep the diagnostics. Discard partial results if a calculation fails.
    auto incomplete = [&] {
        PocLadderReport result;
        result.diagnostics = std::move(errors);
        return result;
    };
    if (!source || !camera) return incomplete();
    report.camera_v = link.supply_v - report.drop_v;
    report.margin_v = report.camera_v - link.required_v;
    if (report.margin_v < 0) errors.push_back({Fault::VoltageDrop});
    if (!std::isfinite(report.margin_v) ||
        !sweep(model, link.s11_mhz, link.forward, PocLocation::Forward, report.forward, errors) ||
        !sweep(model, link.s11_mhz, link.reverse, PocLocation::Reverse, report.reverse, errors)) {
        errors.push_back({Fault::InvalidInput});
        return incomplete();
    }
    return report;
}
} // namespace kr
