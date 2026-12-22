// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <vector>

class EdgeMissTime {
    using Clock = std::chrono::steady_clock;
    struct Row { uint32_t node, flags; int32_t owner, certificate; };
    static_assert(sizeof(Row) == 16);
    std::vector<Row> rows_;
    uint32_t ordinal_{}, seed_{};
    std::FILE* output_{};
public:
    EdgeMissTime() {
        const char* path = std::getenv("HR_EDGE_ORACLE");
        const char* output = std::getenv("HR_EDGE_SAMPLES");
        const char* seed = std::getenv("HR_EDGE_SAMPLE_ROUND");
        if (!path || !output || !seed) throw std::runtime_error("edge timing inputs missing");
        seed_ = std::stoul(seed);
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        const auto bytes = in.tellg();
        if (bytes <= 0 || size_t(bytes) % sizeof(Row) || size_t(bytes)/sizeof(Row) > UINT32_MAX)
            throw std::runtime_error("bad edge oracle size");
        rows_.resize(size_t(bytes)/sizeof(Row));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(rows_.data()), bytes)) throw std::runtime_error("short edge oracle");
        output_ = std::fopen(output, "wbx");
        if (!output_) throw std::runtime_error("new edge sample output required");
        std::fputs("ordinal\tblock_size\tcertified\tquery_ns\tempty_ns\n", output_);
    }
    bool sample() const {
        const uint32_t base = ordinal_ & ~31u;
        uint32_t h = (base / 32) + seed_ * 0x9e3779b9u;
        h ^= h >> 16; h *= 0x85ebca6bu; h ^= h >> 13; h *= 0xc2b2ae35u; h ^= h >> 16;
        return ordinal_ % 32 == h % block_size(base);
    }
    uint32_t block_size(uint32_t base) const {
        if (base >= rows_.size()) throw std::runtime_error("more misses than oracle");
        return uint32_t(std::min<size_t>(32, rows_.size() - base));
    }
    void finish(int node, int dir, bool cached, int owner, bool sampled, Clock::duration elapsed) {
        if (ordinal_ >= rows_.size()) throw std::runtime_error("extra edge miss");
        const auto& r = rows_[ordinal_];
        if (r.node != unsigned(node) || r.flags != (unsigned(dir) | (cached ? 8u : 0u)) || r.owner != owner ||
            (r.certificate != INT32_MIN && r.certificate != owner)) throw std::runtime_error("edge oracle differs");
        if (sampled) {
            const auto start = Clock::now();
            const auto empty = Clock::now() - start;
            const auto ns = [](auto d) { return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count(); };
            if (std::fprintf(output_, "%u\t%u\t%d\t%lld\t%lld\n", ordinal_, block_size(ordinal_ & ~31u),
                             int(r.certificate != INT32_MIN), (long long)ns(elapsed), (long long)ns(empty)) < 0)
                throw std::runtime_error("edge sample write failed");
        }
        ++ordinal_;
    }
    ~EdgeMissTime() {
        if (ordinal_ != rows_.size() || std::fclose(output_) != 0) std::abort();
    }
};
