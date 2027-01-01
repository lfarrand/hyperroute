// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::pareto {

enum class Goal { OptimizePowerAndEmc, CloseRemainingOpens, ReduceThermalHotspots, BalancedPareto };
enum class Action { AlignIC, PullDecoupler, StitchGround, WidenPower, RouteOpen };
enum class Kind { IC, Passive, Part, Track, Via, StitchSite, Open, Finger };
enum class Drill { Mechanical, Microvia, BlindBuried };

// Host-owned projection of one populated assembly variant. Stable object IDs.
// Components are circular courtyard envelopes, tracks are round-ended. Open
// segments and ground stitch sites are prequalified by the host for their net.
// Target is a power pin for a decoupler or a transition for a stitch site.
struct Object {
    Kind kind = Kind::Part;
    std::string refdes, net, layer = "F.Cu", mpn;
    double x_mm = 0, y_mm = 0, end_x_mm = 0, end_y_mm = 0;
    double width_mm = 0, drill_mm = 0, current_a = 0;
    Drill drill = Drill::Mechanical;
    bool locked = false, power = false, decoupler = false;
    bool surface_mount = true; // assembly objects only
    int rotation_deg = 0;
    bool operator==(const Object&) const = default;
};

struct Board {
    // Exact current native PCB and rules/variant bytes. Empty pcb selects
    // the standalone geometry projection used by synthetic fixtures.
    std::string pcb, context;
    std::map<std::string, Object> objects;
    double width_mm = 0, height_mm = 0, clearance_mm = 0;
    int layers = 2;
    bool enig = false, finish_required = false;
    std::string bytes() const;
    std::string sha256() const;
    bool operator==(const Board&) const = default;
    friend void swap(Board& a, Board& b) noexcept {
        using std::swap;
        a.pcb.swap(b.pcb);
        a.context.swap(b.context);
        a.objects.swap(b.objects);
        swap(a.width_mm, b.width_mm);
        swap(a.height_mm, b.height_mm);
        swap(a.clearance_mm, b.clearance_mm);
        swap(a.layers, b.layers);
        swap(a.enig, b.enig);
        swap(a.finish_required, b.finish_required);
    }
};

struct Score {
    int drc_violations = 0, unrouted_opens = 0;
    double emc_risk_score = 0, max_temp_c = 0;
    int via_count = 0;
    double wirelength_mm = 0, est_cost_usd = 0;
    double si_peak = 0, power_squares = 0, bypass_mm = 0;
    int unassessed_emc = 0;
    Score operator-(const Score& before) const;
    bool operator==(const Score&) const = default;
};

struct Evidence {
    Score score;
    // Stable identities including location. Count alone cannot clear a dirty board.
    std::set<std::string> violations;
    bool complete = true;
    // Geometric violation depths in mm. An old violation may only shrink.
    std::map<std::string, double> penetration_mm = {};
};
using Evaluate = std::function<std::optional<Evidence>(const Board&)>;
struct Engines {
    // Supply for native boards. Missing evidence blocks the edit. The built-in
    // projection clearance gate runs independently of this trusted CPU verifier.
    Evaluate verify;
    double via_usd = 0, copper_usd_per_mm2 = 0;
    // Required for native edits. Write all proposed changes against the
    // original PCB, preserving unrelated bytes. Empty means unsupported.
    std::function<std::string(const Board& base, const Board& proposed)> materialize = {};
};
std::optional<Evidence> evaluate(const Board&, const Engines& = {});
bool safe_transition(const Evidence& before, const Evidence& after);
double gap_mm(const Object&, const Object&); // infinity across disjoint layers
bool dominates(const Score&, const Score&);

struct Preview {
    Board before, after;
    Score baseline, result, delta; // signed after minus before
    bool placement = false;
    // Item 815: instantiate with GhostEdit, GhostDomain and a GhostDesign.
    // Hand off the exact revision verified in the gallery. GhostDiffPreview
    // independently reopens and verifies those bytes before acceptance.
    template<class Edit, class Domain, class Design>
    std::optional<Edit> ghost_edit(const Design& design) const {
        if (design.pcb.empty() || design.pcb != before.pcb || after.pcb.empty() ||
            after.pcb == design.pcb) return {};
        return Edit{placement ? Domain::Placement : Domain::Copper, design.sha256(), after.pcb};
    }
};
std::optional<Preview> preview(const Board&, const Board&, const Engines& = {});

struct Limits {
    unsigned max_steps = 25, max_expansions = 1000; // shared by all five paths
    Goal goal = Goal::BalancedPareto;
};
class Budget {
public:
    explicit Budget(unsigned limit) : remaining_(limit) {}
    unsigned remaining() const { return remaining_; }
    bool expand();
    Budget(const Budget&) = delete;
    Budget& operator=(const Budget&) = delete;
private:
    unsigned remaining_;
};
// One expansion per proposal plus one per additional engine search node.
// Hooks are trusted deterministic placement/routing engines. They receive
// only a disposable copy and must call expand() before each additional node.
using Propose = std::function<bool(Board&, Action, Budget&)>;
struct Gallery;
class Undo;
struct Candidate {
    std::string id;
    std::vector<Action> steps;
    Preview diff;
private:
    Engines verifier_;
    std::string seal_;
    friend Gallery explore(const Board&, Limits, const Engines&, const Propose&);
    friend std::optional<Undo> apply(Board&, const Candidate&);
};
struct Gallery {
    std::string before_sha256, after_sha256;
    unsigned steps = 0, expansions = 0, pruned_drc_regressions = 0;
    std::vector<Candidate> front;
};
Gallery explore(const Board&, Limits = {}, const Engines& = {}, const Propose& = {});

// The caller explicitly selects a gallery entry. Tokens cannot be minted
// outside apply(), and a stale token never overwrites a later editor change.
class Undo {
public:
    bool restore(Board&);
    Undo(const Undo&) = delete;
    Undo(Undo&&) noexcept = default;
private:
    Board original_;
    std::string applied_;
    Undo(const Board&, const Board&);
    friend std::optional<Undo> apply(Board&, const Candidate&);
};
std::optional<Undo> apply(Board&, const Candidate&);

} // namespace kr::pareto
