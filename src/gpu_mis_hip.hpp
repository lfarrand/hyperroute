// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Step GPU1 (plan item 83, Phase 2): internal bridge to the optional HIP
// fixed-point scoring and bulk conflict-graph MIS kernel backend.
// Compiled only when KR_ENABLE_GPU_MIS_HIP=ON; CPU-only default builds do not
// include ROCm or HIP headers.

#include <cstdint>
#include <string>
#include <vector>

#include "kr/gpu_mis.hpp"

namespace kr::detail {

// Enumerate all visible HIP devices without assuming ordinal 0.
std::vector<GpuAdapterInfo> gpu_mis_hip_probe_adapters();

// Dispatch fixed-point candidate scoring and parallel local-maxima MIS rounds
// on the explicitly selected HIP device ordinal, bounded by WDDM TDR chunks
// (<= 2 s per dispatch). Returns true when advisory output is populated.
bool gpu_mis_hip_score_and_propose(int device_ordinal,
                                   const MisConflictGraph& graph,
                                   const std::vector<CandidateMetrics>& metrics,
                                   const FixedPointWeights& weights,
                                   const std::vector<DispatchChunk>& chunks,
                                   int tdr_limit_ms,
                                   GpuAdvisory& advisory_out,
                                   int& hip_chunks_dispatched,
                                   std::string& error_out);

}  // namespace kr::detail
