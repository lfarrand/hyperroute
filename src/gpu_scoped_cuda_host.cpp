// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_scoped_intel_cuda.hpp"

#include <stdexcept>

namespace kr::scoped_gpu::detail {
namespace {
bool refuse(Report& report, const std::string& reason) {
    report.used = Backend::cpu;
    report.refusal = "cpu_fallback:" + reason;
    return false;
}
} // namespace

bool dispatch(Job& job, const Options& opt, Report& report) {
    if (opt.backend == Backend::cpu) return false;
    if (job.n < (job.phase == mis ? kGpuMisMinBatchGate : kGpu2MinDispatchCandidates))
        return refuse(report, "below_batch_gate");
    if (job.bytes() > opt.memory_limit) return refuse(report, "memory_limit");
    std::string reason;
    try {
        if (opt.backend == Backend::intel_vulkan) {
            reason = run_intel(job, opt, report);
        } else {
#ifdef KR_SCOPED_CUDA
            reason = run_cuda(job, opt, report);
#else
            reason = "cuda_not_built";
#endif
        }
    } catch (const std::exception& e) {
        reason = std::string("dispatch_failed:") + e.what();
    }
    if (!reason.empty()) return refuse(report, reason);
    report.width = static_cast<unsigned>(job.data[8]);
    if (report.width != (opt.backend == Backend::cuda ? 32u : 16u)) return refuse(report, "unexpected_width");
    report.used = opt.backend;
    return true;
}

bool certify(Report& report, const std::vector<Word>& reference, const std::vector<Word>& advice) {
    report.checked = reference.size();
    const auto common = std::min(reference.size(), advice.size());
    report.mismatches = std::max(reference.size(), advice.size()) - common;
    for (std::size_t i = 0; i < common; ++i)
        report.mismatches += reference[i] != advice[i];
    return report.mismatches == 0 || refuse(report, "score_mismatch");
}

bool certify_selection(Report& report, const MisConflictGraph& graph, const std::vector<int>& reference,
                       const std::vector<int>& advice) {
    return (advice == reference && verify_mis_maximal(graph, advice)) || refuse(report, "selection_mismatch");
}
} // namespace kr::scoped_gpu::detail
