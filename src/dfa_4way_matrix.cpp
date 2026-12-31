// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dfa_4way_matrix.hpp"
#include "strict_json.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace kr::dfa {
namespace {
constexpr std::string_view header =
    "class_a,tier_a,class_b,tier_b,side_side_um,side_end_um,end_end_um,pin_body_um\n";

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid assembly matrix or package geometry");
}

std::string quoted_name(const std::string& name, char escape) {
    std::string out = "\"";
    for (char c : name) {
        if (c == '"' || (escape == '\\' && c == '\\')) out += escape;
        out += c;
    }
    return out + '"';
}

template <class Rows> std::string encode(const Rows& rows, bool json) {
    std::string out = json ? "[" : std::string(header);
    for (const auto& [key, limits] : rows) {
        if (json) out += out.size() == 1 ? "[" : ",[";
        for (auto p : {&key.first, &key.second}) {
            out += quoted_name(p->name, json ? '\\' : '"') + "," + std::to_string(int(p->tier)) + ",";
        }
        for (auto n : limits) {
            out += std::to_string(n);
            out += ',';
        }
        out.back() = json ? ']' : '\n';
    }
    if (json) out += ']';
    return out;
}

using Corners = std::array<Vec2, 4>;
Corners corners(const Package& p) {
    require(!p.id.empty() && std::isfinite(p.rotation_deg) && std::isfinite(p.center.x) &&
            std::isfinite(p.center.y) && p.size.x > 0 && p.size.y > 0 && std::isfinite(p.size.x + p.size.y));
    const auto h = p.size * 0.5;
    Corners v{{{-h.x, -h.y}, {h.x, -h.y}, h, {-h.x, h.y}}};
    for (auto& x : v) x = p.center + rotate(x, p.rotation_deg);
    return v;
}

Vec2 project(Vec2 p, Vec2 a, Vec2 b) {
    Vec2 d = b - a;
    return a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.);
}

Contact classify(const Package& a, const Package& b, int i, int j) {
    if (a.pins[i] != b.pins[j]) return Contact::PinToBody;
    return static_cast<Contact>((i % 2) + (j % 2));
}

Approach approach(const FourWayMatrix& matrix, const Package& a, const Package& b, double amber) {
    const auto& limits = matrix.get({a.type, height_tier(a.height_um)}, {b.type, height_tier(b.height_um)});
    auto x = corners(a), y = corners(b);
    Approach hit{};
    hit.first = a.id;
    hit.second = b.id;
    hit.gap_um = std::numeric_limits<double>::infinity();
    double alignment = -1;
    // Endpoint projections cover disjoint segments. Intersecting edges need
    // the crossing itself, and a wholly nested body has zero clearance too.
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            Vec2 p = x[i], q = x[(i + 1) % 4], r = y[j], s = y[(j + 1) % 4];
            Vec2 u = q - p, v = s - r;
            // Opposite winding selects the two facing sides. Parallel
            // continuations at a shared corner point the same way.
            double parallel = -dot(u, v) / (norm(u) * norm(v));
            const auto kind = classify(a, b, i, j);
            const double limit = limits[int(kind)];
            auto consider = [&](Vec2 one, Vec2 two) {
                double d = norm(one - two);
                if (d > hit.gap_um + kZeroGap) return;
                if (std::abs(d - hit.gap_um) <= kZeroGap) {
                    if (parallel < alignment - 1e-10) return;
                    if (std::abs(parallel - alignment) <= 1e-10 && limit <= hit.minimum_um) return;
                }
                hit.gap_um = d;
                hit.minimum_um = limit;
                hit.contact = kind;
                hit.edge_a = i;
                hit.edge_b = j;
                hit.a = one;
                hit.b = two;
                alignment = parallel;
            };
            consider(p, project(p, r, s));
            consider(q, project(q, r, s));
            consider(project(r, p, q), r);
            consider(project(s, p, q), s);
            if (cross(u, v) != 0 && segments_intersect(p, q, r, s)) {
                auto t = p + u * (cross(r - p, v) / cross(u, v));
                consider(t, t);
            }
        }
    auto inside = [](Vec2 p, const Package& body) {
        auto local = rotate(p - body.center, -body.rotation_deg);
        return std::abs(local.x) <= body.size.x / 2 && std::abs(local.y) <= body.size.y / 2;
    };
    if (inside(x[0], b) || inside(y[0], a)) hit.gap_um = 0;
    hit.signal = hit.gap_um + kZeroGap < hit.minimum_um ? Signal::Red
                 : hit.gap_um < hit.minimum_um + amber  ? Signal::Amber
                                                        : Signal::Clear;
    auto ring = [&](double radius) { return Shape::capsule(y[hit.edge_b], y[(hit.edge_b + 1) % 4], radius); };
    hit.outline_a = x;
    hit.outline_b = y;
    hit.limit_ring = ring(hit.minimum_um);
    hit.warning_ring = ring(hit.minimum_um + amber);
    return hit;
}

void check_pair(std::vector<Approach>& out, const FourWayMatrix& m, const Package& a, const Package& b,
                double amber) {
    if (a.face != b.face) return;
    require(a.id != b.id && amber >= 0 && std::isfinite(amber));
    out.push_back(a.id < b.id ? approach(m, a, b, amber) : approach(m, b, a, amber));
}

void order(std::vector<Approach>& out) {
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return std::tie(a.first, a.second) < std::tie(b.first, b.second);
    });
}
} // namespace

std::array<Shape, 4> Approach::halo(bool first_body, bool warning) const {
    const auto& v = first_body ? outline_a : outline_b;
    std::array<Shape, 4> out;
    for (size_t i = 0; i < v.size(); ++i)
        out[i] = Shape::capsule(v[i], v[(i + 1) % 4], warning ? warning_ring.r : limit_ring.r);
    return out;
}

Tier height_tier(double h) {
    require(h >= 0 && std::isfinite(h));
    return h <= 1000 ? Tier::Low : h <= 4000 ? Tier::Standard : Tier::Tall;
}

void FourWayMatrix::set(PackageClass a, PackageClass b, Limits limits) {
    for (auto p : {&a, &b}) {
        require(!p->name.empty() && p->tier >= Tier::Low && p->tier <= Tier::Tall);
        for (unsigned char c : p->name) require(c >= 32);
    }
    for (int n : limits) require(n >= 0);
    if (b < a) std::swap(a, b);
    rows_[{a, b}] = limits;
}

const FourWayMatrix::Limits& FourWayMatrix::get(PackageClass a, PackageClass b) const {
    if (b < a) std::swap(a, b);
    return rows_.at({a, b});
}
std::string FourWayMatrix::csv() const { return encode(rows_, false); }
std::string FourWayMatrix::json() const { return encode(rows_, true); }

FourWayMatrix FourWayMatrix::from_json(std::string_view text) {
    using Value = kr::detail::JsonValue;
    Value root;
    std::string error;
    require(kr::detail::StrictJsonParser(text).parse(root, error) && root.kind == Value::Kind::Array);
    FourWayMatrix m;
    for (auto& row : root.arr_val) {
        auto& v = row.arr_val;
        require(v.size() == 8);
        auto number = [&](int i) {
            require(v[i].is_int && v[i].int_val >= 0 && v[i].int_val <= std::numeric_limits<int>::max());
            return int(v[i].int_val);
        };
        m.set({v[0].str_val, Tier(number(1))}, {v[2].str_val, Tier(number(3))},
              {number(4), number(5), number(6), number(7)});
    }
    require(m.rows_.size() == root.arr_val.size());
    return m;
}

FourWayMatrix FourWayMatrix::from_csv(std::string_view text) {
    require(text.starts_with(header));
    text.remove_prefix(header.size());
    FourWayMatrix m;
    while (!text.empty()) {
        auto field = [&](char end) {
            std::string s;
            if (text.starts_with('"')) {
                text.remove_prefix(1);
                while (true) {
                    auto i = text.find('"');
                    require(i != text.npos);
                    s += text.substr(0, i);
                    text.remove_prefix(i + 1);
                    if (!text.starts_with('"')) break;
                    s += '"';
                    text.remove_prefix(1);
                }
            } else {
                auto i = text.find_first_of(",\n");
                require(i != text.npos);
                s = text.substr(0, i);
                text.remove_prefix(i);
            }
            require(text.starts_with(end));
            text.remove_prefix(1);
            return s;
        };
        auto number = [&](char end) {
            auto s = field(end);
            int n = 0;
            auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
            require(ec == std::errc{} && p == s.data() + s.size());
            return n;
        };
        auto before = m.rows_.size();
        auto key = [&]() { return PackageClass{field(','), Tier(number(','))}; };
        auto a = key(), b = key();
        m.set(a, b, {number(','), number(','), number(','), number('\n')});
        require(m.rows_.size() > before);
    }
    return m;
}

std::vector<Approach> batch_dfa(const FourWayMatrix& m, const std::vector<Package>& scene, double amber) {
    std::vector<Approach> out;
    for (size_t i = 0; i < scene.size(); ++i)
        for (size_t j = i + 1; j < scene.size(); ++j) check_pair(out, m, scene[i], scene[j], amber);
    order(out);
    return out;
}

std::vector<Approach> drag_halos(const FourWayMatrix& m, const Package& moving,
                                 const std::vector<Package>& scene, double amber) {
    std::vector<Approach> out;
    for (const auto& p : scene)
        if (p.id != moving.id) check_pair(out, m, moving, p, amber);
    order(out);
    return out;
}
} // namespace kr::dfa
