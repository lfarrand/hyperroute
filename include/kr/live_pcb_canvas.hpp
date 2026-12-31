// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/canvas_3d_collision.hpp"

namespace kr {

struct LiveFace {
    std::string path;
    std::vector<Vec2> pixels;
    double depth = 0;
    bool warning = false;
};

// Use one camera and one selection for both projections. Screen coordinates
// are relative to the viewport centre. Board coordinates use mm and Y down.
class LivePcbCanvas {
public:
    explicit LivePcbCanvas(std::vector<AssemblyInstance> scene = {});
    UnifiedCanvas view;
    double yaw_deg = -30, elevation_deg = 40;
    double clearance_mm = .2;
    const auto& instances() const { return scene_; }
    const auto& query() const { return frame_.query; }
    const auto& fold_report() const { return report_; }
    double fraction() const { return fraction_; }
    AssemblyTransform pose(const std::string& path) const;
    Vec2 project(MechPoint p) const;
    Vec2 board_delta(Vec2 pixels) const;
    std::vector<LiveFace> faces() const;
    // Import a new instance or fit a model to an existing footprint.
    void import(std::string_view bytes, std::string path, AssemblyGroup group, AssemblyTransform at = {});
    void select(const std::string& path);
    void drag(MechPoint delta_mm, double turn_deg);
    // Use region-N for the PCB solid of stackup zone N in a version 2 sidecar.
    void folds(std::string_view sidecar, double thickness_mm);
    void scrub(double fraction);

private:
    std::vector<AssemblyInstance> scene_;
    std::optional<CanvasCollision> index_;
    CanvasFold frame_;
    std::optional<FoldReport> report_;
    std::vector<CanvasHinge> hinges_;
    std::vector<std::size_t> order_;
    double fraction_ = 0;
    void settle();
};

struct LiveBoard {
    LivePcbCanvas canvas;
    std::vector<std::vector<Vec2>> outlines_mm;
    double thickness_mm = 1.6;
    McadHostSession host;
    std::string idx_error;
    explicit LiveBoard(const KiCadPcb& board);
};

} // namespace kr
