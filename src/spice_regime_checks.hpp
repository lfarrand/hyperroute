// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "sparse_lu_accelerate.hpp"

namespace kr::regime {

void verify_job(std::string_view name, std::string_view mode, const detail::SparseJob& job);
double sweep_peak(const SpiceResult& a, const SpiceResult& b);
TransientComparison compare_records(const TransientRecord& a, const TransientRecord& b,
                                    const std::vector<TransientWindow>& windows = {});

}  // namespace kr::regime
