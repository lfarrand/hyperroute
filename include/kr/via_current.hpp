// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Current in each via barrel against an IPC-2152 limit (plan item 306).
//
// The DC solver gives the current in each barrel. This check adds the limit for the drill
// size, the plating thickness and the permitted temperature rise. It uses the same limit
// as the via cluster check in vmin_signoff. A via without a known limit does not pass.

#include <optional>
#include <string>
#include <vector>

#include "kr/thermal_dc.hpp"

namespace kr {

enum class ViaCurrentStatus { WithinLimit, AboveLimit, Unassessed };

const char* via_current_status_text(ViaCurrentStatus status);

struct ViaCurrentRow {
    DcViaResult via;
    std::string top_layer_name;
    std::string bot_layer_name;
    std::optional<double> limit_a;
    ViaCurrentStatus status = ViaCurrentStatus::Unassessed;
    std::string reason;  // Why a via is unassessed.
};

struct ViaCurrentFinding {
    std::string code;
    std::string severity;
    std::string net;
    std::string via_id;
    Vec2 pos_um;
    double current_a = 0.0;
    double limit_a = 0.0;
    std::string message;
};

struct ViaCurrentReport {
    std::string net;
    std::string disclaimer = kThermalDcDisclaimer;
    double ambient_c = 25.0;
    double delta_t_c = kDefaultDeltaTC;
    int above_limit = 0;
    int unassessed = 0;
    std::vector<ViaCurrentRow> vias;  // Board order.
    std::vector<ViaCurrentFinding> findings;

    bool passed() const { return above_limit == 0 && unassessed == 0; }
};

// Barrel length (um) from the middle of the first copper layer to the middle of the last.
double stackup_via_span_um(const ThermalDcStackup& stackup, int top_layer, int bot_layer);

// Compare each via of one solved net with its limit. `dc` must be a result for `stackup`.
ViaCurrentReport check_via_currents(const ThermalDcStackup& stackup, const DcNetSolveResult& dc,
                                    double delta_t_c = kDefaultDeltaTC);

// Locale-independent output in board order.
std::string format_via_current_json(const ViaCurrentReport& report);
std::string format_via_current_list_json(const std::vector<ViaCurrentReport>& reports);
std::string render_via_current_html(const ViaCurrentReport& report);

}  // namespace kr
