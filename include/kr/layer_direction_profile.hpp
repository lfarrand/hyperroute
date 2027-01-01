// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct Board;

// Grid steps start at +X, then (+X,+Y), +Y, ... in physical stack order.
enum class LayerAxis { horizontal, diagonal45, vertical, diagonal135, any };

struct LayerSteps {
    LayerAxis axis;
    std::array<float, 8> cost;
};

class LayerDirectionProfile {
public:
    // Supply the board's canonical copper names in physical order. JSON fields:
    // via_weight, off_axis_penalty, avoidance {layer:number}, directions {layer:string}.
    explicit LayerDirectionProfile(std::vector<std::string> copper, std::string_view json = "{}");
    // Parse project settings before the board is available. Bind names before grid setup.
    static LayerDirectionProfile project(std::string_view json = "{}");
    void bind(const Board& board);
    void bind(const std::vector<std::string>& copper);
    bool operator==(const LayerDirectionProfile&) const = default;
    void set_direction(std::string_view specification);  // --layer-dir, last override wins
    std::string json() const;
    double via_cost(double resolved_legacy_cost) const;
    LayerSteps steps(std::size_t layer, double legacy_penalty = 0, float split_penalty = 0,
                     float layer_scale = 1, bool coarse = false) const;

private:
    LayerDirectionProfile() = default;
    void read_json(std::string_view json);
    std::vector<std::string> layers_;
    std::map<std::string, LayerAxis> directions_;
    std::map<std::string, double> avoidance_;
    std::optional<double> penalty_;
    double via_weight_ = 1;
    void check_layer(const std::string& name) const;
};

}  // namespace kr
