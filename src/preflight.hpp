// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"

namespace kr::detail {

struct InputFault {
    std::string code, object, message;
};

// Return faults in input order within each check. Do not start a routing session.
std::vector<InputFault> preflight(const KiCadPcb& pcb, const std::string& path);

}  // namespace kr::detail
