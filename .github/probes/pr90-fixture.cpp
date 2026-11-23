#include "tests/fixtures.hpp"
#include <algorithm>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 5) return 1;
    const double length = std::stod(argv[1]);
    auto board = krtest::reverse_conflict_board(length);
    board.comps.push_back({"TPs", "T3", std::stod(argv[2]), std::stod(argv[3])});
    board.nets[0].pins.push_back("T3-1");
    board.comps.push_back({"TPw", "W4", 36000, 7000 + length / 4});
    board.nets[1].pins.push_back("W4-1");
    if (std::stoi(argv[4])) std::reverse(board.nets.begin(), board.nets.end());
    std::cout << krtest::make_dsn(board);
}
