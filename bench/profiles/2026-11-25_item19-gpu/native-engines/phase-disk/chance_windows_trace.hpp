// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

// Windows audit equivalent of indexed-search/live_queue_trace.hpp. Feed the same
// native little-endian 64-bit accepted keys to the platform SHA-256 provider.
namespace indexed_search {
class WindowTrace {
    BCRYPT_ALG_HANDLE algorithm_{};
    BCRYPT_HASH_HANDLE hash_{};
    std::array<uint64_t, 512> buffer_{};
    unsigned used_{};
    unsigned long long count_{};
    int net_, x0_, y0_, x1_, y1_;

    static void check(NTSTATUS status) {
        if (!BCRYPT_SUCCESS(status)) {
            std::fprintf(stderr, "hr_chance_hash_error %lx\n", static_cast<unsigned long>(status));
            std::abort();
        }
    }
    void flush() {
        if (used_) check(BCryptHashData(hash_, reinterpret_cast<PUCHAR>(buffer_.data()),
                                        static_cast<ULONG>(used_ * sizeof(uint64_t)), 0));
        used_ = 0;
    }
public:
    WindowTrace(int net, int x0, int y0, int x1, int y1)
        : net_(net), x0_(x0), y0_(y0), x1_(x1), y1_(y1) {
        check(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
        check(BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0));
    }
    WindowTrace(const WindowTrace&) = delete;
    WindowTrace& operator=(const WindowTrace&) = delete;
    void accepted(uint64_t key) {
        buffer_[used_++] = key;
        ++count_;
        if (used_ == buffer_.size()) flush();
    }
    ~WindowTrace() {
        flush();
        unsigned char digest[32]{};
        check(BCryptFinishHash(hash_, digest, sizeof(digest), 0));
        check(BCryptDestroyHash(hash_));
        check(BCryptCloseAlgorithmProvider(algorithm_, 0));
        std::fprintf(stderr, "hr_live_indexed %d %d %d %d %d %llu ", net_, x0_, y0_, x1_, y1_, count_);
        for (unsigned char byte : digest) std::fprintf(stderr, "%02x", static_cast<unsigned>(byte));
        std::fputc('\n', stderr);
    }
};
}
