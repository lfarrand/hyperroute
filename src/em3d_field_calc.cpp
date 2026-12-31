// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_field_calc.hpp"
#include "kr/portable_from_chars.hpp"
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
void require(bool ok) {
    if (!ok) throw std::invalid_argument("em.calc: invalid expression, units or field domain");
}
template <class T> T number(std::string_view& s) {
    T x{};
    auto [end, ec] = kr::from_chars_portable(s.data(), s.data() + s.size(), x);
    require(ec == std::errc{});
    s.remove_prefix(end - s.data());
    return x;
}
struct Node {
    std::string_view op;
    int a = -1, b = -1;
    double literal = 0;
    std::size_t domain = 0;
};
struct Parser {
    std::string_view in;
    std::vector<Node> nodes;
    bool eat(std::string_view token) {
        while (in.starts_with(' '))
            in.remove_prefix(1);
        if (!in.starts_with(token)) return false;
        in.remove_prefix(token.size());
        return true;
    }
    int append(Node n) {
        require(nodes.size() < 256);
        nodes.push_back(n);
        return int(nodes.size()) - 1;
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
            if (one_of({"E", "H", "J", "eps", "mu", "sigma", "Rs", "tanD", "omega"}))
                left = append({id});
            else {
                require(eat("("));
                Node n{id};
                if (one_of({"IntegrateLine", "IntegrateSurface", "IntegrateVolume"})) {
                    eat("");
                    n.domain = number<std::size_t>(in);
                    require(eat(","));
                } else
                    require(one_of({"conj", "re", "im", "mag", "phase", "dot", "cross"}));
                n.a = expr(depth + 1);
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
    Q sample(std::string_view op, P p) const {
        displacement(p);
        if (op == "eps" || op == "mu") {
            bool e = op == "eps";
            double x = e ? data.epsilon : data.mu;
            require(x > 0);
            return scalar(x, e ? EmDimensions{-1, -3, 4, 2} : EmDimensions{1, 1, -2, -2});
        }
        if (op == "sigma" || op == "Rs" || op == "tanD") {
            auto x = op == "sigma" ? data.sigma : op == "Rs" ? data.surface_ohm : data.loss_tangent;
            require(x >= 0);
            return scalar(x, op == "sigma" ? EmDimensions{-1, -3, 3, 2}
                             : op == "Rs"  ? EmDimensions{1, 2, -3, -2}
                                           : EmDimensions{});
        }
        Q q{op == "E" ? EmDimensions{1, 1, -3, -1} : EmDimensions{0, op == "H" ? -1 : -2, 0, 1}, true};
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
    const EmFieldCell& cell(std::size_t i) const {
        require(i < r.cells.size());
        return r.cells[i];
    }
    Q integrate(const Node& n) {
        require(n.domain < r.domains.size() && !r.domains[n.domain].empty());
        int dim = n.op == "IntegrateLine" ? 1 : n.op == "IntegrateSurface" ? 2 : 3;
        Q sum;
        bool first = true;
        for (auto& piece : r.domains[n.domain]) {
            Cell c(cell(piece.cell));
            auto& v = piece.vertices;
            require(v.size() == (dim == 3 ? 0u : unsigned(dim + 1)));
            P normal{};
            auto take = [&](P p, double weight) {
                auto q = eval(n.a, piece.cell, p, true);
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
    Q eval(int index, std::size_t ci, P p, bool inside = false) {
        require(budget-- > 0);
        auto q = compute(nodes[index], ci, p, inside);
        for (auto x : q.value)
            require(std::isfinite(x.real()) && std::isfinite(x.imag()));
        return q;
    }
    Q compute(const Node& n, std::size_t ci, P p, bool inside) {
        auto op = n.op;
        if (op == "num") return scalar(n.literal);
        if (op == "omega") return scalar(2 * std::numbers::pi * r.hz, {0, 0, -1, 0});
        if (n.a < 0) return Cell(cell(ci)).sample(op, p);
        if (op.starts_with("Integrate")) {
            require(!inside);
            return integrate(n);
        }
        auto a = eval(n.a, ci, p, inside);
        if (n.b < 0) {
            if (op == "mag")
                return scalar(std::hypot(std::abs(a.value[0]), std::abs(a.value[1]), std::abs(a.value[2])),
                              a.si);
            if (op == "phase") {
                require(!a.vector);
                return scalar(std::arg(a.value[0]));
            }
            for (auto& x : a.value)
                x = op == "neg" ? -x : op == "conj" ? std::conj(x) : op == "re" ? x.real() : x.imag();
            return a;
        }
        auto b = eval(n.b, ci, p, inside);
        if (op == "+" || op == "-") {
            accumulate(a, b, op == "+" ? 1 : -1);
            return a;
        }
        Q out;
        for (int i = 0; i < 4; ++i)
            out.si[i] = a.si[i] + (op == "/" ? -1 : 1) * b.si[i];
        if (op == "dot" || op == "cross") {
            require(a.vector && b.vector);
            if (op == "cross") {
                out.vector = true;
                out.value = cross(a.value, b.value);
            } else
                for (int i = 0; i < 3; ++i)
                    out.value[0] += a.value[i] * b.value[i];
        } else {
            if (op == "*" && b.vector) std::swap(a, b);
            require(!b.vector && (op != "/" || b.value[0] != C{}));
            out.vector = a.vector;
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
    auto q = Evaluator{r, parser.nodes}.eval(int(parser.nodes.size()) - 1, cell, p);
    if (q.si != recipe.expected)
        throw std::invalid_argument("em.calc: assignment has incompatible SI dimensions");
    return q;
}
} // namespace kr
