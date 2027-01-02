// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ic_layout_stream.hpp"
#include "kr/pdk_registry.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ic_drc {

inline constexpr std::string_view kDrcDeckSchema = "kr.ic-drc-deck.v1";
inline constexpr std::string_view kDrcJobSchema = "kr.ic-drc-job.v1";
inline constexpr std::string_view kDrcReportSchema = "kr.ic-drc-report.v1";
inline constexpr std::string_view kDrcWaiverSchema = "kr.ic-drc-waiver.v1";
inline constexpr std::string_view kCheckerTool = "hyperroute-ic-drc";
inline constexpr std::string_view kCheckerVersion = "1.0.0";
inline constexpr std::uint64_t kMaxDeckBytes = 16ULL << 20;  // 16 MiB

enum class RuleClass {
    MinWidth,
    MinSpacing,
    MinSpacingCross,
    Enclosure,
    GateExtension,
    WellLatchup,
    Density,
    Antenna,
    Unsupported,
};

enum class WellLatchupKind {
    WellMinWidth,
    WellSpacing,
    WellTapDistance,
};

enum class QualificationStatus {
    Qualified,
    Failed,
    Blocked,
};

enum class FindingSeverity {
    Error,
    Warning,
};

enum class FindingCode {
    SchemaInvalid,
    PdkUnavailable,
    StreamBindingMismatch,
    DeckInvalid,
    UnsupportedRule,
    ReportCapped,
    IncompleteRun,
    MinWidth,
    MinSpacing,
    MinSpacingCross,
    Enclosure,
    GateExtension,
    WellLatchup,
    Density,
    Antenna,
    WaiverInvalid,
    IoError,
};

const char* rule_class_label(RuleClass rc);
const char* well_latchup_kind_label(WellLatchupKind kind);
const char* qualification_status_label(QualificationStatus status);
const char* finding_severity_label(FindingSeverity severity);
const char* finding_code_name(FindingCode code);

std::optional<RuleClass> parse_rule_class(std::string_view s);
std::optional<WellLatchupKind> parse_well_latchup_kind(std::string_view s);

struct DbuBox {
    std::int64_t x1 = 0;
    std::int64_t y1 = 0;
    std::int64_t x2 = 0;
    std::int64_t y2 = 0;

    bool operator==(const DbuBox& o) const = default;
    std::int64_t width() const { return x2 - x1; }
    std::int64_t height() const { return y2 - y1; }
    bool valid() const { return x2 >= x1 && y2 >= y1; }
    bool non_empty() const { return x2 > x1 && y2 > y1; }
    bool intersects(const DbuBox& o) const {
        return x1 <= o.x2 && x2 >= o.x1 && y1 <= o.y2 && y2 >= o.y1;
    }
};

struct UmBox {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;

    bool operator==(const UmBox& o) const = default;
};

UmBox dbu_box_to_um(const DbuBox& box, std::int64_t dbu_per_um);

struct DrcLayerDef {
    std::string name;
    std::int32_t gds_layer = -1;
    std::int32_t gds_datatype = 0;

    bool operator==(const DrcLayerDef& o) const = default;
};

struct DrcRule {
    std::string id;
    RuleClass rule_class = RuleClass::MinWidth;
    std::string description;
    std::string layer;
    std::string secondary_layer;
    std::string tertiary_layer;
    std::string contact_layer;
    std::vector<std::string> cumulative_metal_layers;
    std::vector<std::string> cumulative_via_layers;
    std::string diode_layer;
    WellLatchupKind well_kind = WellLatchupKind::WellMinWidth;
    double value_um = 0.0;
    bool allow_overlap = false;
    bool only_overlapping = false;
    double min_density_pct = 0.0;
    double max_density_pct = 100.0;
    double window_um = 10.0;
    double step_um = 5.0;
    double max_antenna_ratio = 0.0;
    bool requires_final_fill = false;
    bool required = true;
    std::string unsupported_token;

    bool operator==(const DrcRule& o) const = default;
};

struct DrcDeck {
    std::string schema = std::string(kDrcDeckSchema);
    std::string name;
    std::string version = "1.0.0";
    std::string pdk_id;
    std::string metal_stack;
    std::string unit = "um";
    double manufacturing_grid_um = 0.005;
    std::string deck_sha256;
    std::string source_path;
    std::vector<DrcLayerDef> layers;
    std::vector<DrcRule> rules;

    bool operator==(const DrcDeck& o) const = default;
};

struct DrcExclusion {
    std::string exclusion_id;
    std::string rule_id;
    std::string cell;
    std::optional<DbuBox> region_dbu;
    std::string reason;

    bool operator==(const DrcExclusion& o) const = default;
};

struct DrcWaiver {
    std::string waiver_id;
    std::string rule_id;
    std::string cell;
    std::optional<std::int32_t> gds_layer;
    std::optional<std::int32_t> gds_datatype;
    std::optional<DbuBox> witness_dbu;
    std::string reason;
    std::string signer;
    std::string provenance;
    std::string expires_utc;
    bool approved = false;
    std::string waiver_sha256;

    bool operator==(const DrcWaiver& o) const = default;
};

struct DrcFinding {
    FindingCode code = FindingCode::MinWidth;
    FindingSeverity severity = FindingSeverity::Error;
    std::string deck_rule_id;
    RuleClass rule_class = RuleClass::MinWidth;
    std::string cell;
    std::string instance_path;
    std::string layer_name;
    std::int32_t gds_layer = -1;
    std::int32_t gds_datatype = -1;
    std::string secondary_layer_name;
    std::int32_t secondary_gds_layer = -1;
    std::int32_t secondary_gds_datatype = -1;
    DbuBox witness_dbu;
    UmBox witness_um;
    double measured_value = 0.0;
    double limit_value = 0.0;
    std::string value_unit;
    bool requires_final_fill = false;
    bool waived = false;
    std::string waiver_id;
    std::string message;
};

struct RuleCoverageEntry {
    std::string deck_rule_id;
    RuleClass rule_class = RuleClass::MinWidth;
    bool supported = true;
    bool checked = false;
    bool excluded = false;
    bool requires_final_fill = false;
    std::size_t violation_count = 0;
    std::size_t waived_count = 0;
    std::string status;
};

struct WaiverAuditEntry {
    std::string waiver_id;
    std::string rule_id;
    std::string cell;
    std::string reason;
    std::string signer;
    std::string provenance;
    std::string expires_utc;
    bool approved = false;
    bool expired = false;
    bool valid = false;
    std::size_t matched_finding_count = 0;
    std::string waiver_sha256;
    std::string status;
};

struct DeckParseResult {
    bool ok = false;
    DrcDeck deck;
    std::vector<DrcFinding> findings;
};

struct DrcOptions {
    std::optional<kr::ic_stream::StreamFormat> expected_format;
    std::optional<std::string> expected_stream_sha256;
    std::optional<kr::ic_stream::StreamAuditRecord> expected_stream_audit;
    std::string top_cell_override;
    // 0 means unlimited; > 0 caps emitted geometric findings and triggers fail-closed ReportCapped.
    std::size_t max_findings = 0;
    std::string as_of_utc = "2027-01-01T00:00:00Z";
    bool require_drc_stage = true;
    bool simulate_incomplete_run = false;
    std::vector<DrcExclusion> exclusions;
    std::vector<DrcWaiver> waivers;
};

struct DrcReport {
    std::string schema = std::string(kDrcReportSchema);
    QualificationStatus status = QualificationStatus::Blocked;
    bool qualified = false;
    bool run_complete = false;
    bool report_capped = false;
    bool has_unsupported_rules = false;
    bool stream_binding_verified = false;
    bool requires_final_fill = false;
    std::vector<std::string> qualification_blockers;

    kr::ic_stream::StreamFormat stream_format = kr::ic_stream::StreamFormat::Gdsii;
    std::string stream_sha256;
    std::uint64_t stream_bytes = 0;
    std::string top_cell;
    std::int64_t dbu_per_um = 1000;

    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    std::string deck_name;
    std::string deck_version;
    std::string deck_sha256;
    std::string checker_tool = std::string(kCheckerTool);
    std::string checker_version = std::string(kCheckerVersion);

    std::size_t rules_total = 0;
    std::size_t rules_supported = 0;
    std::size_t rules_checked = 0;
    std::size_t rules_unsupported = 0;
    std::size_t rules_excluded = 0;
    std::size_t total_raw_violations = 0;
    std::size_t unwaived_error_count = 0;
    std::size_t waived_finding_count = 0;
    std::size_t warning_count = 0;
    std::size_t pending_final_fill_count = 0;

    std::vector<RuleCoverageEntry> rule_coverage;
    std::vector<DrcExclusion> exclusions;
    std::vector<WaiverAuditEntry> waiver_audit;
    std::vector<DrcFinding> findings;
    std::vector<DrcFinding> waived_findings;

    kr::ic_stream::DownstreamAuditEnvelope downstream_audit;
    std::string report_sha256;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

// Compute deterministic SHA-256 digests for programmatic DRC decks and waivers.
std::string compute_deck_sha256(const DrcDeck& deck);
std::string compute_waiver_sha256(const DrcWaiver& waiver);

// Parse a text DRC deck (compatible with Item 1073 synth180_1p5m.drc syntax and full rule classes)
// or a strict RFC-8259 JSON DRC deck (kr.ic-drc-deck.v1).
DeckParseResult parse_drc_deck(std::string_view text, std::string_view source_name = "");
DeckParseResult read_drc_deck_file(const std::filesystem::path& path);

// Run IC process DRC directly on raw GDSII or OASIS binary stream bytes, binding cryptographically
// to exact stream_sha256 and emitting a verified Item 1077 DownstreamAuditEnvelope.
DrcReport run_ic_drc_bytes(std::string_view stream_bytes,
                           const DrcDeck& deck,
                           const DrcOptions& options = {},
                           const kr::pdk::PdkRegistry* registry = nullptr);

// Run IC process DRC directly on a local GDSII or OASIS stream file (read-only).
DrcReport run_ic_drc_file(const std::filesystem::path& stream_path,
                          const DrcDeck& deck,
                          const DrcOptions& options = {},
                          const kr::pdk::PdkRegistry* registry = nullptr);

// Run IC process DRC using the PDK's registered DRC rule deck asset (verifying deck SHA-256 and
// PDK DRC stage availability from Item 1073 PdkRegistry).
DrcReport run_ic_drc_with_pdk(std::string_view stream_bytes,
                              const kr::pdk::PdkRegistry& registry,
                              std::string_view pdk_id,
                              const DrcOptions& options = {},
                              std::string_view deck_name_override = "");

// Verify that a DrcReport and its embedded DownstreamAuditEnvelope match exact binary stream bytes.
kr::ic_stream::AuditVerifyResult verify_drc_report_stream_binding(
    const DrcReport& report,
    std::string_view stream_bytes,
    const kr::ic_stream::StreamAuditRecord* expected_stream_audit = nullptr);

// Standalone offline CLI entrypoint (--ic-drc FILE) executing a kr.ic-drc-job.v1 JSON file.
DrcReport run_ic_drc_job_file(const std::filesystem::path& job_path);

}  // namespace kr::ic_drc
