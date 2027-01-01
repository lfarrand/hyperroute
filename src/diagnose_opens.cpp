// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/diagnose_opens.hpp"

#include "existing.hpp"
#include "kr/copper_connected.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {

using Ids = std::vector<int>;

bool contains(const auto& values, const auto& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

bool locked(const Board& b, const RouterOptions& opt, int net) {
    auto protects = [net](const auto& piece) { return piece.net == net && piece.locked; };
    return contains(opt.protected_nets, b.nets[net].name) ||
           std::any_of(b.fixed_wires.begin(), b.fixed_wires.end(), protects) ||
           std::any_of(b.fixed_vias.begin(), b.fixed_vias.end(), protects);
}

bool movable(const Board& b, const RouteResult& r, const RouterOptions& opt, int net) {
    const auto& route = r.nets[net];
    return b.nets[net].pads.size() == 2 && route.connections == 1 && route.complete() &&
           !route.connections_existing && !route.wires.empty() && !locked(b, opt, net) &&
           copper_connected(b, r, net, true);
}

// Keep the net's full geometry. Only select the pad groups for on-board connections.
std::map<int, int> components(const Board& b, const RouteResult& r, int net) {
    Ids labels;
    copper_pad_groups(b, r, net, true, &labels);
    std::map<int, int> groups;
    for (std::size_t k = 0; k < labels.size(); ++k) {
        const int pad = b.nets[net].pads[k];
        if (b.pad_place(b.pads[pad]) == PadPlace::OnBoard) groups[pad] = labels[k];
    }
    return groups;
}

int count_groups(const std::map<int, int>& groups) {
    std::set<int> distinct;
    for (auto [pad, group] : groups) distinct.insert(group);
    return static_cast<int>(distinct.size());
}

double track_width(const Board& b, int net) {
    const auto& n = b.nets[net];
    return std::max(n.min_width, n.width > 0 ? n.width : b.default_width);
}

}  // namespace

std::optional<RouteResult> replay_open(const Board& b, const RouteResult& r, const RouterOptions& opt,
                                        const OpenWitness& witness) {
    if (witness.paths.empty() || r.nets.size() != b.nets.size()) return {};
    const int target = witness.paths.front().net;
    RouteResult copy = r;
    std::set<int> seen;
    for (const auto& path : witness.paths) {
        const int net = path.net;
        if (net < 0 || net >= int(b.nets.size()) || !seen.insert(net).second || locked(b, opt, net)) return {};
        auto& route = copy.nets[net];
        if (net == target) {
            if (route.complete()) return {};
            copy.set_net_counts(net, route.connections, route.connections_routed + 1, route.connections_existing);
        } else {
            if (!movable(b, r, opt, net)) return {};
            route.wires.clear();
            route.vias.clear();
            route.arcs.clear();
        }
        for (const auto& wire : path.wires) {
            if (wire.layer < 0 || wire.layer >= int(b.layers.size()) || b.layers[wire.layer].power ||
                wire.width != track_width(b, net) || wire.pts.size() < 2) return {};
            for (Vec2 p : wire.pts)
                if (!std::isfinite(p.x) || !std::isfinite(p.y)) return {};
            route.wires.push_back(wire);
        }
        for (const auto& via : path.vias) {
            if (via.padstack < 0 || via.padstack >= int(b.vias.size()) || via.padstack != b.nets[net].via ||
                !std::isfinite(via.pos.x) || !std::isfinite(via.pos.y)) return {};
            route.vias.push_back(via);
        }
        if (net != target && !copper_connected(b, copy, net, true)) return {};
    }

    // Nothing on the target was deleted. Count actual merges, including incidental contacts.
    const auto before = components(b, r, target), after = components(b, copy, target);
    const int a = witness.from, z = witness.to;
    if (!before.contains(a) || !before.contains(z) || before.at(a) == before.at(z) ||
        after.at(a) != after.at(z) || count_groups(before) != count_groups(after) + 1) return {};
    if (copy.nets[target].complete() && count_groups(after) != 1) return {};
    Board pair = b;
    pair.nets[target].pads = {a, z};
    if (!copper_connected(pair, copy, target, true) || !verify_routes(b, copy, opt).empty()) return {};
    return copy;
}

namespace {

struct Request {
    int net, from, to;
};

// A small rectilinear grid. Include both pad centres even when they are off the main grid.
std::vector<double> axis(double a, double z, double step) {
    std::vector<double> points;
    for (double p : {a, z})
        for (int i = -12; i <= 12; ++i) points.push_back(p + i * step);
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    return points;
}

struct Search {
    const Board& b;
    const RouterOptions& opt;
    OpenReport& report;
    OpenLimits limits;
    bool exhausted = false;
    bool touched_boundary = false;
    std::set<int> blockers;

    std::optional<OpenReplacement> run(const Board& trial, Request job, double step, bool poll_cancel = false) {
        if (report.searches >= limits.searches || report.expansions >= limits.expansions) {
            exhausted = true;
            return {};
        }
        ++report.searches;
        const auto& from = b.pads[job.from];
        const auto& to = b.pads[job.to];
        const auto xs = axis(from.pos.x, to.pos.x, step), ys = axis(from.pos.y, to.pos.y, step);
        const int nx = int(xs.size()), area = nx * int(ys.size());
        const auto margins = detail::with_margin(opt);
        const auto policy = detail::PolicyContext::build(trial, margins);
        const detail::StaticChecker checker(trial, margins, &policy);
        const double width = track_width(b, job.net);
        const int via = b.nets[job.net].via;
        const bool through = via >= 0 && via < int(b.vias.size()) &&
                             effective_via_span(b, b.vias[via]).is_full_through(int(b.layers.size()));
        auto position = [&](int i) { return Vec2{xs[i % nx], ys[i % area / nx]}; };
        auto site = [&](Vec2 p) {
            return int(std::lower_bound(xs.begin(), xs.end(), p.x) - xs.begin()) +
                   nx * int(std::lower_bound(ys.begin(), ys.end(), p.y) - ys.begin());
        };
        const int goal = site(to.pos);
        const auto size = area * b.layers.size();
        Ids parent(size, -1);
        std::vector<double> cost(size, std::numeric_limits<double>::infinity());
        using Entry = std::tuple<double, int, double>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        auto enqueue = [&](int i, int prev, double g) {
            const Vec2 delta = position(i) - to.pos;
            cost[i] = g;
            parent[i] = prev;
            queue.emplace(g + std::abs(delta.x) + std::abs(delta.y), i, g);
        };
        Ids layers;
        for (int l = 0; l < int(b.layers.size()); ++l) {
            if (b.layers[l].power || !policy.is_layer_allowed(job.net, l)) continue;
            layers.push_back(l);
            if (from.on_layer(l)) enqueue(l * area + site(from.pos), -1, 0);
        }
        // A missing terminal gives no evidence of a fixed enclosure.
        if (queue.empty() || std::none_of(layers.begin(), layers.end(), [&](int l) { return to.on_layer(l); })) {
            if (job.net == report.net) report.reason = "no_terminal_layer";
            return {};
        }
        while (!queue.empty()) {
            const auto [score, i, g] = queue.top();
            queue.pop();
            if (cost[i] != g) continue;
            if (poll_cancel && opt.cancel && opt.cancel()) return {};
            if (report.expansions >= limits.expansions) {
                exhausted = true;
                break;
            }
            ++report.expansions;
            const int layer = i / area, xy = i % area;
            if (xy == goal && to.on_layer(layer)) {
                OpenReplacement path{job.net, {}, {}};
                for (int j = i; parent[j] >= 0; j = parent[j]) {
                    if (j / area != parent[j] / area) path.vias.push_back({via, position(j)});
                    else path.wires.push_back({j / area, width, {position(j), position(parent[j])}});
                }
                return path;
            }
            auto visit = [&](int j) {
                const bool drill = j / area != layer;
                const Vec2 a = position(i), z = position(j);
                const double next = g + (drill ? 10 * step : std::abs(a.x - z.x) + std::abs(a.y - z.y));
                if (next >= cost[j]) return;
                std::vector<Violation> errors;
                std::vector<detail::ClearanceHit> hits;
                const Shape piece = drill ? Shape::circle(a, b.vias[via].diameter / 2)
                                          : Shape::capsule(a, z, width / 2);
                checker.check(job.net, drill ? -1 : layer, drill, piece, drill ? b.vias[via].drill : 0, errors, &hits);
                if (errors.empty()) enqueue(j, i, next);
                for (const auto& hit : hits)
                    if (hit.item && hit.item->kind == detail::StaticItem::Kind::FixedCopper && hit.item->net >= 0)
                        blockers.insert(hit.item->net);
            };
            if (xy % nx > 0) visit(i - 1);
            if (xy % nx + 1 < nx) visit(i + 1);
            if (xy >= nx) visit(i - nx);
            if (xy + nx < area) visit(i + nx);
            if (xy % nx == 0 || xy % nx + 1 == nx || xy < nx || xy + nx >= area) touched_boundary = true;
            if (through)
                for (int l : layers)
                    if (l != layer) visit(l * area + xy);
        }
        return {};
    }
};

void install(Board& trial, int net, const auto& route) {
    for (const auto& w : route.wires) trial.fixed_wires.push_back({net, w.layer, w.width, w.pts});
    for (const auto& v : route.vias) trial.fixed_vias.push_back({net, v.padstack, v.pos});
}

// Split by the distance to the actual segment, including its interior.
struct Classes {
    Ids locked_nets, passing, near, distant, all;

    Classes(const Board& b, const RouterOptions& opt, Request open, double radius) {
        const Vec2 a = b.pads[open.from].pos, z = b.pads[open.to].pos;
        std::map<int, std::pair<bool, bool>> proximity;
        auto note = [&](int net, Vec2 p, Vec2 q, double half) {
            if (net < 0 || net >= int(b.nets.size()) || net == open.net) return;
            auto& [local, terminal] = proximity[net];
            const double reach = radius + half;
            local |= dist_segment_segment(a, z, p, q) <= reach;
            terminal |= std::min(dist_point_segment(a, p, q), dist_point_segment(z, p, q)) <= reach;
        };
        for (const auto& w : b.fixed_wires) {
            if (w.pts.size() == 1) note(w.net, w.pts.front(), w.pts.front(), w.width / 2);
            for (std::size_t k = 1; k < w.pts.size(); ++k) note(w.net, w.pts[k - 1], w.pts[k], w.width / 2);
        }
        for (const auto& v : b.fixed_vias)
            if (v.padstack >= 0 && v.padstack < int(b.vias.size()))
                note(v.net, v.pos, v.pos, b.vias[v.padstack].diameter / 2);
        for (auto [net, where] : proximity) {
            all.push_back(net);
            if (locked(b, opt, net)) {
                locked_nets.push_back(net);
                continue;
            }
            (where.first ? near : distant).push_back(net);
            if (where.second) passing.push_back(net);
        }
    }
};

struct Trials {
    const Board& original;
    const RouteResult& routed;
    const RouterOptions& opt;
    const Board& installed;
    Request open;
    double step;
    Search search;

    // Only the six removal probes may take existing or locked copper off a copy.
    // Repair trials erase just the routed suffix, leaving all existing copper in place.
    Board lift(const Ids& ids, bool probe) const {
        Board trial = installed;
        auto erase = [&](auto& pieces, std::size_t kept) {
            auto start = pieces.begin() + static_cast<std::ptrdiff_t>(probe ? 0 : kept);
            pieces.erase(std::remove_if(start, pieces.end(), [&](const auto& p) {
                // The control lists follow net index order. A repair can lift at most two nets.
                return probe ? std::binary_search(ids.begin(), ids.end(), p.net) : contains(ids, p.net);
            }), pieces.end());
        };
        std::size_t wires = 0, vias = 0;
        for (const auto& n : routed.nets) {
            wires += n.wires.size();
            vias += n.vias.size();
        }
        erase(trial.fixed_wires, trial.fixed_wires.size() - wires);
        erase(trial.fixed_vias, trial.fixed_vias.size() - vias);
        return trial;
    }

    bool accept(OpenWitness proof, OpenProbe& log) {
        if (!replay_open(original, routed, opt, proof)) {
            log.outcome = "rejected";
            return false;
        }
        search.report.witness = std::move(proof);
        search.report.classification = log.kind;
        log.outcome = "verified";
        return true;
    }

    bool probe(const std::string& kind, const Ids& remove) {
        auto& d = search.report;
        if (search.exhausted || !d.reason.empty()) return false;
        search.blockers.clear();
        search.touched_boundary = false;
        const int start = d.expansions;
        auto path = search.run(lift(remove, true), open, step);
        auto& log = d.probes.emplace_back(OpenProbe{kind, search.exhausted || !d.reason.empty() ? "inconclusive" :
                                                    path ? "path" : "blocked", remove, {open.net}, d.expansions - start});
        if (path && kind == "budget_only") accept({open.from, open.to, {*path}}, log);
        return path.has_value();
    }

    // A chain keeps the new connection in place while it displaces the next blocker.
    // Joint trials free both paths first and can also install an incumbent first.
    bool attempt(const std::string& kind, const Ids& lifted, const Ids& order,
                 const OpenReplacement* prefix = nullptr, std::optional<OpenReplacement>* first = nullptr) {
        auto& d = search.report;
        auto& log = d.probes.emplace_back(OpenProbe{kind, "blocked", lifted, order});
        Board copy = lift(lifted, false);
        OpenWitness proof{open.from, open.to, {}};
        for (int id : order) {
            Request req = open;
            if (id != open.net) {
                const auto& pads = original.nets[id].pads;
                req = {id, pads[0], pads[1]};
            }
            search.blockers.clear();
            const int start = d.expansions;
            auto path = prefix && id == open.net ? std::optional{*prefix} : search.run(copy, req, step);
            log.expansions += d.expansions - start;
            if (!path) {
                if (search.exhausted) log.outcome = "inconclusive";
                for (int n : search.blockers)
                    if (n == open.net || contains(lifted, n)) ++d.cycles_prevented;
                return false;
            }
            if (first && id == open.net) *first = path;
            install(copy, id, *path);
            if (id == open.net) proof.paths.insert(proof.paths.begin(), std::move(*path));
            else proof.paths.push_back(std::move(*path));
        }
        return accept(std::move(proof), log);
    }

    void run() {
        auto& d = search.report;
        const Classes classes(installed, opt, open, std::max(step * 2, track_width(original, open.net) * 2));
        probe("budget_only", {});
        const auto frontier = search.blockers;
        const bool unlock = probe("locked_incumbents", classes.locked_nets);
        const bool pass = probe("endpoint_pass_through", classes.passing);
        const bool near = probe("all_near", classes.near);
        const bool far = probe("distant", classes.distant);
        const bool bare = probe("bare_fixed", classes.all);
        if (d.witness || search.exhausted || !d.reason.empty()) return;
        if (d.probes.front().outcome == "rejected") {
            d.reason = "path_failed_replay";
            return;
        }
        if (!bare) {
            if (!search.touched_boundary) d.classification = "fixed_enclosure_on_grid";
            else d.reason = "bare_window_boundary";
            return;
        }
        const std::string evidence = unlock ? "locked_incumbents" : pass ? "endpoint_pass_through" :
                                     near ? "all_near" : far ? "distant" : "combined_removal";
        Ids candidates;
        auto eligible = [&](int n) {
            return n != open.net && movable(original, routed, opt, n);
        };
        for (int n : frontier)
            if (eligible(n)) candidates.push_back(n);
        // Exhaust the one-lift trials before accepting a two-lift upper bound.
        struct Next { int first, second; OpenReplacement prefix; };
        std::vector<Next> chains;
        for (int n : candidates) {
            std::optional<OpenReplacement> prefix;
            if (attempt("chain", {n}, {open.net, n}, nullptr, &prefix) || search.exhausted) return;
            if (prefix)
                for (int second : search.blockers)
                    if (second != n && eligible(second)) chains.push_back({n, second, *prefix});
            if (attempt("joint", {n}, {n, open.net}) || search.exhausted) return;
        }
        for (const auto& [a, z, prefix] : chains)
            if (attempt("chain", {a, z}, {open.net, a, z}, &prefix) || search.exhausted) return;
        for (const auto& c : chains)
            if (!contains(candidates, c.second)) candidates.push_back(c.second);
        for (std::size_t i = 0; i < candidates.size(); ++i)
            for (std::size_t j = i + 1; j < candidates.size(); ++j) {
                const int a = candidates[i], z = candidates[j];
                Ids order{open.net, a, z};
                std::sort(order.begin(), order.end());
                do {
                    if (attempt("joint", {a, z}, order) || search.exhausted) return;
                } while (std::next_permutation(order.begin(), order.end()));
            }
        d.classification = evidence;
    }
};

}  // namespace

std::optional<OpenReplacement> diagnostic_path(const Board& board, const RouterOptions& opt, int net,
                                                int& expansions, int limit) {
    const auto& pads = board.nets.at(net).pads;
    if (pads.size() != 2) return {};
    OpenReport report;
    report.expansions = expansions;
    Search search{board, opt, report, {limit, 1}, false, false, {}};
    auto path = search.run(board, {net, pads[0], pads[1]}, std::max(1.0, track_width(board, net)), true);
    expansions = report.expansions;
    return path;
}

std::vector<OpenReport> diagnose_opens(const Board& b, const RouteResult& r, const RouterOptions& opt,
                                       OpenLimits limits) {
    if (r.nets.size() != b.nets.size()) throw std::invalid_argument("The route and board net counts differ.");
    std::vector<OpenReport> reports;
    Board installed = detail::board_as_written(b, r);
    if (!opt.protected_areas.empty()) apply_protected_areas(installed, opt.protected_areas);
    bool arcs = false;
    for (int n = 0; n < int(r.nets.size()); ++n) {
        install(installed, n, r.nets[n]);
        arcs |= !r.nets[n].arcs.empty();
    }
    for (int n = 0; n < int(r.nets.size()); ++n) {
        const auto& route = r.nets[n];
        if (route.complete()) continue;
        std::map<int, Ids> groups;
        for (auto [pad, group] : components(b, r, n)) groups[group].push_back(pad);
        auto root = std::max_element(groups.begin(), groups.end(), [](const auto& a, const auto& z) {
            if (a.second.size() != z.second.size()) return a.second.size() < z.second.size();
            return a.second.front() > z.second.front();
        });
        int left = route.connections - route.connections_routed;
        for (auto it = groups.begin(); it != groups.end() && left > 0; ++it) {
            if (it == root) continue;
            --left;
            auto& d = reports.emplace_back();
            d.net = n;
            double best = std::numeric_limits<double>::infinity();
            for (int a : it->second)
                for (int z : root->second) {
                    const Vec2 delta = b.pads[a].pos - b.pads[z].pos;
                    if (dot(delta, delta) < best) {
                        best = dot(delta, delta);
                        d.from = a;
                        d.to = z;
                    }
                }
            if (arcs || locked(b, opt, n)) {
                d.reason = arcs ? "routed_arcs" : "locked_target";
                continue;
            }
            const double step = r.grid_um > 0 ? r.grid_um : std::max(1.0, track_width(b, n) / 2);
            Trials trials{b, r, opt, installed, {n, d.from, d.to}, step, {b, opt, d, limits, false, false, {}}};
            trials.run();
            if (trials.search.exhausted && !d.witness) d.reason = "budget_exhausted";
        }
        // A count without two distinct pad groups cannot identify a safe repair.
        while (left-- > 0) {
            auto& d = reports.emplace_back();
            d.net = n;
            d.reason = "no_distinct_pad_groups";
        }
    }
    return reports;
}

std::string open_reports_json(const Board& b, const std::vector<OpenReport>& reports,
                              std::string (*quote)(const std::string&)) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << '[';
    auto names = [&](const Ids& ids) {
        out << '[';
        for (std::size_t k = 0; k < ids.size(); ++k) out << (k ? "," : "") << quote(b.nets[ids[k]].name);
        out << ']';
    };
    auto pad = [&](int i) { return i < 0 ? "null" : quote(b.pads[i].ref + "-" + b.pads[i].pin); };
    for (const auto& d : reports) {
        if (&d != &reports.front()) out << ',';
        out << "{\"net\":" << quote(b.nets[d.net].name) << ",\"from\":" << pad(d.from) << ",\"to\":" << pad(d.to)
            << ",\"pad_indices\":[" << d.from << ',' << d.to << "],\"classification\":" << quote(d.classification)
            << ",\"reason\":" << quote(d.reason) << ",\"expansions\":" << d.expansions << ",\"searches\":" << d.searches
            << ",\"cycles_prevented\":" << d.cycles_prevented << ",\"probes\":[";
        for (const auto& p : d.probes) {
            if (&p != &d.probes.front()) out << ',';
            out << "{\"kind\":" << quote(p.kind) << ",\"outcome\":" << quote(p.outcome)
                << ",\"expansions\":" << p.expansions << ",\"removed\":";
            names(p.removed);
            out << ",\"order\":";
            names(p.order);
            out << '}';
        }
        out << "],\"witness\":";
        if (!d.witness) {
            out << "null}";
            continue;
        }
        const auto& paths = d.witness->paths;
        out << "{\"first_successful_depth_upper_bound\":" << paths.size() - 1 << ",\"restored\":";
        Ids restored;
        for (std::size_t i = 1; i < paths.size(); ++i) restored.push_back(paths[i].net);
        names(restored);
        out << ",\"paths\":[";
        for (const auto& path : paths) {
            if (&path != &paths.front()) out << ',';
            out << "{\"net_index\":" << path.net << ",\"wires_um\":[";
            for (const auto& w : path.wires) {
                if (&w != &path.wires.front()) out << ',';
                out << '[' << w.layer << ',' << w.width;
                for (Vec2 p : w.pts) out << ',' << p.x << ',' << p.y;
                out << ']';
            }
            out << "],\"vias_um\":[";
            for (const auto& v : path.vias) {
                if (&v != &path.vias.front()) out << ',';
                out << '[' << v.padstack << ',' << v.pos.x << ',' << v.pos.y << ']';
            }
            out << "]}";
        }
        out << "]}}";
    }
    out << ']';
    return out.str();
}

}  // namespace kr
