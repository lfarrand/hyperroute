// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/spatial_redundancy.hpp"

#include "hrproof_wide.hpp"
#include "kr/board_input.hpp"
#include "kr/copper_connected.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <stdexcept>

namespace kr::spatial {
namespace {

using hrproof::wide::radial;
using Normal = std::array<Nm, 3>;
constexpr Nm limit = 500'000'000;
constexpr std::size_t max_terms = 32'768;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::invalid_argument(reason);
}

template<class T>
std::string list(const T& items, auto emit) {
    std::string text = "[";
    for (const auto& item : items) {
        if (text.size() > 1) text += ',';
        text += emit(item);
    }
    return text + ']';
}

template<class... T>
std::string row(T... values) {
    return list(std::array<Nm, sizeof...(T)>{static_cast<Nm>(values)...},
                [](Nm n) { return std::to_string(n); });
}

struct Solid {
    int channel, net;
    bool box;
    Nm x, y, u, v, radius, top, bottom;
};

using Index = std::vector<std::size_t>;
struct Model {
    std::vector<Solid> copper;
    std::vector<Index> channels;
    std::vector<int> owner;
};

void validate(const Board& b, const std::vector<Layer>& stack, const Group& g, unsigned threads) {
    require_routing_input(b);
    require(threads >= 1 && threads <= 64, "Invalid thread count");
    require(!stack.empty() && stack.size() <= 64 && stack.size() == b.layers.size(), "Incomplete stack");
    Nm last = -1;
    for (auto [top, bottom] : stack) {
        require(last < top && top <= bottom && bottom <= limit, "Invalid copper depth");
        last = bottom;
    }
    require(g.channels.size() >= 2 && g.channels.size() <= 32 && g.max_hits < g.channels.size(),
            "Invalid channel count or hit limit");
    require(g.max_hits > 0, "A single strike can always hit one channel");
    const auto [type, radius, axis] = g.event;
    for (Nm v : axis) require(v >= -limit && v <= limit, "Invalid event axis");
    require(radius > 0 && radius <= limit &&
            ((type == Volume::Sphere && axis == Normal{}) ||
             (type == Volume::Cylinder && !axis[0] && !axis[1] && axis[2] > 0) ||
             (type == Volume::Cone && axis != Normal{})), "Invalid damage volume");
    require(b.pins_not_found.empty() && !b.connections_not_attempted, "Missing board pins");
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        for (int pad : b.nets[i].pads)
            require(pad >= 0 && static_cast<std::size_t>(pad) < b.pads.size() &&
                    b.pads[pad].net == static_cast<int>(i), "Inconsistent pad assignment");
}

Nm coord(double um) {
    require(std::isfinite(um) && std::abs(um) <= limit / 1000, "Coordinate out of range");
    return std::llround(um * 1000);
}

double um(Nm nm) {
    return static_cast<double>(nm) / 1000.0;
}

Solid enclose(int channel, int net, const Shape& s, Nm top, Nm bottom) {
    if (s.kind == Shape::Kind::Polygon) {
        require(s.pts.size() >= 3, "Incomplete polygon");
        Solid box{channel, net, true, limit, limit, -limit, -limit, 0, top, bottom};
        for (auto p : s.pts) {
            const Nm x = coord(p.x), y = coord(p.y);
            box.x = std::min(box.x, x - (um(x) > p.x));
            box.y = std::min(box.y, y - (um(y) > p.y));
            box.u = std::max(box.u, x + (um(x) < p.x));
            box.v = std::max(box.v, y + (um(y) < p.y));
        }
        return box;
    }
    require(s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Capsule, "Unknown copper shape");
    const Vec2 end = s.kind == Shape::Kind::Circle ? s.a : s.b;
    const Nm x = coord(s.a.x), y = coord(s.a.y), u = coord(end.x), v = coord(end.y);
    Nm r = coord(s.r);
    // An endpoint can move by half a nanometer on each axis.
    r += (um(r) < s.r);
    r += (um(x) != s.a.x || um(y) != s.a.y || um(u) != end.x || um(v) != end.y);
    require(s.r > 0 && r <= limit, "Invalid copper radius");
    return {channel, net, false, x, y, u, v, r, top, bottom};
}

Model extract(const Board& b, const RouteResult& route, const std::vector<Layer>& stack, const Group& g) {
    const int count = static_cast<int>(stack.size());
    require(route.nets.empty() || route.nets.size() == b.nets.size(), "Incomplete route table");
    Model model;
    model.owner.resize(b.nets.size(), -1);
    for (const auto& channel : g.channels) {
        require(!channel.empty() && channel.size() <= 64, "Invalid channel size");
        const int id = static_cast<int>(model.channels.size());
        model.channels.emplace_back();
        for (int net : channel) {
            require(net >= 0 && static_cast<std::size_t>(net) < b.nets.size() && model.owner[net] < 0,
                    "Invalid or duplicate channel net");
            model.owner[net] = id;
            const auto before = model.copper.size();
            auto add = [&](LayerSpan span, const Shape& shape) {
                require(span.valid(count), "Invalid layer or via span");
                require(model.copper.size() < 4096, "Too many copper shapes");
                model.channels.back().push_back(model.copper.size());
                model.copper.push_back(enclose(id, net, shape, stack[span.from].top, stack[span.to].bottom));
            };
            auto layer = [count](int z) {
                return z == -1 ? LayerSpan{0, count - 1} : LayerSpan{z, z};
            };
            auto pad = [&](const auto& p) {
                if (p.net != net) return;
                require(!p.copper.empty(), "Pad without copper");
                LayerSpan span{count, -1};
                for (const auto& part : p.copper) {
                    const auto z = layer(part.layer);
                    require(z.valid(count), "Invalid pad layer");
                    span.from = std::min(span.from, z.from);
                    span.to = std::max(span.to, z.to);
                }
                // Include the plating between the first and last pad faces.
                for (const auto& part : p.copper) add(span, part.shape);
            };
            for (const auto& p : b.pads) pad(p);
            for (const auto& p : b.pad_clearances) pad(p);
            for (const auto& area : b.planes)
                if (area.net == net) add(layer(area.layer), Shape::polygon(area.outline));
            for (const auto& ko : b.keepouts)
                if (ko.allowed_net == net && ko.kind == Keepout::Kind::All) add(layer(ko.layer), ko.shape);
            auto wire = [&](const auto& w) {
                require(!w.pts.empty(), "Empty track");
                for (std::size_t i = 0; i == 0 || i + 1 < w.pts.size(); ++i)
                    add({w.layer, w.layer}, Shape::capsule(w.pts[i], w.pts[std::min(i + 1, w.pts.size() - 1)],
                                                           w.width / 2));
            };
            auto via = [&](const FixedVia& v) {
                require(v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size(),
                        "Missing via padstack");
                // Retain the full drill span, including any backdrill stub.
                add(resolve_via_span(b, v), Shape::circle(v.pos, b.vias[v.padstack].diameter / 2));
            };
            for (const auto& w : b.fixed_wires) if (w.net == net) wire(w);
            for (const auto& v : b.fixed_vias) if (v.net == net) via(v);
            if (!route.nets.empty()) {
                const auto& r = route.nets[net];
                require(r.arcs.empty(), "Curved tracks need an outer envelope");
                for (const auto& w : r.wires) wire(w);
                for (const auto& v : r.vias) via({net, v.padstack, v.pos});
            }
            require(before < model.copper.size(), "Channel net without copper");
        }
    }
    return model;
}

// Visit each choice of one solid from each of k distinct channels.
void combinations(const Model& model, std::size_t k, int skip, auto visit) {
    Index tuple, eligible;
    for (std::size_t i = 0; i < model.channels.size(); ++i)
        if (static_cast<int>(i) != skip) eligible.push_back(i);
    std::size_t terms = 0;
    auto next = [&](auto& self, std::size_t first) -> void {
        if (tuple.size() == k) {
            terms += k;
            require(terms <= max_terms, "Too many separation terms");
            visit(tuple);
            return;
        }
        for (auto i = first; i + k - tuple.size() <= eligible.size(); ++i) {
            for (auto index : model.channels[eligible[i]]) {
                tuple.push_back(index);
                self(self, i + 1);
                tuple.pop_back();
            }
        }
    };
    next(next, 0);
}

Nm projection(const Solid& c, Normal n) {
    const auto [x, y, z] = n;
    const Nm depth = z * (z < 0 ? c.top : c.bottom);
    if (c.box) return depth + x * (x < 0 ? c.x : c.u) + y * (y < 0 ? c.y : c.v);
    return depth + std::max(x * c.x + y * c.y, x * c.u + y * c.v) + radial(c.radius, x*x + y*y);
}

// The event is reflected about its origin. A hit implies n.t <= h(C,n) + h(D,-n).
Nm reflected(const Event& e, Normal n) {
    const auto [x, y, z] = n;
    const auto [a, b, c] = e.axis;
    const Nm nn = x*x + y*y + z*z;
    if (e.volume == Volume::Sphere) return radial(e.radius, nn);
    if (e.volume == Volume::Cylinder) return radial(e.radius, x*x + y*y) + std::max<Nm>(0, -c*z);
    const Nm d = a*x + b*y + c*z;
    return std::max<Nm>(0, radial(e.radius, nn, d, a*a + b*b + c*c) - d);
}

// Floating point selects trial directions only. The integer check below decides each result.
using Vector = std::array<double, 3>;

double inner(Vector p, Vector q) {
    return p[0]*q[0] + p[1]*q[1] + p[2]*q[2];
}

void offset(Vector& p, Vector q, double scale) {
    for (int j = 0; j < 3; ++j) p[j] += q[j] * scale;
}

Vector disk(Vector n, Nm radius) {
    const double length = std::sqrt(inner(n, n));
    Vector p{};
    if (length > 0) offset(p, n, static_cast<double>(radius) / length);
    return p;
}

// Select a point that maximizes the projection of the set C - D.
Vector extreme(const Solid& c, const Event& e, Vector n) {
    const auto [x, y, z] = n;
    Vector p{};
    p[2] = static_cast<double>(z > 0 ? c.bottom : c.top);
    const bool end = x * static_cast<double>(c.u - c.x) + y * static_cast<double>(c.v - c.y) > 0;
    p[0] = static_cast<double>((c.box ? x > 0 : end) ? c.u : c.x);
    p[1] = static_cast<double>((c.box ? y > 0 : end) ? c.v : c.y);
    if (!c.box) offset(p, disk({x, y, 0}, c.radius), 1);
    if (e.volume == Volume::Sphere) {
        offset(p, disk(n, e.radius), 1);
    } else if (e.volume == Volume::Cylinder) {
        offset(p, disk({x, y, 0}, e.radius), 1);
        if (z < 0) p[2] -= static_cast<double>(e.axis[2]);
    } else {
        Vector axis{};
        for (int j = 0; j < 3; ++j) axis[j] = static_cast<double>(e.axis[j]);
        Vector transverse = n;
        offset(transverse, axis, -inner(n, axis) / inner(axis, axis));
        Vector base = disk(transverse, e.radius);
        offset(base, axis, -1);
        if (inner(base, n) > 0) offset(p, base, 1);
    }
    return p;
}

std::string separate(const Model& model, const Index& tuple, const Event& event) {
    const auto count = tuple.size();
    std::vector<Normal> normals(count);
    auto prove = [&]() -> std::string {
        Nm sum = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto n = normals[i];
            for (Nm v : n) if (std::abs(v) > 1'000'000) return {};
            sum += projection(model.copper[tuple[i]], n) + reflected(event, n);
        }
        if (sum >= 0) return {};
        std::size_t i = 0;
        return list(tuple, [&](std::size_t index) {
            const auto n = normals[i++];
            return row(index, n[0], n[1], n[2], projection(model.copper[index], n), reflected(event, n));
        });
    };
    // First try the largest gap on each coordinate axis.
    for (int j = 0; j < 3; ++j) {
        Normal n{}, reverse{};
        n[j] = 1;
        reverse[j] = -1;
        auto least = [&](Normal direction) {
            auto value = [&](auto i) { return projection(model.copper[i], direction); };
            return std::min_element(tuple.begin(), tuple.end(),
                                    [&](auto a, auto b) { return value(a) < value(b); }) - tuple.begin();
        };
        const auto a = least(n), b = least(reverse);
        if (a == b) continue;
        normals[a] = n;
        normals[b] = reverse;
        if (auto proof = prove(); !proof.empty()) return proof;
        normals[a] = normals[b] = {};
    }

    // Minimize the sum of squared distances from the trial points to their mean.
    // A step toward the extreme points gives a new trial in the product of the sets.
    std::vector<Vector> points(count), directions(count), steps(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& c = model.copper[tuple[i]];
        points[i] = {static_cast<double>(c.x + c.u) / 2, static_cast<double>(c.y + c.v) / 2,
                     static_cast<double>(c.top + c.bottom) / 2};
    }
    const double weight = 1.0 / static_cast<double>(count);
    for (int pass = 0; pass < 512; ++pass) {
        Vector mean{};
        for (auto p : points) offset(mean, p, weight);
        double largest = 0;
        for (std::size_t i = 0; i < count; ++i) {
            directions[i] = mean;
            offset(directions[i], points[i], -1);
            for (double x : directions[i]) largest = std::max(largest, std::abs(x));
        }
        if (largest < 1e-5) break;
        normals.back() = {};
        for (std::size_t i = 0; i + 1 < count; ++i) {
            for (int j = 0; j < 3; ++j) {
                normals[i][j] = std::llround(directions[i][j] * 999'000 / largest);
                normals.back()[j] -= normals[i][j];
            }
        }
        if (auto proof = prove(); !proof.empty()) return proof;
        Vector average{};
        double slope = 0, curvature = 0;
        for (std::size_t i = 0; i < count; ++i) {
            steps[i] = extreme(model.copper[tuple[i]], event, directions[i]);
            offset(steps[i], points[i], -1);
            offset(average, steps[i], weight);
            slope += inner(directions[i], steps[i]);
        }
        for (auto step : steps) {
            offset(step, average, -1);
            curvature += inner(step, step);
        }
        if (slope <= 0 || curvature == 0) break;
        for (std::size_t i = 0; i < count; ++i)
            offset(points[i], steps[i], std::min(1.0, slope / curvature));
    }
    throw std::invalid_argument("Cannot exclude a simultaneous hit on copper " +
                                list(tuple, [](auto index) { return std::to_string(index); }));
}

std::string compile(const Model& model, const Group& g, unsigned threads) {
    std::vector<Index> tuples;
    combinations(model, g.max_hits + 1, -1, [&](const Index& t) { tuples.push_back(t); });
    std::vector<std::string> proofs(tuples.size());
    const auto workers = std::min<std::size_t>(threads, tuples.size());
    auto run = [&](std::size_t start) {
        for (auto i = start; i < tuples.size(); i += workers)
            proofs[i] = separate(model, tuples[i], g.event);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, run, i));
    run(0);
    for (auto& job : jobs) job.get();

    std::string json = R"({"channels":)" + list(g.channels, [](const auto& nets) {
        return list(nets, [](int net) { return std::to_string(net); });
    });
    json += R"(,"copper":)" + list(model.copper, [](const Solid& c) {
        return row(c.channel, c.net, c.box, c.x, c.y, c.u, c.v, c.radius, c.top, c.bottom);
    });
    const auto [a, b, c] = g.event.axis;
    json += R"(,"event":)" + row(g.event.volume, g.event.radius, a, b, c);
    json += R"(,"max_hits":)" + std::to_string(g.max_hits) + R"(,"version":2,"witnesses":)";
    json += list(proofs, [](const auto& s) -> const auto& { return s; }) + '}';
    auto file = R"({"proof":)" + json + R"(,"sha256":")" + input_sha256(json) + "\"}";
    require(file.size() <= (1 << 20), "Certificate exceeds 1 MiB");
    return file;
}

// For each set of k other channels, exclude the region that a common event can reach.
// Use the full projected width of the volume. The proof checks the actual orientation.
void protect(Board& pass, const Model& model, const Group& g, int net, const std::vector<Layer>& stack) {
    const int skip = model.owner[net];
    if (skip < 0) return;
    const auto [volume, r, axis] = g.event;
    auto width = [&](int j) -> Nm {
        if (volume == Volume::Cylinder) return j == 2 ? axis[2] : 2*r;
        return 2*r + std::abs(axis[j]);
    };
    combinations(model, g.max_hits, skip, [&](const Index& tuple) {
        Nm left = -limit, right = limit, low = -limit, high = limit, top = 0, bottom = limit;
        for (auto index : tuple) {
            const auto& c = model.copper[index];
            left = std::max(left, std::min(c.x, c.u) - c.radius - width(0));
            right = std::min(right, std::max(c.x, c.u) + c.radius + width(0));
            low = std::max(low, std::min(c.y, c.v) - c.radius - width(1));
            high = std::min(high, std::max(c.y, c.v) + c.radius + width(1));
            top = std::max(top, c.top - width(2));
            bottom = std::min(bottom, c.bottom + width(2));
        }
        if (left > right || low > high || top > bottom) return;
        Keepout ko;
        ko.source = Keepout::Source::RuleArea;
        ko.shape = Shape::rect(um(left - 1), um(low - 1),
                               um(right + 1), um(high + 1));
        // A barrel can cross the interval even when both land layers are outside it.
        ko.kind = Keepout::Kind::Via;
        pass.keepouts.push_back(ko);
        ko.kind = Keepout::Kind::Wire;
        for (std::size_t i = 0; i < stack.size(); ++i) {
            if (stack[i].top > bottom || stack[i].bottom < top) continue;
            ko.layer = static_cast<int>(i);
            pass.keepouts.push_back(ko);
        }
    });
}

} // namespace

std::string certify(const Board& board, const RouteResult& route, const std::vector<Layer>& stack,
                    const Group& group, unsigned threads) {
    validate(board, stack, group, threads);
    return compile(extract(board, route, stack, group), group, threads);
}

Result route(const Board& board, const std::vector<Layer>& stack, const std::vector<Group>& groups,
             unsigned threads) {
    RouterOptions opt;
    opt.threads = static_cast<int>(threads);
    if (groups.empty()) return {route_board(board, opt), {}};
    for (const auto& g : groups) certify(board, {}, stack, g, threads);

    Result result;
    auto& out = result.route;
    out.nets.resize(board.nets.size());
    Board pass = board;
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        const auto& net = board.nets[i];
        if (net.pads.size() < 2) continue;
        const int id = static_cast<int>(i);
        pass.keepouts.resize(board.keepouts.size());
        for (const auto& g : groups) protect(pass, extract(pass, {}, stack, g), g, id, stack);
        opt.only_nets = {net.name};
        auto routed = route_board(pass, opt);
        auto& r = out.nets[i];
        r = std::move(routed.nets.at(i));
        require(r.complete() && !r.connections_off_board && r.arcs.empty() &&
                copper_connected(board, out, id, true), "No complete separated route for " + net.name);
        out.connections += r.connections;
        out.connections_routed += r.connections_routed;
        out.connections_existing += r.connections_existing;
        ++out.nets_to_route;
        ++out.nets_complete;
        for (const auto& w : r.wires) pass.fixed_wires.push_back({id, w.layer, w.width, w.pts, true});
        for (const auto& v : r.vias) pass.fixed_vias.push_back({id, v.padstack, v.pos});
    }
    opt.only_nets.clear();
    require(verify_routes(board, out, opt).empty(), "Final route clearance check failed");
    for (const auto& g : groups) result.proofs.push_back(certify(board, out, stack, g, threads));
    return result;
}

} // namespace kr::spatial
