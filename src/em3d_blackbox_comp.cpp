// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/input_sha256.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
constexpr unsigned schema = 1;
void check(bool ok) {
    if (!ok) throw std::invalid_argument("em.component: invalid or nonpassive component");
}
bool finite(EmPhasor z) {
    return std::isfinite(z.real()) && std::isfinite(z.imag());
}
// Item 559 scattering criterion, expressed as positive definiteness of
// (1+tol)^2 I - S* S. Complex Cholesky checks coherent drives too.
void certify(const Em3dSample& sample, std::size_t n, double previous) {
    const auto& s = sample.s;
    check(sample.hz > previous && std::isfinite(sample.hz) && s.size() == n);
    for (auto& row : s)
        check(row.size() == n);
    constexpr double tol = 1e-12;
    auto l = s;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            check(std::abs(s[i][j] - s[j][i]) <= tol && std::abs(s[i][j]) <= 1 + tol);
            EmPhasor z = i == j ? 1 + 2 * tol : 0;
            for (auto& row : s)
                z -= std::conj(row[i]) * row[j];
            for (std::size_t k = 0; k < j; ++k)
                z -= l[i][k] * std::conj(l[j][k]);
            check(finite(z));
            if (i == j) {
                check(z.real() > 0);
                l[i][j] = std::sqrt(z.real());
            } else
                l[i][j] = z / l[j][j];
        }
    }
}
struct Layout {
    std::size_t n, f;
    std::array<unsigned, 3> d;
    std::size_t tiles() const { return 2ull * (d[0] * d[1] + d[1] * d[2] + d[2] * d[0]); }
    std::size_t bytes() const {
        check(n && n <= 64 && f && f <= 65536);
        for (auto x : d)
            check(x > 0 && x <= 1024);
        std::uint64_t size = 8ull * (6 + 8 * n + f * (1 + 2 * n * n + 8ull * n * tiles()));
        check(size <= 256ull * 1024 * 1024);
        return size;
    }
    std::string header() const {
        return "{\"divisions\":[" + std::to_string(d[0]) + "," + std::to_string(d[1]) + "," +
               std::to_string(d[2]) + "],\"frequencies\":" + std::to_string(f) +
               ",\"hremcomp\":" + std::to_string(schema) + ",\"ports\":" + std::to_string(n) + "}\n";
    }
};
std::string digest(std::string_view bytes) {
    return "{\"sha256\":\"" + input_sha256(bytes) + "\"}\n";
}
void validate(const EmComponent& c) {
    Layout layout{c.ports.size(), c.samples.size(), c.divisions};
    layout.bytes();
    for (int a = 0; a < 3; ++a)
        check(c.high_m[a] > c.low_m[a] && std::isfinite(c.high_m[a] - c.low_m[a]));
    for (auto& p : c.ports) {
        check(p.ohm > 0 && std::isfinite(p.ohm) && p.normal >= -3 && p.normal <= 3 && p.normal &&
              p.signal_m != p.return_m);
        int axis = std::abs(p.normal) - 1;
        for (auto& x : {p.signal_m, p.return_m}) {
            for (int a = 0; a < 3; ++a)
                check(x[a] >= c.low_m[a] && x[a] <= c.high_m[a]);
            check(x[axis] == (p.normal < 0 ? c.low_m : c.high_m)[axis]);
        }
    }
    double last = 0;
    for (auto& sample : c.samples) {
        certify(sample, c.ports.size(), last);
        last = sample.hz;
    }
    check(c.currents.size() == layout.n * layout.f * layout.tiles());
    for (auto& t : c.currents)
        for (auto z : {t.j[0], t.j[1], t.m[0], t.m[1]})
            check(finite(z));
}
} // namespace
std::string export_hremcomp(const EmComponent& c) {
    validate(c);
    Layout l{c.ports.size(), c.samples.size(), c.divisions};
    std::string out = l.header();
    out.reserve(out.size() + l.bytes() + 96);
    auto put = [&](double value) {
        auto bits = std::bit_cast<std::uint64_t>(value);
        for (int i = 0; i < 8; ++i)
            out.push_back(static_cast<char>((bits >> (8 * i)) & 255));
    };
    auto point = [&](EmPoint p) {
        for (auto x : p)
            put(x);
    };
    auto complex = [&](EmPhasor z) {
        put(z.real());
        put(z.imag());
    };
    point(c.low_m);
    point(c.high_m);
    for (auto& p : c.ports) {
        point(p.signal_m);
        point(p.return_m);
        put(p.normal);
        put(p.ohm);
    }
    for (auto& s : c.samples) {
        put(s.hz);
        for (auto& row : s.s)
            for (auto z : row)
                complex(z);
    }
    for (auto& t : c.currents)
        for (auto z : {t.j[0], t.j[1], t.m[0], t.m[1]})
            complex(z);
    out += digest(out);
    return out;
}
EmComponent import_hremcomp(std::string_view bytes) {
    Layout l{};
    auto end = bytes.substr(0, 160).find('\n');
    check(end != bytes.npos);
    auto h = bytes.substr(0, end + 1);
    auto integer = [&](auto& x) {
        auto i = h.find_first_of("0123456789");
        check(i != h.npos);
        auto [p, e] = std::from_chars(h.data() + i, h.data() + h.size(), x);
        check(e == std::errc{});
        h.remove_prefix(p - h.data());
    };
    for (auto& x : l.d)
        integer(x);
    unsigned version;
    integer(l.f);
    integer(version);
    check(version == schema);
    integer(l.n);
    auto size = l.bytes();
    check(bytes.substr(0, end + 1) == l.header() && bytes.size() >= end + 1 + size);
    auto payload = bytes.substr(0, end + 1 + size);
    check(bytes.substr(payload.size()) == digest(payload));
    auto table = payload.substr(end + 1);
    auto take = [&]() {
        std::uint64_t bits = 0;
        for (int i = 0; i < 8; ++i)
            bits |= std::uint64_t(static_cast<unsigned char>(table[i])) << (8 * i);
        table.remove_prefix(8);
        return std::bit_cast<double>(bits);
    };
    auto point = [&]() { return EmPoint{take(), take(), take()}; };
    auto complex = [&]() { return EmPhasor{take(), take()}; };
    EmComponent c;
    c.low_m = point();
    c.high_m = point();
    c.divisions = l.d;
    c.ports.resize(l.n);
    for (auto& p : c.ports) {
        p.signal_m = point();
        p.return_m = point();
        double a = take();
        check(a >= -3 && a <= 3 && std::trunc(a) == a);
        p.normal = int(a);
        p.ohm = take();
    }
    c.samples.resize(l.f);
    for (auto& s : c.samples) {
        s.hz = take();
        s.s.resize(l.n);
        for (auto& row : s.s) {
            row.resize(l.n);
            for (auto& z : row)
                z = complex();
        }
    }
    c.currents.resize(l.n * l.f * l.tiles());
    for (auto& t : c.currents) {
        t.j = {complex(), complex()};
        t.m = {complex(), complex()};
    }
    validate(c);
    return c;
}
std::vector<Em3dSample> em_component_snp(std::string_view text, const std::vector<EmLanding>& ports) {
    auto n = ports.size();
    check(n && n <= 64 && text.size() < 64 * 1024 * 1024);
    std::string data;
    while (!text.empty()) {
        auto line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        for (char x : line.substr(0, line.find('!')))
            data += x >= 'a' && x <= 'z' ? char(x - 'a' + 'A') : x;
        data += ' ';
    }
    std::istringstream in(data);
    in.imbue(std::locale::classic());
    std::string hash, unit, kind, fmt, r;
    double z0;
    check(bool(in >> hash >> unit >> kind >> fmt >> r >> z0));
    double scale = unit == "HZ" ? 1 : unit == "KHZ" ? 1e3 : unit == "MHZ" ? 1e6 : unit == "GHZ" ? 1e9 : 0;
    check(scale && hash == "#" && kind == "S" && (fmt == "RI" || fmt == "MA" || fmt == "DB") && r == "R" &&
          z0 > 0);
    for (auto& p : ports)
        check(p.ohm == z0);
    std::vector<Em3dSample> out;
    while (in >> std::ws && !in.eof()) {
        check(out.size() < 65536);
        Em3dSample s;
        check(bool(in >> s.hz));
        s.hz *= scale;
        s.s.resize(n, std::vector<EmPhasor>(n));
        for (std::size_t i = 0; i < n * n; ++i) {
            double a, b;
            check(bool(in >> a >> b));
            auto& entry = n == 2 ? s.s[i % n][i / n] : s.s[i / n][i % n];
            if (fmt == "RI")
                entry = {a, b};
            else {
                check(fmt == "DB" || a >= 0);
                entry = std::polar(fmt == "DB" ? std::pow(10., a / 20) : a, b * std::numbers::pi / 180);
            }
        }
        certify(s, n, out.empty() ? 0 : out.back().hz);
        out.push_back(std::move(s));
    }
    check(!out.empty());
    return out;
}
EmMount mount_hremcomp(std::string_view bytes, EmHost host, EmPoint delta, std::size_t freq,
                       std::size_t drive) {
    EmMount mount{host,
                  freq,
                  drive,
                  import_hremcomp(bytes),
                  {},
                  "One-way equivalent sources. Outer-boundary re-scattering by the component and host "
                  "feedback into its ports are omitted."};
    auto& c = mount.component;
    check((host == EmHost::fdtd || host == EmHost::palace || host == EmHost::sbr) &&
          freq < c.samples.size() && drive < c.ports.size());
    auto move_point = [&](EmPoint& p) {
        for (int a = 0; a < 3; ++a)
            p[a] += delta[a];
    };
    move_point(c.low_m);
    move_point(c.high_m);
    for (auto& p : c.ports) {
        move_point(p.signal_m);
        move_point(p.return_m);
    }
    validate(c);
    auto d = c.divisions;
    std::size_t index = (freq * c.ports.size() + drive) * Layout{c.ports.size(), c.samples.size(), d}.tiles();
    for (int axis = 0; axis < 3; ++axis)
        for (int sign : {-1, 1}) {
            int u = (axis + 1) % 3, v = (axis + 2) % 3;
            for (unsigned j = 0; j < d[v]; ++j)
                for (unsigned i = 0; i < d[u]; ++i) {
                    EmRayTile t;
                    t.direction[axis] = sign;
                    t.u_m[u] = (c.high_m[u] - c.low_m[u]) / d[u];
                    t.v_m[v] = (c.high_m[v] - c.low_m[v]) / d[v];
                    t.centre_m[axis] = (sign < 0 ? c.low_m : c.high_m)[axis];
                    t.centre_m[u] = c.low_m[u] + (i + .5) * t.u_m[u];
                    t.centre_m[v] = c.low_m[v] + (j + .5) * t.v_m[v];
                    auto& rec = c.currents[index++];
                    t.j[u] = rec.j[0];
                    t.j[v] = rec.j[1];
                    t.m[u] = rec.m[0];
                    t.m[v] = rec.m[1];
                    mount.source.push_back(t);
                }
        }
    return mount;
}
} // namespace kr
