// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/inductor_stray_field_audit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <utility>

#include "kr/portable_from_chars.hpp"
#include "strict_json.hpp"

namespace kr {

std::optional<InductorPickup> screen_inductor_pickup(InductorConstruction build, double slew_a_per_s,
                                                    bool reverse_loop, std::optional<double> cutout_mutual_h) {
    const auto reference = reference_mutual_h(build);
    if (!reference) return std::nullopt;
    const double mutual = cutout_mutual_h.value_or(*reference) * (reverse_loop ? -1 : 1);
    const auto voltage = magnetic_pickup_v(mutual, slew_a_per_s);
    if (!voltage) return std::nullopt;
    return InductorPickup{mutual, *voltage, cutout_mutual_h.has_value()};
}

namespace {

bool finite_point(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

// Test the two box axes and the normal to the edge. Contact at the rim
// leaves the interior of the footprint clear.
bool crosses_interior(Vec2 a, Vec2 b, Box box) {
    if (std::max(a.x, b.x) <= box.x0 || std::min(a.x, b.x) >= box.x1 ||
        std::max(a.y, b.y) <= box.y0 || std::min(a.y, b.y) >= box.y1)
        return false;
    const Vec2 d = b - a;
    const Vec2 center{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
    const double reach = std::abs(d.x) * (box.y1 - box.y0) + std::abs(d.y) * (box.x1 - box.x0);
    return 2 * std::abs(cross(d, center - a)) < reach;
}

bool clear_boundary(const std::vector<Vec2>& ring, Box box) {
    if (ring.size() < 3) return false;
    double area = 0;
    Vec2 previous = ring.back();
    for (Vec2 point : ring) {
        if (!finite_point(point) || crosses_interior(previous, point, box)) return false;
        area += cross(previous - ring.front(), point - ring.front());
        previous = point;
    }
    return std::isfinite(area) && area != 0;
}

std::string_view take_line(std::string_view& table) {
    const auto end = table.find('\n');
    auto line = table.substr(0, end);
    table.remove_prefix(end == table.npos ? table.size() : end + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    return line;
}

std::optional<ProbeRegistration> registration(std::string_view line) {
    using Json = detail::JsonValue;
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(line).parse(root, error) || root.obj_val.size() != 11)
        return std::nullopt;
    const auto get = [&](const char* name, Json::Kind kind) -> const Json* {
        auto it = root.obj_val.find(name);
        if (it == root.obj_val.end() || it->second.kind != kind) return nullptr;
        return &it->second;
    };
    const auto* revision = get("revision", Json::Kind::String);
    const auto* axis = get("axis", Json::Kind::String);
    const auto* calibrated = get("calibrated", Json::Kind::Bool);
    if (!revision || !axis || !calibrated) return std::nullopt;
    ProbeRegistration p{};
    p.revision = revision->str_val;
    p.axis = axis->str_val;
    p.calibrated = calibrated->bool_val;
    const auto read = [&](const char* name, double& value) {
        const auto* field = get(name, Json::Kind::Number);
        if (!field) return false;
        value = field->num_val;
        return true;
    };
    if (!read("height_mm", p.height_mm) || !read("aperture_mm", p.aperture_mm) ||
        !read("rbw_hz", p.rbw_hz) || !read("frequency_hz", p.frequency_hz) || !read("floor", p.floor) ||
        !read("x_mm", p.offset_mm.x) || !read("y_mm", p.offset_mm.y) || !read("angle_deg", p.angle_deg))
        return std::nullopt;
    return p;
}

bool read_row(std::string_view row, std::span<double> fields) {
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const auto comma = row.find(',');
        const bool last = i + 1 == fields.size();
        if (row.empty() || (comma == row.npos) != last) return false;
        const auto field = row.substr(0, comma);
        const auto end = field.data() + field.size();
        const auto [ptr, ec] = from_chars_double(field.data(), end, fields[i]);
        if (ec != std::errc{} || ptr != end || !std::isfinite(fields[i])) return false;
        row.remove_prefix(field.size() + !last);
    }
    return true;
}

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}

// Use the average of the cell centers in a circular aperture.
// A probe smaller than a cell uses the nearest cell.
std::optional<double> probe_average(const EmFieldPlane& plane, const EmFieldGrid& grid, Vec2 xy,
                                    double radius) {
    const Vec2 cell = (xy - plane.first_center_mm) * (1 / plane.pitch_mm);
    if (!(cell.x >= -0.5 && cell.y >= -0.5 && cell.x < plane.width - 0.5 && cell.y < plane.height - 0.5))
        return std::nullopt;
    const auto first = [&](double center) {
        return static_cast<std::size_t>(std::max(0., std::floor(center - radius)));
    };
    const auto last = [&](double center, double size) {
        return static_cast<std::size_t>(std::min(size, std::ceil(center + radius) + 1));
    };
    double sum = 0;
    std::size_t count = 0;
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
    return sum / count;
}

enum class Columns { Signed, Magnitude, IQ };

std::optional<ScanComparison> compare_rows(std::string_view csv, Columns columns, const ProbeRegistration& p,
                                           const EmFieldBundle& b, std::string_view id, const EmFieldKey& key) {
    // Resolve the plane and grid in the same board revision.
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
    if (!slice || key.run_id.empty() || key.pose_id.empty()) return std::nullopt;
    const auto& grid = *slice;
    if (p.revision.empty() || p.revision != b.board_sha256 || p.axis != "Z" ||
        plane.side != EmFieldSide::Stationary || plane.quantity != EmFieldQuantity::Bz ||
        b.coordinate_handedness != EmFieldBundle::kTransform || !finite_point(p.offset_mm) ||
        !std::isfinite(p.angle_deg) || !nonnegative(p.height_mm) || p.height_mm != plane.z_elevation_mm ||
        !positive(p.frequency_hz) || p.frequency_hz != b.frequency_hz || p.frequency_hz != key.frequency_hz ||
        !positive(p.rbw_hz) || !positive(p.aperture_mm) || !nonnegative(p.floor) || !positive(plane.pitch_mm) ||
        !plane.width || !plane.height || grid.magnitudes.size() != std::uint64_t(plane.width) * plane.height)
        return std::nullopt;
    const double radius = p.aperture_mm / 2 / plane.pitch_mm;
    if (!positive(radius)) return std::nullopt;
    ScanComparison out;
    out.absolute = p.calibrated && !p.magnitude_only && columns != Columns::Magnitude;
    const Vec2 u = rotate({1, 0}, p.angle_deg), v{-u.y, u.x};
    double max_sample = -1, max_sim = -1;
    while (!csv.empty()) {
        std::array<double, 4> data{};
        if (!read_row(take_line(csv), std::span(data).first(columns == Columns::IQ ? 4 : 3)))
            return std::nullopt;
        if (columns == Columns::Magnitude && data[2] < 0) return std::nullopt;
        const double measured = std::hypot(data[2], data[3]);
        const Vec2 xy = p.offset_mm + u * data[0] + v * data[1];
        const auto simulated = probe_average(plane, grid, xy, radius);
        if (!simulated || !std::isfinite(measured)) return std::nullopt;
        const bool visible = measured > p.floor;
        ProbeResidual sample{xy, measured, *simulated, std::nullopt};
        if (out.absolute && visible) sample.residual = measured - *simulated;
        if (visible && measured > max_sample) {
            max_sample = measured;
            out.measured_peak_mm = xy;
        }
        if (*simulated > max_sim) {
            max_sim = *simulated;
            out.simulated_peak_mm = xy;
        }
        out.samples.push_back(sample);
    }
    if (max_sample < 0 || max_sim <= 0) return std::nullopt;
    return out;
}

}  // namespace

BeadAudit audit_bead(std::span<const BeadPoint> curve, double dc, double thermal, double cap, double esr) {
    if (!nonnegative(dc) || !positive(thermal)) return {};
    BeadAudit incomplete;
    incomplete.needs_bias_curve = dc > 0.2 * thermal;

    // Match exact bias and frequency pairs before calculating any result.
    // A tie in peak gain selects the lowest frequency.
    std::map<double, std::complex<double>> zero, biased;
    for (const auto& p : curve) {
        if (!positive(p.hz) || !nonnegative(p.dc_a) || !nonnegative(p.impedance_ohm.real()) ||
            !positive(std::abs(p.impedance_ohm)))
            return incomplete;
        if (p.dc_a == 0 && !zero.emplace(p.hz, p.impedance_ohm).second) return incomplete;
        if (p.dc_a == dc && !biased.emplace(p.hz, p.impedance_ohm).second) return incomplete;
    }
    if (zero.empty() || zero.size() != biased.size()) return incomplete;
    for (const auto& entry : zero)
        if (!biased.contains(entry.first)) return incomplete;

    if (!positive(cap) || !nonnegative(esr)) return {};
    BeadAudit result;
    for (const auto& [hz, unloaded] : zero) {
        const auto z = biased.at(hz);
        const double reactance = 1 / (2 * std::numbers::pi * hz * cap);
        if (!positive(reactance)) return {};
        const std::complex<double> zc(esr, -reactance);
        const double gain = std::abs(zc / (z + zc));
        if (!positive(gain)) return {};
        const double db = 20 * std::log10(gain);
        if (result.peak_hz == 0 || db > result.peak_db) {
            result.peak_db = db;
            result.peak_hz = hz;
        }
        result.worst_loss_fraction = std::max(result.worst_loss_fraction, 1 - std::abs(z) / std::abs(unloaded));
    }
    result.assessed = true;
    result.peaking = result.peak_db > 3;
    return result;
}

std::optional<SpiralAudit> audit_spiral_plane(Box box, const Plane& plane) {
    if (!valid_length_um(box.x1 - box.x0) || !valid_length_um(box.y1 - box.y0) ||
        box.x0 == box.x1 || box.y0 == box.y1 || !clear_boundary(plane.outline, box))
        return std::nullopt;
    for (const auto& window : plane.windows)
        if (!clear_boundary(window, box)) return std::nullopt;
    // With no boundary in the footprint, the center represents the whole area.
    const Vec2 center{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2};
    const bool intact = point_in_polygon(center, plane.outline, plane.windows);
    // Use the Note 36 loss only as a reference for an intact plane.
    return audit_spiral(intact, 4.7e-6, intact ? 0.34e-6 : 4.7e-6);
}

std::optional<ScanComparison> compare_nearfield(std::string_view csv, const ProbeRegistration& p,
                                                const EmFieldBundle& b, std::string_view id,
                                                const EmFieldKey& key) {
    return compare_rows(csv, p.magnitude_only ? Columns::Magnitude : Columns::Signed, p, b, id, key);
}

std::optional<RegisteredProbeScan> import_nearfield_scan(std::string_view table, const EmFieldBundle& bundle,
                                                        std::string_view plane_id, const EmFieldKey& key) {
    auto p = registration(take_line(table));
    if (!p) return std::nullopt;
    const auto header = take_line(table);
    p->magnitude_only = header == "x_mm,y_mm,magnitude";
    if (!p->magnitude_only && header != "x_mm,y_mm,i,q") return std::nullopt;
    const auto columns = p->magnitude_only ? Columns::Magnitude : Columns::IQ;
    auto result = compare_rows(table, columns, *p, bundle, plane_id, key);
    if (!result) return std::nullopt;
    return RegisteredProbeScan{std::move(*p), std::move(*result)};
}

}  // namespace kr
