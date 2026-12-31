// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>

namespace kr::inspect {

enum class Source { Gui, LocalMcp, Cli };
enum class Action {
    Pan,
    Zoom,
    Probe,
    Measure,
    InspectDrc,
    ViewHistory,
    Rotate,
    Edit,
    Save,
    Restore,
    Undo,
    Redo
};
enum class Code { Allowed, ReadOnlyLocked, UnknownAction };
struct Decision {
    Source source;
    Action action;
    Code code;
    explicit operator bool() const { return code == Code::Allowed; }
};

// Share one instance per open project. Route the entire write (including opening
// files) through mutate. Changing modes waits for an in-flight write to finish.
// Callbacks must not re-enter this guard.
class ProjectLock {
public:
    void set_view_only(bool enabled);
    bool view_only() const;
    Decision check(Source, Action) const;
    Decision mutate(Source, Action, const std::function<void()>& write) const;

private:
    mutable std::mutex mutex_;
    bool locked_ = false;
};

struct Point {
    std::int64_t x = 0, y = 0; // nm, positive Y down
    bool operator==(const Point&) const = default;
};
struct Pixel {
    double x = 0, y = 0;
};
struct Target {
    Point start, end; // use identical ends for a point
    double radius_nm = 0;
};

class Viewport {
public:
    Viewport(Point center = {}, Pixel origin = {}, double pixels_per_mm = 1, double theta_deg = 0);
    void rotate_to(double theta_deg);
    void reset_rotation() { rotate_to(0); }
    double theta_deg() const { return angle_; }
    Pixel world_to_screen(Point) const;
    Point screen_to_world(Pixel) const;
    // Grid intersections and ruler endpoints use the same transform as drawing.
    Point snap_grid(Pixel, std::int64_t pitch_nm) const;
    double ruler_mm(Pixel start, Pixel end) const;
    // Distance to the nearest stroke. Equal distances keep input order.
    std::optional<std::size_t> pick_rotated(Pixel, std::span<const Target>, double tolerance_px) const;

private:
    Point center_;
    Pixel origin_;
    double scale_, angle_, cosine_, sine_;
};

} // namespace kr::inspect
