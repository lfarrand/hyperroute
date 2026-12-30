// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::gui_ai {

enum class ReviewDomain { Power, Reset, HighSpeed, Thermal, Dfm, Testability };
inline constexpr std::array<std::string_view, 6> review_titles{
    "Power Tree & Sequencing",   "Reset / Clock / Boot Straps", "High-Speed Impedance & Return Paths",
    "Thermal & Current Margins", "Fabrication / Assembly DFM",  "Testability & Bring-Up Access"};

struct CameraTargets {
    std::int64_t x_nm, y_nm, z_nm; // Board XY, and XYZ for the 3D view.
    std::string layer, sheet, reference;
    std::int64_t schematic_x_nm, schematic_y_nm;
    bool operator==(const CameraTargets&) const = default;
};
struct ReviewCheckpoint {
    std::string id, solver, proof;
    CameraTargets targets;
    std::string affected_sha256; // Canonical copper and net connectivity for this check.
    bool hard_error;
    bool operator==(const ReviewCheckpoint&) const = default;
};

struct Signoff {
    enum class Action { Pending, Accept, ApplyGhostFix, WaiveWithReason };
    Action action = Action::Pending;
    std::string rationale, signing_board_sha256, affected_sha256;
};

class DesignReviewBoard {
  public:
    // Pure host callbacks. The solver must return at least one checkpoint per
    // domain, including positive proof for cleared checks under the same ID.
    using Check = std::function<std::vector<ReviewCheckpoint>(ReviewDomain, std::string_view)>;
    using GhostFix = std::function<void(std::string&, const ReviewCheckpoint&)>;
    DesignReviewBoard(std::string board_bytes, Check check);
    const std::string& board() const { return state_.board; }
    std::optional<ReviewDomain> current() const;
    const std::vector<ReviewCheckpoint>& checkpoints(ReviewDomain) const;
    bool accept(std::string_view id);
    bool waive_with_reason(std::string_view id, std::string rationale, std::string_view board_sha256,
                           std::string_view affected_sha256);
    bool apply_ghost_fix(std::string_view id, const GhostFix&);
    bool undo();
    // Call on every external revision. Invalid or incomplete proofs throw
    // and leave the prior snapshot intact. Never export it for a new board.
    void refresh(std::string board_bytes);
    bool pass();
    std::string hazard_explorer_json() const;
    std::string release_dossier_json() const;

  private:
    struct Domain {
        std::vector<ReviewCheckpoint> checks;
        std::vector<Signoff> decisions;
    };
    struct Snapshot {
        std::string board, sha;
        std::array<Domain, review_titles.size()> domains;
        std::size_t cursor = 0;
    };
    Check check_;
    Snapshot state_;
    std::vector<Snapshot> history_;
    Snapshot evaluate(std::string) const;
    std::optional<std::size_t> find(std::string_view) const;
    std::string manifest(bool dossier) const;
};

} // namespace kr::gui_ai
