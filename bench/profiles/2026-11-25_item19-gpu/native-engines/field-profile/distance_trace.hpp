// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <vector>

namespace hr_distance_trace {
struct Corner {
    std::uint32_t id, distance;
};
static_assert(sizeof(Corner) == 8 && sizeof(int) == 4);

// One observer per process. The diagnostic is run on one board with --threads 1.
struct Trace {
    std::FILE* file;
    std::vector<Corner> corners;
    Trace() {
        const char* path = std::getenv("HR_DISTANCE_TRACE");
        file = path ? std::fopen(path, "wbx") : nullptr;
        if (!file) throw std::runtime_error("fresh HR_DISTANCE_TRACE output required");
    }
    ~Trace() { if (std::fclose(file) != 0) std::abort(); }

    template<class T> void write(const T* data, std::size_t n) {
        if (n && std::fwrite(data, sizeof(T), n, file) != n)
            throw std::runtime_error("distance trace write failed");
    }
};

inline Trace& trace() {
    static Trace observer;
    return observer;
}

inline void begin(int net, int x0, int y0, int x1, int y1, unsigned layers, unsigned mode,
                  unsigned pres, std::uint64_t events, std::uint64_t own, std::uint64_t corridor,
                  std::uint64_t forbid, const std::vector<int>& goals, const std::vector<int>& sources) {
    auto& t = trace();
    if (goals.size() > UINT32_MAX || sources.size() > UINT32_MAX) throw std::length_error("node count");
    const std::uint32_t header[]{0x31445248, unsigned(net), unsigned(x0), unsigned(y0), unsigned(x1),
        unsigned(y1), layers, mode, pres, unsigned(goals.size()), unsigned(sources.size())};
    const std::uint64_t context[]{events, own, corridor, forbid};
    t.write(header, 11);
    t.write(context, 4);
    t.write(goals.data(), goals.size());
    t.write(sources.data(), sources.size());
    t.corners.clear();
}

inline void settled(int id, float distance) {
    trace().corners.push_back({unsigned(id), std::bit_cast<std::uint32_t>(distance)});
}

inline void finish(long long expansions, bool ok, bool exhausted) {
    auto& t = trace();
    if (expansions < 0 || t.corners.size() != static_cast<std::size_t>(expansions) ||
        t.corners.size() > UINT32_MAX) throw std::runtime_error("corner count differs from router");
    const std::uint32_t row[]{unsigned(expansions), unsigned(ok), unsigned(exhausted)};
    t.write(row, 3);
    t.write(t.corners.data(), t.corners.size());
}
}
