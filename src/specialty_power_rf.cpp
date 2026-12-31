// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/specialty_power_rf.hpp"
#include "strict_json.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <iomanip>
#include <iterator>
#include <locale>
#include <sstream>
#include <type_traits>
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
    if (c.chemistry.find_first_not_of(' ') == std::string::npos ||
        std::any_of(c.chemistry.begin(), c.chemistry.end(), [](unsigned char ch) { return ch < 32; }) ||
        !pos(c.capacity_ah * 3600) || !valid(c.soc) || c.soc > 1 || !valid(c.ohmic_ohm) ||
        !valid(c.polarization_ohm) || !pos(c.tau_s) || !pos(c.min_v) || !pos(c.max_v) || c.max_v <= c.min_v ||
        !std::isfinite(c.min_charge_c) || c.min_charge_c <= -273.15 || c.ocv.empty() ||
        c.ocv.front().first != 0 || c.ocv.back().first != 1)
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

bool valid_input(const BatteryMission& m) {
    if (m.cells.empty() || m.events.empty() || !std::all_of(m.cells.begin(), m.cells.end(), cell_ok))
        return false;
    for (const auto& e : m.events) {
        if (!pos(e.seconds) || !finite_values({e.current_a, e.temperature_c}) || e.temperature_c <= -273.15 ||
            e.balance_a.size() != m.cells.size())
            return false;
        bool donor = false, receiver = false;
        for (size_t i = 0; i < m.cells.size(); ++i) {
            donor |= e.balance_a[i] > 0;
            receiver |= e.balance_a[i] < 0;
            const double a = e.current_a + e.balance_a[i];
            if (!finite_values({a, a * m.cells[i].ohmic_ohm, a * m.cells[i].polarization_ohm})) return false;
        }
        if (receiver && !donor) return false;
    }
    return true;
}

bool valid_input(const SimoSchedule& m) {
    if (m.rails.empty() || m.cycle.empty()) return false;
    for (const auto& rail : m.rails)
        if (!valid(rail.load_a) || !pos(rail.capacitance_uf) || !valid(rail.esr_ohm) || !pos(rail.limit_mv))
            return false;
    for (const auto& p : m.cycle)
        if (p.rail >= m.rails.size() || !pos(p.duration_us) || !pos(p.charge_uc)) return false;
    return true;
}

bool valid_input(const TecStack& m) {
    if (m.cold_to_hot.empty() || !pos(m.cold_k) || !pos(m.hot_k) || m.hot_k < m.cold_k) return false;
    for (const auto& s : m.cold_to_hot)
        if (!pos(s.alpha_v_k) || !pos(s.resistance_ohm) || !pos(s.conductance_w_k) ||
            !std::isfinite(s.mean_a) || !valid(s.rms_a) || s.rms_a < std::abs(s.mean_a))
            return false;
    return true;
}

bool valid_input(const MatchedTeg& m) {
    return pos(m.cold_k) && pos(m.hot_k) && m.hot_k > m.cold_k && pos(m.alpha_v_k) && pos(m.resistance_ohm) &&
           pos(m.conductance_w_k);
}

bool valid_input(const TagLink& m) {
    return m.mhz >= 300 && m.mhz <= 3000 && pos(m.distance_m) && pos(m.eirp_w) &&
           finite_values({m.receive_gain_dbi, m.tag_gain_dbi}) && valid(m.polarization_db) &&
           valid(m.detuning_db) && pos(m.wake_uw) && pos(m.write_uw) && pos(m.reader_floor_w) && m.state_a &&
           m.state_b && std::abs(*m.state_a) <= 1 && std::abs(*m.state_b) <= 1;
}

} // namespace

MissionReport run_mission(const BatteryMission& m) {
    if (!valid_input(m)) return {};
    MissionReport r;
    size_t n = m.cells.size();
    for (const auto& c : m.cells) r.soc.push_back(c.soc);
    r.voltage_v.resize(n);
    r.sag_v.resize(n);
    struct Knot {
        double time, soc;
    };
    std::vector<Knot> knots(n);
    for (auto& e : m.events) {
        double remaining = e.seconds;
        while (remaining > 0) {
            double step = remaining;
            auto current = [&](size_t i) { return e.current_a + e.balance_a[i]; };
            // Stop the interval at the next OCV point of any cell.
            for (size_t i = 0; i < n; ++i) {
                const auto& c = m.cells[i];
                const auto key = &std::pair<double, double>::first;
                auto point = c.ocv.end();
                if (current(i) < 0) point = std::ranges::upper_bound(c.ocv, r.soc[i], {}, key);
                if (current(i) > 0 && r.soc[i] > 0)
                    point = std::prev(std::ranges::lower_bound(c.ocv, r.soc[i], {}, key));
                knots[i] = {std::numeric_limits<double>::infinity(), r.soc[i]};
                if (point == c.ocv.end()) continue;
                const double t = (r.soc[i] - point->first) * (3600 * c.capacity_ah) / current(i);
                if (!(t > 0)) return {};
                knots[i] = {t, point->first};
                step = std::min(step, t);
            }
            auto soc = [&](size_t i, double t) {
                // Use the exact curve coordinate at a knot. This prevents a second tiny step.
                if (t == knots[i].time) return knots[i].soc;
                return r.soc[i] - current(i) * t / (3600 * m.cells[i].capacity_ah);
            };
            auto voltage = [&](size_t i, double t) {
                const auto& c = m.cells[i];
                const double sag =
                    std::lerp(r.sag_v[i], current(i) * c.polarization_ohm, -std::expm1(-t / c.tau_s));
                return ocv(c, soc(i, t)) - current(i) * c.ohmic_ohm - sag;
            };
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
                // After a load change, the RC voltage can oppose the OCV slope.
                // Test the extremum before the endpoint to find the first trip.
                const double slope = (ocv(c, soc(i, step)) - ocv(c, r.soc[i])) / step;
                const double delta = r.sag_v[i] - current(i) * c.polarization_ohm;
                const double ratio = delta == 0 ? 0 : -slope * c.tau_s / delta;
                const double turn = ratio > 0 && ratio < 1 ? -c.tau_s * std::log(ratio) : step;
                const double limit = turn < step && reason(turn) ? turn : step;
                if (auto trip = reason(limit)) {
                    double lo = 0, hi = limit;
                    for (int k = 0; k < 60; ++k) {
                        double mid = std::midpoint(lo, hi);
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
            double balance = 0, transferred = 0;
            r.pack_v = 0;
            for (size_t i = 0; i < n; ++i) {
                auto& c = m.cells[i];
                double next = soc(i, step), target = current(i) * c.polarization_ohm;
                double fraction = -std::expm1(-step / c.tau_s);
                double integral =
                    step * ((ocv(c, r.soc[i]) + ocv(c, next)) / 2 - current(i) * c.ohmic_ohm - target) -
                    (r.sag_v[i] - target) * c.tau_s * fraction;
                const double cell_wh = e.balance_a[i] * integral / 3600;
                balance += cell_wh;
                transferred += std::abs(cell_wh);
                r.energy_wh += e.current_a * integral / 3600;
                r.voltage_v[i] = voltage(i, step);
                r.pack_v += r.voltage_v[i];
                r.soc[i] = next;
                r.sag_v[i] = std::lerp(r.sag_v[i], target, fraction);
                if (!finite_values({next, r.sag_v[i], r.pack_v, balance, r.energy_wh})) return {};
            }
            // Reject net energy gain outside the rounding error of the sum.
            if (!std::isfinite(transferred) || balance < -1e-12 * transferred) return {};
            r.balance_wh += std::max(0., balance);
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
    if (!valid_input(m)) return {};
    SimoReport r;
    std::vector<double> first(n, -1), end(n), service(n), charge(n);
    r.unattended_us.resize(n);
    double t = 0;
    for (auto p : m.cycle) {
        if (t + p.duration_us <= t) return {};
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
    // Each packet supplies charge at a constant rate.
    // The second cycle includes deficits across the cycle boundary.
    if (!pos(2 * t)) return {};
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
    if (!valid_input(m)) return {};
    auto joule = [](auto& s) { return s.rms_a * s.rms_a * s.resistance_ohm; };
    // Qh(i-1) equals Qc(i) at each junction. Solve the tridiagonal system.
    // Reject a stack if a pivot is zero or negative.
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
        // Use the mean of the instantaneous power for PWM.
        double power = s.alpha_v_k * dt * s.mean_a + heat;
        if (!pos(t[i]) || !finite_values({qc, qc + power, v, power, heat})) return {};
        if (i > 0 && std::abs(r.stages.back().qh_w - qc) > 1e-9 * std::max(1.0, std::abs(qc))) return {};
        r.stages.push_back({t[i], t[i + 1], qc, qc + power, v, power, heat});
    }
    r.status = "assessed";
    return r;
}
TecReport matched_teg(const MatchedTeg& m) {
    if (!valid_input(m)) return {};
    const double current = -0.5 * m.alpha_v_k * (m.hot_k - m.cold_k) / m.resistance_ohm;
    return solve_tec({m.cold_k,
                      m.hot_k,
                      {{m.alpha_v_k, m.resistance_ohm, m.conductance_w_k, current, std::abs(current)}}});
}

TecReport matched_teg(double cold, double hot, double alpha, double ohm, double k) {
    return matched_teg({cold, hot, alpha, ohm, k});
}

TagReport audit_tag(const TagLink& m) {
    if (!valid_input(m)) return {};
    TagReport r;
    // The return path has the same tag gain and losses as the forward path.
    double path = 299.792458 / (4 * pi * m.mhz * m.distance_m);
    double one_way = path * path * std::pow(10., (m.tag_gain_dbi - m.polarization_db - m.detuning_db) / 10);
    r.forward_uw = 1e6 * m.eirp_w * one_way;
    // The differential wave amplitude is half the change in reflection coefficient.
    r.echo_w = m.eirp_w * one_way * one_way * std::pow(10., m.receive_gain_dbi / 10) *
               std::norm(*m.state_a - *m.state_b) / 4;
    r.wake_m = m.distance_m * std::sqrt(r.forward_uw / m.wake_uw);
    r.write_m = m.distance_m * std::sqrt(r.forward_uw / m.write_uw);
    r.return_m = m.distance_m * std::sqrt(std::sqrt(r.echo_w / m.reader_floor_w));
    if (!pos(r.forward_uw) || !valid(r.echo_w) || (r.echo_w == 0 && *m.state_a != *m.state_b) ||
        !finite_values({r.wake_m, r.write_m, r.return_m}))
        return {};
    r.read_m = std::min(r.wake_m, r.return_m);
    r.awake = r.forward_uw >= m.wake_uw;
    r.writable = r.awake && r.forward_uw >= m.write_uw;
    r.readable = r.awake && r.echo_w >= m.reader_floor_w;
    r.status = "assessed";
    return r;
}

namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using Pair = std::pair<double, double>;
using State = std::optional<std::complex<double>>;

// Use the same field list to read and write each object. Require all fields.
template <class T, class Field> void fields(T& x, Field field) {
    using Type = std::remove_const_t<T>;
    if constexpr (std::is_same_v<Type, BatteryMission>) {
        field("cells", x.cells);
        field("events", x.events);
    } else if constexpr (std::is_same_v<Type, CellModel>) {
        field("chemistry", x.chemistry);
        field("capacity_ah", x.capacity_ah);
        field("soc", x.soc);
        field("ohmic_ohm", x.ohmic_ohm);
        field("polarization_ohm", x.polarization_ohm);
        field("tau_s", x.tau_s);
        field("min_v", x.min_v);
        field("max_v", x.max_v);
        field("min_charge_c", x.min_charge_c);
        field("ocv", x.ocv);
    } else if constexpr (std::is_same_v<Type, MissionEvent>) {
        field("seconds", x.seconds);
        field("current_a", x.current_a);
        field("temperature_c", x.temperature_c);
        field("balance_a", x.balance_a);
    } else if constexpr (std::is_same_v<Type, SimoSchedule>) {
        field("rails", x.rails);
        field("cycle", x.cycle);
    } else if constexpr (std::is_same_v<Type, SimoRail>) {
        field("load_a", x.load_a);
        field("capacitance_uf", x.capacitance_uf);
        field("esr_ohm", x.esr_ohm);
        field("limit_mv", x.limit_mv);
    } else if constexpr (std::is_same_v<Type, SimoPacket>) {
        field("rail", x.rail);
        field("duration_us", x.duration_us);
        field("charge_uc", x.charge_uc);
    } else if constexpr (std::is_same_v<Type, TecStack>) {
        field("cold_k", x.cold_k);
        field("hot_k", x.hot_k);
        field("cold_to_hot", x.cold_to_hot);
    } else if constexpr (std::is_same_v<Type, Thermoelectric> || std::is_same_v<Type, MatchedTeg>) {
        if constexpr (std::is_same_v<Type, MatchedTeg>) {
            field("cold_k", x.cold_k);
            field("hot_k", x.hot_k);
        } else {
            field("mean_a", x.mean_a);
            field("rms_a", x.rms_a);
        }
        field("alpha_v_k", x.alpha_v_k);
        field("resistance_ohm", x.resistance_ohm);
        field("conductance_w_k", x.conductance_w_k);
    } else {
        static_assert(std::is_same_v<Type, TagLink>);
        field("mhz", x.mhz);
        field("distance_m", x.distance_m);
        field("eirp_w", x.eirp_w);
        field("receive_gain_dbi", x.receive_gain_dbi);
        field("tag_gain_dbi", x.tag_gain_dbi);
        field("polarization_db", x.polarization_db);
        field("detuning_db", x.detuning_db);
        field("wake_uw", x.wake_uw);
        field("write_uw", x.write_uw);
        field("reader_floor_w", x.reader_floor_w);
        field("state_a", x.state_a);
        field("state_b", x.state_b);
    }
}

double number(const Json& value) {
    if (value.kind != Kind::Number) throw std::invalid_argument("Expected a number");
    return value.num_val;
}

template <class T> void decode(const Json& value, T& x, bool root = false) {
    if constexpr (std::is_same_v<T, double>) {
        x = number(value);
    } else if constexpr (std::is_same_v<T, size_t>) {
        const double i = number(value);
        if (i < 0 || i >= static_cast<double>(std::numeric_limits<size_t>::max()) || std::floor(i) != i)
            throw std::invalid_argument("Invalid rail index");
        x = static_cast<size_t>(i);
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (value.kind != Kind::String) throw std::invalid_argument("Expected a string");
        x = value.str_val;
    } else if constexpr (std::is_same_v<T, Pair> || std::is_same_v<T, State>) {
        if (value.arr_val.size() != 2) throw std::invalid_argument("Expected two numbers");
        const double a = number(value.arr_val[0]), b = number(value.arr_val[1]);
        if constexpr (std::is_same_v<T, Pair>)
            x = {a, b};
        else
            x.emplace(a, b);
    } else if constexpr (requires { x.emplace_back(); }) {
        if (value.kind != Kind::Array) throw std::invalid_argument("Expected an array");
        for (const auto& item : value.arr_val) decode(item, x.emplace_back());
    } else {
        size_t count = root ? 1 : 0;
        fields(x, [&](const char* key, auto& member) {
            decode(value.obj_val.at(key), member);
            ++count;
        });
        if (value.obj_val.size() != count) throw std::invalid_argument("Unknown specialty field");
    }
}

template <class T> void encode(std::ostream& out, const T& x, const char* kind = nullptr) {
    if constexpr (std::is_arithmetic_v<T>) {
        // The JSON reader treats both signs of zero as zero.
        out << (x == 0 ? T{} : x);
    } else if constexpr (std::is_same_v<T, std::string>) {
        out << std::quoted(x);
    } else if constexpr (std::is_same_v<T, Pair>) {
        out << '[';
        encode(out, x.first);
        out << ',';
        encode(out, x.second);
        out << ']';
    } else if constexpr (std::is_same_v<T, State>) {
        encode(out, Pair{x->real(), x->imag()});
    } else if constexpr (requires { x.begin(); }) {
        out << '[';
        bool first = true;
        for (const auto& item : x) {
            if (!first) out << ',';
            encode(out, item);
            first = false;
        }
        out << ']';
    } else {
        out << '{';
        if (kind) out << R"("kind":)" << std::quoted(kind);
        bool first = !kind;
        fields(x, [&](const char* key, const auto& member) {
            if (!first) out << ',';
            out << std::quoted(key) << ':';
            encode(out, member);
            first = false;
        });
        out << '}';
    }
}

template <class T> constexpr const char* kind_name = nullptr;
template <> constexpr const char* kind_name<BatteryMission> = "battery";
template <> constexpr const char* kind_name<SimoSchedule> = "simo";
template <> constexpr const char* kind_name<TecStack> = "tec";
template <> constexpr const char* kind_name<TagLink> = "rfid";
template <> constexpr const char* kind_name<MatchedTeg> = "matched_teg";

} // namespace

std::optional<SpecialtyInput> parse_specialty(std::string_view json) {
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) return {};
    try {
        const auto& kind = root.obj_val.at("kind").str_val;
        SpecialtyInput input;
        if (kind == kind_name<SimoSchedule>)
            input.emplace<SimoSchedule>();
        else if (kind == kind_name<TecStack>)
            input.emplace<TecStack>();
        else if (kind == kind_name<TagLink>)
            input.emplace<TagLink>();
        else if (kind == kind_name<MatchedTeg>)
            input.emplace<MatchedTeg>();
        else if (kind != kind_name<BatteryMission>)
            return {};
        auto read = [&](auto& x) {
            decode(root, x, true);
            return valid_input(x);
        };
        if (!std::visit(read, input)) return {};
        return input;
    } catch (const std::logic_error&) {
        return {};
    }
}

std::optional<std::string> specialty_json(const SpecialtyInput& input) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    auto write = [&]<class T>(const T& x) {
        if (!valid_input(x)) return false;
        encode(out, x, kind_name<T>);
        return true;
    };
    if (!std::visit(write, input)) return {};
    return out.str();
}

} // namespace kr
