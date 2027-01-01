// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "gui_ai_worker.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_quick_view.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/gui_thermal_overlay.hpp"

#include <future>

namespace kr::gui_ai {

ai_vlm::LassoCanvas surface(ai_vlm::ViewKind, std::string revision, Vec2 origin, Vec2 size,
                            Vec2 centre_mm, double zoom, double dpi, std::uint64_t mask, bool bottom = false);

// Capture only the pixels in the selection. The worker owns an immutable copy
// of the objects. The foreground thread owns the cameras and the draw lists.
struct Selection {
    ai_vlm::Crop crop;
    std::vector<std::string> layers;
    ai_vlm::Manifest manifest;
    std::string note;
    void board(const GuiPcb&, const KiCadDesignRules&, const GuiLayerFilter*, const std::atomic_bool&);
    void sheet(const schematic::Sheet&, const ExtractedSchematicNetlist&);
    void thermal(const ThermalOverlayCase&);
    ai_vlm::LassoInspectionRequest render(const std::atomic_bool&) &&;
private:
    void add(ai_vlm::EntityKind, Shape, std::uint64_t, std::string ref = {}, std::string net = {},
             std::string pin = {}, std::string value = {}, std::optional<Vec2> pad = {},
             double clearance = 0, std::optional<double> temperature = {});
    std::map<std::string, int> nets;
};

class VisualLasso {
public:
    using View = ai_vlm::ViewKind;
    using Capture = std::function<Selection(const ai_vlm::Crop&, const std::atomic_bool&)>;
    ~VisualLasso() { clear(); }
    void arm();
    void clear();
    bool busy() const { return job_.valid(); }
    bool active() const { return armed_ || view_.has_value(); }
    bool owns(View v) const { return view_ ? *view_ == v : armed_; }
    void poll();
    void start(const ai_vlm::LassoCanvas&, Vec2 a, Vec2 b, Capture);
    bool pcb(const GuiPcb&, Vec2 origin, Vec2 size, Vec2 centre_mm, double zoom,
             View view, const GuiLayerFilter* = nullptr, bool bottom = false);
    bool schematic(const GuiSchematicEditor&, const schematic::Sheet&, Vec2 origin, Vec2 size);
    std::string status;
    VisionPack pack;
private:
    struct Result {
        ai_vlm::LassoInspection inspection;
        std::vector<std::string> descriptions;
        std::vector<ai_vlm::Entity> heat;
        std::string status;
    };
    std::atomic_bool cancel_{false};
    std::future<Result> job_;
    Result result_;
    bool armed_ = false;
    std::optional<Vec2> anchor_;
    std::optional<View> view_;
    std::string revision_, detail_;
    std::uint64_t mask_ = 0;
    std::size_t page_ = 0;
    bool interact(const ai_vlm::LassoCanvas&, const std::function<Capture()>&);
};

} // namespace kr::gui_ai
