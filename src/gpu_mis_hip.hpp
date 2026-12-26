// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Item 83. Only the HIP build uses this interface.

#include <cstdint>
#include <string>
#include <vector>

#include "kr/gpu_mis.hpp"

namespace kr::detail {

// Get the properties of each visible HIP device.
std::vector<GpuAdapterInfo> gpu_mis_hip_probe_adapters();

// Use the specified device for each chunk. Return the error if a dispatch fails.
bool gpu_mis_hip_score_and_propose(int device_ordinal,
                                   const MisConflictGraph& graph,
                                   const std::vector<CandidateMetrics>& metrics,
                                   const FixedPointWeights& weights,
                                   const std::vector<DispatchChunk>& chunks,
                                   int tdr_limit_ms,
                                   GpuAdvisory& advisory_out,
                                   int& hip_chunks_dispatched,
                                   bool& tdr_guard_satisfied,
                                   std::string& error_out);

}  // namespace kr::detail
