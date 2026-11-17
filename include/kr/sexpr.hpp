// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Minimal S-expression reader for Specctra DSN/SES files.
//
// Specctra quirks handled:
//  * atoms may contain any character except whitespace and parentheses
//    (e.g. `Rect[T]Pad_600x1550_um`, `Via[0-1]_600:300_um`);
//  * `(string_quote X)` changes the quote character for the rest of the file
//    and is itself written with an unbalanced quote, e.g. `(string_quote ")`;
//  * quoted strings have no escape sequences.

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

class ParseError : public std::runtime_error {
public:
    ParseError(const std::string& msg, int line)
        : std::runtime_error("line " + std::to_string(line) + ": " + msg), line_(line) {}
    int line() const { return line_; }

private:
    int line_;
};

struct SNode {
    bool is_list = false;
    bool quoted = false;          // atom came from a quoted string
    int line = 0;
    std::string atom;             // valid when !is_list
    std::vector<SNode> items;     // valid when is_list

    // List helpers ---------------------------------------------------------
    // Keyword of a list, i.e. its first atom ("" if none).
    const std::string& head() const;
    // First child list whose keyword is `key`, or nullptr.
    const SNode* find(std::string_view key) const;
    // All child lists whose keyword is `key`.
    std::vector<const SNode*> find_all(std::string_view key) const;
    // Atom at index i (throws ParseError if missing or a list).
    const std::string& atom_at(std::size_t i) const;
    // Numeric atom at index i (throws ParseError if not a number).
    double number_at(std::size_t i) const;
    std::size_t size() const { return items.size(); }
};

// Parse exactly one top-level list. Throws ParseError on malformed input.
SNode parse_sexpr(std::string_view text);

// True if `s` parses completely as a floating point number.
bool parse_number(std::string_view s, double& out);

}  // namespace kr
