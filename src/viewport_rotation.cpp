// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr {
namespace {
struct Rotation {
    double c, s;
    explicit Rotation(double degrees) {
        const double angle = std::remainder(degrees, 360.);
        const double radians = angle * std::numbers::pi / 180.;
        c = std::abs(angle) == 90 ? 0 : std::cos(radians);
        s = std::abs(angle) == 180 ? 0 : std::sin(radians);
    }
    Vec2 apply(Vec2 p) const { return {c * p.x - s * p.y, s * p.x + c * p.y}; }
};
}  // namespace

Vec2 GuiCamera::screen(Vec2 p) const {
    const auto offset = p - center;
    return (theta_deg == 0 ? offset : Rotation(theta_deg).apply(offset)) * scale + size * 0.5;
}

Vec2 GuiCamera::world(Vec2 pixel) const {
    const auto offset = (pixel - size * 0.5) * (1. / scale);
    return (theta_deg == 0 ? offset : Rotation(-theta_deg).apply(offset)) + center;
}

Vec2 GuiCamera::rotated_size(Vec2 extent) const {
    const Rotation r(theta_deg);
    return {std::abs(r.c) * extent.x + std::abs(r.s) * extent.y,
            std::abs(r.s) * extent.x + std::abs(r.c) * extent.y};
}

std::vector<GuiCamera::Line> GuiCamera::grid(double pitch) const {
    std::vector<Line> lines;
    if (!(pitch > 0 && scale > 0)) return lines;
    // Bound all four inverse-projected corners. Keep the grid on world multiples.
    const Vec2 half = rotated_size(size) * (0.5 / scale);
    const auto lo = center - half, hi = center + half;
    while (std::max(half.x, half.y) / pitch > 100) pitch *= 2;
    for (int i = 0; i <= 200; ++i) {
        const double x = (std::ceil(lo.x / pitch) + i) * pitch;
        const double y = (std::ceil(lo.y / pitch) + i) * pitch;
        if (x > hi.x && y > hi.y) break;
        if (x <= hi.x) lines.push_back({screen({x, lo.y}), screen({x, hi.y})});
        if (y <= hi.y) lines.push_back({screen({lo.x, y}), screen({hi.x, y})});
    }
    return lines;
}

double GuiCamera::measure(Vec2 start, Vec2 end) const {
    return norm(world(end) - world(start));
}

void GuiPcb::rotate_to(double degrees) {
    if (!std::isfinite(degrees)) throw std::invalid_argument("Use a finite angle.");
    camera_.theta_deg = std::remainder(degrees, 360.);
    if (fit_) fit();
}
}  // namespace kr
