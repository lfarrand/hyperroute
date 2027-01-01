// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
// Export the live two-port coupons without a router or a GUI.
#include "kr/em3d_bent_flex.hpp"
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 4) return 1;
    const double angle = std::stod(argv[1]);
    constexpr int length = 5000000, width = 1200000;
    kr::Em3dBentFlex strip{length, width, 136000, 400000, {0, 0}, {0, 1},
        {{"flex", "a", "b", {1.6, 0}, {0, 1}, .55, angle}}, {}, {{2, 3.5, .02}}};
    auto add = [&](int y, int end, int z, int top, int net) {
        strip.plies.push_back({{{0, y, z}, {length, end, top}}, net ? 1 : 2, net, {}});
    };
    add(500000, 700000, 0, 18000, 1);
    if (std::string(argv[3]) == "split")
        strip.plies.back().voids.push_back({{1600000, 500000, 0}, {3350000, 700000, 18000}});
    if (std::string(argv[2]) == "cpwg") {
        add(0, 400000, 0, 18000, 2);
        add(800000, width, 0, 18000, 2);
    }
    add(0, width, 18000, 68000, 0);
    add(0, width, 68000, 118000, 0);
    // Matching stations make the two facing arm meshes conformal.
    int start = 0;
    for (int end : {400000, 950000, 1500000, 3500000, 4050000, 4600000, length}) {
        strip.plies.push_back({{{start, 0, 118000}, {end, width, 136000}}, 1, 2, {}});
        if (start == 1500000 && std::string(argv[3]) == "hatch")
            strip.plies.back().voids.push_back({{2000000, 500000, 118000}, {2100000, 700000, 136000}});
        start = end;
    }
    std::cout << kr::export_em3d_cutout(strip);
}
