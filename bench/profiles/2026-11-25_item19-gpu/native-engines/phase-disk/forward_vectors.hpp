// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace forward_vectors {
using Words = std::vector<uint32_t>;
using Field = std::array<uint32_t, 64>;
struct Hash {
    size_t operator()(const Field& values) const noexcept {
        size_t h = 0;
        for (auto value : values) h = (h ^ value) * 1099511628211ull;
        return h;
    }
};
using Index = std::unordered_map<Field, uint32_t, Hash>;
constexpr uint32_t previous_bit = 1u << 26;

inline uint32_t define(const Field& field, Words& payload) {
    if (payload.size() >= previous_bit) throw std::length_error("field offset");
    uint32_t ref = uint32_t(payload.size());
    std::array<uint32_t, 16> palette{};
    std::array<unsigned, 64> codes{};
    unsigned count = 0;
    for (unsigned i = 0; i < 64; ++i) {
        auto end = palette.begin() + count;
        auto it = std::find(palette.begin(), end, field[i]);
        if (it == end) {
            if (count == 16) {
                payload.insert(payload.end(), field.begin(), field.end());
                return ref;
            }
            palette[count++] = field[i];
        }
        codes[i] = unsigned(it - palette.begin());
    }
    payload.insert(payload.end(), palette.begin(), palette.begin() + count);
    if (count > 1) {
        unsigned bits = count <= 2 ? 1 : count <= 4 ? 2 : 4;
        for (unsigned i = 0; i < 64;) {
            uint32_t word = 0;
            for (unsigned shift = 0; shift < 32; shift += bits)
                word |= codes[i++] << shift;
            payload.push_back(word);
        }
    }
    return ref | (count << 27);
}

struct Encoder {
    Index previous;
    unsigned window = 0;
    bool pending = false;

    Words pack(const Words& src) {
        if (src.size() < 30 || src[0] != 3 || src[5] != 4 || src[14] != 8 ||
            src[15] % 8 || src[15] > 81*8 || src.size() > UINT32_MAX)
            throw std::invalid_argument("forward tile header");
        unsigned part = src[2], tiles = src[15]/8, layers = src[5], halos = src[12];
        if (part && (part != 1 || !pending || src[1] != window))
            throw std::invalid_argument("forward handoff order");
        if (!part) previous.clear();
        unsigned copies = src[17] && !src[16] ? layers : 1;
        uint64_t side = 2ull*src[20]+1;
        if (side > 65535) throw std::invalid_argument("disk extent");
        uint64_t prefix = 30 + 2ull*src[26] + 72 + 8*layers + 3ull*src[25] + side*side + tiles;
        uint64_t nodes = prefix + tiles*64*6;
        uint64_t ids = nodes + tiles*layers*64*9;
        uint64_t halo = ids + halos;
        if (halo + uint64_t(halos)*(1+64*copies) != src.size())
            throw std::invalid_argument("forward tile extent");

        Words wire{1, uint32_t(src.size()), uint32_t(prefix), 0}, payload;
        wire.insert(wire.end(), src.begin(), src.begin()+prefix);
        wire.insert(wire.end(), src.begin()+ids, src.begin()+halo);
        for (unsigned t = 0; t < halos; ++t) wire.push_back(src[halo+t*(1+64*copies)]);

        Index fresh;
        auto emit = [&](size_t base, unsigned stride) {
            Field field;
            for (unsigned i = 0; i < 64; ++i) field[i] = src[base+i*stride];
            auto prior = previous.find(field);
            if (prior != previous.end()) {
                wire.push_back(prior->second | previous_bit);
                return;
            }
            auto [it, added] = fresh.try_emplace(field, 0);
            if (added) it->second = define(field, payload);
            wire.push_back(it->second);
        };
        for (unsigned t = 0; t < tiles; ++t) {
            for (unsigned f = 0; f < 6; ++f) emit(prefix+t*64*6+f, 6);
            for (unsigned l = 0; l < layers; ++l)
                for (unsigned f = 0; f < 9; ++f) emit(nodes+(l*tiles+t)*64*9+f, 9);
        }
        for (unsigned t = 0; t < halos; ++t)
            for (unsigned l = 0; l < copies; ++l) emit(halo+t*(1+64*copies)+1+64*l, 1);
        wire[3] = uint32_t(wire.size());
        if (wire.size()+payload.size() >= 4+src.size()) {
            wire = {0, uint32_t(src.size()), 0, 0};
            wire.insert(wire.end(), src.begin(), src.end());
            fresh.clear();
        } else {
            wire.insert(wire.end(), payload.begin(), payload.end());
        }
        previous = part ? Index{} : std::move(fresh);
        pending = !part;
        window = src[1];
        return wire;
    }
};
}
