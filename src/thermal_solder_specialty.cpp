// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_solder_specialty.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <set>
#include <stdexcept>

namespace kr {
namespace {
constexpr double pi = std::numbers::pi;
bool pos(double x) { return std::isfinite(x) && x > 0; }
bool valid(double x) { return std::isfinite(x) && x >= 0; }
bool finite_values(std::initializer_list<double> values) {
    return std::all_of(values.begin(), values.end(), [](double x) { return std::isfinite(x); });
}

bool cell_ok(const CellModel& c) {
    if (c.chemistry.empty() || !pos(c.capacity_ah) || !valid(c.soc) || c.soc > 1 || !valid(c.ohmic_ohm) ||
        !valid(c.polarization_ohm) || !pos(c.tau_s) || !pos(c.min_v) || !pos(c.max_v) || c.max_v <= c.min_v ||
        !std::isfinite(c.min_charge_c) || c.ocv.empty() || c.ocv.front().first != 0 ||
        c.ocv.back().first != 1)
        return false;
    double last = -1, v = 0;
    for (auto [x, y] : c.ocv) {
        if (!valid(x) || x <= last || !pos(y) || y < v) return false;
        last = x;
        v = y;
    }
    return true;
}
double ocv(const CellModel& c, double x) {
    auto it = std::lower_bound(c.ocv.begin(), c.ocv.end(), x, [](auto p, double t) { return p.first < t; });
    if (it == c.ocv.begin()) return it->second;
    if (it == c.ocv.end()) return c.ocv.back().second;
    auto [a, y] = it[-1];
    return std::lerp(y, it->second, (x - a) / (it->first - a));
}
} // namespace

SolderReport solder_audit(const PlatedJoint& p) {
    if (!pos(p.outer_mm) || !pos(p.hole_mm) || p.outer_mm <= p.hole_mm || !pos(p.barrel_plating_mm) ||
        !pos(p.board_mm) || !pos(p.foil_um) || !p.planes || !pos(p.relief_mm) || !pos(p.plane_radius_mm) ||
        !pos(p.conductivity_w_mk) || !pos(p.heat_capacity_j_m3k) || !pos(p.dwell_s) || !pos(p.contact_k_w) ||
        !finite_values({p.ambient_c, p.liquidus_c, p.tip_c}) || p.liquidus_c <= p.ambient_c)
        return {};
    double radius = p.outer_mm / 2, edge = radius + p.relief_mm;
    if (edge >= p.plane_radius_mm ||
        (p.spokes && (!pos(p.spoke_width_mm) || p.spokes * p.spoke_width_mm > 2 * pi * radius)))
        return {};
    double kt = p.conductivity_w_mk * p.foil_um * 1e-6 * p.planes;
    double ring = std::log(edge / radius) / (2 * pi * kt);
    double bridge = p.spokes ? p.relief_mm / (p.spokes * p.spoke_width_mm * kt) : ring;
    double plane = bridge + std::log(p.plane_radius_mm / edge) / (2 * pi * kt);
    double barrel_area = pi * p.barrel_plating_mm * (p.hole_mm + p.barrel_plating_mm);
    double pad_area = pi * (radius * radius - p.hole_mm * p.hole_mm / 4);
    double capacity = p.heat_capacity_j_m3k * 1e-9 *
                      (pad_area * p.planes * p.foil_um * .001 + barrel_area * p.board_mm) / 2;
    // Two equal thermal masses linked through the plated barrel. Each has
    // half the plane conductance. The iron touches only the near mass.
    double g = 1 / p.contact_k_w, b = p.conductivity_w_mk * .001 * barrel_area / p.board_mm, h = .5 / plane;
    double trace = g + 2 * (h + b), det = g * (h + b) + h * (h + 2 * b);
    double fast = .5 * (trace + std::hypot(g, 2 * b)) / capacity, slow = det / (capacity * capacity * fast);
    auto response = [&](double t) {
        return g * b / det * (fast * (-std::expm1(-slow * t)) - slow * (-std::expm1(-fast * t))) /
               (fast - slow);
    };
    double gain = response(p.dwell_s);
    if (!pos(gain) || gain > 1) return {};
    SolderReport r;
    r.required_tip_c = p.ambient_c + (p.liquidus_c - p.ambient_c) / gain;
    r.far_side_c = p.ambient_c + (p.tip_c - p.ambient_c) * gain;
    r.relief_penalty_k_w = bridge - ring;
    if (!finite_values({r.required_tip_c, r.far_side_c, r.relief_penalty_k_w})) return {};
    if (p.soldered && r.far_side_c >= p.liquidus_c) {
        double lo = 0, hi = p.dwell_s;
        for (int i = 0; i < 64; ++i) {
            double t = (lo + hi) / 2;
            if (p.ambient_c + (p.tip_c - p.ambient_c) * response(t) >= p.liquidus_c)
                hi = t;
            else
                lo = t;
        }
        r.liquidus_s = hi;
    } else if (p.soldered)
        r.issues.emplace_back("assembly.solid_pad_unsolderable");
    else if (p.spokes)
        r.issues.emplace_back("thermal.unnecessary_via_relief");
    r.status = r.issues.empty() ? "pass" : "fail";
    return r;
}

CoolingReport advise_jumpers(double sink, double power, double bare, double voltage,
                             const std::vector<JumperLayout>& options) {
    if (!std::isfinite(sink) || !pos(power) || !pos(bare) || !valid(voltage) || options.empty()) return {};
    CoolingReport r;
    for (auto& option : options) {
        if (option.name.empty()) return {};
        std::set<std::string> sites;
        CoolingOption result{option.name, sink, 0, {}};
        double conductance = 1 / bare;
        bool isolated = true;
        for (auto& j : option.bridges) {
            if (j.hot_net.empty() || j.cold_net.empty() || j.hot_net == j.cold_net ||
                j.perimeter_site.empty() || !sites.insert(j.perimeter_site).second || !pos(j.body_k_w) ||
                !valid(j.interface_k_w) || !valid(j.spread_k_w) || !valid(j.capacitance_pf) ||
                !pos(j.isolation_v))
                return {};
            isolated &= j.isolation_v >= voltage;
            double g = 1 / (j.body_k_w + 2 * j.interface_k_w + j.spread_k_w);
            conductance += g;
            result.total_pf += j.capacitance_pf;
            result.heat_w.push_back(g);
        }
        if (!isolated) continue;
        double delta = power / conductance;
        result.hot_c += delta;
        if (!pos(delta) || !finite_values({result.hot_c, result.total_pf})) return {};
        for (double& heat : result.heat_w) heat *= delta;
        r.ranked.push_back(result);
    }
    std::stable_sort(r.ranked.begin(), r.ranked.end(), [](auto& a, auto& b) { return a.hot_c < b.hot_c; });
    r.status = r.ranked.empty() ? "fail" : "assessed";
    return r;
}

MissionReport run_mission(const BatteryMission& m) {
    MissionReport r;
    size_t n = m.cells.size();
    if (!n || m.events.empty()) return {};
    for (auto& c : m.cells) {
        if (!cell_ok(c)) return {};
        r.soc.push_back(c.soc);
    }
    r.voltage_v.resize(n);
    r.sag_v.resize(n);
    for (auto& e : m.events) {
        if (!pos(e.seconds) || !finite_values({e.current_a, e.temperature_c}) || e.balance_a.size() != n)
            return {};
        for (auto a : e.balance_a)
            if (!std::isfinite(a + e.current_a)) return {};
    }
    for (auto& e : m.events) {
        double remaining = e.seconds;
        while (remaining > 0) {
            double step = remaining;
            auto current = [&](size_t i) { return e.current_a + e.balance_a[i]; };
            auto soc = [&](size_t i, double t) {
                return r.soc[i] - current(i) * t / (3600 * m.cells[i].capacity_ah);
            };
            auto voltage = [&](size_t i, double t) {
                auto& c = m.cells[i];
                double sag =
                    std::lerp(r.sag_v[i], current(i) * c.polarization_ohm, -std::expm1(-t / c.tau_s));
                return ocv(c, soc(i, t)) - current(i) * c.ohmic_ohm - sag;
            };
            // Integrate one linear OCV interval at a time. Never let a
            // pack-average terminal voltage mask the earliest cell trip.
            for (size_t i = 0; i < n; ++i) {
                auto& c = m.cells[i];
                if (current(i) == 0) continue;
                for (auto [x, y] : c.ocv) {
                    double t = (r.soc[i] - x) * (3600 * c.capacity_ah) / current(i);
                    if (t > 1e-10) step = std::min(step, t);
                }
            }
            for (size_t i = 0; i < n; ++i) {
                auto& c = m.cells[i];
                auto reason = [&](double t) -> const char* {
                    if (current(i) < 0 && e.temperature_c < c.min_charge_c) return "cold_charge";
                    double v = voltage(i, t);
                    if (v > c.max_v || (current(i) < 0 && (v >= c.max_v || soc(i, t) >= 1)))
                        return "overcharge";
                    if (v < c.min_v || (current(i) > 0 && (v <= c.min_v || soc(i, t) <= 0)))
                        return "discharge_cutoff";
                    return nullptr;
                };
                if (auto initial = reason(0)) {
                    step = 0;
                    r.cutoff_cell = i;
                    r.reason = initial;
                    break;
                }
                if (auto trip = reason(step)) {
                    double lo = 0, hi = step;
                    for (int k = 0; k < 60; ++k) {
                        double mid = (lo + hi) / 2;
                        if (reason(mid))
                            hi = mid;
                        else
                            lo = mid;
                    }
                    step = hi;
                    r.cutoff_cell = i;
                    r.reason = trip;
                }
            }
            double balance = 0;
            r.pack_v = 0;
            for (size_t i = 0; i < n; ++i) {
                auto& c = m.cells[i];
                double next = soc(i, step), target = current(i) * c.polarization_ohm;
                double fraction = -std::expm1(-step / c.tau_s);
                double integral =
                    step * ((ocv(c, r.soc[i]) + ocv(c, next)) / 2 - current(i) * c.ohmic_ohm - target) -
                    (r.sag_v[i] - target) * c.tau_s * fraction;
                balance += e.balance_a[i] * integral / 3600;
                r.energy_wh += e.current_a * integral / 3600;
                r.voltage_v[i] = voltage(i, step);
                r.pack_v += r.voltage_v[i];
                r.soc[i] = next;
                r.sag_v[i] = std::lerp(r.sag_v[i], target, fraction);
                if (!finite_values({next, r.sag_v[i], r.pack_v, balance, r.energy_wh})) return {};
            }
            if (balance < -1e-12) return {}; // active transfer cannot create energy
            r.balance_wh += balance;
            r.charge_ah += e.current_a * step / 3600;
            r.seconds += step;
            if (r.seconds > 0) r.average_a = r.charge_ah * 3600 / r.seconds;
            if (!finite_values({r.balance_wh, r.charge_ah, r.seconds, r.average_a})) return {};
            if (r.cutoff_cell) {
                r.status = "cutoff";
                return r;
            }
            if (remaining - step == remaining) return {};
            remaining -= step;
        }
    }
    r.status = "pass";
    return r;
}

SimoReport schedule_simo(const SimoSchedule& m) {
    size_t n = m.rails.size();
    if (!n || m.cycle.empty()) return {};
    SimoReport r;
    std::vector<double> first(n, -1), end(n), service(n), charge(n);
    r.unattended_us.resize(n);
    double t = 0;
    for (auto p : m.cycle) {
        if (p.rail >= n || !pos(p.duration_us) || !pos(p.charge_uc)) return {};
        size_t i = p.rail;
        if (first[i] < 0)
            first[i] = t;
        else
            r.unattended_us[i] = std::max(r.unattended_us[i], t - end[i]);
        t += p.duration_us;
        end[i] = t;
        service[i] += p.duration_us;
        charge[i] += p.charge_uc;
    }
    // Integrate a constant delivery rate during each packet. The largest
    // cyclic deficit includes short packets that cannot refill the output.
    // A second cycle catches a deficit crossing the arbitration boundary.
    if (!pos(t)) return {};
    std::vector<double> deficit(n), peak(n), last(n);
    double clock = 0;
    for (int round = 0; round < 2; ++round)
        for (auto p : m.cycle) {
            size_t i = p.rail;
            double load = m.rails[i].load_a;
            deficit[i] += load * (clock - last[i]);
            peak[i] = std::max(peak[i], deficit[i]);
            deficit[i] = std::max(0., deficit[i] + load * p.duration_us - p.charge_uc);
            peak[i] = std::max(peak[i], deficit[i]);
            clock += p.duration_us;
            last[i] = clock;
        }
    for (size_t i = 0; i < n; ++i) {
        auto rail = m.rails[i];
        if (!valid(rail.load_a) || !pos(rail.capacitance_uf) || !valid(rail.esr_ohm) || !pos(rail.limit_mv))
            return {};
        if (first[i] < 0) {
            if (rail.load_a > 0) r.starved.push_back(i);
            r.unattended_us[i] = t;
        } else {
            r.unattended_us[i] = std::max(r.unattended_us[i], first[i] + t - end[i]);
            r.utilization += rail.load_a * service[i] / charge[i];
        }
        double missing_charge = std::max(peak[i], rail.load_a * r.unattended_us[i]);
        double mv = 1000 * (missing_charge / rail.capacitance_uf + rail.load_a * rail.esr_ohm);
        if (!valid(mv) || !valid(r.utilization) || !valid(charge[i])) return {};
        r.droop_mv.push_back(mv);
        if (first[i] >= 0 && (charge[i] < rail.load_a * t || mv > rail.limit_mv)) r.starved.push_back(i);
    }
    r.status = r.starved.empty() && r.utilization <= 1 ? "pass" : "fail";
    return r;
}

TecReport solve_tec(const TecStack& m) {
    auto& stages = m.cold_to_hot;
    size_t n = stages.size();
    if (!n || !pos(m.cold_k) || !pos(m.hot_k)) return {};
    for (auto& s : stages)
        if (!pos(s.alpha_v_k) || !pos(s.resistance_ohm) || !pos(s.conductance_w_k) ||
            !std::isfinite(s.mean_a) || !valid(s.rms_a) || s.rms_a < std::abs(s.mean_a))
            return {};
    auto joule = [](auto& s) { return s.rms_a * s.rms_a * s.resistance_ohm; };
    // Qh(i-1) = Qc(i) at every internal junction gives a tridiagonal
    // temperature system. Refuse non-positive thermal pivots.
    std::vector<double> t(n + 1), upper(n);
    t[0] = m.cold_k;
    t[n] = m.hot_k;
    for (size_t i = 1; i < n; ++i) {
        auto& a = stages[i - 1];
        auto& b = stages[i];
        double k = a.conductance_w_k, h = b.conductance_w_k;
        double pivot = k + h + b.alpha_v_k * b.mean_a - a.alpha_v_k * a.mean_a - k * upper[i - 1];
        if (!pos(pivot)) return {};
        upper[i] = h / pivot;
        t[i] = (.5 * (joule(a) + joule(b)) + k * t[i - 1]) / pivot;
    }
    for (size_t i = n - 1; i > 0; --i) t[i] += upper[i] * t[i + 1];
    TecReport r;
    for (size_t i = 0; i < n; ++i) {
        auto& s = stages[i];
        double dt = t[i + 1] - t[i], heat = joule(s);
        double qc = s.alpha_v_k * t[i] * s.mean_a - .5 * heat - s.conductance_w_k * dt;
        double v = s.alpha_v_k * dt + s.resistance_ohm * s.mean_a;
        double power = s.alpha_v_k * dt * s.mean_a + heat; // mean(VI), not mean(V) mean(I)
        if (!pos(t[i]) || !finite_values({qc, qc + power, v, power, heat})) return {};
        r.stages.push_back({t[i], t[i + 1], qc, qc + power, v, power, heat});
    }
    r.status = "assessed";
    return r;
}
TecReport matched_teg(double cold, double hot, double alpha, double ohm, double k) {
    if (!pos(ohm) || hot <= cold) return {};
    double current = -alpha * (hot - cold) / (2 * ohm);
    return solve_tec({cold, hot, {{alpha, ohm, k, current, std::abs(current)}}});
}

TagReport audit_tag(const TagLink& m) {
    if (!pos(m.mhz) || !pos(m.distance_m) || !pos(m.eirp_w) || !valid(m.polarization_db) ||
        !valid(m.detuning_db) || !pos(m.wake_uw) || !pos(m.write_uw) || !pos(m.reader_floor_w) ||
        !m.state_a || !m.state_b || !(std::abs(*m.state_a) <= 1) || !(std::abs(*m.state_b) <= 1))
        return {};
    TagReport r;
    double path = 299.792458 / (4 * pi * m.mhz * m.distance_m);
    double one_way = path * path * std::pow(10., (m.tag_gain_dbi - m.polarization_db - m.detuning_db) / 10);
    r.forward_uw = 1e6 * m.eirp_w * one_way;
    r.echo_w = m.eirp_w * one_way * one_way * std::pow(10., m.receive_gain_dbi / 10) *
               std::norm(*m.state_a - *m.state_b) / 4;
    r.wake_m = m.distance_m * std::sqrt(r.forward_uw / m.wake_uw);
    r.write_m = m.distance_m * std::sqrt(r.forward_uw / m.write_uw);
    r.return_m = m.distance_m * std::sqrt(std::sqrt(r.echo_w / m.reader_floor_w));
    if (!pos(r.forward_uw) || !valid(r.echo_w) || !finite_values({r.wake_m, r.write_m, r.return_m}))
        return {};
    r.awake = r.forward_uw >= m.wake_uw;
    r.writable = r.awake && r.forward_uw >= m.write_uw;
    r.readable = r.awake && r.echo_w >= m.reader_floor_w;
    r.status = "assessed";
    return r;
}

namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
const Json& typed(const Json& v, Kind kind) {
    if (v.kind != kind) throw std::invalid_argument("wrong specialty input type");
    return v;
}
double number(const Json& v) { return typed(v, Kind::Number).num_val; }
double field(const Json& v, const char* key) { return number(v.obj_val.at(key)); }
const auto& array(const Json& v, const char* key) { return typed(v.obj_val.at(key), Kind::Array).arr_val; }
std::string label(const Json& v, const char* key) { return typed(v.obj_val.at(key), Kind::String).str_val; }
std::pair<double, double> pair_value(const Json& v) {
    if (v.arr_val.size() != 2) throw std::invalid_argument("expected tuple");
    return {number(v.arr_val[0]), number(v.arr_val[1])};
}
} // namespace

std::optional<SpecialtyInput> parse_specialty(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) return {};
    try {
        auto kind = label(root, "kind");
        if (kind == "battery") {
            BatteryMission m;
            for (auto& c : array(root, "cells")) {
                CellModel cell{label(c, "chemistry"),
                               field(c, "capacity_ah"),
                               field(c, "soc"),
                               field(c, "ohmic_ohm"),
                               field(c, "polarization_ohm"),
                               field(c, "tau_s"),
                               field(c, "min_v"),
                               field(c, "max_v"),
                               field(c, "min_charge_c"),
                               {}};
                for (auto& p : array(c, "ocv")) cell.ocv.push_back(pair_value(p));
                m.cells.push_back(cell);
            }
            for (auto& e : array(root, "events")) {
                MissionEvent event{field(e, "seconds"), field(e, "current_a"), field(e, "temperature_c"), {}};
                for (auto& a : array(e, "balance_a")) event.balance_a.push_back(number(a));
                m.events.push_back(event);
            }
            return m;
        }
        if (kind == "simo") {
            SimoSchedule m;
            for (auto& r : array(root, "rails"))
                m.rails.push_back({field(r, "load_a"), field(r, "capacitance_uf"), field(r, "esr_ohm"),
                                   field(r, "limit_mv")});
            for (auto& p : array(root, "cycle")) {
                double i = field(p, "rail");
                if (i < 0 || i >= m.rails.size() || std::floor(i) != i) return {};
                m.cycle.push_back({static_cast<size_t>(i), field(p, "duration_us"), field(p, "charge_uc")});
            }
            return m;
        }
        if (kind == "tec") {
            TecStack m{field(root, "cold_k"), field(root, "hot_k"), {}};
            for (auto& s : array(root, "cold_to_hot"))
                m.cold_to_hot.push_back({field(s, "alpha_v_k"), field(s, "resistance_ohm"),
                                         field(s, "conductance_w_k"), field(s, "mean_a"), field(s, "rms_a")});
            return m;
        }
        if (kind == "rfid") {
            auto state = [&](const char* key) {
                auto [x, y] = pair_value(root.obj_val.at(key));
                return std::complex<double>(x, y);
            };
            return TagLink{field(root, "mhz"),
                           field(root, "distance_m"),
                           field(root, "eirp_w"),
                           field(root, "receive_gain_dbi"),
                           field(root, "tag_gain_dbi"),
                           field(root, "polarization_db"),
                           field(root, "detuning_db"),
                           field(root, "wake_uw"),
                           field(root, "write_uw"),
                           field(root, "reader_floor_w"),
                           state("state_a"),
                           state("state_b")};
        }
    } catch (const std::logic_error&) {
        return {};
    }
    return {};
}
} // namespace kr
