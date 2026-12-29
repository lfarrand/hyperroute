// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

namespace kr {
struct KiCadPcb;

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

// Throws on incomplete geometry or an unsafe cut. No partial plan.
BackdrillPlan plan_backdrills(const KiCadPcb& pcb, const BackdrillProcess& process);
void verify_backdrills(const BackdrillPlan& plan, const std::map<std::string, std::string>& returned);
}  // namespace kr
