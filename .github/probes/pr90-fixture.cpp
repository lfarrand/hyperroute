#include "tests/fixtures.hpp"
#include <algorithm>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) return 1;
    const int variant = std::stoi(argv[1]), offset = std::stoi(argv[2]);
    auto b = krtest::reverse_conflict_board(8000);
    if (variant == 0) {
        // The first thin connection parallels W. Only the last thin pad crosses W.
        b.w = 16000;
        b.extra_structure.clear();
        b.comps = {{"TPs", "T1", 5300, 6000.0 + offset}, {"TPs", "T2", 8000, 6000.0 + offset},
                   {"TPs", "T3", 8000, 2000}, {"TPw", "W1", 1500, 6000}, {"TPw", "W2", 3500, 6000},
                   {"TPw", "W3", 12000, 6000}, {"TPw", "W4", 14500, 6000}};
        b.nets = {{"T", {"T1-1","T2-1","T3-1"}}, {"W", {"W1-1","W2-1","W3-1","W4-1"}}};
    } else {
        // Put both ends of the retained connection near the tip of the original wall.
        // The old probe put every extra terminal at least 29 mm away from this corridor.
        b.comps[3].x = 36000 - offset; b.comps[3].y = 4200;
        b.comps[4].x = variant == 1 ? 31000 : 36000 - offset; b.comps[4].y = 10000;
        b.comps.push_back({"TPs","T3",36000.0 - offset,5900});
        b.nets[0].pins.push_back("T3-1");
        b.comps.push_back({"TPw","W4",36000,9000});
        b.nets[1].pins.push_back("W4-1");
    }
    if (std::stoi(argv[3])) std::reverse(b.nets.begin(), b.nets.end());
    std::cout << krtest::make_dsn(b);
}
