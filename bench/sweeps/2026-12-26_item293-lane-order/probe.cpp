// SPDX-License-Identifier: AGPL-3.0-or-later
// Item 293. Route all active buses together on the original board grid.
#include "kr/bus_guidance.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>

using namespace kr;

int main(int argc, char** argv) {
    if (argc < 6 || (argc - 6) % 2)
        throw std::invalid_argument("Use probe INPUT.dsn OUTPUT.ses THREADS ORDER LIMIT [project rules]");
    std::ifstream input(argv[1], std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read the DSN file.");
    Board board = read_dsn(std::string(std::istreambuf_iterator<char>(input), {}));
    RouterOptions opt;
    opt.threads = std::stoi(argv[3]);
    const std::string order = argv[4];
    opt.pass_expansions_budget = std::stoll(argv[5]);
    for (auto lane : {BusLaneOrder::Default, BusLaneOrder::Reversed,
                      BusLaneOrder::OutsideIn, BusLaneOrder::PadRowPosition}) {
        if (order != bus_lane_order_name(lane)) continue;
        opt.bus_lane_order = lane;
        opt.bus_lane_order_override_active = true;
        opt.bus_serial_pass0 = true;
    }
    if (!opt.bus_lane_order_override_active && (order != "default" || opt.pass_expansions_budget))
        throw std::invalid_argument("Invalid order or limit.");

    // Accept only the project options for the six boards.
    for (int i = 6; i < argc; i += 2) {
        const std::string key = argv[i], value = argv[i + 1];
        if (key == "--edge-clearance-um") opt.edge_clearance_um = std::stod(value);
        else if (key == "--min-clearance-um") opt.min_clearance_um = std::stod(value);
        else if (key == "--hole-clearance-um") opt.hole_clearance_um = std::stod(value);
        else if (key == "--hole-to-hole-um") opt.hole_to_hole_um = std::stod(value);
        else if (key == "--class-clearance-um" && value.rfind('=') != std::string::npos) {
            const auto eq = value.rfind('=');
            RuleFloor floor{RuleFloor::Target::Class, value.substr(0, eq), 0, std::stod(value.substr(eq + 1))};
            for (const auto& warning : apply_rule_floors(board, {floor})) std::cerr << warning << '\n';
        } else throw std::invalid_argument(key);
    }

    std::map<int, std::vector<int>> buses;
    for (const auto& cluster : cluster_buses(board, opt.bus_options).clusters) {
        std::vector<int> ids;
        for (const auto& member : cluster.members) {
            const auto& pads = board.nets.at(member.net_id).pads;
            if (std::count_if(pads.begin(), pads.end(), [&](int i) {
                    return board.pad_place(board.pads.at(i)) == PadPlace::OnBoard;
                }) >= 2) ids.push_back(member.net_id);
        }
        if (ids.size() < 2) continue;
        for (int id : ids) opt.only_nets.push_back(board.nets.at(id).name);
        buses.emplace(cluster.cluster_id, std::move(ids));
    }
    if (buses.empty()) throw std::runtime_error("No active bus.");
    opt.profile_searches = 1000000;
    const auto result = route_board(board, opt);
    if (result.stopped_early || result.top_searches.size() >= static_cast<std::size_t>(opt.profile_searches))
        throw std::runtime_error("The route or the search profile is incomplete.");
    std::ofstream session(argv[2]);
    write_ses(session, board, result, "bus.ses", "input.dsn");
    session.close();
    if (!session) throw std::runtime_error("Cannot write the session.");

    // The pass limit counts fine A* expansions. The total also includes coarse searches.
    std::map<std::string, long long> fine, negotiation;
    for (const auto& search : result.top_searches) {
        fine[search.net] += search.expansions;
        if (search.phase.starts_with("negotiate ")) negotiation[search.net] += search.expansions;
    }
    long long coarse = 0, pass_work = 0, previous = 0;
    for (const auto& phase : result.phases) {
        coarse += phase.coarse_expansions;
        if (phase.name.starts_with("negotiate ")) {
            previous = pass_work;
            pass_work += phase.expansions - phase.coarse_expansions;
        }
    }
    std::cout << "layers,connections,routed,violations,vias,track_mm,expansions,passes,stopped,workers,coarse,previous,pass_work\n"
              << board.layers.size() << ',' << result.connections << ',' << result.connections_routed << ','
              << verify_routes(board, result, opt).size() << ',' << result.audit.vias << ','
              << std::fixed << result.audit.track_mm << ',' << result.expansions << ',' << result.iterations
              << ',' << result.pass_budget_stopped << ',' << result.workers
              << ',' << coarse << ',' << previous << ',' << pass_work << '\n';
    std::cout << "cluster,width,connections,routed,fine,negotiation\n";
    for (const auto& [cluster, ids] : buses) {
        int connections = 0, routed = 0;
        long long expansions = 0, passes = 0;
        for (int id : ids) {
            const auto& net = result.nets.at(id);
            connections += net.connections;
            routed += net.connections_routed;
            const auto& name = board.nets.at(id).name;
            expansions += fine[name];
            passes += negotiation[name];
        }
        std::cout << cluster << ',' << ids.size() << ',' << connections << ',' << routed
                  << ',' << expansions << ',' << passes << '\n';
    }
}
