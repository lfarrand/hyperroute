// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kr {

using ExternalPin = std::pair<std::string, std::string>; // reference, physical pin number
// Empty values are individually isolated pins. All other values identify equivalence classes.
using PinNetGraph = std::map<ExternalPin, std::string>;

class PinNetIsomorphismChecker {
public:
    static bool equivalent(const PinNetGraph& source, const PinNetGraph& target);
    // Read a flat sheet using the schematic netlist extractor, including isolated pins.
    static PinNetGraph extract(std::string_view schematic);
};

struct ExternalSchematicImport {
    std::string format;
    std::string source_bytes; // exact attachment, including unknown metadata and binary framing
    PinNetGraph source_pins;
    PinNetGraph emitted_pins;
    std::string schematic;
    std::string symbol_library;
    std::string fidelity_json;
};

class ExternalSchematicImporter {
public:
    // Content detection. The optional file name selects library mode for .schlib/.esym.
    // No files are opened. Malformed or ambiguous electrical records throw invalid_argument
    // before any result is returned. Library-only documents have no placed pins.
    static ExternalSchematicImport import_memory(std::string_view bytes,
                                                  std::string_view file_name = {});
};

} // namespace kr
