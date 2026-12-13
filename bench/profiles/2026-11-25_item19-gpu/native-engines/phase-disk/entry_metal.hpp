// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <vector>

namespace entry_search {
struct Reply {
    bool edge;
    std::vector<uint32_t> reversed_path;
    std::vector<uint64_t> accepted_keys;
};
Reply solve(const std::vector<uint32_t>& input);
}
