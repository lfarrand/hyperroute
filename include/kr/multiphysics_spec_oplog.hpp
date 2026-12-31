// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace kr::study {

enum class Unit { one, metre, kelvin, ampere, watt, pascal, hertz, second, volt, joule };
enum class Stage { geometry, mesh, solution, plots };
struct Invalidation {
    bool geometry = false, mesh = false, solution = false, plots = false;
    bool operator==(const Invalidation&) const = default;
};

struct Parameter {
    double value, min, max;
    Unit unit;
    Stage affects = Stage::solution;
    // Optional derived SI value. Decimal constants are dimensionless. Supports
    // identifiers, parentheses, unary signs and + - * / with dimension checks.
    std::string expression{};
    bool operator==(const Parameter&) const = default;
};

using Bindings = std::map<std::string, std::string>;
struct Spec {
    static constexpr std::string_view schema = "kr.multiphysics.spec.v1";
    std::map<std::string, Parameter> parameters;
    // Maps use stable block IDs as keys and local bindings/configuration as values.
    Bindings board, geometry, materials, physics, bc, coupling, mesh, study, datasets, plots;
    std::vector<std::string> assumptions, missing;

    std::map<std::string, double> values() const;
    std::string canonical() const;
    std::string sha256() const;
    static Spec parse(std::string_view json);
};

struct Entry {
    std::string actor, reason;
    std::string patch, inverse; // RFC 6902 arrays, canonical JSON
    std::string before_sha256, after_sha256, previous_sha256, sha256;
    bool valid = false, undo = false;
    Invalidation invalidated;
    bool operator==(const Entry&) const = default;
};

// Atomic, append-only transactions. Invalid requests throw std::invalid_argument
// before publication. Undo appends the inverse of the latest outstanding edit.
// Replay independently rebuilds and compares every entry, including inverses.
class OpLog {
public:
    explicit OpLog(Spec initial);
    const Spec& spec() const { return spec_; }
    const std::vector<Entry>& entries() const { return entries_; }
    Entry append(std::string_view patch, std::string actor = "user", std::string reason = {});
    Entry undo();
    static OpLog replay(Spec initial, const std::vector<Entry>& history);

private:
    Entry apply(std::string_view patch, std::string actor, std::string reason, bool undo);
    Spec spec_;
    std::vector<Entry> entries_;
    std::vector<std::size_t> pending_;
};

} // namespace kr::study
