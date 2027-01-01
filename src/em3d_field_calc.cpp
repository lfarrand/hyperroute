// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_field_calc.hpp"
#include "kr/portable_from_chars.hpp"
#include "kr/field_dataset_pipeline.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr {
namespace {
using Q = EmQuantity;
using P = EmPoint;
using C = EmPhasor;
void require(bool ok, const char* reason = "invalid expression or field data") {
    if (!ok) throw std::invalid_argument(std::string("em.calc: ") + reason);
}
template <class T> T number(std::string_view& s) {
    T x{};
    auto [end, ec] = kr::from_chars_portable(s.data(), s.data() + s.size(), x);
    require(ec == std::errc{});
    s.remove_prefix(end - s.data());
    return x;
}
struct Type {
    EmDimensions si{};
    bool vector = false;
    bool operator==(const Type&) const = default;
};
struct Node {
    std::string_view op;
    int a = -1, b = -1;
    double literal = 0;
    std::size_t domain = 0;
    Type type{};
    int depth = 1;

    int dimension() const {
        return op == "IntegrateLine" ? 1 : op == "IntegrateSurface" ? 2 : op == "IntegrateVolume" ? 3 : 0;
    }
};
struct Parser {
    std::string_view in;
    std::vector<Node> nodes;
    int geometry = 0;
    bool has_integral = false;

    // Check each node before any field access. At most 256 nodes can
    // contribute to an exponent. The largest leaf exponent is four.
    Type infer(const Node& n) const {
        auto op = n.op;
        if (op == "E") return {{1, 1, -3, -1}, true};
        if (op == "H") return {{0, -1, 0, 1}, true};
        if (op == "J") return {{0, -2, 0, 1}, true};
        if (op == "eps") return {{-1, -3, 4, 2}};
        if (op == "mu") return {{1, 1, -2, -2}};
        if (op == "sigma") return {{-1, -3, 3, 2}};
        if (op == "Rs") return {{1, 2, -3, -2}};
        if (op == "omega") return {{0, 0, -1, 0}};
        if (op == "normal") {
            require(geometry == 2, "normal needs a surface");
            return {{}, true};
        }
        if (op == "num" || op == "tanD") return {};
        auto a = nodes[n.a].type;
        if (int dim = n.dimension()) {
            a.si[1] += dim;
            if (dim < 3) a.vector = false;
            return a;
        }
        if (op == "phase") {
            require(!a.vector, "phase needs a scalar");
            return {};
        }
        if (op == "mag") return {a.si};
        if (n.b < 0) return a;
        auto b = nodes[n.b].type;
        if (op == "+" || op == "-") {
            require(a == b, "incompatible SI dimensions or shapes");
            return a;
        }
        if (op == "dot" || op == "cross") {
            require(a.vector && b.vector, "product needs two vectors");
            a.vector = op == "cross";
        } else {
            require(!b.vector || (op == "*" && !a.vector), "invalid vector product or divisor");
            a.vector = a.vector || b.vector;
        }
        for (int i = 0; i < 4; ++i)
            a.si[i] += op == "/" ? -b.si[i] : b.si[i];
        return a;
    }
    bool eat(std::string_view token) {
        while (in.starts_with(' '))
            in.remove_prefix(1);
        if (!in.starts_with(token)) return false;
        in.remove_prefix(token.size());
        return true;
    }
    int append(Node n) {
        require(nodes.size() < 256);
        for (int child : {n.a, n.b})
            if (child >= 0) n.depth = std::max(n.depth, nodes[child].depth + 1);
        require(n.depth <= 48, "expression too deep");
        n.type = infer(n);
        nodes.push_back(n);
        return int(nodes.size()) - 1;
    }
    // These fixed formulas use the same grammar and checks as a user recipe.
    int formula(std::string_view text, int depth) {
        auto rest = in;
        in = text;
        int index = expr(depth + 1);
        require(in.empty());
        in = rest;
        return index;
    }
    int expr(int depth = 0, int min_prec = 0) {
        require(depth < 48);
        int left;
        if (eat("(")) {
            left = expr(depth + 1);
            require(eat(")"));
        } else if (eat("-"))
            left = append({"neg", expr(depth + 1, 3)});
        else if (!in.empty() && (in.front() == '.' || (in.front() >= '0' && in.front() <= '9'))) {
            auto x = number<double>(in);
            require(std::isfinite(x));
            left = append({"num", -1, -1, x});
        } else {
            auto id =
                in.substr(0, in.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"));
            in.remove_prefix(id.size());
            auto one_of = [&](std::initializer_list<std::string_view> list) {
                return std::find(list.begin(), list.end(), id) != list.end();
            };
            if (id == "Poynting")
                left = formula(".5*re(cross(E,conj(H)))", depth);
            else if (id == "SurfaceLoss")
                left = formula(".5*Rs*mag(cross(normal,H))*mag(cross(normal,H))", depth);
            else if (id == "DielectricLoss")
                left = formula(".5*(sigma+omega*eps*tanD)*mag(E)*mag(E)", depth);
            else if (id == "We" || id == "Wm")
                left = formula(id == "We" ? ".25*eps*mag(E)*mag(E)" : ".25*mu*mag(H)*mag(H)", depth);
            else if (one_of({"E", "H", "J", "eps", "mu", "sigma", "Rs", "tanD", "omega", "normal"}))
                left = append({id});
            else {
                require(eat("("));
                if (id == "real") id = "re";
                if (id == "imag") id = "im";
                Node n{id};
                if (n.dimension()) {
                    require(!geometry, "nested integral");
                    geometry = n.dimension();
                    has_integral = true;
                    eat("");
                    n.domain = number<std::size_t>(in);
                    require(eat(","));
                } else
                    require(one_of({"conj", "re", "im", "mag", "phase", "dot", "cross"}));
                n.a = expr(depth + 1);
                if (n.dimension()) geometry = 0;
                if (one_of({"dot", "cross"})) {
                    require(eat(","));
                    n.b = expr(depth + 1);
                }
                require(eat(")"));
                left = append(n);
            }
        }
        for (;;) {
            eat("");
            auto op = in.substr(0, 1);
            int prec = op == "+" || op == "-" ? 1 : op == "*" || op == "/" ? 2 : 0;
            if (!prec || prec < min_prec) return left;
            in.remove_prefix(1);
            left = append({op, left, expr(depth + 1, prec + 1)});
        }
    }
    explicit Parser(const EmRecipe& recipe) : in(recipe.expression) {
        require(!in.empty() && in.size() <= 4096);
        expr();
        require(eat("") && in.empty());
        require(nodes.back().type.si == recipe.expected, "assignment has incompatible SI dimensions");
    }
};
template <class V> auto cross(const V& a, const V& b) {
    return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
P add(P a, P b, double w = 1) {
    for (int i = 0; i < 3; ++i)
        a[i] += b[i] * w;
    return a;
}
double length(P p) {
    return std::hypot(p[0], p[1], p[2]);
}
Q scalar(double x, EmDimensions d = {}) {
    require(std::isfinite(x));
    return {d, false, {x}};
}
void accumulate(Q& sum, const Q& term, C scale) {
    require(sum.si == term.si && sum.vector == term.vector);
    for (int i = 0; i < 3; ++i)
        sum.value[i] += scale * term.value[i];
}
struct Cell {
    const EmFieldCell& data;
    bool tet;
    P axes[3];
    double jac;
    explicit Cell(const EmFieldCell& c) : data(c), tet(c.geometry_m.size() == 4) {
        if (!c.calibrated) throw std::invalid_argument("em.calc: uncalibrated field cell");
        if (c.absorbing) throw std::invalid_argument("em.calc: PML or absorbing cell");
        require(tet || c.geometry_m.size() == 2);
        require(c.fields.size() == 1 || c.fields.size() == (tet ? 4 : 8));
        for (int i = 0; i < 3; ++i) {
            axes[i] = tet ? add(c.geometry_m[i + 1], c.geometry_m[0], -1) : P{};
            if (!tet) {
                axes[i][i] = c.geometry_m[1][i] - c.geometry_m[0][i];
                require(axes[i][i] > 0);
            }
        }
        auto n = cross(axes[0], axes[1]);
        jac = std::abs(n[0] * axes[2][0] + n[1] * axes[2][1] + n[2] * axes[2][2]);
        require(std::isfinite(jac) && jac > 0);
    }
    P displacement(P p) const {
        P x{};
        for (int i = 0; i < 3; ++i) {
            require(p[i] >= 0 && p[i] <= 1);
            x = add(x, axes[i], p[i]);
        }
        require(!tet || p[0] + p[1] + p[2] <= 1 + 1e-14);
        return x;
    }
    Q sample(const Node& n, P p) const {
        auto op = n.op;
        displacement(p);
        if (op == "eps" || op == "mu") {
            bool e = op == "eps";
            double x = e ? data.epsilon : data.mu;
            require(x > 0);
            return scalar(x, n.type.si);
        }
        if (op == "sigma" || op == "Rs" || op == "tanD") {
            auto x = op == "sigma" ? data.sigma : op == "Rs" ? data.surface_ohm : data.loss_tangent;
            require(x >= 0);
            return scalar(x, n.type.si);
        }
        Q q{n.type.si, true};
        for (std::size_t i = 0; i < data.fields.size(); ++i) {
            double w = 1;
            if (data.fields.size() > 1) {
                if (tet)
                    w = i ? p[i - 1] : 1 - p[0] - p[1] - p[2];
                else
                    for (int j = 0; j < 3; ++j)
                        w *= (i & (std::size_t{1} << j)) ? p[j] : 1 - p[j];
            }
            auto& f = data.fields[i];
            auto& v = op == "E" ? f.e : op == "H" ? f.h : f.j;
            for (int j = 0; j < 3; ++j)
                q.value[j] += w * v[j];
        }
        return q;
    }
};
struct Evaluator {
    const EmFieldRecord& r;
    const std::vector<Node>& nodes;
    unsigned budget = 16000000;
    P normal{};  // Only a surface integrand can read this value. Integrals cannot nest.
    const EmFieldCell& cell(std::size_t i) const {
        require(i < r.cells.size());
        return r.cells[i];
    }
    Q integrate(const Node& n) {
        require(n.domain < r.domains.size() && !r.domains[n.domain].empty());
        int dim = n.dimension();
        Q sum;
        bool first = true;
        for (auto& piece : r.domains[n.domain]) {
            Cell c(cell(piece.cell));
            auto& v = piece.vertices;
            require(v.size() == (dim == 3 ? 0u : unsigned(dim + 1)), "integral geometry mismatch");
            auto take = [&](P p, double weight) {
                auto q = eval(n.a, piece.cell, p);
                if (q.vector && dim != 3) {
                    auto a = q.value;
                    q.value = {a[0] * normal[0] + a[1] * normal[1] + a[2] * normal[2]};
                    q.vector = false;
                }
                if (first) {
                    sum.si = q.si;
                    sum.vector = q.vector;
                    first = false;
                }
                accumulate(sum, q, weight);
            };
            constexpr double g = 0.28867513459481287;
            if (dim == 3) {
                if (c.tet) {
                    constexpr double a = 0.5854101966249685, b = 0.1381966011250105;
                    for (P p : {P{b, b, b}, P{a, b, b}, P{b, a, b}, P{b, b, a}})
                        take(p, c.jac / 24);
                } else
                    for (double x : {.5 - g, .5 + g})
                        for (double y : {.5 - g, .5 + g})
                            for (double z : {.5 - g, .5 + g})
                                take({x, y, z}, c.jac / 8);
            } else {
                P base = c.displacement(v[0]), d = add(c.displacement(v[1]), base, -1);
                if (dim == 2) d = cross(d, add(c.displacement(v[2]), base, -1));
                double m = length(d);
                require(m > 0 && std::isfinite(m));
                normal = add({}, d, 1 / m);
                if (dim == 1)
                    for (double x : {.5 - g, .5 + g})
                        take(add(add({}, v[0], 1 - x), v[1], x), m / 2);
                else
                    for (int i = 0; i < 3; ++i)
                        take(add(add({}, add(add(v[0], v[1]), v[2]), 1. / 6), v[i], .5), m / 6);
            }
        }
        sum.si[1] += dim;
        return sum;
    }
    Q eval(int index, std::size_t ci, P p) {
        require(budget-- > 0, "evaluation budget exceeded");
        auto q = compute(nodes[index], ci, p);
        for (auto x : q.value)
            require(std::isfinite(x.real()) && std::isfinite(x.imag()));
        return q;
    }
    Q compute(const Node& n, std::size_t ci, P p) {
        auto op = n.op;
        if (op == "num") return scalar(n.literal);
        if (op == "omega") return scalar(2 * std::numbers::pi * r.hz, n.type.si);
        if (op == "normal") return {{}, true, {normal[0], normal[1], normal[2]}};
        if (n.a < 0) {
            require(op != "J" || r.has_j, "record has no current density");
            return Cell(cell(ci)).sample(n, p);
        }
        if (n.dimension()) return integrate(n);
        auto a = eval(n.a, ci, p);
        if (n.b < 0) {
            if (op == "mag")
                return scalar(std::hypot(std::abs(a.value[0]), std::abs(a.value[1]), std::abs(a.value[2])),
                              a.si);
            if (op == "phase") return scalar(std::arg(a.value[0]));
            for (auto& x : a.value)
                x = op == "neg" ? -x : op == "conj" ? std::conj(x) : op == "re" ? x.real() : x.imag();
            return a;
        }
        auto b = eval(n.b, ci, p);
        if (op == "+" || op == "-") {
            accumulate(a, b, op == "+" ? 1 : -1);
            return a;
        }
        Q out{n.type.si, n.type.vector};
        if (op == "dot" || op == "cross") {
            if (op == "cross") {
                out.value = cross(a.value, b.value);
            } else
                for (int i = 0; i < 3; ++i)
                    out.value[0] += a.value[i] * b.value[i];
        } else {
            if (op == "*" && b.vector) std::swap(a, b);
            require(op != "/" || b.value[0] != C{}, "division by zero");
            for (int i = 0; i < 3; ++i)
                out.value[i] = op == "*" ? a.value[i] * b.value[0] : a.value[i] / b.value[0];
        }
        return out;
    }
};
} // namespace
std::string em_recipe_json(const EmRecipe& r) {
    Parser check(r);
    std::string s = "{\"expression\":\"" + r.expression + "\",\"si\":[";
    for (int x : r.expected)
        s += std::to_string(x) + ",";
    s.back() = ']';
    return s + "}";
}
EmRecipe read_em_recipe(std::string_view s) {
    auto original = s;
    auto consume = [&](std::string_view x) {
        require(s.starts_with(x));
        s.remove_prefix(x.size());
    };
    consume("{\"expression\":\"");
    auto end = s.find('"');
    require(end <= 4096);
    EmRecipe r{std::string(s.substr(0, end))};
    s.remove_prefix(end);
    consume("\",\"si\":[");
    for (int i = 0; i < 4; ++i) {
        if (i) consume(",");
        r.expected[i] = number<int>(s);
    }
    require(em_recipe_json(r) == original);
    return r;
}
EmQuantity evaluate_em(const EmFieldRecord& r, const EmRecipe& recipe, std::size_t cell, EmPoint p) {
    require(r.hz > 0 && std::isfinite(r.hz));
    Parser parser(recipe);
    Evaluator evaluator{r, parser.nodes};
    if (!parser.has_integral) Cell(evaluator.cell(cell)).displacement(p);
    return evaluator.eval(int(parser.nodes.size()) - 1, cell, p);
}

field::Dataset field::from_em(const EmFieldRecord& r, Domains ids, Part part, std::span<const Probe> probes) {
    require(r.hz > 0 && std::isfinite(r.hz) && !r.cells.empty() && ids.size() == r.cells.size());
    require(part == Part::real || part == Part::imaginary);
    Dataset out;
    out.has_j = r.has_j;
    auto take = [&](std::size_t i, const Probe* probe) {
        require(i < r.cells.size());
        Cell cell(r.cells[i]); // Apply the same calibration and PML exclusions as the calculator.
        const auto& corners = cell.data.geometry_m;
        for (auto x : corners) out.include(x);
        const double a = cell.tet ? .25 : .5;
        const Vec local = probe ? probe->local : Vec{a, a, a};
        Sample s;
        s.domain = ids[i];
        s.weight = probe ? probe->weight : cell.jac / (cell.tet ? 6 : 1);
        s.position = add(corners[0], cell.displacement(local));
        // Preserve the exact face coordinate on nonuniform Cartesian grids.
        if (!cell.tet)
            for (int d = 0; d < 3; ++d)
                if (local[d] == 1) s.position[d] = corners[1][d];
        auto read = [&](std::string_view op) {
            auto value = cell.sample({op}, local).value;
            Vec v{};
            for (int d = 0; d < 3; ++d) {
                require(std::isfinite(value[d].real()) && std::isfinite(value[d].imag()));
                v[d] = part == Part::real ? value[d].real() : value[d].imag();
            }
            return v;
        };
        s.E = read("E");
        s.H = read("H");
        if (r.has_j) s.J = read("J");
        out.samples.push_back(s);
    };
    if (probes.empty()) {
        for (std::size_t i = 0; i < r.cells.size(); ++i) take(i, nullptr);
    } else {
        for (const auto& p : probes) take(p.cell, &p);
    }
    out.validate();
    return out;
}
} // namespace kr
