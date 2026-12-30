// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/library_mech_audit.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Resolved mate frame in mm. Columns are the local axes in assembly space.
struct AssemblyTransform {
    MechPoint origin, x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    MechPoint apply(MechPoint local) const;
    MechPoint inverse(MechPoint world) const;
};

enum class AssemblyGroup { InternalPcb, Connector, Standoff, Actuator, Enclosure, Fixture };
struct AssemblyInstance {
    std::string instance_path;
    AssemblyGroup group;
    std::string motion_group;  // A board and all its fitted parts can travel together.
    AssemblyTransform assembled;
    std::vector<MechBody> pieces;  // Closed convex pieces in the instance frame, including their poses.
};

struct AssemblyMate {
    std::string first, second;
    MechPoint first_center, second_center;  // Local connector centres.
};

struct AssemblySection {
    // Keep dot(unit(normal), display_point) <= offset_mm.
    MechPoint normal{1, 0, 0};
    double offset_mm = 0;
    std::set<AssemblyGroup> clip_groups{AssemblyGroup::Enclosure, AssemblyGroup::Fixture};
};

struct AssemblyCamera {
    MechPoint target;
    double azimuth_deg = -45, elevation_deg = 30, distance_mm = 100;
};

struct AssemblyView {
    std::string revision_sha256;
    AssemblyCamera camera_pose;
    double spread_pct = 0;
    std::map<std::string, MechPoint> separation_mm;  // World displacement at 100% by motion group.
    std::set<AssemblyGroup> visible_groups;
    std::map<AssemblyGroup, double> opacities;
    std::optional<AssemblySection> clip_plane;
    std::string selected_instance_path;
    std::uint32_t label_mask = 0;
};

struct AssemblyWitness {
    std::string first, second;
    std::size_t first_piece, second_piece, first_face, second_face;
    double gap_mm, limit_mm;
    MechPoint assembled_point;
};

struct AssemblyTriangle {
    std::size_t instance;  // Index in instances().
    std::array<MechPoint, 3> vertices;
    bool cap;
    double depth_mm, opacity, rim;  // Composited alpha = opacity + (1 - opacity) * rim.
    bool depth_write;
};

struct AssemblyLoop {
    std::size_t instance;
    std::vector<MechPoint> vertices;  // Implicitly closed, outward winding.
};

struct AssemblyFrame {
    std::vector<AssemblyTriangle> triangles;  // Depth-writing pass, then back-to-front ghosts.
    std::vector<AssemblyLoop> sections;
    std::vector<std::array<MechPoint, 2>> guides;
    std::vector<AssemblyWitness> markers;  // Always draw last with clipping and depth test off.
};

struct AssemblyPick {
    std::string instance_path;
    MechPoint display_point, local_point, assembled_point;
};

struct AssemblyPresetReport {
    bool revision_mismatch = false;
    std::vector<std::string> missing_instances;
    bool loaded() const { return !revision_mismatch && missing_instances.empty(); }
};

class AssemblyView3dController {
public:
    AssemblyView3dController(std::string revision_sha256, std::vector<AssemblyInstance> instances,
                             std::map<std::string, MechPoint> separation_mm,
                             std::vector<AssemblyMate> mates = {}, double clearance_mm = 0);

    const auto& instances() const { return instances_; }
    const auto& witnesses() const { return witnesses_; }
    const AssemblyView& view() const { return view_; }
    AssemblyTransform display_transform(std::size_t instance) const;
    AssemblyFrame frame() const;
    std::optional<AssemblyPick> pick(MechPoint origin, MechPoint direction) const;

    // Direct manipulation cancels motion. Invalid edits throw without changing the view.
    void set_view(AssemblyView view);
    void set_spread(double percent);
    void save_preset(const std::string& name);
    std::string preset_json(const std::string& name) const;
    // Import a named preset without moving the camera. Reject stale bindings atomically.
    AssemblyPresetReport load_preset(std::string_view json);
    void recall(const std::string& name, bool reduce_motion = false);
    // Absolute progress in [0,1] from the last recall. No wall-clock dependency.
    void advance(double progress, bool reduce_motion = false);
    bool transitioning() const { return from_.has_value(); }
    const std::string& active_preset() const { return active_; }

    std::string scene_json() const;
    std::string snapshot_obj() const;
    std::string snapshot_svg() const;

private:
    std::vector<AssemblyInstance> instances_;
    std::map<std::string, std::size_t> paths_;
    std::vector<AssemblyMate> mates_;
    std::vector<AssemblyWitness> witnesses_;
    AssemblyView view_;
    std::map<std::string, AssemblyView> presets_;
    std::optional<AssemblyView> from_;
    AssemblyView destination_;
    double open_offset_mm_ = 0;  // Outermost plane at the unclipped end of a transition.
    std::string active_;

    void validate(const AssemblyView& view) const;
    std::string encode(const std::string& name, const AssemblyView& view) const;
};

}  // namespace kr
