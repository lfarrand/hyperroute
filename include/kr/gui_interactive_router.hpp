// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kr/gui_document.hpp"
#include "kr/incremental_copper_healer.hpp"
#include "kr/layer_impedance_preview.hpp"
#include "kr/native_board_model.hpp"
#include "kr/pns_shove.hpp"

namespace kr {

struct RouteAnchor {
    std::string net;
    Vec2 point;
};

// Use native board coordinates in the canvas. Snap only to a pad, via or track end.
std::optional<RouteAnchor> route_anchor(const KiCadPcb& pcb, const std::string& layer, Vec2 cursor,
                                        double radius, const std::string& net = {});

struct CanvasRoute {
    PnsMode mode = PnsMode::Walkaround;
    bool gloss = true;
    bool arc = false;
    std::vector<Vec2> corners;
    std::vector<zone::InstanceRule> copper_rules{};
};

class GuiInteractiveRouter {
public:
    GuiInteractiveRouter(const GuiSnapshot& snapshot, RouteAnchor start, bool pair = false, int threads = 1);
    const RouteAnchor& start() const { return start_; }
    impedance::Reading dimensions(const std::string& layer) const;
    const KiCadEditSet& preview(const std::string& layer, Vec2 end, const CanvasRoute& request);
    const zone::IncrementalCopperHealer* copper() const { return draft_ ? copper_.get() : nullptr; }
    void commit(GuiDocument& document);
    // Check the complete set of session tracks against the initial board.
    std::string checked_tracks(std::vector<KiCadSegment> tracks, zone::IncrementalCopperHealer& healer) const;

private:
    std::uint64_t revision_;
    std::shared_ptr<const GuiDesign> source_;
    RouteAnchor start_;
    NativeBoardModel model_;
    PnsLayout layout_;
    std::map<std::string, impedance::Reading> bindings_;
    std::string mate_;
    int threads_;
    std::optional<KiCadEditSet> draft_;
    KiCadPcb verify_edits(KiCadEditSet& edits, const zone::IncrementalCopperHealer* healer) const;
    zone::Board copper_sample(const KiCadEditSet& edits) const;
    std::unique_ptr<zone::IncrementalCopperHealer> copper_;
    zone::Board fixed_copper_;
    zone::Nm track_clearance_ = 0;
};
}  // namespace kr
