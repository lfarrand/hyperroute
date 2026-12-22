// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The file format of a recorded wave and the comparison of results (plan item 209). The router's
// part, which takes a record and runs it again, is in router_wave.cpp.
#include "kr/wave_replay.hpp"

#include <bit>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

#include "search_memo.hpp"

namespace kr {

namespace {

// File: magic, version (u32), checksum of the payload (u64), payload. Fixed-size numbers are
// little-endian. Other numbers are LEB128; one that can be negative is zigzag coded first.
constexpr std::string_view kMagic{"HRWAVE\r\n", 8};
constexpr std::size_t kHeaderBytes = 20;

[[noreturn]] void bad(const std::string& what) { throw std::runtime_error("wave file: " + what); }

std::uint64_t checksum(std::string_view s) {
    detail::SeqHash h(0x7761766566696c65ULL);
    h.add(s.size());
    std::uint64_t word = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        word |= static_cast<std::uint64_t>(static_cast<unsigned char>(s[i])) << (8 * (i % 8));
        if (i % 8 == 7) h.add(std::exchange(word, 0));
    }
    h.add(word);
    return h.h;
}

struct Writer {
    std::string out;

    void fixed(std::uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
    void number(std::uint64_t v) {
        for (; v >= 0x80; v >>= 7) out.push_back(static_cast<char>((v & 0x7f) | 0x80));
        out.push_back(static_cast<char>(v));
    }
    void signed_number(std::int64_t v) {
        number((static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63));
    }
    void real(float v) { fixed(std::bit_cast<std::uint32_t>(v), 4); }
    // Each value as its step from the one before: neighbours on a path or in a list are close.
    void list(const std::vector<int>& v) {
        number(v.size());
        std::int64_t last = 0;
        for (int x : v) {
            signed_number(x - last);
            last = x;
        }
    }
    // Runs of equal values. `same` compares bits, so a float map keeps every value exactly.
    template <class T, class Bits, class Put>
    void runs(const std::vector<T>& v, Bits bits, Put put) {
        for (std::size_t i = 0; i < v.size();) {
            std::size_t j = i + 1;
            while (j < v.size() && bits(v[j]) == bits(v[i])) ++j;
            number(j - i);
            put(v[i]);
            i = j;
        }
    }
};

struct Reader {
    std::string_view in;
    std::size_t at = 0;

    std::uint64_t fixed(int bytes) {
        if (in.size() - at < static_cast<std::size_t>(bytes)) bad("it ends too soon");
        std::uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[at++])) << (8 * i);
        return v;
    }
    std::uint64_t number() {
        std::uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const std::uint64_t b = fixed(1);
            v |= (b & 0x7f) << shift;
            if (!(b & 0x80)) return v;
        }
        bad("a number is too long");
    }
    int integer(std::uint64_t limit, const char* what) {
        const std::uint64_t v = number();
        if (v > limit) bad(std::string(what) + " is out of range");
        return static_cast<int>(v);
    }
    bool flag() { return integer(1, "a flag") != 0; }
    float real() { return std::bit_cast<float>(static_cast<std::uint32_t>(fixed(4))); }
    // Each entry takes at least one byte, so a count above the bytes left is damage.
    std::size_t length() {
        const std::uint64_t n = number();
        if (n > in.size() - at) bad("a list is longer than the file");
        return static_cast<std::size_t>(n);
    }
    std::vector<int> list(std::int64_t limit, const char* what) {
        std::vector<int> v(length());
        std::int64_t last = 0;
        for (int& x : v) {
            const std::uint64_t z = number();
            const std::int64_t step = static_cast<std::int64_t>(z >> 1) ^ -static_cast<std::int64_t>(z & 1);
            if (step < -limit || step > limit) bad(std::string(what) + " is out of range");
            last += step;
            if (last < 0 || last >= limit) bad(std::string(what) + " is out of range");
            x = static_cast<int>(last);
        }
        return v;
    }
    template <class T, class Get>
    std::vector<T> runs(std::size_t cells, Get get) {
        std::vector<T> v;
        v.reserve(cells);
        while (v.size() < cells) {
            const std::uint64_t n = number();
            if (n == 0 || n > cells - v.size()) bad("a map has the wrong size");
            v.insert(v.end(), static_cast<std::size_t>(n), get());
        }
        return v;
    }
};

void write_map(Writer& w, const std::vector<std::uint16_t>& v) {
    w.runs(v, [](std::uint16_t x) { return x; }, [&](std::uint16_t x) { w.number(x); });
}

std::vector<std::uint16_t> read_map(Reader& r, std::size_t cells) {
    return r.runs<std::uint16_t>(cells, [&] {
        return static_cast<std::uint16_t>(r.integer(std::numeric_limits<std::uint16_t>::max(), "an occupancy count"));
    });
}

// Nine digits tell any two floats apart.
std::string digits(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(v));
    return buf;
}

}  // namespace

std::string encode_wave(const WaveRecord& rec) {
    const std::size_t cells = static_cast<std::size_t>(rec.layers) * static_cast<std::size_t>(rec.nx) *
                              static_cast<std::size_t>(rec.ny);
    if (rec.count.size() != cells || rec.margin.size() != cells || rec.history.size() != cells)
        throw std::invalid_argument("encode_wave: a map does not fit the grid");
    Writer w;
    for (int v : {rec.wave, rec.pass, rec.layers, rec.nx, rec.ny, rec.nets, rec.corridor_cells})
        w.number(static_cast<std::uint64_t>(v));
    w.fixed(rec.fingerprint, 8);
    w.fixed(rec.grid_hash, 8);
    w.real(rec.pressure);
    w.fixed(std::bit_cast<std::uint64_t>(rec.via_cost), 8);
    w.number(rec.soft_margin);
    w.number(rec.penalised);
    write_map(w, rec.count);
    write_map(w, rec.margin);
    w.runs(rec.history, [](float x) { return std::bit_cast<std::uint32_t>(x); }, [&](float x) { w.real(x); });
    w.number(rec.routes.size());
    for (const WaveRoute& route : rec.routes) {
        w.number(static_cast<std::uint64_t>(route.net));
        w.number(route.stamped);
        w.number(route.connections.size());
        for (const WaveConnection& c : route.connections) {
            if (c.narrow.size() != c.nodes.size())
                throw std::invalid_argument("encode_wave: a connection needs one width flag per node");
            w.list(c.nodes);
            w.runs(c.narrow, [](std::uint8_t x) { return x; }, [&](std::uint8_t x) { w.number(x); });
        }
    }
    w.number(rec.searches.size());
    for (const WaveSearch& s : rec.searches) {
        w.number(static_cast<std::uint64_t>(s.net));
        for (int v : s.window) w.number(static_cast<std::uint64_t>(v));
        w.number(s.no_track_layers);
        w.number(s.own_stamp);
        w.number(s.corridor_on);
        for (const auto* v : {&s.corridor, &s.sources, &s.goals, &s.own_via_sites, &s.heuristic_sources, &s.result.path})
            w.list(*v);
        w.number(s.result.found);
        w.real(s.result.cost);
        w.signed_number(s.result.expansions);
    }
    Writer file;
    file.out = kMagic;
    file.fixed(kWaveFormatVersion, 4);
    file.fixed(checksum(w.out), 8);
    return file.out + w.out;
}

WaveRecord decode_wave(std::string_view bytes) {
    if (bytes.substr(0, kMagic.size()) != kMagic) bad("this is not a recorded wave");
    Reader head{bytes, kMagic.size()};
    const auto version = static_cast<std::uint32_t>(head.fixed(4));
    if (version != kWaveFormatVersion)
        bad("format version " + std::to_string(version) + ", this program reads version " +
            std::to_string(kWaveFormatVersion));
    const std::uint64_t sum = head.fixed(8);
    Reader r{bytes.substr(kHeaderBytes)};
    if (checksum(r.in) != sum) bad("the checksum is wrong, the file is damaged");

    constexpr std::uint64_t kMax = std::numeric_limits<int>::max();
    WaveRecord rec;
    rec.wave = r.integer(kMax, "the wave");
    rec.pass = r.integer(kMax, "the pass");
    rec.layers = r.integer(1024, "the layer count");
    rec.nx = r.integer(1 << 20, "the grid width");
    rec.ny = r.integer(1 << 20, "the grid height");
    rec.nets = r.integer(kMax, "the net count");
    rec.corridor_cells = r.integer(kMax, "the corridor grid");
    const std::uint64_t cells = static_cast<std::uint64_t>(rec.layers) * static_cast<std::uint64_t>(rec.nx) *
                                static_cast<std::uint64_t>(rec.ny);
    if (cells == 0 || cells > kMax) bad("the grid size is out of range");
    const std::size_t n = static_cast<std::size_t>(cells);
    const std::int64_t nodes = static_cast<std::int64_t>(cells);
    const std::int64_t sites = static_cast<std::int64_t>(rec.nx) * rec.ny;
    rec.fingerprint = r.fixed(8);
    rec.grid_hash = r.fixed(8);
    rec.pressure = r.real();
    rec.via_cost = std::bit_cast<double>(r.fixed(8));
    rec.soft_margin = r.flag();
    rec.penalised = r.flag();
    rec.count = read_map(r, n);
    rec.margin = read_map(r, n);
    rec.history = r.runs<float>(n, [&] { return r.real(); });
    const auto net = [&] {
        const int v = r.integer(kMax, "a net");
        if (v >= rec.nets) bad("a net is out of range");
        return v;
    };
    rec.routes.resize(r.length());
    for (WaveRoute& route : rec.routes) {
        route.net = net();
        route.stamped = r.flag();
        route.connections.resize(r.length());
        for (WaveConnection& c : route.connections) {
            c.nodes = r.list(nodes, "a route node");
            c.narrow = r.runs<std::uint8_t>(c.nodes.size(), [&] { return static_cast<std::uint8_t>(r.flag()); });
        }
    }
    rec.searches.resize(r.length());
    for (WaveSearch& s : rec.searches) {
        s.net = net();
        for (int& v : s.window) v = r.integer(kMax, "a window");
        if (s.window[0] > s.window[2] || s.window[1] > s.window[3] || s.window[2] >= rec.nx || s.window[3] >= rec.ny)
            bad("a window is outside the grid");
        const std::uint64_t bits = r.number();
        if (bits > std::numeric_limits<std::uint32_t>::max()) bad("a layer mask is out of range");
        s.no_track_layers = static_cast<std::uint32_t>(bits);
        s.own_stamp = r.flag();
        s.corridor_on = r.flag();
        s.corridor = r.list(rec.corridor_cells, "a corridor cell");
        s.sources = r.list(nodes, "a source");
        s.goals = r.list(nodes, "a goal");
        s.own_via_sites = r.list(sites, "a via site");
        s.heuristic_sources = r.list(nodes, "a heuristic source");
        s.result.path = r.list(nodes, "a path node");
        s.result.found = r.flag();
        s.result.cost = r.real();
        const std::uint64_t z = r.number();
        s.result.expansions = static_cast<std::int64_t>(z >> 1) ^ -static_cast<std::int64_t>(z & 1);
    }
    if (r.at != r.in.size()) bad("there is data after the last search");
    return rec;
}

WaveReplay compare_wave(const WaveRecord& rec, const std::vector<WaveResult>& results, bool filter) {
    if (results.size() != rec.searches.size())
        throw std::runtime_error("wave replay: the kernel gave " + std::to_string(results.size()) + " results for " +
                                 std::to_string(rec.searches.size()) + " searches");
    constexpr std::size_t kMaxDifferences = 20;
    WaveReplay out;
    out.searches = results.size();
    for (std::size_t i = 0; i < results.size(); ++i) {
        const WaveResult &want = rec.searches[i].result, &got = results[i];
        out.expansions += want.expansions;
        std::string what;
        const auto differs = [&](const char* name, const std::string& a, const std::string& b) {
            what += (what.empty() ? "" : "; ") + std::string(name) + " " + a + ", replay " + b;
        };
        if (want.found && !got.found) {
            what = "the replay finds no path";
        } else if (filter) {
            continue;
        } else if (!want.found && got.found) {
            what = "the replay finds a path, the record has none";
        } else {
            if (want.path.size() != got.path.size())
                differs("path nodes", std::to_string(want.path.size()), std::to_string(got.path.size()));
            else if (want.path != got.path)
                what = "the path takes other nodes";
            if (std::bit_cast<std::uint32_t>(want.cost) != std::bit_cast<std::uint32_t>(got.cost))
                differs("cost", digits(want.cost), digits(got.cost));
            if (got.expansions >= 0 && want.expansions != got.expansions)
                differs("expansions", std::to_string(want.expansions), std::to_string(got.expansions));
        }
        if (what.empty()) continue;
        ++out.mismatched;
        if (out.differences.size() < kMaxDifferences)
            out.differences.push_back("search " + std::to_string(i + 1) + " (net index " + std::to_string(rec.searches[i].net) +
                                      "): " + what);
    }
    return out;
}

}  // namespace kr