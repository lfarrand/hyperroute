// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_tool_reasoning_loop.hpp"
#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/component_derating.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace kr::ai_worker_proto { struct Request; }

namespace kr::ai {

// Indices are zero-based in this turn's immutable snapshot. Only the host can
// grant a call, select a rule floor, supply geometry or bind a local probe ID.
using PadPair = std::pair<std::size_t, std::size_t>;
struct Topology { PadPair endpoints; };
struct Distance {
    PadPair endpoints;
    // Supply pair ordered IC -> capacitor, return pair capacitor -> IC.
    std::optional<PadPair> return_pads{};
};
struct TraceImpedance { std::size_t trace; };
struct Obstacle {
    enum class Kind { Pad, Wire, Keepout };
    Kind kind;
    std::size_t index;
    bool operator==(const Obstacle&) const = default;
};
struct Clearance { Obstacle a, b; double minimum_um; };
struct NgspiceProbe { std::size_t circuit, max_steps; };
enum class Table { Pin, AbsoluteMaximum, Thermal };
struct Datasheet { std::size_t part; Table table; std::size_t row; };
struct Derating { std::size_t mission; };
struct DrcCopy { std::size_t edit; };
using EngineeringCall = std::variant<Topology, Distance, TraceImpedance, Clearance,
                                     NgspiceProbe, Datasheet, Derating, DrcCopy>;
struct EngineeringGrant {
    EngineeringCall call;
    bool required = true;  // A final frame cannot skip this call.
};

struct TraceProfile {
    ImpedanceLayerGeometry geometry;
    double width_um;
    std::optional<double> gap_um{};
};
struct SheetCell {
    Datasheet key;
    std::string file;
    std::size_t page;
    std::string field;
    std::variant<std::string, ai_reasoning::Quantity> value;  // Pin name or limit.
};
using Findings = std::vector<std::string>;  // Stable violation identities, including location.
struct EngineeringHost {
    const Board& board;  // Validated board, stable for the duration of run().
    // Approved cross-pin edges only. Sharing a package does not imply connectivity.
    std::vector<PadPair> links{};
    std::vector<TraceProfile> traces{};
    std::vector<ComponentMission> missions{};
    DeratingPolicy policy = derating_policy(DeratingProfile::CommercialIndustrial);

    // Trusted offline adapters. Return nullopt on incomplete, stale or
    // unconverged results. Both circuit and edit IDs are host capabilities.
    std::function<std::optional<ai_reasoning::SpiceResult>(Board, NgspiceProbe)> ngspice{};
    std::function<std::optional<SheetCell>(Datasheet)> lookup{};
    std::function<bool(Board&, std::size_t)> apply_edit{};
    std::function<std::optional<Findings>(const Board&)> drc{};
};

enum class SuggestedAction { DropDatasheet, Run3dEmCutout, SupplyBoardEvidence, RunProbe, ReviewEdit };
struct EngineeringQuestion {
    std::string text;
    std::vector<EngineeringGrant> grants;
    std::size_t max_steps = 6;  // Includes final decode, hard cap 12.
    bool requires_datasheet = false;
    bool requires_3d_em = false;
};
// The index selects the source in this snapshot. Coordinates are in um.
struct CitationTarget {
    std::string kind;
    std::size_t index;
    std::string ref{}, pin{}, net{}, file{};
    std::size_t page = 0;
    std::optional<Vec2> position{};
    std::optional<Box> bounds{};
};
struct EngineeringEvidence {
    std::size_t grant;  // Index into EngineeringQuestion::grants.
    std::string tool;
    ai_reasoning::Facts facts;
    std::vector<std::string> citations;
    std::vector<CitationTarget> targets{};
};
bool verified_targets(const EngineeringEvidence&, const EngineeringHost&, const EngineeringCall&);
struct EngineeringAnswer {
    std::size_t steps = 0;
    bool abstained = true;
    std::string missing_evidence, explanation;
    std::vector<SuggestedAction> suggested_actions;
    // Only verified rows are returned. Every field inherits its row's citations.
    std::vector<EngineeringEvidence> evidence;
    std::string json() const;
};

enum class ToolStage { Start, Progress, Complete };
using ObserveTool = std::function<void(ToolStage, std::string_view arguments, const EngineeringEvidence&)>;

class EngineeringToolOrchestrator {
public:
    // Decode exactly one frame with the supplied root grammar, temperature zero.
    // A final {"final":{"cite":[1,...]}} selects whole tool results by one-based
    // execution order. No model prose, measurements or labels reach the display.
    using Decode = std::function<std::string(std::string_view prompt, std::string_view gbnf)>;
    // Use the same checks for a direct request from the local planner.
    static EngineeringAnswer measure_distance(const Board&, Distance);
    static EngineeringAnswer run(const EngineeringQuestion&, const EngineeringHost&, const Decode&,
                                 const ObserveTool& = {}, std::stop_token = {});
};

// Worker only. Parse the host snapshot before calling the decoder.
EngineeringAnswer run_engineering(const ai_worker_proto::Request&,
                                  const EngineeringToolOrchestrator::Decode&,
                                  const ObserveTool& = {}, std::stop_token = {});

}  // namespace kr::ai
