// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/supply_chain_risk_msri.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
std::string ask(const char *prompt) {
    std::cout << prompt << '\n';
    std::string value;
    if (!std::getline(std::cin, value) || value.empty())
        throw std::invalid_argument("missing input");
    return value;
}

std::string read_local(const std::string &path) {
    if (path.starts_with("//") || path.starts_with("\\\\") || path.find("://") != path.npos ||
        !std::filesystem::is_regular_file(path))
        throw std::invalid_argument("expected a local file");
    std::ifstream file(path, std::ios::binary);
    std::ostringstream data;
    if (!(data << file.rdbuf()) || file.bad())
        throw std::invalid_argument("cannot read file");
    return data.str();
}
} // namespace

int main() try {
    using namespace kr::msri;
    auto path = ask("Enter the snapshot path (.csv, .json or .sqlite).");
    Format format = path.ends_with(".json")     ? Format::json
                    : path.ends_with(".sqlite") ? Format::sqlite
                                                : Format::csv;
    auto snapshot = read_local(path);
    auto bom = read_local(ask("Enter the design BOM path (.csv)."));
    auto now = ask("Enter the assessment date or UTC timestamp.");
    int age{}, boards{};
    std::cout << "Enter the maximum age in days and the board count.\n";
    std::istringstream input(ask("Use two integers."));
    std::string extra;
    if (!(input >> age >> boards) || input >> extra)
        throw std::invalid_argument("invalid age or board count");
    std::cout.precision(std::numeric_limits<double>::max_digits10);
    explore(snapshot, format, now, age, boards, bom, std::cin, std::cout);
    return 0;
} catch (const std::exception &e) {
    std::cerr << "Unassessed. " << e.what() << '\n';
    return 1;
}
