// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/moisture_hygro_fem.hpp"
#include "kr/msl_reflow_audit.hpp"
#include "kr/multiphysics_materials.hpp"
#include <algorithm>
#include <cmath>
#include <future>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr::fem {
namespace {
using detail::require;
bool unit(double w) {
    return w >= 0 && w <= 1;
}
double diffusivity(const Sorption& a, double t) {
    auto hi = a.diffusivity.lower_bound(t);
    require(hi != a.diffusivity.end() && (hi->first == t || hi != a.diffusivity.begin()),
            "missing D(T)");
    if (hi->first == t)
        return hi->second;
    auto lo = std::prev(hi);
    return std::lerp(lo->second, hi->second, (t - lo->first) / (hi->first - lo->first));
}
SorptionData resolve(const Sorption& a, double t) {
    if (a.record) {
        const auto& r = *a.record;
        auto read = [&](const char* name, const char* unit) {
            try {
                return r.require(name, unit, t + 273.15);
            } catch (const std::invalid_argument& e) {
                throw std::invalid_argument(std::string(name) + " " + e.what());
            }
        };
        // One kg/m^3 equals one microgram/mm^3. Only D needs a scale factor.
        return {read("D_m", "m^2/s") * 1e6, read("C_sat", "kg/m^3"), read("beta_m", "m^3/kg"),
                r.material.source};
    }
    require(a.saturation.has_value(), "missing C_sat");
    require(a.beta.has_value(), "missing beta_m");
    for (auto [temperature, d] : a.diffusivity)
        require(std::isfinite(temperature) && temperature > -273.15 && std::isfinite(d) && d > 0,
                "invalid D(T)");
    return {diffusivity(a, t), *a.saturation, *a.beta, "Direct input"};
}

// Resolve all stages before the first solve. Read errors in input order.
using Table = std::vector<std::vector<SorptionData>>;
Table prepare(const Moisture& m, unsigned workers) {
    require(workers > 0 && workers <= 64, "invalid worker count");
    for (const auto& s : m.schedule)
        require(s.steps > 0 && s.seconds / s.steps > 0 && std::isfinite(s.seconds) &&
                    s.temperature_c > -273.15 && std::isfinite(s.temperature_c),
                "invalid climate");
    const size_t count = m.materials.size();
    Table table(m.schedule.size(), std::vector<SorptionData>(count));
    const size_t total = table.size() * count;
    const size_t jobs = std::min<size_t>(workers, total);
    auto fill = [&](size_t job) {
        for (size_t i = total * job / jobs; i < total * (job + 1) / jobs; ++i) {
            auto& a = table[i / count][i % count];
            a = resolve(m.materials[i % count], m.schedule[i / count].temperature_c);
            require(a.diffusivity_mm2_s > 0 && std::isfinite(a.diffusivity_mm2_s), "invalid D_m");
            require(a.saturation > 0 && std::isfinite(a.saturation), "invalid C_sat");
            require(a.beta >= 0 && std::isfinite(a.beta * a.saturation), "invalid beta_m");
        }
    };
    std::vector<std::future<void>> tasks;
    for (size_t j = 1; j < jobs; ++j)
        tasks.push_back(std::async(std::launch::async, fill, j));
    fill(0);
    for (auto& task : tasks)
        task.get();
    return table;
}
struct Boundary {
    size_t count = 0, material = 0;
};
using Face = std::vector<size_t>;
using Faces = std::map<Face, Boundary>;
Faces boundaries(const Mesh& mesh, std::vector<size_t>& interface_nodes) {
    Faces faces;
    std::vector<bool> shared(mesh.points.size());
    for (const auto& e : mesh.cells) {
        for (size_t j = 0; j < e.nodes.size(); ++j) {
            auto face = e.nodes;
            face.erase(face.begin() + j);
            std::sort(face.begin(), face.end());
            auto& f = faces[face];
            require(++f.count <= 2, "more than two cells on one face");
            if (f.count == 2 && f.material != e.material)
                for (auto node : face)
                    shared[node] = true;
            f.material = e.material;
        }
    }
    for (size_t i = 0; i < shared.size(); ++i)
        if (shared[i])
            interface_nodes.push_back(i);
    std::erase_if(faces, [](const auto& item) { return item.second.count != 1; });
    return faces;
}
struct Operator {
    detail::System k;
    std::vector<double> capacity, robin, source;
    std::vector<std::optional<double>> fixed;
    size_t width;
    Operator(size_t n, size_t band)
        : k(n, band), capacity(n), robin(n), source(n), fixed(n), width(band) {}
    void assemble(const Mesh& mesh, const Climate& step, const std::vector<SorptionData>& data,
                  Faces faces) {
        for (const auto& e : mesh.cells) {
            const auto& a = data[e.material];
            double d = a.diffusivity_mm2_s;
            for (auto& q : detail::quadrature(mesh, e)) {
                double volume = q.dv * a.saturation;
                for (int i = 0; i < q.count; i++) {
                    auto x = e.nodes[i];
                    capacity[x] += volume * q.n[i];
                    for (int j = i + 1; j < q.count; j++)
                        k.at(x, e.nodes[j]) += volume * d *
                                               std::inner_product(q.grad[i].begin(), q.grad[i].end(),
                                                                  q.grad[j].begin(), 0.);
                }
            }
        }
        // Symmetric edge diffusion on obtuse meshes. Preserve row sums,
        // and hence sealed mass, while enforcing a discrete maximum principle.
        for (size_t i = 0; i < capacity.size(); i++) {
            require(capacity[i] > 0 && std::isfinite(capacity[i]), "invalid node capacity");
            for (size_t j = i + 1; j <= i + width && j < capacity.size(); j++) {
                double& v = k.at(i, j);
                require(std::isfinite(v), "invalid diffusion matrix");
                v = std::min(0., v);
                k.at(i, i) -= v;
                k.at(j, j) -= v;
            }
        }
        for (auto& bc : step.surfaces) {
            auto f = bc.nodes;
            std::sort(f.begin(), f.end());
            auto it = faces.find(f);
            require(it != faces.end() && unit(bc.ambient),
                    "invalid or repeated boundary face");
            double sat = data[it->second.material].saturation;
            faces.erase(it);
            if (bc.type == Exposure::sealed)
                continue;
            if (bc.type == Exposure::saturation) {
                for (auto x : f) {
                    require(!fixed[x] || *fixed[x] == bc.ambient, "conflicting surface wetness");
                    fixed[x] = bc.ambient;
                }
                continue;
            }
            require(bc.type == Exposure::transfer && bc.transfer_mm_s > 0 &&
                        std::isfinite(bc.transfer_mm_s),
                    "invalid transfer coefficient");
            Vec a = mesh.points[f[0]], b = mesh.points[f[1]];
            double area = std::hypot(a[0] - b[0], a[1] - b[1]) * mesh.depth_mm;
            if (f.size() == 3) {
                auto c = mesh.points[f[2]];
                for (int j = 0; j < 3; j++) {
                    b[j] -= a[j];
                    c[j] -= a[j];
                }
                area = std::hypot(b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2],
                                  b[0] * c[1] - b[1] * c[0]) *
                       .5;
            }
            for (auto x : f) {
                double w = area / f.size();
                if (mesh.mode == Mode::axisymmetric)
                    w = std::numbers::pi * std::hypot(a[0] - b[0], a[1] - b[1]) *
                        (a[0] + b[0] + mesh.points[x][0]) / 3;
                double h = w * sat * bc.transfer_mm_s;
                robin[x] += h;
                source[x] += h * bc.ambient;
            }
        }
    }
    std::vector<double> advance(const std::vector<double>& w, const std::vector<double>& old, double dt,
                                bool second) const {
        auto a = k;
        auto rhs = source;
        for (size_t i = 0; i < w.size(); i++) {
            a.at(i, i) += robin[i] + capacity[i] * (second ? 1.5 : 1) / dt;
            rhs[i] += capacity[i] * (second ? 2 * w[i] - .5 * old[i] : w[i]) / dt;
        }
        return a.solve(rhs, fixed);
    }
    double flux(const std::vector<double>& w, const std::vector<double>& prev,
                const std::vector<double>& old, double dt, bool second) const {
        double sum = 0;
        for (size_t i = 0; i < w.size(); i++) {
            if (!fixed[i])
                sum += source[i] - robin[i] * w[i];
            else {
                sum += capacity[i] *
                       ((w[i] - prev[i]) + (second ? .5 * (w[i] - 2 * prev[i] + old[i]) : 0)) / dt;
                for (size_t j = i > width ? i - width : 0; j <= i + width && j < w.size(); j++) {
                    // Recover Dirichlet flux from the unmodified diffusion operator.
                    // Use a symmetric accessor on the stored upper triangle.
                    sum += k.at(i, j) * w[j];
                }
            }
        }
        return sum;
    }
};
} // namespace
MoistureReport diffuse(const Moisture& m, unsigned workers) try {
    const auto& mesh = m.mesh;
    size_t n = mesh.points.size(), band = 0;
    require(n && !mesh.cells.empty() && !m.schedule.empty() && unit(m.reference_w),
            "missing mesh or climate");
    for (auto& e : mesh.cells) {
        require(e.nodes.size() == size_t(mesh.dim() + 1) && e.material < m.materials.size(),
                "linear simplex and measured data required");
        for (auto i : e.nodes)
            require(i < n && (mesh.mode != Mode::axisymmetric || mesh.points[i][0] >= 0),
                    "invalid diffusion geometry");
        auto [a, b] = std::minmax_element(e.nodes.begin(), e.nodes.end());
        band = std::max(band, *b - *a);
    }
    auto w = m.initial;
    if (w.empty())
        w.resize(n);
    require(w.size() == n && std::all_of(w.begin(), w.end(), unit), "invalid initial wetness");
    MoistureReport out;
    out.properties = prepare(m, workers);
    const auto faces = boundaries(mesh, out.interface_nodes);
    double exchange = 0, time = 0;
    std::vector<double> previous_capacity;
    for (size_t stage = 0; stage < m.schedule.size(); ++stage) {
        const auto& step = m.schedule[stage];
        const auto& data = out.properties[stage];
        Operator op(n, band);
        op.assemble(mesh, step, data, faces);
        if (stage == 0) {
            out.initial_mass = std::inner_product(w.begin(), w.end(), op.capacity.begin(), 0.);
            require(std::isfinite(out.initial_mass), "invalid initial mass");
        } else {
            // Keep the water mass at each node when the temperature changes C_sat.
            for (size_t i = 0; i < n; ++i) {
                if (previous_capacity[i] != op.capacity[i])
                    w[i] = w[i] * previous_capacity[i] / op.capacity[i];
                require(w[i] >= 0 && w[i] <= 1 + 1e-12, "stage requires supersaturation");
                w[i] = std::min(1., w[i]);
            }
        }
        double dt = step.seconds / step.steps, last = 0;
        std::vector<double> old;
        for (int j = 0; j < step.steps; j++) {
            bool second = m.bdf2 && j;
            auto next = op.advance(w, old, dt, second);
            // Restart with BE at stage boundaries and if BDF2 overshoots.
            if (second && !std::all_of(next.begin(), next.end(), unit)) {
                second = false;
                next = op.advance(w, old, dt, false);
            }
            for (double& v : next) {
                require(v >= 0 && v <= 1 + 1e-10, "wetness out of range");
                v = std::min(1., v);
            }
            double inward = dt * op.flux(next, w, old, dt, second);
            last = second ? (2 * inward + last) / 3 : inward;
            exchange += last;
            require(std::isfinite(exchange) && time + dt > time && std::isfinite(time + dt),
                    "invalid exchange or time");
            time += dt;
            old = std::move(w);
            w = std::move(next);
            Uptake u;
            u.seconds = time;
            u.exchange = exchange;
            u.wetness = w;
            u.mass = std::inner_product(w.begin(), w.end(), op.capacity.begin(), 0.);
            require(std::isfinite(u.mass), "invalid water mass");
            for (auto node : out.interface_nodes)
                u.peak_interface_w = std::max(u.peak_interface_w.value_or(0.), w[node]);
            for (auto& e : mesh.cells) {
                const auto& a = data[e.material];
                for (auto x : e.nodes) {
                    u.concentration.push_back(a.saturation * w[x]);
                    u.swelling.push_back(a.beta * a.saturation * (w[x] - m.reference_w));
                }
            }
            out.history.push_back(std::move(u));
        }
        previous_capacity = std::move(op.capacity);
    }
    return out;
} catch (const std::invalid_argument& e) {
    return {e.what(), {}, {}, {}};
}
Report hygrothermal(const Moisture& m, std::vector<Material> materials, Stage stage, unsigned workers) {
    auto r = diffuse(m, workers);
    if (!r.unassessed.empty())
        return {r.unassessed, {}};
    stage.swelling = std::move(r.history.back().swelling);
    stage.temperature_c = m.schedule.back().temperature_c;
    stage.nodal_c.clear();
    Model model;
    model.mesh = m.mesh;
    model.materials = std::move(materials);
    model.stages.push_back(std::move(stage));
    return solve(model, workers);
}

JointScreen joint_opening(const JointStrip& package, const JointStrip& board, double limit_mm,
                          unsigned workers) try {
    require(limit_mm >= 0 && std::isfinite(limit_mm), "invalid opening limit");
    auto span = [](const JointStrip& strip) {
        const auto& mesh = strip.moisture.mesh;
        require(mesh.mode == Mode::plane_stress || mesh.mode == Mode::plane_strain,
                "expected planar joint strip");
        auto [left, mid, right] = strip.face;
        const auto& p = mesh.points;
        require(std::max({left, mid, right}) < p.size(), "unknown joint node");
        const double length = p[right][0] - p[left][0];
        const double tolerance = 1e-10 * length;
        require(length > 0 && std::isfinite(length) &&
                    std::abs(p[mid][0] - std::midpoint(p[left][0], p[right][0])) <= tolerance &&
                    std::abs(p[mid][1] - p[left][1]) <= tolerance &&
                    std::abs(p[right][1] - p[left][1]) <= tolerance,
                "expected a straight joint face with a centre node");
        return length;
    };
    const double length = span(package);
    require(std::abs(length - span(board)) <= 1e-10 * length, "different joint spans");
    auto evaluate = [&](const JointStrip& strip) {
        const auto r = hygrothermal(strip.moisture, strip.materials, strip.stage, workers);
        if (!r.unassessed.empty())
            throw std::invalid_argument(r.unassessed);
        auto [left, mid, right] = strip.face;
        return bow(r.history.back(), left, mid, right);
    };
    const double top = evaluate(package);
    const double bottom = evaluate(board);
    const double gap = top - bottom;
    require(std::isfinite(limit_mm - gap), "invalid joint opening");
    return {{}, top, bottom, gap, limit_mm - gap};
} catch (const std::invalid_argument& e) {
    return {e.what()};
}

VaporScreen reflow_vapor(const MoistureReport& report, const ReflowProfile& profile, double limit_mpa) {
    if (!report.unassessed.empty())
        return {report.unassessed};
    if (report.history.empty() || !report.history.back().peak_interface_w ||
        !unit(*report.history.back().peak_interface_w))
        return {"missing interface wetness"};
    const double t = profile.peak_c + 273.15;
    if (!(t >= 273.16 && t <= 647.096 && limit_mpa > 0 && std::isfinite(limit_mpa)))
        return {"invalid peak or pressure limit"};
    // IAPWS saturation pressure (1992 release). Assume water activity equals
    // residual wetness and no water escapes during the rise to peak.
    const double x = 1 - t / 647.096;
    const double sum = -7.85951783 * x + 1.84408259 * std::pow(x, 1.5) - 11.7866497 * std::pow(x, 3)
                       + 22.6807411 * std::pow(x, 3.5) - 15.9618719 * std::pow(x, 4)
                       + 1.80122502 * std::pow(x, 7.5);
    const double saturation = 22.064 * std::exp(647.096 / t * sum);
    const double partial = *report.history.back().peak_interface_w * saturation;
    if (!std::isfinite(partial / limit_mpa))
        return {"invalid pressure ratio"};
    return {{}, saturation, partial, partial / limit_mpa};
}
} // namespace kr::fem
