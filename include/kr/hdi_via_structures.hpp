// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/hdi_lamination.hpp"

#include <span>

namespace kr {

enum class ViaStructureKind { StackedMicrovia, StaggeredMicrovia, VIPPO, DifferentialWithReturnVias };

struct ViaOffset {
    int x_nm{}, y_nm{};
    bool operator==(const ViaOffset&) const = default;
};

struct ViaHop {
    int start_layer{}, end_layer{};
    ViaOffset offset{}; // Absolute relative to the template origin, also on reverse traversal.
    int diameter_nm{}, drill_nm{}, antipad_nm{};
    bool filled{}, capped{};
    ViaKind kind = ViaKind::Micro;
};

struct ViaStructure {
    std::string id;
    ViaStructureKind kind{};
    std::vector<ViaHop> hops;
    ViaOffset mate{};
    std::vector<ViaOffset> returns{}; // Each repeats the complete path on the return net.
};

struct LayerSwitch {
    int from{}, to{};
    ViaOffset cursor{};
    std::string signal, mate{}, ground{};
    std::optional<ViaStructureKind> kind{};
};

// A disc (a == b) or a swept track, inclusive on every layer in span.
// Supply board obstructions, including keepouts, in board coordinates.
struct ViaObstacle {
    LayerSpan span;
    Vec2 a_um, b_um;
    double radius_um{}, clearance_um{};
};

struct ViaStamp {
    std::string id;
    KiCadEditSet edits;
    std::vector<ViaObstacle> occupied;
    Vec2 exit_um;
};

class HdiLayerSwitcher {
  public:
    HdiLayerSwitcher(int layers, HdiBuild build, int permitted_presses, int clearance_nm, int link_width_nm,
                     std::vector<ViaObstacle> obstacles = {});
    // Lexicographic id breaks ties. A refused switch leaves all previous edits intact.
    std::optional<ViaStamp> preview(const LayerSwitch&, std::span<const ViaStructure>) const;
    bool stamp(const LayerSwitch&, std::span<const ViaStructure>);
    bool undo();
    const std::vector<ViaStamp>& transactions() const { return history_; }

  private:
    int layers_, gap_, width_;
    HdiLaminationGraph graph_;
    std::vector<ViaObstacle> obstacles_;
    std::vector<ViaStamp> history_;
    std::optional<ViaStamp> candidate(const LayerSwitch&, const ViaStructure&) const;
};

} // namespace kr
