// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Best-effort snapshot of system physical memory, commit counters and process private bytes
// taken immediately after a large-page attempt. `valid` is false where the OS is not sampled.
struct SystemMemorySnapshot {
    bool valid = false;
    std::uint64_t total_phys_bytes = 0;          // Windows: GlobalMemoryStatusEx ullTotalPhys; Linux: MemTotal
    std::uint64_t avail_phys_bytes = 0;          // Windows: GlobalMemoryStatusEx ullAvailPhys; Linux: MemAvailable
    std::uint64_t avail_pagefile_bytes = 0;      // Windows: GlobalMemoryStatusEx ullAvailPageFile; Linux: SwapFree
    std::uint64_t commit_total_bytes = 0;        // Windows: K32GetPerformanceInfo CommitTotal*PageSize; Linux: Committed_AS
    std::uint64_t commit_limit_bytes = 0;        // Windows: K32GetPerformanceInfo CommitLimit*PageSize; Linux: CommitLimit
    std::uint64_t physical_available_bytes = 0;  // Windows: K32GetPerformanceInfo PhysicalAvailable*PageSize; Linux: MemAvailable
    std::uint64_t process_private_bytes = 0;     // Windows: K32GetProcessMemoryInfo PrivateUsage; Linux: RssAnon + VmSwap
};

// Setup failure recorded at the specific OS call inside PagePool::configure().
struct PageSetupError {
    std::string call;
    std::uint32_t os_error = 0;
};

// One large-page allocation attempt (bytes >= page_bytes) recorded by PagePool.
struct PageAllocEvent {
    std::uint64_t seq = 0;                          // 1-based monotonic request order in this pool
    std::uint64_t completion_seq = 0;               // 1-based return order in this pool
    std::uint32_t in_flight = 0;                    // concurrent attempts active when this one began (including itself)
    std::string name;                               // array name (e.g. "nodes")
    std::size_t bytes = 0;                          // requested bytes
    std::size_t mapped_bytes = 0;                   // rounded up to page_bytes (0 on overflow)
    bool large_granted = false;                     // true if OS mapped large pages
    bool injected = false;                          // true if refused by refuse_for_test(true)
    std::uint32_t os_error = 0;                     // GetLastError() on Windows / errno on Linux on failure, 0 on success
    std::uint64_t duration_us = 0;                  // wall time inside the OS call, microseconds
    std::size_t cumulative_large_bytes_before = 0;  // live large-mapped bytes in this pool before this block
    std::size_t cumulative_large_bytes = 0;         // live large-mapped bytes in this pool after this block
    SystemMemorySnapshot memory;                    // system memory/commit snapshot right after the OS call
};

// What one named array holds (every block of that name summed: the per-thread arrays have one
// block per thread that routed).
struct PageArrayStat {
    std::string name;
    std::size_t blocks = 0;         // live blocks
    std::size_t bytes = 0;          // asked for, in live blocks
    std::size_t large_blocks = 0;   // blocks the system mapped for large pages (see large_bytes)
    std::size_t large_bytes = 0;    // bytes in large pages: exact on Windows, as the kernel
                                    // reports them on Linux (0 when it cannot be read)
    std::size_t refused = 0;        // large-page requests the system refused, over the run
};

struct PageStats {
    bool requested = false;         // the option
    std::size_t page_bytes = 0;     // the large page size here; 0 = none on this system
    // "off", "ok", or why no request can succeed here ("privilege not held", "unsupported",
    // "refused (test)"); Linux adds the kernel's setting ("thp never").
    std::string status = "off";
    std::vector<PageArrayStat> arrays;  // by name
    std::size_t bytes = 0, large_bytes = 0;  // sums over arrays
    std::optional<PageSetupError> setup_error;
    std::optional<PageAllocEvent> first_refusal;
    std::vector<PageAllocEvent> events;  // every large-page attempt, sorted by request seq
};

}  // namespace kr
