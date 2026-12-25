// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// KiCad 10.0.9 swap change record, inverse record, Specctra (was_is ...) formatter,
// and post-apply schematic-netlist vs board comparator (plan item 260).
//
// Verified on KiCad 10.0.9:
//  - KiCad 10.0.9 back-annotates pin and unit swaps from a board to a schematic
//    through Tools > Update Schematic from PCB... using the updated pad nets in
//    the .kicad_pcb file, with Preferences > Schematic Editor > Editing Options >
//    "Allow unconstrained pin swaps" enabled.
//  - KiCad 10.0.9's Specctra SES importer accepts (was_is (pins <from> <to>) ...)
//    in a .ses session file, where <from> and <to> use <ref>-<pin> syntax (quoting
//    the reference or pin part separately if it contains '-', spaces, or parens).
//  - KiCad 10.0.9 exports the schematic netlist with:
//      kicad-cli sch export netlist --format kicadsexpr -o <out.net> <in.kicad_sch>

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "kr/bus_guidance.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/swap_contract.hpp"

namespace kr {

// One direction (forward or inverse) of an accepted swap change record.
struct SwapChangeDirection {
    std::vector<SwapMove> moves;                       // Canonical order by `from`; identity moves omitted.
    std::vector<PinFinalAssignment> final_assignments; // Pads whose net changes, sorted by (ref, pad).
    std::vector<SwapPad> omit_net_clause_pads;         // Pads whose target state omits (net ...) in KiCad 10.
    std::string was_is_ses;                            // Specctra (was_is (pins ...)) block; empty if no moves.
    std::vector<std::string> procedure;                // Verified KiCad 10.0.9 steps in ASD-STE100 STE.
};

// Complete change record for an accepted or refused swap permutation.
// A refused record leaves forward and inverse empty so no tool can apply it by mistake.
struct SwapChangeRecord {
    int schema_version = 1;
    std::string kicad_version = "10.0.9";
    std::string back_annotation_method = "kicad_pcb_update_schematic_from_pcb";
    bool accepted = false;
    std::string board_sha256_before;
    std::string board_sha256_after;
    SwapChangeDirection forward;
    SwapChangeDirection inverse;
    std::vector<SwapRefusal> refusals;
};

// Format one Specctra pin reference `<ref>-<pin>` for KiCad 10.0.9 (was_is (pins ...)).
// Quotes the reference or pin individually when needed; throws std::invalid_argument on
// empty parts, control characters, or embedded double quotes.
std::string format_ses_pin_ref(const SwapPad& pad);

// Format a Specctra (was_is (pins <from> <to>) ...) block for the given moves.
// Returns an empty string when there are no non-identity moves.
std::string format_ses_was_is(const std::vector<SwapMove>& moves);

// Parse a Specctra (was_is ...) block from either a full .ses session or a standalone
// (was_is ...) expression. Returns moves in canonical sorted order.
std::vector<SwapMove> parse_ses_was_is(std::string_view ses_text);

// Build a reversible KiCad 10.0.9 swap change record from a verified SwapRecord.
// Self-checks that applying `forward` and then `inverse` restores the board netlist
// (and exact bytes on KiCad .kicad_pcb inputs). If `updated_pcb_text_out` is non-null
// and the record is accepted, stores the updated .kicad_pcb text there.
SwapChangeRecord build_swap_change_record(const KiCadPcb& pcb, const SwapRecord& verified_record,
                                          std::string* updated_pcb_text_out = nullptr,
                                          bool allow_routed_pads = true);

// Losslessly apply one direction (`forward` or `inverse`) of a SwapChangeRecord to `.kicad_pcb` text.
// Preflights every target pad and expected old net before modifying a single byte.
std::string apply_swap_direction_to_pcb_text(std::string_view pcb_text, const SwapChangeDirection& direction,
                                             bool allow_routed_pads = true);

// Serialize a SwapChangeRecord to deterministic, locale-independent JSON (schema_version = 1).
// Top-level `final_assignments` is also emitted so parse_eco_swap_json() / --eco-in reads it directly.
std::string format_swap_change_record_json(const SwapChangeRecord& record);

// Parse a serialized SwapChangeRecord JSON document strictly (rejecting unknown keys).
SwapChangeRecord parse_swap_change_record_json(std::string_view json_text);

// Parse moves for `--swap-was-is`: accepts either an accepted SwapChangeRecord JSON or a
// plain swap permutation JSON (`schema_version: 1, moves: [...]`). Refuses a rejected
// SwapChangeRecord with std::invalid_argument.
std::vector<SwapMove> parse_swap_was_is_json(std::string_view json_text);

// ---------------------------------------------------------------------------
// Post-apply schematic netlist vs board comparison
// ---------------------------------------------------------------------------

struct SchematicNetlistPin {
    std::string ref;
    std::string pin;
    std::string net;
    std::string pinfunction;
    std::string pintype;
};

struct SchematicNetlist {
    std::string version;
    std::string source;
    std::string tool;
    std::map<SwapPad, SchematicNetlistPin> pins;
};

enum class SchematicBoardDiffKind {
    NetMismatch,
    OnlyInSchematic,
    OnlyInBoard,
    BoardPadAmbiguous,
};

const char* schematic_board_diff_label(SchematicBoardDiffKind kind);

struct SchematicBoardDiff {
    SchematicBoardDiffKind kind = SchematicBoardDiffKind::NetMismatch;
    std::string ref;
    std::string pin;
    std::string schematic_net;
    std::string board_net;
    std::string message;
};

struct SchematicBoardComparison {
    bool matched = false;
    std::size_t schematic_pins = 0;
    std::size_t board_pins = 0;
    std::size_t matched_pins = 0;
    std::vector<SchematicBoardDiff> differences;
};

// Parse a KiCad S-expression netlist exported by `kicad-cli sch export netlist --format kicadsexpr`.
SchematicNetlist parse_kicad_schematic_netlist(std::string_view netlist_text);

// Compare every (ref, pin) net assignment between a KiCad schematic netlist and a KiCadPcb.
// Treats empty net "" and KiCad "unconnected-(...)" nets as equivalent unconnected states, and
// ignores mechanical/shield pads that exist only on the board with no net.
SchematicBoardComparison compare_schematic_netlist_with_board(const SchematicNetlist& schematic,
                                                              const KiCadPcb& pcb);

// Serialize a SchematicBoardComparison to deterministic, locale-independent JSON (schema_version = 1).
std::string format_schematic_board_comparison_json(const SchematicBoardComparison& cmp);

}  // namespace kr
