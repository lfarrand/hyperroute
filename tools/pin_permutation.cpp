// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Build with cmake --build BUILD --target kr_pin_permutation.
// Use an unrouted copy with its project rules and a designer-approved item 256 contract.
// Each row gives the destination of each source pin in contract order. A positive
// difference between the default and best open counts is a net gain for this group.
#include "pin_permutation.hpp"

#include <charconv>
#include <iomanip>
#include <iostream>
#include <string_view>

#include "kr/board_input.hpp"
#include "kr/dsn_reader.hpp"

namespace {

void write_row(const std::string& board_id, const kr::SwapContractGroup& group, long long limit,
               std::string_view kind, const kr::pin_permutation::Trial& trial) {
    std::cout << board_id << '\t' << group.name << '\t' << group.ref << '\t' << kind << '\t'
              << limit << '\t' << trial.expansions << '\t' << trial.stopped_early << '\t'
              << trial.connections << '\t' << trial.opens << '\t' << trial.closed << '\t' << trial.lost
              << '\t' << trial.track_um << '\t' << trial.vias << '\t' << '[';
    // Contract names cannot contain control characters. Quote spaces, quotes and backslashes.
    for (std::size_t i = 0; i < trial.destinations.size(); ++i) {
        if (i) std::cout << ',';
        std::cout << std::quoted(group.units[trial.destinations[i]].name);
    }
    std::cout << "]\n";
    if (!std::cout) throw std::runtime_error("Cannot write the table.");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "Usage: kr_pin_permutation BOARD.kicad_pcb CONTRACT.json MAX_EXPANSIONS > trials.tsv\n";
        return 64;
    }
    try {
        long long limit = 0;
        const std::string_view text(argv[3]);
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, limit);
        if (parsed.ec != std::errc{} || parsed.ptr != end || limit <= 0)
            throw std::invalid_argument("Specify a positive integer for MAX_EXPANSIONS.");
        const auto pcb = kr::read_kicad_pcb_file(argv[1]);
        const auto board_id = kr::input_sha256(pcb.raw_text);
        const auto contract = kr::parse_swap_contract_json(kr::read_file(argv[2]));
        const auto rules = kr::load_kicad_design_rules(argv[1]);
        kr::DruEngineConfig config;
        config.raw_dru_text = kr::load_companion_dru_text(argv[1]);

        std::cout << "board_sha256\tgroup\tref\trow\tmax_expansions\texpansions\tstopped_early\t"
                     "connections\topens\tclosed\tlost\ttrack_um\tvias\tdestinations\n";
        bool measured = false;
        for (const auto& group : contract.groups) {
            if (group.type != kr::SwapUnitType::Pins || group.units.size() > 8) {
                std::cerr << "Skip " << group.name << ". This study needs two to eight single pins.\n";
                continue;
            }
            const auto result = kr::pin_permutation::measure(
                pcb, contract, group, rules, config, limit,
                [&](const auto& trial, const auto&, const auto&) { write_row(board_id, group, limit, "trial", trial); });
            write_row(board_id, group, limit, "default", result.original);
            write_row(board_id, group, limit, "best", result.best);
            measured = true;
        }
        if (!measured) throw std::invalid_argument("The contract has no group for this study.");
        if (!std::cout.flush()) throw std::runtime_error("Cannot write the table.");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Pin study failed. Discard the incomplete table. " << e.what() << '\n';
        return 1;
    }
}
