// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct RfLoad {
    double hz;
    std::complex<double> ohm;  // Positive real infinity denotes an ideal open.
};

struct VnaBin {
    double hz;
    std::complex<double> s11, s21{}, s12{}, s22{};
};

struct VnaSweep {
    std::string port1, port2;  // Physical planes. Empty port2 denotes a one-port.
    double reference_ohm = 50;
    std::vector<VnaBin> bins;
    std::string raw;  // Original Touchstone bytes only for unmodified imports.
    bool phase_advance = false;  // Possible negative group delay. Review sampling and calibration.
};

class VnaDeembedder {
public:
    // Touchstone 1.x S, one or two ports according to the supplied planes.
    // Invalid, non-passive or ill-conditioned data throw std::invalid_argument.
    static VnaSweep read(std::string bytes, std::string port1, std::string port2 = {});
    static VnaSweep reverse(VnaSweep fixture);
    static std::vector<RfLoad> impedance(const VnaSweep& antenna);
    static VnaSweep extend(VnaSweep measured, double one_way_seconds, std::string plane);
    static VnaSweep embed(VnaSweep antenna, const VnaSweep& fixture);
    static VnaSweep remove(VnaSweep measured, const VnaSweep& fixture,
                           double noise_floor = 1e-9);
    // Two identical reciprocal halves. The sign ambiguity cancels in a reflection.
    static VnaSweep half_thru(VnaSweep thru, std::string midpoint);
    // Ideal open, short and matched load measured through the same error box.
    static VnaSweep osl(VnaSweep measured, const VnaSweep& open, const VnaSweep& shorted,
                        const VnaSweep& load, std::string plane, double noise_floor = 1e-9);
    static bool agrees(const VnaSweep& first, const VnaSweep& repeat, double gamma_uncertainty);
};

enum class RfTopology { L, Pi, T };
enum class MatchPartKind { inductor, capacitor };
enum class RfSeries { continuous, E24, E96 };

struct RfModel {
    // Infinite Q and SRF are explicit ideal controls. Finite SRF sets the
    // parallel stray C for L or the total series L for C (including ESL).
    double q = 0, srf_hz = 0;
    double esr_ohm = 0, esl_h = 0;
    double tolerance = 0, absolute_tolerance = 0;  // Fraction and SI units.
    std::string tolerance_group;  // Nonempty equal groups track together.
    std::optional<VnaSweep> measured;  // Complete two-port replaces the RLC model.
    bool includes_pads = false;
};

struct RfPart {
    std::string id;
    MatchPartKind kind;
    double value;  // Henry or farad.
    RfModel model;
};

struct RfSite {
    std::string reference;
    bool shunt;
    double pad_f = 0;  // Additional shunt capacitance at the source-facing terminal.
    double return_h = 0;
    std::string return_net = "GND";
    bool operator==(const RfSite&) const = default;
};

struct MatchStage {
    RfSite site;
    RfPart part;
};

struct SmithChartTrace {
    double hz;
    // From bare antenna to source, one point per added stage.
    std::vector<std::complex<double>> impedance_ohm, gamma;
    std::vector<double> dissipated;  // Per stage, fraction of available source power.
    double transducer_gain, insertion_loss_db;  // Delivered fraction and -10 log10(G).
};

struct MatchLimits {
    double max_gamma = 1, min_gain = 0.5;
};

struct RfMatchRequest {
    std::vector<RfLoad> loads;  // All bands and host states share one population.
    std::complex<double> source_ohm = 50;
    std::vector<RfTopology> topologies{RfTopology::L, RfTopology::Pi, RfTopology::T};
    std::vector<RfSite> sites;  // Optional fixed order, antenna to source.
    std::string ground = "GND";
    RfSeries series = RfSeries::E24;
    RfModel inductor, capacitor;
    std::vector<RfPart> stock;  // If supplied, search only these exact parts.
    MatchLimits limits;
    bool dc_block = false, shunt_inductor = false;
};

struct RfMatch {
    RfTopology topology;
    std::vector<MatchStage> stages;
    std::vector<SmithChartTrace> traces;
    double worst_gamma, minimum_gain;
    std::string patch_json() const;
};

struct RfSensitivity {
    double worst_gamma = 0, worst_loss_db = 0;  // Includes nominal and all corners.
    std::size_t corners = 0, failed_corners = 0, samples = 0, passed = 0;
    double yield = 0;  // Random trials only.
};

class RfMatchingSynthesizer {
public:
    static double snap(double value, RfSeries series);
    static SmithChartTrace evaluate(const RfLoad& load, std::complex<double> source_ohm,
                                    const std::vector<MatchStage>& stages);
    // A valid request with no feasible population returns nullopt.
    static std::optional<RfMatch> synthesize(const RfMatchRequest& request);
    static RfSensitivity sensitivity(const RfMatchRequest& request, const std::vector<MatchStage>& stages,
                                     std::size_t trials, std::uint64_t seed);
};

}  // namespace kr
