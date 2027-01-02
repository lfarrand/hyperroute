// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Stage-boundary checkpoints and verified resume for native routing plans (plan item 369).

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"

namespace kr {

inline constexpr int kNativePlanCheckpointSchemaVersion = 1;
inline constexpr std::string_view kNativePlanCheckpointKind = "hyperroute_native_plan_checkpoint";

// Default checkpoint state JSON path adjacent to the native board output.
std::filesystem::path default_native_checkpoint_path(const std::filesystem::path& pcb_out_path);

// Cryptographic SHA-256 digests and presence flags of all inputs to a native plan job.
struct NativeCheckpointInputs {
    std::string dsn_sha256;
    std::string pcb_in_sha256;
    bool kicad_pro_present = false;
    std::string kicad_pro_sha256;
    bool kicad_dru_present = false;
    std::string kicad_dru_sha256;
    bool plan_file_present = false;
    std::string plan_json_sha256;
    std::string plan_canonical_sha256;
    std::map<std::string, std::string> companion_files;  // role -> SHA-256

    bool operator==(const NativeCheckpointInputs&) const = default;
};

// Extra CLI-level options outside RouterOptions that affect native plan execution.
struct NativeCheckpointOptionContext {
    bool native_plan = false;
    bool autoroute = false;
    bool use_route_via_reduction = false;
    bool pour_layer_cost = false;
    bool normalize_existing = false;
    bool stop_on_ignored_rule = false;
    bool clamp_net_class_min = false;
    bool add_teardrops = false;
    bool diff_staggered_crossover = false;
    bool diff_escape_guard = false;
    bool repair_hygiene = false;
    std::string fab_profile;
    std::vector<RuleFloor> rule_floors;
    std::vector<std::string> via_spans;
    std::vector<std::string> guide_layers;
};

// Subset of RouterOptions that plan stages can mutate across stage boundaries.
struct NativeCheckpointOptionsState {
    bool escape_planner = true;
    bool escape_lanes = false;
    bool cleanup = true;
    bool drop_dangling = false;
    bool wide_batch = true;
    bool parallel_astar = false;
    bool global_route = false;
    int portfolio = 1;
    int max_iterations = 20;
    int incremental = -1;
    bool auto_planes = false;
    bool power_stage_pours = false;
    bool allow_split_planes = true;
    double plane_share_um = 0.0;
    double stitch_spacing_mm = 0.0;
    std::vector<std::string> plane_specs;
    std::vector<std::string> plane_solid_nets;
    std::vector<std::string> only_nets;
    std::vector<std::string> only_parts;
    std::vector<std::string> reroute_nets;
    std::vector<std::string> skip_nets;
    std::vector<std::string> net_current_nets;
};

// Complete stage-boundary state persisted to and restored from a native plan checkpoint.
struct NativeCheckpointRunnerState {
    int next_stage_index = 0;
    int total_stages = 0;
    std::string plan_name;
    bool has_routed = false;
    bool via_pass = false;
    std::set<std::string> protected_nets;
    std::set<std::string> selected_nets;
    bool any_rolled_back = false;
    bool any_escalated = false;
    bool any_stopped_early = false;
    bool any_verify_failed = false;
    bool any_stage_failed_unrecovered = false;
    bool aborted_early = false;
    bool halted_fast = false;
    double required_min_routed_ratio = 1.0;
    long long total_expansions = 0;
    long long total_searches = 0;
    int stages_executed = 0;
    int stages_skipped = 0;
    int stages_rolled_back = 0;
    std::vector<StageExecutionReport> stages;
    NativeCheckpointOptionsState active_options_state;
    RouteResult result;
    std::string native_pcb_text;
};

// Borrowed configuration passed into RoutingPlanRunnerOptions for checkpoint write and resume.
struct NativePlanCheckpointConfig {
    bool write_checkpoints = false;
    std::filesystem::path pcb_out_path;
    std::filesystem::path state_json_path;
    NativeCheckpointInputs inputs;
    std::string canonical_options_json;
    std::string options_sha256;
    // Renders the native board bytes at a stage boundary when `native == nullptr`.
    std::function<std::string(const Board&, const RouteResult&, const std::string&)> render_pcb;
    const NativeCheckpointRunnerState* resume_state = nullptr;
    std::function<void(int completed_stage_index)> on_stage_checkpointed;
    mutable int checkpoints_written = 0;
};

// Build a canonical deterministic JSON object of all routing and plan options that affect output.
std::string build_native_checkpoint_options_json(const RouterOptions& opt,
                                                 const NativeCheckpointOptionContext& ctx);

// Canonical plan JSON for checkpoint hashing (normalizes thread count hints in generated
// route stages and default FabTier::None so --threads may differ on --resume).
std::string canonical_checkpoint_plan_json(const RoutingPlan& plan);

// Capture or apply the stage-mutable RouterOptions subset.
NativeCheckpointOptionsState capture_checkpoint_options_state(const RouterOptions& opt);
void apply_checkpoint_options_state(const NativeCheckpointOptionsState& state, RouterOptions& opt);

// Serialize a complete versioned JSON checkpoint state document.
std::string serialize_native_checkpoint_json(const NativeCheckpointInputs& inputs,
                                             const std::string& canonical_options_json,
                                             const std::string& options_sha256,
                                             const std::string& checkpoint_pcb_file,
                                             const std::string& checkpoint_pcb_sha256,
                                             const NativeCheckpointRunnerState& state);

// Atomically write the updated native .kicad_pcb file and then the versioned JSON checkpoint state.
bool write_native_plan_checkpoint(const NativePlanCheckpointConfig& cfg,
                                  const NativeCheckpointRunnerState& state,
                                  std::string& error);

// Atomically update checkpoint_pcb_sha256 in a written checkpoint JSON file after deterministic
// post-route board edits (for example, --add-teardrops or --repair-hygiene).
bool update_native_checkpoint_pcb_sha256(const std::filesystem::path& state_json_path,
                                         const std::string& pcb_bytes,
                                         std::string& error);

// Read, strictly validate, and verify a checkpoint JSON file and its companion .kicad_pcb board.
// Refuses with an explicit diagnostic if any file, hash, option, schema field, or board state disagrees.
bool load_and_verify_native_checkpoint(const std::filesystem::path& checkpoint_json_path,
                                       const Board& board,
                                       const RoutingPlan& plan,
                                       const NativeCheckpointInputs& current_inputs,
                                       const std::string& current_options_json,
                                       NativeCheckpointRunnerState& out_state,
                                       std::string& out_error);

}  // namespace kr
