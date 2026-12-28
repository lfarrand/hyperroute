// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct NoiseTrace {
    std::string net;
    std::string source;    // PEX port names, e.g. U1.3 and U2.1.
    std::string receiver;
    double source_ohm = 50;
    double input_pf = 2;
    bool operator==(const NoiseTrace&) const = default;
};

struct ReceiverNoiseRequest {
    NoiseTrace aggressor, victim;
    std::string reference_net = "GND";
    double step_v = 1;
    double edge_ps = 200;
    double stop_ps = 2000;
    double sample_ps = 0.1;
    void swap_roles();
    bool operator==(const ReceiverNoiseRequest&) const = default;
};

struct NoiseSpan {
    std::string net, layer;
    Vec2 start_um, end_um;
    double length_um;
    // Equal nonzero numbers pair the two sides of a common span.
    // Zero excludes this length from coupling. A complete model retains
    // its self RLC. Incomplete reports have no simulation or safety verdict.
    std::size_t pair;
    std::string exclusion;
};

struct NoiseSample {
    double time_s, voltage_v;
    bool operator==(const NoiseSample&) const = default;
};

struct ReceiverNoiseModel {
    std::string subckt, port_map_json;
    bool operator==(const ReceiverNoiseModel&) const = default;
};

struct ReceiverNoiseReport {
    enum class Status { Incomplete, Complete };
    Status status = Status::Incomplete;  // Completeness only. No safety verdict.
    ReceiverNoiseRequest request;
    std::vector<NoiseSpan> spans;
    struct ExcludedVia {
        std::string net, from_layer, to_layer;
        Vec2 position_um;
        std::optional<double> length_um;
    };
    std::vector<ExcludedVia> excluded_vias;
    std::vector<std::string> reference_layers, assumptions, issues;
    double coupled_um = 0;  // Count each pair once.
    std::vector<NoiseSample> waveform;
    std::optional<NoiseSample> peak;  // Signed sample with the greatest absolute voltage.
    ReceiverNoiseModel model;
};

// Two point-to-point traces on one layer. The report lists all selected
// copper, including exclusions, even when no transient is available.
ReceiverNoiseReport inspect_receiver_noise(const KiCadPcb& board, const ReceiverNoiseRequest& request);

// Read the settings, repeat extraction on the board and check both artifacts
// byte for byte. Throw std::invalid_argument on a stale or invalid export.
ReceiverNoiseReport reload_receiver_noise(const KiCadPcb& board, const ReceiverNoiseModel& model);

}  // namespace kr
