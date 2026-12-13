// SPDX-License-Identifier: AGPL-3.0-or-later
#include "square_flags.hpp"
#include <cassert>

int main() {
    kr::detail::SquareFlags flags;
    flags.reset(2);
    for (int i = 0; i < 16; ++i) {
        const int x = 4 + (i % 4), y = 8 + (i / 4);
        flags.mark(1, x, y, false);
        flags.mark(1, x, y, false);
        flags.mark(1, x, y, true);
        const auto selected = flags.words[1] >> kr::detail::SquareFlags::offset(x, y);
        assert((selected & 0x10001u) == 0x10001u);
        const auto expected = (std::uint32_t{1} << (i + 1)) - 1;
        assert(flags.words[1] == (expected | (expected << 16)));
    }
    assert(flags.touched.size() == 1 && !flags.words[0]);
    flags.reset(2);
    assert(flags.touched.empty() && !flags.words[1]);
    flags.mark(1, 3, 3, true);
    assert(flags.words[1] == 0x80000000u);
    flags.reset(1);
    assert(flags.words.size() == 1 && !flags.words[0] && flags.touched.empty());
}
