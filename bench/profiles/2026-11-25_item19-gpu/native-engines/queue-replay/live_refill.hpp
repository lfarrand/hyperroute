// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <vector>

namespace kr::detail {
// Called after the source's mask bit was removed. On fallback, the heap still owns
// every source key and can run its original scalar redistribution immediately.
bool metal_refill(std::vector<uint64_t> (&buckets)[65], unsigned source, uint64_t& pivot,
                  uint64_t& non_empty);
}  // namespace kr::detail
