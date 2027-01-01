// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_pcb.hpp"

#include "board_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace kr {

namespace {
// Limit the number of cells for a large pour or a long diagonal.
constexpr std::uint64_t large_cell = ~std::uint64_t{0};
bool visit_cells(Box box, const auto& visit) {
    const auto cell = [](double v) {
        return static_cast<unsigned>(std::clamp(std::floor(v / 2.0) + 1e8, 0.0, 2e8));
    };
    const auto x0 = cell(box.x0), y0 = cell(box.y0), x1 = cell(box.x1), y1 = cell(box.y1);
    if (std::uint64_t(x1 - x0 + 1) * (y1 - y0 + 1) > 256) return false;
    for (auto x = x0; x <= x1; ++x)
        for (auto y = y0; y <= y1; ++y) visit((std::uint64_t(x) << 32) | y);
    return true;
}
} // namespace

void gpu2d::Grid::set(std::size_t id, Box box) {
    if (id >= boxes_.size()) boxes_.resize(id + 1);
    const auto old = boxes_[id];
    if (!old.empty() && old.x0 == box.x0 && old.x1 == box.x1 && old.y0 == box.y0 && old.y1 == box.y1) return;
    if (!old.empty()) {
        const auto remove = [&](auto key) {
            auto& ids = cells_.at(key);
            std::erase(ids, id);
            if (ids.empty()) cells_.erase(key);
        };
        if (!visit_cells(old, remove)) remove(large_cell);
    }
    boxes_[id] = box;
    const auto add = [&](auto key) { cells_[key].push_back(id); };
    if (!box.empty() && !visit_cells(box, add)) add(large_cell);
}

std::vector<std::size_t> gpu2d::Grid::query(Vec2 p, double radius) const {
    std::vector<std::size_t> ids;
    const auto add = [&](auto key) {
        if (auto it = cells_.find(key); it != cells_.end())
            ids.insert(ids.end(), it->second.begin(), it->second.end());
    };
    if (radius < 0 || !std::isfinite(p.x + p.y + radius)) return ids;
    if (visit_cells(Box{p.x, p.y, p.x, p.y}.inflated(radius), add)) {
        add(large_cell);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    } else {
        ids.resize(boxes_.size());
        std::iota(ids.begin(), ids.end(), std::size_t{0});
    }
    std::erase_if(ids, [&](auto i) { return !boxes_[i].inflated(radius).contains(p); });
    return ids;
}

void GuiPcb::load(const GuiSnapshot& snapshot, bool reset) {
    std::string part;
    std::optional<std::size_t> selected_pad;
    if (const auto* obj = selected(); !reset && obj &&
        (obj->kind == GuiPcbKind::Part || obj->kind == GuiPcbKind::Pad)) {
        part = part_keys_[obj->index];
        if (obj->kind == GuiPcbKind::Pad) selected_pad = obj->pad;
    }
    board_ = read_kicad_pcb(snapshot.design->board, UnknownBoardToken::Preserve);
    revision_ = snapshot.revision;
    selection_.reset();
    pending_.reset();
    const auto previous_count = objects_.size();
    if (reset) grid_ = {};
    objects_.clear();
    part_keys_.clear();
    bounds_ = {};
    auto layers = board_.copper_layer_names();
    const auto edges = detail::read_edge_cuts(board_);
    if (!edges.segments.empty()) layers.emplace_back("Edge.Cuts");
    for (const auto& zone : board_.zones) {
        for (const auto& name : zone.layers) {
            if (std::find(layers.begin(), layers.end(), name) == layers.end()) layers.push_back(name);
        }
    }
    if (reset || layers != layers_) {
        layers_ = std::move(layers);
        visible_.assign(layers_.size(), true);
        active_ = 0;
        wheel_ = 0;
        fit_ = true;
    }
    occupied_.assign(layers_.size(), false);
    const auto add = [&](GuiPcbKind kind, std::size_t index, Shape shape,
                         const std::vector<std::string>& names, std::size_t pad = 0) {
        std::vector<std::size_t> ids;
        for (const auto& name : names) {
            auto it = std::find(layers_.begin(), layers_.end(), name);
            if (it != layers_.end()) ids.push_back(static_cast<std::size_t>(it - layers_.begin()));
        }
        if (ids.empty()) return;
        if ((kind == GuiPcbKind::Part || kind == GuiPcbKind::Pad) && part_keys_[index] == part &&
            (kind == GuiPcbKind::Part || selected_pad == pad)) selection_ = objects_.size();
        for (auto id : ids) occupied_[id] = true;
        const auto box = shape.bbox();
        bounds_.add(box);
        grid_.set(objects_.size(), {box.x0 * .001, box.y0 * .001, box.x1 * .001, box.y1 * .001});
        objects_.push_back({kind, index, pad, std::move(shape), std::move(ids)});
    };
    for (const auto& edge : edges.segments) {
        add(GuiPcbKind::Edge, 0, Shape::capsule(edge.a, edge.b, edge.half_stroke_um), {"Edge.Cuts"});
    }
    for (std::size_t i = 0; i < board_.zones.size(); ++i) {
        const auto& z = board_.zones[i];
        if (z.outline_um.size() >= 3) add(GuiPcbKind::Zone, i, z.area(), z.layers);
    }
    const auto track = [&](GuiPcbKind kind, std::size_t i, const KiCadSegment& s) {
        add(kind, i, Shape::capsule(s.start_um, s.end_um, s.width_um * 0.5), {s.layer});
    };
    for (std::size_t i = 0; i < board_.segments.size(); ++i) track(GuiPcbKind::Segment, i, board_.segments[i]);
    for (std::size_t i = 0; i < board_.arcs.size(); ++i) {
        for (const auto& chord : board_.arcs[i].chords()) track(GuiPcbKind::Arc, i, chord);
    }
    for (std::size_t i = 0; i < board_.vias.size(); ++i) {
        const auto& via = board_.vias[i];
        add(GuiPcbKind::Via, i, Shape::circle(via.position_um, via.size_um * 0.5), via.span_layers);
    }
    auto pads = detail::exact_pad_geometry(board_);
    for (std::size_t i = 0; i < board_.footprints.size(); ++i) {
        const auto& fp = board_.footprints[i];
        part_keys_.push_back(snapshot.design->object_keys.at(fp.byte_start));
        add(GuiPcbKind::Part, i, Shape::circle(fp.position_um, 0), {fp.layer});
        for (std::size_t j = 0; j < fp.pads.size(); ++j) {
            const auto& pad = fp.pads[j];
            for (auto& shape : pads.at(&pad).shapes) {
                add(GuiPcbKind::Pad, i, std::move(shape), pad.copper_layers, j);
            }
        }
    }
    if (!reset)
        for (auto i = objects_.size(); i < previous_count; ++i) grid_.set(i, {});
    geometry_key_ = std::make_shared<const int>();
    order_dirty_ = true;
    if (selection_ && std::ranges::none_of(selected()->layers, [&](auto l) { return visible_[l]; }))
        selection_.reset();
    if (fit_) fit();
}

bool GuiPcb::has_visible_objects() const {
    for (std::size_t i = 0; i < occupied_.size(); ++i)
        if (occupied_[i] && visible_[i]) return true;
    return false;
}

// Draw areas first. Draw the active layer last in each group.
// Show each via or pad only once.
void GuiPcb::order_objects() const {
    order_dirty_ = false;
    order_.clear();
    std::vector<std::size_t> groups[4];
    for (std::size_t i = 0; i < objects_.size(); ++i) {
        const auto& obj = objects_[i];
        bool shown = false;
        bool active = false;
        for (auto l : obj.layers) {
            if (!visible_[l]) continue;
            shown = true;
            if (l == active_) active = true;
        }
        if (!shown) continue;
        const int group = obj.kind == GuiPcbKind::Edge || obj.kind == GuiPcbKind::Zone ? 0 : 2;
        groups[group + (active ? 1 : 0)].push_back(i);
    }
    for (const auto& group : groups) order_.insert(order_.end(), group.begin(), group.end());
}

void GuiPcb::activate(std::size_t layer) {
    if (layer >= layers_.size() || layer == active_) return;
    active_ = layer;
    order_dirty_ = true;
}

void GuiPcb::show(std::size_t layer, bool visible) {
    visible_.at(layer) = visible;
    order_dirty_ = true;
    if (selection_ && std::ranges::none_of(selected()->layers, [&](auto l) { return visible_[l]; }))
        selection_.reset();
}

void GuiPcb::layer_wheel(double delta) {
    if (layers_.empty()) return;
    wheel_ += delta;
    const double steps = std::trunc(wheel_);
    wheel_ -= steps;
    activate(static_cast<std::size_t>(std::clamp(static_cast<double>(active_) - steps,
                                                0.0, static_cast<double>(layers_.size() - 1))));
}

void GuiPcb::resize(Vec2 size) {
    camera_.size = size;
    if (fit_) fit();
}

void GuiPcb::fit() {
    fit_ = true;
    camera_.center = bounds_.empty() ? Vec2{} : Vec2{(bounds_.x0 + bounds_.x1) * 0.5,
                                                      (bounds_.y0 + bounds_.y1) * 0.5};
    camera_.scale = std::clamp(0.9 * std::min(camera_.size.x / std::max(1000.0, bounds_.x1 - bounds_.x0),
                                              camera_.size.y / std::max(1000.0, bounds_.y1 - bounds_.y0)),
                               1e-6, 4.0);
}

void GuiPcb::fit_at(Vec2 center) {
    fit();
    if (bounds_.empty()) return;
    // Preserve the fit on both sides of an off-centre citation.
    const double half_width = std::max(center.x - bounds_.x0, bounds_.x1 - center.x);
    const double half_height = std::max(center.y - bounds_.y0, bounds_.y1 - center.y);
    const double scale = .45 * std::min(camera_.size.x / std::max(500., half_width),
                                        camera_.size.y / std::max(500., half_height));
    camera_.scale = std::clamp(scale, 1e-6, camera_.scale);
    pan((camera_.center - center) * camera_.scale);
}

void GuiPcb::zoom(Vec2 pixel, double delta) {
    if (!camera_.contains(pixel) || !delta || bounds_.empty()) return;
    fit_ = false;
    const auto anchor = camera_.world(pixel);
    camera_.scale = std::clamp(camera_.scale * std::pow(1.2, delta), 1e-6, 4.0);
    camera_.center = camera_.center + (anchor - camera_.world(pixel));
}

void GuiPcb::pan(Vec2 pixels) {
    fit_ = false;
    camera_.center = camera_.center - pixels * (1.0 / camera_.scale);
}

const GuiPcbObject* GuiPcb::selected() const {
    return selection_ ? &objects_[*selection_] : nullptr;
}

// All chords of an arc and all shapes of a pad are consecutive.
std::vector<std::size_t> GuiPcb::selection_shapes() const {
    const auto* obj = selected();
    if (!obj) return {};
    const auto same = [&](std::size_t i) {
        const auto& other = objects_[i];
        return obj->kind == other.kind && obj->index == other.index && obj->pad == other.pad;
    };
    auto first = *selection_;
    while (first && same(first - 1)) --first;
    std::vector<std::size_t> result;
    for (auto i = first; i < objects_.size() && same(i); ++i) result.push_back(i);
    return result;
}

int GuiPcb::net_id(const GuiPcbObject& obj) const {
    switch (obj.kind) {
    case GuiPcbKind::Segment: return board_.segments[obj.index].net_id;
    case GuiPcbKind::Arc: return board_.arcs[obj.index].net_id;
    case GuiPcbKind::Via: return board_.vias[obj.index].net_id;
    case GuiPcbKind::Pad: return board_.footprints[obj.index].pads[obj.pad].net_id;
    case GuiPcbKind::Zone: return board_.zones[obj.index].net_id;
    default: return 0;
    }
}

void GuiPcb::pick(Vec2 pixel, bool active_only) {
    if (!camera_.contains(pixel) || pending_) return;
    selection_.reset();
    const auto world = camera_.world(pixel);
    double best = 3.0;
    std::vector<std::size_t> groups[4];
    for (auto id : grid_.query(world * .001, .006 / camera_.scale)) {
        const auto& obj = objects_[id];
        if (std::ranges::none_of(obj.layers, [&](auto l) { return visible_[l]; })) continue;
        const bool active = visible_[active_] && std::ranges::find(obj.layers, active_) != obj.layers.end();
        if (active_only && !active) continue;
        groups[(obj.kind == GuiPcbKind::Zone ? 0 : 2) + (active ? 1 : 0)].push_back(id);
    }
    for (const auto& group : groups) for (auto id : group) {
        const auto& obj = objects_[id];
        if (obj.kind == GuiPcbKind::Edge) continue;
        double distance = dist_point_shape(world, obj.shape) * camera_.scale;
        if (obj.kind == GuiPcbKind::Part) distance = std::max(0.0, distance - 3.0);
        if (obj.kind == GuiPcbKind::Zone) {
            // A zone interior must not take a thin track's three-pixel pick tolerance.
            if (distance == 0) selection_ = id;
            continue;
        }
        if (distance <= best) {
            selection_ = id;
            best = distance;
        }
    }
}

const KiCadSExpr* GuiPcb::value_atom() const {
    const auto* obj = selected();
    if (!obj || (obj->kind != GuiPcbKind::Part && obj->kind != GuiPcbKind::Pad)) return nullptr;
    const auto& fp = board_.footprints[obj->index];
    if (fp.locked) return nullptr;
    // A through pad can stay visible after the user hides the part side.
    auto it = std::find(layers_.begin(), layers_.end(), fp.layer);
    if (it == layers_.end() || !visible_[static_cast<std::size_t>(it - layers_.begin())]) return nullptr;
    const KiCadSExpr* value = nullptr;
    for (const auto* prop : board_.root.items[fp.top_level_index].find_all("property")) {
        if (prop->size() < 3 || prop->items[1].atom != "Value") continue;
        if (value || prop->items[2].is_list) return nullptr;
        value = &prop->items[2];
    }
    return value;
}

bool GuiPcb::can_edit_value() const { return value_atom() != nullptr; }

void GuiPcb::stage_value(GuiDocument& document, const std::string& value) {
    const auto* atom = value_atom();
    if (!atom) throw std::logic_error("Select a visible, unlocked part with a Value property.");
    const auto& fp = board_.footprints[selected()->index];
    auto raw = board_.raw_text.substr(fp.byte_start, fp.byte_end - fp.byte_start);
    raw.replace(atom->byte_start - fp.byte_start, atom->byte_end - atom->byte_start, quote_kicad_string(value));
    GuiCommand command;
    command.base_revision = revision_;
    command.edits.replace_top_level_raw.emplace_back(fp.top_level_index, std::move(raw));
    document.stage(command);
    pending_ = selection_;
}

void GuiPcb::accept_value(GuiDocument& document) {
    if (!pending_ || selection_ != pending_ || !can_edit_value() || revision_ != document.revision()) {
        throw std::logic_error("The part or the revision changed. Cancel the preview.");
    }
    document.accept();
    pending_.reset();
}

void GuiPcb::cancel_value(GuiDocument& document) {
    document.cancel();
    pending_.reset();
}

}  // namespace kr
