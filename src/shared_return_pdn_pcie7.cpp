// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/shared_return_pdn_pcie7.hpp"

#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace kr::pdn {
namespace {
using Vector = std::vector<double>;
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
bool valid(double x) {
    return x >= 0 && std::isfinite(x);
}

// Norton equivalent, current positive from a to b.
struct Companion {
    double g, xl, xc, history = 0, current = 0, cap_v = 0;
};

struct Circuit {
    std::vector<Vector> lower;
    std::vector<Companion> elements;

    Circuit(const Network& net, double dt) {
        const auto n = net.nodes;
        require(n && n <= 1024, "invalid dense circuit size");
        lower.assign(n + 1, Vector(n + 1));
        std::vector<std::vector<std::size_t>> dc(n + 1);
        for (const auto& [a, b, r, l, c] : net.branches) {
            require(a <= n && b <= n && a != b && valid(r) && valid(l) && valid(c) && (r || l || c) &&
                        (dt || (!l && !c)),
                    "invalid branch");
            if (!c) {
                dc[a].push_back(b);
                dc[b].push_back(a);
            }
            double xl = l ? 2 * l / dt : 0, xc = c ? dt / (2 * c) : 0;
            double g = 1 / (r + xl + xc);
            elements.push_back({g, xl, xc});
            lower[a][a] += g;
            lower[b][b] += g;
            lower[std::max(a, b)][std::min(a, b)] -= g;
        }
        std::vector<std::size_t> order{0};
        std::vector<bool> seen(n + 1);
        seen[0] = true;
        for (std::size_t i = 0; i < order.size(); ++i)
            for (auto j : dc[order[i]])
                if (!seen[j]) {
                    order.push_back(j);
                    seen[j] = true;
                }
        require(order.size() == n + 1, "floating DC node");

        // Ground row and column are eliminated. Reuse this Cholesky factor
        // across all aggressors or time steps.
        for (std::size_t i = 1; i <= n; ++i) {
            for (std::size_t j = 1; j <= i; ++j) {
                double& x = lower[i][j];
                for (std::size_t k = 1; k < j; ++k) x -= lower[i][k] * lower[j][k];
                if (i == j) {
                    require(valid(x) && x > 0, "singular circuit");
                    x = std::sqrt(x);
                } else
                    x /= lower[j][j];
            }
        }
    }
    void solve(Vector& v) const {
        v[0] = 0;
        for (std::size_t i = 1; i < v.size(); ++i) {
            for (std::size_t j = 1; j < i; ++j) v[i] -= lower[i][j] * v[j];
            v[i] /= lower[i][i];
        }
        for (std::size_t i = v.size() - 1; i > 0; --i) {
            for (std::size_t j = i + 1; j < v.size(); ++j) v[i] -= lower[j][i] * v[j];
            v[i] /= lower[i][i];
            require(std::isfinite(v[i]), "unstable circuit");
        }
    }
};
} // namespace

std::vector<Bounce> shared_return(const Network& net, const std::vector<Return>& loads) {
    Circuit circuit(net, 0);
    std::vector<Bounce> result;
    std::set<std::string> names;
    for (const auto& [name, node, amps] : loads) {
        require(!name.empty() && names.insert(name).second && node <= net.nodes && valid(amps), "invalid rail");
        result.push_back({name, 0, {}});
    }
    for (const auto& load : loads) {
        Vector v(net.nodes + 1);
        v[load.node] = load.amps;
        circuit.solve(v);
        for (std::size_t i = 0; i < loads.size(); ++i) {
            const double mv = 1000 * v[loads[i].node];
            result[i].contribution_mv[load.rail] = mv;
            result[i].total_mv += mv;
            require(valid(result[i].total_mv), "invalid bounce");
        }
    }
    return result;
}

Droop transient(const Network& net, const std::vector<Port>& ports, double dt, std::size_t steps) {
    require(valid(dt) && dt > 0 && steps && steps <= 10000000 && valid(steps * dt) && !ports.empty(),
            "invalid sweep");
    Circuit circuit(net, dt);
    Droop out;
    std::set<std::string> names;
    for (const auto& p : ports) {
        require(!p.group.empty() && names.insert(p.group).second && p.supply <= net.nodes &&
                    p.ground <= net.nodes && p.supply != p.ground && valid(p.amps) && valid(p.rise_s) &&
                    p.rise_s >= dt && valid(p.start_s) && p.start_s + p.rise_s <= dt * steps,
                "invalid pin group");
        out.ports.push_back({p.group});
    }
    Vector v(net.nodes + 1);
    for (std::size_t step = 1; step <= steps; ++step) {
        double t = step * dt;
        std::fill(v.begin(), v.end(), 0);
        for (const auto& p : ports) {
            double current = p.amps * std::clamp((t - p.start_s) / p.rise_s, 0., 1.);
            v[p.supply] -= current;
            v[p.ground] += current;
        }
        for (std::size_t j = 0; j < net.branches.size(); ++j) {
            const auto& b = net.branches[j];
            v[b.a] -= circuit.elements[j].history;
            v[b.b] += circuit.elements[j].history;
        }
        circuit.solve(v);
        for (std::size_t j = 0; j < net.branches.size(); ++j) {
            const auto& b = net.branches[j];
            auto& e = circuit.elements[j];
            double drop = v[b.a] - v[b.b], i = e.g * drop + e.history;
            e.cap_v += e.xc * (i + e.current);
            e.current = i;
            // vL[n+1] = xl*(i[n+1]-i[n]) - vL[n]
            e.history = e.g * (drop + (e.xl - e.xc - b.ohm) * i - 2 * e.cap_v);
        }
        for (std::size_t i = 0; i < ports.size(); ++i) {
            double mv = 1000 * (v[ports[i].ground] - v[ports[i].supply]);
            require(std::isfinite(mv), "invalid droop");
            if (mv > out.ports[i].mv) out.ports[i] = {ports[i].group, mv, t};
        }
    }
    out.worst = *std::max_element(out.ports.begin(), out.ports.end(),
                                  [](const Peak& a, const Peak& b) { return a.mv < b.mv; });
    return out;
}

Trial compare(const Budget& total, const std::vector<Section>& path,
              const std::map<std::string, Budget>& allocations) {
    require(!path.empty(), "empty channel");
    Trial out;
    out.min_ohm = path.front().impedance_ohm;
    std::set<std::string> ids;
    auto check = [&](const std::string& id, const Budget& b, double loss, double delay, double skew, double z) {
        require(valid(b.loss_db) && valid(b.delay_ps) && valid(b.skew_ps) && valid(b.impedance_ohm) &&
                    valid(b.tolerance_ohm) && b.impedance_ohm > b.tolerance_ohm,
                "invalid budget");
        auto limit = [&](const char* metric, double x, double max) {
            require(valid(x), "invalid channel measurement");
            if (x > max) out.overruns.push_back({id, metric, x, max, x - max});
        };
        limit("loss_db", loss, b.loss_db);
        limit("delay_ps", delay, b.delay_ps);
        limit("skew_ps", std::abs(skew), b.skew_ps);
        limit("impedance_error_ohm", std::abs(z - b.impedance_ohm), b.tolerance_ohm);
    };
    for (const auto& s : path) {
        require(!s.id.empty() && ids.insert(s.id).second && s.impedance_ohm > 0, "invalid section");
        auto it = allocations.find(s.id);
        check(s.id, it == allocations.end() ? total : it->second, s.loss_db, s.delay_ps, s.signed_skew_ps,
              s.impedance_ohm);
        out.loss_db += s.loss_db;
        out.delay_ps += s.delay_ps;
        out.signed_skew_ps += s.signed_skew_ps;
        out.min_ohm = std::min(out.min_ohm, s.impedance_ohm);
        out.max_ohm = std::max(out.max_ohm, s.impedance_ohm);
    }
    for (const auto& [id, b] : allocations) require(ids.contains(id), "missing routed section");
    const double worst =
        (total.impedance_ohm - out.min_ohm > out.max_ohm - total.impedance_ohm) ? out.min_ohm : out.max_ohm;
    check("", total, out.loss_db, out.delay_ps, out.signed_skew_ps, worst);
    return out;
}

Trial compare_route(const Budget& budget, const RoutedPairLeg& leg, std::vector<Section> models,
                    const std::map<std::string, Budget>& allocations) {
    require(leg.complete && !leg.has_branches && leg.errors.empty(), "unresolved route");
    std::map<std::string, double> lengths;
    for (const auto& span : leg.spans) {
        require(valid(span.length_um) && span.length_um > 0, "invalid routed length");
        lengths[span.segment_uuid] += span.length_um;
    }
    std::set<std::string> vias;
    for (const auto& via : leg.vias)
        require(via.transition_permitted && vias.insert(via.via_uuid).second && !lengths.contains(via.via_uuid),
                "invalid via transition");
    for (auto& model : models) {
        if (model.kind == Kind::Via) {
            require(vias.erase(model.id), "unknown via");
            continue;
        }
        auto it = lengths.find(model.id);
        require(model.kind == Kind::Trace && it != lengths.end(), "unknown segment");
        double mm = it->second / 1000;
        model.loss_db *= mm;
        model.delay_ps *= mm;
        model.signed_skew_ps *= mm;
        lengths.erase(it);
    }
    require(lengths.empty() && vias.empty(), "missing extraction model");
    return compare(budget, models, allocations);
}

const Profile& profile(Link link) {
    // Internal screening allocations at half Nyquist and Nyquist. CEI uses
    // the nominal 224 Gb/s point. CUDIMM uses the 6400 MT/s DQ speed bin.
    static const Profile profiles[] = {
        {Link::Pcie7,
         1,
         "PCIe Gen 7",
         "PAM4",
         128,
         {{"Gen 7", "board screen"}, {{16, 18, 10}, {32, 36, 6}}, 1, 85, 8.5, {}, {}, {}}},
        {Link::Cei224G,
         1,
         "CEI-224G",
         "PAM4",
         224,
         {{"224G", "board screen"}, {{28, 14, 10}, {56, 28, 6}}, 0.8, 100, 10, {}, {}, {}}},
        {Link::Ddr5Cudimm,
         1,
         "DDR5 CUDIMM",
         "NRZ",
         6.4,
         {{"DDR5-6400", "DQ screen"}, {{1.6, 3, 12}, {3.2, 6, 8}}, 10, 40, 4, {}, {}, {}}}};
    for (const auto& p : profiles)
        if (p.link == link) return p;
    throw std::invalid_argument("unknown link");
}

Status assess(Link link, const Model& package, const Model& channel, const ChannelMeasurement& route) {
    const auto& mask = profile(link).mask;
    if (!route.signed_skew_ps || !std::isfinite(*route.signed_skew_ps) || !route.impedance_ohm ||
        !valid(*route.impedance_ohm) || !*route.impedance_ohm)
        return Status::Unassessed;
    bool fail = std::abs(*route.signed_skew_ps) > *mask.skew_ps ||
                std::abs(*route.impedance_ohm - *mask.impedance_ohm) > *mask.tolerance_ohm;
    for (const auto& k : mask.knots) {
        double loss = 0;
        for (const Model* m : {&package, &channel}) {
            if (m->id.empty()) return Status::Unassessed;
            bool found = false;
            double last = 0;
            for (const auto& p : m->samples) {
                if (!valid(p.ghz) || p.ghz <= last || !p.insertion_db || !p.return_db || !valid(*p.insertion_db) ||
                    !valid(*p.return_db))
                    return Status::Unassessed;
                last = p.ghz;
                if (p.ghz == k.ghz) {
                    found = true;
                    loss += *p.insertion_db;
                    fail |= *p.return_db < *k.return_db;
                }
            }
            if (!found) return Status::Unassessed;
        }
        fail |= loss > *k.insertion_db;
    }
    return fail ? Status::Fail : Status::Pass;
}
} // namespace kr::pdn
