// SPDX-License-Identifier: AGPL-3.0-or-later
#include "compact.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

using kr::via_owners::CompactField;

CompactField verify(const std::vector<int32_t>& original) {
    auto compact = CompactField::encode(original);
    for (std::size_t i = 0; i < original.size(); ++i)
        if (compact[i] != original[i]) throw std::runtime_error("different owner at " + std::to_string(i));
    return compact;
}

void fixtures() {
    verify({});
    for (std::size_t length = 1; length <= 16; ++length) {
        std::vector<int32_t> short_field(length, -2);
        short_field.back() = -1;
        verify(short_field);
    }
    for (int distinct : {65536, 65537}) {
        std::vector<int32_t> original;
        for (int copy = 0; copy < 2; ++copy)
            for (int i = 0; i < distinct; ++i)
                original.insert(original.end(), {i, -1, -2, i, 268435454, 0, i, -1});
        const auto compact = verify(original);
        if (compact.unique_tiles() != (distinct == 65536 ? 65536u : 0u))
            throw std::runtime_error("16-bit index limit not respected");
    }
}

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            fixtures();
            return 0;
        }
        for (int i = 1; i < argc; ++i) {
            std::ifstream input(argv[i], std::ios::binary | std::ios::ate);
            if (!input) throw std::runtime_error("cannot open captured field");
            const auto bytes = input.tellg();
            if (bytes < 0 || bytes % sizeof(int32_t) != 0) throw std::runtime_error("invalid field length");
            std::vector<int32_t> original(static_cast<std::size_t>(bytes) / sizeof(int32_t));
            input.seekg(0);
            if (!input.read(reinterpret_cast<char*>(original.data()), bytes))
                throw std::runtime_error("truncated captured field");
            const auto compact = verify(original);
            std::cout << original.size() << ' ' << compact.unique_tiles() << ' ' << compact.payload_bytes() << '\n';
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
