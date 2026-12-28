// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#include "kr/router.hpp"

namespace kr {
struct AllegroInput;
struct BoardInput;

namespace native_copper {

inline void native_require(bool ok, const char* reason = "native.unsupported_record") {
    if (!ok) throw std::invalid_argument(reason);
}

inline std::uint32_t get32(std::string_view bytes, std::size_t offset, bool big = false) {
    native_require(offset <= bytes.size() && bytes.size() - offset >= 4);
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + (big ? 3 - i : i)])) << (8 * i);
    return value;
}

inline void put32(std::string& bytes, std::size_t offset, std::size_t value, bool big = false) {
    native_require(value <= UINT32_MAX && offset <= bytes.size() && bytes.size() - offset >= 4);
    for (unsigned i = 0; i < 4; ++i) bytes[offset + (big ? 3 - i : i)] = static_cast<char>((value >> (8 * i)) & 255);
}

inline void append_integer(std::string& out, std::uint64_t value, unsigned count = 4, bool big = false) {
    for (unsigned i = 0; i < count; ++i)
        out.push_back(static_cast<char>((value >> (8 * (big ? count - 1 - i : i))) & 255));
}

inline std::int64_t native_units(double value, double unit, double limit) {
    const double n = std::round(value / unit);
    native_require(std::isfinite(n) && std::abs(n) <= limit && std::abs(n * unit - value) <= 1e-8,
                   "native.precision_loss");
    return static_cast<std::int64_t>(n);
}

bool solve_circle(Vec2 start, Vec2 mid, Vec2 end, Vec2& center, double& radius);

struct NativeSegment {
    int layer;
    double width;
    Vec2 start, end;
    bool arc = false;
    Vec2 center{};
    double radius = 0;
    bool clockwise = false;
};

template <class Segment, class Via>
void visit_native(const Board& board, const RouteResult& route, Segment segment, Via via) {
    for (std::size_t i = 0; i < route.nets.size(); ++i) {
        const auto& net = route.nets[i];
        auto emit = [&](const NativeSegment& s) {
            native_require(s.layer >= 0 && static_cast<std::size_t>(s.layer) < board.layers.size() && s.width > 0 &&
                               norm(s.start - s.end) > 1e-8,
                           "native.invalid_track");
            segment(i, s);
        };
        for (const auto& w : net.wires) {
            native_require(w.pts.size() >= 2, "native.invalid_track");
            for (std::size_t k = 1; k < w.pts.size(); ++k) emit({w.layer, w.width, w.pts[k - 1], w.pts[k]});
        }
        for (const auto& a : net.arcs) {
            NativeSegment s{a.layer, a.width, a.start, a.end, true};
            native_require(solve_circle(a.start, a.mid, a.end, s.center, s.radius), "native.invalid_arc");
            s.clockwise = cross(a.mid - a.start, a.end - a.start) < 0;
            emit(s);
        }
        for (const auto& v : net.vias) {
            native_require(v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board.vias.size(),
                           "native.invalid_via");
            via(i, v, board.vias[v.padstack]);
        }
    }
}

std::string append_allegro(std::string_view bytes, const AllegroInput& in, const RouteResult& route);
std::string append_altium(std::string_view bytes, const BoardInput& in, const RouteResult& route);

}  // namespace native_copper
}  // namespace kr
