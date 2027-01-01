// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ai_ghost_diff_preview.hpp"
#include "kr/geometry.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace kr::rework {

using Pin = std::pair<std::string, std::string>; // Reference and pad number.
using Netlist = std::map<Pin, std::string>;
struct Change {
    Pin pin;
    std::string from, to;
};

struct Limits {
    double low = 0, high = 0;
};

// Use micrometres in the native board frame. Supply measured worst cases.
// Bind the inspection to the exact board. Include bodies on both faces,
// keepouts and hazardous areas in the exclusion list.
struct Inspection {
    std::string pcb_sha256;
    bool isolated_low_voltage = false, survey_complete = false;
    std::set<std::string> permitted_tracks, accessible_contacts; // UUIDs
    std::vector<Box> exclusions;
    Limits kerf, depth, wire_diameter;
    double position_error = 0, copper_error = 0;
    double deepest_surface_copper = 0, nearest_other_layer = 0;
    double joint_radius = 0;
};

struct Plan {
    Change change;
    std::string track, source, destination, drawing_json;
    GhostGeometry overlay;
};

// Invalid evidence throws. An empty list means that no candidate is safe.
std::vector<Plan> plan(const GhostDesign&, const Change&, const Inspection&);

enum class Feature { EscapePad, IsolationLink, BranchTrack };
struct Addition {
    Feature kind;
    std::string native_item;
};
struct Entry {
    Feature kind;
    std::string uuid, sha256;
};
struct Manifest {
    std::vector<Entry> remove;
    Change change;
    std::string label_uuid, track_uuid, destination_pad_uuid;
    std::string pad_sha256, label_sha256, track_sha256;
    std::string json() const;
    std::string sha256() const;
};

Manifest read_manifest(const std::string& bytes, const std::string& trusted_sha256);

struct Prototype {
    GhostEdit edit;
    Manifest manifest;
};

// The branch track starts at the pin. The new pad is on the same face.
Prototype prepare_a(const GhostDesign&, const Change&, const std::string& label_uuid,
                    const std::string& track_uuid, const std::string& destination_pad_uuid,
                    const std::vector<Addition>&);

// Keep the original digest separate from the editable removal list.
class RevisionB {
  public:
    RevisionB(const GhostDesign&, const Manifest&, const std::string& trusted_sha256);
    const GhostDesign& preview() const { return after_; }
    const GhostGeometry& geometry() const { return geometry_; }
    // Run KiCad on a private copy before publication. Use a trusted executable.
    bool approve(GhostDesign&, const std::string& kicad_cli);
    bool undo(GhostDesign&);

  private:
    GhostDesign before_, after_;
    GhostGeometry geometry_;
    GhostDiffPreview::State state_ = GhostDiffPreview::State::Pending;
};

} // namespace kr::rework
