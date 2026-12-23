// SPDX-License-Identifier: AGPL-3.0-or-later
// hr_gpu_check [engine [variant]] opens a device, runs the class test and prints the report.
#include "engine.hpp"
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--deferred") {
            kr::gpu::Prices prices;
            prices.configure();
            float history[256]{};
            std::uint16_t occupancy[256]{};
            auto begin = [&](long long expansions, int width) {
                return prices.begin(expansions, 0, 0, width - 1, 0, 1, 256, 1,
                                    history, occupancy, 1.0f);
            };
            if (begin(9'999'999, 256) || begin(10'000'000, 255) || !begin(10'000'000, 256))
                throw std::runtime_error("incorrect deferred activation boundary");
            return 0;
        }
        kr::gpu::Report report;
        auto engine = kr::gpu::Engine::open(argc > 1 ? argv[1] : "auto", argc > 2 ? argv[2] : "", report);
        if (!engine) throw std::runtime_error("hardware GPU required by this check");
        engine->class_test();
        std::cout << kr::detail::gpu_json(report) << '\n';
        std::cout << "All six native GPU batches matched the CPU bit for bit on " << report.device->name << "\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
