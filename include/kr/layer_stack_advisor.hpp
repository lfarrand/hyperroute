// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class EditError { None, InvalidCount, InvalidStackup, LayerOccupied, ViaSpan, ReferencePlane, Impedance };

struct LayerConstraints {
    std::set<std::string> reference_planes;
    std::string impedance_profile; // Opaque identity of the approved impedance targets.
};

// Each entry is an explicit approval. stackup is a KiCad (stackup ...) containing
// just the physical core, from F.Cu to B.Cu inclusive, alternating with dielectrics.
// Existing surface finishes, masks, stack settings and board thickness stay in force.
struct ApprovedStack {
    int copper_layers = 0;
    std::string stackup;
    std::uint64_t cost = 0;
    std::string impedance_profile;
    std::set<std::pair<std::string, std::string>> allowed_blind_spans;
    std::string additional_rules; // KiCad rule expressions, without another version header
};

struct LayerEdit {
    EditError error = EditError::None;
    std::string reason;
    std::string bytes; // empty on refusal
};

LayerEdit edit_copper_layers(const KiCadPcb &pcb, const ApprovedStack &approved,
                             const LayerConstraints &constraints = {});

struct AirwireDensity {
    std::uint64_t crossings = 0, connections = 0;
    double airwire_crossings_per_connection = 0;
};

// Placement pressure before routing. Count each proper inter-net crossing
// of the Euclidean pad-centre spanning trees once. No sampling or shared ends.
AirwireDensity airwire_density(const KiCadPcb &pcb);

struct LayerTrial {
    int copper_layers = 0;
    std::uint64_t cost = 0;
    std::string reason;
    int connections = 0, routed = 0, vias = 0;
    int opens = -1, new_drc_errors = -1; // unknown until KiCad has verified this trial
    std::string kicad_version;
};

struct LayerAdvice {
    AirwireDensity density;
    std::string input_sha256;
    std::vector<LayerTrial> trials;
    std::string verdict = "no_verified_trial";
    std::optional<std::size_t> selected;
    std::string routed_bytes;
};

struct LayerWork {
    int iterations = 20;
    int threads = 1;
    std::string kicad_cli = "kicad-cli";
};

// Trial order is the caller's cost order. The same pass budget applies to each.
// Read only the input and its companions. Never write back a trial.
LayerAdvice advise_layer_stack(const std::string &path, const std::vector<ApprovedStack> &approved,
                               const LayerConstraints &constraints = {}, const LayerWork &work = {});

// Standalone command adapter. Build with KR_LAYER_STACK_ADVISOR_MAIN for a main.
// BOARD --copper-layers N N.stackup    -> board bytes on stdout
// BOARD --try-layers N,M,... N.stackup M.stackup ...    -> trial report on stdout
std::string layer_stack_command(const std::vector<std::string> &args);

} // namespace kr
