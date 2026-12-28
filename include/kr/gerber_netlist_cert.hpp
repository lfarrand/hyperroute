// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <map>
#include <string>

namespace kr {

struct GerberNetlistCertificate {
    enum class Verdict { Certified, Failed, Inconclusive };
    Verdict verdict;
    std::string json;
};

// The manifest gives the schematic pin positions and the order of the layers.
// The map contains the original plot and drill files. Never round their dimensions.
GerberNetlistCertificate certify_gerber_netlist(const std::string& manifest,
                                                const std::map<std::string, std::string>& files);
GerberNetlistCertificate certify_gerber_netlist_file(const std::filesystem::path& manifest);

}  // namespace kr
