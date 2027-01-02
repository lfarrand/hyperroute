// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/analog_ic_layout.hpp"
#include "kr/pdk_registry.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ic_stream {

inline constexpr std::string_view kStreamJobSchema = "kr.ic-stream-job.v1";
inline constexpr std::string_view kStreamAuditSchema = "kr.ic-stream-audit.v1";
inline constexpr std::string_view kDownstreamAuditSchema = "kr.ic-stream-downstream-audit.v1";
inline constexpr std::uint64_t kMaxStreamBytes = 128ULL << 20;  // 128 MiB

enum class StreamFormat {
    Gdsii,
    Oasis,
};

enum class PathEndType {
    Flush,      // GDSII PATHTYPE 0 / OASIS extension 0x00
    HalfWidth,  // GDSII PATHTYPE 2 / OASIS extension 0x05
    Round,      // GDSII PATHTYPE 1 / OASIS extension 0x05 (closest orthogonal)
};

enum class DownstreamStage {
    Drc,
    Lvs,
    Pex,
    Tapeout,
};

enum class FindingSeverity {
    Error,
    Warning,
};

enum class FindingCode {
    SchemaInvalid,
    PdkUnavailable,
    FoundryFormatMismatch,
    PrecisionOrOverflow,
    UnmappedLayerDatatype,
    MissingCellReference,
    CyclicHierarchy,
    TruncatedStream,
    CorruptedStream,
    VerificationMismatch,
    AuditBindingMismatch,
    IoError,
};

const char* stream_format_label(StreamFormat format);
const char* path_end_type_label(PathEndType end_type);
const char* downstream_stage_label(DownstreamStage stage);
const char* finding_severity_label(FindingSeverity severity);
const char* finding_code_name(FindingCode code);

std::optional<StreamFormat> parse_stream_format(std::string_view s);
std::optional<DownstreamStage> parse_downstream_stage(std::string_view s);

struct StreamPoint {
    std::int64_t x = 0;
    std::int64_t y = 0;

    bool operator==(const StreamPoint& o) const = default;
    bool operator<(const StreamPoint& o) const {
        return (x != o.x) ? (x < o.x) : (y < o.y);
    }
};

struct StreamTransform {
    std::int64_t x_dbu = 0;
    std::int64_t y_dbu = 0;
    bool mirror_x = false;      // Reflection across X-axis applied before rotation
    double angle_deg = 0.0;     // Counter-clockwise rotation in degrees [0, 360)
    double magnification = 1.0; // Positive scale factor

    bool operator==(const StreamTransform& o) const = default;
};

StreamTransform stream_transform_from_d4(const kr::analog_ic_layout::TransformDbu& tf);
std::optional<kr::analog_ic_layout::TransformDbu> stream_transform_to_d4(const StreamTransform& tf);

struct StreamPolygon {
    std::int32_t layer = 0;
    std::int32_t datatype = 0;
    // Open or closed ring of vertices in integer DBU; writers/readers normalize cleanly.
    std::vector<StreamPoint> points;

    bool operator==(const StreamPolygon& o) const = default;
};

struct StreamPath {
    std::int32_t layer = 0;
    std::int32_t datatype = 0;
    std::int64_t width_dbu = 0;
    PathEndType end_type = PathEndType::HalfWidth;
    std::vector<StreamPoint> points;

    bool operator==(const StreamPath& o) const = default;
};

struct StreamText {
    std::int32_t layer = 0;
    std::int32_t texttype = 0;
    std::string text;
    StreamTransform transform;

    bool operator==(const StreamText& o) const = default;
};

struct StreamInstance {
    std::string cell_name;
    StreamTransform transform;

    bool operator==(const StreamInstance& o) const = default;
};

struct StreamArrayRef {
    std::string cell_name;
    StreamTransform transform;
    std::int32_t cols = 1;
    std::int32_t rows = 1;
    // Step vectors in parent coordinates (DBU) for column and row axes.
    std::int64_t col_step_x_dbu = 0;
    std::int64_t col_step_y_dbu = 0;
    std::int64_t row_step_x_dbu = 0;
    std::int64_t row_step_y_dbu = 0;

    bool operator==(const StreamArrayRef& o) const = default;
};

struct StreamCell {
    std::string name;
    std::vector<StreamPolygon> polygons;
    std::vector<StreamPath> paths;
    std::vector<StreamText> texts;
    std::vector<StreamInstance> instances;
    std::vector<StreamArrayRef> arrays;

    bool operator==(const StreamCell& o) const = default;
};

struct StreamLibrary {
    std::string name = "HYPERROUTE_IC";
    std::int64_t dbu_per_um = 1000;
    double user_unit_um = 1.0;
    std::string top_cell;
    std::vector<StreamCell> cells;

    bool operator==(const StreamLibrary& o) const = default;
};

struct LayerDatatype {
    std::int32_t layer = -1;
    std::int32_t datatype = -1;

    bool operator==(const LayerDatatype& o) const = default;
    bool valid() const { return layer >= 0 && datatype >= 0; }
};

struct LayerMappingTable {
    std::map<kr::analog_ic_layout::LayerPurposeRef, LayerDatatype> layer_map;
    std::map<kr::analog_ic_layout::LayerPurposeRef, LayerDatatype> text_map;
    // Optional explicit cut layers keyed by canonical name ("contact", "via1", "via2", ...).
    std::map<std::string, LayerDatatype> cut_layer_map;
};

struct StreamFinding {
    FindingCode code = FindingCode::SchemaInvalid;
    FindingSeverity severity = FindingSeverity::Error;
    std::string cell;
    std::string subject;
    std::string message;
};

struct StreamStats {
    std::size_t cell_count = 0;
    std::size_t polygon_count = 0;
    std::size_t path_count = 0;
    std::size_t text_count = 0;
    std::size_t sref_count = 0;
    std::size_t aref_count = 0;

    bool operator==(const StreamStats& o) const = default;
};

struct StreamExportOptions {
    StreamFormat format = StreamFormat::Gdsii;
    std::optional<StreamFormat> required_format;
    std::string top_cell_override;
    std::optional<std::int64_t> target_dbu_per_um;
    double user_unit_um = 1.0;
    bool emit_device_subcells = true;
    bool emit_port_labels = true;
    bool emit_terminal_labels = true;
    bool compact_contact_arrays = true;
    bool prune_unreachable_cells = true;
    bool require_tapeout_stage = false;
    bool verify_roundtrip = true;
    bool oasis_use_crc32 = true;
    std::optional<LayerMappingTable> custom_layer_map;
};

struct LayoutToStreamResult {
    bool ok = false;
    StreamLibrary library;
    std::string layout_sha256;
    std::string pdk_fingerprint_sha256;
    bool redacted = false;
    std::vector<StreamFinding> findings;
};

struct StreamWriteResult {
    bool ok = false;
    StreamFormat format = StreamFormat::Gdsii;
    std::string bytes;
    std::string stream_sha256;
    StreamStats stats;
    std::vector<StreamFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct StreamReadResult {
    bool ok = false;
    StreamFormat format = StreamFormat::Gdsii;
    std::string stream_sha256;
    std::uint64_t stream_bytes = 0;
    StreamLibrary library;
    StreamStats stats;
    std::vector<StreamFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct StreamComparison {
    bool equivalent = false;
    std::vector<std::string> differences;

    std::string json() const;
};

struct StreamAuditRecord {
    std::string schema = std::string(kStreamAuditSchema);
    StreamFormat format = StreamFormat::Gdsii;
    std::string stream_sha256;
    std::uint64_t stream_bytes = 0;
    std::string layout_sha256;
    std::string schematic_revision_sha256;
    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    bool redacted = false;
    std::string library_name;
    std::string top_cell;
    std::int64_t dbu_per_um = 1000;
    std::int64_t grid_step_dbu = 1;
    double user_unit_um = 1.0;
    StreamStats stats;
    bool verified = false;
    std::string stream_path;
    std::string layout_path;
    std::string audit_record_sha256;

    std::string json() const;
};

struct DownstreamAuditEnvelope {
    std::string schema = std::string(kDownstreamAuditSchema);
    DownstreamStage stage = DownstreamStage::Drc;
    StreamFormat stream_format = StreamFormat::Gdsii;
    std::string stream_sha256;
    std::uint64_t stream_bytes = 0;
    std::string audit_record_sha256;
    std::string layout_sha256;
    std::string schematic_revision_sha256;
    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    std::string top_cell;
    std::string checker_tool;
    std::string checker_version;
    std::string rule_deck_sha256;
    bool passed = false;
    std::string summary;
    std::string stream_path;
    std::string envelope_sha256;

    std::string json() const;
};

struct StreamExportAndVerifyResult {
    bool ok = false;
    std::string bytes;
    StreamLibrary emitted_library;
    StreamLibrary readback_library;
    StreamAuditRecord audit;
    StreamComparison comparison;
    std::vector<StreamFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct AuditVerifyResult {
    bool valid = false;
    std::optional<StreamFormat> format;
    std::string actual_stream_sha256;
    std::string expected_stream_sha256;
    std::uint64_t stream_bytes = 0;
    std::string top_cell;
    StreamStats stats;
    std::vector<StreamFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct AuditParseResult {
    bool ok = false;
    StreamAuditRecord record;
    std::vector<StreamFinding> findings;
};

struct DownstreamAuditParseResult {
    bool ok = false;
    DownstreamAuditEnvelope envelope;
    std::vector<StreamFinding> findings;
};

// Build a deterministic layer/datatype mapping table from an Item 1073 PDK manifest.
LayerMappingTable build_layer_mapping_from_pdk(const kr::pdk::PdkManifest& manifest);

// Validate a StreamLibrary before writing or after reading (hierarchy, cycles, precision, layers).
std::vector<StreamFinding> validate_stream_library(const StreamLibrary& library,
                                                   StreamFormat format,
                                                   std::int64_t grid_step_dbu = 1);

// Compute summary counts for a StreamLibrary.
StreamStats compute_stream_stats(const StreamLibrary& library);

// Convert an Item 1076 AnalogIcLayout + Item 1073 PdkRegistry into a canonical StreamLibrary.
LayoutToStreamResult layout_to_stream_library(const kr::analog_ic_layout::AnalogIcLayout& layout,
                                              const kr::pdk::PdkRegistry& registry,
                                              const StreamExportOptions& options = {});

// Native deterministic GDSII binary writer & independent reader.
StreamWriteResult write_gdsii_bytes(const StreamLibrary& library, std::int64_t grid_step_dbu = 1);
StreamReadResult read_gdsii_bytes(std::string_view bytes);

// Native deterministic OASIS (SEMI P39) binary writer & independent reader.
StreamWriteResult write_oasis_bytes(const StreamLibrary& library,
                                    std::int64_t grid_step_dbu = 1,
                                    bool use_crc32 = true);
StreamReadResult read_oasis_bytes(std::string_view bytes);

// Format auto-detection and unified read/write helpers.
std::optional<StreamFormat> detect_stream_format(std::string_view bytes,
                                                 const std::filesystem::path& path_hint = {});

StreamWriteResult write_stream_bytes(const StreamLibrary& library,
                                     StreamFormat format,
                                     std::int64_t grid_step_dbu = 1,
                                     bool oasis_use_crc32 = true);

StreamReadResult read_stream_bytes(std::string_view bytes,
                                   std::optional<StreamFormat> expected_format = std::nullopt);

// Deterministically compare two StreamLibrary objects (units, top cell, cells, shapes, paths,
// text labels, SREF instances, AREF arrays, transforms).
StreamComparison compare_stream_libraries(const StreamLibrary& lhs, const StreamLibrary& rhs);

// Full offline export + independent readback verification + SHA-256 audit record binding.
StreamExportAndVerifyResult export_and_verify_layout_stream(
    const kr::analog_ic_layout::AnalogIcLayout& layout,
    const kr::pdk::PdkRegistry& registry,
    const StreamExportOptions& options = {});

// Local file I/O helpers (never mutate input layouts, schematics, PDKs, or PCBs).
bool write_stream_file(const std::filesystem::path& path,
                       std::string_view bytes,
                       std::string* error_out = nullptr);

StreamReadResult read_stream_file(const std::filesystem::path& path,
                                  std::optional<StreamFormat> expected_format = std::nullopt);

// Cryptographic audit record serialization, parsing, and downstream DRC/LVS/PEX binding.
std::string serialize_audit_record_json(const StreamAuditRecord& record);
AuditParseResult parse_audit_record_json(std::string_view json_text);

DownstreamAuditEnvelope bind_downstream_audit(const StreamAuditRecord& stream_audit,
                                              DownstreamStage stage,
                                              std::string_view checker_tool,
                                              std::string_view checker_version,
                                              std::string_view rule_deck_sha256,
                                              bool passed,
                                              std::string_view summary);

std::string serialize_downstream_audit_json(const DownstreamAuditEnvelope& envelope);
DownstreamAuditParseResult parse_downstream_audit_json(std::string_view json_text);

AuditVerifyResult verify_downstream_audit_binding(
    const DownstreamAuditEnvelope& envelope,
    std::string_view stream_bytes,
    const StreamAuditRecord* expected_stream_audit = nullptr);

AuditVerifyResult verify_stream_audit_binding(const StreamAuditRecord& record,
                                              std::string_view stream_bytes);

// Standalone offline CLI entrypoints (--export-ic-stream and --verify-ic-stream).
StreamExportAndVerifyResult export_stream_job_file(const std::filesystem::path& job_or_layout_path);
AuditVerifyResult verify_stream_path(const std::filesystem::path& stream_or_audit_path);

}  // namespace kr::ic_stream
