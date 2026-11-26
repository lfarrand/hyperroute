// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "layout.hpp"
#ifdef HR_INDEXED_PACKED_MIN
#include "priority_band.hpp"
#endif
namespace indexed_search {
struct LaneHeap {
    GLOBAL Key* heap;
    GLOBAL Node* nodes;
    uint size;
#ifdef HR_INDEXED_PRIVATE_ROOT
    // Only this lane uses this heap. Its root can stay private between wave reductions.
    Key root{};
#endif

#ifdef HR_INDEXED_LAZY_STATE
    GLOBAL Key* visited;
    uint width, chunks_per_row;

    HR_DEVICE void start_node(uint n) {
        // Only the lane that owns n may offer it. No other lane writes this bitmap word.
        const uint slot = (n / width) * chunks_per_row + (n % width) / 32;
        GLOBAL Key& word = visited[32 * (slot / 64)];
        const Key bit = Key{1} << (slot % 64);
        if (!(word & bit)) {
            nodes[n] = Node{INFINITY, missing, 9, 255, 0, missing};
            word |= bit;
        }
    }
#endif

    HR_DEVICE Key at(uint i) const {
#ifdef HR_INDEXED_PRIVATE_ROOT
        if (i == 0) return root;
#endif
        return heap[32 * i];
    }

    HR_DEVICE void place(uint i, Key key) {
#ifdef HR_INDEXED_PRIVATE_ROOT
        if (i == 0) root = key;
        else heap[32 * i] = key;
#else
        heap[32 * i] = key;
#endif
        nodes[uint(key)].slot = i;
    }
    HR_DEVICE void offer(Key key) {
        uint i = nodes[uint(key)].slot;
        if (i == missing) i = size++;
        else if (at(i) <= key) return;
        while (i > 0) {
            uint parent = (i - 1) / 2;
            Key up = at(parent);
            if (up <= key) break;
            place(i, up);
            i = parent;
        }
        place(i, key);
    }
    HR_DEVICE void remove_min() {
        nodes[uint(at(0))].slot = missing;
        Key last = at(--size);
        if (!size) return;
        uint i = 0;
        for (uint child = 1; child < size; child = 2 * i + 1) {
            if (child + 1 < size && heap[32 * (child + 1)] < heap[32 * child]) ++child;
            if (last <= heap[32 * child]) break;
            place(i, heap[32 * child]);
            i = child;
        }
        place(i, last);
    }
};

HR_DEVICE inline Key priority_key(float priority, uint node) {
    return (Key(float_bits(priority) | 0x80000000u) << 32) | node;
}

// True if this improvement invalidates the since-via shortcut.
HR_DEVICE inline bool improve(PRIVATE LaneHeap& queue, GLOBAL const Cell* graph, uint to, uint from,
                    float g, uint dir, uint since) {
#ifdef HR_INDEXED_LAZY_STATE
    queue.start_node(to);
#endif
    GLOBAL Node& rec = queue.nodes[to];
    if (g >= rec.g) return false;
    bool invalidate = rec.expanded && since < rec.since;
    if (!rec.expanded) rec.since = since;
    rec.expanded = 0;
    rec.parent = from;
    rec.dir = dir;
    rec.g = g;
    queue.offer(priority_key(g + graph[to].heuristic, to));
    return invalidate;
}

template<bool Audit>
HR_DEVICE inline void search_window(GLOBAL const Window* windows, GLOBAL const Cell* cells,
                                    GLOBAL Node* state, GLOBAL Key* heaps, GLOBAL Key* traces,
                                    GLOBAL uint* paths, GLOBAL Result* results, uint group, uint lane,
                                    GLOBAL const Seed* seeds = nullptr) {
    GLOBAL const Window& w = windows[group];
    GLOBAL const Cell* graph = cells + w.base;
    GLOBAL Node* nodes = state + w.base;
    LaneHeap queue{heaps + w.heap_base + lane, nodes, 0};
#ifdef HR_INDEXED_LAZY_STATE
    const uint words = visited_words_per_lane(w.width, 4 * w.height);
    queue.visited = queue.heap;
    queue.width = w.width;
    queue.chunks_per_row = (w.width + 31) / 32;
    queue.heap += 32 * words;
    for (uint i = 0; i < words; ++i) queue.visited[32 * i] = 0;
#endif
    const uint plane = w.width * w.height;
#ifdef HR_INDEXED_SEED_LIST
    for (uint i = w.seed_offsets[lane]; i < w.seed_offsets[lane + 1]; ++i) {
        const Seed seed = seeds[i];
        queue.start_node(seed.node);
        nodes[seed.node].g = bits_float(seed.cost_bits);
        queue.offer(priority_key(graph[seed.node].heuristic, seed.node));
    }
#else
    for (uint row = 0; row < 4 * w.height; ++row) {
        uint x0 = (lane - 5 * (row % w.height) - 8 * (row / w.height)) & 31;
        for (uint x = x0; x < w.width; x += 32) {
            uint n = row * w.width + x;
            uint seed = graph[n].seed_bits;
#ifdef HR_INDEXED_LAZY_STATE
            if (seed == missing) continue;
            queue.start_node(n);
            nodes[n].g = bits_float(seed);
            queue.offer(priority_key(graph[n].heuristic, n));
#else
            nodes[n] = Node{seed == missing ? INFINITY : bits_float(seed), missing, 9, 255, 0, missing};
            if (seed != missing) queue.offer(priority_key(graph[n].heuristic, n));
#endif
        }
    }
#endif
#ifdef HR_INDEXED_PACKED_MIN
    uint node_bits = 0;
    for (uint max_node = w.count - 1; max_node; max_node >>= 1) ++node_bits;
    PriorityBand band{node_bits, 0};
    uint fast_pops = 0;
#endif
#ifdef HR_INDEXED_PREDICT_LANE
    uint previous_lane = missing, stride = missing, streak = 0;
#endif
    bool valid = true, edge = false;
    uint taken = 0, length = 0, status = 0, fingerprint = 2166136261u;
    for (;;) {
        wave_barrier();
        Key local_key = queue.size ? queue.at(0) : ~Key{0};
        Key winner;
#ifdef HR_INDEXED_PREDICT_LANE
        winner = ~Key{0};
        if (streak >= 3) {
            const uint guess = (previous_lane + stride) & 31;
            const uint high = wave_read(uint(local_key >> 32), guess);
            const uint low = wave_read(uint(local_key), guess);
            const Key proposal = (Key(high) << 32) | low;
            // Every lane votes using its root after the preceding relaxation.
            if (!wave_any(local_key < proposal)) winner = proposal;
        }
        if (winner != ~Key{0}) {
            if constexpr (Audit) ++fast_pops;
        } else
#endif
        {
#ifdef HR_INDEXED_PACKED_MIN
            const uint packed = wave_min(band.project(local_key));
            if (packed != 0 && packed != missing) {
                winner = band.restore(packed);
#ifndef HR_INDEXED_PREDICT_LANE
                if constexpr (Audit) ++fast_pops;
#endif
            } else
#endif
            {
                const uint high = wave_min(uint(local_key >> 32));
                if (high == missing) break;
                const uint low = wave_min(uint(local_key >> 32) == high ? uint(local_key) : missing);
                winner = (Key(high) << 32) | low;
            }
        }
        const uint priority = uint(winner >> 32), n = uint(winner);
        if (taken == w.trace_cap) { status = 1; break; }
#ifdef HR_INDEXED_PACKED_MIN
        band.center_on(priority);
#endif
        if (lane == 0) {
            if constexpr (Audit) traces[w.trace_base + taken] = (Key(priority) << 32) | n;
            fingerprint = ((fingerprint ^ n) * 16777619u ^ (priority ^ 0x80000000u)) * 16777619u;
        }
        ++taken;
        if (uint(local_key) == n) queue.remove_min();
        uint layer = n / plane, x = n % w.width, y = (n / w.width) % w.height;
#ifdef HR_INDEXED_PREDICT_LANE
        const uint winning_lane = (x + 5 * y + 8 * layer) & 31;
        if (previous_lane != missing) {
            const uint delta = (winning_lane - previous_lane) & 31;
            streak = delta == stride ? streak + 1 : 1;
            stride = delta;
        }
        previous_lane = winning_lane;
#endif
        edge |= x == 0 || y == 0 || x + 1 == w.width || y + 1 == w.height;
        uint flags = graph[n].flags;
        if (flags & 256u) {
            if (lane == 0) {
                for (uint p = n; p != missing; p = nodes[p].parent) {
                    if (length == w.count) { status = 2; break; }
                    paths[w.base + length++] = p;
                }
            }
            break;
        }
        if (lane == 0) nodes[n].expanded = 1;
#ifndef HR_INDEXED_DEFER_EXPANDED_FENCE
        wave_barrier();
#endif
        // Track relaxations read g, dir and since on n and write distinct destination
        // nodes. The track-to-via and next-iteration barriers publish expanded before
        // another expansion can inspect it. The experiment omits only this first fence.
        float source_g = nodes[n].g;
        uint source_dir = nodes[n].dir, source_since = nodes[n].since;
        uint diff = (lane - (x + 5 * y + 8 * layer)) & 31;
        // The eight track destinations have eight different owners. Each via
        // destination has one of the other three multiples of eight.
        constexpr int directions[32] = {-1,0,-1,-1,3,2,1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
                                        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,5,6,7,-1,-1,4};
        int d = directions[diff];
        bool changed = false;
        if (d >= 0 && (flags & (1u << uint(d)))) {
            constexpr int dx[8] = {1,1,0,-1,-1,-1,0,1}, dy[8] = {0,1,1,1,0,-1,-1,-1};
            uint dest = uint(int(n) + dy[d] * int(w.width) + dx[d]);
            float step = w.step[layer * 8 + d] * graph[dest].track_cost;
            float bend = w.bends[min(source_dir, 8u) * 8 + d];
            changed = improve(queue, graph, dest, n, source_g + (step + bend), uint(d), min(source_since + 1, 255u));
        }
        bool track_invalidated = wave_any(changed);
        valid = valid && !track_invalidated;
        wave_barrier();
        if (source_dir != 8 && (flags & 1024u)) {
            bool near = false;
            if (lane == 0 && (!valid || source_since < w.steps)) {
                uint p = n;
                for (uint k = 0; p != missing && k < w.steps; ++k, p = nodes[p].parent) {
                    int vx = int(p % w.width) - int(x), vy = int((p / w.width) % w.height) - int(y);
                    if (nodes[p].dir == 8 && vx * vx + vy * vy <= w.near_squared) { near = true; break; }
                }
            }
            bool allowed = wave_first(uint(!near)) != 0;
            changed = false;
            if (allowed && diff && (diff % 8 == 0)) {
                uint dest = ((layer + diff / 8) % 4) * plane + n % plane;
                if (graph[dest].flags & 512u)
                    changed = improve(queue, graph, dest, n, source_g + w.via * graph[dest].via_cost, 8, 0);
            }
            bool via_invalidated = wave_any(changed);
            valid = valid && !via_invalidated;
        }
    }
    if (lane == 0) {
        results[group] = Result{taken, uint(edge), length, status, fingerprint, 0};
#ifdef HR_INDEXED_PACKED_MIN
        // Metal reads this spare field in the audit. HIP path packing overwrites it with the offset.
        if constexpr (Audit) results[group].packed_offset = fast_pops;
#endif
    }
}
}
