// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/gui_canvas_visual_modes.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

struct ImDrawList;
namespace kr {
class GuiPcb;
struct GuiQuickBoardScene;
struct GuiLayerFilter;
struct GuiCamera2D;

namespace gpu2d {

// All dimensions in this index are in mm. Large objects go in a separate list.
class Grid {
public:
    void set(std::size_t id, Box bounds);
    std::vector<std::size_t> query(Vec2 point, double radius) const;

private:
    std::vector<Box> boxes_;
    std::unordered_map<std::uint64_t, std::vector<std::size_t>> cells_;
};

// The three devices use the same 48 bytes per instance. A triangle uses
// the first six floats for its three vertices. Other shapes use local axes.
enum Kind : std::uint32_t { Zone, Track, Pad, Via, Drill, Marker, Outline, PadTriangle, ZoneOutline };
struct Instance {
    float x, y, half_x, half_y;
    float cosine, sine, radius, drill;
    std::uint32_t layers_lo, layers_hi, net_id, kind;
    bool operator==(const Instance&) const = default;
};
using TrackCapsuleInstance = Instance;
using PadInstance = Instance;
using ViaInstance = Instance;
using ZoneTriVertex = std::array<float, 2>;
static_assert(sizeof(Instance) == 48);

using Color = CanvasColor;
struct alignas(16) Uniforms {
    std::array<Color, 64> palette{};
    Color camera{};                                      // Center x and y, pixels per mm, opacity.
    std::array<std::uint32_t, 4> view{0, 0, 64, 0};      // Width, height, active layer, selected net.
    std::array<std::uint32_t, 4> mask{~0u, ~0u, ~0u, 0}; // Layers, types, LayerMode.
    Color hole{.06f, .08f, .1f, 1};
    Color highlight{1, .85f, .2f, 1};
    void show(unsigned layer, bool on);
    void apply(const CanvasVisualModes& modes) {
        mask[3] = static_cast<unsigned>(modes.layers);
        camera[3] = modes.alpha();
    }
    unsigned passes() const {
        if (mask[3] == static_cast<unsigned>(LayerMode::Dim) && view[3]) return 3;
        return view[2] < 64 ? 2 : 1;
    }
};
static_assert(sizeof(Uniforms) == 1104);
struct Drag {
    std::optional<std::size_t> hit;
    std::vector<std::size_t> connected, neighbors;
    bool operator==(const Drag&) const = default;
};

class Batch {
public:
    void build(const GuiQuickBoardScene& scene, unsigned workers = 1);
    bool build(const GuiPcb& pcb);
    void replace(std::size_t id, Instance shape);
    std::span<const Instance> data() const { return items_; }
    Drag start_drag(Vec2 mm, double radius, const Uniforms& u) const;
    std::uint64_t revision() const { return revision_; }

private:
    void index();
    std::vector<Instance> items_;
    Grid grid_;
    std::unordered_map<unsigned, std::vector<std::size_t>> nets_;
    std::uint64_t revision_ = 0;
};

// The reference image has premultiplied RGBA bytes. Row zero is at the top.
using Image = std::vector<std::uint32_t>;
Image reference(const Batch& batch, const Uniforms& u);
Uniforms parameters(const GuiQuickBoardScene&, const GuiLayerFilter&, const GuiCamera2D&, unsigned w, unsigned h);

class Device {
public:
    virtual ~Device() = default;
    virtual bool upload(std::span<const Instance>) = 0;
    virtual bool update(const Uniforms&) = 0;
    virtual bool draw(Image* readback) = 0;
    virtual std::uintptr_t texture() const = 0;
};

#ifdef __APPLE__
bool metal_available();
std::unique_ptr<Device> metal_device();
#endif
// The desktop window owns the graphics context. A null handle disables presentation.
void desktop_context(void* handle);
#ifndef _WIN32
std::unique_ptr<Device> gl_device();
#endif
void paint(ImDrawList*, std::uintptr_t texture, float x, float y, float width, float height);

class Renderer {
public:
    explicit Renderer(bool software = false);
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    bool update(const Uniforms&);
    bool render(const Batch&, Image* readback);
    bool accelerated() const { return device_ != nullptr; }
    unsigned buffer_rebuilds() const { return builds_; }
    std::uintptr_t quick(const GuiQuickBoardScene&, const GuiLayerFilter&, const GuiCamera2D&, unsigned w, unsigned h,
                         std::optional<Vec2> press, const CanvasVisualModes& modes = {}, unsigned active = 64);
    unsigned selected_net() const { return selected_; }
    std::uintptr_t editor(const GuiPcb&, Color active, Color muted, Color background, int net_id = 0,
                          const CanvasVisualModes& modes = {});

private:
    std::uintptr_t present(const Uniforms&);
    std::unique_ptr<Device> device_;
    Batch batch_;
    std::shared_ptr<const int> source_;
    std::uint64_t uploaded_ = 0;
    unsigned builds_ = 0, selected_ = 0;
    Uniforms uniforms_;
    Image pixels_;
    struct Surface;
    std::unique_ptr<Surface> surface_;
};
} // namespace gpu2d
} // namespace kr
