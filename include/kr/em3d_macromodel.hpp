// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_verify.hpp"

namespace kr {

enum class Em3dParameters { scattering, impedance, admittance };

struct Em3dModelPort {
    Em3dPortReference reference;  // In field solver order.
    std::string signal, return_node;  // RefDes.Pin at the two reference planes.
};

struct Em3dModelRequest {
    std::vector<Em3dModelPort> ports;
    double reference_ohm = 0;  // Expected common real Z0, independent of the solver.
    std::string field_source, device_source;  // Identify both package declarations.
    std::optional<bool> field_includes_package, device_includes_package;
    // Set this only for an electrically short loop. Select an exact Z sample.
    std::optional<double> pin_hz;
    // Supply one table in solver order. For Z and Y use ohms and siemens in
    // Em3dSample::s. Alternatively supply Touchstone 1.x S data and the port
    // map from its sidecar (Touchstone 1 does not require terminal labels).
    Em3dParameters parameters = Em3dParameters::scattering;
    std::vector<Em3dSample> samples;
    std::string touchstone;
};

struct Em3dMacromodel {
    std::string verdict = "unresolved", diagnostic;
    std::string json, html;
    // Both are empty on refusal. Use body in a flat simulate_spice deck.
    // Internal nodes and element names reserve the em3d prefix after the type.
    std::string subckt, body;
    std::optional<double> rms_error, max_error, passivity_margin;
    std::size_t order = 0, extra_points = 0;
};

// Check the independent PCB cutout and solver map before synthesis. Input
// matrices must be reciprocal. Fit errors are relative Frobenius norms per
// frequency. The margin is the least real-part eigenvalue in ohms or siemens.
Em3dMacromodel make_em3d_macromodel(std::string_view kicad_pcb, const Em3dCutout& cutout,
                                    const Em3dModelRequest& request);

}  // namespace kr
