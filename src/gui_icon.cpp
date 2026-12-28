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

double dist_to_segment(double x, double y, double ax, double ay, double bx, double by) {
    const double dx = bx - ax;
    const double dy = by - ay;
    const double t = clamp01(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy));
    const double px = x - ax - t * dx;
    const double py = y - ay - t * dy;
    return std::sqrt(px * px + py * py);
}

}  // namespace

GuiIconRgba gui_render_app_icon_rgba(int size) {
    GuiIconRgba out;
    if (size <= 0) return out;
    out.width = size;
    out.height = size;
    out.pixels.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4u, 0u);

    constexpr double kBgR = 45.0, kBgG = 29.0, kBgB = 18.0;
    constexpr double kBorderR = 217.0, kBorderG = 119.0, kBorderB = 54.0;
    constexpr double kCopperR = 230.0, kCopperG = 132.0, kCopperB = 62.0;

    const double px = 1.0 / static_cast<double>(size);
    const double half = 0.46;
    const double rad = 0.20;
    const double border_w = std::max(0.052, 1.25 * px);
    const double trace_hw = std::max(0.048, 1.05 * px);
    const double pad_r = 0.145;
    const double hole_r = 0.056;

    std::size_t idx = 0;
    for (int j = 0; j < size; ++j) {
        const double y = (static_cast<double>(j) + 0.5) * px;
        const double qy = std::fabs(y - 0.5) - (half - rad);
        for (int i = 0; i < size; ++i) {
            const double x = (static_cast<double>(i) + 0.5) * px;
            const double qx = std::fabs(x - 0.5) - (half - rad);
            const double mx = qx > 0.0 ? qx : 0.0;
            const double my = qy > 0.0 ? qy : 0.0;
            const double inner = std::max(qx, qy);
            const double sdf_box = std::sqrt(mx * mx + my * my) + std::min(inner, 0.0) - rad;
            const double box_alpha = clamp01(0.5 - sdf_box / px);
            if (box_alpha <= 0.0) {
                idx += 4;
                continue;
            }

            const double border_t = clamp01((sdf_box + border_w) / px) * 0.85;
            const double d_trace = std::min({
                dist_to_segment(x, y, 0.26, 0.72, 0.46, 0.72),
                dist_to_segment(x, y, 0.46, 0.72, 0.56, 0.28),
                dist_to_segment(x, y, 0.56, 0.28, 0.75, 0.28),
            });
            double copper_t = clamp01((trace_hw - d_trace) / px + 0.5);
            double hole_t = 0.0;

            const double pads[2][2] = {{0.26, 0.72}, {0.75, 0.28}};
            for (const auto& pad : pads) {
                const double dist = std::hypot(x - pad[0], y - pad[1]);
                copper_t = std::max(copper_t, clamp01((pad_r - dist) / px + 0.5));
                hole_t = std::max(hole_t, clamp01((hole_r - dist) / px + 0.5));
            }
            copper_t *= (1.0 - hole_t);

            double r = kBgR * (1.0 - border_t) + kBorderR * border_t;
            double g = kBgG * (1.0 - border_t) + kBorderG * border_t;
            double b = kBgB * (1.0 - border_t) + kBorderB * border_t;

            r = r * (1.0 - copper_t) + kCopperR * copper_t;
            g = g * (1.0 - copper_t) + kCopperG * copper_t;
            b = b * (1.0 - copper_t) + kCopperB * copper_t;

            out.pixels[idx + 0] = static_cast<std::uint8_t>(r + 0.5);
            out.pixels[idx + 1] = static_cast<std::uint8_t>(g + 0.5);
            out.pixels[idx + 2] = static_cast<std::uint8_t>(b + 0.5);
            out.pixels[idx + 3] = static_cast<std::uint8_t>(box_alpha * 255.0 + 0.5);
            idx += 4;
        }
    }
    return out;
}

}  // namespace kr
