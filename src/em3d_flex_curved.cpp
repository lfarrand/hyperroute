// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_flex_curved.hpp"
#include <iomanip>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr::curved {
namespace {
constexpr double pi = std::numbers::pi;
void require(bool ok, const char *why) {
    if (!ok)
        throw std::invalid_argument(why);
}
Vec2 unit(Vec2 v) {
    auto r = norm(v);
    require(std::isfinite(r) && r > 0, "invalid hinge axis");
    return v * (1 / r);
}
struct Arc {
    double start, end, radius, neutral, angle;
};
struct Path {
    Vec2 axis, across;
    std::vector<Arc> arcs;
    std::set<double> cuts;
    double rotation(double x) const {
        double angle = 0;
        for (auto &a : arcs)
            angle += std::clamp((x - a.start) / (a.end - a.start), 0., 1.) * a.angle;
        return angle;
    }
    // Compose from child to parent so each bend is specified in flat coordinates.
    Vec2 map(double s, double z) const {
        double x = s;
        for (auto it = arcs.rbegin(); it != arcs.rend(); ++it) {
            auto &a = *it;
            if (s <= a.start)
                continue;
            double used = std::min(s, a.end) - a.start;
            double theta = s >= a.end ? a.angle : std::copysign(used / a.radius, a.angle);
            double tail = x - a.start - used;
            double r = std::copysign(a.radius, a.angle) + z - a.neutral;
            x = a.start + tail * std::cos(theta) + r * std::sin(theta);
            z += r * (std::cos(theta) - 1) - tail * std::sin(theta);
        }
        return {x, z};
    }
};
using Hull = std::vector<Vec2>;
bool separated(const Hull &a, const Hull &b) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        Vec2 e = a[(i + 1) % a.size()] - a[i];
        auto extent = [&](const Hull &h) {
            double lo = 1e300, hi = -lo;
            for (auto q : h) {
                auto d = cross(e, q - a[i]);
                lo = std::min(lo, d);
                hi = std::max(hi, d);
            }
            return std::pair{lo, hi};
        };
        auto [u, v] = extent(a);
        auto [x, y] = extent(b);
        if (v < x || y < u)
            return true;
    }
    return false;
}
Path path(const Cutout &c) {
    for (auto v : {c.length, c.width, c.thickness})
        require(v > 0 && v <= 100000000000LL, "invalid flex dimensions");
    require(std::isfinite(c.origin_nm.x) && std::isfinite(c.origin_nm.y) && c.remove_voids_up_to_nm >= 0,
            "invalid flex origin or threshold");
    require(c.air_below_nm >= 0 && c.air_below_nm <= 100000000000LL, "invalid air depth");
    Vec2 axis = unit(c.axis);
    Path p{axis, {axis.y, -axis.x}, {}, {0., double(c.length)}};
    for (auto &b : c.bends) {
        require(std::abs(b.angle_deg) <= 180 && b.radius_nm > 0 && std::isfinite(b.radius_nm) &&
                    b.neutral_axis_ratio >= 0 && b.neutral_axis_ratio <= 1 &&
                    norm(unit(b.direction) - axis) < 1e-12,
                "invalid or nonparallel bend");
        if (b.angle_deg == 0)
            continue;
        double angle = b.angle_deg * pi / 180, neutral = c.thickness * b.neutral_axis_ratio;
        double x = dot(b.bend_line - c.origin_nm, p.across), end = x + b.radius_nm * std::abs(angle);
        require(x >= 0 && end > x && end <= c.length && (p.arcs.empty() || p.arcs.back().end <= x),
                "overlapping or out-of-bounds bend");
        require(b.radius_nm > (angle > 0 ? neutral + c.air_below_nm : c.thickness - neutral),
                "self-intersecting inner radius");
        p.arcs.push_back({x, end, b.radius_nm, neutral, angle});
        int n = int(std::ceil(std::abs(b.angle_deg) / 10));
        for (int i = 0; i < n; ++i)
            p.cuts.insert(x + (end - x) * i / n);
        p.cuts.insert(end);
    }
    // The outer tangent intersection and inner chord enclose each entire
    // sector. A separating axis proves clearance even between mesh samples.
    std::vector<Hull> hulls;
    for (auto i = p.cuts.begin(); std::next(i) != p.cuts.end(); ++i) {
        double x = *i, y = *std::next(i), a = p.rotation(x), b = p.rotation(y);
        Hull h;
        for (double z : {-double(c.air_below_nm), double(c.thickness)}) {
            Vec2 u = p.map(x, z), v = p.map(y, z);
            if (z > 0)
                std::swap(u, v);
            h.push_back(u);
            if ((z > 0 && b > a) || (z <= 0 && a > b)) {
                double t = z > 0 ? b : a;
                Vec2 direction{std::cos(t), -std::sin(t)};
                h.push_back(u + direction * (dot(v - u, direction) / (1 + std::cos(b - a))));
            }
            h.push_back(v);
        }
        for (std::size_t j = 0; j + 1 < hulls.size(); ++j)
            require(separated(h, hulls[j]) || separated(hulls[j], h),
                    "fold arms intersect or lack certified clearance");
        hulls.push_back(h);
    }
    return p;
}
bool inside(const Box3 &b, const std::array<double, 3> &q) {
    for (int k = 0; k < 3; ++k)
        if (q[k] < b.low[k] || q[k] >= b.high[k])
            return false;
    return true;
}
} // namespace
Bend from_fold(const FoldBend &b, Nm thickness) {
    require(thickness > 0 && b.fold_fraction >= 0 && b.fold_fraction <= 1,
            "invalid fold fraction or thickness");
    return {b.line_origin * 1e6, b.line_dir, b.bend_radius_mm * 1e6, b.bend_angle_deg * b.fold_fraction,
            .5 + b.neutral_axis_offset_mm * 1e6 / thickness};
}

Mesh mesh(const Cutout &c) {
    auto p = path(c);
    Mesh result;
    for (auto &a : p.arcs) {
        result.neutral_arcs_nm.push_back(a.radius * std::abs(a.angle));
        double inner = a.radius - (a.angle > 0 ? a.neutral : c.thickness - a.neutral);
        if (inner < 0.2 * c.thickness)
            result.diagnostics.emplace_back("severe inner-radius compression at bend " +
                                            std::to_string(result.neutral_arcs_nm.size()));
    }
    auto map = [&](double x, double y, double z) {
        auto q = p.map(x, z);
        auto xy = c.origin_nm + p.across * q.x + p.axis * y;
        return MechPoint{xy.x, xy.y, q.y};
    };
    double theta = p.rotation(static_cast<double>(c.length));
    result.exit_origin_nm = map(static_cast<double>(c.length), c.width * .5, c.thickness * .5);
    result.exit_tangent = {p.across.x * std::cos(theta), p.across.y * std::cos(theta), -std::sin(theta)};
    result.exit_normal = {p.across.x * std::sin(theta), p.across.y * std::sin(theta), std::cos(theta)};
    std::array<std::set<double>, 3> cuts{p.cuts, {}, {}};
    auto add = [&](Box3 b, Box3 bounds, bool opening) {
        Nm size = 0;
        for (int k = 0; k < 3; ++k) {
            require(b.low[k] >= bounds.low[k] && b.low[k] < b.high[k] && b.high[k] <= bounds.high[k],
                    "invalid ply or void bounds");
            size = std::max(size, b.high[k] - b.low[k]);
        }
        if (opening && size <= c.remove_voids_up_to_nm) {
            result.diagnostics.push_back("defeatured void at nm " + std::to_string(b.low[0]) + "," +
                                         std::to_string(b.low[1]) + "," + std::to_string(b.low[2]) +
                                         " extent " + std::to_string(size) + " threshold " +
                                         std::to_string(c.remove_voids_up_to_nm));
            return false;
        }
        for (int k = 0; k < 3; ++k) {
            cuts[k].insert(static_cast<double>(b.low[k]));
            cuts[k].insert(static_cast<double>(b.high[k]));
        }
        return true;
    };
    auto plies = c.plies;
    for (auto &ply : plies) {
        require(ply.material > 0 && ply.net >= 0, "invalid ply attributes");
        add(ply.box, {{0, 0, 0}, {c.length, c.width, c.thickness}}, false);
        std::erase_if(ply.voids, [&](auto b) { return !add(b, ply.box, true); });
    }
    require(!plies.empty(), "empty stackup");
    const Ply air{{}, 1, 0, {}};
    if (c.air_below_nm) {
        cuts[1].insert({0., .5 * c.width, double(c.width)});
        cuts[2].insert({-double(c.air_below_nm), 0., double(c.thickness)});
    }
    using Point = std::array<double, 3>;
    std::map<Point, int> ids;
    for (auto i = cuts[0].begin(); std::next(i) != cuts[0].end(); ++i)
        for (auto j = cuts[1].begin(); std::next(j) != cuts[1].end(); ++j)
            for (auto k = cuts[2].begin(); std::next(k) != cuts[2].end(); ++k) {
                Point lo{*i, *j, *k}, hi{*std::next(i), *std::next(j), *std::next(k)}, center{};
                for (int d = 0; d < 3; ++d)
                    center[d] = (lo[d] + hi[d]) / 2;
                const Ply *owner = nullptr;
                for (auto &ply : plies)
                    if (inside(ply.box, center) && std::none_of(ply.voids.begin(), ply.voids.end(),
                                                                [&](auto &b) { return inside(b, center); })) {
                        require(!owner, "overlapping flex solids");
                        owner = &ply;
                    }
                if (!owner && c.air_below_nm)
                    owner = &air;
                if (!owner)
                    continue;
                Hex e{{}, owner->material, owner->net};
                int n = 0;
                for (double z : {lo[2], center[2], hi[2]})
                    for (double y : {lo[1], center[1], hi[1]})
                        for (double x : {lo[0], center[0], hi[0]}) {
                            auto [it, fresh] = ids.emplace(Point{x, y, z}, int(ids.size()));
                            if (fresh) {
                                result.nodes_nm.push_back(map(x, y, z));
                                if (c.air_below_nm)
                                    result.reference_nm.push_back({x, y, z});
                            }
                            e.nodes[n++] = it->second;
                        }
                result.elements.push_back(e);
            }
    require(!result.elements.empty(), "all flex solids removed");
    return result;
}
Estimate estimate(const Cutout &c, Nm w, double er) {
    auto p = path(c);
    require(er >= 1 && std::isfinite(er) && w > 0 && w <= c.width, "invalid plate geometry");
    constexpr double eps0 = 8.8541878128e-12;
    double flat = 376.730313668 * c.thickness / (w * std::sqrt(er));
    double effective = static_cast<double>(c.length), mutual = 0;
    for (std::size_t i = 0; i < p.arcs.size(); ++i) {
        auto &a = p.arcs[i];
        double inner = a.radius - (a.angle > 0 ? a.neutral : c.thickness - a.neutral);
        // Z = eta*r_neutral*ln(r_outer/r_inner)/width for an annular line.
        effective += (a.end - a.start) * (a.radius * std::log1p(c.thickness / inner) / c.thickness - 1);
        if (std::abs(a.angle) == pi) {
            double before = a.start - (i ? p.arcs[i - 1].end : 0.);
            double after = (i + 1 < p.arcs.size() ? p.arcs[i + 1].start : double(c.length)) - a.end;
            mutual += eps0 * w * 1e-9 * std::min(before, after) / (2 * inner);
        }
    }
    double self = eps0 * er * w * 1e-9 * c.length / c.thickness;
    return {flat, flat * effective / c.length, mutual, mutual / (self + mutual)};
}
std::string Mesh::json() const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17)
        << "{\"schema\":\"kr.em3d.curved\",\"schema_version\":1,\"units\":\"nm\",\"nodes\":[";
    auto point = [&](MechPoint v) { out << '[' << v.x << ',' << v.y << ',' << v.z << ']'; };
    for (std::size_t i = 0; i < nodes_nm.size(); ++i) {
        if (i)
            out << ',';
        point(nodes_nm[i]);
    }
    out << "],\"hex27\":[";
    for (std::size_t i = 0; i < elements.size(); ++i) {
        auto &e = elements[i];
        out << (i ? ",[" : "[");
        for (int n : e.nodes)
            out << n << ',';
        out << e.material << ',' << e.net << ']';
    }
    out << "],\"exit_origin\":";
    point(exit_origin_nm);
    out << ",\"exit_tangent\":";
    point(exit_tangent);
    out << ",\"exit_normal\":";
    point(exit_normal);
    out << ",\"diagnostics\":[";
    for (std::size_t i = 0; i < diagnostics.size(); ++i)
        out << (i ? "," : "") << std::quoted(diagnostics[i]);
    out << "]}";
    return out.str();
}
} // namespace kr::curved
