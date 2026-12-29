// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mimo_coexistence.hpp"
#include "aperture_check.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace kr {
namespace {

using Verdict = RadioVerdict;
using Value = std::optional<double>;
using Complex = std::complex<double>;
using std::numbers::pi;
using detail::plot_json_string;

void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool nonnegative(double x) { return x >= 0 && std::isfinite(x); }
Verdict check(bool pass) { return pass ? Verdict::pass : Verdict::fail; }

// Test the multiport passivity bound directly. Cholesky on the shifted
// Gram matrix also handles dependent columns (e.g. symmetric four-port feeds)
// without asking a singular-value iteration to resolve a zero singular value.
void validate_network(const FdtdScattering& net) {
    const auto& s = net.s;
    const auto n = s.size();
    require(positive(net.hz) && positive(net.isolation_floor) && net.isolation_floor < 1,
            "Invalid frequency or isolation floor");
    for (const auto& row : s) require(row.size() == n, "Expected a square S matrix");
    FdtdMatrix lower(n, std::vector<Complex>(n));
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j <= i; ++j) {
            require(std::abs(s[i][j] - s[j][i]) <= 0.02, "Reciprocity error exceeds 0.02");
            Complex v = i == j ? 1.01 * 1.01 + 1e-12 : 0;
            for (const auto& row : s) v -= std::conj(row[i]) * row[j];
            for (std::size_t k = 0; k < j; ++k) v -= lower[i][k] * std::conj(lower[j][k]);
            if (i == j) {
                require(positive(v.real()), "Largest singular value exceeds 1.01");
                lower[i][j] = std::sqrt(v.real());
            } else {
                lower[i][j] = v / lower[j][j];
            }
        }
    }
}

void diversity(const MimoRequest& r, MimoReport& out) {
    const auto n = out.meg.size();
    require(r.eta_rad.empty() || r.eta_rad.size() == n, "Expected one efficiency per port");
    bool lossy = false;
    for (double eta : r.eta_rad) {
        require(eta >= 0 && eta <= 1, "Invalid radiation efficiency");
        lossy |= eta < 0.90;
    }
    // Scattering cannot distinguish absorption from power leaving as radiation.
    if (!r.patterns) {
        out.field_status = lossy ? "lossy_s_only_refused" : "missing_fields";
        return;
    }
    const auto& p = *r.patterns;
    if (!p.coherent || p.state != r.state || p.hz != r.network.hz) {
        out.field_status = "incoherent_or_stale_fields";
        return;
    }
    if (!r.channel) {
        out.field_status = "missing_channel";
        return;
    }
    const auto& ch = *r.channel;
    require(p.theta_count >= 2 && p.phi_count >= 2 &&
            p.theta_count <= std::numeric_limits<std::size_t>::max() / p.phi_count,
            "Expected a 3D angular grid");
    out.xpr = ch.xpr;
    const auto count = p.theta_count * p.phi_count;
    require(p.ports.size() == n && nonnegative(ch.xpr) &&
            (ch.density.empty() || ch.density.size() == count), "Invalid channel or port count");
    for (const auto& port : p.ports) require(port.size() == count, "Incomplete embedded pattern");

    // Common dtheta*dphi cancels in the normalisation. Integrate the full
    // complex Gram matrix before squaring, preserving relative phase.
    const double wt = ch.xpr / (1 + ch.xpr), wp = 1 / (1 + ch.xpr);
    FdtdMatrix gram(n, std::vector<Complex>(n));
    double mass = 0;
    for (std::size_t k = 0; k < count; ++k) {
        const double theta = pi * (static_cast<double>(k / p.phi_count) + 0.5) /
                             static_cast<double>(p.theta_count);
        const double density = ch.density.empty() ? 1 : ch.density[k];
        require(nonnegative(density), "Invalid angular density");
        const double w = density * std::sin(theta);
        mass += w;
        for (std::size_t i = 0; i < n; ++i) {
            const auto& a = p.ports[i][k];
            for (std::size_t j = i; j < n; ++j) {
                const auto& b = p.ports[j][k];
                gram[i][j] += w * (wt * std::conj(a.e_theta) * b.e_theta +
                                   wp * std::conj(a.e_phi) * b.e_phi);
            }
        }
    }
    require(positive(mass), "Channel has no finite incident power");
    out.field_status = "embedded";
    for (std::size_t i = 0; i < n; ++i) {
        const double gain = gram[i][i].real() / mass;
        require(nonnegative(gain), "Invalid field power");
        if (gain > 0) out.meg[i] = gain;
        else out.field_status = "zero_norm";
    }
    for (auto& pair : out.pairs) {
        const auto i = pair.first, j = pair.second;
        if (!out.meg[i] || !out.meg[j]) continue;
        const double rho = std::abs(gram[i][j]) / std::sqrt(gram[i][i].real()) /
                           std::sqrt(gram[j][j].real());
        require(nonnegative(rho), "Invalid field correlation");
        pair.ecc = std::min(1.0, rho * rho);
        pair.meg_difference_db = 10 * std::abs(std::log10(*out.meg[i]) - std::log10(*out.meg[j]));
        // Avoid flipping the inclusive 3 dB limit on integration/log round-off.
        if (std::abs(*pair.meg_difference_db - 3) < 1e-12) pair.meg_difference_db = 3;
        pair.balance = check(*pair.meg_difference_db <= 3);
    }
}

MimoSweep sweep(const MimoRequest& r, const std::vector<double>& drives) {
    const auto& s = r.network.s;
    const auto n = s.size();
    require(drives.size() == n, "Expected one amplitude per port");
    std::size_t combinations = 1;
    double incident = 0;
    for (double a : drives) {
        require(nonnegative(a), "Invalid drive amplitude");
        incident += a * a;
    }
    require(positive(incident), "Invalid incident power");
    // Fix the first phase at zero and enumerate every other phase independently.
    for (std::size_t i = 1; i < n; ++i) combinations *= r.phase_steps;
    MimoSweep result;
    result.amplitudes = drives;
    result.minimum = std::numeric_limits<double>::infinity();
    std::vector<double> phase(n);
    std::vector<Complex> a(n);
    for (std::size_t step = 0; step < combinations; ++step) {
        auto digits = step;
        for (std::size_t j = 0; j < n; ++j) {
            if (j != 0) {
                phase[j] = 360.0 * static_cast<double>(digits % r.phase_steps) / r.phase_steps;
                digits /= r.phase_steps;
            }
            a[j] = std::polar(drives[j], phase[j] * pi / 180);
        }
        double reflected = 0;
        for (const auto& row : s) {
            Complex b{};
            for (std::size_t j = 0; j < n; ++j) b += row[j] * a[j];
            reflected += std::norm(b);
        }
        const double tarc = std::sqrt(reflected / incident);
        require(nonnegative(tarc), "Invalid reflected power");
        result.minimum = std::min(result.minimum, tarc);
        if (step == 0 || tarc > result.maximum) {
            result.maximum = tarc;
            result.worst_phase_deg = phase;
        }
    }
    result.verdict = check(result.maximum <= r.max_tarc);
    return result;
}

}  // namespace

MimoReport MimoAnalyzer::analyze(const MimoRequest& r) {
    const auto& net = r.network;
    const auto n = net.s.size();
    require(!r.state.empty() && n >= 2 && n <= 4, "Expected a state and two to four ports");
    validate_network(net);
    require(nonnegative(r.min_isolation_db) && r.max_tarc >= 0 && r.max_tarc <= 1 &&
            r.phase_steps >= 2 && r.phase_steps <= (n == 4 ? 100u : 1000u), "Invalid sweep settings");
    require((r.layout.empty() || r.layout.size() == n) && r.orthogonal_tolerance_deg >= 0 &&
            r.orthogonal_tolerance_deg <= 90, "Invalid antenna layout");
    MimoReport out{};
    out.state = r.state;
    out.hz = net.hz;
    out.min_isolation_db = r.min_isolation_db;
    out.isolation_floor = net.isolation_floor;
    out.orthogonal_tolerance_deg = r.orthogonal_tolerance_deg;
    out.max_tarc = r.max_tarc;
    out.phase_steps = r.phase_steps;
    out.meg.resize(n);
    const double target = std::pow(10.0, -r.min_isolation_db / 20);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            if (i == j) continue;
            const double m = std::abs(net.s[i][j]);
            const double upper = m + net.isolation_floor;
            Verdict verdict = Verdict::unresolved;
            if (upper <= target) verdict = Verdict::pass;
            else if (m - net.isolation_floor > target) verdict = Verdict::fail;
            out.isolation.push_back({i, j, m, -20 * std::log10(upper), verdict});
            if (j < i) continue;
            MimoPair pair{};
            pair.first = i;
            pair.second = j;
            if (!r.layout.empty()) {
                const auto& a = r.layout[i];
                const auto& b = r.layout[j];
                pair.spacing_mm = std::hypot(a.x_mm - b.x_mm, a.y_mm - b.y_mm);
                pair.axis_angle_deg = std::abs(std::remainder(a.polarisation_deg - b.polarisation_deg, 180));
                require(nonnegative(*pair.spacing_mm) && nonnegative(*pair.axis_angle_deg), "Invalid geometry");
                pair.spacing = check(*pair.spacing_mm >= 299792458000.0 / (2 * net.hz));
                pair.orthogonal = check(*pair.axis_angle_deg >= 90 - r.orthogonal_tolerance_deg);
            }
            out.pairs.push_back(pair);
        }
    }
    for (const auto& d : r.decouplers) {
        require(nonnegative(d.clearance_mm) && nonnegative(d.keepout_mm), "Invalid decoupler clearance");
        out.decouplers.push_back(d);
    }
    diversity(r, out);
    if (r.drives.empty()) out.tarc.push_back(sweep(r, std::vector<double>(n, 1)));
    for (const auto& drive : r.drives) out.tarc.push_back(sweep(r, drive));
    return out;
}

namespace {

void validate(RadioPath path) {
    require(nonnegative(path.isolation_db) && nonnegative(path.rejection_db), "Invalid coupling path");
}

double coupled(double power, RadioPath path) {
    validate(path);
    return power - path.isolation_db - path.rejection_db;
}

// Add incoherent powers in dBm without exponentiating the stronger one.
double sum_db(double a, double b) {
    return std::max(a, b) + 10 * std::log10(1 + std::pow(10.0, -std::abs(a - b) / 10));
}

struct Total {
    Value power;
    bool complete = true;
    void add(Value value) {
        if (!value) complete = false;
        else power = power ? sum_db(*power, *value) : *value;
    }
};

}  // namespace

CoexistenceReport CoexistenceAuditor::audit(const CoexistenceRequest& r) {
    require(!r.state.empty() && !r.receiver.empty() && !r.transmitters.empty() &&
            positive(r.hz) && positive(r.bandwidth_hz) && nonnegative(r.filter_loss_db) &&
            nonnegative(r.lna_nf_db) && positive(r.max_desense_db), "Invalid receiver or state");
    for (auto limit : {r.blocker_dbm, r.p1db_dbm, r.iip3_dbm, r.in_band_limit_dbm})
        require(!limit || std::isfinite(*limit), "Invalid receiver limit");
    CoexistenceReport out{};
    out.state = r.state;
    out.receiver = r.receiver;
    out.hz = r.hz;
    out.bandwidth_hz = r.bandwidth_hz;
    out.max_desense_db = r.max_desense_db;
    out.verdict = Verdict::pass;
    // At 290 K, a passive filter ahead of the LNA gives Fsys = L * Flna.
    // Refer noise and interference to the same plane, just after the filter.
    out.system_nf_db = r.filter_loss_db + r.lna_nf_db;
    const double bandwidth_db = 10 * std::log10(r.bandwidth_hz);
    const double baseline = -174 + bandwidth_db + r.lna_nf_db;
    const double allowed_noise = baseline + 10 * std::log10(std::expm1(r.max_desense_db * std::log(10.0) / 10));
    require(std::isfinite(allowed_noise) && std::isfinite(out.system_nf_db), "Invalid noise budget");
    Value ceiling = r.blocker_dbm;
    if (r.p1db_dbm && (!ceiling || *r.p1db_dbm < *ceiling)) ceiling = r.p1db_dbm;

    auto record = [&](const std::string& source, const char* mechanism, double hz, Value input,
                      Value limit, Value isolation = {}, bool complete = true) {
        require(nonnegative(hz) && (!input || std::isfinite(*input)), "Invalid interference power or frequency");
        RadioBudget row{source, mechanism, hz, input, limit, {}, {}};
        if (input && limit) {
            row.margin_db = *limit - *input;
            if (isolation) row.required_isolation_db = std::max(0.0, *isolation - *row.margin_db);
            require(std::isfinite(*row.margin_db) && (!isolation || std::isfinite(*row.required_isolation_db)),
                    "Interference margin out of range");
            row.verdict = check(*row.margin_db >= 0);
        }
        // A partial sum is a lower bound. It can demonstrate a failure only.
        if (!complete && row.verdict != Verdict::fail) row.verdict = Verdict::unresolved;
        if (row.verdict == Verdict::fail || out.verdict == Verdict::pass) out.verdict = row.verdict;
        out.budgets.push_back(std::move(row));
    };
    auto overlaps = [&](double hz, double width) {
        require(nonnegative(hz) && nonnegative(width), "Interference band out of range");
        return std::abs(hz - r.hz) <= 0.5 * width + 0.5 * r.bandwidth_hz;
    };
    Total blockers, noise, in_band;
    for (const auto& tx : r.transmitters) {
        require(!tx.name.empty() && positive(tx.hz) && nonnegative(tx.bandwidth_hz) &&
                std::isfinite(tx.power_dbm), "Invalid transmitter");
        const double pin = coupled(tx.power_dbm, tx.carrier);
        record(tx.name, "blocker", tx.hz, pin, ceiling, tx.carrier.isolation_db);
        blockers.add(pin);
        if (overlaps(tx.hz, tx.bandwidth_hz)) {
            record(tx.name, "co_channel", tx.hz, pin, r.in_band_limit_dbm, tx.carrier.isolation_db);
            in_band.add(pin);
        }
        Value noise_power, isolation;
        if (tx.noise_path && tx.noise_dbm_hz) {
            noise_power = coupled(*tx.noise_dbm_hz + bandwidth_db, *tx.noise_path) - r.filter_loss_db;
            isolation = tx.noise_path->isolation_db;
        }
        record(tx.name, "tx_noise", r.hz, noise_power, allowed_noise, isolation);
        noise.add(noise_power);
        for (unsigned order : {2u, 3u}) {
            const double hz = order * tx.hz;
            if (!overlaps(hz, order * tx.bandwidth_hz)) continue;
            const auto& h = tx.harmonics[order - 2];
            Value power, harmonic_isolation;
            if (h) {
                require(nonnegative(h->suppression_dbc), "Invalid harmonic suppression");
                power = coupled(tx.power_dbm - h->suppression_dbc, h->path);
                harmonic_isolation = h->path.isolation_db;
            }
            record(tx.name, order == 2 ? "harmonic_2" : "harmonic_3", hz, power,
                   r.in_band_limit_dbm, harmonic_isolation);
            in_band.add(power);
        }
    }
    // Two-tone input-referred IM3 estimate, both 2*f1-f2 and 2*f2-f1.
    // IIP3 is an extrapolated intercept, never a compression threshold.
    for (const auto& a : r.transmitters) {
        for (const auto& b : r.transmitters) {
            if (&a == &b) continue;
            const double hz = std::abs(2 * a.hz - b.hz);
            if (!overlaps(hz, 2 * a.bandwidth_hz + b.bandwidth_hz)) continue;
            Value product;
            if (r.iip3_dbm)
                product = 2 * coupled(a.power_dbm, a.carrier) + coupled(b.power_dbm, b.carrier) - 2 * *r.iip3_dbm;
            record(a.name + "/" + b.name, "im3", hz, product, r.in_band_limit_dbm);
            in_band.add(product);
        }
    }
    if (r.transmitters.size() > 1) {
        record("all", "total_blocker", r.hz, blockers.power, ceiling);
        record("all", "total_noise", r.hz, noise.power, allowed_noise, {}, noise.complete);
    }
    if (in_band.power) record("all", "total_in_band", r.hz, in_band.power, r.in_band_limit_dbm, {}, in_band.complete);
    if (noise.complete) out.degradation_db = sum_db(baseline, *noise.power) - baseline;
    return out;
}

RadioVerdict MimoDecoupler::clearance() const { return check(clearance_mm >= keepout_mm); }
RadioVerdict MimoDecoupler::return_path() const { return check(return_path_intact); }

namespace {

const char* label(Verdict v) {
    if (v == Verdict::pass) return "pass";
    return v == Verdict::fail ? "fail" : "unresolved";
}

const char* kind_name(MimoDecoupler::Kind kind) {
    if (kind == MimoDecoupler::Kind::neutralisation) return "neutralisation";
    return kind == MimoDecoupler::Kind::ground_slot ? "ground_slot" : "parasitic";
}

std::ostringstream stream() {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(15);
    return os;
}

void number(std::ostream& os, Value v) {
    if (v) os << *v;
    else os << "null";
}

template <typename T, typename Write>
void array(std::ostream& os, const std::vector<T>& items, Write write) {
    os << '[';
    bool first = true;
    for (const auto& item : items) {
        if (!first) os << ',';
        write(os, item);
        first = false;
    }
    os << ']';
}

std::string escape(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c == '<') result += "&lt;";
        else if (c == '>') result += "&gt;";
        else if (c == '&') result += "&amp;";
        else result += c;
    }
    return result;
}

}  // namespace

std::string MimoReport::json() const {
    auto os = stream();
    os << R"({"state":)" << plot_json_string(state) << R"(,"hz":)" << hz
       << R"(,"field_status":)" << plot_json_string(field_status)
       << R"(,"min_isolation_db":)" << min_isolation_db << R"(,"max_tarc":)" << max_tarc
       << R"(,"isolation_floor":)" << isolation_floor
       << R"(,"orthogonal_tolerance_deg":)" << orthogonal_tolerance_deg
       << R"(,"phase_steps":)" << phase_steps << R"(,"xpr":)";
    number(os, xpr);
    os << R"(,"meg":)";
    array(os, meg, number);
    os << R"(,"pairs":)";
    array(os, pairs, [](auto& s, const MimoPair& p) {
        s << R"({"first":)" << p.first << R"(,"second":)" << p.second << R"(,"ecc":)";
        number(s, p.ecc);
        s << R"(,"meg_difference_db":)";
        number(s, p.meg_difference_db);
        s << R"(,"balance":")" << label(p.balance) << R"(","spacing_mm":)";
        number(s, p.spacing_mm);
        s << R"(,"spacing":")" << label(p.spacing) << R"(","axis_angle_deg":)";
        number(s, p.axis_angle_deg);
        s << R"(,"orthogonal":")" << label(p.orthogonal) << "\"}";
    });
    os << R"(,"isolation":)";
    array(os, isolation, [](auto& s, const MimoIsolation& i) {
        s << R"({"receiver":)" << i.receiver << R"(,"drive":)" << i.drive
          << R"(,"magnitude":)" << i.magnitude << R"(,"isolation_lower_bound_db":)"
          << i.isolation_lower_bound_db << R"(,"verdict":")" << label(i.verdict) << "\"}";
    });
    os << R"(,"tarc":)";
    array(os, tarc, [](auto& s, const MimoSweep& t) {
        s << R"({"amplitudes":)";
        array(s, t.amplitudes, number);
        s << R"(,"worst_phase_deg":)";
        array(s, t.worst_phase_deg, number);
        s << R"(,"minimum":)" << t.minimum << R"(,"maximum":)" << t.maximum
          << R"(,"verdict":")" << label(t.verdict) << "\"}";
    });
    os << R"(,"decouplers":)";
    array(os, decouplers, [](auto& s, const MimoDecoupler& d) {
        s << R"({"kind":")" << kind_name(d.kind) << R"(","clearance_mm":)" << d.clearance_mm
          << R"(,"keepout_mm":)" << d.keepout_mm << R"(,"clearance":")" << label(d.clearance())
          << R"(","return_path":")" << label(d.return_path()) << "\"}";
    });
    os << "}";
    return os.str();
}

std::string CoexistenceReport::json() const {
    auto os = stream();
    os << R"({"state":)" << plot_json_string(state) << R"(,"receiver":)" << plot_json_string(receiver)
       << R"(,"hz":)" << hz << R"(,"bandwidth_hz":)" << bandwidth_hz
       << R"(,"max_desense_db":)" << max_desense_db
       << R"(,"system_nf_db":)" << system_nf_db << R"(,"degradation_db":)";
    number(os, degradation_db);
    os << R"(,"verdict":")" << label(verdict) << R"(","budgets":)";
    array(os, budgets, [](auto& s, const RadioBudget& b) {
        s << R"({"source":)" << plot_json_string(b.source) << R"(,"mechanism":)" << plot_json_string(b.mechanism)
          << R"(,"hz":)" << b.hz << R"(,"input_dbm":)";
        number(s, b.input_dbm);
        s << R"(,"limit_dbm":)";
        number(s, b.limit_dbm);
        s << R"(,"required_isolation_db":)";
        number(s, b.required_isolation_db);
        s << R"(,"margin_db":)";
        number(s, b.margin_db);
        s << R"(,"verdict":")" << label(b.verdict) << "\"}";
    });
    os << "}";
    return os.str();
}

std::string MimoReport::html() const {
    auto os = stream();
    os << "<!doctype html><meta charset=utf-8><title>MIMO</title><h1>" << escape(state)
       << " at " << hz << " Hz</h1><p>Field evidence " << escape(field_status)
       << "</p><table><tr><th>Port<th>MEG (linear)";
    for (std::size_t i = 0; i < meg.size(); ++i) {
        os << "<tr><td>" << i << "<td>";
        number(os, meg[i]);
    }
    os << "</table><h2>Diversity and layout</h2><table><tr><th>Ports<th>ECC<th>MEG difference (dB)"
          "<th>Balance<th>Spacing (mm)<th>Half-wave spacing<th>Axis angle (deg)<th>Orthogonal";
    for (const auto& p : pairs) {
        os << "<tr><td>" << p.first << ", " << p.second << "<td>";
        number(os, p.ecc);
        os << "<td>";
        number(os, p.meg_difference_db);
        os << "<td>" << label(p.balance) << "<td>";
        number(os, p.spacing_mm);
        os << "<td>" << label(p.spacing) << "<td>";
        number(os, p.axis_angle_deg);
        os << "<td>" << label(p.orthogonal);
    }
    os << "</table><h2>Isolation</h2><table><tr><th>Drive<th>Receiver<th>Magnitude<th>Lower bound (dB)<th>Result";
    for (const auto& i : isolation)
        os << "<tr><td>" << i.drive << "<td>" << i.receiver << "<td>" << i.magnitude
           << "<td>" << i.isolation_lower_bound_db << "<td>" << label(i.verdict);
    os << "</table><h2>Sampled TARC</h2><table><tr><th>Drive<th>Minimum<th>Maximum<th>Worst phase (deg)<th>Result";
    for (const auto& t : tarc) {
        os << "<tr><td>";
        array(os, t.amplitudes, number);
        os << "<td>" << t.minimum << "<td>" << t.maximum << "<td>";
        array(os, t.worst_phase_deg, number);
        os << "<td>" << label(t.verdict);
    }
    os << "</table><h2>Decouplers</h2><table><tr><th>Kind<th>Gap (mm)<th>Keepout (mm)<th>Clearance<th>Return path";
    for (const auto& d : decouplers)
        os << "<tr><td>" << kind_name(d.kind) << "<td>" << d.clearance_mm << "<td>" << d.keepout_mm
           << "<td>" << label(d.clearance()) << "<td>" << label(d.return_path());
    os << "</table>";
    return os.str();
}

std::string CoexistenceReport::html() const {
    auto os = stream();
    os << "<!doctype html><meta charset=utf-8><title>Coexistence</title><h1>" << escape(receiver)
       << " (" << escape(state) << ") " << label(verdict) << "</h1><p>System NF " << system_nf_db
       << " dB, added noise degradation (dB) ";
    number(os, degradation_db);
    os << ". Confirm desensitisation with the operating receiver.</p>"
          "<table><tr><th>Source<th>Mechanism<th>Hz<th>Input (dBm)<th>Limit (dBm)"
          "<th>Required isolation (dB)<th>Margin (dB)<th>Result";
    for (const auto& b : budgets) {
        os << "<tr><td>" << escape(b.source) << "<td>" << escape(b.mechanism) << "<td>" << b.hz;
        for (auto v : {b.input_dbm, b.limit_dbm, b.required_isolation_db, b.margin_db}) {
            os << "<td>";
            number(os, v);
        }
        os << "<td>" << label(b.verdict);
    }
    os << "</table>";
    return os.str();
}

}  // namespace kr
