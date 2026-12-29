// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/decap_optimizer.hpp"
#include "kr/pdn_impedance.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using Complex = std::complex<double>;
using Curve = std::vector<std::pair<double, double>>;
using Matrix = std::vector<std::vector<Complex>>;
using Vector = std::vector<double>;
constexpr double tau = 2 * std::numbers::pi;

void require(bool condition, const char* reason) {
    if (!condition) throw std::invalid_argument(reason);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool nonnegative(double x) { return x >= 0 && std::isfinite(x); }

double interpolate(const Curve& curve, double x, bool logarithmic) {
    auto hi = std::lower_bound(curve.begin(), curve.end(), x,
                               [](auto p, double v) { return p.first < v; });
    if (hi == curve.end()) return curve.back().second;
    if (hi == curve.begin() || hi->first == x) return hi->second;
    auto lo = hi - 1;
    double t = logarithmic ? (std::log(x) - std::log(lo->first)) / (std::log(hi->first) - std::log(lo->first))
                           : (x - lo->first) / (hi->first - lo->first);
    return std::lerp(lo->second, hi->second, t);
}
}  // namespace

double DecapPart::capacitance(double bias_v, int corner) const {
    double prev = -1;
    for (auto [v, ratio] : retention) {
        require(nonnegative(v) && v > prev && positive(ratio) && ratio <= 1, "invalid bias curve");
        prev = v;
    }
    require(nonnegative(bias_v) && !retention.empty() && retention.front().first <= bias_v &&
            bias_v <= retention.back().first, "missing DC bias coverage");
    require(positive(nominal_f) && nonnegative(tolerance) && tolerance < 1 &&
            corner >= -1 && corner <= 1, "invalid capacitance corner");
    // Class I temperature coefficient bounded by 30 ppm/K over -55 to 125 C.
    double drift = dielectric == DecapDielectric::C0G ? 0.003 : 0.15;
    return nominal_f * interpolate(retention, bias_v, false) *
           (1 + corner * tolerance) * (1 + corner * drift);
}

double DecapSite::mounting_h() const {
    require(positive(depth_mm) && positive(via_pitch_mm) && positive(drill_mm) &&
            via_pitch_mm > drill_mm && nonnegative(pad_entry_mm) && positive(width_mm),
            "invalid mounting geometry");
    return estimate_pdn_via_pair_inductance_h(depth_mm, via_pitch_mm, drill_mm) +
           estimate_pdn_track_inductance_h(pad_entry_mm, width_mm, depth_mm);
}

bool DecapAudit::feasible() const {
    return in_stock && resolved && rechecked && corners && worst.ohm <= worst.target_ohm &&
           droop_bound_v <= droop_limit_v && ripple_ratio <= 1;
}

namespace {
struct Input {
    const DecapProblem& p;
    std::map<std::string, const DecapPart*> parts;
    std::map<std::string, const DecapSite*> sites;
    DecapPopulation original;

    explicit Input(const DecapProblem& problem) : p(problem) {
        require(p.qualified && !p.rail.empty() && p.target.size() >= 2 && !p.biases_v.empty(),
                "qualified AC targets and biases required");
        double last = 0;
        for (auto [hz, z] : p.target) {
            require(positive(hz) && positive(z) && (last == 0 || std::log(hz) > std::log(last)),
                    "invalid target curve");
            last = hz;
        }
        require(positive(p.vrm_r_ohm) && positive(p.vrm_l_h) && positive(p.plane_f) &&
                positive(p.spreading_h_per_mm) && positive(p.spreading_ohm_per_mm),
                "missing VRM or plane data");
        require(positive(p.step_a) && positive(p.rise_s) && positive(p.stop_s) &&
                p.stop_s > p.rise_s && positive(p.droop_limit_v), "missing load step");
        require(!p.ports.empty() && !p.sites.empty() && !p.ripple.empty() && p.build_qty &&
                p.max_populations && p.max_corners && p.points_per_decade &&
                p.points_per_decade <= 10000 && p.max_bisections <= 52, "invalid analysis limits");
        auto position = [](DecapPosition q) {
            require(std::isfinite(q.x_mm) && std::isfinite(q.y_mm), "invalid position");
        };
        position(p.vrm);
        std::set<std::string> names;
        for (const auto& port : p.ports) {
            position(port.position);
            require(!port.name.empty() && names.insert(port.name).second, "invalid port");
        }
        std::set<double> tones;
        for (const auto& t : p.ripple) {
            require(t.hz >= p.target.front().first && t.hz <= last && tones.insert(t.hz).second &&
                    t.rms_a.size() == p.ports.size(), "missing or duplicate harmonic");
            for (auto a : t.rms_a) require(std::isfinite(std::abs(a)), "invalid phasor");
        }
        for (const auto& part : p.library) {
            require(!part.mpn.empty() && parts.emplace(part.mpn, &part).second, "duplicate or empty MPN");
            require(positive(part.esr_ohm) && positive(part.body_h) && nonnegative(part.loss_ohm) &&
                    (!part.loss_ohm || positive(part.knee_hz)) && positive(part.rated_rms_a) &&
                    part.unit_micro >= 0 && part.unit_micro <= std::numeric_limits<std::int64_t>::max() /
                    static_cast<std::int64_t>(p.sites.size()), "invalid part model, rating or cost");
            require(p.min_c >= -55 && p.max_c >= p.min_c &&
                    p.max_c <= (part.dielectric == DecapDielectric::X5R ? 85 : 125), "temperature out of range");
            for (double v : p.biases_v) require(positive(part.capacitance(v, -1)), "invalid derating");
        }
        for (const auto& site : p.sites) {
            position(site.position);
            require(!site.ref.empty() && sites.emplace(site.ref, &site).second &&
                    positive(site.mounting_h()), "invalid site");
            require((site.allow_dnp || !site.approved.empty()) &&
                    (site.fitted.empty() || parts.contains(site.fitted)), "unknown fitted part or no options");
            for (const auto& id : site.approved) require(parts.contains(id), "unknown approved part");
            original.emplace(site.ref, site.fitted);
        }
    }

    DecapAudit bill(const DecapPopulation& pop, bool baseline) const {
        DecapAudit a;
        a.population = pop;
        std::map<std::string, std::uint64_t> counts;
        require(pop.size() == sites.size(), "incomplete population");
        for (const auto& [ref, id] : pop) {
            require(sites.contains(ref), "unknown site");
            const auto& site = *sites.at(ref);
            require(baseline || (id.empty() ? site.allow_dnp :
                    std::find(site.approved.begin(), site.approved.end(), id) != site.approved.end()),
                    "unapproved population");
            if (id.empty()) continue;
            const auto& part = *parts.at(id);
            a.cost_micro += part.unit_micro;
            if (++counts[id] > part.stock.value_or(0) / p.build_qty && p.enforce_stock) a.in_stock = false;
        }
        a.skus = counts.size();
        return a;
    }
};

// Partial pivoting, with an explicit failure path for unresolvable systems.
Matrix inverse(Matrix m) {
    const auto n = m.size();
    Matrix z(n, std::vector<Complex>(n));
    for (std::size_t i = 0; i < n; ++i) z[i][i] = 1;
    for (std::size_t i = 0; i < n; ++i) {
        auto best = i;
        for (auto j = i + 1; j < n; ++j)
            if (std::abs(m[j][i]) > std::abs(m[best][i])) best = j;
        std::swap(m[i], m[best]);
        std::swap(z[i], z[best]);
        auto pivot = m[i][i];
        if (!positive(std::abs(pivot))) throw std::runtime_error("singular PDN");
        for (std::size_t k = 0; k < n; ++k) {
            m[i][k] /= pivot;
            z[i][k] /= pivot;
        }
        for (std::size_t j = 0; j < n; ++j) {
            if (j == i) continue;
            auto f = m[j][i];
            for (std::size_t k = 0; k < n; ++k) {
                m[j][k] -= f * m[i][k];
                z[j][k] -= f * z[i][k];
            }
        }
    }
    return z;
}

struct Branch {
    std::size_t from, to, current;
    double r, l, c;
    const DecapPart* part;
    std::string ref;

    Complex impedance(Complex s) const {
        Complex z = r + s * l;
        if (part) {
            z += 1.0 / (s * c);
            if (part->loss_ohm) z += part->loss_ohm * s / (s + tau * part->knee_hz);
        }
        return z;
    }
};

// Energy coordinates x = (sqrt(C)V, sqrt(L)I, ...). Lossless couplings are
// skew-symmetric, dissipation is negative semidefinite, and x' = A x + B i.
struct Network {
    std::vector<Vector> a;
    std::vector<std::size_t> ports;
    std::vector<Branch> branches;
    std::size_t nodes;
    double node_f;

    std::size_t state() {
        auto n = a.size();
        for (auto& row : a) row.push_back(0);
        a.emplace_back(n + 1, 0);
        return n;
    }

    void couple(std::size_t u, std::size_t v, double value) {
        a[u][v] = -value;
        a[v][u] = value;
    }

    void add(std::size_t u, std::size_t v, double r, double l, double c = 0,
             const DecapPart* part = nullptr, const std::string& ref = {}) {
        auto i = state();
        branches.push_back({u, v, i, r, l, c, part, ref});
        double k = 1 / std::sqrt(l * node_f);
        couple(u, i, k);
        if (v != nodes) couple(v, i, -k);
        a[i][i] = -r / l;
        if (!part) return;
        couple(i, state(), 1 / std::sqrt(l * c));
        if (part->loss_ohm) {
            auto j = state();
            double rate = tau * part->knee_hz;
            a[i][i] -= part->loss_ohm / l;
            a[j][j] = -rate;
            a[i][j] = a[j][i] = std::sqrt(rate * part->loss_ohm / l);
        }
    }

    Network(const Input& in, const DecapPopulation& pop, double bias, std::size_t mask) {
        const auto& p = in.p;
        std::vector<DecapPosition> positions{p.vrm};
        auto node = [&](DecapPosition pos) {
            auto it = std::find(positions.begin(), positions.end(), pos);
            auto index = static_cast<std::size_t>(it - positions.begin());
            if (it == positions.end()) positions.push_back(pos);
            return index;
        };
        for (const auto& port : p.ports) ports.push_back(node(port.position));
        for (const auto& [ref, site] : in.sites) node(site->position);
        nodes = positions.size();
        node_f = p.plane_f / nodes;
        a.assign(nodes, Vector(nodes));
        add(0, nodes, p.vrm_r_ohm, p.vrm_l_h);
        // Normalize complete-graph links to preserve the specified two-point
        // impedance for equal separations. DNP does not alter the plane mesh.
        for (std::size_t i = 0; i < nodes; ++i)
            for (std::size_t j = 0; j < i; ++j) {
                double d = std::hypot(positions[i].x_mm - positions[j].x_mm,
                                      positions[i].y_mm - positions[j].y_mm) * nodes / 2;
                add(i, j, p.spreading_ohm_per_mm * d, p.spreading_h_per_mm * d);
            }
        bool nominal = mask == 0;
        if (!nominal) --mask;
        for (const auto& [ref, id] : pop) {
            if (id.empty()) continue;
            const auto& site = *in.sites.at(ref);
            const auto* part = in.parts.at(id);
            int corner = nominal ? 0 : ((mask & 1) ? 1 : -1);
            mask >>= 1;
            add(node(site.position), nodes, part->esr_ohm, part->body_h + site.mounting_h(),
                part->capacitance(bias, corner), part, ref);
        }
    }

    Matrix resolvent(double hz) const {
        Matrix m;
        for (const auto& row : a) {
            m.emplace_back(row.begin(), row.end());
            for (auto& value : m.back()) value = -value;
            m.back()[m.size() - 1] += Complex(0, tau * hz);
        }
        return inverse(std::move(m));
    }

    // Independent complex nodal admittance assembly for the final check.
    Matrix nodal(double hz) const {
        Complex s(0, tau * hz);
        Matrix y(nodes, std::vector<Complex>(nodes));
        for (std::size_t i = 0; i < nodes; ++i) y[i][i] = s * node_f;
        for (const auto& b : branches) {
            auto g = 1.0 / b.impedance(s);
            y[b.from][b.from] += g;
            if (b.to == nodes) continue;
            y[b.to][b.to] += g;
            y[b.from][b.to] -= g;
            y[b.to][b.from] -= g;
        }
        return inverse(std::move(y));
    }
};

double ratio(const DecapPeak& peak) {
    return peak.target_ohm ? peak.ohm / peak.target_ohm : 0;
}

void agree(Complex a, Complex b) {
    if (!nonnegative(std::abs(a)) || !(std::abs(a - b) <= 1e-8 * (1 + std::abs(a))))
        throw std::runtime_error("independent nodal recheck failed");
}

struct Sample {
    double hz, limit, norm;
    Vector values, sensitivity;
};

struct Sweep {
    const Network& net;
    const DecapProblem& p;
    DecapAudit& audit;
    std::string corner;
    std::size_t samples = 0;

    DecapPeak peak(const Sample& s, std::size_t k) const {
        return {p.ports[k % p.ports.size()].name, p.ports[k / p.ports.size()].name,
                corner, s.hz, s.values[k], s.limit};
    }

    Sample measure(double hz) {
        if (++samples > 100000) throw std::runtime_error("unresolved spectrum");
        auto r = net.resolvent(hz);
        auto z = net.nodal(hz);
        Sample s{hz, interpolate(p.target, hz, true), 0, {}, {}};
        Vector rows(r.size()), cols(r.size());
        for (std::size_t i = 0; i < r.size(); ++i)
            for (std::size_t j = 0; j < r.size(); ++j) {
                double v = std::norm(r[i][j]);
                rows[i] += v;
                cols[j] += v;
                s.norm += v;
            }
        s.norm = std::sqrt(s.norm);
        if (!positive(s.norm)) throw std::runtime_error("invalid resolvent");
        for (auto i : net.ports)
            for (auto j : net.ports) {
                auto value = r[i][j] / net.node_f;
                agree(value, z[i][j]);
                s.values.push_back(std::max(std::abs(value), std::abs(z[i][j])));
                s.sensitivity.push_back(std::sqrt(rows[i] * cols[j]) / net.node_f);
                if (s.values.back() / s.limit > ratio(audit.worst))
                    audit.worst = peak(s, s.values.size() - 1);
            }
        return s;
    }

    // For R=(jwI-A)^-1, expand R(w+d) as a Neumann series. The Frobenius
    // norm bounds its spectral norm. Bound each tail by the product of its
    // first row and last column norms times |d|/(1-|d|*||R||). A hidden
    // target breach cannot be cleared just because both samples pass.
    void interval(std::vector<Sample>& grid, Sample right, unsigned depth) {
        const auto& left = grid.back();
        double d = tau * (right.hz - left.hz);
        double q = d * left.norm;
        bool split = q >= 0.45;
        if (!split && ratio(audit.worst) <= 1) {
            for (std::size_t k = 0; k < left.values.size(); ++k)
                if (left.values[k] + d * left.sensitivity[k] / (1 - q) >=
                    std::min(left.limit, right.limit)) split = true;
        }
        if (split) {
            double mid = std::midpoint(left.hz, right.hz);
            if (depth == p.max_bisections || mid == left.hz || mid == right.hz)
                throw std::runtime_error("unresolved interval");
            interval(grid, measure(mid), depth + 1);
            interval(grid, std::move(right), depth + 1);
        } else {
            grid.push_back(std::move(right));
        }
    }

    // Polish maxima, zeros and local worst ratios, including sloped targets.
    Sample refine(double lo, double hi, std::size_t k, int mode) {
        auto score = [=](const Sample& s) {
            return mode == 0 ? s.values[k] / s.limit : mode * s.values[k];
        };
        for (int i = 0; i < 32; ++i) {
            auto l = measure(std::lerp(lo, hi, 1.0 / 3));
            auto r = measure(std::lerp(lo, hi, 2.0 / 3));
            if (score(l) < score(r)) lo = l.hz;
            else hi = r.hz;
        }
        return measure(std::midpoint(lo, hi));
    }

    void run() {
        std::vector<Sample> grid{measure(p.target.front().first)};
        for (std::size_t n = 1; n < p.target.size(); ++n) {
            double lo = p.target[n - 1].first, hi = p.target[n].first;
            double decades = std::log10(hi) - std::log10(lo);
            auto count = std::max(1, static_cast<int>(std::ceil(decades * p.points_per_decade)));
            for (int i = 1; i <= count; ++i) {
                double hz = i == count ? hi : std::exp(std::lerp(std::log(lo), std::log(hi),
                                                                  static_cast<double>(i) / count));
                interval(grid, measure(hz), 0);
            }
        }
        for (std::size_t i = 1; i + 1 < grid.size(); ++i) {
            const auto &l = grid[i - 1], &m = grid[i], &r = grid[i + 1];
            for (std::size_t k = 0; k < m.values.size(); ++k) {
                // Passive reciprocal network. Record each physical peak once.
                if (k / p.ports.size() > k % p.ports.size()) continue;
                double a = l.values[k], b = m.values[k], c = r.values[k];
                if (b > a && b >= c) {
                    auto top = refine(l.hz, r.hz, k, 1);
                    audit.peaks.push_back(peak(top.values[k] > b ? top : m, k));
                }
                if (b < a && b <= c) refine(l.hz, r.hz, k, -1);
                if (l.limit != r.limit && b / m.limit > a / l.limit && b / m.limit >= c / r.limit)
                    refine(l.hz, r.hz, k, 0);
            }
        }
    }
};

void ripple(const Network& net, const DecapProblem& p, DecapAudit& audit) {
    std::map<std::string, double> sum;
    for (const auto& tone : p.ripple) {
        auto z = net.nodal(tone.hz);
        auto r = net.resolvent(tone.hz);
        for (const auto& b : net.branches) {
            if (!b.part) continue;
            Complex current{}, voltage{};
            for (std::size_t j = 0; j < net.ports.size(); ++j) {
                voltage += z[b.from][net.ports[j]] * tone.rms_a[j];
                current += r[b.current][net.ports[j]] * tone.rms_a[j] / std::sqrt(b.l * net.node_f);
            }
            Complex check = voltage / b.impedance({0, tau * tone.hz});
            agree(current, check);
            sum[b.ref] += std::max(std::norm(current), std::norm(check));
            double rms = std::sqrt(sum[b.ref]);
            if (!nonnegative(rms / b.part->rated_rms_a)) throw std::runtime_error("invalid RMS current");
            audit.rms_a[b.ref] = std::max(audit.rms_a[b.ref], rms);
            audit.ripple_ratio = std::max(audit.ripple_ratio, rms / b.part->rated_rms_a);
        }
    }
}

Vector multiply(const std::vector<Vector>& a, const Vector& x) {
    Vector y;
    y.reserve(a.size());
    for (const auto& row : a) y.push_back(std::inner_product(row.begin(), row.end(), x.begin(), 0.0));
    return y;
}

// Integrate the rational model on each side of the end of the ramp. Within
// each segment x'' evolves freely, so its energy norm never increases. The
// linear interpolation error in each voltage is at most dt^2 |x''|/(8 sqrt(C)).
std::pair<double, double> transient(const Network& net, const DecapProblem& p, double resolution) {
    double norm = 0;
    for (const auto& row : net.a)
        norm = std::max(norm, std::accumulate(row.begin(), row.end(), 0.0,
                        [](double s, double x) { return s + std::abs(x); }));
    double root = std::sqrt(net.node_f);
    double peak = 0, bound = 0;
    for (auto drive : net.ports) {
        Vector x(net.a.size());
        for (bool rising : {true, false}) {
            double duration = rising ? p.rise_s : p.stop_s - p.rise_s;
            double steps = std::ceil(duration * norm / resolution);
            if (!positive(steps) || steps > 200000) throw std::runtime_error("unresolved load step");
            double dt = duration / steps;
            for (int i = 0; i < steps; ++i) {
                auto dx = multiply(net.a, x);
                dx[drive] += p.step_a * (rising ? i / steps : 1) / root;
                auto ddx = multiply(net.a, dx);
                if (rising) ddx[drive] += p.step_a / (p.rise_s * root);
                double error = dt * dt * std::sqrt(std::inner_product(ddx.begin(), ddx.end(), ddx.begin(), 0.0))
                               / (8 * root);
                for (auto j : net.ports) bound = std::max(bound, std::abs(x[j]) / root + error);
                // ||A dt||_inf <= 0.5, truncate the exponential after order 14.
                for (std::size_t j = 0; j < x.size(); ++j) x[j] += dt * dx[j];
                for (int order = 2; order <= 14; ++order) {
                    for (std::size_t j = 0; j < x.size(); ++j) {
                        ddx[j] *= order == 2 ? dt * dt / 2 : dt / order;
                        x[j] += ddx[j];
                    }
                    if (order < 14) ddx = multiply(net.a, ddx);
                }
                for (auto j : net.ports) {
                    double v = std::abs(x[j]) / root;
                    if (!nonnegative(v + error)) throw std::runtime_error("invalid step response");
                    peak = std::max(peak, v);
                    bound = std::max(bound, v + error);
                }
            }
        }
    }
    return {peak, bound};
}

DecapAudit analyze(const Input& in, DecapAudit audit) {
    const auto& p = in.p;
    audit.droop_limit_v = p.droop_limit_v;
    try {
        std::size_t masks = 1;
        for (const auto& [ref, id] : audit.population) {
            if (id.empty()) continue;
            if (masks > p.max_corners / 2) throw std::runtime_error("corner budget");
            masks *= 2;
        }
        if (masks == 1) masks = 0;
        if (masks >= p.max_corners / p.biases_v.size()) throw std::runtime_error("corner budget");
        for (double bias : p.biases_v) {
            for (std::size_t i = 0; i <= masks; ++i) {
                Network net(in, audit.population, bias, i);
                std::ostringstream name;
                name.imbue(std::locale::classic());
                name << std::setprecision(17) << bias << "V/" << (i ? std::to_string(i - 1) : "nominal");
                Sweep{net, p, audit, name.str()}.run();
                ripple(net, p, audit);
                auto coarse = transient(net, p, 0.5);
                for (double resolution = 0.25; ; resolution /= 2) {
                    auto fine = transient(net, p, resolution);
                    if (fine.first > coarse.second * (1 + 1e-8) || coarse.first > fine.second * (1 + 1e-8))
                        throw std::runtime_error("step recheck failed");
                    if (fine.first > p.droop_limit_v || fine.second <= p.droop_limit_v) {
                        audit.droop_v = std::max(audit.droop_v, fine.first);
                        audit.droop_bound_v = std::max(audit.droop_bound_v, fine.second);
                        break;
                    }
                    // An interpolation allowance alone cannot prove infeasibility.
                    if (resolution <= 1.0 / 256) throw std::runtime_error("unresolved droop margin");
                    coarse = fine;
                }
                ++audit.corners;
            }
        }
        audit.rechecked = true;
    } catch (const std::runtime_error& error) {
        audit.unresolved_reason = error.what();
        audit.resolved = false;
    }
    return audit;
}

bool cheaper(const DecapAudit& a, const DecapAudit& b) {
    return std::tie(a.cost_micro, a.skus, a.population) < std::tie(b.cost_micro, b.skus, b.population);
}

struct Search {
    const Input& in;
    DecapReport report;
    std::vector<std::pair<std::string, std::vector<std::string>>> options;
    std::map<DecapPopulation, double> scores;
    std::optional<std::int64_t> residual;

    explicit Search(const Input& input) : in(input) {
        report.rail = in.p.rail;
        report.before = analyze(in, in.bill(in.original, true));
        for (const auto& [ref, site] : in.sites) {
            auto ids = site->approved;
            if (site->allow_dnp) ids.emplace_back();
            std::sort(ids.begin(), ids.end(), [&](const auto& a, const auto& b) {
                return std::pair{cost(a), a} < std::pair{cost(b), b};
            });
            ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
            options.emplace_back(ref, std::move(ids));
        }
    }

    std::int64_t cost(const std::string& id) const {
        return id.empty() ? 0 : in.parts.at(id)->unit_micro;
    }

    void pending(std::int64_t bound) {
        residual = std::min(residual.value_or(bound), bound);
    }

    void accept(const DecapAudit& a) {
        auto& front = report.frontier;
        for (const auto& b : front)
            if (b.cost_micro <= a.cost_micro && b.skus <= a.skus && !cheaper(a, b)) return;
        std::erase_if(front, [&](const auto& b) { return a.cost_micro <= b.cost_micro && a.skus <= b.skus; });
        front.push_back(a);
    }

    bool full() const { return scores.size() >= in.p.max_populations; }

    double visit(const DecapPopulation& pop) {
        auto found = scores.find(pop);
        if (found != scores.end()) return found->second;
        auto a = in.bill(pop, false);
        double score = std::numeric_limits<double>::infinity();
        if (a.in_stock) {
            a = pop == in.original ? report.before : analyze(in, std::move(a));
            if (!a.resolved) {
                ++report.unresolved;
                ++report.unresolved_reasons[a.unresolved_reason];
                pending(a.cost_micro);
            } else {
                score = std::max({1.0, ratio(a.worst), a.ripple_ratio, a.droop_bound_v / a.droop_limit_v});
                if (a.feasible()) accept(a);
            }
            for (const auto& peak : a.peaks)
                if (peak.ohm > peak.target_ohm) report.rejected_peaks.emplace_back(pop, peak);
        }
        scores.emplace(pop, score);
        return score;
    }

    // Start with the cheapest bill. Greedily reduce the largest normalized
    // violation, then price and line count. Also try exchanging two sites.
    void improve(DecapPopulation pop) {
        auto rank = [&](const DecapPopulation& candidate) {
            auto a = in.bill(candidate, false);
            return std::tuple{visit(candidate), a.cost_micro, a.skus, candidate};
        };
        auto best = rank(pop);
        while (!full()) {
            auto consider = [&](const DecapPopulation& candidate) {
                if (!full()) best = std::min(best, rank(candidate));
            };
            for (const auto& [ref, ids] : options) {
                auto next = pop;
                for (const auto& id : ids) {
                    next[ref] = id;
                    consider(next);
                }
                for (const auto& [other, allowed] : options) {
                    if (other >= ref || pop.at(other) == pop.at(ref)) continue;
                    if (std::find(ids.begin(), ids.end(), pop.at(other)) == ids.end() ||
                        std::find(allowed.begin(), allowed.end(), pop.at(ref)) == allowed.end()) continue;
                    next = pop;
                    std::swap(next[ref], next[other]);
                    consider(next);
                }
            }
            if (pop == std::get<3>(best)) break;
            pop = std::get<3>(best);
        }
    }

    // Unassigned sites retain their cheapest option. The prefix's distinct
    // line count and this relaxed bill are lower bounds for all descendants.
    void branch(DecapPopulation& pop, std::size_t depth, std::int64_t bound,
                std::map<std::string, std::uint64_t>& counts) {
        for (const auto& a : report.frontier)
            if (a.cost_micro <= bound && a.skus <= counts.size() &&
                (a.cost_micro < bound || a.skus < counts.size())) return;
        if (depth == options.size() && scores.contains(pop)) return;
        if (full()) {
            pending(bound);
            return;
        }
        if (depth == options.size()) {
            visit(pop);
            return;
        }
        const auto& [ref, ids] = options[depth];
        for (const auto& id : ids) {
            pop[ref] = id;
            bool available = true;
            if (!id.empty()) {
                auto qty = ++counts[id];
                available = !in.p.enforce_stock || qty <= in.parts.at(id)->stock.value_or(0) / in.p.build_qty;
            }
            if (available) branch(pop, depth + 1, bound - cost(ids.front()) + cost(id), counts);
            if (!id.empty() && !--counts[id]) counts.erase(id);
        }
        pop[ref] = ids.front();
    }

    DecapReport run() {
        DecapPopulation pop;
        for (const auto& [ref, ids] : options) pop[ref] = ids.front();
        improve(pop);
        std::map<std::string, std::uint64_t> counts;
        branch(pop, 0, in.bill(pop, false).cost_micro, counts);
        report.evaluated = scores.size();
        report.complete = !residual;
        std::sort(report.frontier.begin(), report.frontier.end(), cheaper);
        if (report.frontier.empty()) {
            report.status = residual ? "inconclusive" : "infeasible";
        } else {
            report.status = residual ? "feasible" : "optimal";
            pending(report.frontier.front().cost_micro);
        }
        report.lower_bound_micro = residual;
        return std::move(report);
    }
};

std::string quote(const std::string& value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << '"';
    for (unsigned char c : value) {
        if (c < 32) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << int(c);
        else {
            if (c == '"' || c == '\\') out << '\\';
            out << c;
        }
    }
    return out.str() + '"';
}
}  // namespace

DecapReport DecapPopulationOptimizer::optimize(const DecapProblem& problem) const {
    Input in(problem);
    return Search(in).run();
}

DecapAudit DecapPopulationOptimizer::evaluate(const DecapProblem& problem, const DecapPopulation& pop) const {
    Input in(problem);
    return analyze(in, in.bill(pop, false));
}

std::string DecapReport::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(17);
    auto population = [&](const DecapPopulation& pop) {
        out << '{';
        bool comma = false;
        for (const auto& [ref, id] : pop) {
            if (comma) out << ',';
            out << quote(ref) << ':' << quote(id);
            comma = true;
        }
        out << '}';
    };
    auto peak = [&](const DecapPeak& v) {
        out << R"({"drive":)" << quote(v.drive) << R"(,"sense":)" << quote(v.sense)
            << R"(,"corner":)" << quote(v.corner) << R"(,"hz":)" << v.hz
            << R"(,"ohm":)" << v.ohm << R"(,"target_ohm":)" << v.target_ohm
            << R"(,"margin_ohm":)" << v.target_ohm - v.ohm << '}';
    };
    auto audit = [&](const DecapAudit& a) {
        out << R"({"population":)";
        population(a.population);
        out << R"(,"cost_micro":)" << a.cost_micro << R"(,"skus":)" << a.skus
            << R"(,"corners":)" << a.corners << R"(,"resolved":)" << a.resolved
            << R"(,"unresolved_reason":)" << quote(a.unresolved_reason)
            << R"(,"in_stock":)" << a.in_stock << R"(,"rechecked":)" << a.rechecked
            << R"(,"feasible":)" << a.feasible() << R"(,"droop_v":)" << a.droop_v
            << R"(,"droop_bound_v":)" << a.droop_bound_v << R"(,"droop_limit_v":)" << a.droop_limit_v
            << R"(,"ripple_ratio":)" << a.ripple_ratio << R"(,"rms_a":{)";
        bool comma = false;
        for (const auto& [ref, amps] : a.rms_a) {
            if (comma) out << ',';
            out << quote(ref) << ':' << amps;
            comma = true;
        }
        out << R"(},"worst":)";
        peak(a.worst);
        out << R"(,"peaks":[)";
        for (std::size_t i = 0; i < a.peaks.size(); ++i) {
            if (i) out << ',';
            peak(a.peaks[i]);
        }
        out << "]}";
    };
    out << R"({"rail":)" << quote(rail) << R"(,"status":)" << quote(status)
        << R"(,"complete":)" << complete << R"(,"evaluated":)" << evaluated
        << R"(,"unresolved":)" << unresolved << R"(,"unresolved_reasons":{)";
    for (auto it = unresolved_reasons.begin(); it != unresolved_reasons.end(); ++it) {
        if (it != unresolved_reasons.begin()) out << ',';
        out << quote(it->first) << ':' << it->second;
    }
    out << R"(},"lower_bound_micro":)";
    if (lower_bound_micro) out << *lower_bound_micro;
    else out << "null";
    out << R"(,"before":)";
    audit(before);
    out << R"(,"frontier":[)";
    for (std::size_t i = 0; i < frontier.size(); ++i) {
        if (i) out << ',';
        audit(frontier[i]);
    }
    out << R"(],"rejected_peaks":[)";
    for (std::size_t i = 0; i < rejected_peaks.size(); ++i) {
        if (i) out << ',';
        out << R"({"population":)";
        population(rejected_peaks[i].first);
        out << R"(,"peak":)";
        peak(rejected_peaks[i].second);
        out << '}';
    }
    out << R"(],"after":)";
    if (frontier.empty()) return out.str() + "null}";
    const auto& best = frontier.front();
    audit(best);
    out << R"(,"savings_micro":)" << before.cost_micro - best.cost_micro
        << R"(,"sku_reduction":)" << static_cast<std::int64_t>(before.skus) - static_cast<std::int64_t>(best.skus)
        << R"(,"patch":[)";
    bool comma = false;
    for (const auto& [ref, id] : best.population) {
        const auto& old = before.population.at(ref);
        if (old == id) continue;
        if (comma) out << ',';
        comma = true;
        out << R"({"ref":)" << quote(ref) << R"(,"action":)"
            << quote(id.empty() ? "DNP" : old.empty() ? "populate MPN" : "change value")
            << R"(,"from":)" << quote(old) << R"(,"to":)" << quote(id) << '}';
    }
    return out.str() + "]}";
}

}  // namespace kr
