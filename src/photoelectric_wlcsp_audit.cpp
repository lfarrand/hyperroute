// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/photoelectric_wlcsp_audit.hpp"

#include <algorithm>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <string_view>

namespace kr::photoelectric {
namespace {

using Int = std::int64_t;
constexpr Int million = 1000000;

struct Missing {
    const char* reason;
};

void require(bool valid, const char* reason) {
    if (!valid) throw Missing{reason};
}

bool named(std::string_view id) {
    if (id.empty() || id == "?") return false;
    std::string lower;
    for (char c : id) {
        if (c < '!' || c > '~') return false;
        lower += c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }
    return lower != "unknown" && lower != "n/a" && lower != "unspecified";
}

bool within(Range r, Int low, Int high) {
    return low <= r.lo && r.lo <= r.hi && r.hi <= high;
}

bool valid(Box box, Int limit) {
    return within(box.x, -limit, limit) && within(box.y, -limit, limit);
}

Int add(Int a, Int b) {
    require(a <= std::numeric_limits<Int>::max() - b, "Exposure exceeds the supported range");
    return a + b;
}

Int multiply(Int a, Int b) {
    require(!b || a <= std::numeric_limits<Int>::max() / b, "Exposure exceeds the supported range");
    return a * b;
}

Range sum(Range a, Range b) {
    return {add(a.lo, b.lo), add(a.hi, b.hi)};
}

Range scale(Range a, Range ppm) {
    const Int upper = multiply(a.hi, ppm.hi);
    return {multiply(a.lo, ppm.lo) / million, upper / million + (upper % million != 0)};
}

Range integrate(Range power, Int duration) {
    return {multiply(power.lo, duration), multiply(power.hi, duration)};
}

// Bins use integer nm. Do not interpolate across gaps or extrapolate a visible measurement.
Range bounds(const std::vector<Bin>& curve, Range band, Int limit) {
    Int last = 0, next = band.lo;
    Range result{limit, 0};
    for (const auto& bin : curve) {
        require(within(bin.nm, last + 1, 1100) && within(bin.ppm, 0, limit), "Invalid measurement bin");
        last = bin.nm.hi;
        if (last < band.lo || bin.nm.lo > band.hi) continue;
        require(bin.nm.lo <= next, "Gap in spectral measurements");
        next = last + 1;
        result.lo = std::min(result.lo, bin.ppm.lo);
        result.hi = std::max(result.hi, bin.ppm.hi);
    }
    require(next > band.hi, "Missing spectral measurement");
    return result;
}

// For each axis, one intercept and one slope must meet all the selected openings.
// Eliminate the intercept by comparing each lower bound with every upper bound.
// Coordinate and depth limits keep the products below 4e15.
struct Fraction {
    Int n, d;
    bool operator<(Fraction b) const { return n * b.d < b.n * d; }
};

struct Slopes {
    Fraction low, high;
    explicit Slopes(Range slope) : low{slope.lo, 1}, high{slope.hi, 1} {}

    bool clip(Range a, Range b, Int dz) {
        if (!dz) return a.lo <= b.hi && b.lo <= a.hi;
        low = std::max(low, Fraction{b.lo - a.hi, dz});
        high = std::min(high, Fraction{b.hi - a.lo, dz});
        return !(high < low);
    }
};

struct Gate {
    Int distance;
    Box box;
};

Range expand(Range a, Int tolerance) {
    return {a.lo - tolerance, a.hi + tolerance};
}

bool covers(Range opening, Range origin, Range slope, Int distance, Int tolerance) {
    return opening.lo + tolerance <= origin.lo + distance * slope.lo &&
           opening.hi - tolerance >= origin.hi + distance * slope.hi;
}

const Plane& plane_at(const Path& path, std::size_t index) {
    return path.planes[path.reverse ? path.planes.size() - index - 1 : index];
}

Int travel(const Path& path, const Plane& plane) {
    return path.reverse ? path.depth_um - plane.z_um : plane.z_um;
}

struct Trace {
    const Path& path;
    Box die;
    std::vector<Gate> gates;
    int remaining = 100000;

    bool reaches(std::size_t index, Slopes x, Slopes y) {
        if (index == path.planes.size()) return fits({path.depth_um, die}, x, y);
        const auto& plane = plane_at(path, index);
        for (auto box : plane.openings_nm) {
            require(remaining-- > 0, "Too many opening combinations");
            Gate next{travel(path, plane), {expand(box.x, plane.alignment_nm), expand(box.y, plane.alignment_nm)}};
            auto sx = x, sy = y;
            if (!fits(next, sx, sy)) continue;
            gates.push_back(next);
            if (reaches(index + 1, sx, sy)) return true;
            gates.pop_back();
        }
        return false;
    }

    bool fits(Gate next, Slopes& x, Slopes& y) const {
        for (const auto& gate : gates) {
            const Int dz = next.distance - gate.distance;
            if (!x.clip(gate.box.x, next.box.x, dz) || !y.clip(gate.box.y, next.box.y, dz)) return false;
        }
        return true;
    }

    // Only credit the lower bound if the full bundle clears each stop at all offsets.
    bool full(Box box, Int distance, Int tolerance) const {
        return covers(box.x, path.origin_nm.x, path.slope_nm_per_um.x, distance, tolerance) &&
               covers(box.y, path.origin_nm.y, path.slope_nm_per_um.y, distance, tolerance);
    }

    bool all_reach() const {
        for (const auto& p : path.planes) {
            if (!std::any_of(p.openings_nm.begin(), p.openings_nm.end(),
                             [&](Box b) { return full(b, travel(path, p), p.alignment_nm); })) return false;
        }
        return full(die, path.depth_um, 0);
    }
};

constexpr Int coordinate_limit = 1000000000;

void validate(const Path& path) {
    using enum PlaneKind;
    require(path.bounded && named(path.id) && path.depth_um > 0 && path.depth_um <= million &&
            valid(path.origin_nm, coordinate_limit) && valid(path.slope_nm_per_um, million) &&
            path.planes.size() <= 128, "Unbounded ray bundle");
    Int previous = 0;
    std::set<std::string> ids;
    // The stack runs from the first mask to the last mask. A dielectric separates copper layers.
    PlaneKind expected = Mask;
    bool core = false, complete = false;
    for (const auto& p : path.planes) {
        require(named(p.id) && ids.insert(p.id).second && previous <= p.z_um && p.z_um <= path.depth_um &&
                p.alignment_nm >= 0 && p.alignment_nm <= coordinate_limit && p.kind >= Aperture &&
                p.kind <= Diffuse, "Invalid optical plane");
        previous = p.z_um;
        for (auto b : p.openings_nm) require(valid(b, coordinate_limit), "Invalid opening");
        if (p.kind == Copper || p.kind == Aperture)
            require(p.transfer.empty(), "Unexpected aperture transfer");
        if (p.kind == Mask || p.kind == Copper || p.kind == Fr4) {
            require(path.through_board && !complete, "Unexpected board layer");
            if (p.kind == Mask && expected == Fr4 && core) {
                complete = true;
            } else {
                require(p.kind == expected, "Missing board layer");
                core = core || p.kind == Fr4;
                expected = p.kind == Copper ? Fr4 : Copper;
            }
        } else {
            require(expected == Mask || complete, "Interrupted board stack");
        }
    }
    require(path.through_board == complete, "Incomplete board stack");
}

void validate(const Experiment& e, const Calibration& c) {
    const auto& t = e.target;
    const auto& pulse = e.pulse;
    require(t == c.target && named(t.reference) && named(t.region) && named(t.package_revision) &&
            named(t.silicon_revision) && valid(t.die_nm, coordinate_limit) &&
            t.die_nm.x.lo < t.die_nm.x.hi && t.die_nm.y.lo < t.die_nm.y.hi &&
            (t.package == Package::Wlcsp || t.package == Package::BareDie) &&
            t.state >= State::Advertising && t.state <= State::DeepSleep, "Unknown or unmatched target");
    require(pulse == c.pulse && named(pulse.source) && pulse.start_us >= 0 && pulse.duration_us > 0 &&
            pulse.start_us <= std::numeric_limits<Int>::max() - pulse.duration_us && !pulse.bands_nm.empty(), "Unknown or unmatched pulse");
    Int last = 0;
    for (auto band : pulse.bands_nm) {
        require(within(band, last + 1, 1100), "Invalid source spectrum");
        last = band.hi;
    }
    require(c.observable >= Observable::Reset && c.observable <= Observable::ClockGlitch &&
            (c.observable != Observable::LostAdvertising || t.state == State::Advertising) && c.trip_ac > 0,
            "Missing susceptibility threshold");
    require(e.all_paths_bounded && !e.paths.empty(), "Unbounded optical paths");
}

Exposure expose(const Experiment& e, const Calibration& c, const Path& path, Range& current) {
    validate(path);
    const auto& measured = c.measured_slope_nm_per_um;
    require(within(path.slope_nm_per_um.x, measured.x.lo, measured.x.hi) &&
            within(path.slope_nm_per_um.y, measured.y.lo, measured.y.hi),
            "Ray angle outside the calibration");
    require(path.incident_nw_cm2.size() == e.pulse.bands_nm.size(), "Missing incident irradiance");
    Trace trace{path, e.target.die_nm, {{0, path.origin_nm}}};
    const bool possible = trace.reaches(0, Slopes(path.slope_nm_per_um.x), Slopes(path.slope_nm_per_um.y));
    const bool full = possible && trace.all_reach();
    Range irradiance;
    for (std::size_t i = 0; i < e.pulse.bands_nm.size(); ++i) {
        const Range band = e.pulse.bands_nm[i];
        Range light = path.incident_nw_cm2[i];
        require(light.lo >= 0 && light.lo <= light.hi, "Invalid incident irradiance");
        if (!possible) light.hi = 0;
        if (!full) light.lo = 0;
        for (std::size_t j = 0; j < path.planes.size(); ++j) {
            const auto& p = plane_at(path, j);
            if (p.kind != PlaneKind::Copper && p.kind != PlaneKind::Aperture)
                light = scale(light, bounds(p.transfer, band, million));
        }
        irradiance = sum(irradiance, light);
        current = sum(current, scale(light, bounds(c.response, band, std::numeric_limits<Int>::max())));
    }
    return {irradiance, integrate(irradiance, e.pulse.duration_us)};
}

bool confirms(const Trial& t, Observable observable) {
    const auto& on = t.light_on;
    const auto& off = t.light_off;
    const auto& blocked = t.opaque_baffle;
    if (!t.blinded || !t.thermal_control || t.current_noise_na < 0 || t.max_temperature_delta_mc < 0) return false;
    Int low = std::numeric_limits<int>::max(), high = std::numeric_limits<int>::min();
    for (const auto* r : {&on, &off, &blocked}) {
        if (!r->temperature_mc || r->current_na < 0 || r->resets < 0 || r->packets < 0 || r->clock_glitches < 0)
            return false;
        low = std::min<Int>(low, *r->temperature_mc);
        high = std::max<Int>(high, *r->temperature_mc);
    }
    if (high - low > t.max_temperature_delta_mc) return false;
    switch (observable) {
    case Observable::Reset: return on.resets > 0 && off.resets == 0 && blocked.resets == 0;
    case Observable::ClockGlitch:
        return on.clock_glitches > 0 && off.clock_glitches == 0 && blocked.clock_glitches == 0;
    case Observable::LostAdvertising: return on.packets == 0 && off.packets > 0 && blocked.packets > 0;
    case Observable::LeakageCurrent:
        return on.current_na - std::max(off.current_na, blocked.current_na) > t.current_noise_na &&
               std::abs(off.current_na - blocked.current_na) <= t.current_noise_na;
    default: return false;
    }
}

} // namespace

Report audit(const Experiment& e, const Calibration& c, const std::optional<Trial>& trial) {
    Report report;
    try {
        validate(e, c);
        Range current;
        std::set<std::string> ids;
        for (const auto& path : e.paths) {
            require(ids.insert(path.id).second, "Duplicate path");
            const auto exposure = expose(e, c, path, current);
            report.paths.push_back(exposure);
            report.total.irradiance_nw_cm2 = sum(report.total.irradiance_nw_cm2, exposure.irradiance_nw_cm2);
        }
        report.total.dose_fj_cm2 = integrate(report.total.irradiance_nw_cm2, e.pulse.duration_us);
        const Range charge = integrate(current, e.pulse.duration_us);
        report.geometry = e;
        report.trial = trial;
        if (trial && (trial->experiment != e || !confirms(*trial, c.observable) || charge.hi < c.trip_ac)) {
            report.verdict = Verdict::GeometryOnly;
            report.reason = "Trial does not isolate the calibrated response";
            return report;
        }
        report.calibration = c;
        report.photocurrent_pa = current;
        report.charge_ac = charge;
        if (charge.hi < c.trip_ac) {
            report.verdict = Verdict::BelowThreshold;
        } else {
            report.verdict = charge.lo >= c.trip_ac ? Verdict::Predicted : Verdict::Possible;
            report.fault = c.observable;
            report.interventions = {"Opaque baffle", "Opaque underfill or glob-top"};
            if (std::any_of(e.paths.begin(), e.paths.end(), [](const Path& p) { return p.through_board; }))
                report.interventions.emplace_back("Copper shadow pour");
            if (e.pulse.bands_nm.back().hi >= 700) report.interventions.emplace_back("NIR-blocking window");
        }
        return report;
    } catch (Missing missing) {
        Report incomplete;
        incomplete.reason = missing.reason;
        return incomplete;
    }
}

namespace {

std::ostream& operator<<(std::ostream& out, Range range) {
    return out << '[' << range.lo << ',' << range.hi << ']';
}

std::ostream& operator<<(std::ostream& out, Box box) {
    return out << "{\"x\":" << box.x << ",\"y\":" << box.y << '}';
}

std::ostream& operator<<(std::ostream& out, Bin bin) {
    return out << "{\"nm\":" << bin.nm << ",\"ppm\":" << bin.ppm << '}';
}

template<class T>
void array(std::ostream& out, const std::vector<T>& items, auto write) {
    out << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) out << ',';
        write(item);
        first = false;
    }
    out << ']';
}

void write_reading(std::ostream& out, const Reading& r) {
    out << "{\"current_na\":" << r.current_na << ",\"resets\":" << r.resets
        << ",\"packets\":" << r.packets << ",\"clock_glitches\":" << r.clock_glitches << ",\"temperature_mc\":";
    if (r.temperature_mc) out << *r.temperature_mc;
    else out << "null";
    out << '}';
}

void write_exposure(std::ostream& out, Exposure e) {
    out << "{\"irradiance_nw_cm2\":" << e.irradiance_nw_cm2 << ",\"dose_fj_cm2\":" << e.dose_fj_cm2 << '}';
}

} // namespace

std::string Report::json() const {
    static constexpr const char* verdicts[]{"Incomplete", "GeometryOnly", "BelowThreshold", "Possible", "Predicted"};
    static constexpr const char* states[]{"Unknown", "Advertising", "DirectTestMode", "DeepSleep"};
    static constexpr const char* faults[]{"Unknown", "Reset", "LeakageCurrent", "LostAdvertising", "ClockGlitch"};
    static constexpr const char* kinds[]{"Unknown", "Aperture", "Seam", "LightPipe", "Window", "Mask", "Copper",
                                         "Fr4", "Specular", "Diffuse"};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"verdict\":\"" << verdicts[static_cast<int>(verdict)]
        << "\",\"reason\":" << std::quoted(reason);
    if (!geometry) return out.str() + "}";
    const auto& target = geometry->target;
    const auto& pulse = geometry->pulse;
    const auto emit = [&](const auto& value) { out << value; };
    out << ",\"reference\":" << std::quoted(target.reference) << ",\"region\":" << std::quoted(target.region)
        << ",\"package\":\"" << (target.package == Package::Wlcsp ? "WLCSP" : "BareDie")
        << "\",\"package_revision\":" << std::quoted(target.package_revision)
        << ",\"silicon_revision\":" << std::quoted(target.silicon_revision)
        << ",\"state\":\"" << states[static_cast<int>(target.state)] << "\",\"die_nm\":" << target.die_nm
        << ",\"source\":" << std::quoted(pulse.source) << ",\"start_us\":" << pulse.start_us
        << ",\"duration_us\":" << pulse.duration_us << ",\"bands_nm\":";
    array(out, pulse.bands_nm, emit);
    out << ",\"paths\":";
    std::size_t index = 0;
    array(out, geometry->paths, [&](const Path& p) {
        out << "{\"id\":" << std::quoted(p.id) << ",\"depth_um\":" << p.depth_um << ",\"reverse\":" << p.reverse
            << ",\"through_board\":" << p.through_board << ",\"origin_nm\":" << p.origin_nm
            << ",\"slope_nm_per_um\":" << p.slope_nm_per_um << ",\"incident_nw_cm2\":";
        array(out, p.incident_nw_cm2, emit);
        out << ",\"planes\":";
        array(out, p.planes, [&](const Plane& plane) {
            out << "{\"id\":" << std::quoted(plane.id) << ",\"kind\":\"" << kinds[static_cast<int>(plane.kind)]
                << "\",\"z_um\":" << plane.z_um << ",\"alignment_nm\":" << plane.alignment_nm << ",\"openings_nm\":";
            array(out, plane.openings_nm, emit);
            out << ",\"transfer\":";
            array(out, plane.transfer, emit);
            out << '}';
        });
        out << ",\"exposure\":";
        write_exposure(out, paths.at(index++));
        out << '}';
    });
    out << ",\"total\":";
    write_exposure(out, total);
    if (trial) {
        out << ",\"trial\":{\"matched\":" << (trial->experiment == *geometry) << ",\"blinded\":" << trial->blinded
            << ",\"thermal_control\":" << trial->thermal_control
            << ",\"max_temperature_delta_mc\":" << trial->max_temperature_delta_mc
            << ",\"current_noise_na\":" << trial->current_noise_na << ",\"light_on\":";
        write_reading(out, trial->light_on);
        out << ",\"light_off\":";
        write_reading(out, trial->light_off);
        out << ",\"opaque_baffle\":";
        write_reading(out, trial->opaque_baffle);
        out << '}';
    }
    if (calibration) {
        out << ",\"measured_slope_nm_per_um\":" << calibration->measured_slope_nm_per_um
            << ",\"observable\":\"" << faults[static_cast<int>(calibration->observable)] << "\",\"response\":";
        array(out, calibration->response, emit);
        out << ",\"trip_ac\":" << calibration->trip_ac << ",\"photocurrent_pa\":" << photocurrent_pa.value()
            << ",\"charge_ac\":" << charge_ac.value();
    }
    if (fault) out << ",\"fault\":\"" << faults[static_cast<int>(*fault)] << '"';
    out << ",\"interventions\":";
    array(out, interventions, [&](const auto& action) { out << std::quoted(action); });
    return out.str() + "}";
}

} // namespace kr::photoelectric
