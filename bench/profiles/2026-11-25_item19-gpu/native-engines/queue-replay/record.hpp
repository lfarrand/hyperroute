// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>
#include "astar_heap.hpp"

// Capture only after the enclosing replay has matched the live route. The production key's high bit
// is always set for these nonnegative priorities. Clear it to mark a push.
class RecordingHeap {
public:
    explicit RecordingHeap(const char* path) : out_(path, std::ios::binary) {
        out_.exceptions(std::ios::badbit | std::ios::failbit);
        out_.write("HRQ1", 4);
    }
    void clear() { heap_.clear(); operations_.clear(); }
    bool empty() const { return heap_.empty(); }
    void push(std::uint64_t k) {
        if (!(k >> 63)) throw std::runtime_error("unsupported negative priority");
        heap_.push(k);
        operations_.push_back(k ^ (std::uint64_t{1} << 63));
    }
    std::uint64_t pop() {
        const auto key = heap_.pop();
        operations_.push_back(key);
        return key;
    }
    void write_window() {
        if (operations_.size() > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("trace too large");
        const auto count = static_cast<std::uint32_t>(operations_.size());
        out_.write(reinterpret_cast<const char*>(&count), sizeof(count));
        out_.write(reinterpret_cast<const char*>(operations_.data()), count * sizeof(std::uint64_t));
        out_.flush();
    }
private:
    kr::detail::RadixHeap heap_;
    std::vector<std::uint64_t> operations_;
    std::ofstream out_;
};
