// SPDX-License-Identifier: AGPL-3.0-or-later
// Packet-only driver for the archived portable diagnostic. Does not open a board.
#include "router_internal.hpp"
#include "forward_changed_tiles.hpp"
#include "seed_host_handback.hpp"
#include <fstream>
#include <iostream>

#include <string>

using patch_live::Words;
using patch_live::Batch;
using patch_live::Pop;
namespace handback = seed_host_handback;

static void require(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

static Words read(const char* name) {
    std::ifstream in(name, std::ios::binary | std::ios::ate);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    const std::streamoff bytes = in.tellg();
    require(bytes >= 0 && bytes % 4 == 0, "invalid word file");
    Words words(static_cast<size_t>(bytes) / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()), bytes);
    return words;
}

template<class T>
static void save(const char* name, const std::vector<T>& data) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(name, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), sizeof(T)*data.size());
}

struct Trace {
    std::vector<uint64_t> keys;
    void accepted(uint64_t k) { keys.push_back(k); }
};
struct Mode { long long pops{}, stages[4]{}, suffix[4]{}; };
struct Counts { long long expansions{}, via_checks{}; bool met_edge{}; };

static void controls() {
    // Invalidate between validation and the first commit. No accounting, cache,
    // queue or trace callback may run. A second call after retirement is stale.
    require(handback::before_triggers(348, true, 349, true, 349)
            && !handback::before_triggers(348, true, 348, false, 0)
            && !handback::before_triggers(348, false, 0, true, 348), "rekey on trailing stale keys");
    Trace trace;
    Mode mode;
    mode.pops = 8191;
    Counts counts{50, 12, false};
    handback::account_empty(123, 1, trace, mode, counts, 1, 1, 0, 0, 2, 2);
    handback::account_empty(456, 0, trace, mode, counts, 2, 1, 0, 0, 2, 2);
    require(mode.pops == 8193 && mode.suffix[0] == 1 && mode.stages[0] == 2 && counts.met_edge
            && counts.expansions == 52 && counts.via_checks == 13
            && trace.keys == std::vector<uint64_t>{123,456}, "completed counter or border effects");
    Batch batch;
    batch.stop = 6;
    batch.pops.resize(1);
    batch.pops[0].words = {};
    handback::Position entry{};
    int effects = 0;
    auto retire = [&](const auto& live, uint64_t top, bool all, bool fixed) {
        return handback::retire_empty(batch, 1, entry, live, top, all, fixed,
            [&](const Pop&) { ++effects; }, [&](uint64_t, unsigned) { ++effects; }, [&] { ++effects; });
    };
    auto reject = [&](auto change) {
        auto live = entry;
        uint64_t top = 0;
        change(live, top);
        try { retire(live, top, true, true); }
        catch (const std::logic_error&) { require(effects == 0, "stale side effect"); return; }
        throw std::runtime_error("stale result accepted");
    };
    reject([](auto& p, auto&) { ++p.world.window; });
    reject([](auto& p, auto&) { ++p.world.generation; });
    reject([](auto& p, auto&) { ++p.world.net; });
    reject([](auto& p, auto&) { ++p.world.map_epoch; });
    reject([](auto& p, auto&) { ++p.world.stage; });
    reject([](auto& p, auto&) { ++p.world.corridor; });
    reject([](auto& p, auto&) { ++p.world.forbid; });
    reject([](auto& p, auto&) { ++p.world.barred_cells; });
    reject([](auto& p, auto&) { ++p.world.goals; });
    reject([](auto& p, auto&) { ++p.world.own_vias; });
    reject([](auto& p, auto&) { ++p.expansions; });
    reject([](auto&, auto& top) { ++top; });
    require(!retire(entry, 0, false, true) && !retire(entry, 0, true, false), "unsafe exit");
    auto zero = [&](auto live) {
        return handback::retire_empty(batch, 0, entry, live, 0, true, true,
            [&](const Pop&) { ++effects; }, [&](uint64_t, unsigned) { ++effects; }, [&] { ++effects; });
    };
    require(!zero(entry), "first-row denial reported an exit");
    auto late = entry;
    ++late.world.stage;
    bool stale_zero = false;
    try { zero(late); } catch (const std::logic_error&) { stale_zero = true; }
    require(stale_zero && effects == 0, "stale fallback after first-row denial");
    batch.stop = 5;
    require(!retire(entry, 0, true, true) && effects == 0, "unproven goal returned");
    batch.stop = 6;
    require(retire(entry, 0, true, true) && effects == 3, "missing empty return");
}

// Two synthetic neighbouring cells share a pad belonging to net 1. The
// diagnostic's actual host predicate owns both the check kind and cache slots.
static void native_cache_control() {
    using kr::grid_router::GridRouter;
    kr::Board board;
    kr::RouterOptions options;
    GridRouter router(board, options, options);
    router.nx_ = 2; router.ny_ = 1; router.nl_ = 1;
    router.div_x_ = kr::detail::FastDiv(2); router.div_y_ = kr::detail::FastDiv(1);
    router.g_ = 100; router.w_def_ = 10;
    router.plans_.resize(2);
    for (auto& plan : router.plans_) plan.w = 10;
    kr::detail::StaticItem pad;
    pad.net = 1; pad.layer = 0;
    pad.shape = kr::Shape::circle({50,0}, 5);
    router.items_.push_back(pad);
    router.index_.build({pad.shape.bbox()}, 100);
    router.edge_slot_.assign({-1, 0});
    router.edge_val_ = kr::detail::PageVec<std::atomic<int32_t>>(8, router.paged<std::atomic<int32_t>>("test"));
    for (auto& value : router.edge_val_) value.store(GridRouter::kUnknown);
    GridRouter::Ctx cx;
    cx.nodes = kr::detail::PageVec<GridRouter::NodeRec>(2, router.paged<GridRouter::NodeRec>("nodes"));
    bool terminal;
    require(router.seed_edge(cx, 1, 0, 0, true, terminal) && !terminal, "cold near permit");
    require(!router.seed_edge(cx, 0, 0, 0, true, terminal), "cold foreign denial");
    auto cold = [&] {
        return cx.exact_checks == 0 && cx.edge_lookups == 0 && cx.edge_misses == 0
            && router.edge_val_[4].load() == GridRouter::kUnknown;
    };
    require(cold(), "inspection warmed native cache");
    Batch batch;
    batch.stop = 6;
    batch.pops.resize(1);
    batch.pops[0].words = {};
    handback::Position entry{}, live{};
    auto apply = [&] {
        return handback::retire_empty(batch, 1, entry, live, 0, true, true,
            [&](const Pop&) { require(router.seed_edge(cx, 1, 0, 0, false, terminal), "retire near"); },
            [](uint64_t, unsigned) {}, [] {});
    };
    ++live.world.map_epoch;
    bool stale = false;
    try { apply(); } catch (const std::logic_error&) { stale = true; }
    require(stale && cold(), "stale handback warmed cache");
    live = entry;
    require(apply() && cx.edge_lookups == 1 && cx.edge_misses == 1
            && router.edge_val_[4].load() == 1, "miss did not store numeric blocker");
    require(!router.seed_edge(cx, 0, 1, 4, false, terminal) && !terminal
            && cx.edge_lookups == 2 && cx.edge_misses == 1, "reverse foreign lookup missed");
    cx.nodes[1].flags |= GridRouter::kFlagTerm;
    require(router.seed_edge(cx, 1, 0, 0, true, terminal) && terminal && cx.exact_checks == 0,
            "read-only terminal charge");
    require(router.seed_edge(cx, 1, 0, 0, false, terminal) && terminal && cx.exact_checks == 1
            && cx.edge_lookups == 2 && router.edge_val_[4].load() == 1, "terminal replay effects");
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    controls();
    native_cache_control();
    const bool forced_rekey = std::string(argv[1]) == "rekey";
    const auto start = std::stoul(argv[2]);
    const auto transition_before = std::stoul(argv[3]);
    Words state = read("entry.bin");
    changed_tiles::Layout layout(state);
    auto slot = [&](unsigned node) {
        unsigned x = node % layout.nx, y = node / layout.nx % layout.ny;
        unsigned l = node / layout.nx / layout.ny;
        unsigned id = y/8 * ((layout.nx+7)/8) + x/8;
        auto end = state.begin() + layout.prefix;
        auto first = end - layout.tiles;
        auto it = std::lower_bound(first, end, id);
        require(it != end && *it == id && l < 4, "missing live slot");
        unsigned t = unsigned(it - first), pos = y%8*8 + x%8;
        return std::pair{layout.node(t,l) + 9*pos, layout.site(t) + 6*pos};
    };
    Batch batch;
    if (forced_rekey) {
        // This transition used an earlier command without speculative geometry.
        // Read its verified archive, rather than manufacturing a new stage-one run.
        const auto rows = read("original.device"), probes = read("original.probes");
        batch.stop = rows.at(1);
        size_t r = 2, p = 0;
        batch.pops.resize(rows.at(0));
        for (auto& pop : batch.pops) {
            size_t n = 7 + rows.at(r+2)*6, m = 1 + probes.at(p);
            require(n <= pop.words.size() && r+n <= rows.size()
                    && m <= pop.probes.size() && p+m <= probes.size(), "bad fixture extent");
            std::copy_n(rows.begin()+r, n, pop.words.begin());
            std::copy_n(probes.begin()+p, m, pop.probes.begin());
            r += n; p += m;
        }
        require(r == rows.size() && p == probes.size(), "trailing words");
    } else {
        batch = patch_live::run(state, read("bounds.bin"), nullptr, nullptr);
    }
    // Save the whole proposal; the verifier compares even rejected rows.
    Words proposed{unsigned(batch.pops.size()), batch.stop}, masks, probes;
    for (const auto& pop : batch.pops) {
        proposed.insert(proposed.end(), pop.words.begin(), pop.words.begin()+7+6*pop.words[2]);
        probes.insert(probes.end(), pop.probes.begin(), pop.probes.begin()+1+pop.probes[0]);
        masks.push_back(pop.geometry_requests);
    }
    save("proposal.bin", proposed); save("masks.bin", masks); save("probes.bin", probes);

    auto edges = read("geometry.bin"); // trusted scalar pop, source, direction, kind, allowed
    size_t checked = 0, replayed = 0;
    auto geometry = [&](const Pop& pop, unsigned at, size_t& cursor) {
        static constexpr int dx[] = {1,1,0,-1,-1,-1,0,1}, dy[] = {0,1,1,1,0,-1,-1,-1};
        const unsigned from = pop.words[0];
        for (unsigned d = 0; d < 8; ++d) if (pop.geometry_requests & (1u<<d)) {
            unsigned dst = from + dx[d] + dy[d]*layout.nx;
            bool terminal = (state.at(slot(from).first+3) | state.at(slot(dst).first+3)) & 0x100;
            require(edges.at(cursor) == at && edges.at(cursor+1) == from && edges.at(cursor+2) == d
                    && edges.at(cursor+3) == unsigned(terminal), "geometry replay order or kind differs");
            cursor += 5;
            if (!edges.at(cursor-1)) return false;
        }
        require(cursor == edges.size() || edges.at(cursor) != at, "missing edge call");
        return true;
    };
    unsigned inspected = start;
    size_t accepted = handback::accepted_prefix(batch, [&](const Pop& pop) {
        return geometry(pop, inspected++, checked);
    });
    if (accepted < batch.pops.size()) patch_live::discard_speculative_snapshot();
    kr::detail::RadixHeap heap;
    for (unsigned i=0; i<state[26]; ++i)
        heap.push(uint64_t(state[31+2*i]) << 32 | state[30+2*i]);
    auto next_key = [&] {
        while (!heap.empty()) {
            uint64_t key = heap.pop();
            require(!state[27] || key < (uint64_t(state[29])<<32 | state[28]), "unknown minimum");
            if (!(state[slot(unsigned(key)).first+3] & 0x1000)) return key;
        }
        throw std::runtime_error("missing minimum");
    };
    const uint64_t first = next_key();
    handback::Position entry{{state[1], state[7], state[22], 0, 0, int(state[6]), 0, 0, 0, 0},
                             static_cast<long long>(start)-1};
    auto live = entry;
    bool via_valid = state[21] != 0;
    size_t retired = 0, offers = 0, h_calls = 0, via_checks = 0;
    bool met_edge = false;
    Trace trace;
    Mode mode;
    Counts counts{live.expansions, 0, false};
    auto& keys = trace.keys;
    Words retired_probes;
    auto account = [&](uint64_t k, unsigned fresh) {
        const unsigned n = unsigned(k), x = n % layout.nx, y = n / layout.nx % layout.ny;
        met_edge |= x == state[8] || x == state[10] || y == state[9] || y == state[11];
        keys.push_back(k);
        ++live.expansions; ++retired; via_checks += fresh;
    };
    auto replay = [&](const Pop& pop) {
        require(geometry(pop, start + retired, replayed), "retired denied edge");
    };
    bool empty = handback::retire_empty(batch, accepted, entry, live, first, !state[27],
        !forced_rekey, replay, [&](uint64_t k, unsigned fresh) {
            const unsigned n = unsigned(k);
            handback::account_empty(k, fresh, trace, mode, counts, n % layout.nx,
                                    n / layout.nx % layout.ny, state[8], state[9], state[10], state[11]);
            retired = mode.pops;
        }, [&] { heap.clear(); patch_live::discard_speculative_snapshot(); });
    if (empty) {
        require(counts.expansions == entry.expansions + mode.pops && mode.stages[0] == mode.pops
                && patch_live::committed_input().empty(), "incomplete exit accounting or snapshot release");
        via_checks = counts.via_checks;
        met_edge = counts.met_edge;
    }
    uint64_t boundary = 0;
    if (!empty) {
        for (size_t i=0; i<accepted; ++i) {
            if (transition_before && start+i == transition_before) {
                ++live.world.stage;
                patch_live::discard_speculative_snapshot();
                break;
            }
            const auto& pop = batch.pops[i];
            const auto top = i ? next_key() : first;
            handback::check_row(entry, live, i, top, pop);
            auto [n,s] = slot(pop.words[0]);
            state[n+3] |= 0x1000;
            handback::apply_row(pop, replay,
                [&](unsigned node) { ++h_calls; retired_probes.push_back(node); },
                [&](unsigned dst, uint64_t k, const uint32_t* rec) {
                    ++offers; std::copy_n(rec, 4, state.begin()+slot(dst).first); heap.push(k);
                },
                [&](bool valid, unsigned fresh, unsigned gen, unsigned packed) {
                    via_valid = valid;
                    state[s+1] = gen; state[s+2] = packed; account(top, fresh);
                });
        }
        if (retired < batch.pops.size()) {
            // Inspect the next eligible old-stage key; leave the real heap in place for rekey.
            auto saved = heap;
            boundary = next_key();
            heap = std::move(saved);
            require(boundary == handback::key(batch.pops[retired]), "cut minimum differs");
            require(patch_live::committed_input().empty(), "speculative mirror survived the cut");
            if (forced_rekey) {
                bool stale = false;
                try { handback::check_row(entry, live, retired, boundary, batch.pops[retired]); }
                catch (const std::logic_error&) { stale = true; }
                require(stale, "old-stage row survived rekey");
            }
        }
    }
    auto remaining = heap;
    std::vector<uint64_t> pending;
    while (!remaining.empty()) pending.push_back(remaining.pop());
    save("heap.bin", pending);
    save("host.bin", state); save("keys.bin", keys); save("retired-probes.bin", retired_probes);
    std::cout << int(empty) << " " << retired << " " << checked/5 << " " << replayed/5 << " "
              << offers << " " << h_calls << " " << via_checks << " " << int(met_edge) << " "
              << heap.size() << " " << boundary << " " << int(via_valid) << "\n";
}
