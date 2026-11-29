// SPDX-License-Identifier: AGPL-3.0-or-later
#include "live_refill.hpp"
#include "refill_input.hpp"
#include <array>
#include <cstdio>
#include <string_view>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view mode(argv[1]);
    if (mode != "metal" && mode != "cpu") return 2;
    const bool enabled = mode == "metal";
    std::vector<uint64_t> buckets[65];
    for (int length : {1, 137, 128, 513}) {
        for (auto& bucket : buckets) bucket.clear();
        const unsigned source = 4;
        for (int i = 0; i < length; ++i)
            buckets[source].push_back(length == 128 ? 11 : 8 + (i * 5 % 8));
        const auto original = buckets[source];
        const auto expected = refill::partition(original);
        buckets[5] = {31, 16, 19};
        const auto upper = buckets[5];
        uint64_t mask = 16, pivot = 0;  // source bit already removed by pop()
        if (kr::detail::metal_refill(buckets, source, pivot, mask) != enabled)
            throw std::runtime_error("unexpected backend");
        if (buckets[5] != upper) throw std::runtime_error("higher bucket changed");
        if (enabled) {
            if (pivot != expected.minimum || !buckets[source].empty())
                throw std::runtime_error("GPU refill not committed");
            uint64_t expected_mask = 16;
            size_t offset = 0;
            for (unsigned b = 0; b < source; ++b) {
                if (b && expected.counts[b]) expected_mask |= uint64_t{1} << (b - 1);
                if (buckets[b].size() != expected.counts[b] ||
                    !std::equal(buckets[b].begin(), buckets[b].end(), expected.survivors.begin() + offset))
                    throw std::runtime_error("wrong materialized keys");
                offset += buckets[b].size();
            }
            if (mask != expected_mask) throw std::runtime_error("wrong radix mask");
        } else {
            if (pivot || mask != 16 || buckets[source] != original)
                throw std::runtime_error("scalar fallback changed heap");
            for (unsigned b = 0; b < source; ++b)
                if (!buckets[b].empty()) throw std::runtime_error("fallback produced destination keys");
        }
    }
    std::printf("four %s refill fixtures passed\n", argv[1]);
}
