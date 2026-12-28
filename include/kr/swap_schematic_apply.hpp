// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "kr/swap_change_record.hpp"

namespace kr {

struct SwapGate {
    std::string sheet_path;  // KiCad instance path, /root-uuid[/sheet-uuid...]
    std::string reference;
    int unit = 0;
    bool operator==(const SwapGate&) const = default;
};

// Item 260 v1 has only board digests. Keep its JSON intact and approve the
// exact contract bytes, all sheet files and the unit of each moving pad with it.
struct SwapSchematicApproval {
    std::string change_json;
    std::string contract_sha256;
    std::map<std::string, std::string> sheet_sha256;  // project-relative filenames
    std::map<SwapPad, SwapGate> gates;
};

// The caller runs KiCad 10.0.9 and item 310 on the staged project. Return
// the actual KiCad S-expression netlist. An omitted check fails closed.
struct SwapSchematicChecks {
    std::string exported_netlist;
    bool erc_clean = false;
    bool drc_clean = false;
    bool schematic_parity_clean = false;
    bool copper_netlist_clean = false;
};
using SwapSchematicVerifier = std::function<SwapSchematicChecks(const std::filesystem::path& staged_board)>;

// Publish a new project directory with one rename. Source files are read only.
// The destination and its .staging sibling must be absent. The caller owns
// these names exclusively during the operation. Throws on refusal or I/O error.
// Return the inverse approval, for use with the published board as input.
[[nodiscard]] SwapSchematicApproval apply_swap_to_schematic(
    const std::filesystem::path& source_board, const std::filesystem::path& destination,
    std::string_view contract_json, const SwapSchematicApproval& approval,
    const SwapSchematicVerifier& verify);

}  // namespace kr
