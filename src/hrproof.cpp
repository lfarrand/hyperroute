// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hrproof.hpp"
#include "kr/input_sha256.hpp"
#include "hrproof_wide.hpp"

#include <algorithm>
#include <array>
#include <future>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::hrproof {
namespace {

constexpr Nm limit = 500'000'000;
using Point = std::array<Nm, 3>;
using Matrix = std::vector<std::vector<Nm>>;

void require(bool ok, const std::string& reason) {
    if (!ok) throw std::invalid_argument(reason);
}

void identifier(std::set<std::string>& names, const std::string& name) {
    require(!name.empty() && name.size() <= 64 &&
            name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+.-") ==
                std::string::npos && names.insert(name).second, "Invalid or duplicate identifier");
}

Rect grow(Rect r, Nm d) {
    return {r.x0 - d, r.y0 - d, r.x1 + d, r.y1 + d};
}

bool apart(Rect a, Rect b) {
    return a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0;
}

Nm gap(Rect a, Rect b) {
    return std::max({Nm{0}, a.x0 - b.x1, b.x0 - a.x1, a.y0 - b.y1, b.y0 - a.y1});
}

Layout expanded(const Layout& in) {
    require(in.nets.size() >= 2 && in.nets.size() <= 32 && in.slots.size() <= 16 &&
            in.copper.size() <= 64 && in.components.size() <= 32 &&
            !in.barriers.empty() && in.barriers.size() <= 32, "Invalid layout size");
    const auto [etch, reg, mask, mill] = in.tolerance;
    for (Nm n : {in.width, in.height, in.thickness, in.min_slot_width})
        require(n > 0 && n <= limit, "Invalid board or slot limit");
    for (Nm n : {etch, reg, mask, mill})
        require(n >= 0 && n <= limit, "Invalid fabrication tolerance");
    std::set<std::string> names;
    for (const auto& name : in.nets) identifier(names, name);
    names.clear();
    const auto link = [&](std::size_t a, std::size_t b) {
        require(a < in.nets.size() && b < in.nets.size() && a != b, "Invalid terminal pair");
    };
    for (const auto& part : in.components) {
        identifier(names, part.reference);
        link(part.a, part.b);
    }
    for (const auto& rule : in.barriers) {
        link(rule.a, rule.b);
        require(rule.clearance > 0 && rule.clearance <= limit &&
                rule.creepage > 0 && rule.creepage <= limit, "Invalid barrier limit");
    }
    const auto inside = [&](Rect r, Nm margin) {
        require(r.x0 > margin && r.y0 > margin && r.x0 < r.x1 && r.y0 < r.y1 &&
                r.x1 < in.width - margin && r.y1 < in.height - margin, "Invalid rectangle or edge gap");
    };
    Layout out = in;
    std::vector<Rect> holes;
    for (Rect slot : in.slots) {
        inside(slot, mill);
        const Rect core = grow(slot, -mill);
        require(std::min(core.x1 - core.x0, core.y1 - core.y0) >= in.min_slot_width,
                "Slot too narrow after milling");
        const Rect envelope = grow(slot, mill);
        for (Rect h : holes) require(apart(h, envelope), "Slot envelopes intersect");
        holes.push_back(envelope);
    }
    std::set<std::size_t> used;
    for (auto& pad : out.copper) {
        require(pad.net < in.nets.size() && (pad.z == 0 || pad.z == in.thickness),
                "Invalid copper terminal or face");
        used.insert(pad.net);
        inside(pad.area, etch + reg + mask);
        pad.area = grow(pad.area, etch + reg + mask);
        for (Rect h : holes) require(apart(h, pad.area), "Copper intersects a slot envelope");
    }
    require(used.size() == in.nets.size(), "Missing domain copper");
    return out;
}

Nm square(Nm n) { return n * n; }

Nm root(Nm n) {
    Nm lo = 0, hi = 2'000'000'000;
    while (lo + 1 < hi) {
        const Nm mid = (lo + hi) / 2;
        if (square(mid) <= n) lo = mid;
        else hi = mid;
    }
    return lo;
}

Nm wall(const Layout& board, Rect pad) {
    Nm d = std::min({pad.x0, pad.y0, board.width - pad.x1, board.height - pad.y1});
    for (Rect slot : board.slots)
        d = std::min(d, gap(pad, grow(slot, board.tolerance.milling)));
    return d;
}

Rect swap_axes(Rect r) { return {r.y0, r.x0, r.y1, r.x1}; }

struct Dual {
    Nm mode, slope, ramp, norm2, low, high, distance;
};

// Mode 0 uses the normal of the plane. Mode 1 uses the distance to a wall.
// Each slot gives two more modes. Divide the field by sqrt(norm2).
Dual potential(const Layout& board, Copper a, Copper b, Nm norm2, Nm low) {
    Dual best{0, 0, 0, norm2, low, low + norm2, root(norm2)};
    if (a.z != b.z) {
        const Nm left = wall(board, a.area);
        const Nm right = board.thickness + wall(board, b.area);
        if (square(left + right) > norm2) {
            norm2 = square(left + right);
            best = {1, 0, 0, 1, -left, right, left + right};
        }
    }
    Nm mode = 2;
    for (Rect slot : board.slots) {
        Rect s = grow(slot, -board.tolerance.milling);
        Rect p = a.area, q = b.area;
        for (int axis = 0; axis < 2; ++axis, ++mode) {
            const bool forward = p.x1 < s.x0 && s.x1 < q.x0;
            if (forward || (q.x1 < s.x0 && s.x1 < p.x0)) {
                const auto depth = [&](Rect r) {
                    return std::max(Nm{0}, std::min(r.y0 - s.y0, s.y1 - r.y1));
                };
                const Nm x = forward ? p.x1 : p.x0;
                const Nm dx = (forward ? q.x0 : q.x1) - x;
                const Nm dy = depth(p) + depth(q);
                const Nm n = square(dx) + square(dy);
                const Nm start = dx * x - dy * depth(p);
                if (n > norm2) {
                    norm2 = n;
                    best = {mode, dx, dy, n, start, start + n, root(n)};
                }
            }
            s = swap_axes(s);
            p = swap_axes(p);
            q = swap_axes(q);
        }
    }
    return best;
}

template<class... T>
std::string row(T... values) {
    std::string out = "[";
    ((out += std::to_string(values), out += ','), ...);
    out.back() = ']';
    return out;
}

template<class Range, class Emit>
std::string list(const Range& range, Emit emit) {
    std::string out = "[";
    for (const auto& value : range) {
        if (out.size() > 1) out += ',';
        out += emit(value);
    }
    return out + ']';
}

struct Witness {
    std::size_t i, j;
    Nm air{}, surface{};
    std::string bytes{};
};

void construct(const Layout& board, Witness& w) {
    const Copper& a = board.copper[w.i];
    const Copper& b = board.copper[w.j];
    const Point l{a.area.x0, a.area.y0, a.z}, h{a.area.x1, a.area.y1, a.z};
    const Point u{b.area.x0, b.area.y0, b.z}, v{b.area.x1, b.area.y1, b.z};
    Point p{}, q{}, n{};
    Nm norm2 = 0, low = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        p[k] = std::clamp(u[k], l[k], h[k]);
        q[k] = std::clamp(p[k], u[k], v[k]);
        n[k] = q[k] - p[k];
        norm2 += square(n[k]);
        low += p[k] * n[k];
    }
    require(norm2 > 0, "Different copper domains touch after expansion");
    const Dual f = potential(board, a, b, norm2, low);
    const Nm delta = f.high - f.low;
    require(!(wide::product(delta, delta) < wide::product(square(f.distance), f.norm2)),
            "Invalid terminal potential");
    w.air = root(norm2);
    w.surface = f.distance;
    w.bytes = row(w.i, w.j, p[0], p[1], p[2], q[0], q[1], q[2],
                  n[0], n[1], n[2], 2 * low + norm2, w.air,
                  f.mode, f.slope, f.ramp, f.norm2, f.low, f.high, w.surface);
}

void closure(Matrix& d) {
    for (std::size_t k = 0; k < d.size(); ++k)
        for (auto& r : d)
            for (std::size_t j = 0; j < d.size(); ++j)
                r[j] = std::min(r[j], r[k] + d[k][j]);
}

std::string cases(const Layout& board, const std::vector<Witness>& pairs) {
    const auto count = board.nets.size();
    Matrix air(count, std::vector<Nm>(count, 2'000'000'000));
    for (std::size_t i = 0; i < count; ++i) air[i][i] = 0;
    Matrix surface = air;
    for (const auto& w : pairs) {
        const auto a = board.copper[w.i].net, b = board.copper[w.j].net;
        air[a][b] = air[b][a] = std::min(air[a][b], w.air);
        surface[a][b] = surface[b][a] = std::min(surface[a][b], w.surface);
    }
    std::string out;
    for (std::size_t id = 0; id <= 2 * board.components.size(); ++id) {
        Matrix x = air, y = surface;
        std::string label = "normal";
        for (std::size_t i = 0; i < board.components.size(); ++i) {
            const auto& part = board.components[i];
            const bool open = id == 2 * i + 1, shorted = id == 2 * i + 2;
            if (open || shorted) label = part.reference + (open ? " open" : " short");
            if (shorted || (part.closed && !open))
                x[part.a][part.b] = x[part.b][part.a] = y[part.a][part.b] = y[part.b][part.a] = 0;
        }
        closure(x);
        closure(y);
        if (id) out += ',';
        out += list(board.barriers, [&](const Barrier& rule) {
            const Nm c = x[rule.a][rule.b], s = y[rule.a][rule.b];
            const auto context = label + " " + board.nets[rule.a] + "/" + board.nets[rule.b];
            require(c > 0, context + " domains merge");
            require(c >= rule.clearance, context + " clearance below limit");
            require(s >= rule.creepage, context + " creepage below limit");
            return row(c, s);
        });
    }
    return out;
}

} // namespace

std::string compile(const Layout& layout, unsigned threads) {
    require(threads > 0 && threads <= 64, "Invalid thread count");
    const Layout board = expanded(layout);
    std::vector<Witness> pairs;
    for (std::size_t i = 0; i < board.copper.size(); ++i)
        for (std::size_t j = i + 1; j < board.copper.size(); ++j)
            if (board.copper[i].net != board.copper[j].net) pairs.push_back({i, j});
    const auto workers = std::min<std::size_t>(threads, pairs.size());
    const auto run = [&](std::size_t start) {
        for (auto i = start; i < pairs.size(); i += workers) construct(board, pairs[i]);
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, run, i));
    run(0);
    for (auto& job : jobs) job.get();

    const auto t = layout.tolerance;
    std::string json = R"({"barriers":)" + list(layout.barriers, [](Barrier r) {
        return row(r.a, r.b, r.clearance, r.creepage);
    });
    json += R"(,"board":)" + row(layout.width, layout.height, layout.thickness, layout.min_slot_width);
    json += R"(,"cases":[)" + cases(board, pairs) + ']';
    json += R"(,"components":)" + list(layout.components, [](const Component& c) {
        return "[\"" + c.reference + "\"," + row(c.a, c.b, c.closed).substr(1);
    });
    json += R"(,"copper":)" + list(layout.copper, [](Copper p) {
        return row(p.net, p.area.x0, p.area.y0, p.area.x1, p.area.y1, p.z);
    });
    json += R"(,"nets":)" + list(layout.nets, [](const auto& name) { return '"' + name + '"'; });
    json += R"(,"pairs":)" + list(pairs, [](const Witness& w) { return w.bytes; });
    json += R"(,"slots":)" + list(layout.slots, [](Rect r) { return row(r.x0, r.y0, r.x1, r.y1); });
    json += R"(,"tolerance":)" + row(t.etch, t.registration, t.mask, t.milling) + R"(,"version":1})";
    return R"({"proof":)" + json + R"(,"sha256":")" + input_sha256(json) + "\"}";
}

} // namespace kr::hrproof
