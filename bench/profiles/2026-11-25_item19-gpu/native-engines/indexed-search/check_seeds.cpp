// SPDX-License-Identifier: AGPL-3.0-or-later
// Compare the compact inputs against the dense per-lane scan, including duplicate seeds.
#include "batch.hpp"
#include <cassert>
#include <random>

int main() {
    using namespace indexed_search;
    std::mt19937 rng(19033);
    for (unsigned width : {1, 31, 32, 33, 65}) {
        Job job{};
        Window w{};
        w.width = width;
        w.height = 3;
        w.count = 4 * w.width * w.height;
        for (bool weighted : {false, true}) {
            job.weighted = weighted;
            job.seeds.clear();
            std::vector<unsigned> dense(w.count, missing);
            for (unsigned i = 0; i < 3 * w.count; ++i) {
                unsigned node = rng() % w.count;
                unsigned bits = weighted ? ((i % 7 == 0) ? missing : rng()) : 0;
                job.seeds.push_back(node);
                if (weighted) job.seeds.push_back(bits);
                dense[node] = bits;
            }
            std::vector<Seed> packed{{9999, 777}};
            append_seeds(job, w, packed);
            unsigned next = 1;
            for (unsigned lane = 0; lane < 32; ++lane) {
                assert(w.seed_offsets[lane] == next);
                for (unsigned row = 0; row < 4 * w.height; ++row) {
                    unsigned first = (lane - 5 * (row % w.height) - 8 * (row / w.height)) & 31;
                    for (unsigned x = first; x < width; x += 32) {
                        unsigned n = row * width + x;
                        if (dense[n] != missing) {
                            assert(packed.at(next).node == n && packed.at(next).cost_bits == dense[n]);
                            ++next;
                        }
                    }
                }
            }
            assert(next == packed.size() && w.seed_offsets[32] == next);
            job.seeds.clear();
            append_seeds(job, w, packed);
            for (unsigned offset : w.seed_offsets) assert(offset == next);
        }
    }
}
