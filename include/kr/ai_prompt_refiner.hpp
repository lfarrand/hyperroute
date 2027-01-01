// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace kr::ai_refiner {

using RevisionId = std::size_t;

enum class Supply { Input, Ldo, Buck };
struct PowerRail {
    Supply supply;
    int voltage_mv;
    int max_current_ma;
    int cost_cents;
    bool operator==(const PowerRail&) const = default;
};

enum class BlockKind { Mcu, Sensor, UsbC, Can, Wireless, Antenna, Other };
// Area, cost and current are totals for the entire block.
struct FunctionalBlock {
    BlockKind kind;
    double area_mm2;
    int cost_cents;
    std::string rail;  // Empty for a passive block without a supply requirement.
    int voltage_mv = 0;
    int current_ma = 0;
    double minimum_keepout_mm = 0;
    double keepout_mm = 0;
    int part_count = 1;
    bool operator==(const FunctionalBlock&) const = default;
};

// IDs and profile names are printable ASCII. Rails and blocks share an ID space.
// Each regulator counts as one part. Input rails are supplied by external hardware.
struct BoardDesignState {
    double width_mm = 60;
    double height_mm = 40;
    int layer_count = 2;
    std::string fab_profile = "standard";
    std::string passive_package_floor = "0402";
    int minimum_headroom_pct = 20;  // Unused fraction of each rail's rating.
    int routing_margin_pct = 20;    // Extra area relative to block footprints.
    std::map<std::string, PowerRail> rails;
    std::map<std::string, FunctionalBlock> blocks;
    bool rf_advisory_banner_required = false;
    bool operator==(const BoardDesignState&) const = default;
};

struct SwapRegulator {
    std::string id;
    PowerRail replacement;
};
struct AddFunctionalBlock {
    std::string id;
    FunctionalBlock block;
};
struct RemoveFunctionalBlock {
    std::string id;  // Also accepts the ID of an unused regulator.
};
struct ResizeOutline {
    double width_mm, height_mm;
};
struct ChangeLayerCount {
    int layers;
};
struct SetKeepoutMargin {
    std::string id;
    double margin_mm;
};
struct SetPassivePackageFloor {
    std::string package;
};
struct SetFabProfile {
    std::string profile;
};
using RefinementOp = std::variant<SwapRegulator, AddFunctionalBlock, RemoveFunctionalBlock,
                                  ResizeOutline, ChangeLayerCount, SetKeepoutMargin,
                                  SetPassivePackageFloor, SetFabProfile>;
using Patch = std::vector<RefinementOp>;
using OfflineParser = std::function<Patch(std::string_view, const BoardDesignState&)>;
Patch parse_prompt(std::string_view prompt, const BoardDesignState& state);

enum class VerificationStatus { Stale, Passed, Failed };
struct VerificationProof {
    RevisionId revision;
    std::string state_digest;
    int erc_errors;
    int drc_errors;
    bool spice_passed;
    bool rf_safety_banner_ack;
    bool operator==(const VerificationProof&) const = default;
};

struct DesignMetrics {
    std::int64_t bom_cost_cents = 0;
    std::int64_t part_count = 0;
    double board_area_mm2 = 0;
    double power_headroom_pct = 100;
};

// Callbacks are synchronous and offline. Nested edits are rejected.
// The verifier receives a candidate without proof and must echo both its ID and its design digest.
struct Revision {
    RevisionId id;
    std::optional<RevisionId> parent;
    BoardDesignState state;
    DesignMetrics metrics;
    std::string state_digest;
    std::optional<VerificationProof> proof;
    VerificationStatus status() const;
};
using OfflineVerifier = std::function<VerificationProof(const Revision&)>;

struct RevisionDelta {
    double bom_cost_delta_usd;
    std::int64_t part_count_delta;
    double board_area_delta_mm2;
    double power_headroom_delta_pct;  // Percentage points on the least spare rail.
    std::vector<std::string> added_blocks, removed_blocks, modified_blocks;
    VerificationStatus verification_status_before, verification_status_after;
    std::optional<VerificationProof> proof_before, proof_after;
};

// Invalid edits throw std::invalid_argument with a correction. Unknown revision
// IDs throw std::out_of_range. Neither failures nor callback exceptions publish
// any part of a turn. References to published revisions survive later appends.
class RefinementEngine {
public:
    explicit RefinementEngine(BoardDesignState initial, const OfflineVerifier& verify = {});
    const Revision& current() const { return revisions_[active_]; }
    const Revision& revision(RevisionId id) const { return revisions_.at(id); }
    std::size_t size() const { return revisions_.size(); }

    const Revision& apply(const Patch& patch, const OfflineVerifier& verify = {});
    const Revision& refine(std::string_view prompt, const OfflineVerifier& verify = {},
                           const OfflineParser& parse = parse_prompt);
    const Revision& revert_to(RevisionId id);
    // A branch or a recheck appends an identical design with a new proof identity.
    const Revision& branch_from(RevisionId id, const OfflineVerifier& verify = {});
    const Revision& reverify(const OfflineVerifier& verify);
    RevisionDelta compare(RevisionId before, RevisionId after) const;
    std::string to_json() const;
    std::string to_html() const;

private:
    const Revision& publish(BoardDesignState state, std::optional<RevisionId> parent,
                            const OfflineVerifier& verify);
    std::deque<Revision> revisions_;
    RevisionId active_ = 0;
    bool in_callback_ = false;
};

// Editable projection of the five host artifacts. Map keys are stable,
// case-sensitive IDs. The host keeps source text and binds Code Mode
// parameters and model IDs to its scripts and local simulation library.
// A buck swap uses the replacement part ID as the local model lookup key.
// A zero budget means no cost ceiling.
struct CoDesignState {
    std::map<std::string, std::string> components, nets, bom_parts, spice_models, connector_edges;
    std::map<std::string, double> clearance_mm, enclosure_parameters;
    int max_cost_cents = 0;
    // Absolute JSON Pointers to leaves or subtrees. /components/<ref> and
    // /nets/<net> protect that identity across artifacts. Escape ~ and /.
    std::set<std::string> user_locked, manually_edited;
    std::string to_json() const;
};

using CoDesignValue = std::variant<std::string, double, int>;
struct CoDesignReplace {
    std::string path;
    CoDesignValue before, after;
};

struct CoDesignTurn {
    RevisionId base_revision = 0;
    std::string prompt, base_digest, candidate_digest;
    std::vector<CoDesignReplace> operations;
    std::vector<std::string> conflicts;  // Protected operation paths.
    std::string to_json() const;
    std::string diff_digest() const;
};

// The studio keeps file revisions. Use the same parser and leaf protections.
CoDesignTurn preview_codesign(CoDesignState state, std::string_view prompt, RevisionId revision);

struct DiffConfirmation {
    bool allow_override_manual = false;
    std::string diff_digest = {};
};

enum class TurnResult { Applied, NoChange, ManualConflict, StaleDiff, VerificationFailed };
// Echo revision and digest. Zero ERC and DRC errors and passing SPICE
// checks are required before the candidate can become current.
using CoDesignVerifier = std::function<VerificationProof(const CoDesignState&, RevisionId,
                                                         const std::string& digest)>;

class CoDesignEngine {
public:
    explicit CoDesignEngine(CoDesignState initial);
    const CoDesignState& current() const { return current_; }
    // Record an editor-originated replacement of an existing leaf. Manual
    // changes survive conversational undo and invalidate outstanding previews.
    void record_manual(std::string path, CoDesignValue value);
    CoDesignTurn preview(std::string_view prompt) const;
    TurnResult apply(const CoDesignTurn& turn, const CoDesignVerifier& verify,
                     const DiffConfirmation& confirmation = {});
    bool undo();

private:
    struct Entry {
        std::vector<CoDesignReplace> changes;
        std::string diff_digest;
    };
    CoDesignState current_;
    std::vector<Entry> history_;
    bool in_callback_ = false;
};

}  // namespace kr::ai_refiner
