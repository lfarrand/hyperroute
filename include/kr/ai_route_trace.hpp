// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <sstream>
#include <string>
#include <string_view>

namespace kr {
struct WaveRecord;

namespace grid_router {
class GridRouter;

// Item 626. One observer per profiled conflict replay. Only the routing thread writes it.
class AiRouteTrace {
public:
    AiRouteTrace();
    std::string json(std::string_view session) const;

private:
    friend class GridRouter;
    friend class ConflictReplay;
    void searches(const WaveRecord& record);

    std::string board_, options_, fingerprint_;
    std::ostringstream decisions_, detail_;
    int pass_ = 0, wave_ = 0, wide_ = 0;
};
}  // namespace grid_router
}  // namespace kr
