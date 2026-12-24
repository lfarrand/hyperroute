// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "page_alloc.hpp"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <sys/mman.h>
#endif
#if defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace kr::detail {

namespace {

thread_local std::optional<PageStats> g_last_page_stats;
thread_local bool g_force_refuse = false;
thread_local bool g_fail_peak_query = false;
thread_local std::uint32_t g_force_refuse_error = PagePool::kTestRefusalError;

// Rounds up to a multiple of `to`; 0 when that does not fit.
std::size_t round_up(std::size_t v, std::size_t to) {
    const std::size_t r = v % to;
    if (r == 0) return v;
    return v > static_cast<std::size_t>(-1) - (to - r) ? 0 : v + (to - r);
}

// The size a forced refusal counts from on a system with no large pages.
constexpr std::size_t kAssumedPage = std::size_t{2} << 20;

#if defined(_WIN32)
// Enable "Lock pages in memory" in this process's token. The account must hold the right (an
// administrator grants it in the local security policy); enabling it is the program's job.
bool enable_lock_memory(std::optional<PageSetupError>& setup_error) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        setup_error = PageSetupError{"OpenProcessToken", static_cast<std::uint32_t>(GetLastError())};
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &tp.Privileges[0].Luid) != 0;
    if (!ok) {
        setup_error = PageSetupError{"LookupPrivilegeValueW", static_cast<std::uint32_t>(GetLastError())};
    } else {
        // AdjustTokenPrivileges succeeds even when it assigned nothing: the last error says.
        const BOOL adjusted = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
        const DWORD err = GetLastError();
        ok = adjusted != 0 && err == ERROR_SUCCESS;
        if (!ok) setup_error = PageSetupError{"AdjustTokenPrivileges", static_cast<std::uint32_t>(err)};
    }
    CloseHandle(token);
    return ok;
}
#elif defined(__linux__)
// First line of a small file under /sys, "" when it cannot be read.
std::string read_line(const char* path) {
    std::string s;
    if (std::FILE* f = std::fopen(path, "r")) {
        char buf[256];
        if (std::fgets(buf, sizeof buf, f)) s = buf;
        std::fclose(f);
    }
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

struct Vma {
    std::uintptr_t lo = 0, hi = 0;
    std::size_t huge = 0;  // AnonHugePages, in bytes
};

// Every mapping of this process with the bytes of it that anonymous huge pages back.
std::vector<Vma> read_smaps() {
    std::vector<Vma> out;
    std::FILE* f = std::fopen("/proc/self/smaps", "r");
    if (!f) return out;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long lo = 0, hi = 0, kb = 0;
        // A mapping's header starts with its range in lower-case hex; field names start with
        // an upper-case letter, so "AnonHugePages:" can never parse as a range.
        if (line[0] >= 'A' && line[0] <= 'Z') {
            if (!out.empty() && std::sscanf(line, "AnonHugePages: %llu kB", &kb) == 1)
                out.back().huge = static_cast<std::size_t>(kb) * 1024;
        } else if (std::sscanf(line, "%llx-%llx ", &lo, &hi) == 2) {
            Vma v;
            v.lo = static_cast<std::uintptr_t>(lo);
            v.hi = static_cast<std::uintptr_t>(hi);
            out.push_back(v);
        }
    }
    std::fclose(f);
    return out;
}
#endif

}  // namespace

void clear_last_page_stats() { g_last_page_stats.reset(); }

const std::optional<PageStats>& last_page_stats() { return g_last_page_stats; }

ScopedForceLargePageRefusal::ScopedForceLargePageRefusal(std::uint32_t error_code)
    : prev_enabled_(g_force_refuse), prev_error_(g_force_refuse_error) {
    g_force_refuse = true;
    g_force_refuse_error = error_code;
}

ScopedForceLargePageRefusal::~ScopedForceLargePageRefusal() {
    g_force_refuse = prev_enabled_;
    g_force_refuse_error = prev_error_;
}

SystemMemorySnapshot sample_system_memory() {
    SystemMemorySnapshot snap;
#if defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        snap.valid = true;
        snap.total_phys_bytes = static_cast<std::uint64_t>(ms.ullTotalPhys);
        snap.avail_phys_bytes = static_cast<std::uint64_t>(ms.ullAvailPhys);
        snap.avail_pagefile_bytes = static_cast<std::uint64_t>(ms.ullAvailPageFile);
    }
    PERFORMANCE_INFORMATION pi{};
    pi.cb = sizeof(pi);
    if (K32GetPerformanceInfo(&pi, sizeof(pi))) {
        snap.valid = true;
        const auto page_sz = static_cast<std::uint64_t>(pi.PageSize);
        snap.commit_total_bytes = static_cast<std::uint64_t>(pi.CommitTotal) * page_sz;
        snap.commit_limit_bytes = static_cast<std::uint64_t>(pi.CommitLimit) * page_sz;
        snap.physical_available_bytes = static_cast<std::uint64_t>(pi.PhysicalAvailable) * page_sz;
    }
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        snap.valid = true;
        snap.process_private_bytes = static_cast<std::uint64_t>(pmc.PrivateUsage);
    }
#elif defined(__linux__)
    if (std::FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256];
        unsigned long long kb = 0;
        while (std::fgets(line, sizeof line, f)) {
            if (std::sscanf(line, "MemTotal: %llu kB", &kb) == 1) {
                snap.valid = true;
                snap.total_phys_bytes = static_cast<std::uint64_t>(kb) * 1024;
            } else if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) {
                snap.avail_phys_bytes = static_cast<std::uint64_t>(kb) * 1024;
                snap.physical_available_bytes = snap.avail_phys_bytes;
            } else if (std::sscanf(line, "SwapFree: %llu kB", &kb) == 1) {
                snap.avail_pagefile_bytes = static_cast<std::uint64_t>(kb) * 1024;
            } else if (std::sscanf(line, "Committed_AS: %llu kB", &kb) == 1) {
                snap.commit_total_bytes = static_cast<std::uint64_t>(kb) * 1024;
            } else if (std::sscanf(line, "CommitLimit: %llu kB", &kb) == 1) {
                snap.commit_limit_bytes = static_cast<std::uint64_t>(kb) * 1024;
            }
        }
        std::fclose(f);
    }
    if (std::FILE* f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        unsigned long long kb = 0;
        std::uint64_t anon = 0, swap = 0;
        while (std::fgets(line, sizeof line, f)) {
            if (std::sscanf(line, "RssAnon: %llu kB", &kb) == 1) anon = static_cast<std::uint64_t>(kb) * 1024;
            else if (std::sscanf(line, "VmSwap: %llu kB", &kb) == 1) swap = static_cast<std::uint64_t>(kb) * 1024;
        }
        snap.process_private_bytes = anon + swap;
        std::fclose(f);
    }
#endif
    return snap;
}

std::size_t PagePool::system_page_bytes() {
#if defined(_WIN32)
    return static_cast<std::size_t>(GetLargePageMinimum());
#elif defined(__linux__)
    const std::string s = read_line("/sys/kernel/mm/transparent_hugepage/hpage_pmd_size");
    if (s.empty()) return 0;
    const unsigned long long v = std::strtoull(s.c_str(), nullptr, 10);
    // A power of two no smaller than an ordinary page, or the file is not what it should be.
    if (v < 4096 || (v & (v - 1)) != 0) return 0;
    return static_cast<std::size_t>(v);
#else
    return 0;
#endif
}

PagePool::~PagePool() {
    // Every vector over the pool is gone before it (the router declares the pool first).
    assert(blocks_.empty());
}

void PagePool::configure(bool on) {
    std::lock_guard<std::mutex> lock(mu_);
    assert(blocks_.empty());
    on_ = on;
    usable_ = false;
    page_ = 0;
    status_ = "off";
    setup_error_.reset();
    next_seq_.store(0, std::memory_order_relaxed);
    next_completion_.store(0, std::memory_order_relaxed);
    in_flight_.store(0, std::memory_order_relaxed);
    refused_.clear();
    live_large_bytes_ = 0;
    first_refusal_idx_.reset();
    events_.clear();
    if (!on) return;
    if (g_force_refuse) {
        refuse_ = true;
        refuse_error_ = g_force_refuse_error;
    }
    page_ = system_page_bytes();
    if (page_ == 0) {
        status_ = "unsupported";
#if defined(_WIN32)
        setup_error_ = PageSetupError{"GetLargePageMinimum", 0};
#elif defined(__linux__)
        setup_error_ = PageSetupError{"hpage_pmd_size", 0};
#endif
        return;
    }
#if defined(_WIN32)
    if (!enable_lock_memory(setup_error_)) {
        status_ = "privilege not held";
        return;
    }
    usable_ = true;
    status_ = "ok";
#elif defined(__linux__)
    const std::string mode = read_line("/sys/kernel/mm/transparent_hugepage/enabled");
    if (mode.find("[never]") != std::string::npos) {
        status_ = "thp never";
        setup_error_ = PageSetupError{"thp_enabled", 0};
        return;
    }
    usable_ = true;
    status_ = "ok";
#else
    status_ = "unsupported";
#endif
}

void* PagePool::map_large(std::size_t mapped, std::uint32_t& os_error) {
    os_error = 0;
#if defined(_WIN32)
    void* p = VirtualAlloc(nullptr, mapped, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    if (!p) os_error = static_cast<std::uint32_t>(GetLastError());
    return p;
#elif defined(__linux__)
    // One huge page more than needed, then both ends cut off so the block starts on a huge
    // page boundary. The cut ends are never both empty, so a hole is always left above the
    // block: two blocks of the pool never join into one mapping, and smaps gives each its own
    // figure.
    const std::size_t raw = mapped + page_;
    if (raw < mapped) {
        os_error = static_cast<std::uint32_t>(ENOMEM);
        return nullptr;
    }
    void* a = mmap(nullptr, raw, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (a == MAP_FAILED) {
        os_error = static_cast<std::uint32_t>(errno);
        return nullptr;
    }
    const auto lo = reinterpret_cast<std::uintptr_t>(a);
    const std::uintptr_t start = (lo + page_ - 1) / page_ * page_;
    if (start > lo) munmap(a, start - lo);
    const std::uintptr_t end = start + mapped;
    if (lo + raw > end) munmap(reinterpret_cast<void*>(end), lo + raw - end);
    void* p = reinterpret_cast<void*>(start);
    if (madvise(p, mapped, MADV_HUGEPAGE) != 0) {
        os_error = static_cast<std::uint32_t>(errno);
        munmap(p, mapped);
        return nullptr;
    }
    return p;
#else
    (void)mapped;
    return nullptr;
#endif
}

void PagePool::unmap_large(void* p, std::size_t mapped) noexcept {
#if defined(_WIN32)
    (void)mapped;
    VirtualFree(p, 0, MEM_RELEASE);
#elif defined(__linux__)
    munmap(p, mapped);
#else
    (void)p;
    (void)mapped;
#endif
}

void* PagePool::allocate(const char* name, std::size_t bytes) {
    void* p = nullptr;
    std::size_t mapped = 0;
    bool refused = false;
    bool attempted = false;
    PageAllocEvent ev;
    // Smaller than one large page: nothing to gain, and on Windows it would cost a whole page.
    // A forced refusal (tests) takes the same path on every system, whatever it supports.
    const std::size_t page = page_ ? page_ : kAssumedPage;
    if ((usable_ || refuse_) && bytes >= page) {
        attempted = true;
        const std::size_t want = round_up(bytes, page);
        ev.name = name ? name : "";
        ev.bytes = bytes;
        ev.mapped_bytes = want;
        ev.seq = next_seq_.fetch_add(1, std::memory_order_relaxed) + 1;
        ev.in_flight = in_flight_.fetch_add(1, std::memory_order_relaxed) + 1;
        const auto t0 = std::chrono::steady_clock::now();
        std::uint32_t os_error = 0;
        if (refuse_) {
            ev.injected = true;
            os_error = refuse_error_;
        } else if (want >= bytes) {
            p = map_large(want, os_error);
        }
        const auto t1 = std::chrono::steady_clock::now();
        in_flight_.fetch_sub(1, std::memory_order_relaxed);
        ev.completion_seq = next_completion_.fetch_add(1, std::memory_order_relaxed) + 1;
        const auto dt_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
        ev.duration_us = dt_us > 0 ? static_cast<std::uint64_t>(dt_us) : 0u;
        ev.large_granted = p != nullptr;
        ev.os_error = p ? 0u : os_error;
        ev.memory = sample_system_memory();
        if (p) mapped = want;
        else refused = true;
    }
    if (!p) p = ::operator new(bytes);
    try {
        std::lock_guard<std::mutex> lock(mu_);
        // Reserve all auxiliary slots before mutating blocks_ so the catch path cannot leave
        // a dangling Block entry on out-of-memory.
        std::size_t* ref_slot = refused ? &refused_[name] : nullptr;
        auto* array = usage_ ? &usage_->arrays[name] : nullptr;
        if (attempted) events_.reserve(events_.size() + 1);
        blocks_.emplace(p, Block{name, bytes, mapped});
        if (ref_slot) ++(*ref_slot);
        if (attempted) {
            ev.cumulative_large_bytes_before = live_large_bytes_;
            if (mapped) live_large_bytes_ += bytes;
            ev.cumulative_large_bytes = live_large_bytes_;
            const std::size_t idx = events_.size();
            const bool is_refusal = !ev.large_granted;
            const std::uint64_t comp = ev.completion_seq;
            events_.push_back(std::move(ev));
            if (is_refusal &&
                (!first_refusal_idx_ || comp < events_[*first_refusal_idx_].completion_seq))
                first_refusal_idx_ = idx;
        }
        if (array) {
            array->live += bytes;
            array->peak = std::max(array->peak, array->live);
            usage_->total.live += bytes;
            usage_->total.peak = std::max(usage_->total.peak, usage_->total.live);
        }
    } catch (...) {
        if (mapped) unmap_large(p, mapped);
        else ::operator delete(p);
        throw;
    }
    return p;
}

void PagePool::deallocate(void* p, std::size_t /*bytes*/) noexcept {
    std::size_t mapped = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = blocks_.find(p);
        assert(it != blocks_.end());
        if (it == blocks_.end()) return;
        if (usage_) {
            usage_->arrays.find(it->second.name)->second.live -= it->second.bytes;
            usage_->total.live -= it->second.bytes;
        }
        mapped = it->second.mapped;
        if (mapped) live_large_bytes_ -= it->second.bytes;
        blocks_.erase(it);
    }
    if (mapped) unmap_large(p, mapped);
    else ::operator delete(p);
}

std::optional<std::size_t> process_peak_private_bytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) return counters.PeakPagefileUsage;
#endif
    return std::nullopt;
}

ScopedPeakQueryFailure::ScopedPeakQueryFailure() noexcept : prev_(std::exchange(g_fail_peak_query, true)) {}

ScopedPeakQueryFailure::~ScopedPeakQueryFailure() { g_fail_peak_query = prev_; }

std::optional<std::uint64_t> process_peak_working_set_bytes() noexcept {
    std::uint64_t peak = 0;
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) peak = counters.PeakWorkingSetSize;
#elif defined(__linux__)
    // Do not use getrusage here. Its peak stays across exec, so it can be the peak of the program
    // that started this process. VmHWM is the peak of this address space.
    if (std::FILE* f = std::fopen("/proc/self/status", "re")) {
        char line[256];
        unsigned long long kib = 0;
        while (std::fgets(line, sizeof line, f)) {
            if (std::strncmp(line, "VmHWM:", 6) != 0) continue;
            if (std::sscanf(line + 6, "%llu kB", &kib) == 1) peak = static_cast<std::uint64_t>(kib) * 1024;
            break;
        }
        std::fclose(f);
    }
#elif defined(__APPLE__)
    struct rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) == 0 && usage.ru_maxrss > 0) peak = static_cast<std::uint64_t>(usage.ru_maxrss);
#endif
    if (g_fail_peak_query) peak = 0;
    if (peak == 0) return std::nullopt;  // a process that runs has a peak above 0: the query failed
    return peak;
}

PageStats PagePool::stats() const {
    PageStats s;
    {
        std::lock_guard<std::mutex> lock(mu_);
        s.requested = on_;
        s.page_bytes = page_;
        s.status = on_ && refuse_ ? "refused (test)" : status_;
        s.setup_error = setup_error_;
        if (first_refusal_idx_) s.first_refusal = events_[*first_refusal_idx_];
        s.events = events_;
        std::sort(s.events.begin(), s.events.end(),
                  [](const PageAllocEvent& a, const PageAllocEvent& b) { return a.seq < b.seq; });
        std::map<std::string, PageArrayStat> by_name;
#if defined(__linux__)
        std::vector<Vma> vmas;
        bool any_mapped = false;
        for (const auto& kv : blocks_) any_mapped = any_mapped || kv.second.mapped != 0;
        if (any_mapped) vmas = read_smaps();
#endif
        for (const auto& kv : blocks_) {
            const Block& b = kv.second;
            PageArrayStat& a = by_name[b.name];
            a.name = b.name;
            ++a.blocks;
            a.bytes += b.bytes;
            if (!b.mapped) continue;
            ++a.large_blocks;
#if defined(_WIN32)
            a.large_bytes += b.bytes;
#elif defined(__linux__)
            const auto lo = reinterpret_cast<std::uintptr_t>(kv.first);
            const std::uintptr_t hi = lo + b.mapped;
            // The block is one mapping of its own (see map_large), or pieces of it if the kernel
            // split it; no mapping reaches outside it.
            std::size_t huge = 0;
            for (const Vma& v : vmas)
                if (v.lo >= lo && v.hi <= hi) huge += v.huge;
            // The last huge page can reach past the array's end: count the array's bytes only.
            a.large_bytes += std::min(huge, b.bytes);
#endif
        }
        for (const auto& kv : refused_) {
            PageArrayStat& a = by_name[kv.first];
            a.name = kv.first;
            a.refused = kv.second;
        }
        for (auto& kv : by_name) {
            s.bytes += kv.second.bytes;
            s.large_bytes += kv.second.large_bytes;
            s.arrays.push_back(std::move(kv.second));
        }
    }
    if (s.requested) g_last_page_stats = s;
    return s;
}

}  // namespace kr::detail
