// SPDX-License-Identifier: AGPL-3.0-or-later
// Standalone CPU fixture. Only the driver sees the recorded replies.
#include "astar_heap.hpp"
#include "rekey_fields.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

using namespace rekey_fields;
using kr::detail::RadixHeap;
using kr::detail::heap_key;
using kr::detail::heap_node;

template<class T> std::vector<T> load(const char* file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    const auto size = static_cast<std::streamoff>(in.tellg());
    if (size < 0 || size % sizeof(T)) throw std::runtime_error("partial record");
    std::vector<T> rows(size / sizeof(T));
    in.seekg(0);
    if (size) in.read(reinterpret_cast<char*>(rows.data()), size);
    return rows;
}

template<class T> void put(std::ofstream& out, T value) {
    out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

int axis(int x, int low, int high) { return std::max({0, low - x, x - high}); }

int coordinate(int i, int low, int high, int start, int end, unsigned shift) {
    if (i <= low) return start;
    if (i > high) return end + 1;
    return i << shift;
}

struct Label { float g, octile; };

// Address shared samples by board layer and lattice coordinate, as in heuristic.hpp.
// A missing field is an incomplete capture; only an observed tag permits fallback.
struct Resident {
    Params p;
    int nx, ny, sx, sy;
    std::unordered_map<unsigned, Label> labels;
    std::unordered_map<unsigned, unsigned> goal;
    std::unordered_map<unsigned, Sample> corners, fine;
    int square(int l, int x, int y) const { return (l * sy + y) * sx + x; }
    int corner(int l, int x, int y) const { return (l * (sy + 1) + y) * (sx + 1) + x; }

    void install(const Query& q) {
        const int l = q.node / (nx * ny);
        if (l >= 4 || q.x != int(q.node % nx) || q.y != int(q.node / nx % ny))
            throw std::runtime_error("node coordinates differ");
        if (!labels.emplace(q.node, Label{q.g, q.octile}).second)
            throw std::runtime_error("duplicate label");
        int x = q.x >> p.shift, y = q.y >> p.shift;
        if (goal.emplace(square(l,x,y), q.goal_gen).first->second != q.goal_gen)
            throw std::runtime_error("inconsistent goal generation");
        for (int k = 0; k < 4; ++k) {
            auto c = q.corners[k];
            auto saved = corners.emplace(corner(l,x+k%2,y+k/2), c).first->second;
            if (saved.tag != c.tag || std::bit_cast<unsigned>(saved.distance) != std::bit_cast<unsigned>(c.distance))
                throw std::runtime_error("inconsistent corner");
        }
        if (p.fine_active) fine.emplace(q.node, q.fine);
    }

    float adjusted(float d) const { return std::max(0.0f, d * p.round_slack - p.abs_slack); }
    float heuristic(unsigned n) const {
        const int x = n % nx, y = n / nx % ny, l = n / (nx * ny);
        const int X = x >> p.shift, Y = y >> p.shift;
        float h = labels.at(n).octile;
        if (goal.at(square(l,X,Y)) != p.coarse_gen) {
            float best = std::numeric_limits<float>::infinity();
            for (int k = 0; k < 4; ++k) {
                const int vx = X+k%2, vy = Y+k/2;
                auto c = corners.at(corner(l,vx,vy));
                if ((c.tag & ~3u) == (p.coarse_gen | 4u)) {
                    best = std::min(best, c.distance);
                } else if (!p.coarse_exhausted) {
                    auto b = p.coarse_sources;
                    int cx = coordinate(vx,p.squares.x0,p.squares.x1,p.window.x0,p.window.x1,p.shift);
                    int cy = coordinate(vy,p.squares.y0,p.squares.y1,p.window.y0,p.window.y1,p.shift);
                    int d = std::max(axis(cx,b.x0,b.x1), axis(cy,b.y0,b.y1));
                    best = std::min(best, std::max(0.0f, p.coarse_stop - d));
                }
            }
            h = std::max(h, adjusted(best));
        }
        if (!p.fine_active || !std::isfinite(h)) return h;
        auto c = fine.at(n);
        if ((c.tag & ~3u) == (p.fine_gen | 4u)) return std::max(h, adjusted(c.distance));
        if (p.fine_exhausted) return std::numeric_limits<float>::infinity();
        auto b = p.fine_sources;
        int dx = axis(x,b.x0,b.x1), dy = axis(y,b.y0,b.y1);
        float d = float(std::abs(dx-dy)) + float(std::min(dx,dy)) * 1.41421356237309504880f;
        return std::max(h, adjusted(p.fine_stop - d));
    }
};

int main(int argc, char** argv) try {
    static_assert(std::endian::native == std::endian::little && std::numeric_limits<float>::is_iec559);
    if (argc != 3) throw std::runtime_error("expected grid width and height");
    int nx = std::stoi(argv[1]), ny = std::stoi(argv[2]);
    auto params = load<Params>("params");
    auto rows = load<Query>("queries");
    if (params.size() != 1 || params[0].count != rows.size()) throw std::runtime_error("packet size");
    auto p = params[0];
    int b = 1 << p.shift;
    Resident state{p,nx,ny,(nx+b-1)/b,(ny+b-1)/b,{},{},{},{}};
    for (auto& q : rows) state.install(q);
    auto closed = load<unsigned>("expanded");
    std::unordered_set<unsigned> expanded(closed.begin(), closed.end());
    RadixHeap open;
    for (auto key : load<uint64_t>("old_keys")) open.push(key);
    if (p.fine_active && !open.empty()) {
        // Stage two is observed after the scalar loop has tentatively popped its top.
        auto held = open.pop();
        open.push(held);
    }
    std::vector<unsigned> ids;
    while (!open.empty()) {
        unsigned n = heap_node(open.pop());
        if (!expanded.contains(n)) ids.push_back(n);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    open.clear();
    std::ofstream replacements("replacements", std::ios::binary), keys("keys", std::ios::binary);
    replacements.exceptions(std::ios::badbit | std::ios::failbit);
    keys.exceptions(std::ios::badbit | std::ios::failbit);
    for (auto n : ids) {
        float h = state.heuristic(n), priority = state.labels.at(n).g + h;
        put(replacements,n);
        put(replacements,h);
        put(replacements,priority);
        if (std::isfinite(h)) open.push(heap_key(priority,n));
    }
    while (!open.empty()) put(keys,open.pop());
    replacements.close();
    keys.close();
    std::cout << state.goal.size() << ' ' << state.corners.size() << ' ' << state.fine.size() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
