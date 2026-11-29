// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace kr::detail {
// One real refill in each size interval starting at 4096. The production loop has filled
// the lower buckets and still has the original key array when this observer is called.
inline void capture_refill(unsigned source, uint64_t old_pivot, uint64_t minimum,
                           const std::vector<uint64_t> (&buckets)[65]) {
    static_assert(std::endian::native == std::endian::little);
    const auto& keys = buckets[source];
    if (keys.size() < 4096) return;
    if (keys.size() > std::numeric_limits<uint32_t>::max()) throw std::length_error("refill size");
    const auto count = static_cast<uint32_t>(keys.size());
    const unsigned width = std::bit_width(count);
    static std::array<std::atomic<bool>, 33> captured{};
    if (captured[width].load(std::memory_order_relaxed) ||
        captured[width].exchange(true, std::memory_order_relaxed)) return;
    const auto file = "refill-" + std::to_string(width) + ".bin";
    if (std::filesystem::exists(file) || std::filesystem::exists(file + ".partial"))
        throw std::runtime_error("refill capture already exists");
    std::ofstream out;
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out.open(file + ".partial", std::ios::binary);
    auto write = [&](const auto& x) { out.write(reinterpret_cast<const char*>(&x), sizeof x); };
    out.write("HRR1", 4);
    write(static_cast<uint32_t>(source));
    write(count);
    write(old_pivot);
    write(minimum);
    out.write(reinterpret_cast<const char*>(keys.data()), count * sizeof(uint64_t));
    uint64_t survivors = 0;
    for (unsigned i = 0; i < 65; ++i) {
        const auto size = i < source ? buckets[i].size() : 0;
        if (size >= count) throw std::runtime_error("refill bucket too large");
        write(static_cast<uint32_t>(size));
        survivors += size;
    }
    if (survivors + 1 != count) throw std::runtime_error("refill survivor count differs");
    for (unsigned i = 0; i < source; ++i) {
        const auto& dest = buckets[i];
        if (!dest.empty()) out.write(reinterpret_cast<const char*>(dest.data()), dest.size() * sizeof(uint64_t));
    }
    out.close();
    std::filesystem::rename(file + ".partial", file);
}
}  // namespace kr::detail
