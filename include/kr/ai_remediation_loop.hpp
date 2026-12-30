// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {
struct GhostDesign;
struct GhostEdit;
namespace remediation {

// Host-issued handles only. Never use board text as an identifier.
using Id = unsigned;
enum class Field { RefDes, NetName, Footprint, Value, Silkscreen, Comment, Datasheet, ExternalBom };
struct Metadata {
    Field field;
    std::string text;
    bool operator==(const Metadata&) const = default;
};

// Editable projection of a frozen design. A stitch site already has a net,
// position and pad stack. Its via is absent until populated.
enum class Kind { Track, Silkscreen, Via, ConnectorPin, StitchSite, ThermalSpoke };
struct Object {
    Kind kind;
    Id net;
    bool locked = false;  // Includes any parent part lock.
    int width_nm = 0, clearance_nm = 0, drill_nm = 0, x_nm = 0, y_nm = 0;
    bool populated = false;
    bool operator==(const Object&) const = default;
};
struct BoardState {
    std::string source;  // Frozen board, rules, harness and variant input bytes.
    std::map<Id, Object> objects;
    std::set<Id> nets, locked_nets;
    std::vector<Metadata> metadata;
    std::string sha256() const;
    bool operator==(const BoardState&) const = default;
};
using Boards = std::map<Id, BoardState>;

enum class Action {
    WidenTrack, IncreaseClearance, MoveSilkscreen, AdjustViaDrill, SwapConnectorPinPair,
    AddStitchVia, ResizeThermalSpoke, UpdateCrossBoardMatingNet
};
struct Edit {
    Action action;
    Id board, object;
    // Absolute nm, second pin ID, mating net ID, or zero for AddStitchVia.
    int value = 0, y_nm = 0;  // Only MoveSilkscreen takes two coordinates.
};
using Scope = std::vector<Edit>;  // Exact capabilities supplied by the host.
using Proposal = std::vector<unsigned>;  // At most 16 distinct indices into Scope.

enum class Check { ERC, DRC, DFM, SI, EMC, MultiBoardMatingCheck };
enum class Severity { Warning, Critical };
struct Evidence {
    // Stable identities per board and check, including object and location.
    std::map<Id, Severity> findings;
    std::set<Id> connections;
    bool rules_relaxed = false;
};
// A missing or incomplete check must return nullopt, never empty evidence.
using Verifier = std::function<std::optional<Evidence>(Id, const Boards&)>;
using Suite = std::map<Check, Verifier>;
using Model = std::function<std::optional<Proposal>(std::string_view prompt)>;
// Independent trusted host decision on the exact verified transition.
using Approve = std::function<bool(const Boards&, const Boards&, const Scope& edits)>;

struct Result {
    Boards boards;
    std::string audit_json;
};
}  // namespace remediation

class RemediationPromptSanitizer {
public:
    struct Data {
        std::string tagged;
        std::vector<std::string> blocked;
    };
    static Data sanitize(std::string_view text);
};

class MultiBoardTransactionGuard {
    friend class AiRemediationLoop;
    explicit MultiBoardTransactionGuard(remediation::Boards& live) : live_(live), trial_(live) {}
    void commit() { live_.swap(trial_); }
    remediation::Boards& live_;
    remediation::Boards trial_;  // Destruction discards every uncommitted edit together.
};

class AiRemediationLoop {
public:
    // Stage exactly one document. Throws for unsupported domains.
    static GhostDesign stage_ghost(GhostDesign copy, const GhostEdit&);
    // Only returned in-memory snapshots can change. There is no file writer.
    static remediation::Result run(remediation::Boards boards, remediation::Scope scope,
                                   remediation::Suite suite, unsigned max_iterations,
                                   const remediation::Model& model, remediation::Approve approve);
    // Recompute on a private copy. A ledger can never authorize publication.
    static bool replay(remediation::Boards boards, remediation::Scope scope,
                       const remediation::Suite& suite, std::string_view audit_json);
};

}  // namespace kr
