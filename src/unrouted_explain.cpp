// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/unrouted_explain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/conflict_sat.hpp"
#include "kr/router.hpp"

namespace kr {

namespace {

std::string json_escape(const std::string& s) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            o << '\\' << static_cast<char>(c);
        } else if (c == '\n') {
            o << "\\n";
        } else if (c == '\r') {
            o << "\\r";
        } else if (c == '\t') {
            o << "\\t";
        } else if (c < 0x20) {
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
        } else {
            o << static_cast<char>(c);
        }
    }
    o << '"';
    return o.str();
}

std::string format_um(double um) {
    if (!std::isfinite(um)) return "0";
    // Quantize to 0.001 um (1 nm) and avoid negative zero.
    const double q = std::round(um * 1000.0) / 1000.0;
    const double clean = (std::abs(q) < 1e-9) ? 0.0 : q;
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3) << clean;
    std::string s = o.str();
    const std::size_t dot = s.find('.');
    if (dot != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s.empty() || s == "-0") s = "0";
    return s;
}

std::int64_t quantize_nm(double um) {
    if (!std::isfinite(um)) return 0;
    return static_cast<std::int64_t>(std::llround(um * 1000.0));
}

std::string layer_name_of(const Board& board, int layer) {
    if (layer >= 0 && layer < static_cast<int>(board.layers.size())) {
        return board.layers[static_cast<std::size_t>(layer)].name;
    }
    return {};
}

std::string to_lower_ascii(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool is_word_char(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

bool contains_phrase_word_bounded(const std::string& lower, const std::string& phrase) {
    if (phrase.empty() || lower.size() < phrase.size()) return false;
    std::size_t pos = 0;
    while ((pos = lower.find(phrase, pos)) != std::string::npos) {
        const bool left_ok = (pos == 0) || !is_word_char(lower[pos - 1]);
        const std::size_t end = pos + phrase.size();
        const bool right_ok = (end == lower.size()) || !is_word_char(lower[end]);
        if (left_ok && right_ok) return true;
        ++pos;
    }
    return false;
}

bool has_bounded_window_phrase(const std::string& lower) {
    const std::string prefix = "no solution among ";
    const std::string suffix = " candidates in this window";
    std::size_t pos = 0;
    while ((pos = lower.find(prefix, pos)) != std::string::npos) {
        std::size_t i = pos + prefix.size();
        std::size_t digits = 0;
        while (i < lower.size() && std::isdigit(static_cast<unsigned char>(lower[i])) != 0) {
            ++i;
            ++digits;
        }
        if (digits > 0 && lower.compare(i, suffix.size(), suffix) == 0) {
            return true;
        }
        pos += prefix.size();
    }
    return false;
}

WindowBoxUm compute_zone_window_um(const ConflictZone& zone, const std::vector<int>* filter_net_ids) {
    Box b;
    for (const auto& zn : zone.nets) {
        if (filter_net_ids != nullptr &&
            !std::binary_search(filter_net_ids->begin(), filter_net_ids->end(), zn.net_id)) {
            continue;
        }
        for (const auto& cand : zn.candidates) {
            for (const auto& w : cand.wires) {
                for (const auto& p : w.pts) b.add(p);
            }
            for (const auto& v : cand.vias) b.add(v.pos);
        }
    }
    if (b.empty()) return {};
    return WindowBoxUm{b.x0, b.y0, b.x1, b.y1, true};
}

std::vector<ContendedResource> merge_and_sort_contended(std::vector<ContendedResource> raw,
                                                        const std::set<std::string>* allowed_nets,
                                                        int max_items) {
    using Key = std::tuple<std::string, int, std::int64_t, std::int64_t, std::int64_t, std::int64_t>;
    std::map<Key, ContendedResource> merged;

    for (auto& r : raw) {
        if (r.kind != "cell" && r.kind != "track" && r.kind != "via") continue;
        if (allowed_nets != nullptr) {
            std::vector<std::string> kept;
            for (const auto& nm : r.nets) {
                if (allowed_nets->count(nm) > 0) kept.push_back(nm);
            }
            r.nets = std::move(kept);
            if (r.nets.empty()) continue;
        }
        std::sort(r.nets.begin(), r.nets.end());
        r.nets.erase(std::unique(r.nets.begin(), r.nets.end()), r.nets.end());

        double x1 = r.x_um;
        double y1 = r.y_um;
        double x2 = (r.kind == "track") ? r.x2_um : r.x_um;
        double y2 = (r.kind == "track") ? r.y2_um : r.y_um;
        if (r.kind == "track" && (quantize_nm(x2) < quantize_nm(x1) ||
                                  (quantize_nm(x2) == quantize_nm(x1) && quantize_nm(y2) < quantize_nm(y1)))) {
            std::swap(x1, x2);
            std::swap(y1, y2);
        }
        r.x_um = x1;
        r.y_um = y1;
        r.x2_um = x2;
        r.y2_um = y2;

        const Key key{r.kind, r.layer, quantize_nm(x1), quantize_nm(y1), quantize_nm(x2), quantize_nm(y2)};
        auto it = merged.find(key);
        if (it == merged.end()) {
            merged.emplace(key, std::move(r));
        } else {
            auto& dst = it->second;
            if (dst.layer_name.empty() && !r.layer_name.empty()) dst.layer_name = r.layer_name;
            dst.nets.insert(dst.nets.end(), r.nets.begin(), r.nets.end());
            std::sort(dst.nets.begin(), dst.nets.end());
            dst.nets.erase(std::unique(dst.nets.begin(), dst.nets.end()), dst.nets.end());
        }
    }

    std::vector<ContendedResource> out;
    out.reserve(merged.size());
    const bool require_pair = (allowed_nets != nullptr && allowed_nets->size() >= 2);
    for (auto& kv : merged) {
        if (require_pair && kv.second.nets.size() < 2) continue;
        out.push_back(std::move(kv.second));
    }
    if (max_items > 0 && static_cast<int>(out.size()) > max_items) {
        out.resize(static_cast<std::size_t>(max_items));
    }
    return out;
}

std::string no_core_statement_for_reason(const std::string& reason) {
    if (reason == "no_terminal_pad_access") {
        return "no legal grid terminal on the pad; no window core computed (no_terminal_pad_access)";
    }
    if (reason == "plane_fanout_only") {
        return "plane fan-out pad; no window core computed (plane_fanout_only)";
    }
    if (reason == "time_limit_reached") {
        return "search stopped at limit; no window core computed (time_limit_reached)";
    }
    if (reason == "verifier_dropped") {
        return "net removed by exact clearance verifier; no window core computed (verifier_dropped)";
    }
    if (reason == "conflict_repair_not_enabled") {
        return "bounded conflict window model did not run; no window core computed (conflict_repair_not_enabled)";
    }
    if (reason == "window_candidate_cap_exceeded") {
        return "candidate generation reached cap without proving a core; no window core computed (window_candidate_cap_exceeded)";
    }
    if (reason == "window_cell_limit_exceeded") {
        return "conflict window exceeded cell limit; no window core computed (window_cell_limit_exceeded)";
    }
    if (reason == "window_member_cap_exceeded") {
        return "conflict window exceeded net limit; no window core computed (window_member_cap_exceeded)";
    }
    if (reason == "solver_budget_exceeded") {
        return "conflict solver reached decision or edge limit; no window core computed (solver_budget_exceeded)";
    }
    if (reason == "immovable_blocker") {
        return "a blocking net is not movable in the window model; no window core computed (immovable_blocker)";
    }
    if (reason == "no_contending_blockers") {
        return "no movable contending blocker found in this window; no window core computed (no_contending_blockers)";
    }
    if (reason == "sat_solution_not_committed") {
        return "bounded window model found a candidate assignment that was not committed; no window core computed (sat_solution_not_committed)";
    }
    if (reason == "not_eligible_for_window_model") {
        return "net is outside bounded window model scope; no window core computed (not_eligible_for_window_model)";
    }
    if (reason == "below_conflict_repair_zone_min") {
        return "conflict zone had fewer than 5 movable nets for repair; no window core computed (below_conflict_repair_zone_min)";
    }
    const std::string tag = reason.empty() ? std::string("not_computed") : reason;
    return "no window core computed (" + tag + ")";
}

}  // namespace

const char* bare_board_obstacle_class_name(BareBoardObstacleClass c) {
    switch (c) {
        case BareBoardObstacleClass::SamePartPad: return "same_part_pad";
        case BareBoardObstacleClass::OtherPartPad: return "other_part_pad";
        case BareBoardObstacleClass::Keepout: return "keepout";
        case BareBoardObstacleClass::Hole: return "hole";
        case BareBoardObstacleClass::BoardEdge: return "board_edge";
        case BareBoardObstacleClass::ViaRule: return "via_rule";
        case BareBoardObstacleClass::LayerLimit: return "layer_limit";
    }
    return "keepout";
}

bool is_valid_bare_board_obstacle_class(const std::string& name) {
    return name == "same_part_pad" || name == "other_part_pad" || name == "keepout" || name == "hole" ||
           name == "board_edge" || name == "via_rule" || name == "layer_limit";
}

std::string format_scoped_core_statement(const ScopedUnroutedCore& core) {
    if (core.has_core) {
        int total_k = core.total_candidates_tried;
        if (total_k <= 0) {
            total_k = 0;
            for (const auto& c : core.candidates_per_net) total_k += c.candidates;
        }
        std::ostringstream o;
        o.imbue(std::locale::classic());
        o << "no solution among " << total_k << " candidates in this window";
        if (!core.candidates_per_net.empty()) {
            o << " (";
            for (std::size_t i = 0; i < core.candidates_per_net.size(); ++i) {
                if (i > 0) o << ", ";
                o << core.candidates_per_net[i].net << "=" << core.candidates_per_net[i].candidates;
            }
            o << ")";
        }
        return o.str();
    }
    if (core.bare_board_proven) {
        return "no path on the bare board (obstacle-only search proved zero legal path)";
    }
    return no_core_statement_for_reason(core.reason);
}

ScopedUnroutedCore make_bare_board_no_path_explanation(const WindowBoxUm& window,
                                                       std::vector<BareBoardObstacle> obstacles) {
    ScopedUnroutedCore core;
    core.present = true;
    core.has_core = false;
    core.bare_board_proven = true;
    core.status = "bare_board_no_path";
    core.reason = "bare_board_no_path";
    core.window = window;
    std::sort(obstacles.begin(), obstacles.end(), [](const BareBoardObstacle& a, const BareBoardObstacle& b) {
        const auto ka = std::tie(a.obstacle_class, a.id, a.layer, a.detail);
        const auto kb = std::tie(b.obstacle_class, b.id, b.layer, b.detail);
        if (ka != kb) return ka < kb;
        const std::int64_t ax = a.has_position ? quantize_nm(a.x_um) : 0;
        const std::int64_t bx = b.has_position ? quantize_nm(b.x_um) : 0;
        if (ax != bx) return ax < bx;
        const std::int64_t ay = a.has_position ? quantize_nm(a.y_um) : 0;
        const std::int64_t by = b.has_position ? quantize_nm(b.y_um) : 0;
        return ay < by;
    });
    obstacles.erase(std::unique(obstacles.begin(), obstacles.end(),
                                [](const BareBoardObstacle& a, const BareBoardObstacle& b) {
                                    return a.obstacle_class == b.obstacle_class && a.id == b.id && a.layer == b.layer &&
                                           a.detail == b.detail;
                                }),
                    obstacles.end());
    core.bare_board_obstacles = std::move(obstacles);
    core.statement = format_scoped_core_statement(core);
    return core;
}

ScopedUnroutedCore make_scoped_no_core_explanation(const std::string& reason,
                                                   const WindowBoxUm& window,
                                                   std::vector<NetCandidateCount> candidates_per_net,
                                                   std::vector<ContendedResource> contended) {
    ScopedUnroutedCore core;
    core.present = true;
    core.has_core = false;
    core.bare_board_proven = false;
    core.status = "no_core";
    core.reason = reason.empty() ? std::string("not_computed") : reason;
    core.window = window;
    std::sort(candidates_per_net.begin(), candidates_per_net.end(),
              [](const NetCandidateCount& a, const NetCandidateCount& b) {
                  if (a.net_id != b.net_id) return a.net_id < b.net_id;
                  return a.net < b.net;
              });
    int total_k = 0;
    for (const auto& c : candidates_per_net) total_k += c.candidates;
    core.candidates_per_net = std::move(candidates_per_net);
    core.total_candidates_tried = total_k;
    core.contended = merge_and_sort_contended(std::move(contended), nullptr, 64);
    core.statement = format_scoped_core_statement(core);
    return core;
}

ScopedUnroutedCore build_scoped_unsat_core_explanation_from_result(const Board& board,
                                                                   const RouterOptions& router_opt,
                                                                   const ConflictZone& zone,
                                                                   const ConflictSatResult& solution,
                                                                   const WindowBoxUm& window,
                                                                   std::vector<ContendedResource> extra_contended,
                                                                   int max_contended_items) {
    auto net_name = [&](int net_id) -> std::string {
        if (net_id >= 0 && net_id < static_cast<int>(board.nets.size())) {
            return board.nets[static_cast<std::size_t>(net_id)].name;
        }
        return "net_" + std::to_string(net_id);
    };

    if (solution.status == ConflictSatStatus::Sat) {
        std::vector<NetCandidateCount> counts;
        counts.reserve(zone.nets.size());
        for (const auto& zn : zone.nets) {
            counts.push_back(NetCandidateCount{zn.net_id, net_name(zn.net_id), static_cast<int>(zn.candidates.size())});
        }
        const WindowBoxUm w = window.valid ? window : compute_zone_window_um(zone, nullptr);
        return make_scoped_no_core_explanation("sat_solution_not_committed", w, std::move(counts),
                                               std::move(extra_contended));
    }

    if (solution.status == ConflictSatStatus::BudgetExceeded || !solution.report.minimal_unsat_core_proved ||
        solution.minimal_unsat_core_net_ids.empty()) {
        std::vector<NetCandidateCount> counts;
        counts.reserve(zone.nets.size());
        for (const auto& zn : zone.nets) {
            counts.push_back(NetCandidateCount{zn.net_id, net_name(zn.net_id), static_cast<int>(zn.candidates.size())});
        }
        const WindowBoxUm w = window.valid ? window : compute_zone_window_um(zone, nullptr);
        return make_scoped_no_core_explanation("solver_budget_exceeded", w, std::move(counts),
                                               std::move(extra_contended));
    }

    ScopedUnroutedCore core;
    core.present = true;
    core.has_core = true;
    core.bare_board_proven = false;
    core.status = "window_unsat_core";
    core.reason.clear();

    core.core_net_ids = solution.minimal_unsat_core_net_ids;
    std::sort(core.core_net_ids.begin(), core.core_net_ids.end());
    core.core_net_ids.erase(std::unique(core.core_net_ids.begin(), core.core_net_ids.end()), core.core_net_ids.end());

    std::set<std::string> core_net_name_set;
    core.core_nets.reserve(core.core_net_ids.size());
    for (const int nid : core.core_net_ids) {
        const std::string nm = net_name(nid);
        core.core_nets.push_back(nm);
        core_net_name_set.insert(nm);
    }

    // Index zone nets belonging strictly to the minimal UNSAT core.
    std::vector<const ConflictZoneNet*> core_zone_nets;
    core_zone_nets.reserve(core.core_net_ids.size());
    for (const int nid : core.core_net_ids) {
        const ConflictZoneNet* found = nullptr;
        for (const auto& zn : zone.nets) {
            if (zn.net_id == nid) {
                found = &zn;
                break;
            }
        }
        if (found != nullptr) {
            core_zone_nets.push_back(found);
            const int k = static_cast<int>(found->candidates.size());
            core.candidates_per_net.push_back(NetCandidateCount{nid, net_name(nid), k});
            core.total_candidates_tried += k;
        }
    }

    core.window = window.valid ? window : compute_zone_window_um(zone, &core.core_net_ids);

    // Collect exact geometric contended tracks and vias across all core net pairs.
    std::vector<ContendedResource> raw = std::move(extra_contended);
    for (std::size_t i = 0; i < core_zone_nets.size(); ++i) {
        const ConflictZoneNet& za = *core_zone_nets[i];
        const std::string name_a = net_name(za.net_id);
        for (std::size_t j = i + 1; j < core_zone_nets.size(); ++j) {
            const ConflictZoneNet& zb = *core_zone_nets[j];
            const std::string name_b = net_name(zb.net_id);
            for (const auto& ca : za.candidates) {
                for (const auto& cb : zb.candidates) {
                    const auto sites =
                        find_candidate_conflict_sites(board, router_opt, za.net_id, ca, zb.net_id, cb, 16);
                    for (const auto& s : sites) {
                        ContendedResource cr;
                        cr.kind = s.kind;
                        cr.layer = s.layer;
                        cr.layer_name = layer_name_of(board, s.layer);
                        cr.x_um = s.x_um;
                        cr.y_um = s.y_um;
                        cr.x2_um = s.x2_um;
                        cr.y2_um = s.y2_um;
                        cr.nets = {name_a, name_b};
                        raw.push_back(std::move(cr));
                    }
                }
            }
        }
    }

    core.contended = merge_and_sort_contended(std::move(raw), &core_net_name_set, max_contended_items);
    core.statement = format_scoped_core_statement(core);
    return core;
}

ScopedUnroutedCore build_scoped_unsat_core_explanation(const Board& board,
                                                       const RouterOptions& router_opt,
                                                       const ConflictZone& zone,
                                                       const WindowBoxUm& window,
                                                       const ConflictSatOptions* sat_opt,
                                                       std::vector<ContendedResource> extra_contended,
                                                       int max_contended_items) {
    ConflictSatOptions opt;
    if (sat_opt != nullptr) {
        opt = *sat_opt;
    } else {
        opt.max_decisions = 4096;
        opt.max_conflict_edges = 2048;
        opt.allow_partial = false;
        opt.optimize_objective = false;
        opt.extract_unsat_core = true;
    }
    opt.extract_unsat_core = true;
    const ConflictSatResult sol = solve_conflict_zone(board, router_opt, zone, opt);
    return build_scoped_unsat_core_explanation_from_result(board, router_opt, zone, sol, window,
                                                           std::move(extra_contended), max_contended_items);
}

std::string scoped_core_to_json(const ScopedUnroutedCore& core) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\"schema_version\": " << json_escape(kScopedExplainSchemaVersion)
      << ", \"status\": " << json_escape(core.status)
      << ", \"has_core\": " << (core.has_core ? "true" : "false")
      << ", \"bare_board_proven\": " << (core.bare_board_proven ? "true" : "false")
      << ", \"statement\": " << json_escape(core.statement)
      << ", \"reason\": " << (core.reason.empty() ? "null" : json_escape(core.reason))
      << ", \"core_nets\": [";
    for (std::size_t i = 0; i < core.core_nets.size(); ++i) {
        if (i > 0) o << ", ";
        o << json_escape(core.core_nets[i]);
    }
    o << "], \"window\": ";
    if (core.window.valid) {
        o << "{\"x0_um\": " << format_um(core.window.x0_um)
          << ", \"y0_um\": " << format_um(core.window.y0_um)
          << ", \"x1_um\": " << format_um(core.window.x1_um)
          << ", \"y1_um\": " << format_um(core.window.y1_um) << "}";
    } else {
        o << "null";
    }
    o << ", \"total_candidates_tried\": " << core.total_candidates_tried
      << ", \"candidates_per_net\": [";
    for (std::size_t i = 0; i < core.candidates_per_net.size(); ++i) {
        if (i > 0) o << ", ";
        o << "{\"net\": " << json_escape(core.candidates_per_net[i].net)
          << ", \"candidates\": " << core.candidates_per_net[i].candidates << "}";
    }
    o << "], \"contended\": [";
    for (std::size_t i = 0; i < core.contended.size(); ++i) {
        const auto& c = core.contended[i];
        if (i > 0) o << ", ";
        o << "{\"kind\": " << json_escape(c.kind)
          << ", \"layer\": " << c.layer
          << ", \"layer_name\": " << json_escape(c.layer_name)
          << ", \"x_um\": " << format_um(c.x_um)
          << ", \"y_um\": " << format_um(c.y_um);
        if (c.kind == "track") {
            o << ", \"x2_um\": " << format_um(c.x2_um)
              << ", \"y2_um\": " << format_um(c.y2_um);
        }
        o << ", \"nets\": [";
        for (std::size_t k = 0; k < c.nets.size(); ++k) {
            if (k > 0) o << ", ";
            o << json_escape(c.nets[k]);
        }
        o << "]}";
    }
    o << "], \"bare_board_obstacles\": [";
    for (std::size_t i = 0; i < core.bare_board_obstacles.size(); ++i) {
        const auto& ob = core.bare_board_obstacles[i];
        if (i > 0) o << ", ";
        o << "{\"class\": " << json_escape(ob.obstacle_class)
          << ", \"id\": " << json_escape(ob.id);
        if (!ob.ref.empty()) o << ", \"ref\": " << json_escape(ob.ref);
        if (!ob.net.empty()) o << ", \"net\": " << json_escape(ob.net);
        o << ", \"layer\": " << ob.layer
          << ", \"layer_name\": " << json_escape(ob.layer_name);
        if (ob.has_position) {
            o << ", \"x_um\": " << format_um(ob.x_um)
              << ", \"y_um\": " << format_um(ob.y_um);
        }
        if (!ob.detail.empty()) o << ", \"detail\": " << json_escape(ob.detail);
        o << "}";
    }
    o << "]}";
    return o.str();
}

std::string scoped_core_to_text(const ScopedUnroutedCore& core) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << core.statement;
    if (core.bare_board_proven && !core.bare_board_obstacles.empty()) {
        o << "; obstacles: ";
        const std::size_t show = std::min<std::size_t>(core.bare_board_obstacles.size(), 6);
        for (std::size_t i = 0; i < show; ++i) {
            const auto& ob = core.bare_board_obstacles[i];
            if (i > 0) o << ", ";
            o << ob.id << " (" << ob.obstacle_class << ")";
        }
        if (core.bare_board_obstacles.size() > show) {
            o << " (+" << (core.bare_board_obstacles.size() - show) << " more)";
        }
    }
    if (core.has_core) {
        o << "; core nets: [";
        for (std::size_t i = 0; i < core.core_nets.size(); ++i) {
            if (i > 0) o << ", ";
            o << core.core_nets[i];
        }
        o << "]";
        if (core.window.valid) {
            o << "; window um: [" << format_um(core.window.x0_um) << ", " << format_um(core.window.y0_um) << ", "
              << format_um(core.window.x1_um) << ", " << format_um(core.window.y1_um) << "]";
        }
        if (!core.contended.empty()) {
            o << "; contended: " << core.contended.size() << " item" << (core.contended.size() == 1 ? "" : "s");
            const std::size_t show = std::min<std::size_t>(core.contended.size(), 4);
            o << " (";
            for (std::size_t i = 0; i < show; ++i) {
                const auto& c = core.contended[i];
                if (i > 0) o << "; ";
                o << c.kind << "@";
                if (!c.layer_name.empty()) o << c.layer_name;
                else o << "L" << c.layer;
                o << "(" << format_um(c.x_um) << "," << format_um(c.y_um);
                if (c.kind == "track") {
                    o << "->" << format_um(c.x2_um) << "," << format_um(c.y2_um);
                }
                o << ") um";
            }
            o << ")";
        }
    }
    return o.str();
}

std::vector<WordingViolation> verify_explanation_text_wording(const std::string& text,
                                                              bool has_window_core,
                                                              bool bare_board_proven,
                                                              const std::string& context) {
    std::vector<WordingViolation> out;
    const std::string lower = to_lower_ascii(text);

    if (!bare_board_proven) {
        if (contains_phrase_word_bounded(lower, "unroutable")) {
            out.push_back(WordingViolation{context, "forbidden word 'unroutable' without bare-board proof"});
        }
        if (contains_phrase_word_bounded(lower, "infeasible")) {
            out.push_back(WordingViolation{context, "forbidden word 'infeasible' without bare-board proof"});
        }
        if (contains_phrase_word_bounded(lower, "no path")) {
            out.push_back(WordingViolation{context, "forbidden phrase 'no path' without bare-board proof"});
        }
    }
    if (has_window_core && !has_bounded_window_phrase(lower)) {
        out.push_back(WordingViolation{
            context, "bounded window core statement must contain 'no solution among <K> candidates in this window'"});
    }
    return out;
}

std::vector<WordingViolation> verify_scoped_core_wording(const ScopedUnroutedCore& core,
                                                         const std::string& context) {
    std::vector<WordingViolation> out;
    if (!core.present) {
        out.push_back(WordingViolation{context, "scoped_core is not present"});
        return out;
    }
    if (core.has_core && core.bare_board_proven) {
        out.push_back(WordingViolation{context, "has_core and bare_board_proven cannot both be true"});
    }
    if (core.has_core) {
        if (core.core_nets.empty()) {
            out.push_back(WordingViolation{context, "bounded window core has empty core_nets"});
        }
        if (core.candidates_per_net.empty() || core.total_candidates_tried <= 0) {
            out.push_back(WordingViolation{context, "bounded window core must report positive candidate counts"});
        }
    } else if (!core.bare_board_proven && core.reason.empty()) {
        out.push_back(WordingViolation{context, "missing stated reason when has_core and bare_board_proven are false"});
    }
    for (std::size_t i = 0; i < core.bare_board_obstacles.size(); ++i) {
        const auto& ob = core.bare_board_obstacles[i];
        if (!is_valid_bare_board_obstacle_class(ob.obstacle_class)) {
            out.push_back(WordingViolation{context, "invalid bare_board_obstacle class '" + ob.obstacle_class + "'"});
        }
        if (ob.id.empty()) {
            out.push_back(WordingViolation{context, "bare_board_obstacle has empty id"});
        }
    }

    auto stmt_v = verify_explanation_text_wording(core.statement, core.has_core, core.bare_board_proven, context);
    out.insert(out.end(), std::make_move_iterator(stmt_v.begin()), std::make_move_iterator(stmt_v.end()));
    return out;
}

bool sanitize_unproven_stage_wording(UnroutedExplain& explain,
                                     bool path_found,
                                     bool target_tree_empty,
                                     bool time_limited) {
    if (explain.scoped_core.bare_board_proven) return false;
    if (verify_explanation_text_wording(explain.stage, false, false, "").empty()) return false;
    if (path_found) {
        explain.stage = "marked unreachable during negotiation; blocked by other nets in full-board check";
    } else if (time_limited) {
        explain.stage = "not checked (time limit)";
    } else if (target_tree_empty) {
        explain.stage = "no legal target terminal for net";
    } else {
        explain.stage = "no room left by other nets' routing";
    }
    return true;
}

void sync_unrouted_issues_from_explain(NetRoute& net_route) {
    if (net_route.explain.empty()) return;
    std::vector<std::pair<std::string, std::string>> by_reason;
    for (const auto& ex : net_route.explain) {
        auto it = std::find_if(by_reason.begin(), by_reason.end(),
                               [&](const auto& item) { return item.first == ex.stage; });
        if (it == by_reason.end()) {
            by_reason.push_back({ex.stage, ex.pad});
        } else {
            it->second += " " + ex.pad;
        }
    }
    net_route.issues.clear();
    for (const auto& [why, pads] : by_reason) {
        net_route.issues.push_back(why + ": " + pads);
    }
}

std::vector<WordingViolation> verify_route_result_wording(const Board& board,
                                                          const RouteResult& res,
                                                          bool require_all_open_explained) {
    std::vector<WordingViolation> out;
    const std::size_t n = std::min(board.nets.size(), res.nets.size());
    for (std::size_t ni = 0; ni < n; ++ni) {
        const NetRoute& nr = res.nets[ni];
        if (nr.connections <= 0 || nr.complete()) continue;
        const std::string net_ctx = board.nets[ni].name;
        if (require_all_open_explained && nr.explain.empty()) {
            out.push_back(WordingViolation{net_ctx, "open net has no UnroutedExplain entries"});
            continue;
        }
        for (const auto& ex : nr.explain) {
            const std::string ctx = net_ctx + ":" + ex.pad;
            if (!ex.scoped_core.present) {
                if (require_all_open_explained) {
                    out.push_back(WordingViolation{ctx, "open connection is missing scoped_core"});
                }
                continue;
            }
            auto v1 = verify_scoped_core_wording(ex.scoped_core, ctx);
            out.insert(out.end(), std::make_move_iterator(v1.begin()), std::make_move_iterator(v1.end()));
            auto v2 = verify_explanation_text_wording(ex.stage, false, ex.scoped_core.bare_board_proven, ctx + ".stage");
            out.insert(out.end(), std::make_move_iterator(v2.begin()), std::make_move_iterator(v2.end()));
            auto v3 = verify_explanation_text_wording(scoped_core_to_text(ex.scoped_core), ex.scoped_core.has_core,
                                                      ex.scoped_core.bare_board_proven, ctx + ".text");
            out.insert(out.end(), std::make_move_iterator(v3.begin()), std::make_move_iterator(v3.end()));
        }
        // Check net-level issue summary lines: "no path" is valid only when every listed pad
        // in that line has bare_board_proven == true.
        for (std::size_t ii = 0; ii < nr.issues.size(); ++ii) {
            const std::string& issue = nr.issues[ii];
            bool issue_bare_proven = false;
            if (!nr.explain.empty()) {
                const std::size_t sep = issue.rfind(": ");
                if (sep != std::string::npos) {
                    std::istringstream iss(issue.substr(sep + 2));
                    std::string pad_tok;
                    bool saw_pad = false;
                    bool all_bare = true;
                    while (iss >> pad_tok) {
                        saw_pad = true;
                        bool pad_bare = false;
                        for (const auto& ex : nr.explain) {
                            if (ex.pad == pad_tok && ex.scoped_core.bare_board_proven) {
                                pad_bare = true;
                                break;
                            }
                        }
                        if (!pad_bare) {
                            all_bare = false;
                            break;
                        }
                    }
                    issue_bare_proven = saw_pad && all_bare;
                } else {
                    issue_bare_proven = std::all_of(
                        nr.explain.begin(), nr.explain.end(),
                        [](const UnroutedExplain& ex) { return ex.scoped_core.bare_board_proven; });
                }
            }
            auto v4 = verify_explanation_text_wording(issue, false, issue_bare_proven,
                                                      net_ctx + ".issues[" + std::to_string(ii) + "]");
            out.insert(out.end(), std::make_move_iterator(v4.begin()), std::make_move_iterator(v4.end()));
        }
    }
    return out;
}

}  // namespace kr
