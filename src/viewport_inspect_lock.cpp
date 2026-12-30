// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/viewport_inspect_lock.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr::inspect {
namespace {
bool write_action(Action a) {
    return a == Action::Edit || a == Action::Save || a == Action::Restore || a == Action::Undo ||
           a == Action::Redo;
}

std::int64_t rounded(double nm) {
    if (!(nm >= -0x1p63 && nm < 0x1p63)) throw std::out_of_range("World coordinate outside nm range");
    return std::llround(nm);
}
} // namespace

void ProjectLock::set_view_only(bool enabled) {
    std::lock_guard guard(mutex_);
    locked_ = enabled;
}

bool ProjectLock::view_only() const {
    std::lock_guard guard(mutex_);
    return locked_;
}

Decision ProjectLock::check(Source source, Action a) const {
    switch (a) {
    case Action::Pan:
    case Action::Zoom:
    case Action::Probe:
    case Action::Measure:
    case Action::InspectDrc:
    case Action::ViewHistory:
    case Action::Rotate:
        return {source, a, Code::Allowed};
    default:
        if (view_only()) return {source, a, Code::ReadOnlyLocked};
        return {source, a, write_action(a) ? Code::Allowed : Code::UnknownAction};
    }
}

Decision ProjectLock::mutate(Source source, Action a, const std::function<void()>& write) const {
    std::lock_guard guard(mutex_);
    if (locked_) return {source, a, Code::ReadOnlyLocked};
    if (!write_action(a)) return {source, a, Code::UnknownAction};
    write();
    return {source, a, Code::Allowed};
}

Viewport::Viewport(Point center, Pixel origin, double pixels_per_mm, double theta_deg)
    : center_(center), origin_(origin), scale_(pixels_per_mm / 1e6) {
    if (!std::isfinite(scale_) || scale_ <= 0 || !std::isfinite(origin.x) || !std::isfinite(origin.y))
        throw std::invalid_argument("Invalid camera");
    rotate_to(theta_deg);
}

void Viewport::rotate_to(double theta_deg) {
    if (!std::isfinite(theta_deg)) throw std::invalid_argument("Invalid angle");
    angle_ = std::remainder(theta_deg, 360.);
    if (angle_ < 0) angle_ += 360.;
    const double radians = angle_ * std::numbers::pi / 180;
    cosine_ = angle_ == 90 || angle_ == 270 ? 0 : std::cos(radians);
    sine_ = angle_ == 0 || angle_ == 180 ? 0 : std::sin(radians);
}

Pixel Viewport::world_to_screen(Point p) const {
    const double x = double(p.x) - center_.x, y = double(p.y) - center_.y;
    return {origin_.x + scale_ * (cosine_ * x - sine_ * y), origin_.y + scale_ * (sine_ * x + cosine_ * y)};
}

Point Viewport::screen_to_world(Pixel p) const {
    const double x = (p.x - origin_.x) / scale_, y = (p.y - origin_.y) / scale_;
    return {rounded(center_.x + cosine_ * x + sine_ * y), rounded(center_.y - sine_ * x + cosine_ * y)};
}

Point Viewport::snap_grid(Pixel p, std::int64_t pitch) const {
    if (pitch <= 0) throw std::invalid_argument("Invalid grid pitch");
    const auto world = screen_to_world(p);
    auto snap = [pitch](double n) { return rounded(std::round(n / pitch) * pitch); };
    return {snap(static_cast<double>(world.x)), snap(static_cast<double>(world.y))};
}

double Viewport::ruler_mm(Pixel start, Pixel end) const {
    auto a = screen_to_world(start), b = screen_to_world(end);
    return std::hypot(double(a.x) - b.x, double(a.y) - b.y) / 1e6;
}

std::optional<std::size_t> Viewport::pick_rotated(Pixel p, std::span<const Target> targets,
                                                  double tolerance_px) const {
    if (!std::isfinite(tolerance_px) || tolerance_px < 0)
        throw std::invalid_argument("Invalid pick tolerance");
    const Point w = screen_to_world(p);
    double best = tolerance_px / scale_;
    std::optional<std::size_t> hit;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto& [a, b, radius] = targets[i];
        if (radius < 0 || !std::isfinite(radius)) throw std::invalid_argument("Invalid radius");
        const double dx = double(b.x) - a.x, dy = double(b.y) - a.y;
        const double x = double(w.x) - a.x, y = double(w.y) - a.y;
        const double length2 = dx * dx + dy * dy;
        const double t = length2 ? std::clamp((x * dx + y * dy) / length2, 0., 1.) : 0.;
        const double distance = std::max(0., std::hypot(x - t * dx, y - t * dy) - radius);
        if (distance < best || (!hit && distance == best)) {
            hit = i;
            best = distance;
        }
    }
    return hit;
}
} // namespace kr::inspect
