// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Headless cross-format board loader, canonical fact comparator, supplement
// digest verifier, and lossless Specctra .ses eligibility checker (Plan item 168).
// All canonical geometry uses micrometres (um) in the board frame (Y up, layer 0 = top).

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/allegro_reader.hpp"
#include "kr/altium_reader.hpp"
#include "kr/board.hpp"
#include "kr/board_input.hpp"
#include "kr/gerber_reader.hpp"
#include "kr/input_facts.hpp"
#include "kr/router.hpp"
#include "kr/via_spans.hpp"

namespace kr {

// Append routed copper to an unmodified direct reader input. Pass the board used
// for routing and its original binary bytes. Returns a new binary image only
// after native read-back, clearance and pad connectivity checks. Throws
// std::invalid_argument with a native.* refusal code on unsupported edits.
std::string write_native_copper(std::string_view source, const Board& board, const RouteResult& route);

struct CrossFormatLockedWireSpec {
    std::string net;
    std::string layer;
    double width_um = 0.0;
    Vec2 start_um{};
    Vec2 end_um{};
};

struct CrossFormatFixedViaSpec {
    std::string net;
    std::string padstack;
    Vec2 pos_um{};
    int layer_from = -1;
    int layer_to = -1;
    ViaKind kind = ViaKind::Through;
};

struct CrossFormatSupplement {
    unsigned version = 1;
    std::string source_name;
    std::string source_sha256;
    std::map<std::string, std::string> source_digests;
    std::map<std::string, double> part_power_w;
    std::vector<CrossFormatLockedWireSpec> locked_wires;
    std::vector<CrossFormatFixedViaSpec> fixed_vias;
    std::vector<std::string> unsupported_constraints;
    bool has_gerber_design_supplement = false;
    GerberDesignSupplement gerber_supplement;
};

struct CrossFormatLoadOptions {
    std::string supplement_path;
    std::string altium_board_path;
    std::string altium_variant;
    std::string expected_truth_path;
    InputBudget budget{};
};

struct CanonicalLayerFact {
    int index = -1;
    std::string source_name;
    bool is_plane = false;
};

struct CanonicalComponentFact {
    std::string ref;
    std::string source_id;
    bool mirrored = false;
    Vec2 pos_um{};
    std::optional<double> operating_power_w;
    std::string power_source;
};

struct CanonicalPadFact {
    std::string component;
    std::string pin;
    std::string source_id;
    std::string net;
    Vec2 pos_um{};
    std::vector<int> layers;
    bool mirrored = false;
    bool plated = false;
    double drill_um = 0.0;
    Box bbox_um{};
};

struct CanonicalNetFact {
    std::string name;
    std::vector<std::string> pad_keys;
    double width_um = 0.0;
    double clearance_um = 0.0;
    double min_width_um = 0.0;
};

struct CanonicalLockedWireFact {
    std::string net;
    int layer = -1;
    double width_um = 0.0;
    Vec2 start_um{};
    Vec2 end_um{};
};

struct CanonicalViaSpanFact {
    std::string net;
    Vec2 pos_um{};
    int layer_from = -1;
    int layer_to = -1;
    ViaKind kind = ViaKind::Through;
    double diameter_um = 0.0;
    double drill_um = 0.0;
};

struct CanonicalGapFact {
    std::string pad_a;
    std::string pad_b;
    int layer = -1;
    double gap_um = 0.0;
};

struct CanonicalLossRecord {
    std::string category;
    std::string reason;
};

// Reasons to refuse a Specctra .ses session.
enum class SesRefusal {
    ClearanceBroken,
    InspectionOnly,
    InvalidIdentifier,
    LossyMapping,
    ParseError,
    StaleSupplement,
    UnsupportedConstraint,
    UnsupportedVia,
};

const char* ses_refusal_code_name(SesRefusal refusal);

struct SesEligibility {
    bool allowed = false;
    std::string refusal_code;
    std::string reason;
    std::vector<std::string> details;
};

struct CanonicalBoardFacts {
    BoardFormatKind format = BoardFormatKind::Unknown;
    std::string format_key;
    std::string source_path;
    std::string revision;
    std::string unit;
    double precision_um = 0.0;
    bool source_y_down = false;
    std::map<std::string, std::string> file_hashes;
    std::vector<CanonicalLayerFact> layers;
    Box outline_bbox_um{};
    std::vector<Box> cutout_bboxes_um;
    std::vector<CanonicalComponentFact> components;
    std::vector<CanonicalPadFact> pads;
    std::vector<CanonicalNetFact> nets;
    std::vector<CanonicalLockedWireFact> locked_wires;
    std::vector<CanonicalViaSpanFact> via_spans;
    std::vector<CanonicalGapFact> pad_gaps;
    std::map<std::string, bool> operation_allowed;
    std::vector<InputIssue> route_refusals;
    SesEligibility ses_eligibility;
    std::vector<CanonicalLossRecord> expected_losses;
};

struct LoadedCrossFormatBoard {
    Board board;
    CanonicalBoardFacts facts;
    std::vector<std::string> protected_nets;
    std::vector<std::string> warnings;
};

struct ExpectedTruthFormatSpec {
    std::string format_key;
    std::string revision;
    std::string unit;
    double precision_um = 0.0;
    bool source_y_down = false;
    bool route_allowed = true;
    bool ses_allowed = true;
    std::map<std::string, std::string> file_hashes;
    std::vector<std::string> source_layer_names;
    std::map<std::string, std::string> component_source_ids;
    std::vector<std::string> expected_loss_categories;
};

struct ExpectedTruthManifest {
    unsigned schema_version = 1;
    std::string design_name;
    std::string license;
    int copper_layer_count = 0;
    Box outline_bbox_um{};
    std::vector<Box> cutout_bboxes_um;
    std::vector<CanonicalComponentFact> components;
    std::vector<CanonicalPadFact> pads;
    std::vector<CanonicalNetFact> nets;
    std::vector<CanonicalLockedWireFact> locked_wires;
    std::vector<CanonicalViaSpanFact> via_spans;
    std::vector<CanonicalGapFact> pad_gaps;
    std::map<std::string, ExpectedTruthFormatSpec> formats;
};

struct TruthComparisonReport {
    std::string format_key;
    double tolerance_um = 0.0;
    bool passed = false;
    std::vector<std::string> checked_items;
    std::vector<std::string> mismatches;
    std::vector<CanonicalLossRecord> reported_losses;
};

struct SesRoundTripReport {
    bool attempted = false;
    bool passed = false;
    std::string refusal_code;
    std::string reason;
    std::string ses_sha256;
    int wires_written = 0;
    int vias_written = 0;
    int wires_reloaded = 0;
    int vias_reloaded = 0;
    int nets_matched = 0;
    int layers_matched = 0;
    int verify_violations = 0;
    bool all_routed_nets_connected = false;
    std::vector<std::string> mismatches;
};

struct CrossFormatRunReport {
    CanonicalBoardFacts facts;
    std::optional<TruthComparisonReport> truth_comparison;
    bool routed = false;
    int connections = 0;
    int connections_routed = 0;
    int nets_to_route = 0;
    int nets_complete = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long expansions = 0;
    long long searches = 0;
    bool stopped_early = false;
    int verify_violations = 0;
    bool preserved_copper_ok = false;
    bool all_nets_connected = false;
    std::vector<std::string> disconnected_nets;
    std::vector<std::string> rule_violations;
    SesRoundTripReport ses_roundtrip;
    std::string route_sha256;
    std::string ses_text;
};

// Parse an optional declared JSON supplement (Gerber design supplement + SHA-256 digests + watts + locked copper).
CrossFormatSupplement parse_cross_format_supplement(std::string_view json_text,
                                                    std::string source_name = "supplement.json");

// Verify declared primary-file SHA-256 digests against actual file digests.
std::vector<InputIssue> verify_supplement_digests(const std::map<std::string, std::string>& declared_digests,
                                                  const std::map<std::string, std::string>& actual_digests,
                                                  const std::string& supplement_name);

// Load any supported format (KiCad, DSN, Altium, Allegro, Gerber) headlessly without any external editor.
LoadedCrossFormatBoard load_cross_format_file(const std::filesystem::path& path,
                                              const CrossFormatLoadOptions& opts = {});

// Extract canonical facts from an already-loaded Board (useful for mutation/fault-injection testing).
CanonicalBoardFacts build_canonical_facts(const Board& board, BoardFormatKind format,
                                          const std::string& format_key, const std::string& source_path,
                                          const std::string& revision);

// Verify whether Specctra .ses output is lossless for `board` (and optional `route`).
SesEligibility check_ses_eligibility(const Board& board, const RouteResult* route = nullptr);

// Emit Specctra .ses text only when `check_ses_eligibility()` passes; throws std::invalid_argument otherwise.
std::string write_ses_checked(const Board& board, const RouteResult& route, const std::string& session_name,
                              const std::string& base_design);

// Re-read emitted .ses text against the same normalized design to confirm net, layer, and clearance identity.
// Complete publication also requires a KiCad anchor at each contact.
SesRoundTripReport verify_ses_roundtrip(const Board& board, const RouteResult& route, std::string_view ses_text,
                                        const RouterOptions& opt = {}, bool require_anchors = false);

// Independent exact-geometry copper connectivity check for net `net_idx`.
bool check_copper_connected(const Board& board, const RouteResult& route, int net_idx, bool include_existing = true);

// Parse an independent expected-truth JSON manifest.
ExpectedTruthManifest parse_expected_truth_json(std::string_view json_text);

// Compare canonical extracted facts against independent expected truth at source coordinate precision.
TruthComparisonReport compare_facts_against_truth(const CanonicalBoardFacts& facts,
                                                  const ExpectedTruthManifest& truth,
                                                  const std::string& format_key_override = {});

// Execute headless load, optional truth comparison, routing (when eligible), exact verification, and .ses check.
CrossFormatRunReport run_cross_format_pipeline(const std::filesystem::path& path,
                                               const CrossFormatLoadOptions& opts = {},
                                               const RouterOptions& route_opt = {});

// Serialize a deterministic, locale-independent JSON report for CLI and CI.
std::string format_cross_format_report_json(const CrossFormatRunReport& report);

// Plan item 244: free-angle copper format round-trip verification and clearance refusal.
struct FreeAngleSegment {
    std::string net;
    std::string layer;
    Vec2 start_um{};
    Vec2 end_um{};
    double width_um = 200.0;
};

struct FreeAngleArc {
    std::string net;
    std::string layer;
    Vec2 start_um{};
    Vec2 mid_um{};
    Vec2 end_um{};
    double width_um = 200.0;
};

struct FreeAngleFixture {
    double width_um = 40000.0;
    double height_um = 30000.0;
    double min_clearance_um = 150.0;
    std::vector<FreeAngleSegment> segments;           // 10 distinct non-45° free angles
    std::vector<FreeAngleArc> arcs;                   // 3 distinct circular arcs
    std::vector<FreeAngleSegment> neighbor_segments;  // foreign-net close-clearance neighbors
};

struct FormatGeometryReport {
    std::string format_name;
    double coordinate_step_um = 0.0;
    bool preserves_native_arcs = false;
    double max_endpoint_error_um = 0.0;
    double max_arc_error_um = 0.0;
    double max_clearance_delta_um = 0.0;  // largest clearance loss (source_gap - output_gap), >= 0
    double max_geometry_error_um = 0.0;   // max(max_endpoint_error_um, max_arc_error_um)
    bool exceeds_1um = false;             // true when geometry or clearance error exceeds 1.0 um
    bool breaks_clearance = false;        // true when any legal source pair drops below min_clearance_um
    bool writer_refused = false;          // true when the writer refused serialization
    std::string refusal_code;
    std::string refusal_reason;
};

// Build the deterministic Item 244 fixture (10 non-45° segments, 3 arcs, close-clearance neighbors).
// Coordinates are in micrometres (Y down, matching KiCad board coordinates).
FreeAngleFixture make_free_angle_format_fixture(double clearance_margin_um = 1.0);

// Round-trip `fixture` through Specctra .ses (write_ses_with_arcs + read_ses) at the specified resolution.
FormatGeometryReport check_free_angle_ses(const FreeAngleFixture& fixture,
                                          const std::string& resolution_unit = "um",
                                          double resolution_value = 10.0);

// Round-trip `fixture` through native .kicad_pcb (KiCadPcb::write_with_edits + read_kicad_pcb).
FormatGeometryReport check_free_angle_kicad_pcb(const FreeAngleFixture& fixture);

// Round-trip `fixture` through RS-274X Gerber at `dec_digits` (e.g. 6 = 1 nm, 5 = 10 nm, 3 = 1 um),
// or evaluate externally exported Gerber layer text (for example from KiCad 10.0.9) via parse_gerber_layer().
FormatGeometryReport check_free_angle_gerber(const FreeAngleFixture& fixture, int dec_digits = 6,
                                             std::string_view external_gerber_text = {});

}  // namespace kr
