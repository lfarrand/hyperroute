// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kr/dynamic_phase_hud.hpp"
#include "kr/gui_document.hpp"
#include "kr/incremental_copper_healer.hpp"
#include "kr/hdi_via_templates.hpp"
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
    const RouteTimingHud& timing() const { return timing_; }
    ViaStamp preview_vias(const std::string& from, const std::string& to,
                          std::optional<ViaStructureKind> kind = {});
    void reject() { draft_.reset(); }
    void commit(GuiDocument& document);
    // Check the complete set of session tracks against the initial board.
    std::string checked_tracks(std::vector<KiCadSegment> tracks, zone::IncrementalCopperHealer& healer) const;

private:
    void publish(GuiDocument& document, KiCadEditSet edits);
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
    struct TimingModel;
    std::shared_ptr<const TimingModel> timing_model_;
    RouteTimingHud timing_;
};

// Draw the root first. Start each child near the end of its parent.
// A width of zero lets the router use all available space.
struct CanvasTrunk {
    int parent;
    std::string layer;
    std::vector<Vec2> guide;
    std::int64_t width_nm = 0;
};

// Use KiCad coordinates in um. Select one source contact per net.
// The last stroke point selects the nearest target contact on each net.
class GuiTrunkRouter {
public:
    void preview(const GuiSnapshot& source, const std::string& layer,
                 const std::vector<RouteAnchor>& starts, const std::vector<Vec2>& stroke, int threads = 1);
    void preview_sketch(const GuiSnapshot& source, const std::vector<RouteAnchor>& starts,
                        const std::vector<CanvasTrunk>& trunks, int threads = 1);
    const std::vector<KiCadVia>& ghost_vias() const { return command_.edits.add_vias; }
    const std::vector<KiCadSegment>& ghost() const { return command_.edits.add_segments; }
    void reject() { *this = {}; }
    void commit(GuiDocument& document);

private:
    void prepare(const GuiSnapshot&, const std::vector<RouteAnchor>&, const std::vector<CanvasTrunk>&,
                 int threads, bool sketch);
    GuiCommand command_;
    std::shared_ptr<const GuiDesign> source_;
    std::string verified_;
};
}  // namespace kr
