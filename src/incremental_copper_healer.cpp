// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/incremental_copper_healer.hpp"
#include "zone_sweep.hpp"

#include <algorithm>
#include <future>
#include <set>
#include <stdexcept>

namespace kr::zone {
namespace {
template <class Job> void parallel(std::size_t jobs, unsigned threads, Job job) {
    const auto count = std::min<std::size_t>(threads, jobs);
    auto run = [&](std::size_t first) {
        for (auto i = first; i < jobs; i += count) job(i);
    };
    std::vector<std::future<void>> workers;
    for (std::size_t i = 1; i < count; ++i) workers.push_back(std::async(std::launch::async, run, i));
    if (count) run(0);
    for (auto& worker : workers) worker.get();
}

int angle_of(int degrees) {
    if (degrees % 45) throw std::invalid_argument("Use a multiple of 45 degrees.");
    return (degrees % 180 + 180) % 180;
}

void apply_rule(Pad& p, const InstanceRule& r) {
    if (r.connection) p.connection = *r.connection;
    if (r.spokes) {
        p.spokes = *r.spokes;
        p.own_count = true;
    }
    if (r.spoke_width_nm) p.spoke_width_nm = *r.spoke_width_nm;
    if (r.thermal_gap_nm) p.thermal_gap_nm = *r.thermal_gap_nm;
    if (r.angle_deg) {
        const int angle = angle_of(*r.angle_deg);
        p.own_angle = true;
        p.diagonal = angle % 90 != 0;
        p.quarter_turn = angle >= 90;
    }
}

// KiCad checks each saved polygon as a separate island. Cancel the common
// vertical edges. Use a return path across copper to join each hole once.
Ring outline(const Island& island) {
    std::map<Point, std::vector<Point>> edges;
    std::map<Point, Point> parents;
    auto root = [&](Point p) {
        parents.try_emplace(p, p);
        while (parents.at(p) != p) {
            parents.at(p) = parents.at(parents.at(p));
            p = parents.at(p);
        }
        return p;
    };
    auto edge = [&](Point a, Point b) {
        edges[a].push_back(b);
        const auto from = root(a), to = root(b);
        parents.at(from) = to;
    };
    // A positive count on the right end of a slab gives a downward edge.
    std::map<Nm, std::map<Nm, std::array<int, 2>>> cuts;
    if (island.tiles.empty()) throw std::invalid_argument("Empty copper island.");
    for (const auto& t : island.tiles) {
        if (t.size() != 4) throw std::invalid_argument("Invalid copper tile.");
        edge(t[0], t[1]);
        edge(t[2], t[3]);
        ++cuts[t[1].x][t[1].y][0];
        --cuts[t[2].x][t[2].y][0];
        ++cuts[t[0].x][t[0].y][1];
        --cuts[t[3].x][t[3].y][1];
    }
    std::vector<std::pair<Point, Point>> bridges;
    for (const auto& [x, events] : cuts) {
        int down = 0, up = 0;
        Point a{};
        for (const auto& [y, delta] : events) {
            const Point b{x, y};
            // Rounded tile ends can overlap by one nm. Cancel opposite
            // edges in pairs. Keep each excess edge to close its tile.
            if (down && down == up) bridges.emplace_back(a, b);
            for (int i = up; i < down; ++i) edge(a, b);
            for (int i = down; i < up; ++i) edge(b, a);
            down += delta[0];
            up += delta[1];
            a = b;
        }
    }
    for (const auto& [a, b] : bridges) {
        if (root(a) == root(b)) continue;
        edge(a, b);
        edge(b, a);
    }
    // Walk each directed edge once. The ring closes implicitly.
    Ring stack{edges.begin()->first}, ring;
    while (!stack.empty()) {
        auto& out = edges.at(stack.back());
        if (out.empty()) {
            ring.push_back(stack.back());
            stack.pop_back();
        } else {
            stack.push_back(out.back());
            out.pop_back();
        }
    }
    if (std::ranges::any_of(edges, [](const auto& entry) { return !entry.second.empty(); }))
        throw std::invalid_argument("The copper island is disconnected.");
    ring.pop_back();
    std::reverse(ring.begin(), ring.end());
    return ring;
}

// Keep the order of all objects that the zone can use.
Board layer_board(const Board& b, const std::string& layer) {
    Board local = b;
    auto other = [&](const auto& item) { return item.layer != "*" && item.layer != layer; };
    std::erase_if(local.keepouts, other);
    std::erase_if(local.pads, other);
    std::erase_if(local.strokes, other);
    std::erase_if(local.zones, other);
    return local;
}
}  // namespace

Board resolve_instances(Board board, const std::vector<InstanceRule>& rules) {
    std::set<std::pair<InstanceRule::Kind, std::size_t>> used;
    std::set<std::size_t> lands;
    if (!rules.empty()) sweep::validate_board(board);
    const auto pad_count = board.pads.size();
    for (const auto& r : rules) {
        if (r.spokes && *r.spokes != 2 && *r.spokes != 4)
            throw std::invalid_argument("Select two or four spokes.");
        if (r.spoke_width_nm && *r.spoke_width_nm <= 0)
            throw std::invalid_argument("Use a positive spoke width.");
        if (!used.emplace(r.kind, r.index).second) throw std::invalid_argument("Duplicate copper rule.");
        auto tighten = [&](Nm& floor) {
            if (!r.clearance_nm) return;
            if (*r.clearance_nm < floor) throw std::invalid_argument("The clearance is below the floor.");
            floor = *r.clearance_nm;
        };
        if (r.kind == InstanceRule::Kind::Zone) {
            auto& z = board.zones.at(r.index);
            tighten(z.clearance_nm);
            if (r.connection) z.connection = *r.connection;
            if (r.spoke_width_nm) z.spoke_width_nm = *r.spoke_width_nm;
            if (r.thermal_gap_nm) z.thermal_gap_nm = *r.thermal_gap_nm;
            if (r.spokes) z.spokes = *r.spokes;
            if (r.angle_deg) z.angle_deg = angle_of(*r.angle_deg);
        } else if (r.kind == InstanceRule::Kind::Pad) {
            if (r.index >= pad_count) throw std::out_of_range("Unknown pad.");
            auto& p = board.pads[r.index];
            tighten(p.clearance_nm);
            apply_rule(p, r);
        } else {
            auto& s = board.strokes.at(r.index);
            tighten(s.clearance_nm);
            if (!r.connection && !r.spokes && !r.spoke_width_nm && !r.angle_deg && !r.thermal_gap_nm) continue;
            if (s.drill) throw std::invalid_argument("A drill cannot have a connection.");
            if (s.a != s.b) {
                if (r.spokes || r.spoke_width_nm || r.angle_deg || r.thermal_gap_nm ||
                    (r.connection != Connection::Isolated && r.connection != Connection::Solid))
                    throw std::invalid_argument("Select a via land for a thermal connection.");
                // A track with no connection must block copper on its own net.
                if (r.connection == Connection::Isolated) s.net.clear();
                continue;
            }
            lands.insert(r.index);
            Pad p;
            p.id = "via/" + std::to_string(r.index);
            p.net = s.net;
            p.layer = s.layer;
            p.at = s.a;
            // Match the outward radius of a stroke with an odd diameter.
            p.width_nm = p.height_nm = s.diameter_nm + s.diameter_nm % 2;
            p.shape = Shape::Circle;
            p.plated = true;
            p.clearance_nm = s.clearance_nm;
            apply_rule(p, r);
            board.pads.push_back(std::move(p));
        }
    }
    for (auto it = lands.rbegin(); it != lands.rend(); ++it) board.strokes.erase(board.strokes.begin() + *it);
    sweep::validate_board(board);
    return board;
}

std::vector<Ring> sweep::ZoneCache::slice(Cache& cache, const Masks& masks, Inside inside, Nm scale) {
    // A tile spans the zone height. Include the exact expanded mask and a
    // one-nanometre halo for the rounded x coordinate of an intersection.
    const Nm width = 4000000 * scale;
    auto index = [width](Nm x) { return x / width - (x % width < 0); };
    struct Work {
        Nm left;
        std::vector<std::size_t> ids;
        std::shared_ptr<Strip> dirty;
    };
    std::map<Nm, Work> tiles;
    for (std::size_t i = 0; i < masks.size(); ++i) {
        const auto& box = masks[i].box;
        for (Nm k = index(box.lo.x - scale); k <= index(box.hi.x + scale); ++k)
            tiles[k * width].ids.push_back(i);
    }

    Cache next;
    std::vector<Work*> jobs;
    for (auto& [left, tile] : tiles) {
        const auto old = cache.find(left);
        if (old != cache.end() && std::ranges::equal(tile.ids, old->second->masks,
                [&](auto i, const Mask& m) { return masks[i] == m; })) {
            next.emplace(left, old->second);
            ++counts.reused;
            continue;
        }
        tile.left = left;
        tile.dirty = std::make_shared<Strip>();
        next.emplace(left, tile.dirty);
        jobs.push_back(&tile);
    }
    counts.rebuilt += jobs.size();
    parallel(jobs.size(), workers, [&](std::size_t i) {
        const auto& tile = *jobs[i];
        auto& strip = *tile.dirty;
        strip.masks.reserve(tile.ids.size());
        for (auto id : tile.ids) strip.masks.push_back(masks[id]);
        strip.spans = spans(strip.masks, inside, tile.left, tile.left + width);
    });

    // Translate local indices even on a cache hit. An insertion to the left
    // can change a mask index without changing the geometry in this tile.
    std::vector<Span> joined;
    std::map<Side, std::size_t> last;
    for (const auto& [left, tile] : tiles) {
        for (auto span : next.at(left)->spans) {
            span.top.mask = tile.ids[span.top.mask];
            span.bottom.mask = tile.ids[span.bottom.mask];
            auto& previous = last[span.top];
            if (previous && joined[previous - 1].end == span.x && joined[previous - 1].bottom == span.bottom) {
                joined[previous - 1].end = span.end;
            } else {
                joined.push_back(span);
                previous = joined.size();
            }
        }
    }
    cache.swap(next);
    return finish(masks, joined);
}

struct IncrementalCopperHealer::State {
    unsigned threads = 1;
    Board board;
    std::vector<Fill> fills;
    std::map<std::string, sweep::ZoneCache> caches;
    TileCounts counts;
};

IncrementalCopperHealer::IncrementalCopperHealer(unsigned threads) : state_(std::make_unique<State>()) {
    state_->threads = std::max(1u, threads);
}
IncrementalCopperHealer::~IncrementalCopperHealer() = default;
const Board& IncrementalCopperHealer::board() const { return state_->board; }
const std::vector<Fill>& IncrementalCopperHealer::fills() const { return state_->fills; }
TileCounts IncrementalCopperHealer::counts() const { return state_->counts; }

const std::vector<Fill>& IncrementalCopperHealer::update(Board board, const std::vector<InstanceRule>& rules) {
    auto next = std::make_unique<State>();
    next->threads = state_->threads;
    next->board = resolve_instances(std::move(board), rules);
    next->fills.resize(next->board.zones.size());
    std::map<std::string, bool> changed;
    std::vector<std::size_t> dirty;
    for (std::size_t i = 0; i < next->fills.size(); ++i) {
        const auto& z = next->board.zones[i];
        if (!changed.contains(z.layer))
            changed[z.layer] = layer_board(next->board, z.layer) != layer_board(state_->board, z.layer);
        auto& cache = next->caches[z.id];
        const auto& old = state_->board.zones;
        const auto it = std::ranges::find(old, z.id, &Zone::id);
        if (it != old.end() && *it == z) cache = state_->caches.at(z.id);
        cache.counts = {};
        if (changed.at(z.layer)) dirty.push_back(i);
        else next->fills[i] = state_->fills.at(it - old.begin());
    }
    parallel(dirty.size(), next->threads, [&](std::size_t j) {
        const auto i = dirty[j];
        const auto& z = next->board.zones[i];
        auto& cache = next->caches.at(z.id);
        cache.workers = dirty.size() == 1 ? next->threads : 1;
        next->fills[i] = sweep::heal(next->board, z, cache);
    });
    for (const auto& entry : next->caches) {
        next->counts.rebuilt += entry.second.counts.rebuilt;
        next->counts.reused += entry.second.counts.reused;
    }
    state_.swap(next);
    return state_->fills;
}

void append_healed_fills(const KiCadPcb& source, const Board& board, const std::vector<Fill>& fills,
                         KiCadEditSet& edits) {
    auto pcb = source;
    auto polygons = fills;
    for (auto& fill : polygons)
        for (auto& island : fill.islands)
            island.tiles = {outline(island)};
    apply_fills(pcb, board, polygons);
    std::set<std::size_t> done;
    for (const auto& z : board.zones) {
        if (!done.insert(z.source).second) continue;
        const auto& zone = pcb.zones.at(z.source);
        const auto& node = source.root.items.at(zone.top_level_index);
        std::string text;
        auto pos = node.byte_start;
        for (const auto& child : node.items) {
            if (!child.is_list || (child.head() != "filled_polygon" && child.head() != "fill_segments")) continue;
            text.append(source.raw_text, pos, child.byte_start - pos);
            pos = child.byte_end;
        }
        text.append(source.raw_text, pos, node.byte_end - pos - 1);
        if (!zone.filled_polygons.empty()) {
            const auto formatted = format_kicad_zone(zone);
            text += formatted.substr(formatted.find("\n\t\t(filled_polygon"));
        } else {
            text += ")";
        }
        edits.replace_top_level_raw.emplace_back(zone.top_level_index, std::move(text));
    }
}
}  // namespace kr::zone
