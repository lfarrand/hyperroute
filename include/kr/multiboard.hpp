// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string>
#include <string_view>

namespace kr {

// Check a resolved version 1 assembly in memory. The local manifest reader
// supplies fitted solids and [pad, signal] rows from each board. It checks
// the returned connections for indirect shorts and voltage limits.
std::string audit_multiboard(std::string_view resolved_json);

}  // namespace kr
