// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/circuit_crate.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <iosfwd>
#include <string>
#include <vector>

namespace kr::merge {

struct Design {
    std::string primary, companion;
    bool operator==(const Design&) const = default;
};

// Return stable rule identifiers. Recompute the contracts from each supplied
// revision, including subsets. Throw if the evidence is incomplete.
using Guarantees = std::function<std::vector<std::string>(const Design&)>;
std::vector<std::string> failures(const crate::Proof& proof);

struct Options {
    std::string project, rules; // Fixed .kicad_pro and .kicad_dru bytes.
    Guarantees guarantees;
    unsigned threads = 1;
};
struct Result {
    Design output; // Empty on conflict. Never use an unchecked candidate.
    std::string conflict;
    std::vector<std::string> witness, reconciled, repaired, library_warnings;
    std::optional<std::array<std::int64_t, 4>> copper_box_nm;
    std::string json() const;
};

// Use the local KiCad 10.0.9 CLI. Invalid input and unavailable checks throw.
Result three_way(const Design& base, const Design& ours, const Design& theirs, const Options& options = {});

struct Paths {
    std::string base, ours, theirs, out;
};
int run(const Paths& files, const Paths& companion, const std::string& project,
        const std::string& report, unsigned threads, std::ostream& out, std::ostream& err);

} // namespace kr::merge
