// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_cpu.hpp"
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/fdtd_accel.hpp"
#include "kr/fdtd_checkpoint.hpp"

#include <algorithm>
#include <barrier>
#include <cmath>
#include <limits>
#include <numeric>
#include <numbers>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kr {
namespace {

constexpr double c = 299792458.0;
constexpr double mu = 1.25663706212e-6;
constexpr double eps = 1 / (mu * c * c);
using Index = std::array<std::size_t, 3>;
using Triple = std::array<double, 3>;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

// Each depth has two transverse derivatives per half step. Only the absorber
// needs history. Use the same stretch function at edge and face positions.
struct Stretch {
    double b = 1, a = 0;
    std::vector<std::array<double, 2>> history;

    void set(double depth, double thickness, double dt, std::size_t area) {
        const double u = depth / thickness;
        const double sigma = 36 * c / thickness * u * u * u;
        const double alpha = 0.15 * c / thickness * (1 - u);
        const double change = std::expm1(-(sigma + alpha) * dt);
        b = 1 + change;
        a = change * sigma / (sigma + alpha);
        history.resize(area);
    }

    double apply(double derivative, std::size_t transverse, int slot) {
        auto& psi = history[transverse][slot];
        psi = b * psi + a * derivative;
        return derivative + psi;
    }
};

struct Line {
    double length = 0, dual = 0;
    Stretch electric, magnetic;
};

struct Grid {
    const FdtdRequest& request;
    FdtdResult result;
    Index last, stride;
    std::array<std::vector<Line>, 3> axis;
    std::vector<Triple> er;  // A zero marks an edge in a perfect conductor.

    double extra_energy = 0;

    Grid(const FieldMesh& mesh, const FdtdRequest& r, detail::FdtdCoupling* coupling) : request(r) {
        require(mesh.pass && r.steps && r.step_limit && r.workers && r.check_every,
                "Check the mesh, step counts and worker count");
        require(r.decay_fraction >= 0 && r.decay_fraction < 1 &&
                r.energy_limit_j >= 0 && std::isfinite(r.energy_limit_j), "Invalid energy threshold");
        const std::array coordinates{&mesh.x, &mesh.y, &mesh.z};
        std::size_t count = 1;
        Triple inverse{};
        for (int d = 0; d < 3; ++d) {
            const auto& x = *coordinates[d];
            require(x.size() >= 2 && count <= result.fields.max_size() / x.size(), "Invalid grid size");
            stride[d] = count;
            count *= x.size();
            last[d] = x.size() - 1;
            require(r.cpml[d] <= (last[d] - 1) / 2 && !(r.cpml[d] && r.magnetic_symmetry[d]),
                    "Invalid absorber depth or symmetry plane");
            auto& lines = axis[d];
            lines.resize(x.size());
            double minimum = std::numeric_limits<double>::max();
            for (std::size_t i = 0; i < last[d]; ++i) {
                const double length = x[i + 1] - x[i];
                require(length > 0 && std::isfinite(length), "Invalid mesh spacing");
                minimum = std::min(minimum, length);
                lines[i].length = length * 1e-6;
                lines[i].dual += lines[i].length / 2;
                lines[i + 1].dual += lines[i].length / 2;
            }
            inverse[d] = 1 / minimum;
        }
        result.cfl = 1e-6 / (c * std::hypot(inverse[0], inverse[1], inverse[2]));
        result.dt = r.dt == 0 ? 0.95 * result.cfl : r.dt;
        require(result.dt > 0 && result.dt <= result.cfl && std::isfinite(result.cfl),
                "Time step outside the Courant limit");
        for (int d = 0; d < 3; ++d) {
            const auto& x = *coordinates[d];
            const auto depth = r.cpml[d];
            const auto area = count / x.size();
            for (std::size_t i = 0; i < depth; ++i) {
                for (bool high : {false, true}) {
                    const auto face = high ? last[d] - depth : depth;
                    const auto outer = high ? last[d] - i : i;
                    const auto cell = high ? outer - 1 : outer;
                    const double width = std::abs(x[high ? last[d] : 0] - x[face]) * 1e-6;
                    const double distance = std::abs(x[outer] - x[face]) * 1e-6;
                    auto& line = axis[d][cell];
                    line.magnetic.set(distance - line.length / 2, width, result.dt, area);
                    if (i) axis[d][outer].electric.set(distance, width, result.dt, area);
                }
            }
        }
        result.fields.resize(count);
        er.resize(count, {1, 1, 1});
        materials(mesh, coupling);
    }

    std::size_t offset(const FdtdSite& s) const {
        const Index p{s.x, s.y, s.z};
        const int component = s.component;
        require(component >= 0 && component < 6, "Invalid field component");
        for (int d = 0; d < 3; ++d) {
            const bool centred = (component % 3 == d) == (component < 3);
            require(p[d] < last[d] || (!centred && p[d] == last[d]), "Field site outside the grid");
        }
        return p[0] + p[1] * stride[1] + p[2] * stride[2];
    }

    void materials(const FieldMesh& m, detail::FdtdCoupling* coupling) {
        std::vector<Triple> loss;
        if (coupling) loss.resize(er.size());
        for (const auto& layer : m.layers)
            require(layer.epsilon_r == 0 || (layer.epsilon_r >= 1 && std::isfinite(layer.epsilon_r)),
                    "Invalid layer permittivity");
        for (const auto& body : m.bodies)
            require(body.epsilon_r >= 1 && std::isfinite(body.epsilon_r), "Invalid body permittivity");
        // Weight each cell by its share of the dual area of the edge.
        for (std::size_t y = 0; y < last[1]; ++y) {
            for (std::size_t x = 0; x < last[0]; ++x) {
                const Vec2 q{std::midpoint(m.x[x], m.x[x + 1]), std::midpoint(m.y[y], m.y[y + 1])};
                const bool board = (m.outlines.empty() || std::any_of(m.outlines.begin(), m.outlines.end(),
                    [&](const auto& ring) { return point_in_polygon(q, ring); })) &&
                    std::none_of(m.cutouts.begin(), m.cutouts.end(),
                        [&](const auto& hole) { return point_in_shape(q, hole); });
                for (std::size_t z = 0; z < last[2]; ++z) {
                    const double h = std::midpoint(m.z[z], m.z[z + 1]);
                    double value = 1, loss_factor = 0;
                    for (const auto& layer : m.layers)
                        if (board && layer.epsilon_r && h >= layer.top && h < layer.bottom) {
                            value = layer.epsilon_r;
                            loss_factor = value * layer.loss_tangent;
                        }
                    for (const auto& body : m.bodies)
                        if (body.bounds.contains(q) && h >= body.top && h < body.bottom) {
                            value = body.epsilon_r;
                            loss_factor = 0;
                        }
                    if (value == 1 && (!coupling || !loss_factor)) continue;
                    const Index p{x, y, z};
                    const auto n = x + y * stride[1] + z * stride[2];
                    for (int d = 0; d < 3; ++d) {
                        const int a = (d + 1) % 3, b = (d + 2) % 3;
                        for (std::size_t i = 0; i < 2; ++i) {
                            for (std::size_t j = 0; j < 2; ++j) {
                                const double wa = axis[a][p[a]].length / (2 * axis[a][p[a] + i].dual);
                                const double wb = axis[b][p[b]].length / (2 * axis[b][p[b] + j].dual);
                                const auto edge = n + i * stride[a] + j * stride[b];
                                er[edge][d] += (value - 1) * wa * wb;
                                if (coupling) loss[edge][d] += loss_factor * wa * wb;
                            }
                        }
                    }
                }
            }
        }
        for (const auto& cell : m.copper) {
            require(cell.x < last[0] && cell.y < last[1] && cell.z <= last[2] &&
                    (!cell.vertical || cell.z < last[2]), "Invalid copper cell");
            const auto n = cell.x + cell.y * stride[1] + cell.z * stride[2];
            er[n][0] = er[n + stride[1]][0] = er[n][1] = er[n + 1][1] = 0;
            if (cell.vertical)
                for (auto v : {n, n + 1, n + stride[1], n + stride[1] + 1}) er[v][2] = 0;
        }
        if (!coupling) return;
        for (std::size_t n = 0; n < er.size(); ++n) {
            const auto p = position(n);
            for (int d = 0; d < 3; ++d) {
                if (!active(p, n, d, true)) continue;
                const int a = (d + 1) % 3, b = (d + 2) % 3;
                const double length = axis[d][p[d]].length;
                const double area = axis[a][p[a]].dual * axis[b][p[b]].dual;
                coupling->edge({p[0], p[1], p[2], static_cast<FdtdSite::Component>(d)},
                               result.fields[n][d], length, area, eps * er[n][d] * area / length,
                               eps * loss[n][d] * area / length);
            }
        }
        coupling->prepare(result.dt);
    }

    Index position(std::size_t n) const {
        return {n % stride[1], n % stride[2] / stride[1], n / stride[2]};
    }

    bool wall(const Index& p, int d) const {
        return !request.magnetic_symmetry[d] && (p[d] == 0 || p[d] == last[d]);
    }

    bool active(const Index& p, std::size_t n, int d, bool electric) const {
        const int a = (d + 1) % 3, b = (d + 2) % 3;
        if (electric) return p[d] < last[d] && er[n][d] && !wall(p, a) && !wall(p, b);
        return p[a] < last[a] && p[b] < last[b] && !wall(p, d);
    }

    double derivative(std::size_t n, const Index& p, int d, int component, int slot, bool electric) {
        auto& line = axis[d][p[d]];
        const auto& f = result.fields;
        double diff;
        if (electric) {
            // The tangential magnetic field is zero on a symmetry plane.
            const double hi = p[d] == last[d] ? 0 : f[n][component + 3];
            const double lo = p[d] == 0 ? 0 : f[n - stride[d]][component + 3];
            diff = (hi - lo) / line.dual;
        } else {
            diff = (f[n + stride[d]][component] - f[n][component]) / line.length;
        }
        auto& stretch = electric ? line.electric : line.magnetic;
        if (stretch.history.empty()) return diff;
        const auto transverse = n % stride[d] + n / (stride[d] * axis[d].size()) * stride[d];
        return stretch.apply(diff, transverse, slot);
    }

    // Describe each active edge and face once. Use the same staggered sites,
    // material averages and absorber coefficients as the scalar update.
    void describe(detail::FieldKernel& kernel) const {
        const auto count = result.fields.size();
        for (int component = 0; component < 6; ++component) {
            const bool electric = component < 3;
            const int d = component % 3, a = (d + 1) % 3, b = (d + 2) % 3;
            for (std::size_t n = 0; n < count; ++n) {
                const auto p = position(n);
                if (!active(p, n, d, electric)) continue;
                auto difference = [&](int axis_id, int source) {
                    using D = detail::Difference;
                    const auto i = p[axis_id];
                    const auto& line = axis[axis_id][i];
                    const auto& s = electric ? line.electric : line.magnetic;
                    const auto base = static_cast<std::ptrdiff_t>((source + (electric ? 3 : 0)) * count);
                    const auto delta = static_cast<std::ptrdiff_t>(stride[axis_id]);
                    if (!electric) return D{base + delta, base, line.length, s.a, s.b};
                    return D{i == last[axis_id] ? D::zero : base, i ? base - delta : D::zero,
                             line.dual, s.a, s.b};
                };
                kernel.add(component * count + n, electric ? result.dt / (eps * er[n][d]) : -result.dt / mu,
                           difference(a, b), difference(b, a));
            }
        }
    }

    void advance(std::size_t worker, std::size_t workers, bool electric) {
        const auto count = result.fields.size();
        const auto first = worker * (count / workers) + std::min(worker, count % workers);
        const auto end = first + count / workers + (worker < count % workers);
        for (auto n = first; n < end; ++n) {
            const auto p = position(n);
            for (int d = 0; d < 3; ++d) {
                if (!active(p, n, d, electric)) continue;
                const int a = (d + 1) % 3, b = (d + 2) % 3;
                const double curl = derivative(n, p, a, b, 0, electric) - derivative(n, p, b, a, 1, electric);
                if (electric) result.fields[n][d] += result.dt / (eps * er[n][d]) * curl;
                else result.fields[n][d + 3] -= result.dt / mu * curl;
            }
        }
    }

    // For the leapfrog scheme, pair H at the two half steps about E. This
    // removes the half-step energy ripple in a closed box. Exclude CPML memory.
    double energy() const {
        double sum = 0;
        const auto& f = result.fields;
        for (std::size_t n = 0; n < f.size(); ++n) {
            const auto p = position(n);
            for (int d = 0; d < 3; ++d) {
                const int a = (d + 1) % 3, b = (d + 2) % 3;
                const auto& u = axis[d][p[d]];
                const auto& v = axis[a][p[a]];
                const auto& w = axis[b][p[b]];
                const double e = f[n][d], h = f[n][d + 3];
                if (!std::isfinite(e) || !std::isfinite(h)) return std::numeric_limits<double>::quiet_NaN();
                sum += eps * er[n][d] * e * e * u.length * v.dual * w.dual;
                if (active(p, n, d, false)) {
                    const double curl = (f[n + stride[a]][b] - f[n][b]) / v.length -
                                        (f[n + stride[b]][a] - f[n][a]) / w.length;
                    sum += h * (mu * h - result.dt * curl) * u.dual * v.length * w.length;
                }
            }
        }
        return sum / 2;
    }

    bool sample() {
        for (std::size_t i = 0; i < request.probes.size(); ++i) {
            const auto& s = request.probes[i];
            result.traces[i].push_back(result.fields[offset(s)][s.component]);
        }
        if (result.steps % request.check_every && result.steps < std::min(request.steps, request.step_limit))
            return true;
        const double stored = energy() + extra_energy;
        result.energy.push_back({result.steps, stored});
        if (!std::isfinite(stored)) result.stop = FdtdStop::non_finite;
        else if (request.energy_limit_j && stored > request.energy_limit_j) result.stop = FdtdStop::energy_limit;
        else if (request.decay_fraction && result.energy.front().joules > 0 &&
                 stored <= request.decay_fraction * result.energy.front().joules) {
            result.stop = FdtdStop::decay;
            result.converged = result.complete = true;
        } else if (result.steps == request.steps) {
            result.stop = FdtdStop::duration;
            result.complete = true;
        } else if (result.steps < request.step_limit) return true;
        return false;
    }
};

// Split the integral of each surface current over the adjacent Yee sites.
// Use two E edges on the sheet and four H faces across the sheet.
class SheetDrive {
    struct Term {
        double* field;
        EmPhasor scale;
    };
    std::vector<Term> electric, magnetic;
    double phase_step = 0;

    void face(Grid& g, Index p, int normal, const EmRayTile& tile) {
        for (int i = 1; i <= 2; ++i) {
            const int d = (normal + i) % 3, other = 3 - normal - d;
            const auto& line = g.axis[normal][p[normal]];
            for (unsigned side : {0, 1}) {
                if (tile.j[d] != EmPhasor{}) {
                    auto q = p;
                    q[other] += side;
                    auto n = g.offset({q[0], q[1], q[2], static_cast<FdtdSite::Component>(d)});
                    require(g.active(q, n, d, true), "Electric sheet current on a conductor");
                    double width = g.axis[other][p[other]].length;
                    double area = g.axis[other][q[other]].dual * line.dual;
                    double scale = -g.result.dt * width / (2 * eps * g.er[n][d] * area);
                    electric.push_back({&g.result.fields[n][d], tile.j[d] * scale});
                }
                if (tile.m[d] == EmPhasor{}) continue;
                for (unsigned half : {0, 1}) {
                    auto q = p;
                    q[d] += side;
                    q[normal] -= half;
                    auto n = g.offset({q[0], q[1], q[2], static_cast<FdtdSite::Component>(d + 3)});
                    double width = g.axis[d][p[d]].length;
                    double area = g.axis[d][q[d]].dual * g.axis[normal][q[normal]].length;
                    double scale = -g.result.dt * width / (4 * mu * area);
                    magnetic.push_back({&g.result.fields[n][d + 3], tile.m[d] * scale});
                }
            }
        }
    }

public:
    SheetDrive(Grid& g, const FieldMesh& mesh, const EmMount& mount) {
        const double hz = mount.component.samples[mount.frequency].hz;
        require(hz * g.result.dt < .5 && !g.request.decay_fraction, "Invalid continuous sheet drive");
        phase_step = 2 * std::numbers::pi * (hz * g.result.dt);
        const std::array axes{&mesh.x, &mesh.y, &mesh.z};
        auto node = [&](int d, double metres) {
            const auto& axis = *axes[d];
            auto it = std::lower_bound(axis.begin(), axis.end(), metres * 1e6 - 1e-8);
            auto i = static_cast<std::size_t>(it - axis.begin());
            require(it != axis.end() && std::abs(*it - metres * 1e6) <= 1e-8 &&
                    i > g.request.cpml[d] && i < g.last[d] - g.request.cpml[d],
                    "Align the Huygens surface with mesh nodes outside the absorber");
            return i;
        };
        for (const auto& tile : mount.source) {
            Index lo{}, hi{};
            int normal = 0;
            for (int d = 0; d < 3; ++d) {
                double radius = (tile.u_m[d] + tile.v_m[d]) / 2;
                lo[d] = node(d, tile.centre_m[d] - radius);
                hi[d] = node(d, tile.centre_m[d] + radius);
                if (tile.direction[d]) normal = d;
                else require(hi[d] > lo[d], "Empty current tile");
            }
            int u = (normal + 1) % 3, v = (normal + 2) % 3;
            auto p = lo;
            for (; p[v] < hi[v]; ++p[v])
                for (p[u] = lo[u]; p[u] < hi[u]; ++p[u]) face(g, p, normal, tile);
        }
    }

    void apply(bool update_e, std::size_t step) const {
        const auto phase = std::polar(1., phase_step * (static_cast<double>(step) + (update_e ? .5 : 0.)));
        for (const auto& term : update_e ? electric : magnetic)
            *term.field += (term.scale * phase).real();
    }
};

// Keep the same output range for each worker. Only the caller reads probes
// and adds energy terms. Release waiting workers also on an allocation error.
class Team {
    Grid& grid;
    const std::size_t count;
    std::barrier<> fence;
    std::vector<std::jthread> threads;
    bool electric = false, done = false;

    void finish() {
        done = true;
        fence.arrive_and_wait();
        threads.clear();
    }

public:
    explicit Team(Grid& g) : grid(g), count(std::min(g.request.workers, g.result.fields.size())),
                            fence(static_cast<std::ptrdiff_t>(count)) {
        try {
            for (std::size_t i = 1; i < count; ++i) {
                threads.emplace_back([this, i] {
                    for (;;) {
                        fence.arrive_and_wait();
                        if (done) return;
                        grid.advance(i, count, electric);
                        fence.arrive_and_wait();
                    }
                });
            }
        } catch (...) {
            for (auto i = threads.size() + 1; i < count; ++i) fence.arrive_and_drop();
            finish();
            throw;
        }
    }

    ~Team() { finish(); }

    void advance(bool update_e) {
        electric = update_e;
        fence.arrive_and_wait();
        grid.advance(0, count, electric);
        fence.arrive_and_wait();
    }
};

}  // namespace

FdtdResult solve_fdtd_cpu(const FieldMesh& mesh, const FdtdRequest& request) {
    return detail::solve_coupled(mesh, request, nullptr);
}

namespace {
FdtdResult run_fdtd_impl(const FieldMesh& mesh, const FdtdRequest& request, detail::FdtdCoupling* coupling,
                         detail::FieldKernel* kernel, std::size_t bins, detail::FdtdObserver* observer,
                         const EmMount* mount = nullptr) {
    Grid grid(mesh, request, coupling);
    std::optional<SheetDrive> sheet;
    if (mount) {
        grid.result.disclosure = em_disclosure;
        sheet.emplace(grid, mesh, *mount);
    }
    auto& result = grid.result;
    for (const auto& seed : request.initial) {
        const auto n = grid.offset(seed.site);
        const int d = seed.site.component;
        require(grid.active(grid.position(n), n, d % 3, d < 3), "Initial field on a conductor");
        result.fields[n][d] = seed.value;
    }
    result.traces.resize(request.probes.size());
    const auto history = [&](detail::FdtdArchive& archive) {
        archive.value(grid.extra_energy);
        for (auto& axis : grid.axis)
            for (auto& line : axis)
                for (auto* stretch : {&line.electric, &line.magnetic})
                    for (auto& pair : stretch->history)
                        for (double& v : pair) archive.value(v);
        if (observer && observer->drive) observer->drive(archive);
    };
    bool advance = observer && observer->restore ? observer->restore(result, history) : grid.sample();
    if (advance) {
        std::optional<Team> team;
        if (kernel) {
            grid.describe(*kernel);
            kernel->prepare(result, bins);
        } else {
            team.emplace(grid);
        }
        do {
            if (kernel) kernel->advance(result);
            else {
                team->advance(false);
                if (sheet) sheet->apply(false, result.steps);
                team->advance(true);
                if (sheet) sheet->apply(true, result.steps);
            }
            if (coupling) grid.extra_energy = coupling->after_curl(result.steps);
            ++result.steps;
            if (request.observe) request.observe(result);
            advance = grid.sample();
            if (observer && !observer->sample(result)) break;
        } while (advance);
    }
    if (observer && observer->save) observer->save(result, history);
    return std::move(result);
}
}  // namespace

FdtdResult solve_hremcomp_fdtd(const EmPlacement& p, const FieldMesh& mesh,
                                const FdtdRequest& request) {
    auto mount = mount_hremcomp(p.archive, EmHost::fdtd, p.translation_m, p.frequency, p.drive, p.restricted);
    return run_fdtd_impl(mesh, request, nullptr, nullptr, 0, nullptr, &mount);
}

FdtdResult detail::solve_coupled(const FieldMesh& mesh, const FdtdRequest& request, FdtdCoupling* coupling) {
    return run_fdtd_impl(mesh, request, coupling, nullptr, 0, nullptr);
}

FdtdResult detail::solve_kernel(const FieldMesh& mesh, const FdtdRequest& request, FdtdCoupling* coupling,
                                FieldKernel* kernel, std::size_t bins) {
    return run_fdtd_impl(mesh, request, coupling, kernel, bins, nullptr);
}

FdtdResult detail::observe_cpu(const FieldMesh& mesh, const FdtdRequest& request,
                               FdtdCoupling* coupling, FdtdObserver* observer) {
    return run_fdtd_impl(mesh, request, coupling, nullptr, 0, observer);
}

}  // namespace kr
