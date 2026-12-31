// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/emc_audit.hpp"

namespace kr::detail {
struct JsonValue;

ShellEsdOptions parse_shell_esd(const JsonValue& value);
void audit_shell_esd(const KiCadPcb& pcb, const ShellEsdOptions& options,
                     const std::vector<EmcIoConnectorSpec>& connectors, EmcAuditReport& report);
const char* shell_bond_name(ShellBond bond);
}  // namespace kr::detail
