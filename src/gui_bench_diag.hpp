// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "gui_ai_worker.hpp"
#include "kr/ai_bench_multimodal_diag.hpp"
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_schematic_view.hpp"

#include <future>

namespace kr::gui_ai {

// One capture belongs to one open editor revision.
class BenchReview {
  public:
    void load(const std::filesystem::path&, const GuiDocument&, const GuiSchematicEditor&,
              const GuiGhostReview&, const VisionPack& = {});
    const bench_diag::Diagnosis& result() const { return report_; }
    bool current(const GuiGhostReview&) const;
    bool focus(std::size_t row, bool other = false);
    const auto& probe() const { return probe_; }
    std::optional<GhostEdit> edit(std::size_t row, const GuiGhostReview&) const;
    void draw(GuiGhostReview&, GuiPcb&, GuiThemeId);
    void poll();
    bool pending() const { return pending_.valid(); }
    ~BenchReview();

    // A worker can name only an index in the list of verified findings.
    static std::vector<std::size_t> inspect(const ai_vlm::VisionStream&, const std::atomic_bool&,
                                            const std::filesystem::path&, std::string_view image_hash,
                                            const std::string& board_hash, const Box&,
                                            std::span<const bench_diag::Finding>);

  private:
    GuiCrossProbe probe_;
    std::string revision_, message_;
    bench_diag::Diagnosis report_;
    bool show_ = false;
    double nominal_ = 50;
    std::atomic_bool cancel_{false};
    std::future<std::vector<std::size_t>> pending_;
};
} // namespace kr::gui_ai
