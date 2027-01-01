// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multidomain_pdn_gen7.hpp"

#include "kr/dc_drop_bottleneck.hpp"
#include "kr/kicad_pcb.hpp"
#include "sparse_lu.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::pdn {
namespace {
using Vector = std::vector<double>;
void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}
bool valid(double x) {
    return x >= 0 && std::isfinite(x);
}

bool named(const std::string& id) {
    return id.find_first_not_of(" \t\r\n\v\f") != std::string::npos;
}

void validate(const Network& net) {
    require(net.nodes && net.nodes <= 1024, "invalid circuit size");
    for (const auto& [a, b, r, l, c] : net.branches)
        require(a <= net.nodes && b <= net.nodes && a != b && valid(r) && valid(l) && valid(c) &&
                    (r || l || c),
                "invalid branch");
}

void validate_ports(const Network& net, const std::vector<Port>& ports) {
    require(!ports.empty() && ports.size() <= 1024, "invalid port count");
    std::set<std::string> names;
    for (const auto& p : ports)
        require(named(p.group) && names.insert(p.group).second && p.supply <= net.nodes &&
                    p.ground <= net.nodes && p.supply != p.ground,
                "invalid pin group");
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
        validate(net);
        lower.assign(n + 1, Vector(n + 1));
        std::vector<std::vector<std::size_t>> dc(n + 1);
        for (const auto& [a, b, r, l, c] : net.branches) {
            if (!dt && c) continue;
            require(dt || r > 0, "shorted DC branch");
            if (!c) {
                dc[a].push_back(b);
                dc[b].push_back(a);
            }
            double xl = dt && l ? 2 * l / dt : 0, xc = c ? dt / (2 * c) : 0;
            double g = 1 / (r + xl + xc);
            require(std::isfinite(g) && g > 0, "invalid conductance");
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
    require(!loads.empty(), "missing rails");
    Circuit circuit(net, 0);
    std::vector<Bounce> result;
    std::set<std::string> names;
    for (const auto& [name, node, amps] : loads) {
        require(named(name) && names.insert(name).second && node <= net.nodes && valid(amps), "invalid rail");
        result.push_back({name, 0, {}});
    }
    for (const auto& load : loads) {
        Vector v(net.nodes + 1);
        v[load.node] = load.amps;
        circuit.solve(v);
        // A positive pivot alone cannot detect a lost current split.
        // Check KCL from branch voltage differences before reporting mV.
        Vector residual(net.nodes + 1);
        residual[load.node] = load.amps;
        for (const auto& b : net.branches) {
            if (b.farad) continue;
            const double amps = (v[b.a] - v[b.b]) / b.ohm;
            residual[b.a] -= amps;
            residual[b.b] += amps;
        }
        for (std::size_t i = 1; i <= net.nodes; ++i)
            require(std::abs(residual[i]) <= 1e-12 + 1e-8 * load.amps, "unstable DC current split");
        for (std::size_t i = 0; i < loads.size(); ++i) {
            const double mv = 1000 * v[loads[i].node];
            result[i].contribution_mv[load.rail] = mv;
            result[i].total_mv += mv;
            require(valid(result[i].total_mv), "invalid bounce");
        }
    }
    return result;
}

Return thermal_return(const DcNetSolveResult& rail, std::size_t tap) {
    require(rail.ok && named(rail.net) && valid(rail.total_current_a) &&
                std::abs(rail.current_imbalance_a) <= 1e-6 * rail.total_current_a,
            "need a balanced thermal DC rail");
    return {rail.net, tap, rail.total_current_a};
}

std::vector<Bounce> extracted_return(const dc_drop::Network& copper, std::size_t reference,
                                     std::vector<Return> loads) {
    const auto n = copper.nodes.size();
    require(n > 1 && n <= 1025 && reference < n, "invalid return mesh");
    // Use the DC extractor's fill checks, stackup, plating and resistivity.
    // A zero load obtains the validated resistances without a supply bias.
    const auto result = dc_drop::solve(copper, copper.nodes[reference].id,
                                       {"return", 0, {{copper.nodes[reference == 0 ? 1 : 0].id, 0}}});
    require(result.status == dc_drop::Status::Solved, "unresolved return copper");
    auto index = [reference](std::size_t i) { return i == reference ? 0 : i == 0 ? reference : i; };
    Network mesh{n - 1, {}};
    for (const auto& b : result.branches)
        mesh.branches.push_back({index(b.copper.from), index(b.copper.to), b.resistance_ohm});
    for (auto& load : loads) load.node = index(load.node);
    return shared_return(mesh, loads);
}

ImpedanceMatrix port_impedance(const Network& net, const std::vector<Port>& ports, double hz) {
    using Complex = std::complex<double>;
    validate(net);
    validate_ports(net, ports);
    const double omega = 2 * std::numbers::pi * hz;
    require(valid(omega) && omega > 0, "invalid frequency");
    // Stamp each series branch into Y. Keep a unit row for the reference.
    SpiceCsc<Complex> y(net.nodes + 1, [&](auto add) {
        add(0, 0, 1);
        for (const auto& [a, b, r, l, c] : net.branches) {
            const Complex z{r, omega * l - (c ? 1 / (omega * c) : 0)};
            require(std::isfinite(std::abs(z)) && std::abs(z) > 0, "invalid AC branch");
            const auto g = 1.0 / z;
            if (a) add(a, a, g);
            if (b) add(b, b, g);
            if (a && b) {
                add(a, b, -g);
                add(b, a, -g);
            }
        }
    });
    // Z = B^T Y^-1 B. Each column of B drives one differential ampere.
    SpiceSparseLU<Complex> lu;
    ImpedanceMatrix z(ports.size(), std::vector<Complex>(ports.size()));
    for (std::size_t j = 0; j < ports.size(); ++j) {
        std::vector<Complex> rhs(net.nodes + 1);
        rhs[ports[j].supply] = 1;
        rhs[ports[j].ground] = -1;
        rhs[0] = 0;
        const auto v = lu.solve(y, rhs, j);
        for (std::size_t i = 0; i < ports.size(); ++i) {
            z[i][j] = v[ports[i].supply] - v[ports[i].ground];
            require(std::isfinite(std::abs(z[i][j])), "invalid port impedance");
        }
    }
    return z;
}

Droop transient(const Network& net, const std::vector<Port>& ports, double dt, std::size_t steps,
                const Observer& observe) {
    require(valid(dt) && dt > 0 && steps && steps <= 10000000 && valid(steps * dt), "invalid sweep");
    validate_ports(net, ports);
    Circuit circuit(net, dt);
    Droop out;
    std::vector<Sample> samples(ports.size());
    std::set<std::size_t> restarts;
    auto corner = [&](double time) {
        double index = time / dt;
        const double nearest = std::round(index);
        if (std::abs(index - nearest) <= 8 * std::numeric_limits<double>::epsilon() * index)
            index = nearest;
        require(valid(index) && index <= steps, "ramp outside sweep");
        restarts.insert(static_cast<std::size_t>(index) + 1);
        restarts.insert(static_cast<std::size_t>(std::ceil(index)) + 1);
    };
    for (const auto& p : ports) {
        require(valid(p.amps) && valid(p.rise_s) && p.rise_s >= dt && valid(p.start_s),
                "invalid load ramp");
        corner(p.start_s);
        corner(p.start_s + p.rise_s);
        out.ports.push_back({p.group});
    }
    Vector v(net.nodes + 1);
    auto advance = [&](double t, bool half_step) {
        std::fill(v.begin(), v.end(), 0);
        for (const auto& p : ports) {
            double current = p.amps * std::clamp((t - p.start_s) / p.rise_s, 0., 1.);
            v[p.supply] -= current;
            v[p.ground] += current;
        }
        for (std::size_t j = 0; j < net.branches.size(); ++j) {
            const auto& b = net.branches[j];
            auto& e = circuit.elements[j];
            if (half_step) e.history = e.g * (e.xl * e.current - e.cap_v);
            v[b.a] -= e.history;
            v[b.b] += e.history;
        }
        circuit.solve(v);
        for (std::size_t j = 0; j < net.branches.size(); ++j) {
            const auto& b = net.branches[j];
            auto& e = circuit.elements[j];
            double drop = v[b.a] - v[b.b], i = e.g * drop + e.history;
            e.cap_v += e.xc * (half_step ? i : i + e.current);
            e.current = i;
            // vL[n+1] = xl*(i[n+1]-i[n]) - vL[n]
            e.history = e.g * (drop + (e.xl - e.xc - b.ohm) * i - 2 * e.cap_v);
        }
    };
    for (std::size_t step = 1; step <= steps; ++step) {
        // Restart after each change of slope. Two backward Euler half steps
        // use the same conductance matrix and suppress trapezoidal ringing.
        const bool restart = restarts.contains(step);
        if (restart) advance((step - 0.5) * dt, true);
        const double t = step * dt;
        advance(t, restart);
        for (std::size_t i = 0; i < ports.size(); ++i) {
            double mv = 1000 * (v[ports[i].ground] - v[ports[i].supply]);
            samples[i] = {mv, 1000 * v[ports[i].ground]};
            require(std::isfinite(mv) && std::isfinite(samples[i].ground_mv), "invalid droop");
            if (mv > out.ports[i].mv) out.ports[i] = {ports[i].group, mv, t};
        }
        if (observe) observe(t, samples);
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
        require(named(s.id) && ids.insert(s.id).second && s.impedance_ohm > 0, "invalid section");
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

namespace {
void scale_route(const RoutedPairLeg& leg, std::vector<Section>& models) {
    require(leg.complete && !leg.has_branches && leg.errors.empty() &&
                !leg.unused_segment_count && !leg.unused_via_count,
            "unresolved route");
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
}
} // namespace

Trial compare_route(const Budget& budget, const RoutedPairLeg& leg, std::vector<Section> models,
                    const std::map<std::string, Budget>& allocations) {
    scale_route(leg, models);
    return compare(budget, models, allocations);
}

LayoutTrial compare_layout(const Budget& budget, const std::vector<PlannedSection>& plan,
                           const RoutedPairLeg& leg, std::vector<Section> models) {
    require(plan.size() == models.size(), "incomplete trial binding");
    scale_route(leg, models);
    LayoutTrial out;
    using Layers = std::pair<std::string, std::string>;
    std::map<std::string, Layers> actual;
    std::vector<std::pair<double, std::string>> order;
    // At equal distances the via precedes the outgoing trace. Preserve
    // extraction order within a stack of vias.
    for (const auto& via : leg.vias) {
        require(named(via.from_layer) && named(via.to_layer) && via.from_layer != via.to_layer &&
                    valid(via.dist_along_leg_um),
                "missing via span");
        actual.emplace(via.via_uuid, Layers{via.from_layer, via.to_layer});
        order.emplace_back(via.dist_along_leg_um, via.via_uuid);
    }
    for (const auto& span : leg.spans) {
        require(named(span.layer) && valid(span.start_dist_um), "missing trace layer");
        auto [it, inserted] = actual.emplace(span.segment_uuid, Layers{span.layer, {}});
        require(it->second.first == span.layer, "inconsistent trace layers");
        if (inserted) order.emplace_back(span.start_dist_um, span.segment_uuid);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::map<std::string, Budget> allocations;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        const auto& id = models[i].id;
        const auto& slot = plan[i];
        require(named(slot.layer) &&
                    (slot.to_layer.empty() || (named(slot.to_layer) && slot.to_layer != slot.layer)),
                "invalid planned layers");
        allocations.emplace(id, slot.budget);
        out.routed_order.push_back(order[i].second);
        out.order_changed |= order[i].second != id;
        if (actual.at(id) != Layers{slot.layer, slot.to_layer}) out.layer_changes.push_back(id);
    }
    out.electrical = compare(budget, models, allocations);
    out.measured = std::move(models);
    return out;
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
         {{"PCI-SIG PCI Express 7.0 v1.0",
           "HyperRoute PDN7 r1, PCIe"},
          {{16, 18, 10}, {32, 36, 6}}, 1, 85, 8.5, {}, {}, {}}},
        {Link::Cei224G,
         1,
         "CEI-224G",
         "PAM4",
         224,
         {{"OIF-FD-CEI-224G-01.0",
           "HyperRoute PDN7 r1, CEI"},
          {{28, 14, 10}, {56, 28, 6}}, 0.8, 100, 10, {}, {}, {}}},
        {Link::Ddr5Cudimm,
         1,
         "DDR5 CUDIMM",
         "NRZ",
         6.4,
         {{"JEDEC PC5-6400 CUDIMM raw card C0", "HyperRoute PDN7 r1, DQ"},
          {{1.6, 3, 12}, {3.2, 6, 8}}, 10, 40, 4, {}, {}, {}}}};
    for (const auto& p : profiles)
        if (p.link == link) return p;
    throw std::invalid_argument("unknown link");
}

ProtocolComplianceReport assess_report(Link link, const Model& package, const Model& channel,
                                       const ChannelMeasurement& route) {
    const auto& p = profile(link);
    const auto& mask = p.mask;
    ProtocolComplianceReport out{p.name, mask.source.revision, std::to_string(p.revision),
                                 "unassessed", {}, {}, {}};
    auto complete = [&](const Model& model) {
        if (!named(model.id)) return false;
        double last = 0;
        std::size_t knot = 0;
        for (const auto& point : model.samples) {
            if (!valid(point.ghz) || point.ghz <= last || !point.insertion_db || !point.return_db ||
                !valid(*point.insertion_db) || !valid(*point.return_db))
                return false;
            last = point.ghz;
            if (knot < mask.knots.size() && last == mask.knots[knot].ghz) ++knot;
        }
        return knot == mask.knots.size();
    };
    if (!complete(package)) out.issues.emplace_back("Missing or invalid package S-parameters");
    if (!complete(channel)) out.issues.emplace_back("Missing or invalid channel S-parameters");
    if (named(package.id) && package.id == channel.id) out.issues.emplace_back("Duplicate model ID");
    if (!route.signed_skew_ps || !std::isfinite(*route.signed_skew_ps) || !route.impedance_ohm ||
        !valid(*route.impedance_ohm) || !*route.impedance_ohm)
        out.issues.emplace_back("Missing or invalid route skew or impedance");
    if (!out.issues.empty()) return out;

    out.status = "pass";
    auto check = [&](const std::string& signal, const char* metric, const char* unit, double actual,
                     double limit, bool minimum, std::optional<double> ghz = {}) {
        const double margin = minimum ? actual - limit : limit - actual;
        if (margin < 0) out.status = "fail";
        out.channel_checks.push_back({{}, {}, signal, metric, unit, mask.source, actual, limit, margin,
                                      margin < 0 ? "fail" : "pass", {}, ghz, minimum ? "minimum" : "maximum"});
    };
    check(route.name, "skew", "ps", std::abs(*route.signed_skew_ps), *mask.skew_ps, false);
    check(route.name, "impedance_error", "ohm", std::abs(*route.impedance_ohm - *mask.impedance_ohm),
          *mask.tolerance_ohm, false);
    for (const auto& k : mask.knots) {
        double loss = 0;
        for (const Model* model : {&package, &channel}) {
            const auto& point = *std::find_if(model->samples.begin(), model->samples.end(),
                                              [&](const auto& x) { return x.ghz == k.ghz; });
            loss += *point.insertion_db;
            check(model->id, "return_loss", "dB", *point.return_db, *k.return_db, true, k.ghz);
        }
        if (!std::isfinite(loss)) {
            out.issues.emplace_back("Invalid combined insertion loss");
            out.status = "unassessed";
            return out;
        }
        check(route.name, "insertion_loss", "dB", loss, *k.insertion_db, false, k.ghz);
    }
    return out;
}

Status assess(Link link, const Model& package, const Model& channel, const ChannelMeasurement& route) {
    const auto report = assess_report(link, package, channel, route);
    if (report.status == "pass") return Status::Pass;
    if (report.status == "fail") return Status::Fail;
    return Status::Unassessed;
}
} // namespace kr::pdn
