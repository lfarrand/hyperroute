// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hs_channel_reach_cphy.hpp"
#include "kr/xsignal.hpp"
#include <algorithm>
#include <cmath>
#include <set>

namespace kr {
namespace {
bool positive(double a) { return std::isfinite(a) && a > 0; }
bool valid(double a) { return std::isfinite(a) && a >= 0; }

// Interpolate only inside a strictly ordered, fully specified table.
template <class T, class X, class Y>
std::optional<double> sample(const std::vector<T>& table, double x, X key, Y value) {
    std::optional<double> result;
    for (size_t i = 0; i < table.size(); ++i) {
        double b = key(table[i]), y = value(table[i]);
        if (!std::isfinite(b) || !std::isfinite(y)) return {};
        if (i && b <= key(table[i - 1])) return {};
        if (x == b) result = y;
        if (i && key(table[i - 1]) < x && x < b) {
            double a = key(table[i - 1]);
            result = std::lerp(value(table[i - 1]), y, (x - a) / (b - a));
        }
    }
    return result;
}

TrioMatrix multiply(const TrioMatrix& a, const TrioMatrix& b) {
    TrioMatrix r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k) r[i][j] += a[i][k] * b[k][j];
    return r;
}
std::optional<TrioMatrix> inverse(const TrioMatrix& m) {
    // Principal minors also reject singular or nonphysical L/C inputs.
    TrioMatrix a{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            if (m[i][j] != m[j][i]) return {};
            a[j][i] = m[(i + 1) % 3][(j + 1) % 3] * m[(i + 2) % 3][(j + 2) % 3] -
                      m[(i + 1) % 3][(j + 2) % 3] * m[(i + 2) % 3][(j + 1) % 3];
        }
    double det = m[0][0] * a[0][0] + m[0][1] * a[1][0] + m[0][2] * a[2][0];
    if (!positive(m[0][0]) || !positive(a[2][2]) || !positive(det)) return {};
    for (auto& row : a)
        for (double& v : row) v /= det;
    return a;
}

// Newton iteration for the positive matrix solution of Z C Z = L.
// Starting at C^-1 is equivalent to starting the transformed square
// root (C^1/2 L C^1/2)^1/2 at the identity.
std::optional<TrioMatrix> impedance(const TrioMatrix& l, const TrioMatrix& c) {
    auto ci = inverse(c);
    if (!ci || !inverse(l)) return {};
    auto z = *ci;
    for (int n = 0; n < 40; ++n) {
        auto zi = inverse(z);
        if (!zi) return {};
        auto next = multiply(multiply(l, *zi), *ci);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j <= i; ++j) z[i][j] = z[j][i] = 0.5 * z[i][j] + 0.25 * (next[i][j] + next[j][i]);
        auto test = multiply(multiply(z, c), z);
        bool ok = true;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                ok &= std::abs(test[i][j] - l[i][j]) <= 1e-10 * std::max(1., std::abs(l[i][j]));
        if (ok) return z;
    }
    return {};
}
} // namespace

std::optional<double> passive_reach_mm(double budget, double fixed, double slope) {
    if (!valid(budget) || !valid(fixed) || !positive(slope)) return {};
    double mm = 25.4 * std::max(0., budget - fixed) / slope;
    if (!valid(mm)) return {};
    return mm;
}

ReachReport audit_reach(const ReachModel& m) {
    ReachReport r;
    double jitter = m.launch_jitter_ps, loss = 0;
    r.third_mhz = 1.5 * m.rate_mbps;
    if (!positive(r.third_mhz) || !valid(jitter) || m.ordered_parts.empty()) return {};
    int recovered = 0;
    bool last_redriver = false;
    auto check = [&](const EyeBudget& b, const char* endpoint) {
        if (!valid(b.loss_db) || !valid(b.jitter_ps) || !valid(loss) || !valid(jitter)) return false;
        r.eyes.push_back({endpoint, loss, jitter, b.loss_db - loss, b.jitter_ps - jitter});
        if (loss > b.loss_db || jitter > b.jitter_ps)
            r.issues.emplace_back(std::string("si.eye.") + endpoint);
        return true;
    };
    auto span = [&](const LossSpan& s) {
        if (!valid(s.length_mm) || !valid(s.fixed_db) || !valid(s.jitter_ps) || !valid(s.db_per_in) ||
            (s.length_mm > 0 && s.db_per_in == 0 && !(s.via && s.fixed_db > 0)) ||
            (s.via && !positive(s.length_mm)))
            return false;
        loss += s.length_mm * s.db_per_in / 25.4 + s.fixed_db;
        jitter += s.jitter_ps;
        return true;
    };
    for (const auto& p : m.ordered_parts) {
        if (auto trace = std::get_if<LossSpan>(&p)) {
            if (!span(*trace)) return {};
        } else if (auto a = std::get_if<Repeater>(&p)) {
            last_redriver = a->type == Repeater::Type::Redriver;
            if (!check(a->input, last_redriver ? "redriver_input" : "retimer_input") ||
                !valid(a->output_jitter_ps) || !valid(a->equalization_db))
                return {};
            if (last_redriver) {
                loss = std::max(0., loss - a->equalization_db);
                jitter += a->output_jitter_ps;
            } else {
                ++recovered;
                loss = 0;
                jitter = a->output_jitter_ps;
            }
        } else if (auto d = std::get_if<DataClamp>(&p)) {
            for (auto [v, c] : d->cj_v_pf)
                if (!positive(c)) return {};
            auto c = sample(
                d->cj_v_pf, d->operating_v, [](auto t) { return t.first; }, [](auto t) { return t.second; });
            if (!c || !positive(d->ceiling_pf)) return {};
            r.capacitances_pf.push_back(*c);
            if (*c > d->ceiling_pf) r.issues.emplace_back("si.esd_capacitance");
        } else if (auto rail = std::get_if<RailClamp>(&p)) {
            if (!positive(rail->hold_min_v) || !positive(rail->rail_max_v)) return {};
            if (rail->hold_min_v <= rail->rail_max_v) r.issues.emplace_back("si.snapback_latch");
        } else {
            auto& cmc = std::get<DifferentialChoke>(p);
            if (!valid(cmc.max_loss_db) || !valid(-cmc.max_conversion_db)) return {};
            for (auto s : cmc.samples)
                if (!positive(s.mhz) || !valid(-s.sdd21_db) || !valid(-s.scd21_db)) return {};
            auto f = [](auto s) { return s.mhz; };
            auto dm = [](auto s) { return s.sdd21_db; };
            auto fundamental = sample(cmc.samples, m.rate_mbps / 2, f, dm);
            auto third = sample(cmc.samples, r.third_mhz, f, dm);
            auto conversion = sample(cmc.samples, r.third_mhz, f, [](auto s) { return s.scd21_db; });
            if (!fundamental || !third || !conversion) return {};
            loss -= *fundamental;
            if (-*third > cmc.max_loss_db) r.issues.emplace_back("si.cmc_third_harmonic");
            auto base_conversion = sample(cmc.samples, m.rate_mbps / 2, f, [](auto s) { return s.scd21_db; });
            double worst = std::max(*base_conversion, *conversion);
            for (auto s : cmc.samples)
                if (s.mhz >= m.rate_mbps / 2 && s.mhz <= r.third_mhz) worst = std::max(worst, s.scd21_db);
            if (worst > cmc.max_conversion_db) r.issues.emplace_back("si.cmc_mode_conversion");
        }
    }
    if (m.usb4 && last_redriver) r.issues.emplace_back("si.usb4_redriver_last_before_port");
    if (m.usb4 && recovered > 2) r.issues.emplace_back("si.usb4_retimer_limit");
    if (!check(m.port, "port") || !span(m.cable) || !check(m.far_end, "far_end")) return {};
    r.status = r.issues.empty() ? "pass" : "fail";
    return r;
}

ReachReport audit_reach(const XSignalMeasurement& signal, const ReachModel& m) {
    if (!signal.connected || signal.ambiguous_branch || signal.polarity_swapped ||
        !valid(signal.copper_length_mm))
        return {};
    double length = 0;
    size_t via = 0, component = 0;
    for (auto& p : m.ordered_parts) {
        std::string ref;
        if (auto s = std::get_if<LossSpan>(&p)) {
            if (s->via) {
                if (via >= signal.vias.size() || !positive(signal.vias[via].barrel_length_mm) ||
                    std::abs(s->length_mm - signal.vias[via].barrel_length_mm) > 1e-6)
                    return {};
                ++via;
            } else
                length += s->length_mm;
            ref = s->series_ref;
            if (ref.empty()) continue;
        } else if (auto a = std::get_if<Repeater>(&p))
            ref = a->series_ref;
        else if (auto choke = std::get_if<DifferentialChoke>(&p))
            ref = choke->series_ref;
        else
            continue; // shunt protection is not a series bridge
        if (component >= signal.series_components.size() || ref.empty()) return {};
        auto& part = signal.series_components[component++];
        if (part.ref != ref ||
            (part.kind == "common_mode_choke" && !std::holds_alternative<DifferentialChoke>(p)))
            return {};
    }
    if (component != signal.series_components.size() || via != signal.vias.size() ||
        std::abs(length - signal.copper_length_mm) > 1e-6)
        return {};
    return audit_reach(m);
}

TrioReport extract_trio(const CphyTrio& t) {
    TrioReport r;
    std::set<std::string> names;
    for (auto& w : t.wires) {
        if (w.name.empty() || w.name.find_first_of(" \r\n\t\f\v") == 0 ||
            w.name.find_last_of(" \r\n\t\f\v") == w.name.size() - 1 || !names.insert(w.name).second ||
            !positive(w.length_mm) || !valid(w.package_ps))
            return {};
        if (!r.channel.name.empty()) r.channel.name += "/";
        r.channel.name += w.name;
    }
    auto z = impedance(t.l_ph_mm, t.c_pf_mm);
    if (!z || !t.continuous_return || !valid(t.intra_gap_w) || !valid(t.inter_gap_w)) return {};
    // Two distinct edges connect all three wires. One edge describes only a pair.
    // Keep the diagonal reference for calibration. It cannot prove compliance.
    int edges = 0;
    for (int i = 0; i < 3; ++i) {
        int j = (i + 1) % 3;
        if (t.l_ph_mm[i][j] != 0 || t.c_pf_mm[i][j] != 0) ++edges;
    }
    if (edges == 1) return {};
    auto delay = multiply(*z, t.c_pf_mm);
    for (int i = 0; i < 3; ++i) {
        int j = (i + 1) % 3;
        double ohm = (*z)[i][i] + (*z)[j][j] - 2 * (*z)[i][j];
        if (!positive(ohm)) return {};
        r.pair_ohm[i] = ohm;
        const double worst = r.channel.impedance_ohm.value_or(t.target_ohm);
        const double deviation = std::abs(ohm - t.target_ohm);
        const double previous = std::abs(worst - t.target_ohm);
        if (!r.channel.impedance_ohm || deviation > previous || (deviation == previous && ohm < worst))
            r.channel.impedance_ohm = ohm;
    }
    // First temporal moment of each differential response for all six
    // three-level excitations. Z*C is the multiconductor delay operator.
    std::array<int, 3> drive{-1, 0, 1};
    double skew = 0;
    for (auto& state : r.crossings_ps) {
        std::array<double, 3> moment{};
        for (int i = 0; i < 3; ++i) {
            moment[i] = drive[i] * t.wires[i].package_ps;
            for (int j = 0; j < 3; ++j) moment[i] += delay[i][j] * drive[j] * t.wires[i].length_mm;
        }
        for (int i = 0; i < 3; ++i) {
            int j = (i + 1) % 3;
            state[i] = (moment[i] - moment[j]) / (drive[i] - drive[j]);
            if (!positive(state[i])) return {};
        }
        auto [lo, hi] = std::minmax_element(state.begin(), state.end());
        skew = std::max(skew, *hi - *lo);
        std::next_permutation(drive.begin(), drive.end());
    }
    // Round the spread to 12 decimal places in ps. This removes subtraction
    // noise at the limit. Use the same value for the check and the report.
    skew = std::round(skew * 1e12) / 1e12;
    if (!valid(skew)) return {};
    r.channel.signed_skew_ps = skew;
    if (skew > t.max_skew_ps) r.issues.emplace_back("si.trio_skew");
    if (std::abs(*r.channel.impedance_ohm - t.target_ohm) > t.tolerance_ohm)
        r.issues.emplace_back("si.trio_impedance");
    if (t.intra_gap_w < t.min_intra_gap_w || t.inter_gap_w < t.min_inter_gap_w)
        r.issues.emplace_back("si.trio_spacing");
    if (!*t.continuous_return) r.issues.emplace_back("si.trio_return");
    if (!r.issues.empty()) r.status = "fail";
    else if (edges != 0) r.status = "pass";
    return r;
}

std::string validate_combo(const std::vector<ComboPin>& expected, const std::vector<ComboPin>& wired) {
    if ((expected.size() != 9 && expected.size() != 10) || wired.size() != expected.size())
        return "unassessed";
    // The device sets the pin order. Require three full trios, a clock
    // pair and consecutive data pairs in its reference map.
    std::set<std::string> remaining{"A0", "B0", "C0", "A1", "B1", "C1", "A2", "B2", "C2"};
    std::set<std::string> pairs;
    const auto spare = [](const auto& role) { return role == "GND" || role == "NC"; };
    for (const auto& pin : wired)
        if (pin.dphy.empty() || pin.cphy.empty()) return "unassessed";
    for (const auto& pin : expected) {
        if (!spare(pin.cphy) && !remaining.erase(pin.cphy)) return "unassessed";
        if (!spare(pin.dphy) && !pairs.insert(pin.dphy).second) return "unassessed";
    }
    if (!remaining.empty() || !pairs.erase("CK+") || !pairs.erase("CK-") || pairs.empty())
        return "unassessed";
    for (int i = 0; !pairs.empty(); ++i) {
        std::string lane = "D";
        lane += std::to_string(i);
        if (!pairs.erase(lane + "+") || !pairs.erase(lane + "-")) return "unassessed";
    }
    return wired == expected ? "pass" : "fail";
}

ProtocolComplianceReport check_trio(const CphyTrio& t, ProtocolComplianceKit kit,
                                    ChannelMeasurement evidence) {
    evidence.name = t.wires[0].name + "/" + t.wires[1].name + "/" + t.wires[2].name;
    evidence.trio = t;
    kit.channels.push_back(std::move(evidence));
    return check_protocol_kit(kit);
}
} // namespace kr
