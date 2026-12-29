// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/board_input.hpp"

namespace kr {

// Parse bytes only. Never open project members or resolve library URLs.
BoardInput read_easyeda_pro_input(std::string_view bytes, std::string source, InputBudget budget = {});
bool is_easyeda_pro_log(std::string_view prefix);

}  // namespace kr
