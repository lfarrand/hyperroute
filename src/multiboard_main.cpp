// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/multiboard.hpp"

#include <iostream>
#include <iterator>

int main() {
    const std::string input(std::istreambuf_iterator<char>(std::cin), {});
    std::cout << kr::audit_multiboard(input) << '\n';
}
