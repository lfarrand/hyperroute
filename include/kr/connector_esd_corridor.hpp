// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace kr {

enum class ShellBond { Unknown, Floating, DirectGround, HybridRC };
struct ShellConnection {
    // A complete connectivity extraction distinguishes floating from unknown.
    bool traced = false, direct = false;
    std::optional<double> bleed_ohm, capacitance_f, rating_v;
    unsigned tabs = 0, stitching_vias = 0;
    double tab_h = 0, via_h = 0;
};
struct ShellStress {
    ShellBond bond = ShellBond::Unknown;
    bool assessed = false;
    double injected_a = 0, residual_v = 0, bleed_s = 0, spike_v = 0;
    std::vector<std::string_view> findings;
};
ShellStress audit_shell(const ShellConnection&, int contact_kv);

struct EsdCell {
    int x, y;
};
struct EsdCourtyard {
    EsdCell first, last;
    double limit_a;
}; // inclusive
struct EsdSheet {
    int width, height;
    // Equal square cells from the declared ground stackup. Zero denotes a void.
    std::vector<unsigned char> copper;
    std::vector<EsdCell> exits;
    std::vector<EsdCourtyard> sensitive;
};
struct EsdPartition {
    std::vector<double> exit_a, courtyard_inflow_a;
    static constexpr std::string_view crossing_code = "emc.esd_return_crosses_sensitive_ic";
    std::vector<std::size_t> crossings; // indices in EsdSheet::sensitive
    double relative_error = 0;
};
// One solve per source. nullopt means unassessed, including disconnected returns.
std::optional<EsdPartition> esd_partition(const EsdSheet&, EsdCell shell, double injected_a);

} // namespace kr
