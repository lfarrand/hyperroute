// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/gui_gpu_2d_renderer.hpp"

namespace kr {

// Display coordinates are pixels relative to the top left of the 2D canvas.
struct GuiCamera {
    Vec2 size;
    Vec2 center;
    double scale = 1.0;
    Vec2 screen(Vec2 world) const { return (world - center) * scale + size * 0.5; }
    Vec2 world(Vec2 pixel) const { return (pixel - size * 0.5) * (1.0 / scale) + center; }
    bool contains(Vec2 p) const { return p.x >= 0 && p.y >= 0 && p.x < size.x && p.y < size.y; }
};

enum class GuiPcbKind { Edge, Zone, Segment, Arc, Via, Part, Pad };

struct GuiPcbObject {
    GuiPcbKind kind;
    std::size_t index;  // Index in the native collection. A pad uses its footprint and pad indices.
    std::size_t pad;
    Shape shape;
    std::vector<std::size_t> layers;
};

class GuiPcb {
public:
    void load(const GuiSnapshot& snapshot, bool reset);
    std::uint64_t revision() const { return revision_; }
    const KiCadPcb& board() const { return board_; }
    const auto& layers() const { return layers_; }
    std::size_t active() const { return active_; }
    bool visible(std::size_t layer) const { return visible_.at(layer); }
    void activate(std::size_t layer);
    void show(std::size_t layer, bool visible);
    void layer_wheel(double delta);

    void resize(Vec2 size);
    void fit();
    void fit_at(Vec2 center);
    void zoom(Vec2 pixel, double delta);
    void pan(Vec2 pixels);
    const GuiCamera& camera() const { return camera_; }

    const auto& draw_order() const {
        if (order_dirty_) order_objects();
        return order_;
    }
    bool has_visible_objects() const;
    const auto& objects() const { return objects_; }
    const auto& geometry_key() const { return geometry_key_; }
    const GuiPcbObject& object(std::size_t id) const { return objects_.at(id); }
    int net_id(const GuiPcbObject& object) const;
    void pick(Vec2 pixel, bool active_only = false);
    void clear_selection() { selection_.reset(); }
    const GuiPcbObject* selected() const;
    std::vector<std::size_t> selection_shapes() const;
    bool can_edit_value() const;
    void stage_value(GuiDocument& document, const std::string& value);
    bool value_pending() const { return pending_.has_value(); }
    void accept_value(GuiDocument& document);
    void cancel_value(GuiDocument& document);

private:
    void order_objects() const;
    const KiCadSExpr* value_atom() const;

    std::uint64_t revision_ = 0;
    KiCadPcb board_;
    std::vector<std::string> layers_;
    std::vector<bool> visible_;
    std::size_t active_ = 0;
    double wheel_ = 0;
    GuiCamera camera_;
    Box bounds_;
    bool fit_ = true;
    std::vector<GuiPcbObject> objects_;
    mutable std::vector<std::size_t> order_;
    mutable bool order_dirty_ = true;
    std::vector<bool> occupied_;
    gpu2d::Grid grid_;
    std::shared_ptr<const int> geometry_key_;
    std::optional<std::size_t> selection_;
    std::optional<std::size_t> pending_;
    std::vector<std::string> part_keys_;
};

}  // namespace kr
