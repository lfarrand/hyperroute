// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
namespace indexed_search {
// The projection is exact in the band and saturates outside it. Both endpoints trigger fallback.
struct PriorityBand {
    uint node_bits, base;

    HR_DEVICE uint delta_limit() const { return missing >> node_bits; }
    HR_DEVICE uint project(Key key) const {
        const uint priority = uint(key >> 32);
        if (priority < base) return 0;
        const uint delta = priority - base;
        if (key == ~Key{0} || delta > delta_limit()) return missing;
        return (delta << node_bits) | uint(key);
    }
    HR_DEVICE Key restore(uint value) const {
        const uint priority = base + (value >> node_bits);
        const uint node_mask = (1u << node_bits) - 1;
        return (Key(priority) << 32) | (value & node_mask);
    }
    HR_DEVICE void center_on(uint priority) {
        const uint below = delta_limit() / 4;
        base = priority < below ? 0 : priority - below;
    }
};
}
