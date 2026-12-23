// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace kr {

struct DruToken {
    enum class Kind { End, Ident, String, LParen, RParen, And, Or, Not, Eq, Neq, Comma, Invalid };
    Kind kind = Kind::End;
    std::string text;
};

// Split a KiCad rule condition into tokens. The last token is End.
std::vector<DruToken> tokenize_condition(std::string_view cond);

}  // namespace kr
