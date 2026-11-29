// SPDX-License-Identifier: AGPL-3.0-or-later
// Directional Dijkstra on the raw capture. No GPU tables or heuristic.
#include "../forward-batches/window.hpp"
#include "goal_distance.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>

namespace {
constexpr float infinity = std::numeric_limits<float>::infinity();
struct Result {
    float cost = infinity;
    unsigned pops{}, settled{}, offers{};
    std::vector<int> path;
};
struct Label {
    float distance{};
    int parent{};
    unsigned generation{};
};

// Build a summed-area table during each informed query. Compute the distance
// to the nearest unobstructed goal only for cells the CPU actually enqueues.
class GoalField {
public:
    void prepare(const Job& job, const std::vector<unsigned>* supplied) {
        const int plane = job.w * job.h, cells = plane * job.layers;
        const int words = job.weighted ? 4 : 2;
        sums_.resize(cells);
        moves_.assign(cells, -1);
        unit_edges_ = job.via >= 1;
        for (auto x : job.step) unit_edges_ &= std::bit_cast<float>(x) >= 1;
        for (auto x : job.bend) unit_edges_ &= std::bit_cast<float>(x) >= 0;
        for (int cell = 0; cell < cells; ++cell) {
            const int x = cell % job.w, y = cell % plane / job.w;
            const auto* layer = sums_.data() + cell / plane * plane;
            sums_[cell] = bool(job.graph[cell*words] & 256u)
                        + goal_distance::prefix(layer, job.w, x-1, y)
                        + goal_distance::prefix(layer, job.w, x, y-1)
                        - goal_distance::prefix(layer, job.w, x-1, y-1);
            if (job.weighted)
                unit_edges_ &= std::bit_cast<float>(job.graph[cell*words+2]) >= 1 &&
                               std::bit_cast<float>(job.graph[cell*words+3]) >= 1;
        }
        if (supplied) {
            if (supplied->size() != moves_.size()) throw std::runtime_error("wrong predicted field size");
            for (int cell = 0; cell < cells; ++cell) {
                const unsigned value = (*supplied)[cell];
                if (value > static_cast<unsigned>(std::numeric_limits<int>::max()) ||
                    value > goal_distance::remaining(sums_.data(), job.w, job.h, job.layers, cell))
                    throw std::runtime_error("invalid predicted lower bound");
                moves_[cell] = static_cast<int>(value);
            }
        }
    }

    float priority(const Job& job, int node, float cost) {
        constexpr int limit = 1 << 23;
        if (!unit_edges_ || cost < 0 || cost >= limit) return cost;
        int& moves = moves_[node];
        if (moves < 0) {
            const unsigned bound = goal_distance::remaining(sums_.data(), job.w, job.h, job.layers, node);
            if (bound == ~0u) return infinity;
            moves = static_cast<int>(bound);
        }
        // Below 2^23, adding a unit edge advances the binary32 integer floor
        // by at least one. Saturate at the limit for paths that cross it.
        return std::max(cost, static_cast<float>(std::min(limit, static_cast<int>(cost) + moves)));
    }

private:
    std::vector<unsigned> sums_;
    std::vector<int> moves_;
    bool unit_edges_{};
};

class Dijkstra {
public:
    explicit Dijkstra(size_t max_cells) : labels_(max_cells * 10) {}

    template<bool informed = false>
    Result search(const Job& job, bool recover, const std::vector<unsigned>* supplied = nullptr) {
        if (++generation_ == 0) {
            std::fill(labels_.begin(), labels_.end(), Label{});
            ++generation_;
        }
        queue_.clear();
        Result result;
        if constexpr (informed) field_.prepare(job, supplied);
        int goal = -1;
        auto put = [&](int state, float cost, int parent) {
            Label& label = labels_[state];
            const float previous = label.generation == generation_ ? label.distance : infinity;
            if (cost < previous) {
                label = {cost, parent, generation_};
                const float priority = informed ? field_.priority(job, state / 10, cost) : cost;
                queue_.emplace_back(priority, cost, state);
                std::push_heap(queue_.begin(), queue_.end(), std::greater<>{});
            } else if (recover && cost == previous && label.generation == generation_ && parent < label.parent) {
                label.parent = parent;
            }
        };
        const int words = job.weighted ? 4 : 2;
        const int plane = job.w * job.h;
        const int offset[] = {1,job.w+1,job.w,job.w-1,-1,-job.w-1,-job.w,-job.w+1};
        for (size_t i = 0; i < job.seeds.size(); i += job.weighted ? 2 : 1) {
            const float cost = job.weighted ? std::bit_cast<float>(job.seeds[i+1]) : 0.0f;
            put(10 * job.seeds[i] + 9, cost, -1);
        }
        while (!queue_.empty()) {
            std::pop_heap(queue_.begin(), queue_.end(), std::greater<>{});
            const auto [priority, g, state] = queue_.back();
            queue_.pop_back();
            ++result.pops;
            if constexpr (informed) { if (priority > result.cost) break; }
            if (g != labels_[state].distance) continue;
            ++result.settled;
            const int node = state / 10, old = state % 10, layer = node / plane;
            const uint32_t flags = job.graph[words * node];
            if (flags & 256u) {
                if (g < result.cost || (g == result.cost && state < goal)) {
                    result.cost = g;
                    goal = state;
                }
                // With A*, another equal-cost goal or canonical predecessor may
                // still be queued at this same lower bound.
                if constexpr (informed) continue;
                break;
            }
            for (int d = 0; d < 8; ++d) {
                if (!(flags & (1u << d))) continue;
                const int dest = node + offset[d];
                const float price = job.weighted ? std::bit_cast<float>(job.graph[words*dest+2]) : 1.0f;
                const float step = std::bit_cast<float>(job.step[8*layer+d]);
                const float bend = std::bit_cast<float>(job.bend[8*std::min(old,8)+d]);
                ++result.offers;
                put(10*dest+d, g+(step*price+bend), state);
            }
            if (old != 8 && (flags & 1024u)) {
                for (int l = 0; l < job.layers; ++l) {
                    const int dest = l*plane + node%plane;
                    if (l == layer || !(job.graph[words*dest] & 512u)) continue;
                    const float price = job.weighted ? std::bit_cast<float>(job.graph[words*dest+3]) : 1.0f;
                    ++result.offers;
                    put(10*dest+8, g+job.via*price, state);
                }
            }
        }
        if (recover) {
            for (int s = goal; s >= 0; s = labels_[s].parent) {
                result.path.push_back(s / 10);
                const int parent = labels_[s].parent;
                if (parent >= 0 && !(labels_[parent].distance < labels_[s].distance))
                    throw std::runtime_error("directional recovery requires strictly descending costs");
            }
            std::reverse(result.path.begin(), result.path.end());
        }
        return result;
    }

private:
    std::vector<Label> labels_;
    std::vector<std::tuple<float,float,int>> queue_;
    GoalField field_;
    unsigned generation_{};
};
}

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string(argv[1]) == "--check-fields") {
            if (argc < 4) throw std::runtime_error("expected a field directory and captures");
            for (int i = 3; i < argc; ++i) {
                const Job job = load(argv[i]);
                const auto cells = job.graph.size() / (job.weighted ? 4 : 2);
                const auto name = std::filesystem::path(argv[i]).filename().string() + ".field";
                std::ifstream in(std::filesystem::path(argv[2]) / name, std::ios::binary);
                std::vector<unsigned> bounds(cells);
                if (!in.read(reinterpret_cast<char*>(bounds.data()), cells * sizeof(unsigned)) ||
                    in.peek() != std::char_traits<char>::eof()) throw std::runtime_error("invalid field file");
                Dijkstra solver(cells);
                const auto result = solver.search<true>(job, true, &bounds);
                std::cout << std::bit_cast<uint32_t>(result.cost) << ' ' << result.pops << ' ' << result.settled
                          << ' ' << result.offers << ' ' << result.path.size();
                for (int node : result.path) std::cout << ' ' << node;
                std::cout << '\n';
            }
            return 0;
        }
        const bool resident = argc > 1 && std::string(argv[1]) == "--resident";
        if (!resident) {
            for (int i = 1; i < argc; ++i) {
                const auto job = load(argv[i]);
                Dijkstra solver(job.graph.size() / (job.weighted ? 4 : 2));
                std::cout << std::bit_cast<uint32_t>(solver.search(job, false).cost) << '\n';
            }
            return 0;
        }
        std::vector<Job> jobs;
        size_t max_cells = 0;
        for (int i = 2; i < argc; ++i) {
            jobs.push_back(load(argv[i]));
            const auto& j = jobs.back();
            max_cells = std::max(max_cells, j.graph.size() / (j.weighted ? 4 : 2));
        }
        Dijkstra solver(max_cells);
        std::cout << "ready " << jobs.size() << " CPU directional Dijkstra" << std::endl;
        for (std::string line; std::getline(std::cin, line);) {
            std::istringstream input(line);
            std::string mode, extra;
            size_t first, size;
            if (!(input >> mode >> first >> size) || (input >> extra) || (mode != "cpu-range" && mode != "astar-range") ||
                first >= jobs.size() || !size || size > jobs.size()-first)
                throw std::runtime_error("invalid CPU window range");
            const auto start = std::chrono::steady_clock::now();
            std::vector<Result> rows;
            rows.reserve(size);
            for (size_t i = first; i < first+size; ++i) {
                rows.push_back(mode == "astar-range" ? solver.search<true>(jobs[i], true) : solver.search(jobs[i], true));
            }
            std::cout << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count() << '\n';
            for (const auto& row : rows) {
                std::cout << std::bit_cast<uint32_t>(row.cost) << ' ' << row.pops << ' ' << row.settled << ' '
                          << row.offers << ' ' << row.path.size();
                for (int node : row.path) std::cout << ' ' << node;
                std::cout << '\n';
            }
            std::cout.flush();
        }
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
