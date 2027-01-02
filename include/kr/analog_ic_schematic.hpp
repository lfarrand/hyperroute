// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/pdk_registry.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr::analog_ic {

inline constexpr std::string_view kSchematicSchema = "kr.analog-ic-schematic.v1";
inline constexpr std::uint64_t kMaxSchematicBytes = 16ULL << 20;  // 16 MiB

enum class LengthUnit {
    Nm,
    Um,
    Dbu,
};

enum class DeviceCategory {
    MosfetN,
    MosfetP,
    Resistor,
    Capacitor,
    Inductor,
    Diode,
    BjtNpn,
    BjtPnp,
    Subcircuit,
};

enum class FindingSeverity {
    Error,
    Warning,
};

enum class FindingCode {
    SchemaInvalid,
    PdkUnavailable,
    UnknownDevice,
    MissingModel,
    WrongTerminalOrder,
    FloatingBulk,
    UnconnectedTerminal,
    InvalidDimension,
    InvalidUnit,
    InvalidParameter,
    HierarchyError,
};

const char* length_unit_label(LengthUnit unit);
const char* device_category_label(DeviceCategory category);
const char* finding_severity_label(FindingSeverity severity);
const char* finding_code_name(FindingCode code);

std::optional<LengthUnit> parse_length_unit(std::string_view s);
std::optional<DeviceCategory> parse_device_category(std::string_view s);

// Deterministic stable instance UID derived from cell name and instance ID.
std::string derive_stable_instance_uid(std::string_view cell_name, std::string_view instance_id);

struct SupplyRail {
    std::string name;               // e.g. "VDD", "VSS", "VDDA", "AVSS"
    std::string role = "power";     // "power", "ground", "bias", "substrate"
    double nominal_v = 0.0;
    bool global = true;
};

struct TerminalConnection {
    std::string terminal;  // Canonical PDK pin or cell port name (e.g. "D", "G", "S", "B")
    std::string net;       // Connected net name (empty => unconnected)
};

struct DeviceParameters {
    std::string unit;              // Optional per-device IC unit ("nm", "um", "dbu"); defaults to schematic length_unit.
    std::optional<double> w;       // Literal width in `unit` (if w_expr is empty).
    std::string w_expr;            // Optional hierarchical expression for width (e.g. "2 * ${W_IN}").
    std::optional<double> l;       // Literal length in `unit` (if l_expr is empty).
    std::string l_expr;            // Optional hierarchical expression for length (e.g. "${L_IN}").
    std::optional<int> nf;         // Number of fingers (>= 1).
    std::string nf_expr;           // Optional hierarchical expression for nf.
    std::optional<int> m;          // Multiplicity (>= 1).
    std::string m_expr;            // Optional hierarchical expression for m.
    std::map<std::string, std::string> extra_params;  // Additional SPICE/PDK params (e.g. "r", "c", "ad", "as").
};

struct ResolvedDeviceParameters {
    std::string unit;
    double w_in_unit = 0.0;
    double l_in_unit = 0.0;
    double w_nm = 0.0;
    double l_nm = 0.0;
    bool has_w = false;
    bool has_l = false;
    int nf = 1;
    int m = 1;
    std::map<std::string, std::string> extra_params;
};

struct DeviceInstance {
    std::string instance_id;       // Stable logical name within its cell (e.g. "M_INP", "M1")
    std::string stable_uid;        // Preserved across round-trips; derived deterministically if empty
    std::string device_name;       // Bound PDK device name (e.g. "nmos_1v8", "pmos_1v8")
    std::string model_override;    // Optional explicit SPICE model/subckt name (defaults to device_name)
    std::vector<TerminalConnection> terminals;  // Ordered terminal-to-net bindings
    DeviceParameters params;
    std::optional<double> x_um;    // Optional schematic canvas X coordinate (preserved on round-trip)
    std::optional<double> y_um;    // Optional schematic canvas Y coordinate (preserved on round-trip)
};

struct SubcellInstance {
    std::string instance_id;       // Stable logical name within its cell (e.g. "X_DIFF", "X_MIRROR")
    std::string stable_uid;        // Preserved across round-trips; derived deterministically if empty
    std::string cell_name;         // Target cell name within the same schematic
    std::vector<TerminalConnection> port_connections;  // Ordered port-to-net bindings
    std::map<std::string, std::string> param_overrides;  // Hierarchical parameter overrides for child cell
    std::optional<double> x_um;
    std::optional<double> y_um;
};

struct SchematicCell {
    std::string name;
    std::vector<std::string> ports;  // Ordered external interface ports
    std::map<std::string, std::string> default_params;  // Cell-level default hierarchical parameters
    std::vector<std::string> local_nets;  // Optional explicit local nets
    std::vector<DeviceInstance> devices;
    std::vector<SubcellInstance> subcells;
};

struct AnalogIcSchematic {
    std::string schema = std::string(kSchematicSchema);
    std::string name;
    std::string pdk_id;
    std::string pdk_manifest;      // Optional local relative path to pdk_manifest.json for standalone CLI loading
    std::string model_corner = "tt";
    std::string length_unit = "um";
    std::string top_cell;
    std::map<std::string, std::string> global_params;
    std::vector<SupplyRail> supplies;
    std::vector<SchematicCell> cells;
    std::vector<std::string> sim_directives;  // Simulation-only directives (emitted in SPICE only, never LVS)
};

struct SchematicFinding {
    FindingCode code = FindingCode::SchemaInvalid;
    FindingSeverity severity = FindingSeverity::Error;
    std::string cell;
    std::string instance_path;
    std::string subject;
    std::string message;
};

struct PdkDeviceDescriptor {
    std::string name;
    DeviceCategory category = DeviceCategory::Subcircuit;
    std::vector<std::string> terminals;  // Canonical PDK pin order
    std::optional<std::size_t> bulk_terminal_index;
    double grid_snap_nm = 0.0;
    double min_w_nm = 0.0;
    double max_w_nm = 0.0;
    double min_l_nm = 0.0;
    double max_l_nm = 0.0;
    bool requires_dimensions = false;
    bool requires_model = true;
};

struct CheckOptions {
    bool require_simulation_stage = true;
    bool require_lvs_stage = false;
    bool require_models_for_passives = false;
    // Upper sanity bound for IC device width/length in nanometres (0 disables upper cap).
    double default_max_dimension_nm = 10000000.0;  // 10 mm
};

struct FlattenedDevice {
    std::string hierarchical_path;  // e.g. "/X_DIFF/M_INP"
    std::string stable_uid_path;    // e.g. "<uid_X_DIFF>/<uid_M_INP>"
    std::string cell_name;
    std::string instance_id;
    std::string device_name;
    std::string model_name;
    DeviceCategory category = DeviceCategory::Subcircuit;
    std::vector<TerminalConnection> terminals;  // Canonical order with resolved net names
    ResolvedDeviceParameters params;
};

struct ConnectivityGraph {
    std::string revision_sha256;
    std::string top_cell;
    std::vector<std::string> top_ports;
    std::vector<SupplyRail> supplies;
    std::vector<FlattenedDevice> devices;  // Sorted deterministically by hierarchical_path
    // net_name -> sorted vector of (hierarchical_path, terminal_name)
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> net_pins;
};

struct SchematicCheckResult {
    bool valid = false;
    bool redacted = false;
    std::string revision_sha256;
    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    std::string model_corner;
    std::size_t cell_count = 0;
    std::size_t flattened_device_count = 0;
    std::size_t net_count = 0;
    std::vector<SchematicFinding> findings;

    bool has_finding(FindingCode code) const;
    std::string json() const;
};

struct ParseResult {
    bool ok = false;
    AnalogIcSchematic schematic;
    std::string revision_sha256;
    std::vector<SchematicFinding> findings;
};

struct NetlistExportOptions {
    CheckOptions check;
    bool allow_export_with_errors = false;
    bool include_lib_directive = true;
    bool emit_global_supplies = true;
    bool flatten_spice = false;
    bool flatten_lvs = false;
};

struct DualNetlistExport {
    bool ok = false;
    bool redacted = false;
    std::string revision_sha256;
    std::string pdk_id;
    std::string pdk_fingerprint_sha256;
    std::string model_corner;
    std::string spice_netlist;
    std::string spice_sha256;
    std::string lvs_netlist;
    std::string lvs_sha256;
    SchematicCheckResult check;
    ConnectivityGraph connectivity;

    std::string json() const;
};

struct ReferenceComparison {
    bool equivalent = false;
    std::vector<std::string> differences;

    std::string json() const;
};

// Serialize an analog IC schematic to canonical deterministic RFC-8259 JSON (kr.analog-ic-schematic.v1).
// Populates deterministic stable_uid values for any instance whose stable_uid is empty.
std::string serialize_schematic_json(const AnalogIcSchematic& schematic);

// Compute the canonical single-revision SHA-256 digest of a schematic.
std::string compute_revision_sha256(const AnalogIcSchematic& schematic);

// Strictly parse a kr.analog-ic-schematic.v1 JSON document (offline, zero network calls).
ParseResult parse_schematic_json(std::string_view json_text);

// Read and parse a local schematic JSON file offline.
ParseResult read_schematic_file(const std::filesystem::path& path);

// Build the offline PDK device catalog from a registered PDK entry.
std::map<std::string, PdkDeviceDescriptor> load_pdk_device_catalog(
    const kr::pdk::RegisteredPdk& pdk,
    std::vector<SchematicFinding>* out_findings = nullptr);

// Run pre-simulation ERC and PDK checks on the schematic against a registered PDK.
SchematicCheckResult check_analog_ic_schematic(const AnalogIcSchematic& schematic,
                                               const kr::pdk::PdkRegistry& registry,
                                               const CheckOptions& options = {});

// Export both simulator (SPICE/ngspice) and layout-comparison (LVS) netlists deterministically
// from one single revision of the schematic, gated by pre-simulation ERC/PDK checks.
DualNetlistExport export_dual_netlists(const AnalogIcSchematic& schematic,
                                       const kr::pdk::PdkRegistry& registry,
                                       const NetlistExportOptions& options = {});

// Compare two flattened connectivity & parameter graphs (e.g., against an independent reference).
ReferenceComparison compare_connectivity_and_params(const ConnectivityGraph& candidate,
                                                    const ConnectivityGraph& reference,
                                                    double param_rel_tol = 1e-9);

// Standalone offline check & dual-export from a local schematic JSON file whose pdk_manifest
// points to a local PDK manifest (used by CLI --check-analog-schematic).
DualNetlistExport check_and_export_schematic_file(const std::filesystem::path& schematic_path,
                                                  const NetlistExportOptions& options = {});

}  // namespace kr::analog_ic
