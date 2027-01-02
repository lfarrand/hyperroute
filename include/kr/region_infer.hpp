// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Functional-region & net classification (power / digital / analog_rf / mixed / other),
// hierarchical + netlist hypergraph clustering, and deterministic placement weight &
// constraint synthesis (plan item 47, PR 1 of 2; Decision 36).
//
// Conventions:
//  * Self-contained netlist/hierarchy input model (InferPart, InferNet, InferBoard,
//    InferFloorplanHint) with an adapter from native KiCadPcb.
//  * Deterministic and permutation-invariant: identical outputs regardless of input
//    part/net ordering, platform, or standard library (-ffp-contract=off, canonical
//    sorted refdes/net tie-breaking, std::locale::classic() JSON serialization).
//  * Smooth evidence-driven weights ("no cliff"), with explicit evidence trails and
//    RegionForceMode overrides.
//  * Mechanical / non-electrical parts ("other") are explicitly counted in
//    other_parts and assigned digital default weights per Decision 36.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/channel_arrays.hpp"
#include "kr/floorplan_signals.hpp"
#include "kr/gate_loop.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

constexpr int kRegionInferSchemaVersion = 1;

// ---------------------------------------------------------------------------
// Classification enums and canonical string helpers
// ---------------------------------------------------------------------------

enum class RegionNetRole {
    PowerRail,
    GroundRail,
    SwitchingNode,
    ClockOrHighSpeed,
    AnalogOrRf,
    ControlOrEnable,
    DigitalSignal,
};

const char* region_net_role_name(RegionNetRole role);
bool region_net_role_is_global_rail(RegionNetRole role);

enum class RegionKind {
    Power,
    Digital,
    AnalogRf,
    Mixed,
    Other,
};

const char* region_kind_name(RegionKind kind);
std::optional<RegionKind> parse_region_kind(std::string_view text);

enum class RegionSource {
    Floorplan,
    KiCadGroup,
    Sheet,
    NetlistCluster,
};

const char* region_source_name(RegionSource source);

enum class RegionForceMode {
    Auto,
    ForcePower,
    ForceDigital,
    ForceAnalogRf,
};

const char* region_force_mode_name(RegionForceMode mode);

// ---------------------------------------------------------------------------
// Self-contained netlist / hierarchy input model
// ---------------------------------------------------------------------------

struct InferPinIncidence {
    std::string pad_number;
    std::string net_name;
    std::string pin_function;
    std::string pin_type;
};

struct InferPart {
    std::string refdes;
    std::string value;
    std::string footprint_lib_id;
    int pad_count = 0;
    double min_pad_pitch_um = 0.0;
    double body_area_mm2 = 0.0;
    bool is_dnp = false;

    // Native hierarchy metadata (optional).
    std::vector<std::string> kicad_groups;
    std::string sheet_path;
    std::string sheet_name;

    // Optional pin-level net incidence.
    std::vector<InferPinIncidence> pins;

    // Optional electrical/thermal evidence (plan item 44).
    std::optional<double> power_diss_w;
    std::optional<double> max_current_a;
    int non_copper_pads = 0;
    // Native footprints can have several copper shapes per terminal. A simple netlist
    // supplies just the pad count and assumes one shape per terminal.
    std::optional<bool> two_copper_terminals = std::nullopt;
    // Footprint UUID (empty when absent in the input board).
    std::string uuid{};
};

struct InferNet {
    std::string name;
    std::vector<std::size_t> part_indices;
    int pad_count = 0;
    std::string net_class;
    double track_width_um = 0.0;
    double clearance_um = 0.0;

    bool is_diff_pair = false;
    bool is_power_rail = false;
    bool is_ground_rail = false;
    bool is_high_voltage = false;
    bool is_length_matched = false;

    std::optional<double> current_a;
};

struct InferFloorplanBlockHint {
    std::string block_name;
    std::string domain_label;  // e.g. "power", "digital", "analog", "rf", "clock", "other"
    std::vector<std::string> member_refs;
};

struct InferFloorplanPairHint {
    std::string block_a;
    std::string block_b;
    double strength = 1.0;  // min separation mm (keep_away) or weight (adjacency)
    std::string reason;
};

struct InferFloorplanHint {
    std::vector<InferFloorplanBlockHint> blocks;
    std::vector<InferFloorplanPairHint> keep_away;
    std::vector<InferFloorplanPairHint> adjacency;
};

struct InferBoard {
    std::string board_name;
    double default_track_width_um = 200.0;
    double default_clearance_um = 200.0;
    std::vector<InferPart> parts;
    std::vector<InferNet> nets;
    InferFloorplanHint floorplan;
};

struct DecouplingPlan;
struct FloorplanPinRule;

// Add pin distances to the item 328 plan. Do not change the region assignments.
void add_critical_pin_rules(DecouplingPlan& plan, const InferBoard& board,
                            const std::set<std::string>& classes,
                            const std::vector<FloorplanPinRule>& overrides);

// Direct read-only adapter from a parsed native KiCadPcb (extracts footprints,
// pads, nets, differential pairs, native (group ...) memberships, and schematic
// sheet_path / sheet_name metadata without mutating `pcb`).
InferBoard build_infer_board_from_kicad_pcb(const KiCadPcb& pcb,
                                            const KiCadDesignRules* rules = nullptr,
                                            std::string_view board_name = {});

// ---------------------------------------------------------------------------
// Inference options and output report structures
// ---------------------------------------------------------------------------

enum class RegionGap { SwitchingAnalog, LinearAnalog, SwitchingClock, DigitalAnalog };

struct RegionInferOptions {
    RegionForceMode force_mode = RegionForceMode::Auto;

    // Modularity resolution parameter for deterministic Louvain-style clustering.
    double modularity_resolution = 1.0;

    // Maximum deterministic local-move passes per Louvain level.
    int max_louvain_passes = 24;

    // Connected components smaller than this many parts stay a single cohesive region
    // rather than being subdivided into tiny passive fragments.
    std::size_t min_split_component_size = 6;

    // Nets touching more than this many unassigned parts receive heavy fanout
    // discounting during automatic clustering so global buses do not fuse blocks.
    std::size_t high_fanout_threshold = 16;

    // Minimum number of distinct named schematic sub-sheets required to activate
    // Tier 3 (Sheet) grouping before falling back to Tier 4 netlist clustering.
    std::size_t min_named_sheets = 2;

    // Engineering assumptions in mm. Zero removes the soft rule for this pair of domains.
    double switching_to_analog_keep_away_mm = 8.0;
    double linear_power_to_analog_keep_away_mm = 5.0;
    double switching_to_clock_keep_away_mm = 5.0;
    double high_speed_digital_to_analog_keep_away_mm = 5.0;

    // Opt-in partition competition across intent, sheet, nearest_anchor, and louvain (Plan item 115).
    bool compete_partition_sources = false;
    // Opt-in topological half-bridge gate-drive loop recognition (plan item 193).
    bool infer_gate_loops = false;
    GateLoopInferOptions gate_loop_options;
    // Opt-in deterministic repeated-channel slice discovery (plan item 195).
    bool discover_channel_arrays = false;
    ChannelArrayDiscoverOptions channel_array_options;
    // Record explicit choices even when the user specifies the default.
    std::set<RegionGap> explicit_gaps;
};

struct InferNetClassification {
    std::size_t net_index = 0;
    std::string net_name;
    RegionNetRole role = RegionNetRole::DigitalSignal;
    bool is_global_rail = false;
    std::size_t fanout_parts = 0;
    int pad_count = 0;
    std::string evidence;
};

struct RegionEvidence {
    double power_score = 0.0;
    double digital_score = 0.0;
    double analog_rf_score = 0.0;
    double power_ratio = 0.0;
    double digital_ratio = 0.0;
    double analog_rf_ratio = 0.0;
    bool has_evidence = false;
    bool has_switching_node = false;
    bool has_clock_or_high_speed = false;
    bool has_high_voltage = false;
    int power_part_count = 0;
    int digital_part_count = 0;
    int analog_rf_part_count = 0;
    int other_part_count = 0;
    int fine_pitch_part_count = 0;
    double max_current_a = 0.0;
    double total_power_w = 0.0;
    std::vector<std::string> reasons;
};

struct DiscoveredRegion {
    std::string name;
    RegionKind kind = RegionKind::Digital;
    RegionSource source = RegionSource::NetlistCluster;
    std::string domain_label;  // explicit hint or inferred domain tag ("power", "digital", "analog_rf", "clock", "other", ...)
    std::vector<std::size_t> member_indices;
    std::vector<std::string> member_refs;
    int other_part_count = 0;
    RegionEvidence evidence;
};

struct RegionNetWeight {
    std::size_t net_index = 0;
    std::string net_name;
    RegionNetRole role = RegionNetRole::DigitalSignal;
    double weight = 1.0;
    double max_length_hint_mm = 0.0;  // 0 = unconstrained
    bool keep_short_and_tight = false;
    bool is_cross_region = false;
    bool prefer_in_line = false;
    std::string reason;
};

struct RegionDecouplingRule {
    std::string cap_ref;
    std::string target_ic_ref;
    std::string rail_name;
    double attraction_weight = 4.0;
    double max_distance_mm = 5.0;
};

// The strength and the limit of the pull of one capacitor.
struct DecouplingStrength {
    double weight = 4.0;
    double max_distance_mm = 5.0;
};
DecouplingStrength decoupling_strength(bool bulk, bool fine_ic);

// One capacitor between a supply or reference pin and ground (items 328 and 376).
struct DecouplingCapacitorFact {
    std::string ref;
    std::string supply_net;
    std::string ground_net;
    std::optional<double> value_uf;
    bool bulk = false;
    std::string target_ic_ref;  // the IC of its RegionDecouplingRule; empty if it has none
};

// One supply pin of an IC that the decoupling audit also accepts.
struct SupplyPinFact {
    std::string ic_ref;
    std::string pin;
    std::string net;
    bool fine_ic = false;     // fine pitch or many pads: use the short limit
    bool fine_pitch = false;  // the pads need space for their escape
    bool reference = false;   // a bypassed analog reference does not serve a supply rail
};

// The input of the decoupling placement rule. The JSON report does not contain it.
struct DecouplingFacts {
    std::vector<DecouplingCapacitorFact> capacitors;
    std::vector<SupplyPinFact> supply_pins;
    std::vector<std::string> unfitted_parts;  // the references of all parts that are not fitted
};

struct RegionCohesionRule {
    std::string region_name;
    RegionKind kind = RegionKind::Digital;
    double cohesion_weight = 1.0;
    double thermal_weight = 1.0;
    double escape_margin_factor = 1.0;
    double switching_loop_weight = 0.0;
    double creepage_margin_mm = 0.0;
};

struct RegionKeepAwayRule {
    std::string region_a;
    std::string region_b;
    double min_separation_mm = 0.0;
    double penalty_weight = 0.0;
    bool from_floorplan = false;
    std::string reason;
    std::optional<RegionGap> gap;
};

struct RegionAdjacencyRule {
    std::string region_a;
    std::string region_b;
    double weight = 0.0;
    int shared_signal_nets = 0;
    bool from_floorplan = false;
    std::string reason;
};

struct PlacementRuleSet {
    std::vector<RegionNetWeight> net_weights;
    std::vector<RegionDecouplingRule> decoupling_rules;
    std::vector<RegionCohesionRule> region_cohesion;
    std::vector<RegionKeepAwayRule> keep_away;
    std::vector<RegionAdjacencyRule> adjacency;
    // Keep these pairs for measurement only. They must not suppress signal-flow adjacency.
    std::vector<RegionKeepAwayRule> disabled_keep_away;
};

struct BootstrapRelation {
    std::string cap_ref;
    std::string driver_ref;
    std::string supply_net;
    std::string switch_net;
};

// Rank a pin as the power input of a converter: 3 for PVIN, 2 for VIN or IN, 1 for another supply
// name, and 0 for all other pins. KiCad 10 adds the pad number to the function ("VIN_2").
int converter_input_pin_rank(std::string_view pin_function, std::string_view pad_number);

// True if the reference designator, or the footprint of a similar designator, names a capacitor.
bool is_capacitor_part(std::string_view refdes, std::string_view footprint_lib_id);

// What the pins, the inductor and the diode show about the supply net of a switching stage.
enum class ConverterInputEvidence {
    NotKnown,       // the evidence is not sufficient
    StepDownInput,  // the supply net is the input of a step-down stage
    NotAnInput,     // a step-up stage, or a stage without an inductor
};

struct InferredCommutationLoop {
    std::string name;
    // "buck_discrete", "buck_external_diode", "buck_monolithic", "boost_discrete",
    // "boost_external_diode", "boost_monolithic", "inverting", "sepic", "sepic_coupled",
    // "cuk", "cuk_coupled", "coupled_inductor_uncertain", "converter_uncertain", "half_bridge"
    std::string topology;
    std::string switch_net;
    std::string supply_net;
    std::string return_net;
    std::string input_cap_ref;
    std::vector<std::string> candidate_input_cap_refs;
    std::string high_switch_ref;
    std::string low_switch_ref;
    std::string inductor_ref;
    std::string evidence;
    std::string low_switch_evidence;  // why the low switch is a diode, or why a diode is not in the loop
    ConverterInputEvidence input_evidence = ConverterInputEvidence::NotKnown;
    std::string input_evidence_reason;
    std::vector<std::string> input_pads;  // the input pads of this stage, if the converter has other input pads
};

struct PartitionVariantSummary {
    std::string source;
    bool available = false;
    int region_count = 0;
    double domain_purity = 0.0;
    double net_cohesion = 0.0;
    double modularity = 0.0;
    double composite_purity_score = 0.0;
    std::string reason;
};

struct RegionInferReport {
    int schema_version = kRegionInferSchemaVersion;
    std::string board_name;
    RegionForceMode force_mode = RegionForceMode::Auto;
    std::size_t total_parts = 0;
    std::size_t total_nets = 0;
    int other_parts = 0;
    std::vector<InferNetClassification> nets;
    std::vector<DiscoveredRegion> regions;
    PlacementRuleSet placement_rules;
    DecouplingFacts decoupling_facts;
    std::vector<BootstrapRelation> bootstrap;
    std::vector<InferredCommutationLoop> commutation_loops;
    std::string winning_partition_source;
    std::vector<PartitionVariantSummary> partition_competition;
    std::vector<GateLoopSpec> gate_loops;
    std::vector<FloorplanChannelArray> channel_arrays;

    std::optional<FloorplanSignals> input_signals;

    // Lookup helpers (return nullptr if not found).
    const DiscoveredRegion* find_region(std::string_view name) const;
    const DiscoveredRegion* find_region_of_part(std::string_view refdes) const;
    const InferNetClassification* find_net(std::string_view net_name) const;
    const RegionNetWeight* find_net_weight(std::string_view net_name) const;

    // Deterministic, locale-independent JSON serialization.
    std::string to_json() const;
};

// Classify a single net on `board` deterministically.
InferNetClassification classify_infer_net(const InferBoard& board, std::size_t net_idx);

// Run full hierarchical + netlist hypergraph functional-region discovery,
// region-kind inference, and placement weight/constraint synthesis.
RegionInferReport discover_functional_regions(const InferBoard& board,
                                              const RegionInferOptions& options = {});

}  // namespace kr
