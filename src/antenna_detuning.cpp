// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_detuning.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double value) { return value > 0 && std::isfinite(value); }

bool identifier(std::string_view id) {
    return !id.empty() && id.find_first_not_of(
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == id.npos;
}

// The board contract has no volume extension point. Keep its exact bytes in
// a separate file and bind the host manifest to those bytes.
constexpr std::array hosts{"FreeSpace", "InEnclosure", "OnTable", "HandGrip", "HeadNextToEar", "PocketWear"};
constexpr std::array parts{"ABS", "PC", "PA6-GF30", "FR4", "glass", "table", "LiPo", "LCD-frame",
                           "OLED-frame", "USB-cable", "coax", "bezel", "seam", "bond", "tissue"};

void volume(std::ostream& out, const HostVolume& v, const std::vector<double>& grid) {
    const auto part = static_cast<std::size_t>(v.part);
    require(part < parts.size() && identifier(v.id), "Invalid volume name or part");
    for (int i = 0; i < 3; ++i)
        require(v.low_nm[i] < v.high_nm[i], "Empty or reversed volume");
    out << "{\"id\":\"" << v.id << "\",\"part\":\"" << parts[part]
        << "\",\"low_nm\":[" << v.low_nm[0] << ',' << v.low_nm[1] << ',' << v.low_nm[2]
        << "],\"high_nm\":[" << v.high_nm[0] << ',' << v.high_nm[1] << ',' << v.high_nm[2] << ']';
    if (v.part <= HostPart::Table) {
        require(v.tissue.empty() && v.er_bound >= 0 && v.tan_d_bound >= 0 &&
                positive(v.er - v.er_bound - 1) && positive(v.tan_d - v.tan_d_bound) &&
                std::isfinite(v.er + v.er_bound) && std::isfinite(v.tan_d + v.tan_d_bound),
                "Missing lossy dielectric or invalid range");
        out << ",\"er\":" << v.er << ",\"tan_d\":" << v.tan_d << ",\"er_bound\":" << v.er_bound
            << ",\"tan_d_bound\":" << v.tan_d_bound;
    } else {
        require(v.er == 0 && v.tan_d == 0 && v.er_bound == 0 && v.tan_d_bound == 0,
                "Unexpected dielectric on metal, seam or phantom");
        if (v.part == HostPart::Tissue) {
            require(v.tissue.size() == grid.size(), "Missing tissue spectrum");
            out << ",\"tissue\":[";
            for (std::size_t i = 0; i < grid.size(); ++i) {
                const auto& t = v.tissue[i];
                require(t.mhz == grid[i] && positive(t.er - 1) && positive(t.sigma_s_m),
                        "Missing tissue loss or wrong frequency");
                if (i) out << ',';
                out << "{\"mhz\":" << t.mhz << ",\"er\":" << t.er << ",\"sigma_s_m\":" << t.sigma_s_m << '}';
            }
            out << ']';
        } else {
            require(v.tissue.empty(), "Unexpected tissue spectrum");
            out << ",\"material\":\"" << (v.part == HostPart::Seam ? "air" : "PEC") << '"';
        }
    }
    out << '}';
}

using Trace = std::vector<double>;

void append(Trace& db, const Trace& grid, double hz, double value) {
    require(db.size() < grid.size() && std::abs(hz / 1e6 - grid[db.size()]) <= grid[db.size()] * 1e-14,
            "Changed sweep grid");
    require(std::isfinite(value) && value < 0, "Unresolved or non-passive S11");
    db.push_back(value);
}

Trace reflection(const DetuningCapture& c, const Trace& grid, double ohm) {
    Trace db;
    if (c.s1p.empty()) {
        require(!c.samples.empty() && c.reference_ohm == ohm, "Missing S11 or changed reference impedance");
        for (const auto& sample : c.samples) {
            require(sample.s.size() == 1 && sample.s.front().size() == 1, "Expected one port");
            append(db, grid, sample.hz, 20 * std::log10(std::abs(sample.s[0][0])));
        }
    } else {
        require(c.samples.empty(), "Ambiguous S11 source");
        std::istringstream input(c.s1p);
        std::string format;
        double scale = 0;
        for (std::string line; std::getline(input, line);) {
            line.resize(std::min(line.size(), line.find('!')));
            for (char& ch : line) ch = std::toupper(ch, std::locale::classic());
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            if ((row >> std::ws).eof()) continue;
            std::string extra;
            if (row.peek() == '#') {
                row.get();
                std::string unit, kind, r;
                double z;
                require(!scale && (row >> unit >> kind >> format >> r >> z) && !(row >> extra) &&
                        kind == "S" && r == "R" && z == ohm &&
                        (format == "RI" || format == "MA" || format == "DB"), "Invalid S1P header");
                scale = unit == "HZ" ? 1 : unit == "KHZ" ? 1e3 : unit == "MHZ" ? 1e6 :
                        unit == "GHZ" ? 1e9 : 0;
                require(scale != 0, "Unknown frequency unit");
            } else {
                double f = 0, a = 0, b = 0;
                require(scale && (row >> f >> a >> b) && !(row >> extra) && std::isfinite(b),
                        "Invalid S1P record");
                append(db, grid, f * scale, format == "DB" ? a :
                       20 * std::log10(format == "MA" ? a : std::hypot(a, b)));
            }
        }
    }
    require(db.size() == grid.size(), "Incomplete S11 sweep");
    return db;
}

DetuningMatch measure(const Trace& db, const Trace& grid, const DetuningBand& band,
                      std::size_t first, std::size_t last) {
    const auto dip = std::min_element(db.begin(), db.end());
    require(dip != db.begin() && dip + 1 != db.end() &&
            std::count(db.begin(), db.end(), *dip) == 1, "Unresolved resonance");
    const auto center = static_cast<std::size_t>(dip - db.begin());
    DetuningMatch m{};
    m.f0_mhz = grid[center];
    m.worst_s11_db = *std::max_element(db.begin() + first, db.begin() + last + 1);
    m.covers_band = m.worst_s11_db <= band.limit_db;
    m.mismatch_loss_db = -10 * std::log10(-std::expm1(m.worst_s11_db * std::numbers::ln10 / 10));
    require(std::isfinite(m.mismatch_loss_db), "Unresolved mismatch loss");
    if (*dip > band.limit_db) {
        m.bandwidth_mhz = 0;
        return m;
    }
    auto left = center, right = center;
    while (left && db[left - 1] <= band.limit_db) --left;
    while (right + 1 < db.size() && db[right + 1] <= band.limit_db) ++right;
    const auto edge = [&](std::size_t in, std::size_t out) {
        return std::lerp(grid[in], grid[out], (band.limit_db - db[in]) / (db[out] - db[in]));
    };
    if (left) m.lower_mhz = edge(left, left - 1);
    if (right + 1 < db.size()) m.upper_mhz = edge(right, right + 1);
    if (m.lower_mhz && m.upper_mhz) m.bandwidth_mhz = *m.upper_mhz - *m.lower_mhz;
    return m;
}

DetuningShift difference(const DetuningMatch& ref, const DetuningMatch& m) {
    DetuningShift d{};
    d.delta_f0_mhz = m.f0_mhz - ref.f0_mhz;
    d.worst_s11_degradation_db = m.worst_s11_db - ref.worst_s11_db;
    d.mismatch_loss_delta_db = m.mismatch_loss_db - ref.mismatch_loss_db;
    if (ref.bandwidth_mhz && m.bandwidth_mhz) {
        d.bandwidth_loss_mhz = *ref.bandwidth_mhz - *m.bandwidth_mhz;
        if (*ref.bandwidth_mhz > 0)
            d.bandwidth_loss_percent = 100 * *d.bandwidth_loss_mhz / *ref.bandwidth_mhz;
    }
    return d;
}

struct Radiation {
    Trace total_db, radiation_db;
    std::vector<std::vector<std::array<double, 3>>> pattern;  // theta, phi, linear directivity
};

Radiation radiation(const DetuningCapture& c, const Trace& grid, const Trace& db,
                    std::size_t first, std::size_t last) {
    require(c.field_manifest_sha256 == c.manifest_sha256 && c.fields.size() == last - first + 1,
            "Missing or unregistered far field");
    Radiation r;
    for (const auto& field : c.fields) {
        const auto i = first + r.total_db.size();
        const auto& p = field.power;
        require(field.source == c.acquisition && field.gain == FdtdGain::valid &&
                field.hz == grid[i] * 1e6 && positive(p.incident_w) &&
                p.accepted_w <= p.incident_w && p.resolution_w >= 0 &&
                field.radiated_w > p.resolution_w && field.radiated_w <= p.accepted_w &&
                std::abs(p.accepted_w / p.incident_w + std::pow(10., db[i] / 10) - 1) <= 1e-6,
                "Invalid field provenance, grid or power balance");
        // Apply the same 5% accepted-power budget as the field adapter,
        // including imported records whose gain flag may be stale.
        const double budget = p.accepted_w - p.loss_w;
        require(p.loss_w >= 0 && positive(budget) &&
                std::abs(field.radiated_w - budget) <= .05 * budget &&
                positive(field.radiated_w / p.incident_w), "Inconsistent dissipation or unresolved efficiency");
        r.total_db.push_back(10 * std::log10(field.radiated_w / p.incident_w));
        r.radiation_db.push_back(10 * std::log10(field.radiated_w / p.accepted_w));
        auto& pattern = r.pattern.emplace_back();
        for (const auto& s : field.pattern) {
            double d = 4 * std::numbers::pi * (s.watts_per_sr / field.radiated_w);
            require(std::isfinite(d) && d >= 0 && s.theta >= 0 && s.theta <= std::numbers::pi && std::isfinite(s.phi),
                    "Invalid far-field sample");
            pattern.push_back({s.theta, s.phi, d});
        }
    }
    return r;
}

void compare_fields(DetuningShift& shift, const Radiation& ref, const Radiation& r) {
    const auto drop = [](const Trace& a, const Trace& b) {
        double worst = a.front() - b.front();
        for (std::size_t i = 1; i < a.size(); ++i) worst = std::max(worst, a[i] - b[i]);
        return worst;
    };
    shift.total_efficiency_drop_db = drop(ref.total_db, r.total_db);
    shift.radiation_efficiency_drop_db = drop(ref.radiation_db, r.radiation_db);
    double change = 0;
    for (std::size_t i = 0; i < r.pattern.size(); ++i) {
        const auto& a = ref.pattern[i];
        const auto& b = r.pattern[i];
        if (a.empty() || a.size() != b.size()) return;
        for (std::size_t j = 0; j < a.size(); ++j) {
            if (a[j][0] != b[j][0] || a[j][1] != b[j][1]) return;
            change = std::max(change, std::abs(a[j][2] - b[j][2]));
        }
    }
    shift.max_directivity_change = change;
}

void envelope(DetuningReport& report, const DetuningBand& band) {
    const auto& ref = report.states.front().match;
    if (!ref) return;
    double lower = -std::numeric_limits<double>::infinity(), upper = -lower;
    bool complete = true, bracketed = true, passes = true;
    for (const auto& row : report.states) {
        if (!row.match) {
            complete = false;
            continue;
        }
        const auto& m = *row.match;
        passes &= m.covers_band;
        if (ref->covers_band && !m.covers_band) report.free_space_tuning_fails_installed = true;
        if (!m.lower_mhz || !m.upper_mhz) {
            bracketed = false;
            continue;
        }
        // For a rigid shift x, require L+x <= band.low and H+x >= band.high.
        lower = std::max(lower, band.high_mhz - *m.upper_mhz);
        upper = std::min(upper, band.low_mhz - *m.lower_mhz);
    }
    if (complete || !passes) report.all_cover_band = passes;
    if (!complete || !bracketed) return;
    report.common_shift_possible = lower <= upper;
    if (lower <= upper) report.target_free_space_f0_mhz = ref->f0_mhz + (lower + upper) / 2;
}

void rank_efficiency(DetuningReport& report) {
    struct Interval { double low, high; std::string id; };
    std::vector<Interval> intervals;
    for (const auto& row : report.states) {
        if (!row.minimum_total_efficiency_db) return;
        const auto& u = row.uncertainty;
        double spread = 0;
        for (const auto& bound : {u.mesh, u.calibration, u.repositioning, u.material}) {
            if (!bound || !(bound->frequency_mhz >= 0 && bound->s11_db >= 0 && bound->efficiency_db >= 0) ||
                !std::isfinite(bound->frequency_mhz + bound->s11_db + bound->efficiency_db)) return;
            spread += bound->efficiency_db;
        }
        const auto value = *row.minimum_total_efficiency_db;
        intervals.push_back({value - spread, value + spread, row.id});
    }
    std::sort(intervals.begin(), intervals.end(), [](const auto& a, const auto& b) { return a.low > b.low; });
    for (std::size_t i = 1; i < intervals.size(); ++i)
        if (intervals[i - 1].low <= intervals[i].high) return;
    for (const auto& interval : intervals) report.efficiency_order.push_back(interval.id);
}

}  // namespace

AntennaDetuningSweep::AntennaDetuningSweep(std::string_view pcb, const Em3dCutout& request,
                                         Trace mhz, DetuningBand band)
    : cutout_(export_em3d_cutout(pcb, request)), mhz_(std::move(mhz)), band_(band) {
    require(request.ports.size() == 1 && positive(band.reference_ohm) && positive(-band.limit_db) &&
            positive(band.max_step_mhz) && band.low_mhz < band.high_mhz && mhz_.size() >= 3,
            "Expected one port and a bounded sweep");
    double previous = 0;
    for (double f : mhz_) {
        require(positive(f * 1e6) && f > previous && (!previous || f - previous <= band.max_step_mhz),
                "Invalid or under-resolved sweep");
        previous = f;
    }
    for (double edge : {band.low_mhz, band.high_mhz})
        require(std::binary_search(mhz_.begin(), mhz_.end(), edge), "Missing band edge");
}

std::vector<TissueSample> AntennaDetuningSweep::phantom() const {
    // IEC/IEEE 62209-1528:2020, Table 2. Interpolate both properties in frequency.
    static constexpr TissueSample target[] = {
        {4,55,.75}, {13,55,.75}, {30,55,.75}, {150,52.3,.76}, {300,45.3,.87}, {450,43.5,.87},
        {750,41.9,.89}, {835,41.5,.90}, {900,41.5,.97}, {1450,40.5,1.20}, {1800,40,1.40},
        {1900,40,1.40}, {1950,40,1.40}, {2000,40,1.40}, {2100,39.8,1.49}, {2450,39.2,1.80},
        {2600,39,1.96}, {3000,38.5,2.40}, {3500,37.9,2.91}, {4000,37.4,3.43}, {4500,36.8,3.94},
        {5000,36.2,4.45}, {5200,36,4.66}, {5400,35.8,4.86}, {5600,35.5,5.07}, {5800,35.3,5.27},
        {6000,35.1,5.48}, {6500,34.5,6.07}, {7000,33.9,6.65}, {7500,33.3,7.24}, {8000,32.7,7.84},
        {8500,32.1,8.46}, {9000,31.6,9.08}, {9500,31,9.71}, {10000,30.4,10.40}
    };
    require(mhz_.front() >= target[0].mhz && mhz_.back() <= target[std::size(target) - 1].mhz,
            "Outside homogeneous simulator range");
    std::vector<TissueSample> result;
    std::size_t i = 1;
    for (double f : mhz_) {
        while (target[i].mhz < f) ++i;
        const auto& a = target[i - 1];
        const auto& b = target[i];
        double t = (f - a.mhz) / (b.mhz - a.mhz);
        result.push_back({f, std::lerp(a.er, b.er, t), std::lerp(a.sigma_s_m, b.sigma_s_m, t)});
    }
    return result;
}

std::string AntennaDetuningSweep::manifest(const DetuningScene& scene) const {
    const auto host = static_cast<std::size_t>(scene.host);
    require(identifier(scene.id) && host < hosts.size() &&
            (scene.host == DetuningHost::FreeSpace) == scene.volumes.empty(), "Invalid host or pose");
    std::map<std::string, const HostVolume*> ordered;
    bool tissue = false, table = false;
    for (const auto& v : scene.volumes) {
        require(ordered.emplace(v.id, &v).second, "Duplicate volume");
        tissue |= v.part == HostPart::Tissue;
        table |= v.part == HostPart::Table;
    }
    require(tissue == (scene.host >= DetuningHost::HandGrip) &&
            (scene.host != DetuningHost::OnTable || table), "Missing or unexpected proximity material");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << R"({"schema":"kr.em3d.host","schema_version":1,"cutout_sha256":")" << input_sha256(cutout_)
        << "\",\"id\":\"" << scene.id << "\",\"host\":\"" << hosts[host]
        << "\",\"units\":\"nm\",\"reference_ohm\":" << band_.reference_ohm << ",\"mhz\":[";
    for (std::size_t i = 0; i < mhz_.size(); ++i) out << (i ? "," : "") << mhz_[i];
    out << "],\"volumes\":[";
    for (const auto& [id, v] : ordered) {
        if (id != ordered.begin()->first) out << ',';
        volume(out, *v, mhz_);
    }
    out << "]}";
    return out.str();
}

DetuningReport AntennaDetuningSweep::analyze(const std::vector<DetuningCapture>& captures) const {
    DetuningReport report;
    const auto index = [&](double f) {
        return static_cast<std::size_t>(std::lower_bound(mhz_.begin(), mhz_.end(), f) - mhz_.begin());
    };
    const auto first = index(band_.low_mhz), last = index(band_.high_mhz);
    std::set<std::string> ids;
    std::map<std::string, unsigned> acquisitions;
    std::vector<const DetuningCapture*> order;
    unsigned references = 0;
    for (const auto& c : captures) {
        require(ids.insert(c.scene.id).second, "Duplicate scene ID");
        ++acquisitions[c.acquisition];
        references += c.scene.host == DetuningHost::FreeSpace;
        order.push_back(&c);
    }
    require(references == 1, "Expected exactly one free-space reference");
    std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        if (a->scene.host == DetuningHost::FreeSpace) return b->scene.host != DetuningHost::FreeSpace;
        return b->scene.host != DetuningHost::FreeSpace && a->scene.id < b->scene.id;
    });
    std::optional<Radiation> baseline;
    for (const auto* c : order) {
        auto& row = report.states.emplace_back();
        row.id = c->scene.id;
        row.uncertainty = c->uncertainty;
        try {
            require(input_sha256(manifest(c->scene)) == c->manifest_sha256, "Missing or stale host registration");
            require(identifier(c->acquisition) && acquisitions.at(c->acquisition) == 1,
                    "Missing or reused acquisition");
            const auto db = reflection(*c, mhz_, band_.reference_ohm);
            row.match = measure(db, mhz_, band_, first, last);
            const auto& ref = report.states.front();
            require(ref.match.has_value(), "Missing free-space match");
            row.shift = difference(*ref.match, *row.match);
            row.status = "match_only";
            auto r = radiation(*c, mhz_, db, first, last);
            row.minimum_total_efficiency_db = *std::min_element(r.total_db.begin(), r.total_db.end());
            if (c == order.front()) baseline = r;
            require(baseline.has_value(), "Missing free-space radiation");
            compare_fields(*row.shift, *baseline, r);
            row.status = "assessed";
        } catch (const std::invalid_argument& error) {
            row.reason = error.what();
        }
    }
    envelope(report, band_);
    rank_efficiency(report);
    return report;
}

}  // namespace kr
