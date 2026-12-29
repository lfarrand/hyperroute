// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/library_mech_audit.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// All coordinates (including Vec2) are in flat board millimetres. Outlines
// are convex, without a repeated closing vertex. Z=0 is the board midplane.
struct FoldRegion {
    std::string id;
    std::vector<Vec2> outline;
    double thickness_mm;
    unsigned copper_layers;
};

enum class BendClass { StaticInstall, DynamicFlex };
struct FoldBend {
    std::string bridge, parent, child;
    Vec2 line_origin, line_dir; // axis cross +Z points towards child
    double bend_radius_mm, bend_angle_deg;
    double fold_fraction = 1;
    double neutral_axis_offset_mm = 0; // signed stackup neutral height
    BendClass bend_class = BendClass::StaticInstall;
};

struct FoldComponent {
    std::string id, region;
    MechPoint low, high; // flat bounding box, including mounting height
};

enum class StiffenerMaterial { PI, FR4, SS304 };
struct FoldStiffener {
    std::string id, bridge, island; // at this end of the bridge
    std::vector<Vec2> outline;
    double low_z_mm, high_z_mm;
    StiffenerMaterial material;
};

enum class FoldFeatureKind { Via, SmdPad };
struct FoldFeature {
    std::string id;
    FoldFeatureKind kind;
    Shape copper_mm;
};

struct FoldTrace {
    std::string id;
    std::vector<Vec2> path; // continuous polyline, may span multiple regions
    unsigned layer; // zero-based
    double width_mm, z_mm;
};

struct FoldPlane {
    std::string id;
    MechPoint outward; // allowed half-space: dot(point, unit(outward)) <= offset_mm
    double offset_mm;
};

struct FoldBoard {
    std::string root;
    std::vector<FoldRegion> islands, bridges;
    std::vector<FoldComponent> components;
    std::vector<FoldStiffener> stiffeners;
    std::vector<FoldFeature> features;
    std::vector<FoldTrace> traces;
    std::vector<FoldPlane> enclosure;
};

enum class BendRule { Radius, Via, SmdPad, Component, SharpCorner, Direction, StackedCopper, StiffenerOverlap };
struct BendFinding {
    BendRule rule;
    std::string bridge, feature, related;
    double measured_mm = 0, required_mm = 0;
};

enum class FoldMeshKind { Rigid, Flex, Component, PI, FR4, SS304, Copper };
struct FoldMesh {
    std::string id;
    FoldMeshKind kind;
    std::vector<MechPoint> vertices;
    std::vector<std::array<std::size_t, 3>> triangles; // empty for copper polylines
};

struct FoldGap {
    std::string first, second;
    double gap_mm; // negative for penetration
    MechPoint witness;
};

struct FoldPreview {
    std::vector<FoldMesh> meshes;
    std::optional<FoldGap> closest;
    std::vector<FoldGap> violations;
    std::string obj() const;
    std::string json() const;
};

class RigidFlexFoldEngine {
public:
    // Bend array order is assembly order, independent of ancestry. Invalid
    // trees, edits and unsupported geometry throw std::invalid_argument.
    RigidFlexFoldEngine(FoldBoard board, std::vector<FoldBend> order);
    const FoldBoard& board() const { return board_; }
    const std::vector<FoldBend>& bends() const { return history_[cursor_]; }
    void edit(std::vector<FoldBend> order); // one transaction, topology fixed
    bool undo();
    bool redo();
    std::string save() const;
    void reload(std::string_view saved);

    // Audit the entire designed bend even while viewing the flat state.
    std::vector<BendFinding> audit() const;
    MechPoint map(std::string_view region, MechPoint flat) const;
    FoldPreview preview(double minimum_gap_mm = 0) const;
    // Flat pose, then one pose per step at its edited fraction.
    std::vector<FoldPreview> sequence(double minimum_gap_mm = 0) const;

private:
    FoldBoard board_;
    std::vector<std::vector<FoldBend>> history_;
    std::size_t cursor_ = 0;
};

}  // namespace kr
