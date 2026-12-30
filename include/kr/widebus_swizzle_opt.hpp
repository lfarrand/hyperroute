// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/swap_change_record.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace kr::widebus {

enum class Memory { Ddr4, Ddr5, Lpddr5, Hbm };

// Pad numbers at the swappable component, in logical order before the ECO.
// Positive equal group numbers grant permission. Zero fixes a byte or bit
// in its slot. Bit groups are local to a byte. ECC freezes the entire lane.
struct Lane {
    std::array<std::string, 8> dq;
    std::string dqs_p, dqs_n, dm_dbi; // Empty mask pad if absent.
    unsigned byte_group = 0;
    std::array<unsigned, 8> bit_group{};
    bool polarity_locked = true, ecc = false;
};
struct Contract {
    Memory family;
    std::string ref;
    std::vector<Lane> lanes; // Byte0..Byte7, optional ECC.
};

// Validate arbitrary proposed pad moves, including implicit identities.
// Malformed contracts throw. Illegal moves return an empty refused record.
SwapChangeRecord annotate(const KiCadPcb&, const Contract&, const std::vector<SwapMove>&);

struct Score {
    std::int64_t cost_nm, length_nm;
    unsigned crossings;
    auto operator<=>(const Score&) const = default;
};
struct Options {
    unsigned trials = 4096, workers = 1;
    unsigned crossing_penalty_um = 1000;
};
struct Result {
    Score before, after;
    unsigned evaluated;
    SwapChangeRecord change;
};
// Each signal needs exactly one remote pad. Best-improvement transpositions
// minimize straight-line distance plus the penalty per proper intersection.
// The trial budget counts candidates, independent of worker count.
Result optimize(const KiCadPcb&, const Contract&, Options options = {});

} // namespace kr::widebus
