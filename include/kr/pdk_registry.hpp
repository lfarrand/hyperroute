// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::pdk {

inline constexpr std::string_view kManifestSchema = "kr.pdk.v1";
inline constexpr std::uint64_t kMaxManifestBytes = 4ULL << 20;  // 4 MiB
inline constexpr std::uint64_t kMaxAssetBytes = 64ULL << 20;    // 64 MiB

enum class PermittedUse {
    Redistributable,
    InternalEvaluation,
    NdaRestricted,
    TapeoutLicensed,
};

enum class ConfidentialityLevel {
    Public,
    Confidential,
    RestrictedFoundry,
};

enum class AssetKind {
    DeviceLibrary,
    SymbolLibrary,
    PcellScript,
    ModelCard,
    LayerMap,
    TechFile,
    DrcDeck,
    LvsDeck,
    PexDeck,
    TapeoutTemplate,
    Documentation,
};

enum class RuleDeckKind {
    Drc,
    Lvs,
    Pex,
    Antenna,
    Density,
};

enum class DesignStage {
    Schematic,
    Simulation,
    Layout,
    Drc,
    Lvs,
    Pex,
    Tapeout,
};

enum class AssetCheckStatus {
    Verified,
    Missing,
    ChecksumMismatch,
    FileSizeMismatch,
    InvalidPath,
    SchemaInvalid,
    ReadError,
};

enum class FindingSeverity {
    Error,
    Warning,
};

enum class FindingCode {
    SchemaInvalid,
    RemotePathRejected,
    PathTraversalRejected,
    MissingAsset,
    ChecksumMismatch,
    FileSizeMismatch,
    BrokenAssetReference,
    IncompatibleUnits,
    IncompatibleGrid,
    RevisionMismatch,
    MetalStackMismatch,
    IdentityMismatch,
    UnauthorizedTool,
    UnsupportedToolVersion,
    DuplicateIdentifier,
    PolicyRestriction,
};

const char* permitted_use_label(PermittedUse use);
const char* confidentiality_label(ConfidentialityLevel level);
const char* asset_kind_label(AssetKind kind);
const char* rule_deck_kind_label(RuleDeckKind kind);
const char* design_stage_label(DesignStage stage);
const char* asset_status_label(AssetCheckStatus status);
const char* finding_severity_label(FindingSeverity severity);
const char* finding_code_label(FindingCode code);

std::optional<PermittedUse> parse_permitted_use(std::string_view s);
std::optional<ConfidentialityLevel> parse_confidentiality(std::string_view s);
std::optional<AssetKind> parse_asset_kind(std::string_view s);
std::optional<RuleDeckKind> parse_rule_deck_kind(std::string_view s);
std::optional<DesignStage> parse_design_stage(std::string_view s);

// Compares dotted numeric semantic versions (e.g., "1.2.3", "43.2", "1.5.0-rc1").
// Returns -1 if lhs < rhs, 0 if equal, +1 if lhs > rhs, or std::nullopt on invalid input.
std::optional<int> compare_tool_versions(std::string_view lhs, std::string_view rhs);

struct PdkIdentity {
    std::string schema_version;
    std::string pdk_id;
    std::string foundry;
    std::string process;
    std::string revision;
    std::string metal_stack;
};

struct GridSpec {
    std::string length_unit;        // Canonical IC unit: "nm", "um", or "dbu".
    double manufacturing_grid = 0;  // Positive value in length_unit.
    std::int64_t dbu_per_um = 0;    // Database units per micrometre (e.g. 1000 => 1 nm/DBU).
    double manufacturing_grid_nm = 0.0;
};

struct PdkAsset {
    std::string id;
    AssetKind kind = AssetKind::Documentation;
    std::string relative_path;
    std::string sha256;  // 64 lowercase ASCII hex digits.
    std::uint64_t expected_bytes = 0;
    std::string revision;
    std::string metal_stack;
    std::string unit;
    ConfidentialityLevel confidentiality = ConfidentialityLevel::Public;
    bool required = true;
};

struct DeviceLibrarySpec {
    std::string name;
    std::string asset_id;
    std::string revision;
    std::vector<std::string> devices;
};

struct SymbolMapEntry {
    std::string device;
    std::string symbol_name;
    std::string asset_id;
    std::vector<std::string> pins;
};

struct PcellSpec {
    std::string name;
    std::string device;
    std::string asset_id;
    std::vector<std::string> parameters;
    double grid_snap_nm = 0.0;
};

struct ModelCornerSpec {
    std::string name;
    std::string section;
    std::string asset_id;
    std::string simulator;
    double temp_c = 27.0;
    double vdd_v = 0.0;
};

struct LayerPurposeSpec {
    std::string name;
    std::string purpose;
    int gds_layer = -1;
    int gds_datatype = -1;
    std::optional<int> metal_level;
    std::optional<double> min_width_nm;
    std::optional<double> min_spacing_nm;
};

struct RuleDeckSpec {
    std::string name;
    RuleDeckKind kind = RuleDeckKind::Drc;
    std::string asset_id;
    std::string revision;
    std::string metal_stack;
    std::string tool;
    std::string unit;
};

struct ToolVersionConstraint {
    std::string tool;
    std::string min_version;
    std::string max_version;
    std::vector<std::string> allowed_versions;
    std::vector<DesignStage> stages;
    bool authorized = true;
};

struct PdkManifest {
    PdkIdentity identity;
    PermittedUse permitted_use = PermittedUse::NdaRestricted;
    ConfidentialityLevel confidentiality = ConfidentialityLevel::RestrictedFoundry;
    bool local_only = true;
    std::string license_id;
    std::string notice;
    std::map<std::string, std::string> restricted_metadata;
    GridSpec grid;
    std::vector<PdkAsset> assets;
    std::vector<DeviceLibrarySpec> device_libraries;
    std::vector<SymbolMapEntry> symbols;
    std::vector<PcellSpec> pcells;
    std::vector<ModelCornerSpec> model_corners;
    std::vector<LayerPurposeSpec> layer_purposes;
    std::vector<RuleDeckSpec> rule_decks;
    std::vector<ToolVersionConstraint> supported_tools;

    bool is_restricted() const {
        return permitted_use != PermittedUse::Redistributable ||
               confidentiality != ConfidentialityLevel::Public;
    }

    bool is_asset_restricted(const PdkAsset& asset) const {
        return is_restricted() || asset.confidentiality != ConfidentialityLevel::Public;
    }
};

struct ValidationOptions {
    std::optional<std::string> expected_foundry;
    std::optional<std::string> expected_process;
    std::optional<std::string> expected_revision;
    std::optional<std::string> expected_metal_stack;
    std::optional<std::string> expected_length_unit;
    std::optional<std::int64_t> expected_dbu_per_um;
    // Active local tools to authorize against the PDK's supported_tools (tool -> version).
    std::map<std::string, std::string> active_tools;
    // When true, a stage is unavailable unless at least one authorized active tool covers it.
    bool require_active_tools_for_stages = false;
    // Keep licensed assets strictly local inside the PDK root directory.
    bool allow_symlinks = false;
    bool enforce_local_only = true;
};

struct AssetCheckResult {
    std::string asset_id;
    std::string redacted_handle;
    AssetKind kind = AssetKind::Documentation;
    std::string relative_path;
    ConfidentialityLevel confidentiality = ConfidentialityLevel::Public;
    bool restricted = false;
    bool required = true;
    AssetCheckStatus status = AssetCheckStatus::Missing;
    std::string expected_sha256;
    std::string actual_sha256;
    std::uint64_t expected_bytes = 0;
    std::uint64_t actual_bytes = 0;
};

struct PdkFinding {
    FindingCode code = FindingCode::SchemaInvalid;
    FindingSeverity severity = FindingSeverity::Error;
    std::optional<DesignStage> stage;
    // Always redacted when referring to restricted kits or assets.
    std::string subject;
    std::string message;
};

struct StageAvailability {
    DesignStage stage = DesignStage::Schematic;
    bool available = false;
    std::vector<std::string> unavailable_reasons;
};

struct PdkValidationResult {
    bool valid = false;
    bool schema_ok = false;
    bool grid_ok = false;
    bool redacted = true;
    bool export_allowed = false;
    std::string manifest_sha256;
    std::string kit_fingerprint_sha256;
    PdkManifest manifest;
    std::vector<AssetCheckResult> asset_results;
    std::vector<StageAvailability> stages;
    std::vector<DesignStage> unavailable_stages;
    std::vector<PdkFinding> findings;

    bool stage_available(DesignStage stage) const;
    bool has_finding(FindingCode code) const;

    // Deterministic schema-1 JSON report. Strictly redacts all restricted/confidential
    // kit or asset metadata, paths, names, notices, and never copies file contents.
    std::string json() const;
};

struct DistributionExportResult {
    bool exported = false;
    std::string refusal_code;
    std::string message;
    std::vector<std::string> copied_relative_paths;
    std::size_t omitted_restricted_assets = 0;
    std::string exported_manifest_sha256;
    PdkValidationResult validation;

    // Strictly redacted JSON summary of the export attempt.
    std::string json() const;
};

struct RegisteredPdk {
    std::filesystem::path manifest_path;
    PdkValidationResult validation;
};

// Validates a local PDK manifest file offline without any network access.
PdkValidationResult validate_pdk_manifest(const std::filesystem::path& manifest_path,
                                          const ValidationOptions& options = {});

// Exports a clean redistributable copy of a verified Public + Redistributable PDK to dest_dir.
// Refuses and writes zero files if the kit is restricted/non-redistributable or invalid.
// On a mixed public kit with optional restricted assets, omits restricted assets and strips
// all references to them so zero restricted data is copied into the distribution.
DistributionExportResult export_pdk_distribution(const std::filesystem::path& manifest_path,
                                                 const std::filesystem::path& dest_dir,
                                                 const ValidationOptions& options = {});

// Local in-memory registry of validated PDKs keyed by pdk_id and (foundry, process, revision, metal_stack).
class PdkRegistry {
public:
    // Validates and registers the PDK if schema_ok and valid. Returns the full validation result.
    // On invalid or colliding-key manifests, the registry is left unchanged.
    PdkValidationResult register_pdk(const std::filesystem::path& manifest_path,
                                     const ValidationOptions& options = {});

    std::optional<RegisteredPdk> find(std::string_view pdk_id) const;
    std::optional<RegisteredPdk> find(std::string_view foundry,
                                      std::string_view process,
                                      std::string_view revision,
                                      std::string_view metal_stack) const;

    bool unregister_pdk(std::string_view pdk_id);
    std::vector<RegisteredPdk> list() const;
    std::size_t size() const { return entries_.size(); }

    // Strictly redacted JSON inventory of all registered local PDKs.
    std::string report_json() const;

private:
    std::map<std::string, RegisteredPdk> entries_;
};

}  // namespace kr::pdk
