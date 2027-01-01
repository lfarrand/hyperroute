// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/ai_ghost_diff_preview.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::gui_ai {

struct DeltaBadges {
    int drc_violations = 0; // New violations against the base, never a signed net change.
    double loop_area_delta_mm2 = 0;
    int via_delta = 0;
    double thermal_delta_c = 0;
    bool cpu_verified = false;
    bool operator==(const DeltaBadges&) const = default;
    bool safe() const;
};

enum class Scalar { TraceWidthMm, ClearanceMm, ViaCount };
struct PlanStep {
    std::string id;
    Scalar parameter;
    double value, minimum, maximum;
    // Trusted local edit builder. Append only this operation to the shared
    // command. Every step addresses the same immutable source revision.
    std::function<bool(const GuiDesign&, double, GuiCommand&)> append;
    bool checked = true;
};
struct GhostPlan {
    std::string title;
    std::vector<PlanStep> steps;
};
struct NativeReview {
    GhostDesign design;
    GhostProject project;
    ai_provenance::ReviewTurn turn;
};
struct GhostCandidate {
    GhostPlan plan;
    DeltaBadges badges;
    std::optional<GuiDesign> preview;
    std::unique_ptr<GhostDiffPreview> review;
};
struct LocalAiTransaction {
    static constexpr std::string_view tag = "Local AI";
    std::uint64_t revision;
    std::string title, before_sha256, after_sha256;
    std::vector<std::string> accepted_steps;
};

// The desktop owns the document for the lifetime of the carousel. The host
// supplies the local CPU checks, including clearance and connectivity, for
// the exact before/after pair. Neither a model score nor a plan grants trust.
class GhostCarousel {
public:
    using Verify = std::function<DeltaBadges(const GuiDesign&, const GuiDesign&)>;
    GhostCarousel(GuiDocument&, std::vector<GhostPlan>, Verify, std::optional<NativeReview> = {});
    GhostCarousel(GhostCarousel&&) = delete;
    const std::vector<GhostCandidate>& candidates() const { return candidates_; }
    const GhostCandidate& current() const { return candidates_[selected_]; }
    bool key(std::string_view);
    // Keep even a rejected edit visible and block Apply until corrected.
    bool toggle(std::size_t step, bool checked);
    bool tweak(std::size_t step, double value);
    bool apply();
    const std::optional<LocalAiTransaction>& transaction() const { return transaction_; }
    bool undo();

private:
    bool evaluate(GhostCandidate&, bool commit);
    GuiDocument& document_;
    GuiSnapshot base_;
    Verify verify_;
    std::optional<NativeReview> native_;
    ai_provenance::ReviewLedger ledger_;
    std::vector<GhostCandidate> candidates_;
    std::size_t selected_ = 0;
    bool evaluating_ = false;
    std::optional<LocalAiTransaction> transaction_;
};

} // namespace kr::gui_ai
