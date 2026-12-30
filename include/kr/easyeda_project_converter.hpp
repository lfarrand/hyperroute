// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/external_schematic_import.hpp"

#include <filesystem>
#include <vector>

namespace kr {

struct EasyEdaConversionReport {
    std::string format;
    PinNetGraph source_pins, emitted_pins, pcb_pads;
    bool isomorphic = false;
    std::vector<std::pair<std::string, std::string>> preserved; // kind, identity
    std::vector<std::string> losses, mismatches, cleanup;
    std::string json() const;
};

struct EasyEdaProject {
    std::map<std::string, std::string> files; // relative paths, including conversion_report.json
    EasyEdaConversionReport report;
};

// One .epro or a collection of Standard JSON documents. All archive members
// stay in memory. Unsupported connectivity and ambiguous references throw.
EasyEdaProject convert_easyeda_project(const std::map<std::string, std::string>& inputs,
                                       const std::string& name);

// Also accepts a directory of Standard JSON files. Requires a fresh output
// directory. No external programs are run by either entry point.
EasyEdaConversionReport convert_easyeda_project_files(const std::vector<std::filesystem::path>& inputs,
                                                      const std::filesystem::path& output,
                                                      const std::string& name);

} // namespace kr
