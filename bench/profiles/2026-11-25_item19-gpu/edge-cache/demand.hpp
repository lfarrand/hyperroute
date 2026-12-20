// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

// Private one-worker, one-board diagnostic. The header identifies the grid and all cacheable slots.
class EdgeDemand {
    std::FILE* stream_;
    void write(const void* data, std::size_t bytes) {
        if (std::fwrite(data, 1, bytes, stream_) != bytes) throw std::runtime_error("edge demand write failed");
    }
public:
    template<class Slots>
    EdgeDemand(int width, int height, int layers, const Slots& slots) {
        const char* path = std::getenv("HR_EDGE_DEMAND");
        if (!path || !(stream_ = std::fopen(path, "wbx"))) throw std::runtime_error("new HR_EDGE_DEMAND path required");
        std::uint32_t header[]{0x31444548, unsigned(width), unsigned(height), unsigned(layers)};
        write(header, sizeof(header));
        std::vector<unsigned char> bitmap((slots.size() + 7) / 8);
        for (std::size_t n = 0; n < slots.size(); ++n)
            if (slots[n] >= 0) bitmap[n / 8] |= 1u << (n % 8);
        write(bitmap.data(), bitmap.size());
    }
    void miss(int node, int direction, bool cacheable, int owner) {
        std::uint32_t row[]{unsigned(node), unsigned(direction) | (cacheable ? 8u : 0u), unsigned(owner)};
        write(row, sizeof(row));
    }
    ~EdgeDemand() { if (std::fclose(stream_) != 0) std::abort(); }
};
