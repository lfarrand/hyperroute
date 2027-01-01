// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/schematic_writer.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace kr {

// Check a single sheet and its PCB with KiCad 10.0.9 in a private directory.
// Reject all violations, open connections and schematic differences.
void check_private_board(const std::string& pcb, const std::string& sheet, const std::string& kicad_cli);

enum class SyncCommand { SchematicToPcb, PcbToSchematic };

// A row joins the two input views. For a new footprint the PCB identity is
// the proposed destination. Empty pin and pad identify a footprint-only edit.
struct SyncViewLink {
    std::string sheet_file, symbol_path, symbol_uuid, symbol_reference, pin, schematic_net;
    std::string pcb_reference, pad, pcb_net;
};

struct SyncChecks {
    std::filesystem::path netlist_check;  // tools/netlist_check.py, item 310
    std::string python = "python3";
    std::string kicad_cli = "kicad-cli";
    // An embedded host can supply its own synchronous process runner. Throw
    // on execution failure. The workflow always validates the reports.
    std::function<void(const std::string&, const std::vector<std::string>&,
                       const std::filesystem::path&)> run;
};

// One reviewed operation, including all child sheets. The sibling PCB,
// project settings and custom rules use the root schematic's base name.
// Failures throw. A failed apply or undo does not advance the history.
class SyncSchPcbWorkflow {
public:
    SyncSchPcbWorkflow(SyncCommand command, const std::filesystem::path& root_sheet,
                       const BoardSyncOptions& options = {});

    const BoardSyncReport& preview() const { return report_; }
    const std::vector<SyncViewLink>& links() const { return links_; }
    bool can_undo() const { return applied_; }

    // A storage observer can throw after a replacement to abort the transaction.
    using AfterReplace = std::function<void(const std::filesystem::path&)>;
    void apply(const SyncChecks& checks, const AfterReplace& after_replace = {});
    void undo(const AfterReplace& after_replace = {});

private:
    using Files = std::map<std::string, std::string>;
    void check_sources(const Files& expected) const;
    void replace(const Files& from, const Files& to, const AfterReplace& after_replace);

    std::filesystem::path dir_;
    std::string root_, pcb_;
    Files before_, after_;
    BoardSyncReport report_;
    std::vector<SyncViewLink> links_;
    bool applied_ = false;
};

}  // namespace kr
