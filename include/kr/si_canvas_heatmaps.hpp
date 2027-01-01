// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace kr::si_canvas {

using Nm = std::int64_t;
struct Point {
    Nm x_nm, y_nm;
    int layer;
    Nm z_nm = 0;
    bool operator==(const Point&) const = default;
};
struct Center {
    Nm x_nm, y_nm;
    bool clockwise = false;
};

// One ordered, connected path per selection. Split at width, stackup,
// current and layer changes. Use one vertical span per adjacent layer pair.
// Planar coordinates are Cartesian. An arc is a directed circular sweep.
struct ReferenceGap {
    double lo, hi, alternate_height_um; // fractions of this span only
};
struct Span {
    Point from, to;
    std::optional<Center> arc = {};
    double width_um = 150; // finished drill for a via
    double copper_um = 35; // wall plating for a via
    double height_um = 100, er = 4;
    bool stripline = false;
    double gap_um = 150;                       // differential edge gap
    double current_a = 0;                      // signed along path
    std::optional<double> solved_drop_mv = {}; // full span, overrides I*R
    std::vector<ReferenceGap> gaps{};
};

struct XY {
    Nm x_nm, y_nm;
};
struct Void {
    int layer;                  // affected signal layer
    std::vector<XY> outline;    // simple polygon, implicitly closed
    double alternate_height_um; // distance to next intact reference
    Void(int layer, Nm left, Nm bottom, Nm right, Nm top, double height_um);
    Void(int layer, std::vector<XY> polygon, double height_um);
};
struct Aggressor {
    Span run;
    double edge_ps = 100, swing_mv = 1000;
};
enum class Field { Z0Deviation, ZdiffDeviation, NextMv, FextMv, NextDb, FextDb, DropMv, ReturnPath };
enum class Palette { Viridis, Cividis, OkabeItoDiverging };
struct Options {
    Field field = Field::Z0Deviation;
    Palette palette = Palette::Viridis;
    double target_ohm = 50, target_diff_ohm = 100;
    double step_mm = 0.25; // maximum display step; independent of physical integration
    double resistivity_ohm_m = 1.724e-8;
    std::optional<std::array<double, 2>> range = {}; // otherwise actual extrema
};

struct Cursor {
    Point board;
    double mm, ps; // cumulative length and one-way flight time
    std::size_t span;
    bool operator==(const Cursor&) const = default;
};
struct Values {
    double z0_deviation, zdiff_deviation;
    double next_mv, fext_mv, next_db, fext_db; // peak per victim, dB floor -240
    double drop_mv, severity;
    double get(Field field) const;
    bool operator==(const Values&) const = default;
};
using Rgb = std::array<std::uint8_t, 3>;
Rgb ramp_color(Palette palette, double fraction);
struct Vertex {
    Cursor cursor;
    Values values;
    Rgb color;
    bool operator==(const Vertex&) const = default;
};
struct Segment {
    Vertex begin, end; // duplicate boundary vertices preserve real discontinuities
    bool operator==(const Segment&) const = default;
};
struct Tick {
    double value;
    Rgb color;
    bool operator==(const Tick&) const = default;
};

// Quasi-static screening estimates, not a field-solver signoff. Invalid
// geometry or electrical inputs throw std::invalid_argument. Input order
// resolves exact projection ties. A board click snaps to the centerline.
class Heatmap {
  public:
    Heatmap(std::vector<Span> route, const std::vector<Void>& voids = {},
            const std::vector<Aggressor>& aggressors = {}, Options options = {}, unsigned threads = 1);
    const std::vector<Segment>& segments() const { return segments_; }
    const std::array<Tick, 5>& legend() const { return legend_; }
    void recolor(Field field, Palette palette, std::optional<std::array<double, 2>> range = {});

    std::optional<Cursor> at_mm(double mm) const;
    std::optional<Cursor> at_ps(double ps) const;
    std::optional<Cursor> pick(Nm x_nm, Nm y_nm, int layer) const;
    std::optional<Cursor> pick_3d(Point point) const;

  private:
    std::optional<Cursor> locate(double value, bool time) const;
    std::optional<Cursor> project(Point point, bool spatial) const;
    std::vector<Span> route_;
    std::vector<double> starts_;
    std::vector<Segment> segments_;
    std::array<Tick, 5> legend_{};
};

} // namespace kr::si_canvas
