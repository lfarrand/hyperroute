// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/analog_ic_schematic.hpp"
#include "kr/pdk_registry.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::analog_ic_layout {

inline constexpr std::string_view kLayoutSchema = "kr.analog-ic-layout.v1";
inline constexpr std::uint64_t kMaxLayoutBytes = 32ULL << 20;  // 32 MiB

enum class Orientation {
    R0,
    R90,
    R180,
    R270,
    MX,
    MXR90,
    MY,
    MYR90,
};

enum class DeviceRole {
    Active,
    Dummy,
};

enum class ContactKind {
    DeviceContact,
    GateContact,
    SubstrateTie,
    WellTie,
    Via,
};

enum class WellTieKind {
    SubstratePsub,
    NwellTap,
};

enum class SymmetryAxis {
    Vertical,
    Horizontal,
};

enum class MatchingPattern {
    AxialSymmetry,
    CommonCentroid1D,
    CommonCentroid2D,
    Interdigitated,
};

enum class FindingSeverity {
    Error,
    Warning,
};

enum class FindingCode {
    SchemaInvalid,
    PdkUnavailable,
    SchematicRevisionDrift,
    UnmatchedInstance,
    OmittedContactVia,
    SymmetryViolation,
    CommonCentroidImbalance,
    OffGridShape,
    InvalidLayerPurpose,
    MissingWellTieOrGuardRing,
    HierarchyError,
    RoutingError,
};

const char* orientation_label(Orientation orientation);
const char* device_role_label(DeviceRole role);
const char* contact_kind_label(ContactKind kind);
const char* well_tie_kind_label(WellTieKind kind);
const char* symmetry_axis_label(SymmetryAxis axis);
const char* matching_pattern_label(MatchingPattern pattern);
const char* finding_severity_label(FindingSeverity severity);
const char* finding_code_name(FindingCode code);

std::optional<Orientation> parse_orientation(std::string_view s);
std::optional<DeviceRole> parse_device_role(std::string_view s);
std::optional<ContactKind> parse_contact_kind(std::string_view s);
std::optional<WellTieKind> parse_well_tie_kind(std::string_view s);
std::optional<SymmetryAxis> parse_symmetry_axis(std::string_view s);
std::optional<MatchingPattern> parse_matching_pattern(std::string_view s);

struct PointDbu {
    std::int64_t x = 0;
    std::int64_t y = 0;

    bool operator==(const PointDbu& o) const = default;
    bool operator<(const PointDbu& o) const {
        return (x != o.x) ? (x < o.x) : (y < o.y);
    }
};

struct RectDbu {
    std::int64_t x1 = 0;
    std::int64_t y1 = 0;
    std::int64_t x2 = 0;
    std::int64_t y2 = 0;

    bool operator==(const RectDbu& o) const = default;

    std::int64_t width() const { return x2 - x1; }
    std::int64_t height() const { return y2 - y1; }
    std::int64_t center_x2() const { return x1 + x2; }
    std::int64_t center_y2() const { return y1 + y2; }
    bool valid() const { return x2 > x1 && y2 > y1; }
    bool contains(PointDbu p) const { return p.x >= x1 && p.x <= x2 && p.y >= y1 && p.y <= y2; }
    bool contains(const RectDbu& inner) const {
        return inner.x1 >= x1 && inner.x2 <= x2 && inner.y1 >= y1 && inner.y2 <= y2;
    }
    bool intersects(const RectDbu& other) const {
        return x1 <= other.x2 && x2 >= other.x1 && y1 <= other.y2 && y2 >= other.y1;
    }
};

struct TransformDbu {
    std::int64_t x_dbu = 0;
    std::int64_t y_dbu = 0;
    Orientation orientation = Orientation::R0;

    bool operator==(const TransformDbu& o) const = default;
};

PointDbu apply_transform(const TransformDbu& tf, PointDbu p);
RectDbu apply_transform(const TransformDbu& tf, const RectDbu& r);
TransformDbu compose_transform(const TransformDbu& parent, const TransformDbu& child);
Orientation mirror_orientation(Orientation o, SymmetryAxis axis);
bool is_on_grid(std::int64_t coord_dbu, std::int64_t grid_step_dbu);
std::int64_t snap_to_grid(std::int64_t coord_dbu, std::int64_t grid_step_dbu);

struct LayerPurposeRef {
    std::string layer;
    std::string purpose = "drawing";

    bool operator==(const LayerPurposeRef& o) const = default;
    bool operator<(const LayerPurposeRef& o) const {
        return (layer != o.layer) ? (layer < o.layer) : (purpose < o.purpose);
    }
    bool empty() const { return layer.empty(); }
};

struct LayoutShape {
    std::string id;
    std::string net;
    LayerPurposeRef layer_purpose;
    RectDbu bbox;
    std::string role;

    bool operator==(const LayoutShape& o) const = default;
};

struct LayoutTerminal {
    std::string name;
    std::string net;
    LayerPurposeRef layer_purpose;
    RectDbu bbox;
    bool is_port = false;

    bool operator==(const LayoutTerminal& o) const = default;
};

struct ContactVia {
    std::string id;
    ContactKind kind = ContactKind::DeviceContact;
    std::string net;
    std::string target_instance_id;
    std::string target_terminal;
    LayerPurposeRef bottom_layer;
    LayerPurposeRef top_layer;
    PointDbu center;
    std::int64_t cut_width_dbu = 0;
    std::int64_t cut_height_dbu = 0;
    int rows = 1;
    int cols = 1;
    std::int64_t pitch_x_dbu = 0;
    std::int64_t pitch_y_dbu = 0;

    bool operator==(const ContactVia& o) const = default;
};

struct RouteSegment {
    std::string id;
    std::string net;
    LayerPurposeRef layer_purpose;
    PointDbu p1;
    PointDbu p2;
    std::int64_t width_dbu = 0;
    bool symmetric_mate = false;

    bool operator==(const RouteSegment& o) const = default;
};

struct PlacedDevice {
    std::string instance_id;
    DeviceRole role = DeviceRole::Active;
    std::string schematic_uid_path;   // Bound to kr::analog_ic::FlattenedDevice::stable_uid_path
    std::string schematic_hier_path;  // Informational schematic path (e.g. "/X_DIFF/M_INP")
    std::string device_name;          // PDK device name (e.g. "nmos_1v8", "pmos_1v8")
    std::string pcell_name;           // Bound PDK PCell name (e.g. "pcell_nmos_1v8")
    std::int64_t w_dbu = 0;
    std::int64_t l_dbu = 0;
    int nf = 1;
    int m_units = 1;
    TransformDbu transform;
    RectDbu local_bbox;
    std::vector<LayoutTerminal> terminals;
    std::vector<LayoutShape> shapes;
    std::string dummy_tie_net;

    bool operator==(const PlacedDevice& o) const = default;
};

struct PlacedSubcell {
    std::string instance_id;
    std::string cell_name;
    TransformDbu transform;
    std::map<std::string, std::string> net_map;

    bool operator==(const PlacedSubcell& o) const = default;
};

struct WellTie {
    std::string id;
    WellTieKind kind = WellTieKind::SubstratePsub;
    std::string net;
    LayerPurposeRef strap_layer;
    RectDbu bbox;
    std::vector<std::string> contact_ids;

    bool operator==(const WellTie& o) const = default;
};

struct GuardRing {
    std::string id;
    WellTieKind kind = WellTieKind::SubstratePsub;
    std::string net;
    LayerPurposeRef ring_layer;
    RectDbu outer_bbox;
    std::int64_t ring_width_dbu = 0;
    std::vector<std::string> enclosed_instances;
    std::vector<std::string> contact_ids;

    bool operator==(const GuardRing& o) const = default;
};

struct MatchingGroup {
    std::string name;
    MatchingPattern pattern = MatchingPattern::CommonCentroid2D;
    SymmetryAxis axis = SymmetryAxis::Vertical;
    std::int64_t axis_coord_dbu = 0;
    std::string array_pattern;  // e.g. "ABBA", "AB|BA", "BAB", "A|B"
    std::vector<std::string> member_schematic_uids;
    std::map<std::string, std::vector<std::string>> member_instances;
    std::vector<std::string> dummy_instances;
    bool require_dummies = true;
    bool require_guard_ring = true;
    std::int64_t max_centroid_error_dbu = 0;

    bool operator==(const MatchingGroup& o) const = default;
};

struct LayoutCell {
    std::string name;
    RectDbu boundary;
    std::vector<LayoutTerminal> ports;
    std::vector<PlacedDevice> devices;
    std::vector<PlacedSubcell> subcells;
    std::vector<WellTie> well_ties;
    std::vector<GuardRing> guard_rings;
    std::vector<ContactVia> contacts_vias;
    std::vector<RouteSegment> routes;
    std::vector<LayoutShape> shapes;
    std::vector<MatchingGroup> matching_groups;

    bool operator==(const LayoutCell& o) const = default;
};

struct RevisionRecord {
    std::uint64_t layout_revision = 1;
    std::string schematic_revision_sha256;
    std::string parent_layout_sha256;
    std::string change_summary;

    bool operator==(const RevisionRecord& o) const = default;
};

struct AnalogIcLayout {
    std::string schema = std::string(kLayoutSchema);
    std::string name;
    std::string pdk_id;
    std::string pdk_manifest;    // Optional local relative path to pdk_manifest.json for CLI loading
    std::string schematic_path;  // Optional local relative path to read-only schematic JSON for CLI loading
    std::string schematic_name;
    std::string schematic_revision_sha256;
    std::int64_t dbu_per_um = 1000;
    std::int64_t grid_step_dbu = 5;
    std::string top_cell;
    std::vector<LayoutCell> cells;
    std::vector<RevisionRecord> revision_history;

    bool operator==(const AnalogIcLayout& o) const = default;
};

struct LayoutFinding {
    FindingCode code = FindingCode::SchemaInvalid;
    FindingSeverity severity = FindingSeverity::Error;
    std::string cell;
    std::string instance_path;
    std::string subject;
    std::string message;
};

struct LayoutCheckOptions {
    bool require_layout_stage = true;
    bool require_schematic_revision_match = true;
    bool require_well_ties = true;
    bool require_guard_rings_for_matching = true;
    bool require_contacts_and_vias = true;
    bool check_min_width = true;
};

struct LayoutCheckResult {
    bool valid = false;
    bool redacted = false;
    std::string layout_sha256;
    std::string schematic_revision_sha256;
    std::string expected_schematic_revision_sha256;
    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    std::size_t cell_count = 0;
    std::size_t active_device_count = 0;
    std::size_t dummy_device_count = 0;
    std::size_t contact_via_count = 0;
    std::size_t route_segment_count = 0;
    std::size_t matching_group_count = 0;
    std::vector<LayoutFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct LayoutParseResult {
    bool ok = false;
    AnalogIcLayout layout;
    std::string layout_sha256;
    std::vector<LayoutFinding> findings;
};

struct LayoutComparison {
    bool equivalent = false;
    std::string lhs_sha256;
    std::string rhs_sha256;
    std::vector<std::string> differences;

    std::string json() const;
};

struct MatchingConstraintSpec {
    std::string name;
    MatchingPattern pattern = MatchingPattern::CommonCentroid2D;
    SymmetryAxis axis = SymmetryAxis::Vertical;
    // Accepts either flattened schematic hierarchical paths (e.g. "/X_DIFF/M_INP")
    // or stable_uid_paths from kr::analog_ic::FlattenedDevice.
    std::vector<std::string> schematic_targets;
    int rows = 2;
    int cols = 2;
    bool add_dummies = true;
    bool add_guard_ring = true;
    std::string guard_ring_net;
};

struct PlaceAndRouteOptions {
    std::string layout_name;
    std::string top_cell_override;
    bool create_subcell_hierarchy = true;
    bool add_well_ties = true;
    bool add_guard_rings = true;
    bool route_nets = true;
    std::int64_t unit_spacing_dbu = 1000;
    std::int64_t row_spacing_dbu = 2000;
    std::vector<MatchingConstraintSpec> matching_constraints;
    std::string change_summary = "Initial analog IC cell placement and routing";
};

struct PlaceAndRouteResult {
    bool ok = false;
    AnalogIcLayout layout;
    std::string layout_sha256;
    LayoutCheckResult check;
};

// Serialize an analog IC layout to canonical deterministic RFC-8259 JSON (kr.analog-ic-layout.v1).
std::string serialize_layout_json(const AnalogIcLayout& layout);

// Compute the canonical SHA-256 digest of a serialized analog IC layout.
std::string compute_layout_sha256(const AnalogIcLayout& layout);

// Strictly parse a kr.analog-ic-layout.v1 JSON document (offline, zero network calls).
LayoutParseResult parse_layout_json(std::string_view json_text);

// Read and parse a local layout JSON file offline (read-only).
LayoutParseResult read_layout_file(const std::filesystem::path& path);

// Write a canonical kr.analog-ic-layout.v1 JSON file to disk (does not touch schematic or PCB files).
bool write_layout_file(const std::filesystem::path& path,
                       const AnalogIcLayout& layout,
                       std::string* error_out = nullptr);

// Append a revision history entry tracking layout updates relative to a prior layout revision.
AnalogIcLayout record_layout_revision(const AnalogIcLayout& previous_layout,
                                      AnalogIcLayout updated_layout,
                                      std::string_view change_summary);

// Deterministically place and route custom analog IC cells bound to an Item 1074 schematic and Item 1073 PDK.
// Never mutates input schematic, PDK, or PCB files.
PlaceAndRouteResult place_and_route_analog_cell(const kr::analog_ic::AnalogIcSchematic& schematic,
                                                const kr::pdk::PdkRegistry& registry,
                                                const PlaceAndRouteOptions& options = {});

// Verify layout against its bound Item 1074 schematic and Item 1073 PDK:
// checks revision binding, schematic<->layout instance matching, on-grid alignment, PDK layer purposes,
// contacts/vias, axial symmetry, common-centroid balance, well ties, guard rings, hierarchy, and routes.
LayoutCheckResult check_analog_ic_layout(const AnalogIcLayout& layout,
                                         const kr::analog_ic::AnalogIcSchematic& schematic,
                                         const kr::pdk::PdkRegistry& registry,
                                         const LayoutCheckOptions& options = {});

// Deterministically compare shapes, transforms, terminals, contacts/vias, routes, and hierarchy.
LayoutComparison compare_layouts(const AnalogIcLayout& lhs, const AnalogIcLayout& rhs);

// Standalone offline check from a local layout JSON file whose pdk_manifest and schematic_path
// point to local read-only files (used by CLI --check-analog-layout).
LayoutCheckResult check_layout_file(const std::filesystem::path& layout_path,
                                    const LayoutCheckOptions& options = {});

}  // namespace kr::analog_ic_layout
