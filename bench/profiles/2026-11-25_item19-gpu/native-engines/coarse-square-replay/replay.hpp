// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace squares {

using Word = std::uint32_t;
struct Input {
    Word active, terminals;
    Word cell[16], occupancy[16], history[16];
};
static_assert(sizeof(Input) == 50 * sizeof(Word));
struct Batch {
    std::array<Word, 4> params; // net, hard, pressure bits, number of squares
    std::vector<Input> input;
    std::vector<Word> expected;
};

inline Word scalar(const Input& s, const std::array<Word, 4>& p) {
    float best = std::numeric_limits<float>::infinity();
    for (unsigned i = 0; i < 16; ++i) {
        const Word bit = 1u << i;
        const Word owner = s.cell[i] & 0x0fffffffu;
        if (!(s.active & bit)) continue;
        if (!(s.terminals & bit) && ((s.cell[i] & 0x10000000u) || (owner != 0x0fffffffu && owner != p[0]))) continue;
        if (p[1] && s.occupancy[i]) continue;
        const float h = 1.0f + std::bit_cast<float>(s.history[i]);
        const float price = p[1] ? h : h * (1.0f + std::bit_cast<float>(p[2]) * static_cast<float>(s.occupancy[i]));
        if (price < best) {
            best = price;
            if (best <= 1.0f) return std::bit_cast<Word>(1.0f);
        }
    }
    return std::bit_cast<Word>(best);
}

inline Batch load(const std::filesystem::path& path) {
    static_assert(std::endian::native == std::endian::little);
    const auto bytes = std::filesystem::file_size(path);
    constexpr unsigned header_size = 11 * sizeof(Word), row_size = 54 * sizeof(Word);
    if (bytes <= header_size || (bytes - header_size) % row_size) throw std::runtime_error("incomplete square capture");
    const auto n = (bytes - header_size) / row_size;
    if (n > std::numeric_limits<Word>::max() / 16) throw std::runtime_error("square capture exceeds dispatch limit");
    std::ifstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    std::array<Word, 11> h;
    file.read(reinterpret_cast<char*>(h.data()), header_size);
    if (h[0] != 0x51535248u || h[1] != 1 || h[4] > 1) throw std::runtime_error("invalid square capture header");
    Batch b{{h[3], h[4], h[5], static_cast<Word>(n)}, {}, {}};
    b.input.resize(n);
    b.expected.resize(n);
    for (std::size_t j = 0; j < n; ++j) {
        std::array<Word, 54> row;
        file.read(reinterpret_cast<char*>(row.data()), row_size);
        if (row[0] >= h[10] || row[1] < h[6] / 4 || row[1] > h[8] / 4 ||
            row[2] < h[7] / 4 || row[2] > h[9] / 4) throw std::runtime_error("square outside capture window");
        auto& s = b.input[j];
        s.active = row[3]; s.terminals = row[4];
        std::copy_n(row.data() + 6, 16, s.cell);
        std::copy_n(row.data() + 22, 16, s.occupancy);
        std::copy_n(row.data() + 38, 16, s.history);
        b.expected[j] = row[5];
        if (scalar(s, b.params) != row[5]) throw std::runtime_error("CPU square differs at record " + std::to_string(j));
    }
    return b;
}
} // namespace squares
