// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace kr::field {
using Vec = std::array<double, 3>;

// Right-handed SI quadrature data. Coincident traces from different domains
// are independent samples throughout the graph, including at a cut.
struct Sample {
    Vec position{};
    std::uint32_t domain = 0;
    double weight = 1, scalar = 0;
    Vec E{}, J{}, u{}, q{}, H{}, B{};
    bool operator==(const Sample&) const = default;
};
struct Bounds {
    Vec low, high;
};
struct Dataset {
    std::vector<Sample> samples;
    // Supply the physical extent for cell-centred rules. Otherwise the
    // envelope of the sample coordinates is used for overlap checks.
    std::optional<Bounds> extent = {};
};
enum class Operation {
    solution,
    mirror,
    revolve,
    periodic_array,
    difference_join,
    cutplane,
    cutline,
    cutpoint
};
struct Node {
    Operation op = Operation::solution;
    std::vector<std::size_t> inputs{};
    Dataset source{};
    // Mirror plane and cut plane normal, or free coordinate of a cut line.
    std::size_t axis = 0;
    Vec origin{};           // plane/line/point location or periodic translation
    int parity = 1;         // symmetry multiplier in addition to polar/axial reflection
    std::size_t copies = 1; // includes original
    double tolerance = 0;
};

// Node indices may refer forward. Revolve integrates an x=r>0, y=0 meridian
// about +Z with area weights. Cuts select samples within tolerance and are
// terminal. Invalid contracts (including cycles) throw std::invalid_argument.
Dataset evaluate(std::span<const Node> graph, std::size_t output);

struct SweepPoint {
    double parameter = 0;
    std::vector<double> scalars;
    std::vector<std::complex<double>> s_parameters;
};
struct PlotEvent {
    enum class Kind { step, residual } kind;
    std::size_t step, iteration;
    double residual;
};

// Steps arrive in order, with a fixed quadrature layout size. The field
// budget in MiB covers Sample payload only. Reserve slots in priority order
// (pins, endpoints, stride), ascending step within each class.
class Sweep {
public:
    Sweep(std::size_t steps, std::size_t samples_per_step, std::size_t max_field_mb,
          std::set<std::size_t> pins, std::size_t stride);
    void residual(double value);
    void append(SweepPoint point, std::span<const Sample> fields);
    const auto& points() const { return points_; }
    const auto& volumes() const { return volumes_; }
    std::size_t field_bytes() const { return volumes_.size() * width_ * sizeof(Sample); }
    // Cursor is the number of events already consumed. View valid until next write.
    std::span<const PlotEvent> events(std::size_t cursor = 0) const;

private:
    std::size_t steps_, width_, iteration_ = 0;
    std::set<std::size_t> selected_;
    std::vector<SweepPoint> points_;
    std::map<std::size_t, std::vector<Sample>> volumes_;
    std::vector<PlotEvent> events_;
};

using Mode = std::vector<std::complex<double>>;
// Maximum total modal assurance criterion (MAC). Result[i] is the index
// in current continuing branch i in previous, independent of eigenvalue order.
std::vector<std::size_t> track_modes(std::span<const Mode> previous, std::span<const Mode> current);

} // namespace kr::field
