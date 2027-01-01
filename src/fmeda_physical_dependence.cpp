// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/fmeda_physical_dependence.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace kr::dfa {
namespace {
void require(bool ok, const std::string& reason) {
    if (!ok)
        throw std::invalid_argument(reason);
}

bool named(const std::string& text) {
    return text.find_first_not_of(" \t\r\n") != std::string::npos;
}

bool positive(double x) {
    return std::isfinite(x) && x > 0;
}

bool point(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

std::string label(const Pad& p) {
    return p.ref + "." + p.pin;
}

const Pad& terminal(const Board& board, const std::string& ref, const std::string& pin) {
    const Pad* found = nullptr;
    for (const auto& p : board.pads) {
        if (p.ref != ref || p.pin != pin)
            continue;
        require(!found, "Duplicate pad " + label(p));
        require(named(pin) && point(p.pos) && !p.copper.empty() &&
                    board.pad_place(p) == PadPlace::OnBoard && p.net >= 0 &&
                    size_t(p.net) < board.nets.size(),
                "Invalid pad " + label(p));
        const auto& net = board.nets[p.net];
        require(named(net.name) &&
                    std::count(net.pads.begin(), net.pads.end(), &p - board.pads.data()) == 1,
                "Missing net connection at " + label(p));
        found = &p;
    }
    require(found, "Missing pad " + ref + "." + pin);
    return *found;
}

struct Bound {
    const Pad &signal, &supply, &ground, &connector;
    std::map<int, std::string> clocks;
    const FixedWire* wire = nullptr;
};

Bound bind_channel(const Board& board, const Study& study, const std::string& ref, size_t index) {
    const auto& c = study.channels[index];
    const auto& part = study.safety.bom.at(ref);
    require(part.rail && named(*part.rail) && part.package && named(*part.package) && part.connector &&
                named(*part.connector) && part.x_mm && part.y_mm,
            "Incomplete layout for " + ref);
    Bound b{terminal(board, ref, c.signal_pin),
            terminal(board, ref, c.supply_pin),
            terminal(board, ref, c.return_pin),
            terminal(board, *part.connector, c.connector_pin),
            {}};
    require(b.connector.net == b.signal.net && board.nets[b.supply.net].name == *part.rail &&
                norm(b.signal.pos - Vec2{*part.x_mm, *part.y_mm} * 1000) <= kZeroGap,
            "Layout does not match the BOM for " + ref);
    std::set<int> nets{b.signal.net, b.supply.net, b.ground.net};
    require(nets.size() == 3 && !c.timing_sources.empty(), "Missing channel nets for " + ref);
    for (const auto& [pin, source] : c.timing_sources) {
        const auto& input = terminal(board, ref, pin);
        require(named(source) && nets.insert(input.net).second &&
                    std::ranges::any_of(board.pads,
                                        [&](const Pad& p) {
                                            return p.ref == source && p.net == input.net && source != ref &&
                                                   &terminal(board, source, p.pin) == &p;
                                        }),
                "Missing timing source at " + label(input));
        b.clocks.emplace(input.net, source);
    }
    for (const auto& p : board.pads)
        if (p.ref == ref && p.net >= 0)
            require(p.pin == c.signal_pin || p.pin == c.supply_pin || p.pin == c.return_pin ||
                        c.timing_sources.contains(p.pin),
                    "Unknown pin function at " + label(p));
    const auto on_signal = [&](const auto& item) { return item.net == b.signal.net; };
    require(board.nets[b.signal.net].pads.size() == 2 &&
                std::ranges::count_if(board.pads, on_signal) == 2 &&
                std::ranges::none_of(board.planes, on_signal) &&
                std::ranges::none_of(board.fixed_vias, on_signal),
            "Need one isolated signal route for " + ref);
    for (const auto& wire : board.fixed_wires) {
        if (wire.net != b.signal.net)
            continue;
        require(!b.wire && wire.pts.size() >= 2 && std::ranges::all_of(wire.pts, point) &&
                    positive(wire.width) && valid_length_um(wire.width) && wire.layer >= 0 &&
                    size_t(wire.layer) < board.layers.size(),
                "Invalid signal route for " + ref);
        const auto joins = [&](Vec2 a, Vec2 z) {
            return norm(a - b.signal.pos) <= kZeroGap && norm(z - b.connector.pos) <= kZeroGap;
        };
        require(joins(wire.pts.front(), wire.pts.back()) || joins(wire.pts.back(), wire.pts.front()),
                "Open signal route for " + ref);
        b.wire = &wire;
    }
    require(b.wire, "Missing signal route for " + ref);
    require(named(c.coverage_proof) && positive(c.proof_test_h) &&
                c.proof_test_h <= study.safety.lifetime_h,
            "Missing diagnostic proof or test interval for " + ref);
    return b;
}

double radius(const Pad& p, int layer) {
    require(p.copper.size() == 1, "Need one round contact at " + label(p));
    const auto& face = p.copper.front();
    const auto& shape = face.shape;
    require((face.layer == -1 || face.layer == layer) && shape.kind == Shape::Kind::Circle &&
                positive(shape.r) && valid_length_um(shape.r) && norm(shape.a - p.pos) <= kZeroGap,
            "Invalid contact at " + label(p));
    return shape.r;
}

void spatial(const Study& s, const Bound& a, const Bound& b, Dossier& out) {
    const auto& x = *a.wire;
    const auto& y = *b.wire;
    const auto& ca = a.connector;
    const auto& cb = b.connector;
    const double ra = radius(ca, x.layer), rb = radius(cb, y.layer);
    const double bridge = (norm(ca.pos - cb.pos) - ra - rb) / 1000;
    if (ca.ref == cb.ref || bridge <= s.physical.bridge_mm)
        out.witnesses.push_back(
            {Path::local, "connector " + label(ca) + " " + label(cb), {}, bridge, s.physical.bridge_mm});
    const auto& left = s.safety.bom.at(a.signal.ref);
    const auto& right = s.safety.bom.at(b.signal.ref);
    if (left.package == right.package)
        out.witnesses.push_back({Path::local, "package " + *left.package, {}, 1, 1});
    // Project the two routes onto the board. A strike can cross layers.
    auto copper = [](const Bound& channel, double contact) {
        const auto& w = *channel.wire;
        std::vector<Shape> shapes{Shape::circle(channel.signal.pos, radius(channel.signal, w.layer)),
                                  Shape::circle(channel.connector.pos, contact)};
        for (size_t i = 1; i < w.pts.size(); ++i)
            shapes.push_back(Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2));
        return shapes;
    };
    const auto p = copper(a, ra), q = copper(b, rb);
    double gap = std::numeric_limits<double>::infinity();
    std::string feature;
    for (size_t i = 0; i < p.size(); ++i)
        for (size_t j = 0; j < q.size(); ++j) {
            const double d = dist_shape_shape(p[i], q[j]) / 1000;
            if (d < gap) {
                gap = d;
                feature = "corridor " + label(a.signal) + "/" + std::to_string(i) + " " + label(b.signal) +
                          "/" + std::to_string(j);
            }
        }
    require(std::isfinite(gap), "Unknown route separation");
    if (gap <= s.safety.proximity_mm)
        out.witnesses.push_back({Path::local, feature, {}, gap, s.safety.proximity_mm});
}

void fields(const Board& board, const Physical& p, const Bound& a, const Bound& b, Dossier& out) {
    require(!a.clocks.contains(b.supply.net) && !a.clocks.contains(b.ground.net) &&
                !b.clocks.contains(a.supply.net) && !b.clocks.contains(a.ground.net),
            "Timing input on a power net");
    for (int net : {a.supply.net, a.ground.net})
        if (net == b.supply.net || net == b.ground.net)
            out.witnesses.push_back({Path::power, "net " + board.nets[net].name, {}, 1, 1});
    for (const auto& [i, u] : a.clocks)
        for (const auto& [j, v] : b.clocks)
            if (i == j || u == v)
                out.witnesses.push_back(
                    {Path::timing,
                     "tree " + u + "/" + board.nets[i].name + " " + v + "/" + board.nets[j].name,
                     {},
                     1,
                     1});
    const double drop = p.transfer_ohm * p.step_a;
    const double pickup = p.mutual_h * p.slew_a_s + p.mutual_f * p.slew_v_s * p.victim_ohm;
    require(p.transfer_ohm >= 0 && positive(p.step_a) && positive(p.supply_margin_v) &&
                std::isfinite(drop) && p.mutual_h >= 0 && p.mutual_f >= 0 && positive(p.slew_a_s) &&
                positive(p.slew_v_s) && positive(p.victim_ohm) && positive(p.noise_margin_v) &&
                std::isfinite(pickup),
            "Missing electrical bounds");
    if (drop >= p.supply_margin_v)
        out.witnesses.push_back({Path::power,
                                 "transfer " + label(a.ground) + " " + label(b.ground),
                                 {},
                                 drop,
                                 p.supply_margin_v});
    const std::string pads = label(a.signal) + " " + label(b.signal);
    if (pickup >= p.noise_margin_v)
        out.witnesses.push_back({Path::electromagnetic, "pickup " + pads, {}, pickup, p.noise_margin_v});
    require(point(p.hotspot_mm * 1000) && positive(p.hot_radius_mm), "Missing thermal map");
    const auto distance = [&](const Pad& pad) { return norm(pad.pos * .001 - p.hotspot_mm); };
    const double reach = std::max(distance(a.signal), distance(b.signal));
    if (reach <= p.hot_radius_mm)
        out.witnesses.push_back({Path::heat, "hot spot " + pads, {}, reach, p.hot_radius_mm});
}

void environment(const Physical& p, const Bound& a, const Bound& b, unsigned workers, Dossier& out) {
    const auto& e = p.environment;
    const auto matches = [](const migration::Hole& h, const Bound& channel) {
        return norm(channel.signal.pos - Vec2{h.x, h.y} * 1000) <= kZeroGap &&
               h.radius * 1000 < radius(channel.signal, channel.wire->layer);
    };
    require(matches(e.a, a) && matches(e.b, b) && named(e.laminate) && named(e.construction) &&
                !e.surface.spans.empty(),
            "Missing electrode or surface data");
    // Require a surveyed path between the electrodes, even when a barrier breaks the film.
    std::set<size_t> reached{0};
    size_t before;
    do {
        before = reached.size();
        for (const auto& span : e.surface.spans) {
            if (reached.contains(span.a))
                reached.insert(span.b);
            if (reached.contains(span.b))
                reached.insert(span.a);
        }
    } while (before < reached.size());
    require(reached.contains(1) && e.surface.a == migration::Feature::pad &&
                e.surface.b == migration::Feature::pad,
            "Incomplete surface survey");
    const auto r = migration::assess(e, workers);
    require(!r.history.empty() && r.history.size() == e.mission.size() && r.caf_unassessed.empty() &&
                r.ecm_unassessed.empty(),
            "Incomplete moisture or stress history");
    const std::string pads = label(a.signal) + " " + label(b.signal);
    // A continuous bundle is a path even before the first eligible CAF period.
    if (!r.fibre.legs.empty()) {
        std::string fibre = "fibre " + pads;
        for (const auto& leg : r.fibre.legs)
            fibre += (leg.direction == migration::Direction::warp ? " warp " : " fill ") +
                     std::to_string(leg.bundle);
        out.witnesses.push_back({Path::migration, fibre, {}, r.fibre.length_mm, 0});
    }
    if (r.first_ecm) {
        const auto& step = r.history[*r.first_ecm];
        std::string path = "film " + pads;
        for (size_t node : step.surface_nodes)
            path += " " + std::to_string(node);
        out.witnesses.push_back({Path::migration, path, {}, step.seconds, e.dwell_s});
    }
    require(positive(p.sample_radius_mm) && positive(p.strain_limit), "Missing strain limits");
    for (size_t i = 0; i < e.mechanics.history.size(); ++i) {
        const auto& state = e.mechanics.history[i];
        auto peak = [&](const Pad& pad) {
            double value = -1;
            size_t cell = 0;
            for (const auto& sample : state.samples) {
                const Vec2 position{sample.position[0], sample.position[1]};
                require(point(position * 1000), "Invalid sample position");
                if (norm(position - pad.pos * .001) > p.sample_radius_mm)
                    continue;
                for (double x : sample.strain) {
                    require(std::isfinite(x), "Invalid strain");
                    if (std::abs(x) > value) {
                        value = std::abs(x);
                        cell = sample.cell;
                    }
                }
            }
            require(value >= 0, "Missing strain sample at " + label(pad));
            return std::pair{value, cell};
        };
        const auto [x, u] = peak(a.signal);
        const auto [y, v] = peak(b.signal);
        if (std::min(x, y) >= p.strain_limit)
            out.witnesses.push_back(
                {Path::strain,
                 "stage " + std::to_string(i) + " cells " + std::to_string(u) + " " + std::to_string(v),
                 {},
                 std::min(x, y),
                 p.strain_limit});
    }
}

double collect(const Study& s, double background, Dossier& out) {
    require(named(s.background_source) && background >= 0 && background < 1, "Unknown background beta");
    std::map<std::string, Cause> events;
    if (background > 0)
        events.emplace("background", Cause{"background", s.background_source, background});
    for (auto& w : out.witnesses) {
        const auto it = s.causes.find(w.path);
        require(it != s.causes.end(), "Missing common cause for " + w.feature);
        const auto& c = it->second;
        require(named(c.event) && c.event != "background" && named(c.source) && positive(c.beta),
                "Missing event evidence for " + w.feature);
        const auto& prior = events.emplace(c.event, c).first->second;
        require(prior.beta == c.beta && prior.source == c.source, "Conflicting event " + c.event);
        w.event = c.event;
    }
    for (const auto& [path, cause] : s.causes)
        require(std::ranges::any_of(out.witnesses, [path](const auto& w) { return w.path == path; }),
                "No physical witness for " + cause.event);
    double beta = 0;
    for (const auto& [id, c] : events) {
        require(beta + c.beta > beta && beta + c.beta < 1, "Invalid total beta");
        beta += c.beta;
        out.cuts.push_back({c, 0});
    }
    return beta;
}

void calculate(const Board& board, const Study& s, const Bound& a, const Bound& b, double beta,
               Dossier& out) {
    // Item 672 checks the mode fractions, temperature data, citations and diagnostic times.
    auto input = s.safety;
    input.goals.begin()->second.beta_ccf.begin()->second = beta;
    const auto report = FmedaSafetyAnalyzer::analyze(input);
    const auto& summary = report.goals.at(out.goal);
    require(summary.metrics.has_value(), summary.reason);
    const auto& rates = summary.metrics->rates;
    std::map<double, double> seconds;
    double cycle = 0;
    for (const auto& period : s.physical.environment.mission) {
        cycle += period.seconds;
        seconds[period.temperature_c] += period.seconds;
    }
    for (const auto& [ref, model] : input.models) {
        require(model.temperature && positive(*model.lambda_fit), "Missing mission rate for " + ref);
        const auto& bins = model.temperature->time_fraction_by_c;
        for (const auto& [c, duration] : seconds)
            require(bins.contains(c) && std::abs(bins.at(c) - duration / cycle) <= 1e-6,
                    "Mission temperatures do not match for " + ref);
    }
    const std::array<const Bound*, 2> channels{&a, &b};
    std::array<double, 2> multiple{};
    for (const auto& row : report.worksheet) {
        const size_t i = row.ref == out.refs.first ? 0 : 1;
        const auto& partner = channels[1 - i]->signal;
        const auto& model = input.models.at(row.ref);
        if (const auto& d = row.effect.diagnostic)
            require(d->mechanism == partner.ref && d->signal == board.nets[partner.net].name &&
                        d->interval_s / 3600 <= s.channels[i].proof_test_h,
                    "Invalid diagnostic binding for " + row.ref);
        const auto& channel = s.channels[i];
        multiple[i] += row.rates->multiple();
        out.worksheet.push_back(
            {row, model.source, model.citation, channel.coverage_proof, channel.proof_test_h / 2, 0, 0});
    }
    const double smaller = std::min(multiple[0], multiple[1]);
    require(positive(smaller), "Unknown partner rate");
    double common = 0;
    for (auto& cut : out.cuts) {
        cut.fit = smaller * cut.cause.beta;
        require(positive(cut.fit) && common + cut.fit > common, "Lost common cause");
        common += cut.fit;
    }
    require(common < smaller, "No independent rate remains");
    double dual = 0, iec_dual = 0;
    // Remove the common intensity from both channels before either fault order.
    for (auto& item : out.worksheet) {
        const size_t i = item.row.ref == out.refs.first ? 0 : 1;
        const auto& r = *item.row.rates;
        const double factor = ((multiple[i] - common) / multiple[i]) * (multiple[1 - i] - common) * 1e-9;
        item.dual_fit = r.mpf_l * item.exposure_h * factor;
        require(r.mpf_l == 0 || (positive(item.dual_fit) && dual + item.dual_fit > dual),
                "Lost latent contribution");
        dual += item.dual_fit;
        // In high demand, perception alone gives no diagnostic credit.
        item.iec_dual_fit =
            ((r.mpf_l + r.mpf_p) * (s.iec.proof_test_h / 2 + s.iec.repair_h) + r.mpf_d * s.iec.repair_h) *
            factor;
        require(r.multiple() == 0 ||
                    (positive(item.iec_dual_fit) && iec_dual + item.iec_dual_fit > iec_dual),
                "Lost high demand contribution");
        iec_dual += item.iec_dual_fit;
    }
    const double direct = rates.spf + rates.rf;
    const double pmhf = direct + common + dual;
    const double high_demand = direct + common + iec_dual;
    const double per_h = high_demand * 1e-9;
    require(std::isfinite(pmhf) && positive(per_h) && high_demand > direct + common &&
                (common == 0 || (pmhf > direct + dual && high_demand > direct + iec_dual)) &&
                (dual == 0 || pmhf > direct + common),
            "Invalid hazard total");
    out.metrics = Metrics{rates,
                          beta,
                          common,
                          {summary.metrics->spfm, summary.metrics->lfm, dual, pmhf},
                          {(rates.safe + rates.mpf_d) / rates.total(), rates.mpf_d,
                           direct + rates.mpf_l + rates.mpf_p, iec_dual, per_h}};
}
} // namespace

Dossier assess(const Board& board, const Study& s, unsigned workers) {
    Dossier out;
    out.revision = s.safety.current;
    out.physical_source = s.physical.source;
    out.iec = s.iec;
    out.background_source = s.background_source;
    try {
        require(workers > 0 && s.safety.goals.size() == 1 && s.safety.bom.size() == 2,
                "Need one function and two channels");
        const auto& [name, goal] = *s.safety.goals.begin();
        out.goal = name;
        require(goal.beta_ccf.size() == 1, "Missing cut set");
        const auto& [refs, background] = *goal.beta_ccf.begin();
        out.refs = refs;
        require(refs.first < refs.second && s.safety.bom.contains(refs.first) &&
                    s.safety.bom.contains(refs.second) && background,
                "Unknown channel or beta");
        require(named(s.physical.source) && positive(s.physical.bridge_mm) &&
                    positive(s.safety.proximity_mm),
                "Missing separation review");
        require(named(s.iec.source) && positive(s.iec.proof_test_h) && positive(s.iec.repair_h) &&
                    s.iec.proof_test_h <= s.safety.lifetime_h,
                "Missing high demand assumptions");
        require(board.pins_not_found.empty() && board.connections_not_attempted == 0,
                "Incomplete board netlist");
        std::set<std::string> names;
        for (const auto& net : board.nets)
            require(names.insert(net.name).second, "Ambiguous net name");
        const auto a = bind_channel(board, s, refs.first, 0);
        const auto b = bind_channel(board, s, refs.second, 1);
        out.signal_contacts = {label(a.signal), label(b.signal)};
        require(a.signal.net != b.signal.net, "The two signals have the same net");
        fields(board, s.physical, a, b, out);
        spatial(s, a, b, out);
        environment(s.physical, a, b, workers, out);
        const double beta = collect(s, *background, out);
        calculate(board, s, a, b, beta, out);
    } catch (const std::invalid_argument& error) {
        out.unassessed = error.what();
        out.cuts.clear();
        out.worksheet.clear();
    }
    return out;
}
} // namespace kr::dfa
