// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_sbr.hpp"
#include "kr/em3d_blackbox_comp.hpp"
#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr {
namespace {
using P = EmPoint;
using V = EmComplex3;
using C = EmPhasor;
constexpr double pi = std::numbers::pi, light = 299792458, eta = 376.730313668;
constexpr C j{0, 1};
void require(bool ok) {
    if (!ok) throw std::invalid_argument("em.sbr: invalid input or outside product-scale GO regime");
}
template <class T, class U> auto dot(T a, U b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
template <class T, class U> auto cross(T a, U b) {
    return std::array{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
template <class T> auto operator+(std::array<T, 3> a, std::array<T, 3> b) {
    for (int i = 0; i < 3; ++i)
        a[i] += b[i];
    return a;
}
template <class T> auto operator-(std::array<T, 3> a, std::array<T, 3> b) {
    for (int i = 0; i < 3; ++i)
        a[i] -= b[i];
    return a;
}
template <class T, class U> auto operator*(std::array<T, 3> a, U b) {
    return std::array{a[0] * b, a[1] * b, a[2] * b};
}
double length(P p) {
    return std::sqrt(dot(p, p));
}
P unit(P p) {
    double x = length(p);
    require(x > 0 && std::isfinite(x));
    return p * (1 / x);
}
double power(V a) {
    return std::norm(a[0]) + std::norm(a[1]) + std::norm(a[2]);
}
double db(double p) {
    require(std::isfinite(p));
    return 10 * std::log10(std::max(1e-30, p));
}
V radiation(P look, V current, V magnetic) {
    return (look * dot(current, look) - current) * eta + cross(look, magnetic);
}
struct Box {
    P lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    void include(P p) {
        for (int a = 0; a < 3; ++a) {
            require(std::isfinite(p[a]));
            lo[a] = std::min(lo[a], p[a]);
            hi[a] = std::max(hi[a], p[a]);
        }
    }
    bool intersects(P p, P d, double far) const {
        double near = 0;
        for (int a = 0; a < 3; ++a) {
            if (d[a] == 0) {
                if (p[a] < lo[a] || p[a] > hi[a]) return false;
                continue;
            }
            double l = (lo[a] - p[a]) / d[a], h = (hi[a] - p[a]) / d[a];
            near = std::max(near, std::min(l, h));
            far = std::min(far, std::max(l, h));
        }
        return near <= far + 1e-12;
    }
};
struct Hit {
    double t = std::numeric_limits<double>::infinity();
    std::size_t id = ~std::size_t{};
};
struct Node : Box {
    std::size_t begin = 0, end = 0, left = 0, right = 0;
};
struct Tree {
    const std::vector<EmSbrTriangle>& mesh;
    std::vector<std::size_t> order;
    std::vector<Node> nodes;
    explicit Tree(const std::vector<EmSbrTriangle>& m) : mesh(m), order(m.size()) {
        std::iota(order.begin(), order.end(), 0);
        build(0, m.size());
    }
    std::size_t build(std::size_t begin, std::size_t end) {
        Node n;
        n.begin = begin;
        n.end = end;
        for (auto i = begin; i < end; ++i) {
            auto& f = mesh[order[i]];
            n.include(f.a);
            n.include(f.b);
            n.include(f.c);
        }
        auto index = nodes.size();
        nodes.push_back(n);
        if (end - begin > 4) {
            auto span = n.hi - n.lo;
            auto axis = std::max_element(span.begin(), span.end()) - span.begin();
            auto key = [&](std::size_t i) {
                auto& t = mesh[i];
                return std::pair{t.a[axis] + t.b[axis] + t.c[axis], i};
            };
            std::sort(order.begin() + begin, order.begin() + end,
                      [&](auto i, auto k) { return key(i) < key(k); });
            auto mid = (begin + end) / 2;
            nodes[index].left = build(begin, mid);
            nodes[index].right = build(mid, end);
        }
        return index;
    }
    // Require a gap of at least one wavelength on a separating axis.
    // The box check excludes distant nodes. The face and edge axes also
    // detect a close triangle when all its vertices are far from the tile.
    void check_gap(P p, P u, P v, double gap, std::size_t index = 0) const {
        const auto& n = nodes[index];
        auto clear = [&](P axis, double low, double high) {
            double radius = .5 * (std::abs(dot(axis, u)) + std::abs(dot(axis, v)));
            double limit = radius + gap * length(axis);
            return limit > 0 && (low >= limit || high <= -limit);
        };
        for (int a = 0; a < 3; ++a) {
            P axis{};
            axis[a] = 1;
            if (clear(axis, n.lo[a] - p[a], n.hi[a] - p[a])) return;
        }
        if (n.left) {
            check_gap(p, u, v, gap, n.left);
            check_gap(p, u, v, gap, n.right);
            return;
        }
        for (auto i = n.begin; i < n.end; ++i) {
            const auto& f = mesh[order[i]];
            auto separated = [&](P axis) {
                double a = dot(f.a - p, axis), b = dot(f.b - p, axis), c = dot(f.c - p, axis);
                return clear(axis, std::min({a, b, c}), std::max({a, b, c}));
            };
            auto normal = cross(f.b - f.a, f.c - f.a);
            if (separated(normal) || separated(cross(u, v))) continue;
            bool safe = false;
            for (auto edge : {f.b - f.a, f.c - f.b, f.a - f.c})
                safe |= separated(cross(edge, u)) || separated(cross(edge, v)) ||
                        separated(cross(edge, normal));
            if (!safe)
                throw std::invalid_argument("em.sbr: source gap below one wavelength requires full-wave analysis");
        }
    }
    void trace(P p, P d, Hit& hit, std::size_t index = 0) const {
        auto& n = nodes[index];
        if (!n.intersects(p, d, hit.t)) return;
        if (n.left) {
            trace(p, d, hit, n.left);
            trace(p, d, hit, n.right);
            return;
        }
        for (auto i = n.begin; i < n.end; ++i) {
            auto id = order[i];
            auto& f = mesh[id];
            auto u = f.b - f.a, v = f.c - f.a, h = cross(d, v), r = p - f.a;
            double det = dot(u, h);
            if (std::abs(det) < 1e-14 * length(u) * length(v)) continue;
            double x = dot(r, h) / det, y = dot(d, cross(r, u)) / det, t = dot(v, cross(r, u)) / det;
            if (x >= -1e-12 && y >= -1e-12 && x + y <= 1 + 1e-12 && t > 1e-10 &&
                (t < hit.t || (t == hit.t && id < hit.id)))
                hit = {t, id};
        }
    }
};
// Recurse from the far air termination. Admittances are for tangential E.
// De-embed the displaced air so a unit-index stack is invisible.
struct Coeff {
    C r, t;
};
Coeff fresnel(const EmSbrSurface& s, double cosine, double k, bool tm, bool reverse) {
    double cos2 = cosine * cosine;
    auto adm = [&](C eps) -> C {
        C q = std::sqrt((eps - 1.) + cos2);
        return tm ? eps / q : q;
    };
    C air = adm(1);
    if (s.stack.empty()) {
        if (!s.conductivity_s_m) return {-1., 0.};
        C y = adm(C{1, -s.conductivity_s_m * eta / k});
        return {(air - y) / (air + y), 0.};
    }
    C next = air, r = 0, t = 1;
    double thickness = 0;
    for (std::size_t i = s.stack.size(); i > 0; --i) {
        auto l = s.stack[reverse ? s.stack.size() - i : i - 1];
        C eps = l.dk * C(1, -l.loss_tangent), y = adm(eps), rho = (y - next) / (y + next);
        C phase = std::exp(-j * k * l.thickness_m * std::sqrt((eps - 1.) + cos2));
        t *= phase * (1. + rho) / (1. + rho * r);
        r = phase * phase * (rho + r) / (1. + rho * r);
        next = y;
        thickness += l.thickness_m;
    }
    auto rho = (air - next) / (air + next);
    return {(rho + r) / (1. + rho * r),
            t * (1. + rho) / (1. + rho * r) * std::exp(j * k * thickness * cosine)};
}
struct Sum {
    std::vector<V> field, free;
    std::size_t hits = 0, edges = 0;
    bool truncated = false;
    explicit Sum(std::size_t n) : field(n), free(n) {}
};
// Interpolate in Cartesian coordinates across the azimuth seam and poles.
// Remove the small longitudinal component after interpolation.
V polarized(const FarFieldGrid& g, P d) {
    double t = std::acos(std::clamp(d[2], -1., 1.)) * g.theta_intervals / pi;
    double f = std::atan2(d[1], d[0]) * g.phi_count / (2 * pi);
    if (f < 0) f += g.phi_count;
    auto row = std::min(static_cast<unsigned>(t), g.theta_intervals - 1);
    auto col = static_cast<unsigned>(f);
    auto sample = [&](unsigned r, unsigned c) {
        c %= g.phi_count;
        double theta = pi * r / g.theta_intervals, phi = 2 * pi * c / g.phi_count;
        const auto& field = g.fields[std::size_t(r) * g.phi_count + c];
        P et{std::cos(theta) * std::cos(phi), std::cos(theta) * std::sin(phi), -std::sin(theta)};
        P ep{-std::sin(phi), std::cos(phi), 0};
        return et * field.e_theta + ep * field.e_phi;
    };
    auto ring = [&](unsigned r) {
        return sample(r, col) * (1 - (f - col)) + sample(r, col + 1) * (f - col);
    };
    V e = ring(row) * (1 - (t - row)) + ring(row + 1) * (t - row);
    return e - d * dot(e, d);
}
struct Solver {
    const EmSbrScene& s;
    Tree tree;
    double k;
    const RadiationBin* bin;

    // Equivalent electric and magnetic currents on the exiting wavefront.
    void tube(P p, P d, V e, double area, unsigned depth, Sum& out, P exit_normal,
              const EmRayTile* launch = nullptr, double path = 0) const {
        if (!launch && power(e) == 0) return;
        Hit hit;
        tree.trace(p, d, hit);
        if (!std::isfinite(hit.t)) {
            if (bin) return; // The sphere already supplies the direct field.
            for (std::size_t i = 0; i < s.look.size(); ++i) {
                auto l = s.look[i];
                // Each outgoing sheet radiates only into its own exterior half space.
                if (!launch && dot(l, exit_normal) <= 0) continue;
                V field = launch ? radiation(l, launch->j, launch->m)
                                 : radiation(l, e * (-1 / eta), cross(d, e) * -1.);
                out.field[i] = out.field[i] + field * (j * k * area / (4 * pi) * std::exp(j * k * dot(l, p)));
            }
            return;
        }
        if (depth == s.bounces) {
            out.truncated = true;
            return;
        }
        ++out.hits;
        auto& f = s.mesh[hit.id];
        auto& material = s.surfaces[f.surface];
        P normal = unit(cross(f.b - f.a, f.c - f.a));
        bool reverse = dot(normal, d) > 0;
        if (reverse) normal = normal * (-1.);
        double cosine = std::clamp(-dot(normal, d), 0., 1.);
        P te = cross(normal, d);
        if (length(te) < 1e-12) te = cross(d, std::abs(d[0]) < .8 ? P{1, 0, 0} : P{0, 1, 0});
        te = unit(te);
        P tm = cross(te, d), reflected = d + normal * (2 * cosine);
        auto a = fresnel(material, cosine, k, false, reverse),
             b = fresnel(material, cosine, k, true, reverse);
        P q = p + d * hit.t;
        C phase = std::exp(-j * k * hit.t), es = dot(te, e) * phase, ep = dot(tm, e) * phase;
        V reflected_e = te * (es * a.r) - cross(te, reflected) * (ep * b.r);
        V transmitted_e = te * (es * a.t) + tm * (ep * b.t);
        path += hit.t;
        if (bin) {
            // Radial tubes carry rE and solid angle. The area is
            // r^2 dOmega / cos(i). Integrate the jumps in H and E on
            // each face. For PEC this gives J = 2 n x H and M = 0.
            V delta = e * phase - transmitted_e;
            V electric = cross(normal, cross(d, delta) + cross(reflected, reflected_e)) * (1 / eta);
            V magnetic = cross(normal, delta + reflected_e) * -1.;
            C weight = j * k * (path * area / (4 * pi * cosine));
            for (std::size_t i = 0; i < s.look.size(); ++i) {
                auto l = s.look[i];
                out.field[i] = out.field[i] + radiation(l, electric, magnetic) *
                               (weight * std::exp(j * k * dot(l, q)));
            }
        }
        tube(q, reflected, reflected_e, area, depth + 1, out, normal, nullptr, path);
        if (!material.stack.empty())
            tube(q, d, transmitted_e, area, depth + 1, out, normal * (-1.), nullptr, path);
    }
    // First-order PTD fringe current on exposed straight PEC rims. Clip
    // the edge against each projected launch tile. Subtract the PO pole
    // from the Sommerfeld soft/hard half-plane terms on the lit side.
    void fringe(Sum& out) const {
        using Edge = std::pair<P, P>;
        std::map<Edge, std::vector<P>> edges;
        for (auto& f : s.mesh) {
            auto& mat = s.surfaces[f.surface];
            if (!mat.stack.empty() || mat.conductivity_s_m) continue;
            auto edge = [&](P a, P b, P inner) { edges[std::minmax(a, b)].push_back(inner); };
            edge(f.a, f.b, f.c);
            edge(f.b, f.c, f.a);
            edge(f.c, f.a, f.b);
        }
        for (auto& [pair, opposite] : edges) {
            if (opposite.size() != 1) continue;
            auto [a, b] = pair;
            auto z = unit(b - a), x = unit(opposite[0] - a - z * dot(opposite[0] - a, z));
            auto segment = [&](P mid, P d, V e, double distance, double width) {
                if (power(e) == 0) return;
                auto y = cross(z, x);
                if (dot(d, y) > 0) y = y * (-1.);
                if (dot(d, y) > -1e-9) return;
                Hit hit;
                tree.trace(mid - d * distance, d, hit);
                if (hit.t < distance - 1e-9) return;
                double incidence = std::atan2(-dot(d, y), -dot(d, x));
                auto soft = unit(z - d * dot(d, z));
                for (std::size_t i = 0; i < s.look.size(); ++i) {
                    auto l = s.look[i];
                    if (dot(l, y) <= 1e-9) continue;
                    double obs = std::atan2(dot(l, y), dot(l, x));
                    // sec(t)-tan(t) in its regular form at the reflection boundary.
                    auto residual = [](double t) { return std::cos(t) / (1 + std::sin(t)); };
                    double m = residual((obs - incidence) * .5), p = residual((obs + incidence) * .5);
                    auto axis = unit(z - l * dot(l, z));
                    auto wave =
                        axis * (dot(e, soft) * (m - p)) + cross(l, axis) * (dot(e, cross(d, soft)) * (m + p));
                    double arg = .5 * k * width * dot(l - d, z);
                    double span = width * (arg == 0 ? 1 : std::sin(arg) / arg);
                    out.field[i] =
                        out.field[i] - wave * (span / (4 * pi) * std::exp(j * k * (dot(l, mid) - distance)));
                    ++out.edges;
                }
            };
            if (bin) {
                // Resolve the change in spherical phase along each rim.
                double span = length(b - a);
                auto pieces = static_cast<unsigned>(std::ceil(2 * k * span / pi));
                double width = span / pieces;
                for (unsigned i = 0; i < pieces; ++i) {
                    auto mid = a + z * ((i + .5) * width);
                    auto ray = mid - bin->origin_m;
                    double distance = length(ray);
                    auto d = unit(ray);
                    segment(mid, d, polarized(bin->grid, d) * (1 / distance), distance, width);
                }
            }
            for (auto& tile : s.source) {
                auto d = tile.direction;
                double lo = 0, hi = length(b - a);
                auto clip = [&](P axis, double low, double high) {
                    double p = dot(a - tile.centre_m, axis), q = dot(z, axis);
                    if (std::abs(q) < 1e-14) {
                        if (p < low || p > high) hi = -1;
                        return;
                    }
                    double l = (low - p) / q, h = (high - p) / q;
                    lo = std::max(lo, std::min(l, h));
                    hi = std::min(hi, std::max(l, h));
                };
                clip(tile.u_m, -.5 * dot(tile.u_m, tile.u_m), .5 * dot(tile.u_m, tile.u_m));
                clip(tile.v_m, -.5 * dot(tile.v_m, tile.v_m), .5 * dot(tile.v_m, tile.v_m));
                clip(d, 0, 2);
                if (hi <= lo) continue;
                auto mid = a + z * ((hi + lo) * .5);
                double distance = dot(mid - tile.centre_m, d);
                segment(mid, d, radiation(d, tile.j, tile.m) * .5, distance, hi - lo);
            }
        }
    }
    Sum run(unsigned factor) const {
        unsigned n = s.density;
        std::size_t per_tile = n * n * factor;
        std::size_t count = (bin ? 2 : s.source.size()) * per_tile;
        // Fixed reduction blocks independent of the worker count.
        std::vector<Sum> parts(std::min<std::size_t>(count, 64), Sum(s.look.size()));
        auto work = [&](unsigned worker) {
            for (auto block = std::size_t(worker); block < parts.size(); block += s.threads) {
                auto& sum = parts[block];
                for (auto r = block; r < count; r += parts.size()) {
                    // Two opposite quarter-cell offsets refine both marginals.
                    // Alternate the diagonal to avoid a preferred orientation.
                    unsigned columns = bin ? 2 * n : n;
                    auto x = r / factor % columns, y = r / factor / columns % n;
                    double du = factor == 1 ? 0 : r % 2 ? .25 : -.25;
                    double dv = (x + y) % 2 ? -du : du;
                    if (bin) {
                        double step = pi / n, phi = step * (x + .5 + du);
                        double theta = step * (y + .5 + dv);
                        P d{std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)};
                        double solid = 2 * step * std::sin(theta) * std::sin(step / (2 * factor));
                        tube(bin->origin_m, d, polarized(bin->grid, d), solid, 0, sum, {});
                        continue;
                    }
                    auto& t = s.source[r / per_tile];
                    auto d = t.direction;
                    auto p = t.centre_m + t.u_m * ((x + .5 + du) / n - .5) + t.v_m * ((y + .5 + dv) / n - .5);
                    double area = length(cross(t.u_m, t.v_m)) / per_tile;
                    V e = radiation(d, t.j, t.m) * .5;
                    for (std::size_t i = 0; i < s.look.size(); ++i) {
                        auto l = s.look[i];
                        auto field = radiation(l, t.j, t.m);
                        sum.free[i] =
                            sum.free[i] + field * (j * k * area / (4 * pi) * std::exp(j * k * dot(l, p)));
                    }
                    tube(p, d, e, area, 0, sum, {}, &t);
                }
            }
        };
        std::vector<std::future<void>> jobs;
        for (unsigned i = 1; i < s.threads; ++i)
            jobs.push_back(std::async(std::launch::async, work, i));
        work(0);
        for (auto& job : jobs)
            job.get();
        Sum total(s.look.size());
        for (auto& part : parts) {
            total.truncated |= part.truncated;
            total.hits += part.hits;
            for (std::size_t i = 0; i < s.look.size(); ++i) {
                total.field[i] = total.field[i] + part.field[i];
                total.free[i] = total.free[i] + part.free[i];
            }
        }
        if (bin) {
            for (std::size_t i = 0; i < s.look.size(); ++i) {
                auto l = s.look[i];
                total.free[i] = polarized(bin->grid, l) * std::exp(j * k * dot(l, bin->origin_m));
                total.field[i] = total.field[i] + total.free[i];
            }
        }
        fringe(total);
        return total;
    }
};

void validate(const EmSbrScene& s, double lambda, const RadiationBin* bin) {
    require(s.hz > 0 && std::isfinite(s.hz) && s.incident_w > 0 && std::isfinite(s.incident_w));
    require(!s.look.empty() && s.look.size() <= 4096 && (bin || !s.source.empty()) && s.source.size() <= 65536);
    require(s.threads > 0 && s.threads <= 64 && s.density > 0 && s.density <= 1024 && s.bounces > 0 &&
            s.bounces <= 12);
    require(s.receive_gain > 0 && std::isfinite(s.receive_gain) && std::isfinite(s.separation_m) &&
            s.separation_m >= 0);
    for (auto l : s.look)
        require(std::abs(length(l) - 1) < 1e-10);
    if (s.separation_m > 0 && s.separation_m < lambda)
        throw std::invalid_argument("em.sbr: receiver below one wavelength requires full-wave analysis");
    require(s.separation_m <= std::min(1., 250 * lambda));
    Box scene;
    if (bin) scene.include(bin->origin_m);
    for (auto& t : s.source) {
        auto d = t.direction, u = unit(t.u_m), v = unit(t.v_m);
        require(std::abs(length(d) - 1) < 1e-10 &&
                std::abs(dot(u, v)) + std::abs(dot(u, d)) + std::abs(dot(v, d)) < 1e-10);
        require(std::isfinite(power(t.j) + power(t.m)) &&
                std::abs(dot(d, t.j)) + std::abs(dot(d, t.m)) < 1e-10);
        for (double x : {-.5, .5})
            for (double y : {-.5, .5})
                scene.include(t.centre_m + t.u_m * x + t.v_m * y);
    }
    for (auto& m : s.surfaces) {
        require(m.stack.size() <= 64 && std::isfinite(m.conductivity_s_m) && m.conductivity_s_m >= 0 &&
                (m.stack.empty() || !m.conductivity_s_m));
        double depth = 0;
        for (auto& l : m.stack) {
            require(l.dk >= 1 && l.loss_tangent >= 0 && l.thickness_m > 0 &&
                    std::isfinite(l.dk + l.loss_tangent + l.thickness_m));
            depth += l.thickness_m;
        }
        require(depth <= std::min(1., 250 * lambda));
    }
    // Enforce the lower size limit per connected scatterer, never per
    // triangle. A small isolated feature cannot hide in a large scene.
    std::vector<std::size_t> parent(s.mesh.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](std::size_t i) {
        while (i != parent[i]) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    std::map<P, std::size_t> owners;
    for (std::size_t i = 0; i < s.mesh.size(); ++i) {
        auto& f = s.mesh[i];
        require(f.surface < s.surfaces.size());
        unit(cross(f.b - f.a, f.c - f.a));
        for (P p : {f.a, f.b, f.c}) {
            scene.include(p);
            auto [pos, fresh] = owners.emplace(p, i);
            if (!fresh) parent[root(i)] = root(pos->second);
        }
    }
    std::map<std::size_t, Box> objects;
    for (auto& [point, id] : owners)
        objects[root(id)].include(point);
    for (auto& entry : objects) {
        auto extent = entry.second.hi - entry.second.lo;
        if (*std::max_element(extent.begin(), extent.end()) < lambda)
            throw std::invalid_argument("em.sbr: sub-wavelength scatterer requires full-wave analysis");
    }
    require(length(scene.hi - scene.lo) <= std::min(1., 250 * lambda));
}
EmSbrResult solve(const EmSbrScene& s, const RadiationBin* bin) {
    double lambda = light / s.hz;
    validate(s, lambda, bin);
    Solver solver{s, Tree(s.mesh), 2 * pi / lambda, bin};
    if (bin) solver.tree.check_gap(bin->origin_m, {}, {}, lambda);
    for (const auto& t : s.source)
        solver.tree.check_gap(t.centre_m, t.u_m, t.v_m, lambda);
    auto coarse = solver.run(1), fine = solver.run(2);
    EmSbrResult out;
    if (std::any_of(s.source.begin(), s.source.end(), [](const auto& t) { return t.component_source; }))
        out.disclosure = em_disclosure;
    out.hits = fine.hits;
    out.edge_terms = fine.edges;
    out.field = std::move(fine.field);
    out.shift_db = std::abs(db(power(coarse.field[0])) - db(power(out.field[0])));
    bool sampled = !bin || s.mesh.empty() || (fine.hits && coarse.hits);
    if (sampled && out.shift_db <= .5 && !fine.truncated && !coarse.truncated && power(out.field[0]) > 1e-30)
        out.status = FdtdGain::valid;
    std::vector<double> delta;
    for (std::size_t i = 0; i < s.look.size(); ++i) {
        double p = power(out.field[i]);
        out.gain_dbi.push_back(db(2 * pi * p / (eta * s.incident_w)));
        delta.push_back(db(power(fine.free[i])) - db(p));
    }
    auto peak = std::max_element(out.gain_dbi.begin(), out.gain_dbi.end()) - out.gain_dbi.begin();
    out.squint_deg = std::acos(std::clamp(dot(s.look[0], s.look[peak]), -1., 1.)) * 180 / pi;
    auto [low, high] = std::minmax_element(delta.begin(), delta.end());
    out.boresight_loss_db = delta[0];
    out.shadow_ripple_db = *high - *low;
    if (s.separation_m > 0) {
        out.abs_s21 = std::sqrt(2 * pi * power(out.field[0]) * s.receive_gain / (eta * s.incident_w)) *
                      lambda / (4 * pi * s.separation_m);
        require(std::isfinite(*out.abs_s21));
    }
    return out;
}
} // namespace

EmSbrResult solve_em3d_sbr(const EmSbrScene& s) {
    return solve(s, nullptr);
}

EmSbrResult solve_em3d_sbr(EmSbrScene s, const RadiationBin& bin) {
    require(s.source.empty() && (s.hz == 0 || s.hz == bin.hz) &&
            (s.incident_w == 0 || s.incident_w == bin.power.incident_w));
    s.hz = bin.hz;
    s.incident_w = bin.power.incident_w;
    auto gain = far_field_metrics(bin.grid, bin.s11, bin.power).gain;
    auto result = solve(s, &bin);
    if (result.status == FdtdGain::valid) result.status = gain;
    return result;
}
} // namespace kr
