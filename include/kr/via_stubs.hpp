// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {
struct KiCadPcb;
struct KiCadDesignRules;

// Depths from the top copper surface, in board layer order. Empty for an incomplete stack.
std::vector<double> copper_centres_um(const KiCadPcb& pcb);

struct ViaStubOptions {
    std::map<std::string, double> net_limits_um;
    std::map<std::string, double> class_limits_um;
    std::optional<double> depth_tolerance_um;
    std::optional<double> top_tolerance_um, bottom_tolerance_um;
    bool retain_all = false;  // Manufacturing readback needs every end.
};

struct ViaStub {
    std::size_t via_index = 0;
    std::string net, side, contact_layer, end_layer;
    double length_um = 0;
    std::optional<double> quarter_wave_ghz;
    bool backdrilled = false;
    bool contact_at_risk = false;
    std::optional<double> min_um, max_um, limit_um;
    std::string comparison = "no_limit";
};

struct UnknownViaStub {
    std::size_t via_index;
    std::string net, reason;
};

struct ViaStubReport {
    std::string status = "unknown";
    std::size_t via_count = 0;
    std::size_t stub_count = 0;
    std::vector<ViaStub> longest;
    std::vector<ViaStub> exceeded;
    std::vector<ViaStub> attention;  // Missing input or possible loss of a contact, including ends outside the ten.
    std::vector<UnknownViaStub> unknown;
    std::vector<std::string> unmatched_classes;
};

// Read native copper only. The report does not change route legality.
ViaStubReport audit_via_stubs(const KiCadPcb& pcb, const KiCadDesignRules* rules = nullptr,
                              const ViaStubOptions& options = {});
std::string format_via_stubs_json(const ViaStubReport& report);
}  // namespace kr
