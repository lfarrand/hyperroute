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

namespace kr {
struct EmFieldRecord;
struct FieldMesh;
struct FdtdResult;
struct RfHeatResult;
namespace eigenmode { struct Mode; }
namespace fem {
struct Mesh;
struct State;
struct Uptake;
}
namespace mqs {
struct Mesh;
struct Report;
}
namespace thermal_nl {
struct Mesh;
struct Solution;
}
} // namespace kr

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
    bool operator==(const Bounds&) const = default;
};
struct Dataset {
    std::vector<Sample> samples;
    // Supply the physical extent for cell-centred rules. Otherwise the
    // envelope of the sample coordinates is used for overlap checks.
    std::optional<Bounds> extent = {};
    bool has_j = true; // A missing current channel must not enter a difference as zero.
    void include(Vec point); // Extend the physical bounds.
    void validate(); // Validate the samples and set an omitted extent.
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
    int parity = 1;         // mirror multiplier or phase sign per repeated angular sector
    std::size_t copies = 1; // includes original
    double tolerance = 0;
};

// Node indices may refer forward. Revolve integrates an x=r>0, y=0 meridian
// about +Z with area weights. Cuts select samples within tolerance and are
// terminal. Invalid contracts (including cycles) throw std::invalid_argument.
Dataset evaluate(std::span<const Node> graph, std::size_t output);

// Supply material IDs in cell order. Empty probes select cell centroids.
// Use separate local probes to retain both traces of a shared face.
enum class Part { real, imaginary };
struct Probe {
    std::size_t cell;
    Vec local;
    double weight;
};
using Domains = std::span<const std::uint32_t>;
Dataset from_em(const EmFieldRecord&, Domains, Part, std::span<const Probe> probes = {});
Dataset from_fdtd(const FieldMesh&, const FdtdResult&, Domains);
Dataset from_rf_heat(const RfHeatResult&, Domains, std::span<const double> volumes_m3);
Dataset from_thermal(const thermal_nl::Mesh&, const thermal_nl::Solution&, Domains);
Dataset from_mechanics(const fem::Mesh&, const fem::State&);
Dataset from_moisture(const fem::Mesh&, const fem::Uptake&);
Dataset from_mqs(const mqs::Mesh&, const mqs::Report&, Part);

struct SweepPoint {
    double parameter = 0;
    std::vector<double> scalars;
    std::vector<std::complex<double>> s_parameters;
};
struct PlotEvent {
    enum class Kind { step, residual } kind;
    std::size_t step, iteration;
    double residual;
    double parameter = 0; // step events only. Use step to read the scalar and S traces.
    bool retained = false;
    bool operator==(const PlotEvent&) const = default;
};

// Steps arrive in order, with a fixed quadrature layout size. The field
// budget in MiB covers Sample payload only. Reserve slots in priority order
// (pins, endpoints, stride), ascending step within each class.
class Sweep {
public:
    Sweep(std::size_t steps, std::size_t samples_per_step, std::size_t max_field_mb,
          std::set<std::size_t> pins, std::size_t stride);
    // Skip volume extraction on unselected steps. Submit an empty span there.
    bool wants_fields() const { return selected_.contains(points_.size()); }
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

// Use the complex electric field at the same ordered slice positions.
std::vector<std::size_t> track_eigenmodes(std::span<const eigenmode::Mode> previous,
                                          std::span<const eigenmode::Mode> current);

} // namespace kr::field
