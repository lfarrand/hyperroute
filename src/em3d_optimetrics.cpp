// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_optimetrics.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <future>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kr::optimetrics {
namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

using Json = detail::JsonValue;

Json parse(std::string_view cutout) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(cutout).parse(root, error)) throw std::invalid_argument(error);
    return root;
}

const Json& resolve(const Json& root, std::string_view path) {
    require(path.starts_with("/geometry/") || path.starts_with("/stackup/"), "bad cutout path");
    const Json* node = &root;
    while (!path.empty()) {
        path.remove_prefix(1);
        const auto end = path.find('/');
        const auto key = path.substr(0, end);
        if (node->kind == Json::Kind::Array) {
            std::size_t i = 0;
            const auto [last, ec] = std::from_chars(key.data(), key.data() + key.size(), i);
            require(ec == std::errc{} && last == key.data() + key.size() && i < node->arr_val.size(),
                    "bad array index");
            node = &node->arr_val[i];
        } else {
            const auto it = node->obj_val.find(std::string(key));
            require(it != node->obj_val.end(), "unknown cutout field");
            node = &it->second;
        }
        if (end == path.npos) break;
        path.remove_prefix(end);
    }
    require(node->kind == Json::Kind::Number, "axis must bind a number");
    return *node;
}

struct Binding {
    std::size_t offset, length, axis;
};

class Model {
    const Study& study;
    const Clearance& clear;
    const Solve& solve;
    std::vector<Binding> edits;

public:
    Point nominal;

    Model(const Study& s, const Clearance& c, const Solve& f) : study(s), clear(c), solve(f) {
        require(s.budget && s.workers && !s.axes.empty() && c && f, "incomplete study");
        require(s.backend >= Backend::fdtd && s.backend <= Backend::pypeec, "unknown backend");
        auto root = parse(s.cutout);
        require(root.obj_val["schema"].str_val == "kr.em3d.cutout" &&
                root.obj_val["schema_version"].int_val == 1 && root.obj_val["units"].str_val == "nm" &&
                root.obj_val["y_axis"].str_val == "down", "unsupported cutout");
        for (const auto& a : s.axes) {
            const auto& v = resolve(root, a.path);
            require(std::isfinite(a.high - a.low) && a.low < a.high && a.low <= v.num_val &&
                    v.num_val <= a.high && std::isfinite(a.sigma) && a.sigma >= 0, "bad axis bounds");
            require(!a.integral || (v.is_int && std::abs(a.low) < 0x1p53 && std::abs(a.high) < 0x1p53),
                    "invalid integral axis");
            if (a.path.ends_with("/dk")) require(a.low >= 1, "invalid permittivity");
            if (a.path.ends_with("/df")) require(a.low >= 0, "invalid loss tangent");
            const auto end = s.cutout.find_first_not_of("0123456789-.eE+", v.byte_start);
            edits.push_back({v.byte_start, end - v.byte_start, nominal.size()});
            nominal.push_back(v.num_val);
        }
        std::sort(edits.begin(), edits.end(), [](auto a, auto b) { return a.offset > b.offset; });
        for (std::size_t i = 1; i < edits.size(); ++i)
            require(edits[i-1].offset != edits[i].offset, "duplicate axis");
    }

    Trial run(Point p, Em3dMesh mesh, std::size_t* calls = nullptr) const {
        std::string data = study.cutout;
        for (auto [offset, length, i] : edits) {
            const auto& a = study.axes[i];
            if (a.integral) p[i] = std::round(p[i]);
            if (!(p[i] >= a.low && p[i] <= a.high)) return {{}, {Status::censored, {}, "bounds"}};
            char buf[64];
            const auto num = a.integral ? std::to_chars(buf, buf + sizeof buf, static_cast<long long>(p[i]))
                                        : std::to_chars(buf, buf + sizeof buf, p[i]);
            data.replace(offset, length, buf, static_cast<std::size_t>(num.ptr - buf));
        }
        Trial trial{{}, {}, input_sha256(data)};
        try {
            if (!clear(data)) {
                trial.result = {Status::censored, {}, "clearance"};
                return trial;
            }
            trial.point = std::move(p);
            if (calls) ++*calls;
            auto result = solve(study.backend, data, mesh);
            require(result.status >= Status::pass && result.status <= Status::censored, "invalid status");
            for (double value : result.objectives) require(std::isfinite(value), "nonfinite objective");
            trial.result = std::move(result);
        } catch (const std::logic_error& e) {
            trial.result.reason = e.what();
        } catch (const std::runtime_error& e) {
            trial.result.reason = e.what();
        }
        return trial;
    }
};

// Sobol direction numbers from primitive polynomials over GF(2).
double sobol(std::uint32_t index, std::size_t dim, std::uint32_t shift) {
    struct Polynomial { unsigned degree, taps, initial[5]; };
    static constexpr Polynomial poly[] = {
        {1, 0, {1}}, {2, 1, {1, 3}}, {3, 1, {1, 3, 1}}, {3, 2, {1, 1, 1}},
        {4, 1, {1, 1, 3, 3}}, {4, 4, {1, 3, 5, 13}}, {5, 2, {1, 1, 5, 5, 17}}};
    std::uint32_t v[32]{};
    auto gray = index ^ (index >> 1);
    for (unsigned j = 0; gray; ++j, gray >>= 1) {
        if (!dim) v[j] = 1u << (31-j);
        else {
            const auto& p = poly[dim-1];
            if (j < p.degree) v[j] = p.initial[j] << (31-j);
            else {
                v[j] = v[j-p.degree] ^ (v[j-p.degree] >> p.degree);
                for (unsigned k = 1; k < p.degree; ++k)
                    if ((p.taps >> (p.degree-1-k)) & 1u) v[j] ^= v[j-k];
            }
        }
        if (gray & 1u) shift ^= v[j];
    }
    return (shift + 0.5) * 0x1p-32;
}

double quantile(double u) {
    double lo = -10, hi = 10;
    for (int i = 0; i < 60; ++i) {
        const double mid = std::midpoint(lo, hi);
        if (0.5 * std::erfc(-mid / std::numbers::sqrt2) < u) lo = mid;
        else hi = mid;
    }
    return lo;
}

std::vector<Point> design(const Study& s, const Plan& plan, const Point& nominal) {
    require(plan.design >= Design::grid && plan.design <= Design::latin, "unknown design");
    const auto n = nominal.size();
    const auto& values = plan.values;
    if (plan.design == Design::list) {
        require(!values.empty() && values.size() <= s.budget, "list budget");
        for (const auto& row : values) require(row.size() == n, "list dimensions");
        return values;
    }
    if (plan.design == Design::grid) {
        require(values.size() == n, "grid dimensions");
        std::size_t total = 1;
        for (const auto& axis : values) {
            require(!axis.empty() && axis.size() <= s.budget / total, "grid budget");
            total *= axis.size();
        }
        std::vector<Point> points(total, Point(n));
        for (std::size_t i = 0; i < total; ++i) {
            auto k = i;
            for (std::size_t j = n; j-- > 0; k /= values[j].size())
                points[i][j] = values[j][k % values[j].size()];
        }
        return points;
    }
    const auto count = plan.count;
    require(count && count <= s.budget && count <= UINT32_MAX, "DOE budget");
    require(plan.design != Design::sobol || n <= 8, "Sobol dimension");
    std::vector<Point> points(count, Point(n));
    std::vector<std::size_t> order(count);
    auto seed = plan.seed;
    auto next = [&] { return seed = 1664525u * seed + 1013904223u; };
    for (std::size_t j = 0; j < n; ++j) {
        const auto& axis = s.axes[j];
        const auto shift = next();
        if (plan.design == Design::latin) {
            std::iota(order.begin(), order.end(), std::size_t{0});
            for (auto i = count; i > 1; --i)
                std::swap(order[i-1], order[(static_cast<std::uint64_t>(next()) * i) >> 32]);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const double u = plan.design == Design::latin
                ? (static_cast<double>(order[i]) + 0.5) / static_cast<double>(count)
                : sobol(static_cast<std::uint32_t>(i), j, shift);
            points[i][j] = axis.sigma ? nominal[j] + axis.sigma * quantile(u)
                                      : std::lerp(axis.low, axis.high, u);
        }
    }
    return points;
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

std::string number(double value) {
    // Invalid requests stay distinct in the ledger. No non-finite JSON numbers.
    if (!std::isfinite(value)) return std::isnan(value) ? "\"nan\"" : (value < 0 ? "\"-inf\"" : "\"inf\"");
    char buf[64];
    return {buf, std::to_chars(buf, buf + sizeof buf, value).ptr};
}

std::string array(const Point& point) {
    std::string out = "[";
    for (double value : point) {
        if (out.size() > 1) out += ',';
        out += number(value);
    }
    return out + ']';
}

// Write after join. Neither scheduling, runtime nor the requested worker count
// belongs in the identity of a physical experiment.
std::string manifest(const Study& s, const Plan& plan, const std::vector<Point>& draws,
                     const std::vector<Trial>& trials) {
    constexpr std::string_view backends[]{"fdtd", "palace", "openems", "pypeec"};
    constexpr std::string_view designs[]{"grid", "list", "sobol", "latin"};
    constexpr std::string_view statuses[]{"pass", "miss", "failed", "censored"};
    std::string out = R"({"schema":"kr.em3d.sweep","schema_version":1,"cutout_sha256":)";
    out += quote(input_sha256(s.cutout)) + ",\"backend\":" + quote(backends[static_cast<int>(s.backend)]);
    out += ",\"design\":" + quote(designs[static_cast<int>(plan.design)]);
    out += ",\"seed\":" + std::to_string(plan.seed) + ",\"axes\":[";
    for (const auto& a : s.axes) {
        if (out.back() != '[') out += ',';
        out += "{\"path\":" + quote(a.path) + ",\"low\":" + number(a.low) + ",\"high\":" + number(a.high);
        out += ",\"integral\":";
        out += a.integral ? "true" : "false";
        out += ",\"sigma\":" + number(a.sigma) + "}";
    }
    out += "],\"trials\":[";
    for (std::size_t i = 0; i < trials.size(); ++i) {
        const auto& t = trials[i];
        const auto& r = t.result;
        if (i) out += ',';
        out += "{\"draw\":" + array(draws[i]) + ",\"point\":" + array(t.point);
        out += ",\"cutout_sha256\":" + quote(t.cutout_sha256) + ",\"elements\":" + std::to_string(r.elements);
        out += ",\"status\":" + quote(statuses[static_cast<int>(r.status)]);
        out += ",\"objectives\":" + array(r.objectives) + ",\"reason\":" + quote(r.reason) + "}";
    }
    return out + "]}\n";
}
}  // namespace

Solve bind_solver(Backend backend, Em3dCheck check, Em3dSolver solver, Score score) {
    require(solver && score, "missing EM solver or score");
    return [backend, check = std::move(check), solver = std::move(solver), score = std::move(score)]
           (Backend requested, std::string_view data, Em3dMesh mesh) -> Evaluation {
        require(requested == backend, "wrong EM backend");
        const auto root = parse(data);
        const auto& ports = root.obj_val.at("request").obj_val.at("ports").arr_val;
        std::vector<std::string> names;
        for (const auto& port : ports) names.push_back(port.obj_val.at("name").str_val);
        const auto run = solver(data, mesh, check);
        const auto errors = audit_em3d_run(run, check, names);
        if (!errors.empty()) return {Status::failed, {}, errors.front(), run.elements};
        auto result = score(run);
        result.elements = run.elements;
        return result;
    };
}

double Report::yield() const {
    require(!trials.empty(), "empty yield");
    const auto passed = std::count_if(trials.begin(), trials.end(),
        [](const Trial& t) { return t.result.status == Status::pass; });
    return static_cast<double>(passed) / static_cast<double>(trials.size());
}

Report sweep(const Study& s, const Plan& plan, const Clearance& clear, const Solve& solve) {
    Model model(s, clear, solve);
    auto points = design(s, plan, model.nominal);
    Report out;
    out.trials.resize(points.size());
    std::atomic_size_t cursor{0};
    auto worker = [&] {
        for (;;) {
            auto i = cursor.fetch_add(1);
            if (i >= points.size()) return;
            out.trials[i] = model.run(points[i], Em3dMesh::coarse);
        }
    };
    std::vector<std::future<void>> tasks;
    for (std::size_t i = 1; i < std::min(s.workers, points.size()); ++i)
        tasks.push_back(std::async(std::launch::async, worker));
    worker();
    for (auto& task : tasks) task.get();
    out.manifest_json = manifest(s, plan, points, out.trials);
    out.manifest_sha256 = input_sha256(out.manifest_json);
    return out;
}

namespace {
struct Vertex {
    Point x;
    double cost;
};

Point step(Point x, const Point& d, double scale) {
    for (std::size_t i = 0; i < x.size(); ++i) x[i] += scale * d[i];
    return x;
}

class SearchRun {
    const Study& study;
    Model model;
    const Point& weights;
    static constexpr double infinity = std::numeric_limits<double>::infinity();
    Vertex best{{}, infinity};
    bool passed = false;
    std::uint64_t coarse_elements = 0;
    Optimum out;

    bool available() const { return out.attempts < study.budget - 1; }

    Vertex evaluate(Point x) {
        if (!available()) return {std::move(x), infinity};
        ++out.attempts;
        auto t = model.run(x, Em3dMesh::coarse, &out.solves);
        const auto& r = t.result;
        if (r.status != Status::pass && r.status != Status::miss) return {std::move(x), infinity};
        require(r.objectives.size() == weights.size(), "objective count");
        const auto cost = std::inner_product(weights.begin(), weights.end(), r.objectives.begin(), 0.0);
        require(std::isfinite(cost), "objective overflow");
        const bool acceptable = r.status == Status::pass;
        if ((acceptable && !passed) || (acceptable == passed && cost < best.cost)) {
            best = {t.point, cost};
            passed = acceptable;
            coarse_elements = r.elements;
        }
        return {std::move(t.point), cost};
    }

    void simplex(Vertex start, const std::vector<Point>& directions) {
        const auto n = directions.size();
        std::vector<Vertex> v{start};
        for (const auto& d : directions) v.push_back(evaluate(step(start.x, d, 1)));
        auto cheaper = [](const Vertex& a, const Vertex& b) { return a.cost < b.cost; };
        while (available()) {
            std::stable_sort(v.begin(), v.end(), cheaper);
            Point center(n);
            for (std::size_t i = 0; i < n; ++i)
                center = step(center, v[i].x, 1.0 / static_cast<double>(n));
            const auto away = step(center, v[n].x, -1);
            auto reflected = evaluate(step(center, away, 1));
            if (reflected.cost < v.front().cost) {
                auto expanded = evaluate(step(center, away, 2));
                v[n] = cheaper(expanded, reflected) ? expanded : reflected;
            } else if (reflected.cost < v[n-1].cost) {
                v[n] = reflected;
            } else {
                const bool outside = cheaper(reflected, v[n]);
                auto contracted = evaluate(step(center, away, outside ? 0.5 : -0.5));
                if (cheaper(contracted, outside ? reflected : v[n])) v[n] = contracted;
                else for (std::size_t i = 1; i <= n; ++i)
                    v[i] = evaluate(step(v.front().x, step(v[i].x, v.front().x, -1), 0.5));
            }
        }
    }

    Vertex line(Vertex x, const Point& direction, bool powell) {
        double scale = 1;
        for (int k = 0; k < (powell ? 10 : 1) && available(); ++k) {
            auto plus = evaluate(step(x.x, direction, scale));
            auto minus = evaluate(step(x.x, direction, -scale));
            auto& lower = plus.cost < minus.cost ? plus : minus;
            if (lower.cost < x.cost) x = lower;
            else scale *= 0.5;
        }
        return x;
    }

    void directions(Vertex x, std::vector<Point> basis, bool powell) {
        while (available()) {
            auto origin = x;
            double largest = 0;
            std::size_t replace = 0;
            for (std::size_t i = 0; i < basis.size() && available(); ++i) {
                const auto before = x.cost;
                x = line(x, basis[i], powell);
                if (before - x.cost > largest) {
                    largest = before - x.cost;
                    replace = i;
                }
            }
            if (x.cost < origin.cost) {
                auto displacement = step(x.x, origin.x, -1);
                auto extrapolated = line(x, displacement, powell);
                if (extrapolated.cost < x.cost) {
                    x = extrapolated;
                    if (powell) basis[replace] = displacement;
                }
            } else {
                for (auto& d : basis) for (auto& value : d) value *= 0.5;
            }
        }
    }

public:
    SearchRun(const Study& s, const Clearance& c, const Solve& f, const Point& w)
        : study(s), model(s, c, f), weights(w) {}

    Optimum run(Search method) {
        require(method >= Search::pattern && method <= Search::nelder_mead, "unknown search method");
        const auto n = study.axes.size();
        require(study.budget >= n + 2 && !weights.empty(), "insufficient search budget or objectives");
        for (double w : weights) require(w > 0 && std::isfinite(w), "invalid weight");
        std::vector<Point> basis(n, Point(n));
        for (std::size_t i = 0; i < n; ++i) {
            const auto& a = study.axes[i];
            const double size = std::max(a.integral ? 1.0 : 0.0, (a.high - a.low) / 4);
            basis[i][i] = model.nominal[i] > std::midpoint(a.low, a.high) ? -size : size;
        }
        auto start = evaluate(model.nominal);
        if (method == Search::nelder_mead) simplex(start, basis);
        else directions(start, basis, method == Search::powell);
        if (best.x.empty()) out.diagnostic = "no feasible search point";
        else {
            ++out.attempts;
            auto replay = model.run(best.x, Em3dMesh::fine, &out.solves);
            if (!passed || replay.result.status != Status::pass || replay.result.objectives.size() != weights.size())
                out.diagnostic = "refined holdout rejected: " + replay.result.reason;
            else if (!coarse_elements || replay.result.elements <= coarse_elements)
                out.diagnostic = "refined holdout did not demonstrate mesh refinement";
            else out.verified = std::move(replay);
        }
        return out;
    }
};

bool finite(Complex z) { return std::isfinite(z.real()) && std::isfinite(z.imag()); }

void validate_sample(const Em3dSample& sample, Complex mode_hz) {
    require(!sample.s.empty() && sample.hz > 0 && std::isfinite(sample.hz) &&
            finite(mode_hz) && mode_hz.real() > 0, "invalid nominal");
    for (const auto& row : sample.s) {
        require(row.size() == sample.s.size(), "invalid port count");
        for (auto z : row) require(finite(z), "invalid S matrix");
    }
}

Derivatives differentiate(const Em3dSample& sample, Complex mode_hz, const Matrix& fields,
                          double eps_r, double tan_delta, Complex participation) {
    require(fields.size() == sample.s.size() && !fields.front().empty() && eps_r >= 1 &&
            std::isfinite(eps_r) && tan_delta >= 0 && std::isfinite(tan_delta) &&
            finite(participation), "invalid material or fields");
    for (const auto& row : fields) {
        require(row.size() == fields.front().size(), "inconsistent quadrature");
        for (auto z : row) require(finite(z), "invalid electric field");
    }
    // dS = -j omega eps0 / 2 * integral(E_i . E_j) d(eps_c).
    // For K e = omega^2 M e, df/f = -1/2 (e^T dM e)/(e^T M e).
    constexpr double eps0 = 8.8541878128e-12;
    const Complex multiplier(0, -std::numbers::pi * sample.hz * eps0);
    const Complex dk(1, -tan_delta), df(0, -eps_r);
    const auto modal = -0.5 * mode_hz * participation;
    require(finite(modal * dk) && finite(modal * df), "modal derivative overflow");
    Derivatives d{{sample.s, modal * dk}, {sample.s, modal * df}};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            const auto& e = fields[i];
            auto product = multiplier * std::inner_product(e.begin(), e.end(), fields[j].begin(), Complex{});
            require(finite(product * dk) && finite(product * df), "field integral overflow");
            d.eps_r.s[i][j] = d.eps_r.s[j][i] = product * dk;
            d.tan_delta.s[i][j] = d.tan_delta.s[j][i] = product * df;
        }
    }
    return d;
}

Response predict(const Nominal& m, const Derivatives& d, Radius r, double de, double dt) {
    require(r.eps_r > 0 && r.tan_delta > 0 && std::isfinite(r.eps_r) && std::isfinite(r.tan_delta),
            "missing verified radius");
    if (!(std::abs(de) / r.eps_r + std::abs(dt) / r.tan_delta <= 1) ||
        m.eps_r + de < 1 || m.tan_delta + dt < 0 ||
        !std::isfinite(m.eps_r + de) || !std::isfinite(m.tan_delta + dt))
        throw std::out_of_range("outside verified material perturbation radius");
    Response y{m.sample.s, m.mode_hz + de * d.eps_r.mode_hz + dt * d.tan_delta.mode_hz};
    require(finite(y.mode_hz), "invalid tuned frequency");
    for (std::size_t i = 0; i < y.s.size(); ++i) {
        require(y.s[i].size() == y.s.size(), "invalid nominal ports");
        for (std::size_t j = 0; j < y.s.size(); ++j) {
            y.s[i][j] += de * d.eps_r.s.at(i).at(j) + dt * d.tan_delta.s.at(i).at(j);
            require(finite(y.s[i][j]), "invalid tuned response");
        }
    }
    return y;
}

}  // namespace

Optimum optimize(const Study& s, Search method, const Point& weights,
                 const Clearance& clear, const Solve& solve) {
    return SearchRun(s, clear, solve, weights).run(method);
}

Derivatives adjoint(const Nominal& m) {
    validate_sample(m.sample, m.mode_hz);
    return differentiate(m.sample, m.mode_hz, m.fields, m.eps_r, m.tan_delta, m.participation);
}

std::vector<Derivatives> adjoint(const Em3dSample& sample, Complex mode_hz, std::span<const Region> regions) {
    validate_sample(sample, mode_hz);
    require(!regions.empty(), "missing material regions");
    std::vector<Derivatives> result;
    result.reserve(regions.size());
    for (const auto& r : regions)
        result.push_back(differentiate(sample, mode_hz, r.fields, r.eps_r, r.tan_delta, r.participation));
    return result;
}

Response tune(const Nominal& m, const Derivatives& d, const VerifiedRadius& verified, double de, double dt) {
    // Match the validated linear model without scanning the quadrature arrays.
    require(m.sample.hz == verified.hz && m.eps_r == verified.eps_r && m.tan_delta == verified.tan_delta &&
            m.sample.s == verified.nominal.s && m.mode_hz == verified.nominal.mode_hz &&
            d == verified.slopes, "unverified material model");
    return predict(m, d, verified.radius, de, dt);
}

VerifiedRadius verify_radius(const Nominal& m, const Derivatives& d, Radius r,
                             double max_s_error, double max_mode_error, const MaterialReplay& replay) {
    validate_sample(m.sample, m.mode_hz);
    require(m.eps_r >= 1 && std::isfinite(m.eps_r) && m.tan_delta >= 0 &&
            std::isfinite(m.tan_delta), "invalid nominal material");
    require(replay && std::isfinite(max_s_error) && std::isfinite(max_mode_error) &&
            max_s_error >= 0 && max_mode_error >= 0, "invalid holdout limits");
    for (int axis = 0; axis < 2; ++axis) {
        for (double sign : {-1.0, 1.0}) {
            const double de = axis == 0 ? sign * r.eps_r : 0;
            const double dt = axis == 1 ? sign * r.tan_delta : 0;
            const auto predicted = predict(m, d, r, de, dt);
            const auto measured = replay(m.eps_r + de, m.tan_delta + dt);
            require(measured.s.size() == predicted.s.size() && finite(measured.mode_hz) &&
                    std::abs(predicted.mode_hz - measured.mode_hz) <= max_mode_error * std::abs(measured.mode_hz),
                    "mode or port holdout failed");
            for (std::size_t i = 0; i < measured.s.size(); ++i) {
                require(measured.s[i].size() == measured.s.size(), "invalid replay matrix");
                for (std::size_t j = 0; j < measured.s.size(); ++j)
                    require(std::abs(predicted.s[i][j] - measured.s[i][j]) <= max_s_error,
                            "scattering holdout failed");
            }
        }
    }
    VerifiedRadius verified;
    verified.radius = r;
    verified.hz = m.sample.hz;
    verified.eps_r = m.eps_r;
    verified.tan_delta = m.tan_delta;
    verified.nominal = {m.sample.s, m.mode_hz};
    verified.slopes = d;
    return verified;
}
}  // namespace kr::optimetrics
