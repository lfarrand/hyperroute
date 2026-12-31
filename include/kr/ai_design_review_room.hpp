// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_design_intent_contract.hpp"
#include "kr/ai_watch_review_pack.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr::ai_design {

enum class Specialist { SiEmc, PowerThermal, DfmDfaCost, FirmwareBringUp };
enum class EngineCheck {
    ReturnGapUm,
    CrosstalkMv,
    ImpedanceErrorMohm,
    SkewPs,
    EsdReturnUm,
    IrDropMv,
    CommutationLoopUm2,
    JunctionMc,
    AgedMlccPf,
    ElectrolyticLifeHours,
    FabCostCents,
    SolderBridgeRisk,
    PadSpacingUm,
    AvailableUnits,
    DoubleSided,
    PinmuxConflict,
    BootConflict,
    SequenceUs,
    TestPointCoveragePermille,
    SmokeRisk
};

// Optional local graphics in micrometres relative to the anchor, and equally
// spaced SPICE samples in mV. No input markup or external resource references.
struct ReviewEvidence {
    std::string object_id; // stable within one engine check
    Anchor anchor;
    std::optional<std::int64_t> measured, limit;
    std::vector<std::array<int, 4>> crop_um;
    std::vector<int> spice_mv;
};
// Only the host's local solvers supply measurements and engineering limits.
// nullopt = unavailable, empty vector = checked, no applicable objects.
// Boolean checks use measured 0/1, with 0 required. No verdict is accepted.
using ReviewEngine =
    std::function<std::optional<std::vector<ReviewEvidence>>(const Revision&, EngineCheck)>;

enum class Triage { Open, AcceptGhostFix, Defer, WaiveWithRationale };
enum class WaiverState { None, Active, StaleInvalidated, Withdrawn };
struct ReviewFinding {
    Specialist specialist;
    std::string id, engine_check_id, scope_sha256;
    ReviewEvidence evidence;
    std::optional<GhostFix> fix;
    Triage triage = Triage::Open;
    WaiverState waiver = WaiverState::None;
};
struct AuditEvent {
    std::string finding_id, board_sha256, scope_sha256;
    Triage action;
    WaiverState waiver;
    std::string reviewer, timestamp, rationale;
};
struct SpecialistPass {
    std::string sha256;
    std::vector<std::string> unassessed;
    std::size_t assessed = 0;
};

struct SignOffPacket {
    std::string html, pdf, manifest, manifest_sha256;
    std::string state; // unsigned_dry_run or signed
    std::optional<ReviewSignature> signature;
};

class ReviewRoom {
public:
    // Re-run all four passes transactionally. The UI can only triage a finding
    // produced here. Accept records a choice. Applying it belongs to the host.
    void evaluate(const Revision&, const ReviewEngine&, const CopyChecks& = {});
    void triage(const std::string& id, Triage, std::string reviewer = {}, std::string timestamp = {},
                std::string rationale = {});
    const auto& findings() const { return findings_; }
    const auto& passes() const { return passes_; }
    const auto& audit() const { return audit_; }

    // Host holds Ed25519 keys. Sign/verify the ASCII manifest SHA-256.
    // Verification rebuilds the expected packet against this live room.
    SignOffPacket export_packet(const ReviewSigner& = {}) const;
    bool verify_packet(const SignOffPacket&, const ReviewVerifier& = {}) const;

private:
    std::string board_sha256_, revision_sha256_;
    std::array<SpecialistPass, 4> passes_{};
    std::map<std::string, ReviewFinding> findings_;
    std::vector<AuditEvent> audit_;
    SignOffPacket render(bool signed_packet) const;
};

} // namespace kr::ai_design
