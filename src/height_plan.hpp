// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/part_heights.hpp"
#include "strict_json.hpp"

namespace kr::detail {

// Share the height plan reader with audits that embed a plan in their input.
HeightPlan read_height_plan(const JsonValue& root);

}  // namespace kr::detail
