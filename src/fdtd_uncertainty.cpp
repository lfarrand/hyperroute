// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_uncertainty.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using Complex = std::complex<double>;
using Trace = std::vector<Complex>;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double x) { return std::isfinite(x) && x > 0; }

void check_grid(const RfSample& sample, const std::vector<std::array<RfSample, 2>>& prior) {
    const auto& axes = sample.axes;
    const auto& base = prior.empty() ? sample : prior.front()[0];
    require(axes.launch == base.axes.launch, "Changed physical launch");
    require(axes.cpml == base.axes.cpml, "Changed absorber depth");
    const double growth = sample.recorded.grid.air_um - base.recorded.grid.air_um;
    const std::array current{&axes.x, &axes.y, &axes.z};
    const std::array original{&base.axes.x, &base.axes.y, &base.axes.z};
    for (std::size_t d = 0; d < current.size(); ++d) {
        const auto& v = *current[d];
        const auto& ref = *original[d];
        require(v.size() >= 4 && axes.cpml[d] > 0 && axes.cpml[d] <= (v.size() - 2) / 2 &&
                !axes.magnetic_symmetry[d], "Invalid absorbing boundary");
        for (std::size_t k = 1; k < v.size(); ++k)
            require(positive(v[k] - v[k-1]), "Invalid mesh spacing");
        // FieldMesh adds the specified air margin to both ends of each axis.
        require(std::abs(ref.front() - v.front() - growth) <= 1e-6 &&
                std::abs(v.back() - ref.back() - growth) <= 1e-6, "Changed physical box");
    }
    if (prior.size() == 5) {
        require(axes == prior[2][0].axes, "Changed grid in decay test");
        return;
    }
    for (const auto& pair : prior) {
        const auto& old = pair[0].axes;
        require(axes.x != old.x || axes.y != old.y || axes.z != old.z, "Reused mesh coordinates");
    }
    if (sample.recorded.grid.shift_cells != 0)
        require(axes.z == prior[2][0].axes.z, "Shift changed vertical coordinates");
}

Trace simulation(const RfSample& sample, const RfRun& expected) {
    require(sample.recorded == expected, "Run differs from frozen study");
    const auto& s = expected.setup;
    const auto& r = sample.reflection;
    require(r.converged && positive(r.dt) && r.dt == sample.axes.dt && r.z0 == s.z0 && r.band.model == s.loss &&
            r.band.low_hz == s.low_hz && r.band.high_hz == s.high_hz &&
            r.bins.size() == s.hz.size(), "Invalid reflection or changed band");
    Trace result;
    for (const auto& b : r.bins) {
        require(b.hz == s.hz[result.size()] && b.state == FdtdBinState::valid &&
                positive(b.incident_w) && b.s11 && std::abs(*b.s11) <= 1 + 1e-6,
                "Invalid S11 bin or changed sweep");
        result.push_back(*b.s11);
    }
    return result;
}

std::string upper(std::string s) {
    for (auto& c : s) c = std::toupper(c, std::locale::classic());
    return s;
}

// Require an explicit option line. Do not guess units, reference impedance,
// or missing S parameters. A two-port record can continue on another line.
Trace decode(const VnaCapture& capture, const RfSetup& setup, const RfCoupon& coupon) {
    require(capture.read_error.empty(), capture.read_error.c_str());
    const auto& m = capture.metadata;
    require(m.coupon == coupon, "Swapped or mismatched coupon");
    require(m.calibration_id == setup.calibration_id && m.open && m.shorted && m.load,
            "Wrong or incomplete SOL calibration");
    require(m.fixture_removed && m.plane == setup.plane && m.plane_um == setup.plane_um,
            "Shifted reference plane or fixture still present");
    require(!m.cable.empty() && std::isfinite(m.bound_s11) && m.bound_s11 >= 0 &&
            std::isfinite(m.bound_hz) && m.bound_hz >= 0, "Missing cable tag or invalid uncertainty");
    const auto ext = upper(capture.path.extension().string());
    require(ext == ".S1P" || ext == ".S2P", "Expected .s1p or .s2p");
    const std::size_t width = ext == ".S1P" ? 3 : 9;
    std::istringstream file(capture.raw);
    std::string line, format;
    double scale = 0;
    std::vector<double> row;
    Trace trace;
    while (std::getline(file, line)) {
        if (const auto pos = line.find('!'); pos != std::string::npos) line.erase(pos);
        std::istringstream in(upper(line));
        in.imbue(std::locale::classic());
        if ((in >> std::ws).eof()) continue;
        if (in.peek() == '#') {
            char hash;
            std::string unit, type, r, extra;
            double z0;
            require(!scale && (in >> hash >> unit >> type >> format >> r >> z0) &&
                    !(in >> extra) && type == "S" && r == "R" && z0 == setup.z0 &&
                    (format == "RI" || format == "MA" || format == "DB"),
                    "Invalid Touchstone options or reference impedance");
            scale = unit == "HZ" ? 1 : unit == "KHZ" ? 1e3 : unit == "MHZ" ? 1e6 :
                    unit == "GHZ" ? 1e9 : 0;
            require(scale != 0, "Unknown frequency unit");
            continue;
        }
        require(scale != 0, "Missing Touchstone options");
        while (!(in >> std::ws).eof()) {
            double value;
            require((in >> value) && std::isfinite(value) && row.size() < width,
                    "Malformed Touchstone record");
            row.push_back(value);
        }
        require(row.size() == width || (width == 9 && row.size() % 2 == 1),
                "Split Touchstone parameter");
        if (row.size() != width) continue;
        require(trace.size() < setup.hz.size() &&
                std::abs(row[0] * scale - setup.hz[trace.size()]) <=
                    1e-14 * setup.hz[trace.size()], "Changed VNA sweep");
        for (std::size_t i = 1; i < width; i += 2) {
            Complex z(row[i], row[i + 1]);
            if (format != "RI") {
                const double a = format == "DB" ? std::pow(10., row[i] / 20) : row[i];
                require(a >= 0, "Negative magnitude");
                z = std::polar(a, row[i + 1] * (std::numbers::pi / 180));
            }
            require(std::isfinite(std::abs(z)), "Non-finite S parameter");
            if (i == 1) {
                require(std::abs(z) <= 1 + m.bound_s11, "Non-passive coupon reflection");
                trace.push_back(z);
            }
        }
        row.clear();
    }
    require(row.empty() && trace.size() == setup.hz.size(), "Incomplete VNA sweep");
    return trace;
}

double distance(const Trace& a, const Trace& b) {
    double peak = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        peak = std::max(peak, std::abs(a[i] - b[i]));
    return peak;
}

struct Dip {
    double hz, half_bin;
};

Dip resonance(const Trace& trace, const RfSetup& setup) {
    const auto it = std::min_element(trace.begin(), trace.end(), [](Complex a, Complex b) {
        return std::abs(a) < std::abs(b);
    });
    const auto i = static_cast<std::size_t>(it - trace.begin());
    require(i > 0 && i + 1 < trace.size() &&
            std::count_if(trace.begin(), trace.end(), [&](Complex z) {
                return std::abs(z) == std::abs(*it);
            }) == 1, "No unique interior resonance");
    const auto& f = setup.hz;
    return {f[i], 0.5 * std::max(f[i] - f[i-1], f[i+1] - f[i])};
}

MeshUncertainty summarize(const std::array<Trace, 6>& traces, const RfSetup& setup) {
    MeshUncertainty report;
    std::array<Dip, 6> dips;
    report.low_hz = setup.high_hz;
    const auto& limits = setup.limits;
    bool resolved = true;
    for (std::size_t i = 0; i < traces.size(); ++i) {
        const auto dip = dips[i] = resonance(traces[i], setup);
        report.low_hz = std::min(report.low_hz, dip.hz - dip.half_bin);
        report.high_hz = std::max(report.high_hz, dip.hz + dip.half_bin);
        resolved &= 2 * dip.half_bin <= limits.resonance_fraction * dip.hz;
        for (std::size_t j = 0; j < i; ++j) {
            const double delta = distance(traces[i], traces[j]);
            report.spread.max_complex_s11 = std::max(report.spread.max_complex_s11, delta);
            const double shift = dip.hz - dips[j].hz;
            report.spread.resonance_shift_hz = std::max(report.spread.resonance_shift_hz, std::abs(shift));
            if (i == 2 && j == 1) report.last_refinement = {delta, shift};
        }
    }
    report.claim = resolved && report.last_refinement.max_complex_s11 <= limits.complex_s11 &&
                   std::abs(report.last_refinement.resonance_shift_hz) <= limits.resonance_fraction * dips[1].hz;
    return report;
}

HardwareUncertainty measure(std::vector<VnaCapture> captures, const Trace& fine,
                            const RfSetup& setup, const RfCoupon& coupon) {
    HardwareUncertainty report;
    report.captures = std::move(captures);
    const auto& limits = setup.limits;
    const auto predicted = resonance(fine, setup);
    std::vector<Trace> traces;
    try {
        for (const auto& capture : report.captures) {
            traces.push_back(decode(capture, setup, coupon));
            report.cable_moved |= capture.metadata.cable != report.captures.front().metadata.cable;
        }
        require(traces.size() >= 2, "Need at least two VNA captures");
        std::vector<Dip> dips;
        for (const auto& t : traces) dips.push_back(resonance(t, setup));
        for (std::size_t i = 0; i < traces.size(); ++i) {
            for (std::size_t j = 0; j < i; ++j)
                report.repeat_spread = std::max(report.repeat_spread, distance(traces[i], traces[j]));
        }
        for (std::size_t k = 0; k < fine.size(); ++k) {
            Complex mean{};
            for (const auto& t : traces) mean += t[k] / double(traces.size());
            double sum = 0;
            for (const auto& t : traces) sum += std::norm(t[k] - mean);
            report.max_sample_variance = std::max(report.max_sample_variance, sum / (traces.size() - 1));
        }
        if (report.repeat_spread > limits.repeat_s11) {
            report.state = VnaState::rejected;
            report.reason = report.cable_moved ? "Cable movement exceeds repeat limit" :
                                                "Repeat limit exceeded";
            return report;
        }
        bool pass = true;
        for (std::size_t i = 0; i < traces.size(); ++i) {
            const auto dip = dips[i];
            const auto& m = report.captures[i].metadata;
            const double delta = distance(fine, traces[i]), shift = dip.hz - predicted.hz;
            report.error.push_back({delta, shift});
            const double tolerance = limits.resonance_fraction * predicted.hz;
            require(dip.half_bin + predicted.half_bin <= tolerance, "Insufficient frequency resolution");
            const RfError upper{delta + m.bound_s11,
                                std::abs(shift) + m.bound_hz + dip.half_bin + predicted.half_bin};
            report.upper_bound.push_back(upper);
            pass &= upper.max_complex_s11 <= limits.complex_s11 && upper.resonance_shift_hz <= tolerance;
        }
        report.state = pass ? VnaState::within_limits : VnaState::outside_limits;
    } catch (const std::invalid_argument& e) {
        report.reason = e.what();
        report.error.clear();
        report.upper_bound.clear();
    }
    return report;
}
}  // namespace

RfSample RfSample::record(const RfRun& run, const FieldMeshRequest& input, const FieldMesh& mesh,
                          const FdtdRequest& request, const FdtdPort& port, FdtdReflection result) {
    const auto& s = run.setup;
    const auto& g = run.grid;
    require(mesh.pass && input.pitch == g.pitch_um && input.air == g.air_um &&
            input.shift.x == g.shift_cells && input.shift.y == g.shift_cells &&
            input.duration_s == g.duration_s, "Changed mesh settings");
    const bool x = port.direction == FdtdDirection::positive_x || port.direction == FdtdDirection::negative_x;
    const auto& axis = x ? mesh.x : mesh.y;
    require(port.direction == s.direction && port.plane < axis.size() && axis[port.plane] == s.plane_um,
            "Shifted simulation reference plane");
    require(port.signal.z < port.ground.z && port.ground.z < mesh.z.size() &&
            port.signal.conductor != port.ground.conductor && !port.strips.empty() &&
            result.blocked.empty(), "Invalid or blocked launch");
    RfLaunch launch{port.signal.conductor, port.ground.conductor,
                    mesh.z[port.signal.z], mesh.z[port.ground.z], {}};
    const auto& transverse = x ? mesh.y : mesh.x;
    for (auto node : port.strips) {
        require(node < transverse.size(), "Invalid strip");
        launch.strips_um.push_back(transverse[node]);
    }
    require(port.load.ohms == s.load_ohms && port.load.henry == s.load_henry &&
            port.load.farad == s.load_farad && port.pulse_sigma_hz == s.pulse_sigma_hz && port.z0 == s.z0 &&
            port.band.low_hz == s.low_hz && port.band.high_hz == s.high_hz &&
            port.band.model == s.loss && port.frequencies_hz == s.hz, "Changed excitation or sweep");
    require(positive(result.dt) && (!request.dt || request.dt == result.dt) &&
            request.steps <= request.step_limit && request.steps == std::ceil(g.duration_s / result.dt),
            "Changed decay duration");
    return {run, {mesh.x, mesh.y, mesh.z, request.cpml, request.magnetic_symmetry, result.dt, std::move(launch)},
            std::move(result)};
}

VnaCapture VnaCapture::read(const std::filesystem::path& path, const VnaMetadata& metadata) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {path, metadata, {}, "Cannot open VNA capture"};
    std::ostringstream bytes;
    bytes << input.rdbuf();
    if (input.bad() || !bytes) return {path, metadata, bytes.str(), "Cannot read VNA capture"};
    return {path, metadata, bytes.str()};
}

RfStudy::RfStudy(std::array<RfCoupon, 2> coupons, RfSetup setup, std::array<double, 3> p,
                 std::array<double, 2> air, std::array<double, 2> time)
    : coupons_(std::move(coupons)), setup_(std::move(setup)),
      grids_{{{p[0], air[0], 0, time[0]}, {p[1], air[0], 0, time[0]}, {p[2], air[0], 0, time[0]},
              {p[2], air[1], 0, time[0]}, {p[2], air[0], 0.5, time[0]}, {p[2], air[0], 0, time[1]}}} {
    for (const auto& c : coupons_)
        require(!c.id.empty() && !c.geometry_hash.empty() && !c.launcher.empty() &&
                std::isfinite(c.length_m) && c.length_m >= 0, "Incomplete coupon identity");
    require(coupons_[0].id != coupons_[1].id && coupons_[0].geometry_hash != coupons_[1].geometry_hash &&
            coupons_[0].launcher == coupons_[1].launcher, "Mismatched launchers or duplicate coupon");
    const auto& s = setup_;
    require(!s.material_hash.empty() && !s.source_hash.empty() && !s.plane.empty() &&
            !s.calibration_id.empty() && std::isfinite(s.plane_um) && positive(s.z0) &&
            std::isfinite(s.pulse_sigma_hz) && s.pulse_sigma_hz >= 0, "Incomplete RF setup");
    for (double value : {s.load_ohms.value_or(0), s.load_henry, s.load_farad})
        require(std::isfinite(value) && value >= 0, "Invalid source load");
    require(positive(p[0]) && p[0] > p[1] && p[1] > p[2] && positive(p[2]) &&
            positive(air[0]) && positive(air[1]) && air[0] < air[1] &&
            positive(time[0]) && positive(time[1]) && time[0] < time[1], "Invalid study grids");
    const auto& l = s.limits;
    require(positive(l.complex_s11) && l.complex_s11 <= 0.02 &&
            positive(l.resonance_fraction) && l.resonance_fraction <= 0.01 &&
            positive(l.repeat_s11) && positive(l.max_step_hz), "Invalid RF limits");
    require(positive(s.low_hz) && positive(s.high_hz) && s.hz.size() >= 3 &&
            s.hz.front() >= s.low_hz && s.hz.back() <= s.high_hz, "Invalid RF sweep");
    for (std::size_t i = 1; i < s.hz.size(); ++i)
        require(s.hz[i] > s.hz[i-1] && s.hz[i] - s.hz[i-1] <= l.max_step_hz,
                "Non-increasing or insufficient frequency resolution");
}

RfReport RfStudy::compare(const RfSolver& solve, std::array<std::vector<VnaCapture>, 2> repeats) const {
    RfReport report;
    std::array<std::array<Trace, 6>, 2> traces;
    for (std::size_t i = 0; i < grids_.size(); ++i) {
        std::array<RfSample, 2> pair;
        for (std::size_t c = 0; c < 2; ++c) {
            const RfRun run{coupons_[c], setup_, grids_[i]};
            pair[c] = solve(run);
            traces[c][i] = simulation(pair[c], run);
        }
        require(pair[0].axes == pair[1].axes, "Unpaired grids");
        check_grid(pair[0], report.pairs);
        report.paired_change[i] = {distance(traces[0][i], traces[1][i]),
                                   resonance(traces[1][i], setup_).hz - resonance(traces[0][i], setup_).hz};
        report.pairs.push_back(std::move(pair));
    }
    for (std::size_t c = 0; c < 2; ++c) {
        report.numerical[c] = summarize(traces[c], setup_);
        report.hardware[c] = measure(std::move(repeats[c]), traces[c][2], setup_, coupons_[c]);
    }
    const auto& [a, b] = report.numerical;
    if (a.claim && b.claim) {
        if (a.high_hz < b.low_hz) report.lower_resonance = 0;
        if (b.high_hz < a.low_hz) report.lower_resonance = 1;
    }
    return report;
}

OpenLineDelay RfStudy::delay(const VnaCapture& short_line, const VnaCapture& long_line,
                            double max_delay_s) const {
    const auto a = decode(short_line, setup_, coupons_[0]);
    const auto b = decode(long_line, setup_, coupons_[1]);
    const double length = coupons_[1].length_m - coupons_[0].length_m;
    require(positive(coupons_[0].length_m) && positive(length) && positive(max_delay_s),
            "Swapped lengths or invalid delay bound");
    require(short_line.metadata.cable == long_line.metadata.cable, "Cable moved between open lines");
    // Unwrap the difference, not each launch. An open returns after two trips.
    // Fit a slope with a free intercept using centred running sums.
    double xmean = 0, ymean = 0, xx = 0, xy = 0, phase = 0, previous = 0;
    constexpr double turn = 2 * std::numbers::pi;
    for (std::size_t i = 0; i < a.size(); ++i) {
        require(std::abs(a[i]) > short_line.metadata.bound_s11 &&
                std::abs(b[i]) > long_line.metadata.bound_s11, "Undefined open-line phase");
        const double x = setup_.hz[i] - setup_.hz.front();
        const double angle = std::arg(b[i]) - std::arg(a[i]);
        if (i) {
            require((setup_.hz[i] - setup_.hz[i-1]) * max_delay_s < 0.25,
                    "Insufficient frequency resolution for delay");
            phase += std::remainder(angle - previous, turn);
        }
        previous = angle;
        const double dx = x - xmean;
        xmean += dx / (i + 1);
        ymean += (phase - ymean) / (i + 1);
        xx += dx * (x - xmean);
        xy += dx * (phase - ymean);
    }
    const double delay = -xy / xx / (2 * turn);
    require(positive(delay) && delay <= max_delay_s, "Swapped lines or inconsistent delay");
    return {delay, delay / length};
}

}  // namespace kr
