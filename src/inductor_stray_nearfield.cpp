// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/inductor_stray_nearfield.hpp"
#include "kr/portable_from_chars.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace kr {
namespace {
bool positive(double x) {
    return std::isfinite(x) && x > 0;
}
bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}
} // namespace
std::optional<double> reference_mutual_h(InductorConstruction c) {
    constexpr double nh[] = {4.0329, 2.0645, 0.9518, 0.5509, 0.4595, 0.4478, 0.3634, 0.2381, 0.0507, 0.0194};
    const auto i = static_cast<std::size_t>(c);
    if (i >= std::size(nh)) return std::nullopt;
    return nh[i] * 1e-9;
}
std::optional<double> magnetic_pickup_v(double m, double slew) {
    const double voltage = -m * slew;
    if (!std::isfinite(voltage)) return std::nullopt;
    return voltage;
}
BeadAudit audit_bead(std::span<const BeadPoint> curve, double dc, double rated, double cap, double esr) {
    BeadAudit r;
    if (!nonnegative(dc) || !positive(rated) || !positive(cap) || !nonnegative(esr)) return r;
    r.needs_bias_curve = dc > 0.2 * rated;
    std::size_t matched = 0, loaded = 0;
    for (const auto& p : curve) {
        if (!positive(p.hz) || !nonnegative(p.dc_a) || !nonnegative(p.impedance_ohm.real()) ||
            !positive(std::abs(p.impedance_ohm)))
            return r;
        if (p.dc_a == dc) ++loaded;
        if (p.dc_a != 0) continue;
        const BeadPoint* biased = nullptr;
        int baseline = 0;
        for (const auto& q : curve)
            if (q.hz == p.hz) {
                if (q.dc_a == 0) ++baseline;
                if (q.dc_a == dc) biased = &q;
            }
        if (!biased || baseline != 1) return r;
        ++matched;
        const std::complex<double> zc(esr, -1 / (2 * std::numbers::pi * p.hz * cap));
        const double gain = std::abs(zc / (biased->impedance_ohm + zc));
        if (!positive(gain)) return r;
        const double db = 20 * std::log10(gain);
        if (matched == 1 || db > r.peak_db) {
            r.peak_db = db;
            r.peak_hz = p.hz;
        }
        r.worst_loss_fraction =
            std::max(r.worst_loss_fraction, 1 - std::abs(biased->impedance_ohm) / std::abs(p.impedance_ohm));
    }
    if (!matched || matched != loaded) return r;
    r.assessed = true;
    r.needs_bias_curve = false;
    r.peaking = r.peak_db > 3;
    return r;
}
std::optional<SpiralAudit> audit_spiral(std::optional<bool> plane, double free_h, double installed_h) {
    if (!plane || !positive(free_h) || !positive(installed_h) || !positive(installed_h / free_h))
        return std::nullopt;
    return SpiralAudit{*plane ? "rf_power.spiral_plane_inductance_collapse" : "", 1 - installed_h / free_h};
}

std::optional<ScanComparison> compare_nearfield(std::string_view csv, const ProbeRegistration& p,
                                                const EmFieldBundle& b, std::string_view id,
                                                const EmFieldKey& key) {
    // Resolve both objects inside the revision-bearing bundle. A matching
    // frequency alone cannot identify the board, pose or run.
    const EmFieldPlane* selected = nullptr;
    for (const auto& item : b.planes)
        if (item.id == id) {
            if (selected || id.empty()) return std::nullopt;
            selected = &item;
        }
    if (!selected) return std::nullopt;
    const auto& plane = *selected;
    const EmFieldGrid* slice = nullptr;
    for (const auto& item : plane.grids)
        if (item.key == key) {
            if (slice) return std::nullopt;
            slice = &item;
        }
    if (!slice) return std::nullopt;
    const auto& grid = *slice;
    if (p.revision.empty() || p.revision != b.board_sha256 || p.axis != "Z" ||
        plane.quantity != EmFieldQuantity::Bz || b.coordinate_handedness != EmFieldBundle::kTransform ||
        !nonnegative(p.height_mm) || p.height_mm != plane.z_elevation_mm || !positive(p.frequency_hz) ||
        p.frequency_hz != b.frequency_hz || p.frequency_hz != grid.key.frequency_hz || !positive(p.rbw_hz) ||
        !positive(p.aperture_mm) || !nonnegative(p.floor) || !positive(plane.pitch_mm) || !plane.width ||
        !plane.height || grid.magnitudes.size() != static_cast<std::size_t>(plane.width) * plane.height)
        return std::nullopt;
    ScanComparison out;
    out.absolute = p.calibrated && !p.magnitude_only;
    const double angle = p.angle_deg * (std::numbers::pi / 180);
    const Vec2 u{std::cos(angle), std::sin(angle)}, v{-u.y, u.x};
    double max_sample = -1, max_sim = -1;
    while (!csv.empty()) {
        const auto end = csv.find('\n');
        auto row = csv.substr(0, end);
        csv.remove_prefix(end == csv.npos ? csv.size() : end + 1);
        if (row.ends_with('\r')) row.remove_suffix(1);
        double data[3];
        for (int k = 0; k < 3; ++k) {
            const auto comma = row.find(',');
            if (row.empty() || (comma == row.npos) != (k == 2)) return std::nullopt;
            const auto field = row.substr(0, comma);
            auto [ptr, ec] = kr::from_chars_double(field.data(), field.data() + field.size(), data[k]);
            if (ec != std::errc{} || ptr != field.data() + field.size() || !std::isfinite(data[k]))
                return std::nullopt;
            row.remove_prefix(field.size() + (k != 2));
        }
        const Vec2 xy = p.offset_mm + u * data[0] + v * data[1];
        const Vec2 cell = (xy - plane.first_center_mm) * (1 / plane.pitch_mm);
        const double radius = p.aperture_mm / 2 / plane.pitch_mm;
        if (!(cell.x >= -0.5 && cell.y >= -0.5 && cell.x < plane.width - 0.5 &&
              cell.y < plane.height - 0.5) ||
            !positive(radius))
            return std::nullopt;
        // Circular aperture, uniform response. Sub-cell probes use the nearest cell.
        double sum = 0;
        std::size_t count = 0;
        const auto first = [&](double center) {
            return static_cast<std::size_t>(std::max(0., std::floor(center - radius)));
        };
        const auto last = [&](double center, double size) {
            return static_cast<std::size_t>(std::min(size, std::ceil(center + radius) + 1));
        };
        for (std::size_t y = first(cell.y); y < last(cell.y, plane.height); ++y)
            for (std::size_t x = first(cell.x); x < last(cell.x, plane.width); ++x) {
                if (radius < 0.5 ? (x != std::floor(cell.x + 0.5) || y != std::floor(cell.y + 0.5))
                                 : std::hypot(x - cell.x, y - cell.y) > radius)
                    continue;
                const double value = grid.magnitudes[y * plane.width + x];
                if (!nonnegative(value)) return std::nullopt;
                sum += value;
                ++count;
            }
        if (!count) return std::nullopt;
        const double measured = std::abs(data[2]), simulated = sum / count;
        const bool visible = measured > p.floor;
        ProbeResidual sample{xy, measured, simulated, std::nullopt};
        if (out.absolute && visible) sample.residual = measured - simulated;
        if (visible && measured > max_sample) {
            max_sample = measured;
            out.measured_peak_mm = xy;
        }
        if (simulated > max_sim) {
            max_sim = simulated;
            out.simulated_peak_mm = xy;
        }
        out.samples.push_back(sample);
    }
    if (max_sample < 0 || max_sim <= 0) return std::nullopt;
    return out;
}
} // namespace kr
