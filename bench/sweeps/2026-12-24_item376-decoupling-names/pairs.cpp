// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Item 376. Build once against each revision. See README.md.
#include "kr/decoupling_placement.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/teardrops.hpp"

#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 3) throw std::runtime_error("expected board path and region report path");
    using namespace kr;
    const auto pcb = read_kicad_pcb_file(argv[1]);
    const auto rules = load_kicad_design_rules(argv[1]);
    const auto report = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb, &rules));
    std::ofstream out(argv[2]);
    out << report.to_json();
    if (!out) throw std::runtime_error("cannot write the region report");

    // The threshold affects findings only. Expose every audited pin, even at zero distance.
    DecouplingAuditOptions opt;
    opt.check_routed_path_distance = false;
    opt.max_distance_mm = -1;
    const auto audit = audit_decoupling_proximity(pcb, opt);
    if (static_cast<int>(audit.findings.size()) != audit.total_ic_supply_pins_checked)
        throw std::runtime_error("missing audited pin");
    for (const auto& cap : audit.capacitors) std::cout << "AC\t" << cap.supply_net << '\t' << cap.reference << '\n';
    for (const auto& pin : audit.findings) std::cout << "AI\t" << pin.net_name << '\t' << pin.ic_ref << '\n';

    const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb, &rules, &report);
    std::set<std::string> present;
    for (const auto& part : board.parts) present.insert(part.ref);
    const auto& facts = report.decoupling_facts;
    const std::set<std::string> dnp(facts.unfitted_parts.begin(), facts.unfitted_parts.end());
    for (const auto& ref : dnp) std::cout << "DNP\t-\t" << ref << '\n';
    for (const auto& cap : facts.capacitors) {
        if (present.contains(cap.ref) && !dnp.contains(cap.ref))
            std::cout << "PC\t" << cap.supply_net << '\t' << cap.ref << '\n';
    }
    for (const auto& pin : facts.supply_pins) {
        if (present.contains(pin.ic_ref)) std::cout << "PI\t" << pin.net << '\t' << pin.ic_ref << '\n';
    }
    const auto plan = assign_decoupling_capacitors(board, facts, {}, {}, 1000.0);
    for (const auto& rule : plan.rules)
        std::cout << "PAIR\t" << rule.supply_net << '\t' << rule.cap_ref << '\t' << rule.ic_ref << '\n';
}
