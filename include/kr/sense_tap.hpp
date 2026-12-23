// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Physical Kelvin sense-tap branch verification, switching quiet-zone envelope
// checks, and role-aware local decoupling-loop copper-path audits (plan item 194).
//
// Conventions:
//  * Lengths and coordinates use micrometres (um) internally and millimetres (mm)
//    where field names end with `_mm`.
//  * All graph builds, tie-breaks, and JSON/HTML outputs are deterministic and
//    independent of thread count.
//  * When no sense-tap or decoupling-loop contract is active, callers perform
//    zero extra work.

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/board.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

struct RouteResult;
struct Violation;

inline constexpr int kSenseTapSchemaVersion = 1;
inline constexpr double kDefaultTapRadiusUm = 750.0;
inline constexpr double kDefaultQuietClearanceUm = 500.0;

// Quiet keep-away envelope around switching copper and pours.
struct QuietKeepAwaySpec {
    std::string net;                                      // Switching net name or glob pattern (for example "/SW").
    std::string zone_name;                                // Optional zone name filter; empty matches all copper of net.
    double min_clearance_um = kDefaultQuietClearanceUm;   // Required edge-to-edge separation in um (> 0).
    bool adjacent_layer_guard = true;                     // Guard adjacent copper layers (|layer_a - layer_b| <= 1).
    bool all_layers_projection = false;                   // Guard all copper layers horizontally over the switching copper.
    bool hard = true;                                     // True forbids entry during routing; false applies soft_penalty.
    double soft_penalty = 20.0;                           // Penalty multiplier used when hard is false.

    bool operator==(const QuietKeepAwaySpec&) const = default;
};

// Physical Kelvin sense-tap and quiet-zone contract for a regulated rail or sense trace.
struct SenseTapContract {
    std::string name;                                     // Optional contract label.
    std::string net;                                      // Optional rail net name; empty infers net from sense_pin.
    std::string sense_pin;                                // Sense pad identifier ("REF:PIN" or "REF-PIN").
    std::vector<std::string> allowed_tap_pads;            // Allowed Kelvin tap pads (for example "C6:1").
    std::vector<std::string> forbidden_shared_load_pads;  // Forbidden load pads (for example "L1:2").
    double tap_radius_um = kDefaultTapRadiusUm;           // Maximum allowed distance from first junction to allowed pad.
    std::vector<QuietKeepAwaySpec> quiet_keep_away;       // Switching copper and pour keep-away envelopes.
    std::vector<std::string> quiet_sense_nets;            // Optional extra quiet sense nets (for example "/FB").

    bool operator==(const SenseTapContract&) const = default;
};

// Role-aware local decoupling-loop specification (supply leg + return leg).
struct DecouplingLoopSpec {
    std::string name;                                     // Optional loop label.
    std::string role;                                     // Circuit role (for example "driver_vcc", "input_hot_loop").
    std::string ic_supply_pin;                            // IC supply pad ("REF:PIN" or "REF-PIN").
    std::string cap_supply_pad;                           // Capacitor supply pad ("REF:PIN" or "REF-PIN").
    std::string cap_return_pad;                           // Capacitor return pad ("REF:PIN" or "REF-PIN").
    std::string ic_return_pin;                            // IC return pad ("REF:PIN" or "REF-PIN").
    double max_loop_mm = 10.0;                            // Maximum allowed routed copper + via barrel loop length (mm).
    std::optional<double> max_detour_ratio;               // Optional ceiling on total_loop_mm / euclidean_loop_mm.
    bool reserve_before_routing = false;                  // If the loop misses its limit, try both paths first (item 205).

    bool operator==(const DecouplingLoopSpec&) const = default;
};

enum class SenseTapIssueKind {
    SenseTapViolation,
    QuietZoneViolation,
};

const char* sense_tap_issue_kind_name(SenseTapIssueKind kind);

struct SenseTapViolation {
    std::string contract_name;
    std::string net;
    std::string sense_pin;
    std::string attached_pad;        // Nearest pad at the violating junction, if any.
    Vec2 junction_um;
    std::string junction_layer;
    double dist_to_allowed_um = 0.0;
    double tap_radius_um = 0.0;
    bool hit_forbidden_pad = false;
    std::string reason;
};

struct QuietZoneViolation {
    std::string contract_name;
    std::string sense_net;
    std::string quiet_net;
    std::string zone_name;
    std::string sense_layer;
    std::string quiet_layer;
    bool vertical_projection = false;
    Vec2 where_um;
    double measured_clearance_um = 0.0;
    double min_clearance_um = 0.0;
    std::string reason;
};

struct SenseTapAuditResult {
    std::string contract_name;
    std::string net;
    std::string sense_pin;
    bool passed = true;
    bool tap_checked = false;
    bool quiet_checked = false;
    std::string nearest_allowed_pad;
    std::optional<Vec2> first_junction_um;
    std::string first_junction_layer;
    std::optional<double> dist_to_allowed_um;
    double tap_radius_um = kDefaultTapRadiusUm;
    std::optional<double> min_quiet_clearance_um;
    std::vector<SenseTapViolation> tap_violations;
    std::vector<QuietZoneViolation> quiet_violations;
    std::vector<std::string> notes;
};

struct DecouplingLoopResult {
    std::string name;
    std::string role;
    std::string ic_supply_pin;
    std::string cap_supply_pad;
    std::string cap_return_pad;
    std::string ic_return_pin;
    std::string supply_net;
    std::string return_net;
    bool supply_connected = false;
    bool return_connected = false;
    double supply_leg_mm = 0.0;
    double return_leg_mm = 0.0;
    double via_barrel_mm = 0.0;
    double total_loop_mm = 0.0;
    double euclidean_loop_mm = 0.0;
    double detour_ratio = 0.0;
    int supply_vias = 0;
    int return_vias = 0;
    double max_loop_mm = 10.0;
    std::optional<double> max_detour_ratio;
    bool passed = false;
    std::string reason;
};

struct SenseTapBoardAuditReport {
    int schema_version = kSenseTapSchemaVersion;
    std::vector<SenseTapAuditResult> sense_taps;
    std::vector<DecouplingLoopResult> decoupling_loops;

    bool empty() const { return sense_taps.empty() && decoupling_loops.empty(); }
    int total_tap_violations() const;
    int total_quiet_violations() const;
    int total_decoupling_failures() const;
    bool passed() const;
};

// Parse "REF:PIN" or "REF-PIN" into (ref, pin). Returns false if invalid.
bool split_pad_spec(std::string_view spec, std::string& out_ref, std::string& out_pin);

// Match a pad specification against a Board pad (accepts "REF:PIN" and "REF-PIN").
bool board_pad_matches(const Pad& pad, std::string_view spec);

// Match a pad specification against a KiCadPad (accepts pad number or pin_function).
bool kicad_pad_matches(const KiCadPad& pad, std::string_view spec);

// Audit physical Kelvin sense-tap topology, quiet keep-away envelopes, and
// role-aware local decoupling copper loops on a finished KiCadPcb (tracks,
// routed arcs, vias, pads, and refilled zone filled_polygon regions).
SenseTapBoardAuditReport audit_sense_taps_kicad(
    const KiCadPcb& pcb,
    const std::vector<SenseTapContract>& contracts,
    const std::vector<DecouplingLoopSpec>& decoupling_loops = {});

// Audit physical Kelvin sense-tap topology, quiet keep-away envelopes, and
// role-aware local decoupling copper loops on a routed Board + RouteResult.
SenseTapBoardAuditReport audit_sense_taps_board(
    const Board& board,
    const RouteResult& result,
    const std::vector<SenseTapContract>& contracts,
    const std::vector<DecouplingLoopSpec>& decoupling_loops = {});

namespace detail {
// The router and the verifier already have the fixed copper that remains after the edits.
SenseTapBoardAuditReport audit_sense_taps_written(
    const Board& written, const RouteResult& result,
    const std::vector<SenseTapContract>& contracts,
    const std::vector<DecouplingLoopSpec>& decoupling_loops = {});

// Append the hard violations on the same board.
void audit_sense_taps_board_into_violations(
    const Board& board,
    const RouteResult& result,
    const std::vector<SenseTapContract>& contracts,
    std::vector<Violation>& out_violations);
}  // namespace detail

// Deterministic locale-independent JSON serialization (schema_version = 1).
std::string format_sense_tap_audit_json(const SenseTapBoardAuditReport& report);

// Self-contained escaped HTML fragment for the unified board audit report.
std::string render_sense_tap_audit_html(const SenseTapBoardAuditReport& report);

}  // namespace kr
