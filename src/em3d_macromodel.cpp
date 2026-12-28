// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_macromodel.hpp"
#include "kr/sexpr.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Complex = std::complex<double>;
constexpr std::size_t max_ports = 8, max_order = 6, max_samples = 4096;
constexpr double tau = 2 * std::numbers::pi;
template<class T>
using Matrix = std::array<std::array<T, max_ports>, max_ports>;
using Real = Matrix<double>;
using Response = Matrix<Complex>;

void check(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return s;
}

std::string terminal(const Em3dTerminal& t) {
    for (const auto* part : {&t.pad.reference, &t.pad.number})
        check(part->find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_+-")
              == std::string::npos, "Unsafe SPICE terminal");
    return t.pad.reference + "." + t.pad.number;
}

std::string validate(std::string_view pcb, const Em3dCutout& cutout, const Em3dModelRequest& r) {
    const auto n = r.ports.size();
    check(n && n <= max_ports && n == cutout.ports.size(), "Missing or unsupported port count");
    export_em3d_cutout(pcb, cutout);
    check(r.field_includes_package && r.device_includes_package &&
          r.field_source.find_first_not_of(" \t\r\n") != std::string::npos &&
          r.device_source.find_first_not_of(" \t\r\n") != std::string::npos, "Missing package provenance");
    check(!*r.field_includes_package || !*r.device_includes_package, "Double-counted package inductance");
    check(r.reference_ohm > 0 && std::isfinite(r.reference_ohm), "Invalid Z0");
    check(r.parameters == Em3dParameters::scattering || r.parameters == Em3dParameters::impedance ||
          r.parameters == Em3dParameters::admittance, "Unknown field parameters");
    std::map<std::string, std::string> names;
    std::set<std::string> signals;
    std::string pins;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& p = r.ports[i];
        const auto& expected = cutout.ports[i];
        check(p.reference.name == expected.name && p.reference.ohm == r.reference_ohm &&
              p.signal == terminal(expected.signal) && p.return_node == terminal(expected.return_conductor),
              "Port name, order, Z0 or terminal mismatch");
        check(signals.insert(p.signal).second, "Duplicate signal");
        for (const auto* pin : {&p.signal, &p.return_node}) {
            const auto [it, fresh] = names.emplace(lower(*pin), *pin);
            check(it->second == *pin, "SPICE terminal case collision");
            if (fresh) pins += " " + *pin;
        }
    }
    for (const auto& p : r.ports) check(!signals.contains(p.return_node), "Signal used as return");
    return pins;
}

// Touchstone 1.x has no mandatory port names. If a writer supplies the
// customary ! Port[1] = name comments, they must agree with the sidecar.
void port_comment(std::string_view comment, const Em3dModelRequest& r) {
    const auto start = comment.find_first_not_of(" \t");
    if (start == comment.npos || lower(std::string(comment.substr(start, 5))) != "port[") return;
    std::istringstream in{std::string(comment.substr(start + 5))};
    in.imbue(std::locale::classic());
    std::size_t index = 0;
    char close = 0, equals = 0;
    std::string name;
    check((in >> index >> close >> equals >> std::ws) && close == ']' && equals == '=' &&
          index && index <= r.ports.size() && std::getline(in, name), "Invalid Touchstone port label");
    name.erase(name.find_last_not_of(" \t\r") + 1);
    check(name == r.ports[index - 1].reference.name, "Touchstone port order mismatch");
}

std::vector<Em3dSample> touchstone(const Em3dModelRequest& r) {
    check(r.parameters == Em3dParameters::scattering && r.samples.empty() &&
          r.touchstone.size() <= 16 * 1024 * 1024, "Expected one S table");
    std::istringstream input(r.touchstone);
    input.imbue(std::locale::classic());
    const auto n = r.ports.size();
    double scale = 0, first = 0;
    std::string format;
    std::vector<Em3dSample> samples;
    std::size_t pos = 0;
    for (std::string line; std::getline(input, line);) {
        const auto bang = line.find('!');
        if (bang != line.npos) port_comment(std::string_view(line).substr(bang + 1), r);
        std::istringstream row(lower(line.substr(0, bang)));
        row.imbue(std::locale::classic());
        if ((row >> std::ws).eof()) continue;
        if (row.peek() == '#') {
            row.get();
            std::string units, type, tag;
            double z = 0;
            check(!scale && (row >> units >> type >> format >> tag >> z) && (row >> std::ws).eof()
                  && type == "s" && tag == "r" && z == r.reference_ohm &&
                  (format == "ri" || format == "ma" || format == "db"), "Invalid Touchstone options or Z0");
            if (units == "hz") scale = 1;
            if (units == "khz") scale = 1e3;
            if (units == "mhz") scale = 1e6;
            if (units == "ghz") scale = 1e9;
            check(scale > 0, "Invalid Touchstone units");
            continue;
        }
        check(scale > 0, "Missing Touchstone options");
        while (!(row >> std::ws).eof()) {
            double x = 0;
            check(static_cast<bool>(row >> x), "Invalid Touchstone number");
            if (!pos) {
                check(samples.size() < max_samples, "Too many samples");
                samples.push_back({x * scale, {}});
                for (std::size_t i = 0; i < n; ++i) samples.back().s.emplace_back(n);
            } else if (pos % 2) {
                first = x;
            } else {
                const auto k = pos / 2 - 1;
                auto i = k / n, j = k % n;
                if (n == 2) std::swap(i, j);  // Legacy 11,21,12,22.
                auto& entry = samples.back().s[i][j];
                if (format == "ri") {
                    entry = {first, x};
                } else {
                    check(format != "ma" || first >= 0, "Negative Touchstone magnitude");
                    const double mag = format == "ma" ? first : std::pow(10., first / 20);
                    const double degrees = std::remainder(x, 360.);
                    // At DC a 180-degree reflection is exactly real.
                    if (std::abs(degrees) == 180) entry = -mag;
                    else entry = std::polar(mag, degrees * (tau / 360));
                }
            }
            pos = (pos + 1) % (1 + 2 * n * n);
            check(pos || (row >> std::ws).eof(), "Extra Touchstone values");
        }
    }
    check(!pos, "Incomplete Touchstone record");
    return samples;
}

// For real common Z0, Z = Z0 (2 (I-S)^-1 - I). The Hermitian part of
// Z is congruent to I-S* S. Refuse singular reference transformations.
Response impedance(Response a, std::size_t n, double z0) {
    Response b{};
    for (std::size_t i = 0; i < n; ++i) {
        b[i][i] = 1;
        for (std::size_t j = 0; j < n; ++j) a[i][j] = b[i][j] - a[i][j];
    }
    for (std::size_t k = 0; k < n; ++k) {
        auto pivot = k;
        for (auto i = k + 1; i < n; ++i)
            if (std::abs(a[i][k]) > std::abs(a[pivot][k])) pivot = i;
        std::swap(a[k], a[pivot]);
        std::swap(b[k], b[pivot]);
        const Complex d = a[k][k];
        check(std::abs(d) > 1e-13, "Singular I-S");
        for (std::size_t j = 0; j < n; ++j) {
            a[k][j] /= d;
            b[k][j] /= d;
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (i == k) continue;
            const auto f = a[i][k];
            for (std::size_t j = 0; j < n; ++j) {
                a[i][j] -= f * a[k][j];
                b[i][j] -= f * b[k][j];
            }
        }
    }
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) b[i][j] = z0 * (2. * b[i][j] - double(i == j));
    return b;
}

// Symmetric Jacobi rotations. Bound the remaining eigenvalue error by
// the off-diagonal row sum, including when a sweep limit stops the solve.
double margin(Real a, std::size_t n) {
    for (int sweep = 0; sweep < 48; ++sweep) {
        bool rotated = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (auto j = i + 1; j < n; ++j) {
                const double x = a[i][j];
                if (std::abs(x) <= 1e-16 * (std::abs(a[i][i]) + std::abs(a[j][j]))) continue;
                const double t = (a[j][j] - a[i][i]) / (2 * x);
                const double u = std::copysign(1., t) / (std::abs(t) + std::hypot(1., t));
                const double c = 1 / std::hypot(1., u);
                for (std::size_t k = 0; k < n; ++k) {
                    if (k == i || k == j) continue;
                    const double v = a[k][i], w = a[k][j];
                    a[i][k] = a[k][i] = c * (v - u * w);
                    a[j][k] = a[k][j] = c * (w + u * v);
                }
                a[i][i] -= u * x;
                a[j][j] += u * x;
                a[j][i] = a[i][j] = 0;
                rotated = true;
            }
        }
        if (!rotated) break;
    }
    double bound = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < n; ++i) {
        double value = a[i][i];
        for (std::size_t j = 0; j < n; ++j)
            if (j != i) value -= std::abs(a[i][j]);
        check(std::isfinite(value), "Non-finite eigenvalue");
        bound = std::min(bound, value);
    }
    return bound;
}

struct Point {
    double hz;
    Response value{};
};

Point read_point(const Em3dSample& sample, const Em3dModelRequest& r, Em3dMacromodel& out) {
    const auto n = r.ports.size();
    Point p{sample.hz};
    check(sample.s.size() == n && std::isfinite(p.hz) && p.hz >= 0, "Invalid sample");
    for (std::size_t i = 0; i < n; ++i) {
        check(sample.s[i].size() == n, "Invalid matrix size");
        for (std::size_t j = 0; j < n; ++j) {
            const auto v = sample.s[i][j];
            check(std::isfinite(std::abs(v)) && (p.hz || v.imag() == 0), "Invalid non-finite or complex DC sample");
            p.value[i][j] = v;
        }
    }
    if (r.parameters == Em3dParameters::scattering) p.value = impedance(p.value, n, r.reference_ohm);
    Real dissipative{};
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            const auto x = p.value[i][j], y = p.value[j][i];
            check(std::isfinite(std::abs(x)) && std::abs(x - y) <= 1e-10 * std::max(1., std::abs(x)),
                  "Non-reciprocal or non-finite matrix");
            p.value[i][j] = p.value[j][i] = x + (y - x) * 0.5;
            dissipative[i][j] = dissipative[j][i] = p.value[i][j].real();
        }
    }
    const double bound = margin(dissipative, n);
    out.passivity_margin = std::min(bound, out.passivity_margin.value_or(bound));
    check(bound >= 0, "Non-passive field sample");
    return p;
}

// Vector fitting in a real polynomial basis. At each relocation solve
// N/Qold - H (Q-Qmonic)/Qold = H Qmonic/Qold, Qmonic = s^m.
// The zeros of Q/Qold are the next common poles. This change of basis
// avoids ordering complex roots or splitting conjugate pairs. Scale s by
// the geometric band centre and use Givens QR, never normal equations.
using Poly = std::array<double, max_order + 1>;
using Row = std::array<double, 2 * max_order + 2>;

Complex evaluate(const Poly& a, std::size_t m, Complex s) {
    Complex y = a[m];
    while (m) y = y * s + a[--m];
    return y;
}

struct QR {
    std::array<Row, 2 * max_order + 1> rows{};
    void insert(Row row, std::size_t cols) {
        for (std::size_t i = 0; i < cols; ++i) {
            if (!row[i]) continue;
            auto& top = rows[i];
            const double length = std::hypot(top[i], row[i]);
            const double c = top[i] / length, s = row[i] / length;
            for (auto j = i; j <= cols; ++j) {
                const double x = top[j];
                top[j] = c * x + s * row[j];
                row[j] = c * row[j] - s * x;
            }
        }
    }

    Poly solve(std::size_t cols) const {
        Poly x{};
        for (auto i = cols; i-- > 0;) {
            double b = rows[i][cols];
            for (auto j = i + 1; j < cols; ++j) b -= rows[i][j] * x[j];
            check(rows[i][i] > 1e-14, "Rank-deficient fit");
            x[i] = b / rows[i][i];
            check(std::isfinite(x[i]), "Non-finite fit");
        }
        return x;
    }
};

struct Fit {
    std::size_t n, m;
    double hz;
    Poly q{};
    Matrix<Poly> numerator{};

    // Eliminate each local numerator before stacking the common columns.
    // In the last solve hold the relocated denominator fixed.
    void iteration(const std::vector<Point>& points, bool relocate) {
        QR shared;
        const auto cols = m + 1 + (relocate ? m : 0);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j <= i; ++j) {
                QR local;
                for (const auto& p : points) {
                    const Complex s(0, p.hz / hz), h = p.value[i][j];
                    const Complex d = evaluate(q, m, s);
                    check(std::abs(d) > 0, "Pole on sample grid");
                    Complex basis = 1. / d;
                    Row real{}, imag{};
                    auto put = [&](std::size_t k, Complex v) {
                        real[k] = v.real();
                        imag[k] = v.imag();
                    };
                    for (std::size_t k = 0; k <= m; ++k) {
                        put(k, basis);
                        if (relocate && k < m) put(m + 1 + k, -h * basis);
                        if (k < m) basis *= s;
                    }
                    put(cols, relocate ? h * basis : h);
                    local.insert(real, cols);
                    local.insert(imag, cols);
                }
                if (!relocate) {
                    numerator[i][j] = numerator[j][i] = local.solve(cols);
                    continue;
                }
                for (auto k = m + 1; k < cols; ++k) {
                    Row row{};
                    std::copy_n(local.rows[k].begin() + m + 1, m + 1, row.begin());
                    shared.insert(row, m);
                }
            }
        }
        if (relocate) {
            q = shared.solve(m);
            q[m] = 1;
        }
    }

    bool stable() const {
        // Routh array. A zero pivot or row cannot certify strict stability.
        Poly a{}, b{};
        for (std::size_t k = 0; k <= m; ++k) (k % 2 ? b : a)[k / 2] = q[m - k];
        for (std::size_t k = 0; k < m; ++k) {
            if (!(b[0] > 0 && std::isfinite(b[0]))) return false;
            Poly next{};
            for (std::size_t j = 0; j < m / 2; ++j)
                next[j] = a[j + 1] - (a[0] / b[0]) * b[j + 1];
            a = b;
            b = next;
        }
        return true;
    }

    double inspect(double f, const Response* actual, Em3dMacromodel& out) const {
        const Complex s(0, f / hz);
        const auto d = evaluate(q, m, s);
        Real real{};
        double error = 0, norm = 0;
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < n; ++j) {
                const Complex y = evaluate(numerator[i][j], m, s) / d;
                check(std::isfinite(std::abs(y)), "Non-finite fitted response");
                real[i][j] = y.real();
                if (actual) {
                    error += std::norm(y - (*actual)[i][j]);
                    norm += std::norm((*actual)[i][j]);
                }
            }
        }
        const double bound = margin(real, n);
        out.passivity_margin = std::min(bound, out.passivity_margin.value_or(bound));
        return std::sqrt(error / std::max(norm, 1e-300));
    }

    void fit(const std::vector<Point>& points, Em3dMacromodel& out) {
        q[0] = 1;
        for (std::size_t k = 0; k < m; ++k)
            for (auto j = k + 1; j > 0; --j) q[j] += q[j - 1];  // (s + 1)^m
        if (m)
            for (int step = 0; step < 4; ++step) iteration(points, true);
        iteration(points, false);
        out.order = m;
        out.passivity_margin.reset();
        double norm = 0, worst = 0;
        for (const auto& p : points) {
            const double error = inspect(p.hz, &p.value, out);
            check(std::isfinite(error), "Invalid fit error");
            norm = std::hypot(norm, error);
            worst = std::max(worst, error);
        }
        out.rms_error = norm / std::sqrt(static_cast<double>(points.size()));
        out.max_error = worst;
    }

    // Re(N(jw) conj(Q(jw))) is a matrix polynomial in x = w^2.
    // Compactify x = t/(1-t), multiply by (1-t)^m and convert to
    // Bernstein form. PSD control matrices certify every frequency in
    // the interval by convexity. Bisect inconclusive intervals.
    std::vector<Real> controls() const {
        std::vector<Real> result(m + 1);
        double choose = 1;
        for (std::size_t k = 0; k <= m; ++k) {
            for (std::size_t a = 0; a <= std::min(m, 2 * k); ++a) {
                const auto b = 2 * k - a;
                if (b > m) continue;
                const double factor = ((a + k) % 2 ? -1 : 1) * q[b] / choose;
                for (std::size_t i = 0; i < n; ++i)
                    for (std::size_t j = 0; j < n; ++j)
                        result[k][i][j] += factor * numerator[i][j][a];
            }
            choose *= static_cast<double>(m - k) / static_cast<double>(k + 1);
        }
        return result;
    }

    bool certify(std::vector<Real> a, int depth) const {
        if (std::all_of(a.begin(), a.end(), [&](const Real& v) { return margin(v, n) >= 0; }))
            return true;
        if (!depth || margin(a.front(), n) < 0 || margin(a.back(), n) < 0) return false;
        auto right = a;
        for (std::size_t k = 1; k <= m; ++k) {
            for (auto p = m; p >= k; --p)
                for (std::size_t i = 0; i < n; ++i)
                    for (std::size_t j = 0; j < n; ++j)
                        a[p][i][j] = 0.5 * (a[p][i][j] + a[p - 1][i][j]);
            right[m - k] = a[m];
        }
        return certify(std::move(a), depth - 1) && certify(std::move(right), depth - 1);
    }

    void verify(const std::vector<Point>& points, Em3dMacromodel& out) const {
        check(stable(), "Unstable fitted pole");
        inspect(0, nullptr, out);
        for (std::size_t k = 1; k < points.size(); ++k) {
            double previous = points[k - 1].hz;
            for (int i = 1; i <= 5; ++i) {
                const double f = std::lerp(points[k - 1].hz, points[k].hz, i / 6.);
                check(f > previous && f < points[k].hz, "Insufficient grid precision");
                previous = f;
                inspect(f, nullptr, out);
                ++out.extra_points;
            }
        }
        const auto a = controls();
        out.passivity_margin = std::min(*out.passivity_margin, margin(a.back(), n));
        check(*out.passivity_margin >= 0 && certify(a, 14), "Cannot certify passive fit");
    }
};

std::string number(double x) {
    check(std::isfinite(x), "Non-finite component value");
    if (!x) return "0";
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << x;
    return s.str();
}

std::string sense(std::size_t j) { return "em3di" + std::to_string(j); }

std::string pinned(const Point& p, const Em3dModelRequest& r, Em3dMacromodel& out) {
    const auto n = r.ports.size();
    Real resistance{}, inductance{};
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            resistance[i][j] = p.value[i][j].real();
            inductance[i][j] = p.value[i][j].imag() / (tau * p.hz);
        }
    }
    out.passivity_margin = margin(resistance, n);
    check(*out.passivity_margin > 0 && margin(inductance, n) > 0, "R and L must be positive definite");
    std::string body;
    for (std::size_t i = 0; i < n; ++i) {
        const auto id = std::to_string(i);
        auto node = sense(i);
        body += "Rem3d" + id + " " + r.ports[i].signal + " " + node + " " + number(resistance[i][i]) + "\n";
        // Sense current across each diagonal resistor for mutual resistance.
        for (std::size_t j = 0; j < n; ++j) {
            if (i == j || !resistance[i][j]) continue;
            const auto name = id + "_" + std::to_string(j);
            body += "Eem3d" + name + " " + node + " em3dr" + name + " " + r.ports[j].signal + " "
                + sense(j) + " " + number(resistance[i][j] / resistance[j][j]) + "\n";
            node = "em3dr" + name;
        }
        body += "Lem3d" + id + " " + node + " " + r.ports[i].return_node + " " + number(inductance[i][i]) + "\n";
        for (std::size_t j = 0; j < i; ++j) {
            const double k = inductance[i][j] / std::sqrt(inductance[i][i]) / std::sqrt(inductance[j][j]);
            check(std::abs(k) < 1, "Invalid magnetic coupling");
            const auto other = std::to_string(j);
            if (k) body += "Kem3d" + id + "_" + other + " Lem3d" + id + " Lem3d" + other + " " + number(k) + "\n";
        }
    }
    out.rms_error = out.max_error = 0;
    return body;
}

// Each input drives a companion chain x_k = s^k input/Q(s), with
// s normalized to the band centre. Sum output currents for Y, or series
// voltages for Z. For Z subtract the drop across the 1 ohm current sensor.
std::string synthesize(const Fit& fit, const Em3dModelRequest& r) {
    const bool y = r.parameters == Em3dParameters::admittance;
    std::string body;
    auto state = [](std::size_t j, std::size_t k) {
        return "em3dx" + std::to_string(j) + "_" + std::to_string(k);
    };
    auto input = [&](std::size_t j) {
        return r.ports[j].signal + " " + (y ? r.ports[j].return_node : sense(j));
    };
    std::size_t id = 0;
    auto card = [&](char type, const std::string& nodes, double value) {
        body += type + std::string("em3d") + std::to_string(++id) + " " + nodes + " " + number(value) + "\n";
    };
    for (std::size_t j = 0; j < fit.n; ++j) {
        if (!y) card('R', input(j), 1);
        for (std::size_t k = 0; k < fit.m; ++k) {
            const auto nodes = state(j, k) + " 0";
            card('C', nodes, 1 / (tau * fit.hz));
            if (k + 1 < fit.m) {
                card('G', nodes + " " + state(j, k + 1) + " 0", -1);
            } else {
                card('G', nodes + " " + input(j), -1);
                for (std::size_t a = 0; a < fit.m; ++a)
                    card('G', nodes + " " + state(j, a) + " 0", fit.q[a]);
            }
        }
    }
    for (std::size_t i = 0; i < fit.n; ++i) {
        const auto& p = r.ports[i];
        auto node = sense(i);
        auto add = [&](const std::string& control, double gain) {
            if (y) {
                card('G', p.signal + " " + p.return_node + " " + control, gain);
            } else {
                const auto next = "em3dv" + std::to_string(id);
                card('E', node + " " + next + " " + control, gain);
                node = next;
            }
        };
        for (std::size_t j = 0; j < fit.n; ++j) {
            const auto& a = fit.numerator[i][j];
            const auto direct = a[fit.m];
            add(input(j), direct - double(!y && i == j));
            for (std::size_t k = 0; k < fit.m; ++k)
                add(state(j, k) + " 0", a[k] - direct * fit.q[k]);
        }
        if (!y) card('V', node + " " + p.return_node, 0);
    }
    return body;
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

void report(const Em3dModelRequest& r, std::optional<double> low, std::optional<double> high,
            Em3dMacromodel& out) {
    const auto value = [](std::optional<double> v) {
        return v && std::isfinite(*v) ? number(*v) : std::string("null");
    };
    const auto flag = [](std::optional<bool> v) { return !v ? "null" : *v ? "true" : "false"; };
    const auto dc = out.body.empty() ? "unverified" : r.pin_hz ? "resistance at pin frequency"
                  : low == 0 ? "sampled" : "rational extrapolation to zero";
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "{\n  \"schema\":\"kr.em3d.macromodel\", \"schema_version\":1,"
      << "\n  \"verdict\":" << quote(out.verdict) << ", \"diagnostic\":" << quote(out.diagnostic)
      << ",\n  \"method\":" << quote(r.pin_hz ? "R-L-K" : "vector fitting")
      << ", \"order\":" << out.order << ", \"band_hz\":[" << value(low) << "," << value(high) << "]"
      << ",\n  \"dc\":" << quote(dc) << ", \"rms_error\":" << value(out.rms_error)
      << ", \"max_error\":" << value(out.max_error)
      << ",\n  \"passivity_margin\":" << value(out.passivity_margin)
      << ", \"margin_unit\":" << quote(r.parameters == Em3dParameters::admittance ? "S" : "ohm")
      << ", \"extra_points\":" << out.extra_points
      << ",\n  \"field_source\":" << quote(r.field_source) << ", \"field_includes_package\":" << flag(r.field_includes_package)
      << ",\n  \"device_source\":" << quote(r.device_source) << ", \"device_includes_package\":" << flag(r.device_includes_package)
      << ",\n  \"reference_ohm\":" << value(r.reference_ohm) << ", \"ports\":[";
    for (std::size_t i = 0; i < r.ports.size(); ++i) {
        const auto& p = r.ports[i];
        s << (i ? "," : "") << "\n    {\"name\":" << quote(p.reference.name) << ",\"ohm\":" << value(p.reference.ohm)
          << ",\"signal\":" << quote(p.signal) << ",\"return\":" << quote(p.return_node) << "}";
    }
    out.json = s.str() + "]\n}\n";
    out.html = "<!doctype html><meta charset=\"utf-8\"><title>Field model</title><h1>Field model: "
             + out.verdict + "</h1><pre>";
    for (char c : out.json) {
        if (c == '&') out.html += "&amp;";
        else if (c == '<') out.html += "&lt;";
        else if (c == '>') out.html += "&gt;";
        else out.html += c;
    }
    out.html += "</pre>\n";
}

std::string convert(const Em3dModelRequest& r, const std::vector<Point>& points, Em3dMacromodel& out) {
    if (r.pin_hz) {
        check(*r.pin_hz > 0 && r.parameters != Em3dParameters::admittance, "Pin a positive impedance frequency");
        for (const auto& p : points)
            if (p.hz == *r.pin_hz) return pinned(p, r, out);
        throw std::invalid_argument("Missing pin frequency");
    }
    check(points.size() >= 4, "Need at least four frequencies");
    const double low = points.front().hz ? points.front().hz : points[1].hz;
    const double centre = std::sqrt(low) * std::sqrt(points.back().hz);
    check(centre > 0 && std::isfinite(tau * centre), "Invalid frequency scale");
    for (std::size_t m = 0; m <= max_order && m + 3 <= points.size(); ++m) {
        Fit model{r.ports.size(), m, centre};
        model.fit(points, out);
        if (*out.max_error > 1e-3) continue;
        model.verify(points, out);
        return synthesize(model, r);
    }
    throw std::invalid_argument("Fit exceeds the relative error limit");
}

}  // namespace

Em3dMacromodel make_em3d_macromodel(std::string_view pcb, const Em3dCutout& cutout,
                                    const Em3dModelRequest& request) {
    Em3dMacromodel out;
    std::vector<Point> points;
    auto low = request.pin_hz, high = request.pin_hz;
    try {
        const auto pins = validate(pcb, cutout, request);
        const auto parsed = request.touchstone.empty() ? std::vector<Em3dSample>{} : touchstone(request);
        const auto& samples = request.touchstone.empty() ? request.samples : parsed;
        check(!samples.empty() && samples.size() <= max_samples, "Invalid sample count");
        if (!request.pin_hz) {
            low = samples.front().hz;
            high = samples.back().hz;
        }
        for (const auto& sample : samples) {
            check(points.empty() || sample.hz > points.back().hz, "Frequencies must increase");
            points.push_back(read_point(sample, request, out));
        }
        out.body = convert(request, points, out);
        out.subckt = ".subckt em3d" + pins + "\n" + out.body + ".ends em3d\n";
        out.verdict = "resolved";
    } catch (const std::invalid_argument& error) {
        out.diagnostic = error.what();
    } catch (const ParseError& error) {
        out.diagnostic = error.what();
    }
    report(request, low, high, out);
    return out;
}

}  // namespace kr
