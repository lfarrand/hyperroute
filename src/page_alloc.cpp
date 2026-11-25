// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "page_alloc.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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

namespace kr::detail {

namespace {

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
bool enable_lock_memory() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    bool ok = LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &tp.Privileges[0].Luid) != 0;
    if (ok) {
        // AdjustTokenPrivileges succeeds even when it assigned nothing: the last error says.
        ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) != 0 && GetLastError() == ERROR_SUCCESS;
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
    refused_.clear();
    if (!on) return;
    page_ = system_page_bytes();
    if (page_ == 0) {
        status_ = "unsupported";
        return;
    }
#if defined(_WIN32)
    if (!enable_lock_memory()) {
        status_ = "privilege not held";
        return;
    }
    usable_ = true;
    status_ = "ok";
#elif defined(__linux__)
    const std::string mode = read_line("/sys/kernel/mm/transparent_hugepage/enabled");
    if (mode.find("[never]") != std::string::npos) {
        status_ = "thp never";
        return;
    }
    usable_ = true;
    status_ = "ok";
#else
    status_ = "unsupported";
#endif
}

void* PagePool::map_large(std::size_t mapped) {
#if defined(_WIN32)
    return VirtualAlloc(nullptr, mapped, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
#elif defined(__linux__)
    // One huge page more than needed, then both ends cut off so the block starts on a huge
    // page boundary. The cut ends are never both empty, so a hole is always left above the
    // block: two blocks of the pool never join into one mapping, and smaps gives each its own
    // figure.
    const std::size_t raw = mapped + page_;
    if (raw < mapped) return nullptr;
    void* a = mmap(nullptr, raw, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (a == MAP_FAILED) return nullptr;
    const auto lo = reinterpret_cast<std::uintptr_t>(a);
    const std::uintptr_t start = (lo + page_ - 1) / page_ * page_;
    if (start > lo) munmap(a, start - lo);
    const std::uintptr_t end = start + mapped;
    if (lo + raw > end) munmap(reinterpret_cast<void*>(end), lo + raw - end);
    void* p = reinterpret_cast<void*>(start);
    if (madvise(p, mapped, MADV_HUGEPAGE) != 0) {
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
    // Smaller than one large page: nothing to gain, and on Windows it would cost a whole page.
    // A forced refusal (tests) takes the same path on every system, whatever it supports.
    const std::size_t page = page_ ? page_ : kAssumedPage;
    if ((usable_ || refuse_) && bytes >= page) {
        const std::size_t want = round_up(bytes, page);
        if (want >= bytes && !refuse_) p = map_large(want);
        if (p) mapped = want;
        else refused = true;
    }
    if (!p) p = ::operator new(bytes);
    try {
        std::lock_guard<std::mutex> lock(mu_);
        if (refused) ++refused_[name];
        auto* array = usage_ ? &usage_->arrays[name] : nullptr;
        blocks_.emplace(p, Block{name, bytes, mapped});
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

PageStats PagePool::stats() const {
    PageStats s;
    std::lock_guard<std::mutex> lock(mu_);
    s.requested = on_;
    s.page_bytes = page_;
    s.status = on_ && refuse_ ? "refused (test)" : status_;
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
    return s;
}

}  // namespace kr::detail
