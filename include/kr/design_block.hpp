// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string_view>

namespace kr {
struct ExtractedSchematicNetlist;
struct NativeBoardModel;

// Check one leaf by its PCB path (without the root UUID). Require a bijection
// of its logical and physical nets, and routed continuity on every used net.
void check_design_block(const ExtractedSchematicNetlist& schematic, const NativeBoardModel& model,
                        std::string_view sheet_path);
}  // namespace kr
