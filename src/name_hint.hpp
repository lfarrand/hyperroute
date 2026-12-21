// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <initializer_list>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace kr::detail {

// Count one insertion, deletion, substitution or adjacent swap. Names are ASCII.
// Do not allocate a distance table for an untrusted option or JSON key.
inline bool one_edit(std::string_view a, std::string_view b) {
    if (a.size() > b.size()) std::swap(a, b);
    if (b.size() - a.size() > 1) return false;
    while (!a.empty() && a.front() == b.front()) {
        a.remove_prefix(1);
        b.remove_prefix(1);
    }
    if (a.size() < b.size()) return a == b.substr(1);
    if (a.empty()) return false;
    return a.substr(1) == b.substr(1) ||
           (a.size() >= 2 && a[0] == b[1] && a[1] == b[0] && a.substr(2) == b.substr(2));
}

class NameHint {
public:
    explicit NameHint(std::string_view name) : name_(name) {}

    // A name can occur more than once in the help text.
    void consider(std::string_view candidate) {
        if (candidate == match_ || !one_edit(name_, candidate)) return;
        if (!match_.empty()) ambiguous_ = true;
        match_ = candidate;
    }

    std::string text() const {
        if (ambiguous_ || match_.empty()) return ". See --help.";
        return ". Did you mean '" + std::string(match_) + "'? See --help.";
    }

private:
    std::string_view name_;
    std::string_view match_;
    bool ambiguous_ = false;
};

inline std::string key_hint(std::string_view key, std::initializer_list<std::string_view> names) {
    NameHint hint(key);
    for (auto name : names) hint.consider(name);
    return hint.text();
}

// check_options.py checks the parser against the help text. Extract names
// only on the error path. The views refer to the caller's help text.
inline std::set<std::string_view> option_names(std::string_view help) {
    std::set<std::string_view> names;
    constexpr std::string_view chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
    for (auto start = help.find_first_of(chars); start != help.npos; start = help.find_first_of(chars)) {
        help.remove_prefix(start);
        const auto end = help.find_first_not_of(chars);
        const auto word = help.substr(0, end);
        const auto prefix = word.starts_with("--") ? 2u : 1u;
        if (word.front() == '-' && word.size() > prefix && word[prefix] >= 'a' && word[prefix] <= 'z')
            names.insert(word);
        if (end == help.npos) break;
        help.remove_prefix(end);
    }
    return names;
}

// A quoted argument or a decoded JSON key can contain a line break.
inline std::string single_line(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (static_cast<unsigned char>(c) < 0x20) out += '?';
        else out += c;
    }
    return out;
}

}  // namespace kr::detail
