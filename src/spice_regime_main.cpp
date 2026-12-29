// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_regime_bench.hpp"

#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
std::size_t positive(std::string_view text) {
    std::size_t n{};
    const auto end = text.data()+text.size();
    const auto parsed = std::from_chars(text.data(), end, n);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !n)
        throw std::invalid_argument("Expected a positive integer");
    return n;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        kr::SpiceRegimeOptions options;
        bool diagnostics = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--ngspice") options.ngspice = true;
            else if (arg == "--xyce") options.xyce = true;
            else if (arg == "--ticer") options.ticer = true;
            else if (arg == "--diagnostics") diagnostics = true;
            else if (arg == "--threads" && i+1 < argc) options.threads = positive(argv[++i]);
            else if (arg == "--full" && i+1 < argc) options.pdn_nodes = positive(argv[++i]);
            else if (arg == "--manifest" && i+1 < argc && *argv[i+1]) options.manifest = argv[++i];
            else throw std::invalid_argument("Usage: spice_regime_bench [--full 10000..250000] [--threads N] "
                "[--ticer] [--ngspice] [--xyce] [--manifest FILE] [--diagnostics]");
        }
        const auto result = kr::spice_regime_bench(options);
        if (diagnostics)
            std::cout << R"({"verification":)" << result.json << R"(,"diagnostics":)" << result.diagnostics << "}\n";
        else std::cout << result.json << '\n';
        return std::cout.flush() ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "spice_regime_bench: " << e.what() << '\n';
        return 1;
    }
}
