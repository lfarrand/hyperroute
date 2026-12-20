// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Offline driver for pin_copper_replay.py. Read the exported copper as fixed
// tracks and vias. Do not run any plan stage.
#include <exception>
#include <iostream>

#include "kr/dsn_reader.hpp"
#include "pin_audit.hpp"

int main(int argc, char** argv) try {
    if (argc != 3) {
        std::cerr << "Usage: pin_copper_audit board.dsn plan.json\n";
        return 2;
    }
    const auto board = kr::read_dsn(kr::read_file(argv[1]));
    const auto parsed = kr::parse_routing_plan_json(kr::read_file(argv[2]));
    kr::RouterOptions options;
    kr::PlanExecutionReport report;
    report.validation_errors = parsed.errors;
    const auto bound = kr::detail::bind_pins(board, parsed.plan, options, report.validation_errors);
    if (!parsed.ok || !report.validation_errors.empty() || bound.empty()) {
        std::cerr << kr::format_plan_report_json(report, false);
        return 1;
    }
    for (const auto& pins : bound) {
        report.pin_audits.push_back(kr::detail::audit_pins(board, {}, parsed.plan.pin_constraints.at(pins.constraint),
                                                          options.pin_trees.at(pins.net), pins));
    }
    std::cout << kr::format_plan_report_json(report, false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
