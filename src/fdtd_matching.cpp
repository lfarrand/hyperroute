// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_matching.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using Complex = std::complex<double>;
constexpr double turn = 2 * std::numbers::pi;

void check(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }

void validate(const FdtdMatchingSweep& sweep, const FdtdMatchingSweep& nominal) {
    const auto& port = sweep.port;
    check(!sweep.grid_id.empty() && sweep.grid_id == nominal.grid_id &&
          positive(port.z0) && port.z0 == nominal.port.z0 && port.converged &&
          !port.bins.empty() && port.bins.size() == nominal.port.bins.size(),
          "Need converged sweeps on one grid with the same reference impedance");
    double previous = 0;
    for (std::size_t i = 0; i < port.bins.size(); ++i) {
        const auto& bin = port.bins[i];
        check(bin.hz > previous && std::isfinite(bin.hz) && bin.hz == nominal.port.bins[i].hz &&
              bin.state == FdtdBinState::valid && bin.s11 && std::isfinite(std::abs(*bin.s11)) &&
              positive(std::abs(bin.current)) && std::isfinite(std::abs(bin.voltage / bin.current)),
              "Invalid or inconsistent port bin");
        previous = bin.hz;
    }
}

// Multiply dY/d(value) by the positive tolerance step. R and L enter
// admittance as reciprocals, so their derivatives have the opposite sign.
Complex step(const FdtdMatchingPart& part, double hz) {
    switch (part.kind) {
    case FdtdPartKind::resistor: return -part.tolerance / part.value;
    case FdtdPartKind::inductor: return {0, part.tolerance / (turn * hz * part.value)};
    case FdtdPartKind::capacitor: return {0, part.tolerance * turn * hz * part.value};
    }
    throw std::invalid_argument("Unknown matching part");
}

FdtdMatchEstimate estimate(const FdtdBin& bin, double z0, Complex edge, Complex dy) {
    // Reciprocity uses a bilinear product. Conjugation would discard phase.
    const auto transfer = edge / bin.current;
    const auto dz = -transfer * transfer;
    const auto sum = bin.voltage / bin.current + z0;
    const auto ds = (2 * z0 / sum) * (dz / sum);
    check(positive(std::abs(dy)) && std::isfinite(std::abs(dz)) && std::isfinite(std::abs(ds)) &&
          std::isfinite(std::abs(dz * dy)) && std::isfinite(std::abs(ds * dy)),
          "Invalid matching sensitivity");
    return {{dz, ds}, {dz * dy, ds * dy}};
}

bool disagrees(Complex prediction, Complex measured, double floor) {
    check(std::isfinite(std::abs(measured)), "Invalid paired change");
    if (std::abs(measured) <= floor) return false;
    auto reversed = [floor](double a, double b) {
        // At resonance the exact first-order real change can be zero.
        // A roundoff residue below the floor has no resolved sign.
        return std::abs(a) > floor && std::abs(b) > floor && std::signbit(a) != std::signbit(b);
    };
    return reversed(prediction.real(), measured.real()) ||
           reversed(prediction.imag(), measured.imag()) ||
           std::abs(prediction - measured) > 0.1 * std::abs(measured);
}

void verify(FdtdContributor& part, const FdtdMatchingSweep& nominal,
            const FdtdMatchSolve& solve, double ohm, double s11) {
    part.peak_delta_s11 = 0;
    for (std::size_t side = 0; side < 2; ++side) {
        const double sign = side == 0 ? -1 : 1;
        const auto repeat = solve(part.name, part.value * (1 + sign * part.tolerance));
        validate(repeat, nominal);
        for (std::size_t i = 0; i < part.points.size(); ++i) {
            const auto& a = nominal.port.bins[i];
            const auto& b = repeat.port.bins[i];
            auto& change = part.points[i].measured[side];
            change = {b.voltage / b.current - a.voltage / a.current, *b.s11 - *a.s11};
            const auto& upper = (*part.linear)[i].upper;
            const bool bad_z = disagrees(sign * upper.z_ohm, change.z_ohm, ohm);
            const bool bad_s = disagrees(sign * upper.s11, change.s11, s11);
            if (bad_z || bad_s) part.nonlinear = true;
            part.peak_delta_s11 = std::max(part.peak_delta_s11, std::abs(change.s11));
        }
    }
    if (part.nonlinear) part.linear.reset();
}
}  // namespace

std::vector<FdtdContributor> fdtd_matching(const FdtdMatchingSweep& nominal,
    const std::vector<FdtdMatchingPart>& parts, std::size_t count,
    const FdtdMatchSolve& solve, double resolution_ohm, double resolution_s11) {
    validate(nominal, nominal);
    check(count && count <= parts.size() && solve &&
          resolution_ohm >= 0 && std::isfinite(resolution_ohm) &&
          resolution_s11 >= 0 && std::isfinite(resolution_s11), "Invalid matching check");
    std::set<std::string> names;
    std::vector<FdtdContributor> result;
    const auto& port = nominal.port;
    for (const auto& part : parts) {
        check(!part.name.empty() && names.insert(part.name).second &&
              part.tolerance_source.find_first_not_of(" \t\r\n") != std::string::npos &&
              positive(part.value) && part.tolerance > 0 && part.tolerance < 1 &&
              positive(part.value * (1 + part.tolerance)) && positive(part.value * (1 - part.tolerance)) &&
              part.edge_voltage.size() == port.bins.size(), "Invalid part, tolerance or edge sweep");
        auto& item = result.emplace_back(FdtdContributor{part.name, part.tolerance_source,
            part.value, part.tolerance, 0, {}, false, std::vector<FdtdMatchEstimate>{}});
        for (std::size_t i = 0; i < port.bins.size(); ++i) {
            const auto& bin = port.bins[i];
            const auto e = estimate(bin, port.z0, part.edge_voltage[i], step(part, bin.hz));
            item.peak_delta_s11 = std::max(item.peak_delta_s11, std::abs(e.upper.s11));
            item.points.push_back({bin.hz, {}});
            item.linear->push_back(e);
        }
    }
    auto rank = [](const FdtdContributor& a, const FdtdContributor& b) {
        if (a.peak_delta_s11 != b.peak_delta_s11) return a.peak_delta_s11 > b.peak_delta_s11;
        return a.name < b.name;
    };
    std::partial_sort(result.begin(), result.begin() + count, result.end(), rank);
    result.resize(count);
    for (auto& part : result) verify(part, nominal, solve, resolution_ohm, resolution_s11);
    std::sort(result.begin(), result.end(), rank);
    return result;
}

FdtdFanoReport fdtd_bode_fano(FdtdFanoModel model,
    const std::vector<FdtdReflectionSample>& samples, FdtdMatchBand requested,
    double max_gamma) {
    check(model.load == FdtdLoadModel::parallel_rc &&
          model.network == FdtdMatchNetwork::passive_lossless &&
          positive(model.ohms) && positive(model.farad),
          "Bode-Fano requires a parallel RC load and passive lossless matching");
    const double bound = std::numbers::pi / (model.ohms * model.farad);
    check(positive(bound) && samples.size() >= 2 && requested.low_hz >= 0 &&
          requested.high_hz > requested.low_hz && max_gamma > 0 && max_gamma <= 1,
          "Invalid bound, sample count or requested match");
    const double minimum = turn * (requested.high_hz - requested.low_hz) * -std::log(max_gamma);
    double integral = 0, previous = 0, last_loss = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& [hz, gamma] = samples[i];
        const double magnitude = std::abs(gamma);
        check((i ? hz > previous : hz >= 0) && magnitude > 0 && magnitude <= 1,
              "Need ordered frequencies and 0 < |Gamma| <= 1 for log integration");
        const double loss = -std::log(magnitude);
        if (i) integral += std::numbers::pi * (hz - previous) * (loss + last_loss);
        previous = hz;
        last_loss = loss;
    }
    check(std::isfinite(integral) && std::isfinite(minimum), "Nonfinite reflection integral");
    return {model, {{{0, samples.front().hz}, {previous, std::numeric_limits<double>::infinity()}}},
            bound, integral, minimum, integral > bound, minimum > bound};
}

}  // namespace kr
