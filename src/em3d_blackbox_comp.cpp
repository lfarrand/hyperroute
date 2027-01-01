// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/input_sha256.hpp"
#include "disclosure_internal.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
constexpr unsigned schema = 2;
void check(bool ok) {
    if (!ok) throw std::invalid_argument("em.component: invalid or nonpassive component");
}
bool finite(EmPhasor z) {
    return std::isfinite(z.real()) && std::isfinite(z.imag());
}
void certify(const Em3dSample& sample, std::size_t n, double previous, double reciprocity = 1e-12) {
    check(sample.hz > previous);
    // The reciprocity tolerance must not increase the power limit.
    check(verify_em3d_sample(sample, n, reciprocity) <= 1);
}

// Item 893 uses integer micrometres. Keep the exact planes in the binary table.
void scan(const EmComponent& c, std::string_view bytes, const disclosure::Manifest& restricted) {
    auto um = [](double x) {
        double rounded = std::round(x * 1e6);
        check(rounded >= std::numeric_limits<int>::min() && rounded <= std::numeric_limits<int>::max());
        return static_cast<int>(rounded);
    };
    int x = um(c.low_m[0]), y = um(c.low_m[1]), X = um(c.high_m[0]), Y = um(c.high_m[1]);
    disclosure::Design shape;
    shape.features.push_back({"Body", {}, {}, false, {{x, y}, {X, y}, {X, Y}, {x, Y}}});
    disclosure::Profile policy;
    policy.mechanical = {"Body"};
    policy.formats = {disclosure::Format::Idx};
    auto package = disclosure::internal::render(shape, policy, restricted, false);
    check(package.approved.size() == 1 && package.clean(package.files));
    // Check the raw table too. A finite double can contain a private name.
    const auto body = disclosure::internal::normalized_token(bytes);
    for (auto key : {"polygon", "stackup", "dielectric", "internal_via", "trace", "secret_net", "f.cu",
                     "b.cu", "copper", "(via", "(segment", "(zone"})
        check(body.find(key) == body.npos);
    for (auto at = body.find("in"); at != body.npos; at = body.find("in", at + 2)) {
        auto end = body.find_first_not_of("0123456789", at + 2);
        check(end == body.npos || end == at + 2 || body.compare(end, 3, ".cu") != 0);
    }
    for (auto& token : package.forbidden)
        check(body.find(disclosure::internal::normalized_token(token)) == body.npos);
}
struct Layout {
    std::size_t n, f;
    std::array<unsigned, 3> d;
    std::size_t tiles() const { return 2ull * (d[0] * d[1] + d[1] * d[2] + d[2] * d[0]); }
    std::size_t bytes() const {
        check(n && n <= 64 && f && f <= 65536);
        for (auto x : d) check(x > 0 && x <= 1024);
        std::uint64_t size = 8ull * (6 + 8 * n + f * (1 + 2 * n * n + 8ull * n * tiles()));
        check(size <= 256ull * 1024 * 1024);
        return size;
    }
    std::string header() const {
        return "{\"disclosure\":" + std::string(em_disclosure) + ",\"divisions\":[" + std::to_string(d[0]) +
               "," + std::to_string(d[1]) + "," + std::to_string(d[2]) +
               "],\"frequencies\":" + std::to_string(f) + ",\"hremcomp\":" + std::to_string(schema) +
               ",\"ports\":" + std::to_string(n) + "}\n";
    }
};
std::string digest(std::string_view bytes) {
    return "{\"sha256\":\"" + input_sha256(bytes) + "\"}\n";
}
void validate(const EmComponent& c) {
    Layout layout{c.ports.size(), c.samples.size(), c.divisions};
    layout.bytes();
    check(c.disclosure == em_disclosure);
    for (int a = 0; a < 3; ++a) check(c.high_m[a] > c.low_m[a] && std::isfinite(c.high_m[a] - c.low_m[a]));
    for (auto& p : c.ports) {
        check(p.ohm > 0 && std::isfinite(p.ohm) && p.normal >= -3 && p.normal <= 3 && p.normal &&
              p.signal_m != p.return_m && p.ohm == c.ports.front().ohm);
        int axis = std::abs(p.normal) - 1;
        for (auto& x : {p.signal_m, p.return_m}) {
            for (int a = 0; a < 3; ++a) check(x[a] >= c.low_m[a] && x[a] <= c.high_m[a]);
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
        for (auto z : {t.j[0], t.j[1], t.m[0], t.m[1]}) check(finite(z));
}
} // namespace
std::string export_hremcomp(const EmComponent& c, const disclosure::Manifest& restricted) {
    validate(c);
    Layout l{c.ports.size(), c.samples.size(), c.divisions};
    std::string out = l.header();
    out.reserve(out.size() + l.bytes() + 96);
    auto put = [&](double value) {
        auto bits = std::bit_cast<std::uint64_t>(value);
        for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((bits >> (8 * i)) & 255));
    };
    auto point = [&](EmPoint p) {
        for (auto x : p) put(x);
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
            for (auto z : row) complex(z);
    }
    for (auto& t : c.currents)
        for (auto z : {t.j[0], t.j[1], t.m[0], t.m[1]}) complex(z);
    out += digest(out);
    scan(c, out, restricted);
    return out;
}
EmComponent import_hremcomp(std::string_view bytes, const disclosure::Manifest& restricted) {
    Layout l{};
    auto end = bytes.substr(0, 256).find('\n');
    check(end != bytes.npos);
    auto h = bytes.substr(0, end + 1);
    auto integer = [&](auto& x) {
        auto i = h.find_first_of("0123456789");
        check(i != h.npos);
        auto [p, e] = std::from_chars(h.data() + i, h.data() + h.size(), x);
        check(e == std::errc{});
        h.remove_prefix(p - h.data());
    };
    for (auto& x : l.d) integer(x);
    unsigned version = 0;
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
        for (int i = 0; i < 8; ++i) bits |= std::uint64_t(static_cast<unsigned char>(table[i])) << (8 * i);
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
            for (auto& z : row) z = complex();
        }
    }
    c.currents.resize(l.n * l.f * l.tiles());
    for (auto& t : c.currents) {
        t.j = {complex(), complex()};
        t.m = {complex(), complex()};
    }
    validate(c);
    scan(c, bytes, restricted);
    return c;
}
namespace {
std::vector<Em3dSample> read_snp(std::string_view text, const std::vector<EmLanding>& ports,
                                 double tolerance) {
    auto n = ports.size();
    check(n && n <= 64 && text.size() < 64 * 1024 * 1024);
    std::string data;
    while (!text.empty()) {
        auto line = text.substr(0, text.find('\n'));
        text.remove_prefix(std::min(text.size(), line.size() + 1));
        for (char x : line.substr(0, line.find('!'))) data += x >= 'a' && x <= 'z' ? char(x - 'a' + 'A') : x;
        data += ' ';
    }
    std::istringstream in(data);
    in.imbue(std::locale::classic());
    std::string hash, unit, kind, fmt, r;
    double z0 = 0;
    check(bool(in >> hash >> unit >> kind >> fmt >> r >> z0));
    double scale = unit == "HZ" ? 1 : unit == "KHZ" ? 1e3 : unit == "MHZ" ? 1e6 : unit == "GHZ" ? 1e9 : 0;
    check(scale && hash == "#" && kind == "S" && (fmt == "RI" || fmt == "MA" || fmt == "DB") && r == "R" &&
          z0 > 0);
    for (auto& p : ports) check(p.ohm == z0);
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
        certify(s, n, out.empty() ? 0 : out.back().hz, tolerance);
        out.push_back(std::move(s));
    }
    check(!out.empty());
    return out;
}
} // namespace

std::vector<Em3dSample> em_component_snp(std::string_view text, const std::vector<EmLanding>& ports) {
    return read_snp(text, ports, 1e-12);
}

std::string em_component_touchstone(std::string_view bytes, const disclosure::Manifest& restricted) {
    const auto c = import_hremcomp(bytes, restricted);
    const auto n = c.ports.size();
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.precision(std::numeric_limits<double>::max_digits10);
    text << "# Hz S RI R " << c.ports.front().ohm << '\n';
    for (const auto& sample : c.samples) {
        text << sample.hz;
        for (std::size_t i = 0; i < n * n; ++i) {
            if (i && n > 2 && (i % n) % 4 == 0) text << '\n';
            auto z = n == 2 ? sample.s[i % n][i / n] : sample.s[i / n][i % n];
            text << ' ' << z.real() << ' ' << z.imag();
        }
        text << '\n';
    }
    return text.str();
}

EmMount mount_hremcomp(std::string_view bytes, EmHost host, EmPoint delta, std::size_t freq,
                       std::size_t drive, const disclosure::Manifest& restricted) {
    EmMount mount{host, freq, drive, import_hremcomp(bytes, restricted), {}, std::string(em_disclosure)};
    auto& c = mount.component;
    check((host == EmHost::fdtd || host == EmHost::palace || host == EmHost::sbr) &&
          freq < c.samples.size() && drive < c.ports.size());
    auto move_point = [&](EmPoint& p) {
        for (int a = 0; a < 3; ++a) p[a] += delta[a];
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
    mount.source.reserve(c.currents.size() / c.ports.size() / c.samples.size());
    for (int axis = 0; axis < 3; ++axis)
        for (int sign : {-1, 1}) {
            int u = (axis + 1) % 3, v = (axis + 2) % 3;
            for (unsigned j = 0; j < d[v]; ++j)
                for (unsigned i = 0; i < d[u]; ++i) {
                    EmRayTile t;
                    t.component_source = true;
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

EmSbrResult solve_hremcomp_sbr(const EmPlacement& p, EmSbrScene scene) {
    auto m = mount_hremcomp(p.archive, EmHost::sbr, p.translation_m, p.frequency, p.drive, p.restricted);
    double hz = m.component.samples[p.frequency].hz;
    check(scene.source.empty() && (!scene.hz || scene.hz == hz) &&
          (!scene.incident_w || scene.incident_w == 1));
    scene.hz = hz;
    scene.incident_w = 1;
    scene.source = std::move(m.source);
    return solve_em3d_sbr(scene);
}

namespace {
using Json = detail::JsonValue;
const Json& field(const Json& object, const char* key) {
    auto it = object.obj_val.find(key);
    check(it != object.obj_val.end());
    return it->second;
}
double number(const Json& value) {
    check(value.kind == Json::Kind::Number && std::isfinite(value.num_val));
    return value.num_val;
}

// Use the two ends of the centre line of the Palace port sheet.
void match_plane(const Json& sheet, const EmLanding& port) {
    auto& lo = field(sheet, "lo_mm").arr_val;
    auto& hi = field(sheet, "hi_mm").arr_val;
    auto& direction = field(sheet, "direction").str_val;
    check(lo.size() == 3 && hi.size() == 3 && direction.size() == 2 &&
          (direction.front() == '+' || direction.front() == '-'));
    int axis = direction.back() - 'X', normal = std::abs(port.normal) - 1;
    check(axis >= 0 && axis < 3 && axis != normal);
    for (int i = 0; i < 3; ++i) {
        double a = number(lo[i]) * .001, b = number(hi[i]) * .001;
        check(i == normal ? a == b : a < b);
        if (i != axis) a = b = std::midpoint(a, b);
        if (direction.front() == '-') std::swap(a, b);
        check(std::abs(a - port.signal_m[i]) <= 1e-15 && std::abs(b - port.return_m[i]) <= 1e-15);
    }
}
} // namespace

EmPalaceResponse solve_hremcomp_palace(const EmPlacement& p, std::string_view manifest,
                                       std::string_view network) {
    auto m = mount_hremcomp(p.archive, EmHost::palace, p.translation_m, p.frequency, p.drive, p.restricted);
    auto& port = m.component.ports[p.drive];
    auto& component = m.component.samples[p.frequency];
    Json root;
    std::string error;
    check(manifest.size() < 16 * 1024 * 1024 && detail::StrictJsonParser(manifest).parse(root, error));
    check(field(root, "schema").str_val == "kr.em3d.palace" && number(field(root, "schema_version")) == 1 &&
          field(root, "status").str_val == "pass" && field(root, "mode").str_val == "Driven");
    check(network.size() < 64 * 1024 * 1024);
    auto& report = field(root, "verification");
    auto& fine = field(report, "fine");
    check(field(report, "verdict").str_val == "pass" &&
          field(fine, "touchstone_sha256").str_val == input_sha256(network));
    auto& sheets = field(root, "ports").arr_val;
    auto& ports = field(fine, "ports").arr_val;
    check(sheets.size() == 2 && ports.size() == 2);
    for (unsigned i = 0; i < 2; ++i) {
        check(!field(sheets[i], "name").str_val.empty() && number(field(sheets[i], "index")) == i + 1 &&
              number(field(ports[i], "ohm")) == port.ohm &&
              field(sheets[i], "name").str_val == field(ports[i], "name").str_val);
    }
    check(field(sheets[0], "name").str_val != field(sheets[1], "name").str_val);
    match_plane(sheets[1], port);
    double tol = number(field(report, "scattering_tolerance"));
    check(tol >= 0 && tol <= .001);
    auto sweep = read_snp(network, {port, port}, tol);
    auto sample = std::find_if(sweep.begin(), sweep.end(), [&](auto& s) { return s.hz == component.hz; });
    check(sample != sweep.end());
    auto& h = sample->s;
    // Sum the reflected port waves. Do not feed radiated fields back into the ports.
    const auto load = component.s[p.drive][p.drive];
    const auto denominator = 1. - h[1][1] * load;
    check(std::abs(denominator) > 1e-12);
    EmPalaceResponse out;
    out.incident = h[1][0] / denominator;
    out.reflection = h[0][0] + h[0][1] * load * out.incident;
    for (auto& row : component.s) out.outgoing.push_back(row[p.drive] * out.incident);
    out.source = std::move(m.source);
    for (auto& tile : out.source)
        for (auto* current : {&tile.j, &tile.m})
            for (auto& value : *current) {
                value *= out.incident;
                check(finite(value));
            }
    return out;
}
} // namespace kr
