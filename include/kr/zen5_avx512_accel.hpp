// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace kr::zen5 {

struct Features {
    bool f, vl, dq, bw;
    bool available() const { return f && vl && dq && bw; }
};
Features features();

struct L3 {
    std::uint64_t mask, bytes;
};
enum class CcdWorkloadRole { AStarStraggler, CoarseHeuristic, PortfolioBackground, GuiAux };
// One processor group, intersected with the caller's allowed CPUs. Zero leaves affinity unchanged.
std::vector<L3> probe_l3();
std::uint64_t affinity(std::span<const L3> caches, CcdWorkloadRole role);

enum class Kernel { Scalar, Automatic, Avx512 };
using Keys = std::array<std::uint64_t, 8>;
struct Neighbors {
    // Clockwise from east. Block grid edges before dispatch. Costs use 10/14 grid units.
    std::uint32_t center, pitch, g;
    std::uint8_t blocked;
    std::array<std::uint32_t, 8> penalty, heuristic;
};
// Key = (f << 32) | node. Blocked lanes and f >= UINT32_MAX sort last.
Kernel evaluate(const Neighbors& n, Keys& out, Kernel mode = Kernel::Automatic);

struct Box {
    std::int32_t left, bottom, right, top;
};
struct Bucket {
    std::array<std::int32_t, 16> left, bottom, right, top;
    std::array<std::uint32_t, 16> index;
    std::uint16_t active;
};
struct Candidates {
    std::array<std::uint32_t, 16> index;
    std::size_t count;
};
// Preserve input order, including touching boxes.
Kernel compact(const Bucket& bucket, Box query, Candidates& out, Kernel mode = Kernel::Automatic);

using Field = std::array<double, 8>;
// Staggered spatial derivatives already include spacing and boundary corrections.
// Use a signed coefficient for the electric or magnetic half-step.
Kernel yee(Field& field, const Field& coefficient, const Field& da, const Field& db,
           Kernel mode = Kernel::Automatic);

struct SlabPageStats {
    std::size_t total_slabs{}, large_page_slabs{}, ordinary_fallback_slabs{};
    unsigned long first_refusal_code{};
};

class Slabs {
   public:
    static constexpr std::size_t bytes = 2 * 1024 * 1024;
    // Optional admission policy, e.g. a memory budget. Return zero to attempt a large page,
    // or an OS refusal code to use an ordinary slab without making the request.
    using Admission = unsigned long (*)(std::size_t);
    explicit Slabs(std::size_t requested_bytes, Admission admit = nullptr);
    std::span<std::byte> operator[](std::size_t i) const { return {blocks_.at(i).get(), bytes}; }
    const SlabPageStats& stats() const { return stats_; }

   private:
    using Block = std::unique_ptr<std::byte, void (*)(std::byte*)>;
    std::vector<Block> blocks_;
    SlabPageStats stats_;
};

}  // namespace kr::zen5
