// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/kicad_pcb.hpp"
#include <array>
#include <cstdint>
#include <span>

namespace kr::studio {
enum class Mask { Green, MatteBlack, White, Blue, Red, Purple };
enum class Finish { ENIG, HASL, ImmersionSilver, OSP };
struct BakeOptions {
    double pitch_um = 20;
    unsigned max_dimension = 4096;
    std::size_t texture_budget = 128u << 20; // Both faces combined
    Mask mask = Mask::Green;
    Finish finish = Finish::ENIG;
    // Optional offline font for named faces and Unicode. Empty selects stroke lettering.
    std::span<const unsigned char> font;
};
struct Float3 {
    float x = 0, y = 0, z = 0;
    bool operator==(const Float3&) const = default;
};
enum class Surface : unsigned { Front, Back, Edge, Barrel };
struct Triangle {
    Float3 a, b, c;
    Surface surface;
};
enum Texel : std::uint32_t { Copper = 1, Opening = 2, Pad = 4, Ink = 8, Void = 16, Finished = Copper | Opening };
// Board coordinates in um, Y down, +Z towards front. Front then back,
// row-major. Low byte = flags, next byte = relief in um, top two bytes
// encode shading normal X,Y (biased by 128, scale 127).
struct Board {
    Box bounds;
    double pitch_um = 0, thickness_um = 0;
    unsigned width = 0, height = 0;
    std::vector<std::uint32_t> texels;
    std::vector<Triangle> triangles;
    std::array<Float3, 2> mask_rgb, masked_copper_rgb;
    Float3 metal_rgb;
    float metal_roughness = 0, coat_roughness = 0;
};
Board bake(const KiCadPcb&, BakeOptions = {});
} // namespace kr::studio
