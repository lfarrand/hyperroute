// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <CommonCrypto/CommonDigest.h>
#include <array>
#include <cstdio>
#include <cstdint>

namespace indexed_search {
// The audit compares the full ordered priority keys, including node tie breaks, one digest per window.
class WindowTrace {
    CC_SHA256_CTX ctx_{};
    std::array<uint64_t, 512> buffer_{};
    unsigned used_{};
    unsigned long long count_{};
    int net_, x0_, y0_, x1_, y1_;
    void flush() {
        CC_SHA256_Update(&ctx_, buffer_.data(), static_cast<CC_LONG>(used_ * sizeof(uint64_t)));
        used_ = 0;
    }
public:
    WindowTrace(int net, int x0, int y0, int x1, int y1) : net_(net), x0_(x0), y0_(y0), x1_(x1), y1_(y1) {
        CC_SHA256_Init(&ctx_);
    }
    void accepted(uint64_t key) {
        buffer_[used_++] = key;
        ++count_;
        if (used_ == buffer_.size()) flush();
    }
    ~WindowTrace() {
        flush();
        unsigned char digest[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256_Final(digest, &ctx_);
        char hex[CC_SHA256_DIGEST_LENGTH * 2 + 1]{};
        const char digits[] = "0123456789abcdef";
        for (unsigned i = 0; i < CC_SHA256_DIGEST_LENGTH; ++i) {
            hex[2*i] = digits[digest[i] >> 4];
            hex[2*i+1] = digits[digest[i] & 15];
        }
        std::fprintf(stderr, "hr_live_indexed %d %d %d %d %d %llu %s\n", net_, x0_, y0_, x1_, y1_, count_, hex);
    }
};
}
