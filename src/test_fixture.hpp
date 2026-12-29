// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include "kr/test_access_audit.hpp"
#include "strict_json.hpp"

namespace kr::detail {

bool fitted_for_test(const KiCadPcb& pcb, const KiCadFootprint& fp);
TestFixtureProfile read_fixture_profile(const JsonValue& value);

}  // namespace kr::detail
