// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_waveport.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace kr::waveport {
namespace {
constexpr double pi = std::numbers::pi, light = 299792458., eta = 376.730313668;
void require(bool ok, const char *why) {
    if (!ok)
        throw std::invalid_argument(why);
}
bool finite(Complex z) { return std::isfinite(z.real()) && std::isfinite(z.imag()); }
int size_of(const Matrix &a) {
    require(!a.empty(), "empty S matrix");
    for (auto &row : a)
        require(row.size() == a.size() && std::all_of(row.begin(), row.end(), finite), "invalid matrix");
    return int(a.size());
}
Matrix zeros(int n) { return Matrix(n, References(n)); }
Matrix adjoint(const Matrix &a) {
    int n = size_of(a);
    auto b = zeros(n);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            b[i][j] = std::conj(a[j][i]);
    return b;
}
Matrix product(const Matrix &a, const Matrix &b) {
    int n = size_of(a);
    require(size_of(b) == n, "port count mismatch");
    auto c = zeros(n);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < n; ++k)
            for (int j = 0; j < n; ++j)
                c[i][j] += a[i][k] * b[k][j];
    size_of(c);
    return c;
}
double norm_inf(const Matrix &a) {
    double result = 0;
    for (auto &row : a) {
        double sum = 0;
        for (auto v : row)
            sum += std::abs(v);
        result = std::max(result, sum);
    }
    return result;
}
Matrix inverse(Matrix a) {
    int n = size_of(a);
    auto b = zeros(n);
    // Incident waves are unit normalized. A uniformly tiny matrix can
    // amplify absolute round-off even when its condition number is one.
    double scale = std::max(1., norm_inf(a));
    for (int i = 0; i < n; ++i)
        b[i][i] = 1;
    for (int k = 0; k < n; ++k) {
        int pivot = k;
        for (int i = k + 1; i < n; ++i)
            if (std::abs(a[i][k]) > std::abs(a[pivot][k]))
                pivot = i;
        std::swap(a[pivot], a[k]);
        std::swap(b[pivot], b[k]);
        auto d = a[k][k];
        require(std::abs(d) > 1e-13 * scale, "singular power-wave transformation");
        for (int j = 0; j < n; ++j) {
            a[k][j] /= d;
            b[k][j] /= d;
        }
        for (int i = 0; i < n; ++i)
            if (i != k) {
                auto f = a[i][k];
                for (int j = 0; j < n; ++j) {
                    a[i][j] -= f * a[k][j];
                    b[i][j] -= f * b[k][j];
                }
            }
    }
    require(scale * norm_inf(b) < 1e12, "ill-conditioned power-wave transformation");
    return b;
}
// For unit incident columns, reconstruct V and I without ever inverting
// I-S. Kurokawa b uses conjugate reference impedance, a uses Z itself.
Matrix waves(const Matrix &s, const References &from, const References &to,
             const std::vector<Fixture> &fixtures, const Matrix *voltage = nullptr) {
    int n = size_of(s);
    require(int(from.size()) == n && int(to.size()) == n, "reference count mismatch");
    auto a = zeros(n), b = zeros(n);
    for (int i = 0; i < n; ++i) {
        auto z = from[i], r = to[i];
        require(finite(z) && finite(r) && z.real() > 0 && r.real() > 0, "invalid reference impedance");
        // A lossy line carries travelling waves. At a complex reference these differ
        // from Kurokawa waves. Move the plane in voltage and current coordinates.
        Complex c = 1., b_line = 0., y_line = 0., matched_gain = 1.;
        if (!fixtures.empty()) {
            const auto &x = fixtures[i];
            auto d = x.gamma_per_m * x.length_m;
            auto line = x.line_ohm == Complex{} ? z : x.line_ohm;
            require(finite(d) && finite(line) && line.real() > 0 && finite(x.series_ohm) &&
                        finite(x.shunt_siemens) && std::abs(d.real()) < 13.8,
                    "ill-conditioned fixture");
            if (line == z && z.imag() == 0.) {
                // Direct scaling avoids cancellation between cosh and sinh at high loss.
                matched_gain = std::exp(d);
            } else {
                c = std::cosh(d);
                b_line = line * std::sinh(d);
                y_line = std::sinh(d) / line;
            }
            double gain = std::abs(c) + std::max(std::abs(b_line) / z.real(), std::abs(y_line) * z.real());
            require(gain * (1 + std::abs(x.series_ohm) / z.real()) *
                        (1 + std::abs(x.shunt_siemens) * z.real()) < 1e6, "ill-conditioned line");
        }
        for (int j = 0; j < n; ++j) {
            Complex incident = i == j ? 1. / matched_gain : 0.;
            Complex reflected = s[i][j] * matched_gain;
            Complex v = (std::conj(z) * incident + z * reflected) / std::sqrt(z.real());
            Complex current = (incident - reflected) / std::sqrt(z.real());
            if (!fixtures.empty()) {
                auto near_v = v;
                v = c * near_v - b_line * current;
                current = c * current - y_line * near_v;
                v -= fixtures[i].series_ohm * current;
                current -= fixtures[i].shunt_siemens * v;
            }
            a[i][j] = v;
            b[i][j] = current;
        }
    }
    if (voltage) {
        a = product(*voltage, a);
        b = product(adjoint(inverse(*voltage)), b);
    }
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            auto r = to[i], v = a[i][j], current = b[i][j];
            a[i][j] = (v + r * current) / (2 * std::sqrt(r.real()));
            b[i][j] = (v - std::conj(r) * current) / (2 * std::sqrt(r.real()));
        }
    auto result = product(b, inverse(a));
    require(passive(result), "passivity failed after power-wave transformation");
    return result;
}
std::ostringstream stream() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17);
    return s;
}
} // namespace

Face clip(Aperture p, int modes, Nm offset, int divisions) {
    int k = p.axis;
    require(k >= 0 && k < 3 && divisions >= 2 && divisions <= 512 && modes > 0 && modes <= 256,
            "invalid port mesh");
    require(offset >= 0 && p.attribute > 1 && p.attribute != p.signal && p.attribute != p.ground &&
                p.signal > 0 && p.ground > 0 && p.signal != p.ground,
            "invalid offset or polarity attributes");
    auto [lo, hi] = p.cutout;
    for (int i = 0; i < 3; ++i)
        require(lo[i] >= -100000000000LL && hi[i] <= 100000000000LL && lo[i] < hi[i] &&
                    lo[i] <= p.center[i] && p.center[i] <= hi[i],
                "invalid cutout");
    bool reverse = p.center[k] == lo[k];
    require(reverse || p.center[k] == hi[k], "port must be external and one-sided");
    int u = (k + 1) % 3, v = (k + 2) % 3;
    auto span = [&](int axis, Nm &width, Nm minimum) {
        if (width == 0)
            width = 2 * std::min(p.center[axis] - lo[axis], hi[axis] - p.center[axis]);
        require(width >= divisions && width <= 200000000000LL && minimum > 0 && minimum <= width / 5,
                "truncated aperture requires 5W and 5H");
        Nm a = p.center[axis] - width / 2, b = a + width;
        require(a >= lo[axis] && b <= hi[axis], "truncated aperture at cutout boundary");
        return a;
    };
    Nm x = span(u, p.width, p.trace_width), y = span(v, p.height, p.substrate_height);
    Face face;
    for (int j = 0; j <= divisions; ++j)
        for (int i = 0; i <= divisions; ++i) {
            auto q = p.center;
            q[u] = x + p.width * i / divisions;
            q[v] = y + p.height * j / divisions;
            int b = int(face.nodes.size()), a = b - divisions - 1;
            face.nodes.push_back(q);
            if (i && j) {
                std::array<int, 3> t{a - 1, a, b}, s{a - 1, b, b - 1};
                if (reverse) {
                    std::swap(t[1], t[2]);
                    std::swap(s[1], s[2]);
                }
                face.triangles.push_back(t);
                face.triangles.push_back(s);
            }
        }
    face.patch = {{face.nodes.front(), face.nodes.back()}, p.attribute};
    auto out = stream();
    out << "{\"WavePort\":[";
    for (int i = 1; i <= modes; ++i) {
        if (i > 1)
            out << ',';
        out << "{\"Index\":" << i << ",\"Attributes\":[" << p.attribute << "],\"Mode\":" << i
            << ",\"Offset\":" << offset * 1e-6 << ",\"PolarityAttributes\":[" << p.signal << ',' << p.ground
            << "],\"Active\":" << (i == 1 ? "true" : "false") << "}";
    }
    out << "]}";
    face.wave_ports = out.str();
    auto solver = stream();
    solver << "{\"BoundaryMode\":{\"Attributes\":[" << p.attribute << "],\"N\":" << modes
           << ",\"Save\":" << modes << "}}";
    face.boundary_mode = solver.str();
    auto point = [](const layered::XYZ &a) {
        return "[" + std::to_string(a[0]) + "," + std::to_string(a[1]) + "," + std::to_string(a[2]) + "]";
    };
    auto ground = p.center;
    ground[v] -= p.substrate_height;
    auto request = stream();
    request << "{\"low_nm\":" << point(face.patch.box.low) << ",\"high_nm\":" << point(face.patch.box.high)
            << ",\"trace_width_nm\":" << p.trace_width << ",\"substrate_height_nm\":" << p.substrate_height
            << ",\"voltage_path_nm\":[" << point(p.center) << ',' << point(ground)
            << "],\"Solver\":" << face.boundary_mode << ",\"Boundaries\":" << face.wave_ports << '}';
    face.palace_json = request.str();
    return face;
}

namespace {
// Move the cross-section grid lines onto the conductor edges and both
// dielectric interfaces. Solve div(epsilon grad phi)=0 with zero flux on
// open edges, metal planes at zero, and a unit-potential signal strip.
std::vector<double> potential(Face &face, const Aperture &p, bool strip, double er) {
    constexpr int count = 32, stride = count + 1;
    int u = (p.axis + 1) % 3, v = (p.axis + 2) % 3;
    Nm left = p.center[u] - p.trace_width / 2, right = left + p.trace_width;
    Nm h = p.substrate_height;
    auto lo = face.nodes.front(), hi = face.nodes.back();
    auto coordinate = [](int i, const std::array<Nm, 5> &bounds) {
        int j = std::min(i / 8, 3);
        return bounds[j] + (bounds[j + 1] - bounds[j]) * (i - j * 8) / 8;
    };
    require(p.trace_width >= 16 && h >= 8, "under-resolved conductor");
    std::vector<double> phi(face.nodes.size());
    std::vector<int> free;
    for (int j = 0; j <= count; ++j)
        for (int i = 0; i <= count; ++i) {
            int id = j * stride + i;
            auto &q = face.nodes[id];
            q[u] = coordinate(i, {lo[u], left, p.center[u], right, hi[u]});
            q[v] = coordinate(j, {lo[v], p.center[v] - h, p.center[v], p.center[v] + h, hi[v]});
            if (j == 16 && i >= 8 && i <= 24)
                phi[id] = 1;
            else if (j > 8 && (!strip || j < 24))
                free.push_back(id);
        }
    // Each rectangle contributes half its edge conductance to each
    // endpoint row, equivalent to linear triangles on this orthogonal grid.
    struct Row {
        double left = 0, right = 0, down = 0, up = 0;
    };
    std::vector<Row> weights(phi.size());
    for (int j = 0; j < count; ++j)
        for (int i = 0; i < count; ++i) {
            int a = j * stride + i, b = a + stride;
            double dx = static_cast<double>(face.nodes[a + 1][u] - face.nodes[a][u]),
                   dy = static_cast<double>(face.nodes[b][v] - face.nodes[a][v]);
            double half = (strip || j < 16 ? er : 1.) * .5;
            for (int k : {a, b}) {
                weights[k].right += half * dy / dx;
                weights[k + 1].left += half * dy / dx;
            }
            for (int k : {a, a + 1}) {
                weights[k].up += half * dx / dy;
                weights[k + stride].down += half * dx / dy;
            }
        }
    for (int pass = 0; pass < 20000; ++pass) {
        double error = 0;
        for (int k : free) {
            auto [l, r, d, t] = weights[k];
            double sum = (l ? l * phi[k - 1] : 0) + (r ? r * phi[k + 1] : 0) + d * phi[k - stride] +
                         (t ? t * phi[k + stride] : 0);
            double delta = sum / (l + r + d + t) - phi[k];
            require(std::isfinite(delta), "unstable transverse field");
            phi[k] += 1.8 * delta;
            error = std::max(error, std::abs(delta));
        }
        if (error < 1e-11)
            return phi;
    }
    throw std::invalid_argument("transverse field did not converge");
}
} // namespace

Mode solve(Aperture p, Section section, double f, double er, int m, int n) {
    auto face = clip(p, 1, 0, section == Section::rectangular_te ? 16 : 32);
    require(f > 0 && finite(f) && er >= 1 && finite(er), "invalid modal sample");
    Mode result{};
    double k = 2 * pi * f / light;
    if (section == Section::rectangular_te) {
        require(m >= 0 && n >= 0 && (m || n), "invalid TE index");
        p.width = face.nodes.back()[(p.axis + 1) % 3] - face.nodes.front()[(p.axis + 1) % 3];
        p.height = face.nodes.back()[(p.axis + 2) % 3] - face.nodes.front()[(p.axis + 2) % 3];
        double kc = pi * 1e9 * std::hypot(double(m) / p.width, double(n) / p.height);
        result.cutoff_hz = light * kc / (2 * pi * std::sqrt(er));
        require(std::abs(f - result.cutoff_hz) > f * 1e-14, "singular TE cutoff");
        result.effective_eps = er - (kc / k) * (kc / k);
        result.gamma_per_m = std::sqrt(Complex(kc * kc - k * k * er, 0));
        result.impedance_ohm = Complex(0, k * eta) / result.gamma_per_m;
        int u = (p.axis + 1) % 3, v = (p.axis + 2) % 3;
        for (auto q : face.nodes)
            result.hz_field.push_back(std::cos(pi * m * (q[u] - face.nodes.front()[u]) / p.width) *
                                      std::cos(pi * n * (q[v] - face.nodes.front()[v]) / p.height));
    } else {
        require(m == 1 && n == 0, "quasi-TEM supports the fundamental only");
        result.potential = potential(face, p, section == Section::stripline, er);
        double u = double(p.trace_width) / p.substrate_height;
        if (section == Section::stripline) {
            // Symmetric strip between PEC planes, K(k') / K(k) by AGM.
            double x = pi * u / 4;
            auto agm = [](double b) {
                double a = 1;
                for (int j = 0; j < 20; ++j) {
                    double c = std::sqrt(a * b);
                    a = (a + b) / 2;
                    b = c;
                }
                return a;
            };
            result.effective_eps = er;
            result.impedance_ohm = eta / (4 * std::sqrt(er)) * agm(1 / std::cosh(x)) / agm(std::tanh(x));
            if (x > 30)
                result.impedance_ohm = eta * pi / (8 * std::sqrt(er) * (x + std::log(2.)));
        } else {
            // Hammerstad-Jensen quasi-static microstrip conformal fit.
            double u4 = std::pow(u, 4);
            double a = 1 + std::log((u4 + u * u / 2704) / (u4 + 0.432)) / 49 +
                       std::log1p(std::pow(u / 18.1, 3)) / 18.7;
            double b = 0.564 * std::pow((er - 0.9) / (er + 3), 0.053);
            result.effective_eps = (er + 1) / 2 + (er - 1) / 2 * std::pow(1 + 10 / u, -a * b);
            double g = 6 + (2 * pi - 6) * std::exp(-std::pow(30.666 / u, 0.7528));
            result.impedance_ohm =
                eta / (2 * pi * std::sqrt(result.effective_eps)) * std::log(g / u + std::hypot(1., 2 / u));
        }
        result.gamma_per_m = Complex(0, k * std::sqrt(result.effective_eps));
    }
    require(finite(result.gamma_per_m) && finite(result.impedance_ohm) && finite(result.effective_eps),
            "nonfinite mode");
    result.face = std::move(face);
    return result;
}

// Item 559 spectral-norm bound. Cholesky of (1+tol)I-S* S also
// checks correlated simultaneous drives that individual columns miss.
bool passive(const Matrix &s) {
    int n = size_of(s);
    auto h = product(adjoint(s), s);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j <= i; ++j) {
            Complex v = (i == j ? 1. + 2e-12 : 0.) - h[i][j];
            for (int k = 0; k < j; ++k)
                v -= h[i][k] * std::conj(h[j][k]);
            if (i == j) {
                if (!(v.real() > 0))
                    return false;
                h[i][j] = std::sqrt(v.real());
            } else
                h[i][j] = v / h[j][j];
        }
    return true;
}
Matrix deembed(Matrix s, double r, const std::vector<Fixture> &fixtures) {
    References refs(s.size(), r);
    return deembed(std::move(s), refs, fixtures);
}
Matrix deembed(Matrix s, const References &refs, const std::vector<Fixture> &fixtures) {
    require(fixtures.size() == s.size() && passive(s), "invalid fixture count or non-passive input");
    return waves(s, refs, refs, fixtures);
}
Matrix renormalize(const Matrix &s, const References &from, const References &to) {
    require(passive(s), "non-passive input");
    return waves(s, from, to, {});
}
Matrix convert(const Matrix &s, const Matrix &u, Basis dest) {
    require(passive(s), "non-passive input");
    require(dest == Basis::modal || dest == Basis::terminal, "invalid driven basis");
    auto h = adjoint(u), identity = product(h, u);
    for (int i = 0; i < int(u.size()); ++i)
        for (int j = 0; j < int(u.size()); ++j)
            require(std::abs(identity[i][j] - (i == j ? 1. : 0.)) < 1e-12, "non-unitary power-wave basis");
    return dest == Basis::terminal ? product(product(u, s), h) : product(product(h, s), u);
}
Matrix convert(const Matrix &s, const Matrix &voltage_map, Basis destination, const References &modal,
               const References &terminal) {
    require(passive(s), "non-passive input");
    require(destination == Basis::modal || destination == Basis::terminal, "invalid driven basis");
    if (destination == Basis::terminal)
        return waves(s, modal, terminal, {}, &voltage_map);
    auto reverse = inverse(voltage_map);
    return waves(s, terminal, modal, {}, &reverse);
}
namespace {
using Json = detail::JsonValue;
const Json &field(const Json &object, const char *name) {
    auto it = object.obj_val.find(name);
    require(it != object.obj_val.end(), "missing Palace field");
    return it->second;
}
double number(const Json &value) {
    require(value.kind == Json::Kind::Number && std::isfinite(value.num_val), "invalid Palace number");
    return value.num_val;
}
int index(const Json &value) {
    require(value.is_int && value.int_val > 0 && value.int_val <= std::numeric_limits<int>::max(),
            "invalid Palace index");
    return static_cast<int>(value.int_val);
}
Complex pair_value(const Json &value) {
    require(value.arr_val.size() == 2, "expected a real and an imaginary part");
    return {number(value.arr_val[0]), number(value.arr_val[1])};
}
} // namespace

ModalSweep read_palace(std::string_view text) {
    Json root;
    std::string error;
    require(detail::StrictJsonParser(text).parse(root, error), "invalid Palace report");
    require(field(root, "schema").str_val == "kr.em3d.waveport" && index(field(root, "schema_version")) == 1 &&
                field(root, "status").str_val == "pass" && field(root, "basis").str_val == "Driven Modal",
            "expected a successful Driven Modal report");
    ModalSweep sweep;
    for (const auto &point : field(root, "samples").arr_val) {
        const auto &channels = field(point, "channels").arr_val;
        const auto &rows = field(point, "s").arr_val;
        auto f = number(field(point, "hz"));
        bool first = sweep.samples.empty();
        require(f > (first ? 0. : sweep.samples.back().hz) && !channels.empty() &&
                    channels.size() == rows.size() && (first || channels.size() == sweep.channels.size()),
                "invalid frequency or channel count");
        Sample sample{f, {}, {}};
        References gamma;
        std::set<std::pair<int, int>> seen;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto &channel = channels[i];
            int port = index(field(channel, "port")), mode = index(field(channel, "mode"));
            require(seen.emplace(port, mode).second && (first || (sweep.channels[i].port == port &&
                        sweep.channels[i].mode == mode)), "duplicate or reordered Palace mode");
            if (first)
                sweep.channels.push_back({port, mode});
            auto z = pair_value(field(channel, "impedance_ohm"));
            auto g = pair_value(field(channel, "gamma_per_m"));
            require(z.real() > 0 && g.real() >= -1e-9 && g.imag() > 0, "invalid propagating mode");
            sample.reference_ohm.push_back(z);
            gamma.push_back(g);
            require(rows[i].arr_val.size() == channels.size(), "incomplete Palace row");
            auto &row = sample.s.emplace_back();
            for (const auto &entry : rows[i].arr_val)
                row.push_back(pair_value(entry));
        }
        require(passive(sample.s), "non-passive Palace result");
        sweep.samples.push_back(std::move(sample));
        sweep.gamma_per_m.push_back(std::move(gamma));
    }
    require(!sweep.samples.empty(), "empty Palace sweep");
    return sweep;
}

namespace {
template <class Point>
Export encode(const std::vector<Point> &data, double r, Basis basis, const std::vector<Channel> &channels) {
    require(!data.empty() && finite(r) && r > 0, "invalid export reference or empty sweep");
    require(basis == Basis::modal || basis == Basis::terminal, "invalid driven basis");
    int n = size_of(data.front().s);
    auto ts = stream(), js = stream();
    auto name = basis == Basis::modal ? "Driven Modal" : "Driven Terminal";
    ts << "! " << name << " power waves\n";
    js << "{\"schema\":\"kr.em3d.scattering\",\"basis\":\"" << name << '"';
    if constexpr (std::is_same_v<Point, Sample>) {
        require(int(channels.size()) == n, "channel count mismatch");
        js << ",\"schema_version\":2,\"touchstone_ohm\":" << r << ",\"channels\":[";
        std::set<std::pair<int, int>> seen;
        for (int i = 0; i < n; ++i) {
            auto [port, mode] = channels[i];
            require(port > 0 && (basis == Basis::modal ? mode > 0 : mode == 0) &&
                        seen.emplace(port, mode).second, "invalid or duplicate driven channel");
            ts << "! " << i + 1 << (mode ? " port " : " terminal ") << port;
            js << (i ? "," : "") << (mode ? "{\"port\":" : "{\"terminal\":") << port;
            if (mode) {
                ts << " mode " << mode;
                js << ",\"mode\":" << mode;
            }
            ts << '\n';
            js << '}';
        }
        js << ']';
    } else {
        js << ",\"schema_version\":1,\"reference_ohm\":" << r;
    }
    ts << "# Hz S RI R " << r << '\n';
    js << ",\"ports\":" << n << ",\"samples\":[";
    double last = -1;
    for (const auto &sample : data) {
        auto f = sample.hz;
        const auto &s = sample.s;
        require(finite(f) && f >= 0 && f > last && size_of(s) == n, "invalid frequency grid or port count");
        if (last >= 0)
            js << ',';
        last = f;
        ts << f;
        js << "{\"hz\":" << f;
        Matrix real_reference;
        if constexpr (std::is_same_v<Point, Sample>) {
            real_reference = renormalize(s, sample.reference_ohm, References(n, r));
            js << ",\"reference_ohm\":[";
            for (int i = 0; i < n; ++i) {
                auto z = sample.reference_ohm[i];
                js << (i ? ",[" : "[") << z.real() << ',' << z.imag() << ']';
            }
            js << ']';
        }
        const auto &t = real_reference.empty() ? s : real_reference;
        js << ",\"s\":[";
        for (int i = 0; i < n; ++i) {
            js << (i ? ",[" : "[");
            for (int j = 0; j < n; ++j) {
                auto z = n == 2 ? t[j][i] : t[i][j];
                if (n > 2 && (i || j) && j % 4 == 0)
                    ts << '\n';
                ts << ' ' << z.real() << ' ' << z.imag();
                js << (j ? ",[" : "[") << s[i][j].real() << ',' << s[i][j].imag() << ']';
            }
            js << ']';
        }
        js << "]}";
        ts << '\n';
    }
    js << "]}";
    return {".s" + std::to_string(n) + "p", ts.str(), js.str()};
}
} // namespace

Export write(const std::vector<Em3dSample> &data, double r, Basis basis) {
    return encode(data, r, basis, {});
}
Export write(const std::vector<Sample> &data, double r, Basis basis, const std::vector<Channel> &channels) {
    return encode(data, r, basis, channels);
}
} // namespace kr::waveport
