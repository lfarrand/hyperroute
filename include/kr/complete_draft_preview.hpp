// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/conflict_path_preview.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

struct DraftConnection {
    int net, source_pad, target_pad;  // Board indices
};

struct DraftPath {
    DraftConnection connection;
    std::vector<PreviewVertex> vertices;
};

struct DraftObject {
    int net;  // -1 for an unowned obstacle
    std::string id, name;
    std::optional<std::size_t> path;  // index in paths, absent for board objects
};

struct DraftConflict {
    PreviewConflict rule;
    Vec2 position;  // board micrometres, Y up
    int layer;      // -1 for a pair of through vias
    DraftObject first, second;
};

enum class DraftAction { View, Apply, ExportSession, ExportBoard, SaveCheckpoint, ScoreBenchmark };

// Only display data survives the joint check. No RouteResult, editor, writer
// or score handle crosses this boundary, even for a conflict-free draft.
struct DraftReport {
    int legal_open = 0;
    std::vector<Violation> legal_drc;
    std::vector<Violation> existing_violations;
    std::vector<DraftPath> paths;
    std::vector<DraftConnection> no_path;
    std::vector<DraftConflict> conflicts;  // additional findings only

    bool complete() const { return no_path.empty() && paths.size() == std::size_t(legal_open); }
    static constexpr bool permits(DraftAction action) { return action == DraftAction::View; }
};

// Item 502. Only an explicit request creates a draft. Extra grid coordinates
// apply to all pad pairs. Item 279 supplies the terminals and rule limits.
// The owner forwards cancel and reload events, and supplies the current board
// revision on each read. A returned view lasts only until the next change.
class CompleteDraftPreview {
public:
    void request(const Board& board, const RouteResult& legal, std::uint64_t revision,
                 const RouterOptions& options = {}, const std::vector<double>& x_um = {},
                 const std::vector<double>& y_um = {});
    const DraftReport* view(std::uint64_t revision);
    void cancel() { report_.reset(); }
    void reload() { cancel(); }
    void board_changed(std::uint64_t revision) {
        if (revision != revision_) cancel();
    }

private:
    std::uint64_t revision_ = 0;
    std::optional<DraftReport> report_;
};

}  // namespace kr
