// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/vibro_acoustic_piezo.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace kr::vibro {
namespace {
constexpr double pi = std::numbers::pi;
using C = Complex;
using V = std::vector<double>;
using Matrix = std::vector<V>;
using CV = std::vector<C>;
using CM = std::vector<CV>;
bool positive(double x) {
    return x > 0 && std::isfinite(x);
}
bool nonnegative(double x) {
    return x >= 0 && std::isfinite(x);
}
bool passive(C x) {
    return nonnegative(x.real()) && std::isfinite(x.imag());
}

bool solve(CM a, CV& b) {
    const auto n = b.size();
    for (size_t i = 0; i < n; ++i) {
        size_t p = i;
        for (size_t j = i + 1; j < n; ++j)
            if (std::abs(a[j][i]) > std::abs(a[p][i])) p = j;
        if (!positive(std::abs(a[p][i]))) return false;
        std::swap(a[i], a[p]);
        std::swap(b[i], b[p]);
        for (size_t j = i + 1; j < n; ++j)
            if (a[j][i] != C{}) {
                C f = a[j][i] / a[i][i];
                for (size_t k = i + 1; k < n; ++k)
                    a[j][k] -= f * a[i][k];
                b[j] -= f * b[i];
            }
    }
    for (size_t i = n; i-- > 0;) {
        for (size_t j = i + 1; j < n; ++j)
            b[i] -= a[i][j] * b[j];
        b[i] /= a[i][i];
        if (!std::isfinite(std::abs(b[i]))) return false;
    }
    return true;
}
template <class T> bool cholesky(T& a) {
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j <= i; ++j) {
            double v = a[i][j];
            if (v != a[j][i]) return false;
            for (size_t k = 0; k < j; ++k)
                v -= a[i][k] * a[j][k];
            if (i == j && !positive(v)) return false;
            a[i][j] = i == j ? std::sqrt(v) : v / a[j][j];
        }
    return true;
}
// Symmetric cyclic Jacobi on M^(-1/2) K M^(-1/2). Rotations preserve
// degeneracy. Suppress only round-off at free rigid-body eigenvalues.
bool spectrum(const PiezoModel& p, bool open, V& frequencies) {
    Matrix a = p.stiffness;
    auto n = a.size();
    double scale = 0;
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            if (open) a[i][j] += p.coupling[i] * p.coupling[j] / p.capacitance_f;
            a[i][j] /= std::sqrt(p.mass[i] * p.mass[j]);
        }
        scale = std::max(scale, a[i][i]);
    }
    if (!positive(scale)) return false;
    for (int sweep = 0; sweep < 64; ++sweep) {
        bool done = true;
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j < n; ++j) {
                double v = a[i][j];
                if (std::abs(v) < 1e-14 * scale) continue;
                done = false;
                double t = (a[j][j] - a[i][i]) / (2 * v);
                double u = std::copysign(1., t) / (std::abs(t) + std::hypot(1., t));
                double c = 1 / std::hypot(1., u), s = u * c;
                for (size_t k = 0; k < n; ++k)
                    if (k != i && k != j) {
                        double x = a[k][i], y = a[k][j];
                        a[i][k] = a[k][i] = c * x - s * y;
                        a[j][k] = a[k][j] = s * x + c * y;
                    }
                a[i][i] -= u * v;
                a[j][j] += u * v;
                a[i][j] = a[j][i] = 0;
            }
        if (done) {
            for (size_t i = 0; i < n; ++i)
                if (a[i][i] > 1e-12 * scale) {
                    double f = std::sqrt(a[i][i]) / (2 * pi);
                    if (f >= p.low_hz && f <= p.high_hz) frequencies.push_back(f);
                }
            std::sort(frequencies.begin(), frequencies.end());
            return true;
        }
    }
    return false;
}
} // namespace

std::optional<PiezoModel> assemble(const Brick& b) {
    auto& m = b.material;
    auto elastic = m.elastic_pa;
    auto dielectric = m.permittivity_f_m;
    if (!positive(m.density_kg_m3) || !nonnegative(m.loss_factor) || !nonnegative(m.band_low_hz) ||
        !positive(m.band_high_hz) || m.band_low_hz >= m.band_high_hz || !m.piezo_c_m2 || !cholesky(elastic) ||
        !cholesky(dielectric) || !nonnegative(b.mount_n_m))
        return {};
    double strength = 0;
    for (auto& row : *m.piezo_c_m2)
        for (double v : row)
            strength += std::abs(v);
    if (!positive(strength)) return {};
    Point h;
    size_t nodes = 1;
    for (int i = 0; i < 3; ++i) {
        if (!positive(b.lengths_m[i]) || !b.cells[i] || b.cells[i] > 128) return {};
        h[i] = b.lengths_m[i] / b.cells[i];
        nodes *= b.cells[i] + 1;
    }
    if (nodes > 256 || !b.layers || b.cells[2] % b.layers) return {};
    const unsigned nx = b.cells[0] + 1, ny = b.cells[1] + 1, plane = nx * ny, per = b.cells[2] / b.layers;
    std::vector<std::array<int, 3>> u(nodes);
    std::vector<int> phi(nodes);
    int n = 0, p = 1; // electrical coordinate zero is the live terminal
    for (size_t i = 0; i < nodes; ++i) {
        unsigned z = unsigned(i / plane);
        for (int d = 0; d < 3; ++d)
            u[i][d] = (b.restrained[d] || (b.fixed_base && !z)) ? -1 : n++;
        phi[i] = z % per ? p++ : ((z / per) % 2 ? 0 : -1);
    }
    if (!n || n > 384) return {};
    PiezoModel r;
    r.low_hz = m.band_low_hz;
    r.high_hz = m.band_high_hz;
    r.loss_factor = m.loss_factor;
    r.mass.resize(n);
    r.top.resize(n);
    r.extension.resize(n);
    r.coupling.resize(n);
    r.stiffness.assign(n, V(n));
    Matrix g(n, V(p)), cap(p, V(p));
    double dv = h[0] * h[1] * h[2] / 8;
    for (unsigned z = 0; z < b.cells[2]; ++z)
        for (unsigned y = 0; y < b.cells[1]; ++y)
            for (unsigned x = 0; x < b.cells[0]; ++x) {
                unsigned node[8];
                for (unsigned i = 0; i < 8; ++i) {
                    node[i] = x + (i & 1) + (y + ((i >> 1) & 1)) * nx + (z + (i >> 2)) * plane;
                    for (int a : u[node[i]])
                        if (a >= 0) r.mass[a] += dv * m.density_kg_m3;
                    int a = u[node[i]][2];
                    if (a < 0) continue;
                    double area = 1. / (4 * b.cells[0] * b.cells[1]);
                    if (!z && i < 4) {
                        r.extension[a] -= area;
                        r.stiffness[a][a] += area * b.mount_n_m;
                    }
                    if (z + 1 == b.cells[2] && i >= 4) {
                        r.extension[a] += area;
                        r.top[a] += area;
                    }
                }
                double poling = (z / per) % 2 ? -1 : 1;
                for (unsigned q = 0; q < 8; ++q) {
                    double grad[8][3]{}, strain[24][6]{};
                    for (int i = 0; i < 8; ++i)
                        for (int d = 0; d < 3; ++d) {
                            double value = (i & (1 << d) ? 1. : -1.) / h[d];
                            for (int k = 0; k < 3; ++k)
                                if (k != d) value *= .5 + (((i ^ q) & (1 << k)) ? -1 : 1) / std::sqrt(12.);
                            grad[i][d] = value;
                            for (int k = 0; k < 3; ++k)
                                strain[3 * i + k][d == k ? d : 6 - d - k] = value;
                        }
                    for (int i = 0; i < 24; ++i) {
                        int a = u[node[i / 3]][i % 3];
                        if (a < 0) continue;
                        double stress[6]{}, charge[3]{};
                        for (int k = 0; k < 6; ++k) {
                            for (int l = 0; l < 6; ++l)
                                stress[k] += m.elastic_pa[k][l] * strain[i][l];
                            for (int l = 0; l < 3; ++l)
                                charge[l] += poling * (*m.piezo_c_m2)[l][k] * strain[i][k];
                        }
                        for (int j = 0; j < 24; ++j) {
                            int c = u[node[j / 3]][j % 3];
                            if (c >= 0)
                                r.stiffness[a][c] +=
                                    dv * std::inner_product(stress, stress + 6, strain[j], 0.);
                        }
                        for (int j = 0; j < 8; ++j)
                            if (phi[node[j]] >= 0)
                                g[a][phi[node[j]]] +=
                                    dv * std::inner_product(charge, charge + 3, grad[j], 0.);
                    }
                    for (int i = 0; i < 8; ++i)
                        for (int j = 0; j <= i; ++j) {
                            int a = phi[node[i]], c = phi[node[j]];
                            if (a < 0 || c < 0) continue;
                            double v = 0;
                            for (int k = 0; k < 3; ++k)
                                for (int l = 0; l < 3; ++l)
                                    v += grad[i][k] * m.permittivity_f_m[k][l] * grad[j][l];
                            cap[a][c] += dv * v;
                            if (i != j) cap[c][a] += dv * v;
                        }
                }
            }
    // Eliminate internal potential coordinates from [K G; G^T -C].
    // Positive updates to K, negative updates to C. Keep electrode voltage
    // in the harmonic block for the external circuit equation.
    for (int k = p - 1; k > 0; --k) {
        if (!positive(cap[k][k])) return {};
        for (int i = 0; i < n; ++i) {
            double v = g[i][k] / cap[k][k];
            for (int j = 0; j < n; ++j)
                r.stiffness[i][j] += v * g[j][k];
            for (int j = 0; j < k; ++j)
                g[i][j] -= v * cap[k][j];
        }
        for (int i = 0; i < k; ++i)
            for (int j = 0; j < k; ++j)
                cap[i][j] -= cap[i][k] * cap[k][j] / cap[k][k];
    }
    r.capacitance_f = cap[0][0];
    for (int i = 0; i < n; ++i)
        r.coupling[i] = -g[i][0];
    if (!positive(r.capacitance_f) || !spectrum(r, false, r.short_hz) || !spectrum(r, true, r.open_hz))
        return {};
    return r;
}
std::optional<PiezoResponse> respond(const PiezoModel& p, const Drive& d) {
    auto n = p.mass.size();
    if (!n || n > 384 || p.stiffness.size() != n || p.coupling.size() != n || p.top.size() != n ||
        p.extension.size() != n || !positive(d.hz) || d.hz < p.low_hz || d.hz > p.high_hz ||
        !passive(d.shunt_s) || !positive(p.capacitance_f))
        return {};
    C jw(0, 2 * pi * d.hz);
    CM a(n + 1, CV(n + 1));
    CV rhs(n + 1);
    for (size_t i = 0; i < n; ++i) {
        if (p.stiffness[i].size() != n) return {};
        for (size_t j = 0; j < n; ++j)
            a[i][j] = p.stiffness[i][j] * C(1, p.loss_factor);
        a[i][i] += jw * jw * p.mass[i];
        a[i][n] = -p.coupling[i];
        rhs[i] = d.force_n * p.top[i];
    }
    a[n][n] = 1;
    CV unit(n + 1);
    unit[n] = 1;
    if (!solve(a, unit)) return {};
    C admittance =
        jw * (p.capacitance_f + std::inner_product(p.coupling.begin(), p.coupling.end(), unit.begin(), C{}));
    if (!std::isfinite(std::abs(admittance)) || admittance.real() < -1e-10 * std::abs(admittance)) return {};
    if (d.termination == Termination::Driven) rhs[n] = d.voltage_v;
    if (d.termination == Termination::Open || d.termination == Termination::Shunt) {
        for (size_t i = 0; i < n; ++i)
            a[n][i] = jw * p.coupling[i];
        a[n][n] = jw * p.capacitance_f + (d.termination == Termination::Shunt ? d.shunt_s : C{});
    }
    if (!solve(a, rhs)) return {};
    return PiezoResponse{rhs[n], std::inner_product(p.extension.begin(), p.extension.end(), rhs.begin(), C{}),
                         admittance};
}
std::vector<double> audible(const std::vector<BendingMode>& modes, double x, double y, double tone,
                            double window) {
    V out;
    if (!nonnegative(x) || x > 1 || !nonnegative(y) || y > 1 || !positive(tone) || !nonnegative(window))
        return out;
    for (auto& m : modes)
        if (m.m && m.n && m.hz >= 20 && m.hz <= 20000 && std::abs(m.hz - tone) <= window)
            out.push_back(std::sin(pi * m.m * x) * std::sin(pi * m.n * y));
    return out;
}

namespace {
// Nodal cosines diagonalize both the stiffness and consistent mass of a
// uniform Neumann P1 line. Tensor products give the Q1 box eigenbasis.
double norm1(const Box& b, int d, unsigned k) {
    unsigned n = b.cells[d];
    double l = b.lengths_m[d];
    if (!n) return l;
    return l * (2 + std::cos(pi * k / n)) / 3 * (k == 0 || k == n ? 1 : .5);
}
double face_product(const Box& b, const Counts& a, const Counts& c, int face) {
    int normal = face / 2;
    double v = (face % 2 && (a[normal] + c[normal]) % 2) ? -1 : 1;
    for (int d = 0; d < 3; ++d)
        if (d != normal) {
            if (a[d] != c[d]) return 0;
            v *= norm1(b, d, a[d]);
        }
    return v;
}
} // namespace

std::optional<std::vector<Mode>> modes(const Box& b, double cutoff) {
    if (!positive(b.density_kg_m3) || !positive(b.speed_m_s) || !positive(cutoff) || !b.cells[0] ||
        !b.cells[1])
        return {};
    size_t size = 1;
    for (int d = 0; d < 3; ++d) {
        if (!positive(b.lengths_m[d]) || b.cells[d] > 4096) return {};
        size *= b.cells[d] + 1;
    }
    if (size > 2000000) return {};
    for (int i = 0; i < 6; ++i)
        if (!b.sealed[i] || !passive(b.wall_m_pa_s[i]) || (i >= 4 && !b.cells[2] && b.wall_m_pa_s[i] != C{}))
            return {};
    V lambda[3];
    for (int d = 0; d < 3; ++d) {
        unsigned n = b.cells[d];
        for (unsigned k = 0; k <= n; ++k) {
            double angle = n ? pi * k / n : 0;
            double v = 2 * n * std::sin(.5 * angle) / b.lengths_m[d];
            lambda[d].push_back(3 * v * v / (2 + std::cos(angle)));
        }
    }
    std::vector<Mode> out;
    for (unsigned i = 0; i <= b.cells[0]; ++i)
        for (unsigned j = 0; j <= b.cells[1]; ++j)
            for (unsigned k = 0; k <= b.cells[2]; ++k) {
                double hz = b.speed_m_s * std::sqrt(lambda[0][i] + lambda[1][j] + lambda[2][k]) / (2 * pi);
                if (hz <= cutoff) out.push_back({{i, j, k}, hz});
            }
    std::stable_sort(out.begin(), out.end(), [](const Mode& a, const Mode& c) { return a.hz < c.hz; });
    return out;
}
std::optional<C> impedance_pole(const Box& b, Counts seed, double cutoff) {
    auto basis = modes(b, cutoff);
    if (!basis || basis->size() > 128 || seed == Counts{}) return {};
    auto match = std::find_if(basis->begin(), basis->end(), [&](const Mode& m) { return m.index == seed; });
    if (match == basis->end()) return {};
    // Retain the invariant subspace of the seed. For example a single
    // lossy end wall cannot mix modes with different tangential indices.
    auto surface = [&](Counts x, Counts y) {
        C value{};
        for (int f = 0; f < 6; ++f)
            value += b.wall_m_pa_s[f] * face_product(b, x, y, f);
        return value;
    };
    std::vector<Mode> sub{*match};
    for (size_t i = 0; i < sub.size(); ++i)
        for (auto& m : *basis)
            if (surface(sub[i].index, m.index) != C{} &&
                std::none_of(sub.begin(), sub.end(), [&](const Mode& v) { return v.index == m.index; }))
                sub.push_back(m);
    size_t n = sub.size();
    V mass(n, 1);
    for (size_t i = 0; i < n; ++i)
        for (int d = 0; d < 3; ++d)
            mass[i] *= norm1(b, d, sub[i].index[d]);
    // Normalize omega by the seed to keep the bordered Newton system
    // well scaled. The last equation fixes the seed coefficient to one.
    C w = 1;
    CV x(n);
    x[0] = 1;
    CM damping(n, CV(n));
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j)
            damping[i][j] = C(0, b.density_kg_m3 * b.speed_m_s * b.speed_m_s / (2 * pi * match->hz)) *
                            surface(sub[i].index, sub[j].index) / std::sqrt(mass[i] * mass[j]);
    for (int step = 1; step <= 4; ++step) {
        bool done = false;
        for (int it = 0; it < 20; ++it) {
            CM a(n + 1, CV(n + 1));
            CV rhs(n + 1);
            a[n][0] = 1;
            double residual = 0;
            for (size_t i = 0; i < n; ++i) {
                double ratio = sub[i].hz / match->hz;
                a[i][i] = ratio * ratio - w * w;
                a[i][n] = -2. * w * x[i];
                for (size_t j = 0; j < n; ++j) {
                    C d = damping[i][j] * (step * .25);
                    a[i][j] += w * d;
                    a[i][n] += d * x[j];
                    rhs[i] -= a[i][j] * x[j];
                }
                residual += std::abs(rhs[i]);
            }
            if (residual < 1e-10) {
                done = true;
                break;
            }
            if (!solve(std::move(a), rhs)) return {};
            w += rhs[n];
            for (size_t i = 0; i < n; ++i)
                x[i] += rhs[i];
        }
        if (!done) return {};
    }
    if (!positive(w.real()) || w.imag() < -1e-10 || w.real() * match->hz > cutoff) return {};
    return w * match->hz;
}

std::vector<Mode> fan_overlap(const std::vector<Mode>& modes, double rpm, unsigned blades, unsigned harmonics,
                              double window) {
    std::vector<Mode> hits;
    double fundamental = rpm * blades / 60;
    if (!positive(fundamental) || !nonnegative(window)) return hits;
    for (auto& m : modes) {
        double k = std::round(m.hz / fundamental);
        if (k >= 1 && k <= harmonics && std::abs(m.hz - k * fundamental) <= window) hits.push_back(m);
    }
    return hits;
}
std::optional<DuctResponse> duct(const Duct& d, double rho, double speed, double hz, C load) {
    if (!positive(d.area_m2) || !positive(d.length_m) || !d.cells || d.cells > 100000 ||
        !nonnegative(d.end_correction_m) || !nonnegative(d.resistance_pa_s_m3) || !positive(rho) ||
        !positive(speed) || !positive(hz) || !passive(load))
        return {};
    double h = d.length_m / d.cells, w = 2 * pi * hz, k = w / speed;
    if (k * h > pi / 4) return {};
    // Back-substitute the two end equations of each linear pressure
    // element. Normalize outlet volume flow to one cubic metre per second.
    double diag = 1 / h - k * k * h / 3, off = -1 / h - k * k * h / 6;
    C p = load, u = 1, jw_rho(0, w * rho / d.area_m2);
    for (unsigned i = 0; i < d.cells; ++i) {
        C left = (-jw_rho * u - diag * p) / off;
        u = (diag * left + off * p) / jw_rho;
        p = left;
    }
    p += u * (d.resistance_pa_s_m3 + jw_rho * d.end_correction_m);
    if (!positive(std::abs(p)) || !positive(std::abs(u)) || !std::isfinite(std::abs(p / u))) return {};
    return DuctResponse{p / u, load / p};
}
std::optional<AcousticResponse> coupled(const Box& b, const Piston& s, double hz, double cutoff) {
    if (!positive(hz) || hz > cutoff || !positive(s.mass_kg) || !nonnegative(s.stiffness_n_m) ||
        !nonnegative(s.damping_n_s_m) || b.wall_m_pa_s[0] != C{})
        return {};
    auto basis = modes(b, cutoff);
    if (!basis || basis->size() > 256) return {};
    for (int d = 1; d <= 2; ++d)
        if (s.bending[d - 1] && s.bending[d - 1] >= b.cells[d]) return {};
    // Consistent face mass product of the nodal bending shape and each
    // pressure eigenvector. Use the same integral for traction and flow.
    auto projection = [&](int d, unsigned k) {
        unsigned l = s.bending[d - 1], count = b.cells[d];
        if (!l) return k ? 0. : b.lengths_m[d];
        double sum = 0;
        for (unsigned i = 0; i < count; ++i) {
            double x = pi * i / count, y = pi * (i + 1) / count;
            double a = std::sin(l * x), c = std::sin(l * y);
            sum += (2 * a + c) * std::cos(k * x) + (a + 2 * c) * std::cos(k * y);
        }
        return b.lengths_m[d] * sum / (6 * count);
    };
    size_t n = basis->size();
    const double w = 2 * pi * hz, rho = b.density_kg_m3, area = b.lengths_m[1] * b.lengths_m[2];
    C jw(0, w);
    CM a(n + 1, CV(n + 1));
    CV rhs(n + 1);
    CM walls(n, CV(n));
    for (size_t i = 0; i < n; ++i) {
        auto& mode = (*basis)[i];
        double mass = 1;
        for (int d = 0; d < 3; ++d)
            mass *= norm1(b, d, mode.index[d]);
        for (size_t j = 0; j < n; ++j) {
            for (int face = 1; face < 6; ++face)
                walls[i][j] += b.wall_m_pa_s[face] * face_product(b, mode.index, (*basis)[j].index, face);
            a[i][j] = jw * rho * walls[i][j];
        }
        double omega = 2 * pi * mode.hz;
        a[i][i] += mass * (omega * omega - w * w) / (b.speed_m_s * b.speed_m_s);
        double face = projection(1, mode.index[1]) * projection(2, mode.index[2]);
        a[i][n] = -jw * rho * face;
        a[n][i] = face;
    }
    a[n][n] = jw * s.mass_kg + s.damping_n_s_m + s.stiffness_n_m / jw;
    rhs[n] = s.force_n;
    if (!solve(a, rhs)) return {};
    AcousticResponse r;
    r.velocity_m_s = rhs[n];
    C force{};
    for (size_t i = 0; i < n; ++i) {
        force += a[n][i] * rhs[i];
        for (size_t j = 0; j < n; ++j)
            r.air_w += .5 * (std::conj(rhs[i]) * walls[i][j] * rhs[j]).real();
    }
    r.pressure_pa = force / area;
    // Independent mechanical input minus damper loss vs. integrated wall
    // dissipation. Allow roundoff for completely reactive enclosures.
    r.structure_w = .5 * ((s.force_n * std::conj(rhs[n])).real() - s.damping_n_s_m * std::norm(rhs[n]));
    double scale =
        std::max({std::abs(r.structure_w), std::abs(r.air_w), 1e-10 * std::abs(s.force_n * rhs[n]), 1e-30});
    r.relative_power_error = std::abs(r.structure_w - r.air_w) / scale;
    if (!(r.relative_power_error <= .01)) return {};
    return r;
}
} // namespace kr::vibro
