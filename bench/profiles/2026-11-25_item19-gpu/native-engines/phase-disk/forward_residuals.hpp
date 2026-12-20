// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The predecessor -1 and an ordinary predecessor one step to the left would
// otherwise both use the all-ones delta. Swap their codes bijectively.
inline uint32_t parent_code(uint32_t parent, uint32_t node) {
    const uint32_t delta = parent-node;
    if (parent == UINT32_MAX) return UINT32_MAX;
    return delta == UINT32_MAX ? UINT32_MAX-node : delta;
}

inline uint32_t define_residual(const Field& field, Words& payload) {
    const size_t start = payload.size();
    const uint32_t original = define(field, payload);
    const size_t ordinary = payload.size()-start;
    if (ordinary <= 2) return original;
    uint64_t mask = 0;
    unsigned active = 0;
    uint32_t low = UINT32_MAX, high = 0;
    for (unsigned i = 0; i < 64; ++i) {
        if (!field[i]) continue;
        ++active;
        mask |= uint64_t{1} << i;
        low = std::min(low, field[i]);
        high = std::max(high, field[i]);
    }
    unsigned width = 0;
    for (uint32_t range = high-low; range; range >>= 1) ++width;
    const bool masked = mask != UINT64_MAX;
    const unsigned header = masked ? 4 : 2;
    const unsigned body = (active*width+31)/32;
    if (header+body >= ordinary) return original;

    payload.resize(start+header+body);
    payload[start] = low;
    payload[start+1] = width;
    if (masked) {
        payload[start+2] = uint32_t(mask);
        payload[start+3] = uint32_t(mask>>32);
    }
    auto* bits = payload.data()+start+header;
    std::fill_n(bits, body, 0u);
    unsigned at = 0;
    for (auto value : field) {
        if (!value || !width) continue;
        uint64_t chunk = uint64_t(value-low) << (at%32);
        bits[at/32] |= uint32_t(chunk);
        if (at%32+width > 32) bits[at/32+1] |= uint32_t(chunk>>32);
        at += width;
    }
    return uint32_t(start) | ((masked ? 17u : 18u) << 27);
}
