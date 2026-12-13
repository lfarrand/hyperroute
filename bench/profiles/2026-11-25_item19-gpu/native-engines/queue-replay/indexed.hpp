// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <ostream>
#include <stdexcept>
#include <vector>

// Host model of a 32-lane frontier. Each node owns one position in exactly
// one lane. On improvement the full (priority,node) key can move up its heap.
class IndexedFrontier {
    using Key = std::uint64_t;
    static constexpr unsigned lanes = 32;
    std::array<std::vector<Key>, lanes> heaps_;
    std::vector<int> position_;
    std::ostream& trace_;
    int width_{}, height_{};
    unsigned size_{}, peak_{}, peak_lane_{}, offers_{}, decreases_{}, retained_{};
    static unsigned node(Key k) { return static_cast<unsigned>(k); }
    unsigned owner(unsigned n) const {
        const auto row = n / width_;
        return (n % width_ + 5 * (row % height_) + 8 * (row / height_)) % lanes;
    }
public:
    explicit IndexedFrontier(std::ostream& trace) : trace_(trace) {}
    void begin(int width, int height, int layers) {
        width_ = width;
        height_ = height;
        for (auto& heap : heaps_) heap.clear();
        position_.assign(std::size_t(width) * height * layers, -1);
        size_ = peak_ = peak_lane_ = offers_ = decreases_ = retained_ = 0;
        trace_ << "window\n";
    }
    bool empty() const { return size_ == 0; }
    void push(Key k) {
        ++offers_;
        const unsigned n = node(k);
        auto& heap = heaps_[owner(n)];
        int slot = position_[n];
        if (slot >= 0) {
            if (heap[slot] <= k) {
                ++retained_;
                return;
            }
            ++decreases_;
        } else {
            slot = static_cast<int>(heap.size());
            heap.push_back(k);
            peak_ = std::max(peak_, ++size_);
            peak_lane_ = std::max(peak_lane_, static_cast<unsigned>(heap.size()));
        }
        while (slot > 0) {
            const int parent = (slot - 1) / 2;
            if (heap[parent] <= k) break;
            heap[slot] = heap[parent];
            position_[node(heap[slot])] = slot;
            slot = parent;
        }
        heap[slot] = k;
        position_[n] = slot;
    }
    Key pop() {
        unsigned winner = lanes;
        for (unsigned lane = 0; lane < lanes; ++lane)
            if (!heaps_[lane].empty() && (winner == lanes || heaps_[lane].front() < heaps_[winner].front()))
                winner = lane;
        if (winner == lanes) throw std::logic_error("empty indexed frontier");
        auto& heap = heaps_[winner];
        const Key first = heap.front(), last = heap.back();
        position_[node(first)] = -1;
        --size_;
        heap.pop_back();
        if (!heap.empty()) {
            std::size_t slot = 0;
            for (std::size_t child = 1; child < heap.size(); child = 2 * slot + 1) {
                if (child + 1 < heap.size() && heap[child + 1] < heap[child]) ++child;
                if (last <= heap[child]) break;
                heap[slot] = heap[child];
                position_[node(heap[slot])] = static_cast<int>(slot);
                slot = child;
            }
            heap[slot] = last;
            position_[node(last)] = static_cast<int>(slot);
        }
        trace_ << "pop " << first << '\n';
        return first;
    }
    void finish() {
        trace_ << "end " << offers_ << ' ' << decreases_ << ' ' << retained_
               << ' ' << peak_ << ' ' << peak_lane_ << '\n';
    }
};
