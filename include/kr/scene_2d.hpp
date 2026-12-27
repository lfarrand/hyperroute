// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Display data only. Keep the native geometry for edits and clearance checks.
namespace kr::scene2d {

inline constexpr std::uint32_t none = 0xffffffffu;
enum class View : std::uint32_t { board, sheet };
enum class Shape : std::uint32_t { polygon, circle, round_rect, line, arc, label, image };

struct Instance {
    std::string id;
    std::uint32_t parent = none;
    bool operator==(const Instance&) const = default;
};

struct Object {
    std::string id;
    std::uint32_t instance = none, parent = none;
    bool operator==(const Object&) const = default;
};

struct Layer {
    std::string id;
    std::uint32_t opacity = 255;
    // Exclusive primitive ends in paint order. The previous layer supplies the start.
    std::array<std::uint32_t, 5> ends{};  // zones, shapes, holes, labels, images
    bool operator==(const Layer&) const = default;
};

struct Primitive {
    std::uint32_t object = none;
    Shape shape = Shape::polygon;
    std::uint32_t first = 0, count = 0;  // offset and length in the flat coordinate array
    std::string label{};
    std::string rgba{};  // raw RGBA8 pixels in row order
    bool operator==(const Primitive&) const = default;
};

struct Scene {
    View view = View::board;
    std::uint64_t revision = 0;
    std::uint32_t tolerance_nm = 1;
    std::vector<Instance> instances;
    std::vector<Object> objects;
    std::vector<Layer> layers;
    std::vector<Primitive> primitives;
    std::vector<std::int32_t> coordinates;
    bool operator==(const Scene&) const = default;
};

// Both operations throw std::invalid_argument for an invalid scene.
std::string encode(const Scene& scene);
Scene decode(std::string_view bytes);

// Draw each layer to a transparent surface. Apply opacity only to the complete surface.
template <typename DrawLayer, typename Composite>
void paint(std::string_view bytes, DrawLayer draw_layer, Composite composite) {
    const auto scene = decode(bytes);
    std::uint32_t first = 0;
    for (const auto& layer : scene.layers) {
        composite(draw_layer(scene, layer, first), layer.opacity / 255.0);
        first = layer.ends.back();
    }
}

}  // namespace kr::scene2d
