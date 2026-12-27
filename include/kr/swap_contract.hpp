// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Pin-swap contract, channel and pair selection and permutation verifier (items 256, 259, 261).
//
// The designer lists the permitted swaps in a contract file. KiCad does not
// check that two pins or channels are equivalent, and this code cannot know it.
// The contract is the only source of permission.
//
// A permutation is a list of moves between pads. The net on `from` goes to
// `to`. A pad that no move names keeps its net.

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/bus_guidance.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/input_referee.hpp"
#include "kr/kicad_pcb.hpp"

namespace kr {

enum class SwapUnitType { Pins, Channels, Pairs };

// The pads that move together. A single pin has the role "pin". A pair has the
// roles "p" and "n". The contract names the roles of a channel.
struct SwapUnit {
    std::string name;
    std::map<std::string, std::string> terminals;  // role -> pad number
    bool equal = true;                             // Channels only: false marks this channel as different.
    std::string channel_class;                     // Channels only: optional class for equal channels.
};

struct SwapContractGroup {
    std::string name;
    SwapUnitType type = SwapUnitType::Pins;
    std::string ref;
    bool allow_polarity_reversal = false;  // Pairs only.
    std::vector<std::string> shared_pins;  // Channels only: fixed shared pins (enable, supply, ground).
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
    SharedPinMoved,
    ChannelUnequal,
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

// True when two channels in one group can exchange places.
bool channels_are_equal(const SwapUnit& a, const SwapUnit& b);

// Read a version 1 contract or permutation file. These functions reject unknown
// keys. They throw std::invalid_argument and name the bad field.
SwapContract parse_swap_contract_json(std::string_view text);
std::vector<SwapMove> parse_swap_permutation_json(std::string_view text);

// Expand a channel-level permutation (from channel name -> to channel name)
// into atomic terminal moves that keep each terminal role.
std::vector<SwapMove> make_channel_permutation_moves(
    const SwapContract& contract, std::string_view group_name,
    const std::vector<std::pair<std::string, std::string>>& channel_moves);

// Expand a swap between two channels into atomic terminal moves.
std::vector<SwapMove> make_channel_swap_moves(const SwapContract& contract, std::string_view group_name,
                                              std::string_view channel_a, std::string_view channel_b);

// Move the nets. All moves read the netlist as it was before the first move.
// Throws std::out_of_range if a move names a pad that is not in the netlist.
PadNetlist apply_swap_moves(const PadNetlist& netlist, const std::vector<SwapMove>& moves);

// Check the permutation against the contract and the board. The board does not change.
SwapRecord verify_swap_permutation(const KiCadPcb& pcb, const SwapContract& contract,
                                   const std::vector<SwapMove>& permutation);

// Select minimum-length swaps among equal channels in the contract.
// Shared pins, unequal channels and (unless allow_routed_pads) channels with
// attached copper stay in place. Verifies the selected permutation against the contract.
SwapRecord optimize_channel_swaps(const KiCadPcb& pcb, const SwapContract& contract,
                                  bool allow_routed_pads = false);

struct PairSwapScore {
    int opens = 0;
    std::int64_t total_abs_skew_nm = 0;
    auto operator<=>(const PairSwapScore&) const = default;
};

struct PairSwapSelection {
    SwapRecord selected;  // Empty moves keep the original assignment. A refusal has no scores.
    PairSwapScore original;
    PairSwapScore proposed;
    std::string routed_pcb_text;  // Trial copper for the selected assignment, separate from the pad ECO.
};

namespace detail {
// A hard refusal or a missing result invalidates the whole comparison.
void validate_pair_swap_trial(const DiffPairBoardRouteResult& trial, const std::vector<DiffPairIntent>& intents);
}  // namespace detail

// Compare two assignments of one group. Without explicit moves, exchange two pairs
// without a reversal. The original assignment wins a tie.
PairSwapSelection select_pair_swap(const KiCadPcb& pcb, const SwapContract& contract,
                                   std::string_view group_name,
                                   const std::optional<std::vector<SwapMove>>& moves,
                                   const KiCadDesignRules& rules, const DiffPairRouteOptions& options = {});

struct AppliedSwapResult {
    SwapRecord record;
    std::string swapped_pcb_text;       // Empty when refused.
    InputRefereeReport referee_report;  // Independent board comparison with record as ECO.
};

// Verify the permutation, apply accepted swaps losslessly to the board text,
// and check the written board against the input with the input referee.
AppliedSwapResult apply_verified_swap_to_pcb(const KiCadPcb& pcb, const SwapContract& contract,
                                             const std::vector<SwapMove>& permutation,
                                             bool allow_routed_pads = false);

// Write the record as JSON. "permutation" and "inverse" are complete permutation
// files. "final_assignments" has the form that parse_eco_swap_json() reads.
std::string format_swap_record_json(const SwapRecord& record);

}  // namespace kr
