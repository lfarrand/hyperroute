// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mlcc_charge.hpp"
#include "kr/pdn_cavity.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

bool blank(const std::string& s) {
    return s.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

std::string instant(double time_s) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << time_s << " s";
    return out.str();
}

// Integrate C(v) and v C(v) from a to v. Both integrals are exact for a linear segment.
MlccChargePoint integrate(const MlccChargePoint& a, double v, double c) {
    const double h = v - a.dielectric_v;
    const double dq = h * std::midpoint(a.ac_f, c);
    return {v, a.charge_c + dq, c,
            a.energy_j + a.dielectric_v * dq + h * h * (a.ac_f / 6 + c / 3)};
}

}  // namespace

MlccCharge::MlccCharge(const PartThermalElectricalRecord& part, const MlccEvidence& evidence)
    : part_(part.key.mpn) {
    const auto& curve = part.dc_bias_capacitance;
    if (blank(part_) || part.not_found || part.role != PartRole::Capacitor)
        throw std::invalid_argument("Specify a capacitor part number.");
    if (curve.unit != "F" || blank(curve.source) || blank(curve.conditions) ||
        curve.qualification == PartValueQualification::Unknown ||
        curve.qualification == PartValueQualification::InferredFallback)
        throw std::invalid_argument(part_ + ": Specify a qualified curve in F, its source and test conditions.");
    if (evidence.method != MlccEvidence::Method::ReversibleDifferential || blank(evidence.citation) ||
        curve.points.size() < 2 || evidence.min_v != curve.points.front().dc_voltage_v ||
        evidence.max_v != curve.points.back().dc_voltage_v)
        throw std::invalid_argument(part_ + ": Supply evidence for reversible differential capacitance over the curve.");
    for (const auto& [v, c] : curve.points) {
        if (!std::isfinite(v) || !std::isfinite(c) || v < 0 || c <= 0 ||
            (!knots_.empty() && v <= knots_.back().dielectric_v))
            throw std::invalid_argument(part_ + ": Use increasing voltages and positive capacitance.");
        const auto p = knots_.empty() ? MlccChargePoint{v, 0, c, 0} : integrate(knots_.back(), v, c);
        if (!std::isfinite(p.charge_c) || !std::isfinite(p.energy_j) ||
            (!knots_.empty() && p.charge_c <= knots_.back().charge_c))
            throw std::invalid_argument(part_ + ": Cannot represent the charge integral.");
        knots_.push_back(p);
    }
}

MlccChargePoint MlccCharge::at(double v) const {
    if (!(v >= knots_.front().dielectric_v && v <= knots_.back().dielectric_v))
        throw std::out_of_range(part_ + ": Dielectric voltage is outside the range.");
    const auto b = std::lower_bound(knots_.begin(), knots_.end(), v,
        [](const MlccChargePoint& p, double x) { return p.dielectric_v < x; });
    if (v == b->dielectric_v) return *b;
    const auto& a = *(b - 1);
    const double t = (v - a.dielectric_v) / (b->dielectric_v - a.dielectric_v);
    return integrate(a, v, std::lerp(a.ac_f, b->ac_f, t));
}

// For a current source, solve Q(v) = Qold + I dt. For the rail, solve
// dt (v - drive) + Z (Q(v) - Qold) = 0. Both residuals increase with v.
MlccChargePoint MlccCharge::solve(const MlccChargePoint& previous, double drive, double a, double b,
                            double target, double time, unsigned limit) const {
    auto fail = [&](const char* cause) {
        return std::runtime_error(part_ + " at " + instant(time) + ": " + cause);
    };
    double lo = knots_.front().dielectric_v, hi = knots_.back().dielectric_v;
    auto residual = [&](const MlccChargePoint& p) {
        return a * (p.dielectric_v - drive) + b * (p.charge_c - target);
    };
    if (!std::isfinite(residual(knots_.front())) || !std::isfinite(residual(knots_.back())) ||
        b < 0 || !std::isfinite(time))
        throw fail("Invalid network or time.");
    if (residual(knots_.front()) > 0 || residual(knots_.back()) < 0)
        throw fail("The step exceeds the voltage range.");
    if (residual(knots_.front()) == 0) return knots_.front();
    if (residual(knots_.back()) == 0) return knots_.back();
    double v = previous.dielectric_v;
    for (unsigned i = 0; i < std::min(limit, 48u); ++i) {
        const auto p = at(v);
        const double r = residual(p);
        const double slope = a + b * p.ac_f;
        if (!std::isfinite(slope) || slope <= 0) throw fail("Invalid residual slope.");
        if (std::abs(r) <= slope * 1e-13 * std::max(1.0, std::abs(v))) return p;
        if (r < 0) lo = v;
        else hi = v;
        const double next = v - r / slope;
        v = next >= lo && next <= hi ? next : std::midpoint(lo, hi);
    }
    throw fail("Newton iteration limit. The residual exceeds the tolerance.");
}

MlccChargePoint MlccCharge::advance(const MlccChargePoint& previous, double current, double dt,
                              double time, unsigned limit) const {
    if (!std::isfinite(dt) || dt <= 0 || !(time >= dt) || !std::isfinite(current) ||
        !(previous.dielectric_v >= knots_.front().dielectric_v &&
          previous.dielectric_v <= knots_.back().dielectric_v) || previous != at(previous.dielectric_v))
        throw std::invalid_argument(part_ + " at " + instant(time) + ": Invalid step or initial state.");
    return solve(previous, 0, 0, 1, previous.charge_c + current * dt, time, limit);
}

namespace {

// Remove only the specified dielectric. Calculate the open circuit voltage
// and the response to one sample of 1 A on the same backward Euler grid.
struct Response {
    std::vector<double> rail, dielectric;
};

struct Network {
    std::string open, impulse, load, positive, negative;
    double dt = 0;
    std::size_t count = 0;

    Network(const std::string& deck, std::string_view capacitor) {
        std::istringstream input(deck);
        double stop = 0;
        bool source = false, pulse = false;
        for (std::string line; std::getline(input, line);) {
            std::istringstream row(line);
            row.imbue(std::locale::classic());
            std::string name, extra;
            if (!(row >> name) || name.starts_with('*') || name == ".end") continue;
            if (name == capacitor && name.starts_with("Cx") && positive.empty()) {
                double unused;
                if (!(row >> positive >> negative >> unused) || positive == negative || (row >> extra))
                    throw std::invalid_argument("Invalid capacitor branch.");
            } else if (name == ".tran" && dt == 0) {
                if (!(row >> dt >> stop) || dt <= 0 || stop < dt || (row >> extra))
                    throw std::invalid_argument("Invalid transient grid.");
            } else if (name == ".probe" && load.empty()) {
                if (!(row >> load) || load == "0" || (row >> extra))
                    throw std::invalid_argument("Specify one load probe.");
            } else if (name == "Vsrc" && !source) {
                std::string a, b;
                if (!(row >> a >> b)) throw std::invalid_argument("Invalid rail source.");
                open += line + '\n';
                impulse += "Vsrc " + a + " " + b + " 0\n";
                source = true;
            } else if (name == "Istep" && !pulse) {
                open += line + '\n';
                pulse = true;
            } else if (std::string_view("RLCKrlck").find(name.front()) != std::string_view::npos &&
                       name != capacitor) {
                open += line + '\n';
                impulse += line + '\n';
            } else {
                throw std::invalid_argument("Unsupported analysis or card: " + name);
            }
        }
        // Use the native grid tolerance for a quotient just above an integer.
        const double steps = dt > 0 ? std::ceil(stop / dt - 1e-10) : 0;
        if (!source || !pulse || load.empty() || positive.empty() || !(steps >= 1 && steps < 100000))
            throw std::invalid_argument("Specify an item 407 pulse, a capacitor and fewer than 100000 steps.");
        count = static_cast<std::size_t>(steps);
        dt = stop / static_cast<double>(count);
    }

    Response run(bool unit) const {
        std::ostringstream deck;
        deck.imbue(std::locale::classic());
        const double stop = dt * static_cast<double>(count);
        deck << std::setprecision(17) << (unit ? impulse : open);
        if (unit)
            deck << "Iunit " << positive << ' ' << negative << " PULSE(0 1 0 "
                 << dt * 0.75 << ' ' << dt * 0.75 << ' ' << dt / 2 << ' ' << 3 * stop << ")\n";
        deck << ".tran " << dt << ' ' << stop << "\n.probe " << load;
        for (const auto& node : {positive, negative})
            if (node != "0" && node != load) deck << ' ' << node;
        deck << "\n.end\n";
        const auto sim = simulate_spice(deck.str());
        if (sim.axis.size() != count + 1) throw std::runtime_error("Incorrect native sample count.");
        Response result;
        for (std::size_t i = 0; i <= count; ++i) {
            std::size_t next = 1;
            const double rail = sim.probes.front().samples[i].real();
            auto voltage = [&](const std::string& node) {
                if (node == "0") return 0.0;
                if (node == load) return rail;
                return sim.probes.at(next++).samples[i].real();
            };
            const double high = voltage(positive);
            result.dielectric.push_back(high - voltage(negative));
            result.rail.push_back(rail);
        }
        return result;
    }
};
}  // namespace

MlccPulse MlccCharge::load_step(const PdnCavityStep& step, std::string_view capacitor,
                                std::string_view engine, unsigned limit) const {
    if (engine != "native") throw std::invalid_argument(part_ + ": Use the native engine.");
    const Network network(step.deck, capacitor);
    const auto open = network.run(false);
    const auto impulse = network.run(true);
    MlccPulse result;
    if (!(open.dielectric.front() >= knots_.front().dielectric_v &&
          open.dielectric.front() <= knots_.back().dielectric_v)) {
        result.failure = std::string(capacitor) + " " + part_ + " at 0 s: Initial voltage is outside the range.";
        return result;
    }
    result.minimum_v = open.rail.front();
    result.accepted.push_back({0, result.minimum_v, 0, at(open.dielectric.front())});
    for (std::size_t i = 1; i <= network.count; ++i) {
        double drive = open.dielectric[i], rail = open.rail[i];
        // Superpose the accepted currents. Only the present current is unknown.
        for (std::size_t j = 1; j < i; ++j) {
            const double current = result.accepted[j].current_a;
            drive += impulse.dielectric[i - j + 1] * current;
            rail += impulse.rail[i - j + 1] * current;
        }
        const double time = static_cast<double>(i) * network.dt;
        const auto& prior = result.accepted.back().point;
        try {
            const auto p = solve(prior, drive, network.dt, -impulse.dielectric[1],
                                 prior.charge_c, time, limit);
            const double current = (p.charge_c - prior.charge_c) / network.dt;
            rail += impulse.rail[1] * current;
            if (!std::isfinite(current) || !std::isfinite(rail))
                throw std::runtime_error(part_ + " at " + instant(time) + ": Invalid rail response.");
            result.accepted.push_back({time, rail, current, p});
            result.minimum_v = std::min(result.minimum_v, rail);
        } catch (const std::runtime_error& error) {
            result.failure = std::string(capacitor) + " " + error.what();
            break;
        }
    }
    return result;
}
}  // namespace kr
