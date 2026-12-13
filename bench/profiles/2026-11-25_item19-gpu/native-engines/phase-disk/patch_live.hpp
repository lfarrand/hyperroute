// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace patch_live {
struct Pop {
    std::array<uint32_t,73> words;
    std::array<uint32_t,12> probes;
};
struct Batch {
    std::vector<Pop> pops;
    uint32_t stop=0;
};
Batch run(const std::vector<uint32_t>& input);
}
