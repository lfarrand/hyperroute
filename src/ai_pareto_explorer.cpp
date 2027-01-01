// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_pareto_explorer.hpp"

#include "kr/geometry.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace kr::pareto {
namespace {
using enum Action;
using enum Kind;

Vec2 start(const Object& o) { return {o.x_mm, o.y_mm}; }
Vec2 end(const Object& o) { return {o.end_x_mm, o.end_y_mm}; }
bool present(const Object& o) { return o.kind != Open && o.kind != StitchSite; }
bool copper(const Object& o) { return o.kind == Track || o.kind == Via || o.kind == Finger; }

bool valid(const Score& s) {
    return s.drc_violations >= 0 && s.unrouted_opens >= 0 && s.via_count >= 0 &&
           std::isfinite(s.max_temp_c) && std::isfinite(s.emc_risk_score) && s.emc_risk_score >= 0 &&
           std::isfinite(s.wirelength_mm) && s.wirelength_mm >= 0 &&
           std::isfinite(s.est_cost_usd) && s.est_cost_usd >= 0 &&
           std::isfinite(s.si_peak + s.power_squares + s.bypass_mm) && s.si_peak >= 0 &&
           s.power_squares >= 0 && s.bypass_mm >= 0 && s.unassessed_emc >= 0;
}

auto metrics(const Score& s) {
    return std::array<double, 11>{double(s.drc_violations), double(s.unrouted_opens),
        s.emc_risk_score, s.max_temp_c, double(s.via_count), s.wirelength_mm, s.est_cost_usd,
        s.si_peak, s.power_squares, s.bypass_mm, double(s.unassessed_emc)};
}

Preview difference(const Board& a, const Board& b, Score x, Score y) {
    const Score d = y - x;
    for (const auto& [id, o] : b.objects)
        if (!copper(o) && (!a.objects.contains(id) || a.objects.at(id) != o))
            return {a, b, x, y, d, true};
    return {a, b, x, y, d, false};
}

bool propose(Board& b, Action action, Budget&) {
    for (auto& [id, o] : b.objects) {
        if (o.locked) continue;
        if (action == AlignIC && o.kind == IC && o.rotation_deg % 90 != 0) {
            o.rotation_deg = int(std::round((o.rotation_deg % 360) / 90.0)) * 90 % 360;
        } else if (action == PullDecoupler && o.kind == Passive && o.decoupler &&
                   norm(end(o) - start(o)) > o.width_mm) {
            o.x_mm = (o.x_mm + o.end_x_mm) / 2;
            o.y_mm = (o.y_mm + o.end_y_mm) / 2;
        } else if (action == StitchGround && o.kind == StitchSite) {
            o.kind = Via;
        } else if (action == WidenPower && o.kind == Track && o.power && o.width_mm < 0.5) {
            o.width_mm = std::min(0.5, o.width_mm * 2);
        } else if (action == RouteOpen && o.kind == Open) {
            o.kind = Track;
        } else continue;
        return true;
    }
    return false;
}

bool same_scope(const Board& a, const Board& b) {
    if (a.pcb != b.pcb || a.context != b.context || a.layers != b.layers || a.enig != b.enig ||
        a.finish_required != b.finish_required || a.clearance_mm != b.clearance_mm ||
        a.width_mm != b.width_mm || a.height_mm != b.height_mm || a.objects.size() != b.objects.size())
        return false;
    for (const auto& [id, o] : a.objects) {
        auto it = b.objects.find(id);
        if (it == b.objects.end()) return false;
        const auto& p = it->second;
        if (o.surface_mount != p.surface_mount || o.current_a != p.current_a || o.power != p.power || o.decoupler != p.decoupler ||
            o.net != p.net || o.refdes != p.refdes || o.mpn != p.mpn || o.locked != p.locked ||
            (o.locked && o != p) || (o.kind != p.kind && !(o.kind == Open && p.kind == Track) &&
                                     !(o.kind == StitchSite && p.kind == Via))) return false;
    }
    return true;
}

bool materialize(const Board& base, Board& proposed, const Engines& engines) {
    if (base.pcb.empty()) return proposed.pcb.empty();
    if (!engines.materialize) return false;
    proposed.pcb = base.pcb;
    auto bytes = engines.materialize(Board(base), Board(proposed));
    if (bytes.empty() || bytes == base.pcb) return false;
    proposed.pcb = std::move(bytes);
    return true;
}

std::string seal(const Candidate& c) {
    return input_sha256(c.diff.before.sha256() + c.diff.after.sha256() + c.id);
}
} // namespace

// Length-framed strings, fixed-endian IEEE bits, sorted IDs. Never hash padding.
std::string Board::bytes() const {
    std::string out;
    auto integer = [&](std::uint64_t n) {
        for (int shift = 0; shift < 64; shift += 8)
            out.push_back(static_cast<char>((n >> shift) & 255));
    };
    auto str = [&](const std::string& s) { integer(s.size()); out += s; };
    auto real = [&](double n) { integer(std::bit_cast<std::uint64_t>(n)); };
    str(pcb); str(context); real(width_mm); real(height_mm); real(clearance_mm);
    integer(layers); integer(enig); integer(finish_required);
    for (const auto& [id, o] : objects) {
        str(id); integer(static_cast<unsigned>(o.kind));
        str(o.refdes); str(o.net); str(o.layer); str(o.mpn);
        real(o.x_mm); real(o.y_mm); real(o.end_x_mm); real(o.end_y_mm);
        real(o.width_mm); real(o.drill_mm); real(o.current_a);
        integer(static_cast<unsigned>(o.drill));
        integer(o.locked); integer(o.power); integer(o.decoupler); integer(o.surface_mount); integer(o.rotation_deg);
    }
    return out;
}
std::string Board::sha256() const { return input_sha256(bytes()); }

double gap_mm(const Object& a, const Object& b) {
    if (!present(a) || !present(b) || (a.layer != b.layer && a.kind != Via && b.kind != Via) ||
        (copper(a) && copper(b) && !a.net.empty() && a.net == b.net && !(a.kind == Via && b.kind == Via)))
        return std::numeric_limits<double>::infinity();
    return dist_segment_segment(start(a), a.kind == Track ? end(a) : start(a),
                                start(b), b.kind == Track ? end(b) : start(b)) -
           (a.width_mm + b.width_mm) / 2;
}

std::optional<Evidence> evaluate(const Board& board, const Engines& engines) {
    if (!(board.width_mm > 0 && board.height_mm > 0 && board.clearance_mm >= 0) ||
        !std::isfinite(board.width_mm + board.height_mm + board.clearance_mm) ||
        board.layers < 1 || board.objects.size() > 1000000 || (!board.pcb.empty() && !engines.verify))
        return {};
    Evidence e;
    auto& s = e.score;
    s.max_temp_c = 25;
    auto edge_gap = [&](Vec2 p, double r) {
        return std::min({p.x, p.y, board.width_mm - p.x, board.height_mm - p.y}) - r;
    };
    auto violation = [&](const std::string& key, double depth) {
        e.violations.insert(key);
        e.penetration_mm.emplace(key, depth);
    };
    for (auto it = board.objects.begin(); it != board.objects.end(); ++it) {
        const auto& [id, o] = *it;
        if (id.empty() || o.layer.empty() || !(o.width_mm > 0) || o.current_a < 0 ||
            !std::isfinite(o.x_mm + o.y_mm + o.end_x_mm + o.end_y_mm + o.width_mm +
                           o.drill_mm + o.current_a)) return {};
        if (o.kind == Open) ++s.unrouted_opens;
        const double length = norm(end(o) - start(o));
        if (o.kind == StitchSite) s.emc_risk_score += 1 / (1 + length);
        if (!present(o)) continue;
        const auto key = std::to_string(id.size()) + ":" + id;
        double gap = edge_gap(start(o), o.width_mm / 2);
        if (o.kind == Track) gap = std::min(gap, edge_gap(end(o), o.width_mm / 2));
        if (gap < 0) violation("edge/" + key, -gap);
        if (o.kind == Via) {
            if (o.drill_mm <= 0) violation("hole/" + key, -o.drill_mm);
            if (o.drill_mm >= o.width_mm) violation("ring/" + key, o.drill_mm - o.width_mm);
            ++s.via_count;
            s.est_cost_usd += engines.via_usd;
        }
        if (o.kind == Track) {
            s.wirelength_mm += length;
            s.est_cost_usd += length * o.width_mm * engines.copper_usd_per_mm2;
            // I^2 R estimate for 35 um copper, 100 K/W to ambient. Native
            // sessions require the host's actual physics and rule scorecard.
            const double watts = o.current_a * o.current_a * 0.00048 * length / o.width_mm;
            s.max_temp_c = std::max(s.max_temp_c, 25 + 100 * watts);
            if (o.power) s.emc_risk_score += length / o.width_mm;
        }
        if (o.decoupler) s.emc_risk_score += length;
        for (auto j = board.objects.begin(); j != it; ++j) {
            const double depth = board.clearance_mm - gap_mm(o, j->second);
            if (depth > 1e-12) violation("gap/" + key + j->first, depth);
        }
    }
    if (e.violations.size() > std::numeric_limits<int>::max()) return {};
    s.drc_violations = static_cast<int>(e.violations.size());
    if (engines.verify) {
        auto host = engines.verify(Board(board));
        if (!host || !valid(host->score)) return {};
        // Keep geometric findings alongside, not added to, the native count.
        for (const auto& id : host->violations) e.violations.insert("cpu/" + id);
        e.complete = host->complete && host->violations.size() == static_cast<unsigned>(host->score.drc_violations);
        s = host->score;
    }
    if (!valid(s)) return {};
    return e;
}

bool safe_transition(const Evidence& a, const Evidence& b) {
    for (const auto& [key, depth] : b.penetration_mm) {
        auto old = a.penetration_mm.find(key);
        if (old == a.penetration_mm.end() || depth > old->second) return false;
    }
    return a.complete && b.complete && b.score.drc_violations <= a.score.drc_violations &&
           std::ranges::includes(a.violations, b.violations);
}

std::optional<Preview> preview(const Board& a, const Board& b, const Engines& engines) {
    Board trial = b;
    if (!materialize(a, trial, engines)) return {};
    auto x = evaluate(a, engines), y = evaluate(trial, engines);
    if (!x || !y || a == trial || !safe_transition(*x, *y)) return {};
    return difference(a, trial, x->score, y->score);
}

Score Score::operator-(const Score& x) const {
    const auto& y = *this;
    return {y.drc_violations - x.drc_violations, y.unrouted_opens - x.unrouted_opens,
            y.emc_risk_score - x.emc_risk_score, y.max_temp_c - x.max_temp_c,
            y.via_count - x.via_count, y.wirelength_mm - x.wirelength_mm,
            y.est_cost_usd - x.est_cost_usd, y.si_peak - x.si_peak,
            y.power_squares - x.power_squares, y.bypass_mm - x.bypass_mm,
            y.unassessed_emc - x.unassessed_emc};
}

bool dominates(const Score& a, const Score& b) {
    auto x = metrics(a), y = metrics(b);
    for (unsigned i = 0; i < x.size(); ++i)
        if (x[i] > y[i]) return false;
    return x != y;
}

bool Budget::expand() {
    if (!remaining_) return false;
    --remaining_;
    return true;
}

Gallery explore(const Board& live, Limits limits, const Engines& engines, const Propose& hook) {
    const Board base = live;
    Gallery out;
    out.before_sha256 = base.sha256();
    auto baseline = evaluate(base, engines);
    Budget budget(limits.max_expansions);
    std::array order{PullDecoupler, StitchGround, WidenPower, RouteOpen, AlignIC};
    switch (limits.goal) {
    case Goal::OptimizePowerAndEmc: break;
    case Goal::CloseRemainingOpens: order = {RouteOpen, AlignIC, PullDecoupler, WidenPower, StitchGround}; break;
    case Goal::ReduceThermalHotspots: order = {WidenPower, StitchGround, PullDecoupler, AlignIC, RouteOpen}; break;
    case Goal::BalancedPareto: order = {RouteOpen, PullDecoupler, WidenPower, StitchGround, AlignIC}; break;
    }
    // Round-robin prefixes. Each path specializes in one action, then adds
    // the remaining actions in goal order. A failed intermediate kills it.
    struct Path {
        Board state;
        std::vector<Action> steps;
        std::optional<Evidence> last;
        bool blocked = false;
    };
    constexpr std::array<unsigned, 5> lengths{5, 2, 3, 4, 2};
    std::array<Path, 5> paths;
    for (auto& p : paths) p.state = base;
    for (unsigned depth = 0; baseline && depth < order.size(); ++depth) {
        for (unsigned i = 0; i < paths.size(); ++i) {
            auto& p = paths[i];
            if (depth >= lengths[i] || p.blocked || out.steps == limits.max_steps || !budget.expand()) continue;
            ++out.steps;
            const auto action = order[depth == 0 ? i : depth <= i ? depth - 1 : depth];
            Board trial = p.state;
            if (!(hook ? hook(trial, action, budget) : propose(trial, action, budget)) ||
                trial == p.state || !same_scope(p.state, trial)) continue;
            if (!materialize(base, trial, engines)) {
                p.blocked = true;
                continue;
            }
            auto check = evaluate(trial, engines);
            if (!check || !safe_transition(*baseline, *check)) {
                if (check && ((check->complete && baseline->complete) ||
                              check->score.drc_violations > baseline->score.drc_violations))
                    ++out.pruned_drc_regressions;
                p.blocked = true;
                continue;
            }
            p.steps.push_back(action);
            p.state = std::move(trial);
            p.last = std::move(check);
        }
    }
    out.expansions = limits.max_expansions - budget.remaining();
    out.after_sha256 = live.sha256();
    if (!baseline || out.after_sha256 != out.before_sha256) return out;
    for (unsigned i = 0; i < paths.size(); ++i) {
        auto& p = paths[i];
        if (p.blocked || !p.last || p.state == base || dominates(baseline->score, p.last->score)) continue;
        Candidate c;
        c.id = "path-" + std::to_string(i);
        c.steps = std::move(p.steps);
        c.diff = difference(base, p.state, baseline->score, p.last->score);
        c.verifier_ = engines;
        c.seal_ = seal(c);
        if (std::ranges::any_of(out.front, [&](const auto& old) {
                return dominates(old.diff.result, c.diff.result) || old.diff.after == p.state;
            })) continue;
        std::erase_if(out.front, [&](const auto& old) { return dominates(c.diff.result, old.diff.result); });
        out.front.push_back(std::move(c));
    }
    return out;
}

Undo::Undo(const Board& a, const Board& b) : original_(a), applied_(b.bytes()) {}
bool Undo::restore(Board& live) {
    if (live.bytes() != applied_) return false;
    std::swap(live, original_);
    applied_.clear();
    return true;
}

std::optional<Undo> apply(Board& live, const Candidate& c) {
    if (c.seal_ != seal(c) || live.bytes() != c.diff.before.bytes()) return {};
    auto fresh = preview(c.diff.before, c.diff.after, c.verifier_);
    if (!fresh || fresh->baseline != c.diff.baseline || fresh->result != c.diff.result ||
        fresh->delta != c.diff.delta || fresh->placement != c.diff.placement ||
        fresh->after.bytes() != c.diff.after.bytes() || live.bytes() != fresh->before.bytes()) return {};
    Undo token(live, fresh->after);
    static_assert(std::is_nothrow_swappable_v<Board>);
    using std::swap;
    swap(live, fresh->after);
    return token;
}
} // namespace kr::pareto
