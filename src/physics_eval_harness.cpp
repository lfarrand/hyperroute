// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/physics_eval_harness.hpp"
#include "kr/input_sha256.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace kr::physics {
namespace {

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

bool sha(const std::string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

bool label(const std::string& s) {
    return s.find_first_not_of(" \t\r\n") != s.npos && s.find_first_of("\r\n") == s.npos;
}

bool local(const Probe& p) {
    return p.support == Support::point || p.support == Support::nodal_max;
}

bool inside(double f, const Probe& p) { return f >= p.low_hz && f <= p.high_hz; }

std::complex<double> linear(const Field& field, Scale scale) {
    const Probe& p = field.probe;
    const bool point = local(p);
    require(point || p.support == Support::radius || p.support == Support::ring ||
            p.support == Support::volume, "invalid support");
    require(p.reference == Reference::A || p.reference == Reference::B ||
            p.reference == Reference::C, "invalid reference");
    require(label(p.location) && label(p.excitation) && std::isfinite(p.extent) &&
            (point ? p.extent == 0 : p.extent > 0) && p.low_hz >= 0 &&
            std::isfinite(p.high_hz) && inside(field.sample_hz, p), "invalid probe");
    const auto sample = field.sample;
    require(std::isfinite(std::abs(sample)), "nonfinite sample");
    if (scale == Scale::linear) return sample;
    require((scale == Scale::amplitude_db || scale == Scale::power_db) &&
            sample.imag() == 0, "invalid dB sample");
    const double value = std::pow(10., sample.real() / (scale == Scale::power_db ? 10 : 20));
    require(std::isfinite(value) && value > 0, "dB range");
    return value;
}

}  // namespace

int grade(double error) {
    require(std::isfinite(error) && error >= 0, "invalid relative error");
    if (error <= 0.001) return 1;
    if (error <= 0.01) return 2;
    return error <= 0.1 ? 3 : 4;
}

Convergence richardson(const Refinement& h) {
    const double first = h.coarse - h.medium, last = h.medium - h.fine;
    if (!(h.ratio > 1) || !std::isfinite(h.ratio) || last == 0) return {};
    const double factor = first / last;
    if (!(factor > 1) || !std::isfinite(factor)) return {};
    const double error = std::abs(last) / (factor - 1);
    if (!std::isfinite(error)) return {};
    return {std::log(factor) / std::log(h.ratio), error, true};
}

std::string tolerance_lock(const std::string& id, const std::string& spec_sha, double tolerance) {
    require(label(id) && sha(spec_sha) && tolerance > 0 && std::isfinite(tolerance),
            "invalid registration");
    std::string bytes = id + "\n" + spec_sha + "\n";
    const auto bits = std::bit_cast<std::uint64_t>(tolerance);
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes.push_back(static_cast<char>((bits >> shift) & 255));
    return input_sha256(bytes);
}

Score evaluate(const Benchmark& b) {
    const auto& provenance = b.provenance;
    require(label(b.source) && sha(provenance.engine_sha) && sha(provenance.mesh_sha),
            "missing reference or provenance");
    require(b.tolerance.has_value(), "missing tolerance");
    const auto lock = tolerance_lock(b.id, provenance.spec_sha, *b.tolerance);
    const auto& ref = b.reference.probe;
    const auto& obs = b.observed.probe;
    const auto reference = linear(b.reference, b.scale);
    const auto observed = linear(b.observed, b.scale);
    require(std::abs(reference) > 0, "zero relative reference");
    Score score;
    score.residual = observed - reference;
    score.raw_error = std::abs(score.residual) / std::abs(reference);
    score.band = grade(score.raw_error);
    auto flag = [&](const char* reason) { score.diagnostics.emplace_back(reason); };
    if (ref.reference == Reference::B && lock != b.tolerance_sha) flag("tolerance_lock_mismatch");
    const bool mismatch = ref != obs || b.reference.sample_hz != b.observed.sample_hz;
    const bool singular = (ref.metallic_corner && local(ref)) || (obs.metallic_corner && local(obs));
    if (mismatch) flag("probe_mismatch");
    if (singular) flag("singular_point");
    if (!provenance.missing.empty()) flag("missing_inputs");
    if (b.resonance) {
        const auto& pole = *b.resonance;
        require(std::isfinite(pole.reference_hz) && std::isfinite(pole.observed_hz) &&
                std::isfinite(pole.linewidth_hz) && std::isfinite(pole.spacing_hz), "invalid pole");
        score.displacement_hz = std::abs(pole.reference_hz - pole.observed_hz);
        if (pole.linewidth_hz > 0)
            score.linewidth_fraction = *score.displacement_hz / pole.linewidth_hz;
        const double half = pole.linewidth_hz / 2;
        auto covered = [&](double f, const Probe& p) {
            return inside(f - half, p) && inside(f + half, p);
        };
        if (pole.spacing_hz <= 0 || pole.spacing_hz > half ||
            !covered(pole.reference_hz, ref) || !covered(pole.observed_hz, obs))
            flag("unresolved_linewidth");
        if (score.linewidth_fraction && *score.linewidth_fraction > *b.tolerance)
            flag("resonance_shift");
    }
    if (b.refinement) {
        score.convergence = singular || mismatch ? Convergence{} : richardson(*b.refinement);
        if (!score.convergence->resolved) flag("unresolved_refinement");
    }
    if (score.raw_error > *b.tolerance) flag("outside_tolerance");
    score.passed = score.diagnostics.empty();
    return score;
}

}  // namespace kr::physics
