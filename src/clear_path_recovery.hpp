// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 94. ImprovementGate checks each change after pull-tight.

#include <functional>

#include "kr/board.hpp"
#include "kr/router.hpp"

namespace kr::detail {

// GridRouter applies removals to its work board before recovery.
enum class RecoveryCopper { Original, AsWritten };

// Try direct routes and local gaps. Supply options with the safety margin.
// The return value gives the number of new connections.
int post_smooth_clear_path_recovery(const Board& board, RouteResult& result, const RouterOptions& opt,
                                    RecoveryCopper copper = RecoveryCopper::Original,
                                    const std::function<bool()>& stop = {});

// Reroute local GND copper on the bottom layer. Keep all GND connections.
// Supply options with the safety margin. The return value gives the number of new connections.
int gnd_conegotiate_bcu(const Board& board, RouteResult& result, const RouterOptions& opt,
                        RecoveryCopper copper = RecoveryCopper::Original,
                        const std::function<bool()>& stop = {});

}  // namespace kr::detail
