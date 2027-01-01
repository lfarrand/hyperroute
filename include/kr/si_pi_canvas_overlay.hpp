// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/em3d_contract.hpp"
#include "kr/si_canvas_heatmaps.hpp"

namespace kr::si_canvas {

struct Revision {
    std::uint64_t board, route, planes;
    bool operator==(const Revision&) const = default;
};

struct Excitation {
    std::string reference_net = "GND";
    double current_a = 1, swing_mv = 1000;
    double pair_gap_um = 150; // hypothetical pair for a single-ended trace
};

using Rgba = std::array<std::uint8_t, 4>;
struct ColorLegend {
    Field field;
    Palette palette;
    std::string_view unit;
    std::array<Tick, 5> ticks;
    Rgba gap_marker{213, 94, 0, 255}; // Okabe-Ito vermilion
    bool operator==(const ColorLegend&) const = default;
};

struct Attribute {
    Vec2 um;
    double echo_ps;
    Values values;
    Rgba rgba;
};
struct Stroke {
    Attribute begin, end;
    std::size_t trace;
    bool gap() const { return begin.values.severity > 0; }
};
struct Probe {
    std::size_t stroke;
    TdrPoint point;
    double echo_ps;
    Em3dCutout region;
};

// One immutable board and inspector per revision. The host changes the stamp
// before it replaces either input. All lengths on the canvas are in um.
class Overlay {
public:
    bool refresh(Revision, const KiCadPcb&, const TdrInspector&, const Excitation& = {}, unsigned threads = 1);
    void recolor(Field, Palette);
    const auto& strokes() const { return strokes_; }
    const auto& legend() const { return legend_; }
    const auto& traces() const { return traces_; }
    std::optional<Revision> revision() const { return revision_; }

    // Select by drawn stroke, including subpixel markers. Never snap time to a sample.
    Probe pick(std::size_t index, Vec2 um) const;
    std::optional<Probe> at_echo(double echo_ps) const;

private:
    std::optional<Revision> revision_;
    ColorLegend legend_{};
    std::vector<TdrTrace> traces_;
    std::vector<Stroke> strokes_;
    Probe probe(std::size_t index, double fraction, double time) const;
};

} // namespace kr::si_canvas
