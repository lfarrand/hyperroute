// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_cma.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
using P = CmaPoint;
using C = std::complex<double>;
using Matrix = std::vector<double>;
using Edge = std::array<std::size_t, 2>;
constexpr double pi = std::numbers::pi, c0 = 299792458, eta = 376.730313668;

void require(bool ok, const char* what) {
    if (!ok) throw std::invalid_argument(what);
}
P operator+(P a, P b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
P operator-(P a, P b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
P operator*(P a, double b) {
    return {a[0] * b, a[1] * b, a[2] * b};
}
double dot(P a, P b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
P cross(P a, P b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double length(P a) {
    return std::sqrt(dot(a, a));
}

struct Basis {
    std::size_t id;
    P opposite;
    double scale;
};
struct Quad {
    P x;
    double w;
};
struct Face {
    P v[3], normal, centre;
    double area, radius;
    std::vector<Basis> basis;
    std::vector<Quad> regular, near;
};

struct Mesh {
    std::vector<Face> faces;
    std::vector<Edge> edges;
    explicit Mesh(const PecSurface& s) {
        require(!s.finite_dielectric_stack, "em.cma: PEC only, finite dielectric stacks unsupported");
        std::map<Edge, std::vector<std::pair<std::size_t, int>>> incidence;
        std::set<CmaTriangle> seen;
        for (auto t : s.triangles) {
            Face f{};
            for (int j = 0; j < 3; ++j) {
                require(t[j] < s.vertices_m.size(), "em.cma: invalid index");
                f.v[j] = s.vertices_m[t[j]];
                auto a = t[(j + 1) % 3], b = t[(j + 2) % 3];
                incidence[{std::min(a, b), std::max(a, b)}].emplace_back(faces.size(), j);
            }
            std::sort(t.begin(), t.end());
            require(seen.insert(t).second, "em.cma: duplicate face");
            P n = cross(f.v[1] - f.v[0], f.v[2] - f.v[0]);
            f.area = length(n) / 2;
            require(std::isfinite(f.area) && f.area > 0, "em.cma: invalid triangle");
            f.normal = n * (0.5 / f.area);
            f.centre = (f.v[0] + f.v[1] + f.v[2]) * (1. / 3);
            for (P p : f.v)
                f.radius = std::max(f.radius, length(p - f.centre));
            // Symmetric degree-five rule for the smooth kernel.
            f.regular.push_back({f.centre, .225});
            for (double b : {.470142064105115, .101286507323456}) {
                for (P p : f.v)
                    f.regular.push_back({p * (1 - 3 * b) + f.centre * (3 * b),
                                         b > .2 ? .132394152788506 : .125939180544827});
            }
            // Duffy map from the unit square for the outer near integral.
            constexpr double u[] = {.033765242898424, .169395306766868, .380690406958402,
                                    .619309593041598, .830604693233132, .966234757101576};
            constexpr double w[] = {.085662246189585, .180380786524069, .233956967286346,
                                    .233956967286346, .180380786524069, .085662246189585};
            for (int i = 0; i < 6; ++i)
                for (int j = 0; j < 6; ++j)
                    f.near.push_back({f.v[0] * (1 - u[i]) + (f.v[1] * (1 - u[j]) + f.v[2] * u[j]) * u[i],
                                      2 * w[i] * w[j] * u[i]});
            faces.push_back(std::move(f));
        }
        for (auto& [edge, uses] : incidence) {
            require(uses.size() <= 2, "em.cma: non-manifold edge");
            if (uses.size() == 1) continue;
            int last = 0;
            for (auto [i, j] : uses) {
                auto& f = faces[i];
                int sign = s.triangles[i][(j + 1) % 3] == edge[0] ? 1 : -1;
                require(last != sign, "em.cma: inconsistent winding");
                last = sign;
                f.basis.push_back({edges.size(), f.v[j],
                                   sign * length(s.vertices_m[edge[0]] - s.vertices_m[edge[1]]) * .5});
            }
            edges.push_back(edge);
        }
        require(!edges.empty() && edges.size() <= 3000,
                "em.cma: need interior edges, use em3d_bem above 3000");
    }
};

// Integrate 1/r and (y-proj x)/r analytically over the source face.
// The planar divergence theorem reduces both to edge integrals plus the
// solid angle term for an observer off the plane.
struct Static {
    double scalar;
    P first;
};
Static potential(const Face& f, P x) {
    double h = dot(x - f.v[0], f.normal);
    P a = f.v[0] - x, b = f.v[1] - x, c = f.v[2] - x;
    double angle = 2 * std::atan2(std::abs(dot(a, cross(b, c))),
                                  length(a) * length(b) * length(c) + dot(a, b) * length(c) +
                                      dot(b, c) * length(a) + dot(c, a) * length(b));
    Static v{-std::abs(h) * angle, {}};
    for (int i = 0; i < 3; ++i) {
        P p = f.v[i] - x, q = f.v[(i + 1) % 3] - x;
        P t = (q - p) * (1 / length(q - p)), outward = cross(t, f.normal);
        double d = dot(p, outward), l = dot(p, t), r = dot(q, t), rho = std::hypot(h, d);
        double logterm = rho > 0 ? std::asinh(r / rho) - std::asinh(l / rho) : 0;
        v.scalar += d * logterm;
        v.first = v.first + outward * (.5 * (r * length(q) - l * length(p) + rho * rho * logterm));
    }
    return v;
}

struct System {
    Matrix r, x;
    std::vector<C> rhs;
    System(const Mesh& mesh, double hz, P direction = {}, P pol = {}) {
        require(hz > 0 && std::isfinite(hz), "em.cma: invalid frequency");
        const double k = 2 * pi * hz / c0;
        require(std::isfinite(k) && k > 0, "em.cma: invalid wave number");
        const auto n = mesh.edges.size();
        r.resize(n * n);
        x.resize(n * n);
        rhs.resize(n);
        for (auto& a : mesh.faces) {
            for (auto [p, w] : a.regular)
                for (auto i : a.basis)
                    rhs[i.id] +=
                        std::polar(w, -k * dot(direction, p)) * dot(pol, p - i.opposite) * i.scale;
            for (auto& b : mesh.faces) {
                // Include disjoint faces across a slot or a small air gap.
                const bool near = length(a.centre - b.centre) <=
                                  a.radius + b.radius + std::max(a.radius, b.radius);
                // Accumulate moments of the kernel once for all nine basis pairs.
                double re[3][3]{}, im[3][3]{};
                if (near)
                    for (auto [p, w] : a.near) {
                        auto [s, m] = potential(b, p);
                        P proj = p - b.normal * dot(p - b.v[0], b.normal);
                        for (std::size_t i = 0; i < a.basis.size(); ++i)
                            for (std::size_t j = 0; j < b.basis.size(); ++j)
                                im[i][j] += w / b.area *
                                            (k * dot(p - a.basis[i].opposite,
                                                     (proj - b.basis[j].opposite) * s + m) -
                                             4 * s / k);
                    }
                // Integrate the transverse radiation kernel directly. Separate
                // quadrature of the charge term can give negative radiated power.
                // (I + grad grad / k^2) sinc(u) = (sinc - j1/u) I + j2 rhat rhat.
                for (auto [p, w] : a.regular)
                    for (auto [q, v] : b.regular) {
                        P delta = p - q;
                        double d = length(delta), u = k * d;
                        double sinc = u == 0 ? 1 : std::sin(u) / u;
                        // Use the series near zero to avoid cancellation.
                        double u2 = u * u;
                        double j1u = u < .1
                                         ? 1. / 3 - u2 * (1. / 30 - u2 * (1. / 840 - u2 / 45360))
                                         : (sinc - std::cos(u)) / u2;
                        P axis = d == 0 ? P{} : delta * (1 / d);
                        double half = std::sin(.5 * u);
                        double t = d == 0 ? 0 : (near ? -2 * half * half : std::cos(u)) / d;
                        for (std::size_t i = 0; i < a.basis.size(); ++i)
                            for (std::size_t j = 0; j < b.basis.size(); ++j) {
                                P fi = p - a.basis[i].opposite, fj = q - b.basis[j].opposite;
                                double product = dot(fi, fj);
                                re[i][j] += w * v * k * k *
                                            ((sinc - j1u) * product +
                                             (3 * j1u - sinc) * dot(fi, axis) * dot(fj, axis));
                                im[i][j] += w * v * t * (k * product - 4 / k);
                            }
                    }
                for (std::size_t i = 0; i < a.basis.size(); ++i)
                    for (std::size_t j = 0; j < b.basis.size(); ++j) {
                        auto u = a.basis[i], v = b.basis[j];
                        double factor = eta / (4 * pi) * u.scale * v.scale;
                        r[u.id * n + v.id] += factor * re[i][j];
                        x[u.id * n + v.id] += factor * im[i][j];
                    }
            }
        }
        for (auto m : {&r, &x})
            for (std::size_t i = 0; i < n; ++i)
                for (std::size_t j = 0; j < i; ++j)
                    (*m)[i * n + j] = (*m)[j * n + i] = .5 * ((*m)[i * n + j] + (*m)[j * n + i]);
    }
};

// Cyclic Jacobi, column eigenvectors. Fixed traversal also fixes signs/ties.
Matrix diagonalize(Matrix& a, std::size_t n) {
    Matrix q(n * n);
    for (std::size_t i = 0; i < n; ++i)
        q[i * n + i] = 1;
    for (int sweep = 0; sweep < 80; ++sweep) {
        bool done = true;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = i + 1; j < n; ++j) {
                double& x = a[i * n + i];
                double& y = a[j * n + j];
                double z = a[i * n + j];
                if (std::abs(z) <= 2e-15 * (std::abs(x) + std::abs(y))) continue;
                done = false;
                double tau = (y - x) / (2 * z);
                double t = std::copysign(1., tau) / (std::abs(tau) + std::hypot(1., tau));
                double c = 1 / std::hypot(t, 1.), s = c * t;
                auto rotate = [&](double& u, double& v) {
                    double old = u;
                    u = c * u - s * v;
                    v = s * old + c * v;
                };
                x -= t * z;
                y += t * z;
                a[i * n + j] = a[j * n + i] = 0;
                for (std::size_t k = 0; k < n; ++k) {
                    rotate(q[k * n + i], q[k * n + j]);
                    if (k != i && k != j) {
                        rotate(a[k * n + i], a[k * n + j]);
                        a[i * n + k] = a[k * n + i];
                        a[j * n + k] = a[k * n + j];
                    }
                }
            }
        if (done) return q;
    }
    throw std::runtime_error("em.cma: eigensolver did not converge");
}

Matrix multiply(const Matrix& a, const Matrix& b, std::size_t n, bool transpose = false) {
    Matrix out(n * n);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t k = 0; k < n; ++k) {
            double u = transpose ? a[k * n + i] : a[i * n + k];
            for (std::size_t j = 0; j < n; ++j)
                out[i * n + j] += u * b[k * n + j];
        }
    return out;
}

// Maximum total absolute correlation, rectangular Hungarian assignment.
// Match against the entire new spectrum, including modes outside the report.
void track(const std::vector<CmaMode>& prev, std::vector<CmaMode>& next, const Matrix& r) {
    const auto n = next.size(), m = prev.size();
    Matrix corr(m * n), u(m + 1), v(n + 1);
    for (std::size_t i = 0; i < m; ++i) {
        Matrix a(n);
        for (std::size_t k = 0; k < n; ++k)
            for (std::size_t j = 0; j < n; ++j)
                a[k] += r[k * n + j] * prev[i].current[j];
        double norm = std::sqrt(std::inner_product(a.begin(), a.end(), prev[i].current.begin(), 0.));
        require(norm > 0 && std::isfinite(norm), "em.cma: vanished tracked mode");
        for (std::size_t j = 0; j < n; ++j) {
            corr[i * n + j] = std::inner_product(a.begin(), a.end(), next[j].current.begin(), 0.) / norm;
            require(std::isfinite(corr[i * n + j]), "em.cma: invalid correlation");
        }
    }
    std::vector<std::size_t> owner(n + 1), from(n + 1);
    for (std::size_t i = 1; i <= m; ++i) {
        owner[0] = i;
        std::size_t col = 0;
        Matrix slack(n + 1, 1e30);
        std::vector<bool> used(n + 1);
        do {
            used[col] = true;
            auto row = owner[col];
            double delta = 1e30;
            std::size_t best = 0;
            for (std::size_t j = 1; j <= n; ++j)
                if (!used[j]) {
                    double d = -std::abs(corr[(row - 1) * n + j - 1]) - u[row] - v[j];
                    if (d < slack[j]) {
                        slack[j] = d;
                        from[j] = col;
                    }
                    if (slack[j] < delta) {
                        delta = slack[j];
                        best = j;
                    }
                }
            for (std::size_t j = 0; j <= n; ++j) {
                if (used[j]) {
                    u[owner[j]] += delta;
                    v[j] -= delta;
                } else
                    slack[j] -= delta;
            }
            col = best;
        } while (owner[col]);
        do {
            owner[col] = owner[from[col]];
            col = from[col];
        } while (col);
    }
    std::vector<CmaMode> ordered(m);
    for (std::size_t j = 0; j < n; ++j)
        if (owner[j + 1]) {
            auto i = owner[j + 1] - 1;
            auto& mode = ordered[i] = std::move(next[j]);
            double z = corr[i * n + j];
            mode.correlation = std::abs(z);
            mode.ambiguous |= prev[i].ambiguous || mode.correlation < .7;
            // A second old mode can claim the same new current.
            for (std::size_t k = 0; k < m; ++k)
                if (k != i && std::abs(corr[k * n + j]) >= mode.correlation - .05) mode.ambiguous = true;
            for (std::size_t k = 0; k < n; ++k)
                if (k != j && std::abs(corr[i * n + k]) >= mode.correlation - .05) mode.ambiguous = true;
            if (z < 0)
                for (double& value : mode.current)
                    value = -value;
        }
    next = std::move(ordered);
}

struct Spectrum {
    Matrix diagonal, vectors;
    double minimum, maximum, tolerance;
};

Spectrum radiation_spectrum(const Matrix& r, std::size_t n) {
    Matrix d = r;
    auto q = diagonalize(d, n);
    double lo = d[0], hi = d[0];
    for (std::size_t i = 0; i < n; ++i) {
        double value = d[i * n + i];
        require(std::isfinite(value), "em.cma: invalid radiation eigenvalue");
        lo = std::min(lo, value);
        hi = std::max(hi, value);
    }
    double tol = 64 * n * std::numeric_limits<double>::epsilon() * hi;
    require(hi > 0 && lo >= -tol, "em.cma: radiation not positive semidefinite");
    return {std::move(d), std::move(q), lo, hi, tol};
}

// Use the infinity norm. Keep the original R in the residual so that the
// caller can see the effect of the correction even for a weak mode.
double residual(const Matrix& r, const Matrix& x, const CmaMode& mode) {
    const auto n = mode.current.size();
    double error = 0, scale = 0, peak = 0;
    for (std::size_t i = 0; i < n; ++i) {
        double row = 0, sum = 0;
        for (std::size_t j = 0; j < n; ++j) {
            double a = x[i * n + j], b = mode.lambda * r[i * n + j];
            row += (a - b) * mode.current[j];
            sum += std::abs(a) + std::abs(b);
        }
        require(std::isfinite(row) && std::isfinite(sum), "em.cma: invalid residual");
        error = std::max(error, std::abs(row));
        scale = std::max(scale, sum);
        peak = std::max(peak, std::abs(mode.current[i]));
    }
    return scale == 0 ? 0 : error / peak / scale;
}
}  // namespace

CmaSample characteristic_modes(const Matrix& r, const Matrix& x, std::size_t count, double floor) {
    auto n = static_cast<std::size_t>(std::sqrt(r.size()));
    require(
        n * n == r.size() && x.size() == r.size() && count > 0 && count <= n && floor >= 0 && floor < 1,
        "em.cma: invalid matrix or mode count");
    for (auto a : {&r, &x})
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j <= i; ++j)
                require(std::isfinite((*a)[i * n + j]) && (*a)[i * n + j] == (*a)[j * n + i],
                        "em.cma: invalid symmetry");
    auto [d, q, lo, hi, tol] = radiation_spectrum(r, n);
    CmaSample out{0, lo, std::max(0., floor * hi - lo), {}, {}};
    require(lo + out.diagonal_loading > tol, "em.cma: singular radiation, request regularization");
    for (std::size_t j = 0; j < n; ++j) {
        double scale = 1 / std::sqrt(d[j * n + j] + out.diagonal_loading);
        for (std::size_t i = 0; i < n; ++i)
            q[i * n + j] *= scale;
    }
    auto b = multiply(q, multiply(x, q, n), n, true);
    require(std::all_of(b.begin(), b.end(), [](double v) { return std::isfinite(v); }),
            "em.cma: unrepresentable whitened reactance");
    auto vectors = multiply(q, diagonalize(b, n), n);
    std::vector<std::size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](auto i, auto j) { return std::abs(b[i * n + i]) < std::abs(b[j * n + j]); });
    for (std::size_t i = 0; i < count; ++i) {
        auto j = order[i];
        double l = b[j * n + j];
        CmaMode mode{};
        // A degenerate eigenspace has no unique individual currents, even if
        // the eigensolver happens to return the same basis on successive steps.
        for (std::size_t k = 0; k < n; ++k)
            if (k != j && std::abs(l - b[k * n + k]) <= 1e-10 * std::max(1., std::abs(l)))
                mode.ambiguous = true;
        mode.lambda = l;
        mode.significance = 1 / std::hypot(1., l);
        mode.angle_deg = 180 - 180 / pi * std::atan(l);
        for (std::size_t k = 0; k < n; ++k)
            mode.current.push_back(vectors[k * n + j]);
        auto pivot = std::max_element(mode.current.begin(), mode.current.end(),
                                      [](double a, double c) { return std::abs(a) < std::abs(c); });
        if (*pivot < 0)
            for (double& value : mode.current)
                value = -value;
        mode.relative_residual = residual(r, x, mode);
        out.modes.push_back(std::move(mode));
    }
    return out;
}

std::vector<CmaSample> sweep_cma(const PecSurface& surface, const std::vector<double>& hz,
                                 std::size_t count, double floor) {
    Mesh mesh(surface);
    std::vector<CmaSample> out;
    require(!hz.empty(), "em.cma: empty sweep");
    for (double f : hz) {
        require(out.empty() || f > out.back().frequency_hz, "em.cma: unordered sweep");
        System z(mesh, f);
        auto sample = characteristic_modes(z.r, z.x, out.empty() ? count : mesh.edges.size(), floor);
        sample.frequency_hz = f;
        sample.edges = mesh.edges;
        if (!out.empty()) {
            for (std::size_t i = 0; i < mesh.edges.size(); ++i)
                z.r[i * mesh.edges.size() + i] += sample.diagonal_loading;
            track(out.back().modes, sample.modes, z.r);
        }
        for (auto& mode : sample.modes) {
            for (auto& face : mesh.faces) {
                P j{};
                for (auto a : face.basis)
                    j = j + (face.centre - a.opposite) * (a.scale * mode.current[a.id] / face.area);
                mode.centroid_current_a_m.push_back(j);
            }
            for (auto [a, b] : mesh.edges) {
                double l = length(surface.vertices_m[a] - surface.vertices_m[b]);
                mode.feed_mwc.push_back(l * mode.current[mode.feed_mwc.size()] / C(1, mode.lambda));
            }
            mode.feed_rank.resize(mesh.edges.size());
            std::iota(mode.feed_rank.begin(), mode.feed_rank.end(), 0);
            std::stable_sort(mode.feed_rank.begin(), mode.feed_rank.end(), [&](auto i, auto j) {
                return std::abs(mode.feed_mwc[i]) > std::abs(mode.feed_mwc[j]);
            });
        }
        out.push_back(std::move(sample));
    }
    return out;
}

double pec_scattering_m2(const PecSurface& surface, double hz, P dir, P pol) {
    require(std::abs(length(dir) - 1) < 1e-10 && std::abs(length(pol) - 1) < 1e-10 &&
                std::abs(dot(dir, pol)) < 1e-10,
            "em.cma: invalid plane wave");
    System system(Mesh(surface), hz, dir, pol);
    auto rhs = system.rhs;
    auto n = rhs.size();
    const auto spectrum = radiation_spectrum(system.r, n);
    if (spectrum.minimum < 0) {
        double load = spectrum.tolerance - spectrum.minimum;
        std::clog << "em.cma: minimum radiation eigenvalue " << spectrum.minimum
                  << ", diagonal loading " << load << ", relative correction "
                  << load / spectrum.maximum << '\n';
        for (std::size_t i = 0; i < n; ++i)
            system.r[i * n + i] += load;
    }
    std::vector<C> z(n * n);
    for (std::size_t i = 0; i < n * n; ++i)
        z[i] = {system.r[i], system.x[i]};
    // Solve the driven complex EFIE directly, without modal truncation.
    for (std::size_t i = 0; i < n; ++i) {
        auto p = i;
        for (auto j = i + 1; j < n; ++j)
            if (std::abs(z[j * n + i]) > std::abs(z[p * n + i])) p = j;
        require(std::abs(z[p * n + i]) > 0, "em.cma: singular scattering system");
        for (auto j = i; j < n; ++j)
            std::swap(z[i * n + j], z[p * n + j]);
        std::swap(rhs[i], rhs[p]);
        for (auto j = i + 1; j < n; ++j) {
            C t = z[j * n + i] / z[i * n + i];
            for (auto k = i + 1; k < n; ++k)
                z[j * n + k] -= t * z[i * n + k];
            rhs[j] -= t * rhs[i];
        }
    }
    double result = 0;
    for (auto i = n; i-- > 0;) {
        for (auto j = i + 1; j < n; ++j)
            rhs[i] -= z[i * n + j] * rhs[j];
        rhs[i] /= z[i * n + i];
        result += std::real(std::conj(system.rhs[i]) * rhs[i]);
    }
    require(result >= 0 && std::isfinite(result), "em.cma: invalid scattered power");
    return eta * result;
}
}  // namespace kr
