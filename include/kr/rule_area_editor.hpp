// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dru_rules.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class AreaObject { Track, Via, Pad, Zone, Footprint };
enum class AreaPosition { Outside, OnBoundary, Inside };

// A zero local minimum leaves the corresponding rule unchanged.
struct AreaLimits {
    double clearance_um = 0;
    double track_width_um = 0;
    double hole_clearance_um = 0;
};

struct LocalRuleArea {
    std::string name;
    std::vector<Vec2> outline_um;
    std::vector<std::string> layers;
    std::vector<AreaObject> objects;
    std::vector<std::string> nets;  // Exact names. An empty list selects all nets.
    AreaLimits limits;
    int priority = 0;
    std::string placement_group;  // Required for footprints. Empty for copper.

    static std::vector<Vec2> box(Vec2 start_um, Vec2 end_um);
    AreaPosition position(Vec2 point_um) const;
};

struct AreaInspection {
    struct Hit {
        std::string name;
        AreaPosition position;
    };
    std::vector<Hit> areas;  // Includes outside areas with the same scope.
    ResolvedScalarRule clearance;
    ResolvedScalarRule track_width;
    ResolvedScalarRule hole_clearance;
};

class RuleAreaEditor {
public:
    // Supply the process minima in addition to the project minima.
    explicit RuleAreaEditor(const std::filesystem::path& board, AreaLimits process = {});

    // Add, change or erase areas here. Preview and save check the complete draft.
    std::vector<LocalRuleArea> areas;
    // For a footprint, supply its placement group in place of the net.
    AreaInspection inspect(Vec2 point_um, const std::string& layer, AreaObject object,
                           const std::string& net_or_group) const;
    // Throws on invalid input, a stale file or a failure to publish the pair.
    void save();

private:
    struct Candidate;
    Candidate prepare() const;
    std::filesystem::path path_;
    std::string board_, base_board_, base_rules_;
    std::optional<std::string> rules_, project_;
    AreaLimits process_;
};

}  // namespace kr
