// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace refill {
struct Result {
    uint64_t minimum;
    std::array<uint32_t, 65> counts{};
    std::vector<uint64_t> survivors;
};

inline Result partition(const std::vector<uint64_t>& keys) {
    if (keys.empty()) throw std::invalid_argument("empty refill");
    Result result{*std::min_element(keys.begin(), keys.end()), {}, {}};
    std::array<std::vector<uint64_t>, 65> dest;
    bool popped = false;
    for (auto k : keys) {
        if (!popped && k == result.minimum) popped = true;
        else dest[std::bit_width(k ^ result.minimum)].push_back(k);
    }
    for (size_t b = 0; b < dest.size(); ++b) {
        result.counts[b] = static_cast<uint32_t>(dest[b].size());
        result.survivors.insert(result.survivors.end(), dest[b].begin(), dest[b].end());
    }
    return result;
}

struct Capture {
    std::vector<uint64_t> keys;
    Result expected;
};

inline Capture load(const std::filesystem::path& path) {
    static_assert(std::endian::native == std::endian::little);
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto read = [&](auto& x) { in.read(reinterpret_cast<char*>(&x), sizeof x); };
    std::array<char, 4> magic;
    uint32_t source, n;
    uint64_t old_pivot, minimum;
    read(magic); read(source); read(n); read(old_pivot); read(minimum);
    if (magic != std::array<char, 4>{'H','R','R','1'} || source == 0 || source > 64 || !n ||
        std::filesystem::file_size(path) != 280ull + 16ull * n)
        throw std::runtime_error("invalid refill header or length");
    Capture capture{std::vector<uint64_t>(n), {minimum, {}, std::vector<uint64_t>(n - 1)}};
    in.read(reinterpret_cast<char*>(capture.keys.data()), n * sizeof(uint64_t));
    read(capture.expected.counts);
    if (n > 1) in.read(reinterpret_cast<char*>(capture.expected.survivors.data()), (n - 1) * sizeof(uint64_t));
    for (auto k : capture.keys)
        if (k <= old_pivot || static_cast<unsigned>(std::bit_width(k ^ old_pivot)) != source)
            throw std::runtime_error("input key outside observed radix bucket");
    auto cpu = partition(capture.keys);
    if (cpu.minimum != minimum || cpu.counts != capture.expected.counts || cpu.survivors != capture.expected.survivors)
        throw std::runtime_error("independent CPU partition differs from live refill");
    return capture;
}
}  // namespace refill
