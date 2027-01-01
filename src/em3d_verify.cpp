// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_verify.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "kr/board_input.hpp"

namespace kr {
namespace {

using Errors = std::vector<std::string>;

bool blank(std::string_view s) {
    return s.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

std::string number(std::optional<double> x) {
    if (!x || !std::isfinite(*x)) return "null";
    if (*x == 0) return "0";
    char buf[64];
    const auto result = std::to_chars(buf, buf + sizeof(buf), *x, std::chars_format::general);
    return {buf, result.ptr};
}

std::string quote(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

std::string escape_html(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

// One-sided complex Jacobi as in the FDTD check, but with no fixed acceptance
// thresholds. Include the residual off-diagonal row sums of S* S in the upper
// bound. A single power iteration seed can miss an entire active mode.
std::optional<double> spectral_bound(Em3dSample sample) {
    auto& a = sample.s;
    const auto n = a.size();
    std::vector<double> bound(n);
    for (int sweep = 0; sweep < 64; ++sweep) {
        std::fill(bound.begin(), bound.end(), 0);
        bool rotated = false;
        for (std::size_t i = 0; i < n; ++i) {
            for (const auto& row : a) bound[i] += std::norm(row[i]);
            for (auto j = i + 1; j < n; ++j) {
                double x = 0, y = 0;
                std::complex<double> dot{};
                for (const auto& row : a) {
                    x += std::norm(row[i]);
                    y += std::norm(row[j]);
                    dot += std::conj(row[i]) * row[j];
                }
                const double r = std::abs(dot);
                bound[i] += r;
                bound[j] += r;
                if (r <= std::numeric_limits<double>::epsilon() * std::max({1.0, x, y})) continue;
                const double tau = (y - x) / (2 * r);
                const double t = std::copysign(1.0, tau) / (std::abs(tau) + std::hypot(1.0, tau));
                const double c = 1 / std::hypot(1.0, t);
                const auto s = (c * t) * (dot / r);
                for (auto& row : a) {
                    const auto old = row[i];
                    row[i] = c * old - std::conj(s) * row[j];
                    row[j] = s * old + c * row[j];
                }
                rotated = true;
            }
        }
        // Only a sweep without rotations measures all rows in the same basis.
        if (!rotated) return std::sqrt(*std::max_element(bound.begin(), bound.end()));
    }
    return std::nullopt;
}

struct Audit {
    std::optional<double> sigma_upper, reciprocity_error, end_energy_fraction;
};

void check_sample(const Em3dSample& sample, std::size_t ports, double tol,
                  const std::string& where, Audit& audit, Errors& errors) {
    const auto& s = sample.s;
    if (s.size() != ports || std::any_of(s.begin(), s.end(), [ports](const auto& row) {
            return row.size() != ports;
        })) {
        errors.push_back(where + "expected a square S matrix for " + std::to_string(ports) + " ports");
        return;
    }
    double error = 0, dc_imag = 0;
    std::string pair;
    for (std::size_t i = 0; i < ports; ++i) {
        for (std::size_t j = 0; j < ports; ++j) {
            const auto v = s[i][j];
            if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) {
                errors.push_back(where + "non-finite S parameter");
                return;
            }
            // An individual coefficient is a lower bound. Keep huge inputs out of the products.
            if (std::abs(v) > 2) {
                errors.push_back(where + "passivity failed, |S[" + std::to_string(i + 1) + "," +
                                 std::to_string(j + 1) + "]| > 2");
                return;
            }
            dc_imag = std::max(dc_imag, std::abs(v.imag()));
            if (j >= i) continue;
            const double mismatch = std::abs(v - s[j][i]);
            if (mismatch > error) {
                error = mismatch;
                pair = std::to_string(i + 1) + "," + std::to_string(j + 1);
            }
        }
    }
    if (sample.hz == 0 && dc_imag > tol)
        errors.push_back(where + "DC imaginary magnitude " + number(dc_imag) + " > " + number(tol));
    audit.reciprocity_error = std::max(audit.reciprocity_error.value_or(0), error);
    if (error > tol)
        errors.push_back(where + "reciprocity error at ports " + pair + " is " + number(error) + " > " + number(tol));
    const auto sigma = spectral_bound(sample);
    if (!sigma || !std::isfinite(*sigma)) {
        errors.push_back(where + "no converged singular value bound");
        return;
    }
    audit.sigma_upper = std::max(audit.sigma_upper.value_or(0), *sigma);
    if (*sigma > 1 + tol)
        errors.push_back(where + "passivity failed, spectral norm bound " + number(sigma) + " > " + number(1 + tol));
}

bool nonnegative(double x) {
    return std::isfinite(x) && x >= 0;
}

Audit check_run(const Em3dRun& run, const Em3dCheck& check, const std::vector<std::string>& ports,
                const std::string& level, Errors& errors) {
    Audit audit;
    if (blank(run.solver_version)) errors.push_back(level + "missing solver version");
    if (run.threads <= 0) errors.push_back(level + "invalid thread count");
    if (!nonnegative(run.runtime_s)) errors.push_back(level + "invalid runtime");
    if (!run.elements) errors.push_back(level + "empty mesh");
    if (!run.invalid_elements) errors.push_back(level + "missing mesh quality check");
    else if (*run.invalid_elements) errors.push_back(level + std::to_string(*run.invalid_elements) + " invalid elements");
    if (!run.metric || !std::isfinite(*run.metric)) errors.push_back(level + "missing or non-finite target metric");
    if (!nonnegative(run.min_dc_resistance_ohm.value_or(-1)))
        errors.push_back(level + "missing or invalid DC/low-frequency resistance (ohm) " + number(run.min_dc_resistance_ohm));
    if (!std::equal(ports.begin(), ports.end(), run.ports.begin(), run.ports.end(),
                    [](const auto& name, const auto& port) { return name == port.name; }))
        errors.push_back(level + "port order differs from the cutout");
    for (const auto& port : run.ports)
        if (!std::isfinite(port.ohm) || port.ohm <= 0)
            errors.push_back(level + "invalid reference impedance for port " + port.name);

    if (check.max_end_energy_fraction || !run.energy.empty()) {
        const auto& e = run.energy;
        if (e.size() < 2 || !std::all_of(e.begin(), e.end(), nonnegative) || e.front() == 0) {
            errors.push_back(level + "invalid or missing post-drive energy samples");
        } else {
            audit.end_energy_fraction = e.back() / e.front();
            const auto rise = std::adjacent_find(e.begin(), e.end(), std::less<>{});
            if (rise != e.end())
                errors.push_back(level + "post-drive energy rose from " + number(*rise) + " to " + number(*(rise + 1)));
            if (!check.max_end_energy_fraction)
                errors.push_back(level + "missing end-energy limit");
            else if (*audit.end_energy_fraction > *check.max_end_energy_fraction)
                errors.push_back(level + "end-energy fraction " + number(audit.end_energy_fraction) +
                                 " > " + number(check.max_end_energy_fraction));
        }
    }

    if (run.samples.empty()) errors.push_back(level + "missing S samples");
    double prior = -1;
    for (const auto& sample : run.samples) {
        if (!nonnegative(sample.hz) || sample.hz <= prior) {
            errors.push_back(level + "invalid or unordered frequency " + number(sample.hz));
            continue;
        }
        prior = sample.hz;
        check_sample(sample, ports.size(), check.scattering_tolerance, level + number(sample.hz) + " Hz, ", audit, errors);
    }
    return audit;
}

void compare(const Em3dRun& coarse, const Em3dRun& fine, const Em3dCheck& check, Em3dVerification& report) {
    auto& errors = report.diagnostics;
    if (fine.elements <= coarse.elements) errors.emplace_back("fine mesh must have more elements than coarse mesh");
    if (coarse.solver_version != fine.solver_version) errors.emplace_back("solver version changed");
    if (coarse.threads != fine.threads) errors.emplace_back("thread count changed");
    if (!std::equal(coarse.ports.begin(), coarse.ports.end(), fine.ports.begin(), fine.ports.end(),
                    [](const auto& a, const auto& b) { return a.ohm == b.ohm; }))
        errors.emplace_back("port reference impedances changed");
    if (!std::equal(coarse.samples.begin(), coarse.samples.end(), fine.samples.begin(), fine.samples.end(),
                    [](const auto& a, const auto& b) { return a.hz == b.hz; }))
        errors.emplace_back("frequency grid changed");
    // Both audits must establish the same grid and square matrices before we index them.
    if (check.delta_s_max && errors.empty()) {
        double peak = 0;
        for (std::size_t k = 0; k < fine.samples.size(); ++k) {
            const auto& a = coarse.samples[k].s;
            const auto& b = fine.samples[k].s;
            for (std::size_t i = 0; i < a.size(); ++i)
                for (std::size_t j = 0; j < a.size(); ++j)
                    peak = std::max(peak, std::abs(a[i][j] - b[i][j]));
        }
        report.max_delta_s = peak;
        if (peak > *check.delta_s_max)
            errors.push_back("maximum delta S " + number(peak) + " > " + number(check.delta_s_max));
    }
    const double tolerance = check.relative_tolerance;
    if (!coarse.metric || !fine.metric || !std::isfinite(*coarse.metric) || !std::isfinite(*fine.metric)) return;
    const double a = *coarse.metric, b = *fine.metric;
    if (a == b) report.relative_delta = 0;
    else if (b != 0) {
        const double delta = std::abs(a - b) / std::abs(b);
        if (std::isfinite(delta)) report.relative_delta = delta;
    }
    if (!report.relative_delta) errors.emplace_back("undefined relative delta against fine metric");
    else if (*report.relative_delta > tolerance)
        errors.push_back("relative delta " + number(report.relative_delta) + " > " + number(tolerance));
}

struct Level {
    std::optional<Em3dRun> run;
    Audit audit;
};

void write_level(std::ostream& out, const Level& level) {
    if (!level.run) {
        out << "null";
        return;
    }
    const auto& r = *level.run;
    out << "{\"solver_version\":" << quote(r.solver_version)
        << ",\"threads\":" << r.threads << ",\"runtime_s\":" << number(r.runtime_s)
        << ",\"elements\":" << r.elements << ",\"invalid_elements\":"
        << (r.invalid_elements ? std::to_string(*r.invalid_elements) : "null")
        << ",\"metric\":" << number(r.metric)
        << ",\"min_dc_resistance_ohm\":" << number(r.min_dc_resistance_ohm)
        << ",\"end_energy_fraction\":" << number(level.audit.end_energy_fraction)
        << ",\"max_sigma_upper\":" << number(level.audit.sigma_upper)
        << ",\"max_reciprocity_error\":" << number(level.audit.reciprocity_error)
        << ",\"ports\":[";
    for (std::size_t i = 0; i < r.ports.size(); ++i) {
        if (i) out << ',';
        out << "{\"name\":" << quote(r.ports[i].name) << ",\"ohm\":" << number(r.ports[i].ohm) << '}';
    }
    out << "],\"frequencies_hz\":[";
    for (std::size_t i = 0; i < r.samples.size(); ++i) {
        if (i) out << ',';
        out << number(r.samples[i].hz);
    }
    out << "]}";
}

void render(Em3dVerification& report, const Em3dCheck& check, std::string_view package,
            const Level& coarse, const Level& fine) {
    report.verdict = report.diagnostics.empty() ? "pass" : "unresolved";
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << "{\"schema\":\"kr.em3d.verify\",\"schema_version\":1,\"verdict\":" << quote(report.verdict)
         << ",\"cutout_sha256\":" << (package.empty() ? "null" : quote(input_sha256(package)))
         << ",\"metric\":" << quote(check.metric)
         << ",\"relative_tolerance\":" << number(check.relative_tolerance)
         << ",\"scattering_tolerance\":" << number(check.scattering_tolerance)
         << ",\"max_end_energy_fraction\":" << number(check.max_end_energy_fraction);
    if (check.delta_s_max)
        json << ",\"delta_s_max\":" << number(check.delta_s_max)
             << ",\"max_delta_s\":" << number(report.max_delta_s);
    json << ",\"relative_delta\":" << number(report.relative_delta) << ",\"coarse\":";
    write_level(json, coarse);
    json << ",\"fine\":";
    write_level(json, fine);
    json << ",\"diagnostics\":[";
    std::ostringstream html;
    html.imbue(std::locale::classic());
    html << "<!doctype html><meta charset=\"utf-8\"><title>3D EM verification</title>\n"
         << "<h1>" << escape_html(check.metric) << " &mdash; " << report.verdict << "</h1>\n"
         << "<p>Relative delta " << number(report.relative_delta) << " (limit "
         << number(check.relative_tolerance) << ")</p>\n<ul>\n";
    for (std::size_t i = 0; i < report.diagnostics.size(); ++i) {
        if (i) json << ',';
        json << quote(report.diagnostics[i]);
        html << "<li>" << escape_html(report.diagnostics[i]) << "</li>\n";
    }
    json << "]}\n";
    report.json = json.str();
    html << "</ul>\n<details><summary>Run data</summary><pre>" << escape_html(report.json) << "</pre></details>\n";
    report.html = html.str();
}

void check_limits(const Em3dCheck& check, Errors& errors) {
    if (blank(check.metric)) errors.emplace_back("missing target metric");
    if (!nonnegative(check.relative_tolerance)) errors.emplace_back("invalid relative tolerance");
    if (!nonnegative(check.scattering_tolerance) || check.scattering_tolerance >= 1)
        errors.emplace_back("invalid scattering tolerance");
    if (check.max_end_energy_fraction &&
        (!nonnegative(*check.max_end_energy_fraction) || *check.max_end_energy_fraction >= 1))
        errors.emplace_back("invalid end-energy limit");
    if (check.delta_s_max && (!nonnegative(*check.delta_s_max) || *check.delta_s_max >= 1))
        errors.emplace_back("invalid delta S limit");
}

}  // namespace

double verify_em3d_sample(const Em3dSample& sample, std::size_t ports, double tol) {
    if (!ports || !nonnegative(sample.hz) || !nonnegative(tol) || tol >= 1)
        throw std::invalid_argument("Invalid S parameter audit");
    Audit audit;
    Errors errors;
    check_sample(sample, ports, tol, "", audit, errors);
    if (!errors.empty()) throw std::invalid_argument(errors.front());
    return audit.sigma_upper.value();
}

std::vector<std::string> audit_em3d_run(const Em3dRun& run, const Em3dCheck& check,
                                        const std::vector<std::string>& ports) {
    Errors errors;
    check_limits(check, errors);
    if (ports.empty()) errors.emplace_back("missing cutout ports");
    if (errors.empty()) check_run(run, check, ports, "", errors);
    return errors;
}

Em3dVerification verify_em3d(std::string_view kicad_pcb, const Em3dCutout& cutout,
                             Em3dCheck check, const Em3dSolver& solve) {
    Em3dVerification report;
    auto& errors = report.diagnostics;
    Level coarse, fine;
    std::string package;
    check_limits(check, errors);
    if (!solve) errors.emplace_back("missing solver");
    std::string stage = "cutout: ";
    try {
        if (errors.empty()) {
            package = export_em3d_cutout(kicad_pcb, cutout);
            std::vector<std::string> ports;
            for (const auto& port : cutout.ports) ports.push_back(port.name);
            stage = "coarse: ";
            coarse.run = solve(package, Em3dMesh::coarse, check);
            coarse.audit = check_run(*coarse.run, check, ports, stage, errors);
            stage = "fine: ";
            fine.run = solve(package, Em3dMesh::fine, check);
            fine.audit = check_run(*fine.run, check, ports, stage, errors);
            compare(*coarse.run, *fine.run, check, report);
        }
    } catch (const std::invalid_argument& e) {
        errors.push_back(stage + e.what());
    } catch (const std::runtime_error& e) {
        errors.push_back(stage + e.what());
    }
    render(report, check, package, coarse, fine);
    return report;
}

}  // namespace kr
