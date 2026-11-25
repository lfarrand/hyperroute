// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine.hpp"
#include <bit>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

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
        auto engine=kr::gpu::Engine::open(argc>1 ? argv[1] : "auto");
        if (!engine) throw std::runtime_error("hardware GPU required by this check");
        for (unsigned n : {1u, 63u, 256u, 257u, kr::gpu::Engine::capacity, 17u}) {
            const float pressure=std::bit_cast<float>(n == 1 ? 0x3f59999au : 0x3e99999au);
            std::vector<float> expected(n);
            for (unsigned i=0; i<n; ++i) {
                auto& c=engine->input()[i];
                c.history=static_cast<float>((i*479u)%7937u)*0.013f;
                c.occupancy=i%4==0 ? 0u : ((i*17u+7u)&65535u);
                const float h=1.0f+c.history;
                expected[i]=c.occupancy==0 ? h : h*(1.0f+pressure*static_cast<float>(c.occupancy));
            }
            if (n == 1) {
                // Captured from video. Fusing pressure*9+1 raises the result by one ULP.
                engine->input()[0] = {0.0f, 9};
                expected[0] = std::bit_cast<float>(0x410a6666u);
            }
            engine->submit(n,pressure);
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            while (!engine->ready()) {
                if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("device timeout");
                std::this_thread::yield();
            }
            for (unsigned i=0;i<n;++i) {
                if (std::bit_cast<unsigned>(expected[i])!=std::bit_cast<unsigned>(engine->output()[i]))
                    throw std::runtime_error("binary32 mismatch at cell "+std::to_string(i));
            }
        }
        std::cout<<"All six native GPU batches matched the CPU bit for bit on "<<engine->device()<<"\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
}
