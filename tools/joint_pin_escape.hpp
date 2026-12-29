// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 262. A single synthetic window, independent of the default routing passes.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <future>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"
#include "pin_permutation.hpp"

namespace kr::joint_pin_escape {

inline constexpr int count = 16;
inline constexpr int pitch = 2000;
inline constexpr int width = 250;
inline constexpr int clearance = 200;
inline constexpr int shapes = 6;  // two bend orders and four doglegs per pin and exit
inline constexpr int decision_limit = 100'000;

inline SwapContract contract() {
    return parse_swap_contract_json(R"({"schema_version":1,"groups":[
        {"type":"pins","name":"data","ref":"U1","pins":[
         "A1","A2","A3","A4","B1","B2","B3","B4","C1","C2","C3","C4","D1","D2","D3","D4"]}]})");
}

// U1 is row-major. J1 has four fixed exits per side, clockwise from the top.
// Both footprints initially have net N_A1 on pad A1, etc.
inline KiCadPcb fixture(const SwapContractGroup& group) {
    std::ostringstream out;
    out << R"((kicad_pcb (version 20260206) (generator "item262")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 14 14) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts")))";
    for (bool array : {true, false}) {
        out << R"((footprint "Test:Part" (layer "F.Cu") (at 0 0) (property "Reference" ")"
            << (array ? "U1" : "J1") << R"(" (at 0 0) (layer "F.SilkS")))";
        for (int i = 0; i < count; ++i) {
            const auto& name = group.units.at(i).name;
            int x = 4 + 2 * (i % 4), y = 4 + 2 * (i / 4);
            if (!array) {
                x = std::array{4, 6, 7, 8}[i % 4];
                y = 2;
                for (int turn = 0; turn < i / 4; ++turn) {
                    const int old_x = x;
                    x = 14 - y;
                    y = old_x;
                }
            }
            out << "(pad \"" << name << "\" smd circle (at " << x << ' ' << y
                << ") (size 0.8 0.8) (layers \"F.Cu\") (net \"N_" << name << "\"))";
        }
        out << ')';
    }
    return read_kicad_pcb(out.str() + ')');
}

using exact::Point;
using Path = std::vector<Point>;

// A bend in either order, or a dogleg through the nearest gap on either side
// of the pin in each axis. Keep a straight line only once for aligned endpoints.
inline std::set<Path> paths(Point pin, Point exit) {
    std::set<Path> result;
    auto add = [&](Point a, Point b) {
        Path path{pin, a, b, exit};
        path.erase(std::unique(path.begin(), path.end()), path.end());
        result.insert(std::move(path));
    };
    add({pin.x, exit.y}, exit);
    add({exit.x, pin.y}, exit);
    for (int d : {-pitch / 2, pitch / 2}) {
        if (pin.y != exit.y) add({pin.x + d, pin.y}, {pin.x + d, exit.y});
        if (pin.x != exit.x) add({pin.x, pin.y + d}, {exit.x, pin.y + d});
    }
    return result;
}

// The other 30 circular pads are obstacles, regardless of their eventual owners.
// All paths stay in the rectangle of pad centres, well inside the board edge.
inline bool clear(const Path& path, const std::vector<Point>& pads) {
    constexpr int radius = 400 + width / 2 + clearance + 10;  // includes the static margin
    for (Point p : pads) {
        if (p == path.front() || p == path.back()) continue;
        for (std::size_t i = 1; i < path.size(); ++i)
            if (exact::contact(path[i - 1], path[i], p, radius) == exact::Contact::Inside) return false;
    }
    return true;
}

struct Window {
    ConflictZone zone;
    HungarianResult matching;
    int paths_tested = 0;
};

inline Window make_window(const Board& board, int threads) {
    if (threads < 1 || threads > count) throw std::invalid_argument("Expected 1 to 16 workers.");
    std::vector<Point> pads;
    std::array<Point, count> pins{}, exits{};
    for (const auto& pad : board.pads) {
        const Point p{std::llround(pad.pos.x), std::llround(pad.pos.y)};
        pads.push_back(p);
        (pad.ref == "U1" ? pins : exits).at(pad.net) = p;
    }
    Window window;
    window.zone.nets.resize(count);
    std::vector<std::vector<std::int64_t>> costs(count, std::vector<std::int64_t>(count));
    std::array<int, count> tested{};
    // Independent rows, merged in net order. The solver itself is serial.
    auto generate = [&](int first) {
        for (int net = first; net < count; net += threads) {
            auto& row = window.zone.nets[net];
            row.net_id = net;
            const auto end = exits[net];
            for (int pin = 0; pin < count; ++pin) {
                const auto start = pins[pin];
                costs[net][pin] = std::abs(start.x - end.x) + std::abs(start.y - end.y);
                int id = pin * shapes;
                for (const auto& path : paths(start, end)) {
                    ++tested[net];
                    if (!clear(path, pads)) continue;
                    auto& candidate = row.candidates.emplace_back();
                    candidate.candidate_id = id++;
                    auto& wire = candidate.wires.emplace_back();
                    wire.width = width;
                    for (auto p : path) wire.pts.push_back({static_cast<double>(p.x), static_cast<double>(p.y)});
                }
            }
        }
    };
    std::vector<std::future<void>> workers;
    for (int t = 1; t < threads; ++t) workers.push_back(std::async(std::launch::async, generate, t));
    generate(0);
    for (auto& worker : workers) worker.get();
    for (int n : tested) window.paths_tested += n;
    window.matching = solve_hungarian(costs);
    return window;
}

struct Trial {
    Board board;
    RouteResult route;
    ConflictSatReport report;
    std::vector<std::size_t> destinations;
    std::string session;
};

enum class Method { TwoStage, Joint };

inline Trial solve(const KiCadPcb& pcb, const SwapContract& permission, const Board& original,
                   const Window& window, Method method, const RouterOptions& options) {
    ConflictZone zone = window.zone;
    if (method == Method::TwoStage) {
        for (auto& row : zone.nets)
            std::erase_if(row.candidates, [&](const auto& c) {
                return c.candidate_id / shapes != window.matching.assignment[row.net_id];
            });
    }
    // Every path starts at its pin centre on F.Cu. Choosing the same pin twice
    // is therefore a copper conflict in the item 82 graph, even after a bend.
    ConflictSatOptions limits;
    limits.max_decisions = decision_limit;
    limits.allow_partial = true;
    limits.extract_unsat_core = false;
    const auto solution = solve_conflict_zone(original, options, zone, limits);
    if (solution.status == ConflictSatStatus::BudgetExceeded) throw std::runtime_error("Window budget exhausted");

    Trial trial;
    if (method == Method::TwoStage) {
        trial.destinations.assign(window.matching.assignment.begin(), window.matching.assignment.end());
    } else {
        trial.destinations.resize(count, count);
        std::set<std::size_t> unused;
        for (int i = 0; i < count; ++i) unused.insert(i);
        for (const auto& choice : solution.report.chosen_candidates) {
            const auto pin = choice.candidate_id / shapes;
            trial.destinations[choice.net_id] = pin;
            unused.erase(pin);
        }
        // Complete a partial selection to a permutation without routing the open nets.
        auto next = unused.begin();
        for (auto& pin : trial.destinations)
            if (pin == count) pin = *next++;
    }
    const auto moves = pin_permutation::moves(permission.groups.front(), trial.destinations);
    const auto applied = apply_verified_swap_to_pcb(pcb, permission, moves);
    if (!applied.record.accepted || !applied.referee_report.passed) throw std::runtime_error("Invalid pin permutation");
    const auto swapped = read_kicad_pcb(applied.swapped_pcb_text);
    trial.board = build_router_board_from_kicad_pcb(swapped, extract_placement_board(swapped), nullptr, width, clearance);
    const auto cert = certify_and_apply_conflict_solution(trial.board, options, zone, solution, trial.route);
    if (!cert.committed) throw std::runtime_error(cert.reject_reason);
    trial.report = cert.report;
    std::ostringstream ses;
    write_ses(ses, trial.board, trial.route, "item262", "item262.dsn", moves);
    trial.session = ses.str();
    return trial;
}

struct Comparison {
    int paths_tested;
    std::int64_t lower_bound_um;
    Trial two_stage, joint;
};

inline Comparison compare(int threads) {
    const auto permission = contract();
    const auto pcb = fixture(permission.groups.front());
    const auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb), nullptr, width, clearance);
    const auto window = make_window(board, threads);
    RouterOptions options;
    options.threads = threads;
    return {window.paths_tested, window.matching.total_cost,
            solve(pcb, permission, board, window, Method::TwoStage, options),
            solve(pcb, permission, board, window, Method::Joint, options)};
}

// As in the golden tests, a version bump alone must not change the fingerprint.
inline std::string session_hash(std::string session) {
    const std::string version = "(host_version \"" KR_VERSION "\")";
    session.replace(session.find(version), version.size(), "(host_version)");
    return input_sha256(session);
}

inline std::string results_json(const Comparison& comparison) {
    const auto permission = contract();
    const auto& units = permission.groups.front().units;
    std::ostringstream out;
    out << std::boolalpha
        << "{\n  \"fixture\": \"synthetic-4x4\",\n  \"free_pins\": " << count
        << ",\n  \"paths_tested\": " << comparison.paths_tested
        << ",\n  \"max_decisions\": " << decision_limit
        << ",\n  \"max_conflict_edges\": " << kMaxConflictEdges
        << ",\n  \"full_escape_lower_bound_um\": " << comparison.lower_bound_um;
    auto row = [&](const char* name, const Trial& trial) {
        const auto& report = trial.report;
        out << ",\n  \"" << name << "\": {\n    \"destinations\": [";
        for (int i = 0; i < count; ++i)
            out << (i ? ", " : "") << '"' << units.at(trial.destinations[i]).name << '"';
        out << "],\n    \"escapes\": " << trial.route.connections_routed
            << ",\n    \"wire_um\": " << report.total_track_um
            << ",\n    \"vias\": " << report.total_vias
            << ",\n    \"expansions\": " << trial.route.expansions
            << ",\n    \"candidates\": " << report.total_candidates
            << ",\n    \"conflict_edges\": " << report.conflict_edges
            << ",\n    \"decisions\": " << report.decisions
            << ",\n    \"proved_optimal\": " << report.proved_optimal
            << ",\n    \"clearance_and_connectivity_verified\": " << report.certified
            << ",\n    \"violations\": " << report.certification_violations
            << ",\n    \"session_sha256_without_version\": \"" << session_hash(trial.session) << "\"\n  }";
    };
    row("two_stage", comparison.two_stage);
    row("joint", comparison.joint);
    const int gain = comparison.joint.route.connections_routed - comparison.two_stage.route.connections_routed;
    out << ",\n  \"joint_escape_gain\": " << gain << ",\n  \"kill_criterion_met\": " << (gain <= 0) << "\n}\n";
    return out.str();
}

}  // namespace kr::joint_pin_escape
