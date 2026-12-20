// SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

using uint = uint32_t;
using std::isfinite;
using std::max;
using std::min;
#define __global__
#define __device__
uint __float_as_uint(float v) { return std::bit_cast<uint>(v); }
float __uint_as_float(uint v) { return std::bit_cast<float>(v); }
struct {
    uint x;
} threadIdx, blockIdx;
unsigned pop_limit, reference_heap_size, reference_valid;
namespace reference {
#include "reference.hpp"
}

template <class T> struct Records {
    struct Entry {
        T before, after;
        unsigned visits = 0;
    };
    std::map<int, Entry> rows;
    T &access(int i, const T *state) {
        auto [it, added] = rows.try_emplace(i, Entry{state[i], state[i]});
        ++it->second.visits;
        return it->second.after;
    }
    bool matches(const T *state) const {
        for (const auto &[i, entry] : rows)
            if (std::memcmp(&entry.before, state + i, sizeof(T)))
                return false;
        return true;
    }
    static bool written(const Entry &entry) { return std::memcmp(&entry.before, &entry.after, sizeof(T)) != 0; }
    const T &result_at(int i, const T *state) const {
        auto it = rows.find(i);
        return it != rows.end() && written(it->second) ? it->second.after : state[i];
    }
    bool writes_match(const Records &other, const T *state) const {
        for (const auto &[i, entry] : rows)
            if (written(entry) && std::memcmp(&entry.after, &other.result_at(i, state), sizeof(T)))
                return false;
        return true;
    }
    bool same_effect(const Records &other, const T *state) const {
        return writes_match(other, state) && other.writes_match(*this, state);
    }
    void commit(T *state) const {
        for (const auto &[i, entry] : rows)
            if (written(entry))
                state[i] = entry.after;
    }
};
namespace candidate {
#include "transactions.hpp"
}
using namespace candidate;
static_assert(sizeof(Node) == 36 && sizeof(Site) == 24);

enum class Validation { records, expanded_bit, lower_bounds, offers, effects };

struct Proposal {
    PrefixKey key;
    Overlay changes;
    unsigned valid_before, valid_after;
    std::array<uint, 73> row{};
    std::array<uint, 12> probes{};
    int popped_index = -1;
    bool stale = false;
    Stop stop = limit;
    Proposal(const Search &entry, PrefixKey proposed)
        : key(proposed), valid_before(entry.valid), valid_after(entry.valid) {
        Search s = entry;
        s.overlay = &changes;
        s.probes = probes.data();
        if (s.p->limited && key >= (PrefixKey(s.p->floor_hi) << 32 | s.p->floor_lo)) {
            stop = external_key;
            return;
        }
        int n = int(uint(key)), l = s.layer(n), x = s.dx(n), y = s.dy(n);
        int index = s.slot(x, y);
        if (index < 0) {
            stop = outside;
            return;
        }
        popped_index = l * s.area() + index;
        Node &node = s.mutable_node(popped_index);
        // A speculative key can be invalid until a preceding expansion updates its label.
        if (node.seen != s.p->gen) {
            stop = Stop(7);
            return;
        }
        stale = (node.fields & 0x1000u) || !isfinite(node.heuristic);
        if (stale)
            return;
        uint hi = uint(key >> 32);
        float f = __uint_as_float((hi & 0x80000000u) ? (hi & 0x7fffffffu) : ~hi);
        stop = s.expand(key, n, l, x, y, index, f, row.data());
        valid_after = s.valid;
    }
    bool still_improves(int i, const Records<Node>::Entry &entry, const Node &now, uint gen) const {
        auto offer = changes.improving.find(i);
        if (offer == changes.improving.end() || i == popped_index)
            return false;
        const auto &guard = offer->second;
        // One planar access, or the via mask pass followed by its offer. A parent
        // walk or any further read of this changed label needs the normal retry.
        if (entry.visits != (guard.via ? 2u : 1u))
            return false;
        const auto &[a, b] = changes.passed.at(i);
        bool seen = now.seen == gen;
        if (seen && (a >= now.g || b >= now.g || guard.cost >= now.g))
            return false;
        auto invalidates = [&](const Node &n) {
            return n.seen == gen && (n.fields & 0x1000u) && guard.since < ((n.fields >> 16) & 255u);
        };
        if (invalidates(now) != invalidates(entry.before))
            return false;
        uint fields = (now.fields & ~0x10ffu) | guard.direction;
        if (!(seen && (now.fields & 0x1000u)))
            fields = (fields & ~0xff0000u) | (guard.since << 16);
        return fields == entry.after.fields;
    }
    bool labels_match(const Search &current, Validation validation) const {
        if (validation == Validation::records || validation == Validation::effects)
            return changes.nodes.matches(current.nodes);
        for (const auto &[i, entry] : changes.nodes.rows) {
            Node observed = current.nodes[i];
            // Neighbour rejection and parent walks never inspect this bit. The popped
            // label uses it for stale detection and a successful offer uses it for reopening.
            if (i != popped_index && !Records<Node>::written(entry))
                observed.fields = (observed.fields & ~0x1000u) | (entry.before.fields & 0x1000u);
            if (!std::memcmp(&entry.before, &observed, sizeof(Node)))
                continue;
            if (validation == Validation::offers && still_improves(i, entry, observed, current.p->gen))
                continue;
            if ((validation != Validation::lower_bounds && validation != Validation::offers) ||
                observed.seen != current.p->gen)
                return false;
            const auto rejected = changes.rejected.find(i);
            if (rejected == changes.rejected.end() || rejected->second.size() != entry.visits)
                return false;
            // Every read of this destination rejected before consulting a mutable field
            // other than seen and g. All the exact bounds must still reject.
            for (const auto &[a, b] : rejected->second)
                if (!(a >= observed.g || b >= observed.g))
                    return false;
        }
        return true;
    }
    bool same_effect(const Proposal &fresh, const Search &current) const {
        return stop == fresh.stop && stale == fresh.stale && valid_after == fresh.valid_after &&
               row == fresh.row && probes == fresh.probes && changes.offers == fresh.changes.offers &&
               changes.nodes.same_effect(fresh.changes.nodes, current.nodes) &&
               changes.sites.same_effect(fresh.changes.sites, current.sites);
    }
};

struct Counts {
    unsigned width, exit_heap_size = 0, exit_valid = 0, committed = 0, batches = 0, proposals = 0, retired = 0,
                    stale = 0, node_records = 0, site_records = 0, max_batch_nodes = 0, max_batch_sites = 0,
                    preempted = 0, label_conflicts = 0, site_conflicts = 0, valid_conflicts = 0, max_commits = 0,
                    rechecked = 0, equivalent = 0;
};

Counts run(std::vector<uint> &raw, std::vector<PrefixKey> &heap, std::vector<uint> &result, unsigned width,
           Validation validation) {
    Search s = initial_state(raw.data(), heap.data());
    Counts c{width};
    unsigned next_width = width ? width : 2;
    Stop reason = limit;
    // Peek entries from a copy. All proposals in this wave see exactly the same state.
    std::vector<PrefixKey> peek_heap(heap.size());
    while (c.committed < pop_limit && reason == limit && s.size) {
        Search peek = s;
        std::copy_n(heap.data(), s.size, peek_heap.data());
        peek.queue = peek_heap.data();
        std::vector<Proposal> batch;
        unsigned batch_nodes = 0, batch_sites = 0;
        for (unsigned i = 0; i < next_width && peek.size; ++i) {
            batch.emplace_back(s, peek.pop());
            batch_nodes += unsigned(batch.back().changes.nodes.rows.size());
            batch_sites += unsigned(batch.back().changes.sites.rows.size());
            if (batch.back().stop == external_key)
                break;
        }
        c.node_records += batch_nodes;
        c.site_records += batch_sites;
        c.max_batch_nodes = max(c.max_batch_nodes, batch_nodes);
        c.max_batch_sites = max(c.max_batch_sites, batch_sites);
        c.proposals += unsigned(batch.size());
        ++c.batches;
        unsigned before = c.committed, retired_before = c.retired;
        for (const auto &p : batch) {
            if (s.queue[0] != p.key) {
                ++c.preempted;
                break;
            }
            const bool labels_changed = !p.labels_match(s, validation);
            const bool site_changed = !p.changes.sites.matches(s.sites);
            if (labels_changed || site_changed || s.valid != p.valid_before) {
                bool equivalent = false;
                if (validation == Validation::effects) {
                    // This serial re-expansion prices an ideal validator in operation counts only.
                    ++c.rechecked;
                    equivalent = p.same_effect(Proposal(s, p.key), s);
                }
                if (!equivalent) {
                    if (labels_changed)
                        ++c.label_conflicts;
                    else if (site_changed)
                        ++c.site_conflicts;
                    else
                        ++c.valid_conflicts;
                    break;
                }
                ++c.equivalent;
            }
            const auto retired_key = s.pop();
            if (retired_key != p.key)
                throw std::logic_error("heap minimum changed during commit");
            ++c.retired;
            if (p.stale) {
                ++c.stale;
                continue;
            }
            p.changes.nodes.commit(s.nodes);
            p.changes.sites.commit(s.sites);
            s.valid = p.valid_after;
            for (auto offer : p.changes.offers)
                s.push(offer);
            std::copy(p.row.begin(), p.row.end(), result.begin() + 2 + 73 * c.committed);
            std::copy(p.probes.begin(), p.probes.end(), result.begin() + 2 + 73 * 1024 + 12 * c.committed);
            reason = p.stop;
            if (reason != limit || ++c.committed == pop_limit)
                break;
        }
        c.max_commits = max(c.max_commits, c.committed - before);
        if (!width) {
            unsigned used = c.retired - retired_before;
            assert(used > 0);
            next_width = used == next_width ? min(32u, 2 * next_width) : max(2u, std::bit_ceil(used));
        }
    }
    if (reason == limit && c.committed < pop_limit && !s.size)
        reason = empty_queue;
    c.exit_heap_size = s.size;
    c.exit_valid = s.valid;
    result[0] = c.committed;
    result[1] = reason;
    return c;
}

std::vector<uint> read_words(const char *name) {
    std::ifstream in(name, std::ios::ate | std::ios::binary);
    assert(in && in.tellg() >= 0 && in.tellg() % 4 == 0);
    std::vector<uint> out(static_cast<size_t>(in.tellg()) / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char *>(out.data()), 4 * out.size());
    assert(in);
    return out;
}
int main(int argc, char **argv) {
    assert(argc == 4);
    pop_limit = unsigned(std::stoi(argv[3]));
    assert(pop_limit == 128 || pop_limit == 1024);
    auto input = read_words(argv[1]), expected = read_words(argv[2]), serial_state = input;
    std::vector<PrefixKey> serial_heap(1024 + 11 * 1024);
    std::vector<uint> serial_result(2 + 1024 * (73 + 12));
    reference::run_patch(serial_state.data(), serial_heap.data(), serial_result.data());
    std::vector<uint> committed{serial_result[0], serial_result[1]};
    for (unsigned i = 0; i < serial_result[0]; ++i) {
        auto row = serial_result.data() + 2 + 73 * i;
        committed.insert(committed.end(), row, row + 7 + 6 * row[2]);
    }
    assert(committed == expected);
    for (auto validation : {Validation::records, Validation::expanded_bit, Validation::lower_bounds,
                            Validation::offers, Validation::effects})
        for (unsigned width : {1u, 4u, 8u, 32u, 0u}) {
            if (width == 0 && validation != Validation::offers)
                continue;
            auto state = input;
            std::vector<PrefixKey> heap(serial_heap.size());
            std::vector<uint> result(serial_result.size());
            auto c = run(state, heap, result, width, validation);
            assert(c.exit_heap_size == reference_heap_size && c.exit_valid == reference_valid);
            assert(state == serial_state && heap == serial_heap && result == serial_result);
            std::cout << "{\"width\":" << width << ",\"committed\":" << c.committed << ",\"batches\":" << c.batches
                      << ",\"proposals\":" << c.proposals << ",\"retired\":" << c.retired
                      << ",\"stale\":" << c.stale << ",\"preempted\":" << c.preempted
                      << ",\"label_conflicts\":" << c.label_conflicts << ",\"site_conflicts\":" << c.site_conflicts
                      << ",\"valid_conflicts\":" << c.valid_conflicts << ",\"node_records\":" << c.node_records
                      << ",\"site_records\":" << c.site_records << ",\"max_batch_nodes\":" << c.max_batch_nodes
                      << ",\"max_batch_sites\":" << c.max_batch_sites << ",\"rechecked\":" << c.rechecked
                      << ",\"equivalent\":" << c.equivalent << ",\"validation\":\""
                      << (validation == Validation::effects        ? "effects"
                          : validation == Validation::offers       ? "offers"
                          : validation == Validation::lower_bounds ? "lower bounds"
                          : validation == Validation::expanded_bit ? "expanded bit"
                                                                   : "records")
                      << "\""
                      << ",\"max_commits\":" << c.max_commits << "}\n";
        }
}
