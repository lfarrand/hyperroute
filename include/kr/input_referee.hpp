// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room board-integrity referee for native KiCad .kicad_pcb files (plan item 186).
//
// Compares a candidate output board against an independently parsed reference input board
// and checks six invariants with stable refusal codes:
//   1. Exact component reference set and copper layer count.
//   2. Per-component 2D rigid pad-pose fit (rotation + translation, det = +1, rejecting
//      unintended mirroring det = -1 unless the part legally changed assembly side) across
//      all copper pads within 2 um, plus pad shape, size, corner radius, drill size/shape/
//      offset, plating, and copper layer mask (ignoring paste-only non-copper apertures).
//   3. Courtyard preservation (F.CrtYd / B.CrtYd bounding area and polygon not deleted or
//      shrunk) and absence of positive-area courtyard overlap on finished placements.
//   4. Locked or fixed component poses (<= 10 um position, <= 0.05 deg angle) and allowed
//      assembly side (top-only when declared).
//   5. Board outline and cutout geometry preservation.
//   6. Exact netlist pad partition preservation, allowing only swaps listed in an
//      accompanying ECO JSON file from item 70 or item 125.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/referee_codes.hpp"
#include "kr/zone_signature.hpp"

namespace kr {

// Authorized pin-to-net reassignment from an item 70 ECO JSON file.
struct EcoPinAssignment {
    std::string ref;
    std::string pad;
    std::string old_net;
    std::string new_net;
};

// Authorized equal-part swap from an item 125 ECO JSON file.
struct EcoPartSwap {
    std::string group;
    std::string ref_a;
    std::string ref_b;
    bool swap_nets = true;
};

// Parsed schema_version=1 ECO allow-list for authorized pin or equal-part swaps.
struct EcoSwapAllowList {
    int schema_version = 1;
    std::vector<EcoPinAssignment> pin_assignments;
    std::vector<EcoPartSwap> part_swaps;
};

// Strictly parse an item 70 or item 125 ECO JSON document. Throws std::invalid_argument on error.
EcoSwapAllowList parse_eco_swap_json(std::string_view json_text);

// Referee tolerances and policy options.
struct InputRefereeOptions {
    double pad_pose_tol_um = 2.0;
    double geometry_tol_um = 2.0;
    double ratio_tol = 1e-3;
    double locked_pos_tol_um = 10.0;
    double locked_angle_tol_deg = 0.05;
    bool check_courtyard_overlap = true;
    bool top_only = false;
    std::vector<std::string> fixed_refs;
    std::vector<std::string> top_only_refs;
    std::optional<EcoSwapAllowList> eco;
    bool check_zones = true;
    ZoneComparisonOptions zone_options;
};

struct RefereeViolation {
    std::string code;
    std::string object;
    std::string detail;
};

struct ComponentFitSummary {
    std::string reference;
    bool side_flipped = false;
    int determinant = 1;
    double max_pad_residual_um = 0.0;
    std::size_t copper_pad_count = 0;
};

struct InputRefereeReport {
    int schema_version = 1;
    bool passed = true;
    std::size_t components_checked = 0;
    std::size_t copper_pads_checked = 0;
    std::size_t zones_checked = 0;
    std::size_t eco_swaps_applied = 0;
    std::vector<RefereeViolation> violations;
    std::vector<ZoneSemanticDrift> zone_drifts;
    std::vector<ComponentFitSummary> component_fits;

    bool has_code(std::string_view code) const;
    std::string to_json() const;
};

// Verify a candidate board against an independently parsed reference input board.
InputRefereeReport verify_board_against_input(const KiCadPcb& reference_input,
                                              const KiCadPcb& candidate_output,
                                              const InputRefereeOptions& options = {});

// Parse both .kicad_pcb documents independently from raw text and verify all invariants.
InputRefereeReport verify_board_text_against_input_text(std::string_view reference_pcb_text,
                                                        std::string_view candidate_pcb_text,
                                                        const InputRefereeOptions& options = {});

// Read and parse both .kicad_pcb files independently from disk without modifying either file.
InputRefereeReport verify_board_files_against_input(const std::string& reference_pcb_path,
                                                    const std::string& candidate_pcb_path,
                                                    const InputRefereeOptions& options = {});

}  // namespace kr
