// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/kicad_pcb.hpp"
#include "kr/via_spans.hpp"
#include "kr/via_stubs.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr {

struct PadRetention {
    std::set<std::string> layers;
    std::set<std::string> anchors;  // Via, pad or footprint UUID.
};

// Keep the source bytes outside the pad and via flash controls.
std::string suppress_unused_pads(const KiCadPcb& pcb, const PadRetention& keep = {});

// All dimensions in um. The tool point extends past the full diameter.
struct BackdrillProcess {
    int max_stub_um;
    int backdrill_oversize_um;  // Increase in diameter.
    int registration_um;        // Maximum lateral displacement.
    int depth_tol_um;
    int point_height_um;
    BackdrillProcess(int stub, int oversize, int registration, int tolerance, int point)
        : max_stub_um(stub), backdrill_oversize_um(oversize), registration_um(registration),
          depth_tol_um(tolerance), point_height_um(point) {}
};

struct BackdrillHit {
    long long x_nm, y_nm;  // Drill coordinates, positive Y up.
    std::string contact_layer;
    double contact_um;     // Face to copper centre.
    int min_um, max_um;    // Inclusive interval for the commanded point depth.
    std::optional<double> worst_stub_um{};
};

struct BackdrillGroup {
    std::string face;
    long long diameter_nm;
    int min_um, max_um, depth_um;
    std::vector<BackdrillHit> hits;
};

struct BackdrillPlan {
    std::vector<BackdrillGroup> groups;
    std::string schedule;
    std::map<std::string, std::string> files;  // File name to Excellon text.
};

// The native save contains tools and stops. Process tolerances travel with
// the job and must be supplied again on reload. Depth is measured at the
// innermost removed copper centre, using the flat-ended tool model.
struct CutLimits {
    double top_tolerance_um, bottom_tolerance_um;
    double registration_um = 0, clearance_um = 0;
};

struct CheckedBarrel {
    ViaCuts cuts;
    LayerSpan conductive;
    double top_residual_stub_mm = 0, bottom_residual_stub_mm = 0;
    std::optional<ViaStub> top, bottom;
};

struct CheckedBackdrills {
    KiCadPcb pcb;  // span_layers now describes surviving copper, including tertiary cuts.
    std::vector<CheckedBarrel> barrels;  // in pcb.vias order
    BackdrillPlan plan;
};

CheckedBackdrills check_native_backdrills(KiCadPcb pcb, const CutLimits& limits);

// Preserve both native operation slots and all unrelated bytes. The physical
// bore stays through. To change the electrical span, edit the two stop layers.
// Removing an existing face via replacement is refused.
CheckedBackdrills edit_native_backdrill(const KiCadPcb& pcb, std::size_t index, Vec2 position_um,
                                       double size_um, double drill_um, const ViaCuts& cuts,
                                       const CutLimits& limits);

// Throws on incomplete geometry or an unsafe cut. No partial plan.
BackdrillPlan plan_backdrills(const KiCadPcb& pcb, const BackdrillProcess& process);
void verify_backdrills(const BackdrillPlan& plan, const std::map<std::string, std::string>& returned);
}  // namespace kr
