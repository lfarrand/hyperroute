// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/magnetics_mqs_fem.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>

namespace kr::mqs {
namespace {
using C = Phasor;
using Vec = std::vector<C>;
constexpr double pi = std::numbers::pi, mu0 = 4e-7 * pi;
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
bool finite(C x) {
    return std::isfinite(std::abs(x));
}
double magnitude(const Field& f) {
    return std::hypot(std::abs(f.x_t), std::abs(f.y_t));
}

// Symmetric band LDL^T, not Hermitian. With a gauge fixed the real part
// of the free stiffness is positive definite. Keep winding constraints
// outside this band via a small dense Schur complement.
struct Band {
    size_t n, b;
    Vec data;
    Band(size_t rows, size_t width) : n(rows), b(width), data(rows * width) {}
    C& at(size_t i, size_t j) { return data[i * b + j - i]; }
    bool factor() {
        for (size_t i = 0; i < n; ++i) {
            C d = at(i, i);
            if (!finite(d) || std::abs(d) == 0) return false;
            for (size_t j = i + 1; j < std::min(n, i + b); ++j) {
                C f = at(i, j) / d;
                for (size_t k = j; k < std::min(n, i + b); ++k)
                    at(j, k) -= f * at(i, k);
                at(i, j) = f;
            }
        }
        return true;
    }
    Vec apply(Vec x) {
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j < std::min(n, i + b); ++j)
                x[j] -= at(i, j) * x[i];
        for (size_t i = n; i-- > 0;) {
            x[i] /= at(i, i);
            for (size_t j = i + 1; j < std::min(n, i + b); ++j)
                x[i] -= at(i, j) * x[j];
        }
        return x;
    }
};
struct Shape {
    std::array<unsigned, 4> node{};
    double value[4]{}, dx[4]{}, dy[4]{}, metric = 1, weight = 0;
};
// Interpolate flux in r^2 to reproduce uniform axial B, including on axis.
// Two-point Gauss integration in physical r and z.
template <class Fn> void quadrature(const Mesh& m, unsigned e, Fn fn) {
    unsigned nx = static_cast<unsigned>(m.x_m.size()), i = e % (nx - 1), j = e / (nx - 1), a = j * nx + i;
    double x0 = m.x_m[i], x1 = m.x_m[i + 1], hx = x1 - x0, hy = m.y_m[j + 1] - m.y_m[j];
    constexpr double q = .28867513459481287;
    for (double u : {.5 - q, .5 + q})
        for (double v : {.5 - q, .5 + q}) {
            Shape s;
            s.node = {a, a + 1, a + nx, a + nx + 1};
            double x = x0 + u * hx;
            s.weight = hx * hy / 4;
            s.metric = m.axisymmetric ? x : 1;
            double t = m.axisymmetric ? u * (x + x0) / (x1 + x0) : u;
            double dt = m.axisymmetric ? 2 * x / (hx * (x1 + x0)) : 1 / hx;
            for (int k = 0; k < 4; ++k) {
                double l = k % 2 ? t : 1 - t, h = k < 2 ? 1 - v : v;
                s.value[k] = l * h;
                s.dx[k] = (k % 2 ? dt : -dt) * h;
                s.dy[k] = l * (k < 2 ? -1 : 1) / hy;
            }
            fn(s);
        }
}
C dot(const Vec& a, const Vec& b) {
    return std::inner_product(a.begin(), a.end(), b.begin(), C{});
}
struct Coil {
    Vec load;
    double area = 0, conductance = 0, inverse_sigma = 0;
};
Report run(const Mesh& m, double hz) {
    Report r;
    auto valid_axis = [](const std::vector<double>& x) {
        if (x.size() < 2 || x.size() > 50000 || !std::isfinite(x[0])) return false;
        for (size_t i = 1; i < x.size(); ++i)
            if (!positive(x[i] - x[i - 1])) return false;
        return true;
    };
    if (!valid_axis(m.x_m) || !valid_axis(m.y_m) || !std::isfinite(hz) || hz < 0 ||
        (m.axisymmetric ? m.x_m[0] < 0 : !positive(m.depth_m)))
        return {};
    const size_t nx = m.x_m.size(), ny = m.y_m.size(), n = nx * ny, nw = m.windings.size();
    if (n > 50000 || n * (nx + 2) > 4000000 || m.cells.size() != (nx - 1) * (ny - 1) ||
        m.prescribed.size() != n || nw > 32)
        return {};
    auto bc = m.prescribed;
    if (m.axisymmetric && m.x_m[0] == 0)
        for (size_t i = 0; i < n; i += nx) {
            if (bc[i] && *bc[i] != C{}) return {};
            bc[i] = 0;
        }
    if (std::none_of(bc.begin(), bc.end(), [](const auto& x) { return x.has_value(); })) return {};
    const double omega = 2 * pi * hz, length = m.axisymmetric ? 2 * pi : m.depth_m;
    C jw(0, omega);
    Band a(n, nx + 2);
    Vec rhs(n);
    std::vector<Coil> coils(nw);
    std::vector<size_t> solid;
    for (size_t l = 0; l < nw; ++l) {
        if (!m.windings[l].turns || !finite(m.windings[l].current_a)) return {};
        coils[l].load.resize(n);
        if (m.windings[l].solid) solid.push_back(l);
    }
    for (unsigned e = 0; e < m.cells.size(); ++e) {
        auto& cell = m.cells[e];
        if (cell.material >= m.materials.size() || cell.winding < -1 || cell.winding >= int(nw) ||
            !finite(cell.impressed_a_m2))
            return {};
        auto& mat = m.materials[cell.material];
        if (!mat.mu_r || !positive(*mat.mu_r) || !std::isfinite(mat.sigma_s_m) || mat.sigma_s_m < 0 ||
            (*mat.mu_r != 1 && !mat.linear_limit_t) ||
            (mat.linear_limit_t && !positive(*mat.linear_limit_t)) ||
            (mat.magnet && (!mat.axial_remanence_t || !finite(*mat.axial_remanence_t) || hz != 0)))
            return {};
        bool wound = cell.winding >= 0;
        bool stranded = wound && !m.windings[cell.winding].solid;
        double nu = 1 / (mu0 * *mat.mu_r), sigma = mat.sigma_s_m;
        // A solid winding on the axis would have a divergent integral
        // of sigma/r for a nonzero loop voltage.
        if (wound && (!positive(sigma) || (!stranded && m.axisymmetric && m.x_m[e % (nx - 1)] == 0)))
            return {};
        if (!stranded && sigma > 0 && hz > 0) {
            auto i = e % (nx - 1), j = e / (nx - 1);
            double h = std::max(m.x_m[i + 1] - m.x_m[i], m.y_m[j + 1] - m.y_m[j]);
            if (3 * h > std::sqrt(2 * nu / (omega * sigma))) {
                r.status = Status::CoarseSkin;
                return r;
            }
        }
        quadrature(m, e, [&](const Shape& s) {
            double vol = s.weight / s.metric;
            if (wound) {
                auto& c = coils[cell.winding];
                c.area += s.weight;
                c.conductance += sigma * vol;
                c.inverse_sigma += s.weight * s.metric / sigma;
            }
            for (int i = 0; i < 4; ++i) {
                auto ii = s.node[i];
                if (wound) coils[cell.winding].load[ii] += s.value[i] * (stranded ? s.weight : sigma * vol);
                if (bc[ii]) continue;
                rhs[ii] += s.weight * s.value[i] * cell.impressed_a_m2;
                if (mat.magnet)
                    rhs[ii] += s.weight * nu * *mat.axial_remanence_t * s.dx[i] * (m.axisymmetric ? 1 : -1);
                for (int j = 0; j < 4; ++j) {
                    auto jj = s.node[j];
                    C k = vol * (nu * (s.dx[i] * s.dx[j] + s.dy[i] * s.dy[j]) +
                                 jw * (stranded ? 0 : sigma) * s.value[i] * s.value[j]);
                    if (bc[jj])
                        rhs[ii] -= k * *bc[jj];
                    else if (jj >= ii)
                        a.at(ii, jj) += k;
                }
            }
        });
    }
    for (size_t i = 0; i < n; ++i)
        if (bc[i]) {
            a.at(i, i) = 1;
            rhs[i] = *bc[i];
        }
    for (size_t l = 0; l < nw; ++l) {
        auto& c = coils[l];
        double turns = m.windings[l].turns;
        if (!positive(c.area)) return {};
        r.r_dc_ohm.push_back(length * turns * turns *
                             (m.windings[l].solid ? 1 / c.conductance : c.inverse_sigma / (c.area * c.area)));
        if (!positive(r.r_dc_ohm.back())) return {};
        if (!m.windings[l].solid)
            for (C& v : c.load)
                v /= c.area;
    }
    r.status = Status::Singular;
    if (!a.factor()) return r;
    auto response = [&](Vec load) {
        for (size_t i = 0; i < n; ++i)
            if (bc[i]) load[i] = 0;
        return a.apply(std::move(load));
    };
    std::vector<Vec> influence;
    for (auto l : solid)
        influence.push_back(response(coils[l].load));
    // G v - jw C^T psi = N I, where v is volts per turn / length.
    Band schur(solid.size(), solid.size());
    for (size_t i = 0; i < solid.size(); ++i) {
        auto& c = coils[solid[i]];
        for (size_t j = i; j < solid.size(); ++j)
            schur.at(i, j) = (i == j ? c.conductance : 0) - jw * dot(c.load, influence[j]);
    }
    if (!schur.factor()) return r;
    auto constrain = [&](Vec& x, size_t drive) {
        Vec source(solid.size());
        for (size_t i = 0; i < solid.size(); ++i) {
            auto l = solid[i];
            source[i] = jw * dot(coils[l].load, x) + (drive == l ? m.windings[l].turns : 0.);
        }
        auto v = schur.apply(source);
        for (size_t i = 0; i < solid.size(); ++i)
            for (size_t j = 0; j < n; ++j)
                x[j] += influence[i][j] * v[i];
    };
    r.potential = a.apply(rhs);
    constrain(r.potential, nw);
    r.impedance_ohm.assign(nw, Vec(nw));
    r.inductance_h.assign(nw, std::vector<double>(nw));
    for (size_t j = 0; j < nw; ++j) {
        Vec x(n);
        if (!m.windings[j].solid) {
            x = response(coils[j].load);
            for (C& v : x)
                v *= double(m.windings[j].turns);
        }
        constrain(x, j);
        for (size_t i = 0; i < n; ++i)
            r.potential[i] += m.windings[j].current_a * x[i];
        for (size_t i = 0; i < nw; ++i) {
            C flux = length * m.windings[i].turns * dot(coils[i].load, x) /
                     (m.windings[i].solid ? coils[i].conductance : 1.);
            r.inductance_h[i][j] = flux.real();
            r.impedance_ohm[i][j] = (i == j ? r.r_dc_ohm[i] : 0) + jw * flux;
            if (!finite(r.impedance_ohm[i][j])) return {};
        }
        r.r_ac_ohm.push_back(r.impedance_ohm[j][j].real());
        r.proximity_ratio.push_back(r.r_ac_ohm[j] / r.r_dc_ohm[j]);
        if (!positive(r.proximity_ratio.back())) return {};
    }
    std::vector<double> volumes;
    for (unsigned e = 0; e < m.cells.size(); ++e) {
        Field avg;
        double volume = 0;
        quadrature(m, e, [&](const Shape& s) {
            Field f;
            for (int k = 0; k < 4; ++k) {
                C v = r.potential[s.node[k]] * (m.axisymmetric ? -1. : 1.) / s.metric;
                f.x_t += v * s.dy[k];
                f.y_t -= v * s.dx[k];
            }
            double dv = s.weight * s.metric;
            avg.x_t += dv * f.x_t;
            avg.y_t += dv * f.y_t;
            volume += dv;
        });
        avg.x_t /= volume;
        avg.y_t /= volume;
        if (!std::isfinite(magnitude(avg))) return {};
        auto limit = m.materials[m.cells[e].material].linear_limit_t;
        // A Gauss-point check can miss saturation at an edge. Each field
        // component attains its maximum modulus at an endpoint (in a
        // revolved cell |Br|^2 is convex in r^2). Test the corner envelope.
        if (limit) {
            size_t i = e % (nx - 1), j = e / (nx - 1), k = j * nx + i;
            double x0 = m.x_m[i], x1 = m.x_m[i + 1], hy = m.y_m[j + 1] - m.y_m[j];
            double dx = m.axisymmetric ? .5 * (x1 - x0) * (x1 + x0) : x1 - x0;
            double axial = 0, radial = 0;
            for (size_t d : {0u, 1u}) {
                size_t row = k + d * nx;
                axial = std::max(axial, std::abs(r.potential[row + 1] - r.potential[row]) / dx);
                double radius = m.axisymmetric ? m.x_m[i + d] : 1;
                if (radius > 0)
                    radial = std::max(radial,
                                      std::abs(r.potential[k + d + nx] - r.potential[k + d]) / (hy * radius));
            }
            if (std::hypot(axial, radial) > *limit) {
                Report failure;
                failure.status = Status::OutsideLinearRange;
                return failure;
            }
        }
        r.field.push_back(avg);
        volumes.push_back(volume);
    }
    for (auto& footprint : m.sensors) {
        if (footprint.empty()) return {};
        double sum = 0;
        Field f;
        for (auto e : footprint) {
            if (e >= r.field.size()) return {};
            f.x_t += volumes[e] * r.field[e].x_t;
            f.y_t += volumes[e] * r.field[e].y_t;
            sum += volumes[e];
        }
        r.sensors.push_back({{f.x_t / sum, f.y_t / sum}, {}});
    }
    r.status = Status::Solved;
    return r;
}
} // namespace

Report solve(const Mesh& m, double hz) {
    auto r = run(m, hz);
    if (r.status != Status::Solved || m.sensors.empty()) return r;
    Mesh air = m;
    bool shield = false;
    for (auto& mat : air.materials)
        if (mat.shield) {
            mat = Material{};
            mat.mu_r = 1;
            shield = true;
        }
    if (shield) {
        auto reference = run(air, hz);
        if (reference.status != Status::Solved) return reference;
        for (size_t i = 0; i < r.sensors.size(); ++i) {
            double a = magnitude(reference.sensors[i].residual), b = magnitude(r.sensors[i].residual);
            if (positive(a) && positive(b)) r.sensors[i].attenuation_db = 20 * std::log10(a / b);
        }
    }
    return r;
}

namespace {
// Equivalent azimuthal surface currents Br/mu0. Integrate Biot-Savart and
// the vector potential independently of spatial derivatives on the FEM grid.
template <class Fn> void gauss(double lo, double hi, Fn f) {
    constexpr int n = 20;
    for (int i = 0; i < n / 2; ++i) {
        double x = std::cos(pi * (i + .75) / (n + .5)), d = 0;
        for (int k = 0; k < 6; ++k) {
            double a = 1, b = x;
            for (int j = 2; j <= n; ++j) {
                double c = ((2 * j - 1) * x * b - (j - 1) * a) / j;
                a = b;
                b = c;
            }
            d = n * (x * b - a) / (x * x - 1);
            x -= b / d;
        }
        double w = (hi - lo) / ((1 - x * x) * d * d);
        for (double y : {-x, x})
            f((lo + hi + (hi - lo) * y) / 2, w);
    }
}
struct Air {
    double a = 0, br = 0, bz = 0;
};
Air sample(const Disc& m, double bottom, double r, double z) {
    Air f;
    constexpr int n = 192;
    static const auto cosine = [] {
        std::array<double, n> c{};
        for (int i = 0; i < n; ++i)
            c[i] = std::cos(pi * (i + .5) / n);
        return c;
    }();
    double a = m.radius_m;
    gauss(bottom, bottom + m.thickness_m, [&](double h, double w) {
        double dz = z - h;
        for (double c : cosine) {
            double d2 = (a - r) * (a - r) + 2 * a * r * (1 - c) + dz * dz;
            double t = w * a * *m.remanence_t / (2 * n * std::sqrt(d2));
            f.a += t * c;
            f.br += t * c * dz / d2;
            f.bz += t * (a - r * c) / d2;
        }
    });
    return f;
}
} // namespace

std::optional<Retention> retention(const Disc& a, const Disc& b, double gap, double radius, double over,
                                   const std::vector<double>& sensors) {
    auto valid = [](const Disc& m) {
        return positive(m.radius_m) && positive(m.thickness_m) && m.mu_r == 1 && m.remanence_t &&
               positive(std::abs(*m.remanence_t));
    };
    if (!valid(a) || !valid(b) || !positive(gap) || !positive(radius) || !positive(over) ||
        radius <= b.radius_m || over >= gap)
        return {};
    Retention result;
    auto energy = [&](double distance) {
        double value = 0;
        gauss(distance, distance + b.thickness_m,
              [&](double z, double w) { value += w * sample(a, -a.thickness_m, b.radius_m, z).a; });
        return 2 * pi * b.radius_m * *b.remanence_t * value / mu0;
    };
    double h = 1e-4 * gap;
    result.virtual_work_n = (energy(gap + h) - energy(gap - h)) / (2 * h);
    auto field = [&](double r, double z) {
        auto x = sample(a, -a.thickness_m, r, z), y = sample(b, gap, r, z);
        return Air{0, x.br + y.br, x.bz + y.bz};
    };
    double lo = gap - over, hi = gap + b.thickness_m + over;
    gauss(0, radius, [&](double r, double w) {
        auto normal = [](Air x) { return x.bz * x.bz - x.br * x.br; };
        result.stress_n += pi * r * w * (normal(field(r, hi)) - normal(field(r, lo))) / mu0;
    });
    gauss(lo, hi, [&](double z, double w) {
        auto x = field(radius, z);
        result.stress_n += 2 * pi * radius * w * x.br * x.bz / mu0;
    });
    for (double z : sensors) {
        double bz = field(0, z).bz;
        if (!std::isfinite(bz)) return {};
        result.sensor_bz_t.push_back(bz);
    }
    if (!finite(result.virtual_work_n) || !finite(result.stress_n) ||
        std::abs(result.stress_n - result.virtual_work_n) > .03 * std::abs(result.virtual_work_n))
        return {};
    return result;
}

// A virtual translation moves complete rows of the revolved mesh. Only
// the two exterior air rows stretch. Restrict the drive to permanent
// magnets with homogeneous outer conditions so no boundary work is lost.
std::optional<Retention> fem_retention(const Mesh& m, unsigned side, unsigned bottom, unsigned top) {
    if (!m.axisymmetric || m.x_m.empty() || m.x_m.front() != 0 || !m.windings.empty() || !side ||
        side >= m.x_m.size() - 1 || !bottom || bottom >= top || m.y_m.size() < 3 || top >= m.y_m.size() - 1)
        return {};
    for (auto& v : m.prescribed)
        if (v && *v != C{}) return {};
    auto base = run(m, 0);
    if (base.status != Status::Solved) return {};
    size_t width = m.x_m.size() - 1;
    bool enclosed = false;
    for (size_t i = 0; i < m.cells.size(); ++i) {
        auto& cell = m.cells[i];
        auto& mat = m.materials[cell.material];
        if (cell.impressed_a_m2 != C{}) return {};
        size_t x = i % width, y = i / width;
        bool cap = y + 1 == bottom || y == bottom || y + 1 == top || y == top;
        bool moving = y >= bottom && y < top;
        // Both layers adjoining the surface must be air. No other
        // material may ride the moving rows outside the cylinder.
        if (cap || (moving && x + 1 >= side)) {
            if (mat.magnet || mat.mu_r != 1 || mat.sigma_s_m != 0) return {};
        } else if (moving && mat.magnet)
            enclosed = true;
    }
    if (!enclosed) return {};
    auto coenergy = [&](double shift) -> std::optional<double> {
        Mesh trial = m;
        for (unsigned j = bottom; j <= top; ++j)
            trial.y_m[j] += shift;
        auto response = run(trial, 0);
        if (response.status != Status::Solved) return {};
        double energy = 0;
        for (size_t i = 0; i < trial.cells.size(); ++i) {
            auto& mat = m.materials[m.cells[i].material];
            if (!mat.magnet) continue;
            size_t x = i % width, y = i / width;
            double volume =
                pi * (m.x_m[x + 1] * m.x_m[x + 1] - m.x_m[x] * m.x_m[x]) * (trial.y_m[y + 1] - trial.y_m[y]);
            energy += .5 * volume * response.field[i].y_t.real() * *mat.axial_remanence_t / (mu0 * *mat.mu_r);
        }
        return energy;
    };
    double h = .001 * std::min(m.y_m[bottom] - m.y_m[bottom - 1], m.y_m[top + 1] - m.y_m[top]);
    auto plus = coenergy(h), minus = coenergy(-h);
    if (!plus || !minus) return {};
    Retention result;
    result.virtual_work_n = (*plus - *minus) / (2 * h);
    // Evaluate B from the traces on each side of a face. B normal is
    // continuous. Average the two tangential traces before forming T n.
    auto psi = [&](unsigned i, unsigned j) { return base.potential[j * (width + 1) + i].real(); };
    auto bz = [&](unsigned i, unsigned j) {
        return 2 * (psi(i + 1, j) - psi(i, j)) / (m.x_m[i + 1] * m.x_m[i + 1] - m.x_m[i] * m.x_m[i]);
    };
    auto dz = [&](unsigned i, unsigned j) { return (psi(i, j + 1) - psi(i, j)) / (m.y_m[j + 1] - m.y_m[j]); };
    for (unsigned j = bottom; j < top; ++j) {
        double axial = .25 * (bz(side - 1, j) + bz(side, j) + bz(side - 1, j + 1) + bz(side, j + 1));
        result.stress_n -= 2 * pi * dz(side, j) * axial * (m.y_m[j + 1] - m.y_m[j]) / mu0;
    }
    for (unsigned j : {bottom, top})
        for (unsigned i = 0; i < side; ++i) {
            double r0 = m.x_m[i], r1 = m.x_m[i + 1], axial = bz(i, j);
            double left = .5 * (dz(i, j - 1) + dz(i, j)), right = .5 * (dz(i + 1, j - 1) + dz(i + 1, j));
            constexpr double q = .28867513459481287;
            for (double u : {.5 - q, .5 + q}) {
                double radius = r0 + u * (r1 - r0);
                double t = u * (radius + r0) / (r1 + r0);
                double radial = -((1 - t) * left + t * right) / radius;
                result.stress_n += (j == top ? 1 : -1) * pi * radius * (r1 - r0) *
                                   (axial * axial - radial * radial) / (2 * mu0);
            }
        }
    if (!finite(result.virtual_work_n) || !finite(result.stress_n) ||
        std::abs(result.stress_n - result.virtual_work_n) > .03 * std::abs(result.virtual_work_n))
        return {};
    for (auto& s : base.sensors)
        result.sensor_bz_t.push_back(s.residual.y_t.real());
    return result;
}
} // namespace kr::mqs
