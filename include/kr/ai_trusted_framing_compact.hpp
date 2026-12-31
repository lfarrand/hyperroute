// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_framing {
using Token = std::int32_t;
using Tokens = std::vector<Token>;
struct Vocabulary {
    // Use the same local vocabulary as inference, with add_special=false.
    // is_control must also cover added delimiters such as thinking markers.
    std::function<Tokens(std::string_view text, bool parse_special)> tokenize;
    std::function<bool(Token)> is_control;
};

enum class Role { System, User, Assistant };
struct Message {
    Role role;
    std::string text;
};
enum class Thinking { ModelDefault, Disabled };

// Roles come from the application. Text, including all board and document
// fields, is always literal. Pass IDs directly to decode, never re-parse text.
Tokens frame(const Vocabulary&, std::span<const Message>, Thinking = Thinking::Disabled);

using Facts = std::map<std::string, std::string>;
struct Pins {
    std::string selection;
    Facts drc, erc, intent;  // All open findings and active .hrintent.json constraints.
};
struct Turn {
    std::string question, answer;
    Facts facts;  // Verified observations keyed by stable board fact ID.
};
struct Budget {
    std::size_t capacity, threshold, occupied, reserve;  // Per-slot tokens, including reply reserve.
};
struct Context {
    Tokens ids;
    std::string capsule;
    std::size_t folded = 0, omitted_facts = 0;
};

// Keep the newest whole turns. Fold older observations by ID, latest wins.
// If even the pins and current question do not fit, throw length_error.
Context compact(const Vocabulary&, const Pins&, std::span<const Turn>, std::string_view question, Budget,
                Thinking = Thinking::Disabled);
}  // namespace kr::ai_framing
