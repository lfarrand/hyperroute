// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_view_3d.hpp"
#include "kr/mcad_interactive_bridge.hpp"
#include "kr/rigid_flex_folds.hpp"

#include <memory>

namespace kr {

enum class CanvasViewMode { View2D, View3D };

struct UnifiedCanvas {
    CanvasViewMode mode = CanvasViewMode::View2D;
    std::int64_t focus_x_nm = 0, focus_y_nm = 0;
    double pixels_per_mm = 1;
    std::set<std::string> visible_layers, selection;
    bool hotkey(char key);
    bool operator==(const UnifiedCanvas&) const = default;
};

// Local bytes only. One rigid frame per instance. As with AssemblyInstance,
// supply closed convex pieces (one per shell, outward winding). Coordinates
// are in mm, except GLB positions in metres in the file's Y-up frame.
using CanvasTriangle = std::array<MechPoint, 3>;
std::vector<MechBody> canvas_mesh(std::span<const CanvasTriangle> triangles, std::string name, MechGroup group);
std::vector<MechBody> canvas_model(std::string_view bytes, std::string name, MechGroup group);

using CanvasPoses = std::map<std::string, AssemblyTransform>;
struct CanvasContact {
    std::string first, second;
    std::size_t first_piece, second_piece, first_face, second_face;
    double gap_mm; // Negative for penetration.
    MechPoint p_a, p_b;
    double volume_mm3 = 0; // Volume common to these two convex pieces.
};
struct CanvasQuery {
    std::optional<CanvasContact> closest;
    std::vector<CanvasContact> contacts; // All piece pairs within the limit.
    std::size_t narrow_tests = 0;
};
struct CanvasHinge {
    MechPoint origin, axis; // Flat assembly coordinates, axis direction.
    double degrees;
    std::set<std::string> moving_groups;
    double radius_mm = 0; // Neutral-surface take-up for a cylindrical bend.
};
struct CanvasFold {
    CanvasPoses poses;
    CanvasQuery query;
};

class CanvasCollision {
public:
    explicit CanvasCollision(std::vector<AssemblyInstance> instances);
    // Absolute preview transforms. The static index is immutable. Include
    // selected-to-selected pairs but never an instance against itself.
    CanvasQuery drag(const CanvasPoses& poses, double clearance_mm = 0) const;
    // Apply hinges from leaves to root. Bodies in the same moving rigid
    // section are excluded from one another in the folding check.
    CanvasFold scrub(std::span<const CanvasHinge> hinges, double fraction, double clearance_mm = 0) const;
    // Certify the full sweep, including between scrub samples, using the
    // native rigid-flex region and sequence definitions.
    FoldReport sweep(std::string_view sidecar, const FoldLimits& limits = {}) const;

private:
    struct Index;
    std::shared_ptr<const Index> index_;
};

// Event-loop model for the dock. Rows retain before/after geometry, state,
// focus and interference overlays across commit and rollback.
class McadReviewPanel {
public:
    using VerifyDocument = std::function<bool(std::string_view)>;
    explicit McadReviewPanel(McadHostSession& host, McadInteractiveBridge::VerifyLock verify = {});
    const McadReview& propose(McadProposal proposal);
    // Authenticate the exact document, then verify its baseline and that
    // every edit can be represented without loss by the interactive bridge.
    void import_idx(std::string_view data, const VerifyDocument& verify,
                    const std::map<std::string, std::string>& lock_acks = {});
    const auto& rows() const { return rows_; }
    const McadReview& diff(const std::string& id) const { return bridge_->review(id); }
    const McadReview& decide(const std::string& id, McadSide reviewer, IdxDecision decision);
    std::string export_idx(const std::string& id) const;
    std::string commit();
    std::string rollback() { return bridge_->rollback(); }

private:
    McadHostSession& host_;
    std::unique_ptr<McadInteractiveBridge> bridge_;
    std::vector<std::string> rows_;
};

} // namespace kr
