// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/field_dataset_pipeline.hpp"

#include "kr/em3d_eigenmode.hpp"
#include "kr/em3d_electrothermal.hpp"
#include "kr/fdtd_cpu.hpp"
#include "kr/magnetics_mqs_fem.hpp"
#include "kr/moisture_hygro_fem.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr::field {
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

void grid(const std::vector<double>& axis) {
    require(axis.size() >= 2 && std::isfinite(axis.front()), "field.grid");
    for (std::size_t i = 1; i < axis.size(); ++i)
        require(std::isfinite(axis[i]) && axis[i] > axis[i - 1], "field.pitch");
}

Vec metres(Vec x, bool meridian) {
    if (meridian) x = {x[0], 0, x[1]};
    for (auto& v : x) v *= .001;
    return x;
}

// The mechanics solver stores displacement by node. The diffusion solver
// stores concentration by local node. Use the same shape functions for both.
Dataset simplex(const fem::Mesh& mesh, const fem::State* state, std::span<const double> concentration) {
    const bool meridian = mesh.mode == fem::Mode::axisymmetric;
    const auto corners = static_cast<std::size_t>(mesh.dim() + 1);
    if (state)
        require(state->displacement.size() == mesh.points.size(), "field.displacement");
    else
        require(concentration.size() == corners * mesh.cells.size(), "field.concentration");
    Dataset out;
    out.has_j = false;
    std::size_t sample = 0;
    for (std::size_t i = 0; i < mesh.cells.size(); ++i) {
        // Staged solves omit inactive cells.
        if (state && (sample == state->samples.size() || state->samples[sample].cell != i)) continue;
        const auto& e = mesh.cells[i];
        require(e.material <= std::numeric_limits<std::uint32_t>::max() &&
                    (state || e.nodes.size() == corners), "field.element");
        for (const auto& q : fem::detail::quadrature(mesh, e)) {
            if (state) {
                require(sample < state->samples.size() && state->samples[sample].cell == i &&
                            state->samples[sample].position == q.x, "field.state");
                ++sample;
            }
            Sample s;
            s.domain = static_cast<std::uint32_t>(e.material);
            s.position = metres(q.x, meridian);
            s.weight = q.dv * 1e-9;
            if (meridian) s.weight /= 2 * std::numbers::pi * s.position[0];
            for (std::size_t j = 0; j < e.nodes.size(); ++j) {
                if (state) {
                    const auto u = metres(state->displacement[e.nodes[j]], meridian);
                    for (int d = 0; d < 3; ++d) s.u[d] += q.n[j] * u[d];
                } else {
                    s.scalar += q.n[j] * concentration[i * corners + j] * 1e9;
                }
            }
            out.samples.push_back(s);
        }
        for (auto node : e.nodes) {
            auto x = metres(mesh.points[node], meridian);
            if (mesh.dim() == 2 && !meridian) x[2] = 0;
            out.include(x);
        }
    }
    require(!out.samples.empty() && (!state || sample == state->samples.size()), "field.inactive");
    if (mesh.dim() == 2 && !meridian) {
        out.extent->low[2] = -mesh.depth_mm * .0005;
        out.extent->high[2] = mesh.depth_mm * .0005;
    }
    out.validate();
    return out;
}
} // namespace

Dataset from_mechanics(const fem::Mesh& mesh, const fem::State& state) {
    return simplex(mesh, &state, {});
}

Dataset from_moisture(const fem::Mesh& mesh, const fem::Uptake& uptake) {
    return simplex(mesh, nullptr, uptake.concentration);
}

Dataset from_mqs(const mqs::Mesh& m, const mqs::Report& r, Part part) {
    require(r.status == mqs::Status::Solved && (part == Part::real || part == Part::imaginary),
            "field.mqs");
    grid(m.x_m);
    grid(m.y_m);
    const auto nx = m.x_m.size() - 1, ny = m.y_m.size() - 1;
    require(m.cells.size() == r.field.size() && m.cells.size() / nx == ny && m.cells.size() % nx == 0 &&
                (!m.axisymmetric || m.x_m.front() >= 0), "field.mqs_layout");
    auto component = [part](mqs::Phasor x) { return part == Part::real ? x.real() : x.imag(); };
    Dataset out;
    out.has_j = false;
    const auto axis = m.axisymmetric ? 2 : 1;
    for (std::size_t i = 0; i < m.cells.size(); ++i) {
        const auto x = i % nx, y = i / nx;
        Sample s;
        s.domain = m.cells[i].material;
        s.weight = (m.x_m[x + 1] - m.x_m[x]) * (m.y_m[y + 1] - m.y_m[y]);
        if (!m.axisymmetric) s.weight *= m.depth_m;
        s.position[0] = std::midpoint(m.x_m[x], m.x_m[x + 1]);
        s.position[axis] = std::midpoint(m.y_m[y], m.y_m[y + 1]);
        s.B[0] = component(r.field[i].x_t);
        s.B[axis] = component(r.field[i].y_t);
        out.samples.push_back(s);
    }
    for (auto [x, y] : {std::pair{m.x_m.front(), m.y_m.front()}, std::pair{m.x_m.back(), m.y_m.back()}})
        out.include(m.axisymmetric ? Vec{x, 0, y} : Vec{x, y, 0});
    if (!m.axisymmetric) {
        out.extent->low[2] = -m.depth_m / 2;
        out.extent->high[2] = m.depth_m / 2;
    }
    out.validate();
    return out;
}

Dataset from_fdtd(const FieldMesh& m, const FdtdResult& r, Domains ids) {
    require(m.pass && r.complete, "field.fdtd");
    const std::array axes{&m.x, &m.y, &m.z};
    auto nodes = r.fields.size(), cells = ids.size();
    for (auto axis : axes) {
        grid(*axis);
        require(nodes % axis->size() == 0 && cells % (axis->size() - 1) == 0, "field.fdtd_grid");
        nodes /= axis->size();
        cells /= axis->size() - 1;
    }
    require(nodes == 1 && cells == 1, "field.fdtd_size");
    const std::array<std::size_t, 3> stride{1, m.x.size(), m.x.size() * m.y.size()};
    // Rotate the two downward board axes into the field viewer frame.
    constexpr Vec sign{1, -1, -1};
    Dataset out;
    out.has_j = false;
    out.include({m.x.front() * 1e-6, -m.y.front() * 1e-6, -m.z.front() * 1e-6});
    out.include({m.x.back() * 1e-6, -m.y.back() * 1e-6, -m.z.back() * 1e-6});
    for (std::size_t z = 0; z + 1 < m.z.size(); ++z)
        for (std::size_t y = 0; y + 1 < m.y.size(); ++y)
            for (std::size_t x = 0; x + 1 < m.x.size(); ++x) {
                const std::array p{x, y, z};
                const auto n = x + y * stride[1] + z * stride[2];
                Sample s;
                s.domain = ids[out.samples.size()];
                for (int d = 0; d < 3; ++d) {
                    const auto& axis = *axes[d];
                    s.weight *= (axis[p[d] + 1] - axis[p[d]]) * 1e-6;
                    s.position[d] = sign[d] * std::midpoint(axis[p[d]], axis[p[d] + 1]) * 1e-6;
                    // Interpolate only the four parallel edges and two faces of this Yee cell.
                    const auto a = stride[(d + 1) % 3], b = stride[(d + 2) % 3];
                    for (auto j : {n, n + a, n + b, n + a + b}) s.E[d] += sign[d] * r.fields[j][d] / 4;
                    s.H[d] = sign[d] * std::midpoint(r.fields[n][d + 3], r.fields[n + stride[d]][d + 3]);
                }
                out.samples.push_back(s);
            }
    out.validate();
    return out;
}

Dataset from_rf_heat(const RfHeatResult& r, Domains ids, std::span<const double> volumes) {
    require((r.status == RfHeatStatus::Converged || r.status == RfHeatStatus::OneWay) &&
                !ids.empty() && ids.size() == r.hot.size() && ids.size() == volumes.size(), "field.rf_heat");
    Dataset out;
    out.has_j = false;
    for (std::size_t i = 0; i < ids.size(); ++i)
        out.samples.push_back({r.hot[i].position_m, ids[i], volumes[i], r.hot[i].temperature_c + 273.15});
    out.validate();
    return out;
}

std::vector<std::size_t> track_eigenmodes(std::span<const eigenmode::Mode> previous,
                                          std::span<const eigenmode::Mode> current) {
    require(!previous.empty() && previous.size() == current.size(), "field.mode_count");
    const auto& grid = previous.front().slice;
    auto extract = [&](std::span<const eigenmode::Mode> modes) {
        std::vector<Mode> result;
        for (const auto& mode : modes) {
            require(mode.slice.size() == grid.size(), "field.slice_size");
            auto& v = result.emplace_back();
            for (std::size_t i = 0; i < grid.size(); ++i) {
                const auto& p = mode.slice[i];
                require(p.xyz_mm == grid[i].xyz_mm &&
                            std::ranges::all_of(p.xyz_mm, [](double x) { return std::isfinite(x); }),
                        "field.slice_grid");
                v.insert(v.end(), p.e.begin(), p.e.end());
            }
        }
        return result;
    };
    return track_modes(extract(previous), extract(current));
}
} // namespace kr::field
