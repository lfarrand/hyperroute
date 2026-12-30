// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/package_codesign.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using namespace package;
using Pins = std::map<std::string, const Terminal*>;
constexpr double pi = std::numbers::pi;

void require(bool condition, const std::string& error) {
    if (!condition) throw std::invalid_argument(error);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool nonnegative(double x) { return x >= 0 && std::isfinite(x); }

template <class T> T lookup(std::string_view key, std::initializer_list<std::string_view> labels) {
    auto it = std::find(labels.begin(), labels.end(), key);
    require(it != labels.end(), "unknown terminal type");
    return static_cast<T>(it - labels.begin());
}

Point operator+(Point a, Point b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Point operator*(Point a, double b) { return {a.x * b, a.y * b, a.z * b}; }
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(Point a) { return std::sqrt(dot(a, a)); }

bool supply(Role r) { return r == Role::power || r == Role::ground; }
bool end(Kind k) { return k == Kind::pcb || k == Kind::receiver; }
bool bump(Kind k) { return k == Kind::c4 || k == Kind::microbump; }

const Terminal& pin(const Pins& pins, const std::string& id) {
    auto it = pins.find(id);
    require(it != pins.end(), "unknown_pin " + id);
    return *it->second;
}

Pins connect(const Design& d, Report& out) {
    Pins pins;
    std::set<std::string> returns, signals, used;
    std::map<std::string, Role> roles;
    for (const auto& t : d.terminals) {
        require(!t.id.empty() && pins.emplace(t.id, &t).second, "duplicate_pin " + t.id);
        require(length(t.position) < 1e6, "invalid_position " + t.id);
        if (t.role == Role::nc) {
            require(t.next.empty(), "connected_nc " + t.id);
            continue;
        }
        require(!t.net.empty(), "missing_net " + t.id);
        if (t.kind == Kind::pad && t.role == Role::ground) returns.insert(t.net);
    }
    require(!pins.empty() && !d.expected.empty(), "missing_internal_map");
    for (const auto& [id, path] : d.expected) {
        const auto& root = pin(pins, id);
        require(root.kind == Kind::pad && root.role != Role::nc && !path.empty(), "invalid_root " + id);
        if (roles.emplace(root.net, root.role).first->second != root.role)
            out.errors.push_back("net_role_conflict " + id);
        if (!supply(root.role) && !signals.insert(root.net).second)
            out.errors.push_back("duplicate_signal " + id);
        if (root.role != Role::ground && !returns.contains(root.reference))
            out.errors.push_back("floating_reference " + id);
        auto& visited = out.paths[id];
        visited.push_back(id);
        used.insert(id);
        const Terminal* t = &root;
        for (const auto& expected : path) {
            const auto boundary = t->id + " -> " + expected;
            if (t->next.empty() || !pins.contains(t->next)) {
                out.errors.push_back((supply(root.role) ? "floating_supply " : "open ") + boundary);
                break;
            }
            if (t->next != expected) out.errors.push_back("pin_swap " + boundary + " got " + t->next);
            t = pins.at(t->next);
            visited.push_back(t->id);
            if (!used.insert(t->id).second && !supply(root.role)) out.errors.push_back("short " + boundary);
            if (t->role == Role::nc) out.errors.push_back("connected_nc " + boundary);
            if (t->role != root.role) out.errors.push_back("polarity_or_role " + boundary);
            if (t->net != root.net || t->reference != root.reference)
                out.errors.push_back("net_mismatch " + boundary);
            if (t->id != expected) break;
            if (t->kind == Kind::pad || (end(t->kind) && !t->next.empty()))
                out.errors.push_back("invalid_boundary " + boundary);
        }
        if (!end(t->kind) || !t->next.empty()) out.errors.push_back("unmapped_endpoint " + t->id);
    }
    for (const auto& [id, t] : pins)
        if (t->role != Role::nc && (!used.contains(id) || (t->kind == Kind::pad && !d.expected.contains(id))))
            out.errors.push_back((supply(t->role) ? "floating_supply " : "unmapped ") + id);
    return pins;
}

// Closest points of two finite 3D segments. Re-project after clamping the second parameter.
double distance(Point a, Point b, Point c, Point d) {
    const Point u = b - a, v = d - c, w = a - c;
    const double uu = dot(u, u), vv = dot(v, v), uv = dot(u, v), uw = dot(u, w), vw = dot(v, w);
    require(positive(uu) && positive(vv), "degenerate_segment");
    const double det = uu * vv - uv * uv;
    double s = det > 0 ? std::clamp((uv * vw - vv * uw) / det, 0., 1.) : 0;
    const double t = std::clamp((vw + uv * s) / vv, 0., 1.);
    s = std::clamp((uv * t - uw) / uu, 0., 1.);
    return length(w + u * s - v * t);
}

struct Loop {
    std::vector<Point> line;
    double error = 0;
};

Loop wire(const Bond& b, Point a, Point z, const Rules& r, Report& out) {
    const double span = std::hypot(z.x - a.x, z.y - a.y);
    require((b.points == 4 || b.points == 5) && positive(span) && positive(b.diameter_mm) && positive(b.peak_mm)
                && a.z + b.peak_mm >= z.z && std::isfinite(b.sweep_mm),
            "invalid_loop " + b.pad);
    // JEDEC-style heel, peak, optional shoulder and stitch. Each side of
    // the peak is parabolic with zero vertical slope at the peak.
    const Point normal{(a.y - z.y) / span, (z.x - a.x) / span, 0};
    const double apex = b.points == 4 ? 0.4 : 0.5;
    auto at = [&](double t) {
        Point p = a + (z - a) * t + normal * (4 * t * (1 - t) * b.sweep_mm);
        const double x = (t - apex) / (t < apex ? apex : 1 - apex);
        const double top = a.z + b.peak_mm;
        p.z = top - (top - (t < apex ? a.z : z.z)) * x * x;
        return p;
    };
    Wire w{b.pad, {a, at(0.15), at(apex)}, 0, 0, 0, 180};
    if (b.points == 5) w.profile.push_back(at(0.8));
    w.profile.push_back(z);
    for (size_t i = 1; i + 1 < w.profile.size(); ++i) {
        auto u = w.profile[i - 1] - w.profile[i], v = w.profile[i + 1] - w.profile[i];
        w.bend_deg = std::min(w.bend_deg,
                              180 / pi * std::acos(std::clamp(dot(u, v) / (length(u) * length(v)), -1., 1.)));
    }
    Loop loop{{a}, 0};
    for (int i = 1; i <= 40; ++i) {
        const auto p = at(i / 40.);
        // A quadratic's maximum deviation from its chord is at the midpoint.
        loop.error = std::max(loop.error, length(at((i - 0.5) / 40.) - (loop.line.back() + p) * 0.5));
        w.length_mm += length(p - loop.line.back());
        loop.line.push_back(p);
    }
    const double radius = b.diameter_mm / 2;
    require(w.length_mm > b.diameter_mm && positive(w.length_mm), "invalid_aspect " + b.pad);
    const double rho = b.metal == Metal::gold ? 2.44e-8 : b.metal == Metal::copper ? 1.68e-8 : 2.82e-8;
    w.resistance_ohm = rho * 1e3 * w.length_mm / (pi * radius * radius);
    // Rosa round-wire partial self inductance, uniform current, lengths in mm.
    w.inductance_nh = 0.2 * w.length_mm * (std::log(2 * w.length_mm / radius) - 0.75 + radius / w.length_mm);
    require(positive(w.inductance_nh) && positive(w.resistance_ohm), "wire_range " + b.pad);
    if (span > r.max_span_mm) out.errors.push_back("span " + b.pad);
    if (w.bend_deg < r.min_bend_deg) out.errors.push_back("bend " + b.pad);
    if (a.z + b.peak_mm + radius + r.mold_gap_mm > r.mold_top_mm) out.errors.push_back("mold " + b.pad);
    out.wires.push_back(w);
    return loop;
}

void bonds(const Design& d, const Pins& pins, Report& out) {
    std::map<std::string, Loop> loops;
    const auto& r = d.rules;
    require(std::isfinite(r.mold_top_mm) && nonnegative(r.mold_gap_mm) && nonnegative(r.wire_gap_mm)
                && positive(r.max_span_mm) && nonnegative(r.min_bend_deg) && r.min_bend_deg <= 180,
            "wire_rules");
    for (const auto& b : d.bonds) {
        const auto& a = pin(pins, b.pad);
        const auto& z = pin(pins, a.next);
        require(a.kind == Kind::pad && z.kind == Kind::finger && !loops.contains(b.pad), "bond_map " + b.pad);
        loops.emplace(b.pad, wire(b, a.position, z.position, r, out));
    }
    for (const auto& [id, t] : pins)
        if (t->kind == Kind::pad && !t->next.empty() && pin(pins, t->next).kind == Kind::finger)
            require(loops.contains(id), "missing_loop " + id);
    for (size_t i = 0; i < d.bonds.size(); ++i)
        for (size_t j = 0; j < i; ++j) {
            const auto& a = d.bonds[j];
            const auto& b = d.bonds[i];
            const auto& x = loops.at(a.pad);
            const auto& y = loops.at(b.pad);
            const double radii = (a.diameter_mm + b.diameter_mm) / 2;
            double gap = std::numeric_limits<double>::max(), mutual = 0;
            for (size_t k = 1; k < x.line.size(); ++k)
                for (size_t l = 1; l < y.line.size(); ++l) {
                    const auto p = x.line[k - 1], q = x.line[k], u = y.line[l - 1], v = y.line[l];
                    gap = std::min(gap, distance(p, q, u, v));
                    // Neumann integral, midpoint quadrature. Bound the singularity for rejected crossings.
                    mutual += 0.1 * dot(q - p, v - u) / std::max(radii, length((p + q - u - v) * 0.5));
                }
            gap -= radii + x.error + y.error;
            if (gap < r.wire_gap_mm) out.errors.push_back("wire_clearance " + a.pad + " " + b.pad);
            out.pairs.push_back({a.pad, b.pad, gap, mutual});
        }
}

void fanout(const Design& d, const Pins& pins, Report& out) {
    const auto& r = d.rules;
    require(positive(r.pitch_mm) && positive(r.width_mm) && nonnegative(r.space_mm) && positive(r.density_a_mm2)
                && positive(r.activation_ev) && positive(r.exponent) && positive(r.blech_a_mm)
                && positive(r.height_mm),
            "fanout_rules");
    std::set<std::string> ids;
    for (const auto& b : d.bumps) {
        const auto& t = pin(pins, b.id);
        require(bump(t.kind) && ids.insert(b.id).second && !b.array.empty() && positive(b.diameter_mm)
                    && nonnegative(b.current_a) && positive(b.temperature_c + 273.15),
                "invalid_bump " + b.id);
        for (const auto& other : d.bumps) {
            if (&other == &b) break;
            if (other.array != b.array) continue;
            const auto p = t.position - pin(pins, other.id).position;
            if (std::hypot(p.x, p.y) < std::max(r.pitch_mm, (b.diameter_mm + other.diameter_mm) / 2))
                out.errors.push_back("pitch " + b.id + " " + other.id);
        }
        if (!supply(t.role)) continue;
        // Conservative intersection of a jL ceiling and Black's constant-lifetime curve.
        const double kelvin = b.temperature_c + 273.15;
        const double factor =
            std::exp(r.activation_ev / (8.617333262e-5 * r.exponent) * (1 / kelvin - 1 / 298.15));
        const double limit = pi * b.diameter_mm * b.diameter_mm / 4
                             * std::min(r.blech_a_mm / r.height_mm, r.density_a_mm2 * factor);
        require(positive(limit), "invalid_current_limit " + b.id);
        out.max_current_a[b.id] = limit;
        if (b.current_a > limit) out.errors.push_back("electromigration " + b.id);
    }
    for (const auto& [id, t] : pins)
        if (bump(t->kind) && t->role != Role::nc) require(ids.contains(id), "missing_bump " + id);
    ids.clear();
    for (const auto& tr : d.traces) {
        const auto& a = pin(pins, tr.from);
        const auto& b = pin(pins, a.next);
        require(ids.insert(tr.from).second && !tr.layer.empty() && positive(tr.width_mm)
                    && a.position.z == b.position.z && length(a.position - b.position) > 0,
                "invalid_trace " + tr.from);
        if (tr.width_mm < r.width_mm) out.errors.push_back("width " + tr.from);
        for (const auto& other : d.traces) {
            if (&other == &tr) break;
            if (tr.layer != other.layer) continue;
            const auto& c = pin(pins, other.from);
            if (a.net == c.net) continue;
            const auto& e = pin(pins, c.next);
            if (distance(a.position, b.position, c.position, e.position)
                < r.space_mm + (tr.width_mm + other.width_mm) / 2)
                out.errors.push_back("spacing " + tr.from + " " + other.from);
        }
    }
    for (const auto& [id, t] : pins)
        if (t->kind == Kind::rdl && t->role != Role::nc && !ids.contains(id))
            out.limitations.push_back("missing_rdl_geometry " + id);
    for (const auto& [name, group] : d.bundles) {
        require(group.pads.size() >= 2 && nonnegative(group.max_skew_mm), "invalid_bundle " + name);
        double lo = std::numeric_limits<double>::max(), hi = 0;
        std::set<std::string> lanes;
        for (const auto& id : group.pads) {
            const auto& pad = pin(pins, id);
            require(out.paths.contains(id) && !supply(pad.role) && lanes.insert(id).second
                        && pin(pins, out.paths.at(id).back()).kind == Kind::receiver,
                    "invalid_lane " + id);
            const auto& path = out.paths.at(id);
            double mm = 0;
            for (size_t k = 1; k < path.size(); ++k)
                mm += length(pin(pins, path[k]).position - pin(pins, path[k - 1]).position);
            for (const auto& w : out.wires)
                if (w.pad == id) mm += w.length_mm - length(pad.position - pin(pins, pad.next).position);
            lo = std::min(lo, mm);
            hi = std::max(hi, mm);
        }
        out.skew_mm[name] = hi - lo;
        if (hi - lo > group.max_skew_mm) out.errors.push_back("lane_skew " + name);
    }
}

Matrix square(size_t n) { return Matrix(n, std::vector<Complex>(n)); }

// Positive definiteness of (1+tol)I - S* S checks simultaneous excitations,
// including coherent aggressors which can pass every single-column power test.
void passive(const Matrix& s) {
    Matrix l = square(s.size());
    for (size_t i = 0; i < s.size(); ++i)
        for (size_t j = 0; j <= i; ++j) {
            Complex v = i == j ? 1 + 1e-9 : 0;
            for (const auto& row : s) v -= std::conj(row[i]) * row[j];
            for (size_t k = 0; k < j; ++k) v -= l[i][k] * std::conj(l[j][k]);
            if (i == j) {
                require(positive(v.real()), "nonpassive_channel");
                l[i][i] = std::sqrt(v.real());
            } else
                l[i][j] = v / l[j][j];
        }
}

void solve(Matrix& system, Matrix& waves) {
    const size_t m = system.size();
    for (size_t i = 0; i < m; ++i) {
        size_t best = i;
        for (size_t k = i + 1; k < m; ++k)
            if (std::abs(system[k][i]) > std::abs(system[best][i])) best = k;
        std::swap(system[i], system[best]);
        std::swap(waves[i], waves[best]);
        const Complex pivot = system[i][i];
        require(std::abs(pivot) > 1e-12, "singular_interface");
        for (size_t j = 0; j < m; ++j) {
            system[i][j] /= pivot;
            waves[i][j] /= pivot;
        }
        for (size_t k = 0; k < m; ++k) {
            if (k == i) continue;
            const auto scale = system[k][i];
            for (size_t j = 0; j < m; ++j) {
                system[k][j] -= scale * system[i][j];
                waves[k][j] -= scale * waves[i][j];
            }
        }
    }
}

// Series impedance matrix of the mapped signal wires. At equal real
// references the transmitted waves solve (2 Z0 I + Z) T = 2 Z0 I.
Matrix bond_block(const Channel& ch, const Report& out, double hz) {
    const size_t n = ch.pads.size();
    Matrix system = square(n), through = square(n);
    std::map<std::string, size_t> lane;
    const Complex jw{0, 2 * pi * hz * 1e-9};
    for (size_t i = 0; i < n; ++i) {
        lane.emplace(ch.pads[i], i);
        const auto wire = std::find_if(out.wires.begin(), out.wires.end(),
                                       [&](const Wire& w) { return w.pad == ch.pads[i]; });
        require(wire != out.wires.end(), "missing_bond " + ch.pads[i]);
        through[i][i] = 2 * ch.z0_ohm;
        system[i][i] = through[i][i] + wire->resistance_ohm + jw * wire->inductance_nh;
    }
    for (const auto& pair : out.pairs) {
        if (!lane.contains(pair.a) || !lane.contains(pair.b)) continue;
        const auto i = lane.at(pair.a), j = lane.at(pair.b);
        system[i][j] = system[j][i] = jw * pair.mutual_nh;
    }
    solve(system, through);
    Matrix s = square(2 * n);
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) {
            s[i][j] = s[n + i][n + j] = (i == j ? 1. : 0.) - through[i][j];
            s[n + i][j] = s[i][n + j] = through[i][j];
        }
    return s;
}

// Solve the waves at the joined faces, retaining all internal reflections.
// Left outgoing u=A21*x+A22*v, right outgoing v=B11*u+B12*y.
Matrix cascade(const Matrix& a, const Matrix& b) {
    const size_t m = a.size(), n = m / 2;
    Matrix system = square(m), waves = square(m);
    for (size_t i = 0; i < m; ++i) system[i][i] = 1;
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) {
            system[i][n + j] = -a[n + i][n + j];
            system[n + i][j] = -b[i][j];
            waves[i][j] = a[n + i][j];
            waves[n + i][n + j] = b[i][n + j];
        }
    solve(system, waves);
    Matrix s = square(m);
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < m; ++j) {
            if (j < n)
                s[i][j] = a[i][j];
            else
                s[n + i][j] = b[n + i][j];
            for (size_t k = 0; k < n; ++k) {
                s[i][j] += a[i][n + k] * waves[n + k][j];
                s[n + i][j] += b[n + i][k] * waves[k][j];
            }
        }
    return s;
}

struct Abcd {
    Complex a = 1, b = 0, c = 0, d = 1;

    void append(const Section& p, double omega) {
        require(nonnegative(p.r_ohm) && nonnegative(p.l_h) && nonnegative(p.c_f) && positive(p.line_ohm)
                    && nonnegative(p.delay_s),
                "invalid_section");
        const Complex z{p.r_ohm, omega * p.l_h}, y{0, omega * p.c_f};
        const Complex cs = std::cos(omega * p.delay_s), js{0, std::sin(omega * p.delay_s)};
        // [1 Z;0 1] [1 0;Y 1] followed by the line.
        b += a * z;
        d += c * z;
        a += b * y;
        c += d * y;
        *this = {a * cs + b * js / p.line_ohm, a * js * p.line_ohm + b * cs, c * cs + d * js / p.line_ohm,
                 c * js * p.line_ohm + d * cs};
    }
    void scatter(Matrix& s, size_t i, double z0) const {
        const size_t j = i + s.size() / 2;
        const auto sum = a + b / z0 + c * z0 + d;
        s[i][i] = (a + b / z0 - c * z0 - d) / sum;
        s[j][i] = s[i][j] = 2. / sum;
        s[j][j] = (-a + b / z0 - c * z0 + d) / sum;
    }
};

std::vector<Matrix> touchstone(const Stage& stage, const Channel& ch, const std::vector<double>& hz) {
    require(stage.lanes.empty() && stage.port_order == ch.pads, "invalid_port_order " + stage.id);
    std::istringstream lines(stage.touchstone);
    std::string line, data;
    while (std::getline(lines, line)) data += line.substr(0, line.find('!')) + " ";
    std::istringstream in(data);
    in.imbue(std::locale::classic());
    std::string hash, unit, type, format, ref;
    double z0;
    require((in >> hash >> unit >> type >> format >> ref >> z0) && hash == "#" && (unit == "Hz" || unit == "HZ")
                && type == "S" && format == "RI" && ref == "R" && z0 == ch.z0_ohm,
            "invalid_touchstone_header");
    std::vector<Matrix> result;
    const auto m = 2 * ch.pads.size();
    for (double f : hz) {
        double sample;
        require((in >> sample) && f == sample, "touchstone_grid");
        auto& s = result.emplace_back(square(m));
        for (size_t i = 0; i < m; ++i)
            for (size_t j = 0; j < m; ++j) {
                double re, im;
                require(static_cast<bool>(in >> re >> im), "incomplete_touchstone");
                // Touchstone 1 uses column order only for the two-port case.
                (m == 2 ? s[j][i] : s[i][j]) = {re, im};
            }
        passive(s);
    }
    require((in >> std::ws).eof(), "extra_touchstone_data");
    return result;
}

void channel(const Design& d, const Pins& pins, Report& out) {
    const auto& ch = *d.channel;
    const size_t n = ch.pads.size();
    require(n && n <= 64 && !ch.stages.empty() && positive(ch.z0_ohm), "invalid_channel");
    std::set<std::string> names;
    for (const auto& id : ch.pads)
        require(out.paths.contains(id) && !supply(pin(pins, id).role) && names.insert(id).second,
                "invalid_channel_port " + id);
    std::vector<std::vector<Abcd>> chain(d.hz.size(), std::vector<Abcd>(n));
    bool pending = false, imported = false, analytical = false;
    auto join = [&](size_t k, Matrix block) {
        auto& s = out.bins[k].s;
        s = s.empty() ? std::move(block) : cascade(s, block);
        passive(s);
    };
    auto flush = [&] {
        if (!pending) return;
        for (size_t k = 0; k < d.hz.size(); ++k) {
            Matrix s = square(2 * n);
            for (size_t i = 0; i < n; ++i) {
                chain[k][i].scatter(s, i, ch.z0_ohm);
                chain[k][i] = {};
            }
            join(k, std::move(s));
        }
        pending = false;
    };
    names.clear();
    for (const auto& stage : ch.stages) {
        require(!stage.id.empty() && names.insert(stage.id).second, "invalid_stage " + stage.id);
        if (stage.from_bonds) {
            require(stage.touchstone.empty() && stage.lanes.empty() && stage.port_order.empty(),
                    "ambiguous_bond_stage " + stage.id);
            flush();
            out.limitations.push_back("partial_bond_inductance_omits_return_and_unlisted_wires");
            for (size_t k = 0; k < d.hz.size(); ++k) join(k, bond_block(ch, out, d.hz[k]));
        } else if (stage.touchstone.empty()) {
            require(stage.lanes.size() == n && stage.port_order.empty(), "missing_lane " + stage.id);
            if (!analytical)
                out.limitations.push_back("analytical_sections_omit_return_and_aggressor_coupling");
            pending = analytical = true;
            for (size_t k = 0; k < d.hz.size(); ++k)
                for (size_t i = 0; i < n; ++i) chain[k][i].append(stage.lanes[i], 2 * pi * d.hz[k]);
        } else {
            flush();
            auto blocks = touchstone(stage, ch, d.hz);
            for (size_t k = 0; k < blocks.size(); ++k) join(k, std::move(blocks[k]));
            imported = true;
        }
    }
    flush();
    out.channel_pads = ch.pads;
    out.provenance = imported ? "touchstone_cascaded" : "analytical_cascaded";
    out.limitations.push_back("flight_time_requires_phase_step_below_pi");
    for (size_t k = 0; k < out.bins.size(); ++k) {
        auto& bin = out.bins[k];
        bin.flight_s.resize(n);
        bin.insertion_loss_db.resize(n);
        bin.return_loss_db.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const double transmission = std::abs(bin.s[n + i][i]), reflection = std::abs(bin.s[i][i]);
            if (transmission > 0) bin.insertion_loss_db[i] = -20 * std::log10(transmission);
            if (reflection > 0) bin.return_loss_db[i] = -20 * std::log10(reflection);
            if (!k) continue;
            const auto& prev = out.bins[k - 1];
            const auto cross = bin.s[n + i][i] * std::conj(prev.s[n + i][i]);
            if (std::abs(cross) > 1e-24) {
                const double delay = -std::arg(cross) / (2 * pi * (bin.hz - prev.hz));
                require(std::isfinite(delay), "invalid_delay");
                bin.flight_s[i] = delay;
            }
        }
    }
}

Complex impedance(const Branch& b, double omega) {
    require(nonnegative(b.r_ohm) && nonnegative(b.l_h) && nonnegative(b.c_f), "invalid_branch");
    return {b.r_ohm, omega * b.l_h - (b.c_f > 0 ? 1 / (omega * b.c_f) : 0)};
}

Complex decouple(Complex source, const std::vector<Branch>& caps, double omega) {
    Complex y{};
    bool shorted = source == Complex{};
    if (!shorted) y = 1. / source;
    for (const auto& cap : caps) {
        require(positive(cap.c_f), "missing_capacitance");
        const auto z = impedance(cap, omega);
        if (z == Complex{})
            shorted = true;
        else
            y += 1. / z;
    }
    return shorted ? Complex{} : 1. / y;
}

void pdn(const Design& d, const Pins& pins, Report& out) {
    const auto& p = *d.pdn;
    require(out.paths.contains(p.pad) && pin(pins, p.pad).role == Role::power && p.parallel_bumps
                && positive(p.die_f) && p.vrm.c_f == 0 && p.ball.c_f == 0 && p.bump.c_f == 0,
            "invalid_pdn");
    out.pdn_pad = p.pad;
    if (!d.channel) out.provenance = "analytical_cascaded";
    for (auto& bin : out.bins) {
        const double omega = 2 * pi * bin.hz;
        const auto pcb = decouple(impedance(p.vrm, omega), p.board_caps, omega);
        const auto pkg = decouple(pcb + impedance(p.ball, omega), p.package_caps, omega);
        const auto die = pkg + impedance(p.bump, omega) / static_cast<double>(p.parallel_bumps);
        bin.die_ohm = die / (1. + Complex{0, omega * p.die_f} * die);
        require(std::isfinite(std::abs(bin.die_ohm)), "singular_pdn");
    }
    for (size_t i = 1; i + 1 < out.bins.size(); ++i) {
        const auto mag = std::abs(out.bins[i].die_ohm);
        if (mag > std::abs(out.bins[i - 1].die_ohm) && mag > std::abs(out.bins[i + 1].die_ohm))
            out.antiresonance_hz.push_back(out.bins[i].hz);
    }
}
}  // namespace

std::vector<package::Terminal> package::read_terminals(std::string_view table) {
    std::istringstream input{std::string(table)};
    std::string line;
    require(std::getline(input, line) && (line == "assembly_mm_z_up" || line == "assembly_mm_z_up\r"),
            "unknown_coordinate_frame");
    std::vector<Terminal> result;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        auto& t = result.emplace_back();
        std::string kind, role;
        require((row >> t.id >> kind >> role >> t.net >> t.next >> t.position.x >> t.position.y >> t.position.z
                 >> t.reference >> t.interface_name >> t.buffer)
                    && (row >> std::ws).eof(),
                "invalid_terminal_row");
        t.kind =
            lookup<Kind>(kind, {"pad", "finger", "c4", "microbump", "tsv", "rdl", "ball", "pcb", "receiver"});
        t.role = lookup<Role>(role, {"signal", "positive", "negative", "power", "ground", "nc"});
        for (auto* field : {&t.id, &t.net, &t.next, &t.reference, &t.interface_name, &t.buffer})
            if (*field == "-") field->clear();
    }
    return result;
}

package::Report PackageCodesignEngine::verify(const package::Design& d) {
    package::Report out;
    if (d.rules.foundry.empty()) out.limitations.push_back("missing_foundry_rules");
    if (d.rules.osat.empty()) out.limitations.push_back("missing_osat_rules");
    try {
        const auto pins = connect(d, out);
        if (!out.errors.empty()) return out;
        bonds(d, pins, out);
        fanout(d, pins, out);
        if (d.channel || d.pdn) {
            require(!d.hz.empty(), "missing_frequencies");
            for (double hz : d.hz) {
                require(positive(hz) && std::isfinite(2 * pi * hz)
                            && (out.bins.empty() || hz > out.bins.back().hz),
                        "invalid_grid");
                out.bins.emplace_back().hz = hz;
            }
            if (d.channel) channel(d, pins, out);
            if (d.pdn) pdn(d, pins, out);
        }
    } catch (const std::invalid_argument& e) {
        out.errors.push_back(e.what());
        out.bins.clear();
        out.provenance.clear();
        out.channel_pads.clear();
        out.pdn_pad.clear();
    }
    return out;
}

namespace {
template <class Range, class Write> void array(std::ostream& os, const Range& items, Write write) {
    os << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) os << ',';
        first = false;
        write(item);
    }
    os << ']';
}

std::string quote(const std::string& s) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << '"' << std::hex << std::setfill('0');
    for (unsigned char ch : s) {
        if (ch < 32)
            os << "\\u" << std::setw(4) << static_cast<int>(ch);
        else {
            if (ch == '"' || ch == '\\') os << '\\';
            os << static_cast<char>(ch);
        }
    }
    return os.str() + '"';
}
}  // namespace

std::string package::Report::json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15) << R"({"screening_only":true,"errors":)";
    auto strings = [&](const auto& values) { array(os, values, [&](const auto& s) { os << quote(s); }); };
    auto complex = [&](Complex z) { os << '[' << z.real() << ',' << z.imag() << ']'; };
    auto values = [&](const auto& map) {
        array(os, map, [&](const auto& e) { os << '[' << quote(e.first) << ',' << e.second << ']'; });
    };
    strings(errors);
    os << R"(,"limitations":)";
    strings(limitations);
    os << R"(,"paths":)";
    array(os, paths, [&](const auto& p) { strings(p.second); });
    os << R"(,"wires":)";
    array(os, wires, [&](const Wire& w) {
        os << R"({"pad":)" << quote(w.pad) << R"(,"length_mm":)" << w.length_mm << R"(,"resistance_ohm":)"
           << w.resistance_ohm << R"(,"inductance_nh":)" << w.inductance_nh << R"(,"bend_deg":)" << w.bend_deg
           << R"(,"profile_mm":)";
        array(os, w.profile, [&](Point p) { os << '[' << p.x << ',' << p.y << ',' << p.z << ']'; });
        os << '}';
    });
    os << R"(,"pairs":)";
    array(os, pairs, [&](const Pair& p) {
        os << R"({"a":)" << quote(p.a) << R"(,"b":)" << quote(p.b) << R"(,"gap_mm":)" << p.gap_mm
           << R"(,"mutual_nh":)" << p.mutual_nh << '}';
    });
    os << R"(,"max_current_a":)";
    values(max_current_a);
    os << R"(,"skew_mm":)";
    values(skew_mm);
    os << R"(,"channel_pads":)";
    strings(channel_pads);
    os << R"(,"pdn_pad":)" << quote(pdn_pad);
    if (!pdn_pad.empty()) os << R"(,"pdn_provenance":"analytical_cascaded")";
    os << R"(,"provenance":)" << quote(provenance) << R"(,"bins":)";
    array(os, bins, [&](const Bin& b) {
        os << R"({"hz":)" << b.hz << R"(,"s":)";
        array(os, b.s, [&](const auto& row) { array(os, row, complex); });
        auto number = [&](const auto& t) {
            if (t)
                os << *t;
            else
                os << "null";
        };
        os << R"(,"flight_s":)";
        array(os, b.flight_s, number);
        os << R"(,"insertion_loss_db":)";
        array(os, b.insertion_loss_db, number);
        os << R"(,"return_loss_db":)";
        array(os, b.return_loss_db, number);
        os << R"(,"die_ohm":)";
        if (pdn_pad.empty())
            os << "null";
        else
            complex(b.die_ohm);
        os << '}';
    });
    os << R"(,"antiresonance_hz":)";
    array(os, antiresonance_hz, [&](double hz) { os << hz; });
    return os.str() + "}";
}
}  // namespace kr
