// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/nvidia_cuda_squeeze.hpp"
#include <memory>
#include <string_view>

namespace kr::gpu::cq {
struct IntelCaps {
    Status status = Status::HardwareAbsent;
    Status matrix = Status::CapabilityUnsupported, ray = Status::CapabilityUnsupported;
    std::string device;
    bool integrated = false, coherent_local = false, fp64 = false, ballot16 = false;
    unsigned default_width = 0;
};

class Intel {
    struct Impl;
    std::unique_ptr<Impl> impl_;

public:
    explicit Intel(unsigned capacity_words = 1u << 18, bool request16 = true);
    ~Intel();
    const IntelCaps& caps() const;
    // Class A. Populate the mapped prices in place. One bit per congested cell,
    // packed into 16-cell masks in index order. Views expire on the next operation.
    std::span<unsigned> prices(unsigned count);
    std::span<const unsigned> congested(unsigned limit);
    unsigned observed_width() const;
    Solution refine(const System&, unsigned corrections = 8);
    Clearance ray_filter(std::span<const Box>, std::int64_t distance, Traverse = {}) const;
    Clearance matrix_filter(std::span<const Box>, std::int64_t distance, Traverse = {}) const;
};

Status probe_npu();

struct Embedding {
    Status status;
    bool used_npu;
    std::vector<std::int32_t> values;
};

// An application-owned OpenVINO session. Bind only "NPU", return the runtime's
// execution device together with the INT8 affine projection (row-major weights).
using Project = std::function<std::string(std::string_view, std::span<const std::int8_t>,
                                          std::span<const std::int8_t>, std::span<std::int32_t>)>;
Embedding project(std::span<const std::int8_t> input, std::span<const std::int8_t> weights, bool require_npu,
                  const Project& provider = {});
} // namespace kr::gpu::cq
