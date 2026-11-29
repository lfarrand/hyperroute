// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kr::via_owners {
class CompactField {
public:
    using Tile = std::array<int32_t, 8>;

    static CompactField encode(std::vector<int32_t> raw) {
        CompactField result;
        const std::size_t count = raw.size() / 8 + (raw.size() % 8 != 0);
        result.index_.reserve(count);
        std::unordered_map<Tile, uint16_t, Hash> ids;
        Tile tile{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto offset = i * 8;
            const auto length = std::min<std::size_t>(8, raw.size() - offset);
            std::copy_n(raw.data() + offset, length, tile.begin());
            std::fill(tile.begin() + length, tile.end(), tile[length - 1]);
            if (i && tile == result.tiles_[result.index_.back()]) {
                const auto previous = result.index_.back();
                result.index_.push_back(previous);
                continue;
            }
            const auto existing = ids.find(tile);
            if (existing != ids.end()) {
                result.index_.push_back(existing->second);
                continue;
            }
            if (result.tiles_.size() > std::numeric_limits<uint16_t>::max())
                return dense(std::move(raw));
            const auto id = static_cast<uint16_t>(result.tiles_.size());
            ids.emplace(tile, id);
            result.tiles_.push_back(tile);
            result.index_.push_back(id);
        }
        if (result.payload_bytes() >= raw.size() * sizeof(int32_t))
            return dense(std::move(raw));
        // The routing phase keeps the dictionary and the index, without the hash map.
        result.tiles_.shrink_to_fit();
        return result;
    }

    int32_t operator[](std::size_t cell) const {
        if (index_.empty()) return dense_[cell];
        return tiles_[index_[cell / 8]][cell % 8];
    }

    std::size_t payload_bytes() const {
        return index_.size() * sizeof(uint16_t) + tiles_.size() * sizeof(Tile) + dense_.size() * sizeof(int32_t);
    }

    std::size_t unique_tiles() const { return tiles_.size(); }

private:
    struct Hash {
        std::size_t operator()(const Tile& tile) const noexcept {
            uint64_t hash = 14695981039346656037ull;
            for (const auto value : tile)
                hash = (hash ^ static_cast<uint32_t>(value)) * 1099511628211ull;
            return static_cast<std::size_t>(hash);
        }
    };

    static CompactField dense(std::vector<int32_t> values) {
        CompactField result;
        result.dense_ = std::move(values);
        return result;
    }

    std::vector<uint16_t> index_;
    std::vector<Tile> tiles_;
    std::vector<int32_t> dense_;
};
}
