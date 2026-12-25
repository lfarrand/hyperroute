// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <string_view>
#include <utility>

namespace kr {

struct KiCadFootprint;
struct KiCadPad;

// Shared by region inference, pin assignment and the proximity audit (item 376).
inline constexpr int kMinDecouplingIcPins = 4;

bool is_decoupling_copper_pad(const KiCadPad& pad);
// One representative pad per terminal, or two nulls unless exactly two numbers carry copper.
std::pair<const KiCadPad*, const KiCadPad*> decoupling_terminals(const KiCadFootprint& fp);
bool is_active_ic_reference(std::string_view ref);  // U1, IC1
bool is_decoupling_ic(std::string_view ref, int copper_pads, int min_pins = kMinDecouplingIcPins);
bool is_capacitor_reference(std::string_view ref);  // C1
// A reference can need a capacitor even though it is an analog signal in region inference.
bool is_canonical_ground_net(std::string_view net_name);
bool is_canonical_supply_net(std::string_view net_name);

}  // namespace kr
