// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// One allocator for the grid's large arrays, with an option for large pages (plan item 34).
//
// A PagePool is owned by one router. Off (the default), every block comes from operator new,
// exactly as std::vector's own allocator would take it. On, a block of at least one large page
// is asked for in large pages, and falls back to operator new when the system refuses:
//
// - Windows: VirtualAlloc with MEM_LARGE_PAGES, the size rounded up to GetLargePageMinimum,
//   after enabling SeLockMemoryPrivilege in the process token. The call gives large pages for
//   the whole block or fails, so what was obtained is known when it returns.
// - Linux: an anonymous mapping aligned to the huge page size, with madvise(MADV_HUGEPAGE).
//   That is advice only: what the kernel backed with huge pages is read afterwards from
//   /proc/self/smaps (AnonHugePages), in stats().
// - Elsewhere: operator new, and the statistics say none was obtained.
//
// Thread-safe: worker threads allocate their own search state on first use.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <vector>

namespace kr::detail {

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

// Optional accounting owned by one replica's crew slot, through retirement and teardown.
struct PageUsage {
    struct Bytes { std::size_t live = 0, peak = 0; };
    Bytes total;
    std::map<std::string, Bytes, std::less<>> arrays;
};

// Windows private commit high-water mark for the current process, at the time of the query.
std::optional<std::size_t> process_peak_private_bytes();

// Maximum resident bytes of this process since it started. A failed query has no value.
std::optional<std::uint64_t> process_peak_working_set_bytes() noexcept;

// For tests: process_peak_working_set_bytes() fails on this thread while the object exists.
class ScopedPeakQueryFailure {
public:
    ScopedPeakQueryFailure() noexcept;
    ~ScopedPeakQueryFailure();
    ScopedPeakQueryFailure(const ScopedPeakQueryFailure&) = delete;
    ScopedPeakQueryFailure& operator=(const ScopedPeakQueryFailure&) = delete;

private:
    bool prev_;
};

// Best-effort snapshot of system physical memory, commit counters and process private bytes.
SystemMemorySnapshot sample_system_memory();

// Thread-local diagnostic snapshot populated by PagePool::stats() when requested == true,
// letting the CLI report expose refusal/event diagnostics without altering RouteResult layout.
void clear_last_page_stats();
const std::optional<PageStats>& last_page_stats();

class PagePool {
public:
    // Default synthetic error recorded by refuse_for_test(true): ERROR_NO_SYSTEM_RESOURCES (1450).
    static constexpr std::uint32_t kTestRefusalError = 1450;

    PagePool() = default;
    PagePool(const PagePool&) = delete;
    PagePool& operator=(const PagePool&) = delete;
    ~PagePool();

    // Before any allocation. `on` asks for large pages; the pool then finds the page size and,
    // on Windows, enables the privilege.
    void configure(bool on);
    bool on() const { return on_; }
    // Tests: every request of a large page's size or more is refused as the system would refuse
    // it, on every system (2 MiB stands for the page size where there is none). Set before any
    // allocation.
    void refuse_for_test(bool refuse, std::uint32_t error_code = kTestRefusalError) {
        refuse_ = refuse;
        refuse_error_ = error_code;
    }

    void* allocate(const char* name, std::size_t bytes);
    void deallocate(void* p, std::size_t bytes) noexcept;

    PageStats stats() const;
    void track(PageUsage& usage) { usage_ = &usage; }  // before allocations; owner outlives this pool

    // The large page size of this system, 0 when it has none (or the platform is not handled).
    static std::size_t system_page_bytes();

private:
    struct Block {
        const char* name;
        std::size_t bytes;      // asked for
        std::size_t mapped;     // 0 = from operator new; otherwise the size of the mapping
    };
    void* map_large(std::size_t mapped, std::uint32_t& os_error);
    static void unmap_large(void* p, std::size_t mapped) noexcept;

    PageUsage* usage_ = nullptr;
    bool on_ = false;
    bool refuse_ = false;
    std::uint32_t refuse_error_ = kTestRefusalError;
    bool usable_ = false;       // on, and a request can succeed
    std::size_t page_ = 0;
    std::string status_ = "off";
    std::optional<PageSetupError> setup_error_;
    std::atomic<std::uint64_t> next_seq_{0};
    std::atomic<std::uint64_t> next_completion_{0};
    std::atomic<std::uint32_t> in_flight_{0};
    mutable std::mutex mu_;
    std::map<void*, Block> blocks_;                 // only while on_
    std::map<std::string, std::size_t> refused_;    // by array name
    std::size_t live_large_bytes_ = 0;                // live bytes in large-mapped blocks
    std::optional<std::size_t> first_refusal_idx_;    // index in events_ of first refusal by completion order
    std::vector<PageAllocEvent> events_;              // every large-page attempt
};

// Tests only: forces PagePool::configure(true) on the current thread to refuse every large-page
// request with `error_code`, so CLI/router refusal reporting is testable on every platform.
struct ScopedForceLargePageRefusal {
    explicit ScopedForceLargePageRefusal(std::uint32_t error_code = PagePool::kTestRefusalError);
    ~ScopedForceLargePageRefusal();
    ScopedForceLargePageRefusal(const ScopedForceLargePageRefusal&) = delete;
    ScopedForceLargePageRefusal& operator=(const ScopedForceLargePageRefusal&) = delete;

private:
    bool prev_enabled_ = false;
    std::uint32_t prev_error_ = 0;
};

// std::vector's allocator over a PagePool. A default one (no pool) is std::allocator.
template <class T>
struct PageAllocator {
    using value_type = T;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_copy_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;

    PagePool* pool = nullptr;
    const char* name = "";

    PageAllocator() = default;
    PageAllocator(PagePool* p, const char* n) : pool(p), name(n) {}
    template <class U>
    PageAllocator(const PageAllocator<U>& o) : pool(o.pool), name(o.name) {}

    // Blocks under kUntracked bytes are not the arrays: a standard library may take a few
    // bytes of bookkeeping per container through the container's allocator (Microsoft's does
    // in debug builds). They go straight to operator new and are not in the pool's account.
    static constexpr std::size_t kUntracked = 64;
    bool pooled(std::size_t bytes) const { return pool && pool->on() && bytes >= kUntracked; }

    T* allocate(std::size_t n) {
        if (n > static_cast<std::size_t>(-1) / sizeof(T)) throw std::bad_array_new_length();
        if (!pooled(n * sizeof(T))) return static_cast<T*>(::operator new(n * sizeof(T)));
        return static_cast<T*>(pool->allocate(name, n * sizeof(T)));
    }
    void deallocate(T* p, std::size_t n) noexcept {
        if (!pooled(n * sizeof(T))) ::operator delete(p);
        else pool->deallocate(p, n * sizeof(T));
    }
    template <class U>
    bool operator==(const PageAllocator<U>& o) const { return pool == o.pool; }
    template <class U>
    bool operator!=(const PageAllocator<U>& o) const { return pool != o.pool; }
};

template <class T>
using PageVec = std::vector<T, PageAllocator<T>>;

}  // namespace kr::detail
