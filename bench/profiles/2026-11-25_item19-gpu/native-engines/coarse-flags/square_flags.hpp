// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::detail {

struct SquareFlags {
    std::vector<std::uint32_t> words;
    std::vector<std::size_t> touched;
    bool dirty = true;

    static unsigned offset(int x, int y) {
        return static_cast<unsigned>(4 * (y & 3) + (x & 3));
    }

    void reset(std::size_t squares) {
        if (words.size() != squares) {
            words.assign(squares, 0);
        } else {
            for (std::size_t index : touched) words[index] = 0;
        }
        touched.clear();
    }

    void mark(std::size_t square, int x, int y, bool neck) {
        if (!words[square]) touched.push_back(square);
        words[square] |= std::uint32_t{1} << (offset(x, y) + (neck ? 16u : 0u));
    }
};

}  // namespace kr::detail
