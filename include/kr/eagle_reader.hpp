// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <map>
#include <string_view>

#include "kr/board.hpp"

namespace kr {

struct EagleElement {
    std::string library, package;
    Transform placement;
    std::map<std::string, double> drills_um;
};

struct EagleInput {
    Board board;
    std::string version;
    std::map<int, int> layer_indices;
    std::map<std::string, EagleElement> elements;
    std::map<std::string, std::string> parameters;
};

bool is_eagle_xml(std::string_view bytes);
EagleInput read_eagle_input(std::string_view bytes, std::string source, InputBudget budget = {});

}  // namespace kr
