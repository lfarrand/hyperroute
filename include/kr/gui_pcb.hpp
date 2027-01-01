// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"

namespace kr {

// Display coordinates are pixels relative to the top left of the 2D canvas.
struct GuiCamera {
    Vec2 size;
    Vec2 center;
    double scale = 1.0;
    double theta_deg = 0;
    Box viewport() const;
    Vec2 screen(Vec2 world) const;
    Vec2 world(Vec2 pixel) const;
    Vec2 rotated_size(Vec2 extent) const;
    void reset_rotation() { theta_deg = 0; }
    struct Line { Vec2 a, b; };
    std::vector<Line> grid(double pitch) const;
    double measure(Vec2 start, Vec2 end) const;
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
    GuiSnapshot snapshot() const { return {revision_, design_}; }
    const std::string& board_hash() const { return hash_; }
    const KiCadPcb& board() const { return board_; }
    const auto& layers() const { return layers_; }
    std::size_t active() const { return active_; }
    bool visible(std::size_t layer) const { return visible_.at(layer); }
    void activate(std::size_t layer);
    void show(std::size_t layer, bool visible);
    void layer_wheel(double delta);

    void resize(Vec2 size);
    void fit();
    void show_history(Box target);
    void fit_at(Vec2 center);
    void zoom(Vec2 pixel, double delta);
    void pan(Vec2 pixels);
    void rotate_to(double degrees);
    const GuiCamera& camera() const { return camera_; }

    const auto& draw_order() const { return order_; }
    const GuiPcbObject& object(std::size_t id) const { return objects_.at(id); }
    std::optional<std::size_t> hover(Vec2 pixel, unsigned filter = ~0u) const;
    void pick(Vec2 pixel, unsigned filter = ~0u);
    void clear_selection() { selection_.reset(); }
    const GuiPcbObject* selected() const;
    bool can_edit_value() const;
    void stage_value(GuiDocument& document, const std::string& value);
    bool value_pending() const { return pending_.has_value(); }
    void accept_value(GuiDocument& document);
    void cancel_value(GuiDocument& document);

private:
    void order_objects();
    const KiCadSExpr* value_atom() const;

    std::uint64_t revision_ = 0;
    KiCadPcb board_;
    std::shared_ptr<const GuiDesign> design_;
    std::string hash_;
    std::vector<std::string> layers_;
    std::vector<bool> visible_;
    std::size_t active_ = 0;
    double wheel_ = 0;
    GuiCamera camera_;
    Box bounds_;
    bool fit_ = true;
    std::vector<GuiPcbObject> objects_;
    std::vector<std::size_t> order_;
    std::optional<std::size_t> selection_;
    std::optional<std::size_t> pending_;
    std::vector<std::string> part_keys_;
};

}  // namespace kr
