// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::ai_autofix_studio {

inline constexpr int schema_version = 1;
enum class Discipline { DRC, ERC, DFM, SI, EMC, Thermal };
enum class Severity { Info, Warning, Error, Critical };

// IDs must identify the same physical violation across snapshots within a discipline.
// Magnitude is a nonnegative deficit in fixed rule-specific units, zero if unmeasured.
struct Finding {
    std::string finding_id;
    Discipline discipline = Discipline::DRC;
    Severity severity = Severity::Error;
    std::string refdes, net;
    int x_um = 0, y_um = 0;
    std::string message;
    int magnitude = 0;
    bool operator==(const Finding&) const = default;
};

struct Request {
    std::string board_sha256;
    Finding target;
    std::set<std::string> scope, locked_parts, protected_copper;
    std::set<Discipline> active{Discipline::DRC, Discipline::ERC, Discipline::DFM,
                                Discipline::SI, Discipline::EMC, Discipline::Thermal};
    int max_attempts = 3;
};

struct Patch {
    std::string base_sha256, operations;
    std::set<std::string> objects;
};

struct Preview {
    std::string base_sha256, board_sha256;
    // Trusted host diff, independent of the proposal's declaration.
    std::set<std::string> touched;
};

struct Verification {
    std::string board_sha256;
    std::vector<Finding> findings;
    bool complete = false;
};

enum class Status {
    InvalidRequest, VerificationFailed, NoProposal, RejectedScope, RejectedRegression,
    NoImprovement, StaleBoard, CallbackFailed, RollbackFailed, ReadyForHumanApproval,
    RejectedByHuman, Committed, Undone
};

struct Attempt {
    Status status = Status::NoProposal;
    Patch patch;
    Preview preview;
    std::vector<Finding> after, introduced, worsened;
    std::optional<int> target_reduction;
    bool verified = false, resolved = false;
    std::optional<std::string> rollback_sha256;
    std::optional<VerificationDelta> copper{};
    std::string review_sha256{};
};

struct UndoRecord {
    std::string before_sha256, after_sha256;
};

struct Audit {
    Request request;
    std::vector<Finding> before;
    std::vector<Attempt> attempts;
    Status status = Status::InvalidRequest;
    std::optional<UndoRecord> undo;
};

// All callbacks are offline. The host retains immutable snapshots by digest.
// Apply writes only a private preview. Rollback discards it (even after a partial
// apply that threw) and reports the restored private digest. Neither writes live.
// Exchange must atomically publish the retained replacement iff the live digest
// matches expected. Failure or exception leaves live unchanged. Keep both for Undo.
using ProposeFixCallback = std::function<std::optional<Patch>(const Request&, const Attempt* previous)>;
using ApplyPatchCallback = std::function<Preview(const Patch&)>;
using VerifyBoardCallback = std::function<Verification(const std::string&, Discipline)>;
using RollbackCallback = std::function<std::string(const std::string& base_sha256)>;
using ExchangeCallback = std::function<bool(const std::string& expected, const std::string& replacement)>;

// Read the current project and the two retained revisions from the host.
// The proposal cannot select the paths or supply a result.
struct CopperInputs {
    GhostDesign base;
    std::string replacement_pcb;
    GhostProject project;
    ai_provenance::ReviewTurn turn;
};

struct Callbacks {
    ProposeFixCallback propose;
    ApplyPatchCallback apply;
    VerifyBoardCallback verify;
    RollbackCallback rollback;
    ExchangeCallback exchange;
    // Without these inputs the host can show the proposal for review only.
    std::function<std::optional<CopperInputs>()> copper_inputs{};
};

// One session per private workspace. Construction runs the bounded preview loop.
// Inspect audit() before approval. Abandoning a pending session discards its preview.
class AutoFix {
public:
    // Native editor entry point. Only the preview owns publication and undo.
    static GhostDiffPreview preview_edit(const GhostDesign& live, const GhostEdit& edit,
                                         const GhostProject& project, ai_provenance::ReviewTurn turn,
                                         ai_provenance::ReviewLedger& ledger) {
        return {live, edit, project, std::move(turn), ledger};
    }
    AutoFix(Request request, Callbacks callbacks);
    ~AutoFix();
    AutoFix(const AutoFix&) = delete;
    AutoFix& operator=(const AutoFix&) = delete;
    const Audit& audit() const { return audit_; }
    bool approve_and_commit(const std::string& live_sha256);
    bool reject_and_rollback();
    bool undo();

private:
    Audit audit_;
    Callbacks host_;
    bool verify(const std::string& digest, std::vector<Finding>& results);
    Status evaluate(Attempt& attempt);
    bool discard(Status reason);
};

enum class BlockKind { Source, Buck, LDO, MCU, FPGA, Interface, Sensor, ADC, Analog, RF };
enum class Protocol { SPI, I2C, UART, USB, CAN, SWD, GPIO, RS485, Ethernet };

// One required port per interface. Pins are physical names in wire order.
// SPI includes chip select. Ethernet specifies the two differential pairs.
struct Port {
    std::string name, bus;
    Protocol protocol = Protocol::GPIO;
    int io_mv = 0;
    std::vector<std::string> pins;
    // Leave pins empty to request allocation. Each wire then needs an ordered
    // list of legal pin names supplied by the device description.
    std::vector<std::vector<std::string>> pin_choices{};
};

struct Bus {
    std::string id;
    Protocol protocol = Protocol::GPIO;
    bool pullups = false, terminated = false, level_shifted = false;
};

struct Rail {
    std::string id;
    int mv = 0, capacity_ma = 0;
};

struct Zone {
    int x_mm = 0, y_mm = 0, width_mm = 0, height_mm = 0;
    int keepout_mm = 0;
};

struct Block {
    std::string id;
    BlockKind kind = BlockKind::Source;
    std::string supply;
    int input_mv = 0, draw_ma = 0; // Own load, excluding converted downstream power.
    std::optional<Rail> output;
    int efficiency_percent = 0; // Required for buck stages.
    int footprint_mm2 = 0;
    Zone zone;
    std::vector<Port> ports;
};

struct BoardIntent {
    int width_mm = 0, height_mm = 0;
    int headroom_percent = 20, routing_percent = 20;
    std::vector<Block> blocks;
    std::vector<Bus> buses;
};

struct RailBudget {
    Rail rail;
    std::string producer;
    std::int64_t load_ma = 0, required_ma = 0;
};

struct ComposedBoardPlan {
    // Retains all requested blocks and choices. Successful allocations populate Port::pins.
    BoardIntent intent;
    std::vector<RailBudget> power_tree;
    std::int64_t required_mm2 = 0;
    std::vector<std::string> diagnostics;
    bool valid() const { return diagnostics.empty(); }
};

// Inputs are UTF-8. Dimensions, areas, mV and mA are positive integers up to
// 1,000,000 (stage quiescent draw may be zero). A zone's keepout expands all
// four sides and must fit inside the outline, clear of other expanded zones.
ComposedBoardPlan compose(BoardIntent intent);
std::string diff_summary(const Audit& audit);
std::string diff_summary(const ComposedBoardPlan& plan);
std::string to_json(const Audit& audit);
std::string to_json(const ComposedBoardPlan& plan);

}  // namespace kr::ai_autofix_studio
