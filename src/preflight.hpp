// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/rule_coverage.hpp"

namespace kr::detail {

struct InputFault {
    std::string code, object, message;
};

// KiCad editor lock file path beside a .kicad_pcb file: `~<name>.kicad_pcb.lck`.
std::filesystem::path kicad_editor_lock_path(const std::filesystem::path& pcb_path);

// True if the KiCad editor lock file exists beside `pcb_path`.
bool kicad_editor_lock_exists(const std::filesystem::path& pcb_path);

// Return faults in input order within each check. Do not start a routing session.
std::vector<InputFault> preflight(const KiCadPcb& pcb, const std::string& path,
                                  RuleCoverageReport* out_rule_coverage = nullptr);

}  // namespace kr::detail
