// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

std::string dispatch(std::vector<unsigned>& data);

namespace {
unsigned read(unsigned upper) {
    // Read into a wider signed type to reject negative counts and unsigned wrap.
    long long value;
    if (!(std::cin >> value) || value < 0 || value > upper)
        throw std::runtime_error("Invalid trigram input");
    return static_cast<unsigned>(value);
}
}  // namespace

int main() {
    static_assert(sizeof(unsigned) == 4);
    try {
        const unsigned groups = read(4096);
        if (!groups) throw std::runtime_error("Empty model");
        // One [begin, end, result] per context, followed by [token, count] pairs.
        std::vector<unsigned> data(1 + 3 * groups, 0);
        data[0] = groups;
        unsigned left = 4096;
        for (unsigned i = 0; i < groups; ++i) {
            const unsigned n = read(left);
            if (!n) throw std::runtime_error("Empty context");
            left -= n;
            data[1 + 3 * i] = static_cast<unsigned>(data.size());
            data[3 + 3 * i] = 1024;  // An unwritten result cannot be a token.
            for (unsigned j = 0; j < n; ++j) {
                data.push_back(read(1023));
                const unsigned count = read(1u << 31);
                if (!count) throw std::runtime_error("Zero count");
                data.push_back(count);
            }
            data[2 + 3 * i] = static_cast<unsigned>(data.size());
        }
        std::cin >> std::ws;
        if (!std::cin.eof()) throw std::runtime_error("Trailing data");
        const auto device = dispatch(data);
        std::cout << device << '\n';
        for (unsigned i = 0; i < groups; ++i)
            std::cout << data[3 + 3 * i] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
