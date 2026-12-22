// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Pin-swap contract and permutation verifier (plan item 256).
//
// The designer lists the permitted swaps in a contract file. KiCad does not
// check that two pins are equivalent, and this code cannot know it. The
// contract is the only source of permission.
//
// A permutation is a list of moves between pads. The net on `from` goes to
// `to`. A pad that no move names keeps its net.

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/bus_guidance.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

enum class SwapUnitType { Pins, Channels, Pairs };

// The pads that move together. A single pin has the role "pin". A pair has the
// roles "p" and "n". The contract names the roles of a channel.
struct SwapUnit {
    std::string name;
    std::map<std::string, std::string> terminals;  // role -> pad number
};

struct SwapContractGroup {
    std::string name;
    SwapUnitType type = SwapUnitType::Pins;
    std::string ref;
    bool allow_polarity_reversal = false;  // Pairs only.
    std::vector<SwapUnit> units;
};

struct SwapContract {
    std::vector<SwapContractGroup> groups;
};

using SwapPad = std::pair<std::string, std::string>;  // reference, pad number

struct SwapMove {
    SwapPad from;
    SwapPad to;
    auto operator<=>(const SwapMove&) const = default;
};

enum class SwapRefusalCode {
    PadMissing,
    PadAmbiguous,
    NotPermutation,
    OutsideContract,
    CrossesGroups,
    ChannelSplit,
    PairSplit,
    RoleChanged,
    PolarityReversed,
    InverseFailed,
};

const char* swap_refusal_code_name(SwapRefusalCode code);

struct SwapRefusal {
    SwapRefusalCode code = SwapRefusalCode::PadMissing;
    std::string group;   // Empty if the refusal is not about one group.
    std::string object;  // A pad, a move or a unit.
    std::string message;
};

// The record of one permutation. A refused permutation has no moves, no
// inverse and no assignments, so that no tool can apply it by mistake.
struct SwapRecord {
    bool accepted = false;
    std::vector<SwapMove> moves;    // In order of `from`. A move to the same pad is left out.
    std::vector<SwapMove> inverse;  // In order of `from`.
    std::vector<PinFinalAssignment> final_assignments;  // Only the pads whose net changes.
    std::vector<SwapRefusal> refusals;
};

using PadNetlist = std::map<SwapPad, std::string>;

// Read a version 1 contract or permutation file. These functions reject unknown
// keys. They throw std::invalid_argument and name the bad field.
SwapContract parse_swap_contract_json(std::string_view text);
std::vector<SwapMove> parse_swap_permutation_json(std::string_view text);

// Move the nets. All moves read the netlist as it was before the first move.
// Throws std::out_of_range if a move names a pad that is not in the netlist.
PadNetlist apply_swap_moves(const PadNetlist& netlist, const std::vector<SwapMove>& moves);

// Check the permutation against the contract and the board. The board does not change.
SwapRecord verify_swap_permutation(const KiCadPcb& pcb, const SwapContract& contract,
                                   const std::vector<SwapMove>& permutation);

// Write the record as JSON. "permutation" and "inverse" are complete permutation
// files. "final_assignments" has the form that parse_eco_swap_json() reads.
std::string format_swap_record_json(const SwapRecord& record);

}  // namespace kr