// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_icon.hpp"

#include <algorithm>
#include <cmath>

namespace kr {

namespace {

double clamp01(double v) {
    return std::clamp(v, 0.0, 1.0);
}

// Same 100-unit grid and half-turn as tools/gui_icon.py.
double trace_distance(double x, double y) {
    const double stem = std::max({20 - x, x - 32, 17 - y, y - 57, (42 - x - y) * 0.707107});
    const double elbow = std::max({20 - x, x - 38.5, 45 - y, y - 57});
    const double diagonal = std::max({std::abs(x + y - 87) * 0.707107 - 6, 31 - x, x - 65, 21 - y, y - 57});
    const double end = std::max({57.5 - x, x - 74, 21 - y, y - 33});
    const double radius = std::hypot(x - 74, y - 27);
    return std::max(5 - radius, std::min({stem, elbow, diagonal, end, radius - 12}));
}

struct Colour {
    double r, g, b;
};

Colour blend(Colour a, Colour b, double t) {
    const auto channel = [t](double lo, double hi) { return std::round(lo + (hi - lo) * clamp01(t)); };
    return {channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b)};
}

}  // namespace

GuiIconRgba gui_render_app_icon_rgba(int size) {
    GuiIconRgba out;
    if (size <= 0) return out;
    out.width = size;
    out.height = size;
    out.pixels.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4u, 0u);

    const double px = 100.0 / size;
    std::size_t idx = 0;
    for (int j = 0; j < size; ++j) {
        const double y = (j + 0.5) * px;
        const Colour bg = blend({30, 52, 73}, {7, 15, 27}, (y - 4) / 92);
        const Colour rim = blend({111, 150, 178}, {22, 42, 62}, y / 100);
        const Colour cyan = blend({112, 253, 230}, {15, 185, 225}, (y - 15) / 42);
        const Colour gold = blend({255, 207, 99}, {255, 128, 50}, (y - 43) / 42);
        for (int i = 0; i < size; ++i, idx += 4) {
            const double x = (i + 0.5) * px;
            const double dx = std::abs(x - 50) - 25, dy = std::abs(y - 50) - 25;
            const double edge = 21 - std::hypot(std::max(0.0, dx), std::max(0.0, dy))
                                - std::min(0.0, std::max(dx, dy));
            const double alpha = clamp01(0.5 + edge / px);
            if (alpha == 0) continue;
            Colour rgb = blend(bg, rim, 0.5 + (0.9 - edge) / px);
            rgb = blend(rgb, cyan, 0.5 - trace_distance(x, y) / px);
            rgb = blend(rgb, gold, 0.5 - trace_distance(100 - x, 100 - y) / px);
            out.pixels[idx] = static_cast<std::uint8_t>(rgb.r);
            out.pixels[idx + 1] = static_cast<std::uint8_t>(rgb.g);
            out.pixels[idx + 2] = static_cast<std::uint8_t>(rgb.b);
            out.pixels[idx + 3] = static_cast<std::uint8_t>(alpha * 255 + 0.5);
        }
    }
    return out;
}

}  // namespace kr
